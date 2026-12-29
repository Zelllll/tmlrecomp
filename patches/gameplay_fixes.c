#include "patches.h"
#include "patch_helpers.h"
#include "transform_ids.h"

#include "actor.h"
#include "array_count.h"
#include "bgcheck.h"
#include "collision_check.h"
#include "controller.h"
#include "game_over.h"
#include "gfx.h"
#include "item.h"
#include "kaleido_manager.h"
#include "play_state.h"
#include "player.h"
#include "rumble.h"
#include "save.h"
#include "scene.h"
#include "scenes.h"
#include "seqcmd.h"
#include "sequence.h"
#include "sfx.h"
#include "transition.h"
#include "z_lib.h"

#include "overlays/actors/ovl_Obj_Switch/z_obj_switch.h"

// Fixes for TML bugs, most called from hooks in tml.toml. The vanilla glitch fixes are in vanilla_fixes.c.

s32 Player_ItemIsItemAction(s32 item1, s32 itemAction);

s32 Tml_DropFromLibraryLedge(PlayState* play) {
    return play->sceneId == SCENE_MONKTOWN_LIBRARY;
}

s32 Tml_BlockHouseBackflip(Player* player, PlayState* play, s32 direction) {
    if (player->actor.category != ACTORCAT_PLAYER || direction != PLAYER_STICK_DIR_BACKWARD) {
        return false;
    }

    s16 scene = play->sceneId;
    return scene == SCENE_KNOW_IT_ALL_BROS_HOUSE || scene == SCENE_TWINS_HOUSE || scene == SCENE_MIDOS_HOUSE ||
           scene == SCENE_SARIAS_HOUSE || scene == SCENE_LINKS_HOUSE;
}

// Player_ProcessItemButtons takes the mask off when it isn't on a C button, but it reads the buttons through
// C_BTN_ITEM, which returns ITEM_NONE for grayed out buttons. They're grayed out while climbing, crawling and
// swimming, so the mask came off. Check what's actually equipped instead.
s32 Tml_MaskOnCButton(Player* this) {
    s32 maskItemAction = this->currentMask - 1 + PLAYER_IA_MASK_KEATON;
    s32 i;

    for (i = 1; i < 4; i++) {
        if (Player_ItemIsItemAction(gSaveContext.save.info.equips.buttonItems[i], maskItemAction)) {
            return true;
        }
    }
    return false;
}

// The boss room's trade-item restriction also catches the Bunny Hood. Return -1 for the usual restriction, or
// whether enabling the hood changed the HUD button state.
s32 Tml_AllowBossBunnyHood(PlayState* play, s32 button) {
    if (play->sceneId != SCENE_HOLLOW_ROOT_KEEP_BOSS ||
        gSaveContext.save.info.equips.buttonItems[button] != ITEM_MASK_BUNNY_HOOD) {
        return -1;
    }

    s32 changed = gSaveContext.buttonStatus[button] == BTN_DISABLED;
    gSaveContext.buttonStatus[button] = BTN_ENABLED;
    return changed;
}

void Tml_BunnyClimb(Player* player) {
    if (player->currentMask == PLAYER_MASK_BUNNY) {
        player->skelAnime.playSpeed *= 2.0f;
    }
}

// The Sanctuary heart piece chest is meant to be out of reach until the Gerudos leave, but Link could squeeze past
// them. It stays shut until switch flag 7.
s32 Tml_CanOfferItem(Actor* actor, PlayState* play) {
    if ((play->sceneId == SCENE_MONKTOWN_SANCTUARY) && (actor->id == ACTOR_EN_BOX) && (actor->params == 0x07C1) &&
        !Flags_GetSwitch(play, 7)) {
        return false;
    }
    return true;
}

// The Monktown Valley baby dodongos have to explode almost on top of the boulders. Give their explosions (and
// bombs) more reach on those boulders. Called when the vanilla check found nothing.
Actor* Tml_BoulderExplosive(Actor* boulder, PlayState* play) {
    Actor* actor;

    if ((play->sceneId != SCENE_MONKTOWN_VALLEY) || (boulder->params != 0x003F)) {
        return NULL;
    }

    for (actor = play->actorCtx.actorLists[ACTORCAT_EXPLOSIVE].head; actor != NULL; actor = actor->next) {
        if ((actor->params == 1) && (Actor_WorldDistXYZToActor(boulder, actor) <= 140.0f)) {
            return actor;
        }
    }
    return NULL;
}

// TML's fences and railings are thin walls (a face with another right behind it, or a box a few units thick).
// Vanilla fences let the camera through and TML's don't. Their tops are about level with the camera's look-at point,
// so near one the camera line kept catching the top and the camera jumped in and out. Low thin walls let the camera
// through now.
#define FENCE_MAX_HEIGHT 90
#define FENCE_MAX_THICKNESS 12
#define FENCE_MAX_WALLS 1024

typedef struct LowWall {
    CollisionPoly* poly;
    f32 center[3];
    s16 lo[3];
    s16 hi[3];
} LowWall;

static LowWall sLowWalls[FENCE_MAX_WALLS];

static bool walls_back_to_back(LowWall* a, LowWall* b) {
    f32 nx = COLPOLY_GET_NORMAL(b->poly->normal.x);
    f32 ny = COLPOLY_GET_NORMAL(b->poly->normal.y);
    f32 nz = COLPOLY_GET_NORMAL(b->poly->normal.z);
    f32 facing = nx * COLPOLY_GET_NORMAL(a->poly->normal.x) + ny * COLPOLY_GET_NORMAL(a->poly->normal.y) +
                 nz * COLPOLY_GET_NORMAL(a->poly->normal.z);
    f32 depth = nx * a->center[0] + ny * a->center[1] + nz * a->center[2] + b->poly->dist;
    s32 k;

    if (facing > -0.95f || depth < -FENCE_MAX_THICKNESS || depth > 1.0f) {
        return false;
    }
    for (k = 0; k < 3; k++) {
        if (a->lo[k] > b->hi[k] + FENCE_MAX_THICKNESS || b->lo[k] > a->hi[k] + FENCE_MAX_THICKNESS) {
            return false;
        }
    }
    return true;
}

static void let_camera_through_fences(CollisionHeader* colHeader) {
    s32 count = 0;
    s32 i;
    s32 j;
    s32 k;

    for (i = 0; (i < colHeader->numPolygons) && (count < FENCE_MAX_WALLS); i++) {
        CollisionPoly* poly = &colHeader->polyList[i];
        LowWall* wall = &sLowWalls[count];
        s16* v[3];

        if (fabsf(COLPOLY_GET_NORMAL(poly->normal.y)) >= 0.25f) {
            continue;
        }
        v[0] = &colHeader->vtxList[COLPOLY_VTX_INDEX(poly->flags_vIA)].x;
        v[1] = &colHeader->vtxList[COLPOLY_VTX_INDEX(poly->flags_vIB)].x;
        v[2] = &colHeader->vtxList[poly->vIC].x;
        for (k = 0; k < 3; k++) {
            wall->lo[k] = MIN(v[0][k], MIN(v[1][k], v[2][k]));
            wall->hi[k] = MAX(v[0][k], MAX(v[1][k], v[2][k]));
            wall->center[k] = (v[0][k] + v[1][k] + v[2][k]) / 3.0f;
        }
        if (wall->hi[1] - wall->lo[1] > FENCE_MAX_HEIGHT) {
            continue;
        }
        wall->poly = poly;
        count++;
    }

    for (i = 0; i < count; i++) {
        for (j = 0; j < count; j++) {
            if ((j != i) && walls_back_to_back(&sLowWalls[i], &sLowWalls[j])) {
                sLowWalls[i].poly->flags_vIA |= COLPOLY_IGNORE_CAMERA << 13;
                break;
            }
        }
    }
}

// Collision fixes, run when a scene's collision is set up
//
// The two Keese in the grotto stump cavern are the perching kind but placed in the air over the pit, so they just
// hung there. Make them the flying kind. Runs after a room's header.
// EnFireflyType, z_en_firefly.h
#define KEESE_NORMAL 2
#define KEESE_NORMAL_PERCHED 3

void Tml_FlyingGrottoKeese(PlayState* play) {
    s32 i;

    if (play->sceneId != SCENE_DEEP_WOODS_GROTTO) {
        return;
    }
    for (i = 0; i < play->numActorEntries; i++) {
        ActorEntry* entry = &play->actorEntryList[i];

        if (entry->id == ACTOR_EN_FIREFLY && entry->params == KEESE_NORMAL_PERCHED) {
            entry->params = KEESE_NORMAL;
        }
    }
}

void Tml_FixSceneCollision(PlayState* play, CollisionHeader* colHeader) {
    CollisionPoly* polys = colHeader->polyList;

    let_camera_through_fences(colHeader);

    if (play->sceneId == SCENE_MONKTOWN_VALLEY) {
        if (colHeader->numPolygons != 1223) {
            return;
        }

        // The temple ladder has a back face right on the wall facing into the building. Rolling into the ladder gets Link
        // close enough to be pushed through the wall.
        polys[867].flags_vIA |= COLPOLY_IGNORE_ENTITY << 13;
        polys[868].flags_vIA |= COLPOLY_IGNORE_ENTITY << 13;
    } else if (play->sceneId == SCENE_MONKTOWN_SANCTUARY) {
        if (colHeader->numPolygons != 612) {
            return;
        }

        // The top room ladder only has a plain 12 unit lip at the top, so Link jumped off instead of climbing down. Make
        // the lip a ladder top (wall type 3) 20 units tall like vanilla. Surface type 0 is unused here.
        colHeader->surfaceTypeList[0] = colHeader->surfaceTypeList[polys[185].type];
        colHeader->surfaceTypeList[0].data[0] &= ~(0x1F << 21);
        colHeader->surfaceTypeList[0].data[0] |= WALL_TYPE_3 << 21;
        polys[185].type = 0;
        polys[248].type = 0;
        colHeader->vtxList[196].y = 697;
        colHeader->vtxList[198].y = 697;
    }
}

// The two ice blocks on the far side of the Sanctuary need separate saved switches.
void Tml_MonktownIceSwitch(Actor* actor, PlayState* play) {
    if (play->sceneId == SCENE_MONKTOWN_SANCTUARY && actor->room == 0 && actor->params == 0x003B) {
        actor->params = actor->home.pos.x < 0.0f ? 0x1E : 0x1F;
    }
}

// Melting this eye switch's ice opens the gate and sets switch 7. The room still loads it with the frozen bit.
void Tml_KeepWoodsEyeThawed(Actor* actor, PlayState* play) {
    if (play->sceneId == SCENE_DEEP_WOODS && actor->params == OBJSWITCH_PARAMS_EYE(OBJSWITCH_SUBTYPE_ONCE, 7, true) &&
        Flags_GetSwitch(play, 7)) {
        actor->params &= ~OBJSWITCH_FROZEN_FLAG;
    }
}

s32 Tml_IsJumpSlashLanding(Player* player) {
    return player->meleeWeaponAnimation == PLAYER_MWA_JUMPSLASH_FINISH;
}

// TML's blade beam hits as fire magic, so Peahats burn and normal Keese turn into Fire Keese.
#define ACTOR_TML_BLADE_BEAM 0x57
#define BLADE_BEAM_PARAMS 0xDEAD
#define PEAHAT_DMG_REACT_ATTACK 0
#define PEAHAT_DMG_REACT_FIRE 12

static bool is_blade_beam(Actor* attacker) {
    return attacker != NULL && attacker->id == ACTOR_TML_BLADE_BEAM && (u16)attacker->params == BLADE_BEAM_PARAMS;
}

void Tml_AimBladeBeam(Actor* beam, PlayState* play) {
    Player* player = GET_PLAYER(play);
    if (!is_blade_beam(beam) || player == NULL || player->zTargetActiveTimer < 5 ||
        (player->stateFlags1 & (PLAYER_STATE1_TALKING | PLAYER_STATE1_LOCK_ON_FORCED_TO_RELEASE))) {
        return;
    }

    Actor* target = player->focusActor;
    if (target == NULL || target->update == NULL || !(target->flags & ACTOR_FLAG_ATTENTION_ENABLED)) {
        return;
    }
    // TML's Keese are in the enemy category but missing the hostile flag for Link's combat stance.
    if (target->category != ACTORCAT_ENEMY && target->category != ACTORCAT_BOSS &&
        !(target->flags & ACTOR_FLAG_HOSTILE)) {
        return;
    }

    // The beam travels along local -Z. Aim it once from the sword tip on spawn.
    s16 yaw = Math_Vec3f_Yaw(&beam->world.pos, &target->focus.pos) + 0x8000;
    s16 pitch = -Math_Vec3f_Pitch(&beam->world.pos, &target->focus.pos);
    beam->world.rot.x = beam->shape.rot.x = pitch;
    beam->world.rot.y = beam->shape.rot.y = yaw;
}

void Tml_MoveBladeBeamVertically(Actor* beam, f32 forwardStep) {
    if (beam->world.rot.x != 0) {
        beam->world.pos.y -= Math_SinS(beam->world.rot.x) * forwardStep;
    }
}

RECOMP_PATCH void CollisionCheck_ApplyDamage(PlayState* play, CollisionCheckContext* colChkCtx, Collider* col,
                                             ColliderElement* elem) {
    DamageTable* tbl;
    f32 damage;

    if (col->actor == NULL || !(col->acFlags & AC_HIT)) {
        return;
    }
    if (!(elem->acElemFlags & ACELEM_HIT) || elem->acElemFlags & ACELEM_NO_DAMAGE) {
        return;
    }

    tbl = col->actor->colChkInfo.damageTable;
    if (tbl == NULL) {
        damage = (f32)elem->acHitElem->atDmgInfo.damage - elem->acDmgInfo.defense;
        if (damage < 0) {
            damage = 0;
        }
    } else {
        s32 i;
        u32 flags = elem->acHitElem->atDmgInfo.dmgFlags;

        if (col->actor->id == ACTOR_EN_FIREFLY && flags == DMG_MAGIC_FIRE && is_blade_beam(col->ac)) {
            flags = DMG_SLASH_KOKIRI;
        }
        for (i = 0; i < 32; i++, flags >>= 1) {
            if (flags == 1) {
                break;
            }
        }

        damage = tbl->table[i] & 0xF;
        col->actor->colChkInfo.damageReaction = tbl->table[i] >> 4 & 0xF;
        if (col->actor->id == ACTOR_EN_PEEHAT && col->actor->colChkInfo.damageReaction == PEAHAT_DMG_REACT_FIRE &&
            is_blade_beam(col->ac)) {
            col->actor->colChkInfo.damageReaction = PEAHAT_DMG_REACT_ATTACK;
        }
    }
    if (!(col->acFlags & AC_HARD)) {
        col->actor->colChkInfo.damage += damage;
    }
}

// Cojiro carried through a loading zone. TML puts it down next to Link in the new scene and he has to pick it up
// again, so put it straight back in his hands like a finished pickup. In the ranch TML leaves it with Malon, who has
// Cojiro next to her, so bring it over from wherever it is.
#define CARRY_SEARCH_FRAMES 40
// TML marks Cojiro with this health and its own carry code checks it
#define COJIRO_MARK 0x77
// gKaleidoMgrOverlayTable[KALEIDO_OVL_PLAYER_ACTOR].loadedRamAddr, and the player overlay's start
#define PLAYER_OVL_LOADED_ADDR 0x8012D1BC
#define PLAYER_OVL_VRAM 0x80832210
// func_80835688 in the player overlay, the carry pose on Link's upper body once something's in his hands
#define PLAYER_CARRY_POSE_VRAM 0x80835688

typedef void (*PlayerCarryPose)(Player* player, PlayState* play);

static bool sCarriedCojiro;
static s32 sCarrySearch;
static u32 sLastFrames;

static bool is_cojiro(Actor* actor) {
    return actor != NULL && actor->id == ACTOR_EN_NIW && actor->colChkInfo.health == COJIRO_MARK;
}

#define COJIRO_REACH_XZ 80.0f
#define COJIRO_REACH_Y 20.0f
// Carry offers compare the direction from the actor to Link against Link's facing. Normal ones only take what's
// within 45 degrees of straight ahead, Cojiro gets 67.
#define COJIRO_FACING 0x5000

static bool facing_cojiro(Player* player, Actor* actor) {
    s16 yaw = actor->yawTowardsPlayer - player->actor.shape.rot.y;
    return ABS(yaw) > COJIRO_FACING;
}

static bool cojiro_in_reach(Actor* actor) {
    return actor->xzDistToPlayer < COJIRO_REACH_XZ && fabsf(actor->yDistToPlayer) < COJIRO_REACH_Y;
}

s32 Tml_OfferCojiroCarry(Actor* actor, PlayState* play) {
    Player* player = GET_PLAYER(play);

    if (!is_cojiro(actor) || !facing_cojiro(player, actor)) {
        return -1;
    }
    if (cojiro_in_reach(actor) && player->interactRangeActor == NULL && player->getItemDirection > COJIRO_FACING) {
        player->getItemDirection = COJIRO_FACING;
    }
    return Actor_OfferGetItem(actor, play, GI_NONE, COJIRO_REACH_XZ, COJIRO_REACH_Y);
}

__attribute__((noinline)) static Actor* find_cojiro(PlayState* play) {
    Actor* actor;

    for (actor = play->actorCtx.actorLists[ACTORCAT_PROP].head; actor != NULL; actor = actor->next) {
        if (is_cojiro(actor) && actor->parent == NULL && actor->update != NULL) {
            return actor;
        }
    }
    return NULL;
}

// Malon can be talked to from any side and Cojiro sits next to her, so A kept talking to her instead of picking it
// up. While Cojiro is loose and in reach she doesn't offer talk unless Link targets her.
void Tml_PrioritizeCojiro(Player* player, PlayState* play) {
    Actor* talk = player->talkActor;
    Actor* cojiro;

    if (play->sceneId != SCENE_CLUCK_CLUCK_RANCH || talk == NULL || talk->id != ACTOR_EN_MA1 ||
        player->focusActor == talk || (talk->flags & ACTOR_FLAG_TALK_OFFER_AUTO_ACCEPTED) ||
        player->heldActor != NULL) {
        return;
    }
    cojiro = find_cojiro(play);
    if (cojiro != NULL && cojiro_in_reach(cojiro)) {
        player->talkActor = NULL;
    }
}

// TML's Cojiro respawn (code1_80601000) puts it down next to Link on the first frame after a scene or room
// change. It reads a frame count the rest of code1 kept, which patches/hourglass.c replaced, so it's kept here.
#define TML_ROOM_FRAMES 0x80609FF0 // u16, frames since the change, stops at 169
#define TML_ROOM_KEY 0x80609FF2    // u16, scene | room << 4
#define TML_ROOM_FRAMES_MAX 169

// Link's update, right before code1_80601000
void Tml_CountRoomFrames(PlayState* play) {
    u16* frames = (u16*)TML_ROOM_FRAMES;
    u16* key = (u16*)TML_ROOM_KEY;
    u16 now = play->sceneId | ((u8)play->roomCtx.curRoom.num << 4);

    if (*key != now) {
        *key = now;
        *frames = 0;
    }
    if (*frames < TML_ROOM_FRAMES_MAX) {
        (*frames)++;
    }
}

static void put_in_hands(PlayState* play, Player* player, Actor* actor) {
    PlayerCarryPose carry_pose =
        (PlayerCarryPose)(*(u32*)PLAYER_OVL_LOADED_ADDR + (PLAYER_CARRY_POSE_VRAM - PLAYER_OVL_VRAM));

    // brought over to Link, with its home set to where he is so it doesn't wander back after it's put down
    actor->world.pos = player->actor.world.pos;
    actor->prevPos = player->actor.world.pos;
    actor->home.pos = player->actor.world.pos;
    player->heldActor = actor;
    player->interactRangeActor = actor;
    player->actor.child = actor;
    actor->parent = &player->actor;
    actor->bgCheckFlags &=
        ~(BGCHECKFLAG_GROUND | BGCHECKFLAG_GROUND_TOUCH | BGCHECKFLAG_GROUND_LEAVE | BGCHECKFLAG_WALL |
          BGCHECKFLAG_CEILING | BGCHECKFLAG_WATER | BGCHECKFLAG_WATER_TOUCH | BGCHECKFLAG_GROUND_STRICT);
    player->unk_3BC.y = 0;
    player->stateFlags1 |= PLAYER_STATE1_CARRYING_ACTOR;
    carry_pose(player, play);
}

// start of Play_Update, while the game runs
void Tml_CarryAcrossScenes(PlayState* play) {
    Player* player = GET_PLAYER(play);

    if (player == NULL) {
        return;
    }
    // new scene, new count
    if (play->state.frames < sLastFrames) {
        sCarrySearch = sCarriedCojiro ? CARRY_SEARCH_FRAMES : 0;
    }
    sLastFrames = play->state.frames;

    if (sCarrySearch > 0) {
        Actor* cojiro;

        sCarrySearch--;
        if (player->heldActor != NULL) {
            sCarrySearch = 0;
        } else if ((cojiro = find_cojiro(play)) != NULL) {
            put_in_hands(play, player, cojiro);
            sCarrySearch = 0;
        }
    }
    sCarriedCojiro = (player->stateFlags1 & PLAYER_STATE1_CARRYING_ACTOR) && is_cojiro(player->heldActor);
}

// Saria's door, TML's own actor. Once Saria's Song opens it, it sinks into the ground in a short cutscene with no
// puzzle chime. Play the chime the frame it finishes sinking. The cutscene leaves Link where he played, which can
// be right against the door and outside its fixed camera, so move him back into view when the camera cuts to it.
#define ACTOR_SARIA_DOOR 0x01D1
#define SARIA_DOOR_TIMER(door) (*(s32*)((u8*)(door) + 0x168))
#define SARIA_DOOR_STATE(door) (*(s8*)((u8*)(door) + 0x16C))
#define SARIA_DOOR_SINKING 2

static bool sSariaDoorSinking;
static bool sSariaDoorMovedLink;
static s16 sSariaDoorScene = -1;

static void step_back_from_saria_door(PlayState* play, Actor* door) {
    static Vec3f sWatchSpot = { 1092.0f, 268.0f, -1340.0f };
    Player* player = GET_PLAYER(play);
    s16 yaw;

    if (Math_Vec3f_DistXZ(&player->actor.world.pos, &door->home.pos) >=
        Math_Vec3f_DistXZ(&sWatchSpot, &door->home.pos)) {
        return;
    }
    player->actor.world.pos.x = sWatchSpot.x;
    player->actor.world.pos.z = sWatchSpot.z;
    yaw = Math_Vec3f_Yaw(&player->actor.world.pos, &door->home.pos);
    player->actor.shape.rot.y = player->actor.world.rot.y = player->yaw = yaw;
}

// start of Play_Update, while the game runs
void Tml_SariaDoorChime(PlayState* play) {
    Actor* door = NULL;
    Actor* actor;

    if (play->sceneId != sSariaDoorScene) {
        sSariaDoorScene = play->sceneId;
        sSariaDoorSinking = false;
        sSariaDoorMovedLink = false;
    }
    for (actor = play->actorCtx.actorLists[ACTORCAT_BG].head; actor != NULL; actor = actor->next) {
        if (actor->id == ACTOR_SARIA_DOOR && actor->update != NULL) {
            door = actor;
            break;
        }
    }
    if (door != NULL) {
        // first frame sinking, the one the camera cuts to
        if (!sSariaDoorMovedLink && SARIA_DOOR_STATE(door) == SARIA_DOOR_SINKING && SARIA_DOOR_TIMER(door) > 0) {
            sSariaDoorMovedLink = true;
            step_back_from_saria_door(play, door);
        }
        if (door->world.pos.y < door->home.pos.y - 1.0f) {
            sSariaDoorSinking = true;
        }
    } else if (sSariaDoorSinking) {
        sSariaDoorSinking = false;
        Sfx_PlaySfxCentered(NA_SE_SY_CORRECT_CHIME);
    }
}

// code1 has the play state at a fixed address and these hooks get no arguments
#define TML_PLAY ((PlayState*)0x80212020)

static s32 sRewindFrames;
s32 Hourglass_IsRewinding(void);

void Tml_MazeWarp(PlayState* play, Input* input);
s32 Hourglass_Frame(PlayState* play, Input* input);

// While carrying something Link ignores his items, and C left, down and right put it down or throw it like A and
// B. A C button with a mask still toggles the mask like with empty hands, and the press is eaten.
static void mask_while_carrying(PlayState* play, Input* input) {
    static const u16 cButtons[] = { BTN_CLEFT, BTN_CDOWN, BTN_CRIGHT };
    Player* player = GET_PLAYER(play);
    s32 i;

    if (player == NULL || !(player->stateFlags1 & PLAYER_STATE1_CARRYING_ACTOR) || player->heldActor == NULL ||
        (player->stateFlags1 & (PLAYER_STATE1_10 | PLAYER_STATE1_29))) {
        return;
    }
    for (i = 0; i < ARRAY_COUNT(cButtons); i++) {
        s32 item = C_BTN_ITEM(i);

        if (CHECK_BTN_ALL(input->press.button, cButtons[i]) && item >= ITEM_MASK_KEATON && item <= ITEM_MASK_TRUTH) {
            input->press.button &= ~cButtons[i];
            if (player->currentMask != PLAYER_MASK_NONE) {
                player->currentMask = PLAYER_MASK_NONE;
            } else {
                player->currentMask = item - ITEM_MASK_KEATON + PLAYER_MASK_KEATON;
            }
            Actor_PlaySfx(&player->actor, NA_SE_PL_CHANGE_ARMS);
            return;
        }
    }
}

// Replaces code1_80600E00, once a frame before Link's update with the input it's about to use. The Deep Woods maze
// moves Link through its tunnels here (patches/maze_warp.c), the hourglass records history or carries him back
// (patches/hourglass.c), and masks toggle while carrying. Returns true to skip the rest of Link's update while the
// hourglass carries him.
s32 Tml_HourglassFrame(Input* input) {
    s32 carried;

    Tml_MazeWarp(TML_PLAY, input);
    carried = Hourglass_Frame(TML_PLAY, input);
    if (Hourglass_IsRewinding()) {
        sRewindFrames = 2;
    } else if (sRewindFrames > 0) {
        sRewindFrames--;
    }
    mask_while_carrying(TML_PLAY, input);
    return carried;
}

// TML's code1 replaces the wall push in Actor_UpdateBgCheckInfo (copying the pushed out position into world.pos)
// with code1_80602C80, which skipped it whenever TML moved Link by setting his position, and on every room change and
// void out too. Running or rolling across a room boundary into a wall or fence then put Link inside or through it.
// Now only the hourglass rewind (patches/hourglass.c) skips the push, while it carries Link over ground he already
// walked and the frame after. The black plane warp is in patches/maze_warp.c and moves prevPos with Link, so it
// needs no gap. Runs in place of code1_80602C80.
void Tml_WallPush(Vec3f* pos, Vec3f* pushed) {
    if (sRewindFrames > 0) {
        return;
    }
    Math_Vec3f_Copy(pos, pushed);
}

// Two Deku Grove trees were placed 7 to 8 units above the slope they stand on. Runs after a room's header.
void Tml_GroundDekuGroveTrees(PlayState* play) {
    s32 i;

    if (play->sceneId != SCENE_DEKU_GROVE) {
        return;
    }
    for (i = 0; i < play->numActorEntries; i++) {
        ActorEntry* entry = &play->actorEntryList[i];

        if (entry->id != ACTOR_EN_WOOD02) {
            continue;
        }
        if (entry->pos.x == 1386 && entry->pos.y == -111 && entry->pos.z == 1484) {
            entry->pos.y = -120;
        } else if (entry->pos.x == 424 && entry->pos.y == -184 && entry->pos.z == 22) {
            entry->pos.y = -194;
        }
    }
}

// floating tree by the cow
void Tml_GroundKasutoTree(Actor* tree, PlayState* play) {
    if (play->sceneId == SCENE_MONKTOWN_VALLEY && tree->home.pos.x == -1624.0f && tree->home.pos.z == 3260.0f) {
        tree->shape.yOffset = -5.0f;
    }
}

// The spin from turning the stick around has no sword sound. The game plays it from the spin attack effect, which
// TML replaced with its own that only makes a sound for the charged spin's blade beam. These are the sounds the game
// plays for a quick spin. Called at the start of func_80837530, which a quick spin enters with PLAYER_STATE2_17 set.
void Tml_QuickSpinSound(PlayState* play, Player* player) {
    if ((player->stateFlags2 & PLAYER_STATE2_17) && player->actor.category == ACTORCAT_PLAYER) {
        SFX_PLAY_AT_POS(&player->actor.projectedPos, NA_SE_IT_ROLLING_CUT);
        SFX_PLAY_AT_POS(&player->actor.projectedPos, NA_SE_IT_SWORD_SWING_HARD);
    }
}

// Masks are drawn after Link's skeleton with their own matrices (the head, and the bunny hood's ears), outside any
// limb's group. Left untagged, RT64 paired them up between frames by how they looked, so the hood and its ears
// jittered at high framerates while Link moved. Pushed in Player_DrawGameplay before the mask and popped after.
#define PLAYER_MASK_GROUP 0x80

void Tml_PushMaskGroup(GraphicsContext* gfxCtx, Player* player) {
    gfxCtx->polyOpa.p = actor_push_self_group(gfxCtx->polyOpa.p, &player->actor, PLAYER_MASK_GROUP, false);
}

void Tml_PopMaskGroup(GraphicsContext* gfxCtx) {
    gEXPopMatrixGroup(gfxCtx->polyOpa.p++, G_MTX_MODELVIEW);
}
