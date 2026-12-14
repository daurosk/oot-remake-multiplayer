// SPDX-License-Identifier: GPL-3.0-or-later
// The count gate (reports/design-form-unlock-counts.md v3.1, phase 2a): whether an enemy's death adds to the game's own
// saved kill counter (DefeatedEnemyNum.<kind>, the form unlock counts).
//
// The game adds a kill in ONE function, main+0x94ba80 (called from the death procedure at main+0x2de76ec and from its
// thin caller main+0x94ba60): x0 is a component, [x0+0x18] its actor; it returns at once unless bit 0x800 of the halfword
// [x0+0x2c] is set, clears that bit, then adds 1 to the kind's counter, with no killer check. Hookshot wraps it (patch
// 0070, hos_coop_kill_count.h); at phase 0 the module asks Decide. "count": the game's function runs untouched. "no":
// the module clears bit 0x800 as the function would and the function is not run. A kill for a player whose own game
// did not count it comes as KILL_CREDIT (one add). So every count has one cause, solo and co-op, with no time window and
// no lowering of a saved counter.
//
// Hookshot only: the Lichii emulator has no wrap, so there copies, hall kills and no-hit deaths count as in 0.13.x.
// Pure: no game reads (the wrap's handler in hookshot/src/coop_hookshot.cpp reads the facts).
#pragma once

#include <cstdint>
#include <mutex>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>

namespace CoopKillGate {

// The gate's answer, in rule order (the first that holds decides).
enum class Why : std::uint8_t {
    off,            // 1. forms off: the game's own answer (nothing of ours)
    hall,           // 2. our scene is one of the Boss Rush hall's 27 scenes: no
    rogue,          // 2b. a Trial of Courage run is on (design-rogue-hordes P1, after hall): no; a run's kills never move
                    //    the story's counts (field arena 8: a placed enemy's kill in a run too)
    copy,           // 3. the actor is our copy of another game's enemy: no (its owner game decides who gets it)
    credited,       // 4. our enemy whose kill went to another player (CreditKill): no (that player's KILL_CREDIT adds it)
    never_hit,      // 5. its Life never took a hit (Life+0x1b94 read 0xffffffff): no (owner 12-04: "a death with no
                    //    player's hit does not count"; a Stalchild's dawn death; design-form-kill-gate-on-0143 phase 2)
    no_player_hit,  // 6. its last taken hit's attacker is not a player's (another enemy, an enemy shot not our own
                    //    form's): no
    count,          // 7. else: the game's count
};
const char* NameOf(Why why);

// Who made the enemy's last taken hit, as rule 5 sees it (Classify).
enum class Attacker : std::uint8_t {
    none,        // no attacker the game still names at the count call: in the logs every death reads so (765 of 765,
                 // 12-05 .. 12-10), a player's hit included, so "none" counts; never hit is rule 5's taken id instead
    player,      // anything else: our Link, his held piece, a bomb, our own shots, our form (CoopForm_*), a boulder
    enemy,       // an Enemy_* actor
    enemy_shot,  // an enemy's or boss's shot (CoopEnemyShots::IsEnemyShot)
    own_form_shot,  // v3.3 (phase 2b step 2x): an enemy shot OUR OWN FORM made (our Dodongo form's fire): a player's
};
const char* NameOf(Attacker attacker);
// `attacker` the actor the game names as the last taken hit's attacker (0: none), `name` its actor name, `enemy_shot`
// CoopEnemyShots::IsEnemyShot(name), `own_form_shot` OwnFormShot(its makers, our form's enemy) (only read for an enemy
// shot). Known flaw, accepted (design v3.3): a REAL Dodongo's fire killing an enemy while we are a Dodongo counts for us.
Attacker Classify(std::uint64_t attacker, std::string_view name, bool enemy_shot, bool own_form_shot = false);
// Whether a shot whose makers' names start with `makers` (CoopEnemyShots::MakersOf) is one our live form makes:
// `form_enemy` the live form's source enemy (kKinds `enemy`, e.g. Enemy_Dodongo; empty: we are not formed).
bool OwnFormShot(std::span<const std::string_view> makers, std::string_view form_enemy);

// The id Life+0x1b94 holds while the Life step has taken no hit record (CoopHitReplay::kNoId; the logs: 8 Enemy_MoblinClub
// shock waves and a Phantom Ganon horse, things no hit lands on, read it; every enemy a player fought reads a real id,
// 0 included).
inline constexpr std::uint32_t kNeverHitId = 0xffffffffu;
// Rule 5's fact (design-form-kill-gate-on-0143 phase 2, review MUST): never hit only when the Life was read (actor,
// components table and Life all read and non-zero, and the +0x1b94 read itself worked: `life_read`) AND it read
// kNeverHitId. A read that failed (or an actor with no Life) is NOT never hit: it counts as before, logged life=unread.
constexpr bool NeverHit(bool life_read, std::uint32_t taken) {
    return life_read && taken == kNeverHitId;
}

struct Facts {
    bool switch_on = false;   // forms on (CoopEnemyFormsGame::SwitchOn)
    bool hall = false;        // IsHall(our scene)
    bool rogue = false;       // a Trial of Courage run is on (CoopRogueDirector::RunOn)
    bool copy = false;        // the table: a copy of another game's enemy
    bool credited = false;    // the table: its kill was credited to another player
    bool never_hit = false;   // NeverHit(the Life read, its taken id)
    Attacker attacker = Attacker::none;
};
struct Verdict {
    Why why = Why::off;
    bool counted = true;  // false: the module clears bit 0x800 and the game's add is not run
};
Verdict Decide(const Facts& facts);

// The hall's scenes (coop_hall_scenes.inc, written by tools/puppet_pack/form_thresholds.py from romfs Banc/DreamWorld:
// the 25 Boss Rush fight stages, BossRushIntervalRoom, EnemyMuseum), sorted.
std::span<const std::string_view> HallScenes();
bool IsHall(std::string_view scene);

// The log line of one decision: "kill-gate <name or 0x address> scene=<s> why=<word> attacker=<name or none>
// taken=<id> counted=<0|1>", and " life=unread" when the Life was not read (`life_read` false: taken is no reading).
std::string Line(std::string_view name, std::uint64_t actor, std::string_view scene, const Verdict& verdict,
                 std::string_view attacker_name, Attacker attacker, std::uint32_t taken, bool life_read = true);

// The published table (any thread, under its lock): what the objects sync knows of each enemy actor in our game.
// Written by the sync each walk (Publish, phase 2b) and at once by CreditKill (MarkCredited, before our enemy's death
// procedure can run); read by the wrap's handler on the game's thread. Empty (solo, or before the sync's first walk):
// nothing is a copy and nothing is credited, so the gate is complete for solo.
class Table {
public:
    struct Member {
        std::uint64_t actor = 0;
        bool copy = false;      // our copy of another game's enemy
        bool credited = false;  // our enemy whose kill went to another player
    };
    struct Entry {
        bool copy = false;
        bool credited = false;
    };
    // The walk's members replace the table. A MarkCredited mark of an actor still listed is kept.
    void Publish(std::span<const Member> members);
    void MarkCredited(std::uint64_t actor);
    Entry Look(std::uint64_t actor) const;
    void Forget();
    // Our scene (the frame's reading; solo too), for rule 2.
    void SetScene(std::string_view scene);
    std::string Scene() const;
    std::size_t Size() const;

private:
    mutable std::mutex mutex_;
    std::unordered_map<std::uint64_t, Entry> entries_;
    std::string scene_;
};
Table& TheTable();

}  // namespace CoopKillGate
