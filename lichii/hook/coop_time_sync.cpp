// SPDX-License-Identifier: GPL-3.0-or-later
#include "coop_time_sync.h"

#include <algorithm>

#include <utility>

#include <cstdlib>
#include <variant>

namespace CoopTime {

namespace proto = coop::protocol;

std::int32_t Ahead(std::uint32_t a, std::uint32_t b) {
    const auto day = static_cast<std::int32_t>(proto::kSecondsPerDay);
    std::int32_t d = static_cast<std::int32_t>(b % proto::kSecondsPerDay) -
                     static_cast<std::int32_t>(a % proto::kSecondsPerDay);
    if (d >= day / 2) {
        d -= day;
    } else if (d < -day / 2) {
        d += day;
    }
    return d;
}

void Sync::Receive(const proto::Message& message) {
    const auto* t = std::get_if<proto::TimeOfDay>(&message);
    if (t == nullptr || t->seconds >= proto::kSecondsPerDay) {
        return;
    }
    std::lock_guard lock(inbox_mutex_);
    if (inbox_.size() < 256) {
        inbox_.push_back(*t);
    }
}

void Sync::SaveLoaded(std::uint64_t now_us) {
    load_at_ = now_us;
    rejoin_ = true;  // a guest takes the host's next word, once (the host: dropped in Tick)
}

void Sync::Loading(std::uint64_t now_us) {
    load_at_ = now_us;
}

void Sync::GameSet(std::uint32_t seconds) {
    set_events_ = true;
    if (seconds < proto::kSecondsPerDay) game_set_ = seconds;
}

void Sync::AskedSet(std::uint32_t seconds, std::uint64_t now_us) {
    if (seconds >= proto::kSecondsPerDay) return;
    asked_ = seconds;
    asked_at_ = now_us;
    asked_send_ = true;
    set_at_ = now_us;  // our set: quiet, and no resync to the host's old clock for a while
    set_once_ = true;
    rejoin_ = false;   // our set is the group's time now, not a reload's to take back
}

void Sync::Reset() {
    asked_.reset();
    asked_at_ = 0;
    asked_send_ = false;
    test_gate_heard_ = false;  // issue 385: only our own test set's gate outlives the session
    game_set_.reset();
    game_set_at_.reset();
    last_.reset();
    last_at_ = 0;
    sent_at_ = 0;
    sent_once_ = false;
    set_at_ = 0;
    set_once_ = false;
    running_since_.reset();
    host_last_.reset();
    host_running_ = false;
    gate_may_hold_ = false;
    stood_since_.reset();
    held_ = false;
    joined_ = false;
    nudge_.reset();
    nudge_at_ = 0;
    nudge_tries_ = 0;
    nudges_off_ = false;
    nudge_from_.reset();
    paused_ = false;
    catch_up_dropped_ = 0;
    pause_from_moving_ = false;
    moving_ = false;
    catch_up_us_ = 0;
    load_at_.reset();
    rejoin_ = false;
    std::lock_guard lock(inbox_mutex_);
    inbox_.clear();
}

void Sync::SetPaused(bool paused, [[maybe_unused]] std::uint64_t now_us) {
    // Only a pause that stopped a running clock is made up: indoors (or in a time change) the clock stood anyway.
    if (paused && !paused_) pause_from_moving_ = moving_;
    paused_ = paused;
}

std::optional<std::uint32_t> Sync::Tick(std::optional<std::uint32_t> now, bool host,
                                        std::uint64_t now_us,
                                        std::vector<proto::Message>& send) {
    if (!now) {
        last_.reset();  // a load: the next read is no jump
        nudge_from_.reset();
        running_since_.reset();
        stood_since_.reset();
        // Issue 385: a jump waits for the next read (it is sent once). Only the newest jump is kept: plain words come
        // again every second, and a full inbox (256) would keep the oldest and drop the newest words.
        std::lock_guard lock(inbox_mutex_);
        std::optional<proto::TimeOfDay> jump;
        for (const auto& t : inbox_) {
            if (test_run_ && (t.flags & proto::time_of_day::test_gate) != 0) test_gate_heard_ = true;
            if ((t.flags & proto::time_of_day::jump) != 0) jump = t;
        }
        inbox_.clear();
        if (jump) inbox_.push_back(*jump);
        return std::nullopt;
    }
    std::vector<proto::TimeOfDay> inbox;
    {
        std::lock_guard lock(inbox_mutex_);
        inbox.swap(inbox_);
    }
    // fix-ff-guest-clock-drift-0144: the first read after a nudge says whether the game kept it (nearer the written
    // value than the clock before the write). A kept nudge is no failed try: a clock that runs fast (fast-forward)
    // needs a nudge every second and must not turn nudges off for the session after kNudgeTries of them.
    // Both sides less our clock's own step per tick before the nudge: a fast clock's step is as large as a nudge.
    // Our step this tick is measured from where the clock really was: the written value if the game kept it, the
    // clock before the write if not (else a dropped nudge on every tick, as a held host's, reads as a kept one).
    std::optional<std::uint32_t> step_from = last_;
    if (const auto from = std::exchange(nudge_from_, std::nullopt); from && last_) {
        const std::int64_t kept = std::abs(static_cast<std::int64_t>(Ahead(*last_, *now)) - nudge_step_);
        const std::int64_t lost = std::abs(static_cast<std::int64_t>(Ahead(*from, *now)) - nudge_step_);
        if (kept < lost) {
            nudge_tries_ = 0;
        } else {
            step_from = *from;
        }
    }
    const bool quiet = set_once_ && now_us - set_at_ < kQuietAfterSetUs;
    // A guest just loaded a save: its clock is the save's now. Not the
    // group's: the host's clock is taken again, as on joining.
    const bool after_load =
        !host && load_at_ && now_us >= *load_at_ && now_us - *load_at_ < kAfterLoadUs;
    if (host) rejoin_ = false;

    // Our own clock jumped (not by our set, not a guest's load): everyone takes it.
    // With the game's sets as events (GameSet): the set itself, when it moved
    // the clock we last read; a jump read soon after is the same one.
    const bool read_jump =
        last_ && static_cast<std::uint32_t>(std::abs(Ahead(*last_, *now))) > kJumpSeconds;
    const std::optional<std::uint32_t> game_set = std::exchange(game_set_, std::nullopt);
    const bool covered = game_set_at_ && now_us >= *game_set_at_ && now_us - *game_set_at_ < kSetCoversUs;
    bool jumped = read_jump;
    std::uint32_t jumped_to = *now;
    if (game_set) {
        game_set_at_ = now_us;
        jumped = last_ && static_cast<std::uint32_t>(std::abs(Ahead(*last_, *game_set))) > kDriftSeconds;
        jumped_to = *game_set;
    } else if (read_jump && covered) {
        jumped = false;
    } else if (read_jump && set_events_) {
        ++unnamed_jumps_;
    }
    // pause-run-v2 phase 3: a clock that jumped inside a pause (now also an event of ours under "World runs": one that
    // sets the time, the Sun's Song's result) is at a new time that every game takes (the jump goes out, or is the
    // group's): the time it stood before the jump is not made up on top of it.
    if (paused_ && (read_jump || jumped)) {
        if (catch_up_us_ != 0 || pause_from_moving_) ++catch_up_dropped_;
        catch_up_us_ = 0;
        pause_from_moving_ = false;
    }
    // Issue 385: our asked set's own jump (the read or the game's set event) is not sent again or taken back.
    const bool asked_recent = asked_ && now_us >= asked_at_ && now_us - asked_at_ < kSetCoversUs;
    if (jumped && asked_recent &&
        static_cast<std::uint32_t>(std::abs(Ahead(jumped_to, *asked_))) <= kDriftSeconds) {
        jumped = false;
    }
    if (asked_send_) {
        asked_send_ = false;
        if (asked_recent) {
            proto::TimeOfDay t;
            t.seconds = *asked_;
            t.flags = proto::time_of_day::jump;
            send.emplace_back(t);
            sent_at_ = now_us;
            sent_once_ = true;
        }
    }
    if (jumped && !quiet && after_load) {
        rejoin_ = true;  // a guest's reload: not the group's time; take the host's again
    } else if (jumped && !quiet) {
        proto::TimeOfDay t;
        t.seconds = jumped_to;
        t.flags = proto::time_of_day::jump;
        send.emplace_back(t);
        sent_at_ = now_us;
        sent_once_ = true;
    }
    // Our clock runs: it moved forward since the last tick. A time change
    // (ours or the game's) and indoor scenes stop it.
    if (last_ && Ahead(*last_, *now) > 0) {
        if (!running_since_) running_since_ = now_us;
    } else {
        running_since_.reset();
    }
    const bool running = running_since_ && now_us - *running_since_ >= kRunningForUs;
    // clock-gate: a host's clock that stands while the game's clock gate may hold it is held for good.
    if (last_ && Ahead(*last_, *now) == 0) {
        if (!stood_since_) stood_since_ = now_us;
    } else {
        stood_since_.reset();
    }
    if (host) held_ = gate_may_hold_ && stood_since_ && now_us - *stood_since_ >= kRunningForUs;
    // How fast our clock runs (for a host's catch-up after its pause): a plain step, no jump, no pause.
    if (last_ && last_at_ != 0 && now_us > last_at_ && !paused_) {
        const std::int32_t step = Ahead(*last_, *now);
        const double seconds = static_cast<double>(now_us - last_at_) / 1e6;
        const double inst = static_cast<double>(step) / seconds;
        if (step > 0 && inst >= 10.0 && inst <= 1'000.0) rate_ = rate_ > 0 ? 0.8 * rate_ + 0.2 * inst : inst;
    }
    // The time our clock stood in a pause that stopped it (pause_from_moving_): only the reads that did not move,
    // so a menu that leaves the clock running, or the part of a pause it ran, makes nothing up.
    if (last_ && last_at_ != 0 && now_us > last_at_) {
        const std::int32_t step = Ahead(*last_, *now);
        if (paused_) {
            if (pause_from_moving_ && step == 0) catch_up_us_ += now_us - last_at_;
        } else {
            moving_ = step > 0;
        }
    } else if (!paused_) {
        moving_ = false;
    }
    const std::int32_t our_step = step_from ? Ahead(*step_from, *now) : 0;  // for a nudge's check on the next read
    last_ = now;
    last_at_ = now_us;

    // What the others say: a jump at once; the host's clock when we drift.
    std::optional<std::uint32_t> target;
    std::optional<std::uint32_t> host_word;  // the host's latest plain word this tick
    for (const auto& t : inbox) {
        // Issue 385: a test set's gate, honoured only in a test run (a player's game ignores the bit, PR #385 review 2).
        const bool test_gate = test_run_ && (t.flags & proto::time_of_day::test_gate) != 0;
        if (test_gate) test_gate_heard_ = true;
        const auto off = static_cast<std::uint32_t>(std::abs(Ahead(*now, t.seconds)));
        if ((t.flags & proto::time_of_day::jump) != 0) {
            // A held host's clock cannot move. A guest whose host's last word was held skips a jump too (issue 399:
            // with 3+ players another guest's Sun's Song would cost it a time change now and a set back later).
            // Issue 385 (PR #385 on clock-gate): a play-test settime's jump (test gate) is taken even when held: the
            // gate is opened for it (coop_time.cpp, LiftGate), so the guest's settime reaches a host whose gate held.
            if (off > kDriftSeconds && (!held_ || test_gate)) {
                target = t.seconds;
            }
            continue;
        }
        if (host) continue;
        // The host's clock runs: its plain messages move forward. One that
        // stands (indoors, a dungeon) is no reason to move ours.
        host_running_ = host_last_ && Ahead(*host_last_, t.seconds) > 0;
        held_ = (t.flags & proto::time_of_day::held) != 0;  // clock-gate: it stands for good: hold ours to it
        host_last_ = t.seconds;
        host_word = t.seconds;
        if (!joined_ && !set_once_) {
            // Joining: take the host's clock once (only its first word).
            joined_ = true;
            if (off > kDriftSeconds) target = t.seconds;
        } else if (rejoin_ && now_us >= *load_at_ && now_us - *load_at_ >= kRejoinAfterUs) {
            // After our save load, the same: the host's next word, once.
            rejoin_ = false;
            if (off > kDriftSeconds) target = t.seconds;
        } else if (off > kResyncSeconds && running && (host_running_ || held_) &&
                   now_us - set_at_ >= kSetEveryUs) {
            // Playing: only a large drift, never while our clock stands
            // (the last set's time change still runs, or we are indoors).
            target = t.seconds;
        }
    }

    // Issue 192: a smaller drift is nudged, not set (no time change).
    // clock-gate: a held host's clock does not move, so its last word holds on every tick, not once a second.
    if (!host && held_ && !host_word) host_word = host_last_;
    const bool asked_window = asked_ && now_us >= asked_at_ && now_us - asked_at_ < kSetCoversUs;
    if (!host && !target && host_word && joined_ && !asked_window) {  // issue 385: the host may not have taken it yet
        const std::int32_t ahead = Ahead(*now, *host_word);
        const auto off = static_cast<std::uint32_t>(std::abs(ahead));
        if (off <= kNudgeSeconds) {
            nudge_tries_ = 0;
        } else if (!nudges_off_ && !in_event_ && off <= kResyncSeconds && running &&
                   (host_running_ || held_) && (held_ || now_us - nudge_at_ >= kNudgeEveryUs)) {
            if (nudge_tries_ >= kNudgeTries) {
                nudges_off_ = true;  // the game does not keep our write: stop
            } else {
                const auto step = static_cast<std::int32_t>(kNudgeStepSeconds);
                const std::int32_t move = ahead > step ? step : (ahead < -step ? -step : ahead);
                const auto day = static_cast<std::int32_t>(proto::kSecondsPerDay);
                const std::int32_t to = static_cast<std::int32_t>(*now) + move;
                // A nudge across midnight would leave the day counter behind
                // (a day skipped or repeated): wait until both clocks are on
                // the same side of it (at most an in-game hour).
                if (to >= 0 && to < day) {
                    nudge_ = static_cast<std::uint32_t>(to);
                    nudge_at_ = now_us;
                    ++nudge_tries_;
                    nudge_from_ = *now;
                    nudge_step_ = our_step;
                    last_ = nudge_;  // our own move is no jump and does not stop "running"
                }
            }
        }
    }

    // Row 164 follow-up: a host back from its pause makes up what it missed (the guests' clocks ran on), once, with
    // a nudge of its own (no time change, so no world remake), at most kResyncSeconds and never across midnight.
    if (!host) catch_up_us_ = 0;
    if (host && catch_up_us_ != 0 && !paused_ && !in_event_) {
        const double rate = rate_ > 0 ? rate_ : kDefaultRate;
        const double missed_s = std::min(static_cast<double>(catch_up_us_) / 1e6 * rate,
                                         static_cast<double>(kResyncSeconds));
        catch_up_us_ = 0;
        const auto missed = static_cast<std::uint32_t>(missed_s);
        const std::uint64_t to = static_cast<std::uint64_t>(*now) + missed;
        if (missed > kNudgeSeconds && to < proto::kSecondsPerDay) {
            nudge_ = static_cast<std::uint32_t>(to);
            nudge_at_ = now_us;
            last_ = nudge_;  // our own move is no jump
            catch_ups_ += 1;
        }
    }

    // The host says its clock once a second.
    if (host && (!sent_once_ || now_us - sent_at_ >= kSendEveryUs)) {
        proto::TimeOfDay t;
        t.seconds = *now;
        if (held_) t.flags = proto::time_of_day::held;
        send.emplace_back(t);
        sent_at_ = now_us;
        sent_once_ = true;
    }

    if (GateWanted()) {  // issue 385: every game that hears us opens its clock gate too
        for (auto& m : send) std::get<proto::TimeOfDay>(m).flags |= proto::time_of_day::test_gate;
    }

    if (target) {
        set_at_ = now_us;
        set_once_ = true;
        last_ = target;
    }
    return target;
}

std::optional<std::uint32_t> Sync::TakeNudge() {
    auto n = nudge_;
    nudge_.reset();
    return n;
}

std::optional<bool> ClockGateHolds(const GameTimeLocks& locks) {
    if (locks.deku_quest && *locks.deku_quest == kQuestReady) {
        return false;
    }
    const bool flags_hold = (locks.arrived && !*locks.arrived) || (locks.first_night && *locks.first_night);
    const bool flags_free = locks.arrived && *locks.arrived && locks.first_night && !*locks.first_night;
    if (!flags_hold && !flags_free) {
        return std::nullopt;  // a flag the answer needs was not read
    }
    if (flags_free) {
        return false;
    }
    if (!locks.deku_quest) {
        return std::nullopt;
    }
    return true;
}

bool ClockGateMayHold(const GameTimeLocks& locks) {
    if (const auto holds = ClockGateHolds(locks)) return *holds;
    return (locks.arrived && !*locks.arrived) || (locks.first_night && *locks.first_night);
}

void Sync::NudgeNotWritten() {
    if (nudge_tries_ > 0) --nudge_tries_;
    nudge_from_.reset();
    nudge_at_ = 0;
    last_.reset();  // re-read our clock as it is
    running_since_.reset();
}

} // namespace CoopTime
