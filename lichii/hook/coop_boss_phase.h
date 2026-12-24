// SPDX-License-Identifier: GPL-3.0-or-later
// The play-test phase order (the test line "bossphase ACTOR N", coop_testinput.cpp; test only: nothing here runs
// unless a test script or the play-test bridge asks). A boss is brought into a later phase of its fight the game's
// own way, in the game that owns it, so its props, its arena and the copies in the other games follow as in play.
// Pure, no game access: the objects walk (coop_objects.cpp TestPhases) hands in what it sees and does what Next says.
//
// Why "hit" is not enough (Phantom Ganon): his change from the painting half to the ball half is made by his damage
// reaction, PhantomGanon.action.interruptsmalldamage: [10] chooses on Enter, [14] the SmallDamage animation's trigger
// event 7 plays 'PhaseChange' [12], gets him off the horse [9] and writes IsFlyingBattleEnv [56]/[57]. "hit" gives
// its amount straight to the Life step (LifeWrite::direct): the life falls, no hit record is judged, the reaction
// never starts (life 42 -> 1 and 25 min in the painting half, rc-selftest-0152-b 12-24). Action verb 134 asked alone
// does not start it either (his AI's next ask, verb 115, replaces it; same run). A hit record through the game's
// damage step ("hit ... real") does, but only while he can be hit (out of the painting), a window a script misses.
// So the order waits for that window itself: his life is put low by the Life step, then ONE hit record of 1 is
// given in the first walk his own game takes a hit, and the change is read back from his blackboard.
#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

namespace CoopBossPhase {

enum class How {
    none,          // no proven way: refused with Row::why
    low_life_hit,  // life put low by the Life step, then a hit record of 1 while its own game takes a hit
    life,          // life put low by the Life step: its own root reads its life every frame and turns the phase
};

// A boss with phases. The phase is read from one Bool key of its AI blackboard (coop_brain_state.h kKeys row, so both
// the owner's game and a copy's know it): key == second -> phase 2, else phase 1.
struct Row {
    std::string_view boss;
    int phases = 1;
    How how = How::none;
    std::string_view key;  // its blackboard key (empty: none read)
    bool second = false;   // the key's value in phase 2
    std::string_view why;  // How::none: what is missing
};

inline constexpr std::array kRows{
    // IsFlyingBattleEnv: set once at his start (brain.root [56]) and written again by interruptsmalldamage [56]/[57]
    // on the PhaseChange animation. On in the painting half: his paintings run on AND(IsFlyingBattleEnv, IsBattle)
    // (docs/sync-census.md, ForestTemple_PhantomGanonPainting), its table value is false; off in the ball half.
    Row{"Enemy_DungeonBoss_PhantomGanon", 2, How::low_life_hit, "IsFlyingBattleEnv", false, ""},
    // Morpha's utility.root [3] compares QueryActorLife every frame and sets IsHalfPhase [5] (table value false):
    // a life write is enough, no reaction needed.
    Row{"Enemy_DungeonBoss_Morpha", 2, How::life, "Enemy_DungeonBoss_Morpha_IsHalfPhase", true, ""},
    // Seen in their AI files, no way a test line can start (never a guess: refused with the reason).
    Row{"Enemy_DungeonBoss_Ganondorf", 2, How::none, "", false,
        "his final phase starts inside his chance time or his shockwave punch at low life (IsFinalPhaseStart)"},
    Row{"Enemy_DungeonBoss_Ganon", 2, How::none, "", false,
        "his second half is another actor (Enemy_DungeonBoss_Ganon_SecondHalfBattle)"},
    Row{"Enemy_DungeonBoss_Twinrova", 2, How::none, "", false,
        "the merge is between three actors (Koume, Kotake, Twinrova)"},
    Row{"Enemy_DungeonBoss_Koume", 2, How::none, "", false,
        "the merge is between three actors (Koume, Kotake, Twinrova)"},
    Row{"Enemy_DungeonBoss_Kotake", 2, How::none, "", false,
        "the merge is between three actors (Koume, Kotake, Twinrova)"},
    Row{"Enemy_DungeonBoss_Volvagia", 2, How::none, "", false,
        "DungeonBossVolvagia_BattleState turns inside his own attacks (air dive, rock fall), not by his life"},
    Row{"Enemy_DungeonBoss_Gohma", 2, How::none, "", false,
        "ceiling and ground turn in her own brain (landbattle), no phase key"},
    Row{"Enemy_DungeonBoss_Barinade", 2, How::none, "", false,
        "CurrentFormType follows her root's own counts, what they count is not proven"},
};

constexpr const Row* RowOf(std::string_view boss) {
    for (const Row& r : kRows) {
        if (r.boss == boss) {
            return &r;
        }
    }
    return nullptr;
}

constexpr int PhaseOf(const Row& row, std::int32_t key_value) { return (key_value != 0) == row.second ? 2 : 1; }

// The life the boss is given before the hit of 1: at most 3/8 of its most (his change came at 18 of 42 and at 1 of
// 42 in games), never under 2 (the hit must leave him alive).
constexpr std::int32_t LifeBeforeHit(std::int32_t max) { return std::max<std::int32_t>(2, max * 3 / 8 + 1); }

inline constexpr std::uint64_t kReadUs = 10'000'000;    // its key not read for this long: refused
inline constexpr std::uint64_t kLifeUs = 1'000'000;     // a life write is asked again after this
inline constexpr std::uint64_t kReactUs = 15'000'000;   // a hit's change is waited for this long
inline constexpr std::uint64_t kOrderUs = 120'000'000;  // no open moment for this long: refused
inline constexpr int kMaxHits = 3;

// What the walk sees of the boss this frame.
struct View {
    bool here = false;        // an actor of that name with a life is in our walk
    std::uint8_t owner = 0;   // the player whose game owns it (0: not shared)
    std::uint8_t self = 0;    // us
    std::int32_t life = 0;
    std::int32_t max = 0;
    std::optional<std::int32_t> key;  // Row::key as our game last read it (ours only)
    std::string out_of_reach;         // why no hit is taken now (CoopStrike::OutOfReachWhy); empty: it can be hit
};

struct Order {
    std::string name;
    int phase = 0;
    std::uint64_t seq = 0;       // CoopStrike::Book number
    std::uint64_t since_us = 0;
    std::uint64_t life_us = 0;   // the last life write
    std::uint64_t hit_us = 0;    // the hit whose change is waited for (0: none)
    int hits = 0;
    int was = 0;                 // the phase when first read
    bool said_wait = false;
};

enum class Do { wait, lower, raise, hit, end };
struct Step {
    Do what = Do::wait;
    std::int32_t life = 0;  // lower, raise: the life to give
    std::string say;        // not empty: the answer line (log and the bridge's state.strike)
};

inline std::string Head(const Order& o) { return "bossphase " + o.name + " " + std::to_string(o.phase) + ": "; }

inline Step Next(Order& o, const View& v, std::uint64_t now_us) {
    if (o.since_us == 0) {
        o.since_us = now_us;
    }
    const auto end = [&](std::string text) { return Step{Do::end, 0, Head(o) + std::move(text)}; };
    const Row* row = RowOf(o.name);
    if (row == nullptr || row->how == How::none) {
        return end("refused: no phase change known" +
                   (row != nullptr && !row->why.empty() ? " (" + std::string(row->why) + ")" : std::string()));
    }
    if (o.phase < 1 || o.phase > row->phases) {
        return end("refused: it has phases 1 to " + std::to_string(row->phases));
    }
    if (!v.here) {
        return end("refused: none here with a life");
    }
    if (v.owner != v.self) {
        return end(v.owner == 0 ? std::string("refused: not shared yet (no owner): try again in its fight")
                                : "refused: P" + std::to_string(v.owner) + "'s game owns it: type the line there");
    }
    if (!v.key) {
        if (now_us - o.since_us < kReadUs) {
            return {};
        }
        return end("refused: its phase is not read (blackboard key " + std::string(row->key) + ")");
    }
    const int now = PhaseOf(*row, *v.key);
    if (o.was == 0) {
        o.was = now;
    }
    const std::string seen = "was phase " + std::to_string(o.was) + ", asked " + std::to_string(o.phase) + ", is " +
                             std::to_string(now) + " (" + std::string(row->key) + "=" + std::to_string(*v.key) +
                             ", life " + std::to_string(v.life) + "/" + std::to_string(v.max) + ", " +
                             std::to_string(o.hits) + (row->how == How::life ? " life write" : " hit") +
                             (o.hits == 1 ? "" : "s") + ", " +
                             std::to_string((now_us - o.since_us) / 1000) + " ms)";
    if (now == o.phase) {
        return end((o.hits == 0 ? "already there: " : "done: ") + seen);
    }
    if (now > o.phase) {
        return end("refused: no way back in the game: " + seen);
    }
    if (row->how == How::life) {
        // Two tries: 3/8 of its most, then 1/8 (at least 1); its root turns the phase by itself.
        if (o.hit_us != 0 && now_us - o.hit_us < kReactUs) {
            return {};
        }
        o.hit_us = 0;
        while (o.hits < 2) {
            const std::int32_t to = o.hits == 0 ? LifeBeforeHit(v.max) - 1 : std::max<std::int32_t>(1, v.max / 8);
            ++o.hits;
            if (v.life > to) {
                o.hit_us = now_us;
                return Step{Do::lower, to,
                            Head(o) + "life " + std::to_string(v.life) + " -> " + std::to_string(to) +
                                " (its Life step): its root reads it"};
            }
        }
        return end("refused: its low life made no change: " + seen);
    }
    if (o.hit_us != 0) {
        if (now_us - o.hit_us < kReactUs) {
            return {};
        }
        if (o.hits >= kMaxHits) {
            return end("refused: its hits made no change: " + seen);
        }
        o.hit_us = 0;  // that hit made no change: the next open moment gets another
    }
    if (now_us - o.since_us > kOrderUs) {
        return end("refused: no open moment (" + (v.out_of_reach.empty() ? std::string("none") : v.out_of_reach) +
                   "): " + seen);
    }
    const std::int32_t before = LifeBeforeHit(v.max);
    if (v.life > before || v.life < 2) {
        if (o.life_us != 0 && now_us - o.life_us < kLifeUs) {
            return {};
        }
        o.life_us = now_us;
        const bool lower = v.life > before;
        return Step{lower ? Do::lower : Do::raise, lower ? before : 2,
                    Head(o) + "life " + std::to_string(v.life) + " -> " + std::to_string(lower ? before : 2) +
                        " (its Life step)"};
    }
    if (!v.out_of_reach.empty()) {
        if (std::exchange(o.said_wait, true)) {
            return {};
        }
        return Step{Do::wait, 0, Head(o) + "waiting: " + v.out_of_reach};
    }
    o.hit_us = now_us;
    ++o.hits;
    o.said_wait = false;
    return Step{Do::hit, 0, Head(o) + "hit record of 1 at life " + std::to_string(v.life) + ": its damage reaction"};
}

// Both games' log line when a listed boss's phase key turns (the owner's from its own read, a copy's from the
// owner's samples).
class Watch {
public:
    std::optional<std::string> Seen(std::uint64_t actor, std::string_view name, std::optional<std::int32_t> key,
                                    std::uint8_t owner) {
        const Row* row = RowOf(name);
        if (row == nullptr || row->key.empty() || !key) {
            return std::nullopt;
        }
        if (last_.size() > 32) {
            last_.clear();
        }
        const int now = PhaseOf(*row, *key);
        const auto [it, fresh] = last_.try_emplace(actor, now);
        if (fresh || it->second == now) {
            return std::nullopt;
        }
        const int was = std::exchange(it->second, now);
        return "boss phase: " + std::string(name) + " (owner P" + std::to_string(owner) + ") phase " +
               std::to_string(was) + " -> " + std::to_string(now) + " (" + std::string(row->key) + "=" +
               std::to_string(*key) + ")";
    }
    void Clear() { last_.clear(); }

private:
    std::map<std::uint64_t, int> last_;
};

}  // namespace CoopBossPhase
