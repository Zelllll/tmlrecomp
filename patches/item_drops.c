#include "patches.h"
#include "patch_helpers.h"

#include "array_count.h"
#include "draw.h"
#include "gfx.h"
#include "item.h"
#include "object.h"
#include "play_state.h"
#include "save.h"
#include "segmented_address.h"
#include "sys_matrix.h"
#include "z_en_item00.h"

#include "item_drop_models.h"

// Drops the game shows as flat icons (hearts, ammo, magic, small keys) and rupees are drawn with the get item model
// Link holds up, spinning in place. TML removed the arrow, magic jar and seed models from its ROM, so its build takes
// those three objects from the original OoT ROM.

// world size. The game draws a recovery heart model this big where a scene places one.
#define DROP_SCALE 0.32f
// spin per frame of a held get item model
#define DROP_TURN 1000
// the ground rupee (gameplay_keep's) is 644 units from center to tip, the held one 37
#define RUPEE_SCALE (644.0f / 37.0f)

static const struct {
    s16 params;
    s16 objectId;
    s16 drawId;
} sDropModels[] = {
    { ITEM00_RECOVERY_HEART, OBJECT_GI_HEART, GID_RECOVERY_HEART },
    { ITEM00_NUTS, OBJECT_GI_NUTS, GID_DEKU_NUTS },
    { ITEM00_STICK, OBJECT_GI_STICK, GID_DEKU_STICK },
    { ITEM00_SMALL_KEY, OBJECT_GI_KEY, GID_SMALL_KEY },
    // TML keeps bombs in the Bombchu slot, so bomb drops refill Bombchus
    { ITEM00_BOMBS_A, OBJECT_GI_BOMB_2, GID_BOMBCHU },
    { ITEM00_BOMBS_B, OBJECT_GI_BOMB_2, GID_BOMBCHU },
    { ITEM00_BOMBS_SPECIAL, OBJECT_GI_BOMB_2, GID_BOMBCHU },
    { ITEM00_ARROWS_SINGLE, OBJECT_GI_ARROW, GID_ARROWS_5 },
    { ITEM00_ARROWS_SMALL, OBJECT_GI_ARROW, GID_ARROWS_5 },
    { ITEM00_ARROWS_MEDIUM, OBJECT_GI_ARROW, GID_ARROWS_10 },
    { ITEM00_ARROWS_LARGE, OBJECT_GI_ARROW, GID_ARROWS_30 },
    { ITEM00_MAGIC_SMALL, OBJECT_GI_MAGICPOT, GID_MAGIC_JAR_SMALL },
    { ITEM00_MAGIC_LARGE, OBJECT_GI_MAGICPOT, GID_MAGIC_JAR_LARGE },
    { ITEM00_SEEDS, OBJECT_GI_SEED, GID_DEKU_SEEDS },
};

// the GI nut body is about 60 units across. At the projectile's 0.01 actor scale that's 12 units wide.
#define NUT_PROJECTILE_SCALE 20.0f
#define GI_NUT_BODY_OFFSET 0x0E90
#define GI_NUT_HIGHLIGHT_OFFSET 0x10D0
#define GI_NUT_BODY_COMMANDS ((GI_NUT_HIGHLIGHT_OFFSET - GI_NUT_BODY_OFFSET) / sizeof(Gfx))

// Model objects, read from the ROM the first time each is drawn (they're small). A scene's object slots stay
// free for its actors.
#define MODEL_POOL_SIZE 0x8000

static u8 sModelPool[MODEL_POOL_SIZE] __attribute__((aligned(16)));
static u32 sModelPoolUsed;
static struct {
    s16 objectId;
    void* segment;
} sModels[9];
static s32 sModelCount;

DECLARE_FUNC(s32, recomp_load_rom_file, void* dest, u32 vrom, u32 size);

static const void* model_object(s16 objectId) {
    RomFile* file = &gObjectTable[objectId];
    u32 size = file->vromEnd - file->vromStart;
    s32 i;

    if (file->vromEnd <= file->vromStart) {
        if (objectId == OBJECT_GI_MAGICPOT) {
            return sVanillaMagicJars;
        }
        if (objectId == OBJECT_GI_ARROW) {
            return sVanillaArrows;
        }
        if (objectId == OBJECT_GI_SEED) {
            return sVanillaSeeds;
        }
        return NULL;
    }

    for (i = 0; i < sModelCount; i++) {
        if (sModels[i].objectId == objectId) {
            return sModels[i].segment;
        }
    }
    if (sModelCount == ARRAY_COUNT(sModels)) {
        return NULL;
    }
    sModels[sModelCount].objectId = objectId;
    sModels[sModelCount].segment = NULL;
    // the object table uses vrom addresses, and the pool is above the game's 8 MB DMA limit
    void* dest = &sModelPool[sModelPoolUsed];
    if (size <= MODEL_POOL_SIZE - sModelPoolUsed && recomp_load_rom_file(dest, file->vromStart, size)) {
        sModels[sModelCount].segment = dest;
        sModelPoolUsed += (size + 15) & ~15;
    }
    return sModels[sModelCount++].segment;
}

// Draws the model at the drop like Link draws a held get item model (Player_DrawGetItemImpl): fixed size, spinning
// with the frame count. The drop's own scale grows in from zero, so it's ignored.
static void draw_model(EnItem00* this, PlayState* play, const void* segment, s16 drawId, f32 scale) {
    Actor* actor = &this->actor;
    void* own = play->objectCtx.slots[actor->objectSlot].segment;
    uintptr_t cpuSegment = gSegments[6];

    OPEN_DISPS(play->state.gfxCtx, "", 0);
    gSegments[6] = OS_K0_TO_PHYSICAL(segment);
    gSPSegment(POLY_OPA_DISP++, 0x06, segment);
    gSPSegment(POLY_XLU_DISP++, 0x06, segment);
    Matrix_Push();
    Matrix_Translate(actor->world.pos.x, actor->world.pos.y + actor->shape.yOffset * this->scale, actor->world.pos.z,
                     MTXMODE_NEW);
    Matrix_RotateZYX(0, play->gameplayFrames * DROP_TURN, 0, MTXMODE_APPLY);
    Matrix_Scale(scale, scale, scale, MTXMODE_APPLY);
    GetItem_Draw(play, drawId);
    Matrix_Pop();
    gSegments[6] = cpuSegment;
    gSPSegment(POLY_OPA_DISP++, 0x06, own);
    gSPSegment(POLY_XLU_DISP++, 0x06, own);
    CLOSE_DISPS(play->state.gfxCtx, "", 0);
}

// start of EnItem00_DrawCollectible, true if the model was drawn instead
s32 Tml_DrawDropModel(EnItem00* this, PlayState* play) {
    s32 i;

    if (gSaveContext.gameMode != GAMEMODE_NORMAL) {
        return false;
    }
    for (i = 0; i < ARRAY_COUNT(sDropModels); i++) {
        if (sDropModels[i].params == this->actor.params) {
            const void* segment = model_object(sDropModels[i].objectId);

            if (segment == NULL) {
                return false;
            }
            draw_model(this, play, segment, sDropModels[i].drawId, DROP_SCALE);
            return true;
        }
    }
    return false;
}

// Start of EnItem00_DrawRupee, true if the model was drawn instead, at the ground rupee's size. The held green,
// blue and red are 0.7 the size of the others.
s32 Tml_DrawRupeeModel(EnItem00* this, PlayState* play) {
    const void* segment;
    s16 drawId;
    f32 scale = RUPEE_SCALE * this->scale;

    if (gSaveContext.gameMode != GAMEMODE_NORMAL) {
        return false;
    }
    segment = model_object(OBJECT_GI_RUPY);
    if (segment == NULL) {
        return false;
    }
    if (this->actor.params == ITEM00_RUPEE_ORANGE) {
        drawId = GID_RUPEE_GOLD;
    } else if (this->actor.params == ITEM00_RUPEE_PURPLE) {
        drawId = GID_RUPEE_PURPLE;
    } else {
        drawId = GID_RUPEE_GREEN + this->actor.params;
        scale /= 0.7f;
    }
    draw_model(this, play, segment, drawId, scale);
    return true;
}

// start of EnNutsball_Draw, shared by the Deku Scrub projectile types
s32 Tml_DrawScrubNut(Actor* actor, PlayState* play) {
    static Gfx nutBodyDL[GI_NUT_BODY_COMMANDS + 1];
    static bool nutBodyReady;
    const u8* segment = model_object(OBJECT_GI_NUTS);
    if (segment == NULL) {
        return false;
    }

    if (!nutBodyReady) {
        const Gfx* body = (const Gfx*)(segment + GI_NUT_BODY_OFFSET);
        for (s32 i = 0; i < ARRAY_COUNT(nutBodyDL) - 1; i++) {
            nutBodyDL[i] = body[i];
        }
        // keep the opaque shell from the GI model and stop before the animated highlight pass
        gSPEndDisplayList(&nutBodyDL[GI_NUT_BODY_COMMANDS]);
        nutBodyReady = true;
    }

    OPEN_DISPS(play->state.gfxCtx, "", 0);
    Matrix_Push();
    Matrix_Mult(&play->billboardMtxF, MTXMODE_APPLY);
    Matrix_Scale(NUT_PROJECTILE_SCALE, NUT_PROJECTILE_SCALE, NUT_PROJECTILE_SCALE, MTXMODE_APPLY);
    Matrix_RotateZ(BINANG_TO_RAD(actor->home.rot.z), MTXMODE_APPLY);
    Matrix_RotateY(-M_PI / 2, MTXMODE_APPLY);
    gSPSegment(POLY_OPA_DISP++, 0x06, segment);
    Gfx_DrawDListOpa(play, nutBodyDL);
    gSPSegment(POLY_OPA_DISP++, 0x06, play->objectCtx.slots[actor->objectSlot].segment);
    Matrix_Pop();
    CLOSE_DISPS(play->state.gfxCtx, "", 0);
    return true;
}
