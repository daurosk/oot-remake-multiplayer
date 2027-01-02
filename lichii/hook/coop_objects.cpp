// SPDX-License-Identifier: GPL-3.0-or-later
//
// LICHII_COOP_DEBUG_OBJECTS=1: logs the game's actors as they come and go,
// and enemy life, for docs/objects.md ("Live check").
//
// The actor list, read live (build e0f3ccfaf50065ae):
//   manager  = [main + 0x4e91888]
//   head     = [manager + 0x118] + 0x670, a circular doubly linked list;
//              the u32 at head + 0x10 is its length
//   node     = {next +0, prev +8, owner +0x10}; an actor's own node is at
//              actor + 0x538, so owner == node - 0x538 for actors (a few
//              other objects share the list and are skipped)
// Actor fields: name char* +0x260, state u32 +0x2c, position 3 x f32 +0x31c,
// placement hash u64 at [+0x3d8] + 0x88 (~0 for actors the game made),
// life component = [[+0x270] + 0x2b8], life s32 at [life + 0x1c10] + 8,
// max at [life + 0x1c18] + 8.
//
// LICHII_COOP_OBJECTS_CHEAT=1 (test only, for the stage 5 live checks): keeps
// the bow, the small quiver with 30 arrows, the small bomb bag and 20 bombs in
// the local player's pouch, topped up once a second through the game's own
// flag write queue (docs/items.md hashes). It touches nothing else.
//
// LICHII_COOP_OBJECTS (on unless =0, coop_core_switches.h) shares enemies with
// the other games (Share and OnEvent below; the rules are in
// coop_objects_sync.h). With it:
// - copies we do not own are placed every game frame where the owner's enemy
//   was, by the game's own setter on its calc thread (Mover; needs the svc
//   cave, so LICHII_COOP_PUPPET or LICHII_COOP_SPAWN on, the default);
//   LICHII_COOP_OBJECTS_POSE=0 stops it;
// - a pickup another game took (a key64 flag set to 1) is deleted here;
// - a life a copy must lose is given to the game as damage (added to the s32
//   at Life + 0x228, which the Life step 0x49d8c0 sums into Life + 0x1cb0 and
//   takes off life), so the game reacts to it as to a hit;
//   that alone is not taken (LICHII_COOP_OBJECTS_HURT=1 still tries it), so
//   an enemy gets a whole hit record (kHitTemplate; on by default,
//   LICHII_COOP_OBJECTS_HIT_REPLAY=0 writes life directly instead);
// - a copy near our Link whose own AI plays another animation than its
//   owner's is asked for (issue 132; LICHII_COOP_OBJECTS_WAKE=0 stops it);
// LICHII_COOP_OBJECTS_TEST_DRIVE=1 (two-game tests only): on the game that
// LICHII_COOP_OBJECTS_TEST_TAKE=<hex key> (tests only): on player 2's game,
// 3 s after sharing starts, acts as if that 64-bit placement key arrived
// set to 1, so the actor with that placement hash is deleted here.
// owns it (player 1 only), one enemy (a ReDead if there is one) is held 3 m in front of our
// player, swaying 1.5 m side to side, and hurt by 1 every 4 s through the
// damage field. The other game's copy should do the same on its screen.
//
// This runs on the present thread while the guest runs, so a walk can see the
// list mid-change. A walk whose length differs from the head's count is
// dropped, and an actor counts as gone only when two walks in a row miss it.

#include "coop_objects.h"
#include "coop_hv_side_game.h"
#include "coop_hv_seek.h"
#include "coop_smooth_stats.h"  // design-sync-smoothness-0152 P0
#include "coop_boss_bones.h"  // design-boss-copies-0152 P5
#include "coop_actor_live.h"  // fix-crash-gohma-fight-update-0152
#include "coop_made_diff.h"  // fix-title-stuck-quiet-0144: the always-on made count (Collect)
#include "coop_child_probe.h"
#include "coop_mirror_bodies_game.h"  // design-boss-darklink-morpha-0144 B2: our Dark Link for the others
#include "coop_drops.h"  // design-drop-owner-roll-0142 P1: the verdict table (CoopDrops::Makers)
#include "coop_magic_record.h"
#include "coop_dungeon.h"
#include "coop_life_gauge.h"
#include "coop_shield_shots.h"
#include "coop_strike.h"
#include "coop_enhance_game.h"
#include "coop_ganon_arms.h"
#include "coop_ganon_arrows.h"
#include "coop_ganon_sword.h"
#include "coop_ganon_down_time.h"
#include "coop_ganon_endure.h"
#include "coop_ganon_final.h"
#include "coop_ganon_helpers.h"
#include "coop_ganon_raid.h"
#include "coop_ganon_shock.h"
#include "coop_ganon_parts.h"
#include "coop_boss_rings_game.h"
#include "coop_bongo_hands.h"
#include "coop_gohma_brood.h"
#include "coop_boss_pieces.h"
#include "coop_gold_mode.h"
#include "coop_gs_item.h"
#include "coop_caller_orders.h"
#include "coop_boss.h"
#include "coop_hit_kept.h"
#include "coop_hit_replay.h"
#include "coop_presence_gates.h"
#include "coop_digest.h"
#include "coop_boss_ask.h"  // fix-gohma-one-starter-0152: TakeHeldAppears
#include "coop_every.h"
#include "coop_event_result.h"
#include "coop_cheat_items.h"
#include "coop_colors.h"
#include "coop_status.h"  // design-enemy-status-looks P0
#include "coop_enhance_game.h"
#include "coop_fight_count.h"
#include "coop_stun_start.h"  // fix-boss-guest-stun-0152
#include "coop_flags.h"
#include "coop_hit_window.h"  // design-boss-copies-0152 P7
#include "coop_own_hit.h"     // design-sync-all-0152 S4
#include "coop_hold.h"
#include "coop_horse_guard.h"
#include "coop_actor_events.h"
#include "coop_boss_native.h"
#include "coop_boss_guard.h"
#include "coop_boss_fields.h"
#include "coop_weak_point_log.h"  // build-boss-weak-points-p0-0152: log lines only
#include "coop_boss_look.h"
#include "coop_burn_look_game.h"
#include "coop_boss_sisters.h"
#include "coop_boss_sisters_hold.h"
#include "coop_painting_ride.h"
#include "coop_brain_state.h"
#include "coop_boss_orders.h"
#include "coop_boss_shooter_table.h"
#include "coop_boss_aim.h"  // design-boss-rally-0151 P-C: Board().Self()
#include "coop_boss_down.h"
#include "coop_boss_down_game.h"
#include "coop_boss_tail.h"
#include "coop_boss_tail_game.h"
#include "coop_boss_fights.h"  // whether a fight has the multiplayer changes
#include "coop_boss_group.h"
#include "coop_boss_rally.h"  // design-boss-rally-0151 P-C
#include "coop_enemy_shots.h"
#include "coop_boss_shots.h"
#include "coop_difficulty.h"
#include "coop_rogue_run.h"            // RunOn: a Trial's fights are the game's own (FightCount)
#include "coop_rogue_effects_game.h"  // Trial of Courage: DevOn (LICHII_COOP_ROGUE_DEV)
#include "coop_rogue_items.h"         // ShotCauseOfWord: which shot of ours a hit record names (PvP's copy hits)
#include "coop_rogue_items_game.h"    // design-rogue-item-upgrades-0144 P2: our item hit's cause (TakeHitCause)
#include "coop_rogue_spawn.h"         // Trial of Courage P0: the dev command's made enemies
#include "coop_rogue_prop_game.h"     // design-trial-six-merge-0153: a run's torches, chests and pots
#include "coop_rogue_boss.h"          // design-rogue-bosses B0: the run's mini-bosses (no scene, the death rule)
#include "coop_native_guard.h"        // design-rogue-bosses B0: an actor's starter key (kActorUnit, kActorId)
#include "coop_rogue_director.h"      // Trial of Courage P1: the run's waves (design-rogue-hordes phase 1)
#include "coop_rogue_elite.h"         // Trial of Courage P2: an elite's percents
#include "coop_story_elite.h"         // elites in the story: the pick, their percents
#include "coop_rogue_arena.h"         // Trial of Courage field arena F1: the circle's edge rule, rolls as run enemies
#include "coop_time.h"                // field arena F2: the night swap reads the game's clock (ClockSeconds)
#include "coop_teleport.h"            // Grounded: where our Link stood on the floor (the rogue's learned points)
#include "coop_shooter_probe.h"
#include "coop_stance.h"
#include "coop_puppet.h"
#include "coop_playtest.h"             // the bridge's frame count, for the brood's log lines
#include "coop_joint_costs.h"
#include "coop_shop_sale.h"
#include "coop_shot_reflect.h"
#include "coop/host/mirror_shield.hpp"
#include "coop_hv_mode.h"
#include "coop_hv_side_game.h"
#include "coop_pvp.h"
#include "coop_pvp_game.h"
#include "coop_pvp_native.h"
#include "coop_horse_hit.h"
#include "coop_heroes_villains_game.h"
#include "coop_hv_probe.h"
#include "coop_hv_side.h"             // story elites: the players' numbers
#include "coop_hv_side_game.h"        // story elites: the Heroes in the session
#include "coop_hv_spirit_game.h"
#include "coop_ride.h"
#include "coop_pvp_native_game.h"
#include "coop_form_freeze.h"  // Heroes vs Villains: the ice arrow's freeze of our form
#include "coop_hv_mode.h"
#include "coop_pvp_stun.h"  // kPvpHitWaitMs (shared with the boomerang's stun, design-pvp-nut-stun phase 4)
#include "coop_pvp_stun_game.h"
#include "coop_navi_override.h"
#include "coop_navi_pos.h"
#include "coop_form_anchor.h"
#include "coop_navi_state.h"
#include "coop_mem_probe.h"
#include "coop_camera.h"
#include "coop_dbno_body.h"
#include "coop_enemy_forms.h"
#include "coop_enemy_forms_game.h"  // design-forms-native-463 P1 (c): IsForm, ChosenKind (our form's hits)
#include "coop_form_copies_game.h"  // design-owner5c-u10: FoeCopyOf (a Foe's contact on a copy)
#include "coop_emote_body.h"
#include "coop_fairy.h"
#include "coop_dbno_game.h"
#include "coop_ocarina_sound.h"  // design-ocarina-songs-heard: the end watch
#include "coop_svc.h"
#include "coop_testinput.h"

#include <algorithm>
#include <limits>
#include <map>
#include <utility>
#include <tuple>
#include <array>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <variant>
#include <vector>

#include "common/logging.h"
#include "core/arm/debug.h"
#include "core/core.h"
#include "core/hle/kernel/k_process.h"
#include "core/loader/loader.h"
#include "core/memory.h"
#include "coop/host/game_flags.hpp"
#include "coop_hook.h"
#include "coop_pivot.h"
#include "coop/host/game_items.hpp"
#include "coop/host/key_item_tally.hpp"
#include "coop/host/sampler.hpp"  // pause-run-v2 phase 3: world_stopped_bits
#include "coop/host/session.hpp"
#include "coop/net/client.hpp"
#include "coop_objects_sync.h"
#include "coop_pause_world_mode.h"  // pause-run-v2 phase 3: the host's "World runs" in force
#include "coop_pause_world.h"  // fix-rogue-lost-kinds-0152: a pause holds the run's world (g_run_world_held)
#include "coop_follow.h"
#include "coop_boss_smooth.h"  // design-boss-copies-0152 P0
#include "coop_form_copies_game.h"
#include "coop_rejoin_ease.h"
#include "coop_frame_clock.h"
#include "coop_fresh.h"
#include "coop_link_sound.h"
#include "coop_enemy_sound.h"  // build-sync-net-lanes-0144 P3
#include "coop_pose.h"  // row 316: OurNavi (her effects)
#include "coop_ocarina.h"
#include "coop_puppet_sound.h"
#include "coop_spawn.h"
#include "coop_pickups.h"
#include "coop_pack_dir.h"  // fix-lift-rando-seed-pack-0144: the lift line's served-file check
#include "coop_projectiles.h"
#include "coop_guard.h"
#include <atomic>
#include <unordered_map>
#include "coop_world.h"
#include "coop/protocol/spawn_guard.hpp"
#include "coop_race_mode.h"
#include "coop_switch_stand_mode.h"
#include "coop_carry_door.h"
#include "coop_held_bodies.h"
#include "coop_form_drive.h"
#include "coop_lift_player.h"
#include "coop_lift_player_game.h"
#include "coop_lift_probe.h"
#include "coop_lift_ride.h"
#include "coop_platform_carry.h"
#include "coop_ride_start.h"  // design-census-ship-0152: the Shadow Temple ship's place
#include "coop_room_objects.h"
#include "coop_switch_share.h"
#include "coop_eye_switch.h"
#include "coop_switch_look.h"
#include "coop_torch_flame.h"
#include "coop_arm_cut.h"
#include "coop_torch_look.h"
#include "coop_obstacle_end.h"
#include "coop_time_block.h"
#include "coop_live_events.h"
#include "coop_logic_probe.h"
#include "coop_logic_set.h"  // row 362: kInputType
#include "coop_move_probe.h"
#include "coop_mover_probe.h"
#include "coop_sensor_claim.h"
#include "coop_platforms.h"
#include "coop_counters.h"
#include "coop_door_seen.h"
#include "coop_scrub_talk.h"
#include "coop_scrub_sale.h"
#include "coop_scrubs.h"
#include "coop_event_member.h"
#include "coop_event_refused.h"  // design-pause-run-v2 phase 3: actors the event run's gate refused
#include "coop_event_owner.h"
#include "coop_world_snapshot.h"
#include "coop_enhance_game.h"
#include "coop_wolfos_pack.h"
#include "coop_friend_frees.h"
#include "coop_core_switches.h"
#include "coop_copy_awake.h"  // design-enemy-copy-awake-0145 phase 1: the hold rule (log only)
#include "coop_xlink_feed.h"  // fix-king-dodongo-inhale-fx-0152: a copy's own animation effects and sounds
#include "coop_copy_look.h"   // rca-copy-hidden-torchslug-0144: the look line of a held copy
#include "coop_cct_gate.h"
#include "coop_copy_gate.h"
#include "coop_frame_top.h"
#include <set>

namespace CoopObjects {
void NoteBosses(const std::vector<Seen>& seen, const std::vector<std::pair<u64, std::string>>& owned,
                const std::string& scene, const std::optional<coop::protocol::Vec3>& link);  // issue 109, below
void NoteBossDeleted(std::uint64_t address);  // below: the game's delete request (row 114)
void ForgetBosses();  // below: a new session, the title or a new game run
void LiftGateStep(CoopPuppet::Guest& guest);  // row 419: our Link's Liftable bit 2 only during a co-op carry
std::optional<CoopPuppet::Call> HeldGravityStep(CoopPuppet::Guest& guest, bool after_call);  // carry-held-grav
std::optional<CoopPuppet::Call> HookStateCaller(CoopPuppet::Guest& guest, bool after_call,
                                                std::uint64_t result);  // fix-carry-hookshot-pull
std::optional<CoopPuppet::Call> HeldGravityCaller(CoopPuppet::Guest& guest, bool after_call);  // + held copies
std::optional<CoopPuppet::Call> HeldBodiesCaller(CoopPuppet::Guest& guest, bool after_call);  // A289
void NoteHeldCopyStilled(u64 actor);  // rows 435/436 (CoopLiftPlayer::HeldCopyGravity)
// Boss bodies whose intro this game has not played (SetUnreadyBosses, below).
std::mutex g_unready_mutex;
std::vector<std::string> g_unready;
std::vector<std::string> g_starter;  // SetStarterBosses, under the same lock
std::uint64_t g_starter_at = 0;
constexpr std::uint64_t kStarterFreshUs = 1'000'000;
std::vector<std::string> g_dying;  // SetDyingBosses (same mutex)
std::vector<std::string> g_dying_told;  // its `told`
// bsc-watch: the newest walk's boss reads, not taken yet (TakeBossWatch).
std::mutex g_watch_mutex;
std::optional<BossWatchWalk> g_watch;
// fix-title-stuck-session-world-0144: when the last kMadeKept actors were made (steady ms; MadeLately). From
// fix-title-stuck-quiet-0144 the share scan counts them (Objects::Collect, always on in a session), not the debug walk.
std::array<std::atomic<std::uint64_t>, kMadeKept> g_made_ms{};
std::atomic<std::uint32_t> g_made_next{0};
std::uint64_t MadeNowMs() {
    return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
                                          std::chrono::steady_clock::now().time_since_epoch())
                                          .count());
}
void NoteMade() {
    g_made_ms[g_made_next.fetch_add(1) % kMadeKept].store(MadeNowMs());
}
int MadeLately(std::uint64_t window_ms) noexcept {
    const std::uint64_t now = MadeNowMs();
    int n = 0;
    for (const auto& at : g_made_ms) {
        const std::uint64_t t = at.load();
        if (t != 0 && t <= now && now - t <= window_ms) ++n;
    }
    return n;
}
namespace {

// design-trial-cool-abilities-0152 P1: the copies of other players' enemies at the last collect walk (Sync::Copies), for
// IsAnothersEnemy.
struct AnothersEnemies {
    std::mutex mutex;
    std::set<u64> actors;
};
AnothersEnemies& TheAnothersEnemies() {
    static AnothersEnemies o;
    return o;
}

// design-cool-abilities-owner-request-0152: the area conditions to ask of their enemies' owners (AskAreaCond), until the
// next walk; an ask older than kAreaAskKeepMs (no walk: a load) is dropped.
constexpr u64 kAreaAskKeepMs = 1500;
struct AreaAsk {
    u64 address = 0;
    int type = -1;
    u64 at_ms = 0;
};
struct AreaAsks {
    std::mutex mutex;
    std::vector<AreaAsk> asks;
};
AreaAsks& TheAreaAsks() {
    static AreaAsks a;
    return a;
}

constexpr u64 kOcarinaProgramId = 0x0400486024DEC000ULL;
constexpr std::array<u8, 8> kGameBuildId{0xe0, 0xf3, 0xcc, 0xfa, 0xf5, 0x00, 0x65, 0xae};

constexpr u64 kActorManagerPtr = 0x4e91888;  // main offset
constexpr u64 kManagerLists = 0x118;
constexpr u64 kListHead = 0x670;
constexpr u64 kListCount = 0x10;
constexpr u64 kNodeOwner = 0x10;
constexpr u64 kActorNode = 0x538;
constexpr u64 kActorName = 0x260;
constexpr u64 kActorState = 0x2c;
constexpr u64 kActorPosition = 0x31c;
// A rally ball's Shootable state while its boss still charges it (prepared, not shot: 'rally: ball ... state 1' from
// BasicAttack_Start to BasicAttack_Shoot in every run's log; 2 once it flies, CoopShotReflect's 4 sent back).
constexpr s32 kRallyBallCharged = 1;
constexpr u64 kActorRotation = 0x328;  // 9 x f32, rows of 3
constexpr u64 kLifeHurt = 0x228;       // s32 damage this frame (0x49dc90)
constexpr u32 kStateAlive = 4;
// What the game sets on an actor about 25 m or more from its Link (docs/
// objects.md, "States seen"). A copy asleep at its home is still moved to
// its owner's place when that is this near our Link (issue 101), so an
// enemy chasing another player to us comes along and the game wakes it.
constexpr u32 kStateAsleep = 6;
constexpr u32 kStateKeptFirst = 3;  // sweep-fix-b2: 3 made and kept (coop_boss_shots.h), 4 present, 6 asleep
constexpr float kAsleepPlaceM = 30.0f;
float Apart(const coop::protocol::Vec3& a, const coop::protocol::Vec3& b) {
    const float dx = a[0] - b[0], dy = a[1] - b[1], dz = a[2] - b[2];
    return std::sqrt(dx * dx + dy * dy + dz * dz);
}
// The game's own way to move an actor, as the AI node ExecuteActorForceSetMtx
// (run 0x2622e50) does it: write +0x31c..+0x34b (place, then the 3x3), then
// call vtable slot 0x218 (actor, 0). Every actor seen shares the vtable
// 0x4b25e18, whose slot 0x218 is 0x4c6580: it sets bit 23 of +0x4a8 and hands
// the new transform to the physics component (0x4c6630). Checked live: a
// plain write of +0x31c is undone by the game within a frame.
constexpr u64 kActorVtable = 0x4b25e18;
constexpr u64 kSetMatrix = 0x4c6580;
// Issues 150, 157, 101 (on unless LICHII_COOP_OBJECTS_RELEASE=0): the actor flags word the
// setter above marks (bit 23, docs/world.md). An enemy that becomes ours gets
// the bit cleared once, in case the game leaves it set after the Mover's
// last move and the body stays frozen or floats. Not proven.
constexpr u64 kActorFlags = 0x4a8;
constexpr u32 kWarpBit = u32{1} << 23;
constexpr u64 kRequestDelete = 0xa6490;  // (actor, 0), as docs/puppet.md
// Rolled enemies' copies in the spawn director: their keys have the top bit.
constexpr u64 kEnemyKey = u64{1} << 63;
// Difficulty's extra enemies (coop_difficulty.h Extras) on the director's enemy list: their own keys there.
constexpr u64 kExtraKey = kEnemyKey | u64{1} << 62;
// Difficulty's night horde (coop_difficulty.h Horde): its own keys on the same list.
constexpr u64 kHordeKey = kEnemyKey | u64{1} << 61;
// Row 63: a Gold Skulltula's token another game's kill owes ours (CoopWorld::WorldSync::OweToken): its own keys
// there, the placement's low 60 bits.
constexpr u64 kTokenKey = kEnemyKey | u64{1} << 60;
constexpr u64 kTokenKeyMask = (u64{1} << 60) - 1;
// Trial of Courage P0 (coop_rogue_spawn.h): the dev command's made enemies on the same list: bit 56 under the enemy
// bit, bits 57-62 clear (the top byte 0x81). None of the list's other tests takes one: extra (bits 63 + 62), horde
// (63 + 61, not 62), token (top four bits 1001); the rolled copies' two (top four bits 1000, below) leave it out by
// IsRogueEnemyKey. Its own key counter stays far under bit 56.
constexpr u64 kRogueEnemyBit = u64{1} << 56;
constexpr u64 kRogueEnemyKey = kEnemyKey | kRogueEnemyBit;
constexpr bool IsRogueEnemyKey(u64 key) { return (key >> 56) == (kRogueEnemyKey >> 56); }
static_assert((kRogueEnemyKey & kExtraKey) != kExtraKey, "a rogue key is no extra's");
static_assert((kRogueEnemyKey & (kExtraKey | kHordeKey)) != kHordeKey, "a rogue key is no horde's");
static_assert(((kRogueEnemyKey | 5) & ~kTokenKeyMask) != kTokenKey, "a rogue key is no token's");
static_assert(IsRogueEnemyKey(kRogueEnemyKey | 5) && !IsRogueEnemyKey(kEnemyKey | 5) &&
                  !IsRogueEnemyKey(kExtraKey | 5) && !IsRogueEnemyKey(kHordeKey | 5) &&
                  !IsRogueEnemyKey(kTokenKey | kRogueEnemyBit) && !IsRogueEnemyKey(kRogueEnemyBit),
              "only the rogue's keys are rogue keys (a token's placement may have bit 56)");
// Heroes vs Villains, the enemies our Malice raised (coop_hv_raise.h): bit 55 under a rogue key (the rogue's counter stays
// far under it), so every test above that leaves the rogue's out leaves these out too.
constexpr u64 kRaiseEnemyKey = kRogueEnemyKey | u64{1} << 55;
constexpr bool IsRaiseEnemyKey(u64 key) { return (key >> 55) == (kRaiseEnemyKey >> 55); }
static_assert(IsRogueEnemyKey(kRaiseEnemyKey | 5) && IsRaiseEnemyKey(kRaiseEnemyKey | 5) &&
                  !IsRaiseEnemyKey(kRogueEnemyKey | 5),
              "a raise's key is out of the others' tests, a rogue key is no raise's");
// design-trial-six-merge-0153 (coop_rogue_prop_game.h): a run's props, bit 54 under a rogue key: the rogue's own list
// never has such a key (its counter stays far under it), and no other test takes it.
constexpr u64 kRoguePropKey = kRogueEnemyKey | u64{1} << 54;
constexpr bool IsRoguePropKey(u64 key) { return (key >> 54) == (kRoguePropKey >> 54); }
static_assert(IsRogueEnemyKey(kRoguePropKey | 5) && IsRoguePropKey(kRoguePropKey | 5) &&
                  !IsRaiseEnemyKey(kRoguePropKey | 5) && !IsRoguePropKey(kRaiseEnemyKey | 5) &&
                  !IsRoguePropKey(kRogueEnemyKey | 5),
              "a prop's key is a rogue key and nobody else's");
// Queen Gohma's extra eggs (coop_gohma_brood.h): bit 53 under a rogue key, out of the others' tests in the same way.
constexpr u64 kBroodEnemyKey = kRogueEnemyKey | u64{1} << 53;
constexpr bool IsBroodEnemyKey(u64 key) { return (key >> 53) == (kBroodEnemyKey >> 53); }
static_assert(IsRogueEnemyKey(kBroodEnemyKey | 5) && !IsRaiseEnemyKey(kBroodEnemyKey | 5) &&
                  !IsBroodEnemyKey(kRaiseEnemyKey | 5) && !IsRoguePropKey(kBroodEnemyKey | 5) &&
                  !IsBroodEnemyKey(kRoguePropKey | 5) && !IsBroodEnemyKey(kRogueEnemyKey | 5),
              "a brood key is out of the others' tests, theirs are no brood's");
// Bongo Bongo's small hands (coop_bongo_hands.h): bit 52 under a rogue key, out of the others' tests in the same way.
constexpr u64 kHandEnemyKey = kRogueEnemyKey | u64{1} << 52;
constexpr bool IsHandEnemyKey(u64 key) { return (key >> 52) == (kHandEnemyKey >> 52); }
static_assert(IsRogueEnemyKey(kHandEnemyKey | 5) && !IsRaiseEnemyKey(kHandEnemyKey | 5) &&
                  !IsBroodEnemyKey(kHandEnemyKey | 5) && !IsRoguePropKey(kHandEnemyKey | 5) &&
                  !IsHandEnemyKey(kRoguePropKey | 5) && !IsHandEnemyKey(kRaiseEnemyKey | 5) &&
                  !IsHandEnemyKey(kBroodEnemyKey | 5) && !IsHandEnemyKey(kRogueEnemyKey | 5),
              "a small hand's key is out of the others' tests, theirs are no hand's");
// Ganon's helpers (coop_ganon_helpers.h): bit 51 under a rogue key, out of the others' tests in the same way.
constexpr u64 kHelperEnemyKey = kRogueEnemyKey | u64{1} << 51;
constexpr bool IsHelperEnemyKey(u64 key) { return (key >> 51) == (kHelperEnemyKey >> 51); }
static_assert(IsRogueEnemyKey(kHelperEnemyKey | 5) && !IsRaiseEnemyKey(kHelperEnemyKey | 5) &&
                  !IsBroodEnemyKey(kHelperEnemyKey | 5) && !IsRoguePropKey(kHelperEnemyKey | 5) &&
                  !IsHandEnemyKey(kHelperEnemyKey | 5) && !IsHelperEnemyKey(kHandEnemyKey | 5) &&
                  !IsHelperEnemyKey(kRoguePropKey | 5) && !IsHelperEnemyKey(kRaiseEnemyKey | 5) &&
                  !IsHelperEnemyKey(kBroodEnemyKey | 5) && !IsHelperEnemyKey(kRogueEnemyKey | 5),
              "a helper's key is out of the others' tests, theirs are no helper's");
static_assert(CoopSpawn::Director::kHelperSlots >= CoopGanonHelpers::kMostAlive, "a slot for each helper");
static_assert((CoopSpawn::Director::kRogueKeyBit & kRogueEnemyBit) == 0 &&
                  (CoopSpawn::Director::kFormKeyBit & kRogueEnemyBit) == 0 &&
                  (CoopSpawn::Director::kFormCopyKeyBit & kRogueEnemyBit) == 0,
              "bit 56 is no other list's");
constexpr int kMoverCallerOrder = CoopCallerOrders::kMover;  // after the puppets, spawn copies (10) and fairies (20)
constexpr int kGrassCallerOrder = CoopCallerOrders::kGrass;  // the others' field grass cuts (coop_world.h)

CoopWorld::GrassSync& TheGrass() {
    static CoopWorld::GrassSync grass;
    return grass;
}

// Issue 149 (coop_scrubs.h): the Scrub Brothers' hits. The present thread
// looks and receives, the calc thread's cave gives the others' hits.
constexpr int kScrubsCallerOrder = CoopCallerOrders::kScrubs;
constexpr int kLiftRideCallerOrder = CoopCallerOrders::kLiftRide;  // jabu-lifts (#65): after the boss table (45), before the boss rooms (50)
constexpr int kSwitchShareCallerOrder = CoopCallerOrders::kSwitchShare;  // room-objects: another player's timed switch held on ours
constexpr int kKeptShieldCallerOrder = CoopCallerOrders::kKeptShield;  // row 160 (b): kept kills' copies
constexpr int kPvpShieldCallerOrder = CoopCallerOrders::kPvpShield;  // phase 4: the _Pvp copies' Life held alive
constexpr int kPvpBladeCallerOrder = CoopCallerOrders::kPvpBlade;  // gap 4: the _Pvp copies' swords' attack layer
constexpr int kPvpStunCallerOrder = CoopCallerOrders::kPvpStun;  // design-pvp-nut-stun (coop_pvp_stun_game.h)
constexpr int kDbnoBodyCallerOrder = CoopCallerOrders::kDbnoBody;  // down but not out: our downed Link's crawl, shield, unseen (coop_dbno_body.h)

std::string EnvText(const char* name);  // below EnvOn  // after the live events (60) and the teleport's (61)

struct ScrubsBox {
    std::mutex mutex;
    CoopScrubs::Puzzle puzzle{HitAnimations()};
    u64 main = 0;  // the game's main, for the cave

    static std::set<std::string> HitAnimations() {
        const std::string names = EnvText("LICHII_COOP_SCRUB_HIT_ANIMS");
        auto parsed = CoopScrubs::ParseAnimations(names);
        return parsed.empty() ? CoopScrubs::DefaultHitAnimations() : parsed;
    }
};

ScrubsBox& TheScrubs() {
    static ScrubsBox box;
    return box;
}

u64 SteadyNowMs() {
    return static_cast<u64>(std::chrono::duration_cast<std::chrono::milliseconds>(
                                std::chrono::steady_clock::now().time_since_epoch())
                                .count());
}
// Animations (docs/puppet.md "Animation"): the AS controller is
// [[[actor + 0x270] + 0x40] + 0x18] + 0x18; slot 0 is [controller + 0x20];
// its command name char* +0x10, rate f32 +0xd4, frame f32 +0xe8. The play
// request for 0x2022a0: +0 actor, +8 name, +0x10 slot, +0x14 rate, +0x18 and
// +0x1c -1.0, +0x20 skip-if-same, +0x28 node.
constexpr u64 kComponentsAs = 0x40;
constexpr u64 kAsInner = 0x18;
constexpr u64 kAsController = 0x18;
constexpr u64 kAsSlotCount = 0x18;
constexpr u64 kAsSlotArray = 0x20;
constexpr u64 kAsSlotEntry = 0x48;  // array entries; the first 8 bytes point to the slot (docs/puppet.md)
constexpr u64 kAsSlotName = 0x10;
constexpr u64 kAsSlotRate = 0xd4;
constexpr u64 kAsSlotFrame = 0xe8;
constexpr u64 kPlayAs = 0x2022a0;
constexpr u64 kSetAsFrame = 0x37b5d70;  // (controller, slot, s0 = frame), as the puppet
constexpr u64 kMalloc = 0x14c6c90;
// The mover's block from the game's malloc: the play request, then one
// fixed cell per animation name (a slot may keep the name's pointer).
constexpr u64 kBlockRequest = 0x0;
// deku-visuals-b: the enter arguments of a push block's node start (0x10
// bytes, zeroed: the start reads only the float at +8).
constexpr u64 kBlockNodeArgs = 0x30;
constexpr u64 kBlockNames = 0x40;
constexpr u64 kNameCell = 0x50;
constexpr u64 kNameCells = 400;
// Row 385: the zero velocity (3 x f32) a held copy's controller is given after its teleport (Mover::StillCall).
// (fix-pivot-dir-keys: the floor's direction value is passed in w2 now, no cell of its own.)
constexpr u64 kBlockStill = kBlockNames + kNameCell * kNameCells;
constexpr u64 kBlockSize = kBlockStill + 0x10;

// The pause counters' ring (coop_counters.h): made once with the game's
// malloc on the calc thread, its address put where the cave reads it.
constexpr int kCountersCallerOrder = CoopCallerOrders::kCounters;
// deku-switches (LICHII_COOP_LOGIC_PROBE): a room's event asker (coop_live_events.h kAskerNames).
bool IsRoomAsker(std::string_view name) { return name == "EventRequestActor" || name == "EventProxyRequestActor"; }
// deku-ladder (LICHII_COOP_LOGIC_PROBE): switch kinds that are not gimmicks (CoopWorld::IsGimmick) but start room events.
bool IsProbeSwitch(std::string_view name) {
    return name.find("HammerSwitch_") != std::string_view::npos || name.find("DiveSwitch_") != std::string_view::npos;
}
struct CounterRingBox {
    std::mutex mutex;
    u64 main = 0;    // set by Share while sharing; 0: nothing to do
    u64 ring = 0;
    bool asked = false;
    bool allocating = false;
};
CounterRingBox& TheCounterRing() {
    static CounterRingBox box;
    return box;
}

std::optional<CoopPuppet::Call> CounterRingStep(CoopPuppet::Guest& guest, bool after_call,
                                                std::uint64_t result) {
    CounterRingBox& box = TheCounterRing();
    std::lock_guard lock(box.mutex);
    if (after_call && box.allocating) {
        box.allocating = false;
        if (result != 0 && box.main != 0) {
            const std::array<u8, CoopCounters::kRingBytes> zeros{};
            guest.Write(result, zeros.data(), zeros.size());
            guest.Write(box.main + CoopCounters::kRingPointer, &result, 8);
            box.ring = result;
            LOG_INFO(Core, "coop: platforms: pause counter ring at {:#x}", result);
        }
        return std::nullopt;
    }
    if (after_call || box.main == 0 || box.ring != 0 || box.asked) {
        return std::nullopt;
    }
#ifdef COOP_HOOKSHOT
    // Hookshot: no guest ring; the game's C hands each start to the module
    // (patch 0005's world hook, hos_coop_world -> CoopCounters::TheHostRing).
    box.asked = true;
    LOG_INFO(Core, "coop: platforms: pause counters from hookshot.exe's world hook (patch 0005), no guest ring");
    return std::nullopt;
#else
    u32 word = 0;  // only when the loader put the cave in
    guest.Read(box.main + CoopCounters::kStartOffset, &word, 4);
    if (word != CoopCounters::HookWord()) {
        box.asked = true;
        LOG_INFO(Core, "coop: platforms: no counter cave (main+{:#x} holds {:#010x}): pause counters off",
                 CoopCounters::kStartOffset, word);
        return std::nullopt;
    }
    box.asked = true;
    box.allocating = true;
    CoopPuppet::Call c;
    c.function = box.main + kMalloc;
    c.x[0] = CoopCounters::kRingBytes;
    return c;
#endif
}
constexpr u64 kPlayLogMs = 1000;  // a copy's replays of one name: one log line a second
// LICHII_COOP_OBJECTS_HIT_REPLAY=1 (experiment): a life a copy must lose is
// given to the game as a whole hit, written into the copy's Life component
// on the calc thread before its step, shaped like the one a Kokiri Sword hit
// left on a ReDead (live dump, 2026-11-09): the attack header at +0x1f8, the
// amount at +0x224/+0x228, and the incoming hit at +0x240..+0x2d8 (attacker
// actor +0x240, hit id +0x248, present +0x24c, attack kind +0x250, the hit's
// place +0x27c, the attacker's place +0x2a0). The list links from +0x2d8 on
// are left alone (their count: Replayer::StepList). Our own player stands in as the attacker.
// (kHitTemplate: coop_hit_replay.h)
constexpr u64 kHitRecord = 0x240;
constexpr u64 kHitHeader = 0x1f8;
constexpr u64 kHitAmount = 0x224;
// The record the Life step took last: its +0x2c4 (the attack's own id; +0x1b18 is the attacker's link id, never a
// hit id: CoopHitReplay::kLifeLastRecordId, replay-handle-0122).
constexpr u64 kLastRecordId = 0x1b94;
// What a walker compares (CoopHitReplay::StepLook::print): the Fingerprint of the step's whole copy of the record it
// took last (Life+0x1b20.., CoopHitReplay::kLifeTakenCopy); the attack id alone repeats across hits of one attack
// (contact damage, review-b213-1). nullopt: not read.
template <typename R>
std::optional<u64> TakenPrint(R& r, u64 life) {
    const auto copy = r.template Get<CoopHitReplay::TakenCopy>(life + CoopHitReplay::kLifeTakenCopy);
    return copy ? std::optional<u64>(CoopHitReplay::Fingerprint(*copy)) : std::nullopt;
}
  // the copy's own AI took over: play again at most this often
constexpr u64 kDriftLogUs = 5'000'000;
constexpr u64 kActorComponents = 0x270;

namespace {
// Boss turns debug (always on, capped: no switch): each boss's attack starting or ending in our walk, with its five action
// slots' verbs and their attribute bits; at most kMaxAttackNotes lines (plain enemies: their first 20 edges).
void NoteAttackEdge(u64 actor, const std::string& name, bool attacking, const std::array<s32, 5>& verbs, u64 bits) {
    static std::mutex m;
    static std::map<u64, bool> last;
    static std::size_t notes = 0, plain_notes = 0;
    constexpr std::size_t kMaxAttackNotes = 400;
    std::lock_guard lock(m);
    if (last.size() >= 512) {
        last.clear();  // (actors come and go with scenes: kept small; review-charsel-0118 m2)
    }
    auto [it, fresh] = last.try_emplace(actor, attacking);
    if (!fresh && it->second == attacking) {
        return;
    }
    it->second = attacking;
    const bool boss = CoopObjects::IsBossOrPart(name);
    if (notes >= kMaxAttackNotes || (!boss && plain_notes >= 20)) {
        return;
    }
    ++notes;
    if (!boss) {
        ++plain_notes;
    }
    LOG_INFO(Core, "coop: bosses: turns: {} {:#x} {} (action verbs {} {} {} {} {}, attributes {:#x})", name, actor,
             fresh ? (attacking ? "first read: attacking" : "first read: between moves")
                   : (attacking ? "attack starts" : "attack ends"),
             verbs[0], verbs[1], verbs[2], verbs[3], verbs[4], bits);
}
// Boss turns: each boss's attack sequence over our walks (CoopBossNative::addr::InAttackSequence: after a
// reaction it stays on until its own next attack), kept by actor.
bool InAttackSequenceOf(u64 actor, u64 bits, bool boss) {
    namespace ba = CoopBossNative::addr;
    static std::mutex m;
    static std::map<u64, ba::AttackSequence> sequences;
    std::lock_guard lock(m);
    if (sequences.size() >= 512) {
        sequences.clear();  // (actors come and go with scenes: kept small)
    }
    return ba::InAttackSequence(sequences[actor], bits, boss);
}
}  // namespace
// LICHII_COOP_OBJECTS_AI_HOLD=1 or 2 (off by default; docs/objects.md
// "Holding a copy's AI", coop_hold.h): the BSA component is table +0xb0
// (0xcad060), and bit 0 of its u16 at +0xc4 is what QueryBsaIsBrainSkip (run
// 0x29ce250) reads. Each game frame the Mover writes the held copies' BSA
// components into the table the hold cave reads, and counts in how many
// frames each one's bit read as asked.
constexpr u64 kComponentBsa = 0xb0;
constexpr u64 kBsaFlags = 0xc4;
constexpr u64 kComponentLife = 0x2b8;
static_assert(sizeof(CoopHitReplay::Record) == sizeof(coop::protocol::HitRecord));
static_assert(std::is_same_v<CoopPvpNative::CopyRecord, CoopHitReplay::Record> &&
              CoopPvpNative::kCopyRecHandleId == CoopHitReplay::kRecHandleId &&
              CoopPvpNative::kCopyRecKind == CoopHitReplay::kRecKind &&
              CoopPvpNative::kCopyRecAttackId == CoopHitReplay::kRecIdAgain &&
              CoopPvpNative::kCopyLifeHurt == kLifeHurt);
static_assert(kComponentLife == CoopHitReplay::kComponentLife && kActorComponents == CoopHitReplay::kActorComponents &&
              kHitRecord == CoopHitReplay::kHitRecord && kHitHeader == CoopHitReplay::kHitHeader &&
              kHitAmount == CoopHitReplay::kHitAmount && kLastRecordId == CoopHitReplay::kLifeLastRecordId);
constexpr u64 kLifeValue = 0x1c10;
constexpr u64 kLifeMax = 0x1c18;
constexpr u64 kLifeCopy = 0x1ca8;  // life and max as last mirrored
constexpr u64 kActorPlacement = 0x3d8;
constexpr u64 kPlacementHash = 0x88;
constexpr std::size_t kMaxWalk = 8192;
// What an actor's cached name was read with (row 172): its name pointer and its placement pointer. A new
// actor at a reused address differs in at least one, and its name is read again.
struct ActorStamp {
    u64 name = 0;
    u64 head = 0;  // the name's first 8 characters (a name kept inside the actor has the same pointer)
    u64 placement = 0;
    bool operator==(const ActorStamp&) const = default;
};

// LICHII_COOP_OBJECTS_CHEAT: what it sets is in coop_cheat_items.h.

// Keys to give back for locks opened twice (WorldSync::Out::key_refunds).
std::mutex& KeyRefundMutex() {
    static std::mutex m;
    return m;
}
std::vector<std::uint32_t>& KeyRefundQueue() {
    static std::vector<std::uint32_t> q;
    return q;
}
std::vector<std::pair<std::uint32_t, bool>>& KeyLendQueue() {  // lends (false) and take-backs (true)
    static std::vector<std::pair<std::uint32_t, bool>> q;
    return q;
}
std::vector<std::uint32_t>& OwnDropQueue() {  // our own key spends, for WorldSync
    static std::vector<std::uint32_t> q;
    return q;
}
bool& ForgetKeptFlag() {  // a host save load: WorldSync::ForgetKept before the next walk
    static bool f = false;
    return f;
}
std::vector<std::pair<std::uint32_t, std::uint8_t>>& LockDoorQueue() {  // row 73: door Bools come true, by whom
    static std::vector<std::pair<std::uint32_t, std::uint8_t>> q;
    return q;
}
struct TestStrike {
    std::string name;
    std::int32_t amount = 0;  // 0: a kill (its whole life); -1: a stun (TestStun)
    std::uint64_t id = 0;     // the actor's address when the strike names one (0: the nearest of the name)
    std::uint64_t seq = 0;    // CoopStrike::Book number; 0: a stun (no result is kept)
    bool real = false;        // a hit: through the damage step as a hit record (QueueTestHit)
};
struct TestPlatformPlaces {  // TestPlatformPlace: the last walk's moving platforms nearest our Link, by name
    std::mutex mutex;
    std::map<std::string, std::array<float, 3>> at;
};
TestPlatformPlaces& ThePlatformPlaces() {
    static TestPlatformPlaces p;
    return p;
}
std::vector<std::pair<std::string, float>>& TestDropQueue() {  // the test script's drop steps (QueueTestDrop)
    static std::vector<std::pair<std::string, float>> q;
    return q;
}
std::vector<TestStrike>& TestKillQueue() {  // the test script's kill, hit and stun steps (QueueTestKill)
    static std::vector<TestStrike> q;
    return q;
}

bool EnvFlag(const char* name) {
#ifdef _WIN32
    char* value = nullptr;
    std::size_t size = 0;
    if (_dupenv_s(&value, &size, name) != 0 || value == nullptr) {
        return false;
    }
    const bool on = value[0] != '\0' && std::string_view(value) != "0";
    std::free(value);
    return on;
#else
    const char* value = std::getenv(name);
    return value != nullptr && value[0] != '\0' && std::string_view(value) != "0";
#endif
}

// The variable as a hex number (0 when unset or not one).
u64 EnvHex(const char* name) {
#ifdef _WIN32
    char* value = nullptr;
    std::size_t size = 0;
    if (_dupenv_s(&value, &size, name) != 0 || value == nullptr) {
        return 0;
    }
    const u64 n = std::strtoull(value, nullptr, 16);
    std::free(value);
    return n;
#else
    const char* value = std::getenv(name);
    return value == nullptr ? 0 : std::strtoull(value, nullptr, 16);
#endif
}

// The variable's number (0 when unset or not a number).
int EnvNumber(const char* name) {
#ifdef _WIN32
    char* value = nullptr;
    std::size_t size = 0;
    if (_dupenv_s(&value, &size, name) != 0 || value == nullptr) {
        return 0;
    }
    const int n = std::atoi(value);
    std::free(value);
    return n;
#else
    const char* value = std::getenv(name);
    return value == nullptr ? 0 : std::atoi(value);
#endif
}

// Unset or anything but "0": on (a switch that is on by default). An opt-in switch (off unless set) reads EnvFlag
// above. g4-enemies: this was named EnvOn, the name the other files (coop_drops, coop_svc, coop_fairy, the
// Hookshot module) give the opt-in reading, so LICHII_COOP_ENEMY_BRAIN and LICHII_COOP_DEBUG_NPC, both opt-in, read
// as on for everyone.
bool EnvOnUnlessZero(const char* name) {
#ifdef _WIN32
    char* value = nullptr;
    std::size_t size = 0;
    if (_dupenv_s(&value, &size, name) != 0 || value == nullptr) {
        return true;
    }
    const bool on = std::string_view(value) != "0";
    std::free(value);
    return on;
#else
    const char* value = std::getenv(name);
    return value == nullptr || std::string_view(value) != "0";
#endif
}

// Unset: empty.
std::string EnvText(const char* name) {
#ifdef _WIN32
    char* value = nullptr;
    std::size_t size = 0;
    if (_dupenv_s(&value, &size, name) != 0 || value == nullptr) {
        return {};
    }
    std::string text(value);
    std::free(value);
    return text;
#else
    const char* value = std::getenv(name);
    return value == nullptr ? std::string() : std::string(value);
#endif
}

struct Actor {
    std::string name;
    u64 hash = 0;
    std::optional<std::array<s32, 4>> life;  // life, max, copy of life, copy of max
    unsigned missed = 0;
    float yaw_said = NAN;  // turning floors: the yaw last logged (degrees)
    bool turn_seen = false;
    std::string anim_said;  // the scream probe: the animation last logged
};

class Reader {
public:
    explicit Reader(Core::Memory::Memory& memory) : memory_(memory) {}

    template <typename T>
    std::optional<T> Get(u64 address) {
        if (address < 0x1000 || !memory_.IsValidVirtualAddressRange(address, sizeof(T))) {
            return std::nullopt;
        }
        T value{};
        memory_.ReadBlockUnsafe(address, &value, sizeof(T));
        return value;
    }

    std::optional<u64> Ptr(u64 address) {
        auto p = Get<u64>(address);
        if (!p || *p == 0) {
            return std::nullopt;
        }
        return p;
    }

    bool Read(u64 address, void* out, std::size_t size) {
        if (address < 0x1000 || !memory_.IsValidVirtualAddressRange(address, size)) {
            return false;
        }
        memory_.ReadBlockUnsafe(address, out, size);
        return true;
    }

    std::string Name(u64 actor) {
        const auto p = Ptr(actor + kActorName);
        if (!p) {
            return "?";
        }
        std::array<char, 64> buf{};
        if (!memory_.IsValidVirtualAddressRange(*p, buf.size())) {
            return "?";
        }
        memory_.ReadBlockUnsafe(*p, buf.data(), buf.size() - 1);
        return std::string(buf.data(), strnlen(buf.data(), buf.size()));
    }

private:
    Core::Memory::Memory& memory_;
};

// The actors on the game's live list (from `main`, the main module). False when the list changed under us (or none).
// `head`/`walked`: the list head and the nodes walked, for the caller's log.
bool ListActors(Reader& r, u64 main, std::vector<u64>& out, u64* head_out = nullptr, std::size_t* walked_out = nullptr) {
    const auto manager = r.Ptr(main + kActorManagerPtr);
    if (!manager) {
        return false;
    }
    const auto lists = r.Ptr(*manager + kManagerLists);
    if (!lists) {
        return false;
    }
    const u64 head = *lists + kListHead;
    const auto count = r.Get<u32>(head + kListCount);
    if (!count) {
        return false;
    }
    std::size_t walked = 0;
    auto node = r.Ptr(head);
    while (node && *node != head && walked < kMaxWalk) {
        ++walked;
        const auto owner = r.Get<u64>(*node + kNodeOwner);
        if (owner && *owner + kActorNode == *node) {
            out.push_back(*owner);
        }
        node = r.Ptr(*node);
    }
    if (head_out) *head_out = head;
    if (walked_out) *walked_out = walked;
    return node && walked == *count;
}

// The walk's reads as a CoopPuppet::Guest, for CoopShotReflect's hit-list reading (no writes).
// fix-owner-bounce-guard-0144: whom one of our attacking enemies goes at. Its Target slot 0 (the boss aim watch's read,
// CoopBossWatch::SlotZeroActor) against the other players' bodies in our game (the list of coop_boss_game.cpp's aim
// watch: real-Player copy, _Pvp bodies, pack puppet). Fills s.aims_at_other (nullopt: a read failed), s.aim_player and
// s.aim_none (the slot names no actor).
void ReadAimAtOther(Reader& r, u64 actor, u8 self, Seen& s) {
    const auto target = CoopBossWatch::SlotZeroActor(
        actor, [&r](std::uint64_t at, void* out, std::size_t size) { return r.Read(at, out, size); });
    if (!target) {
        return;
    }
    s.aim_none = *target == 0;
    std::vector<CoopBossWatch::AimBody> bodies;
    if (*target != 0) {
        const auto& director = CoopPuppet::TheDirector();
        for (u8 n = 1; n <= coop::protocol::kMaxPlayers; ++n) {
            if (n == self) {
                continue;
            }
            for (const u64 body : {director.NativeDressedActor(n), director.LivePvpActor(n),
                                   director.LivePvpParkedActor(n), director.LiveSeenActor(n)}) {
                if (body != 0) {
                    bodies.push_back({body, 0, n, false});
                }
            }
        }
    }
    const auto who = CoopBossWatch::Classify(*target, OurLinkActor().value_or(0), bodies, &s.aim_player);
    s.aims_at_other = who == CoopBossWatch::AimWho::copy || who == CoopBossWatch::AimWho::puppet;
}

class ReaderGuest final : public CoopPuppet::Guest {
public:
    explicit ReaderGuest(Reader& r) : r_(r) {}
    bool Read(std::uint64_t address, void* out, std::size_t size) override { return r_.Read(address, out, size); }
    bool Write(std::uint64_t, const void*, std::size_t) override { return false; }

private:
    Reader& r_;
};

// fix-phantom-ride-handover-0152: the same with writes (coop_painting_ride.h: single bytes of his component and the
// painting performers' flag, as WriteLife writes a life).
class WriterGuest final : public CoopPuppet::Guest {
public:
    explicit WriterGuest(Core::Memory::Memory& memory) : memory_(memory), r_(memory) {}
    bool Read(std::uint64_t address, void* out, std::size_t size) override { return r_.Read(address, out, size); }
    bool Write(std::uint64_t address, const void* in, std::size_t size) override {
        return address >= 0x1000 && memory_.IsValidVirtualAddressRange(address, size) &&
               memory_.WriteBlockUnsafe(address, in, size);
    }

private:
    Core::Memory::Memory& memory_;
    Reader r_;
};

// build-enemy-copy-awake-p2-0145: an actor's request tree (+0x468) as "248e9a85:00000201 69eb5887:0002e040" (none:
// empty), for the present-not-updated lines (CoopFormAnchor::RequestList's walk; read only).
std::string RequestsText(CoopPuppet::Guest& guest, std::uint64_t actor) {
    std::string s = CoopFormAnchor::RequestList(guest, actor);
    const std::size_t first = s.find_first_not_of(' ');
    s = first == std::string::npos ? std::string() : s.substr(first);
    return s == "none" ? std::string() : s;
}

// The actor in `actor`'s slot-0 equipment piece (its sword) while present, as Director::PieceIn reads it; else 0.
// A sword hit's attacker (CoopHitReplay::ResolveAttacker) may be the sword or its wielder: both are the wielder's.
u64 SlotPiece(CoopPuppet::Guest& guest, u64 actor, u32 slot);
u64 SlotZeroPiece(CoopPuppet::Guest& guest, u64 actor) {
    return SlotPiece(guest, actor, CoopPvpNative::kBladeSlot);
}

// Row 388: the EquipmentUser's hand slots before its armor links (kArmorLinks), kEquipSlotStride apart.
constexpr u32 kHeldSlots = static_cast<u32>((CoopPuppet::addr::kArmorLinks - CoopPuppet::addr::kEquipSlots) /
                                            CoopPuppet::addr::kEquipSlotStride);
static_assert(kHeldSlots == 8);

// Row 388: `attacker` is `actor` or a piece it holds in any hand slot (sword, shield, stick, hammer...).
bool IsOrHolds(CoopPuppet::Guest& guest, u64 actor, u64 attacker) {
    if (actor == 0 || attacker == 0) return false;
    if (attacker == actor) return true;
    for (u32 slot = 0; slot < kHeldSlots; ++slot) {
        if (SlotPiece(guest, actor, slot) == attacker) return true;
    }
    return false;
}

// design-forms-native-463 P1 (c), row 466: `attacker` is our live enemy form (its BSA is our form's,
// CoopEnemyFormsGame::IsForm) or a piece the form actor holds. The form actor is the spawn director's live actor whose
// BSA is our form's ([actor+0x270]+0x188, coop_boss_native.h kActorComponents / kComponentBsa).
u64 BsaOfActor(CoopPuppet::Guest& guest, u64 actor) {
    u64 table = 0, bsa = 0;
    if (actor == 0 || !guest.Read(actor + CoopBossNative::addr::kActorComponents, &table, sizeof table) || table == 0 ||
        !guest.Read(table + CoopBossNative::addr::kComponentBsa, &bsa, sizeof bsa)) {
        return 0;
    }
    return bsa;
}
bool IsOurForm(CoopPuppet::Guest& guest, u64 attacker) {
    if (attacker == 0) return false;
    if (CoopEnemyFormsGame::IsForm(BsaOfActor(guest, attacker))) return true;
    for (const auto& [key, actor] : CoopSpawn::TheDirector().Live()) {
        if (actor != 0 && CoopEnemyFormsGame::IsForm(BsaOfActor(guest, actor))) {
            return IsOrHolds(guest, actor, attacker);
        }
    }
    return false;
}

// The actor in `actor`'s equipment slot `slot` while present (SlotZeroPiece: slot 0); else 0.
u64 SlotPiece(CoopPuppet::Guest& guest, u64 actor, u32 slot) {
    namespace pa = CoopPuppet::addr;
    const u64 link = pa::kEquipSlots + pa::kEquipSlotStride * slot;
    u64 parts = 0;
    u64 eu = 0;
    u32 id = 0xFFFFFFFFu;
    u64 holder = 0;
    u64 piece = 0;
    u32 state = 0;
    if (actor != 0 && guest.Read(actor + pa::kActorParts, &parts, 8) && parts != 0 &&
        guest.Read(parts + pa::kPartsEquipmentUser, &eu, 8) && eu != 0 &&
        guest.Read(eu + link + pa::kEquipSlotId, &id, 4) && id != 0xFFFFFFFFu &&
        guest.Read(eu + link + pa::kEquipSlotHolder, &holder, 8) && holder != 0 &&
        guest.Read(holder + pa::kHolderActor, &piece, 8) && piece != 0 &&
        guest.Read(piece + pa::kActorState, &state, 4) && state == pa::kStatePresent) {
        return piece;
    }
    return 0;
}

// The actor the game takes as the attacker of the hit `life` (a Life component) holds (CoopHitReplay::ResolveAttacker:
// the record's +0x240 word is a handle); 0: none.
u64 HitAttacker(Reader& r, u64 life) {
    return CoopHitReplay::ResolveLifeAttacker(
        life, [&r](std::uint64_t address, void* out, std::size_t size) { return r.Read(address, out, size); });
}

// fix-shield-nut-not-back-0152: a guard shot (IsGuardBall) flies back: the game's own word, its Shootable state. Never
// a sword's hit on it: that only breaks it.
bool GuardBallFliesBack(Reader& r, u64 ball) {
    namespace sr = CoopShotReflect::addr;
    const auto table = r.Ptr(ball + kActorComponents);
    const auto shootable = table ? r.Ptr(*table + sr::kComponentShootable) : std::nullopt;
    return shootable && (r.Get<std::uint8_t>(*shootable + sr::kShootableValid).value_or(0) & 1) != 0 &&
           r.Get<std::int32_t>(*shootable + sr::kShootableState).value_or(0) == sr::kStateReflected;
}

// Rows 177/211 (row-177-ball): our own Link sent this rally ball back in our game: the game's own hit list of the
// ball holds his sword's reflect-kind hit (CoopShotReflect::OurHit, the hit the maker's sensor query reads), or the
// ball's Shootable state is Reflected (it flies back to its maker). The hit list holds a hit only for a moment and
// the walk runs every two frames, so the state is read too.
bool RallyBallSentBackByUs(Reader& r, u64 ball, u64 link) {
    if (link == 0) {
        return false;
    }
    namespace sr = CoopShotReflect::addr;
    bool state_read = false;
    std::int32_t ball_state = 0;
    if (const auto table = r.Ptr(ball + kActorComponents)) {
        if (const auto shootable = r.Ptr(*table + sr::kComponentShootable)) {
            const auto valid = r.Get<std::uint8_t>(*shootable + sr::kShootableValid);
            const auto state = r.Get<std::int32_t>(*shootable + sr::kShootableState);
            if (valid && (*valid & 1) != 0 && state) {
                state_read = true;
                ball_state = *state;
            }
        }
    }
    if (CoopBossRally::ReturnCounts(state_read, ball_state, false)) {
        return true;
    }
    ReaderGuest guest(r);
    const bool sword_hit = CoopShotReflect::OurHit(guest, ball, link, CoopShotReflect::Way::melee);
    if (sword_hit && !CoopBossRally::ReturnCounts(state_read, ball_state, true)) {
        // fix-phantom-return-stall-0152: the ball is over (it hit our Link first): no return (ReturnCounts).
        static std::uint32_t said = 0;
        if (++said <= 8) {
            LOG_INFO(Core, "coop: objects: rally ball {:#x} holds our Link's sword hit but flies no more (state {}): "
                           "no return said", ball, ball_state);
        }
        return false;
    }
    return sword_hit;
}

// Native boss sync: main's base for the boss caller (set by the walk).
std::atomic<std::uint64_t>& TheBossMain() {
    static std::atomic<std::uint64_t> main{0};
    return main;
}

// The game's calc thread, at the svc cave (coop_svc.h AddCaller): moves the
// copies with the game's own setter and deletes the taken pickups. The
// present thread hands it the latest wish list; each game frame it works
// through that list, one game call per pose or delete.
class Mover {
public:
    struct Pose {
        u64 actor = 0;
        std::array<float, 12> transform{};  // place, then the 3x3 rows
        bool rotation = false;              // false: keep the actor's own
        bool asleep = false;                // state 6 may be moved too (issue 101)
        // jitter-b (coop_follow.h): a townsperson's velocity, metres a second: followed
        // each game frame from when it was wished. Unset: written where it is.
        std::optional<std::array<float, 3>> velocity;
        // Row 385 (PoseWrite::still): held by its owner / moved by another game: its speed is cleared after the
        // teleport (StillCall), as the setter keeps it and it sank out of the holder's hands between places.
        bool still = false;
        bool boss = false;  // design-boss-copies-0152 P0: a boss's or its part's copy: its drawn steps are counted
    };

    using Hit = CoopHitReplay::Hit;

    // fix-twinrova-hostquit-koume-hangs-0144 F2 (CoopBossNative::Table::TakeStartPlays): a boss of ours whose copied move
    // outlived every re-choice plays its own move's start command once, through the wake path below (the game's play
    // call, its request's skip-if-same byte +0x20 left 0; skipped when its slot already plays that command).
    // `given_back`: a refused play of a boss just made ours (CoopCopyGate::GiveBack): the old owner's plays end with it.
    // `over`: only while the slot still shows that animation (the take-over watch saw it there).
    void PlayStart(u64 actor, std::string name, std::int32_t slot, std::string over, bool given_back) {
        std::lock_guard lock(mutex_);
        CoopCopyGate::Wake wake{actor, std::move(name), slot, std::move(over)};
        if (!given_back) {
            CoopCopyGate::QueueWake(wakes_, std::move(wake));
            return;
        }
        // Its gate goes with them, as in Release: what its AI plays from here on runs, and is newer.
        CoopCopyGate::TheTable().Lift(actor);
        const std::string said = wake.name;
        if (!CoopCopyGate::GiveBack(handover_, wakes_, plays_, std::move(wake), want_seq_, SteadyMs())) {
            LOG_INFO(Core, "coop: objects: {:#x}: its own '{}' (slot {}) is not given back: its AI played on since",
                     actor, said, slot);
        }
    }

    // Test only (`aim X Y Z`, row 173): our next arrow is watched; the first frame it flies it may be nudged (AimStep).
    void ArmAim(const std::array<float, 3>& target, u64 until_ms) {
        std::lock_guard lock(mutex_);
        aim_ = Aim{};
        aim_->target = target;
        aim_->until_ms = until_ms;
        aim_open_.store(true, std::memory_order_relaxed);
    }
    // The walks, so they read no place while no aim waits for an arrow.
    bool AimOpen() const {
        return aim_open_.load(std::memory_order_relaxed);
    }
    // The walks: each listed NormalArrow or Shootable_DekuSeed (ours: another player's is a CoopShot_ stand-in), new
    // or already listed, while an aim waits for one (CoopTestInput::AimWait: the one in our Link's hands, `link`).
    void AimArrow(std::string_view name, u64 actor, const std::array<float, 3>& at,
                  const std::optional<std::array<float, 3>>& link) {
        std::lock_guard lock(mutex_);
        if (aim_ && aim_->Offer(name, actor, at, link ? &*link : nullptr)) {
            aim_open_.store(false, std::memory_order_relaxed);
            LOG_INFO(Core, "coop: test aim: our {} {:#x} nocked at {:.2f} {:.2f} {:.2f}", name, actor, at[0], at[1],
                     at[2]);
        }
    }

    // Any thread: the hit id we last wrote into this Life component (the walk never takes our own replay for
    // a hit of our game's).
    u32 ReplayedId(u64 life) {
        return replayer_.ReplayedId(life);
    }
    // Any thread: whether this Life's bit 6 is ours now (B-OPEN, Replayer::IsOpened).
    bool ThroughGuardOpened(u64 life) {
        return replayer_.IsOpened(life);
    }
    // Any thread: our replay id this Life's step has taken (Replayer::TakenId), and the print of our last write's
    // copy (Replayer::Print).
    u32 TakenId(u64 life) {
        return replayer_.TakenId(life);
    }
    u64 ReplayPrint(u64 life) {
        return replayer_.Print(life);
    }
    // Game thread, the LIFE_STEP hook (Replayer::StepRan; never the Mover's lock).
    u32 StepRan(u64 life, const CoopHitReplay::TakenCopy& taken_copy) {
        return replayer_.StepRan(life, taken_copy);
    }
    // Game thread, right after it (guest-stun-3, Replayer::StepList).
    template <typename Read, typename Write>
    CoopHitReplay::Replayer::Listing StepList(u64 life, u32 taken, Read&& read, Write&& write) {
        return replayer_.StepList(life, taken, read, write);
    }
    // guest-stun-3: our game's own hits, kept from the hook for the walk.
    CoopHitReplay::KeptHits& Kept() {
        return kept_;
    }
    // Any thread: hits written into this Life component so far (row 371, GivePvp).
    u32 ReplayWrites(u64 life) {
        return replayer_.Writes(life);
    }
    // A new scene: its Life components may sit where the old ones were (ReplaySeen would wait on an old id).
    void ForgetReplayed() {
        kept_.Forget();
        replayer_.Forget();  // (the ids' own lock, never the Mover's: boss-intro d58e663e)
        CoopCopyGate::TheTable().Clear();  // enemy-sync phase 1: the scene's copies are gone (atomics only)
        CoopCctGate::TheTable().Clear();   // design-boss-rally-0151 P-B: and their CCT gates (review R4)
    }

    // Present thread: hits to replay at the next game frame.
    void AddHit(const Hit& hit) {
        replayer_.Add(hit, SteadyMs());
    }
    // Present thread (fix-pvp-gate-closed-hits-0142): the newest hit of `amount` on `actor` not written yet is
    // dropped; false: none waits (written already, or never asked).
    bool DropQueuedHit(u64 actor, s32 amount) {
        return replayer_.DropQueued(actor, amount);
    }

    // Present thread: the enemy copies whose AI is held, and how.
    void Hold(std::vector<u64> actors, const CoopHold::Masks& masks) {
        std::lock_guard lock(mutex_);
        holds_ = std::move(actors);
        masks_ = masks;
        holding_ = true;
    }

    // Present thread: copies our own AI runs from now on that stood still (Sync::TakeOursStanding): LeftoverCall.
    // Handed in before the boss table hears of the new owner, so the clear is never after its AI's new choice.
    void ClearLeftovers(const std::vector<u64>& standing) {
        std::lock_guard lock(mutex_);
        for (const u64 a : standing) {
            if (leftovers_.size() < 64) {
                leftovers_.push_back(a);
            }
        }
    }

    // Present thread: copies that just became ours, to clear the setter's
    // bit of at the next game frame (issues 150, 157; on unless
    // LICHII_COOP_OBJECTS_RELEASE=0).
    // `no_replay`: bosses on the brain path (CoopBossNative::Table::RunsOwnMoveWhenOurs, row 178): their own AI
    // goes on through the Table, no animation is played over their move.
    // `rests`: the rest animation of those that have one (Sync::RestAnimationOf): never played over their move.
    void Release(const std::vector<u64>& actors, const std::vector<u64>& no_replay = {},
                 const std::unordered_map<u64, std::string>& rests = {}, bool all = false) {
        std::lock_guard lock(mutex_);
        for (const u64 a : actors) {
            if (all || releases_.size() < 64) {
                releases_.push_back(a);
            } else {
                ++release_dropped_;
            }
            // A pose wished before it became ours would set the bit again
            // in the same frame: it is no copy any more.
            std::erase_if(poses_, [a](const Pose& p) { return p.actor == a; });
            // enemy-sync phase 1: its gate goes now (fix-twinrova-takeover-wait-idle-0144 R1: its own AI's first play
            // as ours runs in this frame: a sister's busy 'Fly_Start' refused here waited for ever), and no wish list
            // made before this release gates it again (the next one handed in was made before it too: Plays runs
            // before Release in the walk).
            CoopCopyGate::TheTable().Lift(a);
            CoopCctGate::TheTable().Lift(a);  // design-boss-rally-0151 P-B: its own CCT asks run as ours at once
            CoopCopyGate::EndOldPlays(handover_, plays_, a, want_seq_, SteadyMs());
            flinches_.Forget(a);  // design-sync-all-0152 S4: a flinch to our hit goes on by its own AI
            shown_.erase(a);
            // Issue 157 (peahat autotest 2026-11-12): the Peahat's own AI
            // started 'TakeOffAnticipation' for our Link, the copy was put
            // back to 'GroundWait', and once it became ours it never tried
            // again: its AI waits for the end of a play we took away. Give
            // it that play back once.
            if (const auto w = wanted_.find(a); w != wanted_.end()) {
                const bool replay = std::find(no_replay.begin(), no_replay.end(), a) == no_replay.end();
                if (!replay) {
                    LOG_INFO(Core, "coop: objects: {:#x} became ours: its own AI's move runs already, it goes "
                                   "on (no '{}' replay, row 178)", a, w->second.first);
                }
                const auto rest = rests.find(a);
                const bool gives = rest == rests.end() || Sync::GivesOwnPlayBack(w->second.first, rest->second);
                if (replay && !gives && SteadyMs() - w->second.second <= kWakeReplayMs && rest_wakes_.size() < 64) {
                    rest_wakes_.emplace_back(a, w->second.first);  // (said at the next frame, if it would have played)
                }
                if (replay && gives && SteadyMs() - w->second.second <= kWakeReplayMs && !handover_.Newer(a, 0)) {
                    CoopCopyGate::QueueWake(wakes_, {a, w->second.first});
                }
                wanted_.erase(w);
            }
        }
    }

    // Releases made since the last ask: bit found set and cleared, and not.
    // Also the ones dropped because the frame's list was full.
    std::tuple<std::size_t, std::size_t, std::size_t> TakeReleases() {
        std::lock_guard lock(mutex_);
        return {std::exchange(released_, 0), std::exchange(release_clear_, 0),
                std::exchange(release_dropped_, 0)};
    }

    // design-150-darklink-mirror-0141 phase 2: the mirror copies held in their own slot 0 (our Link unfit:
    // CoopBossNative::Table::CopiesGatedIdle), gated with nothing passing from the next game frame.
    void WantIdleGate(std::vector<u64> actors) {
        std::lock_guard lock(mutex_);
        idle_gate_ = std::move(actors);
    }

    // Present thread, the session's end: no owner's play, place or remove goes on (CoopCopyGate::EndWishes). The copies
    // they held, for Release.
    // The held ones too (a horse copy's brain skip: nobody hands in a list without it). `scene_here` false (a load, the
    // title): the plays kept for a copy are by address, another actor's after it: none is given back (PR 515).
    std::vector<u64> EndWishes(bool scene_here) {
        std::lock_guard lock(mutex_);
        holds_.clear();
        if (!scene_here) {
            wakes_.clear();
            rest_wakes_.clear();
            wanted_.clear();
        }
        return CoopCopyGate::EndWishes(plays_, poses_, removes_, idle_gate_);
    }

    // fix-morpha-stands-after-leave-0152: `sleeps`: those of `removes` that go back to sleep (Sync::HolderSleeps).
    void Want(u64 main, std::vector<Pose> poses, std::vector<u64> removes,
              std::vector<PlayWish> plays, std::vector<u64> sleeps) {
        std::lock_guard lock(mutex_);
        sleeps_ = std::move(sleeps);
        main_ = main;
        poses_ = std::move(poses);
        removes_ = std::move(removes);
        plays_ = std::move(plays);
        ++want_seq_;  // (fix-twinrova-takeover-wait-idle-0144: wish lists made before a release gate nothing, Handover)
        std::erase_if(plays_, [this](const PlayWish& p) { return CoopCopyGate::OldPlay(handover_, p, want_seq_); });
        // jitter-b: the time the wishes are for (Share was given that game frame's time).
        want_ms_ = CoopFrameClock::PresentAgeUs() != 0 ? CoopFrameClock::PresentAtMs() : SteadyMs();
    }

    // Row 344: the copies' stun looks (CoopColors::StunLooks), written at the start of each game frame on the calc
    // thread: plain stores, as the game's setter 0x2e1e970 makes them, so the dirty bits are not raced.
    // Row 349: with them the hurt looks (the hit flash colour and the damage look, CoopColors::HurtLooks).
    void WantStuns(std::vector<CoopColors::StunLooks::Want> wants, std::vector<CoopColors::HurtLooks::Want> hurts) {
        std::lock_guard lock(mutex_);
        stun_wants_ = std::move(wants);
        hurt_wants_ = std::move(hurts);
    }
    // Sharing stopped: the next game frame ends every look we wrote (on copies still alive), then writes none.
    void EndStuns() {
        std::lock_guard lock(mutex_);
        stun_wants_.clear();
        hurt_wants_.clear();
        stun_end_ = true;
        status_wants_.clear();  // design-enemy-status-looks P1: every condition we started ends with them
    }
    // design-enemy-status-looks P1: each copy's owner's condition (CoopStatus::StatusLooks), started and ended at the
    // start of each game frame on the calc thread beside the stun looks.
    void WantStatuses(std::vector<CoopStatus::StatusLooks::Want> wants) {
        std::lock_guard lock(mutex_);
        status_wants_ = std::move(wants);
    }
    // The copies wearing a condition we started, as of the last game frame (present thread: the tick and pose rules).
    std::vector<std::pair<u64, CoopStatus::Kind>> StatusWorn() {
        std::lock_guard lock(mutex_);
        return status_worn_;
    }

    // The basement's turning floor (coop_pivot.h): turned to `t` from the next game frame on, one write a frame
    // through the game's set-matrix call (its collision turns with it) until the turn is done.
    // Row 362: `dir` is the shared direction the turn goes to; once it is done the floor's own AI is told it too
    // (its blackboard's kDirKeys, the game's setter), so our player's next push counts from it.
    void TurnFloor(u64 main, u64 actor, const std::array<float, 3>& at, const CoopPivot::Turn& t, int dir) {
        std::lock_guard lock(mutex_);
        main_ = main;
        floor_ = FloorTurn{actor, at, t, CoopPivot::DirOf(dir)};
        floor_dir_.reset();
    }
    // fix-mirror-push-after-turn-0153: tells a mirror's or the statue's AI (coop_pivot.h kCapstans) that it stands at
    // `dir`, with the floor's setter (FloorDirCall), after what is queued before it.
    void TellCapstan(u64 actor, int dir, std::string who) {
        std::lock_guard lock(mutex_);
        capstan_dirs_.push_back(FloorDir{actor, dir, 0, {}, {}, {}, std::move(who)});
    }
    void StopFloor() {
        std::lock_guard lock(mutex_);
        floor_.reset();
        floor_dir_.reset();
    }

    // Row 362 (calc thread, under mutex_): a turn we drove is done; the floor's AI still counts pushes from its
    // own CurrentDirIndex (coop_pivot.h kDirKeys). fix-pivot-dir-keys: those keys are the Capstan module graph's own
    // board's, not the actor's blackboard (coop_pivot.h ai): each key that differs from the turn's direction is set
    // there with the board's own setter (its vtable +0x70, as ExecuteBlackboardSetS32 calls it), one key a step;
    // after the last call each is read back for the log line.
    std::optional<CoopPuppet::Call> FloorDirCall(CoopPuppet::Guest& guest) {
        FloorDir& d = *floor_dir_;
        const CoopPivot::ReadFn read = [&guest](u64 a, void* out, std::size_t n) { return guest.Read(a, out, n); };
        const bool alive = Alive(guest, d.actor);
        while (alive && d.key < CoopPivot::kDirKeys.size()) {
            const std::string_view key = CoopPivot::kDirKeys[d.key++];
            const auto found = CoopPivot::FindAiKey(read, d.actor, key, true);
            u64 vtable = 0, setter = 0;
            if (!found || !guest.Read(found->board, &vtable, 8) || vtable == 0 ||
                !guest.Read(vtable + CoopPivot::ai::kVtS32Set, &setter, 8) || setter == 0) {
                d.missing += (d.missing.empty() ? "" : ", ") + std::string(key);
                continue;
            }
            const auto now = CoopPivot::BoardValue(read, found->board, found->index, true);
            if (now == d.dir) {
                continue;
            }
            d.was += (d.was.empty() ? "" : ", ") + std::string(key) + " " +
                     (now ? std::to_string(*now) : std::string("bound"));
            d.set.push_back(*found);
            CoopPuppet::Call c;
            c.function = setter;
            c.x[0] = found->board;
            c.x[1] = static_cast<u64>(static_cast<u32>(found->index));
            c.x[2] = static_cast<u64>(static_cast<u32>(d.dir));
            return c;
        }
        if (!d.missing.empty()) {
            LOG_WARNING(Core,
                        "coop: pivot: our {}'s AI was not told direction {}: {} not found in its AI's boards ({})",
                        d.who, d.dir, d.missing,
                        alive ? CoopPivot::GraphFiles(CoopPivot::AiGraphsOf(read, d.actor)) : "gone");
        }
        if (!d.set.empty()) {
            std::string kept;
            for (std::size_t i = 0; i < d.set.size(); ++i) {
                const auto now = alive ? CoopPivot::BoardValue(read, d.set[i].board, d.set[i].index, true) : std::nullopt;
                if (now && *now != d.dir) {
                    kept += (kept.empty() ? "" : ", ") + std::to_string(*now);
                }
            }
            if (kept.empty()) {
                LOG_INFO(Core, "coop: pivot: our {}'s AI counts pushes from direction {} now (was {}; {}'s board; row 362)",
                         d.who, d.dir, d.was, d.set.front().file);
            } else {
                LOG_WARNING(Core, "coop: pivot: our {}'s AI keeps {} after its setter was given direction {} (was {})",
                            d.who, kept, d.dir, d.was);
            }
        }
        floor_dir_.reset();
        return std::nullopt;
    }

    // deku-visuals-b (issue 147): run the game's own push-node start on a
    // block another game moved (CoopWorld::BlockNode::kStart_fn), on the
    // next game frame, after that frame's pose writes. `node` is checked by
    // its vtable again then.
    void StartBlockNode(u64 node, u64 actor, const coop::protocol::Vec3& from,
                        const coop::protocol::Vec3& to, bool untouched) {
        std::lock_guard lock(mutex_);
        if (node_starts_.size() < 16) {
            node_starts_.push_back({node, actor, from, to, untouched});
        }
    }

    // Node starts made and skipped since the last ask (for the 5 s log line).
    std::pair<std::size_t, std::size_t> TakeNodeStarts() {
        std::lock_guard lock(mutex_);
        return {std::exchange(node_started_, 0), std::exchange(node_skipped_, 0)};
    }

    // Calls made since the last ask (for the 5 s log line).
    std::array<std::size_t, 4> TakeCounts() {
        std::lock_guard lock(mutex_);
        const std::array<std::size_t, 4> counts{moved_, deleted_, played_, framed_};
        moved_ = 0;
        deleted_ = 0;
        played_ = 0;
        framed_ = 0;
        return counts;
    }

    // Issue 239: where each copy was last written (for a followed one what the Follower drew, not the place wished),
    // so the walk's own-AI pull (NoteDrift, issue 101) is measured from what the game was given. Only copies still
    // put each game frame (CoopFollow::Puts): none left to its own event.
    std::unordered_map<u64, coop::protocol::Vec3> Drawn() {
        std::lock_guard lock(mutex_);
        return puts_.At();
    }

    // design-boss-copy-smooth-0151 S3 (N1): how far each copy moved by itself between two of our puts, read right
    // before each put, since the last ask.
    std::unordered_map<u64, CoopFollow::Puts::Moved> TakeMoved() {
        std::lock_guard lock(mutex_);
        return puts_.TakeMoved();
    }

    // Issue 239 probe, since the last ask: followed copies' steps against their step a written frame before
    // (avg, max metres, count). Even movement: ~0; a turn, a start or a stop: a few cm.
    std::tuple<float, float, std::size_t> TakeUneven() {
        std::lock_guard lock(mutex_);
        const auto out = std::make_tuple(uneven_count_ ? uneven_sum_ / uneven_count_ : 0.0f, uneven_max_,
                                         uneven_count_);
        uneven_sum_ = 0.0f;
        uneven_max_ = 0.0f;
        uneven_count_ = 0;
        return out;
    }

    // design-boss-copy-smooth-0151 P1: each boss copy's plays, frame sets, sets given up and owner sample spacing
    // (slot 0) since the last ask; its 10 s log line.
    struct BossAnim {
        std::size_t plays = 0;
        std::size_t sets = 0;
        std::size_t gave_up = 0;
        std::size_t replays = 0;      // S1: the owner played the same name again (its play count moved)
        std::size_t own_refused = 0;  // S2: its own AI's asks refused (every slot)
        u64 last_sample = 0;
        u64 spacing_sum_ms = 0;
        u64 spacing_max_ms = 0;
        std::size_t spacings = 0;
        CoopBossSmooth::Lead lead;      // design-boss-copies-0152 P0: its plays against its place
        CoopBossSmooth::Counts steps;   // ... and its drawn steps (filled by TakeBossAnim)
    };
    std::vector<std::pair<u64, BossAnim>> TakeBossAnim() {
        std::lock_guard lock(mutex_);
        std::vector<std::pair<u64, BossAnim>> out(boss_anim_.begin(), boss_anim_.end());
        boss_anim_.clear();
        for (auto it = boss_steps_.begin(); it != boss_steps_.end();) {
            const CoopBossSmooth::Counts steps = it->second.Take();
            const auto b = std::find_if(out.begin(), out.end(), [&it](const auto& e) { return e.first == it->first; });
            if (b != out.end()) {
                b->second.steps = steps;
            } else if (steps.moving != 0) {  // (placed, but it had no play: moved all the same)
                out.emplace_back(it->first, BossAnim{}).second.steps = steps;
            }
            it = steps.moving + steps.resting == 0 ? boss_steps_.erase(it) : std::next(it);  // (none: it left)
        }
        return out;
    }

    // Townspeople, since the last ask: plays put under the copy's own AI's
    // name, names given back, frames set.
    std::array<std::size_t, 3> TakeNpc() {
        std::lock_guard lock(mutex_);
        return {std::exchange(aliased_, 0), std::exchange(unaliased_, 0),
                std::exchange(npc_framed_, 0)};
    }

    // The owner's animation a copy plays while its slot names its AI's one
    // (empty: not aliased, the slot's name is what plays).
    std::string AliasedPlay(std::uint64_t actor) {
        std::lock_guard lock(mutex_);
        const auto* entry = aliases_.Find(actor);
        return entry ? entry->played : std::string();
    }

    std::optional<CoopPuppet::Call> Step(CoopPuppet::Guest& guest, bool after_call,
                                         std::uint64_t result, std::uint64_t now_ms) {
        std::lock_guard lock(mutex_);
        if (after_call && allocating_) {
            allocating_ = false;
            block_ = result;
            return std::nullopt;  // next frame
        }
        if (after_call && still_after_) {
            // Row 385: the teleport of a held copy just ran: its speed is cleared by its controller's own call.
            if (auto c = StillCall(guest, *std::exchange(still_after_, std::nullopt))) {
                return c;
            }
        }
        if (after_call && node_ask_) {
            // Row 244: the game's own answer to what the start would ask (ForceOnState, kLogicBoolFn) for a followed
            // block. On, with the rest off its goal: the start would put it back on its answer (the room load of a
            // cleared puzzle), in our game only. Then not started: its places only go to the rest, as the mover's
            // node is (its own pull never starts it again). Else the start runs now, as before.
            const NodeStart n = *std::exchange(node_ask_, std::nullopt);
            const bool force_on = (result & 1) != 0;
            coop::protocol::Vec3 goal{NAN, NAN, NAN};
            for (int i = 0; i < 3; ++i) {
                guest.Read(n.node + CoopWorld::BlockNode::kGoal + 4u * i, &goal[i], 4);
            }
            if (CoopWorld::NodeMayStartAgain(force_on, goal, n.to)) {
                if (auto start = NodeStartCall(guest, n)) {
                    return start;
                }
            } else {
                const float dx = n.to[0] - goal[0], dz = n.to[2] - goal[2];
                const std::string put = PutNodeAtRest(guest, n);
                LOG_INFO(Core, "coop: world: push node {:x}: its block's ForceOnState is on (its room's puzzle is "
                               "cleared) and it rests {:.2f} m off its answer: not started again (its start would "
                               "put it back on the answer); {} (row 244)",
                         n.node, std::sqrt(dx * dx + dz * dz), put.empty() ? "its places already at the rest" : put);
            }
        }
        if (after_call && node_after_) {
            // Row 244: the node's own start just ran on a followed block. Its target is a cell of its grid
            // (CoopWorld::NodeTargetAtRest): a block left between cells by another player would slide there by
            // itself in our game only (under our Link's grip too). Both places are put where it rests: idle there,
            // its next push goes on from it as in the mover's game.
            const NodeStart n = *std::exchange(node_after_, std::nullopt);
            float target[3] = {NAN, NAN, NAN};
            for (int i = 0; i < 3; ++i) {
                guest.Read(n.node + CoopWorld::BlockNode::kTarget + 4u * i, &target[i], 4);
            }
            const float dx = target[0] - n.to[0], dy = target[1] - n.to[1], dz = target[2] - n.to[2];
            if (const std::string put = PutNodeAtRest(guest, n); !put.empty()) {
                LOG_INFO(Core, "coop: world: push node {:x}: its start aimed {:.2f} m from where the block rests "
                               "(a rest between grid cells); {}, so it does not slide there by itself (row 244)",
                         n.node, std::sqrt(dx * dx + dy * dy + dz * dz), put);
            }
        }
        if (after_call && alias_after_) {
            // The play just made, on a townsperson: its slot names what its
            // own AI asked for again, so that AI's request of every frame
            // finds it there and leaves our animation playing.
            const auto [actor, name_at, name, played] = *std::exchange(alias_after_, std::nullopt);
            const u64 controller = Controller(guest, actor);
            const u64 slot = controller != 0 ? Slot0(guest, controller) : 0;
            if (slot != 0 && guest.Write(slot + kAsSlotName, &name_at, 8)) {
                aliases_.Played(actor, played, name_at, name);
                ++aliased_;
            }
        }
        if (after_call && frame_after_) {
            // The play just made: start it at the owner's frame, not at 0.
            const auto [actor, index, frame] = *frame_after_;
            frame_after_.reset();
            if (const u64 controller = Controller(guest, actor); controller != 0) {
                return SetFrame(controller, frame, index);
            }
        }
        if (!after_call) {
            feed_after_.Drop();  // its play's frame ended before we were asked again
        } else if (auto c = feed_after_.Take(guest, main_)) {
            // fix-king-dodongo-inhale-fx-0152: the play just made (at its frame) is told to the copy's effect and sound
            // users with the game's own call, or its next frame forgets it was made and they never start.
            if (const u64 fed = feed_after_.Fed(); fed == 1 || fed % 500 == 0) {
                LOG_INFO(Core, "coop: objects: {} plays on copies told to their own effects and sounds, {} the game does "
                               "not feed now",
                         fed, feed_after_.NotFed());
            }
            return c;
        }
        if (!after_call) {
            still_after_.reset();  // (its teleport's after-call never came)
            alias_after_.reset();  // its play's frame ended before we were asked again
            node_after_.reset();   // (its after-call never came: nothing to check)
            if (node_ask_ && node_starts_.size() < 16) {
                node_starts_.push_back(*node_ask_);  // its answer never came: asked again on the next frame
            }
            node_ask_.reset();
            for (const u64 actor : std::exchange(releases_, {})) {
                u32 flags = 0;
                if (!Alive(guest, actor) || !guest.Read(actor + kActorFlags, &flags, 4)) {
                    continue;
                }
                if ((flags & kWarpBit) != 0) {
                    flags &= ~kWarpBit;
                    guest.Write(actor + kActorFlags, &flags, 4);
                    ++released_;
                } else {
                    ++release_clear_;
                }
            }
            if (block_ == 0 && main_ != 0 && !allocating_ &&
                (!plays_.empty() || !node_starts_.empty() || floor_.has_value() || !wakes_.empty() ||
                 !leftovers_.empty() ||
                 std::any_of(poses_.begin(), poses_.end(), [](const Pose& p) { return p.still; })) &&
                !alloc_tried_) {
                allocating_ = true;
                alloc_tried_ = true;
                CoopPuppet::Call c;
                c.function = main_ + kMalloc;
                c.x[0] = kBlockSize;
                return c;
            }
            work_plays_ = plays_;
            work_seq_ = want_seq_;
            work_idle_gate_ = idle_gate_;
            next_play_ = 0;
            TrimPlayNotes();  // issue #242: per-actor notes of copies no longer played (coop_mem_probe.h)
            GateFrame(guest, now_ms);
            if (block_ != 0) {
                work_node_starts_ = std::exchange(node_starts_, {});
            }
            next_node_start_ = 0;
            work_rest_wakes_ = std::exchange(rest_wakes_, {});
            Unalias(guest);
            work_wakes_ = std::exchange(wakes_, {});
            next_wake_ = 0;
            // The queued hits (coop_hit_replay.h: its own locks, never this mutex_ again).
            if (main_ != 0) {
                for (const auto& w : replayer_.Run(guest, now_ms, [&](u64 a) { return Alive(guest, a); })) {
                    // Difficulty: the player who dealt it had it scaled; the Life step takes it as it is.
                    CoopDifficulty::TheKinds().Pass(w.life, w.amount, CoopDifficulty::SteadyMs());
                    ++replayed_;
                    LOG_INFO(Core, "coop: objects: copy {:#x} replays a hit of {} (id {:#x}{}{})", w.actor, w.amount,
                             w.id, w.exact ? ", where it landed in the hitter's game" : "",
                             w.real ? ", the hit the other game took" : ", the stand-in sword hit");
                }
            }
            if (holding_) {
                WriteHolds(guest);
            }
            {  // row 344: the copies' stun looks, only on actors still alive (asleep ones too)
                const auto alive = [&](std::uint64_t a) { return Alive(guest, a, true); };
                if (std::exchange(stun_end_, false)) {
                    stun_looks_.EndAll(guest, alive);
                    hurt_looks_.EndAll(guest, alive);  // row 349
                    status_looks_.EndAll(guest, alive);  // design-enemy-status-looks P1
                    CoopBurnLookGame::EndCopies();         // design-rogue-stun-burn-0145 B2: their flames with them
                }
                // design-enemy-status-looks P1: the owners' conditions on our copies (the game's own start / heal).
                if (!status_wants_.empty() && !std::exchange(status_guess_said_, true)) {
                    for (const char* guess : CoopStatus::kGuessLines) LOG_INFO(Core, "coop: {}", guess);
                }
                for (const auto& line : status_looks_.Show(guest, status_wants_, alive, SteadyMs())) {
                    LOG_INFO(Core, "coop: objects: {}", line);
                }
                status_worn_ = status_looks_.Worn();
                {  // design-rogue-stun-burn-0145 B2: a copy we started burning wears the owner's enemy's flames too
                    std::vector<std::pair<u64, std::string>> burning;
                    for (const auto& [actor, kind] : status_worn_) {
                        if (kind != CoopStatus::Kind::burning) continue;
                        const auto w = std::find_if(status_wants_.begin(), status_wants_.end(),
                                                    [a = actor](const CoopStatus::StatusLooks::Want& x) { return x.actor == a; });
                        burning.emplace_back(actor, w != status_wants_.end() ? w->name : std::string());
                    }
                    CoopBurnLookGame::Copies(burning, main_);
                }
                // design-enemy-status-looks P4 (U6): with the native seat on, another player's horse is the game's own
                // Epona; whether her body takes a condition at all is said once per answer (read only).
                if (CoopRide::HorseSeatOn()) {
                    for (const u64 horse : CoopRide::CopyHorseActors()) {
                        if (const auto line = horse_check_.Note(guest, horse)) {
                            if (!std::exchange(horse_guess_said_, true)) {
                                LOG_INFO(Core, "coop: objects: {}", CoopStatus::kHorseGuess);
                            }
                            LOG_INFO(Core, "coop: objects: {}", *line);
                        }
                    }
                }
                // design-enemy-status-looks P3: a form's status hit on us starts the game's own condition on our
                // shown body (our form's actor while formed, else our Link).
                if (CoopStatus::TheSelfStarts().Pending() != 0) {
                    const u64 form = CoopEnemyFormsGame::OurFormActor();
                    const u64 body = form != 0 ? form : OurLiveLinkActor(guest).value_or(0);
                    for (const auto& line : CoopStatus::TheSelfStarts().Run(guest, body)) {
                        LOG_INFO(Core, "coop: objects: {}", line);
                    }
                }
                {  // Heroes vs Villains: an ice arrow's freeze, the game's own Frozen on our form's actor
                    CoopFormFreeze::FormFreeze::Body body;
                    body.allowed = CoopHvMode::InForce().on;
                    body.actor = CoopEnemyFormsGame::OurFormActor();
                    body.kind = CoopEnemyFormsGame::CameraKind();
                    if (const auto life = CoopEnemyFormsGame::OurFormLifePair()) body.life = life->life;
                    const auto out = CoopFormFreeze::Ours().Run(guest, body, alive, CoopStatus::BoardNowMs());
                    for (const auto& line : out.lines) LOG_INFO(Core, "coop: {}", line);
                    if (out.flinch) CoopEnemyFormsGame::AskReaction();
                }
                // Raid: Ganon's light shock off while several players' light arrows are needed (before the starts below).
                for (const auto& line : CoopGanonArrows::TheShock().Run(guest, alive)) {
                    LOG_INFO(Core, "coop: {}", line);
                }
                // fix-boss-guest-stun-0152: another player's item stun on ours starts the item's own condition.
                for (const auto& line : CoopStunStart::TheStarts().Run(guest, SteadyMs(), alive)) {
                    LOG_INFO(Core, "coop: objects: {}", line);
                }
                const std::uint64_t looks_now = CoopEvery::NowUs();
                stun_looks_.Show(guest, stun_wants_, alive, looks_now);
                hurt_looks_.Show(guest, hurt_wants_, alive, looks_now);  // row 349: the owner's hit flash
                // fix-hit-flash-stays-0152: a look our own game left on a copy, ended.
                for (const auto& line : stun_looks_.TakeEnded()) LOG_INFO(Core, "coop: objects: {}", line);
                for (const auto& line : hurt_looks_.TakeEnded()) LOG_INFO(Core, "coop: objects: {}", line);
                // design-enemy-sync phase 4: row 344's proof in the owner's logs, at most a line a second each.
                if (const auto line = stun_looks_.Say(looks_now)) {
                    LOG_INFO(Core, "coop: objects: {}", *line);
                }
                if (const auto line = hurt_looks_.Say(looks_now)) {
                    LOG_INFO(Core, "coop: objects: {}", *line);
                }
            }
            work_ = poses_;
            floor_due_ = floor_.has_value();
            std::erase_if(follow_, [this](const auto& f) {  // jitter-b: copies no longer followed
                return std::none_of(work_.begin(), work_.end(),
                                    [&f](const Pose& p) { return p.actor == f.first && p.velocity; });
            });
            {
                std::unordered_set<u64> put;
                for (const Pose& p : work_) {
                    put.insert(p.actor);
                }
                puts_.Keep([&put](u64 a) { return put.contains(a); });
            }
            std::erase_if(steps_, [this](const auto& d) { return !follow_.contains(d.first); });
            if (resync_.Size() > 256) {  // jitter-b: copies that left
                std::unordered_set<u64> playing;
                for (const PlayWish& w : plays_) {
                    playing.insert(w.slot == 0 ? w.address : w.address ^ (static_cast<u64>(w.slot) << 56));
                }
                resync_.Keep(playing);
            }
            if (work_.size() > 1) {
                std::rotate(work_.begin(), work_.begin() + (++turn_ % work_.size()), work_.end());
            }
            work_removes_.clear();
            for (const u64 a : removes_) {
                if (CoopCopyGate::HowRemoved(a, sleeps_, asked_.contains(a)) != CoopCopyGate::RemoveBy::none) {
                    work_removes_.push_back(a);
                }
            }
            if (removes_.empty()) {
                asked_.clear();
            }
            work_sleeps_ = sleeps_;
            next_ = 0;
            next_remove_ = 0;
        }
        if (main_ == 0) {
            return std::nullopt;
        }
        // scrub-owner-change-0152: before the boss table's caller (after this one) lets its AI choose again.
        while (!leftovers_.empty() && block_ != 0) {
            const u64 actor = leftovers_.back();
            leftovers_.pop_back();
            if (auto c = LeftoverCall(guest, actor)) {
                return c;
            }
        }
        if (!after_call && aim_) {
            if (auto c = AimStep(guest)) {
                return c;
            }
        }
        for (const auto& [actor, name] : std::exchange(work_rest_wakes_, {})) {
            const u64 controller = Alive(guest, actor) ? Controller(guest, actor) : 0;
            if (controller != 0 && SlotName(guest, controller) != name) {
                LOG_INFO(Core, "coop: objects: {:#x} became ours: its own AI's '{}' is its rest: not played over "
                               "its move (fix-plant-stays-hidden-0152)", actor, name);
            }
        }
        while (next_wake_ < work_wakes_.size() && block_ != 0) {
            const auto [actor, name, index, over, own_hit] = work_wakes_[next_wake_++];
            if (!Alive(guest, actor)) {
                continue;
            }
            const u64 controller = Controller(guest, actor);
            if (controller == 0 || (index != 0 && !HasSlot(guest, controller, index)) ||
                (!own_hit && SlotName(guest, controller, index) == name)) {
                continue;  // its AI already plays it again (S4: each hit's flinch starts, the one before still shown or not)
            }
            if (!over.empty() && AnimationBase(SlotName(guest, controller, index)) != AnimationBase(over)) {
                continue;  // (it left what the take-over watch saw it stuck in)
            }
            const u64 text = Cell(guest, name);
            if (text == 0) {
                continue;
            }
            std::array<std::uint8_t, 0x30> request{};
            const float unset = -1.0f;
            const float rate = 1.0f;
            std::memcpy(request.data() + 0x00, &actor, 8);
            std::memcpy(request.data() + 0x08, &text, 8);
            std::memcpy(request.data() + 0x10, &index, 4);
            std::memcpy(request.data() + 0x14, &rate, 4);
            std::memcpy(request.data() + 0x18, &unset, 4);
            std::memcpy(request.data() + 0x1c, &unset, 4);
            if (!guest.Write(block_ + kBlockRequest, request.data(), request.size())) {
                continue;
            }
            played_at_.erase(index == 0 ? actor : actor ^ (static_cast<u64>(index) << 56));  // (the plays' own key)
            if (own_hit) {
                LOG_INFO(Core, "coop: objects: copy {:#x}: our hit: its own '{}' at once (sync all S4)", actor, name);
            } else {
                ++woken_;
                LOG_INFO(Core, "coop: objects: {:#x} became ours: plays its own AI's '{}' again (slot {}, issue 157)",
                         actor, name, index);
            }
            feed_after_.Played(actor, false);
            CoopPuppet::Call c;
            c.function = main_ + kPlayAs;
            c.x[0] = block_ + kBlockRequest;
            return c;
        }
        while (next_play_ < work_plays_.size() && block_ != 0) {
            const PlayWish& p = work_plays_[next_play_++];
            if (!Alive(guest, p.address) || CoopCopyGate::OldPlay(handover_, p, work_seq_)) {
                continue;
            }
            const u64 controller = Controller(guest, p.address);
            if (controller == 0 || (p.slot != 0 && !HasSlot(guest, controller, p.slot))) {
                continue;
            }
            // Issue 150: a boss's other slots keep their own entries; only
            // slot 0 can be the copy's own AI taking over.
            const u64 key = p.slot == 0 ? p.address : p.address ^ (static_cast<u64>(p.slot) << 56);
            if (CoopHitWindow::ThePlaying().Has(p.address)) {
                // design-boss-copies-0152 P7: it plays its own reaction to our hit. The owner's plays wait, and what they
                // were is known after it: none is started again, and our reaction is no ask of its AI.
                play_counts_[key] = {p.owner, p.play_count};
                if (const std::string own = SlotName(guest, controller, p.slot);
                    !own.empty() && !IsStunAnimation(own) && !IsDeathAnimation(own)) {
                    played_at_[key] = {own, now_ms};
                    if (p.slot == 0) {
                        shown_[p.address] = own;
                    }
                }
                continue;
            }
            if (p.slot == 0 && p.gate && !p.boss && flinches_.Known(p.address)) {
                // design-sync-all-0152 S4: its own flinch to our hit runs, or its owner's to the same hit would start.
                float at = 0.0f;
                const bool read = PlayFrame(guest, controller, at);
                const std::string own = SlotName(guest, controller);
                const bool ran = flinches_.Playing(p.address);
                const std::uint64_t left_out = flinches_.LeftOut();
                if (flinches_.Keeps(p, own, CoopCopyGate::TheTable().PassedHit(controller), read ? at : 0.0f, now_ms)) {
                    if (!ran && flinches_.Playing(p.address)) {
                        wanted_.erase(p.address);  // (what it asked before is over: never given back over this)
                        LOG_INFO(Core, "coop: objects: copy {:#x}: our hit: its own '{}' runs (sync all S4)", p.address, own);
                    }
                    if (flinches_.LeftOut() != left_out) {
                        LOG_INFO(Core, "coop: objects: copy {:#x}: its owner's '{}' to our hit is not started again "
                                       "(sync all S4: {} own flinches, {} answers left out so far)",
                                 p.address, p.name, flinches_.Shown(), flinches_.LeftOut());
                    }
                    // As above: known, so that nothing is started again and it is no ask of its AI.
                    play_counts_[key] = {p.owner, p.play_count};
                    if (!own.empty() && !IsStunAnimation(own) && !IsDeathAnimation(own)) {
                        played_at_[key] = {own, now_ms};
                        shown_[p.address] = own;
                    }
                    continue;
                }
            }
            // Checked every game frame: the copy's own AI may have put its
            // own animation back since the last one.
            const float rate = p.rate;
            const u64 since = now_ms >= want_ms_ ? std::min<u64>(now_ms - want_ms_, 100) : 0;
            const std::int64_t since_us = static_cast<std::int64_t>(since) * 1000;
            // A townsperson's, enemy's or boss's (coop_npc_anim.h): the playing frame, inside its loop.
            const float frame = WishFrame(p, since_us);
            BossAnim* const boss_anim = BossAnimOf(p);  // design-boss-copy-smooth-0151 P1: its 10 s line
            if (boss_anim != nullptr && p.slot == 0 && p.sample != boss_anim->last_sample) {
                if (boss_anim->last_sample != 0 && p.sample > boss_anim->last_sample) {
                    const u64 spacing_ms = (p.sample - boss_anim->last_sample) / 1000;
                    boss_anim->spacing_sum_ms += spacing_ms;
                    boss_anim->spacing_max_ms = std::max(boss_anim->spacing_max_ms, spacing_ms);
                    ++boss_anim->spacings;
                }
                boss_anim->last_sample = p.sample;
            }
            // Row 413: a frame-sent copy's frame is put only where it is a place in the animation (FrameToSet);
            // else it plays from its start and runs on its own (never seeked past its end: a frozen pose).
            const std::optional<float> to_set =
                p.play_frame ? CoopNpcAnim::FrameToSet(frame, p.loop) : std::optional<float>(frame);
            const std::string slot_name = SlotName(guest, controller, p.slot);
            const u64 slot_name_at = p.alias ? SlotNameAt(guest, controller) : 0;
            const bool shows = p.alias ? aliases_.Shows(p.address, p.name, slot_name_at, slot_name)
                                       : slot_name == p.name;
            // design-boss-copy-smooth-0151 S1: the owner played the same name again (its play count moved): played
            // again here once, unless the copy's own slot just started it (no second start).
            bool replay = false;
            if (shows && p.play_count >= 0) {
                float started = 0.0f;
                replay = OwnerPlayedAgain(play_counts_[key], p,
                                          PlayFrame(guest, controller, started, p.slot) ? std::optional(started)
                                                                                         : std::nullopt);
                if (replay && boss_anim != nullptr) {
                    ++boss_anim->replays;
                }
            }
            if (p.boss && shows) {
                CoopBossNative::TheTable().NoteShownPlay(p.address, p.name, p.slot);  // (a boss resumed: GiveBackPlay)
            }
            if (p.slot == 0) {
                // The owner plays what the copy's own AI had asked for: that ask is answered, never given back later.
                if (const auto w = wanted_.find(p.address);
                    w != wanted_.end() && AnimationBase(w->second.first) == AnimationBase(p.name)) {
                    wanted_.erase(w);
                }
                if (shows) {
                    shown_[p.address] = p.name;
                }
            }
            if (shows && !replay) {
                auto& checked = checked_sample_[key];
                if (checked == p.sample) {
                    continue;
                }
                checked = p.sample;
                // jitter-b + design-boss-copy-smooth-0151 P1: a play_frame copy (a boss's every slot too) compares
                // its slot's playing frame and is set at most once a second (CheckCopyFrame).
                float now_frame = 0.0f;
                const bool read = p.play_frame ? PlayFrame(guest, controller, now_frame, p.slot)
                                               : SlotFrame(guest, controller, now_frame, p.slot);
                const CopyFrameCheck check = CheckCopyFrame(
                    p, key, frame, read ? std::optional<float>(now_frame) : std::nullopt, now_ms, resync_);
                if (check.gave_up) {
                    LOG_INFO(Core, "coop: npc-anim: copy {:#x} '{}'{}: its frame sets do not take "
                                   "({:.1f} frames off): left to its own playback",
                             p.address, p.name, p.slot == 0 ? std::string() : fmt::format(" on slot {}", p.slot),
                             check.gap);
                    if (boss_anim != nullptr) {
                        ++boss_anim->gave_up;
                    }
                }
                if (!check.set) {
                    continue;
                }
                if (p.play_frame) {
                    ++npc_framed_;
                }
                if (boss_anim != nullptr) {
                    ++boss_anim->sets;
                }
                ++framed_;
                return SetFrame(controller, *check.set, p.slot);
            }
            // Issue 195: a chest shown open is played again only over its
            // closed idle, never over its own opening (our Link opens it).
            if (!slot_name.empty() && !PlaysOver(slot_name, p.only_over)) {
                continue;
            }
            // Row 175 (runs 20261120-142219, -135153): our arrow's hit made the painting copy's own AI play its
            // death, and the owner's 'Pct_Wait' put here at once erased it before any walk saw it (its death here
            // is read from its own animation). Not covered: a death is told to Sync now (TakeOwnDeaths). One we
            // played there (the owner's death or stun, row 169) is the owner's and is covered as usual.
            const auto played = played_at_.find(key);
            const bool played_by_us = played != played_at_.end() &&
                                      AnimationBase(played->second.first) == AnimationBase(slot_name);
            if (!played_by_us && CoversOwnReaction(p, slot_name)) {
                CoopBossBones::GiveWay(p.address, CoopEvery::NowUs());  // P5: seen, not covered by the owner's bones
                if (IsDeathAnimation(slot_name) && own_deaths_.size() < 256 &&
                    std::none_of(own_deaths_.begin(), own_deaths_.end(),
                                 [&p](const auto& d) { return d.first == p.address; })) {
                    own_deaths_.emplace_back(p.address, slot_name);
                }
                if (kept_own_.size() >= 512) {
                    kept_own_.clear();
                }
                if (const auto [it, added] = kept_own_.insert(p.address); added) {
                    LOG_INFO(Core, "coop: objects: copy {:#x} shows its own '{}': the owner's '{}' is not put over it "
                                   "(row 175)",
                             p.address, slot_name, p.name);
                }
                continue;
            }
            kept_own_.erase(p.address);
            // Issue 157: the name we played last is gone from slot 0, so the
            // copy's own AI chose another one (a Peahat rising for our Link).
            // It is put back below at once, so the walk would rarely see it:
            // told to Sync as a wake (TakeTakeovers). A LOD variant of ours
            // is not the AI's.
            std::string took_over;
            if (const auto last = played_at_.find(p.address);
                p.slot == 0 && last != played_at_.end() && last->second.first == p.name &&
                !slot_name.empty() &&
                AnimationBase(slot_name) != AnimationBase(p.name)) {
                took_over = slot_name;
                if (gated_now_.contains(p.address)) {
                    ++gate_put_back_;  // enemy-sync N1: its own play got past the gate (another path than wrap 40)
                }
                if (took_over_.size() < 256) {
                    took_over_.emplace_back(p.address, slot_name);
                }
            }
            // fix-pr-511-handover-r2-0152: an animation of a boss copy's own AI covered here (it ran ungated: our own event,
            // no owner's sample for a moment) is as lost to it as a refused one. Other slots have no shown_: not ours.
            if (const auto own_shown = shown_.find(p.address);
                p.boss && (p.slot == 0 ? Sync::IsOwnAsk(slot_name, p.name, own_shown != shown_.end()
                                                                               ? std::string_view(own_shown->second)
                                                                               : std::string_view())
                                       : !played_by_us && Sync::IsOwnAsk(slot_name, p.name, {}))) {
                CoopBossNative::TheTable().NoteCoveredPlay(p.address, slot_name, p.slot);
            }
            // Remembered even on the first play we make on this copy (the
            // peahat rerun: its rise was the first thing the Mover put back,
            // so the check above had nothing to compare with). Never the owner's own last animation (shown_): it is
            // what the owner moved on from, no ask of this copy's AI (review-plant-stays-hidden-0152).
            const auto shown = shown_.find(p.address);
            if (p.slot == 0 &&
                Sync::IsOwnAsk(slot_name, p.name, shown != shown_.end() ? std::string_view(shown->second)
                                                                        : std::string_view())) {
                if (wanted_.size() >= 256) {
                    std::erase_if(wanted_, [now_ms](const auto& e) {
                        return now_ms - e.second.second > kWakeReplayMs;
                    });
                }
                if (wanted_.size() < 256) {
                    wanted_[p.address] = {slot_name, now_ms};
                }
            }
            const u64 text = Cell(guest, p.name);
            if (text == 0) {
                continue;
            }
            std::array<std::uint8_t, 0x30> request{};
            const float unset = -1.0f;
            const std::int32_t index = p.slot;
            std::memcpy(request.data() + 0x00, &p.address, 8);
            std::memcpy(request.data() + 0x08, &text, 8);
            std::memcpy(request.data() + 0x10, &index, 4);
            std::memcpy(request.data() + 0x14, &rate, 4);
            std::memcpy(request.data() + 0x18, &unset, 4);
            std::memcpy(request.data() + 0x1c, &unset, 4);
            if (!guest.Write(block_ + kBlockRequest, request.data(), request.size())) {
                continue;
            }
            ++played_;
            if (p.slot == 0) {
                shown_[p.address] = p.name;
            }
            if (p.play_count >= 0) {
                play_counts_[key] = {p.owner, p.play_count};  // S1: this play is the owner's count's
            }
            if (boss_anim != nullptr) {
                ++boss_anim->plays;
                // design-boss-copies-0152 P0: how far this play is ahead of the place shown now, once for each play of
                // the owner's whose start its samples showed.
                if (p.started != 0 && std::exchange(play_starts_[key], p.started) != p.started) {
                    boss_anim->lead.Play(static_cast<std::int64_t>(p.started) -
                                             static_cast<std::int64_t>(p.place_time) - since_us,
                                         p.started_age_ms);
                }
            }
            auto& last = played_at_[key];
            if (last.first != p.name || now_ms - last.second >= kPlayLogMs) {
                LOG_INFO(Core, "coop: objects: copy {:#x} plays '{}' at frame {:.1f}{}{}{}{}",
                         p.address, p.name, frame,
                         p.slot == 0 ? std::string() : fmt::format(" on slot {}", p.slot),
                         took_over.empty() ? "" : " (its own AI: '", took_over,
                         took_over.empty() ? "" : "')");
                last = {p.name, now_ms};
            }
            checked_sample_[key] = p.sample;
            if (to_set) {
                frame_after_ = std::make_tuple(p.address, p.slot, *to_set);
            } else {
                frame_after_.reset();  // row 413: from its start (the play request's own)
            }
            if (p.play_frame) {  // design-boss-copies-0152 P3: the set after this play leaves the timer at 0 too
                resync_.Played(key, p.name, to_set.value_or(0.0f), now_ms, p.run < 0.0f ? p.rate : p.run);
            }
            if (p.alias && slot_name_at != 0 && !slot_name.empty()) {
                alias_after_ = std::make_tuple(p.address, slot_name_at, slot_name, p.name);
            }
            feed_after_.Played(p.address, alias_after_.has_value());
            CoopPuppet::Call c;
            c.function = main_ + kPlayAs;
            c.x[0] = block_ + kBlockRequest;
            return c;
        }
        while (next_remove_ < work_removes_.size()) {
            const u64 a = work_removes_[next_remove_++];
            if (!Alive(guest, a)) {
                // Not awake now (another room, asleep): asked again on a
                // later frame. Marked asked only once really asked, or a
                // dead copy asleep when first asked stays for good (issue
                // 133: enemies left standing, frozen, for a late entrant).
                continue;
            }
            if (CoopCopyGate::HowRemoved(a, work_sleeps_, false) == CoopCopyGate::RemoveBy::sleep) {
                // fix-morpha-stands-after-leave-0152: as its own AI ends it (OneShotActorSleepThis, main+0x28b2bf0:
                // RequestSleep with reason 0), so that its maker finds it asleep and can wake it again.
                if (++slept_ <= 32 || slept_ % 100 == 0) {
                    LOG_INFO(Core, "coop: objects: {:#x} put back to sleep in its maker's holder, not deleted ({} so far)",
                             a, slept_);
                }
                CoopPuppet::Call c;
                c.function = main_ + CoopCopyAwake::kRequestSleep;
                c.x[0] = a;
                c.x[1] = 0;
                return c;
            }
            asked_.insert(a);
            ++deleted_;
            CoopPuppet::Call c;
            c.function = main_ + kRequestDelete;
            c.x[0] = a;
            c.x[1] = 0;
            return c;
        }
        // The turning floor (coop_pivot.h), once a frame while a turn is driven: its 3x3 for the turn's yaw now,
        // its own place kept; the last write is the turn's end.
        if (floor_due_) {
            floor_due_ = false;
            const FloorTurn f = *floor_;
            const u64 now = SteadyMs();
            if (f.turn.Done(now)) {
                floor_.reset();
                floor_dir_ = FloorDir{f.actor, f.dir, 0, {}, {}, {}, "floor"};  // after this last write (row 362)
            }
            if (main_ != 0 && Alive(guest, f.actor)) {
                const float yaw = f.turn.At(now) * 0.01745329f;
                const float sn = std::sin(yaw), cs = std::cos(yaw);
                const std::array<float, 12> m{f.at[0], f.at[1], f.at[2], cs, 0.0f, sn, 0.0f, 1.0f, 0.0f, -sn, 0.0f, cs};
                guest.Write(f.actor + kActorPosition, m.data(), sizeof(m));
                CoopPuppet::Call c;
                c.function = main_ + kSetMatrix;
                c.x[0] = f.actor;
                c.x[1] = 0;
                return c;
            }
        }
        if (!floor_dir_ && !floor_ && !capstan_dirs_.empty()) {
            floor_dir_ = std::move(capstan_dirs_.front());  // a mirror or the statue (TellCapstan)
            capstan_dirs_.erase(capstan_dirs_.begin());
        }
        if (floor_dir_ && !floor_) {
            if (auto c = FloorDirCall(guest)) {
                return c;
            }
        }
        // Poses last: the cave makes at most CoopSvc::kCallsPerFrame calls a
        // frame for everyone, and a scene may hold more copies than are left.
        // The list starts one further on each frame, so no copy is left out
        // twice in a row (run3, 2026-11-09: with 16 calls a frame, 3 to 5 of
        // 19 to 21 copies were never moved and no animation was ever played).
        while (next_ < work_.size()) {
            const Pose& p = work_[next_++];
            if (!Alive(guest, p.actor, p.asleep)) {
                puts_.Forget(p.actor);
                continue;
            }
            Pose followed = p;
            if (p.velocity) {
                const CoopFollow::Vec3 at{p.transform[0], p.transform[1], p.transform[2]};
                const auto drawn = follow_[p.actor].Step(at, *p.velocity, want_ms_, cadence_.At(now_ms));  // jitter-2: even
                std::copy(drawn.begin(), drawn.end(), followed.transform.begin());
                // Issue 239 probe: how uneven the drawn steps are (this step against the last one, metres).
                if (const auto was = puts_.At().find(p.actor); was != puts_.At().end()) {
                    coop::protocol::Vec3 step{};
                    for (std::size_t i = 0; i < 3; ++i) {
                        step[i] = drawn[i] - was->second[i];
                    }
                    if (const auto last = steps_.find(p.actor); last != steps_.end()) {
                        float u2 = 0.0f;
                        for (std::size_t i = 0; i < 3; ++i) {
                            const float u = step[i] - last->second[i];
                            u2 += u * u;
                        }
                        const float u = std::sqrt(u2);
                        if (std::isfinite(u)) {
                            uneven_sum_ += u;
                            uneven_max_ = std::max(uneven_max_, u);
                            ++uneven_count_;
                        }
                    }
                    steps_[p.actor] = step;
                }
            }
            CoopFollow::Vec3 found{};
            const bool read = guest.Read(p.actor + kActorPosition, found.data(), sizeof found);
            puts_.Put(p.actor, read ? std::optional(found) : std::nullopt,
                      {followed.transform[0], followed.transform[1], followed.transform[2]});
            if (p.boss && (boss_steps_.size() < 64 || boss_steps_.contains(p.actor))) {  // design-boss-copies-0152 P0
                std::optional<CoopBossSmooth::Mat3> turn;
                if (p.rotation) {
                    std::copy(p.transform.begin() + 3, p.transform.end(), turn.emplace().begin());
                }
                boss_steps_[p.actor].Put({followed.transform[0], followed.transform[1], followed.transform[2]}, turn,
                                         cadence_.At(now_ms));
            }
            if (p.rotation) {
                guest.Write(p.actor + kActorPosition, followed.transform.data(), 48);
            } else {
                guest.Write(p.actor + kActorPosition, followed.transform.data(), 12);
            }
            ++moved_;
            if (p.still && block_ != 0) {
                still_after_ = p.actor;  // row 385: its speed cleared right after this teleport
            }
            CoopPuppet::Call c;
            c.function = main_ + kSetMatrix;
            c.x[0] = p.actor;
            c.x[1] = 0;
            return c;
        }
        // deku-visuals-b (issue 147): a block another game moved runs its
        // own push node's start again, after this frame's pose writes (its
        // base anchor is at the new rest by then). The start sets the push's
        // start and target from the block's place, as when the node is
        // entered, so this player's next push starts where the block is.
        while (next_node_start_ < work_node_starts_.size()) {
            const NodeStart& n = work_node_starts_[next_node_start_++];
            const u64 node = n.node;
            u64 table = 0;
            if (block_ == 0 || !Alive(guest, n.actor) || !guest.Read(node, &table, 8) ||
                !CoopWorld::BlockNode::IsNodeVtable(table, main_)) {
                ++node_skipped_;
                continue;
            }
            // Still idle at the old rest, read again now (review): our
            // player may have grabbed the block since the walk read it.
            const auto stale = CoopWorld::NodeRestWords(
                [&guest](u64 address) -> std::optional<u64> {
                    u64 word = 0;
                    return guest.Read(address, &word, 8) ? std::optional<u64>(word) : std::nullopt;
                },
                node, n.from, n.to, n.untouched);
            if (stale.busy || stale.writes.empty()) {
                ++node_skipped_;
                continue;
            }
            // Row 244: first the game's own lookup the start makes (its ForceOnState), on the block's logic
            // ([[actor + 0x270] + 0x118], the start's own chain); its answer decides in the after-call. No logic:
            // the start finds no bool either (its grid end).
            u64 logic = 0;
            u32 key = 0;
            if (guest.Read(n.actor + CoopLogicProbe::addr::kActorLogic, &logic, 8) && logic != 0 &&
                guest.Read(logic + CoopLogicProbe::addr::kLogicInner, &logic, 8) && logic != 0 &&
                guest.Read(node + CoopWorld::BlockNode::kAnswerKey, &key, 4)) {
                node_ask_ = n;
                CoopPuppet::Call c;
                c.function = main_ + CoopWorld::BlockNode::kLogicBoolFn;
                c.x[0] = logic;
                c.x[1] = key;
                return c;
            }
            if (auto start = NodeStartCall(guest, n)) {
                return start;
            }
        }
        return std::nullopt;
    }

    // Row 385 (CoopLiftPlayer::HeldCopyStill): the call that clears a held copy's speed right after its teleport:
    // its controller ([[[[[actor+0x270]+0x50]+0x20]+0x10]+8], as our Link's) gets velocity 0 through its own slot
    // 0x78, only when that is the proven SetLinearVelocity; another class is said once per vtable (main+offset), so
    // the rc log names the class whose call is to be proven next. Nothing: no call (the next work goes on).
    std::optional<CoopPuppet::Call> StillCall(CoopPuppet::Guest& guest, u64 actor) {
        namespace tv = CoopLiftPlayer::thrown_velocity;
        if (block_ == 0 || main_ == 0 || !Alive(guest, actor)) {
            return std::nullopt;
        }
        u64 p = actor;
        for (const u64 offset : CoopLiftPlayer::carried_gravity::kChain) {
            if (p == 0 || !guest.Read(p + offset, &p, sizeof p)) p = 0;
        }
        u64 vtable = 0, function = 0;
        if (p != 0) {
            guest.Read(p, &vtable, sizeof vtable);
            if (vtable != 0) guest.Read(vtable + tv::kSlotSetLinearVelocity, &function, sizeof function);
        }
        static constexpr std::array<float, 4> kZero{};
        if (CoopLiftPlayer::HeldCopyStill(true, main_, vtable, function) &&
            guest.Write(block_ + kBlockStill, kZero.data(), sizeof kZero)) {
            if (stilled_++ == 0) {
                LOG_INFO(Core, "coop: objects: held copy {:#x}: its speed cleared after each teleport (controller "
                               "vtable main+{:#x}, row 385)", actor, vtable - main_);
            }
            NoteHeldCopyStilled(actor);  // rows 435/436: its gravity is held off too (HeldCopyGravityStep)
            CoopPuppet::Call c;
            c.function = function;
            c.x[0] = p;
            c.x[1] = block_ + kBlockStill;
            return c;
        }
        // Row 385 part 3: not a Player (cucco, pot, bomb, boulder): its rigid body's next linear velocity is 0, by
        // the call of the game's OneShotPhysicsRigidBodySetVelocityMps (CoopLiftPlayer::RigidBodyStillOk).
        namespace rb = CoopLiftPlayer::rigid_body_velocity;
        u64 body = actor, body_vtable = 0;
        for (const u64 offset : rb::kChain) {
            if (body == 0 || !guest.Read(body + offset, &body, sizeof body)) body = 0;
        }
        if (body != 0 && !guest.Read(body, &body_vtable, sizeof body_vtable)) body_vtable = 0;
        if (CoopLiftPlayer::RigidBodyStillOk(true, main_, body, body_vtable) &&
            guest.Write(block_ + kBlockStill, kZero.data(), sizeof kZero)) {
            if (body_stilled_++ == 0) {
                LOG_INFO(Core, "coop: objects: held copy {:#x}: its rigid body's speed cleared after each teleport "
                               "(body vtable main+{:#x}, main+{:#x}, row 385)",
                         actor, body_vtable - main_, rb::kSetNextLinearVelocity);
            }
            CoopPuppet::Call c;
            c.function = main_ + rb::kSetNextLinearVelocity;
            c.x[0] = body;
            c.x[1] = block_ + kBlockStill;
            c.x[2] = 0;
            return c;
        }
        if (still_said_.size() < 64 && still_said_.insert(vtable ^ body_vtable).second) {
            LOG_INFO(Core, "coop: objects: held copy {:#x}: neither a proven controller ({:#x}, vtable main+{:#x}, "
                           "slot 0x78 {:#x}) nor a rigid body ({:#x}, vtable {:#x}): its speed is not cleared (row 385)",
                     actor, p, vtable >= main_ ? vtable - main_ : 0, function, body, body_vtable);
        }
        return std::nullopt;
    }

    // scrub-owner-change-0152 (CoopFormDrive::LeftoverSpeed): an enemy copy that stood still when it became ours
    // whose controller is still told to walk: speed 0 once, by the controller's own slot 0x78 (as StillCall; only the
    // proven class). Nothing: no controller, another class, or no speed left.
    std::optional<CoopPuppet::Call> LeftoverCall(CoopPuppet::Guest& guest, u64 actor) {
        namespace fd = CoopFormDrive::addr;
        if (block_ == 0 || main_ == 0 || !Alive(guest, actor)) {
            return std::nullopt;
        }
        u64 cct = actor;
        for (const u64 offset : fd::kChain) {
            if (cct == 0 || !guest.Read(cct + offset, &cct, sizeof cct)) cct = 0;
        }
        u64 vtable = 0, function = 0, inner = 0;
        if (cct == 0 || !guest.Read(cct, &vtable, sizeof vtable) || vtable == 0 ||
            !guest.Read(vtable + fd::kSlotSetVelocity, &function, sizeof function) ||
            !CoopLiftPlayer::VelocityCallOk(main_, vtable, function) ||
            !guest.Read(cct + fd::kMover, &inner, sizeof inner) || inner == 0) {
            return std::nullopt;
        }
        float speed = 0.0f;
        const bool read = guest.Read(inner + fd::kMoverSpeed, &speed, sizeof speed);
        static constexpr std::array<float, 4> kZero{};
        if (!CoopFormDrive::LeftoverSpeed(true, read ? std::optional(speed) : std::nullopt) ||
            !guest.Write(block_ + kBlockStill, kZero.data(), sizeof kZero)) {
            return std::nullopt;
        }
        LOG_INFO(Core, "coop: objects: {:#x} became ours standing still, its controller still told to walk at {:.2f} "
                       "m/s: cleared (scrub-owner-change)", actor, speed);
        CoopPuppet::Call c;
        c.function = function;
        c.x[0] = cct;
        c.x[1] = block_ + kBlockStill;
        return c;
    }

    // enemy-sync phase 1 (reports/design-enemy-sync.md, coop_copy_gate.h), the game frame's start: the asks the gate
    // refused become today's takeover notes (once per name change, so Sync's wake and chase logic sees what it saw
    // when the Mover put the owner's animation back), then the gate is filled from this frame's wishes. Only here is
    // the table written (its one writer).
    void GateFrame(CoopPuppet::Guest& guest, u64 now_ms) {
        CoopCopyGate::Table& gate = CoopCopyGate::TheTable();
        std::vector<CoopCopyGate::RefusedAsk> asks = gate.Take();
        // What its own AI played since it became ours is newer than anything refused before: none of that is played.
        if (const std::size_t gone = CoopCopyGate::TakePassed(asks, handover_, wakes_); gone != 0) {
            LOG_INFO(Core, "coop: objects: {} own play(s) not given back: their AI played on since", gone);
        }
        for (const CoopCopyGate::RefusedAsk& r : asks) {  // design-boss-copy-smooth-0151 S2: the 10 s line
            // (its other slots' are counted by TakeSlotRefused, below)
            if (const auto b = boss_anim_.find(r.address); r.slot == 0 && b != boss_anim_.end()) {
                ++b->second.own_refused;
            }
        }
        // fix-twinrova-takeover-wait-idle-0144 R2: an ask its own AI made in the frame it became ours, refused before
        // the lift: the new owner's stream never plays it, its AI waits for it. Played once now (issue 157's wake
        // path, the game's play call), bosses on the brain path too.
        for (CoopCopyGate::RefusedAsk& r : handover_.TakeFresh(asks)) {
            if (r.slot == 0) {
                wanted_.erase(r.address);
            }
            handover_.NoteNewer(r.address, r.slot);  // (an older one the boss table still hands out is over)
            ++gate_fresh_played_;
            LOG_INFO(Core, "coop: objects: {:#x}: its own play '{}' (slot {}) was refused in the frame it became "
                           "ours: played now", r.address, r.name, r.slot);
            CoopCopyGate::QueueWake(wakes_, {r.address, std::move(r.name), r.slot});
        }
        for (CoopCopyGate::RefusedAsk& r : asks) {
            CoopBossNative::TheTable().NoteRefusedPlay(r.address, r.name, r.slot);  // (a boss resumed gets it back)
            if (r.slot != 0) {
                continue;  // (only slot 0 is its own AI taking over)
            }
            flinches_.Refused(r.address, r.name, now_ms);  // design-sync-all-0152 S4
            if (wanted_.size() < 256 || wanted_.contains(r.address)) {
                wanted_[r.address] = {r.name, now_ms};  // issue 157: played once again if it becomes ours
            }
            if (!CoopCopyGate::NewAsk(refused_name_, r.address, r.name,
                                      [](std::string_view n) { return AnimationBase(n); })) {
                continue;
            }
            if (took_over_.size() < 256) {
                took_over_.emplace_back(r.address, r.name);
            }
        }
        std::vector<CoopCopyGate::GateEntry> entries;
        gated_now_.clear();
        const bool fresh = now_ms <= want_ms_ || now_ms - want_ms_ <= kGateStaleMs;
        if (main_ != 0 && block_ != 0 && fresh) {  // (no block: no owner play either)
            for (const PlayWish& p : work_plays_) {
                if (!p.gate || p.slot != 0 || gated_now_.contains(p.address) ||
                    !handover_.MayGate(p.address, want_seq_) ||
                    !Alive(guest, p.address)) {
                    continue;
                }
                const u64 controller = Controller(guest, p.address);
                if (controller == 0) {
                    continue;
                }
                // enemy-sync phase 6: a boss's own stun passes until its bound (keep_own_stun), then nothing does.
                const CoopCopyGate::Pass pass = !p.boss            ? CoopCopyGate::Pass::plain_stun
                                                : !p.keep_own_stun ? CoopCopyGate::Pass::none
                                                : p.fall_is_move   ? CoopCopyGate::Pass::boss_stun_no_fall
                                                                   : CoopCopyGate::Pass::boss_stun;
                entries.push_back({controller, p.address, pass, p.boss});  // S2: a boss's every slot
                gated_now_.insert(p.address);
                if (!p.boss) {
                    // design-sync-all-0152 S4: the flinch its AI asked for in the frame of our hit, or leave for one.
                    CoopOwnHit::Flinches::Ask ask =
                        flinches_.Frame(p, CoopHitWindow::ThePlaying().Has(p.address), now_ms);
                    entries.back().own_hit = ask.pass;
                    if (!ask.give.empty()) {
                        wanted_.erase(p.address);
                        CoopCopyGate::QueueWake(wakes_, {p.address, std::move(ask.give), 0, {}, true});
                    }
                }
                if (p.boss) {
                    if (BossAnim* const b = BossAnimOf(p); b != nullptr) {
                        b->own_refused += gate.TakeSlotRefused(controller);
                    }
                }
            }
            // design-150-darklink-mirror-0141 phase 2: an unfit Link's own Dark Link plays none of its own swings.
            for (const u64 a : work_idle_gate_) {
                if (gated_now_.contains(a) || !Alive(guest, a)) {
                    continue;
                }
                if (const u64 controller = Controller(guest, a); controller != 0) {
                    entries.push_back({controller, a, CoopCopyGate::Pass::none});
                    gated_now_.insert(a);
                }
            }
        }
        handover_.Frame(now_ms);
        flinches_.EndFrame(now_ms);
        gate.Update(entries);
        std::erase_if(refused_name_, [this](const auto& e) { return !gated_now_.contains(e.first); });
        const u64 refused = gate.RefusedTotal();
        if (now_ms - gate_log_ms_ >= kGateLogMs &&
            (refused != gate_refused_said_ || gate_put_back_ != gate_put_back_said_ ||
             gate_fresh_played_ != gate_fresh_played_said_)) {
            gate_log_ms_ = now_ms;
            LOG_INFO(Core, "coop: objects: copies: {} own plays refused at the game's play, {} put back after "
                           "({} gated now; {} refused in the frame they became ours, played)",
                     refused - gate_refused_said_, gate_put_back_ - gate_put_back_said_, gated_now_.size(),
                     gate_fresh_played_ - gate_fresh_played_said_);
            gate_refused_said_ = refused;
            gate_put_back_said_ = gate_put_back_;
            gate_fresh_played_said_ = gate_fresh_played_;
        }
    }

    // Present thread: the copies whose own AI put another animation in slot 0
    // over the owner's since the last ask (issue 157).
    std::vector<std::pair<u64, std::string>> TakeTakeovers() {
        std::lock_guard lock(mutex_);
        return std::exchange(took_over_, {});
    }

    // Present thread (design-sync-all-0152 S4): the copy shows its own flinch to our hit, and its own hit flash with it.
    bool ShowsOwnFlinch(u64 actor) {
        std::lock_guard lock(mutex_);
        return flinches_.Shows(actor);
    }

    // Present thread: the copies whose own death in slot 0 a play did not cover (row 175, CoversOwnReaction).
    std::vector<std::pair<u64, std::string>> TakeOwnDeaths() {
        std::lock_guard lock(mutex_);
        return std::exchange(own_deaths_, {});
    }

    // Since the last ask: copy-frames held, and in how many of them the
    // copy's brain skip bit read as asked (the cave's work of the frame
    // before, seen after the game's frame).
    std::pair<std::size_t, std::size_t> TakeHolds() {
        std::lock_guard lock(mutex_);
        return {std::exchange(hold_set_, 0), std::exchange(hold_kept_, 0)};
    }

private:
    // Start of a game frame: the held copies' BSA components go into the
    // table the hold cave reads (an empty list empties it, so an enemy that
    // became ours runs its own AI again from this frame).
    void WriteHolds(CoopPuppet::Guest& guest) {
        if (main_ == 0) {
            return;
        }
        std::vector<u64> components;
        const u16 want = static_cast<u16>(masks_.or_mask & CoopHold::kBrainSkip);
        for (const u64 actor : holds_) {
            u64 table = 0;
            u64 bsa = 0;
            u16 flags = 0;
            if (!Alive(guest, actor) || !guest.Read(actor + kActorComponents, &table, 8) ||
                table == 0 || !guest.Read(table + kComponentBsa, &bsa, 8) || bsa == 0 ||
                !guest.Read(bsa + kBsaFlags, &flags, 2)) {
                continue;
            }
            if (held_before_.contains(bsa)) {
                ++hold_set_;
                if ((flags & CoopHold::kBrainSkip) == want) {
                    ++hold_kept_;
                }
            }
            components.push_back(bsa);
        }
        if (components.size() > CoopHold::kMaxHeld) {
            components.resize(CoopHold::kMaxHeld);
        }
#ifdef COOP_HOOKSHOT
        // Hookshot: the hold hook asks the module (CoopHold::TheHostTable),
        // no table in the game's memory.
        CoopHold::TheHostTable().Publish(components, masks_);
#else
        const auto bytes = CoopHold::Table(components, masks_);
        guest.Write(main_ + CoopHold::kTableOffset, bytes.data(), bytes.size());
        if (CoopRide::HorseSeatOn()) {
            // design-epona-native-seat-0144 P2: the horse guard's table (coop_horse_guard.h): another player's horse
            // copy is never linked, copied or registered as ours by the game's horse functions.
            const auto guard = CoopHorseGuard::Table(CoopRide::CopyHorseActors());
            guest.Write(main_ + CoopHorseGuard::kTableOffset, guard.data(), guard.size());
        }
#endif
        held_before_ = std::unordered_set<u64>(components.begin(), components.end());
    }

    static u64 SteadyMs() {
        return static_cast<u64>(std::chrono::duration_cast<std::chrono::milliseconds>(
                                    std::chrono::steady_clock::now().time_since_epoch())
                                    .count());
    }

    CoopPuppet::Call SetFrame(u64 controller, float frame, std::int32_t index = 0) {
        CoopPuppet::Call c;
        c.function = main_ + kSetAsFrame;
        c.x[0] = controller;
        c.x[1] = static_cast<u64>(index);
        c.s0 = frame;
        return c;
    }

    // The actor's AS controller, or 0.
    u64 Controller(CoopPuppet::Guest& guest, u64 actor) {
        u64 table = 0;
        u64 as = 0;
        u64 inner = 0;
        u64 controller = 0;
        s32 count = 0;
        if (!guest.Read(actor + kActorComponents, &table, 8) || table == 0 ||
            !guest.Read(table + kComponentsAs, &as, 8) || as == 0 ||
            !guest.Read(as + kAsInner, &inner, 8) || inner == 0 ||
            !guest.Read(inner + kAsController, &controller, 8) || controller == 0 ||
            !guest.Read(controller + kAsSlotCount, &count, 4) || count < 1) {
            return 0;
        }
        return controller;
    }

    // Whether the controller has that many slots (issue 150: a boss's).
    bool HasSlot(CoopPuppet::Guest& guest, u64 controller, std::int32_t index) {
        s32 count = 0;
        return index >= 0 && guest.Read(controller + kAsSlotCount, &count, 4) && index < count &&
               count <= 64;
    }

    u64 Slot0(CoopPuppet::Guest& guest, u64 controller, std::int32_t index = 0) {
        u64 array = 0;
        u64 slot = 0;
        if (!guest.Read(controller + kAsSlotArray, &array, 8) || array == 0 ||
            !guest.Read(array + kAsSlotEntry * static_cast<u64>(index), &slot, 8)) {
            return 0;
        }
        return slot;
    }

    // A slot's command name, slot 0 unless told ("" when unreadable).
    std::string SlotName(CoopPuppet::Guest& guest, u64 controller, std::int32_t index = 0) {
        const u64 slot = Slot0(guest, controller, index);
        u64 at = 0;
        std::array<char, 64> text{};
        if (slot == 0 || !guest.Read(slot + kAsSlotName, &at, 8) || at == 0 ||
            !guest.Read(at, text.data(), text.size())) {
            return {};
        }
        return std::string(text.data(), strnlen(text.data(), text.size()));
    }

    // The pointer slot 0 keeps to its command name, or 0.
    u64 SlotNameAt(CoopPuppet::Guest& guest, u64 controller) {
        const u64 slot = Slot0(guest, controller);
        u64 at = 0;
        return slot != 0 && guest.Read(slot + kAsSlotName, &at, 8) ? at : 0;
    }

    // A slot's playing frame (coop_npc_anim.h; slot 0 unless `index`: a boss's other slots, design-boss-copy-smooth-0151).
    bool PlayFrame(CoopPuppet::Guest& guest, u64 controller, float& frame, std::int32_t index = 0) {
        const u64 slot = Slot0(guest, controller, index);
        return slot != 0 && guest.Read(slot + CoopNpcAnim::kSlotPlayFrame, &frame, 4) &&
               std::isfinite(frame);
    }

    // Start of a game frame: the townspeople that are no longer wished to
    // play an owner's animation under their own AI's name (ours now, the
    // owner silent, our Link in an event beside them) get the name of what
    // really plays back, so their own AI's next request plays its own.
    void Unalias(CoopPuppet::Guest& guest) {
        if (aliases_.Size() == 0) {
            return;
        }
        std::unordered_set<u64> wished;
        for (const PlayWish& p : work_plays_) {
            if (p.alias) {
                wished.insert(p.address);
            }
        }
        for (const auto& [actor, entry] : aliases_.DropAllBut(wished)) {
            const u64 controller = Alive(guest, actor) ? Controller(guest, actor) : 0;
            if (controller == 0 || SlotNameAt(guest, controller) != entry.name_at ||
                SlotName(guest, controller) != entry.name) {
                continue;  // gone, or its AI chose another animation since
            }
            const u64 slot = Slot0(guest, controller);
            if (const u64 text = Cell(guest, entry.played); slot != 0 && text != 0) {
                guest.Write(slot + kAsSlotName, &text, 8);
                ++unaliased_;
            }
        }
    }

    bool SlotFrame(CoopPuppet::Guest& guest, u64 controller, float& frame, std::int32_t index = 0) {
        const u64 slot = Slot0(guest, controller, index);
        return slot != 0 && guest.Read(slot + kAsSlotFrame, &frame, 4) && std::isfinite(frame);
    }

    // The fixed cell holding `name` in the block (written once), or 0 when
    // the block is full or the name too long.
    u64 Cell(CoopPuppet::Guest& guest, const std::string& name) {
        if (const auto it = cells_.find(name); it != cells_.end()) {
            return it->second;
        }
        if (name.size() >= kNameCell || cells_.size() >= kNameCells) {
            return 0;
        }
        const u64 at = block_ + kBlockNames + kNameCell * cells_.size();
        std::array<char, kNameCell> text{};
        std::memcpy(text.data(), name.data(), name.size());
        if (!guest.Write(at, text.data(), text.size())) {
            return 0;
        }
        cells_.emplace(name, at);
        return at;
    }

    // On the game thread, so the list cannot change under us: still on the
    // actor list (its node points back at it), awake, and an actor.
    // `asleep`: state 6 counts too (a copy moved to us from its far home).
    // `aim` (row 173), each frame under mutex_: the nocked arrow is watched until it moves more than
    // CoopTestInput::kAimLetGoM in a frame (let go: ~113 m/s). If its flight then points within kAimNudgeDeg (and
    // kAimNudgeM sideways) of the
    // target (the tester aimed the view at it), it is moved sideways once onto the line through the target along its
    // own flight (its way and speed stay the game's); farther off it is left alone. The set-matrix call is returned.
    std::optional<CoopPuppet::Call> AimStep(CoopPuppet::Guest& guest) {
        Aim& a = *aim_;
        const auto target = a.target;
        if (SteadyNowMs() > a.until_ms) {
            LOG_INFO(Core, "coop: test aim {:.2f} {:.2f} {:.2f}: not put ({})", target[0], target[1], target[2],
                     a.arrow ? "the arrow was never let go" : "no arrow of ours nocked");
            aim_.reset();
            aim_open_.store(false, std::memory_order_relaxed);
            return std::nullopt;
        }
        if (a.arrow == 0) {
            return std::nullopt;
        }
        std::array<float, 3> at{};
        if (!Alive(guest, a.arrow) || !guest.Read(a.arrow + kActorPosition, at.data(), sizeof(at))) {
            LOG_INFO(Core, "coop: test aim {:.2f} {:.2f} {:.2f}: not put (arrow {:#x} gone first)", target[0],
                     target[1], target[2], a.arrow);
            aim_.reset();
            return std::nullopt;
        }
        const float dx = at[0] - a.last[0];
        const float dy = at[1] - a.last[1];
        const float dz = at[2] - a.last[2];
        const float moved = std::sqrt(dx * dx + dy * dy + dz * dz);
        if (!(moved > CoopTestInput::kAimLetGoM)) {
            a.last = at;
            return std::nullopt;
        }
        const u64 arrow = a.arrow;
        aim_.reset();
        const auto nudge = CoopTestInput::AimNudge(at, {dx, dy, dz}, target, CoopTestInput::kAimNudgeDeg);
        if (!nudge || !nudge->put) {
            LOG_INFO(Core,
                     "coop: test aim {:.2f} {:.2f} {:.2f}: not put (arrow {:#x} at {:.2f} {:.2f} {:.2f} flew {:.1f} "
                     "degrees, {:.2f} m off it, more than {:.0f} degrees or {:.1f} m: aim the view nearer)",
                     target[0], target[1], target[2], arrow, at[0], at[1], at[2], nudge ? nudge->off_deg : -1.0f,
                     nudge ? nudge->side_m : -1.0f, CoopTestInput::kAimNudgeDeg, CoopTestInput::kAimNudgeM);
            return std::nullopt;
        }
        const auto& put = *nudge->put;
        if (!guest.Write(arrow + kActorPosition, put.data(), sizeof(put))) {
            LOG_INFO(Core, "coop: test aim {:.2f} {:.2f} {:.2f}: not put (arrow {:#x}: the write failed)", target[0],
                     target[1], target[2], arrow);
            return std::nullopt;
        }
        LOG_INFO(Core,
                 "coop: test aim {:.2f} {:.2f} {:.2f}: arrow {:#x} let go ({:.2f} m in a frame, at {:.2f} {:.2f} "
                 "{:.2f}, {:.1f} degrees off), nudged to {:.2f} {:.2f} {:.2f}",
                 target[0], target[1], target[2], arrow, moved, at[0], at[1], at[2], nudge->off_deg, put[0], put[1],
                 put[2]);
        CoopPuppet::Call c;
        c.function = main_ + kSetMatrix;
        c.x[0] = arrow;
        c.x[1] = 0;
        return c;
    }

    bool Alive(CoopPuppet::Guest& guest, u64 a, bool asleep = false) {
        u32 state = 0;
        u64 owner = 0;
        u64 vtable = 0;
        return a != 0 && guest.Read(a + kActorState, &state, 4) &&
               (state == kStateAlive || (asleep && state == kStateAsleep)) &&
               guest.Read(a + kActorNode + kNodeOwner, &owner, 8) && owner == a &&
               guest.Read(a, &vtable, 8) && vtable == main_ + kActorVtable;
    }

    using Aim = CoopTestInput::AimWait;
    std::optional<Aim> aim_;                    // test only (`aim`)
    std::atomic<bool> aim_open_{false};         // aim_ waits for an arrow (read by the walks without mutex_)
    std::mutex mutex_;
    CoopHitReplay::KeptHits kept_;      // guest-stun-3: its own lock
    CoopHitReplay::Replayer replayer_;  // the hit replay: its own locks (Step runs it under mutex_)
    u64 main_ = 0;
    std::vector<Pose> poses_;
    std::vector<CoopColors::StunLooks::Want> stun_wants_;  // row 344: the latest (WantStuns)
    CoopColors::StunLooks stun_looks_;                     // row 344: the looks we wrote (calc thread)
    std::vector<CoopStatus::StatusLooks::Want> status_wants_;  // design-enemy-status-looks P1: the latest
    bool status_guess_said_ = false;  // design-enemy-status-looks: kGuessLines logged (calc thread)
    CoopStatus::HorseCheck horse_check_;                   // design-enemy-status-looks P4 (U6, calc thread)
    bool horse_guess_said_ = false;
    CoopStatus::StatusLooks status_looks_;                 // design-enemy-status-looks P1: what we started (calc thread)
    std::vector<std::pair<u64, CoopStatus::Kind>> status_worn_;  // design-enemy-status-looks P1: its Worn (mutex_)
    bool stun_end_ = false;                                // row 344: EndStuns asked
    std::vector<CoopColors::HurtLooks::Want> hurt_wants_;  // row 349: the latest (WantStuns)
    CoopColors::HurtLooks hurt_looks_;                     // row 349: the hurt looks we wrote (calc thread)
    struct FloorTurn {
        u64 actor = 0;
        std::array<float, 3> at{};
        CoopPivot::Turn turn;
        int dir = 0;  // row 362: the direction it turns to (0..7)
    };
    std::optional<FloorTurn> floor_;  // the turning floor's turn being driven (coop_pivot.h)
    // Row 362: a finished turn whose direction the floor's own AI is told (FloorDirCall).
    struct FloorDir {
        u64 actor = 0;
        int dir = 0;
        std::size_t key = 0;               // the next of CoopPivot::kDirKeys
        std::string was;                   // each key's value before ours, for the log line
        std::string missing;               // keys no board of the floor's AI names
        std::vector<CoopPivot::AiKey> set;  // the keys whose setter was called
        std::string who;                    // for the log line: "floor", "mirror ...", "statue"
    };
    std::optional<FloorDir> floor_dir_;
    std::vector<FloorDir> capstan_dirs_;  // TellCapstan: taken by floor_dir_ one after the other
    bool floor_due_ = false;          // this game frame's write not made yet
    std::unordered_map<u64, CoopFollow::Follower> follow_;  // jitter-b: by actor
    CoopFollow::Puts puts_;                                  // issue 239: each copy's last written place
    std::unordered_map<u64, coop::protocol::Vec3> steps_;    // issue 239: its last step
    float uneven_sum_ = 0.0f;
    float uneven_max_ = 0.0f;
    std::size_t uneven_count_ = 0;
    CoopFollow::Cadence cadence_;  // jitter-2: the game frames' time made even
    CoopNpcAnim::Resync resync_;  // jitter-b: townspeople's frame sets
    std::vector<u64> removes_;
    std::vector<u64> sleeps_;  // those of removes_ to put back to sleep
    std::vector<PlayWish> plays_;
    std::size_t replayed_ = 0;
    std::vector<PlayWish> work_plays_;
    std::size_t next_play_ = 0;
    std::size_t played_ = 0;
    std::size_t framed_ = 0;  // frames set on a copy already showing the name
    u64 want_ms_ = 0;
    std::optional<std::tuple<u64, std::int32_t, float>> frame_after_;  // actor, slot, frame: set after the play
    CoopXlinkFeed::AfterPlay feed_after_;  // the play just made, not yet told to the copy's effect and sound users
    std::optional<u64> still_after_;      // row 385: a held copy just teleported: its speed is cleared next
    std::unordered_set<u64> still_said_;  // row 385: controller classes (vtables) said once as not proven
    u64 stilled_ = 0;                     // row 385: speed clears made (the stats line)
    u64 body_stilled_ = 0;                // row 385 part 3: rigid-body speed clears made
    // Walking townspeople (coop_npc_anim.h): actor, the AI's name pointer
    // and name, and what we played: aliased after the play.
    std::optional<std::tuple<u64, u64, std::string, std::string>> alias_after_;
    CoopNpcAnim::Aliases aliases_;
    std::size_t aliased_ = 0;
    std::size_t unaliased_ = 0;
    std::size_t npc_framed_ = 0;
    std::unordered_map<u64, BossAnim> boss_anim_;  // design-boss-copy-smooth-0151 P1, by copy (TakeBossAnim)
    std::unordered_map<u64, CoopBossSmooth::Steps> boss_steps_;  // design-boss-copies-0152 P0, by copy (TakeBossAnim)
    std::unordered_map<u64, u64> play_starts_;  // ... by copy and slot: the owner's play last counted (PlayWish::started)
    // design-boss-copy-smooth-0151 S1: by copy and slot (the resync key), the owner and play count last played.
    std::unordered_map<u64, std::pair<std::uint8_t, std::int32_t>> play_counts_;
    BossAnim* BossAnimOf(const PlayWish& p) {
        if (!p.boss) {
            return nullptr;
        }
        if (const auto it = boss_anim_.find(p.address); it != boss_anim_.end()) {
            return &it->second;
        }
        return boss_anim_.size() < 64 ? &boss_anim_[p.address] : nullptr;
    }
    std::unordered_map<u64, std::uint64_t> checked_sample_;  // actor: sample time checked
    std::unordered_map<u64, std::pair<std::string, u64>> played_at_;  // actor: name, ms
    // Issue #242: checked_sample_ and played_at_ were never trimmed (every copy address a session played stayed);
    // past kNoteCap only the copies in this play list stay. Then the probe's counts (coop_mem_probe.h).
    void TrimPlayNotes() {
        if (checked_sample_.size() > CoopMemProbe::kNoteCap || played_at_.size() > CoopMemProbe::kNoteCap) {
            std::unordered_set<u64> live;
            for (const PlayWish& w : plays_) {
                live.insert(w.slot == 0 ? w.address : w.address ^ (static_cast<u64>(w.slot) << 56));
            }
            const auto is_live = [&live](u64 key) { return live.contains(key); };
            CoopMemProbe::TrimToLive(checked_sample_, CoopMemProbe::kNoteCap, is_live);
            CoopMemProbe::TrimToLive(played_at_, CoopMemProbe::kNoteCap, is_live);
        }
        if (shown_.size() > CoopMemProbe::kNoteCap) {
            std::unordered_set<u64> live;
            for (const PlayWish& w : plays_) {
                live.insert(w.address);
            }
            std::erase_if(shown_, [&live](const auto& e) { return !live.contains(e.first); });
        }
        if (play_counts_.size() > CoopMemProbe::kNoteCap) {  // design-boss-copy-smooth-0151 S1
            std::unordered_set<u64> live;
            for (const PlayWish& w : plays_) {
                live.insert(w.slot == 0 ? w.address : w.address ^ (static_cast<u64>(w.slot) << 56));
            }
            std::erase_if(play_counts_, [&live](const auto& e) { return !live.contains(e.first); });
            std::erase_if(play_starts_, [&live](const auto& e) { return !live.contains(e.first); });
        }
        CoopMemProbe::Note(CoopMemProbe::Source::plays,
                           {0, checked_sample_.size() + played_at_.size(),
                            CoopMemProbe::TableBytes(checked_sample_) + CoopMemProbe::TableBytes(played_at_)});
    }
    std::vector<std::pair<u64, std::string>> took_over_;  // copies whose own AI changed slot 0, and to what
    // enemy-sync phase 1 (GateFrame, coop_copy_gate.h).
    static constexpr u64 kGateStaleMs = 2500;  // no wish list this long (Sync::kPoseStaleUs): nothing gated
    static constexpr u64 kGateLogMs = 5000;
    std::unordered_set<u64> gated_now_;                   // the copies gated this frame
    std::vector<u64> idle_gate_;       // design-150-darklink-mirror-0141 phase 2 (WantIdleGate)
    std::vector<u64> work_idle_gate_;  // ... this frame's copy (GateFrame)
    std::unordered_map<u64, std::string> refused_name_;   // the last own ask refused per copy (one note per change)
    u64 gate_put_back_ = 0;
    u64 gate_refused_said_ = 0;
    u64 gate_put_back_said_ = 0;
    u64 gate_fresh_played_ = 0;  // fix-twinrova-takeover-wait-idle-0144 R2
    u64 gate_fresh_played_said_ = 0;
    CoopOwnHit::Flinches flinches_;    // design-sync-all-0152 S4: GateFrame, the plays' walk
    CoopCopyGate::Handover handover_;  // (R1/R2) copies made ours: Release, GateFrame
    u64 want_seq_ = 0;                 // wish lists handed in (Want)
    u64 work_seq_ = 0;                 // ... the one this walk plays
    u64 gate_log_ms_ = 0;
    std::vector<std::pair<u64, std::string>> own_deaths_;  // row 175: copies whose own death was not covered
    std::unordered_set<u64> kept_own_;  // row 175: copies showing their own death/stun now (logged once)
    std::unordered_map<std::string, u64> cells_;
    u64 block_ = 0;
    bool allocating_ = false;
    bool alloc_tried_ = false;
    struct NodeStart {  // deku-visuals-b: a push node to start again
        u64 node = 0;
        u64 actor = 0;  // its block
        coop::protocol::Vec3 from{};  // the old rest both its places must still hold
        coop::protocol::Vec3 to{};
        bool untouched = false;  // row 166: our player never moved it in this follow (CoopWorld::NodeRestWords)
    };
    std::vector<NodeStart> node_starts_;
    std::vector<NodeStart> work_node_starts_;
    std::optional<NodeStart> node_after_;  // row 244: the start just called, its target checked after it
    std::optional<NodeStart> node_ask_;    // row 244: its ForceOnState just asked (the start's own lookup)
    // deku-visuals-b: the node's own start on `n` (its enter args zeroed in our block), its target read back
    // after it (node_after_). Nothing when the args cannot be written.
    std::optional<CoopPuppet::Call> NodeStartCall(CoopPuppet::Guest& guest, const NodeStart& n) {
        const std::array<std::uint8_t, 0x10> args{};
        if (!guest.Write(block_ + kBlockNodeArgs, args.data(), args.size())) {
            return std::nullopt;
        }
        ++node_started_;
        node_after_ = n;
        CoopPuppet::Call c;
        c.function = main_ + CoopWorld::BlockNode::kStartFn;
        c.x[0] = n.node;
        c.x[1] = block_ + kBlockNodeArgs;
        return c;
    }
    // Row 244: the node's start and target put at the block's rest `n.to` (CoopWorld::NodeTargetAtRest), so it is
    // idle there and its next push goes on from it. Says what was put ("" when both already held it).
    std::string PutNodeAtRest(CoopPuppet::Guest& guest, const NodeStart& n) {
        const auto at = CoopWorld::NodeTargetAtRest(
            [&guest](u64 address) -> std::optional<u64> {
                u64 word = 0;
                return guest.Read(address, &word, 8) ? std::optional<u64>(word) : std::nullopt;
            },
            n.node, n.to);
        if (at.writes.empty()) {
            return {};
        }
        bool wrote = true;
        for (const auto& w : at.writes) {
            wrote = guest.Write(w.address, &w.value, 4) && wrote;
        }
        return std::string(wrote ? "its places" : "NOT all its places") + " put at the rest place (" +
               (at.where.size() == 2 ? at.where[0] + ", " + at.where[1] : at.where[0]) + ")";
    }
    std::size_t next_node_start_ = 0;
    std::size_t node_started_ = 0;
    std::size_t node_skipped_ = 0;
    std::vector<Pose> work_;
    // Issue 157: the animation each copy's own AI last chose that we put
    // back (name, steady ms), and the ones to give back once it is ours.
    static constexpr u64 kWakeReplayMs = 8000;
    // fix-plant-stays-hidden-0152: rest animations not given back (Release), for the log line alone.
    std::vector<std::pair<u64, std::string>> rest_wakes_;
    std::vector<std::pair<u64, std::string>> work_rest_wakes_;
    std::unordered_map<u64, std::pair<std::string, u64>> wanted_;
    std::unordered_map<u64, std::string> shown_;  // the owner's animation each copy's slot 0 last showed
    std::vector<CoopCopyGate::Wake> wakes_;
    std::vector<CoopCopyGate::Wake> work_wakes_;
    std::size_t next_wake_ = 0;
    std::size_t woken_ = 0;
    std::vector<u64> work_removes_;
    std::vector<u64> work_sleeps_;
    std::size_t slept_ = 0;  // put back to sleep so far (HolderSleeps)
    std::unordered_set<u64> asked_;  // deletes asked once
    std::size_t next_ = 0;
    std::size_t turn_ = 0;  // where this frame's poses start
    std::size_t next_remove_ = 0;
    std::size_t moved_ = 0;
    std::size_t deleted_ = 0;
    std::vector<u64> holds_;
    CoopHold::Masks masks_;
    bool holding_ = false;
    std::vector<u64> releases_;
    std::vector<u64> leftovers_;  // became ours standing still: LeftoverCall at the next game frame
    std::size_t released_ = 0;       // bit 23 was set: cleared
    std::size_t release_clear_ = 0;  // bit 23 was already clear
    std::size_t release_dropped_ = 0;  // over 64 in one frame: not looked at
    std::unordered_set<u64> held_before_;  // BSA components in last frame's table
    std::size_t hold_set_ = 0;
    std::size_t hold_kept_ = 0;
};

Mover& TheMover() {
    static Mover mover;
    return mover;
}

// A randomizer's Gold Skulltula items (coop_gs_item.h): what GsWalk wanted, made on the game's thread, each once and only
// while the address still holds that actor: its death through the game's own function (no death of it asked yet), the
// pickup's "event played" bit, and the delete of one stuck dying as picked up.
class GsCaller {
public:
    struct Ask {
        u64 actor = 0;
        ActorStamp stamp;
        CoopGsItem::Want want;
    };
    void Want(u64 main, std::vector<Ask> asks) {
        std::lock_guard lock(mutex_);
        main_ = main;
        asks_ = std::move(asks);
    }
    std::optional<CoopPuppet::Call> Next(CoopPuppet::Guest& guest) {
        std::lock_guard lock(mutex_);
        while (!asks_.empty()) {
            const Ask ask = asks_.back();
            asks_.pop_back();
            const auto read = [&guest](u64 at) {
                u64 v = 0;
                return at != 0 && guest.Read(at, &v, sizeof v) ? v : u64{0};
            };
            u32 state = 0;
            if (main_ == 0 || read(ask.actor) != main_ + kActorVtable ||
                read(ask.actor + kActorNode + kNodeOwner) != ask.actor ||
                !guest.Read(ask.actor + kActorState, &state, sizeof state) || state != kStateAlive) {
                continue;
            }
            const u64 name_at = read(ask.actor + kActorName);
            if (ActorStamp{name_at, read(name_at), read(ask.actor + kActorPlacement)} != ask.stamp) {
                continue;
            }
            const u64 table = read(ask.actor + kActorComponents);
            const u64 life = table != 0 ? read(table + CoopGsItem::kLifeSlot) : 0;
            u32 word = 0;
            if (life == 0 || !guest.Read(life + CoopGsItem::kLifeWord, &word, sizeof word)) {
                continue;
            }
            CoopPuppet::Call c;
            if (ask.want.remove) {
                if (!CoopGsItem::DyingPickedUp(word)) {
                    continue;
                }
                c.function = main_ + kRequestDelete;
                c.x[0] = ask.actor;
                c.x[1] = 0;
                return c;
            }
            if (CoopGsItem::DeathAsked(word)) {
                continue;
            }
            if (ask.want.flag) {
                const u64 pickup = read(table + CoopGsItem::kPickupSlot);
                u32 flags = 0;
                if (pickup != 0 && read(pickup + CoopGsItem::kPickupOwner) == ask.actor &&
                    guest.Read(pickup + CoopGsItem::kPickupFlags, &flags, sizeof flags)) {
                    flags |= CoopGsItem::kEventPlayed;
                    guest.Write(pickup + CoopGsItem::kPickupFlags, &flags, sizeof flags);
                }
            }
            if (!ask.want.ask) {
                continue;
            }
            c.function = main_ + CoopPuppet::addr::kRequestDeath;
            c.x[0] = life;
            c.x[1] = CoopGsItem::kDeathLifeDepleted;
            c.x[2] = 0;
            c.x[3] = 0;
            return c;
        }
        return std::nullopt;
    }

private:
    std::mutex mutex_;
    u64 main_ = 0;
    std::vector<Ask> asks_;
};
GsCaller& TheGsCaller() {
    static GsCaller caller;
    return caller;
}

// Whether an event runs in our game, from the hook's reading each frame
// (SetLocalEvent; issue 144).
std::atomic<bool>& TheLocalEvent() {
    static std::atomic<bool> in_event{false};
    return in_event;
}

// G1: whether our own Link is in that event (not another player's replayed here,
// not the free Ocarina; coop/host/event_owner.hpp).
std::atomic<bool>& TheOwnEvent() {
    static std::atomic<bool> ours{false};
    return ours;
}

// The MaxLife flag as the session left it (SetMaxLife); -1: not known.
std::atomic<unsigned>& TheChestsOpenedTwice() {
    static std::atomic<unsigned> count{0};
    return count;
}

std::atomic<s32>& TheMaxLife() {
    static std::atomic<s32> quarters{-1};
    return quarters;
}

// SetMaxLifeLowerTo; -1: no hold.
std::atomic<bool>& TheRefillAsked() {   // (AskRefill)
    static std::atomic<bool> asked{false};
    return asked;
}

std::atomic<s32>& TheMaxLifeLowerTo() {
    static std::atomic<s32> quarters{-1};
    return quarters;
}

// Row 238: the walk saw our Link's own max at or under the hold's value (TakeMaxLifeLowerDone).
std::atomic<s32>& TheMaxLifeLowerDone() {   // Link's own max the walk saw at or under the lower-to value; -1: none
    static std::atomic<s32> done{-1};
    return done;
}

// Our Link's Life component as the walk last read it (OurLife): quarter
// hearts, and when (CoopEvery::NowUs; 0: never).
struct LifeSeen {
    std::atomic<s32> life{-1};
    std::atomic<s32> max{-1};
    CoopFresh::Stamp at_us;
};
LifeSeen& TheLife() {
    static LifeSeen seen;
    return seen;
}
// PvP (coop_pvp_game.cpp): our Link's life as the last walk read it, and
// when (steady ms; 0: never), for OurLinkLife; and the hurts the victim's
// rules decided (HurtOurLink), for the walk to give.
std::atomic<s32>& TheLinkLife() {
    static std::atomic<s32> quarters{-1};
    return quarters;
}
CoopFresh::Stamp& TheLinkLifeAt() {
    static CoopFresh::Stamp ms;
    return ms;
}
// Rows 93/103 (OurLinkActor): our Link's actor as the last walk saw it, and when (steady ms; 0: never).
std::atomic<u64>& SoloLinkBsaAtomic() {
    static std::atomic<u64> v{0};
    return v;
}
std::atomic<int>& SoloLinkRidingAtomic() {
    static std::atomic<int> v{-1};
    return v;
}

// RogueBusy: the solo walk has a run's end (or its list) still to clear.
std::atomic<bool>& TheRogueBusy() {
    static std::atomic<bool> busy{false};
    return busy;
}
// design-rogue-field-arena F0 (F7): "/trial here" asked one pull-back place move (AskRoguePullBack). Any thread.
std::atomic<bool>& TheRoguePullAsk() {
    static std::atomic<bool> asked{false};
    return asked;
}
std::atomic<u64>& TheLinkActor() {
    static std::atomic<u64> actor{0};
    return actor;
}
CoopFresh::Stamp& TheLinkActorAt() {
    static CoopFresh::Stamp ms;
    return ms;
}
// When a walk last gave our Link's queued hits (GivePvp; OurLinkTakesHits).
CoopFresh::Stamp& TheHitGiverAt() {
    static CoopFresh::Stamp ms;
    return ms;
}

// feat/twinrova-phase2-shots: her shots in this game go at our own Link (CoopBossAim::ShotsForEach has the rule). `places`:
// the other players' sent places in our scene. Alone, or offline: never.
bool ShotsForEach(const std::optional<coop::protocol::Vec3>& boss_at,
                  const std::map<u8, coop::protocol::Vec3>& places) {
    const bool sides = CoopHvMode::InForce().on;
    const std::string_view ours =
        CoopDbno::OurState() != CoopDbno::State::up       ? "down"
        : TheLinkActorAt().Old(SteadyNowMs(), 1500)       ? "not read"
        : sides && CoopHvSideGame::MySide() == coop::protocol::HvSide::villain ? "a villain"
                                                                               : "";
    const std::uint32_t unfightable = CoopPuppet::UnfightablePlayers();  // downed or away
    const std::uint8_t self = CoopBossAim::TheBoard().Self();
    std::vector<CoopBossAim::ShotPlayer> others;
    for (std::uint8_t p = 1; p <= coop::protocol::kMaxPlayers; ++p) {
        const auto place = places.find(p);
        const bool out = (unfightable >> p & 1u) != 0;
        if (p == self || (place == places.end() && !out)) {
            continue;
        }
        CoopBossAim::ShotPlayer o;
        o.number = p;
        o.downed = CoopDbno::StateOfPlayer(p) != CoopDbno::State::up;
        o.away = out;
        o.villain = sides && CoopHvSideGame::SideOf(p) == coop::protocol::HvSide::villain;
        if (place != places.end()) {
            o.place = place->second;
        }
        if (!CoopPuppet::FightCandidatePlace(p)) {
            o.body = CoopPuppet::FightOutWhy(p);
        }
        others.push_back(std::move(o));
    }
    const CoopBossAim::ShotsEach each = CoopBossAim::ShotsForEach(ours, boss_at, others);
    static std::string said;  // (the walk's thread only)
    if (each.key != said) {
        said = each.key;
        LOG_INFO(Core, "coop: bosses: Twinrova: a shot for every player: {}", each.why);
    }
    return each.on;
}
// What became of her shots at our own Link, for the log: did our Mirror Shield take the last one in (its charge goes up,
// coop/host/mirror_shield.hpp charge_of), and when was the charge let go. `shots`: Table::ShotsSeen.
template <typename GuestReader>
void SayShieldTook(GuestReader& r, std::uint64_t shots) {
    constexpr u64 kFlightMs = 5000;  // a shot not taken in by then was not caught
    static std::uint64_t seen = 0;
    static u64 waits_since = 0;  // 0: no shot is out
    static std::optional<coop::host::mirror_shield::Charge> last;
    const u64 link = TheLinkActor().load();
    const auto now = link == 0 ? std::nullopt
                               : coop::host::mirror_shield::charge_of(
                                     [&r](u64 at, void* out, std::size_t size) { return r.Read(at, out, size); }, link);
    if (shots != seen) {
        if (waits_since != 0) {
            LOG_INFO(Core, "coop: bosses: Twinrova: shot {} was not absorbed before the next", seen);
        }
        seen = shots;
        waits_since = SteadyNowMs();
    }
    if (now && last && *now != *last) {
        const bool took = now->step > last->step || (now->step != 0 && now->element != last->element);
        LOG_INFO(Core, "coop: bosses: Twinrova: {} (after shot {}): our Mirror Shield's charge {} -> {}, element {} -> {}",
                 took ? "absorbed" : "the charge was let go", seen, last->step, now->step, last->element, now->element);
        if (took) {
            waits_since = 0;
        }
    }
    if (now) {
        last = now;
    }
    if (waits_since != 0 && SteadyNowMs() - waits_since > kFlightMs) {
        LOG_INFO(Core, "coop: bosses: Twinrova: shot {} was not absorbed within 5 s", seen);
        waits_since = 0;
    }
}
// True PvP's guard probe (docs/native-puppets.md 5.3 B, U5; reports/fable-puppet-pvp-2.md step 2): our Link's two
// guard words as the last walk read them, packed: bits 0-7 the player part's byte +0x32 (QueryDynamicEquipmentIs
// PlayerGuardFront's bit 4), bits 8-39 the low word at EquipmentUser +0x13a0 (QueryTargetIsGuarding's bit 5), bit 63
// read. 0: not read (PvP native off, or no Link). Read only while the PvP glue is on. Bit 5 is path B's guard state
// (CoopPvpNative::GuardOn, gap 5: the game's own guard, set by the EquipmentUser's step main+0x20f5e8 from any AS slot).
std::atomic<u64>& TheLinkGuardWords() {
    static std::atomic<u64> words{0};
    return words;
}
constexpr u64 kGuardPartPlayer = 0x358;   // component table -> the player part (coop_native_player.h kPartPlayer)
constexpr u64 kGuardPartByte = 0x32;      // its guard byte (U5 read: bit 4 = guards to the front)
constexpr u64 kGuardEuWord = 0x13a0;      // EquipmentUser (table + kPartsEquipmentUser) -> the word (U5 read: bit 5)
// Native puppets phase 4, gap 7 of reports/pvp-notes.md: each live _Pvp copy's Life component (both bodies of
// a player, so each stays held over every show/hide swap) goes into CoopPvpNative::TheCopyLives each frame, where the
// game's Life step (hookshot's HOS_COOP_WORLD_LIFE_STEP) lets it take a hit and its reaction but never die. No game
// call: the copy's Life is no longer made invincible (that list hid the hit reaction on the attacker's screen).
// Row 382: then the lock-on switches of the same bodies (NextAim: the shown one a target, the parked one none, and
// our lock handed to the shown one at a swap). The calc thread, at the svc cave.
// Whether the PvP walk registered the shield caller (RegisterPvpShieldCaller): else only the horse copies use it.
std::atomic<bool>& PvpShieldForPvp() {
    static std::atomic<bool> on{false};
    return on;
}

// The calc thread, once a frame in every session: our hits on a free horse count with PvP off too.
void PublishHorseLives(CoopPuppet::Guest& guest) {
    // anim-sync-all P3 (coop_horse_hit.h): each player's horse copy (CoopRide's) is held alive the same way, and
    // its Life step notes our hits on her.
    std::array<u64, coop::protocol::kMaxPlayers + 1> horses{};
    if (CoopHorseHitGame::On()) {
        for (const CoopPose::CopyTarget& t : CoopRide::PoseTargets(CoopSpawn::TheDirector().Live())) {
            u64 table = 0;
            u64 life = 0;
            if (t.number < horses.size() && t.actor != 0 && guest.Read(t.actor + kActorComponents, &table, 8) &&
                table != 0 && guest.Read(table + kComponentLife, &life, 8)) {
                horses[t.number] = life;
            }
        }
    }
    CoopHorseHitGame::SetCopyLives(horses);
}

class PvpShieldCaller {
public:
    std::optional<CoopPuppet::Call> Next(CoopPuppet::Guest& guest, bool after_call, std::uint64_t result,
                                         std::uint64_t main_base) {
        if (after_call) {
            const Pending was = std::exchange(pending_, Pending::none);
            if (was == Pending::aim) {
                // Row 382: each swap is two of these (a swing, a roll, the shield ...): the first few are said, then
                // one in 200, so a long fight does not fill the log.
                if (++aim_calls_ <= 8 || aim_calls_ % 200 == 0) {
                    LOG_INFO(Core, "coop: pvp native: P{}'s _Pvp body {:#x}: {} (the game's attention valid switch; "
                             "{} so far)", aim_number_, aim_asked_.actor,
                             aim_asked_.aim ? "a target again (drawn at their place)"
                                            : "no target (parked or hidden: the lock-on lets go of it)",
                             aim_calls_);
                }
                // Round 3: a swap's on, hand-over and off go in the SAME frame (chained), so the game's lock-on
                // never runs a frame with our lock on the parked body.
                if (++aim_chain_ >= kAimChain) return std::nullopt;
                return NextAim(guest, main_base);
            } else if (was == Pending::horse) {
                // design-epona-p4-fail-0144 P2: registered for the seat switch only (PvP never on): nothing more.
                if (!PvpShieldForPvp().load()) return std::nullopt;
            } else if (was == Pending::hand) {
                if (++hand_calls_ <= 8 || hand_calls_ % 200 == 0) {
                    LOG_INFO(Core, "coop: pvp native: P{}'s lock-on handed to their shown _Pvp body {:#x} (the "
                             "game's ActorLink set; {} so far)", hand_number_, hand_to_, hand_calls_);
                }
                if (++aim_chain_ >= kAimChain) return std::nullopt;
                return NextAim(guest, main_base);
            }
        } else {
            aim_chain_ = 0;
            if (!PvpShieldForPvp().load()) {
                // design-epona-p4-fail-0144 P2: this caller was registered for the seat switch only (PvP never on):
                // the horse copies' ride prompt, nothing of PvP's.
                auto horse = NextHorse(guest, main_base);
                if (horse) pending_ = Pending::horse;
                return horse;
            }
            PublishLives(guest);  // gap 7: once a frame, also with PvP off (then none)
            NaviOverrideFrame(guest, main_base);  // design-navi-target phase 3: once a frame, also with PvP off
            // design-epona-p4-fail-0144 P2: before the PvP-off return below, so it works with PvP off.
            if (auto horse = NextHorse(guest, main_base)) {
                pending_ = Pending::horse;
                return horse;
            }
        }
        if (main_base == 0 || pending_ != Pending::none || !CoopPvpNativeGame::On()) {
            return std::nullopt;
        }
        return NextAim(guest, main_base);  // row 382
    }

private:
    // design-navi-target phase 3 (coop_navi_override.h): while our Navi's own target (design-form-attack B1: the Navi
    // manager's target id, CoopFairy::NaviTargetNow; fix-owner5b-u6: only while ZL holds the lock, her LockingOn 1 or our ZL held)
    // is a live _Pvp body of another player, the Navi manager's
    // attention-type override is Enemy (a direct u32 store), so
    // our own Navi flies over them in her enemy colour by her own AI; 4 (no override) back when it ends. Only a value
    // we stored is ever put back. PvP off, no session, LICHII_COOP_NAVI_STATE=0: no player lock, so it goes off.
    void NaviOverrideFrame(CoopPuppet::Guest& guest, std::uint64_t main_base) {
        static const bool off = [] {
            const char* v = std::getenv("LICHII_COOP_NAVI_STATE");
            return v != nullptr && std::string_view(v) == "0";
        }();
        const bool on = !off && main_base != 0 && CoopPvpNativeGame::On();
        const std::uint8_t player = on ? CoopFairy::NaviTargetNow(guest, main_base) : 0;
        NaviPosBodies(guest, on, player);
        const auto read = [&guest](std::uint64_t a, void* o, std::size_t n) { return guest.Read(a, o, n); };
        const std::uint64_t field_at = CoopNaviOverride::FieldAt(read, main_base);
        if (on && field_at == 0 && !navi_manager_missing_said_) {
            navi_manager_missing_said_ = true;
            LOG_INFO(Core, "coop: navi override: the Navi manager was not found");
        } else if (field_at != 0) {
            navi_manager_missing_said_ = false;
        }
        std::optional<std::uint32_t> field;
        if (std::uint32_t v = 0; field_at != 0 && guest.Read(field_at, &v, sizeof v)) field = v;
        // design-form-attack B3 step 4: Navi's target is the player's live Foe copy (their aim body since form-damage
        // D3 step 1) -> no override: the Foe's own affiliation gives her the Enemy type (D9).
        bool foe_target = false;
        std::uint32_t navi_id = CoopNaviState::kNoLock;
        if (player != 0 && field_at != 0) {
            const u64 aim = CoopPuppet::TheDirector().LivePvpAimActor(player);
            std::uint32_t aim_id = CoopNaviState::kNoLock;
            foe_target = aim != 0 &&
                         guest.Read(field_at - CoopNaviOverride::addr::kOverride + CoopNaviOverride::addr::kTargetId,
                                    &navi_id, sizeof navi_id) &&
                         guest.Read(aim + CoopPvpNative::kActorId, &aim_id, sizeof aim_id) && aim_id == navi_id &&
                         CoopFormCopiesGame::FoeCopyOf(aim) == player;
        }
        {
            const auto copy = foe_target ? CoopFormCopiesGame::ShownCopyOf(player) : std::nullopt;
            if (const auto line = foe_target_log_.Line(player, foe_target, navi_id, copy ? copy->kind : std::string(),
                                                       field)) {
                LOG_INFO(Core, "{}", *line);
            }
        }
        const auto out = navi_override_.Frame(CoopNaviOverride::OverridePlayer(player, foe_target), field);
        // fix-form-player-lockon-0144: whose override is stored now, for the form's ZL lead-in (ZlLead waits for it).
        CoopFormAnchor::TheHoldShare().NoteOverride(navi_override_.Ours() ? navi_override_.Player() : 0);
        for (const std::string& line : out.log) LOG_INFO(Core, "{}", line);
        if (out.store && !guest.Write(field_at, &*out.store, sizeof *out.store) && !navi_override_write_said_) {
            navi_override_write_said_ = true;
            LOG_INFO(Core, "coop: navi override: the store of {} at {:#x} was refused", *out.store, field_at);
        }
    }

    // design-fix-494 option C (coop_navi_pos.h): the body ids for the wrap of Navi's fly-to point (patch 0075), which
    // reads them on any thread; never our own Link's id. fix-owner5c-u4: only the body DRAWN at their place
    // (LivePvpAimActor; round 2: never LivePvpActor, which can be a plain puppet hidden for a hide) of the player our ZL
    // lock holds (`held`, NaviTargetNow: CoopNaviState::HeldPlayer) turns Enemy. Round 2 (review item 1): every other
    // player's body NOT drawn at their place (parked twin or donor, a lift's spare, a hidden plain puppet) goes in the
    // parked list, held lock or not: round 3, the wrap measures a slot on one from our Link's root (TheLinkPlace), so
    // her own pick of a body 500 m away never takes her there. PvP off, no session, LICHII_COOP_NAVI_STATE=0 (`on` false): both empty.
    static void NaviPosBodies(CoopPuppet::Guest& guest, bool on, std::uint8_t held) {
        std::vector<CoopNaviPos::Candidate> shown, all;
        if (on) {
            const auto& director = CoopPuppet::TheDirector();
            const auto add = [&guest](std::vector<CoopNaviPos::Candidate>& to, std::uint8_t n, u64 actor, bool parked) {
                CoopNaviPos::Candidate c;
                c.player = n;
                c.parked = parked;
                if (actor != 0 && guest.Read(actor + CoopPvpNative::kActorId, &c.id, sizeof c.id)) to.push_back(c);
            };
            for (std::uint8_t n = 1; n <= coop::protocol::kMaxPlayers; ++n) {
                const u64 aim = director.LivePvpAimActor(n);
                add(all, n, aim, false);
                if (n == held) add(shown, n, aim, false);
                if (const u64 live = director.LivePvpActor(n); live != aim) add(all, n, live, true);
                add(all, n, director.LivePvpParkedActor(n), true);
                for (const u64 a : director.LivePvpParkedActors(n)) add(all, n, a, true);
            }
        }
        const std::vector<std::uint32_t> ids = CoopNaviPos::HeldBodyIds(held, shown);
        // fix-navi-swap-0140: the other players' drawn bodies our ZL lock does not hold wait by our Link too.
        const std::vector<std::uint32_t> parked = CoopNaviPos::WaitBodyIds(held, all);
        const std::size_t unheld = parked.size() - CoopNaviPos::ParkedBodyIds(all).size();
        static CoopNaviPos::PublishLog publish_log;  // one caller: NaviOverrideFrame (calc thread)
        if (const auto line = publish_log.Line(held, ids.size(), parked.size(), unheld)) LOG_INFO(Core, "{}", *line);
        std::uint32_t own = CoopNaviPos::kNoId;
        const auto link = OurLinkActor();
        if (link && *link != 0) guest.Read(*link + CoopPvpNative::kActorId, &own, sizeof own);
        // fix-navi-form-choppy-0141 round 2: the Player branch is for our Link only (CoopNaviPos::EnterStray).
        CoopNaviPos::TheOwnLink().Publish(on ? own : CoopNaviPos::kNoId);
        std::array<float, 3> root{};
        if (on && link && *link != 0 && guest.Read(*link + CoopNaviPos::addr::kActorPosition, root.data(), sizeof root) &&
            CoopNaviPos::Finite(root)) {
            CoopNaviPos::TheLinkPlace().Publish(root);
        } else {
            CoopNaviPos::TheLinkPlace().Clear();
        }
        if (parked.empty()) {
            CoopNaviPos::TheParked().Clear();
        } else {
            CoopNaviPos::TheParked().Publish(parked, own);
        }
        if (ids.empty()) {
            CoopNaviPos::TheBodies().Clear();
        } else {
            CoopNaviPos::TheBodies().Publish(ids, own);
        }
    }

    // Gap 7: every live _Pvp body's Life component (both bodies of a player, so each stays held over every
    // show/hide swap) to CoopPvpNative::TheCopyLives, which the game's Life step reads.
    void PublishLives(CoopPuppet::Guest& guest) {
        std::vector<std::uint64_t> live;
        if (CoopPvpNativeGame::On()) {
            for (std::uint8_t n = 1; n <= coop::protocol::kMaxPlayers; ++n) {
                for (const u64 actor : {CoopPuppet::TheDirector().LivePvpActor(n),
                                        CoopPuppet::TheDirector().LivePvpParkedActor(n)}) {
                    u64 table = 0;
                    u64 life = 0;
                    if (actor == 0 || !guest.Read(actor + kActorComponents, &table, 8) || table == 0 ||
                        !guest.Read(table + kComponentLife, &life, 8) || life == 0) {
                        continue;
                    }
                    live.push_back(life);
                }
            }
        }
        CoopPvpNative::TheCopyLives().Publish(live);
        if (live.size() != published_) {
            LOG_INFO(Core, "coop: pvp native: {} _Pvp copy Life component(s) held alive in the Life step (gap 7)",
                     live.size());
            published_ = live.size();
        }
    }

    // Row 382 (coop_pvp_native.h CopyAim): each player's _Pvp body drawn at their place is a lock-on target, every
    // other live _Pvp body of theirs (the parked twin or donor, a puppet hidden for a hide) is none, through the
    // game's own valid switch. The reasons word is read each frame, so a body the game re-made is seen as it is.
    std::optional<CoopPuppet::Call> NextAim(CoopPuppet::Guest& guest, std::uint64_t main_base) {
        std::vector<CoopPvpNative::CopyAim::Body> bodies;
        std::vector<CoopPvpNative::LockBody> lock_bodies;
        std::vector<std::uint8_t> numbers;
        const auto& director = CoopPuppet::TheDirector();
        for (std::uint8_t n = 1; n <= coop::protocol::kMaxPlayers; ++n) {
            const u64 aim = director.LivePvpAimActor(n);
            // Row 433 (rc13): the shown body and EVERY parked one (the twin or donor, a lift's fresh spare, the
            // lifted copy before its delete), so none stays a target 500 m away and a lock on the lifted copy is
            // handed to the fresh one at the swap.
            std::vector<u64> actors{director.LivePvpActor(n)};
            for (const u64 a : director.LivePvpParkedActors(n)) {
                if (a != 0 && std::find(actors.begin(), actors.end(), a) == actors.end()) actors.push_back(a);
            }
            for (const u64 actor : actors) {
                CoopPvpNative::CopyAim::Body b;
                b.actor = actor;
                b.aim = actor == aim;
                u64 table = 0;
                if (actor == 0 || !guest.Read(actor + kActorComponents, &table, 8) || table == 0 ||
                    !guest.Read(table + CoopPvpNative::kComponentAttentionSender, &b.sender, 8) || b.sender == 0 ||
                    !guest.Read(b.sender + CoopPvpNative::kSenderReasons, &b.reasons, sizeof b.reasons)) {
                    continue;
                }
                bodies.push_back(b);
                numbers.push_back(n);
                CoopPvpNative::LockBody lb;
                lb.actor = actor;
                lb.player = n;
                lb.aim = b.aim;
                lb.valid = b.reasons == 0;
                if (!guest.Read(actor + CoopPvpNative::kActorId, &lb.id, sizeof lb.id)) {
                    lb.id = CoopPvpNative::kNoLockId;
                }
                lock_bodies.push_back(lb);
            }
        }
        const auto next = aim_.Next(bodies);  // the shown bodies first (made targets), then the ones going out
        if (!next || !next->aim) {
            if (auto hand = NextHandOver(guest, main_base, lock_bodies)) return hand;
        }
        if (!next) {
            return std::nullopt;
        }
        aim_asked_ = *next;
        for (std::size_t i = 0; i < bodies.size(); ++i) {
            if (bodies[i].actor == next->actor && bodies[i].sender == next->sender) aim_number_ = numbers[i];
        }
        aim_.Called(*next);  // counted until a read shows it as wanted (CopyAim::Next forgets it then)
        if (aim_.GivenUp(*next)) {
            LOG_INFO(Core, "coop: pvp native: P{}'s _Pvp body {:#x}: its attention would not switch {} after {} "
                     "calls: given up", aim_number_, next->actor, next->aim ? "on" : "off", CoopPvpNative::kAimTries);
        }
        CoopPuppet::Call c;
        c.function = main_base + CoopPvpNative::kSenderChangeValid;
        c.x[0] = next->sender;
        c.x[1] = CoopPvpNative::kAimReason;
        c.x[2] = CoopPvpNative::CopyAim::Flag(*next);
        pending_ = Pending::aim;
        return c;
    }

    // Round 3 (coop_pvp_native.h LockHandOverTo): our lock-on names a body going out and the same player's shown
    // body is a target now: the game's ActorLink::Set on the lock-on manager's link, before the old one is taken out.
    std::optional<CoopPuppet::Call> NextHandOver(CoopPuppet::Guest& guest, std::uint64_t main_base,
                                                 const std::vector<CoopPvpNative::LockBody>& bodies) {
        u64 manager = 0;
        std::uint32_t lock_id = CoopPvpNative::kNoLockId;
        if (bodies.empty() || !guest.Read(main_base + CoopPvpNative::kCursorManagerSlot, &manager, 8) ||
            manager == 0 ||
            !guest.Read(manager + CoopPvpNative::kCursorLockLink + CoopPvpNative::kLinkActorId, &lock_id,
                        sizeof lock_id)) {
            return std::nullopt;
        }
        const auto to = CoopPvpNative::LockHandOverTo(lock_id, bodies);
        if (!to || !CoopActorLive::LiveIn(guest, *to)) {  // (fix-crash-gohma-fight-update-0152)
            hand_tries_ = 0;
            return std::nullopt;
        }
        if (hand_key_ != std::pair<std::uint32_t, u64>{lock_id, *to}) {
            hand_key_ = {lock_id, *to};
            hand_tries_ = 0;
        }
        if (hand_tries_ >= CoopPvpNative::kHandOverTries) return std::nullopt;  // given up: logged once below
        if (++hand_tries_ == CoopPvpNative::kHandOverTries) {
            LOG_INFO(Core, "coop: pvp native: our lock-on would not move to _Pvp body {:#x} after {} calls: given up "
                     "(the lock lets go when the old body is taken out)", *to, CoopPvpNative::kHandOverTries);
        }
        for (const auto& b : bodies) {
            if (b.actor == *to) hand_number_ = b.player;
        }
        hand_to_ = *to;
        CoopPuppet::Call c;
        c.function = main_base + CoopPvpNative::kActorLinkSet;
        c.x[0] = manager + CoopPvpNative::kCursorLockLink;
        c.x[1] = *to;
        c.x[2] = 0;
        pending_ = Pending::hand;
        return c;
    }

    // design-epona-p4-fail-0144 P2 (coop_ride.h NoRidePrompt; only with LICHII_COOP_HORSE_SEAT, whose horse copies are
    // the game's own Epona): each copy's AttentionSender gets our reason bit through the game's valid switch, the same
    // call as CopyAim's, so our Link is never offered 'Ride' on another player's horse. No copies: no read, no call.
    std::optional<CoopPuppet::Call> NextHorse(CoopPuppet::Guest& guest, std::uint64_t main_base) {
        static_assert(CoopRide::NoRidePrompt::kReason == CoopPvpNative::kAimReason);
        std::vector<CoopRide::NoRidePrompt::Copy> copies;
        if (main_base != 0 && !CoopRide::CopyHorseActors().empty()) {
            for (const CoopPose::CopyTarget& t : CoopRide::PoseTargets(CoopSpawn::TheDirector().Live())) {
                if (!CoopRide::IsCopyHorse(t.actor)) continue;
                CoopRide::NoRidePrompt::Copy c;
                c.number = t.number;
                c.actor = t.actor;
                u64 table = 0;
                if (!guest.Read(t.actor + kActorComponents, &table, 8) || table == 0 ||
                    !guest.Read(table + CoopPvpNative::kComponentAttentionSender, &c.sender, 8) || c.sender == 0 ||
                    !guest.Read(c.sender + CoopPvpNative::kSenderReasons, &c.reasons, sizeof c.reasons)) {
                    continue;
                }
                copies.push_back(c);
            }
        } else if (!horse_seen_) {
            return std::nullopt;
        }
        horse_seen_ = !copies.empty();
        auto step = horse_prompt_.Frame(copies);
        for (const auto& line : step.lines) LOG_INFO(Core, "coop: ride: {}", line);
        for (const auto& line : step.warnings) LOG_WARNING(Core, "coop: ride: {}", line);
        for (const u64 actor : step.refuse) CoopRide::RefuseCopyHorse(actor, true);
        if (!step.call) return std::nullopt;
        horse_prompt_.Called(*step.call);
        CoopPuppet::Call c;
        c.function = main_base + CoopPvpNative::kSenderChangeValid;
        c.x[0] = step.call->sender;
        c.x[1] = CoopRide::NoRidePrompt::kReason;
        c.x[2] = 0;
        return c;
    }
    CoopRide::NoRidePrompt horse_prompt_;
    bool horse_seen_ = false;  // copies were read last frame (an empty frame then clears the prompt's memory)

    enum class Pending : std::uint8_t { none, aim, hand, horse };
    static constexpr unsigned kAimChain = 8;  // calls chained in one frame (a swap is 3: on, hand-over, off)
    unsigned aim_chain_ = 0;
    std::pair<std::uint32_t, u64> hand_key_{CoopPvpNative::kNoLockId, 0};
    unsigned hand_tries_ = 0;
    u64 hand_to_ = 0;
    std::uint8_t hand_number_ = 0;
    std::uint64_t hand_calls_ = 0;
    Pending pending_ = Pending::none;
    std::size_t published_ = 0;  // gap 7: copies held, as last said
    CoopPvpNative::CopyAim aim_;
    CoopPvpNative::CopyAim::Body aim_asked_{};
    std::uint8_t aim_number_ = 0;
    std::uint64_t aim_calls_ = 0;
    CoopNaviOverride::Override navi_override_;  // design-navi-target phase 3
    CoopNaviOverride::FoeTargetLog foe_target_log_;  // design-form-attack B3 step 4
    bool navi_override_write_said_ = false;
    bool navi_manager_missing_said_ = false;  // design-form-attack B1: the "manager was not found" line, once until found
};
PvpShieldCaller& ThePvpShield() {
    static PvpShieldCaller caller;
    return caller;
}
// The shield caller is registered once: by the PvP walk (ReadPvpCopies), or by the seat switch's hold
// (design-epona-p4-fail-0144 P2: the horse copies' ride prompt, PvP off too). Any thread.
void RegisterPvpShieldCaller(bool for_pvp) {
    if (for_pvp) PvpShieldForPvp().store(true);
    static const bool once = [] {
        CoopSvc::AddCaller(kPvpShieldCallerOrder, [](CoopPuppet::Guest& guest, bool after_call, std::uint64_t result,
                                                     std::uint64_t /*now_ms*/) {
            return ThePvpShield().Next(guest, after_call, result, TheBossMain().load());
        });
        return true;
    }();
    (void)once;
}

// Gap 4 (reports/pvp-native-hit.md; coop_pvp_native.h "Native hits on the victim"): each live _Pvp body's slot-0
// piece (its sword, hammer or stick) gets its attack layer through the game's own setter (CoopPvpNative::kSetLayer,
// main+0x8d52f0(the piece's controller set, 0, layer), as the game's equip calls it at main+0x100a1e0): the enemy's
// (8) while that player's gate is open (CoopPvpNativeGame::BladesOpen), so the copy's swing hits our Link in our own
// game at once; a Player's (7, the game's own for it) while closed. The calc thread, at the svc cave, one call a
// frame; every frame it also hands the bodies (actors, swords) to the Life step's match.
class PvpBladeCaller {
public:
    std::optional<CoopPuppet::Call> Next(CoopPuppet::Guest& guest, bool after_call, std::uint64_t now_ms,
                                         std::uint64_t main_base) {
        if (after_call) {
            if (std::exchange(pending_, false)) {
                gate_.Called(asked_, now_ms);
                if (asked_.layer != logged_layer_[asked_.number]) {
                    logged_layer_[asked_.number] = asked_.layer;
                    LOG_INFO(Core, "coop: pvp native: P{}'s copy's sword {:#x}: attack layer {} ({})", asked_.number,
                             asked_.sword, asked_.layer,
                             asked_.layer == CoopPvpNative::kLayerEnemyAttack ? "hits our Link" : "the game's own");
                }
            }
            return std::nullopt;  // one a frame
        }
        if (main_base == 0 || pending_ || !CoopPvpNativeGame::On()) {
            return std::nullopt;
        }
        namespace pa = CoopPuppet::addr;
        const std::uint32_t open = CoopPvpNativeGame::BladesOpen();
        std::vector<CoopPvpNative::NativeBody> bodies;
        std::vector<CoopPvpNative::Blade> blades;
        for (std::uint8_t n = 1; n <= coop::protocol::kMaxPlayers; ++n) {
            for (const u64 actor : {CoopPuppet::TheDirector().LivePvpActor(n),
                                    CoopPuppet::TheDirector().LivePvpParkedActor(n)}) {
                if (actor == 0) {
                    continue;
                }
                CoopPvpNative::NativeBody body;
                body.number = n;
                body.actor = actor;
                // The slot-0 piece, as Director::PieceIn reads it.
                if (const u64 piece = SlotZeroPiece(guest, actor); piece != 0) {
                    body.sword = piece;
                    u64 piece_parts = 0;
                    u64 set = 0;
                    if (guest.Read(piece + pa::kActorParts, &piece_parts, 8) && piece_parts != 0 &&
                        guest.Read(piece_parts + CoopPvpNative::kPartsControllerSet, &set, 8) && set != 0) {
                        blades.push_back({n, piece, set, CoopPvpNative::BladeLayer((open & (1u << n)) != 0)});
                    }
                }
                bodies.push_back(body);
            }
        }
        CoopPvpNativeGame::SetNativeBodies(std::move(bodies));
        const auto next = gate_.Next(blades, now_ms);
        if (!next) {
            return std::nullopt;
        }
        asked_ = *next;
        pending_ = true;
        CoopPuppet::Call c;
        c.function = main_base + CoopPvpNative::kSetLayer;
        c.x[0] = next->set;
        c.x[1] = 0;
        c.x[2] = next->layer;
        return c;
    }

private:
    bool pending_ = false;
    CoopPvpNative::Blade asked_{};
    CoopPvpNative::BladeGate gate_;
    std::array<std::uint32_t, coop::protocol::kMaxPlayers + 1> logged_layer_{};
};
PvpBladeCaller& ThePvpBlades() {
    static PvpBladeCaller caller;
    return caller;
}

// Row 160 (b): the kept kills' copies (CoopEventResult::KeptShield) hold our key in the game's own no-reaction
// invincibility while their kill waits here, through the same call our downed Link's shield makes. The objects'
// walk sets what it wants (Want); the calc thread, at the svc cave, makes one call a frame; the walk reads On before
// a kept kill lands (the key is out first).
class KeptShieldCaller {
public:
    void Want(std::set<u64> want, std::set<u64> live) {
        std::lock_guard lock(mutex_);
        want_ = std::move(want);
        live_ = std::move(live);
    }
    bool On(u64 life) const {
        std::lock_guard lock(mutex_);
        return shield_.On(life);
    }
    std::optional<CoopPuppet::Call> Next(CoopPuppet::Guest& guest, bool after_call, std::uint64_t result,
                                         std::uint64_t main_base) {
        std::lock_guard lock(mutex_);
        if (after_call) {
            const Pending was = std::exchange(pending_, Pending::none);
            if (was == Pending::malloc) {
                block_ = result;
            } else if (was == Pending::shield) {
                shield_.Called(asked_, true);
                LOG_INFO(Core, "coop: dungeon: trigger: a kept kill's copy (Life {:#x}): the game's invincibility {}",
                         asked_.life, asked_.on ? "on (no hit lands while its kill waits)" : "off (its kill lands)");
                return std::nullopt;  // one a frame
            }
        }
        if (main_base == 0 || pending_ != Pending::none) {
            return std::nullopt;
        }
        const auto next = shield_.Next(want_, live_);
        if (!next) {
            return std::nullopt;
        }
        CoopPuppet::Call c;
        if (block_ == 0) {
            if (after_call && result == 0) {
                return std::nullopt;  // the game had no memory: next frame
            }
            c.function = main_base + CoopBossNative::addr::kMalloc;
            c.x[0] = 16;
            pending_ = Pending::malloc;
            return c;
        }
        const std::uint32_t key = CoopEventResult::kKeptShieldKey;
        if (!guest.Write(block_, &key, sizeof key)) {
            shield_.Called(*next, false);
            if (shield_.GivenUp(*next)) {
                LOG_INFO(Core, "coop: dungeon: trigger: a kept kill's copy (Life {:#x}): could not turn the game's "
                               "invincibility {}: given up", next->life, next->on ? "on" : "off");
            }
            return std::nullopt;
        }
        asked_ = *next;
        c.function = main_base + CoopDbno::Body::addr::kInvincibleNoReaction;
        c.x[0] = next->life;           // the Life component
        c.x[1] = next->on ? 1 : 0;     // Bool: add our key / take it out
        c.x[2] = block_;               // -> the key
        pending_ = Pending::shield;
        return c;
    }

private:
    enum class Pending : std::uint8_t { none, malloc, shield };
    mutable std::mutex mutex_;
    std::set<u64> want_;
    std::set<u64> live_;
    Pending pending_ = Pending::none;
    u64 block_ = 0;
    CoopEventResult::KeptShield shield_;
    CoopEventResult::KeptShield::Step asked_{};
};
KeptShieldCaller& TheKeptShield() {
    static KeptShieldCaller caller;
    return caller;
}

struct PvpAsk {
    s32 take = 0;
    std::array<float, 3> at{};
    std::array<float, 3> from{};
    // Native puppets phase 4, path B (HurtOurLinkNative): the strike's kind goes into the game's hit, and the
    // life is never written when the game does not take it (docs/native-puppets.md 5.5).
    bool native = false;
    std::optional<CoopHitReplay::Record> record;
    u32 strength = 0;  // pvp-knockdown: the strike's strength word (CoopHitReplay::Hit::strength; 0: none)
    std::uint8_t player = 0;  // fix-pvp-gate-closed-hits-0142: the striker (0: none named), for CarryPvpHit
    CoopPvp::Refused refused = CoopPvp::Refused::write;  // larvae-targets: an enemy's hit is never written
};
std::mutex& PvpMutex() {
    static std::mutex mutex;
    return mutex;
}
// Row 230 (NoteOurLinkStepHit): our Link's hits as its Life step took them, for the next walk.
constexpr u64 kLinkStepHitMs = 1000;
struct LinkStepHit {
    std::uint64_t id = 0;  // the Fingerprint of the step's copy of the record (CoopHitReplay::Fingerprint)
    CoopHitReplay::Record record{};
    std::int32_t sum = 0;
    u64 at_ms = 0;  // (SteadyNowMs: a hit older than kLinkStepHitMs is not shared)
};
std::mutex& LinkStepHitsMutex() {
    static std::mutex m;
    return m;
}
std::vector<LinkStepHit>& TheLinkStepHits() {
    static std::vector<LinkStepHit> hits;
    return hits;
}

std::vector<PvpAsk>& PvpAsks() {
    static std::vector<PvpAsk> asks;
    return asks;
}
// fix-pvp-gate-closed-hits-0142 (CarryPvpHit): per player, the strikes the game's own hit carried since GivePvp last
// looked (the game thread adds, the walk takes; lock-free: the Life step holds the glue's native lock).
constexpr std::size_t kCarrySlots = CoopPvpNative::proto::kMaxPlayers + 1;
std::array<std::atomic<u32>, kCarrySlots>& PvpCarries() {
    static std::array<std::atomic<u32>, kCarrySlots> carries{};
    return carries;
}
constexpr u64 kLinkLifeStaleMs = 1500;  // and CoopFresh::kWalkPresents
constexpr u64 kPvpHitWaitMs = CoopPvpStun::kPvpHitWaitMs;  // the game's own hit, before the life is written (400)

class Objects {
public:
    // Look there ping: the shared id of a synced actor here, and back (0: not here).
    std::optional<coop::protocol::ObjectId> IdOfActor(std::uint64_t actor) const {
        return sync_.IdOf(actor);
    }
    std::uint64_t ActorOfId(const coop::protocol::ObjectId& id) const {
        return sync_.AddressOf(id);
    }

    void Frame(Core::System& system) {
        const auto now_us = CoopEvery::NowUs();
        if (!scan_.Due(now_us) || !Ready(system)) {
            return;
        }
        if (cheat_ && cheat_every_.Due(now_us)) {
            Cheat(system);
        }
        if (debug_) {
            Reader r(system.ApplicationMemory());
            Walk(r);
        }
        if (child_probe_) {  // design-child-ids-0142 phase 0: read only, off unless LICHII_COOP_CHILD_PROBE=1
            Reader r(system.ApplicationMemory());
            ChildProbe(r, now_us);
        }
        Pivot(system);
        Capstans(system);
        if (fight_scene_.empty()) {
            OweFightCount(system);  // a session that ended gets one frame of Share only: what it could not write, here
        }
    }

    // The Forest Temple basement's turning floor (coop_pivot.h): found once a second while we are in the temple
    // and it is not known; each scan its yaw and the shared direction go to the follower, whose turns the Mover
    // drives. On unless LICHII_COOP_PIVOT=0. Row 362: only while co-op shares (sharing_): solo and co-op idle, the
    // floor is the game's own, as before.
    void Pivot(Core::System& system) {
        static const bool on = EnvOnUnlessZero("LICHII_COOP_PIVOT");
        if (!on || main_ == 0) {
            return;
        }
        const u64 now_ms = static_cast<u64>(std::chrono::duration_cast<std::chrono::milliseconds>(
                                                 std::chrono::steady_clock::now().time_since_epoch())
                                                 .count());
        const auto forget = [this] {
            if (pivot_actor_ != 0) {
                pivot_actor_ = 0;
                pivot_.Reset();
                pivot_dir_said_.reset();
                pivot_grab_said_.reset();
                TheMover().StopFloor();
            }
        };
        if (!sharing_ || !CoopHook::CurrentMapView(pivot_view_) || pivot_view_.scene != "ForestTemple") {
            forget();
            return;
        }
        Reader r(system.ApplicationMemory());
        if (pivot_actor_ != 0) {
            const auto state = r.Get<u32>(pivot_actor_ + kActorState);
            if (!state || (*state != kStateAlive && *state != kStateAsleep) || r.Name(pivot_actor_) != CoopPivot::kActor) {
                forget();
            }
        }
        if (pivot_actor_ == 0) {
            if (now_ms < pivot_look_ms_) {
                return;
            }
            pivot_look_ms_ = now_ms + 1000;
            std::vector<u64> list;
            if (!List(r, list)) {
                return;
            }
            for (const u64 a : list) {
                if (r.Name(a) == CoopPivot::kActor) {
                    pivot_actor_ = a;
                    break;
                }
            }
            if (pivot_actor_ == 0) {
                return;
            }
            LOG_INFO(Core, "coop: pivot: the turning floor {:#x} found (turned to the shared direction from now on)",
                     pivot_actor_);
        }
        const auto m = r.Get<std::array<float, 9>>(pivot_actor_ + kActorRotation);
        const auto at = r.Get<std::array<float, 3>>(pivot_actor_ + kActorPosition);
        if (!m || !at) {
            return;
        }
        const float yaw = std::atan2((*m)[2], (*m)[8]) * 57.29578f;
        CoopHook::EmulatorMemory memory(system.ApplicationMemory(), main_);
        const auto dir = coop::host::GameFlags(memory).get_int(CoopPivot::kFlagHash);
        if (dir != pivot_dir_said_) {
            LOG_INFO(Core, "coop: pivot: the direction flag reads {} (yaw {:.1f}; our floor at {:.1f})",
                     dir ? std::to_string(*dir) : std::string("nothing"),
                     dir ? CoopPivot::YawOfDir(*dir) : 0.0f, yaw);
            pivot_dir_said_ = dir;
        }
        PivotGrabNote(r, memory, now_ms);
        if (const auto t = pivot_.Look(now_ms, yaw, dir)) {
            TheMover().TurnFloor(main_, pivot_actor_, *at, *t, dir.value_or(0));
            LOG_INFO(Core, "coop: pivot: our floor turned from {:.1f} to {:.1f} (direction {}) over {} ms", t->from,
                     t->to, dir.value_or(0), t->ms);
        }
    }

    // fix-mirror-push-after-turn-0153: the Spirit Temple's light mirrors and the Shadow Temple's room 1 statue
    // (coop_pivot.h kCapstans): once their direction (the mirror's shared Int, the statue's yaw at rest) differs from
    // the one their AI counts pushes from, the AI is told it. Ten looks a second, in those two scenes only, and only
    // while co-op shares.
    void Capstans(Core::System& system) {
        if (main_ == 0) {
            return;
        }
        const u64 now_ms = CoopEvery::NowUs() / 1000;
        if (now_ms < capstan_ms_) {
            return;
        }
        capstan_ms_ = now_ms + 100;
        if (!sharing_ || !CoopHook::CurrentMapView(pivot_view_) ||
            std::none_of(CoopPivot::kCapstans.begin(), CoopPivot::kCapstans.end(),
                         [this](const CoopPivot::CapstanKind& k) { return k.scene == pivot_view_.scene; })) {
            capstans_.clear();
            capstan_unread_.clear();
            return;
        }
        Reader r(system.ApplicationMemory());
        if (now_ms >= capstan_look_ms_) {
            capstan_look_ms_ = now_ms + 1000;
            std::vector<u64> list;
            if (List(r, list)) {
                std::map<u64, CoopPivot::DirFollower> found;
                for (const u64 a : list) {
                    if (CoopPivot::CapstanOf(r.Name(a)) != nullptr) {
                        const auto had = capstans_.find(a);
                        found.emplace(a, had != capstans_.end() ? had->second : CoopPivot::DirFollower{});
                    }
                }
                capstans_ = std::move(found);
            }
        }
        if (capstans_.empty()) {
            return;
        }
        CoopHook::EmulatorMemory memory(system.ApplicationMemory(), main_);
        const CoopPivot::ReadFn read = [&r](u64 a, void* out, std::size_t n) { return r.Read(a, out, n); };
        for (auto& [actor, follower] : capstans_) {
            const auto state = r.Get<u32>(actor + kActorState);
            const CoopPivot::CapstanKind* kind = CoopPivot::CapstanOf(r.Name(actor));
            if (!state || *state != kStateAlive || kind == nullptr) {
                continue;  // gone, or asleep (its AI does not run)
            }
            std::optional<int> want;
            std::string who = "statue";
            if (kind->by_int) {
                const auto placement = r.Ptr(actor + kActorPlacement);
                const u64 hash = placement ? r.Get<u64>(*placement + kPlacementHash).value_or(0) : 0;
                for (const CoopDungeon::CapstanDir& d : CoopDungeon::CapstanDirs()) {
                    if (d.mirror == hash) {
                        want = coop::host::GameFlags(memory).get_int(d.hash);
                        who = "mirror " + std::to_string(hash);
                    }
                }
            } else if (const auto m = r.Get<std::array<float, 9>>(actor + kActorRotation)) {
                want = CoopPivot::DirOfYaw(std::atan2((*m)[2], (*m)[8]) * 57.29578f, kind->per_lap);
            }
            if (want && (*want < 0 || *want >= kind->per_lap)) {
                want.reset();
            }
            const auto value = [&](std::string_view key) -> std::optional<int> {
                const auto found = CoopPivot::FindAiKey(read, actor, key, true);
                return found ? CoopPivot::BoardValue(read, found->board, found->index, true) : std::nullopt;
            };
            const auto current = value(CoopPivot::kDirKeys[0]);
            const auto turning = value(CoopPivot::kRotateStateKey);
            int& unread = capstan_unread_[actor];
            unread = current && turning ? 0 : unread + 1;
            if (unread == 50) {  // 5 s of looks: said, or a mirror that never follows leaves no trace
                LOG_WARNING(Core, "coop: pivot: our {}'s AI gives no direction to read ({})", who,
                            CoopPivot::GraphFiles(CoopPivot::AiGraphsOf(read, actor)));
            }
            if (const auto dir = follower.Look(now_ms, want, current, turning)) {
                TheMover().TellCapstan(actor, *dir, std::move(who));
            }
        }
    }

    // Row 362 (the host had no grab prompt on the bars). Read from the floor's AI (coop_pivot.h): its ForceControl
    // and Burn inputs (fed by the basement step switch's camera OR ForestTemple_Room17_Switch_On_01) only light its
    // torches; the bars offer the grab while its blackboard's CurrentRotateState is 0 (1, 2: a push turning) and
    // CanRidden is 1, and a push counts from CurrentDirIndex. Read only, once a second; said at each change, so a
    // player log shows why a game's bars offer no grab.
    void PivotGrabNote(Reader& r, CoopHook::EmulatorMemory& memory, u64 now_ms) {
        if (now_ms < pivot_grab_ms_) {
            return;
        }
        pivot_grab_ms_ = now_ms + 1000;
        std::optional<std::uint8_t> grab;
        if (const auto plugs = CoopLogicProbe::Read([&r](u64 a) { return r.Get<u64>(a); }, pivot_actor_)) {
            const std::uint32_t key = coop::host::flag_hash(std::string(CoopPivot::kGrabInput)) ^ 7u;
            for (const auto& p : *plugs) {
                if (p.key == key && p.type == CoopLogicSet::kInputType) {
                    grab = p.value;
                    break;
                }
            }
        }
        const auto on = coop::host::GameFlags(memory).get_bool(CoopPivot::kSwitchFlagHash);
        const CoopPivot::ReadFn read = [&r](u64 a, void* out, std::size_t n) { return r.Read(a, out, n); };
        // fix-pivot-dir-keys: each key from the AI graph whose own board names it (coop_pivot.h ai), not the actor's
        // blackboard; -1 (nothing) when no board names it or it is bound to another board.
        const auto value = [&](std::string_view key, bool is_s32) {
            const auto found = CoopPivot::FindAiKey(read, pivot_actor_, key, is_s32);
            return found ? CoopPivot::BoardValue(read, found->board, found->index, is_s32).value_or(-1) : -1;
        };
        // The receiver's side: what our Link's A press does while a bar's Grab target is in its list.
        ReaderGuest guest(r);
        const auto link = OurLinkActor();
        const auto list = link ? CoopDbno::Body::ReadAttention(guest, *link) : std::nullopt;
        const int pick = list ? CoopPivot::GrabPick(list->types, CoopDbno::Body::ReadDoAction(guest, *link))
                              : CoopPivot::kNoGrabNear;
        const std::array<int, 6> said{grab ? int{*grab} : -1, on ? int{*on} : -1,
                                      value(CoopPivot::kRotateStateKey, true), value(CoopPivot::kCanRiddenKey, false),
                                      value(CoopPivot::kDirKeys[0], true), pick};
        if (said == pivot_grab_said_) {
            return;
        }
        pivot_grab_said_ = said;
        const auto text = [](int v) { return v < 0 ? std::string("nothing") : std::to_string(v); };
        LOG_INFO(Core,
                 "coop: pivot: our floor's {} {}, {} {}, {} {} ({}); its torches' {} input {}, {} {}",
                 CoopPivot::kRotateStateKey, text(said[2]), CoopPivot::kCanRiddenKey, text(said[3]),
                 CoopPivot::kDirKeys[0], text(said[4]),
                 said[2] == 0 && said[3] == 1 ? "its bars offer the grab"
                 : said[2] > 0               ? "no grab: a push is turning it"
                 : said[3] == 0              ? "no grab: CanRidden off"
                                             : "not read",
                 CoopPivot::kGrabInput, text(said[0]), CoopPivot::kSwitchFlag, text(said[1]));
        if (pick == CoopPivot::kNoGrabNear) {
            return;
        }
        // Said only beside a bar: Grab = the prompt is ours; anything else = another target took A from the bars.
        LOG_INFO(Core, "coop: pivot: our Link beside the bars: A does {} ({}){}{}", CoopPivot::ActionName(pick), pick,
                 pick == CoopPivot::kActionGrab ? " (the grab prompt)"
                                                : " (no grab prompt: another target is picked before the bars; ",
                 pick == CoopPivot::kActionGrab ? std::string() : CoopDbno::Body::DescribeAttention(*list) + ")");
    }

    // Our Link stands in a boss's room of this scene (as of the last walk).
    bool InBossRoomHere() const {
        const CoopBoss::Room* room = collect_scene_ != nullptr ? CoopBoss::RoomOfScene(*collect_scene_) : nullptr;
        return room != nullptr && player_ &&
               CoopBoss::StillInside(*room, CoopBoss::Vec{(*player_)[0], (*player_)[1], (*player_)[2]});
    }

    // coop_fight_count.h: the players in our game's fight, written to the game's own flag. Once per objects walk; a
    // game whose data has no such flag gets nothing (said once a session).
    void FightCount(Core::System& system, coop::host::Session* session, const std::string& scene, u8 self,
                    u64 server_now_us, const std::vector<Seen>& seen) {
        if (main_ == 0) {
            return;
        }
        CoopHook::EmulatorMemory memory(system.ApplicationMemory(), main_);
        if (!coop::host::GameFlags(memory).get_int(CoopFightCount::kFlagHash)) {
            if (!std::exchange(fight_absent_said_, true)) {
                LOG_INFO(Core, "coop: enemies: no {} in this game's data: no enemy move here asks for it",
                         CoopFightCount::kFlag);
            }
            return;
        }
        if (scene != fight_scene_) {
            // Another scene: 1 first, counted again from the next walk.
            if (!fight_scene_.empty()) {
                fight_option_.Reset();  // (empty: back from a load or a lost link, whose fight keeps its option)
            }
            fight_scene_ = scene;
            fight_counter_.Reset();
            WriteFightCount(memory, 1);
            return;
        }
        CoopFightCount::Input in;
        in.now_us = CoopEvery::NowUs();
        in.multiplayer = CoopFightCount::Multiplayer();
        const auto life = OurLinkLife();
        in.self_up = player_.has_value() && CoopDbno::OurState() == CoopDbno::State::up && (!life || *life > 0);
        const auto vec = [](const coop::protocol::Vec3& p) { return CoopBoss::Vec{p[0], p[1], p[2]}; };
        const CoopBoss::Room* room = nullptr;  // the boss room our Link stands in, its boss alive
        if (in.self_up) {
            in.fights = sync_.OurFights(server_now_us);
            if (const auto boss = CoopBoss::BossOfScene(scene)) {
                if (boss->room != nullptr) {
                    if (CoopBoss::StillInside(*boss->room, vec(*player_)) && LastBossAlive(boss->bodies) == true) {
                        room = boss->room;
                    }
                } else {
                    // Ganondorf and Ganon have no room in the table: near the living boss is in it.
                    for (const Seen& s : seen) {
                        const auto is = [&s](std::string_view n) { return s.name == n; };
                        if ((std::ranges::any_of(boss->bodies, is) || std::ranges::any_of(boss->later, is)) && s.life &&
                            s.life->life > 0 &&
                            std::hypot((*player_)[0] - s.position[0], (*player_)[1] - s.position[1],
                                       (*player_)[2] - s.position[2]) <= CoopFightCount::kNearM) {
                            in.fights.push_back(s.position);
                        }
                    }
                }
            }
        }
        in.in_boss_room = room != nullptr;
        in.multiplayer = fight_option_.Keep(CoopEnhance::On(), in.self_up, in.in_boss_room || !in.fights.empty()) &&
                         in.multiplayer && CoopFightCount::GroupFights(CoopRaceMode::InForce(), CoopRogue::RunOn());
        const std::map<u8, coop::protocol::Vec3> places = sync_.OtherPlacesHere(server_now_us);
        session->with_client([&](coop::net::Client& c) {
            for (const auto& p : c.players()) {
                if (p.number == 0 || p.number == self) {
                    continue;
                }
                CoopFightCount::Other o;
                o.number = p.number;
                if (const auto at = places.find(p.number); at != places.end()) {
                    o.at = at->second;
                    o.up = CoopEventResult::AbleToPlay(true, CoopDbno::StateOfPlayer(p.number) == CoopDbno::State::up,
                                                       p.status.value_or(0));
                    o.in_boss_room = room != nullptr && CoopBoss::StillInside(*room, vec(at->second));
                }
                in.others.push_back(o);
            }
            return 0;
        });
        WriteFightCount(memory, fight_counter_.Count(in));
    }

    void WriteFightCount(CoopHook::EmulatorMemory& memory, int count) {
        const auto did = fight_writer_.Write(
            count, [&memory] { return coop::host::GameFlags(memory).get_int(CoopFightCount::kFlagHash); },
            [&memory](std::int32_t n) { return coop::host::GameFlags::set_int(memory, CoopFightCount::kFlagHash, n); });
        if (did == CoopFightCount::Writer::Did::wrote) {
            LOG_INFO(Core, "coop: enemies: {} player{} in our fight", count, count == 1 ? "" : "s");
        }
    }

    // No session, or no scene: nobody is in our fight. Solo from the start: nothing was raised, nothing is read.
    void FightCountEnd(Core::System& system, bool ended) {
        fight_scene_.clear();
        if (ended) {
            fight_option_.Reset();
            fight_absent_said_ = false;
        }
        fight_counter_.Reset();
        // No walk now: no story elite's tell or name is asked. (Not in OweFightCount: a game without the count's flag
        // calls that every frame of a session too.)
        CoopSpawn::TheDirector().SetTells(main_, {});
        CoopStoryElite::TheBoard().Set({});
        OweFightCount(system);
    }

    unsigned story_elite_players_ = 1;  // coop_story_elite.h (StoryElitePlayers)
    CoopDifficulty::Preset story_elite_level_ = CoopDifficulty::Preset::normal;
    std::vector<CoopSpawn::Director::Tell> story_elite_tells_;  // this walk's
    std::set<u64> story_elite_said_;                            // log line once per placement
    std::map<u64, std::string> story_elite_names_;              // this walk's: actor -> short name (the Board)
    // coop_story_elite.h: the players in the session (1: alone, no session, or no group fights here: the host's option
    // "Multiplayer fights" off, race mode, a Trial), Villains not counted (as Difficulty's), and the host's level.
    // Before Collect.
    void StoryElitePlayers(coop::host::Session* session) {
        unsigned players = 1;
        if (session != nullptr && CoopEnhance::On() && CoopFightCount::GroupFights(CoopRaceMode::InForce(), RogueOn())) {
            session->with_client([&](coop::net::Client& c) {
                players = static_cast<unsigned>(CoopHvSideGame::Heroes(CoopHvSide::Numbers(c.players())));  // (us too)
                return 0;
            });
        }
        story_elite_players_ = players;
        story_elite_level_ = CoopDifficulty::Get().choice.preset;
        story_elite_tells_.clear();
        story_elite_names_.clear();  // (a walk that ended early left its own)
    }
    // The percents of `name` placed with `hash` when it is the area's elite now, else nothing.
    std::optional<u64> StoryElite(std::string_view name, u64 hash) {
        if (!CoopStoryElite::IsElite(name, hash, story_elite_level_, story_elite_players_)) {
            return std::nullopt;
        }
        return CoopStoryElite::Percents(name, hash, CoopDifficulty::Now(), extras_.NoSpot(hash));
    }
    // The flag may still hold another number than 1 (the setter queue was full, or its data was not there in a load):
    // tried again until it is 1, with no session too. Nothing owed: nothing is read.
    void OweFightCount(Core::System& system) {
        if (fight_writer_.Raised() && Ready(system) && main_ != 0) {
            CoopHook::EmulatorMemory memory(system.ApplicationMemory(), main_);
            WriteFightCount(memory, 1);
        }
    }

    // Copies that became ours (a hand-over, the session's end): the Mover lets them go, their own AI goes on.
    // `all`: the session's end, which comes once: none is left for want of room.
    void ReleaseOurs(const std::vector<u64>& ours, bool all = false) {
        if (!release_ || ours.empty()) {
            return;
        }
        std::vector<u64> no_replay;
        std::unordered_map<u64, std::string> rests;
        for (const u64 a : ours) {
            if (std::string rest = sync_.RestAnimationOf(a); !rest.empty()) {
                rests.emplace(a, std::move(rest));
            }
            if (CoopBossNative::TheTable().RunsOwnMoveWhenOurs(a)) {
                no_replay.push_back(a);
            }
        }
        TheMover().Release(ours, no_replay, rests, all);
    }

    // Present thread, after the session's frame. Not connected, or no scene:
    // forgets what it shared.
    void Share(Core::System& system, coop::host::Session* session,
               const std::optional<std::string>& scene, u64 server_now_us) {
        if (rogue_dev_) {
            rogue_frames_.Note(SteadyNowMs());  // Trial of Courage P0: the frame cost check (design N2)
        }
        if (!scene || scene->empty()) {
            extras_loaded_ = true;  // no Link (the `loading` of our status): a load, in a session or not
            rogue_props_loaded_ = true;
            CoopArmCut::TheCutter().Forget();  // NEXT2-353
        }
        if (session == nullptr || !scene || scene->empty() || server_now_us == 0) {
            FightCountEnd(system, session == nullptr);
            if (sharing_) {
                // The Mover's last lists go first: they put the old owner's play over our own AI's for good.
                const bool scene_here = scene && !scene->empty() && Ready(system);
                const std::vector<u64> ours = TheMover().EndWishes(scene_here);
                if (scene_here) {
                    sync_.ListStandingCopies();  // scrub-owner-change-0152: they are our own AI's from here on (before
                                                 // EndSession lets a boss choose again)
                    if (const auto standing = sync_.TakeOursStanding(); release_ && !standing.empty()) {
                        TheMover().ClearLeftovers(standing);
                    }
                    // Every copy is ours now, as at a hand-over (before EndSession: the table still knows them).
                    ReleaseOurs(ours, true);
                    // Row 127: the session ended with our game still in its scene (we left, the server dropped:
                    // the host's game crashed). Our boss copies are no copies any more (Publish({}) below); one
                    // held at life 1 for its owner takes the owner's last life first, through its own Life step,
                    // so the next hit does not kill it (Sync::KeepBossLives; no new network data).
                    std::vector<LifeWrite> keep;
                    sync_.KeepBossLives(self_, keep);
                    // boss-body-life: the copies' Life steps released first (no copies any more), so an unsent hit
                    // of ours that ends one (its death, given once) is never held at 1 by a hold that ends a moment
                    // later. boss-3p G1: each copy made ours as a hand-over to us (its AI goes on, its move starts
                    // over or it chooses again), not dropped with no plan: its brain waited for a move its body
                    // never ran. (Publish({}) again below keeps the ones whose call is still to make.)
                    if (CoopBossNative::Table& bosses = CoopBossNative::TheTable(); bosses.BrainOn()) {
                        // fix-boss-takeover-edges-0145 (1): a sister made ours here gets her lock clear as in a session
                        // (the same consumer and write; the board keeps her entry for it past Publish({}) below).
                        for (const std::uint64_t sister :
                             CoopBossSisters::DeliverLockClears(CoopBrainState::TheTable(), bosses.EndSession())) {
                            LOG_INFO(Core, "coop: boss: sister {:#x} not on our boss brain list (gone or loading): lock "
                                           "flag not cleared at the session's end", sister);
                        }
                        for (const auto& p : bosses.TakeBoardPuts()) {  // (fix-king-dodongo-roll-hits-0152)
                            (void)CoopBrainState::TheTable().PutAfter(p.actor, p.close, p.corner);
                        }
                        for (auto& p : bosses.TakeStartPlays()) {  // (a resumed boss's refused)
                            TheMover().PlayStart(p.actor, std::move(p.command), p.slot, std::move(p.over), p.given_back);
                        }
                    }
                    CoopBrainState::TheTable().EndSession();  // boss-prebattle-0153: a copy Gohma's start step
                    // boss-3p G2: the records our copies prepared for the old owner go back by the game's own sleep
                    // (awake for good they used up the part's records: our own AI found none free and the boss
                    // stopped shooting); one our own AI's Prepare node holds stays for it. (Publish({}) below
                    // keeps the parts until those sleeps are made.)
                    CoopBossShooter::TheTable().EndSession();
                    CoopBossLook::TheTable().EndSession();  // fix-twinrova-beam: our copies' bones let go, their AI aims
                    if (!keep.empty()) {
                        Reader r(system.ApplicationMemory());
                        for (const LifeWrite& w : keep) {
                            WriteLife(system.ApplicationMemory(), r, w);
                        }
                    }
                    GanonHelpersEnd(system);  // (after ReleaseOurs: no copy of his is held any more)
                    for (const std::string& note : sync_.TakeNotes()) {
                        LOG_INFO(Core, "coop: objects: {}", note);
                    }
                }
                sync_.Reset();
                ForgetWolfos();
                ForgetFrees();
                CoopCopyDelay::Instance().Reset();  // build-sync-enemies-0144 P3: the next session learns its own
                CoopBossBones::Reset();
                digest_.Reset();
                world_.Reset();
                ForgetRoomClocks();
                ForgetGold();  // issue 89: the next save's keys are read afresh
                block_retry_.clear();
                ForgetBosses();  // (not connected, or no scene: the title)
                // No owner or copy any more: our game runs every boss of its own again (a copy held at life 1
                // for its owner could not die after a leave or a drop).
                if (CoopBossNative::Table& bosses = CoopBossNative::TheTable(); bosses.BrainOn()) {
                    bosses.Publish({});
                }
                CoopBossOrders::TheTable().Publish({});  // row 222: no owner or copy: our managers decide again
                CoopBossShooter::TheTable().Publish({});  // rows 222, 286: our bosses' AI shoots again
                CoopBossFields::TheTable().Publish({});   // fix-twinrova-field: every shot leaves its own field again
                if (!scene || scene->empty() || !Ready(system)) {
                    CoopBossLook::TheTable().Set({}, SteadyNowMs());  // fix-twinrova-beam: no scene: its bosses are gone
                }
                CoopBrainState::TheTable().Publish({});   // row 149: nothing to hand over
                CoopCctGate::TheTable().Clear();          // design-boss-rally-0151 P-B: no copy is gated
                CoopShooterProbe::TheProbe().Publish({});
                CoopStance::TheStance().Publish({}, SteadyNowMs());  // (design-battle-stance P1: the answer word 0)
                CoopCopyAwake::TheRule().Clear();   // design-enemy-copy-awake-0145 phase 2: nothing held (no session,
                CoopCopyAwake::TheTable().Clear();  // no scene): the far-skip is never refused, its count 0
                TheMover().EndStuns();  // row 344: no copy shows another game's stun look any more
                CoopBossShots::TheTable().Leave();       // no owner or copy: no shot is sent or counted
                sharing_ = false;
            }
            PiecesRestore(system);
            if (!scene || scene->empty()) {
                CoopBossNative::TheTable().DropReleased();  // meg-wipe-0153: a load: a released boss is gone
                CoopBrainState::TheTable().KeepAlone([](u64, std::string_view) { return false; });  // (and one kept alone)
            }
            BroodRestore(system);  // Queen Gohma's larvae: no session, the game's own values
            // (No scene check: SoloWorld does not use it, and a scene the reader cannot name, as in the adult field, must not
            // stop the play-test's world, BSA and ride reads.)
            if (CoopWorldSnapshot::TheStore().Enabled() && Ready(system)) {
                SoloWorld(system);  // the play-test bridge's world list in solo play (off: the one atomic load)
            } else {
                if (CoopWorldSnapshot::TheStore().Enabled()) SoloSay("the game is not ready (process or build id)");
                if (!solo_names_.empty()) {
                solo_names_.clear();
                solo_stamps_.clear();
                }
            }
            if (!scene || scene->empty()) {
                LinkHomeNameless(system);
            }
            if (RogueOn() && session == nullptr) {
                // Trial of Courage P0: the dev command, solo (no session needed). Not in a session waiting for its
                // clock: there the share walk owns the director's enemy list (a rogue-only list would drop its copies).
                RogueSolo(system, scene);
            } else if (session == nullptr) {
                RogueBossIdle();  // design-rogue-bosses B0: no run: nothing listed
                if (std::exchange(rogue_listed_, false) && Ready(system)) {
                    CoopSpawn::TheDirector().SetEnemies(main_, {});  // (a run that ended in a session since)
                }
            }
            if (Ready(system) && share_every_.Due(CoopEvery::NowUs())) {
                // fix-phantom-ride-handover-0152: a copy the session left us in his painting ride (else nothing listed),
                // at the share walk's rate as in a session (a high refresh rate presents more frames)
                WriterGuest guest(system.ApplicationMemory());
                Reader r(system.ApplicationMemory());
                CoopBrainState::TheTable().KeepAlone(  // boss-prebattle-0153
                    [&r](u64 actor, std::string_view name) { return r.Name(actor) == name; });
                painting_ride_.StepAlone(
                    guest, [&r](u64 actor, std::string_view name) { return r.Name(actor) == name; });
                for (const std::string& note : painting_ride_.TakeNotes()) {
                    LOG_INFO(Core, "coop: bosses: {}", note);
                }
            }
            GsSolo(system, TheLocalEvent().load());  // (connecting, or a session's frame with no scene or clock)
            if (session == nullptr) {
                TheRogueBusy().store(rogue_run_.Running() || rogue_listed_, std::memory_order_release);
            }
            if (session == nullptr || server_now_us == 0) {
                DropTestKills();
#ifdef COOP_HOOKSHOT
                test_hits_.Clear();  // fix-owner-hit-not-taken-0144: no session, nothing watched (none left armed)
#endif
            }
            // fix-boss-takeover-edges-0145 (1): a session's end leaves boss calls to make with no session (EndSession's
            // released entries, a sister's lock clear): their lines are said now, not at the next session's start.
            // (Solo from the start: no entries, no lines.)
            for (const std::string& note : CoopBossNative::TheTable().TakeNotes()) {
                LOG_INFO(Core, "coop: bosses: {}", note);
            }
            for (const std::string& note : CoopBrainState::TheTable().TakeNotes()) {
                LOG_INFO(Core, "coop: {}{}", note.starts_with("test ") ? "" : "bosses: ", note);
            }
            return;
        }
        solo_names_.clear();  // (a session walks with its own cache)
        solo_stamps_.clear();
        if (!Ready(system)) {
            return;
        }
        if (*scene != rejoin_scene_) {
            // enemy-sync phase 2: another scene's copies: their first put is exact again (an address reused here is a
            // new actor, not one eased back from a gap).
            rejoin_scene_ = *scene;
            rejoin_.ForgetAll();
        }
#ifdef COOP_HOOKSHOT
        if (*scene != life_scene_) {
            // Another scene's actors: their Life components' slots are free
            // again (a slot is a component's for good otherwise, and 256 of
            // them fill up over a long session). Nothing given there is owed.
            life_scene_ = *scene;
            LifeRefusedEnd("the scene ended");
            CoopActorEvents::TheLifeTable().Clear();
            CoopActorEvents::TheKeptDeaths().Clear();  // (deaths kept past their revive: the scene before's)
            CoopDifficulty::TheKinds().Clear();  // difficulty: the kinds of the scene before
            life_given_.clear();
            test_hits_.Clear();  // fix-owner-hit-not-taken-0144
            CoopCopyAwake::TheTable().Clear();  // design-enemy-copy-awake-0145 phase 2: the scene before's actors
            kept_took_.clear();
            step_hits_.clear();
            boss_hit_ids_.clear();  // (actors of the scene before; an address reused here starts fresh)
            status_probe_.Forget();  // design-enemy-status-looks P0a (the same)
            hit_lives_.clear();
            pvp_life_ = -1;  // (our Link of the scene before)
            pvp_watch_.Reset();
            TheMover().ForgetReplayed();  // its Life components may sit where the old ones were
        }
        ActorEvents(server_now_us);
#endif
        if (test_take_ != 0 && sharing_ && self_ == 2 && take_at_ != 0 &&
            server_now_us >= take_at_) {
            take_at_ = 0;
            coop::protocol::FlagState state;
            state.player_number = 1;
            state.flags.push_back(coop::protocol::FlagEntry(
                coop::protocol::FlagKey::key64_flag(test_take_), coop::protocol::FlagKind::boolean, 1));
            sync_.Receive(state);
            LOG_INFO(Core, "coop: objects: test take {:#x}", test_take_);
        }
        if (drive_ && sharing_) {
            Drive(system, server_now_us);
        }
        if (pose_ && sharing_) {
            Place(system, server_now_us);
        }
        PlatformFrame(system, *scene);  // sync-smoothness P4
        if (!share_every_.Due(CoopEvery::NowUs())) {
            return;
        }
        Reader r(system.ApplicationMemory());
        memory_ = &system.ApplicationMemory();
        std::vector<Seen> seen;
        CoopFrameTop::Here("objects-share-start");  // fix-283: the part that just ran (coop_frame_top.h)
        collect_scene_ = &*scene;  // (fix-title-stuck-quiet-0144: the made count's scene, Collect)
        StoryElitePlayers(session);
        const bool collected = Collect(r, seen);
        collect_scene_ = nullptr;
        if (!collected) {
            return;
        }
        CoopFrameTop::Here("objects-collect-walk");  // fix-283: the part that just ran (coop_frame_top.h)
        if (child_slots_) {
            ChildSlots(r, seen);  // design-child-ids-0142 phase 1: each made child's maker slot
        }
        {  // NEXT2-342: Barinade's arms and jellyfish are named by their item in her holder
            std::vector<CoopArmCut::Part> parts;
            std::vector<u64> bosses;
            for (const Seen& s : seen) {
                if (CoopArmCut::IsHeldPart(s.name)) parts.push_back({s.address, s.name});
                if (s.name == CoopArmCut::kBoss) bosses.push_back(s.address);
            }
            const auto items = CoopArmCut::TheNamer().Want(parts, bosses, SteadyNowMs());
            for (Seen& s : seen) {
                if (const auto it = items.find(s.address); it != items.end()) s.part_item = it->second;
            }
        }
        // Issue 200, row 97: our event's actors become ours (Sync::SetEvent).
        // G1: another player's event here: its bound actors act for it, none is claimed.
        sync_.SetEvent(TheLocalEvent().load(), server_now_us, TheOwnEvent().load());
        // fix-527-boss K2: our room (coop_fairy publishes it), stamped on the same clock as the walk's deletes.
        sync_.SetOurRoom(TheOurRoom().load(), server_now_us);
        const auto owned_now = sync_.Owned();
        if (std::any_of(seen.begin(), seen.end(), [](const Seen& s) { return s.name.starts_with("Enemy_DungeonBoss_"); })) {
            CoopBossDown::NoteSentPlaces(sync_.OtherPlacesHere(server_now_us));
        }
        NoteBosses(seen, owned_now, *scene, player_);
        {  // design-trial-cool-abilities-0152 P1: published for IsAnothersEnemy (the Runner's area condition, any thread)
            std::set<u64> copies = sync_.Copies(server_now_us);
            AnothersEnemies& ae = TheAnothersEnemies();
            std::lock_guard lock(ae.mutex);
            ae.actors = std::move(copies);
        }
        {  // design-battle-stance-per-player-0142 P1 (coop_stance.h): the walk's enemies, whose they are and whether
           // they are on us, for our Link's answer to the game's "in battle" state.
            std::vector<CoopStance::Fight> fights;
            for (const Seen& s : seen) {
                if (s.name.starts_with("Enemy_")) {
                    fights.push_back({s.address, s.name, sync_.Ours(s.address), sync_.OwnerOf(s.address),
                                      sync_.TargetingUs(s.address, server_now_us), IsBossOrPart(s.name)});
                }
            }
            CoopStance::TheStance().Publish(std::move(fights), SteadyNowMs());
        }
        // One look for both: a number never comes without the time of the WELCOME that gave it (SetMadeBase).
        const std::pair<u8, u64> seat = session->with_client([](coop::net::Client& c) {
            return std::pair<u8, u64>{c.player_number(), c.welcome_server_time_us()};
        });
        const u8 self = seat.first;
        if (self == 0) {
            return;
        }
        sync_.SetMadeBase(seat.second);
        {  // build-sync-net-lanes-0144 P3 (coop_enemy_sound.h): the sound users of our shared enemies (their starts go
           // to the others) and of our copies of the others' (the owner's starts are replayed on them).
            std::vector<CoopEnemySound::Ours> ours;
            std::vector<CoopEnemySound::Copy> copies;
            const auto read = [&r](std::uint64_t a, void* o, std::size_t n) { return r.Read(a, o, n); };
            for (const Seen& s : seen) {
                if (!CoopDifficulty::IsEnemy(s.name, false)) continue;
                const auto ours_now = sync_.Ours(s.address);
                const auto id = ours_now ? sync_.IdOf(s.address) : std::nullopt;
                if (!id) continue;  // not shared (no owner yet)
                const u64 user = CoopLinkSound::SoundUserOf(s.address, read);
                if (user == 0) continue;
                if (*ours_now) {
                    ours.push_back({user, *id});
                } else {
                    copies.push_back({*id, s.address, user});
                }
            }
            CoopEnemySound::SetOurs(std::move(ours));
            CoopEnemySound::SetCopies(std::move(copies));
        }
        if (!sharing_) {
            static const bool registered = [] {
                CoopSvc::AddCaller(kMoverCallerOrder,
                                   [](CoopPuppet::Guest& guest, bool after_call,
                                      std::uint64_t result, std::uint64_t now_ms) {
                                       return TheMover().Step(guest, after_call, result, now_ms);
                                   });
                CoopSvc::AddCaller(kCountersCallerOrder,
                                   [](CoopPuppet::Guest& guest, bool after_call,
                                      std::uint64_t result, std::uint64_t) {
                                       return CounterRingStep(guest, after_call, result);
                                   });
                // Native boss sync: the owner's boss verbs put into our copies.
                CoopSvc::AddCaller(CoopBossNative::Table::kCallerOrder,
                                   [](CoopPuppet::Guest& guest, bool after_call,
                                      std::uint64_t result, std::uint64_t) {
                                       return CoopBossNative::TheTable().Step(guest, after_call, result,
                                                                              TheBossMain().load());
                                   });
                CoopSvc::AddCaller(CoopCallerOrders::kBossTail,
                                   [](CoopPuppet::Guest& guest, bool after_call, std::uint64_t result, std::uint64_t) {
                                       return CoopBossTail::Frame(guest, after_call, result, TheBossMain().load());
                                   });
                CoopSvc::AddCaller(CoopCallerOrders::kHorseLives,
                                   [](CoopPuppet::Guest& guest, bool after_call, std::uint64_t,
                                      std::uint64_t) -> std::optional<CoopPuppet::Call> {
                                       if (!after_call) PublishHorseLives(guest);
                                       return std::nullopt;
                                   });
                // design-boss-target-steer-0142, A261: who our bosses and enemies go at, in every session. It was
                // asked inside the _Pvp shield caller, which waits for a first _Pvp body: with PvP never on, no
                // boss was steered and no enemy at a dead player's body got a new target.
                CoopSvc::AddCaller(CoopCallerOrders::kBossAim,
                                   [](CoopPuppet::Guest& guest, bool after_call, std::uint64_t result,
                                      std::uint64_t) -> std::optional<CoopPuppet::Call> {
                                       if (after_call) {  // one call a frame
                                           CoopBoss::AimCallDone(result);
                                           return std::nullopt;
                                       }
                                       static bool said = false;
                                       if (!std::exchange(said, true)) {
                                           LOG_INFO(Core, "coop: boss aim: runs every frame from here on");
                                       }
                                       return CoopBoss::AimFrame(guest, TheBossMain().load());
                                   });
                // Row 149: a boss made ours takes its old owner's blackboard move state (coop_brain_state.h).
                CoopSvc::AddCaller(CoopBrainState::Table::kCallerOrder,
                                   [](CoopPuppet::Guest& guest, bool after_call,
                                      std::uint64_t result, std::uint64_t) {
                                       return CoopBrainState::TheTable().Step(guest, after_call, result,
                                                                             TheBossMain().load());
                                   });
                // Row 222: the owner's battle manager orders put into our copies (coop_boss_orders.h).
                CoopSvc::AddCaller(CoopBossOrders::Table::kCallerOrder,
                                   [](CoopPuppet::Guest& guest, bool after_call,
                                      std::uint64_t result, std::uint64_t) {
                                       return CoopBossOrders::TheTable().Step(guest, after_call, result,
                                                                              TheBossMain().load());
                                   });
                // Rows 222, 286: the owner's boss shots made on our copies (coop_boss_shooter_table.h).
                CoopSvc::AddCaller(CoopBossShooter::Table::kCallerOrder,
                                   [](CoopPuppet::Guest& guest, bool after_call,
                                      std::uint64_t result, std::uint64_t now_ms) {
                                       return CoopBossShooter::TheTable().Step(guest, after_call, result,
                                                                               TheBossMain().load(), now_ms);
                                   });
                // fix-twinrova-field: the fields the owners' shots left, by our copies' shots (coop_boss_fields.h).
                CoopSvc::AddCaller(CoopBossFields::Table::kCallerOrder,
                                   [](CoopPuppet::Guest& guest, bool after_call,
                                      std::uint64_t result, std::uint64_t now_ms) {
                                       return CoopBossFields::TheTable().Step(
                                           guest, after_call, result, TheBossMain().load(), now_ms,
                                           [](std::uint64_t part, std::uint32_t key, std::int32_t index) {
                                               return CoopBossShooter::TheTable().LocalRecord(part, key, index);
                                           },
                                           // Alive()'s reads; asleep too: a shot that hit may sleep with its
                                           // field still on the floor.
                                           [&guest](std::uint64_t a) {
                                               u32 state = 0;
                                               u64 owner = 0, vtable = 0;
                                               return a != 0 && guest.Read(a + kActorState, &state, 4) &&
                                                      (state == kStateAlive || state == kStateAsleep) &&
                                                      guest.Read(a + kActorNode + kNodeOwner, &owner, 8) &&
                                                      owner == a && guest.Read(a, &vtable, 8) &&
                                                      vtable == TheBossMain().load() + kActorVtable;
                                           });
                                   });
                // twinrova-beam-both: the others' Mirror Shield beams (coop_shield_shots.h).
                CoopSvc::AddCaller(CoopShieldShots::Shields::kCallerOrder,
                                   [](CoopPuppet::Guest& guest, bool after_call,
                                      std::uint64_t result, std::uint64_t now_ms) {
                                       std::vector<CoopShieldShots::Wearer> others;
                                       const auto& director = CoopPuppet::TheDirector();
                                       for (std::uint8_t n = 1; !after_call && n <= coop::protocol::kMaxPlayers; ++n) {
                                           std::uint64_t body = director.LiveSeenActor(n);
                                           if (body == 0) {
                                               body = director.LivePvpActor(n);
                                           }
                                           if (body != 0) {
                                               others.push_back({n, body});
                                           }
                                       }
                                       return CoopShieldShots::TheShields().Step(
                                           guest, after_call, result, TheBossMain().load(), now_ms,
                                           OurLinkActor().value_or(0), others);
                                   });
                // design-boss-owner-model-0144 P2: boss copies held unhittable with their owner's (coop_boss_guard.h).
                CoopSvc::AddCaller(CoopBossGuard::Table::kCallerOrder,
                                   [](CoopPuppet::Guest& guest, bool after_call,
                                      std::uint64_t result, std::uint64_t) {
                                       return CoopBossGuard::TheTable().Step(guest, after_call, result,
                                                                             TheBossMain().load());
                                   });
                // fix-twinrova-beam: boss copies' bones turned where their owner's are (coop_boss_look.h).
                CoopSvc::AddCaller(CoopBossLook::Table::kCallerOrder,
                                   [](CoopPuppet::Guest& guest, bool after_call,
                                      std::uint64_t result, std::uint64_t now_ms) {
                                       return CoopBossLook::TheTable().Step(guest, after_call, result,
                                                                            TheBossMain().load(), now_ms);
                                   });
                // Twinrova hand-over: our bullets' wakes, read only (coop_boss_shots.h).
                CoopSvc::AddCaller(CoopBossShots::Table::kCallerOrder,
                                   [](CoopPuppet::Guest& guest, bool after_call,
                                      std::uint64_t result, std::uint64_t) {
                                       return CoopBossShots::TheTable().Step(guest, after_call, result,
                                                                             TheBossMain().load(),
                                                                             CoopEvery::NowUs());
                                   });
                CoopSvc::AddCaller(kGrassCallerOrder,
                                   [](CoopPuppet::Guest& guest, bool after_call,
                                      std::uint64_t result, std::uint64_t now_ms) {
                                       return TheGrass().Step(guest, after_call, result, now_ms);
                                   });
                // jabu-lifts (#65): another player on our lift: its RideOnPlayer through the game's set-bool.
                CoopSvc::AddCaller(kLiftRideCallerOrder,
                                   [](CoopPuppet::Guest& guest, bool after_call, std::uint64_t result,
                                      std::uint64_t now_ms) {
                                       return CoopLiftRide::TheRider().Step(guest, after_call, result, now_ms);
                                   });
                // Row 419: no gravity 0, no speed 0, no puts on our Link (rows 385/406/410/412 removed): the carrier
                // copy's Lifter holds and throws it (ThirdHoldCall). This step only keeps our Link's Liftable gated.
                CoopSvc::AddCaller(CoopCallerOrders::kLiftHeldStill,
                                   [](CoopPuppet::Guest& guest, bool after_call, std::uint64_t,
                                      std::uint64_t) -> std::optional<CoopPuppet::Call> {
                                       if (!after_call) LiftGateStep(guest);
                                       return std::nullopt;
                                   });
                // carry-held-grav: while the carrier copy's Lifter holds our Link, its gravity scale is 0 (the game's
                // own SetGravityScale), 1 the frame the hold ends (CoopLiftPlayer::HeldGravity).
                CoopSvc::AddCaller(CoopCallerOrders::kHeldGravity,
                                   [](CoopPuppet::Guest& guest, bool after_call, std::uint64_t,
                                      std::uint64_t) -> std::optional<CoopPuppet::Call> {
                                       return HeldGravityCaller(guest, after_call);
                                   });
                // A289: a lifted player's bodies touch nothing while held, so its carrier passes a door.
                CoopSvc::AddCaller(CoopCallerOrders::kHeldBodies,
                                   [](CoopPuppet::Guest& guest, bool after_call, std::uint64_t,
                                      std::uint64_t) -> std::optional<CoopPuppet::Call> {
                                       return HeldBodiesCaller(guest, after_call);
                                   });
                // fix-carry-hookshot-pull: while carried with the hookshot out, the hook's state by the game's own
                // query (CoopLiftPlayer::hook_state); the lift frame frees the carry when the hook pulls our Link.
                CoopSvc::AddCaller(CoopCallerOrders::kHookState,
                                   [](CoopPuppet::Guest& guest, bool after_call, std::uint64_t result,
                                      std::uint64_t) -> std::optional<CoopPuppet::Call> {
                                       return HookStateCaller(guest, after_call, result);
                                   });
                // ai-switches: another player on our step switch: its contact bool through the game's set-bool.
                CoopSvc::AddCaller(CoopCallerOrders::kSwitchStand,
                                   [](CoopPuppet::Guest& guest, bool after_call, std::uint64_t result,
                                      std::uint64_t now_ms) {
                                       return CoopLiftRide::TheStander().Step(guest, after_call, result, now_ms);
                                   });
                // room-objects: another player's timed switch is on: ours held on through the game's set-bool.
                CoopSvc::AddCaller(kSwitchShareCallerOrder,
                                   [](CoopPuppet::Guest& guest, bool after_call, std::uint64_t result,
                                      std::uint64_t now_ms) {
                                       return CoopSwitchShare::TheSetter().Step(guest, after_call, result, now_ms);
                                   });
                // sync-holes p6: another player's torch is held on ours: it burns too, by the game's own ignite.
                CoopSvc::AddCaller(CoopCallerOrders::kTorchFlame,
                                   [](CoopPuppet::Guest& guest, bool after_call, std::uint64_t result,
                                      std::uint64_t now_ms) {
                                       return CoopTorchFlame::TheFlame().Step(guest, after_call, result, now_ms);
                                   });
                // timed-torch-seen: another player's torch that ours may not hold: its flame as a picture.
                CoopSvc::AddCaller(CoopCallerOrders::kTorchLook,
                                   [](CoopPuppet::Guest& guest, bool after_call, std::uint64_t result,
                                      std::uint64_t now_ms) {
                                       return CoopTorchLook::TheLook().Step(guest, after_call, result, now_ms);
                                   });
                // switch-look: another player's pressed switch looks pressed here, by its own AI.
                CoopSvc::AddCaller(CoopCallerOrders::kSwitchLook,
                                   [](CoopPuppet::Guest& guest, bool after_call, std::uint64_t result,
                                      std::uint64_t now_ms) {
                                       return CoopSwitchLook::TheLooker().Step(guest, after_call, result, now_ms);
                                   });
                // Issue 177: an obstacle another player ended is asked for its own end here.
                CoopSvc::AddCaller(CoopCallerOrders::kObstacleEnd,
                                   [](CoopPuppet::Guest& guest, bool after_call, std::uint64_t result,
                                      std::uint64_t now_ms) {
                                       return CoopObstacleEnd::TheEnder().Step(guest, after_call, result, now_ms);
                                   });
                // time-block-live: a loaded Song of Time sign another player's song switched, switched here.
                CoopSvc::AddCaller(CoopCallerOrders::kTimeBlock,
                                   [](CoopPuppet::Guest& guest, bool after_call, std::uint64_t result,
                                      std::uint64_t now_ms) {
                                       return CoopTimeBlock::TheSwitcher().Step(guest, after_call, result, now_ms);
                                   });
                // NEXT2-215: Barinade's arm cut before we came is cut on our copy by her own cut.
                CoopSvc::AddCaller(CoopCallerOrders::kArmCut,
                                   [](CoopPuppet::Guest& guest, bool after_call, std::uint64_t result,
                                      std::uint64_t now_ms) {
                                       return CoopArmCut::TheCutter().Step(guest, after_call, result, now_ms);
                                   });
                CoopSvc::AddCaller(CoopCallerOrders::kPartItems,
                                   [](CoopPuppet::Guest& guest, bool after_call, std::uint64_t result,
                                      std::uint64_t now_ms) {
                                       return CoopArmCut::TheNamer().Step(guest, after_call, result, now_ms);
                                   });
                // Issue 149: another player's hit on a Scrub Brother, given to our manager.
                CoopSvc::AddCaller(kScrubsCallerOrder,
                                   [](CoopPuppet::Guest& guest, bool after_call, std::uint64_t result,
                                      std::uint64_t) -> std::optional<CoopPuppet::Call> {
                                       ScrubsBox& box = TheScrubs();
                                       std::lock_guard lock(box.mutex);
                                       if (box.main == 0) {
                                           return std::nullopt;
                                       }
                                       auto call = box.puzzle.Step(guest, after_call, result, box.main,
                                                                   CoopEvery::NowUs());
                                       for (const auto& line : box.puzzle.TakeNotes()) {
                                           LOG_INFO(Core, "coop: {}", line);
                                       }
                                       for (const std::uint64_t actor : box.puzzle.TakeGiven()) {
                                           CoopBossNative::TheTable().NoteGivenHit(actor);
                                       }
                                       return call;
                                   });
                return true;
            }();
            (void)registered;
            CoopSpawn::UseDirector();  // makes the rolled enemies another game decided
            sync_.SetHurt(hurt_);
            sync_.SetMostFollow(most_follow_);  // design-copy-most-life-0142 P1: LICHII_COOP_MOST_FOLLOW=0 turns it off
            sync_.SetWake(wake_);  // issue 132: LICHII_COOP_OBJECTS_WAKE=0 turns it off
            // A projectile copy's blast here is not our hit (docs/objects.md, "Projectiles").
            sync_.SetBlastNear([](const coop::protocol::Vec3& at, std::uint64_t now) {
                return CoopProjectiles::TheBlasts().Near(at, now);
            });
            sync_.SetShotHitNear([](const coop::protocol::Vec3& at, std::uint64_t now) {
                return CoopProjectiles::TheShotHits().Near(at, now);
            });
            take_at_ = server_now_us + 3'000'000;
            LOG_INFO(Core, "coop: objects: share on, poses {}, hurt {}", pose_ ? "on" : "off",
                     hurt_ ? "through the game" : "written as life");
        }
        self_ = self;
        sharing_ = true;
        std::vector<coop::protocol::Message> send;
        std::vector<LifeWrite> writes;
        {
            // design-copy-giveup-retry-0141 phase 2: the rolled copies (Creates: key | kEnemyKey, below) the director
            // still makes; not the extra, horde or token keys (their bits 60-62).
            // fix-dead-copy-made-again-0152: read before Live() below: a copy the game hands over between the two reads
            // is then in both, never in neither (it was taken for a new actor of our own).
            std::set<std::uint64_t> being_made;
            std::set<std::uint64_t> queued;
            for (const auto& [key, making] : CoopSpawn::TheDirector().CreateStates()) {
                using M = CoopSpawn::Director::Making;
                if ((key >> 60) == (kEnemyKey >> 60) && !IsRogueEnemyKey(key) &&
                    (making == M::asking || making == M::loading || making == M::retrying ||
                     making == M::queued)) {  // (fix-hv-spirit-415-0141: not asked yet is still being made)
                    being_made.insert(key & ~kEnemyKey);
                    if (making == M::queued) {
                        queued.insert(key & ~kEnemyKey);
                    }
                }
            }
            sync_.SetBeingMade(std::move(being_made), std::move(queued));
        }
        {
            std::map<std::uint64_t, std::uint64_t> live;
            for (const auto& [key, actor] : CoopSpawn::TheDirector().Live()) {
                if ((key & kEnemyKey) != 0 && !IsRogueEnemyKey(key)) {
                    live[key & ~kEnemyKey] = actor;
                }
            }
            sync_.Bind(live);
        }
#ifdef COOP_HOOKSHOT
        StepHits(server_now_us);
#endif
        share_now_us_ = server_now_us;
        {
            std::lock_guard lock(g_unready_mutex);
            sync_.SetUnready(g_unready);
            sync_.SetUnreadyActors(CoopBossNative::TheTable().CopiesInOwnEvent());
            const std::uint64_t starter_now = CoopEvery::NowUs();
            sync_.SetStarter(starter_now >= g_starter_at && starter_now - g_starter_at < kStarterFreshUs
                                 ? g_starter
                                 : std::vector<std::string>{});
            sync_.SetTakesTurns(CoopBossNative::TheTable().TurnsOn());
            sync_.SetTakeoverPlace(CoopBossNative::TheTable().TakeoverWatchOn());  // design-boss-owner-model-0144 P1c
            sync_.SetMirrorBoss(CoopBossNative::TheTable().MirrorOn());  // design-150-darklink-mirror-0141
            sync_.SetSharesOrders(CoopBossOrders::TheTable().On());  // row 222: option A, else C's flag
            sync_.SetDying(g_dying, g_dying_told);
        }
        sync_.SetAwayHeld(AwayHeld(r));  // sweep-fix-b2: actors off the list our game still holds keep their owner
        sync_.SetChildSlots(child_slots_);  // design-child-ids-0142 P1 kill switch (LICHII_COOP_CHILD_SLOTS=0)
        {  // design-cool-abilities-owner-request-0152: our area abilities' asks, sent by this Tick
            std::vector<AreaAsk> asks;
            {
                AreaAsks& a = TheAreaAsks();
                std::lock_guard lock(a.mutex);
                asks.swap(a.asks);
            }
            for (const AreaAsk& ask : asks) {
                if (SteadyNowMs() - ask.at_ms <= kAreaAskKeepMs && !sync_.SendAreaCond(ask.address, ask.type)) {
                    LOG_INFO(Core, "coop: rogue: area cond {} on {:#x} not asked: the enemy left the share since",
                             ask.type, ask.address);
                }
            }
        }
        CoopFrameTop::Here("objects-sync-prep");  // fix-onframe-map-key-0144: a throw in Tick names its step
        sync_.SetInSight([link = player_, camera = CoopCamera::Now()](const coop::protocol::Vec3& at) {
            // Seen, or near enough to be heard and turned to: the reach a falling piece is shared over.
            if (link && std::hypot((*link)[0] - at[0], (*link)[1] - at[1], (*link)[2] - at[2]) <=
                            CoopObstacleEnd::kInSightM) {
                return true;
            }
            return camera && CoopCopyAwake::InView(camera->clip_from_world, at);
        });
        {
            // design-boss-weak-points-0153: our own King Dodongo inhaling (for the spawn walk's bomb take), and the other
            // players' shots that ended since the last walk, for our own bosses to judge.
            std::optional<CoopWeakPoint::Mouth> mouth;
            for (const auto& s : seen) {
                if (CoopWeakPoint::EatsBombs(s.name) && s.animation && CoopWeakPoint::Inhales(s.animation->name) &&
                    s.rotation && sync_.Ours(s.address).value_or(false) && (!s.life || s.life->life > 0)) {
                    const auto& m = *s.rotation;  // (rows of 3: he faces along the third column)
                    mouth = CoopWeakPoint::Mouth{s.position, {m[2], m[5], m[8]}};
                }
            }
            CoopWeakPoint::TheMouth().Note(mouth, CoopEvery::NowUs());
            static const bool judge = [] {
                const bool on = CoopWeakPoint::KeyOn(std::getenv("LICHII_COOP_BOSS_SHOT_JUDGE"));
                LOG_INFO(Core, "coop: objects: another player's shot at our boss's weak point: {}",
                         on ? "judged by our game" : "left to its DAMAGE (LICHII_COOP_BOSS_SHOT_JUDGE=0)");
                return on;
            }();
            auto ends = CoopWeakPoint::TheShotEnds().Take();
            sync_.SetShotEnds(judge ? std::move(ends) : std::vector<CoopWeakPoint::ShotEnd>{});
        }
        sync_.SetHolder(HolderOf(r, seen));
        sync_.SetMinionsWaiting(BroodWaiting(seen));
        sync_.Tick(*scene, self, server_now_us, seen, send, writes);
        BossBones(seen, server_now_us, send);
        if (const auto standing = sync_.TakeOursStanding(); release_ && !standing.empty()) {
            TheMover().ClearLeftovers(standing);  // scrub-owner-change-0152: before bosses.Publish below
        }
        CoopObstacleEnd::TheEnder().Want(obstacle_end_on_ ? sync_.EndAsks(server_now_us)
                                                          : std::vector<CoopObstacleEnd::Ask>{},
                                         main_, SteadyNowMs());
        for (const std::string& note : CoopObstacleEnd::TheEnder().TakeNotes()) {
            LOG_INFO(Core, "coop: objects: {}", note);
        }
        TimeBlocks(system);
        world_.SetEnding(sync_.Endings());
        CoopFrameTop::Here("objects-sync-tick");
        FightCount(system, session, *scene, self, server_now_us, seen);
        {
            // bsc-watch (design-boss-sync-complete phase 1): this walk's bosses for coop_boss_game's watch.
            // The watch measures how long a difference lasts: our steady clock, never the server estimate (it steps
            // back when a better clock sample arrives, or with a new session).
            BossWatchWalk walk{CoopEvery::NowUs(), sync_.BossWatchReads(server_now_us),
                               sync_.BossHelperReads(server_now_us)};
            std::lock_guard lock(g_watch_mutex);
            g_watch = std::move(walk);
        }
        {
            EntryCounts counts = sync_.Entries();  // fix-527-boss phase 1: for coop_boss_game's entry line
            counts.listed = sync_.EnemiesListed();
            std::tie(counts.boss_listed, counts.boss_dead) = sync_.BossListed();  // fix-528 phase 1
            PublishEntryCounts(counts);
        }
        // Sync digest (coop_digest.h): what we hold of each shared object, every 2 s of server time, for
        // tools/autotest/compare_digest.py to compare with the other games' logs. The entries are built only
        // when a beat is due, not every frame.
        if (digest_.Due(server_now_us)) {
            std::vector<CoopDigest::Entry> entries = sync_.DigestEntries();
            if (main_ != 0) {
                // Row 223: the key items this game holds, one entry of its own (every game has it in every scene): per
                // group the held flags as a mask, so compare_digest.py names a game that lacks a song or a medallion.
                CoopHook::EmulatorMemory memory(system.ApplicationMemory(), main_);
                coop::host::GameFlags flags(memory);
                const coop::host::KeyItemTally t = coop::host::key_item_tally(
                    [&flags](std::uint32_t hash) { return flags.get_bool(hash).value_or(false); });
                CoopDigest::Entry e{coop::protocol::ObjectId{coop::protocol::ObjectKind::placed, 0, CoopDigest::kKeyItemsId}, {}};
                e.fields.emplace_back("name", "key_items");
                char buf[24];
                for (const coop::host::TallyGroup g : {coop::host::TallyGroup::songs, coop::host::TallyGroup::medallions,
                                                       coop::host::TallyGroup::stones, coop::host::TallyGroup::dungeon_items}) {
                    std::snprintf(buf, sizeof buf, "%llx", static_cast<unsigned long long>(t.at(g).mask));
                    std::string key(coop::host::tally_group_label(g));
                    for (char& c : key) c = c == ' ' ? '_' : static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
                    e.fields.emplace_back("items." + key, buf);
                }
                entries.push_back(std::move(e));
            }
            for (const std::string& line : digest_.Take(server_now_us, *scene, self, entries)) {
                LOG_INFO(Core, "{}", line);
            }
        }
        if (const auto scream = sync_.ScreamKindSeen()) {
            CoopFormCopiesGame::LearnScreamKind(*scream);  // fix-owner5c-u9: a Foe copy's scream gives our Link this hit
        }
        for (const CoopObjects::Sync::LinkStrike& k : sync_.TakeLinkStrikes()) {
            // Row 230: another game's Redead or Gibdo froze its owner's Link with our Link in its reach: ours takes
            // that scream's hit, no life (its game's SleepParalysis reaction).
            CoopObjects::HurtOurLinkNative(0, k.at, k.from, k.kind);
            scream_look_us_ = CoopEvery::NowUs() + kScreamLookUs;
        }
        if (scream_look_us_ != 0 && CoopEvery::NowUs() >= scream_look_us_) {
            // Row 230: whether the game took the shared scream: our Link's own reaction (its AS node, 'Paralysis'
            // when frozen, as the owner's Link plays it), once, 0.5 s after the hit was asked.
            scream_look_us_ = 0;
            const u64 link = TheLinkActor().load();
            const auto anim = link != 0 ? Animation(r, link) : std::nullopt;
            LOG_INFO(Core, "coop: objects: scream: our Link plays '{}' 0.5 s after the shared scream's hit",
                     anim ? anim->name : std::string("?"));
        }
        if (main_ != 0) {
            // Row 233: a shared flag that gates dungeon pieces changed: which of them our game has now (the probe).
            if (*scene != presence_scene_) {
                presence_scene_ = *scene;
                presence_.Reset();
            }
            CoopHook::EmulatorMemory memory(system.ApplicationMemory(), main_);
            coop::host::GameFlags flags(memory);
            const auto lines = presence_.Step(
                CoopEvery::NowUs(), [&flags](std::uint32_t hash) { return flags.get_bool(hash); },
                [this](std::string_view name) {
                    std::size_t n = 0;
                    for (const auto& [a, known] : names_) n += known.first == name ? 1 : 0;
                    return n;
                });
            for (const std::string& line : lines) {
                LOG_INFO(Core, "coop: objects: {}", line);
            }
        }
        // A Gold Skulltula whose key this save already holds is not made again
        // (issue 89, 2026-11-16). The game reads a placement's key once, when
        // the scene's actors are made, and never looks again, so a key that
        // came in from another game after the scene loaded does not take the
        // actor away (docs/items.md, "the loaded Skulltula stays"): the
        // Skulltula stayed on the wall, and in a game that never saw the other
        // player it came back after every reload. The keys are fed to the same
        // "taken elsewhere" path a pickup takes, so an actor the game made for
        // an already-true key is deleted as the next walk sees it, whatever
        // wrote the key. Once a scene, after the scene's first Tick (that Tick
        // resets the sync, which would drop takes queued before it).
        if (main_ == 0) {
            // (no game: nothing to read)
        } else if (*scene != keys_scene_) {
            keys_scene_ = *scene;
            CoopHook::EmulatorMemory memory(system.ApplicationMemory(), main_);
            coop::host::GameFlags flags(memory);
            std::size_t took = 0;
            gold_taken_.clear();
            gold_baseline_scene_ = *scene;
            gold_baseline_tokens_ = flags.get_int(coop::host::kGoldTokenCount).value_or(0);
            for (const std::uint64_t key : coop::host::gold_skulltula_keys()) {
                // A placement is its key and its twin (gold_skulltula_twin, docs/items.md).
                const std::uint64_t twin = coop::host::gold_skulltula_twin(key);
                if (flags.get_key64(key).value_or(false) || flags.get_key64(twin).value_or(false)) {
                    sync_.Take(key);
                    sync_.Take(twin);
                    world_.TakenKey(key);
                    gold_taken_.insert(key);
                    ++took;
                }
            }
            if (took != 0) {
                LOG_INFO(Core, "coop: objects: {} Gold Skulltulas this save has taken are left out of {}",
                         took, *scene);
            }
        } else if (gold_baseline_scene_ == *scene && gold_sweep_.Due(CoopEvery::NowUs())) {
            // The token count rose since the last look here: this game took a
            // token (a token made and taken between two walks never crossed our
            // walk, so no break was sent for it — issue 89, 2026-11-17). Only
            // then are the 100 keys read: one binary search each.
            //
            // Twice a second, not every two frames: one Int read is cheap but a
            // walk runs 500 times a second, and this must cost nothing on a slow
            // frame (it was every two frames, and a frame-rate complaint
            // followed). A token taken is noticed within half a second.
            CoopHook::EmulatorMemory memory(system.ApplicationMemory(), main_);
            coop::host::GameFlags flags(memory);
            const std::int32_t now_tokens = flags.get_int(coop::host::kGoldTokenCount).value_or(0);
            if (now_tokens > gold_baseline_tokens_) {
                std::vector<std::uint64_t> fresh;
                for (const std::uint64_t key : coop::host::gold_skulltula_keys()) {
                    if (gold_taken_.contains(key)) {
                        continue;
                    }
                    if (flags.get_key64(key).value_or(false) ||
                        flags.get_key64(coop::host::gold_skulltula_twin(key)).value_or(false)) {
                        fresh.push_back(key);
                    }
                }
                for (const std::uint64_t key : fresh) {
                    gold_taken_.insert(key);
                    world_.TakenKey(key);
                    // skulltula-0118: taken here, so no copy of it stays or is made
                    // here either, and our own one leaving is its death for all.
                    sync_.Take(key);  // (#308: its twin too, as a take from another game's flag does: an
                    sync_.Take(coop::host::gold_skulltula_twin(key));  // announcement made a copy; both name it)
                    char hex[24];
                    std::snprintf(hex, sizeof hex, "%016llx", static_cast<unsigned long long>(key));
                    LOG_INFO(Core, "coop: objects: Gold Skulltula {} is taken in this save: its token goes",
                             hex);
                }
            }
            // The last count, not the highest (review of #257): after a
            // give-back (40 -> 41 -> 40) a next real take to 41 is a rise
            // again; keeping the highest would miss it.
            gold_baseline_tokens_ = now_tokens;
        }
        if (const unsigned twice = sync_.ChestsOpenedTwice(); twice != chests_twice_seen_) {
            // Issue 195: a chest shown open that our Link opened again; the
            // flag watcher takes back its content's count (TakeChestsOpenedTwice).
            if (twice > chests_twice_seen_) {
                TheChestsOpenedTwice() += twice - chests_twice_seen_;
            }
            chests_twice_seen_ = twice;
        }
        {
            // Enemy shots (coop_enemy_shots.h): which game's enemy fired one.
            std::vector<CoopEnemyShots::Shooter> shooters;
            for (const Seen& s : seen) {
                if (s.name.starts_with("Enemy_")) {
                    const auto owner = sync_.OwnerOf(s.address);
                    shooters.push_back({s.name, s.position,
                                        !owner || *owner == 0 ? CoopEnemyShots::Owner::unknown
                                        : *owner == self      ? CoopEnemyShots::Owner::ours
                                                              : CoopEnemyShots::Owner::theirs,
                                        s.address});
                }
            }
            CoopEnemyShots::NoteShooters(std::move(shooters), server_now_us);
            // fix-dmt-rocks-0144 (issue 84): the trail's rolling rocks have one maker, the lowest player number on
            // the trail (coop_enemy_shots.h IsTrailRock); its game's rocks are shown in every game there.
            const bool trail = scene && CoopEnemyShots::IsRockScene(*scene) && CoopEnemyShots::RocksOn();
            const u8 rock_owner = trail ? sync_.SceneDecider(self, server_now_us) : u8{0};
            CoopEnemyShots::NoteRockOwner(self, rock_owner, server_now_us);
            if (trail && rock_owner != rock_owner_logged_) {
                LOG_INFO(Core, "coop: spawn: trail rocks: P{}'s ({}): {}", rock_owner,
                         rock_owner == self ? "ours" : "another player's",
                         rock_owner == self ? "our spawners' rocks are sent" : "our spawners held, theirs shown");
            }
            rock_owner_logged_ = rock_owner;
        }
        if (CoopBossNative::Table& bosses = CoopBossNative::TheTable(); bosses.BrainOn()) {
            bosses.SetRequestsReader(&RequestsText);  // build-enemy-copy-awake-p2-0145: the present line's requests
            // Native boss sync (coop_boss_native.h): which bosses are
            // ours (our game runs them and sends their verbs) and which are
            // copies (they take the owner's verbs, put in by its caller).
            std::vector<CoopBossNative::Boss> list;
            // Row 149: a boss part (King Dodongo's roll centre, Bongo Bongo's hands, ...) is run by its root's
            // owner from its first frame, not by the server's owner of the part until the group link has moved
            // it (a roll centre is made anew for each roll: its first owner was whichever game listed it first).
            // SH5: never an own_owner part (Morpha's tentacles): BossPartRoot gives none, the server's owner holds.
            std::vector<std::string_view> names;
            std::vector<coop::protocol::Vec3> places;
            for (const Seen& s : seen) {
                names.push_back(s.name);
                places.push_back(s.position);
            }
            const std::vector<std::pair<std::uint64_t, std::string>> boss_shows = sync_.BossOwnerAnimations();
            for (const Seen& s : seen) {
                if (s.bsa_component == 0) {
                    continue;
                }
                std::optional<u8> owner = sync_.OwnerOf(s.address);
                if (const auto root = BossPartRoot(s.name, s.position, names, places)) {
                    if (const auto root_owner = sync_.OwnerOf(seen[*root].address); root_owner && *root_owner != 0) {
                        owner = root_owner;
                    }
                }
                if (owner && *owner != 0 && *owner != self &&
                    (sync_.GoneWithoutDeath(s.address) ||
                     (sync_.OwnerSaysDead(s.address) && sync_.GoesWithoutDeath(s.address, share_now_us_)))) {
                    continue;  // report 200: its owner killed our copy of their encounter: no death run here, it goes
                }
                if (owner && *owner != 0) {
                    const bool owner_dead = sync_.OwnerSaysDead(s.address);
                    const bool plain = !IsBossOrPart(s.name);  // (a plain enemy on the brain path: OnBrainPath)
                    const std::optional<std::int32_t> life =
                        s.life ? std::optional<std::int32_t>(s.life->life) : std::nullopt;
                    CoopBossNative::Boss b{s.address, s.bsa_component,
                                           *owner == self ? CoopBossNative::Role::owner : CoopBossNative::Role::copy,
                                           s.name, *owner, s.life_component, owner_dead, plain,
                                           CoopBossNative::PlainDeath(life, owner_dead),  // (every body)
                                           s.animation ? s.animation->name : std::string{}, life,
                                           s.position, s.attacking, s.own_attack};
                    if (*owner != self) {
                        const auto shows = std::find_if(boss_shows.begin(), boss_shows.end(),
                                                        [&s](const auto& a) { return a.first == s.address; });
                        if (shows != boss_shows.end()) {
                            b.owner_animation = shows->second;  // (fix-king-dodongo-roll-hits-0152: RollIsDone)
                        }
                        // build-enemy-copy-asleep-0145: whether our game updates the copy (its actor state), and how
                        // far it is from our Link: one asleep is asked nothing until it wakes (Table::StepOne).
                        b.actor_state = r.Get<u32>(s.address + kActorState);
                        // build-enemy-copy-awake-p0a-0145 (design-enemy-copy-awake-0145 phase 0a): why the game
                        // sleeps it, for the asleep line (read only): its reason mask, range bits, its placement's
                        // flags and group object. p0c: read for every copy (an awake one's give-up line names its
                        // gate), with the whole +0x30 word; p2: and the LOD flags ([[+0x270]+0xb0]+0xc4, ReadSleep;
                        // the request tree is read by the line itself, RequestsText).
                        b.sleep = CoopBossNative::ReadSleep(
                            s.address, [&](u64 a) { return r.Get<u32>(a); }, [&](u64 a) { return r.Get<u64>(a); });
                        // fix-enemy-verb233-cause-0153: by its request mask too (a far model: present, not updated).
                        b.awake = CoopBossNative::CopyAwake(b.actor_state, b.sleep.request_mask, !plain);
                        if (player_) {
                            b.apart = Apart(*player_, s.position);
                        }
                    }
                    if (const auto throne = sync_.ThronePartnerDead(s.address)) {  // design-boss-softlocks-0144 P3
                        b.throne_partner_dead = true;
                        b.throne_partner_found = throne->found;
                        b.throne_partner_life = throne->life;
                    }
                    list.push_back(std::move(b));
                }
            }
            // build-enemy-copy-awake-p0a-0145 (design-enemy-copy-awake-0145 phase 0a): another player's form body (its
            // Foe copy here) is no table entry: asleep in our game, it gets the same why-asleep words, once per kind
            // (read only; solo has no Foe copy, so nothing is read).
            for (const Seen& s : seen) {
                const std::optional<u8> foe = CoopFormCopiesGame::FoeCopyOf(s.address);
                if (!foe || std::any_of(list.begin(), list.end(), [&](const CoopBossNative::Boss& b) {
                        return b.actor == s.address;
                    })) {
                    continue;
                }
                const std::optional<u32> state = r.Get<u32>(s.address + kActorState);
                const std::string kind(s.name);
                if (CoopBossNative::CopyAwake(state) ||
                    std::find(form_asleep_kinds_.begin(), form_asleep_kinds_.end(), kind) != form_asleep_kinds_.end()) {
                    continue;
                }
                form_asleep_kinds_.push_back(kind);
                const CoopBossNative::SleepRead sleep = CoopBossNative::ReadSleep(
                    s.address, [&](u64 a) { return r.Get<u32>(a); }, [&](u64 a) { return r.Get<u64>(a); });
                LOG_INFO(Core, "coop: bosses: {}: P{}'s form body asleep in our game ({}) (said once per kind)", kind,
                         *foe,
                         CoopBossNative::AsleepHow(state, sleep,
                                                   player_ ? std::optional<float>(Apart(*player_, s.position))
                                                           : std::nullopt));
            }
            TheBossMain().store(main_);
            bosses.SetPartsDying(sync_.BossesWithPartsDying());  // fix-discord-u16-b1 (before Publish's step)
            // design-150-darklink-mirror-0141 phase 2: our Link unfit (downed, or played as an enemy form).
            bosses.SetOurUnfit(CoopDbno::OurState() != CoopDbno::State::up ? "downed"
                               : CoopEnemyFormsGame::OurFormActor() != 0   ? "form"
                                                                           : "");
            // design-boss-copies-0152 P2: a copy is shown a little behind; before the tables learn it has a new owner, they
            // get what the old one did last (a verb or order still on its way to the screen is not lost).
            const std::vector<Sync::HandedState> handed = sync_.TakeHandedStates();
            for (const Sync::HandedState& h : handed) {
                if (h.bsa && !StatusFrozen(h.address)) {
                    bosses.Receive(h.address, *h.bsa, h.variants);
                }
            }
            bosses.Publish(list);
            // design-boss-copies-0152 P7: our own hits of this walk on copies (coop_hit_window.h).
            for (const Seen& s : seen) {
                if (s.own_hit && (s.hit_ours.value_or(false) || s.boss_hit_ours.value_or(false)) &&
                    (IsBossOrPart(s.name) || OnBrainPath(s.name)) && !StatusFrozen(s.address)) {
                    bosses.NoteOurHit(s.address, s.life ? std::optional<s32>(s.life->life) : std::nullopt, server_now_us,
                                      sync_.HitWindowUs(s.address));
                }
            }
            // design-boss-darklink-morpha-0144 B2: our own Dark Link (the mirror entry, owner or copy) for the others'
            // bodies of it (coop_mirror_bodies_game.h): its place, facing and slot 0 as this walk read them.
            {
                std::optional<CoopMirrorBodies::Ours> ours;
                for (const CoopBossNative::Boss& b : list) {
                    if (!bosses.MirrorOn() || b.name != CoopBossMirror::kBoss) {
                        continue;
                    }
                    const auto it = std::find_if(seen.begin(), seen.end(),
                                                 [&b](const Seen& s) { return s.address == b.actor; });
                    if (it == seen.end()) {
                        continue;
                    }
                    CoopMirrorBodies::Ours o;
                    o.actor = b.actor;
                    o.alive = !b.owner_dead && !b.own_death && !(b.life && *b.life <= 0);
                    o.place = it->position;
                    o.yaw = it->rotation ? CoopMirrorBodies::YawOf(*it->rotation) : 0.0f;
                    if (it->animation) {
                        o.animation = it->animation->name;
                        o.frame = it->animation->frame;
                    }
                    ours = std::move(o);
                    break;
                }
                CoopMirrorBodiesGame::SetOurs(std::move(ours));
            }
            // fix-phantom-ride-handover-0152: Phantom Ganon ours in his painting ride, his next painting never picked.
            {
                std::vector<CoopPaintingRide::Body> bodies;
                for (const CoopBossNative::Boss& b : list) {
                    if (b.name == CoopPaintingRide::kBoss) {
                        bodies.push_back({b.actor, b.name, b.role == CoopBossNative::Role::owner, b.animation});
                    }
                }
                std::vector<CoopPaintingRide::Performer> performers;
                for (const Seen& s : seen) {
                    if (!bodies.empty() && CoopPaintingRide::IsPerformer(s.name)) {
                        performers.push_back({s.address, std::string(s.name)});
                    }
                }
                WriterGuest guest(system.ApplicationMemory());
                static_assert(CoopPaintingRide::kStepsASecond == 1'000'000 / CoopEvery::kTwoFramesUs);
                painting_ride_.Step(guest, bodies, performers);
                for (const std::string& note : painting_ride_.TakeNotes()) {
                    LOG_INFO(Core, "coop: bosses: {}", note);
                }
            }
            TheMover().WantIdleGate(bosses.CopiesGatedIdle());
            for (const auto& [address, state] : sync_.BossVerbsIn(server_now_us)) {
                // design-enemy-status-looks P1 (C4a): a boss copy we froze plays none of its owner's verbs while the
                // game's own freeze holds it; the latest (kept by the sync) goes on the frame after the thaw.
                if (StatusFrozen(address)) continue;
                bosses.Receive(address, state, sync_.BossVariantsIn(address, server_now_us),  // (row 222 part 2: its variations)
                               sync_.BossStateTimeIn(address, server_now_us));
            }
            for (const std::string& note : bosses.TakeNotes()) {
                LOG_INFO(Core, "coop: bosses: {}", note);
            }
            // Row 149 (coop_brain_state.h): the same bosses for their blackboard move state, then the owner's.
            {
                CoopBrainState::Table& board = CoopBrainState::TheTable();
                std::vector<CoopBrainState::Member> members;
                members.reserve(list.size());
                std::vector<std::uint64_t> waiting;
                // boss-copy-sync: a copy running its own changes keeps its own blackboard writes meanwhile;
                // fix-discord-u16-b1: so does a copy held while its part dies here (her jellyfish move).
                const std::vector<std::uint64_t> own = bosses.CopiesKeepingOwnKeys();
                for (const CoopBossNative::Boss& b : list) {
                    if (bosses.Mirrors(b.name)) {
                        // design-150-darklink-mirror-0141: no Member for a mirror boss: its berserk start
                        // (IsPlayedBerserkStartAnim) is each game's own body's, never put back or carried.
                        continue;
                    }
                    members.push_back({b.actor,
                                       b.role == CoopBossNative::Role::owner ? CoopBrainState::Role::owner
                                                                             : CoopBrainState::Role::copy,
                                       b.owner, b.name, std::find(own.begin(), own.end(), b.actor) != own.end(),
                                       b.plain && bosses.AnswersOurReturn(b.actor)});
                    // fix-gohma-retry-freeze-0152: a boss still in its wait before the fight
                    if (!b.plain && IsPreBattleAnimation(b.animation) &&
                        LastBossHurt(std::array<std::string_view, 1>{b.name}) != true) {
                        waiting.push_back(b.actor);
                    }
                }
                board.SetWaiting(std::move(waiting));
                board.Publish(members);
                // build-twinrova-sisters-idle-0144 P1 (fix-boss-takeover-edges-0145: the one consumer, also at the end)
                for (const std::uint64_t sister : CoopBossSisters::DeliverLockClears(board, bosses.TakeLockClears())) {
                    LOG_INFO(Core, "coop: boss: sister {:#x} not on our boss brain list (gone or loading): lock flag not cleared",
                             sister);
                }
                for (const auto& p : bosses.TakeBoardPuts()) {  // (fix-king-dodongo-roll-hits-0152)
                    (void)board.PutAfter(p.actor, p.close, p.corner);
                }
                // fix-twinrova-hostquit-koume-hangs-0144 F2: a take-over's copied move ended by its own start play.
                for (auto& p : bosses.TakeStartPlays()) {
                    LOG_INFO(Core, "coop: boss: {:#x} start play '{}' (slot {}) handed to the wake path",
                             p.actor, p.command, p.slot);
                    TheMover().PlayStart(p.actor, std::move(p.command), p.slot, std::move(p.over), p.given_back);
                }
                for (const auto& [address, state] : sync_.BrainStateIn()) {
                    board.Receive(address, CoopBrainState::FromKeyed(state));
                }
                // fix-ganon-tail-arm-phase-0153: his arms and eye broken by any player are broken for everyone.
                for (const auto& [address, parts] : board.Broken()) {
                    sync_.SetBrokenParts(address, parts);
                }
                board.SetArmsTogether(CoopBossFights::TheFights().On(CoopGanonHelpers::kGanonSecond));
                for (const auto& [address, cut] : board.TakeArmCuts()) {  // raid: everybody's hits on an arm
                    sync_.AddArmCut(address, cut);
                }
                for (const Sync::PartIn& in : sync_.TakePartsIn()) {
                    if (in.cut.loss > 0) {
                        if (board.TakeCut(in.address, in.cut, in.player) == CoopBrainState::Table::CutTaken::broke) {
                            sync_.ReplayPart(in, server_now_us);
                        }
                        continue;
                    }
                    if (board.TakeBroken(in.address, in.part, in.player)) {
                        sync_.ReplayPart(in, server_now_us);
                    }
                }
                for (const std::string& note : board.TakeNotes()) {
                    LOG_INFO(Core, "coop: {}{}", note.starts_with("test ") ? "" : "bosses: ", note);
                }
                for (const std::string& line : board.TakeFightLines()) {  // design-boss-sync-adult2 P0
                    // design-boss-owner-model-0144 P2: the owner's copy delay and its starved share, beside it.
                    std::string copies;
                    {  // (a copy's line names its owner: "copy pN"; our own boss's line names us)
                        const int owner = CoopBrainState::FightLineOwner(line);
                        if (owner > 0 && owner <= coop::protocol::kMaxPlayers && owner != sync_.Self()) {
                            const auto [extra, starved] =
                                CoopCopyDelay::Instance().Brief(static_cast<std::uint8_t>(owner));
                            copies = " | copies: delay +" + std::to_string(extra / 1000) + " ms, starved " +
                                     std::to_string(starved) + "%";
                        }
                    }
                    LOG_INFO(Core, "coop: bosses: fight: {}{}", line, copies);
                }
                // Row 149: a boss resumed on a hand-over whose move state then differed chooses again.
                for (const std::uint64_t changed : board.TakeChanged()) {
                    bosses.StateChanged(changed);
                }
            }
            // Row 222 (coop_boss_orders.h): the same parts for the battle manager's orders, then the owner's.
            CoopBossOrders::Table& orders = CoopBossOrders::TheTable();
            if (orders.On()) {
                std::vector<CoopBossOrders::Member> members;
                members.reserve(list.size());
                for (const CoopBossNative::Boss& b : list) {
                    const CoopBossOrders::Role part_role = b.role == CoopBossNative::Role::owner
                                                               ? CoopBossOrders::Role::owner
                                                               : CoopBossOrders::Role::copy;
                    // S4 (design-boss-part-targets): the deciding game is the part's ROOT's owner's, also for an
                    // own_owner part (OrdersRoot finds its root where BossPartRoot gives none). A part whose
                    // owner is its root's (every part today) keeps the role it has.
                    CoopBossOrders::Member m{b.actor, part_role, b.owner, b.name, part_role, 0, std::nullopt};
                    if (const auto root = OrdersRoot(b.name, b.position.value_or(coop::protocol::Vec3{}), names,
                                                     places);
                        root && b.position) {
                        m.root = seen[*root].address;
                        m.part_index = OrdersPartIndex(names[*root], b.name);
                        if (const auto root_owner = sync_.OwnerOf(m.root); root_owner && *root_owner != 0) {
                            m.role = *root_owner == self ? CoopBossOrders::Role::owner : CoopBossOrders::Role::copy;
                            m.owner = *root_owner;
                        }
                    }
                    members.push_back(std::move(m));
                }
                for (const Sync::HandedState& h : handed) {  // design-boss-copies-0152 P2 (as the verbs above)
                    if (StatusFrozen(h.address)) continue;
                    if (h.orders) orders.Receive(h.address, *h.orders);
                    if (h.part_orders) orders.ReceiveRoot(h.address, *h.part_orders);
                }
                orders.Publish(members);
                for (const auto& [address, state] : sync_.BossOrdersIn(server_now_us)) {
                    if (StatusFrozen(address)) continue;  // design-enemy-status-looks P1 (C4a): after the thaw
                    orders.Receive(address, state);
                }
                for (const auto& [root, state] : sync_.BossPartOrdersIn(server_now_us)) {
                    if (StatusFrozen(root)) continue;  // design-enemy-status-looks P1 (C4a)
                    orders.ReceiveRoot(root, state);  // S4: the root owner's orders to its parts
                }
                for (const std::string& note : orders.TakeNotes()) {
                    LOG_INFO(Core, "coop: bosses: {}", note);
                }
            }
            {  // fix-twinrova-beam (coop_boss_look.h): where the owners turn the same parts' look-IK bones
                std::vector<CoopBossLook::Table::Want> wants;
                wants.reserve(list.size());
                for (const CoopBossNative::Boss& b : list) {
                    wants.push_back({b.actor, sync_.BossLookIn(b.actor, server_now_us)});
                }
                CoopBossLook::TheTable().Set(wants, SteadyNowMs());
                for (const std::string& note : CoopBossLook::TheTable().TakeNotes()) {
                    LOG_INFO(Core, "coop: boss look: {}", note);
                }
            }
            for (const std::string& note : CoopShieldShots::TheShields().TakeNotes()) {
                LOG_INFO(Core, "coop: shield shots: {}", note);
            }
            // Rows 222, 286 (coop_boss_shooter_table.h): the same parts' Shooter calls, then the owner's.
            CoopBossShooter::Table& shooter = CoopBossShooter::TheTable();
            if (shooter.On()) {
                std::vector<CoopBossShooter::Member> members;
                members.reserve(list.size());
                for (const CoopBossNative::Boss& b : list) {
                    members.push_back({b.actor,
                                       b.role == CoopBossNative::Role::owner ? CoopBossShooter::Role::owner
                                                                             : CoopBossShooter::Role::copy,
                                       b.owner, b.name, CoopEnemyShots::FiresGuardBall(b.name)});
                }
                shooter.Publish(members, SteadyNowMs());
                // feat/twinrova-phase2-shots: the fused Twinrova's shots, one for each living player.
                for (const CoopBossNative::Boss& b : list) {
                    if (b.name == "Enemy_DungeonBoss_Twinrova") {
                        shooter.SetAim(b.actor, TheLinkActor().load(),
                                       ShotsForEach(b.position, sync_.OtherPlacesHere(share_now_us_)));
                        SayShieldTook(r, shooter.ShotsSeen());
                    }
                }
                ShooterCallsIn(server_now_us);
                // fix-twinrova-field (coop_boss_fields.h): the same parts, then what the owners' shots left.
                CoopBossFields::Table& fields = CoopBossFields::TheTable();
                fields.Publish(members);
                for (const auto& [address, state] : sync_.ShotFieldsIn(server_now_us)) {
                    fields.Receive(address, state, SteadyNowMs());
                }
                for (const std::string& note : fields.TakeNotes()) {
                    LOG_INFO(Core, "coop: boss fields: {}", note);
                }
                // P-A: other games' rally returns on our bosses (the table decides: one per shot, near the aimed
                // player), and our own Link's returns on our copies, to their owners.
                // design-boss-rally-0151 P-C: the player the ball flies at (PA-6's too_far) and, on an applied
                // return, the next pick (Steer) once the ball flies back (Rally::Flight).
                CoopBossRally::Rally& rally = CoopBossRally::TheRally();
                const auto name_of = [&list](std::uint64_t address) {
                    for (const CoopBossNative::Boss& b : list) {
                        if (b.actor == address) return std::string_view(b.name);
                    }
                    return std::string_view();
                };
                // A held return the game did not let us end: its ball flies on, so it does not count.
                for (const CoopBossShooter::Table::Unheld& u : shooter.TakeUnheld()) {
                    if (const auto boss = name_of(u.actor); !boss.empty()) rally.NotHeld(boss, u.from);
                }
                // The final volley's count of a boss another game owns: kept, so a hand-over to us goes on with it.
                for (const auto& [address, done] : sync_.RallyDoneIn()) {
                    if (const auto boss = name_of(address); CoopBossRally::HasRally(boss)) {
                        rally.Handed(boss, done, CoopBossAim::TheBoard().Self(), SteadyNowMs());
                    }
                }
                for (const Sync::RallyIn& in : sync_.TakeRallyIn()) {
                    const std::string_view boss = name_of(in.address);
                    std::optional<std::uint8_t> target;
                    if (const auto t = boss.empty() ? std::nullopt : rally.Target(boss, SteadyNowMs())) {
                        target = *t == 0 ? CoopBossAim::TheBoard().Self() : *t;  // (local 0: our Link)
                        if (*target == 0) target.reset();  // (our number not known yet)
                    }
                    ReaderGuest ball_guest(r);
                    if (in.over) {  // fix-rally-ball-waits-for-player-0152: our ball waits for that player's word
                        if (target == in.from) {
                            ball_wait_.Over(shooter.OverBall(ball_guest, in.address, in.rally));
                        }
                        continue;
                    }
                    if (target && *target == CoopBossAim::TheBoard().Self() &&
                        !CoopBossShooter::Table::Flies(ball_guest, in.address, in.rally.key, in.rally.index)) {
                        // It went at our own Link and ended here, where that is decided: no return, and no fall of his
                        // for it (rc4 hand test, owner's log 13063: he fell for a ball that had hit our Link).
                        LOG_INFO(Core, "coop: bosses: rally: P{} returned shot {} (seq {}): it went at our Link and is over "
                                       "here: not taken", in.from, in.rally.index, in.rally.seq);
                        sync_.BallNotBack(in.address, in.from);
                        continue;
                    }
                    // The final volley: others have yet to send one back, so this ball ends before it reaches him.
                    const bool hold = !boss.empty() && rally.Hold(boss, in.from, SteadyNowMs());
                    const auto verdict =
                        shooter.ApplyReturn(in.address, in.rally, in.from, target, SteadyNowMs(), hold);
                    LOG_INFO(Core, "coop: bosses: rally: P{} returned shot {} (seq {}, aimed at {}): {}{}", in.from,
                             in.rally.index, in.rally.seq, target ? "P" + std::to_string(*target) : std::string("?"),
                             CoopBossShooter::Table::NameOf(verdict),
                             hold && verdict == CoopBossShooter::Table::Verdict::applied
                                 ? ", counted, held: the final volley waits for the others"
                                 : "");
                    if (verdict == CoopBossShooter::Table::Verdict::applied && !boss.empty()) {
                        rally.Returned(boss, in.from, SteadyNowMs());
                    }
                    if (verdict == CoopBossShooter::Table::Verdict::applied && !hold &&
                        CoopBossRally::HasRally(boss)) {  // fix-rally-ball-dies-on-copy-0152
                        ReaderGuest guest(r);
                        return_watch_.Applied(in.address, in.from,
                                              CoopBossShooter::Table::BallOf(guest, in.address, in.rally.key,
                                                                             in.rally.index),
                                              SteadyNowMs());
                    }
                }
                for (const CoopBossShooter::Table::Return& out : shooter.TakeReturns()) {
                    if (const auto name = names_.find(out.ball);
                        out.over && (name == names_.end() || !CoopEnemyShots::IsRallyBall(name->second.first))) {
                        continue;  // (another shot of his)
                    }
                    sync_.SendRallyReturn(out.actor, out.rally, out.over);
                }
                for (const std::string& note : shooter.TakeNotes()) {
                    LOG_INFO(Core, "coop: bosses: {}", note);
                }
            }
            // Row 286's probe (coop_shooter_probe.h, log only): the same bosses, whose shooters it looks at.
            if (CoopShooterProbe::Probe& probe = CoopShooterProbe::TheProbe(); probe.On()) {
                std::vector<CoopShooterProbe::Member> members;
                members.reserve(list.size());
                for (const CoopBossNative::Boss& b : list) {
                    members.push_back({b.actor, b.role == CoopBossNative::Role::owner, b.owner, b.name});
                }
                probe.Publish(std::move(members));
            }
            // Twinrova hand-over (coop_boss_shots.h): the same bosses for their shots, then the owner's.
            CoopBossShots::Table& shots = CoopBossShots::TheTable();
            if (shots.On()) {
                std::vector<CoopBossShots::Member> members;
                members.reserve(list.size());
                for (const CoopBossNative::Boss& b : list) {
                    members.push_back({b.actor,
                                       b.role == CoopBossNative::Role::owner ? CoopBossShots::Role::owner
                                                                             : CoopBossShots::Role::copy,
                                       b.owner, b.name, sync_.EpochOf(b.actor)});
                }
                shots.Publish(members, *scene);
                for (const auto& [address, state] : sync_.BossShotsIn(server_now_us)) {
                    shots.Receive(address, state, CoopEvery::NowUs());
                }
                for (const std::string& note : shots.TakeNotes()) {
                    LOG_INFO(Core, "coop: bosses: {}", note);
                }
            }
        }
        {  // design-enemy-copy-awake-0145 phase 1 (coop_copy_awake.h): the hold rule on the walk's copies of other
           // players' plain enemies and form bodies. Phase 2 (2026-12-19 a): a held copy's far-skip is refused at its
           // pre-calc's two LOD tests (Hookshot patch 0101 / patches-v4 0087 ask CoopCopyAwake::TheTable()); no game
           // call, nothing written. LICHII_COOP_COPY_AWAKE=0, or the emulator (no events): phase 1's "would" lines.
            CoopCopyAwake::Rule& awake = CoopCopyAwake::TheRule();
            CoopCopyAwake::Table& awake_table = CoopCopyAwake::TheTable();
#ifdef COOP_HOOKSHOT
            static const bool awake_on = [] {
                const bool on = EnvOnUnlessZero("LICHII_COOP_COPY_AWAKE");
                if (!on) {
                    LOG_INFO(Core, "coop: awake: off (LICHII_COOP_COPY_AWAKE=0): far copies stand still as the game "
                                   "says; the rule only says what it would hold");
                }
                return on;
            }();
#else
            constexpr bool awake_on = false;  // (the emulator: no far-skip event)
#endif
            if (awake_table.On() != awake_on) {
                awake_table.SetOn(awake_on);  // (off: its held count stays 0, nothing is ever asked)
            }
            // Real only once Hookshot looked the table's word up: a game without patch 0101 / v4 0087 (not rebuilt)
            // never asks, so its lines stay phase 1's "would" ones.
            awake.SetReal(awake_on && awake_table.Linked());
            constexpr u64 kSleepMask = 0x30;  // actor +0x30: sleep reasons (bits 0-9), delete asked (bit 16)
            struct Pick {
                const Seen* s;
                u8 owner;
                std::optional<u8> foe;  // a formed player's Foe copy: that player
            };
            std::vector<Pick> picks;
            for (const Seen& s : seen) {
                const auto foe = CoopFormCopiesGame::FoeCopyOf(s.address);
                const bool plain = s.name.starts_with("Enemy_") && !IsBossOrPart(s.name);
                if (!plain && !foe && !awake.Held(s.address)) {
                    continue;
                }
                const std::optional<u8> owner = foe ? foe : sync_.OwnerOf(s.address);
                const u8 o = owner.value_or(0);
                if ((o == 0 || o == self) && !awake.Held(s.address)) {
                    continue;  // ours or not shared: the game alone decides (only a held one is handed in to go)
                }
                picks.push_back({&s, o, foe});
            }
            if (!picks.empty() || awake.Tracked() != 0) {  // (solo, co-op idle: not stepped, nothing allocated)
                std::vector<PoseWrite> poses;
                std::vector<PlayWish> plays;
                if (!picks.empty()) {
                    sync_.Poses(server_now_us, poses, false);  // the Mover's places (the owner's, as late as shown)
                    sync_.Plays(server_now_us, plays);  // the owner's newest animations
                }
                const auto camera = CoopCamera::Now();
                // fix-enemy-sync-gap-0144-2: down and spectating, the hold's distance is from the watched player too
                const auto spectate = CoopDbno::SpectateOffset();
                // fix-copy-near-stays-awake-0153: the actors our Navi and our lock-on name now (ids at actor +0x18)
                u32 navi_target = CoopNaviState::kNoLock;
                u32 cursor_target = CoopNaviState::kNoLock;
                if (!picks.empty()) {
                    ReaderGuest guest(r);
                    const auto read = [&r](std::uint64_t a, void* o, std::size_t n) { return r.Read(a, o, n); };
                    navi_target = CoopNaviState::NaviTarget(read, main_, {}).navi_id;
                    cursor_target = CoopFairy::CursorLockId(guest, main_).value_or(CoopNaviState::kNoLock);
                }
                std::vector<CoopCopyAwake::Copy> copies;
                copies.reserve(picks.size());
                for (const Pick& p : picks) {
                    const Seen& s = *p.s;
                    CoopCopyAwake::Copy c;
                    c.address = s.address;
                    c.name = s.name;
                    c.owner = p.owner;
                    c.boss = IsBossOrPart(s.name);
                    c.form = p.foe.has_value();
                    c.plain = !c.form && !c.boss && s.name.starts_with("Enemy_");
                    if (s.life) {
                        c.life = s.life->life;
                    }
                    if (c.form) {  // a form body: its own moves are its player's; its place the form copy's
                        if (s.animation) {
                            c.move = s.animation->name;
                        }
                        if (const auto shown = CoopFormCopiesGame::ShownCopyOf(*p.foe)) {
                            c.owner_place = shown->place;
                        }
                    } else {
                        const auto play = std::find_if(plays.begin(), plays.end(), [&s](const PlayWish& w) {
                            return w.address == s.address && w.slot == 0;
                        });
                        if (play != plays.end()) {
                            c.move = play->name;
                        }
                        c.owner_rests = IsLodAnimation(c.move);  // (Sync::OwnerRests' LOD half)
                        const auto pose = std::find_if(poses.begin(), poses.end(),
                                                       [&s](const PoseWrite& w) { return w.address == s.address; });
                        if (pose != poses.end()) {
                            c.owner_place = pose->position;
                        }
                    }
                    c.place = s.position;
                    c.state = r.Get<u32>(s.address + kActorState).value_or(0);
                    c.mask = r.Get<u32>(s.address + kSleepMask).value_or(0);
                    c.refused = s.refused;
                    c.requests = r.Get<u32>(s.address + CoopCopyAwake::kActorRequests);  // (phase 2's held line)
                    if (c.owner_place) {
                        c.in_view = camera && CoopCopyAwake::InView(camera->clip_from_world, *c.owner_place);
                        c.metres = player_ ? CoopCopyAwake::WatchMetres(*c.owner_place, *player_, spectate)
                                           : CoopCopyAwake::kHoldFarM + 1.0f;
                    } else {
                        c.metres = CoopCopyAwake::kHoldFarM + 1.0f;
                    }
                    if (player_) {  // fix-copy-near-stays-awake-0153: where we see it, also with no fresh owner place
                        c.near_metres = std::min(c.metres, CoopCopyAwake::WatchMetres(c.place, *player_, spectate));
                    }
                    if (const auto id = r.Get<u32>(s.address + CoopFormAnchor::addr::kActorId);
                        id && *id != CoopNaviState::kNoLock) {
                        c.targeted = *id == navi_target || *id == cursor_target;
                    }
                    copies.push_back(std::move(c));
                }
#ifndef COOP_HOOKSHOT
                if (!picks.empty() && !awake_said_no_event_) {
                    awake_said_no_event_ = true;
                    LOG_INFO(Core, "coop: awake: no far-skip event in this build: far copies stand still as the game "
                                   "says");
                }
#endif
                for (CoopCopyAwake::Line& line : awake.Step(copies, self, *scene, server_now_us)) {
                    if (line.kind == CoopCopyAwake::Line::Kind::count && line.real) {
                        const auto refused = awake_table.TakeRefused();
                        line.refused_calc = refused.calc;
                        line.refused_level = refused.level;
                        line.refused_tier = refused.tier;
                    }
                    LOG_INFO(Core, "{}", CoopCopyAwake::Text(line));
                }
                if (const auto line = awake_target_.Step(copies, awake, server_now_us)) {
                    LOG_INFO(Core, "{}", *line);
                }
                awake_table.Publish(awake.HeldAddresses());  // (a release: the next ask answers 0)
                {   // fix-copy-lod-area-0144: the held copies' LOD components, so the judge's answer for them keeps no
                    // area tier (Table::Near through hos_coop_hold): judged near, as on its owner's screen.
                    std::vector<u64> lods;
                    for (const u64 a : awake.HeldAddresses()) {
                        if (const auto holder = r.Get<u64>(a + kActorComponents); holder && *holder != 0) {
                            if (const auto lod = r.Get<u64>(*holder + CoopCopyLook::kHolderLod); lod && *lod != 0) {
                                lods.push_back(*lod);
                            }
                        }
                    }
                    awake_table.PublishLods(lods);
                }
                // rca-copy-hidden-torchslug-0144 (coop_copy_look.h): what the game has for a held copy, while we
                // spectate or when it has +0x464 bit 17 (its LOD tier), so the next "not seen" names the gate.
                // (spectate: the watched player's offset read above for the hold, this same frame)
                for (const CoopCopyAwake::Copy& c : copies) {
                    if (!awake.Held(c.address) ||
                        !copy_look_gate_.Want(c.address, spectate.has_value(), c.requests, *scene, server_now_us)) {
                        continue;
                    }
                    CoopCopyLook::Look l;
                    l.name = c.name;
                    l.owner = c.owner;
                    l.state = c.state;
                    l.requests = c.requests;
                    l.flags4a8 = r.Get<u32>(c.address + CoopCopyLook::kActorFlags4a8);
                    l.owner_place = c.owner_place;
                    l.place = c.place;
                    l.in_view = c.in_view;
                    if (player_) {
                        l.link = CoopCopyLook::Vec3{(*player_)[0], (*player_)[1], (*player_)[2]};
                    }
                    if (spectate) {
                        l.spectate_offset = CoopCopyLook::Vec3{(*spectate)[0], (*spectate)[1], (*spectate)[2]};
                    }
                    if (const auto holder = r.Get<u64>(c.address + kActorComponents); holder && *holder != 0) {
                        if (const auto lod = r.Get<u64>(*holder + CoopCopyLook::kHolderLod); lod && *lod != 0) {
                            l.lod = r.Get<u16>(*lod + CoopCopyLook::kLodFlags);
                        }
                        std::optional<u64> anim = r.Get<u64>(*holder + CoopCopyLook::kHolderAnim);
                        for (int hop = 0; hop < 2 && anim && *anim != 0; ++hop) {
                            anim = r.Get<u64>(*anim + CoopCopyLook::kAnimLink);
                        }
                        if (anim && *anim != 0) {
                            if (const auto list = r.Get<u64>(*anim + CoopCopyLook::kAnimSlots); list && *list != 0) {
                                l.slot_count = r.Get<s32>(*list + CoopCopyLook::kSlotCount);
                                const auto slots = r.Get<u64>(*list + CoopCopyLook::kSlotArray);
                                if (l.slot_count && slots && *slots != 0) {
                                    const auto n = std::min<std::size_t>(
                                        static_cast<std::size_t>(std::max(*l.slot_count, 0)), CoopCopyLook::kSlotsShown);
                                    for (std::size_t i = 0; i < n; ++i) {
                                        if (const auto f = r.Get<u8>(*slots + i * CoopCopyLook::kSlotStride +
                                                                     CoopCopyLook::kSlotFlags)) {
                                            l.slot_flags.push_back(*f);
                                        }
                                    }
                                }
                            }
                        }
                    }
                    LOG_INFO(Core, "{}", CoopCopyLook::Text(l));
                }
            }
        }
        if (sync_.BlastDrops() != blast_drops_logged_) {
            blast_drops_logged_ = sync_.BlastDrops();
            LOG_INFO(Core, "coop: shots: life drop by a projectile copy's blast kept back ({} so far)",
                     blast_drops_logged_);
        }
        {
            std::vector<CoopSpawn::Copy> enemies;
            for (const EnemyCopy& e : sync_.Creates()) {
                CoopSpawn::Copy c;
                c.key = e.key | kEnemyKey;
                c.actor = e.name;
                c.position = e.position;
                c.act = e.removed ? CoopSpawn::Act::remove : CoopSpawn::Act::show;
                c.place = false;
                c.forget = e.replaced;  // A336: made by name again if our maker's own goes
                c.remakes = e.remakes;  // issue 124: a copy that sank by itself comes back
                c.real = e.prop;  // a Trial run's chest or pot is opened and broken here too: never a stand-in
                c.prop = e.prop;  // (in the props' own slots: the wave's enemies fill the others)
                c.helper = e.helper;
                if (const auto kind = CoopGanonHelpers::KindOf(e.name); e.helper && kind) {
                    c.effect = std::string(CoopGanonHelpers::ArrivalKey(*kind));
                }
                if (e.elite) {
                    // Trial P2 (N4): another game's elite carries its kind's tell, played once on our copy when made.
                    c.effect = std::string(CoopRogueElite::TellKey(e.name).value_or(""));
                }
                enemies.push_back(std::move(c));
            }
            if (enemies.size() != enemies_logged_ || sync_.Refused() != refused_logged_ ||
                sync_.Decider() != decider_logged_) {
                enemies_logged_ = enemies.size();
                refused_logged_ = sync_.Refused();
                decider_logged_ = sync_.Decider();
                LOG_INFO(Core, "coop: objects: rolls decided by player {}, {} copies to make, {} own rolls deleted",
                         decider_logged_, enemies_logged_, refused_logged_);
            }
            // Trial of Courage P1 (design-rogue-hordes 4.4): Difficulty's extras and night horde are IGNORED in a run.
            if (!CoopRogueDirector::RunOn()) {
                PlanExtras(*scene, seen, enemies);
                PlanHorde(*scene, self, server_now_us, seen, enemies);
            }
            PlanRogue(system, r, *scene, self, seen, enemies);  // Trial of Courage P0: returns at once, dev switch off
            PlanTokens(enemies);
            PlanRaised(enemies);
            PlanBrood(r, *scene, self, server_now_us, seen, enemies);
            PlanHands(r, *scene, self, server_now_us, seen, enemies);
            PlanGanonHelpers(r, *scene, self, server_now_us, seen, enemies);
            PlanPieces(r, server_now_us, seen);
            CoopSpawn::TheDirector().SetEnemies(main_, std::move(enemies));
        }
        PlanWolfos(self, server_now_us, seen);
        FriendFrees(r, server_now_us, seen);
        for (const auto& note : sync_.TakeNotes()) {
            if (note.starts_with("seen: ")) {
                LOG_INFO(Core, "coop: {}", note);  // a proof line (coop_seen.h)
            } else {
                LOG_INFO(Core, "coop: objects: share {}", note);
            }
        }
        // Breaks and moves of placed world objects (docs/world.md).
        {
            CoopWorld::WorldSync::Out world;
            {
                std::lock_guard lock(KeyRefundMutex());
                for (const std::uint32_t key : OwnDropQueue()) {
                    world_.OwnCountDrop(key, server_now_us);
                }
                OwnDropQueue().clear();
                if (std::exchange(ForgetKeptFlag(), false)) {
                    world_.ForgetKept();
                }
                // Row 73 phase 2: a door Bool that came true elsewhere, after the reset's ForgetKept (the
                // reset's own Bools re-make the records of locks still loaded here).
                for (const auto& [flag, from] : LockDoorQueue()) {
                    for (const CoopDungeon::LockDoor& lock : CoopDungeon::LocksOfDoorFlag(flag)) {
                        world_.DoorOpenedElsewhere(lock.lock, from, server_now_us);
                    }
                }
                LockDoorQueue().clear();
            }
            // dungeon-sync-b (#75): a lock another player opened is kept here and our player opens it
            // with a lent key, the game's own way: the door set unlocks only on the lock's
            // ReceiveDoAttention pulse. The lent key stays in our game (coop::host::LentKeys), so the
            // group's count is right. (The 0.11.0 delete, LICHII_COOP_LOCK_DELETE=1, is removed: row 73.)
            // Row 98(2) trigger guards (Trigger::follow): another game's push of a block onto a press switch, its press
            // of a hammer switch or the box puzzle's last corner would raise our own asker's trigger here (a replay
            // that binds our Link): those world objects follow only once our game has played the event.
            world_.SetTriggerKeepers(TriggerFollowKeepers(system, *scene));
            world_.SetTriggerSpots(CoopEventResult::FollowSpots(*scene));
            for (const auto& d : sync_.TakeGoldDeaths()) {
                world_.OweToken(d.placement, d.at, server_now_us);  // row 63: the token comes from the share
            }
            // fix-rock-midair-0140: a world object our own Link carries or throws keeps its life here: another game's
            // life for it (the enemy sharing's owner, whose copy broke on its own) is not written into it mid-flight.
            std::erase_if(writes, [this](const LifeWrite& w) {
                if (w.hurt > 0 || w.heal || w.test_kill || !world_.MovesHere(w.address)) {
                    return false;
                }
                if (static std::atomic<int> said{0}; said.fetch_add(1) < 20) {
                    LOG_INFO(Core, "coop: world: {:#x} '{}': another game's life {} not written: our Link moves it "
                                   "(fix-rock-midair-0140)", w.address, NameOf(w.address), w.life);
                }
                return true;
            });
            // design-sync-all-0152 S6: an owner's life 0 for a pot or a crate waits for that player's shown time, as
            // its break does (WorldSync::HoldsBreak): written on arrival, it broke before the swing was seen.
            std::erase_if(writes, [&](const LifeWrite& w) {
                return w.life <= 0 && w.hurt == 0 && !w.heal && !w.test_kill && !w.stun &&
                       world_.HoldsBreak(w.address, sync_.OwnerOf(w.address).value_or(0), server_now_us);
            });
            world_.Tick(*scene, self, server_now_us, seen, player_, world);
            if (CoopDrops::OwnerRollOn() || child_slots_) {
                // design-drop-owner-roll-0142 P1: the verdict inputs for the create wrap (CoopDrops::Makers), each walk;
                // design-child-ids-0142 P2: the same rows name a copy maker for the wrap's child stop.
                std::map<u64, CoopDrops::MakerRow> rows;
                for (const Sync::DropMaker& m : sync_.DropMakers()) {
                    CoopDrops::MakerRow row;
                    row.id = m.id;
                    row.owned = m.owned;
                    row.lifeless = m.lifeless;
                    row.moved_by_us = world_.MovesHere(m.address);
                    row.moved_by_other = world_.MovedByOther(m.address, server_now_us);
                    const bool break_word = break_words_.IsWord(m.address, world_.BreakWritten(m.address), m.owned,
                                                                row.moved_by_other);
                    row.died_by_word = m.died_by_word || break_word;
                    row.name = m.name;
                    row.awaited = m.awaited;
                    // (Ganon's helpers: one a wave may leave something, and none that co-op took away)
                    row.no_loot = Sync::IsGanonHelper(m.id, m.name)
                                      ? (m.id.value & Sync::kDropsBit) == 0 || ganon_helpers_.Told(m.address)
                                      : brood_over_ && Sync::IsExtra(m.id);
                    rows.emplace(m.address, row);
                }
                break_words_.Keep(rows);
                CoopDrops::TheMakers().Publish(std::move(rows));
            }
            for (const u64 placement : world.token_keys) {
                CoopWorld::QueueTokenKeys(placement);
            }
            for (auto& m : world.send) {
                if (!CoopWorld::ServerTakes(m, player_)) {  // fix-grass-far-refused-0152
                    ++world_far_;
                    continue;
                }
                send.emplace_back(std::move(m));
            }
            writes.insert(writes.end(), world.lives.begin(), world.lives.end());
            TestKills(r, seen, writes, self);
            writes.insert(writes.end(), hands_go_.begin(), hands_go_.end());
            hands_go_.clear();
            if (!world.key_lends.empty() || !world.lend_returns.empty()) {
                std::lock_guard lock(KeyRefundMutex());
                auto& lends = KeyLendQueue();
                for (const std::uint32_t key : world.key_lends) {
                    lends.emplace_back(key, false);
                }
                for (const std::uint32_t key : world.lend_returns) {
                    lends.emplace_back(key, true);
                }
            }
            if (!world.key_refunds.empty()) {
                std::lock_guard lock(KeyRefundMutex());
                auto& refunds = KeyRefundQueue();
                refunds.insert(refunds.end(), world.key_refunds.begin(), world.key_refunds.end());
            }
            sign_words_ = std::move(world.words);  // written after the probe's look
            for (std::string& count : world.give_back) {
                CoopWorld::QueueGiveBack(std::move(count));  // a small key or token both took
            }
            block_fixes_ = std::move(world.blocks);  // issue 147, written below
            if (!world.hits.empty()) {
                // A sign another player's sword passed: the same hit on ours.
                u64 link = 0;
                for (const auto& [a, known] : names_) {
                    if (known.first == "Player_Child" || known.first == "Player_Adult") {
                        link = a;
                        break;
                    }
                }
                for (const auto& hit : world.hits) {
                    if (link == 0) {
                        break;
                    }
                    Mover::Hit h;
                    h.actor = hit.address;
                    h.attacker = 0;  // no attacker named (as the game always took it: replay-handle-0122)
                    h.amount = 1;
                    h.at = hit.at;
                    h.from = hit.from;
                    h.exact = true;
                    TheMover().AddHit(h);
                }
            }
            for (const auto& note : world.notes) {
                // (a proof line, coop_seen.h, is one per event: never cut by the cap)
                if (note.starts_with("seen: ")) {
                    LOG_INFO(Core, "coop: {}", note);
                } else if (world_lines_ < 2000) {
                    ++world_lines_;
                    LOG_INFO(Core, "coop: {}", note);
                }
            }
        }
        // design-deku-scrubs-231-0144: the brothers are one shared group (CoopObjects::IsScrubBrother) that one
        // game runs. Each walk with them here: who owns them (a copy's stun is its owner's, coop_scrubs.h), our
        // own new hits on them, and whether our Link is in their fight (the game's DekuScrubBrothers_IsBattle, its
        // room graph's own Bool): the group goes only to a game whose Link is (Sync::SetScrubsReady, the server's
        // puzzle_root). One line when the Bool or the group's owner changes.
        if (std::any_of(scrubs_seen_.begin(), scrubs_seen_.end(),
                        [](const CoopScrubs::Seen& s) { return CoopScrubs::FindBrother(s.hash) != nullptr; })) {
            const u8 me = sync_.Self();
            std::optional<u8> runs;
            for (CoopScrubs::Seen& s : scrubs_seen_) {
                if (CoopScrubs::FindBrother(s.hash) == nullptr) continue;
                const auto owner = sync_.OwnerOf(s.address);
                s.owner = owner.value_or(0);
                s.copy = me != 0 && owner && *owner != 0 && *owner != me;
                s.own_hit = sync_.OwnHitWithin(s.address, server_now_us, CoopScrubs::Puzzle::kOwnHitUs);
                s.our_hit = sync_.OursHitWithin(s.address, server_now_us, CoopScrubs::Puzzle::kOwnHitUs);
                if (!runs && owner && *owner != 0) runs = owner;
            }
            CoopHook::EmulatorMemory memory(system.ApplicationMemory(), main_);
            const std::optional<bool> battle = coop::host::GameFlags(memory).get_bool(CoopScrubs::Ready::kBattleHash);
            if (!scrubs_battle_logged_ || scrubs_battle_said_ != battle) {
                scrubs_battle_logged_ = true;
                scrubs_battle_said_ = battle;
                LOG_INFO(Core, "coop: scrubs: DekuScrubBrothers_IsBattle {} (our Link {} their fight)",
                         battle ? (*battle ? "true" : "false") : "unreadable",
                         battle.value_or(true) ? "in" : "not in");
            }
            sync_.SetScrubsReady(scrubs_ready_.Update(battle, server_now_us));
            sync_.SetScrubHitsShared(scrubs_on_);  // (LICHII_COOP_SCRUBS=0: another game's stun is replayed here)
            if (runs && runs != scrubs_runs_) {
                scrubs_runs_ = runs;
                if (*runs == me) {
                    LOG_INFO(Core, "coop: scrubs: our brothers now");
                } else {
                    LOG_INFO(Core, "coop: scrubs: player {} runs them", *runs);
                }
            }
        }
        if (scrubs_on_) {  // issue 149: our hits on the Scrub Brothers go out
            CoopScrubs::Puzzle::Out out;
            {
                ScrubsBox& box = TheScrubs();
                std::lock_guard lock(box.mutex);
                box.main = main_;
                box.puzzle.SetEvent(TheOwnEvent().load(), CoopEvery::NowUs());  // issue 144; G1: our Link's event
                box.puzzle.Look(*scene, scrubs_seen_, player_, CoopEvery::NowUs(), out);
            }
            for (auto& h : out.send) {
                send.emplace_back(std::move(h));
            }
            for (const auto& line : out.notes) {
                LOG_INFO(Core, "coop: {}", line);
            }
            // Issue 243: the solve flags at the hit, through the game's own flag store (the flag sync then
            // shares them as when the talk set them; the room graph deletes the brothers, as in solo).
            if (!out.solve.empty()) {
                CoopHook::EmulatorMemory memory(system.ApplicationMemory(), main_);
                for (const std::uint32_t hash : out.solve) {
                    const bool was = coop::host::GameFlags(memory).get_bool(hash).value_or(false);
                    const bool set = was || coop::host::GameFlags::set_bool(memory, hash, true);
                    LOG_INFO(Core, "coop: scrubs: solve flag {:#010x} {}", hash,
                             was ? "already set" : set ? "set" : "NOT set (the store refused)");
                }
            }
        }
        // Field grass (docs/world.md): our new cuts go out, the others' are
        // made at the svc cave.
        for (auto& cut : TheGrass().Look([&r](u64 address) { return r.Get<u64>(address); }, main_,
                                         *scene, SteadyNowMs())) {
            if (!CoopWorld::ServerTakes(cut, player_)) {  // fix-grass-far-refused-0152
                ++grass_far_;
                grass_far_at_ = cut.position;
                continue;
            }
            LOG_INFO(Core, "coop: grass: cut at {:.2f} {:.2f} {:.2f} radius {:.2f} flags {:#x} sent",
                     cut.position[0], cut.position[1], cut.position[2], cut.radius, cut.flags);
            {
                CoopWorld::WorldSync::Out swing;  // a sign the sword passed (docs/world.md)
                world_.Swing(cut, player_, server_now_us, swing);
                CoopPvp::OwnSwing(cut);  // PvP: the swing may reach another Link
                for (auto& m : swing.send) {
                    send.emplace_back(std::move(m));
                }
                for (const auto& note : swing.notes) {
                    LOG_INFO(Core, "coop: {}", note);
                }
            }
            send.emplace_back(std::move(cut));
        }
        if (const u64 now = SteadyNowMs();
            grass_far_ + world_far_ != 0 && (far_logged_ms_ == 0 || now - far_logged_ms_ >= 60'000)) {
            const auto link = player_.value_or(coop::protocol::Vec3{});
            LOG_INFO(Core, "coop: world: far from our Link, not sent: {} grass cuts (last at {:.1f} {:.1f} {:.1f}), "
                           "{} object changes; Link {} {:.1f} {:.1f} {:.1f}",
                     grass_far_, grass_far_at_[0], grass_far_at_[1], grass_far_at_[2], world_far_,
                     player_ ? "at" : "not here", link[0], link[1], link[2]);
            far_logged_ms_ = now;
            grass_far_ = 0;
            world_far_ = 0;
        }
        for (const auto& note : TheGrass().TakeNotes()) {
            LOG_INFO(Core, "coop: {}", note);
        }
        // Signs (issue 90, docs/world.md "Signs"): the probe; our cut's words
        // go out (SIGN_CUT), another player's are written into our sign.
        {
            CoopWorld::WorldSync::Out signs;
            world_.ProbeSigns([&r](u64 address) { return r.Get<u64>(address); }, server_now_us,
                              signs);
            for (auto& m : signs.send) {
                send.emplace_back(std::move(m));
            }
            for (const auto& note : signs.notes) {
                LOG_INFO(Core, "coop: {}", note);
            }
            for (const auto& w : sign_words_) {
                std::string why;
                const auto at = world_.SignWordTarget(
                    [&r](u64 address) { return r.Get<u64>(address); }, w, &why);
                if (at) {
                    memory_->Write64(*at, w.value);
                } else {
                    LOG_INFO(Core, "coop: world: {:016x} sign word {} not written: {}", w.hash,
                             CoopWorld::SignProbe::Where(w.key), why);
                }
            }
            sign_words_.clear();
            // Issue 147: a block another game moved rests here now; its own
            // memory's old rest place gets the new one.
            // deku-visuals-b: fixes whose node was not found or was busy come again.
            for (auto& again : std::exchange(block_retry_, {})) {
                block_fixes_.push_back(std::move(again));
            }
            for (auto& fix : block_fixes_) {
                if (fix.snap) {
                    continue;  // deku-visuals-b: logged by WorldSync only
                }
                // world-objects-2, deku-visuals-b: the block's push node
                // (named by the game's own start, patch 0029's node-start
                // event; checked by its vtable and owner; read only) runs its
                // own start again (the Mover's call), so its next push starts
                // where the block rests now. On unless LICHII_COOP_BLOCK_NODE=0.
                static const bool node_on = EnvOnUnlessZero("LICHII_COOP_BLOCK_NODE");
                const bool first = fix.tries == 0;
                if (!node_on) {
                    continue;
                }
                const auto node = CoopWorld::FindBlockNode(
                    [&r](u64 address) { return r.Get<u64>(address); }, fix.address, main_,
                    CoopWorld::TheNodeStarts());
                // Stale: both its start and target still hold the old rest
                // (read only). Mid-push here (one of them), or not started
                // yet: tried again on the next walks (a lookup in our own
                // table of started nodes, no heap search: report 37).
                const auto stale = node ? CoopWorld::NodeRestWords(
                                              [&r](u64 address) { return r.Get<u64>(address); },
                                              *node, fix.from, fix.to, fix.untouched)
                                        : CoopWorld::RestScan{};
                if (node && !stale.busy) {
                    // Puzzle diagnostics (a player report: a block puzzle solved for one player only): where the
                    // block rests against its goal (node +0x4c, its link Gimmick_AnswerPosAnchor) and what its
                    // IsOnAnswerPos port (+0x1f0, docs/world.md) holds here. Read only.
                    float goal[3] = {NAN, NAN, NAN};
                    for (int i = 0; i < 3; ++i) {
                        if (const auto w = r.Get<u32>(*node + CoopWorld::BlockNode::kGoal + 4u * i)) {
                            std::memcpy(&goal[i], &*w, 4);
                        }
                    }
                    if (std::isfinite(goal[0]) && std::isfinite(goal[2])) {
                        const float dx = fix.to[0] - goal[0], dz = fix.to[2] - goal[2];
                        const auto port = r.Get<u64>(*node + 0x1f0);
                        LOG_INFO(Core, "coop: world: {:016x} {} rests {:.2f} m from its answer spot ({:.2f} {:.2f}); "
                                       "its on-answer port reads {:#x}",
                                 fix.hash, fix.name, std::sqrt(dx * dx + dz * dz), goal[0], goal[2],
                                 port.value_or(0));
                    }
                    if (!stale.writes.empty()) {
                        TheMover().StartBlockNode(*node, fix.address, fix.from, fix.to, fix.untouched);
                        LOG_INFO(Core, "coop: world: {:016x} {} push node {:x}: its own start "
                                       "(main+{:#x}) asked to run again, from where it rests now",
                                 fix.hash, fix.name, *node, CoopWorld::BlockNode::kStartFn);
                        // Row 244 probe (log only): a block-pull camera softlock may be this start running while
                        // our Link grips the block; the untouched path (NodeRestWords) has no busy test.
                        if (player_ && std::isfinite((*player_)[0])) {
                            const float dx = (*player_)[0] - fix.to[0], dy = (*player_)[1] - fix.to[1],
                                        dz = (*player_)[2] - fix.to[2];
                            const float d = std::sqrt(dx * dx + dy * dy + dz * dz);
                            if (d <= CoopWorld::WorldSync::kAtBlockM) {
                                LOG_INFO(Core, "coop: world: {:016x} {} push node start while our Link is {:.2f} m "
                                               "from it (grip reach; {}, row 244 probe)",
                                         fix.hash, fix.name, d,
                                         fix.untouched ? "untouched: no busy test" : "moved by us too");
                            }
                        }
                    } else {
                        LOG_INFO(Core, "coop: world: {:016x} {} push node {:x} already starts from "
                                       "where it rests: left alone",
                                 fix.hash, fix.name, *node);
                    }
                } else if (++fix.tries < kBlockNodeTries) {
                    if (first) {
                        LOG_INFO(Core, "coop: world: {:016x} {} push node {}: tried again for {} walks",
                                 fix.hash, fix.name, node ? "busy (mid-push here)" : "not started yet",
                                 kBlockNodeTries);
                    }
                    block_retry_.push_back(fix);
                } else {
                    LOG_INFO(Core, "coop: world: {:016x} {} push node {}: its next push may start "
                                   "from the old place",
                             fix.hash, fix.name,
                             node ? "still busy"
                                  : (CoopWorld::TheNodeStarts().Count() == 0
                                         ? "not found (no node start from the game: patch 0029 missing)"
                                         : "not found among the started nodes"));
                }
            }
            block_fixes_.clear();
        }
        // Probe (docs/dungeon.md "Live dungeon actions"): which words of a
        // switch, water plane or lift step when it changes. Reads only.
        if (gimmick_probe_on_) {
            for (const auto& line : gimmick_probe_.Look([&r](u64 address) { return r.Get<u64>(address); },
                                                        gimmicks_, player_, server_now_us)) {
                LOG_INFO(Core, "coop: {}", line);
            }
        }
        // jabu-lifts (#65): our lifts another player stands on get RideOnPlayer, as our Link's contact gives it.
        // Never in race mode: each player's world is their own there, and a puppet on our lift moved it (the same
        // rule as the switch stander below; the puppets' places are public, so no message gate stops this path).
        const bool world_answers_puppets = !CoopRaceMode::InForce();
        CoopRideStart::TheShips().Set(std::move(ships_seen_));  // at its dock or not, for another player's start
        // N5 (coop_platform_carry.h): the same lifts' places, so a copy standing on one is drawn on it. Never in
        // race mode: the lifts are not in step there.
        if (puppet_carry_on_ && world_answers_puppets) {
            std::vector<CoopPlatformCarry::Lift> carry = ride_ships_;  // (the ship: its own footprint and yaw)
            carry.reserve(ride_ships_.size() + ride_lifts_.size());
            for (const auto& l : ride_lifts_) {
                carry.push_back({l.address, {l.position[0], l.position[1], l.position[2]}});
            }
            CoopPlatformCarry::TheStore().Feed(carry, SteadyNowMs());
            for (const auto& line : CoopPlatformCarry::TheSolids().Feed(motor_lifts_, SteadyNowMs())) {
                LOG_INFO(Core, "coop: motor lift: {}", line);
            }
        } else if (puppet_carry_on_) {
            CoopPlatformCarry::TheStore().Clear();
            CoopPlatformCarry::TheSolids().Clear();
        }
        if (lift_ride_on_ && world_answers_puppets) {
            auto& rider = CoopLiftRide::TheRider();
            rider.Want(CoopLiftRide::Ridden(ride_lifts_, sync_.OthersHere(server_now_us)), main_, SteadyNowMs());
            for (const auto& line : rider.TakeNotes()) {
                LOG_INFO(Core, "coop: {}", line);
            }
        }
        // ai-switches: held step switches, anyone stands on it; the host's setting, and never in race mode (nothing
        // of the world is shared there; this path sends no message for race_private to stop).
        if (switch_stand_on_ && CoopSwitchStandMode::InForce() && world_answers_puppets) {
            auto& stander = CoopLiftRide::TheStander();
            const auto others = sync_.OthersHere(server_now_us);
            const auto stood = CoopLiftRide::Stood(stand_switches_, others);
            // (NEXT40 found nothing pressed: what the footprint sees, said when the count of switches here, of
            // other players here or of switches stood on changes, never solo and never as a steady 5 s line)
            const std::array<std::size_t, 3> footprint{stand_switches_.size(), others.size(), stood.size()};
            if (stand_switches_.empty() || others.empty()) {
                stand_note_ = {};  // said again when another player comes back here
            } else if (footprint != stand_note_) {
                stand_note_ = footprint;
                float best = 1e9f, dx = 0, dy = 0, dz = 0;
                for (const auto& s : stand_switches_) {
                    for (const auto& o : others) {
                        const float x = o[0] - s.position[0], y = o[1] - s.position[1], z = o[2] - s.position[2];
                        if (x * x + z * z < best) best = x * x + z * z, dx = x, dy = y, dz = z;
                    }
                }
                LOG_INFO(Core, "coop: switch stand: {} switches, {} others here, {} stood; nearest other {:.2f} {:.2f} {:.2f} off a switch",
                         stand_switches_.size(), others.size(), stood.size(), dx, dy, dz);
            }
            stander.Want(stood, main_, SteadyNowMs());
            for (const auto& line : stander.TakeNotes()) {
                LOG_INFO(Core, "coop: {}", line);
            }
        }
        // jabu-lifts (#65, #176): the lifts' logic plugs (RideOnCharacter, ...) and the Deku ladder and pillar's, as the game's set-bool sees them.
        if (logic_probe_on_) {
            std::vector<std::pair<float, const CoopWorld::GimmickProbe::Gimmick*>> near;
            for (const auto& g : gimmicks_) {
                if (!player_ || (g.name.find("ElevatorLift") == std::string::npos && g.name.find("FallingLadder_") == std::string::npos &&
                                 g.name.find("Stopper_") == std::string::npos &&
                                 g.name.find("MoveFloor") == std::string::npos &&
                                 g.name.find("EyeSwitch_") == std::string::npos &&
                                 // deku-ladder: the other switch kinds whose plug starts a room event (step, hit, sun)
                                 g.name.find("StepSwitch_") == std::string::npos &&
                                 g.name.find("SwitchShutter_") == std::string::npos &&  // ai-switches: the door a switch opens
                                 g.name.find("SwitchHit_") == std::string::npos &&
                                 g.name.find("SolarSwitch_") == std::string::npos && !IsProbeSwitch(g.name) &&
                                 !IsRoomAsker(g.name))) {
                    continue;
                }
                float d2 = 0.0f;
                for (std::size_t i = 0; i < 3; ++i) {
                    const float d = g.position[i] - (*player_)[i];
                    d2 += d * d;
                }
                if (d2 <= 20.0f * 20.0f) near.emplace_back(d2, &g);
            }
            std::sort(near.begin(), near.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
            std::vector<std::pair<u64, std::string>> lifts;
            for (const auto& [d2, g] : near) lifts.emplace_back(g->address, g->name);
            for (const auto& line : logic_probe_.Look([&r](u64 address) { return r.Get<u64>(address); }, lifts)) {
                LOG_INFO(Core, "coop: {}", line);
            }
        }
        // Issue 152 (docs/puppet.md "Ocarina"): where our note is kept. Reads only.
        if (ocarina_probe_on_) {
            for (const auto& line : ocarina_probe_.Look([&r](u64 address) { return r.Get<u64>(address); },
                                                        our_link_, server_now_us)) {
                LOG_INFO(Core, "coop: {}", line);
            }
            // Issue 152: what moves the Ocarina from the belt to the hand.
            for (const auto& line : ocarina_hold_probe_.Step([&r](u64 address) { return r.Get<u64>(address); },
                                                             our_link_, ocarina_probe_.Active(), server_now_us)) {
                LOG_INFO(Core, "coop: {}", line);
            }
        }
        if (const u64 made = TheGrass().Made(); made != grass_made_logged_) {
            grass_made_logged_ = made;
            LOG_INFO(Core, "coop: grass: {} cuts of the others made here", made);
        }
        for (const Seen& s : seen) {
            if (!s.animation || !IsShared(s.name)) {
                continue;
            }
            if (anim_logged_.size() > CoopMemProbe::kNoteCap) {  // issue #242: actors of scenes left
                CoopMemProbe::TrimToLive(anim_logged_, CoopMemProbe::kNoteCap, [&seen](u64 a) {
                    return std::any_of(seen.begin(), seen.end(), [a](const Seen& x) { return x.address == a; });
                });
            }
            auto& last = anim_logged_[s.address];
            // A test run waits on these lines (`wait`), so it keeps them all; a player's log stops at 400.
            static const unsigned anim_cap = [] {
                const char* v = std::getenv("LICHII_COOP_PLAYTEST_VERBS");
                return v != nullptr && v[0] != '\0' && std::string_view(v) != "0" ? 100000u : 400u;
            }();
            if (last != s.animation->name && anim_lines_ < anim_cap) {
                if (++anim_lines_ == anim_cap) {
                    LOG_INFO(Core, "coop: objects: anim: {} lines logged, no more of them in this run", anim_cap);
                }
                LOG_INFO(Core, "coop: objects: anim {} {:#x} '{}'{}", s.name, s.address,
                         s.animation->name,
                         sync_.OwnerOf(sync_.IdOf(s.address).value_or(coop::protocol::ObjectId{})) ==
                                 self
                             ? " (ours)"
                             : "");
                last = s.animation->name;
            }
        }
        // Issue 144: a kill or hurt from another game waits while our Link is in
        // an event with that actor (near it), and is made when the event ends.
        {
            if (*scene != guard_scene_) {
                guard_scene_ = *scene;
                block_retry_.clear();  // deku-visuals-b: its blocks are gone with it
                // Those actors are gone with the scene (enemies come back with it).
                if (const std::size_t dropped = held_writes_.Forget(); dropped != 0) {
                    LOG_INFO(Core, "coop: objects: the scene changed: {} waiting changes dropped", dropped);
                }
                guard_said_ = false;
                refused_who_.clear();
            }
            where_.clear();
            for (const Seen& s : seen) {
                // Who is at the address: placement hash, name and the sync's object id
                // (actors the game makes share one "no hash"), so a reused address is
                // told apart (CoopGuard::Who).
                std::optional<std::uint64_t> object;
                if (const auto id = sync_.IdOf(s.address)) {
                    object = id->value ^ (std::uint64_t{id->maker} << 56) ^
                             (std::uint64_t(static_cast<unsigned>(id->kind)) << 48);
                }
                const u64 who = CoopGuard::Who(s.hash, s.name, object);
                where_.emplace(s.address, std::make_pair(s.position, who));
            }
            NoteRefused();
            const CoopGuard::Local local = GuardLocal(server_now_us);
            auto passed = held_writes_.Pass(
                std::move(writes), local, [this](std::uint64_t a) { return Where(a); },
                [this](std::uint64_t a) { return HashAt(a); });
            writes = std::move(passed.apply);
            // The held ones land now: the Sync asked for them long ago, and their drop
            // is no hit of our Link's (else it went to the owner as DAMAGE again).
            for (std::size_t i = 0; i < passed.released; ++i) {
                sync_.Written(writes[i].address, writes[i].life, server_now_us);
            }
            std::map<u8, u8> statuses;  // row 160: each player's PLAYER_STATUS flags (dead, loading)
            session->with_client([&](coop::net::Client& c) {
                for (const auto& p : c.players()) statuses[p.number] = p.status.value_or(0);
                return 0;
            });
            KeepTriggerKills(system, *scene, seen, writes, server_now_us, statuses);
            if (held_writes_.Size() != 0 && !guard_said_) {
                guard_said_ = true;
                LOG_INFO(Core, "coop: objects: our Link is in an event: changes to {} actors near it wait until it ends",
                         held_writes_.Size());
            } else if (held_writes_.Size() == 0 && guard_said_ && !local.in_event) {
                guard_said_ = false;
                LOG_INFO(Core, "coop: objects: the event ended: {} waiting changes made now, {} dropped (another actor there now)",
                         passed.released, passed.dropped);
            }
        }
#ifdef COOP_HOOKSHOT
        StaleGiven(system.ApplicationMemory(), r, server_now_us);
        TestHitsWalk(r, server_now_us);
#endif
        for (const LifeWrite& w : writes) {
            WriteLife(system.ApplicationMemory(), r, w);
        }
        // design-copy-most-life-0142 P1: a boss copy's most set to its owner's (as our Link's from MaxLife); the next
        // walks read it back (Sync::NoteMost: kept, or put back by the game).
        for (const MostWrite& m : sync_.TakeMostWrites()) {
            auto& memory = system.ApplicationMemory();
            const auto value = LifeValue(r, m.address);
            if (value && memory.IsValidVirtualAddressRange(value->second + 8, 4)) {
                memory.Write32(value->second + 8, static_cast<u32>(m.most));
            }
        }
        if (switch_share_mode_ != 0) {
            // Row 164 follow-up: the players whose world stands still (paused, the quick-switch menu, loading); their
            // presses are not held meanwhile.
            switch_away_.clear();
            session->with_client([&](coop::net::Client& c) {
                for (const auto& p : c.players()) {
                    if ((p.status.value_or(0) & kSwitchAway) != 0) switch_away_.insert(p.number);
                }
                return 0;
            });
            SwitchShare(system, r, *scene, server_now_us, send);
        }
        if (platforms_mode_ != 0) {
            // Row 164: the players whose game stands still now (ourselves too): their lifts stop while the server
            // clock runs, so they lead no lift (CoopCounters::CounterSync::Tick's `away`).
            // pause-run-v2 phase 3: with the host's "World runs" in force an event stops only its own cast, so a
            // player in one (in_cutscene: a talk, a sign, an item get, a cutscene) keeps leading and following lifts.
            const u8 counter_away = coop::host::world_stopped_bits(kCounterAway, CoopPauseWorldMode::InForce());
            counter_away_.clear();
            session->with_client([&](coop::net::Client& c) {
                for (const auto& p : c.players()) {
                    if ((p.status.value_or(0) & counter_away) != 0) {
                        counter_away_.insert(p.number);
                    }
                }
                return 0;
            });
            Platforms(r, *scene, self, server_now_us, send);
        }
        if (door_seen_on_) {
            DoorsSeen(r, *scene, server_now_us, send);
        }
        if (send.empty()) {
            return;
        }
        for (auto& m : send) {  // design-sync-all-0152 SW: breaks, hits, cuts and doors say when, by the samples' stamp
            if (std::uint64_t* const event = coop::protocol::event_time(m)) *event = server_now_us;
        }
        session->with_client([&](coop::net::Client& c) {
            for (const auto& m : send) {
                const bool sent = c.send(m);
                if (const auto* sp = std::get_if<coop::protocol::ObjectSpawn>(&m)) {
                    LOG_INFO(Core, "coop: objects: rolled {} shared as made {}{}", sp->actor,
                             sp->id.value, sent ? "" : " (not sent)");
                } else if (const auto* rm = std::get_if<coop::protocol::ObjectRemove>(&m)) {
                    LOG_INFO(Core, "coop: objects: share remove {:#x} reason {}{}", rm->id.value,
                             static_cast<int>(rm->reason), sent ? "" : " (not sent)");
                } else if (const auto* d = std::get_if<coop::protocol::Damage>(&m)) {
                    LOG_INFO(Core, "coop: objects: share damage {} to {:#x} epoch {}{}", d->amount,
                             d->id.value, d->epoch, sent ? "" : " (not sent)");
                } else if (const auto* p = std::get_if<coop::protocol::ObjectPresent>(&m);
                           p != nullptr && p->objects.size() != present_logged_) {
                    present_logged_ = p->objects.size();
                    LOG_INFO(Core, "coop: objects: share present {} enemies in {}{}",
                             p->objects.size(), p->scene, sent ? "" : " (not sent)");
                } else if (const auto* g = std::get_if<coop::protocol::ObjectGroup>(&m);
                           g != nullptr && g->entries != group_logged_) {
                    // Only the entries that are new or changed, at most 8 lines.
                    std::size_t logged = 0, changed = 0;
                    for (const auto& e : g->entries) {
                        if (std::find(group_logged_.begin(), group_logged_.end(), e) !=
                            group_logged_.end()) {
                            continue;
                        }
                        ++changed;
                        if (logged++ < 8) {
                            LOG_INFO(Core, "coop: objects: group {:#x} follows {:#x}{}",
                                     e.member.value, e.root.value,
                                     e.flags != 0 ? " (boss)" : "");
                        }
                    }
                    LOG_INFO(Core, "coop: objects: share group {} entries, {} changed{}",
                             g->entries.size(), changed, sent ? "" : " (not sent)");
                    group_logged_ = g->entries;
                } else if (const auto* f = std::get_if<coop::protocol::FishLure>(&m)) {
                    // Issue 151: one line when the fish at our lure change.
                    std::size_t in_reach = 0;
                    std::string at;
                    for (const auto& e : f->fish) {
                        if (e.distance_cm == coop::protocol::kFishLureNone) continue;
                        ++in_reach;
                        if (e.flags != 0) {
                            at += fmt::format(" {:#x} {} cm {}", e.id.value, e.distance_cm,
                                              (e.flags & coop::protocol::fish_lure::hooked)
                                                  ? "hooked"
                                                  : "drawn");
                        }
                    }
                    if (std::make_pair(in_reach, at) != fish_logged_) {
                        fish_logged_ = std::make_pair(in_reach, at);
                        LOG_INFO(Core, "coop: objects: share fish lure {} fish, {} near our lure{}{}",
                                 f->fish.size(), in_reach, at, sent ? "" : " (not sent)");
                    }
                }
            }
        });
    }

    // Network thread.
    void ForgetOwnerLog() {  // network thread
        owner_log_.Clear();
        sync_.ForgetOwners();  // the server's epochs may start at 0 again (issue 133)
    }

    void Take(std::uint64_t key) { sync_.Take(key); }  // any thread (Sync::Take locks)

    void Receive(const coop::protocol::Message& m) {
        if (const auto* left = std::get_if<coop::protocol::PlayerLeft>(&m)) {
            CoopSwitchShare::TheSharer().Forget(left->player_number);  // room-objects: their switch holds end now
        }
        if (const auto* o = std::get_if<coop::protocol::ObjectOwner>(&m)) {
            if (owner_log_.Changed(*o)) {  // owner, epoch or group changed
                LOG_INFO(Core, "coop: objects: share owner {:#x} is player {} epoch {} group {}",
                         o->id.value, o->owner, o->epoch, o->group);
            }
        } else if (const auto* d = std::get_if<coop::protocol::Damage>(&m)) {
            LOG_INFO(Core, "coop: objects: share got damage {} for {:#x}", d->amount,
                     d->id.value);
        } else if (const auto* g = std::get_if<coop::protocol::GrassCut>(&m)) {
            LOG_INFO(Core, "coop: grass: got cut from P{} in {} at {:.2f} {:.2f} {:.2f} radius {:.2f}",
                     g->player_number, g->scene, g->position[0], g->position[1], g->position[2],
                     g->radius);
            TheGrass().Receive(*g);
            return;
        } else if (const auto* sh = std::get_if<coop::protocol::WorldHit>(&m);
                   sh != nullptr && scrubs_on_ && CoopScrubs::FindBrother(sh->hash) != nullptr) {
            ScrubsBox& box = TheScrubs();  // issue 149: a Scrub Brother hit in another game
            std::lock_guard lock(box.mutex);
            box.puzzle.Receive(*sh, CoopEvery::NowUs());
            for (const auto& line : box.puzzle.TakeNotes()) {
                LOG_INFO(Core, "coop: {}", line);
            }
            return;
        } else if (std::holds_alternative<coop::protocol::WorldBreak>(m) ||
                   std::holds_alternative<coop::protocol::WorldPlace>(m) ||
                   std::holds_alternative<coop::protocol::WorldHit>(m) ||
                   std::holds_alternative<coop::protocol::SignCut>(m) ||
                   std::holds_alternative<coop::protocol::WorldMove>(m)) {
            if (const auto* b = std::get_if<coop::protocol::WorldBreak>(&m)) {
                LOG_INFO(Core, "coop: world: got break {:#x} from P{} in {}{}", b->hash,
                         b->player_number, b->scene,
                         (b->flags & coop::protocol::world_break::restored) != 0 ? " (back)" : "");
            } else if (const auto* p = std::get_if<coop::protocol::WorldPlace>(&m)) {
                LOG_INFO(Core, "coop: world: got place {:#x} from P{} at {:.2f} {:.2f} {:.2f}",
                         p->hash, p->player_number, p->position[0], p->position[1], p->position[2]);
            }
            world_.Receive(m);
            return;
        } else if (const auto* pc = std::get_if<coop::protocol::PlatformClock>(&m)) {
            std::lock_guard lock(platforms_mutex_);  // taken on the present thread (Platforms)
            if (platforms_in_.size() < 64) {
                platforms_in_.push_back(*pc);
            }
            return;
        } else if (const auto* ss = std::get_if<coop::protocol::SwitchState>(&m)) {
            if (switch_share_mode_ != 0) {
                CoopSwitchShare::TheSharer().Receive(*ss, SteadyNowMs());  // room-objects
            }
            return;
        } else if (const auto* pk = std::get_if<coop::protocol::PlatformCounter>(&m)) {
            std::lock_guard lock(platforms_mutex_);
            if (counters_in_.size() < 64) {
                counters_in_.push_back(*pk);
            }
            return;
        } else if (const auto* dp = std::get_if<coop::protocol::DoorPlay>(&m)) {
            if (door_seen_on_) {  // design-door-open-seen-0142: taken on the share step (DoorsSeen)
                std::lock_guard lock(doors_mutex_);
                if (doors_in_.size() < 64) {
                    doors_in_.push_back(*dp);
                }
            }
            return;
        } else if (std::holds_alternative<coop::protocol::DropAsk>(m) ||
                   (std::holds_alternative<coop::protocol::DropSpawn>(m) &&
                    coop::protocol::spawn_guard::IsSkulltulaDropActor(std::get<coop::protocol::DropSpawn>(m).actor))) {
            world_.Receive(m);  // a seed's item at a Gold Skulltula, named (the drop sync takes its own kinds only)
            return;
        }
        sync_.Receive(m);
    }

    bool debug_ = false;
    bool aggro_ = false;   // LICHII_COOP_DEBUG_AGGRO (Aggro)
    u64 aggro_at_ = 0;
    u64 grass_made_logged_ = 0;
    u64 grass_far_ = 0;  // cuts and object changes too far from our Link to send, since the last line on them
    u64 world_far_ = 0;
    u64 far_logged_ms_ = 0;
    coop::protocol::Vec3 grass_far_at_{};
    CoopWorld::WorldSync world_;
    CoopDrops::BreakWords break_words_;  // whose word a written break is (drop verdict rule 2)
    CoopWorld::GimmickProbe gimmick_probe_;  // LICHII_COOP_GIMMICK_PROBE=1 turns it on
    // Moving platforms (coop_platforms.h, issues 196 and 194).
    // LICHII_COOP_PLATFORMS: on unless 0; "probe" finds and sends, never writes.
    int platforms_mode_ = 1;  // 0 off, 1 on, 2 probe
    // room-objects (coop_switch_share.h): the timed switches' presses. LICHII_COOP_SWITCH_SHARE: on unless 0;
    // "probe" sends and logs, never sets.
    int switch_share_mode_ = 1;  // 0 off, 1 on, 2 probe
    bool arm_cut_on_ = true;  // NEXT2-215 (coop_arm_cut.h); LICHII_COOP_ARM_CUT, on unless 0
    bool obstacle_end_on_ = true;  // issue 177 (coop_obstacle_end.h); LICHII_COOP_OBSTACLE_END, on unless 0
    bool time_block_on_ = true;  // time-block-live (coop_time_block.h); LICHII_COOP_TIME_BLOCK, on unless 0
    std::vector<CoopTimeBlock::Seen> time_signs_;  // (every walk; the Bool is read in TimeBlocks)
    bool torch_flame_on_ = true;  // sync-holes p6 (coop_torch_flame.h); LICHII_COOP_TORCH_FLAME, on unless 0
    bool switch_look_on_ = true;  // coop_switch_look.h; LICHII_COOP_SWITCH_LOOK, on unless 0
    struct ShareSwitch {
        u64 address = 0;
        std::string name;
        std::array<float, 3> position{};
    };
    std::vector<ShareSwitch> share_switches_;  // this walk's switches that have a SwitchPlugs line by name
    std::vector<ShareSwitch> look_switches_;   // switch-look: this walk's switches an event of CoopEyeSwitch's table may press
    std::vector<std::array<float, 3>> share_askers_;  // issue 194: this walk's event askers (IsRoomAsker), their places
    CoopPlatforms::PlatformSync platforms_;
    std::vector<CoopPlatforms::PlatformSync::Driver> platform_drivers_;
    // #196: each wave/rotate GroundControl actor's node (coop_platforms.h, GroundNode), by actor address. Checked on
    // every read (RegionOf, two words), looked for again when it fails; a search runs kReadsPerStep words a walk
    // (GroundNode::Search) until done; not found: tried again kGroundNodeRetryUs later, at most kGroundNodeTries times
    // while the actor is here.
    struct GroundNodeLook {
        std::optional<CoopPlatforms::GroundNode::Hit> hit;
        std::optional<CoopPlatforms::GroundNode::Search> search;  // the search going on, if any
        int tries = 0;
        u64 next_try_us = 0;
    };
    static constexpr u64 kGroundNodeRetryUs = 5'000'000;
    static constexpr int kGroundNodeTries = 6;
    std::map<u64, GroundNodeLook> ground_nodes_;
    // floor-place (PR #404): our Fire Temple floors put where the owner's are (PlatformSync::Out::places), handed to
    // the Mover by the next Place() (the game's own setter, one frame).
    std::vector<Mover::Pose> floor_places_;
    std::mutex platforms_mutex_;
    std::vector<coop::protocol::PlatformClock> platforms_in_;  // under platforms_mutex_
    std::vector<coop::protocol::PlatformCounter> counters_in_;  // under platforms_mutex_
    // design-door-open-seen-0142 + build-sync-world-0144 P1 (LICHII_COOP_DOOR_SEEN=0 turns it off): another
    // player's door open here as that player's (coop_door_seen.h).
    bool door_seen_on_ = false;
    std::mutex doors_mutex_;
    std::vector<coop::protocol::DoorPlay> doors_in_;  // under doors_mutex_
    CoopDoorSeen::DoorSeen doors_;
    std::string doors_scene_;
    std::size_t doors_here_said_ = ~std::size_t{0};
    CoopCounters::CounterSync counters_;
    // Row 164: PLAYER_STATUS bits of a game whose world stands still (a pause or quick-switch menu, a load, a
    // cutscene), and the players with one of them now (filled each share, before Platforms). pause-run-v2 phase 3:
    // in_cutscene drops out while the host's "World runs" is in force (coop::host::world_stopped_bits).
    static constexpr u8 kCounterAway = coop::protocol::status::paused | coop::protocol::status::in_menu |
                                       coop::protocol::status::loading | coop::protocol::status::in_cutscene;
    std::set<u8> counter_away_;
    // Row 164 follow-up: a presser whose world stands still (not a cutscene: a press often plays its own) is not held.
    // (pause-run-v2 phase 3: no in_cutscene here, so nothing changes with "World runs" in force.)
    static constexpr u8 kSwitchAway = coop::protocol::status::paused | coop::protocol::status::loading;
    std::set<u8> switch_away_;
    std::set<u64> counter_nodes_;  // the platform nodes the ring named, while their actor is here
    std::size_t counter_probe_lines_ = 0;  // design-looping-movers-phase-0143 P0: probe lines this scene
    std::set<u64> counter_probe_said_;     // (node, length) pairs and plain nodes already in a probe line
    CoopMoverProbe::Probe mover_probe_;    // P0 lines 3 and 4 (coop_mover_probe.h)
    u64 mover_probe_due_us_ = 0;
    // Each counter node's placement in the room table, found once a scene (Counters).
    std::unordered_map<u64, const CoopRoomObjects::Placement*> counter_places_;
    CoopCounters::OtherNodes counter_others_;  // nodes of other actors (not Obj_), not read every look
    std::string counter_scene_;
    u32 ring_count_seen_ = 0;      // the ring's count at the last look
    u64 ring_starts_ = 0;          // counter starts since the last line
    u64 ring_overruns_ = 0;        // looks that found more starts than the ring holds
    u64 counter_said_us_ = 0;
    int counter_lines_ = 0;
    std::size_t platform_lines_ = 0;
    std::vector<CoopWorld::GimmickProbe::Gimmick> gimmicks_;
    bool gimmick_probe_on_ = false;
    CoopLogicProbe::Watch logic_probe_;  // LICHII_COOP_LOGIC_PROBE=1 (jabu-lifts)
    bool logic_probe_on_ = false;
    CoopMoveProbe::Watch move_probe_;  // LICHII_COOP_MOVE_PROBE=1 (row 287)
    bool move_probe_on_ = false;
    bool hit_probe_on_ = false;  // LICHII_COOP_HIT_PROBE=1: a fall given in place of a replay never taken, said
    std::size_t hit_probe_lines_ = 0;
    bool child_probe_ = false;  // LICHII_COOP_CHILD_PROBE=1 (design-child-ids-0142 phase 0: opt-in, read only)
    // design-child-ids-0142 phase 1 (ChildSlots): on unless LICHII_COOP_CHILD_SLOTS=0 (the kill switch until phase 2).
    bool child_slots_ = true;
    struct SlotReadState {
        std::optional<ChildSlotSeen> slot;
        int tries = 0;
        bool pending = false;  // a slot of its maker still waits for the actor it asked for
    };
    static constexpr int kSlotTries = 3;  // walks a fresh child is looked for in its makers (its handle may come late)
    static constexpr int kSlotPendingTries = 30;  // ... while such a slot is seen: about a second of walks
    std::unordered_map<u64, SlotReadState> slot_reads_;                 // child actor -> its slot read
    std::set<std::string> slot_said_;                                  // kinds said once: no slot found
    std::vector<CoopLiftRide::Lift> ride_lifts_;  // jabu-lifts (#65): this walk's lifts
    std::vector<CoopPlatformCarry::MotorLift> motor_lifts_;  // this walk's motor lifts (coop_platform_carry.h Solids)
    std::vector<CoopPlatformCarry::Lift> ride_ships_;  // design-census-ship-0152: this walk's Shadow Temple ship
    CoopRideStart::Ships::Seen ships_seen_;            // ... and its place by name
    bool lift_ride_on_ = true;                    // LICHII_COOP_LIFT_RIDE=0 turns it off
    bool puppet_carry_on_ = true;                 // N5: LICHII_COOP_PUPPET_CARRY=0 turns it off
    std::vector<CoopLiftRide::Lift> stand_switches_;  // ai-switches: this walk's step switches
    std::array<std::size_t, 3> stand_note_{};         // ai-switches: the footprint last said (switches, others, stood)
    bool switch_stand_on_ = true;                     // LICHII_COOP_SWITCH_STAND=0 turns it off
    bool scrubs_on_ = true;  // LICHII_COOP_SCRUBS=0 turns it off (issue 149)
    std::vector<CoopScrubs::Seen> scrubs_seen_;  // (every walk: the brothers' group and its owner, below)
    CoopScrubs::Ready scrubs_ready_;              // design-deku-scrubs-231-0144: our Link in their fight
    bool scrubs_battle_logged_ = false;                      // the Bool logged once ...
    std::optional<bool> scrubs_battle_said_;                 // ... and its value then (none: unreadable)
    std::optional<u8> scrubs_runs_;                          // the group's owner last logged
    // This walk's own-game mobs (CoopStrike::OwnGameMob): not shared, so not in `seen`, but a test kill may kill them.
    struct OwnMob {
        u64 address = 0;
        std::string name;
        std::array<float, 3> position{};
        std::optional<s32> life;
    };
    std::vector<OwnMob> own_mobs_;
    CoopStatus::Probe status_probe_;  // design-enemy-status-looks P0a: the bodies' bad conditions, log only
    CoopPose::BoneFinder weak_bones_;  // design-boss-weak-points-0153: our boss's weak bone
    int weak_bone_lines_ = 0;
    CoopWeakPointLog::FlagReader weak_point_flags_;  // build-boss-weak-points-p0-0152: bosses' own flags, log only
    bool ocarina_probe_on_ = false;           // issue 152: LICHII_COOP_OCARINA_PROBE=1
    CoopOcarina::OcarinaProbe ocarina_probe_;
    CoopOcarina::HoldProbe ocarina_hold_probe_;
    u64 our_link_ = 0;                        // our Link's actor, from the last walk
    CoopLiftProbe::Timer lift_probe_;         // carry-chest-0130: the log-only probe (coop_lift_probe.h)
    bool lift_probe_event_ = false;           // (our Link's event running at the last probe step)
    std::vector<CoopWorld::WorldSync::Out::Word> sign_words_;  // SIGN_CUT words to write
    std::vector<CoopWorld::WorldSync::Out::BlockFix> block_fixes_;  // issue 147: blocks to fix
    std::vector<CoopWorld::WorldSync::Out::BlockFix> block_retry_;  // node not found or busy: next walk
    static constexpr int kBlockNodeTries = 20;
    std::optional<coop::protocol::Vec3> player_;  // our Link in the last walk
    // Issue 144: shared changes to actors near our Link wait while it is in an
    // event (coop_guard.h). Where each actor of the last walk was, kills and
    // hurts held back, and what was said about it.
    std::unordered_map<u64, std::pair<coop::protocol::Vec3, u64>> where_;  // place, who (hash and name)
    std::unordered_map<u64, u64> refused_who_;  // phase 3: address -> who first seen refused there, this event
    bool refused_said_ = false;                 // its log line said for this event
    CoopGuard::Held<LifeWrite> held_writes_{
        [](LifeWrite& kept, LifeWrite&& newer) { CoopGuard::MergeLife(kept, std::move(newer)); }};
    std::string guard_scene_;
    bool guard_said_ = false;
    // Row 98(2) trigger guards (coop_event_result.h, review-a38-5): a room event's asker asks it when the enemies its
    // trigger reads die, so another game's kill of the last one would make our asker ask that player's event here (a
    // replay that binds our Link). The event's keeper (its largest live kill actor, CoopEventResult::KillKeepers) is
    // neither killed nor removed by another game until our game has played the event; its kill is kept (one per
    // actor, the newest) and lands then, on the same actor. Our Link can still kill it: our own play. Rows 160/161:
    // an enemy our game owns is never a keeper (its death is decided here, a remote player's last hit too), and while
    // one of the event's enemies we own lives, no copy is the last one here: the owner of the last one plays it.
    std::map<u64, std::pair<LifeWrite, u64>> trigger_kept_;  // address -> the kill, the placement hash there
    std::map<u64, u64> trigger_kept_since_;  // address -> when its kill was first kept (crossing last kills)
    std::set<u64> owned_seen_;               // placement hashes our game owned in this scene (crossing last kills)
    std::map<u64, u64> owned_died_at_;       // of those, when our walk first saw it dead or gone
    // Row 160: kept kills whose actor went (a reload re-made the room): placement hash -> the kill, when first kept.
    std::map<u64, std::pair<LifeWrite, u64>> trigger_kept_gone_;
    std::map<u64, u8> trigger_kept_owner_;  // placement hash -> the player whose game's kill is kept here
    std::map<u64, u64> trigger_dead_;       // kill actors seen dead in this visit: placement hash -> that actor
    std::set<u64> trigger_redone_;          // re-made actors our game killed again (once each)
    std::map<u64, u64> land_wait_since_;    // address -> since when its landing kill waits for our key to come out
    // Run 20261120-145142: a kept kill landed (the killing blow replayed) and the owner's dead ObjectRemove, waiting
    // since, deleted the actor in the same walk, before its death ran: our room never counted it and never asked its
    // event. Every kill that lands here on a kill actor of an event our game has not played (another game's kill, a
    // kept one landing, a redo) holds other games' removes of that actor until its own death deleted it (it left our
    // walk) or our game played the event; kLandedHoldUs is only a safety cap, logged when it ends a hold.
    static constexpr u64 kLandedHoldUs = 8'000'000;
    std::map<u64, std::pair<u64, u64>> landed_hold_;  // address -> (safety cap, placement hash)
    std::set<u64> keeper_addresses_;                          // this walk's keepers (Place skips their removes)
    std::string keeper_scene_;
    // fix-owner-dodongo-lizalfos-chest-0152 (log only): what was said this visit of each enemy clear's kill actor
    // (CoopEventResult::EnemyClearFoes), by placement hash.
    std::map<u64, CoopEventResult::ClearFoe> clear_said_;
    std::set<u64> clear_copy_died_;  // fix-lizalfos-room-clear-guest-0152: the ones that died as another player's copy
    std::set<u64> clear_died_;  // fix-lockroom-clear-0152: kill actors of an enemy clear seen dead here, not alive again since
    // The follow keepers (CoopEventResult::FollowKeepers) of `scene` by our game's played flags; none before the game's
    // main is known.
    std::set<std::uint64_t> TriggerFollowKeepers(Core::System& system, const std::string& scene) const {
        if (main_ == 0) {
            return {};
        }
        CoopHook::EmulatorMemory memory(system.ApplicationMemory(), main_);
        coop::host::GameFlags flags(memory);
        return CoopEventResult::FollowKeepers(scene, [&flags](const std::string& e) {
            return flags.get_bool(CoopEventResult::PlayedHash(e)).value_or(false);
        });
    }
    void KeepTriggerKills(Core::System& system, const std::string& scene, const std::vector<Seen>& seen,
                          std::vector<LifeWrite>& writes, u64 now_us, const std::map<u8, u8>& statuses) {
        static const bool kept_shield_caller = [] {
            CoopSvc::AddCaller(kKeptShieldCallerOrder, [](CoopPuppet::Guest& guest, bool after_call,
                                                          std::uint64_t result, std::uint64_t /*now_ms*/) {
                return TheKeptShield().Next(guest, after_call, result, TheBossMain().load());
            });
            return true;
        }();
        (void)kept_shield_caller;
        const u8 self = sync_.Self();
        // Row 160: a scene visit ends with a scene change or our Game Over (DBNO out: nobody stood, every game
        // reloads and the group fights the room again). A reload of the same scene inside the visit (a revive's
        // respawn, a void-out) keeps the kept kills and the deaths seen here, by placement hash.
        const bool our_out = self != 0 && CoopDbno::StateOfPlayer(self) == CoopDbno::State::out;
        if (scene != keeper_scene_ || our_out) {
            keeper_scene_ = scene;
            trigger_kept_.clear();  // those actors are gone with the scene
            trigger_kept_since_.clear();
            trigger_kept_gone_.clear();
            trigger_kept_owner_.clear();
            trigger_dead_.clear();
            trigger_redone_.clear();
            land_wait_since_.clear();
            landed_hold_.clear();
            owned_seen_.clear();
            owned_died_at_.clear();
            clear_said_.clear();
            clear_died_.clear();
            clear_copy_died_.clear();
        }
        std::unordered_map<u64, u64> hash_at;  // address -> placement hash
        std::unordered_map<u64, u64> life_at;  // address -> its Life component
        std::set<u64> lives;                   // every Life component in this walk
        std::set<u64> alive;
        for (const Seen& s : seen) {
            hash_at.emplace(s.address, s.hash);
            if (s.life_component != 0) {
                life_at.emplace(s.address, s.life_component);
                lives.insert(s.life_component);
            }
            if (!s.life || s.life->life > 0) {
                alive.insert(s.hash);
            } else if (s.hash != 0 && s.hash != ~u64{0} && CoopEventResult::KillEventOf(scene, s.hash)) {
                trigger_dead_.insert_or_assign(s.hash, s.address);  // a kill actor seen dead here in this visit
            }
        }
        std::optional<CoopHook::EmulatorMemory> memory;
        std::optional<coop::host::GameFlags> flags;
        if (main_ != 0) {
            memory.emplace(system.ApplicationMemory(), main_);
            flags.emplace(*memory);
        }
        const auto played = [&flags](const std::string& e) {
            return flags && flags->get_bool(CoopEventResult::PlayedHash(e)).value_or(false);
        };
        // The removes held for a landed kill end on the real signal: its own death deleted the actor (gone from our
        // walk), or our game played its event; the safety cap is logged (it should not be what ends one).
        std::erase_if(landed_hold_, [&](const auto& h) {
            if (!hash_at.contains(h.first) || hash_at.at(h.first) != h.second.second) return true;  // its death ran
            const auto e = CoopEventResult::KillEventOf(scene, h.second.second);
            if (!e || played(std::string(*e))) return true;  // our room asked and played its event
            if (now_us >= h.second.first) {
                LOG_INFO(Core, "coop: dungeon: trigger: {:#x} still stands {} ms after its kill landed: another game's "
                               "remove of it goes ahead (safety cap)", h.second.second, kLandedHoldUs / 1000);
                return true;
            }
            return false;
        });
        // Row 160: a kept kill whose actor went (a reload re-made the room) waits by its placement hash; the re-made
        // actor of that hash takes it over, with the time it was first kept.
        for (auto it = trigger_kept_gone_.begin(); it != trigger_kept_gone_.end();) {
            const u64 hash = it->first;
            if (const auto e = CoopEventResult::KillEventOf(scene, hash); !e || played(std::string(*e))) {
                it = trigger_kept_gone_.erase(it);  // its event played here (or no event): nothing waits
                continue;
            }
            const auto s = std::find_if(seen.begin(), seen.end(), [&](const Seen& x) {
                return x.hash == hash && (!x.life || x.life->life > 0) && !trigger_kept_.contains(x.address);
            });
            if (s == seen.end()) {
                ++it;
                continue;
            }
            LOG_INFO(Core, "coop: dungeon: trigger: {:#x} is made again (a reload): its kept kill waits on the new "
                           "actor {:#x}", hash, s->address);
            it->second.first.address = s->address;
            trigger_kept_since_.insert_or_assign(s->address, it->second.second);
            trigger_kept_.insert_or_assign(s->address, std::make_pair(std::move(it->second.first), hash));
            it = trigger_kept_gone_.erase(it);
        }
        // Row 160: the group killed every kill actor of an event here (seen dead, or another game's kill kept), and a
        // reload made them again: the ones seen dead die again (our game's own death), the kept ones keep waiting.
        // Co-op idle (a host alone in the room) and solo: no kept kill, so no redo: the game's own refight.
        std::set<u64> dead;
        std::set<u64> kept_here;
        for (const auto& [h, a] : trigger_dead_) dead.insert(h);
        for (const auto& [a, k] : trigger_kept_) kept_here.insert(k.second);
        for (const auto& [h, k] : trigger_kept_gone_) kept_here.insert(h);
        const std::set<u64> redo = CoopEventResult::KillsToRedo(scene, dead, kept_here, played);
        std::vector<LifeWrite> redo_writes;
        for (const Seen& s : seen) {
            const auto d = trigger_dead_.find(s.hash);
            if (!redo.contains(s.hash) || d == trigger_dead_.end() || d->second == s.address ||
                (s.life && s.life->life <= 0) || trigger_kept_.contains(s.address) ||
                trigger_redone_.contains(s.address)) {
                continue;
            }
            LOG_INFO(Core, "coop: dungeon: trigger: {:#x} is made again (a reload) after the group killed its whole "
                           "room: it dies again here", s.hash);
            trigger_redone_.insert(s.address);
            alive.erase(s.hash);
            LifeWrite w;
            w.address = s.address;
            w.life = 0;
            redo_writes.push_back(std::move(w));
        }
        // Rows 160/161: the enemies our game owns (their death is decided here, a remote hit's too).
        std::set<u64> owned;
        for (const auto& [address, name] : sync_.Owned()) {
            if (const auto at = hash_at.find(address); at != hash_at.end()) {
                owned.insert(at->second);
                owned_seen_.insert(at->second);
            }
        }
        // fix-area-ability-unshared-enemy-0152: one out of the share (another kind in its owner's game) is ours too: only
        // our game decides its death, so while it lives no copy is the last one here and no kill is kept for it.
        for (const Seen& s : seen) {
            if (sync_.OtherKindHere(s)) {
                owned.insert(s.hash);
                owned_seen_.insert(s.hash);
            }
        }
        // fix-owner-dodongo-lizalfos-chest-0152 (log only): each enemy clear's kill actor as our walk shows it, one line
        // per change: our room's own clear (option A) plays only once each of them died HERE.
        if (flags) {
            std::unordered_map<u64, std::pair<bool, u64>> walk_of;  // placement hash -> (alive, address)
            for (const Seen& s : seen) {
                if (s.hash == 0 || s.hash == ~u64{0}) continue;
                // fix-lizalfos-room-clear-guest-0152: a copy whose owner said it died is dead for the group, also when it
                // refused the killing hit here or goes without a death (a joiner's): it counted as alive before.
                const bool up = (!s.life || s.life->life > 0) && !sync_.OwnerSaysDead(s.address);
                const auto [w, fresh] = walk_of.try_emplace(s.hash, up, s.address);
                if (!fresh && up && !w->second.first) w->second = {true, s.address};  // a live one of the hash wins
            }
            const auto seen_of = [&walk_of](std::uint64_t h) -> std::optional<bool> {
                const auto w = walk_of.find(h);
                return w == walk_of.end() ? std::nullopt : std::optional<bool>(w->second.first);
            };
            const auto foes = CoopEventResult::EnemyClearFoes(scene, seen_of, played);
            // fix-lockroom-clear-0152: the enemy clears every enemy of which is dead here (Setter::GivenUp replays
            // them when another player's played flag waits).
            for (const auto& f : foes) {
                if (f.state == CoopEventResult::ClearFoe::dead) clear_died_.insert(f.hash);
                if (f.state == CoopEventResult::ClearFoe::alive) clear_died_.erase(f.hash);
            }
            CoopEventResult::SetAllDead(scene, CoopEventResult::ClearsAllDead(foes, clear_died_));
            // fix-lizalfos-room-clear-guest-0152: the dead of them that were another player's (never ours, nor solo's;
            // Dark Link's clear reads another output of his), and the ones still standing here (Setter::GivenUp).
            CoopEventResult::DeadCopies dead_copies;
            for (const auto& f : foes) {
                if (f.state == CoopEventResult::ClearFoe::alive) clear_copy_died_.erase(f.hash);
                if (f.event == CoopEventResult::kFightClear) continue;
                if (const auto w = walk_of.find(f.hash);
                    f.state == CoopEventResult::ClearFoe::dead && w != walk_of.end()) {
                    const std::optional<u8> owner = sync_.OwnerOrDeathOwnerOf(w->second.second);
                    if (owner && *owner != 0 && *owner != self) clear_copy_died_.insert(f.hash);
                    const auto s = std::find_if(seen.begin(), seen.end(),
                                                [&w](const Seen& x) { return x.address == w->second.second; });
                    if (clear_copy_died_.contains(f.hash) && s != seen.end()) {
                        dead_copies.standing.push_back({std::string(f.event), f.hash, s->address, std::string(s->name),
                                                        s->position});
                    }
                }
                if (clear_copy_died_.contains(f.hash) && CoopEventResult::OnlyKills(f.event)) {
                    dead_copies.copies.emplace(f.event);
                }
            }
            CoopEventResult::SetDeadCopies(scene, std::move(dead_copies));
            for (const auto& f : foes) {
                const auto said = clear_said_.find(f.hash);
                const std::optional<CoopEventResult::ClearFoe> before =
                    said == clear_said_.end() ? std::nullopt : std::optional<CoopEventResult::ClearFoe>(said->second);
                if (before == f.state) continue;
                clear_said_.insert_or_assign(f.hash, f.state);
                const auto line = CoopEventResult::ClearFoeLine(f, before);
                if (!line) continue;
                std::string who;
                if (const auto w = walk_of.find(f.hash); w != walk_of.end()) {
                    const std::optional<u8> owner = sync_.OwnerOrDeathOwnerOf(w->second.second);
                    who = owned.contains(f.hash) ? " (ours)"
                          : owner && *owner != 0 ? " (a copy, player " + std::to_string(*owner) + "'s)"
                                                 : " (a copy, no owner named)";
                }
                LOG_INFO(Core, "coop: dungeon: clear: {}{}", *line, who);
            }
        }
        std::set<std::uint64_t> keepers;
        if (flags) {
            keepers = CoopEventResult::KillKeepers(
                scene, [&alive](std::uint64_t h) { return alive.contains(h); }, played,
                [&owned](std::uint64_t h) { return owned.contains(h); });
        }
        keeper_addresses_.clear();
        for (const auto& [a, h] : hash_at) {
            if (keepers.contains(h)) {
                keeper_addresses_.insert(a);
            }
        }
        // Row 160 (a): a game can play the event when its player is in our scene, its Link up (DBNO) and its game
        // neither dead nor in a load (CoopEventResult::AbleToPlay). Ours by our own state.
        const auto status_of = [&statuses](u8 p) -> u8 {
            const auto it = statuses.find(p);
            return it == statuses.end() ? 0 : it->second;
        };
        const auto able = [&](u8 p) {
            return CoopEventResult::AbleToPlay(p == self || sync_.InOurScene(p, now_us),
                                               CoopDbno::StateOfPlayer(p) == CoopDbno::State::up, status_of(p));
        };
        const std::vector<u8> in_scene = sync_.PlayersInOurScene(self, now_us);
        const bool we_decide = self != 0 && CoopEventResult::DeciderAmongAble(self, in_scene, able) == self;
        // Crossing last kills (review-dc-0118): two owners each killed their own last enemy of the event within one
        // round trip, so each game keeps the other's kill. After kCrossingUs the lowest-numbered of those owners lets
        // it land (CoopEventResult::CrossingKillLands): that one game plays the event, the others get its flags.
        for (const u64 h : owned_seen_) {
            if (!alive.contains(h)) owned_died_at_.try_emplace(h, now_us);
        }
        for (const auto& [address, kept] : trigger_kept_) {
            const auto since = trigger_kept_since_.find(address);
            if (since == trigger_kept_since_.end()) continue;
            const u64 kept_at = since->second;
            const auto ours_died = [&](std::uint64_t h) {
                const auto d = owned_died_at_.find(h);
                return d != owned_died_at_.end() &&
                       (d->second > kept_at ? d->second - kept_at : kept_at - d->second) <= CoopEventResult::kCrossingGapUs;
            };
            if (!keeper_addresses_.contains(address)) {
                continue;
            }
            std::optional<u8> owner = sync_.OwnerOrDeathOwnerOf(address);
            if (owner && *owner != 0) {
                trigger_kept_owner_.insert_or_assign(kept.second, *owner);
            } else if (const auto o = trigger_kept_owner_.find(kept.second); o != trigger_kept_owner_.end()) {
                owner = o->second;  // its actor was made again: the owner its kill came from
            }
            const bool owner_here = owner && able(*owner);
            if (!CoopEventResult::CrossingKillLands(scene, kept.second, now_us - kept_at, self, owner, ours_died,
                                                    owner_here, we_decide)) {
                continue;
            }
            LOG_INFO(Core, "coop: dungeon: trigger: the kill of {:#x} kept {} ms lands: {} (player {}), our game plays "
                           "the event", kept.second, (now_us - kept_at) / 1000,
                     owner_here ? "crossing last kills, ours is the lowest owner's number"
                                : "its owner cannot play it (gone from our scene, down, out or loading), we decide here",
                     owner.value_or(0));
            keeper_addresses_.erase(address);
        }
        // A kept kill whose actor is no keeper any more lands now, on the same actor, once our key is out of its Life
        // (row 160 (b)); one whose actor went waits by its placement hash for this visit.
        std::set<u64> landing;  // kept kills whose landing waits for our key to come out: still held as keepers
        for (auto it = trigger_kept_.begin(); it != trigger_kept_.end();) {
            if (keeper_addresses_.contains(it->first)) {
                ++it;
                continue;
            }
            const auto at = hash_at.find(it->first);
            if (at != hash_at.end() && at->second == it->second.second) {
                const auto life = life_at.find(it->first);
                if (life != life_at.end() && TheKeptShield().On(life->second)) {
                    const u64 since = land_wait_since_.try_emplace(it->first, now_us).first->second;
                    if (now_us - since < CoopEventResult::kKeptShieldWaitUs) {
                        // The key comes out first (the shield's next call). Run 20261120-144321: meanwhile the
                        // owner's dead ObjectRemove took the actor (no keeper skips it), so the kill never landed
                        // and our room never asked its event: the address stays a keeper until the kill lands.
                        landing.insert(it->first);
                        ++it;
                        continue;
                    }
                }
                LOG_INFO(Core, "coop: dungeon: trigger: the kill of {:#x} kept for its event lands now", at->second);
                sync_.Written(it->first, it->second.first.life, now_us);
                writes.push_back(std::move(it->second.first));
            } else {
                // Row 160 (run 20261120-132403): the kept kill was dropped here and the reload made the enemy alive.
                LOG_INFO(Core, "coop: dungeon: trigger: the kill of {:#x} kept for its event waits by its placement: {}",
                         it->second.second,
                         at == hash_at.end() ? "its actor is gone from our walk" : "another actor is at its address");
                const auto since = trigger_kept_since_.find(it->first);
                trigger_kept_gone_.insert_or_assign(
                    it->second.second,
                    std::make_pair(std::move(it->second.first),
                                   since != trigger_kept_since_.end() ? since->second : now_us));
            }
            land_wait_since_.erase(it->first);
            trigger_kept_since_.erase(it->first);
            it = trigger_kept_.erase(it);
        }
        keeper_addresses_.insert(landing.begin(), landing.end());
        std::erase_if(writes, [&](LifeWrite& w) {
            if (w.life > 0 || w.heal || w.test_kill || !keeper_addresses_.contains(w.address)) {
                return false;
            }
            const u64 hash = hash_at.at(w.address);
            if (!trigger_kept_.contains(w.address)) {
                LOG_INFO(Core, "coop: dungeon: trigger: another game's kill of {:#x} waits: the last enemy of a room "
                               "event our game has not played (its asker would ask the event here)", hash);
            }
            if (const auto o = sync_.OwnerOrDeathOwnerOf(w.address); o && *o != 0) {
                trigger_kept_owner_.insert_or_assign(hash, *o);
            }
            trigger_kept_since_.try_emplace(w.address, now_us);
            trigger_kept_.insert_or_assign(w.address, std::make_pair(std::move(w), hash));
            return true;
        });
        for (LifeWrite& w : redo_writes) {
            sync_.Written(w.address, w.life, now_us);
            writes.push_back(std::move(w));
        }
        // Every kill landing here this walk on a kill actor of an event our game has not played holds other games'
        // removes of that actor until its death ran (run 20261120-145142).
        for (const LifeWrite& w : writes) {
            if (w.life > 0 || w.heal || landed_hold_.contains(w.address)) continue;
            const auto at = hash_at.find(w.address);
            if (at == hash_at.end()) continue;
            if (const auto e = CoopEventResult::KillEventOf(scene, at->second); e && !played(std::string(*e))) {
                landed_hold_.emplace(w.address, std::make_pair(now_us + kLandedHoldUs, at->second));
            }
        }
        // Row 160 (b): every kept kill's copy that is still a keeper holds our key (no hit lands on it).
        std::set<u64> want;
        for (const auto& [address, kept] : trigger_kept_) {
            if (!keeper_addresses_.contains(address) || landing.contains(address)) continue;  // landing: key out
            if (const auto life = life_at.find(address); life != life_at.end() && life->second != 0) {
                want.insert(life->second);
            }
        }
        TheKeptShield().Want(std::move(want), std::move(lives));
    }
    // Row 97: the event's partners wait wherever they are (Sync::EventPartner).
    CoopGuard::Local GuardLocal(u64 now_us) const {
        // G1: near-by changes wait in our Link's event; the event's own actors in any event here.
        const bool any = TheLocalEvent().load();
        const bool ours = any && TheOwnEvent().load();
        CoopGuard::Local local{ours, player_,
                               [this, now_us](std::uint64_t a) { return sync_.EventPartner(a, now_us); }, any && !ours,
                               {}};
        // design-pause-run-v2 phase 3 (appendix D2): an actor the gate refused in this event, still the one first seen
        // refused at that address (a reused address does not follow), follows its owner. None refused (solo, option
        // off, the emulator, a None event, a kept event, a load): no function, every rule as before.
        if (!refused_who_.empty()) {
            local.follows = [this](std::uint64_t a) {
                const auto r = refused_who_.find(a);
                if (r == refused_who_.end()) return false;
                const auto w = where_.find(a);
                return w != where_.end() && w->second.second == r->second && CoopEventRefused::TheSet().Has(a);
            };
        }
        return local;
    }
    // design-pause-run-v2 phase 3 (appendix D3): after each walk's where_, the actor first seen refused at each address
    // in this event (its CoopGuard::Who), kept for the event; forgotten when no event runs here (and at a scene change).
    void NoteRefused() {
        if (!TheLocalEvent().load()) {
            if (refused_said_ && !refused_who_.empty()) {
                LOG_INFO(Core, "coop: objects: the event ended: {} actors the game left out of it followed their owners",
                         refused_who_.size());
            }
            refused_who_.clear();
            refused_said_ = false;
            return;
        }
        auto& set = CoopEventRefused::TheSet();
        if (set.Size() == 0) return;
        for (const auto& [address, place_who] : where_) {
            if (!refused_who_.contains(address) && set.Has(address)) {
                refused_who_.emplace(address, place_who.second);
            }
        }
        if (!refused_said_ && !refused_who_.empty() && TheOwnEvent().load()) {
            refused_said_ = true;
            LOG_INFO(Core, "coop: objects: our Link is in an event: {} actors the game left out of it follow their owners",
                     refused_who_.size());
        }
    }
    std::optional<coop::protocol::Vec3> Where(u64 address) const {
        const auto it = where_.find(address);
        if (it == where_.end()) {
            return std::nullopt;
        }
        return it->second.first;
    }
    std::optional<u64> HashAt(u64 address) const {
        const auto it = where_.find(address);
        if (it == where_.end()) {
            return std::nullopt;
        }
        return it->second.second;
    }
    int world_lines_ = 0;
    CoopWorld::FoliageProbe foliage_;
    // Issue 88 (docs/items.md, "Heart containers").
    s32 link_life_logged_ = -1;
    s32 link_max_logged_ = -1;
    s32 flag_max_logged_ = -1;
    s32 lower_logged_ = -1;   // row 238: the held value whose "already there" was logged (-1: none)
    bool hearts_to_link_ = true;  // LICHII_COOP_HEARTS_TO_LINK, on unless =0 (issue 88)
    bool most_follow_ = true;     // LICHII_COOP_MOST_FOLLOW, on unless =0 (design-copy-most-life-0142 P1)
    // PvP hurts being given to our Link (GivePvp, CoopPvp::FollowLife).
    std::vector<CoopPvp::PendingGive> pvp_;
    s32 pvp_life_ = -1;  // our Link's life at the last GivePvp (after its write); -1: none (a new scene)
    CoopPvp::LinkLifeWatch pvp_watch_;  // pairs a fall with its hit id across one read (GivePvp)
    std::uint32_t pvp_unnamed_ = 0;  // row 388: copy hits whose handle named nothing of ours (logged at powers of 2)
    std::uint32_t pvp_form_hits_ = 0;  // design-form-attack A3m: copy hits by our enemy form (shown, never sent)
    CoopPvpNative::DropNote pvp_drop_note_;  // fix-pvp-copy-drop-line-0144: step hits on no shown body's Life
    std::set<std::string_view> pvp_form_kinds_;  // the kinds whose copy hit was said (once per kind)
    std::uint32_t pvp_nut_flashes_ = 0;  // design-pvp-nut-stun: our nut flashes on copies
    std::uint32_t pvp_named_shots_ = 0;  // our arrows, seeds and boomerangs told by their record's word (NameOurShot)
    std::uint32_t pvp_hook_hits_ = 0;  // design-pvp-nut-stun phase 4: our hook's hits on copies (the N5 line)
    bool pvp_replay_ = true;  // LICHII_COOP_PVP_REPLAY=0: write the life only
    Core::Memory::Memory* memory_ = nullptr;  // set by Share for Collect
    bool cheat_ = false;
    bool share_ = false;

    // Present thread: the shared things this game owns (for coop_drops).
    auto OwnedNow() const { return sync_.Owned(); }
    bool pose_ = true;
    bool hurt_ = true;
    bool replay_ = false;
    bool wake_ = true;
    bool release_ = true;  // LICHII_COOP_OBJECTS_RELEASE=0 turns it off (issues 150, 157)
    bool wake_far_ = true;  // LICHII_COOP_OBJECTS_ASLEEP=0 turns it off (issue 101)
    std::size_t asleep_placed_ = 0;  // copy-frames placed in state 6 since the last log
    bool drive_ = false;
    u64 test_take_ = 0;
    u64 take_at_ = 0;
    int drive_mode_ = 0;

private:
    // The game is the right one; finds main once per process.
    bool Ready(Core::System& system) {
        auto* process = system.ApplicationProcess();
        if (process == nullptr || system.GetApplicationProcessProgramID() != kOcarinaProgramId) {
            return false;
        }
        const auto& build = system.GetApplicationProcessBuildID();
        if (std::memcmp(build.data(), kGameBuildId.data(), kGameBuildId.size()) != 0) {
            return false;
        }
        if (process != process_) {
            process_ = process;
            main_ = FindMain(system, process);
            actors_.clear();
            first_ = true;
            list_said_ = false;  // row 267: the list head once per game process
            names_.clear();
            stamps_.clear();
            no_area_.clear();
            rejoin_.ForgetAll();  // enemy-sync phase 2: another game's actors
            rejoin_scene_.clear();
            TheMover().ForgetReplayed();
            CoopCopyAwake::TheRule().Clear();   // design-enemy-copy-awake-0145 phase 2: another game's actors
            CoopCopyAwake::TheTable().Clear();
#ifdef COOP_HOOKSHOT
            CoopActorEvents::TheKeptDeaths().Clear();
#endif
            sync_.Reset();
            ForgetWolfos();
            ForgetFrees();
            digest_.Reset();
            world_.Reset();
            ForgetRoomClocks();
            ForgetGold();  // issue 89: a new game process, its own keys
            block_retry_.clear();
            ForgetBosses();
            boss_hit_ids_.clear();
            status_probe_.Forget();  // design-enemy-status-looks P0a
            hit_lives_.clear();
            pvp_life_ = -1;
            pvp_watch_.Reset();
            CoopProjectiles::TheOwnShots().Reset();
            CoopBossOrders::TheTable().Reset();  // row 222: its block and nodes were the old game's
            CoopBossShooter::TheTable().Reset();  // rows 222, 286: its block, templates and records too
            CoopBossFields::TheTable().Reset();   // fix-twinrova-field: its block too
            CoopBossLook::TheTable().Reset();     // fix-twinrova-beam: its block too
            CoopShieldShots::TheShields().Reset();  // twinrova-beam-both: its block and shields too
            CoopBrainState::TheTable().Reset();   // row 149: its block and blackboards too
            CoopShooterProbe::TheProbe().Reset();
            CoopBossShots::TheTable().Reset();   // its block and bosses were the old game's
            extras_.Reset();  // difficulty: that run's extra enemies are gone with it
            horde_.Reset();
            brood_.Reset();
            brood_params_.Forget();
            ganon_speed_.Forget();
            ganon_wait_.Forget();
            ganon_speed_said_.clear();
            CoopGanonHelpers::TheFastHelpers().Set({});
            brood_over_ = false;
            hands_.Reset();
            hands_go_.clear();
            hands_fight_ = hands_over_ = false;
            ganon_helpers_.Reset();
            CoopGanonHelpers::TheDives().Walk({}, 0);
            CoopBossAim::HeldPlayers().store(0, std::memory_order_relaxed);
            ganon_lowered_.clear();
            ganon_there_.clear();
            ganon_said_ = {};
            ganon_fights_.Forget();
            CoopBossPieces::TheFastGanons().Set({});  // his attacks are the game's own again
            CoopBossPieces::TheGanonDamage().store(100);
            CoopGanonRaid::ThePlayers().store(0);
            like_hold_.Forget();
            rogue_.Reset();  // Trial of Courage P0: the dev command's too
            CoopRoguePropGame::TheProps().Reset();
            CoopDrops::SetLocalPickups({});
            CoopHvGame::ForgetRaised();
            rogue_spots_.Reset();
            link_home_ = {};  // (its actor ids count from the start again)
            gs_items_.Clear();  // coop_gs_item.h: the old game's actors
            {
                ScrubsBox& box = TheScrubs();  // a new game run: its block is gone
                std::lock_guard lock(box.mutex);
                box.puzzle = CoopScrubs::Puzzle(ScrubsBox::HitAnimations());
                box.main = 0;
            }
            LOG_INFO(Core, "coop: objects: main at {:#x}", main_);
        }
        return true;
    }

    // The shared actors of one whole walk, with life and place. False when
    // the list changed under us (try the next frame).
    // room-objects (coop_switch_share.h): our timed switches' presses out, the others' held on ours.
    // g3-objects: a line with guard flags (a plug that also raises our event asker) is armed only once all of them
    // are on in our game (its asker can no longer fire: the hold gives the result, no replay). A load guard is read
    // here too; the Sharer keeps its value at the room's load (Seen::load_on).
    // Issue 194: an event asker of this walk stands at a place of one of 'asks' ('+'-joined) in 'scene'.
    bool AskerHere(const std::string& scene, std::string_view asks) const {
        for (const CoopLiveEvents::Place& p : CoopLiveEvents::Places()) {
            if (p.scene != scene) continue;
            bool named = false;
            for (std::string_view rest = asks; !rest.empty() && !named;) {
                const std::size_t cut = rest.find('+');
                named = rest.substr(0, cut) == p.event;
                rest = cut == std::string_view::npos ? std::string_view() : rest.substr(cut + 1);
            }
            if (!named) continue;
            constexpr float kNear2 = CoopLiveEvents::kAskerNearM * CoopLiveEvents::kAskerNearM;
            for (const auto& at : share_askers_) {
                const float dx = at[0] - p.x, dy = at[1] - p.y, dz = at[2] - p.z;
                if (dx * dx + dy * dy + dz * dz <= kNear2) return true;
            }
        }
        return false;
    }

    // switch-look: this walk's switches whose room event another player played while we were here. A switch that
    // writes its own OnState once told waits until our asker cannot ask the event (gone, or its guard flag on).
    void EventLooks(Core::System& system, const std::string& scene, bool others_here,
                    std::vector<CoopSwitchLook::Look>& looks) {
        auto& events = CoopSwitchLook::TheEvents();
        events.Begin();
        std::optional<CoopHook::EmulatorMemory> memory;
        const auto flag = [&](const std::string& name) {
            if (!memory) memory.emplace(system.ApplicationMemory(), main_);
            return coop::host::GameFlags(*memory).get_bool(coop::host::flag_hash(name));
        };
        const auto near = [](const std::array<float, 3>& a, const std::array<float, 3>& b, float m) {
            const float dx = a[0] - b[0], dy = a[1] - b[1], dz = a[2] - b[2];
            return dx * dx + dy * dy + dz * dz <= m * m;
        };
        for (const ShareSwitch& s : look_switches_) {
            for (const CoopEyeSwitch::Switch& line : CoopEyeSwitch::Switches()) {
                if (line.scene != scene || line.actor != s.name || !near(line.at, s.position, CoopEyeSwitch::kEyeAtM)) {
                    continue;
                }
                const auto played = flag("HavePlayedEvent." + std::string(line.event));
                // Not read: this switch is forgotten (End), so a later "played" is its first sight, never a press.
                if (!played || !events.Rose(s.address, line.event, *played, others_here)) continue;
                if (CoopSwitchLook::WaitsForAsker(CoopSwitchLook::KindOf(line.actor))) {
                    bool safe = std::ranges::none_of(share_askers_, [&](const auto& at) {
                        return near(at, line.asker_at, CoopLiveEvents::kAskerNearM);
                    });
                    for (const CoopEyeSwitch::Guard& g : CoopEyeSwitch::Guards()) {
                        if (safe) break;
                        safe = g.event == line.event && g.scene == scene && flag(std::string(g.flag)).value_or(false);
                    }
                    if (!safe) continue;
                }
                const CoopSwitchLook::Look look{s.address, line.actor};
                if (std::ranges::find(looks, look) == looks.end()) looks.push_back(look);
            }
        }
        events.End();
    }

    void SwitchShare(Core::System& system, Reader& r, const std::string& scene, u64 server_now_us,
                     std::vector<coop::protocol::Message>& send) {
        std::vector<CoopSwitchShare::Seen> seen;
        std::optional<CoopHook::EmulatorMemory> memory;
        const u64 link = OurLinkActor().value_or(0);
        const auto our_link_over = [&r, link](u64 actor) {
            if (link == 0) return false;
            const auto at = [&r](u64 a) {
                coop::protocol::Vec3 v{};
                for (std::size_t i = 0; i < 3; ++i) {
                    v[i] = r.Get<float>(a + kActorPosition + 4 * i).value_or(0.0f);
                }
                return v;
            };
            CoopLiftRide::Lift l;
            l.address = actor;
            l.position = at(actor);
            return !CoopLiftRide::Stood({l}, {at(link)}).empty();
        };
        // Our own player on the switch, and its plate not up: one answer for the share and the look.
        const auto our_link_on = [&r, &our_link_over](u64 actor) {
            return our_link_over(actor) &&
                   !CoopSwitchLook::ShowsUp(
                       CoopOcarina::AsSlotCommands([&r](u64 a) { return r.Get<u64>(a); }, actor));
        };
        for (const ShareSwitch& s : share_switches_) {
            for (const CoopRoomObjects::SwitchPlug* line : CoopRoomObjects::SwitchPlugsOf(scene, s.name, s.position)) {
                CoopSwitchShare::Seen v;
                v.line = line;
                v.address = s.address;
                bool load_guarded = false;
                for (const CoopRoomObjects::GuardFlag& guard : CoopRoomObjects::GuardFlags(*line)) {
                    load_guarded = load_guarded || guard.at_load;
                    if (!memory) memory.emplace(system.ApplicationMemory(), main_);
                    if (!coop::host::GameFlags(*memory).get_bool(coop::host::flag_hash(guard.flag)).value_or(false)) {
                        (guard.at_load ? v.load_on : v.armed) = false;
                    }
                }
                if (load_guarded && !line->asks.empty()) v.asker_here = AskerHere(scene, line->asks);  // issue 194
                const std::uint32_t key = CoopSwitchShare::PlugKey(line->plug) ^ 7u;
                if (const auto plugs = CoopLogicProbe::Read([&r](u64 a) { return r.Get<u64>(a); }, s.address)) {
                    for (const CoopLogicProbe::Plug& p : *plugs) {
                        if (p.key == key && p.type == CoopLogicProbe::kBool && p.value) {
                            v.on = *p.value != 0;
                            break;
                        }
                    }
                }
                if (line->plug == "OnState" && CoopLiftRide::IsStandSwitch(s.name)) {
                    v.others_weight = CoopLiftRide::TheStander().OthersOnly(s.address, v.on.value_or(true),
                                                                            our_link_on(s.address), SteadyNowMs());
                }
                seen.push_back(v);
            }
        }
        std::vector<coop::protocol::SwitchState> out;
        std::vector<std::string> notes;
        CoopSwitchShare::TheSharer().SetsPlugs(switch_share_mode_ == 1);  // issue 194: no re-pulse in probe mode
        const auto holds = CoopSwitchShare::TheSharer().Tick(scene, seen, !sync_.OthersHere(server_now_us).empty(),
                                                             sync_.Self(), SteadyNowMs(), out, notes, switch_away_);
        for (auto& m : out) {
            send.emplace_back(std::move(m));
        }
        if (switch_share_mode_ == 1) {
            auto& setter = CoopSwitchShare::TheSetter();
            setter.Want(holds, main_, SteadyNowMs());
            for (const auto& line : setter.TakeNotes()) {
                LOG_INFO(Core, "coop: {}", line);
            }
            if (torch_flame_on_) {  // sync-holes p6
                auto& flame = CoopTorchFlame::TheFlame();
                const auto held = CoopSwitchShare::TheSharer().TakeFlames();
                flame.Want(held, main_, SteadyNowMs());
                for (const auto& line : flame.TakeNotes()) {
                    LOG_INFO(Core, "coop: {}", line);
                }
                auto& look = CoopTorchLook::TheLook();  // timed-torch-seen
                look.Want(CoopSwitchShare::TheSharer().TakeTorchLooks(), held, main_, SteadyNowMs());
                for (const auto& line : look.TakeNotes()) {
                    LOG_INFO(Core, "coop: {}", line);
                }
            }
        }
        if (switch_share_mode_ == 1 && switch_look_on_) {
            auto looks = CoopSwitchShare::TheSharer().TakeLooks();
            EventLooks(system, scene, !sync_.OthersHere(server_now_us).empty(), looks);
            auto& looker = CoopSwitchLook::TheLooker();
            std::vector<CoopSwitchLook::Look> here;
            for (const ShareSwitch& s : share_switches_) here.push_back({s.address, s.name, our_link_over(s.address)});
            for (CoopSwitchLook::Look& look : looks) {  // our own player on it too: its let-go is not forced
                look.ours = look.ours || our_link_on(look.address);
            }
            looker.Want(looks, here, main_, SteadyNowMs());
            CoopCopyAwake::TheTable().PublishLooks(looker.Awake(SteadyNowMs()));  // its AI runs, so it reads what it is told
            for (const auto& line : looker.TakeNotes()) {
                LOG_INFO(Core, "coop: {}", line);
            }
        }
        for (const auto& line : notes) {
            LOG_INFO(Core, "coop: {}{}", line, switch_share_mode_ == 2 ? " (probe: not set)" : "");
        }
    }

    // Moving platforms (coop_platforms.h): our drivers' clocks out, the
    // owners' clocks into ours.
    void WritePlatformWord(Reader& r, const CoopPlatforms::PlatformSync::Write& w) {
        const u64 at = NodeWordAt(r, w.address, w.key).value_or(PlatformWordAt(r, w.address, w.key));
        if (at == 0 || memory_ == nullptr || !memory_->IsValidVirtualAddressRange(at, 4)) {
            return;
        }
        u32 bits = 0;
        std::memcpy(&bits, &w.value, 4);
        memory_->Write32(at, bits);
        CoopSmoothStats::Instance().PlatformWrite(w.drift_s, w.glide);  // design-sync-smoothness-0152 P0
        if (!w.glide && platform_lines_ < 200) {
            ++platform_lines_;
            LOG_INFO(Core, "coop: platforms: {:016x} {} {:.3f} -> {:.3f}", w.hash, CoopPlatforms::Where(w.key), w.was,
                     w.value);
        }
    }

    // sync-smoothness P4: a gliding platform's next nudge, every Present frame (the walk below is every two). The
    // drivers are the last walk's: one that is no longer that live actor (AwayHeld's test) is not written.
    void PlatformFrame(Core::System& system, const std::string& scene) {
        if (platforms_mode_ != 1 || !platforms_.Gliding()) {
            return;
        }
        Reader r(system.ApplicationMemory());
        memory_ = &system.ApplicationMemory();
        std::erase_if(platform_drivers_, [&r](const auto& d) {
            const auto state = r.Get<u32>(d.address + kActorState);
            return !state || *state < kStateKeptFirst || *state > kStateAsleep || r.Name(d.address) != d.name;
        });
        CoopPlatforms::PlatformSync::Out out;
        const auto read = [&r, this](const CoopPlatforms::PlatformSync::Driver& d,
                                     std::uint64_t key) -> std::optional<float> {
            const u64 at = NodeWordAt(r, d.address, key).value_or(PlatformWordAt(r, d.address, key));
            return at != 0 ? r.Get<float>(at) : std::nullopt;
        };
        platforms_.Frame(scene, CoopEvery::NowUs(), platform_drivers_, read, out);
        for (const auto& w : out.writes) {
            WritePlatformWord(r, w);
        }
    }

    void Platforms(Reader& r, const std::string& scene, u8 self, u64 server_now_us,
                   std::vector<coop::protocol::Message>& send) {
        {
            std::vector<coop::protocol::PlatformClock> in;
            {
                std::lock_guard lock(platforms_mutex_);
                in.swap(platforms_in_);
            }
            for (const auto& m : in) {
                platforms_.Receive(m);
            }
        }
        // Looping platforms' pause counters first (coop_counters.h): the
        // clock-word path below leaves their actors alone.
        Counters(r, scene, self, server_now_us, send);
        if (const auto& looping = counters_.CounterOwners(); !looping.empty()) {
            std::erase_if(platform_drivers_, [&](const auto& d) { return looping.contains(d.hash); });
        }
        std::erase_if(ground_nodes_, [this](const auto& e) {
            return std::none_of(platform_drivers_.begin(), platform_drivers_.end(),
                                [&e](const auto& d) { return d.address == e.first; });
        });
        const auto read = [&r, this](const CoopPlatforms::PlatformSync::Driver& d) {
            auto words = CoopWorld::SignProbe::Read([&r](u64 a) { return r.Get<u64>(a); }, d.address);
            if (!words.empty()) {
                if (const u64 slot = AsSlot0(r, d.address); slot != 0) {
                    if (const auto frame = r.Get<u32>(slot + kAsSlotFrame)) {
                        words[CoopPlatforms::Key(CoopPlatforms::kRegionAsFrame, 0)] = *frame;
                    }
                }
                if (const auto* hit = GroundNodeOf(r, d)) {
                    words.merge(CoopPlatforms::GroundNode::Words([&r](u64 a) { return r.Get<u64>(a); }, *hit));
                }
            }
            return words;
        };
        // Issue 194: the game's own ride state of each platform near our Link, its AI's bool plug
        // RideOnPlayer (CoopLogicProbe::Read; the plug's key is Murmur3 ^ 7): no clock write while he rides it.
        if (player_) {
            const std::vector<coop::protocol::Vec3> others = sync_.OthersHere(server_now_us);
            for (auto& d : platform_drivers_) {
                d.ride_plug.reset();  // read fresh each tick
                d.climb_plug.reset();
                d.other_on = std::any_of(others.begin(), others.end(), [&d](const coop::protocol::Vec3& o) {
                    return CoopPlatforms::PlatformSync::OnFootprint(d.position, o);
                });
                const float dx = d.position[0] - (*player_)[0];
                const float dy = d.position[1] - (*player_)[1];
                const float dz = d.position[2] - (*player_)[2];
                const float near_m = CoopPlatforms::PlatformSync::kNearM;
                if (dx * dx + dy * dy + dz * dz > near_m * near_m) {
                    continue;
                }
                const auto plugs = CoopLogicProbe::Read([&r](u64 a) { return r.Get<u64>(a); }, d.address);
                if (!plugs) {
                    continue;
                }
                const bool climb = CoopPlatforms::PlatformSync::ClimbWall(d.name);
                const std::uint32_t key = (climb ? CoopSwitchShare::PlugKey("IsClimbed") : CoopLiftRide::kRideOnPlayer) ^ 7u;
                for (const CoopLogicProbe::Plug& p : *plugs) {
                    if (p.key == key && p.type == CoopLogicProbe::kBool && p.value) {
                        (climb ? d.climb_plug : d.ride_plug) = *p.value != 0;
                        break;
                    }
                }
            }
        }
        if (player_) {  // the test's "place PLATFORM UP" (TestPlatformPlace)
            std::map<std::string, std::pair<float, std::array<float, 3>>> nearest;
            for (const auto& d : platform_drivers_) {
                const float dx = d.position[0] - (*player_)[0];
                const float dz = d.position[2] - (*player_)[2];
                const float m = dx * dx + dz * dz;
                const auto it = nearest.find(d.name);
                if (it == nearest.end() || m < it->second.first) {
                    nearest[d.name] = {m, {d.position[0], d.position[1], d.position[2]}};
                }
            }
            TestPlatformPlaces& places = ThePlatformPlaces();
            std::lock_guard lock(places.mutex);
            places.at.clear();
            for (const auto& [name, near] : nearest) {
                places.at[name] = near.second;
            }
        }
        CoopPlatforms::PlatformSync::Out out;
        platforms_.Tick(scene, self, CoopEvery::NowUs(), server_now_us, platform_drivers_, player_, read,
                        platforms_mode_ == 2, out);
        for (auto& m : out.send) {
            send.emplace_back(std::move(m));
        }
        for (const auto& w : out.writes) {
            WritePlatformWord(r, w);
        }
        floor_places_.clear();
        for (const auto& p : out.places) {
            Mover::Pose pose;
            pose.actor = p.address;
            std::copy(p.position.begin(), p.position.end(), pose.transform.begin());
            pose.velocity = std::array<float, 3>{p.velocity[0], p.velocity[1], p.velocity[2]};
            floor_places_.push_back(pose);
        }
        for (const auto& line : out.notes) {
            LOG_INFO(Core, "coop: platforms: {}", line);
        }
    }

    // The play-test bridge's snapshot of the world (coop_world_snapshot.h): every actor of the walk with its place,
    // and for the enemies their life; the nearest kept. The callers take it every 100 ms at most (world_every_);
    // `frame` is the bridge's game frame read before the walk began (a frame the actors may have moved past, never one
    // they have not reached). `names`: the walk's actors and names (names_, or solo_names_ in solo play).
    void PublishWorld(Reader& r, const std::optional<coop::protocol::Vec3>& player, u64 frame,
                      const std::unordered_map<u64, std::pair<std::string, u64>>& names, bool solo = false) {
        const auto began = std::chrono::steady_clock::now();
        std::vector<CoopWorldSnapshot::Candidate> in;
        in.reserve(names.size());
        for (const auto& [a, known] : names) {
            const auto at = r.Get<std::array<float, 3>>(a + kActorPosition);
            if (!at) {
                continue;
            }
            CoopWorldSnapshot::Candidate c;
            c.id = a;
            c.name = &known.first;
            c.pos = *at;
            if (CoopWorldSnapshot::KindOf(known.first) == CoopWorldSnapshot::Kind::enemy) {
                if (const auto value = LifeValue(r, a)) {
                    c.life = r.Get<s32>(value->first + 8);
                    c.max_life = r.Get<s32>(value->second + 8);
                }
            }
            if (const auto owner = sync_.OwnerOf(a)) {
                c.owner = *owner;
            }
            in.push_back(std::move(c));
        }
        std::optional<std::array<float, 3>> from;
        if (player) {
            from = std::array<float, 3>{(*player)[0], (*player)[1], (*player)[2]};
        }
        CoopWorldSnapshot::Snapshot snap;
        snap.actors = CoopWorldSnapshot::Select(in, from, CoopWorldSnapshot::kLimit);
        snap.frame = frame;
        snap.solo = solo;
        snap.taken_ms = SteadyNowMs();
        snap.cost_us = static_cast<u64>(
            std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - began).count());
        CoopWorldSnapshot::TheStore().Put(std::move(snap));
    }
    CoopEvery::Every world_every_{100'000};

public:
    // time-block-live: the walk's Song of Time signs with their shared Bools, for the svc caller.
    void TimeBlocks(Core::System& system) {
        if (!time_signs_.empty()) {
            CoopHook::EmulatorMemory memory(system.ApplicationMemory(), main_);
            coop::host::GameFlags flags(memory);
            for (CoopTimeBlock::Seen& s : time_signs_) {
                s.flag = flags.get_bool(CoopTimeBlock::FindSign(s.hash)->flag);
            }
        }
        CoopTimeBlock::TheSwitcher().Want(time_signs_, TheLocalEvent().load(), main_, SteadyNowMs());
        for (const CoopTimeBlock::Switcher::Told& t : CoopTimeBlock::TheSwitcher().TakeTold()) {
            LOG_INFO(Core, "coop: objects: Song of Time sign {} told to switch {} (another player's song)", t.hash,
                     t.active ? "on" : "off");
        }
    }

    // A randomizer's Gold Skulltula items with no session (coop_gs_item.h): the present thread, every frame. Nothing is
    // read of the actors but while one is known, in an event of our game and 3 s after it (the get event), or, 10 times a
    // second, while a seed that shuffles the Skulltulas is played (an ammo item with no room has no get event).
    // Only the module sets that flag: in an emulator build solo keeps the event's window alone. The module knows whether a
    // seed is played at all: with none, solo walks nothing.
public:
    void GsSolo(Core::System& system, bool event_running) {
        const u64 now = CoopEvery::NowUs();
        if (event_running) {
            gs_until_us_ = now + kGsAfterEventUs;
        }
#ifdef COOP_HOOKSHOT
        const bool seed = CoopShopSale::PlaysSeed();
#else
        const bool seed = true;  // (not known in an emulator build)
#endif
        if (!CoopGsItem::SoloWalks(!gs_items_.Empty(), CoopShopSale::SeedTokensElsewhere(), now < gs_until_us_, seed)) {
            gs_names_.clear();
            return;
        }
        if (!gs_every_.Due(now) || !Ready(system)) {
            return;
        }
        Reader r(system.ApplicationMemory());
        std::vector<u64> actors;
        if (!List(r, actors)) {
            return;
        }
        std::unordered_map<u64, std::pair<ActorStamp, std::string>> names;
        std::vector<GsFound> found;
        for (const u64 a : actors) {
            const u64 name_at = r.Ptr(a + kActorName).value_or(0);
            const ActorStamp stamp{name_at, name_at ? r.Get<u64>(name_at).value_or(0) : 0,
                                   r.Ptr(a + kActorPlacement).value_or(0)};
            const auto it = gs_names_.find(a);
            std::string name = it != gs_names_.end() && it->second.first == stamp ? std::move(it->second.second)
                                                                                  : r.Name(a);
            if (CoopGsItem::IsGsItem(name)) {
                found.push_back({a, name, stamp});
            }
            names.emplace(a, std::make_pair(stamp, std::move(name)));
        }
        gs_names_ = std::move(names);
        GsWalk(r, found);
    }
private:
    struct GsFound {
        u64 actor = 0;
        std::string name;
        ActorStamp stamp;
    };
    // The seed's Skulltula items (IsGsItem) of one whole walk (GsSolo's, or the session's Collect); the callers keep it to 10 a second.
    void GsWalk(Reader& r, const std::vector<GsFound>& found) {
        if (found.empty() && gs_items_.Empty()) {
            return;
        }
        const auto read_word = [&r](std::uint64_t at) { return r.Get<u64>(at); };
        std::unordered_set<u64> alive;
        std::vector<GsCaller::Ask> asks;
        for (const GsFound& f : found) {
            alive.insert(f.actor);
            CoopGsItem::Seen s;
            s.address = f.actor;
            s.name = f.name;
            s.stamp = StampWords(f.stamp);
            s.placement = f.stamp.placement ? r.Get<u64>(f.stamp.placement + kPlacementHash).value_or(0) : 0;
            const auto member = CoopEventMember::ReadMember(read_word, f.actor);
            const auto table = r.Ptr(f.actor + kActorComponents);
            const auto life = table ? r.Ptr(*table + CoopGsItem::kLifeSlot) : std::nullopt;
            const auto word = life ? r.Get<u32>(*life + CoopGsItem::kLifeWord) : std::nullopt;
            const auto refuse = life ? r.Get<std::uint16_t>(*life + CoopGsItem::kLifeRefuse) : std::nullopt;
            s.member_state = member.state;
            s.life_word = word.value_or(0);
            s.refuse = CoopGsItem::Refuses(refuse.value_or(0));
            s.awake = word && r.Get<u32>(f.actor + kActorState).value_or(0) == kStateAlive;
            s.ready = s.awake && member.member != 0 && refuse;
            if (const auto pickup = table ? r.Ptr(*table + CoopGsItem::kPickupSlot) : std::nullopt) {
                s.pickup = *pickup;
                s.pickup_owner = r.Get<u64>(*pickup + CoopGsItem::kPickupOwner).value_or(0);
                const auto flags = r.Get<u32>(*pickup + CoopGsItem::kPickupFlags);
                s.pickup_flags = flags.value_or(0);
                if (!flags) {
                    s.pickup = 0;
                }
            }
            const CoopGsItem::Want want = gs_items_.Step(s);
            if (want.remove) {
                world_.NotTaken(f.actor);  // its going is no take: the Skulltula comes back, here and for the others
            }
            if (want.ask || want.flag || want.remove) {
                asks.push_back({f.actor, f.stamp, want});
            }
        }
        gs_items_.Keep(alive);
        for (const std::string& line : gs_items_.TakeLines()) {
            LOG_INFO(Core, "coop: randomizer: {}", line);
        }
        if (!asks.empty()) {
            static const bool registered = [] {
                CoopSvc::AddCaller(CoopCallerOrders::kGsItem,
                                   [](CoopPuppet::Guest& guest, bool, std::uint64_t, std::uint64_t) {
                                       return TheGsCaller().Next(guest);
                                   });
                return true;
            }();
            (void)registered;
            TheGsCaller().Want(main_, std::move(asks));
        }
    }
    static constexpr u64 kGsAfterEventUs = 3'000'000;
    CoopGsItem::Items gs_items_;  // kept over a session's start and end, and over a scene change (it hangs on Link)
    CoopEvery::Every gs_every_{CoopGsItem::kWalkUs};
    u64 gs_until_us_ = 0;
    std::unordered_map<u64, std::pair<ActorStamp, std::string>> gs_names_;  // GsSolo's name cache

public:
    void PlaytestSoloWalk(Core::System& system) {
        if (CoopWorldSnapshot::TheStore().Enabled() && Ready(system)) {
            SoloWorld(system);
        }
    }
private:

    // The play-test bridge's world list in solo play: with no session the sharing walk (Collect) does not run, so
    // this light walk lists the actors by name and place for PublishWorld and nothing else (no sharing state is read
    // or kept; a session's first walk starts from its own empty cache). Names are cached by the walk's ActorStamp.
    // Our new arrow or seed is handed to a waiting test `aim` here too.
    void SoloWorld(Core::System& system) {
        if (!world_every_.Due(CoopEvery::NowUs())) {
            return;
        }
        const u64 frame = CoopWorldSnapshot::TheStore().Frame();
        Reader r(system.ApplicationMemory());
        std::vector<u64> actors;
        if (!List(r, actors)) {
            SoloSay("the actor list could not be read whole (changed under the read, or no manager)");
            return;
        }
        std::unordered_map<u64, std::pair<std::string, u64>> names;
        std::unordered_map<u64, ActorStamp> stamps;
        std::unordered_map<u64, std::string> anims;
        std::optional<coop::protocol::Vec3> player;
        bool link_seen = false;
        std::string player_like;
        for (const u64 a : actors) {
            const u64 name_at = r.Ptr(a + kActorName).value_or(0);
            const ActorStamp stamp{name_at, name_at ? r.Get<u64>(name_at).value_or(0) : 0,
                                   r.Ptr(a + kActorPlacement).value_or(0)};
            std::pair<std::string, u64> known;
            const auto it = solo_names_.find(a);
            const auto was = solo_stamps_.find(a);
            if (it != solo_names_.end() && was != solo_stamps_.end() && was->second == stamp) {
                known = std::move(it->second);
            } else {
                known.first = r.Name(a);
            }
            if (TheMover().AimOpen() && CoopTestInput::Aimable(known.first)) {  // test only (`aim`)
                if (const auto at = r.Get<std::array<float, 3>>(a + kActorPosition)) {
                    const u64 link = TheLinkActor().load();
                    TheMover().AimArrow(known.first, a, *at,
                                        link ? r.Get<std::array<float, 3>>(link + kActorPosition) : std::nullopt);
                }
            }
            if (known.first.starts_with("Player") && player_like.size() < 120) player_like += known.first + " ";
            if (known.first == "Player_Child" || known.first == "Player_Adult") {
                link_seen = true;
                if (const auto at = r.Get<std::array<float, 3>>(a + kActorPosition)) {
                    player = coop::protocol::Vec3{(*at)[0], (*at)[1], (*at)[2]};
                }
                // mcp-swim: the play-test state's motion read, solo (the BSA and the ride activity).
                const auto table = r.Ptr(a + kActorComponents);
                const auto bsa = table ? r.Ptr(*table + CoopDbno::Body::addr::kComponentBsa) : std::nullopt;
                SoloLinkBsaAtomic().store(bsa.value_or(0), std::memory_order_release);
                const auto anim = Animation(r, a);
                SoloLinkRidingAtomic().store(
                    anim ? (coop::host::activity_of(std::string_view(anim->name)) == coop::host::Activity::riding ? 1
                                                                                                                  : 0)
                         : -1,
                    std::memory_order_release);
            }
            // A test run waits on an enemy's or a boss's animation changes (a boss's attack starting and ending); with no
            // session the sharing walk that logs them does not run, so the same line comes from here.
            if (CoopWorldSnapshot::KindOf(known.first) == CoopWorldSnapshot::Kind::enemy) {
                if (const auto anim = Animation(r, a)) {
                    const auto last = solo_anims_.find(a);
                    if (last == solo_anims_.end() || last->second != anim->name) {
                        LOG_INFO(Core, "coop: objects: anim {} {:#x} '{}' (ours)", known.first, a, anim->name);
                    }
                    anims.emplace(a, anim->name);
                }
            }
            stamps.emplace(a, stamp);
            names.emplace(a, std::move(known));
        }
        solo_anims_ = std::move(anims);
        solo_names_ = std::move(names);
        solo_stamps_ = std::move(stamps);
        SoloSay(link_seen ? "our Link found" : fmt::format("no Player_Child/Player_Adult among {} actors (Player-like "
                                                           "names: [{}])", actors.size(), player_like));
        PublishWorld(r, player, frame, solo_names_, true);
    }
    // mcp-swim: the play-test state's own read of our Link (any thread, reads only, no walk state touched): needs no
    // session, no solo walk and no store. `why` says what is missing.
public:
    void ProbeLink(Core::System& system, u64 main, u64* bsa, int* riding, std::string* why) {
        Reader r(system.ApplicationMemory());
        std::vector<u64> actors;
        if (main == 0 || !ListActors(r, main, actors)) {
            *why = main == 0 ? "no game main base" : "the actor list could not be read whole";
            return;
        }
        for (const u64 a : actors) {
            const std::string name = r.Name(a);
            if (name != "Player_Child" && name != "Player_Adult") continue;
            const auto table = r.Ptr(a + kActorComponents);
            *bsa = (table ? r.Ptr(*table + CoopDbno::Body::addr::kComponentBsa) : std::nullopt).value_or(0);
            const auto anim = Animation(r, a);
            *riding = anim ? (coop::host::activity_of(std::string_view(anim->name)) == coop::host::Activity::riding
                                  ? 1 : 0)
                           : -1;
            *why = *bsa ? "" : "our Link found but its BSA pointer reads 0";
            return;
        }
        *why = fmt::format("no Player_Child/Player_Adult among {} actors", actors.size());
    }
private:
    // mcp-swim: one line each time the solo walk's state changes, so an empty motion read explains itself.
    void SoloSay(const std::string& why) {
        if (why == solo_said_) return;
        solo_said_ = why;
        LOG_INFO(Core, "coop: playtest: solo world walk: {}", why);
    }
    std::string solo_said_;
    std::unordered_map<u64, std::pair<std::string, u64>> solo_names_;  // SoloWorld's cache (solo play only)
    std::unordered_map<u64, ActorStamp> solo_stamps_;
    std::unordered_map<u64, std::string> solo_anims_;  // the animation each enemy played at the last solo walk

    // An enemy or a boss: its life is never written (the native rule), only changed by its game's own steps.
    bool NativeOnly(u64 actor) const {
        return NativeOnlyName(NameOf(actor));
    }

    std::string NameOf(u64 actor) const {
        const auto known = names_.find(actor);
        return known != names_.end() ? known->second.first : std::string("?");
    }
    std::size_t lives_lost_ = 0;  // enemy life changes no game step took (never written: lost)
    std::size_t lives_kept_ = 0;  // enemy life changes kept for a later Life step (asleep: GivenFate::keep)

    // The pause counters (coop_counters.h): the nodes the cave kept, read.
#ifdef COOP_HOOKSHOT
    // The game's own creates, deletes and hits (patch 0007), drained each
    // presented frame. First step: counted and said, per kind, against
    // what the walk sees, so one run shows the events are the game's own
    // (docs/hookshot.md "Actor events"); the walk still decides.
    void ActorEvents(u64 server_now_us) {
        std::size_t lost = 0;
        const auto events = CoopActorEvents::TheRing().Drain(&lost);
        actor_events_lost_ += lost;
        sync_.SetDeleteEvents(true);  // churn-b: off the walk with no delete request is away, not gone
        for (const auto& e : events) {
            switch (e.kind) {
            case CoopActorEvents::Kind::Create:
                ++actor_creates_;
                if ((e.flags & CoopActorEvents::kEventCast) != 0) {  // fix-scene-stuck-partner-0152
                    sync_.EventCastAsked(e.Name(), server_now_us);
                }
                if ((e.flags & CoopActorEvents::kStopped) != 0) {
                    ++actor_stops_;
                    if (actor_stop_lines_ < 10) {
                        ++actor_stop_lines_;
                        LOG_INFO(Core, "coop: actors: '{}' not made: a copy enemy's own shot, refused at the game's create "
                                       "request (the owner's comes as a copy)", e.Name());
                    }
                }
                if (actor_event_lines_ < 40 && (e.flags & CoopActorEvents::kOwn) == 0) {
                    ++actor_event_lines_;
                    float place[3] = {};
                    for (int i = 0; i < 3; ++i) {
                        const auto bits = static_cast<u32>(e.place[i]);
                        std::memcpy(&place[i], &bits, 4);
                    }
                    LOG_INFO(Core, "coop: actors: create '{}' from main+{:#x} at ({:.1f}, {:.1f}, {:.1f})", e.Name(),
                             e.from >= main_ && main_ != 0 ? e.from - main_ : e.from, place[0], place[1], place[2]);
                }
                break;
            case CoopActorEvents::Kind::Delete: {
                ++actor_deletes_;
                // (gone at the first walk without it; the game's own, not ours: an enemy of ours ended, Left)
                sync_.GameDeleted(e.a, server_now_us, (e.flags & CoopActorEvents::kOwn) != 0);
                NoteBossDeleted(e.a);  // (a boss body off the walk: removed, not away)
                const auto known = names_.find(e.a);
                if (known != names_.end()) {
                    SayBroodDelete(e, known->second.first);
                }
                if (actor_event_lines_ < 40 && known != names_.end()) {
                    ++actor_event_lines_;
                    LOG_INFO(Core, "coop: actors: {} {:#x} '{}' (reason {})",
                             (e.flags & CoopActorEvents::kOwn) != 0 ? "co-op deletes" : "the game deletes", e.a,
                             known->second.first, e.b);
                }
                break;
            }
            case CoopActorEvents::Kind::Damage:
                ++actor_hits_;
                actor_hit_sum_ += CoopActorEvents::Amount(e.b);
                if (step_hits_.size() < kStepHitsKept) {
                    step_hits_.emplace_back(e.a, CoopActorEvents::Amount(e.b));  // (for the Sync: StepHits)
                }
                break;
            case CoopActorEvents::Kind::Held:
                if (held_hits_.size() < kStepHitsKept) {
                    held_hits_.emplace_back(e.a, CoopActorEvents::Amount(e.b));  // (for the Sync: StepHits)
                }
                break;
            case CoopActorEvents::Kind::Refused:
                // enemy-late-kill: why its damage step never took our replayed hit (the lane's question):
                // the life flags (bits 3 and 12 also make the Life step skip its sum) and whether the replay
                // still waited (never taken) or was gone (taken without moving the hit id, or overwritten).
                if (hit_probe_on_ && hit_probe_lines_ < 40) {
                    ++hit_probe_lines_;
                    const auto actor = life_components_.find(e.a);
                    const u64 address = actor != life_components_.end() ? actor->second : 0;
                    LOG_INFO(Core, "coop: hit probe: {:#x} '{}': its Life step took the fall in place of our "
                                   "replayed hit, which {} (life flags {:#x})",
                             address, NameOf(address),
                             (e.flags & CoopActorEvents::kWithdrawn) != 0 ? "still waited: withdrawn"
                                                                          : "no longer waited",
                             e.from);
                }
                break;
            default:
                break;
            }
        }
        if (actor_events_said_us_ == 0) {
            actor_events_said_us_ = server_now_us;
        } else if (server_now_us >= actor_events_said_us_ + 10'000'000 &&
                   (actor_creates_ | actor_deletes_ | actor_hits_ | actor_events_lost_) != 0) {
            actor_events_said_us_ = server_now_us;
            const std::uint64_t passed = CoopActorEvents::StopsPassed().load(std::memory_order_relaxed);
            const std::uint64_t kept = CoopActorEvents::RevivesSkipped().load(std::memory_order_relaxed);
            const std::uint64_t again = CoopActorEvents::RevivesKeptSkipped().load(std::memory_order_relaxed);
            LOG_INFO(Core, "coop: actors: in 10 s the game asked {} creates ({} copies' shots refused), {} deletes, "
                           "{} hits (life {}), {} lost; owners' deaths past a copy's own life stops {}, past its "
                           "revive {} (later steps kept dead {})",
                     actor_creates_, actor_stops_, actor_deletes_, actor_hits_, actor_hit_sum_, actor_events_lost_,
                     passed, kept, again);
            actor_creates_ = actor_deletes_ = actor_hits_ = actor_events_lost_ = actor_stops_ = 0;
            actor_hit_sum_ = 0;
        }
    }
    // The game's hits since the last walk, by Life component, handed to the
    // Sync as this game's hits on its copies (Sync::GameHit) instead of the
    // life read falling. Not with LICHII_COOP_OBJECTS_HIT_REPLAY: there the
    // other players' hits are dealt by the game too and would come back.
    void StepHits(u64 server_now_us) {
        const bool on = CoopActorEvents::LifeStepSeen().load(std::memory_order_relaxed) && !replay_;
        if (on != sync_.LifeEvents()) {
            sync_.SetLifeEvents(on);
            LOG_INFO(Core, "coop: actors: hits on copies are {}", on ? "taken from the game's Life step (patch 0007)"
                                                                     : "read from the life falling");
        }
        for (const auto& [component, amount] : step_hits_) {
            const auto actor = life_components_.find(component);
            if (on && actor != life_components_.end()) {
                sync_.GameHit(actor->second, amount);
            }
        }
        step_hits_.clear();
        // fix-boss-held-hit-0144: with the hit replay too (the fall alone never shows what the hold at 1 cut).
        for (const auto& [component, cut] : held_hits_) {
            if (const auto actor = life_components_.find(component); actor != life_components_.end()) {
                sync_.GameHeld(actor->second, cut, server_now_us);
            }
        }
        held_hits_.clear();
        if (const std::size_t loose = sync_.LooseDrops(); loose != loose_said_) {
            LOG_INFO(Core, "coop: actors: {} life fell on copies with no Life step for it (counted as hits)",
                     loose - loose_said_);
            loose_said_ = loose;
        }
    }
    // A life change given to the Life step that no step took in kGivenWaitUs (the actor asleep or paused):
    // StaleGivenFate decides (objects_test). Anything but an enemy is taken back and written, as before. An
    // enemy's waits for its next Life step (enemy-late-kill, lane NEXT5b: a sleeping Deku Baba's copy lost its
    // owner's fall here and kept its full life), and the Sync keeps that fall from counting as our hit meanwhile.
    void StaleGiven(Core::Memory::Memory& memory, Reader& r, u64 now_us) {
        auto& steps = CoopActorEvents::TheLifeTable();
        std::erase_if(life_given_, [&](LifeGiven& g) {
            GivenAsk ask;
            ask.due = now_us >= g.at_us + kGivenWaitUs;
            if (!ask.due) {
                return false;
            }
            // (the actor's memory is read only while it is on the walk: off it, it may be freed)
            const auto stamp = stamps_.find(g.address);
            ask.on_walk = names_.contains(g.address) && stamp != stamps_.end() && stamp->second == g.stamp;
            if (ask.on_walk) {
                const auto table = r.Ptr(g.address + kActorComponents);
                const auto life = table ? r.Ptr(*table + kComponentLife) : std::nullopt;
                ask.same_component = life && *life == g.component;
            }
            ask.pending = steps.Pending(g.component);
            ask.native = ask.on_walk && NativeOnly(g.address);
            switch (StaleGivenFate(ask)) {
            case GivenFate::wait:
                return false;
            case GivenFate::gone:
                steps.Take(g.component);  // (removed, or another actor there now: nothing is written)
                if (g.kept) {
                    LOG_INFO(Core, "coop: objects: {:#x}: kept change dropped: the actor is gone ({} still waited)",
                             g.address, ask.pending);
                }
                return true;
            case GivenFate::taken:
                if (g.kept && g.pending > 0) {
                    kept_took_[g.address] += g.pending;  // (the walk has not read it yet: KeptTaken)
                }
                if (g.kept) {
                    LOG_INFO(Core, "coop: objects: {:#x} '{}': its Life step took the kept change {} ms after it "
                                   "was given",
                             g.address, NameOf(g.address), (now_us - g.at_us) / 1000);
                }
                return true;
            case GivenFate::keep:
                if (!g.kept) {
                    g.kept = true;
                    ++lives_kept_;
                    // build-enemy-copy-awake-p0c-0145 (design-enemy-copy-awake-0145 phase 0c): what our game reads of
                    // it (state, +0x30 word, range bits, placement, distance, animation), once per kind (read only;
                    // its memory only while on the walk).
                    const std::string kind = NameOf(g.address);
                    std::string how;
                    if (ask.on_walk &&
                        std::find(kept_how_kinds_.begin(), kept_how_kinds_.end(), kind) == kept_how_kinds_.end()) {
                        kept_how_kinds_.push_back(kind);
                        how = "; " + HowNow(r, g.address) + " (said once per kind)";
                    }
                    LOG_INFO(Core, "coop: objects: {:#x} '{}': its Life step did not take the change yet (asleep): "
                                   "{} kept for its next step ({} kept so far){}",
                             g.address, kind, ask.pending, lives_kept_, how);
                }
                g.pending = ask.pending;  // (KeptTaken)
                sync_.KeepGiven(g.address, ask.pending, now_us);
                return false;
            case GivenFate::write:
                break;
            }
            const s32 left = steps.Take(g.component);
            if (left != 0) {
                const auto value = LifeValue(r, g.address);
                if (value && memory.IsValidVirtualAddressRange(value->first + 8, 4) &&
                    r.Get<s32>(value->first + 8).value_or(g.life) > g.life) {
                    memory.Write32(value->first + 8, static_cast<u32>(g.life));
                    LOG_INFO(Core, "coop: objects: {:#x} '{}': its Life step did not take the change: life written {}",
                             g.address, NameOf(g.address), g.life);
                }
            }
            return true;
        });
    }
    // What our game reads of an actor on the walk (state, +0x30 word, range bits, placement, distance, animation):
    // CoopBossNative::PresentHow's words. Read only, and only while the actor is on the walk.
    std::string HowNow(Reader& r, u64 address) {
        coop::protocol::Vec3 at{};
        for (std::size_t i = 0; i < 3; ++i) {
            at[i] = r.Get<float>(address + kActorPosition + 4 * i).value_or(0.0f);
        }
        const auto anim = AnimationAt(r, address, 0, false, CoopNpcAnim::kSlotPlayFrame);
        CoopBossNative::SleepRead sleep = CoopBossNative::ReadSleep(
            address, [&](u64 a) { return r.Get<u32>(a); }, [&](u64 a) { return r.Get<u64>(a); });
        ReaderGuest guest(r);
        sleep.requests = RequestsText(guest, address);  // build-enemy-copy-awake-p2-0145 (the calc skip's key)
        return CoopBossNative::PresentHow(
            r.Get<u32>(address + kActorState), sleep,
            player_ ? std::optional<float>(Apart(*player_, at)) : std::nullopt,
            anim ? std::string_view(anim->name) : std::string_view{});
    }
    // fix-owner-hit-not-taken-0144: a test hit's direct hurt given to the Life step (WriteLife) that its step has
    // not run for in kGivenWaitUs says so once, and says when it is taken (TestHitWatch; log only).
    void TestHitsWalk(Reader& r, u64 now_us) {
        auto& steps = CoopActorEvents::TheLifeTable();
        const auto said = test_hits_.Walk(
            now_us,
            [&](const TestHitEntry& e) {
                const auto stamp = stamps_.find(e.address);
                if (!names_.contains(e.address) || stamp == stamps_.end() ||
                    StampWords(stamp->second) != e.stamp) {
                    return false;  // (off the walk: its memory may be another's; not read)
                }
                const auto table = r.Ptr(e.address + kActorComponents);
                const auto life = table ? r.Ptr(*table + kComponentLife) : std::nullopt;
                return life && *life == e.component;
            },
            [&](u64 component) { return steps.Pending(component); });
        for (const auto& s : said) {
            const auto& e = s.entry;
            if (s.say == TestHitSay::not_run) {
                LOG_INFO(Core, "coop: test {} {} {:#x}: its Life step has not run in {} ms: the game does not update "
                               "it now ({}); {} waits for its next step",
                         e.kill ? "kill" : "hit", NameOf(e.address), e.address, s.waited_us / 1000,
                         HowNow(r, e.address), e.amount);
            } else if (s.say == TestHitSay::taken) {
                LOG_INFO(Core, "coop: test {} {} {:#x}: taken after {} ms", e.kill ? "kill" : "hit", NameOf(e.address),
                         e.address, s.waited_us / 1000);
            }
        }
    }
    static std::array<u64, 3> StampWords(const ActorStamp& s) { return {s.name, s.head, s.placement}; }
    TestHitWatch test_hits_;
    struct LifeGiven {
        u64 component = 0;
        u64 address = 0;
        s32 life = 0;
        u64 at_us = 0;
        bool kept = false;  // an enemy's, kept for its next Life step (GivenFate::keep)
        ActorStamp stamp;   // the actor's when given: another stamp at the address is another actor (GivenAsk)
        // fix-copy-asleep-hit-doubled-0144: while kept, its Pending as last seen (StaleGiven, WriteLife, the walk):
        // what its Life step took when Pending reads 0 (KeptTaken).
        s32 pending = 0;
    };
    // fix-copy-asleep-hit-doubled-0144: what a Life step took of a kept change, found by StaleGiven ('taken') before
    // the actor's walk read it: the walk drains it (KeptTaken).
    std::map<u64, s32> kept_took_;
    // fix-copy-asleep-hit-doubled-0144: what the actor's Life step took of a change kept for it since the last walk
    // (its kept give's Pending went to 0), read before its life: Seen::kept_taken, its owner's fall, no hit of ours.
    s32 KeptTaken(Reader& r, u64 a) {
        s32 took = 0;
        if (const auto stashed = kept_took_.find(a); stashed != kept_took_.end()) {
            took = stashed->second;
            kept_took_.erase(stashed);
        }
#ifdef COOP_HOOKSHOT
        const auto g = std::find_if(life_given_.begin(), life_given_.end(),
                                    [&](const LifeGiven& x) { return x.address == a && x.kept && x.pending > 0; });
        if (g != life_given_.end()) {
            const auto stamp = stamps_.find(a);
            const auto table = r.Ptr(a + kActorComponents);
            const auto life = table ? r.Ptr(*table + kComponentLife) : std::nullopt;
            if (stamp != stamps_.end() && stamp->second == g->stamp && life && *life == g->component) {
                const s32 now = CoopActorEvents::TheLifeTable().Pending(g->component);
                if (now > 0) {
                    g->pending = now;
                } else if (now == 0) {
                    took += g->pending;
                    g->pending = 0;  // (StaleGiven erases it as taken)
                }
            }
        }
#else
        (void)r;
#endif
        if (took > 0) {
            LOG_INFO(Core, "coop: objects: {:#x} '{}': its Life step took the kept change ({}): its owner's fall, not a "
                           "hit of ours",
                     a, NameOf(a), took);
        }
        return took;
    }
    // Has the enemy's own damage step seen the hit we replayed last on this Life component? (The Replayer's own
    // table: the replay its LIFE_STEP hook saw the step take reached our last write; our ids only grow. No game
    // word holds an id of ours, replay-handle-0122.) True when we never replayed one.
    static_assert(CoopActorEvents::kLifeAttackerId == CoopHitReplay::kLifeAttackerId &&
                  CoopActorEvents::kLifeLastRecordId == CoopHitReplay::kLifeLastRecordId &&
                  CoopActorEvents::kLifeRecordId == CoopHitReplay::kHitRecord + 4 * CoopHitReplay::kRecIdAgain &&
                  CoopActorEvents::kLifeRecordPresent == CoopHitReplay::kHitRecord + 4 * CoopHitReplay::kRecPresent &&
                  CoopActorEvents::kNoHitId == CoopHitReplay::kNoId);
    bool ReplaySeen(Reader&, u64 life) const {
        const u32 ours = TheMover().ReplayedId(life);
        if (ours == CoopActorEvents::kNoHitId) {
            return true;
        }
        return CoopActorEvents::HitIdReached(TheMover().TakenId(life), ours);
    }
    std::string life_scene_;
    // fix-life-step-give-refused-0144: changes the Life step table refused in this scene (LifeRefusedEnd says the total).
    std::size_t life_refused_ = 0;
    static constexpr std::size_t kLifeRefusedEvery = 32;
    void LifeRefusedEnd(const char* why) {
        if (life_refused_ > 1 && life_refused_ % kLifeRefusedEvery != 0) {
            LOG_WARNING(Core, "coop: objects: the game's Life step table refused {} changes in all ({})",
                        life_refused_, why);
        }
        life_refused_ = 0;
    }
    static constexpr std::size_t kStepHitsKept = 4096;
    static constexpr u64 kGivenWaitUs = 250'000;
    std::vector<std::pair<u64, s32>> step_hits_;
    std::vector<std::pair<u64, s32>> held_hits_;  // what a held boss copy's Life step cut (CoopActorEvents Kind::Held)
    std::vector<LifeGiven> life_given_;
    std::size_t loose_said_ = 0;
    std::size_t actor_creates_ = 0;
    std::size_t actor_stops_ = 0;
    std::size_t actor_stop_lines_ = 0;
    std::size_t actor_deletes_ = 0;
    std::size_t actor_hits_ = 0;
    std::size_t actor_events_lost_ = 0;
    std::int64_t actor_hit_sum_ = 0;
    std::size_t actor_event_lines_ = 0;
    u64 actor_events_said_us_ = 0;
#endif

    void Counters(Reader& r, const std::string& scene, u8 self, u64 server_now_us,
                  std::vector<coop::protocol::Message>& send) {
        u64 ring = 0;
        {
            CounterRingBox& box = TheCounterRing();
            std::lock_guard lock(box.mutex);
            if (box.main != main_) {
                // A new game boot in this process: a new ring for its heap (review).
                box.ring = 0;
                box.asked = false;
                box.allocating = false;
                counter_nodes_.clear();
                counter_places_.clear();  // PR 279 review M2: a placement is kept only while its node is
                counter_others_.Clear();
                ring_count_seen_ = 0;
#ifdef COOP_HOOKSHOT
                CoopCounters::TheHostRing().Clear();
                ring_count_seen_ = CoopCounters::TheHostRing().Count();
                LifeRefusedEnd("the game's heap was made again");
                CoopActorEvents::TheLifeTable().Clear();  // (another heap's components)
                test_hits_.Clear();  // fix-owner-hit-not-taken-0144 (what waited there is gone with them)
                CoopDifficulty::TheKinds().Clear();
                CoopActorEvents::TheRing().Forget();
                CoopWorld::TheNodeStarts().Clear();  // (patch 0029: another heap's nodes)
#endif
                CoopDbno::SetOurLifeComponent(0);  // down but not out: until our Link is seen again
            }
            box.main = main_;
            ring = box.ring;
        }
        {
            std::vector<coop::protocol::PlatformCounter> in;
            {
                std::lock_guard lock(platforms_mutex_);
                in.swap(counters_in_);
            }
            for (const auto& m : in) {
                counters_.Receive(m);
            }
        }
        if (scene != counter_scene_) {
            counter_scene_ = scene;  // a new scene: its actors are new
            counter_probe_lines_ = 0;
            counter_probe_said_.clear();
            counter_places_.clear();
            counter_nodes_.clear();
            counter_others_.Clear();
        }
        counter_others_.Keep([this](std::uint64_t actor) { return names_.contains(actor); });
        // design-looping-movers-phase-0143: every ExecuteGenericCounter* class (CoopCounters::kCounterClasses), not
        // only the plain one: the Fire Temple floor's waits are ExecuteGenericCounterByPlug nodes, which this read
        // used to resolve to actor 0 and throw away.
        const auto actor_of = [&](u64 node, u64* graph_out, const CoopCounters::CounterClass** class_out = nullptr) -> u64 {
            const u64 vtable = r.Get<u64>(node).value_or(0);
            const CoopCounters::CounterClass* cls =
                vtable > main_ ? CoopCounters::ClassOf(vtable - main_) : nullptr;
            const u64 graph = cls != nullptr ? r.Get<u64>(node + CoopCounters::kNodeGraph).value_or(0) : 0;
            const u64 mid = graph ? r.Get<u64>(graph + CoopCounters::kGraphOwner).value_or(0) : 0;
            if (graph_out != nullptr) {
                *graph_out = graph;
            }
            if (class_out != nullptr) {
                *class_out = cls;
            }
            return mid ? r.Get<u64>(mid + CoopCounters::kOwnerActor).value_or(0) : 0;
        };
        std::size_t named_new = 0;
#ifdef COOP_HOOKSHOT
        const bool have_ring = true;  // (the world hook's, in our memory)
        (void)ring;
#else
        const bool have_ring = ring != 0;
#endif
        if (have_ring) {
            std::array<u64, CoopCounters::kRingNodes> entries{};
#ifdef COOP_HOOKSHOT
            const u32 count = CoopCounters::TheHostRing().Read(entries);
#else
            for (std::size_t i = 0; i < entries.size(); ++i) {
                entries[i] = r.Get<u64>(ring + 8 + 8 * i).value_or(0);
            }
            const u32 count = r.Get<u32>(ring).value_or(0);
#endif
            // Starts since the last look: more than the ring holds and some were lost.
            const u32 since = count - ring_count_seen_;
            ring_count_seen_ = count;
            ring_starts_ += since;
            if (since > CoopCounters::kRingNodes) {
                ++ring_overruns_;
            }
            for (const u64 node : CoopCounters::RingNodes(entries)) {
                if (counter_nodes_.size() < 512 && !counter_nodes_.contains(node) &&
                    !(counter_others_.Contains(node) && counter_others_.Skip(node, actor_of(node, nullptr)))) {
                    counter_nodes_.insert(node);
                    ++named_new;
                }
            }
        }
        std::vector<CoopCounters::Seen> seen;
        for (auto it = counter_nodes_.begin(); it != counter_nodes_.end();) {
            const u64 node = *it;
            u64 graph = 0;
            const CoopCounters::CounterClass* cls = nullptr;
            const u64 actor = actor_of(node, &graph, &cls);
            const auto known = actor ? names_.find(actor) : names_.end();
            if (known == names_.end()) {
                counter_places_.erase(node);  // review M2: a reused address must not keep another lift's placement
                it = counter_nodes_.erase(it);  // gone, reused, or its actor left the walk
                continue;
            }
            if (!CoopCounters::IsPlatformOwner(known->second.first)) {
                // An enemy's, an NPC's, Link's: not read again while it is
                // that actor's (CoopCounters::OtherNodes).
                counter_others_.Add(node, actor);
                counter_places_.erase(node);
                it = counter_nodes_.erase(it);
                continue;
            }
            CoopCounters::Seen s;
            s.node = node;
            s.owner_name = known->second.first;
            s.owner_hash = known->second.second;
            s.remaining = r.Get<float>(node + CoopCounters::kNodeRemaining).value_or(0.0f);
            s.duration = r.Get<float>(node + CoopCounters::kNodeDuration).value_or(0.0f);
            if (cls == nullptr || !cls->lined_up) {
                // A counter class only the probe names (CoopCounters::kCounterClasses): one line, then left alone.
                std::array<float, 3> at{};
                for (std::size_t i = 0; i < 3; ++i) {
                    at[i] = r.Get<float>(actor + kActorPosition + 4 * i).value_or(0.0f);
                }
                if (cls != nullptr && counter_probe_lines_ < CoopCounters::kProbeLines) {
                    ++counter_probe_lines_;
                    LOG_INFO(Core, "coop: counters: probe: {}",
                             CoopCounters::ProbeLine(cls->name, s.owner_name, s.owner_hash, s.duration, s.remaining,
                                                     at, -1.0f));
                }
                counter_others_.Add(node, actor);
                counter_places_.erase(node);
                it = counter_nodes_.erase(it);
                continue;
            }
            ++it;
            // A by-plug node times both waits (90 / 60 frames on the Fire Temple floor): one key for both.
            s.key = CoopCounters::KeyOf(s.owner_hash, CoopCounters::KeyLength(cls, s.duration), node, graph);
            // Which wait it is at, and whether its own logic moves it (report 138's review): from its placement in
            // the room table, the same in every game. The placement is found once per node (kept for the scene),
            // by its horizontal place: a lift moves up and down, and Dodongo's three are 15 m apart, so its height
            // never makes it look like another one. No placement known: no wait (the period rule only).
            std::array<float, 3> at{};
            for (std::size_t i = 0; i < 3; ++i) {
                at[i] = r.Get<float>(actor + kActorPosition + 4 * i).value_or(0.0f);
            }
            auto [placed, fresh_node] = counter_places_.try_emplace(node, nullptr);
            if (fresh_node) {
                float best = 0.0f;
                for (const CoopRoomObjects::Placement& p : CoopRoomObjects::Placements()) {
                    if (!CoopRoomObjects::InScene(p.scene, scene) || p.name != s.owner_name) {
                        continue;
                    }
                    const float dx = at[0] - p.place[0];
                    const float dz = at[2] - p.place[2];
                    if (placed->second == nullptr || dx * dx + dz * dz < best) {
                        placed->second = &p;
                        best = dx * dx + dz * dz;
                    }
                }
            }
            if (const CoopRoomObjects::Placement* p = placed->second) {
                float d2 = 0.0f;
                for (std::size_t i = 0; i < 3; ++i) {
                    d2 += (at[i] - p->place[i]) * (at[i] - p->place[i]);
                }
                s.home_m = std::sqrt(d2);
                s.wait = d2 <= CoopCounters::kHomeM * CoopCounters::kHomeM ? 0 : 1;
                // Row 164: only a player's own input (a rider, a player sensor) keeps it out; a shared switch's
                // input (Dodongo's shortcut lift, IsShortCutMove) runs the same in every game: lined up once it loops.
                s.driven = CoopRoomObjects::PlayerDriven(p->why);
                s.switched = !p->why.empty() && !s.driven;
            }
            // Phase 0 (log only, at most kProbeLines a scene): a node of a class other than the plain one, at each
            // length it is seen with (the Fire floor: 90 at home, 60 at the far end), and a plain one of an Obj_
            // with no placement (none known now: the hookshot float floor has its placement since phase 2).
            if (counter_probe_lines_ < CoopCounters::kProbeLines &&
                (cls->vtable != CoopCounters::kNodeVtable || placed->second == nullptr)) {
                u32 length_bits = 0;
                std::memcpy(&length_bits, &s.duration, 4);
                if (counter_probe_said_.insert(node ^ (static_cast<u64>(length_bits) << 32)).second &&
                    (cls->vtable != CoopCounters::kNodeVtable || counter_probe_said_.insert(node).second)) {
                    ++counter_probe_lines_;
                    LOG_INFO(Core, "coop: counters: probe: {}",
                             CoopCounters::ProbeLine(cls->name, s.owner_name, s.owner_hash, s.duration, s.remaining,
                                                     at, s.home_m));
                }
            }
            seen.push_back(std::move(s));
        }
        // What the ring caught, every 10 s while a platform counter is near
        // (the 2026-11-12 run had no counter line at all; this says why).
        if (have_ring && counter_lines_ < 60 &&
            (counter_said_us_ == 0 || server_now_us >= counter_said_us_ + 10'000'000)) {
            counter_said_us_ = server_now_us;
            ++counter_lines_;
            std::string platforms;
            for (std::size_t i = 0; i < seen.size() && i < 6; ++i) {
                platforms += fmt::format(" {} {:.1f}/{:.1f}", seen[i].owner_name, seen[i].remaining,
                                         seen[i].duration);
            }
            LOG_INFO(Core,
                     "coop: platforms: pause counters: {} starts in 10 s ({} looks overran the ring), "
                     "{} new nodes now, {} platform nodes, {} other actors' nodes, {} looping:{}",
                     ring_starts_, ring_overruns_, named_new, seen.size(), counter_others_.Size(),
                     counters_.LoopingOwners().size(), platforms);
            ring_starts_ = 0;
            ring_overruns_ = 0;
        }
        // design-looping-movers-phase-0143 P0 lines 3 and 4 (log only, coop_mover_probe.h): the spikes' rail nodes and
        // the rock spawners' nodes, their stepping words, turns and wraps, and the rocks made.
        // Not gated on Full(): Look starts over on a new scene (its own check), so a scene that filled the lines must
        // not keep every later scene's lines out.
        if (server_now_us >= mover_probe_due_us_) {
            mover_probe_due_us_ = server_now_us + CoopMoverProbe::kLookEveryUs;
            std::vector<CoopMoverProbe::Actor> movers;
            for (const auto& [address, named] : names_) {
                if (CoopMoverProbe::KindOf(named.first) || CoopMoverProbe::IsRock(named.first)) {
                    movers.push_back({address, named.first, named.second});
                }
            }
            for (const std::string& line : mover_probe_.Look([&r](u64 a) { return r.Get<u64>(a); }, main_, scene,
                                                             server_now_us, movers)) {
                LOG_INFO(Core, "coop: platforms: probe: {}", line);
            }
        }
        CoopCounters::CounterSync::Out out;
        counters_.Tick(scene, self, server_now_us, seen, platforms_mode_ == 2, out, counter_away_);
        for (auto& m : out.send) {
            send.emplace_back(std::move(m));
        }
        for (const auto& w : out.writes) {
            if (platforms_mode_ == 2 || memory_ == nullptr ||
                !memory_->IsValidVirtualAddressRange(w.node + CoopCounters::kNodeRemaining, 4)) {
                continue;  // LICHII_COOP_PLATFORMS=probe: logged, not written
            }
            u32 bits = 0;
            std::memcpy(&bits, &w.remaining, 4);
            memory_->Write32(w.node + CoopCounters::kNodeRemaining, bits);
        }
        for (const auto& line : out.notes) {
            LOG_INFO(Core, "coop: platforms: {}", line);
        }
    }

    // design-door-open-seen-0142: the table's doors loaded now (from the walk's names), our Link and the others in
    // our scene, to CoopDoorSeen; its messages go out with this share, its plays go to the Mover in Place.
    void DoorsSeen(Reader& r, const std::string& scene, u64 server_now_us, std::vector<coop::protocol::Message>& send) {
        if (scene != doors_scene_) {
            doors_scene_ = scene;
            doors_.Reset();
            doors_here_said_ = ~std::size_t{0};
        }
        std::vector<coop::protocol::DoorPlay> in;
        {
            std::lock_guard lock(doors_mutex_);
            in.swap(doors_in_);
        }
        for (const auto& m : in) {
            doors_.Receive(m, server_now_us);
        }
        std::vector<CoopDoorSeen::Door> doors;
        for (const auto& [actor, known] : names_) {
            if (CoopDoorSeen::AsOf(known.first).empty()) continue;
            CoopDoorSeen::Door d;
            d.address = actor;
            d.placement = known.second;
            d.name = known.first;
            d.command = SlotZeroName(r, actor);
            for (std::size_t i = 0; i < 3; ++i) {
                d.at[i] = r.Get<float>(actor + kActorPosition + 4 * i).value_or(0.0f);
            }
            doors.push_back(std::move(d));
        }
        if (doors.size() != doors_here_said_) {
            doors_here_said_ = doors.size();
            LOG_INFO(Core, "coop: doors: {} doors of the table loaded in {}", doors.size(), scene);
        }
        const std::string link_command = our_link_ != 0 ? SlotZeroName(r, our_link_) : std::string();
        CoopDoorSeen::DoorSeen::Out out;
        doors_.Tick(server_now_us, doors, player_, sync_.OthersHere(server_now_us), link_command, out);
        for (auto& m : out.send) {
            send.emplace_back(std::move(m));
        }
        for (const auto& line : out.notes) {
            LOG_INFO(Core, "coop: doors: {}", line);
        }
    }

    // The command name AS slot 0 plays now, or "" (design-door-open-seen-0142).
    static std::string SlotZeroName(Reader& r, u64 actor) {
        const u64 slot = AsSlot0(r, actor);
        const auto text = slot ? r.Ptr(slot + kAsSlotName) : std::nullopt;
        if (!text || *text == 0) return {};
        std::array<char, 64> buf{};
        if (!r.Read(*text, buf.data(), buf.size() - 1)) return {};
        return std::string(buf.data(), strnlen(buf.data(), buf.size()));
    }

    // The actor's AS slot 0, or 0 (the chain Animation reads).
    static u64 AsSlot0(Reader& r, u64 actor) {
        const u64 table = r.Get<u64>(actor + kActorComponents).value_or(0);
        const u64 as = table ? r.Get<u64>(table + kComponentsAs).value_or(0) : 0;
        const u64 inner = as ? r.Get<u64>(as + kAsInner).value_or(0) : 0;
        const u64 controller = inner ? r.Get<u64>(inner + kAsController).value_or(0) : 0;
        const u64 array = controller ? r.Get<u64>(controller + kAsSlotArray).value_or(0) : 0;
        return array ? r.Get<u64>(array).value_or(0) : 0;
    }

    // #196: the wave/rotate node of a GroundControl driver (coop_platforms.h, GroundNode), or nullptr: only for
    // GroundControlActor_WaveLoop / _Rotate (and the game's GrouondControl spelling). Logs where it was found once.
    const CoopPlatforms::GroundNode::Hit* GroundNodeOf(Reader& r, const CoopPlatforms::PlatformSync::Driver& d) {
        const std::string_view name = d.name;
        if (!(name.starts_with("GroundControlActor_") || name.starts_with("GrouondControlActor_")) ||
            (name.find("WaveLoop") == std::string_view::npos && name.find("Rotate") == std::string_view::npos &&
             name.find("MoveTo") == std::string_view::npos)) {
            return nullptr;
        }
        const auto read = [&r](u64 a) { return r.Get<u64>(a); };
        GroundNodeLook& look = ground_nodes_[d.address];
        if (look.hit && CoopPlatforms::GroundNode::RegionOf(read, look.hit->node, d.address, main_) == look.hit->region) {
            return &*look.hit;
        }
        look.hit.reset();
        if (!look.search) {
            const u64 now = CoopEvery::NowUs();
            if (look.tries >= kGroundNodeTries || now < look.next_try_us) {
                return nullptr;
            }
            ++look.tries;
            look.next_try_us = now + kGroundNodeRetryUs;
            look.search.emplace(d.address, main_);
        }
        // B #29 N1: a part of the search each walk, never the whole of it in one frame.
        look.hit = look.search->Step(read, CoopPlatforms::GroundNode::kReadsPerStep);
        if (look.hit) {
            look.tries = 0;
            LOG_INFO(Core, "coop: platforms: {:016x} {}: its {} node at {:#x} ({}, {} objects / {} words looked at)",
                     d.hash, d.name,
                     look.hit->region == CoopPlatforms::kRegionWaveNode     ? "wave"
                     : look.hit->region == CoopPlatforms::kRegionRotateNode ? "rotate"
                                                                            : "move-to",
                     look.hit->node, look.hit->path, look.search->Looked(), look.search->Reads());
            look.search.reset();
            return &*look.hit;
        }
        if (look.search->Done()) {
            if (look.tries == kGroundNodeTries) {
                LOG_INFO(Core,
                         "coop: platforms: {:016x} {}: no GroundControl node found ({} tries, {} objects the last)",
                         d.hash, d.name, look.tries, look.search->Looked());
            }
            look.search.reset();
        }
        return nullptr;
    }

    // #196: where a node-region key is (the driver's GroundControl node + offset), 0 when that node is not there
    // now; nothing for any other key.
    std::optional<u64> NodeWordAt(Reader& r, u64 actor, std::uint64_t key) const {
        const std::uint64_t region = key >> 32;
        const std::uint64_t offset = key & 0xffffffffu;
        if (region != CoopPlatforms::kRegionWaveNode && region != CoopPlatforms::kRegionRotateNode) {
            return std::nullopt;
        }
        const auto it = ground_nodes_.find(actor);
        if (it == ground_nodes_.end() || !it->second.hit || offset < CoopPlatforms::GroundNode::kFrom ||
            offset >= CoopPlatforms::GroundNode::kTo ||
            CoopPlatforms::GroundNode::RegionOf([&r](u64 a) { return r.Get<u64>(a); }, it->second.hit->node, actor,
                                                main_) != region) {
            return u64{0};
        }
        return it->second.hit->node + offset;
    }

    // Where a PLATFORM_CLOCK key is in this actor, or 0.
    static u64 PlatformWordAt(Reader& r, u64 actor, std::uint64_t key) {
        const std::uint64_t region = key >> 32;
        const std::uint64_t offset = key & 0xffffffffu;
        if (region == CoopPlatforms::kRegionAsFrame) {
            const u64 slot = AsSlot0(r, actor);
            return slot ? slot + kAsSlotFrame : 0;
        }
        if (region == CoopPlatforms::kRegionActor) {
            return offset < coop::protocol::kPlatformActorBytes ? actor + offset : 0;
        }
        if (region < CoopPlatforms::kRegionComponent ||
            region - CoopPlatforms::kRegionComponent >= coop::protocol::kPlatformComponents ||
            offset >= coop::protocol::kPlatformComponentBytes) {
            return 0;
        }
        const u64 table = r.Get<u64>(actor + kActorComponents).value_or(0);
        const u64 c = table ? r.Get<u64>(table + 8 * (region - CoopPlatforms::kRegionComponent)).value_or(0) : 0;
        return c ? c + offset : 0;
    }

    // sweep-fix-b2: the away objects (off the walk, no delete request: Sync::AwayToRead) that our game still holds
    // at their address: the same name, the same placement (its id's hash, or none for a made one) and a state of
    // a live actor (3 kept, 4 present, 6 asleep: coop_boss_shots.h; 7 to 11 are a delete), by address -> state.
    std::map<u64, std::uint32_t> AwayHeld(Reader& r) {
        std::map<u64, std::uint32_t> held;
        for (const Sync::AwayRead& a : sync_.AwayToRead()) {
            const auto state = r.Get<u32>(a.address + kActorState);
            if (!state || *state < kStateKeptFirst || *state > kStateAsleep || r.Name(a.address) != a.name) {
                continue;
            }
            const auto placement = r.Ptr(a.address + kActorPlacement);
            const u64 hash = placement ? r.Get<u64>(*placement + kPlacementHash).value_or(0) : 0;
            if (hash != a.id && hash != 0 && hash != ~u64{0}) {
                continue;  // another placed actor at the address now
            }
            held.emplace(a.address, *state);
        }
        return held;
    }

    // Which actor stands at `a` (coop_actor_live.h); nullopt: no live one.
    static std::optional<CoopActorLive::Body> BodyAt(Reader& r, u64 a) {
        return CoopActorLive::BodyOf(
            a, [&r](std::uint64_t at, auto* out, std::size_t size) { return r.Read(at, out, size); });
    }

    bool Collect(Reader& r, std::vector<Seen>& out) {
        gimmicks_.clear();  // dungeon gimmicks for the probe
        ride_lifts_.clear();  // jabu-lifts (#65)
        motor_lifts_.clear();  // fix-owner-dodongo-entry-pillar-0152
        ride_ships_.clear();  // design-census-ship-0152
        ships_seen_.clear();
        stand_switches_.clear();  // ai-switches
        share_switches_.clear();  // room-objects
        look_switches_.clear();   // switch-look
        share_askers_.clear();    // issue 194: the room's event askers, for a load-guarded switch line
        platform_drivers_.clear();
        scrubs_seen_.clear();  // issue 149
        time_signs_.clear();   // time-block-live
        own_mobs_.clear();
        std::vector<u64> actors;
        if (!List(r, actors)) {
            return false;
        }
        {
            // fix-title-stuck-quiet-0144: the made count (MadeLately) from this always-on scan, not the debug walk: each
            // address not in the last good scan is one actor made (a first scan, a gap, another scene: seeded).
            const bool same_scene = collect_scene_ != nullptr && made_have_scene_ && *collect_scene_ == made_scene_;
            for (int n = made_diff_.Scan(actors, MadeNowMs(), same_scene); n > 0; --n) {
                NoteMade();
            }
            if (collect_scene_ != nullptr && !same_scene) made_scene_ = *collect_scene_, made_have_scene_ = true;
        }
        // Row 97 / G1: our own Link's EventMember, read with the game's own test
        // (CoopEventMember::ReadMember): an actor is in our event when a member slot of its own holds
        // the same event as one of our Link's (InSameEvent). Our Link's actor is the last walk's.
        // Also logged: our Link's on each change, with the running event and the event ring; every
        // other actor's while an event runs here or our Link's member says anything.
        const auto read_word = [&r](std::uint64_t at) { return r.Get<u64>(at); };
        const CoopEventMember::MemberRead link_member = CoopEventMember::ReadMember(read_word, our_link_);
        const bool link_in_event = link_member.Member();
        if (!link_in_event) {
            member_said_.clear();
        }
        const bool members_wanted = TheLocalEvent().load() || link_member.SomeReason() || link_member.state != 0;
        {
            const auto bits = CoopEventMember::PerformerBits(read_word, our_link_);
            std::string text = CoopEventMember::MemberText(link_member) + " performer bits " +
                               (bits ? CoopEventMember::Hex(*bits) : std::string("?"));
            if (our_link_ != 0 && text != link_member_said_) {
                const auto ev = CoopEventMember::ReadRunning(read_word, main_);
                LOG_INFO(Core, "coop: event: member: our Link {:#x}: {}{}; running event {:#x}, ring {}; {}", our_link_,
                         text, link_member.Member() ? " (an event member, the game's test)" : "", ev.event,
                         CoopEventMember::EventRingText(read_word, main_),
                         CoopEventMember::MemberDump(read_word, link_member));
                link_member_said_ = std::move(text);
            }
            if (!members_wanted) {
                members_said_.clear();
                if (const std::size_t folded = members_fold_.End(); folded != 0) {
                    LOG_INFO(Core, "coop: event: member: {} more actor lines left out in that event (each the same "
                                   "name, state and slots as one said)", folded);
                }
            }
        }
        // carry-chest-0130: the log-only probe (coop_lift_probe.h): before the first lift, at a lift's end and every
        // 5 s after it until our Link's next event, the report's fields of our Link and of every other real Player.
        // Reads only; only with the lift on.
        if (CoopLiftPlayerGame::On()) {
            const bool own_event = TheLocalEvent().load() && TheOwnEvent().load();
            const bool began = own_event && !lift_probe_event_;
            lift_probe_event_ = own_event;
            if (const auto why = lift_probe_.Step(CoopLiftPlayerGame::Carried(), began, our_link_ != 0,
                                                  CoopEvery::NowUs())) {
                LOG_INFO(Core, "coop: lift probe: {}: manager {}; our Link {:#x}: {}", *why,
                         CoopLiftProbe::ManagerWord(read_word, main_), our_link_,
                         CoopLiftProbe::Fields(read_word, our_link_));
                for (const u64 a : actors) {
                    if (a != our_link_ && CoopLiftProbe::IsPlayer(read_word, a)) {
                        LOG_INFO(Core, "coop: lift probe: {}: other Player {:#x}: {}", *why, a,
                                 CoopLiftProbe::Fields(read_word, a));
                    }
                }
            }
        }
        const auto member_log = [&](u64 actor, const std::string& name) {
            if (!members_wanted || actor == our_link_) {
                return;
            }
            const auto said = members_said_.find(actor);
            if (said == members_said_.end() && members_said_.size() >= kMembersSaidMax) {
                // Row 283: the cap is full and this actor was never said: nothing of it can be said in this event, so
                // it is not read (a boss's death binds every Area of the room: ~350 actors read and texted every
                // frame of the death for a line that never came, on the game's present thread).
                return;
            }
            const CoopEventMember::MemberRead m = CoopEventMember::ReadMember(read_word, actor);
            if (!m.SomeReason() && m.state == 0 && said == members_said_.end()) {
                return;  // in no event and asking for none since this one began: nothing to say
            }
            std::string text = CoopEventMember::MemberText(m);
            if (said != members_said_.end() ? said->second == text : members_said_.size() >= kMembersSaidMax) {
                return;
            }
            if (members_fold_.Fold(name, m)) {
                members_said_[actor] = std::move(text);  // log-spam-0140: its change is kept, its line left out
                return;
            }
            LOG_INFO(Core, "coop: event: member: {} {:#x}: {}{}; {}", name, actor, text,
                     m.Member() ? " (an event member, the game's test)" : "", CoopEventMember::MemberDump(read_word, m));
            members_said_[actor] = std::move(text);
        };
        const auto member_of = [&](u64 actor, const std::string& name) {
            const std::optional<bool> in = CoopEventMember::InSameEvent(read_word, actor, link_member);
            // Once per actor name and event, for the next run.
            if (link_in_event && member_said_.size() < kMemberSaidMax && member_said_.insert(name).second) {
                LOG_INFO(Core, "coop: event: {} {:#x}: {}", name, actor,
                         !in   ? "no event member component"
                         : *in ? "an event member in our Link's event"
                               : "not an event member in our Link's event");
            }
            return in;
        };
        std::optional<coop::protocol::Vec3> player;
        bool dbno_link = false;  // fix-dbno-world-check-no-work-0144: GiveDbno named our Link in this walk
        std::vector<coop::protocol::Vec3> foes;  // down but not out: living enemies, where they stand
        std::vector<CoopHvProbe::Seen> hv_seen;  // Heroes vs Villains step 0 (LICHII_COOP_HV_PROBE)
        const bool hv_probe = CoopHvProbe::On();
        std::vector<CoopHvGame::Seen> hv_game_seen;  // Heroes vs Villains step 3 (coop_heroes_villains_game.h)
        const bool hv_game = CoopHvGame::On();
        // Issue 144 and the scrubs' one-time sales: the scrubs whose flags may delete them from under
        // an event of ours (coop_scrub_talk.h, coop_scrub_sale.h).
        struct TalkScrub {
            u64 hash = 0;
            coop::protocol::Vec3 at{};
            std::optional<bool> in_event;  // an event member in our Link's event (InSameEvent)
        };
        std::vector<TalkScrub> talk_scrubs;
        std::unordered_map<u64, std::pair<std::string, u64>> names;
        std::unordered_map<u64, ActorStamp> stamps;
        std::unordered_map<u64, u64> life_components;
        std::vector<u64> hands_now;  // coop_bongo_hands.h: bound in this walk
        std::vector<std::string> raises_waiting;  // coop_heroes_villains_game.h RaiseWalk
        std::vector<u64> raised_now;
        {
            // Difficulty: the extra enemies the director made so far (coop_difficulty.h Extras).
            std::map<u64, u64> live;
            for (const auto& [key, actor] : CoopSpawn::TheDirector().Live()) {
                if ((key & kExtraKey) == kExtraKey) {
                    live[key & ~kExtraKey] = actor;
                }
            }
            // Our game loaded since the last walk: in the same scene its extras come back with its placed enemies
            // (Extras::Loaded). Not with a server older than the scenes' counts: there all is as it was.
            if (extras_loaded_ && CoopDifficulty::SceneCountsTold()) {
                extras_loaded_ = false;
                extras_.Loaded([&](const CoopDifficulty::Extras::Extra& e) {
                    const auto placement = r.Ptr(e.address + kActorPlacement);
                    const u64 hash = placement ? r.Get<u64>(*placement + kPlacementHash).value_or(0) : 0;
                    return (hash == 0 || hash == ~u64{0}) && r.Name(e.address) == e.name;
                });
            }
            // (a whole walk: List) one whose actor is gone frees its address; one asleep keeps its id
            extras_.Keep(actors, [&](u64 a) { return BodyAt(r, a); });
            extras_.Bind(live);
            std::map<u64, u64> horde;
            for (const auto& [key, actor] : CoopSpawn::TheDirector().Live()) {
                if ((key & (kExtraKey | kHordeKey)) == kHordeKey) {
                    horde[key & ~kHordeKey] = actor;
                }
            }
            horde_.Keep(actors);
            horde_.Bind(horde);
            std::map<u64, u64> brood;
            for (const auto& [key, actor] : CoopSpawn::TheDirector().Live()) {
                if (IsBroodEnemyKey(key)) {
                    brood[key & ~kBroodEnemyKey] = actor;
                }
            }
            // (Keep first, as the horde: one made after this walk's list was read is in the next one, not gone.)
            brood_.Keep(actors);
            for (const u64 a : brood_.Bind(brood)) {
                sync_.ShareExtra(a, std::string(CoopGohmaBrood::kEgg));  // its id says it is an extra one
            }
            std::map<u64, u64> hands;
            for (const auto& [key, actor] : CoopSpawn::TheDirector().Live()) {
                if (IsHandEnemyKey(key)) {
                    hands[key & ~kHandEnemyKey] = actor;
                }
            }
            hands_.Keep(actors);
            for (const u64 a : hands_.Bind(hands)) {
                sync_.ShareFight(a, std::string(CoopBongoHands::kHand));  // shared as ours on its first walk
                hands_now.push_back(a);
            }
            std::map<u64, u64> helpers;
            for (const auto& [key, actor] : CoopSpawn::TheDirector().Live()) {
                if (IsHelperEnemyKey(key)) {
                    helpers[key & ~kHelperEnemyKey] = actor;
                }
            }
            ganon_helpers_.Keep(actors);
            for (const auto& m : ganon_helpers_.Bind(helpers)) {
                sync_.ShareExtra(m.address, std::string(CoopGanonHelpers::NameOf(m.kind)), m.drops);
                hands_now.push_back(m.address);
            }
            if (RogueOn()) {
                rogue_actors_ = actors;  // Trial of Courage P0: the whole walk, for PlanRogue's Keep
            }
            // Heroes vs Villains: the enemies our Malice raised; one made now is shared as ours in this walk.
            if (collect_scene_ != nullptr) {
                CoopHvGame::RaiseScene(*collect_scene_);
            }
            std::map<u64, u64> raised;
            for (const auto& [key, actor] : CoopSpawn::TheDirector().Live()) {
                if (IsRaiseEnemyKey(key)) {
                    raised[key & ~kRaiseEnemyKey] = actor;
                }
            }
            CoopHvGame::RaiseWalk walk = CoopHvGame::OnRaiseWalk(actors, raised);
            for (auto& m : walk.bound) {
                sync_.ShareRaised(m.address, std::move(m.name));
                raised_now.push_back(m.address);
            }
            raises_waiting = std::move(walk.waiting);
        }
        link_home_.Look(SteadyNowMs() * 1000);
        rogue_link_here_ = false;
        rogue_link_ = 0;  // (this walk's; our_link_ keeps the last one, whose memory may be another's by now)
        const u64 now_ms = SteadyNowMs();
        std::vector<std::string> rally_balls;  // row 211: the boss balls a sword sends back, alive in this walk
        std::vector<CoopBossRally::ReturnWatch::Ball> rally_at;  // fix-rally-ball-dies-on-copy-0152: where they are
        std::vector<std::string> rally_returned;  // rows 177/211: those our own Link sent back (RallyBallSentBackByUs)
        std::vector<u64> rally_returned_at;       // (their actors, for the log)
        std::vector<GsFound> gs_found;  // a randomizer's Gold Skulltula items (GsWalk)
        const u64 world_frame = CoopWorldSnapshot::TheStore().Enabled() ? CoopWorldSnapshot::TheStore().Frame() : 0;
        CoopFrameTop::Here("objects-collect-head");  // fix-283: the part that just ran (coop_frame_top.h)
        for (const u64 a : actors) {
            // Row 172 (run 053934): a scene change can put a new actor at an address an old one held without a
            // walk between (our adult Link where the last scene's TerrainScenePermanent was): the cached name
            // would stay the old one, and WriteLife found no Player (another player's kill not replayed). The
            // cache holds only while the actor's name (pointer and first characters) and placement are the ones it
            // was read with (the vtable is one generic class for every actor, main+0x4b25e18: no help).
            const u64 name_at = r.Ptr(a + kActorName).value_or(0);
            const ActorStamp stamp{name_at, name_at ? r.Get<u64>(name_at).value_or(0) : 0,
                                   r.Ptr(a + kActorPlacement).value_or(0)};
            stamps.emplace(a, stamp);
            auto it = names_.find(a);
            const auto was = stamps_.find(a);
            std::pair<std::string, u64> known;
            if (it != names_.end() && was != stamps_.end() && was->second == stamp) {
                known = std::move(it->second);
            } else {
                known.first = r.Name(a);
                const auto placement = r.Ptr(a + kActorPlacement);
                known.second = placement ? r.Get<u64>(*placement + kPlacementHash).value_or(0) : 0;
                CoopPickups::Note(known.first, known.second);  // one-time pickups (docs/items.md)
                if (IsShared(known.first) && vtables_logged_.insert(known.first).second) {
                    // The set-matrix node (0x2622e50) writes +0x31c..+0x34b and
                    // then calls vtable slot 0x218 (actor, 0): what does it do?
                    const u64 vt = r.Get<u64>(a).value_or(0);
                    const u64 slot = vt ? r.Get<u64>(vt + 0x218).value_or(0) : 0;
                    LOG_INFO(Core, "coop: objects: share vtable {} main+{:#x}, slot 0x218 main+{:#x}",
                             known.first, vt - main_, slot - main_);
                }
            }
            if (TheMover().AimOpen() && CoopTestInput::Aimable(known.first)) {  // test only (`aim`): ours, new or not
                if (const auto at = r.Get<std::array<float, 3>>(a + kActorPosition)) {
                    const u64 link = TheLinkActor().load();
                    TheMover().AimArrow(known.first, a, *at,
                                        link ? r.Get<std::array<float, 3>>(link + kActorPosition) : std::nullopt);
                }
            }
            if (const auto extra = extras_.HashOf(a, known.first)) {
                known.second = *extra;  // difficulty: an extra enemy is shared by its own placement id
            }
            if (CoopGsItem::IsGsItem(known.first)) {
                gs_found.push_back({a, known.first, stamp});
            }
            member_log(a, known.first);  // G1: the game's own event member test, for the log
            const bool guard_ball = CoopEnemyShots::IsGuardBall(known.first);
            if (guard_ball || CoopEnemyShots::IsRallyBall(known.first)) {
                rally_balls.push_back(known.first);  // (no shared object: never in Seen)
                rally_at.push_back({a, r.Get<std::array<float, 3>>(a + kActorPosition).value_or(std::array<float, 3>{})});
                if (guard_ball ? GuardBallFliesBack(r, a) : RallyBallSentBackByUs(r, a, TheLinkActor().load())) {
                    rally_returned.push_back(known.first);
                    rally_returned_at.push_back(a);
                }
            }
            // Difficulty: a made actor that may be an extra the director has not bound yet waits for it.
            // Trial of Courage P0: the same for an enemy our dev command asked (coop_rogue_spawn.h Holds).
            const bool extra_unbound = (known.second == 0 || known.second == ~u64{0}) &&
                                       (extras_.Holds(known.first, now_ms) ||
                                        (RogueOn() && !rogue_.Ours(a) && rogue_.Holds(known.first, now_ms)) ||
                                        // (a run's prop: the same, and a local one stays out for good)
                                        (RogueOn() && CoopRoguePropGame::TheProps().KeepsFromSync(a, known.first)) ||
                                        // (a small hand of Bongo Bongo's fight still being made)
                                        (known.first == CoopBongoHands::kHand && hands_.Waiting() &&
                                         !sync_.IdOf(a) &&
                                         std::ranges::find(hands_now, a) == hands_now.end()) ||
                                        // (the same for one of Ganon's helpers)
                                        (ganon_helpers_.Waiting(known.first) && !sync_.IdOf(a) &&
                                         std::ranges::find(hands_now, a) == hands_now.end()) ||
                                        // (a Malice raise still being made: not one already shared, nor one known now)
                                        (!raises_waiting.empty() && !sync_.IdOf(a) &&
                                         std::ranges::find(raised_now, a) == raised_now.end() &&
                                         std::ranges::find(raises_waiting, known.first) != raises_waiting.end()));
            if (CoopDifficulty::IsEnemy(known.first, false)) {
                // Down but not out (CoopDbno::NoteEnemiesNear): where the living enemies stand.
                if (const auto value = LifeValue(r, a); value && r.Get<s32>(value->first + 8).value_or(0) > 0) {
                    coop::protocol::Vec3 at{};
                    for (std::size_t i = 0; i < 3; ++i) {
                        at[i] = r.Get<float>(a + kActorPosition + 4 * i).value_or(0.0f);
                    }
                    foes.push_back(at);
                    if (hv_probe) {
                        hv_seen.push_back({a, known.first, {at[0], at[1], at[2]},
                                           r.Get<s32>(value->first + 8).value_or(0)});
                    }
                    if (hv_game) {
                        hv_game_seen.push_back({a, known.first, {at[0], at[1], at[2]},
                                                r.Get<s32>(value->first + 8).value_or(0), sync_.IdOf(a)});
                    }
                }
            }
            if (CoopDifficulty::IsEnemy(known.first, CoopEnemyShots::IsEnemyShot(known.first))) {
                // Difficulty: an attacker (a boss, one with its copies' weight folded in, or plain).
                // A no-spot enemy folds by its own missing extras (FoldCount), keyed by its placement.
                const bool no_spot = extras_.NoSpot(known.second);
                if (const auto elite = StoryElite(known.first, known.second)) {
                    // The elite's own percents in the key, as a run's enemy (Kind::rogue_enemy).
                    CoopDifficulty::TheKinds().Mark(a, CoopDifficulty::Kind::rogue_enemy, *elite);
                    const auto key = CoopRogueElite::TellKey(known.first);
                    story_elite_names_[a] = std::string(CoopStoryElite::ShortName(known.first));
                    if (const u64 vtable = r.Get<u64>(a).value_or(0); key && vtable != 0) {
                        story_elite_tells_.push_back({known.second, a, vtable, std::string(*key)});
                        if (story_elite_said_.insert(known.second).second) {
                            LOG_INFO(Core, "coop: elite: {} {:016x} is this area's elite ({} players): life {}%, tell {}",
                                     known.first, known.second, story_elite_players_,
                                     CoopDifficulty::RogueHpPct(*elite), *key);
                        }
                    }
                } else {
                    CoopDifficulty::TheKinds().Mark(a, CoopDifficulty::AttackerKind(known.first, known.second, no_spot),
                                                    no_spot ? known.second : 0,
                                                    CoopBossPieces::IsGanon(known.first) ||
                                                            CoopBossPieces::IsGanonShot(known.first)
                                                        ? CoopBossPieces::TheGanonDamage().load()
                                                        : std::uint16_t{100});
                }
            } else {
                CoopDifficulty::TheKinds().Forget(a);  // difficulty: a reused address (our bomb where a Keese was)
            }
            if (known.first.starts_with("Player_")) {  // our own Link, for coop_world
                if (known.first == "Player_Child" || known.first == "Player_Adult") {
                    our_link_ = a;  // the ocarina probe (issue 152)
                    // (each walk, a run on or not, and split screen's Links too: one first seen while the arena loads
                    // would be taken for the arena's)
                    rogue_link_ = a;
                    rogue_link_here_ = collect_scene_ != nullptr &&
                                       link_home_.Here(*collect_scene_, a,
                                                       r.Get<u32>(a + CoopNativeGuard::kActorId).value_or(0));
                    TheLinkActor().store(a);  // the ocarina's equip (rows 93/103, OurLinkActor)
                    TheLinkActorAt().Set(SteadyNowMs());
                    // The U5 guard probe (TheLinkGuardWords): only while PvP is on (the glue is on by default since
                    // row 309; with PvP off nothing of it is read).
                    if (CoopPvpNativeGame::On() && CoopPvp::On()) {
                        u64 words = 0;
                        if (const auto table = r.Ptr(a + kActorComponents)) {
                            const auto part = r.Ptr(*table + kGuardPartPlayer);
                            const auto eu = r.Ptr(*table + CoopPuppet::addr::kPartsEquipmentUser);
                            const auto byte = part ? r.Get<u8>(*part + kGuardPartByte) : std::nullopt;
                            const auto word = eu ? r.Get<u32>(*eu + kGuardEuWord) : std::nullopt;
                            if (byte && word) {
                                words = (u64{1} << 63) | (u64{*word} << 8) | *byte;
                            }
                        }
                        TheLinkGuardWords().store(words);
                    } else {
                        TheLinkGuardWords().store(0);  // PvP native off: no stale words (review-c123-18 nit)
                    }
                    // Difficulty: the Life component whose hits from enemies are scaled.
                    if (const auto table = r.Ptr(a + kActorComponents)) {
                        if (const auto component = r.Ptr(*table + kComponentLife)) {
                            CoopDifficulty::TheKinds().Mark(*component, CoopDifficulty::Kind::our_link_life);
                        }
                    }
                    // Our Link's own sound user, whose sounds go to the others (coop_link_sound.h).
                    const u64 parts = r.Get<u64>(a + CoopPuppetSound::addr::kActorParts).value_or(0);
                    const u64 xlink = parts ? r.Get<u64>(parts + CoopPuppetSound::addr::kPartsXLink).value_or(0) : 0;
                    CoopLinkSound::SetOurUser(
                        xlink ? r.Get<u64>(xlink + CoopPuppetSound::addr::kXLinkSoundUser).value_or(0) : 0);
                    // And its effect user (row 310): its effects go to the others as LINK_EFFECT; a sent key it no
                    // longer plays (a held spin charge let go) goes again as an end, read every kTrackEveryMs.
                    const u64 effects =
                        xlink ? r.Get<u64>(xlink + CoopPuppetSound::addr::kXLinkEffectUser).value_or(0) : 0;
                    CoopLinkSound::SetOurEffectUser(effects, xlink);
                    // And the ELink users of the pieces it holds (the sword's has the trail `Blur_Default`), by
                    // equipment slot, read as the puppet director reads a puppet's (Director::PieceIn).
                    std::array<u64, CoopLinkSound::kPieces> piece_users{};
                    namespace pa = CoopPuppet::addr;
                    const u64 eu = parts ? r.Get<u64>(parts + pa::kPartsEquipmentUser).value_or(0) : 0;
                    for (std::size_t s = 0; eu != 0 && s < piece_users.size(); ++s) {
                        const u64 slot = eu + pa::kEquipSlots + pa::kEquipSlotStride * s;
                        const u32 id = r.Get<u32>(slot + pa::kEquipSlotId).value_or(0xFFFFFFFFu);
                        const u64 holder = id != 0xFFFFFFFFu ? r.Get<u64>(slot + pa::kEquipSlotHolder).value_or(0) : 0;
                        const u64 piece = holder ? r.Get<u64>(holder + pa::kHolderActor).value_or(0) : 0;
                        if (piece == 0 || r.Get<u32>(piece + pa::kActorState).value_or(0) != pa::kStatePresent) {
                            continue;
                        }
                        const u64 piece_parts = r.Get<u64>(piece + CoopPuppetSound::addr::kActorParts).value_or(0);
                        const u64 piece_xlink =
                            piece_parts ? r.Get<u64>(piece_parts + CoopPuppetSound::addr::kPartsXLink).value_or(0) : 0;
                        const u64 user =
                            piece_xlink ? r.Get<u64>(piece_xlink + CoopPuppetSound::addr::kXLinkEffectUser).value_or(0) : 0;
                        piece_users[s] = user != effects ? user : 0;
                    }
                    CoopLinkSound::SetOurPieceEffectUsers(piece_users);
                    // Row 316: our own Navi's ELink user (her lock-on, attention and talk keys), while she is out
                    // (CoopPose::OurNavi): her keys go as LINK_EFFECT piece kNaviPiece, played on our fairy there.
                    const u64 navi = CoopPose::OurNavi();
                    const u64 navi_parts = navi ? r.Get<u64>(navi + CoopPuppetSound::addr::kActorParts).value_or(0) : 0;
                    const u64 navi_xlink =
                        navi_parts ? r.Get<u64>(navi_parts + CoopPuppetSound::addr::kPartsXLink).value_or(0) : 0;
                    const u64 navi_user =
                        navi_xlink ? r.Get<u64>(navi_xlink + CoopPuppetSound::addr::kXLinkEffectUser).value_or(0) : 0;
                    CoopLinkSound::SetOurNaviEffectUser(navi_user != effects ? navi_user : 0);
                    // build-sync-net-lanes-0144 P3: and her sound user (her voice: the game's call), sent as LINK_SOUND
                    // piece kNaviPiece and started on our fairy's own sound user there.
                    const u64 navi_sounds =
                        navi_xlink ? r.Get<u64>(navi_xlink + CoopPuppetSound::addr::kXLinkSoundUser).value_or(0) : 0;
                    CoopLinkSound::SetOurNaviSoundUser(
                        navi_sounds != CoopLinkSound::OurUser() && navi_sounds != effects ? navi_sounds : 0);
                    static u64 tracked_ms = 0;  // the walk's thread only
                    const u64 now = SteadyNowMs();
                    if (effects != 0 && now >= tracked_ms + CoopLinkSound::kTrackEveryMs) {
                        tracked_ms = now;
                        ReaderGuest guest(r);
                        CoopLinkSound::TrackOurEffects(CoopPuppetSound::Playing(guest, effects), now);
                        for (std::size_t s = 0; s < piece_users.size(); ++s) {
                            // A piece put away keeps its tracker: an empty list ends what it sent.
                            CoopLinkSound::TrackOurEffects(
                                piece_users[s] ? CoopPuppetSound::Playing(guest, piece_users[s]) : std::string(), now,
                                static_cast<std::uint8_t>(s + 1));
                        }
                        // Our Navi put away keeps her tracker too: an empty list ends what she sent.
                        const u64 navi_now = CoopLinkSound::OurNaviEffectUser();
                        CoopLinkSound::TrackOurEffects(
                            navi_now ? CoopPuppetSound::Playing(guest, navi_now) : std::string(), now,
                            CoopLinkSound::kNaviPiece);
                    }
                    // design-ocarina-songs-heard: a song we sent that left its user's running list goes out as a
                    // stop (matched by its list entry, not its name). Nothing while no session is open.
                    for (const u64 user : CoopOcarinaSound::WatchedUsers()) {
                        ReaderGuest guest(r);
                        CoopOcarinaSound::Watch(user, CoopPuppetSound::Events(guest, user), now);
                    }
                }
                coop::protocol::Vec3 at{};
                for (std::size_t i = 0; i < 3; ++i) {
                    at[i] = r.Get<float>(a + kActorPosition + 4 * i).value_or(0.0f);
                }
                player = at;
                // Issue 88: the hearts the game shows come from Link's own Life
                // component; logged beside the MaxLife flag (coop_flags debug)
                // so one run shows whether a shared MaxLife reaches it.
                if (const auto value = LifeValue(r, a)) {
                    const s32 life = r.Get<s32>(value->first + 8).value_or(-1);
                    const s32 max = r.Get<s32>(value->second + 8).value_or(-1);
                    const s32 flag = TheMaxLife().load();
                    if (life >= 0 && max > 0) {  // OurLife (the HUD, PvP)
                        TheLife().life.store(life);
                        TheLife().max.store(max);
                        TheLife().at_us.Set(CoopEvery::NowUs());
                    }
                    if (max != link_max_logged_ || flag != flag_max_logged_ ||
                        (debug_ && life != link_life_logged_)) {
                        link_max_logged_ = max;
                        link_life_logged_ = life;
                        flag_max_logged_ = flag;
                        LOG_INFO(Core,
                                 "coop: objects: our Link's life {} of {}, MaxLife flag {} (quarter hearts)",
                                 life, max, flag);
                    }
                    if (known.first == "Player_Child" || known.first == "Player_Adult") {
                        GivePvp(r, a, value->first + 8, life);  // PvP (coop_pvp_game.cpp)
                        ReadPvpCopies(r, a);  // PvP on real bodies (coop_pvp_native_game.cpp)
                        ReadHorseCopies(r, a);  // anim-sync-all P3: our hits on the others' horses
                    }
                    if (known.first == "Player_Child" || known.first == "Player_Adult") {
                        dbno_link = true;
                        GiveDbno(r, a, value->first + 8, life,
                                 known.first == "Player_Adult");  // down but not out (coop_dbno_game.h)
                        // design-enemy-status-looks P0a: our shown body's bad condition (our Link, and our form's
                        // actor while we are formed), log only. U3: a formed player's hit on us shows here or not.
                        ReaderGuest g(r);
                        CoopStatus::Probe::BodyFacts f;
                        f.name = known.first;
                        f.side = "owner";
                        if (life >= 0) f.life = life;
                        for (const auto& line : status_probe_.Note(g, a, f)) {
                            LOG_INFO(Core, "coop: objects: {}", line);
                        }
                        // design-enemy-status-looks P2: our shown body's condition for our samples (component 13):
                        // our form's actor while we are formed (P3: a formed player's status is its form's), else Link.
                        {
                            const u64 shown_form = CoopEnemyFormsGame::OurFormActor();
                            CoopStatus::TheOurStatus().Set(CoopStatus::ReadStatus(g, shown_form != 0 ? shown_form : a));
                        }
                        // Our form's actor is noted here only (the shared block below skips it), under its game
                        // name (the walk's own name for that address), so the probe sees one name per address.
                        if (const u64 form = CoopEnemyFormsGame::OurFormActor(); form != 0) {
                            const std::string name = r.Name(form);
                            CoopStatus::Probe::BodyFacts ff;
                            ff.name = name;
                            ff.side = "owner";
                            ff.form = true;
                            for (const auto& line : status_probe_.Note(g, form, ff)) {
                                LOG_INFO(Core, "coop: objects: {}", line);
                            }
                        }
                    }
                    // On by default (=0 turns it off): a MaxLife raised by
                    // another player is put into the component the hearts are
                    // drawn from, so a heart container crosses (issue 88).
                    const auto raised = hearts_to_link_ ? RaisedMaxLife(max, flag) : std::nullopt;
                    if (raised && memory_ != nullptr &&
                        memory_->IsValidVirtualAddressRange(value->second + 8, 4)) {
                        memory_->Write32(value->second + 8, static_cast<u32>(*raised));
                        LOG_INFO(Core, "coop: objects: our Link's max life {} -> {} (from MaxLife)",
                                 max, *raised);
                        CoopBoss::NoteMaxLifeFromOthers(*raised);   // (not our pickup: no heart claim)
                        CoopLifeGauge::TheRefresher().Want(SteadyNowMs());  // row 238: the HUD shows it
                    }
                    // Another player took the boss's heart container: our hearts full, as its pickup fills them.
                    if (TheRefillAsked().load() && memory_ != nullptr &&
                        memory_->IsValidVirtualAddressRange(value->first + 8, 4)) {
                        const s32 full = raised ? *raised : max;
                        if (full > 0 && TheRefillAsked().exchange(false)) {
                            memory_->Write32(value->first + 8, static_cast<u32>(full));
                            CoopLifeGauge::TheRefresher().Want(SteadyNowMs());  // row 238: the HUD shows it
                            LOG_INFO(Core, "coop: objects: our Link's life {} -> {} (another player took the heart "
                                           "container: as its pickup)", life, full);
                        }
                    }
                    // Rows 136/137: the host's older save lowered MaxLife; row 181: a second pickup of a boss's one
                    // container was put back. The component follows it (never in the frame it was raised).
                    const s32 lower = TheMaxLifeLowerTo().load();
                    if (lower >= 4 && max > 0 && max <= lower) {
                        TheMaxLifeLowerDone().store(max);  // row 238: already there
                        if (lower != lower_logged_) {
                            lower_logged_ = lower;
                            LOG_INFO(Core, "coop: objects: our Link's max life {} is at or under the held {} (MaxLife is held "
                                           "lower; the game made him from the group's value): nothing to lower", max, lower);
                        }
                    }
                    if (lower < 0) lower_logged_ = -1;
                    const auto lowered =
                        raised ? std::nullopt
                               : LoweredMaxLife(max, life, lower >= 0 ? std::optional<std::int32_t>(lower) : std::nullopt);
                    if (lowered && memory_ != nullptr && memory_->IsValidVirtualAddressRange(value->second + 8, 4) &&
                        memory_->IsValidVirtualAddressRange(value->first + 8, 4)) {
                        if (lowered->life) {
                            memory_->Write32(value->first + 8, static_cast<u32>(*lowered->life));
                        }
                        memory_->Write32(value->second + 8, static_cast<u32>(lowered->max));
                        TheMaxLifeLowerDone().store(lowered->max);  // row 238: the hold may end by its quiet time now
                        CoopLifeGauge::TheRefresher().Want(SteadyNowMs());  // row 238: the HUD shows it
                        LOG_INFO(Core, "coop: objects: our Link's max life {} -> {} (MaxLife is held lower: the host "
                                       "loaded a save with fewer hearts, or a boss's one container was taken twice){}",
                                 max, lowered->max,
                                 lowered->life ? fmt::format(", life {} -> {}", life, *lowered->life) : "");
                    }
                }
            }
            if (CoopScrubTalk::FindNearScrub(known.second) != nullptr ||
                CoopScrubSale::FindSeller(known.second) != nullptr) {
                TalkScrub t;  // how near our Link (after the walk), and whether an event of ours binds it
                t.hash = known.second;
                for (std::size_t i = 0; i < 3; ++i) {
                    t.at[i] = r.Get<float>(a + kActorPosition + 4 * i).value_or(0.0f);
                }
                // Read whatever event_running says: it has not been seen during a scrub's event.
                t.in_event = member_of(a, known.first);  // bound into our running event (row 97)
                talk_scrubs.push_back(t);
            }
            if (time_block_on_ && CoopTimeBlock::FindSign(known.second) != nullptr) {
                time_signs_.push_back({a, known.second, std::nullopt});
            }
            if (CoopScrubs::FindBrother(known.second) != nullptr || CoopScrubs::IsManager(known.second)) {
                CoopScrubs::Seen sc;  // issue 149: the Scrub Brothers and their manager
                sc.address = a;
                sc.hash = known.second;
                sc.id = r.Get<u32>(a + CoopScrubs::addr::kTransceiverId).value_or(0);
                if (const auto anim = Animation(r, a)) {
                    sc.animation = anim->name;
                }
                for (std::size_t i = 0; i < 3; ++i) {
                    sc.position[i] = r.Get<float>(a + kActorPosition + 4 * i).value_or(0.0f);
                }
                scrubs_seen_.push_back(std::move(sc));
            }
            if (platforms_mode_ != 0 && CoopPlatforms::IsDriver(known.first)) {
                CoopPlatforms::PlatformSync::Driver d;  // moving platforms (coop_platforms.h)
                d.address = a;
                d.hash = known.second;
                d.name = known.first;
                for (std::size_t i = 0; i < 3; ++i) {
                    d.position[i] = r.Get<float>(a + kActorPosition + 4 * i).value_or(0.0f);
                }
                platform_drivers_.push_back(std::move(d));
            }
            if (switch_share_mode_ != 0 && IsRoomAsker(known.first)) {  // issue 194: is our asker still here
                std::array<float, 3> at{};
                for (std::size_t i = 0; i < 3; ++i) at[i] = r.Get<float>(a + kActorPosition + 4 * i).value_or(0.0f);
                share_askers_.push_back(at);
            }
            if (switch_share_mode_ == 1 && switch_look_on_ &&
                CoopSwitchLook::ForEvent(CoopSwitchLook::KindOf(known.first))) {
                ShareSwitch s;  // switch-look
                s.address = a;
                s.name = known.first;
                for (std::size_t i = 0; i < 3; ++i) {
                    s.position[i] = r.Get<float>(a + kActorPosition + 4 * i).value_or(0.0f);
                }
                look_switches_.push_back(std::move(s));
            }
            if (switch_share_mode_ != 0 && CoopRoomObjects::SharedSwitchName(known.first)) {
                ShareSwitch s;  // room-objects: a timed switch some room object reads
                s.address = a;
                s.name = known.first;
                for (std::size_t i = 0; i < 3; ++i) {
                    s.position[i] = r.Get<float>(a + kActorPosition + 4 * i).value_or(0.0f);
                }
                share_switches_.push_back(std::move(s));
            }
            if ((lift_ride_on_ || puppet_carry_on_) && CoopLiftRide::IsRideLift(known.first)) {
                CoopLiftRide::Lift l;
                l.address = a;
                l.name = known.first;
                for (std::size_t i = 0; i < 3; ++i) {
                    l.position[i] = r.Get<float>(a + kActorPosition + 4 * i).value_or(0.0f);
                }
                ride_lifts_.push_back(std::move(l));
            }
            if (const auto* solid = puppet_carry_on_ ? CoopPlatformCarry::SolidOf(known.first) : nullptr) {
                CoopPlatformCarry::MotorLift l;  // fix-owner-dodongo-entry-pillar-0152: no copy's body inside it
                l.address = a;
                l.solid = solid;
                for (std::size_t i = 0; i < 3; ++i) {
                    l.at[i] = r.Get<float>(a + kActorPosition + 4 * i).value_or(0.0f);
                }
                // Rows of 3, turned about the up axis only: row 0 is (cos, 0, sin).
                l.yaw = std::atan2(r.Get<float>(a + kActorRotation + 4 * 2).value_or(0.0f),
                                   r.Get<float>(a + kActorRotation + 4 * 8).value_or(1.0f));
                motor_lifts_.push_back(l);
            }
            if (CoopRideStart::IsRideActor(known.first)) {  // design-census-ship-0152
                CoopPlatformCarry::Lift l;
                l.address = a;
                for (std::size_t i = 0; i < 3; ++i) {
                    l.at[i] = r.Get<float>(a + kActorPosition + 4 * i).value_or(0.0f);
                }
                if (const auto m = r.Get<std::array<float, 9>>(a + kActorRotation)) {
                    l.yaw = CoopMirrorBodies::YawOf(*m);
                }
                l.footprint = CoopPlatformCarry::kShipFootprint;
                ships_seen_.emplace_back(known.first, l.at);
                ride_ships_.push_back(l);
            }
            if (switch_stand_on_ && CoopLiftRide::IsStandSwitch(known.first)) {  // ai-switches
                CoopLiftRide::Lift l;
                l.address = a;
                l.name = known.first;
                for (std::size_t i = 0; i < 3; ++i) {
                    l.position[i] = r.Get<float>(a + kActorPosition + 4 * i).value_or(0.0f);
                }
                stand_switches_.push_back(std::move(l));
            }
            if (((gimmick_probe_on_ || logic_probe_on_) && CoopWorld::IsGimmick(known.first)) ||
                (logic_probe_on_ && (IsRoomAsker(known.first) || IsProbeSwitch(known.first)))) {  // the asker's trigger
                CoopWorld::GimmickProbe::Gimmick g;
                g.address = a;
                g.hash = known.second;
                g.name = known.first;
                for (std::size_t i = 0; i < 3; ++i) {
                    g.position[i] = r.Get<float>(a + kActorPosition + 4 * i).value_or(0.0f);
                }
                gimmicks_.push_back(std::move(g));
            }
            if (CoopStrike::OwnGameMob(known.first, CoopGoldMode::OwnSkulltulas())) {
                OwnMob m;
                m.address = a;
                m.name = known.first;
                for (std::size_t i = 0; i < 3; ++i) {
                    m.position[i] = r.Get<float>(a + kActorPosition + 4 * i).value_or(0.0f);
                }
                if (const auto v = LifeValue(r, a)) {
                    m.life = r.Get<s32>(v->first + 8);
                }
                own_mobs_.push_back(std::move(m));
            }
            if (!extra_unbound &&
                (IsShared(known.first) || CoopWorld::IsWorldObject(known.first) ||
                 CoopWorld::IsBlockAnchor(known.first) ||  // moved with its block (issue 147)
                 sync_.IsPropAt(a) ||  // a Trial run's chest (no chest is shared by its name)
                 (known.second != 0 && known.second != ~u64{0} && sync_.Taken(known.second)))) {
                Seen s;
                s.address = a;
                s.name = known.first;
                s.hash = known.second;
                if (s.hash == 0 || s.hash == ~u64{0}) {
                    s.body = BodyAt(r, a);  // fix-enemy-double-on-return-0152: told again after it slept
                }
                for (std::size_t i = 0; i < 3; ++i) {
                    s.position[i] = r.Get<float>(a + kActorPosition + 4 * i).value_or(0.0f);
                }
                if (const auto m = r.Get<std::array<float, 9>>(a + kActorRotation)) {
                    s.rotation = *m;
                }
                // Townspeople and enemies send the playing frame (PlaysByFrame).
                s.animation = PlaysByFrame(s.name)
                                  ? AnimationAt(r, a, 0, false, CoopNpcAnim::kSlotPlayFrame)
                                  : Animation(r, a);
                // Row 344: its model's stun look (a nut's, the boomerang's, the hookshot's blue), sent while not 0.
                {
                    ReaderGuest g(r);
                    const auto stun = CoopColors::ReadStun(g, a);
                    // Row 349: and its hurt look, the hit flash (red) and the damage look, sent while not 0.
                    const auto hurt = CoopColors::ReadHurt(g, a);
                    const bool stunned = stun && (stun->ratio != 0.0f || stun->shown != 0.0f);
                    const bool hurting = hurt && *hurt != CoopColors::Hurt{};
                    if (stunned || hurting) {
                        coop::protocol::ObjectLook look;
                        if (stunned) {
                            look.stun = stun->ratio;
                            look.stun_shown = stun->shown;
                        }
                        if (hurting) {
                            look.hurt = hurt->colour;
                            look.damage = hurt->damage;
                            look.damage_shown = hurt->damage_shown;
                        }
                        s.look = look;
                    }
                    // design-enemy-status-looks P1: its bad condition (frozen ...), sent while one is on (component 34).
                    s.status = CoopStatus::ReadStatus(g, a);
                }
                // design-boss-owner-model-0144 P2: a boss or part's own "takes no hit now", sent by its owner
                // (component 38) for its copies' weak point (CoopBossGuard).
                CoopBossNative::HitGuard weak_point_guard;  // (as read here, for the weak-point lines below)
                if (CoopObjects::IsBossOrPart(s.name)) {
                    if (const CoopBossNative::HitGuard hg = ReadHitGuard(r, a); hg.read) {
                        s.guard = hg.GuardBits();  // fix-boss-copy-nonleader-0151: both bits
                        weak_point_guard = hg;
                    }
                }
                if (const auto bone = CoopWeakPoint::WeakBone(s.name); !bone.empty() && sync_.Ours(a).value_or(false)) {
                    ReaderGuest g(r);
                    s.weak_bone = weak_bones_.Place(g, a, bone);  // design-boss-weak-points-0153
                }
                // fix-copy-asleep-hit-doubled-0144: what its Life step took of a kept change, read before its life.
                s.kept_taken = KeptTaken(r, a);
                // Its life, read between two reads of its hit id (NewHits).
                const auto life_value = LifeValue(r, a);
                std::optional<s32> life_read;
                std::optional<s32> max_read;
                const std::optional<u64> own_hit_life = NewHits(r, a, s, [&] {
                    if (life_value) {
                        life_read = r.Get<s32>(life_value->first + 8);
                        max_read = r.Get<s32>(life_value->second + 8);
                    }
                });
                if (CoopObjects::IsBossOrPart(s.name)) {
                    NoteWeakPoint(r, a, s, weak_point_guard);  // log lines only (coop_weak_point_log.h)
                }
                // Hide and seek: our own hit on a real enemy (never one a Villain's disguise holds here) costs half a
                // heart, through the game's own hit on our Link. Only one a Villain could be in: the server gives none
                // of a pack or a boss, and none in a boss room.
                if (own_hit_life && s.hit_ours.value_or(false) && sync_.Alone(a) && !InBossRoomHere() &&
                    !CoopHvGame::HiddenHere(a) && CoopHvSideGame::WrongHit(s.name)) {
                    CoopObjects::HurtOurLink(CoopHvSeek::kMistakeQuarters, s.position, s.position);
                    LOG_INFO(Core, "coop: hv: seek: wrong hit on {} {:#x}: half a heart", s.name, a);
                }
                // design-enemy-status-looks P0a: its bad condition (frozen, burning, shocked ...), log only. Our
                // form's actor is noted in the Link branch above (once a walk, one name), not here.
                if (a != CoopEnemyFormsGame::OurFormActor()) {
                    ReaderGuest g(r);
                    const auto ours = sync_.Ours(a);
                    const auto hit = boss_hit_ids_.find(a);
                    CoopStatus::Probe::BodyFacts f;
                    f.name = s.name;
                    f.side = !ours ? "none" : *ours ? "owner" : "copy";
                    f.slot0 = s.animation ? std::string_view(s.animation->name) : std::string_view{};
                    f.life = life_read;
                    if (hit != boss_hit_ids_.end()) f.hit = hit->second.print;
                    for (const auto& line : status_probe_.Note(g, a, f)) {
                        LOG_INFO(Core, "coop: objects: {}", line);
                    }
                }
                // Row 138 (2)(7): whether our own hit took life (its life the walk before, and now).
                bool own_hit_took_life = false;
                {
                    const auto last = hit_lives_.find(a);
                    own_hit_took_life = own_hit_life.has_value() &&
                                        CoopBossNative::OwnHitTookLife(
                                            last != hit_lives_.end() ? std::optional<s32>(last->second) : std::nullopt,
                                            life_read, s.kept_taken);
                    if (life_read) {
                        hit_lives_[a] = *life_read;
                    } else if (last != hit_lives_.end()) {
                        hit_lives_.erase(last);
                    }
                }
                // One model for every enemy (fable-g4-enemies; always on since enemy-sync phase 7 removed the
                // LICHII_COOP_ENEMY_BRAIN=0 old path): every plain Enemy_ is on the bosses' native path (the owner's brain
                // and action verbs through the game's own two functions, the copy's own brain's changes skipped),
                // so a copy's own AI no longer moves it against the owner's place. A plain one's Life is not held
                // and its death, own hit and own wake run its own brain (CoopBossNative, Boss::plain). Its
                // animation slots and its samples' hit place stay as a plain enemy's.
                if (OnBrainPath(s.name)) {
                    if (CoopEnemyShots::FiresGuardBall(s.name)) {
                        // fix-shield-nut-not-back-0152: its shots, made by every copy's own Shooter as a boss's are.
                        s.shooter = CoopBossShooter::TheTable().OwnerShots(a, SteadyNowMs());
                        s.shooter_body = CoopBossShooter::TheTable().OwnerBodies(a, SteadyNowMs());
                    }
                    if (const auto table = r.Ptr(a + kActorComponents)) {
                        s.bsa_component = r.Ptr(*table + CoopBossNative::addr::kComponentBsa).value_or(0);
                    }
                    if (s.bsa_component != 0) {
                        s.bsa = CoopBossNative::TheTable().OwnerState(a, &s.variants);
                        if (own_hit_life) {
                            (void)NewOwnHitAt(r, a, *own_hit_life, s.position, own_hit_took_life);
                        }  // our own hit: its own reaction runs (NoteOwnHit) unless it took life (NoteOwnDamage)
                    }
                }
                if (IsBossOrPart(s.name) || OnBrainPath(s.name)) {
                    // Boss turns (Session::next_turn): its attack as its own game says (the attributes of
                    // its current action verbs, Attack), sent in our samples so the server hands it on between attacks.
                    if (const auto table = r.Ptr(a + kActorComponents)) {
                        if (const auto bsa = r.Ptr(*table + CoopBossNative::addr::kComponentBsa); bsa && *bsa != 0) {
                            namespace ba = CoopBossNative::addr;
                            std::uint64_t bits = 0;
                            std::array<s32, ba::kBsaActionSlots> verbs{};
                            bool read = true;
                            for (std::size_t slot = 0; slot < ba::kBsaActionSlots && read; ++slot) {
                                const auto verb = r.Get<s32>(ba::ActionVerbAt(*bsa, slot));
                                const auto word = verb ? r.Get<u64>(ba::ActionAttributesAt(*bsa, *verb)) : std::nullopt;
                                read = verb && word;
                                if (read) {
                                    verbs[slot] = *verb;
                                    bits |= *word;
                                }
                            }
                            if (read) {
                                s.attacking = InAttackSequenceOf(a, bits, IsBossOrPart(s.name));
                                s.own_attack = ba::IsAttack(bits);  // fix-boss-stall-waits-0143 (+ review: Interrupt now)
                                NoteAttackEdge(a, s.name, *s.attacking, verbs, bits);
                                // fix-owner-bounce-guard-0144: whom it attacks, only for an attacking plain enemy of
                                // ours (Sync's owner fight flag; no read for the others: cost).
                                if (*s.attacking && !IsBossOrPart(s.name) && sync_.Self() != 0 &&
                                    sync_.OwnerOf(a).value_or(0) == sync_.Self()) {
                                    ReadAimAtOther(r, a, sync_.Self(), s);
                                }
                            }
                            if (move_probe_on_ && read && IsBossOrPart(s.name)) {  // row 287
                                CoopMoveProbe::Seen seen;
                                seen.actor = a;
                                seen.name = s.name;
                                seen.owner = sync_.OwnerOf(a).value_or(0);
                                seen.ours = seen.owner != 0 && seen.owner == sync_.Self();
                                seen.verbs = verbs;
                                seen.animation = s.animation ? s.animation->name : std::string{};
                                seen.at = s.position;
                                for (const auto& line :
                                     move_probe_.Look([&r](u64 at) { return r.Get<u64>(at); }, seen)) {
                                    LOG_INFO(Core, "coop: {}", line);
                                }
                            }
                        }
                    }
                }
                // Row 149: its blackboard move state; row 287: its CCT move state (every actor the table lists: the
                // bosses and parts, and the plain enemies of the brain path).
                if (auto brain = CoopBrainState::TheTable().OwnerBoard(a)) {
                    if (s.name == CoopGanonHelpers::kGanon) {  // raid: whose light arrows count goes with him
                        auto& fight = CoopGanonArrows::TheFight();
                        std::lock_guard lock(fight.mutex);
                        if (fight.arrows.On()) {
                            CoopBrainState::PutExtra(*brain, CoopBrainState::kArrowsKey, fight.arrows.State());
                        }
                    }
                    s.brain = CoopBrainState::ToKeyed(*brain);
                }
                s.parts_join = CoopBrainState::TheTable().PartsJoin(a);  // design-boss-part-targets 6a
                if (IsBossOrPart(s.name)) {
                    s.asleep = r.Get<u32>(a + kActorState).value_or(kStateAlive) == kStateAsleep;
                    s.boss_hit_ours = s.hit_ours;  // fix-boss-guest-hit-kd-0151: N4's whose-hit for a boss
                    s.hit_ours.reset();  // issue 133: whose hit is for plain enemies (bosses: NewOwnHitAt, their sync)
                    // issue 150; design-boss-copy-smooth-0151 P1: their playing frames (+0x10c), as slot 0's.
                    s.slots = OtherSlots(r, a, PlaysByFrame(s.name) ? CoopNpcAnim::kSlotPlayFrame : kAsSlotFrame);
                    if (PlaysByFrame(s.name)) {
                        // design-boss-copy-smooth-0151 S1: each slot's play count (component 41).
                        if (anim_play_counts_.size() > 256 && !anim_play_counts_.contains(a)) {
                            anim_play_counts_.clear();
                        }
                        auto& counts = anim_play_counts_[a];
                        counts.resize(1 + s.slots.size());
                        s.anim_plays.push_back(s.animation ? counts[0].See(s.animation->name, s.animation->frame)
                                                           : counts[0].Count());
                        for (std::size_t i = 0; i < s.slots.size(); ++i) {
                            s.anim_plays.push_back(
                                counts[i + 1].See(s.slots[i].animation.name, s.slots[i].animation.frame));
                        }
                    }
                    // Native boss sync (coop_boss_native.h): its BSA
                    // component, and our game's verbs for it when it is ours.
                    if (const auto table = r.Ptr(a + kActorComponents)) {
                        s.bsa_component = r.Ptr(*table + CoopBossNative::addr::kComponentBsa).value_or(0);
                    }
                    s.bsa = CoopBossNative::TheTable().OwnerState(a, &s.variants);
                    s.orders = CoopBossOrders::TheTable().OwnerOrders(a);  // row 222: its manager's orders, ours
                    s.part_orders = CoopBossOrders::TheTable().RootOrders(a);  // S4: a root's orders per part, ours
                    s.shooter = CoopBossShooter::TheTable().OwnerShots(a, SteadyNowMs());  // rows 222, 286: ours
                    s.shooter_body = CoopBossShooter::TheTable().OwnerBodies(a, SteadyNowMs());  // (component 39)
                    s.shot_fields = CoopBossFields::TheTable().OwnerFields(a, SteadyNowMs());  // (component 51)
                    if (CoopBossLook::TheTable().On() && CoopBossLook::SendsLook(s.name)) {
                        ReaderGuest look_guest(r);
                        s.look_ik = CoopBossLook::ReadSlots(look_guest, a);  // fix-twinrova-beam (component 45)
                        if (sync_.Ours(a) == true) CoopBossLook::TheTable().NoteOurs(a, s.name, s.look_ik);
                    }
                    s.rally_done = CoopBossRally::TheRally().DoneMask(s.name, CoopBossAim::TheBoard().Self());
                    s.shots = CoopBossShots::TheTable().OwnerShots(a, CoopEvery::NowUs());  // PR #335: its shots, ours
                    if (s.name == CoopGanonHelpers::kGanon && own_hit_life && s.boss_hit_ours.value_or(false) &&
                        s.stun_cause == static_cast<std::uint8_t>(coop::protocol::DamageCause::light_arrow)) {
                        NoteOwnGanonArrow();
                    }
                    // boss-group-hits: who has hit him at this opening, our own Link too (his hit, or his shot's that
                    // moved no hit id).
                    s.boss_group = CoopBossGroup::TheCounter().Out(s.name);
                    s.own_shot_end = CoopBossNative::TheTable().OwnShotNear(s.position);
                    if (const auto* rule = CoopBossGroup::RuleOf(s.name);
                        rule != nullptr && rule->counts == CoopBossGroup::Counts::no_life) {
                        // King Dodongo: a bomb he ate is its thrower's, whoever his hit names (or nobody).
                        const std::uint64_t now_ms = CoopEvery::NowUs() / 1000;
                        for (const auto& end : CoopBossGroup::TheBombs().Take(s.position, now_ms)) {
                            CoopBossGroup::TheCounter().Hit(s.name, end.player, false, now_ms);
                            s.own_shot_end = s.own_shot_end || end.player == CoopBossAim::TheBoard().Self();
                        }
                    }
                    if ((own_hit_life && s.boss_hit_ours.value_or(false)) ||
                        (!own_hit_life && CoopBossGroup::RuleOf(s.name) != nullptr &&
                         CoopBossNative::TheTable().OwnShotNear(s.position))) {
                        CoopBossGroup::TheCounter().Hit(s.name, CoopBossAim::TheBoard().Self(), own_hit_took_life,
                                                        CoopEvery::NowUs() / 1000);
                    }
                    if (CoopBossSistersHold::IndexOf(s.name)) {
                        s.boss_group = CoopBossSistersHold::TheHold().Out(s.name);
                        if (own_hit_life && s.boss_hit_ours.value_or(false)) {
                            CoopBossSistersHold::TheHold().Hit(s.name, CoopBossAim::TheBoard().Self(),
                                                               own_hit_took_life, CoopEvery::NowUs() / 1000);
                        }
                    }
                    if (own_hit_life) {
                        s.hit_at = NewOwnHitAt(r, a, *own_hit_life, s.position, own_hit_took_life);
                        NoteWeakBoneHit(r, a, *own_hit_life, s);  // log line only
                    } else if (CoopBossNative::TheTable().OwnShotNear(s.position)) {
                        // Issue 150: our shot's weak-point hit that took no life (no hit id moved):
                        // a copy runs its own reaction, the stun (the boss's own AI; NoteOwnShotEnd).
                        CoopBossNative::TheTable().NoteOwnHit(a, true);
                    }
                }
                if (const auto value = life_value) {
                    const auto life = life_read;
                    const auto max = max_read;
                    if (life && max) {
                        s.life = coop::protocol::ObjectLife{*life, *max};
                        const auto table = r.Ptr(a + kActorComponents);
                        if (const auto component = table ? r.Ptr(*table + kComponentLife) : std::nullopt) {
                            life_components.emplace(*component, a);  // (whose Life step is whose: StepHits)
                            s.life_component = *component;
                            if (CoopDifficulty::IsEnemy(s.name, false)) {  // difficulty: its hits are scaled
                                const bool no_spot = extras_.NoSpot(s.hash);
                                if (const auto elite = StoryElite(s.name, s.hash)) {
                                    CoopDifficulty::TheKinds().Mark(*component, CoopDifficulty::Kind::rogue_enemy_life,
                                                                    *elite);
                                } else {
                                    CoopDifficulty::TheKinds().Mark(*component,
                                                                    CoopDifficulty::LifeKind(s.name, s.hash, no_spot),
                                                                    no_spot ? s.hash : 0,
                                                                    CoopBossPieces::IsGanon(s.name)
                                                                        ? CoopGanonRaid::LifePct(CoopGanonRaid::ThePlayers().load(),
                                                                                                 s.name == CoopGanonHelpers::kGanonSecond)
                                                                        : std::uint16_t{100});
                                }
                            } else {
                                CoopDifficulty::TheKinds().Forget(*component);  // (a reused address)
                            }
                        }
                    }
                }
                // Row 97: whether our running event binds it (coop_event_member.h). Read only
                // while our Link is in an event; the Sync claims such an actor at any distance.
                if (TheLocalEvent().load()) {
                    s.event_member = member_of(a, s.name);
                    // design-pause-run-v2 phase 3 (appendix D2.2): the gate refused its pause in this event.
                    s.refused = CoopEventRefused::TheSet().Has(a);
                }
                // Row 138(8) (coop_sensor_claim.h): whether our Link is in its area by its own sensor input
                // (Jabu-Jabu's mouth). Read only; a placement whose live logic has none of the inputs is
                // not read again.
                if (CoopSensorClaim::Kind(s.name)) {
                    const auto none = no_area_.find(a);
                    if (none == no_area_.end() || none->second != s.hash) {
                        if (const auto plugs = CoopLogicProbe::Read([&r](u64 x) { return r.Get<u64>(x); }, a)) {
                            s.sensor_in_area = CoopSensorClaim::InArea(*plugs);
                            if (!s.sensor_in_area) {
                                if (no_area_.size() >= kNoAreaMax) no_area_.clear();
                                no_area_.insert_or_assign(a, s.hash);
                            }
                        }
                    }
                }
                out.push_back(std::move(s));
            }
            names.emplace(a, std::move(known));
        }
        names_ = std::move(names);
        if ((!gs_found.empty() || !gs_items_.Empty()) && gs_every_.Due(CoopEvery::NowUs())) {
            GsWalk(r, gs_found);
        }
        CoopHvSpiritGame::NoteActors(names_);  // Heroes vs Villains: a spirit's doors (coop_hv_spirit_game.h)
        NoteFallingRocks();  // row 234: Volvagia's rocks, per game
        if (CoopWorldSnapshot::TheStore().Enabled() &&  // the play-test bridge's world (off: this one atomic load)
            world_every_.Due(CoopEvery::NowUs())) {
            PublishWorld(r, player, world_frame, names_);
        }
        stamps_ = std::move(stamps);
        life_components_ = std::move(life_components);
        {   // design-enemy-health-display P2: the boss copies' owner life by Life component (OwnerLives), whole walk
            const auto copies = sync_.BossCopyLives();
            std::vector<OwnerLives::Entry> lives;
            if (!copies.empty()) {
                for (const auto& [component, actor] : life_components_) {
                    if (const auto c = copies.find(actor); c != copies.end()) lives.push_back({component, c->second});
                }
            }
            TheOwnerLives().Publish(lives, CoopDifficulty::SteadyMs());
        }
        // Row 270: the walk is whole: the addresses it no longer marks, and the Life components it no longer sees
        // (but for one a kept give still waits on: StaleGiven), free their slots.
        CoopDifficulty::TheKinds().Sweep();
        CoopSpawn::TheDirector().SetTells(main_, story_elite_tells_);
        CoopStoryElite::TheBoard().Set(std::exchange(story_elite_names_, {}));
#ifdef COOP_HOOKSHOT
        CoopActorEvents::TheLifeTable().Sweep([this](u64 component) {
            return life_components_.contains(component) ||
                   std::any_of(life_given_.begin(), life_given_.end(),
                               [component](const LifeGiven& g) { return g.component == component; });
        });
#endif
        CoopDbno::NoteEnemiesNear(player && CoopDbno::AnyNear(*player, foes));
        if (hv_probe) {
            const std::array<float, 3> link_at = player ? std::array<float, 3>{(*player)[0], (*player)[1], (*player)[2]}
                                                        : std::array<float, 3>{};
            CoopHvProbe::NoteEnemies(main_, std::move(hv_seen), player ? &link_at : nullptr);
        }
        if (hv_game) {
            const std::array<float, 3> link_at = player ? std::array<float, 3>{(*player)[0], (*player)[1], (*player)[2]}
                                                        : std::array<float, 3>{};
            CoopHvGame::NoteEnemies(main_, std::move(hv_game_seen), player ? &link_at : nullptr);
        }
        sync_.SetPlayer(player);
        if (!dbno_link) {
            // fix-dbno-world-check-no-work-0144: no Link of ours in this walk (a scene load, the title, Character
            // Select's Customize screen, a save load): the down's body names no actor until he is seen again (the
            // Crawl never calls the game on the gone one).
            CoopDbno::SetOurComponents(0, 0, false, 0);
            CoopDbno::SetOurLifeComponent(0);
        }
        NoteOurLinkHit();  // row 230: a Redead's or Gibdo's scream on our Link (its Life step's hits)
        sync_.SetLures(CoopProjectiles::TheLures().Get());  // issue 151: our cast lures
        player_ = player;
        {  // issue 144 / scrub sales: a scrub near our Link or bound into our event holds its flags
            const std::uint64_t now_us = CoopEvery::NowUs();
            for (const TalkScrub& t : talk_scrubs) {
                float distance = std::numeric_limits<float>::infinity();  // no player: only the event counts
                if (player) {
                    float d2 = 0.0f;
                    for (std::size_t i = 0; i < 3; ++i) {
                        const float d = t.at[i] - (*player)[i];
                        d2 += d * d;
                    }
                    distance = std::sqrt(d2);
                }
                CoopScrubTalk::TheNear().See(t.hash, distance, now_us, t.in_event);
                CoopScrubSale::TheBusy().See(t.hash, distance, now_us, t.in_event);
            }
        }
        const std::vector<std::string_view> rally_makers = RallyMakers(rally_balls);
        CoopBossRally::TheRally().Balls(rally_makers, SteadyNowMs());  // design-boss-rally-0151 P-C: PC-1's lock
        sync_.SetRallyMakers(rally_makers);  // row 211: for this walk's Tick (AttackWithRally)
        // fix-rally-ball-dies-on-copy-0152: other players' bodies let the ball pass (Place), and a returned ball that
        // never reached our boss still counts.
        // fix-phantom-ball-wrong-player-0152: only for a ball that was shot: not one he still charges (state 1: the
        // player it is for must stay his target until the shot) and not one sent back to him.
        {
            std::vector<std::array<float, 3>> shot;
            std::vector<CoopBossRally::BallAge::Ball> aged;
            bool back = false;
            bool out = false;
            for (const auto& ball : rally_at) {
                const u64 parts = r.Get<u64>(ball.actor + CoopShotReflect::addr::kActorComponents).value_or(0);
                const u64 shootable =
                    parts ? r.Get<u64>(parts + CoopShotReflect::addr::kComponentShootable).value_or(0) : 0;
                const s32 state =
                    shootable ? r.Get<s32>(shootable + CoopShotReflect::addr::kShootableState).value_or(-1) : -1;
                if (state != kRallyBallCharged && state != CoopShotReflect::addr::kStateReflected) {
                    shot.push_back(ball.at);  // (not read: as shot)
                }
                back = back || state == CoopShotReflect::addr::kStateReflected;
                out = out || state == CoopShotReflect::addr::kRecordStateShot;
                aged.push_back({ball.actor, ball.at, state});
            }
            ball_pass_.Balls(shot, SteadyNowMs());
            // fix-ganondorf-ball-far-0153: the next pick waits until the ball flies back to him.
            if (back || out) {
                for (const std::string_view maker : rally_makers) {
                    CoopBossRally::TheRally().Flight(maker, back, SteadyNowMs());
                }
            }
            // The same, log only: orbs left on both screens after Ganondorf's charge attack.
            for (const auto& old : ball_age_.See(aged, SteadyNowMs())) {
                const auto name = names_.find(old.actor);
                LOG_INFO(Core, "coop: bosses: rally: ball {:#x} ({}) stays: state {} for {} ms, moved {:.1f} m in it, {} "
                         "rally balls here", old.actor, name != names_.end() ? name->second.first : std::string("?"),
                         old.state, old.ms, old.moved, aged.size());
            }
        }
        // fix-rally-ball-waits-for-player-0152: this walk's balls and their boss, for Place.
        rally_wait_.clear();
        rally_wait_boss_ = 0;
        for (const auto& ball : rally_at) {
            rally_wait_.push_back(ball.actor);
        }
        if (!rally_wait_.empty()) {
            const auto boss = std::find_if(actors.begin(), actors.end(), [this](u64 a) {
                const auto name = names_.find(a);
                return name != names_.end() && CoopBossRally::HasRally(name->second.first);
            });
            rally_wait_boss_ = boss != actors.end() ? *boss : 0;
        }
        for (const auto& lost : return_watch_.See(
                 rally_at,
                 [&](u64 boss) {
                     return std::find(actors.begin(), actors.end(), boss) != actors.end()
                                ? r.Get<std::array<float, 3>>(boss + kActorPosition)
                                : std::nullopt;
                 },
                 SteadyNowMs())) {
            if (lost.reached) {
                sync_.BallReached(lost.boss, lost.from, sync_.Self(), share_now_us_);
            } else {
                sync_.BallLost(lost.boss, lost.from, sync_.Self(), share_now_us_);
            }
        }
        // fix/boss-rally-fable-0152: where each rally ball is, twice a second, in every game: one run's two logs show
        // whether the games' balls fly together.
        if (!rally_at.empty() && SteadyNowMs() - rally_at_said_ms_ >= 500) {
            rally_at_said_ms_ = SteadyNowMs();
            for (const auto& ball : rally_at) {
                const u64 parts = r.Get<u64>(ball.actor + CoopShotReflect::addr::kActorComponents).value_or(0);
                const u64 shootable =
                    parts ? r.Get<u64>(parts + CoopShotReflect::addr::kComponentShootable).value_or(0) : 0;
                LOG_INFO(Core, "coop: bosses: rally: ball {:#x} at {:.1f} {:.1f} {:.1f}, state {}", ball.actor,
                         ball.at[0], ball.at[1], ball.at[2],
                         shootable ? r.Get<s32>(shootable + CoopShotReflect::addr::kShootableState).value_or(-1) : -1);
            }
        }
        for (const std::string& note : return_watch_.TakeNotes()) {
            LOG_INFO(Core, "coop: bosses: rally: {}", note);
        }
        // Rows 177/211, design-boss-rally-0151 P-A: a rally ball is one shared ball (never a split shot), so the one
        // our Link sent back is the owner's: in the owner's game its boss's own AI answers it; in a copy's game the
        // swing goes to the owner as DAMAGE rally_return (cause 15, with the owner's shot index and seq and our Link's
        // distance: CoopBossShooter::Table::OurReturn, sent by the boss copy's Tick). No copy runs an answer of its
        // own (NoteOwnRally gone).
        for (std::size_t i = 0; i < rally_returned_at.size(); ++i) {
            {   // fix-phantom-ganon-rally-0152: its hit on our copy of him is ours then (NewHits)
                ReaderGuest guest(r);
                our_returns_.Note(rally_returned_at[i],
                                  CoopBossShooter::TheTable().SentBackByOwner(guest, rally_returned_at[i]),
                                  SteadyNowMs());
                // fix-shield-nut-r3-0152: a Deku Scrub's or an Octorok's: our copy of it answers the hit itself.
                if (our_returns_.Ours(rally_returned_at[i])) {
                    if (const u64 maker = CoopBossShooter::TheTable().GuardCopyOf(guest, rally_returned_at[i])) {
                        CoopBossNative::TheTable().NoteOurReturn(maker);
                    }
                }
            }
            if (std::find(rally_said_.begin(), rally_said_.end(), rally_returned_at[i]) == rally_said_.end()) {
                float distance = std::numeric_limits<float>::infinity();
                if (player) {
                    if (const auto at = r.Get<std::array<float, 3>>(rally_returned_at[i] + kActorPosition)) {
                        float d2 = 0.0f;
                        for (std::size_t k = 0; k < 3; ++k) {
                            const float d = (*at)[k] - (*player)[k];
                            d2 += d * d;
                        }
                        distance = std::sqrt(d2);
                    }
                }
                ReaderGuest guest(r);
                bool hold = false;  // the final volley: others have yet to send one back
                for (const std::string_view maker : CoopEnemyShots::MakersOf(rally_returned[i])) {
                    hold = hold || CoopBossRally::TheRally().Hold(maker, 0, SteadyNowMs());
                }
                const bool said = CoopBossShooter::TheTable().OurReturn(guest, rally_returned_at[i], distance,
                                                                        SteadyNowMs(), hold);
                if (said) {
                    // design-boss-rally-0151 P-C: the owner: our Link's own return; its boss's next pick (Steer). (A
                    // copy's boss is not steered here: Returned leaves it.)
                    for (const std::string_view maker : CoopEnemyShots::MakersOf(rally_returned[i])) {
                        CoopBossRally::TheRally().Returned(maker, 0, SteadyNowMs());
                    }
                }
                LOG_INFO(Core, "coop: objects: {} {:#x} sent back by our Link: its owner's boss answers it (one "
                               "shared ball, rows 177/211){}",
                         rally_returned[i], rally_returned_at[i], said ? ", said to the owner" : "");
            }
        }
        rally_said_ = std::move(rally_returned_at);
        if (debug_) {  // research: the field grass that is no actor (world.md)
            for (const std::string& line : foliage_.Look(
                     [&r](u64 address) { return r.Get<u64>(address); }, main_, player)) {
                LOG_INFO(Core, "coop: {}", line);
            }
        }
        return true;
    }

    // AS slot 0 of an actor: command name, frame, rate (as PlayerReader).
    std::optional<coop::protocol::Animation> Animation(Reader& r, u64 a) {
        return AnimationAt(r, a, 0, false);
    }

    // The AS controller of an actor and its slot count.
    std::optional<std::pair<u64, s32>> AsController(Reader& r, u64 a) {
        const auto table = r.Ptr(a + kActorComponents);
        const auto as = table ? r.Ptr(*table + kComponentsAs) : std::nullopt;
        const auto inner = as ? r.Ptr(*as + kAsInner) : std::nullopt;
        const auto controller = inner ? r.Ptr(*inner + kAsController) : std::nullopt;
        if (!controller) {
            return std::nullopt;
        }
        const s32 count = static_cast<s32>(r.Get<u32>(*controller + kAsSlotCount).value_or(0));
        if (count < 1 || count > 64) {
            return std::nullopt;
        }
        return std::make_pair(*controller, count);
    }

    // Issue 150: a boss's AS slots after slot 0 (Gohma's eye guard and
    // eyelids), up to kMaxObjectSlots. A slot that plays nothing is sent with
    // an empty name (the copy leaves its own slot alone then).
    std::vector<coop::protocol::SlotAnimation> OtherSlots(Reader& r, u64 a, u64 frame_at) {
        std::vector<coop::protocol::SlotAnimation> out;
        const auto c = AsController(r, a);
        if (!c) {
            return out;
        }
        const s32 last = std::min<s32>(c->second - 1, static_cast<s32>(coop::protocol::kMaxObjectSlots));
        for (s32 i = 1; i <= last && i <= coop::protocol::kMaxSlotIndex; ++i) {
            if (auto anim = AnimationAt(r, a, i, true, frame_at)) {
                out.push_back({static_cast<std::uint8_t>(i), std::move(*anim)});
            }
        }
        return out;
    }

    // AS slot `index` of an actor. empty_ok: a slot that plays nothing gives
    // an empty name (slot 0 gives nothing then).
    std::optional<coop::protocol::Animation> AnimationAt(Reader& r, u64 a, s32 index,
                                                         bool empty_ok,
                                                         u64 frame_at = kAsSlotFrame) {
        const auto c = AsController(r, a);
        if (!c || index >= c->second) {
            return std::nullopt;
        }
        const auto array = r.Ptr(c->first + kAsSlotArray);
        const auto slot = array ? r.Ptr(*array + kAsSlotEntry * static_cast<u64>(index)) : std::nullopt;
        const auto name_at = slot ? r.Ptr(*slot + kAsSlotName) : std::nullopt;
        if (!name_at) {
            return std::nullopt;
        }
        const auto chunk = r.Get<std::array<char, 64>>(*name_at);
        if (!chunk) {
            return std::nullopt;
        }
        const std::size_t n = strnlen(chunk->data(), chunk->size());
        if (n == 0 && empty_ok) {
            return coop::protocol::Animation{std::string(), 0.0f, 0.0f};
        }
        if (n == 0 || n >= chunk->size()) {
            return std::nullopt;
        }
        for (std::size_t i = 0; i < n; ++i) {
            if ((*chunk)[i] < 0x20 || (*chunk)[i] > 0x7e) {
                return std::nullopt;
            }
        }
        const float frame = r.Get<float>(*slot + frame_at).value_or(0.0f);
        const float rate = r.Get<float>(*slot + kAsSlotRate).value_or(1.0f);
        if (!std::isfinite(frame) || !std::isfinite(rate) || std::fabs(frame) > 1e5f ||
            std::fabs(rate) > 100.0f) {
            return std::nullopt;
        }
        return coop::protocol::Animation{std::string(chunk->data(), n), frame, rate};
    }

    // The life and max value entries ([life + 0x1c10], [life + 0x1c18]).
    // Where a boss's incoming hit our game took since the last walk landed: its Life component took a hit of our
    // game's own (NewHits), and the record's hit place (+0x240 + 0x3c, kHitTemplate's
    // "the hit's place") is finite and within kHitNearBoss of the boss. Only that one named field leaves this
    // game (DAMAGE's hit_at); the owner's game builds the rest of the hit itself (boss-intro).
    static constexpr float kHitNearBoss = 12.0f;
    static constexpr u64 kHitPlace = 0x27c;
    // Issue 133 (whose hit): our game's own hit's attacker, the actor its Life component's hit record names (HitAttacker:
    // the record's +0x240 word is a handle): ours when our Link, its sword or one of our own projectiles made it
    // (Seen::hit_ours).
    // actor: its Life's last look (every actor with a Life component): the game's last taken record id (+0x1b94)
    // and our replay its step took (CoopHitReplay::StepLook, replay-handle-0122)
    std::unordered_map<u64, CoopHitReplay::StepLook> boss_hit_ids_;
    std::unordered_map<u64, s32> hit_lives_;     // actor: its life the walk before (OwnHitTookLife), same actors
    // Whose hits reached this actor since the last walk (Seen::own_hit, Seen::replay_hit, CoopHitReplay::MovesSince):
    // the Replayer's table says its step took a replay of ours; a new last record id (+0x1b94, the attack's own id)
    // that is not that replay's is our game's own hit. Returns its Life component when our game's own hit came (for
    // a boss's hit place). (+0x1b18 is the attacker's link id, never a hit id: B #214.)
    //
    // `read_life` reads the actor's life. It runs between two reads of the hit id: the game's Life step sets both on
    // the calc thread while this walk reads them one after the other, so a step landing between the reads would
    // show its id and its fall in different walks (review of 367e23f3: a replay's fall booked as harm on our Link
    // and its PvP hit dealt again; on a copy, our own hit's fall booked as the replay landing). When the id moved
    // between the reads, the life is read again after it, so the id and the life read are of the same step.
    template <typename ReadLife>
    std::optional<u64> NewHits(Reader& r, u64 a, Seen& s, ReadLife&& read_life) {
        const auto table = r.Ptr(a + kActorComponents);
        const auto life = table ? r.Ptr(*table + kComponentLife) : std::nullopt;
        const auto first = life ? TakenPrint(r, *life) : std::nullopt;
        const u32 first_taken = life ? TheMover().TakenId(*life) : CoopHitReplay::kNoId;
        read_life();
        const auto id = life ? TakenPrint(r, *life) : std::nullopt;
        const u32 taken = life ? TheMover().TakenId(*life) : CoopHitReplay::kNoId;
        if ((first && id && *first != *id) || first_taken != taken) {
            read_life();  // (a step landed between the reads: its life, after its id)
        }
        if (!id) {
            return std::nullopt;
        }
        const CoopHitReplay::StepLook now{*id, taken};
        const auto [it, fresh] = boss_hit_ids_.try_emplace(a, now);
        s.hit_id_read = !fresh;
        if (fresh) {
            return std::nullopt;
        }
        const CoopHitReplay::StepLook before = std::exchange(it->second, now);
        CoopHitReplay::StepMoves moved = CoopHitReplay::MovesSince(before, now, TheMover().ReplayPrint(*life));
        s.replay_hit = moved.replay;
        // guest-stun-3: a hit that came and was cleared between two walks can leave the same emptied copy as before it
        // (lane 12-23, Big Octo: 3 of 4 guest hits missed): the hook's table still has it.
        std::optional<CoopHitReplay::KeptHit> kept;
        if (!moved.replay && !moved.own) {
            const auto copy = CoopHitReplay::ReadTakenCopy(
                *life, [&r](std::uint64_t at, void* out, std::size_t size) { return r.Read(at, out, size); });
            if (copy && CoopHitReplay::Emptied(*copy)) {
                kept = TheMover().Kept().Take(*life, CoopDifficulty::SteadyMs());
            }
            if (!kept) {
                return std::nullopt;
            }
            moved.own = true;
        }
        // Protocol 14 (every hit shows on every screen): the hit its damage step took, as it took it (our own on
        // a copy goes with our DAMAGE; any on our own enemy, replays too, goes in its samples for the copies).
        s.hit_record = ReadHitRecord(r, *life);
        // guest-stun-3: the game cleared the record already. The hook kept the hit we missed; none kept: the clearing
        // itself was the change (the walk before had the hit, or it was our replay's), no hit.
        if (kept) {
            s.hit_record = kept->record;
        } else if (s.hit_record && CoopHitReplay::Emptied(CoopHitReplay::CopyOf(*s.hit_record))) {
            if (moved.own) kept = TheMover().Kept().Take(*life, CoopDifficulty::SteadyMs());
            if (kept) {
                s.hit_record = kept->record;
            } else if (moved.own && CoopActorEvents::LifeStepSeen().load(std::memory_order_relaxed)) {
                if (!moved.replay) s.hit_record.reset();
                return std::nullopt;
            }
        } else {
            TheMover().Kept().Walked(*life, *id);
        }
        if (!moved.own) {
            return std::nullopt;  // our replay of the owner's hit, not one of our game's
        }
        s.own_hit = true;
        {   // design-rogue-item-upgrades-0144 P2 / W3: our item's cause (none: no cond row of ours covers it)
            const CoopRogueItemsGame::HitCause hc = CoopRogueItemsGame::TakeHitCause(*life);
            s.hit_cause = hc.cause;
            s.hit_of = hc.of;
        }
        u64 attacker = kept ? kept->attacker : HitAttacker(r, *life);
        ReaderGuest guest(r);
        s.hit_ours = CoopProjectiles::HitIsOurs(attacker, our_link_, CoopProjectiles::TheOwnShots(), CoopEvery::NowUs(),
                                                SlotZeroPiece(guest, our_link_));
        if (attacker == 0) {
            // An arrow goes away as it hits (lane 12-22: a guest's on Bongo Bongo's hand, 5 of 5), and HitAttacker names
            // no actor going away. Ours only when the actor the hit still names is a shot of ours: never by its kind
            // (another player's arrow can hit the same enemy in the same moment).
            const u64 named = kept ? kept->named : CoopHitReplay::NamedLifeAttacker(
                *life, [&r](std::uint64_t at, void* out, std::size_t size) { return r.Read(at, out, size); });
            if (CoopProjectiles::TheOwnShots().Was(named, CoopEvery::NowUs())) {
                s.hit_ours = true;
                attacker = named;
            }
        }
        if (!*s.hit_ours && IsOrHolds(guest, our_link_, attacker) && !r.Name(attacker).starts_with("Weapon_Shield")) {
            s.hit_ours = true;  // guest-stun-2: a piece in another hand slot (never the shield: that hit is the enemy's)
        }
        s.stun_cause = StunCauseOf(r, attacker, *s.hit_ours, s.hit_record);
        if (!*s.hit_ours) NotOursNotes(r, *life, attacker, s);
        // design-form-attack A1 step 4d (appendix D2, gate F2): a hit whose attacker is our form is our hit, as the
        // sword's (kill credit, the copy's drop beside another player's blast, a zero-damage hit replayed).
        if (!*s.hit_ours && IsOurForm(guest, attacker)) {
            s.hit_ours = true;
            const std::string kind(CoopEnemyFormsGame::ChosenKind());
            if (form_hit_kinds_.insert(kind).second) {
                LOG_INFO(Core, "coop: actors: form hit on {:#x} '{}': ours (attacker our form, {})", a, s.name, kind);
            }
        }
        // fix-phantom-ganon-rally-0152, fix-shield-nut-r2-0152: the ball our Link sent back hit our copy. The game names
        // the ball's maker, or nobody once the ball is gone, so the hit was read as nobody's. The enemy's name is
        // s.name: never names_, whose entry this walk has moved out by now (Collect: an empty name, so this check
        // never ran for any enemy). A Deku Scrub's or an Octorok's: our hit, said to its owner as any other. Phantom
        // Ganon and Ganondorf: said in the log only. Their owner's game answers the return itself (Sync::BallReached,
        // BallLost), and a stun said too would replay a second hit on him.
        if (!*s.hit_ours) {
            const bool guard_shot = CoopEnemyShots::FiresGuardBall(s.name);
            if ((guard_shot || CoopBossRally::HasRally(s.name)) && our_returns_.Hit(a, attacker, SteadyNowMs())) {
                s.hit_ours = guard_shot;
                LOG_INFO(Core, "coop: objects: a hit on {} by '{}' ({:#x}): the ball our Link sent back, {}", s.name,
                         attacker != 0 ? r.Name(attacker) : std::string("nobody"), attacker,
                         guard_shot ? "our hit" : "his owner's game answers the return");
            }
        }
        NoteHitRecord(r, *life, attacker, s);  // log lines only (coop_weak_point_log.h)
        return *life;
    }

    // build-boss-weak-points-p0-0152 (log lines only, in a session only; coop_weak_point_log.h): the record of a hit of
    // our own game's on an enemy, said once per kind of hit.
    void NoteHitRecord(Reader& r, u64 life, u64 attacker, const Seen& s) {
        if (!sharing_ || sync_.Self() == 0 || !s.hit_record || !s.name.starts_with("Enemy_")) {
            return;
        }
        std::array<u32, CoopHitReplay::kRecKindEnd - CoopHitReplay::kRecKind> words{};
        for (std::size_t i = 0; i < words.size(); ++i) {
            words[i] = (*s.hit_record)[CoopHitReplay::kRecKind + i];
        }
        const auto shot = CoopProjectiles::TheOwnShots().NewestIn(~0u, CoopEvery::NowUs());
        CoopWeakPointLog::TheLog().HitRecord(s.name, attacker != 0 ? r.Name(attacker) : std::string("nobody"),
                                             s.hit_ours.value_or(false), shot ? static_cast<int>(shot->cause) : -1,
                                             words, (*s.hit_record)[CoopHitReplay::kRecStrength],
                                             r.Get<s32>(life + kHitAmount).value_or(0));
    }
    // The same: a new hit of our own game's on a boss with a weak bone (design-boss-weak-points-0153): how far from that
    // bone it landed and the record's direction words, so the bone's place and the judged hit can be checked. Capped.
    void NoteWeakBoneHit(Reader& r, u64 a, u64 life, const Seen& s) {
        const auto name = CoopWeakPoint::WeakBone(s.name);
        if (name.empty() || !s.hit_at || !sharing_ || weak_bone_lines_ >= 60) {
            return;
        }
        ++weak_bone_lines_;
        ReaderGuest guest(r);
        const auto bone = weak_bones_.Place(guest, a, name);
        const auto way = r.Get<std::array<float, 3>>(life + kHitRecord + 4 * CoopHitReplay::kRecWay)
                             .value_or(std::array<float, 3>{});
        const auto from = r.Get<std::array<float, 3>>(life + kHitRecord + 4 * CoopHitReplay::kRecFrom)
                              .value_or(std::array<float, 3>{});
        LOG_INFO(Core, "coop: weak point: hit place on {}: {:.2f} {:.2f} {:.2f}, its {} at {}, along {:.2f} {:.2f} {:.2f}, "
                       "from {:.2f} {:.2f} {:.2f}",
                 s.name, (*s.hit_at)[0], (*s.hit_at)[1], (*s.hit_at)[2], name,
                 bone ? fmt::format("{:.2f} {:.2f} {:.2f} ({:.2f} m off)", (*bone)[0], (*bone)[1], (*bone)[2],
                                    CoopWeakPoint::Apart(*bone, *s.hit_at))
                      : std::string("? (not read)"),
                 way[0], way[1], way[2], from[0], from[1], from[2]);
    }
    // The same: a boss or part as this walk read it (its guard, its own weak-point flags, its hit record's ids).
    void NoteWeakPoint(Reader& r, u64 a, const Seen& s, const CoopBossNative::HitGuard& hg) {
        if (!sharing_ || sync_.Self() == 0) {
            return;
        }
        const std::uint64_t now = CoopEvery::NowUs();
        CoopWeakPointLog::Boss b;
        b.actor = a;
        b.name = s.name;
        b.at = s.position;
        b.animation = s.animation ? s.animation->name : std::string();
        b.owner = sync_.OwnerOf(a).value_or(0);
        b.ours = b.owner != 0 && b.owner == sync_.Self();
        b.guard.read = hg.read;
        b.guard.names = hg.invincible_names;
        b.guard.other = hg.invincible_other;
        b.guard.life_flags = hg.life_flags;
        b.guard.bodies = hg.bodies;
        b.guard.no_hit_bodies = hg.no_hit_bodies;
        b.guard.takes_no_hit = hg.TakesNoHit();
        const auto table = r.Ptr(a + kActorComponents);
        if (const auto life = table ? r.Ptr(*table + kComponentLife) : std::nullopt) {
            b.waiting_id = r.Get<u32>(*life + kHitRecord + 4 * CoopHitReplay::kRecIdAgain);
            b.taken_id = r.Get<u32>(*life + kLastRecordId);
        }
        b.hit = s.own_hit;
        b.flags = weak_point_flags_.Get(a, s.name, now, [&r](std::uint64_t address, void* out, std::size_t size) {
            return r.Read(address, out, size);
        });
        CoopWeakPointLog::TheLog().See(std::move(b), now);
    }
    // fix-boss-guest-stun-0152: the item of our own hit (a DamageCause; 0: not known): the shot or blast it names, else
    // the boomerang's and the nut's kind words; our Link named: his newest arrow (its element), the hookshot out now, or
    // the hammer in his hand (the attacker is our Link or that piece: HitIsOurs).
    std::uint8_t StunCauseOf(Reader& r, u64 attacker, bool ours,
                             const std::optional<coop::protocol::HitRecord>& record) const {
        if (!ours) return 0;
        const std::uint64_t now_us = CoopEvery::NowUs();
        const auto& shots = CoopProjectiles::TheOwnShots();
        if (const auto shot = shots.Find(attacker, now_us); shot && shot->cause != 0) return shot->cause;
        if (!record) return 0;
        if (const std::uint8_t cause = CoopStunStart::CauseOfType(*record); cause != 0) return cause;
        if (const std::uint8_t cause = CoopStunStart::CauseOfRecord(*record); cause != 0) return cause;
        const std::uint32_t strength = (*record)[CoopHitReplay::kRecStrength];
        if (const auto word = CoopRogueItems::ShotCauseOfWord(strength)) {
            const auto shot = shots.NewestIn(CoopRogueItems::CauseMaskOf(*word), now_us);
            return shot && shot->cause != 0 ? shot->cause : *word;
        }
        constexpr auto kHook = static_cast<std::uint8_t>(coop::protocol::DamageCause::hookshot);
        const bool hook_out = shots.NewestOf(kHook, now_us, CoopPvpNative::kHookOutUs).has_value();
        ReaderGuest guest(r);
        const u64 piece = SlotZeroPiece(guest, our_link_);
        return CoopStunStart::CauseOfHeld(strength, hook_out, piece != 0 ? r.Name(piece) : std::string());
    }
    // guest-stun-2: a hit not read as ours: our item by its damage type (Seen::type_cause), and for a boss who the game
    // names as its attacker (guess E's line).
    void NotOursNotes(Reader& r, u64 life, u64 attacker, Seen& s) const {
        const std::string by = attacker != 0 ? r.Name(attacker) : std::string();
        if (s.hit_record && (attacker == 0 || by.starts_with("Enemy_"))) {
            using C = coop::protocol::DamageCause;
            const auto& shots = CoopProjectiles::TheOwnShots();
            const std::uint64_t now_us = CoopEvery::NowUs();
            ReaderGuest guest(r);
            const u64 piece = SlotZeroPiece(guest, our_link_);
            s.type_cause = CoopStunStart::OursByType(
                *s.hit_record, shots.NewestOf(static_cast<std::uint8_t>(C::boomerang), now_us).has_value(),
                shots.NewestOf(static_cast<std::uint8_t>(C::hookshot), now_us).has_value(),
                piece != 0 && CoopPvpNative::WeaponOf(r.Name(piece)) == CoopPvpNative::kWeaponHammer);
        }
        if (!IsBossOrPart(s.name)) return;  // (never names_: this walk has moved its entry out by now)
        if (attacker != 0) {
            s.hit_by = by;
            return;
        }
        const u64 named = CoopHitReplay::NamedLifeAttacker(
            life, [&r](std::uint64_t at, void* out, std::size_t size) { return r.Read(at, out, size); });
        s.hit_by = named == 0 ? "nobody" : r.Name(named) + ", going away";
    }
    // The incoming hit record its Life component holds (+0x240, 38 words), with the attacker pointer and the
    // present flag cleared: those are this game's own, the receiver puts its own in (CoopHitReplay::Write).
    static std::optional<coop::protocol::HitRecord> ReadHitRecord(Reader& r, u64 life) {
        auto rec = r.Get<coop::protocol::HitRecord>(life + kHitRecord);
        if (rec) {
            // (what the step took, not the waiting record, which the game has often reset by now: TakenRecord)
            *rec = CoopHitReplay::TakenRecord(
                *rec, r.Get<CoopHitReplay::TakenCopy>(life + CoopHitReplay::kLifeTakenCopy));
            (*rec)[0] = (*rec)[1] = 0;
            (*rec)[3] = 0;
        }
        return rec;
    }
    std::optional<coop::protocol::Vec3> NewOwnHitAt(Reader& r, u64 a, u64 life, const coop::protocol::Vec3& boss,
                                                    bool took_life) {
        // Our game's own hit. One that took no life: a copy boss runs its own reaction (the stun; boss-fix). One
        // that took life is the owner's to judge (its DAMAGE), whose reaction comes as its verbs (row 138 (2)(7)).
        if (took_life) {
            CoopBossNative::TheTable().NoteOwnDamage(a);
        } else {
            CoopBossNative::TheTable().NoteOwnHit(a);
        }
        const auto at = r.Get<std::array<float, 3>>(life + kHitPlace);
        if (!at) {
            return std::nullopt;
        }
        return CoopObjects::CheckedHitPlace(*at, boss, kHitNearBoss);
    }

    // Row 178: the actor's own "takes no hit now" state (CoopBossNative::HitGuard): its Life component's
    // invincibility counts and flags, and its no-hit map (each rigid body: in no-hit mode or not).
    CoopBossNative::HitGuard ReadHitGuard(Reader& r, u64 a) {
        namespace ba = CoopBossNative::addr;
        CoopBossNative::HitGuard g;
        const auto table = r.Ptr(a + kActorComponents);
        const auto life = table ? r.Ptr(*table + ba::kComponentLife) : std::nullopt;
        if (!life) {
            return g;
        }
        const auto names = r.Get<s32>(*life + ba::kLifeInvincibleNames);
        const auto other = r.Get<s32>(*life + ba::kLifeInvincibleOther);
        const auto flags = r.Get<u32>(*life + ba::kLifeFlags);
        if (!names || !other || !flags) {
            return g;
        }
        g.read = true;
        g.invincible_names = *names;
        g.invincible_other = *other;
        g.life_flags = *flags;
        if ((g.life_flags & CoopHitReplay::kLifeThroughGuard) != 0 && TheMover().ThroughGuardOpened(*life)) {
            g.life_flags &= ~CoopHitReplay::kLifeThroughGuard;  // B-OPEN: our replay's bit, not the game's open
        }
        const auto map = r.Ptr(*table + ba::kComponentNoHit);
        const auto keys = map ? r.Ptr(*map + ba::kNoHitKeys) : std::nullopt;
        const auto values = map ? r.Ptr(*map + ba::kNoHitValues) : std::nullopt;
        const s32 slots = map ? r.Get<s32>(*map + ba::kNoHitSlots).value_or(0) : 0;
        if (!keys || !values || slots <= 0 || slots > ba::kNoHitMaxSlots) {
            return g;
        }
        for (s32 i = 0; i < slots; ++i) {
            const auto key = r.Get<u64>(*keys + 8 * static_cast<u64>(i));
            const auto value = r.Get<u32>(*values + 4 * static_cast<u64>(i));
            if (!key || !value) {
                g.bodies = 0;  // (a part unread: nothing known of the bodies)
                g.no_hit_bodies = 0;
                return g;
            }
            if (*key != 0) {
                ++g.bodies;
                g.no_hit_bodies += *value != 0 ? 1 : 0;
            }
        }
        return g;
    }

    std::optional<std::pair<u64, u64>> LifeValue(Reader& r, u64 a) {
        const auto table = r.Ptr(a + kActorComponents);
        const auto life = table ? r.Ptr(*table + kComponentLife) : std::nullopt;
        const auto value = life ? r.Ptr(*life + kLifeValue) : std::nullopt;
        const auto max = life ? r.Ptr(*life + kLifeMax) : std::nullopt;
        if (!value || !max) {
            return std::nullopt;
        }
        return std::pair{*value, *max};
    }

    // anim-sync-all P3 (coop_horse_hit.h): the hits the horse copies' own Life steps took since the last walk. Ours
    // (our Link or a piece it holds, a shot we made, or a record whose attacker stood where our Link stands, as row
    // 388 reads a _Pvp copy's) go to CoopHorseHitGame, which sends them to the horse's player.
    void ReadHorseCopies(Reader& r, u64 link) {
        const auto steps = CoopHorseHit::TheSteps().Take();
        for (const CoopPvpNative::CopyStepHit& step : steps) {
            CoopHorseHit::Caught c;
            c.owner = CoopHorseHitGame::OwnerOfLife(step.life);
            if (c.owner == 0) {
                continue;  // (a copy gone since)
            }
            c.record = step.record;
            c.amount = step.sum;
            ReaderGuest guest(r);
            c.ours = step.attacker != 0 && IsOrHolds(guest, link, step.attacker);
            if (!c.ours && step.attacker != 0) {
                c.ours = CoopProjectiles::TheOwnShots().Find(step.attacker, CoopEvery::NowUs()).has_value();
            }
            if (!c.ours) {
                bool other = false;
                for (std::uint8_t m = 1; step.attacker != 0 && !other && m <= coop::protocol::kMaxPlayers; ++m) {
                    for (const u64 body : {CoopPuppet::TheDirector().LivePvpActor(m),
                                           CoopPuppet::TheDirector().LivePvpParkedActor(m)}) {
                        other = other || (body != 0 && IsOrHolds(guest, body, step.attacker));
                    }
                }
                std::optional<CoopPvpNative::Vec3> our_at;
                if (CoopPvpNative::Vec3 at{}; r.Read(link + kActorPosition, at.data(), sizeof at)) {
                    our_at = at;
                }
                CoopPvpNative::Vec3 from{};
                std::memcpy(from.data(), &step.record[CoopHitReplay::kRecFrom], sizeof from);
                c.ours = CoopPvpNative::OursByPlace(from, our_at, other);
            }
            CoopHorseHitGame::NoteCaught(c);
        }
    }

    // Native puppets phase 4 (docs/native-puppets.md 5.4): each live _Pvp copy's Life component, read once a
    // walk. A last hit id that moved to one that is not our own third-game replay is our game's own hit on that
    // player: its record goes to the glue, which sends the strike when it is ours (our Link, or a shot we made).
    void ReadPvpCopies(Reader& r, u64 link) {
        if (!CoopPvpNativeGame::On() || CoopPuppet::PvpCopies() == 0) {
            CoopPvpNative::TheCopySteps().Reset();
            return;
        }
        RegisterPvpShieldCaller(true);
        static const bool blade_caller = [] {
            CoopSvc::AddCaller(kPvpBladeCallerOrder, [](CoopPuppet::Guest& guest, bool after_call,
                                                        std::uint64_t /*result*/, std::uint64_t now_ms) {
                return ThePvpBlades().Next(guest, after_call, now_ms, TheBossMain().load());
            });
            return true;
        }();
        (void)blade_caller;
        // pvp-knockdown-2: the hits each copy's own Life step took since the last walk, whole, as the step had them
        // (CoopPvpNative::CopySteps: the record holds an attack for one frame and this walk runs every two, so
        // reading the Life here found the emptied slot for half of the hits).
        const auto step_hits = CoopPvpNative::TheCopySteps().Take();
        std::array<u64, coop::protocol::kMaxPlayers + 1> shown_life{};  // each player's shown copy's Life component
        for (std::uint8_t m = 1; !step_hits.empty() && m <= coop::protocol::kMaxPlayers; ++m) {
            const u64 actor = CoopPuppet::TheDirector().LivePvpActor(m);
            const auto table = actor != 0 ? r.Ptr(actor + kActorComponents) : std::nullopt;
            shown_life[m] = (table ? r.Ptr(*table + kComponentLife) : std::nullopt).value_or(0);
        }
        for (const CoopPvpNative::CopyStepHit& step : step_hits) {
            std::uint8_t n = 0;
            for (std::uint8_t m = 1; m <= coop::protocol::kMaxPlayers; ++m) {
                if (shown_life[m] != 0 && shown_life[m] == step.life) {
                    n = m;
                }
            }
            if (n == 0) {
                // (the parked body's, or a copy gone since: as before, only the shown body's hits count; now said,
                // fix-pvp-copy-drop-line-0144)
                if (pvp_drop_note_.Due(SteadyNowMs())) {
                    LOG_INFO(Core,
                             "coop: pvp native: a hit on a _Pvp Life that is not a shown body's (life {:#x}, "
                             "attacker {:#x}, sum {}): dropped ({} so far)",
                             step.life, step.attacker, step.sum, pvp_drop_note_.Dropped());
                }
                continue;
            }
            const auto* rec = &step.record;
            CoopPvpNative::CopyHit hit;
            hit.victim = n;
            hit.withheld = step.withheld;  // build-pvp-shield-block-p1: its step showed no flinch
            hit.attack = (*rec)[CoopHitReplay::kRecIdAgain];
            // The actor the game takes as the attacker (the record's handle, resolved in the step): our Link or its
            // sword is our Link's hit.
            const u64 attacker = step.attacker;
            ReaderGuest guest(r);
            // Row 388: any piece our Link holds (not only slot 0's sword) is our Link's hit.
            hit.from.our_link = IsOrHolds(guest, link, attacker);
            // design-form-attack A3m step 2 / design-owner5c-u10: a form's contact on a copy (our live form or a piece
            // it holds, or another player's Foe copy or its piece) is no strike and took nothing here (its Life step
            // set the sum to 0: no flinch). The victim's game is the one judge: its Foe copy's swing is the enemy's own
            // hit on their real Link, and its PVP_HURT replays the flinch here (CoopPvpNativeGame, ReplayFormHurt)
            // with this contact's kind words. Said once per kind.
            if (!hit.from.our_link) {
                std::optional<std::uint8_t> former;
                if (IsOurForm(guest, attacker)) {
                    former = std::uint8_t{0};
                } else {
                    former = FormerOfAttacker(guest, attacker);
                }
                if (former) {
                    coop::protocol::PvpKind words{};
                    for (std::size_t i = 0; i < words.size(); ++i) {
                        words[i] = (*rec)[CoopHitReplay::kRecKind + i];
                    }
                    words = CoopPvpNative::StrikeKind(words, (*rec)[CoopHitReplay::kRecStrength]);
                    CoopPvpNative::Vec3 place{};
                    std::memcpy(place.data(), &(*rec)[CoopHitReplay::kRecPlace], 12);
                    // design-form-grab phase 2 step 3: no strike of our form on a player it holds (their game's
                    // own hold bites them).
                    if (!(*former == 0 && CoopFormCopiesGame::GrabHolds(n))) {
                        CoopPvpNativeGame::NoteFormSwing(*former, n, words, place);
                    }
                    ++pvp_form_hits_;
                    std::string_view enemy = "Foe copy";
                    if (*former == 0) {
                        const auto* kind = CoopEnemyForms::KindOf(CoopEnemyFormsGame::ChosenKind());
                        enemy = kind ? kind->enemy : std::string_view("kind not known");
                    }
                    if (pvp_form_kinds_.insert(enemy).second) {
                        LOG_INFO(Core, "coop: pvp native: form contact on P{}'s copy ({}{}): no strike, took nothing here "
                                       "(the victim's game judges; its PVP_HURT replays the flinch; {} so far)", n,
                                 *former == 0 ? "our form " : "P" + std::to_string(*former) + "'s ", enemy,
                                 pvp_form_hits_);
                    }
                    continue;
                }
            }
            // Gap 8: one of our shots, blasts or casts names its made object (or is a cast): sent as a strike.
            std::optional<CoopProjectiles::OwnShots::Shot> shot;
            if (!hit.from.our_link) {
                shot = CoopProjectiles::TheOwnShots().Find(attacker, CoopEvery::NowUs());
            }
            std::memcpy(hit.attacker_at.data(), &(*rec)[CoopHitReplay::kRecFrom], 12);
            if (!hit.from.our_link && !shot) {
                // Row 388: the handle named nothing of ours (an actor of the swing, or a handle already gone): the
                // record's attacker place at our Link, and no other player's copy or its piece, is our hit.
                bool other = false;
                for (std::uint8_t m = 1; attacker != 0 && !other && m <= coop::protocol::kMaxPlayers; ++m) {
                    for (const u64 body : {CoopPuppet::TheDirector().LivePvpActor(m),
                                           CoopPuppet::TheDirector().LivePvpParkedActor(m)}) {
                        other = other || (body != 0 && IsOrHolds(guest, body, attacker));
                    }
                }
                std::optional<CoopPvpNative::Vec3> our_at;
                if (CoopPvpNative::Vec3 at{}; r.Read(link + kActorPosition, at.data(), sizeof at)) {
                    our_at = at;
                }
                hit.from.our_link = CoopPvpNative::OursByPlace(hit.attacker_at, our_at, other);
                const auto n_seen = ++pvp_unnamed_;
                if ((n_seen & (n_seen - 1)) == 0) {
                    LOG_INFO(Core, "coop: pvp native: a hit on P{}'s copy names attacker {:#x} (not our Link or a "
                                   "piece it holds{}); its place is {:.2f} m from our Link: {} ({} so far)", n,
                             attacker, other ? ", another player's" : "",
                             our_at ? CoopPvpNative::Distance(hit.attacker_at, *our_at) : -1.0f,
                             hit.from.our_link ? "ours by place" : "not ours", n_seen);
                }
            }
            if (shot) {
                hit.from.made = shot->made;
                hit.from.blast = shot->blast;
                hit.from.cast = shot->cast;
                hit.cause = shot->cause;
                hit.own_shot = true;
            }
            for (std::size_t i = 0; i < hit.kind.size(); ++i) {
                hit.kind[i] = (*rec)[CoopHitReplay::kRecKind + i];
            }
            // pvp-knockdown: with the record's strength word (the attack's intensity and knock-back), so the victim's
            // game knocks down for a finisher or a spin as ours does.
            hit.kind = CoopPvpNative::StrikeKind(hit.kind, (*rec)[CoopHitReplay::kRecStrength]);
            std::memcpy(hit.at.data(), &(*rec)[CoopHitReplay::kRecPlace], 12);
            hit.amount = step.sum;
            // design-pvp-nut-stun: our nut's flash (its kind words, counted 0; the game names our Link as the attacker,
            // fact 7) is sent as a shot naming our newest nut (fact 16): the victim's stun, never a sword strike.
            if (hit.from.our_link && !hit.from.made && CoopPvpNative::IsNutFlash(hit.kind[0], hit.kind[1], hit.amount)) {
                hit.from.stun = true;
                const auto nut = CoopProjectiles::TheOwnShots().NewestOf(
                    static_cast<std::uint8_t>(coop::protocol::DamageCause::nut), CoopEvery::NowUs());
                if (nut && nut->made) {
                    hit.from.made = nut->made;
                    hit.cause = nut->cause;
                }
                const auto n_nut = ++pvp_nut_flashes_;
                if (n_nut <= 32 || (n_nut & (n_nut - 1)) == 0) {
                    if (hit.from.made) {
                        LOG_INFO(Core, "coop: pvp native: nut flash on P{}'s copy: sent as a stun (our nut {}; {} so "
                                       "far)", n, hit.from.made->value, n_nut);
                    } else {
                        LOG_INFO(Core, "coop: pvp native: nut flash on P{}'s copy: no nut of ours known in the last "
                                       "1.5 s: not sent ({} so far)", n, n_nut);
                    }
                }
            }
            // design-pvp-nut-stun phase 4: the hookshot's tip (no damage: a stun like the nut's), known by the code
            // path, not by kind words (none logged yet): (A) the attacker is our hook, (B) our Link counted 0 while
            // our hook is out (HookRuleOf). The N5 line on every hook hit says which case the game took.
            if (!hit.from.stun) {
                const auto hook_cause = static_cast<std::uint8_t>(coop::protocol::DamageCause::hookshot);
                const bool our_hook = shot && shot->cause == hook_cause;
                std::optional<CoopProjectiles::OwnShots::Shot> out;
                if (!our_hook && hit.from.our_link) {
                    out = CoopProjectiles::TheOwnShots().NewestOf(hook_cause, CoopEvery::NowUs(),
                                                                  CoopPvpNative::kHookOutUs);
                }
                CoopPvpNative::HookHit hh;
                hh.attacker_our_hook = our_hook;
                hh.our_link = hit.from.our_link;
                hh.counted = hit.amount;
                hh.nut_kind = CoopPvpNative::IsNutFlashWords(hit.kind[0], hit.kind[1]);
                hh.hook_out = out.has_value();
                hh.hook_made = our_hook ? shot->made.has_value() : (out && out->made.has_value());
                const auto rule = CoopPvpNative::HookRuleOf(hh);
                if (rule == CoopPvpNative::HookRule::stun && !our_hook) {
                    hit.from.stun = true;  // (B): a shot naming that hook (StrikeSource), amount 0
                    hit.from.made = out->made;
                    hit.cause = out->cause;
                }
                if (rule != CoopPvpNative::HookRule::not_hook) {
                    const auto n_hook = ++pvp_hook_hits_;
                    if (n_hook <= 32 || (n_hook & (n_hook - 1)) == 0) {
                        const auto made = our_hook ? shot->made : (out ? out->made : std::nullopt);
                        LOG_INFO(Core, "coop: pvp stun: hook hit on P{}'s copy: attacker {}, kind [{:08x} {:08x}], "
                                       "counted {}, our hook out {} -> {} ({} so far)", n,
                                 our_hook ? "our hook" : "our Link", hit.kind[0], hit.kind[1], hit.amount,
                                 our_hook || out ? "yes" : "no",
                                 rule == CoopPvpNative::HookRule::stun
                                     ? fmt::format("sent as a stun (hook #{})", made ? made->value : 0)
                                     : std::string("sent as today"),
                                 n_hook);
                    }
                }
            }
            // fix-pvp-shot-taken-for-sword-0144: the game names our Link for his arrow's, seed's and boomerang's hit
            // too; the record's word says which struck, and the strike names our newest such shot.
            // Issue 566: also when our game counted 0 for it (NameOurShot gives it its item's amount).
            const std::int32_t counted = hit.amount;
            if (hit.from.our_link && !hit.from.stun) {
                auto cause = CoopRogueItems::ShotCauseOfWord((*rec)[CoopHitReplay::kRecStrength]);
                if (!cause && CoopRogueItems::IsBoomerangKind(hit.kind[0], hit.kind[1])) {
                    cause = CoopRogueItems::kCauseBoomerang;
                }
                if (cause) {
                    const auto ours = CoopProjectiles::TheOwnShots().NewestIn(CoopRogueItems::CauseMaskOf(*cause),
                                                                              CoopEvery::NowUs());
                    const bool named = ours && CoopPvpNative::NameOurShot(hit, ours->made, ours->cause);
                    const auto n_shot = ++pvp_named_shots_;
                    if (n_shot <= 32 || (n_shot & (n_shot - 1)) == 0) {
                        LOG_INFO(Core, "coop: pvp native: our shot (cause {}) on P{}'s copy: {} ({} so far)",
                                 named ? ours->cause : *cause, n,
                                 named ? fmt::format("sent as a shot (#{}){}", ours->made->value,
                                                     hit.uncounted ? fmt::format(", our game counted 0: its item's {} "
                                                                                 "quarters go with it", hit.amount)
                                                                   : std::string())
                                       : std::string("not named (no such shot of ours, or it takes no "
                                                     "life): sent as before"),
                                 n_shot);
                    }
                }
            }
            // phase 4 (N6): a boomerang record on a copy, by name (the victim starts its stun from these words)
            if (hit.from.our_link && CoopPvpNative::StunKindOf(hit.kind[0], hit.kind[1]) ==
                                         CoopPvpNative::StunKind::boomerang) {
                LOG_INFO(Core, "coop: pvp stun: boomerang hit on P{}'s copy (counted {}): its damage is sent, the victim "
                               "also stuns", n, hit.amount);
            }
            // U2/U7 probe (docs 5.8): the whole record, to find the AttackParam row (its AttackType hash) or the
            // kind words' meaning per attack. Our own hits only (an enemy's is not logged).
            if (hit.from.our_link || hit.own_shot) {
                std::string words;
                for (const u32 w : *rec) {
                    words += fmt::format("{:08x} ", w);
                }
                LOG_INFO(Core, "coop: pvp native: U2 record of our hit on P{}'s copy (id {:#x}, +0x228 {}): {}", n,
                         hit.attack, counted, words);
            }
            CoopPvpNativeGame::NoteCopyHit(hit);
        }
    }

    // Down but not out (coop_dbno_game.h): our Link's Life component for the
    // Life step's guard, and the life the rules ask for (a revive, a downed
    // Link's quarter heart, out), written as PvP's fallback does.
    void GiveDbno(Reader& r, u64 link, u64 life_at, s32 life, bool adult) {
        const auto table = r.Ptr(link + kActorComponents);
        const auto component = table ? r.Ptr(*table + kComponentLife) : std::nullopt;
        CoopDbno::SetOurLifeComponent(component.value_or(0));
        // Our downed Link's crawl, shield and unseen (coop_dbno_body.h): its BSA and PerceptionEmitter, and the
        // caller that asks the game.
        const auto bsa = table ? r.Ptr(*table + CoopDbno::Body::addr::kComponentBsa) : std::nullopt;
        const auto emitter = table ? r.Ptr(*table + CoopDbno::Body::addr::kComponentEmitter) : std::nullopt;
        CoopDbno::SetOurComponents(bsa.value_or(0), emitter.value_or(0), adult, link);
        static const bool body_caller = [] {
            // A downed teammate's body enemies see (issue 150): the puppet director's LiveSeenActor, the drawn copy
            // or look donor (review-owner5c-u3-r2: never slot n by number, the parked real Player while a donor is
            // shown), checked against its slots (the same calc-thread caller chain, so they are not changing meanwhile).
            CoopDbno::Body::TheCrawl().SetPuppetActor(
                [](std::uint8_t number) -> std::uint64_t {
                    const auto& d = CoopPuppet::TheDirector();
                    return CoopDbno::Body::SeenBodyOf(d.LiveSeenActor(number), d.Slots());
                },
                [](std::uint64_t actor) { return CoopDbno::Body::LiveBody(actor, CoopPuppet::TheDirector().Slots()); });
            // fix-darklink-nonowner-idle-0152: their real Player here, shown or parked (Dark Link's fight only).
            CoopDbno::Body::TheCrawl().SetRealActor([](std::uint8_t number) -> std::uint64_t {
                return CoopDbno::Body::RealBodyOf(number, CoopPuppet::TheDirector().Slots());
            });
            // Rows 44 + 337 (patch 0056): our Link held lying moves along the stick on the ground, as the camera sees it
            // (the same camera-to-stick math as the crawl's turn, 0055, and the enemy forms).
            CoopDbno::Body::TheCrawl().SetGroundOf(
                [](float x, float y) -> std::optional<CoopDbno::Body::Crawl::Ground> {
                    const auto camera = CoopCamera::Now();
                    const auto on = camera ? CoopEnemyForms::StickOnGround(camera->clip_from_world, x, y) : std::nullopt;
                    if (!on) {
                        return std::nullopt;
                    }
                    return CoopDbno::Body::Crawl::Ground{on->yaw, on->length};
                });
            CoopSvc::AddCaller(kDbnoBodyCallerOrder, [](CoopPuppet::Guest& guest, bool after_call,
                                                        std::uint64_t result, std::uint64_t now_ms) {
                return CoopDbno::Body::TheCrawl().Next(guest, after_call, result, now_ms, TheBossMain().load());
            });
            // design-pvp-nut-stun: a nut's stun of our Link (Paralyze, held, then Wait); asks nothing without a stun.
            CoopSvc::AddCaller(kPvpStunCallerOrder, [](CoopPuppet::Guest& guest, bool after_call,
                                                       std::uint64_t result, std::uint64_t now_ms) {
                return CoopPvpStunGame::Next(guest, after_call, result, now_ms, TheBossMain().load());
            });
            return true;
        }();
        (void)body_caller;
        // Our Link's emote gesture and the Navis' calls (coop_emote_body.h): the first use registers the caller; it
        // asks the game for nothing until an emote is sent or heard.
        static const bool emote_caller = [] {
            CoopEmote::TheBody().SetNaviActor([](CoopPuppet::Guest& guest, std::uint8_t number) {
                return number != 0 ? CoopFairy::FairyActor(number)
                                   : CoopFairy::FindActor(guest, TheBossMain().load(), "Npc_Navi");
            });
            CoopSvc::AddCaller(CoopCallerOrders::kEmote, [](CoopPuppet::Guest& guest, bool after_call,
                                                            std::uint64_t result, std::uint64_t now_ms) {
                return CoopEmote::TheBody().Next(guest, after_call, result, now_ms, TheBossMain().load());
            });
            return true;
        }();
        (void)emote_caller;
        // build-sync-net-lanes-0144 P3: the owners' enemy sounds on our copies (coop_enemy_sound.h); no call or memory
        // until one is heard.
        static const bool enemy_sound_caller = [] {
            CoopSvc::AddCaller(CoopCallerOrders::kEnemySound, [](CoopPuppet::Guest& guest, bool after_call,
                                                                 std::uint64_t result, std::uint64_t now_ms) {
                return CoopEnemySound::Next(guest, after_call, result, now_ms, TheBossMain().load());
            });
            return true;
        }();
        (void)enemy_sound_caller;
        const auto want = CoopDbno::TakeLifeWrite();
        if (!want || life < 0 || *want == life || memory_ == nullptr ||
            !memory_->IsValidVirtualAddressRange(life_at, 4)) {
            return;
        }
        memory_->Write32(life_at, static_cast<u32>(*want));
        TheLinkLife().store(*want);
        CoopLifeGauge::TheRefresher().Want(SteadyNowMs());  // row 238: the HUD shows it
        LOG_INFO(Core, "coop: dbno: our Link's life {} -> {}", life, *want);
    }

    // PvP: our Link's life `life` (at `life_at`) was just read. Notes it for
    // OurLinkLife, and gives the hurts the victim's rules decided: first as
    // the game's own hit (the hit replay, as an enemy copy gets one: Link
    // flinches and is knocked away from the attacker), then, if the game has
    // not taken it within kPvpHitWaitMs, by writing the life directly (as
    // docs/objects.md "Damage" found enough for any actor).
    void GivePvp(Reader& r, u64 link, u64 life_at, s32 life) {
        const u64 now = SteadyNowMs();
        TheLinkLife().store(life);
        TheLinkLifeAt().Set(now);
        TheHitGiverAt().Set(now);
        if (life < 0) {
            return;  // not read: nothing is given until it is
        }
        // A monster's hit, a fall, fire or a heart since the last read is not the PvP hit: the pending hurts'
        // expected lives move with it; a fall and its hit id read a walk apart are paired (CoopPvp::LinkLifeWatch).
        Seen hits;
        NewHits(r, link, hits, [&] {
            if (const auto now_life = r.Get<s32>(life_at)) {
                life = *now_life;  // (of the same step as the id: NewHits)
            }
        });
        TheLinkLife().store(life);
        // Row 371: which waiting replays have been written into our Link's Life (read after the life: a fall read
        // above comes from a write counted here). Our Link's last hit id stays 0xffffffff when it takes our replay,
        // so the count, not the id, says its fall can be the landing (CoopPvp::PendingGive::written).
        const auto link_table = r.Ptr(link + kActorComponents);
        const u64 link_life = link_table ? r.Ptr(*link_table + kComponentLife).value_or(0) : 0;
        const u32 writes = link_life != 0 ? TheMover().ReplayWrites(link_life) : 0;
        for (CoopPvp::PendingGive& g : pvp_) {
            g.written = g.written || (g.replayed && link_life != 0 && writes != g.writes_at_ask);
        }
        const bool hold = pvp_watch_.Follow(pvp_, pvp_life_, life, hits.own_hit, hits.replay_hit, hits.hit_id_read);
        pvp_life_ = life;
        // A hold read takes no new asks (they wait in PvpAsks for the next read): the held fall is booked next read
        // against the hurts waiting now only, and `life` here already has it in it (review-a38-4).
        std::vector<PvpAsk> asks;
        std::array<u32, kCarrySlots> carries{};  // fix-pvp-gate-closed-hits-0142 (CarryPvpHit), taken after the asks
        if (!hold) {
            {
                std::lock_guard lock(PvpMutex());
                asks.swap(PvpAsks());
            }
            for (std::size_t n = 0; n < kCarrySlots; ++n) {
                carries[n] = PvpCarries()[n].exchange(0, std::memory_order_relaxed);
            }
        }
        if (CoopHvSpiritGame::NoLifeOfOurOwn()) {  // (a Villain: hits asked before the side changed are dropped too)
            asks.clear();
            carries = {};
            pvp_.clear();
        }
        for (const PvpAsk& ask : asks) {
            if (ask.native && !(replay_ && pvp_replay_)) {
                LOG_INFO(Core, "coop: pvp native: hit of {} not given: the hit replay is off (never written)",
                         ask.take);
                continue;
            }
            if (ask.native && ask.take == 0) {
                // A no-life kind (a nut's, the boomerang's stun): the game's hit, nothing taken, no life to wait for.
                Mover::Hit hit;
                hit.actor = link;
                hit.attacker = 0;  // none: our Link named on its own Life would be a hit of ours (Hit::attacker)
                hit.at = ask.at;
                hit.from = ask.from;
                hit.exact = true;
                hit.record = ask.record;
                hit.strength = ask.strength;
                TheMover().AddHit(hit);
                LOG_INFO(Core, "coop: pvp native: our Link takes a no-life hit at life {}", life);
                continue;
            }
            if (ask.player < kCarrySlots && carries[ask.player] > 0) {
                // fix-pvp-gate-closed-hits-0142: the copy's sword reached our Link before this ask was given and
                // carried it: the game's own hit dealt it, so no replay and no write.
                --carries[ask.player];
                LOG_INFO(Core, "coop: pvp native: P{}'s strike of {} was carried by the game's own hit: nothing "
                               "replayed (life {})", ask.player, ask.take, life);
                continue;
            }
            CoopPvp::PendingGive h;
            h.take = ask.take;
            h.player = ask.player;
            // Row 388 (no invincible frames in PvP): a native strike the game's own hit does not take (our Link's
            // invincible frames refused the replay) is written after kPvpHitWaitMs as a 242 hit is; before, it
            // stayed not taken ("the game did not take the hit ...; nothing written", owner rc4 game-out-A).
            // An enemy's hit from its owner's game is not: see CoopPvp::WriteWhenRefused.
            h.write = CoopPvp::WriteWhenRefused(ask.refused, replay_ && pvp_replay_);
            h.expect = CoopPvp::NextExpect(pvp_, life, ask.take);
            h.asked_ms = now;
            h.writes_at_ask = writes;
            if (replay_ && pvp_replay_) {
                Mover::Hit hit;
                hit.actor = link;
                hit.attacker = 0;  // none (Hit::attacker): the attacker's puppet is another game's, never our Link
                hit.amount = ask.take;
                hit.at = ask.at;
                hit.from = ask.from;
                hit.exact = true;
                hit.record = ask.record;  // phase 4: the strike's kind (CoopHitReplay::WithHitKind)
                hit.strength = ask.strength;  // pvp-knockdown: and its strength (a finisher, a spin: knocked down)
                TheMover().AddHit(hit);
                h.replayed = true;
            }
            LOG_INFO(Core, "coop: pvp: our Link hurt by {} at life {} ({})", ask.take, life,
                     h.replayed ? "the game's hit" : "written");
            pvp_.push_back(h);
        }
        // fix-pvp-gate-closed-hits-0142: a carry of a give already asked settles it: the game's hit dealt it with its
        // reaction; the replay still queued or waiting in our Link's Life is withdrawn, so it can never deal the
        // strike again after the invincible frames, and the life is never written for it.
        for (std::size_t n = 1; n < kCarrySlots; ++n) {
            for (auto it = pvp_.begin(); carries[n] > 0 && it != pvp_.end(); ++it) {
                if (it->player != n || it->carried) {
                    continue;
                }
                --carries[n];
                it->carried = true;
                it->write = false;
                bool queued = false;
                if (it->replayed) {
                    queued = TheMover().DropQueuedHit(link, it->take);
                    if (!queued) {
                        WithdrawPvpReplay(r, link_life, true);
                    }
                }
                LOG_INFO(Core, "coop: pvp native: P{}'s hit of {} was carried by the game's own hit (life {}): its "
                               "replay {}", n, it->take, life,
                         !it->replayed ? "was never asked" : queued ? "dropped before it was written" : "withdrawn");
            }
            if (carries[n] > 0) {
                LOG_INFO(Core, "coop: pvp native: P{}'s carried hit had no give waiting ({} left)", n, carries[n]);
            }
        }
        for (auto it = pvp_.begin(); !hold && it != pvp_.end();) {
            const CoopPvp::GiveStep step = CoopPvp::StepOf(*it, life, now, kPvpHitWaitMs);
            if (step == CoopPvp::GiveStep::taken) {
                if (it->replayed) {
                    LOG_INFO(Core, "coop: pvp: the game took the hit (life {})", life);
                }
                it = pvp_.erase(it);
                continue;
            }
            if (step == CoopPvp::GiveStep::settled || step == CoopPvp::GiveStep::withdraw) {
                // An enemy's hit the game refused stays not taken, and its replay goes with it.
                // A carried one: the game's hit dealt it (its fall booked as another hit's by the watch).
                if (step == CoopPvp::GiveStep::settled) {
                    LOG_INFO(Core, "coop: pvp native: the carried hit of {} is settled (life {})", it->take, life);
                } else {
                    // (never DropQueuedHit: one still queued now is a newer hit, the queue throws old ones away)
                    WithdrawPvpReplay(r, link_life, it->replayed);
                    LOG_INFO(Core, "coop: pvp native: the game did not take the hit of {} (life {}); nothing written",
                             it->take, life);
                    const auto index = it - pvp_.begin();
                    CoopPvp::DropRefused(pvp_, static_cast<std::size_t>(index));
                    it = pvp_.begin() + index;
                    continue;
                }
                it = pvp_.erase(it);
                continue;
            }
            if (step == CoopPvp::GiveStep::write) {
                // Down but not out (player report 34): the write takes what the Life step would. The
                // game's own hit may have been taken already and held back by the guard (life 1: downed),
                // and a downed Link takes nothing; writing `expect` past it killed a downed Link.
                const s32 to = CoopDbno::GuardedWrite(CoopDbno::TheGuard(), life, CoopPvp::LifeAfter(*it));
                if (to >= life) {
                    LOG_INFO(Core, "coop: pvp: our Link's life stays {}: down but not out holds the hit back",
                             life);
                } else if (memory_ != nullptr && memory_->IsValidVirtualAddressRange(life_at, 4)) {
                    memory_->Write32(life_at, static_cast<u32>(to));
                    CoopLifeGauge::TheRefresher().Want(SteadyNowMs());  // row 238: the HUD shows it
                    LOG_INFO(Core, "coop: pvp: our Link's life {} -> {}{}", life, to,
                             it->replayed ? " (the game's hit was not taken)" : "");
                    WithdrawPvpReplay(r, link_life, it->replayed);
                    life = to;
                    pvp_life_ = to;
                }
                // fix-pvp-gate-closed-hits-0142: written (or held back by the guard): never carried after this.
                CoopPvpNativeGame::OwedSettled(it->player);
                it = pvp_.erase(it);
                continue;
            }
            ++it;
        }
    }

    // Row 371: the written fallback dealt a replayed PvP hit the game had not taken; a replay record still waiting
    // in our Link's Life (not taken by its step in the Replayer's own table, its present word set) is withdrawn, so
    // a damage step taking it later (after Link's invincible frames) cannot deal the same hit again (as the enemy
    // path's Life step does, CoopActorEvents::WithdrawReplay).
    void WithdrawPvpReplay(Reader& r, u64 life, bool replayed) {
        if (!replayed || life == 0 || memory_ == nullptr) {
            return;
        }
        const u32 ours = TheMover().ReplayedId(life);
        const auto waiting = r.Get<CoopHitReplay::TakenCopy>(life + kHitRecord + 4 * CoopHitReplay::kRecKind);
        const auto present = r.Get<u32>(life + CoopActorEvents::kLifeRecordPresent);
        if (waiting && present &&
            CoopActorEvents::WithdrawReplay(ours, ours, TheMover().TakenId(life), *present,
                                            CoopHitReplay::Fingerprint(*waiting), TheMover().ReplayPrint(life)) &&
            memory_->IsValidVirtualAddressRange(life + CoopActorEvents::kLifeRecordPresent, 4)) {
            memory_->Write32(life + CoopActorEvents::kLifeRecordPresent, 0);
            LOG_INFO(Core, "coop: pvp: the replay still waiting in our Link's Life was withdrawn (id {:#x})", ours);
        }
    }

    // A direct write of life is enough for the game (docs/objects.md, "Damage").
    // A hurt is added to the damage the Life step takes off this frame.
    // The test script's kill steps (coop_testinput, test only): the nearest
    // actor of that name to our Link with a life takes a hit from our Link of
    // its whole life, through the game's damage, so it dies as from a real hit
    // (and drops what it drops: a Gold Skulltula its token).
    // Difficulty (coop_difficulty.h Extras): the extra enemies of this scene
    // visit, planned from the walk's placed enemies at the scene's count, go
    // on the director's enemy list as the game's own actors, made once each.
    // The enemies the sync treats in its own way get no extras (by name, so the placement data can say too).
    static bool SpecialForExtras(std::string_view name) {
        return IsRolled(name) || IsHatchingEgg(name) || IsHatchling(name) || IsAnnounced(name) || IsOwnPuzzle(name) ||
               IsFish(name);
    }
    // Small things of a fight played together (coop_boss_pieces.h). Every game of the fight sets them: whoever the
    // enemy is handed to runs it the same.
    static CoopBossPieces::FightCalls GanonCalls() {
        const auto key = [](u64 id) { return CoopEnhance::Key{CoopEnhance::Kind::enemy, id}; };
        return {// (kMaxPlayers: everyone in his scene counts, the server never takes more than are there)
                [key](u64 id) { return CoopEnhance::ForFight(key(id), coop::protocol::kMaxPlayers, true).on; },
                [key](u64 id) { CoopEnhance::Hurt(key(id)); },
                [key](u64 id) { CoopEnhance::End(key(id)); }};
    }
    void PlanPieces(Reader& r, u64 server_now_us, const std::vector<Seen>& seen) {
        namespace P = CoopBossPieces;
        if (memory_ == nullptr) {
            return;
        }
        const P::Read read = [&r](u64 at, void* out, std::size_t n) { return ReaderGuest(r).Read(at, out, n); };
        const P::Write write = PiecesWrite();
        const P::FightCalls fight = GanonCalls();
        std::set<u64> alive;
        std::map<u64, u16> fast;     // his bodies whose attacks play faster (coop_boss_pieces.h kGanonSteps)
        unsigned ganon_players = 0;  // the players of his fight
        bool raging = false;         // he is in his last stage
        for (const Seen& s : seen) {
            const bool dead = s.life && s.life->life <= 0;
            if (!P::IsGanon(s.name) || dead) {
                continue;
            }
            const auto id = sync_.IdOf(s.address);
            if (!id) {
                continue;
            }
            alive.insert(id->value);
            if (!ganon_fights_.Step(id->value, s.life && s.life->life < s.life->max, fight)) {
                continue;
            }
            // How many are in the fight: the server's count at his first lost life (his room, as his life is scaled).
            // Before that, and never fewer, the count the changes came on with (taken as the second player came in).
            const unsigned players = std::max<unsigned>(
                CoopEnhance::ForFight({CoopEnhance::Kind::enemy, id->value}, coop::protocol::kMaxPlayers, true).players,
                CoopDifficulty::BossPlayers());
            ganon_players = std::max(ganon_players, players);
            // (his rage: his last stage, by the step every game has of him)
            const bool rage = s.name == CoopGanonParts::kBody &&
                              CoopBrainState::TheTable().OwnValue(s.address, "CurrentSequenceType").value_or(0) >=
                                  CoopGanonParts::kEyeSequence;
            if (const u16 speed = P::GanonSpeedPct(players, rage); speed > 100) {
                fast[s.address] = speed;
                raging = raging || rage;
            }
        }
        // (A load ends the answers by itself, Fights::Scene. Not here at once: a scene not read for a frame, as in a
        // cutscene, would have a running fight counted anew, off when a player has left or the option is off by then.)
        ganon_fights_.Keep(alive, fight);
        if (P::TheFastGanons().Set(fast)) {
            if (fast.empty()) {
                LOG_INFO(Core, "coop: ganon: attacks at the game's own speed again (dead, gone or no group fight)");
            } else {
                LOG_INFO(Core, "coop: ganon: attacks play at {}% speed ({} players, {} bodies{})", fast.begin()->second,
                         ganon_players, fast.size(), raging ? ", his rage" : "");
            }
        }
        const u16 hurts = P::GanonDamagePct(ganon_players, ganon_players != 0 && CoopDifficulty::ScalesWithPlayers());
        if (P::TheGanonDamage().exchange(hurts) != hurts) {
            LOG_INFO(Core, "coop: ganon: his hits on players take {}% on top of the difficulty's ({} players)", hurts,
                     ganon_players);
        }
        const unsigned raid = CoopGanonRaid::Counted(ganon_players, CoopDifficulty::ScalesWithPlayers());
        if (CoopGanonRaid::ThePlayers().exchange(raid) != raid) {
            const CoopGanonRaid::Row row = CoopGanonRaid::For(raid);
            LOG_INFO(Core, "coop: ganon: his life counts as {}%, his last stage's as {}% on top of the difficulty's, one opening of his tail takes "
                           "at most {} of it ({} players, counted as {})",
                     row.life_pct, row.late_pct, row.open_life, ganon_players, raid);
        }
        // A Like Like's hold: longer only while two players who can act are near it (the catch and a friend).
        std::optional<std::vector<std::pair<u8, std::array<float, 3>>>> fit;  // (asked for only with one here)
        std::set<u64> holders;
        for (const Seen& s : seen) {
            if (s.name != P::kLikeLike || (s.life && s.life->life <= 0)) {
                continue;
            }
            if (!fit) {
                fit = FitPlayers(server_now_us);
            }
            unsigned near = 0;
            for (const auto& [number, at] : *fit) {
                near += std::hypot(at[0] - s.position[0], at[1] - s.position[1], at[2] - s.position[2]) <=
                        P::kFriendNearM;
            }
            const auto id = sync_.IdOf(s.address);
            if (near < 2 || !id || !CoopEnhance::ForFight({CoopEnhance::Kind::enemy, id->value}, near).on) {
                continue;
            }
            holders.insert(s.address);
            if (like_hold_.Set(s.address, P::kHoldKeys.data(), P::kHoldKeys.size(), P::kHoldFrames,
                               SteadyNowMs(), read, write) != 0) {
                LOG_INFO(Core, "coop: like like: a friend is near: holds its catch up to {} s",
                         static_cast<int>(P::kHoldFrames / 60.0f));
            }
        }
        for (const u64 address : like_hold_.Actors()) {
            if (!holders.contains(address)) {
                like_hold_.Restore(address, read, write);
            }
        }
    }
    // The Like Like our Link is caught in (he rides it, by the game's own Rider); 0: none. Read only with one here.
    u64 HolderOf(Reader& r, const std::vector<Seen>& seen) {
        const auto like = [](const Seen& s) { return s.name == CoopBossPieces::kLikeLike; };
        const auto link = std::any_of(seen.begin(), seen.end(), like) ? OurLinkActor() : std::nullopt;
        if (!link || *link == 0) {
            return 0;
        }
        ReaderGuest guest(r);
        const CoopPuppet::RiderNow now = CoopPuppet::ReadRider(guest, *link, 0);
        const bool held = now.read && now.riding_any && std::any_of(seen.begin(), seen.end(), [&](const Seen& s) {
                              return like(s) && s.address == now.ridden;
                          });
        return held ? now.ridden : 0;
    }
    // The players of our scene who can act now, our own Link among them, by number: not one downed, away or gone.
    std::vector<std::pair<u8, std::array<float, 3>>> FitPlayers(u64 server_now_us) const {
        std::vector<std::pair<u8, std::array<float, 3>>> out;
        if (player_ && CoopDbno::OurState() == CoopDbno::State::up) {
            out.push_back({sync_.Self(), {(*player_)[0], (*player_)[1], (*player_)[2]}});
        }
        const u32 unfit = CoopPuppet::UnfightablePlayers();
        for (const auto& [number, p] : sync_.OtherPlacesHere(server_now_us)) {
            if (number >= 32 || (unfit & (1u << number)) == 0) {
                out.push_back({number, {p[0], p[1], p[2]}});
            }
        }
        return out;
    }
    void PiecesRestore(Core::System& system) {
        CoopBossPieces::TheGanonDamage().store(100);
        CoopGanonRaid::ThePlayers().store(0);
        if (CoopBossPieces::TheFastGanons().Any()) {
            CoopBossPieces::TheFastGanons().Set({});
            LOG_INFO(Core, "coop: ganon: attacks at the game's own speed again (no session or scene)");
        }
        if (!like_hold_.Any() || !Ready(system)) {
            return;
        }
        Reader r(system.ApplicationMemory());
        memory_ = &system.ApplicationMemory();
        const CoopBossPieces::Read read = [&r](u64 at, void* out, std::size_t size) {
            return ReaderGuest(r).Read(at, out, size);
        };
        const std::size_t n = like_hold_.RestoreAll(read, PiecesWrite());
        LOG_INFO(Core, "coop: boss pieces: no session: the game's own values again ({} put back)", n);
    }
    CoopBossPieces::Write PiecesWrite() {
        return [this](u64 at, float v) {
            if (!memory_->IsValidVirtualAddressRange(at, 4)) {
                return false;
            }
            memory_->Write32(at, std::bit_cast<u32>(v));
            return true;
        };
    }
    void PlanExtras(const std::string& scene, const std::vector<Seen>& seen, std::vector<CoopSpawn::Copy>& enemies) {
        std::vector<CoopDifficulty::Extras::Original> originals;
        bool boss = false;
        for (const Seen& s : seen) {
            boss = boss || IsBossOrPart(s.name);
            const bool special = SpecialForExtras(s.name) ||
                                 extras_.HashOf(s.address, s.name).has_value();  // an extra gets none of its own
            if (CoopDifficulty::GetsExtras(s.name, s.hash, s.life && s.life->max > 0, special)) {
                originals.push_back({s.name, s.hash, s.address});
            }
        }
        const std::uint16_t count = CoopDifficulty::SceneCount(scene);  // the server's, one for every game here
        const std::size_t no_spot = extras_.NoSpots();
        if (const std::size_t added = extras_.Plan(scene, originals, count, boss, SteadyNowMs(), CoopShopSale::PlaysSeed())) {
            LOG_INFO(Core, "coop: difficulty: {} extra enemies to make in {} (the scene's enemies {}%, {} in this visit)", added,
                     scene, count, extras_.All().size());
        }
        if (extras_.Remade() != 0) {
            LOG_INFO(Core, "coop: difficulty: {} extras made again in {} after a load", extras_.Remade(), scene);
        }
        if (extras_.NoSpots() > no_spot) {
            LOG_INFO(Core, "coop: difficulty: {} more placed enemies in {} with no ground for copies: weight instead",
                     extras_.NoSpots() - no_spot, scene);
        }
        for (const auto& e : extras_.All()) {
            CoopSpawn::Copy c;
            c.key = kExtraKey | e.key;
            c.actor = e.name;
            c.position = {e.position[0], e.position[1], e.position[2]};
            // Once made and bound, the director lets it go (its slot is free for
            // the shots and drops); the actor stays, the sync's like any enemy.
            c.act = e.address != 0 ? CoopSpawn::Act::release : CoopSpawn::Act::show;
            c.place = false;  // its own AI moves it; the sync places it where it is a copy
            c.remakes = 0;    // one that went is not made again
            c.real = true;    // the game's own enemy, never a stand-in
            enemies.push_back(std::move(c));
        }
    }

    // Row 63, Gold Skulltulas Shared: the tokens the world sync owes our game (another game's kill, ours
    // made none), made by the game's own create where its Skulltula's copy was, then let go like a drop.
    void PlanTokens(std::vector<CoopSpawn::Copy>& enemies) {
        const auto made = world_.MadeTokens();
        if (made.empty()) {
            return;
        }
        for (const auto& [key, actor] : CoopSpawn::TheDirector().Live()) {
            if ((key & ~kTokenKeyMask) != kTokenKey) {
                continue;
            }
            for (const auto& t : made) {
                if ((t.placement & kTokenKeyMask) == (key & kTokenKeyMask) && t.actor == 0) {
                    world_.BindMadeToken(t.placement, actor);
                    LOG_INFO(Core, "coop: world: token {:016x} ({}) made here by the share", t.placement, t.name);
                }
            }
        }
        for (const auto& t : world_.MadeTokens()) {
            CoopSpawn::Copy c;
            c.key = kTokenKey | (t.placement & kTokenKeyMask);
            c.actor = t.name;  // the token, or the seed's item another game named (fix-rando-owed-token-item-0152)
            c.position = t.at;
            c.act = t.actor != 0 ? CoopSpawn::Act::release : CoopSpawn::Act::show;
            c.place = true;   // where the Skulltula's copy was; let go once made
            c.remakes = 0;    // one taken is not made again
            c.real = true;    // the game's own token: its pickup is the game's
            enemies.push_back(std::move(c));
        }
    }

    // Heroes vs Villains, the enemies our Malice raised (coop_hv_raise.h): the game's own, made once, their own AI's.
    static void PlanRaised(std::vector<CoopSpawn::Copy>& enemies) {
        for (CoopHvRaise::Made& m : CoopHvGame::Raised()) {
            CoopSpawn::Copy c;
            c.key = kRaiseEnemyKey | m.key;
            c.actor = std::move(m.name);
            c.position = {m.at[0], m.at[1], m.at[2]};
            c.act = m.address != 0 ? CoopSpawn::Act::release : CoopSpawn::Act::show;
            c.place = false;
            c.remakes = 0;
            c.real = true;
            enemies.push_back(std::move(c));
        }
    }

    // Log only (gohma-larvae-end): what becomes of Queen Gohma's eggs and larvae when she dies. One line for each when
    // first seen, when its delete is asked (whose it is, the game's reason, the frame) and when it leaves the walk.
    // Eggs and larvae carry the holder setting "Parent" (each to its maker) in the game's data, so her own delete is
    // said too: the order shows whether they go with their maker.
    std::string BroodWhose(u64 address) const {
        const auto id = sync_.IdOf(address);
        const auto owner = sync_.OwnerOf(address);
        return fmt::format("{}{}, {}", id && Sync::IsExtra(*id) ? "extra, " : "",
                           !owner ? std::string("owner not known")
                                  : *owner == brood_self_ ? std::string("ours") : fmt::format("copy of player {}", *owner),
                           id ? fmt::format("id {}/{}/{:x}", static_cast<unsigned>(id->kind), id->maker, id->value)
                              : std::string("no id"));
    }
    void SayBroodDelete(const CoopActorEvents::Event& e, const std::string& name) {
        namespace B = CoopGohmaBrood;
        if (name != B::kGohma && name != B::kEgg && name != B::kLarva) {
            return;
        }
        LOG_INFO(Core, "coop: gohma: brood: {} {:#x} '{}' (reason {}, {}) at frame {}",
                 (e.flags & CoopActorEvents::kOwn) != 0 ? "co-op deletes" : "the game deletes", e.a, name, e.b,
                 BroodWhose(e.a), CoopPlaytest::Frame());
    }
    void SayBroodWalk(std::uint8_t self, const std::vector<CoopGohmaBrood::Brood::Seen>& brood) {
        brood_self_ = self;
        std::map<u64, bool> now;
        for (const auto& s : brood) {
            now.emplace(s.address, s.egg);
            if (!brood_seen_.contains(s.address)) {
                LOG_INFO(Core, "coop: gohma: brood: {} {:#x} here ({}) at frame {}", s.egg ? "egg" : "larva", s.address,
                         BroodWhose(s.address), CoopPlaytest::Frame());
            }
        }
        for (const auto& [address, egg] : brood_seen_) {
            if (!now.contains(address)) {
                LOG_INFO(Core, "coop: gohma: brood: {} {:#x} left the walk at frame {}", egg ? "egg" : "larva", address,
                         CoopPlaytest::Frame());
            }
        }
        brood_seen_ = std::move(now);
    }

    // An egg of hers or an extra one? Not shared before the director told (Brood::Asked): its id is to say it.
    std::set<u64> BroodWaiting(const std::vector<Seen>& seen) const {
        std::set<u64> out;
        for (const Seen& s : seen) {
            if (s.name == CoopGohmaBrood::kEgg &&
                brood_.Asked({s.address, {s.position[0], s.position[1], s.position[2]}, true, true})) {
                out.insert(s.address);
            }
        }
        return out;
    }
    // Queen Gohma's brood in a multiplayer fight (coop_gohma_brood.h): the extra eggs of the game that runs her, and in
    // every game of the fight her larvae's speeds and rests (whoever a larva is handed to runs it the same).
    void PlanBrood(Reader& r, const std::string& scene, std::uint8_t self, u64 server_now_us, const std::vector<Seen>& seen,
                   std::vector<CoopSpawn::Copy>& enemies) {
        namespace B = CoopGohmaBrood;
        const Seen* gohma = nullptr;
        bool fallen = false;
        std::map<u64, s32> life;
        std::vector<B::Brood::Seen> brood;
        for (const Seen& s : seen) {
            const bool dead = s.life && s.life->life <= 0;
            if (s.name == B::kGohma && !dead) {
                gohma = &s;
            }
            fallen = fallen || (s.name == B::kGohma && dead);
            const bool egg = s.name == B::kEgg;
            if (!egg && s.name != B::kLarva) {
                continue;
            }
            const auto id = sync_.IdOf(s.address);
            brood.push_back({s.address,
                             {s.position[0], s.position[1], s.position[2]},
                             egg,
                             r.Get<u32>(s.address + kActorState).value_or(0) == kStateAlive,
                             dead,
                             id && id->kind == coop::protocol::ObjectKind::made && id->maker == self,
                             s.life && sync_.OwnerOf(s.address) == self, id && Sync::IsExtra(*id)});
            life[s.address] = s.life ? s.life->life : 0;
        }
        SayBroodWalk(self, brood);
        // She is dead: the extra ones go, each by the game that runs it, by its own death, with the loot rolls tied to it stopped. Hers stay, as
        // in the original game. (Only her death: gone from the walk alive, she may come back.)
        if (scene != std::exchange(brood_scene_, scene) || gohma != nullptr) {
            brood_over_ = false;
        }
        if (gohma == nullptr && fallen && !std::exchange(brood_over_, true)) {
            const auto extra = std::ranges::count_if(brood, [](const auto& s) { return s.extra && !s.dead; });
            const auto all = std::ranges::count_if(brood, [](const auto& s) { return !s.dead; });
            LOG_INFO(Core, "coop: gohma: she is dead: our {} extra eggs and larvae go, her own {} stay", extra,
                     all - extra);
        }
        for (const u64 a : brood_.LetGo(brood, brood_over_, SteadyNowMs())) {
            LifeWrite w;
            w.address = a;
            w.life = 0;
            w.hurt = life[a];
            w.through = true;
            w.direct = brood_.ToldAgain(a);  // (the hit was not taken: its life goes through its own Life step)
            hands_go_.push_back(std::move(w));
            LOG_INFO(Core, "coop: gohma: extra {} {:#x} goes (she is dead{})", NameOf(a), a,
                     brood_.ToldAgain(a) ? "; its life taken off" : "");
        }
        const CoopEnhance::Key fight{CoopEnhance::Kind::boss_room, B::kRoom};
        B::Rules rules;
        if (gohma != nullptr) {
            const CoopEnhance::Fight f = CoopEnhance::ForFight(fight);
            rules = B::For(f.on, f.players);
            brood_fight_ = true;
        } else if (std::exchange(brood_fight_, false)) {
            CoopEnhance::End(fight);
        }
        std::vector<B::Point> players;
        if (player_) {
            players.push_back({(*player_)[0], (*player_)[1], (*player_)[2]});
        }
        for (const auto& p : sync_.OthersHere(server_now_us)) {
            players.push_back({p[0], p[1], p[2]});
        }
        const bool ours = gohma != nullptr && sync_.OwnerOf(gohma->address) == self;
        if (const unsigned added = brood_.Plan(rules, ours, brood, players, SteadyNowMs())) {
            LOG_INFO(Core, "coop: gohma: {} more eggs ({} a drop, at most {} alive)", added, rules.eggs,
                     rules.most_alive);
        }
        for (const auto& m : brood_.All()) {
            if (m.gone) {
                continue;
            }
            CoopSpawn::Copy c;
            c.key = kBroodEnemyKey | m.key;
            c.actor = std::string(B::kEgg);
            c.position = {m.at[0], m.at[1], m.at[2]};
            c.act = m.address != 0 ? CoopSpawn::Act::release : CoopSpawn::Act::show;
            c.place = false;  // it falls and hatches by itself; the minion sync shares it as one of hers
            c.remakes = 0;
            c.real = true;
            enemies.push_back(std::move(c));
        }
        if (memory_ == nullptr) {
            return;
        }
        const B::Read read = [&r](u64 at, void* out, std::size_t n) { return ReaderGuest(r).Read(at, out, n); };
        const B::Write write = BroodWrite();
        // (a rest she shares with them stays: hers is not for this to change)
        const u64 her_rest = gohma != nullptr ? B::IntervalOf(gohma->address, main_, read) : 0;
        if (rules == B::Rules{}) {
            if (brood_params_.Any()) {
                brood_params_.Restore(read, write);
            }
            return;
        }
        for (const auto& s : brood) {
            if (s.egg || !s.awake || s.dead) {
                continue;
            }
            const bool speed = brood_params_.Scale(B::MovementOf(s.address, main_, read), B::kSpeedFields.data(),
                                                   B::kSpeedFields.size(), rules.speed_pct, read, write);
            const u64 their_rest = B::IntervalOf(s.address, main_, read);
            const bool rest = their_rest != her_rest &&
                              brood_params_.Scale(their_rest, B::kRestFields.data(), B::kRestFields.size(),
                                                  rules.rest_pct, read, write);
            if (speed || rest) {
                const auto walk = brood_params_.Changed(B::MovementOf(s.address, main_, read)).value_or(std::pair{0.f, 0.f});
                const auto wait = brood_params_.Changed(their_rest).value_or(std::pair{0.f, 0.f});
                LOG_INFO(Core, "coop: gohma: larvae: speed {}% ({}, walk {:.2f} -> {:.2f}), rest {}% ({}, {:.2f} -> {:.2f})",
                         rules.speed_pct, speed ? "set" : "as it was", walk.first, walk.second, rules.rest_pct,
                         rest ? "set" : their_rest != 0 && their_rest == her_rest ? "left: it is hers too" : "as it was",
                         wait.first, wait.second);
            }
        }
    }
    // Bongo Bongo's small hands in a multiplayer fight (coop_bongo_hands.h): the game that runs him makes them; every
    // game takes off those it runs that held a player too long, and all it runs once he is dead or gone.
    void PlanHands(Reader& r, const std::string& scene, std::uint8_t self, u64 server_now_us,
                   const std::vector<Seen>& seen, std::vector<CoopSpawn::Copy>& enemies) {
        namespace H = CoopBongoHands;
        // (the game's start place is the drum's middle; the room table's centre is 15 m off it, towards him)
        const CoopBoss::Vec& start = CoopBoss::Rooms()[H::kRoom].arrive;
        const H::Point drum{start.x, start.y, start.z};
        const auto inside = [&drum](const H::Point& p) { return H::Near(p, drum); };
        const Seen* bongo = nullptr;
        for (const Seen& s : seen) {
            if (s.name == H::kBongo && !(s.life && s.life->life <= 0)) {
                bongo = &s;
            }
        }
        const CoopEnhance::Key fight{CoopEnhance::Kind::boss_room, H::kRoom};
        if (bongo != nullptr) {
            const CoopEnhance::Fight f = CoopEnhance::ForFight(fight);
            hands_fight_ = f.on;
            hands_seen_boss_ = true;
            hands_over_ = false;
        } else if (std::exchange(hands_seen_boss_, false)) {
            CoopEnhance::End(fight);
            hands_over_ = std::exchange(hands_fight_, false);
            hands_.Reset();
        }
        if (scene != std::exchange(hands_scene_, scene) && bongo == nullptr) {
            hands_over_ = false;  // another scene: a small hand there is none of his
        }
        if (!hands_fight_ && !hands_over_) {
            return;
        }
        std::vector<H::Hands::Seen> small;
        std::map<u64, s32> life;
        for (const Seen& s : seen) {
            const H::Point at{s.position[0], s.position[1], s.position[2]};
            if (s.name != H::kHand || !inside(at)) {
                continue;
            }
            const bool ours = sync_.OwnerOf(s.address) == self;
            const CoopBossNative::HitGuard guard = ours ? ReadHitGuard(r, s.address) : CoopBossNative::HitGuard{};
            small.push_back({s.address, at, s.life && s.life->life <= 0, ours, guard.read && guard.TakesNoHit()});
            life[s.address] = s.life ? s.life->life : 0;
        }
        const u64 now = SteadyNowMs();
        for (const u64 a : hands_.LetGo(small, hands_over_, now)) {
            if (life[a] <= 0) {
                continue;
            }
            LifeWrite w;
            w.address = a;
            w.life = 0;
            w.hurt = life[a];
            w.through = true;
            w.direct = hands_.ToldAgain(a);  // (the hit was not taken: its life goes through its own Life step)
            hands_go_.push_back(std::move(w));
            LOG_INFO(Core, "coop: bongo: small hand {:#x} goes ({}{})", a, hands_over_ ? "he is gone" : "held too long",
                     hands_.ToldAgain(a) ? "; its life taken off" : "");
        }
        if (bongo == nullptr) {
            return;
        }
        // Those standing in his room now: a player who is down, out or left neither counts nor is gone for.
        std::vector<H::Point> players;
        if (player_ && CoopDbno::OurState() == CoopDbno::State::up) {
            players.push_back({(*player_)[0], (*player_)[1], (*player_)[2]});
        }
        for (const auto& [number, p] : sync_.OtherPlacesHere(server_now_us)) {
            if (CoopDbno::StateOfPlayer(number) == CoopDbno::State::up) {
                players.push_back({p[0], p[1], p[2]});
            }
        }
        std::erase_if(players, [&inside](const H::Point& p) { return !inside(p); });
        const H::Rules rules = H::For(hands_fight_, static_cast<unsigned>(players.size()));
        const bool ours = sync_.OwnerOf(bongo->address) == self;
        // (not read yet, right after a hand-over: taken as open, so none is made on a guess. No row of his any more: it
        // would read as open for good, and no hand would ever come.)
        static constexpr std::string_view kEyeOpen = "Enemy_DungeonBoss_BongoBongo_IsWeakpointEnable";
        static_assert(std::ranges::any_of(CoopBrainState::kKeys, [](const auto& k) {
            return k.boss == H::kBongo && k.name == kEyeOpen;
        }));
        const bool open = ours && CoopBrainState::TheTable()
                                          .OwnValue(bongo->address, kEyeOpen)
                                          .value_or(1) != 0;
        if (const unsigned added = hands_.Plan(rules, ours, open, small, players, drum, now)) {
            LOG_INFO(Core, "coop: bongo: {} small hands sent out ({} there, at most {})", added, small.size(),
                     rules.most_alive);
        }
        for (const auto& m : hands_.All()) {
            if (m.gone) {
                continue;
            }
            CoopSpawn::Copy c;
            c.key = kHandEnemyKey | m.key;
            c.actor = std::string(H::kHand);
            c.position = {m.at[0], m.at[1], m.at[2]};
            c.act = m.address != 0 ? CoopSpawn::Act::release : CoopSpawn::Act::show;
            c.place = false;
            c.remakes = 0;
            c.real = true;
            enemies.push_back(std::move(c));
        }
    }
    // Ganon's tail can be hurt now: he is down, or his tail is open (coop_boss_tail.h).
    static bool GanonTailOpen(bool down) { return down || CoopBossTail::TailNow() == CoopBossTail::State::open; }
    // Ganon's helpers in a multiplayer fight (coop_ganon_helpers.h): the game that runs him makes them; every game keeps
    // the clock, and takes away those it runs that reach nobody, and all it runs once the fight is over.
    void PlanGanonHelpers(Reader& r, const std::string& scene, std::uint8_t self, u64 server_now_us, const std::vector<Seen>& seen,
                          std::vector<CoopSpawn::Copy>& enemies) {
        namespace G = CoopGanonHelpers;
        if (scene != G::kScene) {
            if (std::exchange(ganon_scene_, false)) {
                sync_.SetGanonHere(true);  // (nothing of his here: nothing listed)
                ganon_helpers_.Reset();
                G::TheDives().Walk({}, 0);
                CoopBossAim::HeldPlayers().store(0, std::memory_order_relaxed);
                ganon_lowered_.clear();
                ganon_there_.clear();
                ganon_said_ = {};
                ganon_idle_ = {};
                EndGanonFight(r);
            }
            return;
        }
        ganon_scene_ = true;
        G::Look look;
        std::vector<G::Helpers::Seen> helpers;
        std::vector<G::Dives::Keese> dives;
        std::vector<G::Point> grabbing;  // his ReDeads that play their attack
        std::map<u64, s32> life;
        const Seen* first = nullptr;  // his first half's body, alive and ours
        for (const Seen& s : seen) {
            const G::Point at{s.position[0], s.position[1], s.position[2]};
            const bool dead = s.life && s.life->life <= 0;
            if (G::IsGanon(s.name)) {
                if (dead) {
                    look.dead = !look.here;
                    continue;
                }
                const bool down = s.animation && IsStunFor(s.name, s.animation->name);
                look.here = true;
                look.dead = false;
                look.on = CoopBossFights::TheFights().On(s.name);
                look.ours = sync_.OwnerOf(s.address) == self;
                look.closed = !down && !GanonTailOpen(down);
                look.body = s.address;
                look.stage = s.name == G::kGanon ? G::Stage::tail
                             : CoopBrainState::TheTable().OwnValue(s.address, "CurrentSequenceType").value_or(0) >=
                                     CoopGanonParts::kEyeSequence
                                 ? G::Stage::eye
                                 : G::Stage::arms;
                look.fresh = s.name == G::kGanon && s.life && s.life->life >= s.life->max;
                look.at = at;
                first = look.ours && s.name == G::kGanon ? &s : nullptr;
                continue;
            }
            const auto kind = G::KindOf(s.name);
            const auto id = kind ? sync_.IdOf(s.address) : std::nullopt;
            if (!kind || !id || !Sync::IsGanonHelper(*id, s.name)) {
                continue;
            }
            const bool ours = sync_.OwnerOf(s.address) == self;
            helpers.push_back({s.address, *kind, at, dead, ours});
            if (*kind == G::Kind::keese && !dead) {
                const auto& board = CoopBossAim::TheBoard();
                dives.push_back({s.address, s.bsa_component, ours ? board.OwnedAt(s.address) : board.AimedAt(s.address), ours,
                                 s.animation && s.animation->name.starts_with("Attack_")});
            }
            if (*kind == G::Kind::redead && !dead && s.animation && s.animation->name.find("Attack") != std::string::npos) {
                grabbing.push_back(at);
            }
            life[s.address] = s.life ? s.life->life : 0;
        }
        ganon_there_ = life;
        sync_.SetGanonHere(look.here);
        G::TheDives().Walk(dives, SteadyNowMs());
        if (const u64 held = G::TheDives().Held(); held != 0 && !std::exchange(ganon_held_said_, true)) {
            LOG_INFO(Core, "coop: ganon: a Keese's dive waits, another one dives at the same player");
        }
        std::vector<std::pair<std::uint8_t, G::Point>> places;  // (0: our own Link, as the helpers' share counts)
        std::vector<G::Player> players;
        const auto add = [&players, &places](std::uint8_t number, const G::Point& at, CoopDbno::State state) {
            places.push_back({number, at});
            players.push_back({at, state == CoopDbno::State::up, state == CoopDbno::State::out});
        };
        if (player_) {
            add(0, {(*player_)[0], (*player_)[1], (*player_)[2]}, CoopDbno::OurState());
        }
        for (const auto& [number, p] : sync_.OtherPlacesHere(server_now_us)) {
            add(number, {p[0], p[1], p[2]}, CoopDbno::StateOfPlayer(number));
        }
        const unsigned walk_pct = G::CountPlayers(look, players);
        ScaleGanonSpeeds(r, walk_pct, G::AttackPct(look.here && look.on, look.players), self, seen);
        CoopBossAim::HeldPlayers().store(G::Held(grabbing, places), std::memory_order_relaxed);
        for (const auto& p : CoopBossRings::Here()) {
            look.rings.push_back({p[0], p[1], p[2]});
        }
        look.event = TheLocalEvent().load();
        const G::Amounts amounts = G::For(look.here && look.on, look.players, look.stage);
        HoldGanonDown(r, look.here && look.on && look.players >= 2 && look.stage == G::Stage::tail ? look.body : 0);
        // (one that is told to go and does not must not keep him from the light arrows)
        const auto alive = std::count_if(helpers.begin(), helpers.end(),
                                         [this](const auto& h) { return !h.dead && !ganon_helpers_.Told(h.address); });
        StepGanonArrows(look, static_cast<unsigned>(alive));
        look.rush = StepGanonSword(r, look, static_cast<unsigned>(alive));
        if (look.here && amounts != ganon_said_) {
            LOG_INFO(Core, "coop: ganon: helpers {}: stage {}, {} players: at most {} Stalfos, {} ReDeads, {} Fire Keese",
                     amounts == G::Amounts{} ? "off" : "on", static_cast<int>(look.stage), look.players, amounts.stalfos, amounts.redead, amounts.keese);
            ganon_said_ = amounts;
        }
        // fix-ganon-tail-arm-phase-0153 (log only): "in the tail phase he just stood there and never attacked".
        {
            const std::string move = first != nullptr && first->animation ? first->animation->name : std::string();
            const auto idle = ganon_idle_.Walk(first != nullptr && look.players > 1,
                                               move.find("Attack") != std::string::npos, SteadyNowMs());
            if (idle) {
                const auto at = CoopBossAim::TheBoard().OwnedAt(first->address);
                LOG_INFO(Core, "coop: ganon: first half, ours: no attack for {} s: plays '{}', goes at P{} (we are P{}), "
                               "life {}, tail {}, {} players up",
                         *idle / 1000, move, at ? static_cast<int>(*at) : 0, self,
                         first->life ? first->life->life : -1, static_cast<int>(CoopBossTail::TailNow()), look.up.size());
            }
        }
        const auto did = ganon_helpers_.Walk(look, helpers, server_now_us, SteadyNowMs());
        if (did.wave != 0) {
            LOG_INFO(Core, "coop: ganon: {} {} to come ({} helpers there)", did.wave,
                     did.what, helpers.size());
        }
        if (did.dropped) {
            LOG_INFO(Core, "coop: ganon: no free place for the rest of this wave");
        }
        for (const u64 a : did.anew) {
            CoopBossAim::AskAnew(a);
        }
        for (const u64 a : did.go) {
            if (life[a] <= 0) {
                continue;
            }
            LifeWrite w;
            w.address = a;
            w.life = 0;
            w.hurt = life[a];
            w.through = true;
            // A hit may not be taken (a ReDead that sits: n485b, 149 times): then its life goes through the game's own
            // Life step, as its life when it comes does.
            w.direct = ganon_helpers_.ToldAgain(a);
            hands_go_.push_back(std::move(w));
            LOG_INFO(Core, "coop: ganon: helper {} {:#x} goes ({}{})", NameOf(a), a, did.why,
                     ganon_helpers_.ToldAgain(a) ? "; its life taken off" : "");
        }
        for (const auto& m : ganon_helpers_.All()) {
            // Few hits beat it: down to its life here through the game's own Life step, once, by the game that made it.
            if (const s32 want = G::LifeOf(m.kind); m.address != 0 && want > 0 && life[m.address] > want &&
                                                    !ganon_helpers_.Told(m.address) &&
                                                    ganon_lowered_.insert(m.address).second) {
                LifeWrite w;
                w.address = m.address;
                w.life = want;
                w.hurt = life[m.address] - want;
                w.direct = true;
                hands_go_.push_back(std::move(w));
            }
            CoopSpawn::Copy c;
            c.key = kHelperEnemyKey | m.key;
            c.actor = std::string(G::NameOf(m.kind));
            c.position = {m.at[0], m.at[1], m.at[2]};
            c.act = m.address != 0 ? CoopSpawn::Act::release : CoopSpawn::Act::show;
            c.place = false;
            c.remakes = 0;
            c.real = true;
            c.helper = true;
            c.effect = std::string(G::ArrivalKey(m.kind));
            enemies.push_back(std::move(c));
        }
        std::erase_if(ganon_lowered_, [&life](u64 a) { return !life.contains(a); });
    }
    // The session ended with our Link still in his fight: every helper here is our own game's alone now, and none of
    // them belongs in the game's own fight. Each goes by its own death, through its Life step.
    void GanonHelpersEnd(Core::System& system) {
        CoopBossAim::HeldPlayers().store(0, std::memory_order_relaxed);
        const std::map<u64, s32> there = std::exchange(ganon_there_, {});
        ganon_helpers_.Reset();
        CoopGanonHelpers::TheDives().Walk({}, 0);
        ganon_lowered_.clear();
        ganon_said_ = {};
        Reader r(system.ApplicationMemory());
        memory_ = &system.ApplicationMemory();
        EndGanonFight(r);
        std::size_t gone = 0;
        for (const auto& [address, life] : there) {
            if (life <= 0) {
                continue;
            }
            LifeWrite w;
            w.address = address;
            w.life = 0;
            w.hurt = life;
            w.direct = true;
            WriteLife(system.ApplicationMemory(), r, w);
            ++gone;
        }
        if (gone != 0) {
            LOG_INFO(Core, "coop: ganon: the session ended: his {} helpers here go", gone);
        }
    }
    // His helpers walk faster (A584), his Stalfos and Keese attack faster and wait less (A602). The object is the kind's own and shared: only this arena has them. Every game in
    // the fight does it, so one that takes a helper over keeps the pace, and a copy goes by its owner's place.
    void ScaleGanonSpeeds(Reader& r, unsigned pct, unsigned attack_pct, std::uint8_t self, const std::vector<Seen>& seen) {
        namespace B = CoopGohmaBrood;
        namespace G = CoopGanonHelpers;
        if (pct == 100 && attack_pct == 100) {
            RestoreHelperSpeeds(r);  // (only these: the fight itself may go on, with its sword moment and his time down)
            return;
        }
        if (memory_ == nullptr) {
            return;
        }
        const B::Read read = [&r](u64 at, void* out, std::size_t n) { return ReaderGuest(r).Read(at, out, n); };
        // A wait another enemy here shares with them stays (Ganon's own, a ReDead's): it is not for this to change.
        std::set<u64> others;
        for (const Seen& s : seen) {
            const auto kind = G::KindOf(s.name);
            if (G::IsGanon(s.name) || (kind && !G::AttacksFaster(*kind))) {
                others.insert(B::IntervalOf(s.address, main_, read));
            }
        }
        std::map<u64, u16> fast;  // those this game runs: a copy plays at its owner's rate
        for (const Seen& s : seen) {
            const auto kind = G::KindOf(s.name);
            if (!kind || (s.life && s.life->life <= 0) ||
                r.Get<u32>(s.address + kActorState).value_or(0) != kStateAlive) {
                continue;
            }
            const u64 object = B::MovementOf(s.address, main_, read);
            const bool set = ganon_speed_.Scale(object, B::kSpeedFields.data(), G::kWalkFields, pct, read, BroodWrite());
            // (once a kind, and again when its parameters are loaded anew)
            if (ganon_speed_said_.insert(*kind).second || set) {
                const auto walk = ganon_speed_.Changed(object).value_or(std::pair{0.f, 0.f});
                LOG_INFO(Core, "coop: ganon: helpers walk at {}%: {} {}", pct, G::NameOf(*kind),
                         set           ? fmt::format("set (walk {:.2f} -> {:.2f})", walk.first, walk.second)
                         : object == 0 ? std::string("has no MovementParam here, left as it is")
                                       : std::string("left as it is (set by a kind before, or no speed of its own)"));
            }
            if (!G::AttacksFaster(*kind)) {
                continue;
            }
            if (fast.size() < G::FastHelpers::kMost && sync_.OwnerOf(s.address).value_or(0) == self) {
                fast[s.address] = static_cast<u16>(attack_pct);
            }
            const u64 wait = B::IntervalOf(s.address, main_, read);
            const unsigned wait_pct = G::WaitPct(attack_pct);
            const bool shared = wait != 0 && others.contains(wait);
            const bool shorter = !shared && ganon_wait_.Scale(wait, B::kRestFields.data(), B::kRestFields.size(), wait_pct,
                                                              read, BroodWrite());
            if (ganon_wait_said_.insert(*kind).second || shorter) {
                const auto was = ganon_wait_.Changed(wait).value_or(std::pair{0.f, 0.f});
                LOG_INFO(Core, "coop: ganon: helpers attack at {}%, wait {}%: {} {}", attack_pct, wait_pct, G::NameOf(*kind),
                         shorter     ? fmt::format("wait set ({:.2f} -> {:.2f})", was.first, was.second)
                         : wait == 0 ? std::string("has no AttackInterval now, its waits are left as they are")
                         : shared    ? std::string("shares its wait with another enemy here, left as it is")
                                     : std::string("wait left as it is (set by a kind before, or none of its own)"));
            }
        }
        G::TheFastHelpers().Set(fast);
    }
    // Raid: after a light arrow he lies as long as his tail is open (coop_ganon_down_time.h). In every game of the fight:
    // a copy's own action copies the same times. `body` 0: the game's own again.
    void HoldGanonDown(Reader& r, u64 body) {
        if (memory_ == nullptr || (body == 0 && !ganon_down_time_.Any())) {
            return;
        }
        namespace D = CoopGanonDownTime;
        const D::Read read = [&r](u64 at, void* out, std::size_t n) { return ReaderGuest(r).Read(at, out, n); };
        if (body == 0) {
            const bool put = ganon_down_time_.Restore(read, BroodWrite());
            LOG_INFO(Core, "coop: ganon: his own time down after a light arrow again ({})", put ? "put back" : "already gone");
            return;
        }
        switch (ganon_down_time_.Set(body, main_, read, BroodWrite())) {
        case D::Keeper::Did::set:
            LOG_INFO(Core, "coop: ganon: a light arrow lays him down for {} s (the game: {:.1f} s without a hit, {:.1f} s after one)",
                     CoopGanonRaid::kOpenMs / 1000, ganon_down_time_.Was().before / 30.0f, ganon_down_time_.Was().after / 30.0f);
            break;
        case D::Keeper::Did::not_found:
            LOG_WARNING(Core, "coop: ganon: his time down was not found, it stays the game's own");
            break;
        default:
            break;
        }
    }
    // Raid: our own Link's light arrow hit his first body (our own him, or our copy: there its owner counts it, by the
    // stun said to it, and we only tell our player why nothing happens).
    void NoteOwnGanonArrow() {
        namespace A = CoopGanonArrows;
        const std::uint64_t now = SteadyNowMs();
        const std::uint8_t self = CoopBossAim::TheBoard().Self();
        auto& fight = A::TheFight();
        std::lock_guard lock(fight.mutex);
        A::Arrows& arrows = fight.arrows;
        if (!arrows.Held()) {
            return;
        }
        if (arrows.Ours()) {
            const auto answer = arrows.Hit(self, now);
            LOG_INFO(Core, "coop: ganon: our light arrow: {} ({} of {})", A::NameOf(answer), arrows.Hits(), arrows.Needed());
            if (answer == A::Arrows::Answer::refused) arrows.Refused(now);
            if (answer == A::Arrows::Answer::again) arrows.Again(now);
        } else if (arrows.Protected(now)) {
            arrows.Refused(now);
        } else if (arrows.In(self)) {
            arrows.Again(now);
        }
    }
    // Raid (coop_ganon_arrows.h): the light shock is switched off on his first body, by the bit his own AI has for it
    // (CoopStatus::kSwitchedOff), until enough players have hit him; then his owner's game starts it. Every game holds its
    // own body of him, so an arrow does nothing in any of them before. Alone or with the option off: never written.
    void StepGanonArrows(const CoopGanonHelpers::Look& look, unsigned helpers) {
        namespace A = CoopGanonArrows;
        const std::uint64_t now = SteadyNowMs();
        A::Look l;
        l.on = look.here && look.on && look.stage == CoopGanonHelpers::Stage::tail && look.body != 0;
        l.ours = look.ours;
        l.down = !look.closed;
        l.body = look.body;
        l.up = static_cast<unsigned>(look.up.size());
        l.helpers = helpers;
        l.theirs = l.on ? CoopBrainState::TheTable().CameValue(look.body, CoopBrainState::kArrowsKey) : std::nullopt;
        bool held = false, go = false;
        {
            auto& fight = A::TheFight();
            std::lock_guard lock(fight.mutex);
            fight.arrows.Walk(l, now);
            held = fight.arrows.Held();
            go = fight.arrows.TakeGo();
            if (go) {
                LOG_INFO(Core, "coop: ganon: {} light arrows of {} needed: he goes down", fight.arrows.Hits(), fight.arrows.Needed());
            }
        }
        CoopGanonArrows::TheShock().Want(held ? look.body : 0);
        if (go) {
            CoopStunStart::TheStarts().Ask(look.body, CoopStunStart::kLightShock, "the group's light arrows",
                                           CoopDifficulty::SteadyMs());
        }
    }
    // Raid (coop_ganon_sword.h): the sword moment, in every game of the fight. Answers whether it is on.
    bool StepGanonSword(Reader& r, const CoopGanonHelpers::Look& look, unsigned helpers) {
        namespace S = CoopGanonSword;
        const std::uint64_t now = SteadyNowMs();
        auto& table = CoopBrainState::TheTable();
        S::Moment::Look l;
        if (look.here && look.stage != CoopGanonHelpers::Stage::tail) {
            l.actor = look.body;
            l.sequence = table.OwnValue(look.body, "CurrentSequenceType");
            l.on = look.on && look.players >= 2;
            l.helpers = helpers;
        }
        S::Said said{};
        bool on = false, hold = false, stuck = false;
        {
            auto& shared = S::TheMoment();
            std::lock_guard lock(shared.mutex);
            said = shared.moment.See(l, now);
            on = shared.moment.On(now);
            hold = shared.moment.Hold();
            stuck = look.ours && shared.moment.Stuck(now);
        }
        const CoopBossPieces::Read read = [&r](u64 at, void* out, std::size_t size) {
            return ReaderGuest(r).Read(at, out, size);
        };
        if (hold) {
            using Did = CoopGanonEndure::Keeper::Did;
            const Did did = ganon_endure_.Set(l.actor, main_, S::kHeld, now, read, PiecesWrite());
            if (did == Did::set) {
                LOG_INFO(Core, "coop: ganon: sword: how long he endures is ours until the moment is over (the game: {:.0f} "
                               "frames, his brain reads {:.0f} now)", ganon_endure_.Was(), ganon_endure_.Now());
            } else if (did == Did::not_found) {
                LOG_WARNING(Core, "coop: ganon: sword: how long he endures stays the game's own: {} ({})",
                            ganon_endure_.Why(), CoopPivot::GraphFiles(CoopPivot::AiGraphsOf(read, l.actor)));
            }
        } else if (ganon_endure_.Any()) {
            const float was = ganon_endure_.Was();
            const bool put = ganon_endure_.Restore(read, PiecesWrite());
            LOG_INFO(Core, "coop: ganon: sword: how long he endures is the game's own again ({:.0f} frames, {})", was,
                     put ? "put back" : "already gone");
        }
        if (said != S::Said::nothing) {
            LOG_INFO(Core, "coop: ganon: sword: {} ({} helpers) [{}]",
                     said == S::Said::began    ? "both arms broken: the Master Swords are knocked away"
                     : said == S::Said::beaten ? "his wave is beaten: the swords come back"
                     : said == S::Said::late   ? "its time is over: the swords come back"
                                               : "the moment ended: the swords come back",
                     helpers, look.ours ? "ours" : "a copy");
        }
        if (stuck && table.EndureOver(l.actor)) {
            LOG_WARNING(Core, "coop: ganon: sword: he still endured {} s after it: put on to his next phase",
                        S::kStuckMs / 1000);
        }
        return on;
    }
    // The fight is over here (another scene, the session's end): all that was changed for it is the game's own again.
    void EndGanonFight(Reader& r) {
        HoldGanonDown(r, 0);
        (void)StepGanonSword(r, {}, 0);
        CoopGanonArrows::TheShock().Want(0);
        {
            auto& fight = CoopGanonArrows::TheFight();
            std::lock_guard lock(fight.mutex);
            fight.arrows.Walk({}, SteadyNowMs());
        }
        RestoreHelperSpeeds(r);
    }
    void RestoreHelperSpeeds(Reader& r) {
        ganon_speed_said_.clear();
        ganon_wait_said_.clear();
        CoopGanonHelpers::TheFastHelpers().Set({});
        if ((!ganon_speed_.Any() && !ganon_wait_.Any()) || memory_ == nullptr) {
            return;
        }
        const CoopGohmaBrood::Read read = [&r](u64 at, void* out, std::size_t n) { return ReaderGuest(r).Read(at, out, n); };
        const std::size_t n = ganon_speed_.Restore(read, BroodWrite());
        const std::size_t waits = ganon_wait_.Restore(read, BroodWrite());
        LOG_INFO(Core, "coop: ganon: the helpers' kinds walk and attack at their own speeds again ({} speeds, {} waits put back)",
                 n, waits);
    }
    void BroodRestore(Core::System& system) {
        if (!brood_params_.Any()) {
            return;
        }
        if (!Ready(system)) {
            return;  // (a new game process forgets them)
        }
        Reader r(system.ApplicationMemory());
        memory_ = &system.ApplicationMemory();
        const std::size_t n = brood_params_.Restore(
            [&r](u64 at, void* out, std::size_t size) { return ReaderGuest(r).Read(at, out, size); }, BroodWrite());
        LOG_INFO(Core, "coop: gohma: no session: the larvae's own speed and rest again ({} put back)", n);
    }
    CoopGohmaBrood::Write BroodWrite() {
        return [this](u64 at, float v) {
            if (!memory_->IsValidVirtualAddressRange(at, 4)) {
                return false;
            }
            memory_->Write32(at, std::bit_cast<u32>(v));
            return true;
        };
    }
    // Wolfos in a multiplayer fight (coop_wolfos_pack.h): the pack this game runs, by its first one's id, and our Link,
    // whom it fights. The values are asked for once a second player is near.
    void PlanWolfos(std::uint8_t self, u64 server_now_us, const std::vector<Seen>& seen) {
        namespace W = CoopWolfosPack;
        std::vector<W::Wolf> wolves;
        std::size_t near = 0;
        for (const Seen& s : seen) {
            if (!W::Is(s.name) || !s.life || s.bsa_component == 0 ||
                sync_.OwnerOf(s.address).value_or(0) != self) {
                continue;
            }
            const auto id = sync_.IdOf(s.address);
            if (id && s.life->life <= 0 && (id->value ^ (u64{id->maker} << 56)) != W::ThePack().Howler()) {
                continue;  // (a dead one counts only as the howler: it was hit)
            }
            const W::Point at{s.position[0], s.position[1], s.position[2]};
            if (!id || (!wolves.empty() && std::hypot(at[0] - wolves[0].at[0], at[2] - wolves[0].at[2]) >
                                               CoopObjects::kPackReach)) {
                continue;
            }
            wolves.push_back({id->value ^ (u64{id->maker} << 56), s.bsa_component, at, s.life->life,
                              s.attacking.value_or(true), s.animation && s.animation->name == W::kHowl});
            near = std::max<std::size_t>(near, sync_.PlayersNear(s.position, server_now_us));
        }
        if (wolves.empty()) {
            ForgetWolfos();
            return;
        }
        if (wolfos_fight_ == 0 && near >= 2 && wolves.size() >= 2) {
            wolfos_fight_ = wolves[0].id;
        }
        const bool on = wolfos_fight_ != 0 && near >= 2 &&
                        CoopEnhance::ForFight({CoopEnhance::Kind::enemy, wolfos_fight_}, static_cast<unsigned>(near)).on;
        std::optional<W::Point> link;
        if (player_ && CoopDbno::OurState() == CoopDbno::State::up) {
            link = W::Point{(*player_)[0], (*player_)[1], (*player_)[2]};
        }
        W::Pack& pack = W::ThePack();
        pack.Walk(on, wolves, link, SteadyNowMs());
        const auto howler = pack.Howler(), jumper = pack.Jumper();
        for (W::Said said = pack.Take(); said != W::Said::none; said = pack.Take()) {
            LOG_INFO(Core, "coop: wolfos: {} (pack of {}, {} players near, howler {:016x}, jumper {:016x})",
                     W::SaidName(said), wolves.size(), near, howler, jumper);
        }
    }
    // No pack here, or the session or the scene's objects are gone.
    void ForgetWolfos() {
        if (wolfos_fight_ != 0) {
            CoopEnhance::End({CoopEnhance::Kind::enemy, std::exchange(wolfos_fight_, 0)});
        }
        CoopWolfosPack::ThePack().Walk(false, {}, std::nullopt, SteadyNowMs());
    }
    u64 wolfos_fight_ = 0;  // the pack's fight as CoopEnhance knows it
    // A friend's hit frees our Link (coop_friend_frees.h): the ReDeads, Gibdos and Dead Hand's hands near him, and
    // whether he stands frozen. The option is asked for once a second player is near.
    void FriendFrees(Reader& r, u64 server_now_us, const std::vector<Seen>& seen) {
        namespace F = CoopFriendFrees;
        namespace ba = CoopBossNative::addr;
        std::optional<F::Point> link;
        if (player_ && CoopDbno::OurState() == CoopDbno::State::up) {
            link = F::Point{(*player_)[0], (*player_)[1], (*player_)[2]};
        }
        std::vector<F::Holder> holders;
        u64 first = 0;
        for (const Seen& s : seen) {
            if (!link || !F::Holds(s.name) || !s.life || s.bsa_component == 0 ||
                std::hypot(s.position[0] - (*link)[0], s.position[2] - (*link)[2]) > kFreesReachM) {
                continue;
            }
            const auto id = sync_.IdOf(s.address);
            if (!id) {
                continue;
            }
            if (first == 0) {
                first = id->value ^ (u64{id->maker} << 56);
            }
            holders.push_back({s.address, s.bsa_component, {s.position[0], s.position[1], s.position[2]}, s.life->life,
                               F::Screams(s.name), s.animation && s.animation->name.starts_with("Shout"),
                               sync_.OwnerOf(s.address) == sync_.Self(),
                               r.Get<s32>(ba::ActionVerbAt(s.bsa_component, 0)).value_or(0)});
        }
        if (holders.empty()) {
            ForgetFrees();
            return;
        }
        const std::size_t near = sync_.PlayersNear(*player_, server_now_us);
        if (frees_fight_ == 0 && near >= 2) {
            frees_fight_ = first;
        }
        const bool on = frees_fight_ != 0 && near >= 2 &&
                        CoopEnhance::ForFight({CoopEnhance::Kind::enemy, frees_fight_}, static_cast<unsigned>(near)).on;
        const u64 bsa = CoopDbno::Body::TheCrawl().OurBsa();
        const bool frozen = bsa != 0 && !CoopPvpStunGame::On() &&
                            r.Get<s32>(ba::ActionVerbAt(bsa, 0)).value_or(0) == F::kFrozen;
        const F::Rescue::Did did = F::TheRescue().Walk(on, holders, link, frozen, SteadyNowMs());
        if (did.freed_by != 0) {
            LOG_INFO(Core, "coop: rescue: a friend hit {:#x} '{}': our Link is free, no new hold for {} ms", did.freed_by,
                     NameOf(did.freed_by), F::kMercyMs);
        }
        if (did.wake) {
            CoopPvpStunGame::Wake();
        }
    }
    static constexpr float kFreesReachM = 15.0f;
    // No holder near, or the session or the scene's objects are gone.
    void ForgetFrees() {
        if (frees_fight_ != 0) {
            CoopEnhance::End({CoopEnhance::Kind::enemy, std::exchange(frees_fight_, 0)});
        }
        CoopFriendFrees::TheRescue().Reset();
    }
    u64 frees_fight_ = 0;  // as CoopEnhance knows it

    // Difficulty (coop_difficulty.h Horde): more night Stalchild beside the
    // rolls this game keeps and shares, the more players stand near each.
    void PlanHorde(const std::string& scene, std::uint8_t self, u64 server_now_us, const std::vector<Seen>& seen,
                   std::vector<CoopSpawn::Copy>& enemies) {
        std::vector<CoopDifficulty::Horde::Roll> rolls;
        // Ours rise where the game's rolls rose (CoopDifficulty::FindSpot), apart from every enemy here and our Link.
        std::vector<CoopDifficulty::Point> apart;
        if (player_) {
            apart.push_back({(*player_)[0], (*player_)[1], (*player_)[2]});
        }
        std::size_t alive = 0;
        for (const Seen& s : seen) {
            if (CoopDifficulty::IsEnemy(s.name, false)) {
                apart.push_back({s.position[0], s.position[1], s.position[2]});
            }
            if (!IsRolled(s.name) || s.name == "Enemy_Poe" || (s.hash != 0 && s.hash != ~u64{0})) {
                continue;  // (the horde is Stalchild only)
            }
            ++alive;
            const auto id = sync_.IdOf(s.address);
            if (!id || id->kind != coop::protocol::ObjectKind::made || id->maker != self || horde_.Ours(s.address) ||
                sync_.DirectorMade(s.address) || Sync::IsRaised(*id)) {
                continue;  // another game's roll (a copy here), or one we made or raised: no horde of its own
            }
            const bool dead = s.life && s.life->life <= 0;
            rolls.push_back({s.address, s.name, {s.position[0], s.position[1], s.position[2]},
                             sync_.PlayersNear(s.position, server_now_us), dead});
        }
        const std::uint16_t count = CoopDifficulty::Now().count_pct;
        if (const std::size_t added = horde_.Plan(scene, rolls, alive, apart, count, SteadyNowMs())) {
            LOG_INFO(Core, "coop: difficulty: night horde: {} more Stalchild in {} ({} alive, enemies {}%)", added,
                     scene, alive, count);
        }
        for (const auto& m : horde_.All()) {
            CoopSpawn::Copy c;
            c.key = kHordeKey | m.key;
            c.actor = m.name;
            c.position = {m.position[0], m.position[1], m.position[2]};
            if (m.gone) {
                continue;  // (one never made: off the director's list, so it is not made)
            }
            c.act = m.address != 0 ? CoopSpawn::Act::release : CoopSpawn::Act::show;
            c.place = false;  // its own AI; the roll sync shares it as one of our rolls
            c.remakes = 0;
            c.real = true;
            enemies.push_back(std::move(c));
        }
    }

    // Trial of Courage P0 (coop_rogue_spawn.h; coord reports/design-rogue-hordes.md "Phase 0"): "/rogue make <N>
    // <kind>" makes N of the game's own Enemy_<kind> around our Link through the spawn director, as Difficulty's
    // extras (Copy{place = false, real = true, remakes = 0}, act show until bound, then release: its own AI moves it).
    // Only with LICHII_COOP_ROGUE_DEV=1. Solo (RogueSolo, its own walk) and in a session (PlanRogue, the share walk;
    // each bound one becomes a made id of ours, Sync::ShareMade). One step for both (RogueStep).
    struct RogueWalk {
        std::vector<u64> actors;                       // the whole walk
        std::set<u64> dead;                            // ours whose life is 0
        std::vector<CoopRogueSpawn::Point> enemies;    // every living enemy's place (kept apart from)
        std::vector<u64> enemy_ids;                    // (build-trial-spots-0144: their actors, by index; the no-spot line)
        // build-trial-spots-0144 fix 2: places to learn floor from (a run on): our bound run enemies (with their make
        // point) and, in a circle arena, the game's own night rolls (none).
        std::vector<std::tuple<u64, CoopRogueSpawn::Point, std::optional<CoopRogueSpawn::Point>>> floor;
        std::optional<CoopRogueSpawn::Player> link;    // our Link
        u64 link_actor = 0;
        // Field arena F2 (the awake cap): run enemies awake in our walk that are not on our made list: solo the game's
        // own rolls that count (F1 rule 4), a session every rogue id of another owner's or a roll (any owner's).
        // design-enemy-copy-awake-0145 phase 3: a copy held awake (coop_copy_awake.h) counts as it does unheld. Its
        // hold refuses only its game's far-skip; its actor state stays 4, as an unheld far copy's does, and a sleeper
        // (state 6) is never held: so the Trial's pacing with holds is the pacing without (copy_awake_test p3).
        std::size_t others_awake = 0;
        // design-joint-budget-0153 phase 2: the physics joints of every run enemy or counted roll in our walk that is not
        // on our made list, awake, asleep or dead and still lying: bodies of our game's world like ours.
        unsigned others_joints = 0;
        // design-rogue-bosses B0: the run's mini-bosses in our walk (ours and copies; dead ones too), and ours.
        std::vector<CoopRogueBoss::Live> bosses;
        std::vector<CoopRogueBoss::Watch::Seen> bosses_ours;
    };
    // design-rogue-bosses B0: a Trial boss of the run in our walk: listed (the wrap refuses its events), and when we
    // own it, followed by the Watch (its lines, the delete 10 s after life 0).
    void RogueBossSeen(Reader& r, RogueWalk& walk, u64 a, const std::string& name, bool dead, bool copy) {
        if (!CoopRogueBoss::IsTrialBoss(name)) {
            return;
        }
        CoopRogueBoss::Live l;
        l.address = a;
        l.actor = name;
        l.unit = r.Get<u64>(a + CoopNativeGuard::kActorUnit).value_or(0);
        l.id = r.Get<u32>(a + CoopNativeGuard::kActorId).value_or(0);
        l.copy = copy;
        walk.bosses.push_back(std::move(l));
        if (!copy) {
            walk.bosses_ours.push_back({a, name, dead});
        }
    }
    // No run, no dev command: nothing listed, nothing followed.
    void RogueBossIdle() {
        if (CoopRogueBoss::TheRegistry().Any()) {
            CoopRogueBoss::TheRegistry().Publish({});
        }
        rogue_boss_watch_.Reset();
    }
    bool RogueBossAsked() const {
        return rogue_boss_watch_.Count() > 0 ||
               std::any_of(rogue_.All().begin(), rogue_.All().end(),
                           [](const auto& m) { return !m.gone && CoopRogueBoss::IsTrialBoss(m.name); });
    }
    // Our Link: where he stands and faces (column 2 of his rotation is the way he faces, as Drive's), and the floor
    // he stood on (CoopTeleport::Grounded, the teleport's landing rule: height steady for 300 ms, no event) learned.
    // fix-trial-first-shrine-elsewhere-0152: only a Link made for this scene (LinkHome). The one of the scene before,
    // still standing under the arena's name while it loads, is no Link of this walk: nothing is learned, placed or
    // picked by where he stands.
    void RogueLink(Reader& r, const std::string& scene, u64 link, bool here, RogueWalk& walk) {
        rogue_spots_.Scene(scene);
        if (link == 0 || !here) {
            rogue_grounded_.Add({}, SteadyNowMs() * 1000);  // (his steady time starts again)
            return;
        }
        const auto at = r.Get<std::array<float, 3>>(link + kActorPosition);
        if (!at) {
            return;
        }
        CoopRogueSpawn::Player p;
        p.at = {(*at)[0], (*at)[1], (*at)[2]};
        if (const auto m = r.Get<std::array<float, 9>>(link + kActorRotation)) {
            const float length = std::sqrt((*m)[2] * (*m)[2] + (*m)[8] * (*m)[8]);
            if (length > 1e-3f) {
                p.fx = (*m)[2] / length;
                p.fz = (*m)[8] / length;
            }
        }
        walk.link = p;
        walk.link_actor = link;
        CoopTeleport::Local local;
        local.scene = scene;
        local.position = CoopTeleport::Vec{p.at[0], p.at[1], p.at[2]};
        local.event = TheLocalEvent().load();
        rogue_grounded_.Add(local, SteadyNowMs() * 1000);
        if (const auto g = rogue_grounded_.Last(); g && rogue_grounded_.Scene() == scene) {
            rogue_spots_.Learn(scene, {g->x, g->y, g->z});
        }
    }
    // build-trial-spots-0144 fix 2 (a run on): a living enemy of the walk whose steady place is floor: our bound run
    // enemy (not a boss; from its make point) or a night roll of the game's own (RollIsRogue: a circle arena).
    void RogueFloor(RogueWalk& walk, u64 a, const std::string& name, const CoopRogueSpawn::Point& at, bool roll) {
        // (review-0144-gq: ground kinds only; a blue Tektite stands on water, its steady place is no floor.)
        if (!rogue_run_.Running() || CoopRogueBoss::IsTrialBoss(name) || name == "Enemy_Tektite_Blue") {
            return;
        }
        for (const auto& m : rogue_.All()) {
            if (!m.gone && m.address == a) {
                if (rogue_.Batches()[m.batch].run) {
                    walk.floor.emplace_back(a, at, m.position);
                }
                return;
            }
        }
        if (roll) {
            walk.floor.emplace_back(a, at, std::nullopt);
        }
    }
    // The commands, bind, keep, pulse and log lines; the director's copies go into "enemies". Answers the ones bound
    // now (address, name).
    std::vector<std::pair<u64, std::string>> RogueStep(Core::System& system, Reader& r, const std::string& scene,
                                                       const RogueWalk& walk, std::string_view player,
                                                       std::vector<CoopSpawn::Copy>& enemies, bool session) {
        using Spawner = CoopRogueSpawn::Spawner;
        const u64 now = SteadyNowMs();
        if (const std::size_t left = rogue_.Scene(scene, now)) {
            LOG_INFO(Core, "coop: rogue: cleared {} (another scene: its unload removes them), live 0", left);
        }
        std::vector<CoopSpawn::Doomed> doomed;
        RogueRun(r, scene, now, session, walk, doomed);
        for (const CoopRogueSpawn::Command& c : CoopRogueSpawn::TakeCommands()) {
            if (c.kind == CoopRogueSpawn::Command::Kind::boss && c.row != nullptr) {
                // design-rogue-bosses B0: one mini-boss by name, as a run's boss wave makes it; in a session only
                // while the host's run is on (the server refuses it otherwise), one at a time.
                if (session && !CoopRogueDirector::RunOn()) {
                    LOG_INFO(Core, "coop: rogue: boss {} refused: in a session only while the host's Trial run is on",
                             c.row->actor);
                } else if (RogueBossAsked()) {
                    LOG_INFO(Core, "coop: rogue: boss {} refused: one is live (\"/rogue clear\" or beat it)", c.row->actor);
                } else {
                    rogue_.Add(scene, *c.row, 1, now,
                               rogue_frames_.Mean(now > Spawner::kFrameBeforeMs ? now - Spawner::kFrameBeforeMs : 0, now));
                    LOG_INFO(Core, "coop: rogue: boss {} asked in {} ({})", c.row->actor, scene, player);
                }
                continue;
            }
            if (c.kind == CoopRogueSpawn::Command::Kind::test_kill) {
                RogueTestKill(r, walk, doomed);
                continue;
            }
            if (c.kind == CoopRogueSpawn::Command::Kind::make && c.row != nullptr && session &&
                !CoopRogueDirector::RunOn()) {
                // fix-spawn-grief-0144: in a session the dev command's enemies are made in every game of the scene
                // (Sync::ShareMade); outside the host's Trial of Courage run that is no mode of the session's, only
                // enemies forced on the others. Solo only (or in a run); the server refuses a flood all the same.
                LOG_INFO(Core, "coop: rogue: make {} {} refused: in a session only while the host's Trial run is on",
                         c.count, c.row->actor);
                continue;
            }
            if (c.kind == CoopRogueSpawn::Command::Kind::make && c.row != nullptr) {
                rogue_.Add(scene, *c.row, c.count, now,
                           rogue_frames_.Mean(now > Spawner::kFrameBeforeMs ? now - Spawner::kFrameBeforeMs : 0, now));
                LOG_INFO(Core, "coop: rogue: make {} {} in {} ({} learned points, live {})", c.count, c.row->actor,
                         scene, rogue_spots_.Learned(), rogue_.Live(now));
                if (CoopRogueSpawn::IsFieldScene(scene) && walk.link) {
                    rogue_far_.Arm(walk.link->at);  // field arena F0 (F2): the far check counts from here
                }
            } else if (c.kind == CoopRogueSpawn::Command::Kind::clear) {
                const std::vector<u64> live = rogue_.Clear();
                for (const u64 a : live) {
                    // The game's delete request, by the director (Doomed: only while the actor is still that one).
                    doomed.push_back({a, r.Get<u64>(a).value_or(0), 0});
                }
                LOG_INFO(Core, "coop: rogue: cleared {}, live 0", live.size());
            }
        }
        {
            // design-rogue-bosses B0: the run's mini-bosses: listed for the wrap; ours followed (B-N1/N2 lines, the
            // delete request 10 s after life 0 when its death waits for its refused scene).
            CoopRogueBoss::TheRegistry().Publish(walk.bosses);
            const std::set<u64> present(walk.actors.begin(), walk.actors.end());
            auto out = rogue_boss_watch_.Step(walk.bosses_ours, present, now);
            for (const u64 a : out.remove) {
                doomed.push_back({a, r.Get<u64>(a).value_or(0), 0});
            }
            for (const std::string& line : out.lines) {
                LOG_INFO(Core, "coop: {} ({})", line, player);
            }
            for (const std::string& line : CoopRogueBoss::TheRegistry().TakeLines()) {
                LOG_INFO(Core, "coop: {}", line);
            }
        }
        if (!doomed.empty()) {
            CoopSpawn::TheDirector().SetDoomed(std::move(doomed));
        }
        RogueField(system, r, scene, walk, player, now, session);  // field arena F0/F2: its lines (only in the field)
        RogueEdge(system, scene, walk, player, now);       // field arena F1: the circle's edge (a run on, its scene)
        RogueProps(system, r, scene, walk, session, now, enemies);  // design-trial-six-merge-0153: the run's props
        std::vector<std::pair<u64, std::string>> bound;
        if (!rogue_.Active()) {
            return bound;
        }
        std::map<u64, u64> live;
        for (const auto& [key, actor] : CoopSpawn::TheDirector().Live()) {
            if (IsRogueEnemyKey(key) && !IsRaiseEnemyKey(key)) {
                live[key & ~kRogueEnemyKey] = actor;
            }
        }
        // fix-rogue-lost-kinds-0152: while a pause holds the world (a player picks a card, a menu) the game lists no new
        // actor: nothing is asked, and a bound one not on the walk yet has not left it (Spawner::WorldHeld).
        const bool was_held = rogue_.Held();
        rogue_.WorldHeld(CoopPauseWorld::g_run_world_held.load(std::memory_order_acquire), now);
        bound = rogue_.Bind(live, now);
        rogue_.Keep(walk.actors, walk.dead, now);
        if (was_held != rogue_.Held()) {
            LOG_INFO(Core, "coop: rogue: a pause (a pick or a menu) {} the world: {}, {} of ours bound but not on our walk yet",
                     was_held ? "let go of" : "holds", was_held ? "enemies are asked again" : "no enemy is asked",
                     rogue_.Unseen());
        }
        RogueRunEvents(session);
        rogue_at_.clear();  // (each living enemy's place, for the next walk's deaths: RogueEliteDeath)
        for (std::size_t i = 0; i < walk.enemies.size() && i < walk.enemy_ids.size(); ++i) {
            rogue_at_.emplace(walk.enemy_ids[i], walk.enemies[i]);
        }
        std::vector<CoopRogueSpawn::Player> players;
        if (walk.link) {
            players.push_back(*walk.link);
        }
        const bool run_on = rogue_run_.Running();
        if (run_on && session && walk.link) {  // (our Link not in this scene yet: nobody drawn here is either)
            // build-trial-spots-0144 fix 2c (R3): the teammates drawn here are players too (never near, their floor,
            // no cone: their facing is not read), and where they stand steady is floor.
            for (std::uint8_t p = 1; p <= coop::protocol::kMaxPlayers; ++p) {
                if (p == sync_.Self()) {
                    continue;
                }
                if (const auto at = CoopPuppet::ShownPlace(p)) {
                    CoopRogueSpawn::Player mate;
                    mate.at = {(*at)[0], (*at)[1], (*at)[2]};
                    players.push_back(mate);
                    if (rogue_spots_.Watch(scene, u64{p} << 56, mate.at, now)) {
                        LOG_INFO(Core, "coop: rogue: spot learned at {:.1f} {:.1f} {:.1f} from player {} ({} learned)",
                                 mate.at[0], mate.at[1], mate.at[2], p, rogue_spots_.Learned());
                    }
                }
            }
        }
        if (run_on && walk.link) {
            for (const auto& [id, at, from] : walk.floor) {
                if (rogue_spots_.Watch(scene, id, at, now, from)) {  // fix 2: steady places are learned floor
                    LOG_INFO(Core, "coop: rogue: spot learned at {:.1f} {:.1f} {:.1f} from {} {:#x} ({} learned)", at[0],
                             at[1], at[2], from ? "ours" : "a roll", id, rogue_spots_.Learned());
                }
            }
        }
        // P1: in a run the arena's floor markers first, then the learned points (design appendix C).
        const std::span<const CoopRogueSpawn::Marker> table =
            run_on ? CoopRogueSpawn::ArenaSpots(scene) : std::span<const CoopRogueSpawn::Marker>{};
        std::vector<CoopRogueSpawn::Marker> candidates = rogue_spots_.Candidates(table);
        std::size_t table_left = table.size();
        CoopRogueProp::KeepEnemiesOff(candidates, table_left, CoopRoguePropGame::TheProps().Places().All());
        // build-trial-spots-0144 fix 1: a run picks on the ladder (the dev command keeps today's rules).
        CoopRogueSpawn::SpotRules rules;
        rules.run = run_on;
        const CoopRogueArena::Row& arena_row = CoopRogueArena::RowOf(CoopRogueDirector::Current().arena);
        rules.circle = arena_row.Circle();
        rules.table = table_left;
        rules.centre_x = arena_row.centre_x;
        rules.centre_z = arena_row.centre_z;
        rules.r_m = arena_row.r_m;
        // (a circle arena: every game makes its own share round its own Link)
        rules.each_player = run_on && session && !rules.circle;
        rogue_.SetJointRoom(CoopRogueSpawn::JointRoom(scene, rules, walk.others_joints));
        rogue_.Pulse(now, candidates, players, walk.enemies, rules, walk.enemy_ids);
        if (const auto ring = rogue_.TakeRingFill();
            ring && CoopRogueSpawn::IsFieldScene(scene) && ring->asked + ring->made + ring->waited > 0) {
            // field arena F0 (F3), per pulse; build-trial-spots-0144 (order 05:31): only when it changes (a still
            // 'asked 0 made 0 waited 15' flooded twice a second).
            if (std::string line = CoopRogueSpawn::RingLine(*ring); line != rogue_ring_said_) {
                LOG_INFO(Core, "coop: {}", line);
                rogue_ring_said_ = std::move(line);
            }
        }
        for (const std::string& line : rogue_.Says(now, rogue_frames_)) {
            LOG_INFO(Core, "coop: {}", line);
        }
        for (const auto& m : rogue_.All()) {
            if (m.gone) {
                continue;  // (off the director's list: never made again)
            }
            CoopSpawn::Copy c;
            c.key = kRogueEnemyKey | m.key;
            c.actor = m.name;
            c.position = {m.position[0], m.position[1], m.position[2]};
            c.act = m.address != 0 ? CoopSpawn::Act::release : CoopSpawn::Act::show;
            c.place = false;  // its own AI moves it
            c.remakes = 0;    // one that went is not made again
            c.real = true;    // the game's own enemy, never a stand-in
            // P2 (N4): a run's elite plays its kind's tell once as it is made (the director's own emit).
            if (const auto tag = rogue_.RunTagOf(m); tag && rogue_run_.EliteOf(*tag)) {
                c.effect = std::string(CoopRogueElite::TellKey(m.name).value_or(""));
            }
            enemies.push_back(std::move(c));
        }
        return bound;
    }
    // design-rogue-field-arena F1 (rule 1): in a circle arena's scene with a run on (any state: the arrival too), our
    // Link past R reads one notice line; past R+12 m for 1.5 s, or past R+25 m at once (the arrival at the scene's
    // start point), the place move puts him on his newest learned point inside R-5 m (none: the row's land point).
    // Each game its own Link (a guest too). Off: no run, a sealed arena or another scene.
    void RogueEdge(Core::System& system, const std::string& scene, const RogueWalk& walk, std::string_view player,
                   u64 now) {
        const CoopRogueDirector::RunView run = CoopRogueDirector::Current();
        const CoopRogueArena::Row& row = CoopRogueArena::RowOf(run.arena);
        // build-trial-edge-gate-0144: only once our trip is in the arena (the run file's load is not: no Link to move).
        if (!CoopRogueArena::EdgeOn(run.on, run.in_arena, row, scene, walk.link.has_value())) {
            rogue_edge_.Reset();
            return;
        }
        if (rogue_pull_.Waiting() || !rogue_edge_.MayTry(now)) {
            return;  // (a place move under way: its ok / failed line comes first; a failed one: 3 s apart)
        }
        const CoopRogueArena::Point at = walk.link->at;
        switch (rogue_edge_.Step(row, at, now)) {
        case CoopRogueArena::Edge::none:
            return;
        case CoopRogueArena::Edge::warn:
            CoopHook::LocalNotice("The trial ground ends here.");
            LOG_INFO(Core, "coop: rogue: edge {}: {:.1f} m from the middle (R {:.0f}): notice", player,
                     CoopRogueArena::FromCentre(row, at), row.r_m);
            return;
        case CoopRogueArena::Edge::pull:
            break;
        }
        const CoopRogueArena::Point to = CoopRogueArena::PullTarget(row, rogue_spots_.Points());
        if (main_ == 0 || !CoopBoss::MoveLink(system, main_, CoopBoss::Vec{to[0], to[1], to[2]})) {
            if (rogue_edge_.Failed(now)) {   // (once per streak; tried again 3 s later)
                LOG_INFO(Core, "coop: rogue: edge pull-back {} failed (the place move was not asked: LICHII_COOP_BOSS=0?)",
                         player);
            }
            return;
        }
        rogue_edge_.Asked();
        rogue_pull_.Asked(to, now);
        LOG_INFO(Core, "coop: rogue: edge pull-back {}: {:.1f} m from the middle, place move asked to {:.1f} {:.1f} {:.1f}",
                 player, CoopRogueArena::FromCentre(row, at), to[0], to[1], to[2]);
    }
    // design-rogue-field-arena F1 (rule 4), solo: a roll of the game's own that counts died in our walk: its kill
    // once (a session counts them by the sync's rogue ids).
    void RogueRollDied(u64 address, const std::string& name) {
        if (!rogue_run_.Running() || !rogue_roll_dead_.insert(address).second) {
            return;
        }
        const auto index = CoopRogueWaves::IndexOf(name);
        if (!index) {
            return;
        }
        const std::uint8_t kind = *index;
        const u64 key = (u64{1} << 62) | ++rogue_roll_kills_;
        if (const auto kill = rogue_run_.DiedKey(key, kind, false, rogue_run_.Wave())) {
            LOG_INFO(Core, "coop: rogue: a roll of the game's own died: counted");
            RogueKill(*kill);
        }
    }
    // Trial of Courage P1 (coop_rogue_director.h; coord reports/design-rogue-hordes.md phase 1): while the run (its
    // module's RunView) is in its waves and our game owns it, the director's asks go into the made list a pulse at a
    // time; any other run state, another run or no run ends it: every live one of ours goes by the game's delete
    // request and the list is forgotten. Mode off: RogueOn() is false and nothing here is reached.
    bool RogueOn() const {
        return rogue_dev_ || CoopRogueDirector::RunOn() || rogue_run_.Running() ||
               CoopRoguePropGame::TheProps().Busy();
    }
    void RogueSay(std::vector<std::string> lines) {
        for (const std::string& line : lines) {
            LOG_INFO(Core, "coop: {}", line);
        }
    }
    void RogueRun(Reader& r, const std::string& scene, u64 now, bool session, const RogueWalk& walk,
                  std::vector<CoopSpawn::Doomed>& doomed) {
        const CoopRogueDirector::RunView run = CoopRogueDirector::Current();
        // design-rogue-field-arena F2 (rule 2, shares): in a circle arena with players together every game makes its
        // share of the host's plan around its own Link; solo and a sealed room: the run's owner only (as before).
        const bool shares = session && CoopRogueArena::RowOf(run.arena).Circle();
        const bool make = run.waves && (run.owner || shares);
        if (rogue_run_.Running() && (!make || run.run_id != rogue_run_.RunId())) {
            const std::vector<u64> live = rogue_.Clear();
            for (const u64 a : live) {
                doomed.push_back({a, r.Get<u64>(a).value_or(0), 0});  // (only while the actor is still that one)
            }
            rogue_run_.End();
            rogue_asleep_.Reset();
            RogueSay(rogue_run_.TakeLines());
            // Guess (design 4.4 "Drops"): the run keeps no list of its own drops; the trip home's title unloads the
            // arena with them (no save happens in a run, C4).
            LOG_INFO(Core, "coop: rogue: run end, deleted {}, live 0, drops deleted 0 (guess: the trip home's scene "
                           "unload takes the run's drops)", live.size());
        }
        if (!make) {
            return;
        }
        CoopRogueDirector::NoteDriven(run.run_id, now);
        const CoopRogueDirector::Caps caps = CoopRogueDirector::CapsFor(session, CoopRogueSpawn::IsFieldScene(scene));
        const CoopRogueArena::Share share = shares ? run.share : CoopRogueArena::Share{};
        if (!rogue_run_.Running()) {
            rogue_run_.Start(run.run_id, run.seed, run.players);
            LOG_INFO(Core, "coop: rogue: run {} waves in {}: director on ({} players, caps awake {} own {} total {}, "
                           "arena table {} markers + learned points{}{})",
                     run.run_id, scene, run.players, caps.awake, caps.own, caps.total,
                     CoopRogueSpawn::ArenaSpots(scene).size(),
                     session ? "; own cap = 200 / 10 samples a second per enemy (rc-0144-3 field lines)" : "",
                     shares ? "; shares: rank " + std::to_string(share.rank) + " of " + std::to_string(share.n) : "");
        }
        // F2 rule 3, recycle (a circle arena, solo too): a bound one of ours that we own now, asleep 10 s (far from
        // our Link), is deleted by us and its entry goes in front of our share again.
        const bool circle = CoopRogueArena::RowOf(run.arena).Circle() && CoopRogueArena::InScene(
                                                                              CoopRogueArena::RowOf(run.arena), scene);
        std::size_t ours_awake = 0;
        std::size_t ours_alive = 0;  // build-trial-counts-0144 (6c): bound, not gone, awake or asleep
        std::vector<CoopRogueArena::AsleepWatch::Seen> sleeping;
        for (const auto& m : rogue_.All()) {
            if (m.gone || m.address == 0) {
                continue;
            }
            ++ours_alive;
            const bool asleep = r.Get<u32>(m.address + kActorState).value_or(kStateAlive) == kStateAsleep;
            ours_awake += asleep ? 0 : 1;
            if (circle && (!session || sync_.OwnsOurRogue(m.address))) {
                sleeping.push_back({m.address, asleep});
            }
        }
        for (const u64 a : rogue_asleep_.Step(sleeping, now)) {
            const auto tag = rogue_.Recycle(a);
            if (tag && rogue_run_.Recycle(*tag)) {
                doomed.push_back({a, r.Get<u64>(a).value_or(0), 0});  // (only while the actor is still that one)
                LOG_INFO(Core, "coop: rogue: recycle: ours asleep {} s far from our Link: deleted, back in front of "
                               "our share (recycled {})",
                         CoopRogueArena::kRecycleAsleepMs / 1000, rogue_run_.Recycled());
            }
        }
        // F2 rule 3 (MayMake): awake = ours awake + our asks waiting to bind + the other run enemies awake in our walk
        // (solo: the counted rolls); own = the live rogue ids we made (owned here or handed over; review-0144-kw) +
        // our waiting asks; total = the rogue ids with a live object in our list (Sync::RogueCounts,
        // build-trial-counts-0144 6b) + our waiting asks. Solo: all three the awake count.
        const std::size_t waiting = rogue_.Waiting();
        const std::size_t unbound = rogue_.Unbound(now) + waiting;
        const std::size_t awake = ours_awake + unbound + walk.others_awake;
        CoopRogueDirector::Counts counts{awake, awake, awake};
        if (session) {
            const Sync::RogueCount sc = sync_.RogueCounts();
            counts.own = sc.own + unbound;
            counts.total = sc.total + unbound;
        }
        counts.slots_full = CoopSpawn::TheDirector().EnemySlotsFull();
        const bool swap = CoopRogueArena::SwapNightKind(circle, CoopTime::ClockSeconds(), share.n);
        rogue_run_.SetPlanOptions({run.bosses, run.arena, run.arena_boss}, run.owner);  // design-rogue-bosses B1, B3
        const std::vector<CoopRogueDirector::Ask> asks =
            rogue_run_.Tick(now, run.wave, run.players, counts, caps, share, swap);
        for (const CoopRogueDirector::Ask& a : asks) {
            if (const CoopRogueWaves::KindRow* row = CoopRogueWaves::RowAt(a.kind)) {
                rogue_.AddRun(scene, *row, a.tag, now);  // (design-rogue-bosses B1: a boss entry too)
            }
        }
        if (!asks.empty() && CoopRogueSpawn::IsFieldScene(scene) && walk.link) {
            rogue_far_.Arm(walk.link->at);  // field arena F2's check: a run's make arms the far line as the command's
        }
        // rca-trial-no-enemies-0144: a wave that brought nothing says why, to the log and the player.
        CoopRogueDirector::WaveFacts facts;
        if (walk.link) {
            facts.link = walk.link->at;
        }
        facts.candidates = CoopRogueSpawn::ArenaSpots(scene).size() + rogue_spots_.Learned();
        facts.refusals = rogue_.LastRefusals();  // (build-trial-spots-0144 fix 6)
        facts.waiting = waiting;
        facts.held = rogue_.Held();
        facts.counts = counts;
        facts.caps = caps;
        facts.ours_alive = ours_alive + unbound;
        if (session && counts.own > facts.ours_alive) {
            facts.own_ids = sync_.RogueOwnIdsText();  // (6c: which ids hold the own count; only when it is above ours)
        }
        if (const auto barren = rogue_run_.Barren(now, facts)) {
            LOG_INFO(Core, "coop: {}", barren->line);
            if (!barren->notice.empty()) {
                CoopHook::LocalNotice(barren->notice);
            }
        }
        RogueSay(rogue_run_.TakeLines());
    }
    // build-trial-counts-0144 (7), test only (the play-test bridge's "trialkill"): the nearest bound run enemy of ours
    // is a kill of the run as a death in the walk would be (Director::Died: 'rogue: kill', xp, level, picks, the boss
    // wave), then the game's delete (doomed, as recycle does). Off the made list first (Spawner::Recycle, no event), so
    // nothing re-queues it; its OBJECT_REMOVE goes out as 'gone' (life above 0), so the session never counts it twice.
    void RogueTestKill(Reader& r, const RogueWalk& walk, std::vector<CoopSpawn::Doomed>& doomed) {
        if (!walk.link) {
            LOG_INFO(Core, "coop: rogue: test kill: refused, our Link not read");
            return;
        }
        u64 nearest = 0;
        float best = 0.0f;
        for (const auto& [address, tag] : rogue_.RunBound()) {
            const auto at = r.Get<std::array<float, 3>>(address + kActorPosition);
            if (!at) {
                continue;
            }
            const float dx = (*at)[0] - walk.link->at[0];
            const float dy = (*at)[1] - walk.link->at[1];
            const float dz = (*at)[2] - walk.link->at[2];
            const float d = dx * dx + dy * dy + dz * dz;
            if (nearest == 0 || d < best) {
                nearest = address;
                best = d;
            }
        }
        const auto tag = nearest != 0 ? rogue_.Recycle(nearest) : std::nullopt;
        const auto kill = tag ? rogue_run_.Died(*tag) : std::nullopt;
        if (!kill) {
            LOG_INFO(Core, "coop: rogue: test kill: none (no bound run enemy of ours{})",
                     rogue_run_.Running() ? "" : ", no run");
            return;
        }
        LOG_INFO(Core, "coop: rogue: test kill {:#x} {:.1f} m from our Link: counted, deleted", nearest, std::sqrt(best));
        RogueKill(*kill);
        doomed.push_back({nearest, r.Get<u64>(nearest).value_or(0), 0});
    }
    // design-trial-six-merge-0153 section 3: an elite's or a champion's death and its place, for the chest's rule. The
    // two places that count a kill of the run call it: solo (RogueRunEvents) and in a session (PlanRogue).
    void RogueEliteDeath(const CoopRogueDirector::Kill& kill, const std::optional<CoopRogueProp::Point>& at, u64 key) {
        const CoopRogueWaves::KindRow* row = CoopRogueWaves::RowAt(kill.kind);
        const bool champion = row != nullptr && row->tier == CoopRogueWaves::Tier::champion;
        if (at && (kill.elite || champion)) {
            CoopRoguePropGame::TheProps().OnEliteDeath(*at, key, champion);
        }
    }
    // design-trial-six-merge-0153 section 3 (coop_rogue_prop_game.h): the run's torches, chests and pots, once a walk: what
    // it reads of the game goes in, what it wants of the director, the sync and the flames comes out.
    void RogueProps(Core::System& system, Reader& r, const std::string& scene, const RogueWalk& walk, bool session,
                    u64 now, std::vector<CoopSpawn::Copy>& list) {
        CoopRoguePropGame::Walk w;
        w.scene = scene;
        w.now_ms = now;
        w.session = session;
        w.self = session ? sync_.Self() : u8{0};
        w.loaded = std::exchange(rogue_props_loaded_, false);
        w.held = CoopPauseWorld::g_run_world_held.load(std::memory_order_acquire);
        w.event = TheLocalEvent().load();
        w.run = CoopRogueDirector::Current();
        w.actors.insert(walk.actors.begin(), walk.actors.end());
        for (const auto& [key, actor] : CoopSpawn::TheDirector().Live()) {
            if (IsRoguePropKey(key)) {
                w.live[key & ~kRoguePropKey] = actor;
            }
        }
        w.link = walk.link;
        w.link_actor = walk.link_actor;
        for (std::size_t i = 0; i < walk.enemies.size() && i < walk.enemy_ids.size(); ++i) {
            w.enemies.emplace_back(walk.enemy_ids[i], walk.enemies[i]);
        }
        w.floor = rogue_spots_.Candidates(w.run.on ? CoopRogueSpawn::ArenaSpots(scene)
                                                   : std::span<const CoopRogueSpawn::Marker>{});
        if (session) {
            for (Sync::PropHere& p : sync_.PropsHere()) {
                w.shared.push_back({p.address, Sync::PropKind(p.id), std::move(p.name), p.id.value, p.id.maker, p.owner,
                                    {p.at[0], p.at[1], p.at[2]}});
            }
            for (Sync::PropGone& p : sync_.TakePropsGone()) {
                w.gone.push_back({Sync::PropKind(p.id), std::move(p.name), p.id.value, p.id.maker,
                                  {p.at[0], p.at[1], p.at[2]}, p.by, p.broken, p.address, p.struck});
            }
        }
        w.animation = [this, &r](u64 a) -> std::optional<std::string> {
            const auto played = Animation(r, a);
            return played ? std::optional<std::string>(played->name) : std::nullopt;
        };
        w.life = [this, &r](u64 a) -> std::optional<std::int32_t> {
            const auto value = LifeValue(r, a);
            return value ? r.Get<s32>(value->first + 8) : std::nullopt;
        };
        w.place = [&r](u64 a) { return r.Get<CoopRogueProp::Point>(a + kActorPosition); };
        w.name = [&r](u64 a) { return r.Name(a); };
        w.burns = [&r](u64 a) {
            ReaderGuest guest(r);
            return CoopTorchFlame::Burns(guest, a);
        };
        // design-trial-pots-and-drops-0153 phase 2: whose hit a pot took last, and what our Link's Lifter holds
        // (coop_lift_player.h namespace held: its state and the held actor's id).
        w.last_hit = [&r, link = walk.link_actor](u64 a) {
            const auto table = r.Ptr(a + kActorComponents);
            const auto life = table ? r.Ptr(*table + kComponentLife) : std::nullopt;
            const u64 attacker = life ? HitAttacker(r, *life) : 0;
            if (attacker == 0) return CoopRoguePropGame::Hit::none;
            if (attacker == a) return CoopRoguePropGame::Hit::itself;
            ReaderGuest guest(r);
            const bool ours = IsOrHolds(guest, link, attacker) || IsOurForm(guest, attacker) ||
                              CoopProjectiles::HitIsOurs(attacker, link, CoopProjectiles::TheOwnShots(),
                                                         CoopEvery::NowUs(), SlotZeroPiece(guest, link));
            return ours ? CoopRoguePropGame::Hit::ours : CoopRoguePropGame::Hit::other;
        };
        std::optional<u32> held;
        if (const auto table = walk.link_actor != 0 ? r.Ptr(walk.link_actor + kActorComponents) : std::nullopt) {
            if (const auto lifter = r.Ptr(*table + CoopLiftPlayer::held::kComponentLifter);
                lifter && r.Get<u32>(*lifter + CoopLiftPlayer::held::kLifterState).value_or(0) != 0) {
                held = r.Get<u32>(*lifter + CoopLiftPlayer::held::kLifterHeldId);
            }
        }
        w.lifted = [&r, held](u64 a) {
            return held && *held != CoopLiftPlayer::held::kNoId &&
                   r.Get<u32>(a + CoopLiftPlayer::held::kActorId) == held;
        };
        CoopRoguePropGame::Out out = CoopRoguePropGame::TheProps().Step(w);
        for (const std::string& line : out.lines) {
            LOG_INFO(Core, "coop: {}", line);
        }
        for (std::string& notice : out.notices) {
            CoopHook::LocalNotice(std::move(notice));
        }
        for (const auto& s : out.share) {
            sync_.ShareProp(s.address, s.actor, s.kind);
        }
        if (session) {
            sync_.SetPropsStruck(out.struck, out.fell);
        }
        std::vector<CoopSpawn::Doomed> doomed;
        for (const u64 a : out.doomed) {
            doomed.push_back({a, r.Get<u64>(a).value_or(0), 0});
        }
        if (!doomed.empty()) {
            CoopSpawn::TheDirector().SetDoomed(std::move(doomed));
        }
        for (const auto& p : out.asks) {
            CoopSpawn::Copy c;
            c.key = kRoguePropKey | p.key;
            c.actor = p.actor;
            c.position = {p.at[0], p.at[1], p.at[2]};
            c.act = p.bound ? CoopSpawn::Act::release : CoopSpawn::Act::show;
            c.place = false;  // it stands, falls and is carried by the game's own physics
            c.remakes = 0;
            c.real = true;
            c.prop = true;
            list.push_back(std::move(c));
        }
        // Our own pickups are never told to the others (published before the director is asked for a new one).
        std::vector<CoopDrops::LocalPickup> pickups;
        for (CoopRogueProp::Prop& p : CoopRoguePropGame::TheProps().LocalPickups()) {
            pickups.push_back({p.address, std::move(p.actor), {p.at[0], p.at[1], p.at[2]}});
        }
        CoopDrops::SetLocalPickups(std::move(pickups));
        RoguePropFlames(system, out.lit, now);
    }
    // The run's torches burn by the game's own ignite (coop_torch_flame.h), apart from the switch share's held ones: that
    // list is the session's and is given anew each walk.
    void RoguePropFlames(Core::System&, const std::vector<u64>& lit, u64 now) {
        static CoopTorchFlame::Flame flame;
        static constexpr CoopRoomObjects::SwitchPlug kLine{"", CoopRogueProp::kTorch, {}, "Burning"};
        if (!rogue_prop_flame_) {
            if (lit.empty()) {
                return;  // (no torch lit yet this game: no caller of ours)
            }
            rogue_prop_flame_ = true;
            static const bool registered = [] {
                CoopSvc::AddCaller(CoopCallerOrders::kRoguePropFlame,
                                   [](CoopPuppet::Guest& guest, bool after_call, std::uint64_t result,
                                      std::uint64_t now_ms) { return flame.Step(guest, after_call, result, now_ms); });
                return true;
            }();
            (void)registered;
        }
        std::vector<CoopTorchFlame::Torch> held;
        for (const u64 a : lit) {
            held.push_back({a, &kLine});
        }
        flame.Want(held, main_, now);
        flame.TakeNotes();  // (its lines are the switch share's; the prop's own say lit and out)
    }
    void RogueKill(const CoopRogueDirector::Kill& kill) {
        CoopRogueDirector::PostKill(kill);
        const CoopRogueWaves::KindRow* row = CoopRogueWaves::RowAt(kill.kind);
        LOG_INFO(Core, "coop: rogue: kill {} wave {} xp {} (kills {})", row != nullptr ? row->actor : "?",
                 kill.wave, kill.xp, rogue_run_.Kills());
    }
    // The made list's word on the run's entries. Solo counts a death from our walk (life 0); a session counts the
    // rogue ids' deaths from the sync instead (PlanRogue), so no death counts twice.
    void RogueRunEvents(bool session) {
        using Ev = CoopRogueSpawn::Spawner::RunEvent;
        for (const Ev& e : rogue_.TakeRunEvents()) {
            switch (e.kind) {
            case Ev::Kind::bound:
                rogue_run_.Bound(e.tag);
                break;
            case Ev::Kind::given_up:
                rogue_run_.GaveUp(e.tag);
                break;
            case Ev::Kind::died:
                if (!session) {
                    if (const auto kill = rogue_run_.Died(e.tag)) {
                        RogueKill(*kill);
                        const auto at = rogue_at_.find(e.address);
                        RogueEliteDeath(*kill, at == rogue_at_.end() ? std::nullopt : std::optional(at->second), e.tag);
                    }
                }
                break;
            case Ev::Kind::lost:
                // (left our walk alive: no kill.) Field arena F2 ("gone"): in a circle arena the game deleted a far
                // one of ours itself: recycle = the re-queue only. build-trial-spots-0144 fix 4 (R1): in a sealed
                // room too (the game sank it), at most kRogueLostMost times an entry, then dropped with its line.
                if (const bool circle = CoopRogueArena::RowOf(CoopRogueDirector::Current().arena).Circle();
                    rogue_run_.Recycle(e.tag, circle ? 0u : kRogueLostMost)) {
                    LOG_INFO(Core, "coop: rogue: recycle: ours left our walk alive (deleted by the game): back in "
                                   "front of our share (recycled {})",
                             rogue_run_.Recycled());
                }
                break;
            }
        }
        RogueSay(rogue_run_.TakeLines());
    }
    // Solo: the run's enemies scale by their own wave's percents in the Life step (Kind::rogue_enemy, design 4.1),
    // our Link's Life takes their hits at it. The session's walk marks its own; this table is ours alone in solo,
    // emptied when the run ends or the scene changes.
    void RogueKinds(Reader& r, const std::string& scene, u64 link) {
        CoopDifficulty::Kinds& kinds = CoopDifficulty::TheKinds();
        if (!rogue_run_.Running() || scene != rogue_kinds_scene_) {
            if (rogue_kinds_marked_) {
                kinds.Clear();
                rogue_kinds_marked_ = false;
            }
            rogue_kinds_scene_ = scene;
            if (!rogue_run_.Running()) {
                return;
            }
        }
        const auto life_of = [&](u64 actor) -> std::optional<u64> {
            const auto table = r.Ptr(actor + kActorComponents);
            return table ? r.Ptr(*table + kComponentLife) : std::nullopt;
        };
        if (link != 0) {
            if (const auto component = life_of(link)) {
                kinds.Mark(*component, CoopDifficulty::Kind::our_link_life);
            }
        }
        for (const auto& [address, tag] : rogue_.RunBound()) {
            const auto wave = rogue_run_.WaveOf(tag);
            if (!wave) {
                continue;
            }
            // P2: an elite's percents are its wave's x 3 life, x 1.5 damage (coop_rogue_elite.h).
            const auto percents = CoopRogueElite::PercentsOf(*wave, rogue_run_.EliteOf(tag));
            const u64 pct = CoopDifficulty::RoguePercents(percents.life, percents.damage);
            kinds.Mark(address, CoopDifficulty::Kind::rogue_enemy, pct);
            if (const auto component = life_of(address)) {
                kinds.Mark(*component, CoopDifficulty::Kind::rogue_enemy_life, pct);
            }
        }
        kinds.Sweep();
        rogue_kinds_marked_ = true;
    }
    // design-rogue-field-arena F0 (measure only; coop_rogue_spawn.h): in a Hyrule Field scene the field line (F1),
    // the far check (F2); in any scene "/trial here"'s one pull-back move (F7). Nothing changes play.
    void RogueField(Core::System& system, Reader& r, const std::string& scene, const RogueWalk& walk,
                    std::string_view player, u64 now, bool session) {
        if (scene != rogue_field_scene_) {
            rogue_field_scene_ = scene;
            rogue_field_.Reset();
            rogue_far_.Reset();
            rogue_in_.Reset();
        }
        const std::optional<CoopRogueSpawn::Point> link =
            walk.link ? std::optional<CoopRogueSpawn::Point>(walk.link->at) : std::nullopt;
        if (TheRoguePullAsk().exchange(false)) {
            // F7: the pull-back's place move (the one the edge rule will use), onto a floor point our Link stood on.
            const auto to = link ? CoopRogueSpawn::PullCheck::Target(rogue_spots_, *link) : std::nullopt;
            if (!link) {
                LOG_INFO(Core, "coop: rogue: edge pull-back {} failed (our Link not read)", player);
            } else if (!to) {
                LOG_INFO(Core, "coop: rogue: edge pull-back {} failed (no learned point yet: walk a few steps)",
                         player);
            } else if (main_ == 0 ||
                       !CoopBoss::MoveLink(system, main_, CoopBoss::Vec{(*to)[0], (*to)[1], (*to)[2]})) {
                LOG_INFO(Core,
                         "coop: rogue: edge pull-back {} failed (the place move was not asked: LICHII_COOP_BOSS=0?)",
                         player);
            } else {
                rogue_pull_.Asked(*to, now);
                LOG_INFO(Core,
                         "coop: rogue: edge pull-back: place move asked to {:.1f} {:.1f} {:.1f} ({} learned points)",
                         (*to)[0], (*to)[1], (*to)[2], rogue_spots_.Learned());
            }
        }
        if (const auto line = rogue_pull_.Step(link, now, player)) {
            LOG_INFO(Core, "coop: {}", *line);
        }
        if (!CoopRogueSpawn::IsFieldScene(scene)) {
            return;
        }
        if (!rogue_field_said_) {
            rogue_field_said_ = true;
            // (F0 guess, design left it open: D is counted here, not read from the server)
            LOG_INFO(Core, "coop: rogue: field lines on in {}: samples/s = our OBJECT_SAMPLEs sent, dropped = those "
                           "over the server's {:.0f} a second (our count, not the server's)",
                     scene, CoopRogueSpawn::kServerSamplesPerS);
        }
        if (const auto line = rogue_field_.Step(now, rogue_.Live(now), rogue_frames_, sync_.SamplesSent())) {
            LOG_INFO(Core, "coop: {}", *line);
        }
        // F6 (receive side): what this game takes from every owner, a guest's line as much as the host's.
        if (session) {
            if (const auto line = rogue_in_.Step(now, sync_.SamplesIn(), sync_.RogueSamplesIn())) {
                LOG_INFO(Core, "coop: {}", *line);
            }
        }
        if (link && rogue_far_.Due(*link, now)) {
            std::map<u64, u32> states;
            for (const auto& m : rogue_.All()) {
                if (!m.gone && m.address != 0) {
                    if (const auto state = r.Get<u32>(m.address + kActorState)) {
                        states[m.address] = *state;
                    }
                }
            }
            const auto counts = CoopRogueSpawn::CountFar(rogue_.All(), states, kStateAsleep);
            LOG_INFO(Core, "coop: {}", CoopRogueSpawn::FarLine(counts));
        }
    }
    // In a session: the share walk's enemies; each one bound becomes a made id of ours (Sync::ShareMade).
    void PlanRogue(Core::System& system, Reader& r, const std::string& scene, u8 self, const std::vector<Seen>& seen,
                   std::vector<CoopSpawn::Copy>& enemies) {
        // field arena F1: our rolls' made ids are rogue ids (Sync::IsRogue) only while a run is on; set before the
        // return below so a run's end clears it (story play's rolls stay story rolls).
        const CoopRogueDirector::RunView run = CoopRogueDirector::Current();
        sync_.SetRogueRun(run.on, run.arena);
        if (!RogueOn()) {
            RogueBossIdle();
            return;
        }
        RogueWalk walk;
        walk.actors = rogue_actors_;
        for (const Seen& s : seen) {
            if (!CoopDifficulty::IsEnemy(s.name, false)) {
                continue;
            }
            if (rogue_.Ours(s.address) || sync_.IsRogueAt(s.address) || rogue_boss_watch_.Tracks(s.address)) {
                const u8 owner = sync_.OwnerAt(s.address);
                RogueBossSeen(r, walk, s.address, s.name, s.life && s.life->life <= 0, owner != 0 && owner != self);
            }
            if (!rogue_.Ours(s.address) && !(s.life && s.life->life <= 0) &&
                (sync_.IsRogueAt(s.address) || CoopRogueArena::RollIsRogue(run.on, run.arena, s.name)) &&
                r.Get<u32>(s.address + kActorState).value_or(kStateAlive) != kStateAsleep) {
                ++walk.others_awake;  // (F2: another owner's run enemy or a roll; deaths by TakeRogueDeaths below)
            }
            if (!rogue_.Holding(s.address) &&
                (sync_.IsRogueAt(s.address) || CoopRogueArena::RollIsRogue(run.on, run.arena, s.name))) {
                walk.others_joints += CoopJoints::JointCost(s.name);
            }
            // fix-trial-p2-kills-count-0144: a run enemy of ours whose death the sync said (another owner killed it,
            // or a hand-over gave it at life 0) is dead here too, whatever our game's life read: died, never 'lost'
            // (a lost one is re-queued: the kill came back as a new enemy).
            if ((s.life && s.life->life <= 0) || sync_.RogueDeathSaidAt(s.address)) {
                if (rogue_.Ours(s.address)) {
                    walk.dead.insert(s.address);
                }
                continue;
            }
            walk.enemies.push_back({s.position[0], s.position[1], s.position[2]});
            walk.enemy_ids.push_back(s.address);
            RogueFloor(walk, s.address, s.name, walk.enemies.back(),
                       CoopRogueArena::RollIsRogue(run.on, run.arena, s.name) && !rogue_.Ours(s.address));
        }
        RogueLink(r, scene, rogue_link_, rogue_link_here_, walk);
        const auto made = RogueStep(system, r, scene, walk, "player " + std::to_string(self), enemies, true);
        if (!made.empty()) {
            std::map<u64, u64> tags;  // (a run's: address to its entry; the dev command's have none)
            for (const auto& [address, tag] : rogue_.RunBound()) {
                tags.emplace(address, tag);
            }
            for (const auto& [address, name] : made) {
                const auto tag = tags.find(address);
                sync_.ShareMade(address, name, tag != tags.end() && rogue_run_.EliteOf(tag->second));
            }
        }
        // P1: in a session the host counts each rogue id's death once, ours or another owner's (Sync's deaths).
        // (F2: a guest's director runs for its share in a circle arena; only the run's owner counts the kills.)
        for (const Sync::RogueDeath& d : sync_.TakeRogueDeaths()) {
            const auto index = CoopRogueWaves::IndexOf(d.name);  // (design-rogue-bosses B1: a boss too)
            if (!rogue_run_.Running() || !run.owner || !index) {
                continue;
            }
            const std::uint8_t kind = *index;
            const u64 key = (u64{d.id.maker} << 48) ^ d.id.value;
            if (const auto kill = rogue_run_.DiedKey(key, kind, d.Elite(), rogue_run_.Wave())) {
                RogueKill(*kill);
                RogueEliteDeath(*kill, CoopRogueProp::Point{d.at[0], d.at[1], d.at[2]}, key);
            }
        }
    }
    // Solo, a run on (rca-trial-no-enemies-0144): our Link's actor and life as the session's walk notes them (Collect,
    // GivePvp's first lines; no PvP here), for the one-life rule: OurLinkActor, OurLife, OurLinkLife, GiveDbno.
    void RogueOurLink(Core::System& system, Reader& r, u64 link, bool adult) {
        memory_ = &system.ApplicationMemory();
        TheBossMain().store(main_);  // (the body's caller reads main there)
        const u64 now = SteadyNowMs();
        TheLinkActor().store(link);
        TheLinkActorAt().Set(now);
        const auto value = LifeValue(r, link);
        if (!value) {
            return;
        }
        const s32 life = r.Get<s32>(value->first + 8).value_or(-1);
        const s32 max = r.Get<s32>(value->second + 8).value_or(-1);
        if (life >= 0 && max > 0) {
            TheLife().life.store(life);
            TheLife().max.store(max);
            TheLife().at_us.Set(CoopEvery::NowUs());
        }
        TheLinkLife().store(life);
        TheLinkLifeAt().Set(now);
        GiveDbno(r, link, value->first + 8, life, adult);
    }
    // Solo after a session (coop_hook.cpp): our Link's actor and life only, until co-op's last state is off him.
    u64 solo_link_ms_ = 0;

public:
    void SoloLink(Core::System& system) {
        const u64 now = SteadyNowMs();
        if (now - solo_link_ms_ < kRogueWalkMs || !Ready(system)) {
            return;
        }
        solo_link_ms_ = now;
        Reader r(system.ApplicationMemory());
        std::vector<u64> actors;
        if (!List(r, actors)) {
            return;
        }
        for (const u64 a : actors) {
            const std::string name = r.Name(a);
            if (name == "Player_Child" || name == "Player_Adult") {
                RogueOurLink(system, r, a, name == "Player_Adult");
                return;
            }
        }
    }

private:
    // Solo (no session: Share's early return): our own walk every kRogueWalkMs, the director's enemy list ours alone.
    static constexpr u64 kRogueWalkMs = 100;
    static constexpr unsigned kRogueLostMost = 2;  // build-trial-spots-0144 fix 4: a sealed room's lost entry, asked again
    // fix-teleport-always-busy-0152: the scene has no name (a load): no walk runs then, so whether our Link goes in it or
    // stands through it is seen here.
    void LinkHomeNameless(Core::System& system) {
        const u64 now = SteadyNowMs();
        if (now - link_home_ms_ < kRogueWalkMs || !Ready(system)) {
            return;
        }
        link_home_ms_ = now;
        Reader r(system.ApplicationMemory());
        std::vector<u64> actors;
        if (!List(r, actors)) {
            return;
        }
        link_home_.Look(now * 1000);
        for (const u64 a : actors) {
            if (const std::string name = r.Name(a); name == "Player_Child" || name == "Player_Adult") {
                link_home_.Here("", a, r.Get<u32>(a + CoopNativeGuard::kActorId).value_or(0));
            }
        }
    }
    void RogueSolo(Core::System& system, const std::optional<std::string>& scene) {
        const u64 now = SteadyNowMs();
        if (!scene || scene->empty() || now - rogue_walk_ms_ < kRogueWalkMs || !Ready(system)) {
            return;
        }
        rogue_walk_ms_ = now;
        Reader r(system.ApplicationMemory());
        RogueWalk walk;
        if (!List(r, walk.actors)) {
            return;
        }
        link_home_.Look(now * 1000);
        const CoopRogueDirector::RunView run = CoopRogueDirector::Current();
        u64 link = 0;
        bool here = false;
        std::unordered_map<u64, std::pair<ActorStamp, std::string>> names;
        for (const u64 a : walk.actors) {
            const u64 name_at = r.Ptr(a + kActorName).value_or(0);
            const ActorStamp stamp{name_at, name_at ? r.Get<u64>(name_at).value_or(0) : 0,
                                   r.Ptr(a + kActorPlacement).value_or(0)};
            std::string name;
            if (const auto it = rogue_names_.find(a); it != rogue_names_.end() && it->second.first == stamp) {
                name = std::move(it->second.second);
            } else {
                name = r.Name(a);
            }
            if (name == "Player_Child" || name == "Player_Adult") {
                link = a;
                here = link_home_.Here(*scene, a, r.Get<u32>(a + CoopNativeGuard::kActorId).value_or(0));
            } else if (CoopDifficulty::IsEnemy(name, false)) {
                const auto at = r.Get<std::array<float, 3>>(a + kActorPosition);
                const auto value = LifeValue(r, a);
                const auto life = value ? r.Get<s32>(value->first + 8) : std::nullopt;
                const bool roll = CoopRogueArena::RollIsRogue(run.on, run.arena, name) && !rogue_.Ours(a);
                if (roll && !rogue_.Holding(a)) {
                    walk.others_joints += CoopJoints::JointCost(name);
                }
                if (rogue_.Ours(a) || rogue_boss_watch_.Tracks(a)) {
                    RogueBossSeen(r, walk, a, name, life && *life <= 0, false);  // design-rogue-bosses B0 (solo)
                }
                if (life && *life <= 0) {
                    if (rogue_.Ours(a)) {
                        walk.dead.insert(a);
                    } else if (roll) {
                        RogueRollDied(a, name);
                    }
                } else if (at) {
                    walk.enemies.push_back({(*at)[0], (*at)[1], (*at)[2]});
                    walk.enemy_ids.push_back(a);
                    RogueFloor(walk, a, name, walk.enemies.back(), roll);  // (build-trial-spots-0144 fix 2)
                    walk.others_awake +=
                        roll && r.Get<u32>(a + kActorState).value_or(kStateAlive) != kStateAsleep ? 1 : 0;
                }
            }
            names.emplace(a, std::make_pair(stamp, std::move(name)));
        }
        rogue_names_ = std::move(names);
        std::erase_if(rogue_roll_dead_, [&](u64 a) { return !rogue_names_.contains(a); });  // (left the walk)
        if (run.on && link != 0) {
            RogueOurLink(system, r, link, rogue_names_.at(link).second == "Player_Adult");
        }
        RogueLink(r, *scene, link, here, walk);
        std::vector<CoopSpawn::Copy> enemies;
        RogueStep(system, r, *scene, walk, "solo", enemies, false);
        RogueKinds(r, *scene, link);
        if (!enemies.empty() || rogue_listed_) {
            rogue_listed_ = !enemies.empty();
            CoopSpawn::TheDirector().SetEnemies(main_, std::move(enemies));
        }
    }

    // Test only ("drop NAME METRES", row 178): the nearest boss of that name that we own goes METRES straight down,
    // placed like a copy (one set-matrix write); our fall guard (CoopBossNative::Table::Fall) then puts it back.
    void TestDrops(Reader& r, std::vector<PoseWrite>& poses) {
        std::vector<std::pair<std::string, float>> drops;
        {
            std::lock_guard lock(KeyRefundMutex());
            drops.swap(TestDropQueue());
        }
        for (const auto& [name, metres] : drops) {
            const std::uint8_t self = sync_.Self();
            u64 best = 0;
            float best_m = 0.0f;
            coop::protocol::Vec3 at{};
            for (const auto& [address, entry] : names_) {
                if (entry.first != name || !IsBoss(entry.first) || self == 0 || sync_.OwnerOf(address) != self) {
                    continue;
                }
                coop::protocol::Vec3 p{};
                for (std::size_t i = 0; i < 3; ++i) {
                    p[i] = r.Get<float>(address + kActorPosition + 4 * i).value_or(0.0f);
                }
                const float m = player_ ? Apart(*player_, p) : 0.0f;
                if (best == 0 || m < best_m) {
                    best = address;
                    best_m = m;
                    at = p;
                }
            }
            if (best == 0) {
                LOG_INFO(Core, "coop: test drop {} {:.0f}: no boss of ours by that name here (a copy, or none)", name,
                         metres);
                continue;
            }
            PoseWrite w;
            w.address = best;
            w.position = at;
            w.position[1] -= metres;
            poses.push_back(w);
            LOG_INFO(Core, "coop: test drop {} {:#x} from {:.2f} {:.2f} {:.2f} by {:.0f} m ({:.1f} m from Link)", name,
                     best, at[0], at[1], at[2], metres, best_m);
        }
    }

    // The test script's kill / hit / stun asked with no co-op session: nothing can do them, so say it and drop them
    // (kept, they would land in a later session).
    static void DropTestKills() {
        std::vector<TestStrike> strikes;
        {
            std::lock_guard lock(KeyRefundMutex());
            strikes.swap(TestKillQueue());
        }
        if (!strikes.empty()) {
            LOG_INFO(Core, "coop: test hit/kill: no co-op session");
        }
    }

    void TestKills(Reader& r, const std::vector<Seen>& seen, std::vector<LifeWrite>& writes, std::uint8_t self) {
        std::vector<TestStrike> strikes;
        {
            std::lock_guard lock(KeyRefundMutex());
            strikes.swap(TestKillQueue());
        }
        for (const TestStrike& strike : strikes) {
            const std::string& name = strike.name;
            if (strike.amount < 0) {
                LOG_INFO(Core, "coop: test stun {}: {}", name,
                         sync_.TestStun(name, player_, self) ? "said" : "not a copy (none here, or ours)");
                continue;
            }
            // The walk's own list, not the snapshot the bridge shows: a strike with an id lands on that actor or on
            // none (CoopStrike::PickTarget), and what happened is kept for the bridge's `state.strike`.
            std::vector<CoopStrike::Candidate> candidates;
            candidates.reserve(seen.size());
            for (const Seen& s : seen) {
                CoopStrike::Candidate c;
                c.address = s.address;
                c.name = s.name;
                if (s.life) {
                    c.life = s.life->life;
                }
                if (player_) {
                    const float dx = s.position[0] - (*player_)[0];
                    const float dy = s.position[1] - (*player_)[1];
                    const float dz = s.position[2] - (*player_)[2];
                    c.metres = std::sqrt(dx * dx + dy * dy + dz * dz);
                }
                candidates.push_back(c);
            }
            // What the world list shows (names_, set by this walk's Collect) but the walk does not share is told apart
            // from an actor that is gone.
            std::vector<CoopStrike::Listed> listed;
            if (strike.id != 0) {
                if (const auto at = names_.find(strike.id); at != names_.end()) {
                    listed.push_back({strike.id, at->second.first});
                }
            }
            const CoopStrike::Pick pick = CoopStrike::PickTarget(candidates, name, strike.id, listed);
            if (pick.result != CoopStrike::kDone && strike.amount == 0 && KillOwnMob(strike, writes)) {
                continue;
            }
            // A real hit is a player's sword or arrow: refused while neither could hit that boss (kit only).
            std::string why;
            if (pick.result == CoopStrike::kDone && strike.real && strike.amount > 0) {
                const Seen& s = seen[pick.index];
                if (CoopObjects::IsBossOrPart(s.name)) {
                    const std::string_view move =
                        s.animation ? CoopObjects::AnimationBase(s.animation->name) : std::string_view();
                    why = CoopStrike::OutOfReachWhy(s.name, move, ReadHitGuard(r, s.address).TakesNoHit());
                }
            }
            if (strike.seq != 0) {
                CoopStrike::TheBook().Record(
                    {strike.seq,
                     why.empty() ? std::string(pick.result) : fmt::format("{}: {}", CoopStrike::kOutOfReach, why), name,
                     strike.id});
            }
            if (!why.empty()) {
                LOG_INFO(Core, "coop: test hit {} {:#x}: refused, {}: {}", name, seen[pick.index].address,
                         CoopStrike::kOutOfReach, why);
                continue;
            }
            if (pick.result != CoopStrike::kDone) {
                LOG_INFO(Core, "coop: test {} {}{}: {}", strike.amount > 0 ? "hit" : "kill",
                         strike.id ? fmt::format("{} ", strike.id) : std::string(), name,
                         pick.result == CoopStrike::kGone       ? "gone (no such actor with that name)"
                         : pick.result == CoopStrike::kNotShared ? "not shared (it is here, co-op does not share it)"
                                                                 : "none here with a life");
                continue;
            }
            const Seen* best = &seen[pick.index];
            const float best_m = candidates[pick.index].metres;
            if (strike.amount > 0 && strike.real) {
                // A hit record through the game's damage step (the Mover's replay, kHitTemplate's sword kind), so
                // the boss's own damage reaction runs (Phantom Ganon's phase change). No attacker named
                // (Hit::attacker); its fall is marked as our own hit, as below.
                Mover::Hit h;
                h.actor = best->address;
                h.attacker = 0;
                h.amount = std::min(strike.amount, best->life->life);
                h.at = best->position;
                h.from = player_.value_or(best->position);
                TheMover().AddHit(h);
                sync_.TestOwnHit(best->address, share_now_us_);
                LOG_INFO(Core, "coop: test hit {} {} {:#x} ({:.1f} m, life {}): replayed as a hit record", name,
                         h.amount, best->address, best_m, best->life->life);
                continue;
            }
            if (strike.amount > 0) {
                // A partial hit: through the game's own Life step, never past its stops (no test_kill).
                LifeWrite w;
                w.address = best->address;
                w.hurt = std::min(strike.amount, best->life->life);
                w.life = best->life->life - w.hurt;
                w.from = player_;
                w.direct = true;
                writes.push_back(w);
                // (given straight to the Life step, no hit id moves: its fall is marked as our game's own hit)
                sync_.TestOwnHit(best->address, share_now_us_);
                LOG_INFO(Core, "coop: test hit {} {} {:#x} ({:.1f} m, life {}): hit", name, w.hurt, best->address,
                         best_m, best->life->life);
                continue;
            }
            LifeWrite w;
            w.address = best->address;
            w.life = 0;
            w.hurt = std::max<std::int32_t>(best->life->life, 1);
            w.from = player_;
            w.direct = true;
            w.test_kill = true;
            writes.push_back(w);
            // (a killing hit on a boss copy as a real one: its Life step holds the copy at 1, the last life is the
            // owner's to judge; given straight to the step, so no hit id and no Held event come for it)
            sync_.TestHeldKill(best->address, share_now_us_);
            LOG_INFO(Core, "coop: test kill {} {:#x} at {:.2f} {:.2f} {:.2f} ({:.1f} m, life {}): hit",
                     name, best->address, best->position[0], best->position[1], best->position[2],
                     best_m, best->life->life);
        }
    }

    // A test kill the shared list could not land, on this game's own mobs (a Not shared Gold Skulltula): written
    // straight to its Life, in this game only; its death and token are this game's own (nothing is sent).
    bool KillOwnMob(const TestStrike& strike, std::vector<LifeWrite>& writes) {
        std::vector<CoopStrike::Candidate> mobs;
        for (const OwnMob& m : own_mobs_) {
            CoopStrike::Candidate c;
            c.address = m.address;
            c.name = m.name;
            c.life = m.life;
            if (player_) {
                const float dx = m.position[0] - (*player_)[0];
                const float dy = m.position[1] - (*player_)[1];
                const float dz = m.position[2] - (*player_)[2];
                c.metres = std::sqrt(dx * dx + dy * dy + dz * dz);
            }
            mobs.push_back(c);
        }
        const CoopStrike::Pick pick = CoopStrike::PickTarget(mobs, strike.name, strike.id);
        if (pick.result != CoopStrike::kDone) return false;
        if (strike.seq != 0) {
            CoopStrike::TheBook().Record({strike.seq, std::string(pick.result), strike.name, strike.id});
        }
        const OwnMob& m = own_mobs_[pick.index];
        LifeWrite w;
        w.address = m.address;
        w.life = 0;
        w.hurt = std::max<std::int32_t>(*m.life, 1);
        w.from = player_;
        w.direct = true;
        w.test_kill = true;
        writes.push_back(w);
        LOG_INFO(Core, "coop: test kill {} {:#x} at {:.2f} {:.2f} {:.2f} ({:.1f} m, life {}): hit, this game's own "
                       "(not shared)", m.name, m.address, m.position[0], m.position[1], m.position[2],
                 mobs[pick.index].metres, *m.life);
        return true;
    }

    void WriteLife(Core::Memory::Memory& memory, Reader& r, const LifeWrite& w) {
        const auto value = LifeValue(r, w.address);
        if (!value || !memory.IsValidVirtualAddressRange(value->first + 8, 4)) {
            return;
        }
        const s32 old = r.Get<s32>(value->first + 8).value_or(-1);
        // Report 200: another player's kill of our copy of their encounter (the Gerudo jail guard's death runs our
        // game's own defeat event, which warps our Link to the cell): never given, the copy goes without a death
        // (CoopObjects::CopyGoesWithoutDeath).
        const bool lethal = !w.heal && !w.test_kill && (w.life <= 0 || (w.hurt > 0 && old >= 0 && w.hurt >= old));
        if (lethal && sync_.GoesWithoutDeath(w.address, share_now_us_)) {
            return;
        }
        // An enemy (a boss too, or an actor we cannot name) is never written (the owner's native rule): its life
        // changes only through its game's own damage step (the replayed hit) or its own Life step (patch 0007);
        // else the change is lost. RouteLife decides (objects_test); this reads the game for it and acts.
        u64 player = 0;
        for (const auto& [a, known] : names_) {
            if (known.first == "Player_Child" || known.first == "Player_Adult") {
                player = a;
                break;
            }
        }
        LifeAsk ask;
        ask.native = w.direct || NativeOnly(w.address);
        ask.direct = w.direct;
        ask.replay_on = replay_;
        ask.has_player = player != 0;
        ask.hurt = w.hurt;
        ask.again = w.again;
        ask.life = w.life;
        ask.old = old;
        ask.heal = w.heal;
        ask.stun = w.stun;  // design-enemy-sync phase 4: a stun replayed with no life (Sync::ReplayStuns)
        // Row 178: another player's hit on our boss while it is in a move its own game takes no hit in.
        // Its own game says whether it takes a hit now (HitGuard): for every boss, no move list.
        CoopBossNative::HitGuard guard;
        bool through_guard = false;
        // B-OPEN: LICHII_COOP_BOSS_LATE_OPEN=0: off (row 178's hold as before).
        static const bool late_open_off = [] {
            const char* v = std::getenv("LICHII_COOP_BOSS_LATE_OPEN");
            return v != nullptr && std::string_view(v) == "0";
        }();
        if (w.hurt > 0 && !w.direct && w.hitter != 0) {
            guard = ReadHitGuard(r, w.address);
            ask.out_of_reach = CoopBossNative::TheTable().OutOfReach(w.address, guard);
            // B-OPEN: a short weak point. The hitter's copy showed our boss open (it took the hit there), and ours
            // was open that late: the hit is replayed through its invincibility (Hit::through_guard), not life only.
            if (ask.out_of_reach && !late_open_off && sync_.OpenLately(w.address, w.hitter, share_now_us_)) {
                ask.out_of_reach = false;
                through_guard = true;
                if (static std::atomic<int> said{0}; said.fetch_add(1) < 40) {
                    LOG_INFO(Core, "coop: objects: P{}'s hit on our boss {:#x} '{}': closed now, open {} ms ago or "
                                   "less (B-OPEN): replayed through its invincibility",
                             w.hitter, w.address, NameOf(w.address),
                             CoopObjects::Sync::OpenWindowUs(w.hitter) / 1000);
                }
            }
            if (const auto move = CoopBossNative::TheTable().OurBossMove(w.address)) {
                LOG_INFO(Core, "coop: objects: P{}'s hit on our boss {:#x} '{}' in '{}': its game {} (row 178: "
                               "invincible {}/{}, flags {:#x}, no-hit bodies {}/{}{})",
                         w.hitter, w.address, NameOf(w.address), *move,
                         guard.TakesNoHit() ? "takes no hit now" : "takes it",
                         guard.invincible_names, guard.invincible_other, guard.life_flags, guard.no_hit_bodies,
                         guard.bodies, guard.read ? "" : ", unread");
            }
        } else if (w.stun && w.hurt == 0 && !w.direct && w.hitter != 0) {
            // B-OPEN, a stun with no life (Gohma's eye): the game skips its record while the boss takes no hit, so a
            // stun their copy took while ours was open goes in through the invincibility too.
            // (a stun is replayed kStunReplayUs after its DAMAGE came: the look back is that much longer)
            // (a judged shot did not wait: design-boss-weak-points-0153)
            // (the end of a hook's pull: the hooker's copy, guarded as ours is, took it: fix-boss-core-hookshot-0152)
            if (w.drawn || (!late_open_off && sync_.OpenLately(w.address, w.hitter, share_now_us_,
                                                               w.judged ? 0 : CoopObjects::Sync::kStunReplayUs))) {
                guard = ReadHitGuard(r, w.address);  // only a boss keeps a guard history: no read for the rest
                through_guard = guard.read && guard.TakesNoHit();
            }
        }
        // Bongo Bongo's small hands: one that holds a player takes no hit in the game; a friend's hit frees them.
        if (w.hurt > 0 && !w.direct &&
            (w.through || (w.hitter != 0 && hands_fight_ && guard.read && guard.TakesNoHit() &&
                           NameOf(w.address) == CoopBongoHands::kHand))) {
            ask.out_of_reach = false;
            through_guard = true;
        }
        // A friend's hit on the one that holds our Link (coop_friend_frees.h) frees him, also where the game lets it take
        // no hit while it holds him.
        if (w.hurt > 0 && !w.direct && w.hitter != 0 && CoopFriendFrees::TheRescue().Grabs(w.address)) {
            if (guard.read && guard.TakesNoHit()) {
                ask.out_of_reach = false;
                through_guard = true;
            }
            CoopFriendFrees::TheRescue().Hit(w.address, SteadyNowMs());
        }
        std::optional<u64> life;
#ifdef COOP_HOOKSHOT
        // Hookshot with patch 0007: the hit (or the life the owner says this
        // copy has lost) goes in through the game's own Life step on its own
        // thread (CoopActorEvents::LifeTable), so the game clamps it, reacts
        // and runs its own death. A change still waiting from an earlier give
        // (the actor's step did not run: asleep, paused) is taken back: an
        // enemy's goes in again with the new one (RouteLife), anything else's
        // life is written directly, so nothing is dealt twice.
        // The damage field is left alone then: the step reads it into the
        // sum it tells us, and it would come back as a hit of this game's.
        auto& steps = CoopActorEvents::TheLifeTable();
        ask.step_seen = CoopActorEvents::LifeStepSeen().load(std::memory_order_relaxed);
        if (ask.step_seen) {
            const auto table = r.Ptr(w.address + kActorComponents);
            life = table ? r.Ptr(*table + kComponentLife) : std::nullopt;
            ask.has_component = life.has_value();
            if (life) {
                ask.replay_seen = w.replay_over || ReplaySeen(r, *life);
                // fix-copy-asleep-hit-doubled-0144: a change kept for its Life step waits (its steps do not run).
                ask.kept = std::any_of(life_given_.begin(), life_given_.end(), [&](const LifeGiven& g) {
                    return g.component == *life && g.address == w.address && g.kept;
                });
            }
        }
        const bool steppable = life.has_value() && TakesStaleBack(ask);
        if (steppable) {
            ask.stale = steps.Take(*life);
        }
#endif
        const LifeRouted routed = RouteLife(ask);
        if (static std::atomic<int> said_why{0};
            w.hurt > 0 && routed.route != LifeRoute::replay && said_why.fetch_add(1) < 40) {
            // Row 172 (run 053413): another player's hit not replayed loses the game's kill consequences.
            LOG_INFO(Core, "coop: objects: share life {:#x} '{}': P{}'s hit not replayed (route {}): replay {}, "
                           "player {:#x} (our Link {:#x}, {} names), direct {}, out of reach {}",
                     w.address, NameOf(w.address), w.hitter, static_cast<int>(routed.route), replay_, player,
                     our_link_, names_.size(), w.direct, ask.out_of_reach);
        }
        switch (routed.route) {
        case LifeRoute::replay: {
            Mover::Hit h;
            h.actor = w.address;
            // Row 177: the hitter's puppet, so the game's battle AI turns on the player who hit (else our Link).
            // A killing blow and every boss (row 178) get no puppet (ReplayAttacker gives our Link: no attacker named).
            // replay-handle-0122: the game names the puppet by its own handle (CoopHitReplay::AttackerHandle); where
            // our Link stands in, no attacker is named (Hit::attacker: never our Link, as the game always took it).
            const u64 stand_in = CoopHitReplay::ReplayAttacker(
                player, w.hitter, CoopPuppet::TheDirector().LiveSeenActor(w.hitter),
                CoopDbno::Body::TheCrawl().PuppetUnseen(w.hitter), CoopHitReplay::LethalHit(old, w.hurt, w.life),
                CoopBossNative::TheTable().KeepsLinkAsAttacker(w.address));
            h.attacker = stand_in == player ? 0 : stand_in;
            if (h.attacker != 0) {
                CoopBossAim::TheWokenBy().Hit(w.address, w.hitter, CoopEvery::NowUs());  // (NEXT2-274 case 2)
            }
            if (static std::atomic<int> said_kill{0};
                stand_in == player && w.hitter != 0 && CoopHitReplay::LethalHit(old, w.hurt, w.life) &&
                said_kill.fetch_add(1) < 40) {
                LOG_INFO(Core, "coop: objects: share life {:#x} '{}': P{}'s killing blow replayed with no attacker named "
                               "(row 177 review: never our Link, replay-handle-0122)",
                         w.address, NameOf(w.address), w.hitter);
            }
            if (static std::atomic<int> said_boss{0};
                stand_in == player && w.hitter != 0 && CoopBossNative::TheTable().KeepsLinkAsAttacker(w.address) &&
                said_boss.fetch_add(1) < 40) {
                LOG_INFO(Core, "coop: objects: share life {:#x} '{}': P{}'s hit on a boss replayed with no attacker named "
                               "(row 178: a boss attacks only a target with the game's attack permission)",
                         w.address, NameOf(w.address), w.hitter);
            }
            if (static std::atomic<int> said{0}; stand_in != player && said.fetch_add(1) < 40) {
                LOG_INFO(Core, "coop: objects: share life {:#x} '{}': P{}'s hit replayed with their puppet {:#x} as "
                               "the attacker (row 177: its AI turns on them)",
                         w.address, NameOf(w.address), w.hitter, h.attacker);
            }
            h.amount = w.hurt;
            h.through_guard = through_guard;
            h.at = r.Get<std::array<float, 3>>(w.address + kActorPosition).value_or(h.at);
            if (w.hit_at) {
                // Where it landed in the hitter's game (a boss: Gohma's headshot check against her eye bone,
                // which our game's own damage step makes with its own boss): the hit lands there.
                h.at = {(*w.hit_at)[0], (*w.hit_at)[1], (*w.hit_at)[2]};
                h.exact = true;
            }
            h.hookshot = w.hookshot;  // fix-boss-core-hookshot-0152
            h.way = w.way;  // design-boss-weak-points-0153: the way a judged shot flew
            h.listed = w.stun || IsBossOrPart(NameOf(w.address));  // guest-stun-3: its AI hears of the hit
            h.record = w.record;  // protocol 14: the hit that happened there (kHitTemplate when not sent)
            h.from = r.Get<std::array<float, 3>>(player + kActorPosition).value_or(h.at);
            if (w.from) {
                // The player who hit, so the enemy is knocked away from them.
                h.from = *w.from;
            }
            TheMover().AddHit(h);
            // fix-boss-guest-stun-0152: the stun's own trigger, which the record does not bring.
            if (w.condition) {
                CoopStunStart::TheStarts().Ask(
                    w.address, *w.condition,
                    "P" + std::to_string(w.hitter) + "'s stun on our " + std::string(NameOf(w.address)), CoopDifficulty::SteadyMs());
            }
            return;  // the game takes the life; after 400 ms the rest goes to its Life step (Sync)
        }
        case LifeRoute::step: {
#ifdef COOP_HOOKSHOT
            // A life (not a hurt, not a raise) is the owner's for its copy: judged there (PassStops). A test kill
            // is a kill (past the stops where it is not held: our own enemy).
            if (ask.out_of_reach) {
                LOG_INFO(Core, "coop: objects: share life {:#x} '{}': P{}'s hit came while its game takes no hit "
                               "(row 178): life only, through its Life step",
                         w.address, NameOf(w.address), w.hitter);
            }
            // enemy-late-kill: tied, the fall our replayed hit was to deal, its damage step not having taken it:
            // the Life step drops it if the replay lands first and withdraws the replay if it takes the fall.
            const u32 tied_to = routed.tied ? TheMover().ReplayedId(*life) : CoopActorEvents::kNoHitId;
            CoopActorEvents::GiveRefused why = CoopActorEvents::GiveRefused::none;
            const bool given = steps.Give(*life, routed.amount, (w.hurt <= 0 && !w.heal) || w.test_kill, tied_to, &why,
                                          w.owner_life);
            if (w.direct) {
                // fix-owner-hit-not-taken-0144: a test hook's hurt, watched until its Life step takes it (log only).
                if (given) {
                    const auto stamp = stamps_.find(w.address);
                    test_hits_.Given(*life, w.address,
                                     stamp != stamps_.end() ? StampWords(stamp->second) : std::array<u64, 3>{},
                                     share_now_us_, steps.Pending(*life), w.test_kill);
                } else {
                    test_hits_.Forget(*life);
                }
            }
            if (ask.kept) {
                // fix-copy-asleep-hit-doubled-0144: the kept change was taken back and merged (or refused): what waits now.
                for (LifeGiven& g : life_given_) {
                    if (g.component == *life && g.kept) {
                        g.pending = steps.Pending(*life);
                    }
                }
            }
            if (given) {
                LOG_INFO(Core, "coop: objects: share {} {:#x}: {} through the game's Life step at life {} (to {}){}",
                         w.hurt > 0 ? "hurt" : "life", w.address, routed.amount, old, w.life,
                         tied_to != CoopActorEvents::kNoHitId
                             ? fmt::format(", its damage step not having taken our replayed hit {:#x}", tied_to)
                             : std::string());
                if (w.hurt <= 0) {
                    // (a hurt's fall the Sync already expects, and writes itself when not taken)
                    sync_.Stepped(w.address, routed.amount, share_now_us_);
                    // (this give holds any earlier one, taken back above: one entry per component)
                    // fix-copy-asleep-hit-doubled-0144: still kept when the one it holds was (one 'kept' per fall).
                    const bool was_kept = ask.kept;
                    std::erase_if(life_given_, [&](const LifeGiven& g) { return g.component == *life; });
                    const auto stamp = stamps_.find(w.address);
                    life_given_.push_back({*life, w.address, w.life, share_now_us_, was_kept,
                                           stamp != stamps_.end() ? stamp->second : ActorStamp{},
                                           was_kept ? steps.Pending(*life) : 0});
                }
                return;
            }
            if (why == CoopActorEvents::GiveRefused::nothing) {
                // fix-life-step-give-refused-0144: a hurt and the change taken back above (a raise not taken) that
                // cancel: our copy's life is already where the two together leave it. Nothing to give, none lost.
                LOG_INFO(Core, "coop: objects: share {:#x} '{}': the change and the one taken back from its Life step "
                               "cancel: nothing to give",
                         w.address, NameOf(w.address));
                return;
            }
            // fix-life-step-give-refused-0144: counted, not latched once: the first, then every kLifeRefusedEvery-th,
            // with why and how many slots live components hold; a total when the scene (or heap) ends.
            ++life_refused_;
            if (life_refused_ == 1 || life_refused_ % kLifeRefusedEvery == 0) {
                LOG_WARNING(Core, "coop: objects: the game's Life step table refused a change for {:#x} '{}' ({}; {} "
                                  "of {} slots live, refusal {} in this scene): an enemy's is lost, anything else's "
                                  "life written",
                            w.address, NameOf(w.address), CoopActorEvents::GiveRefusedName(why), steps.Live(),
                            CoopActorEvents::LifeTable::kSlots, life_refused_);
            }
#endif
            break;
        }
        case LifeRoute::lost:
        case LifeRoute::write:
#ifdef COOP_HOOKSHOT
            if (ask.stale != 0 && !ask.native) {
                // (its step did not run: asleep or paused, or one of the
                // step's two paths that skip the sum; the name says which actors)
                LOG_INFO(Core, "coop: objects: {:#x} '{}': {} given earlier was never taken by its Life step",
                         w.address, NameOf(w.address), ask.stale);
            }
#endif
            break;
        }
        // fix-false-lost-lines-0143 (row 990): our copy's life already is the owner's (an actor dead or going away
        // here, 0 and 0): nothing differs, so nothing was lost (LifeChangeLost).
        const bool lost = LifeChangeLost(ask);
        if (w.heal && !lost) {
            return;  // (already raised to it)
        }
        if (w.heal) {
            LOG_INFO(Core, "coop: objects: share raise {:#x} '{}': not taken by its game's Life step: its life stays {} "
                           "(old owner's {})",
                     w.address, NameOf(w.address), old, w.life);
            return;  // never a write of ours
        }
        if (w.direct) {
            LOG_INFO(Core, "coop: objects: a direct hit (test kill or boss hit) {:#x} '{}': the game's Life step "
                           "did not take it (or there is none: patch 0007): nothing written",
                     w.address, NameOf(w.address));
            return;  // a test kill or a boss hit goes only through the game's own step, never a write of ours
        }
        if (ask.native && !lost) {
            return;  // (no line: a dead copy can be asked each share; never a write of ours)
        }
        if (ask.native) {
            // (no Life step here, or it could not take it: the hit is lost; never a write of ours)
            ++lives_lost_;
            LOG_INFO(Core, "coop: objects: share {} {:#x} '{}': not taken by its game's own steps: its life stays "
                           "{} (owner's {}; {} lost so far)",
                     w.hurt > 0 ? "hurt" : "life", w.address, NameOf(w.address), old, w.life, lives_lost_);
            return;
        }
        if (w.hurt > 0 && !ask.step_seen) {
            const auto table = r.Ptr(w.address + kActorComponents);
            const auto life = table ? r.Ptr(*table + kComponentLife) : std::nullopt;
            if (life && memory.IsValidVirtualAddressRange(*life + kLifeHurt, 4)) {
                const s32 pending = r.Get<s32>(*life + kLifeHurt).value_or(0);
                memory.Write32(*life + kLifeHurt, static_cast<u32>(pending + w.hurt));
                LOG_INFO(Core, "coop: objects: share hurt {:#x}: {} at life {} (to {})",
                         w.address, w.hurt, old, w.life);
                return;
            }
        }
        memory.Write32(value->first + 8, static_cast<u32>(w.life));
        LOG_INFO(Core, "coop: objects: share life {:#x}: {} -> {}", w.address, old, w.life);
    }

    // LICHII_COOP_OBJECTS_TEST_DRIVE: see the top of this file.
    void Drive(Core::System& system, u64 now_us) {
        u64 player = 0;
        for (const auto& [a, known] : names_) {
            if (known.first == "Player_Child" || known.first == "Player_Adult") {
                player = a;
                break;
            }
        }
        const auto owned = sync_.Owned();
        drive_pose_.reset();
        if (self_ != 1 || player == 0 || owned.empty()) {  // player 1's game only
            return;
        }
        u64 enemy = owned.front().first;
        for (const auto& [a, name] : owned) {
            if (name == "Enemy_ReDead") {
                enemy = a;
                break;
            }
        }
        auto& memory = system.ApplicationMemory();
        Reader r(memory);
        const auto at = r.Get<std::array<float, 3>>(player + kActorPosition);
        const auto m = r.Get<std::array<float, 9>>(player + kActorRotation);
        if (!at || !m || r.Get<u32>(enemy + kActorState).value_or(0) != kStateAlive) {
            return;
        }
        // Columns of the player's rotation: column 0 is his side, column 2
        // the way he faces (two-game test 2026-11-09: row 2 put the enemy
        // between him and the camera).
        // Mode 2: still, 2 m ahead, no hurts (for real sword hits).
        const bool still = drive_mode_ == 2;
        const float t = static_cast<float>(now_us % 4'000'000) / 4'000'000.0f;
        const float sway = still ? 0.0f : 1.5f * std::sin(t * 6.2831853f);
        const float ahead = still ? 2.0f : 3.0f;
        Mover::Pose pose;
        pose.actor = enemy;
        pose.transform = {(*at)[0] + ahead * (*m)[2] + sway * (*m)[0], (*at)[1],
                          (*at)[2] + ahead * (*m)[8] + sway * (*m)[6]};
        drive_pose_ = pose;
        if (now_us - drive_log_at_ >= 2'000'000) {
            drive_log_at_ = now_us;
            LOG_INFO(Core,
                     "coop: objects: test drive player at {:.2f} {:.2f} {:.2f} rot {:.2f} {:.2f} {:.2f} | "
                     "{:.2f} {:.2f} {:.2f} | {:.2f} {:.2f} {:.2f}",
                     (*at)[0], (*at)[1], (*at)[2], (*m)[0], (*m)[1], (*m)[2], (*m)[3], (*m)[4],
                     (*m)[5], (*m)[6], (*m)[7], (*m)[8]);
        }
        if (enemy != drive_enemy_) {
            drive_enemy_ = enemy;
            drive_hurt_at_ = now_us;
            LOG_INFO(Core, "coop: objects: test drive {:#x} {} in front of {:#x}", enemy,
                     names_[enemy].first, player);
        }
        if (!still && now_us - drive_hurt_at_ >= 4'000'000) {
            drive_hurt_at_ = now_us;
            const auto value = LifeValue(r, enemy);
            const s32 life = value ? r.Get<s32>(value->first + 8).value_or(0) : 0;
            if (life > 1) {
                WriteLife(memory, r, {enemy, life - 1, hurt_ ? 1 : 0, {}});
            }
        }
    }

    // Row 97 (event-copy): our Link's event in the log. When it begins: its
    // kind and the name-like strings it points at (CoopEventMember::ReadRunning);
    // each change of the actors it is with (address, name, owner, why, distance);
    // every kEventStillUs while it runs, how long and which shared copies near our
    // Link still get their owner's motion; and how long it ran when it ends.
    static constexpr u64 kEventStillUs = 30'000'000;
    // fix-event-wait-log-underflow-0144: a stamp later than now gives 0, never a wrapped ~1.8e19 us (now_us is the
    // server clock, Client::server_now_us; it no longer steps back, this keeps the log right if a caller's does).
    static constexpr u64 SinceUs(u64 now, u64 then) { return now > then ? now - then : 0; }
    // fix-scene-stuck-partner-0152: a running event whose cast can never get ready (CoopEventMember::LostCast) goes on
    // without the actors that will not come, so it starts, ends or can be skipped, and our Link is free again.
    void FreeLostCast(Core::Memory::Memory& memory, Reader& r, u64 now_us) {
        if (now_us - cast_looked_us_ < 500'000) {
            return;
        }
        cast_looked_us_ = now_us;
        const CoopEventMember::ReadWord word = [&r](std::uint64_t at) { return r.Get<u64>(at); };
        const u64 event = CoopEventMember::ReadRunning(word, main_).event;
        const auto lost = CoopEventMember::LostCast(word, event);
        if (!cast_watch_.Due(event, !lost.empty(), now_us)) {
            return;
        }
        WriterGuest guest(memory);
        for (const auto& l : lost) {
            const u32 state = CoopEventMember::kEntryNoActor;
            const bool wrote = guest.Write(l.entry + CoopEventMember::kEntryState, &state, sizeof state);
            LOG_WARNING(Core, "coop: event: {:#x} waits for good for its actor {} (asked once, the game took no request): "
                              "it goes on without it{}", event, l.name, wrote ? "" : " (NOT written)");
        }
    }
    u64 cast_looked_us_ = 0;
    CoopEventMember::CastWatch cast_watch_;
    void EventLog(Core::Memory::Memory& memory, Reader& r, u64 now_us) {
        const bool running = TheLocalEvent().load();
        if (running && event_began_us_ == 0) {
            // fix-283: our Link's event began: the slow presents of the next 10 s say which part (coop_frame_top.h)
            CoopFrameTop::TheWindow().Open(CoopFrameTop::Why::event_start, CoopFrameTop::NowUs());
            event_began_us_ = now_us;
            event_still_us_ = now_us;
            const auto ev = CoopEventMember::ReadRunning([&r](std::uint64_t at) { return r.Get<u64>(at); }, main_);
            std::string names;
            for (const std::string& n : ev.names) {
                names += (names.empty() ? "" : ", ") + n;
            }
            LOG_INFO(Core, "coop: event: {} event began: {:#x} kind {} ({} in the session); names seen: {}",
                     TheOwnEvent().load() ? "our Link's" : "an event without our Link (another player's or the Ocarina)",
                     ev.event, ev.kind ? std::to_string(*ev.kind) : std::string("?"), ev.count,
                     names.empty() ? std::string("none") : names);
        } else if (!running && event_began_us_ != 0) {
            LOG_INFO(Core, "coop: event: our Link's event ended after {:.1f} s",
                     static_cast<double>(SinceUs(now_us, event_began_us_)) / 1e6);
            event_began_us_ = 0;
            event_partners_.clear();
            cast_watch_.Reset();
        }
        if (!running) {
            return;
        }
        FreeLostCast(memory, r, now_us);
        static constexpr const char* kWhy[] = {"none", "bound by the event", "its own AI acts", "townsperson"};
        std::set<u64> now_partners;
        const auto list = sync_.EventPartnerList(now_us);
        for (const auto& p : list) {
            now_partners.insert(p.address);
        }
        if (now_partners != event_partners_) {
            std::string text;
            for (const auto& p : list) {
                text += fmt::format("{}{} {:#x} (owner P{}, {}, {:.1f} m)", text.empty() ? "" : "; ", p.name,
                                    p.address, p.owner, kWhy[static_cast<int>(p.why)], p.metres);
            }
            LOG_INFO(Core, "coop: event: the actors our event is with: {}", text.empty() ? std::string("none") : text);
            event_partners_ = std::move(now_partners);
        }
        if (SinceUs(now_us, event_still_us_) >= kEventStillUs) {
            event_still_us_ = now_us;
            // Row 483 (design-fix-483-3 s5 item 2): the event's start gate and its cast entries; read only.
            const CoopEventMember::ReadWord word = [&r](std::uint64_t at) { return r.Get<u64>(at); };
            const auto ev = CoopEventMember::ReadRunning(word, main_);
            LOG_INFO(Core, "coop: event: our Link is still in its event after {:.0f} s ({} actors claimed); event {:#x} {}",
                     static_cast<double>(SinceUs(now_us, event_began_us_)) / 1e6, list.size(), ev.event,
                     CoopEventMember::EventGateText(word, ev.event));
        }
    }

    // Issue 200 (npc-anim). The townspeople our event claimed (Sync::EventPartner)
    // keep this game's cutscene motion while the server hands them to us: the
    // owner's routine is not put on them. Logs the claim (our side) and, on the
    // other games, each NPC copy that moves to another owner; with
    // LICHII_COOP_DEBUG_NPC=1 every NPC copy's place and animation once a second.
    // Walking townspeople
    // (coop_npc_anim.h): the 5 s line of plays and frame sets.
    // LICHII_COOP_DEBUG_AGGRO=1 (issue 150 proof, research only): once a second, every live Enemy_ within
    // kAggroM of our Link: the Link it faces (ours or a puppet: a perceived puppet is who the game's own
    // perception may pick), by its forward axis (rotation column 2) on the ground, and each Link's distance
    // and angle off that axis. Read only; nothing is written.
    static constexpr float kAggroM = 30.0f;
    void Aggro(Reader& r, u64 now_us) {
        if (!aggro_ || !player_ || now_us - aggro_at_ < 1'000'000) {
            return;
        }
        aggro_at_ = now_us;
        struct Seen {
            std::string who;
            std::array<float, 3> at;
        };
        std::vector<Seen> links{{"Link", *player_}};
        for (const auto& [a, known] : names_) {
            if (known.first.starts_with("CoopPuppet_") && r.Get<u32>(a + kActorState).value_or(0) == kStateAlive) {
                if (const auto at = r.Get<std::array<float, 3>>(a + kActorPosition)) {
                    links.push_back({fmt::format("puppet {:#x}", a), *at});
                }
            }
        }
        for (const auto& [a, known] : names_) {
            if (!known.first.starts_with("Enemy_") || r.Get<u32>(a + kActorState).value_or(0) != kStateAlive) {
                continue;
            }
            const auto at = r.Get<std::array<float, 3>>(a + kActorPosition);
            const auto m = r.Get<std::array<float, 9>>(a + kActorRotation);
            if (!at || !m || Apart(*player_, *at) > kAggroM) {
                continue;
            }
            const float yaw = std::atan2((*m)[2], (*m)[8]);
            std::string each;
            std::size_t best = 0;
            float best_off = 1e9f;
            for (std::size_t i = 0; i < links.size(); ++i) {
                const float dx = links[i].at[0] - (*at)[0];
                const float dz = links[i].at[2] - (*at)[2];
                float off = std::fabs(std::remainder(std::atan2(dx, dz) - yaw, 6.2831853f)) * 57.29578f;
                if (off < best_off) {
                    best_off = off;
                    best = i;
                }
                each += fmt::format("; {} {:.1f} m off {:.0f} deg", links[i].who, std::sqrt(dx * dx + dz * dz), off);
            }
            // owner P0: not shared (yet), or not on our list.
            LOG_INFO(Core, "coop: aggro: {} {:#x} (owner P{}) faces {} (off {:.0f} deg){}", known.first, a,
                     sync_.OwnerAt(a), links[best].who, best_off, each);
        }
    }

    void NpcAnim(Core::Memory::Memory& memory, Reader& r, u64 now_us, std::vector<u64>& removes,
                 std::vector<Mover::Pose>& wish, std::vector<PlayWish>& plays) {
        // Row 97: every actor the event is with (Sync::EventPartner), not only
        // townspeople: its own game runs it for the event.
        std::erase_if(removes, [&](u64 a) { return sync_.EventPartner(a, now_us); });
        std::erase_if(wish, [&](const Mover::Pose& p) { return sync_.EventPartner(p.actor, now_us); });
        std::erase_if(plays, [&](const PlayWish& p) { return sync_.EventPartner(p.address, now_us); });
        CoopFrameTop::Here("objects-npc-anim-head");  // fix-283: the part that just ran (coop_frame_top.h)
        EventLog(memory, r, now_us);
        CoopFrameTop::Here("objects-event-log");  // fix-283: the part that just ran (coop_frame_top.h)
        const std::size_t claimed = sync_.EventPartners(now_us);
        if ((claimed == 0) != (npc_claimed_ == 0)) {
            if (claimed != 0) {
                LOG_INFO(Core, "coop: npc-anim: our Link is in an event: {} actors it is with claimed", claimed);
            } else {
                LOG_INFO(Core, "coop: npc-anim: the event's actors are free again");
            }
        }
        // The hand-over itself (the server may give them 0.5 s later, or
        // keep one in another game's fight lock): log each change of how
        // many of the claimed ones are ours.
        const std::size_t ours = claimed == 0 ? 0 : sync_.EventPartnersOurs(now_us);
        if (ours != npc_ours_ && claimed != 0) {  // the end has its own line
            LOG_INFO(Core, "coop: npc-anim: {} of the {} claimed actors are ours now", ours, claimed);
        }
        npc_ours_ = ours;
        npc_claimed_ = claimed;
        // Row 138(8): the area claims (coop_sensor_claim.h), on each change of how many.
        const std::size_t area = sync_.AreaClaims(now_us);
        if (area != area_claimed_) {
            LOG_INFO(Core, "coop: area claim: our Link is in the area of {} shared actors (their own sensor input)",
                     area);
            area_claimed_ = area;
        }
        // Row 711 (Sync::kTalkClaimM): each townsperson copy our Link came to, as it is claimed. 'own AI asks' is
        // its own AI's animation under the owner's (a threat or notice reaction: 'Notice', 'GuardHitWait'); with
        // an 'event without our Link' line on it before, its AI ran its near-player event for the other Link.
        for (const auto& n : sync_.TakeTalkNotes()) {
            LOG_INFO(Core,
                     "coop: npc-talk: {} {:#x} copy of P{} {:.1f} m from our Link: claimed for our own AI (own AI asks "
                     "'{}', shown '{}')",
                     n.name, n.address, n.owner, n.metres, n.own.empty() ? "-" : n.own,
                     n.shown.empty() ? "-" : n.shown);
        }
        static const bool debug_npc = EnvFlag("LICHII_COOP_DEBUG_NPC");  // opt-in debug lines
        const bool every = debug_npc && now_us - npc_log_at_ >= 1'000'000;
        if (every) {
            npc_log_at_ = now_us;
        }
        // Walking townspeople (coop_npc_anim.h). Every 5 s: how often an
        // owner's animation had to be played on a copy (once for each change,
        // not once a frame), and how often a copy's frame was put right.
        // design-boss-copy-smooth-0151 P1: every 10 s, each boss copy's plays and frame sets (single digits when its
        // own playback runs in step with its owner) and its owner's sample spacing.
        if (now_us - boss_anim_at_ >= 10'000'000) {
            const double line_s = static_cast<double>(std::min<u64>(now_us - boss_anim_at_, 60'000'000)) / 1e6;
            boss_anim_at_ = now_us;
            const auto bytes = sync_.TakeBossBytes();  // design-boss-copies-0152 P0 (N3)
            const auto moved = TheMover().TakeMoved();
            for (const auto& [address, b] : TheMover().TakeBossAnim()) {
                const auto name = names_.find(address);
                BossPose pose;
                if (const auto bp = boss_pose_.find(address); bp != boss_pose_.end()) {
                    pose = bp->second;
                }
                CoopFollow::Puts::Moved self;
                if (const auto m = moved.find(address); m != moved.end()) {
                    self = m->second;
                }
                CoopObjects::Sync::SampleBytes got;
                if (const auto s = bytes.find(address); s != bytes.end()) {
                    got = s->second;
                }
                const auto pct = [&pose](std::size_t n) { return pose.draws != 0 ? 100 * n / pose.draws : 0; };
                LOG_INFO(Core,
                         "coop: objects: boss copy anim {} {:#x}: plays {} (owner replays {}), frame sets {}, gave up "
                         "{}, own asks refused {}; moved by itself between our puts ({}) avg {:.3f} max {:.3f} m, "
                         "left to its own event {}%; sample spacing avg {} max {} ms; draws {}: choppy {}%, "
                         "starved {}%; moving {}, resting {}, jumps {} (worst {:.1f} x the even step), stands {}; "
                         "frame sets a play {:.2f}; animation ahead of its place avg {} max {} ms ({} starts, {} told over "
                         "100 ms old); off its put at the draw avg {:.3f} max {:.3f} m; {} samples, {:.1f} KB/s; "
                         "shown {} ms late, drawn by bones {}%",
                         name != names_.end()   ? name->second.first
                         : !pose.name.empty() ? pose.name
                                              : std::string("?"),
                         address, b.plays, b.replays,
                         b.sets, b.gave_up, b.own_refused, self.n,
                         self.n != 0 ? self.sum / static_cast<float>(self.n) : 0.0f, self.max, pct(pose.left),
                         b.spacings != 0 ? b.spacing_sum_ms / b.spacings : 0, b.spacing_max_ms, pose.draws,
                         b.steps.ChoppyPercent(), pct(pose.starved), b.steps.moving, b.steps.resting, b.steps.jumps,
                         b.steps.worst, b.steps.stands,
                         b.plays != 0 ? static_cast<float>(b.sets) / static_cast<float>(b.plays) : 0.0f,
                         b.lead.AvgMs(), b.lead.max_us / 1000, b.lead.n, b.lead.waited,
                         pose.off_n != 0 ? pose.off_sum / static_cast<float>(pose.off_n) : 0.0f, pose.off_max,
                         got.samples, static_cast<double>(got.bytes) / 1000.0 / line_s, pose.behind_us / 1000,
                         pct(pose.by_bones));
            }
            boss_pose_.clear();
            if (const auto c = CoopBossBones::TakeCounts(); c.sent + c.received + c.written + c.refused != 0) {
                // design-boss-copies-0152 P5 + P6
                std::string delays;
                for (u8 n = 1; n <= coop::protocol::kMaxPlayers; ++n) {
                    if (const u64 d = CoopCopyDelay::Table::MeasuredUs(n); d != 0) {
                        delays += fmt::format(" P{} {}", n, d / 1000);
                    }
                }
                LOG_INFO(Core,
                         "coop: objects: boss bones: sent {} ({:.1f} KB/s, {} left out over the budget), received {} ({} "
                         "late), written {}, refused {} (another skeleton, or no world build), {} us a frame (most {}); measured delay ms:{}",
                         c.sent, static_cast<double>(c.sent_bytes) / 1000.0 / line_s, c.left_out, c.received, c.late,
                         c.written, c.refused, c.frames != 0 ? c.cost_us / c.frames : 0, c.cost_most_us,
                         delays.empty() ? std::string(" none") : delays);
            }
        }
        if (now_us - npc_calls_at_ >= 5'000'000) {
            npc_calls_at_ = now_us;
            const auto [aliased, unaliased, framed] = TheMover().TakeNpc();
            if (aliased + unaliased + framed > 0) {
                LOG_INFO(Core,
                         "coop: npc-anim: in 5 s {} owner animations played under the copy's "
                         "own AI's name, {} names given back, {} frames set",
                         aliased, unaliased, framed);
            }
        }
        if (every) {
            // What each copy really shows, and ours (the frame we send).
            for (const PlayWish& p : plays) {
                const auto name = names_.find(p.address);
                if (!p.play_frame || name == names_.end() || !name->second.first.starts_with("Npc_")) {
                    continue;
                }
                const auto shown = AnimationAt(r, p.address, 0, false, CoopNpcAnim::kSlotPlayFrame);
                // Under an alias the slot names the AI's animation, not the
                // one playing: say which plays, so a working alias and the
                // AI winning read differently in the log.
                const std::string aliased = TheMover().AliasedPlay(p.address);
                LOG_INFO(Core,
                         "coop: npc-anim: copy {} shows '{}'{} frame {:.1f}; its owner '{}' frame "
                         "{:.1f} rate {:.2f} running {:.2f} loop {:.1f}",
                         name->second.first, shown ? shown->name : std::string(),
                         aliased.empty() ? std::string() : " (alias of '" + aliased + "')",
                         shown ? shown->frame : 0.0f, p.name, p.frame, p.rate, p.run, p.loop);
            }
            for (const auto& [a, name] : sync_.Owned()) {
                if (!name.starts_with("Npc_")) {
                    continue;
                }
                if (const auto ours = AnimationAt(r, a, 0, false, CoopNpcAnim::kSlotPlayFrame)) {
                    LOG_INFO(Core, "coop: npc-anim: ours {} plays '{}' frame {:.1f} rate {:.2f}",
                             name, ours->name, ours->frame, ours->rate);
                }
            }
        }
        for (const Mover::Pose& p : wish) {
            const auto name = names_.find(p.actor);
            if (name == names_.end() || !name->second.first.starts_with("Npc_")) {
                continue;
            }
            const u8 owner = sync_.OwnerAt(p.actor);
            auto& last = npc_owner_[p.actor];
            if (!every && last == owner) {
                continue;
            }
            const auto play = std::find_if(plays.begin(), plays.end(),
                                           [&p](const PlayWish& w) { return w.address == p.actor; });
            LOG_INFO(Core, "coop: npc-anim: {} copied from P{} at {:.2f} {:.2f} {:.2f} plays '{}' frame {:.1f}",
                     name->second.first, owner, p.transform[0], p.transform[1], p.transform[2],
                     play != plays.end() ? play->name : std::string(), play != plays.end() ? play->frame : 0.0f);
            last = owner;
        }
        if (npc_owner_.size() > 512) {
            npc_owner_.clear();
        }
    }

    // design-boss-copies-0152 P4: the owners' Shooter calls our boss copies are shown at now, each once (the table counts
    // them). In the walk after Publish, and every frame: a walk comes every second frame only, the throw's animation in
    // each. Between two walks the table's owners are the sync's (an owner change is taken in the walk, before Publish).
    void ShooterCallsIn(u64 now_us) {
        CoopBossShooter::Table& shooter = CoopBossShooter::TheTable();
        for (const auto& [address, state] : sync_.BossShooterIn(now_us)) {
            shooter.Receive(address, state);
            if (const auto* bodies = sync_.BossShooterBodiesIn(address)) {
                shooter.ReceiveBodies(address, *bodies);  // component 39
            }
        }
    }

    // fix-rally-ball-waits-for-player-0152, every frame: a rally ball that goes at another player waits at their figure
    // for their game's word (CoopBossRally::BallWait). The boss's owner waits for whom the ball goes at. A copy waits only
    // for a third player's ball: its owner's reflect of it is two trips late against this game's ball, as the ball of the
    // owner's own Link is not (shot and sent back one trip late, both).
    void WaitBalls(Reader& r, std::vector<Mover::Pose>& wish) {
        const auto boss = names_.find(rally_wait_boss_);
        if (rally_wait_.empty() || boss == names_.end()) {
            ball_wait_.Forget();
            return;
        }
        const std::string& name = boss->second.first;
        const u8 self = sync_.Self();
        const u8 owner = sync_.OwnerAt(rally_wait_boss_);
        const bool ours = owner != 0 && owner == self;
        std::optional<u8> player;
        if (ours) {
            player = CoopBossRally::TheRally().Target(name, SteadyNowMs());
        } else if (owner != 0) {
            player = CoopBossAim::TheBoard().AimedAt(rally_wait_boss_);
        }
        if (player && (*player == 0 || *player == self || *player == owner)) {
            player.reset();
        }
        std::vector<CoopBossRally::BallWait::Ball> balls;
        for (const u64 actor : rally_wait_) {
            const auto at = r.Get<std::array<float, 3>>(actor + kActorPosition);
            const u64 parts = r.Get<u64>(actor + CoopShotReflect::addr::kActorComponents).value_or(0);
            const u64 shootable = parts ? r.Get<u64>(parts + CoopShotReflect::addr::kComponentShootable).value_or(0) : 0;
            const s32 state =
                shootable ? r.Get<s32>(shootable + CoopShotReflect::addr::kShootableState).value_or(-1) : -1;
            if (at) {
                // (their delay of our boss is not known here: ours of them, over the same line)
                balls.push_back({actor, *at, state == CoopShotReflect::addr::kRecordStateShot, player,
                                 player ? CoopObjects::Sync::ShownDelayUs(*player) / 1000 : 0});
            }
        }
        const auto figure = [&](u8 n) -> std::optional<std::array<float, 3>> {
            if (ours && !CoopBossRally::TheRally().StillFit(name, n)) {
                return std::nullopt;  // down, away or gone (Steer)
            }
            const auto& director = CoopPuppet::TheDirector();
            for (const u64 body : {director.NativeDressedActor(n), director.LivePvpActor(n),
                                   director.LivePvpParkedActor(n), director.LiveSeenActor(n)}) {
                if (body != 0 && names_.contains(body)) {
                    if (const auto at = r.Get<std::array<float, 3>>(body + kActorPosition)) {
                        return at;
                    }
                }
            }
            return std::nullopt;
        };
        for (const auto& hold : ball_wait_.See(balls, figure, SteadyNowMs())) {
            Mover::Pose p;
            p.actor = hold.actor;
            std::copy(hold.at.begin(), hold.at.end(), p.transform.begin());
            wish.push_back(p);
        }
        for (const std::string& note : ball_wait_.TakeNotes()) {
            LOG_INFO(Core, "coop: bosses: rally: {}", note);
        }
    }

    // Every frame: each copy we do not own goes where the owner's enemy was.
    // How far the game moved it since our last write is logged every 5 s: if
    // its AI or physics fight the write, that shows here.
    // design-boss-copies-0152 P5: our bosses' and parts' bones are read while another player is in our place, and go with
    // the samples of this walk.
    void BossBones(const std::vector<Seen>& seen, u64 now_us, std::vector<coop::protocol::Message>& send) {
        if (!CoopBossBones::On()) {
            return;
        }
        std::vector<CoopBossBones::Source> sources;
        const std::size_t others = sync_.OtherPlacesHere(now_us).size();
        if (others != 0) {
            for (const Seen& s : seen) {
                if (!IsBossOrPart(s.name) || s.asleep) {
                    continue;
                }
                if (const auto id = sync_.IdOf(s.address); id && sync_.Self() != 0 && sync_.OwnerOf(*id) == sync_.Self()) {
                    sources.push_back({s.address, *id, IsBossPart(s.name)});
                }
            }
        }
        const bool any = !sources.empty();
        CoopBossBones::SetSources(std::move(sources));
        if (!any) {
            return;
        }
        std::vector<coop::protocol::ObjectSample> samples;
        for (const auto& m : send) {
            if (const auto* sample = std::get_if<coop::protocol::ObjectSample>(&m)) {
                samples.push_back(*sample);
            }
        }
        for (auto& pose : CoopBossBones::Outgoing(samples, others, now_us, CoopEvery::NowUs())) {
            send.emplace_back(std::move(pose));
        }
    }

    void Place(Core::System& system, u64 now_us) {
        if (CoopBossShooter::TheTable().On()) {
            ShooterCallsIn(now_us);
        }
        std::vector<PoseWrite> poses;
        sync_.Poses(now_us, poses);
        // A placed world object goes where coop_world says, or stays where
        // this game has it: the enemy sharing does not place those.
        std::erase_if(poses, [this](const PoseWrite& w) { return world_.Places(w.address); });
        std::unordered_map<u64, u64> bones_at;  // P5: the boss copies that may take bones, and the owner's time shown
        for (const PoseWrite& w : poses) {
            if (w.bones) {
                bones_at[w.address] = now_us > w.behind_us ? now_us - w.behind_us : 0;
            }
        }
        for (const PoseWrite& w : poses) {  // design-boss-copy-smooth-0151 S5
            const auto name = names_.find(w.address);
            if (name == names_.end() || !IsBossOrPart(name->second.first) ||
                (boss_pose_.size() >= 64 && !boss_pose_.contains(w.address))) {
                continue;
            }
            BossPose& b = boss_pose_[w.address];
            if (b.name.empty()) {
                b.name = name->second.first;  // for the 10 s line, also when the copy is gone by then
            }
            ++b.draws;
            b.starved += w.starved ? 1 : 0;
            b.behind_us = w.behind_us;
        }
        world_.Poses(now_us, poses);
        sync_.TakePullPlaces(now_us, poses);  // fix-boss-core-hookshot-0152: ours that another player's hook draws
        sync_.TakeTakeoverPlaces(now_us, poses);  // design-boss-owner-model-0144 P1c: a boss handed to us, at its old owner's place
        {
            // design-boss-owner-model-0144 P2: each boss copy held unhittable while its owner's is (CoopBossGuard).
            std::vector<CoopObjects::Sync::GuardWant> guards;
            sync_.Guards(now_us, guards);
            std::vector<CoopBossGuard::Table::Want> wants;
            wants.reserve(guards.size());
            for (const auto& w : guards) {
                wants.push_back({w.address, w.closed});
            }
            // fix-phantom-owner-floor-0152: ours or a copy, his controller body has its contact in the ball half.
            for (const u64 a : CoopBossNative::TheTable().FloorBodies()) {
                const auto it = std::find_if(wants.begin(), wants.end(), [a](const auto& w) { return w.actor == a; });
                (it != wants.end() ? *it : wants.emplace_back(CoopBossGuard::Table::Want{a})).floor = true;
            }
            // fix-rally-ball-dies-on-copy-0152: a rally ball passes through the other players' bodies here.
            // fix-phantom-ball-wrong-player-0152: each with its place: held only while a shot ball is near it.
            std::vector<CoopBossRally::BallPass::Body> others;
            const auto& director = CoopPuppet::TheDirector();
            Reader body_reader(system.ApplicationMemory());
            // fix-ganondorf-ball-far-0153: our boss's ball waits before its player's figure (WaitBalls): that body is not
            // held, or the game would take them out of his target slot 0 and cancel his parry.
            const u8 ball_owner = rally_wait_boss_ != 0 ? sync_.OwnerAt(rally_wait_boss_) : u8{0};
            const bool our_ball = ball_owner != 0 && ball_owner == sync_.Self();
            for (u8 n = 1; n <= coop::protocol::kMaxPlayers; ++n) {
                if (n == sync_.Self()) continue;
                for (const u64 body : {director.NativeDressedActor(n), director.LivePvpActor(n),
                                       director.LivePvpParkedActor(n), director.LiveSeenActor(n)}) {
                    if (body != 0 && names_.contains(body)) {
                        others.push_back({body, body_reader.Get<std::array<float, 3>>(body + kActorPosition),
                                          our_ball && ball_wait_.Spares(n, SteadyNowMs())});
                    }
                }
            }
            for (const auto& [body, hold] : ball_pass_.Bodies(
                     others, [this](u64 a) { return names_.contains(a); }, SteadyNowMs())) {
                wants.push_back({body, hold, true});
            }
            CoopBossGuard::TheTable().Set(std::move(wants));
            for (std::string& line : CoopBossGuard::TheTable().TakeNotes()) {
                LOG_INFO(Core, "coop: bosses: guard: {}", line);
            }
        }
        // Row 178: our own boss that fell out of its room goes back to its fight start, by the same call.
        for (const auto& [actor, start] : CoopBossNative::TheTable().TakeReturns()) {
            // Row 287: and in its battle move state (the put-back moves the body only; left in its knock-down's
            // state it fell again: tester-01111 'fell', 'fell', 'again: left').
            CoopBrainState::TheTable().PutBack(actor);
            PoseWrite w;
            w.address = actor;
            w.position = start;
            poses.push_back(w);
        }
        auto& memory = system.ApplicationMemory();
        Reader r(memory);
        TestDrops(r, poses);
        // Row 414 (CoopLiftPlayer::object_hold): what each player holds on its own screen, as our copy, goes to its
        // real Player here, whose Lifter then holds it (Director::ObjectHoldCall); a copy a Lifter holds gets no place
        // of ours (no teleport, no speed write): the game's hold keeps it in the hands. A shared object (cucco, Ruto:
        // its owner's Lifted) comes before a world object its player moves.
        {
            std::array<u64, CoopLiftPlayer::object_hold::kPlayers> held{};
            for (const PoseWrite& w : poses) {
                if (w.held_by != 0 && w.held_by < held.size() && (held[w.held_by] == 0 || w.held_strong)) {
                    held[w.held_by] = w.address;
                }
            }
            CoopPuppet::SetObjectHolders(held);
            const auto natively = CoopPuppet::NativelyHeldObjects();
            std::erase_if(poses, [&natively](const PoseWrite& w) {
                return CoopLiftPlayer::object_hold::Skip(w.address, natively);
            });
        }
        std::vector<Mover::Pose> wish;
        if (drive_pose_) {
            wish.push_back(*drive_pose_);
        }
        // Copies whose own AI wanted another animation (issue 157).
        for (const auto& [a, name] : TheMover().TakeTakeovers()) {
            sync_.NoteTakeover(a, now_us, name);
        }
        // Row 175: a copy's own death the Mover did not cover: marked as a walk would mark it.
        for (const auto& [a, name] : TheMover().TakeOwnDeaths()) {
            sync_.NoteOwnDeath(a, now_us, name);
        }
        // The enemies' brain path: a plain copy whose own brain asked for another phase than its owner's wants
        // to act on our Link (issue 101; no play to give back: its brain is let run instead).
        for (const u64 a : sync_.TakeKnockDowns()) {  // fix-phantom-ganon-rally-0152
            LOG_INFO(Core, "coop: objects: knock-down of our boss {:#x}: {}", a,
                     CoopBossNative::TheTable().KnockDown(a) ? "asked" : "not possible now");
        }
        for (const u64 a : CoopBossNative::TheTable().TakeOwnWants()) {
            sync_.NoteOwnBrainWant(a, now_us);
        }
        // fix-gohma-start-0144: a boss copy's own AI left its owner's pre-battle ceiling wait (our Link looked up).
        for (const u64 a : CoopBossNative::TheTable().TakeOwnFinds()) {
            sync_.NoteOwnFind(a, now_us);
        }
        // fix-gohma-one-starter-0152: her Appear asked by our copy and held is the same find, for as long as it is asked.
        for (const u64 a : CoopBossAsk::TheBook().TakeHeldAppears()) {
            sync_.NoteOwnFind(a, now_us);
        }
        NoteBossOwners(sync_.BossOwnerAnimations());  // fix-gohma-second-in-0152
        // design-sync-smoothness-0152 P0: every copy place drawn this frame, for the "coop: smooth:" line.
        for (const PoseWrite& w : poses) {
            CoopSmoothStats::Instance().Draw(w.address, w.position, w.velocity, w.past_newest, w.starved, w.still,
                                             now_us);
        }
        // Issue 239: a followed copy was written where the Follower drew it, not where it was wished; and one whose
        // put was skipped (an event, below) has no place here.
        const auto drawn = TheMover().Drawn();
        for (const PoseWrite& w : poses) {
            const u32 state = r.Get<u32>(w.address + kActorState).value_or(0);
            bool asleep = false;
            if (state != kStateAlive) {
                // Issue 101: our copy sleeps at its home far from our Link
                // while the owner's enemy chases another player up to us.
                // Skipping it left it there; move it when the owner's place
                // is near our Link, and the game wakes it there.
                if (!wake_far_ || state != kStateAsleep || !player_ ||
                    Apart(*player_, w.position) >= kAsleepPlaceM) {
                    continue;
                }
                asleep = true;
                ++asleep_placed_;
            }
            const auto drew = drawn.find(w.address);
            if (drew != drawn.end()) {
                const coop::protocol::Vec3& before = drew->second;
                coop::protocol::Vec3 now{};
                float d2 = 0.0f;
                for (std::size_t i = 0; i < 3; ++i) {
                    now[i] = r.Get<float>(w.address + kActorPosition + 4 * i).value_or(0.0f);
                    const float d = now[i] - before[i];
                    d2 += d * d;
                }
                const float d = std::sqrt(d2);
                // A copy whose own AI pulls it at our Link (issue 101), from what it was last written at.
                sync_.NoteDrift(w.address, before, now, now_us);
                if (const auto bp = boss_pose_.find(w.address); bp != boss_pose_.end() && std::isfinite(d)) {
                    bp->second.off_sum += d;
                    bp->second.off_max = std::max(bp->second.off_max, d);
                    ++bp->second.off_n;
                }
                drift_sum_ += d;
                if (d > drift_max_) {
                    drift_max_ = d;
                    drift_worst_ = w.address;
                }
                ++drift_count_;
            }
            Mover::Pose p;
            p.actor = w.address;
            p.asleep = asleep;
            p.still = w.still;  // row 385: held by its owner / moved by another game
            p.boss = boss_pose_.contains(w.address);  // design-boss-copies-0152 P0 (noted above, bosses and parts only)
            std::copy(w.position.begin(), w.position.end(), p.transform.begin());
            if (w.rotation) {
                std::copy(w.rotation->begin(), w.rotation->end(), p.transform.begin() + 3);
                p.rotation = true;
            }
            // jitter-b: a townsperson is followed in even steps each game frame (coop_follow.h). Issue 239 /
            // rows 37, 54: an enemy copy too (plain, mid-boss, boss). Its place was worked out at the present
            // and written on a later game frame, a different time apart each frame (the cause jitter-b fixed
            // for townspeople): uneven steps, the more so the faster it moves. Same setter as before.
            // Row 392: a world object another player moves (a pot, crate or rock carried, thrown or rolled, a pushed
            // block) too: WorldSync::Poses gives each its velocity; the anchors it holds have none (written as before).
            if (const auto name = names_.find(w.address);
                w.velocity && ((name != names_.end() && FollowedEachFrame(name->second.first)) ||
                               world_.Places(w.address))) {
                p.velocity = std::array<float, 3>{(*w.velocity)[0], (*w.velocity)[1], (*w.velocity)[2]};
            }
            wish.push_back(p);
        }
        // floor-place (PR #404): a Fire Temple floor put where the owner's is, once (PlatformSync::FloorTick).
        for (Mover::Pose& p : floor_places_) {
            wish.push_back(p);
        }
        floor_places_.clear();
        // Row 344: each copy of another player's enemy drawn with its owner's stun look (the blue), ended with it.
        // Row 349: and with its owner's hurt look (the red hit flash, the damage look) the same way.
        {
            std::vector<Sync::LookWant> looks;
            sync_.Looks(now_us, looks);
            std::vector<CoopColors::StunLooks::Want> wants;
            std::vector<CoopColors::HurtLooks::Want> hurts;
            wants.reserve(looks.size());
            hurts.reserve(looks.size());
            for (const Sync::LookWant& l : looks) {
                CoopColors::StunLooks::Want w;
                CoopColors::HurtLooks::Want h;
                w.actor = l.address;
                h.actor = l.address;
                if (l.look) {
                    w.look = CoopColors::Stun{l.look->stun, l.look->stun_shown};
                    // (P7, sync all S4: its own flash shows our hit)
                    if (!CoopHitWindow::ThePlaying().Has(l.address) && !TheMover().ShowsOwnFlinch(l.address)) {
                        h.look = CoopColors::Hurt{l.look->hurt, l.look->damage, l.look->damage_shown};
                    }
                }
                wants.push_back(w);
                hurts.push_back(h);
            }
            TheMover().WantStuns(std::move(wants), std::move(hurts));  // on the calc thread (the dirty bits)
        }
        // design-enemy-status-looks P1: each copy's owner's condition (shown as late as its pose), and the copies that
        // wear one we started back to the sync (its drops with no hit of ours are the condition's ticks, not hits).
        std::vector<u64> status_frozen;
        {
            std::vector<Sync::StatusWant> statuses;
            sync_.Statuses(now_us, statuses);
            std::vector<CoopStatus::StatusLooks::Want> wants;
            wants.reserve(statuses.size());
            for (Sync::StatusWant& s : statuses) {
                // design-enemy-status-looks P4: a boss part's probable answers, said once a session on its first copy.
                if (s.from == 0) {
                    for (const std::string& line : boss_guesses_.Seen(s.name)) LOG_INFO(Core, "coop: objects: {}", line);
                }
                wants.push_back({s.address, static_cast<CoopStatus::StatusLooks::From>(s.from), s.status,
                                 std::move(s.name)});
            }
            TheMover().WantStatuses(std::move(wants));
            std::vector<u64> worn;
            for (const auto& [actor, kind] : TheMover().StatusWorn()) {
                worn.push_back(actor);
                if (kind == CoopStatus::Kind::frozen) status_frozen.push_back(actor);
            }
            sync_.SetStatusWorn(worn);
            status_frozen_ = status_frozen;  // C4a: the boss verbs / orders held next frame
        }
        std::vector<PlayWish> plays;
        sync_.Plays(now_us, plays);
        CoopArmCut::TheCutter().Want(arm_cut_on_ ? sync_.ArmsOff(plays) : std::vector<CoopArmCut::Off>{},
                                     TheLocalEvent().load(), main_, SteadyNowMs());
        if (door_seen_on_) {
            // design-door-open-seen-0142: another player's door command, once from its start (one sample: never
            // framed again), only over the door's rest or the opening we played (only_over).
            for (const CoopDoorSeen::Play& d : doors_.Plays()) {
                PlayWish w;
                w.address = d.address;
                w.name = d.command;
                w.rate = 1.0f;
                w.frame = 0.0f;
                w.sample = d.since_us;
                w.only_over = d.only_over;
                plays.push_back(std::move(w));
            }
        }
        if (CoopRide::HorseSeatOn()) {
            // design-epona-native-seat-0144 P1: another player's horse copy (the game's own Epona) is held from its
            // first frame (brain skip). Enemy copies are no longer held (enemy-sync phase 7).
            std::vector<u64> held;
            for (const u64 horse : CoopRide::CopyHorseActors()) {
                held.push_back(horse);
            }
            TheMover().Hold(std::move(held), CoopHold::MasksFor(1));
            RegisterPvpShieldCaller(false);  // design-epona-p4-fail-0144 P2: the copies' ride prompt off, PvP off too
        }
        if (const auto ours = sync_.TakeOursNow(); !ours.empty()) {
            ReleaseOurs(ours);
        }
        // Design enemy-sync phase 3: no own wake on a copy (report 109's give-back and NoteOwnWake are gone): a
        // copy that wakes under a resting owner is handed to us at once (Sync::OwnerRests) and its AI runs here.
        for (const u64 a : sync_.TakeOwnStuns()) {
            // Row 169, design-enemy-sync phase 6: no own time; the stun's step, so the asks its AI made since are made
            // late if its DAMAGE 0 makes the boss ours (and no re-choice cuts the stun then).
            CoopBossNative::TheTable().NoteOwnHit(a, false, true);
        }
        std::vector<u64> removes = sync_.Removes();
        std::erase_if(removes, [this](u64 a) { return world_.BreakShownLater(a); });  // S6: it breaks first
        for (const u64 a : horde_.Removes()) {
            removes.push_back(a);  // difficulty: night horde beside a roll the spawner took away
        }
        for (const u64 a : world_.Removes()) {
            removes.push_back(a);
        }
        for (const u64 a : removes) {
            rejoin_.Forget(a);  // enemy-sync phase 2: a removed copy's address is a first put again
        }
        // Issue 144: nothing near our Link is removed, moved or made to play while
        // it is in an event; they come again each frame and are made after it.
        {
            const CoopGuard::Local local = GuardLocal(now_us);
            const auto where = [this](std::uint64_t a) { return Where(a); };
            CoopGuard::Skip(removes, local, where, [](u64 a) { return a; });
            // Row 98(2): an event's last enemy is not removed by another game before our game played it.
            std::erase_if(removes, [this](u64 a) { return keeper_addresses_.contains(a) || landed_hold_.contains(a); });
            // Issue 194: a world object another game moves (coop_world: a falling ladder,
            // a block and its base anchor) is no event's partner: it follows at once, else
            // it jumped after.
            const auto world = [this](std::uint64_t a) { return world_.Follows(a); };
            CoopGuard::Skip(wish, local, where, [](const Mover::Pose& p) { return p.actor; }, world);
            std::vector<u64> wanted_plays;
            wanted_plays.reserve(plays.size());
            for (const PlayWish& p : plays) {
                wanted_plays.push_back(p.address);
            }
            CoopGuard::Skip(plays, local, where, [](const PlayWish& p) { return p.address; }, world);
            if (wanted_plays.size() != plays.size()) {
                // A chest's open idle held back: its show-open clock waits too.
                std::set<u64> sent;
                for (const PlayWish& p : plays) {
                    sent.insert(p.address);
                }
                for (const u64 a : wanted_plays) {
                    if (!sent.contains(a)) {
                        sync_.ChestPlayHeld(a, now_us);
                    }
                }
            }
        }
        // Row 130 (two players entering Gohma's room together; only one could beat her): a boss copy that runs
        // its own changes now (CoopBossNative OwnTime: our event, its death; design-enemy-sync phase 6: no more our
        // hit's reaction, its own stun or a mid-boss's own start) gets none of its owner's animation or frame
        // meanwhile (so neither is its slot 0 gated), nor its owner's place (CopiesLeavingPlace: not for a rally's
        // answer, which keeps it). Else its own game's event waited for a boss the owner's motion put back every
        // frame (her appear: C01 at frame 1 over Pre_Battle_*), and our Link stayed in it until the owner's game
        // killed her. Its owner's remove still comes.
        {
            const auto own = CoopBossNative::TheTable().CopiesRunningOwn();
            const auto runs_own = [&own](u64 a) { return std::find(own.begin(), own.end(), a) != own.end(); };
            // Row 347: the place only for those whose place is their own now (our event, its death; not a rally).
            const auto own_place = CoopBossNative::TheTable().CopiesLeavingPlace();
            const auto leaves_place = [&own_place](u64 a) {
                return std::find(own_place.begin(), own_place.end(), a) != own_place.end();
            };
            std::erase_if(wish, [&](const Mover::Pose& p) {
                const bool leaves = leaves_place(p.actor);
                if (const auto bp = boss_pose_.find(p.actor); leaves && bp != boss_pose_.end()) {
                    ++bp->second.left;
                }
                return leaves;
            });
            // fix-boss-core-hookshot-0152: a boss or part copy our own hookshot draws goes where the hook takes it.
            const bool shooting = CoopPuppet::OurLinkMainVerb() == std::optional<s32>(CoopLiftPlayer::verb::kHookshotShoot);
            std::erase_if(wish, [&](const Mover::Pose& p) {
                if (p.asleep || (!shooting && !sync_.HookActive(p.actor, now_us))) {
                    return false;
                }
                const auto name = names_.find(p.actor);
                const auto at = r.Get<std::array<float, 3>>(p.actor + kActorPosition);
                if (name == names_.end() || !IsBossOrPart(name->second.first) || !at) {
                    return false;
                }
                std::optional<u32> state;
                const auto table = r.Ptr(p.actor + CoopHookPull::kActorComponents);
                const auto liftable = table ? r.Ptr(*table + CoopHookPull::kComponentLiftable) : std::nullopt;
                if (liftable && *liftable != 0 && r.Get<u8>(*liftable + CoopHookPull::kLiftableValid).value_or(0) != 0) {
                    state = r.Get<u32>(*liftable + CoopHookPull::kLiftableState);
                }
                return sync_.NoteHook(p.actor, shooting, state, *at, {p.transform[0], p.transform[1], p.transform[2]},
                                      now_us);
            });
            std::erase_if(plays, [&](const PlayWish& p) { return runs_own(p.address); });
            if (CoopBossBones::On()) {
                // design-boss-copies-0152 P5: each boss copy placed this frame that does nothing of its own takes its
                // owner's bones, of the time its place is of.
                std::vector<CoopBossBones::Shown> shown;
                for (const Mover::Pose& p : wish) {
                    const auto from = bones_at.find(p.actor);
                    const auto id = from != bones_at.end() && !p.asleep && !runs_own(p.actor) ? sync_.IdOf(p.actor)
                                                                                              : std::nullopt;
                    if (!id) {
                        continue;
                    }
                    shown.push_back({p.actor, *id, sync_.OwnerOf(*id), from->second});
                    if (CoopHitWindow::ThePlaying().Has(p.actor)) {  // P7: its own reaction to our hit is seen
                        CoopBossBones::GiveWay(p.actor, CoopEvery::NowUs(), CoopHitWindow::kBonesBackUs);
                    }
                    if (const auto bp = boss_pose_.find(p.actor);
                        bp != boss_pose_.end() && CoopBossBones::Drives(p.actor)) {
                        ++bp->second.by_bones;
                    }
                }
                CoopBossBones::Show(std::move(shown), CoopEvery::NowUs());
                for (PlayWish& p : plays) {
                    p.by_bones = p.boss && CoopBossBones::Drives(p.address);
                }
            }
            // design-enemy-status-looks P1 (U2): a copy we froze holds its pose by the game's own freeze; its owner's
            // command is not played on it again meanwhile (the next play after the end is the owner's latest). Its
            // boss verbs and orders wait the same way (C4a, StatusFrozen above).
            std::erase_if(plays, [&](const PlayWish& p) {
                return std::find(status_frozen.begin(), status_frozen.end(), p.address) != status_frozen.end();
            });
            if (own.empty() == boss_own_said_) {
                boss_own_said_ = !own.empty();
                LOG_INFO(Core, "coop: objects: {}", boss_own_said_
                             ? fmt::format("{} boss copy(ies) run their own (our event, their death, a rally "
                                           "sent back): their owner's animation waits", own.size())
                             : std::string("boss copies take their owner's place and animation again"));
            }
        }
        // Row 347: a boss copy put again after its own time or our event (or first put) is eased from where its
        // game has it to its owner's place (coop_rejoin_ease.h), not put there in one frame.
        {
            const double now_ms = static_cast<double>(SteadyNowMs());
            // enemy-sync phase 2: plain enemy copies of the brain path too (back from their own time or a sample
            // gap: eased, not snapped); their first put is exact (a room entered after its owner).
            const bool plain_eased = CoopBossNative::TheTable().HeldFromFirstOn();
            std::vector<u64> own_recoil;  // P7: not put this frame
            for (Mover::Pose& p : wish) {
                const auto name = names_.find(p.actor);
                // Copies only: never our own boss's row 178 put back (one frame, its fight start at once).
                const u8 owner = sync_.OwnerAt(p.actor);
                if (p.asleep || owner == 0 || owner == self_ || name == names_.end()) {
                    continue;
                }
                const bool boss = IsBossOrPart(name->second.first);
                if (!boss && !(plain_eased && OnBrainPath(name->second.first))) {
                    continue;
                }
                std::array<float, 12> game{};
                std::optional<CoopRejoinEase::Vec3> actual;
                std::optional<CoopRejoinEase::Quat> actual_turn, target_turn;
                bool read = true;
                for (std::size_t i = 0; i < game.size() && read; ++i) {
                    const auto v = r.Get<float>(p.actor + kActorPosition + 4 * i);
                    read = v.has_value();
                    game[i] = v.value_or(0.0f);
                }
                if (read) {
                    actual = CoopRejoinEase::Vec3{game[0], game[1], game[2]};
                    if (p.rotation) {
                        Mat3 m{};
                        std::copy(game.begin() + 3, game.end(), m.begin());
                        actual_turn = QuatOf(m);
                    }
                }
                if (p.rotation) {
                    Mat3 m{};
                    std::copy(p.transform.begin() + 3, p.transform.end(), m.begin());
                    target_turn = QuatOf(m);
                }
                const CoopRejoinEase::Vec3 target{p.transform[0], p.transform[1], p.transform[2]};
                auto eased = rejoin_.Place(p.actor, target, target_turn, actual, actual_turn, now_ms, boss);
                // design-boss-copies-0152 P7: its own recoil from our hit, then its way back.
                if (const auto put = recoil_.Step(p.actor, CoopHitWindow::ThePlaying().Has(p.actor), target, target_turn,
                                                  actual, actual_turn, now_ms)) {
                    if (put->leave) {
                        own_recoil.push_back(p.actor);
                        continue;
                    }
                    eased = CoopRejoinEase::Placed{put->position, put->rotation};
                }
                if (!eased) {
                    continue;
                }
                std::copy(eased->position.begin(), eased->position.end(), p.transform.begin());
                if (eased->rotation) {
                    const Mat3 m = MatOf(*eased->rotation);
                    std::copy(m.begin(), m.end(), p.transform.begin() + 3);
                }
                p.velocity.reset();  // written where eased (the Follower starts again once it is there)
            }
            rejoin_.EndFrame();
            recoil_.EndFrame();
            if (!own_recoil.empty()) {
                std::erase_if(wish, [&own_recoil](const Mover::Pose& p) {
                    return std::find(own_recoil.begin(), own_recoil.end(), p.actor) != own_recoil.end();
                });
            }
        }
        NpcAnim(memory, r, now_us, removes, wish, plays);
        Aggro(r, now_us);
        WaitBalls(r, wish);
        const std::size_t placed = wish.size();
        TheMover().Want(main_, std::move(wish), std::move(removes), std::move(plays), sync_.HolderSleeps());
        if (now_us - drift_at_ >= kDriftLogUs) {
            const auto [moved, deleted, played, framed] = TheMover().TakeCounts();
            if (const auto [uneven_avg, uneven_max, uneven_n] = TheMover().TakeUneven(); uneven_n > 0) {
                LOG_INFO(Core, "coop: objects: followed copies' steps uneven avg {:.4f} max {:.3f} m over {} "
                               "(issue 239: a step against the one before)",
                         uneven_avg, uneven_max, uneven_n);
            }
            for (const auto& d : CoopCopyDelay::Instance().TakeStats()) {
                // build-sync-enemies-0144 P3: each owner's enemy copies' delay and why.
                LOG_INFO(Core, "coop: objects: copy delay player {}: extra {} ms, {} samples late avg {} max {} ms, "
                               "spacing avg {} max {} ms, starved {} of {} draws, raised {} lowered {}; shown {} ms late",
                         d.owner, d.extra_us / 1000, d.samples, d.late_avg_us / 1000, d.late_max_us / 1000,
                         d.spacing_avg_us / 1000, d.spacing_max_us / 1000, d.starved, d.shows, d.raises, d.lowers,
                         CoopObjects::Sync::ShownDelayUs(d.owner) / 1000);
            }
            if (const auto [started, skipped] = TheMover().TakeNodeStarts(); started + skipped > 0) {
                LOG_INFO(Core, "coop: world: push node starts run {}, skipped {} (block gone, another "
                               "node, or busy by then)",
                         started, skipped);
            }
            if (drift_count_ > 0 || moved > 0 || deleted > 0 || played > 0 || framed > 0 ||
                sync_.HurtsTaken() + sync_.HurtsMissed() > 0) {
                LOG_INFO(Core,
                         "coop: objects: share placed {} copies; off from where we put them "
                         "avg {:.3f} max {:.3f} over {}; game calls: {} moves, {} deletes, {} "
                         "plays, {} frame sets; hurts taken {} missed {} (boss hits to its Life step {}, boss part kills to "
                         "its Life step {} ({} held until the owner's death), dying copies finished {}); own hits "
                         "kept while a replay waited {}; kept changes taken as the owner's {}; boss copies kept in the "
                         "room {}",
                         placed, drift_count_ ? drift_sum_ / drift_count_ : 0.0f,
                         drift_max_, drift_count_, moved, deleted, played, framed, sync_.HurtsTaken(),
                         sync_.HurtsMissed(), sync_.BossHitsStepped(), sync_.PartKillsStepped(),
                         sync_.PartKillsHeld(), sync_.DyingFinished(),
                         sync_.OwnHitsKept(), sync_.KeptTaken(), sync_.BossCopiesKept());
            }
            if (const auto [eased, longest] = rejoin_.TakeCounts(); eased > 0) {
                LOG_INFO(Core, "coop: objects: share {} boss copy put(s) eased back to the owner's place (longest "
                               "{:.2f} m, row 347)",
                         eased, longest);
            }
            // Issue 101: which copy was furthest from where we put it, so
            // one run tells a copy the setter does not hold (a flying or
            // sleeping enemy) from the AI's own small pull.
            if (asleep_placed_ > 0) {
                LOG_INFO(Core,
                         "coop: objects: share {} copy-frames placed while asleep (owner's "
                         "place within {:.0f} m of our Link, issue 101)",
                         asleep_placed_, kAsleepPlaceM);
                asleep_placed_ = 0;
            }
            if (debug_ && drift_worst_ != 0 && drift_max_ >= kDriftWorstM) {
                LOG_INFO(Core, "coop: objects: share worst copy {:#x} '{}' off {:.2f} m", drift_worst_,
                         r.Name(drift_worst_), drift_max_);
            }
            if (release_) {
                const auto [cleared, clear, dropped] = TheMover().TakeReleases();
                if (cleared + clear + dropped > 0) {
                    LOG_INFO(Core,
                             "coop: objects: release: {} that became ours had bit 23 set "
                             "(cleared), {} had it clear, {} skipped (over 64 in a frame)",
                             cleared, clear, dropped);
                }
            }
            drift_at_ = now_us;
            drift_sum_ = 0.0f;
            drift_max_ = 0.0f;
            drift_worst_ = 0;
            drift_count_ = 0;
        }
    }

    // The cheat items (coop_cheat_items.h), topped up once a second.
    void Cheat(Core::System& system) {
        CoopHook::EmulatorMemory memory(system.ApplicationMemory(), main_);
        for (const auto& note : CoopCheatItems::TopUp(memory, cheat_state_)) {
            LOG_INFO(Core, "coop: objects: {}", note);
        }
    }

    static u64 FindMain(Core::System& system, Kernel::KProcess* process) {
        Loader::AppLoader::Modules modules;
        if (system.GetAppLoader().ReadNSOModules(modules) != Loader::ResultStatus::Success ||
            modules.empty()) {
            modules = Core::FindModules(process);
        }
        for (const auto& [address, name] : modules) {
            if (name == "main" || name.starts_with("main.")) {
                return address;
            }
        }
        return GetInteger(Core::FindMainModuleEntrypoint(process));
    }

    // The actors on the live list. False when the list changed under us.
    bool List(Reader& r, std::vector<u64>& out) {
        u64 head = 0;
        std::size_t walked = 0;
        const bool whole = ListActors(r, main_, out, &head, &walked);
        // Row 267: once per game process whatever the caller. Not first_: that is cleared only by Walk(), which
        // runs only with LICHII_COOP_DEBUG_OBJECTS, so in normal play every Collect()/Pivot() scan said it.
        if (whole && !list_said_) {
            list_said_ = true;
            LOG_INFO(Core, "coop: objects: list head {:#x}, {} entries, {} actors", head, walked,
                     out.size());
        }
        return whole;
    }

    void Walk(Reader& r) {
        std::vector<u64> list;
        if (!List(r, list)) {
            return;  // the list changed under us; try the next frame
        }
        const std::unordered_set<u64> seen(list.begin(), list.end());
        for (const u64 a : seen) {
            auto [it, added] = actors_.try_emplace(a);
            Actor& actor = it->second;
            actor.missed = 0;
            if (added) {
                actor.name = r.Name(a);
                const auto placement = r.Ptr(a + kActorPlacement);
                actor.hash = placement ? r.Get<u64>(*placement + kPlacementHash).value_or(0) : 0;
                if (!first_) {
                    LogPose(r, "+", a, actor);
                }
            }
            if (IsShared(actor.name)) {  // enemies and breakables
                Life(r, a, actor);
            }
            // (Design enemy-sync phase 3: the Gold Skulltula's yaw note is gone; it turns to whoever owns it.)
            if (actor.name.find("PivotedFloor") != std::string::npos) {
                TurnNote(r, a, actor);
            }
            if (actor.name.starts_with("Enemy_ReDead") || actor.name.starts_with("Enemy_Gibdo")) {
                ScreamNote(r, a, actor);
            }
        }
        LinkHitNote(r);
        for (auto it = actors_.begin(); it != actors_.end();) {
            if (seen.contains(it->first) || ++it->second.missed < 2) {
                ++it;
                continue;
            }
            LOG_INFO(Core, "coop: objects: - {} {:#x} hash {:#x}", it->second.name, it->first,
                     it->second.hash);
            it = actors_.erase(it);
        }
        first_ = false;
        CoopMemProbe::Note(CoopMemProbe::Source::walk,  // issue #242: the once-a-minute `mem:` line's counts
                           {actors_.size(), anim_logged_.size(),
                            CoopMemProbe::TableBytes(actors_) + CoopMemProbe::TableBytes(anim_logged_)});
    }

    // design-child-ids-0142 phase 1 (coop_child_probe.h FindSlot): each made actor of a holder child kind (no placement
    // hash) is looked for in the holders of the live makers of its kind in this walk, nearest first; the place in the
    // holder's own list is its slot (Seen::child_slot), read once per child life.
    void ChildSlots(Reader& r, std::vector<Seen>& seen) {
        const auto read = [&r](u64 at, void* out, std::size_t size) { return r.Read(at, out, size); };
        std::unordered_set<u64> now;
        for (Seen& s : seen) {
            now.insert(s.address);
            if (s.hash != 0 && s.hash != ~u64{0}) continue;
            const auto rows = CoopChildProbe::MakersOf(s.name);
            if (rows.empty() || CoopChildProbe::IsEachGamesOwn(s.name)) continue;
            SlotReadState& st = slot_reads_[s.address];
            if (!st.slot && st.tries < (st.pending ? kSlotPendingTries : kSlotTries)) {
                ++st.tries;
                st.pending = false;
                std::vector<std::pair<float, const Seen*>> makers;
                for (const Seen& m : seen) {
                    if (m.address == s.address) continue;
                    const bool kind = std::any_of(rows.begin(), rows.end(),
                                                  [&m](const CoopChildProbe::Holder* h) { return h->maker == m.name; });
                    if (!kind) continue;
                    float d2 = 0.0f;
                    for (std::size_t i = 0; i < 3; ++i) {
                        const float d = m.position[i] - s.position[i];
                        d2 += d * d;
                    }
                    if (std::isfinite(d2) && d2 <= kSlotMakerReachM * kSlotMakerReachM) makers.emplace_back(d2, &m);
                }
                std::sort(makers.begin(), makers.end(),
                          [](const auto& a, const auto& b) { return a.first < b.first; });
                for (const auto& [d2, m] : makers) {
                    for (const CoopChildProbe::Holder* h : rows) {
                        if (h->maker != m->name) continue;
                        const auto got = CoopChildProbe::FindSlot(read, m->address, s.address, h->hash);
                        st.pending = st.pending || got.pending;
                        if (!got.item) continue;
                        st.slot = ChildSlotSeen{m->address, h->hash, *got.item};
                        if (slot_said_.insert(s.name + "/" + std::string(h->holder)).second) {
                            LOG_INFO(Core, "coop: child-slot: {} of {} sits in its holder {} item {}", s.name, m->name,
                                     h->holder, *got.item);
                        }
                        break;
                    }
                    if (st.slot) break;
                }
                if (!st.slot && !st.pending && st.tries >= kSlotTries && slot_said_.insert(s.name).second) {
                    LOG_INFO(Core, "coop: child-slot: {} found in no live maker's holder ({} walks): today's rule for it",
                             s.name, kSlotTries);
                }
            }
            if (st.slot) s.child_slot = st.slot;
            s.child_slot_pending = !st.slot && st.pending && st.tries < kSlotPendingTries;
        }
        for (auto it = slot_reads_.begin(); it != slot_reads_.end();) {
            it = now.contains(it->first) ? std::next(it) : slot_reads_.erase(it);
        }
    }
    static constexpr float kSlotMakerReachM = 60.0f;  // makers further than this from a fresh child are not searched

    // design-child-ids-0142 phase 0 (coop_child_probe.h): each holder maker (coop_holders.inc) is noted when first
    // seen; each made child of a holder kind (no placement hash) first seen gets one line naming the maker whose
    // memory holds it and where (the item), the path back, its state and how long after its maker it came; a child's
    // later state change gets one line (N3: a sleeping slot actor woken). Reads only; nothing is sent or written.
    void ChildProbe(Reader& r, u64 now_us) {
        std::vector<u64> list;
        if (!List(r, list)) {
            return;  // the list changed under us; try the next scan
        }
        const std::unordered_set<u64> seen(list.begin(), list.end());
        std::vector<std::pair<u64, const ProbeActor*>> fresh;
        for (const u64 a : seen) {
            auto [it, added] = probe_actors_.try_emplace(a);
            ProbeActor& p = it->second;
            p.missed = 0;
            const u32 state = r.Get<u32>(a + kActorState).value_or(0);
            if (added) {
                p.name = r.Name(a);
                const auto placement = r.Ptr(a + kActorPlacement);
                p.hash = placement ? r.Get<u64>(*placement + kPlacementHash).value_or(0) : 0;
                p.first_us = now_us;
                p.state = state;
                p.maker = CoopChildProbe::IsMaker(p.name);
                p.child = (p.hash == 0 || p.hash == ~u64{0}) && !CoopChildProbe::MakersOf(p.name).empty();
                if (p.maker) {
                    LOG_INFO(Core, "coop: child-probe: maker {} {:#x} hash {:#x} state {}", p.name, a, p.hash, state);
                }
                if (p.child) fresh.emplace_back(a, &p);
                continue;
            }
            if (p.child && state != p.state) {
                LOG_INFO(Core, "coop: child-probe: child {} {:#x} state {} -> {}", p.name, a, p.state, state);
            }
            p.state = state;
        }
        const auto read = [&r](u64 at, void* out, std::size_t size) { return r.Read(at, out, size); };
        for (const auto& [a, p] : fresh) {
            bool any = false;
            for (const CoopChildProbe::Holder* h : CoopChildProbe::MakersOf(p->name)) {
                for (const u64 m : seen) {
                    const auto mk = probe_actors_.find(m);
                    if (mk == probe_actors_.end() || mk->second.name != h->maker) continue;
                    const auto slot = CoopChildProbe::FindPaths(read, m, a);
                    if (slot.paths.empty() && !slot.budget) continue;  // another maker of the kind: not its child
                    const auto back = CoopChildProbe::FindPaths(read, a, m);
                    const long long after = static_cast<long long>((now_us - mk->second.first_us) / 1000);
                    LOG_INFO(Core, "coop: child-probe: {}",
                             CoopChildProbe::Line(p->name, a, h->maker, mk->second.hash, m, *h, slot, back, p->state,
                                                  after));
                    any = true;
                }
            }
            if (!any) {
                LOG_INFO(Core, "coop: child-probe: child {} {:#x} state {}: in no live maker's memory (searched "
                               "every live maker of its kind)", p->name, a, p->state);
            }
        }
        for (auto it = probe_actors_.begin(); it != probe_actors_.end();) {
            if (seen.contains(it->first) || ++it->second.missed < 2) {
                ++it;
                continue;
            }
            it = probe_actors_.erase(it);  // gone (an address reused later is a new actor)
        }
    }

    // The Forest Temple basement's turning floor (Obj_ForestTemple_PivotedFloor_A_01, docs/dungeon.md "The
    // turning floor"): its yaw from its 3x3 (+0x328), said when it has turned 5 degrees or more since the last
    // line, with the time, so a push's turn (its steps and how long one takes) can be read from the log. Read only.
    void TurnNote(Reader& r, u64 a, Actor& actor) {
        const auto m = r.Get<std::array<float, 9>>(a + kActorRotation);
        if (!actor.turn_seen) {
            actor.turn_seen = true;
            if (m) {
                LOG_INFO(Core, "coop: objects: {} {:#x} first turn read: 3x3 {:.3f} {:.3f} {:.3f} / {:.3f} {:.3f} {:.3f} / "
                               "{:.3f} {:.3f} {:.3f}",
                         actor.name, a, (*m)[0], (*m)[1], (*m)[2], (*m)[3], (*m)[4], (*m)[5], (*m)[6], (*m)[7], (*m)[8]);
            } else {
                LOG_INFO(Core, "coop: objects: {} {:#x} first turn read: its 3x3 cannot be read", actor.name, a);
            }
        }
        if (!m || !std::isfinite((*m)[2]) || !std::isfinite((*m)[8])) {
            return;
        }
        const float yaw = std::atan2((*m)[2], (*m)[8]) * 57.29578f;
        float moved = std::isnan(actor.yaw_said) ? 180.0f : std::fabs(yaw - actor.yaw_said);
        moved = std::min(moved, 360.0f - moved);
        if (moved < 5.0f) {
            return;
        }
        actor.yaw_said = yaw;
        LOG_INFO(Core, "coop: objects: {} {:#x} yaw {:.1f} at {} ms", actor.name, a, yaw,
                 CoopEvery::NowUs() / 1000);
    }

    // Redead scream probe (enemy survey, 2026-11-21: the scream freezes only the owner's Link): a Redead's or
    // Gibdo's animation as it changes, and every new hit our Link takes (who, how much, the hit's kind words
    // +0x250.., our Link's animation), so a scream's freeze can be told apart: a hit with its own kind, or none.
    // Debug walk only. Read only.
    void ScreamNote(Reader& r, u64 a, Actor& actor) {
        const auto anim = Animation(r, a);
        const std::string name = anim ? anim->name : std::string();
        if (name == actor.anim_said) {
            return;
        }
        actor.anim_said = name;
        const u64 link = TheLinkActor().load();
        float apart = -1.0f;
        if (link != 0) {
            const auto la = r.Get<std::array<float, 3>>(link + kActorPosition);
            const auto ea = r.Get<std::array<float, 3>>(a + kActorPosition);
            if (la && ea) {
                const float dx = (*la)[0] - (*ea)[0], dz = (*la)[2] - (*ea)[2];
                apart = std::sqrt(dx * dx + dz * dz);
            }
        }
        LOG_INFO(Core, "coop: scream: {} {:#x} plays '{}' (our Link {:.1f} m away)", actor.name, a, name, apart);
    }

    void LinkHitNote(Reader& r) {
        const u64 link = TheLinkActor().load();
        if (link == 0) {
            return;
        }
        const auto table = r.Ptr(link + kActorComponents);
        const auto life = table ? r.Ptr(*table + kComponentLife) : std::nullopt;
        // The step's copy of the record it took last (Life+0x1b20.., its Fingerprint; +0x1b18 is the attacker's link
        // id): a hit of our game's own, not our replay on our Link (CoopHitReplay::MovesSince, replay-handle-0122).
        const auto id = life ? TakenPrint(r, *life) : std::nullopt;
        if (!id) {
            return;
        }
        const CoopHitReplay::StepLook now{*id, TheMover().TakenId(*life)};
        const std::optional<CoopHitReplay::StepLook> before = std::exchange(link_hit_said_, now);
        if (!before || !CoopHitReplay::MovesSince(*before, now, TheMover().ReplayPrint(*life)).own) {
            return;
        }
        const auto rec = r.Get<coop::protocol::HitRecord>(*life + kHitRecord);
        const u64 attacker = HitAttacker(r, *life);
        std::string words;
        if (rec) {
            for (std::size_t i = 0; i < kPvpKindWords; ++i) {
                words += fmt::format("{}{:08x}", i ? " " : "", (*rec)[CoopHitReplay::kRecKind + i]);
            }
        }
        const auto anim = Animation(r, link);
        LOG_INFO(Core, "coop: scream: our Link took hit {:#x} from {} ({:#x}), {} quarters, kind [{}], Link plays '{}'",
                 *id, attacker != 0 ? r.Name(attacker) : std::string("nobody"), attacker,
                 r.Get<s32>(*life + kLifeHurt).value_or(0), words, anim ? anim->name : std::string());
    }

    void LogPose(Reader& r, const char* what, u64 a, const Actor& actor) {
        const auto x = r.Get<float>(a + kActorPosition);
        const auto y = r.Get<float>(a + kActorPosition + 4);
        const auto z = r.Get<float>(a + kActorPosition + 8);
        const auto state = r.Get<u32>(a + kActorState);
        LOG_INFO(Core, "coop: objects: {} {} {:#x} state {} at {:.2f} {:.2f} {:.2f} hash {:#x}",
                 what, actor.name, a, state.value_or(0), x.value_or(0.0f), y.value_or(0.0f),
                 z.value_or(0.0f), actor.hash);
    }

    void Life(Reader& r, u64 a, Actor& actor) {
        const auto table = r.Ptr(a + kActorComponents);
        const auto life = table ? r.Ptr(*table + kComponentLife) : std::nullopt;
        if (!life) {
            return;
        }
        const auto value = r.Ptr(*life + kLifeValue);
        const auto max = r.Ptr(*life + kLifeMax);
        if (!value || !max) {
            return;
        }
        const std::array<s32, 4> now{
            r.Get<s32>(*value + 8).value_or(-1), r.Get<s32>(*max + 8).value_or(-1),
            r.Get<s32>(*life + kLifeCopy).value_or(-1), r.Get<s32>(*life + kLifeCopy + 4).value_or(-1)};
        if (actor.life && (*actor.life)[0] == now[0] && (*actor.life)[1] == now[1]) {
            return;  // the copy alone moves a frame or two later; not logged
        }
        LOG_INFO(Core, "coop: objects: life {} {:#x} hash {:#x}: {} -> {} of {} (copy {} of {})",
                 actor.name, a, actor.hash, actor.life ? (*actor.life)[0] : now[0], now[0], now[1],
                 now[2], now[3]);
        if (actor.life && now[0] < (*actor.life)[0]) {
            // A hit: the hit record the Life step reads (+0x1f0..+0x2f0) and
            // the copy it keeps of the last one (+0x1b00..+0x1bb0), in hex.
            for (const auto [from, to] : {std::pair<u64, u64>{0x1f0, 0x2f0}, {0x1b00, 0x1bb0}}) {
                std::string hex;
                for (u64 o = from; o < to; o += 4) {
                    hex += fmt::format("{:08x}{}", r.Get<u32>(*life + o).value_or(0),
                                       (o - from) % 32 == 28 ? " | " : " ");
                }
                LOG_INFO(Core, "coop: objects: hit record {} +{:#x}: {}", actor.name, from, hex);
            }
        }
        actor.life = now;
    }

    u8 self_ = 0;
    std::unordered_set<std::string> vtables_logged_;
    std::unordered_map<u64, std::string> anim_logged_;
    unsigned anim_lines_ = 0;
    std::optional<Mover::Pose> drive_pose_;
    // Issue 200 (npc-anim): the log of our event's claim and of NPC copies.
    std::size_t npc_claimed_ = 0;
    u64 event_began_us_ = 0;    // row 97: EventLog
    u64 event_still_us_ = 0;
    std::set<u64> event_partners_;
    std::set<std::string> member_said_;  // row 97: names whose event member read was logged this event
    static constexpr std::size_t kMemberSaidMax = 32;
    // G1: the game's own member test in the log: our Link's last line, and each actor's last line
    // while an event runs (by address: cleared when no event runs and our Link's member is idle).
    std::string link_member_said_;
    std::map<u64, std::string> members_said_;
    static constexpr std::size_t kMembersSaidMax = 160;
    CoopEventMember::MemberLogFold members_fold_;  // log-spam-0140: same name, state and slots said once an event
    std::size_t npc_ours_ = 0;     // how many of them the server gave us (log)
    u64 npc_log_at_ = 0;
    u64 npc_calls_at_ = 0;  // the 5 s line of the walking townspeople
    u64 boss_anim_at_ = 0;  // design-boss-copy-smooth-0151 P1: the 10 s boss copy anim lines
    std::unordered_map<u64, std::vector<CoopNpcAnim::PlayCount>> anim_play_counts_;  // S1: our bosses' slots
    // S5: each boss copy's draws since the last 10 s line: starved, and left to its own event
    // (no put of ours). How far it moved by itself between our puts (S3) is the Mover's: TakeMoved.
    struct BossPose {
        std::string name;
        std::size_t draws = 0;
        std::size_t starved = 0;
        std::size_t left = 0;
        std::size_t by_bones = 0;  // design-boss-copies-0152: drawn by its owner's bones (P5 counts it; 0 before)
        u64 behind_us = 0;         // P0: how late it is shown now
        // design-boss-copies-0152 P0 (N2): where the copy stands at the present, after its own update, against our put.
        float off_sum = 0.0f;
        float off_max = 0.0f;
        std::size_t off_n = 0;
    };
    std::unordered_map<u64, BossPose> boss_pose_;
    std::unordered_map<u64, u8> npc_owner_;  // the owner each NPC copy was last logged with
    u64 drive_enemy_ = 0;
    u64 drive_log_at_ = 0;
    u64 drive_hurt_at_ = 0;
    float drift_sum_ = 0.0f;
    float drift_max_ = 0.0f;
    u64 drift_worst_ = 0;  // the copy at drift_max_
    static constexpr float kDriftWorstM = 1.0f;
    std::size_t drift_count_ = 0;
    u64 drift_at_ = 0;
    bool boss_own_said_ = false;  // row 130: the last 'boss copies run their own' line logged
    // design-enemy-status-looks P1 (C4a): the copies frozen by a condition we started, as of the last frame.
    std::vector<u64> status_frozen_;
    CoopStatus::BossGuesses boss_guesses_;  // design-enemy-status-looks P4 (C4b / U9)
    bool StatusFrozen(u64 address) const {
        return std::find(status_frozen_.begin(), status_frozen_.end(), address) != status_frozen_.end();
    }
    CoopHitWindow::Recoil recoil_;  // design-boss-copies-0152 P7
    CoopRejoinEase::RejoinEase rejoin_;  // row 347: boss copies eased back to their owner's place
    std::string rejoin_scene_;            // enemy-sync phase 2: rejoin_ forgets everything on a scene change
    CoopEvery::Every scan_{CoopEvery::kTwoFramesUs};
    CoopPivot::Follower pivot_;
    std::optional<CoopHitReplay::StepLook> link_hit_said_;  // the scream probe: our Link's Life, last look
    u64 link_hit_id_ = CoopHitReplay::kNoPrint;  // row 230 (NoteOurLinkHit): the last take (print) of our Link's Life
    // Row 230: when to log our Link's reaction to a shared scream (0: none due).
    static constexpr u64 kScreamLookUs = 500'000;
    u64 scream_look_us_ = 0;
    CoopPresenceGates::Probe presence_;  // row 233
    std::string presence_scene_;

    // Row 234 (Geno's survey): Volvagia's arena drops its rocks (Obj_FallingRock_A_06, from its
    // Obj_FallingRockManager's pool, aimed at the game's own Link: QueryDungeonGetPlayerPos) when Volvagia's
    // FallRockActivate plug switches it on; co-op shares none of them. Whether a game that does not own her drops
    // its own is the live check: at most every 5 s, while new rocks come, one line with how many. Read only.
    std::set<u64> rocks_seen_;
    std::size_t rocks_new_ = 0;
    u64 rocks_said_us_ = 0;
    void NoteFallingRocks() {
        std::set<u64> now;
        for (const auto& [a, known] : names_) {
            if (known.first.starts_with("Obj_FallingRock_")) {
                now.insert(a);
                rocks_new_ += rocks_seen_.contains(a) ? 0 : 1;
            }
        }
        rocks_seen_ = std::move(now);
        const u64 now_us = CoopEvery::NowUs();
        if (rocks_new_ == 0 || now_us - rocks_said_us_ < 5'000'000) {
            return;
        }
        LOG_INFO(Core, "coop: objects: rocks: {} new falling rocks in our game since the last line ({} live)",
                 rocks_new_, rocks_seen_.size());
        rocks_new_ = 0;
        rocks_said_us_ = now_us;
    }

    // Row 230: the hits our Link's Life step took since the last walk (NoteOurLinkStepHit: the step sets and clears
    // its hit id inside one frame, so the walk itself never reads one), each with its kind words, the life it took
    // and the attacker's place (the record's +0x2a0; its +0x240 word is a handle, not an actor), for the
    // Sync: a screamer of ours at that place shares its scream.
    void NoteOurLinkHit() {
        std::vector<LinkStepHit> hits;
        {
            std::lock_guard lock(LinkStepHitsMutex());
            hits.swap(TheLinkStepHits());
        }
        for (const LinkStepHit& h : hits) {
            if (SteadyNowMs() - h.at_ms > kLinkStepHitMs) {
                continue;  // (a walk that did not run for a while: an old hit is no scream now)
            }
            if (h.id == link_hit_id_) {
                continue;  // (the same hit, seen by a second step)
            }
            link_hit_id_ = h.id;
            std::array<std::uint32_t, coop::protocol::kStrikeKindWords> kind{};
            for (std::size_t i = 0; i < kind.size(); ++i) {
                kind[i] = h.record[CoopHitReplay::kRecKind + i];
            }
            coop::protocol::Vec3 from{};
            for (std::size_t i = 0; i < 3; ++i) {
                std::memcpy(&from[i], &h.record[CoopHitReplay::kRecFrom + i], 4);
            }
            sync_.NoteOurLinkHit(from, kind, std::max(h.sum, 0));
        }
    }
    u64 pivot_actor_ = 0;
    u64 pivot_look_ms_ = 0;
    std::optional<std::int32_t> pivot_dir_said_;
    u64 pivot_grab_ms_ = 0;                                 // row 362: PivotGrabNote's next read
    std::optional<std::array<int, 6>> pivot_grab_said_;  // row 362: its last line (PivotGrabNote)
    CoopHook::MapView pivot_view_;
    std::map<u64, CoopPivot::DirFollower> capstans_;  // Capstans: the scene's mirrors or statue
    std::map<u64, int> capstan_unread_;               // by actor: looks in a row that read no keys
    u64 capstan_ms_ = 0;                              // its next look
    u64 capstan_look_ms_ = 0;                         // its next search of the actor list
    CoopFightCount::Counter fight_counter_;           // FightCount
    CoopFightCount::FightOption fight_option_;        // FightCount: "Multiplayer fights" as the fight began
    CoopFightCount::Writer fight_writer_;
    std::string fight_scene_;         // the scene it counts in (empty: no session, or no scene)
    bool fight_absent_said_ = false;  // "no such flag", said this session
    CoopEvery::Every cheat_every_{CoopEvery::kSecondUs};
    CoopCheatItems::State cheat_state_;
    CoopEvery::Every share_every_{CoopEvery::kTwoFramesUs};
    // fix-title-stuck-quiet-0144: the always-on made count (Collect): the last good scan's addresses and scene.
    CoopMadeDiff::Tracker made_diff_;
    const std::string* collect_scene_ = nullptr;
    std::string made_scene_;
    bool made_have_scene_ = false;
    bool sharing_ = false;
    CoopCopyAwake::TargetWatch awake_target_;  // fix-copy-near-stays-awake-0153: the target our game does not run
    CoopCopyLook::Gate copy_look_gate_;  // rca-copy-hidden-torchslug-0144: the look line
    [[maybe_unused]] bool awake_said_no_event_ = false;  // design-enemy-copy-awake-0145 phase 2: the emulator's line, once
    std::size_t blast_drops_logged_ = 0;
    unsigned chests_twice_seen_ = 0;  // sync_.ChestsOpenedTwice() passed on (issue 195)
    std::size_t present_logged_ = ~std::size_t{0};
    std::pair<std::size_t, std::string> fish_logged_;  // the last FISH_LURE logged
    std::vector<coop::protocol::ObjectGroupEntry> group_logged_;
    CoopObjects::OwnerLog owner_log_;  // network thread
    std::size_t enemies_logged_ = 0;
    std::size_t refused_logged_ = 0;
    std::uint8_t decider_logged_ = 0;
    std::unordered_map<u64, std::pair<std::string, u64>> names_;  // name, hash by actor
    std::set<std::string> form_hit_kinds_;  // design-form-attack A1 4d: kinds whose first hit as ours was logged
    std::unordered_map<u64, ActorStamp> stamps_;  // what each cached name was read with (row 172)
    // Row 138(8): townspeople and animals (by actor, its placement hash) whose live logic has no area input.
    std::unordered_map<u64, u64> no_area_;
    static constexpr std::size_t kNoAreaMax = 4096;
    std::size_t area_claimed_ = 0;  // row 138(8): the log's last count of area claims
    std::unordered_map<u64, u64> life_components_;  // the actor by its Life component (shared actors with a life)
    // Difficulty: this scene visit's extra enemies (where from the game's placement data).
    CoopDifficulty::Extras extras_{CoopDifficulty::AreaOf, SpecialForExtras};
    bool extras_loaded_ = false;  // our game was without its Link since the last walk (Extras::Loaded)
    bool rogue_props_loaded_ = false;  // the same for the run's props (CoopRoguePropGame::Walk::loaded)
    CoopGohmaBrood::Brood brood_;           // Queen Gohma's extra eggs in a multiplayer fight
    bool brood_fight_ = false;
    bool brood_over_ = false;               // she is dead: the extra ones go, while we are in her scene
    std::string brood_scene_;
    std::uint8_t brood_self_ = 0;         // (SayBroodWalk, SayBroodDelete: log only)
    std::map<u64, bool> brood_seen_;      // her eggs (true) and larvae in the last walk: log only
    CoopBongoHands::Hands hands_;           // Bongo Bongo's small hands in a multiplayer fight
    std::vector<LifeWrite> hands_go_;       // those to take off, for this walk's life writes
    CoopGanonHelpers::Helpers ganon_helpers_;   // Ganon's helpers in a multiplayer fight
    std::map<u64, s32> ganon_there_;             // every one in the last walk, any game's, and its life
    std::set<u64> ganon_lowered_;               // ... those of ours whose life was brought down
    CoopGanonHelpers::Amounts ganon_said_;      // (log only)
    bool ganon_scene_ = false;
    bool ganon_held_said_ = false;              // (log only: the first dive held back)
    CoopGanonParts::IdleWatch ganon_idle_;      // (log only)
    bool hands_seen_boss_ = false;
    bool hands_fight_ = false;              // the fight has them
    bool hands_over_ = false;               // he is dead or gone: those left go, while we are in his scene
    std::string hands_scene_;
    CoopGohmaBrood::Scaler ganon_speed_;    // how fast Ganon's helpers walk, put back after
    std::set<CoopGanonHelpers::Kind> ganon_speed_said_;
    CoopGanonDownTime::Keeper ganon_down_time_;
    CoopGohmaBrood::Scaler ganon_wait_;     // his Stalfos' and Keese's waits between attacks, put back after
    std::set<CoopGanonHelpers::Kind> ganon_wait_said_;
    CoopGohmaBrood::Scaler brood_params_;   // her larvae's speeds and rests, put back after the fight
    CoopBossPieces::OpenFights ganon_fights_;
    CoopGanonEndure::Keeper ganon_endure_;  // how long Ganon endures with both arms broken (coop_ganon_sword.h)
    CoopBossPieces::Tuner like_hold_;       // how long a Like Like keeps its catch, while a friend is near
    CoopDifficulty::Horde horde_;    // difficulty: the night horde we made beside our own rolls
    // Trial of Courage P0 (coop_rogue_spawn.h): only with LICHII_COOP_ROGUE_DEV=1; off, none of these is touched.
    const bool rogue_dev_ = CoopRogueEffectsGame::DevOn();
    CoopRogueSpawn::Spawner rogue_;
    u8 rock_owner_logged_ = 0;  // fix-dmt-rocks-0144: the trail rock owner last logged (0: none)
    std::vector<std::string> form_asleep_kinds_;  // build-enemy-copy-awake-p0a-0145: form bodies said asleep (once)
    std::vector<std::string> kept_how_kinds_;     // build-enemy-copy-awake-p0c-0145: kinds the Life kept line read (once)
    CoopRogueSpawn::Spots rogue_spots_;
    CoopRogueSpawn::FrameMeter rogue_frames_;
    CoopTeleport::Grounded rogue_grounded_;
    CoopTeleport::LinkHome link_home_;  // which scene our Link stands in (each session walk; solo RogueSolo's; a load's)
    u64 link_home_ms_ = 0;              // LinkHomeNameless's last look
    u64 rogue_link_ = 0;                // our Link in this session walk (0: not listed), and whether he is in its scene
    bool rogue_link_here_ = false;
    std::vector<u64> rogue_actors_;  // the session walk's actors (Collect)
    std::unordered_map<u64, std::pair<ActorStamp, std::string>> rogue_names_;  // RogueSolo's name cache
    u64 rogue_walk_ms_ = 0;
    bool rogue_listed_ = false;  // RogueSolo gave the director a list (emptied once when done)
    // Trial of Courage P1 (coop_rogue_director.h): the run's waves (only while a run is in its waves).
    CoopRogueDirector::Director rogue_run_;
    std::string rogue_kinds_scene_;   // RogueKinds: the scene its marks are of
    bool rogue_kinds_marked_ = false;
    // design-rogue-field-arena F1 (RogueEdge, RogueRollDied).
    CoopRogueArena::EdgeWatch rogue_edge_;
    std::set<u64> rogue_roll_dead_;   // solo: dead rolls counted (until they leave the walk)
    u64 rogue_roll_kills_ = 0;        // solo: their kill keys
    std::map<u64, CoopRogueSpawn::Point> rogue_at_;  // the last walk's living enemies (RogueEliteDeath)
    bool rogue_prop_flame_ = false;   // RoguePropFlames: a torch of the run's was lit once
    // design-rogue-field-arena F0 (RogueField; measure only).
    std::string rogue_field_scene_;
    CoopRogueSpawn::FieldWatch rogue_field_;
    CoopRogueSpawn::FarCheck rogue_far_;
    std::string rogue_ring_said_;  // build-trial-spots-0144: the last ring fill line said (said again only changed)
    CoopRogueBoss::Watch rogue_boss_watch_;  // design-rogue-bosses B0
    CoopRogueSpawn::InWatch rogue_in_;            // field arena F6: samples in/s
    CoopRogueArena::AsleepWatch rogue_asleep_;    // field arena F2 rule 3: our own asleep run enemies
    CoopRogueSpawn::PullCheck rogue_pull_;
    bool rogue_field_said_ = false;
    CoopPaintingRide::Watch painting_ride_;  // fix-phantom-ride-handover-0152
    CoopBossRally::OurReturns our_returns_;  // fix-phantom-ganon-rally-0152
    CoopBossRally::BallPass ball_pass_;      // fix-rally-ball-dies-on-copy-0152
    CoopBossRally::ReturnWatch return_watch_;
    CoopBossRally::BallAge ball_age_;        // fix-ganondorf-ball-far-0153 (log only)
    CoopBossRally::BallWait ball_wait_;      // fix-rally-ball-waits-for-player-0152
    std::vector<u64> rally_wait_;            // the last walk's rally balls, and their boss (0: none)
    u64 rally_wait_boss_ = 0;
    u64 rally_at_said_ms_ = 0;               // fix/boss-rally-fable-0152
    std::vector<u64> rally_said_;    // rows 177/211: the rally balls sent back by our Link in the last walk (said once)
    u64 share_now_us_ = 0;  // this Share's server time (WriteLife)
    // The scene the save's Gold Skulltula keys were fed for (issue 89, Share's
    // key scan): a scene's actors are made once, so one scan a scene is enough.
    std::string keys_scene_;
    // The Gold Skulltula placements known to be 1 here, and the scene that set the
    // baseline (issue 89, 2026-11-17): a key that is 1 now and was 0 at the
    // baseline is one this game took, and its Skulltula and token go at once
    // (a token made and taken between two walks was never sent as a break).
    std::set<u64> gold_taken_;
    std::string gold_baseline_scene_;
    std::int32_t gold_baseline_tokens_ = 0;
    CoopEvery::Every gold_sweep_{CoopEvery::kHalfSecondUs};  // the token count, twice a second
    // A new session, the title, or a new game run: what the last save's keys said
    // is forgotten, so the next save's own keys are read (review of #257: a
    // player who reconnects and loads another save must not have that save's
    // untaken Gold Skulltulas deleted). Same thread as Share.
    void ForgetGold() {
        keys_scene_.clear();
        gold_taken_.clear();
        gold_baseline_scene_.clear();
        gold_baseline_tokens_ = 0;
        gold_sweep_.Reset();
    }
    // The room's syncs that keep server times and otherwise start over only on a scene change. Each hosting's clock
    // starts at 0: hosting or joining again in the same scene, they would send nothing (or follow a player who is
    // gone) until the new clock passed the old one. What the ended session still had waiting goes too. Same thread
    // as Share.
    void ForgetRoomClocks() {
        platforms_.Reset();
        counters_.Reset();
        doors_.Reset();
        mover_probe_ = {};
        mover_probe_due_us_ = 0;
        counter_said_us_ = 0;
        actor_events_said_us_ = 0;
        {
            std::lock_guard lock(platforms_mutex_);
            platforms_in_.clear();
            counters_in_.clear();
        }
        std::lock_guard lock(doors_mutex_);
        doors_in_.clear();
    }
    Sync sync_;
    CoopDigest::Log digest_;  // sync digest lines (Share)
    Kernel::KProcess* process_ = nullptr;
    u64 main_ = 0;
    bool first_ = true;  // Walk()'s first pass (debug only): no "+" lines for what was there already
    bool list_said_ = false;  // row 267: the list head line said for this game process
    std::unordered_map<u64, Actor> actors_;
    struct ProbeActor {  // design-child-ids-0142 phase 0 (ChildProbe)
        std::string name;
        u64 hash = 0;
        u64 first_us = 0;
        u32 state = 0;
        unsigned missed = 0;
        bool maker = false;
        bool child = false;
    };
    std::unordered_map<u64, ProbeActor> probe_actors_;
};

Objects& Instance() {
    static Objects objects;  // first called on the present thread
    static const bool once = [] {
        objects.debug_ = EnvFlag("LICHII_COOP_DEBUG_OBJECTS");
        objects.child_probe_ = EnvFlag("LICHII_COOP_CHILD_PROBE");  // design-child-ids-0142 phase 0: log only
        // design-child-ids-0142 phase 1: the kill switch (on unless LICHII_COOP_CHILD_SLOTS=0).
        objects.child_slots_ = EnvOnUnlessZero("LICHII_COOP_CHILD_SLOTS");
        objects.aggro_ = EnvFlag("LICHII_COOP_DEBUG_AGGRO");
        objects.cheat_ = EnvFlag("LICHII_COOP_OBJECTS_CHEAT");
        objects.share_ = CoopCoreSwitches::Objects();  // on unless =0 (coop_core_switches.h)
        objects.pose_ = EnvOnUnlessZero("LICHII_COOP_OBJECTS_POSE");
        objects.gimmick_probe_on_ = EnvFlag("LICHII_COOP_GIMMICK_PROBE");  // opt-in: many reads
        objects.logic_probe_on_ = EnvFlag("LICHII_COOP_LOGIC_PROBE");      // jabu-lifts: reads only
        objects.move_probe_on_ = EnvFlag("LICHII_COOP_MOVE_PROBE");        // row 287: reads only
        objects.hit_probe_on_ = EnvFlag("LICHII_COOP_HIT_PROBE");          // enemy-late-kill: log only
        objects.switch_stand_on_ = EnvOnUnlessZero("LICHII_COOP_SWITCH_STAND");      // ai-switches, on unless =0
        objects.lift_ride_on_ = EnvOnUnlessZero("LICHII_COOP_LIFT_RIDE");            // jabu-lifts (#65), on unless =0
        objects.puppet_carry_on_ = EnvOnUnlessZero("LICHII_COOP_PUPPET_CARRY");      // N5 lift carry, on unless =0
        {
            const std::string platforms = EnvText("LICHII_COOP_PLATFORMS");
            objects.platforms_mode_ = platforms == "0" ? 0 : platforms == "probe" ? 2 : 1;
            // design-looping-movers-phase-0143 P3 switch (on unless 0): the spikes' place.
            objects.platforms_.SetSpikes(EnvOnUnlessZero("LICHII_COOP_SPIKES"));
            const std::string share = EnvText("LICHII_COOP_SWITCH_SHARE");  // room-objects
            objects.switch_share_mode_ = share == "0" ? 0 : share == "probe" ? 2 : 1;
            objects.torch_flame_on_ = EnvOnUnlessZero("LICHII_COOP_TORCH_FLAME");  // sync-holes p6
            objects.switch_look_on_ = EnvOnUnlessZero("LICHII_COOP_SWITCH_LOOK");
            objects.arm_cut_on_ = EnvOnUnlessZero("LICHII_COOP_ARM_CUT");  // NEXT2-215
            objects.obstacle_end_on_ = EnvOnUnlessZero("LICHII_COOP_OBSTACLE_END");  // issue 177
            objects.time_block_on_ = EnvOnUnlessZero("LICHII_COOP_TIME_BLOCK");  // time-block-live
        }
        objects.scrubs_on_ = EnvOnUnlessZero("LICHII_COOP_SCRUBS");  // issue 149, on unless =0
        objects.door_seen_on_ = EnvText("LICHII_COOP_DOOR_SEEN") != "0";  // build-sync-world-0144 P1: on unless 0
        objects.ocarina_probe_on_ = EnvFlag("LICHII_COOP_OCARINA_PROBE");  // issue 152, reads only
        // On by default (=0 turns it off): a life an enemy must lose is given
        // to the game as a whole hit, so it flinches, is knocked back and a
        // Stalchild loses its head on every screen. An amount alone at
        // Life + 0x228 is not taken (live test, 2026-11-09).
        objects.replay_ = EnvOnUnlessZero("LICHII_COOP_OBJECTS_HIT_REPLAY");
        objects.hurt_ = EnvFlag("LICHII_COOP_OBJECTS_HURT") || objects.replay_;
        objects.drive_ = EnvFlag("LICHII_COOP_OBJECTS_TEST_DRIVE");
        objects.test_take_ = EnvHex("LICHII_COOP_OBJECTS_TEST_TAKE");
        objects.drive_mode_ = objects.drive_ ? EnvNumber("LICHII_COOP_OBJECTS_TEST_DRIVE") : 0;
        objects.hearts_to_link_ = EnvOnUnlessZero("LICHII_COOP_HEARTS_TO_LINK");
        objects.most_follow_ = EnvOnUnlessZero("LICHII_COOP_MOST_FOLLOW");
        LOG_INFO(Core, "coop: objects: copy most guess: a boss copy's most life below its owner's is kept once written "
                       "(design-copy-most-life-0142 P1, LICHII_COOP_MOST_FOLLOW {}): confirmed by \"copy most N kept\" "
                       "lines, overturned by \"put back ... by the game\" (left after 3 tries); no play has shown a "
                       "difference yet (\"copy most N, its owner's M\")", objects.most_follow_ ? "on" : "off");
        objects.wake_ = EnvOnUnlessZero("LICHII_COOP_OBJECTS_WAKE");
        objects.release_ = EnvOnUnlessZero("LICHII_COOP_OBJECTS_RELEASE");
        CoopCopyDelay::Table::SetOn(EnvOnUnlessZero("LICHII_COOP_COPY_DELAY"));  // build-sync-enemies-0144 P3
        CoopCopyDelay::Table::SetMeasuredOn(EnvOnUnlessZero("LICHII_COOP_BOSS_DELAY"));  // design-boss-copies-0152 P6
        CoopBossBones::SetOn(EnvOnUnlessZero("LICHII_COOP_BOSS_BONES"));                 // P5
        CoopBossNative::TheTable().SetHitWindow(EnvOnUnlessZero("LICHII_COOP_BOSS_HIT_WINDOW"));  // P7
        objects.pvp_replay_ = EnvOnUnlessZero("LICHII_COOP_PVP_REPLAY");
        objects.wake_far_ = EnvOnUnlessZero("LICHII_COOP_OBJECTS_ASLEEP");
        return true;
    }();
    (void)once;
    return objects;
}

} // namespace

void SetLocalEvent(bool in_event, bool ours) {
    TheOwnEvent().store(in_event && ours);
    TheLocalEvent().store(in_event);
}

bool LocalEvent() {
    return TheLocalEvent().load();
}

bool NativeHitsOn() {
    const Objects& objects = Instance();
    return objects.replay_ && objects.pvp_replay_;
}

std::optional<LinkHearts> OurLife() {
    if (TheLife().at_us.Old(CoopEvery::NowUs(), 2'000'000)) {
        return std::nullopt;
    }
    return LinkHearts{TheLife().life.load(), TheLife().max.load()};
}

void SetMaxLife(std::optional<std::int32_t> quarters) {
    TheMaxLife().store(quarters.value_or(-1));
}

void AskRefill() {
    TheRefillAsked().store(true);
}

std::optional<std::int32_t> TakeMaxLifeLowerDone() {
    const s32 seen = TheMaxLifeLowerDone().exchange(-1);
    return seen >= 0 ? std::optional<std::int32_t>(seen) : std::nullopt;
}

void SetMaxLifeLowerTo(std::optional<std::int32_t> quarters) {
    TheMaxLifeLowerTo().store(quarters.value_or(-1));
}

std::optional<std::int32_t> OurLinkLife() {
    const s32 life = TheLinkLife().load();
    if (life < 0 || TheLinkLifeAt().Old(SteadyNowMs(), kLinkLifeStaleMs)) {
        return std::nullopt;
    }
    return life;
}

std::optional<std::uint64_t> OurLinkGuardWords() {
    const u64 words = TheLinkGuardWords().load();
    if (words == 0 || !OurLinkActor()) {
        return std::nullopt;
    }
    return words;
}

void ProbeLink(Core::System& system, std::uint64_t main, std::uint64_t* bsa, int* riding, std::string* why) {
    Instance().ProbeLink(system, main, bsa, riding, why);
}

void GsItemsSolo(Core::System& system, bool event_running) {
    Instance().GsSolo(system, event_running);
}

void PlaytestSolo(Core::System& system) {
    Instance().PlaytestSoloWalk(system);
}

std::uint64_t SoloLinkBsa() { return SoloLinkBsaAtomic().load(std::memory_order_acquire); }
int SoloLinkRiding() { return SoloLinkRidingAtomic().load(std::memory_order_acquire); }

void SoloLink(Core::System& system) {
    Objects& objects = Instance();
    if (objects.share_) {
        objects.SoloLink(system);
    }
}

bool RogueBusy() {
    return CoopRogueEffectsGame::DevOn() || TheRogueBusy().load(std::memory_order_acquire);
}

bool AskRoguePullBack() {
    if (!CoopRogueEffectsGame::DevOn()) {
        return false;  // (the learned points are the rogue walk's: only with LICHII_COOP_ROGUE_DEV=1)
    }
    TheRoguePullAsk().store(true);
    return true;
}

std::optional<std::uint64_t> OurLinkActor() {
    const u64 actor = TheLinkActor().load();
    if (actor == 0 || TheLinkActorAt().Old(SteadyNowMs(), kLinkLifeStaleMs)) {
        return std::nullopt;
    }
    return actor;
}

bool OurLinkTakesHits() {
    return !TheHitGiverAt().Old(SteadyNowMs(), kLinkLifeStaleMs);
}

std::uint64_t HeldPiece(CoopPuppet::Guest& guest, std::uint64_t actor, std::uint32_t slot) {
    return SlotPiece(guest, actor, slot);
}

std::optional<std::uint64_t> FindOurLinkActor(Core::System& system, std::uint64_t main) {
    if (main == 0) {
        return std::nullopt;
    }
    Reader r(system.ApplicationMemory());
    std::vector<u64> actors;
    if (!ListActors(r, main, actors)) {
        return std::nullopt;
    }
    for (const u64 a : actors) {
        const std::string name = r.Name(a);
        if (name == "Player_Child" || name == "Player_Adult") {
            return a;
        }
    }
    return std::nullopt;
}

std::optional<LinkLifeWords> FindOurLinkLife(Core::System& system, std::uint64_t main) {
    const auto link = FindOurLinkActor(system, main);
    if (!link) {
        return std::nullopt;
    }
    Reader r(system.ApplicationMemory());
    const auto table = r.Ptr(*link + kActorComponents);
    const auto life = table ? r.Ptr(*table + kComponentLife) : std::nullopt;
    const auto value = life ? r.Ptr(*life + kLifeValue) : std::nullopt;
    const auto max = life ? r.Ptr(*life + kLifeMax) : std::nullopt;
    if (!value || !max) {
        return std::nullopt;   // (our Link, with no Life component yet)
    }
    return LinkLifeWords{*value + 8, *max + 8};   // (the words the walk reads: LifeValue's +8)
}

std::optional<std::uint64_t> FindOurLinkMagic(Core::System& system, std::uint64_t main) {
    if (main == 0) {
        return std::nullopt;
    }
    Reader r(system.ApplicationMemory());
    std::vector<u64> actors;
    if (!ListActors(r, main, actors)) {
        return std::nullopt;
    }
    for (const u64 a : actors) {
        const std::string name = r.Name(a);
        if (name != "Player_Child" && name != "Player_Adult") {
            continue;
        }
        return CoopMagicRecord::Find([&r](std::uint64_t at, void* out, std::size_t size) { return r.Read(at, out, size); }, a);
    }
    return std::nullopt;
}

// Row 419 (owner: "The player should literally be lifted and thrown"): the pack gives the real Player_Child and
// (build-carry-any-age-0144) Player_Adult Ruto's LiftableRef (tools/puppet_pack/build.py write_player_liftable), so the carrier copy's own Lifter can lift our Link.
// Every Lifter's try step (main+0x2e50570) takes a target only when its Liftable [[actor+0x270]+0x2c0] has halfword
// +0x276 bit 2 set (lift-model-3 (4)b.2). This step, on the calc thread every game frame, keeps that bit CLEAR on
// our Link except while our co-op carry is on (held or thrown: OurInputOff) and the carrier's Lifter does NOT hold us
// yet (CoopLiftPlayer::LiftGateOpen), so nothing else (baby Dodongo, a hook, solo play) can ever take a real Link.
// carry-fable-5 (owner rc0130 0931c9bff: "the player is just immediately dropped"; A 10426-10442, B 9313-9328: Lifter
// state 3 for 8 frames, then state 0 with our Link still up and gravity 0): the bit means 'offered for a pick-up'. The
// game's Liftable sets it itself only while its own state is idle (main+0x37bc48), and a Lifter that carries (state
// 2 or 3) RESETS once its state counter +0x2b4 reaches 5 when the held Liftable still has it set (main+0x2e51cf0:
// 0x2e51db8 `ldrh w8,[x0,#0x276]; tbnz w8,#2` -> return 1 -> main+0xff1660, state 0, held id -1). This step kept the
// bit set for the whole carry (OurInputOff || OurLinkLifterHeld), so every hold ended 5 Lifter frames after its take.
// Now it is open only until the take; while the Lifter holds us it is clear, as a held Cucco's is. After a drop the
// Lifter no longer holds, so it opens again for the retries. It writes only that bit, only when it differs; each
// change said once, with the Liftable's own state. No Liftable (an older pack, a skin's own player pack): nothing.
// Row 511 G1 (c): whether our current Link has a Liftable, as LiftGateStep last read it (-1 not read yet, 0 no, 1 yes).
namespace {
std::atomic<int> g_our_liftable{-1};
}  // namespace

std::optional<bool> OurLinkHasLiftable() {
    const int v = g_our_liftable.load(std::memory_order_relaxed);
    if (v < 0) return std::nullopt;
    return v != 0;
}

void LiftGateStep(CoopPuppet::Guest& guest) {
    constexpr u64 kComponents = 0x270, kLiftable = 0x2c0, kFlags = 0x276;
    constexpr std::uint16_t kTakeBit = 1u << 2;
    static int said = -1;  // the bit as last said: -1 nothing yet
    static u64 said_link = 0;
    static u64 none_said_link = 0;  // row 511: the Link whose missing Liftable was said
    const auto link = OurLiveLinkActor(guest);
    if (!link) return;
    u64 table = 0, liftable = 0;
    std::uint16_t flags = 0;
    if (!guest.Read(*link + kComponents, &table, sizeof table) || table == 0 ||
        !guest.Read(table + kLiftable, &liftable, sizeof liftable)) {
        return;  // (not read: what was known stays)
    }
    // Row 511 G1 (c): read, with or without a Liftable: a lift of our Link is refused at once without one (husky
    // 0.13.4 log.2: 6 of 6 carries never taken, 0 Liftable lines in all 5 logs; a seed's Player_Child pack served).
    g_our_liftable.store(liftable != 0 ? 1 : 0, std::memory_order_relaxed);
    if (liftable == 0) {
        // review-fix-511 CHANGES 2: said for Link's own actors only (actor +0x260 -> its name, as the puppet's
        // NameFits). build-carry-any-age-0144: every age is lifted, so Player_Adult is said too (its pack has the
        // LiftableRef as Player_Child's has).
        constexpr u64 kActorName = 0x260;
        u64 text = 0;
        char name[13] = {};
        const bool named = guest.Read(*link + kActorName, &text, sizeof text) && text != 0 &&
                           guest.Read(text, name, sizeof name);
        const bool child = named && std::memcmp(name, "Player_Child", 13) == 0;
        const bool adult = named && std::memcmp(name, "Player_Adult", 13) == 0;
        const char* const actor = child ? "Player_Child" : "Player_Adult";
        if ((child || adult) && none_said_link != *link) {
            none_said_link = *link;
            // fix-local-coop-profile-files-0141 (row 543): + what the start merge said of Player_Child (it gives a
            // mod's pack the LiftableRef, merge_tables.py merge_members_one), the line the report keeps.
            // fix-lift-pack-wins-charsel-0143: the problem report keeps 300 chars of a line (problem-report.ps1), and
            // the fixed words ate 220 of them, so the merge's verdict ('(checked)', 'merged again') was always cut:
            // short fixed words, and the merge's words without the repeated 'Actor packs: ' and pack path.
            std::string said = CoopPickups::StartMergeSaid("Actor packs:", actor);
            const std::string pack_rel = std::string("Pack/Actor/") + actor + ".pack.zs";
            // fix-lift-rando-seed-pack-0144 (rows 1149 1150): the merge said the winner's Player_Child had the pack's
            // members (a seed's), yet the game's Link had no Liftable: whether that file is still the merge's output
            // (else something rewrote it after the merge), first, so the 300-char cut keeps it.
            const std::string now =
                CoopPickups::MergedFileNow(CoopPackDir::ModsDir(), said, pack_rel);
            const auto cut_all = [&said](std::string_view from, std::string_view to) {
                for (std::size_t at = said.find(from); at != std::string::npos; at = said.find(from, at + to.size())) {
                    said.replace(at, from.size(), to);
                }
            };
            cut_all("Actor packs: ", "");
            cut_all(pack_rel, actor);
            LOG_INFO(Core, "coop: lift: our Link has no Liftable (no LiftableRef in its {} pack): no one can "
                           "carry it{}{}",
                     actor, now.empty() ? std::string() : " [" + now + "]",
                     said.empty() ? std::string() : " (start merge: " + said + ")");
        }
        return;
    }
    none_said_link = 0;
    if (!guest.Read(liftable + kFlags, &flags, sizeof flags)) return;
    const bool holds = CoopPuppet::OurLinkLifterHeld();
    const bool want = CoopLiftPlayer::LiftGateOpen(CoopLiftPlayerGame::OurInputOff(), holds);
    const auto next = static_cast<std::uint16_t>(want ? (flags | kTakeBit) : (flags & ~kTakeBit));
    if (next != flags) guest.Write(liftable + kFlags, &next, sizeof next);
    const int bit = want ? 1 : holds ? 2 : 0;
    if (bit != said || *link != said_link) {
        said = bit;
        said_link = *link;
        std::uint8_t valid = 0;
        std::uint32_t state = 0;
        guest.Read(liftable + 0x28, &valid, sizeof valid);  // the Liftable's own state (main+0x37bc48 reads both)
        guest.Read(liftable + 0x2c, &state, sizeof state);
        LOG_INFO(Core, "coop: lift: our Link's Liftable (at {:#x}) {} (bit 2 of +0x276, was {:#x}; its own state {}{})",
                 liftable,
                 want ? "open to the carrier's Lifter (our co-op carry, until the take)"
                      : holds ? "closed while the carrier's Lifter holds it (a Lifter drops what is still offered: "
                                "carry-fable-5)"
                              : "closed: no Lifter can take it",
                 flags, state, (valid & 1) != 0 ? "" : " (not set)");
    }
}

// Rows 435/436 (CoopLiftPlayer::HeldCopyGravity): the held copies whose speed the Mover clears; the Mover's step and
// the gravity step both run on the calc thread, the lock only guards a reset from elsewhere.
namespace {
std::mutex g_held_copy_gravity_mutex;
CoopLiftPlayer::HeldCopyGravity g_held_copy_gravity;
}  // namespace
void NoteHeldCopyStilled(u64 actor) {
    std::lock_guard lock(g_held_copy_gravity_mutex);
    g_held_copy_gravity.Stilled(actor);
}

// One call a frame at most: gravity scale 0 for a held copy just stilled, 1 again for one no longer stilled, through
// its controller's own SetGravityScale, only on the proven controller class (the vtable of the proof and
// GravityCallOk); a copy whose controller no longer reads as that class is forgotten (deleted, its memory reused).
std::optional<CoopPuppet::Call> HeldCopyGravityStep(CoopPuppet::Guest& guest, bool after_call) {
    namespace cg = CoopLiftPlayer::carried_gravity;
    static std::optional<CoopLiftPlayer::HeldCopyGravity::Want> pending;
    static u64 seen_main = 0;
    static u64 offs = 0, ons = 0;
    std::lock_guard lock(g_held_copy_gravity_mutex);
    const u64 main = TheBossMain().load();
    if (main != 0 && main != seen_main) {
        seen_main = main;
        g_held_copy_gravity.Reset();
        pending.reset();
    }
    if (after_call) {
        if (pending) g_held_copy_gravity.Given(*pending);
        pending.reset();
        return std::nullopt;
    }
    pending.reset();
    if (main == 0) return std::nullopt;
    const auto want = g_held_copy_gravity.Frame();
    if (!want) return std::nullopt;
    u64 p = want->actor;
    for (const u64 offset : cg::kChain) {
        if (p == 0 || !guest.Read(p + offset, &p, sizeof p)) p = 0;
    }
    u64 vtable = 0, function = 0;
    if (p == 0 || !guest.Read(p, &vtable, sizeof vtable) ||
        vtable != main + CoopLiftPlayer::thrown_velocity::kControllerVtable ||
        !guest.Read(vtable + cg::kSlotSetGravityScale, &function, sizeof function) ||
        !CoopLiftPlayer::GravityCallOk(main, vtable, function)) {
        g_held_copy_gravity.Gone(want->actor);
        return std::nullopt;
    }
    u64& count = want->scale == 0.0f ? offs : ons;
    if (count++ < 8) {
        LOG_INFO(Core, "coop: objects: held copy {:#x}: gravity scale {} ({})", want->actor, want->scale,
                 want->scale == 0.0f ? "held by its owner, placed here: it does not sink between places, rows 435/436"
                                     : "no longer placed: its own again");
    }
    pending = *want;
    CoopPuppet::Call c;
    c.function = function;
    c.x[0] = p;
    c.s0 = want->scale;
    return c;
}

// Our Link's hold first (HeldGravityStep), else a held copy's (HeldCopyGravityStep): one call a frame.
std::optional<CoopPuppet::Call> HeldGravityCaller(CoopPuppet::Guest& guest, bool after_call) {
    static bool copy_call = false;
    if (after_call) {
        return std::exchange(copy_call, false) ? HeldCopyGravityStep(guest, true) : HeldGravityStep(guest, true);
    }
    if (auto c = HeldGravityStep(guest, false)) return c;
    auto c = HeldCopyGravityStep(guest, false);
    copy_call = c.has_value();
    return c;
}

// carry-held-grav (CoopLiftPlayer::HeldGravity, coop_lift_player.h): the calc thread's step, one call a frame at most.
// Held (CoopLiftPlayerGame::Carried: asked yes, not thrown; and the carrier copy's Lifter holds our Link:
// OurLinkLifterHeld), our Link's character controller ([[[[[actor+0x270]+0x50]+0x20]+0x10]+8]) gets gravity scale 0 by
// its own vtable slot 0x1f0 (SetGravityScale, only a vtable in main's data and a function in main's text); 1 again
// once not held. Our Link or its controller not read: nothing called (said once).
std::optional<CoopPuppet::Call> HeldGravityStep(CoopPuppet::Guest& guest, bool after_call) {
    namespace cg = CoopLiftPlayer::carried_gravity;
    static CoopLiftPlayer::HeldGravity gravity;
    static bool miss_said = false;
    static std::optional<float> pending;
    static u64 seen_main = 0;
    const u64 main = TheBossMain().load();
    if (main != 0 && main != seen_main) {  // a new game process: the game's own scale, nothing pending
        seen_main = main;
        gravity = CoopLiftPlayer::HeldGravity{};
        pending.reset();
        miss_said = false;
    }
    if (after_call) {
        if (pending) gravity.Given(*pending);
        pending.reset();
        return std::nullopt;
    }
    pending.reset();
    const auto link = OurLiveLinkActor(guest);
    const bool held = CoopLiftPlayer::HeldGravityWanted(CoopLiftPlayerGame::Carried(), CoopPuppet::OurLinkLifterHeld());
    const auto want = gravity.Frame(held, link.value_or(0));
    if (!want || main == 0) return std::nullopt;
    u64 p = *link;
    for (const u64 offset : cg::kChain) {
        if (p == 0 || !guest.Read(p + offset, &p, sizeof p)) p = 0;
    }
    u64 vtable = 0, function = 0;
    if (p == 0 || !guest.Read(p, &vtable, sizeof vtable) ||
        !guest.Read(vtable + cg::kSlotSetGravityScale, &function, sizeof function) ||
        !CoopLiftPlayer::GravityCallOk(main, vtable, function)) {
        if (!std::exchange(miss_said, true)) {
            LOG_WARNING(Core, "coop: lift: our Link's character controller not found (controller {:#x}, vtable {:#x}, "
                              "call {:#x}): its gravity is not held while carried", p, vtable, function);
        }
        return std::nullopt;
    }
    static float said = 1.0f;
    if (std::exchange(said, *want) != *want) {
        LOG_INFO(Core, "coop: lift: our Link's gravity scale {} ({})", *want,
                 *want == 0.0f ? "held: the carrier copy's Lifter holds it (carry-held-grav)" : "its own again");
    }
    pending = *want;
    CoopPuppet::Call c;
    c.function = function;
    c.x[0] = p;
    c.s0 = *want;
    return c;
}

// A289 (coop_held_bodies.h): each frame the setter calls that take a held player's entity bodies off every layer, or
// give the masks back once no Lifter holds it: our Link and each copy here. Only an actor the game has present is read.
std::optional<CoopPuppet::Call> HeldBodiesCaller(CoopPuppet::Guest& guest, bool after_call) {
    static CoopHeldBodies::Keeper keeper;
    // carry-doors-2: the one set down at a door blocks nobody until the carrier's door is done: off the players' layers
    // only. It stands on its own feet, so the ground stays (off every layer a real Player falls through the floor).
    static CoopHeldBodies::Keeper at_door_keeper{CoopHvPossess::kCarriedOffBits};
    // The player we take to a door: a door shuts itself while their target (sensor layer Enemy, PvP on) is before it
    // (CoopCarryDoor::BlocksDoor), so those sensors are off until the door is done. Sensors only: never the bodies above.
    static CoopHeldBodies::Keeper door_sensor_keeper;
    static u64 seen_main = 0;
    const u64 main = TheBossMain().load();
    if (main == 0) return std::nullopt;
    if (after_call) {
        (keeper.Next() ? keeper : at_door_keeper.Next() ? at_door_keeper : door_sensor_keeper).Done();
    } else {
        if (main != seen_main) {  // a new game process
            seen_main = main;
            keeper.Reset();
            at_door_keeper.Reset();
            door_sensor_keeper.Reset();
        }
        keeper.FrameCut();  // (the last frame's calls the cap cut off)
        at_door_keeper.FrameCut();
        door_sensor_keeper.FrameCut();
        CoopLiftPlayerGame::ReadDoor(guest, main, OurLinkActor().value_or(0));  // carry-doors-2
        std::vector<CoopHeldBodies::Seen> now, now_at_door;
        const auto see = [&](u64 actor, bool held, bool at_door) {
            // One keeper at a time has an actor: the other waits until its masks are given back.
            const bool kept = keeper.Keeps(actor), kept_at_door = at_door_keeper.Keeps(actor);
            held = held && !kept_at_door;
            at_door = at_door && !held && !kept;
            if (!held && !at_door && !kept && !kept_at_door) return;
            CoopHeldBodies::Seen s{actor, 0, held, {}};
            std::uint32_t state = 0;
            if (actor == 0 || !guest.Read(actor + CoopPuppet::addr::kActorState, &state, sizeof state) ||
                state != CoopPuppet::addr::kStatePresent ||
                !guest.Read(actor + CoopLiftPlayer::held::kActorId, &s.id, sizeof s.id)) {
                return;
            }
            s.bodies = CoopFormAnchor::Anchor::BodiesWithControllerOf(guest, actor, nullptr, nullptr);
            if (at_door || kept_at_door) {
                s.held = at_door;
                now_at_door.push_back(std::move(s));
            } else {
                now.push_back(std::move(s));
            }
        };
        const auto copies = CoopPuppet::TakeLiftCopies();
        const bool our_held = CoopPuppet::OurLinkLifterHeld();
        if (our_held || keeper.Size() != 0) see(OurLinkActor().value_or(0), our_held, false);
        const std::uint8_t partner = CoopLiftPlayerGame::DoorPartner();
        for (const auto& c : copies) see(c.actor, c.held, partner != 0 && c.player == partner && !c.held);
        std::vector<CoopHeldBodies::Seen> now_sensors;
        const std::uint8_t passenger = CoopLiftPlayerGame::DoorPassenger();
        std::size_t sensors_off = 0;
        const auto see_sensors = [&](u64 actor, bool off) {
            if (actor == 0 || (!off && !door_sensor_keeper.Keeps(actor))) return;
            for (const auto& s : now_sensors) {
                if (s.actor == actor) return;
            }
            CoopHeldBodies::Seen s{actor, 0, off, {}};
            std::uint32_t state = 0;
            if (!guest.Read(actor + CoopPuppet::addr::kActorState, &state, sizeof state) ||
                state != CoopPuppet::addr::kStatePresent ||
                !guest.Read(actor + CoopLiftPlayer::held::kActorId, &s.id, sizeof s.id)) {
                return;
            }
            if (!off) {  // the ones we took off, whatever layer they are on by now: each gets its own mask back
                s.bodies = CoopFormAnchor::Anchor::SensorsOnLayers(
                    guest, actor, 0, [&](u64 body) { return door_sensor_keeper.KeepsBody(actor, body); });
            } else {
                s.bodies = CoopFormAnchor::Anchor::SensorsOnLayers(guest, actor, CoopCarryDoor::kDoorCheckMask);
                for (const auto& b : s.bodies) sensors_off += b.settled && b.mask == 0 ? 1 : 0;
            }
            now_sensors.push_back(std::move(s));
        };
        // (their lifted copy, and the body PvP hits when that is another one)
        for (const auto& c : copies) see_sensors(c.actor, passenger != 0 && c.player == passenger);
        if (passenger != 0) see_sensors(CoopPuppet::TheDirector().LivePvpAimActor(passenger), true);
        // Every other body still kept is the passenger's no more: an enemy form's copy is in no list above, so its masks
        // would never come back. (No copies while there is a passenger: the director did not run this frame.)
        if (passenger == 0 || !copies.empty()) {
            for (const u64 actor : door_sensor_keeper.Actors()) see_sensors(actor, false);
        }
        CoopLiftPlayerGame::SetDoorSensorsOff(sensors_off);
        const std::size_t players = keeper.Size();
        keeper.Begin(now);
        at_door_keeper.Begin(now_at_door);
        door_sensor_keeper.Begin(now_sensors);
        if (keeper.Size() != players) {
            LOG_INFO(Core, "coop: lift: {} lifted player(s) here with their bodies off every layer (was {})",
                     keeper.Size(), players);
        }
    }
    auto set = keeper.Next();
    if (!set) set = at_door_keeper.Next();
    if (!set) set = door_sensor_keeper.Next();
    if (!set) return std::nullopt;
    CoopPuppet::Call c;
    c.function = main + CoopFormAnchor::addr::kLayerMaskSetter;
    c.x[0] = set->first;
    c.x[1] = set->second;
    return c;
}

// fix-carry-hookshot-pull (design-carry-free-actions N6 b; CoopLiftPlayer::hook_state): one game call a frame at most,
// only while our Link is carried (in the hands) and its main verb is HookshotShoot: main+0x2e00b00(our EquipmentUser,
// block) with a 16-byte block from the game's malloc (once a game process). Its answer goes to the lift frame
// (CoopLiftPlayerGame::SetOurHookState); any other frame says none. Each state read while held is logged once a change.
std::optional<CoopPuppet::Call> HookStateCaller(CoopPuppet::Guest& guest, bool after_call, std::uint64_t result) {
    namespace hs = CoopLiftPlayer::hook_state;
    enum class Pending { none, malloc, query };
    static Pending pending = Pending::none;
    static u64 block = 0;
    static u64 seen_main = 0;
    static bool malloc_tried = false;
    static bool miss_said = false;
    static std::int32_t said = -1;
    const u64 main = TheBossMain().load();
    if (after_call) {
        switch (std::exchange(pending, Pending::none)) {
        case Pending::malloc:
            block = result;
            LOG_INFO(Core, "coop: lift: hook state block {:#x} (fix-carry-hookshot-pull)", block);
            break;
        case Pending::query: {
            std::int32_t state = -1;
            const bool read = (result & 1) != 0 && guest.Read(block, &state, sizeof state);
            CoopLiftPlayerGame::SetOurHookState(read ? std::optional<std::int32_t>(state) : std::nullopt);
            if (read && std::exchange(said, state) != state) {
                LOG_INFO(Core, "coop: lift: our held Link's hookshot: hook state {} ({})", state,
                         CoopLiftPlayer::HookStateText(state));
            }
            break;
        }
        case Pending::none:
            break;
        }
        return std::nullopt;
    }
    if (main != 0 && main != seen_main) {  // a new game process: the old block is not its memory
        seen_main = main;
        block = 0;
        malloc_tried = false;
        miss_said = false;
    }
    if (main == 0 || !CoopLiftPlayer::HookStateWanted(CoopLiftPlayerGame::Carried(), CoopPuppet::OurLinkMainVerb())) {
        CoopLiftPlayerGame::SetOurHookState(std::nullopt);
        said = -1;
        return std::nullopt;
    }
    const auto link = OurLiveLinkActor(guest);
    u64 table = 0, user = 0;
    if (!link || !guest.Read(*link + hs::kActorComponents, &table, sizeof table) || table == 0 ||
        !guest.Read(table + hs::kComponentEquipmentUser, &user, sizeof user) || user == 0) {
        CoopLiftPlayerGame::SetOurHookState(std::nullopt);
        if (!std::exchange(miss_said, true)) {
            LOG_WARNING(Core, "coop: lift: our Link's EquipmentUser not read (table {:#x}): a hookshot pull in the "
                              "hands is not seen", table);
        }
        return std::nullopt;
    }
    if (block == 0) {
        if (std::exchange(malloc_tried, true)) return std::nullopt;  // (no memory: never again this game process)
        CoopPuppet::Call c;
        c.function = main + CoopPuppet::addr::kMalloc;
        c.x[0] = 0x10;
        pending = Pending::malloc;
        return c;
    }
    const std::int32_t unset = -1;
    if (!guest.Write(block, &unset, sizeof unset)) return std::nullopt;
    CoopPuppet::Call c;
    c.function = main + hs::kTryGet;
    c.x[0] = user;
    c.x[1] = block;
    pending = Pending::query;
    return c;
}

static_assert(CoopLiftPlayer::carried_gravity::kMainTextEnd == CoopPuppet::addr::kMainTextEnd &&
              CoopLiftPlayer::carried_gravity::kMainDataStart == CoopPuppet::addr::kMainDataStart &&
              CoopLiftPlayer::carried_gravity::kMainEnd == CoopPuppet::addr::kMainEnd);


void HurtOurLink(std::int32_t quarters, const std::array<float, 3>& at,
                 const std::array<float, 3>& from, CoopPvp::Refused refused) {
    if (quarters <= 0 || CoopHvSpiritGame::NoLifeOfOurOwn()) {
        return;
    }
    std::lock_guard lock(PvpMutex());
    if (PvpAsks().size() < 16) {
        PvpAsk ask;
        ask.take = quarters;
        ask.at = at;
        ask.from = from;
        ask.refused = refused;
        PvpAsks().push_back(ask);
    }
}

static_assert(kPvpKindWords == coop::protocol::kPvpKindWords &&
              CoopHitReplay::kRecKind + kPvpKindWords == CoopHitReplay::kRecKindEnd);

namespace {
// The game's record for a strike's kind: its record words (the last word of a kind is the strength word, never the
// record's: CoopPvpNative::RecordKind).
CoopHitReplay::Record KindRecord(const std::array<std::uint32_t, kPvpKindWords>& kind) {
    CoopHitReplay::Record rec = CoopHitReplay::kHitTemplate;
    const coop::protocol::PvpKind words = CoopPvpNative::RecordKind(kind);
    for (std::size_t i = 0; i < words.size(); ++i) {
        rec[CoopHitReplay::kRecKind + i] = words[i];
    }
    return rec;
}
} // namespace

void HurtOurLinkNative(std::int32_t quarters, const std::array<float, 3>& at, const std::array<float, 3>& from,
                       const std::array<std::uint32_t, kPvpKindWords>& kind, std::uint8_t player,
                       CoopPvp::Refused refused) {
    if (quarters < 0 || CoopHvSpiritGame::NoLifeOfOurOwn()) {
        return;
    }
    std::lock_guard lock(PvpMutex());
    if (PvpAsks().size() < 16) {
        PvpAsk ask;
        ask.take = quarters;
        ask.at = at;
        ask.from = from;
        ask.native = true;
        ask.record = KindRecord(kind);
        ask.strength = CoopPvpNative::KindStrength(kind);
        ask.player = player;
        ask.refused = refused;
        PvpAsks().push_back(ask);
    }
}

void CarryPvpHit(std::uint8_t player) {
    if (player >= 1 && player < kCarrySlots) {
        PvpCarries()[player].fetch_add(1, std::memory_order_relaxed);
    }
}

std::uint32_t ReplayStepRan(std::uint64_t life, const CoopHitReplay::TakenCopy& taken_copy, StepRead read,
                            StepWrite write) {
    const std::uint32_t taken = TheMover().StepRan(life, taken_copy);
    // guest-stun-3: a stun's or boss's replay is a listed hit for this step, so the game's AI hears of it.
    const auto listing = TheMover().StepList(life, taken, read, write);
    if (static std::atomic<int> said{0}; listing.heard && said.fetch_add(1, std::memory_order_relaxed) < 40) {
        LOG_INFO(Core, "coop: objects: boss stun: a replayed hit was listed for the game's AI on life {:#x}: its last hit "
                       "is now types {:x}, part {:x}",
                 life, listing.types, listing.part);
    }
    TheMover().Kept().Note(life, taken_copy, taken != CoopHitReplay::kNoId, CoopDifficulty::SteadyMs(),
                           [&](CoopHitReplay::KeptHit& hit) {
                               hit.attacker = CoopHitReplay::ResolveLifeAttacker(life, read);
                               hit.named = CoopHitReplay::NamedLifeAttacker(life, read);
                           });
    return taken;
}
std::uint32_t ReplayTakenId(std::uint64_t life) {
    return TheMover().TakenId(life);
}
std::uint32_t ReplayWrittenId(std::uint64_t life) {
    return TheMover().ReplayedId(life);
}
std::uint64_t ReplayPrint(std::uint64_t life) {
    return TheMover().ReplayPrint(life);
}

void NoteOurLinkStepHit(std::uint64_t id, const std::array<std::uint32_t, 0x98 / 4>& record, std::int32_t sum) {
    static_assert(std::tuple_size_v<CoopHitReplay::Record> == 0x98 / 4);
    std::lock_guard lock(LinkStepHitsMutex());
    if (TheLinkStepHits().size() < 16) {  // (a walk every two frames takes them; more would be a stuck walk)
        TheLinkStepHits().push_back({id, record, sum, SteadyNowMs()});
    }
}

std::uint8_t PvpCopyOfLife(CoopPuppet::Guest& guest, std::uint64_t life) {
    for (std::uint8_t m = 1; life != 0 && m <= coop::protocol::kMaxPlayers; ++m) {
        for (const u64 body : {CoopPuppet::TheDirector().LivePvpActor(m), CoopPuppet::TheDirector().LivePvpParkedActor(m)}) {
            u64 table = 0, component = 0;
            if (body != 0 && guest.Read(body + kActorComponents, &table, sizeof table) && table != 0 &&
                guest.Read(table + kComponentLife, &component, sizeof component) && component == life) {
                return m;
            }
        }
    }
    return 0;
}

bool IsAnothersEnemy(std::uint64_t address) {
    if (address == 0) return false;
    AnothersEnemies& ae = TheAnothersEnemies();
    std::lock_guard lock(ae.mutex);
    return ae.actors.contains(address);
}

bool AskAreaCond(std::uint64_t address, int type) {
    if (address == 0 || coop::protocol::area_cause(type) == coop::protocol::DamageCause::unknown) return false;
    AreaAsks& a = TheAreaAsks();
    std::lock_guard lock(a.mutex);
    if (a.asks.size() >= kMaxAreaAsks) return false;
    a.asks.push_back({address, type, SteadyNowMs()});
    return true;
}

bool OurHitOnCopy(CoopPuppet::Guest& guest, std::uint64_t attacker, const std::array<float, 3>& attacker_at) {
    const auto link = OurLinkActor();
    if (!link) return false;
    if (IsOrHolds(guest, *link, attacker)) return true;
    if (attacker != 0 && CoopProjectiles::TheOwnShots().Find(attacker, CoopEvery::NowUs())) return true;
    bool other = false;
    for (std::uint8_t m = 1; attacker != 0 && !other && m <= coop::protocol::kMaxPlayers; ++m) {
        for (const u64 body : {CoopPuppet::TheDirector().LivePvpActor(m), CoopPuppet::TheDirector().LivePvpParkedActor(m)}) {
            other = other || (body != 0 && IsOrHolds(guest, body, attacker));
        }
    }
    std::optional<CoopPvpNative::Vec3> our_at;
    if (CoopPvpNative::Vec3 at{}; guest.Read(*link + kActorPosition, at.data(), sizeof at)) {
        our_at = at;
    }
    return CoopPvpNative::OursByPlace(attacker_at, our_at, other);
}

std::optional<std::uint8_t> FormerOfAttacker(CoopPuppet::Guest& guest, std::uint64_t attacker) {
    if (attacker == 0) {
        return std::nullopt;
    }
    if (const u64 form = CoopEnemyFormsGame::OurFormActor();
        (form != 0 && IsOrHolds(guest, form, attacker)) || CoopEnemyFormsGame::IsForm(BsaOfActor(guest, attacker))) {
        return std::uint8_t{0};
    }
    if (const auto foe = CoopFormCopiesGame::FoeCopyOf(attacker)) {
        return *foe;
    }
    // A piece a Foe holds (an Iron Knuckle's axe, a Lizalfos' blade): its Foe is that player's LivePvpActor.
    for (std::uint8_t m = 1; m <= coop::protocol::kMaxPlayers; ++m) {
        const u64 body = CoopPuppet::TheDirector().LivePvpActor(m);
        if (body != 0 && body != attacker && CoopFormCopiesGame::FoeCopyOf(body) == m && IsOrHolds(guest, body, attacker)) {
            return m;
        }
    }
    return std::nullopt;
}

void ReplayOnCopy(std::uint64_t actor, std::int32_t amount, const std::array<float, 3>& at,
                  const std::array<std::uint32_t, kPvpKindWords>& kind) {
    const auto link = OurLinkActor();
    if (actor == 0 || !link) {
        return;
    }
    Mover::Hit hit;
    hit.actor = actor;
    hit.attacker = 0;  // none (Hit::attacker): the attacker's Link is another game's, never ours
    // The game's own hit with its amount, so this copy reacts as the attacker's and the victim's screens do (gap 7);
    // its Life step never lets it die (CoopPvpNative::CopyLives).
    hit.amount = std::max<std::int32_t>(0, amount);
    hit.at = at;
    hit.from = at;
    hit.exact = true;
    hit.record = KindRecord(kind);
    hit.strength = CoopPvpNative::KindStrength(kind);  // pvp-knockdown: every screen shows the same reaction
    TheMover().AddHit(hit);
}

void ReplayOnHorse(std::uint64_t horse, std::int32_t amount, const std::array<float, 3>& at,
                   const std::array<float, 3>& from, const std::array<std::uint32_t, 0x98 / 4>& record,
                   std::uint32_t strength) {
    if (horse == 0) {
        return;
    }
    Mover::Hit hit;
    hit.actor = horse;
    hit.attacker = 0;  // none (Hit::attacker): the hitter is another game's player
    hit.amount = std::max<std::int32_t>(0, amount);
    hit.at = at;
    hit.from = from;
    hit.exact = true;
    hit.record = record;      // its kind (WithHitKind): a sword, an arrow, a bomb as in the hitter's game
    hit.strength = strength;  // and its strength (ReplayStrength)
    TheMover().AddHit(hit);
}

void HurtOurForm(std::uint64_t form, std::int32_t amount, const std::array<float, 3>& at,
                 const std::array<float, 3>& from, const std::array<std::uint32_t, kPvpKindWords>& kind) {
    if (form == 0 || amount <= 0) {
        return;
    }
    Mover::Hit hit;
    hit.actor = form;
    hit.attacker = 0;  // none (Hit::attacker): the attacker is another game's player
    hit.amount = amount;
    hit.at = at;
    hit.from = from;
    hit.exact = true;
    hit.record = KindRecord(kind);
    hit.strength = CoopPvpNative::KindStrength(kind);
    TheMover().AddHit(hit);
}

void HurtOurForm(std::uint64_t form, std::int32_t amount, const std::array<float, 3>& at,
                 const std::array<float, 3>& from) {
    std::array<std::uint32_t, kPvpKindWords> kind{};
    std::copy_n(CoopHitReplay::kHitTemplate.begin() + CoopHitReplay::kRecKind, kPvpKindWords, kind.begin());
    HurtOurForm(form, amount, at, from, CoopPvpNative::RecordKind(kind));  // (strength 0: the template's own)
}

void OnFrame(Core::System& system) {
    // Row 362: every frame, not only with the debug or cheat switch: Frame() also drives the Forest Temple basement's
    // turning floor (Pivot), which before ran only in debug runs, so in play no game's floor followed another's push.
    // Frame()'s debug walk and cheat keep their own switches.
    Instance().Frame(system);  // the present thread only
}

void Share(Core::System& system, coop::host::Session* session,
           const std::optional<std::string>& scene, std::uint64_t server_now_us) {
    Objects& objects = Instance();
    if (objects.share_) {
        objects.Share(system, session, scene, server_now_us);
    }
}


std::optional<coop::protocol::ObjectId> IdOfActor(std::uint64_t actor) {
    return Instance().IdOfActor(actor);
}

std::uint64_t ActorOfId(const coop::protocol::ObjectId& id) {
    return Instance().ActorOfId(id);
}

void OwnCountDrops(const std::vector<std::uint32_t>& key_flags) {
    if (key_flags.empty()) {
        return;
    }
    std::lock_guard lock(KeyRefundMutex());
    auto& drops = OwnDropQueue();
    drops.insert(drops.end(), key_flags.begin(), key_flags.end());
}

std::optional<std::array<float, 3>> TestPlatformPlace(const std::string& name) {
    TestPlatformPlaces& places = ThePlatformPlaces();
    std::lock_guard lock(places.mutex);
    const auto it = places.at.find(name);
    if (it == places.at.end()) {
        return std::nullopt;
    }
    return it->second;
}

void QueueTestAim(float x, float y, float z) {
    TheMover().ArmAim({x, y, z}, SteadyNowMs() + 10000);
    LOG_INFO(Core, "coop: test aim {:.2f} {:.2f} {:.2f}: waits for our next arrow (10 s)", x, y, z);
}

void QueueTestDrop(std::string name, float metres) {
    std::lock_guard lock(KeyRefundMutex());
    if (TestDropQueue().size() < 16 && metres > 0.0f) {
        TestDropQueue().emplace_back(std::move(name), metres);
    }
}

void QueueTestVerb(const std::string& name, std::int32_t verb) {
    LOG_INFO(Core, "coop: test verb {} {}: {}", name, verb,
             CoopBossNative::TheTable().TestMove(name, verb) ? "asked of our boss" : "no boss of ours by that name");
}

std::uint64_t QueueTestKill(std::string name, std::uint64_t id) {
    std::lock_guard lock(KeyRefundMutex());
    if (TestKillQueue().size() >= 16) {
        return 0;
    }
    const std::uint64_t seq = CoopStrike::TheBook().Asked();
    TestKillQueue().push_back({std::move(name), 0, id, seq});
    return seq;
}

std::uint64_t QueueTestHit(std::string name, std::int32_t amount, std::uint64_t id, bool real) {
    std::lock_guard lock(KeyRefundMutex());
    if (TestKillQueue().size() >= 16 || amount <= 0) {
        return 0;
    }
    const std::uint64_t seq = CoopStrike::TheBook().Asked();
    TestKillQueue().push_back({std::move(name), amount, id, seq, real});
    return seq;
}

void QueueTestStun(std::string name) {
    std::lock_guard lock(KeyRefundMutex());
    if (TestKillQueue().size() < 16) {
        TestKillQueue().push_back({std::move(name), -1, 0, 0});
    }
}

void ForgetKeptBreaks() {
    std::lock_guard lock(KeyRefundMutex());
    ForgetKeptFlag() = true;
}

void LockDoorFlagReceived(std::uint32_t flag, std::uint32_t before, std::uint32_t after, std::uint8_t from) {
    if (before != 0 || after == 0 || CoopDungeon::LocksOfDoorFlag(flag).empty()) {
        return;
    }
    std::lock_guard lock(KeyRefundMutex());
    if (LockDoorQueue().size() < 64) {
        LockDoorQueue().emplace_back(flag, from);
    }
}

std::vector<std::uint32_t> TakeKeyRefunds() {
    std::lock_guard lock(KeyRefundMutex());
    std::vector<std::uint32_t> out;
    out.swap(KeyRefundQueue());
    return out;
}

std::vector<std::pair<std::uint32_t, bool>> TakeKeyLends() {
    std::lock_guard lock(KeyRefundMutex());
    std::vector<std::pair<std::uint32_t, bool>> out;
    out.swap(KeyLendQueue());
    return out;
}

unsigned TakeChestsOpenedTwice() {
    return TheChestsOpenedTwice().exchange(0);
}

void TakenForOthers(const std::vector<std::uint64_t>& keys) {
    if (keys.empty()) {
        return;
    }
    Objects& objects = Instance();
    for (const std::uint64_t key : keys) {
        objects.Take(key);
    }
}

void OnEvent(const coop::net::Event& event) {
    Objects& objects = Instance();
    if (event.kind == coop::net::EventKind::reconnected) {
        objects.ForgetOwnerLog();  // a restarted server may hand out the same owner and epoch again
    }
    if (event.kind != coop::net::EventKind::message) {
        return;
    }
    if (objects.share_) {
        objects.Receive(event.message);
    }
}

namespace {

// The bosses of the last walk, for LastBossAlive (issue 109).
std::mutex g_bosses_mutex;
std::vector<Seen> g_bosses;
std::vector<std::uint64_t> g_bosses_ours;  // the bosses of g_bosses our game owns (boss-intro)
std::map<std::string, BossOwnership, std::less<>> g_boss_last;  // the last ownership reading per boss (BossOurs)
BossLives g_boss_lives;  // the last reading per boss body this scene, and its delete request (BossAliveKept)
std::vector<std::pair<std::uint64_t, std::string>> g_boss_shows;  // copies: their owner's animation (NoteBossOwners)
std::string g_boss_scene;  // the scene g_boss_lives is of
std::uint64_t g_bosses_at = 0;
constexpr std::uint64_t kBossesFreshUs = 1'500'000;

// Raid: Ganon's last stage, each walk (coop_ganon_final.h).
void NoteGanonFinal(u64 actor, const CoopBossDown::Budget::Look& look, bool fight, std::uint64_t now_ms) {
    namespace F = CoopGanonFinal;
    auto& table = CoopBrainState::TheTable();
    F::Look f;
    f.actor = actor;
    f.life = look.life;
    f.eye_stage = table.OwnValue(actor, "CurrentSequenceType").value_or(0) >= CoopGanonParts::kEyeSequence;
    f.eye_broken = table.OwnValue(actor, "DungeonBossGanon_IsBrokenThirdEyeWeakPoint").value_or(0) != 0;
    f.down = look.down;
    f.reaction = look.reaction;
    f.ours = look.ours;
    f.fight = fight;
    f.on = look.others;
    const F::Said said = F::TheDowns().See(f, now_ms);
    if (said != F::Said::nothing && fight) {
        LOG_INFO(Core, "coop: ganon: last stage: {} (down {} of {}, life {}) [{}]",
                 said == F::Said::down ? "he is down" : said == F::Said::up ? "he is up again"
                                                      : "he stays down: this down may take all of it",
                 F::TheDowns().Count(), CoopGanonRaid::kLateDowns, look.life, look.ours ? "ours" : "a copy");
    }
    if (F::TheDowns().WholeDue(now_ms)) {
        (void)table.Heal(actor, CoopGanonParts::kThirdEye, 100);
    }
}

// Raid: both arms of his second half together, each walk (coop_ganon_arms.h).
void NoteGanonArms(u64 actor, const CoopBossDown::Budget::Look& look, bool fight, std::uint64_t now_ms) {
    namespace A = CoopGanonArms;
    auto& table = CoopBrainState::TheTable();
    const auto sequence = table.OwnValue(actor, "CurrentSequenceType");
    const auto left = table.OwnValue(actor, "DungeonBossGanon_LeftHandWeakPointLife");
    const auto right = table.OwnValue(actor, "DungeonBossGanon_RightHandWeakPointLife");
    if (!sequence) {
        return;  // (not read: nothing is known of his arms)
    }
    const bool on = fight && look.others;
    const bool arms = *sequence == CoopGanonParts::kArmSequence && left && right;
    if (look.ours && on && arms) {
        (void)table.RaiseArms(actor, CoopGanonRaid::ArmPct(CoopGanonRaid::ThePlayers().load()));
    }
    std::uint32_t due = 0;
    A::Pair::Said said{};
    std::uint32_t first = 0;
    {
        auto& shared = A::TheArms();
        std::lock_guard lock(shared.mutex);
        first = shared.pair.First();
        said = shared.pair.See({actor, arms, left.value_or(0), right.value_or(0), on}, now_ms);
        if (said == A::Pair::Said::broke) first = shared.pair.First();
        due = look.ours && on && arms ? shared.pair.Due(now_ms) : 0;
    }
    if (said != A::Pair::Said::nothing) {
        LOG_INFO(Core, "coop: ganon: arms: his {} {} (left {}, right {}) [{}]", CoopGanonParts::NameOf(first),
                 said == A::Pair::Said::broke    ? "broke first: the other one within 20 s"
                 : said == A::Pair::Said::healed ? "healed"
                                                 : "and the other one are both broken",
                 left.value_or(0), right.value_or(0), look.ours ? "ours" : "a copy");
    }
    if (due != 0) {
        (void)table.Heal(actor, due, A::kHealPct);
    }
}

} // namespace

void NoteBosses(const std::vector<Seen>& seen, const std::vector<std::pair<u64, std::string>>& owned,
                const std::string& scene, const std::optional<coop::protocol::Vec3>& link) {
    std::vector<Seen> bosses;
    std::vector<std::uint64_t> ours;
    for (const Seen& s : seen) {
        if (s.name.starts_with("Enemy_DungeonBoss_")) {
            bosses.push_back(s);
            for (const auto& [address, name] : owned) {
                if (address == s.address) {
                    ours.push_back(address);
                }
            }
        }
    }
    std::lock_guard lock(g_bosses_mutex);
    g_bosses = std::move(bosses);
    g_bosses_ours = std::move(ours);
    g_bosses_at = CoopEvery::NowUs();
    if (scene != g_boss_scene) {
        g_boss_lives.clear();  // another scene's bodies (left with the scene, not deleted one by one)
        g_boss_scene = scene;
    }
    std::vector<CoopBossFights::Fights::Body> bodies;
    for (const Seen& s : g_bosses) {
        // (Koume and Kotake have no limit, but the fight with Twinrova starts with them)
        if (CoopBossDown::LimitOf(s.name) == nullptr && !CoopBossSistersHold::IndexOf(s.name)) continue;
        // (Ganondorf's scene is the whole castle: his fight begins when our Link is in his area)
        const bool near = link && CoopBossAim::Distance({(*link)[0], (*link)[1], (*link)[2]}, s.position) <=
                                      CoopBossAim::kAreaM;
        bodies.push_back({s.name, s.address, near});
    }
    CoopBossFights::WalkFights(std::move(bodies));  // whether each fight has the multiplayer changes
    for (const Seen& s : g_bosses) {
        if (s.life && s.life->life < s.life->max) CoopBossFights::HurtFight(s.name);  // (fixed for the fight from here on)
        if (s.life && CoopBossRally::FinalVolleyOn()) CoopBossRally::TheRally().Life(s.name, s.life->life, s.life->max);  // (the final volley)
        // boss-down-limit: what one down may take from him (every game follows it, the owner's Life step applies it)
        if (s.life && CoopBossDown::LimitOf(s.name) != nullptr) {
            const bool changes = CoopBossFights::TheFights().On(s.name);
            const std::uint64_t now_ms = CoopEvery::NowUs() / 1000;
            CoopBossDown::Budget::Look look;
            look.actor = s.address;
            look.life = s.life->life;
            look.max = s.life->max;
            look.down = s.animation && IsStunFor(s.name, s.animation->name);  // (Twinrova's own 'Fall' is no opening)
            look.ours = std::find(g_bosses_ours.begin(), g_bosses_ours.end(), s.address) != g_bosses_ours.end();
            look.reaction = s.animation && CoopBossDown::IsHitReaction(s.animation->name);
            const bool another_up = CoopBossDown::AnotherUpNear(s.position);
            if (s.name == CoopBossGroup::kTwinrova) {  // (not steered: Steer says nothing of who is up near her)
                CoopBossGroup::TheCounter().Fit(s.name, CoopBossDown::PlayersUpNear(s.position, link), now_ms);
            }
            look.too_few = !CoopBossGroup::TheCounter().Enough(s.name, now_ms);
            look.others = changes && another_up;
            // boss-group-hits: a down after one that too few players hit in is the same one again.
            look.again = CoopBossGroup::TheCounter().See(
                s.name,
                {look.actor, look.life, look.max, look.down, look.reaction, CoopBossDown::FinalAt(s.name, look.life),
                 look.ours, changes},
                now_ms);
            if (s.name == CoopGanonHelpers::kGanonSecond) {  // raid: his last stage in three downs
                NoteGanonFinal(s.address, look, changes, now_ms);
                NoteGanonArms(s.address, look, changes, now_ms);
                look.lifted = CoopGanonFinal::TheDowns().Lifted();
            }
            CoopBossDown::TheBudget().See(s.name, look, now_ms);
            if (s.name == CoopBossTail::kBoss) {  // ganon-tail: open or closed, the same rule in every game
                const std::string playing = s.animation ? s.animation->name : std::string();
                const bool chance = playing.find("Chance") != std::string::npos;
                CoopBossTail::Tail::Look tail;
                tail.actor = s.address;
                for (const Seen& other : g_bosses) {
                    if (other.name == CoopBossTail::kAttention) tail.attention = other.address;
                }
                tail.life = look.life;
                tail.down = look.down;
                tail.hurt = look.reaction || chance;
                tail.attacking = !chance && playing.find("Attack") != std::string::npos;
                tail.ours = look.ours;
                tail.on = look.others;
                tail.open_life = CoopGanonRaid::For(CoopGanonRaid::ThePlayers().load()).open_life;
                if (const std::string line = CoopBossTail::TheTail().See(tail, now_ms); !line.empty()) {
                    LOG_INFO(Core, "coop: boss tail: Ganon's tail: {} [{}, {}]", line, look.ours ? "ours" : "a copy",
                             playing);
                }
            }
        }
        if (s.life && CoopBossSistersHold::IndexOf(s.name)) {  // boss-group-hits: Koume and Kotake
            CoopBossSistersHold::TheHold().See(
                s.name,
                {s.address, s.life->life, s.life->max,
                 std::find(g_bosses_ours.begin(), g_bosses_ours.end(), s.address) != g_bosses_ours.end(),
                 CoopBossFights::TheFights().On(s.name), CoopBossDown::PlayersUpNear(s.position, link)},
                CoopEvery::NowUs() / 1000);
        }
        // Every boss body's death as our walk reads it (the LANE1 checks look for this line in each game).
        // Once per body: by its own last reading (row 191: several eggs share the name).
        const BossLifeSeen* was = BossLifeOf(g_boss_lives, s.name, s.address);
        if (s.life && s.life->life <= 0 && (was == nullptr || was->life > 0)) {
            // fix-283: a boss body died here: the slow presents of the next 10 s say which part (coop_frame_top.h)
            if (CoopFrameTop::MainBossBody(s.name)) {
                CoopFrameTop::TheWindow().Open(CoopFrameTop::Why::boss_kill, CoopFrameTop::NowUs());
            }
            LOG_INFO(Core, "coop: bosses: {} {:#x} read at life 0 here ({}): its death", s.name, s.address,
                     was == nullptr ? std::string("first reading") : "from " + std::to_string(was->life));
        }
    }
    NoteBossLives(g_bosses, g_boss_lives);
    if (!link) return;  // (a load: his place unread)
    const CoopBoss::Vec at{(*link)[0], (*link)[1], (*link)[2]};
    for (const CoopBoss::Room& room : CoopBoss::Rooms()) {
        if (room.scene == scene && !CoopBoss::StillInside(room, at)) {
            NoteBossesLeft(g_bosses, CoopBoss::AppearBodies(room), g_boss_lives);
        }
    }
}

void NoteBossDeleted(std::uint64_t address) {
    std::lock_guard lock(g_bosses_mutex);
    NoteBossRemoved(address, g_boss_lives);
}

std::optional<bool> LastBossAlive(std::span<const std::string_view> bodies) {
    std::lock_guard lock(g_bosses_mutex);
    const std::uint64_t now = CoopEvery::NowUs();
    if (g_bosses_at == 0 || now < g_bosses_at || now - g_bosses_at > kBossesFreshUs) {
        return std::nullopt;
    }
    return BossAliveKept(g_bosses, bodies, g_boss_lives);
}

std::optional<bool> LastBossMade(std::span<const std::string_view> bodies) {
    return LastBossMade(bodies, {});
}

std::optional<bool> LastBossMade(std::span<const std::string_view> appear, std::span<const std::string_view> bodies) {
    std::lock_guard lock(g_bosses_mutex);
    const std::uint64_t now = CoopEvery::NowUs();
    if (g_bosses_at == 0 || now < g_bosses_at || now - g_bosses_at > kBossesFreshUs) {
        return std::nullopt;
    }
    return BossMade(g_bosses, appear, bodies, g_boss_lives);
}

bool LastBossAway(std::span<const std::string_view> bodies) {
    std::lock_guard lock(g_bosses_mutex);
    const std::uint64_t now = CoopEvery::NowUs();
    if (g_bosses_at == 0 || now < g_bosses_at || now - g_bosses_at > kBossesFreshUs) {
        return false;
    }
    return BossAway(g_bosses, bodies, g_boss_lives);
}

bool LastBossReadDead(std::span<const std::string_view> bodies) {
    std::lock_guard lock(g_bosses_mutex);
    const std::uint64_t now = CoopEvery::NowUs();
    if (g_bosses_at == 0 || now < g_bosses_at || now - g_bosses_at > kBossesFreshUs) {
        return false;
    }
    return BossReadDead(g_bosses, bodies, g_boss_lives);
}

bool LastBossGone(std::span<const std::string_view> bodies) {
    std::lock_guard lock(g_bosses_mutex);
    const std::uint64_t now = CoopEvery::NowUs();
    if (g_bosses_at == 0 || now < g_bosses_at || now - g_bosses_at > kBossesFreshUs) {
        return false;
    }
    return BossGone(g_bosses, bodies, g_boss_lives);
}

bool LastBossOnWalk(std::span<const std::string_view> bodies) {
    std::lock_guard lock(g_bosses_mutex);
    const std::uint64_t now = CoopEvery::NowUs();
    if (g_bosses_at == 0 || now < g_bosses_at || now - g_bosses_at > kBossesFreshUs) {
        return false;
    }
    return BossOnWalk(g_bosses, bodies);
}

bool LastBossLaterIsBoss(std::span<const std::string_view> first, std::span<const std::string_view> later) {
    std::lock_guard lock(g_bosses_mutex);
    const std::uint64_t now = CoopEvery::NowUs();
    if (g_bosses_at == 0 || now < g_bosses_at || now - g_bosses_at > kBossesFreshUs) {
        return false;
    }
    return BossLaterIsBoss(g_bosses, first, later, g_boss_lives);
}

void ForgetBosses() {
    std::lock_guard lock(g_bosses_mutex);
    g_bosses.clear();
    g_bosses_ours.clear();
    g_boss_last.clear();  // another session's (or run's) owner says nothing here
    g_boss_lives.clear();
    g_boss_scene.clear();
    g_bosses_at = 0;
}

std::optional<bool> LastBossOurs(std::span<const std::string_view> bodies) {
    std::lock_guard lock(g_bosses_mutex);
    const std::uint64_t now = CoopEvery::NowUs();
    if (g_bosses_at == 0 || now < g_bosses_at || now - g_bosses_at > kBossesFreshUs) {
        return std::nullopt;
    }
    return BossOurs(g_bosses, g_bosses_ours, bodies, g_bosses_at, g_boss_last);
}

void SetUnreadyBosses(std::vector<std::string> bodies) {
    std::lock_guard lock(g_unready_mutex);
    g_unready = std::move(bodies);
}

void SetStarterBosses(std::vector<std::string> bodies) {
    std::lock_guard lock(g_unready_mutex);
    g_starter = std::move(bodies);
    g_starter_at = CoopEvery::NowUs();
}

std::optional<BossWatchWalk> TakeBossWatch() {
    std::lock_guard lock(g_watch_mutex);
    return std::exchange(g_watch, std::nullopt);
}

void SetDyingBosses(std::vector<std::string> bodies, std::vector<std::string> told) {
    std::lock_guard lock(g_unready_mutex);
    g_dying = std::move(bodies);
    g_dying_told = std::move(told);
}

std::optional<bool> LastBossHurt(std::span<const std::string_view> bodies) {
    std::lock_guard lock(g_bosses_mutex);
    const std::uint64_t now = CoopEvery::NowUs();
    if (g_bosses_at == 0 || now < g_bosses_at || now - g_bosses_at > kBossesFreshUs) {
        return std::nullopt;
    }
    return BossHurt(g_bosses, bodies);
}

std::optional<bool> LastBossPreBattle(std::span<const std::string_view> bodies) {
    std::lock_guard lock(g_bosses_mutex);
    const std::uint64_t now = CoopEvery::NowUs();
    if (g_bosses_at == 0 || now < g_bosses_at || now - g_bosses_at > kBossesFreshUs) {
        return std::nullopt;
    }
    return BossPreBattle(g_bosses, bodies);
}

void NoteBossOwners(std::vector<std::pair<std::uint64_t, std::string>> shows) {
    std::lock_guard lock(g_bosses_mutex);
    g_boss_shows = std::move(shows);
}

std::string LastBossOwnerShows(std::span<const std::string_view> bodies) {
    std::lock_guard lock(g_bosses_mutex);
    const std::uint64_t now = CoopEvery::NowUs();
    if (g_bosses_at == 0 || now < g_bosses_at || now - g_bosses_at > kBossesFreshUs) {
        return {};
    }
    for (const Seen& s : g_bosses) {
        if (std::find(bodies.begin(), bodies.end(), s.name) == bodies.end()) continue;
        for (const auto& [address, animation] : g_boss_shows) {
            if (address == s.address) return animation;
        }
        if (s.animation && std::find(g_bosses_ours.begin(), g_bosses_ours.end(), s.address) != g_bosses_ours.end()) {
            return s.animation->name;
        }
    }
    return {};
}

} // namespace CoopObjects
