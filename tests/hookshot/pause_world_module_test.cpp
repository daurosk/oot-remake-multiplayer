// Row 462 (owner 12-04: "my game crashed when I opened a menu"; design-fix-462b): hos_coop_game_screen comes for every
// menu screen's update, on several of the game's worker threads at once (patch 0030; coop_pause_tab_module.cpp locks
// for it). CoopPauseWorld::OnScreen keeps its state in the module's plain globals (the episode's strings, the hidden
// panes, the layer), and two screen updates inside it at once raced a string's buffer: a page-heap run caught the read
// of freed memory in CoopPauseWorld::Picture's append; without page heap it was the owner's heap corruption
// (0xc0000374). The fix: one turn at a time, taken with try_to_lock (a concurrent or nested call skips, never waits).
// This drives the real module file through a fake game: a pause manager with one menu hold that every release puts back,
// so each turn releases again and the episode's string grows; several threads call OnScreen across menu changes, and
// the fake notes any moment two threads are inside the module's game work at once.
#include <doctest/doctest.h>

#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <map>
#include <mutex>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

#include "coop_pause_world.h"
#include "coop_pause_world_mode.h"
#include "hos_coop_api.h"

namespace {

namespace P = CoopPauseWorld;
constexpr std::uint64_t kBase = 0x80020000;
constexpr std::uint64_t kGlobal = 0x85000000, kManager = 0x86000000, kArray = 0x86100000;
constexpr std::uint64_t kVtable = 0x87000000, kNotifyFn = 0x88000000;
constexpr std::uint64_t kHoldAt = kArray;   // (the one hold, index 0)

// The fake game's memory (as pause_world_test.cpp's Memory), under its own mutex: the module's threads share it.
std::mutex g_mem_mutex;
std::map<std::uint64_t, std::uint8_t> g_mem;
void Put(std::uint64_t a, const void* v, std::size_t n) {
    for (std::size_t i = 0; i < n; ++i) g_mem[a + i] = static_cast<const std::uint8_t*>(v)[i];
}
void Put32(std::uint64_t a, std::uint32_t v) { Put(a, &v, 4); }
void Put64(std::uint64_t a, std::uint64_t v) { Put(a, &v, 8); }
bool Get(std::uint64_t a, void* out, std::size_t n) {
    for (std::size_t i = 0; i < n; ++i) {
        const auto it = g_mem.find(a + i);
        if (it == g_mem.end()) return false;
        static_cast<std::uint8_t*>(out)[i] = it->second;
    }
    return true;
}
// A manager with one hold, the menu's own key (kMenuHolds[0]), held once, and a notify vtable.
void MakeManager() {
    const std::lock_guard lock(g_mem_mutex);
    g_mem.clear();
    Put64(kBase + P::kPauseMgrSlot, kGlobal);
    Put64(kGlobal, kManager);
    Put32(kManager, 1);
    Put64(kManager + P::kHolds, kArray);
    for (std::uint32_t w = 0; w < 4; ++w) Put32(kManager + P::kWords + 4 * w, 0);
    Put64(kManager + P::kNotify, kVtable);
    Put64(kVtable, kNotifyFn);
    for (std::uint64_t b = 0; b < P::kHoldSize; b += 8) Put64(kHoldAt + b, 0);
    Put32(kHoldAt + P::kHoldKey, P::kMenuHolds[0]);
    Put32(kHoldAt + P::kHoldCount, 1);
}

// What the fake counts: threads inside the module's game work now (and the most ever), this thread's depth in a game
// call (a nested OnScreen made from inside one must make none), the calls made and the skip lines said.
std::atomic<int> g_inside{0};
std::atomic<int> g_max_inside{0};
std::atomic<int> g_max_depth{0};
std::atomic<long> g_work{0};
std::atomic<long> g_calls{0};
std::atomic<int> g_skip_lines{0};
std::atomic<bool> g_log_throws{false};
std::atomic<P::MenuKind> g_kind{P::MenuKind::kNone};
thread_local int t_depth = 0;
// The threads that call OnScreen (the game's screen updates); the bridge's reader thread reads game memory with no
// turn by design (StateJson), so its reads are not counted as the module's work.
thread_local bool t_screen_thread = false;

P::MenuKind KindNow() { return g_kind.load(); }

struct Inside {
    Inside() : counted(t_screen_thread) {
        if (!counted) return;
        const int now = g_inside.fetch_add(1) + 1;
        int seen = g_max_inside.load();
        while (now > seen && !g_max_inside.compare_exchange_weak(seen, now)) {
        }
        g_work.fetch_add(1);
        std::this_thread::yield();   // (widen the window two unserialized callers would meet in)
    }
    ~Inside() {
        if (counted) g_inside.fetch_sub(1);
    }
    const bool counted;
    Inside(const Inside&) = delete;
    Inside& operator=(const Inside&) = delete;
};

int FakeRead(std::uint64_t a, void* out, std::size_t n) {
    const Inside in;
    const std::lock_guard lock(g_mem_mutex);
    return Get(a, out, n) ? 1 : 0;
}
int FakeWrite(std::uint64_t a, const void* v, std::size_t n) {
    const Inside in;
    const std::lock_guard lock(g_mem_mutex);
    Put(a, v, n);
    return 1;
}
int FakeCas(std::uint64_t a, std::uint32_t expected, std::uint32_t desired, std::uint32_t* seen) {
    const Inside in;
    const std::lock_guard lock(g_mem_mutex);
    std::uint32_t now = 0;
    if (!Get(a, &now, 4)) return 0;
    if (seen != nullptr) *seen = now;
    if (now == expected) Put32(a, desired);
    return 1;
}
// The notify (the hold's release) puts the hold back, so the next turn releases again; every other game call fails
// (the picture then falls back: Follow's fallback path runs too). Every 50th call nests an OnScreen, as a game call of
// ours that ran a screen update again on the same thread would.
int FakeCall(void* ctx, const HosCoopCall* k, std::uint64_t* x0) {
    const Inside in;
    ++t_depth;
    int seen = g_max_depth.load();
    while (t_depth > seen && !g_max_depth.compare_exchange_weak(seen, t_depth)) {
    }
    const long n = g_calls.fetch_add(1) + 1;
    if (n % 50 == 0) P::OnScreen(ctx, &KindNow);
    int ok = 0;
    if (k != nullptr && k->function == kNotifyFn) {
        const std::lock_guard lock(g_mem_mutex);
        Put32(kHoldAt + P::kHoldCount, 1);
        ok = 1;
    }
    if (x0 != nullptr) *x0 = 0;
    --t_depth;
    return ok;
}
void FakeLog(const char* line) {
    if (line != nullptr && std::strstr(line, "came on another thread at the same time: skipped") != nullptr) {
        g_skip_lines.fetch_add(1);
        return;   // (review N3: only a body line throws, never the skip's)
    }
    if (g_log_throws.exchange(false)) throw std::runtime_error("log");
}
std::uint64_t FakeScratch(void*, const void*, std::size_t) { return 0; }

const HosCoopApi& Api() {
    static const HosCoopApi api = [] {
        HosCoopApi a{};
        a.version = HOS_COOP_API_VERSION;
        a.size = sizeof(HosCoopApi);
        a.main_base = kBase;
        a.read = &FakeRead;
        a.write = &FakeWrite;
        a.cas32 = &FakeCas;
        a.call = &FakeCall;
        a.log = &FakeLog;
        a.scratch = &FakeScratch;
        return a;
    }();
    return api;
}

// Each test's end (also on a failed REQUIRE): the module idle again (the setting off for one update) and
// CoopPauseWorldMode back to a game's start (its choice on, no session), so no later test (pause_world_mode_test's
// defaults) finds the setting this file put in force. Before, the last test left TestSet(false) (choice off).
struct Session {
    Session() = default;
    Session(const Session&) = delete;
    Session& operator=(const Session&) = delete;
    ~Session() {
        CoopPauseWorldMode::TestSet(false);
        g_kind = P::MenuKind::kNone;
        P::OnScreen(nullptr, &KindNow);
        CoopPauseWorldMode::SetChoice(true);
        CoopPauseWorldMode::OnLeft();
    }
};

// The module's state back to a session's start: the setting off for one update (kIdle resets its flags), then on.
// Hold what it gives for the whole test (`const Session session = Fresh();`).
[[nodiscard]] Session Fresh() {
    t_screen_thread = true;   // (the test's own thread calls OnScreen too)
    MakeManager();
    P::Init(&Api());
    CoopPauseWorldMode::TestSet(false);
    g_kind = P::MenuKind::kNone;
    P::OnScreen(nullptr, &KindNow);
    CoopPauseWorldMode::TestSet(true);
    g_inside = 0, g_max_inside = 0, g_max_depth = 0, g_work = 0, g_calls = 0;
    return {};
}

}  // namespace

TEST_CASE("pause world module: screen updates on several threads take turns (row 462)") {
    const Session session = Fresh();
    const int skips_before = g_skip_lines.load();
    constexpr int kThreads = 4;
    constexpr int kUpdates = 20000;
    std::atomic<bool> done{false};
    // (a 5th thread: the menu opening, changing kind and closing; each change resets the episode)
    std::thread flipper([&] {
        const P::MenuKind kinds[] = {P::MenuKind::kMenu, P::MenuKind::kNone, P::MenuKind::kQuick, P::MenuKind::kOcarina};
        for (unsigned i = 0; !done.load(); ++i) {
            g_kind = kinds[i % 4];
            std::this_thread::sleep_for(std::chrono::microseconds(300));
        }
    });
    // (a 6th: the bridge's state and the input-off wraps' readers, which take no lock)
    std::thread reader([&] {
        while (!done.load()) {
            (void)P::StateJson();
            (void)P::WorldRuns();
            (void)P::OurInputOff();
        }
    });
    std::vector<std::thread> workers;
    for (int t = 0; t < kThreads; ++t) {
        workers.emplace_back([] {
            t_screen_thread = true;
            for (int i = 0; i < kUpdates; ++i) P::OnScreen(nullptr, &KindNow);
        });
    }
    for (auto& w : workers) w.join();
    done = true;
    flipper.join();
    reader.join();
    CHECK(g_work.load() > 0);
    CHECK(g_calls.load() > 0);              // (releases were made: the episode's string grew)
    CHECK(g_max_inside.load() == 1);        // (never two threads in the module's game work at once)
    CHECK(g_max_depth.load() == 1);         // (a nested OnScreen made no game call)
    CHECK(g_skip_lines.load() - skips_before <= 1);   // (said once a process)
    CHECK(g_skip_lines.load() >= 1);        // (four threads met: the skip was said)
}

TEST_CASE("pause world module: after the storm the turn is free and the picture whole (row 462)") {
    const Session session = Fresh();
    std::vector<std::thread> workers;
    for (int t = 0; t < 4; ++t) {
        workers.emplace_back([t] {
            t_screen_thread = true;
            for (int i = 0; i < 2000; ++i) {
                g_kind = (i + t) % 2 == 0 ? P::MenuKind::kMenu : P::MenuKind::kNone;
                P::OnScreen(nullptr, &KindNow);
            }
        });
    }
    for (auto& w : workers) w.join();
    g_kind = P::MenuKind::kNone;
    P::OnScreen(nullptr, &KindNow);
    const std::string state = P::StateJson();
    CHECK(state.find("\"picture_hidden\":0") != std::string::npos);
    CHECK(state.find("\"world_runs\":false") != std::string::npos);
    const long before = g_work.load();
    P::OnScreen(nullptr, &KindNow);         // (the turn was given back: this one does its work)
    CHECK(g_work.load() > before);
}

TEST_CASE("pause world module: a throw inside the turn gives it back (row 462)") {
    const Session session = Fresh();
    g_kind = P::MenuKind::kMenu;
    g_log_throws = true;                    // (the first release's line throws)
    P::OnScreen(nullptr, &KindNow);
    CHECK_FALSE(g_log_throws.load());       // (the throw happened inside the turn)
    const long before = g_work.load();
    P::OnScreen(nullptr, &KindNow);
    CHECK(g_work.load() > before);
}
