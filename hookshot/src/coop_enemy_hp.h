// design-enemy-health-display (reports/design-enemy-health-display.md), phase 0: the probe. Our live Z-target's life,
// read on the game's thread and LOGGED only (nothing drawn, nothing sent, no protocol change), so the owner's rc log
// says which actor Navi's id names on each enemy, boss and part, whether it has a Life value and how many life points
// a hit takes (the design's Not-proven 1 and 2). At most kMaxLines lines a session.
// Phase 3: on only with Settings > Game > Enemy hearts (LICHII_COOP_ENEMY_HEARTS=1; off: no read, no call at all); the
// probe's state then feeds the party HUD's foe block (Shown, HeartQuarters) every frame, after the line cap too (the cap stops lines, not reads).
//
// Lines (`enemy-hp: ` first):
//   show <actor name> life=N max=N src=own    a new target, or the life / max of the one shown changed
//   show <actor name> life=- max=- src=none   a new target with no readable life (no Life component or value entry,
//                                             max <= 0): phase 1 shows nothing for it
//   hide unlock    the lock ended (said kLingerMs later; a new lock on it in between keeps it)
//   hide dead      the target's life reached 0 (said kLingerMs later)
//   hide unload    the target's actor left the actor list (at once)
//   hide no-actor  the lock's id is on no actor of the list (looked for again every kFindEveryFrames frames)
//   hide no-life   the target shown had a life and it can no longer be read
//   hide player    the target is a player's body (phase 2 names them; phase 0 never does)
//   hide menu      a game menu came up (at once)
//   hide no-part   phase 1: no free pack slot (NoPart; once a target)
//   show <actor name> life=N max=N src=owner  phase 2: a boss copy, its life its owner's (Sync owner_life through
//                                             CoopObjects::OwnerLives); a switch own <-> owner (hand-over) says it again
// Phase 2 (guess lines, owner 12-08 guess rule; `enemy-hp guess: ` first, once each, Guesses):
//   kPointsPerHeart=4: <name> max=N pct=P -> E points as H hearts xPer (confirm or overturn: ...)   once per enemy kind
//   owner_life fresh: <name> src=owner life=N (confirm or overturn: ...)                           once a session
//
// Life -> hearts (section 2, the ONE rule): Eff and HeartsFor; phase 1 draws them, phase 0 only tests them.
#pragma once

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace CoopPuppet {
class Guest;
}
namespace CoopFairy {
class IdActor;
}

namespace CoopEnemyHp {

inline constexpr int kPointsPerHeart = 4;         // life points a heart (Not-proven 2: the P0 lines settle it)
inline constexpr int kMaxHearts = 20;             // the pack's 20 whole hearts (coop_party_hud.h)
inline constexpr std::uint64_t kLingerMs = 2000;  // kept after the lock ends or the target dies
inline constexpr int kMaxLines = 40;              // lines a session
inline constexpr std::uint64_t kFindEveryFrames = 30;  // a lock's id not on the list: looked for again this often

// The Life read (lichii/hook/coop_objects.cpp header + kLifeValue / kLifeMax; coop_hookshot.cpp's Life step reads the
// same): component = [[actor + 0x270] + 0x2b8] (CoopBossNative::addr::kActorComponents / kComponentLife), life s32 at
// [component + 0x1c10] + 8, max s32 at [component + 0x1c18] + 8.
inline constexpr std::uint64_t kLifeValue = 0x1c10;
inline constexpr std::uint64_t kLifeMax = 0x1c18;
inline constexpr std::uint64_t kEntryValue = 8;

struct Life {
    std::int32_t life = 0;
    std::int32_t max = 0;
    std::uint64_t component = 0;  // the Life component read (phase 2: PctFor, OwnerLives); 0 not known
};

// ceil(raw x pct / 100); pct <= 0 counts as 100 (no Kind). raw <= 0 -> raw.
std::int32_t Eff(std::int32_t raw, int pct);

struct Hearts {
    int hearts = 0;    // whole hearts shown (1..kMaxHearts)
    int quarters = 0;  // quarters filled (0..hearts x 4)
    int per = 1;       // life points a quarter (> 1: the text line says "x<per>")
};
// From effective life and max: per = max(1, ceil(eff_max / (kPointsPerHeart x kMaxHearts))), hearts =
// ceil(eff_max / (4 x per)) capped to 1..kMaxHearts, quarters = ceil(eff_life / per) capped to 0..hearts x 4.
// eff_max <= 0: nothing.
std::optional<Hearts> HeartsFor(std::int32_t eff_life, std::int32_t eff_max);
// Each whole heart's quarters filled (0..4), as the party HUD's blocks take them.
std::vector<int> HeartQuarters(const Hearts& h);

enum class Hide { unlock, dead, unload, no_actor, no_life, player, menu, no_part };
std::string_view HideName(Hide h);

// What the glue found for one actor id this frame.
struct Look {
    bool found = false;          // an actor with that id is on the list (and present)
    bool player = false;         // it is a player's body, form, Foe copy or puppet (phase 2: hide player)
    bool owner = false;          // phase 2: life is its owner's (a boss copy's owner_life), not the local read
    std::string name;            // its name ("?" unread)
    std::optional<Life> life;    // its life and max; none: no Life component / value entry
};

// Phase 2: an actor name that is a player's, never an enemy's: a form (CoopForm_, its copies CoopFormCopy_, Foe copies
// CoopFormFoe_, CoopFormVillain_) or a pack puppet (CoopPuppet_, CoopNative_). The glue adds the live player bodies
// (NaviTarget's player) and CoopFormCopiesGame::FoeCopyOf.
bool PlayerName(std::string_view name);

// Phase 2 guess lines (owner 12-08 guess rule: a phase waiting for a game log is built on its probable version, each
// guess logged with the line that would confirm or overturn it). kPointsPerHeart = 4 is the design's default (its
// Not-proven 2; no "enemy-hp: show" lines in the owner's logs yet): one line per enemy kind (name) a session, at most
// kMaxKinds. owner_life fresh within one sample (Not-proven 3): one line the first time a boss copy shows src=owner.
class Guesses {
public:
    static constexpr std::size_t kMaxKinds = 40;
    std::optional<std::string> Kind(std::string_view name, std::int32_t max, int pct);
    std::optional<std::string> Owner(std::string_view name, std::int32_t life);

private:
    std::vector<std::string> kinds_;
    bool owner_said_ = false;
};

// The pure probe: which id is the target this frame (the live lock; else the last one, kept kLingerMs), what it says.
// Frame returns the lines to log (already capped: none once kMaxLines were said).
class Probe {
public:
    std::vector<std::string> Frame(std::uint64_t now_ms, bool menu, std::optional<std::uint32_t> lock,
                                   const std::function<Look(std::uint32_t id)>& look);
    bool Done() const { return lines_ >= kMaxLines; }   // (no more lines; Frame still follows the target)
    // Phase 1: the target shown now with a readable life (kept while it lingers: unlock, or dead at life 0); none
    // while nothing is shown or the shown target has no life (src=none).
    struct Showing {
        std::uint32_t id = 0;
        Life life;
        std::string name;    // phase 2: for the guess lines
        bool owner = false;  // phase 2: src=owner
    };
    std::optional<Showing> Shown() const;
    // Phase 1: the HUD had no free pack slot for the shown target: `hide no-part` once a target.
    void NoPart(std::vector<std::string>& out, bool no_part);
    int Lines() const { return lines_; }

private:
    void Say(std::vector<std::string>& out, std::string line);
    void Hidden(std::vector<std::string>& out, Hide why);
    void Clear();
    void Expire(std::vector<std::string>& out, std::uint64_t now_ms, std::optional<std::uint32_t> lock);

    std::optional<std::uint32_t> id_;  // the target (shown or tried)
    bool shown_ = false;               // a show line stands for id_ (no hide yet)
    bool had_actor_ = false;           // id_'s actor was found
    bool had_life_ = false;            // a life was read for id_
    bool no_actor_said_ = false;       // hide no-actor said for id_
    bool no_part_said_ = false;        // hide no-part said for id_
    std::optional<Life> last_;         // the life last said
    bool last_owner_ = false;          // phase 2: the src last said was owner
    std::string name_;                 // phase 2: id_'s name
    std::optional<std::uint64_t> linger_until_;
    Hide linger_why_ = Hide::unlock;
    std::optional<std::uint32_t> gone_;  // the id whose hide was said while the lock stayed on it (no new show)
    int lines_ = 0;
};

// Glue (the game's thread): the Life read of `actor` (none: no component, no value entry, unread).
std::optional<Life> ReadLife(CoopPuppet::Guest& guest, std::uint64_t actor);
// Phase 2 glue helpers (empty: none; the tests' fakes): `player` says the actor is a player's (bodies, Foe copies;
// PlayerName is checked first), `owner_life` gives a boss copy's owner life by Life component (OwnerLives).
struct LookHelp {
    std::function<bool(std::uint64_t actor)> player;
    std::function<std::optional<std::int32_t>(std::uint64_t component)> owner_life;
};
// Glue: id -> Look through the shared find (CoopFairy::IdActor), its name and its Life.
Look LookAt(CoopPuppet::Guest& guest, std::uint64_t main_base, CoopFairy::IdActor& find, std::uint32_t id,
            std::uint64_t frame, const LookHelp& help = {});

}  // namespace CoopEnemyHp
