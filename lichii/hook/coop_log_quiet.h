// SPDX-License-Identifier: GPL-3.0-or-later
// log-quiet phase 2 (reports/design-longshot-stats.md section 3, "Module"): which of co-op's own log lines are dev
// detail. Every module line passes CoopRuntime::Log (hookshot/src/coop_hookshot.cpp), so the decision is made there,
// once, for every writer (LOG_INFO, the puppet director's Say, the fairy's "fairy " wrap, the mods' hooks):
//  - dev lines (Kind::debug): per-frame/per-event detail (digest, event member dumps, grass per cut, objects share
//    owner/away/gone/present, puppet steps/body/still/native player second). Always debug.
//  - summaries (Kind::summary): periodic counters. One line per shape is written at most once per kSummaryMs and only
//    when its text changed since the last written one; every other one is debug.
// A debug line goes out as "debug: <line>": patched Longshot (patch coop-log-quiet) writes it at debug level, which a
// release game holds in its crash ring and HOS_LOG_ALL=1 writes; an older game writes it as a plain info line.
// Warnings/errors ("warning: coop: ...") never match: the tables only match lines that start with "coop: ".
#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <string_view>
#include <unordered_map>

namespace CoopLogQuiet {

inline constexpr std::string_view kDebugPrefix = "debug: ";
inline constexpr std::int64_t kSummaryMs = 60'000;
inline constexpr std::size_t kMaxShapes = 1024;  // shapes the gate tracks; past it a summary is written (fail open)
inline constexpr std::size_t kShapeChars = 48;

enum class Kind { info, debug, summary };

// Patterns follow "coop: ". '#' matches one or more digits; everything else matches itself.
inline constexpr std::string_view kDebug[] = {
    "digest: ",
    "event: member: ",
    "grass: cut at ",
    "grass: got cut from ",
    "objects: share owner ",
    "objects: share away ",
    "objects: share gone ",
    "objects: share present ",
    "puppet: P# steps: ",
    "puppet: P# body: ",
    "puppet: P# still: ",
    "puppet: P# native player: second ",
};

inline constexpr std::string_view kSummary[] = {
    "bosses: ours sent ",
    "objects: share placed ",
    "look: your Link's gear ",
    "world wraps: ",
    "flags: traffic: ",
    "flags: by the game's events: ",
    "flags native: ",
    "grass: # cuts ",
    "actors: in ",
    "native player: pad sites ",
    "pose: P# limbs: ",
    "navi own: ",
    "navi state: ",
    "hud: the player status ",
    "host: memory: ",
    "objects: followed ",
    "drops: # lying",
    "party hud: anim ",
    "map: the HUD ",
    "Longshot's menu: ",
    "dbno: the game's perception ",
    "frame: ",
    "npc-anim: ",
};

inline bool IsDigit(char c) { return c >= '0' && c <= '9'; }

// Whether `text` starts with `pattern` ('#' = one or more digits).
inline bool Starts(std::string_view text, std::string_view pattern) {
    std::size_t t = 0;
    for (const char p : pattern) {
        if (p == '#') {
            if (t >= text.size() || !IsDigit(text[t])) return false;
            while (t < text.size() && IsDigit(text[t])) ++t;
        } else {
            if (t >= text.size() || text[t] != p) return false;
            ++t;
        }
    }
    return true;
}

// The part after "coop: " (an optional "fairy " before it: the fairy director's wrap), or empty when the line is not
// a plain co-op info line.
inline std::string_view Body(std::string_view line) {
    if (line.substr(0, 6) == "fairy ") line.remove_prefix(6);
    if (line.substr(0, 6) != "coop: ") return {};
    return line.substr(6);
}

inline Kind Classify(std::string_view line) {
    const std::string_view body = Body(line);
    if (body.empty()) return Kind::info;
    for (const std::string_view p : kDebug)
        if (Starts(body, p)) return Kind::debug;
    for (const std::string_view p : kSummary)
        if (Starts(body, p)) return Kind::summary;
    return Kind::info;
}

// A summary's shape: its first kShapeChars characters with each digit run as '#' (changing counters share one key),
// except a player number ("P2", "P3": a 'P' after a space): two players' or two NPCs' lines stay apart.
inline bool PlayerNumber(std::string_view line, std::size_t i) {
    std::size_t p = i;
    while (p > 0 && IsDigit(line[p - 1])) --p;
    return p > 0 && line[p - 1] == 'P' && (p == 1 || line[p - 2] == ' ');
}

inline std::string Shape(std::string_view line) {
    std::string out;
    for (std::size_t i = 0; i < line.size() && out.size() < kShapeChars; ++i) {
        if (IsDigit(line[i]) && !PlayerNumber(line, i)) {
            if (out.empty() || out.back() != '#') out.push_back('#');
        } else {
            out.push_back(line[i]);
        }
    }
    return out;
}

// At most one written line per summary shape per kSummaryMs, and only a changed one.
class SummaryGate {
public:
    // Whether this summary line is written (true) or goes out as debug (false). now_ms: a steady clock.
    bool Write(std::string_view line, std::int64_t now_ms) {
        std::lock_guard lock(mutex_);
        const std::string key = Shape(line);
        const std::size_t hash = std::hash<std::string_view>{}(line);
        auto it = last_.find(key);
        if (it == last_.end()) {
            if (last_.size() >= kMaxShapes) return true;
            last_.emplace(key, Said{now_ms, hash});
            return true;
        }
        if (now_ms - it->second.ms < kSummaryMs || hash == it->second.hash) return false;
        it->second = Said{now_ms, hash};
        return true;
    }

private:
    struct Said {
        std::int64_t ms;
        std::size_t hash;
    };
    std::mutex mutex_;
    std::unordered_map<std::string, Said> last_;
};

// The line as the module writes it: unchanged, or with kDebugPrefix. A line already marked debug stays as it is.
inline std::string Mark(SummaryGate& gate, std::string_view line, std::int64_t now_ms) {
    if (line.substr(0, kDebugPrefix.size()) == kDebugPrefix) return std::string(line);
    switch (Classify(line)) {
    case Kind::debug:
        return std::string(kDebugPrefix) + std::string(line);
    case Kind::summary:
        if (!gate.Write(line, now_ms)) return std::string(kDebugPrefix) + std::string(line);
        break;
    case Kind::info:
        break;
    }
    return std::string(line);
}

// fix-crash-privacy-filter: the crash report's filter (hookshot/src/hos_coop_crash.h, patch 0027; patch-v4 0025's
// coop.rs) skips a line whose text (after hos_log's tags and a level word) starts with "coop:" or "coop voice:". A line
// of ours that starts otherwise ("fairy coop: ...", "fairy <mod line>", "restart: ...", a mod's or a helper's own text
// passed through as "{}") would reach a report a player posts. So every module line starts with "coop: ": the line
// unchanged when it already does (or "coop voice:"), else "coop: " put after its level words ("debug: ", "warning: ",
// "error: ", "critical: ": the bridge and the levels still read them first). Games built before the filter's
// family rule are covered too: they only know "coop:".
inline constexpr std::string_view kLevelWords[] = {"debug: ", "warning: ", "error: ", "critical: "};

inline std::string CoopFamily(std::string_view line) {
    std::size_t at = 0;
    for (bool more = true; more;) {
        more = false;
        for (const std::string_view w : kLevelWords)
            if (line.substr(at, w.size()) == w) {
                at += w.size();
                more = true;
                break;
            }
    }
    const std::string_view text = line.substr(at);
    if (text.substr(0, 5) == "coop:" || text.substr(0, 11) == "coop voice:") return std::string(line);
    return std::string(line.substr(0, at)) + "coop: " + std::string(text);
}

// The gate every module line passes (CoopRuntime::Log): made once and never destroyed, so a line another thread logs
// while the process exits never touches a gate (and its mutex) the exit already destroyed.
inline SummaryGate& Gate() {
    static SummaryGate* const gate = new SummaryGate;  // (leaked on purpose)
    return *gate;
}

// A module line as it goes to the bridge: marked (debug or not), then in co-op's family.
inline std::string Out(std::string_view line, std::int64_t now_ms) { return CoopFamily(Mark(Gate(), line, now_ms)); }

}  // namespace CoopLogQuiet
