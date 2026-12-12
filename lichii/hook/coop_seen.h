// SPDX-License-Identifier: GPL-3.0-or-later
//
// Proof lines: what this game really drew of another player's action, one short
// line per event, so one ordinary player log proves a shared feature works
// (tools/seen_check.py reads them). Every line starts "coop: seen: ".
//
// A line is written only where another player's event lands on this game, so
// solo never writes one; Once keeps it to one line per event, never per frame.
// Tested in tests/lichii/seen_test.cpp.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <string>
#include <string_view>
#include <vector>

namespace CoopSeen {

// One line per key: First is true the first time a key is given, then false
// until Forget (the event ended, a new one may log) or Clear (a new scene).
// A small set: when full, the oldest key goes (a log line again, never a leak).
class Once {
public:
    static constexpr std::size_t kMax = 256;

    bool First(std::uint64_t key) {
        if (std::find(keys_.begin(), keys_.end(), key) != keys_.end()) {
            return false;
        }
        if (keys_.size() >= kMax) {
            keys_.erase(keys_.begin());
        }
        keys_.push_back(key);
        return true;
    }
    void Forget(std::uint64_t key) { keys_.erase(std::remove(keys_.begin(), keys_.end(), key), keys_.end()); }
    void Clear() { keys_.clear(); }
    std::size_t Size() const { return keys_.size(); }

private:
    std::vector<std::uint64_t> keys_;
};

// A key from a player number, a kind and an id (a name hash, a note, a pad).
inline std::uint64_t Key(std::uint32_t player, std::uint32_t kind, std::uint64_t id) {
    return (id * 0x9E3779B97F4A7C15ull) ^ (static_cast<std::uint64_t>(kind) << 8) ^ player;
}
inline std::uint64_t Hash(std::string_view s) {
    std::uint64_t h = 1469598103934665603ull;
    for (const char c : s) {
        h = (h ^ static_cast<unsigned char>(c)) * 1099511628211ull;
    }
    return h;
}

namespace detail {
inline std::string Metres(double m) {
    char buf[32];
    std::snprintf(buf, sizeof buf, "%.1f", std::isfinite(m) ? m : 0.0);
    return buf;
}
} // namespace detail

// The lines (without the "coop: " the log adds). tools/seen_check.py reads
// exactly these shapes: change one, change its pattern and test there too.
inline std::string Floor(std::string_view name, double fell_m, std::uint64_t ms, int player) {
    return "seen: floor " + std::string(name) + " fell " + detail::Metres(fell_m) + " m in " + std::to_string(ms) +
           " ms, from p" + std::to_string(player);
}
// (the take that burns it carries no player number)
inline std::string Web(std::string_view name) { return "seen: web " + std::string(name) + " burned"; }
inline std::string Boulder(std::string_view name, double moved_m, int player) {
    return "seen: boulder " + std::string(name) + " moved " + detail::Metres(moved_m) + " m, from p" +
           std::to_string(player);
}
// what: "broken", "carried", "thrown".
inline std::string Pot(std::string_view name, std::string_view what, int player) {
    return "seen: pot " + std::string(name) + " " + std::string(what) + " by p" + std::to_string(player);
}
// kind: "boomerang", "hook", "longshot". How long the copy was live here, and
// how far its tip got from where it was made (for a hook, the chain's reach).
inline std::string Shot(std::string_view kind, int player, std::uint64_t drawn_ms, double reach_m) {
    return "seen: shot " + std::string(kind) + " of p" + std::to_string(player) + " drawn " +
           std::to_string(drawn_ms) + " ms, reach " + detail::Metres(reach_m) + " m";
}
inline std::string OcarinaHand(int player) { return "seen: ocarina in hand of p" + std::to_string(player); }
inline std::string OcarinaNote(int note, int player) {
    return "seen: ocarina note " + std::to_string(note) + " of p" + std::to_string(player);
}
// why: "other area", "crawlspace", ... ; Shown when the puppet comes back.
inline std::string Hidden(int player, std::string_view why) {
    return "seen: p" + std::to_string(player) + " hidden (" + std::string(why) + ")";
}
// Their cutscene runs: the puppet stands still where they are (issue 194).
inline std::string Held(int player) { return "seen: p" + std::to_string(player) + " held (their cutscene)"; }
inline std::string Shown(int player) { return "seen: p" + std::to_string(player) + " shown"; }
// #86: the line for a remote player's new state here; why: "" shown, "other area", "our cutscene" (hidden),
// "their cutscene" (held). before: the last state said (nullptr: none yet, so a first "shown" says nothing).
// Empty: nothing changed, nothing to say.
inline std::string HideChange(const std::string* before, std::string_view why, int player) {
    if (before != nullptr && *before == why) return {};
    if (why == "their cutscene") return Held(player);
    if (!why.empty()) return Hidden(player, why);
    return before != nullptr ? Shown(player) : std::string{};
}
inline std::string Gear(int player, bool adult, std::string_view tunic, std::string_view boots) {
    return "seen: gear of p" + std::to_string(player) + (adult ? " (adult)" : " (child)") + ": tunic " +
           std::string(tunic) + ", boots " + std::string(boots);
}
inline std::string Activity(int player, std::string_view name) {
    return "seen: p" + std::to_string(player) + " activity " + std::string(name);
}
inline std::string LocalPad(int player, int pad) {
    return "seen: local p" + std::to_string(player) + " moved by pad " + std::to_string(pad);
}

} // namespace CoopSeen
