// SPDX-License-Identifier: GPL-3.0-or-later
// Row 283 (a frame drop at a boss's final blow, 0.11.x player logs): what co-op's own frame work costs the game's
// thread that runs it. The emulator's `vi: present intervals` line counts slow presents every 5 s but cannot say
// whose work they were; this tally times each call of the module's frame site (hos_coop_frame) and, at most once in
// 5 s, says how many of them took longer than kSlowUs and the worst, so a /bugreport after a stutter tells co-op's
// share from the game's and the emulator's. Counters only, no allocation in a frame that was not slow.
#pragma once

#include <cstdint>
#include <cstdio>
#include <optional>
#include <string>

namespace CoopFrameCost {

inline constexpr std::uint64_t kSlowUs = 25'000;     // past a 60 Hz frame and a half: a frame the player sees drop
inline constexpr std::uint64_t kWindowUs = 5'000'000; // as the emulator's present-interval line

class Tally {
public:
    // One call of the frame site: `site` the hook's site, `took_us` how long it ran, `now_us` a steady clock after it.
    // A line once a window had a slow call (never for a window without one). `part`/`part_us` (fix-283): the
    // longest named part of that call (coop_frame_top.h), said for the window's slowest call.
    std::optional<std::string> Note(int site, std::uint64_t took_us, std::uint64_t now_us, const char* part = nullptr,
                                    std::uint64_t part_us = 0) {
        ++calls_;
        if (took_us >= kSlowUs) {
            ++slow_;
            if (took_us > worst_us_) {
                worst_us_ = took_us;
                worst_site_ = site;
                worst_part_ = part;
                worst_part_us_ = part_us;
            }
        }
        if (window_start_ == 0) {
            window_start_ = now_us;
        }
        if (now_us - window_start_ < kWindowUs) {
            return std::nullopt;
        }
        std::optional<std::string> line;
        if (slow_ > 0) {
            char text[260];
            std::snprintf(text, sizeof text,
                          "coop: frame: %u of %u calls of our frame work took over %u ms in %.1f s (the slowest %.1f "
                          "ms, site %d%s%s%s)",
                          slow_, calls_, static_cast<unsigned>(kSlowUs / 1000),
                          static_cast<double>(now_us - window_start_) / 1e6, static_cast<double>(worst_us_) / 1000.0,
                          worst_site_, worst_part_ ? ", part " : "", worst_part_ ? worst_part_ : "",
                          worst_part_ ? PartMs(worst_part_us_).c_str() : "");
            line = std::string(text);
        }
        window_start_ = now_us;
        calls_ = 0;
        slow_ = 0;
        worst_us_ = 0;
        worst_site_ = -1;
        worst_part_ = nullptr;
        worst_part_us_ = 0;
        return line;
    }

private:
    static std::string PartMs(std::uint64_t us) {
        char text[32];
        std::snprintf(text, sizeof text, " %.1f ms", static_cast<double>(us) / 1000.0);
        return text;
    }
    std::uint64_t window_start_ = 0;
    unsigned calls_ = 0;
    unsigned slow_ = 0;
    std::uint64_t worst_us_ = 0;
    int worst_site_ = -1;
    const char* worst_part_ = nullptr;   // (a string literal)
    std::uint64_t worst_part_us_ = 0;
};

}  // namespace CoopFrameCost
