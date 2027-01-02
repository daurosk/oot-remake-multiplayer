// SPDX-License-Identifier: GPL-3.0-or-later
#include "coop_boss_aim.h"  // design-boss-target-steer-0142 P1
#include "coop_boss_bones.h"  // design-boss-copies-0152 P5
#include "coop_hit_window.h"  // P7
#include "coop_boss_rally.h"  // fix-phantom-ganon-rally-0152: HasRally
#include "coop_ganon_arrows.h"
#include "coop_ganon_helpers.h"
#include "coop_ganon_parts.h"  // fix-ganon-tail-arm-phase-0153
#include "coop_boss_fights.h"  // boss-group-hits: whether the boss's fight has the multiplayer changes
#include "coop_boss_group.h"  // boss-group-hits: who hit our boss
#include "coop_boss_sisters_hold.h"
#include "coop_deeds.h"
#include "coop_boss_ask.h"  // design-boss-event-flag-0142 P1
#include "coop_every.h"     // (the boss asks' own clock)
#include "coop_child_probe.h"  // IsEachGamesOwn
#include "coop_hit_replay.h"  // IsHookshot, kHitTemplate
#include "coop_objects_sync.h"
#include "coop_smooth_stats.h"  // design-sync-smoothness-0152 P0

#include <cstdio>  // std::snprintf (TurnLine)
#include "coop/protocol/animation_words.hpp"
#include "coop/protocol/codec.hpp"  // design-boss-copies-0152 P0: a boss sample's bytes
#include "coop/protocol/heroes_villains.hpp"  // hv_kind: a Malice raise
#include "coop/protocol/spawn_guard.hpp"  // fix-spawn-grief-0144
#include "coop_core_switches.h"
#include "coop_seen.h"
#include "coop_stun_start.h"  // fix-boss-guest-stun-0152
#include "coop_shop_sale.h"  // fix-rando-once-gifts-0152: kTreasurePrizeChest
#include "coop_sensor_claim.h"
#include "coop_bomb_share.h"
#include "coop_boss.h"
#include "coop_dungeon.h"
#include "coop_enemy_base.h"  // design-enhanced-enemies-shared 5: a custom enemy by its base
#include "coop_enemy_forms_unlock.h"
#include "coop_enemy_shots.h"
#include "coop_every.h"  // larvae-targets-2: the aim board's clock
#include "coop_gold_mode.h"
#include "coop_guard.h"
#include "coop_kill_gate.h"
#include "coop_kill_owed.h"  // fix-kill-credit-sent-once-0153
#include "coop_pickups.h"
#include "coop_rogue_arena.h"
#include "coop_rogue_items_owner.h"  // design-rogue-item-upgrades-0144 P2: COND by the enemy's owner
#include "coop_rogue_waves.h"   // field arena F2: another game's share spawn (FindKind)
#include "coop_world.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>  // std::getenv (BossPlaysByFrame)
#include <limits>
#include <tuple>
#include <type_traits>

#include "coop/presence/show_delay.hpp"
#include <variant>

namespace CoopObjects {

namespace proto = coop::protocol;

namespace {

constexpr std::uint64_t kNoHash = ~std::uint64_t{0};

bool Moved(const proto::Vec3& a, const proto::Vec3& b) {
    for (std::size_t i = 0; i < 3; ++i) {
        if (std::fabs(a[i] - b[i]) > 0.01f) {
            return true;
        }
    }
    return false;
}

float SpeedSq(const proto::Vec3& v) {
    return v[0] * v[0] + v[1] * v[1] + v[2] * v[2];
}

bool Turned(const std::optional<proto::Quat>& a, const std::optional<proto::Quat>& b) {
    if (a.has_value() != b.has_value()) {
        return true;
    }
    if (!a) {
        return false;
    }
    float dot = 0.0f;
    for (std::size_t i = 0; i < 4; ++i) {
        dot += (*a)[i] * (*b)[i];
    }
    return std::fabs(dot) < 0.99995f;  // about 1 degree
}

// Normalised linear blend, the short way round.
proto::Quat Nlerp(const proto::Quat& a, proto::Quat b, float t) {
    float dot = 0.0f;
    for (std::size_t i = 0; i < 4; ++i) {
        dot += a[i] * b[i];
    }
    if (dot < 0.0f) {
        for (float& v : b) {
            v = -v;
        }
    }
    proto::Quat q{};
    float len = 0.0f;
    for (std::size_t i = 0; i < 4; ++i) {
        q[i] = a[i] + (b[i] - a[i]) * t;
        len += q[i] * q[i];
    }
    len = std::sqrt(len);
    if (len < 1e-6f) {
        return a;
    }
    for (float& v : q) {
        v /= len;
    }
    return q;
}

bool Finite(const proto::Vec3& v) {
    return std::isfinite(v[0]) && std::isfinite(v[1]) && std::isfinite(v[2]);
}

float Distance(const proto::Vec3& a, const proto::Vec3& b) {
    const float x = a[0] - b[0], y = a[1] - b[1], z = a[2] - b[2];
    return std::sqrt(x * x + y * y + z * z);
}

} // namespace

bool RemovedWhenTaken(std::string_view name) {
    constexpr std::string_view kPrefixes[] = {
        "Obj_TBox_",          // chests
        "Obj_RupeeToken",     // Gold Skulltula tokens and silver rupees
        "Obj_Token_Gold",     // a Gold Skulltula's token
        "Enemy_Skulltula_Gold",
        "Obj_Rupee_",         // a rupee placed once
        "Obj_Heart",          // hearts, heart containers, hearts in water
        "Obj_RedIce_",        // melted by blue fire
        "Obj_Ice_",
        "Obj_BrokenRock_",    // broken by a bomb or the hammer
        "WallCrack",          // bombed open
    };
    constexpr std::string_view kParts[] = {
        "Heart_Piece",        // Obj_*Heart_Piece*
        "SpiderWeb",          // burnt or broken (Deku Tree, Shadow Temple, Ganon's Castle)
        "_CrackWall_",        // bombed open
        "_CrackFloor_",
        "InsideTheDekuTree_FallingFloor_",  // fallen (the Shadow Temple's stays as ground: kept)
    };
    for (const std::string_view p : kPrefixes) {
        if (name.starts_with(p)) return true;
    }
    for (const std::string_view p : kParts) {
        if (name.find(p) != std::string_view::npos) return true;
    }
    return false;
}

// fix-owner-deku-spider-web-0152: a taken thing that hands nothing out, an obstacle another game burnt, broke, blew
// open or melted (a web and its parts, a cracked wall or floor, a rock, red ice). Nobody can take it a second time, so
// the near rule (a pickup we may be taking ourselves) is not for it: the owner's B1 floor web stayed for the partner
// who stood beside it while the web burnt, and the bind window had closed by the time he walked off. Nor is the bind
// window: one loaded later in this scene still stands only if its game did not read the key it made it with.
// fix-deku-bridge-far-0153: the Deku Tree's falling floors too. Loaded and in sight, one falls by its own end
// (CoopObstacleEnd); but the bridge another player broke while we were rooms away came back to our walk still standing
// after the bind window, and nothing took it away. (The Shadow Temple's floor is not RemovedWhenTaken: it stays.)
bool IsTakenObstacle(std::string_view name) {
    if (!RemovedWhenTaken(name)) return false;
    constexpr std::string_view kParts[] = {"SpiderWeb", "InsideTheDekuTree_FallingFloor_", "_CrackWall_",
                                           "_CrackFloor_", "WallCrack", "Obj_BrokenRock_", "Obj_RedIce_", "Obj_Ice_"};
    for (const std::string_view p : kParts) {
        if (name.find(p) != std::string_view::npos) return true;
    }
    return false;
}

std::optional<bool> BossAlive(const std::vector<Seen>& seen, std::span<const std::string_view> bodies) {
    bool unknown = false;
    for (const Seen& s : seen) {
        if (std::find(bodies.begin(), bodies.end(), s.name) == bodies.end()) continue;
        if (!s.life) {
            unknown = true;
        } else if (s.life->life > 0) {
            return true;
        }
    }
    if (unknown) return std::nullopt;
    return false;
}

void NoteBossLives(const std::vector<Seen>& walk, BossLives& last) {
    for (const Seen& s : walk) {
        if (!s.life) continue;
        auto& bodies = last[s.name];
        const auto it = std::find_if(bodies.begin(), bodies.end(),
                                     [&](const BossLifeSeen& b) { return b.address == s.address; });
        if (it != bodies.end()) {
            *it = BossLifeSeen{s.address, s.life->life, false};
        } else {
            // A new body of that name: the readings of deleted ones are over (the newest body speaks for the
            // name, as one reading per name did).
            std::erase_if(bodies, [](const BossLifeSeen& b) { return b.removed; });
            bodies.push_back(BossLifeSeen{s.address, s.life->life, false});
        }
    }
}

void NoteBossesLeft(const std::vector<Seen>& walk, std::span<const std::string_view> bodies, BossLives& last) {
    for (const std::string_view body : bodies) {
        const auto it = last.find(body);
        if (it == last.end()) continue;
        for (BossLifeSeen& b : it->second) {
            b.left = b.left || std::none_of(walk.begin(), walk.end(), [&](const Seen& s) { return s.address == b.address; });
        }
    }
}

const BossLifeSeen* BossLifeOf(const BossLives& last, std::string_view name, std::uint64_t address) {
    const auto it = last.find(name);
    if (it == last.end()) return nullptr;
    for (const BossLifeSeen& b : it->second) {
        if (b.address == address) return &b;
    }
    return nullptr;
}

void NoteBossRemoved(std::uint64_t address, BossLives& last) {
    for (auto& [name, bodies] : last) {
        for (BossLifeSeen& seen : bodies) {
            if (address != 0 && seen.address == address) seen.removed = true;
        }
    }
}

namespace {
// guest-stun-2: the words of a hit that decide a stun (plain bits, no address), for the log.
std::string HitWords(const std::optional<proto::HitRecord>& record) {
    if (!record) return "no hit record";
    char buf[96];
    std::snprintf(buf, sizeof buf, "types %x, strength %08x, part %x, direction %x", (*record)[CoopHitReplay::kRecTypes],
                  (*record)[CoopHitReplay::kRecStrength], (*record)[CoopHitReplay::kRecPart],
                  (*record)[CoopHitReplay::kRecDirection]);
    return buf;
}

// T1 (design-boss-twinrova-ganondorf-0144): a boss of several bodies dies only with its last body, bodies[0]
// (CoopBoss::Bodies: the fused Twinrova, made by the sisters' merge). Called once BossAlive said false: whether its
// earlier bodies were read here (on this walk, at life 0, or before) while that last body is not on the walk and was
// never read at life 0 (not made yet, or last read with life left): the boss is between two stages, alive.
bool BetweenStages(const std::vector<Seen>& walk, std::span<const std::string_view> bodies, const BossLives& last) {
    if (bodies.size() < 2) return false;
    const std::string_view final_body = bodies.front();
    for (const Seen& s : walk) {
        if (s.name == final_body) return false;  // there, at life 0: its death
    }
    if (const auto it = last.find(final_body); it != last.end() && !it->second.empty()) {
        return std::none_of(it->second.begin(), it->second.end(), [](const BossLifeSeen& b) { return b.life <= 0; });
    }
    const auto earlier = bodies.subspan(1);
    for (const Seen& s : walk) {
        if (std::find(earlier.begin(), earlier.end(), s.name) != earlier.end()) return true;
    }
    return std::any_of(earlier.begin(), earlier.end(), [&](std::string_view body) {
        const auto it = last.find(body);
        return it != last.end() && !it->second.empty();
    });
}

}  // namespace

std::optional<bool> BossAliveKept(const std::vector<Seen>& walk, std::span<const std::string_view> bodies,
                                  const BossLives& last) {
    const auto alive = BossAlive(walk, bodies);
    if (alive != false) return alive;
    if (BetweenStages(walk, bodies, last)) return true;  // T1: the sisters at 0, the fused Twinrova still to come
    for (const Seen& s : walk) {
        if (std::find(bodies.begin(), bodies.end(), s.name) != bodies.end()) return alive;  // there, at life 0
    }
    // None there: by the last reading of each body (no time: see the header).
    bool died = false;
    bool removed_alive = false;
    for (const std::string_view body : bodies) {
        const auto it = last.find(body);
        if (it == last.end()) continue;  // never read here
        for (const BossLifeSeen& seen : it->second) {  // (each body of that name)
            if (seen.life <= 0) {
                died = true;
            } else if (!seen.removed) {
                return true;  // away: alive
            } else {
                removed_alive = true;
            }
        }
    }
    if (died) return false;
    return removed_alive ? std::optional<bool>(true) : alive;
}

bool BossReadDead(const std::vector<Seen>& walk, std::span<const std::string_view> bodies, const BossLives& last) {
    if (BossAliveKept(walk, bodies, last) != false) {
        return false;
    }
    // T1: only the last body's life 0 is the death of a boss of several bodies (bodies[0]); its earlier bodies at 0
    // are a stage change (Twinrova's sisters merge).
    if (bodies.size() > 1) bodies = bodies.first(1);
    for (const Seen& s : walk) {
        if (std::find(bodies.begin(), bodies.end(), s.name) != bodies.end() && s.life && s.life->life <= 0) {
            return true;
        }
    }
    for (const std::string_view body : bodies) {
        const auto it = last.find(body);
        if (it != last.end() && std::any_of(it->second.begin(), it->second.end(),
                                            [](const BossLifeSeen& seen) { return seen.life <= 0; })) {
            return true;
        }
    }
    return false;
}

bool BossOnWalk(const std::vector<Seen>& walk, std::span<const std::string_view> bodies) {
    return std::any_of(walk.begin(), walk.end(), [&](const Seen& s) {
        return std::find(bodies.begin(), bodies.end(), s.name) != bodies.end();
    });
}

std::optional<bool> BossMade(const std::vector<Seen>& walk, std::span<const std::string_view> bodies,
                             const BossLives& last) {
    const auto alive = BossAliveKept(walk, bodies, last);
    return alive == true && !BossOnWalk(walk, bodies) ? std::optional<bool>(false) : alive;
}

std::optional<bool> BossMade(const std::vector<Seen>& walk, std::span<const std::string_view> appear,
                             std::span<const std::string_view> bodies, const BossLives& last) {
    const auto made = BossMade(walk, appear, last);
    if (made == false && appear.size() > 1 && !bodies.empty() && BossMade(walk, bodies.first(1), last) == true) {
        return true;  // merged: no sister is here any more, the fused Twinrova is
    }
    return made;
}

bool BossAway(const std::vector<Seen>& walk, std::span<const std::string_view> bodies, const BossLives& last) {
    if (BossOnWalk(walk, bodies) || BossAliveKept(walk, bodies, last) != true) return false;
    return std::any_of(bodies.begin(), bodies.end(), [&](std::string_view body) {
        const auto it = last.find(body);
        return it != last.end() && std::any_of(it->second.begin(), it->second.end(), [](const BossLifeSeen& b) {
            return b.life > 0 && !b.removed && !b.left;
        });
    });
}

bool BossLaterIsBoss(const std::vector<Seen>& walk, std::span<const std::string_view> first,
                     std::span<const std::string_view> later, const BossLives& last) {
    if (BossOnWalk(walk, later)) return true;
    if (BossOnWalk(walk, first)) return false;
    return std::any_of(later.begin(), later.end(), [&](std::string_view body) {
        const auto it = last.find(body);
        return it != last.end() && !it->second.empty();
    });
}

bool BossGone(const std::vector<Seen>& walk, std::span<const std::string_view> bodies, const BossLives& last) {
    for (const Seen& s : walk) {
        if (std::find(bodies.begin(), bodies.end(), s.name) != bodies.end()) return false;
    }
    return std::all_of(bodies.begin(), bodies.end(), [&](std::string_view body) {
        const auto it = last.find(body);
        return it == last.end() ||
               std::all_of(it->second.begin(), it->second.end(), [](const BossLifeSeen& b) { return b.removed; });
    });
}

std::optional<bool> BossOurs(const std::vector<Seen>& walk, std::span<const std::uint64_t> ours,
                             std::span<const std::string_view> bodies, std::uint64_t now_us,
                             std::map<std::string, BossOwnership, std::less<>>& last) {
    std::optional<bool> out;
    for (const Seen& s : walk) {
        if (std::find(bodies.begin(), bodies.end(), s.name) == bodies.end()) continue;
        const bool mine = std::find(ours.begin(), ours.end(), s.address) != ours.end();
        last[s.name] = BossOwnership{mine, now_us};
        out = out.value_or(false) || mine;
    }
    if (out) return out;
    for (const std::string_view body : bodies) {  // gone from the walk: the last reading, while fresh
        const auto it = last.find(body);
        if (it != last.end() && now_us >= it->second.at_us && now_us - it->second.at_us <= kBossOursKeepUs) {
            out = out.value_or(false) || it->second.ours;
        }
    }
    return out;
}

bool IsPreBattleAnimation(std::string_view name) {
    return coop::protocol::anim::IsPreBattle(name);
}

std::optional<bool> BossPreBattle(const std::vector<Seen>& seen, std::span<const std::string_view> bodies) {
    bool any = false;
    for (const Seen& s : seen) {
        if (std::find(bodies.begin(), bodies.end(), s.name) == bodies.end() || !s.animation) continue;
        if (IsPreBattleAnimation(s.animation->name)) return true;
        // Issue 150 (lane-2 NEXT2-51): an event's animation (Gohma's intro, 'C01-...' to 'C03-...') says nothing of
        // our game's fight. A copy plays it from the owner's intro while our game's own boss is still in its wait
        // before the fight: read as "left the pre-battle phase", our game was ready to own her for good (Readiness),
        // the server's chase rule gave her to us, and her own AI here never began the fight (no attack).
        if (coop::protocol::anim::IsEvent(s.animation->name)) continue;
        any = true;
    }
    if (!any) return std::nullopt;
    return false;
}

std::optional<bool> BossHurt(const std::vector<Seen>& seen, std::span<const std::string_view> bodies) {
    bool any = false;
    for (const Seen& s : seen) {
        if (std::find(bodies.begin(), bodies.end(), s.name) == bodies.end()) continue;
        if (!s.life || s.life->max <= 0) return std::nullopt;
        if (s.life->life < s.life->max) return true;
        any = true;
    }
    if (!any) return std::nullopt;
    return false;
}

bool IsScrubBrother(std::string_view name) { return name.starts_with("Enemy_Scrub_Deku_Brothers"); }

bool IsShared(std::string_view name) {
    if (IsOwnPuzzle(name)) return false;  // before the Npc_ rule: the pond owner is one
    // Gold Skulltulas Not shared (race mode, coop_gold_mode.h): each game keeps its own.
    if (CoopGoldMode::OwnSkulltulas() && name == "Enemy_Skulltula_Gold") return false;
    if (IsOwnFollower(name)) return false;  // before the Npc_ and Animal_ rules (row 214)
    // Enemy shots (Enemy_MoblinClub_ShockWave is named like an enemy)
    // stay with the spawn sync: the game whose enemy fired one sends it.
    if (CoopEnemyShots::IsEnemyShot(name)) return false;
    // G-Ba8 (boss-sync-child P3): a lasting beam is each game's own, made and aimed by that game's copy of its maker.
    // Shared (a boss part by its Enemy_DungeonBoss_ name, or a lone boss group without its part row), a copy game's
    // beam took the owner's place and verbs: it aimed at the owner's Link and hurt no one there.
    if (CoopEnemyShots::IsLastingBeam(name)) return false;
    if (name.starts_with("Npc_")) {
        // Each player's own: Navi (the fairy sync has her), the equipment
        // a player or NPC holds, and invisible helpers.
        return !name.starts_with("Npc_Navi") && !name.starts_with("Npc_Equipment") &&
               !name.starts_with("Npc_Invisible");
    }
    return name.starts_with("Enemy_") || name.starts_with("Animal_") ||
           CoopWorld::IsBreakable(name);
}

bool IsOwnPuzzle(std::string_view name) {
    // The Lost Woods stage scrubs (Enemy_Scrub_ForestStage, ScrubForestStage_ProcessOrderIndex) are an ordered
    // show: their manager reads our player's mask and stage, so each game runs its own.
    // Not the Scrub Brothers (hit 2, 3, 1) any more (design-deku-scrubs-231-0144): run by each game (issue 149),
    // each game's manager picked its own pop-ups, battle and ducks from its own Link, so the screens disagreed.
    // They are one shared group now (IsScrubBrother): one game's manager runs them, the others show its copies,
    // and every hit still reaches every manager (WORLD_HIT, coop_scrubs.h).
    // Issue 151. The fishing pond's owner (Npc_Hylia_Fishman_001_Child,
    // _Adult, Lake Hylia, in the Hyrule Field Banc) takes each player's fee,
    // hands over the rod and judges the catch in that game's own events, so
    // each game runs its own; shared, his talk animations came from the
    // other game. Only the prizes are shared (MiniGame_Fishing_GetHeartPiece
    // and _GetGoldScale, coop/host game_items). The fish are shared (IsFish,
    // fishing-2): the lure rules give each fish to the game whose lure it
    // goes for.
    // Player report #100 (GitHub #253). A Business Scrub
    // (Enemy_Scrub_Business, _Leaf, _Seed) is a shop: once beaten, its talk
    // event (Event/EventFlow/Enemy_Scrub_Business_Common) turns it to our
    // Link (EventScrubBusinessTurnAround), plays its 'Talk' animations and
    // makes the sale in that game's own event. Its one-time sale flags
    // (Lostwood_Enemy_Scrub_Business_DekuNutsPouch_01 ...) are shared by the
    // flag sync instead (coop_scrub_sale.h): bought once for everyone.
    // Shared as an enemy copy, the owner's animations and place were played
    // over a scrub our Link had beaten and was talking to (the fishman's and
    // Ruto's case). Each game runs its own; the items it sells stay shared.
    return name.starts_with("Enemy_Scrub_Business") || name.starts_with("Enemy_Scrub_ForestStage") ||
           name.starts_with("Npc_Hylia_Fishman");
}

bool IsOwnFollower(std::string_view name) {
    // Row 214 (the owner's 0.11.8 playtest, Ganon's Castle collapse). An actor whose own AI goes with the
    // local Link: it waits for it, runs ahead of it, comes to it or is carried by it. Each game's AI reads only
    // its own Link and its own story flags (the escape's EscapeFromCrumblingGanonCastle_* are per game), so a
    // copy that plays one owner's actor shows it going with that owner's Link, and an owner change (the
    // distance rule, an event claim) puts one game's escort, at its place and step, on another game whose own
    // AI is at another step: Zelda's owner went P4 -> P1 -> P2 -> P4 -> P2 in the escape and she was stuck
    // for nearly every player. Each game runs its own; what they do for the story (flags, items) is shared by
    // the flag and item syncs as before. From the game's own AI (romfs Pack/Actor, scan in docs/objects.md
    // "Followers"):
    // - Npc_Hylia_Zelda_Adult (and _Scalable): NpcHyliaZeldaAdult.AISchedulePatrolMove runs her rail and
    //   waits at its points for the player (ReachToPlayerWhenRailPointWait, ReachToPlayerDistance,
    //   IsPlayerGoesFirst). Placed in CrumblingGanonCastle (the escape), FinalBattleField and GanonStage.
    // Not Jabu-Jabu's child Ruto (Npc_Zora_Ruto_Child, player report #64, then row 304): each game's own, the
    //   one a Link carried existed only in that game, so on the other screens she was not in the carrier's hands
    //   (nor anywhere). She is shared again; her carry is the carry claim's (CoopSensorClaim::Carried,
    //   'Act_LiftRest'), which keeps an owner's 'Crouch' off the copy our Link carries (#64's drop) and hands
    //   her to the carrier.
    // - Animal_Dog_* (the Market's dogs, Richard in Market and Kakariko): Animal_Dog.brain.FollowPlayer.
    // - Animal_Epona_Adult (CoopRide::kHorse), Animal_Epona_Child, Animal_Horse, Animal_Horse_For_Ingo:
    //   HorseMoveToPlayer / QueryQuadrupedCalcFollowTargetPos (the horse comes to the Link that called it).
    //   Shared, one game's Epona was a copy, frozen or pulled back under its rider, or the other game drew two
    //   horses (its copy and the ride's stand-in); the ride sync (coop_ride.h) shows the other's horse.
    // - Npc_Hylia_Dampe_002 (Dampe's ghost, the Graveyard race): its own AI, outside any event, runs the race
    //   rail ahead of the player and paces by it (GetDampeRaceParam, DistWithPlayer, DistanceFromRailRatePos,
    //   HasPassFirstRailPoint). The race's prize flag stays shared.
    // - Npc_Hylia_Ingo_003_Adult (Ingo on his horse, Lon Lon Ranch): made only while our own race runs
    //   (LonLonRanch_PlayingGambleRace) and rides Animal_Horse_For_Ingo, each game's own above. Shared, with two
    //   players racing at once one race's Ingo was put over the other's (audit-minigames-coop-0152).
    // Not followers: the wagon and archery horses (no follow in their AI), Navi (never shared, Npc_Navi), the
    // shop clerks and Pierre (ToPlayerDistance only turns them to the Link that talks or calls), Kaepora (only
    // the event nodes every NPC has, Event*AISchedule*: his flights are events, which the event claim gives to
    // the player in them) and the living Dampe, Npc_Hylia_Dampe_001 (his digging tour's follow is event nodes
    // too, EventFollowToTargetActor; his rounds stay shared, issue 200).
    return name.starts_with("Npc_Hylia_Zelda_Adult") || name == "Npc_Hylia_Dampe_002" ||
           name.starts_with("Animal_Dog_") || name.starts_with("Animal_Epona_") || name == "Animal_Horse" ||
           name.starts_with("Animal_Horse_For_Ingo") || name == "Npc_Hylia_Ingo_003_Adult";
}

bool IsFish(std::string_view name) {
    return name.starts_with("Animal_Fish_");
}

bool IsGuard(std::string_view name) {
    return name.starts_with("Npc_Hylia_Soldier") || name.starts_with("Npc_Hylia_ImperialSoldier") ||
           name.starts_with("Npc_Gerudo_GEN_SecurityGuard") ||
           name.starts_with("Npc_Gerudo_FortressGuard");
}

bool IsGuardReaction(std::string_view name) {
    constexpr std::string_view kWords[] = {"Notice", "Discover", "Surprise", "Alert",
                                           "Found",  "Salute",   "Greeting", "Talk"};
    for (const std::string_view w : kWords) {
        if (name.find(w) != std::string_view::npos) return true;
    }
    return false;
}

bool IsRolled(std::string_view name) {
    // Enemy_Stalchild and Enemy_Stalchild_Big; not the picture book's
    // Enemy_Stalchild_Dictionary actors. Enemy_Poe (the graveyard's night
    // ghost) is no placement either (Graveyard_Child places only the
    // event Poe_Sharp and Poe_Flat): the game makes it near Link, so the
    // other games never had one (owner retest R6, 2026-11-14).
    return name == "Enemy_Stalchild" || name == "Enemy_Stalchild_Big" || name == "Enemy_Poe";
}

namespace {

// Parts by exact actor name (Pack/Actor in the game's romfs, 2026-11-09).
// The names a boss's own parts carry are sure; the summoned ones (eggs,
// larvae, a flock) are read from the names and checked in a fight.
struct PartRule {
    std::string_view member;
    GroupPart part;
};

constexpr bool IsBongoHandName(std::string_view name) {
    return name == "Enemy_DungeonBoss_BongoBongo_LeftHand" || name == "Enemy_DungeonBoss_BongoBongo_RightHand";
}

std::atomic<bool> g_bongo_hand_wraps{false};

const std::vector<PartRule>& PartRules() {
    constexpr float kAny = 0.0f;
    constexpr float kSummoned = 40.0f;  // what a boss calls up stays near it
    static const std::vector<PartRule> rules = [] {
        std::vector<PartRule> r;
        auto boss = [&r](std::string_view root, std::initializer_list<std::string_view> parts,
                         float reach) {
            for (std::string_view p : parts) r.push_back({p, GroupPart{{root}, reach, true, false}});
        };
        auto enemy = [&r](std::string_view root, std::initializer_list<std::string_view> parts,
                          float reach) {
            for (std::string_view p : parts) r.push_back({p, GroupPart{{root}, reach, false, false}});
        };
        // Bosses.
        boss("Enemy_DungeonBoss_Gohma",
             {"Enemy_DungeonBoss_Gohma_Egg", "Enemy_Gohma_Egg", "Enemy_Gohma_Larva"}, kSummoned);
        boss("Enemy_DungeonBoss_Dodongo",
             {"Enemy_DungeonBoss_Dodongo_Attention",
              "Enemy_DungeonBoss_Dodongo_Attention_RollingCenter",
              "Enemy_DungeonBoss_Dodongo_SpawnBabyDodongo"},
             kAny);
        boss("Enemy_DungeonBoss_Dodongo", {"Enemy_BabyDodongo"}, kSummoned);
        // Not her beam (G-Ba8, boss-sync-child P3): a lasting beam is no part (CoopEnemyShots::IsLastingBeam).
        boss("Enemy_DungeonBoss_Barinade",
             {"Enemy_DungeonBoss_Barinade_Arm", "Enemy_DungeonBoss_Barinade_Attention",
              "Enemy_DungeonBoss_Barinade_Jellyfish"},
             kAny);
        // His painting show (the rider in each painting, the real one and the imitation) is his fight: with its own
        // owner, a copy game's real and fake riders came from another game than the boss (row 114).
        boss("Enemy_DungeonBoss_PhantomGanon",
             {"Enemy_PhantomGanonHorse", "Enemy_GhostPicturePerformer_PhantomGanon",
              "Enemy_GhostPicturePerformer_PhantomGanonHorse", "Enemy_GhostPicturePerformer_PhantomGanonImitation",
              "Enemy_GhostPicturePerformer_PhantomGanonHorse_Imitation"},
             kAny);
        boss("Enemy_DungeonBoss_Morpha",
             {"Enemy_DungeonBoss_Morpha_Attention", "Enemy_DungeonBoss_Morpha_Attention_Spin"}, kAny);
        // design-boss-sync-adult1 Phase 4: each tentacle has a player of its own (SH5 own_owner, the server's
        // part_owner), not Morpha's owner: its target search, swarm draw and grab (PredationEatDamage, Ridable) are
        // real only in the game that runs it, so with every tentacle in Morpha's owner's game only that player was
        // ever grabbed. Morpha's copy in game i still sends tentacle i the owner's attack (carried keys, M1).
        // An older server ignores the bit: the tentacles follow Morpha's owner as before.
        r.push_back({"Enemy_DungeonBoss_Morpha_Tentacle", GroupPart{{"Enemy_DungeonBoss_Morpha"}, kAny, true, true}});
        // design-boss-part-targets P6b: each hand has a player of its own (SH5 own_owner, the server's part_owner, S1
        // rotation), not the body's owner: a hand's target search runs in the game that runs it, so with both hands in
        // the body's owner's game only that player was ever attacked. The body's owner still decides each hand's orders
        // (S4, coop_boss_orders.h: wraps 60/61, patch 0099) and takes their answers; the clap joins both hands in its
        // game (object_state::parts_join, 6a). An older server ignores the bit: the hands follow the body as before.
        // Only with both wraps (SetBongoHandWraps): without them PartOf gives the hands the body's owner (own_owner off).
        r.push_back({"Enemy_DungeonBoss_BongoBongo_LeftHand", GroupPart{{"Enemy_DungeonBoss_BongoBongo"}, kAny, true, true}});
        r.push_back({"Enemy_DungeonBoss_BongoBongo_RightHand", GroupPart{{"Enemy_DungeonBoss_BongoBongo"}, kAny, true, true}});
        boss("Enemy_DungeonBoss_Ganon",
             {"Enemy_DungeonBoss_Ganon_Attention", "Enemy_DungeonBoss_Ganon_Crystal",
              "Enemy_DungeonBoss_Ganon_LegAttention", "Enemy_DungeonBoss_Ganon_SecondHalfBattle"},
             kAny);
        // Twinrova: the two witches are parts of the battle manager when it is loaded, else of Twinrova. Issue
        // #150 (design-boss-part-targets phase 4): each sister has a player of her own (own_owner, the server's
        // pick_part_owner: 2 players one each, 3-4 by her root's turn_rule), so each sister's own target search and
        // shots run in her own player's game; with both on the manager's owner only that player was ever shot at.
        // The battle state still comes from the manager's owner's game (S4: CoopObjects::OrdersRoot finds the
        // manager for an own_owner part), and the manager keeps row 222's rule (orders_root). The fused Twinrova
        // stays a plain part of the manager (below). An older server ignores the bit: both follow the manager's owner.
        for (std::string_view w : {"Enemy_DungeonBoss_Kotake", "Enemy_DungeonBoss_Koume"}) {
            r.push_back({w, GroupPart{{"Enemy_KotakeKoumeBattleManager",
                                       "Enemy_DungeonBoss_Twinrova"},
                                      kAny, true, true}});
        }
        boss("Enemy_KotakeKoumeBattleManager", {"Enemy_DungeonBoss_Twinrova"}, kAny);
        // Mini-bosses.
        boss("Enemy_MiddleBoss_BigOcto", {"Enemy_MiddleBoss_BigOcto_Attention"}, kAny);
        boss("Enemy_MiddleBoss_BigOcto", {"Enemy_Shabom_BigOctoChild"}, kSummoned);
        boss("Enemy_MiddleBoss_DarkLink", {"Enemy_MiddleBoss_DarkLink_EffectLocater"}, kAny);
        boss("Enemy_MiddleBoss_FlareDancer", {"Enemy_MiddleBoss_FlareDancer_FireBody"}, kAny);
        boss("Enemy_MiddleBoss_Poe_Meg", {"Enemy_MiddleBoss_Poe_Meg_Dummy"}, kAny);
        // Row 232: Dead Hand's hands are no part of him. They are placed enemies of their own (their own AI, BSA and
        // perception: DeadHand_Hand.action.basicattack grabs the target it perceives, its own game's Link), so as
        // his parts they followed his owner and only that player was ever grabbed. Each now goes to its nearest
        // player like any enemy; its grab tells its own game's Dead Hand (OneShotDeadHandHandSendMessage
        // MessageAppear), who rises for it in his owner's game (his turns pass him between the players). Dead
        // Hand stays a boss by name (IsBossOrPart).
        // Enemies with a part or a brood. Several of one kind may share a
        // room: a part follows the nearest.
        enemy("Enemy_Dodongo", {"Enemy_Dodongo_Attention"}, 10.0f);
        enemy("Enemy_Tailpasaran", {"Enemy_Tailpasaran_Attention"}, 10.0f);
        enemy("Enemy_Anubis", {"Enemy_Anubis_MagicField"}, 20.0f);
        enemy("Enemy_FlockGuayManager", {"Enemy_Guay_Flock"}, 60.0f);
        r.push_back({"Enemy_Peahat_Larva",
                     GroupPart{{"Enemy_Peahat_AircraftCarrier", "Enemy_Peahat"}, 30.0f, false, false}});
        // Row 172: a brood from the enemy's own ActorHolder (Pack/Actor ActorHolderParam, every Enemy_ pack read
        // 2026-11-20). The Floormaster's Littles split from it and grow it back (SplitsAtZero), so one owner runs
        // the whole brood and a hand-over moves it together; the Lens of Truth Floormaster holds both kinds. The
        // Big Leever calls up its Leevers (MaxActors 5). The Bari's Biri come at its real death (each game's own
        // Bari dies by the shared kill and makes its own, matched by order): no root left to follow.
        r.push_back({"Enemy_Floormaster_Little",
                     GroupPart{{"Enemy_Floormaster", "Enemy_Floormaster_Truth"}, 30.0f, false, false}});
        enemy("Enemy_Floormaster_Truth", {"Enemy_Floormaster_Little_Truth"}, 30.0f);
        enemy("Enemy_Leever_Big", {"Enemy_Leever"}, 30.0f);
        return r;
    }();
    return rules;
}

}  // namespace

const GroupPart* PartOf(std::string_view name) {
    for (const PartRule& rule : PartRules()) {
        if (rule.member != name) continue;
        if (IsBongoHandName(name) && !BongoHandWraps()) {
            // design-boss-part-targets P6b: the runtime lacks wraps 60/61, so the hands' rule without own_owner.
            static const GroupPart unwrapped{rule.part.roots, rule.part.reach, rule.part.boss, false};
            return &unwrapped;
        }
        return &rule.part;
    }
    return nullptr;
}

void SetBongoHandWraps(bool both_wrapped) {
    g_bongo_hand_wraps.store(both_wrapped, std::memory_order_relaxed);
}

bool BongoHandWraps() {
    return g_bongo_hand_wraps.load(std::memory_order_relaxed);
}

std::optional<std::int32_t> RaisedMaxLife(std::int32_t link_max, std::int32_t flag) {
    if (link_max <= 0 || flag <= link_max || flag > kMostLifeQuarters) return std::nullopt;
    return flag;
}

WalkMaxLife WalkMaxLifeOf(std::optional<std::int32_t> flag, std::optional<std::int32_t> group, bool lowered_hold,
                          bool run_local) {
    WalkMaxLife out;
    out.max = flag;
    if (!flag || lowered_hold || !group || *group <= *flag) return out;
    if (run_local) {
        out.held_story = group;  // a story value: never into a run's Link
    } else {
        out.max = group;
    }
    return out;
}

std::optional<LoweredLife> LoweredMaxLife(std::int32_t link_max, std::int32_t link_life,
                                          std::optional<std::int32_t> lower_to) {
    if (!lower_to || link_max <= 0 || *lower_to < 4 || *lower_to >= link_max || *lower_to > kMostLifeQuarters) {
        return std::nullopt;
    }
    LoweredLife out{*lower_to, std::nullopt};
    if (link_life > *lower_to) {
        out.life = *lower_to;
    }
    return out;
}

bool NativeOnlyName(std::string_view name) {
    return name.empty() || name == "?" || name.starts_with("Enemy_") || IsBossOrPart(name);
}

LifeRouted RouteLife(const LifeAsk& a) {
    if (a.heal) {
        // Only through the game's own Life step (a negative sum, written there as life by the hook before the step
        // reads it: CoopActorEvents::HealInStep), never a write from here; nothing to do when not lower.
        if (a.step_seen && a.has_component && a.old >= 0 && a.life > a.old) {
            return {LifeRoute::step, a.old - a.life};  // (a stale give was taken back: the whole raise again)
        }
        return {LifeRoute::lost, 0};
    }
    if (a.stun) {
        // design-enemy-sync phase 4 (step 3): a stun (no life) is a whole hit for the game's own damage step, or
        // nothing (a life change it is not).
        return a.replay_on && !a.direct && a.has_player ? LifeRouted{LifeRoute::replay, 0} : LifeRouted{};
    }
    // fix-copy-asleep-hit-doubled-0144: while a change kept for its Life step waits (its steps do not run), a hurt is
    // no new replay either: each owner sample re-asked the same fall as a new record (30 of them for one hit).
    const bool to_step = (a.out_of_reach || (a.kept && a.native)) && a.step_seen && a.has_component &&
                         a.old >= 0;  // (else replayed: none lost)
    if (a.hurt > 0 && a.replay_on && !a.direct && a.has_player && !to_step) {
        return {LifeRoute::replay, a.hurt};
    }
    // Row 178: a boss in a move its own game takes no hit in (Phantom Ganon riding inside his painting) gets
    // another player's hit as life only, through its Life step: no damage reaction there (the game's own hit
    // could not land), so its phase change waits for a hit it can take, as in a one-player game.
    const bool steppable = a.step_seen && a.has_component && a.old >= 0 && (a.hurt > 0 || a.life < a.old);
    if (steppable) {
        if (a.native && a.kept && a.hurt > 0) {
            // fix-copy-asleep-hit-doubled-0144: the kept change was taken back (stale) and the hurt is our read life
            // down to the owner's, so the kept fall is already in it: the fall to the owner's life, merged once.
            // Tied like the hurt's end (an earlier replay of ours may still wait: dropped if it lands first).
            return {LifeRoute::step, std::max(a.hurt, a.old - a.life), !a.replay_seen};
        }
        if (a.native && a.hurt <= 0 && !a.replay_seen) {
            // enemy-late-kill: our replay is not taken yet (a damage step may refuse it and never move its hit
            // id: a Deku Baba's copy did, to the owner's death). The fall goes to the Life step now, tied to the
            // replay: dropped there if the replay lands first, the replay withdrawn if the fall is taken.
            return {LifeRoute::step, a.old - a.life, true};
        }
        if (a.native) {
            // A stale give is merged: a fall to a life already holds it, a hurt adds it (but for what it gives again).
            return {LifeRoute::step, a.hurt > 0 ? a.hurt + std::max(0, a.stale - a.again) : a.old - a.life};
        }
        if (a.stale == 0) {
            return {LifeRoute::step, a.hurt > 0 ? a.hurt : a.old - a.life};
        }
    }
    return {a.native ? LifeRoute::lost : LifeRoute::write, 0};
}

GivenFate StaleGivenFate(const GivenAsk& a) {
    if (!a.due) {
        return GivenFate::wait;
    }
    // A kept give can outlive its actor (A's remove while B's copy sleeps): its address is then freed, and a write
    // there would land in another actor's memory (reviewer-12). Off the walk it is gone, before any write.
    if (!a.on_walk || !a.same_component) {
        return GivenFate::gone;
    }
    if (a.pending == 0) {
        return GivenFate::taken;
    }
    // An enemy's life is never written, and taking the change back lost it for good: the copy kept its full life
    // while its owner's had fallen (lane NEXT5b). Its own Life step takes it when the enemy wakes, with the same
    // tie to the replay (dropped if the replay lands first, the replay withdrawn if the fall is taken).
    return a.native ? GivenFate::keep : GivenFate::write;
}

TestHitStep TestHitFate(const TestHitEntry& e, bool here, std::int32_t pending, std::uint64_t now_us) {
    if (!here) {
        return {true, TestHitSay::none};  // (removed, another actor there, another component: nothing to say)
    }
    if (pending == 0) {
        return {true, TestHitSay::taken};
    }
    if (!e.said && now_us >= e.given_us + TestHitWatch::kWaitUs) {
        return {false, TestHitSay::not_run};
    }
    return {};
}

void TestHitWatch::Given(std::uint64_t component, std::uint64_t address, const std::array<std::uint64_t, 3>& stamp,
                         std::uint64_t now_us, std::int32_t pending, bool kill) {
    for (TestHitEntry& e : entries_) {
        if (e.component == component) {
            if (e.address == address && e.stamp == stamp) {
                e.amount = pending;  // (summed into the one that waits: its first give's time and line kept)
                e.kill = e.kill || kill;
                return;
            }
            e = {component, address, stamp, now_us, pending, kill, false};  // (another actor's: starts afresh)
            return;
        }
    }
    entries_.push_back({component, address, stamp, now_us, pending, kill, false});
}

void TestHitWatch::Forget(std::uint64_t component) {
    std::erase_if(entries_, [&](const TestHitEntry& e) { return e.component == component; });
}

// The loop learned for an AS slot (0: none yet).
static float SlotLoop(const std::vector<std::pair<std::uint8_t, CoopNpcAnim::Loop>>& loops, std::uint8_t slot) {
    const auto it = std::find_if(loops.begin(), loops.end(), [slot](const auto& l) { return l.first == slot; });
    return it == loops.end() ? 0.0f : it->second.Length();
}

static bool BossPlaysByFrame() {
    // design-boss-copy-smooth-0151 P1 fallback for one release: LICHII_COOP_BOSS_PLAY_FRAME=0 is the old +0xe8 path.
    static const bool on = [] {
        const char* v = std::getenv("LICHII_COOP_BOSS_PLAY_FRAME");
        return v == nullptr || std::string_view(v) != "0";
    }();
    return on;
}

static bool BossStillSamples() {
    // design-boss-copies-0152 P1: LICHII_COOP_BOSS_STILL_SAMPLES=0 sends a resting boss once a second, as before.
    static const bool on = [] {
        const char* v = std::getenv("LICHII_COOP_BOSS_STILL_SAMPLES");
        return v == nullptr || std::string_view(v) != "0";
    }();
    return on;
}

bool PlaysByFrame(std::string_view name) {
    // Row 386: shared animals too (a Cucco, the pond's fish). By slot +0xe8 a copy's 'Lifted' started 8 to 15
    // frames in (owner rc4 game-out-A: 'plays 'Lifted' at frame 8.4 .. 15.2'), as enemies' did before enemy-anim-b.
    // design-boss-copy-smooth-0151 P1: bosses, their parts and mini-bosses too (IsBossOrPart), every slot. On +0xe8
    // (not the playing frame) their copies were seeked on every sample (host Barinade copy: 603 frame sets in one
    // summary; the guest's King Dodongo replayed at frames 3-7 each move): a pose sliding along or snapping back to
    // its start ("gliding and spazzing out"), and the AS events that open their weak points never reached.
    if (IsBossOrPart(name)) {
        return BossPlaysByFrame();
    }
    return name.starts_with("Npc_") || name.starts_with("Animal_") || name.starts_with("Enemy_");
}

bool OwnerPlayedAgain(std::pair<std::uint8_t, std::int32_t>& seen, const PlayWish& p,
                      std::optional<float> slot_started) {
    if (p.play_count < 0) {
        return false;
    }
    const bool moved = seen.first == p.owner && seen.second >= 0 && seen.second != p.play_count;
    seen = {p.owner, p.play_count};
    return moved && !(slot_started && *slot_started <= kFreshPlayFrames);
}

float WishFrame(const PlayWish& p, std::int64_t since_us) {
    return p.play_frame ? CoopNpcAnim::Wrapped(FrameAfter(p.frame, p.run < 0.0f ? p.rate : p.run, since_us), p.loop)
                        : FrameAfter(p.frame, p.rate, since_us);
}

float FrameSlack(const PlayWish& p) {
    return p.by_bones ? CoopBossBones::kFrameSlack : CoopNpcAnim::kFrameSlack;
}

CopyFrameCheck CheckCopyFrame(const PlayWish& p, std::uint64_t key, float frame, std::optional<float> copy_frame,
                              std::uint64_t now_ms, CoopNpcAnim::Resync& resync) {
    CopyFrameCheck out;
    if (!p.play_frame) {
        // Chests and doors (one-shot wishes): set whenever more than the slack off, as before.
        if (copy_frame && std::fabs(*copy_frame - frame) <= FrameSlack(p)) {
            return out;
        }
        out.set = frame;
        return out;
    }
    // Row 413: put only where it is a place in the animation; else its own playback runs.
    const std::optional<float> to_set = CoopNpcAnim::FrameToSet(frame, p.loop);
    if (!to_set) {
        return out;
    }
    // design-boss-copies-0152 P3: the slot's timer plus what our last set moved its animation by (a set leaves the timer).
    const float run = p.run < 0.0f ? p.rate : p.run;
    out.gap = copy_frame ? CoopNpcAnim::CopyGap(resync.Place(key, p.name, *copy_frame, now_ms, run), *to_set, p.loop)
                         : std::numeric_limits<float>::infinity();
    // jitter-b: at most once a second per copy and slot, and not again while sets do not take.
    const auto verdict = resync.Check(key, p.name, out.gap, now_ms, FrameSlack(p));
    out.gave_up = verdict == CoopNpcAnim::Resync::Verdict::give_up;
    if (verdict == CoopNpcAnim::Resync::Verdict::set) {
        out.set = to_set;
        if (copy_frame) {
            resync.NoteSet(key, *to_set, *copy_frame, now_ms, run);
        }
    }
    return out;
}

// Row 392 (review): a copy is shown up to ShowDelay::kMaxUs (+ its owner's copy extra, coop_copy_delay.h) late; the samples kept (sent at most every
// kSampleEveryUs) must reach back past that, with room for a few sent early and a late one, or the copy sits on
// its oldest sample and steps at the sample rate on a slow link.
static_assert((Sync::kKeepSamples - 1) * Sync::kBossFastestSampleUs >=
                  coop::presence::ShowDelay::kMaxUs + CoopCopyDelay::kMaxExtraUs + Sync::kExtrapolateUs +
                      Sync::kBossFastestSampleUs,
              "kKeepSamples must cover the longest show delay");

bool FollowedEachFrame(std::string_view name) {
    // Row 392 (owner rc4: "things in the game are pretty jittery on other screens"): animals too (cuccos, cows,
    // dogs), not only townspeople and enemies. They were written where the present worked them out, on a later
    // game frame a different time apart each frame: the uneven steps jitter-b and issue 239 fixed for Npc_/Enemy_
    // only. (Pots, crates and rocks are placed by coop_world, not here: WorldSync::Poses gives them their velocity
    // and CoopObjects::Place follows every world-placed copy.)
    if (name.find("_Dictionary") != std::string_view::npos) {
        return false;  // the picture book's
    }
    return name.starts_with("Npc_") || name.starts_with("Enemy_") || name.starts_with("Animal_");
}

bool OnBrainPath(std::string_view name) {
    return name.starts_with("Enemy_") && name.find("_Dictionary") == std::string_view::npos && !IsBossOrPart(name) &&
           !IsOwnPuzzle(name) && !CoopEnemyShots::IsEnemyShot(name);
}

// design-enemy-status-looks P1: a status to send at once: begun, ended, another kind, or a refresh (left_ms grew by
// more than 100 ms). As CoopStatus::StatusChanged (coop_status.h, unit tested there), kept here so this file stays
// free of the game-side headers.
static bool StatusChanged(const std::optional<proto::StatusLook>& now, const std::optional<proto::StatusLook>& sent) {
    if (now.has_value() != sent.has_value()) return true;
    if (!now) return false;
    if (now->kind != sent->kind) return true;
    if (now->left_ms == proto::kStatusNoTimer || sent->left_ms == proto::kStatusNoTimer) {
        return now->left_ms != sent->left_ms;
    }
    return now->left_ms > sent->left_ms + 100;
}

// Row 344: a look to send at once: one begun or ended, or a value 0.05 or more from the one sent (a stun's fade
// goes out in steps; the samples sent anyway carry the rest).
static bool LookChanged(const std::optional<proto::ObjectLook>& now, const std::optional<proto::ObjectLook>& sent) {
    if (now.has_value() != sent.has_value()) return true;
    if (!now) return false;
    // Row 349: the hurt look too (the red hit flash lasts a few frames: its start and end go at once).
    const auto moved = [](float a, float b) { return std::fabs(a - b) >= 0.05f; };
    for (std::size_t i = 0; i < now->hurt.size(); ++i) {
        if (moved(now->hurt[i], sent->hurt[i])) return true;
    }
    return moved(now->stun, sent->stun) || moved(now->stun_shown, sent->stun_shown) ||
           moved(now->damage, sent->damage) || moved(now->damage_shown, sent->damage_shown);
}

std::uint8_t AttackBits(std::optional<bool> attacking) {
    if (!attacking) {
        return 0;
    }
    return static_cast<std::uint8_t>(proto::object_state::attack_read |
                                     (*attacking ? proto::object_state::attacking : 0));
}

std::vector<std::string_view> RallyMakers(const std::vector<std::string>& actor_names) {
    std::vector<std::string_view> makers;
    for (const std::string& name : actor_names) {
        if (CoopEnemyShots::IsRallyBall(name)) {
            for (const std::string_view m : CoopEnemyShots::MakersOf(name)) {
                if (std::find(makers.begin(), makers.end(), m) == makers.end()) {
                    makers.push_back(m);
                }
            }
        }
    }
    return makers;
}

std::optional<bool> AttackWithRally(const Seen& s, const std::vector<std::string_view>& rally_makers) {
    if (!s.attacking || *s.attacking) {
        return s.attacking;
    }
    for (const std::string_view m : rally_makers) {
        if (CoopEnemyBase::Of(s.name).starts_with(m)) {
            return true;
        }
    }
    return false;
}

std::string_view PackFamily(std::string_view name) {
    // Pair/pack survey (2026-11-21): these fight together by messages each one's AI writes into its ally's
    // blackboard (Lizalfos/Dinolfos: SetBattlingAllyFromReferenceLink, IsRequestingCoop, IsReceivedCoop*Message;
    // Wolfos: AllAlliesDisableMelee, tag WolfosAlly, IsDisableMeleeBattle). A copy's held brain sends none, so
    // with two owners each game runs half a pair with no partner. One family near together is one group: one
    // owner, the whole pack's teamwork in one game (no boss bit: plain enemies, no turns).
    if (name.find("_Dictionary") != std::string_view::npos || name.find("_Haribote") != std::string_view::npos) {
        return {};
    }
    name = CoopEnemyBase::Of(name);
    if (name.starts_with("Enemy_Lizalfos") || name.starts_with("Enemy_Dinolfos")) return "lizalfos";
    // lizalfos-sync-0131 (Arc, Dodongo's Cavern): the mid-boss pair runs the same pair AI (its actor pack loads
    // Enemy_Lizalfos.brain.root and Lizalfos.action.CoopSwitch: reports/enemy-forms-342-ai.txt:1298-1310, 2512): one
    // fights, the other waits at its safe place (ReturnToSafePosition) until its partner's coop message calls it in.
    // As two bosses of their own they had an owner each, and boss turns moved each one alone, so the pair was split
    // between games: the waiting one's owner never got its partner's call (a copy's held brain sends none) and it
    // stayed out of reach for good, while the other game killed its half. One family of its own (bosses, not mixed
    // with a plain pack): one owner for the pair, turns move both (MiddleBossPair).
    if (name.starts_with("Enemy_MiddleBoss_Lizalfos")) return "middleboss_lizalfos";
    if (name.starts_with("Enemy_Stalfos")) return "stalfos";
    if (name.starts_with("Enemy_Wolfos")) return "wolfos";
    // fix-ironknuckle-sit-0144 (Inside Ganon's Castle room 24, and the IronKnuckleBlackStage hall): the Black and White
    // knuckle sit on their thrones linked to each other by a Reference link (Banc InsideGanonCastle_Static), and the
    // seated one's Sit module (Enemy_IronKnuckle.action.Sit: QueryActorGetReferenceLinkDstActor -> QueryLifeGetLifeByActor
    // -> SelectorMathLessOrEqualS32) stands it up from its partner's life in ITS OWN game. With an owner each (turns,
    // fewer-fighting-enemies pick, chases) the partner died in one game while the seated one's owner was another: there
    // its partner's life never fell (a copy, asleep or far), so it stayed seated for good, and every copy followed its
    // owner's Sit (verb 189). One family: one owner for the pair, the partner's death and the stand-up in one game.
    // (Spirit Temple's Silver knuckles sit alone, no Reference: a lone one sends nothing. Nabooru's is a mid-boss.)
    if (name.starts_with("Enemy_IronKnuckle_")) return "ironknuckle";
    // design-deku-scrubs-231-0144: the three Scrub Brothers (about 5 m apart, one manager): one owner for all three.
    if (IsScrubBrother(name)) return "scrub_brothers";
    return {};
}

bool SeatedTakesNoHit(std::string_view name, std::string_view animation) {
    // Only the Reference-linked throne pair (Black, White): it stands up from its partner's life, never from a hit.
    // A lone Silver (Spirit Temple) or another knuckle keeps the plain N4 rule: the hand-over to its hitter as before.
    if (PackFamily(name) != "ironknuckle" || !(name.starts_with("Enemy_IronKnuckle_Black") ||
                                               name.starts_with("Enemy_IronKnuckle_White"))) {
        return false;
    }
    const std::string_view base = AnimationBase(animation);
    return base == "Sit" || base == "StandUp";
}

std::string_view ThroneColour(std::string_view name) {
    if (PackFamily(name) != "ironknuckle") {
        return "";
    }
    if (name.starts_with("Enemy_IronKnuckle_Black")) return "Black";
    if (name.starts_with("Enemy_IronKnuckle_White")) return "White";
    return "";  // (a lone Silver: no partner)
}

std::string_view ThronePartnerColour(std::string_view name) {
    const std::string_view c = ThroneColour(name);
    return c == "Black" ? "White" : c == "White" ? "Black" : "";
}

void Sync::NoteThrones() {
    // design-boss-softlocks-0144 P3: the seated knuckle's own Sit stands it up from its partner's actor, found and
    // remembered at its start (Enemy_IronKnuckle.action.Sit: OneShotSetMemoryActor); a Sit started again after the
    // partner's body is gone (an owner change, a pause, a join) has none and waits for good. The death is kept here
    // by colour for the scene visit, from every death signal this Sync has; a knuckle that left alive (an unload, an
    // away) is none.
    for (const auto& [address, o] : objects_) {
        const std::string_view c = ThroneColour(o.name);
        if (c.empty() || throne_dead_.contains(c)) {
            continue;
        }
        if (o.dead_at != 0 || o.dead_said || o.dead_now || o.owner_life_zero || o.walk_zero_at != 0 ||
            (o.animation && IsDeathAnimation(o.animation->name))) {
            throne_dead_.emplace(c);
            notes_.emplace_back(o.name + ": throne knuckle dead in this visit (its partner stands up from it)");
        }
    }
}

std::optional<Sync::ThronePartner> Sync::ThronePartnerDead(std::uint64_t address) const {
    const auto it = objects_.find(address);
    if (it == objects_.end() || !player_) {
        return std::nullopt;
    }
    const Object& o = it->second;
    const std::string_view partner = ThronePartnerColour(o.name);
    if (partner.empty() || !throne_dead_.contains(partner) || throne_dead_.contains(ThroneColour(o.name))) {
        return std::nullopt;
    }
    float d2 = 0.0f;
    for (std::size_t i = 0; i < 3; ++i) {
        const float d = o.position[i] - (*player_)[i];
        d2 += d * d;
    }
    if (!(d2 <= kThroneLinkM * kThroneLinkM)) {
        return std::nullopt;  // (our Link elsewhere: its own Sit sees no Link either)
    }
    ThronePartner p;
    for (const auto& [other_address, other] : objects_) {
        if (ThroneColour(other.name) == partner) {
            p.found = true;
            p.life = other.life;
            break;
        }
    }
    return p;
}

bool KeepsTarget(std::string_view name) {
    // Enemy survey: Anubis mirrors its target's moves; passed between players every attack, nobody can line it up.
    // No attack read is sent, so the server never turns it: it stays with whoever moves it (the near rule).
    return CoopEnemyBase::Of(name).starts_with("Enemy_Anubis");
}

bool RidesThePaintings(std::string_view name, std::string_view animation) {
    return name == "Enemy_DungeonBoss_PhantomGanon" &&
           (animation == "Appear" || animation == "Run" || animation.starts_with("RideJumpAttack"));
}

bool IsBossOrPart(std::string_view name) {
    if (name.find("_Dictionary") != std::string_view::npos) return false;
    if (const std::string_view base = CoopEnemyBase::Of(name); base != name) {
        // A custom copy of a boss is a boss as its base is. One of a boss's PART (a hand, an egg) is placed on its own,
        // with no boss to follow: a plain enemy, as PartOf (by the actor's own name) has it.
        return IsBossOrPart(base) && !IsBossPart(base);
    }
    if (name.starts_with("Enemy_DungeonBoss_") || name.starts_with("Enemy_MiddleBoss_")) {
        return true;
    }
    if (name == "Enemy_DeadHand") return true;  // (row 232: his hands are plain enemies, no part rule names him)
    for (const PartRule& rule : PartRules()) {
        if (rule.part.boss && rule.part.roots.front() == name) return true;
    }
    return false;
}

bool TurnsAsEnemy(std::string_view name) {
    name = CoopEnemyBase::Of(name);
    // Every variant the game has (romfs Pack/Actor, 2026-11-24; not the _Dictionary display models, the _Haribote
    // decoys or the club's shock wave). There is no plain "Enemy_IronKnuckle": each one is Black, White or Silver.
    static constexpr std::string_view kKinds[] = {
        "Enemy_Moblin",          "Enemy_Moblin_Club",        "Enemy_Lizalfos",          "Enemy_Dinolfos",
        "Enemy_Stalfos",         "Enemy_Stalfos_Weak",       "Enemy_Stalfos_ForChild",  "Enemy_Stalfos_AlwaysRespawn",
        "Enemy_LikeLike",        "Enemy_IronKnuckle_Black",  "Enemy_IronKnuckle_White", "Enemy_IronKnuckle_Silver",
    };
    return !IsBossOrPart(name) && std::find(std::begin(kKinds), std::end(kKinds), name) != std::end(kKinds);
}

namespace {
bool IsGroupRoot(std::string_view name) {
    for (const PartRule& rule : PartRules()) {
        if (std::find(rule.part.roots.begin(), rule.part.roots.end(), name) != rule.part.roots.end()) return true;
    }
    return false;
}
}  // namespace

bool IsBossPart(std::string_view name) {
    const GroupPart* part = PartOf(name);
    return part != nullptr && part->boss && !IsGroupRoot(name);
}

bool IsBoss(std::string_view name) {
    return IsBossOrPart(name) && !IsBossPart(name);
}

std::optional<std::size_t> BossPartRoot(std::string_view part, const proto::Vec3& at,
                                        const std::vector<std::string_view>& names,
                                        const std::vector<proto::Vec3>& places) {
    if (!IsBossPart(part)) return std::nullopt;
    return PartOwnerRoot(*PartOf(part), at, names, places);
}

namespace {
// The root a part of rule `rule` follows in a walk (BossPartRoot's and OrdersRoot's walk).
std::optional<std::size_t> RootInWalk(const GroupPart& part, const proto::Vec3& at,
                                      const std::vector<std::string_view>& names,
                                      const std::vector<proto::Vec3>& places) {
    if (names.size() != places.size()) return std::nullopt;
    const GroupPart* rule = &part;
    for (const std::string_view root : rule->roots) {
        std::optional<std::size_t> best;
        float best_d2 = 0.0f;
        for (std::size_t i = 0; i < names.size(); ++i) {
            if (CoopEnemyBase::Of(names[i]) != root) continue;
            float d2 = 0.0f;
            for (std::size_t k = 0; k < 3; ++k) {
                const float d = places[i][k] - at[k];
                d2 += d * d;
            }
            if (!std::isfinite(d2) || (rule->reach > 0.0f && d2 > rule->reach * rule->reach)) continue;
            if (!best || d2 < best_d2) {
                best = i;
                best_d2 = d2;
            }
        }
        if (best) return best;
    }
    return std::nullopt;
}
}  // namespace

std::optional<std::size_t> PartOwnerRoot(const GroupPart& part, const proto::Vec3& at,
                                         const std::vector<std::string_view>& names,
                                         const std::vector<proto::Vec3>& places) {
    // SH5: an own_owner part's owner is its own (the server's part_owner), never its root's.
    if (part.own_owner) return std::nullopt;
    return RootInWalk(part, at, names, places);
}

std::optional<std::size_t> OrdersRoot(std::string_view part, const proto::Vec3& at,
                                      const std::vector<std::string_view>& names,
                                      const std::vector<proto::Vec3>& places) {
    if (!IsBossPart(part)) return std::nullopt;
    return RootInWalk(*PartOf(part), at, names, places);  // (own_owner too: S4)
}

std::optional<std::uint8_t> OrdersPartIndex(std::string_view root, std::string_view part) {
    root = CoopEnemyBase::Of(root);
    std::vector<std::string_view> names;
    for (const PartRule& rule : PartRules()) {
        if (std::find(rule.part.roots.begin(), rule.part.roots.end(), root) == rule.part.roots.end()) continue;
        if (std::find(names.begin(), names.end(), rule.member) == names.end()) names.push_back(rule.member);
    }
    const auto it = std::find(names.begin(), names.end(), part);
    if (it == names.end() || it - names.begin() > 255) return std::nullopt;
    return static_cast<std::uint8_t>(it - names.begin());
}

std::uint64_t PartOrdersKey(const proto::BossPartOrders& orders) {
    std::uint64_t key = orders.parts.size();
    for (const proto::BossPartOrder& p : orders.parts) {
        key = key * 1000003u + (std::uint64_t{p.to} << 32) + p.orders.seq;
    }
    return key;
}

std::vector<proto::ObjectGroupEntry> GroupsOf(
    const std::vector<GroupInput>& walk,
    const std::map<proto::ObjectId, proto::ObjectId>& linked) {
    const auto dist2 = [](const GroupInput& a, const GroupInput& b) {
        float d2 = 0.0f;
        for (std::size_t i = 0; i < 3; ++i) {
            const float d = a.position[i] - b.position[i];
            d2 += d * d;
        }
        return d2;
    };
    std::vector<proto::ObjectGroupEntry> out;
    for (const GroupInput& m : walk) {
        const GroupPart* part = PartOf(m.name);
        if (part == nullptr) {
            if (const std::string_view family = PackFamily(m.name); !family.empty()) {
                // A pack (PackFamily): the root is the lowest id of its family within kPackReach (every game picks
                // the same); a root linked before stays out to kGroupKeep times the reach.
                // A mid-boss pair (MiddleBossPair) is one fight in one arena: every one of its family in the walk,
                // at any distance (its waiting half stands at its safe place, away from the fight).
                const bool boss_pair = MiddleBossPair(family);
                // (custom ones are placed anywhere, not in one arena: a pair within the pack's reach)
                const bool any_reach = boss_pair && !CoopEnemyBase::Known(m.name);
                const GroupInput* root = nullptr;
                if (const auto was = linked.find(m.id); was != linked.end()) {
                    for (const GroupInput& r : walk) {
                        if (r.id != was->second) continue;
                        const float keep = kPackReach * kGroupKeep;
                        const float d2 = dist2(r, m);
                        if (PackFamily(r.name) == family && !(m.id < r.id) && std::isfinite(d2) &&
                            (any_reach || d2 <= keep * keep)) {
                            root = &r;
                        }
                        break;
                    }
                }
                if (root == nullptr) {
                    root = &m;
                    for (const GroupInput& r : walk) {
                        if (!(r.id < root->id) || PackFamily(r.name) != family) continue;
                        const float d2 = dist2(r, m);
                        if (std::isfinite(d2) && (any_reach || d2 <= kPackReach * kPackReach)) root = &r;
                    }
                }
                if (boss_pair) {
                    // Bosses: every one keeps its boss bit (its own boss lock, held life and turns, as before); a
                    // member follows its root's owner (server run_ownership), so the turns move the pair together.
                    out.push_back({m.id, root->id, proto::object_group::boss});
                    continue;
                }
                // Never the boss bit: their AI is a plain enemy's (it chases only its owner's Link), and the boss
                // rules would pass the pack between players, the mob shuttle the owner settled off (geno-fix-0119).
                // A lone one sends nothing unless it was linked before (then once, on its own again).
                if (root != &m || linked.contains(m.id)) {
                    out.push_back({m.id, root->id, std::uint8_t{0}});
                }
                continue;
            }
            if (IsBossOrPart(m.name)) out.push_back({m.id, m.id, proto::object_group::boss});
            continue;
        }
        const GroupInput* root = nullptr;
        // design-child-ids-0142 phase 1: a child named by its slot follows the maker that holds it, at any distance.
        if (m.maker) {
            for (const GroupInput& r : walk) {
                if (r.id == *m.maker && r.id != m.id) {
                    root = &r;
                    break;
                }
            }
        }
        // The root linked last time stays while within kGroupKeep times the
        // reach, so a part near the edge does not flip between groups.
        if (const auto was = linked.find(m.id); root == nullptr && was != linked.end()) {
            for (const GroupInput& r : walk) {
                if (r.id != was->second) continue;
                const float keep = part->reach * kGroupKeep;
                const float d2 = dist2(r, m);
                if (std::isfinite(d2) && (part->reach <= 0.0f || d2 <= keep * keep)) root = &r;
                break;
            }
        }
        for (std::size_t n = 0; root == nullptr && n < part->roots.size(); ++n) {
            float best = 0.0f;
            for (const GroupInput& r : walk) {
                if (CoopEnemyBase::Of(r.name) != part->roots[n] || r.id == m.id) continue;
                const float d2 = dist2(r, m);
                if (!std::isfinite(d2)) continue;
                if (part->reach > 0.0f && d2 > part->reach * part->reach) continue;
                // Nearest; on a tie the lower id, so every game picks the same.
                if (root == nullptr || d2 < best || (d2 == best && r.id < root->id)) {
                    root = &r;
                    best = d2;
                }
            }
        }
        if (root != nullptr) {
            const std::uint8_t flags =
                static_cast<std::uint8_t>((part->boss || IsBossOrPart(m.name) ? proto::object_group::boss : 0u) |
                                          (part->own_owner ? proto::object_group::own_owner : 0u));
            out.push_back({m.id, root->id, flags});
        } else if (linked.contains(m.id) || IsBoss(m.name)) {
            // Linked before, its root gone or out of reach: once, on its own
            // again. A part never linked here sends nothing, so it cannot
            // undo another game's link (and a stray larva gets no boss lock);
            // a boss that is a part (Twinrova) still gets its own boss lock.
            out.push_back({m.id, m.id, IsBoss(m.name) ? proto::object_group::boss
                                                      : std::uint8_t{0}});
        }
    }
    std::sort(out.begin(), out.end(),
              [](const auto& a, const auto& b) { return a.member < b.member; });
    // One entry per member (the codec refuses a member twice).
    out.erase(std::unique(out.begin(), out.end(),
                          [](const auto& a, const auto& b) { return a.member == b.member; }),
              out.end());
    if (out.size() > proto::kMaxGroupEntries) out.resize(proto::kMaxGroupEntries);
    return out;
}

bool IsHatchingEgg(std::string_view name) {
    return name == "Enemy_Gohma_Egg" || name == "Enemy_DungeonBoss_Gohma_Egg";
}

bool IsHatchling(std::string_view name) {
    return name == "Enemy_Gohma_Larva";
}

bool SplitsAtZero(std::string_view name) {
    return name == "Enemy_Floormaster" || name == "Enemy_Floormaster_Truth";
}

bool IsSplitPart(std::string_view name) {
    return name == "Enemy_Floormaster_Little" || name == "Enemy_Floormaster_Little_Truth";
}

bool SleepsInItsHolder(std::string_view name) {
    return name == "Enemy_DungeonBoss_Morpha_Tentacle" || name == "Enemy_DungeonBoss_Dodongo_SpawnBabyDodongo";
}

bool IsBattleManager(std::string_view name) {
    return name == "Enemy_KotakeKoumeBattleManager";
}

bool InBossRoomTable(std::string_view name) {
    for (const CoopBoss::Room& room : CoopBoss::Rooms()) {
        if (std::find(room.parts.begin(), room.parts.end(), name) != room.parts.end()) return true;
    }
    return false;
}

bool Sync::CopyBossDying(const Object& o) const {
    if (std::find(dying_.begin(), dying_.end(), o.name) != dying_.end()) return true;
    return !InBossRoomTable(o.name) && (o.dead_at != 0 || o.owner_life_zero);
}

std::string_view GrabbingSummoner(std::string_view name) {
    // DeadHand_Hand.action.basicattack: the hand grabs the Link its own perception sees (its own game's), and tells
    // its own game's Dead Hand, who rises by that Link.
    if (name == "Enemy_DeadHand_Hand") return "Enemy_DeadHand";
    return {};
}

bool IsScreamer(std::string_view name) {
    // Row 230: their packs' RedeadParam (the Gibdo's has the Redead's as its parent).
    return (name.starts_with("Enemy_ReDead") || name.starts_with("Enemy_Gibdo")) &&
           name.find("_Dictionary") == std::string_view::npos;
}

bool IsScream(std::string_view animation, std::int32_t took) {
    // The scream's AS nodes (AS/Enemy_ReDead.root, Enemy_Gibdo.root: Shout, CryStanding); the bite is Attack_*.
    // A hit that took no life while it plays none of the bite's is the scream too.
    if (animation == "Shout" || animation == "CryStanding") return true;
    return took == 0 && !animation.empty() && !animation.starts_with("Attack");
}

bool InScreamReach(const proto::Vec3& enemy, const std::optional<proto::Quat>& facing, const proto::Vec3& link) {
    const float dx = link[0] - enemy[0], dy = link[1] - enemy[1], dz = link[2] - enemy[2];
    if (!std::isfinite(dx) || !std::isfinite(dy) || !std::isfinite(dz)) return false;
    const float flat = std::sqrt(dx * dx + dz * dz);
    if (flat > kScreamReachM || std::fabs(dy) > kScreamHighM) return false;
    if (!facing || flat < 0.01f) return true;
    // Its front: the rotation's z axis (column 2), on the ground.
    const auto& q = *facing;  // x, y, z, w
    const float fx = 2.0f * (q[0] * q[2] + q[3] * q[1]);
    const float fz = 1.0f - 2.0f * (q[0] * q[0] + q[1] * q[1]);
    const float fl = std::sqrt(fx * fx + fz * fz);
    if (!(fl > 1e-4f)) return true;
    const float cosine = (fx * dx + fz * dz) / (fl * flat);
    return cosine >= std::cos(kScreamAngleDeg * 3.14159265f / 180.0f);
}

std::string_view MinionMaker(std::string_view name) {
    // Made by the boss's own spawn action in the fight (Pack/Actor; the
    // Dodongo's: its AI node ExecuteDungeonBossDodongoSpawnBaby). The parts a
    // boss makes as it loads (Attention actors, Barinade's jellyfish, Morpha's
    // tentacle) are each game's own and follow their root (PartRules).
    if (name == "Enemy_DungeonBoss_Dodongo_SpawnBabyDodongo") return "Enemy_DungeonBoss_Dodongo";
    if (name == "Enemy_Shabom_BigOctoChild") return "Enemy_MiddleBoss_BigOcto";
    // boss-larva-0116 (issue 178): the eggs Gohma lays in the fight (her pack
    // names Enemy_DungeonBoss_Gohma_Egg) and the babies King Dodongo's spawner
    // makes (its pack names Enemy_BabyDodongo). Each game's copy boss laid its
    // own, so one game had an egg the others never had, and their ids (the Nth
    // one in the scene) named different eggs. A placed one (a placement hash:
    // Dodongo's Cavern's own babies) keeps its hash; with no boss near,
    // MinionOwner is 0 and nothing changes.
    if (name == "Enemy_DungeonBoss_Gohma_Egg") return "Enemy_DungeonBoss_Gohma";
    if (name == "Enemy_BabyDodongo") return "Enemy_DungeonBoss_Dodongo";
    // Row 231 (Geno's survey): Meg's decoys (no BSA, MaxLife 1, their own AI that goes to the seat Meg's message
    // names: ExecutePoeMegMessageReceiver, MegDummy_SeatId) are made anew each cycle by each game's Meg, which rolls
    // its own layout, and got ids by order, so three made in one frame matched differently between games. Only
    // her owner's are kept and shared; a copy game makes those (as Gohma's eggs). A copy's Meg that remakes them
    // in a loop is logged (kMinionLoopMax), still deleted.
    if (name == "Enemy_MiddleBoss_Poe_Meg_Dummy") return "Enemy_MiddleBoss_Poe_Meg";
    return {};
}

bool IsAnnounced(std::string_view name) {
    return name == "Enemy_Skulltula_Gold";
}

bool IsLateEncounter(std::string_view name) {
    if (!name.starts_with("Enemy_") || IsAnnounced(name)) return false;
    if (name.starts_with("Enemy_DungeonBoss_") || name.find("_Dictionary") != std::string_view::npos) {
        return false;
    }
    if (PartOf(name) != nullptr || !MinionMaker(name).empty() || IsRolled(name) || IsHatchingEgg(name) ||
        IsHatchling(name) || IsOwnPuzzle(name) || CoopEnemyShots::IsEnemyShot(name)) {
        return false;
    }
    // Twinrova's battle manager belongs to the boss fight (the boss sync).
    return name != "Enemy_KotakeKoumeBattleManager";
}

bool IsRunTimeSpawn(std::string_view name) {
    if (!name.starts_with("Enemy_") || name.find("_Dictionary") != std::string_view::npos) return false;
    // The boss sync's own: bosses, mini-bosses, their parts and battle managers.
    if (name.starts_with("Enemy_DungeonBoss_") || name.starts_with("Enemy_MiddleBoss_") ||
        (IsBossOrPart(name) && !CoopEnemyBase::Known(name)) ||  // (a custom one made at run time: a spawn, by its name)
        IsBattleManager(name) || InBossRoomTable(name)) {
        return false;
    }
    // Kinds with a rule of their own.
    if (IsRolled(name) || IsHatchingEgg(name) || IsHatchling(name) || IsSplitPart(name) || !MinionMaker(name).empty() ||
        IsAnnounced(name) || IsOwnPuzzle(name) || CoopEnemyShots::IsEnemyShot(name)) {
        return false;
    }
    // A group's part is made with its root (Attention actors, a flock, a magic field), each game its own; only
    // what an enemy summons in a fight is a spawn: the Peahat's larvae.
    if (PartOf(name) != nullptr) {
        return name == "Enemy_Peahat_Larva";
    }
    return true;
}

bool CopyGoesWithoutDeath(std::string_view name, bool dungeon) {
    return !dungeon && IsLateEncounter(name);  // (a dungeon's rooms count their own kills: as before)
}

bool OwnLogicEncounter(std::string_view name, std::string_view scene) {
    return scene.starts_with("GerudoFortress") && name.starts_with("Enemy_MiddleBoss_GerudoThief");
}

bool IsOwnInScene(std::string_view name, std::string_view scene) {
    if (!scene.starts_with("GerudoFortress")) {
        return false;
    }
    for (const std::string_view carpenter :
         {"Npc_Hylia_013_Adult", "Npc_Hylia_014_Adult", "Npc_Hylia_015_Adult", "Npc_Hylia_016_Adult"}) {
        if (name == carpenter) {
            return true;
        }
    }
    return false;
}

std::string_view AnimationBase(std::string_view name) {
    for (const std::string_view suffix : {"_ModelOnlyLOD", "_LOD"}) {
        if (name.size() > suffix.size() && name.ends_with(suffix)) {
            return name.substr(0, name.size() - suffix.size());
        }
    }
    return name;
}

bool IsLodAnimation(std::string_view name) {
    return AnimationBase(name).size() != name.size();
}

bool IsDeathAnimation(std::string_view name) {
    return coop::protocol::anim::IsDeath(name);
}

bool LifelessKillHere(std::string_view name, bool reacts, bool life_read, bool own_death_recent,
                      std::string_view owner_animation, bool owner_said_dead) {
    if (!reacts || life_read || !own_death_recent || owner_said_dead) {
        return false;  // (a life that can be read sends its fall as hits; an owner's death is not ours)
    }
    if (IsBossOrPart(name)) {
        return false;
    }
    if (const GroupPart* part = PartOf(name); part != nullptr && part->boss) {
        return false;
    }
    return !IsDeathAnimation(owner_animation);
}

bool IsPicturePerformer(std::string_view name) {
    return name.starts_with("Enemy_GhostPicturePerformer_Poe_");
}

bool PictureDeathHere(std::string_view name, bool life_read, bool owned_by_other, std::string_view own_animation,
                      std::string_view owner_animation) {
    if (!IsPicturePerformer(name) || life_read || !owned_by_other) {
        return false;
    }
    return IsDeathAnimation(own_animation) && !IsDeathAnimation(owner_animation);
}

bool IsHideAnimation(std::string_view name) {
    constexpr std::string_view word = "Visible_Off";
    for (std::size_t at = name.find(word); at != std::string_view::npos; at = name.find(word, at + 1)) {
        if (at == 0 || name[at - 1] == '_') {
            return true;
        }
    }
    return false;
}

bool IsCeilingWait(std::string_view name) {
    return AnimationBase(name).starts_with("CeilingWait");
}

bool WaitsOnCeilingForLink(std::string_view actor, std::string_view animation) {
    // Row 303: a boss in its pre-battle wait on the ceiling (Gohma's 'Pre_Battle_Ceiling_Wait', '_Turn', '_Find': her
    // brain root's PreBattle start event, Enemy_DungeonBoss_Gohma.brain.root.ainb, turns her to the Link its own game
    // perceives and drops her for it). Its owner's AI fights only the owner's Link, so a copy's player under her waited
    // for good (lane1 hs-gohma-downed 20261120-085401 A: 'ours held Pre_Battle_Ceiling_Wait' 3 x 25 s, B under her).
    // Not her 'Sleep' (also a pre-battle word, coop::protocol::anim::IsPreBattle): she sleeps on no ceiling.
    const std::string_view base = AnimationBase(animation);
    return IsCeilingWait(base) || (IsBoss(actor) && base.starts_with("Pre_Battle_Ceiling"));
}

bool WaitsUnfoundOnCeiling(std::string_view actor, std::string_view animation) {
    // review-0144-bt: only her wait itself ('Pre_Battle_Ceiling_Wait'), not her '_Turn' / '_Find': in those the owner's
    // own AI already found its Link, and a copy whose own AI then asks to go back to its wait is no find of ours.
    const std::string_view base = AnimationBase(animation);
    return IsCeilingWait(base) || (IsBoss(actor) && base.starts_with("Pre_Battle_Ceiling_Wait"));
}

bool UnderCeilingEnemy(const proto::Vec3& enemy, const proto::Vec3& link) {
    const float dx = enemy[0] - link[0];
    const float dz = enemy[2] - link[2];
    const float above = enemy[1] - link[1];
    return dx * dx + dz * dz <= kCeilingUnderM * kCeilingUnderM && above > 0.0f && above <= kCeilingDropM;
}

bool IsSkulltula(std::string_view actor) {
    return actor.starts_with("Enemy_Skulltula") || actor.starts_with("Enemy_Skullwalltula");
}

float YawDegrees(const Mat3& m) {
    return std::atan2(m[2], m[8]) * 57.29578f;
}

bool TurnProbe::Step(const Mat3& now_m, std::uint64_t now_us) {
    if (!taken) {
        taken = now_m;  // first sight: the rest it turns from
        return false;
    }
    if (!Turned(QuatOf(*taken), QuatOf(now_m))) {
        return false;  // under 1 degree from the last taken (a slow turn adds up here)
    }
    const bool start = moved_at == 0 || now_us < moved_at || now_us - moved_at >= kTurnRestUs;
    taken = now_m;
    moved_at = now_us;
    return start;
}

std::string TurnLine(std::uint8_t owner, const Mat3& m, bool ours) {
    char yaw[16];
    std::snprintf(yaw, sizeof yaw, "%.1f", YawDegrees(m));
    return "enemy: skulltula turn owner=" + std::to_string(owner) + " yaw=" + yaw + " side=" + (ours ? "owner" : "copy");
}

bool IsStunAnimation(std::string_view name) {
    const std::string_view base = AnimationBase(name);
    const std::string_view first = base.substr(0, base.find('_'));
    // Row 169: also the bosses' chance times and down reactions that are no Stun/Down word (read from the AS
    // files: Morpha 'ChanceTime', 'Chance_time_St'; Volvagia 'ChanceTimeDamageStart'; the Poe sisters 'Chance_St',
    // 'ChanceTime_Loop'; Phantom Ganon and Ganondorf 'DownTimeReaction_Start'). Gohma's 'ChanceAfterAttack' and
    // 'Attack_Chance' are her own moves (the owner's too), not a stun of a hit.
    // Row 211: the stuns whose first word is no Stun/Down word (read from every boss and mid-boss AS file): Ganondorf's
    // knockdown by his own ball sent back ('LightBallDamage_Start/Loop/End', his interruptweakpointhit module, the
    // light and the charge ball), Ganon's light-arrow knockdown ('LightArrowDown_*', 'LightArrowDamage_*',
    // 'Lightarrow_Damage_*'), the Lizalfos' and the Gerudo Thief's 'StunA'..'StunC' / 'StunAirA'.., Big Octo's
    // 'ShortStun_L/R'. Plain hit reactions ('Damage', 'SmallDamage') are no stun.
    // Dark Link: his chance window ('Dark_Chance_St/_Damage_B/_Ed', AS nodes 'DarkChanceSt'..; not every 'Dark_' word:
    // 'Dark_Wait', 'Dark_Move_Run' are moves) and the player's no-life stuns in his AS ('Paralysis_*' a Deku Nut,
    // 'Freeze' / 'FreezeBreak' an ice arrow). Ganon: 'Tail_Chance', the tail window his down goes on into.
    // Not stuns (their own moves, which a copy plays from the owner's verbs): the Gerudo Thief's 'BigChance', Kotake's
    // and Koume's 'Tired_*' (a brain verb), Morpha's tentacle 'SpinChance*' (its spin attack), Gohma's
    // 'Ceiling_Spawn_Chance_*' (her larva drop), Dead Hand's 'Repel_Down' (a hit that takes life: its owner reacts).
    return first.starts_with("Stun") || first == "ShortStun" || first == "Down" || first == "Fall" ||
           first == "Faint" || first == "Chance" || first.starts_with("ChanceTime") ||
           first.starts_with("DownTimeReaction") || first == "LightBallDamage" || first == "LightArrowDown" ||
           first == "LightArrowDamage" || first == "Lightarrow" || base.starts_with("Dark_Chance") ||
           first.starts_with("DarkChance") || first == "Paralysis" || first.starts_with("Freeze") ||
           base.starts_with("Tail_Chance");
}

bool ReactionNeverEnds(std::string_view actor) {
    return actor == "Enemy_DungeonBoss_Ganondorf" || actor == "Enemy_DungeonBoss_Twinrova";
}

bool SwordHitHangs(std::string_view actor, std::string_view animation) {
    return ReactionNeverEnds(actor) && !animation.empty() &&
           (!IsStunAnimation(animation) || IsOwnFall(actor, animation));
}

bool IsPlainStunAnimation(std::string_view name) {
    const std::string_view base = AnimationBase(name);
    const std::string_view first = base.substr(0, base.find('_'));
    return first.starts_with("Stun") || first == "ShortStun" || first == "Paralysis" || first == "Faint";
}

bool IsHitReaction(std::string_view name) {
    return AnimationBase(name).find("Damage") != std::string_view::npos || IsStunAnimation(name) || IsDeathAnimation(name);
}

bool IsFlinch(std::string_view name) {
    return IsHitReaction(name) && !IsStunAnimation(name) && !IsDeathAnimation(name);
}

bool IsOwnFall(std::string_view actor, std::string_view animation) {
    const std::string_view base = AnimationBase(animation);
    return coop::protocol::anim::FallIsOwnMove(CoopEnemyBase::Of(actor)) &&
           base.substr(0, base.find('_')) == "Fall";
}

bool IsStunFor(std::string_view actor, std::string_view animation) {
    return IsBossOrPart(actor) ? IsStunAnimation(animation) && !IsOwnFall(actor, animation)
                               : IsPlainStunAnimation(animation);
}

bool UpFromDown(std::string_view actor, std::string_view owner_animation) {
    const std::string_view base = AnimationBase(owner_animation);
    return actor == "Enemy_DungeonBoss_Dodongo" && (base == "Damage_End" || base.starts_with("Rolling_"));
}

proto::Quat QuatOf(const Mat3& m) {
    // m[3 * row + column], Shepperd's method. Rows that are not unit length
    // (a read of something else) give no turn.
    for (std::size_t row = 0; row < 3; ++row) {
        const float len = m[3 * row] * m[3 * row] + m[3 * row + 1] * m[3 * row + 1] +
                          m[3 * row + 2] * m[3 * row + 2];
        if (!std::isfinite(len) || std::fabs(len - 1.0f) > 0.1f) {
            return {0.0f, 0.0f, 0.0f, 1.0f};
        }
    }
    const float trace = m[0] + m[4] + m[8];
    proto::Quat q{};
    if (trace > 0.0f) {
        const float s = std::sqrt(trace + 1.0f) * 2.0f;
        q = {(m[7] - m[5]) / s, (m[2] - m[6]) / s, (m[3] - m[1]) / s, 0.25f * s};
    } else if (m[0] > m[4] && m[0] > m[8]) {
        const float s = std::sqrt(1.0f + m[0] - m[4] - m[8]) * 2.0f;
        q = {0.25f * s, (m[1] + m[3]) / s, (m[2] + m[6]) / s, (m[7] - m[5]) / s};
    } else if (m[4] > m[8]) {
        const float s = std::sqrt(1.0f + m[4] - m[0] - m[8]) * 2.0f;
        q = {(m[1] + m[3]) / s, 0.25f * s, (m[5] + m[7]) / s, (m[2] - m[6]) / s};
    } else {
        const float s = std::sqrt(1.0f + m[8] - m[0] - m[4]) * 2.0f;
        q = {(m[2] + m[6]) / s, (m[5] + m[7]) / s, 0.25f * s, (m[3] - m[1]) / s};
    }
    float len = 0.0f;
    for (const float v : q) {
        len += v * v;
    }
    len = std::sqrt(len);
    if (!std::isfinite(len) || len < 1e-6f) {
        return {0.0f, 0.0f, 0.0f, 1.0f};
    }
    for (float& v : q) {
        v /= len;
    }
    return q;
}

Mat3 MatOf(const proto::Quat& q) {
    const float x = q[0], y = q[1], z = q[2], w = q[3];
    return {1 - 2 * (y * y + z * z), 2 * (x * y - z * w),     2 * (x * z + y * w),
            2 * (x * y + z * w),     1 - 2 * (x * x + z * z), 2 * (y * z - x * w),
            2 * (x * z - y * w),     2 * (y * z + x * w),     1 - 2 * (x * x + y * y)};
}

std::uint64_t HeldPartId(std::string_view scene, std::string_view name, const proto::ObjectId& boss, std::uint32_t holder,
                         std::uint32_t item) {
    // (the longer name keeps it apart from every id by order: an older build knows none of these)
    return SceneSpawnId(scene,
                        std::string(name) + "#" + std::to_string(static_cast<unsigned>(boss.kind)) + "." +
                            std::to_string(boss.maker) + "." + std::to_string(boss.value) + "#" + std::to_string(holder),
                        item);
}

std::uint64_t SceneSpawnId(std::string_view scene, std::string_view name, unsigned order) {
    std::uint64_t h = 0xcbf29ce484222325ULL;
    const auto mix = [&h](std::string_view s) {
        for (const char c : s) {
            h ^= static_cast<unsigned char>(c);
            h *= 0x100000001b3ULL;
        }
        h ^= 0xff;  // a separator no name has
        h *= 0x100000001b3ULL;
    };
    mix(scene);
    mix(name);
    for (int i = 0; i < 4; ++i) {
        h ^= (order >> (8 * i)) & 0xff;
        h *= 0x100000001b3ULL;
    }
    return h | (std::uint64_t{1} << 63);
}

void Sync::Receive(const proto::Message& message) {
    if (const auto* p = std::get_if<proto::PlayerSample>(&message)) {
        if (p->player_number != proto::kPlayerSelf) {
            std::lock_guard lock(inbox_mutex_);
            // design-sync-smoothness-0152 P2: PLAYER_SAMPLE comes order-free: a late one never sets back where
            // the player is (older than the newest taken, proto::late_stamp).
            proto::SampleTime& newest = newest_player_[p->player_number];
            if (proto::late_stamp(p->time, newest)) {
                return;
            }
            newest = p->time;
            if (p->scene) {
                scenes_[p->player_number] = {*p->scene, p->time.server_time_us};
            }
            if (p->position && Finite(*p->position)) {
                places_[p->player_number] = {*p->position, p->time.server_time_us};
            }
        }
        return;
    }
    const bool wanted = std::visit(
        [](const auto& m) {
            using T = std::decay_t<decltype(m)>;
            return std::is_same_v<T, proto::ObjectOwner> || std::is_same_v<T, proto::ObjectSample> ||
                   std::is_same_v<T, proto::HandoverAsk> || std::is_same_v<T, proto::HandoverState> ||
                   std::is_same_v<T, proto::Damage> || std::is_same_v<T, proto::ObjectSpawn> || std::is_same_v<T, proto::ObjectRemove>;
        },
        message);
    if (!wanted) {
        return;
    }
    std::lock_guard lock(inbox_mutex_);
    if (inbox_.size() < 4096) {
        inbox_.push_back(message);
    }
}

std::string Sync::ChestAlreadyOpenWhy(const Seen& s, std::uint64_t now_us) const {
    // chest-late-b (row #35 (2), Bean Seller's 0.11.0 log: 3 chests read
    // OpenWait when the other's flag came, and the player saw them closed
    // until near): how long it has read the open idle, whether it was closed
    // here before, and how far our Link is, so the next log tells a chest
    // made open from one whose AS changed before the flag (and its distance).
    std::string why = " (";
    const auto c = chest_animations_.find(s.address);
    if (c == chest_animations_.end() || c->second.changed_us == 0 || now_us < c->second.changed_us) {
        why += "open idle since first seen";
    } else {
        char age[48];
        std::snprintf(age, sizeof age, "open idle for %.1f s", (now_us - c->second.changed_us) / 1e6);
        why += age;
    }
    if (c != chest_animations_.end() && c->second.seen_closed) {
        why += ", closed here before";
    }
    if (player_ && Finite(*player_) && Finite(s.position)) {
        char away[48];
        std::snprintf(away, sizeof away, ", our Link %.1f m away", Distance(*player_, s.position));
        why += away;
    }
    return why + ")";
}

void Sync::Take(std::uint64_t hash) {
    if (hash == 0 || hash == kNoHash) {
        return;
    }
    std::lock_guard lock(inbox_mutex_);
    if (takes_in_.size() >= 1024) {
        return;
    }
    takes_in_.push_back(hash);
    // A Gold Skulltula's placement key arrives here as the placement hash, but
    // the token the game made for it has no placement: its id is
    // TokenId(placement). Both are taken, so the Skulltula and the token it
    // already made go (issue 89: the token stayed and counted a second
    // time). Only for the 100 placements: any other key would name a token
    // that cannot exist. Either of the placement's two keys (its twin too,
    // skulltula-0118) names it, and the Skulltula's own hash is taken with it.
    const std::uint64_t placement = CoopWorld::GoldPlacementOfKey(hash);
    if (placement == 0) {
        return;
    }
    if (placement != hash && takes_in_.size() < 1024) {
        takes_in_.push_back(placement);
    }
    const std::uint64_t token = CoopWorld::TokenId(placement);
    if (token != 0 && token != kNoHash && takes_in_.size() < 1024) {
        takes_in_.push_back(token);
    }
}

void Sync::GoldTaken(std::uint64_t placement) {
    if (placement == 0 || placement == kNoHash || !gold_taken_.insert(placement).second) {
        return;
    }
    // skulltula-0118 (row 158): a copy the director made of this Skulltula
    // (its owner announced it to a game that had not loaded it: a night one,
    // one out of a tree, one in a room loaded later) has no placement hash of
    // its own, so no take found it. It stood on as a frozen copy whose owner
    // was gone, and kept the Skulltula alive on the server for the others.
    for (auto& [key, d] : decided_) {
        if (!d.removed && d.id.kind == proto::ObjectKind::placed && d.id.value == placement) {
            d.removed = true;
            d.dead = true;  // never made again (Creates: remakes 0)
            notes_.emplace_back("its token is taken: the copy of " + d.name + " goes");
        }
    }
    held_.erase(proto::ObjectId{proto::ObjectKind::placed, 0, placement});
}

bool Sync::Hatch(std::uint8_t self, const Seen& s,
                 std::vector<proto::Message>& send, bool& extra) {
    // An egg that already left our walk alive: it hatched into this one.
    for (auto it = eggs_.begin(); it != eggs_.end(); ++it) {
        if (Distance(it->position, s.position) <= kHatchReachM) {
            if (!it->removed) {  // (our boss's egg: its OBJECT_REMOVE went as it left)
                proto::ObjectRemove r;
                r.id = it->id;
                r.epoch = it->epoch;
                r.reason = proto::RemoveReason::gone;
                r.position = it->position;
                send.emplace_back(r);
            }
            extra = it->extra;
            eggs_.erase(it);
            ++hatched_count_;
            notes_.emplace_back("hatched here: " + s.name);
            return true;
        }
    }
    // An egg of ours still on the walk (it goes a walk or two later): placed,
    // or laid by our boss (boss-larva-0116: made here, a minion).
    Object* best = nullptr;
    float best_d = kHatchReachM;
    for (auto& [address, e] : objects_) {
        if (!IsHatchingEgg(e.name) || e.hatched || !HatchIsOurs(e.id)) {
            continue;
        }
        const auto owner = owners_.find(e.id);
        if (owner == owners_.end() || owner->second.player != self) {
            continue;
        }
        const float d = Distance(e.position, s.position);
        if (d <= best_d) {
            best = &e;
            best_d = d;
        }
    }
    if (best == nullptr) {
        return false;
    }
    best->hatched = true;
    extra = best->Extra();
    ++hatched_count_;
    notes_.emplace_back("hatched here: " + s.name);
    return true;
}

// An egg whose hatch this game shares when it owns it (the caller checks the
// owner): placed, or made (boss-larva-0116: a boss laid it; laid here, or
// handed to us with the boss's group).
bool Sync::HatchIsOurs(const proto::ObjectId& id) {
    return id.kind == proto::ObjectKind::placed || id.kind == proto::ObjectKind::made;
}

// boss-larva-0116: a made egg of ours (laid by our boss, or handed to us with
// its group) left our walk alive. Its OBJECT_REMOVE goes now (a made id needs
// no listing wait); its hatchling may still come (eggs_, no second remove),
// unless the larva came first and was matched to a sibling still here: this
// one hatched, and the sibling is free again (as for placed eggs).
void Sync::EndMadeEgg(std::uint8_t self, const Object& o, std::uint16_t epoch, std::uint64_t now_us,
                      std::vector<proto::Message>& send, bool remove) {
    if (remove) {
        proto::ObjectRemove r;
        r.id = o.id;
        r.epoch = epoch;
        r.reason = proto::RemoveReason::gone;
        r.position = o.position;
        send.emplace_back(r);
    }
    if (o.hatched) {
        return;
    }
    if (Object* sibling = HatchedSibling(self, o.position); sibling != nullptr) {
        sibling->hatched = false;
        sibling->extra = o.Extra();  // (its larva went out with the sibling's mark: they change places)
        notes_.emplace_back("hatched here (its sibling egg was matched first): " + o.name);
    } else {
        eggs_.push_back({o.id, epoch, o.position, now_us, true, o.Extra()});
    }
}

// An egg of ours still on the walk, marked hatched, within two hatch reaches
// of `at` (a larva's egg is at most kHatchReachM from it either way).
Sync::Object* Sync::HatchedSibling(std::uint8_t self, const proto::Vec3& at) {
    Object* best = nullptr;
    float best_d = 2.0f * kHatchReachM;
    for (auto& [address, e] : objects_) {
        if (!IsHatchingEgg(e.name) || !e.hatched || !HatchIsOurs(e.id)) {
            continue;
        }
        const auto owner = owners_.find(e.id);
        if (owner == owners_.end() || owner->second.player != self) {
            continue;
        }
        const float d = Distance(e.position, at);
        if (d <= best_d) {
            best = &e;
            best_d = d;
        }
    }
    return best;
}

void Sync::NoteStanding(const Object& o) {
    if (!(o.reacts || o.guard) || SpeedSq(o.velocity) > kCopyMovingSq || ours_standing_.size() >= 64) {
        return;
    }
    // Its owner's last word was "on the move" (an owner says a stop at once): the copy rests only because the samples
    // ran out (its owner left, loads or crashed). Its move goes on as ours, and one that sets its speed only at its start
    // would run on the spot. (King Dodongo's roll sets his each frame until the wall: safe either way.)
    if (!o.received.empty() && o.received.back().velocity && Finite(*o.received.back().velocity) &&
        SpeedSq(*o.received.back().velocity) > kCopyMovingSq) {
        return;
    }
    ours_standing_.push_back(o.address);
}

void Sync::ListStandingCopies() {
    for (const auto& [address, o] : objects_) {
        const auto owner = owners_.find(o.id);
        if (owner != owners_.end() && owner->second.player != 0 && owner->second.player != self_) {
            NoteStanding(o);
        }
    }
}

bool Sync::CopyHatch(std::uint8_t self, const Seen& s, std::uint64_t now_us) const {
    // An egg whose owner is another game: its copy here runs its own AI (the
    // game's perception sees our Link and the other players' puppets), so it
    // hatches through the game's own path, as the owner's does.
    const auto other = [&](const proto::ObjectId& id) {
        const auto owner = owners_.find(id);
        return owner != owners_.end() && owner->second.player != self;
    };
    for (const Egg& e : copy_eggs_) {
        if (now_us - e.at <= kHatchWindowUs && Distance(e.position, s.position) <= kHatchReachM) {
            return true;
        }
    }
    return std::any_of(objects_.begin(), objects_.end(), [&](const auto& entry) {
        const Object& e = entry.second;
        return IsHatchingEgg(e.name) && e.dead_at == 0 && other(e.id) &&
               Distance(e.position, s.position) <= kHatchReachM;
    });
}

Sync::Object* Sync::OwnHatchling(const proto::Vec3& at, std::uint64_t now_us) {
    Object* best = nullptr;
    float best_d = 2.0f * kHatchReachM;  // both hatched where the egg lay
    for (auto& [address, o] : objects_) {
        if (o.own_hatch_us == 0 || now_us - o.own_hatch_us > kOwnHatchWaitUs) {
            continue;
        }
        const float d = Distance(o.position, at);
        if (d <= best_d) {
            best = &o;
            best_d = d;
        }
    }
    return best;
}

void Sync::SetMadeBase(std::uint64_t welcome_server_us) {
    made_counter_ = std::max(made_counter_, std::min(welcome_server_us >> kMadeUnitShift, kMadeBaseMost));
}

void Sync::Reset() {
    scene_.clear();
    if (!objects_.empty()) {
        // larvae-return: a line that drops ends the session with our actors still standing; back in, the server sends
        // the ones we made again (another game's now), and each takes its own actor (Apply).
        was_ours_.clear();
        for (const auto& [address, o] : objects_) {
            if (self_ != 0 && o.id.kind == proto::ObjectKind::made && o.id.maker == self_) {
                was_ours_[o.id] = {address, o.name};
            }
        }
    }
    objects_.clear();
    throne_dead_.clear();  // design-boss-softlocks-0144 P3
    share_made_.clear();  // Trial of Courage P0: (actors of the scene before)
    minions_waiting_.clear();
    props_gone_.clear();
    props_left_.clear();
    rogue_ids_.clear();
    rogue_deaths_.clear();
    rogue_dead_.clear();
    rogue_ended_.clear();
    CoopKillGate::TheTable().Forget();  // design-form-unlock-counts 2b: none of these actors is ours to judge now
    taken_.clear();  // a new scene's actors were made knowing every key
    chest_animations_.clear();
    chest_shown_.clear();
    endings_.clear();
    hidden_.clear();
    dead_.clear();
    order_.clear();
    owners_.clear();
    ours_standing_.clear();  // scrub-owner-change-0152: actors of the scene before
    handed_states_.clear();  // design-boss-copies-0152 P2: as above
    lost_ours_.clear();  // fix-527-boss K4
    other_kind_.clear();
    present_sent_.clear();
    present_at_ = 0;
    present_once_ = false;
    groups_sent_.clear();
    group_links_.clear();
    broods_.clear();
    fish_sent_.clear();
    fish_at_ = 0;
    decided_.clear();
    slot_bound_.clear();       // design-child-ids-0142 P1: the slot table goes with the scene
    word_dead_.clear();        // design-drop-owner-roll-0142 P1
    slot_first_seen_.clear();
    slot_replaced_.clear();
    held_.clear();
    late_damage_.clear();
    copy_killed_.clear();
    gold_taken_.clear();  // fed again for the new scene from the save's keys (Take)
    eggs_.clear();
    copy_eggs_.clear();
    away_.clear();
    slept_.clear();
    away_held_.clear();
    away_said_.clear();  // log-spam-0140
    still_ours_.clear();
    left_.clear();
    game_deletes_.clear();
    bound_.clear();
    refused_.clear();
    refused_sleep_.clear();
    minion_refusals_.clear();
    event_cast_asked_.clear();
    event_cast_.clear();
    minion_loop_.clear();
    grabbing_.clear();
    decider_ = 0;
    // next_key_ and made_counter_ go on: the director never makes a key
    // twice, and the server keeps made ids until they are removed. (A game
    // started again goes on from its WELCOME's time: SetMadeBase.)
    std::lock_guard lock(inbox_mutex_);
    inbox_.clear();
    takes_in_.clear();  // the new scene's actors are made knowing every key
}

std::optional<std::uint8_t> Sync::OwnerOrDeathOwnerOf(std::uint64_t address) const {
    if (auto owner = OwnerOf(address)) {
        return owner;
    }
    const auto it = objects_.find(address);
    if (it == objects_.end() || it->second.death_owner == 0) {
        return std::nullopt;
    }
    return it->second.death_owner;
}

bool Sync::InOurScene(std::uint8_t player, std::uint64_t now_us) const {
    if (player == 0) {
        return false;
    }
    std::lock_guard lock(inbox_mutex_);
    const auto it = scenes_.find(player);
    if (it == scenes_.end()) {
        return false;
    }
    const auto& seen = it->second;
    const bool fresh = seen.second <= now_us ? now_us - seen.second < kSceneStaleUs : seen.second - now_us < kSceneStaleUs;
    return fresh && seen.first == scene_;
}

std::vector<std::uint8_t> Sync::PlayersInOurScene(std::uint8_t self, std::uint64_t now_us) const {
    std::vector<std::uint8_t> out;
    std::lock_guard lock(inbox_mutex_);
    for (const auto& [player, seen] : scenes_) {
        const bool fresh = seen.second <= now_us ? now_us - seen.second < kSceneStaleUs
                                                 : seen.second - now_us < kSceneStaleUs;
        if (player != self && player != 0 && fresh && seen.first == scene_) out.push_back(player);
    }
    return out;
}

std::uint8_t Sync::DeciderOf(std::uint8_t self, std::uint64_t now_us) const {
    std::uint8_t decider = self;
    std::lock_guard lock(inbox_mutex_);
    for (const auto& [player, seen] : scenes_) {
        const bool fresh = seen.second <= now_us ? now_us - seen.second < kSceneStaleUs
                                                 : seen.second - now_us < kSceneStaleUs;
        if (player != self && player != 0 && player < decider && fresh && seen.first == scene_) {
            decider = player;
        }
    }
    return decider;
}

std::optional<proto::ObjectId> Sync::WokeAs(const Seen& s) {
    const auto it = slept_.find(s.address);
    if (it == slept_.end()) {
        return std::nullopt;
    }
    const Slept was = std::move(it->second);
    slept_.erase(it);
    if (!s.body || *s.body != was.body || s.name != was.name || (was.dead && s.life && s.life->life > 0) ||
        std::any_of(objects_.begin(), objects_.end(), [&was](const auto& e) { return e.second.id == was.id; })) {
        return std::nullopt;
    }
    return was.id;
}

bool Sync::SpawnTwin(const Seen& s, std::uint64_t /*now_us: no time limit since review c123-28*/) {
    Decided* best = nullptr;
    float best_d = kSpawnTwinReachM;
    for (auto& [key, d] : decided_) {
        // (larvae-return: one with us as its maker is another game's here too: we made it, left and came back)
        if (d.removed || d.dead || d.name != s.name || d.id.kind != proto::ObjectKind::made || d.id.maker == 0 ||
            IsRaised(d.id)) {
            continue;
        }
        if (d.twin == s.address) {
            return true;  // ours, still being deleted
        }
        if (d.twin != 0) {
            continue;
        }
        // No time limit (review c123-28): our own Link sets off the same spawner later (we walked over) while
        // the maker's one, made here, still fights; matched by where it was made or where it is now.
        const float dist = std::min(Distance(d.spawned_at, s.position), Distance(d.position, s.position));
        if (dist < best_d) {
            best_d = dist;
            best = &d;
        }
    }
    if (best == nullptr) {
        return false;
    }
    best->twin = s.address;
    return true;
}

std::uint8_t Sync::MinionOwner(std::string_view maker, const proto::Vec3& at) const {
    std::uint8_t owner = 0;
    float best = kMinionReachM;
    for (const auto& [address, o] : objects_) {
        if (o.name != maker) {
            continue;
        }
        const float d = Distance(o.position, at);
        const auto own = owners_.find(o.id);
        if (d <= best && own != owners_.end() && own->second.player != 0) {
            best = d;
            owner = own->second.player;
        }
    }
    return owner;
}

bool Sync::MinionMakerJustLost(std::string_view maker, const proto::Vec3& at) const {
    const Object* nearest = nullptr;
    float best = kMinionReachM;
    for (const auto& [address, o] : objects_) {  // (the same maker MinionOwner picks)
        if (o.name != maker) {
            continue;
        }
        const float d = Distance(o.position, at);
        const auto own = owners_.find(o.id);
        if (d <= best && own != owners_.end() && own->second.player != 0) {
            best = d;
            nearest = &o;
        }
    }
    if (nearest == nullptr) {
        return false;
    }
    const auto lost = lost_ours_.find(nearest->id);
    return lost != lost_ours_.end() && lost->second + 1 == walk_;
}

std::uint8_t Sync::RollerFor(std::uint8_t self, const proto::Vec3& at, std::uint64_t now_us) const {
    const auto fresh = [now_us](std::uint64_t t) {
        return t <= now_us ? now_us - t < kSceneStaleUs : t - now_us < kSceneStaleUs;
    };
    std::uint8_t roller = self;
    std::lock_guard lock(inbox_mutex_);
    for (const auto& [player, seen] : scenes_) {
        if (player == self || player == 0 || player >= roller || !fresh(seen.second) || seen.first != scene_) {
            continue;
        }
        const auto place = places_.find(player);
        const bool near = place == places_.end() || !fresh(place->second.second) ||
                          Distance(place->second.first, at) <= kRollNearM;
        if (near) {
            roller = player;
        }
    }
    return roller;
}

std::size_t Sync::PlayersNear(const proto::Vec3& at, std::uint64_t now_us) const {
    const auto fresh = [now_us](std::uint64_t t) {
        return t <= now_us ? now_us - t < kSceneStaleUs : t - now_us < kSceneStaleUs;
    };
    std::size_t near = 1;  // us
    std::lock_guard lock(inbox_mutex_);
    for (const auto& [player, seen] : scenes_) {
        if (player == self_ || player == 0 || !fresh(seen.second) || seen.first != scene_) {
            continue;
        }
        const auto place = places_.find(player);
        if (place != places_.end() && fresh(place->second.second) && Distance(place->second.first, at) <= kRollNearM) {
            ++near;
        }
    }
    return near;
}

std::vector<proto::Vec3> Sync::OthersHere(std::uint64_t now_us) const {
    std::vector<proto::Vec3> out;
    for (const auto& [player, at] : OtherPlacesHere(now_us)) {
        out.push_back(at);
    }
    return out;
}

std::vector<proto::Vec3> Sync::OurFights(std::uint64_t now_us) const {
    std::vector<proto::Vec3> out;
    for (const auto& [address, o] : objects_) {
        if (o.dead_said || !o.name.starts_with("Enemy_") || (o.life && *o.life <= 0) ||
            (o.fight_until <= now_us && o.chase_until <= now_us)) {
            continue;
        }
        const auto owner = owners_.find(o.id);
        if (owner != owners_.end() && owner->second.player != 0 && owner->second.player == self_) {
            out.push_back(o.position);
        }
    }
    return out;
}

std::map<std::uint8_t, proto::Vec3> Sync::OtherPlacesHere(std::uint64_t now_us) const {
    const auto fresh = [now_us](std::uint64_t t) {
        return t <= now_us ? now_us - t < kSceneStaleUs : t - now_us < kSceneStaleUs;
    };
    std::map<std::uint8_t, proto::Vec3> out;
    std::lock_guard lock(inbox_mutex_);
    for (const auto& [player, seen] : scenes_) {
        if (player == self_ || player == 0 || !fresh(seen.second) || seen.first != scene_) {
            continue;
        }
        const auto place = places_.find(player);
        if (place != places_.end() && fresh(place->second.second)) {
            out.emplace(player, place->second.first);
        }
    }
    return out;
}

void Sync::Bind(const std::map<std::uint64_t, std::uint64_t>& live) {
    bound_.clear();
    for (const auto& [key, address] : live) {
        const auto d = decided_.find(key);
        if (d == decided_.end() || address == 0) {
            continue;
        }
        if (d->second.slot_bound && !slot_bound_.contains(address)) {
            slot_replaced_.insert(address);  // A336: our maker's own actor is that child: this one is being deleted
            d->second.replaced = true;
            continue;
        }
        slot_replaced_.erase(address);  // our maker's own went before this one was deleted: it is the child again
        bound_[address] = key;
    }
    // design-child-ids-0142 phase 1: our own actors bound to an announced slot are copies of it as well.
    for (const auto& [address, key] : slot_bound_) {
        if (decided_.contains(key)) {
            bound_[address] = key;
        }
    }
}

std::vector<Sync::DropMaker> Sync::DropMakers() const {
    std::vector<DropMaker> out;
    std::map<proto::ObjectId, std::uint8_t> awaited;  // design-child-ids-0142 P2: per maker, slot words still open
    for (const auto& [key, d] : decided_) {
        if (d.slot && !d.removed && !d.slot_bound && d.address == 0) {
            std::uint8_t& n = awaited[d.slot->maker];
            if (n < 255) ++n;
        }
    }
    // A336: a maker that came here after its child was made by name fills the slot itself as it starts: let through too
    // (SlotCallOf binds that one, and the one made by name goes).
    for (const auto& [address, o] : objects_) {
        if (last_tick_us_ >= o.seen_us + kLateMakerFillUs) {
            continue;
        }
        for (const auto& [key, d] : decided_) {
            if (d.slot && d.slot->maker == o.id && !d.removed && !d.dead && !d.slot_bound && d.address != 0 &&
                o.seen_us > d.got_us) {
                std::uint8_t& n = awaited[o.id];
                if (n < 255) ++n;
            }
        }
    }
    for (const auto& [address, o] : objects_) {
        const std::uint8_t owner = OwnerOf(o.id);
        if (owner == 0 && !word_dead_.contains(address)) {
            continue;  // no owner known: no shared thing yet (verdict rule 1, the game's own roll passes)
        }
        const auto open = awaited.find(o.id);
        out.push_back({address, o.id, owner == self_, !o.life && o.reacts && !IsBossOrPart(o.name),
                       word_dead_.contains(address), o.name, open != awaited.end() ? open->second : std::uint8_t{0}});
    }
    return out;
}

bool Sync::AnnouncedHere(const Seen& s, std::uint64_t now_us) const {
    return std::any_of(decided_.begin(), decided_.end(), [&](const auto& e) {
        const Decided& d = e.second;
        return d.address == 0 && !d.removed && d.name == s.name &&
               (now_us - d.got_us < kCreateWaitUs || being_made_.contains(e.first)) &&
               Distance(d.position, s.position) < kClaimDistance;
    });
}

bool Sync::IsEventCast(const Seen& s, std::uint64_t now_us) {
    if ((event_cast_asked_.empty() && event_cast_.empty()) || MinionMaker(s.name).empty()) {
        return false;  // (only the kinds the minion rule below would delete or share; every other kind as before)
    }
    if (bound_.contains(s.address)) {
        return false;  // the director's copy of another game's
    }
    if (const auto it = event_cast_.find(s.address); it != event_cast_.end()) {
        if (it->second.name == s.name) {
            return true;  // (also back on the walk after the scene paused it)
        }
        event_cast_.erase(it);  // another actor at a reused address
    }
    const auto asked = std::find_if(event_cast_asked_.begin(), event_cast_asked_.end(), [&s](const auto& a) {
        return a.first == s.name || (a.first.size() == 31 && s.name.starts_with(a.first));  // (31: cut there)
    });
    if (asked == event_cast_asked_.end() || AnnouncedHere(s, now_us)) {
        return false;  // (announced: which of the two it is shows once the director's copy is bound)
    }
    event_cast_.emplace(s.address, CastActor{s.name, asked->second});
    event_cast_asked_.erase(asked);
    notes_.emplace_back("our event made its own " + s.name + ": left to it, not shared, not deleted");
    return true;
}

bool Sync::IsGanonHelper(const proto::ObjectId& id, std::string_view name) {
    return IsExtra(id) && CoopGanonHelpers::KindOf(name).has_value();
}

std::vector<EnemyCopy> Sync::Creates() const {
    std::vector<EnemyCopy> out;
    for (const auto& [key, d] : decided_) {
        // fix-scene-stuck-partner-0152: our event has its own ones of this kind on the screen: another game's (its own
        // scene's, or its fight's already) is not made beside them, but once our event is over.
        if (d.address == 0 && !d.removed && !being_made_.contains(key) &&
            std::any_of(event_cast_.begin(), event_cast_.end(), [&d](const auto& c) { return c.second.name == d.name; })) {
            continue;
        }
        // design-child-ids-0142 phase 1: a child named by its slot is our own maker's actor there (bound: never
                // made), or made by name only once our maker had kSlotWaitUs to fill the slot itself. Once made by name it stays
        // listed: leaving our walk for a moment must not start the wait again (the director deletes a copy that is not listed).
        // A336: one made by name before our maker's own took its place: deleted, and its key free to be made again.
        if (d.slot_bound && d.replaced) {
            out.push_back({key, d.name, d.position, true, 0, false, false, true});
            continue;
        }
        if (d.slot && (d.slot_bound || (!d.by_name && !d.maker_gone && !d.slot_waited && d.address == 0))) {
            continue;
        }
        if (d.slot && d.dead && d.address == 0) {
            continue;  // our maker's own died here: the director has no key of it that says made once, so not named at all
        }
        if (last_tick_us_ < d.prop_wait_us) {
            continue;  // (RemakeProp)
        }
        // A boss part each game has of its own (an older build still names it by a slot): never a second one here.
        if (d.slot && CoopChildProbe::IsEachGamesOwn(d.name)) {
            continue;
        }
        // Trial P2 (N4): a made id with the elite bit is a run's elite (no other id has a counter that high).
        const bool elite = d.id.kind == proto::ObjectKind::made && (d.id.value & kRogueEliteBit) != 0;
        // A Trial run's chest or pot: one that went (a pot thrown here) is broken, whatever its owner still says. The
        // director never makes it again by itself; one nobody broke comes back under a new key (RemakeProp).
        const bool prop = PropKind(d.id) != CoopRogueProp::Kind::none;
        // fix-trial-props-host-reload-0152: one our Link stands at in an event of theirs (they open it) goes when that
        // event is over: the game's opening waits for its chest.
        const bool opening = d.removed && d.address != 0 && OpensProp(d.id, d.position);
        // A310: the director deletes from outside the event guard (coop_guard.h): a copy our event is with waits here.
        const bool held = opening || (d.removed && HeldByOurEvent(d.address));
        out.push_back({key, d.name, d.position, d.removed && !held, d.dead || prop ? std::uint8_t{0} : kRemakes, elite, prop,
                       false, IsGanonHelper(d.id, d.name)});
    }
    return out;
}

bool Sync::OpensProp(const proto::ObjectId& id, const proto::Vec3& at) const {
    return event_ours_ && player_ && PropKind(id) == CoopRogueProp::Kind::chest &&
           Distance(at, *player_) <= kPropOpenReachM;
}

// design-trial-six-merge-0153: who broke a prop that left our walk goes to its feature. A thrown or smashed pot can go with
// its life never read at 0, so one gone by our Link was broken by us (as Flush).
Sync::PropGone Sync::PropLeft(const Object& o, std::uint8_t self) const {
    PropGone g{o.id, o.name, o.position, o.prop_hit_by, o.prop_hit_by != 0 || (o.life && *o.life <= 0),
               o.address, o.prop_struck_by};
    g.broken = g.broken || o.prop_fell;
    const bool by_us = g.by == 0 && !o.prop_fell &&
                       (o.ours_hit_at != 0 ||
                        (o.breakable && player_ && Distance(o.position, *player_) <= kBreakNearM));
    if (by_us) {
        g.by = self;
        g.broken = g.broken || o.breakable;
    }
    if (g.struck == 0 && o.prop_struck) {
        g.struck = self;
    }
    if (g.struck != 0) {  // (a hit outranks who stood near)
        g.by = g.struck;
        g.broken = true;
    }
    return g;
}

bool Sync::BrokeAlone(const Object& o, const PropGone& g) const {
    // (owner_life_zero: its owner's sample said it broke there and ours went by that; who broke it comes with the remove)
    return PropKind(o.id) == CoopRogueProp::Kind::pot && g.broken && g.by == 0 && o.dead_at == 0 && !o.owner_life_zero &&
           (o.prop_fell || o.hit_sum == 0);  // (a hit still to be sent: its owner's breaks by it)
}

bool Sync::RemakeProp(const Object& o, std::uint64_t now_us) {
    const auto it = std::find_if(decided_.begin(), decided_.end(), [&o](const auto& e) {
        return e.second.id == o.id && e.second.address == o.address && !e.second.removed;
    });
    if (it == decided_.end()) {
        return false;
    }
    const std::string how = o.prop_fell ? "its own fall broke it here" : "it broke here with nobody's hit";
    if (it->second.prop_remakes >= kPropRemakes) {
        notes_.emplace_back("rogue: prop: " + how + ", made again " + std::to_string(kPropRemakes) +
                            " times already: left broken in our game only: " + o.name);
        return false;
    }
    Decided d = it->second;
    ++d.prop_remakes;
    d.prop_wait_us = now_us + kPropRemakeUs;
    d.address = 0;
    d.dead = false;
    d.got_us = d.prop_wait_us;
    if (!o.received.empty()) {
        d.position = o.received.back().position;  // (where it lies in its owner's game, not where it was made)
    }
    notes_.emplace_back("rogue: prop: " + how + ", its owner's (player " + std::to_string(OwnerOf(o.id)) +
                        ") still stands: made again (" + std::to_string(d.prop_remakes) + " of " +
                        std::to_string(kPropRemakes) + "): " + o.name);
    // A new key: to the director it is another copy than the one that went.
    const std::uint64_t old = it->first;
    std::erase_if(bound_, [old](const auto& e) { return e.second == old; });
    decided_.erase(it);
    decided_.emplace(next_key_++, std::move(d));
    return true;
}

void Sync::SayPropEnded(const PropGone& g, std::uint16_t epoch, std::vector<proto::Message>& send) {
    proto::ObjectRemove r;
    r.id = g.id;
    r.epoch = epoch;
    r.reason = g.broken ? proto::RemoveReason::dead : proto::RemoveReason::gone;
    r.position = g.at;
    r.breaker = g.broken ? g.by : std::uint8_t{0};  // (its maker's run gives what was in it)
    r.own_hit = r.breaker != 0 && r.breaker == g.struck;
    send.emplace_back(r);
    for (auto& [key, d] : decided_) {
        if (d.id == g.id) {
            d.removed = true;
            d.dead = true;
        }
    }
}

// fix-trial-pot-host-keeps-broken-0152: a Trial run's chest or pot ended in the game that answered for it. A copy the
// director made goes with its decided entry; the one our own game made was in no rule of the remove (only copies,
// placed things and eggs were), so it stood on here, owned by a game that had none.
void Sync::PropRemoved(const proto::ObjectRemove& remove, std::uint8_t self, std::uint64_t now_us,
                       std::vector<LifeWrite>& writes) {
    const bool mine = remove.id.maker == self;
    const bool dead = remove.reason == proto::RemoveReason::dead;
    const auto left = props_left_.find(remove.id);
    const auto here = std::find_if(objects_.begin(), objects_.end(),
                                   [&remove](const auto& e) { return e.second.id == remove.id; });
    Object* o = here != objects_.end() ? &here->second : nullptr;
    if (!mine && OwnerOf(remove.id) == self) {
        return;  // (a copy we answer for: told as it leaves our walk)
    }
    // Who broke it, for the run: its owner's word. Ours may have left our walk before that word came. Whose own hit it
    // was may be known here alone: a DAMAGE that reached us as the hand-over went out.
    const auto tell = [&](PropGone g) {
        if (remove.own_hit) g.struck = remove.breaker;
        g.by = g.struck != 0 ? g.struck : remove.breaker;
        g.broken = dead || g.struck != 0;
        props_gone_.push_back(std::move(g));
    };
    if (o != nullptr && o->dead_at == 0) {
        if (!std::exchange(o->prop_told, true)) {
            tell({o->id, o->name, o->position, 0, false, o->address, o->prop_struck_by});
        }
    } else if (o == nullptr && left != props_left_.end()) {
        tell(left->second);
    }
    if (left != props_left_.end()) {
        props_left_.erase(left);
    }
    if (!mine) {
        return;
    }
    if (o != nullptr && o->dead_at == 0 && !bound_.contains(o->address)) {
        if (dead && o->life && *o->life > 0) {
            Lower(*o, 0, now_us, writes, remove.player_number);  // it breaks here too (its drop: word_dead_)
        } else {
            o->dead_now = true;
        }
        o->dead_at = std::max<std::uint64_t>(now_us, 1);
        o->hit_sum = 0;
        o->hit_place.reset();
        o->hit_record.reset();
        o->place_seen.reset();
        notes_.emplace_back("rogue: prop: ended in its owner's game, ours goes too: " + o->name);
    }
    owners_.erase(remove.id);
}

bool Sync::IsPropAt(std::uint64_t address) const {
    if (const auto o = objects_.find(address); o != objects_.end()) {
        return PropKind(o->second.id) != CoopRogueProp::Kind::none;
    }
    if (const auto m = share_made_.find(address); m != share_made_.end()) {
        return m->second.prop != CoopRogueProp::Kind::none;
    }
    const auto b = bound_.find(address);
    if (b == bound_.end()) {
        return false;
    }
    const auto d = decided_.find(b->second);
    return d != decided_.end() && PropKind(d->second.id) != CoopRogueProp::Kind::none;
}

std::vector<Sync::PropHere> Sync::PropsHere() const {
    std::vector<PropHere> out;
    for (const auto& [address, o] : objects_) {
        if (address == 0 || o.dead_at != 0 || PropKind(o.id) == CoopRogueProp::Kind::none) {
            continue;
        }
        const auto owner = owners_.find(o.id);
        out.push_back({address, o.id, owner != owners_.end() ? owner->second.player : std::uint8_t{0}, o.name, o.position});
    }
    return out;
}

void Sync::SetPropsStruck(const std::set<std::uint64_t>& struck, const std::set<std::uint64_t>& fell) {
    for (auto& [address, o] : objects_) {
        if (PropKind(o.id) != CoopRogueProp::Kind::none) {
            o.prop_struck = struck.contains(address);
            o.prop_fell = !o.prop_struck && fell.contains(address);
        }
    }
}

std::uint64_t Sync::AddressOf(const proto::ObjectId& id) const {
    for (const auto& [address, o] : objects_) {
        if (o.id == id) {
            return address;
        }
    }
    return 0;
}

std::optional<proto::ObjectId> Sync::IdOf(std::uint64_t address) const {
    const auto it = objects_.find(address);
    if (it == objects_.end()) {
        return std::nullopt;
    }
    return it->second.id;
}

std::vector<std::pair<std::uint64_t, proto::BossBsa>> Sync::BossVerbsIn(std::uint64_t now_us) const {
    std::vector<std::pair<std::uint64_t, proto::BossBsa>> out;
    for (const auto& [address, o] : objects_) {
        if (!o.bsa_in) {
            continue;
        }
        const auto owner = owners_.find(o.id);
        if (owner != owners_.end() && owner->second.player != 0 && owner->second.player != self_) {
            const Received* shown = ShownState(o, owner->second.player, now_us);
            if (const auto& bsa = shown != nullptr ? shown->bsa : o.bsa_in) {
                out.emplace_back(address, *bsa);
            }
        }
    }
    return out;
}

std::optional<proto::BossVariants> Sync::BossVariantsIn(std::uint64_t address, std::uint64_t now_us) const {
    const auto it = objects_.find(address);
    if (it == objects_.end() || !it->second.bsa_in) {
        return std::nullopt;
    }
    const auto owner = owners_.find(it->second.id);
    const Received* shown =
        owner != owners_.end() ? ShownState(it->second, owner->second.player, now_us) : nullptr;
    return shown != nullptr ? shown->variants : it->second.variants_in;
}

std::uint64_t Sync::BossStateTimeIn(std::uint64_t address, std::uint64_t now_us) const {
    const auto it = objects_.find(address);
    if (it == objects_.end() || !it->second.bsa_in) {
        return 0;
    }
    const auto owner = owners_.find(it->second.id);
    const Received* shown =
        owner != owners_.end() ? ShownState(it->second, owner->second.player, now_us) : nullptr;
    return shown != nullptr ? shown->time : it->second.newest_sample.second;
}

std::uint64_t Sync::HitWindowUs(std::uint64_t address) const {
    const auto it = objects_.find(address);
    const auto owner = it != objects_.end() ? owners_.find(it->second.id) : owners_.end();
    return owner != owners_.end() ? AnswerHoldUs(CoopHitWindow::kWindowUs, owner->second.player)
                                  : CoopHitWindow::kWindowUs;
}

std::vector<std::pair<std::uint64_t, proto::KeyedValues>> Sync::BrainStateIn() const {
    std::vector<std::pair<std::uint64_t, proto::KeyedValues>> out;
    for (const auto& [address, o] : objects_) {
        if (o.brain_in) {
            out.emplace_back(address, *o.brain_in);
        }
    }
    return out;
}

std::vector<std::pair<std::uint64_t, proto::BossShots>> Sync::BossShotsIn(std::uint64_t now_us) const {
    std::vector<std::pair<std::uint64_t, proto::BossShots>> out;
    for (const auto& [address, o] : objects_) {
        if (!o.shots_in) {
            continue;
        }
        const auto owner = owners_.find(o.id);
        if (owner != owners_.end() && owner->second.player != 0 && owner->second.player != self_ &&
            o.newest_sample.first >= owner->second.epoch) {  // (not an ownership's before the last change)
            const Received* shown = ShownState(o, owner->second.player, now_us);
            if (const auto& shots = shown != nullptr ? shown->shots : o.shots_in) {
                out.emplace_back(address, *shots);
            }
        }
    }
    return out;
}

std::vector<std::pair<std::uint64_t, proto::BossOrders>> Sync::BossOrdersIn(std::uint64_t now_us) const {
    std::vector<std::pair<std::uint64_t, proto::BossOrders>> out;
    for (const auto& [address, o] : objects_) {
        if (!o.orders_in) {
            continue;
        }
        const auto owner = owners_.find(o.id);
        if (owner != owners_.end() && owner->second.player != 0 && owner->second.player != self_) {
            const Received* shown = ShownState(o, owner->second.player, now_us);
            if (const auto& orders = shown != nullptr ? shown->orders : o.orders_in) {
                out.emplace_back(address, *orders);
            }
        }
    }
    return out;
}

std::vector<std::pair<std::uint64_t, proto::BossPartOrders>> Sync::BossPartOrdersIn(std::uint64_t now_us) const {
    std::vector<std::pair<std::uint64_t, proto::BossPartOrders>> out;
    for (const auto& [address, o] : objects_) {
        if (!o.part_orders_in) {
            continue;
        }
        const auto owner = owners_.find(o.id);
        if (owner != owners_.end() && owner->second.player != 0 && owner->second.player != self_) {
            const Received* shown = ShownState(o, owner->second.player, now_us);
            if (const auto& orders = shown != nullptr ? shown->part_orders : o.part_orders_in) {
                out.emplace_back(address, *orders);
            }
        }
    }
    return out;
}

void Sync::SendRallyReturn(std::uint64_t address, const proto::RallyReturn& rally, bool over) {
    const auto it = objects_.find(address);
    if (it != objects_.end() && it->second.rally_out.size() < 4) {
        it->second.rally_out.emplace_back(rally, over);
    }
}

bool Sync::HookActive(std::uint64_t address, std::uint64_t now_us) const {
    const auto it = objects_.find(address);
    return it != objects_.end() && it->second.hook.Active(now_us);
}

bool Sync::NoteHook(std::uint64_t address, bool shooting, std::optional<std::uint32_t> liftable, const proto::Vec3& ours,
                    const proto::Vec3& owners, std::uint64_t now_us) {
    const auto it = objects_.find(address);
    if (it == objects_.end()) {
        return false;
    }
    Object& o = it->second;
    const auto owner = owners_.find(o.id);
    if (owner == owners_.end() || owner->second.player == 0 || owner->second.player == self_ || o.dead_at != 0) {
        o.hook.Reset();
        o.hook_out.clear();
        o.hook_record.reset();
        return false;
    }
    const bool before = o.hook.Drawn(now_us);
    const CoopHookPull::Copy::Out out = o.hook.Step(now_us, shooting, liftable, ours, owners);
    if (out.say != CoopHookPull::Copy::Say::nothing) {
        const bool drop = out.say == CoopHookPull::Copy::Say::drop;
        if (!drop && !before) {
            o.hook_record.reset();  // (a new pull)
            notes_.emplace_back("hook pull: our hookshot draws the copy of " + o.name + ": its place is ours, said to P" +
                                std::to_string(owner->second.player));
        } else if (drop) {
            notes_.emplace_back("hook pull: our hookshot let the copy of " + o.name + " go");
        }
        if (o.hook_out.size() < 8) {
            o.hook_out.emplace_back(drop, ours);
        } else {
            o.hook_out.back() = {drop || o.hook_out.back().first, ours};
        }
    }
    return out.keep;
}

void Sync::TakePullPlaces(std::uint64_t now_us, std::vector<PoseWrite>& out) {
    for (auto& [address, o] : objects_) {
        if (!o.pulled.Active(now_us)) {
            continue;
        }
        const auto owner = owners_.find(o.id);
        if (owner == owners_.end() || owner->second.player == 0 || owner->second.player != self_ || o.dead_at != 0) {
            o.pulled.Reset();  // handed on or dead: its new owner's, or its death's
            continue;
        }
        if (const auto place = o.pulled.Place(now_us, o.position)) {
            PoseWrite w;
            w.address = address;
            w.position = *place;
            w.still = true;
            out.push_back(w);
        }
    }
}

std::optional<proto::BossLookIk> Sync::BossLookIn(std::uint64_t address, std::uint64_t now_us) const {
    const auto o = objects_.find(address);
    if (o == objects_.end()) {
        return std::nullopt;
    }
    const auto owner = owners_.find(o->second.id);
    if (owner == owners_.end() || owner->second.player == 0 || owner->second.player == self_) {
        return std::nullopt;
    }
    const Received* shown = ShownState(o->second, owner->second.player, now_us);
    return shown != nullptr ? shown->look_ik : o->second.look_ik_in;
}

bool Sync::BossShownTimeOn() {
    static const bool on = [] {
        const char* v = std::getenv("LICHII_COOP_BOSS_SHOWN_TIME");
        return v == nullptr || std::string_view(v) != "0";
    }();
    return on;
}

bool Sync::EntryStateOn() {
    static const bool on = [] {
        const char* v = std::getenv("LICHII_COOP_ENTRY_STATE");
        return v == nullptr || std::string_view(v) != "0";
    }();
    return on;
}

std::uint64_t Sync::ShownTime(const Object& o, std::uint8_t owner, std::uint64_t now_us) const {
    const std::uint64_t behind = ShownDelayUs(owner);
    const std::uint64_t t = now_us > behind ? now_us - behind : 0;
    if (!OnShownTime(o)) {
        return t;
    }
    if (t < o.shown_to && o.shown_to - t <= kLateSampleUs) {
        return o.shown_to;
    }
    return o.shown_to = t;  // (further back: the clock started again)
}

std::size_t Sync::ShownAt(const Object& o, std::uint64_t t) {
    std::optional<std::size_t> shown;
    for (std::size_t i = 0; i < o.received.size(); ++i) {
        const Received& r = o.received[i];
        if (r.seed) {
            continue;
        }
        if (shown && r.time > t) {
            break;
        }
        shown = i;  // (the oldest real one, also when it is not reached yet)
    }
    return shown.value_or(0);
}

bool Sync::EnemyShownTimeOn() {
    static const bool on = [] {
        const char* v = std::getenv("LICHII_COOP_ENEMY_SHOWN_TIME");
        return v == nullptr || std::string_view(v) != "0";
    }();
    return on;
}

bool Sync::OnShownTime(const Object& o) const {
    return IsBossOrPart(o.name) ? boss_shown_time : enemy_shown_time && o.owner_animates;
}

std::size_t Sync::AnswerAt(const Object& o, std::uint8_t owner, std::size_t shown) const {
    if (o.struck_at == 0 || IsBossOrPart(o.name)) {
        return shown;
    }
    for (std::size_t i = shown + 1; i < o.received.size(); ++i) {
        const Received& r = o.received[i];
        if (!r.animation || !IsHitReaction(r.animation->name)) {
            continue;
        }
        // (One shown already stays: our next hit, before its place is reached, does not take it back.)
        if (r.time == o.answer_shown ||
            (r.time >= o.struck_at && r.time - o.struck_at <= AnswerHoldUs(kHitNoWakeUs, owner))) {
            const auto& now = o.received[shown].animation;
            if (now && AnimationBase(now->name) == AnimationBase(r.animation->name)) {
                return shown;
            }
            o.answer_shown = r.time;
            return i;
        }
    }
    return shown;
}

bool Sync::EnemyOwnHitOn() {
    static const bool on = [] {
        const char* v = std::getenv("LICHII_COOP_ENEMY_OWN_HIT");
        return v == nullptr || std::string_view(v) != "0";
    }();
    return on;
}

std::uint64_t Sync::HurtSince(const Object& o, std::size_t at) {
    if (o.received[at].seed && o.kept_play) {
        return o.kept_play->hurt_since;  // (S5: its old owner's reaction runs on over the hand-over's stand-in)
    }
    const auto& shown = o.received[at].animation;
    if (!shown || !IsHitReaction(shown->name)) {
        return 0;
    }
    std::uint64_t since = o.received[at].time;
    for (std::size_t i = at; i-- > 0;) {
        const Received& r = o.received[i];
        if (r.seed || (r.animation && AnimationBase(r.animation->name) != AnimationBase(shown->name))) {
            break;
        }
        since = r.animation ? r.time : since;
    }
    return since;
}

void Sync::NoteOwnFlinch(Object& o, std::int32_t life, std::uint64_t now_us) const {
    const auto owner = owners_.find(o.id);
    if (!enemy_own_hit || life <= 0 || !o.reacts || IsBossOrPart(o.name) || !o.name.starts_with("Enemy_") ||
        owner == owners_.end() || owner->second.player == 0 || owner->second.player == self_ || o.received.empty()) {
        return;
    }
    // None over a reaction its owner shows already, or that is on its way here. The answer to our hit just before is
    // not one: each hit of a combo has its own.
    // (A reaction hit again before it is over is one here, begun at the combo's first answer: judged by its first hit.)
    const std::uint64_t hurt = HurtSince(o, o.received.size() - 1);
    const std::uint64_t answer_us = AnswerHoldUs(kHitNoWakeUs, owner->second.player);
    const std::uint64_t first = o.own_flinch_before != 0 ? o.own_flinch_before : o.own_flinch_at;
    if (hurt != 0 && !(first != 0 && hurt >= first + CoopHitWindow::kAnswerSoonestUs &&
                       hurt <= o.own_flinch_at + answer_us)) {
        return;
    }
    o.own_flinch_before = o.own_flinch_at != 0 && now_us - o.own_flinch_at <= answer_us ? first : 0;
    o.own_flinch_at = now_us;
    o.react_at = now_us;  // (its own reaction is no wake: kHitNoWakeUs; a hit that took nothing too)
}

const Sync::Received* Sync::ShownState(const Object& o, std::uint8_t owner, std::uint64_t now_us) const {
    if (!OnShownTime(o) || o.received.empty()) {
        return nullptr;
    }
    const std::uint64_t t = ShownTime(o, owner, now_us);
    // The newest sample's own time is reached (it may have had no place, so it is not among `received`), or its owner's
    // clock was set back (`received` waits for that clock to pass its newest): the newest state.
    if (o.newest_sample.second <= t || o.newest_sample.second < o.received.back().time) {
        return nullptr;
    }
    // (An answer to our hit with its verbs: put in later, they would start another move over it, or it once more.)
    const Received& shown = o.received[AnswerAt(o, owner, ShownAt(o, t))];
    return shown.seed ? nullptr : &shown;
}

std::string Sync::OwnerAnimationLike(const Object& o, std::uint8_t owner, std::uint64_t now_us,
                                     const std::function<bool(std::string_view)>& like) const {
    const std::string newest = OwnerAnimationNow(o);
    if (o.received.empty() || !OnShownTime(o) || like(newest)) {
        return newest;
    }
    // design-sync-all-0152 S2: a walk reads the slot as the last draw left it, so a plain copy's may be one the owner's
    // place has just passed (a boss's readers hold on to that themselves).
    std::uint64_t t = ShownTime(o, owner, now_us);
    if (!IsBossOrPart(o.name)) {
        t -= std::min(t, kSlotReadUs);
    }
    for (std::size_t i = ShownAt(o, t); i < o.received.size(); ++i) {
        if (const auto& a = o.received[i].animation; a && like(a->name)) {
            return a->name;
        }
    }
    return newest;
}

bool Sync::SendAreaCond(std::uint64_t address, int type) {
    const auto it = objects_.find(address);
    if (it == objects_.end() || proto::area_cause(type) == proto::DamageCause::unknown) {
        return false;
    }
    it->second.area_out |= static_cast<std::uint8_t>(1u << type);
    return true;
}

void Sync::SetBrokenParts(std::uint64_t address, std::uint32_t parts) {
    if (const auto it = objects_.find(address); it != objects_.end()) {
        it->second.broken_parts = parts;
    }
}

void Sync::AddArmCut(std::uint64_t address, const CoopGanonParts::Cut& cut) {
    if (const auto it = objects_.find(address); it != objects_.end() && it->second.arm_cuts.size() < 16) {
        it->second.arm_cuts.push_back(cut);
    }
}

void Sync::ReplayPart(const PartIn& in, std::uint64_t now_us) {
    const auto it = objects_.find(in.address);
    if (it == objects_.end() || !it->second.reacts || !it->second.life) {
        return;
    }
    Object& o = it->second;
    o.stun_in_at = now_us > kStunReplayUs ? now_us - kStunReplayUs : 1;  // (no wait: nobody is handed him for it)
    o.stun_in_record = CoopGanonParts::Claim(in.part);
    o.stun_in_from = in.player;
    o.stun_in_cause = 0;
    o.stun_in_place.reset();
    o.stun_in_ball = false;
    o.stun_in_hook = false;
    // The same hit comes as a stun of its own too: one hit, not two (the DAMAGE 0 branch drops it).
    o.judged_at[in.player] = std::max<std::uint64_t>(now_us, 1);
}

std::vector<std::pair<std::uint64_t, proto::BossShooterCalls>> Sync::BossShooterIn(std::uint64_t now_us) const {
    std::vector<std::pair<std::uint64_t, proto::BossShooterCalls>> out;
    for (const auto& [address, o] : objects_) {
        if (!o.shooter_in) {
            continue;
        }
        const auto owner = owners_.find(o.id);
        if (owner != owners_.end() && owner->second.player != 0 && owner->second.player != self_) {
            const Received* shown = ShownState(o, owner->second.player, now_us);
            if (const auto& calls = shown != nullptr ? shown->shooter : o.shooter_in) {
                out.emplace_back(address, *calls);
            }
        }
    }
    return out;
}

std::vector<std::pair<std::uint64_t, std::uint16_t>> Sync::RallyDoneIn() const {
    std::vector<std::pair<std::uint64_t, std::uint16_t>> out;
    for (const auto& [address, o] : objects_) {
        if (!o.rally_done_in) {
            continue;
        }
        const auto owner = owners_.find(o.id);
        if (owner != owners_.end() && owner->second.player != 0 && owner->second.player != self_) {
            out.emplace_back(address, *o.rally_done_in);
        }
    }
    return out;
}

std::vector<std::pair<std::uint64_t, proto::ShotFields>> Sync::ShotFieldsIn(std::uint64_t now_us) const {
    std::vector<std::pair<std::uint64_t, proto::ShotFields>> out;
    for (const auto& [address, o] : objects_) {
        // Each sample once: coop_boss_fields.h ends a copy's field when the news stops.
        if (!o.shot_fields_in) {
            continue;
        }
        const auto owner = owners_.find(o.id);
        if (owner == owners_.end() || owner->second.player == 0 || owner->second.player == self_) {
            o.shot_fields_fresh = false;
            continue;
        }
        if (const Received* shown = ShownState(o, owner->second.player, now_us)) {
            if (shown->shot_fields && std::exchange(o.shot_fields_shown, shown->time) != shown->time) {
                out.emplace_back(address, *shown->shot_fields);
            }
        } else if (std::exchange(o.shot_fields_fresh, false)) {  // (the newest is reached, or not on the shown time)
            o.shot_fields_shown = o.newest_sample.second;
            out.emplace_back(address, *o.shot_fields_in);
        }
    }
    return out;
}

const proto::BossShooterBodies* Sync::BossShooterBodiesIn(std::uint64_t address) const {
    const auto o = objects_.find(address);
    return o != objects_.end() && o->second.shooter_body_in ? &*o->second.shooter_body_in : nullptr;
}

std::uint16_t Sync::EpochOf(std::uint64_t address) const {
    const auto it = objects_.find(address);
    const auto owner = it == objects_.end() ? owners_.end() : owners_.find(it->second.id);
    return owner == owners_.end() ? std::uint16_t{0} : owner->second.epoch;
}

bool Sync::TargetingUs(std::uint64_t address, std::uint64_t now_us) const {
    const auto it = objects_.find(address);
    return it != objects_.end() && it->second.chase_until > now_us && !it->second.fish;  // (the walk's flag rule)
}

bool Sync::OwnHitWithin(std::uint64_t address, std::uint64_t now_us, std::uint64_t window_us) const {
    const auto it = objects_.find(address);
    return it != objects_.end() && it->second.own_hit_at != 0 && now_us >= it->second.own_hit_at &&
           now_us - it->second.own_hit_at <= window_us;
}

bool Sync::OursHitWithin(std::uint64_t address, std::uint64_t now_us, std::uint64_t window_us) const {
    const auto it = objects_.find(address);
    return it != objects_.end() && it->second.ours_hit_at != 0 && now_us >= it->second.ours_hit_at &&
           now_us - it->second.ours_hit_at <= window_us;
}

std::optional<std::uint8_t> Sync::OwnerOf(std::uint64_t address) const {
    const auto it = objects_.find(address);
    if (it == objects_.end()) {
        return std::nullopt;
    }
    const auto owner = owners_.find(it->second.id);
    if (owner == owners_.end()) {
        return std::nullopt;
    }
    return owner->second.player;
}

bool Sync::OwnerSaysDead(std::uint64_t address) const {
    const auto it = objects_.find(address);
    return it != objects_.end() && (it->second.dead_at != 0 || it->second.owner_life_zero);
}

const Sync::Object* Sync::HeldByItsBoss(const Object& o) const {
    if (!IsBossPart(o.name)) {
        return nullptr;
    }
    const GroupPart* part = PartOf(o.name);
    for (const auto& [address, other] : objects_) {
        if (std::find(part->roots.begin(), part->roots.end(), CoopEnemyBase::Of(other.name)) == part->roots.end()) {
            continue;
        }
        // Its boss, here and alive: not dead by its life, and no death said or begun for it.
        if (other.dead_at == 0 && !other.dead_now && !other.owner_life_zero && !(other.life && *other.life <= 0)) {
            return &other;
        }
    }
    return nullptr;
}

std::vector<std::uint64_t> Sync::BossesWithPartsDying() const {
    std::vector<std::uint64_t> out;
    for (const auto& [address, o] : objects_) {
        // (on this walk only: a part the game deleted stays in objects_ for its grace time, off the walk)
        // fix-discord-u16-b1-3: a death here only (read alive, then 0), and only kPartDyingUs from it.
        // fix-jabu-jellyfish-unstick-crash-0143 (rows 257/258, 865): and from the step its death is decided here (its life
        // given to its own Life step, or its owner's dead remove written), while it still reads alive. The owner's next
        // phase comes right behind its part's death (run cf386d5d: 5 lines after it); named only once the game's Life
        // step had run and a walk read 0, the boss took that phase on the step between, and its Unstick reached the
        // dying jellyfish (a null ModelBind).
        if (!IsBossPart(o.name) || !o.life || !ticked_ || o.seen_at != last_tick_us_) {
            continue;
        }
        const bool due = *o.life > 0 && o.death_due_at != 0 && last_tick_us_ - o.death_due_at < kPartDyingUs;
        const bool read_dead = *o.life <= 0 && ZeroIsDeath(o) && o.walk_zero_at != 0 &&
                               last_tick_us_ - o.walk_zero_at < kPartDyingUs;
        if (!due && !read_dead) {
            continue;
        }
        const GroupPart* part = PartOf(o.name);
        for (const auto& [boss_address, boss] : objects_) {
            if (std::find(part->roots.begin(), part->roots.end(), CoopEnemyBase::Of(boss.name)) != part->roots.end() &&
                std::find(out.begin(), out.end(), boss_address) == out.end()) {
                out.push_back(boss_address);
            }
        }
    }
    return out;
}

void Sync::NoteOwnGuard(std::deque<std::pair<std::uint64_t, bool>>& history, std::uint64_t now_us, bool closed) {
    if (!history.empty() && now_us < history.back().first) {
        history.clear();  // time went back (a test, a new clock): start again
    }
    if (history.empty() || history.back().second != closed) {
        history.emplace_back(now_us, closed);
    }
    const std::uint64_t keep_from = now_us > kOpenKeepUs ? now_us - kOpenKeepUs : 0;
    while (history.size() > 1 && history[1].first <= keep_from) {
        history.pop_front();
    }
}

bool Sync::OpenSince(const std::deque<std::pair<std::uint64_t, bool>>& history, std::uint64_t since_us) {
    if (history.empty() || history.front().first > since_us) {
        return false;  // nothing known from that time on
    }
    for (std::size_t i = 0; i < history.size(); ++i) {
        const bool last_before = i + 1 == history.size() || history[i + 1].first > since_us;
        if ((history[i].first >= since_us || last_before) && !history[i].second) {
            return true;
        }
    }
    return false;
}

bool Sync::OpenLately(std::uint64_t address, std::uint8_t hitter, std::uint64_t now_us,
                      std::uint64_t extra_us) const {
    const auto it = objects_.find(address);
    if (it == objects_.end()) {
        return false;
    }
    const std::uint64_t window = std::min(kOpenKeepUs, OpenWindowUs(hitter) + extra_us);
    const std::uint64_t since = now_us > window ? now_us - window : 0;
    if (it->second.own_guard_read_us < since) {
        return false;  // not read since the look back began (its read failed, it left our walk)
    }
    return OpenSince(it->second.own_guard, since);
}

bool Sync::GoesWithoutDeath(std::uint64_t address, std::uint64_t now_us) {
    const auto it = objects_.find(address);
    if (it == objects_.end()) {
        return false;
    }
    Object& o = it->second;
    if (o.quiet_gone) {
        return true;
    }
    // Row 219: a seed's one-time flying pot (CoopPickups::IsOneTimeHolder, by its placement) gives its item once, in
    // the game where it died; its own death here would drop the item a second time.
    const bool holder = o.id.kind == proto::ObjectKind::placed && CoopPickups::IsOneTimeHolder(o.id.value);
    if (!holder && (!bound_.contains(address) || !IsLateEncounter(o.name))) {
        return false;  // only a director's copy of another game's encounter (our own game made the others)
    }
    if (const auto own = owners_.find(o.id); own != owners_.end() && own->second.player == self_) {
        return false;  // handed to us: ours to fight and to die here
    }
    if (!holder && !CopyGoesWithoutDeath(o.name, CoopDungeon::IsDungeonScene(scene_))) {
        return false;
    }
    // Its look follows its owner's own death until the owner's OBJECT_REMOVE dead deletes it (dead_now there);
    // kDeadGraceUs from now it goes anyway.
    o.quiet_gone = true;
    if (o.dead_at == 0) {
        o.dead_at = now_us;
    }
    o.hit_sum = 0;
    o.hit_place.reset();
    o.hit_record.reset();
    notes_.emplace_back(holder ? "row 219: its owner killed it: a one-time holder, ours goes without a death here (its "
                                 "death would drop its item again): " + o.name
                               : "report 200: its owner killed it: our copy of their encounter goes without a death here "
                                 "(its death would run our game's own defeat event with our Link): " + o.name);
    return true;
}

bool Sync::GoneWithoutDeath(std::uint64_t address) const {
    const auto it = objects_.find(address);
    return it != objects_.end() && it->second.quiet_gone;
}

std::vector<std::pair<std::uint64_t, std::string>> Sync::Owned() const {
    std::vector<std::pair<std::uint64_t, std::string>> out;
    for (const auto& [address, o] : objects_) {
        const auto owner = owners_.find(o.id);
        if (owner != owners_.end() && owner->second.player != 0 && owner->second.player == self_) {
            out.emplace_back(address, o.name);
        }
    }
    return out;
}

std::optional<bool> Sync::Ours(std::uint64_t address) const {
    const auto o = objects_.find(address);
    if (o == objects_.end()) return std::nullopt;
    const auto owner = owners_.find(o->second.id);
    if (owner == owners_.end() || owner->second.player == 0) return std::nullopt;
    return owner->second.player == self_;
}

bool Sync::Alone(std::uint64_t address) const {
    const auto o = objects_.find(address);
    if (o == objects_.end()) return false;
    const auto owner = owners_.find(o->second.id);
    return owner != owners_.end() && owner->second.group == 0;
}

std::set<std::uint64_t> Sync::Copies(std::uint64_t now_us) const {
    std::set<std::uint64_t> out;
    for (const auto& [address, o] : objects_) {
        const auto owner = owners_.find(o.id);
        if (owner != owners_.end() && owner->second.player != 0 && owner->second.player != self_ &&
            now_us >= o.handed_until) {
            out.insert(address);
        }
    }
    return out;
}

std::map<std::uint64_t, std::int32_t> Sync::BossCopyLives() const {
    std::map<std::uint64_t, std::int32_t> out;
    for (const auto& [address, o] : objects_) {
        if (!o.owner_life || !IsBossOrPart(o.name)) continue;
        const auto owner = owners_.find(o.id);
        if (owner == owners_.end() || owner->second.player == 0 || owner->second.player == self_) continue;
        out.emplace(address, *o.owner_life);
    }
    return out;
}

OwnerLives& TheOwnerLives() {
    static OwnerLives lives;
    return lives;
}

std::vector<CoopDigest::Entry> Sync::DigestEntries() const {
    std::map<proto::ObjectId, CoopDigest::Entry> by_id;
    for (const auto& [address, o] : objects_) {
        const auto owner = owners_.find(o.id);
        if (owner == owners_.end() || by_id.contains(o.id)) {
            continue;  // not shared yet (no owner news), or a second actor of one id: the first is written
        }
        CoopDigest::Entry e{o.id, {}};
        e.fields.emplace_back("name", o.name);
        e.fields.emplace_back("owner", std::to_string(owner->second.player));
        e.fields.emplace_back("epoch", std::to_string(owner->second.epoch));
        e.fields.emplace_back("life", o.life ? std::to_string(*o.life) : std::string("-"));
        e.fields.emplace_back("max", std::to_string(o.max));
        e.fields.emplace_back("dead", o.life ? (*o.life <= 0 ? "1" : "0") : "-");
        if (owner->second.player != self_ && o.owner_life) {
            e.fields.emplace_back("local.owner_life", std::to_string(*o.owner_life));
        }
        by_id.emplace(o.id, std::move(e));
    }
    std::vector<CoopDigest::Entry> out;
    out.reserve(by_id.size());
    for (auto& [id, e] : by_id) {
        out.push_back(std::move(e));
    }
    return out;
}

std::vector<CoopBossWatch::Read> Sync::BossWatchReads(std::uint64_t now_us) const {
    std::vector<CoopBossWatch::Read> out;
    if (self_ == 0) {
        return out;
    }
    for (const auto& [address, o] : objects_) {
        const GroupPart* part = PartOf(o.name);
        if (!IsBoss(o.name) && !(part != nullptr && part->own_owner)) {
            continue;
        }
        CoopBossWatch::Read r;
        r.key = address;
        r.actor = o.name;
        const auto owner = owners_.find(o.id);
        r.owner = owner != owners_.end() ? owner->second.player : 0;
        r.copy = r.owner != 0 && r.owner != self_;
        r.event = o.event_until > now_us || o.own_event_until > now_us || o.owner_event_until > now_us;
        r.dead = o.owner_life_zero || o.dead_at != 0;
        r.mirror = mirror_boss_ && CoopBossMirror::MirrorsOwnLink(o.name);
        if (o.animation) {
            r.anim_ours = std::string(AnimationBase(o.animation->name));
        }
        if (const std::string owner_anim = OwnerAnimationNow(o); !owner_anim.empty()) {
            r.anim_owner = std::string(AnimationBase(owner_anim));
        }
        r.life_ours = o.life;
        r.life_owner = r.copy ? o.owner_life : o.life;
        if (!r.copy) r.attacking = o.attacking;  // fix-boss-owner-fight-0151: the aim gate's attack read
        if (!r.copy) r.own_attack = o.own_attack;  // fix-twinrova-sisters-aim-guest-0152: the sisters' gate
        // Its parts (PartRules parts naming it as a root): alive here (life read above 0), and alive by their
        // owners' word (a copy part: not said dead, its owner's last life above 0; a part of ours: as read here).
        std::int32_t parts = 0, alive_here = 0, alive_owner = 0;
        for (const auto& [pa, p] : objects_) {
            const GroupPart* pp = PartOf(p.name);
            if (pa == address || pp == nullptr || IsBoss(p.name) ||
                std::find(pp->roots.begin(), pp->roots.end(), CoopEnemyBase::Of(o.name)) == pp->roots.end()) {
                continue;
            }
            ++parts;
            const bool here = p.life && *p.life > 0;
            alive_here += here ? 1 : 0;
            const auto po = owners_.find(p.id);
            const bool copy = po != owners_.end() && po->second.player != self_;
            const bool there = copy ? !p.owner_life_zero && p.dead_at == 0 && p.owner_life.value_or(p.life.value_or(0)) > 0
                                    : here;
            alive_owner += there ? 1 : 0;
        }
        if (parts != 0) {
            r.parts_ours = alive_here;
            r.parts_owner = alive_owner;
        }
        out.push_back(std::move(r));
    }
    return out;
}

std::vector<CoopBossWatch::Read> Sync::BossHelperReads(std::uint64_t now_us) const {
    std::vector<CoopBossWatch::Read> out;
    if (self_ == 0) {
        return out;
    }
    const auto dead = [](const Object& o) { return o.owner_life_zero || o.dead_at != 0; };
    for (const auto& [address, o] : objects_) {
        const GroupPart* part = CoopBossAim::SharedHelper(o.name) ? PartOf(o.name) : nullptr;
        // (Ganon's helpers are no parts of his: the mark in their id says whose they are)
        const bool ganons = part == nullptr && CoopBossAim::SharedHelper(o.name) && IsGanonHelper(o.id, o.name);
        if ((part == nullptr && !ganons) || dead(o)) {
            continue;
        }
        const bool fight = ganons || std::any_of(objects_.begin(), objects_.end(), [&](const auto& e) {
            const Object& b = e.second;
            return IsBoss(b.name) && !dead(b) &&
                   std::find(part->roots.begin(), part->roots.end(), CoopEnemyBase::Of(b.name)) != part->roots.end() &&
                   (part->reach <= 0.0f ||  // (0: any distance, as in GroupsOf)
                    CoopBossAim::Distance(b.position, o.position) <= part->reach);
        });
        if (!fight) {
            continue;
        }
        CoopBossWatch::Read r;
        r.key = address;
        r.actor = o.name;
        const auto owner = owners_.find(o.id);
        r.owner = owner != owners_.end() ? owner->second.player : 0;
        r.copy = r.owner != 0 && r.owner != self_;
        r.event = o.event_until > now_us || o.own_event_until > now_us || o.owner_event_until > now_us;
        // larvae-targets-2: this frame's attack or reaction only. `attacking` stays on after a reaction until its next
        // attack is over (boss turns, AttackSequence): a small enemy that was hit kept its player through a whole bite.
        if (!r.copy) r.attacking = o.own_attack ? o.own_attack : o.attacking;
        out.push_back(std::move(r));
    }
    return out;
}

void Sync::Written(std::uint64_t address, std::int32_t life, std::uint64_t now_us) {
    const auto it = objects_.find(address);
    if (it == objects_.end()) {
        return;
    }
    Object& o = it->second;
    // While it waited the walk read the old life; that is the start of the drop.
    o.late_left = 0;  // nothing of it may be put back as a second fall
    o.late_until = 0;
    if (o.life && *o.life > life) {
        // The whole drop from the walk's life, counted once: a hurt held for less than kHurtWaitUs still has
        // its own hurt_left from Lower (row 172: never twice, or it swallows a later hit of our Link's).
        o.hurt_left = std::max(o.hurt_left, *o.life - life);
        o.hurt_target = life;
        // If the game does not take it, the life is written after kHurtWaitUs and hurt_left
        // is cleared, so it cannot swallow a later hit of our Link's.
        o.hurt_until = now_us + kHurtWaitUs;
    }
}

void Sync::GameHit(std::uint64_t address, std::int32_t amount) {
    const auto it = objects_.find(address);
    if (it != objects_.end() && amount > 0) {
        it->second.step_new += amount;
    }
}

void Sync::GameHeld(std::uint64_t address, std::int32_t cut, std::uint64_t now_us) {
    const auto it = objects_.find(address);
    if (it != objects_.end() && cut > 0) {
        it->second.held_cut += cut;
        it->second.held_until = now_us + kStepWaitUs;
    }
}

void Sync::TestHeldKill(std::uint64_t address, std::uint64_t now_us) {
    const auto it = objects_.find(address);
    if (it == objects_.end() || !IsBossOrPart(it->second.name) || Ours(address).value_or(true)) {
        return;
    }
    TestOwnHit(address, now_us);
    GameHeld(address, 1, now_us);
}

std::vector<Sync::AwayRead> Sync::AwayToRead() const {
    std::vector<AwayRead> out;
    out.reserve(away_.size());
    for (const Away& a : away_) {
        out.push_back({a.address, a.name, a.id.value});
    }
    return out;
}

void Sync::GameDeleted(std::uint64_t address, std::uint64_t now_us, bool by_coop) {
    const auto it = objects_.find(address);
    if (it != objects_.end()) {
        it->second.deleted_until = now_us + kDeletedKeepUs;
        it->second.game_deleted = !by_coop;
    }
    if (!by_coop) {
        std::erase_if(game_deletes_, [now_us](std::uint64_t at) { return at + 2 * kDeleteBurstUs < now_us; });
        game_deletes_.push_back(now_us);
    }
    // Asked while off the walk: gone now, not away. Not told as gone (Left):
    // an actor off the list is not run by its game (no fall, no burn), and
    // its address may be another actor's by now (review r1).
    std::erase_if(away_, [address](const Away& a) { return a.address == address; });
    away_held_.erase(address);  // sweep-fix-b2: an older read of it no longer counts
    std::erase_if(still_ours_, [address](const Away& a) { return a.address == address; });
}

namespace {
// enemy-left-0116: kinds whose delete input reads our own Link (generated, tools/puppet_pack/area_deleted.py).
constexpr std::string_view kAreaDeleted[] = {
#include "coop_area_deleted.inc"
};
} // namespace

bool Sync::LeavesForGood(std::uint8_t self, const proto::ObjectId& id, std::string_view name,
                         std::uint64_t /*address*/, const proto::Vec3& position) const {
    // A director's copy counts too once it is ours (the owner test below): its
    // maker's one is gone and the server handed it to us, so our game deleting
    // it with no death is its end for everyone (skulltula-0118 follow-up: before,
    // nobody said so, and the director made it again).
    if (self == 0 || id.kind != proto::ObjectKind::placed || !name.starts_with("Enemy_") || IsBossOrPart(name) ||
        IsHatchingEgg(name)) {
        return false;
    }
    for (const std::string_view kind : kAreaDeleted) {
        if (kind == name) {
            return false;  // deleted when our Link leaves its area: only in our game
        }
    }
    if (IsScrubBrother(name)) {
        return false;  // design-deku-scrubs-231-0144: each game's room graph deletes its own (the solve, a reload)
    }
    if (!player_ || Distance(position, *player_) > kLeftNearM) {
        return false;  // our Link far off (or not known): maybe its AI's own despawn for our Link
    }
    if (const GroupPart* part = PartOf(name); part != nullptr && part->boss) {
        return false;
    }
    const auto owner = owners_.find(id);
    return owner != owners_.end() && owner->second.player == self;
}

bool Sync::DeletedAtOurChange(std::uint64_t deleted_at) const {
    const std::uint64_t lo = deleted_at > kLeftEventBeforeUs ? deleted_at - kLeftEventBeforeUs : 0;
    const std::uint64_t hi = deleted_at + kDeleteBurstUs;
    // (a) an event our game plays (in_event_: ours or another player's played here) at any time in [lo, hi].
    if (in_event_ && event_since_ <= hi) {
        return true;
    }
    if (event_end_ != 0 && event_end_ >= lo) {
        // The last event ended at or after lo. With none running now its start is event_since_; with one running
        // now, the ended one ran before it (its end at most the decision time, within a walk of hi).
        if (in_event_ || event_since_ <= hi) {
            return true;
        }
    }
    // (b) our room index changed within kDeleteBurstUs of the delete, before or after it.
    return std::any_of(room_changes_.begin(), room_changes_.end(), [deleted_at](std::uint64_t at) {
        return at + kDeleteBurstUs >= deleted_at && at <= deleted_at + kDeleteBurstUs;
    });
}

void Sync::Stepped(std::uint64_t address, std::int32_t amount, std::uint64_t now_us) {
    const auto it = objects_.find(address);
    if (it != objects_.end() && amount > 0) {
        it->second.step_given += amount;
        it->second.step_given_until = now_us + kStepGivenUs;
    }
}

void Sync::KeepGiven(std::uint64_t address, std::int32_t amount, std::uint64_t now_us) {
    const auto it = objects_.find(address);
    if (it == objects_.end() || amount <= 0) {
        return;
    }
    Object& o = it->second;
    o.late_left = std::max(o.late_left, amount);  // (the same fall the hurt's end booked: never added twice)
    o.late_until = std::max(o.late_until, now_us + kHurtLateUs);
    o.step_given = std::max(o.step_given, amount);
    o.step_given_until = std::max(o.step_given_until, now_us + kStepGivenUs);
}

std::int32_t Sync::StepHits(Object& o, std::int32_t fell, std::int32_t life, std::uint64_t now_us, bool behind) {
    std::int32_t hits = 0;
    std::int32_t stepped = std::exchange(o.step_new, 0);
    if (o.loose > 0 && now_us >= o.loose_until) {
        // No step came for that fall: something outside the Life step took
        // the life. Counted as before the events, and said (LooseDrops).
        hits += o.loose;
        loose_drops_ += static_cast<std::size_t>(o.loose);
        o.loose = 0;
    }
    if (o.step_wait > 0 && now_us >= o.step_wait_until) {
        // (the game clamped it, or took nothing)
        if (const std::int32_t owed = std::min(o.step_wait, o.step_behind); owed > 0) {
            hits += OwedBehind(o, owed, life);
        } else if (behind && o.owner_life) {
            // (a cut part that came before the copy stood below its owner's: should never be seen)
            notes_.emplace_back("boss: hit dropped " + o.name + " life=" + std::to_string(life) +
                                " shared=" + std::to_string(*o.owner_life));
        }
        o.step_wait = 0;
        o.step_behind = 0;
    }
    if (o.step_given > 0 && now_us >= o.step_given_until) {
        o.step_given = 0;
    }
    // A fall seen before its step: this step is that hit.
    const std::int32_t late = std::min(stepped, o.loose);
    o.loose -= late;
    stepped -= late;
    hits += late;
    if (stepped > 0) {
        o.step_wait += stepped;
        o.step_wait_until = now_us + kStepWaitUs;
        if (behind) {
            o.step_behind += stepped;
        }
    }
    const std::int32_t now_hit = std::min(fell, o.step_wait);
    o.step_wait -= now_hit;
    o.step_behind = std::min(o.step_behind, o.step_wait);
    hits += now_hit;
    if (o.step_behind > 0 && life == 1) {
        // Held at 1 by its own Life step (CoopBossNative::HeldLifeStep: a copy never dies of its own): no fall
        // will come for the rest; the owner's game judges it now rather than kStepWaitUs later.
        const std::int32_t owed = std::min(o.step_wait, o.step_behind);
        o.step_wait -= owed;
        o.step_behind = 0;
        hits += OwedBehind(o, owed, life);
    }
    if (life <= 0) {
        o.step_wait = 0;  // more than it had left: the rest never shows
        o.step_behind = 0;
    }
    // What another game's change put through the step (Stepped) is no hit.
    std::int32_t rest = fell - now_hit;
    const std::int32_t given = std::min(rest, o.step_given);
    o.step_given -= given;
    rest -= given;
    o.step_rest = rest;
    o.step_given_took = given;
    return hits;
}

std::int32_t Sync::OwedHeld(Object& o, bool own_hit, std::uint8_t self, std::uint64_t now_us) {
    // fix-boss-held-hit-0144: a killing hit of ours on a boss copy was sent as the fall it showed (down to 1), and a
    // hit on a copy standing at 1 not at all: the owner's boss stood at 1 and only the owner could finish it.
    if (o.held_cut <= 0) {
        return 0;
    }
    const auto owner = owners_.find(o.id);
    const bool known = owner != owners_.end() && owner->second.player != 0;
    // Ours now, or its owner's died: nobody is left to judge it.
    const bool over = !IsBossOrPart(o.name) || (known && owner->second.player == self) || o.dead_at != 0 ||
                      o.death_given || o.owner_life_zero;
    if (over || (now_us >= o.held_until && !own_hit)) {
        o.held_cut = 0;
        return 0;
    }
    if (!known || (!own_hit && (o.own_hit_at == 0 || now_us - o.own_hit_at > kStepWaitUs))) {
        return 0;  // (the owner's news or the hit's record a walk later)
    }
    std::int32_t owed = std::exchange(o.held_cut, 0);
    if (life_events_) {
        // StepHits has the same hit as a step whose fall is not seen: one count (OwedBehind may have paid it).
        owed = std::min(owed, o.step_wait);
        o.step_wait -= owed;
        o.step_behind = std::min(o.step_behind, o.step_wait);
    }
    if (owed > 0) {
        held_hits_ += static_cast<std::size_t>(owed);
        notes_.emplace_back("boss: our hit on a copy held at 1 goes whole to its owner (" + std::to_string(owed) +
                            " its own Life step cut; the owner's life " +
                            (o.owner_life ? std::to_string(*o.owner_life) : std::string("?")) + "): " + o.name);
    }
    return owed;
}

std::int32_t Sync::OwedBehind(Object& o, std::int32_t owed, std::int32_t life) {
    // fix-boss-refill-hits (known issue #150 tail): after the owner's boss refilled (a phase change) the copy here still
    // had its old, lower life until it took the raise, and its own Life step cut our hit at that life (held at 1, or a
    // stop of its stale state): only the fall it showed went to the owner, so the first hits after a refill were lost
    // (or short) until the copy took the raise. The game's whole hit is ours: it goes to the owner, whose game judges it.
    behind_hits_ += static_cast<std::size_t>(owed);
    notes_.emplace_back("boss: hit on a copy below its owner's life counted whole (" + std::to_string(owed) +
                        " its own Life step cut; life=" + std::to_string(life) +
                        " shared=" + std::to_string(o.owner_life.value_or(0)) + "): " + o.name);
    return owed;
}

std::uint8_t Sync::OwnerOf(const proto::ObjectId& id) const {
    const auto it = owners_.find(id);
    return it == owners_.end() ? 0 : it->second.player;
}

bool Sync::OtherKindHere(const Seen& s) const {
    if (other_kind_.empty() || s.hash == 0 || s.hash == kNoHash || !s.name.starts_with("Enemy_")) {
        return false;
    }
    const auto it = other_kind_.find(proto::ObjectId{proto::ObjectKind::placed, 0, s.hash});
    return it != other_kind_.end() && it->second.kind != proto::ActorKind(s.name);
}

bool Sync::LeaveOtherKind(const Object& o, const proto::ObjectState& state, std::uint64_t now_us) {
    if (!state.actor || !o.reacts || o.id.kind != proto::ObjectKind::placed || bound_.contains(o.address) ||
        *state.actor == proto::ActorKind(o.name)) {
        return false;
    }
    char id[24];
    std::snprintf(id, sizeof id, "%#llx", static_cast<unsigned long long>(o.id.value));
    notes_.emplace_back(o.name + " " + id + ": its owner's game has another enemy here (a randomizer seed or a mod " +
                        "differs): not shared, ours stays our own game's");
    const proto::ObjectId gone = o.id;
    const std::uint64_t address = o.address;
    other_kind_[gone] = {*state.actor, now_us, false};
    owners_.erase(gone);
    objects_.erase(address);  // (`o` ends here)
    return true;
}

proto::ObjectState Sync::StateOf(Object& o, std::uint64_t now_us) {
    proto::ObjectState state;
    if (o.reacts && o.id.kind == proto::ObjectKind::placed) {
        state.actor = proto::ActorKind(o.name);  // fix-brain-root-null-c9a58-0152
    }
    state.time = {now_us, ++o.sequence};
    state.position = o.position;
    state.velocity = o.velocity;
    state.animation = o.animation;
    if (!o.slots.empty()) {
        state.slots = o.slots;  // issue 150: a boss's eye guard and the like
    }
    if (!o.anim_plays.empty()) {
        state.anim_plays = o.anim_plays;  // design-boss-copy-smooth-0151 S1
    }
    if (o.bsa) {
        state.bsa = o.bsa;  // native boss sync: a boss's brain and action verbs
    }
    if (o.bsa && o.variants) {
        state.variants = o.variants;  // row 222 part 2: its action variations (component 24)
    }
    if (o.orders) {
        state.orders = o.orders;  // row 222: its battle manager's orders
    }
    if (o.part_orders) {
        state.part_orders = o.part_orders;  // S4: a root's orders to each of its parts (component 32)
    }
    if (o.shooter) {
        state.shooter = o.shooter;  // rows 222, 286: its Shooter's calls
        state.shooter_body = o.shooter_body;  // (component 39)
    }
    state.shot_fields = o.shot_fields;  // fix-twinrova-field (component 51)
    if (o.look_ik) {
        state.look_ik = o.look_ik;  // fix-twinrova-beam: where its look-IK bones turn (component 45)
    }
    if (o.look) {
        state.look = o.look;  // row 344: its model's stun look (an older build skips it)
    }
    if (o.rally_done) {
        state.rally_done = o.rally_done;  // the final rally volley (component 44)
    }
    if (o.boss_group) {
        state.boss_group = o.boss_group;  // who has hit him at this opening (component 52)
    }
    if (o.no_hit) {
        // design-boss-owner-model-0144 P2: closed and open both (a copy opens with its owner; an older build skips it)
        state.guard = *o.no_hit;  // (both bits: fix-boss-copy-nonleader-0151)
    }
    if (o.status) {
        state.status = o.status;  // design-enemy-status-looks P1: its bad condition (component 34)
    }
    if (o.brain) {
        state.brain = o.brain;  // row 149: its blackboard move state (every sample: the server's hand-over state)
    }
    if (o.shots) {
        state.shots = o.shots;  // Twinrova hand-over: its shots (component 29; an empty list for a while after)
    }
    if (o.rotation) {
        state.rotation = QuatOf(*o.rotation);
    }
    if (o.life) {
        state.life = proto::ObjectLife{*o.life, o.max};
    }
    const bool no_turns = KeepsTarget(o.name) || (o.animation && RidesThePaintings(o.name, o.animation->name));
    state.state = AttackBits(no_turns ? std::nullopt : o.attacking);  // boss turns (not Anubis, not PG's ride: row 287)
    if (o.own_event_until > now_us) {
        state.state = static_cast<std::uint8_t>(state.state.value_or(0) | proto::object_state::in_event);  // S2
    }
    if (o.parts_join) {
        state.state = static_cast<std::uint8_t>(state.state.value_or(0) | proto::object_state::parts_join);  // 6a
    }
    if (state.state && *state.state == 0) {
        state.state.reset();
    }
    return state;
}

void Sync::ChaseStep(Object& o, std::uint64_t now_us) {
    if (o.chase_last == 0 || now_us < o.chase_last || now_us - o.chase_last > kChaseGapUs) {
        o.chase_first = now_us;
    }
    o.chase_last = now_us;
    if (now_us - o.chase_first >= kChaseHoldUs) {
        o.chase_until = now_us + kChaseKeepUs;
    }
}

bool Sync::EventPartner(std::uint64_t address, std::uint64_t now_us) const {
    const auto it = objects_.find(address);
    // Row 138(8): an actor our Link is in the area of (sensor_until) waits the same way.
    // Row 711: so does a townsperson our Link stands at (talk_until).
    return it != objects_.end() && (it->second.event_until > now_us || it->second.sensor_until > now_us ||
                                    it->second.talk_until > now_us || OwnerEventKeeps(it->second, now_us));
}

bool Sync::TalkClaim(std::uint64_t address, std::uint64_t now_us) const {
    const auto it = objects_.find(address);
    return it != objects_.end() && it->second.talk_until > now_us;
}

bool Sync::OwnerEventHolds(std::uint64_t address, std::uint64_t now_us) const {
    const auto it = objects_.find(address);
    return it != objects_.end() && OwnerEventKeeps(it->second, now_us);
}

bool Sync::OwnerEventKeeps(const Object& o, std::uint64_t now_us) {
    return o.owner_event_until > now_us && o.reacts && !o.npc && !o.fish && !IsBossOrPart(o.name);
}

bool Sync::AreaClaim(std::uint64_t address, std::uint64_t now_us) const {
    const auto it = objects_.find(address);
    return it != objects_.end() && it->second.sensor_until > now_us;
}

std::size_t Sync::AreaClaims(std::uint64_t now_us) const {
    return static_cast<std::size_t>(std::count_if(objects_.begin(), objects_.end(), [now_us](const auto& e) {
        return e.second.sensor_until > now_us;
    }));
}

std::uint8_t Sync::OwnerAt(std::uint64_t address) const {
    const auto it = objects_.find(address);
    return it == objects_.end() ? 0 : OwnerOf(it->second.id);
}

std::size_t Sync::EventPartners(std::uint64_t now_us) const {
    return static_cast<std::size_t>(std::count_if(objects_.begin(), objects_.end(), [now_us](const auto& e) {
        return e.second.event_until > now_us;
    }));
}

std::size_t Sync::EventPartnersOurs(std::uint64_t now_us) const {
    if (self_ == 0) {
        return 0;
    }
    return static_cast<std::size_t>(std::count_if(objects_.begin(), objects_.end(), [&](const auto& e) {
        return e.second.event_until > now_us && OwnerOf(e.second.id) == self_;
    }));
}

Sync::PartnerWhy Sync::EventPartnerWhy(const Object& o) const {
    // A boss or its part keeps its fight's owner, and runs our event here all the same: one with a brain through
    // CoopBossNative::SetEvent (row 130: its owner's motion waits meanwhile, CopiesRunningOwn), one without (Ganon's
    // Crystal) through ActsInOurEvent. A fish keeps the lure rules (issue 151).
    if (IsBossOrPart(o.name) || o.fish) {
        return PartnerWhy::none;
    }
    if (o.event_member.value_or(false)) {
        return PartnerWhy::member;
    }
    // design-pause-run-v2 phase 3 (appendix D2.2): the game left it out of the event (the gate refused its pause), so
    // with the world running its own AI acting says nothing about the event: never guessed in (own_ai, townsperson),
    // or every acting copy within kEventNpcM would be claimed (handed over) by each event.
    if (o.refused) {
        return PartnerWhy::none;
    }
    const bool near = player_ && Distance(o.position, *player_) <= kEventNpcM;
    // Its own AI acting: only an actor with one (an enemy, a guard, a townsperson), not a
    // world object another game moves (issue 194: those follow at once).
    if (!o.event_member && near && (o.reacts || o.guard || o.npc) && o.own_ai_at != 0 &&
        o.own_ai_at >= event_since_) {
        return PartnerWhy::own_ai;
    }
    if (o.npc && near) {
        return PartnerWhy::townsperson;
    }
    return PartnerWhy::none;
}

bool Sync::HeldByOurEvent(std::uint64_t address) const {
    const auto o = objects_.find(address);
    return in_event_ && o != objects_.end() && o->second.event_member.value_or(false);
}

bool Sync::CopyGoing(std::uint64_t address) const {
    if (const auto o = objects_.find(address); o != objects_.end() && o->second.copy_gone) {
        return true;
    }
    const auto bound = bound_.find(address);
    const auto d = bound != bound_.end() ? decided_.find(bound->second) : decided_.end();
    return d != decided_.end() && d->second.removed;
}

bool Sync::ActsInOurEvent(const Object& o) const {
    return in_event_ && o.event_member.value_or(false) && IsBossOrPart(o.name);
}

std::vector<Sync::Partner> Sync::EventPartnerList(std::uint64_t now_us) const {
    std::vector<Partner> out;
    for (const auto& [address, o] : objects_) {
        if (o.event_until <= now_us) {
            continue;
        }
        Partner p;
        p.address = address;
        p.name = o.name;
        p.owner = OwnerOf(o.id);
        p.why = o.event_why;
        if (player_) {
            p.metres = Distance(o.position, *player_);
        }
        out.push_back(std::move(p));
    }
    return out;
}

bool Sync::RestPlay(const Object& o, std::string_view name) {
    return o.reacts && !name.empty() && !o.rest_animation.empty() &&
           AnimationBase(name) == AnimationBase(o.rest_animation);
}

bool Sync::OwnerRests(const Object& o, std::string_view owner_anim, std::uint64_t now_us) {
    if (!o.reacts || o.npc || IsBossOrPart(o.name) || owner_anim.empty()) {
        return false;
    }
    if (IsLodAnimation(owner_anim)) {
        return true;  // its owner's Link is far: dormant at once (design-enemy-sync 22:13, answer (a))
    }
    return RestPlay(o, owner_anim) && o.owner_anim_since != 0 && now_us >= o.owner_anim_since &&
           now_us - o.owner_anim_since >= kOwnerRestUs;
}

std::string Sync::RestAnimationOf(std::uint64_t address) const {
    const auto it = objects_.find(address);
    return it != objects_.end() && it->second.reacts ? it->second.rest_animation : std::string();
}

bool Sync::GivesOwnPlayBack(std::string_view own, std::string_view rest) {
    return !own.empty() && (rest.empty() || AnimationBase(own) != AnimationBase(rest));
}

bool Sync::IsOwnAsk(std::string_view slot, std::string_view owner, std::string_view shown) {
    return !slot.empty() && AnimationBase(slot) != AnimationBase(owner) &&
           (shown.empty() || AnimationBase(slot) != AnimationBase(shown));
}

void Sync::NoteTakeover(std::uint64_t address, std::uint64_t now_us, std::string_view name) {
    const auto it = objects_.find(address);
    if (it == objects_.end()) {
        return;
    }
    Object& o = it->second;
    o.own_ai_at = now_us;  // row 97: any kind; read only while our event runs
    // Row 167: a copy whose own AI went back to the animation it rested in
    // (a dormant Armos' 'Wait' under its owner's newer one) has not woken for
    // our Link: no chase (RestPlay).
    if (RestPlay(o, name)) {
        return;
    }
    if (o.reacts || (o.guard && IsGuardReaction(name))) {
        o.took_over_at = now_us;
        o.took_over_name = std::string(name);
    }
}

void Sync::NoteOwnDeath(std::uint64_t address, std::uint64_t now_us, std::string_view name) {
    const auto it = objects_.find(address);
    if (it == objects_.end() || !IsDeathAnimation(name)) {
        return;
    }
    it->second.own_ai_at = now_us;  // row 97: its own AI acts
    MarkOwnDeath(it->second, name, now_us, self_);
}

void Sync::MarkOwnDeath(Object& o, std::string_view own, std::uint64_t now_us, std::uint8_t self) {
    if (!IsDeathAnimation(own)) {
        return;
    }
    o.own_death_at = now_us;  // issue 133: its own death here (LifelessKillHere)
    if (o.picture_die_at != 0) {
        return;
    }
    const auto owner = owners_.find(o.id);
    const std::string owners =
        owner == owners_.end() ? OwnerAnimationNow(o)
                               : OwnerAnimationLike(o, owner->second.player, now_us, [](std::string_view a) {
                                     return IsDeathAnimation(a);
                                 });
    const bool other = owner != owners_.end() && owner->second.player != 0 && owner->second.player != self;
    if (PictureDeathHere(o.name, o.life.has_value(), other, own, owners)) {
        o.picture_die_at = now_us;  // row 175: its own death runs here; the owner's animation waits
        o.picture_kill_due = true;
        o.picture_die = std::string(own);
    }
}

void Sync::StartPictureDeath(Object& o, std::uint64_t now_us, const char* why) {
    // Its own death animation (the one its game showed for a death here, else the owner's newest when that is a
    // death, else kPictureDie), played once over what it shows (Plays: the row 175 replay), and no owner's animation
    // over it. Deleted only kPictureDeathGraceUs on if its own death never ended it.
    std::string die = o.picture_die;
    if (die.empty() && !o.received.empty() && o.received.back().animation &&
        IsDeathAnimation(o.received.back().animation->name)) {
        die = o.received.back().animation->name;
    }
    if (die.empty()) {
        die = std::string(kPictureDie);
    }
    o.picture_die = std::move(die);
    o.picture_die_at = std::max<std::uint64_t>(now_us, 1);
    o.picture_kill_due = false;
    o.picture_cut = false;
    o.picture_replayed = o.animation && IsDeathAnimation(o.animation->name);  // dying here already: nothing to play
    if (o.dead_at == 0) {
        o.dead_at = std::max<std::uint64_t>(now_us, 1);
    }
    notes_.emplace_back(why + o.name);
}

void Sync::NoteOwnBrainWant(std::uint64_t address, std::uint64_t now_us) {
    const auto it = objects_.find(address);
    if (it == objects_.end() || !it->second.reacts) {
        return;  // (the brain path is the enemies')
    }
    Object& o = it->second;
    o.own_ai_at = now_us;  // row 97: its own AI acts (read while our event runs)
    o.brain_want_at = now_us;
}

// fix-gohma-one-starter-0152: the game that starts her door cutscene owns her to its end. The claim says nothing of our
// Link's place (it is no chase: no hold, no keep), so it ends with the cutscene, or once another game leads it. In her
// wait only: past it the server's row 303 rule does not hear it, and her fight is her owner's.
bool Sync::StarterClaims(Object& o, std::uint64_t now_us) {
    if (starter_.empty() && o.starter_claim_at == 0) {
        return false;  // (asked for every object of every walk)
    }
    const auto owner = owners_.find(o.id);
    const std::uint8_t by = owner == owners_.end() ? 0 : owner->second.player;
    const bool listed = std::find(starter_.begin(), starter_.end(), o.name) != starter_.end();
    if (o.starter_claim_at != 0 && by == self_) {
        notes_.emplace_back("bosses: " + o.name + ": claim given after " +
                            std::to_string((now_us - std::min(o.starter_claim_at, now_us)) / 1000) +
                            " ms: ours to the end of the cutscene our game started (fix-gohma-one-starter-0152)");
        o.starter_claim_at = 0;
    }
    const bool heard = !o.received.empty() && o.received.back().animation;
    const bool waits = !heard || coop::protocol::anim::IsPreBattle(o.received.back().animation->name);
    if (!listed || !IsBoss(o.name) || by == 0 || by == self_ || !waits) {
        if (o.starter_claim_at != 0) {
            notes_.emplace_back("bosses: " + o.name + ": claim over, not given: " +
                                (!listed ? std::string("our cutscene is over or another game leads it")
                                         : "she left her wait in player " + std::to_string(by) + "'s game") +
                                " (fix-gohma-one-starter-0152)");
        }
        o.starter_claim_at = 0;
        return false;
    }
    if (o.starter_claim_at == 0) {
        o.starter_claim_at = std::max<std::uint64_t>(now_us, 1);
        o.starter_claim_said = false;
        notes_.emplace_back("bosses: " + o.name + ": claim sent: our game started her door cutscene, she is player " +
                            std::to_string(by) + "'s (fix-gohma-one-starter-0152)");
    } else if (now_us >= o.starter_claim_at + kStarterRefusedUs && !std::exchange(o.starter_claim_said, true)) {
        notes_.emplace_back("bosses: " + o.name + ": claim refused so far (" +
                            std::to_string(kStarterRefusedUs / 1'000'000) + " s): the server keeps her with player " +
                            std::to_string(by) + " (fix-gohma-one-starter-0152)");
    }
    return true;
}

void Sync::NoteOwnFind(std::uint64_t address, std::uint64_t now_us) {
    const auto it = objects_.find(address);
    if (it == objects_.end() || !IsBoss(it->second.name)) {
        return;
    }
    Object& o = it->second;
    const bool waits = !o.received.empty() && o.received.back().animation &&
                       WaitsUnfoundOnCeiling(o.name, o.received.back().animation->name);
    if (!waits) {
        return;  // a fight's own other move: the owner's verbs drive it, nothing to claim
    }
    if (o.event_left_at != 0) {
        return;  // fix-gohma-second-in-0152: what our event left it in, not our Link (asked again once it waits)
    }
    if (o.own_find_at == 0 || now_us < o.own_find_at || now_us - o.own_find_at > kCeilingFindKeepUs) {
        notes_.emplace_back("bosses: " + o.name + ": our game's own AI found our Link while its owner's waits on "
                            "the ceiling: claimed for our game, its fight starts here (fix-gohma-start-0144)");
    }
    o.own_find_at = std::max<std::uint64_t>(now_us, 1);
}

std::vector<std::pair<std::uint64_t, std::string>> Sync::BossOwnerAnimations() const {
    std::vector<std::pair<std::uint64_t, std::string>> out;
    for (const auto& [address, o] : objects_) {
        const auto owner = owners_.find(o.id);
        if (IsBoss(o.name) && owner != owners_.end() && owner->second.player != 0 && owner->second.player != self_ &&
            !o.received_seed && !o.received.empty() && o.received.back().animation) {
            out.emplace_back(address, o.received.back().animation->name);
        }
    }
    return out;
}

std::optional<float> Sync::LureDistance(const proto::Vec3& at) const {
    std::optional<float> best;
    for (const proto::Vec3& lure : lures_) {
        if (!Finite(lure)) {
            continue;
        }
        const float d = Distance(at, lure);
        if (!best || d < *best) {
            best = d;
        }
    }
    return best;
}

void Sync::NoteDrift(std::uint64_t address, const proto::Vec3& put, const proto::Vec3& now,
                     std::uint64_t now_us) {
    if (!Finite(put) || !Finite(now)) {
        return;
    }
    const auto it = objects_.find(address);
    if (it == objects_.end() || !(it->second.reacts || it->second.fish)) {
        return;
    }
    Object& o = it->second;
    const auto owner = owners_.find(o.id);
    if (owner == owners_.end() || owner->second.player == 0 || owner->second.player == self_) {
        return;  // ours, or nobody's: the Mover does not place it
    }
    if (o.fish) {
        // Issue 151: our game's fish swims at our lure, or holds on it (a
        // bite). Another player's lure is a stand-in here that no fish sees.
        const auto before = LureDistance(put);
        const auto after = LureDistance(now);
        if (before && after && *after <= kLureReachM &&
            (*before - *after >= kLureStepM || *after <= kLureHookM)) {
            ChaseStep(o, now_us);
        }
        return;
    }
    if (!player_) {
        return;
    }
    auto distance = [this](const proto::Vec3& at) {
        float d2 = 0.0f;
        for (std::size_t i = 0; i < 3; ++i) {
            const float d = at[i] - (*player_)[i];
            d2 += d * d;
        }
        return std::sqrt(d2);
    };
    const float before = distance(put);
    const float after = distance(now);
    if (after <= kChaseReachM && before - after >= kChaseStepM) {
        ChaseStep(o, now_us);
    }
}

// design-child-ids-0142 phase 1: a fresh actor the walk found in a live maker's holder (Seen::child_slot) is that
// maker's child in that slot, in every game the same (maker id, holder, item). The owner's word for the slot binds
// our own actor there; our own maker's fill is shared with its slot; a copy maker's own fill waits kSlotWaitUs for
// the owner's word and is then deleted. A336: a child that stands here made by name (its maker came to our game later,
// or filled late) is that slot's child too: our maker's own actor takes its place, whoever owns either by now, so the
// maker holds the child everybody sees. A maker nobody owns yet, or one not in our walk: today's rules (none).
Sync::SlotCall Sync::SlotCallOf(std::uint8_t self, const Seen& s, std::uint64_t now_us, std::uint64_t& key,
                                std::optional<proto::ObjectSlot>& slot) {
    if (!child_slots_on_ || (s.hash != 0 && s.hash != kNoHash) || CoopChildProbe::IsEachGamesOwn(s.name)) {
        return SlotCall::none;
    }
    if (!s.child_slot) {
        // Its maker's holder is not done with a create: that slot may be this one's (a few walks, ChildSlots).
        return s.child_slot_pending ? SlotCall::hold : SlotCall::none;
    }
    const auto maker = objects_.find(s.child_slot->maker);
    if (maker == objects_.end()) {
        return SlotCall::none;
    }
    slot = proto::ObjectSlot{maker->second.id, s.child_slot->holder, s.child_slot->item};
    bool found = false;
    bool making = false;
    for (const auto& [k, d] : decided_) {
        if (d.removed || d.slot != slot || d.slot_bound) {
            continue;
        }
        if (being_made_.contains(k) && !queued_.contains(k)) {
            making = true;  // the director is at it: decided once its actor is here
            continue;
        }
        if (d.address != 0) {
            const auto stands = objects_.find(d.address);
            if (d.dead || d.name != s.name || stands == objects_.end() || stands->second.id != d.id ||
                stands->second.dead_at != 0 || (stands->second.life && *stands->second.life <= 0)) {
                continue;  // that one is dying: ours is a new child of the slot
            }
        }
        if (!found || d.got_us > decided_.at(key).got_us) {
            key = k;  // the newest word for the slot (a re-made child, IsAutoRecreate, is a new id in it)
            found = true;
        }
    }
    if (found) {
        return SlotCall::bind;
    }
    if (making) {
        return SlotCall::hold;
    }
    const std::uint8_t owner = OwnerOf(maker->second.id);
    if (owner == self) {
        slot_first_seen_.erase(s.address);
        return SlotCall::share;
    }
    const auto first = slot_first_seen_.try_emplace(s.address, now_us).first;
    if (now_us - first->second < kSlotWaitUs) {
        return SlotCall::hold;
    }
    if (owner == 0) {
        slot_first_seen_.erase(s.address);
        return SlotCall::none;
    }
    return SlotCall::refuse;
}

void Sync::Tick(const std::string& scene, std::uint8_t self, std::uint64_t now_us,
                const std::vector<Seen>& seen, std::vector<proto::Message>& send,
                std::vector<LifeWrite>& writes) {
    if (scene != scene_) {
        const std::string keep = scene;
        Reset();
        scene_ = keep;
        scene_since_ = now_us;
    }
    ++walk_;  // fix-527-boss K4 (MinionMakerJustLost)
    CountMost(now_us);  // design-copy-most-life-0142 P0
    // fix-brain-root-null-c9a58-0152: the owner with the other enemy left: ours is listed again.
    std::erase_if(other_kind_, [now_us](const auto& e) {
        return !e.second.dead && now_us >= e.second.heard_us + kEncounterStaleUs;
    });

    FreeSleepersOfOurs(self);

    // What this walk shows: new enemies get ids, known ones their life and
    // place; a drop of life on a copy we do not own is our hit.
    // A pickup taken elsewhere (taken_, from the last Apply) is hidden.
    std::map<std::uint64_t, const Seen*> now_seen;
    const std::vector<std::string_view>& rally_makers = rally_makers_;  // row 211: its attack goes on
    std::vector<const Seen*> fresh;
    std::set<std::uint64_t> hidden;
    {
        std::vector<std::uint64_t> takes;
        {
            std::lock_guard lock(inbox_mutex_);
            takes.swap(takes_in_);
        }
        // Takes that came while no walk ran are for actors made after them.
        const bool gap = !ticked_ || now_us < last_tick_us_ ||
                         now_us - last_tick_us_ > kTakeGapUs;
        // A taken Gold Skulltula stays taken whatever the gap: no copy of it
        // is made or kept (GoldTaken).
        for (const std::uint64_t hash : takes) {
            GoldTaken(CoopWorld::GoldPlacementOfKey(hash));
        }
        if (!gap) {
            for (const std::uint64_t hash : takes) {
                // The wait counts from the first take of a key: the chest's
                // key and its opened flag may come in different frames.
                if (const auto [t, added] = taken_.try_emplace(hash); added) {
                    t->second.since_us = now_us;
                }
            }
        } else if (!takes.empty()) {
            notes_.emplace_back(std::to_string(takes.size()) +
                                " keys written for others while no walk ran: nothing removed for them");
        }
        last_tick_us_ = now_us;
        ticked_ = true;
    }
    {  // every chest's animation, and when it changed (kChestOpeningUs)
        std::map<std::uint64_t, ChestAnimation> chests;
        for (const Seen& s : seen) {
            if (!s.name.starts_with("Obj_TBox_")) {
                continue;
            }
            ChestAnimation now{s.animation ? s.animation->name : std::string(), 0};
            now.seen_closed = now.name.find(kChestClosedIdle) != std::string::npos;
            if (const auto was = chest_animations_.find(s.address); was != chest_animations_.end()) {
                now.changed_us = was->second.name == now.name ? was->second.changed_us : now_us;
                now.seen_closed = now.seen_closed || was->second.seen_closed;
            }
            chests.emplace(s.address, std::move(now));
        }
        chest_animations_.swap(chests);
        std::erase_if(chest_shown_, [this](const auto& e) { return !chest_animations_.contains(e.first); });
    }
    {  // an obstacle gone from the walk ends no more, and a web gone burns no more
        std::set<std::uint64_t> here;
        for (const Seen& s : seen) {
            if (const auto e = endings_.find(s.address); e != endings_.end() && e->second.hash == s.hash) {
                here.insert(s.address);
            }
            if (IsWeb(s.name)) {
                here.insert(s.address);
                // fix-owner-deku-spider-web-0152: a web our own game burns (not one a take burns here), once:
                // the burner's half of the proof (its key then goes to the others, if the game writes it).
                if (s.animation && s.animation->name == kWebBurn && !endings_.contains(s.address) &&
                    own_web_burns_.insert(s.address).second) {
                    char key[24];
                    std::snprintf(key, sizeof key, "%#llx", static_cast<unsigned long long>(s.hash));
                    notes_.emplace_back(s.name + " " + key + ": burns in our game (its key goes to the others)");
                }
            }
        }
        std::erase_if(endings_, [&](const auto& e) {
            if (here.contains(e.first)) return false;
            if (!e.second.failed) {
                char text[96];
                std::snprintf(text, sizeof text, " %#llx: %s, gone after %.1f s",
                              static_cast<unsigned long long>(e.second.hash), CoopObstacleEnd::EndName(e.second.end),
                              static_cast<double>(now_us - e.second.since_us) / 1e6);
                notes_.emplace_back("obstacle ended natively: " + e.second.name + text);
            }
            return true;
        });
        std::erase_if(own_web_burns_, [&here](const std::uint64_t a) { return !here.contains(a); });
    }
    for (const Seen& s : seen) {
        if (s.hash != 0 && s.hash != kNoHash) {
            // Row 219: a listed one-time placement goes by its key whatever its actor now is (a seed's
            // swapped pickup, its one-time pot): CoopPickups::IsOneTime.
            if (const auto t = taken_.find(s.hash);
                t != taken_.end() && (RemovedWhenTaken(s.name) || CoopPickups::IsOneTime(s.hash) ||
                                       s.hash == CoopShopSale::kTreasurePrizeChest)) {
                // A chest has no near rule (issue 87): it is bound beside our
                // Link too, and shown open (below, issue 195).
                const bool chest = s.name.starts_with("Obj_TBox_");
                const bool beside = player_ && Finite(*player_) && Finite(s.position) &&
                                    CoopGuard::Near(player_, s.position, kTakeNearM);
                // The Treasure Chest Game's prize chest too: its game puts the Red Rupee chest in the same place
                // (fix-rando-once-gifts-0152), and it is never taken here while our Link is in an event (opens it).
                const bool obstacle =
                    !chest && (IsTakenObstacle(s.name) || s.hash == CoopShopSale::kTreasurePrizeChest);
                // fix-taken-obstacle-native-break-0152: a thing with an end of its own ends beside our Link too (the
                // Deku Tree's bridge falls under both players, as it does under one).
                const auto end = chest ? CoopObstacleEnd::End::none : CoopObstacleEnd::EndOf(s.name);
                const bool near = !chest && !obstacle && end == CoopObstacleEnd::End::none && beside;
                const bool in_window = t->second.ticks < kTakeBindTicks;
                const std::string animation = s.animation ? s.animation->name : std::string();
                const bool open = animation.find("Open") != std::string::npos;
                // Opening now: changed to an "Open" animation just before (never
                // a name alone: a closed chest's idle may have "Open" in it).
                bool opening = false;
                if (const auto c = chest_animations_.find(s.address); chest && open && c != chest_animations_.end()) {
                    opening = c->second.changed_us != 0 && now_us - c->second.changed_us <= kChestOpeningUs;
                }
                if (near && t->second.ticks < kTakeBindTicks && !t->second.near_said) {
                    t->second.near_said = true;
                    notes_.emplace_back(s.name + ": taken or opened in another game, left here: our Link is beside it");
                }
                if (!near && (in_window || obstacle) && t->second.addresses.insert(s.address).second) {
                    char key[24];
                    std::snprintf(key, sizeof key, "%#llx", static_cast<unsigned long long>(s.hash));
                    // fix-owner-deku-spider-web-0152: one line per case, so the owner's next log shows which held.
                    const bool native = end != CoopObstacleEnd::End::none && in_window &&
                                        (!in_sight_ || !Finite(s.position) || in_sight_(s.position));
                    if (native) {
                        Ending e;
                        e.end = end;
                        e.name = s.name;
                        e.hash = s.hash;
                        e.at = s.position;
                        e.since_us = now_us;
                        endings_.insert_or_assign(s.address, std::move(e));
                        if (end == CoopObstacleEnd::End::burst && s.life && s.life->life > 0) {
                            writes.push_back({s.address, 0, 0, {}});  // dead for its game too, not only asked to die
                        }
                    } else if (end != CoopObstacleEnd::End::none) {
                        t->second.late.insert(s.address);
                        notes_.emplace_back("obstacle removed (late): " + s.name + " " + key +
                                            (in_window ? ": out of our player's sight" : ": loaded after it was taken"));
                    }
                    if (!in_window) {
                        t->second.late.insert(s.address);
                        notes_.emplace_back(s.name + " " + key +
                                            ": taken in another game, loaded here later still standing (its game did "
                                            "not read the key): removed here");
                    } else if (obstacle && beside && !native) {
                        notes_.emplace_back(s.name + " " + key +
                                            ": taken in another game, removed here though our Link is beside it "
                                            "(an obstacle: nothing to take twice)");
                    }
                    if (chest) {
                        t->second.bound_animation[s.address] = animation;
                    }
                    if (chest && opening && beside) {
                        // Ours started opening just before the other's flag came,
                        // our Link beside it: both opened it at once. It stays;
                        // its content may count twice (a small key) and cannot be
                        // taken back here.
                        t->second.shown_open.insert(s.address);
                        notes_.emplace_back(s.name + " " + key +
                                            ": opened here and in another game at once (its content may count twice)");
                    } else if (chest && opening) {
                        // Away from our Link: its AI reacted to the shared flag.
                        t->second.shown_open.insert(s.address);
                        notes_.emplace_back(s.name + " " + key + ": opened in another game, shows open here");
                    } else {
                        notes_.emplace_back(s.name + " " + key +
                                            (chest    ? std::string(": opened in another game")
                                             : native ? std::string(": taken in another game, ends here by its own end (") +
                                                            CoopObstacleEnd::EndName(end) + ")"
                                                      : std::string(": taken or opened in another game, removed here")));
                    }
                }
                if (t->second.addresses.contains(s.address)) {
                    // A chest (issues 87, 195): shown open here, never removed.
                    if (chest) {
                        Taking& tk = t->second;
                        if (tk.shown_open.contains(s.address)) {
                            continue;
                        }
                        // Issue 195: never removed while it can be shown open.
                        // Its AI does not react to the shared flag while loaded
                        // (autotest logs: closed until our remove), so we play its
                        // own open idle on it (Plays, only over its closed idle).
                        if (!tk.show_failed.contains(s.address)) {
                            if (animation == kChestOpenIdle && !chest_shown_.contains(s.address)) {
                                // Made open already (its flag came before it
                                // was made): left so (the old rule removed these too).
                                tk.shown_open.insert(s.address);
                                notes_.emplace_back(s.name + ": opened in another game, already shows open here" +
                                                    ChestAlreadyOpenWhy(s, now_us));
                                continue;
                            }
                            const auto shown = chest_shown_.find(s.address);
                            if (shown == chest_shown_.end()) {
                                ChestShow show;
                                show.since_us = now_us;
                                show.opening = ChestOpening(s.name);
                                show.lid_done = show.opening.empty();
                                chest_shown_.emplace(s.address, show);
                                notes_.emplace_back(s.name + ": opened in another game, shown open here (" +
                                                    (show.opening.empty() ? std::string(kChestOpenIdle)
                                                                          : show.opening + ", then " + kChestOpenIdle) +
                                                    " played)");
                                continue;
                            }
                            if (!shown->second.lid_done) {
                                // deku-visuals-b: the lid opens first (its own
                                // opening command), then the open idle.
                                ChestShow& sh = shown->second;
                                if (animation == sh.opening) {
                                    if (sh.lid_seen_us == 0) {
                                        sh.lid_seen_us = now_us;
                                        notes_.emplace_back(s.name + ": the lid opens here ('" + sh.opening + "')");
                                    } else if (now_us - sh.lid_seen_us >= kChestLidUs) {
                                        sh.lid_done = true;
                                        sh.since_us = now_us;
                                        sh.idle_over = sh.opening + "|" + kChestClosedIdle;
                                    }
                                    continue;
                                }
                                if (animation != kChestOpenIdle &&
                                    (animation.empty() || animation.find(kChestClosedIdle) != std::string::npos)) {
                                    if (sh.lid_seen_us != 0 || now_us - sh.since_us < kChestLidTryUs) {
                                        continue;
                                    }
                                    // Its AS has no such command: the open idle at
                                    // once, with its own full try.
                                    sh.lid_done = true;
                                    sh.since_us = now_us;
                                    notes_.emplace_back(s.name + ": '" + sh.opening +
                                                        "' did not take here, open idle played");
                                } else {
                                    // The open idle (its AS went on by itself) or
                                    // another animation: as below.
                                    sh.lid_done = true;
                                    sh.since_us = now_us;
                                }
                            }
                            if (!shown->second.took && !shown->second.opening.empty() &&
                                animation == shown->second.opening) {
                                continue;  // the lid's end, before the open idle took
                            }
                            if (animation == kChestOpenIdle) {
                                if (!shown->second.took) {
                                    shown->second.took = true;
                                    notes_.emplace_back(s.name + ": opened in another game, shows open here");
                                }
                                continue;
                            }
                            if (animation.find(kChestClosedIdle) == std::string::npos && !animation.empty()) {
                                // Its own AI plays another: the play is not
                                // forced over that (PlayWish::only_over). Beside
                                // our Link: ours opens it again here.
                                chest_shown_.erase(shown);
                                tk.shown_open.insert(s.address);
                                if (beside) {
                                    ++chests_opened_twice_;
                                    notes_.emplace_back(s.name + ": opened here too after another game ('" +
                                                        animation + "', its content may count twice; " +
                                                        std::to_string(chests_opened_twice_) + " this session)");
                                } else {
                                    notes_.emplace_back(s.name + ": its own AI shows it open ('" + animation + "')");
                                }
                                continue;
                            }
                            if (shown->second.took) {
                                // Its AI put its closed idle back after it showed
                                // open (we play it again): the lid may flicker.
                                const unsigned n = ++shown->second.flicks;
                                if (n == 1 || n % 10 == 0) {
                                    notes_.emplace_back(s.name + ": closed idle back after it showed open, " +
                                                        std::to_string(n) + " walks (the lid may flicker)");
                                }
                                continue;
                            }
                            if (now_us - shown->second.since_us < kChestShowFailUs) {
                                continue;  // still to take
                            }
                            // Never showed open: the play does not take here.
                            // chest-lid-b (#195, players saw chests vanish):
                            // left closed, never removed. Its opened flag is
                            // shared, so it loads open the next time; opened
                            // here meanwhile, its count gain is taken back
                            // (below, as for a shown-open chest).
                            chest_shown_.erase(shown);
                            tk.show_failed.emplace(s.address, now_us);
                            notes_.emplace_back(s.name + ": could not be shown open here, left closed (opens from its "
                                                         "shared flag when it loads again)");
                            continue;
                        }
                        if (!animation.empty() && animation.find(kChestClosedIdle) == std::string::npos) {
                            // Left closed above, then something else plays. A late
                            // OpenWait, or the opening command within the lid's try
                            // after the give-up, is our own play taking late: shown
                            // open, never "opened twice" (that takes a count back).
                            // Anything else: its own AI opened it (our Link).
                            const auto failed = tk.show_failed.find(s.address);
                            const bool ours_late =
                                animation == kChestOpenIdle ||
                                (animation == ChestOpening(s.name) && failed != tk.show_failed.end() &&
                                 now_us - failed->second < kChestLidTryUs);
                            tk.shown_open.insert(s.address);
                            if (ours_late) {
                                notes_.emplace_back(s.name + ": opened in another game, shows open here (late)");
                            } else if (beside) {
                                ++chests_opened_twice_;
                                notes_.emplace_back(s.name + ": opened here too after another game ('" + animation +
                                                    "', its content may count twice; " +
                                                    std::to_string(chests_opened_twice_) + " this session)");
                            }
                        }
                        continue;  // a chest is never removed
                    }
                    // Issue 177: it ends by its own end first (EndAsks; a thaw's Melt through Plays). The world sync's
                    // break may have written its life 0 already: dying, it is not deleted for that.
                    if (const auto e = endings_.find(s.address); e != endings_.end() && !e->second.failed) {
                        Ending& ending = e->second;
                        const bool burn = ending.end == CoopObstacleEnd::End::burn;
                        const bool thaw = ending.end == CoopObstacleEnd::End::thaw;
                        if (ending.seen_us == 0 && ((burn && animation == kWebBurn) || (thaw && animation == kThaw))) {
                            ending.seen_us = now_us;
                            notes_.emplace_back(s.name + (burn ? ": burns here" : ": melts here"));
                            if (burn) {
                                notes_.emplace_back(CoopSeen::Web(s.name));  // proof line (#177), once per web
                            }
                        }
                        const std::uint64_t past = now_us - ending.since_us;
                        const bool melt = ending.end == CoopObstacleEnd::End::melt;
                        if (past < (burn && ending.seen_us == 0 ? kEndAskUs : melt ? kMeltEndUs : kEndUs)) {
                            continue;  // asked, or ending
                        }
                        ending.failed = true;
                        notes_.emplace_back(s.name + ": did not " + CoopObstacleEnd::EndName(ending.end) +
                                            " by itself here, removed as before");
                    }
                    // A falling floor or a web's parts removed late: their game may still send the fall.
                    if (CoopWorld::IsFallTaken(s.name) && now_us - t->second.since_us < kTakeFallUs) {
                        continue;
                    }
                    // Its own break where the game has one: life 0, then the
                    // delete only if it still stands (the review of breakables:
                    // a web just vanished in the other game).
                    const bool lives = s.life && s.life->life > 0 && CoopWorld::IsBreakable(s.name);
                    auto broke = t->second.broke_at.find(s.address);
                    if (lives && broke == t->second.broke_at.end()) {
                        writes.push_back({s.address, 0, 0, {}});
                        t->second.broke_at.emplace(s.address, now_us);
                        notes_.emplace_back(s.name + ": broken by its own break (life 0)");
                        continue;  // not shared, not sent, not deleted yet
                    }
                    if (broke != t->second.broke_at.end() && now_us - broke->second < kTakeBreakUs) {
                        continue;  // its break is playing
                    }
                    hidden.insert(s.address);
                    continue;  // gone for everyone: not shared, not sent
                }
            }
        }
        if (CoopDungeon::IsOwnLock(s.hash)) {
            continue;  // Ganondorf's chain: a shut one here would play another player's 'Open'
        }
        // Two reasons not to share it: row 212 (the fortress's carpenters are each game's own), and
        // fix-brain-root-null-c9a58-0152 (another enemy than its owner's here: our own game's).
        // (a Trial run's chest is shared though no chest is by its name: IsPropAt)
        if ((!IsShared(s.name) && !IsPropAt(s.address)) || IsOwnInScene(s.name, scene_) || OtherKindHere(s)) {
            // fix-area-ability-unshared-enemy-0152: no other game has it, so our item hit's cond rows are rolled here.
            if (s.own_hit && (s.hit_cause != 0 || !s.hit_of.empty())) {
                CoopRogueItemsOwner::Note(self, s.hit_cause, s.address, true, s.hit_of);
            }
            continue;
        }
        now_seen[s.address] = &s;
        const auto it = objects_.find(s.address);
        if (it == objects_.end()) {
            fresh.push_back(&s);
            continue;
        }
        Object& o = it->second;
        if (now_us > o.seen_at && now_us - o.seen_at < 500'000 && Finite(s.position)) {
            const float dt = static_cast<float>(now_us - o.seen_at) / 1e6f;
            for (std::size_t i = 0; i < 3; ++i) {
                o.velocity[i] = (s.position[i] - o.position[i]) / dt;
            }
            // gohma-drop-copy: the game put it elsewhere (Gohma at her event's start: 17.6 m in one walk). That is no
            // speed: a copy ran on with it, 35 m past her place and through the floor.
            if (SpeedSq(o.velocity) > kPlacedSpeedSq) {
                o.velocity = {};
            }
        } else {
            o.velocity = {};
        }
        o.seen_at = now_us;
        if (s.body) {
            o.body = s.body;  // (first seen before the game gave it its record: read since)
        }
        o.position = s.position;
        o.rotation = s.rotation;
        // Issue 150: a boss copy whose own game went into a stun the owner's
        // boss is not in (a seed in Gohma's eye takes no life). Its stun is
        // kept on screen like a hit reaction, and a DAMAGE of 0 asks the
        // server to hand the boss to us, whose boss is the stunned one.
        // Row 169: every walk while a stun begun here plays, it is the copy's own time (TakeOwnStuns); a stun the
        // copy began as the owner's is not, also in the walk or two it still plays after the owner's ended.
        // ai-stuns: a plain enemy's copy the same (a nut, boomerang or hookshot stun here takes no life): the
        // server hands it to us, the stunner, whose enemy is the stunned one. Only a boss goes to the boss table.
        bool own_stun = false;
        if (s.animation && IsStunFor(s.name, s.animation->name)) {
            const auto owner = owners_.find(o.id);
            // design-boss-copies-0152 P2: a boss copy still shows its owner's stun a little after the owner left it.
            const std::string owners =
                owner == owners_.end() ? std::string{}
                                       : OwnerAnimationLike(o, owner->second.player, now_us, [&s](std::string_view a) {
                                             return IsStunFor(s.name, a);
                                         });
            if (owner != owners_.end() && owner->second.player != 0 &&
                owner->second.player != self && !IsStunFor(s.name, owners) &&
                !UpFromDown(s.name, OwnerAnimationNow(o))) {
                // (One rule for both sides: a plain enemy's owner in its own Down or Fall is in no stun, so our
                // copy's own stun still asks; before, the boss rule read the owner's and kept the enemy there.)
                if (!(o.animation && IsStunFor(s.name, o.animation->name))) {
                    own_stun = true;
                    o.react_at = now_us;  // (its own reaction asks are no wake: kHitNoWakeUs)
                    // Not when another player's shot copy hit there: that stun is the thrower's (its game asks).
                    // Unless its game's own hit record says the hit was ours (issue 133): then the stun is ours.
                    const bool ours = (s.hit_ours && *s.hit_ours) ||
                                      (o.ours_hit_at != 0 && now_us >= o.ours_hit_at &&
                                       now_us - o.ours_hit_at <= kOurHitKeepUs);
                    const bool theirs = !ours && shot_hit_near_ && shot_hit_near_(s.position, now_us);
                    if (!theirs && (o.stun_at == 0 || now_us - o.stun_at >= kStunEveryUs)) {
                        o.stun_due = true;
                        // design-enemy-sync phase 4: the stun's hit record goes with it (the owner replays it if
                        // the enemy is not handed to us): this walk's own hit, else the one waiting for its fall.
                        if (s.own_hit && s.hit_record) {
                            o.stun_record = s.hit_record;
                            o.stun_cause = s.stun_cause;
                            o.stun_place = s.hit_at;  // fix-owner-boss-guest-stun-0152: where it landed
                        } else if (o.zero_hit_at != 0) {
                            o.stun_record = o.zero_hit_record;
                            o.stun_place = o.zero_hit_place;
                            o.stun_cause = o.zero_hit_cause;
                        }
                        o.zero_hit_at = 0;
                        o.zero_hit_record.reset();
                        o.zero_hit_place.reset();
                    }
                } else {
                    own_stun = o.own_stun;
                }
                if (own_stun && IsBossOrPart(s.name) && own_stuns_.size() < 64) {
                    own_stuns_.push_back(o.address);
                }
            }
        }
        o.own_stun = own_stun;
        o.animation = s.animation;
        StunGuessNotes(o, s, self, now_us);
        if (o.picture_die_at == 0 && s.animation) {
            MarkOwnDeath(o, s.animation->name, now_us, self);
        } else if (s.animation && IsDeathAnimation(s.animation->name)) {
            o.own_death_at = now_us;  // issue 133: its own death here (LifelessKillHere)
        }
        if (o.picture_die_at != 0 && o.picture_die_at != now_us && s.animation && !o.picture_replayed) {
            // Review of bd5fab5c: a cut-off death is played again once. Its death seen playing again after it was
            // cut ends the replay; a later other animation is its own (a finished death), never cut again.
            if (!IsDeathAnimation(s.animation->name)) {
                o.picture_cut = true;
            } else if (o.picture_cut) {
                o.picture_replayed = true;
            }
        }
        if (s.hit_ours && *s.hit_ours) {
            o.ours_hit_at = now_us;  // issue 133: its newest hit was ours (its game's own hit record)
        }
        if (s.own_hit) {
            o.own_hit_at = now_us;  // design-deku-scrubs-231-0144 (OwnHitWithin)
            o.struck_at = now_us;
        }
        o.slots = s.slots;
        o.anim_plays = s.anim_plays;  // design-boss-copy-smooth-0151 S1
        o.asleep = s.asleep;
        o.bsa = s.bsa;
        o.variants = s.variants;
        o.orders = s.orders;
        o.part_orders = s.part_orders;  // S4
        o.shooter = s.shooter;
        o.shooter_body = s.shooter_body;
        o.shot_fields = s.shot_fields;
        o.look_ik = s.look_ik;
        o.look = s.look;  // row 344
        o.status = s.status;  // design-enemy-status-looks P1
        o.rally_done = s.rally_done;
        o.boss_group = s.boss_group;
        o.no_hit = s.guard;  // design-boss-owner-model-0144 P2
        if (s.guard) {
            NoteOwnGuard(o.own_guard, now_us, (*s.guard & coop::protocol::object_guard::takes_no_hit) != 0);  // B-OPEN
            o.own_guard_read_us = now_us;
        }
        if (s.weak_bone) {
            o.weak_bone.Note(*s.weak_bone, now_us);
        }
        o.brain = s.brain;
        if (s.brain) {
            o.brain_in.reset();  // row 149: our own values are sent from here on
        }
        o.shots = s.shots;
        o.attacking = AttackWithRally(s, rally_makers);
        o.own_attack = s.own_attack;
        o.aims_at_other = s.aims_at_other;  // fix-owner-bounce-guard-0144
        o.aim_player = s.aim_player;
        o.aim_none = s.aim_none;
        o.parts_join = s.parts_join;  // 6a
        const bool rally_held = o.attacking.value_or(false) && !s.attacking.value_or(true);
        if (rally_held && !o.rally_held) {
            notes_.emplace_back(o.name + ": its own rally ball flies here: its attack goes on, no boss turn (row 211)");
        }
        o.rally_held = rally_held;
        if (s.event_member.value_or(false) && !o.event_member.value_or(false) && IsBossOrPart(o.name) &&
            OwnerOf(o.id) != 0 && OwnerOf(o.id) != self) {
            notes_.emplace_back(o.name + ": our event binds it: its owner's animation and place wait (ActsInOurEvent)");
        }
        o.event_member = s.event_member;  // row 97
        o.refused = s.refused;            // design-pause-run-v2 phase 3
        o.sensor_in_area = s.sensor_in_area;  // row 138(8)
        if (s.hit_at) {
            // (its life drop may be read a walk later than the hit id: kept kHitPlaceKeepUs for it)
            o.place_seen = s.hit_at;
            o.place_seen_at = now_us;
        }
        if (s.hit_record) {
            // Protocol 14 (every hit shows on every screen): the hit its damage step took. Our own on a copy goes
            // with our DAMAGE (as its place, kept kHitPlaceKeepUs for its drop); any our own enemy took (our hit,
            // a replay of a copy's) goes in its samples, so every copy's game takes that same hit.
            const auto own = owners_.find(o.id);
            if (own != owners_.end() && own->second.player != 0 && own->second.player == self) {
                o.hit_out = proto::ObjectHit{++o.hit_seq, *s.hit_record};
                o.hit_show_until = now_us + kHitShowUs;
            } else if (s.own_hit) {
                o.record_seen = s.hit_record;
                o.record_seen_at = now_us;
            }
        }
        if (s.own_hit && o.name == CoopGanonHelpers::kGanon &&
            s.stun_cause == static_cast<std::uint8_t>(proto::DamageCause::light_arrow)) {
            o.cause_seen = s.stun_cause;  // raid: a light arrow that takes life too is counted by his owner by its name
            o.cause_seen_at = now_us;
        }
        if (s.own_hit && (s.hit_cause != 0 || !s.hit_of.empty())) {
            // design-rogue-item-upgrades-0144 P2: our item's hit with a cond row of ours on it: on our own enemy our
            // owner path rolls it; on a copy its cause goes with our DAMAGE and the owner's game rolls it (a made
            // actor's hit, W3's hit_of, has no cause to send: our own enemies only).
            const auto own = owners_.find(o.id);
            if (own != owners_.end() && own->second.player != 0 && own->second.player == self) {
                CoopRogueItemsOwner::Note(self, s.hit_cause, o.address, true, s.hit_of);
            } else if (s.hit_cause != 0) {
                o.cause_seen = s.hit_cause;
                o.cause_seen_at = now_us;
            }
        }
        // A breakable's life can no longer be read once it has died (a crate
        // at 0 for one frame, then its life object is gone): read that as 0.
        std::optional<proto::ObjectLife> life = s.life;
        if (!life && o.breakable && o.life && *o.life > 0) {
            life = proto::ObjectLife{0, o.max};
        }
        if (life) {
            const std::int32_t fell = o.life && life->life < *o.life ? *o.life - life->life : 0;
            // fix-boss-refill-hits: a boss copy of another player's that stood below its owner's life before this
            // walk's fall because the owner's life rose (refill_behind: its refill or raise not taken here yet;
            // `loose`: a fall read before its step). Below it by our own hit the owner has not taken yet is not
            // behind: that cut is the owner's too.
            if (o.refill_behind && o.owner_life && o.life && *o.life + o.loose >= *o.owner_life) {
                o.refill_behind = false;  // (its game took the raise, or fell level some other way)
            }
            const auto behind_owner = owners_.find(o.id);
            const bool behind = o.refill_behind && IsBossOrPart(o.name) && behind_owner != owners_.end() &&
                                behind_owner->second.player != 0 && behind_owner->second.player != self &&
                                o.owner_life && o.life && *o.owner_life > *o.life + o.loose && o.dead_at == 0 &&
                                !o.death_given;
            // The game's own Life step said its hits (SetLifeEvents): those
            // are this game's, whatever else the life lost.
            const std::optional<std::int32_t> stepped =
                life_events_ ? std::optional<std::int32_t>(StepHits(o, fell, life->life, now_us, behind))
                             : std::nullopt;
            const std::int32_t held = OwedHeld(
                o, s.own_hit || (o.test_own_hit_until != 0 && now_us < o.test_own_hit_until), self, now_us);
            if (fell > 0 || stepped.value_or(0) > 0 || held > 0) {
                o.fight_until = now_us + kFightUs;
                // design-enemy-sync phase 4: a hit id seen before with its fall read now took life (no stun).
                o.zero_hit_at = 0;
                o.zero_hit_record.reset();
                o.zero_hit_place.reset();
                // (with step events: the part of the fall no step explained)
                std::int32_t drop = stepped ? o.step_rest : fell;
                o.step_rest = 0;
                if (stepped && *stepped > 0 && o.hurt_until != 0) {
                    // Our own hit while the owner's hurt is in flight: the
                    // life to reach is that much lower (the owner takes our
                    // hit too), so it is not written back up over it.
                    o.hurt_target = std::max(0, o.hurt_target - *stepped);
                }
                // Our game's own hit since the last walk (its Life component's last hit id moved to one we did
                // not replay; or the test's stand-in for it): a fall then is ours, not a replay landing late. A boss
                // copy's game refuses the owner's replayed hit (Gohma) and the next sample asks for it again, so
                // its replay waits all fight long: every hit of ours fell into the branches below and was never
                // sent (probe boss-handover 20261117-114108: 2 of A's 3 hits on Gohma's copy lost). Enemies (and
                // mid-bosses) lost a hit the same way inside kHurtWaitUs and kHurtLateUs.
                // fix-copy-asleep-hit-doubled-0144: what its Life step took of a change kept for it (the owner's fall,
                // given while its steps did not run) is the owner's, own hit read or not: booked first as the late
                // hurt landing (never our hit, never sent, the life to reach not lowered). A replayed record of ours
                // still in its Life component made the walk read an own hit at the wake: one owner's hit of 1 took
                // the copy 2 -> 1 -> 0 and DAMAGE 1 killed it in the owner's game too (keep-ip26-skulltula-double).
                if (fell > 0 && s.kept_taken > 0) {
                    const std::int32_t kept = std::min(fell, s.kept_taken);
                    const std::int32_t hurt = std::min(kept, o.hurt_left);
                    o.hurt_left -= hurt;
                    if (hurt > 0 && o.hurt_left == 0) {
                        o.hurt_until = std::min(o.hurt_until, now_us);  // checked below
                    }
                    o.late_left -= std::min(kept - hurt, o.late_left);
                    // (with step events KeepGiven's step_given may have taken it out of drop already: StepHits)
                    drop -= std::min(drop, std::max(0, kept - (stepped ? o.step_given_took : 0)));
                    ++kept_taken_;
                    notes_.emplace_back("its Life step took the kept change: " + std::to_string(kept) +
                                        " its owner's fall, not a hit of ours: " + o.name);
                }
                const bool own_hit = s.own_hit || (o.test_own_hit_until != 0 && now_us < o.test_own_hit_until);
                if (drop > 0 && own_hit && (o.hurt_left > 0 || (o.late_left > 0 && now_us < o.late_until))) {
                    // Our replay landing in the same walk (its id reached too, not refused) takes its part first:
                    // while it waits (hurt_left), or taken late after its wait (late_left), as the late branch
                    // below books it (put back unless the actor reacts, never sent as ours).
                    std::int32_t replay = 0;
                    if (s.replay_hit && o.hurt_left > 0) {
                        replay = std::min(drop, o.hurt_left);
                        o.hurt_left -= replay;
                        if (o.hurt_left == 0) {
                            o.hurt_until = std::min(o.hurt_until, now_us);  // checked below
                        }
                    } else if (s.replay_hit && o.late_left > 0 && now_us < o.late_until) {
                        replay = std::min(drop, o.late_left);
                        o.late_left -= replay;
                        if (!o.reacts) {
                            life->life += replay;
                            writes.push_back({o.address, life->life, 0, {}});
                        }
                        ++hurt_late_;
                    }
                    drop -= replay;
                    // With step events (patch 0007) this rest waits for its step (`loose`, below), and the step
                    // lowers hurt_target when it comes (top of this block): not lowered here too, or one hit took it
                    // down twice.
                    if (o.hurt_until != 0 && !stepped) {
                        // The owner takes our hit too: the life to reach is that much lower (as with a stepped
                        // hit above), so neither the replay's wait nor its end writes it back up over our hit.
                        o.hurt_target = std::max(0, o.hurt_target - drop);
                    }
                    o.test_own_hit_until = 0;
                    ++own_hits_kept_;
                    notes_.emplace_back("our own hit while a replay waited: " + std::to_string(drop) +
                                        " counted as ours (not the replay): " + o.name);
                }
                if (drop == 0) {
                    // (all of it the game's own hits)
                } else if (own_hit) {
                    // (counted above: falls through to the hit below)
                } else if (o.hurt_left > 0) {
                    // Our own hurt landing (or the game taking more for it):
                    // not a hit of ours.
                    o.hurt_left = std::max(0, o.hurt_left - drop);
                    if (o.hurt_left == 0) {
                        if (life->life == o.hurt_target) {
                            ++hurt_taken_;
                        }
                        o.hurt_until = std::min(o.hurt_until, now_us);  // checked below
                    }
                    drop = 0;
                } else if (o.late_left > 0 && now_us < o.late_until) {
                    // The game took a hurt late (after its wait): no hit of
                    // ours. An enemy keeps the life its game took (never
                    // written up: the native rule); anything else is put back.
                    const std::int32_t back = std::min(drop, o.late_left);
                    o.late_left -= back;
                    drop -= back;
                    if (!o.reacts) {
                        life->life += back;
                        writes.push_back({o.address, life->life, 0, {}});
                    }
                    ++hurt_late_;
                }
                if (stepped) {
                    // A fall nothing explains waits for its step (the walk
                    // may read the life before the event is drained); one
                    // that never comes counts as a hit after kStepWaitUs.
                    if (drop > 0) {
                        o.loose += drop;
                        o.loose_until = now_us + kStepWaitUs;
                    }
                    drop = *stepped;
                }
                drop += held;  // (never part of a fall: no replay, no wait above can have it)
                const auto owner = owners_.find(o.id);
                // Whose hit (issue 133): on a copy, a drop whose newest hit record names our Link or one of our
                // own projectiles is our hit, even beside a copy's blast (else it was never sent: a lost kill).
                // The owner's own enemy keeps the blast credit below (the thrower's DAMAGE comes for it).
                const bool our_hit = owner != owners_.end() && owner->second.player != 0 &&
                                     owner->second.player != self && o.ours_hit_at != 0 &&
                                     now_us >= o.ours_hit_at && now_us - o.ours_hit_at <= kOurHitKeepUs;
                if (drop > 0 && !our_hit && blast_near_ && owner != owners_.end() &&
                    owner->second.player != 0 && blast_near_(s.position, now_us)) {
                    // A projectile copy went off here: the owner's own bomb
                    // makes this hit in its game.
                    ++blast_drops_;
                    if (owner->second.player == self) {
                        if (o.damage_debit > 0 && now_us < o.debit_until) {
                            // The thrower's DAMAGE came first: this is the
                            // same hit again. Put it back.
                            // (an enemy keeps what its game took: never written up)
                            const std::int32_t back = std::min(o.damage_debit, drop);
                            o.damage_debit -= back;
                            drop -= back;
                            if (!o.reacts) {
                                life->life += back;
                                writes.push_back({o.address, life->life, 0, {}});
                            }
                        }
                        if (drop > 0) {
                            if (now_us >= o.blast_until) {
                                o.blast_credit = 0;
                            }
                            o.blast_credit += drop;
                            o.blast_until = now_us + kBlastCreditUs;
                        }
                    }
                    drop = 0;
                }
                // design-enemy-status-looks P1 (no double damage): a copy wearing a condition we started takes the
                // condition's own ticks in our game (BurnContinuousDamage, FrozenDamage); its owner's game takes its
                // own and sends them in its samples. A drop with no new hit record of ours (none this walk, none
                // waiting for its fall) is such a tick: not sent; the owner's life comes back with the samples.
                if (drop > 0 && o.status_worn && !s.own_hit && !our_hit &&
                    !(o.record_seen && now_us - o.record_seen_at <= kHitPlaceKeepUs)) {
                    status_ticks_ += static_cast<std::size_t>(drop);
                    drop = 0;
                }
                // Another game's, or nobody's yet (kept until the owner is
                // known: an enemy hit the moment it loaded, issue 133).
                const bool ours = owner != owners_.end() && owner->second.player == self;
                if (ours) {
                    o.place_seen.reset();  // our own boss's hit: nothing to send
                    o.record_seen.reset();
                }
                if (drop > 0 && !ours) {
                    o.struck_at = now_us;
                    if (o.hit_sum == 0) {
                        o.hit_since = now_us;
                        o.hit_place.reset();
                        o.hit_record.reset();
                        o.hit_cause = 0;
                    }
                    o.hit_sum += drop;
                    if (o.place_seen && now_us - o.place_seen_at <= kHitPlaceKeepUs) {
                        o.hit_place = o.place_seen;  // our own hit on our copy (a boss): where it landed
                    }
                    o.place_seen.reset();
                    if (o.record_seen && now_us - o.record_seen_at <= kHitPlaceKeepUs) {
                        o.hit_record = o.record_seen;  // protocol 14: the newest of our hits summed now
                    }
                    o.record_seen.reset();
                    if (o.cause_seen != 0 && now_us - o.cause_seen_at <= kHitPlaceKeepUs) {
                        o.hit_cause = o.cause_seen;  // design-rogue-item-upgrades-0144 P2: in our DAMAGE's cause
                    }
                    o.cause_seen = 0;
                    if (life->life <= 0 && o.killed_at == 0) {
                        o.killed_at = now_us;  // our hit took it: a resend may follow
                        o.resent = 0;
                    }
                    // Its own game reacts to the hit now: its reaction asks are no wake (kHitNoWakeUs). The
                    // owner's animation and look are not held back for it (design-enemy-sync phase 4): the reaction
                    // shown is the owner's, to our DAMAGE.
                    o.react_at = now_us;
                }
            }
            // guest-stun-2: also by its damage type. Other players' boomerang and hookshot copies hit nothing here
            // (model-only); shot_hit_near_ knows only shots that ended in a hit, so it does not guard against those two.
            const bool by_type = s.own_hit && s.type_cause != 0 && !(shot_hit_near_ && shot_hit_near_(s.position, now_us));
            const bool ours_hit = (s.hit_ours && *s.hit_ours) || (s.boss_hit_ours && *s.boss_hit_ours) || by_type;
            if (s.own_hit && ours_hit) {
                NoteOwnFlinch(o, life->life, now_us);  // design-sync-all-0152 S4
                // design-boss-target-steer-0142 P2: our Link hit it. A boss's own field too (hit_ours is reset for
                // bosses): with hit_ours alone only the other players' hits counted. (Board: our steady clock.)
                CoopBossAim::TheBoard().HitBy(o.address, 0, CoopEvery::NowUs());
                if (o.name.starts_with("Enemy_") || IsBossOrPart(o.name)) {
                    ++CoopDeeds::Tally().hits;  // the dungeon report card
                }
            }
            // boss-group-hits: a hit on a boss copy that names nobody of ours (an eaten bomb's blast) is ours when a
            // shot or bomb of ours ended at him within kUnreadHitUs of it: said to the owner as any other of ours.
            if (IsBossOrPart(o.name)) {
                if (s.own_shot_end) o.own_shot_end_at = std::max<std::uint64_t>(now_us, 1);
                if (s.own_hit && !ours_hit && fell == 0 && held == 0) {
                    o.unread_hit_at = std::max<std::uint64_t>(now_us, 1);
                    o.unread_hit_record = s.hit_record;
                    o.unread_hit_place = s.hit_at;
                }
            }
            const bool late_ours = o.unread_hit_at != 0 && o.own_shot_end_at != 0 && now_us - o.unread_hit_at <= kUnreadHitUs &&
                                   now_us - o.own_shot_end_at <= kUnreadHitUs &&
                                   !(shot_hit_near_ && shot_hit_near_(s.position, now_us)) &&
                                   CoopBossFights::TheFights().On(o.name);  // (option off: the old reading)
            if (((s.own_hit && ours_hit) || late_ours) && fell == 0 && stepped.value_or(0) == 0 && held == 0 &&
                o.zero_hit_at == 0) {
                // design-enemy-sync phase 4 (step 1, N4): our game's own hit on a copy of another player's plain
                // enemy (its Life's record id moved, our Link or one of our shots its attacker) and no fall: a stun
                // (a nut, the boomerang, the hookshot). Its own reaction is refused or put back (the gate, the
                // Mover); the owner's game makes the stun. Waits kZeroHitWaitUs for a fall read late.
                // fix-boss-guest-hit-kd-0151: a boss or part the same (Seen::boss_hit_ours). Phase 6 made a boss
                // copy's own hit a stamp only (NoteOwnHit: no own time), so its AI's weak-point interrupt never
                // runs here, its stun never plays and the old DAMAGE 0 (its own stun's) never went out: a
                // non-owner's bomb in King Dodongo's mouth, seed in Gohma's eye, hit on Barinade's or Bongo Bongo's
                // part reached nobody (rc-0151-2 guest: 4 bombs eaten, 0 stuns said). Now its hit record goes to
                // the owner (the server keeps the stun there: boss_stun_to_owner, stun_stays), whose game replays it
                // in its own AI (ReplayStuns): the weak-point interrupt and chance time run there, every copy follows.
                // review-fix-boss-guest-hit-kd-0151: a hit its Life step held (a copy at 1: OwedHeld above) took life
                // and went as that DAMAGE: no stun too (its owner would run the same record twice).
                const auto own = owners_.find(o.id);
                // fix-ironknuckle-sit-0144: a knuckle on its throne ('Sit', and its 'StandUp' off it) takes no life
                // from any hit; that is no stun. Said as one, every sword hit of every player on the seated one
                // handed it to the hitter (bubba000 1215-185830 longshot_log.1.txt:34671-35184: P2, P3, P4 and the
                // host by turns, each for well under a second), so no game kept it long enough to stand it up.
                const std::string_view own_anim = o.animation ? std::string_view(o.animation->name) : std::string_view();
                const std::string_view owner_anim = !o.received.empty() && o.received.back().animation
                                                        ? std::string_view(o.received.back().animation->name)
                                                        : std::string_view();
                const bool seated = SeatedTakesNoHit(o.name, own_anim) || SeatedTakesNoHit(o.name, owner_anim);
                if (seated && own != owners_.end() && own->second.player != 0 && own->second.player != self) {
                    notes_.emplace_back("N4: a hit of ours on the copy of " + o.name +
                                        " on its throne took no life: no stun, nothing said (its owner stands it up)");
                } else if (own != owners_.end() && own->second.player != 0 && own->second.player != self && o.reacts &&
                           !o.guard && !o.npc) {
                    o.zero_hit_at = std::max<std::uint64_t>(now_us, 1);
                    const bool read = s.own_hit && ours_hit;
                    o.zero_hit_record = read ? s.hit_record : o.unread_hit_record;
                    // fix-owner-boss-guest-stun-0152: and where it landed (a boss's or part's: Seen::hit_at, read
                    // by NewOwnHitAt for a hit that took no life too), so the owner's replay hits the weak point.
                    o.zero_hit_place = read ? s.hit_at : o.unread_hit_place;
                    o.zero_hit_cause = !read ? std::uint8_t{0} : s.stun_cause != 0 ? s.stun_cause : s.type_cause;
                }
                o.unread_hit_at = o.own_shot_end_at = 0;
            } else if (s.own_hit && !ours_hit && fell == 0 && held == 0 && IsBossOrPart(o.name) && !o.stun_due &&
                       !(shot_hit_near_ && shot_hit_near_(s.position, now_us)) &&
                       (o.not_ours_said_at == 0 || now_us - o.not_ours_said_at >= kStunEveryUs)) {
                // fix-boss-stun-0152 (3.7): cause guess E (a bomb or boomerang of ours not read as ours). Not when
                // another player's shot copy hit there (that hit is the thrower's) or this walk's own stun goes out.
                const auto own = owners_.find(o.id);
                if (own != owners_.end() && own->second.player != 0 && own->second.player != self) {
                    o.not_ours_said_at = std::max<std::uint64_t>(now_us, 1);
                    notes_.emplace_back("boss stun guess E: a hit on our copy of " + o.name +
                                        " took no life and is not read as ours (no Link or shot of ours its "
                                        "attacker: " +
                                        (s.hit_by.empty() ? std::string("not read") : s.hit_by) + "; " +
                                        HitWords(s.hit_record) + "): no stun said to its owner P" + std::to_string(own->second.player));
                }
            }
            o.life = life->life;
            o.max = life->max;
            if (life->life > 0) {
                o.killed_at = 0;  // alive again: a later kill is a new one
            }
            if (life->life > 0) {
                o.walk_alive = true;  // fix-discord-u16-b1-3
                o.walk_zero_at = 0;
            } else if (o.walk_alive && o.walk_zero_at == 0) {
                o.walk_zero_at = std::max<std::uint64_t>(now_us, 1);
            }
            if (o.kill_given_until != 0) {
                const auto own = owners_.find(o.id);
                if (now_us >= o.kill_given_until || own == owners_.end() || own->second.player != self) {
                    o.kill_given_until = 0;
                } else if (life->life <= 0) {
                    o.kill_given_until = 0;
                    DeadByWrite(o, own->second.epoch, now_us, send, "a kill our game took after its wait");
                }
            }
        }
    }
    for (auto& [hash, taking] : taken_) {
        if (taking.ticks < kTakeBindTicks) {
            ++taking.ticks;  // actors loaded after this knew the key
        }
    }
    hidden_ = std::move(hidden);
    // Gone only when two walks in a row miss it: an actor drops out of the
    // list for a moment when it is lifted or changes hands.
    NoteBroodDeaths(now_seen);  // row 172: before any leave of a split enemy is judged
    NoteThrones();  // design-boss-softlocks-0144 P3: before a dead knuckle leaves objects_
    std::vector<Object> gone;
    for (auto it = objects_.begin(); it != objects_.end();) {
        if (now_seen.contains(it->first)) {
            it->second.missed = 0;
            ++it;
            continue;
        }
        // (the game's own delete request was seen for it: no second walk needed)
        const bool deleted = it->second.deleted_until != 0 && now_us < it->second.deleted_until;
        if (++it->second.missed < kMissedWalks && !deleted) {
            ++it;
            continue;
        }
        // Our rolled enemy is gone (killed, or the game took it away): the
        // others delete their copies.
        const Object& o = it->second;
        if (o.body && o.id.kind == proto::ObjectKind::placed && !deleted) {
            const bool dead = (o.life && *o.life <= 0 && ZeroIsDeath(o)) ||
                              (o.animation && IsDeathAnimation(o.animation->name));
            slept_[o.address] = {*o.body, o.id, o.name, dead};
        }
        const auto owner = owners_.find(o.id);
        if (PropKind(o.id) != CoopRogueProp::Kind::none && owner != owners_.end() && owner->second.player != 0 &&
            owner->second.player != self && !o.prop_told) {
            // Broken here first (our hit goes to its owner): the owner's word on who broke it comes after (PropRemoved).
            PropGone g = PropLeft(o, self);
            if (!BrokeAlone(o, g) || !RemakeProp(o, now_us)) {
                if (props_left_.size() >= kPropsLeftMax) props_left_.erase(props_left_.begin());
                props_left_[o.id] = std::move(g);
            }
        }
        if (PropKind(o.id) != CoopRogueProp::Kind::none && owner != owners_.end() && owner->second.player == self) {
            PropGone g = PropLeft(o, self);
            props_gone_.push_back(g);
            if (o.id.maker != self) {
                // Handed to us (its maker left, or we stood nearer): gone for everyone, and our copy is not made again.
                SayPropEnded(g, owner->second.epoch, send);
                owners_.erase(owner);
                it = objects_.erase(it);
                continue;
            }
        }
        // churn-b: alive, no delete request, a placed id with an owner: away, not gone.
        if (delete_events_ && !deleted && o.id.kind == proto::ObjectKind::placed && owner != owners_.end() &&
            owner->second.player != 0 && o.dead_at == 0 && !o.dead_said && !(o.life && *o.life <= 0 && ZeroIsDeath(o)) &&
            !(o.animation && IsDeathAnimation(o.animation->name)) && !IsHatchingEgg(o.name) &&
            !bound_.contains(o.address) && !o.copy_gone && !(IsAnnounced(o.name) && gold_taken_.contains(o.id.value))) {
            // (a split enemy off the walk at life 0 is judged again when its brood dies: split)
            // (skulltula-0118: a taken Gold Skulltula is never away: Flush says it dead)
            away_.push_back({o.id, o.address, now_us + kAwayKeepUs, o.name, o.position, now_us,
                             SplitsAtZero(o.name) && o.life && *o.life <= 0, false, false});
            ++entry_counts_.away;  // fix-527-boss phase 1
            it = objects_.erase(it);
            continue;
        }
        // enemy-left-0116: ours, deleted by the game itself with no death read
        // (a read one goes through Flush as dead): gone for good, told after
        // kLeftWaitUs (Left), listed till then.
        if (deleted && it->second.game_deleted && o.dead_at == 0 && !o.dead_said && !o.fish &&
            !(o.life && *o.life <= 0 && ZeroIsDeath(o)) && !(o.animation && IsDeathAnimation(o.animation->name)) &&
            LeavesForGood(self, o.id, o.name, o.address, o.position)) {
            left_.push_back({o.id, o.address, now_us, o.position, o.name});
            // skulltula-0118 follow-up: a copy the director made that is ours
            // now (its maker's one left, the server handed it to us) ends here
            // too: never made again with nobody left to end it.
            if (const auto bound = bound_.find(o.address); bound != bound_.end()) {
                if (const auto d = decided_.find(bound->second); d != decided_.end()) {
                    d->second.removed = true;
                    d->second.dead = true;
                }
            }
            it = objects_.erase(it);
            continue;
        }
        if (o.id.kind == proto::ObjectKind::made && o.id.maker == self && owner != owners_.end() &&
            owner->second.player == self) {
            proto::ObjectRemove r;
            r.id = o.id;
            r.epoch = owner->second.epoch;
            r.reason = o.life && *o.life <= 0 ? proto::RemoveReason::dead : proto::RemoveReason::gone;
            r.position = o.position;
            send.emplace_back(r);
            if (r.reason == proto::RemoveReason::dead && rogue_ids_.contains(o.id) && rogue_dead_.insert(o.id).second) {
                rogue_deaths_.push_back({o.id, o.name, o.position});   // (Trial of Courage P1: a kill of the run)
            }
            if (rogue_ids_.contains(o.id)) {
                rogue_ended_.insert(o.id);  // (field arena F2: RogueCounts)
            }
            // larvae-return: one the director made for us (we made it once, left, came back and own it again) ends
            // here too: said gone, it is never made again.
            for (auto& [key, d] : decided_) {
                if (d.id == o.id) {
                    d.removed = true;
                    d.dead = true;
                }
            }
            if (IsHatchingEgg(o.name) && r.reason == proto::RemoveReason::gone &&
                !(o.animation && IsDeathAnimation(o.animation->name))) {
                EndMadeEgg(self, o, owner->second.epoch, now_us, send, false);  // (its remove just went)
            }
            owners_.erase(owner);
        } else {
            // boss-larva-0116: another game laid it, its group's owner handed
            // it to us with the boss: ours to end as its owner.
            if (IsHatchingEgg(o.name) && o.id.kind == proto::ObjectKind::made && owner != owners_.end() &&
                owner->second.player == self && !(o.life && *o.life <= 0) &&
                !(o.animation && IsDeathAnimation(o.animation->name))) {
                EndMadeEgg(self, o, owner->second.epoch, now_us, send, true);
            }
            // gohma-larva: an egg we own left alive. Hatched (a hatchling
            // already came out of it): the others end their copy now. Else
            // its hatchling may still come (eggs_).
            if (IsHatchingEgg(o.name) && o.id.kind == proto::ObjectKind::placed && owner != owners_.end() &&
                owner->second.player == self && !(o.life && *o.life <= 0) &&
                !(o.animation && IsDeathAnimation(o.animation->name))) {
                if (o.hatched) {
                    proto::ObjectRemove r;
                    r.id = o.id;
                    r.epoch = owner->second.epoch;
                    r.reason = proto::RemoveReason::gone;
                    r.position = o.position;
                    send.emplace_back(r);
                } else if (Object* sibling = HatchedSibling(self, o.position); sibling != nullptr) {
                    // gohma-sync (issue 178, review of gohma-larva): the
                    // larva came while this egg was still listed and was
                    // matched to a sibling egg near it, which is still here.
                    // This one is the egg that hatched: ended now, and the
                    // sibling may match its own larva later.
                    sibling->hatched = false;
                    proto::ObjectRemove r;
                    r.id = o.id;
                    r.epoch = owner->second.epoch;
                    r.reason = proto::RemoveReason::gone;
                    r.position = o.position;
                    send.emplace_back(r);
                    notes_.emplace_back("hatched here (its sibling egg was matched first): " + o.name);
                } else {
                    eggs_.push_back({o.id, owner->second.epoch, o.position, now_us});
                }
            }
            // boss-sync-2: a copy of another game's egg left alive: our game
            // may have hatched it (CopyHatch).
            if (IsHatchingEgg(o.name) && owner != owners_.end() && owner->second.player != self &&
                o.dead_at == 0 && !(o.life && *o.life <= 0) &&
                !(o.animation && IsDeathAnimation(o.animation->name))) {
                copy_eggs_.push_back({o.id, owner->second.epoch, o.position, now_us});
            }
            // A decided copy the director made left our walk. Dead: not made
            // again. Otherwise it went by itself (issue 124: a Stalchild copy
            // sank into the ground while the decider's one still fights); the
            // director makes it again, and the new one gets the create wait.
            for (auto& [key, d] : decided_) {
                if (d.address == o.address && d.id == o.id && !d.removed) {
                    // boss-larva-0116: a copy egg that left alive hatched here
                    // (our game's own AI). Made again, it would stand as an egg
                    // on our screen while the other games have its larva; the
                    // owner's hatchling comes as its OBJECT_SPAWN.
                    d.dead = d.dead || (o.life && *o.life <= 0) ||
                             (o.animation && IsDeathAnimation(o.animation->name)) || IsHatchingEgg(o.name);
                    d.address = 0;
                    d.got_us = now_us;
                }
            }
            gone.push_back(std::move(it->second));
        }
        it = objects_.erase(it);
    }
    Flush(self, now_us, gone, send);
    // Off our walk: its owner is forgotten with it (see OBJECT_OWNER in
    // Apply). Another actor with the same placed id still here keeps it.
    for (const Object& o : gone) {
        if (o.id.kind == proto::ObjectKind::placed &&
            std::none_of(objects_.begin(), objects_.end(),
                         [&o](const auto& e) { return e.second.id == o.id; })) {
            owners_.erase(o.id);
        }
    }
    for (auto& [key, d] : decided_) {
        // Row 348 (review c123-28): our deleted twin left the walk. The record stays used (it stood for one), but no
        // longer names that address: a later actor of ours there is a new one.
        if (d.twin != 0 && d.twin != kTwinRetired && !now_seen.contains(d.twin)) {
            d.twin = kTwinRetired;
        }
    }
    // design-child-ids-0142 phase 1: our own actor bound to a slot left the walk. While the owner's child lives, the
    // director makes it by name now (Creates); a held fill that left is forgotten.
    for (auto it = slot_bound_.begin(); it != slot_bound_.end();) {
        const auto d = decided_.find(it->second);
        const bool wanted = d != decided_.end() && !d->second.removed;
        // Missed by one walk only (still in objects_, as every other actor above): it is that child until two miss it,
        // else the director made a second one beside it.
        // (A310: one its owner removed that our event is with, the same: it waits for the event's end.)
        if (now_seen.contains(it->first) || (wanted && objects_.contains(it->first)) || HeldByOurEvent(it->first)) {
            ++it;
            continue;
        }
        if (wanted) {
            if (d->second.replaced) {
                // A336: the one made by name may still stand: it counts again at once, no new wait for our maker.
                d->second.got_us = now_us - std::min(now_us, kSlotWaitUs);
            }
            d->second.slot_bound = false;
            d->second.slot_filled = true;
            d->second.replaced = false;
            d->second.address = 0;
        }
        it = slot_bound_.erase(it);
    }
    std::erase_if(slot_replaced_, [&now_seen](const std::uint64_t a) { return !now_seen.contains(a); });
    std::erase_if(slot_first_seen_, [&now_seen](const auto& e) { return !now_seen.contains(e.first); });
    std::erase_if(word_dead_, [&now_seen](const std::uint64_t a) { return !now_seen.contains(a); });
    // fix-onframe-map-key-0144 (row 1558, 'CoopHook::OnFrame threw (invalid map<K, T> key)'): a removed record is
    // done only when no actor standing for it is in this walk: its own address, or a copy the director bound to it
    // (Bind, this frame). d.address is set by the walk below, and never once removed, so a copy made this frame (or
    // re-made at a new address after a give-up) whose maker's OBJECT_REMOVE or token take came first had d.address 0
    // or its old one: the record went here while bound_ still named it, and decided_.at(bound) below threw, ending
    // the frame's co-op work. Kept, the copy is skipped below as being deleted; it goes with the walk that lost it.
    std::set<std::uint64_t> bound_here;  // decided keys with a bound copy in this walk
    for (const auto& [address, key] : bound_) {
        if (now_seen.contains(address)) bound_here.insert(key);
    }
    for (auto it = decided_.begin(); it != decided_.end();) {
        // A copy removed by its maker and no longer on our list is done.
        const bool left = (it->second.address == 0 || !now_seen.contains(it->second.address)) &&
                          !bound_here.contains(it->first);
        // (A310: one missed walk is no leave while our event is with it: the director deletes a copy not listed.)
        if (!it->second.removed || !left || HeldByOurEvent(it->second.address)) {
            ++it;
            continue;
        }
        // bound_ and slot_bound_ never name a key decided_ lost (Bind only binds kept ones; this keeps them in step).
        const std::uint64_t key = it->first;
        // (A310: its object may stay some walks more: it is no actor of ours, nor away)
        if (const auto o = objects_.find(it->second.address); o != objects_.end() && o->second.id == it->second.id) {
            o->second.copy_gone = true;
        }
        std::erase_if(bound_, [key](const auto& e) { return e.second == key; });
        std::erase_if(slot_bound_, [key](const auto& e) { return e.second == key; });
        it = decided_.erase(it);
    }
    decider_ = DeciderOf(self, now_us);
    std::erase_if(eggs_, [now_us](const Egg& e) { return now_us - e.at > kHatchWindowUs; });
    std::erase_if(copy_eggs_, [now_us](const Egg& e) { return now_us - e.at > kHatchWindowUs; });
    // Our own hatchling that no owner's took in time (its egg has not hatched
    // there yet): ended (gohma-2, review of boss-sync-2: shared as ours it
    // could make two larvae, ours and the owner's when that egg hatches
    // later). The owner's larva comes as its OBJECT_SPAWN whenever it does.
    for (auto& [address, o] : objects_) {
        if (o.own_hatch_us != 0 && now_us - o.own_hatch_us > kOwnHatchWaitUs) {
            o.own_hatch_us = 0;
            if (o.dead_at == 0) {
                o.dead_now = true;  // deleted now (Removes), as a copy egg is
                o.tallied = true;   // no kill (the dungeon report card)
                o.dead_at = now_us;
                notes_.emplace_back("no owner's hatchling came for ours, ended: " + o.name);
            }
        }
    }
    std::set<std::uint64_t> refused;
    std::map<std::uint64_t, proto::ObjectId> refused_makers;
    std::sort(fresh.begin(), fresh.end(), [](const Seen* a, const Seen* b) {
        return std::tie(a->name, a->position[0], a->position[2]) <
               std::tie(b->name, b->position[0], b->position[2]);
    });
    for (const Seen* s : fresh) {
        if (slot_replaced_.contains(s->address)) {
            continue;  // A336: made by name, our maker's own actor is that child now: the director deletes it
        }
        if (IsEventCast(*s, now_us)) {
            continue;  // our event's own actor
        }
        // NEXT2-342: one of Barinade's arms or jellyfish has no id until her holder says which it is, and she has hers
        // (their place and order do not say it: a player who comes back sees them all at one point). Asked again each walk.
        std::optional<std::uint64_t> held_id;
        if (CoopArmCut::IsHeldPart(s->name) && (s->hash == 0 || s->hash == kNoHash) && !bound_.contains(s->address)) {
            const auto boss = s->part_item ? objects_.find(s->part_item->boss) : objects_.end();
            if (boss == objects_.end()) continue;
            held_id = HeldPartId(scene_, s->name, boss->second.id, s->part_item->holder, s->part_item->item);
        }
        Object o;
        o.address = s->address;
        o.body = s->body;
        o.position = s->position;
        o.rotation = s->rotation;
        o.animation = s->animation;
        o.slots = s->slots;
        o.anim_plays = s->anim_plays;  // design-boss-copy-smooth-0151 S1
        o.asleep = s->asleep;
        o.bsa = s->bsa;
        o.variants = s->variants;
        o.orders = s->orders;
        o.part_orders = s->part_orders;  // S4
        o.shooter = s->shooter;
        o.shooter_body = s->shooter_body;
        o.shot_fields = s->shot_fields;
        o.look_ik = s->look_ik;
        o.look = s->look;  // row 344
        o.status = s->status;  // design-enemy-status-looks P1
        o.rally_done = s->rally_done;
        o.boss_group = s->boss_group;
        o.no_hit = s->guard;  // design-boss-owner-model-0144 P2
        if (s->guard) {
            NoteOwnGuard(o.own_guard, now_us, (*s->guard & coop::protocol::object_guard::takes_no_hit) != 0);  // B-OPEN
            o.own_guard_read_us = now_us;
        }
        if (s->weak_bone) {
            o.weak_bone.Note(*s->weak_bone, now_us);
        }
        o.brain = s->brain;
        if (s->brain) {
            o.brain_in.reset();  // row 149: our own values are sent from here on
        }
        o.shots = s->shots;
        o.attacking = AttackWithRally(*s, rally_makers);
        o.own_attack = s->own_attack;
        o.aims_at_other = s->aims_at_other;  // fix-owner-bounce-guard-0144
        o.aim_player = s->aim_player;
        o.aim_none = s->aim_none;
        o.parts_join = s->parts_join;  // 6a
        o.seen_at = now_us;
        o.name = s->name;
        o.breakable = CoopWorld::IsBreakable(s->name);
        o.reacts = s->name.starts_with("Enemy_");
        o.fish = IsFish(s->name);
        o.guard = IsGuard(s->name);
        o.npc = s->name.starts_with("Npc_");
        o.event_member = s->event_member;  // row 97
        o.refused = s->refused;            // design-pause-run-v2 phase 3
        o.sensor_in_area = s->sensor_in_area;  // row 138(8)
        o.play_frame = PlaysByFrame(s->name);
        o.first_position = s->position;
        if (s->animation) {
            o.rest_animation = s->animation->name;
        }
        if (s->life) {
            o.life = s->life->life;
            o.max = s->life->max;
            o.walk_alive = s->life->life > 0;  // fix-discord-u16-b1-3 (first seen at 0: no death of ours)
        }
        // design-child-ids-0142 phase 1: a made child found in its maker's holder is named by that slot.
        std::uint64_t slot_key = 0;
        std::optional<proto::ObjectSlot> slot;
        std::optional<std::int32_t> stood_life;  // A336: the life of the one it takes the place of
        const SlotCall slot_call =
            bound_.contains(s->address) ? SlotCall::none : SlotCallOf(self, *s, now_us, slot_key, slot);
        if (const auto bound = bound_.find(s->address); bound != bound_.end()) {
            // A copy the director made of a decided or announced one.
            Decided& d = decided_.at(bound->second);
            if (d.removed) {
                continue;  // being deleted
            }
            if (d.slot_bound && !slot_bound_.contains(s->address)) {
                slot_replaced_.insert(s->address);  // A336: our maker's own was taken in this same walk
                d.replaced = true;
                continue;
            }
            d.address = s->address;
            d.by_name = !d.slot_bound;
            o.id = d.id;
            o.slot = d.slot;
        } else if (held_id) {
            o.id = {proto::ObjectKind::placed, 0, *held_id};
        } else if (slot_call == SlotCall::bind) {
            // The owner announced this slot: our own maker's actor in it is that child (bound, never doubled).
            Decided& d = decided_.at(slot_key);
            if (const auto stands = objects_.find(d.address); d.address != 0 && stands != objects_.end()) {
                // A336: made by name before our maker filled the slot. Off our list now; Creates no longer names it,
                // so the director deletes it.
                stood_life = stands->second.life;
                o.received = std::move(stands->second.received);  // the owner's last samples: it goes on from there
                slot_replaced_.insert(d.address);
                d.replaced = true;
                bound_.erase(d.address);
                objects_.erase(stands);
                notes_.emplace_back("child slot: " + s->name + " made by name goes, our late maker has its own");
            }
            d.address = s->address;
            d.slot_bound = true;
            slot_bound_[s->address] = slot_key;
            bound_[s->address] = slot_key;
            slot_first_seen_.erase(s->address);
            o.id = d.id;
            o.slot = slot;
            if (d.slot_waited && now_us < d.got_us + kSlotWaitUs) {
                slot_unfilled_.erase({slot->holder, d.name});  // (it does make it, only later: the full wait again)
            }
            notes_.emplace_back("child slot: our maker's own " + s->name + " in item " + std::to_string(slot->item) +
                                " is player " + std::to_string(d.id.maker) + "'s");
        } else if (slot_call == SlotCall::share) {
            // Our maker filled this slot: shared with its slot, so every other game takes its own actor there.
            // gohma-larvae-end: a larva sits in its egg's holder, so it is shared here and not by Hatch: out of an
            // extra egg it takes over the egg's mark (kExtraBit), which the slot names exactly.
            const bool extra = IsHatchling(s->name) && IsExtra(slot->maker);
            o.id = {proto::ObjectKind::made, self, ++made_counter_ | (extra ? kExtraBit : 0)};
            o.spawned_us = now_us;
            o.slot = slot;
            owners_[o.id] = {self, 0};
            proto::ObjectSpawn spawn;
            spawn.id = o.id;
            spawn.actor = o.name;
            spawn.state = StateOf(o, now_us);
            spawn.state.slot = slot;
            send.emplace_back(std::move(spawn));
            notes_.emplace_back("child slot: shared " + s->name + " item " + std::to_string(slot->item));
            if (extra) {
                notes_.emplace_back("gohma: the larva out of an extra egg is marked extra: id " +
                                    std::to_string(self) + "/" + std::to_string(o.id.value & ~kExtraBit) + ", its egg " +
                                    std::to_string(slot->maker.maker) + "/" +
                                    std::to_string(slot->maker.value & ~kExtraBit));
            }
        } else if (slot_call == SlotCall::hold) {
            continue;  // a copy maker's own fill: the owner's word may still come
        } else if (slot_call == SlotCall::refuse) {
            if (!refused_.contains(s->address)) {
                ++refused_count_;
                notes_.emplace_back("child slot: our copy maker's own " + s->name + " in item " +
                                    std::to_string(slot->item) + ", no owner's word: " +
                                    (SleepsInItsHolder(s->name) ? "back to sleep" : "deleted"));
            }
            refused.insert(s->address);
            if (SleepsInItsHolder(s->name)) {
                refused_makers.emplace(s->address, slot->maker);
            }
            continue;
        } else if (const auto made = share_made_.find(s->address);
                   made != share_made_.end() && made->second.name == s->name) {
            // Trial of Courage P0 (ShareMade): an enemy our dev command made, bound by the director: ours, a made id
            // at once (not the run-time spawn rule's late wait or SpawnTwin: it is no spawn of the game's).
            // design-hv-open-options-0152 M2 (ShareRaised): or the one our Malice raised.
            const bool raised = made->second.raised;
            const CoopRogueProp::Kind prop = made->second.prop;  // design-trial-six-merge-0153 (ShareProp)
            const bool is_prop = prop != CoopRogueProp::Kind::none;
            const bool fight = made->second.fight;
            const std::uint64_t bits = (made->second.elite ? kRogueEliteBit : 0) | (raised ? kRaisedBit : 0) |
                                       (made->second.extra ? kExtraBit : 0) | (made->second.drops ? kDropsBit : 0) |
                                       CoopRogueProp::KindBits(prop);
            share_made_.erase(made);
            o.id = {proto::ObjectKind::made, self, ++made_counter_ | bits};
            o.spawned_us = now_us;
            owners_[o.id] = {self, 0};
            if (!raised && !is_prop && !fight) {
                rogue_ids_.insert(o.id);
            }
            proto::ObjectSpawn spawn;
            spawn.id = o.id;
            spawn.actor = o.name;
            spawn.state = StateOf(o, now_us);
            send.emplace_back(std::move(spawn));
            notes_.emplace_back((raised    ? "hv raise: shared "
                                 : is_prop ? "rogue: prop: shared "
                                 : fight   ? "boss fight: made here: shared "
                                           : "rogue: made here: shared ") + s->name);
        } else if (s->hash != 0 && s->hash != kNoHash) {
            o.id = {proto::ObjectKind::placed, 0, s->hash};
            std::erase_if(was_ours_, [&](const auto& w) { return w.second.first == s->address; });  // (another actor there)
            o.late = (IsAnnounced(s->name) && now_us - scene_since_ >= kLateUs) || IsLateEncounter(s->name);
            held_.erase(o.id);  // our own one: no copy needed
            // Our own one of an announced copy came: the copy goes.
            for (auto& [key, d] : decided_) {
                if (d.id == o.id && !d.removed) {
                    d.removed = true;
                    if (d.address != 0) {
                        objects_.erase(d.address);
                    }
                }
            }
        } else if (IsRolled(s->name)) {
            if (RollerFor(self, s->position, now_us) == self) {
                // We roll this scene's enemies: share it.
                o.id = {proto::ObjectKind::made, self, ++made_counter_};
                owners_[o.id] = {self, 0};
                if (CoopRogueArena::RollIsRogue(rogue_run_on_, rogue_arena_, o.name)) {
                    rogue_ids_.insert(o.id);  // field arena F1: a run enemy (rule 4)
                }
                proto::ObjectSpawn spawn;
                spawn.id = o.id;
                spawn.actor = o.name;
                spawn.state = StateOf(o, now_us);
                send.emplace_back(std::move(spawn));
            } else {
                // Another game rolls here. A copy being made near this
                // place may be this one, not yet on the director's list:
                // wait. Anything else is our own roll: deleted.
                // (design-copy-giveup-retry-0141: or while the director still makes it, SetBeingMade)
                const bool waiting = std::any_of(decided_.begin(), decided_.end(), [&](const auto& e) {
                    const Decided& d = e.second;
                    return d.address == 0 && !d.removed &&
                           (now_us - d.got_us < kCreateWaitUs || being_made_.contains(e.first)) &&
                           Distance(d.position, s->position) < kClaimDistance;
                });
                if (!waiting) {
                    if (!refused_.contains(s->address)) {
                        ++refused_count_;
                    }
                    refused.insert(s->address);
                }
                continue;
            }
        } else if (IsSplitPart(s->name)) {
            // Row 172: our Floormaster split here. A copy of another player's Little being made near: wait (it
            // binds). Another player's brood near: that split is the one, ours goes. Else ours is shared.
            const bool waiting = std::any_of(decided_.begin(), decided_.end(), [&](const auto& e) {
                const Decided& d = e.second;
                return d.address == 0 && !d.removed && d.name == s->name &&
                       (now_us - d.got_us < kCreateWaitUs || being_made_.contains(e.first)) &&
                       Distance(d.position, s->position) < kClaimDistance;
            });
            if (waiting) {
                continue;
            }
            const bool other_brood = std::any_of(decided_.begin(), decided_.end(), [&](const auto& e) {
                const Decided& d = e.second;
                return !d.removed && d.id.kind == proto::ObjectKind::made &&
                       IsSplitPart(d.name) && Distance(d.position, s->position) < kSplitReachM;
            });
            if (other_brood) {
                if (!refused_.contains(s->address)) {
                    ++refused_count_;
                    notes_.emplace_back("split here too, another player's brood is the one: ours deleted: " +
                                        s->name);
                }
                refused.insert(s->address);
                continue;
            }
            o.id = {proto::ObjectKind::made, self, ++made_counter_};
            owners_[o.id] = {self, 0};
            proto::ObjectSpawn spawn;
            spawn.id = o.id;
            spawn.actor = o.name;
            spawn.state = StateOf(o, now_us);
            send.emplace_back(std::move(spawn));
            notes_.emplace_back("split here: shared " + s->name);
        } else if (const std::string_view maker = MinionMaker(s->name);
                   !maker.empty() && MinionOwner(maker, s->position) != 0) {
            // fix-527-boss K4 (2): an add another game announced, being made here and not yet bound, is that game's
            // copy whoever owns the boss now: never shared again under our id (asked before the owner test, so a
            // boss that just became ours does not share the old owner's add a second time).
            if (AnnouncedHere(*s, now_us) || minions_waiting_.contains(s->address)) {
                continue;
            }
            // fix-527-boss K4 (1): ours when our boss made it, or when it is first seen in the one walk right after
            // that boss stopped being ours (laid as ours before the hand-over; the new owner's copy never made it).
            if (MinionOwner(maker, s->position) == self || MinionMakerJustLost(maker, s->position)) {
                // Our boss made it: share it (the others make it from this).
                ++entry_counts_.minions_made;  // fix-528 phase 1
                o.id = {proto::ObjectKind::made, self, ++made_counter_};
                owners_[o.id] = {self, 0};
                proto::ObjectSpawn spawn;
                spawn.id = o.id;
                spawn.actor = o.name;
                spawn.state = StateOf(o, now_us);
                send.emplace_back(std::move(spawn));
            } else {
                // Another game's boss: ours is a copy's own spawn (deleted); the owner's being made here, not yet
                // bound, was let through above (announced).
                if (!refused_.contains(s->address)) {
                    ++refused_count_;
                    ++entry_counts_.minions_deleted;  // fix-527-boss phase 1
                    // Row 231: a copy's boss that remakes what we delete, again and again (Meg's decoys: a
                    // copy's Meg may make them anew when hers are gone), is still refused: matching ours by
                    // order again would bring back row 231's different layouts and show the owner's beside
                    // ours. The loop is logged once a scene per name, for the run to show whether it happens.
                    auto& times = minion_refusals_[s->name];
                    times.push_back(now_us);
                    while (!times.empty() && now_us - times.front() > kMinionLoopUs) times.pop_front();
                    if (times.size() > kMinionLoopMax && minion_loop_.insert(s->name).second) {
                        notes_.emplace_back("minions: our copy of " + std::string(maker) + " made " +
                                            std::to_string(times.size()) + " " + s->name +
                                            " within 3 s (a loop): still deleted, the owner's kept");
                    }
                }
                refused.insert(s->address);
                continue;
            }
        } else if (bool extra = false; IsHatchling(s->name) && Hatch(self, *s, send, extra)) {
            // Out of an egg we own: shared as a made enemy.
            o.id = {proto::ObjectKind::made, self, ++made_counter_ | (extra ? kExtraBit : 0)};
            owners_[o.id] = {self, 0};
            proto::ObjectSpawn spawn;
            spawn.id = o.id;
            spawn.actor = o.name;
            spawn.state = StateOf(o, now_us);
            send.emplace_back(std::move(spawn));
        } else if (IsHatchling(s->name) && AnnouncedHere(*s, now_us)) {
            continue;  // the copy of another game's hatchling, not yet bound
        } else if (const auto woke = WokeAs(*s)) {
            o.id = *woke;  // fix-enemy-double-on-return-0152: only asleep since
        } else if (AnnouncedHere(*s, now_us)) {
            // The copy of an enemy another game announced (a Gold Skulltula, a late encounter), made here but not yet
            // bound to its id: taken as a new one of ours, it was shared under a scene id, its death never reached its
            // copy's entry, and the director made it again after each kill (a Gold Skulltula three times, four
            // players, 2026-11-20).
            // fix-dead-copy-made-again-0152: however long ago it was announced, while the director still makes it: a
            // Trial's copies wait for a free slot far past kCreateWaitUs (all 20 busy), and each one first seen before
            // its bind came back after its death, up to 3 times.
            continue;
        } else if (now_us - scene_since_ >= kLateUs && IsRunTimeSpawn(s->name) && s->life && s->life->max > 0 &&
                   !s->event_member.value_or(false) && !OwnLogicEncounter(s->name, scene_)) {
            // Row 348: an enemy our game made during play. Another game's spawn of it already here: ours goes.
            if (SpawnTwin(*s, now_us)) {
                if (!refused_.contains(s->address)) {
                    ++refused_count_;
                    ++entry_counts_.twins_deleted;  // fix-527-boss phase 1
                    notes_.emplace_back("spawned here too, another player's spawn is the one: ours deleted: " +
                                        s->name);
                }
                refused.insert(s->address);
                continue;
            }
            o.id = {proto::ObjectKind::made, self, ++made_counter_};
            o.spawned_us = now_us;
            owners_[o.id] = {self, 0};
            proto::ObjectSpawn spawn;
            spawn.id = o.id;
            spawn.actor = o.name;
            spawn.state = StateOf(o, now_us);
            send.emplace_back(std::move(spawn));
            notes_.emplace_back("spawned here: shared " + s->name);
        } else {
            const unsigned order = order_[s->name]++;
            o.id = {proto::ObjectKind::placed, 0, SceneSpawnId(scene_, s->name, order)};
            if (CoopChildProbe::IsEachGamesOwn(s->name) && order < 20) {
                // (compare the places in both games: the same number should be the same part, see kEachGamesOwn)
                char at[64];
                std::snprintf(at, sizeof at, " at %.1f %.1f %.1f", static_cast<double>(s->position[0]),
                              static_cast<double>(s->position[1]), static_cast<double>(s->position[2]));
                notes_.emplace_back("boss part: " + s->name + " number " + std::to_string(order) + at);
            }
            if (IsHatchling(s->name) && CopyHatch(self, *s, now_us)) {
                // Out of a copy egg: the owner's hatchling takes it (Apply).
                o.own_hatch_us = now_us;
                notes_.emplace_back("hatched here out of a copy egg (waits for its owner's): " + s->name);
            }
        }
        o.seen_us = now_us;  // design-sync-smoothness-0152 P0
        const auto own_from_start = owners_.find(o.id);
        o.sampled = own_from_start != owners_.end() && own_from_start->second.player == self;  // ours: waits for none
        const auto made = objects_.emplace(s->address, o);
        if (made.second && stood_life && o.sampled) {
            Lower(made.first->second, *stood_life, now_us, writes, 0);  // A336: ours: no owner's sample brings its life
        }
        if (made.second && o.id.kind == proto::ObjectKind::placed && copy_killed_.contains(o.id)) {
            // Report 99 review: its copy was killed here, so our own one is
            // that enemy, dead. Our game kills it itself (its room counter and
            // shutter count it); never listed, so no respawn on the server.
            Object& own = made.first->second;
            own.dead_said = true;
            own.dead_at = now_us;
            own.tallied = true;  // the copy's death was counted (the dungeon report card)
            if (own.life && *own.life > 0) {
                Lower(own, 0, now_us, writes, 0);
                // NEXT2-72, design-drop-owner-roll-0142 P2: its drop was rolled at the copy's death long ago: our
                // game's roll at this kill is stopped at the create (verdict rule 2).
                word_dead_.insert(s->address);
            } else {
                own.dead_now = true;
            }
            owners_.erase(own.id);
            // Used: a later one of ours (the room loaded again) is a respawn,
            // listed alive as the game made it (the server's dead_for rule).
            copy_killed_.erase(own.id);
            notes_.emplace_back("its copy was killed here, our own one dies too: " + own.name);
        }
    }
    refused_ = std::move(refused);
    refused_sleep_.clear();
    for (const Seen& s : seen) {
        // (Not one our own Link killed while it waited for the owner's word: it dies as before.)
        if (SleepsInItsHolder(s.name) && refused_.contains(s.address) && !(s.life && s.life->life <= 0)) {
            const auto maker = refused_makers.find(s.address);
            refused_sleep_.emplace(s.address, maker != refused_makers.end() ? maker->second : proto::ObjectId{});
        }
    }

    self_ = self;
    HoldEncounters(now_us);
    Apply(self, now_us, send, writes);
    // PR 497: a tentacle refused in this walk whose boss is ours by the word just taken: our AI uses it, so it is neither
    // put to sleep nor deleted under it (the next walk shares it as ours), and its hold as a copy ends.
    std::erase_if(refused_sleep_, [&](const auto& e) {
        if (e.second == proto::ObjectId{} || OwnerOf(e.second) != self) {
            return false;
        }
        if (ours_now_.size() < 64) {
            ours_now_.push_back(e.first);
        }
        refused_.erase(e.first);
        return true;
    });
    EndSlotWaits(now_us);
    NoteThrones();  // design-boss-softlocks-0144 P3: an owner's dead remove applied just now
    // Copies their owner saw die that are still here after the grace.
    dead_.clear();
    for (auto& [address, o] : objects_) {
        if (o.dead_at == 0 || OpensProp(o.id, o.position)) {  // (a chest our Link opens goes after that)
            continue;
        }
        if (HeldByOurEvent(address)) {
            // A310: the event waits on it (the thief's catch: deleted under it, the screen stayed black for good).
            if (!std::exchange(o.event_hold_said, true)) {
                notes_.emplace_back("ended in its owner's game, but our event is with it: not deleted until that event "
                                    "ends (A310): " + o.name);
            }
            continue;
        }
        // fix-forest-painting-enemies-0144: a painting's Poe playing its death here gets kPictureDeathGraceUs.
        if (o.dead_now || now_us - o.dead_at < kDeadGraceUs ||
            (o.picture_die_at != 0 && now_us - o.picture_die_at < kPictureDeathGraceUs)) {
            if (o.dead_now) {
                dead_.insert(address);
            }
            continue;
        }
        const Object* boss = HeldByItsBoss(o);
        if (boss == nullptr) {
            dead_.insert(address);
        } else if (!o.held_said && now_us - o.dead_at >= kDeadGraceUs + kHeldSayUs) {
            // Rows 257/258 (LANE1 proof): a leftover, its own death never ended it; held, not deleted under its boss.
            o.held_said = true;
            char line[320];
            std::snprintf(line, sizeof line,
                          "a boss part dead in its owner's game still here %llu s on: held by its boss %016llx %s, "
                          "not deleted (rows 257/258): %016llx %s life %d",
                          static_cast<unsigned long long>((now_us - o.dead_at) / 1'000'000),
                          static_cast<unsigned long long>(boss->id.value), boss->name.c_str(),
                          static_cast<unsigned long long>(o.id.value), o.name.c_str(), o.life.value_or(-1));
            notes_.emplace_back(line);
        }
    }

    // A copy boss whose death has begun (SetDying) and whose owner says it is dead: its game runs that death only
    // once it is dead here too, and nothing else gives it the killing hit (the owner's replay timed out in the
    // "copy is never written" rule before the death began here, and bosses are never resent). Its whole remaining
    // life goes to its own Life step once (direct, never a write), which CoopBossNative lets end it
    // (review-boss-0114, at every boss; Gohma's own clamp may still hold her at 1).
    // enemies-dying-01111: dying by CopyBossDying: a mini-boss (no boss room names it) was never named dying by the
    // director, so its copy stood on alive after its owner's kill.
    // boss-guest-kill-end: the death itself told by another's game (dying_told_) is the owner's word too. A boss's life
    // 0 counts only once it lasted kZeroLastUs, and a still boss is sampled each kStillEveryUs: that word can come
    // after the director's wait (kCopyWaitUs), which then played the death flow alone: no heart container, no warp.
    const auto told = [this](const Object& o) { return std::ranges::find(dying_told_, o.name) != dying_told_.end(); };
    for (auto& [address, o] : objects_) {
        if (o.quiet_gone || o.death_given || o.hurt_until != 0 || !o.life || *o.life <= 0 || !IsBossOrPart(o.name) ||
            !(o.dead_at != 0 || o.owner_life_zero || told(o)) || !CopyBossDying(o)) {
            continue;
        }
        const auto own = owners_.find(o.id);
        if (own != owners_.end() && own->second.player == self) {
            continue;  // ours: its own game's death
        }
        o.death_given = true;
        ++dying_finished_;
        LifeWrite w{o.address, 0, *o.life, std::nullopt};
        w.direct = true;
        writes.push_back(w);
        notes_.emplace_back("its owner's is dead and its death has begun here: its life " + std::to_string(*o.life) +
                            " given to its own Life step: " + o.name);
    }

    // Row 230: each hit our Link took (NoteOurLinkHit) goes to the screamer standing at its attacker's place (the
    // nearest within kScreamerAtM): by place (the record's +0x240 word is a handle, not an actor: CoopHitReplay::ResolveAttacker).
    std::unordered_map<std::uint64_t, LinkHit> scream_hits;
    for (const LinkHit& hit : link_hits_) {
        if (const std::uint64_t at = ScreamerAt(objects_, hit.from); at != 0) {
            scream_hits[at] = hit;  // (two hits from one screamer in one walk: the later)
        }
    }

    // design-boss-copies-0152 P1: another player is in our place, who may see our bosses rest.
    const std::size_t others_here_n = OthersHere(now_us).size();
    const bool watched = BossStillSamples() && others_here_n != 0;
    // P5: each sample of a boss takes its bones along: as often as those go.
    const std::uint64_t boss_step =
        CoopBossBones::On() && others_here_n != 0 ? CoopBossBones::StepUs(others_here_n) : kBossSampleEveryUs;
    for (auto& [address, o] : objects_) {
        // A hurt the game did not take (or took differently) in time: the
        // rest goes to the game's own Life step (WriteLife; an enemy's life is
        // never written: if its damage step never saw the replay, or there is
        // no Life step, the hit is lost and its life stays its game's).
        if (o.hurt_until != 0 && now_us < o.hurt_until) {
            GiveOldHurts(o, self, now_us, writes);
        }
        if (o.hurt_until != 0 && now_us >= o.hurt_until) {
            const auto boss_owner = owners_.find(o.id);
            const bool boss_ours = boss_owner != owners_.end() && boss_owner->second.player == self;
            const bool dying = CopyBossDying(o);
            if (o.life && *o.life > o.hurt_target && IsBossOrPart(o.name) && boss_ours) {
                // Our boss refused another player's replayed hit (boss-hits, tracker 104, issue 150): the
                // replay is a template sword hit, and Gohma's damage rules judge it as no eye hit, so only her
                // owner could ever hurt her (a player's owner log: 23 DAMAGE in, no replay taken). The hitter's
                // game already judged that hit with its own damage rules on its copy (its life fell there), so
                // the rest goes into our game's own Life step (never a write): the game clamps it (Gohma keeps
                // 1 outside her chance time) and runs its own death.
                ++hurt_missed_;
                ++boss_hits_stepped_;
                LifeWrite w{o.address, o.hurt_target, *o.life - o.hurt_target, std::nullopt};
                w.direct = true;
                w.again = o.hurt_given;
                writes.push_back(w);
                notes_.emplace_back("a hit our boss's game did not take as a replay: " +
                                    std::to_string(*o.life - o.hurt_target) +
                                    " given to its own Life step (the hitter's game judged it): " + o.name);
            } else if (o.life && *o.life > o.hurt_target && IsBossOrPart(o.name) && dying) {
                // A boss copy whose death has begun (player report #105): its game refused the owner's killing
                // hit (Gohma's damage rules outside her eye) and stood on in her death setting, the host's screen
                // black for good. The rest goes into its own Life step (never a write), which CoopBossNative
                // lets end it now (SetDying): her death plays out here as in the owner's game.
                ++hurt_missed_;
                o.death_given = o.hurt_target <= 0;  // the owner's killing hit: given once
                LifeWrite w{o.address, o.hurt_target, *o.life - o.hurt_target, std::nullopt};
                w.direct = true;
                w.again = o.hurt_given;
                writes.push_back(w);
                notes_.emplace_back("a hit the dying boss's game did not take: " +
                                    std::to_string(*o.life - o.hurt_target) +
                                    " given to its own Life step (its death has begun): " + o.name);
            } else if (o.life && *o.life > 0 && o.hurt_target <= 0 && IsBossPart(o.name) && !o.death_given &&
                       o.dead_at == 0 && !o.owner_life_zero && !dying) {
                // boss-body-life (LANE1 run 20261123-104651, Twinrova): the killing hit came while its owner's
                // still lives here (our own kill of the copy, or the owner's death not heard yet). The copy's own
                // Life step holds it at 1 until then (CoopBossNative::HeldLifeStep: never dies of its own), so a
                // give now is swallowed, and marked given it blocked every later killing blow: Koume and Kotake
                // stood at life 1 for good and never fused. Not given now: its owner's death (a dead remove, or its
                // samples at life 0) starts the killing replay again (Lower), and a refusal then lands here released.
                ++hurt_missed_;
                if (!std::exchange(o.kill_held, true)) {
                    ++part_kills_held_;
                    notes_.emplace_back("a killing hit the boss part's game did not take while its owner's lives: held "
                                        "until its owner's death (its own Life step keeps it at 1 until then): " +
                                        o.name);
                }
            } else if (o.life && *o.life > 0 && o.hurt_target <= 0 && IsBossPart(o.name) && !o.death_given) {
                // Rows 257/258 (Barinade, a co-op crash): another game killed a boss's part (a jellyfish), and our
                // copy's game refused the replayed killing hit (the stand-in hit is no hit its rules take outside
                // its weak time). Its life stayed 1, the copy was deleted from outside kDeadGraceUs later, and its
                // boss never saw it die: its next phase (Phase4_St, the owner's) unstuck a jellyfish half deleted
                // (ModelBind gone: a null write). The hitter's game judged the kill: the whole life goes into the
                // part's own Life step (never a write), once, so its own death runs and tells its boss, as there.
                ++hurt_missed_;
                ++part_kills_stepped_;
                o.death_given = true;
                o.death_due_at = std::max<std::uint64_t>(now_us, 1);  // (its boss held from now: BossesWithPartsDying)
                LifeWrite w{o.address, 0, *o.life, std::nullopt};
                w.direct = true;
                writes.push_back(w);
                notes_.emplace_back("a killing hit the boss part's game did not take: its life " +
                                    std::to_string(*o.life) +
                                    " given to its own Life step (the hitter's game killed it; rows 257/258): " +
                                    o.name);
            } else if (o.life && o.owner_life && *o.owner_life > 0 && *o.life > *o.owner_life &&
                       IsBossOrPart(o.name) && !o.death_given && boss_owner != owners_.end() &&
                       boss_owner->second.player != 0 && !boss_ours) {
                // Issue 403: a player who joins (or rejoins) mid fight has a copy at full life, and the owner's
                // samples show a lower one with no new hit record. Its stand-in hit is refused (Gohma takes no
                // sword hit outside her eye) and is never asked again for that life (boss_stand_in_life): the copy
                // stood at full life for the whole fight. The owner's game judged those hits: the rest goes into
                // the copy's own Life step as its owner's life (never a write of ours; booked there as given, not
                // our hit; the step keeps it from dying: CoopBossNative::HeldLifeStep). Its owner's newest life, not
                // the hit's (fix-boss-life-late-parts-0152: a hit of ours in the wait had moved the life to reach, and
                // nothing was given); after a refill in the wait, only when ours is still above it.
                ++hurt_missed_;
                GiveOwnerLife(o, *o.owner_life, now_us, writes, false);
                notes_.emplace_back("a hit the boss copy's game did not take: its owner's life " +
                                    std::to_string(*o.owner_life) + " given to its own Life step: " + o.name);
            } else if (o.life && *o.life != o.hurt_target && IsBossOrPart(o.name)) {
                // A boss copy is never written (boss-intro, the native rule): its game refused the owner's hit
                // (Gohma holds her life at 1 outside her weak point), so its life stays what its own game says.
                ++hurt_missed_;
                notes_.emplace_back("a hit the boss's game did not take: its life stays its game's: " + o.name);
            } else if (o.life && *o.life != o.hurt_target) {
                writes.push_back({o.address, o.hurt_target, 0, {}});
                // The hit given to the game may still be taken (a pause, a
                // text box): watch for that fall for a while.
                o.late_left = std::max(0, *o.life - o.hurt_target);
                o.late_until = now_us + kHurtLateUs;
                if (!o.reacts) {
                    o.life = o.hurt_target;
                }
                // (an enemy: o.life stays the walk's real read until its game takes it, so neither our samples
                // nor a Flush tell the others a life it does not have; a late take is no hit of ours: late_left)
                ++hurt_missed_;
                // A killing hit given to the game on an enemy of ours: it may
                // stand on at 0 (issue 133, the big Skulltula hit from its
                // armoured side, a wall Skulltula hit by a seed). It is said
                // dead only once the walk reads life 0 (its game took it,
                // below); a lost kill leaves it alive, as its game has it.
                const auto own = owners_.find(o.id);
                if (o.hurt_target <= 0 && own != owners_.end() && own->second.player == self) {
                    o.kill_given_until = now_us + kHurtLateUs;
                }
            }
            o.hurt_left = 0;
            o.hurt_until = 0;
        }
        const auto owner = owners_.find(o.id);
        const bool known = owner != owners_.end() && owner->second.player != 0;
        // fix-skulltula-ceiling-turn: the probe line on each turn start of a Skulltula's 3x3, owner and copy alike
        // (the copy's as read back after our writes). Never solo (no owner known).
        if (known && o.rotation && IsSkulltula(o.name) && now_seen.contains(address) &&
            o.turn.Step(*o.rotation, now_us)) {
            notes_.push_back(TurnLine(owner->second.player, *o.rotation, owner->second.player == self));
        }
        // Our hits on a copy, summed over 100 ms, go to the owner.
        if (o.hit_sum > 0 && now_us - o.hit_since >= kDamageSumUs &&
            (known || now_us - o.hit_since >= kHitKeepUs)) {
            // (not between a HANDOVER_STATE and its owner news: it is ours already, the fall is in its life; nor a
            // pot's copy its own fall broke: no hit of ours)
            if (known && owner->second.player != self && now_us >= o.handed_until && !o.prop_fell) {
                proto::Damage d;
                d.id = o.id;
                d.epoch = owner->second.epoch;
                d.amount = o.hit_sum;
                // design-rogue-item-upgrades-0144 P2: our item's cause when a cond row of ours covers it (the owner's
                // game rolls our cond rows by it); else unknown, as before. Only killed / reflected mean more to a game.
                d.cause = o.prop_struck    ? static_cast<std::uint8_t>(proto::DamageCause::prop_hit)
                          : o.hit_cause != 0 ? o.hit_cause
                                             : static_cast<std::uint8_t>(proto::DamageCause::unknown);
                d.position = o.position;
                d.hit_at = std::exchange(o.hit_place, std::nullopt);
                d.hit_record = std::exchange(o.hit_record, std::nullopt);
                send.emplace_back(d);
                o.hit_at = now_us;
            }
            o.hit_sum = 0;
            o.hit_place.reset();
            o.hit_record.reset();
            o.hit_cause = 0;
        }
        // Row 175: our copy of a Poe sister's painting died here (our arrow): the kill goes to its owner now (it
        // never leaves our walk, so issue 133's kill on leaving would never come).
        if (o.picture_kill_due) {
            o.picture_kill_due = false;
            if (known && owner->second.player != self) {
                proto::Damage d;
                d.id = o.id;
                d.epoch = owner->second.epoch;
                d.amount = 1;
                d.cause = static_cast<std::uint8_t>(proto::DamageCause::killed);
                d.position = o.position;
                send.emplace_back(d);
                notes_.emplace_back("its copy died here (a painting, our hit): the kill goes to its owner: " + o.name);
            }
        }
        // P-A: our Link's rally returns on our copy of a boss (SendRallyReturn) go to its owner.
        for (const auto& [rally, over] : std::exchange(o.rally_out, {})) {
            if (known && owner->second.player != self) {
                proto::Damage d;
                d.id = o.id;
                d.epoch = owner->second.epoch;
                d.amount = 0;
                d.cause = static_cast<std::uint8_t>(over ? proto::DamageCause::rally_over
                                                         : proto::DamageCause::rally_return);
                d.position = o.position;
                d.rally = rally;
                send.emplace_back(d);
            }
        }
        // fix-ganon-tail-arm-phase-0153: an arm or the eye of our copy broke here: its owner's game breaks it for everyone.
        if (const std::uint32_t parts = std::exchange(o.broken_parts, 0);
            parts != 0 && known && owner->second.player != self && now_us >= o.handed_until) {
            for (const std::uint32_t part : CoopGanonParts::kParts) {
                std::uint64_t& said = o.part_said_at[part];
                if ((parts & part) == 0 || (said != 0 && now_us - said < kPartAgainUs)) {
                    continue;
                }
                notes_.emplace_back((said == 0 ? "his " : "still whole in his owner's game, said again: his ") +
                                    std::string(CoopGanonParts::NameOf(part)) + " broke here, said to P" +
                                    std::to_string(owner->second.player) + ", his owner: " + o.name);
                said = std::max<std::uint64_t>(now_us, 1);
                proto::Damage d;
                d.id = o.id;
                d.epoch = owner->second.epoch;
                d.amount = 0;
                d.position = o.position;
                d.hit_record = CoopGanonParts::Claim(part);
                send.emplace_back(d);
            }
        }
        // Raid: our player's hits on his arms count in his owner's game too (not while he is being handed over: kept).
        if (!o.arm_cuts.empty() && now_us >= o.handed_until) {
            for (const CoopGanonParts::Cut& cut : std::exchange(o.arm_cuts, {})) {
                if (!known || owner->second.player == self) break;
                proto::Damage d;
                d.id = o.id;
                d.epoch = owner->second.epoch;
                d.amount = 0;
                d.position = o.position;
                d.hit_record = CoopGanonParts::CutRecord(cut);
                send.emplace_back(d);
            }
        }
        // design-cool-abilities-owner-request-0152: our area ability's conditions on our copy (SendAreaCond) are asked of
        // its owner's game (not between a HANDOVER_STATE and its owner news: it is ours already).
        for (int type = 0; o.area_out != 0 && type < 8; ++type) {
            if ((o.area_out & (1u << type)) == 0) {
                continue;
            }
            o.area_out &= static_cast<std::uint8_t>(~(1u << type));
            if (known && owner->second.player != self && now_us >= o.handed_until) {
                proto::Damage d;
                d.id = o.id;
                d.epoch = owner->second.epoch;
                d.amount = 0;
                d.cause = static_cast<std::uint8_t>(proto::area_cause(type));
                d.position = o.position;
                send.emplace_back(d);
            }
        }
        // fix-boss-core-hookshot-0152: a copy our hook draws: its place to its owner's game, and at the end the hook's hit,
        // which goes with that word alone (not as a stun of its own: one hit, taken where it was let go).
        const bool let_go = std::any_of(o.hook_out.begin(), o.hook_out.end(), [](const auto& h) { return h.first; });
        if ((o.hook.Drawn(now_us) || let_go) && (o.zero_hit_at != 0 || o.stun_due)) {
            if (!o.hook_record) {
                o.hook_record = o.stun_due ? o.stun_record : o.zero_hit_record;
            }
            o.zero_hit_at = 0;
            o.zero_hit_record.reset();
            o.zero_hit_place.reset();
            o.stun_due = false;
            o.stun_record.reset();
            o.stun_place.reset();
            o.stun_cause = 0;
        }
        for (const auto& [drop, place] : std::exchange(o.hook_out, {})) {
            if (known && owner->second.player != self) {
                proto::Damage d;
                d.id = o.id;
                d.epoch = owner->second.epoch;
                d.amount = 0;
                d.cause = static_cast<std::uint8_t>(drop ? proto::DamageCause::hook_drop : proto::DamageCause::hook_pull);
                d.position = place;
                if (drop) {
                    d.hit_record = std::exchange(o.hook_record, std::nullopt);
                }
                send.emplace_back(d);
            }
        }
        // design-enemy-sync phase 4 (step 1, N4): a hit of ours with no fall, kZeroHitWaitUs on: a stun. Said to the
        // owner as a DAMAGE of 0 with its hit record (before: only once the copy's own stun animation showed, which
        // the gate now refuses). The server hands the enemy to us (session.cpp ai-stuns), or the owner replays it.
        if (o.zero_hit_at != 0 && now_us >= o.zero_hit_at && now_us - o.zero_hit_at >= kZeroHitWaitUs) {
            const bool copy = known && owner->second.player != self;
            const bool again = o.stun_at != 0 && now_us - o.stun_at < kStunEveryUs;
            if (copy && !again) {
                o.stun_due = true;
                o.stun_record = o.zero_hit_record;
                o.stun_place = o.zero_hit_place;
                o.stun_cause = o.zero_hit_cause;
            }
            notes_.emplace_back("N4: a hit of ours took no life on the copy of " + o.name + " (new hit id" +
                                (o.zero_hit_record ? ", its hit record read" : ", no hit record") + "): " +
                                (!copy  ? "no other owner now, nothing said"
                                 : again ? "a stun was said to its owner within 2 s, not again"
                                         : "a stun, said to its owner (DAMAGE 0)") +
                                (o.zero_hit_place ? " [its hit place read]" : " [no hit place]"));
            o.zero_hit_at = 0;
            o.zero_hit_record.reset();
            o.zero_hit_place.reset();
        }
        // Issue 150: our boss copy's own stun, as a DAMAGE of 0 (ai-stuns: a plain enemy's copy too).
        if (o.stun_due) {
            o.stun_due = false;
            if (known && owner->second.player != self && mirror_boss_ && CoopBossMirror::MirrorsOwnLink(o.name)) {
                // design-150-darklink-mirror-0141 (n2): the owner's Dark Link is another fight: our stun stays
                // here (its own stun runs, keep_own_stun), no DAMAGE 0, no hit record replayed, no hand-over.
                notes_.emplace_back("dark link mirror: a stun of ours stays in our game (no DAMAGE 0): " + o.name);
            } else if (known && owner->second.player != self) {
                proto::Damage d;
                d.id = o.id;
                d.epoch = owner->second.epoch;
                d.amount = 0;
                // fix-boss-guest-stun-0152: the item that stunned: its owner's game starts the item's own condition.
                d.cause = o.stun_cause;
                d.position = o.position;
                // fix-owner-boss-guest-stun-0152: where the stun's hit landed, as a life hit's DAMAGE carries it
                // (protocol 12 hit_at; no new field): the owner's replay lands on the weak point (King Dodongo's
                // mouth, Gohma's eye), not at the boss's origin, where its game's weak-point check misses.
                d.hit_at = std::exchange(o.stun_place, std::nullopt);
                d.hit_record = std::exchange(o.stun_record, std::nullopt);  // design-enemy-sync phase 4
                const bool record = d.hit_record.has_value();
                const bool place = d.hit_at.has_value();
                send.emplace_back(d);
                o.stun_at = now_us;
                o.fight_until = now_us + kFightUs;
                notes_.emplace_back("stunned here, said to the owner: " + o.name +
                                    (record ? " (hit record" : " (NO hit record: its owner cannot replay it") +
                                    (place ? ", hit place)" : ", no hit place)"));
            }
            o.stun_record.reset();
            o.stun_place.reset();
            o.stun_cause = 0;
        }
        // A Gold Skulltula that came out of a tree here, or an encounter
        // our logic made (report 99): name it for the games that do not have it.
        if (known && owner->second.player == self && o.late && !o.announced && !o.dead_said &&
            o.id.kind == proto::ObjectKind::placed) {
            proto::ObjectSpawn spawn;
            spawn.id = o.id;
            spawn.actor = o.name;
            spawn.state = StateOf(o, now_us);
            send.emplace_back(std::move(spawn));
            o.announced = true;
        }
        // Row 230: our own Link was frozen by this Redead's or Gibdo's scream (NoteOurLinkHit): its samples carry
        // the hit's kind (ObjectStrike), so each other game whose Link is in the scream's reach freezes its own.
        if (const auto took_hit = scream_hits.find(address); took_hit != scream_hits.end()) {
            const LinkHit hit = took_hit->second;
            const std::string anim = o.animation ? o.animation->name : std::string();
            if (!IsScreamer(o.name)) {
                // (not a screamer: nothing to share)
            } else if (!known) {
                notes_.emplace_back("scream: our Link took a hit from " + o.name + " ('" + anim +
                                    "'): no owner known (alone, or not yet given), nothing to share");
            } else if (owner->second.player != self) {
                notes_.emplace_back("scream: our Link took a hit from a copy of " + o.name + " ('" + anim +
                                    "'): not ours, its owner's game shares its own");
            } else if (!IsScream(anim, hit.took)) {
                notes_.emplace_back("scream: our Link took a hit from our " + o.name + " playing '" + anim + "' (" +
                                    std::to_string(hit.took) + " quarters): not a scream, not shared");
            } else {
                o.strike_out = proto::ObjectStrike{++o.strike_seq, hit.kind};
                scream_kind_ = hit.kind;  // fix-owner5c-u9 (ScreamKindSeen)
                o.strike_show_until = now_us + kHitShowUs;
                o.sent_once = false;  // at once, not at the next sample
                notes_.emplace_back("scream: our " + o.name + " froze our Link ('" + anim + "', " +
                                    std::to_string(hit.took) + " quarters): shared for the Links in its reach");
            }
        }
        if (known && owner->second.player == self && o.animation) {
            // design-boss-target-steer-0142 P2: a stunned steered boss goes at the nearest (CoopBossAim::Mood).
            CoopBossAim::TheBoard().Stunned(address, IsStunFor(o.name, o.animation->name));
        }
        // The owner's samples.
        if (known && owner->second.player == self &&
            (!o.sent_once || now_us - o.sent_at >= (IsBossOrPart(o.name) ? boss_step : kSampleEveryUs))) {
            const std::optional<proto::ObjectLife> life =
                o.life ? std::optional(proto::ObjectLife{*o.life, o.max}) : std::nullopt;
            const std::optional<proto::Quat> rotation =
                o.rotation ? std::optional(QuatOf(*o.rotation)) : std::nullopt;
            const std::string animation = o.animation ? o.animation->name : std::string();
            std::string slots;  // issue 150: a boss's other slots' names
            for (const proto::SlotAnimation& s : o.slots) {
                slots += std::to_string(s.slot) + ":" + s.animation.name + ";";
            }
            // design-boss-target-steer-0142 P1: a steered boss's pick and hits (CoopBossAim::Board), a new one at once.
            CoopBossAim::TheBoard().SetSelf(self);
            bool aim_fresh = false;
            const auto aim = CoopBossAim::TheBoard().Out(address, CoopEvery::NowUs(), &aim_fresh);
            // design-boss-event-flag-0142 P1: our boss asked for a scene of its own: its copies may play it.
            // fix-gohma-host-no-drop-scene-0152: by the clock the gate stamped it with (CoopEvery::NowUs). now_us here is
            // the server's (0 at its start): by it no ask was ever fresh, so no mark was ever sent.
            bool ask_fresh = false;
            const auto ask = CoopBossAsk::On() ? CoopBossAsk::TheBook().OutFor(address, CoopEvery::NowUs(), &ask_fresh)
                                               : std::nullopt;
            // gohma-drop-copy: an enemy that stopped is said at once. Its place is the one last sent, so only the 1 s still
            // sample said it, and until then the copies rested where the last speed ran them on to.
            const bool stopped = SpeedSq(o.sent_velocity) > kCopyMovingSq && SpeedSq(o.velocity) <= kCopyMovingSq;
            const bool changed = stopped || aim_fresh || ask_fresh || life != o.sent_life ||
                                 Moved(o.position, o.sent_position) ||
                                 Turned(rotation, o.sent_rotation) ||
                                 animation != o.sent_animation || slots != o.sent_slots ||
                                 (o.bsa && o.sent_bsa_seq != o.bsa->seq) ||  // native boss sync: a new boss verb at once
                                 (o.orders && o.sent_orders_seq != o.orders->seq) ||  // row 222: a new order at once
                                 (o.part_orders && o.sent_part_orders_key != PartOrdersKey(*o.part_orders)) ||  // S4
                                 (o.shooter && o.sent_shooter_seq != o.shooter->seq) ||  // rows 222, 286: a new shot at once
                                 (o.shot_fields && (o.sent_shot_fields_seq != o.shot_fields->seq ||  // a new field at once
                                                   o.sent_shot_fields_live != o.shot_fields->live)) ||  // or one over
                                 o.look_ik != o.sent_look_ik ||  // fix-twinrova-beam: a beam's aim at once
                                 (o.shots && o.sent_shots_seq != o.shots->seq) ||  // PR #335: a new bullet awake at once
                                 LookChanged(o.look, o.sent_look) ||  // row 344: a stun's start and end at once
                                 StatusChanged(o.status, o.sent_status) ||  // design-enemy-status-looks P1: the same
                                 o.no_hit != o.sent_no_hit ||  // design-boss-owner-model-0144 P2: a weak point at once
                                 o.anim_plays != o.sent_anim_plays;  // design-boss-copies-0152 P1: the same move again
            // design-boss-copies-0152 P1: a resting boss (or part) another player may see is sampled as a moving one,
            // so its copies' samples have no hole; one asleep, or off our walk, still once a second.
            const bool no_hole = watched && !o.asleep && IsBossOrPart(o.name) && now_seen.contains(address);
            const std::uint64_t still_every = no_hole ? boss_step : kStillEveryUs;
            if (!o.sent_once || changed || now_us - o.sent_at >= still_every) {
                proto::ObjectSample sample;
                sample.id = o.id;
                sample.epoch = owner->second.epoch;
                sample.state = StateOf(o, now_us);
                if (o.hit_out && now_us < o.hit_show_until) {
                    sample.state.hit = o.hit_out;  // protocol 14: the hit our game took, for every copy
                }
                if (o.strike_out && now_us < o.strike_show_until) {
                    sample.state.strike = o.strike_out;  // row 230: its scream froze our Link
                }
                if (aim) sample.state.aim = aim;  // design-boss-target-steer-0142 P1
                if (ask) sample.state.ask = proto::BossAskMark{*ask};  // design-boss-event-flag-0142 P1
                send.emplace_back(sample);
                ++samples_sent_;  // field arena F0: SamplesSent
                o.sent_at = now_us;
                o.sent_once = true;
                o.sent_life = life;
                o.sent_position = o.position;
                o.sent_velocity = o.velocity;
                o.sent_rotation = rotation;
                o.sent_animation = animation;
                o.sent_slots = std::move(slots);
                o.sent_look = o.look;
                o.sent_status = o.status;
                o.sent_no_hit = o.no_hit;
                o.sent_anim_plays = o.anim_plays;
                o.sent_look_ik = o.look_ik;
                if (o.bsa) {
                    o.sent_bsa_seq = o.bsa->seq;
                }
                if (o.orders) {
                    o.sent_orders_seq = o.orders->seq;
                }
                if (o.part_orders) {
                    o.sent_part_orders_key = PartOrdersKey(*o.part_orders);
                }
                if (o.shooter) {
                    o.sent_shooter_seq = o.shooter->seq;
                }
                if (o.shot_fields) {
                    o.sent_shot_fields_seq = o.shot_fields->seq;
                    o.sent_shot_fields_live = o.shot_fields->live;
                }
                if (o.shots) {
                    o.sent_shots_seq = o.shots->seq;
                }
            }
        }
    }
    link_hits_.clear();  // row 230: a hit with no screamer of the walk at its place is not kept for a later one

    // churn-b: an away object that came back goes on with its owner; one
    // still off the walk after kAwayKeepUs is gone (left), its owner forgotten.
    // sweep-fix-b2: where the other players of our scene stand (only read when an away actor is held).
    const std::vector<proto::Vec3> others_here = away_held_.empty() ? std::vector<proto::Vec3>{} : OthersHere(now_us);
    std::erase_if(away_, [this, now_us, self, &send, &others_here](Away& a) {
        if (std::any_of(objects_.begin(), objects_.end(), [&a](const auto& e) { return e.second.id == a.id; })) {
            return true;
        }
        // Row 172: a split enemy of ours that left the walk at life 0 before its brood died: dead for everyone
        // once every member died; kept while one of its brood is still on our walk.
        if (a.split) {
            if (BroodDone(a.id)) {
                const auto owner = owners_.find(a.id);
                if (owner != owners_.end() && owner->second.player == self) {
                    proto::ObjectRemove r;
                    r.id = a.id;
                    r.epoch = owner->second.epoch;
                    r.reason = proto::RemoveReason::dead;
                    r.position = a.position;
                    send.emplace_back(r);
                    notes_.emplace_back("dead " + a.name + ": off our walk at life 0, its whole brood died");
                }
                owners_.erase(a.id);
                return true;
            }
            const auto b = broods_.find(a.id);
            if (b != broods_.end() && std::any_of(objects_.begin(), objects_.end(), [&b](const auto& e) {
                    return b->second.members.contains(e.second.id) && !b->second.dead.contains(e.second.id);
                })) {
                a.until = std::max(a.until, now_us + kAwayKeepUs);
            }
        }
        if (now_us - a.since < kAwayEventMaxUs) {  // an event's performer off the list (row 138(3))
            if (in_event_) {
                a.until = std::max(a.until, now_us + kAwayKeepUs);
            } else if (event_end_ > a.since) {
                a.until = std::max(a.until, event_end_ + kAwayKeepUs);
            }
        }
        // sweep-fix-b2: our game still holds it at its address (the hook's read before this Tick): only off the
        // list, not gone. Its owner and listing stay; the server's near rule moves it to a clearly nearer player.
        // One of ours that another player's Link is nearer to is let go as before (left): our game runs only its far
        // stand-in, theirs runs it, so the server gives it to them; back on our walk it is theirs (their game keeps it
        // the same way), no hand-over back.
        const auto own = owners_.find(a.id);
        const bool ours = own != owners_.end() && own->second.player == self;
        const bool other_nearer =
            ours && player_ && std::any_of(others_here.begin(), others_here.end(), [&](const proto::Vec3& at) {
                return Distance(at, a.position) < Distance(*player_, a.position);
            });
        if (const auto held = away_held_.find(a.address); held != away_held_.end() && !other_nearer) {
            a.until = std::max(a.until, now_us + kAwayKeepUs);
            if (!a.held_said) {
                a.held_said = true;
                // log-spam-0140: once per id and held state in a scene, not once per return to the walk.
                if (const auto said = away_said_.find(a.id); said == away_said_.end() || said->second != held->second) {
                    away_said_[a.id] = held->second;
                    notes_.emplace_back("away " + a.name + ": off our walk, our game still has it (state " +
                                        std::to_string(held->second) + "): owner kept");
                }
            }
        }
        if (now_us < a.until) {
            return false;
        }
        owners_.erase(a.id);
        away_said_.erase(a.id);  // log-spam-0140: away again later is said again
        if (a.deleted) {
            // fix-527-boss K2: our game deleted it at our room change / in an event: not ours to hold any more, and
            // its new owner's OBJECT_SPAWN may make the encounter copy here when we come back (no still_ours_).
            notes_.emplace_back("gone " + a.name + ": deleted by our game at our room change / in our event, " +
                                std::to_string(kAwayKeepUs / 1'000'000) + " s off our walk: left");
            return true;
        }
        notes_.emplace_back("gone " + a.name + ": off our walk " + std::to_string(kAwayKeepUs / 1'000'000) +
                            " s with no delete request: left");
        still_ours_.push_back(a);  // (our game still has it: no encounter copy of it meanwhile)
        return true;
    });
    std::erase_if(still_ours_, [this, now_us](const Away& a) {
        return now_us - a.since >= kStillOursUs ||
               std::any_of(objects_.begin(), objects_.end(), [&a](const auto& e) { return e.second.id == a.id; });
    });
    // enemy-left-0116: enemies of ours our game deleted itself with no death
    // read. Back on the walk (the address reused by the same id): goes on.
    // After kLeftWaitUs: gone for everyone, unless the scene's own deletes
    // came with it (kDeleteBurst) or it is no longer ours.
    std::erase_if(left_, [&](const Left& l) {
        if (std::any_of(objects_.begin(), objects_.end(), [&l](const auto& e) { return e.second.id == l.id; })) {
            return true;
        }
        if (now_us < l.deleted_at + kLeftWaitUs) {
            return false;
        }
        const auto burst = static_cast<std::size_t>(std::count_if(
            game_deletes_.begin(), game_deletes_.end(), [&l](std::uint64_t at) {
                return at + kDeleteBurstUs >= l.deleted_at && at <= l.deleted_at + kDeleteBurstUs;
            }));
        const auto owner = owners_.find(l.id);
        // fix-527-boss K2: a delete at our room change or in an event our game plays is the door's / the event's,
        // not the enemy leaving for good: no `gone` (it is away: the owner kept or handed on, never deleted there).
        const bool our_change = burst < kDeleteBurst && DeletedAtOurChange(l.deleted_at);
        if (our_change) {
            notes_.emplace_back("gone " + l.name + ": deleted at our room change / in our event: left");
            // Away, as one off our walk at a room change: still listed with its owner for kAwayKeepUs (an event
            // running keeps it longer), then left (no remove: the server keeps or hands on its owner).
            if (owner != owners_.end()) {
                away_.push_back(
                    {l.id, l.address, now_us + kAwayKeepUs, l.name, l.position, l.deleted_at, false, false, true});
                ++entry_counts_.away;
            }
            return true;
        } else if (burst < kDeleteBurst && owner != owners_.end() && owner->second.player == self) {
            proto::ObjectRemove r;
            r.id = l.id;
            r.epoch = owner->second.epoch;
            r.reason = proto::RemoveReason::gone;
            r.position = l.position;
            send.emplace_back(r);
            notes_.emplace_back("gone " + l.name + ": our game deleted it with no death read: gone for the others too");
            ++entry_counts_.left_told;  // fix-527-boss phase 1
        } else if (burst >= kDeleteBurst) {
            notes_.emplace_back("gone " + l.name + ": deleted with " + std::to_string(burst) +
                                " others (the scene going): left");
        }
        owners_.erase(l.id);
        return true;
    });

    // fix-528 phase 1: a boss copy's own stun past its bound (BossStunPasses false) with the boss still a copy: the
    // owner's animation covers it and no hand-over came (counted once per stun).
    for (auto& [address, o] : objects_) {
        const auto own = owners_.find(o.id);
        if (o.stun_at != 0 && o.stun_covered_at != o.stun_at && IsBossOrPart(o.name) && own != owners_.end() &&
            own->second.player != 0 && own->second.player != self && !BossStunPasses(o.stun_at, now_us)) {
            o.stun_covered_at = o.stun_at;
            ++entry_counts_.stuns_covered;
        }
    }

    std::vector<proto::ObjectPresence> present;
    present.reserve(objects_.size() + away_.size());
    // Row 232: a summoned piece we own in its attack holds our own Link: its boss is wanted here.
    std::set<std::string, std::less<>> grabbing;
    for (const auto& [address, o] : objects_) {
        const std::string_view boss = GrabbingSummoner(o.name);
        const auto owner = owners_.find(o.id);
        if (!boss.empty() && o.attacking.value_or(false) && now_seen.contains(address) && owner != owners_.end() &&
            owner->second.player == self) {
            grabbing.insert(std::string(boss));
        }
    }
    if (grabbing != grabbing_) {
        for (const std::string& boss : grabbing) {
            if (!grabbing_.contains(boss)) {
                notes_.emplace_back("grab: our " + boss + "'s piece holds our Link: " + boss + " wanted here");
            }
        }
        for (const std::string& boss : grabbing_) {
            if (!grabbing.contains(boss)) {
                notes_.emplace_back("grab: no piece of " + boss + " holds our Link now");
            }
        }
        grabbing_ = grabbing;
    }
    std::vector<proto::FishLureEntry> fish;  // issue 151: FISH_LURE
    for (auto& [address, o] : objects_) {
        if (o.dead_said) {
            // Said dead (DeadByWrite): off our list, as the server takes it
            // (still listed would read as a respawn and undo the kill).
            continue;
        }
        std::uint8_t flags = proto::object_presence::awake;
        if (o.fight_until > now_us) {
            flags |= proto::object_presence::in_fight;
        }
        // An enemy of ours coming at our Link (NoteDrift): a fight to the
        // server, so it stays with us.
        // Issue 191: a guard too, but only for a reaction to our Link
        // (IsGuardReaction), never its patrol, and from further.
        // fix-gohma-second-in-0152 (kEventLeftoverUs)
        if (IsBoss(o.name)) {
            if (in_event_) {
                o.event_left_at = std::max<std::uint64_t>(now_us, 1);
            } else if (o.event_left_at != 0 &&
                       ((o.animation && WaitsUnfoundOnCeiling(o.name, o.animation->name)) ||
                        now_us >= o.event_left_at + kEventLeftoverUs)) {
                o.event_left_at = 0;
                o.took_over_at = 0;  // (its own plays put back since are the event's too)
            }
        }
        const bool leftover = o.event_left_at != 0 && !o.received.empty() && o.received.back().animation &&
                              WaitsUnfoundOnCeiling(o.name, o.received.back().animation->name);
        if ((o.reacts || o.guard) && player_) {
            const float wake_m = o.reacts ? kWakeM : kGuardWakeM;
            const auto owner = owners_.find(o.id);
            if (owner != owners_.end() && owner->second.player == self) {
                proto::Vec3 to{};
                float d2 = 0.0f;
                for (std::size_t i = 0; i < 3; ++i) {
                    to[i] = (*player_)[i] - o.position[i];
                    d2 += to[i] * to[i];
                }
                const float d = std::sqrt(d2);
                float speed = 0.0f;
                if (d > 0.0f) {
                    for (std::size_t i = 0; i < 3; ++i) {
                        speed += o.velocity[i] * to[i] / d;
                    }
                }
                if (o.reacts && d <= kChaseReachM && speed >= kChaseSpeed) {
                    ChaseStep(o, now_us);
                }
                // Woken by our Link (issue 132): out of the animation it
                // rested in, near us. Keeps it ours.
                // Only for kWakeOwnUs after it woke, so one that patrols or
                // flies near us is not held in a fight for good.
                const std::string_view now_playing =
                    o.animation ? AnimationBase(o.animation->name) : std::string_view();
                const bool resting =
                    o.reacts ? now_playing.empty() || o.rest_animation.empty() ||
                                   now_playing == AnimationBase(o.rest_animation)
                             : !IsGuardReaction(now_playing);
                if (resting) {
                    o.woke_at = 0;
                } else if (o.woke_at == 0) {
                    o.woke_at = now_us;
                }
                if (wake_ && d <= wake_m && o.woke_at != 0 && now_us - o.woke_at < kWakeOwnUs) {
                    ChaseStep(o, now_us);
                }
                // fix-owner-bounce-0144: our enemy attacking (its game's Attack attribute, Seen::attacking) with our
                // Link within wake_m is a fight too, for as long as it attacks. A rooted one (a Deku Baba biting our
                // Link) never moves at kChaseSpeed and is out of its rest past kWakeOwnUs, so it went "out of a
                // fight" and another game's copy claim (put back / brain ask) took it each time the server's
                // handover_back_us hold ended: owner every 18-38 s, its bite restarted, turned to the other Link.
                // The server marks a fight for an owner's targeting (fight_lock_us) and hears a chase only out of
                // one, so this keeps it ours while it bites; it moves once our enemy stops attacking near our Link.
                // Not a fish or a boss (their own rules); no ChaseStep hold (a bite is short).
                // fix-owner-bounce-guard-0144: unless its Target slot 0 names another player's body here
                // (aims_at_other): our enemy may pick another player's body (perception, issue 150); its attack on it
                // does nothing (no life), and the chase rule must hand the enemy to that player, whose game then fights
                // its own Link (docs/objects.md). Unread, empty, our Link or any other actor: flagged as before.
                if (o.reacts && !o.fish && !IsBossOrPart(o.name) && d <= wake_m && o.attacking.value_or(false)) {
                    if (!o.aims_at_other.value_or(false)) {
                        o.chase_until = std::max(o.chase_until, now_us + kChaseKeepUs);
                        if (o.aim_none && aim_none_said_.insert(o.name).second) {
                            notes_.emplace_back(o.name + " " + CoopDigest::IdText(o.id) +
                                                " attacking with no actor in Target slot 0: held as our fight");
                        }
                    } else if (o.aim_other_said_at == 0 || now_us - o.aim_other_said_at >= kAimOtherSayUs) {
                        o.aim_other_said_at = now_us;
                        notes_.emplace_back(o.name + " " + CoopDigest::IdText(o.id) + " attacks player " +
                                            std::to_string(o.aim_player) +
                                            "'s body near our Link: not held as our fight (the chase rule hands it on)");
                    }
                }
            } else if (wake_ && !leftover && owner != owners_.end() && owner->second.player != 0 &&
                       !OwnerEventKeeps(o, now_us) &&  // S2: our copy's own logic runs; the owner keeps it
                       // fix-forest-painting-enemies-0144: a painting's Poe is never woken to us by our own picture
                       // manager (it leaves the painting OUR Link is near): its owner's manager picks the painting
                       // for every game, or each player's Link handed her on and she jumped between paintings.
                       !IsPicturePerformer(o.name) &&
                       now_seen.contains(address) &&
                       !o.received.empty() && now_us >= o.received.back().time &&
                       now_us - o.received.back().time <= kPoseStaleUs &&
                       !(o.react_at != 0 && now_us < o.react_at + AnswerHoldUs(kHitNoWakeUs, owner->second.player))) {
                // A copy near our Link whose own AI plays something else than
                // the owner's enemy (issue 132): it wants to act on our Link.
                const auto& wanted = o.received.back().animation;
                // Row 167: never its own rest animation (RestPlay): a dormant copy under an owner's
                // enemy that moved on, not one acting on our Link.
                // design-sync-all-0152 S2: nor one of the owner's the copy still shows, its newest not reached yet.
                const auto ours = [&o](std::string_view a) {
                    return AnimationBase(a) == AnimationBase(o.animation->name);
                };
                const bool differs = o.animation && !o.animation->name.empty() && wanted &&
                                     !wanted->name.empty() && (o.reacts || IsGuardReaction(o.animation->name)) &&
                                     !RestPlay(o, o.animation->name) &&
                                     // (S4: nor its own flinch to our hit)
                                     !(o.own_flinch_at != 0 && now_us - o.own_flinch_at <= kOwnHitKeepUs &&
                                       IsFlinch(o.animation->name)) &&
                                     !ours(OwnerAnimationLike(o, owner->second.player, now_us, ours));
                // Or the Mover had to put the owner's one back lately (issue 157).
                const bool put_back = o.took_over_at != 0 && now_us >= o.took_over_at &&
                                      now_us - o.took_over_at <= kWakeLatchUs;
                // Or, on the enemies' brain path, its own brain asked for another phase (issue 101).
                const bool brain_wants = o.brain_want_at != 0 && now_us >= o.brain_want_at &&
                                         now_us - o.brain_want_at <= kWakeLatchUs;
                // Design enemy-sync phase 3: under a resting owner (OwnerRests) the ask flags targeting at once,
                // at any distance: the server hands it to us and our game's own AI acts (no own wake here, no
                // own idle kept: one animation writer). Else the chase rule: near our Link, held kChaseHoldUs.
                if (differs || put_back || brain_wants) {
                    if (wanted && OwnerRests(o, wanted->name, now_us)) {
                        o.chase_until = std::max(o.chase_until, now_us + kChaseKeepUs);
                    } else if (Distance(o.position, *player_) <= wake_m) {
                        ChaseStep(o, now_us);
                    }
                }
            }
            // Issue 35 (3): a copy whose owner's enemy waits on the ceiling
            // (a Skulltula's "CeilingWait") with our Link under it. The
            // owner's AI drops it only on its own Link, and the copy's wake
            // above may never show (too high, or its AI held). Flagged
            // targeting, the server hands it to us (issue 101) and our
            // game's own AI drops it on our Link.
            if (wake_ && !leftover && o.reacts && owner != owners_.end() && owner->second.player != 0 &&
                owner->second.player != self && now_seen.contains(address) && !o.received.empty() &&
                now_us >= o.received.back().time && now_us - o.received.back().time <= kPoseStaleUs &&
                o.received.back().animation && WaitsOnCeilingForLink(o.name, o.received.back().animation->name) &&
                (UnderCeilingEnemy(o.position, *player_) ||
                 // fix-gohma-start-0144: our Link looked up at her from anywhere (her own AI here found it)
                 (o.own_find_at != 0 && now_us >= o.own_find_at && now_us - o.own_find_at <= kCeilingFindKeepUs &&
                  WaitsUnfoundOnCeiling(o.name, o.received.back().animation->name)))) {
                ChaseStep(o, now_us);
            }
        }
        // Issue 151 (fishing-3): how near our lure is to each fish. The
        // server gives the fish to the nearest lure's game (FISH_LURE); a
        // fish is never flagged targeting or fighting, so no fight lock
        // holds it in the wrong game.
        if (o.fish) {
            fish.push_back(FishClaim(o, self, now_us));
        }
        // Issue 200: our cutscene's (or talk's) townspeople are ours while it
        // runs, so the other games see them move as they do here. Row 97: so
        // is every actor the event is with, of any kind and at any distance
        // (SetEvent): its own game runs it for the event.
        // G1: another player's event here keeps only its bound actors, and claims none.
        if (in_event_) {
            const PartnerWhy why = EventPartnerWhy(o);
            if (why == PartnerWhy::member || (event_ours_ && why != PartnerWhy::none)) {
                o.event_until = now_us + kEventKeepUs;
                o.event_why = why;
                // fix-forest-painting-enemies-0144: a painting's Poe our event binds (a shutter, the falling
                // ceiling, the bow's chest: owner log 12-14, 'bound by the event' 20-30 m away) acts for our event
                // here, but is not claimed: its owner's picture manager keeps choosing her painting for all.
                if (event_ours_ && !IsPicturePerformer(o.name)) {
                    o.chase_until = std::max(o.chase_until, o.event_until);
                    o.own_event_until = o.event_until;  // S2: told to the copies (object_state::in_event)
                }
            }
        }
        // Row 138(8) (coop_sensor_claim.h): our Link is in its area by its own sensor input, so our
        // game's AI is the one that acts right (Jabu-Jabu's mouth opens for the Link at it). Claimed
        // as an event claims its partners: flagged targeting (the server hands a copy to us, and
        // holds ours as a fight while we stay), and the owner's motion is not put on our copy
        // meanwhile (EventPartner). kSensorKeepUs after our Link leaves, the claim drops.
        // The carry claim: our Link holds it (our copy's own AS plays the game's `Lifted`, a Cucco, or
        // `Act_LiftRest`, child Ruto: row 304), and
        // its owner's does not (the owner's own carry plays `Lifted` on every copy: that one stays theirs,
        // as CoopBombShare::LiftedHere).
        // (design-sync-all-0152 S2: also while the copy still shows a carry its owner has just ended.)
        const auto lifts = [](std::string_view a) { return CoopSensorClaim::Carried(AnimationBase(a)); };
        const auto holder = owners_.find(o.id);
        const bool owner_lifts = lifts(holder == owners_.end()
                                           ? OwnerAnimationNow(o)
                                           : OwnerAnimationLike(o, holder->second.player, now_us, lifts));
        const bool carried =
            o.animation && CoopSensorClaim::Carried(AnimationBase(o.animation->name)) && !owner_lifts;
        if ((o.sensor_in_area.value_or(false) || carried) && now_seen.contains(address) && !IsBossOrPart(o.name) &&
            !o.fish) {
            o.sensor_until = now_us + kSensorKeepUs;
            o.chase_until = std::max(o.chase_until, o.sensor_until);
        }
        // Row 711 (Sync::kTalkClaimM): a townsperson our Link stands at is claimed so our own AI runs it.
        // Not one its owner carries (owner_lifts: its Lifted stays on our copy, as the carry claim's).
        if (o.npc && !o.guard && !o.reacts && !o.fish && !IsBossOrPart(o.name) && player_ && !owner_lifts &&
            now_seen.contains(address) && o.owner_event_until <= now_us) {
            const float d = Distance(o.position, *player_);
            if (d <= kTalkClaimM) {
                const auto owner = owners_.find(o.id);
                const std::uint8_t by = owner == owners_.end() ? 0 : owner->second.player;
                if (o.talk_until <= now_us && by != 0 && by != self) {
                    TalkNote note;
                    note.address = address;
                    note.name = o.name;
                    note.owner = by;
                    note.metres = d;
                    note.own = o.animation ? o.animation->name : std::string();
                    if (!o.received.empty() && o.received.back().animation) {
                        note.shown = o.received.back().animation->name;
                    }
                    if (talk_notes_.size() < 32) talk_notes_.push_back(std::move(note));
                }
                o.talk_until = now_us + kTalkKeepUs;
                o.chase_until = std::max(o.chase_until, o.talk_until);
            }
        }
        if (o.chase_until > now_us && !o.fish) {
            flags |= proto::object_presence::targeting;
        }
        if (StarterClaims(o, now_us)) {
            flags |= proto::object_presence::targeting;
        }
        if (std::find(unready_.begin(), unready_.end(), o.name) != unready_.end()) {
            flags |= proto::object_presence::unready;
        }
        if (std::find(unready_actors_.begin(), unready_actors_.end(), address) != unready_actors_.end() &&
            IsBossOrPart(o.name) && !IsBossPart(o.name) && !grabbing.contains(o.name) &&
            !(mirror_boss_ && CoopBossMirror::MirrorsOwnLink(o.name))) {
            // Our copy of it runs our own event. Not while his piece holds our Link (row 232, below): the server gives
            // him to no unready game, and Dead Hand rises only in the held Link's own.
            flags |= proto::object_presence::unready;
        }
        if (takes_turns_ && (IsBossOrPart(o.name) || TurnsAsEnemy(o.name)) &&
            !(mirror_boss_ && CoopBossMirror::MirrorsOwnLink(o.name))) {  // (design-150-darklink-mirror-0141: no turns)
            flags |= proto::object_presence::takes_turns;  // boss turns, ai-turns kinds: this build reads attacks
        }
        if (PresenceFlagsBattleManager(IsBattleManager(o.name), shares_orders_)) {
            flags |= proto::object_presence::battle_manager;  // row 222 C: its group moves only from an unfit owner
        }
        if (IsScrubBrother(o.name)) {  // design-deku-scrubs-231-0144: the server's puzzle_root
            flags |= proto::object_presence::battle_manager;
            if (!scrubs_ready_) flags |= proto::object_presence::unready;
        }
        if (!ganon_here_ && IsGanonHelper(o.id, o.name)) {
            flags |= proto::object_presence::unready;  // no Ganon in our game: his helpers belong to one in his fight
        }
        if (grabbing.contains(o.name)) {
            flags |= proto::object_presence::grabbed_here;  // row 232: his piece holds our Link: he is wanted here
        }
        // Row 306: our Link holds it (the carry claim above, not the owner's own carry): on a non-boss the same bit
        // says "held here", and the server hands it to us at once (Session::carry_owner). Flagged targeting alone,
        // it waited out the owner's fight lock (12 s after the owner's own carry or area claim) and the 5 s hand-over
        // cooldown, and every other screen meanwhile showed the owner's Cucco falling through our Link's hands.
        // A Like Like that holds our Link (SetHolder) is the same: its hold, and what frees us, run where the catch is.
        if ((carried || (holder_ != 0 && address == holder_)) && now_seen.contains(address) && !IsBossOrPart(o.name) &&
            !o.fish) {
            flags |= proto::object_presence::grabbed_here;
        }
        if (!bound_.contains(address) && OwnLogicEncounter(o.name, scene_)) {
            flags |= proto::object_presence::own_logic;  // row 212: our cell logic made it: it stays with such a game
        }
        present.push_back({o.id, flags});
    }
    // churn-b: an away object stays listed as it was last listed.
    for (const Away& a : away_) {
        if (std::none_of(present.begin(), present.end(), [&a](const auto& p) { return p.id == a.id; })) {
            const auto last = std::find_if(present_sent_.begin(), present_sent_.end(),
                                           [&a](const auto& p) { return p.id == a.id; });
            present.push_back({a.id, last != present_sent_.end() ? last->flags : proto::object_presence::awake});
        }
    }
    // enemy-left-0116: an enemy of ours our game deleted stays on the list
    // until its OBJECT_REMOVE, so the server takes it (it hands an unlisted
    // object over at once).
    for (const Left& l : left_) {
        if (std::none_of(present.begin(), present.end(), [&l](const auto& p) { return p.id == l.id; })) {
            present.push_back({l.id, proto::object_presence::awake});
        }
    }
    // gohma-larva: an egg of ours that just left the walk alive stays on the
    // list while its hatchling may still come, so the server keeps it ours
    // and takes its OBJECT_REMOVE (it hands an unlisted object over at once).
    for (const Egg& e : eggs_) {
        if (!e.removed && std::none_of(present.begin(), present.end(), [&e](const auto& p) { return p.id == e.id; })) {
            present.push_back({e.id, proto::object_presence::awake});  // unchanged from its last listing
        }
    }
    std::sort(present.begin(), present.end(),
              [](const auto& a, const auto& b) { return a.id < b.id; });
    if (present.size() > proto::kMaxPresentObjects) {
        present.resize(proto::kMaxPresentObjects);
    }
    bool present_went = false;
    if (!present_once_ || present != present_sent_ || now_us - present_at_ >= kPresentEveryUs) {
        proto::ObjectPresent p;
        p.scene = scene_;
        p.objects = present;
        send.emplace_back(std::move(p));
        present_sent_ = std::move(present);
        present_at_ = now_us;
        present_once_ = true;
        present_went = true;
    }

    // Groups (docs/objects.md, "Groups"): after the presence, so the server
    // knows every member. Sent on a change and again with every presence (a
    // repeat changes nothing there, and the server forgets a scene's objects
    // when nobody has them).
    std::vector<GroupInput> walk;
    walk.reserve(objects_.size());
    for (const auto& [address, o] : objects_) {
        walk.push_back({o.id, o.name, o.position,
                        o.slot ? std::optional<proto::ObjectId>{o.slot->maker} : std::nullopt});  // child-ids P1
    }
    std::vector<proto::ObjectGroupEntry> groups = GroupsOf(walk, group_links_);
    group_links_.clear();
    // Row 172: a brood is one split's. A split enemy whose life reads above 0 is whole (not split yet, grown
    // back by a Little, or raised at a hand-over): its brood starts again, so a Little that grew it back (and
    // left alive) never holds back its real death at a later split. Members join only while it is split.
    std::set<proto::ObjectId> split_roots;
    for (const auto& [address, o] : objects_) {
        if (!SplitsAtZero(o.name)) continue;
        if (o.life && *o.life > 0) {
            broods_.erase(o.id);
        } else {
            split_roots.insert(o.id);
        }
    }
    for (const proto::ObjectGroupEntry& e : groups) {
        if (e.member != e.root) group_links_[e.member] = e.root;
        if (e.member != e.root && split_roots.contains(e.root)) {
            broods_[e.root].members.insert(e.member);
        }
    }
    if (!groups.empty() && (groups != groups_sent_ || present_went)) {
        proto::ObjectGroup g;
        g.entries = groups;
        send.emplace_back(std::move(g));
    }
    groups_sent_ = std::move(groups);

    // Fishing (issue 151): after the presence, so the server knows the fish.
    // On a change (at most every kFishEveryUs, a hook or bite at once) and
    // again every kFishRepeatUs (the server takes a list older than 2.5 s as
    // no lure); an empty list once, when the last fish went.
    std::sort(fish.begin(), fish.end(),
              [](const auto& a, const auto& b) { return a.id < b.id; });
    if (fish.size() > proto::kMaxFishLures) {
        fish.resize(proto::kMaxFishLures);
    }
    auto flags_of = [](const std::vector<proto::FishLureEntry>& v) {
        std::vector<std::pair<proto::ObjectId, std::uint8_t>> out;
        for (const auto& e : v) out.emplace_back(e.id, e.flags);
        return out;
    };
    const bool changed = fish != fish_sent_;
    const bool urgent = changed && flags_of(fish) != flags_of(fish_sent_);
    const bool due = fish_at_ == 0 || now_us < fish_at_ || now_us - fish_at_ >= kFishEveryUs;
    const bool repeat = fish_at_ == 0 || now_us < fish_at_ || now_us - fish_at_ >= kFishRepeatUs;
    if ((!fish.empty() || !fish_sent_.empty()) &&
        ((changed && (urgent || due)) || (!fish.empty() && (present_went || repeat)))) {
        proto::FishLure m;
        m.fish = fish;
        send.emplace_back(std::move(m));
        fish_sent_ = std::move(fish);
        fish_at_ = now_us;
    }
    // design-form-unlock-counts 2b: the count gate's table (copies, credited kills), after this pass's owners and
    // DAMAGE (Apply) are in.
    PublishKillGate(self);
    for (auto& [address, o] : objects_) {
        if (o.dead_at != 0) {
            TallyDeath(o);  // every path that found it dead
        }
    }
}

proto::FishLureEntry Sync::FishClaim(const Object& o, std::uint8_t self,
                                     std::uint64_t now_us) const {
    proto::FishLureEntry e;
    e.id = o.id;
    std::optional<float> best;
    float speed = 0.0f;  // towards the nearest lure, metres a second
    for (const proto::Vec3& lure : lures_) {
        if (!Finite(lure)) {
            continue;
        }
        const float d = Distance(o.position, lure);
        if (best && d >= *best) {
            continue;
        }
        best = d;
        speed = 0.0f;
        if (d > 0.0f) {
            for (std::size_t i = 0; i < 3; ++i) {
                speed += o.velocity[i] * (lure[i] - o.position[i]) / d;
            }
        }
    }
    if (!best || !(*best <= kLureReachM)) {
        return e;  // no lure of ours in reach
    }
    // Rounded down to kFishStepCm, so a fish that hovers does not send a new
    // list each walk.
    const auto cm = static_cast<std::uint32_t>(*best * 100.0f);
    e.distance_cm = static_cast<std::uint16_t>(
        std::min<std::uint32_t>(cm - cm % kFishStepCm, proto::kFishLureNone - 1));
    const auto owner = owners_.find(o.id);
    const bool ours = owner != owners_.end() && owner->second.player == self;
    if (ours && *best <= kLureHookM) {
        e.flags |= proto::fish_lure::hooked;
    } else if (ours ? speed >= kLureSpeed : o.chase_until > now_us) {
        // Ours coming at our lure; a copy whose own AI swims at it (NoteDrift).
        e.flags |= proto::fish_lure::drawn;
    }
    return e;
}

// Objects that left our walk. A break read just before it went (a pot's life
// 0, then the pot is removed a few frames later) still reaches the others:
// the owner's last life 0 as a sample, a copy's unsent hit as DAMAGE. A
// breakable gone near our Link was broken here even when its life never
// read 0 (a thrown rock is removed where it lands, a crate a moment after its
// life reaches 0): within kBreakNearM when it was moved (lifted, thrown),
// within kBreakReachM (sword reach) when not. The same, with all its life.
void Sync::Flush(std::uint8_t self, std::uint64_t now_us, std::vector<Object>& gone,
                 std::vector<proto::Message>& send) {
    for (Object& o : gone) {
        const auto owner = owners_.find(o.id);
        if (owner == owners_.end() || owner->second.player == 0) {
            continue;
        }
        bool broken_here = false;
        if (o.prop_fell) {
            o.hit_sum = 0;  // (no hit of ours: its owner's still stands)
        } else if (o.breakable && player_ && (!o.life || *o.life > 0)) {
            const float dx = o.position[0] - (*player_)[0];
            const float dy = o.position[1] - (*player_)[1];
            const float dz = o.position[2] - (*player_)[2];
            const float mx = o.position[0] - o.first_position[0];
            const float my = o.position[1] - o.first_position[1];
            const float mz = o.position[2] - o.first_position[2];
            const bool moved = std::sqrt(mx * mx + my * my + mz * mz) >= 0.5f;
            const float from_link = std::sqrt(dx * dx + dy * dy + dz * dz);
            // (a Trial's pot our Link threw: his wherever it lands)
            broken_here = from_link <= (moved ? kBreakNearM : kBreakReachM) || o.prop_struck;
        }
        // Issue 133: a copy whose life cannot be read that died here (its own death animation as it left).
        const bool own_death_recent =
            o.own_death_at != 0 && now_us >= o.own_death_at && now_us - o.own_death_at <= kOwnDeathKeepUs;
        const std::string_view owner_animation = !o.received.empty() && o.received.back().animation
                                                     ? std::string_view(o.received.back().animation->name)
                                                     : std::string_view{};
        const bool died_here = owner->second.player != self && o.picture_die_at == 0 &&  // (row 175: sent)
                               LifelessKillHere(o.name, o.reacts, o.life.has_value(), own_death_recent, owner_animation,
                                                o.dead_at != 0 || o.owner_life_zero || o.dead_now);
        {
            float near = -1.0f;
            if (player_) {
                const float dx = o.position[0] - (*player_)[0];
                const float dy = o.position[1] - (*player_)[1];
                const float dz = o.position[2] - (*player_)[2];
                near = std::sqrt(dx * dx + dy * dy + dz * dz);
            }
            const float mx = o.position[0] - o.first_position[0];
            const float my = o.position[1] - o.first_position[1];
            const float mz = o.position[2] - o.first_position[2];
            // Row 178: a boss gone this far below where we first saw it fell out of its room (Phantom Ganon, ~3 km):
            // said so, as the next owner gets the copies' place, kept in the room (Poses).
            const bool fell = IsBoss(o.name) && o.position[1] < o.first_position[1] - kBossFallBelowStartM;
            char line[320];
            std::snprintf(line, sizeof line,
                          "gone %016llx %s owner %u life %d anim '%s' moved %.2f from Link %.2f: %s",
                          static_cast<unsigned long long>(o.id.value), o.name.c_str(),
                          owner->second.player, o.life.value_or(-1),
                          o.animation ? o.animation->name.c_str() : "",
                          std::sqrt(mx * mx + my * my + mz * mz), near,
                          broken_here ? "broken here"
                          : fell      ? "left (a boss that fell out of its room, row 178: the copies kept it there)"
                                      : "left");
            notes_.emplace_back(line);
        }
        if (owner->second.player == self) {
            if (broken_here) {
                o.life = 0;
            }
            if (o.life && *o.life <= 0 && (!o.sent_life || o.sent_life->life > 0)) {
                proto::ObjectSample sample;
                sample.id = o.id;
                sample.epoch = owner->second.epoch;
                sample.state = StateOf(o, now_us);
                if (o.hit_out && now_us < o.hit_show_until) {
                    sample.state.hit = o.hit_out;  // protocol 14: its killing hit, for every copy
                }
                send.emplace_back(sample);
            }
            // An enemy of ours that died here: dead for everyone (issue 133).
            // Its life 0 alone does not reach a copy whose life cannot be
            // read (the big Skulltula), nor end a copy whose game did not
            // take the life we wrote. Rolled ones say it in Tick already.
            // skulltula-0118: a Gold Skulltula of ours whose token is taken
            // went with its take (hidden or deleted), not by a death our walk
            // read; it is dead for everyone too. Unsaid, the server kept it
            // alive and named it again (OBJECT_SPAWN) to every game that came
            // in later, which made a frozen copy of it.
            const bool taken = o.id.kind == proto::ObjectKind::placed && IsAnnounced(o.name) &&
                               gold_taken_.contains(o.id.value);
            const bool died = !o.dead_said && ((o.life && *o.life <= 0 && ZeroIsDeath(o)) || taken ||
                                               (o.animation && IsDeathAnimation(o.animation->name)));
            // A fish of ours gone in our Link's hands: caught here (issue
            // 151), gone for everyone.
            const bool caught = o.fish && player_ && Distance(o.position, *player_) <= kCatchNearM;
            if (caught) {
                notes_.emplace_back("caught here: " + o.name);
            }
            // design-form-unlock-counts 2b: a kept-dead boss is everyone's. Its death, said or not (a life written
            // to 0 says it at once: DeadByWrite).
            if (o.reacts && ((o.life && *o.life <= 0 && ZeroIsDeath(o)) ||
                             (o.animation && IsDeathAnimation(o.animation->name)))) {
                ShareKill(o, self, now_us, send);
            }
            if (((o.reacts && died) || caught) && o.id.kind == proto::ObjectKind::placed) {
                proto::ObjectRemove r;
                r.id = o.id;
                r.epoch = owner->second.epoch;
                r.reason = proto::RemoveReason::dead;
                r.position = o.position;
                send.emplace_back(r);
                notes_.emplace_back("dead, said to the others: " + o.name);
                TallyDeath(o);
            }
        } else if (o.hit_sum > 0 || broken_here || died_here) {
            proto::Damage d;
            d.id = o.id;
            d.epoch = owner->second.epoch;
            d.amount = broken_here ? std::max(o.life.value_or(1), o.hit_sum) : std::max(o.hit_sum, died_here ? 1 : 0);
            d.cause = died_here      ? static_cast<std::uint8_t>(proto::DamageCause::killed)
                      : o.prop_struck ? static_cast<std::uint8_t>(proto::DamageCause::prop_hit)
                      : o.hit_cause != 0 ? o.hit_cause   // (design-rogue-item-upgrades-0144 P2)
                                         : static_cast<std::uint8_t>(proto::DamageCause::unknown);
            if (died_here) {
                notes_.emplace_back("its copy died here (no life to read): the kill goes to its owner: " + o.name);
            }
            d.position = o.position;
            d.hit_at = std::exchange(o.hit_place, std::nullopt);
            d.hit_record = std::exchange(o.hit_record, std::nullopt);
            send.emplace_back(d);
        }
    }
}

std::size_t Sync::AnnouncedCopies(std::uint8_t player) const {
    std::size_t live = 0;
    for (const auto& [key, d] : decided_) {
        if (d.removed || !d.announced) continue;
        const auto owner = owners_.find(d.id);
        if (owner != owners_.end() && owner->second.player == player) ++live;
    }
    return live;
}

// fix-gohma-larvae-invisible-0152: an egg is gone the moment its larva is out, so our copy of the egg can never fill
// that larva's slot: waiting for it left nothing on the screen for kSlotWaitUs. The same for any maker its owner's game
// removed or that is deleted here now (dead_now). One that plays its own death here (dead_at alone) may still fill it: a
// Deku Baba makes its stick as it dies, and a second one made by name would stand beside it. A maker that is not here for another reason may still come (Phantom Ganon after his
// horse): its child waits as before. A larva whose egg was never here (we came in later) has nothing to wait for.
//
// fix-boss-life-late-parts-0152: the wait of a child whose maker stands here. The parts only the boss's own game makes
// (MinionMaker: Gohma's eggs) are never our copy's to make: no wait. A part our copy did not make in the full wait
// before (King Dodongo's lock-on places: 18 of 20 times) waits only as long as our copy is behind its owner. Any other
// waits in full: what a boss makes as it loads (Barinade's jellyfish, Bongo Bongo's hands) comes from our own, and what
// a maker drops as it dies comes when ours has died.
std::uint64_t Sync::SlotWaitUs(const Decided& d, bool dying) const {
    if (!MinionMaker(d.name).empty()) {
        return 0;
    }
    if (!dying && slot_unfilled_.contains({d.slot->holder, d.name})) {
        return std::min(kSlotWaitUs, BehindUs(OwnerOf(d.slot->maker)) + kSlotFramesUs);
    }
    return kSlotWaitUs;
}

void Sync::EndSlotWaits(std::uint64_t now_us) {
    for (auto& [key, d] : decided_) {
        if (!d.slot || d.maker_gone || d.slot_waited || d.by_name || d.slot_bound || d.removed || d.address != 0) {
            continue;
        }
        const proto::ObjectId& maker = d.slot->maker;
        const auto here = std::find_if(objects_.begin(), objects_.end(),
                                       [&maker](const auto& e) { return e.second.id == maker; });
        const bool removed = std::any_of(decided_.begin(), decided_.end(), [&maker](const auto& e) {
            return e.second.id == maker && e.second.removed;
        });
        d.maker_gone = removed || (here != objects_.end() ? here->second.dead_now : IsHatchling(d.name));
        const bool stands = here != objects_.end() && here->second.dead_at == 0;
        if (!stands) {
            d.maker_here_us = 0;
        } else if (d.maker_here_us == 0) {
            d.maker_here_us = std::max<std::uint64_t>(now_us, 1);
        }
        if (d.maker_gone || now_us < d.got_us + SlotWaitUs(d, here != objects_.end() && !stands)) {
            continue;
        }
        d.slot_waited = true;
        // (only a maker that stood here all that time says so: one that came a moment ago may still make it)
        if (stands && !d.slot_filled && now_us >= d.got_us + kSlotWaitUs && d.maker_here_us <= d.got_us + kSlotFramesUs &&
            slot_unfilled_.emplace(d.slot->holder, d.name).second) {
            notes_.emplace_back("child slot: our copy maker did not make its " + d.name +
                                " in the wait: the next ones are made by name sooner");
        }
    }
}

void Sync::HoldEncounters(std::uint64_t now_us) {
    // Report 99: an encounter another game's logic made, which ours did not.
    // Made here once our Link has been within kEncounterNearM of it for
    // kEncounterWaitUs and our own one has not come (one our game streams in
    // by distance comes in that time, and then takes the id: no copy).
    for (auto it = held_.begin(); it != held_.end();) {
        Held& h = it->second;
        // A dying one (its kill, or its copy's, in the grace before the delete)
        // is not ours any more: a respawn announced meanwhile still gets a copy.
        const bool ours = std::any_of(objects_.begin(), objects_.end(), [&](const auto& e) {
            return e.second.id == it->first && e.second.dead_at == 0 && !CopyGoing(e.first);
        });
        if (!ours && std::any_of(objects_.begin(), objects_.end(), [&](const auto& e) {
                return e.second.id == it->first && HeldByOurEvent(e.first);
            })) {
            // A310: our event still has the one before it, dead or removed by its owner (the director's copy or our
            // game's own one): the new one is made once that one is gone.
            h.heard_us = now_us;
            h.near_us = 0;
            ++it;
            continue;
        }
        if (ours || now_us - h.heard_us > kEncounterStaleUs) {
            it = held_.erase(it);  // ours came, or its owner left or unloaded it
            continue;
        }
        if (std::any_of(still_ours_.begin(), still_ours_.end(), [&](const Away& a) { return a.id == it->first; })) {
            // Row 175/176: our own one is only off the walk (no delete request): it takes the id when it is back.
            h.near_us = 0;
            ++it;
            continue;
        }
        const bool near = !player_ || Distance(*player_, h.position) <= kEncounterNearM;
        if (!near) {
            h.near_us = 0;
            ++it;
            continue;
        }
        if (h.near_us == 0) h.near_us = now_us;
        if (now_us - h.near_us < kEncounterWaitUs) {
            ++it;
            continue;
        }
        // fix-spawn-grief-0144 / fix-placed-announce-burst-0151: at most kPlacedAnnounceLive + 8 live copies made from
        // one player's announces (a lying game's made-up placements); past that it stays held until one goes.
        if (const std::size_t live = AnnouncedCopies(h.owner);
            live >= coop::protocol::spawn_guard::kPlacedAnnounceLive + 8) {
            std::uint64_t& noted = spawn_guard_noted_[h.owner];
            if (noted == 0 || now_us - noted >= 60'000'000) {
                noted = now_us == 0 ? 1 : now_us;
                notes_.emplace_back("spawn guard: player " + std::to_string(h.owner) + "'s announce of " +
                                    h.name.substr(0, 64) + " held, no copy: too many copies (" +
                                    std::to_string(live) + ")");
            }
            ++it;
            continue;
        }
        Decided d;
        d.id = it->first;
        d.name = h.name;
        d.position = h.position;
        d.got_us = now_us;
        d.announced = true;  // (its owner's copy cap counts it: AnnouncedCopies)
        decided_.emplace(next_key_++, std::move(d));
        if (!owners_.contains(it->first)) {
            owners_[it->first] = {h.owner, 0};  // OBJECT_OWNER corrects the epoch
        }
        notes_.emplace_back("copy of player " + std::to_string(h.owner) + "'s encounter (its logic made it, ours did not): " +
                            h.name);
        it = held_.erase(it);
    }
}

void Sync::Apply(std::uint8_t self, std::uint64_t now_us, std::vector<proto::Message>& send,
                 std::vector<LifeWrite>& writes) {
    std::vector<proto::Message> inbox;
    bool forget = false;
    {
        std::lock_guard lock(inbox_mutex_);
        inbox.swap(inbox_);
        forget = std::exchange(forget_owners_, false);
    }
    // fix-lost-kill-split-0143: a kept DAMAGE for our enemy that was not here goes in now if it came back and is
    // still ours; else it is dropped after kLateDamageKeepUs (the hitter's resend goes to whoever owns it then).
    std::erase_if(late_damage_, [&](const LateDamage& l) {
        const bool here = std::any_of(objects_.begin(), objects_.end(),
                                      [&](const auto& e) { return e.second.id == l.damage.id; });
        const auto own = owners_.find(l.damage.id);
        const bool ours = own != owners_.end() && own->second.player == self;
        if (here && ours) {
            inbox.push_back(l.damage);
            notes_.emplace_back("a hit kept while our enemy was not here (" + std::to_string(l.damage.amount) +
                                " from player " + std::to_string(l.damage.player_number) + "): given now");
            return true;
        }
        if (now_us >= l.at + kLateDamageKeepUs || (own != owners_.end() && !ours)) {
            notes_.emplace_back("a hit for our enemy that was not here was lost (" +
                                std::to_string(l.damage.amount) + " from player " +
                                std::to_string(l.damage.player_number) + ")");
            return true;
        }
        return false;
    });
    if (forget) {
        std::erase_if(owners_, [](const auto& e) { return e.first.kind == proto::ObjectKind::placed; });
        early_samples_.clear();
    }
    // (One whose news never came: too old to be shown, and the object may be another by now, with its life full again.)
    std::erase_if(early_samples_, [now_us](const auto& e) {
        const std::uint64_t t = e.second.state.time.server_time_us;
        return now_us > t && now_us - t > kPoseStaleUs;
    });
    // design-sync-all-0152 S5: the states that came with (or before) the news of an owner, taken as that owner's samples
    // once the inbox is through: one older than a sample in it is late, and dropped as any late one.
    std::vector<proto::Message> entry_states;
    const auto find = [this](const proto::ObjectId& id) -> Object* {
        for (auto& [address, o] : objects_) {
            if (o.id == id) {
                return &o;
            }
        }
        return nullptr;
    };
    const auto write = [&writes](Object& o, std::int32_t life) {
        writes.push_back({o.address, life, 0, {}});
        o.life = life;
        o.hurt_left = 0;
        o.hurt_until = 0;
    };
    for (const auto* const messages : {&inbox, &entry_states})
    for (const proto::Message& m : *messages) {
        if (const auto* spawn = std::get_if<proto::ObjectSpawn>(&m)) {
            // A rolled enemy the decider made, or a placed one its owner
            // announced: created here by the director.
            const bool made = spawn->id.kind == proto::ObjectKind::made;
            // larvae-return: every made enemy we get and do not make says why (its shots are CoopSpawn's).
            const auto not_made = [&](std::string_view why) {
                if (made && spawn->actor.starts_with("Enemy_") &&
                    (spawn->flags & proto::object_spawn::projectile) == 0) {
                    notes_.emplace_back("spawn not made: " + spawn->actor.substr(0, 64) + " " +
                                        std::to_string(spawn->id.maker) + ":" + std::to_string(spawn->id.value) +
                                        " from player " + std::to_string(spawn->player_number) + ": " +
                                        std::string(why));
                }
            };
            if (!spawn->state.position || !Finite(*spawn->state.position)) {
                not_made("no place");
                continue;
            }
            // design-child-ids-0142 phase 1: a made child named by its maker slot (component 37), any kind.
            const bool by_slot = made && child_slots_on_ && spawn->state.slot.has_value();
            // design-rogue-bosses B0: a Trial boss wave's mini-boss (spawn_guard kTrialBosses), made here only while
            // a run is on (story play: a made boss is never ours to make).
            const bool trial_boss =
                made && rogue_run_on_ && coop::protocol::spawn_guard::IsTrialBoss(spawn->actor);
            // design-hv-open-options-0152 M2: a Villain's Malice raise, any kind a Villain may take.
            const bool raised = IsRaised(spawn->id) && proto::hv_kind(spawn->actor);
            // design-trial-six-merge-0153: a chest or a pot of the run's owner (spawn_guard kTrialProps, its kind in its
            // id), made here only while a run is on.
            const bool prop = made && rogue_run_on_ && PropKind(spawn->id) != CoopRogueProp::Kind::none &&
                              PropKind(spawn->id) == CoopRogueProp::KindOfActor(spawn->actor) &&
                              coop::protocol::spawn_guard::IsTrialProp(spawn->actor);
            // larvae-return (NEXT2-173): one we made is in the server's replay once another game took it over: we left
            // the scene (or lost the line) and came back, and nothing of it is here. A copy like any other then, its
            // owner's (the sender's). Only one we still have is ours already.
            const bool returned = made && spawn->id.maker == self && self != 0;
            if (returned) {
                const auto same = [&](const auto& e) { return e.id == spawn->id; };
                const char* why = spawn->player_number == self || spawn->player_number == proto::kPlayerSelf
                                      ? "we made it and own it"
                                  : find(spawn->id) != nullptr ? "we made it and it is here"
                                  : std::any_of(away_.begin(), away_.end(), same) ||
                                          std::any_of(left_.begin(), left_.end(), same)
                                      ? "we made it and it is only off our list"
                                      : nullptr;
                if (why != nullptr) {
                    not_made(why);
                    continue;
                }
                // Never a number the server still has from before (a game started again is past them: SetMadeBase).
                // (a chest's or a pot's id has its kind above its number)
                const std::uint64_t number =
                    spawn->id.value & ~(kRogueEliteBit | kRaisedBit | kExtraBit | kDropsBit | CoopRogueProp::kKindMask);
                if (number < (std::uint64_t{1} << 32)) made_counter_ = std::max(made_counter_, number);
            }
            if (made && (spawn->id.maker == 0 ||
                         !(by_slot || raised || IsRolled(spawn->actor) || IsHatchling(spawn->actor) ||
                           IsSplitPart(spawn->actor) || !MinionMaker(spawn->actor).empty() ||
                           IsRunTimeSpawn(spawn->actor) || trial_boss || prop))) {
                not_made("no kind made here");
                continue;
            }
            if (made) {
                // fix-spawn-grief-0144 (coop/protocol/spawn_guard.hpp): what a player's game makes for the others, as
                // the server checks it (an old or modified server may not): a regular enemy, a boss's minion, a made
                // child by its maker slot; never a boss body, an NPC or an object; at most its live count per maker
                // (no rate here: a scene's replay comes at once). Refused: no copy made, noted once a minute.
                namespace guard = coop::protocol::spawn_guard;
                const guard::Kind kind = guard::KindOf(spawn->actor, by_slot);
                std::size_t live = 0;
                for (const auto& [key, d] : decided_) {
                    if (!d.removed && d.id.kind == proto::ObjectKind::made && d.id.maker == spawn->id.maker &&
                        (kind != guard::Kind::trial_boss || guard::IsTrialBoss(d.name)) &&
                        guard::IsTrialProp(d.name) == (kind == guard::Kind::trial_prop)) {
                        ++live;  // (a Trial boss, a Trial prop: counted among its maker's own kind only)
                    }
                }
                constexpr std::size_t kSlack = 8;  // a remove that comes after the next spawn
                const bool allowed = kind == guard::Kind::enemy || (kind == guard::Kind::trial_boss && trial_boss) ||
                                     (kind == guard::Kind::trial_prop && prop);
                const bool refuse = !allowed || live >= guard::LimitsFor(kind, rogue_run_on_).live + kSlack;
                if (refuse) {  // (its own line, once a minute)
                    std::uint64_t& noted = spawn_guard_noted_[spawn->id.maker];
                    if (noted == 0 || now_us - noted >= 60'000'000) {
                        noted = now_us == 0 ? 1 : now_us;
                        notes_.emplace_back("spawn guard: player " + std::to_string(spawn->id.maker) + "'s " +
                                            spawn->actor.substr(0, 64) + " refused: " +
                                            (!allowed ? "actor not allowed"
                                                                        : "too many alive (" + std::to_string(live) + ")"));
                    }
                    continue;
                }
            }
            if (made && IsRolled(spawn->actor) && CoopRogueArena::RollIsRogue(rogue_run_on_, rogue_arena_, spawn->actor)) {
                rogue_ids_.insert(spawn->id);  // field arena F1: another roller's roll is a run enemy too (rule 4)
            }
            // Field arena F2 (shares): with a run on in a circle arena every game makes its share of the wave; another
            // game's made enemy of an appendix A kind is a run enemy (the caps, the kill count, the kill gate). It is
            // no twin of ours (row 348): two shares make the same kind side by side by design.
            const bool rogue_share = made && rogue_run_on_ && CoopRogueArena::RowOf(rogue_arena_).Circle() &&
                                     CoopRogueWaves::FindKind(spawn->actor) != nullptr;
            // fix-trial-no-enemies-after-host-load-0153: our own run enemy back after our arena loaded again (another
            // game's now, larvae-return): a run enemy as before the load, in a room too. Else the caps did not count it
            // and its death was no kill of the run.
            const bool rogue_back = returned && rogue_run_on_ && !by_slot && !raised && !prop &&
                                    CoopRogueWaves::FindKind(spawn->actor) != nullptr;
            if (rogue_share || trial_boss || rogue_back) {
                rogue_ids_.insert(spawn->id);  // (design-rogue-bosses: a Trial boss is a run enemy: kill gate, clean-up)
            }
            if (made && !by_slot && IsRunTimeSpawn(spawn->actor) && !rogue_share && !raised && !returned &&
                find(spawn->id) == nullptr) {
                // Row 348: two games made the same enemy at once and each shared its own (a wave both games'
                // Links set off). The lower player number's is the one: a higher one's is not made here (it
                // deletes its own when ours reaches it); ours goes for a lower one's (OBJECT_REMOVE gone), one
                // of ours for each of theirs. Seen again, ours is refused (SpawnTwin: this spawn stands for it).
                auto twin = objects_.end();
                float best = kSpawnTwinReachM;
                for (auto it = objects_.begin(); it != objects_.end(); ++it) {
                    const Object& o = it->second;
                    if (o.id.kind != proto::ObjectKind::made || o.id.maker != self || o.spawned_us == 0 ||
                        o.name != spawn->actor || o.dead_at != 0 || now_us - o.spawned_us > kSpawnTwinUs ||
                        rogue_ids_.contains(o.id) || IsRaised(o.id)) {  // (field arena F2: a run enemy of ours is no
                                                                        // twin; nor one our Malice raised)
                        continue;
                    }
                    const float d = Distance(o.first_position, *spawn->state.position);
                    if (d < best) {
                        best = d;
                        twin = it;
                    }
                }
                if (twin != objects_.end()) {
                    if (spawn->id.maker > self) {
                        twin->second.spawned_us = 0;  // matched: it stands for theirs, not for another one
                        not_made("ours is the same one (the lower number's)");
                        continue;
                    }
                    proto::ObjectRemove r;
                    r.id = twin->second.id;
                    if (const auto owner = owners_.find(r.id); owner != owners_.end()) {
                        r.epoch = owner->second.epoch;
                        owners_.erase(owner);
                    }
                    r.reason = proto::RemoveReason::gone;
                    r.position = twin->second.position;
                    send.emplace_back(r);
                    notes_.emplace_back("spawned by player " + std::to_string(spawn->id.maker) +
                                        " too (the lower number's is the one): ours deleted: " + twin->second.name);
                    objects_.erase(twin);
                }
            }
            if (made && !by_slot && !returned && IsSplitPart(spawn->actor)) {
                // Row 172: two games split the same Floormaster at once (each shared its brood). The lower player
                // number's is the one: a higher one's is not made here (it removes its own when ours reaches it);
                // ours goes for a lower one's (OBJECT_REMOVE gone: the others delete their copies of it).
                std::vector<std::uint64_t> ours;
                for (const auto& [address, o] : objects_) {
                    // (larvae-return: a copy the director made of a brood of ours another game took over is not ours)
                    if (o.id.kind == proto::ObjectKind::made && o.id.maker == self && IsSplitPart(o.name) &&
                        o.dead_at == 0 && !bound_.contains(address) && Distance(o.position, *spawn->state.position) < kSplitReachM) {
                        ours.push_back(address);
                    }
                }
                if (!ours.empty() && spawn->id.maker > self) {
                    not_made("our brood is the one (the lower number's)");
                    continue;
                }
                for (const std::uint64_t address : ours) {
                    const auto it = objects_.find(address);
                    proto::ObjectRemove r;
                    r.id = it->second.id;
                    if (const auto owner = owners_.find(r.id); owner != owners_.end()) {
                        r.epoch = owner->second.epoch;
                        owners_.erase(owner);
                    }
                    r.reason = proto::RemoveReason::gone;
                    r.position = it->second.position;
                    send.emplace_back(r);
                    notes_.emplace_back("split by player " + std::to_string(spawn->id.maker) +
                                        " too (the lower number's brood is the one): ours deleted: " +
                                        it->second.name);
                    objects_.erase(it);  // seen again, it is refused (another player's brood near)
                }
            }
            const bool encounter = !made && IsLateEncounter(spawn->actor);
            // An encounter of ours that is dying (killed, or its copy killed
            // here) is no longer "ours": a new announcement is a respawn.
            const Object* have = find(spawn->id);
            // (A310: nor is a copy whose owner removed it, kept only until our event ends.)
            const bool have_live =
                have != nullptr && !(encounter && (have->dead_at != 0 || CopyGoing(have->address)));
            if (!made && ((!IsAnnounced(spawn->actor) && !encounter) || have_live ||
                          spawn->player_number == self)) {
                continue;  // we have that placement ourselves
            }
            if (!made) {
                // fix-spawn-grief-0144 (review-0144-bj): an announced placement this game lacks is made from the
                // announce alone, so a lying game could name made-up placements: at most its owner's cap of copies.
                // (The names stay IsAnnounced/IsLateEncounter's: a fortress cell's Enemy_MiddleBoss_GerudoThief is
                // a late encounter; the server refuses renames and far announces.)
                namespace guard = coop::protocol::spawn_guard;
                // fix-placed-announce-burst-0151: what is capped is the copies made here (HoldEncounters:
                // AnnouncedCopies), not the announces held. A game names every placed enemy of its scene once as
                // it loads, 55+ in Kokiri Forest, and held here they make nothing (most are our own ones not yet
                // streamed in); one refused here was never sent again. Held ones are bounded only by what one
                // game can list in a scene (kMaxPresentObjects).
                std::size_t live = 0;
                for (const auto& [hid, h] : held_) {
                    if (h.owner == spawn->player_number && hid != spawn->id) ++live;
                }
                if (live >= proto::kMaxPresentObjects) {
                    std::uint64_t& noted = spawn_guard_noted_[spawn->player_number];
                    if (noted == 0 || now_us - noted >= 60'000'000) {
                        noted = now_us == 0 ? 1 : now_us;
                        notes_.emplace_back("spawn guard: player " + std::to_string(spawn->player_number) +
                                            "'s announce of " + spawn->actor.substr(0, 64) +
                                            " refused: too many held (" + std::to_string(live) + ")");
                    }
                    continue;
                }
            }
            if (!made && IsAnnounced(spawn->actor) && gold_taken_.contains(spawn->id.value)) {
                // skulltula-0118: its token is taken (a key of this save): no copy.
                notes_.emplace_back("its token is taken: no copy made of " + spawn->actor);
                continue;
            }
            // A copy still being deleted is no longer it (a respawn makes a new one).
            const bool known = std::any_of(decided_.begin(), decided_.end(), [&](const auto& e) {
                return e.second.id == spawn->id && !(encounter && e.second.removed);
            });
            if (known) {
                not_made("its copy is known here already");
                continue;
            }
            // A Gold Skulltula (or any announced one-time placement) this save has already taken: never copied (its
            // owner's game may still list it; a copy was made here though its token was taken, 2026-11-20).
            if (!made && Taken(spawn->id.value)) {
                continue;
            }
            // Report 99 re-review: a new OBJECT_SPAWN for an enemy whose copy
            // was killed here is its respawn (its owner's room loaded again;
            // the server resends nothing to a player already in the scene and
            // never a removed object): alive again, held and copied as new.
            if (!made) {
                copy_killed_.erase(spawn->id);
            }
            // gold-skull (NEXT2-63): an announced Gold Skulltula waits the same way. A dungeon's Gold Skulltulas
            // stream in by room, so a game first sees most of them late and announces them; copied at once, the
            // host made two in rooms its Link never loaded (Forest Temple: 3 on A, 1 on B), kept after their
            // owner's room unloaded. Held, our own one streams in and takes the id, and one whose owner's samples
            // stop is dropped; one shaken out of a tree near our Link is still copied after kEncounterWaitUs.
            if (encounter || (!made && IsAnnounced(spawn->actor))) {
                // Held until our Link is near (report 99): see HoldEncounters.
                Held& h = held_[spawn->id];
                h.name = spawn->actor;
                h.position = *spawn->state.position;
                h.owner = spawn->player_number;
                h.heard_us = now_us;
                continue;
            }
            // boss-sync-2 (issue 178): the owner's hatchling, and our game
            // already hatched its own out of our copy of that egg: ours is
            // its copy (no second larva is made, ours is not deleted).
            // (A Malice raise is out of no egg: it takes no larva of ours.)
            if (made && !raised && IsHatchling(spawn->actor) && find(spawn->id) == nullptr) {
                if (Object* own = OwnHatchling(*spawn->state.position, now_us); own != nullptr) {
                    own->id = spawn->id;
                    own->own_hatch_us = 0;
                    owners_[spawn->id] = {returned ? spawn->player_number : spawn->id.maker, 0};
                    notes_.emplace_back("our own hatchling is player " + std::to_string(spawn->id.maker) +
                                        "'s: " + spawn->actor);
                    continue;
                }
            }
            if (made) {
                // larvae-return: the line dropped and our game played on: the actor we made for this id still stands
                // here (no id of a made one since): it is the copy, no second one is made.
                const auto was = was_ours_.find(spawn->id);
                const auto it = was != was_ours_.end() ? objects_.find(was->second.first) : objects_.end();
                if (it != objects_.end() && it->second.name == spawn->actor && it->second.name == was->second.second &&
                    it->second.id.kind == proto::ObjectKind::placed && it->second.dead_at == 0 &&
                    !bound_.contains(it->first)) {
                    owners_.erase(it->second.id);
                    it->second.id = spawn->id;
                    it->second.own_hatch_us = 0;
                    owners_[spawn->id] = {spawn->player_number, 0};
                    was_ours_.erase(was);
                    not_made("the one we made still stands here: it is the copy");
                    continue;
                }
            }
            Decided d;
            d.id = spawn->id;
            d.name = spawn->actor;
            d.position = *spawn->state.position;
            d.spawned_at = d.position;
            d.got_us = now_us;
            if (by_slot) {
                d.slot = spawn->state.slot;  // design-child-ids-0142 P1: bound to our own maker's actor there
            }
            d.announced = !made;  // fix-spawn-grief-0144: its owner's announce cap counts it
            decided_.emplace(next_key_++, std::move(d));
            if (made) {
                // (one we made ourselves: its owner is the sender; OBJECT_OWNER brings the epoch)
                owners_[spawn->id] = {returned ? spawn->player_number : spawn->id.maker, 0};
            } else if (!owners_.contains(spawn->id)) {
                owners_[spawn->id] = {spawn->player_number, 0};  // OBJECT_OWNER corrects the epoch
            }
        } else if (const auto* remove = std::get_if<proto::ObjectRemove>(&m)) {
            held_.erase(remove->id);
            if (const auto k = other_kind_.find(remove->id);
                k != other_kind_.end() && remove->reason == proto::RemoveReason::dead) {
                k->second.dead = true;  // fix-brain-root-null-c9a58-0152: not ours: ours stays off the listing
            }
            if (remove->reason == proto::RemoveReason::dead && remove->player_number != self) {
                // design-drop-owner-roll-0142 P1 (verdict rule 2): its roller's word said it dead; our copy's own death
                // after this rolls nothing (the previous owner's word after a hand-over too).
                if (const Object* dead = find(remove->id); dead != nullptr) {
                    word_dead_.insert(dead->address);
                }
            }
            if (rogue_ids_.contains(remove->id)) {
                rogue_ended_.insert(remove->id);  // (field arena F2: RogueCounts)
            }
            if (remove->reason == proto::RemoveReason::dead && rogue_ids_.contains(remove->id) &&
                rogue_dead_.insert(remove->id).second) {
                // Trial of Courage P1: one of ours died where another game owned it (a hand-over): a kill of the run.
                Object* dead = find(remove->id);
                if (dead != nullptr) {
                    dead->rogue_death_said = true;  // (fix-trial-p2-kills-count-0144: died, not lost)
                }
                rogue_deaths_.push_back({remove->id, dead != nullptr ? dead->name : std::string(),
                                         dead != nullptr ? dead->position : remove->position});
            }
            if (PropKind(remove->id) != CoopRogueProp::Kind::none) {
                PropRemoved(*remove, self, now_us, writes);
            }
            for (auto& [key, d] : decided_) {
                if (d.id == remove->id) {
                    d.removed = true;
                    d.said_dead = d.said_dead || remove->reason == proto::RemoveReason::dead;
                    if (remove->reason == proto::RemoveReason::dead && remove->id.kind == proto::ObjectKind::placed) {
                        copy_killed_.insert(remove->id);
                    }
                }
            }
            // A placed enemy its owner saw die (issue 133): ours dies too.
            // Its life goes to 0 through the game (it plays its own death);
            // still here kDeadGraceUs later, it is deleted.
            const auto had = owners_.find(remove->id);
            // boss-larva-0116: an egg our boss laid, handed with its group to
            // another game, hatched there. A copy the director made goes with
            // its decided entry (above); our own one goes here, the same way.
            if (remove->reason == proto::RemoveReason::gone && remove->id.kind == proto::ObjectKind::made &&
                remove->id.maker == self && !(had != owners_.end() && had->second.player == self)) {
                Object* o = find(remove->id);
                if (o != nullptr && IsHatchingEgg(o->name) && o->dead_at == 0 && !bound_.contains(o->address)) {
                    o->dead_now = true;
                    o->dead_at = now_us;
                    o->hit_sum = 0;
                    o->tallied = true;  // no kill (the dungeon report card)
                    o->hit_place.reset();
                    o->hit_record.reset();
                    o->place_seen.reset();
                    notes_.emplace_back("hatched in its owner's game: " + o->name);
                    if (had != owners_.end()) {
                        owners_.erase(had);
                    }
                }
            }
            // gohma-larva: an egg that hatched in its owner's game. Ours is
            // held there and cannot hatch: it goes, and the hatchling comes
            // as the owner's OBJECT_SPAWN.
            if (remove->reason == proto::RemoveReason::gone && remove->id.kind == proto::ObjectKind::placed &&
                (had == owners_.end() || remove->epoch >= had->second.epoch)) {
                Object* o = find(remove->id);
                if (o != nullptr && IsHatchingEgg(o->name) && o->dead_at == 0 &&
                    !(had != owners_.end() && had->second.player == self)) {
                    o->dead_now = true;
                    o->dead_at = now_us;
                    o->hit_sum = 0;
                    o->tallied = true;  // no kill (the dungeon report card)
                    o->hit_place.reset();
                    o->hit_record.reset();
                    o->place_seen.reset();
                    notes_.emplace_back("hatched in its owner's game: " + o->name);
                    if (had != owners_.end()) {
                        owners_.erase(had);
                    }
                } else if (o != nullptr && o->reacts && o->dead_at == 0 && !IsHatchingEgg(o->name) &&
                           !IsBossOrPart(o->name) && !(had != owners_.end() && had->second.player == self)) {
                    // enemy-left-0116: its owner's game deleted it with no
                    // death (Left). Ours goes too, through the game's own
                    // delete request (Removes), with no kill counted.
                    o->dead_now = true;
                    o->dead_at = now_us;
                    o->hit_sum = 0;
                    o->tallied = true;  // no kill (the dungeon report card)
                    o->hit_place.reset();
                    o->hit_record.reset();
                    o->place_seen.reset();
                    notes_.emplace_back("gone in its owner's game (deleted there, no death): ours goes too: " +
                                        o->name);
                    ++entry_counts_.gone_by_owner;  // fix-527-boss phase 1
                    if (had != owners_.end()) {
                        owners_.erase(had);
                    }
                }
            }
            if (remove->reason == proto::RemoveReason::dead &&
                remove->id.kind == proto::ObjectKind::placed &&
                (had == owners_.end() || remove->epoch >= had->second.epoch)) {
                Object* o = find(remove->id);
                if (o != nullptr && o->dead_at == 0 && o->name == "Enemy_Skulltula_Gold" &&
                    !CoopGoldMode::OwnSkulltulas() && !gold_taken_.contains(remove->id.value)) {
                    // Row 63: its token is owed here whatever our copy's death does (far, asleep, or deleted
                    // after kDeadGraceUs with no death): CoopWorld::WorldSync::OweToken makes it when our game
                    // made none.
                    if (gold_deaths_.size() < 64) gold_deaths_.push_back({remove->id.value, o->position});
                }
                if (o != nullptr && o->fish && o->dead_at == 0) {
                    // Issue 151: caught in its owner's game. Ours goes now.
                    o->dead_now = true;
                    o->dead_at = now_us;
                    notes_.emplace_back("caught in its owner's game: " + o->name);
                } else if (o != nullptr && o->picture_die_at != 0) {
                    // Row 175: it died here first (our hit, sent to its owner): its own death runs here and ends
                    // it (the room logic goes on from it); no write and no delete.
                    notes_.emplace_back("dead in its owner's game after our kill: ours runs its own death: " + o->name);
                } else if (o != nullptr && o->dead_at == 0 && !o->life && IsPicturePerformer(o->name)) {
                    // fix-forest-painting-enemies-0144: a painting's Poe killed in another game (its owner's arrow, or
                    // a third player's sent to the owner): ours dies here by its own death, so this game's room logic
                    // goes on too (before: deleted kDeadGraceUs later with no death; only the killer's room went on).
                    StartPictureDeath(*o, now_us, "dead in another game: ours plays its own death: ");
                } else if (o != nullptr && (o->quiet_gone || (o->dead_at == 0 && GoesWithoutDeath(o->address, now_us)))) {
                    o->dead_now = true;
                    o->place_seen.reset();
                    // Report 200: a copy of their encounter, killed by its owner: deleted now, no death here. Its kill
                    // stays remembered (copy_killed_, above): an own one our logic makes later, when our Link walks
                    // into that encounter itself, is that enemy already dead and dies there in our game (report 99).
                } else if (o != nullptr && o->reacts && o->dead_at == 0) {
                    // Our game kills it itself (life 0 through the game), so
                    // its own kill counts: a room's enemy counter and shutter,
                    // the kill it keeps for a room reload. The delete after
                    // kDeadGraceUs is the fallback. A kill from before we
                    // came (no owner was ever named to us: a late entrant or
                    // a rejoin, issue 133) whose life we cannot read goes at
                    // once.
                    if (o->life && *o->life > 0 && o->death_given && IsBossPart(o->name)) {
                        // Rows 257/258: its killing hit was replayed and refused, and its whole life already went to
                        // its own Life step: no second killing blow (each jellyfish kill was replayed twice).
                    } else if (o->life && *o->life > 0) {
                        Lower(*o, 0, now_us, writes, remove->player_number);
                        if (IsBossPart(o->name)) {
                            o->death_due_at = std::max<std::uint64_t>(now_us, 1);  // (fix-jabu-jellyfish-unstick-crash-0143)
                        }
                        if (had == owners_.end()) {
                            word_dead_.insert(o->address);  // NEXT2-72: no second drop (verdict rule 2)
                        }
                    } else if (had == owners_.end() && !o->life) {
                        o->dead_now = true;
                    }
                    o->dead_at = now_us;
                    o->tallied = o->tallied || had == owners_.end();  // (not in the dungeon report card)
                    notes_.emplace_back(had == owners_.end() ? "killed before we came: " + o->name
                                                             : "dead in its owner's game: " + o->name);
                    o->hit_sum = 0;
                    o->hit_place.reset();
                    o->hit_record.reset();
                    o->place_seen.reset();
                }
                if (o != nullptr && o->death_owner == 0) {
                    // review-dc-0118: who said it died, kept past the owner's erase below (a room event's kept kill).
                    o->death_owner = had != owners_.end() && had->second.player != 0 ? had->second.player
                                                                                   : remove->player_number;
                }
                // Nobody's now: no samples, poses or plays for it.
                if (had != owners_.end()) {
                    owners_.erase(had);
                }
            }
        } else if (const auto* owner = std::get_if<proto::ObjectOwner>(&m)) {
            // A placed object's owner counts only while it is on our walk.
            // The server forgets an object nobody has loaded and starts its
            // epoch at 0 again; an owner kept from before would make every
            // later one look old (issue 133: in the Lixyas test each game
            // kept the other as owner of the Deku Tree's enemies for minutes,
            // so neither sent their state and the hits were dropped).
            if (owner->id.kind == proto::ObjectKind::placed && find(owner->id) == nullptr) {
                continue;
            }
            const auto had = owners_.find(owner->id);
            const std::uint8_t before = had != owners_.end() ? had->second.player : 0;
            if (had != owners_.end() && owner->epoch < had->second.epoch) {
                continue;  // an older change, late
            }
            owners_[owner->id] = {owner->owner, owner->epoch, owner->group};
            if (const auto left = props_left_.find(owner->id);
                left != props_left_.end() && owner->owner == self && find(owner->id) == nullptr) {
                // A pot that broke here just before it was handed to us: no walk of ours will miss it any more, and the
                // hit we sent went to a game that no longer answered for it. So we say it now.
                const PropGone g = std::exchange(left->second, {});
                props_left_.erase(left);
                if (g.broken) {
                    props_gone_.push_back(g);
                    SayPropEnded(g, owner->epoch, send);
                    owners_.erase(owner->id);
                    notes_.emplace_back("rogue: prop: broke here before it was handed to us, said now: " + g.name);
                    continue;
                }
            }
            if (Object* h = find(owner->id); h != nullptr) {
                // The news a HANDOVER_STATE waited for (or a later one): our hits on it count again from here,
                // to whoever owns it now (a stun hands it on within the old 2 s, and every hit there was lost).
                h->handed_until = 0;
                h->asked_at = 0;  // design-enemy-sync phase 4: no hand-over pending any more
            }
            const std::size_t states_before = entry_states.size();
            if (owner->owner != 0 && owner->owner != self) {
                const auto early = early_samples_.find(owner->id);
                const bool came = early != early_samples_.end() && early->second.epoch == owner->epoch &&
                                  early->second.player_number == owner->owner;
                // (Of one time they are the same sample, and a boss's in the news has no verbs: the early one.)
                if (owner->state && !(came && early->second.state.time.server_time_us >=
                                                  owner->state->time.server_time_us)) {
                    entry_states.emplace_back(proto::ObjectSample{owner->owner, owner->id, owner->epoch, *owner->state});
                } else if (came) {
                    entry_states.emplace_back(std::move(early->second));
                }
            }
            if (const auto early = early_samples_.find(owner->id);
                early != early_samples_.end() && early->second.epoch <= owner->epoch) {
                early_samples_.erase(early);
            }
            Object* o = owner->owner != before ? find(owner->id) : nullptr;
            if (o == nullptr) {
                continue;
            }
            if (before != 0 && owner->owner != 0 && IsBoss(o->name)) {
                ++entry_counts_.boss_owner_changes;  // fix-528 phase 1
            }
            if (before != 0 && before != self && (owner->owner == self || owner->owner == 0)) {
                NoteStanding(*o);  // scrub-owner-change-0152: (nobody's: our own AI runs it too); reads `received`
            }
            // design-boss-copies-0152 P2: what the old owner did last, shown here or not, goes to the boss tables first.
            // design-sync-all-0152 S2: any copy on the shown time (a plain enemy takes its owner's verbs too).
            if (before != 0 && before != self && (IsBossOrPart(o->name) || OnShownTime(*o)) &&
                (o->bsa_in || o->orders_in || o->part_orders_in) && handed_states_.size() < 64) {
                handed_states_.push_back({o->address, o->bsa_in, o->variants_in, o->orders_in, o->part_orders_in});
            }
            // Another owner: its samples alone place the enemy from now on,
            // none of the old owner's are blended in. Its boss verbs too: the
            // new owner's first state is the one the copy starts from.
            // S5: but what it showed runs on until the new owner's first sample (an enemy of ours keeps its own AI's play).
            o->kept_play = entry_state && before != 0 && before != self && owner->owner != 0 && owner->owner != self
                               ? KeepPlay(*o, before, now_us)
                               : std::nullopt;
            if (!o->sampled && !o->received.empty() && !o->received_seed && entry_states.size() == states_before) {
                o->first_cleared = true;  // design-sync-all-0152 S0: its wait goes on until the next sample
            }
            o->received.clear();
            o->received_seed = false;
            // design-boss-copy-smooth-0151 S4: the new owner's animation loops are learned anew from its samples.
            o->frame_loop = {};
            o->slot_loops.clear();
            if (owner->owner != self && owner->owner != 0 && before != 0) {
                // Row 392: a copy of the new owner's starts where it stands here now (as last read: where it is
                // drawn), stamped as late as the new owner's copies are shown, so it is still held there and
                // moves on from there with the new owner's first samples. With no sample at all Poses left it
                // to its own AI until one came (a walk-about of its own), then put it at the new owner's place
                // in one jump; townspeople and cuccos change hands ~12 times a minute (owner rc4 logs: 216 epoch >= 1
                // owner changes over ~1100 s), each one a stutter. None of the old owner's samples are kept. Only a
                // hand-over (it had an owner): a first owner's copy ran its own AI until now, as before.
                const std::uint64_t behind = BehindUs(owner->owner);
                o->received.push_back({now_us > behind ? now_us - behind : 0, o->position,
                                       o->rotation ? std::optional(QuatOf(*o->rotation)) : std::nullopt,
                                       std::nullopt, std::nullopt, {}, std::nullopt, std::nullopt, {}, true});
                o->owner_anim_since = 0;  // (no animation in it: the new owner's first sample starts its own)
                o->received_seed = true;
            }
            o->bsa_in.reset();
            o->no_hit_in.clear();  // design-boss-owner-model-0144 P2: the new owner's say from its first sample
            o->variants_in.reset();
            o->orders_in.reset();
            o->part_orders_in.reset();  // S4
            o->shooter_in.reset();
            o->shooter_body_in.reset();
            o->look_ik_in.reset();
            o->shot_fields_in.reset();
            o->shot_fields_shown = 0;
            o->rally_done_in.reset();
            o->shots_in.reset();
            o->newest_sample = {};  // (the new owner, and a forgotten object, start anew)
            o->shown_to = 0;
            o->struck_at = 0;
            o->answer_shown = 0;
            if (owner->owner == self || owner->owner == 0) {
                o->own_flinch_before = 0;
                o->own_flinch_at = 0;  // (S4: another owner's flinch may still be the answer to our hit)
            }
            // design-copy-most-life-0142 P0: a difference was with the old owner's most; the new owner's (or ours)
            // starts anew, so a hand-over does not leave it in the count's "never level".
            o->owner_max.reset();
            o->most_differs_since = 0;
            o->most_noted = false;
            o->most_asked = 0;  // (P1: a write on its way is still read back by nobody: the new owner's samples decide)
            o->most_tries = 0;
            o->most_given_up = false;
            if (owner->owner == self) {
                o->sampled = true;  // design-sync-smoothness-0152 P0: ours: a later hand-over is no first sample
                // Ours now, where it stands here: nothing pulls it. A hit of
                // ours not yet sent is already in its life, and the others
                // get its state at once.
                o->hit_sum = 0;
                o->hit_place.reset();
                o->hit_record.reset();
                o->place_seen.reset();
                o->hit_at = 0;
                o->react_at = 0;
                o->sent_once = false;
                if (before != 0 && (o->reacts || o->guard) && ours_now_.size() < 64) {
                    ours_now_.push_back(o->address);  // was a copy: its hold ends
                }
            } else if (before == self) {
                // No longer ours: a hurt we were giving it as the owner is
                // the new owner's to give.
                o->late_left = 0;
                // fix-527-boss K4: an add it laid as ours may be first seen in the next walk (MinionMakerJustLost).
                std::erase_if(lost_ours_, [this](const auto& e) { return e.second + 1 < walk_; });
                lost_ours_[owner->id] = walk_;
            }
        } else if (const auto* sample = std::get_if<proto::ObjectSample>(&m)) {
            ++samples_in_;  // field arena F6: SamplesIn
            if (rogue_ids_.contains(sample->id)) {
                ++rogue_samples_in_;
            }
            if (const auto h = held_.find(sample->id); h != held_.end()) {
                h->second.heard_us = now_us;  // its owner still has it
                // design-sync-smoothness-0152 P2: a late sample (order-free) never sets its place back.
                const std::uint64_t sent = sample->state.time.server_time_us;
                if (sample->state.position && Finite(*sample->state.position) &&
                    !proto::late_stamp(sent, h->second.sent_us)) {
                    h->second.position = *sample->state.position;
                    if (sent != 0) {
                        h->second.sent_us = sent;
                    }
                }
            }
            if (const auto k = other_kind_.find(sample->id); k != other_kind_.end() && sample->state.actor) {
                k->second = {*sample->state.actor, now_us, false};  // (our kind: shared again from the next walk)
            }
            Object* o = find(sample->id);
            const auto own = owners_.find(sample->id);
            if (o == nullptr || (own != owners_.end() && own->second.player == self)) {
                continue;
            }
            if (own != owners_.end() && sample->epoch < own->second.epoch) {
                continue;  // from an owner before the last change
            }
            if (LeaveOtherKind(*o, sample->state, now_us)) {
                continue;  // fix-brain-root-null-c9a58-0152: before any of its state is taken
            }
            // A sample that comes after a newer one (the channel does not keep the order) is as a lost one: all it
            // says, the newer one said later (verbs, orders, shots, brain list, strike, hit, life). A time far behind
            // is the owner's clock set back, not a late packet: taken.
            const std::uint64_t sent = sample->state.time.server_time_us;
            if (const auto& [epoch, time] = o->newest_sample;
                sample->epoch <= epoch && sent < time && time - sent <= kLateSampleUs) {
                continue;
            }
            o->newest_sample = {sample->epoch, sent};
            if (entry_state && (own == owners_.end() || own->second.player == 0 || sample->epoch > own->second.epoch) &&
                (early_samples_.size() < kEarlySamplesMax || early_samples_.contains(sample->id))) {
                proto::ObjectSample& kept = early_samples_[sample->id] = *sample;
                kept.state.strike.reset();  // (said once, and taken now)
                kept.state.ask.reset();
                kept.state.aim.reset();
            }
            if (sample->state.state && (*sample->state.state & proto::object_state::in_event) != 0) {
                o->owner_event_until = now_us + kEventKeepUs;  // S2: its owner's event binds it
            }
            if (sample->state.bsa) {
                o->bsa_in = sample->state.bsa;  // native boss sync: the owner's boss verbs
                o->variants_in = sample->state.variants;  // row 222 part 2: with it (none from an older owner)
                o->boss_native = true;
            }
            if (sample->state.orders) {
                o->orders_in = sample->state.orders;  // row 222: the owner's battle manager orders
            }
            if (sample->state.part_orders) {
                o->part_orders_in = sample->state.part_orders;  // S4: the root owner's orders to its parts
            }
            if (sample->state.shooter) {
                o->shooter_in = sample->state.shooter;  // rows 222, 286: the owner's Shooter calls
                if (o->shooter_body_in && !o->shooter_body_in->recent.empty() &&
                    o->shooter_body_in->recent.back().seq > sample->state.shooter->seq) {
                    o->shooter_body_in.reset();  // (the owner counts from its start again)
                }
            }
            // fix-twinrova-beam: where the owner's look-IK bones turn (not in it: its component is off, ours lets go).
            o->look_ik_in = sample->state.look_ik;
            if (sample->state.shot_fields) {
                o->shot_fields_in = sample->state.shot_fields;  // fix-twinrova-field: what its shots left
                o->shot_fields_fresh = true;
            }
            if (sample->state.shooter_body) {
                // Component 39: each sample holds only its newest, and several may come between two walks.
                std::vector<proto::BossShooterBody>& have =
                    o->shooter_body_in ? o->shooter_body_in->recent : o->shooter_body_in.emplace().recent;
                for (const proto::BossShooterBody& b : sample->state.shooter_body->recent) {
                    if (have.empty() || b.seq > have.back().seq) {
                        have.push_back(b);
                    }
                }
                if (have.size() > 2 * proto::kMaxBossShooterCalls) {
                    have.erase(have.begin(), have.end() - 2 * static_cast<std::ptrdiff_t>(proto::kMaxBossShooterCalls));
                }
            }
            o->rally_done_in = sample->state.rally_done.value_or(0);  // (not in it: nobody has)
            if (sample->state.boss_group) {
                CoopBossGroup::TheCounter().In(o->name, *sample->state.boss_group);  // (kept for a hand-over)
                CoopBossSistersHold::TheHold().In(o->name, *sample->state.boss_group);
            }
            if (sample->state.brain) {
                // Row 149: the owner's blackboard move state (a full list replaces ours, a delta changes it).
                std::size_t dropped = 0;
                o->brain_in = proto::MergeKeyed(o->brain_in ? &*o->brain_in : nullptr, *sample->state.brain, dropped);
            }
            if (sample->state.guard) {
                // design-boss-owner-model-0144 P2: the owner's weak point, shown as late as its pose (Guards).
                // fix-boss-copy-nonleader-0151: held only while the owner's has no contact at all (bodies_no_hit), never
                // for an invincibility alone (takes_no_hit): that copy must still meet a reflected beam, a seed, a bomb.
                const bool closed = (*sample->state.guard & proto::object_guard::bodies_no_hit) != 0;
                const std::uint64_t t = sample->state.time.server_time_us;
                if ((o->no_hit_in.empty() || o->no_hit_in.back().second != closed) &&
                    (o->no_hit_in.empty() || t >= o->no_hit_in.back().first)) {
                    o->no_hit_in.emplace_back(t, closed);
                    while (o->no_hit_in.size() > kGuardKeep) {
                        o->no_hit_in.pop_front();
                    }
                }
            }
            if (sample->state.shots) {
                o->shots_in = sample->state.shots;  // Twinrova hand-over: the owner's shots
            } else if (o->shots_in) {
                o->shots_in->recent.clear();  // none awake there now (its empty tail missed)
            }
            if (sample->state.position && Finite(*sample->state.position)) {
                const std::uint64_t t = sample->state.time.server_time_us;
                if (std::exchange(o->received_seed, false) && !o->received.empty() && t <= o->received.back().time) {
                    // Row 392: the new owner's real sample, made before the moment our stand-in is stamped at (it
                    // came in the same batch as the owner news, or the news was late): the owner's place wins over
                    // ours; a stand-in older than it stays, so the copy moves on from where it stood.
                    o->received.clear();
                }
                if (o->received.empty() || t > o->received.back().time) {
                    // build-sync-enemies-0144 P3: its lateness and spacing, for the owner's copy delay.
                    // Not a copy's first one: the server may give a kept one, up to a second old (P6, C6).
                    if (!o->received.empty()) {
                        CoopCopyDelay::Instance().Sample(own != owners_.end() ? own->second.player : 0, t, now_us,
                                                         o->received.back().time, IsBossOrPart(o->name));
                    }
                    // Report 109: since when the owner shows this animation.
                    const auto& was = o->received.empty() ? std::nullopt : o->received.back().animation;
                    const auto& now_anim = sample->state.animation;
                    if (o->owner_anim_since == 0 || !was || !now_anim ||
                        AnimationBase(was->name) != AnimationBase(now_anim->name)) {
                        o->owner_anim_since = t;
                    }
                    // design-sync-smoothness-0152 P0: a copy's first owner sample after our game saw it (C6).
                    // design-sync-all-0152 S0: one before its owner's news is not the end of the wait: the news clears it.
                    if (own != owners_.end() && !std::exchange(o->sampled, true) && o->seen_us != 0 &&
                        own->second.player != self) {
                        using CoopSmoothStats::First;
                        const First why = IsBossOrPart(o->name) ? First::boss
                                          : o->first_cleared    ? First::cleared
                                          : t > o->seen_us      ? First::not_sampled
                                                                : First::other;
                        CoopSmoothStats::Instance().FirstSample(now_us > o->seen_us ? now_us - o->seen_us : 0, why);
                    }
                    if (IsBossOrPart(o->name) && own != owners_.end() && own->second.player != self &&
                        (boss_bytes_.size() < 64 || boss_bytes_.contains(o->address))) {  // design-boss-copies-0152 P0
                        SampleBytes& b = boss_bytes_[o->address];
                        ++b.samples;
                        const auto bytes = proto::encode(*sample);
                        b.bytes += bytes ? bytes->size() : 0;
                    }
                    o->received.push_back({t, *sample->state.position, sample->state.rotation,
                                           sample->state.velocity, sample->state.animation,
                                           sample->state.slots.value_or(
                                               std::vector<proto::SlotAnimation>{}),
                                           sample->state.look, sample->state.status,
                                           sample->state.anim_plays.value_or(std::vector<std::uint8_t>{}), false});
                    while (o->received.size() > kKeepSamples) {
                        o->received.pop_front();
                    }
                    o->kept_play.reset();
                    if (const auto& a = o->received.back().animation; o->play_frame && a) {
                        o->frame_loop.See(a->name, a->frame);  // coop_npc_anim.h
                    }
                    // design-boss-copy-smooth-0151 P1: a boss's other slots, each with its own loop.
                    for (const proto::SlotAnimation& s : o->received.back().slots) {
                        if (!o->play_frame || s.animation.name.empty()) {
                            continue;
                        }
                        auto it = std::find_if(o->slot_loops.begin(), o->slot_loops.end(),
                                               [&s](const auto& l) { return l.first == s.slot; });
                        if (it == o->slot_loops.end()) {
                            if (o->slot_loops.size() >= proto::kMaxObjectSlots) {
                                continue;
                            }
                            it = o->slot_loops.insert(o->slot_loops.end(), {s.slot, CoopNpcAnim::Loop{}});
                        }
                        it->second.See(s.animation.name, s.animation.frame);
                    }
                    o->owner_animates = o->owner_animates || o->received.back().animation.has_value();
                    if (OnShownTime(*o)) {
                        Received& r = o->received.back();
                        r.bsa = o->bsa_in;
                        r.variants = o->variants_in;
                        r.orders = o->orders_in;
                        r.part_orders = o->part_orders_in;
                        r.look_ik = o->look_ik_in;
                        r.shooter = o->shooter_in;
                        r.shots = o->shots_in;
                        r.shot_fields = sample->state.shot_fields;  // (its own: each sample's is given once)
                        r.loop = o->frame_loop.Length();
                        for (const proto::SlotAnimation& s : r.slots) {
                            r.slot_loop.push_back(SlotLoop(o->slot_loops, s.slot));
                        }
                        // What it teaches of a loop holds for the samples of the same animation still to be shown.
                        for (auto was = std::next(o->received.rbegin()); was != o->received.rend() && r.animation &&
                             was->animation && was->animation->name == r.animation->name; ++was) {
                            was->loop = r.loop;
                        }
                        for (std::size_t i = 0; i < r.slots.size(); ++i) {
                            for (auto was = std::next(o->received.rbegin()); was != o->received.rend() &&
                                 i < was->slot_loop.size() && was->slots[i].slot == r.slots[i].slot &&
                                 was->slots[i].animation.name == r.slots[i].animation.name; ++was) {
                                was->slot_loop[i] = r.slot_loop[i];
                            }
                        }
                    }
                }
            }
            if (sample->state.ask && CoopBossAsk::On()) {
                // design-boss-event-flag-0142 P1: its owner's boss asked for a scene (samples only: a spawn's or a
                // hand-over's kept mark is an old ask, never a new one).
                CoopBossAsk::TheBook().MarkIn(o->address, sample->state.ask->seq, CoopEvery::NowUs(),
                                              own != owners_.end() ? own->second.player : 0);
            }
            if (sample->state.aim) {  // design-boss-target-steer-0142 P1: the owner's pick; its hits on our Link
                const proto::Vec3 from =
                    sample->state.position && Finite(*sample->state.position) ? *sample->state.position : o->position;
                CoopBossAim::TheBoard().In(o->address, *sample->state.aim, self, from,
                                           own != owners_.end() ? own->second.player : 0);
            }
            if (sample->state.strike && sample->state.strike->seq != o->strike_seq_in) {
                // Row 230: the owner's Link was frozen by this one's scream: ours too when it stands in its reach.
                o->strike_seq_in = sample->state.strike->seq;
                if (IsScreamer(o->name)) {
                    scream_kind_ = sample->state.strike->kind;  // fix-owner5c-u9 (ScreamKindSeen)
                }
                const proto::Vec3 at =
                    sample->state.position && Finite(*sample->state.position) ? *sample->state.position : o->position;
                const std::optional<proto::Quat> facing = sample->state.rotation;
                if (!IsScreamer(o->name)) {
                    // (only a Redead's or Gibdo's)
                } else if (!player_) {
                    notes_.emplace_back("scream: the owner's " + o->name + " froze its Link; ours not seen: not frozen");
                } else if (InScreamReach(at, facing, *player_)) {
                    strikes_.push_back({o->address, at, *player_, sample->state.strike->kind});
                    notes_.emplace_back("scream: the owner's " + o->name + " froze its Link; ours is in its reach (" +
                                        std::to_string(Distance(at, *player_)) + " m): frozen here too");
                } else {
                    notes_.emplace_back("scream: the owner's " + o->name + " froze its Link; ours is out of its reach (" +
                                        std::to_string(Distance(at, *player_)) + " m)");
                }
            }
            if (!sample->state.life || !o->life) {
                continue;
            }
            const std::int32_t life = sample->state.life->life;
            if (!IsBossOrPart(o->name)) {
                o->owner_life_zero = life <= 0;  // a plain enemy: one sample at 0 is its death
            } else if (life > 0) {
                o->owner_life_zero = false;  // (a 0 that passed: a phase change, a refill)
                o->owner_zero_waiting = false;
            } else if (!o->owner_life_zero) {
                // design-boss-zero-life-lasting-0142: a boss's life 0 is its owner's death only once it lasted
                // kZeroLastUs by the samples' own stamps; a gap over kZeroGapUs (a pause, a lost run) or a clock set
                // back restarts the wait. dead_at (the owner's death message) still ends it at once (OwnerSaysDead).
                if (!o->owner_zero_waiting || sent < o->owner_zero_last_us ||
                    sent - o->owner_zero_last_us > kZeroGapUs) {
                    o->owner_zero_since_us = sent;
                    o->owner_zero_waiting = true;
                }
                o->owner_zero_last_us = sent;
                o->owner_life_zero = sent - o->owner_zero_since_us >= kZeroLastUs;
                if (o->owner_life_zero) {
                    notes_.emplace_back("boss: the owner's " + o->name + " stayed at life 0 for " +
                                        std::to_string((sent - o->owner_zero_since_us) / 1000) + " ms: its death");
                }
            }
            // fix-trial-p2-kills-count-0144: a run enemy another game owns (the chase rule handed it on) died there:
            // its owner's life 0 is the kill. That owner sends no OBJECT_REMOVE for an id it did not make, and the
            // maker's copy may never take the killing replay (owner5c 12-20: 9 'dead in the hand-over', 7 recycled).
            if (o->owner_life_zero && ZeroIsDeath(*o)) {
                NoteRogueDeath(*o);
            }
            if (o->owner_life && life > *o->owner_life) {
                // The owner's life went back up (a boss's refill for its next phase, Ganondorf's or Twinrova's; a
                // new owner's higher count): the drops from here are new hits, each shown by its stand-in again.
                // Kept, the old mark hid every hit of the refilled life down to the life before the refill.
                o->boss_stand_in_life = 0;
                // (and a boss copy with less life takes the owner's below: its own life is where replays start)
                o->owner_life_rose = IsBossOrPart(o->name);
                o->refill_behind = o->owner_life_rose;
            }
            o->owner_life = life;
            const bool holding =
                o->hit_sum > 0 || now_us - o->hit_at < AnswerHoldUs(kHitHoldUs, sample->player_number);
            NoteMost(*o, sample->state.life->max, holding, now_us);  // design-copy-most-life-0142 P0 + P1
            const std::int32_t have = o->hurt_until != 0 ? o->hurt_target : *o->life;
            if (life <= have || holding || o->hurt_until != 0) {
                o->low_since = 0;
            }
            if (life <= have) {
                o->low_raised_to = 0;
                o->owner_life_rose = false;  // (nothing to raise: its own game refilled it too, or never fell)
                o->refill_behind = false;
            }
            // Protocol 14: the hit the owner's game took, once per seq (its samples carry it a while).
            std::optional<proto::HitRecord> record;
            if (sample->state.hit && sample->state.hit->seq != o->hit_seq_in) {
                o->hit_seq_in = sample->state.hit->seq;
                record = sample->state.hit->record;
            }
            if (life < have && !record && IsBossOrPart(o->name) && o->boss_stand_in_life != 0 &&
                life >= o->boss_stand_in_life) {
                // A boss copy, no hit record, and the stand-in hit for this life of the owner's was replayed once
                // already: not again. Her game refuses it (its weak point is not hit), so every later sample asked
                // again: a copy of Gohma took about 690 refused hits in one fight, reacting to each, its life staying
                // 21 (four players, 2026-11-20). One replay per drop of the owner's life, as the copy shows the hit.
                o->fight_until = now_us + kFightUs;
                // fix-boss-life-late-parts-0152: the life given after that replay can be lost too (dropped when the
                // replay lands and takes nothing), and was then never given again. As a life, no hit: once per
                // kHurtLateUs while ours is above the owner's.
                if (o->hurt_until == 0 && now_us >= o->late_until && life > 0 && !holding && !o->death_given &&
                    o->dead_at == 0) {
                    GiveOwnerLife(*o, life, now_us, writes, false);
                    notes_.emplace_back("a boss copy still above its owner's life (" + std::to_string(have) + " > " +
                                        std::to_string(life) + "): given again to its own Life step: " + o->name);
                }
            } else if (life < have) {
                if (!record && IsBossOrPart(o->name)) o->boss_stand_in_life = life;
                // Who hit it is not sent: its owner is the best guess. The hit is the owner's game's own (record);
                // without one (no new seq: an older game, or a fall with no hit) the stand-in sword hit.
                const std::size_t asked = writes.size();
                Lower(*o, life, now_us, writes, sample->player_number, std::nullopt, record);
                if (life <= 0 && writes.size() > asked && IsBossPart(o->name)) {
                    // fix-jabu-jellyfish-unstick-crash-0143 (review): its owner's death replayed here (the killing hit
                    // asked of its game) is a decided death too: its boss is held from this step, as on the dead remove
                    // and the Life-step give (BossesWithPartsDying). A refused replay is given its life later (Tick).
                    o->death_due_at = std::max<std::uint64_t>(now_us, 1);
                }
                o->fight_until = now_us + kFightUs;
                if (writes.size() > asked && writes.back().hurt > 0 && o->reacts && !IsBossOrPart(o->name)) {
                    // Its own game reacts to the replayed hit (sparks, sound); the reaction shown is the owner's
                    // (its sample's animation, played; design-enemy-sync phase 4). Its own reaction asks are no wake.
                    o->react_at = now_us;
                }
            } else if (life > have && !holding && have <= 0 && o->killed_at != 0 &&
                       now_us - o->killed_at < kKilledKeepUs && o->dead_at == 0 &&
                       o->resent < kResendMax && !IsBossOrPart(o->name)) {
                // (never a boss: its DAMAGE resent would be the copy's whole life in one hit, the owner's
                // weak point bypassed (seed N2BTEYKM: Barinade's instant death). A boss copy is held at
                // life 1 by its own Life step and dies with its owner's: CoopBossNative HeldLifeStep.)
                // We killed it here and the owner's enemy still lives (the
                // DAMAGE was lost, or crossed a change of owner): not healed
                // back, the hit is sent again (issue 133). After kResendMax
                // nothing more: an enemy is never written up (the games stay
                // split, counted below); anything else takes the owner's life.
                ++o->resent;
                o->hit_sum = life;
                o->hit_place.reset();
                o->hit_record.reset();
                o->place_seen.reset();
                o->hit_since = now_us > kDamageSumUs ? now_us - kDamageSumUs : 0;
                notes_.emplace_back("killed here, owner still shows life: hit sent again: " +
                                    o->name);
            } else if (life > have && !holding && o->dead_at == 0 && o->reacts) {
                // (not while a replayed hit of the owner's is still on its way here: `have` is then that hit's
                // target, not the copy's life, and its game may refuse it and keep the refilled life already; the
                // mark stays, and the first sample after the hit is settled asks the raise, or drops the mark)
                // fix-boss-life-late-parts-0152: under it with no refill: the owner's game did not take a hit our
                // copy took (King Dodongo 13 against 15 for 15 s). Its next hits are replayed only below our life, so
                // they did not show here until then. Raised the same way once that lasts.
                if (!o->owner_life_rose && o->hurt_until == 0 && IsBossOrPart(o->name) && life != o->low_raised_to) {
                    if (o->low_since == 0) {
                        o->low_since = std::max<std::uint64_t>(now_us, 1);
                    } else if (now_us - o->low_since >= kLowLifeUs) {
                        o->owner_life_rose = true;
                        o->low_since = 0;
                    }
                }
                if (o->owner_life_rose && o->hurt_until == 0 && have > 0 && !o->death_given) {
                    // Known issue (#150 tail): after a boss's refill the copy kept the life it had before it. A hit
                    // is replayed only below the copy's own life (Lower), so none of the owner's hits showed here
                    // until its life fell under that old life, or the boss became ours (TakeOwnerLife). The copy
                    // takes the refilled life now, the same way: a raise through its own Life step, never a write,
                    // asked once per rise and only with no hit of ours on its way (`holding`). Its life is read
                    // again by the walk once its game took the raise (not set here: a raise not taken yet would
                    // read as a fall of ours).
                    o->owner_life_rose = false;
                    o->low_raised_to = life;
                    LifeWrite raise;
                    raise.address = o->address;
                    raise.life = life;
                    raise.heal = true;
                    writes.push_back(raise);
                    notes_.emplace_back("a boss copy with less life than its owner's (the owner's rose, or did not take our hit) (" +
                                        std::to_string(have) + " < " + std::to_string(life) +
                                        "): raised through its own Life step: " + o->name);
                }
                if (have <= 0 && o->killed_at != 0 && o->resent >= kResendMax && !o->split_said &&
                    !IsBossOrPart(o->name)) {
                    // fix-lost-kill-split-0143: the rule after the resends is death for everyone, server-decided:
                    // our copy died by our hit, so its death goes to the server as a kill claim (OBJECT_REMOVE dead,
                    // Session kill_claim_us), which ends the owner's enemy through its own game (the dead remove's
                    // Lower: its death, drop and room count there). Never a revive here: a dead enemy coming back
                    // on the killer's screen is the worse split. Bosses keep their own death rules (no resend).
                    const auto own = owners_.find(o->id);
                    if (o->claim_at == 0 && o->id.kind == proto::ObjectKind::placed && own != owners_.end() &&
                        own->second.player != self && own->second.player != 0) {
                        proto::ObjectRemove r;
                        r.id = o->id;
                        r.epoch = own->second.epoch;
                        r.reason = proto::RemoveReason::dead;
                        r.position = o->position;
                        send.emplace_back(r);
                        o->claim_at = std::max<std::uint64_t>(now_us, 1);
                        o->dead_said = true;
                        notes_.emplace_back("dead here, owner still shows life after the resends (lost kill): its "
                                            "death sent for everyone: " + o->name);
                    } else if (o->claim_at == 0 || now_us >= o->claim_at + kClaimWaitUs) {
                        o->split_said = true;
                        ++split_kills_;
                        notes_.emplace_back(std::string("dead here, owner still shows life after the resends") +
                                            (o->claim_at != 0 ? " and our kill claim (refused)" : "") +
                                            " (lost kill): " + o->name);
                    }
                }
            } else if (life > have && !holding && o->dead_at == 0) {
                // (an enemy copy is never healed up to its owner's life: no game
                // path raises it, so it keeps its own; the native rule)
                write(*o, life);
                o->fight_until = now_us + kFightUs;
            }
        } else if (const auto* damage = std::get_if<proto::Damage>(&m)) {
            // The server sends DAMAGE only to the owner: that is us.
            Object* o = find(damage->id);
            if (o == nullptr && damage->amount > 0 && late_damage_.size() < kLateDamageMax) {
                // fix-lost-kill-split-0143: our enemy is not on our walk (it unloaded, our Link left the room at the
                // hit) while the server still counts us its owner: kept, applied if it comes back (above).
                late_damage_.push_back({*damage, now_us});
                continue;
            }
            if (o == nullptr || damage->amount < 0) {
                continue;
            }
            if (proto::names_rally_ball(damage->cause)) {
                // P-A: another game's Link sent a rally ball back: a notice for the boss shooter table (ApplyReturn
                // decides), never a hit or a stun. rally_over: it ended there with no return, as little a hit.
                const bool over = damage->cause == static_cast<std::uint8_t>(proto::DamageCause::rally_over);
                if (damage->rally && damage->player_number != self && !over) {
                    o->ball_back_at[damage->player_number] = now_us;  // (its hit on their copy follows: a stun, below)
                }
                if (damage->rally && damage->player_number != self && rally_in_.size() < 16) {
                    rally_in_.push_back({o->address, *damage->rally, damage->player_number, over});
                }
                continue;
            }
            if (const int type = proto::area_cond_type(damage->cause); type >= 0) {
                // design-cool-abilities-owner-request-0152: another player's area ability reached its copy of our enemy:
                // our owner path starts the condition on the real one. Never a hit or a stun of its game's.
                if (damage->player_number != self) {
                    CoopRogueItemsOwner::NoteArea(damage->player_number, type, o->address);
                }
                continue;
            }
            if (proto::is_hook_cause(damage->cause)) {
                // fix-boss-core-hookshot-0152: another player's hook draws its copy of ours: ours goes with it, and at the
                // end takes the hook's hit there at once (ReplayStuns), so our game's AI makes its move from there.
                const std::uint8_t from = damage->player_number;
                const bool drop = damage->cause == static_cast<std::uint8_t>(proto::DamageCause::hook_drop);
                if (from == self || !IsBossOrPart(o->name) || o->dead_at != 0) {
                    continue;
                }
                const bool before = o->pulled.Active(now_us);
                if (!o->pulled.Take(now_us, from, damage->position, o->position, drop)) {
                    notes_.emplace_back("hook pull: P" + std::to_string(from) + "'s hookshot on its copy of our " + o->name +
                                        ": refused (too far, or another player's pull is on)");
                    continue;
                }
                if (!before) {
                    notes_.emplace_back("hook pull: P" + std::to_string(from) + "'s hookshot draws our " + o->name);
                }
                if (drop) {
                    CoopBossGroup::TheCounter().Hit(o->name, from, false, CoopEvery::NowUs() / 1000);  // (their hit on him)
                    o->stun_in_at = now_us > kStunReplayUs ? now_us - kStunReplayUs : 1;
                    o->stun_in_record = damage->hit_record ? *damage->hit_record : CoopHitReplay::kHitTemplate;
                    o->stun_in_from = from;
                    o->stun_in_place = damage->position;
                    o->stun_in_ball = false;
                    o->stun_in_hook = true;
                    // (the hook's own condition too: a Gerudo Thief's or a Lizalfos's stun is that one)
                    o->stun_in_cause = static_cast<std::uint8_t>(proto::DamageCause::hookshot);
                } else if (o->stun_in_at != 0 && o->stun_in_from == from) {
                    o->stun_in_at = 0;  // that hit said as a stun before the hook held it: taken at the end instead
                    o->stun_in_record.reset();
                    o->stun_in_place.reset();
                }
                continue;
            }
            if (damage->amount == 0 && damage->hit_record) {
                // fix-ganon-tail-arm-phase-0153: no hit of its own (that hit came, or comes, as a stun).
                if (const std::uint32_t part = CoopGanonParts::ClaimOf(o->name, *damage->hit_record); part != 0) {
                    if (damage->player_number != self && parts_in_.size() < 16) {
                        parts_in_.push_back({o->address, part, damage->player_number});
                    }
                    continue;
                }
                if (const auto cut = CoopGanonParts::CutOf(o->name, *damage->hit_record); cut.loss > 0) {  // raid
                    if (damage->player_number != self && parts_in_.size() < 64) {
                        parts_in_.push_back({o->address, cut.part, damage->player_number, cut});
                    }
                    continue;
                }
            }
            if (damage->player_number != self) {  // boss-group-hits: that player has hit our boss
                CoopBossGroup::TheCounter().Hit(o->name, damage->player_number, damage->amount > 0,
                                                CoopEvery::NowUs() / 1000);
                CoopBossSistersHold::TheHold().Hit(o->name, damage->player_number, damage->amount > 0,
                                                   CoopEvery::NowUs() / 1000);
            }
            if (damage->player_number != self && o->name == CoopGanonHelpers::kGanon &&
                CoopStunStart::CauseOf(damage->cause, damage->hit_record) ==
                    static_cast<std::uint8_t>(proto::DamageCause::light_arrow)) {
                // Raid (coop_ganon_arrows.h): another player's light arrow on our Ganon. Counted or the last one: it is
                // replayed as any hit, so it is seen here; refused: nothing of it here, as in the hitter's game.
                auto& fight = CoopGanonArrows::TheFight();
                std::lock_guard lock(fight.mutex);
                const auto answer = fight.arrows.Hit(damage->player_number, CoopEvery::NowUs() / 1000);
                if (answer != CoopGanonArrows::Arrows::Answer::game) {
                    notes_.emplace_back("ganon: P" + std::to_string(damage->player_number) + "'s light arrow: " +
                                        std::string(CoopGanonArrows::NameOf(answer)) + " (" +
                                        std::to_string(fight.arrows.Hits()) + " of " + std::to_string(fight.arrows.Needed()) + ")");
                }
                if (answer == CoopGanonArrows::Arrows::Answer::refused && damage->amount == 0) {
                    continue;
                }
            }
            if (damage->player_number != self && IsBossOrPart(o->name)) {
                // design-boss-weak-points-0153: one hit, not two. Their shot was judged by our boss already (JudgeShots):
                // the stun of that same hit is dropped; a DAMAGE that takes life is never dropped (a judged shot takes none).
                o->damage_at[damage->player_number] = std::max<std::uint64_t>(now_us, 1);
                const auto judged = o->judged_at.find(damage->player_number);
                if (damage->amount == 0 && judged != o->judged_at.end() &&
                    CoopWeakPoint::SameHit(judged->second, now_us)) {
                    notes_.emplace_back("boss shot judge: P" + std::to_string(damage->player_number) +
                                        "'s stun on its copy of our " + o->name +
                                        " is the shot judged here just now: one hit, dropped");
                    continue;
                }
            }
            if (damage->amount == 0) {
                // design-enemy-sync phase 4 (step 3): another game's stun on its copy of our enemy. The server hands
                // the enemy to the stunner when it can (session.cpp ai-stuns), whose game then makes the stun; if
                // it is still ours kStunReplayUs from now with no hand-over asked, our game replays the hit
                // (ReplayStuns). design-enemy-sync phase 6: a boss's too (its copy's own stun is bounded at 500 ms,
                // then ours makes it). An older game, or a weak-point hit that moved no hit id, sends no record:
                // nothing to replay.
                if (scrub_hits_shared_ && IsScrubBrother(o->name)) {
                    continue;  // design-deku-scrubs-231-0144: its hit reached our manager as a WORLD_HIT already
                }
                if (damage->player_number != self && IsBossOrPart(o->name) &&
                    !(damage->hit_record && o->reacts && o->life)) {
                    // fix-boss-stun-0152 (3.7): cause guesses A and B, each its own line.
                    const std::string who = "P" + std::to_string(damage->player_number);
                    notes_.emplace_back(
                        !damage->hit_record
                            ? "boss stun guess A: " + who + "'s stun on its copy of our " + o->name +
                                  " came with no hit record: nothing to replay, our boss is not stunned (its "
                                  "weak-point hit there moved no hit id)"
                            : "boss stun guess B: " + who + "'s stun on its copy of our " + o->name +
                                  " has a hit record, but ours " + (o->life ? "takes no hits" : "has no life read") +
                                  " here: not replayed, our boss is not stunned");
                }
                if (damage->player_number != self && damage->hit_record && o->reacts && o->life) {
                    o->stun_in_at = std::max<std::uint64_t>(now_us, 1);
                    o->stun_in_record = damage->hit_record;
                    o->stun_in_from = damage->player_number;
                    o->stun_in_hook = false;
                    o->stun_in_cause = CoopStunStart::CauseOf(damage->cause, damage->hit_record);
                    o->stun_in_place = damage->hit_at;  // fix-owner-boss-guest-stun-0152 (ReplayStuns lands it there)
                    const auto ball = o->ball_back_at.find(damage->player_number);
                    o->stun_in_ball = ball != o->ball_back_at.end() && now_us - ball->second <= kBallFlightUs;
                }
                continue;
            }
            if (!o->life) {
                // Issue 133: an enemy of ours whose life cannot be read, killed in the hitter's game (its copy
                // died there). No life to take it off: dead for everyone, as a kill our game took (said, and
                // deleted by its game's own delete request after kDeadGraceUs if still here).
                if (damage->cause == static_cast<std::uint8_t>(proto::DamageCause::killed) &&
                    damage->player_number != self) {
                    const auto own = owners_.find(o->id);
                    DeadByWrite(*o, own != owners_.end() ? own->second.epoch : 0, now_us, send,
                                "its copy's death in the hitter's game (no life to read)");
                    CreditKill(*o, damage->player_number, self, send);
                    if (IsPicturePerformer(o->name) && o->picture_die_at == 0) {
                        // fix-forest-painting-enemies-0144: our own painting's Poe dies here too (its room logic).
                        StartPictureDeath(*o, now_us, "killed in the hitter's game: ours plays its own death: ");
                    }
                }
                continue;
            }
            if (damage->player_number == self) {
                // Our own hit, sent while ours was a copy and passed back by the server: it crossed the
                // hand-over, so the old owner's life we took there has no such hit in it. Where we kept our own
                // life (an enemy that had less than its old owner's) it is in it already.
                if (!o->handed_took || now_us >= o->returned_until || *o->life <= 0) {
                    continue;
                }
                const std::int32_t from = *o->life;
                const std::int32_t to = std::max(0, from - damage->amount);
                if (IsBossOrPart(o->name)) {
                    // Our game judged this hit on its copy already: into its own Life step, never a write
                    // (to 0 too: the step keeps the game's stops and runs its own death, given once).
                    if (to <= 0 && o->death_given) {
                        continue;
                    }
                    LifeWrite lower{o->address, to, from - to, std::nullopt};
                    lower.direct = true;
                    writes.push_back(lower);
                    if (to <= 0) {
                        o->death_given = true;
                        o->death_by_hit_at = std::max<std::uint64_t>(now_us, 1);
                    }
                    o->life = to;  // a second returned hit in this pass counts from here
                    if (o->hurt_until != 0) {
                        o->hurt_target = std::max(0, o->hurt_target - (from - to));
                    }
                } else {
                    write(*o, to);
                    if (to <= 0) {
                        DeadByWrite(*o, damage->epoch, now_us, send, "our hit that crossed the hand-over");
                    }
                }
                notes_.emplace_back("our own hit crossed the hand-over (" + std::to_string(damage->amount) +
                                    "): taken off the life its old owner gave: " + o->name);
                continue;
            }
            // design-rogue-item-upgrades-0144 P2: another player's item hit with a cond row of theirs on it (its
            // cause, filled only then): our owner path rolls their cond rows on our real enemy.
            if (PropKind(o->id) != CoopRogueProp::Kind::none) {
                o->prop_hit_by = damage->player_number;  // (who broke it: PropGone)
                if (damage->cause == static_cast<std::uint8_t>(proto::DamageCause::prop_hit)) {
                    o->prop_struck_by = damage->player_number;
                }
            } else {
                CoopRogueItemsOwner::Note(damage->player_number, damage->cause, o->address, false);
            }
            std::int32_t amount = damage->amount;
            if (o->blast_credit > 0 && now_us < o->blast_until) {
                // A copy bomb here took this hit already.
                const std::int32_t taken = std::min(o->blast_credit, amount);
                o->blast_credit -= taken;
                amount -= taken;
                if (amount <= 0) {
                    continue;
                }
            }
            if (now_us >= o->debit_until) {
                o->damage_debit = 0;
            }
            o->damage_debit += amount;
            o->debit_until = now_us + kBlastCreditUs;
            if (o->death_by_hit_at != 0 && *o->life > 0 && now_us - o->death_by_hit_at >= kHandedUs) {
                // fix-boss-held-hit-0144: a hit of ours ended it as it came to us, but our game kept it alive (its own
                // stop): no death, so it takes hits again (else Lower refused every other player's for good).
                o->death_given = false;
                o->death_by_hit_at = 0;
            }
            const std::int32_t have = o->hurt_until != 0 ? o->hurt_target : *o->life;
            Lower(*o, std::max(0, have - amount), now_us, writes, damage->player_number, damage->hit_at,
                  damage->hit_record);
            CoopBossAim::TheBoard().HitBy(o->address, damage->player_number, CoopEvery::NowUs());  // steer P2: last hitter
            o->fight_until = now_us + kFightUs;
            if (have > 0 && have - amount <= 0) {
                CreditKill(*o, damage->player_number, self, send);  // row 342 P3: their hit killed it here
            }
            if (!hurt_ && have - amount <= 0) {
                // Hurt off: the life was written, not given as a hit.
                const auto own = owners_.find(o->id);
                DeadByWrite(*o, own != owners_.end() ? own->second.epoch : 0, now_us, send,
                            "life written to 0");
            }
        } else if (const auto* ask = std::get_if<proto::HandoverAsk>(&m)) {
            if (find(ask->id) == nullptr && CoopBombShare::TheOwnBombs().Has(ask->id)) {
                continue;  // native puppets phase 2: the spawn sync answers for its bomb (with the fuse)
            }
            proto::HandoverState state;
            state.id = ask->id;
            state.epoch = ask->epoch;
            if (Object* o = find(ask->id)) {
                o->asked_at = std::max<std::uint64_t>(now_us, 1);  // design-enemy-sync phase 4: a hand-over pending
                state.state = StateOf(*o, now_us);
                // The life it hands over has every DAMAGE we were given in it, taken by our game yet or not
                // (a replay waits up to kHurtWaitUs; Gohma's game never takes one): the new owner's game gets
                // no later chance at them (we are a copy by then), and the server takes off what it passes on
                // after this ask. A life as read gave the boss those hits back at every hand-over.
                if (state.state.life && o->hurt_until != 0 && o->hurt_target < state.state.life->life) {
                    // fix-boss-held-hit-0144: never a boss's death (only its own game's life 0 is one): a killing hit
                    // our game has not taken may be one it refuses (Gohma at 1 outside her eye).
                    state.state.life->life = std::max(IsBossOrPart(o->name) ? 1 : 0, o->hurt_target);
                }
            } else {
                state.state.time = {now_us, 0};
            }
            send.emplace_back(std::move(state));
        } else if (const auto* handed = std::get_if<proto::HandoverState>(&m)) {
            Object* o = find(handed->id);
            if (o != nullptr && LeaveOtherKind(*o, handed->state, now_us)) {
                continue;  // (off our presence too: the server hands it on)
            }
            if (o != nullptr && handed->state.brain) {
                o->brain_in = handed->state.brain;  // row 149: the old owner's blackboard move state, ours to take
            }
            // design-boss-owner-model-0144 P1c (rule 2): a boss goes on from its old owner's last place, the one its
            // move state (above) and its last move were in, not from where its copy was drawn here (a copy delay
            // behind: King Dodongo's roll target and Gohma's wall run were the old owner's, from that place).
            if (o != nullptr && takeover_place_ && IsBoss(o->name) && handed->state.position &&
                Finite(*handed->state.position) &&
                !(mirror_boss_ && CoopBossMirror::MirrorsOwnLink(o->name))) {
                const float d = Distance(o->position, *handed->state.position);
                if (d > kTakeoverPlaceMaxM) {
                    notes_.emplace_back("ours now " + std::to_string(static_cast<int>(d)) +
                                        " m from its old owner's last place: left where it stands: " + o->name);
                } else if (d > kTakeoverPlaceMinM) {
                    PoseWrite w;
                    w.address = o->address;
                    w.position = *handed->state.position;
                    if (handed->state.rotation) {
                        w.rotation = MatOf(*handed->state.rotation);
                    }
                    o->take_place = w;
                    o->take_place_at = std::max<std::uint64_t>(now_us, 1);
                }
            }
            // The old owner's life never has our own hits of the last kDamageSumUs in it (summed here, not sent
            // yet): they come off it, or the hand-over gives that life back. A boss always takes its old owner's
            // life; an enemy only where that is the lower one (its own life has our hits in it otherwise).
            std::int32_t theirs = 0;
            if (o != nullptr && handed->state.life && o->life) {
                theirs = handed->state.life->life;
                const bool takes = IsBossOrPart(o->name) || SplitsAtZero(o->name) || theirs < *o->life;
                if (takes && theirs > 0 && o->hit_sum > 0) {
                    notes_.emplace_back("ours now with a hit of ours not sent yet (" + std::to_string(o->hit_sum) +
                                        "): taken off its old owner's life " + std::to_string(theirs) + ": " +
                                        o->name);
                    theirs = std::max(0, theirs - o->hit_sum);
                }
                o->hit_sum = 0;
                o->hit_place.reset();
                o->hit_record.reset();
                o->handed_took = takes;
                o->handed_until = now_us + kHandedUs;
                o->returned_until = now_us + kHandedUs;
            }
            // The lower life of the two, so an enemy never heals across a
            // hand-over. Its place stays our own enemy's. A boss is the
            // exception: one boss death for everyone holds a copy at 1 (and
            // its own hits lowered it where the owner refused them), so it
            // takes the old owner's life, raised through its own Life step.
            if (o != nullptr && handed->state.life && o->life && theirs > 0 &&
                TakeOwnerLife(*o, theirs, writes, "ours now")) {
                // (a boss: one boss death for everyone held its copy at 1, or its own hits lowered it)
            } else if (o != nullptr && handed->state.life && o->life && IsBossOrPart(o->name) && theirs <= 0 &&
                       theirs < *o->life) {
                // A boss down to 0 (dead in the old owner's game, or our own unsent hit ends it): never written,
                // and only the owner's life 0 is a death. Its own Life step keeps the game's stops and runs its
                // own death here, given once (as a dying copy's in Tick).
                if (!o->death_given) {
                    LifeWrite lower{o->address, theirs, *o->life - theirs, std::nullopt};
                    lower.direct = true;
                    writes.push_back(lower);
                    o->death_given = true;
                    if (handed->state.life->life > 0) {
                        o->death_by_hit_at = std::max<std::uint64_t>(now_us, 1);
                    }
                }
                notes_.emplace_back("ours now at life 0 (" + std::to_string(*o->life) + " > " +
                                    std::to_string(theirs) + "): lowered through its own Life step: " + o->name);
                o->hurt_left = 0;
                o->hurt_until = 0;
            } else if (o != nullptr && handed->state.life && o->life && theirs < *o->life) {
                write(*o, theirs);
                if (theirs <= 0 && ZeroIsDeath(*o)) {
                    // Killed in the old owner's game as it came to us (row 172: a split enemy at 0 is split, its
                    // brood alive: our copy splits by its own Life step and nobody is told a kill).
                    DeadByWrite(*o, handed->epoch, now_us, send, "dead in the hand-over");
                }
            }
        }
    }
    ReplayStuns(self, now_us, writes);
    JudgeShots(self, now_us, writes);
}

void Sync::Guards(std::uint64_t now_us, std::vector<GuardWant>& out) const {
    for (const auto& [address, o] : objects_) {
        if (!IsBossOrPart(o.name)) {
            continue;
        }
        GuardWant w;
        w.address = address;
        const auto owner = owners_.find(o.id);
        if (owner != owners_.end() && owner->second.player != 0 && owner->second.player != self_ &&
            !o.no_hit_in.empty()) {
            const std::uint64_t behind = BehindUs(owner->second.player);
            const std::uint64_t t = now_us > behind ? now_us - behind : 0;
            for (const auto& [at, closed] : o.no_hit_in) {
                if (at > t) {
                    break;
                }
                w.closed = closed;
            }
        }
        out.push_back(w);
    }
}

void Sync::TakeTakeoverPlaces(std::uint64_t now_us, std::vector<PoseWrite>& out) {
    for (auto& [address, o] : objects_) {
        if (!o.take_place) {
            continue;
        }
        const auto owner = owners_.find(o.id);
        if (owner != owners_.end() && owner->second.player == self_ && owner->second.player != 0) {
            notes_.emplace_back("ours now: put at its old owner's last place (" +
                                std::to_string(Distance(o.position, o.take_place->position)).substr(0, 4) +
                                " m from its copy), before its AI's first frame as ours: " + o.name);
            out.push_back(*o.take_place);
            o.position = o.take_place->position;
            o.take_place.reset();
        } else if (now_us < o.take_place_at || now_us - o.take_place_at > kHandedUs) {
            o.take_place.reset();  // never ours (an older hand-over, taken back): left to its owner's samples
        }
    }
}

std::string Sync::StunShownBy(const Object& o) const {
    if (o.animation && IsStunFor(o.name, o.animation->name)) {
        return o.animation->name;
    }
    const Object* boss = HeldByItsBoss(o);
    return boss != nullptr && boss->animation && IsStunFor(boss->name, boss->animation->name) ? boss->animation->name
                                                                                             : std::string();
}

void Sync::StunGuessNotes(Object& o, const Seen& s, std::uint8_t self, std::uint64_t now_us) {
    // fix-boss-stun-0152 (3.7): a stun replayed on our boss, and whether our game then stunned it (guess D if not).
    // Called with o.animation as this walk read it. Handed on or dead meanwhile: no word on the replay.
    if (o.stun_watch_until != 0) {
        const auto own = owners_.find(o.id);
        const std::string who = "P" + std::to_string(o.stun_watch_from);
        const std::uint8_t kind = o.stun_watch_kind;
        const std::string now_plays = s.animation ? s.animation->name : std::string("?");
        if (now_plays != o.stun_watch_was) {
            o.stun_watch_was.clear();  // (the parry of the leg before is over: a parry from now on is of this ball)
        }
        if (own == owners_.end() || own->second.player != self || o.dead_at != 0) {
            o.stun_watch_until = 0;
        } else if (const std::string shown = StunShownBy(o); !shown.empty()) {
            notes_.emplace_back("boss stun: " + who +
                                (kind == 1 || kind == 2 ? "'s returned ball: the knock-down asked of our "
                                 : kind == 3            ? "'s returned ball reached and felled our "
                                                        : "'s replayed stun stunned our ") +
                                s.name + (kind == 1 || kind == 2 ? " made him fall here ('" : " here ('") + shown + "')");
            o.stun_watch_until = 0;
        } else if (kind == 3 && o.stun_watch_was.empty() && now_plays.find("Parry") != std::string::npos &&
                   now_plays.find("Failure") == std::string::npos) {
            // fix/boss-rally-fable-0152: his own answer to the ball: the rally goes on, as in the game alone.
            notes_.emplace_back("boss stun: " + who + "'s returned ball: our " + s.name + " batted it back ('" +
                                now_plays + "'): no knock-down asked");
            o.stun_watch_until = 0;
        } else if (now_us >= o.stun_watch_until && kind == 3) {
            notes_.emplace_back("boss stun: " + who + "'s returned ball reached our " + s.name +
                                " and he neither fell nor batted it back (now '" + now_plays +
                                "'): his own knock-down move is asked");
            knock_downs_.push_back(o.address);
            o.stun_watch_until = now_us + kStunWatchUs;
            o.stun_watch_kind = 1;
        } else if (now_us >= o.stun_watch_until && kind == 1) {
            notes_.emplace_back("boss stun: " + who + "'s returned ball: the knock-down asked of our " + s.name +
                                " played no fall in 1.5 s (now '" + now_plays + "'): asked once more");
            knock_downs_.push_back(o.address);
            o.stun_watch_until = now_us + kStunWatchUs;
            o.stun_watch_kind = 2;
        } else if (now_us >= o.stun_watch_until && kind == 2) {
            notes_.emplace_back("boss stun: " + who + "'s returned ball: RALLY LOST: our " + s.name +
                                " played no fall after two asked knock-downs (now '" + now_plays + "')");
            o.stun_watch_until = 0;
        } else if (now_us >= o.stun_watch_until && o.stun_watch_ball) {
            // fix-phantom-ganon-rally-0152: a player's returned ball must put him down, whatever he does just now: his
            // own knock-down move is asked of him instead (TakeKnockDowns).
            notes_.emplace_back("boss stun: " + who + "'s replayed ball hit on our " + s.name +
                                " played no stun (now '" + (s.animation ? s.animation->name : std::string("?")) +
                                "'): his own knock-down move is asked");
            knock_downs_.push_back(o.address);
            o.stun_watch_until = now_us + kStunWatchUs;  // (did he fall: kind 1 above)
            o.stun_watch_ball = false;
            o.stun_watch_kind = 1;
        } else if (s.animation && s.animation->name == "BombEat") {
            // guest-stun-3 (NEXT2-174): King Dodongo goes down only after he has eaten the bomb, longer than the wait.
            o.stun_watch_until = now_us + kStunWatchUs;
        } else if (now_us >= o.stun_watch_until) {
            notes_.emplace_back("boss stun guess D: " + who + "'s replayed stun on our " + s.name +
                                " was written, but our game played no stun in 1.5 s (now '" +
                                (s.animation ? s.animation->name : std::string("?")) +
                                "'): the replayed hit does not reach its weak-point interrupt");
            o.stun_watch_until = 0;
        }
    }
    // fix-boss-stun-0152 (3.8): a boss copy (not a part) off its owner's newest place or animation for a second
    // (Gohma left hanging in the air at the fight's start): cause guess F, at most once per 10 s.
    if (!(s.name.starts_with("Enemy_DungeonBoss_") || s.name.starts_with("Enemy_MiddleBoss_")) || IsBossPart(s.name)) {
        return;
    }
    const auto owner = owners_.find(o.id);
    if (owner == owners_.end() || owner->second.player == 0 || owner->second.player == self ||
        o.received.empty() || o.own_stun || !Finite(s.position)) {
        o.off_since = 0;
        return;
    }
    const Received& r = o.received.back();
    const float off = Distance(s.position, r.position);
    const std::string_view ours = s.animation ? AnimationBase(s.animation->name) : std::string_view();
    const std::string_view theirs = r.animation ? AnimationBase(r.animation->name) : std::string_view();
    // (an animation not read here or not sent is unknown, no difference)
    if (!(off > kOffPlaceM) && (ours.empty() || theirs.empty() || ours == theirs)) {
        o.off_since = 0;
        return;
    }
    if (o.off_since == 0) {
        o.off_since = std::max<std::uint64_t>(now_us, 1);
        return;
    }
    if (now_us - o.off_since < kOffSayAfterUs ||
        (o.off_said_at != 0 && now_us - o.off_said_at < kOffSayEveryUs)) {
        return;
    }
    o.off_said_at = std::max<std::uint64_t>(now_us, 1);
    char buf[160];
    std::snprintf(buf, sizeof buf, "%.1f m off its owner's newest place (height ours %.1f, P%u's %.1f)", off,
                  s.position[1], static_cast<unsigned>(owner->second.player), r.position[1]);
    notes_.emplace_back("boss copy guess F: our copy of " + s.name + " is " + buf + ", playing '" +
                        std::string(ours) + "' while its owner plays '" + std::string(theirs) + "', for 1 s");
}

bool Sync::BallStunOpen(const Object& o) {
    return (o.stun_in_at != 0 && o.stun_in_ball) ||
           (o.stun_watch_until != 0 && (o.stun_watch_ball || o.stun_watch_kind != 0));
}

void Sync::BallLost(std::uint64_t address, std::uint8_t from, std::uint8_t self, std::uint64_t now_us) {
    const auto it = objects_.find(address);
    if (it == objects_.end() || !CoopBossRally::HasRally(it->second.name)) {
        return;
    }
    Object& o = it->second;
    const std::string who = "P" + std::to_string(from) + "'s returned ball";
    const auto owner = owners_.find(o.id);
    const std::string shown = StunShownBy(o);
    if (owner == owners_.end() || owner->second.player != self || o.dead_at != 0 || (o.life && *o.life <= 0)) {
        notes_.emplace_back(who + ": " + o.name + " is not ours or dead by now: no knock-down asked");
    } else if (!shown.empty()) {
        notes_.emplace_back(who + ": " + o.name + " is down already ('" + shown + "'): no knock-down asked");
    } else if (BallStunOpen(o)) {
        notes_.emplace_back(who + ": a stun of " + o.name + " is on its way: no knock-down asked");
    } else {
        notes_.emplace_back(who + " was lost here: " + o.name + "'s own knock-down move is asked");
        knock_downs_.push_back(o.address);
        o.stun_watch_until = now_us + kStunWatchUs;  // (says whether he fell: StunGuessNotes)
        o.stun_watch_ball = false;
        o.stun_watch_from = from;
        o.stun_watch_kind = 1;
        o.ball_back_at.erase(from);  // (that return is judged here now: their arrow after it is no ball)
    }
}

void Sync::BallReached(std::uint64_t address, std::uint8_t from, std::uint8_t self, std::uint64_t now_us) {
    const auto it = objects_.find(address);
    if (it == objects_.end() || !CoopBossRally::HasRally(it->second.name)) {
        return;
    }
    Object& o = it->second;
    const auto owner = owners_.find(o.id);
    if (owner == owners_.end() || owner->second.player != self || o.dead_at != 0 || (o.life && *o.life <= 0) ||
        !StunShownBy(o).empty() || BallStunOpen(o)) {
        return;  // (not ours, down already, or a stun of it is on its way and watched)
    }
    o.stun_watch_until = now_us + kStunWatchUs;
    o.stun_watch_ball = false;
    o.stun_watch_from = from;
    o.stun_watch_kind = 3;
    o.stun_watch_was = o.animation && o.animation->name.find("Ready") == std::string::npos ? o.animation->name : "";
    o.ball_back_at.erase(from);
}

void Sync::ReplayStuns(std::uint8_t self, std::uint64_t now_us, std::vector<LifeWrite>& writes) {
    for (auto& [address, o] : objects_) {
        if (o.stun_in_at == 0 || now_us < o.stun_in_at || now_us - o.stun_in_at < kStunReplayUs) {
            continue;
        }
        const std::uint8_t from = o.stun_in_from;
        const std::optional<proto::HitRecord> record = std::exchange(o.stun_in_record, std::nullopt);
        const std::optional<proto::Vec3> place = std::exchange(o.stun_in_place, std::nullopt);
        const bool ball = std::exchange(o.stun_in_ball, false) && CoopBossRally::HasRally(o.name);
        const bool hook = std::exchange(o.stun_in_hook, false);
        o.stun_in_at = 0;
        o.stun_in_from = 0;
        const std::uint8_t cause = std::exchange(o.stun_in_cause, std::uint8_t{0});
        const auto owner = owners_.find(o.id);
        const std::string who = "P" + std::to_string(from);
        if (owner == owners_.end() || owner->second.player != self) {
            notes_.emplace_back(who + "'s stun: " + o.name + " was handed on (its new owner's game stuns it)");
            continue;
        }
        if (o.asked_at != 0 && now_us >= o.asked_at && now_us - o.asked_at < kAskPendingUs) {
            // review-0121-b: a hand-over asked of us and not yet answered by owner news: the new owner's state
            // carries the stun; a replay here would stun it twice (here now, there again).
            notes_.emplace_back(who + "'s stun: a hand-over of " + o.name + " is pending: not replayed here");
            continue;
        }
        if (!record || !o.life || !hurt_ || !o.reacts || o.dead_at != 0 || *o.life <= 0) {
            if (record && IsBossOrPart(o.name)) {
                // fix-boss-stun-0152 (3.7): cause guess C.
                notes_.emplace_back("boss stun guess C: " + who + "'s stun on its copy of our " + o.name +
                                    " was not replayed here (" +
                                    (!o.life ? "no life read" : !hurt_ ? "no hurt writer" : !o.reacts ? "takes no hits"
                                                                                                       : "dead") +
                                    "): our boss is not stunned");
            }
            continue;
        }
        if (CoopBossRally::HasRally(o.name)) {
            // fix-phantom-ganon-rally-0152: he is down already (our own return, or another player's): a second hit
            // would start his fall over.
            if (const std::string shown = StunShownBy(o); !shown.empty()) {
                notes_.emplace_back(who + "'s stun on its copy of our " + o.name + ": he is down already ('" + shown +
                                    "'), not replayed");
                continue;
            }
        }
        LifeWrite w;
        w.address = o.address;
        w.life = *o.life;  // (no life change: the hit alone)
        w.stun = true;
        w.hitter = from;
        w.record = record;
        CoopStunStart::NameType(*w.record, cause);  // guest-stun-2: a boss's AI may ask for the item's damage type
        // fix-owner-boss-guest-stun-0152: where it landed in the stunner's game (the DAMAGE 0's hit_at). Without
        // it the replay hit our boss at its origin (Mover::Hit::at = its position), which its weak-point check
        // (King Dodongo's mouth, Gohma's eye, Barinade's body, Big Octo's back) misses: no stun here, so only the
        // stunner's copy showed one and only the stunner could hit (owner 12-21, bubba000).
        w.hit_at = place;
        w.drawn = hook;
        w.hookshot = hook || (IsBossOrPart(o.name) && CoopHitReplay::IsHookshot(*record));
        CoopBossAim::TheBoard().HitBy(o.address, from, CoopEvery::NowUs());  // design-boss-target-steer-0142 P2: last hitter
        {
            std::lock_guard lock(inbox_mutex_);
            const auto place = places_.find(from);
            const std::uint64_t at = place != places_.end() ? place->second.second : 0;
            if (place != places_.end() && (at <= now_us ? now_us - at : at - now_us) < kPlaceStaleUs) {
                w.from = place->second.first;
            }
        }
        // fix-boss-guest-stun-0152: what the record does not bring: the item's own condition. Once: not while ours shows
        // a stun, nor again within kStunEveryUs (a record said twice, two players' stuns).
        if (StunShownBy(o).empty() && (o.stun_started_at == 0 || now_us - o.stun_started_at >= kStunEveryUs)) {
            w.condition = CoopStunStart::ConditionOfCause(cause);
            if (w.condition && o.name == CoopGanonHelpers::kGanon) {
                auto& fight = CoopGanonArrows::TheFight();
                std::lock_guard fight_lock(fight.mutex);
                if (fight.arrows.Held()) w.condition.reset();  // (one arrow of several: no light shock yet)
            }
            if (w.condition) {
                o.stun_started_at = std::max<std::uint64_t>(now_us, 1);
            }
        }
        if (IsBossOrPart(o.name) && StunShownBy(o).empty() &&
            !(o.stun_watch_until != 0 && o.stun_watch_kind != 0)) {  // (a returned ball's watch goes on)
            // fix-boss-stun-0152: did our game stun it? (guess D; not told apart when it is in a stun already)
            o.stun_watch_until = now_us + (ball ? kRallyStunWatchUs : kStunWatchUs);
            o.stun_watch_ball = ball;
            o.stun_watch_from = from;
            o.stun_watch_kind = 0;
        }
        writes.push_back(w);
        o.fight_until = now_us + kFightUs;
        ++stuns_replayed_;
        notes_.emplace_back(who + "'s stun on its copy of our " + o.name +
                            (hook ? " was a hook's, let go now: its hit replayed here"
                                  : " was not handed over in 300 ms (cooldown, far, busy): its hit replayed here") +
                            (place ? std::string(" where it landed") : std::string(" at its origin (no hit place)")) +
                            ", our game makes the stun (item " + std::to_string(cause) + ", " + HitWords(w.record) + ")");
    }
}

std::optional<proto::Vec3> Sync::PlaceOf(std::uint8_t number, std::uint64_t now_us) {
    std::lock_guard lock(inbox_mutex_);
    const auto place = places_.find(number);
    if (place == places_.end()) {
        return std::nullopt;
    }
    const std::uint64_t at = place->second.second;
    return (at <= now_us ? now_us - at : at - now_us) < kPlaceStaleUs ? std::optional<proto::Vec3>(place->second.first)
                                                                     : std::nullopt;
}

void Sync::JudgeShots(std::uint8_t self, std::uint64_t now_us, std::vector<LifeWrite>& writes) {
    for (const CoopWeakPoint::ShotEnd& end : std::exchange(shot_ends_, {})) {
        if (end.player == 0 || end.player == self) {
            continue;
        }
        Object* boss = nullptr;
        std::optional<CoopWeakPoint::BoneTrack::Match> at;
        for (auto& [address, o] : objects_) {
            const auto owner = owners_.find(o.id);
            if (CoopWeakPoint::WeakBone(o.name).empty() || owner == owners_.end() || owner->second.player != self ||
                !o.life || *o.life <= 0 || o.dead_at != 0 || !o.reacts || !hurt_) {
                continue;
            }
            const auto hit = o.weak_bone.Hit(end.at, now_us, OpenWindowUs(end.player));
            if (hit && (!at || hit->off < at->off)) {
                boss = &o;
                at = hit;
            }
        }
        if (boss == nullptr) {
            continue;  // it ended somewhere else: nothing of ours
        }
        Object& o = *boss;
        const std::string who = "boss shot judge: P" + std::to_string(end.player) + "'s shot at our " + o.name + "'s " +
                                std::string(CoopWeakPoint::WeakBone(o.name));
        const auto said = o.damage_at.find(end.player);
        const auto record = shot_record_(end.kind);
        const char* why = !record ? "no hit record of its kind known"
                          : !StunShownBy(o).empty() ? "it is stunned already"
                          : said != o.damage_at.end() && CoopWeakPoint::SameHit(said->second, now_us)
                              ? "their DAMAGE of that hit came first"
                          : o.asked_at != 0 && now_us >= o.asked_at && now_us - o.asked_at < kAskPendingUs
                              ? "a hand-over is pending"
                              : nullptr;
        if (why != nullptr) {
            notes_.emplace_back(who + ": not judged here (" + why + ")");
            continue;
        }
        LifeWrite w;
        w.address = o.address;
        w.life = *o.life;  // (no life change: the hit alone)
        w.stun = true;
        w.judged = true;
        w.hitter = end.player;
        w.record = record;
        w.hit_at = at->at;
        w.way = end.way;
        w.from = PlaceOf(end.player, now_us);
        CoopBossAim::TheBoard().HitBy(o.address, end.player, CoopEvery::NowUs());  // (the board's clock, as every other hit)
        o.judged_at[end.player] = std::max<std::uint64_t>(now_us, 1);
        o.stun_watch_until = now_us + kStunWatchUs;
        o.stun_watch_from = end.player;
        o.fight_until = now_us + kFightUs;
        ++shots_judged_;
        writes.push_back(std::move(w));
        char text[112];
        std::snprintf(text, sizeof text, ": %.2f m off it %u ms ago: one hit for our game to judge (%s)", double(at->off),
                      static_cast<unsigned>(at->ago_us / 1000), end.way ? "its own way" : "no way known");
        notes_.emplace_back(who + text);
    }
}

void Sync::TestOwnHit(std::uint64_t address, std::uint64_t now_us) {
    const auto it = objects_.find(address);
    if (it != objects_.end()) {
        it->second.test_own_hit_until = now_us + kTestOwnHitUs;
    }
}

bool Sync::TestStun(std::string_view name, const std::optional<proto::Vec3>& near, std::uint8_t self) {
    Object* best = nullptr;
    float best_d2 = 0.0f;
    for (auto& [address, o] : objects_) {
        const auto own = owners_.find(o.id);
        if (o.name != name || !IsBossOrPart(o.name) || own == owners_.end() || own->second.player == 0 ||
            own->second.player == self) {
            continue;
        }
        float d2 = 0.0f;
        if (near) {
            for (std::size_t i = 0; i < 3; ++i) {
                const float d = o.position[i] - (*near)[i];
                d2 += d * d;
            }
        }
        if (best == nullptr || d2 < best_d2) {
            best = &o;
            best_d2 = d2;
        }
    }
    if (best == nullptr) {
        return false;
    }
    best->stun_due = true;
    return true;
}

// design-copy-most-life-0142 P0 (count only, nothing written): does a boss copy's most life ever differ from its
// owner's? A raise through the copy's Life step (the refill raise above) cannot pass the copy's own most, so a copy
// whose most is lower stays behind its owner for the whole fight. Counted per boss / boss-part copy (the raise's
// scope; a plain enemy copy follows its owner only down): a difference held kMostHoldUs is said once, and its end.
//
// P1 (follow; LICHII_COOP_MOST_FOLLOW=0: count only): a noted difference where the owner's most is HIGHER is written
// into the copy's Life component once (MostWrite; not while a hit of ours is on its way, not while it dies), then read
// back over kMostCheckUs (the walk reads the copy's most each pass): "kept" marks the copy behind its owner's life so
// the existing raise through its own Life step levels its current life; "put back" (the game wrote its own most again)
// is tried again, kMostTries in all, then left (P0's count goes on). A LOWER owner's most is logged only: that the
// game's Life step clamps current life to a lowered most is not proven (Not proven 3), and current life is never
// written.
void Sync::NoteMost(Object& o, std::int32_t owner_max, bool holding, std::uint64_t now_us) {
    if (!IsBossOrPart(o.name) || owner_max <= 0 || o.max <= 0) {
        return;  // (an older owner's or a lifeless sample: no most to compare)
    }
    o.owner_max = owner_max;
    const bool dying = o.dead_at != 0 || o.owner_life_zero || (o.life && *o.life <= 0);
    if (o.most_asked != 0 && owner_max != o.most_asked) {
        o.most_asked = 0;  // (the owner's most moved: the read-back of the old one no longer matters)
    }
    if (o.most_asked != 0) {
        // P1's read-back: the walk has read the copy's most since the write was asked.
        if (o.max == o.most_asked) {
            ++most_kept_;
            notes_.emplace_back("copy most " + std::to_string(o.max) + " kept (its owner's): " + o.name);
            o.most_asked = 0;
            o.most_tries = 0;
            if (o.owner_life && o.life && *o.owner_life > *o.life) {
                o.owner_life_rose = true;  // (the raise through its own Life step levels its current life now)
                o.refill_behind = true;
            }
        } else if (now_us - o.most_asked_at >= kMostCheckUs) {
            ++most_put_back_;
            o.most_given_up = o.most_tries >= kMostTries;
            notes_.emplace_back("copy most " + std::to_string(o.most_asked) + " put back to " + std::to_string(o.max) +
                                " by the game (try " + std::to_string(o.most_tries) + ")" +
                                (o.most_given_up ? ": left as the game keeps it" : "") + ": " + o.name);
            o.most_asked = 0;
        } else {
            return;  // (on its way)
        }
    }
    if (owner_max == o.max) {
        if (o.most_noted) {
            ++most_level_again_;
            notes_.emplace_back("copy most level again (" + std::to_string(o.max) + "): " + o.name);
        }
        o.most_differs_since = 0;
        o.most_noted = false;
        return;
    }
    if (dying) {
        return;  // (not while it dies: its life is ending, its most decides nothing)
    }
    if (o.most_differs_since == 0) {
        o.most_differs_since = std::max<std::uint64_t>(now_us, 1);
    } else if (!o.most_noted && now_us - o.most_differs_since >= kMostHoldUs) {
        o.most_noted = true;
        ++most_differs_;
        notes_.emplace_back("copy most " + std::to_string(o.max) + ", its owner's " + std::to_string(owner_max) +
                            ": " + o.name);
        if (most_follow_ && owner_max < o.max) {
            notes_.emplace_back("copy most above its owner's: left (lowering not proven): " + o.name);
        }
    }
    // P1: follow a higher owner's most, once per noted difference (again after a put back, kMostTries in all).
    if (most_follow_ && o.most_noted && owner_max > o.max && !holding && !o.most_given_up && o.address != 0) {
        most_writes_.push_back({o.address, owner_max});
        ++most_written_;
        ++o.most_tries;
        o.most_asked = owner_max;
        o.most_asked_at = std::max<std::uint64_t>(now_us, 1);
        notes_.emplace_back("copy most " + std::to_string(o.max) + " -> " + std::to_string(owner_max) +
                            " (its owner's): written: " + o.name);
    }
}

// design-copy-most-life-0142 P0: every kMostCountUs, when anything changed in the window, one count line: copies that
// came to differ, came level again, and still differ (noted and not level yet).
void Sync::CountMost(std::uint64_t now_us) {
    if (most_count_at_ == 0 || now_us < most_count_at_) {
        most_count_at_ = std::max<std::uint64_t>(now_us, 1);
        return;
    }
    if (now_us - most_count_at_ < kMostCountUs) {
        return;
    }
    most_count_at_ = now_us;
    const std::size_t differs = most_differs_ - most_differs_said_;
    const std::size_t level = most_level_again_ - most_level_said_;
    if (differs == 0 && level == 0) {
        return;
    }
    most_differs_said_ = most_differs_;
    most_level_said_ = most_level_again_;
    std::size_t still = 0;
    for (const auto& [id, o] : objects_) {
        still += o.most_noted ? 1 : 0;
    }
    notes_.emplace_back("copy most count (30 s): differs " + std::to_string(differs) + ", level again " +
                        std::to_string(level) + ", never level " + std::to_string(still));
}

bool Sync::TakeOwnerLife(Object& o, std::int32_t owner_life, std::vector<LifeWrite>& writes, std::string_view why) {
    // Row 172: a split enemy grows back to full life in its owner's game; its copy (never healed by hits) takes
    // that life at a hand-over too, so the new owner's Floormaster is not left at the split's 0.
    if (!(IsBossOrPart(o.name) || SplitsAtZero(o.name)) || !o.life || owner_life <= 0 || owner_life == *o.life) {
        return false;
    }
    if (owner_life > *o.life) {
        // Less life than its owner's (held at 1 by HeldLifeStep, or lowered by its own hits): raised through its own
        // Life step (a heal), so one hit never kills a near-full boss (Barinade).
        LifeWrite raise;
        raise.address = o.address;
        raise.life = owner_life;
        raise.heal = true;
        writes.push_back(raise);
        notes_.emplace_back(std::string(why) + " with less life than its old owner's (" + std::to_string(*o.life) +
                            " < " + std::to_string(owner_life) + "): raised through its own Life step: " + o.name);
        o.life = owner_life;
    } else {
        // More life than its owner's (its game refused the owner's replayed hits): the owner's damage goes into its
        // own Life step, never a write. A plain lower life waited for a replay that never came (hs-boss-full
        // 20261115-122137: B took Gohma at 21 while A's was 17, "nothing given"), so every hand-over healed her,
        // and only the player who kept her could wear her down (boss-hits, tracker 104).
        LifeWrite lower{o.address, owner_life, *o.life - owner_life, std::nullopt};
        lower.direct = true;
        lower.owner_life = true;  // (past our game's own life stops: the old owner's game judged those hits)
        writes.push_back(lower);
        notes_.emplace_back(std::string(why) + " with more life than its old owner's (" + std::to_string(*o.life) +
                            " > " + std::to_string(owner_life) + "): lowered through its own Life step: " + o.name);
    }
    o.hurt_left = 0;
    o.hurt_until = 0;
    return true;
}

// fix-boss-life-late-parts-0152: a boss copy's owner's life, as a life for its own Life step: no hit of ours when it
// falls (late_left), and past the copy's own life stops (LifeWrite::owner_life).
void Sync::GiveOwnerLife(Object& o, std::int32_t life, std::uint64_t now_us, std::vector<LifeWrite>& writes,
                         bool replay_over) {
    ++boss_hits_stepped_;
    LifeWrite w{o.address, life, 0, std::nullopt};
    w.owner_life = true;
    w.replay_over = replay_over;
    writes.push_back(w);
    if (!replay_over) {  // (in the wait hurt_left holds that fall already)
        o.late_left = std::max(0, *o.life - life);
        o.late_until = now_us + kHurtLateUs;
    }
}

// fix-boss-life-late-parts-0152: a boss hit again and again inside kHurtWaitUs (a combo on its weak point): each hurt
// whose own wait is over and that its game did not take goes to its Life step now, not after the last hit of all.
// The replay it stands in for is over: the game keeps one waiting record, and a later hit's is in it.
void Sync::GiveOldHurts(Object& o, std::uint8_t self, std::uint64_t now_us, std::vector<LifeWrite>& writes) {
    std::optional<std::int32_t> to;
    while (!o.hurt_steps.empty() && o.hurt_steps.front().due <= now_us) {
        to = o.hurt_steps.front().life;
        o.hurt_steps.erase(o.hurt_steps.begin());
    }
    const auto own = owners_.find(o.id);
    if (to && o.owner_life && own != owners_.end() && own->second.player != self) {
        to = std::max(*to, *o.owner_life);  // (a refill of its owner's in the wait)
    }
    if (!to || *to <= 0 || !o.life || *o.life <= *to || o.death_given || o.dead_at != 0 || own == owners_.end() ||
        own->second.player == 0 || CopyBossDying(o)) {
        return;  // (a death waits for the end of the wait: its own rules, below)
    }
    ++hurt_missed_;
    if (own->second.player == self) {  // (another player's hits on our boss: as at the end of the wait)
        ++boss_hits_stepped_;
        LifeWrite w{o.address, *to, *o.life - *to, std::nullopt};
        w.direct = true;
        w.again = o.hurt_given;  // (its life as read may not show the last give yet: asleep, paused)
        writes.push_back(w);
    } else {
        GiveOwnerLife(o, *to, now_us, writes, true);
    }
    o.hurt_given = *o.life - *to;
    notes_.emplace_back("a hit the boss's game did not take, more came since: life " + std::to_string(*to) +
                        " given to its own Life step: " + o.name);
}

void Sync::KeepBossLives(std::uint8_t self, std::vector<LifeWrite>& writes) {
    for (auto& [address, o] : objects_) {
        const auto own = owners_.find(o.id);
        if (own == owners_.end() || own->second.player == self || own->second.player == 0) {
            continue;  // ours (our game judged it all along) or no owner known
        }
        if (o.dead_at != 0 || o.owner_life_zero || !o.owner_life || o.death_given) {
            continue;  // its owner said it died (it dies here too), its death was given here, or no owner's life heard
        }
        // Our own hits of the last kDamageSumUs (summed, never sent now) are not in the owner's life: they come
        // off it, as at a hand-over (H3), or the session's end gives that life back.
        if (!IsBossOrPart(o.name)) {
            continue;  // an enemy copy is never healed (the native rule)
        }
        std::int32_t life = *o.owner_life;
        if (o.hit_sum > 0) {
            notes_.emplace_back("the session ended with a hit of ours not sent yet (" + std::to_string(o.hit_sum) +
                                "): taken off its owner's life " + std::to_string(life) + ": " + o.name);
            life = std::max(0, life - o.hit_sum);
            o.hit_sum = 0;
            o.hit_place.reset();
            o.hit_record.reset();
        }
        if (life > 0) {
            TakeOwnerLife(o, life, writes, "the session ended: our copy");
            continue;
        }
        // Our unsent hit ends it: the boss is ours alone now, so this is its death, never a write. Its own Life
        // step takes the rest and runs its own death, given once (as the hand-over's boss at 0).
        if (o.life && *o.life > 0 && !o.death_given) {
            LifeWrite lower{o.address, 0, *o.life, std::nullopt};
            lower.direct = true;
            writes.push_back(lower);
            o.death_given = true;
            notes_.emplace_back("the session ended: our copy at life 0 (" + std::to_string(*o.life) +
                                " > 0): lowered through its own Life step: " + o.name);
            o.hurt_left = 0;
            o.hurt_until = 0;
        }
    }
}

bool Sync::ZeroIsDeath(const Object& o) const {
    return !SplitsAtZero(o.name) || BroodDone(o.id);
}

bool Sync::BroodDone(const coop::protocol::ObjectId& root) const {
    const auto b = broods_.find(root);
    return b != broods_.end() && !b->second.members.empty() &&
           std::includes(b->second.dead.begin(), b->second.dead.end(), b->second.members.begin(),
                         b->second.members.end());
}

void Sync::NoteBroodDeaths(const std::map<std::uint64_t, const Seen*>& now_seen) {
    for (const auto& [address, o] : objects_) {
        if (now_seen.contains(address)) continue;
        if (!(o.life && *o.life <= 0) && !(o.animation && IsDeathAnimation(o.animation->name))) continue;
        // By the brood's own list, not the walk's links: a root already off the walk links nobody.
        for (auto& [root, b] : broods_) {
            if (b.members.contains(o.id)) b.dead.insert(o.id);
        }
    }
}

void Sync::CreditKill(Object& o, std::uint8_t killer, std::uint8_t self, std::vector<proto::Message>& send) {
    // One killer per enemy: the first DAMAGE that took its life to 0 here (design-form-unlock-counts 4.4).
    if (!credit_kills || !o.kill_credited.empty() || killer == 0 || killer == self || killer > proto::kMaxPlayers ||
        !o.name.starts_with("Enemy_") || o.name.size() > proto::kMaxActorNameChars) {
        return;
    }
    if (CoopKillGate::IsHall(scene_)) {
        // design-form-unlock-counts 2b step 5: no kill counts in the Boss Rush hall, for anyone (the gate's rule 2).
        notes_.emplace_back("kill credit: none in the hall (" + scene_ + "): " + o.name);
        return;
    }
    if (rogue_run_on_) {
        // design-rogue-bosses B0: no kill counts in a Trial run, for anyone (the gate's Why::rogue): a run's
        // mini-boss or any of its enemies is never a form unlock kill.
        notes_.emplace_back("kill credit: none in a Trial run: " + o.name);
        return;
    }
    o.kill_credited.insert(killer);
    // design-form-unlock-counts 2b step 1 (review n2): marked in the same call, before our enemy's death procedure
    // can run, so the count gate refuses our own game's count of it (rule 4); the killer's game adds it.
    CoopKillGate::TheTable().MarkCredited(o.address);
    SendCredit(killer, o.name, send);
}

std::optional<proto::KillOwed> Sync::OweKill(const proto::KillCredit& credit) {
    const auto now_ms = static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
                                                       std::chrono::steady_clock::now().time_since_epoch())
                                                       .count());
    auto& kills = CoopKillOwed::TheKills();
    std::lock_guard lock(kills.mutex);
    return kills.ledger.Note(credit, CoopEnemyFormsUnlock::SharedKill(credit.enemy), now_ms);
}

void Sync::SendCredit(std::uint8_t player, const std::string& enemy, std::vector<proto::Message>& send) const {
    const proto::KillCredit credit{proto::kPlayerSelf, player, enemy};
    send.push_back(credit);
    // After it, never before: that game counts the credit, then takes its number (coop_kill_owed.h Taken).
    if (const auto owed = owe_kill ? owe_kill(credit) : std::nullopt) {
        send.push_back(*owed);
    }
}

void Sync::CreditOurCounter(const std::string& enemy) {
    if (const auto c = CoopEnemyFormsUnlock::CounterFor(enemy)) {
        CoopEnemyFormsUnlock::Credit(c->hash);
    }
}

void Sync::PublishKillGate(std::uint8_t self) const {
    std::vector<CoopKillGate::Table::Member> members;
    for (const auto& [address, o] : objects_) {
        if (address == 0 || !o.name.starts_with("Enemy_")) {
            continue;
        }
        const auto owner = owners_.find(o.id);
        const bool copy = owner != owners_.end() && owner->second.player != 0 && owner->second.player != self;
        members.push_back(CoopKillGate::Table::Member{address, copy, !copy && !o.kill_credited.empty()});
    }
    CoopKillGate::TheTable().Publish(members);
}

void Sync::ShareKill(Object& o, std::uint8_t self, std::uint64_t now_us, std::vector<proto::Message>& send) {
    if (!credit_kills || !o.name.starts_with("Enemy_") || o.name.size() > proto::kMaxActorNameChars ||
        !CoopEnemyFormsUnlock::SharedKill(o.name) || CoopKillGate::IsHall(scene_) ||
        rogue_run_on_) {  // (design-rogue-bosses B0: no kill counts in a Trial run, a run's mini-boss included)
        return;
    }
    const bool theirs = !o.kill_credited.empty();  // another player's last hit: the gate refused our own count (rule 4)
    const bool ours = o.ours_hit_at != 0;          // our own hit: our game counted it (rule 6)
    if (!theirs && !ours) {
        return;  // no player's hit: nobody (rule 5)
    }
    for (const std::uint8_t p : PlayersInOurScene(self, now_us)) {
        if (p <= proto::kMaxPlayers && o.kill_credited.insert(p).second) {
            SendCredit(p, o.name, send);
        }
    }
    if (theirs && credit_self) {
        credit_self(o.name);
    }
    notes_.emplace_back(std::string("shared kill (a boss the game keeps dead, or a mini-boss fight): credited to every player in the scene") +
                        (theirs ? " and to us" : "") + ": " + o.name);
}

void Sync::TallyDeath(Object& o) {
    if (!o.tallied && o.name.starts_with("Enemy_")) {
        o.tallied = true;
        ++CoopDeeds::Tally().enemies;  // the dungeon report card
    }
}

void Sync::NoteRogueDeath(Object& o) {
    if (!rogue_ids_.contains(o.id)) {
        return;
    }
    o.rogue_death_said = true;
    if (rogue_dead_.insert(o.id).second) {
        rogue_deaths_.push_back({o.id, o.name, o.position});
        notes_.emplace_back("rogue: a run enemy's death said here (" + std::to_string(o.id.maker) + "." +
                            std::to_string(o.id.value) + "): a kill of the run: " + o.name);
    }
}

void Sync::DeadByWrite(Object& o, std::uint16_t epoch, std::uint64_t now_us,
                       std::vector<proto::Message>& send, const char* why) {
    if (!o.reacts || o.dead_at != 0 || o.dead_said) {
        return;
    }
    o.dead_at = now_us;  // deleted kDeadGraceUs later if still here (Removes)
    NoteRogueDeath(o);  // fix-trial-p2-kills-count-0144: a kill given by a hand-over or a hit is the run's kill
    if (o.id.kind == proto::ObjectKind::placed) {
        proto::ObjectRemove r;
        r.id = o.id;
        r.epoch = epoch;
        r.reason = proto::RemoveReason::dead;
        r.position = o.position;
        send.emplace_back(r);
        o.dead_said = true;
    }
    notes_.emplace_back(std::string("dead by ") + why + ", said to the others: " + o.name);
}

std::string Sync::OwnerAnimationNow(const Object& o) {
    return !o.received.empty() && o.received.back().animation ? o.received.back().animation->name : std::string{};
}

void Sync::Lower(Object& o, std::int32_t life, std::uint64_t now_us,
                 std::vector<LifeWrite>& writes, std::uint8_t hitter,
                 const std::optional<proto::Vec3>& hit_at, const std::optional<proto::HitRecord>& record) {
    if (!o.life) {
        return;
    }
    // Only enemies take a hit through the game (they flinch, lose a head, are
    // knocked back); a pot, a crate or an animal gets its life written.
    if (!hurt_ || !o.reacts) {
        writes.push_back({o.address, life, 0, {}});
        o.life = life;
        return;
    }
    if (o.death_given && IsBossOrPart(o.name)) {
        // enemies-dying-01111: its death went to its own Life step once already; the owner's life-0 samples that
        // keep coming are that same death, never a new killing blow to replay (run 20261122-092813: King
        // Dodongo's copy got A's killing blow ~50 times, each refused by the dying copy).
        return;
    }
    const std::int32_t from = o.hurt_until != 0 ? o.hurt_target : *o.life;
    if (life >= from) {
        return;
    }
    if (o.hurt_until == 0) {
        o.hurt_steps.clear();
        o.hurt_given = 0;
    }
    if (IsBossOrPart(o.name)) {
        o.hurt_steps.push_back({life, now_us + kHurtWaitUs});
    }
    // The game takes it off itself; the walk sees the drop and does not
    // count it as our hit. o.life stays as read until then.
    LifeWrite w{o.address, life, from - life, std::nullopt};
    w.hitter = hitter;
    w.hit_at = hit_at;
    w.record = record;
    {
        std::lock_guard lock(inbox_mutex_);
        const auto place = places_.find(hitter);
        const std::uint64_t at = place != places_.end() ? place->second.second : 0;
        if (place != places_.end() &&
            (at <= now_us ? now_us - at : at - now_us) < kPlaceStaleUs) {
            w.from = place->second.first;
        }
    }
    writes.push_back(w);
    o.hurt_left += from - life;
    o.hurt_target = life;
    o.hurt_until = now_us + kHurtWaitUs;
}

void Sync::Poses(std::uint64_t now_us, std::vector<PoseWrite>& out, bool draws) const {
    namespace bl = coop::presence::blend;
    for (const auto& [address, o] : objects_) {
        bl::JumpBlend peek;  // !draws: a look at the places between two draws: the drawn copy's blend stays as it is
        if (!draws) {
            peek = o.blend;
        }
        bl::JumpBlend& blend = draws ? o.blend : peek;
        if (o.received.empty() || now_us < o.received.back().time ||
            now_us - o.received.back().time > kPoseStaleUs) {
            blend.Reset();  // design-sync-smoothness-0152 P3: not placed: its next placement is a first one
            continue;
        }
        const auto owner = owners_.find(o.id);
        if (owner == owners_.end() || owner->second.player == 0 || owner->second.player == self_) {
            blend.Reset();
            continue;
        }
        if (PropKind(o.id) == CoopRogueProp::Kind::chest) {
            blend.Reset();
            continue;  // it stands where it was made; its lid is its own game's to play (Plays)
        }
        if (ActsInOurEvent(o)) {
            blend.Reset();
            continue;  // our event places it; after it, eased to its owner's place (row 347)
        }
        // Shown as late as its owner's puppet (report 37: that owner's delay, coop_show_delay.h).
        // A boss's or part's never goes back when that delay grows (ShownTime): its place, its owner's bones and its
        // animation are of one moment, and stand still for those few ms together.
        const std::uint64_t t = ShownTime(o, owner->second.player, now_us);
        const std::uint64_t behind = now_us > t ? now_us - t : 0;
        CoopCopyDelay::Table::Drawn(owner->second.player, now_us);  // S1: its one delay covers what its copies need
        PoseWrite w;
        w.address = address;
        const Received& last = o.received.back();
        std::optional<proto::Quat> rotation;
        // build-sync-enemies-0144 P3: a moving copy drawn past its newest sample is starved (coop_copy_delay.h).
        // Only while it is still run on (kExtrapolateUs): past that its owner stopped sending (it fell asleep or out
        // of the owner's reach, its stop was lost), which says nothing about the line; counted, each such copy
        // weighed ~150 starved draws (up to kPoseStaleUs) and raised its owner's delay on a clean LAN.
        if ((t <= last.time || t - last.time <= kExtrapolateUs) && last.velocity && Finite(*last.velocity) &&
            (*last.velocity)[0] * (*last.velocity)[0] + (*last.velocity)[1] * (*last.velocity)[1] +
                    (*last.velocity)[2] * (*last.velocity)[2] > kCopyMovingSq) {
            CoopCopyDelay::Instance().Show(owner->second.player, t > last.time, now_us);
            w.starved = t > last.time;  // design-boss-copy-smooth-0151 S5
        }
        w.past_newest = t > last.time;
        w.behind_us = behind;
        w.bones = IsBossOrPart(o.name) && !o.death_given && o.dead_at == 0 && !o.dead_now &&
                  !(o.life && o.max > 0 && *o.life <= 0) && !(o.owner_life && o.max > 0 && *o.owner_life <= 0);
        // design-sync-smoothness-0152 P3 (coop/presence/blend.hpp): the target is the curve through the owner's
        // samples with their velocities (was a straight line: a kink at every 20/s sample), past the newest one an
        // eased run-on that rests at kExtrapolateUs (was full speed, then a dead stop, then a snap back).
        bl::Point at{};
        bool moving = false;  // the target has a speed to give the game (unset: still)
        float explained = 0.0f;  // how fast its owner says it moves here (JumpBlend: more is a jump)
        const auto speed_of = [](const Received& r) {
            return r.velocity && Finite(*r.velocity) ? bl::Length(*r.velocity) : 0.0f;
        };
        // design-boss-copies-0152 P1: a rests until one send step before b when nothing came between them (its owner
        // had nothing to say). Not a hand-over's stand-in: that one's copy moves on from where it stood.
        const std::uint64_t send_step = SampleStepUs(IsBossOrPart(o.name));
        // Nor one that still turned as it came to a (on the spot its speed is 0): the gap is then lost samples, and it
        // turns on through them.
        const auto held_from = [&o, &speed_of, send_step](std::size_t i) {  // (from i - 1 to i)
            const Received& a = o.received[i - 1];
            const float v = speed_of(a);
            const bool turned = i >= 2 && !o.received[i - 2].seed && Turned(o.received[i - 2].rotation, a.rotation);
            return bl::HeldFrom(a.time, o.received[i].time, !a.seed && !turned && v * v <= kCopyMovingSq, send_step);
        };
        // How fast the samples turn it from the one before i to i (JumpBlend::Turn; a stand-in's turn is a jump).
        const auto turn_rate = [&o, &held_from](std::size_t i) {
            if (i == 0 || i >= o.received.size()) {
                return 0.0f;
            }
            const Received& a = o.received[i - 1];
            const Received& b = o.received[i];
            if (a.seed || !a.rotation || !b.rotation) {
                return 0.0f;
            }
            return bl::Angle(bl::Mul(*b.rotation, bl::Conj(*a.rotation))) /
                   (static_cast<float>(b.time - held_from(i)) / 1e6f);
        };
        float turning = 0.0f;  // (the pair shown and the one before it: a draw may step over a sample)
        if (t >= last.time) {
            explained = speed_of(last);
            const bool fresh = last.velocity && Finite(*last.velocity);
            at = fresh ? bl::RunOn(last.position, *last.velocity, t - last.time, kExtrapolateUs)
                       : bl::Point{last.position, {}};
            moving = fresh && t - last.time < kExtrapolateUs;  // past the run-on it rests
            rotation = last.rotation;
            turning = turn_rate(o.received.size() - 1);
        } else if (t <= o.received.front().time) {
            at.position = o.received.front().position;
            rotation = o.received.front().rotation;
        } else {
            std::size_t i = 1;
            while (o.received[i].time <= t) {
                ++i;
            }
            const Received& a = o.received[i - 1];
            const Received& b = o.received[i];
            turning = std::max(turn_rate(i), turn_rate(i - 1));
            const std::uint64_t from = held_from(i);
            const std::uint64_t span = b.time - from;
            const float f = t > from ? static_cast<float>(t - from) / static_cast<float>(span) : 0.0f;
            at = t < from ? bl::Point{a.position, {}}  // (held)
                 : a.velocity && b.velocity
                     ? bl::Hermite(a.position, b.position, *a.velocity, *b.velocity, f, span)
                     : bl::Line(a.position, b.position, f, static_cast<float>(span) / 1e6f);
            moving = Finite(at.velocity);
            // Two real samples: their chord is real motion. A hand-over's stand-in (row 392, seed) is where our
            // copy stood, not the new owner's: the way from it to the new owner's first sample is a jump.
            explained = std::max(speed_of(a), speed_of(b));
            if (!a.seed) {
                const proto::Vec3 chord{b.position[0] - a.position[0], b.position[1] - a.position[1],
                                        b.position[2] - a.position[2]};
                explained = std::max(explained, bl::Length(chord) / (static_cast<float>(span) / 1e6f));
            }
            if (a.rotation && b.rotation) {
                rotation = Nlerp(*a.rotation, *b.rotation, f);
            } else {
                rotation = b.rotation ? b.rotation : a.rotation;
            }
        }
        // Row 385: its owner holds it (the owner's slot 0 plays the lifted command): held still between places.
        w.still = last.animation && CoopSensorClaim::Carried(AnimationBase(last.animation->name));
        if (w.still) {  // row 414: its owner holds it: that player's real Player holds our copy (object_hold)
            w.held_by = owner->second.player;
            w.held_strong = true;
        }
        if (IsBoss(o.name) && at.position[1] < o.first_position[1] - kBossFallBelowStartM) {
            ++boss_copies_kept_;
            blend.Reset();
            continue;  // row 178: the owner's boss fell out of its room: ours stays in it
        }
        // P3: a jump of the target between two draws (a lost sample's return, an owner change: the new owner's
        // copy was drawn BehindUs late) is taken up by an offset that halves every 60 ms; kBlendMaxM (a boss or
        // part kBlendMaxBossM) or more is a real teleport, shown at once. A held copy follows its holder exactly.
        if (w.still) {
            blend.Reset();
        }
        bl::V3 shown_speed{};
        const std::uint32_t blends_before = blend.blends;
        w.position = blend.Draw(at.position, moving ? at.velocity : bl::V3{}, explained, now_us,
                                  IsBossOrPart(o.name) ? bl::kBlendMaxBossM : bl::kBlendMaxM, &shown_speed);
        if (rotation) {  // design-boss-copies-0152 P1: its turn takes up a jump as its place does
            w.rotation = MatOf(blend.Turn(*rotation, turning, now_us));
        } else {
            blend.ResetTurn();
        }
        if (draws && blend.blends != blends_before) {
            CoopSmoothStats::Instance().Blend(bl::Length(blend.offset));  // design-sync-smoothness-0152 P0
        }
        if ((moving || blend.offset != bl::V3{}) && Finite(shown_speed)) {
            w.velocity = shown_speed;  // the derivative actually shown
        }
        out.push_back(w);
    }
}

void Sync::Looks(std::uint64_t now_us, std::vector<LookWant>& out) const {
    for (const auto& [address, o] : objects_) {
        LookWant w;
        w.address = address;
        const auto owner = owners_.find(o.id);
        const bool copy = owner != owners_.end() && owner->second.player != 0 && owner->second.player != self_;
        if (copy && !o.received.empty() && now_us >= o.received.back().time &&
            now_us - o.received.back().time <= kPoseStaleUs) {
            // The sample shown now (as late as its pose): the newest at or before that time, else the oldest.
            const Received& shown = o.received[ShownAt(o, ShownTime(o, owner->second.player, now_us))];
            // design-enemy-sync phase 4: the owner's look always (one red flash, the owner's, also for our own hit;
            // before, it was held back kReactHoldUs after our hit for the copy's own flash).
            w.look = shown.look.value_or(proto::ObjectLook{});
        }
        out.push_back(w);
    }
}

void Sync::Statuses(std::uint64_t now_us, std::vector<StatusWant>& out) const {
    for (const auto& [address, o] : objects_) {
        StatusWant w;
        w.address = address;
        w.name = o.name;
        const auto owner = owners_.find(o.id);
        const bool copy = owner != owners_.end() && owner->second.player != 0 && owner->second.player != self_;
        if (copy) {
            w.from = 2;  // stale until a fresh sample says
            if (!o.received.empty() && now_us >= o.received.back().time &&
                now_us - o.received.back().time <= kPoseStaleUs) {
                // The sample shown now (as late as its pose, as Looks), so the ice breaks with its own break-out.
                w.from = 0;
                w.status = o.received[ShownAt(o, ShownTime(o, owner->second.player, now_us))].status;
            }
        }
        out.push_back(std::move(w));
    }
}

void Sync::SetStatusWorn(const std::vector<std::uint64_t>& worn) {
    for (auto& [address, o] : objects_) {
        o.status_worn = std::find(worn.begin(), worn.end(), address) != worn.end();
    }
}

float FrameAfter(float frame, float rate, std::int64_t age_us) {
    if (!std::isfinite(frame) || !std::isfinite(rate)) {
        return 0.0f;
    }
    const float after = frame + rate * 30.0f * static_cast<float>(age_us) / 1e6f;
    return std::isfinite(after) && after > 0.0f ? after : 0.0f;
}

std::string ChestOpening(std::string_view actor) {
    if (!actor.starts_with("Obj_TBox_")) {
        return {};  // the Treasure Chest Shop's (Obj_HrlCity_Shop_TBox_*) keeps its game's own
    }
    // The packs that bring AS/Obj_TBox_A_02 (A_02, A_03, their NoBake): its
    // "FrontOpen". The others bring only AS/Obj_TBox_A_01: "FrontOpenSmall".
    return actor.starts_with("Obj_TBox_A_02") || actor.starts_with("Obj_TBox_A_03") ? "FrontOpen"
                                                                                    : "FrontOpenSmall";
}

bool IsWeb(std::string_view actor) {
    return actor.starts_with("Obj_") && actor.find("SpiderWeb") != std::string_view::npos;
}

bool CoversOwnReaction(const PlayWish& wish, std::string_view slot_name) {
    if (wish.slot != 0 || slot_name.empty()) {
        return false;
    }
    if (wish.keep_own_death && IsDeathAnimation(slot_name) && !IsDeathAnimation(wish.name)) {
        return true;
    }
    const auto stun = [&wish](std::string_view n) {
        return IsStunAnimation(n) && !(wish.fall_is_move && n.starts_with("Fall"));
    };
    if (wish.keep_own_stun && stun(slot_name) && !stun(wish.name)) {
        return true;  // a boss copy's own stun (row 169; phase 6: until Sync::BossStunPasses's bound)
    }
    // design-enemy-sync phase 4 (review-0121-b): the gate still lets a gated plain copy's own plain stun play (the
    // design's N4 fallback, coop_copy_gate.h `passes` = IsPlainStunAnimation, until the N4 line is seen in an owner's
    // log). That stun is then not covered either, or the Mover would put the owner's animation over it every frame
    // the copy's AI plays it (two writers for the stun's length). Same predicate as the gate's; both go together.
    // Phase 6: not for a boss (Pass::boss_stun / none: its own stun is keep_own_stun's above, bounded).
    return wish.gate && !wish.boss && IsPlainStunAnimation(slot_name) && !IsPlainStunAnimation(wish.name);
}

bool GatesCopy(std::string_view name, bool reacts, bool npc, bool guard, bool in_event, const PlayWish& wish) {
    // enemy-sync phase 6: a boss or its part too (its own time, our event and its death, takes it out of the
    // Plays before the Mover: CoopBossNative::Table::CopiesRunningOwn).
    return reacts && !npc && !guard && !in_event && (name.starts_with("Enemy_") || IsBossOrPart(name)) &&
           wish.slot == 0 && !wish.keep_own_death;
}

bool DeathReadFromAnimation(std::string_view name, bool reacts, bool life_read) {
    if (life_read) {
        return false;  // (a life that can be read sends its fall as hits)
    }
    if (IsPicturePerformer(name)) {
        return true;  // PictureDeathHere
    }
    if (!reacts || IsBossOrPart(name)) {
        return false;
    }
    const GroupPart* part = PartOf(name);
    return part == nullptr || !part->boss;  // LifelessKillHere
}

bool PlaysOver(std::string_view slot_name, std::string_view only_over) {
    if (only_over.empty()) {
        return true;
    }
    while (true) {
        const std::size_t bar = only_over.find('|');
        const std::string_view part = only_over.substr(0, bar);
        if (!part.empty() && slot_name.find(part) != std::string_view::npos) {
            return true;
        }
        if (bar == std::string_view::npos) {
            return false;
        }
        only_over.remove_prefix(bar + 1);
    }
}

void Sync::Object::NotePlayStart(const Received& shown, std::uint64_t place_time, PlayWish& wish) const {
    // The play a sample shows on the wish's slot: its name and the owner's count of it (-1: not sent).
    const auto play_of = [&wish](const Received& r) -> std::pair<const proto::Animation*, std::int32_t> {
        const auto count = [&r](std::size_t i) { return i < r.anim_plays.size() ? std::int32_t{r.anim_plays[i]} : -1; };
        if (wish.slot == 0) {
            return {r.animation ? &*r.animation : nullptr, count(0)};
        }
        for (std::size_t i = 0; i < r.slots.size(); ++i) {
            if (r.slots[i].slot == wish.slot) {
                return {&r.slots[i].animation, count(i + 1)};
            }
        }
        return {nullptr, -1};
    };
    wish.place_time = place_time;
    const auto [now, count] = play_of(shown);
    if (now == nullptr) {
        return;
    }
    const Received* first = nullptr;
    const proto::Animation* first_play = nullptr;
    for (auto r = received.rbegin(); r != received.rend(); ++r) {
        if (r->time > shown.time) {
            continue;
        }
        const auto [play, n] = play_of(*r);
        if (play == nullptr || play->name != now->name || n != count) {
            // Another play before it: its start was seen (a hand-over's stand-in is no owner's sample: not told).
            if (first != nullptr && !r->seed) {
                wish.started = first->time;
                const float rate = std::isfinite(first_play->rate) && first_play->rate > 0.0f ? first_play->rate : 1.0f;
                wish.started_age_ms = first_play->frame / rate * 1000.0f / 30.0f;
            }
            return;
        }
        first = &*r;
        first_play = play;
    }
}

std::size_t Sync::PlayedAt(const Object& o, std::uint8_t owner, std::uint64_t now_us) const {
    // design-boss-copies-0152 P2, design-sync-all-0152 S2: a copy's animation is its owner's where its place is shown,
    // not the newest (put on as it came, a move started ~80 ms before the body did, and the next sample set its
    // frame back). Switched off (BossShownTimeOn, EnemyShownTimeOn): the newest, run back by the delay.
    return OnShownTime(o) ? AnswerAt(o, owner, ShownAt(o, ShownTime(o, owner, now_us))) : o.received.size() - 1;
}

std::int64_t Sync::PlayAge(const Object& o, std::size_t at, std::uint8_t owner, std::uint64_t now_us) {
    // Shown as late as the pose (its owner's delay); no further ahead than a pose is.
    const auto behind = static_cast<std::int64_t>(ShownDelayUs(owner));
    // (With a later sample here it runs on to the shown time, however far that sample is.)
    const std::int64_t late = static_cast<std::int64_t>(now_us - o.received[at].time) - behind;
    return at + 1 < o.received.size() ? late
                                      : std::clamp<std::int64_t>(late, -behind, static_cast<std::int64_t>(kExtrapolateUs));
}

std::optional<Sync::KeptPlay> Sync::KeepPlay(const Object& o, std::uint8_t owner, std::uint64_t now_us) const {
    if (o.received.empty() || now_us < o.received.back().time || now_us - o.received.back().time > kPoseStaleUs) {
        return std::nullopt;  // (nothing of its owner's is shown)
    }
    const std::size_t at = PlayedAt(o, owner, now_us);
    const Received& shown = o.received[at];
    if (shown.seed) {
        return o.kept_play;  // changed hands again before a sample came: what it shows runs on
    }
    KeptPlay kept;
    kept.shown = shown;
    if (at > 0) {
        kept.before = o.received[at - 1];
    }
    kept.owner = owner;
    kept.age = PlayAge(o, at, owner, now_us);
    kept.since = now_us;
    kept.loop = OnShownTime(o) ? shown.loop : o.frame_loop.Length();
    kept.slot_loops = o.slot_loops;
    kept.hurt_since = HurtSince(o, at);
    return kept;
}

void Sync::Plays(std::uint64_t now_us, std::vector<PlayWish>& out) const {
    for (const auto& [address, e] : endings_) {
        // The Forest Temple's ice plays its own "Melt" once (from frame 0), as its AI does before it dies.
        if (e.end == CoopObstacleEnd::End::thaw && !e.failed && e.seen_us == 0 && now_us - e.since_us < kThawUs) {
            out.push_back({address, kThaw, 1.0f, 0.0f, 1, 0, {}});
        }
    }
    for (const auto& [address, show] : chest_shown_) {
        // deku-visuals-b: first its own opening (the lid), only over its
        // closed idle, from frame 0 (sample 1: its frame is set once).
        if (!show.lid_done) {
            out.push_back({address, show.opening, 1.0f, 0.0f, 1, 0, kChestClosedIdle});
            continue;
        }
        // Issue 195: a chest opened elsewhere shows its open idle; played
        // again only over its closed idle (sample 2: its frame is set once).
        // Right after the lid it is played once over the finished opening.
        out.push_back({address, kChestOpenIdle, 1.0f, 0.0f, 2, 0, show.took ? std::string(kChestClosedIdle)
                                                                             : show.idle_over});
    }
    for (const auto& [address, o] : objects_) {
        // Row 175: our painting's own death, cut off by an owner's play already on its way: played again (from
        // frame 0, once a sample) over whatever else it shows, so its room logic goes on.
        if (o.picture_die_at != 0 && now_us >= o.picture_die_at && now_us - o.picture_die_at < kPictureReplayUs &&
            !o.picture_die.empty() && !o.picture_replayed && o.animation && !IsDeathAnimation(o.animation->name)) {
            out.push_back({address, o.picture_die, 1.0f, 0.0f, o.picture_die_at, 0, o.animation->name});
            continue;
        }
        if (o.received.empty() || now_us < o.received.back().time ||
            now_us - o.received.back().time > kPoseStaleUs) {
            continue;
        }
        const auto owner = owners_.find(o.id);
        if (owner == owners_.end() || owner->second.player == 0 || owner->second.player == self_) {
            continue;
        }
        // A Trial run's chest is opened in the game of the Link who opens it: its owner's closed pose played on a copy
        // would shut the lid over that Link's opening. What the others see of it is its feature's to play.
        if (PropKind(o.id) == CoopRogueProp::Kind::chest) {
            continue;
        }
        // Our event waits for the animation it gave it: the owner's frame set on it at each sample put Ganon's Crystal
        // back in 'C01_Tail' for the owner's whole scene, and our first shot could not end (the Draw prompt 50 s late).
        if (ActsInOurEvent(o)) {
            continue;
        }
        const bool on_time = OnShownTime(o);
        const std::size_t at = PlayedAt(o, owner->second.player, now_us);
        // S5: only the hand-over's stand-in yet: the old owner's play runs on, as that owner's (its own sample's time and
        // count: nothing is played or framed anew).
        const KeptPlay* const kept = o.received[at].seed && o.kept_play ? &*o.kept_play : nullptr;
        const Received& last = kept != nullptr ? kept->shown : o.received[at];
        const Received* const before = kept != nullptr ? (kept->before ? &*kept->before : nullptr)
                                       : at > 0        ? &o.received[at - 1]
                                                       : nullptr;
        const std::uint8_t whose = kept != nullptr ? kept->owner : owner->second.player;
        const auto& wanted = last.animation;
        if (!wanted || wanted->name.empty()) {
            continue;
        }
        // Row 386: the owner's LOD stand-in ('Wait_ModelOnlyLOD': its game plays it for an actor far from its own
        // Link, walking or not) is never put on a copy, which is near ours. Put there it showed a frozen, T-posed
        // model sliding along the owner's places (owner rc4: 641 plays, 378 of them over the copy's own AI's
        // 'Walk'). The copy's own AI animates it until the owner plays a real animation again (an aliased copy's
        // slot is given back by the Mover's Unalias, as for any copy no longer wished). An enemy whose own AI then
        // plays another animation than the owner's near our Link wakes for it as before (issue 132: handed to us).
        // Not a boss or its part: their brains are held on their own path (CoopBossNative), left as they were.
        if (IsLodAnimation(wanted->name) && !IsBossOrPart(o.name)) {
            continue;
        }
        // Row 175: a painting that died here plays its own death; the owner's animation is not put on it.
        if (o.picture_die_at != 0) {
            continue;
        }
        const float rate = std::isfinite(wanted->rate) && wanted->rate > 0.0f ? wanted->rate : 1.0f;
        const std::int64_t age = kept != nullptr ? kept->age + static_cast<std::int64_t>(now_us - kept->since)
                                                 : PlayAge(o, at, owner->second.player, now_us);
        out.push_back({address, wanted->name, rate, FrameAfter(wanted->frame, rate, age),
                       last.time, 0, {}});
        if (!last.anim_plays.empty()) {  // design-boss-copy-smooth-0151 S1
            out.back().play_count = last.anim_plays[0];
            out.back().owner = whose;
        }
        if (o.play_frame) {
            // Townspeople and enemies (coop_npc_anim.h): the playing frame,
            // run on as fast as the owner's last two samples show it running.
            PlayWish& wish = out.back();
            wish.play_frame = true;
            // A guard's own reaction is a hand-over (issue 191), an enemy's
            // its wake (issue 157): no alias hides them.
            // Row 386: a shared animal's is aliased as a townsperson's. Unaliased, the copy's own AI asked for its
            // own animation every frame and the Mover put the owner's back the next (owner rc4 game-out-A 16249..:
            // "copy plays 'Lifted' ... (its own AI: 'Walk')" for the whole carry): the held Cucco flapped between
            // its walk and 'Lifted', and every other owner animation (Walk, Turn, Stop) the same. Its own reaction
            // to our Link is not lost: our Link's lift plays 'Lifted' in its slot over the alias (the game plays
            // a name the slot does not show), the walk reads it and the carry claim takes it (CoopSensorClaim).
            wish.alias = (o.npc && !o.guard) || o.name.starts_with("Animal_");
            wish.loop = kept != nullptr ? kept->loop : on_time ? last.loop : o.frame_loop.Length();
            wish.run = rate;
            if (before != nullptr && before->animation && before->animation->name == wanted->name) {
                wish.run = CoopNpcAnim::SeenRate(before->animation->frame, before->time, wanted->frame, last.time, rate);
            }
            wish.frame =
                CoopNpcAnim::Wrapped(FrameAfter(wanted->frame, wish.run, age), wish.loop);
        }
        // Row 175: its own death (or a boss's own stun, row 169) here is read from its own animation: never covered
        // by the owner's (CoversOwnReaction). design-enemy-sync phase 4: a plain enemy's own stun is covered (its
        // stun is the owner's: the stunner's game once handed over, or the owner's replay of the hit).
        out.back().keep_own_death = DeathReadFromAnimation(o.name, o.reacts, o.life.has_value());
        // Phase 6: a boss's own stun only until its bound (BossStunPasses: 500 ms after its DAMAGE 0, still a copy).
        out.back().boss = IsBossOrPart(o.name);
        // fix-king-dodongo-down-hit-one-screen-0152: never once its owner's gets up: he would lie in this game alone.
        out.back().keep_own_stun = out.back().boss && BossStunPasses(o.stun_at, now_us) &&
                                   !UpFromDown(o.name, OwnerAnimationNow(o));
        out.back().fall_is_move = coop::protocol::anim::FallIsOwnMove(CoopEnemyBase::Of(o.name));
        out.back().gate = GatesCopy(o.name, o.reacts, o.npc, o.guard, in_event_, out.back());
        // design-boss-copies-0152 P0: the place is shown at this owner's time (Poses: run on past the last sample at most
        // kExtrapolateUs).
        const std::uint64_t place_time = static_cast<std::uint64_t>(static_cast<std::int64_t>(last.time) + age);
        if (out.back().boss) {
            o.NotePlayStart(last, place_time, out.back());
        } else if (out.back().gate && o.own_flinch_at != 0 && now_us >= o.own_flinch_at) {
            // design-sync-all-0152 S4 (coop_own_hit.h): our own hit on it, and what its owner shows of it.
            const std::uint64_t answer_us = AnswerHoldUs(kHitNoWakeUs, owner->second.player);
            if (const std::uint64_t past = now_us - o.own_flinch_at; past <= answer_us + kOwnHitKeepUs) {
                PlayWish& wish = out.back();
                wish.own_hit = o.own_flinch_at;
                // (not over another player's hit, known here and shown a little later)
                const std::uint64_t coming = HurtSince(o, o.received.size() - 1);
                const std::uint64_t first = o.own_flinch_before != 0 ? o.own_flinch_before : o.own_flinch_at;
                wish.own_hit_opens = past <= kOwnHitOpensUs &&
                                     (coming == 0 || coming >= first + CoopHitWindow::kAnswerSoonestUs);
                wish.own_hit_answer_us = answer_us;
                wish.owner_hurt = HurtSince(o, at);
            }
        }
        // Issue 150: a boss's other slots (Gohma's eye guard and eyelids,
        // whose AS events open and close the eye's guard). Without them
        // each game's copy kept its own AI's guard: the eye stood open for
        // one player and guarded for the other.
        for (const proto::SlotAnimation& s : last.slots) {
            if (s.animation.name.empty()) {
                continue;
            }
            const float r = std::isfinite(s.animation.rate) && s.animation.rate > 0.0f
                                ? s.animation.rate
                                : 1.0f;
            out.push_back({address, s.animation.name, r, FrameAfter(s.animation.frame, r, age),
                           last.time, s.slot, {}});
            if (const auto index = static_cast<std::size_t>(&s - last.slots.data()) + 1;
                index < last.anim_plays.size()) {  // design-boss-copy-smooth-0151 S1
                out.back().play_count = last.anim_plays[index];
                out.back().owner = whose;
            }
            if (o.play_frame) {
                // design-boss-copy-smooth-0151 P1: every other slot by its playing frame too (the owner sends +0x10c
                // for them), inside its own loop, run as fast as its last two samples show it running.
                PlayWish& wish = out.back();
                wish.play_frame = true;
                wish.boss = true;
                o.NotePlayStart(last, place_time, wish);
                const auto n = static_cast<std::size_t>(&s - last.slots.data());
                wish.loop = !on_time                    ? SlotLoop(kept != nullptr ? kept->slot_loops : o.slot_loops, s.slot)
                            : n < last.slot_loop.size() ? last.slot_loop[n]
                                                        : 0.0f;
                wish.run = r;
                if (before != nullptr) {
                    for (const proto::SlotAnimation& b : before->slots) {
                        if (b.slot == s.slot && b.animation.name == s.animation.name) {
                            wish.run = CoopNpcAnim::SeenRate(b.animation.frame, before->time, s.animation.frame,
                                                             last.time, r);
                        }
                    }
                }
                wish.frame = CoopNpcAnim::Wrapped(FrameAfter(s.animation.frame, wish.run, age), wish.loop);
            }
        }
    }
}

void Sync::ChestPlayHeld(std::uint64_t address, std::uint64_t now_us) {
    if (const auto it = chest_shown_.find(address); it != chest_shown_.end() && !it->second.took) {
        it->second.since_us = now_us;
    }
}

std::vector<CoopArmCut::Off> Sync::ArmsOff(const std::vector<PlayWish>& plays) const {
    std::vector<CoopArmCut::Off> out;
    const auto boss = std::find_if(objects_.begin(), objects_.end(),
                                   [](const auto& e) { return e.second.name == CoopArmCut::kBoss; });
    if (boss == objects_.end()) return out;
    for (const PlayWish& p : plays) {
        const auto o = objects_.find(p.address);
        if (p.slot == 0 && p.name == CoopArmCut::kBreak && o != objects_.end() && o->second.name == CoopArmCut::kArm) {
            out.push_back({p.address, boss->first, p.frame});
        }
    }
    return out;
}

std::vector<CoopObstacleEnd::Ask> Sync::EndAsks(std::uint64_t now_us) const {
    std::vector<CoopObstacleEnd::Ask> out;
    for (const auto& [address, e] : endings_) {
        const std::uint64_t past = now_us - e.since_us;
        const bool thaw = e.end == CoopObstacleEnd::End::thaw;  // its Melt first, then its death
        if (e.failed || e.end == CoopObstacleEnd::End::part || (thaw && past < kThawUs) ||
            past >= kEndAskUs + (thaw ? kThawUs : 0) || (e.end == CoopObstacleEnd::End::burn && e.seen_us != 0)) {
            continue;
        }
        out.push_back({address, e.end, e.at, e.hash});
    }
    return out;
}

std::set<std::uint64_t> Sync::Endings() const {
    std::set<std::uint64_t> out;
    for (const auto& [address, e] : endings_) {
        if (!e.failed) out.insert(address);
    }
    return out;
}

std::vector<std::uint64_t> Sync::Removes() const {
    std::vector<std::uint64_t> out(hidden_.begin(), hidden_.end());
    out.insert(out.end(), refused_.begin(), refused_.end());
    out.insert(out.end(), dead_.begin(), dead_.end());
    // design-child-ids-0142 phase 1: our own actor bound to a slot whose owner removed it (the director never made
    // it, so it is not the director's to delete).
    for (const auto& [address, key] : slot_bound_) {
        // A310: not under our event (a boss's child is no partner of it, so CoopGuard keeps it back within 8 m only).
        if (const auto d = decided_.find(key); d != decided_.end() && d->second.removed && !HeldByOurEvent(address) &&
                                               !SleeperOfOurs(address, key)) {
            out.push_back(address);
        }
    }
    return out;
}

// Bound to its owner's, whose own went back to sleep: ours too. A dead one goes as before.
bool Sync::BoundSleeper(std::uint64_t address, std::uint64_t key) const {
    const auto d = decided_.find(key);
    const auto o = objects_.find(address);
    return d != decided_.end() && d->second.removed && !d->second.dead && !d->second.said_dead &&
           SleepsInItsHolder(d->second.name) && !dead_.contains(address) &&
           !(o != objects_.end() && o->second.life && *o->second.life <= 0);
}

bool Sync::SleeperOfOurs(std::uint64_t address, std::uint64_t key) const {
    if (!BoundSleeper(address, key)) {
        return false;
    }
    const auto& slot = decided_.at(key).slot;
    return slot && self_ != 0 && OwnerOf(slot->maker) == self_;
}

// PR 497: the boss became ours while such a child was still awake (her old owner left in the middle of the attack): it
// is our AI's now. Forgotten just before the walk, which finds it new in our boss's holder and shares it as ours: never
// a walk without it, or the native boss table drops its entry. Until then Removes and HolderSleeps leave it out.
void Sync::FreeSleepersOfOurs(std::uint8_t self) {
    if (self == 0 || self != self_) {
        return;
    }
    for (auto it = slot_bound_.begin(); it != slot_bound_.end();) {
        if (!SleeperOfOurs(it->first, it->second)) {
            ++it;
            continue;
        }
        if (ours_now_.size() < 64) {
            ours_now_.push_back(it->first);
        }
        Decided& d = decided_.at(it->second);
        d.slot_bound = false;
        d.replaced = false;
        d.address = 0;
        owners_.erase(d.id);
        objects_.erase(it->first);
        bound_.erase(it->first);
        it = slot_bound_.erase(it);
    }
}

std::vector<std::uint64_t> Sync::HolderSleeps() const {
    std::vector<std::uint64_t> out;
    for (const auto& [address, maker] : refused_sleep_) {
        out.push_back(address);
    }
    for (const auto& [address, key] : slot_bound_) {
        if (BoundSleeper(address, key) && !SleeperOfOurs(address, key)) {
            out.push_back(address);
        }
    }
    return out;
}

} // namespace CoopObjects
