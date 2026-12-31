// SPDX-License-Identifier: GPL-3.0-or-later
// Small things that fights played together get while the host's Enhancement option is on (docs/boss-multiplayer.md):
// - Ganon's attacks play faster and hurt more, by how many players are in his fight (kGanonSteps).
// - A Like Like holds its catch about 8 seconds instead of 5.5 (timed 7.3 to 9.5) while a friend is near to free them.
// Solo, with the option off or with one player there, nothing is written: the game's own values.
//
// They are floats an AI graph's blackboard names (coop_pivot.h `ai`). A key is kept on the board itself (per actor) or,
// as the Like Like's is, taken from a parameter file (RestraintParam): that value is in the file's object, one for every actor that uses the file, and stays when the actor is gone. So it is
// changed once however many use it, and put back when the last one is done. Only while it is still what we wrote.
#pragma once

#include <array>
#include <atomic>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "coop_pivot.h"

namespace CoopBossPieces {

using Read = CoopPivot::ReadFn;
using Write = std::function<bool(std::uint64_t address, float value)>;

// ---- Ganon ----
inline constexpr std::array<std::string_view, 2> kGanon{"Enemy_DungeonBoss_Ganon",
                                                        "Enemy_DungeonBoss_Ganon_SecondHalfBattle"};
bool IsGanon(std::string_view actor);

// How much harder his attacks are, by the players in his fight: the one table to tune (percent of the game's own).
// The count is the fight's, fixed by the server for every game alike, as his life is: a player who joins, leaves or
// goes down in the middle does not change his speed under the others.
struct GanonStep {
    unsigned players;  // this many or more
    std::uint16_t speed_pct;
    std::uint16_t damage_pct;  // on top of what Difficulty makes of his hits (coop_difficulty.h Kinds::Mark `extra_pct`)
};
inline constexpr std::array<GanonStep, 3> kGanonSteps{{{2, 120, 125}, {3, 125, 140}, {4, 130, 150}}};
inline constexpr std::uint16_t kGanonMostSpeed = 130;  // never faster, whatever the table says: he stays avoidable
// The row for `players`; under two players the game's own (100).
GanonStep GanonStepFor(unsigned players);
// The percent for his damage: the row's; with the host's "Scale with players" off, the first row's for any group.
std::uint16_t GanonDamagePct(unsigned players, bool scales);
// What he throws (his shockwave and ground shot), not one a Mirror Shield sent back. The boss rings are no hit of his:
// they take their own quarters (coop_boss_rings.h QuartersOf), without this.
bool IsGanonShot(std::string_view actor);
// The percent on his hits now (100: the game's own); the object walk writes it.
std::atomic<std::uint16_t>& TheGanonDamage();
// An AS command of his that is an attack and may play faster (both bodies run the same AI). Not his jump up and
// through the air (JumpAttack_Start, _Loop): the AI sets that move's speed by the animation's frames left, so played
// faster he would land short; his landing (JumpAttack_End) is. Not DoubleChargeWeaponAttack_Demo_*, the middle scene.
bool IsGanonAttack(std::string_view command);
// The rate to play `command` at when the game asks for `rate`: only the game's own 1 is changed, so an owner's rate
// played on a copy (already faster) is never raised twice. None: leave it.
std::optional<float> GanonRate(std::string_view command, float rate, std::uint16_t speed_pct);

// Which of his bodies play their attacks faster now. The object walk writes it, the game's threads read it at each
// play request; nothing in the game is changed but the request itself, so without an entry he is the game's own.
class FastGanons {
public:
    static constexpr std::size_t kMost = 4;
    // This walk's bodies and percents (the ones not given are the game's own again). True: something changed.
    bool Set(const std::map<std::uint64_t, std::uint16_t>& now);
    std::uint16_t Of(std::uint64_t actor) const noexcept;  // 0: not one of them
    bool Any() const noexcept { return any_.load(std::memory_order_relaxed); }

private:
    // actor << 16 | percent (an address has 48 bits), so a reader never sees one body's percent on another.
    std::array<std::atomic<std::uint64_t>, kMost> rows_{};
    std::atomic<bool> any_{false};
};
FastGanons& TheFastGanons();

// Ganon's fight under Multiplayer fights, per body (by its shared id). Asked as an open fight: a game that loads his
// scene first counts one player, and the next one in before his first lost life turns it on for both. Over when he is
// dead or gone, so a retry asks anew.
struct FightCalls {
    std::function<bool(std::uint64_t id)> on;    // CoopEnhance::ForFight, open
    std::function<void(std::uint64_t id)> hurt;  // CoopEnhance::Hurt
    std::function<void(std::uint64_t id)> over;  // CoopEnhance::End
};
class OpenFights {
public:
    // One live body this walk; `lost_life`: under its full life. Whether the fight's changes are on.
    bool Step(std::uint64_t id, bool lost_life, const FightCalls& calls);
    // The bodies alive this walk: every other fight asked for is over.
    void Keep(const std::set<std::uint64_t>& alive, const FightCalls& calls);
    void Forget() { asked_.clear(); }

private:
    std::set<std::uint64_t> asked_;
};

// ---- Like Like ----
inline constexpr std::string_view kLikeLike = "Enemy_LikeLike";
// Enemy_LikeLike.action.BasicAttack.module: frames (60 a second) it keeps its catch; read as the hold starts.
inline constexpr std::array<std::string_view, 1> kHoldKeys{"GachaInputFrame"};
inline constexpr float kHoldFrames = 480.0f;  // 8 s by the number (its own: 330); timed 7.3 to 9.5 s against 5.2 to 5.5
inline constexpr float kFriendNearM = 30.0f;  // a friend this near can come and hit it

// ---- floats on an actor's AI boards ----
namespace board {
inline constexpr std::uint64_t kNamesF32 = 0x18;  // in the AINB's name table: u16 count, u16 first
inline constexpr std::uint64_t kCount = 0x40;
inline constexpr std::uint64_t kValues = 0x48;
inline constexpr std::uint64_t kBindCount = 0xb0;
inline constexpr std::uint64_t kBinds = 0xb8;
inline constexpr std::uint64_t kBindParam = 0x8;   // in a bind: where the parameter file's value is; 0: none
inline constexpr std::uint64_t kSharedF32 = 0x48;  // in [board + ai::kBoardShared]: a bit per float its setter leaves alone
}  // namespace board
struct FloatPlace {
    std::uint64_t at = 0;
    bool param = false;  // in a parameter file's object: other actors read the same one
};
// Where the float `name` of board `in` is, as the game's own getter finds it; none when the board does not name it, takes
// it from another board, or a read fails.
std::optional<FloatPlace> FindFloat(const Read& read, std::uint64_t in, std::string_view name);
std::optional<std::uint64_t> FloatAt(const Read& read, std::uint64_t in, std::string_view name);

// What the game's own value of a key can be. Anything else is not that value: left alone, and said.
struct Range {
    float low = 0, high = 0;
};
inline constexpr Range kHoldRange{60.0f, 1800.0f};  // frames (the Like Like's file: 330)

// The floats we changed, by actor, with what they were.
class Tuner {
public:
    // Sets every key of `keys` on `actor`'s boards to `value`. Looks at the boards only when
    // the actor is new, ours were overwritten, or (nothing found) every kRetryMs. Answers how many floats it wrote now.
    std::size_t Set(std::uint64_t actor, const std::string_view* keys, std::size_t count, float value,
                    Range range, std::uint64_t now_ms, const Read& read, const Write& write);
    std::size_t Restore(std::uint64_t actor, const Read& read, const Write& write);
    std::size_t RestoreAll(const Read& read, const Write& write);
    std::vector<std::uint64_t> Actors() const;
    bool Any() const { return !actors_.empty(); }
    // For the log. What the last Set wrote: "GachaInputFrame 330 to 480, ...".
    const std::string& Wrote() const { return wrote_; }
    // The values the last Set found outside their range, each told once per actor until Forget; empty: none.
    const std::string& Odd() const { return odd_; }
    // Whether Set has looked for kMissMs and found none of the actor's keys: true once per actor until Forget.
    bool Missed(std::uint64_t actor, std::uint64_t now_ms);
    void Forget() {
        missed_.clear();
        odd_said_.clear();
        actors_.clear();
        params_.clear();
    }
    static constexpr std::uint64_t kRetryMs = 500;
    static constexpr std::uint64_t kMissMs = 5000;

private:
    struct Entry {
        std::uint64_t board = 0, file = 0, at = 0;
        float was = 0, wrote = 0;
        bool param = false;
    };
    struct Param {  // a parameter file's float we changed, by its address
        float was = 0, wrote = 0;
        std::set<std::uint64_t> users;
    };
    struct Actor {
        std::uint64_t looked_ms = 0;
        std::uint64_t first_ms = 0;
        bool found = false;  // a value of its keys was there, changed or not
        std::vector<Entry> entries;
    };
    bool Ours(const Entry& e, const Read& read) const;
    bool PutBack(std::uint64_t actor, const Entry& e, const Read& read, const Write& write);
    std::map<std::uint64_t, Actor> actors_;
    std::map<std::uint64_t, Param> params_;
    std::string wrote_, odd_;
    std::set<std::uint64_t> missed_;                               // told so already
    std::set<std::pair<std::uint64_t, std::string>> odd_said_;     // (actor, key)
};

}  // namespace CoopBossPieces
