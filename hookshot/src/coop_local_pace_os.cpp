// SPDX-License-Identifier: GPL-3.0-or-later
// The local pace's OS side (coop_local_pace.h, design-unfocus-436): the block the games of this PC share, this game's
// slot in it, the frame count, this game's own cap, the hold (phase 2: HosCoopApi.frame_cap, patch 0071) and the log
// lines. Window() is the same on every system; the OS is in seven small calls below with a Windows and a POSIX body
// (phase 4): MyPid, NowMs, Block, CasPid, Running, InFront, Minimized.
#include "coop_local_pace.h"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <optional>
#include <string>

#include "common/logging.h"
#include "hos_coop_api.h"
#include "coop_longshot_settings.h"

#ifdef _WIN32
#include <windows.h>

#include "coop_window_brand.h"
#else
#include <cerrno>
#include <csignal>
#include <cstring>
#include <ctime>
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace CoopLocalPace {

namespace {

std::atomic<const HosCoopApi*> g_api{nullptr};

// The game hands frame_cap (patch 0071): the form of coop_longshot_settings.cpp Available().
bool CapAvailable() {
    const HosCoopApi* api = g_api.load();
    return api != nullptr && api->size >= offsetof(HosCoopApi, frame_cap) + sizeof(api->frame_cap) &&
           api->frame_cap != nullptr;
}

// One slot as it sits in the shared block: plain aligned 32/64-bit fields (x64 and arm64 read and write them whole);
// the pid is claimed by a compare-exchange (CasPid). Never reordered or grown: every game of the PC reads the same
// layout ("-v1"), on Windows and on Linux alike.
struct Slot {   // (8-aligned by its int64)
    volatile std::int32_t pid;
    volatile std::int32_t fps_x10;
    volatile std::int32_t own_cap;
    volatile std::int32_t in_play;
    volatile std::int32_t front;
    volatile std::int32_t spare;
    volatile std::int64_t beat_ms;
};
static_assert(sizeof(Slot) == 32, "the shared block's layout is fixed (squadala-local-pace-v1)");

Sample Read(const Slot& s) {
    Sample out;
    out.pid = static_cast<std::uint32_t>(s.pid);
    out.fps_x10 = static_cast<std::uint32_t>(s.fps_x10);
    out.own_cap = s.own_cap;
    out.in_play = static_cast<std::uint32_t>(s.in_play);
    out.front = static_cast<std::uint32_t>(s.front);
    out.beat_ms = static_cast<std::uint64_t>(s.beat_ms);
    return out;
}

// The leaf of a process image path, lower case ("C:\...\longshot.exe" -> "longshot.exe", "/.../longshot" ->
// "longshot").
template <class Char>
std::basic_string<Char> Leaf(const Char* path, std::size_t n) {
    std::size_t start = 0;
    for (std::size_t i = 0; i < n; ++i) {
        if (path[i] == Char('\\') || path[i] == Char('/')) start = i + 1;
    }
    std::basic_string<Char> out(path + start, path + n);
    for (Char& c : out) c = static_cast<Char>(c >= Char('A') && c <= Char('Z') ? c - Char('A') + Char('a') : c);
    return out;
}

#ifdef _WIN32
constexpr wchar_t kBlockName[] = L"Local\\squadala-local-pace-v1";

std::uint32_t MyPid() {
    return GetCurrentProcessId();
}

// One clock every process of the PC shares (never a per-process clock).
std::uint64_t NowMs() {
    return GetTickCount64();
}

// The block, made by the first game of the PC and opened by the others (CreateFileMappingW does both). nullptr: it
// cannot be made (logged once): this game counts as alone, as before.
Slot* Block() {
    static Slot* block = [] () -> Slot* {
        HANDLE h = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0,
                                      static_cast<DWORD>(sizeof(Slot) * kSlots), kBlockName);
        if (h == nullptr) {
            LOG_WARNING(Core, "coop: local pace: the block the games of this PC share cannot be made (error {}): this "
                              "game counts as alone", GetLastError());
            return nullptr;
        }
        void* view = MapViewOfFile(h, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(Slot) * kSlots);
        if (view == nullptr) {
            LOG_WARNING(Core, "coop: local pace: the shared block cannot be mapped (error {}): this game counts as alone",
                        GetLastError());
            CloseHandle(h);
            return nullptr;
        }
        return static_cast<Slot*>(view);   // (the handle stays open for the process's life: the block lives while one does)
    }();
    return block;
}

bool CasPid(Slot& s, std::uint32_t expected, std::uint32_t mine) {
    static_assert(sizeof(LONG) == sizeof(std::int32_t));
    return InterlockedCompareExchange(reinterpret_cast<volatile LONG*>(&s.pid), static_cast<LONG>(mine),
                                      static_cast<LONG>(expected)) == static_cast<LONG>(expected);
}

const std::wstring& OurLeaf() {
    static const std::wstring leaf = [] {
        wchar_t path[MAX_PATH] = {};
        const DWORD n = GetModuleFileNameW(nullptr, path, MAX_PATH);
        return Leaf(path, n);
    }();
    return leaf;
}

// Another game's process still runs (a slot with a stale heartbeat only, once a window): it exists, has not exited and
// runs our image (a reused pid of another program is not a game). Refused or gone: not running (the heartbeat alone
// decides, as in phase 1).
bool Running(std::uint32_t pid) {
    HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (h == nullptr) return false;
    DWORD code = 0;
    bool alive = GetExitCodeProcess(h, &code) && code == STILL_ACTIVE;
    if (alive) {
        wchar_t path[MAX_PATH] = {};
        DWORD n = MAX_PATH;
        alive = QueryFullProcessImageNameW(h, 0, path, &n) && Leaf(path, n) == OurLeaf();
    }
    CloseHandle(h);
    return alive;
}

// This process's game window (CoopWindowBrand's classes), kept while it lives.
struct Found {
    HWND hwnd = nullptr;
};
BOOL CALLBACK Each(HWND h, LPARAM l) {
    DWORD pid = 0;
    GetWindowThreadProcessId(h, &pid);
    if (pid != GetCurrentProcessId()) return TRUE;
    char cls[64] = {};
    GetClassNameA(h, cls, sizeof cls);
    if (!CoopWindowBrand::IsGameWindowClass(cls)) return TRUE;
    reinterpret_cast<Found*>(l)->hwnd = h;
    return FALSE;
}
HWND GameWindow() {
    static HWND window = nullptr;
    if (window == nullptr || !IsWindow(window)) {
        Found f;
        EnumWindows(Each, reinterpret_cast<LPARAM>(&f));
        window = f.hwnd;
    }
    return window;
}

// Sample.front: 1 this game's window is in front, 0 behind.
std::uint32_t InFront() {
    DWORD pid = 0;
    const HWND front = GetForegroundWindow();
    return front != nullptr && (GetWindowThreadProcessId(front, &pid), pid) == GetCurrentProcessId() ? 1 : 0;
}

bool Minimized() {
    const HWND window = GameWindow();
    return window != nullptr && IsIconic(window);
}
#else
constexpr char kBlockName[] = "/squadala-local-pace-v1";

std::uint32_t MyPid() {
    return static_cast<std::uint32_t>(getpid());
}

// CLOCK_MONOTONIC: one clock for every process of the PC (never a per-process clock).
std::uint64_t NowMs() {
    timespec ts{};
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return static_cast<std::uint64_t>(ts.tv_sec) * 1000 + static_cast<std::uint64_t>(ts.tv_nsec) / 1000000;
}

// The block in POSIX shared memory (/dev/shm), made by the first game and opened by the others. It outlives the games
// until a reboot: a block left over holds only stale slots whose processes are gone, which are claimable, so it is
// harmless. nullptr: it cannot be made (logged once): this game counts as alone, as before.
Slot* Block() {
    static Slot* block = [] () -> Slot* {
        const int fd = shm_open(kBlockName, O_CREAT | O_RDWR, 0600);
        if (fd < 0) {
            LOG_WARNING(Core, "coop: local pace: the block the games of this PC share cannot be made (errno {}): this "
                              "game counts as alone", errno);
            return nullptr;
        }
        struct stat st{};
        if (fstat(fd, &st) != 0 || (st.st_size < static_cast<off_t>(sizeof(Slot) * kSlots) &&
                                    ftruncate(fd, static_cast<off_t>(sizeof(Slot) * kSlots)) != 0)) {
            LOG_WARNING(Core, "coop: local pace: the shared block cannot be sized (errno {}): this game counts as alone",
                        errno);
            close(fd);
            return nullptr;
        }
        void* view = mmap(nullptr, sizeof(Slot) * kSlots, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
        close(fd);   // (the mapping keeps the block)
        if (view == MAP_FAILED) {
            LOG_WARNING(Core, "coop: local pace: the shared block cannot be mapped (errno {}): this game counts as alone",
                        errno);
            return nullptr;
        }
        return static_cast<Slot*>(view);
    }();
    return block;
}

bool CasPid(Slot& s, std::uint32_t expected, std::uint32_t mine) {
    std::int32_t want = static_cast<std::int32_t>(expected);
    return __atomic_compare_exchange_n(const_cast<std::int32_t*>(&s.pid), &want, static_cast<std::int32_t>(mine), false,
                                       __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST);
}

// The leaf of /proc/<pid>/exe ("" when it cannot be read).
std::string ExeLeaf(const std::string& link) {
    char path[4096];
    const ssize_t n = readlink(link.c_str(), path, sizeof path);
    if (n <= 0) return {};
    return Leaf(path, static_cast<std::size_t>(n));
}
const std::string& OurLeaf() {
    static const std::string leaf = ExeLeaf("/proc/self/exe");
    return leaf;
}

// Another game's process still runs (a slot with a stale heartbeat only, once a window): it exists and runs our image
// (a reused pid of another program is not a game). Gone or not readable: not running (the heartbeat alone decides).
bool Running(std::uint32_t pid) {
    if (kill(static_cast<pid_t>(pid), 0) != 0 && errno != EPERM) return false;
    const std::string leaf = ExeLeaf("/proc/" + std::to_string(pid) + "/exe");
    return !leaf.empty() && leaf == OurLeaf();
}

// Sample.front: 2 unknown (no window-in-front question here; the log line leaves the window words out).
std::uint32_t InFront() {
    return 2;
}

bool Minimized() {
    return false;
}
#endif

// A slot as read now, with `running` asked for another game's stale slot.
Sample ReadLive(const Slot& s, std::uint64_t now, std::uint32_t my_pid, const Tuning& t) {
    Sample out = Read(s);
    if (out.pid != 0 && out.pid != my_pid && !Fresh(out, now, t)) out.running = Running(out.pid) ? 1 : 0;
    return out;
}

// The menu row's index, found once by key and checked at every read (rows come and go only with another Hookshot).
std::optional<int> FrameRateCapRow() {
    static int index = -1;
    if (index >= 0) {
        if (auto s = CoopLongshotSettings::At(index); s && s->key == "frame_rate_cap") return s->value;
    }
    index = -1;
    for (int i = 0; i < CoopLongshotSettings::kMaxRows; ++i) {
        auto s = CoopLongshotSettings::At(i);
        if (!s) break;
        if (s->key == "frame_rate_cap") {
            index = i;
            return s->value;
        }
    }
    return std::nullopt;
}

// This game's own cap, re-read each window (the Insert menu changes the row in play).
int ReadOwnCap() {
    static const char* env = std::getenv("HOS_FPS_MAX");
    if (env != nullptr) return OwnCap(env, nullptr);
    const std::optional<int> row = FrameRateCapRow();
    static bool said = false;
    if (!row && !said) {
        said = true;
        LOG_INFO(Core, "coop: local pace: this Hookshot does not hand the frame_rate_cap row: own cap taken as 60");
    }
    return row ? OwnCap(nullptr, &*row) : 60;
}

// LICHII_COOP_LOCAL_PACE=off (the kit's coop-options.ini line, made the env by coop_title.cpp ApplyKitOptions at
// start): read at each window, never cached, so no call order has to be proven.
bool Off() {
    const char* v = std::getenv("LICHII_COOP_LOCAL_PACE");
    if (v == nullptr) return false;
    std::string s(v);
    for (char& c : s) c = static_cast<char>(c >= 'A' && c <= 'Z' ? c - 'A' + 'a' : c);
    return s == "0" || s == "no" || s == "off" || s == "false";
}

std::atomic<std::uint32_t> g_frames{0};
std::atomic<bool> g_busy{false};

void Window(bool (*in_play)()) {
    static const Tuning tuning;
    static std::uint64_t window_start = 0;
    static int slot = -2;   // -2: not claimed yet, -1: no free slot (logged once)
    static LogClock clock;
    static Hold hold;
    static bool cap_checked = false;
    const std::uint64_t now = NowMs();
    if (window_start == 0) {
        window_start = now;
        g_frames.store(0);
        return;
    }
    if (now - window_start < tuning.window_ms) return;
    const std::uint32_t frames = g_frames.exchange(0);
    const std::uint64_t elapsed = now - window_start;
    window_start = now;
    Slot* block = Block();
    if (block == nullptr || slot == -1) return;
    const std::uint32_t pid = MyPid();
    if (slot == -2) {
        slot = Claim(
            kSlots, pid, now, [block, now, pid](int i) { return ReadLive(block[i], now, pid, tuning); },
            [block](int i, std::uint32_t expected, std::uint32_t mine) { return CasPid(block[i], expected, mine); },
            tuning);
        if (slot < 0) {
            LOG_INFO(Core, "coop: local pace: {} games already share this PC's block: this game is not counted", kSlots);
            return;
        }
    }
    Slot& mine = block[slot];
    if (static_cast<std::uint32_t>(mine.pid) != pid) {   // (taken over: we did not beat for alive_ms; claim again)
        slot = -2;
        return;
    }
    Sample me;
    me.pid = pid;
    me.fps_x10 = static_cast<std::uint32_t>((static_cast<std::uint64_t>(frames) * 10000 + elapsed / 2) / elapsed);
    me.own_cap = ReadOwnCap();
    me.in_play = in_play != nullptr && in_play() && !Minimized() ? 1 : 0;
    me.front = InFront();
    me.beat_ms = now;
    mine.fps_x10 = static_cast<std::int32_t>(me.fps_x10);
    mine.own_cap = me.own_cap;
    mine.in_play = static_cast<std::int32_t>(me.in_play);
    mine.front = static_cast<std::int32_t>(me.front);
    mine.beat_ms = static_cast<std::int64_t>(now);

    Sample all[kSlots];
    for (int i = 0; i < kSlots; ++i) all[i] = ReadLive(block[i], now, pid, tuning);
    const int others = Others(now, all, kSlots, pid, tuning);
    if (LineDue(clock, others + 1, now, tuning)) {
        LOG_INFO(Core, "{}", LogLine(now, all, kSlots, me, tuning));
    }
    if (!cap_checked) {
        cap_checked = true;
        if (!CapAvailable()) {
            LOG_INFO(Core, "coop: local pace: this game cannot be held to {} (its Hookshot has no frame cap call): it only "
                           "marks itself", tuning.common_cap);
        }
    }
    if (!CapAvailable()) return;
    const bool off = Off();
    const int n = NextCall(hold, CapFor(others, me.own_cap, off, tuning));
    if (n == -1) return;
    g_api.load()->frame_cap(n);
    LOG_INFO(Core, "{}", n != 0 ? HoldLine(n, me.own_cap) : BackLine(me.own_cap, others, off, tuning));
}

}  // namespace

void Init(const HosCoopApi* api) {
    g_api = api;
}

void Tick(bool frame_site, bool (*in_play)()) {
    if (frame_site) g_frames.fetch_add(1, std::memory_order_relaxed);
    // (the frame and the present sites can come on two threads: one of them does the window's work)
    if (g_busy.exchange(true, std::memory_order_acquire)) return;
    Window(in_play);
    g_busy.store(false, std::memory_order_release);
}

}  // namespace CoopLocalPace
