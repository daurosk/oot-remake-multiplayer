// The chat lines the co-op window shows: received chat, our own sent chat
// and room notices ("Saria joined"). The network thread adds, the Qt window
// reads; header only, standard C++ only.
#pragma once

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace CoopChat {

using Clock = std::chrono::steady_clock;

// How many lines the banner reads (Lines); older ones are only in the history.
inline constexpr std::size_t kKeep = 6;
// How many lines the session's history keeps (History: the - menu's Players view lists them, row 282; the chat
// window's H replays its last, chat-box-340); older ones are dropped. The log lives as long as the session (Coop): a
// new session starts with none. 1000 (chat-box-340, the owner's chat history: the whole of a session's chat).
inline constexpr std::size_t kHistory = 1000;

// Which chat a line is (design-chat-global-private-0143): everyone in the room (CHAT) or one player (WHISPER).
enum class Channel : std::uint8_t {
    all,
    whisper,
};

struct Line {
    std::string text;
    bool notice = false;  // a join, leave or connection line, not chat
    Clock::time_point at{};
    Channel channel = Channel::all;
    // Chat: who wrote it (its colour comes from this number, never from the text). 0 for a notice.
    std::uint8_t sender = 0;
    // A private line: whom it is for ("Saria -> you": our number or a seat of our game; "you -> Saria": Saria's).
    std::uint8_t peer = 0;
};

// The log line for a line that arrived: who from and how many so far, never its text (chat is private). A test tool
// waits for it to know a sent line reached this game (docs/playtest.md, wait).
inline std::string ReceivedNote(std::uint8_t player, std::uint32_t count, bool whisper) {
    return std::string("coop: ") + (whisper ? "whisper" : "chat line") + " received from " +
           (player == 0 ? std::string("the server") : "player " + std::to_string(player)) + " (number " +
           std::to_string(count) + ")";
}

class Log {
public:
    void Add(std::string text, bool notice) { Add(std::move(text), notice, Channel::all, 0, 0); }
    void Add(std::string text, bool notice, Channel channel, std::uint8_t sender, std::uint8_t peer) {
        std::lock_guard lock(mutex_);
        lines_.push_back({std::move(text), notice, Clock::now(), channel, sender, peer});
        while (lines_.size() > kHistory) {
            lines_.pop_front();
        }
    }

    // The last kKeep lines, oldest first (the banner and the window's chat).
    std::vector<Line> Lines() const {
        std::lock_guard lock(mutex_);
        const std::size_t from = lines_.size() > kKeep ? lines_.size() - kKeep : 0;
        return {lines_.begin() + static_cast<std::ptrdiff_t>(from), lines_.end()};
    }

    void Clear() {
        std::lock_guard lock(mutex_);
        lines_.clear();
    }

    // Every kept line (at most kHistory), oldest first.
    std::vector<Line> History() const {
        std::lock_guard lock(mutex_);
        return {lines_.begin(), lines_.end()};
    }

private:
    mutable std::mutex mutex_;
    std::deque<Line> lines_;
};

// Why a line the player typed was not sent (CoopHook::SendTypedChat, row 563: the box stayed open, red, with no word
// why). The notice line says it; the log names it.
enum class NotSent : std::uint8_t {
    no_session,    // Solo: no Host or Join yet (the chat key opens the box all the same)
    co_op_off,     // a code mod is installed: co-op is off this run
    joining,       // connecting or saying hello: not in the room yet
    reconnecting,  // the link dropped; the client is trying again
    not_in_room,   // the server refused us, or the client stopped
    line_refused,  // connected, and the line was refused (too long, a character chat cannot carry) or not sent
    too_fast,        // more than kRateLines in kRateWindow (both chats together; the server would drop it)
    no_such_player,  // a private line to nobody in the room (gone, a wrong number or name)
    own_game,        // a private line to ourselves or a seat of our own game (one screen)
    nobody_to_reply, // /r with no private line received yet
    whisper_usage,   // /w without a player or a text
};

inline const char* NotSentName(NotSent why) {
    switch (why) {
    case NotSent::no_session: return "no session: Solo";
    case NotSent::co_op_off: return "co-op off: a code mod";
    case NotSent::joining: return "client still joining";
    case NotSent::reconnecting: return "client reconnecting";
    case NotSent::not_in_room: return "client refused or stopped";
    case NotSent::line_refused: return "the line was refused";
    case NotSent::too_fast: return "too fast: over the chat rate";
    case NotSent::no_such_player: return "private line: no such player";
    case NotSent::own_game: return "private line: our own game";
    case NotSent::nobody_to_reply: return "private line: nobody to reply to";
    case NotSent::whisper_usage: return "private line: no player or text";
    }
    return "?";
}

// The notice the chat shows (a notice line, as "the host muted your chat: nobody sees it").
inline std::string NotSentLine(NotSent why) {
    switch (why) {
    case NotSent::no_session: return "not sent: Host or Join first";
    case NotSent::co_op_off: return "not sent: co-op is off (a code mod is installed)";
    case NotSent::joining: return "not sent: still joining, try again soon";
    case NotSent::reconnecting: return "not sent: reconnecting, try again soon";
    case NotSent::not_in_room: return "not sent: not in a room, Host or Join again";
    case NotSent::line_refused: return "not sent: chat cannot carry this line";
    case NotSent::too_fast: return "not sent: slow down (5 lines in 5 seconds)";
    case NotSent::no_such_player: return "not sent: that player is not in the room";
    case NotSent::own_game: return "not sent: that player shares your screen";
    case NotSent::nobody_to_reply: return "not sent: nobody has written to you privately yet";
    case NotSent::whisper_usage: return "not sent: type /w <player> <text>, or /r <text>";
    }
    return "not sent";
}

// The chat rate (both chats together, per player): at most kRateLines lines in any kRateWindow. The server keeps the
// same rule (server/session.hpp kChatLines, kChatWindowUs) and drops a line past it; the game refuses it first so the
// player is told. Locks itself.
inline constexpr std::size_t kRateLines = 5;
inline constexpr Clock::duration kRateWindow = std::chrono::seconds(5);

class Rate {
public:
    // Whether a line may go now.
    bool Allowed(Clock::time_point now) {
        std::lock_guard lock(mutex_);
        Forget(now);
        return sent_.size() < kRateLines;
    }
    // A line went now.
    void Sent(Clock::time_point now) {
        std::lock_guard lock(mutex_);
        Forget(now);
        sent_.push_back(now);
    }

private:
    void Forget(Clock::time_point now) {
        while (!sent_.empty() && now - sent_.front() >= kRateWindow) {
            sent_.pop_front();
        }
    }
    std::mutex mutex_;
    std::deque<Clock::time_point> sent_;
};

// A typed private line: "/w <number or start of a name> <text>" or "/r <text>" (reply to the last who wrote to us).
// /w and /r are whole words, so /wait and /wave stay their own commands. `who` and `text` may be empty (usage).
struct WhisperAsk {
    bool reply = false;
    std::string who;
    std::string text;
};

namespace detail {
inline std::string_view Trim(std::string_view s) {
    while (!s.empty() && (s.front() == ' ' || s.front() == '\t')) s.remove_prefix(1);
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t')) s.remove_suffix(1);
    return s;
}
inline char Lower(char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; }
inline bool SameNoCase(std::string_view a, std::string_view b) {
    if (a.size() != b.size()) return false;
    for (std::size_t i = 0; i < a.size(); ++i) {
        if (Lower(a[i]) != Lower(b[i])) return false;
    }
    return true;
}
} // namespace detail

inline std::optional<WhisperAsk> ParseWhisper(std::string_view line) {
    line = detail::Trim(line);
    if (line.size() < 2 || line[0] != '/') return std::nullopt;
    const char cmd = detail::Lower(line[1]);
    if ((cmd != 'w' && cmd != 'r') || (line.size() > 2 && line[2] != ' ' && line[2] != '\t')) return std::nullopt;
    WhisperAsk ask;
    ask.reply = cmd == 'r';
    std::string_view rest = detail::Trim(line.substr(2));
    if (!ask.reply) {
        const std::size_t end = rest.find_first_of(" \t");
        ask.who = std::string(rest.substr(0, end));
        rest = end == std::string_view::npos ? std::string_view{} : detail::Trim(rest.substr(end));
    }
    ask.text = std::string(rest);
    return ask;
}

// The player `who` names among `players` (number, name): a number ("3"), else a whole name, else the start of exactly
// one name, letters in any case. Nothing when none or more than one match.
inline std::optional<std::uint8_t> FindPlayer(std::string_view who,
                                              const std::vector<std::pair<std::uint8_t, std::string>>& players) {
    who = detail::Trim(who);
    if (who.empty()) return std::nullopt;
    bool digits = who.size() <= 3;
    for (const char c : who) digits = digits && c >= '0' && c <= '9';
    if (digits) {
        const int n = std::stoi(std::string(who));
        for (const auto& [number, name] : players) {
            if (number == n) return number;
        }
    }
    for (const auto& [number, name] : players) {
        if (detail::SameNoCase(name, who)) return number;
    }
    std::optional<std::uint8_t> found;
    for (const auto& [number, name] : players) {
        if (name.size() >= who.size() && detail::SameNoCase(std::string_view(name).substr(0, who.size()), who)) {
            if (found) return std::nullopt;  // more than one: say which
            found = number;
        }
    }
    return found;
}

} // namespace CoopChat
