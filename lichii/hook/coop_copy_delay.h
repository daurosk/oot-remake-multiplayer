// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// build-sync-enemies-0144 P3: how late each owner's enemy copies are shown, on top of that owner's puppet delay
// (coop_show_delay.h). A copy is drawn at its owner's samples a fixed time ago (Sync::BehindUs). When the owner's
// enemy samples come later or more unevenly than its puppet's (another lane of the same line, a busy owner game),
// a moving copy is often drawn past its newest sample: it runs on its last velocity for up to Sync::kExtrapolateUs
// and then stands, then jumps when the next sample comes. Each owner gets an extra delay that grows while its
// moving copies are drawn past their newest sample ("starved") too often and shrinks slowly while they are not.
// Counted per window of kWindowUs with at least kMinShows moving copy draws:
//   starved share over kRaiseShare: the extra goes up by kRaiseUs (at most kMaxExtraUs);
//   under kLowerShare:              the extra goes down by kLowerUs (not under 0).
// Only moving copies count (the owner sends a still enemy about once a second: those are always past their newest
// sample and say nothing about the line). Stats per owner for the log: samples' spacing (one copy's sample against
// its previous one) and lateness (arrival against the owner's stamp), starved share, raises and lowers.
// Pure: tested in tests/lichii/copy_delay_test.cpp.

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <mutex>
#include <utility>
#include <vector>

#include "coop/protocol/messages.hpp"

namespace CoopCopyDelay {

inline constexpr std::uint64_t kWindowUs = 2'000'000;
inline constexpr std::uint64_t kMinShows = 30;
inline constexpr std::uint64_t kRaiseUs = 20'000;
inline constexpr std::uint64_t kLowerUs = 5'000;
inline constexpr std::uint64_t kMaxExtraUs = 150'000;
inline constexpr double kRaiseShare = 0.05;
inline constexpr double kLowerShare = 0.005;
// Spacing over this is a still enemy's or a gap after it was away: not counted in the spacing stats.
inline constexpr std::uint64_t kSpacingCountUs = 500'000;

struct Stats {
    std::uint8_t owner = 0;
    std::uint64_t extra_us = 0;
    std::uint64_t samples = 0;
    std::uint64_t late_avg_us = 0, late_max_us = 0;
    std::uint64_t spacing_avg_us = 0, spacing_max_us = 0;
    std::uint64_t shows = 0, starved = 0;
    std::uint64_t raises = 0, lowers = 0;
};

class Table {
public:
    // One sample of an owner's copy taken: stamped `sent_us` by the owner, here at `now_us`; `previous_us` the
    // stamp of that copy's sample before it (0: none).
    void Sample(std::uint8_t owner, std::uint64_t sent_us, std::uint64_t now_us, std::uint64_t previous_us) {
        if (!Valid(owner)) return;
        std::lock_guard lock(mutex_);
        Owner& o = owners_[owner];
        ++o.samples;
        const std::uint64_t late = now_us > sent_us ? now_us - sent_us : 0;
        o.late_sum += late;
        o.late_max = std::max(o.late_max, late);
        if (previous_us != 0 && sent_us > previous_us && sent_us - previous_us <= kSpacingCountUs) {
            const std::uint64_t gap = sent_us - previous_us;
            ++o.gaps;
            o.gap_sum += gap;
            o.gap_max = std::max(o.gap_max, gap);
        }
    }

    // One draw of a moving copy of `owner`'s at `now_us`: `starved` when drawn past its newest sample.
    void Show(std::uint8_t owner, bool starved, std::uint64_t now_us) {
        if (!Valid(owner)) return;
        std::lock_guard lock(mutex_);
        Owner& o = owners_[owner];
        if (o.window_at == 0 || now_us < o.window_at) o.window_at = now_us;
        ++o.window_shows;
        o.window_starved += starved ? 1 : 0;
        ++o.shows;
        o.starved += starved ? 1 : 0;
        if (now_us - o.window_at < kWindowUs) return;
        if (On() && o.window_shows >= kMinShows) {
            const double share = static_cast<double>(o.window_starved) / static_cast<double>(o.window_shows);
            const std::uint64_t extra = Extra()[owner].load(std::memory_order_relaxed);
            if (share > kRaiseShare && extra < kMaxExtraUs) {
                Extra()[owner].store(std::min(kMaxExtraUs, extra + kRaiseUs), std::memory_order_relaxed);
                ++o.raises;
            } else if (share < kLowerShare && extra > 0) {
                Extra()[owner].store(extra > kLowerUs ? extra - kLowerUs : 0, std::memory_order_relaxed);
                ++o.lowers;
            }
        }
        o.window_at = now_us;
        o.window_shows = 0;
        o.window_starved = 0;
    }

    // The game turns it on (LICHII_COOP_COPY_DELAY=0: off, the extra stays 0); off by default, so tests of other
    // parts never see an extra of a test before them.
    static void SetOn(bool on) { OnCell().store(on, std::memory_order_relaxed); }
    static bool On() { return OnCell().load(std::memory_order_relaxed); }

    // The extra delay for `owner`'s copies now (any thread).
    static std::uint64_t ExtraUs(std::uint8_t owner) {
        return Valid(owner) ? Extra()[owner].load(std::memory_order_relaxed) : 0;
    }

    // Each owner with anything since the last take, its counts cleared (its extra and window kept).
    std::vector<Stats> TakeStats() {
        std::lock_guard lock(mutex_);
        std::vector<Stats> out;
        for (std::size_t i = 1; i < owners_.size(); ++i) {
            Owner& o = owners_[i];
            if (o.samples == 0 && o.shows == 0) continue;
            Stats s;
            s.owner = static_cast<std::uint8_t>(i);
            s.extra_us = Extra()[i].load(std::memory_order_relaxed);
            s.samples = o.samples;
            s.late_avg_us = o.samples ? o.late_sum / o.samples : 0;
            s.late_max_us = o.late_max;
            s.spacing_avg_us = o.gaps ? o.gap_sum / o.gaps : 0;
            s.spacing_max_us = o.gap_max;
            s.shows = o.shows;
            s.starved = o.starved;
            s.raises = o.raises;
            s.lowers = o.lowers;
            out.push_back(s);
            const std::uint64_t window_at = o.window_at, window_shows = o.window_shows, window_starved = o.window_starved;
            o = Owner{};
            o.window_at = window_at;
            o.window_shows = window_shows;
            o.window_starved = window_starved;
        }
        return out;
    }

    // design-boss-owner-model-0144 P2: `owner`'s copies now, for the boss fight line: its extra delay and the starved
    // share of its moving copies' draws in the current window (kWindowUs; percent, 0 with no draw yet).
    std::pair<std::uint64_t, std::uint64_t> Brief(std::uint8_t owner) const {
        if (!Valid(owner)) return {0, 0};
        std::lock_guard lock(mutex_);
        const Owner& o = owners_[owner];
        const std::uint64_t share = o.window_shows ? (100 * o.window_starved) / o.window_shows : 0;
        return {Extra()[owner].load(std::memory_order_relaxed), share};
    }

    // A new session (or a test): every owner starts at no extra.
    void Reset() {
        std::lock_guard lock(mutex_);
        owners_ = {};
        for (auto& e : Extra()) e.store(0, std::memory_order_relaxed);
    }

private:
    struct Owner {
        std::uint64_t samples = 0, late_sum = 0, late_max = 0, gaps = 0, gap_sum = 0, gap_max = 0;
        std::uint64_t shows = 0, starved = 0, raises = 0, lowers = 0;
        std::uint64_t window_at = 0, window_shows = 0, window_starved = 0;
    };
    static std::atomic<bool>& OnCell() {
        static std::atomic<bool> on{false};
        return on;
    }
    static bool Valid(std::uint8_t owner) { return owner != 0 && owner <= coop::protocol::kMaxPlayers; }
    static std::array<std::atomic<std::uint64_t>, coop::protocol::kMaxPlayers + 1>& Extra() {
        static std::array<std::atomic<std::uint64_t>, coop::protocol::kMaxPlayers + 1> extra{};
        return extra;
    }
    mutable std::mutex mutex_;
    std::array<Owner, coop::protocol::kMaxPlayers + 1> owners_{};
};

inline Table& Instance() {
    static Table table;
    return table;
}

} // namespace CoopCopyDelay
