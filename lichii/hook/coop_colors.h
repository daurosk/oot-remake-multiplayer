// Player colours (docs/puppet.md, "Colour"): each player's puppet is tinted in
// that player's colour, so players tell each other apart. No emulator code
// here, so it is tested on its own.
//
// The tint is the game's own hit flash. The AI node
// ExecuteSetAndCountModelDamageColor (vtable 0x49d4a30, run 0x283f5b0) takes
// the actor's model with 0xc71c20 (actor -> [[actor + 0x270] + 0x260]) and
// sets its colour with 0x2e1d200(model, float rgba[4]): that function only
// copies the four floats to model + 0x20 and, when they changed, ors 4 into
// the model's dirty bits at + 0x120. The node writes (1, 0, 0, 1) for the red
// flash (alpha 0.25 for a softer one) and (0, 0, 0, 0) to end it, so alpha is
// the strength. Being a plain store, the director does it from the SVC
// handler, with no call into the game.
#pragma once

#include <array>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace CoopPuppet {
class Guest;
}

namespace CoopColors {

namespace addr {
inline constexpr std::uint64_t kActorParts = 0x270;    // actor -> parts
inline constexpr std::uint64_t kPartsModel = 0x260;    // parts -> model (0xc71c20)
inline constexpr std::uint64_t kModelColor = 0x20;     // 4 x f32: r, g, b, strength
inline constexpr std::uint64_t kModelDirty = 0x120;    // u32 bits
inline constexpr std::uint32_t kDirtyColor = 0x4;      // 0x2e1d200 sets it
// Row 344: the stun look (the blue of a Deku Nut, boomerang or hookshot stun). The game's setter main+0x2e1e970
// (model, f32 ratio), called by the AI node ExecuteModelStunRatio (its run 0x273805c: ratio from the enemy's
// EnemyParam StunColorFadeTime + StunColorIntensityCurve) and by ExecuteSetEnemyDamageColorAndLight
// (IsCancelStunLight), stores the ratio at + 0x94 and the value drawn at + 0x9c (the ratio, or its curve's value
// when + 0x12a bit 6 is set), then ors 0x8000 into the dirty bits. The colour is SpecialFxParam's
// StunFxColorHigh/Middle/Low (the damage look's sibling: ratio + 0x90/+ 0x98, bit 0x4000, setter 0x6323d0).
inline constexpr std::uint64_t kModelStun = 0x94;      // f32 ratio
inline constexpr std::uint64_t kModelStunShown = 0x9c;  // f32 drawn
inline constexpr std::uint32_t kDirtyStun = 0x8000;     // 0x2e1e970 sets it
// Row 349: the damage look, the stun look's sibling (setter main+0x6323d0: ratio + 0x90, drawn + 0x98, bit 0x4000).
inline constexpr std::uint64_t kModelDamage = 0x90;       // f32 ratio
inline constexpr std::uint64_t kModelDamageShown = 0x98;  // f32 drawn
inline constexpr std::uint32_t kDirtyDamage = 0x4000;     // 0x6323d0 sets it
}  // namespace addr

using Rgba = std::array<float, 4>;

// The default strength (alpha) of a tint: enough to tell players apart and
// keep the tunic's own colours readable. LICHII_COOP_PUPPET_TINT overrides it.
inline constexpr float kDefaultStrength = 0.45f;

// A colour name (case does not matter) or #RRGGBB / RRGGBB. Nothing for
// anything else, and for "" (no colour chosen).
std::optional<std::uint32_t> Parse(std::string_view text);
// The names Parse knows, comma-separated, for error messages and the docs.
const char* Names();
// "#RRGGBB".
std::string Text(std::uint32_t rgb);
// The tint written for a colour: its channels as 0..1 and `strength` as alpha
// (clamped to 0..1). Strength 0 is no tint at all.
Rgba TintOf(std::uint32_t rgb, float strength);
// LICHII_COOP_PUPPET_TINT as a strength: a number 0 to 1, "0" or "off" turns
// the colours off. Unset or bad: kDefaultStrength.
float StrengthFrom(const char* text);

// The tunic a colour gets (docs/puppet.md, "Colour"): the preset of the
// puppet pack nearest it, as the actor suffix "Red", "Blue", ... (actor
// CoopPuppet_<Age>_<Suffix>, tools/puppet_pack/tunic.py COLORS), or "" for
// green, the game's own tunic (the plain CoopPuppet_<Age>).
std::string_view TunicOf(std::uint32_t rgb);
// Every suffix TunicOf returns besides "".
const std::vector<std::string_view>& Tunics();
// The colour a tunic copy's suffix stands for ("Red": 0xFF3030); nothing for one that is not.
std::optional<std::uint32_t> TunicColour(std::string_view suffix);

// 0.11.9 (the owner: any colour, exactly): each other player wears a tunic copy of their own, repainted live in their
// exact colour (CoopLook's puppets' tunics). The nine coloured copies are given out by player number, each to the
// one nearest of those still free; never the plain (green) puppet, whose tunic is the game's own texture the Kokiri
// share. `exact`: the player has a copy no one before them has, so its painting is theirs; past nine players, the
// rest share the copy nearest their colour (TunicOf, green included), shown in that preset as before.
struct TunicCopy {
    std::string suffix;   // "Red".."Black", or "" for the plain puppet
    bool exact = false;
};
// `before`: the last round's (review round 2): a player who stays keeps the exact copy they had (a join, a rejoin or
// another player's colour change never moves them, so their puppet is not made again); only players without one get
// one from those still free.
std::map<std::uint8_t, TunicCopy> AssignTunicCopies(const std::vector<std::pair<std::uint8_t, std::uint32_t>>& players,
                                                   const std::map<std::uint8_t, TunicCopy>& before = {});
// Row 387 (owner: each name tag in its player's tunic colour): the colour each player's puppet's tunic is drawn in,
// from `players` (number, colour) and AssignTunicCopies' `copies`. `repainted` (the pack has the copies' files): an
// exact copy is painted in its player's colour; a shared one (past nine players) is the copy another player has
// exact, so it shows in that player's colour, else in its preset (TunicColour); the plain puppet ("") is the game's
// own tunic, `plain`. Not repainted: each puppet is its colour's preset actor (TunicOf), unpainted.
std::map<std::uint8_t, std::uint32_t> TunicsShown(const std::vector<std::pair<std::uint8_t, std::uint32_t>>& players,
                                                  const std::map<std::uint8_t, TunicCopy>& copies, bool repainted,
                                                  std::uint32_t plain);

// The actor's model, or 0 when the actor has none (yet).
std::uint64_t ModelOf(CoopPuppet::Guest& guest, std::uint64_t actor);

enum class Applied { no_model, same, written };
// Writes `tint` into the actor's model as 0x2e1d200 does: the four floats,
// and the dirty bit, only when they differ from what is there.
Applied Apply(CoopPuppet::Guest& guest, std::uint64_t actor, const Rgba& tint);

// Row 344: a model's stun look (addr::kModelStun, kModelStunShown).
struct Stun {
    float ratio = 0.0f;
    float shown = 0.0f;
    bool operator==(const Stun&) const = default;
};
// The actor's stun look now; nullopt when it has no model (yet).
std::optional<Stun> ReadStun(CoopPuppet::Guest& guest, std::uint64_t actor);
// Writes `stun` into the actor's model as 0x2e1e970 does (both floats, then the dirty bit), only when it differs.
Applied ApplyStun(CoopPuppet::Guest& guest, std::uint64_t actor, const Stun& stun);

// Row 349: a model's hurt look: the hit flash colour (addr::kModelColor, what the AI node
// ExecuteSetAndCountModelDamageColor sets: (1, 0, 0, 1) the red flash, 0 to end it) and the damage look
// (addr::kModelDamage, kModelDamageShown).
struct Hurt {
    Rgba colour{};
    float damage = 0.0f;
    float damage_shown = 0.0f;
    bool operator==(const Hurt&) const = default;
};
// The actor's hurt look now; nullopt when it has no model (yet).
std::optional<Hurt> ReadHurt(CoopPuppet::Guest& guest, std::uint64_t actor);
// Writes `hurt` into the actor's model as the game's setters do (the colour with dirty bit 0x4, the damage pair
// with 0x4000), each part only when it differs.
Applied ApplyHurt(CoopPuppet::Guest& guest, std::uint64_t actor, const Hurt& hurt);

// Row 344: the stun look (Stun), row 349: the hurt look (Hurt) of the copies of other players' enemies, as their
// owners' games draw it. Each frame Show gets every copy we do not own with the look its owner's sample shows now
// (0 when its sample has none or is stale), and every other enemy the walk knows (ours, or no owner) with nullopt.
// A look is written only while it is not 0, and the 0 that ends it only to a copy we wrote one to: a copy's own
// stun or flash in our game (a hit of ours; a stun hands it to us) is left as its game draws it, and so is every
// enemy of an older owner (it sends no look). An enemy that became ours gets its 0 once, so no colour stays on it.
template <class T>
class ModelLooks {
public:
    struct Want {
        std::uint64_t actor = 0;
        std::optional<T> look;  // nullopt: not a copy of another player's (now)
    };
    // Returns how many writes were made. Actors not in `wants` (gone from the walk) and actors `alive` says are
    // gone are forgotten unwritten (their memory may hold another thing now).
    std::size_t Show(CoopPuppet::Guest& guest, const std::vector<Want>& wants,
                     const std::function<bool(std::uint64_t)>& alive = {});
    // Sharing stopped (left, dropped): the 0 to each look we wrote, on an actor still alive; then none kept.
    std::size_t EndAll(CoopPuppet::Guest& guest, const std::function<bool(std::uint64_t)>& alive = {});
    std::size_t Shown() const { return written_.size(); }
    // design-enemy-sync phase 4 (row 344's proof): one line for the log when Show wrote a look (not 0) on a copy
    // since the last line, at most one per kSayEveryUs ("stun look 0.80 put on copy 0x..."); nullopt otherwise.
    static constexpr std::uint64_t kSayEveryUs = 1'000'000;
    std::optional<std::string> Say(std::uint64_t now_us);

private:
    std::map<std::uint64_t, T> written_;  // copies whose model holds a look we wrote (not 0)
    std::optional<std::pair<std::uint64_t, T>> put_;  // the newest look (not 0) Show wrote since the last Say line
    std::size_t puts_ = 0;                            // ... and how many
    std::optional<std::uint64_t> said_at_;
};
// The look as the log names it ("stun look 0.80", "hurt look: flash 1.00, damage 0.50").
std::string Describe(const Stun& look);
std::string Describe(const Hurt& look);
using StunLooks = ModelLooks<Stun>;
using HurtLooks = ModelLooks<Hurt>;

// design-pvp-nut-stun phase 3: the stun look on PLAYERS (a Deku Nut's stun, coop_pvp_stun.h): the game's own blue
// stun look (Stun, the row 344 fields the setter main+0x2e1e970 writes) at ratio 1 on a stunned player's body, 0
// when the stun ends. Key 0 is our own Link (held while our stun round is on); 1-16 are our copies of other players
// (from their PVP_RESULT: a nut's stun taken, for its time). The bodies are looked up each frame (a copy's shown
// body may change), and a body that had the look and has it no more (the stun over, or another body shown now) gets
// the 0 once. Not thread-safe: one owner (CoopPvpStunGame, under its lock).
// F1: an AS command name that is the Player's stun pose. The game's Paralyze (149, the verb our stun round asks
// for) plays 'DamageShock' on a Player (owner5c: the victim's "our Link plays 'DamageShock' 0.5 s in (Paralyze
// held)", and the attacker's copy follows it: "its AS leaves 'Wait' for 'DamageShock'"), not the Paralysis_St*
// reports/down-crawl-b.md:76 guessed; SleepParalysis (239, a ReDead's scream) plays 'Paralysis*'. Both are a held,
// no-life stun pose (coop_objects_sync.cpp reads 'Paralysis' as a no-life stun the same way).
inline bool IsParalysisPose(std::string_view anim) {
    return anim == "DamageShock" || anim.find("Paralysis") != std::string_view::npos;
}
// F1: the anim of the shown body (the slot whose actor is `body`, PlayerStuns' body_of), nullptr when no slot holds
// it. Matched by actor, not by the slot's number: while a player's real Player is parked (row 11 native mode) their
// _Pvp look donor (kDonorBase + n) is the shown body and plays the poses, and the parked Player's own slot keeps a
// stale anim (owner5c u3: the only DamageShock line was donor P66's, so a look by slot number 2 never went on).
// owner8 (boomerang stun not blue on the attacker's screen): the slot's player command (their_anim) first, its last
// play (anim_name) only when there is none. A body the pose copy moves has its anim_name cleared (coop_puppet.cpp:
// "what the slot last played is forgotten"), and a real Player twin is run by the game, not played: both read '' while
// they visibly show the stun ("never showed the stun pose in 2000 ms (last '')", rc-0140 game 1).
template <class Slots>
const std::string* ShownAnim(const Slots& slots, std::uint64_t body) {
    if (body == 0) {
        return nullptr;
    }
    for (const auto& slot : slots) {
        if (slot.actor == body) {
            return slot.their_anim.empty() ? &slot.anim_name : &slot.their_anim;
        }
    }
    return nullptr;
}

class PlayerStuns {
public:
    static constexpr Stun kLook{1.0f, 1.0f};
    // Player `key`'s look for `ms` from `now_ms` (a new stun restarts its time). `on_pose` (F1, a boomerang: the
    // victim's game may have refused the round): shown only while the body's pose is the paralysis pose (Wants'
    // `pose_ok`), and over once the pose left it after it was seen.
    void Start(std::uint8_t key, std::uint64_t now_ms, std::uint64_t ms, bool on_pose = false) {
        until_ms_[key] = now_ms + ms;
        if (on_pose) {
            on_pose_[key] = false;  // (not seen yet)
        } else {
            on_pose_.erase(key);
        }
    }
    // Player `key`'s look until End (our own Link: while the round is on).
    void Keep(std::uint8_t key) { until_ms_[key] = kForever; }
    void End(std::uint8_t key) {
        until_ms_.erase(key);
        on_pose_.erase(key);
    }
    void EndAll() {
        until_ms_.clear();
        on_pose_.clear();
        pose_notes_.clear();  // (a scene change: no stale note line after it)
    }
    bool On(std::uint8_t key, std::uint64_t now_ms) const {
        const auto it = until_ms_.find(key);
        return it != until_ms_.end() && now_ms < it->second;
    }
    bool Any() const { return !until_ms_.empty() || !shown_.empty(); }
    // This frame's wants for ModelLooks<Stun>::Show: the look on each stunned player's body (`body_of(key)`, 0 =
    // none now), the 0 on each body that had it last frame and has it no more. Ended times are dropped.
    template <class BodyOf>
    std::vector<ModelLooks<Stun>::Want> Wants(std::uint64_t now_ms, const BodyOf& body_of) {
        return Wants(now_ms, body_of, [](std::uint8_t) { return true; });
    }
    // `pose_ok(key)`: the player's body shows the paralysis pose now (read only for `on_pose` looks).
    template <class BodyOf, class PoseOk>
    std::vector<ModelLooks<Stun>::Want> Wants(std::uint64_t now_ms, const BodyOf& body_of, const PoseOk& pose_ok) {
        std::vector<ModelLooks<Stun>::Want> out;
        std::set<std::uint64_t> shown;
        for (auto it = until_ms_.begin(); it != until_ms_.end();) {
            if (now_ms >= it->second) {
                if (const auto p = on_pose_.find(it->first); p != on_pose_.end() && !p->second) {
                    pose_notes_.push_back({it->first, false});  // the time ended, the pose never came
                }
                on_pose_.erase(it->first);
                it = until_ms_.erase(it);
                continue;
            }
            if (const auto p = on_pose_.find(it->first); p != on_pose_.end()) {
                if (pose_ok(it->first)) {
                    if (!p->second) {
                        pose_notes_.push_back({it->first, true});
                    }
                    p->second = true;
                } else {
                    if (p->second) {  // the pose left paralysis: free again
                        on_pose_.erase(p);
                        it = until_ms_.erase(it);
                    } else {
                        ++it;  // not frozen (yet): no look
                    }
                    continue;
                }
            }
            const std::uint64_t body = body_of(it->first);
            if (body != 0 && shown.insert(body).second) {
                out.push_back({body, kLook});
            }
            ++it;
        }
        for (const std::uint64_t body : shown_) {
            if (!shown.contains(body)) {
                out.push_back({body, std::nullopt});  // the 0 (ModelLooks writes it only where ours was)
            }
        }
        shown_ = std::move(shown);
        return out;
    }

    // F1 log notes (one per on_pose look): seen = the body first showed the stun pose (the look goes on); not
    // seen = the look's time ended without it (the victim's game refused the round, or the pose is not one
    // IsParalysisPose knows). Taken (cleared) by the caller.
    struct PoseNote {
        std::uint8_t key;
        bool seen;
    };
    std::vector<PoseNote> TakePoseNotes() { return std::exchange(pose_notes_, {}); }

private:
    static constexpr std::uint64_t kForever = ~std::uint64_t{0};
    std::vector<PoseNote> pose_notes_;
    std::map<std::uint8_t, std::uint64_t> until_ms_;
    std::map<std::uint8_t, bool> on_pose_;  // F1: looks shown only on the paralysis pose (true: seen it)
    std::set<std::uint64_t> shown_;  // bodies given the look last frame
};

}  // namespace CoopColors
