// SPDX-License-Identifier: GPL-3.0-or-later
// boss-down-limit-rest: what the limit per down (coop_boss_down.h) asks the running game for the bosses with no rally.
#ifndef COOP_BOSS_DOWN_GAME_H
#define COOP_BOSS_DOWN_GAME_H

#include <cstdint>
#include <map>
#include <optional>
#include <string_view>

#include "coop/protocol/messages.hpp"

namespace CoopBossDown {

// Who is in a boss's fight is not who he can aim at: a player close beside our own Link, with the shield up or swinging has
// no body here he could go at (CoopPuppet::FightCandidatePlace), and fights him all the same. So both below go by the
// places the others send, and by a body here only for one whose place is not known.
// The object walk, while a boss stands in our scene: the others' places there.
void NoteSentPlaces(std::map<std::uint8_t, coop::protocol::Vec3> places);
// Another player who is not down is near him (CoopBossAim::kAreaM, as the rally counts them). Every game can tell,
// the boss's owner or not, and a swimmer counts too.
bool AnotherUpNear(const coop::protocol::Vec3& boss_at);
// Everyone who is up near him, our Link too and a Villain not: bit n - 1, player n.
std::uint16_t PlayersUpNear(const coop::protocol::Vec3& boss_at, const std::optional<coop::protocol::Vec3>& our_link);
// The animation of a hit he takes (a "Damage" one).
bool IsHitReaction(std::string_view animation);

}  // namespace CoopBossDown

#endif
