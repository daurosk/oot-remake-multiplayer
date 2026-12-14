// SPDX-License-Identifier: GPL-3.0-or-later
//
// Trial of Courage: the pick state machine (reports/design-rogue-levelup.md sections 2 "The cursor", 4.0 "Pick queue",
// 4.3 Buttons; phase P0). Pure: no game memory; tests/lichii/rogue_pick_test.cpp.
//  - One pick per level due, oldest first; the next opens kGapMs after the last closed.
//  - Timer per pick: kSessionMs in a session, kSoloMs solo; at 0 the auto-pick (CoopRogueLevel::AutoPick).
//  - While a pick is open every button and both sticks are held from Link (as the forms' OnPad zeroes the stick);
//    Left / Right (D-pad or stick) turn the cursor (wrapping over 3 offers), A takes the offer under it. After it closes
//    the buttons still down are held until let go (the A that picked never reaches Link).
//  - The view: the 3 offers ROTATED so the one under the cursor sits in the middle slot (the game's list keeps its
//    cursor fixed and slides the list); no pane is moved at run time.
// P1: the timer stops while the game holds the player elsewhere (Step's `held`).
// P4: B skips the pick (nothing taken: Chosen::skipped); X asks a reroll (kRerolls per run, counted down when asked):
//    the glue takes the ask (TakeReroll: the run's reroll count, which goes into the offers' seed) and gives the new
//    offers (Reroll); the pick's timer runs on, the cursor goes back to the first offer. An ask the pick closed before
//    the glue took is given back. Each offer may carry a picture (the game's icon name, the module's words).
// The pad bits are the module's (CoopPauseTab::kPad*: the glue static_asserts them).
#pragma once

#include <array>
#include <cstdint>
#include <deque>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "coop_rogue_level.h"

namespace CoopRoguePick {

inline constexpr std::uint64_t kSoloMs = 30000, kSessionMs = 15000, kGapMs = 500;
inline constexpr int kRerolls = 2;   // per run per player (design 4.0)
inline constexpr std::uint64_t kPadA = 1ull << 0, kPadB = 1ull << 1, kPadX = 1ull << 2, kPadLeft = 1ull << 12, kPadRight = 1ull << 14,
                               kPadStickLeft = 1ull << 16, kPadStickRight = 1ull << 18;
inline constexpr int kSlots = CoopRogueLevel::kOffers;
inline constexpr int kNone = -1;

struct Pick {
    int level = 1;
    std::vector<CoopRogueLevel::Offer> offers;
    std::vector<std::string> names;      // one per offer (the module's words)
    std::vector<std::string> pictures;   // one per offer: the game's icon name, "" none (P4)
};

struct Chosen {
    int level = 0;
    int index = kNone;
    std::uint8_t id = 0;
    bool automatic = false;
    bool skipped = false;   // B (P4): nothing taken
    bool operator==(const Chosen&) const = default;
};

struct View {
    std::array<int, kSlots> slots{kNone, kNone, kNone};   // the offer index each slot shows (kNone: hidden)
    std::array<std::string, kSlots> names;
    std::array<std::string, kSlots> pictures;   // the game's icon name each slot shows ("" none)
    std::string caption;              // the name under the cursor
    int level = 0;
    int seconds_left = 0;
    bool arrows = false;
    int rerolls_left = 0;
    bool operator==(const View&) const = default;
};

class Picker {
public:
    void Queue(Pick p) { queue_.push_back(std::move(p)); }
    bool Open() const { return open_; }
    std::size_t Waiting() const { return queue_.size() - (open_ ? 1 : 0); }
    int Cursor() const { return cursor_; }
    int RerollsLeft() const { return rerolls_left_; }
    int OpenLevel() const { return open_ ? queue_.front().level : 0; }

    // The reroll X asked for the open pick, once: the run's reroll count so far (1..kRerolls, the seed's reroll).
    std::optional<std::uint32_t> TakeReroll() {
        if (!open_ || reroll_asked_ == 0) return std::nullopt;
        return std::exchange(reroll_asked_, 0u);
    }
    // The open pick's offers rolled again (its level, timer and the queue behind it kept; the cursor to the first).
    void Reroll(Pick p) {
        if (!open_) return;
        Pick& f = queue_.front();
        f.offers = std::move(p.offers);
        f.names = std::move(p.names);
        f.pictures = std::move(p.pictures);
        cursor_ = 0;
    }

    // Each frame: opens the oldest pick when due, ends it by auto-pick at its deadline. `held` (P1, design 4.4: a game
    // menu, the talk window, the swap strip, an event or a load is up): nothing opens and an open pick's timer stops.
    std::optional<Chosen> Step(std::uint64_t now_ms, bool solo, bool held = false) {
        const std::uint64_t was = last_step_ms_;
        last_step_ms_ = now_ms;
        if (held) {
            if (open_ && was != 0 && now_ms > was) deadline_ms_ += now_ms - was;
            return std::nullopt;
        }
        if (!open_) {
            if (!queue_.empty() && now_ms >= next_open_ms_) {
                open_ = true;
                cursor_ = 0;
                deadline_ms_ = now_ms + (solo ? kSoloMs : kSessionMs);
            }
            return std::nullopt;
        }
        if (now_ms < deadline_ms_) return std::nullopt;
        const int i = CoopRogueLevel::AutoPick(queue_.front().offers);
        return Close(now_ms, i, true);
    }

    // The pad before the game gets it: returns the buttons the game gets (stick zeroed while held); a pick by A.
    std::uint64_t OnPad(std::uint64_t buttons, std::int32_t stick[4], std::uint64_t now_ms,
                        std::optional<Chosen>& chosen) {
        const std::uint64_t pressed = buttons & ~last_;
        last_ = buttons;
        if (!open_) {
            held_after_ &= buttons;             // (let go: no longer held)
            return buttons & ~held_after_;
        }
        for (int i = 0; i < 4; ++i) stick[i] = 0;
        const int n = static_cast<int>(queue_.front().offers.size());
        if (n > 0 && (pressed & (kPadLeft | kPadStickLeft)) != 0) cursor_ = Move(cursor_, -1, n);
        if (n > 0 && (pressed & (kPadRight | kPadStickRight)) != 0) cursor_ = Move(cursor_, +1, n);
        if (n > 0 && (pressed & kPadA) != 0) {
            chosen = Close(now_ms, cursor_, false);
        } else if ((pressed & kPadB) != 0) {
            chosen = Close(now_ms, kNone, false, true);
        } else if ((pressed & kPadX) != 0 && rerolls_left_ > 0 && reroll_asked_ == 0) {
            --rerolls_left_;
            reroll_asked_ = static_cast<std::uint32_t>(kRerolls - rerolls_left_);
        }
        if (!open_) held_after_ = buttons;     // (closed now: hold what is down until let go)
        return 0;
    }

    std::optional<View> ViewNow(std::uint64_t now_ms) const {
        if (!open_) return std::nullopt;
        const Pick& p = queue_.front();
        View v;
        const int n = static_cast<int>(p.offers.size());
        v.level = p.level;
        v.arrows = n > 1;
        v.rerolls_left = rerolls_left_;
        v.seconds_left = deadline_ms_ > now_ms ? static_cast<int>((deadline_ms_ - now_ms + 999) / 1000) : 0;
        for (int k = 0; k < kSlots; ++k) {
            int i = cursor_ + k - 1;
            if (n == kSlots) i = (i + n) % n;
            if (i < 0 || i >= n) continue;
            v.slots[k] = i;
            v.names[k] = i < static_cast<int>(p.names.size()) ? p.names[i] : std::string();
            v.pictures[k] = i < static_cast<int>(p.pictures.size()) ? p.pictures[i] : std::string();
        }
        if (cursor_ >= 0 && cursor_ < static_cast<int>(p.names.size())) v.caption = p.names[cursor_];
        return v;
    }

    // The oldest pick taken by its auto-pick now, open or not (no screen to show it: design section 2, a make that
    // failed); none when nothing waits.
    std::optional<Chosen> AutoNow(std::uint64_t now_ms) {
        if (queue_.empty()) return std::nullopt;
        open_ = true;
        return Close(now_ms, CoopRogueLevel::AutoPick(queue_.front().offers), true);
    }

    // Ends everything at once (run end, a new run, dev close): nothing chosen; the run's rerolls back to kRerolls.
    void Clear() {
        queue_.clear();
        open_ = false;
        cursor_ = 0;
        rerolls_left_ = kRerolls;
        reroll_asked_ = 0;
    }

private:
    static int Move(int c, int d, int n) {
        if (n == kSlots) return (c + d + n) % n;
        const int m = c + d;
        return m < 0 ? 0 : m >= n ? n - 1 : m;
    }
    Chosen Close(std::uint64_t now_ms, int index, bool automatic, bool skipped = false) {
        const Pick p = std::move(queue_.front());
        queue_.pop_front();
        open_ = false;
        next_open_ms_ = now_ms + kGapMs;
        if (reroll_asked_ != 0) {   // (asked, never rolled: given back)
            ++rerolls_left_;
            reroll_asked_ = 0;
        }
        Chosen c{p.level, index, 0, automatic, skipped};
        if (skipped) return c;
        if (index >= 0 && index < static_cast<int>(p.offers.size())) c.id = p.offers[index].id;
        return c;
    }

    std::deque<Pick> queue_;
    bool open_ = false;
    int cursor_ = 0;
    int rerolls_left_ = kRerolls;
    std::uint32_t reroll_asked_ = 0;
    std::uint64_t deadline_ms_ = 0, next_open_ms_ = 0, last_step_ms_ = 0;
    std::uint64_t last_ = 0, held_after_ = 0;
};

}  // namespace CoopRoguePick
