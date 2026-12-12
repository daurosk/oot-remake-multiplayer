// SPDX-License-Identifier: GPL-3.0-or-later
// CoopLocalStart's OS part (coop_local_start.h): Windows, and Linux (design-linux-local-coop phase 4: the Linux kit's
// scripts/local-coop.sh --add, Longshot 4 games).
#include "coop_local_start.h"

#include <algorithm>
#include <iterator>
#include <mutex>
#include <system_error>

#ifdef _WIN32
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0601   // (QueryFullProcessImageNameW)
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <windows.h>
#include <tlhelp32.h>
#include <cwchar>
#else
#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <signal.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <sys/syscall.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

#include <cstdlib>
#include <string_view>
#endif

namespace CoopLocalStart {

#ifdef _WIN32

namespace {

std::wstring Wide(const std::string& s) {
    if (s.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    std::wstring w(static_cast<std::size_t>(n > 0 ? n : 0), L'\0');
    if (n > 0) MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), w.data(), n);
    return w;
}

bool PortFreeHere(std::uint16_t port) {   // (WSAStartup done)
    const SOCKET s = ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (s == INVALID_SOCKET) return false;
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_port = htons(port);
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    BOOL exclusive = TRUE;   // (a socket of another program on the port, even shared, makes the bind fail)
    ::setsockopt(s, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, reinterpret_cast<const char*>(&exclusive), sizeof exclusive);
    const bool ok = ::bind(s, reinterpret_cast<const sockaddr*>(&a), sizeof a) == 0;
    ::closesocket(s);
    return ok;
}

// Whether a builder holds the v4 profile's lock now (<profile>\.longshot.lock: build-core's ProfileLock takes it with
// a whole-file lock until the builder ends). Only reads, as the kit's Test-KitV4ProfileHeld: no lock file, not held.
bool ProfileHeld(const std::filesystem::path& profile) {
    const HANDLE f = CreateFileW((profile / ".longshot.lock").c_str(), GENERIC_READ,
                                 FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                                 FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return false;
    OVERLAPPED at{};
    bool held = false;
    if (LockFileEx(f, LOCKFILE_EXCLUSIVE_LOCK | LOCKFILE_FAIL_IMMEDIATELY, 0, MAXDWORD, MAXDWORD, &at)) {
        UnlockFileEx(f, 0, MAXDWORD, MAXDWORD, &at);
    } else {
        held = GetLastError() == ERROR_LOCK_VIOLATION;
    }
    CloseHandle(f);
    return held;
}

// The last launcher's process (Launch), kept to see whether it still runs (LastLauncher).
std::mutex g_launcher_mutex;
HANDLE g_launcher = nullptr;

}  // namespace

bool Offered(const std::optional<std::filesystem::path>& kit, const std::filesystem::path& game_dir, const char* profile) {
    if (!kit || ThisPlayer(game_dir, profile) != 1) return false;
    const bool v4 = profile != nullptr && *profile != 0;
    std::error_code ec;
    const std::filesystem::path own = v4 ? std::filesystem::path(profile) / "squadala" : game_dir;
    if (std::filesystem::exists(own / "coop-player.ini", ec)) return false;   // (a Nucleus Co-op instance)
    return std::filesystem::is_regular_file(*kit / "scripts" / kScript, ec) &&
           std::filesystem::is_regular_file(*kit / "scripts" / "local-coop.ps1", ec);
}

std::vector<int> RunningPlayers(const std::filesystem::path& game_dir, const char* profile) {
    std::vector<int> out;
    if (profile != nullptr && *profile != 0) {   // (v4: the players are profiles of one program and game folder)
        for (int p = 2; p <= 9; ++p) {
            if (ProfileHeld(ProfileOf(std::filesystem::path(profile), p))) out.push_back(p);
        }
        return out;
    }
    const HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return out;
    PROCESSENTRY32W e{};
    e.dwSize = sizeof e;
    for (BOOL more = Process32FirstW(snap, &e); more; more = Process32NextW(snap, &e)) {
        if (_wcsicmp(e.szExeFile, L"longshot.exe") != 0) continue;
        const HANDLE p = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, e.th32ProcessID);
        if (p == nullptr) continue;
        wchar_t path[MAX_PATH * 2];
        DWORD n = static_cast<DWORD>(std::size(path));
        if (QueryFullProcessImageNameW(p, 0, path, &n)) {
            const std::filesystem::path exe(std::wstring(path, n));
            std::error_code ec;
            const auto dir = exe.parent_path();
            const int player = PlayerOf(dir);
            if (player >= 2 && std::filesystem::equivalent(dir.parent_path().parent_path(), game_dir, ec)) {
                out.push_back(player);
            }
        }
        CloseHandle(p);
    }
    CloseHandle(snap);
    std::sort(out.begin(), out.end());
    out.erase(std::unique(out.begin(), out.end()), out.end());
    return out;
}

std::uint16_t FreePort() {
    WSADATA wsa;
    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) return 0;
    std::uint16_t found = 0;
    for (std::uint32_t p = kFirstPort; p < kFirstPort + 40u && found == 0; ++p) {
        if (PortFreeHere(static_cast<std::uint16_t>(p))) found = static_cast<std::uint16_t>(p);
    }
    WSACleanup();
    return found;
}

bool PortFree(std::uint16_t port) {
    WSADATA wsa;
    if (port == 0 || WSAStartup(MAKEWORD(2, 2), &wsa) != 0) return false;
    const bool ok = PortFreeHere(port);
    WSACleanup();
    return ok;
}

std::filesystem::path ThisExe() {
    wchar_t path[MAX_PATH * 2];
    const DWORD n = GetModuleFileNameW(nullptr, path, static_cast<DWORD>(std::size(path)));
    return n > 0 && n < std::size(path) ? std::filesystem::path(std::wstring(path, n)) : std::filesystem::path();
}

std::uint32_t ThisPid() {
    return static_cast<std::uint32_t>(GetCurrentProcessId());
}

bool Launch(const std::string& command_line, const std::string& in_job_line) {
    std::wstring cmd = Wide(command_line);
    STARTUPINFOW si{};
    si.cb = sizeof si;
    si.dwFlags = STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    PROCESS_INFORMATION pi{};
    // (no window, and not in the game's console or job: the games it starts outlive the launcher)
    const BOOL ok = CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE,
                                   CREATE_NO_WINDOW | CREATE_NEW_PROCESS_GROUP | CREATE_BREAKAWAY_FROM_JOB, nullptr,
                                   nullptr, &si, &pi);
    if (!ok) {   // (a job that does not allow breaking away: started inside it)
        if (!in_job_line.empty()) cmd = Wide(in_job_line);   // (row R2: -KeepHost, game 1 never closed from inside the job)
        if (!CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW | CREATE_NEW_PROCESS_GROUP,
                            nullptr, nullptr, &si, &pi)) {
            return false;
        }
    }
    CloseHandle(pi.hThread);
    std::lock_guard lock(g_launcher_mutex);
    if (g_launcher != nullptr) CloseHandle(g_launcher);
    g_launcher = pi.hProcess;
    return true;
}

Launcher LastLauncher() {
    std::lock_guard lock(g_launcher_mutex);
    if (g_launcher == nullptr) return Launcher::kUnknown;
    const DWORD w = WaitForSingleObject(g_launcher, 0);
    return w == WAIT_TIMEOUT ? Launcher::kRunning : w == WAIT_OBJECT_0 ? Launcher::kEnded : Launcher::kUnknown;
}

#else

namespace {

bool PortFreeHere(std::uint16_t port) {
    const int s = ::socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, IPPROTO_UDP);
    if (s < 0) return false;
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_port = htons(port);
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    // (no SO_REUSEADDR: a socket of another program on the port, on 127.0.0.1 or every address, makes the bind fail)
    const bool ok = ::bind(s, reinterpret_cast<const sockaddr*>(&a), sizeof a) == 0;
    ::close(s);
    return ok;
}

// A file's whole text ("" when it cannot be read): /proc files have no size to ask, so read to the end.
std::string ReadAll(const std::filesystem::path& p) {
    std::string out;
    const int fd = ::open(p.c_str(), O_RDONLY | O_CLOEXEC);
    if (fd < 0) return out;
    char buf[4096];
    for (;;) {
        const ssize_t n = ::read(fd, buf, sizeof buf);
        if (n <= 0) break;
        out.append(buf, static_cast<std::size_t>(n));
        if (out.size() > (1u << 20)) break;   // (an environment is far smaller)
    }
    ::close(fd);
    return out;
}

// NAME=value of a NUL-separated environment ("" none).
std::string EnvOf(std::string_view environ, std::string_view name) {
    std::size_t at = 0;
    while (at < environ.size()) {
        std::size_t end = environ.find('\0', at);
        if (end == std::string_view::npos) end = environ.size();
        const std::string_view item = environ.substr(at, end - at);
        if (item.size() > name.size() && item.compare(0, name.size(), name) == 0 && item[name.size()] == '=') {
            return std::string(item.substr(name.size() + 1));
        }
        at = end + 1;
    }
    return {};
}

std::filesystem::path NoSlash(std::filesystem::path p) {
    while (p.has_parent_path() && !p.has_filename() && p != p.root_path()) p = p.parent_path();
    return p;
}

bool SameFolder(const std::filesystem::path& a, const std::filesystem::path& b) {
    std::error_code ec;
    if (std::filesystem::equivalent(a, b, ec)) return true;
    return a.lexically_normal() == b.lexically_normal();
}

// A program in PATH (as execvp would find it), looked up BEFORE the fork: nothing after a fork in a game with threads
// may allocate. "" when there is none.
std::string FindProgram(const std::string& name) {
    if (name.empty()) return {};
    if (name.find('/') != std::string::npos) return ::access(name.c_str(), X_OK) == 0 ? name : std::string();
    const char* path = std::getenv("PATH");
    std::string_view dirs = path != nullptr && *path != 0 ? path : "/usr/local/bin:/usr/bin:/bin";
    while (!dirs.empty()) {
        const std::size_t colon = std::min(dirs.find(':'), dirs.size());
        const std::string dir(dirs.substr(0, colon));
        const std::string full = (dir.empty() ? std::string(".") : dir) + "/" + name;
        if (::access(full.c_str(), X_OK) == 0) return full;
        dirs.remove_prefix(std::min(colon + 1, dirs.size()));
    }
    return {};
}

// The launchers this game started and has not seen end (each reaped by LastLauncher), the last one first.
std::mutex g_launcher_mutex;
std::vector<pid_t> g_launchers;
bool g_last_ended = false;

}  // namespace

bool Offered(const std::optional<std::filesystem::path>& kit, const std::filesystem::path& game_dir, const char* profile) {
    if (!kit || ThisPlayer(game_dir, profile) != 1) return false;
    if (profile == nullptr || *profile == 0) return false;   // (the Linux kit plays Longshot 4 games only)
    std::error_code ec;
    if (std::filesystem::exists(std::filesystem::path(profile) / "squadala" / "coop-player.ini", ec)) return false;
    return std::filesystem::is_regular_file(ShellScript(*kit), ec);
}

std::vector<int> RunningSeatsIn(const std::filesystem::path& proc, const std::filesystem::path& profile,
                                std::uint32_t self_pid) {
    std::vector<int> out;
    const std::filesystem::path home = NoSlash(profile).parent_path();
    std::error_code ec;
    for (std::filesystem::directory_iterator it(proc, ec), end; !ec && it != end; it.increment(ec)) {
        const std::string pid = it->path().filename().string();
        if (pid.empty() || pid.find_first_not_of("0123456789") != std::string::npos) continue;
        if (pid == std::to_string(self_pid)) continue;
        std::error_code lec;
        const std::filesystem::path exe = std::filesystem::read_symlink(it->path() / "exe", lec);
        if (lec || exe.filename().string().find("longshot") == std::string::npos) continue;
        const std::string seat = EnvOf(ReadAll(it->path() / "environ"), kProfileEnv);
        const int p = PlayerOfProfile(seat);
        if (p < 2) continue;
        if (!SameFolder(NoSlash(std::filesystem::path(seat)).parent_path(), home)) continue;
        out.push_back(p);
    }
    std::sort(out.begin(), out.end());
    out.erase(std::unique(out.begin(), out.end()), out.end());
    return out;
}

std::vector<int> RunningPlayers(const std::filesystem::path&, const char* profile) {
    if (profile == nullptr || *profile == 0) return {};   // (v3 games are Windows only)
    return RunningSeatsIn("/proc", profile, ThisPid());
}

std::uint16_t FreePort() {
    for (std::uint32_t p = kFirstPort; p < kFirstPort + 40u; ++p) {
        if (PortFreeHere(static_cast<std::uint16_t>(p))) return static_cast<std::uint16_t>(p);
    }
    return 0;
}

bool PortFree(std::uint16_t port) {
    return port != 0 && PortFreeHere(port);
}

std::filesystem::path ThisExe() {
    std::error_code ec;
    std::filesystem::path p = std::filesystem::read_symlink("/proc/self/exe", ec);
    return ec ? std::filesystem::path() : p;
}

std::uint32_t ThisPid() {
    return static_cast<std::uint32_t>(::getpid());
}

bool Launch(const std::string& command_line, const std::string&) {
    // (no job here: the launcher is in a session of its own and outlives this game; Linux never closes game 1, so the
    // in-job line is never needed)
    std::vector<std::string> args = SplitShellLine(command_line);
    if (args.empty()) return false;
    const std::string program = FindProgram(args[0]);
    if (program.empty()) return false;
    std::vector<char*> argv;
    for (std::string& a : args) argv.push_back(a.data());
    argv.push_back(nullptr);
    rlimit rl{};
    int top = 4096;   // (the highest file to close when close_range is not there)
    if (::getrlimit(RLIMIT_NOFILE, &rl) == 0 && rl.rlim_cur != RLIM_INFINITY) {
        top = static_cast<int>(std::min<rlim_t>(rl.rlim_cur, 65536));
    }
    const int null_fd = ::open("/dev/null", O_RDWR | O_CLOEXEC);
    const pid_t pid = ::fork();
    if (pid == 0) {   // (the child: async-signal-safe calls only, up to the exec)
        ::setsid();
        if (null_fd >= 0) {
            ::dup2(null_fd, 0);
            ::dup2(null_fd, 1);
            ::dup2(null_fd, 2);
        }
        // (none of this game's files go on: its sockets, the session's port among them, would stay held by the games
        // the launcher starts)
#ifdef SYS_close_range
        if (::syscall(SYS_close_range, 3u, ~0u, 0u) != 0)
#endif
        {
            for (int fd = 3; fd < top; ++fd) ::close(fd);
        }
        sigset_t none;
        ::sigemptyset(&none);
        ::sigprocmask(SIG_SETMASK, &none, nullptr);
        struct sigaction dfl {};
        dfl.sa_handler = SIG_DFL;
        for (int s = 1; s < NSIG; ++s) ::sigaction(s, &dfl, nullptr);   // (SIGKILL / SIGSTOP refuse: fine)
        ::execv(program.c_str(), argv.data());
        ::_exit(127);
    }
    if (null_fd >= 0) ::close(null_fd);
    if (pid < 0) return false;
    std::lock_guard lock(g_launcher_mutex);
    g_launchers.insert(g_launchers.begin(), pid);
    g_last_ended = false;
    return true;
}

Launcher LastLauncher() {
    std::lock_guard lock(g_launcher_mutex);
    if (g_launchers.empty()) return g_last_ended ? Launcher::kEnded : Launcher::kUnknown;
    Launcher last = Launcher::kUnknown;
    for (std::size_t i = 0; i < g_launchers.size();) {   // (every ended one reaped: no zombie left)
        int status = 0;
        const pid_t r = ::waitpid(g_launchers[i], &status, WNOHANG);
        const Launcher now = r == 0 ? Launcher::kRunning : r == g_launchers[i] ? Launcher::kEnded : Launcher::kUnknown;
        if (i == 0) last = now;
        if (now == Launcher::kRunning) {
            ++i;
            continue;
        }
        if (i == 0) g_last_ended = now == Launcher::kEnded;
        g_launchers.erase(g_launchers.begin() + static_cast<std::ptrdiff_t>(i));
    }
    return last;
}

#endif

}  // namespace CoopLocalStart
