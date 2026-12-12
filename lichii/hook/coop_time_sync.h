// SPDX-License-Identifier: GPL-3.0-or-later
//
// Time of day, the same in every game (docs/time.md). No emulator code:
// coop_time.cpp reads the game's clock and sets it; this decides what to send
// and when to set. Tested in tests/lichii/time_test.cpp.
//
// - The host sends TIME_OF_DAY about once a second.
// - Another game moves its clock to the host's once when it joins, when it
//   is more than kDriftSeconds off (either way round midnight). After that
//   only when it is more than kResyncSeconds off, its own clock has run for
//   kRunningForUs, the host's clock runs too (its last two TIME_OF_DAY moved
//   forward), and kSetEveryUs has passed since the last set (issue 159:
//   every set runs the game's time change, which makes the area's grass and
//   objects again and stops the clock for some seconds; with a two-minute
//   limit that stop put the guest past the limit again, so it set its clock,
//   and remade its world, every two or three seconds).
// - A game whose clock jumped by itself (the Sun's Song, a night's sleep, an
//   event) sends TIME_OF_DAY with the jump bit at once; every other game, the
//   host's too, takes it. A jump we caused by setting the clock is not sent.
// - Between the two (issue 192): a guest whose running clock is more than
//   kNudgeSeconds and at most kResyncSeconds off the host's running clock is
//   nudged: the clock's seconds word is written directly (no time change, so
//   no world remake), at most kNudgeStepSeconds at a time and once per
//   kNudgeEveryUs. If kNudgeTries nudges in a row do not bring the clocks
//   within kNudgeSeconds, the game keeps its own clock elsewhere and nudges
//   stop for the session (the hourly set still works).
// - A save load moves the clock to the save's time. The host's goes out as a
//   jump (the group follows the host's save). A guest's does not: it would
//   set the host's clock, and remake the host's world, every time a guest
//   loads (each autotest's guest did, issue 159); the guest takes the host's
//   clock again instead, as on joining. The same for any jump a guest reads
//   while or just after its Link could not be read (a reload, a death).
// - On Hookshot the game's own time function is wrapped (GameSet, docs/time.md
//   "Through the game's own function"): a jump is then the game's set itself,
//   known at once and with its exact time, not a guess from two reads half an
//   hour apart. The read's jump stays as a net for a jump no set named.
// - clock-gate (NEXT130/131): a host whose game's clock gate holds its clock
//   (SetGateMayHold, and the clock stood kRunningForUs) says "held" in its
//   word. Its clock never moves, so a guest whose own gate is open would run
//   away from it for good (the rules above wait for the host's clock to run:
//   indoors it stands only for a while). A guest holds its clock to a held
//   word: set when an hour off, nudged on every tick when a minute off. A
//   held host takes no jump: the gate would pin its clock back, and the set
//   would only remake its world.
#pragma once

#include <cstdint>
#include <mutex>
#include <optional>
#include <vector>

#include "coop/protocol/messages.hpp"

namespace CoopTime {

// Seconds from a to b the short way round midnight (-43200 to 43199).
std::int32_t Ahead(std::uint32_t a, std::uint32_t b);

// What the hook gives Sync::SetPaused each frame: whether our game may have stopped its clock for something the
// others' clocks run on through. Row 164 follow-up: a game menu in front that stops the world (`menu_paused`: no
// event of ours, not under "World runs"). pause-run-v2 phase 3: also an event in our game while the host's "World
// runs" is in force (`event_running`, `world_runs_in_force`): the others' worlds and clocks never stop for it, so a
// host whose game stood its clock in the event makes the time up after it, as after a pause (only the reads where
// the clock stood count: a clock that ran through the event makes nothing up). Not in force: an event is no pause
// here (solo, co-op idle and option off are as before).
inline bool ClockMayStand(bool menu_paused, bool event_running, bool world_runs_in_force) {
    return menu_paused || (world_runs_in_force && event_running);
}

class Sync {
public:
    static constexpr std::uint64_t kSendEveryUs = 1'000'000;
    static constexpr std::uint32_t kDriftSeconds = 120;  // two in-game minutes: on joining, a jump
    static constexpr std::uint32_t kResyncSeconds = 3'600;  // one in-game hour: while playing
    static constexpr std::uint32_t kJumpSeconds = 1'800;  // half an hour in one read
    static constexpr std::uint64_t kSetEveryUs = 60'000'000;
    static constexpr std::uint64_t kRunningForUs = 2'000'000;  // our clock runs: no change, not indoors
    static constexpr std::uint64_t kQuietAfterSetUs = 3'000'000;  // our own set is no jump
    static constexpr std::uint32_t kNudgeSeconds = 60;  // half a real second: closer is in sync
    static constexpr std::uint32_t kNudgeStepSeconds = 600;  // ten in-game minutes per nudge at most
    static constexpr std::uint64_t kNudgeEveryUs = 1'000'000;
    static constexpr int kNudgeTries = 8;
    static constexpr std::uint64_t kAfterLoadUs = 5'000'000;  // a guest's jump this soon after its load is not sent
    static constexpr std::uint64_t kRejoinAfterUs = 1'000'000;  // then the host's clock is taken

    // Network thread: TIME_OF_DAY from the others. Applied on the next Tick.
    void Receive(const coop::protocol::Message& message);

    // Present thread, a few times a second. `now` is our clock (nullopt when
    // it cannot be read: no game, a load), `host` whether we host. Fills
    // `send`; returns the time to set our clock to, if any.
    std::optional<std::uint32_t> Tick(std::optional<std::uint32_t> now, bool host,
                                      std::uint64_t now_us,
                                      std::vector<coop::protocol::Message>& send);

    // Present thread, before Tick: the game's own time function (main +
    // 0xeee640, every time change goes through it: an AI node's set, the
    // Sun's Song, a night's sleep, a save's time, and our own set) set the
    // clock to `seconds` since the last tick. The next Tick with a readable
    // clock sends it as a jump when it moved our clock (the last one read)
    // by more than kDriftSeconds, under the same rules as a jump that was
    // read: not our own set, not a guest's load. From the first GameSet on,
    // a jump that is read within kSetCoversUs of a set is that set's and is
    // not sent again; one that no set named is sent as before and counted.
    void GameSet(std::uint32_t seconds);
    static constexpr std::uint64_t kSetCoversUs = 10'000'000;
    // Jumps read that no GameSet named, since GameSet was first called.
    std::uint64_t UnnamedJumps() const { return unnamed_jumps_; }
    // Present thread, after Tick: the value to write into our clock's
    // seconds word (a nudge, issue 192), if any. Taken once.
    std::optional<std::uint32_t> TakeNudge();
    // A nudge could not be written (the clock is in a time change): forget it.
    void NudgeNotWritten();
    // Present thread, before Tick: whether our Link is in an event (a
    // cutscene, a talk). No nudge is made while one runs; a nudge still due
    // runs after it.
    void SetEvent(bool running) { in_event_ = running; }
    // clock-gate: the game's clock gate may hold our clock (ClockGateMayHold of our flags). Present thread, before
    // Tick. A host whose clock also stood kRunningForUs says "held".
    void SetGateMayHold(bool may_hold) { gate_may_hold_ = may_hold; }
    // Our last word went out held (host), or the host's last word was held (guest).
    bool Held() const { return held_; }
    // Row 164 follow-up: our game is paused (a game menu in front, no event of ours). Present thread, before Tick,
    // same clock as Tick's now_us. A host back from a pause moves its own clock on by what it missed (only the
    // reads where a clock that ran before the pause stood), so the guests, whose clocks ran on, are not nudged back to it (their sky ran backwards after every pause).
    void SetPaused(bool paused, std::uint64_t now_us);
    static constexpr double kDefaultRate = 120.0;  // in-game seconds a real second (docs/time.md), until measured
    // Nudges stopped for this session (they did not hold).
    bool NudgesOff() const { return nudges_off_; }
    std::uint64_t CatchUps() const { return catch_ups_; }  // a host's catch-ups after its pause, all told
    // pause-run-v2 phase 3: pauses whose stood time was dropped because the clock jumped inside them (an event that
    // sets the time, a Sun's Song, a jump from another game): the new time is the group's, nothing is made up on it.
    std::uint64_t CatchUpsDropped() const { return catch_up_dropped_; }
    // Present thread: a save was loaded in our game just now (the hook's
    // "save load seen"). Same clock as Tick's now_us.
    void SaveLoaded(std::uint64_t now_us);
    // Present thread: our Link cannot be read this frame (a load, a death's
    // reload, a door). A guest's jump within kAfterLoadUs of it is not sent
    // either; the host's clock is then taken as after a save load. Issue 159:
    // a reload that brings no flags back logs no "save load seen" (Alex's hand test 2026-11-11, game A,
    // 245.8 s: the actor list fell to 8, the jump was read 0.6 s later).
    void Loading(std::uint64_t now_us);

    void Reset();

private:
    std::optional<std::uint32_t> last_;  // our clock at the last tick
    std::uint64_t last_at_ = 0;
    std::uint64_t sent_at_ = 0;
    bool sent_once_ = false;
    std::uint64_t set_at_ = 0;
    bool set_once_ = false;
    std::optional<std::uint64_t> running_since_;  // our clock moved forward on every tick since
    std::optional<std::uint32_t> host_last_;  // the host's last plain TIME_OF_DAY
    bool host_running_ = false;  // its last two moved forward (not indoors, no time change)
    bool gate_may_hold_ = false;  // SetGateMayHold
    std::optional<std::uint64_t> stood_since_;  // our clock did not move on every tick since
    bool held_ = false;  // Held()
    bool joined_ = false;  // the host's first plain TIME_OF_DAY was taken (or kept)
    std::optional<std::uint64_t> load_at_;  // our last save load
    bool rejoin_ = false;  // a guest after its load: take the host's clock as on joining

    std::optional<std::uint32_t> nudge_;  // to write, taken by TakeNudge
    std::uint64_t nudge_at_ = 0;
    bool in_event_ = false;
    bool paused_ = false;             // SetPaused
    std::uint64_t catch_up_dropped_ = 0;  // catch-ups dropped by a clock jump inside the pause (pause-run-v2 phase 3)
    bool pause_from_moving_ = false;  // our clock ran just before the pause began (not indoors, no time change)
    bool moving_ = false;             // our clock's last step outside a pause moved forward
    std::uint64_t catch_up_us_ = 0;  // real time our clock stood in a pause that stopped it, to make up
    std::uint64_t catch_ups_ = 0;
    double rate_ = 0;  // our clock's in-game seconds a real second while it runs (0: not measured yet)
    int nudge_tries_ = 0;  // nudges in a row without getting within kNudgeSeconds
    bool nudges_off_ = false;

    std::optional<std::uint32_t> game_set_;  // GameSet, until a Tick with a clock
    bool set_events_ = false;  // GameSet was called once: the game's sets come as events
    std::optional<std::uint64_t> game_set_at_;  // the Tick that took the last one
    std::uint64_t unnamed_jumps_ = 0;
    std::mutex inbox_mutex_;
    std::vector<coop::protocol::TimeOfDay> inbox_;
};

// LICHII_COOP_TIME_TEST_SET (tests only): when the host sets its own clock.
// Once <delay> after joining, and again <delay> after each save load the host
// sees: a save load moves the clock to the save's time (the game's own set,
// mode 0), so a set made at the title was lost when the save loaded
// (time-sync-b: hs-graveyard 2026-11-14, the host set 20:00 at the title, its
// save then loaded at 11:59 and both games played the run in daylight).
class TestSet {
public:
    TestSet() = default;
    TestSet(std::uint32_t seconds, std::uint64_t delay_us) : seconds_(seconds), delay_us_(delay_us) {}
    bool On() const { return seconds_.has_value(); }
    void Joined(std::uint64_t now_us) { Arm(now_us); }
    void SaveLoaded(std::uint64_t now_us) { Arm(now_us); }
    // The time to set now, once per arm; nullopt otherwise. Only the host
    // sets; another game drops the arm. Waits for a readable clock.
    std::optional<std::uint32_t> Due(std::uint64_t now_us, bool host, bool clock) {
        if (!seconds_ || !armed_at_ || !clock || now_us - *armed_at_ < delay_us_) {
            return std::nullopt;
        }
        armed_at_.reset();
        return host ? seconds_ : std::nullopt;
    }

private:
    void Arm(std::uint64_t now_us) {
        if (seconds_) {
            armed_at_ = now_us;
        }
    }
    std::optional<std::uint32_t> seconds_;
    std::uint64_t delay_us_ = 5'000'000;
    std::optional<std::uint64_t> armed_at_;
};

// The game's own time locks, read for the log (fix-time-night-days, player
// report 2026-12-08: "never night in Sacred Forest Meadow", "Biggoron keeps
// saying wait 3 days"). None of these is ever written by co-op. Each read is
// nullopt when the flag could not be read.
struct GameTimeLocks {
    std::optional<bool> first_night;          // Bool HrlField_HasEnteredFirstTime_Adult
    std::optional<bool> arrived;              // Bool HyruleField_ArriveEntrance
    std::optional<std::uint32_t> deku_quest;  // the quest the clock gate reads (Enum value hash)
    std::optional<std::uint32_t> stamp;       // UInt GetSwordBigGoron_ElapsedTime (Claim Check stamp)
    std::optional<std::uint32_t> trade_step;  // Enum Step_SubEvent_GetSwordBigGoron
    bool operator==(const GameTimeLocks&) const = default;
};
inline constexpr std::uint32_t kFirstNightFlag = 0x8592aa82;
inline constexpr std::uint32_t kArrivedFlag = 0x804aec99;
inline constexpr std::uint32_t kDekuQuest = 0x4dbca27f;
inline constexpr std::uint32_t kQuestReady = 0x17bfaa46;
inline constexpr std::uint32_t kBiggoronStamp = 0x5f25cafb;
inline constexpr std::uint32_t kTradeStep = 0x26a2e01c;

// Whether the game's clock gate (docs/time.md "Clock gate", main+0x345c020)
// holds the clock: speed 0, pinned to 20:00. It holds while the quest is not
// at Ready and either Hyrule Field was never arrived at or the first adult
// night's flag is set. nullopt when an input it needs was not read.
std::optional<bool> ClockGateHolds(const GameTimeLocks& locks);

// clock-gate: whether the gate may hold the clock: it holds, or it is not known
// and an input that holds was read (NEXT130: the host's quest was not read,
// Hyrule Field arrived 0). Sync says "held" only if the clock also stands.
bool ClockGateMayHold(const GameTimeLocks& locks);

} // namespace CoopTime
