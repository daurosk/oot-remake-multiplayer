#pragma once
// The Steam link (reports/design-steam-relay-0144): this module starts squadala-steam-link, a separate program under
// its own licence (steam_link/, MIT) that owns Steam (App 480), and talks to it only over 127.0.0.1 UDP with short
// "SQSL 1 ..." text lines (steam_link/README.md). Nothing of Steam is linked or included here: the game's datagrams
// pass through the helper as they pass through the join helper (127.0.0.1 both ways).

#include <atomic>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace CoopSteamLink {

// "S-" and 13 letters or digits as the helper makes them (Crockford base32 of a Steam lobby id; either case, '-'
// inside ignored). A join line of this shape goes through Steam, never to a name lookup.
bool IsSteamCode(std::string_view text);

// The host helper's "PEER <n> in <port> <member>" (member set) or "PEER <n> out <port>" (member 0), without
// "SQSL 1 ": the 127.0.0.1 port it gave that Steam player toward our server (design-steam-relay-0144 phase 5).
// False for any other line, or an older helper's "PEER <n> in" with no port.
bool ParsePeerLine(const std::string& line, std::uint16_t& port, std::uint64_t& member);
// The guest helper's "OPEN <game port> [<link port>]": the game's port, and the link port for Steam guest links (0:
// an older helper without one). False for any other line.
bool ParseOpenLine(const std::string& line, std::uint16_t& game_port, std::uint16_t& link_port);

// LICHII_COOP_STEAM's value (null: not set): false for 0/no/off/false, any case.
bool SteamOn(const char* steam_switch);

// The player's answer to "Use Steam?" (steam-opt-in-0151, owner 12-20: some players do not want co-op to use their
// Steam account by itself). Kept as coop-options.ini's LICHII_COOP_STEAM: no line (null or empty) not asked yet, which
// counts as no; 0/no/off/false no; anything else yes.
enum class Choice { kUnasked, kYes, kNo };
Choice ChoiceOf(const char* steam_switch);
// This game's answer now: LICHII_COOP_STEAM at the first call (the launcher's, or coop-options.ini's through
// ApplyKitOptions), then what the menu set (SetSteamChoice: the question page, Settings' Use Steam). Thread-safe.
Choice SteamChoice();
void SetSteamChoice(Choice choice);
inline bool SteamAllowed() { return SteamChoice() == Choice::kYes; }

// squadala-steam-link(.exe) next to this module, whatever the answer ("" none): only to know whether this kit has
// the Steam link, so whether to ask. Starts nothing.
std::string HelperProgram();
// HelperProgram() once the player said yes, else "": every Steam start goes through it (Host's Steam code, Join a
// game's Friends, a Steam code join, the Steam ways beside a join).
std::string HelperFile();

// The helper's "FRIEND <steam code> <protocol> <kind> <room or -> <Steam name>" (design-lobby-sections-0144 phase 1):
// a co-op game a Steam friend hosts. False for any other line or a code that is not a Steam code.
struct FriendGame {
    std::string code;
    int protocol = 0;
    std::string name;   // the host's Steam name (the friend's)
    char kind = 'f';    // f a friends' game, p a public one (joined with its room's public password), o Friends only
    std::string room;   // a public game's room ("" none)
    bool operator==(const FriendGame&) const = default;
};
bool ParseFriendLine(const std::string& line, FriendGame& out);

// Starts args[0] with the rest as its arguments, without a window, its working folder its own; false and why when
// it did not start. The program ends on its own (QUIT, or 15 s without an ALIVE).
using Spawn = std::function<bool(const std::vector<std::string>& args, std::string& why)>;
bool SpawnProcess(const std::vector<std::string>& args, std::string& why);

class Helper {
public:
    // An empty spawn: SpawnProcess (tests give a fake helper).
    explicit Helper(std::string program, Spawn spawn = {});
    ~Helper();   // Stop()
    Helper(const Helper&) = delete;
    Helper& operator=(const Helper&) = delete;

    // Opens this side's control socket (127.0.0.1, any port) and starts the program with --control <port>.
    // ENet must be initialised (the host and join threads do).
    bool Start(std::string& why);
    // A control line for the helper (without "SQSL 1 "); held until the helper first spoke.
    void Send(const std::string& line);
    // The helper's lines since the last call (without "SQSL 1 "), waiting up to wait_ms for one; sends ALIVE every
    // 2 s. "FAIL ..." made here when the helper never spoke within 10 s.
    std::vector<std::string> Service(std::uint32_t wait_ms);
    // QUIT, once; the socket closes.
    void Stop();
    bool Started() const { return socket_ != kNoSocket; }

private:
    static constexpr std::intptr_t kNoSocket = -1;
    void SendNow(const std::string& line);
    std::string program_;
    Spawn spawn_;
    std::intptr_t socket_ = kNoSocket;   // (an ENetSocket)
    std::uint16_t helper_port_ = 0;      // learnt from its first line
    std::vector<std::string> held_;
    std::uint64_t started_ms_ = 0, alive_ms_ = 0;
    bool said_no_start_ = false;
};

// Join a game > Steam friends (design-steam-relay-0144 phase 2): while the list shows (Look on), a Steam link runs on
// a thread of its own and is asked FRIENDS at once and every kAskEveryMs; Look off (the page left) quits it, so
// Steam runs only while the player looks at this list. Look and Now from any thread.
class FriendsList {
public:
    static constexpr std::uint64_t kAskEveryMs = 10000;
    static constexpr std::uint64_t kRetryEmptyMs = 2000;
    struct Snapshot {
        std::vector<FriendGame> games;
        std::string state;   // "" a list was heard; else what it is doing or why there is none
        bool heard = false;  // a FRIENDS answer came
    };
    explicit FriendsList(Spawn spawn = {});
    ~FriendsList();
    FriendsList(const FriendsList&) = delete;
    FriendsList& operator=(const FriendsList&) = delete;
    // on with the program (HelperFile()): started when not running; off, or "": stopped (the thread ends on its own).
    void Look(const std::string& program, bool on);
    void AskNow();
    Snapshot Now() const;

private:
    void Run(std::string program);
    Spawn spawn_;
    mutable std::mutex mutex_;
    Snapshot now_;
    std::thread thread_;
    std::atomic<bool> stop_{false}, ask_{false}, running_{false}, failed_{false};
    bool again_ = false;   // (mutex_) Refresh, or the page left, since the link's why was shown: its end is no "failed"
};

}  // namespace CoopSteamLink
