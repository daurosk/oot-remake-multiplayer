// SPDX-License-Identifier: GPL-3.0-or-later
//
// design-drop-owner-roll-0142 phase 0: a LOG-ONLY probe of the game's drop creates. It writes nothing, stops nothing
// and changes nothing. Off unless LICHII_COOP_DROP_PROBE=1.
//
// At the game's create request (patch 0007's wrap, coop_hookshot.cpp CREATE_REQUEST), for a drop kind only
// (CoopDrops::IsDrop), it keeps: the name, the caller (main+offset), the asked place, and every 8-byte word of the
// caller's stack around the create argument (x2 points into the caller's frame) that reads as an actor (its name at
// +0x260 is a readable name) or as a code address in main (a return address of the chain above). The frame step logs
// each as one line:
//   coop: dropprobe: drop create <name> from main+<off> at (x, y, z) [co-op's own]; actors in the caller's frame:
//   arg+<off> <name> <address> state <s> <d> m away, ...; code: arg+<off> main+<off>, ...
// What it proves (design section 2, "Not proven"): N1 a drop line at all; N2 the same "from" for an enemy, a pot and
// grass, and the dying thing named in the same slot each time; N4 a placed-drop enemy's line has the same "from".
#pragma once

#include <cinttypes>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <deque>
#include <functional>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

namespace CoopDropProbe {

namespace addr {
inline constexpr std::uint64_t kActorState = 0x2c;      // u32 (coop_shooter_probe.h kActorState)
inline constexpr std::uint64_t kActorName = 0x260;      // char* (coop_shooter_probe.h kActorName)
inline constexpr std::uint64_t kActorPosition = 0x31c;  // 3 floats (coop_shooter_probe.h kActorPosition)
}  // namespace addr

inline constexpr std::uint64_t kBelow = 0x200;   // bytes of the stack read below the create argument (the callee's
inline constexpr std::uint64_t kAbove = 0x200;   // saved registers) and above it (the caller's own frame)
inline constexpr std::size_t kMaxActors = 6;     // actors named per line
inline constexpr std::size_t kMaxCode = 6;       // code words named per line
inline constexpr std::size_t kQueue = 64;        // creates kept between two frame steps
inline constexpr unsigned kMaxLines = 300;       // lines per run (a long session stays readable)
inline constexpr std::uint64_t kMainSpan = 0x6000000;

using Reader = std::function<bool(std::uint64_t at, void* out, std::size_t n)>;

struct Actor {
    std::int64_t slot = 0;     // byte offset from the create argument
    std::uint64_t address = 0;
    std::string name;
    std::uint32_t state = 0;
    bool placed = false;
    float place[3]{};
};

struct Code {
    std::int64_t slot = 0;
    std::uint64_t offset = 0;  // main+
};

struct Seen {
    std::string name;
    std::uint64_t from = 0;  // main+ (or the address when outside main)
    bool from_main = false;
    bool ours = false;       // co-op's own create (the spawn director), not the game's
    float place[3]{};
    std::vector<Actor> actors;
    std::vector<Code> code;
};

inline bool NameChar(char c) {
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_';
}

// The actor at `word`, when its name pointer reads as an actor name (3 or more of [A-Za-z0-9_], 0-ended).
inline bool ReadActor(const Reader& read, std::uint64_t word, Actor& out) {
    std::uint64_t at = 0;
    if (!read(word + addr::kActorName, &at, sizeof at) || at == 0) {
        return false;
    }
    char text[80] = {};
    if (!read(at, text, sizeof text - 1)) {
        return false;
    }
    std::size_t n = 0;
    while (n < sizeof text - 1 && text[n] != 0) {
        if (!NameChar(text[n])) {
            return false;
        }
        ++n;
    }
    if (n < 3 || n == sizeof text - 1) {
        return false;
    }
    out.address = word;
    out.name.assign(text, n);
    read(word + addr::kActorState, &out.state, sizeof out.state);
    out.placed = read(word + addr::kActorPosition, out.place, sizeof out.place);
    return true;
}

// One drop create, read at the create request (the caller's stack is live only then).
inline Seen Look(const Reader& read, std::string name, std::uint64_t from, std::uint64_t main_base, std::uint64_t arg,
                 const float place[3], bool ours) {
    Seen s;
    s.name = std::move(name);
    s.from_main = main_base != 0 && from >= main_base && from - main_base < kMainSpan;
    s.from = s.from_main ? from - main_base : from;
    s.ours = ours;
    for (int i = 0; i < 3; ++i) s.place[i] = place[i];
    if (arg < kBelow) {
        return s;
    }
    const std::uint64_t start = (arg - kBelow) & ~std::uint64_t{7};
    std::vector<std::uint64_t> seen_values;
    for (std::uint64_t at = start; at < arg + kAbove; at += 8) {
        std::uint64_t w = 0;
        if (!read(at, &w, sizeof w) || w < 0x10000) {
            continue;
        }
        const auto slot = static_cast<std::int64_t>(at) - static_cast<std::int64_t>(arg);
        if (main_base != 0 && w >= main_base && w - main_base < kMainSpan) {
            if (s.code.size() < kMaxCode && (w & 3) == 0) {
                s.code.push_back({slot, w - main_base});
            }
            continue;
        }
        if (s.actors.size() >= kMaxActors || (w & 7) != 0) {
            continue;
        }
        bool again = false;
        for (const auto v : seen_values) again = again || v == w;
        if (again) {
            continue;
        }
        seen_values.push_back(w);
        Actor a;
        if (ReadActor(read, w, a)) {
            a.slot = slot;
            s.actors.push_back(std::move(a));
        }
    }
    return s;
}

inline std::string Off(std::int64_t v) {
    char t[32];
    std::snprintf(t, sizeof t, "%s0x%" PRIx64, v < 0 ? "-" : "+", static_cast<std::uint64_t>(v < 0 ? -v : v));
    return t;
}

inline std::string Line(const Seen& s) {
    char t[160];
    std::snprintf(t, sizeof t, "drop create %s from %s0x%" PRIx64 " at (%.1f, %.1f, %.1f)%s", s.name.c_str(),
                  s.from_main ? "main+" : "", s.from, s.place[0], s.place[1], s.place[2],
                  s.ours ? " co-op's own" : "");
    std::string out = t;
    out += "; actors in the caller's frame:";
    if (s.actors.empty()) out += " none";
    for (std::size_t i = 0; i < s.actors.size(); ++i) {
        const Actor& a = s.actors[i];
        char d[64] = "?";
        if (a.placed) {
            const float dx = a.place[0] - s.place[0], dy = a.place[1] - s.place[1], dz = a.place[2] - s.place[2];
            std::snprintf(d, sizeof d, "%.1f", std::sqrt(dx * dx + dy * dy + dz * dz));
        }
        std::snprintf(t, sizeof t, "%s arg%s %s 0x%" PRIx64 " state %u %s m away", i == 0 ? "" : ",",
                      Off(a.slot).c_str(), a.name.c_str(), a.address, a.state, d);
        out += t;
    }
    out += "; code:";
    if (s.code.empty()) out += " none";
    for (std::size_t i = 0; i < s.code.size(); ++i) {
        std::snprintf(t, sizeof t, "%s arg%s main+0x%" PRIx64, i == 0 ? "" : ",", Off(s.code[i].slot).c_str(),
                      s.code[i].offset);
        out += t;
    }
    return out;
}

// The creates seen on the game's threads, taken by the frame step (a log line is never written at the create).
class Queue {
public:
    void Push(Seen s) {
        std::lock_guard lock(mutex_);
        if (q_.size() >= kQueue) {
            ++lost_;
            return;
        }
        q_.push_back(std::move(s));
    }
    std::vector<Seen> Take(std::size_t* lost = nullptr) {
        std::lock_guard lock(mutex_);
        std::vector<Seen> out(std::make_move_iterator(q_.begin()), std::make_move_iterator(q_.end()));
        q_.clear();
        if (lost != nullptr) *lost = std::exchange(lost_, 0);
        return out;
    }

private:
    std::mutex mutex_;
    std::deque<Seen> q_;
    std::size_t lost_ = 0;
};

inline Queue& TheQueue() {
    static Queue q;
    return q;
}

}  // namespace CoopDropProbe
