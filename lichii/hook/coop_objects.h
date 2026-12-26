// SPDX-License-Identifier: GPL-3.0-or-later
//
// Debug reader for stage 5 (docs/objects.md). With LICHII_COOP_DEBUG_OBJECTS=1
// it walks the game's live actor list every other frame and logs each actor
// that appears or goes (name, position, placement hash), and every change of
// an enemy's life. It reads only; it works with co-op on or off.

#pragma once

#include <array>
#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "coop_actor_live.h"
#include "coop_boss_watch.h"  // bsc-watch: CoopBossWatch::Read
#include "coop_hit_taken.h"  // CoopHitReplay::TakenCopy
#include "coop_pvp.h"  // CoopPvp::Refused

namespace Core {
class System;
}
namespace coop::host {
class Session;
}
namespace coop::net {
struct Event;
}

namespace CoopPuppet {
class Guest;
}

namespace CoopObjects {

// Called once per presented frame, before the co-op session's frame.
void OnFrame(Core::System& system);
// fix-title-stuck-session-world-0144 (the answered-no-title line, the title answer's quiet): the actors made in the last
// `window_ms`, at most kMadeKept counted. Any thread. fix-title-stuck-quiet-0144: counted by the share scan (Collect,
// every 2 frames in a session, with or without LICHII_COOP_DEBUG_OBJECTS: CoopMadeDiff), not the debug walk.
inline constexpr int kMadeKept = 256;
int MadeLately(std::uint64_t window_ms) noexcept;

// LICHII_COOP_OBJECTS (on unless =0, coop_core_switches.h): shares the enemies. Present thread, once per frame
// after the session's frame; `session` is null when not connected.
void Share(Core::System& system, coop::host::Session* session,
           const std::optional<std::string>& scene, std::uint64_t server_now_us);

// Issue 88 (docs/items.md, "Heart containers"): the game's PlayerStatus.MaxLife
// flag as the session left it this frame (quarter hearts; nothing when not
// readable). The walk logs it beside our Link's Life component and raises the
// component's max to it (on by default; LICHII_COOP_HEARTS_TO_LINK=0 turns
// that off).
void SetMaxLife(std::optional<std::int32_t> quarters);
// Rows 136/137 and 181: while MaxLife is held lower (FlagWatcher::held_lower: the host's save load, or a second
// pickup of a boss's one heart container put back), the walk lowers our Link's own Life component to it (and his
// life to that max), so the game stops writing the higher max back. Nothing: no hold (the usual case, and always
// with co-op idle).
void SetMaxLifeLowerTo(std::optional<std::int32_t> quarters);
// Row 238: our Link's own max the walk saw at or under the lower-to value (by lowering it or because it was), once;
// the flag watcher's hold waits for this, and only a value at or under ITS value counts, before it ends by its quiet
// time, so a join's or a host's save's lower MaxLife reaches Link even when his component never wrote the higher max
// back, and an answer for an earlier, higher hold does not end a later one's wait.
std::optional<std::int32_t> TakeMaxLifeLowerDone();
// Our Link's hearts filled to his maximum once, on his next read (another player took the boss's heart
// container, whose pickup fills them: CoopBossScenes::Actions::refill). Any thread.
void AskRefill();

// Our own Link's hearts as the object walk last read them from his Life
// component, in quarter hearts (4 = one heart): now and the most. Nothing
// when no walk read them in the last 2 s (not connected, no Link loaded,
// LICHII_COOP_OBJECTS off). The one source for the co-op HUD (PLAYER_LIFE,
// coop_hud) and PvP. Any thread.
struct LinkHearts {
    std::int32_t life = 0;
    std::int32_t max = 0;
};
std::optional<LinkHearts> OurLife();
// PvP (coop_pvp_game.cpp; needs LICHII_COOP_OBJECTS=1, on by default): our
// Link's life in quarter hearts as the object walk last read it; nothing
// when no walk saw our Link in the last 1.5 s and 30 presents. Any thread.
std::optional<std::int32_t> OurLinkLife();
// Rows 93/103 (docs/items.md, "The game's own equip"): our Link's actor (Player_Child or Player_Adult) as the
// object walk last saw it; nothing when no walk saw it in the last 1.5 s and
// 30 presents (a game that stood still keeps it). Any thread.
std::optional<std::uint64_t> OurLinkActor();
// The same, only while it is still that actor (CoopActorLive): after a load that stood still the last address stays until
// a walk sees the new Link. For whoever writes through it or gives the game something read from it.
template <class Guest>
std::optional<std::uint64_t> OurLiveLinkActor(Guest& guest) {
    const auto link = OurLinkActor();
    return link && CoopActorLive::LiveIn(guest, *link) ? link : std::nullopt;
}
// The actor in 'actor''s equipment slot 'slot' (0: the sword hand; 0..7 the hand slots) while present, else 0. Any
// thread with a guest (design-rogue-item-upgrades-0144: the pieces our Link holds name his hits).
std::uint64_t HeldPiece(CoopPuppet::Guest& guest, std::uint64_t actor, std::uint32_t slot);
// design-rogue-field-arena F0 (F7, "/trial here"): one place move of our Link (CoopBoss::MoveLink, the pull-back's
// move) onto a floor point he stood on, at the next rogue walk; logged 'rogue: edge pull-back <player> ok|failed'.
// False, nothing asked, without LICHII_COOP_ROGUE_DEV=1 (the learned points are the rogue walk's). Any thread.
bool AskRoguePullBack();
// Solo play (no session: the objects walk does not run, SoloWorld does): our Link's BSA (0: none seen) and whether he
// rides (-1 not known, 0 on foot, 1 riding). For the play-test state; any thread.
// The play-test's own read of our Link from the actor list (any thread; no session, walk or store needed): its BSA
// (0: none), riding (-1 unknown, 0, 1) and `why` (empty when found, else what is missing).
void ProbeLink(Core::System& system, std::uint64_t main, std::uint64_t* bsa, int* riding, std::string* why);
std::uint64_t SoloLinkBsa();
int SoloLinkRiding();
// Row 511 G1 (c): whether our current Link has a Liftable component (table+0x2c0 non-null), as the lift gate step last
// read it; nothing until first read (solo before any read, tests): no check. Any thread.
std::optional<bool> OurLinkHasLiftable();
// True PvP's U5 probe: our Link's two guard words as the last walk read them (coop_objects.cpp TheLinkGuardWords:
// bits 0-7 player part +0x32, bits 8-39 EquipmentUser +0x13a0, bit 63 read); none while PvP native is off.
std::optional<std::uint64_t> OurLinkGuardWords();
// The play-test give and setflag (coop_cheat_give.h LinkBackedFlags): the addresses of the two words of our Link's
// Life component (now, the most; quarter hearts), which the game draws the hearts from and mirrors into
// PlayerStatus.Life/MaxLife each frame. Found now by a fresh walk of the actor list from `main` (the main module),
// so it needs no session and no earlier walk (solo play, a held game); nothing when no Player_Child or
// Player_Adult is listed (a load, the title). Test calls only (a held game: no frame runs under it).
struct LinkLifeWords {
    std::uint64_t life = 0;
    std::uint64_t max = 0;
};
std::optional<LinkLifeWords> FindOurLinkLife(Core::System& system, std::uint64_t main);
// The address of our Link's magic record value (CoopMagicRecord::Find on the Player_Child/Player_Adult found as above).
std::optional<std::uint64_t> FindOurLinkMagic(Core::System& system, std::uint64_t main);
// Any thread: take `quarters` off our Link at the next walk, as the game's
// own hit at `at` from `from` (Link flinches), or by writing the life when
// the game does not take that hit within 0.4 s (LICHII_COOP_PVP_REPLAY=0:
// the write only).
// `refused`: what becomes of a hit the game refuses (an enemy's is dropped, never written).
void HurtOurLink(std::int32_t quarters, const std::array<float, 3>& at,
                 const std::array<float, 3>& from, CoopPvp::Refused refused = CoopPvp::Refused::write);
// The kind words of a PvP strike (coop::protocol::kPvpKindWords; checked in coop_objects.cpp).
inline constexpr std::size_t kPvpKindWords = 11;
// Native puppets phase 4, path B (coop_pvp_native_game.cpp): as HurtOurLink, with the strike's kind words in
// the game's hit (its reaction and effects). One the game does not take within 0.4 s goes by `refused` (row 388: a
// player's is written). `quarters` 0: a no-life kind, the game's hit only. Any thread.
void HurtOurLinkNative(std::int32_t quarters, const std::array<float, 3>& at, const std::array<float, 3>& from,
                       const std::array<std::uint32_t, kPvpKindWords>& kind, std::uint8_t player = 0,
                       CoopPvp::Refused refused = CoopPvp::Refused::write);
// HurtOurLinkNative's asks are given (the hit replay and the PvP replay are on); off, they are dropped, so a caller
// with a plain fallback takes HurtOurLink instead. Any thread.
bool NativeHitsOn();
// fix-pvp-gate-closed-hits-0142: player `player`'s copy's sword carried its owed strike in our Link's Life step
// (CoopPvpNativeGame::OnOurLinkStep): the pvp_ loop settles that strike's give and withdraws its replay. Game thread,
// lock-free.
void CarryPvpHit(std::uint8_t player);
// replay-handle-0122 (B #214): the LIFE_STEP hook, first thing for every Life step (game thread): the Mover's hit
// replay notes whether this step took our last replay into `life` (CoopHitReplay::Replayer::StepRan), by the step's
// whole copy of the record it took (Life+0x1b20.., CoopHitReplay::ReadTakenCopy), read now.
// Returns our replay id newly taken, else 0xffffffff.
std::uint32_t ReplayStepRan(std::uint64_t life, const CoopHitReplay::TakenCopy& taken_copy);
// fix-boss-core-hookshot-0152: right after it, with its answer (Replayer::StepList).
void ReplayStepList(std::uint64_t life, std::uint32_t taken, const std::function<bool(std::uint64_t, void*, std::size_t)>& read,
                    const std::function<bool(std::uint64_t, const void*, std::size_t)>& write);
// Any thread: our replay id the step of `life` has taken (Replayer::TakenId; 0xffffffff: none), and the replay last
// written's own id (Replayer::ReplayedId), and the Fingerprint of its copy once taken (Replayer::Print).
std::uint32_t ReplayTakenId(std::uint64_t life);
std::uint32_t ReplayWrittenId(std::uint64_t life);
std::uint64_t ReplayPrint(std::uint64_t life);
// Row 230: our own Link's Life step (patch 0007 LIFE_STEP, hookshot/src/coop_hookshot.cpp) saw a new take on it
// (`print`: the Fingerprint of the step's copy of the record it took),
// with its incoming hit record (+0x240..+0x2d8, CoopHitReplay::Record) and the frame's damage sum. The step sets and
// clears our Link's hit id inside one frame, so the walk can never read it there; the next walk takes these.
// The record's +0x240 word is a handle (CoopHitReplay::ResolveAttacker), not an actor: the screamer is found by the
// attacker's place (+0x2a0). Any thread.
void NoteOurLinkStepHit(std::uint64_t print, const std::array<std::uint32_t, 0x98 / 4>& record, std::int32_t sum);
// Phase 4, every other screen (PVP_RESULT): the landed kind replayed on our `_Pvp` copy `actor` of the victim
// (CoopPuppet::Director::LivePvpActor), as protocol 14 replays a hit on an enemy copy: its invincible Life shows
// flash, sparks and sound, nothing is taken. Any thread.
void ReplayOnCopy(std::uint64_t actor, std::int32_t amount, const std::array<float, 3>& at,
                  const std::array<std::uint32_t, kPvpKindWords>& kind);
// design-owner5c-u10 (any thread; `guest` only reads; no Director lock): whose form made a hit whose attacker the game
// names `attacker`: 0 our live form or a piece it holds (CoopEnemyFormsGame::OurFormActor / IsForm), n player n's live
// Foe copy or a piece it holds (CoopFormCopiesGame::FoeCopyOf, the Foe is their LivePvpActor), nothing for any other.
std::optional<std::uint8_t> FormerOfAttacker(CoopPuppet::Guest& guest, std::uint64_t attacker);
// build-pvp-shield-block-p1 (the LIFE_STEP hook, game thread; `guest` only reads; no Director lock): the player whose
// live _Pvp body (shown or parked, LivePvpActor / LivePvpParkedActor) has the Life component `life`; 0: none.
std::uint8_t PvpCopyOfLife(CoopPuppet::Guest& guest, std::uint64_t life);
// The same: a hit whose record names `attacker` (CoopHitReplay::ResolveAttacker) and whose attacker place is
// `attacker_at` (the record's +0x2a0) is our game's own: our Link or a piece it holds, one of our shots (OwnShots), or,
// as the walk's row 388 rule, no other player's body or piece and the place at our Link (CoopPvpNative::OursByPlace).
bool OurHitOnCopy(CoopPuppet::Guest& guest, std::uint64_t attacker, const std::array<float, 3>& attacker_at);
// design-trial-cool-abilities-0152 P1 (any thread): whether the enemy actor at `address` is a copy of one another player
// owns (the objects walk's last Sync::Copies). In a session a Trial area condition is asked of the owner for those: the
// enemy owner's game starts conditions (design-rogue-item-upgrades-0144 4.1); solo never asks.
// fix-area-ability-unshared-enemy-0152: false is ours OR nobody's (an enemy the sync does not share): started here.
bool IsAnothersEnemy(std::uint64_t address);
// design-cool-abilities-owner-request-0152 (any thread): an area ability of ours reached the enemy at `address`, another
// player's: its owner's game is asked, with the next walk, to start condition `type` (burning 0, frozen 1, stun 6) on the
// real one (Sync::SendAreaCond: DAMAGE amount 0, area cause). False: not asked (no such type, or kMaxAreaAsks waiting).
inline constexpr std::size_t kMaxAreaAsks = 32;
bool AskAreaCond(std::uint64_t address, int type);
// design-form-damage D1 step 2 (coop_pvp_native_game.cpp): a PvP strike on our enemy form `form` (its live actor,
// CoopEnemyFormsGame::OurFormActor) is the game's own hit on the form's Life, as the enemy copies' hits are given
// (Mover::Hit, D10): `amount` (the hitter's game applied the enemy's defence; the form takes it as it is, N6), at `at`
// from `from`, with the strike's kind words and strength word; no attacker (another game's). Its reaction and death are
// the enemy's own. Link's hearts are never touched. Any thread.
// anim-sync-all P3 (coop_horse_hit.h): another player's hit on our Epona `horse` (HORSE_HIT), given as the game's own
// hit on her Life as an enemy copy's replay is (Mover::Hit): `amount` (what the hitter's game counted on her copy),
// at `at` from `from`, with the hitter's game's record (its kind: CoopHitReplay::WithHitKind) and strength word; no
// attacker (another game's). What she does then (rear, run off, throw her rider) is her own AI's. Any thread.
void ReplayOnHorse(std::uint64_t horse, std::int32_t amount, const std::array<float, 3>& at,
                   const std::array<float, 3>& from, const std::array<std::uint32_t, 0x98 / 4>& record,
                   std::uint32_t strength);
void HurtOurForm(std::uint64_t form, std::int32_t amount, const std::array<float, 3>& at,
                 const std::array<float, 3>& from, const std::array<std::uint32_t, kPvpKindWords>& kind);
// fix-hv-combat-0152: the same for a hit that names no kind (PVP_HIT): a plain slash, as HurtOurLink's.
void HurtOurForm(std::uint64_t form, std::int32_t amount, const std::array<float, 3>& at,
                 const std::array<float, 3>& from);

// Emulator thread, each frame (G1, coop/host/event_owner.hpp): whether an event
// runs in our game (`in_event`: the actors it binds here act for it and their
// shared changes wait, whoever's event it is) and whether our own Link is in it
// (`ours`: a talk, a cutscene of ours; shared changes to actors near our Link
// wait, coop_guard.h, issue 144, and our event claims its actors). Another
// player's event replayed here is in_event without ours.
void SetLocalEvent(bool in_event, bool ours);
// The last SetLocalEvent's in_event (design-copy-giveup-retry-0141: the spawn director's create lines say it).
bool LocalEvent();

// Trial of Courage (rca-trial-no-enemies-0144): whether Share(no session) still has a run's enemies to look after (the
// run's end clears its list and marks), or the dev switch asks for its walk. Two atomic loads; any thread.
bool RogueBusy();
// Solo, only while a session's end is cleaned up (coop_hook.cpp), the present thread: our Link's actor and life, as the
// session's walk notes them, and the life the down rules want written.
void SoloLink(Core::System& system);
// Solo play (no session), the present thread, every frame: a randomizer's Gold Skulltula items end after their get event
// (coop_gs_item.h). `event_running`: an event runs in our game now.
void GsItemsSolo(Core::System& system, bool event_running);
// The play-test bridge's world list with no session at all (a game that never hosted or joined runs no sharing
// walk): reads only, and only while the bridge asked for it (else one atomic load). Present thread.
void PlaytestSolo(Core::System& system);

// Network thread, from the session's on_event: takes the object messages.
void OnEvent(const coop::net::Event& event);

// Emulator thread, after the session's frame: the placement keys the flag
// watcher wrote 0 to 1 for another player (a chest opened, a pickup taken
// there). What of them is loaded now is removed (docs/items.md, "Chests").
void TakenForOthers(const std::vector<std::uint64_t>& keys);

// Emulator thread: how many chests shown open here (another player opened
// them) our Link opened again since the last call (issue 195). Each one's
// content is taken back from the shared counts (Session::expect_doubled_gain).
unsigned TakeChestsOpenedTwice();

// Issue 109 (coop_boss): whether the boss with body actors `bodies` was
// alive in the last walk of LICHII_COOP_OBJECTS (BossAlive); nothing when
// no walk ran in the last 1.5 s, or its life is not read. Any thread.
std::optional<bool> LastBossAlive(std::span<const std::string_view> bodies);
// The same walk: whether our game has made the boss, a body of his standing on it (BossMade); nothing when unread.
std::optional<bool> LastBossMade(std::span<const std::string_view> bodies);
// The same with the body the sisters merge into: `appear` CoopBoss::AppearBodies, `bodies` ::Bodies.
std::optional<bool> LastBossMade(std::span<const std::string_view> appear, std::span<const std::string_view> bodies);
// The same walk: whether he is alive but off it, not deleted (BossAway); false when unread.
bool LastBossAway(std::span<const std::string_view> bodies);
// The same walk: whether LastBossAlive's false is a body read at life 0 (BossReadDead); false when unread.
bool LastBossReadDead(std::span<const std::string_view> bodies);
// The same walk: whether our game has no body of the boss any more (BossGone); false when unread.
bool LastBossGone(std::span<const std::string_view> bodies);
// The same walk: whether a body of that name is on it, whatever its life (BossOnWalk); false when unread.
bool LastBossOnWalk(std::span<const std::string_view> bodies);
// The same walk: whether the later half of a boss of two halves is the boss now (BossLaterIsBoss); false when unread.
bool LastBossLaterIsBoss(std::span<const std::string_view> first, std::span<const std::string_view> later);
// The same walk: whether the boss has lost life (BossHurt).
std::optional<bool> LastBossHurt(std::span<const std::string_view> bodies);
// The same walk: whether the boss is still in its pre-battle phase (BossPreBattle).
std::optional<bool> LastBossPreBattle(std::span<const std::string_view> bodies);
// The same walk: the animation the boss plays in its owner's game (ours: our body's; a copy: its owner's last sample,
// NoteBossOwners); empty when not known.
std::string LastBossOwnerShows(std::span<const std::string_view> bodies);
void NoteBossOwners(std::vector<std::pair<std::uint64_t, std::string>> shows);
// Whether our game owned the dungeon's boss in the last walk (nothing when it is not seen, or the walk is stale).
std::optional<bool> LastBossOurs(std::span<const std::string_view> bodies);
// The boss bodies our game is not ready to own (its intro not played here);
// empty when none. Any thread; used by the next share.
void SetUnreadyBosses(std::vector<std::string> bodies);
// fix-gohma-one-starter-0152: the boss bodies whose door cutscene our game started and runs (Sync::SetStarter); empty
// when none. Holds 1 s: said again at each tick of the boss glue. Any thread; used by the next share.
void SetStarterBosses(std::vector<std::string> bodies);
// The boss bodies whose death has begun in some game (player report #105): a refused hit is given to their Life
// step after the wait (Sync::SetDying). `told`: those whose death another's game told while our copy still lives.
// Any thread; used by the next share.
void SetDyingBosses(std::vector<std::string> bodies, std::vector<std::string> told = {});
// bsc-watch (design-boss-sync-complete phase 1): the newest walk's bosses (Sync::BossWatchReads) at its steady time
// (CoopEvery::NowUs), once each (nothing: no new walk since the last take; none in solo, where no walk shares). Any thread.
struct BossWatchWalk {
    std::uint64_t at_us = 0;
    std::vector<CoopBossWatch::Read> reads;
    std::vector<CoopBossWatch::Read> helpers;  // larvae-targets: Sync::BossHelperReads (never in reads)
};
std::optional<BossWatchWalk> TakeBossWatch();
// Small keys to give back to our game (the SmallKeyNum flag of the dungeon,
// once each): a door's lock this game opened after another player already
// had, or at the same moment with the higher player number (docs/dungeon.md,
// "Locked doors"). Taken by the hook, which adds 1 to each in the game.
std::vector<std::uint32_t> TakeKeyRefunds();
// dungeon-sync-b (#75): small keys to lend to our game only (false) or to
// take back unused (true), by the SmallKeyNum flag (WorldSync::Out::key_lends,
// lend_returns). The hook keeps them from the group (coop::host::LentKeys).
std::vector<std::pair<std::uint32_t, bool>> TakeKeyLends();
// Our own game lowered these counts (Session::take_own_count_drops): a key
// spent here. A lock's second key goes back only against one of these.
void OwnCountDrops(const std::vector<std::uint32_t>& key_flags);
// The host loaded a save (host-save's FLAG_RESET): forget the kept lock
// breaks (WorldSync::ForgetKept). For the integrator to call on that event.
void ForgetKeptBreaks();
// Row 73 phase 2 (reports/design-locked-door.md): one entry of the flag sync's received list
// (FlagWatcher::Received: live, join or reset). A locked door's open Bool (CoopDungeon::LockDoorFlags)
// going from 0 to 1 hands each of that door's locks to WorldSync::DoorOpenedElsewhere in the next walk,
// after a host save load's ForgetKeptBreaks. Other flags are ignored. Any thread.
void LockDoorFlagReceived(std::uint32_t flag, std::uint32_t before, std::uint32_t after, std::uint8_t from);

// Test only (coop_testinput's "kill NAME" step): the nearest actor of that
// name to our Link takes a hit of its whole life from our Link in the next
// walk of LICHII_COOP_OBJECTS (logs "coop: test kill ..."). Any thread. `id` (the address `get_world` lists, from
// "kill ID NAME"): exactly that actor, resolved in the walk against the walk's own list and refused when no actor
// there has that name (CoopStrike::PickTarget). Returns the strike's number: the walk leaves its result under it
// (CoopStrike::TheBook, the bridge's `state.strike`).
std::uint64_t QueueTestKill(std::string name, std::uint64_t id = 0);
// Test only ("place PLATFORM UP", #196): the place of the moving platform (a PlatformSync driver) of that name
// nearest our Link at the last walk; nothing when none is here.
std::optional<std::array<float, 3>> TestPlatformPlace(const std::string& name);
// Test only ("hit NAME N", "hit ID NAME N"): as QueueTestKill, a hit of `amount` through the game's own Life step.
// 0 (no strike queued, no number) for an amount below 1 or a full queue.
// `real` ("hit NAME N real", pg-phase2): the hit goes in as a hit record through the game's damage step (the
// Mover's replay, as another player's hit on our enemy does), so the boss's own hit reaction runs: Phantom Ganon's
// phase change is in his damage reaction, which a hit given straight to the Life step never starts.
std::uint64_t QueueTestHit(std::string name, std::int32_t amount, std::uint64_t id = 0, bool real = false);
// Test only ("aim X Y Z", row 173): our arrow or seed in Link's hands within 10 s (one listed before the aim counts:
// the slingshot makes its next seed right after a shot) is watched; the first frame it flies, when its flight already
// points within CoopTestInput::kAimNudgeDeg and kAimNudgeM of the world point, it is moved sideways onto the line
// through it (the mover's AimStep, CoopTestInput::AimNudge). Link is not turned. Logs "coop: test aim ...".
void QueueTestAim(float x, float y, float z);
// Test only ("stun NAME"): our copy of the nearest boss of that name says its owner a stun (Sync::TestStun).
void QueueTestStun(std::string name);
// Test only ("drop NAME METRES", row 178): the nearest boss of that name that our game owns is put `metres` straight
// down at the next placing (the set-matrix call the copies are placed with), so the fall guard and the copies' fall
// line run in a game. A copy (or none here) is not moved. Logs "coop: test drop ...". Any thread.
void QueueTestDrop(std::string name, float metres);
// The `verb` step (row 287, test only): the boss of that name that our game owns runs this action verb (slot 0), asked
// through the game's own request as a move started over is (CoopBossNative::Table::TestMove). Logged.
void QueueTestVerb(const std::string& name, std::int32_t verb);

} // namespace CoopObjects
