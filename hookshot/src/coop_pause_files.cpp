// SPDX-License-Identifier: GPL-3.0-or-later
#include "coop_pause_files.h"
#include "coop_title.h"
#include "coop_file_write.h"
#include "common/logging.h"
#include "coop_off_frame.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cwchar>
#include <fstream>
#include <mutex>
#include <sstream>
#include <system_error>

#include "coop_gold_mode.h"
#include "coop_race_mode.h"
#include "coop_rogue_feats.h"
#include "coop_hv_mode.h"
#include "coop_pause_world_mode.h"
#include "coop_switch_stand_mode.h"
#include "coop_pickup_share.h"
#include "coop_rogue_kits.h"
#include "coop_save.h"
#include "coop_name_privacy.h"
#include "coop_runtime.h"
#include "coop_host_sym.h"
#include "coop_problem_ask.h"
#include "coop_start_env.h"
#include "coop_mod_library.h"
#include "coop/protocol/ini_text.hpp"

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <winsock2.h>
#include <ws2tcpip.h>
#include <iphlpapi.h>
#else
#include <arpa/inet.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <netinet/in.h>
#include <unistd.h>

#include "coop_clipboard_posix.h"
#endif

namespace CoopFiles {

namespace fs = std::filesystem;

#ifdef _WIN32
namespace {
std::wstring Wide(const std::string& s);
std::string Narrow(const wchar_t* w);
}  // namespace
#endif

std::string Env(const char* name) {
    const char* v = std::getenv(name);
    return v != nullptr ? std::string(v) : std::string();
}

void SetEnv(const std::string& name, const std::string& value) {
#ifdef _WIN32
    _putenv_s(name.c_str(), value.c_str());   // the C library's copy (getenv)
    SetEnvironmentVariableA(name.c_str(), value.empty() ? nullptr : value.c_str());   // the process's (children)
#else
    if (value.empty()) {
        unsetenv(name.c_str());
    } else {
        setenv(name.c_str(), value.c_str(), 1);
    }
#endif
}

// A UTF-8 path (a file's text, a variable) as a path.
fs::path PathOf(const std::string& s) {
    return fs::path(std::u8string(s.begin(), s.end()));
}

// This module's file reads and writes, one at a time (a leaf lock: nothing else is called while it is held). Since
// row 236 the menu reads its files outside its own lock (coop_pause.cpp Gather), so a read could meet a write's
// move: on Windows the move over a file open for reading fails and the setting was not saved.
static std::mutex& FilesMutex() {
    static std::mutex mu;
    return mu;
}

std::string ReadText(const fs::path& p) {
    std::lock_guard lock(FilesMutex());
    std::ifstream f(p, std::ios::binary);
    std::ostringstream s;
    s << f.rdbuf();
    return coop::protocol::ini_text(s.str());   // (coop.ini / coop-options.ini as Notepad may save them: fix-coop-ini-bom-0152)
}

// Written whole (CoopFileWrite::WriteWhole: a new file beside it, then moved over the old one, the move tried again for a
// short while when another program holds the file). A failure is logged once, with the file, the step and the error.
bool WriteText(const fs::path& p, const std::string& text, CoopFileWrite::Failure* why) {
    CoopFileWrite::Failure failure;
    {
        std::lock_guard lock(FilesMutex());
        if (CoopFileWrite::WriteWhole(p, text, &failure)) {
            return true;
        }
    }
    LOG_WARNING(Core, "coop: settings file not written: {}", failure.Text());
    if (why != nullptr) {
        *why = failure;
    }
    return false;
}

// The kit this game belongs to: OOT_COOP_KIT, the first line of coop-kit.txt
// beside longshot.exe, or the nearest folder above the game that has
// server\coop_server.exe and start-server.cmd (the kit's hookshot\game\).
std::optional<fs::path> FindKit() {
    auto is_kit = [](const fs::path& d) {
        std::error_code ec;
#ifdef _WIN32
        return fs::exists(d / "server" / "coop_server.exe", ec) && fs::exists(d / "start-server.cmd", ec);
#else
        // The Linux kit (tools/release/kit/linux-longshot): its data/ folder holds the server,
        // coop-options.ini and the built game (data/game/), so data/ is the kit here.
        return fs::exists(d / "server" / "coop_server", ec) && fs::exists(d / "coop-options.ini", ec);
#endif
    };
    std::vector<fs::path> tries;
    if (const std::string e = Env("OOT_COOP_KIT"); !e.empty()) {
        tries.emplace_back(PathOf(e));
    }
    const fs::path game = CoopRuntime::GameDir();
    {
        std::string line = ReadText(game / "coop-kit.txt");
        line = line.substr(0, line.find_first_of("\r\n"));
        if (!line.empty()) {
            tries.emplace_back(PathOf(line));
        }
    }
    fs::path d = game;
    for (int i = 0; i < 5 && !d.empty(); ++i) {
        tries.push_back(d);
        if (d.parent_path() == d) {
            break;
        }
        d = d.parent_path();
    }
    for (const auto& t : tries) {
        if (is_kit(t)) {
            return t;
        }
    }
    return std::nullopt;
}

fs::path CoopIni() {
    // v4 (patches-v4 0028, design-longshot4-install A3 (5)): the coop.ini the bridge chose, the profile's
    // <LONGSHOT_PROFILE>/squadala/coop.ini first, else the module home's; v3 (no such host function): beside the game.
    using IniPathFn = const char* (*)();
    if (const auto chosen = reinterpret_cast<IniPathFn>(CoopHostSym::Find("hos_coop_ini_path"))) {
        if (const char* p = chosen(); p != nullptr && *p != '\0') {
            const std::string u8(p);
            return fs::path(std::u8string(u8.begin(), u8.end()));   // (UTF-8 from the bridge)
        }
    }
    return CoopRuntime::GameDir() / "coop.ini";
}

fs::path PlayerDir() {
    // This game's own co-op folder: the chosen coop.ini's (v4 local co-op player 2-4: <profile>/squadala, where the kit
    // writes coop.ini, coop-player.ini and player-key.txt; else the module home). The emulator code's ConfigDir
    // (hookshot/compat path_util.h) is this folder, so CoopHook::Start reads the same coop.ini as LoadSettings above.
    return CoopIni().parent_path();
}

fs::path BugReports() {
    return CoopProblemAsk::ReportsFolder(CoopProblemAsk::ProgramFolder(), CoopRuntime::GameDir());
}

std::string Utf8Path(const fs::path& p) {
    const auto u = p.u8string();
    return std::string(u.begin(), u.end());
}

namespace {
// This PC's user name and PC name ("" when unknown): never the co-op name (coop_name_privacy.h).
struct OsNames {
    std::string user;
    std::string pc;
};
OsNames ThisPc() {
    OsNames out;
#ifdef _WIN32
    wchar_t w[257] = {};
    DWORD n = 257;
    if (GetUserNameW(w, &n)) {
        out.user = Narrow(w);
    }
    wchar_t c[MAX_COMPUTERNAME_LENGTH + 1] = {};
    DWORD m = MAX_COMPUTERNAME_LENGTH + 1;
    if (GetComputerNameW(c, &m)) {
        out.pc = Narrow(c);
    }
#else
    if (const char* u = std::getenv("USER"); u != nullptr) {
        out.user = u;
    }
    char h[256] = {};
    if (gethostname(h, sizeof h - 1) == 0) {
        out.pc = h;
    }
#endif
    return out;
}

std::once_flag g_name_once;
std::string g_fallback_name;   // the random name when coop.ini could not be written
}  // namespace

void CheckName() {
    std::call_once(g_name_once, [] {
        namespace P = CoopNamePrivacy;
        const std::string coop = ReadText(CoopIni());
        const std::string saved = CoopTitleMenu::IniGet(coop, "name").value_or(std::string());
        // The marker: the check ran once, so a name the player types in later (even their user name) stays.
        const fs::path marker = CoopIni().parent_path() / "coop-name-checked.txt";
        std::error_code ec;
        const bool checked = fs::exists(marker, ec);
        const OsNames os = ThisPc();
        const auto was = P::Matches(saved, os.user, os.pc);
        const auto action = P::Decide(saved, checked, was);
        if (action == P::Action::keep) {
            if (!checked) {
                WriteText(marker, "The co-op name was checked: it is not this PC's user or PC name, or the player chose it.\n");
            }
            return;   // a name the player chose
        }
        const std::string name = P::NewName();
        g_fallback_name = name;
        const bool ok = WriteText(CoopIni(), CoopTitleMenu::IniSet(coop, "name", name, true));
        if (ok) {
            WriteText(marker, "The co-op name was checked: it is not this PC's user or PC name, or the player chose it.\n");
        }
        std::fprintf(stderr, "coop: name: %s: now %s%s\n",
                     action == P::Action::fill   ? "none in coop.ini"
                     : was == P::Source::pc      ? "it was this PC's name"
                                                 : "it was this PC's user name",
                     name.c_str(), ok ? "" : " (coop.ini could not be written: this run only)");
        if (action == P::Action::replace) {
#ifdef _WIN32
            P::Say(P::Notice(was, name, true));
#else
            P::Say(P::Notice(was, name, false));
#endif
        }
    });
}

CoopTitleMenu::Options ReadOptions() {
    CheckName();
    // (the one the game reads at its start, and Save writes: with this game's coop-player.ini over it)
    const std::string coop = ReadText(CoopIni());
    // (Longshot 4, LONGSHOT_PROFILE set: no split screen, whatever local_split says; the launcher's rule, local-coop.ps1)
    const char* profile = std::getenv("LONGSHOT_PROFILE");
    const std::string file = CoopTitleMenu::WithLaunchSwitches(CoopTitle::ReadKitOptions(), [](const std::string& k) {
        return CoopStartEnv::TheOwn().Launched(k, [](const std::string& name) -> CoopStartEnv::Value {
            const char* v = std::getenv(name.c_str());
            return v ? CoopStartEnv::Value{v} : CoopStartEnv::Value{};
        });
    });
    auto o = CoopTitleMenu::Options::Read(coop, file, profile != nullptr && *profile != '\0');
    // Row 63: the next Host's Gold Skulltula mode (a Host.bat start too: this is read at the module's start).
    CoopGoldMode::SetChoice(o.gold_own ? CoopGoldMode::Mode::own : CoopGoldMode::Mode::shared);
    CoopRaceMode::SetChoice(o.race);   // (race mode, the same way)
    CoopRogueFeats::SetAllOpen(o.trial_feats_all);   // (our own Trial feats' rewards, a guest's too)
    CoopSwitchStandMode::SetChoice(o.floor_switches);   // (shared floor switches too)
    CoopPickupShare::SetChoice(o.pickups_shared);       // (and item pickups, design-shared-pickups-0143)
    CoopSave::SetGroupSaveOffer(o.group_save_offer);    // (design-rehost-newer-save-0153: on without the line)
    CoopPauseWorldMode::SetChoice(o.pause_world);       // (and the world runs in menus, row 299)
    CoopHvMode::SetChoice(o.hv);                        // (Heroes vs Villains)
    CoopRogueKits::SetChoice(o.trial_kit);              // (our own kit of a Trial run, a guest's too)
    if (o.name.empty() && !g_fallback_name.empty()) {
        o.name = g_fallback_name;
    }
    return o;
}

#ifdef _WIN32
namespace {
std::wstring Wide(const std::string& s) {
    if (s.empty()) {
        return {};
    }
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    std::wstring w(static_cast<std::size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), w.data(), n);
    return w;
}
std::string Narrow(const wchar_t* w) {
    const int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, nullptr, 0, nullptr, nullptr);
    if (n <= 1) {
        return {};
    }
    std::string s(static_cast<std::size_t>(n - 1), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w, -1, s.data(), n, nullptr, nullptr);
    return s;
}
}  // namespace
#endif

static_assert(kMaxClipboardChars > CoopMods::kMaxSettingValue, "a too-long paste must be seen as too long");
#ifndef _WIN32
static_assert(CoopClipboard::kMaxPasteBytes > CoopMods::kMaxSettingValue, "a too-long paste must be seen as too long");
#endif

#ifdef _WIN32
namespace {
// Another program (a chat app, a clipboard manager) may hold the clipboard for a moment: try for about half a second
// (Sleep(15) is one 15.6 ms timer tick or two). Only on the clipboard's own thread (coop_clipboard_jobs.h, coop_pause.cpp
// CopyThen / PasteThen): these waits held the menu's lock ~200 ms when they ran in the press (row 565).
bool OpenClipboardTrying() {
    for (int i = 0; i < 32; ++i) {
        if (OpenClipboard(nullptr) != 0) {
            return true;
        }
        Sleep(15);
    }
    return false;
}
}  // namespace
#endif

std::optional<std::string> ReadClipboard() {
    std::string out;
#ifdef _WIN32
    if (!OpenClipboardTrying()) {
        return std::nullopt;   // (said on the page: "another program had it open: press this again")
    }
    // Read no further than the block holds (a program may leave the text unterminated), and at most kMaxClipboardChars.
    if (HANDLE h = GetClipboardData(CF_UNICODETEXT)) {
        if (const auto* w = static_cast<const wchar_t*>(GlobalLock(h))) {
            const std::size_t room = std::min<std::size_t>(GlobalSize(h) / sizeof(wchar_t), kMaxClipboardChars);
            const std::wstring text(w, wcsnlen(w, room));
            GlobalUnlock(h);
            out = Narrow(text.c_str());
        }
    } else if (HANDLE a = GetClipboardData(CF_TEXT)) {   // only 8-bit text on it (some older programs)
        if (const auto* s = static_cast<const char*>(GlobalLock(a))) {
            out.assign(s, strnlen(s, std::min<std::size_t>(GlobalSize(a), kMaxClipboardChars)));
            GlobalUnlock(a);
        }
    }
    CloseClipboard();
#else
    // The one Linux reader (coop_clipboard_posix.cpp): wl-paste, else xclip, else xsel; nothing only when none is there.
    std::optional<std::string> got = CoopClipboard::Paste();
    if (!got) {
        return std::nullopt;
    }
    out = std::move(*got);
#endif
    return out.size() > 4096 ? out.substr(0, 4096) : out;
}

std::string ClipboardText() {
    return ReadClipboard().value_or(std::string());
}

bool SetClipboardText(const std::string& text) {
#ifdef _WIN32
    const std::wstring w = Wide(text);
    if (!OpenClipboardTrying()) {
        return false;
    }
    EmptyClipboard();
    bool ok = false;
    if (HGLOBAL h = GlobalAlloc(GMEM_MOVEABLE, (w.size() + 1) * sizeof(wchar_t))) {
        if (auto* p = static_cast<wchar_t*>(GlobalLock(h))) {
            std::memcpy(p, w.c_str(), (w.size() + 1) * sizeof(wchar_t));
            GlobalUnlock(h);
            ok = SetClipboardData(CF_UNICODETEXT, h) != nullptr;
        }
        if (!ok) {
            GlobalFree(h);
        }
    }
    CloseClipboard();
    return ok;
#else
    return CoopClipboard::Copy(text);
#endif
}

void SetCoopEnvironment(const CoopTitleMenu::Options& o) {
    for (const auto& [k, v] : o.Environment()) {
        CoopStartEnv::TheOwn().Note(k, std::getenv(k.c_str()) != nullptr);   // (ours: a restart leaves it out)
        SetEnv(k, v);
    }
}

// This PC's IPv4 addresses, as text (CoopTitleMenu::LanAddresses picks the ones a friend can use).
std::vector<std::string> LocalIpv4s() {
    std::vector<std::string> out;
    const auto add = [&out](const in_addr& a) {
        char text[INET_ADDRSTRLEN] = {};
        if (inet_ntop(AF_INET, &a, text, sizeof text) != nullptr) {
            out.emplace_back(text);
        }
    };
#ifdef _WIN32
    WSADATA wsa{};
    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) {
        return out;
    }
    char name[256] = {};
    addrinfo hints{};
    hints.ai_family = AF_INET;
    addrinfo* list = nullptr;
    if (gethostname(name, sizeof name - 1) == 0 && getaddrinfo(name, nullptr, &hints, &list) == 0) {
        for (const addrinfo* i = list; i != nullptr; i = i->ai_next) {
            if (i->ai_family == AF_INET && i->ai_addr != nullptr && i->ai_addrlen >= sizeof(sockaddr_in)) {
                add(reinterpret_cast<const sockaddr_in*>(i->ai_addr)->sin_addr);
            }
        }
        freeaddrinfo(list);
    }
    WSACleanup();
#else
    ifaddrs* list = nullptr;
    if (getifaddrs(&list) == 0) {
        for (const ifaddrs* i = list; i != nullptr; i = i->ifa_next) {
            if (i->ifa_addr != nullptr && i->ifa_addr->sa_family == AF_INET) {
                add(reinterpret_cast<const sockaddr_in*>(i->ifa_addr)->sin_addr);
            }
        }
        freeifaddrs(list);
    }
#endif
    return out;
}


std::vector<CoopTitleMenu::LocalCard> LocalCards() {
    std::vector<CoopTitleMenu::LocalCard> out;
    const auto text_of = [](const in_addr& a) {
        char text[INET_ADDRSTRLEN] = {};
        return inet_ntop(AF_INET, &a, text, sizeof text) != nullptr ? std::string(text) : std::string();
    };
#ifdef _WIN32
    ULONG size = 16 * 1024;
    std::vector<unsigned char> buf;
    ULONG r = ERROR_BUFFER_OVERFLOW;
    for (int tries = 0; tries < 3 && r == ERROR_BUFFER_OVERFLOW; ++tries) {
        buf.resize(size);
        r = GetAdaptersAddresses(AF_INET, GAA_FLAG_INCLUDE_GATEWAYS | GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST |
                                              GAA_FLAG_SKIP_DNS_SERVER,
                                 nullptr, reinterpret_cast<IP_ADAPTER_ADDRESSES*>(buf.data()), &size);
    }
    if (r != NO_ERROR) {
        for (const std::string& a : LocalIpv4s()) {   // the system did not say: addresses without card names
            out.push_back({a, {}, false});
        }
        return out;
    }
    for (auto* ad = reinterpret_cast<IP_ADAPTER_ADDRESSES*>(buf.data()); ad != nullptr; ad = ad->Next) {
        if (ad->OperStatus != IfOperStatusUp || ad->IfType == IF_TYPE_SOFTWARE_LOOPBACK) {
            continue;
        }
        std::string name = ad->FriendlyName != nullptr ? Narrow(ad->FriendlyName) : std::string();
        if (ad->Description != nullptr) {
            name += " | " + Narrow(ad->Description);
        }
        const bool gateway = ad->FirstGatewayAddress != nullptr;
        for (auto* u = ad->FirstUnicastAddress; u != nullptr; u = u->Next) {
            const sockaddr* sa = u->Address.lpSockaddr;
            if (sa != nullptr && sa->sa_family == AF_INET) {
                const std::string a = text_of(reinterpret_cast<const sockaddr_in*>(sa)->sin_addr);
                if (!a.empty()) {
                    out.push_back({a, name, gateway});
                }
            }
        }
    }
#else
    ifaddrs* list = nullptr;
    if (getifaddrs(&list) == 0) {
        for (const ifaddrs* i = list; i != nullptr; i = i->ifa_next) {
            if (i->ifa_addr != nullptr && i->ifa_addr->sa_family == AF_INET && (i->ifa_flags & IFF_UP) != 0 &&
                (i->ifa_flags & IFF_LOOPBACK) == 0) {
                const std::string a = text_of(reinterpret_cast<const sockaddr_in*>(i->ifa_addr)->sin_addr);
                if (!a.empty()) {
                    // Linux names no router per card here: the home row keeps the system's order.
                    out.push_back({a, i->ifa_name != nullptr ? i->ifa_name : "", false});
                }
            }
        }
        freeifaddrs(list);
    }
#endif
    return out;
}

std::optional<std::vector<CoopTitleMenu::LocalCard>> KeptLocalCards(std::uint64_t now_ms, bool prime) {
    static std::mutex mutex;
    static std::optional<std::vector<CoopTitleMenu::LocalCard>> kept;
    static std::uint64_t asked_ms = 0;
    static CoopOffFrame::Slot slot;   // (after the others: its end waits for a read still running, which uses them)
    std::lock_guard lock(mutex);
    const bool due = asked_ms == 0 || (!prime && now_ms - asked_ms >= kLocalCardsEveryMs);
    if (due && slot.Start([] {
            std::vector<CoopTitleMenu::LocalCard> got = LocalCards();
            std::lock_guard done(mutex);
            kept = std::move(got);
        })) {
        asked_ms = now_ms == 0 ? 1 : now_ms;
    }
    return kept;
}

}  // namespace CoopFiles
