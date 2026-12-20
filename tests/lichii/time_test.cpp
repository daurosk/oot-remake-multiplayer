// Tests for the shared time of day (lichii/hook/coop_time_sync.cpp).
#include <doctest/doctest.h>

#include <algorithm>
#include <cstdlib>
#include <variant>
#include <vector>

#include "coop_time_sync.h"

namespace proto = coop::protocol;
using CoopTime::Sync;

namespace {

constexpr std::uint64_t kMs = 1000;

std::vector<proto::TimeOfDay> Sent(const std::vector<proto::Message>& send) {
    std::vector<proto::TimeOfDay> out;
    for (const auto& m : send) {
        out.push_back(std::get<proto::TimeOfDay>(m));
    }
    return out;
}

proto::TimeOfDay From(std::uint8_t player, std::uint32_t seconds, bool jump = false) {
    return {player, seconds, jump ? proto::time_of_day::jump : std::uint8_t{0}};
}

} // namespace

TEST_CASE("time: Ahead goes the short way round midnight") {
    CHECK(CoopTime::Ahead(100, 160) == 60);
    CHECK(CoopTime::Ahead(160, 100) == -60);
    CHECK(CoopTime::Ahead(86'390, 10) == 20);
    CHECK(CoopTime::Ahead(10, 86'390) == -20);
}

TEST_CASE("time: the host says its clock once a second, others do not") {
    Sync host;
    std::vector<proto::Message> send;
    CHECK_FALSE(host.Tick(36'000, true, 0, send));
    auto sent = Sent(send);
    REQUIRE(sent.size() == 1);
    CHECK(sent[0].seconds == 36'000);
    CHECK(sent[0].flags == 0);
    send.clear();
    host.Tick(36'010, true, 500 * kMs, send);
    CHECK(send.empty());
    host.Tick(36'020, true, 1000 * kMs, send);
    CHECK(Sent(send).size() == 1);

    Sync guest;
    send.clear();
    guest.Tick(36'000, false, 0, send);
    guest.Tick(36'020, false, 1000 * kMs, send);
    CHECK(send.empty());
}

TEST_CASE("time: a guest takes the host's clock on joining when two minutes off") {
    Sync guest;
    std::vector<proto::Message> send;
    Sync near;
    near.Tick(36'000, false, 0, send);
    near.Receive(From(1, 36'100));  // under two minutes: kept
    CHECK_FALSE(near.Tick(36'005, false, 100 * kMs, send));
    near.Receive(From(1, 80'000));  // after the first word: no join set
    CHECK_FALSE(near.Tick(36'010, false, 200 * kMs, send));
    guest.Tick(36'000, false, 0, send);
    guest.Receive(From(1, 80'000));  // far: set
    const auto set = guest.Tick(36'010, false, 200 * kMs, send);
    REQUIRE(set);
    CHECK(*set == 80'000);
    // Our own set is no jump of ours.
    send.clear();
    guest.Tick(80'001, false, 300 * kMs, send);
    CHECK(send.empty());
    // Round midnight counts the short way.
    Sync late;
    late.Tick(86'380, false, 0, send);
    late.Receive(From(1, 30));
    CHECK_FALSE(late.Tick(86'381, false, 100 * kMs, send));
}

TEST_CASE("time: while playing, a guest sets its clock only when an hour off, running, once a minute") {
    Sync guest;
    std::vector<proto::Message> send;
    guest.Tick(36'000, false, 0, send);
    guest.Receive(From(1, 40'000));
    REQUIRE(guest.Tick(36'000, false, 250 * kMs, send) == 40'000u);
    // Our clock runs 100 a second from the set.
    std::uint32_t ours = 40'000;
    std::uint64_t t = 250 * kMs;
    const auto run = [&](std::uint64_t until_us, std::uint32_t host_ahead, bool clock_runs) {
        std::optional<std::uint32_t> got;
        while (t < until_us) {
            t += 250 * kMs;
            if (clock_runs) ours += 25;
            guest.Receive(From(1, (ours + host_ahead) % proto::kSecondsPerDay));
            if (const auto set = guest.Tick(ours, false, t, send)) {
                got = set;
                ours = *set;
            }
        }
        return got;
    };
    // 20 in-game minutes off (a time change stopped our clock): kept.
    CHECK_FALSE(run(90'000 * kMs, 1'200, true));
    // Two hours off while our clock stands (indoors): kept.
    CHECK_FALSE(run(100'000 * kMs, 7'200, false));
    // Two hours off and our clock runs again: set once it ran 2 s.
    const auto set = run(103'000 * kMs, 7'200, true);
    REQUIRE(set);
    // Still off right after (the host moved on): not again within a minute.
    CHECK_FALSE(run(150'000 * kMs, 7'200, true));
    CHECK(run(170'000 * kMs, 7'200, true));
}

TEST_CASE("time: a set that stops the clock does not set it again and again (issue 159)") {
    // Live (stalchild run, 2026-11-09): each set runs the game's time change,
    // which stops the guest's clock for about 8 s while the host's runs on
    // (about 100 in-game seconds a real second). With the old two-minute
    // limit the guest set its clock every 2-3 s, and every set made the
    // area's grass and objects again.
    Sync guest;
    std::vector<proto::Message> send;
    std::uint32_t host = 36'000;
    std::uint32_t ours = 30'000;
    std::uint64_t frozen_until = 0;
    int sets = 0;
    for (std::uint64_t t = 0; t <= 600'000 * kMs; t += 250 * kMs) {
        host = (host + 25) % proto::kSecondsPerDay;
        if (t >= frozen_until) ours = (ours + 25) % proto::kSecondsPerDay;
        guest.Receive(From(1, host));
        if (const auto set = guest.Tick(ours, false, t, send)) {
            ++sets;
            ours = *set;
            frozen_until = t + 8'000 * kMs;
        }
    }
    CHECK(sets == 1);  // joining only, in ten minutes
}

TEST_CASE("time: host clock stands, guest runs: no set") {
    // The host is indoors or in a dungeon (its clock stands) while the guest
    // runs outdoors: the drift grows past an hour, but the guest keeps its own.
    Sync guest;
    std::vector<proto::Message> send;
    guest.Tick(36'000, false, 0, send);
    guest.Receive(From(1, 36'000));
    CHECK_FALSE(guest.Tick(36'000, false, 250 * kMs, send));
    std::uint32_t ours = 36'000;
    int sets = 0;
    for (std::uint64_t t = 500 * kMs; t <= 600'000 * kMs; t += 250 * kMs) {
        ours = (ours + 25) % proto::kSecondsPerDay;
        guest.Receive(From(1, 36'000));  // the host's clock stands
        if (guest.Tick(ours, false, t, send)) ++sets;
    }
    CHECK(sets == 0);
}

TEST_CASE("time: a clock that jumps by itself is sent as a jump, and everyone takes a jump") {
    Sync a;
    std::vector<proto::Message> send;
    a.Tick(36'000, false, 0, send);
    a.Tick(36'010, false, 250 * kMs, send);
    CHECK(send.empty());
    a.Tick(64'800, false, 500 * kMs, send);  // the Sun's Song: to 18:00
    auto sent = Sent(send);
    REQUIRE(sent.size() == 1);
    CHECK(sent[0].seconds == 64'800);
    CHECK((sent[0].flags & proto::time_of_day::jump) != 0);

    // The host takes a jump too.
    Sync host;
    send.clear();
    host.Tick(36'000, true, 0, send);
    host.Receive(From(2, 64'800, true));
    const auto set = host.Tick(36'005, true, 300 * kMs, send);
    REQUIRE(set);
    CHECK(*set == 64'800);
    // A jump to where we already are changes nothing.
    host.Receive(From(2, 64'850, true));
    CHECK_FALSE(host.Tick(64'801, true, 3500 * kMs, send));
}

TEST_CASE("time: no clock (a load) sends nothing, and the next read is no jump") {
    Sync a;
    std::vector<proto::Message> send;
    a.Tick(36'000, false, 0, send);
    CHECK_FALSE(a.Tick(std::nullopt, true, 100 * kMs, send));
    CHECK(send.empty());
    a.Tick(70'000, false, 200 * kMs, send);
    CHECK(send.empty());
}

// Issue 192: drift under an hour is nudged (the seconds word written), not set.
namespace {

// Guest and host both running at 30 in-game seconds per quarter second; the
// guest `behind` seconds behind. Ticks every 250 ms, the host's word every
// second. Returns the guest's sync after `seconds` real seconds; `nudges`
// counts the nudges taken; `hold` = whether the game keeps our write.
struct Run {
    Sync guest;
    std::uint32_t host_clock = 40'000;
    std::uint32_t clock = 0;
    std::uint64_t at = 0;
    int nudges = 0;
    int sets = 0;
    std::vector<proto::Message> send;

    explicit Run(int behind) : clock(static_cast<std::uint32_t>(40'000 - behind)) {
        guest.Tick(clock, false, at, send);
        guest.Receive(From(1, clock));  // the join word: ours, so no join set
        guest.Tick(clock, false, at, send);
    }
    void For(int seconds, bool hold = true, std::uint32_t guest_step = 30) {
        for (int i = 0; i < seconds * 4; ++i) {
            at += 250 * kMs;
            host_clock += 30;
            clock += guest_step;
            if (i % 4 == 3) guest.Receive(From(1, host_clock));
            if (guest.Tick(clock, false, at, send)) ++sets;
            if (const auto n = guest.TakeNudge()) {
                ++nudges;
                if (hold) clock = *n;
            }
        }
    }
};

} // namespace

TEST_CASE("time: a host held by its clock gate holds the guest's clock to its own (clock-gate)") {
    // NEXT130/131: host A never reached Hyrule Field, so the game's clock gate stands its clock at 06:00; guest B's
    // gate is open and its clock ran to day 2 afternoon (day people on B only). The host's word says "held": the
    // guest's clock is held to it, by a set when an hour off and by nudges closer in.
    Sync host;
    host.SetGateMayHold(true);
    std::vector<proto::Message> send;
    host.Tick(6 * 3600, true, 0, send);
    send.clear();
    host.Tick(6 * 3600, true, 1000 * kMs, send);
    send.clear();
    host.Tick(6 * 3600, true, 3500 * kMs, send);  // stood 2 s and more: held
    auto words = Sent(send);
    REQUIRE(words.size() == 1);
    CHECK(words[0].flags == proto::time_of_day::held);

    Sync guest;
    send.clear();
    std::uint32_t ours = 6 * 3600;
    guest.Tick(ours, false, 0, send);
    guest.Receive(words[0]);
    guest.Tick(ours, false, 250 * kMs, send);  // joined: in step
    int sets = 0;
    int nudges = 0;
    std::uint32_t worst = 0;
    for (std::uint64_t t = 500 * kMs; t <= 600'000 * kMs; t += 250 * kMs) {
        ours = (ours + 25) % proto::kSecondsPerDay;  // ours runs (gate open), 100 in-game s a real second
        if (t % (1000 * kMs) == 0) guest.Receive(words[0]);  // the host's held word, once a second
        if (const auto to = guest.Tick(ours, false, t, send)) {
            ++sets;
            ours = *to;
        }
        if (const auto n = guest.TakeNudge()) {
            ++nudges;
            ours = *n;
        }
        if (t >= 5000 * kMs) worst = std::max(worst, static_cast<std::uint32_t>(std::abs(CoopTime::Ahead(ours, 6 * 3600))));
    }
    CHECK(sets == 0);  // nudges alone hold it: no time change, no world remake
    CHECK(nudges > 100);
    CHECK_FALSE(guest.NudgesOff());
    CHECK(worst <= 120);  // within two in-game minutes of the host's held 06:00 for ten real minutes

    // A guest already far ahead (it ran before the host's word said held) is set back once, then held.
    Sync far;
    send.clear();
    ours = 15 * 3600;
    far.Tick(ours, false, 0, send);
    far.Receive(From(1, 15 * 3600));  // joined in step
    far.Tick(ours, false, 250 * kMs, send);
    sets = 0;
    for (std::uint64_t t = 500 * kMs; t <= 200'000 * kMs; t += 250 * kMs) {
        ours = (ours + 25) % proto::kSecondsPerDay;
        if (t % (1000 * kMs) == 0) far.Receive(words[0]);
        if (const auto to = far.Tick(ours, false, t, send)) {
            ++sets;
            ours = *to;
        }
        if (const auto n = far.TakeNudge()) ours = *n;
    }
    CHECK(sets == 1);
    CHECK(std::abs(CoopTime::Ahead(ours, 6 * 3600)) <= 120);
}

TEST_CASE("time: a held host takes no jump and says held only while its clock stands (clock-gate)") {
    Sync host;
    host.SetGateMayHold(true);
    std::vector<proto::Message> send;
    host.Tick(6 * 3600, true, 0, send);
    host.Tick(6 * 3600, true, 1000 * kMs, send);
    host.Tick(6 * 3600, true, 3500 * kMs, send);
    CHECK(host.Held());
    host.Receive(From(2, 18 * 3600, true));  // a guest's Sun's Song: the gate would pin ours back, a set only remakes our world
    CHECK_FALSE(host.Tick(6 * 3600, true, 3750 * kMs, send));
    // Issue 399 (3+ players): another guest, held to this host's word, skips that jump too (no time change now and
    // a set back a minute later); once the host's word is no longer held, a jump is taken again.
    const auto held_word = Sent(send).back();
    REQUIRE(held_word.flags == proto::time_of_day::held);
    Sync other;
    send.clear();
    other.Tick(6 * 3600, false, 0, send);
    other.Receive(held_word);
    other.Tick(6 * 3600, false, 250 * kMs, send);
    CHECK(other.Held());
    other.Receive(From(2, 18 * 3600, true));
    CHECK_FALSE(other.Tick(6 * 3600, false, 500 * kMs, send));
    other.Receive(From(1, 6 * 3600 + 10));  // plain, not held
    other.Receive(From(2, 18 * 3600, true));
    CHECK(other.Tick(6 * 3600, false, 750 * kMs, send) == std::optional<std::uint32_t>(18 * 3600));
    // The gate flags say it may hold, but the clock runs (the quest let it go): plain words, jumps taken.
    Sync running;
    running.SetGateMayHold(true);
    send.clear();
    std::uint32_t c = 6 * 3600;
    for (std::uint64_t t = 0; t <= 3000 * kMs; t += 250 * kMs) running.Tick(c += 25, true, t, send);
    for (const auto& w : Sent(send)) CHECK(w.flags == 0);
    running.Receive(From(2, 18 * 3600, true));
    CHECK(running.Tick(c += 25, true, 3250 * kMs, send) == std::optional<std::uint32_t>(18 * 3600));
    // ClockGateMayHold: the gate holds, or it is not known and an input that holds was read (A in NEXT130: quest ?).
    const std::uint32_t not_ready = 0x57b849f0;
    CHECK(CoopTime::ClockGateMayHold({false, false, {}, {}, {}}));
    CHECK(CoopTime::ClockGateMayHold({true, true, not_ready, {}, {}}));
    CHECK_FALSE(CoopTime::ClockGateMayHold({false, true, {}, {}, {}}));
    CHECK_FALSE(CoopTime::ClockGateMayHold({false, false, CoopTime::kQuestReady, {}, {}}));
    CHECK_FALSE(CoopTime::ClockGateMayHold({}));
}

TEST_CASE("time: a guest a few minutes behind is nudged, never set (issue 192)") {
    Run r(5 * 60);
    r.For(1);  // the guest's own clock must run 2 s first
    CHECK(r.nudges == 0);
    r.For(5);
    CHECK(r.sets == 0);
    CHECK(r.nudges == 1);  // 300 s in one step
    CHECK(std::abs(CoopTime::Ahead(r.clock, r.host_clock)) <= 60);
    r.For(30);
    CHECK(r.nudges == 1);  // in sync: nothing more
    CHECK(r.sets == 0);
}

TEST_CASE("time: forty minutes off closes in ten-minute nudges, ahead too") {
    Run behind(40 * 60);
    behind.For(12);
    CHECK(behind.sets == 0);
    CHECK(behind.nudges == 4);
    CHECK(std::abs(CoopTime::Ahead(behind.clock, behind.host_clock)) <= 60);

    Run ahead(-25 * 60);
    ahead.For(20);
    CHECK(ahead.sets == 0);
    CHECK(ahead.nudges == 3);
    CHECK(std::abs(CoopTime::Ahead(ahead.clock, ahead.host_clock)) <= 60);
}

TEST_CASE("time: a slow guest is kept close by a nudge now and then") {
    Run r(0);
    r.For(120, true, 27);  // 10% slow: 3 s behind per tick
    CHECK(r.sets == 0);
    CHECK(r.nudges >= 10);
    CHECK(std::abs(CoopTime::Ahead(r.clock, r.host_clock)) <= 72);
    CHECK_FALSE(r.guest.NudgesOff());
}

TEST_CASE("time: nudges that do not hold stop, and the hourly set is left") {
    Run r(20 * 60);
    r.For(60, false);
    CHECK(r.guest.NudgesOff());
    CHECK(r.nudges == Sync::kNudgeTries);
    CHECK(r.sets == 0);  // still under the hour
    // Reset (a new session) turns them on again.
    r.guest.Reset();
    CHECK_FALSE(r.guest.NudgesOff());
}

TEST_CASE("time: the clock's flags word is quiet at 0 and at the 0x4 the game's first set leaves (b3-ff-guest-clock-drift)") {
    // Tester log keep-ip42-ff, game B (LICHII_COOP_DEBUG_TIME=1): 0x0 before its join set, then 0x4 while the clock
    // ran (111 of 115 reads); a time change reads 0x5c then 0x20 (docs/time.md), 0x119 once in a load.
    CHECK(CoopTime::ClockQuiet(0x0));
    CHECK(CoopTime::ClockQuiet(0x4));
    CHECK_FALSE(CoopTime::ClockQuiet(0x5c));
    CHECK_FALSE(CoopTime::ClockQuiet(0x20));
    CHECK_FALSE(CoopTime::ClockQuiet(0x119));
    CHECK_FALSE(CoopTime::ClockQuiet(0x200));  // the override record
}

TEST_CASE("time: a guest on fast-forward is nudged back every second and nudges stay on (b3-ff-guest-clock-drift)") {
    // Tester 16:42 UTC: guest B's fast-forward ran its clock twice the host's (480-540 in-game s per 2 s, 240-270
    // without). Every nudge is kept, so none is a failed try: nudges never turn off for the session, the guest stays
    // within a few in-game minutes of the host while it runs fast, and within a minute once it is off.
    Run r(0);
    r.For(3);
    r.For(60, true, 60);  // fast-forward on for a real minute: our clock runs twice the host's
    CHECK(r.sets == 0);
    CHECK(r.nudges > Sync::kNudgeTries);
    CHECK_FALSE(r.guest.NudgesOff());
    CHECK(std::abs(CoopTime::Ahead(r.host_clock, r.clock)) <= 4 * 60);
    r.For(5);  // fast-forward off
    CHECK(std::abs(CoopTime::Ahead(r.clock, r.host_clock)) <= 60);
    CHECK_FALSE(r.guest.NudgesOff());

    // The tester's after-state: the guest left up to an hour ahead after fast-forward off (under the hourly set):
    // brought back by nudges in seconds, no set (no world remake).
    Run ahead(-55 * 60);
    ahead.For(15);
    CHECK(ahead.sets == 0);
    CHECK(std::abs(CoopTime::Ahead(ahead.clock, ahead.host_clock)) <= 60);
    CHECK_FALSE(ahead.guest.NudgesOff());
}

TEST_CASE("time: a guest held to a held host whose game drops every nudge still turns nudges off (b3-ff-guest-clock-drift)") {
    // A held host's word nudges on every tick. A dropped nudge must not make the next tick's step look like the clock
    // moved back to the written value, or the next dropped nudge reads as kept and nudges never turn off.
    Sync guest;
    std::vector<proto::Message> send;
    proto::TimeOfDay held_word = From(1, 6 * 3600);
    held_word.flags = proto::time_of_day::held;
    std::uint32_t ours = 6 * 3600;
    guest.Tick(ours, false, 0, send);
    guest.Receive(held_word);
    guest.Tick(ours, false, 250 * kMs, send);  // joined: in step
    int nudges = 0;
    for (std::uint64_t t = 500 * kMs; t <= 60'000 * kMs; t += 250 * kMs) {
        ours = (ours + 25) % proto::kSecondsPerDay;  // ours runs (gate open); the game keeps none of our writes
        if (t % (1000 * kMs) == 0) guest.Receive(held_word);
        guest.Tick(ours, false, t, send);
        if (guest.TakeNudge()) ++nudges;
    }
    CHECK(guest.NudgesOff());
    CHECK(nudges == Sync::kNudgeTries);
}

TEST_CASE("time: no nudge during an event, it runs once the event ends") {
    Run r(10 * 60);
    r.guest.SetEvent(true);  // a cutscene or a talk
    r.For(10);
    CHECK(r.nudges == 0);
    CHECK(r.sets == 0);
    r.guest.SetEvent(false);
    r.For(3);
    CHECK(r.nudges == 1);
    CHECK(std::abs(CoopTime::Ahead(r.clock, r.host_clock)) <= 60);
}

TEST_CASE("time: no nudge across midnight, it runs once both clocks are past it") {
    Sync guest;
    std::vector<proto::Message> send;
    std::uint64_t at = 0;
    std::uint32_t clock = 86'400 - 300;      // 23:55
    std::uint32_t host_clock = 300;          // 00:05, 10 min ahead
    guest.Tick(clock, false, at, send);
    guest.Receive(From(1, clock));
    guest.Tick(clock, false, at, send);
    int nudges = 0;
    int crossing = 0;
    for (int i = 0; i < 60 * 4; ++i) {
        at += 250 * kMs;
        host_clock = (host_clock + 30) % 86'400;
        clock = (clock + 30) % 86'400;
        if (i % 4 == 3) guest.Receive(From(1, host_clock));
        guest.Tick(clock, false, at, send);
        if (const auto n = guest.TakeNudge()) {
            ++nudges;
            if ((clock > 43'200) != (*n > 43'200)) ++crossing;
            clock = *n;
        }
    }
    CHECK(crossing == 0);
    CHECK(nudges >= 1);
    CHECK(std::abs(CoopTime::Ahead(clock, host_clock)) <= 60);
}

TEST_CASE("time: no nudge while either clock stands, nor for the host") {
    Run r(10 * 60);
    r.For(3, true, 0);  // our clock stands (indoors)
    CHECK(r.nudges == 0);

    Sync host;
    std::vector<proto::Message> send;
    host.Tick(40'000, true, 0, send);
    host.Receive(From(2, 41'000));
    host.Tick(40'030, true, 3000 * kMs, send);
    CHECK_FALSE(host.TakeNudge());
}

TEST_CASE("time: a host back from its pause makes up the time it stood, a guest does not (row 164 follow-up)") {
    Sync host;
    std::vector<proto::Message> send;
    // The clock runs 120 in-game seconds a real second, read every 100 ms.
    std::uint32_t clock = 36'000;
    std::uint64_t t = 0;
    for (int i = 0; i < 20; ++i) {
        host.Tick(clock, true, t, send);
        clock += 12;
        t += 100 * kMs;
    }
    CHECK_FALSE(host.TakeNudge());
    // 10 s in the pause menu: the clock stands.
    host.SetPaused(true, t);
    for (int i = 0; i < 100; ++i) {
        host.Tick(clock, true, t, send);
        t += 100 * kMs;
    }
    CHECK_FALSE(host.TakeNudge());
    host.SetPaused(false, t);
    host.Tick(clock, true, t, send);
    const auto n = host.TakeNudge();
    REQUIRE(n.has_value());
    CHECK(*n >= clock + 1'150);  // about 10 s x 120
    CHECK(*n <= clock + 1'250);
    CHECK(host.CatchUps() == 1);
    // Once: the next ticks are plain.
    host.Tick(*n + 12, true, t + 100 * kMs, send);
    CHECK_FALSE(host.TakeNudge());

    // A guest's own pause makes up nothing by itself (the host's clock nudges it forward).
    Sync guest;
    guest.SetPaused(true, 0);
    guest.SetPaused(false, 10'000 * kMs);
    guest.Tick(36'000, false, 10'000 * kMs, send);
    CHECK_FALSE(guest.TakeNudge());
    CHECK(guest.CatchUps() == 0);
}

TEST_CASE("time: a host's pause makes up only the time it stopped a running clock (row 164 follow-up)") {
    std::vector<proto::Message> send;
    // Indoors: the clock stood before the pause too, so the pause stopped nothing.
    {
        Sync host;
        std::uint64_t t = 0;
        for (int i = 0; i < 20; ++i, t += 100 * kMs) host.Tick(36'000, true, t, send);
        host.SetPaused(true, t);
        for (int i = 0; i < 100; ++i, t += 100 * kMs) host.Tick(36'000, true, t, send);
        host.SetPaused(false, t);
        host.Tick(36'000, true, t, send);
        CHECK_FALSE(host.TakeNudge());
        CHECK(host.CatchUps() == 0);
    }
    // A menu that leaves the clock running: nothing stood, nothing to make up.
    {
        Sync host;
        std::uint32_t clock = 36'000;
        std::uint64_t t = 0;
        for (int i = 0; i < 20; ++i, t += 100 * kMs, clock += 12) host.Tick(clock, true, t, send);
        host.SetPaused(true, t);
        for (int i = 0; i < 100; ++i, t += 100 * kMs, clock += 12) host.Tick(clock, true, t, send);
        host.SetPaused(false, t);
        host.Tick(clock, true, t, send);
        CHECK_FALSE(host.TakeNudge());
        CHECK(host.CatchUps() == 0);
    }
    // Half the pause running, half standing: only the standing half (about 5 s x 120).
    {
        Sync host;
        std::uint32_t clock = 36'000;
        std::uint64_t t = 0;
        for (int i = 0; i < 20; ++i, t += 100 * kMs, clock += 12) host.Tick(clock, true, t, send);
        host.SetPaused(true, t);
        for (int i = 0; i < 50; ++i, t += 100 * kMs, clock += 12) host.Tick(clock, true, t, send);
        for (int i = 0; i < 50; ++i, t += 100 * kMs) host.Tick(clock, true, t, send);
        host.SetPaused(false, t);
        host.Tick(clock, true, t, send);
        const auto n = host.TakeNudge();
        REQUIRE(n.has_value());
        CHECK(*n >= clock + 550);
        CHECK(*n <= clock + 650);
    }
}

TEST_CASE("time: a guest's save load is not sent as a jump, it takes the host's clock again (issue 159)") {
    Sync guest;
    std::vector<proto::Message> send;
    // Joined and in sync with the host at 10:00.
    guest.Receive(From(1, 36'000));
    CHECK_FALSE(guest.Tick(36'000, false, 0, send));
    guest.Tick(36'025, false, 250 * kMs, send);
    // The guest loads its save (11:59): the hook reports the load, the
    // clock reads the save's time just after.
    guest.SaveLoaded(10'000 * kMs);
    guest.Tick(43'166, false, 10'100 * kMs, send);
    guest.Tick(43'190, false, 10'350 * kMs, send);
    CHECK(send.empty());  // the host is not moved to the guest's save
    // A host word in the first second is not taken yet (the load still settles).
    guest.Receive(From(1, 37'000));
    CHECK_FALSE(guest.Tick(43'215, false, 10'600 * kMs, send));
    // The next one is: the guest goes back to the group's clock, once.
    guest.Receive(From(1, 37'100));
    const auto set = guest.Tick(43'240, false, 11'100 * kMs, send);
    REQUIRE(set);
    CHECK(*set == 37'100);
    // The set's time change stands the clock for seconds: no second set.
    std::uint32_t host = 37'100;
    int sets = 0;
    for (std::uint64_t t = 11'350; t < 20'000; t += 250) {
        if (t % 1000 == 100) {
            host += 100;
            guest.Receive(From(1, host));
        }
        if (guest.Tick(37'100, false, t * kMs, send)) ++sets;
    }
    CHECK(sets == 0);
    CHECK(send.empty());
}

TEST_CASE("time: the host's save load is sent as a jump (the group follows the host's save)") {
    Sync host;
    std::vector<proto::Message> send;
    host.Tick(36'000, true, 0, send);
    send.clear();
    host.SaveLoaded(5'000 * kMs);
    host.Tick(43'166, true, 5'100 * kMs, send);
    bool jump = false;
    for (const auto& t : Sent(send)) {
        if ((t.flags & proto::time_of_day::jump) != 0 && t.seconds == 43'166) jump = true;
    }
    CHECK(jump);
}

TEST_CASE("time: guests loading saves again and again never move the host's clock") {
    Sync host;
    Sync guest;
    std::vector<proto::Message> to_guest;
    std::vector<proto::Message> to_host;
    std::uint32_t host_clock = 36'000;
    std::uint32_t guest_clock = 36'000;
    int host_sets = 0;
    int guest_sets = 0;
    for (std::uint64_t t = 0; t < 300'000; t += 250) {  // 5 min, ticks every 250 ms
        host_clock = (host_clock + 25) % proto::kSecondsPerDay;
        guest_clock = (guest_clock + 25) % proto::kSecondsPerDay;
        if (t % 30'000 == 10'000) {  // the guest loads a save at 06:00 every 30 s
            guest.SaveLoaded(t * kMs);
            guest_clock = 21'600;
        }
        to_guest.clear();
        to_host.clear();
        if (const auto s = host.Tick(host_clock, true, t * kMs, to_guest)) {
            host_clock = *s;
            ++host_sets;
        }
        if (const auto s = guest.Tick(guest_clock, false, t * kMs, to_host)) {
            guest_clock = *s;
            ++guest_sets;
        }
        for (const auto& m : to_guest) guest.Receive(m);
        for (const auto& m : to_host) host.Receive(m);
    }
    CHECK(host_sets == 0);
    CHECK(guest_sets == 10);  // once after each of its loads
}

TEST_CASE("time: a guest's reload without a save load seen (Link gone) sends no jump either") {
    Sync guest;
    std::vector<proto::Message> send;
    guest.Receive(From(1, 55'000));
    guest.Tick(55'000, false, 0, send);
    guest.Tick(55'025, false, 250 * kMs, send);
    // A death's reload: Link cannot be read for a few frames, then the clock
    // reads the reload's time (four hours back, as in Alex's hand test at 245.8 s).
    for (std::uint64_t t = 500; t <= 1000; t += 16) guest.Loading(t * kMs);
    guest.Tick(40'817, false, 1'600 * kMs, send);
    CHECK(send.empty());
    // Link stays gone for 8 s (no Tick change); then the host's word is taken once.
    for (std::uint64_t t = 1000; t <= 9000; t += 16) guest.Loading(t * kMs);
    guest.Receive(From(1, 56'000));
    CHECK_FALSE(guest.Tick(40'817, false, 9'500 * kMs, send));  // under 1 s after Link came back
    guest.Receive(From(1, 56'100));
    const auto set = guest.Tick(40'817, false, 10'250 * kMs, send);
    REQUIRE(set);
    CHECK(*set == 56'100);
    CHECK(send.empty());

    // A blink of Link with no jump changes nothing, and a real jump later is sent.
    Sync b;
    send.clear();
    b.Tick(36'000, false, 0, send);
    b.Loading(100 * kMs);
    b.Tick(36'025, false, 250 * kMs, send);
    b.Tick(64'800, false, 6'000 * kMs, send);  // the Sun's Song, 6 s later
    REQUIRE(send.size() == 1);
    CHECK((std::get<proto::TimeOfDay>(send[0]).flags & proto::time_of_day::jump) != 0);
}

namespace {

std::vector<proto::TimeOfDay> Jumps(const std::vector<proto::Message>& send) {
    std::vector<proto::TimeOfDay> out;
    for (const auto& t : Sent(send)) {
        if ((t.flags & proto::time_of_day::jump) != 0) out.push_back(t);
    }
    return out;
}

} // namespace

TEST_CASE("time: the game's own time set is sent as a jump at once, with its time, and only once") {
    Sync a;
    std::vector<proto::Message> send;
    a.Tick(36'000, false, 0, send);
    a.GameSet(64'800);  // the Sun's Song starts: the clock itself has not moved yet
    a.Tick(36'005, false, 250 * kMs, send);
    auto jumps = Jumps(send);
    REQUIRE(jumps.size() == 1);
    CHECK(jumps[0].seconds == 64'800);
    // The clock then gets there: the same jump, not sent again.
    send.clear();
    a.Tick(50'000, false, 2'000 * kMs, send);
    a.Tick(64'800, false, 4'000 * kMs, send);
    a.Tick(64'810, false, 4'250 * kMs, send);
    CHECK(Jumps(send).empty());
    CHECK(a.UnnamedJumps() == 0);

    // A set of five minutes: too small for a read to call it a jump, but the game's own set.
    a.GameSet(65'110);
    a.Tick(64'820, false, 20'000 * kMs, send);
    jumps = Jumps(send);
    REQUIRE(jumps.size() == 1);
    CHECK(jumps[0].seconds == 65'110);
    // A set to where the clock is (within two minutes) moves nobody: not sent. One past midnight is not a time.
    send.clear();
    a.Tick(65'120, false, 40'000 * kMs, send);
    a.GameSet(65'150);
    a.Tick(65'130, false, 40'250 * kMs, send);
    a.GameSet(90'000);
    a.Tick(65'140, false, 40'500 * kMs, send);
    CHECK(Jumps(send).empty());
}

TEST_CASE("time: our own set comes back as the game's set and is not sent") {
    Sync guest;
    std::vector<proto::Message> send;
    guest.Tick(36'000, false, 0, send);
    guest.Receive(From(1, 64'800, true));
    const auto set = guest.Tick(36'005, false, 250 * kMs, send);
    REQUIRE(set);
    guest.GameSet(*set);  // the game's function ran for our call
    guest.Tick(36'010, false, 500 * kMs, send);
    guest.Tick(64'800, false, 2'500 * kMs, send);
    CHECK(Jumps(send).empty());
    CHECK(guest.UnnamedJumps() == 0);
}

TEST_CASE("time: a set while there is no clock (a load) is no jump, as a read after a load is none") {
    Sync guest;
    std::vector<proto::Message> send;
    guest.Tick(36'000, false, 0, send);
    guest.Loading(1'000 * kMs);
    guest.Tick(std::nullopt, false, 1'000 * kMs, send);
    guest.GameSet(43'166);  // the save's time
    guest.Tick(std::nullopt, false, 1'250 * kMs, send);
    guest.Tick(43'166, false, 1'500 * kMs, send);
    guest.Tick(43'170, false, 1'750 * kMs, send);
    CHECK(send.empty());

    // A guest's set just after its load, with the clock read before it: the host's clock is taken again, nothing sent.
    Sync other;
    other.Tick(36'000, false, 0, send);
    other.Loading(1'000 * kMs);
    other.Tick(36'000, false, 1'100 * kMs, send);
    other.GameSet(43'166);
    other.Tick(36'001, false, 1'350 * kMs, send);
    CHECK(send.empty());
    other.Receive(From(1, 50'000));
    const auto set = other.Tick(43'166, false, 2'600 * kMs, send);
    REQUIRE(set);
    CHECK(*set == 50'000);
}

TEST_CASE("time: with the game's sets as events, a jump no set named is still sent, and counted") {
    Sync a;
    std::vector<proto::Message> send;
    a.Tick(36'000, false, 0, send);
    a.GameSet(36'010);  // (events are on from here; this one moves nothing)
    a.Tick(36'010, false, 250 * kMs, send);
    CHECK(send.empty());
    a.Tick(36'500, false, 30'000 * kMs, send);
    a.Tick(64'800, false, 30'250 * kMs, send);  // long after the last set
    const auto jumps = Jumps(send);
    REQUIRE(jumps.size() == 1);
    CHECK(jumps[0].seconds == 64'800);
    CHECK(a.UnnamedJumps() == 1);
}

TEST_CASE("time: the test set fires after joining and again after the host's save load") {
    CoopTime::TestSet t(72'000, 10'000 * kMs);
    REQUIRE(t.On());
    CHECK_FALSE(t.Due(0, true, true));  // not armed before joining
    t.Joined(1'000 * kMs);
    CHECK_FALSE(t.Due(5'000 * kMs, true, true));  // too soon
    CHECK_FALSE(t.Due(11'000 * kMs, true, false));  // no clock (a load): waits
    CHECK(t.Due(11'500 * kMs, true, true) == 72'000u);
    CHECK_FALSE(t.Due(30'000 * kMs, true, true));  // once per arm
    t.SaveLoaded(40'000 * kMs);  // the save's time replaced it: set again
    CHECK_FALSE(t.Due(45'000 * kMs, true, true));
    CHECK(t.Due(50'000 * kMs, true, true) == 72'000u);
    CHECK_FALSE(t.Due(60'000 * kMs, true, true));
}

TEST_CASE("time: the test set is the host's only and off without the switch") {
    CoopTime::TestSet guest(72'000, 10'000 * kMs);
    guest.Joined(0);
    CHECK_FALSE(guest.Due(20'000 * kMs, false, true));
    guest.SaveLoaded(30'000 * kMs);
    CHECK_FALSE(guest.Due(50'000 * kMs, false, true));
    CoopTime::TestSet off;
    CHECK_FALSE(off.On());
    off.Joined(0);
    off.SaveLoaded(0);
    CHECK_FALSE(off.Due(100'000 * kMs, true, true));
}

TEST_CASE("time: ClockMayStand: a menu pause as before, an event only with World runs in force (pause-run-v2 phase 3)") {
    using CoopTime::ClockMayStand;
    // menu_paused, event_running, in force
    CHECK(ClockMayStand(true, false, false));
    CHECK(ClockMayStand(true, false, true));
    CHECK_FALSE(ClockMayStand(false, true, false));  // solo, co-op idle, option off: an event is no pause (as before)
    CHECK(ClockMayStand(false, true, true));         // in force: the others' clocks run on through our event
    CHECK_FALSE(ClockMayStand(false, false, true));
    CHECK_FALSE(ClockMayStand(false, false, false));
}

TEST_CASE("time: a host's event under World runs: a clock that stood is made up after the event (pause-run-v2 phase 3)") {
    std::vector<proto::Message> send;
    // The host talks for 10 s at dusk and its game stood its clock: once the talk ends it makes the time up (no
    // nudge inside the event, issue 192), so the guests' clocks, which ran on, are not nudged back.
    {
        Sync host;
        std::uint32_t clock = 64'000;
        std::uint64_t t = 0;
        for (int i = 0; i < 20; ++i, t += 100 * kMs, clock += 12) host.Tick(clock, true, t, send);
        host.SetEvent(true);
        host.SetPaused(CoopTime::ClockMayStand(false, true, true), t);
        for (int i = 0; i < 100; ++i, t += 100 * kMs) {
            host.Tick(clock, true, t, send);
            CHECK_FALSE(host.TakeNudge());  // never inside the event
        }
        host.SetEvent(false);
        host.SetPaused(CoopTime::ClockMayStand(false, false, true), t);
        host.Tick(clock, true, t, send);
        const auto n = host.TakeNudge();
        REQUIRE(n.has_value());
        CHECK(*n >= clock + 1'150);  // about 10 s x 120
        CHECK(*n <= clock + 1'250);
        CHECK(host.CatchUps() == 1);
    }
    // The game ran its clock through the event: nothing stood, nothing to make up.
    {
        Sync host;
        std::uint32_t clock = 64'000;
        std::uint64_t t = 0;
        for (int i = 0; i < 20; ++i, t += 100 * kMs, clock += 12) host.Tick(clock, true, t, send);
        host.SetEvent(true);
        host.SetPaused(true, t);
        for (int i = 0; i < 100; ++i, t += 100 * kMs, clock += 12) host.Tick(clock, true, t, send);
        host.SetEvent(false);
        host.SetPaused(false, t);
        host.Tick(clock, true, t, send);
        CHECK_FALSE(host.TakeNudge());
        CHECK(host.CatchUps() == 0);
    }
    // Option not in force: an event is no pause, as before (nothing made up).
    {
        Sync host;
        std::uint32_t clock = 64'000;
        std::uint64_t t = 0;
        for (int i = 0; i < 20; ++i, t += 100 * kMs, clock += 12) host.Tick(clock, true, t, send);
        host.SetEvent(true);
        host.SetPaused(CoopTime::ClockMayStand(false, true, false), t);
        for (int i = 0; i < 100; ++i, t += 100 * kMs) host.Tick(clock, true, t, send);
        host.SetEvent(false);
        host.SetPaused(false, t);
        host.Tick(clock, true, t, send);
        CHECK_FALSE(host.TakeNudge());
        CHECK(host.CatchUps() == 0);
    }
}

TEST_CASE("time: a clock that jumps inside a pause or an event makes nothing up on the new time (pause-run-v2 phase 3)") {
    std::vector<proto::Message> send;
    Sync host;
    std::uint32_t clock = 64'000;
    std::uint64_t t = 0;
    for (int i = 0; i < 20; ++i, t += 100 * kMs, clock += 12) host.Tick(clock, true, t, send);
    host.SetEvent(true);
    host.SetPaused(true, t);
    // 5 s standing, then the event sets the clock to morning (a jump every game takes), then 5 s standing.
    for (int i = 0; i < 50; ++i, t += 100 * kMs) host.Tick(clock, true, t, send);
    clock = 21'600;
    send.clear();
    host.Tick(clock, true, t, send);
    t += 100 * kMs;
    int jumps = 0;
    for (const auto& m : send) {
        if (const auto* d = std::get_if<proto::TimeOfDay>(&m); d && (d->flags & proto::time_of_day::jump) != 0) ++jumps;
    }
    CHECK(jumps == 1);  // the jump goes out as before
    CHECK(host.CatchUpsDropped() == 1);
    for (int i = 0; i < 50; ++i, t += 100 * kMs) host.Tick(clock, true, t, send);
    host.SetEvent(false);
    host.SetPaused(false, t);
    host.Tick(clock, true, t, send);
    CHECK_FALSE(host.TakeNudge());  // not 10 s x 120 on top of the morning
    CHECK(host.CatchUps() == 0);
}

TEST_CASE("time: ClockGateHolds reads the game's clock gate (fix-time-night-days)") {
    using CoopTime::ClockGateHolds;
    using CoopTime::GameTimeLocks;
    const std::uint32_t not_ready = 0x57b849f0;  // any value but Ready
    GameTimeLocks free{false, true, not_ready, {}, {}};
    CHECK(ClockGateHolds(free) == std::optional<bool>(false));
    GameTimeLocks first_night{true, true, not_ready, {}, {}};
    CHECK(ClockGateHolds(first_night) == std::optional<bool>(true));
    GameTimeLocks never_arrived{false, false, not_ready, {}, {}};
    CHECK(ClockGateHolds(never_arrived) == std::optional<bool>(true));
    GameTimeLocks ready{true, false, CoopTime::kQuestReady, {}, {}};
    CHECK(ClockGateHolds(ready) == std::optional<bool>(false));  // the quest at Ready lets the clock run
    GameTimeLocks quest_unread{true, true, {}, {}, {}};
    CHECK_FALSE(ClockGateHolds(quest_unread).has_value());
    GameTimeLocks flag_unread{{}, true, not_ready, {}, {}};
    CHECK_FALSE(ClockGateHolds(flag_unread).has_value());
    GameTimeLocks unread_but_held{{}, false, not_ready, {}, {}};
    CHECK(ClockGateHolds(unread_but_held) == std::optional<bool>(true));  // one holding input is enough
}

TEST_CASE("time: AskedSet keeps the newest asked time once, and refuses a day or more (field-night)") {
    CoopTime::AskedSet asked;
    CHECK_FALSE(asked.Take().has_value());
    CHECK_FALSE(asked.Ask(86400));
    CHECK_FALSE(asked.Take().has_value());  // a refused time kept nothing
    CHECK(asked.Ask(72000));
    CHECK(asked.Ask(0));                    // midnight is a time too, not "none"
    CHECK(asked.Take() == std::optional<std::uint32_t>(0));
    CHECK_FALSE(asked.Take().has_value());  // taken once
}

TEST_CASE("time: an asked set waits for the game's clock gate, then goes (field-night-2)") {
    using CoopTime::ClockGateOpen;
    CHECK_FALSE(ClockGateOpen(false, false));  // owl not met: the clock is pinned to day
    CHECK_FALSE(ClockGateOpen(true, true));    // first adult night lock
    CHECK(ClockGateOpen(true, false));
    CHECK(ClockGateOpen(std::nullopt, std::nullopt));  // unreadable: not held for nothing
    CoopTime::AskedHold hold;
    bool timed_out = true;
    CHECK_FALSE(hold.Holding());
    CHECK_FALSE(hold.Release(1'000'000, true, timed_out).has_value());
    hold.Hold(0, 1'000'000);
    CHECK(hold.Holding());
    CHECK_FALSE(hold.Release(1'000'100, true, timed_out).has_value());   // open, but not for the minimum yet
    CHECK_FALSE(hold.Release(2'000'000, false, timed_out).has_value());  // still shut: wait
    CHECK_FALSE(timed_out);
    CHECK(hold.Release(1'600'000, true, timed_out) == std::optional<std::uint32_t>(0));  // open: night goes
    CHECK_FALSE(timed_out);
    CHECK_FALSE(hold.Holding());
    hold.Hold(72000, 10'000'000);
    CHECK(hold.Release(13'000'000, false, timed_out) == std::optional<std::uint32_t>(72000));  // 3 s: goes anyway
    CHECK(timed_out);
}

TEST_CASE("time: a guest's settime opens every game's clock gate and moves every clock (issue 385)") {
    // Three games: guest A runs settime night, the host and guest C, whose kit saves never met the owl, follow.
    Sync a;
    Sync host;
    Sync c;
    std::vector<proto::Message> send;
    a.Tick(36'000, false, 0, send);
    host.Tick(36'000, true, 0, send);
    c.Tick(36'000, false, 0, send);
    host.SetTestRun(true);  // the play-test bridge is on in every game of this run
    c.SetTestRun(true);
    CHECK_FALSE(host.GateWanted());
    a.TestGateOpened();  // the asked set opened A's gate
    a.GameSet(0);        // and set A's clock to midnight through the game's own function
    send.clear();
    a.Tick(36'005, false, 250 * kMs, send);
    const auto jumps = Jumps(send);
    REQUIRE(jumps.size() == 1);
    CHECK(jumps[0].seconds == 0);
    CHECK((jumps[0].flags & proto::time_of_day::test_gate) != 0);
    // The server relays it to the host and to C: both open their gates and take the time.
    auto relayed = jumps[0];
    relayed.player_number = 2;
    host.Receive(relayed);
    c.Receive(relayed);
    send.clear();
    CHECK(host.Tick(36'010, true, 250 * kMs, send) == std::optional<std::uint32_t>(0));
    CHECK(host.GateWanted());
    CHECK(c.Tick(36'010, false, 250 * kMs, send) == std::optional<std::uint32_t>(0));
    CHECK(c.GateWanted());
    // The host's plain words carry the bit from then on.
    send.clear();
    host.Tick(10, true, 1'500 * kMs, send);
    const auto words = Sent(send);
    REQUIRE(words.size() == 1);
    CHECK((words[0].flags & proto::time_of_day::test_gate) != 0);
    // Without a settime nothing carries the bit.
    Sync plain;
    send.clear();
    plain.Tick(36'000, true, 0, send);
    REQUIRE(Sent(send).size() == 1);
    CHECK(Sent(send)[0].flags == 0);
}

TEST_CASE("time: a guest who joins after a settime opens its gate and takes the new time (issue 385)") {
    Sync host;
    std::vector<proto::Message> send;
    host.TestGateOpened();
    host.Tick(0, true, 0, send);  // the host set midnight before this guest joined
    const auto word = Sent(send);
    REQUIRE(word.size() == 1);
    Sync late;  // its clock pinned to day by the gate
    late.SetTestRun(true);
    std::vector<proto::Message> late_send;
    late.Tick(36'000, false, 0, late_send);
    auto relayed = word[0];
    relayed.player_number = 1;
    late.Receive(relayed);
    CHECK(late.Tick(36'000, false, 250 * kMs, late_send) == std::optional<std::uint32_t>(0));
    CHECK(late.GateWanted());
}

TEST_CASE("time: a heard test gate is forgotten on Reset, our own is kept (issue 385)") {
    Sync guest;
    guest.SetTestRun(true);
    std::vector<proto::Message> send;
    guest.Tick(36'000, false, 0, send);
    proto::TimeOfDay heard{};
    heard.player_number = 1;
    heard.seconds = 0;
    heard.flags = proto::time_of_day::jump | proto::time_of_day::test_gate;
    guest.Receive(heard);
    guest.Tick(36'000, false, 250 * kMs, send);
    CHECK(guest.GateWanted());
    guest.Reset();  // the session ends; the next one this game hosts
    CHECK_FALSE(guest.GateWanted());
    send.clear();
    guest.Tick(0, true, 0, send);
    const auto words = Sent(send);
    REQUIRE(words.size() == 1);
    CHECK((words[0].flags & proto::time_of_day::test_gate) == 0);
    guest.TestGateOpened();
    guest.Reset();
    CHECK(guest.GateWanted());
}

TEST_CASE("time: a guest's settime just after its load reaches the host (issue 385)") {
    // In-game run of 92496dff2: guest B ran settime 0 a few seconds after its save load; its own set was read as a
    // guest's reload jump and never sent, so host A stayed day.
    Sync b;
    Sync host;
    host.SetTestRun(true);
    std::vector<proto::Message> send;
    host.Tick(21'600, true, 0, send);
    b.Tick(21'600, false, 0, send);
    b.SaveLoaded(1'000 * kMs);
    b.GameSet(21'600);  // the save load's own set covers the next jumps
    b.Tick(21'600, false, 1'250 * kMs, send);
    b.TestGateOpened();
    b.AskedSet(0, 2'000 * kMs);  // settime 0, handed to the setter
    send.clear();
    b.Tick(21'610, false, 2'250 * kMs, send);  // the set is not read yet
    auto jumps = Jumps(send);
    REQUIRE(jumps.size() == 1);
    CHECK(jumps[0].seconds == 0);
    CHECK((jumps[0].flags & proto::time_of_day::test_gate) != 0);
    // B's clock jumps to midnight: not sent again, and not taken back to the host's day.
    send.clear();
    CHECK_FALSE(b.Tick(0, false, 2'500 * kMs, send));
    CHECK(Jumps(send).empty());
    // The host takes it and opens its gate.
    auto relayed = jumps[0];
    relayed.player_number = 2;
    host.Receive(relayed);
    send.clear();
    CHECK(host.Tick(21'620, true, 2'500 * kMs, send) == std::optional<std::uint32_t>(0));
    CHECK(host.GateWanted());
    // B no longer takes the host's old word back (the reload rule).
    proto::TimeOfDay word{};
    word.player_number = 1;
    word.seconds = 21'640;
    b.Receive(word);
    send.clear();
    CHECK_FALSE(b.Tick(10, false, 3'500 * kMs, send));
}

TEST_CASE("time: a host held by its clock gate takes a guest's settime jump (PR #385 on clock-gate)") {
    Sync host;
    host.SetTestRun(true);
    host.SetGateMayHold(true);
    std::vector<proto::Message> send;
    host.Tick(6 * 3600, true, 0, send);
    host.Tick(6 * 3600, true, 1000 * kMs, send);
    host.Tick(6 * 3600, true, 3500 * kMs, send);
    REQUIRE(host.Held());
    auto settime = From(2, 0, true);
    settime.flags |= proto::time_of_day::test_gate;
    host.Receive(settime);
    CHECK(host.Tick(6 * 3600, true, 3750 * kMs, send) == std::optional<std::uint32_t>(0));
    CHECK(host.GateWanted());
    // A guest held to that host's word takes it too.
    Sync other;
    other.SetTestRun(true);
    send.clear();
    other.Tick(6 * 3600, false, 0, send);
    proto::TimeOfDay held_word{};
    held_word.player_number = 1;
    held_word.seconds = 6 * 3600;
    held_word.flags = proto::time_of_day::held;
    other.Receive(held_word);
    other.Tick(6 * 3600, false, 250 * kMs, send);
    REQUIRE(other.Held());
    other.Receive(settime);
    CHECK(other.Tick(6 * 3600, false, 500 * kMs, send) == std::optional<std::uint32_t>(0));
}

TEST_CASE("time: while our clock cannot be read only the newest jump waits (PR #385)") {
    Sync guest;
    std::vector<proto::Message> send;
    guest.Tick(36'000, false, 0, send);
    guest.Receive(From(1, 36'000));
    guest.Receive(From(2, 3'600, true));
    guest.Receive(From(1, 36'001));
    guest.Receive(From(2, 7'200, true));
    for (int i = 0; i < 300; ++i) guest.Receive(From(1, 36'002));  // a long load: more words than the inbox holds
    CHECK_FALSE(guest.Tick(std::nullopt, false, 250 * kMs, send));
    guest.Receive(From(2, 50'000, true));  // a jump after the load still gets in
    CHECK(guest.Tick(36'000, false, 500 * kMs, send) == std::optional<std::uint32_t>(50'000));
    // The waiting jump alone: the newest of the load's jumps (7200, not 3600), no plain word, on the first read.
    Sync b;
    b.Tick(36'000, false, 0, send);
    b.Receive(From(2, 3'600, true));
    b.Receive(From(2, 7'200, true));
    for (int i = 0; i < 300; ++i) b.Receive(From(1, 36'002));
    CHECK_FALSE(b.Tick(std::nullopt, false, 250 * kMs, send));
    CHECK_FALSE(b.Tick(std::nullopt, false, 500 * kMs, send));  // a second tick of the same load keeps it
    CHECK(b.Tick(36'000, false, 750 * kMs, send) == std::optional<std::uint32_t>(7'200));
    CHECK_FALSE(b.Tick(36'010, false, 1'000 * kMs, send));  // taken once
}

TEST_CASE("time: a player's game (no test run) ignores a heard test gate (PR #385 review 2)") {
    std::vector<proto::Message> send;
    proto::TimeOfDay settime{};
    settime.player_number = 2;
    settime.seconds = 0;
    settime.flags = proto::time_of_day::jump | proto::time_of_day::test_gate;
    // A plain guest: the jump is taken as any jump, but its gate is never opened (no save flag written).
    Sync guest;
    guest.Tick(36'000, false, 0, send);
    guest.Receive(settime);
    CHECK(guest.Tick(36'000, false, 250 * kMs, send) == std::optional<std::uint32_t>(0));
    CHECK_FALSE(guest.GateWanted());
    // Heard while loading: still ignored.
    guest.Receive(settime);
    guest.Tick(std::nullopt, false, 500 * kMs, send);
    CHECK_FALSE(guest.GateWanted());
    // A plain host held by its clock gate takes no jump, test gate or not, and its words carry no bit.
    Sync host;
    host.SetGateMayHold(true);
    host.Tick(6 * 3600, true, 0, send);
    host.Tick(6 * 3600, true, 1000 * kMs, send);
    host.Tick(6 * 3600, true, 3500 * kMs, send);
    REQUIRE(host.Held());
    host.Receive(settime);
    CHECK_FALSE(host.Tick(6 * 3600, true, 3750 * kMs, send));
    CHECK_FALSE(host.GateWanted());
    send.clear();
    host.Tick(6 * 3600, true, 5000 * kMs, send);
    for (const auto& w : Sent(send)) CHECK((w.flags & proto::time_of_day::test_gate) == 0);
    // The same host in a test run takes it and opens its gate.
    host.SetTestRun(true);
    host.Receive(settime);
    CHECK(host.Tick(6 * 3600, true, 5250 * kMs, send) == std::optional<std::uint32_t>(0));
    CHECK(host.GateWanted());
}
