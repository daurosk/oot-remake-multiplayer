// SPDX-License-Identifier: GPL-3.0-or-later
//
// build-boss-weak-points-p0-0152 (design-boss-weak-points-all-players-0153, phase 0): LOG LINES ONLY. What a boss's
// weak point does in this game, so one normal two-player boss session settles the design's open points:
// - 2a, who pulls and eats King Dodongo's bomb: his own flags ("flags of"), each bomb near him while he inhales
//   ("bomb near") and where one was when it went ("bomb gone");
// - 2c, the hit record of each kind of shot ("hit record");
// - 2d, why a copy takes no hit (Gohma on the ceiling): its guard as it changes ("guard of") and, for each of our shots
//   that ended near a boss, what that boss's guard was and whether any boss's damage step took a hit ("shot end").
// Every line starts "coop: weak point: ". Nothing here writes to the game, sends anything or decides anything: the two
// walks (coop_objects.cpp, coop_spawn.cpp) tell it what they read, and log what Take() gives back. Only in a session and
// only with a boss in the walk (hit records: any enemy); every line is capped per fight (kFightGapUs without a boss
// ends one) or, for hit records, said once per kind.
//
// From the game's files (pack Enemy_DungeonBoss_Dodongo / _Gohma, AI and blackboard tables): his inhale is
// DungeonBossDodongo.action.basicattack, whose node ExecuteDodongoVacuumBomb pulls the bomb while the animation's hold
// event is on; that action alone opens him (DungeonBossDodongo_IsInvincible false on Enter, true on Leave; it starts
// true), and DodongoCommon_IsEatBomb is the eating (interruptweakpointhit clears it). A copy runs none of that action.
// Gohma's guard is the blackboard bool DungeonBossGohma_IsEnabledGuard (it starts true).
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace CoopWeakPointLog {

using Place = std::array<float, 3>;

inline constexpr std::uint64_t kFreshUs = 1'000'000;      // a boss read this lately is here
inline constexpr std::uint64_t kFightGapUs = 10'000'000;  // no boss for this long: the next one is a new fight
inline constexpr std::uint64_t kShotWaitUs = 500'000;     // how long after a shot's end a hit is waited for
inline constexpr std::uint64_t kShotBeforeUs = 200'000;   // a hit read this much before the end is that shot's too
inline constexpr std::uint64_t kBombEveryUs = 200'000;    // a bomb near him: a line this often
inline constexpr float kShotNearM = 25.0f;
inline constexpr float kBombNearM = 20.0f;
inline constexpr float kBombGoneM = 12.0f;
inline constexpr std::size_t kGuardLines = 60;  // each a fight
inline constexpr std::size_t kFlagLines = 80;
inline constexpr std::size_t kShotLines = 40;
inline constexpr std::size_t kBombLines = 90;
inline constexpr std::size_t kLinesPerBomb = 15;
inline constexpr std::size_t kGoneLines = 30;
inline constexpr std::size_t kRecordLines = 120;  // a run
inline constexpr std::size_t kRecordsPerKind = 4;  // of one enemy, attacker and item

// The boss flags (blackboard bools) said here, by the boss's actor name ("": every boss).
struct Flag {
    std::string_view actor;
    std::string_view key;
};
inline constexpr std::array kFlags{
    Flag{"Enemy_DungeonBoss_Dodongo", "DodongoCommon_IsVacuumBomb"},
    Flag{"Enemy_DungeonBoss_Dodongo", "DodongoCommon_IsEatBomb"},
    Flag{"Enemy_DungeonBoss_Dodongo", "DodongoCommon_IsExplodeBombRequest"},
    Flag{"Enemy_DungeonBoss_Dodongo", "DungeonBossDodongo_IsKeepInhale"},
    Flag{"Enemy_DungeonBoss_Dodongo", "DungeonBossDodongo_IsInvincible"},
    Flag{"Enemy_DungeonBoss_Dodongo", "DungeonBossDodongo_IsValidWeakPoint"},
    Flag{"Enemy_DungeonBoss_Gohma", "DungeonBossGohma_IsEnabledGuard"},
    Flag{"Enemy_DungeonBoss_Gohma", "DungeonBossGohma_IsChanceTime"},
    Flag{"", "DungeonBossCommon_IsChanceTime"},
};
using Flags = std::array<std::optional<bool>, kFlags.size()>;  // (not this boss's, or not read: none)
constexpr std::array<std::int32_t, kFlags.size()> NoIndexes() {
    std::array<std::int32_t, kFlags.size()> a{};
    for (auto& i : a) {
        i = -1;
    }
    return a;
}

// Where an actor's flags are, found once per actor by name (the blackboard's bool group, as coop_brain_state.h's addr
// has it: name count +0x188, names +0x190, value count +0x198, values +0x1a0, one byte each). Not found: tried again
// kTries times, kRetryUs apart, then left alone. `read(address, out, size)` reads guest memory, false when it cannot.
class FlagReader {
public:
    static constexpr std::uint64_t kRetryUs = 1'000'000;
    static constexpr int kTries = 5;
    static constexpr std::int32_t kMaxNames = 1024;
    static constexpr std::size_t kMaxActors = 64;

    template <typename Read>
    Flags Get(std::uint64_t actor, std::string_view name, std::uint64_t now_us, Read&& read) {
        Flags out{};
        std::uint64_t table = 0, holder = 0, board = 0;
        if (!read(actor + 0x270, &table, sizeof table) || table == 0 || !read(table, &holder, sizeof holder) ||
            holder == 0 || !read(holder + 0x10, &board, sizeof board) || board == 0 || board == ~std::uint64_t{0}) {
            return out;
        }
        if (at_.size() >= kMaxActors && at_.count(actor) == 0) {
            at_.clear();
        }
        Found& f = at_[actor];
        if (f.board != board || f.name != name) {  // (a new actor at a used address)
            f = Found{};
            f.board = board;
            f.name = std::string(name);
        }
        if (!f.found && f.tries < kTries && (f.tries == 0 || now_us - f.tried_us >= kRetryUs)) {
            ++f.tries;
            f.tried_us = now_us;
            Find(f, read);
        }
        if (!f.found) {
            return out;
        }
        std::uint64_t values = 0;
        if (!read(board + 0x1a0, &values, sizeof values) || values == 0) {
            return out;
        }
        for (std::size_t k = 0; k < kFlags.size(); ++k) {
            std::uint8_t v = 0;
            if (f.index[k] >= 0 && read(values + static_cast<std::uint64_t>(f.index[k]), &v, sizeof v)) {
                out[k] = v != 0;
            }
        }
        return out;
    }

private:
    struct Found {
        std::uint64_t board = 0;
        std::string name;
        bool found = false;
        int tries = 0;
        std::uint64_t tried_us = 0;
        std::array<std::int32_t, kFlags.size()> index = NoIndexes();
    };
    template <typename Read>
    static void Find(Found& f, Read&& read) {
        std::int32_t names = 0, values = 0;
        std::uint64_t names_at = 0;
        if (!read(f.board + 0x188, &names, sizeof names) || !read(f.board + 0x198, &values, sizeof values) ||
            !read(f.board + 0x190, &names_at, sizeof names_at) || names <= 0 || names > kMaxNames || names_at == 0) {
            return;
        }
        std::vector<std::uint64_t> at(static_cast<std::size_t>(names));
        if (!read(names_at, at.data(), at.size() * sizeof(std::uint64_t))) {
            return;
        }
        for (std::size_t k = 0; k < kFlags.size(); ++k) {
            const Flag& flag = kFlags[k];
            if (!flag.actor.empty() && flag.actor != f.name) {
                continue;
            }
            std::string text(flag.key.size() + 1, '\1');  // (its end too: a longer key is another one)
            for (std::size_t i = 0; i < at.size() && static_cast<std::int64_t>(i) < values; ++i) {
                if (at[i] != 0 && read(at[i], text.data(), text.size()) && text.back() == '\0' &&
                    std::string_view(text.data(), flag.key.size()) == flag.key) {
                    f.index[k] = static_cast<std::int32_t>(i);
                    f.found = true;
                    break;
                }
            }
        }
    }
    std::map<std::uint64_t, Found> at_;
};

// The actor's "takes no hit now" words (CoopBossNative::HitGuard, copied field by field).
struct Guard {
    bool read = false;
    std::int32_t names = 0;  // invincibilities by name
    std::int32_t other = 0;
    std::uint32_t life_flags = 0;
    std::int32_t bodies = 0;
    std::int32_t no_hit_bodies = 0;
    bool takes_no_hit = false;
    bool operator==(const Guard&) const = default;
};

// One boss or part, one walk.
struct Boss {
    std::uint64_t actor = 0;
    std::string name;
    Place at{};
    std::string animation;
    std::uint8_t owner = 0;  // the player whose boss it is (0: not shared)
    bool ours = false;
    Guard guard{};
    std::optional<std::uint32_t> waiting_id = std::nullopt;  // the hit record waiting in its Life component
    std::optional<std::uint32_t> taken_id = std::nullopt;    // the one its damage step took last
    bool hit = false;  // its damage step took a hit of this game's own in this walk
    Flags flags{};
};

struct Bomb {
    std::uint64_t actor = 0;
    std::string name;
    Place at{};
    bool copy = false;  // another player's
};

inline float Distance(const Place& a, const Place& b) {
    return std::hypot(a[0] - b[0], a[1] - b[1], a[2] - b[2]);
}

class Log {
public:
    // The objects walk: each boss and part, each walk.
    void See(Boss b, std::uint64_t now_us) {
        std::lock_guard lock(mutex_);
        if (last_boss_us_ == 0 || now_us > last_boss_us_ + kFightGapUs) {
            NewFight();
        }
        last_boss_us_ = std::max<std::uint64_t>(now_us, 1);
        if (bosses_.size() >= 64 && bosses_.count(b.actor) == 0) {
            bosses_.clear();
        }
        const auto [it, fresh] = bosses_.try_emplace(b.actor);
        Known& k = it->second;
        const bool other = fresh || k.b.name != b.name;
        if (other) {
            k = Known{};
        }
        const bool side = !other && (k.b.owner != b.owner || k.b.ours != b.ours);
        if (b.guard.read && (other || side || !(k.b.guard == b.guard)) && guard_lines_ < kGuardLines) {
            ++guard_lines_;
            Say("guard of " + Who(b) + ": " + (other ? "first read, " : side ? "changed hands, " : "") +
                GuardText(b.guard) + ", playing '" + b.animation + "'");
        }
        std::string changed;
        for (std::size_t i = 0; i < kFlags.size(); ++i) {
            if (b.flags[i] && (other || k.b.flags[i] != b.flags[i])) {
                changed += (changed.empty() ? "" : ", ") + std::string(kFlags[i].key) + (*b.flags[i] ? "=1" : "=0");
            }
        }
        if (!changed.empty() && flag_lines_ < kFlagLines) {
            ++flag_lines_;
            Say("flags of " + Who(b) + ": " + changed + ", playing '" + b.animation + "'");
        }
        if (b.hit) {
            k.hit_us = std::max<std::uint64_t>(now_us, 1);
        }
        k.seen_us = now_us;
        k.b = std::move(b);
    }

    // The objects walk: a hit of this game's own that an enemy's damage step took. `words`: its kind words
    // (CoopHitReplay::kRecKind up to kRecKindEnd). `item`: the DamageCause of our newest shot, -1 none.
    template <typename Words>
    void HitRecord(std::string_view enemy, std::string_view attacker, bool ours, int item, const Words& words,
                   std::uint32_t strength, std::int32_t amount) {
        std::string text;
        char buf[24];
        for (const std::uint32_t w : words) {
            std::snprintf(buf, sizeof buf, "%s%08x", text.empty() ? "" : " ", static_cast<unsigned>(w));
            text += buf;
        }
        std::snprintf(buf, sizeof buf, " +2d0 %08x", static_cast<unsigned>(strength));
        text += buf;
        const std::string kind = std::string(enemy) + "|" + std::string(attacker) + "|" + std::to_string(item);
        std::lock_guard lock(mutex_);
        if (record_lines_ >= kRecordLines) {
            return;
        }
        std::vector<std::string>& said = records_[kind];
        if (said.size() >= kRecordsPerKind || std::find(said.begin(), said.end(), text) != said.end()) {
            return;
        }
        said.push_back(text);
        ++record_lines_;
        Say("hit record on " + std::string(enemy) + " by '" + std::string(attacker) + "' (" +
            (ours ? "ours" : "not read as ours") + ", our newest shot's cause " + std::to_string(item) + "): amount " +
            std::to_string(amount) + ", +250 [" + text + "]");
    }

    // Whether a boss was read lately: the spawn walk builds its bomb list only then.
    bool BossHere(std::uint64_t now_us) const {
        std::lock_guard lock(mutex_);
        return last_boss_us_ != 0 && now_us <= last_boss_us_ + kFreshUs;
    }

    // The spawn walk: one of our shots ended (or a return shot turned) at `at`. Said once its answer is known.
    void ShotEnd(std::string_view name, std::string_view how, const Place& at, std::uint64_t now_us) {
        std::lock_guard lock(mutex_);
        const Known* k = Nearest(at, now_us, kShotNearM, "");
        if (k == nullptr || shot_lines_ >= kShotLines) {
            return;
        }
        ++shot_lines_;
        char buf[160];
        std::snprintf(buf, sizeof buf, " %.*s at %.1f %.1f %.1f, %.1f m from ", static_cast<int>(how.size()),
                      how.data(), at[0], at[1], at[2], Distance(at, k->b.at));
        std::string text = "shot end: our " + std::string(name) + buf + Who(k->b) + " (at ";
        std::snprintf(buf, sizeof buf, "%.1f %.1f %.1f", k->b.at[0], k->b.at[1], k->b.at[2]);
        text += std::string(buf) + "), playing '" + k->b.animation + "', " + GuardText(k->b.guard) +
                FlagsText(k->b.flags) + ", record waiting " + Id(k->b.waiting_id) + " taken " + Id(k->b.taken_id);
        shots_.push_back({now_us, std::move(text)});
    }

    // The spawn walk, each walk while BossHere: every bomb and bombchu on the list.
    void Bombs(const std::vector<Bomb>& bombs, std::uint64_t now_us) {
        std::lock_guard lock(mutex_);
        for (const Bomb& b : bombs) {
            const Known* k = Nearest(b.at, now_us, kBombNearM, "Enemy_DungeonBoss_Dodongo");
            if (k == nullptr) {
                bombs_.erase(b.actor);
                continue;
            }
            const float off = Distance(b.at, k->b.at);
            const auto [it, fresh] = bombs_.try_emplace(b.actor);
            Track& t = it->second;
            if (!fresh && t.b.name != b.name) {
                t = Track{};
            }
            float speed = 0.0f;
            float closing = 0.0f;
            if (t.seen_us != 0 && now_us > t.seen_us) {
                const float dt = static_cast<float>(now_us - t.seen_us) / 1e6f;
                speed = Distance(b.at, t.b.at) / dt;
                closing = (t.off - off) / dt;
            }
            t.b = b;
            t.off = off;
            t.seen_us = std::max<std::uint64_t>(now_us, 1);
            if (Inhales(k->b) && t.lines < kLinesPerBomb && bomb_lines_ < kBombLines &&
                (t.said_us == 0 || now_us - t.said_us >= kBombEveryUs)) {
                t.said_us = std::max<std::uint64_t>(now_us, 1);
                ++t.lines;
                ++bomb_lines_;
                char buf[200];
                std::snprintf(buf, sizeof buf,
                              " at %.2f %.2f %.2f, %.2f m from him (at %.2f %.2f %.2f), speed %.1f m/s, closing %.1f m/s; ",
                              b.at[0], b.at[1], b.at[2], off, k->b.at[0], k->b.at[1], k->b.at[2], speed, closing);
                Say("bomb near: " + Whose(b) + buf + Who(k->b) + " playing '" + k->b.animation + "'" +
                    FlagsText(k->b.flags));
            }
        }
        for (auto it = bombs_.begin(); it != bombs_.end();) {
            const Track& t = it->second;
            if (std::any_of(bombs.begin(), bombs.end(), [&](const Bomb& b) { return b.actor == it->first; })) {
                ++it;
                continue;
            }
            const Known* k = Nearest(t.b.at, now_us, kBombGoneM, "Enemy_DungeonBoss_Dodongo");
            if (k != nullptr && gone_lines_ < kGoneLines) {
                ++gone_lines_;
                char buf[120];
                std::snprintf(buf, sizeof buf, ", last at %.2f %.2f %.2f, %.2f m from him; ", t.b.at[0], t.b.at[1],
                              t.b.at[2], t.off);
                Say("bomb gone: " + Whose(t.b) + buf + Who(k->b) + " playing '" + k->b.animation + "'" +
                    FlagsText(k->b.flags));
            }
            it = bombs_.erase(it);
        }
    }

    // The lines due now, for the caller's log.
    std::vector<std::string> Take(std::uint64_t now_us) {
        std::lock_guard lock(mutex_);
        for (auto it = shots_.begin(); it != shots_.end();) {
            if (now_us < it->at_us + kShotWaitUs) {
                ++it;
                continue;
            }
            std::string took;
            for (const auto& [actor, k] : bosses_) {
                if (k.hit_us != 0 && k.hit_us + kShotBeforeUs >= it->at_us) {
                    took += (took.empty() ? "" : ", ") + k.b.name;
                }
            }
            Say(it->text + (took.empty() ? "; NO hit taken by any boss in 0.5 s" : "; hit taken by " + took));
            it = shots_.erase(it);
        }
        return std::exchange(lines_, {});
    }

private:
    struct Known {
        Boss b;
        std::uint64_t seen_us = 0;
        std::uint64_t hit_us = 0;
    };
    struct Shot {
        std::uint64_t at_us = 0;
        std::string text;
    };
    struct Track {
        Bomb b;
        float off = 0.0f;
        std::uint64_t seen_us = 0;
        std::uint64_t said_us = 0;
        std::size_t lines = 0;
    };

    void NewFight() {
        bosses_.clear();
        bombs_.clear();
        guard_lines_ = flag_lines_ = shot_lines_ = bomb_lines_ = gone_lines_ = 0;
    }
    void Say(std::string line) { lines_.push_back(std::move(line)); }
    static std::string Who(const Boss& b) {
        return (b.ours ? "our " : b.owner != 0 ? "our copy of P" + std::to_string(b.owner) + "'s " : "the unshared ") +
               b.name;
    }
    static std::string Whose(const Bomb& b) { return (b.copy ? "another player's " : "our own ") + b.name; }
    static std::string Id(const std::optional<std::uint32_t>& id) {
        char buf[16];
        std::snprintf(buf, sizeof buf, "%#x", static_cast<unsigned>(id.value_or(0)));
        return id ? buf : "?";
    }
    static std::string GuardText(const Guard& g) {
        if (!g.read) {
            return "guard not read";
        }
        char buf[120];
        std::snprintf(buf, sizeof buf, "%s (invincible %d+%d, life flags %#x, no-hit bodies %d of %d)",
                      g.takes_no_hit ? "TAKES NO HIT" : "takes hits", static_cast<int>(g.names),
                      static_cast<int>(g.other), static_cast<unsigned>(g.life_flags),
                      static_cast<int>(g.no_hit_bodies), static_cast<int>(g.bodies));
        return buf;
    }
    static std::string FlagsText(const Flags& flags) {
        std::string s;
        for (std::size_t i = 0; i < kFlags.size(); ++i) {
            if (flags[i]) {
                s += ", " + std::string(kFlags[i].key) + (*flags[i] ? "=1" : "=0");
            }
        }
        return s;
    }
    static bool Inhales(const Boss& b) {
        return b.animation.find("Inhale") != std::string::npos || b.flags[0].value_or(false);
    }
    const Known* Nearest(const Place& at, std::uint64_t now_us, float within, std::string_view name) const {
        const Known* best = nullptr;
        float best_off = within;
        for (const auto& [actor, k] : bosses_) {
            const float off = Distance(at, k.b.at);
            if (now_us <= k.seen_us + kFreshUs && (name.empty() || k.b.name == name) && off <= best_off) {
                best = &k;
                best_off = off;
            }
        }
        return best;
    }

    mutable std::mutex mutex_;
    std::uint64_t last_boss_us_ = 0;
    std::map<std::uint64_t, Known> bosses_;
    std::map<std::uint64_t, Track> bombs_;
    std::vector<Shot> shots_;
    std::map<std::string, std::vector<std::string>> records_;
    std::vector<std::string> lines_;
    std::size_t guard_lines_ = 0;
    std::size_t flag_lines_ = 0;
    std::size_t shot_lines_ = 0;
    std::size_t bomb_lines_ = 0;
    std::size_t gone_lines_ = 0;
    std::size_t record_lines_ = 0;
};

inline Log& TheLog() {
    static Log log;
    return log;
}

} // namespace CoopWeakPointLog
