// SPDX-License-Identifier: GPL-3.0-or-later
//
// Trial of Courage, the run (reports/design-rogue-core.md 4.1, phase P1a). Pure: no emulator code, no clock of its own
// (every call is given "now" in ms), so every rule is unit-tested (tests/lichii/rogue_run_test.cpp).
//
// States (the host's game owns them; solo: ours): idle -> gather (every player travels: autosave, title, run file,
// arena; ends when every player with trial_me is in the arena, or after 90 s with one in) -> countdown 5 s -> waves
// (the wave director runs on the run's clock and seed) -> over (nobody standing; 3 s) -> result (Again -> gather with a
// new run id and seed; Back -> leaving) -> leaving (every game: title, story folder, story save) -> idle.
// End (the host's End run, a hand quit to the title, a trip that failed once the run file was mounted) -> leaving from
// any state but idle/leaving; Cancel (a trip that failed before the mount) -> idle at once.
//
// Wire (design 3, no new message: MOD_DATA mod "coop"): the host's "trial_run", 39 bytes, little-endian; every
// player's "trial_me", 9 bytes (version 2; 0.15.1 and before: version 1, 8 bytes). A length-0 trial_run is the cleared
// value = idle. The run's features send their own values under mod "coop.trial" (coop_rogue_wire.h).
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace CoopRogue {

enum class RunState : std::uint8_t { idle, gather, countdown, waves, over, result, leaving };
inline constexpr std::uint8_t kRunStates = 7;
const char* StateName(RunState s);

// trial_me's phase of one player.
enum class Phase : std::uint8_t { idle, travelling, in_arena, result_seen };
inline constexpr std::uint8_t kPhases = 4;

inline constexpr std::uint32_t kGatherMaxMs = 90000;   // the gather starts the countdown after this, one player in
inline constexpr std::uint32_t kCountdownMs = 5000;
inline constexpr std::uint32_t kOverMs = 3000;
inline constexpr std::uint32_t kNoHostMs = 10000;      // P1d: a guest with no host trial_run this long: its run ends
inline constexpr std::uint32_t kSendEveryMs = 1000;    // trial_run again every 1 s in waves
// A mirror's clock (waves) runs on from the host's last value: at most this far, a host that stalls holds the run.
inline constexpr std::uint32_t kMirrorAheadMs = 3000;
// A value this little behind the mirror's clock only came late: the clock goes on and does not step back.
inline constexpr std::uint32_t kMirrorLateMs = 500;
inline constexpr std::uint32_t kSendGapMs = 250;       // MOD_DATA: one send per 250 ms (docs/protocol.md)
inline constexpr std::uint32_t kOtherHostMs = 3000;    // an owner the session names a guest: its run ends after this
inline constexpr std::uint32_t kOrphanResultMs = 20000;   // a guest whose owner is gone: its result shows this long

// The arenas by id (trial_run's u8): design 2's fallback order, then design-rogue-field-arena F1's play circle
// (coop_rogue_arena.h kRows: the same names in the same order).
inline constexpr std::array<std::string_view, 4> kArenas{"BarinadeStage", "GanondorfStage", "StalfosWeakStage",
                                                        "HyruleField"};
std::optional<std::uint8_t> ArenaId(std::string_view scene);
std::string_view ArenaName(std::uint8_t id);   // (an unknown id: the first arena)

inline constexpr std::uint8_t kFlagSoloPause = 1;   // trial_run flags bit0: the game's own pause stops the run (solo)
inline constexpr std::uint8_t kFlagBosses = 2;      // bit1 (design-rogue-bosses B1): the host's run has boss waves
inline constexpr std::uint8_t kFlagArenaBoss = 4;   // bit2 (B3): its boss waves bring the arena's own dungeon boss

struct RunInfo {
    RunState state = RunState::idle;
    std::uint8_t arena = 0;
    std::uint8_t flags = 0;
    std::uint32_t run_id = 0;
    std::uint64_t seed = 0;
    std::uint16_t wave = 0;
    std::uint16_t party_level = 0;   // party level/xp fields: design-rogue-levelup's
    std::uint32_t xp = 0;
    std::uint32_t xp_need = 0;
    std::uint32_t kills = 0;
    std::uint32_t elapsed_ms = 0;    // the run's clock: runs in waves only (ms of the owner's game time: class Run)
    std::uint16_t state_left_ms = 0; // gather/countdown/over: ms left in the state (the wire's u16: the gather's
                                     // first 24.5 s of 90 read 65535)
    std::uint8_t party_size = 0;     // players in the arena: at the countdown, then at each wave start (SetParty)
    bool operator==(const RunInfo&) const = default;
};

inline constexpr std::size_t kRunWireSize = 39;
inline constexpr std::uint8_t kWireVersion = 1;     // trial_run's
inline constexpr std::size_t kMeWireSize = 9;
inline constexpr std::size_t kMeWireSizeV1 = 8;
inline constexpr std::uint8_t kMeVersion = 2;       // trial_me's (2, design-trial-six-merge-0153: + the kit)
// Start stays grey while a player's trial_me is older than this ("needs the update"): from 2 a game knows the things a
// run puts in the arena (shrines, chests, pots); an older one would show a chest with no rules. 1: only a game with no
// trial_me at all is refused, as in 0.15.1 (KnowsProps still keeps the props out of its run).
inline constexpr std::uint8_t kStartMeVersion = 2;

// idle -> empty (the cleared value).
std::vector<std::uint8_t> PackRun(const RunInfo& r);
// empty -> an idle RunInfo; a short value, version 0, an unknown state -> nothing. A newer version is read by its
// first 39 bytes (its fields are added after them).
std::optional<RunInfo> UnpackRun(std::span<const std::uint8_t> b);
// A guest: the host's trial_run r (nothing: no value) takes us into its run. Never with the Trial switch off
// (CoopCoreSwitches::TrialSwitch, LICHII_COOP_TRIAL=0); else a run on we have not left.
inline bool HostRunTakesUs(bool trial_switch, const std::optional<RunInfo>& r, std::uint32_t done_run_id) {
    return trial_switch && r && r->state != RunState::idle && r->run_id != done_run_id;
}

// rca-trial-stale-run-rejoin-0144: a game that OWNS a run (solo or host) and finds another player named host (it came
// back as a guest: the server was lost and its friend rejoined first, or its own link dropped long enough for a
// migration). 'Another host' is positive: connected, a host known, not us (never while reconnecting: there the
// session stays live with no connection, and the run goes on alone as before). The host's trial_run with our run id
// (it took our run over while we were gone): follow it as a mirror; another run of the host's: our run ends; no
// value (or its cleared one): wait kOtherHostMs (since_ms: how long 'another host' has held), then our run ends.
// none: not an owner, idle, already leaving, or no other host (today's rules hold).
enum class UnderHost : std::uint8_t { none, wait, follow, end };
UnderHost OwnerUnderHost(bool owner, RunState state, bool connected, std::uint8_t host, std::uint8_t self,
                         const std::optional<RunInfo>& in, std::uint32_t our_id, std::uint64_t since_ms);

struct MeInfo {
    Phase phase = Phase::idle;
    std::uint16_t kills = 0;
    std::uint8_t downs = 0;
    std::uint8_t revives = 0;
    // build-trial-edge-gate-0144: a guest whose trip to the host's run was cancelled (its save refused): OutTag of that
    // run's id while the host's run is on; 0 otherwise. Bytes 6-7, the old spare: older games write 0 and never read
    // them, so to them this game is an idle player as before (no new phase: their UnpackMe would refuse it).
    std::uint16_t out_run = 0;
    std::uint8_t kit = 0;                 // (version 2) the kit's id: 0 Starter, 1-5 the hero kits, the rest free
    std::uint8_t version = kMeVersion;    // as read (never packed: ours is kMeVersion)
    bool operator==(const MeInfo&) const = default;
};
// A run id's out_run tag (never 0).
inline std::uint16_t OutTag(std::uint32_t run_id) { return static_cast<std::uint16_t>(run_id % 0xffffu + 1u); }
// A guest's out_run: the host's run is on and it is the one we left (g_done_run_id); else 0.
inline std::uint16_t OutRunOf(const std::optional<RunInfo>& host, std::uint32_t done_run_id) {
    return host && host->state != RunState::idle && done_run_id != 0 && host->run_id == done_run_id ? OutTag(done_run_id)
                                                                                                    : 0;
}
// The host: whether a player's trial_me says it is out of our run 'run_id' (the gather does not wait for it).
inline bool OutOf(const MeInfo& m, std::uint32_t run_id) { return m.out_run != 0 && m.out_run == OutTag(run_id); }
// Start: a player's game can take part (its trial_me; nothing: a game without the mode).
inline bool MayStart(const std::optional<MeInfo>& m) { return m && m->version >= kStartMeVersion; }
// A player who is in the run or on his way in. (On his way counts: a game says travelling while it already stands in the
// arena waiting for the next wave, ArriveAt.)
inline bool OnTheRun(const MeInfo& m) { return m.phase == Phase::travelling || m.phase == Phase::in_arena; }
// Whether the props of a run may stand with this player in the session: his game knows them (version 2), or he is not in
// the run (an older game comes in by its own Join run).
inline bool KnowsProps(const MeInfo& m) { return m.version >= 2 || !OnTheRun(m); }

// ---- design-trial-guest-page-0145 P2: a guest's own way out (Leave run) is the disconnect path (Run::Drop) asked by a
// menu row; one gate for it and the owner's End run. ----
// Where our trip stands (the module's step, by kind): idle; saving (the wait for our game's save: nothing mounted);
// loading (on the title with the run file mounted, waiting for Continue); busy (any other step: it cannot be left).
enum class TripAt : std::uint8_t { idle, saving, loading, busy };
enum class LeaveAsk : std::uint8_t {
    no_run,       // no run is on
    not_yours,    // End run asked by a guest (only the host ends it), or Leave run by the owner (End run is its row)
    already,      // on the way back already
    wait,         // the trip to the arena is under way
    cancel_save,  // the wait for our save: cancelled, nothing was mounted (our story goes on)
    go,           // the owner: End; a guest: Drop (+ Back at once while loading)
};
// owner: our game owns the run (solo / host); leave: a guest's Leave run (false: End run).
LeaveAsk LeaveGate(bool owner, bool leave, RunState state, TripAt at);
// The others' notices (each game still in the run reads the others' trial_me once a second; no new message).
// said_left: we have said this player left run run_id. LeftRun: he says he is out of it now. BackInRun: he had left and
// says in_arena again.
bool LeftRun(bool said_left, const MeInfo& now, std::uint32_t run_id);
bool BackInRun(bool said_left, const MeInfo& now);
// A guest's Rejoin run: the host's run is the one we left (done_run_id) and still takes players (gather, countdown or
// waves: the existing mid-run join); over / result / leaving: wait for the host's next one.
bool RejoinOpen(const std::optional<RunInfo>& host, std::uint32_t done_run_id);

// ---- design-trial-midrun-players-0152 P2: a player who comes to a run already on chooses it (Join run). ----
// A guest with no run of its own hears the host's run in `state`: too late to be taken along unasked (it is out of that
// run, the done-run state, until Join run). asked: it was there for the run's gather, or asked for it (Join / Rejoin run).
bool LateJoin(bool was_idle, RunState state, bool asked);
// A guest whose trip reached the arena in wave `arrived_wave`: it is in the arena (trial_me in_arena: counted, standing,
// its picks) from the next wave's start; in a gather or countdown at once. Until then it says travelling.
bool ArriveAt(std::uint16_t arrived_wave, std::uint16_t wave, RunState state);
// A player not seen in the arena before in this run says in_arena now.
bool JoinedRun(bool seen_in, const MeInfo& now);
// The banner that a run is on, for a player out of it who was never in it: once, then at each of the next two waves.
inline constexpr int kLateLines = 3;
bool LateLineDue(int said, std::uint16_t said_wave, const RunInfo& host);
// What each game still in the run says of another player, from his trial_me (one PlayerSeen a player and run).
struct PlayerSeen {
    bool part = false;   // he was there for the gather, or seen in the arena: his leaving is news
    bool in = false;     // seen in the arena
    bool left = false;   // "left the run" said
};
enum class RunNews : std::uint8_t { none, left, back, joined };
// first: our first look at this run (whoever is in the arena then was there before us: nothing to say).
RunNews NewsOf(PlayerSeen& p, const MeInfo& now, std::uint32_t run_id, RunState state, bool first);

std::vector<std::uint8_t> PackMe(const MeInfo& m);
std::optional<MeInfo> UnpackMe(std::span<const std::uint8_t> b);

// The players the gather waits for: those with a trial_me (solo: 1, ourselves), and how many of them say in_arena.
struct Party {
    int players = 1;
    int in_arena = 0;
};

// design-trial-seats-0145 S3: MOD_DATA coop/"trial_seats", a game's split-screen seats in the session (membership
// only, never a state): one byte count (at most kMostTrialSeats), then that many session numbers (1 and up).
inline constexpr std::size_t kMostTrialSeats = 3;
std::vector<std::uint8_t> PackSeats(std::span<const std::uint8_t> numbers);
std::optional<std::vector<std::uint8_t>> UnpackSeats(std::span<const std::uint8_t> b);
// A player's share of the gather: itself and the seats its trial_seats lists, all in the arena when its trial_me says
// so (its seats are made beside its Link).
Party PlayerShare(const MeInfo& m, std::size_t seats);
// Whether player 'number' is a seat that 'parent's trial_seats lists while that game is in the arena.
bool SeatInArena(std::uint8_t number, const MeInfo& parent, std::span<const std::uint8_t> seats);

// The times (fix-trial-clock-in-hold-0145). Every 'now' below is the RUN's clock: on the owner, the game's clock
// (hookshot's CoopGameClock: it steps only as the game runs its frames, at most 100 ms a frame), so a stall of the
// owner (a long load, a frozen window, a held game) pauses the run for everyone, waves, state times and the summary's
// time alike; at 30 fps it keeps the wall's pace. A guest's Now runs the owner's last value on by its own game clock
// until the next one (the wire's ms keep their unit). Only the link's watches take the WALL: Mirror's 'wall' stamp
// and HostLost (the 10 s rule), and the send rule (SendDue/Sent: the wire's pace).
class Run {
public:
    RunState State() const { return info_.state; }
    bool Idle() const { return info_.state == RunState::idle; }
    // Our game owns the run (solo or host); false: it mirrors the host's trial_run.
    bool Owner() const { return owner_; }
    // The run at "now": the clock run on (waves) and the state's time left counted down from the last value.
    RunInfo Now(std::uint64_t now) const;

    // ---- the owner (solo / host) ----
    // idle -> gather. False in any other state.
    bool Start(std::uint64_t now, std::uint32_t run_id, std::uint64_t seed, std::uint8_t arena, std::uint8_t flags);
    // The timed steps: gather -> countdown (everyone in, or 90 s with one in), countdown -> waves (wave 1, the clock
    // starts), over -> result. True when the state changed. A mirror's Tick does nothing.
    bool Tick(std::uint64_t now, const Party& party);
    // waves -> over (nobody standing). False in any other state.
    bool AllDown(std::uint64_t now);
    // The next wave (design-rogue-hordes' director): waves only, a higher number only.
    bool SetWave(std::uint16_t wave);
    // A kill of the run's enemies (design-rogue-hordes P1, the director's OnKill): the party's kill count. Its
    // experience goes to design-rogue-levelup's pool (CoopRogueModule's AddXpLocked, once per kill), not here, so
    // nothing is added twice. Waves only; it goes out with the next 1 s send.
    bool AddKill(std::uint32_t xp);
    // design-trial-midrun-players-0152 P1: the arena's head count at a wave start (the module's wave edge, before that
    // wave's plan): party_size, which the director's budget and bosses, the next level's need and the records read.
    // Owner and waves only; clamped 1..255. True when it changed (it goes out with the next 1 s send).
    bool SetParty(int in_arena);
    // The party's XP (design-rogue-levelup 4.0; P1): a kill's `points` (its kind's wave cost), waves only. Each level
    // that begins here takes party_size (the arena's head count, SetParty); the level under way keeps the count it
    // began with. The levels gained (sent at once).
    int AddXp(std::uint32_t points);
    // result -> gather with a new run id and seed (each game rewrites its run file).
    bool Again(std::uint64_t now, std::uint32_t run_id, std::uint64_t seed);
    // result -> leaving.
    bool Back(std::uint64_t now);
    // gather/countdown/waves/over/result -> leaving.
    bool End(std::uint64_t now);
    // leaving -> idle: the trip home is done.
    bool Home();
    // Any state -> idle at once (a trip that failed before the run file was mounted).
    void Cancel();

    // ---- a mirror (guest): the host's trial_run as received at "now" (idle clears) ----
    // 'wall': when it was heard, for HostLost. One clock for both: Mirror(in, now).
    void Mirror(const RunInfo& in, std::uint64_t now, std::uint64_t wall);
    void Mirror(const RunInfo& in, std::uint64_t now) { Mirror(in, now, now); }
    // P1d, host migration (design 4.3): the new host's mirror becomes the owner, same run id, seed, wave and clock
    // (as run on to "now"); its trial_run goes out at once. False when idle or already the owner.
    bool TakeOver(std::uint64_t now);
    // P1d: a guest that heard no host value for kNoHostMs ends its run as a disconnect (the module: Drop + home).
    // Never in leaving: our way home is under way (nothing is mirrored there, and the host's clean clear arrives as an
    // erased key, no value), so the host's value has nothing left to say (rca-guest-home-10s-0144).
    bool HostLost(std::uint64_t wall) const;   // (the wall: Mirror's 'wall' stamps)
    // fix-trial-host-cancel-wait-0145: a guest whose host, still in the session, cleared its trial_run itself (cleared:
    // CoopModData::Cleared): the host's run is over (its cancel, Abort), so ours ends at once (the module: Drop + home),
    // not by the 10 s rule as a disconnect. Never in leaving (as HostLost: our way home is under way already).
    bool HostCancelled(bool cleared) const;
    // A guest's own end (the host gone, our connection gone, a quit by hand): leaving, ours from here.
    void Drop(std::uint64_t now);
    // design-trial-midrun-players-0152 P3: a mirror whose owner is gone (no new host, or our link gone) in countdown,
    // waves or over: its own result, nothing sent; in the result already: that result, on our own time from here. False
    // in any other state (nothing to show: Drop), for an owner, and once orphaned. From here nothing of the session
    // moves it (HostLost, HostCancelled, TakeOver: false); Drop takes it home. 'wall': the time OrphanDone counts by.
    bool Orphan(std::uint64_t now, std::uint64_t wall);
    bool Orphaned() const { return orphaned_; }
    bool OrphanDone(std::uint64_t wall) const;   // the result has shown for kOrphanResultMs

    // ---- trial_run's send rule (owner): on a state/wave change (one send per 250 ms), else every 1 s in waves;
    // the idle value (cleared) once after a run. Wall times (the wire's pace, not the run's). ----
    bool SendDue(std::uint64_t now) const;
    void Sent(std::uint64_t now);

private:
    void Enter(RunState s, std::uint64_t now);
    std::uint32_t InState(std::uint64_t now) const;

    RunInfo info_;
    bool owner_ = true;
    std::uint64_t state_at_ = 0;   // left_ms_ counts from here
    std::uint32_t left_ms_ = 0;    // the state's time left at state_at_ (wider than the wire's u16)
    std::uint64_t clock_at_ = 0;   // info_.elapsed_ms counts from here (waves)
    bool dirty_ = false;
    bool ever_sent_ = false;
    std::uint64_t sent_at_ = 0;
    std::uint32_t heard_elapsed_ = 0;   // a mirror: elapsed_ms as the host sent it last (info_'s may be ours, run on)
    std::uint64_t heard_at_ = 0;   // a mirror: the last host value (Mirror's wall stamp)
    bool orphaned_ = false;        // a mirror whose owner is gone, at its own result (Orphan)
    std::uint64_t orphan_at_ = 0;  // (its wall)
    // The players the level under way began with (its need's party; party_size may have moved since, SetParty).
    // 0: not known here (a mirror taken over): found again from xp_need (LevelParty).
    int level_party_ = 0;
    int LevelParty() const;
};

// Why a run cannot start now ("" = it can): design 4.4's refusals, in this order.
struct StartAsk {
    RunState run = RunState::idle;
    bool folder_switch = true;    // false: an emulator kit (no folder switch at run time)
    bool session = false;
    bool host = false;
    bool race = false;
    bool hv = false;
    bool rando = false;
    std::vector<std::string> needs_update;   // players with no trial_me (an older game)
    bool file = true;             // a file played or one to continue
    bool event_fight = false;     // an event or a boss fight of ours (the title question cannot open)
    bool field_arena = false;     // design-rogue-field-arena F1: the next run's arena is the Hyrule Field circle ...
    bool field_reached = true;    // ... and the story file has reached Hyrule Field (CoopRogueArena::FieldReached)
};
std::string StartProblem(const StartAsk& a);

// ---- interplay (design 4.6, P1b): one switch every other mode reads ----
// The module says each frame whether a run is on (Run != idle) and whether it is a session's (host or guest). Any
// thread; lock free. Off (the default, and always without a run): every mode behaves as before.
void SetRunOn(bool on, bool session);
bool RunOn();
bool RunInSession();
// The line a refused command or row says in a run.
inline constexpr const char* kNotInRunLine = "Not during a Trial of Courage run.";

// What a mode does while a run is on (design 4.6, by table; tested in rogue_run_test).
enum class Mode : std::uint8_t {
    difficulty,     // enemy life/damage, extra enemies: ignored (the run's scaling is design-rogue-hordes')
    pvp,            // off whatever the host row says
    hv,             // Heroes vs Villains rows, /side, /round: refused (and HV never in force)
    race,           // the Race choice: refused (and race never in force)
    pause_world,    // forced on in a session run; solo: the game's own pause (unchanged)
    party_wait,     // off (the run's own gather waits)
    teleport,       // /teleport: refused
    resync,         // Resync from host: refused
    // (no row for enemy forms: design-rogue-core P2, forms as characters: a swap works in a run as anywhere)
    // (no row for split-screen seats: P2, they play player 1's run file with its picks, one game, one flag store)
};
enum class InRun : std::uint8_t { unchanged, refused, ignored, forced_on, off };
InRun Interplay(Mode m, bool run_on, bool session);

// ---- down but not out in a run (design 4.4, P1c): the module and coop_dbno_game.cpp, lock free ----
// A wave began (the module, at each new wave): a spectating player comes back up beside one standing. Taken once.
void SignalWaveStart();
bool TakeWaveStart();
// The run's result (the module, while state = result or leaving): every Link up again.
void SetReviveAll(bool on);
bool ReviveAll();
// fix-trial-bleed-out-in-pick-0153: the party's pause holds the world (a player of the run has a pick open; the level
// glue, with CoopPauseWorld::g_party_hold): the down clocks stand still, as the run's own clock does.
void SetPartyHeld(bool on);
bool PartyHeld();
// rca-trial-guest-again-0144 F1: the run's safe window: its result, its way home, and our own trip to the title out of
// a run (the start's, Again's, Back's). In it every Link is up (ReviveAll) and our Link is shielded (coop_dbno_game.cpp:
// the event shield's own path) with no PvP hit. No run: false whatever the step (solo story play untouched).
enum class TripStep : std::uint8_t { none, kit_to_title, again_to_title, back_to_title };
bool TripSafe(RunState s, TripStep step);
// The window as the module last set it (lock free: coop_dbno_game.cpp and coop_pvp_game.cpp read it each frame).
void SetTripSafe(bool on);
bool TripSafe();
// Nobody is standing in the run (coop_dbno_game.cpp, from the DBNO machine): the owner's Run::AllDown. Taken once.
void NoteAllDown();
bool TakeAllDown();

// design-rogue-core P1d: flags stay local (FlagWatcher::set_run, read by the hook each frame): set by the module from
// before a run's trip to the title until the story save's load is over.
void SetFlagsLocal(bool on);
bool FlagsLocal();

}  // namespace CoopRogue
