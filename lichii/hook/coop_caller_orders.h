// SPDX-License-Identifier: GPL-3.0-or-later
//
// The order of every caller of game functions at the svc cave (CoopSvc::AddCaller, CoopCallers::Add): the puppet
// director first, then these, lowest first, each its own number. Callers with the same number used to run in the
// order they were registered, so a clash (drops, grass cuts and the clock all at 40; room-objects' switch holds and
// down-but-not-out's body both at 48) made the order depend on start-up. Every AddCaller takes its order from here;
// the static_assert below and tests/lichii/caller_orders_test.cpp (which reads this file and every AddCaller in the
// hook) fail the build on a number used twice or a caller with an order of its own.
#pragma once

#include <array>
#include <cstddef>

namespace CoopCallerOrders {

inline constexpr int kSpawn = 10;         // spawn copies (coop_spawn.cpp)
inline constexpr int kShotReflect = 11;   // row 177: shots another player sent back (coop_spawn.cpp, coop_shot_reflect.h)
inline constexpr int kFairy = 20;         // fairies (coop_fairy.h)
inline constexpr int kMover = 30;         // the objects' mover (coop_objects.cpp)
inline constexpr int kDrops = 40;         // drops, after the mover (coop_drops.cpp)
inline constexpr int kGrass = 41;         // the others' field grass cuts (coop_objects.cpp, coop_world.h)
inline constexpr int kTime = 42;          // the clock, after the objects (coop_time.cpp)
inline constexpr int kBrainState = 43;      // row 149: a boss made ours takes its old owner's move state, before the boss table (coop_brain_state.h)
inline constexpr int kSwitchStand = 44;  // ai-switches: another player on our step switch (coop_lift_ride.h)
inline constexpr int kBossTable = 45;     // after the drops, before the boss rooms (coop_boss_native.h)
inline constexpr int kBossOrders = 46;    // row 222: the owner's battle manager orders into our copies (coop_boss_orders.h)
inline constexpr int kLiftRide = 47;      // jabu-lifts #65 (coop_lift_ride.h)
inline constexpr int kDbnoBody = 48;      // down but not out: our downed Link (coop_dbno_body.h)
inline constexpr int kSwitchShare = 49;   // room-objects: another player's timed switch held on ours
inline constexpr int kBossRooms = 50;     // boss rooms (coop_boss_game.cpp)
inline constexpr int kBossShots = 51;     // Twinrova hand-over: her bullets' wakes read (coop_boss_shots.h)
inline constexpr int kBossShooter = 52;   // rows 222, 286: the owner's boss shots made on our copies (coop_boss_shooter_table.h); 51 is PR 335's
inline constexpr int kBossAim = 53;       // A261: who our bosses and enemies go at (CoopBoss::AimFrame, coop_objects.cpp)
inline constexpr int kHorseLives = 54;    // the others' horse copies' Life held alive (PublishHorseLives, coop_objects.cpp)
inline constexpr int kEventResult = 58;   // row 98(2): our asker's result of another player's gimmick event (coop_hook.cpp)
inline constexpr int kEyeSwitch = 59;     // deku-switches: before the live events' requester (coop_hook.cpp)
inline constexpr int kLiveEvents = 60;    // live events' requester (coop_hook.cpp)
inline constexpr int kTeleportEvent = 61; // after the live events (coop_teleport_game.cpp)
inline constexpr int kScrubs = 62;        // issue 149 (coop_objects.cpp)
inline constexpr int kCounters = 63;      // the pause counters' ring (coop_objects.cpp)
inline constexpr int kStory = 64;         // issue 171: shared quest steps (coop_hook.cpp)
inline constexpr int kHorseCall = 65;     // row 294: Epona registered by co-op mid-area, the horse manager asked (coop_horse_call.h)
inline constexpr int kOcarinaEquip = 66;  // rows 93/103: the shared ocarina's equip (coop_hook.cpp)
inline constexpr int kPvpShield = 67;     // phase 4: the _Pvp copies' Life held alive (coop_objects.cpp, gap 7)
inline constexpr int kTestDress = 68;     // test only: `dress` asks the game's own equip for our Link (coop_hook.cpp)
inline constexpr int kKeptShield = 69;    // row 160 (b): kept kills' copies held unhittable (coop_objects.cpp)
inline constexpr int kLifeGauge = 70;     // row 238: HUD gauges refreshed after co-op life writes (coop_life_gauge.h)
inline constexpr int kEmote = 71;         // our Link's gesture and the Navis' calls (coop_emote_body.h)
inline constexpr int kEnemyForms = 72;    // row 342: our enemy form, after the spawn copies made it (coop_enemy_forms_game.h)
inline constexpr int kFormCopies = 73;    // row 342 P3: the others' forms' copies, after the spawn copies made them (coop_form_copies_game.h)
inline constexpr int kPvpBlade = 74;      // gap 4: the _Pvp copies' swords' attack layer (coop_objects.cpp)
inline constexpr int kHeldGravity = 75;   // carry-held-grav: our Link's gravity 0 while the carrier copy's Lifter holds it (coop_objects.cpp HeldGravityStep)
// 76 stays reserved: lift-anim-0131's carried pose of our own Link, removed by design-carry-free-actions P3 (the held
// Link plays the game's own Wait and items).
// 77 stays reserved: lift-throw-0131-2's throw order, no AddCaller since row 402 (the throw is a moving hold).
inline constexpr int kLiftHeldStill = 78; // row 419: our Link's Liftable gate (LiftGateStep, coop_objects.cpp); no speed or put
inline constexpr int kPvpStun = 79;       // design-pvp-nut-stun: a nut's stun of our Link, Paralyze then Wait (coop_pvp_stun_game.h)
inline constexpr int kHookState = 80;     // fix-carry-hookshot-pull: our held Link's hook state, the game's own query (coop_objects.cpp HookStateCaller)
inline constexpr int kFormScream = 81;    // fix-redead-ability-effects-0141: our ReDead / Gibdo form's scream stuns real enemies (coop_form_scream_game.h)
inline constexpr int kHvProbe = 82;       // Heroes vs Villains step 0: the probe's hide, place and resume (coop_hv_probe.h)
inline constexpr int kHvGame = 83;        // Heroes vs Villains step 3: the possession's hide, carry, place and resume (coop_heroes_villains_game.h)
inline constexpr int kSwordEquip = 85;    // fix-chest-item-not-shared-0143: another player's Kokiri Sword equipped (coop_hook.cpp)
inline constexpr int kHvSpirit = 84;      // Heroes vs Villains step 3: a spirit's hide, flight and unseen (coop_hv_spirit_game.h)
inline constexpr int kRogueEffects = 86;  // Trial of Courage P0a: the Effect Runner's fires, after the spawn copies (coop_rogue_effects_game.h)
inline constexpr int kFormSwapEffect = 87;  // design-form-swap-effect-0143: the swap swirl + sound on our Link (coop_form_swap_effect.h)
inline constexpr int kFormSwapCopies = 88;  // design-form-swap-effect-0143 phase 2: the same on the others' Link copies (coop_form_copies_game.cpp)
inline constexpr int kEnemySound = 89;    // build-sync-net-lanes-0144 P3: the owners' enemy sounds on our copies (coop_enemy_sound.h)
inline constexpr int kBossGuard = 90;     // design-boss-owner-model-0144 P2: boss copies held unhittable with their owner's (coop_boss_guard.h)
inline constexpr int kBurnLook = 91;      // design-rogue-stun-burn-0145 B1: an enemy's own Chemical_Fire while Burning is on (coop_burn_look.h)
inline constexpr int kTorchFlame = 92;    // sync-holes p6: another player's torch lit on ours (coop_torch_flame.h)
inline constexpr int kObstacleEnd = 93;   // issue 177: a taken obstacle asked for its own end (coop_obstacle_end.h)
inline constexpr int kGsItem = 94;        // a randomizer's Gold Skulltula item ended after its get event (coop_gs_item.h)
inline constexpr int kBossLook = 95;      // fix-twinrova-beam: boss copies' bones turned where their owner's are (coop_boss_look.h)
inline constexpr int kTimeBlock = 96;     // a loaded Song of Time sign switched as another player's (coop_time_block.h)
inline constexpr int kRogueFx = 97;       // design-element-fx-0152 P2 (dev): the element band's effect sets (coop_rogue_fx.h)
inline constexpr int kRoguePropFlame = 98;  // design-trial-six-merge-0153: a Trial run's own torches (coop_rogue_prop_game.h)
inline constexpr int kRogueChestLid = 99;   // design-trial-spoils-chests-0153: the run's chest, its lid (coop_rogue_chest_lid.h)
inline constexpr int kSwitchLook = 101;     // switch-look: another player's pressed switch looks pressed on ours (coop_switch_look.h)

inline constexpr int kSavedFights = 100;   // A256: a save's quest steps put right with no session (coop_hook.cpp)
inline constexpr int kArmCut = 102;         // NEXT2-215: Barinade's arm cut before we came (coop_arm_cut.h)
inline constexpr int kPartItems = 103;      // NEXT2-342: which item of her holder each of Barinade's parts is (coop_arm_cut.h)

inline constexpr std::array kAll{kSpawn,     kShotReflect, kFairy,       kMover,     kDrops,   kGrass,        kTime,
                                 kSwitchStand, kBrainState, kBossTable, kBossOrders, kLiftRide,    kDbnoBody,  kSwitchShare, kBossRooms, kBossShots, kBossShooter, kBossAim, kHorseLives, kEventResult, kEyeSwitch,
                                 kLiveEvents, kTeleportEvent, kScrubs, kCounters, kStory,      kHorseCall, kOcarinaEquip, kPvpShield,
                                 kTestDress, kKeptShield, kLifeGauge, kEmote, kEnemyForms, kFormCopies, kPvpBlade,
                                 kHeldGravity, kLiftHeldStill, kPvpStun, kHookState, kFormScream, kHvProbe, kHvGame, kHvSpirit, kSwordEquip,
                                 kRogueEffects, kFormSwapEffect, kFormSwapCopies, kEnemySound, kBossGuard, kBurnLook, kTorchFlame,
                                 kObstacleEnd, kGsItem,   kBossLook, kRogueFx, kRoguePropFlame,
                                 kRogueChestLid, kSavedFights, kSwitchLook, kTimeBlock, kArmCut, kPartItems};

constexpr bool Unique() {
    for (std::size_t i = 0; i < kAll.size(); ++i) {
        if (kAll[i] <= 0) return false;  // 0 is the puppet director's
        for (std::size_t j = 0; j < i; ++j) {
            if (kAll[i] == kAll[j]) return false;
        }
    }
    return true;
}
static_assert(Unique(), "two callers share an order (coop_caller_orders.h)");

}  // namespace CoopCallerOrders
