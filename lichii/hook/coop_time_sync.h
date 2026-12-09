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
#pragma once

#include <atomic>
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

    // Issue 385 (tests only, the play-test bridge's settime): our game opened its clock gate for an asked set. From
    // then on every TIME_OF_DAY we send carries time_of_day::test_gate, and a game that hears the bit (a jump or the
    // host's plain word: a guest who joins later too) opens its own gate (GateWanted), so its clock moves to the set
    // time and runs instead of staying pinned to day. Our own TestGateOpened is kept through Reset (the flags stay
    // written in our game, so a session we host later opens its joiners' gates as well); a bit we only heard is
    // cleared on Reset, so a game that once joined a test session does not open the gates of later sessions' joiners.
    void TestGateOpened() { test_gate_own_ = true; }
    bool GateWanted() const { return test_gate_own_ || test_gate_heard_; }
    // Issue 385, in-game run of 92496dff2: a guest's settime set only its own clock. Its own set was left to be read
    // as a jump, and a guest's jump is not sent within kAfterLoadUs of a load or while a game set covers it, so the
    // host never heard it. The rule: a settime (host's or guest's) is the group's time. AskedSet (present thread, the
    // asked set handed to the setter) sends it as a jump at the next Tick, whatever the read jump rules say (dropped
    // when no Tick comes within kSetCoversUs), and our clock's jump to it in that time is not sent again or taken
    // back as a guest's reload.
    void AskedSet(std::uint32_t seconds, std::uint64_t now_us);

private:
    std::optional<std::uint32_t> asked_;       // AskedSet's time, for kSetCoversUs from asked_at_
    std::uint64_t asked_at_ = 0;
    bool asked_send_ = false;                  // asked_ still to go out as a jump
    bool test_gate_own_ = false;    // TestGateOpened: kept through Reset
    bool test_gate_heard_ = false;  // the bit heard this session: cleared on Reset
    std::optional<std::uint32_t> last_;  // our clock at the last tick
    std::uint64_t last_at_ = 0;
    std::uint64_t sent_at_ = 0;
    bool sent_once_ = false;
    std::uint64_t set_at_ = 0;
    bool set_once_ = false;
    std::optional<std::uint64_t> running_since_;  // our clock moved forward on every tick since
    std::optional<std::uint32_t> host_last_;  // the host's last plain TIME_OF_DAY
    bool host_running_ = false;  // its last two moved forward (not indoors, no time change)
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

// A set of the clock asked from outside the session's flow (the play-test bridge's `settime`, tests only): any thread
// asks, the present thread takes it once, in solo as well (the Setter's own call does the set; the host's clock then
// goes to the other games as any time set does).
class AskedSet {
public:
    // False (and nothing kept) for a time not under one day.
    bool Ask(std::uint32_t seconds) {
        if (seconds >= coop::protocol::kSecondsPerDay) {
            return false;
        }
        word_.store(kWaiting | seconds, std::memory_order_release);
        return true;
    }
    std::optional<std::uint32_t> Take() {
        const std::uint64_t w = word_.exchange(0, std::memory_order_acq_rel);
        if (w == 0) {
            return std::nullopt;
        }
        return static_cast<std::uint32_t>(w & 0xFFFFFFFFu);
    }

private:
    static constexpr std::uint64_t kWaiting = 1ull << 63;
    std::atomic<std::uint64_t> word_{0};
};


// The game's clock gate (docs/time.md "Clock gate"): its clock is pinned to a fixed daytime while HyruleField_ArriveEntrance
// (0x804aec99, the owl's flag) is 0 or HrlField_HasEnteredFirstTime_Adult (0x8592aa82) is 1. A kit save that never met the
// owl is gated, so an asked set (`settime`) took (the log said so) and the sky stayed day. A flag that cannot be read
// counts as open, so a build without the flag table is not held for nothing.
inline constexpr std::uint32_t kGateArriveFlag = 0x804aec99u;  // HyruleField_ArriveEntrance
inline constexpr std::uint32_t kGateAdultFlag = 0x8592aa82u;   // HrlField_HasEnteredFirstTime_Adult
inline bool ClockGateOpen(std::optional<bool> arrive, std::optional<bool> adult) {
    return arrive != std::optional<bool>(false) && adult != std::optional<bool>(true);
}

// An asked set waits until the gate is open (our test hook lifts it, then reads it back), at least a short moment so the
// game's own calc has run with it open, and at most a few seconds (then the set goes anyway, said in the log).
class AskedHold {
public:
    static constexpr std::uint64_t kMinUs = 500'000;
    static constexpr std::uint64_t kMaxUs = 3'000'000;
    void Hold(std::uint32_t seconds, std::uint64_t now_us) {
        seconds_ = seconds;
        since_ = now_us;
    }
    bool Holding() const { return seconds_.has_value(); }
    // The time to set now, or nothing yet. `timed_out` is set when the set goes with the gate still shut.
    std::optional<std::uint32_t> Release(std::uint64_t now_us, bool gate_open, bool& timed_out) {
        timed_out = false;
        if (!seconds_) {
            return std::nullopt;
        }
        const std::uint64_t waited = now_us - since_;
        if ((gate_open && waited >= kMinUs) || waited >= kMaxUs) {
            timed_out = !gate_open;
            const auto out = seconds_;
            seconds_.reset();
            return out;
        }
        return std::nullopt;
    }
private:
    std::optional<std::uint32_t> seconds_;
    std::uint64_t since_ = 0;
};

} // namespace CoopTime
