// SPDX-License-Identifier: GPL-3.0-or-later
//
// Shared enemies, the hook side (docs/objects.md, "Design" and "Telling one
// actor from another"). No emulator code: coop_objects.cpp walks the game's
// actor list and hands each walk to Sync::Tick, which says what to send and
// which lives to write. Tested in tests/lichii/objects_test.cpp.
//
// - OBJECT_PRESENT for the enemies loaded in our scene, on every change and
//   every 2 s.
// - The owner sends OBJECT_SAMPLE (time, position, life) at most 20 a second
//   while it changes, once a second while it is still.
// - A copy we do not own whose life drops sends DAMAGE to the owner, summed
//   over 100 ms; the owner writes life minus the damage into its enemy.
// - A copy we do not own takes the owner's life from its samples (a lower
//   life at once; a higher one only when no hit of ours is in flight).
// - The owner's samples also carry rotation and velocity; a copy is placed
//   where the owner's enemy was 100 ms ago (Poses, every frame), so it stands
//   and moves where the owner's does, whatever its own AI wants.
// - With hurt on, a life the copy must lose (and DAMAGE on the owner) goes
//   through the game's own per-frame damage field, so the game plays its hit
//   reaction; a life that is not taken within 400 ms is written directly.
#pragma once

#include <algorithm>
#include "coop_enemy_forms.h"
#include "coop/host/game_items.hpp"
#include <array>
#include <atomic>
#include <cmath>
#include <deque>
#include <functional>

#include <cstdint>
#include <map>
#include <mutex>
#include <optional>
#include <span>
#include <set>
#include <string>
#include <tuple>
#include <string_view>
#include <utility>
#include <vector>

#include "coop/presence/blend.hpp"
#include "coop/protocol/messages.hpp"
#include "coop_actor_live.h"
#include "coop_boss_mirror.h"
#include "coop_boss_watch.h"
#include "coop_digest.h"
#include "coop_hook_pull.h"
#include "coop_npc_anim.h"
#include "coop_arm_cut.h"
#include "coop_obstacle_end.h"
#include "coop_ganon_parts.h"
#include "coop_guard.h"
#include "coop_rogue_prop.h"
#include "coop_copy_delay.h"
#include "coop_show_delay.h"
#include "coop_weak_point.h"

namespace CoopObjects {

// fix-527-boss K2: our Link's room index, published by coop_fairy's room tracker (its own frame and clock) and read by
// coop_objects into Sync::SetOurRoom on Sync's clock. -1: not known (rooms off, or a scene the room table lacks).
inline std::atomic<int>& TheOurRoom() {
    static std::atomic<int> room{-1};
    return room;
}

// fix-527-boss phase 1: cumulative counts of the ways an enemy leaves our game (Sync raises them where its notes are
// written); coop_boss_game takes a copy at a boss-room entry and logs the difference 10 s later.
struct EntryCounts {
    std::uint32_t away = 0;             // off our walk alive at our room change (away_)
    std::uint32_t left_told = 0;        // our game's own delete told `gone` to the others (left_)
    std::uint32_t gone_by_owner = 0;    // deleted here because its owner's game deleted it (OBJECT_REMOVE gone)
    std::uint32_t minions_deleted = 0;  // a copy's boss's add refused (MinionMaker)
    std::uint32_t twins_deleted = 0;    // a run-time spawn another game had already shared (SpawnTwin)
    std::uint32_t listed = 0;           // not cumulative: enemies on our walk now (set at PublishEntryCounts)
    // fix-528 phase 1 (the `coop: bosses: fight:` line, coop_hookshot.cpp): cumulative too.
    std::uint32_t minions_made = 0;        // our boss's add shared (MinionMaker)
    std::uint32_t boss_owner_changes = 0;  // a boss on our walk changed owner (OBJECT_OWNER, one owner to another)
    std::uint32_t stuns_covered = 0;       // a boss copy's own stun covered at BossStunPasses's bound, still a copy
    // Not cumulative (set at PublishEntryCounts): a room-table boss on our walk now (empty: none), and whether it died.
    std::string boss_listed;
    bool boss_dead = false;
};
// The last walk's counts, for another thread (coop_boss_game): a locked copy.
inline std::mutex& EntryCountsLock() {
    static std::mutex lock;
    return lock;
}
inline EntryCounts& EntryCountsShared() {
    static EntryCounts counts;
    return counts;
}
inline void PublishEntryCounts(const EntryCounts& counts) {
    const std::lock_guard<std::mutex> hold(EntryCountsLock());
    EntryCountsShared() = counts;
}
inline EntryCounts ReadEntryCounts() {
    const std::lock_guard<std::mutex> hold(EntryCountsLock());
    return EntryCountsShared();
}

// One actor of one walk.
// A hit place read from a game's hit record: kept only when finite and within `near` of the boss (a stale or
// unrelated record, or a garbage read, sends nothing).
inline std::optional<coop::protocol::Vec3> CheckedHitPlace(const std::array<float, 3>& at,
                                                           const coop::protocol::Vec3& boss, float near) {
    float d2 = 0.0f;
    for (std::size_t i = 0; i < 3; ++i) {
        if (!std::isfinite(at[i])) {
            return std::nullopt;
        }
        const float d = at[i] - boss[i];
        d2 += d * d;
    }
    if (!(d2 <= near * near)) {
        return std::nullopt;
    }
    return coop::protocol::Vec3{at[0], at[1], at[2]};
}

// design-child-ids-0142 phase 1: where a made child sits in its maker, as the walk read it from the maker's memory
// (coop_child_probe.h FindSlot): the maker actor, the holder's name hash (coop_holders.inc) and the item.
struct ChildSlotSeen {
    std::uint64_t maker = 0;
    std::uint32_t holder = 0;
    std::uint8_t item = 0;
};

struct Seen {
    std::uint64_t address = 0;  // the actor, in guest memory
    std::string name;           // the game's actor name
    std::uint64_t hash = 0;     // placement hash; 0 or ~0 when the game made it
    std::optional<coop::protocol::ObjectLife> life;
    coop::protocol::Vec3 position{};
    std::optional<std::array<float, 9>> rotation;  // actor +0x328, rows of 3
    std::optional<coop::protocol::Animation> animation;  // AS slot 0
    // Issue 150: a boss's other AS slots (Gohma's eye guard, eyelids),
    // read only for bosses (IsBoss); empty otherwise.
    std::vector<coop::protocol::SlotAnimation> slots;
    // design-boss-copy-smooth-0151 S1: a boss's play count per slot (slot 0, then one per `slots`); empty otherwise.
    std::vector<std::uint8_t> anim_plays;
    // Native boss sync (coop_boss_native.h): a boss's BSA component
    // (0 when not read) and, for one of ours, its brain and action verbs as
    // our game last set them (sent in its samples).
    std::uint64_t bsa_component = 0;
    std::optional<coop::protocol::BossBsa> bsa;
    std::optional<coop::protocol::BossVariants> variants;  // row 222 part 2: with bsa, its action variations (component 24)
    // Row 222 (coop_boss_orders.h): for one of ours, the battle manager's orders our game gave it (sent in its
    // samples, component 23).
    std::optional<coop::protocol::BossOrders> orders;
    // design-boss-part-targets S4 (coop_boss_orders.h): for a group root of ours, the orders our game gave each of
    // its parts (sent in its samples, component 32).
    std::optional<coop::protocol::BossPartOrders> part_orders;
    // Rows 222, 286 (coop_boss_shooter_table.h): for one of ours, the calls its Shooter took on our game (sent in its
    // samples, component 30).
    std::optional<coop::protocol::BossShooterCalls> shooter;
    // design-ganon-copy-shots-0144: the same calls' bodies (component 39).
    std::optional<coop::protocol::BossShooterBodies> shooter_body{};
    std::optional<coop::protocol::ShotFields> shot_fields{};  // fix-twinrova-field: what its shots left (component 51)
    // fix-twinrova-beam (coop_boss_look.h): for one of ours, where its look-IK bones turn (component 45).
    std::optional<coop::protocol::BossLookIk> look_ik{};
    // Row 149 (coop_brain_state.h): for one of ours, the move state in its AI blackboard (sent in its samples,
    // component 25).
    std::optional<coop::protocol::KeyedValues> brain;
    // Twinrova hand-over (coop_boss_shots.h): for one of ours, the shots its game fired (component 29).
    std::optional<coop::protocol::BossShots> shots;
    // Boss turns (0.11.8): an enemy's attack as its own game says (CoopBossNative::AttackFlagsAt: its BSA's current
    // action verb attribute Attack). nullopt: not read (no BSA, not an enemy).
    std::optional<bool> attacking;
    // fix-owner-bounce-guard-0144: for one of ours that attacks (not a boss), whether its Target slot 0 names a live
    // actor that is another player's body in our game (CoopBossWatch::SlotZeroActor + Classify): its attack there is
    // no fight of ours (docs/objects.md). nullopt: not read (not ours, not attacking, a boss) or a read failed.
    std::optional<bool> aims_at_other;
    std::uint8_t aim_player = 0;  // with aims_at_other: whose body
    bool aim_none = false;        // slot 0 was read and names no actor (log only: which kinds keep no target there)
    // fix-boss-stall-waits-0143: its current action verbs' own Attack or Interrupt attribute this frame (addr::IsAttack),
    // no reaction memory
    // (CoopBossNative::Boss::own_attack, the stall check). nullopt: not read.
    std::optional<bool> own_attack;
    // design-boss-part-targets 6a: one of ours whose game has a joined order out to its parts (CoopBrainState
    // Table::PartsJoin: Bongo Bongo's clap); object_state::parts_join in its samples.
    bool parts_join = false;
    // Row 344: its model's stun look as its game draws it (CoopColors::ReadStun), only when not 0.
    std::optional<coop::protocol::ObjectLook> look;
    // design-enemy-status-looks P1: its bad condition as its game has it (CoopStatus::ReadStatus), only when mapped.
    std::optional<coop::protocol::StatusLook> status;
    // design-boss-owner-model-0144 P2: a boss or part's own "takes no hit now" as component 38's bits
    // (CoopBossNative::HitGuard::GuardBits: takes_no_hit, bodies_no_hit; fix-boss-copy-nonleader-0151), when its Life
    // component was read.
    std::optional<std::uint8_t> guard;
    // The final rally volley (CoopBossRally::Rally::DoneMask): for a boss of ours, who has sent a ball back (component
    // 43). nullopt: nobody.
    std::optional<std::uint16_t> rally_done{};
    // boss-group-hits: who has hit a boss of ours at this opening (component 52; CoopBossGroup::Counter::Out).
    std::optional<coop::protocol::BossGroup> boss_group{};
    // Where a boss copy's own new hit landed (its game's hit record, +0x27c; IsBoss only, never one we replayed,
    // checked near the boss): sent with our DAMAGE so the owner's replay lands there (boss-intro).
    std::optional<coop::protocol::Vec3> hit_at{};
    // design-boss-weak-points-0153: a boss of ours with a weak bone (CoopWeakPoint::WeakBone): where that bone is now.
    std::optional<coop::protocol::Vec3> weak_bone{};
    // Since the last walk its Life component took a hit (CoopHitReplay::MovesSince, replay-handle-0122): own_hit for
    // a new record id (+0x1b94) not of our replay (our game's own hit: our Link's sword, arrow, bomb), replay_hit when
    // its step took our replay (the Replayer's own table). A fall while a replay waits is the replay landing only
    // without own_hit (g2-bosses probe 20261117-114108: two of A's hits on Gohma's copy were booked as B's
    // refused replay and never sent).
    bool own_hit = false;
    bool replay_hit = false;
    // design-rogue-item-upgrades-0144 P2: with own_hit, the DamageCause of our item that made it, when a cond row of
    // ours covers that item (CoopRogueItemsGame::TakeHitCause; 0: none). Our DAMAGE carries it to the enemy's owner.
    std::uint8_t hit_cause = 0;
    // fix-boss-guest-stun-0152: with own_hit, the DamageCause of our item that struck, by our own shots and the hit's
    // words (0: not known). A stun's DAMAGE of 0 carries it.
    std::uint8_t stun_cause = 0;
    // guest-stun-2: with own_hit not read as ours, its attacker nobody or an enemy: the DamageCause of our item its damage
    // type names (CoopStunStart::OursByType; 0: none). Only for a stun told to the owner, never for kill credit.
    std::uint8_t type_cause = 0;
    std::string hit_by{};  // guess E's line: the attacker of a boss's own_hit not read as ours
    std::string_view hit_of{};   // W3: a made actor of this weapon row of ours struck (cause 0; our own enemy only)
    // Protocol 14: with a hit taken, the hit record its damage step took (CoopObjects' ReadHitRecord).
    std::optional<coop::protocol::HitRecord> hit_record{};
    // Its last record id was read in this walk and in the one before (so "did not move" is known; PvP's FollowLife).
    bool hit_id_read = false;
    // Issue 133 (whose hit): a new hit in its game's own hit record (not our replay of the owner's), and whether
    // its attacker was our Link or one of our own projectiles (CoopProjectiles::HitIsOurs). Not set: no new hit.
    std::optional<bool> hit_ours{};
    // fix-boss-guest-hit-kd-0151: a boss's or part's whose-hit (hit_ours is reset for bosses: issue 133's kill rules
    // are for plain enemies). N4 reads it: our no-life hit on a boss copy (King Dodongo's bomb in his mouth, a seed in
    // Gohma's eye) goes to its owner as a DAMAGE 0 with its hit record, which the owner's game replays (ReplayStuns).
    std::optional<bool> boss_hit_ours{};
    bool own_shot_end = false;  // boss-group-hits: a shot or bomb of ours ended at this boss just now
    // Its Life component (0: none read); a copy boss's is held at life 1 by its own Life step
    // (CoopBossNative::Table::HeldLifeStep) until its owner's dies.
    std::uint64_t life_component = 0;
    // Row 97 (coop_event_member.h): whether it is an event member in our Link's event
    // (InSameEvent, the game's own test); nullopt when it has no event member component.
    std::optional<bool> event_member;
    // design-pause-run-v2 phase 3 (coop_event_refused.h): the event run's gate refused its pause in the event running
    // here (the game left it out of the event): never guessed into our event (EventPartnerWhy). Read only in an event.
    bool refused = false;
    // Row 138(8) (coop_sensor_claim.h): whether our Link is in its area by its own logic input (the game's own
    // sensor of our Link: Jabu-Jabu's IsInOpenMouthArea ...); nullopt when it has none of them.
    std::optional<bool> sensor_in_area;
    // design-child-ids-0142 phase 1: a made child of a holder kind, found in a live maker's holder (no placement hash).
    std::optional<ChildSlotSeen> child_slot;
    bool child_slot_pending = false;  // no slot read yet, and its maker's holder still waits for an actor it asked for
    // NEXT2-342: one of Barinade's arms or jellyfish: its item in her holder (CoopArmCut::Namer). nullopt: not known yet.
    std::optional<CoopArmCut::PartItem> part_item;
    // fix-copy-asleep-hit-doubled-0144: what its game's Life step took of a change kept for it (GivenFate::keep)
    // since the last walk (the kept give's Pending went to 0). That part of a fall is its owner's, never our hit.
    std::int32_t kept_taken = 0;
    // fix-enemy-double-on-return-0152: with no placement hash, which actor it is (CoopActorLive::BodyOf). nullopt: not read.
    std::optional<CoopActorLive::Body> body{};
    // design-boss-copies-0152 P1: a boss or part the game keeps asleep (its steps do not run): no player sees it move.
    bool asleep = false;
};

// An animation a copy should play (the owner's AS slot 0 command). The
// mover checks the copy's slot 0 every game frame: another name is played
// again at once, and `frame` is set after it (and again when a new sample
// finds the copy more than a few frames off), so the copy's own AI cannot
// pull it back for long and a replay never restarts it from frame 0.
struct PlayWish {
    std::uint64_t address = 0;
    std::string name;
    float rate = 1.0f;
    // The owner's frame where the copy is shown (kBehindUs ago), from the
    // latest sample: its frame plus rate * 30 a second since it was taken.
    float frame = 0.0f;
    std::uint64_t sample = 0;  // the sample's time: a new one checks the frame
    // Issue 150: the AS slot (0: the whole body). Other slots are a boss's
    // (Gohma's eye guard): played and framed the same way, never counted
    // as the copy's own AI taking over.
    std::int32_t slot = 0;
    // Not empty: played again only over an animation with this (or, split
    // at '|', one of these) in its name
    // (a chest shown open, issue 195: only over its closed idle "CloseWait",
    // never over its own opening when our Link opens it here).
    std::string only_over;
    // Townspeople and enemies (PlaysByFrame, coop_npc_anim.h). `play_frame`:
    // `frame` is the playing frame (slot +0x10c on both sides) and is
    // compared the short way round a loop of `loop` frames (0: not known),
    // run on at `run` frames a game frame (below 0: at `rate`). `alias`
    // (townspeople and animals, row 386): the copy's slot keeps the name its own AI asked
    // for while it plays this one.
    bool play_frame = false;
    bool alias = false;
    float loop = 0.0f;
    float run = -1.0f;
    // Row 175: never played over the copy's own death (`keep_own_death`) or a boss copy's own stun (`keep_own_stun`,
    // row 169) in slot 0. We read those from its own animation (PictureDeathHere, LifelessKillHere, row 169's own
    // stun), and a play put over it at once erased it before any walk saw it (CoversOwnReaction).
    // design-enemy-sync phase 4: a plain enemy's own stun is no longer kept (ai-stuns' `stun_plain` removed): its
    // stun is its owner's (the stunner's game once the server hands it over, else the owner's replay of the hit);
    // phase 6: a boss keeps its own until Sync::BossStunPasses's bound. Only the plain stun the gate lets through (N4)
    // is not covered (CoversOwnReaction), so that stun has one writer.
    bool keep_own_death = false;
    bool keep_own_stun = false;
    bool fall_is_move = false;  // its 'Fall' is its own move, no stun (anim::FallIsOwnMove: Twinrova, Dark Link)
    // enemy-sync phase 1 (reports/design-enemy-sync.md, coop_copy_gate.h): a plain enemy's copy (Enemy_, not a boss
    // or its part, not a guard or townsperson) shown from fresh owner samples, outside an event here, and not dying by
    // its own animation (`keep_own_death`): the Mover gates its slot 0, so its own AI's plays are refused at the game's
    // slot play and only the owner's animation is played. Phase 3: a resting owner's copy is gated too (B2's
    // owner_rests is gone); its refused plays are the takeover notes Sync::OwnerRests turns into targeting at once.
    bool gate = false;
    // enemy-sync phase 6: a boss's or its part's copy. Gated as a plain one (GatesCopy); its own stun plays through
    // the gate and is not covered (keep_own_stun) until Sync::BossStunPasses's bound, then neither (Pass::none).
    bool boss = false;
    // design-boss-copy-smooth-0151 S1: the owner's play count of this slot (-1: not sent) and the owner it is
    // counted by (a new owner's count starts its own: never a replay by itself).
    std::int32_t play_count = -1;
    std::uint8_t owner = 0;
    // design-boss-copies-0152 P0 (bosses and parts; numbers only): when the owner's first sample of this play was made
    // (0: its start was not seen), how old the play was in it, and the owner's time the copy's place is shown at.
    std::uint64_t started = 0;
    float started_age_ms = 0.0f;
    std::uint64_t place_time = 0;
    // P5: the copy is drawn by its owner's bones now (CoopBossBones::Drives): its animation runs on under them for its
    // effects and sounds, so a set of its frame may wait longer (FrameSlack).
    bool by_bones = false;
    // design-sync-all-0152 S4 (coop_own_hit.h), a gated plain copy: our newest hit on it (server time, 0: none lately),
    // whether its own AI's flinch may still start for it, how long after it an owner's flinch still answers it, and
    // since when the owner's shown animation is a hit reaction (its first sample's time, 0: it is none).
    std::uint64_t own_hit = 0;
    bool own_hit_opens = false;
    std::uint64_t own_hit_answer_us = 0;
    std::uint64_t owner_hurt = 0;
};

// The frame of an animation `age_us` after it showed `frame` at `rate`
// (30 game frames a second); never below 0.
float FrameAfter(float frame, float rate, std::int64_t age_us);

// design-boss-copy-smooth-0151 S1: whether the Mover plays `p` again on a copy whose slot already shows its name:
// the owner's play count of that slot moved since `seen` (the owner and count last played or seen; updated here),
// counted by the same owner, and the copy's own slot did not just start it (`slot_started`: its playing frame,
// within kFreshPlayFrames: no second start). A count seen first, or a new owner's, is only noted.
inline constexpr float kFreshPlayFrames = 2.0f;
bool OwnerPlayedAgain(std::pair<std::uint8_t, std::int32_t>& seen, const PlayWish& p,
                      std::optional<float> slot_started);

// The frame a copy is shown at for wish `p`, `since_us` after the Mover's wish list was made.
float WishFrame(const PlayWish& p, std::int64_t since_us);

// The Mover's frame check for a copy whose slot already shows `p.name` (coop_objects.cpp): the frame to set now,
// if any. `frame`: WishFrame's; `copy_frame`: the copy's slot frame (+0x10c for a play_frame wish, +0xe8 else;
// none: unreadable). A play_frame wish (townspeople, enemies, and since design-boss-copy-smooth-0151 P1 bosses and
// their parts, every slot) is set at most once a second per `key` (copy and slot) through `resync` (jitter-b);
// any other (chests, doors) whenever it is more than kFrameSlack off.
// `copy`'s own frame may be FrameSlack off first (design-boss-copies-0152: the one place that says how much).
float FrameSlack(const PlayWish& copy);
struct CopyFrameCheck {
    std::optional<float> set;
    float gap = 0.0f;
    bool gave_up = false;  // its sets did not take: left to its own playback (log once)
};
CopyFrameCheck CheckCopyFrame(const PlayWish& p, std::uint64_t key, float frame, std::optional<float> copy_frame,
                              std::uint64_t now_ms, CoopNpcAnim::Resync& resync);

// deku-visuals-b: a chest's own opening command, the lid opening (read from
// the romfs: AS/Obj_TBox_A_01 has "FrontOpenSmall", AS/Obj_TBox_A_02
// "FrontOpen"; Pack/Actor/Obj_TBox_A_02 and _A_03 bring AS _A_02, the other
// Obj_TBox_* packs (A_01, A_04, A_06, GlassTruth, NoBake) only AS _A_01).
// Empty for the Treasure Chest Shop's chests (their game keeps its own).
std::string ChestOpening(std::string_view actor);

// deku-visuals-b: a cobweb or one of its parts (the Deku Tree's
// Obj_InsideTheDekuTree_SpiderWeb_A_* and _InteractiveSpiderWebParts_A_*,
// and any other Obj_*SpiderWeb*): their AS has a "Burn" command.
bool IsWeb(std::string_view actor);

// PlayWish::only_over: true when `only_over` is empty or one of its
// '|'-separated parts is in `slot_name`.
bool PlaysOver(std::string_view slot_name, std::string_view only_over);

// Row 175: this play would put the owner's animation over the copy's own death or stun that its own AI put in
// slot 0 (PlayWish keep_own_death / keep_own_stun). Not played; the Mover tells Sync of a death (NoteOwnDeath).
bool CoversOwnReaction(const PlayWish& wish, std::string_view slot_name);

// enemy-sync phase 1 (PlayWish::gate): the copy `name` of this wish has its own plays refused at the game's slot play.
// `in_event`: an event runs here (Sync::SetEvent): the copies' own AI runs as before.
bool GatesCopy(std::string_view name, bool reacts, bool npc, bool guard, bool in_event, const PlayWish& wish);


// Row 175: a copy whose death here we read from its own animation, not from a life: a Poe sister's painting
// (PictureDeathHere) and a lifeless enemy that reacts (LifelessKillHere, issue 133).
bool DeathReadFromAnimation(std::string_view name, bool reacts, bool life_read);

using Mat3 = std::array<float, 9>;

// A rotation matrix (rows of 3) as a unit quaternion (x, y, z, w), and back.
coop::protocol::Quat QuatOf(const Mat3& m);
Mat3 MatOf(const coop::protocol::Quat& q);

// One-time pickups (docs/items.md): a 64-bit placement key that another game
// set to 1 removes the actor with that placement hash here (a Gold Skulltula
// and its Obj_RupeeToken), so it cannot be taken twice.

// A pose to write into a copy (+0x31c and +0x328).
struct PoseWrite {
    std::uint64_t address = 0;
    // design-boss-copy-smooth-0151 S5: drawn past its newest sample (extrapolated), and so while it moves (starved).
    bool past_newest = false;
    bool starved = false;
    std::uint64_t behind_us = 0;  // design-boss-copies-0152 P0: how late it is shown (P5: its owner's bones as late)
    // P5: a boss or part whose owner's bones may be drawn on it: not one that is dying here or there (a ragdoll and a
    // death scene are its game's own).
    bool bones = false;
    coop::protocol::Vec3 position{};
    // jitter-b (coop_follow.h): how fast `position` moves, metres a second (unset: still).
    std::optional<coop::protocol::Vec3> velocity;
    std::optional<Mat3> rotation;
    // Row 385: its owner holds it (a carried copy) or another game carries/throws it (a world object it moves): the
    // Mover clears its body's speed after the teleport (CoopLiftPlayer::HeldCopyStill), so it does not sink.
    bool still = false;
    // Row 414 (CoopLiftPlayer::object_hold): the player who holds it on its own screen (0: none known), and whether
    // that is its owner's own word (a shared object's Lifted) rather than a world object it moves (held_strong).
    std::uint8_t held_by = 0;
    bool held_strong = false;
};

// A life to write into an actor (its +0x1c10 life value).
// design-copy-most-life-0142 P1: a boss copy's most life set to its owner's (the Life component's most, +0x1c18, the
// same kind of write as our Link's most from MaxLife). Never its current life: that is levelled by the raise through
// its own Life step. Produced once per difference, read back by the walk (Sync::NoteMost).
struct MostWrite {
    std::uint64_t address = 0;   // the copy (actor)
    std::int32_t most = 0;       // its owner's most
};

struct LifeWrite {
    std::uint64_t address = 0;
    std::int32_t life = 0;  // the life it should have
    // Above 0: give it this much damage through the game's own damage field
    // (Life + 0x228) instead of writing life, so the game reacts to the hit.
    std::int32_t hurt = 0;
    // With a hurt: where the player who hit stands, when known (the enemy is
    // knocked away from there).
    std::optional<coop::protocol::Vec3> from;
    // With a hurt: the player who hit (0: not known). Row 177: the replay names their puppet as the attacker.
    std::uint8_t hitter = 0;
    // With a hurt: where the hitter's hit landed (DAMAGE's hit_at): the replay lands there (Gohma's eye).
    std::optional<coop::protocol::Vec3> hit_at{};
    // With a hurt (protocol 14): the hit that happened (DAMAGE's hit_record, or the owner's sample hit): the
    // replay gives the game that hit (its weapon, element, place) instead of the stand-in sword hit.
    std::optional<coop::protocol::HitRecord> record{};
    // Past the hit replay (a hit record the game's damage rules judge): the amount goes straight into the game's
    // Life step (Hookshot, patch 0007), so the game still runs its own death. For the test kill: a boss takes no
    // plain hit outside its weak point (Gohma on the ceiling). Never written directly: not taken, nothing happens.
    bool direct = false;
    // With a hurt on our own enemy: replayed through its invincibility (coop_bongo_hands.h: a hand that holds a player).
    bool through = false;
    // Raise its life to `life` through the game's own Life step (a negative sum the hook writes as life:
    // CoopActorEvents::HealInStep), never a write:
    // a boss copy that becomes ours with less life than its old owner's had (held at 1 by HeldLifeStep, or
    // lowered by its own hits) takes the old owner's life, so one hit never kills a near-full boss (Barinade).
    bool heal = false;
    // The test script's kill (`kill <name>`): a kill, as the game's own killing blow would be. In the game that owns
    // the enemy it goes past its life stops (CoopActorEvents::PassStops; Gohma's stop at 1 outside her chance time
    // held a test kill at 1 in LANE1 run 4). A copy's own Life step still holds a copy boss (HeldLifeStep); its hit
    // goes to the owner as DAMAGE, judged there as any hit.
    bool test_kill = false;
    // design-enemy-sync phase 4 (step 3): a stun another player's game made on its copy of our enemy (DAMAGE 0 with
    // its hit record), not handed to them within kStunReplayUs: `record` replayed through the game's own damage
    // step with no life (`hurt` 0), so our game's AI makes the one stun (its look and animation go out as ours).
    bool stun = false;
    // design-boss-weak-points-0153 (with `stun`): another player's shot our own boss judges now (JudgeShots), and the
    // way it flew. Its guard's look back is not stretched by kStunReplayUs: it was not kept waiting.
    bool judged = false;
    std::optional<coop::protocol::Vec3> way{};
    // fix-boss-core-hookshot-0152 (with `stun`): a hookshot's hit on our boss or part (Hit::hookshot); `drawn`: at the end
    // of a pull, taken through its no-hit time (the hooker's copy, guarded as ours is, took it there).
    bool hookshot = false;
    bool drawn = false;
    // fix-boss-life-late-parts-0152: `life` is what the copy's owner's game says it has: past our game's own life stops
    // (CoopActorEvents::PassStops), a death or not.
    bool owner_life = false;
    // The replay this give stands in for can no longer land (a later hit took its place in the game's one waiting
    // record): given untied, or the later replay would drop it.
    bool replay_over = false;
    // With a `direct` hurt: how much of it went to the Life step already in this wait (GiveOldHurts), so that part is
    // not added a second time where the step has not run since (LifeAsk::again).
    std::int32_t again = 0;
    // fix-boss-guest-stun-0152, with `stun`: the game's bad condition the stunner's item starts (coop_stun_start.h; the
    // record alone starts none).
    std::optional<int> condition{};
};

// Shared: enemies, animals (a cucco is Animal_Cucco), townspeople (Npc_, but
// not Navi, held equipment or invisible helpers) and the breakable world
// objects (coop_world.h). Not the order-puzzle actors (IsOwnPuzzle) or the followers (IsOwnFollower).
bool IsShared(std::string_view name);

// A puzzle or minigame each game runs on its own (issues 149, 151): the Lost Woods stage scrubs, the Business
// Scrubs (shops) and the fishing pond's owner. (The Scrub Brothers, hit 2, 3, 1, are shared since
// design-deku-scrubs-231-0144: IsScrubBrother.)
// Their state is kept in the game's own code from its own player; only the
// solve or the prize is shared (docs/dungeon.md, docs/items.md). The pond's
// fish are shared (IsFish).
bool IsOwnPuzzle(std::string_view name);
// design-deku-scrubs-231-0144: a Scrub Brother of the 2-3-1 puzzle (Deku Tree, Kokiri Forest grotto). Shared as
// one group (PackFamily "scrub_brothers") that one game runs: flagged battle_manager (the server's puzzle_root) and
// unready while our Link is not in their fight (Sync::SetScrubsReady).
bool IsScrubBrother(std::string_view name);

// Row 214: an actor whose own AI goes with the local Link (waits for it, runs ahead of it, comes to it, is
// carried by it): the Ganon's Castle escape's Zelda (Npc_Hylia_Zelda_Adult*), child Ruto, the dogs, Epona,
// the ranch horses and the Ingo who races on one. Each game runs its own, never shared, so no owner's escort is put over a game whose
// own Link and story flags are elsewhere, and a leave, a join or an owner change mid-escort moves nothing.
bool IsOwnFollower(std::string_view name);

// Issue 151 (fishing-2, fishing-3): a fish (Animal_Fish_*). Shared like any animal, with
// one owner game; the lure rules in Sync (SetLures, FISH_LURE) move a fish to the game
// whose lure is nearest it, and a fish its owner catches is gone for everyone.
bool IsFish(std::string_view name);

// Issue 191: guards (docs/objects.md, "Guards"). The stealth guards that throw
// a child out when they spot him (Npc_Hylia_Soldier_SecurityGuard in the
// castle garden, Npc_Gerudo_GEN_SecurityGuard and Npc_Gerudo_FortressGuard),
// and the town soldiers (Npc_Hylia_Soldier_*, Npc_Hylia_ImperialSoldier_*),
// who salute, greet and turn to Link. Shared like any townsperson, with one
// owner; a copy that reacts to our Link (IsGuardReaction) is handed to us.
bool IsGuard(std::string_view name);

// A guard animation that answers this game's Link and no other: noticing,
// discovering, surprise, alert, found (the stealth guards' 'Notice',
// 'NoticeTurn_Quick', 'Discover', 'Surprise'), and the town soldiers'
// 'Salute', greeting and talk. Not walking, waiting or turning on a patrol,
// which differ between games only by timing.
bool IsGuardReaction(std::string_view name);

// True for an actor that is gone, or shows done, once its placement key is
// set: chests, pickups (rupees, hearts, heart pieces and containers, silver
// rupees, Gold Skulltulas and tokens), spider webs, red and blue ice,
// cracked walls and floors, broken rocks and the Deku Tree's falling
// floors (the Shadow Temple's stays as ground once fallen). Only these are
// removed when another player sets their key (Sync::Take). Everything else
// with a key (enemy and silver rupee counters, the Fire Temple's hammer
// pillars, torches, waterfalls, paintings, enemies) changes state instead of
// going away, so its actor stays; the room shows it done when it loads again
// (issue 138).
bool RemovedWhenTaken(std::string_view name);
// fix-owner-deku-spider-web-0152: of those, an obstacle (a web, a Deku Tree falling floor, a cracked wall or floor, a rock,
// red ice): removed even beside our Link and whenever it loads in the scene of its take (no item to take twice).
bool IsTakenObstacle(std::string_view name);

// Issue 109: whether a boss is alive in one walk, from its body actors
// `bodies` (Twinrova: Koume, Kotake and Twinrova; never its eggs, minions or
// shots). True when one of them is there with life left; false when none is
// there, or every one there is at 0 life; nothing when one is there whose
// life was not read (unknown: the boss logic then keeps its old rule).
std::optional<bool> BossAlive(const std::vector<Seen>& seen, std::span<const std::string_view> bodies);
// Row 114: a boss off the walk is not dead. Phantom Ganon left the walk at life 15, and "none there" read as his
// death: his host's Game Over was sent as the boss beaten. A boss's death is the game's own life 0, read while its
// death runs (its event deletes it later), so a body off the walk reads by what was last known of it, with no time:
// - last read at life 0: dead (its death ran; deleted after it);
// - last read with life left, no delete request for it since (the game took it off its list, as it does with live
//   actors, churn-b): away, alive;
// - last read with life left, then deleted (the game's delete request, patch 0007; or our own remove of a copy):
//   removed alive. Never a death; it no longer keeps a boss of several bodies alive (Twinrova's sisters), but a
//   boss whose bodies are all removed alive is not dead either.
// T1: a boss of several bodies (bodies[0] its last, CoopBoss::Bodies) is alive while its earlier bodies read at 0 or
// gone and bodies[0] is off the walk, never read at life 0 (the fused Twinrova before the sisters' merge makes her).
// A body never read this scene (a save that beat it): none there, dead as before. Without delete requests (the
// emulator) a body off the walk with life left is away. `last` keeps the last reading per body name; it is
// forgotten with the scene and on a new session (CoopObjects' NoteBosses and ForgetBosses).
struct BossLifeSeen {
    std::uint64_t address = 0;
    std::int32_t life = 0;
    bool removed = false;  // a delete request for `address` came after that reading
    bool left = false;  // our Link was out of the boss's room since that reading, the body off the walk (NoteBossesLeft)
};
// One reading per body: a name may have several bodies at once (Gohma's eggs, a boss's two hands), each read by
// its own address. (Row 191: kept by name alone, two eggs took turns in the one reading, and the dead one logged
// "read at life 0 here (from 1): its death" on every walk until it was deleted, as if it had been revived.)
using BossLives = std::map<std::string, std::vector<BossLifeSeen>, std::less<>>;
void NoteBossLives(const std::vector<Seen>& walk, BossLives& last);
// The last reading of the body `name` at `address`; nullptr: never read.
const BossLifeSeen* BossLifeOf(const BossLives& last, std::string_view name, std::uint64_t address);
void NoteBossRemoved(std::uint64_t address, BossLives& last);
// fix-copy-end-boss-made-0153: our Link is out of the room of the boss with these bodies: what is off the walk now is
// no boss in his fight any more for the next entry, though the game told no delete (BossAway). A new reading clears it.
void NoteBossesLeft(const std::vector<Seen>& walk, std::span<const std::string_view> bodies, BossLives& last);
std::optional<bool> BossAliveKept(const std::vector<Seen>& walk, std::span<const std::string_view> bodies,
                                  const BossLives& last);
// Whether that "dead" (BossAliveKept false) is a reading of its death: a body read at life 0, on this walk or as its
// last reading this scene (T1: of several bodies, only bodies[0]'s). False for a boss none of whose bodies was read here (a save that beat it, or the walk
// never saw it): dead for the pull, never proof of a death (G2 review: a beaten set must never come from it).
bool BossReadDead(const std::vector<Seen>& walk, std::span<const std::string_view> bodies, const BossLives& last);
// fix-phantom-intro-replay-0152: whether our game has no body of the boss any more: none on this walk, and each one read
// this scene deleted since (or none read). BossAliveKept says "alive" for a boss removed alive (no death); this says he
// is not there, so his room has to make him again. A body the game only took off its list (no delete) is not gone.
bool BossGone(const std::vector<Seen>& walk, std::span<const std::string_view> bodies, const BossLives& last);
// Row 361: whether our game has made the boss: one of the bodies its door's event makes (`appear`) lives, or, when those
// are several (Twinrova's sisters), the one they merge into (`bodies`[0]) does. False for a boss read dead.
std::optional<bool> BossMade(const std::vector<Seen>& walk, std::span<const std::string_view> appear,
                             std::span<const std::string_view> bodies, const BossLives& last);
// design-final-intro-late-0153: whether a body of that name (exact) is on this walk, whatever its life: he stands here
// now. Not BossAliveKept: Ganon's first half, deleted at 1 % life, reads alive there for the rest of the scene.
bool BossOnWalk(const std::vector<Seen>& walk, std::span<const std::string_view> bodies);
// fix-copy-end-boss-made-0153: whether our game has made the boss, for an entry into his room: BossAliveKept, but only
// with a body of his on this walk. One last read alive and off the walk since (away, or deleted alive) is no boss to
// come in to: lane run NEXT2-206, a second Morpha entry read the body of the first as made, played the bare intro over
// an empty room, and the room's own ask, the only maker of her, was then refused as a replay.
std::optional<bool> BossMade(const std::vector<Seen>& walk, std::span<const std::string_view> bodies,
                             const BossLives& last);
// ... and whether he is alive in our game but off this walk, not deleted (churn-b), our Link in his room ever since: no
// entry goes by it, a second ask of his intro in the same fight is still refused by it (Phantom Ganon in his paintings).
// Once our Link was out of the room it is over: the room's own ask makes him again.
bool BossAway(const std::vector<Seen>& walk, std::span<const std::string_view> bodies, const BossLives& last);
// fix-ganon-first-half-bodies-0153: whether the later half of a boss of two halves (Ganon's second) is the boss now:
// it is on this walk; or neither half is and the later one was read this scene (its death, or away). False while the
// first half stands (a second try after a wipe too) and while the later half was never read here.
bool BossLaterIsBoss(const std::vector<Seen>& walk, std::span<const std::string_view> first,
                     std::span<const std::string_view> later, const BossLives& last);

// boss-copy-b: whether a boss is still in its pre-battle phase in one walk,
// from its body actors' own animation (AS slot 0): Gohma's `Sleep` and
// `Pre_Battle_*` (on the ceiling, before her drop). True when a body there
// plays one; false when the bodies there play others (the fight, or her
// intro under way); nothing when no body there has its animation read.
bool IsPreBattleAnimation(std::string_view name);
std::optional<bool> BossPreBattle(const std::vector<Seen>& seen, std::span<const std::string_view> bodies);

// Whether our game owns the dungeon's boss (boss-intro): from this walk when the boss is in it (`ours`: the
// addresses of the bosses we own), else the last walk that had it, for kBossOursKeepUs: the owner's Gohma is
// deleted by her own death event, and her death must still be known as the owner's then. `last` keeps one
// reading per boss body name (updated here).
struct BossOwnership {
    bool ours = false;
    std::uint64_t at_us = 0;
};
inline constexpr std::uint64_t kBossOursKeepUs = 10'000'000;
std::optional<bool> BossOurs(const std::vector<Seen>& walk, std::span<const std::uint64_t> ours,
                             std::span<const std::string_view> bodies, std::uint64_t now_us,
                             std::map<std::string, BossOwnership, std::less<>>& last);
// Whether any of the boss's bodies has lost life (life below its maximum):
// false while every body seen is at full life, nothing when none is seen or a
// life is not read.
std::optional<bool> BossHurt(const std::vector<Seen>& seen, std::span<const std::string_view> bodies);

// The id of an enemy the scene made without a placement hash: the scene, the
// actor name and its place in the order such enemies of that name appeared
// in this scene visit (first seen first; the same walk ordered by x, then z).
// Both games load a scene's own enemies the same way, so they match; enemies
// made near one player (a Stalchild under one game's Link) do not, and stay
// each game's own. The top bit is set, the rest is FNV-1a 64.
std::uint64_t SceneSpawnId(std::string_view scene, std::string_view name, unsigned order);
// NEXT2-342: the id of a part named by its item in its boss's holder: the boss's shared id, the holder, the item.
std::uint64_t HeldPartId(std::string_view scene, std::string_view name, const coop::protocol::ObjectId& boss,
                         std::uint32_t holder, std::uint32_t item);

// Enemies the game rolls near a player (docs/objects.md, "Rolled spawns"):
// the night Stalchild the scene's AutoPlacementMgr makes rise out of the
// ground around Link. Where players are together only one game rolls them (the
// lowest player number whose Link is within Sync::kRollNearM of the roll); it
// shares each with OBJECT_SPAWN of a made id. The others delete their own rolls
// there and create the decided ones. A player with no lower-numbered player
// near keeps and shares its own rolls (issue 124: player 2 far from player 1
// in the night field got none).
bool IsRolled(std::string_view name);

// Multi-stage enemies (gohma-larva): an enemy whose next stage is another
// actor. A Gohma egg (Enemy_Gohma_Egg, Enemy_DungeonBoss_Gohma_Egg) hatches:
// the egg actor goes, alive, and an Enemy_Gohma_Larva is made where it lay,
// only in the game that runs the egg (its owner; a copy is held in the
// owner's animation). That game shares the larva with OBJECT_SPAWN of a made
// id, like a rolled enemy, and ends the egg with OBJECT_REMOVE reason gone,
// so the other games delete their egg copy and make the larva.
bool IsHatchingEgg(std::string_view name);
bool IsHatchling(std::string_view name);

// Row 172 (Forest Temple, after a player died): an enemy whose life 0 is its split, not its death. The Floormaster
// (and its Lens of Truth one) holds three Enemy_Floormaster_Little in its own ActorHolder (Pack/Actor
// ActorHolderParam "Little", MaxActors 3, IsAutoRecreate); at life 0 it hides (Floormaster.brain.Hiding, no Die
// animation in its AS), the Littles jump out, and a Little that is not killed in time grows it back
// (FloormasterGrow). Its life 0 is read as a death only once every Little linked to it (its group) died too.
bool SplitsAtZero(std::string_view name);
// Row 172 (dungeon-sweep-0118-2): what such an enemy splits into (Enemy_Floormaster_Little, _Little_Truth). Only
// a game whose own Floormaster's life read 0 splits (a copy is held at life 1 or more and runs none of it), and
// the Littles have no placement hash, so nothing shared them: every other game had none, saw only the regrow, and
// the Floormaster could be finished only in that one game. Now the game that split shares its Littles (OBJECT_SPAWN
// of a made id, whoever owns the root; the group link then gives them the root's owner), and the others make
// copies. A game that splits while another player's Littles are near deletes its own; two splits at once keep the
// lower player number's (its spawn reaches the other, which removes its own: OBJECT_REMOVE gone).
bool IsSplitPart(std::string_view name);
// fix-morpha-stands-after-leave-0152: a child its maker makes once and wakes again for each attack (ActorHolderParam
// IsAutoRecreate false; its own AI ends with OneShotActorSleepThis, not with a delete): Morpha's tentacles (TentacleMain
// holds one) and King Dodongo's babies that dive. Deleted, the maker has none left to wake: Morpha's attack (verb 112)
// waits for a sleeping one with no end, once she is ours (the session's end, a hand-over).
bool SleepsInItsHolder(std::string_view name);
inline constexpr float kSplitReachM = 30.0f;  // a brood's reach (its GroupPart's)

// Boss minions (native boss sync, docs/dungeons-boss.md): an enemy a boss makes
// in the fight (King Dodongo's babies, Big Octo's children). With native boss
// sync every game's boss runs the same spawn action, so each would make its
// own. Only the game that owns the boss (its maker, the nearest boss of that
// name within kMinionReachM) keeps and shares them (OBJECT_SPAWN of a made
// id, as a rolled enemy); the others delete their own and make the owner's.
// No owner known for the maker: as before (matched by order, SceneSpawnId).
// Empty when the name is no boss minion; else the maker's actor name.
std::string_view MinionMaker(std::string_view name);
inline constexpr float kMinionReachM = 40.0f;
// Row 231: more than this many of one minion made by a copy's boss within kMinionLoopUs (each deleted here) is a
// loop (logged once, still deleted): Meg makes 3 decoys a cycle, King Dodongo a few babies, Gohma an egg at a time.
inline constexpr std::size_t kMinionLoopMax = 12;
inline constexpr std::uint64_t kMinionLoopUs = 3'000'000;

// Row 230 (Geno's survey): a Redead's or Gibdo's scream freezes only its owner's Link. The scream is the game's own
// sensor attack (Redead.action.sleepparalysis: ExecuteSensorHitSetupAttack) on the AI's target, and an AI targets
// only its own game's Link, never a puppet. So the owner's game shares the hit its Link took (ObjectStrike, its
// kind words) and every other game whose own Link stands in the scream's reach takes that hit (HurtOurLinkNative):
// the player's own SleepParalysis reaction (Player ConditionParam, 210 frames), as in a game of one.
// The actors with RedeadParam (Enemy_ReDead*, Enemy_Gibdo*, never their _Dictionary entries).
bool IsScreamer(std::string_view name);
// Row 222 (Twinrova, option C): a boss's battle manager (Enemy_KotakeKoumeBattleManager: it chooses its sisters'
// battle state from its own game's Link; no BSA of its own). Flagged object_presence::battle_manager by a game that
// does not share its orders (option A, SetSharesOrders): one game without them keeps the group with its owner.
// PresenceFlagsBattleManager: whether a manager's presence carries the bit.
constexpr bool PresenceFlagsBattleManager(bool is_manager, bool shares_orders) { return is_manager && !shares_orders; }
bool IsBattleManager(std::string_view name);
// Row 232: the boss a summoned piece grabs for (Enemy_DeadHand_Hand -> Enemy_DeadHand), else empty. While a piece we
// own is in its attack (its grab: it holds our own Link), our presence entry of that boss carries
// object_presence::grabbed_here, and the server hands the boss to us (Session::grab_owner): his AI rises only for a
// grab in his own game (OneShotDeadHandHandSendMessage MessageAppear).
std::string_view GrabbingSummoner(std::string_view name);
// enemies-dying-01111: a boss or part some boss room names (CoopBoss::Rooms parts): the director handles its death.
bool InBossRoomTable(std::string_view name);
// A hit our Link took from a screamer is its scream (not its bite) when it plays the scream's AS node (Shout,
// CryStanding), or took no life while it plays none of the bite's (Attack_*).
bool IsScream(std::string_view animation, std::int32_t took);
// RedeadParam ParalysisEnableDistMax 5.5 m and ParalysisEnableAngleDiff 45 degrees (the same in town; the Gibdo's
// are the Redead's): our Link within that reach of the enemy's place and front (no rotation: the distance only).
inline constexpr float kScreamReachM = 5.5f;
inline constexpr float kScreamHighM = 2.5f;  // (its DisableLookIKHeight: one floor)
inline constexpr float kScreamAngleDeg = 45.0f;
bool InScreamReach(const coop::protocol::Vec3& enemy, const std::optional<coop::protocol::Quat>& facing,
                   const coop::protocol::Vec3& link);
// Row 230: a hit on our Link names its attacker only by place (the hit record's +0x2a0: the Redead's own place, live
// 2026-11-23 0.2 m off it; its +0x240 word is the hit's sensor from a pool, not an actor). The screamer (IsScreamer)
// of `objects` (address -> anything with .name and .position) nearest to `from` within kScreamerAtM, else 0. An
// unknown place (not finite, or all zero) names none.
inline constexpr float kScreamerAtM = 1.5f;
template <typename Objects>
std::uint64_t ScreamerAt(const Objects& objects, const coop::protocol::Vec3& from) {
    if (!std::isfinite(from[0]) || !std::isfinite(from[1]) || !std::isfinite(from[2]) ||
        (from[0] == 0.0f && from[1] == 0.0f && from[2] == 0.0f)) {
        return 0;
    }
    std::uint64_t best = 0;
    float best_m = kScreamerAtM;
    for (const auto& [address, o] : objects) {
        if (!IsScreamer(o.name)) {
            continue;
        }
        const float dx = o.position[0] - from[0], dy = o.position[1] - from[1], dz = o.position[2] - from[2];
        const float m = std::sqrt(dx * dx + dy * dy + dz * dz);
        if (m <= best_m) {
            best = address;
            best_m = m;
        }
    }
    return best;
}

// A placed actor that may come into being in one game only, after the scene
// loaded: the Gold Skulltula a player shakes out of a tree. Its owner names
// it with OBJECT_SPAWN of its placed id; a game without that placement holds
// it as a late encounter (below: a copy once its Link is near and its own one
// did not stream in, dropped when the owner's samples stop), and deletes the
// copy if its own one turns up.
bool IsAnnounced(std::string_view name);

// Player report 99 (issue 252): an enemy placed in the scene that a game
// makes from its own logic or event, so the games need not all have it:
// the Gerudo Fortress jail guards (Enemy_MiddleBoss_GerudoThief*, made by
// GerudoFortress_Common_Level_CarpenterSet_0N when that player walks into
// the cell), and every other placed enemy a Logic_Create, ambush, room or
// gimmick makes (mini-boss rooms, Gimmick_*_Appearance, ...). Only the game
// whose player set it off has it; the others never did. A game's logic may
// also make it at the scene's load (its own per-game flags say the guard is
// out), so its owner names it whenever it is first seen, at load or later
// (IsAnnounced only later); a game without that placement makes a copy once its
// Link is within kEncounterNearM of it and its own did not come in
// kEncounterWaitUs (one that only streams in by distance comes by then), and
// deletes the copy if its own one turns up. If the copy was killed here
// (OBJECT_REMOVE dead), our own one that turns up later in this visit is that
// same enemy, already dead: it dies at once and is never listed, so the
// server keeps the kill (issue 133, no respawn). A held one whose owner's
// samples stop for kEncounterStaleUs is dropped (its owner left or unloaded
// it). Not the bosses and their parts
// (the boss sync) and not the enemies the sync makes or keeps its own way.
bool IsLateEncounter(std::string_view name);
inline constexpr float kEncounterNearM = 40.0f;
inline constexpr std::uint64_t kEncounterWaitUs = 1'500'000;

// Row 348 (owner, 0.12.0): an enemy the game makes during play (a spawner, a summon, an enemy our actions call up)
// that no rule above takes. It has no placement hash, so it went by its order in the scene (SceneSpawnId), which
// names the same enemy on two games only when both made the same ones: one made in one game only was never seen
// anywhere else. Now such an enemy (with a life, first seen kLateUs or more after the scene's first walk; the ones a
// scene makes as it loads keep their order ids) is shared as a made id (OBJECT_SPAWN), and the other games make
// it (the spawn director), as a rolled Stalchild. Ours is deleted only when another game's spawn of the same name,
// still alive here, within kSpawnTwinReachM of where it was made or is now, stands for it (each of theirs for one of
// ours; no time limit: our Link may set off the spawner long after), so no enemy is lost; two spawns shared at once
// (within kSpawnTwinUs) keep the lower player number's. Not bosses, their parts or battle managers (the boss
// sync), the named kinds above, enemy shots, puzzles, picture book actors.
bool IsRunTimeSpawn(std::string_view name);
inline constexpr float kSpawnTwinReachM = 20.0f;
inline constexpr std::uint64_t kSpawnTwinUs = 5'000'000;
// fix-discord-u16-b1-3: a boss part's own death here names its boss (BossesWithPartsDying) for this long at most
// from its first life-0 read on our walk: Barinade's jellyfish is gone ~2 s after it; a part left at 0 longer is a
// step of its fight (Kotake/Koume at the fusion), not a death in the way of the next phase.
inline constexpr std::uint64_t kPartDyingUs = 3'000'000;
// Player report 200 (Gerudo Fortress): an encounter is the game's whose logic made it. A copy of it in another game
// stands for the owner's enemy; its death there runs that game's own consequences of an encounter that game never
// began. The jail guard (Enemy_MiddleBoss_GerudoThief*) is the case: the cell's logic
// (GerudoFortress_Common_Level_CarpenterSet_0N, its Dead and Logic_Alive plugs) answers the guard's death with the
// defeat event (SageOfSpirit_RescueCarpenter GerudoFortress_DestroyGerudoThief0N: Player_Event
// EventPlayerWarpToTargetActor, GerudoThiefDropKey, the cell's camera), with the Player of that game as its
// performer. The owner's killing blow was replayed on every copy (row 177: with that game's Link as the attacker), so
// a player in the outdoor prison had their Link warped into the cell's room below (under the map), and a player
// standing in the room was warped to the defeat spot too. So outside a dungeon such a copy never dies by its own
// death (CopyGoesWithoutDeath): when its owner says it died it is deleted, as a copy its owner deleted, and the
// encounter's result comes by the shared flags (DestroyGerudoThief_*, the cell key, the rescue: report 99); its look
// follows the owner's own death animation until then. Of every event flow in the romfs, the defeat and rescue
// entries that warp the Player are the Gerudo rescue's (above, its appear, lose and prison entries) and the boss
// fights' (Get_Stone*_DefeatBoss, SageOf*_DefeatBoss, Defeat_Ganon: the boss sync's). In a dungeon nothing changes:
// its rooms keep their own kill counters and shutters, which may count a copy's death (not checked).
bool CopyGoesWithoutDeath(std::string_view name, bool dungeon);
// Row 212 (the owner's 0.11.8 playtest, gerudo-212): the same root through an owner change. The server's rules (an
// owner busy or paused, a boss turn, the hitter, the near rule) handed player 2's cell guard to player 1, whose game
// only had a copy: "now ours", so report 200's rule (a copy goes without a death) no longer held, the copy died as
// player 1's own and player 1's cell logic ran the defeat event, the key drop and the carpenter's rescue for a fight
// player 2 made. An encounter whose death our level logic answers with its own defeat event, and that our logic made
// (not a copy), is listed with object_presence::own_logic: the server never gives it to a game that only has a copy.
// Of the romfs's defeat and rescue entries that warp the Player (above), outside the boss fights only the Gerudo
// Fortress cells' are such an encounter: Enemy_MiddleBoss_GerudoThief_0N in GerudoFortress_* (CarpenterSet_01..04;
// DreamWorld's GerudoThiefStage is a boss stage: the boss sync's, unchanged).
bool OwnLogicEncounter(std::string_view name, std::string_view scene);
// Row 212: an actor each game runs on its own in this scene. Gerudo Fortress's four carpenters
// (Npc_Hylia_013.._016_Adult, cell N holds Npc_Hylia_01(2+N)_Adult): each cell's logic
// (GerudoFortress_Common_Level_CarpenterSet_0N) drives its carpenter from that game's own Found_*,
// AppearGerudoThief_*, CloseShutter_* and the rescue (Dm_Gerudo_0020 with its settings, per game since report
// 200), so a shared one put one game's carpenter (its pose, its owner's event: 'bound by the event' in the
// rescuer's game) over another game's carpenter at another step. The rescue's results are shared flags
// (report 99: DestroyGerudoThief_*, the keys, Saved_*, IsAfterHelpCarpenter_*, WarpPoint0N_ClearEvent), so each
// game's own carpenter follows them natively. Elsewhere (Gerudo Valley's tent, Kakariko) they stay shared.
bool IsOwnInScene(std::string_view name, std::string_view scene);
inline constexpr std::uint64_t kEncounterStaleUs = 5'000'000;

// An enemy animation that plays as it dies ("Die", "Dead_Fall",
// "Damage_Death"): a word Die, Dead or Death at the start or after '_'. An
// owned enemy that leaves the walk while playing one died, even when its life
// could not be read (the big Skulltula has none we can read; issue 133).
bool IsDeathAnimation(std::string_view name);

// Issue 133 (an enemy whose life cannot be read: Deku Scrubs, Tailpasaran, ...): our copy of it left our walk
// after playing its own death animation here (`own_death_recent`) while its owner's samples show no death and the
// owner has not said it dead: our game killed it. Its life never fell, so no hit was summed; the kill itself goes
// to the owner (DAMAGE cause killed). Never a boss or a boss's part (the boss sync has their deaths).
bool LifelessKillHere(std::string_view name, bool reacts, bool life_read, bool own_death_recent,
                      std::string_view owner_animation, bool owner_said_dead);

// Row 175 (run 20261119-230405): a Poe sister in her painting (Enemy_GhostPicturePerformer_Poe_*, no life, it never
// leaves the walk as it dies) that our arrow hit while ours is a copy: its own 'Pct_Die' was put back to the owner's
// 'Pct_Wait' at once, so the room logic never went on (no scramble, no sister). True when our copy (owned by another
// player) now plays its own death and the owner's newest animation is no death: the kill goes to the owner at once
// (DAMAGE cause killed, as issue 133's lifeless kill), the owner's animation no longer goes on ours, and the owner's
// "dead" leaves ours to its own game (its death runs the room logic here). Phantom Ganon's performers are his fight's
// (the boss sync): never.
// fix-forest-painting-enemies-0144: a Poe sister in her painting (Enemy_GhostPicturePerformer_Poe_*; Phantom Ganon's
// performers are his fight's). Each game's picture manager shows her in the painting away from ITS Link, so her owner's
// manager picks the painting for all: never woken or event-claimed to another game. Killed in any game, she dies by her
// own death in every game (Sync::StartPictureDeath), so each game's room logic goes on.
bool IsPicturePerformer(std::string_view name);

bool PictureDeathHere(std::string_view name, bool life_read, bool owned_by_other, std::string_view own_animation,
                      std::string_view owner_animation);

// Issue 35 (4): an animation that hides the model (the withered Deku Baba's
// "Upside_Visible_Off_Spine4", the stem's "DownSide_Visible_Off_Withered_Spine6"):
// "Visible_Off" at the start or after '_'. A plain enemy's copy never
// plays its owner's one: its own game hides it in its own step (its death),
// the same step that takes it off Navi's and the Z-target's list. Replayed
// alone, it hid a copy that stayed alive and targetable.
bool IsHideAnimation(std::string_view name);

// Issue 35 (3): an enemy waiting on the ceiling to drop on a Link (the
// Skulltula's "CeilingWait", any LOD variant).
bool IsCeilingWait(std::string_view name);
// Row 303: that, or a boss in its pre-battle wait on the ceiling (Gohma's 'Pre_Battle_Ceiling_*'), whose fight its
// own game's AI starts only for a Link it perceives: a copy's player under it claims it (the server hands it over).
bool WaitsOnCeilingForLink(std::string_view actor, std::string_view animation);
// fix-gohma-start-0144: that wait before any Link was found (not her '_Turn' / '_Find'): a copy's own find counts only then.
bool WaitsUnfoundOnCeiling(std::string_view actor, std::string_view animation);
// Our Link at `link` stands under a ceiling enemy at `enemy`: within
// kCeilingUnderM across (x, z) and below it by at most kCeilingDropM (y up).
inline constexpr float kCeilingUnderM = 4.0f;
inline constexpr float kCeilingDropM = 30.0f;
bool UnderCeilingEnemy(const coop::protocol::Vec3& enemy, const coop::protocol::Vec3& link);

// fix-skulltula-ceiling-turn (known issue: a ceiling Gold Skulltula that turns to a player stays still on the other
// screen). The module path is whole: the owner sends its actor's 3x3 (+0x328) when it turns 1 degree or more, and a
// copy's 3x3 is written from it every frame through the game's set-matrix call. What is not known is whether the
// game's turn is the actor's 3x3 at all (it may be a bone or a look IK). The probe line, in every game, on each turn
// start of the actor's 3x3 of a Skulltula (plain, Gold, wall; any animation):
//   `enemy: skulltula turn owner=<slot> yaw=<deg> side=<owner|copy>`
// The owner's line with no copy line: the copy's write does not land. No line at all while it visibly turns: the turn
// is not the actor's 3x3. Only with an owner known (never solo); a Not shared Gold Skulltula is not in the sync.
bool IsSkulltula(std::string_view actor);  // Enemy_Skulltula*, Enemy_Skullwalltula*
// The heading of the 3x3's third column (as the Forest Temple floor's turn note): degrees, -180..180.
float YawDegrees(const Mat3& m);
// A turn starts when the 3x3 has moved 1 degree or more from the last one taken, after kTurnRestUs with none.
inline constexpr std::uint64_t kTurnRestUs = 500'000;
struct TurnProbe {
    std::optional<Mat3> taken;     // the 3x3 last taken (moved 1 degree or more from the one before)
    std::uint64_t moved_at = 0;    // when it was taken (0: never moved)
    // This walk's 3x3: true on a turn start.
    bool Step(const Mat3& now_m, std::uint64_t now_us);
};
std::string TurnLine(std::uint8_t owner, const Mat3& m, bool ours);

// Issue 150: a boss animation that plays while it is stunned or knocked down
// ("Stun_Lp", "Down_Start", "Fall_St" when Gohma drops from the ceiling): the
// first word, LOD suffix off, is Stun, Down, Fall, Faint or Chance, or starts
// with ChanceTime or DownTimeReaction (row 169: Morpha, Volvagia, the Poe
// sisters, Phantom Ganon, Ganondorf). A seed in Gohma's eye stuns it and takes
// no life, so a stun is the only sign of that hit. Row 211: also the stuns with
// another first word: Ganondorf's LightBallDamage (his ball sent back into him),
// Ganon's LightArrowDown / LightArrowDamage / Lightarrow, StunA.. (Lizalfos,
// Gerudo Thief), ShortStun (Big Octo), Dark Link's Dark_Chance / DarkChance,
// Paralysis and Freeze, and Ganon's Tail_Chance.
bool IsStunAnimation(std::string_view name);

// ganondorf-hang-0153: a sword hit now would hang this boss for good. Ganondorf's and Twinrova's small hit reaction
// (action verb InterruptSmallHit) is the shared module Bokoblin.action.interruptsmallhit, which ends when the
// animation 'SmallDamage' has played, and their animation tables have none: the verb never ends and the boss hangs in
// its last pose. No sword reaches them there in a one-player game; their downs (IsStunAnimation) take it, not
// Twinrova's own 'Fall' (IsOwnFall). The other
// bosses have that animation or a small hit module of their own. An empty (unread) animation: false.
bool SwordHitHangs(std::string_view actor, std::string_view animation);
// The same bosses, whatever they play: their InterruptSmallHit / InterruptMediumHit never ends once it runs.
bool ReactionNeverEnds(std::string_view actor);

// ai-stuns: a plain (not boss) enemy's stun of a hit that takes no life (a Deku Nut, the boomerang, the hookshot):
// the first word starts with Stun ('Stun_Lp', the Lizalfos' 'StunA_St'), or is ShortStun, Paralysis or Faint.
// Not 'Down', 'Fall', 'Chance' or 'Freeze': a plain enemy's own moves or a hit's reaction that takes life.
bool IsPlainStunAnimation(std::string_view name);

// design-sync-all-0152 S2: an animation a hit gives (a flinch, a stun, a death), of any actor.
bool IsHitReaction(std::string_view name);
// design-sync-all-0152 S4: a hit reaction that is neither a stun, a down nor a death.
bool IsFlinch(std::string_view name);

// This boss's 'Fall' is a move of its own, no knock-down (anim::FallIsOwnMove: Twinrova, Dark Link).
bool IsOwnFall(std::string_view actor, std::string_view animation);

// The stun rule for an enemy of this name: IsStunAnimation (without IsOwnFall) for a boss or its part, else
// IsPlainStunAnimation.
bool IsStunFor(std::string_view actor, std::string_view animation);

// fix-king-dodongo-down-hit-one-screen-0152: the owner's boss gets up from its down (or already rolls), so no hit downs
// it: a stun its copy's own AI starts now is only the copy's down going on, never a new one. King Dodongo: 'Damage_End'
// (his weak time is over there) and 'Rolling_*' (invincible). Other bosses: false (not read).
bool UpFromDown(std::string_view actor, std::string_view owner_animation);

// An animation name without its level-of-detail suffix ("Wait_ModelOnlyLOD"
// is "Wait"), so a far copy's LOD variant is not another animation.
std::string_view AnimationBase(std::string_view name);
// Row 386: a LOD stand-in ('Wait_ModelOnlyLOD', '..._LOD'), what a game plays for an actor far from its own Link.
// Never put on a copy (Sync::Plays): near our Link it showed a frozen, T-posed model sliding.
bool IsLodAnimation(std::string_view name);

// Enemies made of several actors (docs/objects.md, "Groups"): a boss and its
// parts, an enemy and what it summons. Each part follows a root of one of the
// names `roots` (the first name found wins, then the nearest), within `reach`
// metres (0: anywhere in the scene). `boss`: the group's fight lock is a
// boss's (60 s).
struct GroupPart {
    std::vector<std::string_view> roots;
    float reach = 0.0f;
    bool boss = false;
    // SH5 (design-boss-sync-adult1): its group entry carries object_group::own_owner, so the server gives the part a
    // player of its own (part_owner) instead of its root's owner.
    bool own_owner = false;
};
// The rule for a part, or null when `name` is no part.
const GroupPart* PartOf(std::string_view name);
// design-boss-part-targets P6b: Bongo Bongo's hands are own_owner parts (a player each) only in a runtime that wraps
// both the hand's and the body's message handlers (wraps 60 and 61: v3 patch 0099, patches-v4 0076): only there do
// the body's owner's orders reach a hand's owner's game and each hand's answers the body's owner's. Without them (the
// emulator, an older kit) the hands keep the old rule, the body's owner (own_owner off), so no game waits on answers
// only a copy hand would give. Off until the module's hello says both are wrapped (SetBossOrders, coop_hookshot.cpp).
void SetBongoHandWraps(bool both_wrapped);
bool BongoHandWraps();
// A real boss or mini-boss: its root actor (Enemy_DungeonBoss_*, Enemy_MiddleBoss_*, and the roots of boss
// groups); never a picture book _Dictionary actor, and never one of a boss's parts (IsBossPart) unless it is
// itself a group's root (Twinrova: Kotake's and Koume's root when no battle manager is loaded). Row 149: the
// old name test took every Enemy_DungeonBoss_* name for a boss of its own, so King Dodongo's roll centre
// (Enemy_DungeonBoss_Dodongo_Attention_RollingCenter, made anew for each roll) sent its own boss group lock
// when it was not linked to King Dodongo, and the native boss sync took its owner, not King Dodongo's: in the
// boss owner's game the roll centre could be another player's copy.
bool IsBoss(std::string_view name);
// A part of a boss (PartRules' boss parts: the Attention actors, King Dodongo's roll centre, Barinade's arms
// and jellyfish, Morpha's tentacle, Bongo Bongo's hands, Gohma's eggs, Twinrova's witches, ...) that is no
// group's root. It follows its root: the native boss sync gives it its root's owner from the first frame
// (BossPartRoot), the server's group link its root's owner and fight; an own_owner part (SH5) keeps the server's
// owner of the part in both (only the fight lock is its root's).
bool IsBossPart(std::string_view name);
// A boss or one of its parts named as one (what IsBoss was before row 149): the rules every boss actor shares
// (its life, its hits, its slots and animations, its own native boss sync entry).
bool IsBossOrPart(std::string_view name);

// design-enemy-health-display P2 (hookshot/src/coop_enemy_hp.h): the boss copies' owner life by Life component, for
// the game's thread. A boss copy here is held at life 1+ and never follows its owner (docs/boss-multiplayer.md), so
// the enemy hearts take Sync's owner_life for it, never the held copy's life. One writer (the object walk, as
// CoopDifficulty::Kinds is written: Publish at each whole walk, the whole table), any number of readers (Of); no lock:
// a sequence count, a read torn by a Publish is read again. A copy that turns ours (hand-over: Sync::Ours) is not
// published by the next walk, so the reader falls back to its own read the frame Ours says so. A table no walk
// published for kStaleMs (the walk stopped: session gone, scene load) answers nothing (the design's fallback:
// owner_life stale -> the last shown kept that long, then the local read).
class OwnerLives {
public:
    static constexpr std::size_t kSlots = 64;
    static constexpr std::uint64_t kStaleMs = 2000;
    struct Entry {
        std::uint64_t component = 0;
        std::int32_t life = 0;
    };
    void Publish(std::span<const Entry> entries, std::uint64_t now_ms) noexcept {
        const std::uint32_t s = seq_.load(std::memory_order_relaxed);
        seq_.store(s + 1, std::memory_order_relaxed);
        std::atomic_thread_fence(std::memory_order_release);
        std::size_t n = 0;
        for (const Entry& e : entries) {
            if (n == kSlots) break;
            if (e.component == 0) continue;
            slots_[n].component.store(e.component, std::memory_order_relaxed);
            slots_[n].life.store(e.life, std::memory_order_relaxed);
            ++n;
        }
        for (std::size_t i = n; i < kSlots; ++i) slots_[i].component.store(0, std::memory_order_relaxed);
        stamp_ms_.store(now_ms, std::memory_order_relaxed);
        seq_.store(s + 2, std::memory_order_release);
    }
    std::optional<std::int32_t> Of(std::uint64_t component, std::uint64_t now_ms) const noexcept {
        if (component == 0) return std::nullopt;
        for (int tries = 0; tries < 4; ++tries) {
            const std::uint32_t s1 = seq_.load(std::memory_order_acquire);
            if ((s1 & 1u) != 0) continue;
            std::optional<std::int32_t> found;
            const std::uint64_t stamp = stamp_ms_.load(std::memory_order_relaxed);
            for (const Slot& slot : slots_) {
                if (slot.component.load(std::memory_order_relaxed) == component) {
                    found = slot.life.load(std::memory_order_relaxed);
                    break;
                }
            }
            std::atomic_thread_fence(std::memory_order_acquire);
            if (seq_.load(std::memory_order_relaxed) != s1) continue;
            if (stamp == 0 || now_ms > stamp + kStaleMs) return std::nullopt;
            return found;
        }
        return std::nullopt;
    }

private:
    struct Slot {
        std::atomic<std::uint64_t> component{0};
        std::atomic<std::int32_t> life{0};
    };
    std::array<Slot, kSlots> slots_{};
    std::atomic<std::uint32_t> seq_{0};
    std::atomic<std::uint64_t> stamp_ms_{0};
};
OwnerLives& TheOwnerLives();
// ai-turns: a plain enemy kind that takes turns between players like a boss (Session::next_turn, listed in its
// presence with object_presence::takes_turns): the big one-on-one melee fighters whose attacks come one at a time
// (Moblin, Lizalfos, Dinolfos, Stalfos, Like Like, Iron Knuckle). Exact actor names; never a boss, a part, a pack
// helper (Haribote decoys), a shot (Moblin club shock wave) or a Wolfos (a pack that circles: known-issues.md).
bool TurnsAsEnemy(std::string_view name);
// Pair/pack survey: the family of enemies that fight together by messages between their AIs ("lizalfos" for
// Lizalfos and Dinolfos, "stalfos", "wolfos"; empty: none). GroupsOf puts one family within kPackReach in one group
// (root: the lowest id), so the pack has one owner and its teamwork runs in one game; never the boss bit (plain enemies).
std::string_view PackFamily(std::string_view name);
inline constexpr float kPackReach = 25.0f;
// lizalfos-sync-0131: a PackFamily of mid-bosses (the Dodongo's Cavern Lizalfos pair, "middleboss_lizalfos"): one
// group of every one of the family in the walk (no reach), each entry with the boss bit (the root's own one too).
constexpr bool MiddleBossPair(std::string_view family) { return family == "middleboss_lizalfos"; }
// fix-ironknuckle-sit-0144: a throne-pair Iron Knuckle (Black, White; never a lone Silver) on its throne ('Sit', and 'StandUp' off it) takes no life from a hit, so
// a hit of ours on its copy there that took none is no stun (N4 says nothing: no DAMAGE 0, no hand-over to the hitter).
bool SeatedTakesNoHit(std::string_view name, std::string_view animation);
// design-boss-softlocks-0144 P3: a throne-pair knuckle's colour ("Black", "White"; "" for any other actor, a lone Silver
// and Nabooru included) and its partner's (the other colour; "" for none).
std::string_view ThroneColour(std::string_view name);
std::string_view ThronePartnerColour(std::string_view name);
// P3: our Link within this of the seated knuckle counts as in its room (its own Sit needs a Link in sight anyway).
inline constexpr float kThroneLinkM = 30.0f;
// An enemy that keeps its target (no attack read sent, so no turns): Anubis, which mirrors its target.
bool KeepsTarget(std::string_view name);
// Row 287: Phantom Ganon's phase 1, the ride through the paintings (his AS slot 0 'Appear', 'Run' and the ride-jump
// attack 'RideJumpAttack_Start' / '_Loop' / '_Attack' / '_End': pganon-probe-8bf5f256 game-out-A.txt:6228-6807), is
// one sequence of his meta AI (Table::FightsPlayerOnly) in his owner's game, with the paintings' imitations running
// beside it. A turn handed him over at each ride-jump's end; the new owner's game took him in 'Run' and never let him
// out of the paintings again (game-out-A.txt:7485-7491, then 'stuck' x3 at :8349/:10335/:11823, no 'Appear'). While he
// rides, no attack read is sent (as KeepsTarget), so the server never turns him; his land battle and phase 2 take
// turns as before. Owner-death, pause and the fight's start still move him (not turns).
bool RidesThePaintings(std::string_view name, std::string_view animation);
// Boss turns (0.11.8): a sample's object_state bits for an enemy's attack as its game read it (Seen::attacking):
// attack_read whenever it was read, attacking with it while the attack runs; 0 when not read.
std::uint8_t AttackBits(std::optional<bool> attacking);
// Row 211 (shot-reflect-211-4): the makers (CoopEnemyShots::MakersOf) of every rally ball (IsRallyBall) among the
// actor names of a walk. From the walk's whole actor list (Collect), not from Seen: a boss's shot is no shared object,
// so it is never in Seen (proof run 20261123-045939: the hold never came on). Sync::SetRallyMakers before Tick.
std::vector<std::string_view> RallyMakers(const std::vector<std::string>& actor_names);
// Row 211: an enemy's attack as sent (Seen::attacking), kept on while a rally ball of its own flies in our game. His
// light ball's shooting move (Ganondorf's BasicAttack, verb 112) ends as the ball leaves, and a boss turn passed
// there (proof run 20261123-031042: three turns, each with his ball in the air) moved him to a game where no ball
// flies, so the owner's volley ('Parry_Ready') and the stun of a rally won ran in a game that had just become a copy
// and the new owner's verbs took them over. Not read stays not read.
std::optional<bool> AttackWithRally(const Seen& s, const std::vector<std::string_view>& rally_makers);
// Row 149: the root whose owner a boss part takes in a walk (PartOf's roots in order, the nearest in reach; on a tie
// the first in the walk), as GroupsOf picks it; nothing for no boss part, no root in the walk, or an own_owner part
// (SH5: the server gives it a player of its own, part_owner, so the native boss sync takes the server's owner of the
// part, not its root's: else game i would run its tentacle as a copy of the root owner's). `names` and `places`
// are the walk's, one per actor.
std::optional<std::size_t> BossPartRoot(std::string_view part, const coop::protocol::Vec3& at,
                                        const std::vector<std::string_view>& names,
                                        const std::vector<coop::protocol::Vec3>& places);
// BossPartRoot for a part of rule `rule` (nothing when rule.own_owner).
std::optional<std::size_t> PartOwnerRoot(const GroupPart& rule, const coop::protocol::Vec3& at,
                                         const std::vector<std::string_view>& names,
                                         const std::vector<coop::protocol::Vec3>& places);
// design-boss-part-targets S4: the root whose owner's game decides a boss part's orders (coop_boss_orders.h): the
// same walk as BossPartRoot, but an own_owner part has one too (its orders are its root's game's, its owner its own).
// Nothing for no boss part or no root in the walk.
std::optional<std::size_t> OrdersRoot(std::string_view part, const coop::protocol::Vec3& at,
                                      const std::vector<std::string_view>& names,
                                      const std::vector<coop::protocol::Vec3>& places);
// S4: a part's place in its root's fixed part-name list (PartRules' order of the names naming `root` as a root, each
// name once), the `to` of component 32 (BossPartOrders). Nothing when `part` is no part of `root`.
std::optional<std::uint8_t> OrdersPartIndex(std::string_view root, std::string_view part);
// S4: a key of a root's part orders that changes with any new order (a new one is sent at once).
std::uint64_t PartOrdersKey(const coop::protocol::BossPartOrders& orders);
// A plain enemy whose copy takes its owner's brain and action verbs as a boss's does (CoopBossNative,
// Boss::plain; fable-g4-enemies): every Enemy_ that is no boss, except the ones each game runs of its own
// (IsOwnPuzzle: the scrub puzzles and shops), an enemy's shot (CoopEnemyShots: made by the shooter's game) and
// the picture book's _Dictionary actors. Never an Npc_ (a guard is handed over on its own reaction, issue 191;
// a townsperson has its own sync), a fish or a world object. Of these, only one with a BSA component is
// published (a part with none follows its root as before).
bool OnBrainPath(std::string_view name);

// enemy-anim-b: an actor whose slot 0 is sent and set by its playing frame
// (AS slot +0x10c, what the game's getter 0x37b5e70 reads): townspeople
// (Npc_), shared animals (Animal_, row 386) and enemies (Enemy_). Slot +0xe8 is not the
// playing frame: enemy copies started each animation 8 to 15 frames in and
// their frame was never corrected (owner's Deku Tree run, 2026-11-14).
// design-boss-copy-smooth-0151 P1: bosses, their parts and mini-bosses (IsBossOrPart) too, for all their slots
// (issue 150's other slots: their own loops, Sync::Plays); LICHII_COOP_BOSS_PLAY_FRAME=0 keeps them on +0xe8.
bool PlaysByFrame(std::string_view name);
// jitter-b / issue 239: a copy whose place the Mover follows each game frame (coop_follow.h) by the
// velocity it came with: townspeople (Npc_) and every enemy (Enemy_: plain, mid-boss, boss and their parts),
// never a picture book _Dictionary actor. Everything else is written where it is, as before.
bool FollowedEachFrame(std::string_view name);

// An actor whose life is never written (the owner's native rule): an enemy or a boss, and any actor whose name
// we do not know (fail safe).
bool NativeOnlyName(std::string_view name);

// How WriteLife hands one life change to the game (pure; WriteLife reads the game for it, then acts).
enum class LifeRoute {
    replay,       // a whole hit for the game's own damage step (Mover::Replay)
    step,         // `amount` into the game's Life step (patch 0007)
    lost,         // nothing: the actor keeps its game's life (native-only)
    write,        // the old direct write (not native-only: a pot, a crate, an animal)
};
struct LifeAsk {
    bool native = false;       // NativeOnlyName, or a test kill (direct)
    bool direct = false;       // past the replay (LifeWrite::direct)
    bool replay_on = false;    // LICHII_COOP_OBJECTS_HIT_REPLAY
    bool has_player = false;   // our Link is known (the replay's attacker)
    std::int32_t hurt = 0;     // LifeWrite::hurt
    std::int32_t life = 0;     // LifeWrite::life (the life to reach)
    std::int32_t old = -1;     // the life read now (-1: unread)
    bool step_seen = false;    // the game's Life step has called us (Hookshot, patch 0007)
    bool has_component = false;
    bool replay_seen = true;   // its damage step saw our last replayed hit (or we never replayed one)
    std::int32_t stale = 0;    // given to the step earlier and never taken (taken back now)
    bool heal = false;         // LifeWrite::heal: a raise to `life` through the Life step
    bool out_of_reach = false; // row 178: our boss is in a move its own game takes no hit in
                               // (CoopBossNative::Table::OutOfReach): another player's hit goes to its Life step
    bool stun = false;         // LifeWrite::stun: a hit with no life, replayed (design-enemy-sync phase 4)
    bool kept = false;         // fix-copy-asleep-hit-doubled-0144: a change kept for its Life step waits (its steps
                               // do not run): a hurt goes there too, merged, never as a new replay
    std::int32_t again = 0;    // LifeWrite::again: this much of `stale` is in `hurt` already
};
struct LifeRouted {
    LifeRoute route = LifeRoute::lost;
    std::int32_t amount = 0;  // for step
    bool tied = false;        // step: the fall our replay was to deal, which its damage step has not taken yet:
                              // given tied to the replay (LifeTable::Give's tied_to), dropped if the replay lands
};
LifeRouted RouteLife(const LifeAsk& a);
// WriteLife: does this change go to the Life step, so a change still waiting there from an earlier give is taken
// back first (and merged by RouteLife)? A hurt goes there only past the replay (direct, no Link, out of reach) or,
// fix-copy-asleep-hit-doubled-0144, while a kept change waits (LifeAsk::kept).
inline bool TakesStaleBack(const LifeAsk& a) {
    return a.step_seen && a.has_component && a.old >= 0 &&
           (a.hurt > 0 || a.life < a.old || (a.heal && a.life > a.old)) &&
           !(a.hurt > 0 && a.replay_on && !a.direct && a.has_player && !a.out_of_reach && !a.kept);
}
// fix-false-lost-lines-0143 (row 990): a change no game step took is lost only when our life (read) differs from
// the one to reach: equal (an actor already dead here, 0 and 0) there was nothing to take. Unread (-1): lost.
inline bool LifeChangeLost(const LifeAsk& a) { return a.old < 0 || a.old != a.life; }

// enemy-late-kill (lane NEXT5b): what becomes of a life change given to the game's Life step (patch 0007) that no
// step took in its wait (CoopObjects' kGivenWaitUs). A Deku Baba runs neither its damage step nor its Life step
// while it sleeps (no Link near in that game), so its copy took nothing while the other player's Link was away.
enum class GivenFate {
    wait,   // not due yet
    gone,   // the actor is off the walk (removed, freed), or another one is there now: taken back, never written
    taken,  // nothing waits any more: its step took it (or a newer give took it back)
    keep,   // an enemy (its life is never written): left for its next Life step, however late (when it wakes)
    write,  // anything else: taken back and its life written (as before)
};
struct GivenAsk {
    bool due = false;             // its wait is over
    bool on_walk = false;         // the actor it was given to is still on the walk (its address listed, its stamp
                                  // the same): off it, the actor was removed and its memory may be another's now
    bool same_component = false;  // the actor there still has the Life component it was given to
    std::int32_t pending = 0;     // LifeTable::Pending for it
    bool native = false;          // NativeOnlyName
};
GivenFate StaleGivenFate(const GivenAsk& a);

// fix-owner-hit-not-taken-0144: a test hook's direct hurt ('test hit', 'test kill' on a living actor) given to the
// game's Life step is watched, test-only: when the game does not step that actor (owner ip28: a hanging Skulltula in
// 'CeilingWait' 17.5 m above its owner's Link) the give waits, silently, and a repeated hit sums into it. The walk
// says once that its Life step has not run, and when it is taken. Log only: nothing given, taken or written here.
struct TestHitEntry {
    std::uint64_t component = 0;
    std::uint64_t address = 0;
    std::array<std::uint64_t, 3> stamp{};  // the actor's (CoopObjects' ActorStamp): another stamp is another actor
    std::uint64_t given_us = 0;            // the first give's time (a hit while it waits keeps it)
    std::int32_t amount = 0;               // LifeTable::Pending for it, as last seen
    bool kill = false;                     // a test kill (else a test hit)
    bool said = false;                     // its 'not run' line was said
};
enum class TestHitSay {
    none,
    not_run,  // its wait (TestHitWatch::kWaitUs) is over and the change still waits: said once per entry
    taken,    // nothing waits any more: its Life step took it (entry dropped)
};
struct TestHitStep {
    bool drop = false;
    TestHitSay say = TestHitSay::none;
};
// here: the actor is still on the walk with the same stamp and the same Life component (else dropped silently).
TestHitStep TestHitFate(const TestHitEntry& e, bool here, std::int32_t pending, std::uint64_t now_us);
class TestHitWatch {
public:
    static constexpr std::uint64_t kWaitUs = 250'000;  // (CoopObjects' kGivenWaitUs)
    struct Said {
        TestHitSay say = TestHitSay::none;
        TestHitEntry entry;
        std::uint64_t waited_us = 0;
    };
    // A direct give was made: one entry per component; a hit while one waits updates its amount (no new line).
    void Given(std::uint64_t component, std::uint64_t address, const std::array<std::uint64_t, 3>& stamp,
               std::uint64_t now_us, std::int32_t pending, bool kill);
    // A direct give refused: nothing of it waits.
    void Forget(std::uint64_t component);
    // One walk. here(entry) -> bool, pending(component) -> int32 (LifeTable::Pending).
    template <class Here, class Pending>
    std::vector<Said> Walk(std::uint64_t now_us, Here&& here, Pending&& pending) {
        std::vector<Said> out;
        std::erase_if(entries_, [&](TestHitEntry& e) {
            const bool is_here = here(static_cast<const TestHitEntry&>(e));
            const std::int32_t p = is_here ? static_cast<std::int32_t>(pending(e.component)) : 0;
            const TestHitStep s = TestHitFate(e, is_here, p, now_us);
            if (is_here && p != 0) {
                e.amount = p;
            }
            if (s.say == TestHitSay::not_run) {
                e.said = true;
            }
            if (s.say != TestHitSay::none) {
                out.push_back({s.say, e, now_us >= e.given_us ? now_us - e.given_us : 0});
            }
            return s.drop;
        });
        return out;
    }
    void Clear() { entries_.clear(); }
    const std::vector<TestHitEntry>& Entries() const { return entries_; }

private:
    std::vector<TestHitEntry> entries_;
};

// Issue 88: the hearts the game draws come from our Link's Life component,
// not from the shared PlayerStatus.MaxLife flag. The max (quarter hearts) to
// write into the component: the flag when another player raised it above
// ours (at most 20 hearts), else nothing. Never lowers it.
inline constexpr std::int32_t kMostLifeQuarters = coop::host::kMostMaxLife;   // (game_items.hpp: one value)
std::optional<std::int32_t> RaisedMaxLife(std::int32_t link_max, std::int32_t flag);
// Row 218 + fix-trial-host-maxlife-0145: the MaxLife the object walk raises our Link to (the `flag` RaisedMaxLife
// takes): our game's PlayerStatus.MaxLife, or the group's maximum as the flag watcher knows it when that is higher
// (a container another player took that our game wrote its lower max back over). Not while a hold lowers it (rows
// 136/137, 181). Not in a Trial of Courage run (`run_local`, CoopRogue::FlagsLocal): flags stay local there, and the
// watcher's group maximum is the story's (56 while the run file has the kit's 12); it is `held_story` instead, for
// the log, and the run keeps its own hearts. No flag read: nothing.
struct WalkMaxLife {
    std::optional<std::int32_t> max;         // what the walk compares with our Link's max
    std::optional<std::int32_t> held_story;  // the group's higher story value a run did not take
};
WalkMaxLife WalkMaxLifeOf(std::optional<std::int32_t> flag, std::optional<std::int32_t> group, bool lowered_hold,
                          bool run_local);
// Rows 136/137: the host loaded an older save and its FLAG_RESET lowered MaxLife while our Link stood in a scene
// (FlagWatcher::reset_lowered). The component keeps the replaced save's max and writes it back, which the max rule
// would send to the whole group. The max (and life, held to it) to write into the component: `lower_to` when it is
// below ours and a real maximum (at least one heart), else nothing. Only while that hold lasts; never otherwise.
struct LoweredLife {
    std::int32_t max = 0;
    std::optional<std::int32_t> life;  // only when ours is above the new max
};
std::optional<LoweredLife> LoweredMaxLife(std::int32_t link_max, std::int32_t link_life,
                                          std::optional<std::int32_t> lower_to);

// One shared actor of a walk, for GroupsOf.
struct GroupInput {
    coop::protocol::ObjectId id;
    std::string_view name;
    coop::protocol::Vec3 position{};
    // design-child-ids-0142 phase 1: a made child's maker, by its slot (ObjectSlot): a part with one follows that
    // maker while it is in the walk, at any distance (the link is the game's own, not a guess by place).
    std::optional<coop::protocol::ObjectId> maker{};  // {}: clang -Wextra lets the older 3-item inits leave it out
};
// A part keeps the root it was linked to while within this many times the
// rule's reach, so one near the edge does not flip between groups.
inline constexpr float kGroupKeep = 1.25f;
// The OBJECT_GROUP entries for one walk, sorted by member: a part with its
// root, a boss with itself and the boss flag, and a part that `linked` (the
// links of the last call, member to root) had linked but whose root is now
// gone or out of reach with itself, once, so it follows nobody. A part never
// linked here gets no entry. Empty when the walk has none.
std::vector<coop::protocol::ObjectGroupEntry> GroupsOf(
    const std::vector<GroupInput>& walk,
    const std::map<coop::protocol::ObjectId, coop::protocol::ObjectId>& linked = {});

// A rolled enemy another game decided, for the spawn director to create here
// by name where the decider's one is. The Mover places and animates it after.
struct EnemyCopy {
    std::uint64_t key = 0;  // unique for this run; the director's key
    std::string name;
    coop::protocol::Vec3 position{};
    bool removed = false;   // the maker's one is gone: delete ours
    // Our copy went by itself while the maker's one lives (a Stalchild's own
    // AI sinks it, issue 124): how often the director makes it again. 0 once
    // our copy was seen dead.
    std::uint8_t remakes = 0;
    // Trial P2 (N4): a run's elite (its made id has Sync::kRogueEliteBit): our copy plays its kind's tell.
    bool elite = false;
    bool prop = false;  // a Trial run's chest or pot (Sync::PropKind): the game's own actor, never made again
    // A336: with `removed`: our maker's own actor took its place. Should that one go, it is made by name again.
    bool replaced = false;
    bool helper = false;  // one of Ganon's (Sync::IsGanonHelper): it has slots of its own
};

// The server repeats OBJECT_OWNER for every shared object about every 10 s.
// Changed() is true only when an object's owner or epoch differs from what
// was seen last, so the log shows changes, not repeats (issue 111).
// Owner, epoch and group (enemy-sync-3, issue 105: a part joining its
// boss's group changes only the group, and is logged too).
class OwnerLog {
public:
    bool Changed(const coop::protocol::ObjectOwner& o) {
        if (last_.size() >= kMax && !last_.contains(o.id)) last_.clear();
        const auto now = std::make_tuple(o.owner, o.epoch, o.group);
        const auto [it, added] = last_.try_emplace(o.id, now);
        if (added) return true;
        if (it->second == now) return false;
        it->second = now;
        return true;
    }
    void Clear() { last_.clear(); }

private:
    static constexpr std::size_t kMax = 4096;
    std::map<coop::protocol::ObjectId, std::tuple<std::uint8_t, std::uint16_t, std::uint32_t>> last_;
};

class Sync {
public:
    static constexpr std::uint64_t kPresentEveryUs = 2'000'000;
    static constexpr std::uint64_t kSampleEveryUs = 50'000;     // 20 a second
    // design-boss-copies-0152: a boss's (or part's) samples, at rest too while another player may see it (P1).
    static constexpr std::uint64_t kBossSampleEveryUs = kSampleEveryUs;
    // (P5: while its bones go too, at their own rate: CoopBossBones::StepUs. The shortest of those:)
    static constexpr std::uint64_t kBossFastestSampleUs = 25'000;
    static constexpr std::uint64_t SampleStepUs(bool boss) { return boss ? kBossSampleEveryUs : kSampleEveryUs; }
    static constexpr std::uint64_t kStillEveryUs = 1'000'000;
    // design-boss-zero-life-lasting-0142: a boss (or boss part) copy takes its owner's life 0 as the owner's death only
    // once the owner's samples said 0 for this long by their own stamps (a phase change or a refill reads 0 a moment).
    // Two 0 samples further apart than kZeroGapUs (a pause, a lost run) restart the wait at the newer one.
    static constexpr std::uint64_t kZeroLastUs = 500'000;
    static constexpr std::uint64_t kZeroGapUs = kStillEveryUs + 250'000;
    static constexpr std::uint64_t kDamageSumUs = 100'000;
    // No healing back after our hit: the DAMAGE leaves 100 ms later, the
    // owner's game may take 400 ms over it, then its sample comes back.
    static constexpr std::uint64_t kHitHoldUs = 1'000'000;
    // After a hurt was written as life, a fall the game still makes for it.
    static constexpr std::uint64_t kHurtLateUs = 1'000'000;
    // design-enemy-sync phase 4: a hit on a copy here (ours, or the owner's replayed): its own AI's reaction asks
    // (refused or put back: the reaction is the owner's) are no wake for this long, so a hit never reads as the copy
    // wanting our Link (the chase rule). Nothing is held back from the owner's animation or look any more (the old
    // kReactHoldUs / HoldForReplayedHit hold, rows 349 and 175, removed).
    static constexpr std::uint64_t kHitNoWakeUs = 700'000;
    // design-enemy-sync phase 4 (step 1, N4): a new hit id of our game's own on a copy whose life did not fall is a
    // stun (a nut, the boomerang, the hookshot). Said to the owner as a DAMAGE of 0 with its hit record once no fall
    // came for it this long (a fall read a walk after its hit id is a hit that took life: summed as usual).
    static constexpr std::uint64_t kZeroHitWaitUs = 100'000;
    static constexpr std::uint64_t kUnreadHitUs = 1'000'000;  // a hit and our bomb's end this near in time are one
    // design-enemy-sync phase 4 (step 3): the owner that got a DAMAGE 0 (a stun on another game's copy) and still
    // owns the enemy this long after, with no hand-over asked of it, replays the hit itself (cooldown, far, busy).
    static constexpr std::uint64_t kStunReplayUs = 300'000;
    // ... a HANDOVER_ASK answered within this long, with no owner news since, is a hand-over still pending (the
    // server waits handover_answer_us = 500 ms for our answer, then the news travels): the new owner's state carries
    // the stun, so we do not replay it (review-0121-b's build note).
    static constexpr std::uint64_t kAskPendingUs = 1'000'000;
    // Issue 150: a boss copy that went into a stun of its own sends a DAMAGE
    // of 0 (the server hands the boss to the stunner) at most this often.
    static constexpr std::uint64_t kStunEveryUs = 2'000'000;
    // fix-boss-stun-0152: how long a stun replayed on our boss is watched for its own stun animation, how long a boss
    // copy is off its owner's place (kOffPlaceM) or animation before it is said, and how often each is said.
    static constexpr std::uint64_t kStunWatchUs = 1'500'000;
    // fix-phantom-ganon-rally-0152: the same for a boss with a ball rally; then his own knock-down is asked.
    // Only for the hit of a ball that player sent back: its return (DAMAGE rally_return, said at the swing) came at most
    // kBallFlightUs before the hit. Any other hit that takes no life (an arrow, a bomb, the sword) puts him down only if
    // his own game does so.
    static constexpr std::uint64_t kRallyStunWatchUs = 600'000;
    static constexpr std::uint64_t kBallFlightUs = 6'000'000;
    static constexpr std::uint64_t kOffSayAfterUs = 1'000'000;
    static constexpr std::uint64_t kOffSayEveryUs = 10'000'000;
    static constexpr float kOffPlaceM = 2.0f;
    // enemy-sync phase 6 (design Changes 2026-12-03 00:30): a boss copy's own stun (row 169: a weak-point hit, read
    // only from that stun's own animation) plays through the gate and is not covered by the owner's animation, its
    // DAMAGE 0 asks the server for the boss. Bound: kBossStunPassUs after that DAMAGE 0 with the boss still a copy
    // here (no hand-over: the owner replays the hit record, ReplayStuns), the owner's animation goes over it again
    // and its own stun is refused, until kStunEveryUs after it (a stun still asked then is said again). Ours: no gate.
    static constexpr std::uint64_t kBossStunPassUs = 500'000;
    static constexpr bool BossStunPasses(std::uint64_t stun_at, std::uint64_t now_us) {
        return stun_at == 0 || now_us < stun_at || now_us - stun_at < kBossStunPassUs ||
               now_us - stun_at >= kStunEveryUs;
    }
    static constexpr std::uint64_t kPlaceStaleUs = 2'000'000;   // another player's place
    static constexpr std::uint64_t kFightUs = 12'000'000;
    static constexpr std::uint64_t kBehindUs = 100'000;       // copies show the owner at least this late
    // Report 37: as late as that owner's puppet (coop_show_delay.h: from its samples' ages), never under kBehindUs.
    // build-sync-enemies-0144 P3: plus that owner's copies' own extra (coop_copy_delay.h: raised while its moving
    // copies are drawn past their newest sample too often).
    // design-boss-copies-0152 P2: the ONE place that says how late an owner's things are shown (place, animation, verbs,
    // orders, look, guard); P6 measures it here. Never for what decides the game: life, the answer to a hit of ours,
    // grabs, hand-overs, death and scene starts are taken as they come.
    static std::uint64_t ShownDelayUs(std::uint8_t owner) {
        // design-sync-all-0152 S1: the owner's one delay; what its copies need is in it (Table::Need).
        if (CoopShowDelay::One()) {
            return CoopShowDelay::Us(owner);
        }
        // P6: measured on what comes from that owner (coop_copy_delay.h Measure); until it is known, as before.
        const std::uint64_t measured = CoopCopyDelay::Table::MeasuredUs(owner);
        return (measured != 0 ? measured : std::max(kBehindUs, CoopShowDelay::Us(owner))) +
               CoopCopyDelay::Table::ExtraUs(owner);
    }
    static std::uint64_t BehindUs(std::uint8_t owner) { return ShownDelayUs(owner); }
    // Row 342 P3: KILL_CREDIT sent for another player's kill (CreditKill). Only while enemy forms are in the build
    // (forms-off-0131: CoopEnemyForms::kBuilt, false for 0.13.0: no form needs it); the unit tests set it.
    bool credit_kills = CoopEnemyForms::kBuilt;
    // design-form-unlock-counts 2b: a shared kill (CoopEnemyFormsUnlock::SharedKill) of our enemy whose last hit was
    // another player's: our own game's count was refused by the count gate (rule 4), so our game credits itself
    // (the enemy's name, folded to its counter: CreditOurCounter -> CoopEnemyFormsUnlock::Credit; the unit tests set
    // their own). None: nothing.
    static void CreditOurCounter(const std::string& enemy);
    std::function<void(const std::string& enemy)> credit_self = CreditOurCounter;
    // fix-kill-credit-sent-once-0153: every KILL_CREDIT is owed until its player's game has it (coop_kill_owed.h): the
    // KILL_OWED to send right after it (none: a player we have no name of). The unit tests set their own ledger's.
    static std::optional<coop::protocol::KillOwed> OweKill(const coop::protocol::KillCredit& credit);
    std::function<std::optional<coop::protocol::KillOwed>(const coop::protocol::KillCredit& credit)> owe_kill = OweKill;
    // A hold that waits for the owner's answer to our hit (kHitHoldUs, kHitNoWakeUs) is set for a LAN; over a
    // slower line the answer is later by the extra delay both ways (report 37: at 300 ms ping it came after the
    // hold, the copy played its old animation again and the hit was sent once more).
    static std::uint64_t AnswerHoldUs(std::uint64_t lan_us, std::uint8_t owner) {
        return lan_us + 2 * (std::max(ShownDelayUs(owner), kBehindUs) - kBehindUs);
    }
    static constexpr std::uint64_t kExtrapolateUs = 150'000;
    static constexpr float kCopyMovingSq = 0.2f * 0.2f;  // P3: a copy moving over 0.2 m/s counts for its owner's delay
    // gohma-drop-copy: a step between two walks faster than this (m/s) is the game putting the actor elsewhere, no speed.
    static constexpr float kPlacedSpeedSq = 100.0f * 100.0f;
    static constexpr std::uint64_t kPoseStaleUs = 2'500'000;  // no sample this long: let it be
    // Row 178 (the Forest playtest): Phantom Ganon fell ~3 km in his owner's game, and our copy followed him
    // there, so the next owner (the hand-over after a down, then 'left') had no boss in the room either. A boss
    // copy (IsBoss: a group's root) is not put where its owner's samples say once that is this far below where
    // we first saw it (CoopBossNative::Table::kFallBelowStart, the owner's fall guard): it keeps its last place
    // in the room until the owner's are back up.
    static constexpr float kBossFallBelowStartM = 40.0f;
    mutable std::uint64_t boss_copies_kept_ = 0;  // (BossCopiesKept: counted where Poses skips one)
    static constexpr std::uint64_t kHurtWaitUs = 400'000;     // then write life directly
    // fix-boss-life-late-parts-0152: a boss copy's life under its owner's for this long, past the answer's hold for a
    // hit of ours: the owner's game did not take that hit, so the copy takes the owner's life back.
    static constexpr std::uint64_t kLowLifeUs = 1'000'000;
    // Protocol 14: how long the owner's samples carry its newest hit (a few samples: one may be lost).
    static constexpr std::uint64_t kHitShowUs = 500'000;
    static constexpr std::uint64_t kHandedUs = 2'000'000;     // a DAMAGE of ours that crossed a hand-over is back by then
    static constexpr std::uint64_t kHitPlaceKeepUs = 200'000;  // a hit's place waits this long for its life drop
    // Issue 133: our newest hit (its game's hit record) waits this long for its life drop (a walk or two), so a
    // copy's blast beside it never takes it for the blast's.
    static constexpr std::uint64_t kOurHitKeepUs = 500'000;
    // Issue 133: a copy's own death animation counts for its leaving our walk this long (LifelessKillHere).
    static constexpr std::uint64_t kOwnDeathKeepUs = 5'000'000;
    // Row 175 (run 20261119-232719): the owner's play handed over before our painting's death was read cut it off
    // ('Pct_Wait' at once, the room logic stalled). Its own death is played again over it this long after.
    static constexpr std::uint64_t kPictureReplayUs = 3'000'000;
    // fix-forest-painting-enemies-0144: a painting killed in another game dies here by its own death (StartPictureDeath):
    // its death animation when none was seen (reports/forest-0118-6.md: 'Pct_Die'), and how long before the delete.
    static constexpr std::string_view kPictureDie = "Pct_Die";
    static constexpr std::uint64_t kPictureDeathGraceUs = 10'000'000;
    static constexpr std::size_t kKeepSamples = 40;  // row 392: > the longest show delay (static_assert in .cpp)
    static constexpr std::uint64_t kLateSampleUs = 2'000'000;  // an OBJECT_SAMPLE this far behind at most is late
    static constexpr std::uint64_t kSceneStaleUs = 5'000'000;  // a player's scene, from its samples
    static constexpr float kClaimDistance = 4.0f;  // a fresh roll this near a copy being made is it
    // A roll this near a lower-numbered player's Link is that player's to make
    // (issue 124). Stalchild rise within about 20 m of the Link they rise for.
    static constexpr float kRollNearM = 40.0f;
    static constexpr std::uint64_t kCreateWaitUs = 3'000'000;  // then a roll near it is ours to delete
    static constexpr std::uint8_t kRemakes = 3;  // EnemyCopy::remakes for a live one
    static constexpr std::uint64_t kLateUs = 3'000'000;  // after the scene's first walk: came later
    // A hatchling first seen this near an egg we own (still on the walk, or
    // gone alive at most kHatchWindowUs before) came out of it.
    static constexpr float kHatchReachM = 3.0f;
    static constexpr std::uint64_t kHatchWindowUs = 2'000'000;
    // How long our own hatchling of a copy egg waits for the owner's.
    static constexpr std::uint64_t kOwnHatchWaitUs = 10'000'000;
    std::uint64_t Hatched() const { return hatched_count_; }

    // Hurt through the game's damage field (LifeWrite::hurt); off: write life.
    void SetHurt(bool on) { hurt_ = on; }
    // design-copy-most-life-0142 P1 (LICHII_COOP_MOST_FOLLOW, on unless =0): off = P0's count only.
    void SetMostFollow(bool on) { most_follow_ = on; }
    // P1's most writes for the walk to make (each once); taken.
    std::vector<MostWrite> TakeMostWrites() { return std::exchange(most_writes_, {}); }
    // Test only (coop_testinput's "stun NAME"): our copy of the boss of that name nearest `near` (another
    // player owns it) tells its owner at the next Tick it is stunned here, as our game's own stun does (a
    // DAMAGE of 0, issue 150's hand-over). False: no such copy (none, or ours).
    bool TestStun(std::string_view name, const std::optional<coop::protocol::Vec3>& near, std::uint8_t self);
    // Test only (coop_testinput's "hit NAME N", given straight to the Life step, so no hit id moves): the next fall
    // of the object at `address` within kTestOwnHitUs is our game's own hit (Seen::own_hit), as a sword's would be.
    void TestOwnHit(std::uint64_t address, std::uint64_t now_us);
    static constexpr std::uint64_t kTestOwnHitUs = 1'000'000;

    // Hookshot with patch 0007 (coop_actor_events.h): the game's own Life
    // step says every hit it deals, so a hit of this game's on a copy is
    // taken from that (GameHit, before the Tick) and no longer guessed from
    // the life read falling. The fall is still read, only to pair it: a hit
    // and its fall may come in either order (the walk and the game's threads
    // do not wait for each other), a fall with a hurt of ours in flight is
    // that hurt, and a fall no step explains within kStepWaitUs counts as a
    // hit as before (LooseDrops says how much: life taken outside the step).
    void SetLifeEvents(bool on) { life_events_ = on; }
    bool LifeEvents() const { return life_events_; }
    void GameHit(std::uint64_t address, std::int32_t amount);
    // fix-boss-held-hit-0144: what a boss copy's own Life step cut of our game's hit to hold the copy at 1
    // (CoopBossNative::HeldLifeStep, CoopActorEvents::HeldCut). No fall ever shows it, so with or without
    // SetLifeEvents it goes to the owner with our DAMAGE, once, when our game's own hit came with it (not a tick, not
    // a sister's shared life); the owner's game judges the whole hit. Waits kStepWaitUs for that hit, then dropped.
    void GameHeld(std::uint64_t address, std::int32_t cut, std::uint64_t now_us);
    // Test only (a test kill on another player's boss copy, given straight to the Life step): as a real killing hit,
    // its fall and the last life its held step keeps are ours.
    void TestHeldKill(std::uint64_t address, std::uint64_t now_us);
    // The life of our hits sent to owners that way.
    std::size_t HeldHits() const { return held_hits_; }
    // Life another game's change takes through the Life step itself (not
    // the game's damage, so no GameHit comes for it): its fall is no hit.
    void Stepped(std::uint64_t address, std::int32_t amount, std::uint64_t now_us);
    // enemy-late-kill: a fall given to a copy's Life step and kept for its next step (GivenFate::keep: the enemy
    // sleeps). Called while it waits: the late window and the step's given part stay open for `amount`, so the
    // fall is no hit of ours when it lands, however late (else it went to the owner as a second hit).
    void KeepGiven(std::uint64_t address, std::int32_t amount, std::uint64_t now_us);
    static constexpr std::uint64_t kStepWaitUs = 300'000;
    static constexpr std::uint64_t kStepGivenUs = 1'000'000;
    std::size_t LooseDrops() const { return loose_drops_; }
    // fix-boss-refill-hits: life of our hits on boss copies below their owner's life that their own Life step cut
    // (an owner's refill not taken here yet) and that went to the owner all the same.
    std::size_t BehindHits() const { return behind_hits_; }
    // Hookshot with patch 0007: the game accepted a delete request for this
    // actor (its own code asked: killed, broken, taken, or our own remove).
    // It is gone at the first walk that misses it, not the second: off the
    // list is no "lifted or changing hands" then. Kept kDeletedKeepUs (a
    // dying actor stays listed a while; the address may be used again later).
    // `by_coop`: asked inside one of the module's own calls (a copy, a remove; CoopActorEvents::kOwn).
    void GameDeleted(std::uint64_t address, std::uint64_t now_us, bool by_coop = false);
    static constexpr std::uint64_t kDeletedKeepUs = 10'000'000;
    // enemy-left-0116 (row 138(6)): an enemy of ours (placed, not a boss or
    // its part, not an egg) that the game itself deleted while no death was
    // read (life 0 or a death animation: a fall into lava or a pit, a burn,
    // its own time running out) is gone from our game for good. Before, only
    // a read death was told: the others' copies lived on and the server handed
    // the enemy to one of them. Now it stays listed (as an egg does) and after
    // kLeftWaitUs an OBJECT_REMOVE `gone` goes out, so the server keeps it
    // nobody's and the copies end too (deleted, no kill counted: a Dead flag
    // the game set comes through the flag sync). Not when the game deleted
    // kDeleteBurst or more actors within kDeleteBurstUs of it: that is the
    // scene going (a load, a warp, the title), not the enemy. Not when the
    // delete may come from our own Link leaving it (review CHANGES r1): its
    // kind's delete input reads our Link (coop_area_deleted.inc, generated
    // from the romfs: Water Temple's Shell Blades and blue Tektites), or our
    // Link was over kLeftNearM from it (an AI's own "far from Link" despawn
    // the logic graphs do not show). Then the copy another player fights lives
    // on and the server hands it over, as before.
    static constexpr float kLeftNearM = 20.0f;
    static constexpr std::uint64_t kLeftWaitUs = 1'000'000;  // (the whole kDeleteBurstUs after it seen)
    static constexpr std::size_t kDeleteBurst = 12;
    static constexpr std::uint64_t kDeleteBurstUs = 1'000'000;
    std::size_t LeftCount() const { return left_.size(); }
    // churn-b: the game's delete requests reach us (Hookshot, patch 0007).
    // Then a placed object that leaves the walk alive with no delete request
    // is not gone: the game takes live actors off its list for a moment and
    // puts them back (townspeople, cuccos, pots, fairies, every ~0.5 s in a
    // big run and in players' 0.11.0 logs, 11 m from Link). Its id stays
    // listed in OBJECT_PRESENT and its owner kept for kAwayKeepUs, so the
    // server does not hand it to another game each time (the owner
    // ping-pong of hundreds of OBJECT_OWNER a minute). Back at the same
    // place it goes on as before; a delete request or the time running out
    // ends it. Without delete events (the emulator) two missed walks still end it.
    void SetDeleteEvents(bool on) { delete_events_ = on; }
    static constexpr std::uint64_t kAwayKeepUs = 2'000'000;
    static constexpr std::uint64_t kStillOursUs = 120'000'000;  // still_ours_
    std::size_t StillOursCount() const { return still_ours_.size(); }
    // enemy-left-0116 (row 138(3), Revirie's log at DC's second Lizalfos
    // pair): an event playing here takes its performers off the list for
    // longer (the Lizalfos' jump-in during FocusOnEnemy_02 went > 2 s, so
    // ours were let go, handed to player 2, and our game then made copies of
    // "player 2's encounter" beside its own). While an event plays here the
    // time does not run out (kAwayKeepUs again from its end), up to
    // kAwayEventMaxUs off the walk.
    static constexpr std::uint64_t kAwayEventMaxUs = 30'000'000;
    std::size_t AwayCount() const { return away_.size(); }
    // sweep-fix-b2 (owner rc0130 log B: Kakariko cuccos, children and the guard changed owner every few seconds, one
    // cucco 29 times): the game takes an actor far from its Link (its far stand-in, 'Wait_ModelOnlyLOD'; state 6 at
    // ~25 m, objects.md "States seen") off the list the walk reads for seconds at a time, alive and at the same
    // address (it comes back there with no delete request). kAwayKeepUs then ran out, its owner was forgotten and
    // the server handed it to the other game, whose own far copy did the same: a hand-over back and forth.
    // The hook reads each away actor's address before Tick (AwayToRead): one our game still holds (same name and
    // placement, not being deleted) is told here (SetAwayHeld) and stays away with its owner and its OBJECT_PRESENT
    // listing for as long as it is held; who should own it is the server's near rule (a player clearly nearer,
    // held 3 s, session.cpp). A delete request (GameDeleted), a read that no longer finds it, or a scene change
    // ends it as before (2 s after the last held read).
    struct AwayRead {
        std::uint64_t address = 0;
        std::string name;
        std::uint64_t id = 0;  // its id's value: the placement hash of a scene-placed actor (a made one: its scene order)
    };
    std::vector<AwayRead> AwayToRead() const;
    // address -> the actor state our game has there (only actors it still holds: AwayToRead's name and hash, alive).
    void SetAwayHeld(std::map<std::uint64_t, std::uint32_t> held) { away_held_ = std::move(held); }

    // Projectiles (coop_projectiles.h): true for a life drop at a place and
    // server time that a projectile copy's blast here may have made. A copy
    // bomb is the game's own bomb, so the owner's real bomb and our copy both
    // hit. Such a drop on a copy is not sent to the owner (its own bomb hits
    // its enemy); on an enemy we own it is kept as credit for kBlastCreditUs,
    // and a DAMAGE that comes for the same bomb takes the credit first. A
    // DAMAGE taken first is kept as debit for the same time; a blast drop
    // after it is written back up by that much.
    using BlastNear = std::function<bool(const coop::protocol::Vec3&, std::uint64_t)>;
    void SetBlastNear(BlastNear near) { blast_near_ = std::move(near); }
    // ai-stuns: another player's shot copy hit near here (CoopProjectiles::TheShotHits). A copy stunned there shows
    // the stun but asks nothing: the thrower's game asks for the enemy.
    void SetShotHitNear(BlastNear near) { shot_hit_near_ = std::move(near); }
    // design-boss-weak-points-0153 phase 2, before Tick: other players' shots that ended as a hit here (each once).
    void SetShotEnds(std::vector<CoopWeakPoint::ShotEnd> ends) { shot_ends_ = std::move(ends); }
    std::size_t ShotsJudged() const { return shots_judged_; }
    // The hit record of a shot kind (tests give their own; the game's: CoopWeakPoint::RecordOf).
    using ShotRecord = std::function<std::optional<CoopHitReplay::Record>(CoopProjectiles::Kind)>;
    void SetShotRecord(ShotRecord of) { shot_record_ = std::move(of); }
    static constexpr std::uint64_t kBlastCreditUs = 2'000'000;
    std::size_t BlastDrops() const { return blast_drops_; }  // drops kept back so far

    // Network thread: OBJECT_OWNER, OBJECT_SAMPLE, HANDOVER_ASK,
    // HANDOVER_STATE, DAMAGE. Others are ignored. Applied on the next Tick.
    void Receive(const coop::protocol::Message& message);

    // Present thread, once per walk. `self` is our player number (1 to kMaxPlayers),
    // `now_us` the server time. A new scene forgets every object.
    void Tick(const std::string& scene, std::uint8_t self, std::uint64_t now_us,
              const std::vector<Seen>& seen, std::vector<coop::protocol::Message>& send,
              std::vector<LifeWrite>& writes);

    // Present thread, before Tick: our own Link's position, when the walk saw
    // it. A breakable that leaves the list within kBreakNearM of it after it
    // was moved (lifted, carried, thrown), or within kBreakReachM unmoved,
    // was broken: a thrown rock, and a crate cut by the sword, are removed
    // with their life never read at 0. One that leaves further away was
    // unloaded.
    void SetPlayer(std::optional<coop::protocol::Vec3> player) { player_ = player; }
    // Whether our player can see or hear a thing at a place (none set: yes). One that cannot be seen is deleted when
    // taken, not ended by its own end.
    void SetInSight(std::function<bool(const coop::protocol::Vec3&)> in_sight) { in_sight_ = std::move(in_sight); }
    // After Tick: the taken obstacles to ask for their own end now (CoopObstacleEnd::Ender::Want), and every one that
    // is ending by itself (the world sync leaves them alone).
    std::vector<CoopObstacleEnd::Ask> EndAsks(std::uint64_t now_us) const;
    // NEXT2-215: of `plays` (Plays' answer), Barinade's arm copies that are to show their owner's Break, with her body.
    std::vector<CoopArmCut::Off> ArmsOff(const std::vector<PlayWish>& plays) const;
    std::set<std::uint64_t> Endings() const;

    // Row 230. Present thread, before Tick: our own Link took a new hit (its Life step, CoopObjects::NoteOurLinkStepHit)
    // whose attacker stood at `from` (the hit record's +0x2a0; its +0x240 word is a handle, not an actor), with these
    // kind words (+0x250..) and `took` quarters. The next Tick shares it when a screamer we own stands at `from`
    // (ScreamerAt) and the hit is its scream (IsScream).
    void NoteOurLinkHit(const coop::protocol::Vec3& from,
                        const std::array<std::uint32_t, coop::protocol::kStrikeKindWords>& kind, std::int32_t took) {
        if (link_hits_.size() < 8) {
            link_hits_.push_back(LinkHit{from, kind, took});
        }
    }
    // Row 230. Present thread, after Tick: the screams of other games' screamers that reach our Link (each once):
    // the hook gives our Link that hit (CoopObjects::HurtOurLinkNative, no life).
    struct LinkStrike {
        std::uint64_t address = 0;  // our copy of the screamer
        coop::protocol::Vec3 from{};  // its place
        coop::protocol::Vec3 at{};    // our Link's
        std::array<std::uint32_t, coop::protocol::kStrikeKindWords> kind{};
    };
    std::vector<LinkStrike> TakeLinkStrikes() { return std::exchange(strikes_, {}); }
    // fix-owner5c-u9: the kind words of the newest real scream seen here (our own screamer's on our Link, or another
    // game's shared one), for a formed player's Foe copy's scream (CoopFormCopiesGame::LearnScreamKind).
    std::optional<std::array<std::uint32_t, coop::protocol::kStrikeKindWords>> ScreamKindSeen() const {
        return scream_kind_;
    }

    // Issue 200 (npc-anim). Present thread, before Tick: whether our Link is
    // in an event (a cutscene or a talk, PlayerReading::event_running). While
    // it is, every townsperson (Npc_, shared) within kEventNpcM of our Link
    // is flagged targeting in OBJECT_PRESENT, so the server gives it to us
    // (or, ours already, keeps it in a fight lock): every other game's copy
    // then plays our NPC's cutscene motion (place, rotation, AS command and
    // frame, the usual copy) instead of its own routine. kEventKeepUs
    // after the event the flag drops and the normal owner rules come back;
    // the copies stay where our NPC was left. No new message.
    //
    // Row 97 (event-copy): not only townspeople. Every shared actor our event
    // is with is claimed the same way, whatever its kind and however far from
    // our Link: one the event binds (Seen::event_member, coop_event_member.h:
    // a scrub whose entrance or talk it is, a shopkeeper, a story event's
    // actor, a mini-game's), and one whose own AI asked for another animation
    // than its owner's while our event runs (NoteTakeover; within kEventNpcM:
    // the event moves it). Its own game runs it for the event: the owner's
    // place, animation and remove are not put on it (EventPartner) and the
    // server hands it to us. Before, only Npc_ within kEventNpcM were, and the
    // 8 m rule (coop_guard.h) covered the rest: a Deku Scrub copy further away
    // was made to sleep by its absent owner every frame and our Link's event
    // that waited on it never ended (Mr. Shorty's 15 min softlock).
    //
    // G1 (coop/host/event_owner.hpp): `ours` false is another player's event that our game
    // plays (a live dungeon event, a shared scene joined, an eye switch's event): its bound
    // actors (member) still act for it here (EventPartner: no owner's motion, changes wait),
    // but none is claimed (no targeting flag: it stays with the player whose event it is, so
    // two games never pull one actor to and fro), and no actor is guessed in (own_ai,
    // townsperson: our Link is not in it).
    // design-copy-giveup-retry-0141 phase 2: the decided_ keys whose copy the spawn director is still making (asking,
    // loading or retrying; the director's key is decided_'s key | kEnemyKey, coop_objects.cpp Creates). A roll near
    // one is not judged ours while it is, past kCreateWaitUs too.
    // `queued`: those of them no create was asked for yet (A336: a late maker's own child need not wait for them).
    void SetBeingMade(std::set<std::uint64_t> keys, std::set<std::uint64_t> queued = {}) {
        being_made_ = std::move(keys);
        queued_ = std::move(queued);
    }
    // design-drop-owner-roll-0142 phase 1: every shared thing of the last walk whose owner is known, for the drop
    // verdict table (CoopDrops::Makers): owned by us, lifeless (no life read, not a boss or part), and told dead by its
    // roller's word (another game's OBJECT_REMOVE dead for it).
    struct DropMaker {
        std::uint64_t address = 0;
        coop::protocol::ObjectId id;
        bool owned = false;
        bool lifeless = false;
        bool died_by_word = false;
        std::string name;  // design-child-ids-0142 P2: the maker kind for the create wrap's child stop
        // design-child-ids-0142 P2: the owner's slot words for this maker's children not yet bound or made here: our
        // copy maker's own fill then passes the create wrap (it is that child: bound by its slot, SlotCallOf).
        std::uint8_t awaited = 0;
    };
    std::vector<DropMaker> DropMakers() const;
    // design-child-ids-0142 phase 1: a made child is named by its maker slot (on by default; the kill switch
    // LICHII_COOP_CHILD_SLOTS=0 turns it off until phase 2 removes the old rules).
    void SetChildSlots(bool on) { child_slots_on_ = on; }
    // A copy maker's own fill of a slot waits this long for the owner's word (bound to it), then is deleted; an
    // announced slot that our game has not filled by then is made by the director by name.
    static constexpr std::uint64_t kSlotWaitUs = 1'500'000;
    // fix-boss-life-late-parts-0152: the same wait for a part our copies' makers were seen not to fill: a copy plays its
    // owner's move BehindUs late, and its own part is made a few frames after that, or not at all.
    static constexpr std::uint64_t kSlotFramesUs = 150'000;
    // A336: how long after a maker is first seen here its own children pass the create wrap although each stands here
    // made by name already (it fills its slots as it starts).
    static constexpr std::uint64_t kLateMakerFillUs = 5'000'000;
    // fix-scene-stuck-partner-0152: the event our game plays asked the game for an actor of its own cast (`name`: at
    // most its first 31 letters, CoopActorEvents::Event). That actor is each game's own while the event runs: never
    // shared, never deleted as a copy boss's minion (Meg's doubles in Dm_ForestTemple_0015).
    void EventCastAsked(const std::string& name, std::uint64_t now_us) {
        event_cast_asked_.emplace_back(name, now_us);  // (often before SetEvent says the event runs)
    }
    static constexpr std::uint64_t kEventCastWaitUs = 10'000'000;  // asked, and no event of ours runs: forgotten
    static constexpr std::uint64_t kEventCastNextUs = 1'000'000;   // asked this short before an event's end: the next one's
    void SetEvent(bool in_event, std::uint64_t now_us = 0, bool ours = true) {
        if (in_event && !in_event_) {
            event_since_ = now_us;
        }
        if (!in_event && in_event_) {
            event_end_ = now_us;  // (Away: kAwayKeepUs from here)
            ForgetEventCast(now_us, kEventCastNextUs);  // (one right after it may have asked for its own already)
        } else if (!in_event) {
            ForgetEventCast(now_us, kEventCastWaitUs);  // (its event never ran here)
        }
        in_event_ = in_event;
        event_ours_ = in_event && ours;
    }
    // fix-527-boss K2: our Link's room index now (-1: not known), on Sync's clock (server_now_us). A change is
    // stamped only when the old and the new index are both known and differ; unknown = no change, as before.
    void SetOurRoom(int room, std::uint64_t now_us) {
        if (room >= 0 && our_room_ >= 0 && room != our_room_) {
            room_changes_.push_back(now_us);
            if (room_changes_.size() > kRoomChangesKept) {
                room_changes_.erase(room_changes_.begin());
            }
        }
        our_room_ = room;
    }
    // fix-527-boss K2: our game's own delete at `deleted_at` came with an event in our game (any event it plays,
    // in [deleted_at - kLeftEventBeforeUs, deleted_at + kDeleteBurstUs]) or a change of our room (within
    // kDeleteBurstUs either side): the door / room change / event deleted it, it did not leave for good.
    static constexpr std::uint64_t kLeftEventBeforeUs = 2'000'000;
    bool DeletedAtOurChange(std::uint64_t deleted_at) const;
    // fix-527-boss phase 1: the cumulative counts (PublishEntryCounts gives them to other threads).
    const EntryCounts& Entries() const { return entry_counts_; }
    // A copy our event claimed (within kEventKeepUs of the last Tick that
    // flagged it): the owner's routine is not put on it while the hand-over
    // runs, as the 8 m event rule (coop_guard.h) does nearer. Row 138(8):
    // also a copy our Link is in the area of (AreaClaim).
    bool EventPartner(std::uint64_t address, std::uint64_t now_us) const;
    // S2 (event-owner-0116, issue 144): a copy whose owner's own event binds it
    // (object_state::in_event in the owner's samples, within kEventKeepUs) and that has a game
    // logic of its own (an Enemy_: room B's and room F's Deku Scrubs; the Scrub Brothers and
    // the Business Scrubs are each game's own already, IsOwnPuzzle). Our copy
    // keeps that logic (EventPartner: the owner's motion, animation and remove are not put on
    // it) and is not claimed away from the owner (no wake on it); the event's result reaches us
    // by its flags (coop_scrub_talk.h, coop_scrub_sale.h), as in the owner's game. Before, the
    // owner's talk motion was put on our copy every frame: our own beaten scrub never hopped
    // or talked, and a talk of ours on it waited forever. Townspeople still play the owner's
    // cutscene motion (issue 200); bosses and fish keep their own rules.
    bool OwnerEventHolds(std::uint64_t address, std::uint64_t now_us) const;
    // Row 138(8) (coop_sensor_claim.h): a shared actor whose own sensor input
    // says our Link is in its area (Seen::sensor_in_area; Jabu-Jabu's mouth)
    // is claimed like an event's partner, without an event: flagged targeting
    // (the server hands a copy to us after its chase hold; ours it holds as a
    // fight, so with two players in the area the owner keeps it), and the
    // owner's place, animation and remove are not put on our copy. The claim
    // drops kSensorKeepUs after the input reads 0 (our Link left).
    bool AreaClaim(std::uint64_t address, std::uint64_t now_us) const;
    // How many actors our Link's area claims now (for the log).
    std::size_t AreaClaims(std::uint64_t now_us) const;
    static constexpr std::uint64_t kSensorKeepUs = 1'000'000;
    // Row 711 (rca-npc-no-talk-guest-0142): a townsperson (Npc_, not a guard) within kTalkClaimM of our Link is
    // claimed as an area claim is: flagged targeting (the server hands another player's copy to us; ours it holds
    // as a fight while we stay, so two players at it never pull it to and fro), and the owner's place, animation
    // and remove are not put on our copy meanwhile (EventPartner), so our game's own AI runs it for our Link.
    // Before, a copy kept its owner's animation (the Mover's alias) while its own AI sat in a node of its own
    // (the Goron's threat reaction to the other player's real-Player copy, G:11120 'Notice'/'GuardHitWait') or
    // ran its near-player event for that copy (G:8490 _D_N): its attention sender stayed off and our Link got no
    // Talk prompt; the event claim (the hand-over) only came once a talk had begun, and the near rule never did
    // (it wants us 10 m nearer than the owner). Not while its owner's event binds it (the owner talks to it).
    // kTalkClaimM: the talk fan's 2 m (NpcStandard_*_Talk AreaFan) from our Link plus a big NPC's body.
    static constexpr float kTalkClaimM = 3.0f;
    static constexpr std::uint64_t kTalkKeepUs = 1'000'000;
    bool TalkClaim(std::uint64_t address, std::uint64_t now_us) const;
    // Each talk claim on another player's copy, once as it starts (the log's 'npc-talk' line: what the copy's own
    // AI asked and what it showed, to tell the two causes of row 711 apart in the next player's log).
    struct TalkNote {
        std::uint64_t address = 0;
        std::string name;
        std::uint8_t owner = 0;
        float metres = 0.0f;
        std::string own;    // our copy's slot: its own AI's ask (the Mover's alias keeps that name)
        std::string shown;  // the owner's animation, played on it until now
    };
    std::vector<TalkNote> TakeTalkNotes() { return std::exchange(talk_notes_, {}); }
    // Who owns the object at `address` (0: not known, or not on our list).
    std::uint8_t OwnerAt(std::uint64_t address) const;
    // How many actors our event flags now (for the log).
    std::size_t EventPartners(std::uint64_t now_us) const;
    // How many of them the server has handed to us already (for the log:
    // the claim is a wish, this is the hand-over).
    std::size_t EventPartnersOurs(std::uint64_t now_us) const;
    // Why an actor is our event's partner (for the log).
    enum class PartnerWhy : std::uint8_t { none, member, own_ai, townsperson };
    struct Partner {
        std::uint64_t address = 0;
        std::string name;
        std::uint8_t owner = 0;
        PartnerWhy why = PartnerWhy::none;
        float metres = -1.0f;  // from our Link; -1 when not known
    };
    // Every actor our event claims now, with why (the log names them).
    std::vector<Partner> EventPartnerList(std::uint64_t now_us) const;
    static constexpr float kEventNpcM = 30.0f;
    static constexpr std::uint64_t kEventKeepUs = 2'000'000;

    // Issue 151. Present thread, before Tick: where our own cast lures are
    // (CoopProjectiles::TheLures). Each Tick sends FISH_LURE (fishing-3):
    // every fish in the walk with how near our nearest lure is (within
    // kLureReachM), hooked when we own it and it is within kLureHookM, drawn
    // when we own it and it comes at our lure at kLureSpeed or more, or when
    // it is a copy whose own AI swims it at our lure (kLureStepM or more a
    // frame, or held within kLureHookM) for kChaseHoldUs. The server gives the
    // fish to the nearest lure's game, so that game runs the approach, the
    // bite and the fight; a fish is never flagged targeting or fighting (a
    // fight lock would hold it in the wrong game). A fish we own that leaves
    // the walk within kCatchNearM of our Link was caught here (landed, in
    // Link's hands): OBJECT_REMOVE dead, and every other game deletes its copy
    // at once.
    void SetLures(std::vector<coop::protocol::Vec3> lures) { lures_ = std::move(lures); }
    static constexpr float kLureReachM = 6.0f;
    static constexpr float kLureStepM = 0.005f;
    static constexpr float kLureHookM = 1.0f;
    static constexpr float kLureSpeed = 0.2f;  // metres a second
    // fishing-3: FISH_LURE (the server gives each fish to the game whose lure
    // is nearest). Sent on a change at most this often (a change of hooked or
    // drawn at once), and with every presence. Distances in kFishStepCm steps.
    static constexpr std::uint64_t kFishEveryUs = 250'000;
    static constexpr std::uint32_t kFishStepCm = 25;
    static constexpr std::uint64_t kFishRepeatUs = 1'000'000;
    static constexpr float kCatchNearM = 3.0f;
    static constexpr float kBreakNearM = 8.0f;
    static constexpr float kBreakReachM = 3.0f;  // unmoved: within sword reach
    static constexpr int kMissedWalks = 2;
    static constexpr float kPropOpenReachM = 3.0f;  // a Link opening a Trial run's chest stands this near (Creates)

    // Present thread, every frame, before the Mover puts the copies back
    // (issue 101): `put` is where the Mover put the actor at `address` last
    // frame, `now` where the game's own frame left it. An enemy copy we do
    // not own whose own AI pulls it towards our Link (kChaseStepM or more a
    // frame, within kChaseReachM) with no gap over kChaseGapUs for
    // kChaseHoldUs is chasing us: OBJECT_PRESENT then flags it targeting for
    // kChaseKeepUs, and the server gives it to us. An enemy we own that comes
    // towards our Link at kChaseSpeed or more is flagged the same way, which
    // the server takes as a fight, so it stays ours; so is one attacking (its
    // game's Attack attribute) within wake_m of our Link, for kChaseKeepUs
    // after each such walk, which a rooted enemy biting our Link (a Deku
    // Baba) needs, as it never moves (fix-owner-bounce-0144). Not while its
    // Target slot 0 names another player's body here (Seen::aims_at_other,
    // fix-owner-bounce-guard-0144): that attack is no fight of ours, and the
    // chase rule must hand it to that player (docs/objects.md, issue 150).
    // A life write this Sync asked for earlier, made in the game only now (it waited
    // while our Link was in an event, coop_guard.h, issue 144). The drop to `life` that the
    // next walks see is that write landing, not a hit of our Link's: not sent as DAMAGE.
    void Written(std::uint64_t address, std::int32_t life, std::uint64_t now_us);
    void NoteDrift(std::uint64_t address, const coop::protocol::Vec3& put,
                   const coop::protocol::Vec3& now, std::uint64_t now_us);
    static constexpr float kChaseReachM = 40.0f;
    static constexpr float kChaseStepM = 0.02f;
    static constexpr float kChaseSpeed = 1.0f;  // metres a second
    static constexpr std::uint64_t kChaseHoldUs = 1'000'000;
    static constexpr std::uint64_t kChaseGapUs = 400'000;
    static constexpr std::uint64_t kChaseKeepUs = 2'000'000;
    // fix-owner-bounce-guard-0144: its "attacks player n's body" line at most this often per enemy.
    static constexpr std::uint64_t kAimOtherSayUs = 10'000'000;

    // Issue 132: an enemy that does not move to fight (a Deku Baba rising
    // out of the ground, a big Skulltula dropping) shows no drift. Its copy
    // still wants to act: within kWakeM of our Link, its own AI plays another
    // animation than the owner's latest. Seen so in walks with no gap over
    // kChaseGapUs for kChaseHoldUs, it is flagged targeting like a chase, and
    // the server gives it to us. An enemy we own within kWakeM of our Link
    // that plays another animation than the one it rested in when first seen
    // is flagged too (a fight to the server), so it stays with the game whose
    // Link woke it. Off with SetWake(false) (LICHII_COOP_OBJECTS_WAKE=0).
    void SetWake(bool on) { wake_ = on; }
    // The boss actors our game is not ready to own (its intro not played
    // here): listed with object_presence::unready, so the server keeps them
    // with a game whose boss is fighting.
    void SetUnready(std::vector<std::string> names) { unready_ = std::move(names); }
    // fix-ganondorf-intro-owner-0153: the copies (actors) that run our own event now (Table::CopiesInOwnEvent). A boss
    // or mid-boss of them is listed unready too, whatever its scene: its body is our event's, not the fight's. Not a
    // boss's part (it follows its root, or has a player of its own), not the mirror Dark Link (each game's own).
    void SetUnreadyActors(std::vector<std::uint64_t> actors) { unready_actors_ = std::move(actors); }
    // fix-gohma-one-starter-0152: the boss actors whose door cutscene our game started and runs now. One of them that
    // is another player's and still in its wait before the fight there (or not heard yet) is flagged targeting: the
    // server's row 303 rule gives her to us after 0.5 s, so the game that starts her cutscene owns her to its end.
    void SetStarter(std::vector<std::string> names) { starter_ = std::move(names); }
    static constexpr std::uint64_t kStarterRefusedUs = 3'000'000;  // claimed this long and not ours: said once
    // design-deku-scrubs-231-0144: whether our Link is in the Scrub Brothers' fight (CoopScrubs::Ready, from the
    // game's DekuScrubBrothers_IsBattle). Every brother (IsScrubBrother) is flagged battle_manager, and unready while
    // this is false, so the group's owner is a game whose Link fights them. Not SetUnready: the boss code sets that.
    void SetScrubsReady(bool ready) { scrubs_ready_ = ready; }
    // fix-ganon-intro-guest-black-0152: whether a living Ganon is in our game. While not, his helpers are listed unready:
    // the server gives them to a game that is in his fight.
    void SetGanonHere(bool here) { ganon_here_ = here; }
    // fix-ganon-tail-arm-phase-0153 (coop_ganon_parts.h): the parts of our copy of Ganon's second half that broke here and
    // not in his owner's game, as this walk read them: said to his owner, again every kPartAgainUs while it is so.
    void SetBrokenParts(std::uint64_t address, std::uint32_t parts);
    // ... another player's of ours, taken once; and, when our game's part was broken for it: that hit replayed here now.
    struct PartIn {
        std::uint64_t address = 0;
        std::uint32_t part = 0;
        std::uint8_t player = 0;
        CoopGanonParts::Cut cut{};  // raid: no break, a hit on that arm (loss > 0)
    };
    // Raid: what our own player's hits took off an arm of our copy, said to his owner at the next walk.
    void AddArmCut(std::uint64_t address, const CoopGanonParts::Cut& cut);
    std::vector<PartIn> TakePartsIn() { return std::exchange(parts_in_, {}); }
    void ReplayPart(const PartIn& in, std::uint64_t now_us);
    static constexpr std::uint64_t kPartAgainUs = 1'000'000;
    // Their hits reach every game's manager as a WORLD_HIT (coop_scrubs; off with LICHII_COOP_SCRUBS=0). Then another
    // game's stun (DAMAGE 0) on our brother is not replayed here: that hit was given to our manager already, and a
    // replay would count it twice (a wrong order for the manager).
    void SetScrubHitsShared(bool on) { scrub_hits_shared_ = on; }
    // design-deku-scrubs-231-0144: our game's own new hit (Seen::own_hit) on the object at `address` within
    // `window_us` before `now_us`. Read only.
    bool OwnHitWithin(std::uint64_t address, std::uint64_t now_us, std::uint64_t window_us) const;
    // fix-shield-nut-r2-0152: the same for a hit our Link, his shot or a ball he sent back made (Seen::hit_ours).
    bool OursHitWithin(std::uint64_t address, std::uint64_t now_us, std::uint64_t window_us) const;
    // Boss turns: our game reads its bosses' attacks and takes turns (LICHII_COOP_BOSS_TURNS on): every boss
    // or part is listed with object_presence::takes_turns.
    void SetTakesTurns(bool on) { takes_turns_ = on; }
    // design-boss-owner-model-0144 P1c (LICHII_COOP_BOSS_TAKEOVER_WATCH): a boss handed to us is put at its old
    // owner's last place (the HANDOVER_STATE's) before its AI's first frame as ours (TakeTakeoverPlaces). Off: it goes
    // on from where its copy was drawn (as before).
    void SetTakeoverPlace(bool on) { takeover_place_ = on; }
    // The old owners' last places of bosses that are ours now, each given once (coop_objects Place writes them as it
    // writes a copy's pose); one not ours within kHandedUs is dropped.
    void TakeTakeoverPlaces(std::uint64_t now_us, std::vector<PoseWrite>& out);
    // The farthest our copy may be drawn from its old owner's last place for the put: farther, the place is no
    // copy delay behind (another floor, a warp) and it is left where it stands (noted).
    static constexpr float kTakeoverPlaceMaxM = 8.0f;
    static constexpr float kTakeoverPlaceMinM = 0.05f;
    static constexpr std::size_t kGuardKeep = 16;  // design-boss-owner-model-0144 P2: an owner's guard changes kept
    // design-150-darklink-mirror-0141 (Table::SetMirror): the mirror boss (Dark Link) takes no turns and its copy's
    // stun is said to nobody (no DAMAGE 0 hand-over): every game fights its own, only its life is judged by one.
    void SetMirrorBoss(bool on) { mirror_boss_ = on; }
    // Row 222 option A (coop_boss_orders.h): this game shares its battle managers' orders. Then it does not flag a
    // manager object_presence::battle_manager (option C's server rule, for a game without the orders wrap).
    void SetSharesOrders(bool on) { shares_orders_ = on; }
    // The boss actors whose death has begun (the boss glue; player report #105). A hit such a boss's game did
    // not take (its owner's killing hit, refused outside Gohma's weak point) is given to its Life step as its
    // life after the wait, as for any other enemy: its death plays out here (CoopBossNative lets it die).
    // `told`: those of them whose owner's game said the death itself (its BOSS_SCENE outro_start) while our copy still
    // lives: they get their last life at once, not only when the owner's samples stayed at 0 (boss-guest-kill-end).
    void SetDying(std::vector<std::string> names, std::vector<std::string> told = {}) {
        dying_ = std::move(names);
        dying_told_ = std::move(told);
    }
    // Dying copy bosses whose owner said dead, given their remaining life once (review-boss-0114).
    unsigned DyingFinished() const { return dying_finished_; }
    static constexpr float kWakeM = 10.0f;
    // Design enemy-sync phase 3 (a resting enemy goes to the player it wakes for; replaces B2's owner_rests and
    // report 109's own wake): the owner's plain enemy rests, its rest animation (RestPlay) for kOwnerRestUs or more,
    // or its LOD stand-in (IsLodAnimation: its Link is far) at once. A copy of it whose own AI asks to act (its own
    // play put back or seen, its own brain's want) is flagged targeting AT ONCE, wherever our Link stands (no kWakeM,
    // no ChaseStep hold): the server hands it over in ~500 ms (Session::chased_by, no distance test), and in our
    // game its AI runs natively. Under an owner that does not rest the chase rule below holds (kWakeM, ChaseStep).
    static constexpr std::uint64_t kOwnerRestUs = 3'000'000;
    // Issue 157: the Mover puts the owner's animation back on the very next
    // game frame, so a copy whose AI asks for its wake animation once (a
    // Peahat rising out of the ground) is rarely seen in it by the walk.
    // The Mover tells each such put-back (NoteTakeover, present thread); the
    // copy then counts as playing its own animation for kWakeLatchUs.
    // `name` is what the copy's own AI played (a guard is taken only for an
    // IsGuardReaction one).
    // Row 167: an enemy copy's own play of the animation it rested in
    // (rest_animation) is never a wake: its AI is dormant under an owner's
    // enemy that moved on (an Armos 'Wait', a Deku Baba's buried 'Wait').
    // Neither a put-back of it nor a walk that sees it starts a chase.
    void NoteTakeover(std::uint64_t address, std::uint64_t now_us, std::string_view name = {});
    // fix-plant-stays-hidden-0152: the animation an enemy rested in when first seen; empty: not known, or no enemy.
    std::string RestAnimationOf(std::uint64_t address) const;
    // Whether a copy that became ours gets the play its own AI asked for (`own`, put back meanwhile) once more: never
    // its rest. A Deku Baba copy's AI asked its buried 'Wait' while the owner's rose; handed over in the middle of the
    // rise, that 'Wait' put it back into the ground and its AI waited there for the end of the rise.
    static bool GivesOwnPlayBack(std::string_view own, std::string_view rest);
    // Whether what a copy's slot 0 plays (`slot`) under the owner's `owner` was asked by the copy's own AI: not when it
    // is the owner's animation it showed until now (`shown`, empty: none yet), which the owner just moved on from.
    static bool IsOwnAsk(std::string_view slot, std::string_view owner, std::string_view shown);
    // Row 175: the Mover did not put the owner's animation over this copy's own death in slot 0
    // (CoversOwnReaction): the same marks as a walk that sees it (own_death_at, a painting's death here), at once.
    void NoteOwnDeath(std::uint64_t address, std::uint64_t now_us, std::string_view name);
    // Issue 101 on the enemies' brain path (CoopBossNative::Table::TakeOwnWants): a plain enemy copy whose own
    // brain asked for another phase than its owner's (skipped: the copy plays the owner's, so neither its
    // animation nor a pull towards our Link shows it). Near our Link (kWakeM) it chases us as a put-back one
    // does (kWakeLatchUs): OBJECT_PRESENT flags it targeting and the server hands it over, never while its
    // owner's game fights it (in_fight, the owner's Link nearer). Present thread.
    void NoteOwnBrainWant(std::uint64_t address, std::uint64_t now_us);
    // fix-gohma-start-0144 (CoopBossNative::Table::TakeOwnFinds): a boss copy whose own AI asked to leave what its
    // owner plays. Read only while the owner's boss waits on its ceiling for its Link (WaitsOnCeilingForLink): our
    // game's Link found her (Gohma's look-up, from anywhere in the room, not only under her), so the copy is flagged
    // targeting for kCeilingFindKeepUs and the server gives her to us (row 303, chased_by): our game's AI plays her
    // find and intro and every other game's copy follows it.
    void NoteOwnFind(std::uint64_t address, std::uint64_t now_us);
    static constexpr std::uint64_t kCeilingFindKeepUs = 3'000'000;
    // fix-gohma-second-in-0152: an event of our game walks our copy of a boss out of its owner's wait ('Walk_Start').
    // Until it is back in that wait nothing it does is a find of our Link or a claim (NoteOwnFind, the chase rules), at
    // most this long after the event, so a copy that never gets back cannot keep our player from starting her.
    static constexpr std::uint64_t kEventLeftoverUs = 10'000'000;
    // Every boss copy another player owns, by address: the animation of its owner's last own sample.
    std::vector<std::pair<std::uint64_t, std::string>> BossOwnerAnimations() const;
    static constexpr std::uint64_t kWakeLatchUs = 1'200'000;
    // Present thread (row 169): the boss copies read in a stun of their own this walk (their own game's stun
    // animation, the owner's last one not a stun: the reading that asks the hand-over, issue 150), every walk while
    // it plays. The glue gives each to CoopBossNative::Table::NoteOwnHit (stun): no own time (design-enemy-sync
    // phase 6), only the hit's step, so the asks its AI made since are made late if the boss becomes ours.
    std::vector<std::uint64_t> TakeOwnStuns() { return std::exchange(own_stuns_, {}); }
    // The owner side flags a woken enemy only this long after it left its
    // rest animation, so an enemy that patrols or flies near its owner's
    // Link is not held in a fight for good (that would stop the chase rule).
    static constexpr std::uint64_t kWakeOwnUs = 4'000'000;
    // Issue 191: a guard sees further than an enemy wakes; its reaction to
    // our Link (IsGuardReaction) counts within this, the patrol never does.
    static constexpr float kGuardWakeM = 25.0f;
    // A copy's kill counts for a resend this long after our hit took it to 0.
    static constexpr std::uint64_t kKilledKeepUs = 5'000'000;

    // Issue 133. Hits on an enemy whose owner is not known yet are kept this
    // long and sent once it is (another game's), dropped if it is ours.
    static constexpr std::uint64_t kHitKeepUs = 2'000'000;
    // A copy we killed here that the owner's samples still show alive after
    // kHitHoldUs: the DAMAGE is sent again for the life the owner shows, at
    // most this many times, and the copy is not healed back.
    static constexpr int kResendMax = 2;
    // fix-lost-kill-split-0143: after the resends our copy's death goes to the server for everyone (a kill claim,
    // Session kill_claim_us). Still shown alive by its owner this long after it: a split, counted (SplitKills).
    static constexpr std::uint64_t kClaimWaitUs = 2'000'000;
    // fix-lost-kill-split-0143: a DAMAGE for an enemy of ours not on our walk (it unloaded, our Link left the room
    // at the hit) is kept this long and applied if it comes back while still ours; at most kLateDamageMax kept.
    static constexpr std::uint64_t kLateDamageKeepUs = 2'000'000;
    static constexpr std::size_t kLateDamageMax = 32;
    // A copy whose owner said it died (OBJECT_REMOVE, reason dead) and that
    // is still on our walk this long after is deleted with the game's delete
    // request (its own death, if the life we wrote started one, is done).
    static constexpr std::uint64_t kDeadGraceUs = 3'000'000;
    // Rows 257/258: a boss part its boss still holds this long past kDeadGraceUs is said once (a leftover: its own
    // death never ended it).
    static constexpr std::uint64_t kHeldSayUs = 10'000'000;
    // Present thread, every frame: where each copy we do not own should be.
    void Poses(std::uint64_t now_us, std::vector<PoseWrite>& out, bool draws = true) const;

    // Present thread: for each copy we do not own, the owner's latest
    // animation and its frame (the mover compares it with the copy's own).
    void Plays(std::uint64_t now_us, std::vector<PlayWish>& out) const;

    // Row 344, present thread, every frame: each enemy the walk knows, with the stun look its owner's game draws
    // now (shown as late as its pose: BehindUs) when it is a copy of another player's with a fresh sample (0
    // when that sample has none), else nullopt (ours, no owner, stale). For CoopColors::StunLooks::Show.
    struct LookWant {
        std::uint64_t address = 0;
        std::optional<coop::protocol::ObjectLook> look;
    };
    void Looks(std::uint64_t now_us, std::vector<LookWant>& out) const;

    // design-boss-owner-model-0144 P2, present thread, every frame: each boss and part the walk knows and whether its
    // copy is held unhittable now: its owner's guard (component 38) as late as its pose is shown (BehindUs); ours,
    // nobody's or none heard: false (CoopBossGuard lets go of what it held).
    struct GuardWant {
        std::uint64_t address = 0;
        bool closed = false;
    };
    void Guards(std::uint64_t now_us, std::vector<GuardWant>& out) const;

    // design-enemy-status-looks P1, present thread, every frame: each enemy the walk knows, with whose its shown
    // condition is: from 0 (owner): a copy of another player's with a fresh sample, status = that sample's (shown as
    // late as its pose, BehindUs; none: no condition); 1 (ours): ours or nobody's; 2 (stale): another player's with no
    // fresh sample. For CoopStatus::StatusLooks::Show.
    struct StatusWant {
        std::uint64_t address = 0;
        std::uint8_t from = 1;
        std::optional<coop::protocol::StatusLook> status;
        std::string name;
    };
    void Statuses(std::uint64_t now_us, std::vector<StatusWant>& out) const;
    // The copies wearing a condition this game started (CoopStatus::StatusLooks::Worn), each game frame: a life drop on
    // one with no new hit record of ours is the condition's tick (BurnContinuousDamage, FrozenDamage), not a hit: not
    // sent, and its life comes back to its owner's with the samples. StatusTicks counts the life kept back so.
    void SetStatusWorn(const std::vector<std::uint64_t>& worn);
    std::size_t StatusTicks() const { return status_ticks_; }

    // Present thread: a chest's open idle from Plays was not sent this frame
    // (CoopGuard holds plays near our Link in an event). Its show-open clock
    // starts again, so a long event never turns it into a remove (review of
    // chest-sync-2). Other addresses are ignored.
    void ChestPlayHeld(std::uint64_t address, std::uint64_t now_us);
    // How many chests shown open here our Link then opened again (their
    // content may count twice), this session.
    unsigned ChestsOpenedTwice() const { return chests_opened_twice_; }

    // Present thread: the enemy copies that became ours since the last ask
    // (OBJECT_OWNER moved them to us from another player), by address.
    std::vector<std::uint64_t> TakeOursNow() { return std::exchange(ours_now_, {}); }
    // scrub-owner-change-0152: of those, the ones whose body stood still when they became ours. Our own AI may have
    // left its controller a speed to walk at while the owner's places held the body: Mover::LeftoverCall clears it.
    // One that moves is not listed: its walk, leap or fall goes on.
    std::vector<std::uint64_t> TakeOursStanding() { return std::exchange(ours_standing_, {}); }
    // The session ended with our game still in its scene (no OBJECT_OWNER comes): every enemy and guard copy is our own
    // AI's now, so the standing ones are listed the same way. Called before Reset, which forgets the owners.
    void ListStandingCopies();

    // The loaded actors to delete: pickups another game took, and rolled
    // enemies this game made while another one decides the scene's rolls.
    std::vector<std::uint64_t> Removes() const;
    // fix-morpha-stands-after-leave-0152: those of Removes that are our own maker's (SleepsInItsHolder) and not dead: put
    // back to sleep as the game does it, not deleted, so that their maker can wake them again.
    std::vector<std::uint64_t> HolderSleeps() const;
    // Present thread, before Tick: the enemy copies the director made (key
    // to actor), so a fresh one on the list gets the decided id.
    void Bind(const std::map<std::uint64_t, std::uint64_t>& live);
    // Present thread, after Tick: the decided enemies to create here (and the
    // ones to delete again).
    std::vector<EnemyCopy> Creates() const;
    // The player who rolls enemies in our scene (0 before the first Tick).
    std::uint8_t Decider() const { return decider_; }
    std::size_t Refused() const { return refused_count_; }

    // Any thread: the flag watcher wrote this placement key 0 to 1 for another
    // player (a chest opened, a pickup taken elsewhere; FlagWatcher::
    // take_written_for_others). The actors with that hash loaded in the next
    // two Ticks are removed here, unless our Link is within kTakeNearM; ones loaded after it are left alone, since the
    // game made them knowing the key (a chest shows open). Forgotten at a
    // scene change (docs/items.md, "Chests").
    void Take(std::uint64_t hash);
    // Present thread (Tick): a Gold Skulltula placement whose token is taken
    // (from Take, also for its twin key). Its copies go and none is made again;
    // our own one leaving is its death for everyone (skulltula-0118).
    void GoldTaken(std::uint64_t placement);
    bool IsGoldTaken(std::uint64_t placement) const { return gold_taken_.contains(placement); }
    // Present thread: a placement key taken in this scene. Collect asks this
    // for actors that are not shared, to report them too.
    bool Taken(std::uint64_t hash) const { return taken_.contains(hash); }

    // Present thread, each tick before Tick: the server's time in the WELCOME that gave us our player number. Our made
    // ids' numbers go on from it (never back), so none is one an earlier game of that player number used: the server may
    // still have that game's enemies, in any scene, and refuses an id it has (fix-made-id-restart-clash-0153).
    static constexpr int kMadeUnitShift = 15;  // one number per 32.768 ms: far more than the spawn guard lets a game share
    static constexpr std::uint64_t kMadeBaseMost = std::uint64_t{1} << 31;  // numbers stay under 2^32 (kRogueEliteBit)
    void SetMadeBase(std::uint64_t welcome_server_us);

    // Present thread: not connected or the game went away. Forgets everything.
    void Reset();
    // Present thread, just before the Reset of a session's end (we left, the server dropped, the host's game
    // crashed): no owner judges our boss copies any more, and their own Life step lets them die again
    // (CoopBossNative Publish({})). A copy held at life 1 by HeldLifeStep (or lower by its own hits the owner
    // refused) would die of the next hit: each live boss copy takes its owner's last life from the owner's samples,
    // through its own Life step (the hand-over's rule, TakeOwnerLife), so the fight goes on in our game where it
    // was. No new network data. A copy whose owner said it died, or with no owner's life heard, is left alone.
    void KeepBossLives(std::uint8_t self, std::vector<LifeWrite>& writes);

    // Network thread, on a reconnect: the server's epochs may start again
    // at 0, so the owners we know of placed objects are forgotten at the
    // next Tick (issue 133). The server sends each owner again.
    // OBJECT_OWNERs of the old connection not yet applied go too, so none
    // lands after the forget with its old, higher epoch.
    void ForgetOwners() {
        std::lock_guard lock(inbox_mutex_);
        forget_owners_ = true;
        std::erase_if(inbox_, [](const coop::protocol::Message& m) {
            return std::holds_alternative<coop::protocol::ObjectOwner>(m);
        });
    }

    // For tests and logs.
    std::size_t Count() const { return objects_.size(); }
    // fix-528 phase 1: the first room-table boss (InBossRoomTable) on our walk now, and whether it is dead.
    std::pair<std::string, bool> BossListed() const {
        for (const auto& [address, o] : objects_) {
            if (IsBoss(o.name) && InBossRoomTable(o.name)) {
                return {o.name, o.dead_at != 0 || o.dead_now || (o.life && *o.life <= 0)};
            }
        }
        return {};
    }
    // fix-527-boss phase 1: the enemies (Enemy_) on our walk now.
    std::uint32_t EnemiesListed() const {
        return static_cast<std::uint32_t>(std::count_if(objects_.begin(), objects_.end(), [](const auto& e) {
            return e.second.name.starts_with("Enemy_");
        }));
    }
    // What Flush decided for each shared object that left the walk, as log
    // lines; taken (and cleared) by the caller.
    // Is the actor at `address` a copy the spawn director made (also one with our own made id: larvae-return)?
    bool DirectorMade(std::uint64_t address) const { return bound_.contains(address); }
    std::vector<std::string> TakeNotes() { return std::exchange(notes_, {}); }
    // Row 211: the makers of the rally balls in this walk (RallyMakers), for the next Tick's AttackWithRally.
    void SetRallyMakers(std::vector<std::string_view> makers) { rally_makers_ = std::move(makers); }
    // P-A: our copy's rally return (the boss shooter table's TakeReturns), sent to the boss's owner as DAMAGE cause
    // rally_return with the next Tick (by the boss's address; dropped if it is not a copy then).
    // fix-rally-ball-waits-for-player-0152: `over`: not sent back, the ball ended here (cause rally_over).
    void SendRallyReturn(std::uint64_t address, const coop::protocol::RallyReturn& rally, bool over = false);
    // design-cool-abilities-owner-request-0152 (the walk's thread, before Tick): an area ability of ours reached the enemy
    // at `address`, another player's: DAMAGE amount 0 with the area cause of condition `type` to its owner with the next
    // Tick (dropped if it is not a copy then). False: not in the walk, or no area condition.
    bool SendAreaCond(std::uint64_t address, int type);
    // fix-boss-core-hookshot-0152 (coop_hook_pull.h; the walk's thread, each frame a boss or part copy would be put). True:
    // our hook holds it, or just let it go: it is not put, its place is our game's. Its owner hears of it with the next Tick.
    bool NoteHook(std::uint64_t address, bool shooting, std::optional<std::uint32_t> liftable,
                  const coop::protocol::Vec3& ours, const coop::protocol::Vec3& owners, std::uint64_t now_us);
    bool HookActive(std::uint64_t address, std::uint64_t now_us) const;
    // Our own bosses and parts another player's hook draws: where each goes this frame.
    void TakePullPlaces(std::uint64_t now_us, std::vector<PoseWrite>& out);
    // P-A: the rally returns other games sent us, the owner (by the boss's address and who sent it), since the last
    // call.
    struct RallyIn {
        std::uint64_t address = 0;
        coop::protocol::RallyReturn rally;
        std::uint8_t from = 0;
        bool over = false;  // rally_over: it ended in their game, no return
    };
    std::vector<RallyIn> TakeRallyIn() { return std::exchange(rally_in_, {}); }
    // fix-rally-ball-waits-for-player-0152: player `from`'s return was not taken: a stun of theirs after it is no ball's.
    void BallNotBack(std::uint64_t address, std::uint8_t from) {
        if (const auto it = objects_.find(address); it != objects_.end()) it->second.ball_back_at.erase(from);
    }
    // fix-rally-ball-dies-on-copy-0152: player `from`'s applied return whose ball ended before it reached our boss: his
    // own knock-down move is asked (TakeKnockDowns), unless he is down already or that player's stun is on its way.
    void BallLost(std::uint64_t address, std::uint8_t from, std::uint8_t self, std::uint64_t now_us);
    // fix/boss-rally-fable-0152: player `from`'s applied return whose ball reached our boss here. The game's own parry
    // or fall is watched for kStunWatchUs; neither (the ball flew through him): his own knock-down move is asked.
    void BallReached(std::uint64_t address, std::uint8_t from, std::uint8_t self, std::uint64_t now_us);
    // fix-phantom-ganon-rally-0152: our bosses (addresses) a player's returned ball hit but did not put down.
    std::vector<std::uint64_t> TakeKnockDowns() { return std::exchange(knock_downs_, {}); }
    // Row 63 (Gold Skulltulas Shared): placed Gold Skulltulas whose owner said they died, since the last
    // call, with where our copy was: the world sync owes this game their tokens (WorldSync::OweToken).
    struct GoldDeath {
        std::uint64_t placement = 0;
        coop::protocol::Vec3 at{};
    };
    std::vector<GoldDeath> TakeGoldDeaths() { return std::exchange(gold_deaths_, {}); }
    std::optional<coop::protocol::ObjectId> IdOf(std::uint64_t address) const;
    std::uint64_t AddressOf(const coop::protocol::ObjectId& id) const;  // 0: not here
    // Trial of Courage P0 (coop_rogue_spawn.h, design-rogue-hordes section 3): the enemy our dev command made at
    // `address` is bound now: at its first walk it becomes a made id of ours at once (the run-time spawn rule's
    // body without its IsRunTimeSpawn wait or SpawnTwin), sent as OBJECT_SPAWN, then an ordinary shared enemy.
    // `elite` (Trial P2): its id says so to every game (kRogueEliteBit), so the one that counts the kill pays it.
    void ShareMade(std::uint64_t address, std::string name, bool elite = false) {
        share_made_[address] = {std::move(name), elite, false};
    }
    // design-hv-open-options-0152 M2 (coop_hv_raise.h): the same for the enemy our Malice raised: no run's (IsRogue), and
    // its id says what it is (kRaisedBit). Another game's own spawn of that kind near it is no twin of it (row 348).
    void ShareRaised(std::uint64_t address, std::string name) {
        share_made_[address] = {std::move(name), false, true};
    }
    // The same for an enemy a multiplayer boss fight adds (coop_bongo_hands.h): no run's, an ordinary shared enemy.
    void ShareFight(std::uint64_t address, std::string name) {
        share_made_[address] = {std::move(name), false, false, CoopRogueProp::Kind::none, true};
    }
    // The same for an extra egg of Queen Gohma's fight (coop_gohma_brood.h): its id says so to every game (kExtraBit),
    // and the larva out of it takes that over (Hatch), so any game that runs one later still knows it from hers.
    // One of Ganon's helpers (coop_ganon_helpers.h) has it too; `drops`: the one of its wave that may leave something.
    void ShareExtra(std::uint64_t address, std::string name, bool drops = false) {
        share_made_[address] = {std::move(name), false, false, CoopRogueProp::Kind::none, true, true, drops};
    }
    // Each walk, before Tick: minions not to be shared yet (they may be an extra one the director is about to tell of).
    void SetMinionsWaiting(std::set<std::uint64_t> addresses) { minions_waiting_ = std::move(addresses); }
    // A made id's value is its maker's counter (under 2^32); this bit above it marks a run's elite.
    static constexpr std::uint64_t kRogueEliteBit = std::uint64_t{1} << 40;
    // The next bit: a Malice raise.
    static constexpr std::uint64_t kRaisedBit = std::uint64_t{1} << 41;
    static bool IsRaised(const coop::protocol::ObjectId& id) {
        return id.kind == coop::protocol::ObjectKind::made && (id.value & kRaisedBit) != 0;
    }
    // (bits 42 and 43: CoopRogueProp::KindBits) An extra egg of a multiplayer boss fight, or the larva out of one.
    static constexpr std::uint64_t kExtraBit = std::uint64_t{1} << 44;
    static_assert((kExtraBit & CoopRogueProp::kKindMask) == 0);
    static bool IsExtra(const coop::protocol::ObjectId& id) {
        return id.kind == coop::protocol::ObjectKind::made && (id.value & kExtraBit) != 0;
    }
    // One of Ganon's helpers, any player's; and the one of its wave that may leave something (every other leaves nothing).
    static constexpr std::uint64_t kDropsBit = std::uint64_t{1} << 45;
    static bool IsGanonHelper(const coop::protocol::ObjectId& id, std::string_view name);
    // design-trial-six-merge-0153 section 3 (coop_rogue_prop.h): the chest or pot our game made for the run at `address`,
    // bound now: a made id of ours at its first walk, its kind in the id (CoopRogueProp::KindBits). It is no run enemy
    // (IsRogue: no cap, no kill).
    void ShareProp(std::uint64_t address, std::string name, CoopRogueProp::Kind kind) {
        share_made_[address] = {std::move(name), false, false, kind};
    }
    static CoopRogueProp::Kind PropKind(const coop::protocol::ObjectId& id) {
        return id.kind == coop::protocol::ObjectKind::made ? CoopRogueProp::KindOfId(id.value)
                                                           : CoopRogueProp::Kind::none;
    }
    // Whether the actor at `address` is a shared prop here: ours, or our copy of another player's. A chest is no shared
    // actor by its name (a story chest is a flag), so the walk lists these by this.
    bool IsPropAt(std::uint64_t address) const;
    // Our Link stands at this Trial chest in an event of theirs (they open it): it is not deleted before that ends.
    bool OpensProp(const coop::protocol::ObjectId& id, const coop::protocol::Vec3& at) const;
    struct PropHere {
        std::uint64_t address = 0;
        coop::protocol::ObjectId id{};
        std::uint8_t owner = 0;
        std::string name;
        coop::protocol::Vec3 at{};
    };
    std::vector<PropHere> PropsHere() const;
    // A shared prop our game answered for left it, once each. by: the player whose hit reached it last (0: not known).
    struct PropGone {
        coop::protocol::ObjectId id{};
        std::string name;
        coop::protocol::Vec3 at{};
        std::uint8_t by = 0;
        bool broken = false;
        std::uint64_t address = 0;
        std::uint8_t struck = 0;   // another player whose own hit or throw it was (DamageCause::prop_hit; 0: none said so)
    };
    std::vector<PropGone> TakePropsGone() { return std::exchange(props_gone_, {}); }
    // design-trial-pots-and-drops-0153 phase 2, each walk: the props our Link's own hit or throw reached
    // (CoopRoguePropGame::Out::struck). A copy's break is told to its owner as his (DamageCause::prop_hit).
    // fell: the ones their own fall broke (Out::fell): nobody's, however near our Link stands.
    void SetPropsStruck(const std::set<std::uint64_t>& struck, const std::set<std::uint64_t>& fell = {});
    static constexpr std::uint8_t kPropRemakes = 3;             // a pot's copy that broke with nobody's hit
    static constexpr std::uint64_t kPropRemakeUs = 1'000'000;   // its owner's word that his broke too comes first
    // Whether `id` is one of those (P1: the kill intake, the kill gate's rule).
    bool IsRogue(const coop::protocol::ObjectId& id) const { return rogue_ids_.contains(id); }
    // Field arena F1 (design-rogue-field-arena rule 4): the run as the walk reads it; while a run is on in a circle
    // arena, a roll's made id of an appendix A kind (ours as roller, or another roller's spawn) is a rogue id too.
    void SetRogueRun(bool on, std::uint8_t arena) {
        rogue_run_on_ = on;
        rogue_arena_ = arena;
    }
    // P1 (design-rogue-hordes 4.1 "Kill -> experience"): each death of one of those, ours (our OBJECT_REMOVE dead)
    // or another owner's after a hand-over (theirs received), once per id; the run's director counts them.
    struct RogueDeath {
        coop::protocol::ObjectId id{};
        std::string name;
        coop::protocol::Vec3 at{};  // where it died (0 0 0: its actor was gone before the word came)
        bool Elite() const { return (id.value & kRogueEliteBit) != 0; }
    };
    std::vector<RogueDeath> TakeRogueDeaths() { return std::exchange(rogue_deaths_, {}); }
    // Field arena F0 (coop_rogue_spawn.h FieldWatch): OBJECT_SAMPLEs our Tick has sent this game run (present thread).
    std::uint64_t SamplesSent() const { return samples_sent_; }
    // Field arena F2 / F6: OBJECT_SAMPLEs taken from other games (all, and those of rogue ids), this game run.
    std::uint64_t SamplesIn() const { return samples_in_; }
    std::uint64_t RogueSamplesIn() const { return rogue_samples_in_; }
    // F2 rule 3 (MayMake): the session's rogue ids not yet removed (no OBJECT_REMOVE sent or taken), and of those the
    // ones we MADE (review-0144-kw, the cap rule of fix-enemy-sync-gap-0144 Related 1): a maker's own cap counts what
    // it made, wherever it is owned now. Counting the ones handed over to us (the old "budget after hand-overs") never
    // bounded anyone's samples (the maker kept making and handing over) but starved the game they were handed to:
    // rc-0144-3's guest owned 10 host-made ones ("own 14/8 ... ours alive 4") and made 0 of its share for 4 waves.
    // Made-live per maker bounds the session at players x kOwnCap; the server's channel 4 is 1200 samples/s a player.
    struct RogueCount {
        std::size_t own = 0;
        std::size_t total = 0;
    };
    // build-trial-counts-0144 (6b): a rogue id counts only while an object of it is in our list and not dead (dead_at
    // 0, no death said) nor removed (rogue_ended_): every remove path erases or ends the object, so none of the 12 has
    // to mark it, and a spawn marked rogue then refused (a twin, the spawn guard) never had one.
    RogueCount RogueCounts() const {
        RogueCount c;
        for (const auto& id : LiveRogueIds()) {
            ++c.total;
            if (MadeRogue(id)) {
                ++c.own;
            }
        }
        return c;
    }
    // 6c: the ids the own count holds (the live ones we made: "m2.1f m2.20"), at most kOwnIdsShown, for the cap line.
    static constexpr std::size_t kOwnIdsShown = 16;
    std::string RogueOwnIdsText() const {
        std::string out;
        std::size_t n = 0;
        for (const auto& id : LiveRogueIds()) {
            if (!MadeRogue(id)) {
                continue;
            }
            if (n++ == kOwnIdsShown) {
                out += " ...";
                break;
            }
            out += (out.empty() ? "" : " ") + CoopDigest::IdText(id);
        }
        return out;
    }
    // F2 rule 3 (recycle): whether the actor at 'address' is a rogue id we made and own now.
    bool OwnsOurRogue(std::uint64_t address) const {
        const auto id = IdOf(address);
        if (!id || !rogue_ids_.contains(*id) || rogue_ended_.contains(*id) || id->maker != self_ || self_ == 0) {
            return false;
        }
        const auto o = owners_.find(*id);
        return o != owners_.end() && o->second.player == self_;
    }
    // F2 (awake cap): whether the actor at 'address' is a rogue id (any owner's).
    bool IsRogueAt(std::uint64_t address) const {
        const auto id = IdOf(address);
        return id && rogue_ids_.contains(*id);
    }
    // fix-trial-p2-kills-count-0144: whether the actor at 'address' is a run enemy whose death the sync said (its
    // owner's life 0, a kill given by a hand-over or a hit), whatever its life reads in our walk.
    bool RogueDeathSaidAt(std::uint64_t address) const {
        const auto it = objects_.find(address);
        return it != objects_.end() && it->second.rogue_death_said;
    }
    // Difficulty's night horde (coop_difficulty.h Horde): how many players'
    // Links stand within kRollNearM of `at`, we among them: the others in our
    // scene whose last place (under kSceneStaleUs old) is that near.
    std::size_t PlayersNear(const coop::protocol::Vec3& at, std::uint64_t now_us) const;
    // jabu-lifts (#65): where the other players of our scene are, from their fresh samples.
    std::vector<coop::protocol::Vec3> OthersHere(std::uint64_t now_us) const;
    // The same with each one's player number.
    std::map<std::uint8_t, coop::protocol::Vec3> OtherPlacesHere(std::uint64_t now_us) const;
    // coop_fight_count.h: where the living enemies we own whose fight is on stand: hit lately (kFightUs) or coming at
    // our Link (the presence flags in_fight and targeting).
    std::vector<coop::protocol::Vec3> OurFights(std::uint64_t now_us) const;
    // The enemy whose catch our Link is (he rides it; 0: none): said "held here", so the server runs it in our game.
    void SetHolder(std::uint64_t address) { holder_ = address; }
    // Native boss sync: each copy's latest owner's boss verbs, by the
    // copy's address (coop_boss_native.h puts them into the game).
    // design-boss-copies-0152 P2: a boss's or part's verbs, variations, orders and look are the ones of the sample it is
    // shown at (now_us - BehindUs, as its place and animation), not the newest; any other actor's stay the newest.
    std::vector<std::pair<std::uint64_t, coop::protocol::BossBsa>> BossVerbsIn(std::uint64_t now_us) const;
    // The newest state of a boss or part copy, or another on the shown time, whose owner changed since the last call, shown here or not: for the boss
    // tables before they learn of the new owner, so a take-over goes on from what the old owner did last.
    struct HandedState {
        std::uint64_t address = 0;
        std::optional<coop::protocol::BossBsa> bsa{};
        std::optional<coop::protocol::BossVariants> variants{};
        std::optional<coop::protocol::BossOrders> orders{};
        std::optional<coop::protocol::BossPartOrders> part_orders{};
    };
    std::vector<HandedState> TakeHandedStates() { return std::exchange(handed_states_, {}); }
    // LICHII_COOP_BOSS_SHOWN_TIME=0: a boss copy's animation, verbs, orders and look on arrival, as before P2.
    static bool BossShownTimeOn();
    bool boss_shown_time = BossShownTimeOn();
    // design-sync-all-0152 S5. LICHII_COOP_ENTRY_STATE=0: a sample that came before the news of its owner is lost with
    // it, and a copy that changes hands has no animation until its new owner's first sample, as before. (A state inside
    // OBJECT_OWNER is always taken: the host's own switch says whether it sends one.)
    static bool EntryStateOn();
    bool entry_state = EntryStateOn();
    // design-sync-all-0152 S2, LICHII_COOP_ENEMY_SHOWN_TIME=0: the same of every other copy its owner animates (enemies,
    // townspeople, animals, things).
    static bool EnemyShownTimeOn();
    bool enemy_shown_time = EnemyShownTimeOn();
    // design-sync-all-0152 S4, LICHII_COOP_ENEMY_OWN_HIT=0: our hit on another player's ordinary enemy shows only its
    // owner's flinch, when it comes.
    static bool EnemyOwnHitOn();
    bool enemy_own_hit = EnemyOwnHitOn();
    static constexpr std::uint64_t kOwnHitOpensUs = 300'000;   // from our hit: its own AI's flinch may start
    static constexpr std::uint64_t kOwnHitKeepUs = 2'000'000;  // told to the Mover this long past the answer's time
    static constexpr std::uint64_t kSlotReadUs = 50'000;  // S2: a walk's read of a copy's slot is of a draw this old at most
    // Row 222 part 2: the owner's action variations that came with a copy's BossVerbsIn state (component 24).
    std::optional<coop::protocol::BossVariants> BossVariantsIn(std::uint64_t address, std::uint64_t now_us) const;
    // design-boss-copies-0152 P7: its owner's time of the state BossVerbsIn gives (0: none), and how long a hit of ours on
    // it waits for its owner's reaction (coop_hit_window.h: longer on a slow line, as every wait for an answer).
    std::uint64_t BossStateTimeIn(std::uint64_t address, std::uint64_t now_us) const;
    std::uint64_t HitWindowUs(std::uint64_t address) const;
    // Row 222: the owner's battle manager orders for our copies (by address), as BossVerbsIn.
    std::vector<std::pair<std::uint64_t, coop::protocol::BossOrders>> BossOrdersIn(std::uint64_t now_us) const;
    // design-boss-part-targets S4: the root owner's orders to its parts, for the roots that are our copies (by the
    // root's address), as BossOrdersIn.
    std::vector<std::pair<std::uint64_t, coop::protocol::BossPartOrders>> BossPartOrdersIn(std::uint64_t now_us) const;
    // Rows 222, 286: the owner's Shooter calls for our copies (by address), as BossOrdersIn. design-boss-copies-0152 P4:
    // these, BossShotsIn and ShotFieldsIn are the ones of the sample a boss or part copy is shown at, so a shot leaves
    // the hand when the copy throws. A plain enemy's stay the newest, as its animation does.
    std::vector<std::pair<std::uint64_t, coop::protocol::BossShooterCalls>> BossShooterIn(std::uint64_t now_us) const;
    // fix-twinrova-beam: where a copy's owner's look-IK bones turn (nullopt: ours, or none came).
    std::optional<coop::protocol::BossLookIk> BossLookIn(std::uint64_t address, std::uint64_t now_us) const;
    // The final rally volley (component 44): for our copies (by address), who has sent a ball back by the owner's newest
    // sample (0: nobody), kept for a hand-over to us.
    std::vector<std::pair<std::uint64_t, std::uint16_t>> RallyDoneIn() const;
    // fix-twinrova-field: the fields the shots of other games' bosses left (component 51), by our copy's address.
    std::vector<std::pair<std::uint64_t, coop::protocol::ShotFields>> ShotFieldsIn(std::uint64_t now_us) const;
    // The bodies that came with a copy's owner's calls, its newest few (nullptr: none). As they come, also for a call not
    // shown yet: a body is looked up by its call's seq and does nothing before it.
    const coop::protocol::BossShooterBodies* BossShooterBodiesIn(std::uint64_t address) const;
    // Row 149 (coop_brain_state.h): the last owner's blackboard move state (by address), for our copies and for one
    // just made ours (until our own values are sent).
    std::vector<std::pair<std::uint64_t, coop::protocol::KeyedValues>> BrainStateIn() const;
    std::vector<std::pair<std::uint64_t, coop::protocol::BossShots>> BossShotsIn(std::uint64_t now_us) const;
    // The actors of the enemies we own, with their names (for the test drive).
    std::vector<std::pair<std::uint64_t, std::string>> Owned() const;
    // design-enemy-status-looks P0: whether the object at `address` is ours (true), another player's (false), or has
    // no owner / is not known (nullopt). Two map finds.
    std::optional<bool> Ours(std::uint64_t address) const;
    // Whether the object at `address` is known and on its own, no boss's or pack's member as the server said last.
    bool Alone(std::uint64_t address) const;
    // fix-area-ability-unshared-enemy-0152: the objects another player owns now, the ones that player's game can be asked
    // about. Neither ours nor in here: nobody's (not listed: not shared, another kind here, not walked yet; or no owner
    // known), so our own game's to act on. One handed to us, its owner news still to come, is ours already.
    std::set<std::uint64_t> Copies(std::uint64_t now_us) const;
    // fix-brain-root-null-c9a58-0152: a placed enemy whose owner's game has another kind there: not shared, our own game's.
    bool OtherKindHere(const Seen& s) const;
    // design-enemy-health-display P2: each boss or boss part copy we hold (IsBossOrPart, owned by another player) with
    // its owner's last life (owner_life, from the owner's samples), by actor address. For OwnerLives (the walk).
    std::map<std::uint64_t, std::int32_t> BossCopyLives() const;
    // Sync digest (coop_digest.h): every shared object we hold (owner known), once per id, by id: name, owner,
    // epoch, life, max, dead; for a copy also local.owner_life, its owner's last life as its samples said.
    std::vector<CoopDigest::Entry> DigestEntries() const;
    // bsc-watch (design-boss-sync-complete phase 1): every boss root (IsBoss) and own-owner part (SH5) we hold, ours
    // or a copy, with what Sync keeps of it: its animation as last read and its owner's newest sample's (LOD suffix
    // off), its life and its owner's, its parts alive here and by their owners' word (verbs: the hook adds them from
    // CoopBossNative). Empty before we have a player number. Read only.
    std::vector<CoopBossWatch::Read> BossWatchReads(std::uint64_t now_us) const;
    // larvae-targets: the small enemies shared out among the players (CoopBossAim::SharedHelper), ours and copies, while
    // a boss of their group lives within its reach on our walk. Only key, actor, owner, copy, event, dead, attacking.
    std::vector<CoopBossWatch::Read> BossHelperReads(std::uint64_t now_us) const;
    // The player who owns the object at `address` (0: the server, none: not
    // known). For coop_enemy_shots.
    std::optional<std::uint8_t> OwnerOf(std::uint64_t address) const;
    // design-battle-stance-per-player-0142 P0: whether the object at `address` is flagged targeting us by the chase /
    // wake rule at `now_us` (server time, as the walk's flags: OBJECT_PRESENT bit 2). One map find. Read only.
    bool TargetingUs(std::uint64_t address, std::uint64_t now_us) const;
    // Its ownership's epoch (0: not known): another one is another ownership, also of the same player.
    std::uint16_t EpochOf(std::uint64_t address) const;
    // Row 178: boss copies' places not taken so far because the owner's was kBossFallBelowStartM below (Poses).
    std::uint64_t BossCopiesKept() const { return boss_copies_kept_; }
    // design-boss-copies-0152 P0 (N3): the owners' samples of each boss copy (by address) and their bytes since the
    // last ask.
    struct SampleBytes {
        std::size_t samples = 0;
        std::size_t bytes = 0;
    };
    std::unordered_map<std::uint64_t, SampleBytes> TakeBossBytes() { return std::exchange(boss_bytes_, {}); }
    // Our own player number (0: not known yet).
    std::uint8_t Self() const { return self_; }
    // review-dc-0118: the owner of the object at `address`, or, once its owner's dead ObjectRemove forgot that, the
    // player whose game said it died (none: neither known).
    std::optional<std::uint8_t> OwnerOrDeathOwnerOf(std::uint64_t address) const;
    // review-dc-0118: `player`'s samples say it is in our scene, fresh within kSceneStaleUs of `now_us` (server
    // time). False for 0 and for a player gone from the session (no samples) or in another scene.
    bool InOurScene(std::uint8_t player, std::uint64_t now_us) const;
    // The lowest player number in our scene by fresh samples, `self` included (DeciderOf).
    std::uint8_t SceneDecider(std::uint8_t self, std::uint64_t now_us) const { return DeciderOf(self, now_us); }
    // Row 160: the other players in our scene by fresh samples (InOurScene for each), `self` left out.
    std::vector<std::uint8_t> PlayersInOurScene(std::uint8_t self, std::uint64_t now_us) const;
    // The owner of the copy at `address` said it died: its life 0 in the owner's samples, or its
    // ObjectRemove dead (one boss death for everyone: the copy's Life step lets it die then).
    bool OwnerSaysDead(std::uint64_t address) const;
    // design-boss-softlocks-0144 P3 (Iron Knuckle throne pair, Inside Ganon's Castle room 24 and the
    // IronKnuckleBlackStage hall): the knuckle at `address` is Black or White, the other one of its pair was on our walk
    // in this scene visit and died (its life read 0 after alive here, its owner's 0 or dead ObjectRemove, a kill from
    // before we came, or its death animation; never an unload or a leave), and our Link is within kThroneLinkM of it.
    // `found`: the partner's actor is still on our walk; `life`: its life as last read (the proof line). Read only.
    struct ThronePartner {
        bool found = false;
        std::optional<std::int32_t> life;
    };
    std::optional<ThronePartner> ThronePartnerDead(std::uint64_t address) const;
    // fix-discord-u16-b1: the bosses (their actor addresses) one of whose parts (IsBossPart) is dying in our game:
    // read at life 0 here and on our walk this tick (its own death not over: the game has not deleted it yet). Each once.
    // fix-discord-u16-b1-3: only a part our walk read alive and then at 0 (a death here), for kPartDyingUs from that.
    std::vector<std::uint64_t> BossesWithPartsDying() const;
    // Report 200: the copy at `address` (a director's copy of another player's late encounter) is to die now, and
    // it is one that never dies by its own death here (CopyGoesWithoutDeath): it goes so from now on (deleted
    // with the dead ones, never given its killing life, left out of the boss sync; its kill stays remembered for an
    // own one of ours, report 99). True for one that goes so. Row 219: also a placed copy of a seed's one-time
    // flying pot (CoopPickups::IsOneTimeHolder): its death here would drop its item a second time.
    bool GoesWithoutDeath(std::uint64_t address, std::uint64_t now_us);
    // B-OPEN (short weak points take every player's hit): whether our boss at `address` was open (its own game took
    // hits: HitGuard::TakesNoHit false) at some time in the last OpenWindowUs(hitter). Another player's hit reaches
    // us that late: their copy shows our boss BehindUs late and the DAMAGE takes the line back. Such a hit, its
    // guard closed now, is replayed through the game's invincibility (CoopHitReplay::Hit::through_guard) instead of
    // going to its Life step as life only (row 178's out_of_reach). Unknown (no read that old): false.
    // `extra_us`: how much later than the DAMAGE's arrival this is asked (a stun replayed kStunReplayUs late).
    // False when our last read of its guard is older than the look back (a stale "open" is not trusted).
    bool OpenLately(std::uint64_t address, std::uint8_t hitter, std::uint64_t now_us,
                    std::uint64_t extra_us = 0) const;
    static constexpr std::uint64_t kOpenKeepUs = 1'500'000;  // B-OPEN: the longest look back, and what is kept
    static constexpr std::uint64_t kOpenSlackUs = 100'000;
    static std::uint64_t OpenWindowUs(std::uint8_t hitter) {
        return std::min(kOpenKeepUs, 2 * BehindUs(hitter) + kOpenSlackUs);
    }
    // B-OPEN: one read of our own guard into its history (changes only; older than kOpenKeepUs dropped, but the
    // last one before that kept: it says the state at the window's start).
    static void NoteOwnGuard(std::deque<std::pair<std::uint64_t, bool>>& history, std::uint64_t now_us, bool closed);
    static bool OpenSince(const std::deque<std::pair<std::uint64_t, bool>>& history, std::uint64_t since_us);
    bool GoneWithoutDeath(std::uint64_t address) const;
    std::uint8_t OwnerOf(const coop::protocol::ObjectId& id) const;
    std::size_t HurtsTaken() const { return hurt_taken_; }
    // Falls counted as our own hit while a replay waited (Seen::own_hit), not as the replay landing.
    std::size_t OwnHitsKept() const { return own_hits_kept_; }
    // design-enemy-sync phase 4 (step 3): stuns of other games replayed on our own enemy (ReplayStuns).
    std::size_t StunsReplayed() const { return stuns_replayed_; }
    std::size_t HurtsMissed() const { return hurt_missed_; }
    // Another player's hits our boss refused as a replay, given to its own Life step (boss-hits).
    std::size_t BossHitsStepped() const { return boss_hits_stepped_; }
    // Rows 257/258: another game's kills of a boss part our copy's game refused, given to the part's own Life step.
    std::size_t PartKillsStepped() const { return part_kills_stepped_; }
    // boss-body-life: such kills that came while the owner's part still lived here (its Life step held the copy at
    // 1): not given then; the owner's death replays the killing hit again.
    std::size_t PartKillsHeld() const { return part_kills_held_; }
    // Copies dead here whose owner still showed life after every resend and kClaimWaitUs after the kill claim
    // (the server refused it: the games stay split).
    std::size_t SplitKills() const { return split_kills_; }
    // design-copy-most-life-0142 P0: boss copies whose most differed from their owner's for kMostHoldUs (once per
    // difference), and those of them that read level again; both since the start (the 30 s count line says each window).
    std::size_t MostDiffers() const { return most_differs_; }
    std::size_t MostLevelAgain() const { return most_level_again_; }
    // P1: most writes asked, read back kept, read back put back by the game (since the start).
    std::size_t MostWritten() const { return most_written_; }
    std::size_t MostKept() const { return most_kept_; }
    std::size_t MostPutBack() const { return most_put_back_; }
    std::size_t HurtsLate() const { return hurt_late_; }
    // fix-copy-asleep-hit-doubled-0144: falls (or parts) its Life step took from a change kept for it, booked as
    // its owner's (Seen::kept_taken), never as our hit.
    std::size_t KeptTaken() const { return kept_taken_; }

private:
    std::unordered_map<std::uint64_t, SampleBytes> boss_bytes_;  // design-boss-copies-0152 P0 (TakeBossBytes)
    struct Owner {
        std::uint8_t player = 0;
        std::uint16_t epoch = 0;
        std::uint32_t group = 0;  // OBJECT_OWNER's: 0 for one on its own
    };
    struct Received {
        std::uint64_t time = 0;
        coop::protocol::Vec3 position{};
        std::optional<coop::protocol::Quat> rotation;
        std::optional<coop::protocol::Vec3> velocity;
        std::optional<coop::protocol::Animation> animation;
        std::vector<coop::protocol::SlotAnimation> slots;  // issue 150
        std::optional<coop::protocol::ObjectLook> look;     // row 344: none: the owner's model shows no stun
        std::optional<coop::protocol::StatusLook> status;   // design-enemy-status-looks P1: none: no condition
        std::vector<std::uint8_t> anim_plays;               // design-boss-copy-smooth-0151 S1 (component 41)
        bool seed = false;  // row 392's hand-over stand-in (where our copy stood), not an owner's sample
        // design-boss-copies-0152 P2 (OnShownTime): what its owner said by this sample (its own, else
        // the last one before it), taken when the copy is shown there; and the loops learned by it (coop_npc_anim.h).
        std::optional<coop::protocol::BossBsa> bsa{};
        std::optional<coop::protocol::BossVariants> variants{};
        std::optional<coop::protocol::BossOrders> orders{};
        std::optional<coop::protocol::BossPartOrders> part_orders{};
        std::optional<coop::protocol::BossLookIk> look_ik{};
        std::optional<coop::protocol::BossShooterCalls> shooter{};  // P4: these three
        std::optional<coop::protocol::BossShots> shots{};
        std::optional<coop::protocol::ShotFields> shot_fields{};
        float loop = 0.0f;
        std::vector<float> slot_loop{};  // (as `slots`)
    };
    // design-sync-all-0152 S5: what the old owner's samples showed on a copy as it changed hands. It runs on (Plays) while
    // `received` has only the hand-over's stand-in, which has no animation: with no wish the copy's own AI played its own.
    struct KeptPlay {
        Received shown{};
        std::optional<Received> before{};  // the sample before it (how fast it ran)
        std::uint8_t owner = 0;            // whose play it is (its play counts are that owner's)
        std::int64_t age = 0;              // how old `shown` was where the copy was drawn at `since` (PlayAge)
        std::uint64_t since = 0;
        float loop = 0.0f;                 // the loops learned from that owner
        std::uint64_t hurt_since = 0;      // S4 (HurtSince): since when that owner showed it as a hit reaction (0: none)
        std::vector<std::pair<std::uint8_t, CoopNpcAnim::Loop>> slot_loops{};
    };
    struct Object {
        coop::protocol::ObjectId id;
        std::uint64_t address = 0;
        std::optional<CoopActorLive::Body> body{};  // one with no placement hash (Seen)
        std::optional<coop::protocol::ObjectSlot> slot;  // design-child-ids-0142 P1: a made child's maker slot
        std::optional<std::int32_t> life;  // as last read or written
        std::int32_t max = 0;
        coop::protocol::Vec3 position{};
        std::optional<Mat3> rotation;
        std::optional<coop::protocol::Animation> animation;
        std::vector<coop::protocol::SlotAnimation> slots;  // issue 150: a boss's, as last read
        std::vector<std::uint8_t> anim_plays;              // design-boss-copy-smooth-0151 S1: ours, as last read
        std::optional<coop::protocol::BossBsa> bsa;         // native boss sync: ours, as last read
        std::optional<bool> attacking;                       // boss turns: its game's Attack attribute (Seen)
        std::optional<bool> own_attack;                      // this frame's attack or reaction, no memory (Seen)
        std::optional<bool> aims_at_other;                   // fix-owner-bounce-guard-0144 (Seen)
        std::uint8_t aim_player = 0;                         // (Seen)
        bool aim_none = false;                               // (Seen)
        std::uint64_t aim_other_said_at = 0;                 // its "attacks player n's body" line, last said
        bool parts_join = false;                             // 6a: its joined order is out (Seen)
        bool rally_held = false;                             // row 211: attacking only for its rally ball (said once)
        std::optional<coop::protocol::BossBsa> bsa_in;      // native boss sync: a copy's, the owner's latest
        std::optional<coop::protocol::BossVariants> variants;     // row 222 part 2: ours, with bsa
        std::optional<coop::protocol::BossVariants> variants_in;  // row 222 part 2: a copy's, with bsa_in
        std::optional<coop::protocol::BossOrders> orders;     // row 222: ours, as last read
        std::optional<coop::protocol::BossOrders> orders_in;  // row 222: a copy's, the owner's latest
        std::optional<coop::protocol::BossPartOrders> part_orders;     // S4: a root of ours, as last read
        std::optional<coop::protocol::BossPartOrders> part_orders_in;  // S4: a root's copy, the owner's latest
        std::optional<coop::protocol::BossShooterCalls> shooter;     // rows 222, 286: ours, as last read
        std::optional<coop::protocol::BossShooterBodies> shooter_body;     // component 39: ours, as last read
        std::optional<coop::protocol::BossShooterBodies> shooter_body_in;  // component 39: a copy's, newest few
        std::optional<coop::protocol::ShotFields> shot_fields;     // component 51: ours, as last read
        std::optional<coop::protocol::ShotFields> shot_fields_in;  // component 51: a copy's, the owner's latest
        mutable bool shot_fields_fresh = false;                    // component 51: a sample since ShotFieldsIn
        mutable std::uint64_t shot_fields_shown = 0;  // the time of the sample ShotFieldsIn gave last (P4)
        std::optional<coop::protocol::BossLookIk> look_ik;       // component 45: ours, as last read
        std::optional<coop::protocol::BossLookIk> sent_look_ik;  // component 45: as last sent
        std::optional<coop::protocol::BossLookIk> look_ik_in;    // component 45: a copy's, the owner's latest
        std::optional<coop::protocol::ObjectLook> look;              // row 344: ours, as last read (not 0)
        std::optional<coop::protocol::StatusLook> status;            // design-enemy-status-looks P1: ours, as last read
        // design-enemy-status-looks P1: a copy wearing a condition this game started (SetStatusWorn): its life drops
        // with no new hit record of ours are the condition's own ticks, not hits (StatusTicks).
        bool status_worn = false;
        std::optional<std::uint16_t> rally_done;     // component 44: ours, as last read
        std::optional<coop::protocol::BossGroup> boss_group;    // component 52: ours, as last read
        std::optional<std::uint16_t> rally_done_in;  // component 44: a copy's, the owner's newest (none yet: nullopt)
        std::optional<coop::protocol::BossShooterCalls> shooter_in;  // rows 222, 286: a copy's, the owner's latest
        std::optional<coop::protocol::KeyedValues> brain;       // row 149: ours, as last read
        // Row 149: the last owner's blackboard move state, from its samples or the hand-over state. Kept across
        // the hand-over to us (it is what our game then takes); dropped once our own values are sent.
        std::optional<coop::protocol::KeyedValues> brain_in;
        std::optional<coop::protocol::BossShots> shots;     // Twinrova hand-over: ours, as last read
        std::optional<coop::protocol::BossShots> shots_in;  // Twinrova hand-over: a copy's, the owner's latest
        // A copy: the newest sample taken (its epoch, its owner's time). OBJECT_SAMPLE may come out of order: one
        // at most kLateSampleUs behind it is late and not taken.
        std::pair<std::uint16_t, std::uint64_t> newest_sample{};
        mutable std::uint64_t shown_to = 0;  // design-boss-copies-0152 P2 (ShownTime): shown up to here (a new owner: 0)
        std::uint64_t struck_at = 0;  // S2, a copy: our game's newest hit on it (AnswerAt; a new owner: 0)
        mutable std::uint64_t answer_shown = 0;  // S2: the time of the answer shown before its place (AnswerAt; a new owner: 0)
        std::uint64_t own_flinch_at = 0;  // S4, a copy: our newest hit its own flinch may be shown for (ours or nobody's: 0)
        std::uint64_t own_flinch_before = 0;  // S4: the first of its combo, each hit an answer's time after the last at most (else 0)
        bool owner_animates = false;  // design-sync-all-0152 S2: an owner's sample of it had an animation (OnShownTime)
        bool boss_native = false;  // a bsa came for it once: its AI runs (never held), across owners
        coop::protocol::Vec3 velocity{};
        std::uint64_t seen_at = 0;
        std::string name;
        TurnProbe turn;  // fix-skulltula-ceiling-turn: a Skulltula's 3x3 turn starts (probe line)
        std::uint64_t fight_until = 0;
        bool late = false;       // to announce: a placed IsAnnounced actor first seen after kLateUs, or any IsLateEncounter
        bool announced = false;  // its OBJECT_SPAWN went out
        // Owner side.
        std::uint64_t sent_at = 0;
        bool sent_once = false;
        std::optional<coop::protocol::ObjectLife> sent_life;
        coop::protocol::Vec3 sent_position{};
        coop::protocol::Vec3 sent_velocity{};  // gohma-drop-copy: a stop is sent at once
        std::optional<coop::protocol::Quat> sent_rotation;
        std::optional<coop::protocol::ObjectLook> sent_look;  // row 344
        std::optional<coop::protocol::StatusLook> sent_status;  // design-enemy-status-looks P1
        std::string sent_animation;
        std::string sent_slots;  // issue 150: the slot names last sent
        std::optional<std::uint32_t> sent_bsa_seq;  // native boss sync: the boss verbs' seq last sent
        std::optional<std::uint32_t> sent_shots_seq;  // Twinrova hand-over: the shots' seq last sent
        std::uint32_t sent_shot_fields_seq = 0;  // component 51: as last sent
        std::vector<std::uint32_t> sent_shot_fields_live;
        std::optional<std::uint32_t> sent_orders_seq;  // row 222: the battle orders' seq last sent
        std::optional<std::uint64_t> sent_part_orders_key;  // S4: PartOrdersKey of the part orders last sent
        std::optional<std::uint32_t> sent_shooter_seq;  // rows 222, 286: the Shooter calls' seq last sent
        std::uint32_t sequence = 0;
        // Protocol 14: the newest hit our game took on our own enemy (Seen::hit_record), in its samples until
        // hit_show_until (kHitShowUs; samples may be lost), seq counting from 1 (ObjectHit).
        std::optional<coop::protocol::ObjectHit> hit_out;
        std::uint64_t hit_show_until = 0;
        std::uint32_t hit_seq = 0;
        // Row 230: its scream froze our Link (ObjectStrike), in its samples until strike_show_until.
        std::optional<coop::protocol::ObjectStrike> strike_out;
        std::uint64_t strike_show_until = 0;
        std::uint32_t strike_seq = 0;
        std::uint32_t strike_seq_in = 0;  // copy side: the owner's newest scream taken here
        // Copy side.
        std::int32_t hit_sum = 0;
        std::uint64_t test_own_hit_until = 0;  // TestOwnHit
        std::optional<coop::protocol::Vec3> place_seen;  // a new hit's place, waiting for its life drop
        std::uint64_t place_seen_at = 0;
        std::optional<coop::protocol::HitRecord> record_seen;  // protocol 14: a new own hit's record, waiting for its drop
        // design-rogue-item-upgrades-0144 P2: a new own hit's item cause (Seen::hit_cause), waiting for its drop as
        // record_seen does; hit_cause: the newest of our hits summed now (in our DAMAGE's cause; cleared with it).
        std::uint8_t cause_seen = 0;
        std::uint64_t cause_seen_at = 0;
        std::uint8_t hit_cause = 0;
        std::uint64_t record_seen_at = 0;
        std::uint8_t prop_hit_by = 0;    // a shared prop of ours: the other player whose DAMAGE reached it last
        std::uint8_t prop_struck_by = 0; // ... the one whose DAMAGE said it was his own hit (DamageCause::prop_hit)
        bool prop_struck = false;        // our own Link's hit or throw reached it (SetPropsStruck)
        bool prop_fell = false;          // its own fall broke it (SetPropsStruck)
        bool prop_told = false;          // its owner's remove told the run who broke it (PropRemoved): once
        std::uint64_t ours_hit_at = 0;   // issue 133: our Link's or projectile's newest hit on it (Seen::hit_ours)
        std::uint64_t own_hit_at = 0;    // design-deku-scrubs-231-0144: our game's last new own hit (Seen::own_hit)
        std::uint64_t own_death_at = 0;  // issue 133: its own death animation last read here (LifelessKillHere)
        std::uint64_t picture_die_at = 0;  // row 175: our copy's own death here went to its owner (PictureDeathHere)
        bool picture_kill_due = false;     // row 175: that kill is still to send
        std::vector<std::pair<coop::protocol::RallyReturn, bool>> rally_out;  // P-A: our returns still to send (SendRallyReturn)
        // fix-boss-core-hookshot-0152: a copy our hook draws, its words still to send and its hit's record; one of ours that
        // another player's hook draws, and whether the stun waiting (stun_in_*) is that hook's hit.
        CoopHookPull::Copy hook{};
        std::vector<std::pair<bool, coop::protocol::Vec3>> hook_out{};  // (it let go, the place)
        std::optional<coop::protocol::HitRecord> hook_record{};
        CoopHookPull::Owned pulled{};
        bool stun_in_hook = false;
        std::uint8_t area_out = 0;  // the area conditions still to ask its owner (SendAreaCond; bit = the type)
        std::string picture_die;           // row 175: its own death animation then (played again if cut off)
        bool picture_cut = false;          // row 175: something else showed after it (cut off, or finished)
        bool picture_replayed = false;     // row 175: its death seen again after that: no more replays
        std::optional<coop::protocol::Vec3> hit_place;  // where our own hit summed now landed (a boss; cleared with the sum)
        std::optional<coop::protocol::HitRecord> hit_record;  // protocol 14: our newest own hit summed now (cleared with it)
        std::uint32_t hit_seq_in = 0;  // protocol 14: the owner's newest sample hit seq replayed here
        std::uint64_t hit_since = 0;
        std::uint64_t hit_at = 0;  // last DAMAGE sent
        // A HANDOVER_STATE made it ours: until its owner news (any owner; cleared there) a fall here is our own
        // enemy's, no DAMAGE. `handed_took`: its life became the old owner's there, so a DAMAGE of ours that
        // crossed the hand-over (the server gives it back, player_number our own) is not in it yet; taken off
        // until `returned_until` (kHandedUs), whoever owns it by then.
        std::uint64_t handed_until = 0;
        std::uint64_t returned_until = 0;
        bool handed_took = false;
        // design-boss-owner-model-0144 P1c: its old owner's last place, to put it at once it is ours (0: none).
        std::optional<PoseWrite> take_place;
        std::uint64_t take_place_at = 0;
        // design-boss-owner-model-0144 P2: ours as last read (sent on a change), and its owner's changes in (its
        // sample time, closed), the newest kGuardKeep.
        std::optional<std::uint8_t> no_hit;       // (component 38's bits, Seen::guard)
        std::optional<std::uint8_t> sent_no_hit;
        std::vector<std::uint8_t> sent_anim_plays{};  // design-boss-copies-0152 P1: the play counts last sent
        bool asleep = false;                          // design-boss-copies-0152 P1: ours, as last read (Seen::asleep)
        std::deque<std::pair<std::uint64_t, bool>> no_hit_in;
        // B-OPEN: our own game's takes_no_hit bit as our walk read it (time, closed), changes only, for kOpenKeepUs
        // (OpenLately). Kept for every boss; asked only for ours.
        std::deque<std::pair<std::uint64_t, bool>> own_guard;
        std::uint64_t own_guard_read_us = 0;  // B-OPEN: the time of our last read of it
        // design-boss-weak-points-0153: our own boss's weak bone lately; per player the time of their last judged shot
        // and of their last DAMAGE (one hit, not two).
        CoopWeakPoint::BoneTrack weak_bone;
        std::map<std::uint8_t, std::uint64_t> judged_at;
        std::map<std::uint8_t, std::uint64_t> damage_at;
        std::uint64_t react_at = 0;  // a copy: our last hit on it, or the owner's replayed, or its own stun (kHitNoWakeUs)
        // design-enemy-sync phase 4 (step 1): a copy's new hit id of our own game's with no fall (a stun), when seen
        // and its hit record; a DAMAGE 0 with that record goes out kZeroHitWaitUs later unless a fall came.
        std::uint64_t zero_hit_at = 0;
        std::optional<coop::protocol::HitRecord> zero_hit_record;
        std::optional<coop::protocol::HitRecord> stun_record;  // the record our next stun DAMAGE 0 carries
        // fix-owner-boss-guest-stun-0152: where that hit landed (the Life's hit place, Seen::hit_at: King Dodongo's
        // mouth, Gohma's eye, Barinade's body, Big Octo's back). The stun's DAMAGE 0 carries it as hit_at, as a life
        // hit's DAMAGE does, so the owner's replay lands on the weak point, not at the boss's origin.
        std::optional<coop::protocol::Vec3> zero_hit_place;
        std::optional<coop::protocol::Vec3> stun_place;  // the place our next stun DAMAGE 0 carries
        // design-enemy-sync phase 4 (step 3), owner side: the newest DAMAGE 0 with a hit record (another game's stun
        // on its copy), when it came and from whom; and the last HANDOVER_ASK we answered for it (0: none since its
        // last owner news).
        std::uint64_t stun_in_at = 0;
        std::optional<coop::protocol::HitRecord> stun_in_record;
        std::uint8_t stun_in_from = 0;
        std::optional<coop::protocol::Vec3> stun_in_place;  // fix-owner-boss-guest-stun-0152: its DAMAGE's hit_at
        // fix-boss-guest-stun-0152: the item of each of the three (DamageCause; 0: not known). Owner side too: when we
        // last started a stun's condition here.
        std::uint8_t zero_hit_cause = 0;
        std::uint8_t stun_cause = 0;
        std::uint8_t stun_in_cause = 0;
        std::uint64_t stun_started_at = 0;
        // fix-ganon-tail-arm-phase-0153: SetBrokenParts of this walk, and when each part was last said to the owner.
        std::uint32_t broken_parts = 0;
        std::vector<CoopGanonParts::Cut> arm_cuts{};  // AddArmCut
        std::map<std::uint32_t, std::uint64_t> part_said_at{};
        std::uint64_t asked_at = 0;
        // fix-boss-stun-0152 (3.7, 3.8): the cause-guess lines (StunGuessNotes). Owner side: a stun replayed here,
        // watched until stun_watch_until for our boss's own stun animation (from: the stunner). Copy side: when our
        // hit on the boss copy was last said as not ours, and since when the copy is off its owner's place or
        // animation (off_since; off_said_at: the last such line).
        std::uint64_t stun_watch_until = 0;
        std::uint8_t stun_watch_from = 0;
        // fix-phantom-ganon-rally-0152: when each other player last sent a rally ball of our boss back, and whether the
        // stun that came (stun_in_*) and the one being watched are such a ball's.
        std::map<std::uint8_t, std::uint64_t> ball_back_at{};
        bool stun_in_ball = false;
        bool stun_watch_ball = false;
        // fix/boss-rally-fable-0152: what is watched. 0: a replayed stun. 1: his own knock-down move was asked (did he
        // fall?), 2: asked a second time. 3: another player's returned ball reached him in our game (he must bat it
        // back or fall).
        std::uint8_t stun_watch_kind = 0;
        // (kind 3) what he played as the ball reached him, until he plays another: the last leg's parry is no answer.
        std::string stun_watch_was{};
        std::uint64_t not_ours_said_at = 0;
        // boss-group-hits: our copy of a boss was hit and the hit names nobody of ours; and our last shot's end at him.
        std::uint64_t unread_hit_at = 0;
        std::optional<coop::protocol::HitRecord> unread_hit_record;
        std::optional<coop::protocol::Vec3> unread_hit_place;
        std::uint64_t own_shot_end_at = 0;
        std::uint64_t off_since = 0;
        std::uint64_t off_said_at = 0;
        std::deque<Received> received;  // the owner's samples, oldest first
        // design-boss-copies-0152 P0: PlayWish started, started_age_ms and place_time of `wish`, made from the sample
        // `shown` (one of `received`) for a copy whose place is shown at the owner's time `place_time`.
        void NotePlayStart(const Received& shown, std::uint64_t place_time, PlayWish& wish) const;
        // design-sync-smoothness-0152 P3: how its drawn place takes up a jump of its owner's (Poses; drawing only).
        mutable coop::presence::blend::JumpBlend blend;
        // design-sync-smoothness-0152 P0: when our game first saw it (Tick; 0: made from a message), and whether its
        // owner's first sample came or it was ours (the "first sample after seen" count, coop_smooth_stats.h).
        std::uint64_t seen_us = 0;
        bool sampled = false;
        bool first_cleared = false;  // S0: a sample had come, the news of its first owner threw it away
        // A hurt asked of the game: drops up to this much are not our hits.
        std::int32_t hurt_left = 0;
        std::int32_t hurt_target = 0;
        std::uint64_t hurt_until = 0;
        // fix-boss-life-late-parts-0152 (a boss or its part): each hurt asked in this wait, the life after it and when
        // its own wait ends. hurt_until starts anew with every hit, so in a combo no life came until its last hit.
        struct HurtStep {
            std::int32_t life = 0;
            std::uint64_t due = 0;
        };
        std::vector<HurtStep> hurt_steps;
        std::int32_t hurt_given = 0;  // what the last of them gave to the Life step in this wait (LifeWrite::again)
        // A boss copy with less life than its owner's: since when (0: not so), see kLowLifeUs.
        std::uint64_t low_since = 0;
        // The owner's life that raise asked for (0: none, or the copy reached it): asked once, also while not taken.
        std::int32_t low_raised_to = 0;
        // A hurt written as life after the wait: a late fall of up to this
        // much is the game taking that same hit.
        std::int32_t late_left = 0;
        std::uint64_t late_until = 0;
        // Our enemy's killing hit, given to its game after the wait (never written): said dead only once the walk
        // reads its life at 0 before this time (its game took it); a lost kill leaves it alive.
        std::uint64_t kill_given_until = 0;
        bool split_said = false;  // "dead here, owner alive after the resends" noted once
        // fix-lost-kill-split-0143: when our kill claim went (an OBJECT_REMOVE dead after the resends); 0: none.
        std::uint64_t claim_at = 0;
        // With life events (SetLifeEvents). step_new: the game's hits
        // since the last Tick; step_wait: hits whose fall is not seen yet;
        // loose: a fall no hit explained yet; step_given: what we put
        // through the step ourselves; step_rest: this Tick's unexplained fall.
        std::int32_t step_new = 0;
        std::int32_t step_wait = 0;
        std::uint64_t step_wait_until = 0;
        std::int32_t loose = 0;
        std::uint64_t loose_until = 0;
        std::int32_t step_given = 0;
        std::uint64_t step_given_until = 0;
        std::int32_t step_rest = 0;
        std::int32_t step_given_took = 0;  // fix-copy-asleep-hit-doubled-0144: this Tick's part of the fall step_given took
        // fix-boss-refill-hits: of step_wait, what came while a boss copy stood below its owner's life (StepHits).
        std::int32_t step_behind = 0;
        // fix-boss-held-hit-0144: what the held Life step cut (GameHeld), not yet paid (waits for own_hit_at).
        std::int32_t held_cut = 0;
        std::uint64_t held_until = 0;
        // When a hit of ours that crossed a hand-over gave a boss its death (death_given; not its old owner's word).
        std::uint64_t death_by_hit_at = 0;
        // Owner side: life a copy bomb's blast took here (BlastNear).
        std::int32_t blast_credit = 0;
        std::uint64_t blast_until = 0;
        // Owner side: life a DAMAGE from another game took; a copy blast
        // that comes after it (the copy went off at the remove, one network
        // delay late) gives that much back, so the bomb hits once.
        std::int32_t damage_debit = 0;
        std::uint64_t debit_until = 0;
        bool breakable = false;                 // coop_world.h
        bool reacts = false;                    // an enemy: hurts go through the game
        bool fish = false;                      // IsFish: the lure rules
        bool guard = false;                     // IsGuard: handed over on a reaction
        bool npc = false;                       // Npc_: claimed by our event (issue 200)
        bool play_frame = false;                // PlaysByFrame
        CoopNpcAnim::Loop frame_loop;           // its owner's animation loop, from the samples (play_frame)
        // design-boss-copy-smooth-0151 P1: a boss's other slots' loops (slot index, loop), from the samples.
        std::vector<std::pair<std::uint8_t, CoopNpcAnim::Loop>> slot_loops;
        std::uint64_t event_until = 0;          // flagged by our event until then
        std::uint64_t own_event_until = 0;      // ... by our own Link's event (S2: sent as object_state::in_event)
        std::uint64_t owner_event_until = 0;    // a copy: its owner's samples say its owner's event binds it (S2)
        PartnerWhy event_why = PartnerWhy::none; // ... and why (row 97)
        std::optional<bool> event_member;       // Seen::event_member, the last walk (row 97)
        bool refused = false;                   // Seen::refused, the last walk (design-pause-run-v2 phase 3)
        std::optional<bool> sensor_in_area;     // Seen::sensor_in_area, the last walk (row 138(8))
        std::uint64_t sensor_until = 0;         // claimed by our Link in its area until then (row 138(8))
        std::uint64_t talk_until = 0;           // claimed by our Link within kTalkClaimM until then (row 711)
        std::uint64_t own_ai_at = 0;            // its own AI's play put back last (NoteTakeover, any kind)
        coop::protocol::Vec3 first_position{};  // where it was first seen
        std::uint64_t spawned_us = 0;           // row 348: when we shared it as our run-time spawn (0: never)
        int missed = 0;                         // walks in a row without it
        std::uint64_t deleted_until = 0;        // GameDeleted: gone at the first miss until then
        bool game_deleted = false;              // ... and the game's own request, not one of ours (Left)
        // Chasing our Link (NoteDrift): the run of steps towards it.
        std::uint64_t chase_first = 0;
        std::uint64_t chase_last = 0;
        std::uint64_t chase_until = 0;
        // Issue 132: the animation it was first seen in (an owned enemy at rest).
        std::string rest_animation;
        std::uint64_t woke_at = 0;  // left its rest animation (0 = resting)
        std::uint64_t took_over_at = 0;  // issue 157: its own AI's play put back (NoteTakeover)
        std::string took_over_name;      // ... and what it was (a guard's, issue 191)
        std::uint64_t brain_want_at = 0; // issue 101: its own brain asked for another phase (NoteOwnBrainWant)
        std::uint64_t starter_claim_at = 0;  // fix-gohma-one-starter-0152: claimed as its cutscene's starter since (0: not)
        bool starter_claim_said = false;     // ... and "not given" was said
        std::uint64_t event_left_at = 0; // fix-gohma-second-in-0152: our event last ran, not back in its wait since (0: is)
        std::uint64_t own_find_at = 0;   // fix-gohma-start-0144: a boss copy's own AI left its owner's wait (NoteOwnFind)
        std::uint64_t owner_anim_since = 0;  // the owner's animation (base name) is this one since
        // Row 392: `received` holds only our hand-over stand-in (where the copy stood here when it changed hands),
        // until the new owner's first real sample; one stamped no later than the stand-in replaces it.
        bool received_seed = false;
        std::optional<KeptPlay> kept_play{};  // S5: with that stand-in (none: nothing was shown)
        // Our own hit took its life to 0 here (the DAMAGE resend's mark).
        std::uint64_t killed_at = 0;
        // fix-discord-u16-b1-3 (BossesWithPartsDying): read alive (life > 0) on our walk once, and when our walk
        // then first read it at life 0 (0: not since it was last alive). A part that is at 0 from its start here
        // (Meg's dummies, Gohma's eggs) never died here.
        bool walk_alive = false;
        std::uint64_t walk_zero_at = 0;
        // Issue 133: resends of a DAMAGE for a copy we killed here, and when
        // its owner said it died (OBJECT_REMOVE dead; 0 = not said).
        int resent = 0;
        std::uint64_t dead_at = 0;
        // review-dc-0118: the player whose game said it died (its owner then; the remove's sender if no owner was
        // named to us). The dead ObjectRemove forgets the owner, and a room event's kept last kill still needs it.
        std::uint8_t death_owner = 0;
        bool owner_life_zero = false;  // its owner's samples said life 0 (OwnerSaysDead); a boss's: for kZeroLastUs
        // design-boss-zero-life-lasting-0142: a boss copy's wait for a lasting 0: the stamp of the first 0 sample of
        // this run and of the newest one (0: no 0 sample since the owner's life was last above 0).
        std::uint64_t owner_zero_since_us = 0;
        std::uint64_t owner_zero_last_us = 0;
        bool owner_zero_waiting = false;
        std::int32_t boss_stand_in_life = 0;   // a boss copy: the owner's life its stand-in hit was replayed for (once each)
        std::optional<std::int32_t> owner_life;  // its owner's last life, from the owner's samples (KeepBossLives)
        bool owner_life_rose = false;  // a boss copy: its owner's life went back up (a refill) and ours has not followed yet
        // fix-boss-refill-hits: the same rise, kept until our life reads level with the owner's (owner_life_rose is
        // dropped when the raise is asked; the copy is behind until its game took it). Only a rise of the owner's
        // life marks a copy behind: one below it by our own hit not yet in the owner's samples is not.
        bool refill_behind = false;
        // design-copy-most-life-0142 P0 (count only): a boss copy's owner's most life, from its samples (component
        // 16 max), and since when it differs from the copy's own most (0: level); most_noted: said once for it.
        std::optional<std::int32_t> owner_max;
        std::uint64_t most_differs_since = 0;
        bool most_noted = false;
        // P1: the most asked (0: none on its way) and when, the tries (a write the game put back), stopped after
        // kMostTries put back (P0's count goes on).
        std::int32_t most_asked = 0;
        std::uint64_t most_asked_at = 0;
        std::uint8_t most_tries = 0;
        bool most_given_up = false;
        bool death_given = false;      // a dying copy boss's remaining life went to its own Life step (once)
        // fix-jabu-jellyfish-unstick-crash-0143: a boss part's death decided here (its life given to its own Life step, or
        // its owner's dead remove written) while it still reads alive: its boss is held from then (BossesWithPartsDying).
        std::uint64_t death_due_at = 0;
        // row 342 P3 / design-form-unlock-counts 2b: the players a KILL_CREDIT was sent to for its death. CreditKill
        // (the last hitter) puts in the first and only killer; the shared-kill fan-out (Flush) every other player in
        // the scene, each once (review x1: the killer's credit never blocks the fan-out).
        std::set<std::uint8_t> kill_credited;
        // boss-body-life: a boss part's killing hit its game refused while its owner's still lives here: its own
        // Life step holds a copy at 1 until then (CoopBossNative::HeldLifeStep): not given (said once).
        bool kill_held = false;
        bool held_said = false;        // rows 257/258: said once, held by its boss kHeldSayUs past the grace
        bool dead_now = false;  // a kill from before we came: deleted at once
        bool event_hold_said = false;  // A310: 'not deleted until that event ends' said (once per actor)
        bool copy_gone = false;  // A310: a copy its owner removed, off our walk (its record is done)
        bool quiet_gone = false;  // report 200: its owner killed it away from our Link's fight: deleted, no death
        // enemy-sync-3 (issue 133): our enemy, killed by another game's hit
        // that our game did not take, already said dead (OBJECT_REMOVE).
        bool dead_said = false;
        // fix-trial-p2-kills-count-0144: a run enemy (a rogue id) whose death is counted (NoteRogueDeath): the walk's
        // made list takes it as died, not lost (no re-queue of a killed enemy).
        bool rogue_death_said = false;
        bool tallied = false;  // counted as a fallen enemy (TallyDeath)
        // An egg we own that a hatchling came out of: when it leaves the
        // walk, OBJECT_REMOVE reason gone goes out for it.
        bool hatched = false;
        // Set when a sibling's larva was matched to this egg first (HatchedSibling): that egg's mark, so that as many
        // larvae as eggs are extra ones. Else its id says it.
        std::optional<bool> extra;
        bool Extra() const { return extra.value_or(IsExtra(id)); }
        // boss-sync-2 (issue 178): a hatchling our own game hatched out of a
        // copy of another game's egg (when our game saw it hatch, 0: none).
        // It stays: the owner's hatchling, when its OBJECT_SPAWN comes, takes
        // this one as its copy instead of a second one being made; none within
        // kOwnHatchWaitUs: it is ended (one larva per game).
        std::uint64_t own_hatch_us = 0;
        // Issue 150: a boss copy whose own game stunned it (a DAMAGE of 0 is
        // due), and when that last went out.
        bool stun_due = false;
        std::uint64_t stun_at = 0;
        std::uint64_t stun_covered_at = 0;  // fix-528 phase 1: the stun_at its cover was counted for (stuns_covered)
        // Row 169: the stun this copy plays began in its own game (read at its first stun walk, issue 150's
        // reading), so it is told every walk while it plays (TakeOwnStuns). A stun begun as the owner's (the copy
        // played the owner's) never is, even when the owner's next sample leaves it a walk before the copy does.
        bool own_stun = false;
    };

    // One step of `o` towards our Link at `now_us` (NoteDrift).
    static void ChaseStep(Object& o, std::uint64_t now_us);
    bool StarterClaims(Object& o, std::uint64_t now_us);  // SetStarter's claim of this one, now
    static bool RestPlay(const Object& o, std::string_view name);  // row 167: see NoteTakeover
    static bool OwnerRests(const Object& o, std::string_view owner_anim, std::uint64_t now_us);  // kOwnerRestUs

    // Takes `o` down to `life`: a hurt when hurt is on, else a write.
    // The hits the game's Life step dealt o that count now (SetLifeEvents);
    // o.step_rest gets the part of `fell` that no step explains.
    // `behind`: a boss copy of another player's below its owner's life before this walk (fix-boss-refill-hits): the
    // part of its steps its own game cut (o.step_behind) counts too, at once when held at 1, else when the wait ends.
    std::int32_t StepHits(Object& o, std::int32_t fell, std::int32_t life, std::uint64_t now_us, bool behind = false);
    // The held cut (GameHeld) that goes to the owner in this walk (0: none, still waiting, or not to be sent).
    std::int32_t OwedHeld(Object& o, bool own_hit, std::uint8_t self, std::uint64_t now_us);
    // Counts `owed` (a cut part of a behind copy's step) as our hit, said once per count (BehindHits).
    std::int32_t OwedBehind(Object& o, std::int32_t owed, std::int32_t life);
    // Rows 257/258: a boss's part (Barinade's jellyfish) whose boss is still alive here is never deleted from
    // outside after kDeadGraceUs: its boss holds it (a jellyfish stuck to Barinade, unstuck in her next phase),
    // and a part deleted under it is a null write in the boss's own code. Its own death ends it. Returns that boss
    // (nullptr: not held).
    const Object* HeldByItsBoss(const Object& o) const;
    // design-enemy-sync phase 4 (step 3): the stuns other games said to us (DAMAGE 0) whose kStunReplayUs is over:
    // replayed on our own enemy when it is still ours and no hand-over is pending, else dropped (Apply).
    void ReplayStuns(std::uint8_t self, std::uint64_t now_us, std::vector<LifeWrite>& writes);
    // design-boss-weak-points-0153 phase 2: another player's shot that ended at our own boss's weak bone is one hit of
    // that shot's kind for our game's damage step, which judges it (shut or open). One per shot; a DAMAGE of the same
    // player within CoopWeakPoint::kSameHitUs is the same hit. Not while the boss is stunned (his hits then go as before).
    void JudgeShots(std::uint8_t self, std::uint64_t now_us, std::vector<LifeWrite>& writes);
    // Where player `number` stands, when heard lately.
    std::optional<coop::protocol::Vec3> PlaceOf(std::uint8_t number, std::uint64_t now_us);
    // fix-boss-stun-0152: the stun animation a boss or part shows as last read, its own or its boss's (a hit on
    // Barinade's part stuns Barinade); empty: none.
    std::string StunShownBy(const Object& o) const;
    // A returned ball's stun of it is on its way or watched (an arrow's or a sword's does not count).
    static bool BallStunOpen(const Object& o);
    // fix-boss-stun-0152 (3.7, 3.8): the cause-guess lines for a boss's stun and a boss copy off its owner.
    void StunGuessNotes(Object& o, const Seen& s, std::uint8_t self, std::uint64_t now_us);
    static std::string OwnerAnimationNow(const Object& o);  // its owner's newest sample's animation ("" none)
    void Lower(Object& o, std::int32_t life, std::uint64_t now_us, std::vector<LifeWrite>& writes,
               std::uint8_t hitter,
               const std::optional<coop::protocol::Vec3>& hit_at = std::nullopt,
               const std::optional<coop::protocol::HitRecord>& record = std::nullopt);

    // A boss copy takes `owner_life` (its old owner's last life): raised (heal) or lowered (direct) through its
    // own Life step, never a write. False when it is no boss, has no life read, or the lives agree.
    bool TakeOwnerLife(Object& o, std::int32_t owner_life, std::vector<LifeWrite>& writes, std::string_view why);
    // fix-boss-life-late-parts-0152: `life` (its owner's) to a boss copy's own Life step. replay_over: the replay it
    // stands in for can no longer land (LifeWrite::replay_over), and its hurt still waits.
    void GiveOwnerLife(Object& o, std::int32_t life, std::uint64_t now_us, std::vector<LifeWrite>& writes,
                       bool replay_over);
    // A boss's hurts of this wait whose own time is over, while later ones still wait.
    void GiveOldHurts(Object& o, std::uint8_t self, std::uint64_t now_us, std::vector<LifeWrite>& writes);

    // enemy-sync-3 (issue 133): an enemy we own whose life was written to 0
    // (another game's hit our game did not take, or hurt off) may stand on
    // at life 0. Said dead to the others now, deleted here kDeadGraceUs
    // later if its own death has not taken it by then.
    // An object's life 0 read as its death: always, but for a split enemy (SplitsAtZero) whose brood still lives.
    bool ZeroIsDeath(const Object& o) const;
    // Row 172: every member of the root's brood (this split) died (and it has one).
    bool BroodDone(const coop::protocol::ObjectId& root) const;
    // Row 172: the members of a split enemy's group that leave this walk dead, counted before any leave is judged.
    void NoteBroodDeaths(const std::map<std::uint64_t, const Seen*>& now_seen);
    // Row 175: `own` (its own animation, seen in a walk or by the Mover) is its own death here (o.own_death_at),
    // and a painting's death here goes to its owner (PictureDeathHere).
    void MarkOwnDeath(Object& o, std::string_view own, std::uint64_t now_us, std::uint8_t self);
    // fix-forest-painting-enemies-0144: a painting's Poe killed in another game dies here by its own death.
    void StartPictureDeath(Object& o, std::uint64_t now_us, const char* why);
    // design-boss-copies-0152 P2, the one shown time. ShownAt: which of an actor's samples (not empty) is shown at `t`:
    // the owner's newest at or before it, else its oldest (a copy just joined, or just handed over: a stand-in is
    // passed over while there is a real one). ShownState: that sample for a copy's verbs, orders and look (OnShownTime);
    // nullptr: the newest state (`*_in`) is the one to take. OwnerAnimationLike: the name of an owner's animation `like`
    // says yes to that the copy still shows or is to show, else the newest one's (empty: none).
    // OnShownTime: a boss or part; any other copy its owner animates (S2). ShownTime: of those it never goes back under one owner (its delay grows in steps, the server clock is
    // set right): shown again, an older sample would play the animation before again, and the order tables would take
    // its lower count for a new owner's and put the newest orders in twice.
    std::uint64_t ShownTime(const Object& o, std::uint8_t owner, std::uint64_t now_us) const;
    static std::size_t ShownAt(const Object& o, std::uint64_t t);
    bool OnShownTime(const Object& o) const;
    // S2: which sample Plays and ShownState show with `shown` reached: the owner's answer to a hit of ours on a plain copy (its first
    // hit reaction after it) from the moment it comes, held at its start until its place is reached; else `shown`.
    std::size_t AnswerAt(const Object& o, std::uint8_t owner, std::size_t shown) const;
    const Received* ShownState(const Object& o, std::uint8_t owner, std::uint64_t now_us) const;
    // S4. HurtSince: the time of the first sample of the hit reaction sample `at` shows (0: it shows none).
    // NoteOwnFlinch: our game's own hit left `life` on it: may its own flinch be shown?
    static std::uint64_t HurtSince(const Object& o, std::size_t at);
    void NoteOwnFlinch(Object& o, std::int32_t life, std::uint64_t now_us) const;
    std::string OwnerAnimationLike(const Object& o, std::uint8_t owner, std::uint64_t now_us,
                                   const std::function<bool(std::string_view)>& like) const;
    void NoteStanding(const Object& o);  // scrub-owner-change-0152 (TakeOursStanding)
    // fix-trial-p2-kills-count-0144: a rogue id's death, said by any game: one kill of the run (once per id).
    void TallyDeath(Object& o);
    void NoteRogueDeath(Object& o);
    void DeadByWrite(Object& o, std::uint16_t epoch, std::uint64_t now_us,
                     std::vector<coop::protocol::Message>& send, const char* why);
    // Row 342 P3: another player's DAMAGE took our enemy `o` to 0 (its death runs here, so only our kill record goes
    // up): KILL_CREDIT to `killer`, once per object, for an Enemy_ actor only.
    void SendCredit(std::uint8_t player, const std::string& enemy, std::vector<coop::protocol::Message>& send) const;
    void CreditKill(Object& o, std::uint8_t killer, std::uint8_t self, std::vector<coop::protocol::Message>& send);
    // design-form-unlock-counts 2b: every Enemy_ object of the walk into the count gate's table (ours or a copy).
    void PublishKillGate(std::uint8_t self) const;
    // design-form-unlock-counts 2b: our enemy died here: a shared kill (SharedKill) a player's hit made goes to every
    // player in our scene (each once) and to us when our own count was refused.
    void ShareKill(Object& o, std::uint8_t self, std::uint64_t now_us, std::vector<coop::protocol::Message>& send);

    void Flush(std::uint8_t self, std::uint64_t now_us, std::vector<Object>& gone,
               std::vector<coop::protocol::Message>& send);
    void Apply(std::uint8_t self, std::uint64_t now_us, std::vector<coop::protocol::Message>& send,
               std::vector<LifeWrite>& writes);
    coop::protocol::ObjectState StateOf(Object& o, std::uint64_t now_us);
    // gohma-larva: a fresh hatchling next to an egg we own (eggs_, or one
    // still on the walk, then marked hatched). Sends the egg's OBJECT_REMOVE
    // when it already left. True: the hatchling is ours to share. `extra`: out of an extra egg (kExtraBit).
    bool Hatch(std::uint8_t self, const Seen& s,
               std::vector<coop::protocol::Message>& send, bool& extra);
    // gohma-sync: an egg of ours still on the walk, marked hatched, near `at`.
    Object* HatchedSibling(std::uint8_t self, const coop::protocol::Vec3& at);
    // boss-larva-0116: an egg id whose hatch this game shares when it owns it
    // (placed, or made: a boss laid it); its owner is checked by the caller.
    static bool HatchIsOurs(const coop::protocol::ObjectId& id);
    // boss-larva-0116: a made egg we own left the walk alive: its remove
    // (unless already sent), then eggs_ or its matched sibling freed.
    void EndMadeEgg(std::uint8_t self, const Object& o, std::uint16_t epoch, std::uint64_t now_us,
                    std::vector<coop::protocol::Message>& send, bool remove);
    // boss-sync-2 (issue 178): a fresh hatchling next to a copy of another
    // game's egg (still on the walk, or gone alive at most kHatchWindowUs
    // before, copy_eggs_): our game hatched it through its own AI.
    bool CopyHatch(std::uint8_t self, const Seen& s, std::uint64_t now_us) const;
    // The hatchling our game hatched out of a copy egg near `at` that no
    // owner's hatchling took yet (at most kOwnHatchWaitUs old), or null.
    Object* OwnHatchling(const coop::protocol::Vec3& at, std::uint64_t now_us);

    // A rolled enemy another game decided, from its OBJECT_SPAWN.
    struct Decided {
        coop::protocol::ObjectId id;
        std::string name;
        coop::protocol::Vec3 position{};
        std::uint64_t got_us = 0;
        std::uint64_t address = 0;  // once the director made it and it was seen
        bool removed = false;
        // Our copy left the walk dead (life 0 or a death animation): the
        // director must not make it again (issue 124).
        bool dead = false;
        // Row 348: our own spawn of the same name that this one stands for (deleted here), at most one, and
        // where its maker made it (position moves with the copy).
        std::uint64_t twin = 0;  // kTwinRetired once that actor left our walk (the game may reuse the address)
        coop::protocol::Vec3 spawned_at{};
        // design-child-ids-0142 phase 1: its maker slot (component 37), and whether our own actor in that slot was
        // bound to it (then the director never makes it: Creates).
        std::optional<coop::protocol::ObjectSlot> slot;
        bool slot_bound = false;
        bool replaced = false;  // A336: slot_bound, and the director made one by name before (EnemyCopy::replaced)
        bool said_dead = false;  // its owner's remove said dead (HolderSleeps: not put back to sleep)
        // larvae-targets-2: the director's copy of it was on our walk: the wait for our own maker's slot is over.
        bool by_name = false;
        // fix-gohma-larvae-invisible-0152: its maker is gone here, so nothing of ours fills its slot any more
        // (EndSlotWaits): made by name at once. Kept once set: a copy asked for is not taken off the list again.
        bool maker_gone = false;
        // fix-boss-life-late-parts-0152: our own maker had its time to fill the slot (EndSlotWaits). Kept once set.
        bool slot_waited = false;
        bool slot_filled = false;         // our own maker did make it once (its actor went since)
        std::uint64_t maker_here_us = 0;  // since when that maker stands here, not dying (0: it does not)
        // fix-spawn-grief-0144 (review-0144-bj): made from another game's announce of a placement we lacked (a late
        // encounter, a Gold Skulltula): what its owner's announce cap counts.
        bool announced = false;
        // fix-trial-guest-pot-breaks-landing-0152 (RemakeProp): a pot's copy that broke with nobody's hit: how often it
        // was made again, and not before when.
        std::uint8_t prop_remakes = 0;
        std::uint64_t prop_wait_us = 0;
    };
    // design-child-ids-0142 phase 1: what a fresh child with a slot read is (SlotCallOf).
    enum class SlotCall { none, bind, share, hold, refuse };
    SlotCall SlotCallOf(std::uint8_t self, const Seen& s, std::uint64_t now_us, std::uint64_t& key,
                        std::optional<coop::protocol::ObjectSlot>& slot);
    bool child_slots_on_ = true;  // SetChildSlots (LICHII_COOP_CHILD_SLOTS=0 off until phase 2)
    std::map<std::uint64_t, std::uint64_t> slot_bound_;       // our actor in an announced slot -> decided key
    // fix-boss-life-late-parts-0152: the parts (holder's name hash, kind) our own copy of the maker stood there and did
    // not make within kSlotWaitUs. Kept over a scene change: it is a fact about the kind, not about one actor.
    std::set<std::pair<std::uint32_t, std::string>> slot_unfilled_;
    std::map<std::uint64_t, std::uint64_t> slot_first_seen_;  // a copy maker's own fill held -> first seen
    std::set<std::uint64_t> slot_replaced_;  // A336: made by name, replaced by our late maker's own, till it is gone
    std::set<std::uint64_t> word_dead_;  // design-drop-owner-roll P1: told dead by another game's OBJECT_REMOVE dead
    // Row 348: another game's spawn stands for our fresh one `s` (IsRunTimeSpawn): true, and it is taken.
    bool SpawnTwin(const Seen& s, std::uint64_t now_us);
    static constexpr std::uint64_t kTwinRetired = ~std::uint64_t{0};
    std::uint8_t DeciderOf(std::uint8_t self, std::uint64_t now_us) const;
    // The game that keeps a roll that rose at `at`: the lowest player number in
    // our scene whose Link is within kRollNearM of it (or whose place we do not
    // know), else us.
    std::uint8_t RollerFor(std::uint8_t self, const coop::protocol::Vec3& at, std::uint64_t now_us) const;
    // The owner of the nearest `maker` within kMinionReachM of `at` (0: none known).
    std::uint8_t MinionOwner(std::string_view maker, const coop::protocol::Vec3& at) const;
    // fix-527-boss K4: that nearest `maker` (MinionOwner's) was ours until the owner news Applied in the walk just
    // before this one: an add it laid as ours is first seen now. Only this ONE walk (a copy's own add later is refused).
    bool MinionMakerJustLost(std::string_view maker, const coop::protocol::Vec3& at) const;
    std::uint64_t walk_ = 0;  // fix-527-boss K4: Ticks so far (raised at each Tick's start)
    std::set<std::uint64_t> being_made_;  // SetBeingMade
    std::set<std::uint64_t> queued_;      // SetBeingMade
    // fix-brain-root-null-c9a58-0152: a placed enemy whose owner's game has another kind of enemy at its id (a
    // randomizer seed or a mod on one side only): id -> the owner's kind (component 43). Ours of another kind is off the
    // walk (not shared: our own game's, its own AI), until an owner with our kind sends, that owner is quiet for
    // kEncounterStaleUs (it left: the games with our kind, all off its presence, share it among them again) or the
    // scene ends. Dead there: kept off (listed again, the server would say ours dead too).
    struct OtherKind {
        std::uint32_t kind = 0;
        std::uint64_t heard_us = 0;  // its last sample (an owner sends one each kStillEveryUs at least)
        bool dead = false;
    };
    std::map<coop::protocol::ObjectId, OtherKind> other_kind_;
    // The owner's state says another kind than our `o`: no longer shared (true; `o` is gone from objects_).
    bool LeaveOtherKind(const Object& o, const coop::protocol::ObjectState& state, std::uint64_t now_us);
    std::map<coop::protocol::ObjectId, std::uint64_t> lost_ours_;  // K4: boss id -> the walk_ our ownership ended in
    // Eggs we owned that left the walk alive, waiting kHatchWindowUs for the
    // hatchling that came out of them.
    struct Egg {
        coop::protocol::ObjectId id;
        std::uint16_t epoch = 0;
        coop::protocol::Vec3 position{};
        std::uint64_t at = 0;
        // boss-larva-0116: an egg our boss laid (made): its OBJECT_REMOVE went
        // as it left, so no second one and no listing.
        bool removed = false;
        bool extra = false;  // ExtraEgg: its larva is an extra one too
    };
    std::vector<Egg> eggs_;
    // churn-b: placed objects off the walk without a delete request (SetDeleteEvents).
    struct Away {
        coop::protocol::ObjectId id;
        std::uint64_t address = 0;
        std::uint64_t until = 0;
        std::string name;
        coop::protocol::Vec3 position{};  // where it was last seen (Left)
        std::uint64_t since = 0;          // when it left (kAwayEventMaxUs)
        bool split = false;               // row 172: a split enemy that left at life 0 (dead when its brood is)
        bool held_said = false;           // sweep-fix-b2: its "still in our game" note was logged
        bool deleted = false;             // fix-527-boss K2: our game deleted it (at our room change / event): not held
    };
    std::vector<Away> away_;
    // fix-enemy-double-on-return-0152: an enemy with no placement hash that went by its order in the scene
    // (SceneSpawnId) and left our walk alive, by its address. Our game may only have put it to sleep: the same actor
    // back on the walk goes on by the id it had, as a placed one does by its hash. A new id made it a second enemy
    // for a player who had stayed beside theirs.
    struct Slept {
        CoopActorLive::Body body{};
        coop::protocol::ObjectId id{};
        std::string name{};
        bool dead = false;  // it left dead: alive again, a spawner used the same actor for its next enemy, a new one
    };
    std::map<std::uint64_t, Slept> slept_;
    // The id the actor `s` had before it slept (nullopt: none, or another actor there now); forgotten once asked.
    std::optional<coop::protocol::ObjectId> WokeAs(const Seen& s);
    std::map<std::uint64_t, std::uint32_t> away_held_;  // sweep-fix-b2: SetAwayHeld
    // log-spam-0140 (owner rc0130 game B: 15401 "away ... owner kept" lines, ~300 a minute): the game takes a far NPC
    // (its far stand-in) off the walk's list and back about once a second, so each return made a fresh Away and its
    // note again. The held state each id was last said with, for the scene: said again only when it changes, or after
    // the id left for good (gone) and is away once more.
    std::map<coop::protocol::ObjectId, std::uint32_t> away_said_;
    // Row 175/176 (run 20261119-233327): an away object still off the walk after kAwayKeepUs with no delete request
    // is told gone (left), but our game still has it (a Poe sister vanishes for longer in her fight). Its id is kept
    // here until it comes back, our game deletes it (GameDeleted), the scene changes or kStillOursUs: meanwhile
    // its new owner's OBJECT_SPAWN makes no encounter copy here (HoldEncounters), which made a second Amy.
    std::vector<Away> still_ours_;
    bool delete_events_ = false;
    // enemy-left-0116: enemies of ours the game deleted with no death read,
    // listed until their OBJECT_REMOVE `gone` goes out (kLeftWaitUs).
    struct Left {
        coop::protocol::ObjectId id;
        std::uint64_t address = 0;
        std::uint64_t deleted_at = 0;
        coop::protocol::Vec3 position{};
        std::string name;
    };
    std::vector<Left> left_;
    std::vector<std::uint64_t> game_deletes_;  // when the game's own delete requests came (kDeleteBurstUs)
    // An enemy of ours that the game's own delete request ends for good (Left).
    bool LeavesForGood(std::uint8_t self, const coop::protocol::ObjectId& id, std::string_view name,
                       std::uint64_t address, const coop::protocol::Vec3& position) const;
    // boss-sync-2: copies of other games' eggs that left our walk alive (our
    // game hatched them), for CopyHatch.
    std::vector<Egg> copy_eggs_;
    std::uint64_t hatched_count_ = 0;
    std::string scene_;
    std::uint64_t scene_since_ = 0;  // server time of the scene's first walk
    std::uint64_t holder_ = 0;  // SetHolder
    std::optional<coop::protocol::Vec3> player_;
    struct LinkHit {  // row 230 (NoteOurLinkHit)
        coop::protocol::Vec3 from{};  // the attacker's place
        std::array<std::uint32_t, coop::protocol::kStrikeKindWords> kind{};
        std::int32_t took = 0;
    };
    std::vector<LinkHit> link_hits_;
    std::vector<LinkStrike> strikes_;
    std::optional<std::array<std::uint32_t, coop::protocol::kStrikeKindWords>> scream_kind_;  // (ScreamKindSeen)
    bool in_event_ = false;  // issue 200: SetEvent
    std::vector<TalkNote> talk_notes_;  // row 711: TakeTalkNotes
    std::uint64_t event_end_ = 0;  // when the last event here ended (SetEvent)
    bool event_ours_ = false;  // G1: our Link is in it (SetEvent's ours)
    int our_room_ = -1;  // fix-527-boss K2: SetOurRoom (-1: not known)
    EntryCounts entry_counts_;  // fix-527-boss phase 1
    static constexpr std::size_t kRoomChangesKept = 4;
    std::vector<std::uint64_t> room_changes_;  // fix-527-boss K2: when our room index last changed (SetOurRoom)
    // Row 97: why `o` is our running event's partner now (none: it is not):
    // it is an event member in our Link's event (member); it has no event member component and its
    // own AI asked for another animation since the event began, within
    // kEventNpcM (own_ai); a townsperson within kEventNpcM (issue 200).
    PartnerWhy EventPartnerWhy(const Object& o) const;
    // A boss or its part that is an event member in our Link's event: it keeps its owner (never claimed), but that
    // event plays and places it here, so it gets neither its owner's animation (Plays) nor its place (Poses) while the
    // event runs. A refused one too: it can be refused before it joins; the member test is the game's own.
    bool ActsInOurEvent(const Object& o) const;
    // A310: the actor at `address` is an event member of the event that runs here: it is not deleted from outside until
    // that event ends (the event waits on its members). Any kind, at any distance; the director's copies too (Creates).
    bool HeldByOurEvent(std::uint64_t address) const;
    // The director's copy at `address` was removed by its owner: it goes, now or when our event ends.
    bool CopyGoing(std::uint64_t address) const;
    static bool OwnerEventKeeps(const Object& o, std::uint64_t now_us);  // S2: OwnerEventHolds
    std::uint64_t event_since_ = 0;  // row 97: when our event began (SetEvent)
    std::vector<coop::protocol::Vec3> lures_;  // our own cast lures (SetLures)
    std::vector<coop::protocol::FishLureEntry> fish_sent_;  // the last FISH_LURE
    std::uint64_t fish_at_ = 0;
    // One fish's FISH_LURE entry: how near our nearest lure is, hooked (ours,
    // within kLureHookM) or drawn (ours coming at it at kLureSpeed, or a copy
    // whose own AI swims at it: NoteDrift's chase steps).
    coop::protocol::FishLureEntry FishClaim(const Object& o, std::uint8_t self,
                                            std::uint64_t now_us) const;
    // The nearest of our lures to `at` (metres), or nothing with none.
    std::optional<float> LureDistance(const coop::protocol::Vec3& at) const;
    // chest-late-b: why a chest read the open idle when another's flag came (log only).
    std::string ChestAlreadyOpenWhy(const Seen& s, std::uint64_t now_us) const;
    std::vector<std::string> notes_;
    std::set<std::string, std::less<>> aim_none_said_;  // fix-owner-bounce-guard-0144: kinds said once a session
    std::vector<std::string_view> rally_makers_;  // row 211 (SetRallyMakers)
    std::map<std::uint64_t, Object> objects_;  // by actor address
    // design-boss-softlocks-0144 P3: the throne colours (ThroneColour) whose knuckle died in this scene visit (NoteThrones,
    // each Tick before the objects that left are dropped; Reset forgets them).
    std::set<std::string, std::less<>> throne_dead_;
    void NoteThrones();
    std::vector<std::uint64_t> ours_now_;     // copies that became ours (TakeOursNow)
    std::vector<std::uint64_t> ours_standing_;  // copies our AI runs now, that stood still (TakeOursStanding)
    std::vector<HandedState> handed_states_;  // design-boss-copies-0152 P2 (TakeHandedStates)
    // design-sync-all-0152 S5: the newest sample of an object from an owner we have not been told of yet (the two channels
    // do not keep the order). The news of that owner starts the copy anew, then takes it.
    static constexpr std::size_t kEarlySamplesMax = 512;
    std::map<coop::protocol::ObjectId, coop::protocol::ObjectSample> early_samples_;
    // Which of o's samples its animation is taken from now, and how old that one is where the copy is drawn.
    std::size_t PlayedAt(const Object& o, std::uint8_t owner, std::uint64_t now_us) const;
    static std::int64_t PlayAge(const Object& o, std::size_t at, std::uint8_t owner, std::uint64_t now_us);
    std::optional<KeptPlay> KeepPlay(const Object& o, std::uint8_t owner, std::uint64_t now_us) const;
    std::vector<std::uint64_t> own_stuns_;                          // row 169 (TakeOwnStuns)
    std::map<std::uint64_t, Decided> decided_;  // by director key
    // Report 99: late encounters other games announced that we lack, held
    // until our Link is near (IsLateEncounter). By id; first heard at got_us,
    // near since near_us (0: not near yet).
    struct Held {
        std::string name;
        coop::protocol::Vec3 position{};
        std::uint8_t owner = 0;
        std::uint64_t near_us = 0;
        std::uint64_t heard_us = 0;  // its OBJECT_SPAWN or last OBJECT_SAMPLE
        std::uint64_t sent_us = 0;   // design-sync-smoothness-0152 P2: the newest sample's stamp that set position
    };
    std::map<coop::protocol::ObjectId, Held> held_;
    // Report 99 review: placed ids whose copy (decided_) was killed here this
    // visit. Our own one with that id is the same enemy, dead. Forgotten once
    // used (our own one died), on a new OBJECT_SPAWN for it (a respawn) and
    // on a scene change.
    std::set<coop::protocol::ObjectId> copy_killed_;
    // Gold Skulltula placements taken (GoldTaken), this scene.
    std::set<std::uint64_t> gold_taken_;
    std::vector<GoldDeath> gold_deaths_;
    void HoldEncounters(std::uint64_t now_us);
    // fix-gohma-larvae-invisible-0152: ends the kSlotWaitUs wait of the children whose maker cannot fill their slot
    // here any more (Decided::maker_gone).
    // fix-boss-life-late-parts-0152: and the others' once their maker had its time (Decided::slot_waited).
    void EndSlotWaits(std::uint64_t now_us);
    // How long our own maker has to fill this child's slot before the child is made by name.
    std::uint64_t SlotWaitUs(const Decided& d, bool dying) const;
    // fix-placed-announce-burst-0151: live copies made here from that player's announces (HoldEncounters' cap).
    std::size_t AnnouncedCopies(std::uint8_t player) const;
    std::map<std::uint64_t, std::uint64_t> bound_;  // actor to director key
    // larvae-return: made ids of ours at the last Reset: the actor each was and its name.
    std::map<coop::protocol::ObjectId, std::pair<std::uint64_t, std::string>> was_ours_;
    std::uint64_t next_key_ = 1;
    std::uint64_t made_counter_ = 0;  // the last made id's number; starts at our WELCOME's time (SetMadeBase)
    struct MadeHere {
        std::string name;
        bool elite = false;
        bool raised = false;
        CoopRogueProp::Kind prop = CoopRogueProp::Kind::none;  // ShareProp
        bool fight = false;
        bool extra = false;  // ShareExtra
        bool drops = false;
    };
    std::set<std::uint64_t> minions_waiting_;              // SetMinionsWaiting
    std::map<std::uint64_t, MadeHere> share_made_;         // ShareMade, ShareRaised: actor to its name, until its first walk
    std::set<coop::protocol::ObjectId> rogue_ids_;         // IsRogue
    bool rogue_run_on_ = false;                            // SetRogueRun
    // fix-spawn-grief-0144: when each maker's refused made spawn was last noted (one note a minute per maker).
    std::map<std::uint8_t, std::uint64_t> spawn_guard_noted_;
    std::uint8_t rogue_arena_ = 0;
    std::vector<RogueDeath> rogue_deaths_;                 // TakeRogueDeaths
    std::vector<PropGone> props_gone_;                     // TakePropsGone
    // Those another game answers for that left our walk, till its OBJECT_REMOVE names who broke them (PropRemoved).
    static constexpr std::size_t kPropsLeftMax = 32;
    std::map<coop::protocol::ObjectId, PropGone> props_left_;
    // What a prop that left our walk was broken by, as our game knows it.
    PropGone PropLeft(const Object& o, std::uint8_t self) const;
    // A pot's copy left our walk broken, no player's hit is known on it and its owner never said life 0: his still stands.
    bool BrokeAlone(const Object& o, const PropGone& g) const;
    // Then the director makes it again where its owner's is now. False: often enough, or no copy of the director's.
    bool RemakeProp(const Object& o, std::uint64_t now_us);
    // One made by another game ended in ours, which answers for it: gone for everyone, never made here again.
    void SayPropEnded(const PropGone& g, std::uint16_t epoch, std::vector<coop::protocol::Message>& send);
    void PropRemoved(const coop::protocol::ObjectRemove& remove, std::uint8_t self, std::uint64_t now_us,
                     std::vector<LifeWrite>& writes);
    std::set<coop::protocol::ObjectId> rogue_dead_;        // (each id's death once)
    std::uint64_t samples_sent_ = 0;                       // SamplesSent
    std::uint64_t samples_in_ = 0;                         // SamplesIn
    std::uint64_t rogue_samples_in_ = 0;                   // RogueSamplesIn
    std::set<coop::protocol::ObjectId> rogue_ended_;       // RogueCounts: removed (sent or taken)
    // 6b: the rogue ids with a live object in our list (RogueCounts), and whether one is ours now.
    std::set<coop::protocol::ObjectId> LiveRogueIds() const {
        std::set<coop::protocol::ObjectId> live;
        for (const auto& [address, o] : objects_) {
            if (o.dead_at == 0 && !o.dead_said && rogue_ids_.contains(o.id) && !rogue_ended_.contains(o.id)) {
                live.insert(o.id);
            }
        }
        return live;
    }
    bool MadeRogue(const coop::protocol::ObjectId& id) const { return id.maker == self_ && self_ != 0; }
    std::uint8_t decider_ = 0;
    std::set<std::uint64_t> refused_;  // our own rolls, to delete
    // Those of refused_ their maker wakes again (HolderSleeps), with that maker.
    std::map<std::uint64_t, coop::protocol::ObjectId> refused_sleep_;
    bool BoundSleeper(std::uint64_t address, std::uint64_t key) const;   // one of slot_bound_ to put back to sleep
    bool SleeperOfOurs(std::uint64_t address, std::uint64_t key) const;  // ... whose boss is ours now
    void FreeSleepersOfOurs(std::uint8_t self);
    std::size_t refused_count_ = 0;
    // Row 231: when each boss minion name was last refused here (new actors only), and the names refused in a loop
    // (over kMinionLoopMax within kMinionLoopUs): logged once a scene, still refused.
    std::map<std::string, std::deque<std::uint64_t>, std::less<>> minion_refusals_;
    // fix-scene-stuck-partner-0152: the running event's own cast: asked and not seen yet (name, when); seen (address,
    // name and when asked). Both end with the event and the scene.
    struct CastActor {
        std::string name = {};
        std::uint64_t asked_us = 0;
    };
    void ForgetEventCast(std::uint64_t now_us, std::uint64_t age_us) {
        std::erase_if(event_cast_asked_, [&](const auto& a) { return now_us >= a.second + age_us; });
        std::erase_if(event_cast_, [&](const auto& c) { return now_us >= c.second.asked_us + age_us; });
    }
    bool IsEventCast(const Seen& s, std::uint64_t now_us);
    // Another game's enemy of this name, announced and being made here at that place, not yet bound.
    bool AnnouncedHere(const Seen& s, std::uint64_t now_us) const;
    std::vector<std::pair<std::string, std::uint64_t>> event_cast_asked_;
    std::map<std::uint64_t, CastActor> event_cast_;
    std::set<std::string, std::less<>> minion_loop_;
    // Row 232: the bosses whose summoned piece we own holds our Link now (GrabbingSummoner), as last told.
    std::set<std::string, std::less<>> grabbing_;
    // Each other player's scene and the server time of its latest sample
    // (guarded by inbox_mutex_: PLAYER_SAMPLE comes too often for the inbox).
    std::map<std::uint8_t, std::pair<std::string, std::uint64_t>> scenes_;
    // design-sync-smoothness-0152 P2: each player's newest PLAYER_SAMPLE taken for scenes_ and places_ (with them).
    std::map<std::uint8_t, coop::protocol::SampleTime> newest_player_;
    // Where the other players stand (same guard), with the sample's server time.
    std::map<std::uint8_t, std::pair<coop::protocol::Vec3, std::uint64_t>> places_;
    std::map<std::string, unsigned> order_;    // next order per name, this scene visit
    std::map<coop::protocol::ObjectId, Owner> owners_;
    std::vector<coop::protocol::ObjectPresence> present_sent_;
    std::uint64_t present_at_ = 0;
    bool present_once_ = false;
    std::vector<coop::protocol::ObjectGroupEntry> groups_sent_;  // as last sent
    std::map<coop::protocol::ObjectId, coop::protocol::ObjectId> group_links_;  // member to root
    // Row 172: a split enemy's brood this split (SplitsAtZero): the members linked to it while its life read 0,
    // and those that died. Its life 0 is a death only when every one died. Cleared when its life reads > 0.
    struct Brood {
        std::set<coop::protocol::ObjectId> members;
        std::set<coop::protocol::ObjectId> dead;
    };
    std::map<coop::protocol::ObjectId, Brood> broods_;
    bool hurt_ = false;
    bool life_events_ = false;
    std::size_t loose_drops_ = 0;
    std::size_t behind_hits_ = 0;
    std::size_t held_hits_ = 0;
    std::uint8_t self_ = 0;
    // Take(): each key taken in this scene, and the actors that had it in the
    // two Ticks after it came (the first walk was collected before Taken()
    // knew the key); only those are removed.
    static constexpr unsigned kTakeBindTicks = 2;
    // A take is kept only when the Tick before came at most this long ago: one
    // that came while no walk ran (title screen, save load, scene load: the
    // join snapshot) is for actors the game makes knowing the key.
    static constexpr std::uint64_t kTakeGapUs = 1'500'000;
    // An actor this close to our Link is not removed (a pickup we may be
    // taking ourselves). Not for chests (issue 87): a chest still closed
    // this close to our Link goes at once, so our Link cannot open it a
    // second time; one ours was already opening when the flag came (both at
    // once) stays, logged, as its content may count twice.
    static constexpr float kTakeNearM = CoopGuard::kChestNearM;
    // A taken breakable that still has life gets life 0 first, so the game
    // plays its own break (a web, a cracked wall); deleted only if it still
    // stands this long after (a break with no life to write is deleted at once).
    static constexpr std::uint64_t kTakeBreakUs = 1'500'000;
    // A taken falling floor or web part (CoopWorld::IsFallTaken) stays this
    // long, so the fall (as the others' moves) or the break shows first.
    static constexpr std::uint64_t kTakeFallUs = 4'000'000;
    // A chest whose animation changed to one with "Open" in it this recently
    // when the take came is opening now: beside our Link, ours opened it too
    // (both at once); away from it, its AI reacted to the flag. Only a change
    // counts: a closed chest's own idle animation may have "Open" in its name
    // (integrate-p8: an untouched closed chest was taken for "both at once").
    static constexpr std::uint64_t kChestOpeningUs = 2'000'000;
    struct Taking {
        unsigned ticks = 0;
        std::set<std::uint64_t> addresses;
        bool near_said = false;
        std::set<std::uint64_t> late;  // obstacles loaded after the take or out of sight: removed, not ended natively
        std::map<std::uint64_t, std::uint64_t> broke_at;  // address: when life 0 was written
        std::uint64_t since_us = 0;          // when the take came
        std::set<std::uint64_t> shown_open;  // chests that showed themselves open
        std::map<std::uint64_t, std::string> bound_animation;  // each chest's animation when bound
        std::map<std::uint64_t, std::uint64_t> show_failed;  // chests the open idle never took on (left closed): when
    };
    // Every loaded chest's animation and when it last changed (0: the same
    // since it was first seen), for the opening tests above.
    struct ChestAnimation {
        std::string name;
        std::uint64_t changed_us = 0;
        // chest-late-b (row #35 (2)): seen with its closed idle since it was
        // first seen (an "already open" chest that was closed here before).
        bool seen_closed = false;
    };
    std::map<std::uint64_t, ChestAnimation> chest_animations_;
    // Issue 195: a loaded closed chest that another player opened is shown
    // open here with its own open idle (kChestOpenIdle, through Plays), not
    // removed (it vanished in Alex's play-test). Address: when first played.
    // Still closed kChestShowFailUs after: left closed, never removed (chest-lid-b).
    static constexpr const char* kChestOpenIdle = "OpenWait";
    static constexpr const char* kChestClosedIdle = "Close";  // "CloseWait"
    static constexpr std::uint64_t kChestShowFailUs = 3'000'000;
    // deku-visuals-b (0.10.1 playtest: the lid did not move): before the
    // open idle, the chest's own opening command is played (ChestOpening:
    // "FrontOpenSmall" for Obj_TBox_A_01, "FrontOpen" for the others), so
    // the lid opens here as in the opener's game. Once it showed for
    // kChestLidUs (or its AS went on to OpenWait itself) the open idle is
    // played over it. An opening that does not take in kChestLidTryUs (a
    // chest whose AS has no such command) goes straight to the open idle.
    static constexpr std::uint64_t kChestLidUs = 1'500'000;
    static constexpr std::uint64_t kChestLidTryUs = 1'000'000;
    struct ChestShow {
        std::uint64_t since_us = 0;  // when first played (its current phase)
        bool took = false;           // seen showing kChestOpenIdle since
        unsigned flicks = 0;         // walks that saw its closed idle again after
        std::string opening;         // its opening command ("": none, the open idle at once)
        bool lid_done = true;        // the opening phase is over (the open idle is played)
        std::uint64_t lid_seen_us = 0;  // when the opening first showed (0: not yet)
        std::string idle_over = "Close";  // the open idle's only_over until it took
    };
    // fix-taken-obstacle-native-break-0152: an obstacle another player ended, loaded and in sight here when its key
    // came, ends by its own end (coop_obstacle_end.h), asked for kEndAskUs. It goes by itself; one still standing
    // kEndUs after (red ice: kMeltEndUs; a burn: one that never showed kWebBurn in kEndAskUs) is broken or deleted as before.
    static constexpr const char* kWebBurn = "Burn";  // what a burning web's AI plays
    static constexpr const char* kThaw = "Melt";     // Obj_Ice_A_01's own melting, 1 s before its death
    static constexpr std::uint64_t kEndAskUs = 1'000'000;
    static constexpr std::uint64_t kThawUs = 1'000'000;
    static constexpr std::uint64_t kEndUs = 6'000'000;  // (WorldSync::kDeleteUs: a crate takes 4.6 s to go by itself)
    // Red ice stays up for its whole melt: up to 240 frames (MeltFrame of Obj_RedIce_A_06, _A_09), 8 s at 30 a
    // second. (Read from its data; not timed in a game.)
    static constexpr std::uint64_t kMeltEndUs = 12'000'000;
    struct Ending {
        CoopObstacleEnd::End end = CoopObstacleEnd::End::none;
        std::string name;
        std::uint64_t hash = 0;
        coop::protocol::Vec3 at{};
        std::uint64_t since_us = 0;
        std::uint64_t seen_us = 0;  // a burn or thaw: when its animation first showed (0: not yet)
        bool failed = false;        // did not end by itself
    };
    std::map<std::uint64_t, Ending> endings_;  // by actor
    std::function<bool(const coop::protocol::Vec3&)> in_sight_;
    std::set<std::uint64_t> own_web_burns_;  // webs our own game burns, said once (fix-owner-deku-spider-web-0152)
    unsigned chests_opened_twice_ = 0;
    std::map<std::uint64_t, ChestShow> chest_shown_;
    std::uint64_t last_tick_us_ = 0;
    bool ticked_ = false;  // a Tick has run (last_tick_us_ is set)
    std::map<std::uint64_t, Taking> taken_;
    std::vector<std::uint64_t> takes_in_;  // guarded by inbox_mutex_
    std::set<std::uint64_t> hidden_;  // loaded actors whose pickup was taken
    std::set<std::uint64_t> dead_;    // copies whose owner said dead kDeadGraceUs ago
    bool wake_ = true;
    std::vector<std::string> unready_;
    std::vector<std::uint64_t> unready_actors_;  // SetUnreadyActors
    std::vector<std::string> starter_;  // SetStarter
    bool scrubs_ready_ = true;       // SetScrubsReady (design-deku-scrubs-231-0144)
    bool ganon_here_ = true;         // SetGanonHere
    bool scrub_hits_shared_ = true;  // SetScrubHitsShared
    bool takes_turns_ = false;  // SetTakesTurns
    bool takeover_place_ = true;  // SetTakeoverPlace (design-boss-owner-model-0144 P1c)
    bool mirror_boss_ = true;   // SetMirrorBoss
    bool shares_orders_ = false;  // SetSharesOrders
    std::vector<std::string> dying_;  // SetDying
    std::vector<std::string> dying_told_;  // SetDying's `told`
    // enemies-dying-01111: a copy boss whose death has begun here (SetDying: the director's outro in its area), or,
    // for a boss or part no boss room names (InBossRoomTable: every mini-boss, Meg, Dead Hand, Dark Link, Big Octo,
    // Stalfos...), whose owner says it is dead (its samples' life 0, or its dead remove): no director ever names
    // those dying. A boss room's own (CoopBoss::Rooms parts) waits for the director, whose outro joins the owner's
    // death first (review-boss-0114 order: the death setting then finds the copy dead).
    bool CopyBossDying(const Object& o) const;
    unsigned dying_finished_ = 0;     // DyingFinished
    std::size_t hurt_taken_ = 0;   // hurts the game took as asked
    std::size_t own_hits_kept_ = 0;  // OwnHitsKept
    std::size_t stuns_replayed_ = 0;  // StunsReplayed
    std::size_t hurt_late_ = 0;    // late falls put back
    std::size_t kept_taken_ = 0;   // KeptTaken
    std::size_t hurt_missed_ = 0;  // hurts not taken after the wait (given to the Life step, or lost: never written)
    std::size_t boss_hits_stepped_ = 0;  // of those, another player's hits on our boss given to its Life step
    std::size_t part_kills_stepped_ = 0;  // of those, another game's kills of a boss part copy (rows 257/258)
    std::size_t part_kills_held_ = 0;     // boss-body-life: rows 257/258 kills waiting for the owner's death
    std::size_t split_kills_ = 0;  // copies dead here, owner alive after the resends and the kill claim
    struct LateDamage {
        coop::protocol::Damage damage;
        std::uint64_t at = 0;
    };
    std::vector<LateDamage> late_damage_;  // kLateDamageKeepUs
    std::vector<RallyIn> rally_in_;  // P-A (TakeRallyIn)
    std::vector<std::uint64_t> knock_downs_;  // TakeKnockDowns
    // design-copy-most-life-0142 P0: the count (totals, and the window the 30 s count line said last).
    static constexpr std::uint64_t kMostHoldUs = 2'000'000;
    static constexpr std::uint64_t kMostCountUs = 30'000'000;
    std::size_t most_differs_ = 0;
    std::size_t most_level_again_ = 0;
    std::size_t most_differs_said_ = 0;
    std::size_t most_level_said_ = 0;
    std::uint64_t most_count_at_ = 0;
    // P1: the read-back window (~60 frames) and the tries per copy.
    static constexpr std::uint64_t kMostCheckUs = 1'000'000;
    static constexpr std::uint8_t kMostTries = 3;
    bool most_follow_ = true;
    std::vector<MostWrite> most_writes_;
    std::size_t most_written_ = 0;
    std::size_t most_kept_ = 0;
    std::size_t most_put_back_ = 0;
    void NoteMost(Object& o, std::int32_t owner_max, bool holding, std::uint64_t now_us);
    void CountMost(std::uint64_t now_us);
    BlastNear blast_near_;
    BlastNear shot_hit_near_;
    std::vector<CoopWeakPoint::ShotEnd> shot_ends_;  // SetShotEnds
    std::vector<PartIn> parts_in_;  // TakePartsIn
    std::size_t shots_judged_ = 0;
    ShotRecord shot_record_ = &CoopWeakPoint::RecordOf;
    std::size_t blast_drops_ = 0;
    std::size_t status_ticks_ = 0;  // design-enemy-status-looks P1: condition ticks kept back

    mutable std::mutex inbox_mutex_;
    std::vector<coop::protocol::Message> inbox_;
    bool forget_owners_ = false;  // guarded by inbox_mutex_
};

} // namespace CoopObjects
