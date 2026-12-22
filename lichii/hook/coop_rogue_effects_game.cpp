// SPDX-License-Identifier: GPL-3.0-or-later
//
// The Effect Runner in the game (coop_rogue_effects_game.h), phase P0a.
#include "coop_rogue_effects_game.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <mutex>
#include <set>
#include <utility>
#include <vector>

#include "common/logging.h"
#include "coop_boss_native.h"
#include "coop_caller_orders.h"
#include "coop_colors.h"
#include "coop_difficulty.h"
#include "coop_drops.h"
#include "coop_rogue_combos.h"
#include "coop_rogue_effects_make.h"
#include "coop_enemy_forms_game.h"
#include "coop_fairy.h"
#include "coop_puppet.h"
#include "coop_pvp_game.h"
#include "coop_rogue_aura.h"
#include "coop_rogue_effects.h"
#include "coop_rogue_effects_link_game.h"
#include "coop_rogue_fx_game.h"
#include "coop_rogue_items_game.h"
#include "coop_rogue_items_owner.h"   // rca-frost-real-hit-0144: a due item hit wakes the calc step (Frame)
#include "coop_spawn.h"
#include "coop_status.h"
#include "coop_weapon_look.h"
#include "coop_svc.h"

namespace CoopRogueEffectsGame {
namespace {

namespace bn = CoopBossNative;
namespace re = CoopRogueEffects;
using Vec3 = re::Vec3;

constexpr std::uint64_t kActorName = 0x260;    // -> the actor's name (coop_objects.cpp kActorName)
constexpr std::uint64_t kLifeValue = 0x1c10;   // the Life component's value entry, the life at its +8 (coop_spawn.cpp)
constexpr std::size_t kMaxNameBytes = 48;      // an actor name read (as coop_form_scream_game.h)
constexpr std::uint64_t kFindEveryFrames = 15; // our Link looked up again (as the forms' finder)
constexpr std::uint64_t kMakeWaitMs = 5000;    // CHOICE: a bomb the director has not made by then is given up
constexpr std::uint64_t kBlastMs = 3000;       // the director's own let-go after an explode (coop_spawn.cpp)
constexpr std::uint64_t kNearFireMs = 2000;    // CHOICE: other attackers' enemy hits this soon after a fire are named
// CHOICE (P0b builder): a made actor of a row that is not set off (tremor, dome, nut, chu) still there this long after
// it was made is let go (the director deletes it) and named: it did not end by itself (design N1 / N2 "sleeps").
constexpr std::uint64_t kStayMaxMs = 12000;
constexpr std::size_t kMaxOtherNames = 16;     // ... at most this many names, once each

// Our Link's Life component, read on the calc thread; the Life step compares against it (any thread).
std::atomic<std::uint64_t> g_link_life{0};
// Armed or bombs left: the Life step and the frame do anything at all. Off: one load each.
std::atomic<bool> g_active{false};
std::atomic<std::uint64_t> g_main{0};
std::atomic<bool> g_event{false};
std::atomic<bool> g_menu{false};
std::atomic<std::size_t> g_players{1};
std::atomic<std::uint64_t> g_last_fire_ms{0};

std::string Hex(std::uint64_t v) {
    char b[24];
    std::snprintf(b, sizeof b, "%#llx", static_cast<unsigned long long>(v));
    return b;
}

std::string Place(const Vec3& v) {
    char b[64];
    std::snprintf(b, sizeof b, "(%.1f, %.1f, %.1f)", v[0], v[1], v[2]);
    return b;
}

// One made actor of a fire (P0a: a bomb; P0b: any make row's actor).
struct Bomb {
    std::uint64_t key = 0;
    std::uint64_t fire = 0;
    std::uint32_t pct = 100;
    std::string_view row;         // the row's id (the table's own text)
    std::string_view thing;       // the actor's name (the table's own text)
    bool set_off = false;
    bool fuse = false;            // design-trial-cool-abilities-0152 P1: a chu the fuse sets off (re::ChuFuse)
    Vec3 at{};
    std::optional<std::array<float, 9>> rotation;
    std::uint64_t asked_ms = 0;   // when it is asked of the director (a staggered one: later than its fire)
    std::uint64_t actor = 0;      // 0: not made yet
    std::uint64_t made_frame = 0;
    std::uint64_t made_ms = 0;
    std::uint64_t blown_ms = 0;   // 0: not set off yet
    bool gone_said = false;
    // design-trial-cool-abilities-0152 P2 Aim::orbit: its phase on the circle (none: not an orbiting copy), turned from
    // orbit_ms, lift_m above the centre. Kept while its row is armed (Finish), moved each frame (Orbits).
    std::optional<float> orbit;
    std::uint64_t orbit_ms = 0;
    float lift_m = 0.0f;
};

struct FireLog {
    std::string id;
    int level = 1;
    std::uint32_t bombs = 0;  // still out
    std::uint32_t hits = 0;   // enemy sums its bombs dealt (the Life step)
    std::uint32_t made = 0;
    std::uint32_t shattered = 0;  // P2c: of the hits, on a frozen enemy at the row's frozen_pct
    std::uint32_t stunned = 0;    // cool-abilities P3: of the hits, on a stunned enemy at the row's stunned_pct
};

// The Life step's side (any game thread): attribution and what it saw, under its own lock (never held across a walk).
struct Hits {
    std::mutex mutex;
    re::Attribution attribution;
    std::map<std::uint64_t, FireLog> fires;
    std::vector<std::int32_t> self_dropped;      // logged by the calc caller
    std::set<std::uint64_t> others;              // enemy hits near a fire by other attackers (named by the caller)
    std::set<std::uint64_t> frozen;              // P2c: the Life components of the enemies frozen now (StateRead)
    std::set<std::uint64_t> stunned;             // cool-abilities P3: ... stunned now (StateRead)
};

std::atomic<bool> g_any_frozen{false};   // Hits::frozen has any (the Life step takes the lock only then)
std::atomic<bool> g_any_stunned{false};  // Hits::stunned has any

Hits& TheHits() {
    static Hits h;
    return h;
}

// The calc thread's side.
struct Calc {
    std::mutex mutex;  // (the chat arms and disarms from its own thread)
    re::Runner runner;
    std::vector<Bomb> bombs;
    std::uint64_t seq = 0;
    std::uint64_t fires = 0;
    std::uint64_t link = 0;
    std::uint64_t frames = 0;
    bool listed = false;  // a list was given to the director (an empty one once after the last bomb)
    std::optional<std::string> scene;
    bool rearm = false;   // the present thread saw a scene swap
    std::set<std::string> named;
    // P2 combos: the ward hits seen, our ward up last frame (a poke when it goes down)
    std::uint64_t warded_seen = 0;
    bool ward_was = false;
    // P2c N5 guesses: what we put last frame (checked this frame: did the game keep it), counts for the line
    std::map<std::uint64_t, std::pair<Vec3, Vec3>> magnet_put;  // drop -> (where we put it, where it was)
    std::optional<std::pair<Vec3, Vec3>> stride_put;            // (where we put our Link, where he was)
    std::optional<Vec3> stride_last;
    std::uint64_t magnet_moved = 0, magnet_kept = 0, stride_moved = 0, stride_kept = 0, guess_said_ms = 0;
    // P2c shatter: the enemies frozen at the last read, the lines said
    std::set<std::uint64_t> frozen_seen;
    std::uint64_t frozen_lines = 0;
    std::set<std::uint64_t> stunned_seen;  // cool-abilities P3: the same for the stunned ones (thunderclap)
    std::uint64_t stunned_lines = 0;
    // design-trial-cool-abilities-0152 P2: the fire's centre (our Link, our form) now and last frame (moving_only),
    // each row's last look (look_gap_ms), each touch row's enemies touched (touch_dm) and the lines said.
    std::optional<Vec3> centre;
    std::optional<Vec3> centre_was;
    std::map<std::string_view, std::uint64_t> looked;
    std::map<std::string_view, re::Touches> touches;
    std::uint64_t touch_lines = 0;
};

// Constructed at the first /rogue with the dev switch on, or a run's first pick (P1; never with the mode off).
Calc& TheCalc() {
    static Calc c;
    return c;
}

std::uint64_t SteadyMs() {
    return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
                                          std::chrono::steady_clock::now().time_since_epoch())
                                          .count());
}

std::string NameOf(CoopPuppet::Guest& guest, std::uint64_t actor) {
    std::uint64_t name_at = 0;
    std::array<char, kMaxNameBytes> text{};
    if (actor == 0 || !guest.Read(actor + kActorName, &name_at, sizeof name_at) || name_at == 0 ||
        !guest.Read(name_at, text.data(), text.size())) {
        return {};
    }
    const std::size_t length = std::find(text.begin(), text.end(), '\0') - text.begin();
    return length == text.size() ? std::string{} : std::string(text.data(), length);
}

// The Life component of `actor` and its life (none: no component, or unreadable).
std::optional<std::pair<std::uint64_t, std::int32_t>> LifeOf(CoopPuppet::Guest& guest, std::uint64_t actor) {
    std::uint64_t table = 0, life = 0, value = 0;
    std::int32_t hearts = 0;
    if (!guest.Read(actor + bn::addr::kActorComponents, &table, sizeof table) || table == 0 ||
        !guest.Read(table + bn::addr::kComponentLife, &life, sizeof life) || life == 0 ||
        !guest.Read(life + kLifeValue, &value, sizeof value) || value == 0 ||
        !guest.Read(value + 8, &hearts, sizeof hearts)) {
        return std::nullopt;
    }
    return std::pair{life, hearts};
}

// The game's live actor list: each present, living real enemy's place (as coop_form_scream_game.cpp Living: an
// Enemy_* actor CoopDifficulty::IsEnemy counts, life above 0); our own enemy form is left out.
// design-trial-cool-abilities-0152 P1: with their actors (the area's conditions), same order.
struct Foes {
    std::vector<Vec3> at;
    std::vector<std::uint64_t> actor;
};
Foes LivingFoes(CoopPuppet::Guest& guest, std::uint64_t main_base) {
    Foes out;
    const std::uint64_t form = CoopEnemyFormsGame::OurFormActor();
    CoopFairy::WalkActors(guest, main_base, [&](std::uint64_t a) {
        if (a == form || !CoopFairy::ActorPresent(guest, a)) {
            return false;
        }
        const std::string name = NameOf(guest, a);
        if (!name.starts_with("Enemy_") || !CoopDifficulty::IsEnemy(name, false)) {
            return false;
        }
        const auto life = LifeOf(guest, a);
        Vec3 at{};
        if (!life || life->second <= 0 || !guest.Read(a + CoopPuppet::addr::kActorPosition, at.data(), sizeof at)) {
            return false;
        }
        out.at.push_back(at);
        out.actor.push_back(a);
        return false;
    });
    return out;
}

// P1 the chu fuse (design F4): each made chu not yet set off is set off (its act explode from here: the director sets
// its life to 0) within re::kChuFuseM of a living enemy or re::kChuFuseMs after it was made.
void Fuses(Calc& c, CoopPuppet::Guest& guest, std::uint64_t main, std::uint64_t now_ms) {
    if (std::none_of(c.bombs.begin(), c.bombs.end(), [](const Bomb& b) { return b.fuse && !b.set_off && b.actor != 0; })) {
        return;
    }
    const Foes foes = LivingFoes(guest, main);
    for (Bomb& b : c.bombs) {
        if (!b.fuse || b.set_off || b.actor == 0) continue;
        Vec3 at{};
        std::optional<float> nearest;
        if (guest.Read(b.actor + CoopPuppet::addr::kActorPosition, at.data(), sizeof at)) {
            for (const Vec3& f : foes.at) {
                const float dx = f[0] - at[0], dy = f[1] - at[1], dz = f[2] - at[2];
                const float d = std::sqrt(dx * dx + dy * dy + dz * dz);
                if (!nearest || d < *nearest) nearest = d;
            }
        }
        if (re::ChuFuse(now_ms - b.made_ms, nearest)) {
            b.set_off = true;
            if (b.fire <= 20 || b.fire % 20 == 0) {
                LOG_INFO(Core, "coop: rogue: effect {} {} {} of fire {}: fuse ({} ms, nearest enemy {})", b.row, b.thing,
                         b.key & 0xffffffffu, b.fire, now_ms - b.made_ms,
                         nearest ? std::to_string(*nearest) + " m" : std::string("none"));
            }
        }
    }
}

// P2c shatter (appendix A4): the Life components of the living enemies frozen now, read every kFrozenEveryFrames
// frames while `want_frozen` (shatter, avalanche or ice_arrow owned): an enemy whose action slots hold the game's
// InterruptFrozen verb (BSA +0x54, as coop_objects.cpp reads a boss's verbs) or that has the Frozen condition on it
// (CoopRogueCombos::Frozen: our own freezes, and a copy of an enemy frozen in its owner's game). cool-abilities P3:
// `want_stunned` (thunderclap owned): the stunned ones too (CoopRogueCombos::Stunned: the stun condition, or the blue
// stun look its model shows, which a copy wears as its owner's game draws it). Each newly frozen / stunned enemy's line
// (the first 20, then every 20th) is the read's proof in the owner's log. Not wanted: the set is emptied once.
constexpr std::uint64_t kFrozenEveryFrames = 3;   // CHOICE: 0.1 s at 30 frames a second; a freeze lasts seconds
void StateRead(Calc& c, CoopPuppet::Guest& guest, std::uint64_t main_base, bool want_frozen, bool want_stunned) {
    const bool wanted = want_frozen || want_stunned;
    if (wanted && main_base != 0 && c.frames % kFrozenEveryFrames != 0) {
        return;  // (the last read stands)
    }
    std::set<std::uint64_t> now, stunned;
    if (wanted && main_base != 0) {
        const std::uint64_t form = CoopEnemyFormsGame::OurFormActor();
        CoopFairy::WalkActors(guest, main_base, [&](std::uint64_t a) {
            if (a == form || !CoopFairy::ActorPresent(guest, a)) {
                return false;
            }
            const std::string name = NameOf(guest, a);
            if (!name.starts_with("Enemy_") || !CoopDifficulty::IsEnemy(name, false)) {
                return false;
            }
            const auto life = LifeOf(guest, a);
            if (!life || life->second <= 0) {
                return false;
            }
            const auto cond = CoopStatus::Read(guest, a);
            const std::uint32_t active = cond ? cond->active : 0;
            if (want_stunned) {
                const auto look = CoopColors::ReadStun(guest, a);
                const float ratio = look ? look->ratio : 0.0f;
                if (CoopRogueCombos::Stunned(active, ratio)) {
                    stunned.insert(life->first);
                    if (!c.stunned_seen.contains(life->first) && (++c.stunned_lines <= 20 || c.stunned_lines % 20 == 0)) {
                        LOG_INFO(Core, "coop: rogue: stunned read: {} (life {}) stunned: conditions {:#x}, stun look {:.2f}",
                                 name, Hex(life->first), active, ratio);
                    }
                }
            }
            if (!want_frozen) {
                return false;
            }
            // (an enemy whose action slots cannot be read has its condition alone)
            std::uint64_t table = 0, bsa = 0;
            std::array<std::int32_t, bn::addr::kBsaActionSlots> verbs{};
            if (!guest.Read(a + bn::addr::kActorComponents, &table, sizeof table) ||
                table == 0 || !guest.Read(table + bn::addr::kComponentBsa, &bsa, sizeof bsa) || bsa == 0) {
                bsa = 0;
            }
            for (std::size_t slot = 0; bsa != 0 && slot < verbs.size(); ++slot) {
                if (!guest.Read(bn::addr::ActionVerbAt(bsa, slot), &verbs[slot], sizeof verbs[slot])) {
                    verbs.fill(0);
                    break;
                }
            }
            if (!CoopRogueCombos::Frozen(verbs, active)) {
                return false;
            }
            now.insert(life->first);
            if (!c.frozen_seen.contains(life->first) && (++c.frozen_lines <= 20 || c.frozen_lines % 20 == 0)) {
                LOG_INFO(Core, "coop: rogue: frozen read: {} (life {}) frozen: InterruptFrozen (verb {}) in action slot {}, "
                         "conditions {:#x}",
                         name, Hex(life->first), CoopRogueCombos::kInterruptFrozen, CoopRogueCombos::FrozenSlot(verbs),
                         active);
            }
            return false;
        });
    }
    if (now != c.frozen_seen) {
        Hits& h = TheHits();
        std::lock_guard lock(h.mutex);
        h.frozen = now;
        g_any_frozen.store(!now.empty(), std::memory_order_release);
    }
    c.frozen_seen = std::move(now);
    if (stunned != c.stunned_seen) {
        Hits& h = TheHits();
        std::lock_guard lock(h.mutex);
        h.stunned = stunned;
        g_any_stunned.store(!stunned.empty(), std::memory_order_release);
    }
    c.stunned_seen = std::move(stunned);
}

// Whether `life`'s enemy is frozen now (any thread).
bool FrozenNow(std::uint64_t life) {
    if (life == 0 || !g_any_frozen.load(std::memory_order_acquire)) {
        return false;
    }
    Hits& h = TheHits();
    std::lock_guard lock(h.mutex);
    return h.frozen.contains(life);
}
// ... stunned now (thunderclap).
bool StunnedNow(std::uint64_t life) {
    if (life == 0 || !g_any_stunned.load(std::memory_order_acquire)) {
        return false;
    }
    Hits& h = TheHits();
    std::lock_guard lock(h.mutex);
    return h.stunned.contains(life);
}

// design-trial-cool-abilities-0152 P2: may an orbit row's 'thing' be made now? fairy_guardian's Obj_Fairy (trial, N6)
// only while we play alone: the drop sync (coop_drops.cpp IsDrop) would tell the others of it as our roll.
bool OrbitMade(std::string_view thing) {
    return thing != "Obj_Fairy" || g_players.load(std::memory_order_acquire) <= 1;
}

// (Calc's lock held) A fire's bombs that are done: forgotten by the attribution, and its line once the last went.
void Finish(Calc& c, std::uint64_t now_ms) {
    const auto live = CoopSpawn::TheDirector().Live();
    Hits& h = TheHits();
    for (auto it = c.bombs.begin(); it != c.bombs.end();) {
        Bomb& b = *it;
        if (now_ms < b.asked_ms) {
            ++it;  // a staggered one, not asked yet
            continue;
        }
        bool done = false;
        std::string why;
        bool fresh = false;
        if (b.actor == 0) {
            if (const auto f = live.find(b.key); f != live.end() && f->second != 0) {
                b.actor = f->second;
                b.made_frame = c.frames;
                b.made_ms = now_ms;
                fresh = true;
                std::lock_guard lock(h.mutex);
                const re::Row* made_row = CoopRogueArsenal::Find(b.row);
                h.attribution.Made(b.actor, b.fire, b.pct, made_row != nullptr ? made_row->frozen_pct : 0,
                                   made_row != nullptr ? made_row->stunned_pct : 0);
                ++h.fires[b.fire].made;
            } else if (now_ms - b.asked_ms > kMakeWaitMs) {
                done = true;
                why = "not made in " + std::to_string(kMakeWaitMs) + " ms";
            }
        }
        if (b.actor != 0 && b.blown_ms == 0) {
            // design-trial-weapon-looks-0144 P5: what an effect row's parent made wears that effect row's look
            // (bomb_bloom's bombs: Frost / Flame Bloom, Bloom Powder, Bloom Echo), started once on its own user.
            if (const auto kind = CoopWeaponLook::MadeKind(b.row)) {
                CoopWeaponLookGame::NoteShot(b.actor, *kind, CoopRogueItemsGame::MadeLookBits(b.row), now_ms, true);
            }
        }
        if (b.actor != 0 && !fresh) {
            const auto f = live.find(b.key);
            const std::uint64_t frames = c.frames - b.made_frame, ms = now_ms - b.made_ms;
            if ((f == live.end() || f->second != b.actor) && !b.gone_said) {
                // Design N1 / N2: it ended (a blast, a fuse, its own end) and the director saw it go. A set-off one
                // (the bomb) stays in the attribution until the director's own let-go (kBlastMs), as in P0a.
                b.gone_said = true;
                done = !b.set_off;
                why = "actor gone after " + std::to_string(frames) + " frames (" + std::to_string(ms) + " ms)";
                if (b.set_off && (b.fire <= 20 || b.fire % 20 == 0)) {
                    LOG_INFO(Core, "coop: rogue: effect {} {} {} of fire {}: {}", b.row, b.thing, b.key & 0xffffffffu,
                             b.fire, why);
                }
            } else if (!b.set_off && !b.orbit && ms > kStayMaxMs) {
                done = true;
                why = "actor still there after " + std::to_string(frames) + " frames (" + std::to_string(ms) +
                      " ms): let go, it did not end by itself";
            }
        }
        if (!done && b.orbit && !OrbitMade(b.thing)) {
            done = true;
            why = "another player joined: the trial fairy is not shared";
        } else if (!done && b.orbit && c.runner.Level(b.row) == 0) {
            done = true;  // P2: an orbiting copy goes with its row (disarmed, a combo took it, the run's end)
            why = "its row is no longer armed";
        }
        if (!done && b.set_off && b.actor != 0 && b.blown_ms == 0) {
            b.blown_ms = now_ms;  // its act is explode from this list on: the director sets its life to 0
        } else if (!done && b.blown_ms != 0 && now_ms - b.blown_ms > kBlastMs) {
            done = true;
        }
        if (!done) {
            ++it;
            continue;
        }
        std::lock_guard lock(h.mutex);
        if (b.actor != 0) {
            h.attribution.Gone(b.actor);
        }
        if (!why.empty() && (b.fire <= 20 || b.fire % 20 == 0)) {
            LOG_INFO(Core, "coop: rogue: effect {} {} {} of fire {}: {}", b.row, b.thing, b.key & 0xffffffffu, b.fire,
                     why);
        }
        if (auto f = h.fires.find(b.fire); f != h.fires.end() && --f->second.bombs == 0) {
            // (P1b: in a session the spawn sync shared each made bomb, bombchu and nut with the effect bit and removed a
            // bomb as exploded; the dome went as our cast field, the tremor's look as LINK_EFFECT)
            LOG_INFO(Core, "coop: rogue: effect {} fired, hit {} (level {}, {} made){}{}", f->second.id, f->second.hits,
                     f->second.level, f->second.made,
                     f->second.shattered != 0
                         ? ", " + std::to_string(f->second.shattered) + " of them on a frozen enemy"
                         : std::string{},
                     f->second.stunned != 0 ? ", " + std::to_string(f->second.stunned) + " of them on a stunned enemy"
                                            : std::string{});
            h.fires.erase(f);
        }
        it = c.bombs.erase(it);
    }
}

// (Calc's lock held) What the Life step left to say.
void SayHits(Calc& c, CoopPuppet::Guest& guest) {
    Hits& h = TheHits();
    std::vector<std::int32_t> dropped;
    std::set<std::uint64_t> others;
    {
        std::lock_guard lock(h.mutex);
        dropped = std::exchange(h.self_dropped, {});
        others = std::exchange(h.others, {});
    }
    for (const std::int32_t a : dropped) {
        LOG_INFO(Core, "coop: rogue: self hit dropped {}", a);
    }
    for (const std::uint64_t a : others) {
        if (c.named.size() >= kMaxOtherNames) {
            break;
        }
        std::string name = NameOf(guest, a);
        if (name.empty()) {
            name = "?";
        }
        if (c.named.insert(name).second) {
            LOG_INFO(Core, "coop: rogue: a hit near a fire came from {} ({}), not one of our made actors: not counted",
                     name, Hex(a));
        }
    }
}

// (Calc's lock held) design-trial-cool-abilities-0152 P2: each orbiting copy a step round the fire's centre (Wanted
// gives the director its new place each frame), and each touch row's touched enemies get its condition through the
// area request (as an area fire's), each enemy once a cooldown (Runner::Cooldown, x Haste). The touch is read every
// kTouchEveryFrames frames.
constexpr std::uint64_t kTouchEveryFrames = 2;
// Held as a fire is (downed, an event, a menu, a load): the copies go on circling, but nothing is stunned.
void Orbits(Calc& c, CoopPuppet::Guest& guest, std::uint64_t main, bool held, std::uint64_t now_ms) {
    if (std::none_of(c.bombs.begin(), c.bombs.end(), [](const Bomb& b) { return b.orbit.has_value(); })) {
        c.touches.clear();
        return;
    }
    if (c.centre) {
        for (Bomb& b : c.bombs) {
            if (b.orbit) {
                b.at = re::OrbitAt(*c.centre, *b.orbit, now_ms - b.orbit_ms);
                b.at[1] += b.lift_m;
            }
        }
    }
    if (held || main == 0 || c.frames % kTouchEveryFrames != 0) {
        return;
    }
    std::map<std::string_view, std::vector<Vec3>> copies;
    for (const Bomb& b : c.bombs) {
        const re::Row* row = b.orbit && b.actor != 0 ? CoopRogueArsenal::Find(b.row) : nullptr;
        if (row != nullptr && row->touch_dm != 0) {
            copies[row->id].push_back({b.at[0], b.at[1] - b.lift_m, b.at[2]});  // (from the ground: an enemy's place)
        }
    }
    if (copies.empty()) {
        return;
    }
    const Foes foes = LivingFoes(guest, main);
    for (const auto& [id, at] : copies) {
        const re::Row& row = *CoopRogueArsenal::Find(id);
        const auto due = c.touches[id].Due(at, foes.at, foes.actor, static_cast<float>(row.touch_dm) / 10.0f,
                                           c.runner.Cooldown(id), now_ms);
        if (due.empty()) {
            continue;
        }
        std::vector<std::uint64_t> actors;
        for (const int t : due) {
            actors.push_back(foes.actor[static_cast<std::size_t>(t)]);
        }
        const std::size_t started = CoopRogueItemsGame::AreaCond(guest, main, c.link, actors, row.area_cond, row.id,
                                                                 g_players.load(std::memory_order_acquire), now_ms);
        if (++c.touch_lines <= 20 || c.touch_lines % 20 == 0) {
            LOG_INFO(Core, "coop: rogue: effect {}: {} copies touched {} enemies, cond {} started on {}", id, at.size(),
                     actors.size(), row.area_cond, started);
        }
    }
}

std::vector<CoopSpawn::Copy> Wanted(const Calc& c, std::uint64_t now_ms) {
    std::vector<CoopSpawn::Copy> out;
    for (const Bomb& b : c.bombs) {
        if (now_ms < b.asked_ms) {
            continue;  // a staggered one (the tremor's second ring): asked at its time
        }
        CoopSpawn::Copy copy;
        copy.key = b.key;
        copy.actor = std::string(b.thing);
        copy.position = {b.at[0], b.at[1], b.at[2]};
        copy.rotation = b.rotation;  // (place off: only the create's argument takes it)
        // made where it is, left there; P2: an orbiting copy is put on its circle each frame (its setter too: an
        // actor with a body takes the place through it, coop_spawn.cpp Bodyless)
        copy.place = b.orbit.has_value();
        copy.setter = b.orbit.has_value();
        copy.real = true;    // the game's own actor, never the harmless stand-in
        // A set-off row's (the bomb's) act is explode once made; any other runs by itself, never made again
        // (remakes 0), and goes when it ends (or is let go: Finish).
        copy.act = b.set_off && b.actor != 0 ? CoopSpawn::Act::explode : CoopSpawn::Act::show;
        out.push_back(std::move(copy));
    }
    return out;
}

// P2c (design N5 GUESSES: the trial rows magnet and swiftness, armed by the dev command only). magnet puts each drop
// within its reach a step nearer our Link (its place, actor + 0x31c); swiftness puts our Link a part of his own move
// this frame further along it. Each frame first reads whether the game kept last frame's put: kept when the actor is
// now nearer the place we put it than the place it was (both move on the same way), counted for the line every 5 s.
float Apart(const Vec3& a, const Vec3& b) {
    const float dx = a[0] - b[0], dy = a[1] - b[1], dz = a[2] - b[2];
    return std::sqrt(dx * dx + dy * dy + dz * dz);
}

void Guesses(Calc& c, CoopPuppet::Guest& guest, std::uint64_t main, const Vec3& link_at,
             const CoopRogueEffectsLink::Mods& m, std::uint64_t now_ms) {
    constexpr std::uint64_t kSayMs = 5000;
    if (m.stride_pct > 100) {
        if (c.stride_put && Apart(link_at, c.stride_put->first) < Apart(link_at, c.stride_put->second)) {
            ++c.stride_kept;
        }
        c.stride_put.reset();
        if (c.stride_last) {
            const Vec3 extra = CoopRogueCombos::Stride(*c.stride_last, link_at, m.stride_pct);
            const Vec3 to{link_at[0] + extra[0], link_at[1], link_at[2] + extra[2]};
            if ((extra[0] != 0.0f || extra[2] != 0.0f) &&
                guest.Write(c.link + CoopPuppet::addr::kActorPosition, to.data(), sizeof to)) {
                c.stride_put = std::pair{to, link_at};
                ++c.stride_moved;
            }
        }
        c.stride_last = c.stride_put ? c.stride_put->first : link_at;
    } else {
        c.stride_last.reset();
        c.stride_put.reset();
    }
    if (m.magnet_dm != 0) {
        std::map<std::uint64_t, std::pair<Vec3, Vec3>> put;
        CoopFairy::WalkActors(guest, main, [&](std::uint64_t a) {
            if (!CoopFairy::ActorPresent(guest, a) || !CoopDrops::IsDrop(NameOf(guest, a))) {
                return false;
            }
            Vec3 at{};
            if (!guest.Read(a + CoopPuppet::addr::kActorPosition, at.data(), sizeof at)) {
                return false;
            }
            if (const auto was = c.magnet_put.find(a);
                was != c.magnet_put.end() && Apart(at, was->second.first) < Apart(at, was->second.second)) {
                ++c.magnet_kept;
            }
            if (const auto to = CoopRogueCombos::Pull(at, link_at, static_cast<float>(m.magnet_dm) / 10.0f);
                to && put.size() < 16 && guest.Write(a + CoopPuppet::addr::kActorPosition, to->data(), sizeof *to)) {
                put[a] = std::pair{*to, at};
                ++c.magnet_moved;
            }
            return false;
        });
        c.magnet_put = std::move(put);
    } else {
        c.magnet_put.clear();
    }
    if ((c.magnet_moved != 0 || c.stride_moved != 0) && now_ms - c.guess_said_ms >= kSayMs) {
        c.guess_said_ms = now_ms;
        if (m.magnet_dm != 0) {
            LOG_INFO(Core, "coop: rogue: magnet (N5 guess): {} drop puts so far, {} kept by the next frame",
                     c.magnet_moved, c.magnet_kept);
        }
        if (m.stride_pct > 100) {
            LOG_INFO(Core, "coop: rogue: swiftness (N5 guess): {} puts on our Link so far, {} kept by the next frame",
                     c.stride_moved, c.stride_kept);
        }
    }
}

std::optional<CoopPuppet::Call> Next(CoopPuppet::Guest& guest, bool after_call, std::uint64_t result,
                                     std::uint64_t /*now_ms*/) {
    if (after_call) {
        // (no game call of the make rows' own: the director makes and sets off the bombs; P1a's looks are the Link
        // side's calls)
        return CoopRogueEffectsLinkGame::After(guest, result);
    }
    if (!g_active.load(std::memory_order_acquire)) {
        return std::nullopt;
    }
    Calc& c = TheCalc();
    std::lock_guard lock(c.mutex);
    const std::uint64_t now_ms = SteadyMs();
    const std::uint64_t main = g_main.load(std::memory_order_acquire);
    const bool rearm = std::exchange(c.rearm, false);
    if (rearm) {
        // A scene swap (design 4.4): our bombs forgotten (the director deletes what it made), the timer at a full
        // cooldown.
        Hits& h = TheHits();
        {
            std::lock_guard hl(h.mutex);
            h.attribution.Clear();
            h.fires.clear();
        }
        c.bombs.clear();
        c.link = 0;
        c.runner.Rearm(now_ms);
        c.touches.clear();
        c.looked.clear();
        c.centre_was.reset();
        CoopRogueItemsGame::Clear();  // (design-rogue-item-upgrades-0144: strikes, cooldowns, spins)
    }
    re::Hold hold;
    hold.event = g_event.load(std::memory_order_acquire);
    hold.menu = g_menu.load(std::memory_order_acquire);
    hold.in_form = CoopEnemyFormsGame::OurFormOn();
    Vec3 link_at{};
    std::optional<float> facing;
    std::optional<Vec3> form_at;          // phase C: in a form, the form actor's place and forward
    std::optional<float> form_facing;
    if (main == 0) {
        c.link = 0;
    } else {
        if (c.link != 0 && !CoopFairy::ActorPresent(guest, c.link)) {
            c.link = 0;
        }
        if (++c.frames % kFindEveryFrames == 1 || c.link == 0) {
            std::uint64_t found = CoopFairy::FindActor(guest, main, "Player_Child");
            if (found == 0) {
                found = CoopFairy::FindActor(guest, main, "Player_Adult");
            }
            c.link = found;
        }
    }
    if (c.link == 0 || !guest.Read(c.link + CoopPuppet::addr::kActorPosition, link_at.data(), sizeof link_at)) {
        hold.loading = true;
        g_link_life.store(0, std::memory_order_release);
    } else {
        std::array<float, 9> rows{};
        if (guest.Read(c.link + CoopPuppet::addr::kActorRotation, rows.data(), sizeof rows) &&
            std::isfinite(rows[2]) && std::isfinite(rows[8]) && (rows[2] != 0.0f || rows[8] != 0.0f)) {
            facing = std::atan2(rows[2], rows[8]);  // (as the forms read his forward)
        }
        const auto life = LifeOf(guest, c.link);
        g_link_life.store(life ? life->first : 0, std::memory_order_release);
        hold.downed = life && life->second <= 0;  // (no life left: downed or dying, solo or not)
        if (hold.in_form) {
            const std::uint64_t form = CoopEnemyFormsGame::OurFormActor();
            Vec3 at{};
            if (form != 0 && CoopFairy::ActorPresent(guest, form) &&
                guest.Read(form + CoopPuppet::addr::kActorPosition, at.data(), sizeof at)) {
                form_at = at;
                std::array<float, 9> fr{};
                if (guest.Read(form + CoopPuppet::addr::kActorRotation, fr.data(), sizeof fr) &&
                    std::isfinite(fr[2]) && std::isfinite(fr[8]) && (fr[2] != 0.0f || fr[8] != 0.0f)) {
                    form_facing = std::atan2(fr[2], fr[8]);
                }
            }
        }
    }
    const auto from = re::FireFrom(hold.in_form, link_at, facing, form_at, form_facing);
    // design-trial-cool-abilities-0152 P2: the fire's centre this frame; a moving_only row waits while it stood still.
    hold.still = !(from && c.centre_was && re::Moved(*c.centre_was, from->at));
    c.centre_was = from ? std::optional<Vec3>(from->at) : std::nullopt;
    if (from) {
        c.centre = from->at;
    }
    Fuses(c, guest, main, now_ms);
    Finish(c, now_ms);
    Orbits(c, guest, main, hold.Any(), now_ms);
    SayHits(c, guest);
    {  // P1a: Zora's Haste and Kokiri Bloom on the make rows (1000 / 0 while not owned)
        const CoopRogueEffectsLink::Mods m = CoopRogueEffectsLinkGame::Mods();
        c.runner.Tune(m.MakePermille(), m.bloom_extra);
        // P2 combos: goddess_wrath fires while our ward is up; ward_breaker when it takes a hit or goes down.
        const bool ward = CoopRogueEffectsLinkGame::WardUp();
        const std::uint64_t warded = CoopRogueEffectsLinkGame::WardedHits();
        if (warded != c.warded_seen || (c.ward_was && !ward)) {
            c.runner.Poke();
        }
        c.warded_seen = warded;
        c.ward_was = ward;
        c.runner.SetWard(ward);
        if (!hold.Any() && !hold.in_form && c.link != 0 && main != 0) {  // (Link's own stride and reach)
            Guesses(c, guest, main, link_at, m, now_ms);  // P2c magnet / swiftness (N5 guesses)
        } else {
            c.stride_last.reset();
            c.stride_put.reset();
            c.magnet_put.clear();
        }
        // P2c shatter: the frozen read while an armed row (shatter, avalanche) or ice_arrow (our own hits) wants it;
        // cool-abilities P3: the stunned read while one (thunderclap) does.
        StateRead(c, guest, main,
                  !hold.loading && (c.runner.Wants(&CoopRogueArsenal::Row::frozen_pct) || m.frost_pct > 100),
                  !hold.loading && c.runner.Wants(&CoopRogueArsenal::Row::stunned_pct));
    }
    const std::size_t cap = re::LiveCap(g_players.load(std::memory_order_acquire));
    // (cool-abilities P2: the circling copies take none of the shared cap: Room)
    const auto orbiting = static_cast<std::size_t>(
        std::count_if(c.bombs.begin(), c.bombs.end(), [](const Bomb& b) { return b.orbit.has_value(); }));
    if (CoopRogueItemsGame::Armed() || CoopRogueItemsGame::Busy()) {
        // design-rogue-item-upgrades-0144 P1a: the item rows' MAKE (a blast at the hit place) through this make path,
        // each a fire of its own (its attribution, self-hit drop, LiveCap and the spawn sync's effect bit with it).
        const auto makes = CoopRogueItemsGame::Step(guest, main, hold.loading ? 0 : c.link,
                                                    g_players.load(std::memory_order_acquire),
                                                    re::Room(c.bombs.size(), orbiting, cap), now_ms);
        for (const CoopRogueItemsGame::MakeOrder& o : makes) {
            const std::uint64_t id = ++c.fires;
            {
                Hits& h = TheHits();
                std::lock_guard hl(h.mutex);
                FireLog& f = h.fires[id];
                f.id = std::string(o.row);
                f.level = o.level;
                f.bombs = 1;
            }
            Bomb b;
            b.key = CoopSpawn::Director::kRogueKeyBit | ++c.seq;
            b.fire = id;
            b.row = o.row;
            b.thing = o.thing;
            b.set_off = o.set_off;
            b.at = o.at;
            b.asked_ms = now_ms + o.delay_ms;
            c.bombs.push_back(b);
        }
    }
    if (const auto fire = from ? c.runner.Step(now_ms, hold, c.bombs.size(), cap, orbiting) : std::nullopt; fire) {
        const Foes foes = LivingFoes(guest, main);
        // (P2: parts; P1: each through its carrier. count 0: over LiveCap, the make skipped, the area's condition on)
        auto orders = fire->count != 0
                          ? CoopRogueCombos::Orders(*fire->row, from->at, from->yaw, foes.at, fire->count, fire->level)
                          : std::vector<CoopRogueCombos::PartOrder>{};
        if (fire->row->aim == CoopRogueArsenal::Aim::orbit) {
            // P2 Aim::orbit: the row's copies stay while it is armed; a fire makes only the missing ones.
            if (!OrbitMade(fire->row->thing)) {
                orders.clear();
            }
            const auto circling = static_cast<std::size_t>(std::count_if(
                c.bombs.begin(), c.bombs.end(), [&](const Bomb& b) { return b.orbit && b.row == fire->row->id; }));
            orders.erase(orders.begin(), orders.begin() + static_cast<std::ptrdiff_t>(std::min(circling, orders.size())));
        }
        if (const std::size_t room = fire->row->aim == CoopRogueArsenal::Aim::orbit
                                         ? re::kCapAll - std::min(c.bombs.size(), re::kCapAll)
                                         : re::Room(c.bombs.size(), orbiting, cap);
            orders.size() > room) {
            orders.resize(room);  // (P1: the area's things at the foes, cut to the room under LiveCap)
        }
        const std::uint64_t id = ++c.fires;
        if (!orders.empty()) {
            Hits& h = TheHits();
            std::lock_guard hl(h.mutex);
            FireLog& f = h.fires[id];
            f.id = std::string(fire->row->id);
            f.level = fire->level;
            f.bombs = static_cast<std::uint32_t>(orders.size());
        }
        std::string where;
        for (const CoopRogueCombos::PartOrder& po : orders) {
            const re::MakeOrder& o = po.order;
            Bomb b;
            b.key = CoopSpawn::Director::kRogueKeyBit | ++c.seq;
            b.fire = id;
            b.pct = fire->pct;
            b.row = fire->row->id;
            b.thing = po.thing;
            b.set_off = po.set_off;
            b.fuse = po.fuse;
            b.at = o.at;
            if (o.yaw) {
                b.rotation = re::YawMatrix(*o.yaw);
            }
            b.asked_ms = now_ms + o.delay_ms;
            if (fire->row->aim == CoopRogueArsenal::Aim::orbit) {
                b.orbit = o.phase;
                b.orbit_ms = now_ms;
                b.lift_m = static_cast<float>(fire->row->lift_dm) / 10.0f;
            }
            c.bombs.push_back(b);
            where += (where.empty() ? "" : ", ") + Place(o.at) +
                     (o.target >= 0 ? " at an enemy" : fire->row->aim == CoopRogueArsenal::Aim::at_foe ? " ahead of Link" : "") +
                     (o.delay_ms != 0 ? " +" + std::to_string(o.delay_ms) + " ms" : "");
        }
        if (fire->row->aim == CoopRogueArsenal::Aim::orbit && !orders.empty()) {
            // P2: the row's copies (the new ones with them) spread evenly again, the oldest going on where it is.
            std::vector<Bomb*> all;
            for (Bomb& b : c.bombs) {
                if (b.orbit && b.row == fire->row->id) {
                    all.push_back(&b);
                }
            }
            const float base = *all.front()->orbit + 6.28318530718f *
                                                         static_cast<float>((now_ms - all.front()->orbit_ms) % re::kOrbitTurnMs) /
                                                         static_cast<float>(re::kOrbitTurnMs);
            for (std::size_t k = 0; k < all.size(); ++k) {
                all[k]->orbit = base + 6.28318530718f * static_cast<float>(k) / static_cast<float>(all.size());
                all[k]->orbit_ms = now_ms;
            }
        }
        g_last_fire_ms.store(now_ms, std::memory_order_release);
        const auto looked = c.looked.find(fire->row->id);
        if (!fire->row->look.empty() && !hold.in_form &&  // (phase C: no look on our hidden Link)
            re::LookDue(fire->row->look_gap_ms,
                        looked != c.looked.end() ? std::optional<std::uint64_t>(looked->second) : std::nullopt, now_ms)) {
            c.looked[fire->row->id] = now_ms;  // (P2 look_gap_ms: fire_trail's cast once a 4 s)
            CoopRogueEffectsLinkGame::Look(fire->row->look);  // P1b: the row's look on our Link (LINK_EFFECT to others)
        }
        // design-trial-cool-abilities-0152 P1: the AREA carrier's conditions on the enemies round the fire's centre
        // (our Link, or our form), nearest first, at most its count (CoopRogueCombos::Areas); none in reach: nothing.
        std::string area;
        // (design-cool-abilities-owner-request-0152 3: a condition-only area x our effect rows of it, ember_heart)
        for (const CoopRogueCombos::Area& a :
             CoopRogueCombos::Areas(*fire->row, fire->level, CoopRogueItemsGame::OfPct(fire->row->id))) {
            std::vector<std::uint64_t> actors;
            for (const int t : re::AreaTargets(from->at, foes.at, static_cast<float>(a.radius_dm) / 10.0f, a.most)) {
                actors.push_back(foes.actor[static_cast<std::size_t>(t)]);
            }
            const std::size_t started =
                actors.empty() ? 0
                               : CoopRogueItemsGame::AreaCond(guest, main, hold.loading ? 0 : c.link, actors, a.cond,
                                                              fire->row->id,
                                                              g_players.load(std::memory_order_acquire), now_ms);
            area += "; cond " + std::to_string(a.cond) + " within " + std::to_string(a.radius_dm / 10.0f) +
                    " m: started on " + std::to_string(started) + " of " + std::to_string(actors.size());
        }
        if (id <= 20 || id % 20 == 0) {
            LOG_INFO(Core, "coop: rogue: effect {} fire {} (level {}, {} enemies within {} m): {} {} {}{}{}",
                     fire->row->id, id, fire->level, foes.at.size(), re::kAimRangeM, orders.size(),
                     orders.empty() ? std::string_view("made") : orders.front().thing, where, area,
                     hold.in_form ? " (from our form)" : "");
        }
    }
    if (!c.bombs.empty() || c.listed) {
        CoopSpawn::TheDirector().SetRogue(c.bombs.empty() ? 0 : main, Wanted(c, now_ms));
        c.listed = !c.bombs.empty();
    }
    CoopRogueEffectsLinkGame::Here here;
    here.main = main;
    here.link = hold.loading ? 0 : c.link;
    here.hold = hold;
    here.rearm = rearm;
    here.now_ms = now_ms;
    auto call = CoopRogueEffectsLinkGame::Step(guest, here);
    if (!c.runner.On() && c.bombs.empty() && !CoopRogueEffectsLinkGame::Busy() && !call &&
        !CoopRogueItemsGame::Armed() && !CoopRogueItemsGame::Busy()) {
        g_active.store(false, std::memory_order_release);  // (disarmed, the last bomb gone, the Link side done)
    }
    return call;
}

// The Life step's judgement of P0a's made actors (below LifeStep).
// 'made' (enemy_hit only): the table row of the fire whose actor hit (design-rogue-weapon-upgrades-0144 W2, W9).
re::Judged Judge(std::uint64_t life, std::uint64_t by, std::int32_t sum, std::uint64_t link_life, bool frozen,
                 bool stunned, const re::Row** made);

void UseCaller() {
    static const bool registered = [] {
        CoopSpawn::UseDirector();  // (the bombs are made by the copy director, solo too)
        CoopSvc::AddCaller(CoopCallerOrders::kRogueEffects, [](CoopPuppet::Guest& guest, bool after_call,
                                                              std::uint64_t result, std::uint64_t now_ms) {
            return Next(guest, after_call, result, now_ms);
        });
        return true;
    }();
    (void)registered;
}

// Arms `id` at `level` (c.mutex held): a Link-side row joins what our Link owns, a make row is the Runner's. The line.
std::string ArmRow(Calc& c, const std::string& id, int level) {
    if (const re::Row* item = CoopRogueArsenal::Find(id); item != nullptr && item->kind == CoopRogueArsenal::Kind::item) {
        // design-rogue-item-upgrades-0144: an item row acts on its item's hits (coop_rogue_items_game.h), no timer.
        std::string line = CoopRogueItemsGame::Arm(id, level, false);
        if (CoopRogueItemsGame::Armed()) {
            UseCaller();
            g_active.store(true, std::memory_order_release);
        }
        return line;
    }
    std::string replaced;
    if (const re::Row* combo = CoopRogueArsenal::Find(id);
        combo != nullptr && combo->kind == CoopRogueArsenal::Kind::combo && (combo->live || combo->trial)) {
        // P2 (appendix A4): a combo replaces both its partners (their timers, wards and upgrades go with them).
        for (const std::string_view p : {combo->partner_a, combo->partner_b}) {
            if (c.runner.Level(p) != 0 || CoopRogueEffectsLinkGame::Show().find(std::string(p) + " ") != std::string::npos) {
                replaced += (replaced.empty() ? "" : " and ") + std::string(p);
            }
            c.runner.Disarm(p);
            CoopRogueEffectsLinkGame::Disarm(p);
        }
        if (!replaced.empty()) {
            replaced = " (replaces " + replaced + ")";
        }
    }
    if (const re::Row* row = CoopRogueArsenal::Find(id);
        row != nullptr && row->block != CoopRogueArsenal::Block::make && row->block != CoopRogueArsenal::Block::area) {
        // P1a: a Link-side row joins what our Link owns (the make row stays armed beside it).
        switch (CoopRogueEffectsLinkGame::Arm(id, level)) {
        case CoopRogueEffectsLinkGame::Armed::ok:
            break;
        case CoopRogueEffectsLinkGame::Armed::not_live:
            return "rogue: " + id + " is not proven yet";
        default:
            return re::Usage();
        }
        UseCaller();
        g_active.store(true, std::memory_order_release);
        const std::string line = "rogue: " + id + " owned, level " +
                                 std::to_string(CoopRogueArsenal::ClampLevel(*row, level)) + replaced + " (owned: " +
                                 CoopRogueEffectsLinkGame::Show() + ")";
        LOG_INFO(Core, "coop: {}", line);
        return line;
    }
    switch (c.runner.Arm(id, level)) {
    case re::Runner::Armed::unknown:
        return "rogue: no effect '" + id + "'; " + re::Usage();
    case re::Runner::Armed::not_live:
        return "rogue: " + id + " is not in v1 (its proof failed) or not a make row yet";
    case re::Runner::Armed::full:
        return "rogue: " + id + ": every weapon slot is taken (" + c.runner.Show() + ")";
    case re::Runner::Armed::ok:
        break;
    }
    const re::Row& row = *CoopRogueArsenal::Find(id);
    const int armed = c.runner.Level(id);
    if (CoopRogueArsenal::LinkSideToo(row)) {
        CoopRogueEffectsLinkGame::Arm(id, level);  // P2: its own ward is the Link side's (cool-abilities P2: and
                                                   // fairy_guardian's heal)
    }
    UseCaller();
    g_active.store(true, std::memory_order_release);
    const std::string line = "rogue: effect " + std::string(row.id) + " armed, level " + std::to_string(armed) +
                             " (every " + std::to_string(CoopRogueArsenal::At(row, row.cooldown_ms, armed)) +
                             " ms, " + std::to_string(CoopRogueArsenal::At(row, row.count, armed)) + " " +
                             std::string(row.thing) + ", hit " + std::to_string(CoopRogueArsenal::At(row, row.pct, armed)) +
                             "%)" + replaced;
    LOG_INFO(Core, "coop: {}", line);
    return line;
}

}  // namespace

bool DevOn() {
    static const bool on = [] {
        const char* v = std::getenv("LICHII_COOP_ROGUE_DEV");
        return v != nullptr && std::strcmp(v, "1") == 0;
    }();
    return on;
}

std::optional<std::string> OnChat(std::string_view text) {
    if (!DevOn()) {
        return std::nullopt;
    }
    if (auto fx = CoopRogueFxGame::OnChat(text)) {   // /rogue fx (design-element-fx-0152 P2)
        return fx;
    }
    if (auto item = CoopRogueItemsGame::OnChat(text)) {   // /rogue item, /rogue cond (design-rogue-item-upgrades-0144)
        if (CoopRogueItemsGame::Armed() || CoopRogueItemsGame::Busy()) {
            UseCaller();
            g_active.store(true, std::memory_order_release);
        }
        return item;
    }
    const auto command = re::ParseCommand(text);
    if (!command) {
        return std::nullopt;
    }
    Calc& c = TheCalc();
    std::lock_guard lock(c.mutex);
    switch (command->kind) {
    case re::Command::Kind::show: {
        std::string armed = CoopRogueEffectsLinkGame::Show();
        if (c.runner.On()) {
            armed = c.runner.Show() + (armed.empty() ? "" : ", ") + armed;
        }
        if (const std::string items = CoopRogueItemsGame::Show(); !items.empty()) {
            armed += (armed.empty() ? "" : ", ") + items;
        }
        return "rogue: " + (armed.empty() ? std::string("nothing armed") : armed + " armed") + "; " + re::Usage();
    }
    case re::Command::Kind::wave:
        UseCaller();
        CoopRogueEffectsLinkGame::Wave();
        g_active.store(true, std::memory_order_release);
        LOG_INFO(Core, "coop: rogue: wave (dev)");
        return std::string("rogue: wave");
    case re::Command::Kind::bad:
        return re::Usage();
    case re::Command::Kind::off:
        c.runner.Disarm();
        CoopRogueEffectsLinkGame::Disarm();  // (a ward up ends, a Heart Vessel's hearts go back, at the next step)
        CoopRogueItemsGame::Disarm();
        LOG_INFO(Core, "coop: rogue: effect off");
        return std::string("rogue: effect off");
    case re::Command::Kind::effect:
        break;
    }
    return ArmRow(c, command->id, command->level);
}

std::string ArmPicked(std::string_view id, int level) {
    Calc& c = TheCalc();
    std::lock_guard lock(c.mutex);
    return ArmRow(c, std::string(id), level);
}

void OwnPickedGrant(std::uint8_t id, int level) {
    if (CoopRogueAura::KindsOfGrant(id) == 0 || level <= 0) {
        return;  // (no look: the grant is a thing you see, or a filler)
    }
    CoopRogueEffectsLinkGame::OwnGrant(id, level);
    UseCaller();
    g_active.store(true, std::memory_order_release);
}

void DisarmPicked() {
    Calc& c = TheCalc();
    std::lock_guard lock(c.mutex);
    c.runner.Disarm();
    CoopRogueEffectsLinkGame::Disarm();   // (a ward up ends, a Heart Vessel's hearts go back, at the next step)
    CoopRogueItemsGame::Disarm();         // (design-rogue-item-upgrades-0144 4.4: run end disarms every item row)
    LOG_INFO(Core, "coop: rogue: effect off (run end)");
}

bool Active() {
    return g_active.load(std::memory_order_acquire);
}

void Frame(std::uint64_t main_base, const std::optional<std::string>& scene, bool event, bool menu, std::size_t players,
           std::uint64_t /*now_ms*/, std::optional<std::int32_t> magic_most) {
    CoopRogueFxGame::Frame(main_base, scene, event, menu);
    if (!g_active.load(std::memory_order_acquire)) {
        // rca-frost-real-hit-0144 cause 2: another player's item hit on an enemy we own is due (CoopRogueItemsOwner,
        // noted by the objects sync) while nothing is armed here: wake the calc step for it (one load while idle; never
        // in solo: only a session notes). Here, not at the note: this thread holds no sync lock, and main / scene are
        // set below before the step runs. It sleeps again once nothing is due (Next's end).
        if (!CoopRogueItemsOwner::Pending()) {
            return;
        }
        UseCaller();
        g_active.store(true, std::memory_order_release);
    }
    CoopRogueEffectsLinkGame::SetMagicMost(magic_most);
    g_main.store(main_base, std::memory_order_release);
    g_event.store(event, std::memory_order_release);
    g_menu.store(menu, std::memory_order_release);
    g_players.store(std::max<std::size_t>(1, players), std::memory_order_release);
    Calc& c = TheCalc();
    std::lock_guard lock(c.mutex);
    if (scene != c.scene) {
        if (c.scene || scene) {
            c.rearm = true;
        }
        c.scene = scene;
    }
}

std::int32_t LifeStep(std::uint64_t life, std::int32_t sum, const std::function<std::uint64_t()>& attacker,
                      const std::function<std::uint32_t()>& strength, const std::function<std::uint64_t()>& kind) {
    if (sum > 0 && CoopRogueMake::TheEffectCopies().Any()) {
        // P1b (design N4): a live copy of another player's effect actor (a run's bomb, bombchu or nut) hit our own
        // Link here: dropped, PvP off. By the record's attacker only (an enemy's hit in the same frames is taken).
        auto& copies = CoopRogueMake::TheEffectCopies();
        if (CoopRogueMake::DropOnOurLink(CoopDifficulty::TheKinds().Of(life) == CoopDifficulty::Kind::our_link_life,
                                         copies.Holds(attacker()), CoopPvp::On(), sum)) {
            copies.NoteDropped(sum);
            return 0;
        }
    }
    if (!g_active.load(std::memory_order_acquire) || sum <= 0) {
        return sum;
    }
    const std::uint64_t by = attacker();
    const std::uint64_t link_life = g_link_life.load(std::memory_order_acquire);
    // Phase C: our own enemy form is our body as Link is: a made actor's hit on its life is dropped (PvP off), never
    // an enemy hit (a tremor at the form's feet would wear its own form down).
    const std::uint64_t form_life = CoopEnemyFormsGame::OurFormLife();
    const std::uint64_t self = form_life != 0 && life == form_life ? form_life : link_life;
    const bool frozen = life != self && FrozenNow(life);   // P2c shatter / ice_arrow
    const re::Row* made = nullptr;
    const re::Judged j = Judge(life, by, sum, self, frozen, life != self && StunnedNow(life), &made);
    const bool ours = j.why != re::Judged::Why::not_ours;
    // P1a: Nayru's Ward and Hylian Fortitude on our Link, Goron's Might on our hits (after the row's own percent).
    if (life != 0 && life == link_life) {
        return CoopRogueEffectsLinkGame::OnOurLink(j.sum, by, ours);
    }
    // design-rogue-item-upgrades-0144 4.1: a hit of one of our items (never a made actor's: Judge said not ours) takes
    // its SCALE rows here, before Might; its MAKE / COND go to the calc thread. design-rogue-weapon-upgrades-0144 W2: a
    // made actor's enemy hit takes the effect rows of its fire's row the same way (after the row's own pct).
    const std::int32_t item_sum = !ours                 ? CoopRogueItemsGame::OnHit(life, j.sum, by, strength, kind)
                                  : made != nullptr     ? CoopRogueItemsGame::OnMadeHit(life, j.sum, by, made->id, j.fire)
                                                        : j.sum;
    return CoopRogueEffectsLinkGame::OnOther(life, item_sum, by, ours, frozen);
}

namespace {

re::Judged Judge(std::uint64_t life, std::uint64_t by, std::int32_t sum, std::uint64_t link_life, bool frozen,
                 bool stunned, const re::Row** made) {
    Hits& h = TheHits();
    std::lock_guard lock(h.mutex);
    if (h.attribution.Size() == 0 && h.fires.empty()) {
        re::Judged none;
        none.sum = sum;
        return none;
    }
    const re::Judged j = h.attribution.Judge(life, by, sum, link_life, CoopPvp::On(), frozen, stunned);
    switch (j.why) {
    case re::Judged::Why::enemy_hit:
        if (auto f = h.fires.find(j.fire); f != h.fires.end()) {
            ++f->second.hits;
            f->second.shattered += j.shattered ? 1 : 0;
            f->second.stunned += j.stunned ? 1 : 0;
            if (made != nullptr) {
                *made = CoopRogueArsenal::Find(f->second.id);   // (an item row's blast: its own id, never a .of)
            }
        }
        break;
    case re::Judged::Why::self_dropped:
        if (h.self_dropped.size() < 64) {
            h.self_dropped.push_back(sum);
        }
        break;
    case re::Judged::Why::not_ours: {
        const std::uint64_t last = g_last_fire_ms.load(std::memory_order_acquire);
        if (by != 0 && life != link_life && last != 0 && SteadyMs() - last <= kNearFireMs && h.others.size() < 8) {
            h.others.insert(by);
        }
        break;
    }
    case re::Judged::Why::pvp:
        break;
    }
    return j;
}

}  // namespace

}  // namespace CoopRogueEffectsGame
