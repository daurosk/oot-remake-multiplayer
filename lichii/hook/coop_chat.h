// The chat lines the co-op window shows: received chat, our own sent chat
// and room notices ("Saria joined"). The network thread adds, the Qt window
// reads; header only, standard C++ only.
#pragma once

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <mutex>
#include <string>
#include <vector>

namespace CoopChat {

using Clock = std::chrono::steady_clock;

// How many lines the banner reads (Lines); older ones are only in the history.
inline constexpr std::size_t kKeep = 6;
// How many lines the session's history keeps (History: the - menu's Players view lists them, row 282; the chat
// window's H replays its last, chat-box-340); older ones are dropped. The log lives as long as the session (Coop): a
// new session starts with none. 1000 (chat-box-340, the owner's chat history: the whole of a session's chat).
inline constexpr std::size_t kHistory = 1000;

struct Line {
    std::string text;
    bool notice = false;  // a join, leave or connection line, not chat
    Clock::time_point at{};
};

class Log {
public:
    void Add(std::string text, bool notice) {
        std::lock_guard lock(mutex_);
        lines_.push_back({std::move(text), notice, Clock::now()});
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
};

inline const char* NotSentName(NotSent why) {
    switch (why) {
    case NotSent::no_session: return "no session: Solo";
    case NotSent::co_op_off: return "co-op off: a code mod";
    case NotSent::joining: return "client still joining";
    case NotSent::reconnecting: return "client reconnecting";
    case NotSent::not_in_room: return "client refused or stopped";
    case NotSent::line_refused: return "the line was refused";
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
    }
    return "not sent";
}

} // namespace CoopChat
