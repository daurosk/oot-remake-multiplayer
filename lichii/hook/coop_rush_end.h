// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// build-rush-end-p1-0144 (design-rush-no-end-0144 P1): a boss rush stage whose end the game asks only where its boss
// was fought in that same game. DarkLinkStage's EventRequestActor asks DreamBossStage_TimeCountStop_DarkLink on
// AND(DarkLink.Dead, latch(DarkLink.IsBattle)): a partner who never fought him there (his own AI per game, the
// mirror) never asks it, and stays in the rematch after his death. The other boss rush stages end on their enemies'
// Dead alone, which a copy gives by its own death: no row. Here, in a session only (solo never comes here) and never
// in a Trial run: when our game had the row's boss, he died (his life 0 in our game or his owner's death) and his
// actor has been gone kGoneUs, and our game did not ask the end itself, the end is asked of our game (the live-event
// requester's WantOwn: ours alone, bound to the scene, kMaxAgeUs). Once per stage load; again only when it was not
// taken (or no answer came in kMaxAgeUs), at most kMaxAsks times. Pure: fed by the boss glue (coop_boss_game.cpp).
#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace CoopRushEnd {

struct Row {
    std::string_view scene;
    std::string_view boss;       // the body's actor name
    std::string_view end_event;  // the stage's own end, as its EventRequestActor asks it
};

// Only DarkLinkStage has the battle latch in its end (design-rush-no-end-0144 "(2) The stages").
inline constexpr std::array<Row, 1> kRows = {
    Row{"DarkLinkStage", "Enemy_MiddleBoss_DarkLink", "DreamBossStage_TimeCountStop_DarkLink"},
};

inline const Row* RowOf(std::string_view scene) {
    for (const Row& r : kRows) {
        if (r.scene == scene) {
            return &r;
        }
    }
    return nullptr;
}

inline constexpr std::uint64_t kGoneUs = 2'000'000;     // his actor gone this long after his death
inline constexpr std::uint64_t kMaxAgeUs = 60'000'000;  // an ask's life in the requester (and our wait for its answer)
inline constexpr int kMaxAsks = 3;

struct In {
    std::optional<std::string> scene;  // nothing while loading
    bool session = false;              // in a session, with our game's event requests seen by name
    bool trial = false;                // a Trial run (CoopRogueDirector::RunOn): nothing
    bool here = false;                 // the row's boss is in our walk now
    bool dead = false;                 // ... and his death is on (life 0 here, his owner's death, his death begun)
    std::vector<std::pair<std::string, bool>> game_asks;  // the events our game asked since the last step (name, taken)
    std::uint64_t now_us = 0;
};

struct Out {
    std::optional<std::string> ask;  // the end event to ask of our game now
    std::vector<std::string> log;    // lines without "coop: "
};

class RushEnd {
public:
    Out Step(const In& in) {
        Out out;
        const Row* row = in.scene ? RowOf(*in.scene) : nullptr;
        if (!in.session || in.trial || row == nullptr || row != row_) {
            *this = RushEnd{};  // another scene, a load, no session or a run: the next stage load starts fresh
            row_ = in.session && !in.trial ? row : nullptr;
            if (row_ == nullptr) {
                return out;
            }
        }
        for (const auto& [name, taken] : in.game_asks) {
            if (name != row_->end_event || done_) {
                continue;
            }
            if (!waiting_) {
                done_ = true;  // our game asked its end itself: nothing of ours
                if (dead_) {
                    out.log.push_back("rush end: our game asked " + name + " itself (" +
                                      (taken ? "taken" : "not taken") + ")");
                }
                continue;
            }
            waiting_ = false;
            if (taken) {
                done_ = true;
                out.log.push_back("rush end: " + name + " asked by us (taken)");
            } else if (asks_ >= kMaxAsks) {
                done_ = true;
                out.log.push_back("rush end: " + name + " asked by us (not taken): given up after " +
                                  std::to_string(asks_) + " asks");
            } else {
                gone_at_ = in.now_us;  // (asked again kGoneUs after the refusal, not into the same busy frame)
                out.log.push_back("rush end: " + name + " asked by us (not taken): asked again in 2 s");
            }
        }
        if (waiting_ && in.now_us - asked_at_ >= kMaxAgeUs) {
            waiting_ = false;  // no answer: as not taken
            if (asks_ >= kMaxAsks) {
                done_ = true;
                out.log.push_back("rush end: " + std::string(row_->end_event) + " no answer: given up after " +
                                  std::to_string(asks_) + " asks");
            }
        }
        if (in.here) {
            had_ = true;
            dead_ = dead_ || in.dead;
            gone_at_.reset();
            return out;
        }
        if (!had_ || !dead_ || done_ || waiting_ || asks_ >= kMaxAsks) {
            return out;
        }
        if (!gone_at_) {
            gone_at_ = in.now_us;
        }
        if (in.now_us - *gone_at_ < kGoneUs) {
            return out;
        }
        ++asks_;
        waiting_ = true;
        asked_at_ = in.now_us;
        out.ask = std::string(row_->end_event);
        out.log.push_back(asks_ == 1 ? "rush end: Dark Link is dead and our game did not ask for the end: asked"
                                     : "rush end: " + std::string(row_->end_event) + " asked again (" +
                                           std::to_string(asks_) + " of " + std::to_string(kMaxAsks) + ")");
        return out;
    }

private:
    const Row* row_ = nullptr;
    bool had_ = false;   // the boss was in our walk this stage load
    bool dead_ = false;  // ... and his death was on
    std::optional<std::uint64_t> gone_at_;
    bool done_ = false;     // the end was asked (by our game, or ours taken, or given up)
    bool waiting_ = false;  // our ask waits for its answer
    std::uint64_t asked_at_ = 0;
    int asks_ = 0;
};

} // namespace CoopRushEnd
