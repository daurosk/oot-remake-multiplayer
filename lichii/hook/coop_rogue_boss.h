// SPDX-License-Identifier: GPL-3.0-or-later
//
// Trial of Courage (code prefix rogue), design-rogue-bosses B0 (coord reports/design-rogue-bosses.md sections 3, 4):
// a boss wave's mini-boss is a real game mini-boss made by name (spawn_guard kTrialBosses) and run by the boss owner
// model; nothing of the story moves. Two pieces, both pure of the game (tests/lichii/rogue_boss_test.cpp):
// - Registry (any thread): the run's live mini-bosses in our game (ours and copies), published by the objects' frame.
//   Our event request wrap (hookshot wrap 3) answers "not taken" to every request a rogue boss starts (its starter
//   link is the boss: arg + CoopNativeGuard::kArgStarter / kArgStarter2) and to every boss-asked scene of its kind
//   (coop_boss_watch.h SceneOf; CoopBossAsk::Gate's trial_refused): no Appear, Die or Arrest scene ever plays.
// - Watch (present thread): our own (owned) rogue bosses: the B-N1 / B-N2 lines and the death rule: a boss still in
//   our walk kDeleteAfterMs after its life reached 0 (its death waits for its refused scene) is removed by the game's
//   delete request (the director's Doomed).
// No run (story play, Solo with no run): nothing is published, nothing is refused.
#pragma once

#include <atomic>
#include <cstdint>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace CoopRogueBoss {

inline constexpr std::uint64_t kDeleteAfterMs = 10'000;  // B-N2: life 0 and still here this long -> deleted
inline constexpr std::uint64_t kAliveCheckMs = 60'000;   // B-N1: the alive line this long after it rose

// Whether an actor is one of the Trial bosses (coop/protocol spawn_guard::IsTrialBoss).
bool IsTrialBoss(std::string_view actor);

// One live rogue boss of our walk.
struct Live {
    std::uint64_t address = 0;
    std::string actor;
    std::uint64_t unit = 0;  // [actor + CoopNativeGuard::kActorUnit], the event starter link's key
    std::uint32_t id = 0;    // [actor + CoopNativeGuard::kActorId]
    bool copy = false;       // another player owns it
    bool operator==(const Live&) const = default;
};

// A request's starter link (unit, id) as the wrap reads it.
struct Starter {
    std::uint64_t unit = 0;
    std::uint32_t id = 0;
};

class Registry {
public:
    // The objects' frame: every rogue boss of the walk now (dead ones too: a dead boss asks its death).
    void Publish(std::vector<Live> bosses);
    bool Any() const { return any_.load(std::memory_order_acquire); }
    // The wrap (a game thread): whether to answer this request "not taken": a starter is a rogue boss, or the
    // request is one of a rogue boss kind's own scenes (setting: CoopBossWatch::SettingOf). The boss's name.
    std::optional<std::string> Refuses(std::span<const Starter> starters, std::string_view setting);
    // CoopBossAsk::Gate: the scene check only.
    bool RefusesScene(std::string_view setting) const;
    // The lines since the last take ("rogue: boss ...", each setting's first 3 then each 100th).
    std::vector<std::string> TakeLines();
    void Clear();

private:
    void Say(const std::string& actor, std::string_view setting, std::string_view why);
    mutable std::mutex mutex_;
    std::vector<Live> bosses_;
    std::atomic<bool> any_{false};
    std::map<std::string, std::uint32_t, std::less<>> said_;
    std::vector<std::string> lines_;
};
Registry& TheRegistry();

class Watch {
public:
    struct Seen {
        std::uint64_t address = 0;
        std::string actor;
        bool dead = false;  // its life is 0 now
    };
    struct Out {
        std::vector<std::string> lines;
        std::vector<std::uint64_t> remove;  // to delete now (the game's delete request)
    };
    // Each frame: our own rogue bosses this frame and every actor of our walk.
    Out Step(const std::vector<Seen>& ours, const std::set<std::uint64_t>& walk, std::uint64_t now_ms);
    // Whether an address is one we follow (a dead one off our made list still is, until it leaves the walk).
    bool Tracks(std::uint64_t address) const { return seen_.contains(address); }
    std::size_t Count() const { return seen_.size(); }
    void Reset() { seen_.clear(); }

private:
    struct Entry {
        std::string actor;
        std::uint64_t first_ms = 0;
        std::uint64_t dead_ms = 0;
        bool said_alive = false;
        bool deleted = false;
    };
    std::map<std::uint64_t, Entry> seen_;
};

}  // namespace CoopRogueBoss
