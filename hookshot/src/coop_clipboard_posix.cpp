// SPDX-License-Identifier: GPL-3.0-or-later
#include "coop_clipboard_posix.h"
#include "coop_child_env.h"

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <condition_variable>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <mutex>
#include <thread>
#include <utility>

#include <chrono>
#include <vector>

#include <dirent.h>
#include <dlfcn.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <spawn.h>
#include <sys/syscall.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

extern char** environ;

namespace CoopClipboard {
namespace {

// The first tool this desktop has, at most 2 s (`timeout`, when there is one). %s: the tool to look
// for and its command, for Wayland, then xclip's and xsel's commands. 127: none. Fixed strings only:
// no clipboard text is ever put in them.
constexpr const char* kPickTool =
    "t=; command -v timeout >/dev/null 2>&1 && t='timeout 2'; "
    "if [ -n \"$WAYLAND_DISPLAY\" ] && command -v %s >/dev/null 2>&1; then exec $t %s; "
    "elif [ -n \"$DISPLAY\" ] && command -v xclip >/dev/null 2>&1; then exec $t %s; "
    "elif [ -n \"$DISPLAY\" ] && command -v xsel >/dev/null 2>&1; then exec $t %s; "
    "else exit 127; fi";

thread_local bool t_sdl_thread = false;   // (OnSdlThread)

constexpr std::size_t kMax = kMaxPasteBytes;   // what Paste gives back, at most
constexpr std::size_t kRead = 160 * 1024;      // what is read from the tool, at most

enum class Ran {
    kNotStarted,   // no process (no temporary file, pipe or fork)
    kNoTool,       // exit 127: this desktop has none of the tools
    kOk,           // exit 0
    kFailed,       // the tool ran and failed, or was stopped (timeout, the closed pipe)
};

// How long a tool may take, at most: its own `timeout 2` and a second more. Then it is killed, with all it started
// (no `timeout` on this system, or a tool that ignores it): the clipboard's thread never waits for good.
constexpr int kDeadlineMs = 3000;

// The game's open descriptors from 3 up, to be closed in the tool (Linux: /proc/self/fd; else all up to max_fd).
std::vector<int> OpenDescriptors(long max_fd) {
    std::vector<int> fds;
#ifdef __linux__
    if (DIR* dir = opendir("/proc/self/fd")) {
        const int own = dirfd(dir);
        while (const dirent* e = readdir(dir)) {
            const int fd = std::atoi(e->d_name);
            if (fd > 2 && fd != own) {
                fds.push_back(fd);
            }
        }
        closedir(dir);
        return fds;
    }
#endif
    for (long fd = 3; fd < max_fd; ++fd) {
        fds.push_back(static_cast<int>(fd));
    }
    return fds;
}

// `sh -c cmd` with `in`, `out` and `err` as its standard descriptors, none of the game's others, in a process group
// of its own (so a late tool is killed with what it started) and no blocked signals. posix_spawn, not fork: a fork
// copies the whole game's page tables and holds its memory lock meanwhile, which can stall the game's own threads;
// glibc's posix_spawn shares the memory until the exec. -1 when it could not start.
pid_t Spawn(const char* cmd, int in, int out, int err, long max_fd) {
    posix_spawn_file_actions_t actions;
    posix_spawnattr_t attr;
    if (posix_spawn_file_actions_init(&actions) != 0) {
        return -1;
    }
    if (posix_spawnattr_init(&attr) != 0) {
        posix_spawn_file_actions_destroy(&actions);
        return -1;
    }
    bool ok = posix_spawn_file_actions_adddup2(&actions, in, 0) == 0 &&
              posix_spawn_file_actions_adddup2(&actions, out, 1) == 0 &&
              posix_spawn_file_actions_adddup2(&actions, err, 2) == 0;
    // (closing one that is not open is no error in posix_spawn's closes)
    for (const int fd : OpenDescriptors(max_fd)) {
        ok = ok && posix_spawn_file_actions_addclose(&actions, fd) == 0;
    }
    sigset_t none;
    sigemptyset(&none);
    ok = ok && posix_spawnattr_setpgroup(&attr, 0) == 0 && posix_spawnattr_setsigmask(&attr, &none) == 0 &&
         posix_spawnattr_setflags(&attr, POSIX_SPAWN_SETPGROUP | POSIX_SPAWN_SETSIGMASK) == 0;
    pid_t pid = -1;
    if (ok) {
        char sh[] = "sh";
        char dash_c[] = "-c";
        std::string line(cmd);
        char* argv[] = {sh, dash_c, line.data(), nullptr};
        // (a helper's environment, coop_child_env.h: no Steam LD_PRELOAD / runtime libraries; DISPLAY, WAYLAND_DISPLAY,
        // XDG_RUNTIME_DIR and PATH kept, fix-linux-child-env-steam-0152)
        std::vector<std::string> env = CoopChildEnv::FromEnviron();
        std::vector<char*> envp;
        for (std::string& e : env) envp.push_back(e.data());
        envp.push_back(nullptr);
        if (posix_spawn(&pid, "/bin/sh", &actions, &attr, argv, envp.data()) != 0) {
            pid = -1;
        }
    }
    posix_spawnattr_destroy(&attr);
    posix_spawn_file_actions_destroy(&actions);
    return pid;
}

// Runs the tool (copy: `input` as its standard input, from a file, so a tool that is missing or
// quits never closes a pipe the game writes to: that would end the game with SIGPIPE) and returns
// what it printed, at most kRead bytes (then the pipe is closed, and the tool stops), killed after kDeadlineMs.
// posix_spawn, not popen: wl-copy and xclip leave a process behind that serves the clipboard, and it must keep
// none of the game's descriptors (sockets, the hosted server's port, our pipe) open.
Ran Run(bool copy, const std::string& input, std::string* out, int* exit_code = nullptr) {
    char file[] = "/tmp/oot-coop-clip-XXXXXX";
    if (copy) {
        const int fd = mkstemp(file);
        if (fd < 0) {
            return Ran::kNotStarted;
        }
        const bool written = write(fd, input.data(), input.size()) == static_cast<ssize_t>(input.size());
        close(fd);
        if (!written) {
            unlink(file);
            return Ran::kNotStarted;
        }
    }
    char cmd[1024];
    if (copy) {
        std::snprintf(cmd, sizeof cmd, kPickTool, "wl-copy", "wl-copy", "xclip -selection clipboard -i", "xsel -b -i");
    } else {
        std::snprintf(cmd, sizeof cmd, kPickTool, "wl-paste", "wl-paste -n", "xclip -selection clipboard -o",
                      "xsel -b -o");
    }
    // (close-on-exec: a process another thread starts meanwhile must not hold the pipe's write end, or
    // the read below would wait for that process; our child gets it as its standard output by dup2)
    int pipe_fd[2] = {-1, -1};
    if (!copy) {
#ifdef __linux__
        const bool piped = pipe2(pipe_fd, O_CLOEXEC) == 0;
#else
        const bool piped = pipe(pipe_fd) == 0;
        if (piped) {
            fcntl(pipe_fd[0], F_SETFD, FD_CLOEXEC);
            fcntl(pipe_fd[1], F_SETFD, FD_CLOEXEC);
        }
#endif
        if (!piped) {
            return Ran::kNotStarted;
        }
    }
    long max_fd = sysconf(_SC_OPEN_MAX);
    max_fd = max_fd < 256 ? 256 : (max_fd > 65536 ? 65536 : max_fd);
    const int null_in = open("/dev/null", O_RDONLY | O_CLOEXEC);
    const int null_out = open("/dev/null", O_WRONLY | O_CLOEXEC);
    const int in = copy ? open(file, O_RDONLY | O_CLOEXEC) : null_in;
    pid_t pid = -1;
    if (null_in >= 0 && null_out >= 0 && in >= 0) {
        pid = Spawn(cmd, in, copy ? null_out : pipe_fd[1], null_out, max_fd);
    }
    for (const int fd : {null_in, null_out, copy ? in : -1, pipe_fd[1]}) {
        if (fd >= 0) {
            close(fd);
        }
    }
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(kDeadlineMs);
    const auto left_ms = [deadline] {
        const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - std::chrono::steady_clock::now());
        return left.count() > 0 ? static_cast<int>(left.count()) : 0;
    };
    bool late = false;   // past the deadline: the tool and what it started are killed
    if (pipe_fd[0] >= 0) {
        if (pid > 0) {
            char buf[512];
            while (out == nullptr || out->size() < kRead) {
                pollfd p{pipe_fd[0], POLLIN, 0};
                const int ready = poll(&p, 1, left_ms());
                if (ready < 0 && errno == EINTR) {
                    continue;
                }
                if (ready == 0) {
                    late = true;
                    break;
                }
                const ssize_t n = ready < 0 ? -1 : read(pipe_fd[0], buf, sizeof buf);
                if (n < 0 && errno == EINTR) {
                    continue;
                }
                if (n <= 0) {
                    break;
                }
                if (out != nullptr) {
                    out->append(buf, std::min(static_cast<std::size_t>(n), kRead - out->size()));
                }
            }
        }
        close(pipe_fd[0]);   // (a tool with more to print gets EPIPE or SIGPIPE and stops)
    }
    int status = -1;
    if (pid > 0) {
        for (;;) {
            const pid_t done = late ? 0 : waitpid(pid, &status, WNOHANG);
            if (done == pid || (done < 0 && errno != EINTR)) {
                break;
            }
            if (late || left_ms() == 0) {
                kill(-pid, SIGKILL);   // (its own process group: the shell, `timeout` and the tool)
                kill(pid, SIGKILL);
                while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {
                }
                break;
            }
            usleep(5000);
        }
    }
    if (copy) {
        unlink(file);
    }
    if (pid <= 0) {
        return Ran::kNotStarted;
    }
    if (exit_code != nullptr) {
        *exit_code = WIFEXITED(status) ? WEXITSTATUS(status) : -1;   // (-1: killed, past kDeadlineMs)
    }
    if (WIFEXITED(status) && WEXITSTATUS(status) == 127) {
        return Ran::kNoTool;
    }
    return WIFEXITED(status) && WEXITSTATUS(status) == 0 ? Ran::kOk : Ran::kFailed;
}

std::optional<std::string> ToolPaste() {
    std::string out;
    const Ran ran = Run(false, {}, &out);
    if (ran == Ran::kNotStarted || ran == Ran::kNoTool) {
        return std::nullopt;
    }
    return out;   // (kFailed is believed: what the tool printed stands, "" for an empty clipboard)
}

// SDL's clipboard (SDL_GetClipboardText, SDL2 and SDL3 alike: a string to SDL_free), at most kRead bytes;
// nothing without SDL. Only on SDL's thread.
std::optional<std::string> SdlPaste() {
    using GetText = char* (*)();
    using Free = void (*)(void*);
    const auto get = reinterpret_cast<GetText>(GameSdl("SDL_GetClipboardText"));
    const auto free_fn = reinterpret_cast<Free>(GameSdl("SDL_free"));
    if (get == nullptr || free_fn == nullptr) {
        return std::nullopt;
    }
    char* text = get();
    if (text == nullptr) {
        return std::nullopt;
    }
    std::string out(text, strnlen(text, kRead));
    free_fn(text);
    return out;
}

std::atomic<SdlCopyFn> g_sdl_copy_test{nullptr};   // (SetSdlCopyForTest)

// SDL's SDL_SetClipboardText: SDL2's gives 0 when it took the text (int), SDL3's true (bool). Nothing without SDL.
// Only on SDL's thread (SDL wants the window's thread for its clipboard).
std::optional<bool> SdlCopy(const std::string& text) {
    if (const SdlCopyFn fn = g_sdl_copy_test.load(std::memory_order_acquire)) {
        return fn(text);
    }
    void* const set = GameSdl("SDL_SetClipboardText");
    if (set == nullptr) {
        return std::nullopt;
    }
    switch (GameSdlMajor()) {
    case 3:
        return reinterpret_cast<bool (*)(const char*)>(set)(text.c_str());
    case 2:
        return reinterpret_cast<int (*)(const char*)>(set)(text.c_str()) == 0;
    default:
        return std::nullopt;
    }
}

// Whether SDL's thread could copy at all (the game has SDL with SDL_SetClipboardText): else a copy no tool took fails
// at once instead of waiting for SdlTurn.
bool SdlCanCopy() {
    return g_sdl_copy_test.load(std::memory_order_acquire) != nullptr || GameSdl("SDL_SetClipboardText") != nullptr;
}

// Why the tools did not take a copy (Done::why's first part): Run's answer and the tool's exit code.
std::string ToolWhy(Ran ran, int code) {
    switch (ran) {
    case Ran::kOk:
        return {};
    case Ran::kNotStarted:
        return "no clipboard tool could be started";
    case Ran::kNoTool:
        return "no clipboard tool (wl-copy, xclip or xsel) for this desktop";
    case Ran::kFailed:
        break;
    }
    if (code < 0) {
        return "the clipboard tool was stopped after 3 s";
    }
    return "the clipboard tool failed (exit " + std::to_string(code) + (code == 124 ? ": timed out)" : ")");
}

// Why SDL did not take a copy (Done::why's second part): SdlCopy's answer, with SDL_GetError's text when it refused.
std::string SdlWhy(std::optional<bool> took) {
    if (!took) {
        return "no SDL found (libSDL3.so.0 or libSDL2-2.0.so.0 not loaded)";
    }
    std::string why = "SDL refused";
    if (g_sdl_copy_test.load(std::memory_order_acquire) == nullptr) {
        if (const auto get_error = reinterpret_cast<const char* (*)()>(GameSdl("SDL_GetError"))) {
            if (const char* e = get_error(); e != nullptr && *e != 0) {
                why += ": ";
                why.append(e, strnlen(e, 200));
            }
        }
    }
    return why;
}

constexpr const char* kSdlNoTurn = "SDL's window thread had no turn in 60 s";
constexpr const char* kNewerCopy = "a newer copy was asked first";

constexpr const char* kWaySdl = "SDL's clipboard";
constexpr const char* kWayTool = "a clipboard tool";

// The copies no tool took, kept for SDL's thread (SdlTurn), and the results SDL gave (or a wait that ran out), by
// ticket. Tickets of copies SDL took at once (CopyLater on SDL's thread) have kOwnTicket set: never a job's.
struct ForSdl {
    std::uint64_t ticket = 0;
    std::string text;
    std::chrono::steady_clock::time_point until;
    bool keep = false;
    bool busy = false;   // (SdlTurn is copying it now, outside the lock: Take waits for its result)
    std::string why;     // (the tools' answer: Done::why's first part)
};
constexpr std::uint64_t kOwnTicket = std::uint64_t{1} << 63;
std::mutex g_sdl_mutex;
std::deque<ForSdl> g_for_sdl;
std::map<std::uint64_t, Done> g_sdl_done;
std::uint64_t g_own_last = 0;
std::uint64_t g_copy_seq = 0;   // one more for each CopyLater (a kept copy is only the newest)
// Set when a copy is kept for SDL's thread; cleared by SdlTurn once none is (MainThreadTurn reads it without the lock).
std::atomic<bool> g_kept_any{false};

// A kept copy that failed: the tools' answer and SDL's (or its missing turn).
Done KeptFailed(const ForSdl& k, const std::string& sdl_why) {
    Done d;
    d.why = k.why + "; " + sdl_why;
    return d;
}

// (g_sdl_mutex) The kept copies past kSdlWaitMs, or (`all`: a newer copy was asked) every one: failed.
void DropKept(std::chrono::steady_clock::time_point now, bool all = true) {
    for (auto it = g_for_sdl.begin(); it != g_for_sdl.end();) {
        if (all || it->until <= now) {
            if (it->keep) {
                g_sdl_done[it->ticket] = KeptFailed(*it, all ? kNewerCopy : kSdlNoTurn);
            }
            it = g_for_sdl.erase(it);
        } else {
            ++it;
        }
    }
}

// Trailing line ends dropped, at most kMax bytes (what Paste gives).
std::optional<std::string> Trimmed(std::optional<std::string> got) {
    if (!got) {
        return std::nullopt;
    }
    std::string out = std::move(*got);
    while (!out.empty() && (out.back() == '\n' || out.back() == '\r')) {
        out.pop_back();
    }
    if (out.size() > kMax) {
        out.resize(kMax);
    }
    return out;
}

// The clipboard's own thread (CopyLater, PasteLater): coop_clipboard_jobs.h; at unload it is told to stop and waited
// for (at most one tool's 2 s), so it never runs code that is gone. Jobs still queued then are dropped.
Jobs& TheWorker() {
    static Jobs worker;
    return worker;
}

}  // namespace

bool Copy(const std::string& text) {
    if (t_sdl_thread && SdlCopy(text) == true) {
        return true;
    }
    return Run(true, text, nullptr) == Ran::kOk;
}

namespace {
// The game's SDL library (NOLOAD: only the one the game has loaded, found by its soname; kept once found) and which
// it is (3 or 2).
struct Sdl {
    void* lib = nullptr;
    int major = 0;
};
Sdl TheSdl() {
    static std::atomic<void*> lib{nullptr};
    static std::atomic<int> major{0};
    void* h = lib.load(std::memory_order_acquire);
    if (h == nullptr) {
        int m = 3;
        h = dlopen("libSDL3.so.0", RTLD_NOW | RTLD_NOLOAD);
        if (h == nullptr) {
            m = 2;
            h = dlopen("libSDL2-2.0.so.0", RTLD_NOW | RTLD_NOLOAD);
        }
        if (h == nullptr) {
            return {};
        }
        int none = 0;
        major.compare_exchange_strong(none, m, std::memory_order_acq_rel);   // (before the library: read after it)
        void* expected = nullptr;
        if (!lib.compare_exchange_strong(expected, h, std::memory_order_acq_rel)) {
            dlclose(h);   // (another thread kept one first)
            h = expected;
        }
    }
    return {h, major.load(std::memory_order_acquire)};
}
}  // namespace

void* GameSdl(const char* name) {
    const Sdl sdl = TheSdl();
    return sdl.lib != nullptr ? dlsym(sdl.lib, name) : nullptr;
}

int GameSdlMajor() {
    return TheSdl().major;
}

void SetSdlCopyForTest(SdlCopyFn fn) {
    g_sdl_copy_test.store(fn, std::memory_order_release);
}

OnSdlThread::OnSdlThread() : was_(t_sdl_thread) {
    t_sdl_thread = true;
}

OnSdlThread::~OnSdlThread() {
    t_sdl_thread = was_;
}

std::optional<std::string> PickPaste(const std::optional<std::string>& sdl,
                                     const std::function<std::optional<std::string>()>& tools) {
    if (sdl && !sdl->empty()) {
        return sdl;
    }
    std::optional<std::string> got = tools();
    return got ? got : sdl;
}

std::optional<std::string> Paste() {
    return Trimmed(PickPaste(t_sdl_thread ? SdlPaste() : std::nullopt, ToolPaste));
}

std::uint64_t CopyLater(std::string text, bool keep) {
    const bool on_sdl = t_sdl_thread;
    const std::optional<bool> sdl_took = on_sdl ? SdlCopy(text) : std::optional<bool>();
    if (sdl_took == true) {   // (SDL's thread: SDL's clipboard at once, no tool run)
        std::lock_guard lock(g_sdl_mutex);
        ++g_copy_seq;
        DropKept(std::chrono::steady_clock::now());   // (an older kept code never goes over this one)
        const std::uint64_t ticket = kOwnTicket | ++g_own_last;
        if (keep) {
            Done d;
            d.ok = true;
            d.way = kWaySdl;
            g_sdl_done[ticket] = d;
        }
        return ticket;
    }
    // (SDL already tried on its thread: not again; elsewhere SDL is asked only once no tool took it)
    const bool sdl_later = !on_sdl && SdlCanCopy();
    // (why SDL will not take it, when it is not kept for SDL's thread: it refused here, or there is no SDL)
    std::string sdl_why = sdl_later ? std::string() : SdlWhy(on_sdl ? sdl_took : std::optional<bool>());
    // (under g_sdl_mutex until the ticket is known: the job reads it only under g_sdl_mutex, when it keeps the text)
    std::lock_guard lock(g_sdl_mutex);
    const std::uint64_t seq = ++g_copy_seq;
    DropKept(std::chrono::steady_clock::now());
    auto ticket = std::make_shared<std::uint64_t>(0);
    *ticket = TheWorker().Add(
        [text = std::move(text), keep, sdl_later, sdl_why = std::move(sdl_why), seq, ticket]() mutable {
            Done d;
            int code = 0;
            const Ran ran = Run(true, text, nullptr, &code);
            d.ok = ran == Ran::kOk;
            d.way = d.ok ? kWayTool : "";
            if (!d.ok) {
                d.why = ToolWhy(ran, code);
                if (!sdl_later) {
                    d.why += "; " + sdl_why;
                }
            }
            if (!d.ok && sdl_later) {
                std::lock_guard kept(g_sdl_mutex);
                if (seq == g_copy_seq) {   // (no newer copy was asked meanwhile: else this one just failed)
                    // (Take answers for this ticket from now on: the job's own Done is dropped there)
                    g_for_sdl.push_back(ForSdl{*ticket, std::move(text),
                                               std::chrono::steady_clock::now() + std::chrono::milliseconds(kSdlWaitMs),
                                               keep, false, d.why});
                    g_kept_any.store(true, std::memory_order_release);
                } else {
                    d.why += "; " + std::string(kNewerCopy);
                }
            }
            return d;
        },
        keep);
    return *ticket;
}

void SdlTurn() {
    if (!t_sdl_thread) {
        return;
    }
    std::vector<std::pair<std::uint64_t, std::string>> now;
    {
        std::lock_guard lock(g_sdl_mutex);
        if (g_for_sdl.empty()) {
            g_kept_any.store(false, std::memory_order_release);
            return;
        }
        DropKept(std::chrono::steady_clock::now(), false);
        for (ForSdl& k : g_for_sdl) {   // (they stay listed, busy: a Take meanwhile waits, never the job's failed Done)
            k.busy = true;
            now.emplace_back(k.ticket, k.text);
        }
    }
    for (const auto& [ticket, text] : now) {   // (outside the lock: SDL's call may take a moment)
        const std::optional<bool> took = SdlCopy(text);
        const bool ok = took == true;
        std::lock_guard lock(g_sdl_mutex);
        const auto it = std::find_if(g_for_sdl.begin(), g_for_sdl.end(),
                                     [t = ticket](const ForSdl& k) { return k.ticket == t; });
        if (it == g_for_sdl.end()) {
            continue;   // (a newer copy dropped it meanwhile: DropKept gave it its failed Done)
        }
        if (it->keep) {
            Done d = ok ? Done{} : KeptFailed(*it, SdlWhy(took));
            d.ok = ok;
            d.way = ok ? kWaySdl : "";
            g_sdl_done[ticket] = d;
        }
        g_for_sdl.erase(it);
    }
    std::lock_guard lock(g_sdl_mutex);
    g_kept_any.store(!g_for_sdl.empty(), std::memory_order_release);
}

static bool OnMainThread() {
#ifdef __linux__
    return static_cast<pid_t>(syscall(SYS_gettid)) == getpid();
#else
    return false;
#endif
}

void MainThreadTurn() {
    if (!g_kept_any.load(std::memory_order_acquire) || !OnMainThread()) {
        return;
    }
    const OnSdlThread sdl_thread;
    SdlTurn();
}

std::uint64_t PasteLater() {
    return TheWorker().Add([] {
        Done d;
        d.text = Trimmed(ToolPaste());
        d.ok = d.text.has_value();
        return d;
    });
}

std::optional<std::string> PasteNow() {
    if (!t_sdl_thread) {
        return std::nullopt;
    }
    std::optional<std::string> got = Trimmed(SdlPaste());
    if (got && got->empty()) {
        return std::nullopt;
    }
    return got;
}

std::optional<Done> Take(std::uint64_t ticket) {
    std::lock_guard lock(g_sdl_mutex);
    if (const auto it = g_sdl_done.find(ticket); it != g_sdl_done.end()) {
        Done d = it->second;
        g_sdl_done.erase(it);
        if ((ticket & kOwnTicket) == 0) {
            TheWorker().Forget(ticket);   // (the job's own Done: dropped now, or when it is stored later)
        }
        return d;
    }
    if ((ticket & kOwnTicket) != 0) {
        return std::nullopt;
    }
    std::optional<Done> d = TheWorker().Take(ticket);   // (a job's Done is stored after it kept its text, if it did)
    const auto kept = std::find_if(g_for_sdl.begin(), g_for_sdl.end(),
                                   [ticket](const ForSdl& k) { return k.ticket == ticket; });
    if (kept == g_for_sdl.end()) {
        return d;
    }
    if (!kept->busy && kept->until <= std::chrono::steady_clock::now()) {   // (no SDL turn came in time)
        Done failed = KeptFailed(*kept, kSdlNoTurn);
        g_for_sdl.erase(kept);
        return failed;
    }
    return std::nullopt;   // (waits for SdlTurn; the job's own Done, taken now, is dropped)
}

}  // namespace CoopClipboard
