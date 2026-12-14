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
// player's "trial_me", 8 bytes. A length-0 trial_run is the cleared value = idle.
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
inline constexpr std::uint32_t kSendGapMs = 250;       // MOD_DATA: one send per 250 ms (docs/protocol.md)

// The arenas by id (trial_run's u8): design 2's fallback order, then design-rogue-field-arena F1's play circle
// (coop_rogue_arena.h kRows: the same names in the same order).
inline constexpr std::array<std::string_view, 4> kArenas{"BarinadeStage", "GanondorfStage", "StalfosWeakStage",
                                                        "HyruleField"};
std::optional<std::uint8_t> ArenaId(std::string_view scene);
std::string_view ArenaName(std::uint8_t id);   // (an unknown id: the first arena)

inline constexpr std::uint8_t kFlagSoloPause = 1;   // trial_run flags bit0: the game's own pause stops the run (solo)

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
    std::uint32_t elapsed_ms = 0;    // the run's clock: runs in waves only
    std::uint16_t state_left_ms = 0; // gather/countdown/over: ms left in the state (the wire's u16: the gather's
                                     // first 24.5 s of 90 read 65535)
    std::uint8_t party_size = 0;     // players when the countdown began
    bool operator==(const RunInfo&) const = default;
};

inline constexpr std::size_t kRunWireSize = 39;
inline constexpr std::size_t kMeWireSize = 8;
inline constexpr std::uint8_t kWireVersion = 1;

// idle -> empty (the cleared value).
std::vector<std::uint8_t> PackRun(const RunInfo& r);
// empty -> an idle RunInfo; a short value, version 0, an unknown state -> nothing. A newer version is read by its
// first 39 bytes (its fields are added after them).
std::optional<RunInfo> UnpackRun(std::span<const std::uint8_t> b);

struct MeInfo {
    Phase phase = Phase::idle;
    std::uint16_t kills = 0;
    std::uint8_t downs = 0;
    std::uint8_t revives = 0;
    bool operator==(const MeInfo&) const = default;
};
std::vector<std::uint8_t> PackMe(const MeInfo& m);
std::optional<MeInfo> UnpackMe(std::span<const std::uint8_t> b);

// The players the gather waits for: those with a trial_me (solo: 1, ourselves), and how many of them say in_arena.
struct Party {
    int players = 1;
    int in_arena = 0;
};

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
    // experience goes to design-rogue-levelup's pool (CoopRogueModule::AddXp, build-rogue-levelup-p1), not here, so
    // nothing is added twice. Waves only; it goes out with the next 1 s send.
    bool AddKill(std::uint32_t xp);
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
    void Mirror(const RunInfo& in, std::uint64_t now);
    // P1d, host migration (design 4.3): the new host's mirror becomes the owner, same run id, seed, wave and clock
    // (as run on to "now"); its trial_run goes out at once. False when idle or already the owner.
    bool TakeOver(std::uint64_t now);
    // P1d: a guest that heard no host value for kNoHostMs ends its run as a disconnect (the module: Drop + home).
    bool HostLost(std::uint64_t now) const;
    // A guest's own end (the host gone, our connection gone, a quit by hand): leaving, ours from here.
    void Drop(std::uint64_t now);

    // ---- trial_run's send rule (owner): on a state/wave change (one send per 250 ms), else every 1 s in waves;
    // the idle value (cleared) once after a run. ----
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
    std::uint64_t heard_at_ = 0;   // a mirror: the last host value (Mirror)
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
    bool split_seat = false;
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
    form_swap,      // enemy forms: refused (P1)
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
// Nobody is standing in the run (coop_dbno_game.cpp, from the DBNO machine): the owner's Run::AllDown. Taken once.
void NoteAllDown();
bool TakeAllDown();

// design-rogue-core P1d: flags stay local (FlagWatcher::set_run, read by the hook each frame): set by the module from
// before a run's trip to the title until the story save's load is over.
void SetFlagsLocal(bool on);
bool FlagsLocal();

}  // namespace CoopRogue
