#include "coop_steam_link.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <iterator>
#include <sstream>
#include <thread>
#include <utility>

#include <enet/enet.h>

#ifdef _WIN32
#include <windows.h>
#else
#include <dlfcn.h>
#include <spawn.h>
#include <sys/wait.h>
extern char** environ;
#endif

namespace CoopSteamLink {
namespace {

constexpr std::string_view kPrefix = "SQSL 1 ";
constexpr std::uint64_t kAliveEveryMs = 2000;
constexpr std::uint64_t kFirstLineMs = 10000;

std::uint64_t NowMs() {
    return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
                                          std::chrono::steady_clock::now().time_since_epoch())
                                          .count());
}

ENetSocket Sock(std::intptr_t s) { return static_cast<ENetSocket>(s); }

int SymbolValue(char c) {
    static constexpr std::string_view kSymbols = "0123456789ABCDEFGHJKMNPQRSTVWXYZ";
    c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    if (c == 'O') return 0;
    if (c == 'I' || c == 'L') return 1;
    const auto at = kSymbols.find(c);
    return at == std::string_view::npos ? -1 : static_cast<int>(at);
}

std::filesystem::path ThisModuleFolder() {
#ifdef _WIN32
    HMODULE self = nullptr;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            reinterpret_cast<LPCWSTR>(&ThisModuleFolder), &self)) {
        return {};
    }
    wchar_t path[MAX_PATH * 4] = {};
    const DWORD n = GetModuleFileNameW(self, path, static_cast<DWORD>(std::size(path)));
    return n == 0 ? std::filesystem::path() : std::filesystem::path(std::wstring(path, n)).parent_path();
#else
    Dl_info info{};
    if (dladdr(reinterpret_cast<void*>(&ThisModuleFolder), &info) == 0 || info.dli_fname == nullptr) {
        return {};
    }
    return std::filesystem::path(info.dli_fname).parent_path();
#endif
}

std::string Utf8(const std::filesystem::path& p) {
    const std::u8string s = p.u8string();
    return std::string(s.begin(), s.end());
}

bool Number(const std::string& word, std::uint64_t max, std::uint64_t& out) {
    if (word.empty() || word.size() > 20) return false;
    std::uint64_t v = 0;
    for (const char c : word) {
        if (c < '0' || c > '9') return false;
        const std::uint64_t digit = static_cast<std::uint64_t>(c - '0');
        if (v > (max - digit) / 10) return false;
        v = v * 10 + digit;
    }
    out = v;
    return true;
}

std::vector<std::string> Words(const std::string& line) {
    std::vector<std::string> out;
    std::istringstream in(line);
    std::string w;
    while (in >> w) out.push_back(w);
    return out;
}

}  // namespace

bool ParsePeerLine(const std::string& line, std::uint16_t& port, std::uint64_t& member) {
    const std::vector<std::string> w = Words(line);
    std::uint64_t p = 0, m = 0;
    if (w.size() < 4 || w[0] != "PEER" || !Number(w[3], 65535, p) || p == 0) return false;
    if (w[2] == "in" && w.size() >= 5 && Number(w[4], ~std::uint64_t{0}, m) && m != 0) {
        port = static_cast<std::uint16_t>(p);
        member = m;
        return true;
    }
    if (w[2] == "out") {
        port = static_cast<std::uint16_t>(p);
        member = 0;
        return true;
    }
    return false;
}

bool ParseOpenLine(const std::string& line, std::uint16_t& game_port, std::uint16_t& link_port) {
    const std::vector<std::string> w = Words(line);
    std::uint64_t g = 0, l = 0;
    if (w.size() < 2 || w[0] != "OPEN" || !Number(w[1], 65535, g) || g == 0) return false;
    if (w.size() >= 3 && (!Number(w[2], 65535, l))) l = 0;
    game_port = static_cast<std::uint16_t>(g);
    link_port = static_cast<std::uint16_t>(l);
    return true;
}

bool ParseFriendLine(const std::string& line, FriendGame& out) {
    const std::vector<std::string> w = Words(line);
    std::uint64_t proto = 0;
    if (w.size() < 4 || w[0] != "FRIEND" || !IsSteamCode(w[1]) || !Number(w[2], 1000000, proto)) return false;
    // (design-lobby-sections-0144: the kind and the room after the protocol, then the friend's Steam name)
    if (w.size() < 6 || (w[3] != "f" && w[3] != "p" && w[3] != "o")) return false;
    const int name_word = 5;
    out.kind = w[3][0];
    out.room = w[4] == "-" ? std::string() : w[4];
    // (the name is the rest of the line as the helper wrote it: its own spaces kept)
    std::size_t at = 0;
    for (int word = 0; word < name_word; ++word) {
        at = line.find_first_not_of(' ', at);
        at = line.find(' ', at);
    }
    at = line.find_first_not_of(' ', at);
    out.code = w[1];
    out.protocol = static_cast<int>(proto);
    out.name = at == std::string::npos ? std::string() : line.substr(at);
    if (out.name.size() > 64) {   // (cut on a whole UTF-8 letter: a Steam name's last letter never half drawn)
        std::size_t cut = 64;
        while (cut > 0 && (static_cast<unsigned char>(out.name[cut]) & 0xC0) == 0x80) --cut;
        out.name.resize(cut);
    }
    return true;
}

bool IsSteamCode(std::string_view text) {
    while (!text.empty() && text.front() == ' ') text.remove_prefix(1);
    while (!text.empty() && text.back() == ' ') text.remove_suffix(1);
    if (text.size() < 2 || (text[0] != 'S' && text[0] != 's') || text[1] != '-') {
        return false;
    }
    int count = 0;
    for (const char c : text.substr(2)) {
        if (c == '-') continue;
        const int v = SymbolValue(c);
        if (v < 0 || (count == 0 && v > 15)) return false;   // (13 symbols hold 65 bits: the first holds 4)
        ++count;
    }
    return count == 13;
}

bool SteamOn(const char* steam_switch) {
    if (steam_switch == nullptr) return true;
    std::string s = steam_switch;
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return !(s == "0" || s == "no" || s == "off" || s == "false");
}

Choice ChoiceOf(const char* steam_switch) {
    if (steam_switch == nullptr || *steam_switch == '\0') return Choice::kUnasked;
    return SteamOn(steam_switch) ? Choice::kYes : Choice::kNo;
}

namespace {
std::atomic<int> g_steam_choice{-1};   // (-1: not read yet)
}

Choice SteamChoice() {
    int now = g_steam_choice.load();
    if (now < 0) {
        int unread = -1;
        g_steam_choice.compare_exchange_strong(unread, static_cast<int>(ChoiceOf(std::getenv("LICHII_COOP_STEAM"))));
        now = g_steam_choice.load();
    }
    return static_cast<Choice>(now);
}

void SetSteamChoice(Choice choice) { g_steam_choice.store(static_cast<int>(choice)); }

std::string HelperFile() { return SteamAllowed() ? HelperProgram() : std::string(); }

std::string HelperProgram() {
    const std::filesystem::path folder = ThisModuleFolder();
    if (folder.empty()) return {};
#ifdef _WIN32
    const std::filesystem::path file = folder / "squadala-steam-link.exe";
#else
    const std::filesystem::path file = folder / "squadala-steam-link";
#endif
    std::error_code ec;
    return std::filesystem::is_regular_file(file, ec) ? Utf8(file) : std::string();
}

bool SpawnProcess(const std::vector<std::string>& args, std::string& why) {
    if (args.empty()) {
        why = "nothing to start";
        return false;
    }
#ifdef _WIN32
    const auto wide = [](const std::string& a) {
        const int n = MultiByteToWideChar(CP_UTF8, 0, a.data(), static_cast<int>(a.size()), nullptr, 0);
        std::wstring w(static_cast<std::size_t>(n), L'\0');
        MultiByteToWideChar(CP_UTF8, 0, a.data(), static_cast<int>(a.size()), w.data(), n);
        return w;
    };
    std::wstring line;
    for (const std::string& a : args) {
        if (!line.empty()) line += L' ';
        line += L'"' + wide(a) + L'"';   // (no argument here holds a quote: a path, flags, numbers)
    }
    const std::filesystem::path program(wide(args[0]));
    const std::wstring folder = program.parent_path().wstring();
    STARTUPINFOW si{};
    si.cb = sizeof si;
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(program.wstring().c_str(), line.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr,
                        folder.empty() ? nullptr : folder.c_str(), &si, &pi)) {
        why = "the Steam link program did not start (error " + std::to_string(GetLastError()) + ")";
        return false;
    }
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return true;
#else
    std::vector<char*> argv;
    for (const std::string& a : args) argv.push_back(const_cast<char*>(a.c_str()));
    argv.push_back(nullptr);
    pid_t pid = 0;
    // (the game's own environment, Steam's LD_PRELOAD / runtime and SteamAppId included: the Steam link helper talks to
    // the Steam client and needs it; the other helpers get coop_child_env.h's, fix-linux-child-env-steam-0152)
    if (posix_spawn(&pid, args[0].c_str(), nullptr, nullptr, argv.data(), environ) != 0) {
        why = "the Steam link program did not start";
        return false;
    }
    std::thread([pid] { waitpid(pid, nullptr, 0); }).detach();   // (reaped when it ends: no zombie)
    return true;
#endif
}

Helper::Helper(std::string program, Spawn spawn) : program_(std::move(program)), spawn_(std::move(spawn)) {}

Helper::~Helper() { Stop(); }

bool Helper::Start(std::string& why) {
    const ENetSocket s = enet_socket_create(ENET_SOCKET_TYPE_DATAGRAM);
    if (s == ENET_SOCKET_NULL) {
        why = "no socket for the Steam link";
        return false;
    }
    ENetAddress local{};
    local.host = ENET_HOST_TO_NET_32(0x7F000001u);
    local.port = 0;
    ENetAddress got{};
    if (enet_socket_bind(s, &local) != 0 || enet_socket_get_address(s, &got) != 0) {
        enet_socket_destroy(s);
        why = "no 127.0.0.1 port for the Steam link";
        return false;
    }
    enet_socket_set_option(s, ENET_SOCKOPT_NONBLOCK, 1);
    socket_ = static_cast<std::intptr_t>(s);
    const std::vector<std::string> args = {program_, "--control", std::to_string(got.port)};
    const bool ok = spawn_ ? spawn_(args, why) : SpawnProcess(args, why);
    if (!ok) {
        enet_socket_destroy(s);
        socket_ = kNoSocket;
        return false;
    }
    started_ms_ = alive_ms_ = NowMs();
    return true;
}

void Helper::SendNow(const std::string& line) {
    if (!Started() || helper_port_ == 0) return;
    const std::string text = std::string(kPrefix) + line;
    ENetAddress to{};
    to.host = ENET_HOST_TO_NET_32(0x7F000001u);
    to.port = helper_port_;
    ENetBuffer b;
    b.data = const_cast<char*>(text.data());
    b.dataLength = text.size();
    enet_socket_send(Sock(socket_), &to, &b, 1);
}

void Helper::Send(const std::string& line) {
    if (helper_port_ == 0) {
        held_.push_back(line);
    } else {
        SendNow(line);
    }
}

std::vector<std::string> Helper::Service(std::uint32_t wait_ms) {
    std::vector<std::string> lines;
    if (!Started()) return lines;
    enet_uint32 condition = ENET_SOCKET_WAIT_RECEIVE;
    if (wait_ms > 0) enet_socket_wait(Sock(socket_), &condition, wait_ms);
    char data[1024];
    for (int n = 0; n < 32; ++n) {
        ENetAddress from{};
        ENetBuffer b;
        b.data = data;
        b.dataLength = sizeof data;
        const int size = enet_socket_receive(Sock(socket_), &from, &b, 1);
        if (size <= 0) break;
        if (from.host != ENET_HOST_TO_NET_32(0x7F000001u)) continue;
        if (helper_port_ != 0 && from.port != helper_port_) continue;   // (only the program this game started)
        std::string text(data, static_cast<std::size_t>(size));
        if (text.rfind(kPrefix, 0) != 0) continue;
        if (helper_port_ == 0) {
            helper_port_ = from.port;
            for (const std::string& h : held_) SendNow(h);
            held_.clear();
        }
        lines.push_back(text.substr(kPrefix.size()));
    }
    const std::uint64_t now = NowMs();
    if (helper_port_ == 0 && !said_no_start_ && now - started_ms_ > kFirstLineMs) {
        said_no_start_ = true;
        lines.push_back("FAIL the Steam link program did not answer");
    }
    if (helper_port_ != 0 && now - alive_ms_ >= kAliveEveryMs) {
        alive_ms_ = now;
        SendNow("ALIVE");
    }
    return lines;
}

FriendsList::FriendsList(Spawn spawn) : spawn_(std::move(spawn)) {}

FriendsList::~FriendsList() {
    stop_ = true;
    if (thread_.joinable()) thread_.join();
}

void FriendsList::Look(const std::string& program, bool on) {
    if (!on || program.empty()) {
        std::lock_guard lock(mutex_);
        stop_ = true;
        failed_ = false;   // (the page left: opened again, it tries again)
        again_ = true;     // (also when the link is still ending: its end must not say "failed" over this)
        return;
    }
    if (running_) {
        stop_ = false;   // (looked at again before the thread saw the stop: it goes on)
        return;
    }
    // (the link ended by itself, Steam closed or the program missing: its why stays shown; it is started again only
    // by Refresh or by opening the list again, never once a frame)
    if (failed_) return;
    if (thread_.joinable()) thread_.join();   // (ended: quick)
    stop_ = false;
    ask_ = false;
    running_ = true;
    {
        std::lock_guard lock(mutex_);
        again_ = false;
        now_ = Snapshot{{}, "Asking Steam...", false};
    }
    thread_ = std::thread([this, program] { Run(program); });
}

void FriendsList::AskNow() {
    std::lock_guard lock(mutex_);
    ask_ = true;
    failed_ = false;   // (after a failed link: the next Look starts it again)
    again_ = true;     // (a failed link still ending: the same, once it has ended)
}

FriendsList::Snapshot FriendsList::Now() const {
    std::lock_guard lock(mutex_);
    return now_;
}

void FriendsList::Run(std::string program) {
    // The link ends with this why. What the player asks from here on is about the ended link, so it starts a new one.
    const auto set_state = [this](const std::string& state) {
        std::lock_guard lock(mutex_);
        now_.state = state;
        again_ = false;
    };
    // The thread's end: without the page left or a Refresh since the why, Look waits for one of them.
    const auto ended_now = [this] {
        std::lock_guard lock(mutex_);
        failed_ = !stop_ && !again_;
        running_ = false;
    };
    if (enet_initialize() != 0) {
        set_state("The network did not start");
        ended_now();
        return;
    }
    {
        Helper helper(program, spawn_);
        std::string why;
        if (!helper.Start(why)) {
            set_state("Steam: " + why);
        } else {
            helper.Send("FRIENDS");
            std::vector<FriendGame> pending;
            std::uint64_t next_ask = 0;
            bool asking = true;
            // (design-lobby-sections-0144: a first answer with nobody is asked once more kRetryEmptyMs later, still
            // "Asking Steam...": a Steam that just started may not have its friends' games yet)
            bool first = true;
            while (!stop_) {
                if (!asking && (ask_.exchange(false) || (next_ask != 0 && NowMs() >= next_ask))) {
                    helper.Send("FRIENDS");
                    pending.clear();
                    asking = true;
                }
                bool ended = false;
                for (const std::string& line : helper.Service(100)) {
                    FriendGame g;
                    if (ParseFriendLine(line, g)) {
                        if (pending.size() < 64) pending.push_back(std::move(g));
                    } else if (line.rfind("FRIENDS ", 0) == 0) {
                        if (std::exchange(first, false) && pending.empty()) {
                            asking = false;
                            next_ask = NowMs() + kRetryEmptyMs;
                            continue;
                        }
                        std::lock_guard lock(mutex_);
                        now_.games = std::move(pending);
                        now_.state = now_.games.empty() ? "No Steam friend hosts a co-op game now" : "";
                        now_.heard = true;
                        pending.clear();
                        asking = false;
                        next_ask = NowMs() + kAskEveryMs;
                    } else if (line.rfind("FAIL ", 0) == 0 || line == "BYE") {
                        set_state("Steam: " + (line == "BYE" ? std::string("the Steam link ended") : line.substr(5)));
                        ended = true;
                    }
                }
                if (ended) break;
            }
            helper.Stop();
        }
    }
    enet_deinitialize();
    ended_now();
}

void Helper::Stop() {
    if (!Started()) return;
    SendNow("QUIT");
    enet_socket_destroy(Sock(socket_));
    socket_ = kNoSocket;
    helper_port_ = 0;
}

}  // namespace CoopSteamLink
