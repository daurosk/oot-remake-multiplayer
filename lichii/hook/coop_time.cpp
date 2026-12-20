// SPDX-License-Identifier: GPL-3.0-or-later
//
// The game's clock (build e0f3ccfaf50065ae, docs/time.md):
//   WorldMgr = [main + 0x4e7eab0] (the GOT slot 0x4c7e898 the AI node
//              ExecuteWmSetTime loads)
//   T        = [WorldMgr + 0x510], the time object
//   now      = the time record at T + 0x20, or T + 0x50 while bit 9 of
//              T + 8 is set (the getter 0x3452280 copies its +8 and +0x10):
//              u32 seconds since midnight at +8, u32 days at +0xc
//   set      = 0x34522d0(WorldMgr, seconds since midnight): ExecuteWmSetTime
//              calls it with hour * 3600 + minute * 60; it hands the time to
//              0xeee640(T, seconds, 1, -1)

#include "coop_time.h"
#include "coop_caller_orders.h"
#include "coop_session_gate.h"

#include <array>
#include <atomic>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <optional>
#include <string>
#include <variant>
#include <vector>

#include <fmt/format.h>
#include "common/logging.h"
#include "core/core.h"
#include "core/memory.h"
#include "coop/host/session.hpp"
#include "coop/net/client.hpp"
#include "coop/host/game_flags.hpp"
#include "coop_every.h"
#include "coop_flags.h"
#include "coop_puppet.h"
#include "coop_svc.h"
#include "coop_time_sync.h"
#include "coop_time_stamper.h"

namespace CoopTime {
namespace {

constexpr std::uint64_t kWorldMgrPtr = 0x4e7eab0;
constexpr std::uint64_t kTimeObject = 0x510;
constexpr std::uint64_t kTimeFlags = 0x8;
constexpr std::uint32_t kTimeOverride = 0x200;
constexpr std::uint64_t kTimeNow = 0x20;
constexpr std::uint64_t kTimeNowOverride = 0x50;
constexpr std::uint64_t kTimeAsked = 0x48;
constexpr std::uint64_t kSetTime = 0x34522d0;
// U15: the game's day-time stamp (AI node OneShotGameDataSetDayTimeStruct, execute main+0x28dc8b0; the flows'
// EventTriggerSetDayTimeStruct): the low word of [WorldMgr + 0x578]'s virtual slot 5 (+0x28), a count of in-game
// minutes that QueryGameDataCheckElapsedTime (main+0x2a01fb0) subtracts a stored stamp from (main+0x3420f00).
constexpr std::uint64_t kDayClock = 0x578;
constexpr std::uint64_t kDayClockNowSlot = 0x28;
constexpr std::uint64_t kMainTextSize = 0x3c47000;  // main's text (coop_puppet.h): a slot outside it is not called
constexpr std::uint64_t kStandLogUs = 30'000'000;   // U15: a clock standing this long is logged once
constexpr std::uint64_t kStandLogsMax = 50;
constexpr int kCallerOrder = CoopCallerOrders::kTime;  // after the puppets, spawn (10), fairy (20), objects (30)
constexpr std::uint64_t kDebugEveryUs = 2'000'000;

std::string Env(const char* name) {
#ifdef _WIN32
    char* value = nullptr;
    std::size_t size = 0;
    if (_dupenv_s(&value, &size, name) != 0 || value == nullptr) {
        return {};
    }
    std::string out(value);
    std::free(value);
    return out;
#else
    const char* value = std::getenv(name);
    return value != nullptr ? std::string(value) : std::string();
#endif
}

// The calc thread side: sets the clock when asked.
class Setter {
public:
    void Want(std::uint64_t main, std::uint32_t seconds) {
        std::lock_guard lock(mutex_);
        main_ = main;
        pending_ = seconds;
    }

    std::optional<CoopPuppet::Call> Step(CoopPuppet::Guest& guest, bool after_call) {
        std::lock_guard lock(mutex_);
        if (after_call || !pending_ || main_ == 0) {
            return std::nullopt;
        }
        const std::uint32_t seconds = *pending_;
        pending_.reset();
        std::uint64_t world = 0;
        std::uint64_t time = 0;
        if (!guest.Read(main_ + kWorldMgrPtr, &world, 8) || world == 0 ||
            !guest.Read(world + kTimeObject, &time, 8) || time == 0) {
            return std::nullopt;  // no world yet: the next Tick asks again
        }
        CoopPuppet::Call c;
        c.function = main_ + kSetTime;
        c.x[0] = world;
        c.x[1] = seconds;
        LOG_INFO(Core, "coop: time: set to {:02}:{:02}:{:02}", seconds / 3600, seconds / 60 % 60,
                 seconds % 60);
        return c;
    }

private:
    std::mutex mutex_;
    std::uint64_t main_ = 0;
    std::optional<std::uint32_t> pending_;
};

using CoopTimeStamper::Stamper;
constexpr CoopTimeStamper::Layout kStampAt{kWorldMgrPtr, kDayClock, kDayClockNowSlot, kMainTextSize};

template <typename T>
std::optional<T> Get(Core::Memory::Memory& memory, std::uint64_t address) {
    if (address < 0x1000 || !memory.IsValidVirtualAddressRange(address, sizeof(T))) {
        return std::nullopt;
    }
    T value{};
    memory.ReadBlockUnsafe(address, &value, sizeof(T));
    return value;
}

// OnGameSet's newest set, for the present thread: bit 63 set while one waits, the seconds below; and how many came.
std::atomic<std::uint64_t> g_game_set{0};
std::atomic<std::uint64_t> g_game_sets{0};
AskedSet g_asked_set;  // RequestSet's time (tests only: the play-test bridge's settime)
std::atomic<bool> g_test_run{false};  // SetTestRun: the play-test bridge is on
// ClockSeconds: bit 63 set once read, the seconds below.
std::atomic<std::uint64_t> g_clock_read{0};
void KeepClock(const std::optional<std::uint32_t>& seconds) {
    if (seconds) g_clock_read.store((1ull << 63) | *seconds, std::memory_order_release);
}

struct Glue {
    bool on = false;
    bool debug = false;
    CoopEvery::Every every{CoopEvery::kQuarterUs};
    std::uint64_t debug_at = 0;
    CoopSessionGate::Gate gate;  // the session's end seen before the quarter second (coop_session_gate.h)
    std::uint64_t unnamed_logged = 0;
    // OnGameSet's waiting set (bit 63 and the seconds), 0 when none.
    static std::uint64_t TakeGameSet() {
        return g_game_set.exchange(0, std::memory_order_acq_rel);
    }
    // LICHII_COOP_TIME_TEST_SET=<seconds>[@<delay s>] (tests only): <delay>
    // seconds (default 5) after joining and after each of its save loads, the
    // host sets its own clock there, as the Sun's Song would (TestSet).
    // Another game ignores it, so one switch list serves both games of a test.
    TestSet test_set;
    std::uint64_t joined_at = 0;
    // LICHII_COOP_TIME_TEST_DRIFT=<seconds>[@<delay s>] (tests only, issue
    // 192): <delay> seconds (default 60) after joining, a guest moves its own
    // seconds word <seconds> ahead (under kJumpSeconds, so it is no jump and
    // is not sent), as a slow drift would; the nudges must bring it back.
    // The host ignores it.
    std::optional<std::uint32_t> test_drift;
    std::uint64_t test_drift_delay_us = 60'000'000;
    bool nudges_off_logged = false;
    bool held_logged = false;  // clock-gate
    std::uint64_t catch_ups_logged = 0;
    std::uint64_t catch_ups_dropped_logged = 0;
    // fix-time-night-days: the game's own time locks, logged when they change.
    std::optional<GameTimeLocks> locks_logged;
    std::uint64_t locks_at = 0;
    Sync sync;
    Setter setter;
    AskedHold asked_hold;
    bool asked_local = false;  // asked_hold holds our own settime (not a time taken from the group; tests only)
    bool gate_lift_logged = false;
    Stamper stamper;
    // U15: what Read saw last (the record's days word and the flags), and how long our clock has stood.
    std::uint32_t read_days = 0;
    std::uint32_t read_flags = 0;
    std::optional<std::uint32_t> stand_value;
    std::uint64_t stand_since = 0;
    bool stand_logged = false;
    std::uint64_t stand_logs = 0;

    Glue() {
        on = Env("LICHII_COOP_TIME") != "0";
        const auto d = Env("LICHII_COOP_DEBUG_TIME");
        debug = !d.empty() && d != "0";
        if (const auto t = Env("LICHII_COOP_TIME_TEST_SET"); !t.empty()) {
            char* rest = nullptr;
            const unsigned long v = std::strtoul(t.c_str(), &rest, 10);
            std::uint64_t delay_us = 5'000'000;
            if (rest != nullptr && *rest == '@') {
                delay_us = std::strtoull(rest + 1, nullptr, 10) * 1'000'000;
            }
            if (v < coop::protocol::kSecondsPerDay) {
                test_set = TestSet(static_cast<std::uint32_t>(v), delay_us);
            }
        }
        if (const auto t = Env("LICHII_COOP_TIME_TEST_DRIFT"); !t.empty()) {
            char* rest = nullptr;
            const unsigned long v = std::strtoul(t.c_str(), &rest, 10);
            if (rest != nullptr && *rest == '@') {
                test_drift_delay_us = std::strtoull(rest + 1, nullptr, 10) * 1'000'000;
            }
            if (v > 0 && v < Sync::kJumpSeconds) {
                test_drift = static_cast<std::uint32_t>(v);
            }
        }
        // The clock's setter (time shared only) and the day-time stamp (U15: always, it is the game's own
        // trade state, not the shared clock) share one caller; a result goes to the stamper only if it made the call.
        CoopSvc::AddCaller(kCallerOrder, [this](CoopPuppet::Guest& guest, bool after_call, std::uint64_t result,
                                                std::uint64_t) -> std::optional<CoopPuppet::Call> {
            return CoopTimeStamper::Turn(stamper, kStampAt, guest, after_call, result, on,
                                         [&] { return setter.Step(guest, false); });
        });
        LOG_INFO(Core, "coop: time {}", on ? "shared" : "off (LICHII_COOP_TIME=0)");
    }

    static constexpr std::uint64_t kLocksEveryUs = 2'000'000;

    // fix-time-night-days (player report 2026-12-08): the game's clock gate and
    // Biggoron's Claim Check wait read flags co-op never writes. One line each
    // time they change, with the time object's two elapsed words (T + 0xc,
    // T + 0x10: whole minutes and the seconds carried) that the 72 h wait
    // counts, so a player's log says whether the game's lock held the clock.
    void LogLocks(Core::System& system, std::uint64_t main, std::uint32_t seconds) {
        CoopHook::EmulatorMemory game(system.ApplicationMemory(), main);
        coop::host::GameFlags flags(game);
        GameTimeLocks locks;
        locks.first_night = flags.get_bool(kFirstNightFlag);
        locks.arrived = flags.get_bool(kArrivedFlag);
        locks.deku_quest = flags.get_enum(kDekuQuest);
        locks.stamp = flags.get_uint(kBiggoronStamp);
        locks.trade_step = flags.get_enum(kTradeStep);
        sync.SetGateMayHold(ClockGateMayHold(locks));  // clock-gate: a host whose gate holds says "held"
        if (locks_logged && *locks_logged == locks) {
            return;
        }
        locks_logged = locks;
        auto& memory = system.ApplicationMemory();
        const auto world = Get<std::uint64_t>(memory, main + kWorldMgrPtr);
        const auto time = world && *world != 0 ? Get<std::uint64_t>(memory, *world + kTimeObject) : std::nullopt;
        const auto elapsed =
            time && *time != 0 ? Get<std::array<std::uint32_t, 2>>(memory, *time + 0xc) : std::nullopt;
        const auto b = [](const std::optional<bool>& v) { return v ? (*v ? "1" : "0") : "?"; };
        const auto x = [](const std::optional<std::uint32_t>& v) {
            return v ? fmt::format("{:#x}", *v) : std::string("?");
        };
        const auto gate = ClockGateHolds(locks);
        LOG_INFO(Core,
                 "coop: time: the game's time locks: first adult night {}, Hyrule Field arrived {}, quest {}: "
                 "clock gate {}; Claim Check stamp {} (trade step {}), elapsed words {}, clock {:02}:{:02} "
                 "(fix-time-night-days)",
                 b(locks.first_night), b(locks.arrived), x(locks.deku_quest),
                 gate ? (*gate ? "HOLDS (the game stops its clock at 20:00)" : "open") : "not known",
                 x(locks.stamp), x(locks.trade_step),
                 elapsed ? fmt::format("{:08x} {:08x}", (*elapsed)[0], (*elapsed)[1]) : std::string("?"),
                 seconds / 3600, seconds / 60 % 60);
    }

    // Seconds since midnight, or nullopt.
    std::optional<std::uint32_t> Read(Core::System& system, std::uint64_t main,
                                      std::uint64_t now_us) {
        auto& memory = system.ApplicationMemory();
        const auto world = Get<std::uint64_t>(memory, main + kWorldMgrPtr);
        const auto time =
            world && *world != 0 ? Get<std::uint64_t>(memory, *world + kTimeObject) : std::nullopt;
        if (!time || *time == 0) {
            return std::nullopt;
        }
        const std::uint32_t flags = Get<std::uint32_t>(memory, *time + kTimeFlags).value_or(0);
        const std::uint64_t record =
            *time + ((flags & kTimeOverride) != 0 ? kTimeNowOverride : kTimeNow);
        const auto raw = Get<std::array<std::uint32_t, 6>>(memory, record);
        const auto asked = Get<std::array<std::uint32_t, 2>>(memory, *time + kTimeAsked);
        if (!raw) {
            return std::nullopt;
        }
        read_flags = flags;
        read_days = (*raw)[3];
        if (debug && now_us - debug_at >= kDebugEveryUs) {
            debug_at = now_us;
            LOG_INFO(Core,
                     "coop: time: raw flags {:#x} record {:08x} {:08x} {:08x} {:08x} {:08x} "
                     "{:08x}, asked {:08x} {:08x}",
                     flags, (*raw)[0], (*raw)[1], (*raw)[2], (*raw)[3], (*raw)[4], (*raw)[5],
                     asked ? (*asked)[0] : 0u, asked ? (*asked)[1] : 0u);
        }
        // Seconds since midnight are the record's u32 at +8 (live, 2026-11-09:
        // 10:01 read 0x8ceb; +0xc counts days, it went up by one when a set
        // took the clock back to 00:00).
        const std::uint32_t seconds = (*raw)[2];
        if (seconds >= coop::protocol::kSecondsPerDay) {
            return std::nullopt;
        }
        return seconds;
    }

    // Issue 192: write our clock's seconds word directly (no time change, so
    // the world is not made again). Only when no time change or override
    // runs (ClockQuiet), and only if the word still holds what Tick read.
    // Our clock's seconds word (record + 8), only while no time change or
    // override runs (ClockQuiet: flags 0, or 0x4 that the game's first set leaves); 0 otherwise.
    static std::uint64_t QuietSecondsWord(Core::Memory::Memory& memory, std::uint64_t main) {
        const auto world = Get<std::uint64_t>(memory, main + kWorldMgrPtr);
        const auto time =
            world && *world != 0 ? Get<std::uint64_t>(memory, *world + kTimeObject) : std::nullopt;
        if (!time || *time == 0) {
            return 0;
        }
        const auto flags = Get<std::uint32_t>(memory, *time + kTimeFlags);
        return flags && ClockQuiet(*flags) ? *time + kTimeNow + 8 : 0;
    }

    void Nudge(Core::System& system, std::uint64_t main, std::uint32_t was, std::uint32_t to) {
        auto& memory = system.ApplicationMemory();
        const std::uint64_t word = QuietSecondsWord(memory, main);
        const auto current = word != 0 ? Get<std::uint32_t>(memory, word) : std::nullopt;
        if (!current ||
            static_cast<std::uint32_t>(std::abs(Ahead(was, *current))) > 60) {
            sync.NudgeNotWritten();
            return;
        }
        const std::uint32_t value = static_cast<std::uint32_t>(
            (static_cast<std::int64_t>(to) + Ahead(was, *current) +
             coop::protocol::kSecondsPerDay) % coop::protocol::kSecondsPerDay);
        memory.Write32(word, value);
        LOG_INFO(Core, "coop: time: nudged {:02}:{:02}:{:02} -> {:02}:{:02}:{:02}", *current / 3600,
                 *current / 60 % 60, *current % 60, value / 3600, value / 60 % 60, value % 60);
    }

    // The game's clock gate (docs/time.md "Clock gate"), tests only: open when the flags allow it; when shut, write
    // the owl flag 1 and the first adult night flag 0 so it opens on the game's next calc (logged once per shut).
    bool LiftGate(Core::System& system, std::uint64_t main) {
        CoopHook::EmulatorMemory memory(system.ApplicationMemory(), main);
        coop::host::GameFlags flags(memory);
        const auto arrive = flags.get_bool(kArrivedFlag);
        const auto adult = flags.get_bool(kFirstNightFlag);
        // The Deku Tree quest at Ready opens the gate whatever the flags say (ClockGateHolds): no save flag written.
        if (ClockGateOpen(arrive, adult) || flags.get_enum(kDekuQuest) == std::optional<std::uint32_t>(kQuestReady)) {
            gate_lift_logged = false;
            return true;
        }
        if (!gate_lift_logged) {
            gate_lift_logged = true;
            LOG_INFO(Core, "coop: time: test set: the game's clock gate is shut (owl flag {}, first adult night flag {}): opening it",
                     arrive ? static_cast<int>(*arrive) : -1, adult ? static_cast<int>(*adult) : -1);
        }
        if (arrive == std::optional<bool>(false)) {
            coop::host::GameFlags::set_bool(memory, kArrivedFlag, true);
        }
        if (adult == std::optional<bool>(true)) {
            coop::host::GameFlags::set_bool(memory, kFirstNightFlag, false);
        }
        return false;
    }

    // U15 (holy, 2026-12-08: Sacred Forest Meadow never turned night): one line when our clock has stood for
    // kStandLogUs and one when it runs again, with the record's day word and flags, so a log shows where and how
    // long the game kept its clock still (indoors, a dungeon, a menu, an event, or the clock gate of docs/time.md).
    void Standing(std::optional<std::uint32_t> now, std::uint64_t now_us) {
        if (!now) {
            stand_value.reset();
            stand_logged = false;
            return;
        }
        if (stand_value != now) {
            if (stand_logged) {
                LOG_INFO(Core, "coop: time: our clock runs again at {:02}:{:02}:{:02} (day {}) after standing {} s (U15)",
                         *now / 3600, *now / 60 % 60, *now % 60, read_days, (now_us - stand_since) / 1'000'000);
            }
            stand_value = now;
            stand_since = now_us;
            stand_logged = false;
            return;
        }
        if (!stand_logged && now_us - stand_since >= kStandLogUs && stand_logs < kStandLogsMax) {
            stand_logged = true;
            ++stand_logs;
            LOG_INFO(Core,
                     "coop: time: our clock stands at {:02}:{:02}:{:02} (day {}, flags {:#x}) for {} s: indoors, a "
                     "dungeon, a menu or event, or the game's clock gate (docs/time.md; U15)",
                     *now / 3600, *now / 60 % 60, *now % 60, read_days, read_flags, kStandLogUs / 1'000'000);
        }
    }

    void Frame(Core::System& system, std::uint64_t main, coop::host::Session* session,
               std::uint64_t now_us, bool in_event, bool paused) {
        if (!on) {
            return;
        }
        if (main != 0) {  // tests only (settime): in solo too, before the session's gate
            if (const auto asked = g_asked_set.Take()) {
                LOG_INFO(Core, "coop: time: test set to {} (asked)", *asked);
                asked_hold.Hold(*asked, CoopEvery::NowUs());
                asked_local = true;  // issue 385: this hold is our settime, sent to the group when set
                sync.TestGateOpened();  // issue 385: the others open their gates too
            }
            if (asked_hold.Holding()) {  // the game's clock gate shut means the sky stays day: open it first
                const auto now_real = CoopEvery::NowUs();
                const bool open = LiftGate(system, main);
                bool timed_out = false;
                if (const auto t = asked_hold.Release(now_real, open, timed_out)) {
                    if (timed_out) {
                        LOG_INFO(Core, "coop: time: test set: the clock gate is still shut after 3 s: setting anyway");
                    }
                    setter.Want(main, *t);
                    if (asked_local && session != nullptr && now_us != 0) {
                        sync.AskedSet(*t, now_us);  // issue 385: the group's time, the host's too
                    }
                    asked_local = false;
                }
            }
        }
        const auto step =
            gate.Next(main != 0 && now_us != 0 && session != nullptr, [&] { return every.Due(CoopEvery::NowUs()); });
        if (step == CoopSessionGate::Step::forget) {
            sync.Reset();
            nudges_off_logged = false;
            catch_ups_dropped_logged = 0;
        }
        if (step == CoopSessionGate::Step::forget || step == CoopSessionGate::Step::idle) {
            // (field arena F2: the clock for the night swap, solo too, once a second)
            static std::uint64_t clock_at_us = 0;
            const std::uint64_t mono_us = CoopEvery::NowUs();
            if (main != 0 && ((debug && every.Due(mono_us)) || mono_us - clock_at_us >= 1'000'000)) {
                clock_at_us = mono_us;
                KeepClock(Read(system, main, now_us));
            }
            return;
        }
        if (step == CoopSessionGate::Step::wait) {
            return;
        }
        const auto now = Read(system, main, now_us);
        KeepClock(now);
        Standing(now, now_us);
        if (step == CoopSessionGate::Step::join) {
            joined_at = now_us;
            test_set.Joined(now_us);
        }
        const bool host = session->with_client([](coop::net::Client& c) { return c.is_host(); });
        if (const auto t = test_set.Due(now_us, host, now.has_value())) {
            LOG_INFO(Core, "coop: time: test set to {}", *t);
            setter.Want(main, *t);
        }
        if (test_drift && now && now_us - joined_at >= test_drift_delay_us) {
            auto& memory = system.ApplicationMemory();
            const std::uint64_t word = host ? 0 : QuietSecondsWord(memory, main);
            if (host) {
                test_drift.reset();
            } else if (word != 0) {
                const std::uint32_t value = (*now + *test_drift) % coop::protocol::kSecondsPerDay;
                memory.Write32(word, value);
                LOG_INFO(Core, "coop: time: test drift {} s -> {:02}:{:02}:{:02}", *test_drift,
                         value / 3600, value / 60 % 60, value % 60);
                test_drift.reset();
                return;  // the next tick reads the moved clock
            }
        }
        if (now && now_us - locks_at >= kLocksEveryUs) {
            locks_at = now_us;
            LogLocks(system, main, *now);
        }
        std::vector<coop::protocol::Message> send;
        if (const std::uint64_t set = TakeGameSet(); set != 0) {
            sync.GameSet(static_cast<std::uint32_t>(set));  // the game's own time change (the world hook's wrap)
        }
        if (const std::uint64_t unnamed = sync.UnnamedJumps(); unnamed != unnamed_logged) {
            unnamed_logged = unnamed;
            LOG_INFO(Core, "coop: time: a clock jump that no time set of the game named ({} so far): sent as read", unnamed);
        }
        sync.SetEvent(in_event);  // issue 192: no nudge during a cutscene
        sync.SetPaused(paused, now_us);  // row 164 follow-up: a host back from its pause makes up the time
        sync.SetTestRun(g_test_run.load(std::memory_order_relaxed));  // a player's game ignores a heard test gate
        auto target = sync.Tick(now, host, now_us, send);
        if (sync.GateWanted()) {  // issue 385: a test set's gate (ours or another game's): open ours, set behind it
            const bool open = asked_hold.Holding() ? false : LiftGate(system, main);
            if (target && !open) {
                asked_hold.Hold(*target, CoopEvery::NowUs());
                asked_local = false;  // a time we took, not ours to send
                target.reset();
            }
        }
        if (target) {
            setter.Want(main, *target);
        }
        if (const auto nudge = sync.TakeNudge()) {
            Nudge(system, main, *now, *nudge);
        }
        if (sync.CatchUps() != catch_ups_logged) {
            catch_ups_logged = sync.CatchUps();
            LOG_INFO(Core, "coop: time: back from our pause as host: our clock made up the time it stood (row 164 "
                           "follow-up; {} so far)", catch_ups_logged);
        }
        if (sync.CatchUpsDropped() != catch_ups_dropped_logged) {
            catch_ups_dropped_logged = sync.CatchUpsDropped();
            LOG_INFO(Core, "coop: time: our clock jumped inside a pause or an event: the time it stood before is not "
                           "made up on the new time (pause-run-v2 phase 3; {} so far)", catch_ups_dropped_logged);
        }
        if (sync.Held() != held_logged) {
            held_logged = sync.Held();
            LOG_INFO(Core, "coop: time: {} (clock-gate, docs/time.md \"Clock gate\")",
                     !held_logged ? "the clock gate no longer holds the host's clock"
                     : host       ? "our clock gate holds our clock: every guest's clock is held to ours"
                                  : "the host's clock gate holds its clock: ours is held to it");
        }
        if (sync.NudgesOff() && !nudges_off_logged) {
            nudges_off_logged = true;
            LOG_INFO(Core, "coop: time: nudges did not hold; only the hourly set is left (issue 192)");
        }
        if (send.empty()) {
            return;
        }
        session->with_client([&](coop::net::Client& c) {
            for (const auto& m : send) {
                const auto& t = std::get<coop::protocol::TimeOfDay>(m);
                const bool jump = (t.flags & coop::protocol::time_of_day::jump) != 0;
                const bool sent = c.send(m);
                if (jump || debug) {
                    LOG_INFO(Core, "coop: time: sent {:02}:{:02}{}{}", t.seconds / 3600,
                             t.seconds / 60 % 60, jump ? " (jump)" : "", sent ? "" : " (not sent)");
                }
            }
        });
    }
};

Glue& TheGlue() {
    static Glue glue;  // kept for the whole run: the cave holds its setter
    return glue;
}

} // namespace

void Frame(Core::System& system, std::uint64_t main_base, coop::host::Session* session,
           std::uint64_t server_now_us, bool in_event, bool paused) {
    TheGlue().Frame(system, main_base, session, server_now_us, in_event, paused);
}

std::optional<std::uint32_t> ClockSeconds() {
    const std::uint64_t v = g_clock_read.load(std::memory_order_acquire);
    if ((v >> 63) == 0) return std::nullopt;
    return static_cast<std::uint32_t>(v & 0xffffffffu);
}

bool RequestSet(std::uint32_t seconds) {
    return g_asked_set.Ask(seconds);
}

void SetTestRun(bool on) {
    g_test_run.store(on, std::memory_order_relaxed);
}

void OnGameSet(std::uint32_t seconds, std::uint32_t mode, std::int32_t days) {
    g_game_set.store((1ull << 63) | seconds, std::memory_order_release);
    const std::uint64_t n = g_game_sets.fetch_add(1, std::memory_order_relaxed) + 1;
    if (n <= 20 || n % 100 == 0) {  // which of the game's time changes come here, and how often (loads?)
        LOG_INFO(Core, "coop: time: the game set its clock to {:02}:{:02}:{:02} (mode {}, days {}; set {} of this run)",
                 seconds / 3600 % 100, seconds / 60 % 60, seconds % 60, mode, days, n);
    }
}

void WantDayTimeStamp(std::uint64_t main_base) {
    TheGlue().stamper.Want(main_base);
}

std::optional<std::uint32_t> TakeDayTimeStamp() {
    return TheGlue().stamper.Take();
}

void SaveLoaded(std::uint64_t server_now_us) {
    if (server_now_us != 0) {
        TheGlue().sync.SaveLoaded(server_now_us);
        TheGlue().test_set.SaveLoaded(server_now_us);  // tests only: the save's time replaced the test's
    }
}

void Loading(std::uint64_t server_now_us) {
    if (server_now_us != 0) {
        TheGlue().sync.Loading(server_now_us);
    }
}

void OnEvent(const coop::net::Event& event) {
    if (event.kind == coop::net::EventKind::message) {
        TheGlue().sync.Receive(event.message);
    }
}

} // namespace CoopTime
