// SPDX-License-Identifier: GPL-3.0-or-later
#include "coop_rogue_pots_game.h"

#include <array>
#include <chrono>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>

#include "common/logging.h"
#include "coop/protocol/messages.hpp"
#include "coop_dbno_game.h"
#include "coop_enemy_forms_game.h"
#include "coop_hook.h"
#include "coop_hud.h"
#include "coop_mod_data.h"
#include "coop_objects.h"
#include "coop_puppet.h"
#include "coop_rogue_arena.h"
#include "coop_rogue_effects_game.h"
#include "coop_rogue_effects_link.h"
#include "coop_rogue_effects_link_game.h"
#include "coop_rogue_grants.h"
#include "coop_rogue_level.h"
#include "coop_rogue_pots.h"
#include "coop_rogue_prop_game.h"
#include "coop_rogue_spawn.h"

namespace CoopRoguePotsGame {
namespace {

using CoopRogueFeatures::Now;

CoopRoguePots::Pots g_pots;   // (the module's lock is held in every call)

std::uint64_t SteadyMs() {
    return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
                                          std::chrono::steady_clock::now().time_since_epoch())
                                          .count());
}

bool OurLinkStands() {
    return CoopDbno::OurLinkState() == CoopDbno::State::up && CoopObjects::OurLinkLife().value_or(1) > 0;
}

// Our game's part of a power (design-trial-pots-and-drops-0153 4.2): the fairy fills our own Link's life, never a downed
// one's; a flash or a flare starts on the enemies our game answers for, round the breaker.
void Give(const CoopRoguePots::Gift& g) {
    using CoopRoguePots::Power;
    if (g.what == Power::fairy) {
        if (OurLinkStands()) {
            CoopRogueGrants::Queue(CoopRogueLevel::kFillerHeart, 1);
            // (the game's own full heal look; our Link is hidden while we are an enemy)
            if (!CoopEnemyFormsGame::OurFormOn()) CoopRogueEffectsLinkGame::Look(CoopRogueEffectsLink::kHealFullKey);
        }
    } else {
        const std::string_view row = g.what == Power::flash ? "power_flash" : "power_ember";
        const auto at = g.ours ? std::nullopt : CoopPuppet::ShownPlace(g.by);
        if (g.ours || at) {
            CoopRogueEffectsGame::FireOnce(row, at ? std::optional(std::array<float, 3>{(*at)[0], (*at)[1], (*at)[2]})
                                                   : std::nullopt);
        } else {
            LOG_INFO(Core, "coop: rogue: {} of P{}: they are not shown here, nothing started", row,
                     static_cast<unsigned>(g.by));
        }
    }
    std::string name;
    if (!g.ours) {
        for (const auto& [number, player] : CoopModData::Players()) {
            if (number == g.by) name = player;
        }
        if (name.empty()) name = "P" + std::to_string(g.by);
    }
    const std::string found = g.ours ? "You found " : name + " found ";
    CoopHook::LocalNotice(found + (g.what == Power::fairy   ? "a fairy: full life for everyone standing!"
                                   : g.what == Power::flash ? "a Deku flash: the enemies nearby are stunned!"
                                                            : "Din's flare: the enemies nearby burn!"));
}

void OnStep(const Now& n) {
    auto& props = CoopRoguePropGame::TheProps();
    CoopRoguePots::Frame f;
    f.run = n.run;
    f.owner = n.owner;
    f.in_arena = n.in_arena;
    f.session = n.session;
    f.props = n.props;
    f.self = n.session ? CoopModData::MyNumber() : std::uint8_t{0};
    f.now_ms = SteadyMs();
    if (n.session) {
        for (std::uint8_t p = 1; p <= coop::protocol::kMaxPlayers; ++p) {
            if (p == f.self) continue;
            if (const auto at = CoopPuppet::ShownPlace(p)) {
                f.mates.push_back({(*at)[0], (*at)[1], (*at)[2]});
                const auto life = CoopHud::PlayerLife(p);
                f.hurt = f.hurt || (life && life->life > 0 && life->life * 2 <= life->max &&
                                    CoopDbno::StateOfPlayer(p) == CoopDbno::State::up);
            }
        }
    }
    f.hurt = f.hurt || (n.owner && OurLinkStands() && CoopRogueGrants::Snapshot().hearts_low);
    const CoopRogueArena::Row& row = CoopRogueArena::RowOf(n.run.arena);
    if (n.owner) f.table = CoopRogueSpawn::ArenaSpots(props.LastLook().scene).size();
    f.circle = row.Circle();
    f.centre_x = row.centre_x;
    f.centre_z = row.centre_z;
    for (const std::string& line : g_pots.Step(props, f)) LOG_INFO(Core, "coop: {}", line);
    for (const CoopRoguePots::Gift& g : g_pots.TakeGifts()) {
        if (n.in_arena) Give(g);
    }
}

}  // namespace

CoopRogueFeatures::Feature Line() {
    return {.name = "pots",
            .key = CoopRogueWire::kPotsKey,
            .prop = true,
            .least = CoopRoguePots::kBody,
            .pack = [](const Now&) { return g_pots.Pack(); },
            .on_value = [](const Now&, std::uint8_t, std::span<const std::uint8_t> body) { g_pots.OnValue(body); },
            .on_step = &OnStep,
            .on_run_end = [](const Now&) { g_pots.End(); },
            .on_take_over = [](const Now&) { g_pots.TakeOver(); }};
}

unsigned BrokenByMe() { return g_pots.BrokenByMe(); }
unsigned PowerTaken() { return g_pots.PowerTaken(); }

}  // namespace CoopRoguePotsGame
