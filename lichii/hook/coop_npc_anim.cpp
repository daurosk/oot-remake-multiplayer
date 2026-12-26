// SPDX-License-Identifier: GPL-3.0-or-later

#include "coop_npc_anim.h"

#include <algorithm>
#include <cmath>

namespace CoopNpcAnim {
namespace {

constexpr std::uint64_t kRateMinUs = 20'000;   // nearer samples: too noisy
constexpr std::uint64_t kRateMaxUs = 500'000;  // further apart: too old
constexpr float kRateMax = 4.0f;
constexpr float kGameFps = 30.0f;
constexpr float kRunsOn = 0.5f;  // a slot's timer that moved less than this since a set stands

} // namespace

float SeenRate(float before_frame, std::uint64_t before_us, float last_frame,
               std::uint64_t last_us, float nominal) {
    if (!std::isfinite(before_frame) || !std::isfinite(last_frame) || last_us <= before_us ||
        last_us - before_us < kRateMinUs || last_us - before_us > kRateMaxUs ||
        last_frame < before_frame) {
        return nominal;
    }
    const float game_frames = static_cast<float>(last_us - before_us) * kGameFps / 1e6f;
    return std::min((last_frame - before_frame) / game_frames, kRateMax);
}

std::uint8_t PlayCount::See(std::string_view name, float frame) {
    if (name.empty()) {
        return count_;  // (a slot that plays nothing: its next play counts)
    }
    if (name != name_) {
        name_.assign(name);
        ++count_;
    } else if (std::isfinite(frame) && frame < last_ - kLoopDrop) {
        ++count_;  // the same name played again (its timer started over)
    }
    if (std::isfinite(frame)) {
        last_ = frame;
    }
    return count_;
}

void Loop::See(std::string_view name, float frame) {
    if (!std::isfinite(frame) || frame < 0.0f) {
        return;
    }
    if (name != name_) {
        name_ = std::string(name);
        last_ = frame;
        top_ = frame;
        length_ = 0.0f;
        return;
    }
    if (frame < last_ - kLoopDrop) {
        length_ = std::max(length_, top_);
        top_ = frame;
    } else {
        top_ = std::max(top_, frame);
    }
    last_ = frame;
}

float Wrapped(float frame, float length) {
    if (!std::isfinite(frame) || frame < 0.0f) {
        return 0.0f;
    }
    if (!(length > 0.0f) || frame < length) {
        return frame;
    }
    return std::fmod(frame, length);
}

float FrameGap(float now, float want, float length) {
    const float gap = std::fabs(now - want);
    if (!(length > 0.0f) || gap >= length) {
        return gap;
    }
    return std::min(gap, length - gap);
}

std::optional<float> FrameToSet(float frame, float loop) {
    if (!std::isfinite(frame) || frame < 0.0f) {
        return std::nullopt;
    }
    if (loop > 0.0f) {
        return Wrapped(frame, loop);
    }
    if (frame <= kStartWindow) {
        return frame;
    }
    return std::nullopt;  // a timer past the start: no place in the animation known
}

float CopyGap(float now, float want, float loop) {
    return FrameGap(loop > 0.0f ? Wrapped(now, loop) : now, want, loop);
}

bool Aliases::Shows(std::uint64_t actor, std::string_view wanted, std::uint64_t slot_name_at,
                    std::string_view slot_name) {
    const auto it = entries_.find(actor);
    if (slot_name == wanted) {
        // Its own AI plays the owner's animation too (or the alias is gone
        // and our play shows): nothing is hidden any more.
        if (it != entries_.end()) {
            entries_.erase(it);
        }
        return true;
    }
    return it != entries_.end() && it->second.played == wanted &&
           it->second.name_at == slot_name_at && it->second.name == slot_name;
}

void Aliases::Played(std::uint64_t actor, std::string_view wanted, std::uint64_t alias_at,
                     std::string_view alias) {
    entries_[actor] = Entry{std::string(wanted), alias_at, std::string(alias)};
}

std::optional<Aliases::Entry> Aliases::Drop(std::uint64_t actor) {
    const auto it = entries_.find(actor);
    if (it == entries_.end()) {
        return std::nullopt;
    }
    Entry entry = std::move(it->second);
    entries_.erase(it);
    return entry;
}

std::vector<std::pair<std::uint64_t, Aliases::Entry>> Aliases::DropAllBut(
    const std::unordered_set<std::uint64_t>& wished) {
    std::vector<std::pair<std::uint64_t, Entry>> out;
    for (auto it = entries_.begin(); it != entries_.end();) {
        if (wished.contains(it->first)) {
            ++it;
            continue;
        }
        out.emplace_back(it->first, std::move(it->second));
        it = entries_.erase(it);
    }
    return out;
}

// jitter-b: Resync (coop_npc_anim.h).
Resync::Verdict Resync::Check(std::uint64_t key, std::string_view name, float gap, std::uint64_t now_ms,
                              float slack) {
    Entry& e = entries_[key];
    if (e.name != name) {
        e = Entry{};
        e.name = std::string(name);
    }
    if (!(gap > slack)) {
        // In step: the game's own playback runs. Not yet known right after a set on a slot whose timer has not run since:
        // it is where the set put it, stands there and falls behind again (P3: that set did not help).
        if (e.set_at == 0 || std::fabs(e.last_timer - e.set_timer) >= kRunsOn) {
            e.misses = 0;
        }
        return Verdict::in_step;
    }
    if (e.given_up) {
        return Verdict::given_up;
    }
    if (e.set_ms != 0) {
        if (now_ms - e.set_ms < kResyncMs) {
            return Verdict::wait;
        }
        // Still about as far off as before the last set: that set did not take.
        if (gap >= e.gap_at_set * 0.5f && ++e.misses >= kMaxMisses) {
            e.given_up = true;
            return Verdict::give_up;
        }
    }
    e.set_ms = now_ms == 0 ? 1 : now_ms;
    e.gap_at_set = gap;
    return Verdict::set;
}

// design-boss-copies-0152 P3 (coop_npc_anim.h).
float Resync::Place(std::uint64_t key, std::string_view name, float timer, std::uint64_t now_ms, float run) {
    Entry& e = entries_[key];
    if (e.name != name) {
        e = Entry{};
        e.name = std::string(name);
    } else if (timer < e.last_timer - kLoopDrop) {
        e.bias = 0.0f;  // played again (or the set wrote the timer back): the timer tells the place
        e.set_at = 0;
    } else if (e.set_unread) {
        const float ran = static_cast<float>(now_ms > e.set_at ? now_ms - e.set_at : 0) * kGameFps / 1000.0f *
                          (std::isfinite(run) && run >= 0.0f ? run : e.set_run);
        if (std::fabs(timer - (e.set_frame + ran)) < std::fabs(timer - (e.set_timer + ran))) {
            e.bias = 0.0f;  // the set wrote the timer too
            e.set_timer = e.set_frame;
        }
    }
    e.set_unread = false;
    e.last_timer = timer;
    return timer + e.bias;
}

void Resync::NoteSet(std::uint64_t key, float frame, float timer, std::uint64_t now_ms, float run) {
    const auto it = entries_.find(key);
    if (it == entries_.end() || !std::isfinite(frame) || !std::isfinite(timer)) {
        return;
    }
    Entry& e = it->second;
    e.bias = frame - timer;
    e.last_timer = timer;
    e.set_unread = true;
    e.set_frame = frame;
    e.set_timer = timer;
    e.set_at = std::max<std::uint64_t>(now_ms, 1);  // (0: none)
    e.set_run = run;
}

void Resync::Played(std::uint64_t key, std::string_view name, float frame, std::uint64_t now_ms, float run) {
    Entry& e = entries_[key];
    e = Entry{};
    e.name = std::string(name);
    NoteSet(key, frame, 0.0f, now_ms, run);  // (a play starts the timer at 0)
}

void Resync::Keep(const std::unordered_set<std::uint64_t>& keys) {
    std::erase_if(entries_, [&keys](const auto& e) { return !keys.contains(e.first); });
}

} // namespace CoopNpcAnim
