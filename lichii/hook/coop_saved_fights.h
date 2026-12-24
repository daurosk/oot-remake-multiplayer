// SPDX-License-Identifier: GPL-3.0-or-later
//
// Rows 1949, A256: after our own save load, a quest step the save should not hold (a boss fight's, or one on the way to a
// boss at which the game refuses to save, both shared into it by an older build) is put right: CoopBossBeaten::
// SavedFightStep in GameData, and the game's ChallengeMgr asked for the same step (CoopQuest::StepWant::mend).
// One for the game (coop_hook.cpp), with or without a session: a load made alone is used up alone, so a later Host or
// Join never takes the step of a player who really stands in the boss room for the save's.
#pragma once

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "coop/protocol/codec.hpp"
#include "coop_boss_beaten.h"
#include "coop_quest.h"
#include "coop_quests.h"

namespace CoopBossBeaten {

class SavedFights {
public:
    // The lists (one a second, outside events) that still ask the manager after a load.
    static constexpr int kTries = 30;
    // The step the game's manager has a quest at, by the quest's name hash.
    using Live = std::function<std::optional<std::uint32_t>(std::uint32_t)>;

    // Our game loaded a save. `retry`: Game Over's Try Again, the game's own retry: a fight step in the save is left
    // alone, a step at which the game refuses to save (Quest::no_save) is put right as at any load.
    void Loaded(bool retry = false) {
        tries_ = kTries;
        read_ = false;
        retry_ = retry;
        wants_.clear();
    }
    bool Unread() const { return tries_ > 0 && !read_; }  // a load whose quests were not read yet
    bool Asking() const { return tries_ > 0 && read_; }
    // The manager still sits at a held step it was asked out of.
    bool Still(const Live& live) const {
        return std::any_of(wants_.begin(), wants_.end(), [&](const auto& w) {
            const auto at = live(w.challenge);
            return at && *at != w.step && CoopQuest::HeldStep(w.challenge, *at);
        });
    }
    // A list falls in an event. After the save's steps were read it may be a boss's intro: the asks end, so a fight
    // started since is not asked out of.
    void Event() {
        if (!read_) return;
        tries_ = 0;
        wants_.clear();
    }
    // A list outside events, our Link in play. The save's steps are read once, at the first list that reads a quest: one
    // GameData holds later is our Link's own, never mended. Returns what to ask the manager for.
    // `live`: once the manager is seen out of the step, its ask ends: a held step it has later is our Link's own (some are
    // set by an area he touches or a room's state, with no event). `kept`: a fight the manager kept over the load while the save holds a step out of it (Try Again at a boss:
    // the save is the door's autosave) is moved to the save's step too, GameData untouched (KeptFightStep).
    std::vector<CoopQuest::StepWant> List(const GameIo& io, const Live& live = {}, bool kept_too = false) {
        if (tries_ <= 0) return {};
        if (!read_) {
            const auto read = [&](std::uint32_t h) { return Read(io, h); };
            for (const auto& quest : CoopQuests::Quests()) {
                const auto was = io.read_enum(quest.hash);
                if (!was) continue;
                read_ = true;
                const auto at = live ? live(coop::protocol::flag_hash(quest.name)) : std::nullopt;
                if (const auto kept = kept_too ? KeptFightStep(quest.hash, was, at) : std::nullopt) {
                    notes_.push_back(std::string("quest ") + quest.name + ": the game's ChallengeMgr kept the step " +
                                     Hex(*at) + " over our save load while the save holds " + Hex(*kept) +
                                     ": moved to the save's, so the no-escape box does not warp Link into the boss "
                                     "room (fix-boss-retry-cannot-exit-0152)");
                    Ask(quest, *kept);
                    continue;
                }
                if (kept_too && at && (CoopQuests::OutOfFight(quest.hash, *was) != *was ||
                                       CoopQuests::OutOfFight(quest.hash, *at) != *at)) {
                    notes_.push_back(std::string("quest ") + quest.name + " after our save load: the save holds " +
                                     Hex(*was) + ", the game's ChallengeMgr " + Hex(*at) +
                                     " (a fight's step; fix-boss-retry-cannot-exit-0152)");
                }
                const auto rank = CoopQuests::Rank(quest, *was);
                if (retry_ && rank && CoopQuests::HeldInFight(quest, *rank)) continue;
                const auto put = SavedFightStep(quest.hash, [&](std::uint32_t h) {
                    return h == quest.hash ? was : read(h);
                });
                if (!put || !io.write_enum(quest.hash, *put)) continue;
                std::string note = std::string("quest ") + quest.name + " " + Hex(*was) + " -> " + Hex(*put) +
                                   ": this save held a step of a boss fight or of the way to it (shared by an older "
                                   "build): the game warped Link into the boss room at every load (row 1949) or refused "
                                   "every save (A256)";
                for (const std::uint32_t flag : TrapFlagsToClear(quest.hash, *put, read)) {
                    note += io.write_bool(flag, false) ? "; her door trap's flag " + Hex(flag) + " -> 0"
                                                       : "; could not write her door trap's flag " + Hex(flag);
                }
                notes_.push_back(std::move(note));
                Ask(quest, *put);
            }
            if (!read_) return {};  // no quest read yet (the load still going): the next list
            if (kept_too) {
                notes_.push_back("our save load: quests read, " + std::to_string(wants_.size()) +
                                 " fight step(s) to move out");
            }
        } else if (live) {
            std::erase_if(wants_, [&](const auto& w) {
                const auto at = live(w.challenge);
                return at && *at != w.steps.front() && !CoopQuest::HeldStep(w.challenge, *at);  // (NotReady: not loaded)
            });
        }
        --tries_;
        auto out = wants_;
        if (tries_ == 0) wants_.clear();
        return out;
    }
    std::vector<std::string> TakeNotes() { return std::exchange(notes_, {}); }

private:
    void Ask(const CoopQuests::Quest& quest, std::uint32_t step) {
        CoopQuest::StepWant w{coop::protocol::flag_hash(quest.name), step, {}, quest.name, true};
        for (const char* s : quest.steps) w.steps.push_back(coop::protocol::flag_hash(s));
        wants_.push_back(std::move(w));
    }
    static std::string Hex(std::uint32_t v) {
        char buf[16];
        std::snprintf(buf, sizeof buf, "%#x", v);
        return buf;
    }
    int tries_ = 0;
    bool read_ = false;
    bool retry_ = false;
    std::vector<CoopQuest::StepWant> wants_;
    std::vector<std::string> notes_;
};

} // namespace CoopBossBeaten
