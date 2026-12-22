// SPDX-License-Identifier: GPL-3.0-or-later
// The module's own restart through the kit's start file on Longshot v4 (coop_ui_restart.h; row 0072). The Windows
// start is v3's patch 0072 relaunch_kit (host/hos_relaunch.c), moved into the module: the same command line, folder,
// environment block (hos_coop_restart.h) and job break-away.
#include "coop_ui_restart.h"

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <string>

#include "coop_local_start.h"
#include "coop_start_env.h"
#include "hos_coop_restart.h"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include "hos_coop_end.h"
#else
#include <sys/stat.h>
#endif

namespace CoopUiRestart {

namespace {

std::atomic<QuitFn> g_quit{nullptr};

void Say(LogFn log, const std::string& line) {
    if (log != nullptr) log(line.c_str());
}

#ifdef _WIN32
// The kit's folder (OOT_COOP_KIT) and whether its start file is there; "" when it is not set (or too long).
std::wstring KitDir(bool* file) {
    *file = false;
    wchar_t kit[MAX_PATH * 4];
    const DWORD kn = GetEnvironmentVariableW(L"" HOS_COOP_RESTART_KIT_ENV, kit, MAX_PATH * 4);
    if (kn == 0 || kn >= MAX_PATH * 4) return {};
    std::wstring bat(kit, kn);
    if (bat.back() != L'\\' && bat.back() != L'/') bat += L'\\';
    bat += L"" HOS_COOP_RESTART_START_FILE;
    const DWORD a = GetFileAttributesW(bat.c_str());
    *file = a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY) == 0;
    return std::wstring(kit, kn);
}

std::string Utf8(const std::wstring& w) {
    if (w.empty()) return {};
    const int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
    std::string s(n > 0 ? static_cast<std::size_t>(n) : 0, '\0');
    if (n > 0) WideCharToMultiByte(CP_UTF8, 0, w.c_str(), static_cast<int>(w.size()), s.data(), n, nullptr, nullptr);
    return s;
}

// The kit's start file in a new console (as v3's relaunch_kit): no path in the command line (the kit's folder is the
// current directory), so a ' or & in it cannot break the line. true when started.
bool SpawnKit(LogFn log) {
    bool file = false;
    const std::wstring kit = KitDir(&file);
    if (kit.empty() || !file) return false;
    // (without the switches this game set itself from coop-options.ini: the new game reads the file as it is now. The
    // process's variables only: getenv's own copy, which the running game reads, is not touched)
    const auto get = [](const std::string& name) -> CoopStartEnv::Value {
        char none = 0;
        const DWORD n = GetEnvironmentVariableA(name.c_str(), &none, 0);
        if (n == 0) return std::nullopt;
        std::string v(n, '\0');
        v.resize(GetEnvironmentVariableA(name.c_str(), v.data(), n));
        return v;
    };
    const auto set = [](const std::string& name, const CoopStartEnv::Value& v) {
        SetEnvironmentVariableA(name.c_str(), v ? v->c_str() : nullptr);
    };
    wchar_t* from = CoopStartEnv::TheOwn().Without(get, set, [] { return GetEnvironmentStringsW(); });
    wchar_t* env = from != nullptr ? hos_coop_restart_env_block(from, static_cast<unsigned long>(GetCurrentProcessId()))
                                   : nullptr;
    if (from != nullptr) FreeEnvironmentStringsW(from);
    if (env == nullptr) {
        Say(log, "restart: out of memory for the kit's start file: no restart");
        return false;
    }
    std::wstring comspec;
    {
        wchar_t b[MAX_PATH * 2];
        const DWORD cn = GetEnvironmentVariableW(L"ComSpec", b, MAX_PATH * 2);
        if (cn != 0 && cn < MAX_PATH * 2) {
            comspec.assign(b, cn);
        } else {
            const UINT sn = GetSystemDirectoryW(b, MAX_PATH);
            comspec = sn != 0 && sn < MAX_PATH ? std::wstring(b, sn) : std::wstring(L"C:\\Windows\\System32");
            comspec += L"\\cmd.exe";
        }
    }
    wchar_t cmd[] = L"cmd.exe /d /s /c \"\"" HOS_COOP_RESTART_START_FILE "\"\"";   // (CreateProcessW may write into it)
    STARTUPINFOW si{};
    si.cb = sizeof si;
    PROCESS_INFORMATION pi{};
    const DWORD flags = CREATE_NEW_CONSOLE | CREATE_UNICODE_ENVIRONMENT;
    // (out of the game's job first: the launcher outlives the game; inside it when refused)
    BOOL ok = CreateProcessW(comspec.c_str(), cmd, nullptr, nullptr, FALSE, flags | CREATE_BREAKAWAY_FROM_JOB, env,
                             kit.c_str(), &si, &pi);
    if (!ok) ok = CreateProcessW(comspec.c_str(), cmd, nullptr, nullptr, FALSE, flags, env, kit.c_str(), &si, &pi);
    const DWORD error = ok ? 0 : GetLastError();
    std::free(env);
    if (!ok) {
        Say(log, "restart: the kit's start file could not be started (error " + std::to_string(error) + "): no restart");
        return false;
    }
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    Say(log, "restart: through the kit's start file (" + Utf8(kit) + ")");
    return true;
}
#endif

}  // namespace

void SetQuit(QuitFn quit) {
    g_quit.store(quit);
}

// The rule's local_host: OOT_COOP_LOCAL_HOST (game 1 of a local session on this PC), else a mark for players 2 to 9
// of a v4 local session (their profile, CoopLocalStart::LocalSeat): both restart as Longshot restarts them, never
// through the kit's start file. v3's games 2 to 9 are Hookshot's (patch 0072's copy of the rule): not here.
static const char* LocalMark() {
    const char* local = std::getenv(HOS_COOP_RESTART_LOCAL_HOST_ENV);
    if (local != nullptr && local[0] != '\0') return local;
    return CoopLocalStart::LocalSeat(std::getenv(CoopLocalStart::kProfileEnv)) ? "local-seat" : nullptr;
}

int How() {
#ifdef _WIN32
    bool file = false;
    const std::string kit = Utf8(KitDir(&file));
    return hos_coop_restart_how(std::getenv(HOS_COOP_RESTART_KIT_START_ENV), kit.empty() ? nullptr : kit.c_str(),
                                LocalMark(), nullptr, file ? 1 : 0, 1);
#else
    const char* kit = std::getenv(HOS_COOP_RESTART_KIT_ENV);
    struct stat st {};
    const int dir = kit != nullptr && kit[0] != '\0' && stat(kit, &st) == 0 && S_ISDIR(st.st_mode) ? 1 : 0;
    return hos_coop_restart_how(std::getenv(HOS_COOP_RESTART_KIT_START_ENV), kit,
                                LocalMark(), std::getenv(HOS_COOP_RESTART_LOOP_ENV), dir,
                                0);
#endif
}

bool Kit() {
    return g_quit.load() != nullptr && How() != HOS_COOP_RESTART_DIRECT;
}

bool Restart(LogFn log) {
    const QuitFn quit = g_quit.load();
    if (quit == nullptr) {
        Say(log, "restart: the game gave no close (an older bridge): no restart");
        return false;
    }
    const int how = How();
    if (how == HOS_COOP_RESTART_KIT_SPAWN) {
#ifdef _WIN32
        if (!SpawnKit(log)) return false;
#endif
        Say(log, "restart: the game closes (exit code 0) and the kit's start file starts it again");
        quit(0);
        return true;
    }
    if (how == HOS_COOP_RESTART_KIT_EXIT) {
        Say(log, "restart: the kit's start file starts the game again (exit code " +
                     std::to_string(HOS_COOP_RESTART_EXIT_CODE) + ")");
        quit(HOS_COOP_RESTART_EXIT_CODE);
        return true;
    }
    Say(log, "restart: this game is not the kit's (or a local co-op game on one PC): Longshot's own restart");
    return false;
}

bool Close() {
    const QuitFn quit = g_quit.load();
    if (quit == nullptr) return false;
    quit(0);
    return true;
}

void EndNow() {
#ifdef _WIN32
    hos_coop_process_end(0);
#else
    std::fflush(nullptr);
    std::_Exit(0);
#endif
}

}  // namespace CoopUiRestart
