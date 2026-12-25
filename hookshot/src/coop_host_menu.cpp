// CoopHostMenu (coop_host_menu.h): the "coop host" thread behind the menu's
// Host and Join.
#include "coop_host_menu.h"
#include "coop_off_frame.h"
#include "coop_steam_link.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <filesystem>
#include <fstream>
#include <span>
#include <utility>

#include <enet/enet.h>

#include "coop/net/bind_guard.hpp"
#include "coop/net/client.hpp"
#include "coop/net/pc_id.hpp"
#include "coop/protocol/difficulty.hpp"
#include "coop/protocol/join_password.hpp"
#include "coop/protocol/messages/player.hpp"
#include "host_service.hpp"
#include "join_helper.hpp"
#include "nat_net.hpp"
#include "options.hpp"
#include "relay.hpp"
#include "relay_link.hpp"
#include "session.hpp"

namespace CoopHostMenu {

std::uint8_t HostMaxPlayers(std::uint8_t asked) {
    if (asked == 0) {
        return coop::server::kDefaultMaxPlayers;
    }
    return asked < coop::protocol::kMaxPlayers ? asked : coop::protocol::kMaxPlayers;
}

coop::protocol::DifficultyChoice HostDifficulty(std::uint8_t code, std::uint16_t life, std::uint16_t damage,
                                                std::uint16_t enemies, bool no_scale,
                                                std::uint16_t boss_life, std::uint16_t boss_damage) {
    using coop::protocol::DifficultyPreset;
    coop::protocol::DifficultyChoice c;
    if (code == 0 || code > 4) return c;   // (Normal, scaled: an older caller's 0, or a code we do not know)
    c.auto_scale = !no_scale;
    c.preset = code == 1 ? DifficultyPreset::easy : code == 2 ? DifficultyPreset::normal
             : code == 3 ? DifficultyPreset::hard : DifficultyPreset::custom;
    // (a boss value of 0: as the enemies')
    c.custom = coop::protocol::clamp_difficulty(
        {life, damage, enemies, boss_life ? boss_life : life, boss_damage ? boss_damage : damage});
    return c;
}

namespace nat = coop::server::nat;

namespace {

constexpr std::size_t kMaxName = 16;
constexpr std::uint16_t kPortTries = 5;

// A field the caller's struct covers (its size says how much it set).
#define COOP_HAS(o, T, field) ((o)->size >= offsetof(T, field) + sizeof((o)->field))

std::string Text(const char* s) {
    return s == nullptr ? std::string() : std::string(s);
}

std::string Trim(std::string s) {
    const auto first = s.find_first_not_of(" \t\r\n");
    if (first == std::string::npos) {
        return {};
    }
    const auto last = s.find_last_not_of(" \t\r\n");
    return s.substr(first, last - first + 1);
}

} // namespace

int ProblemOf(coop::server::HostProblem p) {
    using coop::server::HostProblem;
    switch (p) {
    case HostProblem::kNoPassword: return HOS_COOP_PROBLEM_NO_PASSWORD;
    case HostProblem::kPortTaken: return HOS_COOP_PROBLEM_PORT_TAKEN;
    case HostProblem::kUpnp: return HOS_COOP_PROBLEM_UPNP_REFUSED;
    case HostProblem::kUpnpPortTaken: return HOS_COOP_PROBLEM_UPNP_PORT_TAKEN;
    case HostProblem::kRelay: return HOS_COOP_PROBLEM_RELAY_FAILED;
    case HostProblem::kNoInvite: return HOS_COOP_PROBLEM_NO_INVITE_CODE;
    case HostProblem::kSymmetric: return HOS_COOP_PROBLEM_SYMMETRIC_NAT;
    case HostProblem::kNone: break;
    }
    return HOS_COOP_PROBLEM_NONE;
}

namespace {

// Host thread rounds, ms: short, so Leave and pasted codes are quick.
constexpr std::uint32_t kRoundMs = 5;
constexpr long long kLateRoundMs = 1000;   // row 544: a server round this late is logged (RunHost)

} // namespace

std::optional<std::pair<std::uint16_t, std::string>> ParseTestHost(std::string_view text) {
    const std::size_t colon = text.find(':');
    if (colon == std::string_view::npos || colon == 0 || colon > 5) return std::nullopt;
    unsigned port = 0;
    for (const char c : text.substr(0, colon)) {
        if (c < '0' || c > '9') return std::nullopt;
        port = port * 10 + static_cast<unsigned>(c - '0');
    }
    const std::string_view password = text.substr(colon + 1);
    if (port == 0 || port > 65535 || password.empty() || password.size() > 64) return std::nullopt;
    for (const char c : password) {
        if (c < 0x21 || c > 0x7e) return std::nullopt;
    }
    return std::pair{static_cast<std::uint16_t>(port), std::string(password)};
}

bool MemoryLineDue(std::uint64_t now_ms, std::uint64_t& next_ms) {
    if (now_ms < next_ms) return false;
    next_ms = now_ms + kGameMemoryLineMs;
    return true;
}

bool MemoryHeapsOn() {
    static const bool on = [] {
        const char* v = std::getenv(kMemoryHeapsEnv);
        return v != nullptr && std::string_view(v) == "1";
    }();
    return on;
}

#ifdef _WIN32
namespace {

struct MemoryCounters {   // PROCESS_MEMORY_COUNTERS_EX
    DWORD cb;
    DWORD PageFaultCount;
    SIZE_T PeakWorkingSetSize, WorkingSetSize, QuotaPeakPagedPoolUsage, QuotaPagedPoolUsage,
        QuotaPeakNonPagedPoolUsage, QuotaNonPagedPoolUsage, PagefileUsage, PeakPagefileUsage, PrivateUsage;
};

std::string Mb(std::uint64_t bytes) {
    return std::to_string(bytes / (1024 * 1024)) + " MB";
}

// (kernel32's K32 names looked up by name: no psapi link, and builds whose headers lack them)
bool ReadCounters(MemoryCounters& c) {
    using MemoryInfo = BOOL(WINAPI*)(HANDLE, MemoryCounters*, DWORD);
    HMODULE kernel = GetModuleHandleW(L"kernel32.dll");
    const auto info = kernel ? reinterpret_cast<MemoryInfo>(
                                   reinterpret_cast<void*>(GetProcAddress(kernel, "K32GetProcessMemoryInfo")))
                             : nullptr;
    c = MemoryCounters{};
    c.cb = sizeof c;
    return info != nullptr && info(GetCurrentProcess(), &c, sizeof c);
}

} // namespace

std::string ProcessMemoryText() {
    // fps-spike-0121: counters only. No HeapSummary here: it walks a heap (about 170 ms at the game's 1.1 GB on the
    // gate PC) and, off the frame too, every such read froze all of the game's threads for 80-100 ms (one present over
    // 40 ms in each 5 s window that held a read; gate-hostmenu-309d7180). The heap split is ProcessHeapsText, opt-in.
    std::string out = "process:";
    MemoryCounters c;
    if (ReadCounters(c)) {
        out += " private " + Mb(c.PrivateUsage) + ", working set " + Mb(c.WorkingSetSize);
    } else {
        out += " (memory counters not read)";
    }
    using HandleCount = BOOL(WINAPI*)(HANDLE, PDWORD);
    HMODULE kernel = GetModuleHandleW(L"kernel32.dll");
    const auto count = kernel ? reinterpret_cast<HandleCount>(
                                    reinterpret_cast<void*>(GetProcAddress(kernel, "GetProcessHandleCount")))
                              : nullptr;
    DWORD handles = 0;
    if (count != nullptr && count(GetCurrentProcess(), &handles)) {
        out += ", handles " + std::to_string(handles);
    }
    return out;
}

std::string ProcessHeapsText() {
    // Row 271: every heap of the process (the C runtime's, which holds all of co-op's and Longshot's own allocations,
    // and the ones the graphics driver and other DLLs made), then what private holds outside them: memory taken
    // straight from Windows (Longshot's guest memory and Vulkan blocks, the driver's pipelines, thread stacks).
    // HeapSummary walks each heap: slow, and the game hitches while it runs (ProcessMemoryText).
    struct Summary {   // HEAP_SUMMARY
        DWORD cb;
        SIZE_T cbAllocated, cbCommitted, cbReserved, cbMaxReserve;
    };
    using HeapSummaryFn = BOOL(WINAPI*)(HANDLE, DWORD, Summary*);
    HMODULE kernel = GetModuleHandleW(L"kernel32.dll");
    const auto summary = kernel ? reinterpret_cast<HeapSummaryFn>(
                                      reinterpret_cast<void*>(GetProcAddress(kernel, "HeapSummary")))
                                : nullptr;
    if (summary == nullptr) {
        return "heaps: not read";
    }
    std::array<HANDLE, 256> heaps{};
    const DWORD n = GetProcessHeaps(static_cast<DWORD>(heaps.size()), heaps.data());
    std::uint64_t allocated = 0, committed = 0;
    for (DWORD i = 0; i < n && i < heaps.size(); ++i) {
        Summary s{};
        s.cb = sizeof s;
        if (summary(heaps[i], 0, &s)) {
            allocated += s.cbAllocated;
            committed += s.cbCommitted;
        }
    }
    std::string out = "all " + std::to_string(n) + " heaps: allocated " + Mb(allocated) + ", committed " + Mb(committed);
    MemoryCounters c;
    if (ReadCounters(c) && c.PrivateUsage != 0) {
        out += "; outside the heaps " + Mb(c.PrivateUsage > committed ? c.PrivateUsage - committed : 0);
    }
    return out;
}

std::optional<std::uint64_t> CommitFreeMb() {
    MEMORYSTATUSEX status{};
    status.dwLength = sizeof status;
    if (!GlobalMemoryStatusEx(&status)) {
        return std::nullopt;
    }
    return status.ullAvailPageFile / (1024 * 1024);
}
#else
std::optional<std::uint64_t> CommitFreeMb() {
    std::ifstream info("/proc/meminfo");
    std::string key;
    std::uint64_t value = 0, available = 0, swap_free = 0;
    bool have_available = false;
    std::string unit;
    while (info >> key >> value) {
        std::getline(info, unit);
        if (key == "MemAvailable:") {
            available = value;
            have_available = true;
        } else if (key == "SwapFree:") {
            swap_free = value;
        }
    }
    if (!have_available) {
        return std::nullopt;
    }
    return (available + swap_free) / 1024;
}

std::string ProcessMemoryText() {
    std::ifstream status("/proc/self/status");
    std::string line, out = "process:";
    while (std::getline(status, line)) {
        if (line.rfind("VmRSS:", 0) == 0 || line.rfind("VmSize:", 0) == 0 || line.rfind("RssAnon:", 0) == 0) {
            std::string value = line.substr(line.find(':') + 1);
            value.erase(0, value.find_first_not_of(" 	"));
            out += " " + line.substr(0, line.find(':')) + " " + value;
        }
    }
    return out == "process:" ? out + " (not read)" : out;
}

std::string ProcessHeapsText() {
    return "heaps: not read (Windows only)";
}
#endif

void CopyText(char* out, std::size_t size, const std::string& text) {
    if (size == 0) {
        return;
    }
    const std::size_t n = text.size() < size - 1 ? text.size() : size - 1;
    std::memcpy(out, text.data(), n);
    out[n] = '\0';
}

Menu::Menu(Hooks hooks) : hooks_(std::move(hooks)) {
    status_.size = sizeof status_;
    status_.state = HOS_COOP_IDLE;
}

Menu::~Menu() {
    Leave();
}

void Menu::Say(const std::string& text) const {
    if (hooks_.log) {
        hooks_.log(text);
    }
}

int Menu::State() const {
    std::lock_guard lock(mutex_);
    return status_.state;
}

void Menu::Status(HosCoopStatus* out) const {
    if (out == nullptr || out->size < sizeof(std::uint32_t)) {
        return;
    }
    HosCoopStatus copy;
    {
        std::lock_guard lock(mutex_);
        copy = status_;
    }
    const std::uint32_t size = out->size < sizeof copy ? out->size : static_cast<std::uint32_t>(sizeof copy);
    std::memcpy(out, &copy, size);
    out->size = size;
}

bool Menu::Busy(const char* what) {
    std::lock_guard lock(mutex_);
    if (status_.state == HOS_COOP_IDLE || status_.state == HOS_COOP_FAILED) {
        return false;
    }
    status_.problem = HOS_COOP_PROBLEM_ALREADY_RUNNING;
    CopyText(status_.message, sizeof status_.message,
             std::string("already ") + (status_.state == HOS_COOP_HOSTING ? "hosting" : "in a session") +
                 ": leave first, then " + what);
    return true;
}

void Menu::Fail(const std::string& why, int problem) {
    Say("coop: host: " + why);
    std::lock_guard lock(mutex_);
    status_.state = HOS_COOP_FAILED;
    status_.problem = problem;
    CopyText(status_.message, sizeof status_.message, why);
}

std::string Menu::NameOr(const char* given) const {
    std::string name = Trim(Text(given));
    if (name.empty() && hooks_.default_name) {
        name = hooks_.default_name();
    }
    return name.empty() ? std::string("Player") : name;
}

std::vector<nat::Addr> Menu::StunServers() const {
    if (hooks_.stun_servers) {
        return *hooks_.stun_servers;
    }
    std::vector<nat::Addr> out;
    for (const std::string& name : nat::default_stun_servers()) {
        if (auto a = nat::resolve(name, 3478)) {
            out.push_back(*a);
        } else {
            Say("coop: host: stun: cannot find " + name + " (no internet, or the name lookup failed)");
        }
    }
    return out;
}

int Menu::HostStart(const HosCoopHostOptions* o) {
    const bool loopback = loopback_next_.exchange(false);   // (LoopbackNextHost: this start only, refused or not)
    if (o == nullptr || o->size < sizeof(std::uint32_t)) {
        return 0;
    }
    std::lock_guard calls(calls_);
    if (Busy("host")) {
        return 0;
    }
    StopThread();  // a failed start's thread, if any
    HostJob job;
    job.loopback = loopback;
    job.name = NameOr(COOP_HAS(o, HosCoopHostOptions, name) ? o->name : nullptr);
    job.password = Trim(COOP_HAS(o, HosCoopHostOptions, password) ? Text(o->password) : std::string());
    job.port = COOP_HAS(o, HosCoopHostOptions, port) && o->port != 0 ? o->port : coop::protocol::kDefaultPort;
    job.upnp = COOP_HAS(o, HosCoopHostOptions, upnp) && o->upnp != 0;
    job.invite = COOP_HAS(o, HosCoopHostOptions, invite) && o->invite != 0;
    job.pvp = COOP_HAS(o, HosCoopHostOptions, pvp) && o->pvp != 0;
    job.party_wait = COOP_HAS(o, HosCoopHostOptions, party_wait) && o->party_wait != 0;
    if (COOP_HAS(o, HosCoopHostOptions, difficulty_enemies)) {   // (an older caller: automatic)
        job.difficulty = o->difficulty;
        job.difficulty_life = o->difficulty_life;
        job.difficulty_damage = o->difficulty_damage;
        job.difficulty_enemies = o->difficulty_enemies;
    }
    if (COOP_HAS(o, HosCoopHostOptions, difficulty_boss_damage)) {
        job.difficulty_boss_life = o->difficulty_boss_life;
        job.difficulty_boss_damage = o->difficulty_boss_damage;
    }
    if (COOP_HAS(o, HosCoopHostOptions, difficulty_no_scale)) {
        job.difficulty_no_scale = o->difficulty_no_scale == 1;
    }
    job.approve_joins = COOP_HAS(o, HosCoopHostOptions, approve_joins) && o->approve_joins != 0;
    // design-perma-ban-0144 Phase 2: on unless the host turned it off (0, every older caller: on).
    job.ask_new_players = !(COOP_HAS(o, HosCoopHostOptions, new_players_open) && o->new_players_open != 0);
    job.same_network_open = COOP_HAS(o, HosCoopHostOptions, same_network_open) && o->same_network_open != 0;
    job.relay_via = Trim(COOP_HAS(o, HosCoopHostOptions, relay_via) ? Text(o->relay_via) : std::string());
    job.relay_key = COOP_HAS(o, HosCoopHostOptions, relay_key) ? Text(o->relay_key) : std::string();
    job.relay_room = Trim(COOP_HAS(o, HosCoopHostOptions, relay_room) ? Text(o->relay_room) : std::string());
    job.relay_list = Trim(COOP_HAS(o, HosCoopHostOptions, relay_list) ? Text(o->relay_list) : std::string());
    job.max_players = HostMaxPlayers(COOP_HAS(o, HosCoopHostOptions, max_players) ? o->max_players : 0);
    if (COOP_HAS(o, HosCoopHostOptions, pose_upload_kbps)) {
        job.pose_upload_kbps = o->pose_upload_kbps;
    }
    if (job.name.size() > kMaxName) {
        Fail("the name is longer than 16 characters", HOS_COOP_PROBLEM_BAD_NAME);
        return 0;
    }
    job.public_game = COOP_HAS(o, HosCoopHostOptions, public_game) && o->public_game != 0;
    job.open_joins = job.public_game && COOP_HAS(o, HosCoopHostOptions, open_joins) && o->open_joins != 0;
    job.bans_file = COOP_HAS(o, HosCoopHostOptions, bans_file) ? Text(o->bans_file) : std::string();
    // Steam friends only (design-lobby-sections-0144 phase 2): the Steam link's lobby is the one door, so this PC's
    // other doors stay shut (RunHost binds 127.0.0.1). Local co-op's game 1 stays this-PC-only whatever it says.
    job.friends_only = !loopback && COOP_HAS(o, HosCoopHostOptions, friends_only) && o->friends_only != 0;
    if (job.friends_only) {
        if (!hooks_.steam_helper || hooks_.steam_helper().empty()) {
            Fail("Steam friends only needs Steam: turn on Settings > Use Steam (and the Steam link next to the co-op module)",
                 HOS_COOP_PROBLEM_STEAM);
            return 0;
        }
        job.public_game = false;   // (it wins over a public game: never listed, never the room's password)
        job.upnp = job.invite = job.same_network_open = false;
        job.relay_via.clear();
        job.relay_key.clear();
        job.relay_room.clear();
        job.relay_list.clear();
    }
    if (job.public_game) {
        // (HostServiceConfig::public_game: the relay only, the password the room's)
        if (job.relay_via.empty() || job.relay_room.empty()) {
            Fail("a public game needs the game list's server (Relay) and a room name", HOS_COOP_PROBLEM_RELAY_FAILED);
            return 0;
        }
        job.password = coop::protocol::public_join_password(job.relay_room);
        if (job.relay_list.empty()) job.relay_list = job.relay_room;
        job.upnp = job.invite = job.same_network_open = false;
    } else if (!job.password.empty() && coop::protocol::is_public_join_password(job.password)) {
        Fail("that join password is kept for public games; choose another one", HOS_COOP_PROBLEM_BAD_PASSWORD);
        return 0;
    }
    if (job.same_network_open && (job.upnp || job.invite || !job.relay_via.empty())) {
        // (as HostService::start: open online too, so this network's players need the password as well, audit B4;
        // the status says so, so the network line carries the password)
        job.same_network_open = false;
    }
    if (job.password.empty()) {
        job.password = nat::make_password();  // every session has one; the invite code carries it
    } else if (const char* why = coop::server::host_password_problem(job.password)) {
        Fail(std::string("the join password is ") + why, HOS_COOP_PROBLEM_BAD_PASSWORD);
        return 0;
    } else if (job.password.find(' ') != std::string::npos) {
        // The invite code cannot hold one (nat::make_invite), as Host.bat says.
        Fail("the join password has a space; use one without", HOS_COOP_PROBLEM_BAD_PASSWORD);
        return 0;
    }
    {
        std::lock_guard lock(mutex_);
        status_ = HosCoopStatus{};
        status_.size = sizeof status_;
        status_.state = HOS_COOP_STARTING;
        status_.same_network_open = job.same_network_open ? 1 : 0;   // (the lines for this network's players)
        status_.no_invite = job.invite ? 0 : 1;   // (owner8: no STUN round, so invite_done never comes)
        CopyText(status_.password, sizeof status_.password, job.password);
    }
    Launch([this, job = std::move(job)](const std::atomic<bool>& stop) mutable { RunHost(std::move(job), stop); });
    return 1;
}

void Menu::RunHost(HostJob job, const std::atomic<bool>& stop) {
    try {
        if (enet_initialize() != 0) {
            Fail("the network did not start (ENet)", HOS_COOP_PROBLEM_NETWORK);
            return;
        }
        struct EnetLife {
            ~EnetLife() { enet_deinitialize(); }
        } enet_life;
        coop::server::HostServiceConfig config;
        config.port = job.port;
        config.port_tries = kPortTries;
        config.bind = coop::net::test_bind();         // (none: all addresses; tests: 127.0.0.1)
        config.helper_bind = coop::net::test_bind();
        config.session.join_password = job.password;
        config.session.pvp = job.pvp;
        config.session.party_wait = job.party_wait;
        config.session.difficulty = HostDifficulty(job.difficulty, job.difficulty_life, job.difficulty_damage,
                                                   job.difficulty_enemies, job.difficulty_no_scale,
                                                   job.difficulty_boss_life, job.difficulty_boss_damage);
        config.session.approve_joins = job.approve_joins;
        // design-boss-sync-plus-0151 E1 fallback (as coop_server's): the stun hand-over of a steered boss back on.
        if (const char* v = std::getenv("LICHII_COOP_BOSS_STUN_HANDOVER"); v != nullptr && std::strcmp(v, "1") == 0) {
            config.session.boss_steered_stun_stays = false;
        }
        config.session.seed_gate = hooks_.seed_gate;
        config.session.same_network_open = job.same_network_open;
        config.session.max_players = job.max_players;
        config.session.pose_upload_bytes_per_second = job.pose_upload_kbps * 125u;
        config.max_connections = static_cast<std::size_t>(job.max_players) + 4;
        config.upnp = job.upnp;
        config.invite = job.invite;
        config.remember_friends = true;   // a friend who rejoins needs no new answer code
        if (job.invite) {
            config.stun_servers = StunServers();
        }
        config.stun_allow_private = hooks_.allow_private;
        config.relay_via = job.relay_via;
        config.relay_key = job.relay_key;
        config.relay_room = job.relay_via.empty() ? std::string() : job.relay_room;
        config.relay_list = config.relay_room.empty() ? std::string() : job.relay_list;   // (the public list: opt-in)
        config.public_game = job.public_game;
        config.public_open_joins = job.open_joins;   // (else start() holds a public game's joiners for the host)
        // design-perma-ban-0144: the host's id and kept ban list beside coop.ini (HosCoopHostOptions::bans_file names
        // the old coop-bans.txt there, read once): in force from the start. This PC's id is read here, at Host only.
        coop::server::KeptBans bans = coop::server::open_kept_bans(job.bans_file, coop::server::today_utc());
        if (!bans.note.empty()) Say("coop: host: bans: " + bans.note);
        coop::server::save_kept_bans(bans);
        config.session.host_identity = bans.identity;
        config.session.ban_list = bans.list;
        config.session.known_players = bans.known;   // (Phase 2: coop-known.txt beside it)
        config.session.ask_new_players = job.ask_new_players;
        config.session.own_pc = coop::net::this_pc().parts_for(bans.identity->public_key());
        Say("coop: host: PC id: " + std::to_string(config.session.own_pc.size()) + " parts; ban list: " +
            std::to_string(bans.list->bans()) + " kept");
        config.counts = false;  // the game's log need not have them every 5 s
        config.log_invite = false;  // it holds the join password; the menu shows it
        config.log = [this](const std::string& text) { Say("coop: host: " + text); };
        bool local_only = false;   // (no Steam link: only this PC's games join)
        if (job.friends_only) {
            // Steam friends only: 127.0.0.1, so only this PC's programs reach the server: its own games (split screen)
            // and the Steam link, whose door lets in the host's Steam friends alone. The link still starts (not local_only).
            config.bind = 0x7F000001u;
            config.helper_bind = 0x7F000001u;
            Say("coop: host: Steam friends only: listening on 127.0.0.1; friends come in through Steam");
        }
        if (const char* test = std::getenv(kTestHostEnv); test != nullptr && ParseTestHost(test)) {
            // The autotest's in-game host (ParseTestHost): its listener on 127.0.0.1 only, as every test listener.
            local_only = true;
            config.bind = 0x7F000001u;
            Say("coop: host: test host (LICHII_COOP_TEST_HOST): listening on 127.0.0.1 only");
        } else if (job.loopback) {
            // Local co-op's game 1 (kLocalHostEnv, LoopbackNextHost): the games of this PC only, this host alone.
            local_only = true;
            config.bind = 0x7F000001u;
            Say("coop: host: local co-op (OOT_COOP_LOCAL_HOST): listening on 127.0.0.1 only, for this PC's games");
        }
        coop::server::HostService host(config);
        std::string why;
        if (!host.start(why)) {
            Fail(why, host.port_failed() ? HOS_COOP_PROBLEM_PORT_TAKEN : HOS_COOP_PROBLEM_NO_PASSWORD);
            return;
        }
        const std::uint16_t port = host.port();
        {
            std::lock_guard lock(mutex_);
            status_.state = HOS_COOP_HOSTING;
            status_.port = port;
        }
        bool connected = false;
        if (hooks_.connect) {
            connected = hooks_.connect(Target{"127.0.0.1", port, job.name, job.password, /*own=*/true});
            if (!connected) {
                std::lock_guard lock(mutex_);
                status_.problem = HOS_COOP_PROBLEM_CLIENT_FAILED;
                CopyText(status_.message, sizeof status_.message,
                         "the server runs, but this game's co-op did not start (see the log)");
            }
        }
        // The Steam link (design-steam-relay-0144): a Steam code for friends with Steam, beside the other ways in.
        // Each Steam player reaches this server from its own 127.0.0.1 port of the link, as relay guests do.
        std::unique_ptr<CoopSteamLink::Helper> steam;
        const bool friends_only = job.friends_only && !local_only;   // (a test host stays this PC's)
        std::string stop_why;   // (Steam friends only whose link failed before READY: hosting ends with this)
        if (!local_only && hooks_.steam_helper) {
            if (std::string program = hooks_.steam_helper(); !program.empty()) {
                steam = std::make_unique<CoopSteamLink::Helper>(std::move(program), hooks_.steam_spawn);
                std::string why;
                const bool started = steam->Start(why);
                if (started) {
                    // (design-lobby-sections-0144: a public game's room in its lobby, so a Steam friend joins it from
                    // Friends with the room's public password, never typed; "-" for any other game)
                    const bool room = job.public_game && !job.relay_room.empty() &&
                                      job.relay_room.find(' ') == std::string::npos;
                    steam->Send("HOST " + std::to_string(port) +
                                (friends_only ? " friendsonly " : job.public_game ? " public " : " friends ") +
                                std::to_string(coop::protocol::kProtocolVersion) + " " +
                                (room ? job.relay_room : std::string("-")) + " " + job.name);
                } else {
                    Say("coop: host: Steam: off (" + why + ")");
                    steam.reset();
                    if (friends_only) stop_why = "Steam: " + why;
                }
                std::lock_guard lock(mutex_);
                status_.steam_state = static_cast<std::uint8_t>(started ? HOS_COOP_STEAM_STARTING : HOS_COOP_STEAM_FAILED);
            }
        }
        // Row 544: the server never waits behind the game's own threads (coop::net::raise_network_thread_priority), and
        // a round that began a second or more late is logged: the players' "nothing heard" drops then name this thread.
        if (coop::net::raise_network_thread_priority()) {
            Say("coop: host: the server's thread is at the game's highest thread priority");
        }
        if (friends_only && !steam && stop_why.empty()) stop_why = "Steam friends only needs the Steam link";
        bool steam_ready = false;
        auto round_at = std::chrono::steady_clock::now();
        auto memory_said = std::chrono::steady_clock::now();
        CoopOffFrame::Slot memory_read;   // row 292: the process's memory read off the service loop (counters only)
        while (!stop && stop_why.empty()) {
            {
                const auto now = std::chrono::steady_clock::now();
                const auto late =
                    std::chrono::duration_cast<std::chrono::milliseconds>(now - std::exchange(round_at, now)).count();
                if (late >= kLateRoundMs) {
                    // fix-net-stall-drop-0143: a warning, so the problem report names the host's own stall.
                    const std::string line = "coop: host: the server's thread ran " + std::to_string(late) +
                                             " ms late (a long load or a busy PC held it up)";
                    if (hooks_.warn) {
                        hooks_.warn(line);
                    } else {
                        Say(line);
                    }
                }
            }
            host.service(kRoundMs);
            // Row 260: what the host holds, every 30 s (the host's game only; a run reads the trend from the log).
            if (const auto now = std::chrono::steady_clock::now();
                now - memory_said >= std::chrono::milliseconds(kMemoryLineMs)) {
                memory_said = now;
                memory_read.Start([this, server = host.memory_line()] {
                    Say("coop: host: memory: " + ProcessMemoryText() + "; " + server);
                });
            }
            coop::server::save_kept_bans(bans);   // (a ban made, linked or lifted: kept for next time)
            std::deque<std::string> pasted;
            std::optional<std::string> new_password;
            {
                std::lock_guard lock(mutex_);
                pasted.swap(answers_);
                new_password.swap(new_password_);
            }
            if (new_password) {   // (the host's new join password: new joins need it, players in stay in)
                std::string why;
                const bool ok = host.set_join_password(*new_password, why);
                if (ok && hooks_.password_changed) {
                    hooks_.password_changed(*new_password);   // (our own game, if it reconnects, proves the new one)
                }
                std::lock_guard lock(mutex_);
                if (ok) {
                    job.password = *new_password;
                    CopyText(status_.password, sizeof status_.password, *new_password);
                    status_.problem = HOS_COOP_PROBLEM_NONE;
                    CopyText(status_.message, sizeof status_.message,
                             "new join password is set");   // (one line of the list)
                } else {
                    status_.problem = HOS_COOP_PROBLEM_BAD_PASSWORD;
                    CopyText(status_.message, sizeof status_.message, "join password not changed: " + why);
                }
            }
            for (const std::string& code : pasted) {
                const nat::CodeError e = host.add_answer(code);
                std::lock_guard lock(mutex_);
                status_.problem = e == nat::CodeError::kOk ? HOS_COOP_PROBLEM_NONE : HOS_COOP_PROBLEM_BAD_CODE;
                CopyText(status_.message, sizeof status_.message,
                         e == nat::CodeError::kOk ? std::string("answer code taken: connecting to your friend")
                                                  : "answer code not used: " + nat::explain(e));
            }
            if (steam) {
                for (const std::string& line : steam->Service(0)) {
                    // Steam guest links (design-steam-relay-0144 phase 5): which 127.0.0.1 port is which Steam player.
                    std::uint16_t peer_port = 0;
                    std::uint64_t member = 0;
                    if (CoopSteamLink::ParsePeerLine(line, peer_port, member)) host.set_steam_member(peer_port, member);
                    // Steam ways (design-direct-connection-0144): the host's own Steam id, for the guests' STEAM_PATH.
                    if (line.rfind("ME ", 0) == 0) host.set_steam_host(std::strtoull(line.c_str() + 3, nullptr, 10));
                    if (line.rfind("READY ", 0) == 0) steam_ready = true;
                    if (!SteamHostLine(line)) {
                        host.set_steam_member(0, 0);   // (its ports are nobody's now; Steam guest links end)
                        host.set_steam_host(0);        // (every Steam way withdrawn)
                        steam.reset();
                        if (friends_only && !steam_ready) {
                            // (before READY: no door was ever open; hosting stops with the link's reason)
                            stop_why = "Steam: " + (line.rfind("FAIL ", 0) == 0 ? line.substr(5)
                                                                                 : std::string("the Steam link ended"));
                        } else if (friends_only) {
                            // (after READY: the game goes on for those in it; the one door is shut)
                            std::lock_guard lock(mutex_);
                            CopyText(status_.message, sizeof status_.message,
                                     "Steam stopped: host again to let friends in");
                        }
                        break;
                    }
                }
            }
            // Steam ways: who the host's helper takes without its lobby (players in the server who said STEAM_HERE).
            for (const auto& order : host.take_steam_orders()) {
                if (steam) steam->Send((order.expect ? "EXPECT " : "FORGET ") + std::to_string(order.member));
            }
            const coop::server::HostStatus s = host.status();
            std::lock_guard lock(mutex_);
            status_.players = static_cast<std::uint16_t>(s.players);
            status_.stream_kbps = s.stream_kbps;
            status_.invite_done = s.invite_done ? 1 : 0;
            status_.upnp_open = s.upnp_open ? 1 : 0;
            CopyText(status_.invite, sizeof status_.invite, s.invite);
            CopyText(status_.relay_code, sizeof status_.relay_code, s.relay_code);
            CopyText(status_.relay_room, sizeof status_.relay_room, s.relay_room);
            if (!s.message.empty() && status_.message[0] == '\0') {
                CopyText(status_.message, sizeof status_.message, s.message);
                status_.problem = ProblemOf(s.problem);
            }
        }
        // Our own game says goodbye first, while the server still listens.
        if (connected && hooks_.disconnect) {
            hooks_.disconnect();
            const auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(200);
            while (std::chrono::steady_clock::now() < until) {
                host.service(kRoundMs);
            }
        }
        steam.reset();   // (QUIT: its lobby closes, its Steam guests are told)
        host.stop();
        if (!stop_why.empty()) Fail(stop_why, HOS_COOP_PROBLEM_STEAM);
    } catch (const std::exception& e) {
        Fail(std::string("the co-op host stopped: ") + e.what(), HOS_COOP_PROBLEM_INTERNAL);
    }
}

int Menu::Join(const HosCoopJoinOptions* o, const std::string& asker) {
    if (o == nullptr || o->size < sizeof(std::uint32_t)) {
        return 0;
    }
    std::lock_guard calls(calls_);
    if (Busy("join")) {
        return 0;
    }
    StopThread();
    const std::string name = NameOr(COOP_HAS(o, HosCoopJoinOptions, name) ? o->name : nullptr);
    const std::string target = Trim(COOP_HAS(o, HosCoopJoinOptions, target) ? Text(o->target) : std::string());
    std::string password = Trim(COOP_HAS(o, HosCoopJoinOptions, password) ? Text(o->password) : std::string());
    if (name.size() > kMaxName) {
        Fail("the name is longer than 16 characters", HOS_COOP_PROBLEM_BAD_NAME);
        return 0;
    }
    if (target.empty()) {
        Fail("paste the invite code the host sent you, or type the host's address", HOS_COOP_PROBLEM_NO_TARGET);
        return 0;
    }
    {
        std::lock_guard lock(mutex_);
        status_ = HosCoopStatus{};
        status_.size = sizeof status_;
        status_.state = HOS_COOP_STARTING;
    }
    // A Steam code (design-steam-relay-0144): the Steam link enters the host's lobby; the game connects to its port.
    if (CoopSteamLink::IsSteamCode(target)) {
        if (password.empty()) {
            Fail("type the join password the host sent you (every session has one)", HOS_COOP_PROBLEM_NO_PASSWORD);
            return 0;
        }
        if (const char* why = coop::server::password_problem(password)) {
            Fail(std::string("the join password is ") + why, HOS_COOP_PROBLEM_BAD_PASSWORD);
            return 0;
        }
        std::string program = hooks_.steam_helper ? hooks_.steam_helper() : std::string();
        if (program.empty()) {
            Fail("a Steam code needs Steam: turn on Settings > Use Steam (and the Steam link next to the co-op module)",
                 HOS_COOP_PROBLEM_STEAM);
            return 0;
        }
        SteamJoinJob job{name, password, target, std::move(program)};
        Launch([this, job = std::move(job)](const std::atomic<bool>& stop) mutable { RunSteamJoin(std::move(job), stop); });
        return 1;
    }
    const nat::InviteRead invite = nat::read_invite(target);
    // Tests host on 127.0.0.1, which an invite code never holds otherwise.
    const bool loopback_ok = hooks_.allow_private && invite.error == nat::CodeError::kNotPublic;
    if (invite.error == nat::CodeError::kOk || loopback_ok) {
        JoinJob job{name, invite.invite.password, invite.invite.host};
        Launch([this, job = std::move(job)](const std::atomic<bool>& stop) mutable { RunJoin(std::move(job), stop); });
        return 1;
    }
    if (invite.error != nat::CodeError::kNotACode) {
        Fail("invite code not used: " + nat::explain_invite(invite.error), HOS_COOP_PROBLEM_BAD_CODE);
        return 0;
    }
    // Through a relay (issue 261): "<join code or room>@relay[:port]". The relay lets this PC's address in
    // (Join.bat's relay-join.ps1 does the same), then the game connects to the relay with the host's password.
    if (auto relay_join = coop::server::relay::parse_relay_join(target)) {
        if (password.empty()) {
            Fail("type the join password the host sent you (every session has one)", HOS_COOP_PROBLEM_NO_PASSWORD);
            return 0;
        }
        if (const char* why = coop::server::password_problem(password)) {
            Fail(std::string("the join password is ") + why, HOS_COOP_PROBLEM_BAD_PASSWORD);
            return 0;
        }
        RelayJoinJob job{name, password, std::move(relay_join->code), std::move(relay_join->room),
                         std::move(relay_join->relay_host), relay_join->relay_port, asker};
        Launch([this, job = std::move(job)](const std::atomic<bool>& stop) mutable {
            RunRelayJoin(std::move(job), stop);
        });
        return 1;
    }
    // A plain address: this game connects there itself.
    // The name lookup needs the sockets started (WSAStartup on Windows). It blocks (~2.7 s for a name no PC has):
    // CoopPause's Join looks a name up on its own thread first and gives this an address (rows 1046, 980, 833).
    std::optional<nat::Addr> where;
    if (enet_initialize() == 0) {
        where = nat::resolve(target, coop::protocol::kDefaultPort);
        enet_deinitialize();
    }
    if (!where) {
        Fail("'" + target + "' is neither an invite code nor an address this PC can find", HOS_COOP_PROBLEM_NO_TARGET);
        return 0;
    }
    // A game on this network with no password typed: the same-network key (docs/protocol.md "Same network"), which
    // its host takes from a private address when it lets the same network in without the password.
    if (password.empty() && coop::server::is_same_network(where->ip)) {
        password = std::string(coop::protocol::kSameNetworkPassword);
    }
    if (password.empty()) {
        Fail("type the join password the host sent you (every session has one)", HOS_COOP_PROBLEM_NO_PASSWORD);
        return 0;
    }
    if (const char* why = coop::server::password_problem(password)) {
        Fail(std::string("the join password is ") + why, HOS_COOP_PROBLEM_BAD_PASSWORD);
        return 0;
    }
    const std::string host = coop::server::show_ipv4(where->ip);
    // No thread here: a session still ending (LeaveSoon) says its own goodbye (hooks_.disconnect) first, or that
    // goodbye would stop the client this connect starts. Only a switch from a session straight to a plain address
    // waits here, for what is left of the old one's goodbye.
    Reap();
    Target direct{host, where->port, name, password};
    direct.first_way = coop::server::is_same_network(where->ip) ? "LAN" : "straight";   // (Steam ways' line)
    if (!hooks_.connect || !hooks_.connect(direct)) {
        Fail("this game's co-op did not start (see the log)", HOS_COOP_PROBLEM_CLIENT_FAILED);
        return 0;
    }
    direct_connected_ = true;
    std::lock_guard lock(mutex_);
    ++session_;   // (an ended session's Settle leaves this one alone)
    status_.state = HOS_COOP_CONNECTED;
    status_.port = where->port;
    return 1;
}

void Menu::RunJoin(JoinJob job, const std::atomic<bool>& stop) {
    // Row 544: this thread carries every packet of the session between the game and the host (the join helper), so it
    // waits behind the game's threads no more than the game's own pump does (coop::net::raise_network_thread_priority).
    coop::net::raise_network_thread_priority();
    try {
        if (enet_initialize() != 0) {
            Fail("the network did not start (ENet)", HOS_COOP_PROBLEM_NETWORK);
            return;
        }
        struct EnetLife {
            ~EnetLife() { enet_deinitialize(); }
        } enet_life;
        nat::JoinConfig config;
        config.host = job.host;
        config.password = job.password;
        config.stun_servers = StunServers();
        config.game_port = hooks_.helper_port;
        config.bind = coop::net::test_bind();   // (none: all addresses; tests: 127.0.0.1)
        config.direct_ms = hooks_.direct_ms;
        if (hooks_.client_id) {
            if (const std::string id = hooks_.client_id(); !id.empty()) {
                const RejoinId r = RejoinIds(id, job.password, job.host);
                config.nonce = r.nonce;
                config.public_port = r.public_port;
            }
        }
        // The answer code goes to the menu (status.answer), not the log.
        config.log = [this](const std::string& text) {
            if (text.rfind("answer code: ", 0) != 0) {
                Say("coop: join: " + text);
            }
        };
        nat::JoinHelper helper(config);
        std::string why;
        if (!helper.start(why)) {
            // Another game's join helper (or an older kit's Join.bat window) may have the port.
            Fail(why + " (is another co-op window open? close it, then press Join again)", HOS_COOP_PROBLEM_HELPER_PORT_TAKEN);
            return;
        }
        {
            std::lock_guard lock(mutex_);
            status_.state = HOS_COOP_JOINING;
        }
        bool connected = false;
        while (!stop) {
            helper.service(kRoundMs);
            const nat::JoinState state = helper.state();
            if (state == nat::JoinState::kOpen && !connected) {
                connected = true;
                Target target{"127.0.0.1", helper.game_port(), job.name, job.password};
                target.first_way = helper.direct() ? "straight" : "punched";   // (Steam ways' line)
                const bool ok = hooks_.connect && hooks_.connect(target);
                std::lock_guard lock(mutex_);
                status_.state = ok ? HOS_COOP_CONNECTED : HOS_COOP_FAILED;
                status_.problem = ok ? HOS_COOP_PROBLEM_NONE : HOS_COOP_PROBLEM_CLIENT_FAILED;
                status_.port = job.host.port;
                CopyText(status_.answer, sizeof status_.answer, "");
                CopyText(status_.message, sizeof status_.message,
                         ok ? std::string(helper.direct() ? "the host answered: connecting"
                                                          : "the host's punches came through: connecting")
                            : std::string("this game's co-op did not start (see the log)"));
                if (!ok) {
                    connected = false;
                    break;
                }
            } else if (state == nat::JoinState::kWaitingForHost) {
                std::lock_guard lock(mutex_);
                if (helper.no_way() && status_.problem != HOS_COOP_PROBLEM_NO_WAY) {   // row 209
                    status_.problem = HOS_COOP_PROBLEM_NO_WAY;
                    CopyText(status_.message, sizeof status_.message,
                             "still no way in after 3 minutes: if the host pasted the answer code, both routers are strict or CGNAT: join over a VPN network");
                }
                if (status_.state != HOS_COOP_WAIT_HOST) {
                    status_.state = HOS_COOP_WAIT_HOST;
                    CopyText(status_.answer, sizeof status_.answer, helper.answer_code());
                    CopyText(status_.message, sizeof status_.message,
                             "the host's PC did not answer directly: send the host this ANSWER CODE; they paste "
                             "it into their game");
                }
            }
        }
        if (connected && hooks_.disconnect) {
            hooks_.disconnect();
            // The goodbye goes through the helper: a few more rounds.
            const auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(200);
            while (std::chrono::steady_clock::now() < until) {
                helper.service(kRoundMs);
            }
        }
        helper.stop();
    } catch (const std::exception& e) {
        Fail(std::string("the co-op join helper stopped: ") + e.what(), HOS_COOP_PROBLEM_INTERNAL);
    }
}

void RelayWrongAsks::Prune(std::uint64_t now_ms) {
    while (!asks_.empty() && now_ms - asks_.front().first >= kWindowMs) asks_.pop_front();
}

void RelayWrongAsks::Add(std::uint64_t now_ms, const std::string& code, const std::string& room) {
    std::lock_guard lock(mutex_);
    Prune(now_ms);
    if (!code.empty()) asks_.emplace_back(now_ms, "c" + code);
    if (!room.empty()) asks_.emplace_back(now_ms, "r" + coop::server::relay::room_key(room));
}

std::string RelayWrongAsks::LockoutLine(std::uint64_t now_ms) {
    std::lock_guard lock(mutex_);
    Prune(now_ms);
    std::vector<std::string> different;
    for (const auto& ask : asks_) {
        if (std::find(different.begin(), different.end(), ask.second) == different.end()) different.push_back(ask.second);
    }
    return "relay lockout: this game sent " + std::to_string(asks_.size()) + " wrong asks (" +
           std::to_string(different.size()) + " different) in the last 10 minutes";
}

void Menu::NoteWrongAsk(bool unknown, bool locked_out, const std::string& code, const std::string& room) {
    const auto now_ms = static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
                                                       std::chrono::steady_clock::now().time_since_epoch())
                                                       .count());
    if (unknown) wrong_asks_.Add(now_ms, code, room);
    if (locked_out) Say("coop: join: " + wrong_asks_.LockoutLine(now_ms));
}

void Menu::RunRelayJoin(RelayJoinJob job_in, const std::atomic<bool>& stop) {
    namespace relay = coop::server::relay;
    struct {
        std::string name, password;
        relay::RelayJoin join;
    } job{std::move(job_in.name), std::move(job_in.password),
          relay::RelayJoin{std::move(job_in.code), std::move(job_in.room), std::move(job_in.relay_host), job_in.relay_port}};
    coop::net::raise_network_thread_priority();   // row 544: the direct way's join helper runs here (RunJoin)
    try {
        if (enet_initialize() != 0) {
            Fail("the network did not start (ENet)", HOS_COOP_PROBLEM_NETWORK);
            return;
        }
        struct EnetLife {
            ~EnetLife() { enet_deinitialize(); }
        } enet_life;
        {
            std::lock_guard lock(mutex_);
            status_.state = HOS_COOP_JOINING;
            CopyText(status_.message, sizeof status_.message, "asking the relay " + job.join.relay_host + " to let this game in");
        }
        ENetAddress at{};
        if (enet_address_set_host(&at, job.join.relay_host.c_str()) != 0) {
            Fail("cannot find the relay " + job.join.relay_host + " (is the name right, and is this PC online?)",
                 HOS_COOP_PROBLEM_NO_TARGET);
            return;
        }
        at.port = job.join.relay_port;
        if (TryRelayDirect(RelayJoinJob{job.name, job.password, job.join.code, job.join.room, job.join.relay_host,
                                        job.join.relay_port, job_in.asker},
                           at.host, at.port, stop) ||
            stop) {
            return;
        }
        {
            std::lock_guard lock(mutex_);
            CopyText(status_.message, sizeof status_.message, "asking the relay " + job.join.relay_host + " to let this game in");
        }
        const auto result = relay::lookup_on_relay(at, job.join, [&stop] { return stop.load(); }, coop::net::test_bind());
        if (stop) {
            return;
        }
        Say("coop: join: " + relay::lookup_text(result, job.join) + " (asked by " + job_in.asker + ")");
        NoteWrongAsk(result == relay::LookupResult::kUnknown, result == relay::LookupResult::kSlowDown, job.join.code,
                     job.join.room);
        if (result != relay::LookupResult::kOk) {
            if (result == relay::LookupResult::kUnknown || result == relay::LookupResult::kSlowDown) ++relay_no_game_;
            Fail(relay::lookup_text(result, job.join), HOS_COOP_PROBLEM_RELAY_JOIN);
            return;
        }
        Target target{relay::address_text(at.host), at.port, job.name, job.password};
        target.first_way = "room";   // (Steam ways' line)
        const bool ok = hooks_.connect && hooks_.connect(target);
        {
            std::lock_guard lock(mutex_);
            status_.state = ok ? HOS_COOP_CONNECTED : HOS_COOP_FAILED;
            status_.problem = ok ? HOS_COOP_PROBLEM_NONE : HOS_COOP_PROBLEM_CLIENT_FAILED;
            status_.port = at.port;
            CopyText(status_.message, sizeof status_.message,
                     ok ? relay::lookup_text(result, job.join) : std::string("this game's co-op did not start (see the log)"));
        }
        if (!ok) {
            return;
        }
        // Joined: this thread keeps the session's sockets started until Leave.
        while (!stop) {
            std::this_thread::sleep_for(std::chrono::milliseconds(kRoundMs));
        }
        if (hooks_.disconnect) {
            hooks_.disconnect();
        }
    } catch (const std::exception& e) {
        Fail(std::string("the relay join stopped: ") + e.what(), HOS_COOP_PROBLEM_INTERNAL);
    }
}

bool Menu::SteamHostLine(const std::string& line) {
    const std::size_t space = line.find(' ');
    const std::string head = line.substr(0, space);
    const std::string rest = space == std::string::npos ? std::string() : line.substr(space + 1);
    if (head == "READY") {
        {
            std::lock_guard lock(mutex_);
            CopyText(status_.steam_code, sizeof status_.steam_code, rest);
            status_.steam_state = HOS_COOP_STEAM_READY;
        }
        Say("coop: host: Steam: ready; friends with Steam join with the Steam code (no address is shared)");
    } else if (head == "FAIL" || head == "BYE") {
        {
            std::lock_guard lock(mutex_);
            CopyText(status_.steam_code, sizeof status_.steam_code, "");
            status_.steam_state = HOS_COOP_STEAM_FAILED;
        }
        Say("coop: host: Steam: off (" + (rest.empty() ? std::string("the Steam link ended") : rest) + ")");
        return false;
    } else if (head == "PEER") {
        // "<n> in|out" only: the port and the Steam member id stay out of the log.
        const std::size_t second = rest.find(' ');
        const std::size_t third = second == std::string::npos ? std::string::npos : rest.find(' ', second + 1);
        Say("coop: host: Steam: player link " + rest.substr(0, third));
    } else if (head == "PING") {
        Say("coop: host: Steam: round trip to Steam player " + rest + " ms");
    } else if (head == "RELAY") {
        Say("coop: host: Steam relays: " + rest);
    }
    return true;
}

void Menu::RunSteamJoin(SteamJoinJob job, const std::atomic<bool>& stop) {
    // Row 544: as RunJoin, this thread's helper carries the session's packets (here through another process).
    coop::net::raise_network_thread_priority();
    try {
        if (enet_initialize() != 0) {
            Fail("the network did not start (ENet)", HOS_COOP_PROBLEM_NETWORK);
            return;
        }
        struct EnetLife {
            ~EnetLife() { enet_deinitialize(); }
        } enet_life;
        CoopSteamLink::Helper steam(job.program, hooks_.steam_spawn);
        std::string why;
        if (!steam.Start(why)) {
            Fail("Steam: " + why, HOS_COOP_PROBLEM_STEAM);
            return;
        }
        steam.Send("JOIN " + job.code + " " + std::to_string(coop::protocol::kProtocolVersion));
        {
            std::lock_guard lock(mutex_);
            status_.state = HOS_COOP_JOINING;
            CopyText(status_.message, sizeof status_.message, "asking the host's game through Steam");
        }
        Say("coop: join: through Steam (no address is shared)");
        bool connected = false;
        while (!stop) {
            for (const std::string& line : steam.Service(kRoundMs)) {
                std::uint16_t port = 0, link_port = 0;
                if (!connected && CoopSteamLink::ParseOpenLine(line, port, link_port)) {
                    Target target{"127.0.0.1", port, job.name, job.password};
                    target.steam_link_port = link_port;   // (Steam guest links; 0: an older helper)
                    target.by_steam = true;               // (Steam ways: its only way; no second helper)
                    target.first_way = "Steam";
                    const bool ok = hooks_.connect && hooks_.connect(target);
                    if (!ok) {
                        Fail("this game's co-op did not start (see the log)", HOS_COOP_PROBLEM_CLIENT_FAILED);
                        return;
                    }
                    connected = true;
                    std::lock_guard lock(mutex_);
                    status_.state = HOS_COOP_CONNECTED;
                    status_.problem = HOS_COOP_PROBLEM_NONE;
                    status_.port = static_cast<std::uint16_t>(port);
                    CopyText(status_.message, sizeof status_.message, "joined through Steam: connecting");
                } else if (line.rfind("FAIL ", 0) == 0 || line == "BYE") {
                    if (connected && hooks_.disconnect) {
                        hooks_.disconnect();
                    }
                    Fail("Steam: " + (line == "BYE" ? std::string("the Steam link ended") : line.substr(5)),
                         HOS_COOP_PROBLEM_STEAM);
                    return;
                } else if (line.rfind("PING host ", 0) == 0) {
                    Say("coop: join: Steam: round trip to the host " + line.substr(10) + " ms");
                } else if (line.rfind("RELAY ", 0) == 0) {
                    Say("coop: join: Steam relays: " + line.substr(6));
                }
            }
        }
        if (connected && hooks_.disconnect) {
            hooks_.disconnect();
            // The goodbye goes out through the link: a few more rounds before it is told to quit.
            const auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(200);
            while (std::chrono::steady_clock::now() < until) {
                steam.Service(kRoundMs);
            }
        }
        steam.Stop();
    } catch (const std::exception& e) {
        Fail(std::string("the Steam link stopped: ") + e.what(), HOS_COOP_PROBLEM_INTERNAL);
    }
}

bool Menu::TryRelayDirect(const RelayJoinJob& job, std::uint32_t relay_host, std::uint16_t relay_port,
                          const std::atomic<bool>& stop) {
    namespace relay = coop::server::relay;
    // A public game's password is the room's (anyone may know it): its host takes no answer codes, and this game's
    // address stays with the relay, as the public list promises.
    if (coop::protocol::is_public_join_password(job.password) || job.password.empty()) {
        return false;
    }
    const relay::RelayJoin join{job.code, job.room, job.relay_host, job.relay_port};
    ENetAddress at{};
    at.host = relay_host;
    at.port = relay_port;
    nat::JoinConfig config;
    config.host = nat::Addr{};   // (not known yet: the host's reply through the relay gives it)
    config.password = job.password;
    config.stun_servers = StunServers();
    config.game_port = hooks_.helper_port;
    config.bind = coop::net::test_bind();
    config.direct_ms = 0;
    config.log = [this](const std::string& text) { Say("coop: join: direct way: " + text); };
    nat::JoinHelper helper(config);
    std::string why;
    if (!helper.start(why)) {
        Say("coop: join: direct way: " + why + "; through the relay");
        return false;
    }
    {
        std::lock_guard lock(mutex_);
        CopyText(status_.message, sizeof status_.message, "looking for a direct way to the host through " + job.relay_host);
    }
    // Each wait short, so a host with no direct way costs a few seconds at most before the relay way.
    const auto started = std::chrono::steady_clock::now();
    // design-room-direct-way-0144: one outcome line for every room join that got this far (problem reports keep it in
    // "Ways to the host"); never an address.
    const auto result = [&](const std::string& what) {
        const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - started);
        Say("coop: join: direct way: result " + what + ", " + std::to_string(ms.count()) + " ms");
    };
    std::optional<std::chrono::steady_clock::time_point> asked;
    while (!stop) {
        helper.service(kRoundMs);
        const auto now = std::chrono::steady_clock::now();
        if (helper.state() == nat::JoinState::kOpen) {
            break;
        }
        if (!asked) {
            if (helper.state() == nat::JoinState::kWaitingForHost) {
                if (helper.answer_code().empty()) {
                    result("none: no STUN server answered, so this PC's internet address is not known");
                    return false;
                }
                const relay::DirectResult r =
                    relay::direct_on_relay(at, join, helper.answer_code(), [&stop] { return stop.load(); }, 6000,
                                           coop::net::test_bind());
                if (r.found == relay::LookupResult::kUnknown || r.found == relay::LookupResult::kSlowDown) {
                    // (the relay way would only be refused the same, and count one more wrong name)
                    ++relay_no_game_;   // (before Fail: the status' failure and this count are seen together)
                    Say("coop: join: direct way: " + relay::lookup_text(r.found, join) + " (asked by " + job.asker + ")");
                    NoteWrongAsk(r.found == relay::LookupResult::kUnknown, r.found == relay::LookupResult::kSlowDown,
                                 join.code, join.room);
                    Fail(relay::lookup_text(r.found, join), HOS_COOP_PROBLEM_RELAY_JOIN);
                    return true;
                }
                if (!r.host) {
                    result(std::string("none: ") +
                           (!r.found ? "the relay or the host is an older version without the direct way"
                            : *r.found != relay::LookupResult::kOk
                                ? relay::lookup_text(r.found, join)
                                : "the host gave no address (no invite code there, or another join password)"));
                    return false;
                }
                helper.set_host(nat::Addr{r.host->ip, r.host->port});
                asked = std::chrono::steady_clock::now();
            } else if (now - started > std::chrono::seconds(5)) {
                result("none: this PC's internet address was not found in 5 s");
                return false;
            }
        } else if (now - *asked > std::chrono::seconds(8)) {
            result("none: no way through both routers in 8 s");
            return false;
        }
    }
    if (stop) {
        return true;
    }
    result(helper.direct() ? "straight" : "punched");
    Target target{"127.0.0.1", helper.game_port(), job.name, job.password};
    target.first_way = "straight";   // (a room's direct way; Steam ways' line)
    const bool ok = hooks_.connect && hooks_.connect(target);
    {
        std::lock_guard lock(mutex_);
        status_.state = ok ? HOS_COOP_CONNECTED : HOS_COOP_FAILED;
        status_.problem = ok ? HOS_COOP_PROBLEM_NONE : HOS_COOP_PROBLEM_CLIENT_FAILED;
        status_.port = helper.peer().port;
        CopyText(status_.message, sizeof status_.message,
                 ok ? std::string("the host answered directly (the relay found them): connecting")
                    : std::string("this game's co-op did not start (see the log)"));
    }
    if (!ok) {
        return true;
    }
    // Joined: the helper carries the game's traffic until Leave. design-room-direct-way-0144 fault C: a direct way
    // that goes silent for as long as the game's client waits before it calls the link lost (ClientConfig timeout_ms
    // while connecting, link_timeout_ms once the host's traffic has come back) moves to the relay: the relay lets this
    // PC in (LOOKUP, as the relay way's join), and the helper sends to the relay from then on. The game keeps its
    // 127.0.0.1 port, so its client reconnects by itself as after any drop, and Steam ways (path_pair) see no change.
    const coop::net::ClientConfig client_limits;
    const std::uint64_t connect_silence =
        hooks_.direct_silence_ms != 0 ? hooks_.direct_silence_ms : client_limits.timeout_ms;
    const std::uint64_t link_silence =
        hooks_.direct_silence_ms != 0 ? hooks_.direct_silence_ms : coop::net::link_timeout_ms(client_limits);
    std::chrono::steady_clock::time_point next_ask{};
    while (!stop) {
        helper.service(kRoundMs);
        if (helper.on_relay()) {
            continue;
        }
        const std::uint64_t silent = helper.unanswered_ms();
        if (silent < (helper.heard_game() ? link_silence : connect_silence) ||
            std::chrono::steady_clock::now() < next_ask) {
            continue;
        }
        const auto found = relay::lookup_on_relay(at, join, [&stop] { return stop.load(); }, coop::net::test_bind());
        if (stop) {
            break;
        }
        const std::string seconds = std::to_string((silent + 500) / 1000);
        if (found != relay::LookupResult::kOk) {
            // (the host left the relay, or it does not answer: the client's own drop says the rest; ask again after
            // one more silence time)
            Say("coop: join: direct way: silent " + seconds + " s, the relay way: " + relay::lookup_text(found, join));
            NoteWrongAsk(found == relay::LookupResult::kUnknown, false, join.code, join.room);
            next_ask = std::chrono::steady_clock::now() + std::chrono::milliseconds(link_silence);
            continue;
        }
        helper.use_relay(nat::from_enet(at));
        Say("coop: join: direct way: silent " + seconds + " s, now through the relay");
        std::lock_guard lock(mutex_);
        status_.port = at.port;
    }
    if (hooks_.disconnect) {
        hooks_.disconnect();
        const auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(200);
        while (std::chrono::steady_clock::now() < until) {
            helper.service(kRoundMs);
        }
    }
    helper.stop();
    return true;
}

int Menu::Answer(const char* code) {
    const std::string text = Trim(Text(code));
    std::lock_guard lock(mutex_);
    if (status_.state != HOS_COOP_HOSTING || text.empty()) {
        CopyText(status_.message, sizeof status_.message,
                 status_.state != HOS_COOP_HOSTING ? "an answer code is for the host's game"
                                                   : "paste the friend's ANSWER CODE");
        return 0;
    }
    if (status_.invite[0] == '\0') {
        CopyText(status_.message, sizeof status_.message, "there is no invite code this session, so no answer code");
        return 0;
    }
    status_.message[0] = '\0';
    answers_.push_back(text);
    return 1;
}

int Menu::SetPassword(const char* password, std::string* reason) {
    const std::string text = Trim(Text(password));
    std::lock_guard lock(mutex_);
    const char* why = status_.state != HOS_COOP_HOSTING ? "the join password changes only while hosting"
                      : text.empty()                    ? "type the new join password first"
                      : text.find(' ') != std::string::npos ? "the join password has a space; use one without"
                                                            : coop::server::host_password_problem(text);
    if (why != nullptr) {
        status_.problem = HOS_COOP_PROBLEM_BAD_PASSWORD;
        const std::string says = status_.state != HOS_COOP_HOSTING || text.empty() || text.find(' ') != std::string::npos
                                     ? std::string(why)
                                     : std::string("the join password is ") + why;
        CopyText(status_.message, sizeof status_.message, says);
        if (reason != nullptr) *reason = says;
        return 0;
    }
    new_password_ = text;
    return 1;
}

int Menu::Refuse(const std::string& why, int problem) {
    std::lock_guard calls(calls_);
    if (Busy("join")) {
        return 0;
    }
    StopThread();
    Fail(why, problem);
    return 0;
}

void Menu::Leave() {
    std::lock_guard calls(calls_);
    StopThread();
    Reap();
}

void Menu::LeaveSoon() {
    std::lock_guard calls(calls_);
    StopThread();
}

void Menu::Reap() {
    if (retired_.joinable()) {
        retired_.join();
    }
}

void Menu::Launch(std::function<void(const std::atomic<bool>&)> run) {
    auto stop = std::make_shared<std::atomic<bool>>(false);
    HosCoopStatus start{};
    std::uint64_t session = 0;
    {
        std::lock_guard lock(mutex_);
        start = status_;
        session = ++session_;
        stop_ = stop;
    }
    thread_ = std::thread([this, stop, start, session, old = std::move(retired_), run = std::move(run)]() mutable {
        if (old.joinable()) {
            // The old session's goodbye and its server's end come first: never two servers on one port, and its
            // hooks_.disconnect never stops the client this one connects.
            old.join();
            std::lock_guard lock(mutex_);
            if (!*stop && session_ == session) {
                status_ = start;   // (whatever the old one wrote while it ended goes)
            }
        }
        if (!*stop) {
            run(*stop);
        }
        if (*stop) {
            Settle(session);
        }
    });
}

void Menu::Settle(std::uint64_t session) {
    std::lock_guard lock(mutex_);
    if (session_ != session) {
        return;   // a newer start owns the status now
    }
    answers_.clear();
    if (status_.state != HOS_COOP_FAILED) {
        status_ = HosCoopStatus{};
        status_.size = sizeof status_;
        status_.state = HOS_COOP_IDLE;
    }
}

void Menu::StopThread() {
    {
        std::lock_guard lock(mutex_);
        if (stop_) {
            *stop_ = true;
        }
    }
    if (thread_.joinable()) {
        if (retired_.joinable()) {
            // (cannot happen: a start takes retired_ along; kept safe anyway: both end, in order, off this thread)
            std::thread both([a = std::move(retired_), b = std::move(thread_)]() mutable {
                a.join();
                b.join();
            });
            retired_ = std::move(both);
        } else {
            retired_ = std::move(thread_);
        }
    }
    if (direct_connected_) {
        direct_connected_ = false;
        if (hooks_.disconnect) {
            // fix-menu-step-stall-0152: a plain address' session has no thread of its own, and its goodbye joins the
            // network's thread: on one here, as the others' ends (it ran on the game's thread, under the menu's lock).
            // The next start waits for it (Launch, Reap). (what it throws stays here, as in the others' runs: out of a
            // thread it would end the game)
            retired_ = std::thread([this, old = std::move(retired_)]() mutable {
                if (old.joinable()) old.join();
                try {
                    hooks_.disconnect();
                } catch (const std::exception& e) {
                    if (hooks_.warn) hooks_.warn(std::string("coop: join: the goodbye stopped: ") + e.what());
                }
            });
        }
    }
    std::lock_guard lock(mutex_);
    answers_.clear();
    // A failure is kept until the next start, so the menu can show why.
    if (status_.state != HOS_COOP_FAILED) {
        status_ = HosCoopStatus{};
        status_.size = sizeof status_;
        status_.state = HOS_COOP_IDLE;
    }
}

RejoinId RejoinIds(const std::string& client_id, const std::string& password, coop::server::nat::Addr host) {
    const std::string s = "oot-coop rejoin|" + client_id + "|" + password + "|" + coop::server::nat::show(host);
    const auto h = coop::protocol::sha256(std::span<const std::uint8_t>(
        reinterpret_cast<const std::uint8_t*>(s.data()), s.size()));
    RejoinId r;
    std::copy_n(h.begin(), r.nonce.size(), r.nonce.begin());
    r.public_port = static_cast<std::uint16_t>(40000 + ((h[8] << 8) | h[9]) % 20000);
    return r;
}

} // namespace CoopHostMenu

namespace CoopHostMenu {

namespace {
// Only spaces, line breaks, and the invisible or no-break spaces a chat copy can hold (UTF-8): U+00A0, U+200B to
// U+200D, U+2060, U+FEFF. Any other character (CJK, an emoji) is something copied, not an empty clipboard.
bool PastedNothing(std::string_view s) {
    for (std::size_t i = 0; i < s.size();) {
        const unsigned char c = static_cast<unsigned char>(s[i]);
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\v' || c == '\f') {
            ++i;
        } else if (s.substr(i, 2) == "\xC2\xA0") {
            i += 2;
        } else if (s.substr(i, 3) == "\xE2\x80\x8B" || s.substr(i, 3) == "\xE2\x80\x8C" ||
                   s.substr(i, 3) == "\xE2\x80\x8D" || s.substr(i, 3) == "\xE2\x81\xA0" ||
                   s.substr(i, 3) == "\xEF\xBB\xBF") {
            i += 3;
        } else {
            return false;
        }
    }
    return true;
}
}  // namespace

PastedAnswer ReadPastedAnswer(const std::optional<std::string>& clipboard, std::string_view own_invite,
                              std::string_view password, std::uint64_t unix_now) {
    PastedAnswer out;
    if (!clipboard) {
#ifdef _WIN32
        out.line = "The clipboard could not be read (another program had it open): press this again.";
#else
        out.line = "The clipboard could not be read: no clipboard tool. Press Ctrl+V here, or install wl-clipboard "
                   "(Wayland) or xclip (X11), then press this again.";
#endif
        return out;
    }
    out.text = *clipboard;
    if (PastedNothing(out.text)) {
        out.line = "Your clipboard is empty: copy your friend's answer code first, then press this again.";
        return out;
    }
    const nat::AnswerRead read = nat::read_answer(out.text, password, unix_now);
    if (read.error == nat::CodeError::kOk) {
        out.ok = true;
        out.line = nat::explain_answer(read.error);
        return out;
    }
    if (read.error == nat::CodeError::kWrongKind && !own_invite.empty()) {
        const auto own = nat::clean_letters(own_invite);
        for (const std::string& code : nat::find_codes(out.text)) {
            if (own && code == *own) {
                out.line = "That is your own invite code: copy the answer code your friend sends back to you.";
                return out;
            }
        }
    }
    out.line = nat::explain_answer(read.error);
    return out;
}

} // namespace CoopHostMenu
