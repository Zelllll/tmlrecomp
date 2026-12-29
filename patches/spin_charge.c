#include "patches.h"
#include "transform_ids.h"

#include "array_count.h"
#include "audio.h"
#include "gfx.h"
#include "gfx_setupdl.h"
#include "play_state.h"
#include "player.h"
#include "segmented_address.h"
#include "sys_matrix.h"

#include "overlays/actors/ovl_Eff_Dust/z_eff_dust.h"

#define SPARKLE_DL 0x04037880 // gEffSparklesDL
#define CHARGE_READY 0.15f

void Tml_SpinChargeSound(EffDust* this, PlayState* play) {
    Player* player = GET_PLAYER(play);

    if (player->stateFlags1 & PLAYER_STATE1_CHARGING_SPIN_ATTACK) {
        Audio_PlaySwordChargeSfx(&player->actor.projectedPos, player->unk_858 > CHARGE_READY ? 1 : 0);
    }
}

RECOMP_PATCH void EffDust_DrawFunc_8099E784(Actor* thisx, PlayState* play) {
    static Gfx emptyDL[] = { gsSPEndDisplayList() };
    EffDust* this = (EffDust*)thisx;
    Player* player = GET_PLAYER(play);
    s32 i;

    OPEN_DISPS(play->state.gfxCtx, "", 0);

    Gfx_SetupDL_25Opa(play->state.gfxCtx);
    gDPPipeSync(POLY_XLU_DISP++);
    gDPSetEnvColor(POLY_XLU_DISP++, 40, 235, 130, 0);
    gSPSegment(POLY_XLU_DISP++, 0x08, emptyDL);

    for (i = 0; i < ARRAY_COUNT(this->distanceTraveled); i++) {
        f32 traveled = this->distanceTraveled[i];
        Vec3f* start = &this->initialPositions[i];
        f32 scale = traveled * this->scalingFactor;

        if (traveled <= 0.0f || traveled >= 1.0f) {
            continue;
        }

        Matrix_Mult(&player->mf_9E0, MTXMODE_NEW);
        Matrix_Translate(start->x * (this->dx * (1.0f - SQ(traveled)) + (1.0f - this->dx)),
                         start->y * (1.0f - traveled) + 320.0f, start->z * (1.0f - traveled) - 20.0f, MTXMODE_APPLY);
        Matrix_Scale(scale, scale, scale, MTXMODE_APPLY);
        Matrix_ReplaceRotation(&play->billboardMtxF);

        POLY_XLU_DISP = actor_push_self_group(POLY_XLU_DISP, thisx, i, false);
        gDPSetPrimColor(POLY_XLU_DISP++, 0, 0, 255, 255, 255, traveled * 255);
        MATRIX_FINALIZE_AND_LOAD(POLY_XLU_DISP++, play->state.gfxCtx, "", 0);
        gSPDisplayList(POLY_XLU_DISP++, SEGMENTED_TO_VIRTUAL((void*)SPARKLE_DL));
        gEXPopMatrixGroup(POLY_XLU_DISP++, G_MTX_MODELVIEW);
    }

    CLOSE_DISPS(play->state.gfxCtx, "", 0);
}
