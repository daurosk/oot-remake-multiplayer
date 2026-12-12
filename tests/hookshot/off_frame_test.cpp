// SPDX-License-Identifier: GPL-3.0-or-later
// Row 292: slow reads off the frame (hookshot/src/coop_off_frame.h) and the LAN announcement's networks read on their
// own thread (coop_lan.h, NetworkTargets): the frame's call never waits for a read, however slow.
#include <doctest/doctest.h>

#include <atomic>
#include <chrono>
#include <memory>
#include <thread>
#include <vector>

#include "coop_lan.h"
#include "coop_off_frame.h"

namespace {

template <class Done>
bool WaitFor(Done done) {   // (at most 10 s: a read that never ends fails the test, not the run)
    for (int i = 0; i < 1000 && !done(); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(10));
    return done();
}

// A job that waits for `open`, which only the test's thread sets. A call that comes back while the job still waits
// did not wait for it: proven by order, not by a stopwatch (a sanitizer run is many times slower, so a time budget
// failed there, off_frame_test.cpp:44/:84 on CI). Should the call wait after all, the job gives up after WaitFor's
// 10 s and the "still waiting" checks fail instead of the run hanging.
void WaitOpen(const std::atomic<bool>& open) {
    WaitFor([&] { return open.load(); });
}

}  // namespace

TEST_CASE("off frame: a slow job runs on its own thread, Start does not wait for it, and jobs never pile up") {
    std::atomic<bool> release{false};
    std::atomic<int> runs{0};
    std::thread::id job_thread;
    CoopOffFrame::Slot slot;
    CHECK(slot.Start([&] {
        job_thread = std::this_thread::get_id();
        WaitOpen(release);
        ++runs;
    }));
    CHECK(runs == 0);   // (back while the job still waits for us: Start did not wait for it)
    CHECK(slot.Busy());
    CHECK_FALSE(slot.Start([&] { ++runs; }));   // (still running: not queued behind it, and not waited for)
    CHECK(runs == 0);
    release = true;
    REQUIRE(WaitFor([&] { return !slot.Busy(); }));
    CHECK(runs == 1);
    CHECK(job_thread != std::this_thread::get_id());
    CHECK(slot.Start([&] { ++runs; }));   // (done: the next one starts)
    REQUIRE(WaitFor([&] { return !slot.Busy(); }));
    CHECK(runs == 2);
}

TEST_CASE("off frame: a job that throws frees its slot") {
    CoopOffFrame::Slot slot;
    CHECK(slot.Start([] { throw 1; }));
    REQUIRE(WaitFor([&] { return !slot.Busy(); }));
    CHECK(slot.Start([] {}));
}

TEST_CASE("lan: the host's networks are read off the frame: a 1 s read never stalls an announcement (row 292)") {
    std::atomic<bool> release{false};   // (the read is slow until the test says: a player's PC took ~850 ms)
    std::atomic<int> reads{0};
    std::thread::id read_thread;
    CoopLan::NetworkTargets targets([&] {
        read_thread = std::this_thread::get_id();
        ++reads;
        WaitOpen(release);
        return std::vector<std::uint32_t>{0xc0a801ffu};   // 192.168.1.255
    });
    std::uint64_t now = 5000;
    for (int frame = 0; frame < 30; ++frame, now += 16) {   // (half a second of frames while the read runs)
        const auto to = targets.Now(now);
        CHECK(targets.Reads() == 0);   // (back while the read still waits for us: the frame did not wait for it)
        CHECK(to.count(CoopLan::kEveryNetwork) == 1);
        CHECK(to.count(CoopLan::kThisPc) == 1);
        CHECK(to.count(0xc0a801ffu) == 0);   // (not read yet: the always-there two meanwhile)
    }
    release = true;
    REQUIRE(WaitFor([&] { return targets.Reads() == 1; }));
    CHECK(reads == 1);   // (one read at a time, however many frames)
    CHECK(read_thread != std::this_thread::get_id());
    CHECK(targets.Now(now).count(0xc0a801ffu) == 1);
    // Then once more after kNetworksEveryMs, again off the frame.
    release = false;
    targets.Now(5000 + CoopLan::kNetworksEveryMs);
    CHECK(targets.Reads() == 1);   // (back while the second read still waits)
    release = true;
    REQUIRE(WaitFor([&] { return targets.Reads() == 2; }));
    CHECK(reads == 2);
}

TEST_CASE("lan: the host's networks are not read again before kNetworksEveryMs") {
    std::atomic<int> reads{0};
    auto targets = std::make_unique<CoopLan::NetworkTargets>([&] {
        ++reads;
        return std::vector<std::uint32_t>{};
    });
    targets->Now(5000);
    REQUIRE(WaitFor([&] { return targets->Reads() == 1; }));
    targets->Now(5000 + CoopLan::kNetworksEveryMs - 1);
    targets.reset();   // (its end waits for a read still running: one started too soon is counted, no sleep needed)
    CHECK(reads == 1);
}
