// SPDX-License-Identifier: GPL-3.0-or-later
// fix-crash-own-call-note-0144 (row 1760): the crash note's text (patch-v4 0068 hos_crash_note) names the game call of
// ours in flight. A crash inside a game function the module called (the bridge sets lr 0) showed only the frame site's
// chain: which caller, which function and which x0 were not in the record. The note is the boss table's text (the
// rest, CoopCrashNote::Frame), then, only while one of our calls runs, one line:
//   own call: caller <order> main+0x<off> x0 0x<x0>
// Begin hands the rest + that line over, End hands the rest alone back, so a crash after the call returned names no
// call. One fixed buffer, no allocation per call; the sink copies it (hos_crash_note). The calc thread only.
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string_view>

namespace CoopCallNote {

using Sink = void (*)(const char*, std::uint32_t);

inline constexpr std::size_t kCap = 1536;     // (host/hos_crash_record.h HOS_CRASH_NOTE_CAP)
inline constexpr std::size_t kLineCap = 128;  // the in-flight line's room at the end (the rest is cut before it)
inline constexpr int kHostAutoSave = -1;      // the host's autosave ask (RequestHostAutoSave): no CoopCallers order

class Note {
public:
    void SetSink(Sink sink) { sink_ = sink; }
    Sink sink() const { return sink_; }
    bool in_flight() const { return line_ != 0; }
    std::string_view text() const { return {buf_, rest_ + line_}; }

    // The rest of the note (the boss table's text), cut to kCap - kLineCap. Handed over only when it changed.
    void SetRest(std::string_view rest) {
        if (rest.size() > kCap - kLineCap) rest = rest.substr(0, kCap - kLineCap);
        if (rest.size() == rest_ && line_ == 0 && std::memcmp(buf_, rest.data(), rest.size()) == 0) return;
        std::memcpy(buf_, rest.data(), rest.size());
        rest_ = rest.size();
        line_ = 0;
        Hand();
    }

    // Co-op off: the note emptied once.
    void Clear() {
        if (rest_ == 0 && line_ == 0) return;
        rest_ = line_ = 0;
        Hand();
    }

    // One of our game calls starts: the line goes in after the rest. function below main_base (or no base): written
    // as is.
    void Begin(int order, std::uint64_t function, std::uint64_t main_base, std::uint64_t x0, bool copy_game) {
        if (sink_ == nullptr) return;
        char* const at = buf_ + rest_;
        const char* const sep = rest_ != 0 && buf_[rest_ - 1] != '\n' ? "\n" : "";
        char who[16];
        if (order == kHostAutoSave) {
            std::snprintf(who, sizeof who, "host-autosave");
        } else {
            std::snprintf(who, sizeof who, "%d", order);
        }
        const bool in_main = main_base != 0 && function >= main_base;
        const int n = std::snprintf(at, kLineCap, "%sown call: caller %s %s0x%llx x0 0x%llx%s\n", sep, who,
                                    in_main ? "main+" : "", static_cast<unsigned long long>(in_main ? function - main_base : function),
                                    static_cast<unsigned long long>(x0), copy_game ? " (copy game)" : "");
        line_ = n <= 0 ? 0 : (static_cast<std::size_t>(n) < kLineCap ? static_cast<std::size_t>(n) : kLineCap - 1);
        Hand();
    }

    // The call returned (or failed): the rest alone again.
    void End() {
        if (line_ == 0) return;
        line_ = 0;
        Hand();
    }

private:
    void Hand() {
        if (sink_ != nullptr) sink_(buf_, static_cast<std::uint32_t>(rest_ + line_));
    }
    char buf_[kCap]{};
    std::size_t rest_ = 0;
    std::size_t line_ = 0;
    Sink sink_ = nullptr;
};

inline Note& The() {
    static Note note;
    return note;
}

// Begin in the constructor, End when the scope ends (the call returned, failed or threw).
class InFlight {
public:
    InFlight(int order, std::uint64_t function, std::uint64_t main_base, std::uint64_t x0, bool copy_game) {
        The().Begin(order, function, main_base, x0, copy_game);
    }
    ~InFlight() { The().End(); }
    InFlight(const InFlight&) = delete;
    InFlight& operator=(const InFlight&) = delete;
};

} // namespace CoopCallNote
