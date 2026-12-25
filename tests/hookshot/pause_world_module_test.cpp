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

// fix-flaky-ctest-trio-0152: the module reads this clock, not the real one, so every time rule (kTailUs, kQuestionUs,
// the yes/no spans) is stepped by the test with Pass(ms): no sleep, no margin a loaded PC can pass between two updates.
// Each read is one microsecond after the last, as a real clock that never stands still between two calls.
std::atomic<std::uint64_t> g_now_us{1000000000};   // (not 0: the module reads 0 as "never")
std::uint64_t FakeNowUs() { return g_now_us.fetch_add(1) + 1; }
void Pass(int ms) { g_now_us.fetch_add(static_cast<std::uint64_t>(ms) * 1000); }
const bool g_fake_clock = (P::SetClockForTest(&FakeNowUs), true);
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
// fix-title-stuck-root-0144: the notify puts the hold back (row 462's storm) unless a test turns it off; what the
// module's Reads give (our drive's phase, actors made lately).
std::atomic<bool> g_notify_restores{true};
std::atomic<int> g_drive_phase{0}, g_made{0};
std::atomic<bool> g_title_up{false};
std::atomic<int> g_strip{-1};   // fix-join-inside-black-0152: the tab strip's state (2 open, 3 closing; -1 never seen)
P::Reads ReadsNow() {
    P::Reads r;
    r.drive_phase = g_drive_phase.load(), r.made_lately = g_made.load(), r.title_up = g_title_up.load();
    if (g_strip.load() >= 0) r.strip_state = g_strip.load(), r.strip_ago_ms = 0;
    return r;
}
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
        if (g_notify_restores.load()) Put32(kHoldAt + P::kHoldCount, 1);
        ok = 1;
    }
    if (x0 != nullptr) *x0 = 0;
    --t_depth;
    return ok;
}
// fix-title-latch-edges-0144: the module's lines, to count them (any thread)
std::mutex g_lines_mutex;
std::vector<std::string> g_lines;
void FakeLog(const char* line) {
    if (line != nullptr && std::strstr(line, "came on another thread at the same time: skipped") != nullptr) {
        g_skip_lines.fetch_add(1);
        return;   // (review N3: only a body line throws, never the skip's)
    }
    if (g_log_throws.exchange(false)) throw std::runtime_error("log");
    if (line != nullptr) {
        const std::lock_guard lock(g_lines_mutex);
        g_lines.emplace_back(line);
    }
}
void ClearLines() {
    const std::lock_guard lock(g_lines_mutex);
    g_lines.clear();
}
int LinesWith(const char* part) {
    const std::lock_guard lock(g_lines_mutex);
    int n = 0;
    for (const std::string& l : g_lines) n += l.find(part) != std::string::npos ? 1 : 0;
    return n;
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
        g_notify_restores = true, g_drive_phase = 0, g_made = 0, g_title_up = false, g_strip = -1;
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
            // At least kUpdates, and on until what the checks below look at has happened: a menu's hold let go (the
            // flipper got its turn) and two threads met. On a loaded PC all the updates could end before either.
            for (int i = 0; i < kUpdates || g_calls.load() == 0 || g_skip_lines.load() == 0; ++i) {
                P::OnScreen(nullptr, &KindNow);
            }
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

// fix-map-change-menu-stale (A357): a hitch or the test bridge's hold between the menu's last update and a warp's event
// made WorldRuns false by its age alone; the map change ran under the open menu and the picture stayed black. The fake
// game has no picture, so WorldRuns is never true here: CameraInputOff reads the same freshness (ScreensFresh).
TEST_CASE("pause world module: a game that stood still still counts its menu as open") {
    const Session session = Fresh();
    g_kind = P::MenuKind::kQuick;
    P::NoteFrame();
    P::OnScreen(nullptr, &KindNow);
    REQUIRE(P::CameraInputOff());
    Pass(1000);       // (no frame ran)
    P::NoteFrame();   // the first frame after it asks before its screens update
    CHECK(P::CameraInputOff());
    // The screens stopped while the game runs on: our Link is never left without input.
    for (int i = 0; i < 20; ++i) {
        P::NoteFrame();
        Pass(16);
    }
    CHECK_FALSE(P::CameraInputOff());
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

// fix-quickswitch-camera-0144: CameraInputOff follows the kind the last screen update saw, whatever the setting (solo
// and co-op idle too: the item choice never stops the world), and is off at the first update after it closes.
TEST_CASE("pause world module: the camera's input is off while the R item choice is in front, solo too") {
    const Session session = Fresh();
    g_kind = P::MenuKind::kQuick;
    P::OnScreen(nullptr, &KindNow);
    CHECK(P::CameraInputOff());
    g_kind = P::MenuKind::kNone;   // (closed: back the same update)
    P::OnScreen(nullptr, &KindNow);
    CHECK_FALSE(P::CameraInputOff());
    g_kind = P::MenuKind::kMenu;   // (the + / - menu: InputOff's, not this)
    P::OnScreen(nullptr, &KindNow);
    CHECK_FALSE(P::CameraInputOff());
    CoopPauseWorldMode::TestSet(false);   // (the setting not in force: solo, co-op idle)
    g_kind = P::MenuKind::kQuick;
    P::OnScreen(nullptr, &KindNow);
    CHECK(P::CameraInputOff());
    g_kind = P::MenuKind::kNone;
    P::OnScreen(nullptr, &KindNow);
    CHECK_FALSE(P::CameraInputOff());
}

// fix-title-stuck-session-world-0144: in a session, System's question under the + menu holds the world: A waits until the
// hold is seen in force for 2 screen updates; solo / co-op idle (the option not in force): no latch, A never kept.
TEST_CASE("title hold: the module keeps A only in a session, until the hold is in force, solo never") {
    {
        const Session session = Fresh();   // (in force; the fake's one menu hold is held: an event's menu, say)
        // (fix-title-latch-edges-0144: the question's update after Fresh's, never in the same microsecond: live = updated
        // since our last update; here nothing was let go, so the page does not latch and the question must)
        Pass(2);
        g_kind = P::MenuKind::kMenu;
        P::QuestionSeen();
        P::PagesSeen(2, P::kSystemPageCategory);
        P::OnScreen(nullptr, &KindNow);
        CHECK(P::TitleHoldOn());
        CHECK(P::TitleHoldPending());       // (1 update seen: not yet)
        const long calls = g_calls.load();
        P::QuestionSeen();
        P::OnScreen(nullptr, &KindNow);
        CHECK(P::TitleHoldOn());
        CHECK(P::TitleHoldPending());       // (fix-title-stuck-quiet-0144: 2 updates under the 1 s floor: not yet)
        Pass(1050);
        P::QuestionSeen();
        P::OnScreen(nullptr, &KindNow);
        CHECK(P::TitleHoldPending());       // (1 update past the floor)
        P::QuestionSeen();
        P::OnScreen(nullptr, &KindNow);
        CHECK(P::TitleHoldOn());
        CHECK_FALSE(P::TitleHoldPending()); // (held 1 s and seen in force for 2 updates: the answer goes)
        CHECK(g_calls.load() == calls);     // (nothing let go under the latch: no notify)
        std::uint32_t count = 0;
        {
            const std::lock_guard lock(g_mem_mutex);
            Get(kHoldAt + P::kHoldCount, &count, 4);
        }
        CHECK(count == 1);
        CHECK(P::OurInputOff());            // (our Link's input off under the hold)
    }
    CHECK_FALSE(P::TitleHoldOn());          // (kIdle: the latch cleared)
    {
        const Session session = Fresh();
        CoopPauseWorldMode::TestSet(false);   // (solo, co-op idle)
        g_kind = P::MenuKind::kMenu;
        P::QuestionSeen();
        P::OnScreen(nullptr, &KindNow);
        CHECK_FALSE(P::TitleHoldOn());
        CHECK_FALSE(P::TitleHoldPending());
        CHECK_FALSE(P::TitleHoldTaken());
    }
    Pass(450);   // (the question gone for any later test)
}

// ---- fix-title-stuck-root-0144 (reports/rca-title-stuck-hold-fails-0144.md) ----
namespace {
std::uint32_t HoldCount() {
    std::uint32_t count = 0;
    const std::lock_guard lock(g_mem_mutex);
    Get(kHoldAt + P::kHoldCount, &count, 4);
    return count;
}
void Update() { P::OnScreen(nullptr, &KindNow, &ReadsNow); }
}  // namespace

// item 4: one update that reads no menu kind under the open menu keeps the let-go state; a menu up after the tail is
// new. (The fake's notify puts the hold back, so the world never runs here: the picture's game calls are not faked. The
// kept keys show in the answer line; the re-opened menu's update has our drive on, so it lets nothing go itself.)
TEST_CASE("title hold: a short 'no menu' read under the open menu keeps the let-go keys, after the tail they reset") {
    Pass(1100);   // (no earlier test's menu inside the tail)
    const Session session = Fresh();
    g_kind = P::MenuKind::kMenu;
    Update();                      // (the menu's hold let go: the key learned)
    const std::string let = "title answer: keys let go 0xb584333e,";
    REQUIRE(P::TitleAnswerLine(0).find(let) != std::string::npos);
    g_kind = P::MenuKind::kNone;   // (one read of no menu)
    Update();
    g_drive_phase = 1;
    g_kind = P::MenuKind::kMenu;
    Update();
    CHECK(P::TitleAnswerLine(0).find(let) != std::string::npos);   // (kept: before the fix 'none')
    // no menu for longer than the tail: the next menu is a new one
    g_kind = P::MenuKind::kNone;
    Update();
    Pass(1100);
    Update();
    g_kind = P::MenuKind::kMenu;
    Update();
    CHECK(P::TitleAnswerLine(0).find("title answer: keys let go none,") != std::string::npos);
}

// item 1: our to-title drive is solo's menu: the gate closed from phase 1, nothing let go; the drive ended: let go again.
TEST_CASE("title hold: while our drive to the title is on, no menu hold is let go (PlanFor never kRelease)") {
    const Session session = Fresh();
    g_drive_phase = 1;
    g_kind = P::MenuKind::kMenu;
    const long calls = g_calls.load();
    for (int i = 0; i < 3; ++i) Update();
    CHECK(HoldCount() == 1);
    CHECK(g_calls.load() == calls);   // (no release: no notify)
    CHECK_FALSE(P::WorldRuns());
    g_drive_phase = 0;                // (gave up with the menu still open: the normal plan lets go again)
    Update();
    CHECK(g_calls.load() > calls);
    // option off (solo, co-op idle): the drive changes nothing (kIdle)
    CoopPauseWorldMode::TestSet(false);
    g_drive_phase = 1;
    Update();
    CHECK_FALSE(P::WorldRuns());
    CHECK_FALSE(P::TitleHoldOn());
}

// item 3: both askers wait on held-and-quiet; the System page starts the latch (item 2).
TEST_CASE("title hold: the answer waits while actors are made, passes once held and quiet, the answer line") {
    Pass(1100);   // (no earlier test's menu inside the tail)
    const Session session = Fresh();
    g_notify_restores = false;
    g_drive_phase = 1;             // (the drive: the menu held from its open)
    g_made = 4;                    // (the re-make loop)
    g_kind = P::MenuKind::kMenu;
    P::PagesSeen(2, P::kSystemPageCategory);
    Update();
    CHECK(P::TitleHoldOn());       // (the System page latches)
    for (int i = 0; i < 3; ++i) {
        P::PagesSeen(2, P::kSystemPageCategory);
        Update();
        CHECK(P::TitleHoldPending());
    }
    g_made = 0;
    P::PagesSeen(2, P::kSystemPageCategory);
    Update();
    CHECK(P::TitleHoldPending());  // (1 update quiet)
    P::PagesSeen(2, P::kSystemPageCategory);
    Update();
    CHECK(P::TitleHoldPending());  // (fix-title-stuck-quiet-0144: quiet, but held under the 1 s floor)
    Pass(1050);
    P::PagesSeen(2, P::kSystemPageCategory);
    Update();
    CHECK(P::TitleHoldPending());  // (1 update past the floor)
    P::PagesSeen(2, P::kSystemPageCategory);
    Update();
    CHECK_FALSE(P::TitleHoldPending());
    const std::string line = P::TitleAnswerLine(2);
    CHECK(line.find("coop: pause world: title answer: keys let go none, held 0xb584333e, held for ") == 0);
    CHECK(line.find("actors made in the last 1 s: 0, drive phase 2, waited ") != std::string::npos);
    CHECK(line.find("cap passed") == std::string::npos);
    // option off: never pending, never latched
    CoopPauseWorldMode::TestSet(false);
    P::PagesSeen(2, P::kSystemPageCategory);
    Update();
    CHECK_FALSE(P::TitleHoldPending());
    CHECK_FALSE(P::TitleHoldOn());
}

// ---- fix-title-stuck-black-0144 (reports/rca-title-stuck-held-quiet-black-0144.md) ----
namespace {
// A second hold that is not the menu's (an event's, say): the world never runs, so the fake's picture is never asked
// to go live (its game calls are not faked).
void AddOtherHold() {
    const std::lock_guard lock(g_mem_mutex);
    Put32(kManager, 2);
    for (std::uint64_t b = 0; b < P::kHoldSize; b += 8) Put64(kHoldAt + P::kHoldSize + b, 0);
    Put32(kHoldAt + P::kHoldSize + P::kHoldKey, 0x12345678u);
    Put32(kHoldAt + P::kHoldSize + P::kHoldCount, 1);
}
void SetHoldCount(std::uint32_t n) {
    const std::lock_guard lock(g_mem_mutex);
    Put32(kHoldAt + P::kHoldCount, n);
}
// The pad's way up to the yes: the menu's hold let go on another page, the System page latches and takes it back, the
// question comes up.
void UpToTheQuestion() {
    g_notify_restores = false;
    g_kind = P::MenuKind::kMenu;
    P::PagesSeen(2, 1);
    Update();                                   // (the menu's hold let go: count 1 -> 0, the key learned)
    REQUIRE(HoldCount() == 0);
    P::PagesSeen(2, P::kSystemPageCategory);
    Update();                                   // (the page latches and takes it back in the same update)
    REQUIRE(P::TitleHoldOn());
    REQUIRE(HoldCount() == 1);
    REQUIRE(P::TitleHoldTaken());
    P::QuestionSeen();
    P::PagesSeen(2, P::kSystemPageCategory);
    Update();
}
}  // namespace

// The failing run's order (keep-ip32-title B 22379 -> 22442): the yes passed, 10+ state-2 page updates while the menu
// fades, pages state 3 with the question's 400 ms tail still inside: the latch never goes off before the menu is gone,
// nothing is taken on the closing menu, and at the end no key of ours is held.
TEST_CASE("title hold: the failing run's order: a pad yes stays latched, no retake on the closing menu, none of ours left") {
    Pass(1100);   // (no earlier test's question or menu tail)
    const Session session = Fresh();
    AddOtherHold();
    UpToTheQuestion();
    P::QuestionSeen();
    P::AnswerSeen(P::Answer::kYes);             // (the pad's A on Pa_Button_00, given to the game)
    Update();
    CHECK(P::TitleHoldOn());
    for (int i = 0; i < 12; ++i) {              // (the menu fades: its pages stay in state 2)
        P::PagesSeen(2, P::kSystemPageCategory);
        Update();
        CHECK(P::TitleHoldOn());
        CHECK(HoldCount() == 1);                // (nothing let go after the yes)
    }
    Pass(1050);
    P::PagesSeen(2, P::kSystemPageCategory);
    Update();
    CHECK(P::TitleHoldOn());                    // (past 1 s: a yes is still a yes; before the fix 'answered No')
    CHECK(HoldCount() == 1);
    SetHoldCount(0);                            // (the game's own release at the close)
    P::QuestionSeen();                          // (the question's tail inside 400 ms, as at 22420)
    P::PagesSeen(3, P::kSystemPageCategory);    // (the menu closing)
    Update();
    CHECK(HoldCount() == 0);                    // (no second take on the closing menu: before the fix 0 -> 1)
    CHECK(P::TitleHoldOn());
    CHECK_FALSE(P::TitleHoldTaken());
    P::PagesSeen(3, P::kSystemPageCategory);
    Update();
    CHECK(HoldCount() == 0);
    g_kind = P::MenuKind::kNone;                // (the menu gone)
    Update();
    CHECK(HoldCount() == 0);
    CHECK_FALSE(P::TitleHoldTaken());
    P::TripOver(nullptr);                       // (the title made: nothing of ours to let go)
    CHECK(HoldCount() == 0);
    CHECK_FALSE(P::TitleHoldOn());
}

// item 4: the title made with our take still held (the game let nothing go): TripOver lets it go, no menu update needed.
TEST_CASE("title hold: the title screen made ends the trip: our take still held is let go") {
    Pass(1100);
    const Session session = Fresh();
    AddOtherHold();
    UpToTheQuestion();
    P::QuestionSeen();
    P::AnswerSeen(P::Answer::kYes);
    Update();
    g_kind = P::MenuKind::kNone;
    Update();
    CHECK(HoldCount() == 1);                    // (ours, inside the trip)
    CHECK(P::TitleHoldTaken());
    P::TripOver(nullptr);
    CHECK(HoldCount() == 0);
    CHECK_FALSE(P::TitleHoldTaken());
    CHECK_FALSE(P::TitleHoldOn());
}

// fix-title-hold-game-closed-menu-0144: after the menu is gone our takes stay for the trip only after a yes (its
// button, or an A not read); no answer (the game shut the menu) or No gives them back at the first update past the tail.
namespace {
void UpToTheMenuGone(P::Answer a, bool closing = true) {
    AddOtherHold();
    UpToTheQuestion();
    P::QuestionSeen();
    P::AnswerSeen(a);                           // (kNone: no answer at all)
    Update();
    if (a == P::Answer::kUnread && closing) {
        P::PagesSeen(3, P::kSystemPageCategory);   // (the menu closing after the A)
        Update();
    }
    REQUIRE(HoldCount() == 1);                  // (our take, the game evened nothing)
    REQUIRE(P::TitleHoldTaken());
    g_kind = P::MenuKind::kNone;                // (the menu gone)
    Pass(1100);   // (past kTailUs)
}
}  // namespace

TEST_CASE("title hold: the game shuts the menu under the question, no answer: our take given back at once") {
    Pass(1100);
    const Session session = Fresh();
    UpToTheMenuGone(P::Answer::kNone);
    for (int i = 0; i < 4; ++i) Update();
    CHECK_FALSE(P::TitleHoldTaken());           // (before the fix: kept 20 s, kTripMaxUs)
    CHECK(HoldCount() == 0);
}

TEST_CASE("title hold: an A not read, the menu gone: our take kept for the trip, TripOver lets it go") {
    Pass(1100);
    const Session session = Fresh();
    UpToTheMenuGone(P::Answer::kUnread);
    for (int i = 0; i < 4; ++i) Update();
    CHECK(P::TitleHoldTaken());
    CHECK(HoldCount() == 1);
    P::TripOver(nullptr);
    CHECK(HoldCount() == 0);
    CHECK_FALSE(P::TitleHoldTaken());
}

// review-0144-jn: an A not read and no closing pages seen (the menu simply gone): still the yes side, kept.
TEST_CASE("title hold: an A not read, the menu gone with no closing pages: our take kept for the trip") {
    Pass(1100);
    const Session session = Fresh();
    UpToTheMenuGone(P::Answer::kUnread, false);
    for (int i = 0; i < 4; ++i) Update();
    CHECK(P::TitleHoldTaken());
    CHECK(HoldCount() == 1);
    P::TripOver(nullptr);
    CHECK(HoldCount() == 0);
    CHECK_FALSE(P::TitleHoldTaken());
}

TEST_CASE("title hold: a yes, the menu gone: our take kept for the trip, TripOver lets it go") {
    Pass(1100);
    const Session session = Fresh();
    UpToTheMenuGone(P::Answer::kYes);
    for (int i = 0; i < 4; ++i) Update();
    CHECK(P::TitleHoldTaken());
    CHECK(HoldCount() == 1);
    P::TripOver(nullptr);
    CHECK(HoldCount() == 0);
    CHECK_FALSE(P::TitleHoldTaken());
}

TEST_CASE("title hold: No under the open menu, then the menu gone: nothing of ours kept") {
    Pass(1100);
    const Session session = Fresh();
    AddOtherHold();
    UpToTheQuestion();
    P::QuestionSeen();
    P::AnswerSeen(P::Answer::kNo);
    Update();
    P::PagesSeen(2, P::kSystemPageCategory);
    Update();
    g_kind = P::MenuKind::kNone;
    Pass(1100);
    Update();
    CHECK_FALSE(P::TitleHoldTaken());
    CHECK(HoldCount() == 0);
}

// item 1: No (the other button or B): the latch off in that update, the plan lets the hold go, no retake while the
// page is spent.
TEST_CASE("title hold: No passed: latch off at once, the hold let go, no retake on the spent page") {
    Pass(1100);
    const Session session = Fresh();
    AddOtherHold();
    UpToTheQuestion();
    P::AnswerSeen(P::Answer::kNo);
    Update();
    CHECK_FALSE(P::TitleHoldOn());
    Update();                                   // (the plan lets it go again)
    CHECK(HoldCount() == 0);
    for (int i = 0; i < 5; ++i) {
        P::PagesSeen(2, P::kSystemPageCategory);
        Update();
        CHECK_FALSE(P::TitleHoldOn());
        CHECK(HoldCount() == 0);                // (the page asks no more until left)
    }
}

// kIdle (the session over) with our take held: the open menu keeps it, as solo's menu holds the world
// (fix-join-inside-black-0152); still held once the menu is gone: given back before the state is forgotten.
TEST_CASE("title hold: kIdle with a take held: the open menu keeps it, given back once the menu is gone") {
    Pass(1100);
    const Session session = Fresh();
    AddOtherHold();
    UpToTheQuestion();
    REQUIRE(HoldCount() == 1);
    CoopPauseWorldMode::TestSet(false);
    Update();
    CHECK(HoldCount() == 1);                    // (the menu still open under solo's rules: paused)
    CHECK_FALSE(P::TitleHoldOn());
    g_kind = P::MenuKind::kNone;
    Pass(1100);
    Update();
    Update();
    CHECK(HoldCount() == 0);
    CHECK_FALSE(P::TitleHoldTaken());
}

// the button not read: yes-side until 1 s of state-2 pages after the question's last update, then No.
TEST_CASE("title hold: the answer's button not read: yes-side for 2 s, then No, the menu closing reads yes") {
    Pass(1100);
    {
        const Session session = Fresh();
        AddOtherHold();
        UpToTheQuestion();
        P::QuestionSeen();
        P::AnswerSeen(P::Answer::kUnread);
        Update();
        Pass(500);
        P::PagesSeen(2, P::kSystemPageCategory);
        Update();
        CHECK(P::TitleHoldOn());                // (under 2 s: yes-side)
        CHECK(HoldCount() == 1);
        Pass(550);
        P::PagesSeen(2, P::kSystemPageCategory);
        Update();
        CHECK(P::TitleHoldOn());                // (review-0144-jl: 1.05 s, past the yes fade's ~0.85 s: still yes-side)
        Pass(1000);
        P::PagesSeen(2, P::kSystemPageCategory);
        Update();
        CHECK_FALSE(P::TitleHoldOn());          // (2 s of state-2 pages: No)
    }
    Pass(1100);
    {
        const Session session = Fresh();
        AddOtherHold();
        UpToTheQuestion();
        P::QuestionSeen();
        P::AnswerSeen(P::Answer::kUnread);
        Update();
        SetHoldCount(0);
        P::PagesSeen(3, P::kSystemPageCategory);   // (the menu closing after the A: a yes)
        Update();
        CHECK(P::TitleHoldOn());
        CHECK(HoldCount() == 0);                // (no take on the closing menu)
        Pass(1100);
        P::PagesSeen(3, P::kSystemPageCategory);
        Update();
        CHECK(HoldCount() == 0);
        CHECK(P::TitleHoldOn());                // (a yes: held until the menu is gone)
    }
    Pass(450);
}

// review-0144-jl: a yes whose + menu stays open (a Save's question: no trip) holds the world at most kYesStaysOpenUs;
// then the latch goes as for No, the plan lets the hold go, the page asks no more, and nothing of ours is held once the
// menu is gone (before: held under the whole menu, then kTripMaxUs in play).
TEST_CASE("title hold: a yes whose menu stays open lets the holds go after 3 s, nothing of ours left") {
    Pass(1100);
    const Session session = Fresh();
    AddOtherHold();
    UpToTheQuestion();
    P::QuestionSeen();
    P::AnswerSeen(P::Answer::kYes);
    Update();
    CHECK(P::TitleHoldOn());
    Pass(1500);
    P::PagesSeen(2, P::kSystemPageCategory);
    Update();
    CHECK(P::TitleHoldOn());                    // (under 3 s: a yes)
    CHECK(HoldCount() == 1);
    Pass(1600);
    P::PagesSeen(2, P::kSystemPageCategory);
    Update();
    CHECK_FALSE(P::TitleHoldOn());              // (the menu stayed open: no trip)
    P::PagesSeen(2, P::kSystemPageCategory);
    Update();                                   // (the plan lets it go again)
    CHECK(HoldCount() == 0);
    for (int i = 0; i < 3; ++i) {
        P::PagesSeen(2, P::kSystemPageCategory);
        Update();
        CHECK_FALSE(P::TitleHoldOn());          // (the page spent: no new latch, no retake)
        CHECK(HoldCount() == 0);
    }
    g_kind = P::MenuKind::kNone;
    Update();
    CHECK(HoldCount() == 0);
    CHECK_FALSE(P::TitleHoldTaken());
}

// review-0144-jl: kFallback (a failure inside the turn sets g_failed) with our take held: given back on that path.
TEST_CASE("title hold: kFallback with a take held gives it back") {
    Pass(1100);
    const Session session = Fresh();
    AddOtherHold();
    UpToTheQuestion();
    REQUIRE(HoldCount() == 1);
    g_log_throws = true;                        // (the next line throws: the turn's catch sets g_failed)
    P::AnswerSeen(P::Answer::kNo);
    Update();
    for (int i = 0; i < 3; ++i) {
        P::PagesSeen(2, P::kSystemPageCategory);
        Update();                               // (kFallback: the open menu pauses, as in 0.12.0)
    }
    CHECK(HoldCount() == 1);
    g_kind = P::MenuKind::kNone;
    Pass(1100);
    for (int i = 0; i < 2; ++i) Update();       // (the menu gone: SettleMenu gives ours back before the return)
    CHECK(HoldCount() == 0);
    CHECK_FALSE(P::TitleHoldTaken());
}

// ---- fix-title-cancel-hold-flaps-0144 (reports/rca-title-cancel-hold-flaps-0144.md) ----
// After No the question window keeps updating while it fades (~0.5 s, every update): the spent question latches no
// more (before: on / off every 2nd update, hold 14 taken back each time, keep-ip34-title c-game-out-B 17933-18016).
TEST_CASE("title hold: No, then the question's close fade: no new latch, no take, exactly one 'answered No'") {
    Pass(1100);
    const Session session = Fresh();
    AddOtherHold();
    UpToTheQuestion();
    ClearLines();
    P::QuestionSeen();
    P::AnswerSeen(P::Answer::kNo);              // (Cancel)
    P::PagesSeen(2, P::kSystemPageCategory);
    Update();
    CHECK_FALSE(P::TitleHoldOn());
    for (int i = 0; i < 30; ++i) {              // (the fade: the same question updated before every update of ours)
        P::QuestionSeen();
        P::PagesSeen(2, P::kSystemPageCategory);
        Update();
        CHECK_FALSE(P::TitleHoldOn());
    }
    CHECK(LinesWith("title hold off (answered No") == 1);
    CHECK(LinesWith("title hold on") == 0);
    CHECK(LinesWith("(System's question): taken back") == 0);
    CHECK(HoldCount() == 0);                    // (let go once after the No, never taken again)
    // a new press on the same question (an A on Title Screen inside the fade): asks again, the safe (held) side
    P::QuestionSeen();
    P::AnswerSeen(P::Answer::kUnread);
    P::PagesSeen(2, P::kSystemPageCategory);
    Update();
    CHECK(P::TitleHoldOn());
    CHECK(HoldCount() == 1);
    Pass(450);   // (the question and pages gone quiet)
}

TEST_CASE("title hold: a spent question's page stays spent, a new question latches again") {
    Pass(1100);
    const Session session = Fresh();
    AddOtherHold();
    UpToTheQuestion();
    P::QuestionSeen();
    P::AnswerSeen(P::Answer::kNo);
    P::PagesSeen(2, P::kSystemPageCategory);
    Update();
    for (int i = 0; i < 5; ++i) {
        P::QuestionSeen();
        P::PagesSeen(2, P::kSystemPageCategory);
        Update();
    }
    CHECK_FALSE(P::TitleHoldOn());
    Pass(450);   // (the fade over: past kQuestionUs)
    P::PagesSeen(2, P::kSystemPageCategory);
    Update();
    CHECK_FALSE(P::TitleHoldOn());              // (the page spent until left)
    CHECK(HoldCount() == 0);
    ClearLines();
    P::QuestionSeen();                          // (Title Screen pressed again: a new question)
    P::PagesSeen(2, P::kSystemPageCategory);
    Update();
    CHECK(P::TitleHoldOn());
    CHECK(HoldCount() == 1);
    CHECK(LinesWith("System's question under the + menu") == 1);
    P::QuestionSeen();
    P::AnswerSeen(P::Answer::kYes);             // (yes: unchanged, held until the menu is gone)
    P::PagesSeen(2, P::kSystemPageCategory);
    Update();
    CHECK(P::TitleHoldOn());
    CHECK(LinesWith("answered yes (its yes button)") == 1);
    Pass(450);
}

// ---- fix-title-save-yes-world-stopped-0144 (reports/rca-title-save-yes-world-stopped-0144.md) ----
// The game reopens the + menu straight on System: kind and pages state 2 read in ONE update after no menu past the
// tail. That update releases (the world runs), no latch in it; the page latches one update later ('world ran yes').
TEST_CASE("title hold: a menu first seen already on System releases first, the page latches after") {
    Pass(1100);
    const Session session = Fresh();
    AddOtherHold();
    g_notify_restores = false;
    ClearLines();
    g_kind = P::MenuKind::kMenu;
    P::PagesSeen(2, P::kSystemPageCategory);
    Update();
    CHECK_FALSE(P::TitleHoldOn());              // (before the fix: latched here, world ran no, nothing let go)
    CHECK(HoldCount() == 0);                    // (the menu's hold let go in this update)
    CHECK(P::TitleAnswerLine(0).find("keys let go 0xb584333e,") != std::string::npos);
    P::PagesSeen(2, P::kSystemPageCategory);
    Update();
    CHECK(P::TitleHoldOn());                    // (as a player-opened menu: the page latch after the release)
    CHECK(HoldCount() == 1);
    CHECK(LinesWith("System's page under the + menu") == 1);
}

namespace {
// The Save's way: the menu's hold let go on another page, the System page latches and takes it back, (`question`: a
// question answered yes) the game closes the menu (pages state 3, then no menu past the tail: the latch off, our take
// given back), then reopens it on System holding the world again. `title`: the title screen seen while it was gone.
void SaveThenReopen(bool question, bool title, bool game_holds = false) {
    AddOtherHold();                             // (an event's hold too: the fake's world never runs, its picture not faked)
    g_notify_restores = false;
    g_kind = P::MenuKind::kMenu;
    P::PagesSeen(2, 1);
    Update();
    P::PagesSeen(2, P::kSystemPageCategory);
    Update();
    REQUIRE(P::TitleHoldOn());
    REQUIRE(HoldCount() == 1);
    if (question) {
        P::QuestionSeen();
        P::AnswerSeen(P::Answer::kYes);
        P::PagesSeen(2, P::kSystemPageCategory);
        Update();
        REQUIRE(LinesWith("answered yes (its yes button)") == 1);
    }
    P::PagesSeen(3, P::kSystemPageCategory);    // (the game closes the menu)
    Update();
    g_kind = P::MenuKind::kNone;
    Update();
    Pass(1100);   // (past the tail: the menu gone)
    g_title_up = title;
    Update();
    g_title_up = false;
    REQUIRE_FALSE(P::TitleHoldOn());
    REQUIRE(HoldCount() == (question ? 1u : 0u));   // (no answer: our take given back; a yes: kept for the trip)
    // (fix-title-save-and-fade-0144: the game's own reopen after a Save holds NOTHING (keep-ip35-title g 1394-1445); a
    // player's + within 20 s of a close may hold the world again: `game_holds`)
    if (game_holds) SetHoldCount(question ? 2 : 1);   // (on top of a take of ours)
    g_kind = P::MenuKind::kMenu;                // (the + menu's pages opening: 0 -> 1, -3: the pages decide the reopen)
    P::PagesSeen(0, P::kSystemPageCategory);
    Update();
    P::PagesSeen(1, P::kSystemPageCategory);
    Update();
}
}  // namespace

TEST_CASE("title hold: a close and a reopen within 20 s holding the world again: its page spent, the world runs under it") {
    for (const bool question : {false, true}) {   // (the Save's question not seen, as in keep-ip34-title g-game-out-B; seen)
        Pass(1100);
        const Session session = Fresh();
        ClearLines();
        SaveThenReopen(question, false, true);
        CHECK(LinesWith("reopened the menu (no trip; a Save") == 1);
        CHECK_FALSE(P::TitleHoldOn());
        CHECK(HoldCount() == 0);                // (ours given back, the menu's own let go: the world free)
        CHECK_FALSE(P::TitleHoldTaken());
        for (int i = 0; i < 8; ++i) {
            P::PagesSeen(2, P::kSystemPageCategory);
            Update();
            CHECK_FALSE(P::TitleHoldOn());      // (before the fix: held under the whole reopened menu)
            CHECK(HoldCount() == 0);
            CHECK(P::TitleAnswerLine(0).find("keys let go 0xb584333e,") != std::string::npos);
        }
        // a question on the reopened page still latches and takes the hold back; No lets it go
        P::QuestionSeen();
        P::PagesSeen(2, P::kSystemPageCategory);
        Update();
        CHECK(P::TitleHoldOn());
        CHECK(HoldCount() == 1);
        P::QuestionSeen();
        P::AnswerSeen(P::Answer::kNo);
        P::PagesSeen(2, P::kSystemPageCategory);
        Update();
        CHECK_FALSE(P::TitleHoldOn());
        P::PagesSeen(2, P::kSystemPageCategory);
        Update();
        CHECK(HoldCount() == 0);
        g_kind = P::MenuKind::kNone;
        Update();
        CHECK_FALSE(P::TitleHoldTaken());
        Pass(450);
    }
}

TEST_CASE("title hold: the title seen while the menu was gone: the next menu on System is not spent") {
    Pass(1100);
    const Session session = Fresh();
    ClearLines();
    SaveThenReopen(false, true, true);   // (a new menu, the player's: it holds the world)
    CHECK(LinesWith("reopened the menu (no trip") == 0);
    CHECK_FALSE(P::TitleHoldOn());              // (the release first)
    CHECK(HoldCount() == 0);
    P::PagesSeen(2, P::kSystemPageCategory);
    Update();
    CHECK(P::TitleHoldOn());                    // (the page latch one update later, world ran yes)
    CHECK(HoldCount() == 1);
}

// ---- review-0144-jq: an A on Title Screen inside the No's close fade, the fading window's focus still on Cancel ----
TEST_CASE("title hold: No, a B in the fade stays spent, an A read as Cancel asks a fresh question: held, its yes kept") {
    Pass(1100);
    const Session session = Fresh();
    AddOtherHold();
    UpToTheQuestion();
    P::QuestionSeen();
    P::AnswerSeen(P::Answer::kNo);              // (Cancel, its button by A)
    P::PagesSeen(2, P::kSystemPageCategory);
    Update();
    REQUIRE_FALSE(P::TitleHoldOn());
    for (int i = 0; i < 3; ++i) {
        P::QuestionSeen();
        P::PagesSeen(2, P::kSystemPageCategory);
        Update();
    }
    P::QuestionSeen();
    P::AnswerSeen(P::Answer::kNo, false);       // (a second B in the fade: no question opens, still spent)
    P::PagesSeen(2, P::kSystemPageCategory);
    Update();
    CHECK_FALSE(P::TitleHoldOn());
    CHECK(HoldCount() == 0);
    ClearLines();
    P::QuestionSeen();
    P::AnswerSeen(P::Answer::kNo);              // (A on Title Screen: the fading window's focus says Cancel)
    P::PagesSeen(2, P::kSystemPageCategory);
    Update();
    CHECK(P::TitleHoldOn());
    CHECK(HoldCount() == 1);
    CHECK(P::TitleHoldPending());               // (the reopened question's answer waits: a fresh 8 s from now)
    for (int i = 0; i < 5; ++i) {               // (before: 'answered No' in the next update, the question unheld)
        P::QuestionSeen();
        P::PagesSeen(2, P::kSystemPageCategory);
        Update();
        CHECK(P::TitleHoldOn());
    }
    CHECK(LinesWith("answered No") == 0);
    P::QuestionSeen();
    P::AnswerSeen(P::Answer::kYes);             // (the reopened question's yes)
    P::PagesSeen(2, P::kSystemPageCategory);
    Update();
    CHECK(LinesWith("answered yes (its yes button)") == 1);
    P::PagesSeen(3, P::kSystemPageCategory);
    Update();
    g_kind = P::MenuKind::kNone;
    Update();
    Pass(1100);
    Update();
    CHECK(P::TitleHoldTaken());                 // (held for the trip)
    CHECK(HoldCount() == 1);
    g_title_up = true;
    Update();
    g_title_up = false;
    CHECK_FALSE(P::TitleHoldTaken());           // (given back once, the title up)
    CHECK(HoldCount() == 0);
}

// ---- review-0144-jq: the menu back (a Save's yes, or a plain close), then System -> Title Screen -> yes on it ----
TEST_CASE("title hold: the reopened menu's page spent, its Title Screen question still latches and holds the yes") {
    for (const bool question : {false, true}) {   // (false: a plain close + reopen, as the Save's unseen question)
        Pass(1100);
        const Session session = Fresh();
        ClearLines();
        SaveThenReopen(question, false);
        REQUIRE_FALSE(P::TitleHoldOn());
        REQUIRE(HoldCount() == 0);
        ClearLines();
        P::PagesSeen(2, P::kSystemPageCategory);
        Update();
        CHECK_FALSE(P::TitleHoldOn());          // (the page spent)
        P::QuestionSeen();
        P::PagesSeen(2, P::kSystemPageCategory);
        Update();
        CHECK(P::TitleHoldOn());                // (the question's own latch takes the hold)
        CHECK(HoldCount() == 1);
        CHECK(P::TitleHoldPending());
        P::QuestionSeen();
        P::AnswerSeen(P::Answer::kYes);
        P::PagesSeen(2, P::kSystemPageCategory);
        Update();
        CHECK(LinesWith("answered yes (its yes button)") == 1);
        P::PagesSeen(3, P::kSystemPageCategory);
        Update();
        g_kind = P::MenuKind::kNone;
        Update();
        Pass(1100);
        Update();
        CHECK(P::TitleHoldTaken());             // (held for the trip)
        CHECK(HoldCount() == 1);
        g_title_up = true;
        Update();
        g_title_up = false;
        CHECK_FALSE(P::TitleHoldTaken());
        CHECK(HoldCount() == 0);
    }
}

// ---- fix-title-save-and-fade-0144 item 1 (reports/rca-title-save-yes-world-stopped-2-0144.md) ----
namespace {
// The real Save (keep-ip35-title g-game-out-B): the menu's hold let go on another page, the System page latches and takes
// it back, A on Save: the game closes the menu (pages state 3) for its save screen, then reopens it on System holding
// NOTHING. `way`: 0 kind none shorter than the tail (Save #1, line 271), 1 longer (Save #2, 1381-1394), 2 kind never
// none (pages 3 -> 0 -> 1 -> 2 under the latch).
void RealSave(int way) {
    AddOtherHold();                             // (the fake's world never runs: its picture not faked)
    g_notify_restores = false;
    g_kind = P::MenuKind::kMenu;
    P::PagesSeen(2, 1);
    Update();
    P::PagesSeen(2, P::kSystemPageCategory);
    Update();
    REQUIRE(P::TitleHoldOn());
    REQUIRE(HoldCount() == 1);
    REQUIRE(P::MenuLetGo());
    ClearLines();
    P::PagesSeen(3, P::kSystemPageCategory);    // (A on Save: the game closes the menu)
    Update();
    if (way != 2) {
        g_kind = P::MenuKind::kNone;
        Update();
        if (way == 1) {
            Pass(1100);
            Update();
            REQUIRE_FALSE(P::TitleHoldOn());    // ('the menu gone': our take given back)
            REQUIRE(HoldCount() == 0);
        } else {
            REQUIRE(P::TitleHoldOn());          // (inside the tail)
        }
        g_kind = P::MenuKind::kMenu;            // (the game reopens it, holding nothing)
        Update();
    }
    Pass(1);
    P::PagesSeen(0, P::kSystemPageCategory);
    Update();
    P::PagesSeen(1, P::kSystemPageCategory);
    Update();
    P::PagesSeen(2, P::kSystemPageCategory);
    Update();
}
}  // namespace

TEST_CASE("title hold: the game's reopen after a Save, short none, long none or none at all: the same menu, the world free") {
    for (const int way : {0, 1, 2}) {
        CAPTURE(way);
        Pass(1100);
        const Session session = Fresh();
        RealSave(way);
        CHECK(LinesWith("the + menu back within 20 s") == 1);
        CHECK_FALSE(P::TitleHoldOn());
        CHECK(HoldCount() == 0);                // (our take given back; the game holds nothing)
        CHECK_FALSE(P::TitleHoldTaken());
        CHECK(P::MenuLetGo());                  // (before: way 1 false: WorldRuns false, the picture dead)
        CHECK(P::TitleAnswerLine(0).find("keys let go 0xb584333e,") != std::string::npos);
        for (int i = 0; i < 8; ++i) {
            P::PagesSeen(2, P::kSystemPageCategory);
            Update();
            CHECK_FALSE(P::TitleHoldOn());      // (before: way 0 latched under the whole reopened menu)
            CHECK(HoldCount() == 0);
            CHECK(P::MenuLetGo());
        }
        CHECK(LinesWith("title hold on") == 0);
        CHECK(LinesWith("the + menu back within 20 s") == 1);
        // Title Screen on the reopened page: the question latches, takes the hold back, the yes waits and is held
        P::QuestionSeen();
        P::PagesSeen(2, P::kSystemPageCategory);
        Update();
        CHECK(P::TitleHoldOn());
        CHECK(HoldCount() == 1);                // (before: way 1 'holds to take none', the trip unheld)
        CHECK(LinesWith("holds to take 0xb584333e") == 1);
        CHECK(P::TitleHoldPending());
        P::QuestionSeen();
        P::AnswerSeen(P::Answer::kYes);
        P::PagesSeen(2, P::kSystemPageCategory);
        Update();
        CHECK(LinesWith("answered yes (its yes button)") == 1);
        P::PagesSeen(3, P::kSystemPageCategory);
        Update();
        g_kind = P::MenuKind::kNone;
        Update();
        Pass(1100);
        Update();
        CHECK(P::TitleHoldTaken());             // (held for the trip)
        CHECK(HoldCount() == 1);
        g_title_up = true;
        Update();
        g_title_up = false;
        CHECK_FALSE(P::TitleHoldTaken());       // (given back once, the title up)
        CHECK(HoldCount() == 0);
    }
}

// ---- fix-title-save-and-fade-0144 item 2: Cancel, then A on Title Screen inside the close fade (keep-ip35-title
// jq-fade-game-out-B 195-197: the A kept as 'hold_pending' and never given nor counted: no question, the press lost) ----
TEST_CASE("title hold: No, then an A in the close fade goes to the game, the question it opens latches and its yes waits") {
    Pass(1100);
    const Session session = Fresh();
    AddOtherHold();
    UpToTheQuestion();
    CHECK(P::TitleHoldPending());               // (the live question under the latch: the yes waits)
    P::QuestionSeen();
    P::AnswerSeen(P::Answer::kNo);              // (Cancel)
    P::PagesSeen(2, P::kSystemPageCategory);
    Update();
    REQUIRE_FALSE(P::TitleHoldOn());
    ClearLines();
    for (int i = 0; i < 3; ++i) {               // (the fade: the spent question still updating)
        P::QuestionSeen();
        P::PagesSeen(2, P::kSystemPageCategory);
        Update();
        CHECK_FALSE(P::TitleHoldOn());
        CHECK_FALSE(P::TitleHoldPending());     // (before: true: the pad block kept the A before AnswerSeen counted it)
    }
    P::QuestionSeen();
    P::AnswerSeen(P::Answer::kNo);              // (the A given to the game: the fading window's focus says Cancel)
    CHECK(P::TitleHoldPending());               // (counted: the question no longer spent, its next A waits)
    P::PagesSeen(2, P::kSystemPageCategory);
    Update();
    CHECK(P::TitleHoldOn());                    // (re-asked: the question the A opened is held)
    CHECK(HoldCount() == 1);
    CHECK(P::TitleHoldPending());
    CHECK(LinesWith("System's question under the + menu") == 1);
    P::QuestionSeen();
    P::AnswerSeen(P::Answer::kYes);
    P::PagesSeen(2, P::kSystemPageCategory);
    Update();
    CHECK(LinesWith("answered yes (its yes button)") == 1);
    CHECK(LinesWith("answered No") == 0);
    Pass(450);
}

TEST_CASE("title hold: after No, the fade over, a new question waits before its first latch update") {
    Pass(1100);
    const Session session = Fresh();
    AddOtherHold();
    UpToTheQuestion();
    P::QuestionSeen();
    P::AnswerSeen(P::Answer::kNo);
    P::PagesSeen(2, P::kSystemPageCategory);
    Update();
    REQUIRE_FALSE(P::TitleHoldOn());
    Pass(450);   // (the fade over)
    P::PagesSeen(2, P::kSystemPageCategory);
    Update();
    CHECK_FALSE(P::TitleHoldPending());         // (no question, the page spent, the latch off: an A goes)
    P::QuestionSeen();                          // (a new question: its first update, before ours)
    CHECK(P::TitleHoldPending());               // (an A on it waits: never an unheld yes)
    P::PagesSeen(2, P::kSystemPageCategory);
    Update();
    CHECK(P::TitleHoldOn());
    CHECK(HoldCount() == 1);
    Pass(450);
}

// ---- review-0144-js: the close fade's flicker (keep-ip34-title g 24655: kind none ~266 ms after pages state 3, the +
// menu read again, then none for good) is the closing menu, never the game's reopen ----
TEST_CASE("title hold: a yes, the close fade reads no menu then the menu again: still latched, held for the trip") {
    Pass(1100);
    const Session session = Fresh();
    AddOtherHold();
    UpToTheQuestion();
    ClearLines();                               // (an earlier test's 'answered yes' lines in this process)
    P::QuestionSeen();
    P::AnswerSeen(P::Answer::kYes);
    Update();
    REQUIRE(LinesWith("answered yes (its yes button)") == 1);
    REQUIRE(HoldCount() == 1);
    P::PagesSeen(3, P::kSystemPageCategory);    // (the game closes the menu for the title)
    Update();
    g_kind = P::MenuKind::kNone;                // (the flicker: none for one read ...)
    Update();
    g_kind = P::MenuKind::kMenu;                // (... the closing + menu again, its pages still closing)
    P::PagesSeen(3, P::kSystemPageCategory);
    Update();
    CHECK(LinesWith("the + menu back within 20 s") == 0);
    CHECK(P::TitleHoldOn());
    CHECK(HoldCount() == 1);
    P::PagesSeen(3, P::kSystemPageCategory);
    Update();
    g_kind = P::MenuKind::kNone;                // (the menu gone for good)
    Update();
    Pass(1100);
    Update();
    CHECK(LinesWith("the + menu back within 20 s") == 0);
    CHECK(P::TitleHoldTaken());                 // (held for the trip)
    CHECK(HoldCount() == 1);
    g_title_up = true;
    Update();
    g_title_up = false;
    CHECK_FALSE(P::TitleHoldTaken());
    CHECK(HoldCount() == 0);
}

TEST_CASE("title hold: a Save whose close fade flickers, then the game's reopen: one reopen, the world free") {
    Pass(1100);
    const Session session = Fresh();
    AddOtherHold();                             // (as SaveThenReopen: an event's hold too)
    g_notify_restores = false;
    g_kind = P::MenuKind::kMenu;
    P::PagesSeen(2, 1);
    Update();
    P::PagesSeen(2, P::kSystemPageCategory);
    Update();
    REQUIRE(P::TitleHoldOn());
    REQUIRE(HoldCount() == 1);
    P::PagesSeen(3, P::kSystemPageCategory);    // (the game closes the menu for its save screen)
    Update();
    g_kind = P::MenuKind::kNone;
    Update();
    g_kind = P::MenuKind::kMenu;                // (the flicker, pages still closing)
    P::PagesSeen(3, P::kSystemPageCategory);
    Update();
    CHECK(LinesWith("the + menu back within 20 s") == 0);
    g_kind = P::MenuKind::kNone;
    Update();
    Pass(1100);   // (the save screen: the menu gone)
    Update();
    CHECK_FALSE(P::TitleHoldOn());
    g_kind = P::MenuKind::kMenu;                // (the game's reopen, holding nothing)
    P::PagesSeen(0, P::kSystemPageCategory);
    Update();
    P::PagesSeen(2, P::kSystemPageCategory);
    Update();
    CHECK(LinesWith("the + menu back within 20 s") == 1);
    CHECK_FALSE(P::TitleHoldOn());
    CHECK(HoldCount() == 0);
    CHECK(P::MenuLetGo());
}

// ---- fix-title-save-yes-world-stopped-3-0144 (reports/rca-title-save-yes-world-stopped-4-0144.md; keep-ip38-title
// save-game-out-B 25025-25665): the Save's real order: pages 3, kind none < 1 s, the close fade's kMenu AFTER the pages
// went quiet (25169), the save screen's long none, then the game's reopen: pages 0 -> 1 -> 2 ----
namespace {
void Kind(P::MenuKind k) { g_kind = k; }
// From an open menu on System: A on Save. `rise_first`: kind back one update before the pages open (stale pages 3).
void LoggedSaveFromSystem(bool rise_first, bool open_between = false) {
    const int before = LinesWith("the + menu back within 20 s");
    P::PagesSeen(3, P::kSystemPageCategory);    // (A on Save: the game closes the menu)
    Update();
    Kind(P::MenuKind::kNone);
    Update();
    Pass(450);   // (the pages quiet: kQuestionUs past)
    Kind(P::MenuKind::kMenu);                   // (the close fade's kMenu, pages stale)
    Update();
    Update();
    CHECK(LinesWith("the + menu back within 20 s") == before);
    Kind(P::MenuKind::kNone);                   // (the save screen)
    Update();
    Pass(1100);
    Update();
    Update();
    CHECK(LinesWith("the + menu back within 20 s") == before);
    Kind(P::MenuKind::kMenu);                   // (the game's reopen, holding nothing)
    if (rise_first) {
        Update();
        CHECK(LinesWith("the + menu back within 20 s") == before);
    }
    if (open_between) {   // (the pages' worker-thread updates 0 -> 1 -> 2 all between two module reads)
        P::PagesSeen(0, P::kSystemPageCategory);
        P::PagesSeen(1, P::kSystemPageCategory);
        P::PagesSeen(2, P::kSystemPageCategory);
        Update();
        return;
    }
    P::PagesSeen(0, P::kSystemPageCategory);
    Update();
    P::PagesSeen(1, P::kSystemPageCategory);
    Update();
    P::PagesSeen(2, P::kSystemPageCategory);
    Update();
}
void UpToSystemLatched() {
    AddOtherHold();                             // (an event's hold too: the fake's world never runs, its picture not faked)
    g_notify_restores = false;
    Kind(P::MenuKind::kMenu);
    P::PagesSeen(2, 1);
    Update();
    P::PagesSeen(2, P::kSystemPageCategory);
    Update();
    REQUIRE(P::TitleHoldOn());
    REQUIRE(HoldCount() == 1);                  // (14 + 16 in the log: the fake's one menu key)
}
}  // namespace

TEST_CASE("title hold: a Save: the fade's kMenu after the pages went quiet, the save screen's long none, the pages reopen") {
    for (const bool rise_first : {false, true}) {
        CAPTURE(rise_first);
        Pass(1100);
        const Session session = Fresh();
        UpToSystemLatched();
        ClearLines();
        LoggedSaveFromSystem(rise_first);
        CHECK(LinesWith("the + menu back within 20 s") == 1);
        CHECK_FALSE(P::TitleHoldOn());
        CHECK(HoldCount() == 0);
        CHECK_FALSE(P::TitleHoldTaken());
        CHECK(P::MenuLetGo());                  // (before: false: WorldRuns false, the dark capture)
        CHECK(P::TitleAnswerLine(0).find("keys let go 0xb584333e,") != std::string::npos);
        for (int i = 0; i < 8; ++i) {
            P::PagesSeen(2, P::kSystemPageCategory);
            Update();
            CHECK_FALSE(P::TitleHoldOn());
            CHECK(HoldCount() == 0);
            CHECK(P::MenuLetGo());
        }
        CHECK(LinesWith("title hold on") == 0);
        CHECK(LinesWith("the + menu back within 20 s") == 1);
        // the save 2 order: the page spent (no latch), Save again, the same fade and save screen: the pages reopen
        LoggedSaveFromSystem(false);
        CHECK(LinesWith("the + menu back within 20 s") == 2);
        CHECK(P::MenuLetGo());                  // (before: false after the second save)
        CHECK(HoldCount() == 0);
        CHECK(LinesWith("title hold on") == 0);
        // Title Screen on the reopened page: the question latches, takes the hold back, the yes held to the title
        P::QuestionSeen();
        P::PagesSeen(2, P::kSystemPageCategory);
        Update();
        CHECK(P::TitleHoldOn());
        CHECK(HoldCount() == 1);
        CHECK(LinesWith("holds to take 0xb584333e") == 1);
        P::QuestionSeen();
        P::AnswerSeen(P::Answer::kYes);
        P::PagesSeen(2, P::kSystemPageCategory);
        Update();
        CHECK(LinesWith("answered yes (its yes button)") == 1);
        P::PagesSeen(3, P::kSystemPageCategory);
        Update();
        Kind(P::MenuKind::kNone);
        Update();
        Pass(1100);
        Update();
        CHECK(P::TitleHoldTaken());             // (held for the trip)
        CHECK(HoldCount() == 1);
        g_title_up = true;
        Update();
        g_title_up = false;
        CHECK_FALSE(P::TitleHoldTaken());
        CHECK(HoldCount() == 0);
    }
}

TEST_CASE("title hold: a Save whose reopen's pages 0 -> 2 land between two module reads: still the reopen, the world free") {
    Pass(1100);
    const Session session = Fresh();
    UpToSystemLatched();
    ClearLines();
    LoggedSaveFromSystem(false, true);
    CHECK(LinesWith("the + menu back within 20 s") == 1);
    CHECK_FALSE(P::TitleHoldOn());
    CHECK(HoldCount() == 0);
    CHECK(P::MenuLetGo());
    for (int i = 0; i < 4; ++i) {
        P::PagesSeen(2, P::kSystemPageCategory);
        Update();
        CHECK(P::MenuLetGo());
        CHECK(HoldCount() == 0);
    }
    CHECK(LinesWith("the + menu back within 20 s") == 1);
}

TEST_CASE("title hold: a Title Screen yes whose close fade reads the + menu after the pages went quiet: no reopen, held to the title") {
    Pass(1100);
    const Session session = Fresh();
    AddOtherHold();
    UpToTheQuestion();
    ClearLines();
    P::QuestionSeen();
    P::AnswerSeen(P::Answer::kYes);
    Update();
    REQUIRE(LinesWith("answered yes (its yes button)") == 1);
    P::PagesSeen(3, P::kSystemPageCategory);
    Update();
    Kind(P::MenuKind::kNone);
    Update();
    Pass(450);
    Kind(P::MenuKind::kMenu);                   // (the late flicker: pages stale)
    Update();
    Update();
    CHECK(LinesWith("the + menu back within 20 s") == 0);
    CHECK(P::TitleHoldOn());                    // (before: latch off, our take given back mid-trip)
    CHECK(HoldCount() == 1);
    Kind(P::MenuKind::kNone);
    Update();
    Pass(1100);
    Update();
    CHECK(LinesWith("the + menu back within 20 s") == 0);
    CHECK(P::TitleHoldTaken());
    CHECK(HoldCount() == 1);
    g_title_up = true;
    Update();
    g_title_up = false;
    CHECK_FALSE(P::TitleHoldTaken());
    CHECK(HoldCount() == 0);
}

TEST_CASE("title hold: a player's B close, then a new + within 20 s the game holds: its hold released first, one reopen") {
    for (const bool rise_first : {false, true}) {
        CAPTURE(rise_first);
        Pass(1100);
        const Session session = Fresh();
        AddOtherHold();
        g_notify_restores = false;
        Kind(P::MenuKind::kMenu);
        P::PagesSeen(2, 1);
        Update();
        REQUIRE(HoldCount() == 0);              // (the menu's hold let go)
        REQUIRE(P::MenuLetGo());
        REQUIRE_FALSE(P::TitleHoldOn());
        ClearLines();
        P::PagesSeen(3, 1);                     // (B: the menu closes; the game's release finds 0)
        Update();
        Kind(P::MenuKind::kNone);
        Update();
        Pass(1100);
        Update();
        SetHoldCount(1);                        // (a new +: the game takes its hold)
        Kind(P::MenuKind::kMenu);
        if (rise_first) {
            Update();
            CHECK(HoldCount() == 0);            // (released at once, the menu's own way)
            CHECK(P::MenuLetGo());
        }
        P::PagesSeen(0, 1);
        Update();
        CHECK(HoldCount() == 0);                // (released once: the release came before any 'let go')
        CHECK(P::MenuLetGo());
        CHECK(LinesWith("the + menu back within 20 s") == 1);
        P::PagesSeen(1, 1);
        Update();
        P::PagesSeen(2, 1);
        Update();
        CHECK(HoldCount() == 0);
        CHECK(P::MenuLetGo());
        CHECK(LinesWith("title hold on") == 0);
    }
}

TEST_CASE("title hold: TripOver after a Save's close: the stamp gone, the next + is a new menu") {
    Pass(1100);
    const Session session = Fresh();
    UpToSystemLatched();
    ClearLines();
    P::PagesSeen(3, P::kSystemPageCategory);
    Update();
    Kind(P::MenuKind::kNone);
    Update();
    Pass(1100);
    Update();
    P::TripOver(nullptr);                       // (a load)
    Update();
    Kind(P::MenuKind::kMenu);
    P::PagesSeen(0, P::kSystemPageCategory);
    Update();
    P::PagesSeen(1, P::kSystemPageCategory);
    Update();
    P::PagesSeen(2, P::kSystemPageCategory);
    Update();
    CHECK(LinesWith("the + menu back within 20 s") == 0);
}

// ---- fix-join-inside-black-0152 (reports/fix-join-inside-black-0152.md) ----
// One open - menu, two sessions: hosting lets the menu's open hold go, Stop hosting ends the session with the menu still
// open, a join from the same menu goes to the title. The game takes that hold once, at the menu's open: nobody put it
// back, so Title Screen was answered into a running world and the title never came.
namespace {
// The + / - menu open in a session, its own open hold let go (another hold keeps the fake's picture out of it).
void OpenMenuLetGo() {
    {
        const std::lock_guard lock(g_mem_mutex);
        Put32(kHoldAt + P::kHoldKey, P::kMenuOpenHold);
    }
    AddOtherHold();
    g_notify_restores = false;
    g_kind = P::MenuKind::kMenu;
    g_strip = 2;
    P::PagesSeen(2, 1);
    Update();
    REQUIRE(HoldCount() == 0);
}
}  // namespace

TEST_CASE("join inside: the session over in the open menu: its hold is back, the next join's title drive is held") {
    Pass(1100);
    const Session session = Fresh();
    OpenMenuLetGo();
    CoopPauseWorldMode::TestSet(false);         // (Stop hosting, the menu open)
    Update();
    CHECK(HoldCount() == 1);                    // (before the fix 0: the world ran under solo's menu)
    CoopPauseWorldMode::TestSet(true);          // (the join, in the same menu)
    g_drive_phase = 1;
    Update();
    P::PagesSeen(2, P::kSystemPageCategory);
    Update();
    CHECK(P::TitleHoldOn());
    CHECK(HoldCount() == 1);
    CHECK(P::TitleAnswerLine(2).find("held 0xba597383") != std::string::npos);   // (the log's line 13831: 'held none')
}

TEST_CASE("join inside: a join that lets the hold go once more before the drive starts: the System page takes it back") {
    Pass(1100);
    const Session session = Fresh();
    OpenMenuLetGo();
    for (int round = 0; round < 2; ++round) {   // (host, stop, join, leave, join ... all in one menu)
        CoopPauseWorldMode::TestSet(false);
        Update();
        CHECK(HoldCount() == 1);
        CoopPauseWorldMode::TestSet(true);
        Update();
        CHECK(HoldCount() == 0);                // (the world runs under the session's menu again)
    }
    g_drive_phase = 1;
    P::PagesSeen(2, P::kSystemPageCategory);
    Update();
    CHECK(P::TitleHoldOn());
    CHECK(HoldCount() == 1);
}

TEST_CASE("join inside: the hold put back is the menu's own after a second, given back if the menu was closing") {
    {
        Pass(1100);
        const Session session = Fresh();
        OpenMenuLetGo();
        CoopPauseWorldMode::TestSet(false);
        Update();
        REQUIRE(HoldCount() == 1);
        Pass(1050);
        Update();                               // (still open: the game's close lets it go, as in solo)
        CHECK_FALSE(P::TitleHoldTaken());
        g_kind = P::MenuKind::kNone, g_strip = 3;
        Pass(1100);
        const long calls = g_calls.load();
        for (int i = 0; i < 3; ++i) Update();
        CHECK(HoldCount() == 1);                // (not ours to let go: a Save keeps the game's pause past its close)
        CHECK(g_calls.load() == calls);
    }
    {
        Pass(1100);
        const Session session = Fresh();
        OpenMenuLetGo();
        CoopPauseWorldMode::TestSet(false);
        Update();
        REQUIRE(HoldCount() == 1);
        g_kind = P::MenuKind::kNone, g_strip = 3;   // (it was going down already: nobody else lets it go)
        Pass(1100);
        for (int i = 0; i < 3; ++i) Update();
        CHECK(HoldCount() == 0);
    }
    {
        Pass(1100);
        const Session session = Fresh();
        OpenMenuLetGo();
        g_strip = 3;                            // (the session ends on a closing menu: nothing taken)
        CoopPauseWorldMode::TestSet(false);
        Update();
        CHECK(HoldCount() == 0);
    }
}

TEST_CASE("join inside: the session lost after Title Screen was answered: held until the title is made") {
    Pass(1100);
    const Session session = Fresh();
    AddOtherHold();
    UpToTheQuestion();
    P::QuestionSeen();
    P::AnswerSeen(P::Answer::kYes);
    Update();
    CoopPauseWorldMode::TestSet(false);         // (the host is gone while the game leaves for the title)
    Update();
    CHECK(HoldCount() == 1);                    // (before the fix 0: the world ran again under the answered question)
    g_kind = P::MenuKind::kNone;
    Pass(1100);
    Update();
    CHECK(HoldCount() == 1);
    P::TripOver(nullptr);
    CHECK(HoldCount() == 0);
}

TEST_CASE("join inside: System's page with no hold at all and none known let go: the open menu's own is taken") {
    Pass(1100);
    const Session session = Fresh();
    {
        const std::lock_guard lock(g_mem_mutex);
        Put32(kHoldAt + P::kHoldKey, P::kMenuOpenHold);
    }
    SetHoldCount(0);
    g_notify_restores = false;
    g_drive_phase = 1;
    g_kind = P::MenuKind::kMenu;
    g_strip = 2;
    P::PagesSeen(2, P::kSystemPageCategory);
    Update();
    CHECK(P::TitleHoldOn());
    CHECK(HoldCount() == 1);
    CHECK(P::TitleHoldPending());               // (held just now: the answer waits for the floor)
}
