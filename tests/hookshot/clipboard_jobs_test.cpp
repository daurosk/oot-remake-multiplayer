// SPDX-License-Identifier: GPL-3.0-or-later
// The clipboard's own thread (hookshot/src/coop_clipboard_jobs.h, row 565): a copy or paste that waits on another
// program never holds up the caller (the menu's press, under its lock); its result is taken on a later Tick.
#include <doctest/doctest.h>

#include <chrono>
#include <future>
#include <stdexcept>
#include <thread>

#include "coop_clipboard_jobs.h"

namespace {

std::optional<CoopClipboard::Done> WaitFor(CoopClipboard::Jobs& jobs, std::uint64_t ticket) {
    for (int i = 0; i < 500; ++i) {
        if (auto d = jobs.Take(ticket)) return d;
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    return std::nullopt;
}

// What a job gives when nothing was done (OpenClipboard never opened, a copy that failed).
CoopClipboard::Done Nothing() {
    CoopClipboard::Done d;
    d.ok = false;
    return d;
}

// A job that throws (an OS call the C++ runtime turns into an exception).
CoopClipboard::Done Throwing() {
    throw std::runtime_error("x");
}

}  // namespace

TEST_CASE("clipboard jobs: a paste that blocks returns at once, the text arrives later") {
    CoopClipboard::Jobs jobs;
    std::promise<void> release;
    std::shared_future<void> gate = release.get_future().share();
    const std::uint64_t ticket = jobs.Add([gate] {   // (a clipboard another program holds)
        // Let go only after Add is back: an Add that waited for its job would find it given up, with no text.
        if (gate.wait_for(std::chrono::seconds(60)) != std::future_status::ready) return Nothing();
        CoopClipboard::Done d;
        d.text = "ABCD-EFGH-1234";
        d.ok = true;
        return d;
    });
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    CHECK_FALSE(jobs.Take(ticket).has_value());   // (a Tick while it still waits: nothing yet)
    release.set_value();
    const auto d = WaitFor(jobs, ticket);
    REQUIRE(d.has_value());
    CHECK(d->text == "ABCD-EFGH-1234");
    CHECK_FALSE(jobs.Take(ticket).has_value());   // (taken once)
}

TEST_CASE("clipboard jobs: run in order, an unread clipboard and a throwing job give nothing") {
    CoopClipboard::Jobs jobs;
    std::string order;
    const auto a = jobs.Add([&order] {
        order += "a";
        CoopClipboard::Done d;
        d.ok = true;
        return d;
    });
    const auto b = jobs.Add([&order] {
        order += "b";
        return Nothing();   // (OpenClipboard never opened: nothing)
    });
    const auto c = jobs.Add(Throwing);
    const auto dc = WaitFor(jobs, c);
    REQUIRE(dc.has_value());
    CHECK_FALSE(dc->ok);
    CHECK_FALSE(dc->text.has_value());
    CHECK(WaitFor(jobs, a)->ok);
    CHECK_FALSE(WaitFor(jobs, b)->text.has_value());
    CHECK(order == "ab");
}

TEST_CASE("clipboard jobs: a result nobody asks for is not kept, the end does not wait for queued jobs") {
    std::promise<void> release;
    std::shared_future<void> gate = release.get_future().share();
    {
        CoopClipboard::Jobs jobs;
        const auto quiet = jobs.Add([] { return [] { CoopClipboard::Done d; d.ok = true; return d; }(); }, false);
        const auto last = jobs.Add([] { return [] { CoopClipboard::Done d; d.ok = true; return d; }(); });
        REQUIRE(WaitFor(jobs, last).has_value());
        CHECK_FALSE(jobs.Take(quiet).has_value());
        jobs.Add([gate] {
            gate.wait();
            return Nothing();
        });
        jobs.Add([] { return Nothing(); });   // (queued behind it: dropped at the end)
        release.set_value();                               // (the running one ends; Linux's end waits for it)
    }
    CHECK(true);
}

// Review note (review-fix-linux-copy-sdl-0141 nit): SDL's copy answered for a job while the job still ran (its failed
// tool copy); Take forgets the job, so the job's Done, stored later, is never left in the map. A queued job and an
// already stored one are forgotten too; a ticket already taken or unknown is nothing.
TEST_CASE("clipboard jobs: a forgotten job (running, queued or done) leaves no result behind") {
    CoopClipboard::Jobs jobs;
    std::promise<void> release;
    std::shared_future<void> gate = release.get_future().share();
    std::promise<void> started;
    const std::uint64_t running = jobs.Add([gate, &started] {   // (the tool copy that fails, still running)
        started.set_value();
        gate.wait();
        return Nothing();
    });
    const std::uint64_t queued = jobs.Add([] { return Nothing(); });
    started.get_future().wait();
    jobs.Forget(running);
    jobs.Forget(queued);
    jobs.Forget(9999);   // (unknown: nothing remembered for it)
    const std::uint64_t later = jobs.Add([] { return Nothing(); });   // (a job after them: still kept)
    release.set_value();
    REQUIRE(WaitFor(jobs, later).has_value());
    CHECK_FALSE(jobs.Take(running).has_value());
    CHECK_FALSE(jobs.Take(queued).has_value());
    CHECK(jobs.Stored() == 0);
    const std::uint64_t done = jobs.Add([] { return Nothing(); });
    for (int i = 0; i < 500 && jobs.Stored() == 0; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(10));
    REQUIRE(jobs.Stored() == 1);
    jobs.Forget(done);   // (stored already: it goes now)
    CHECK(jobs.Stored() == 0);
}
