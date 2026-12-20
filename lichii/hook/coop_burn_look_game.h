// SPDX-License-Identifier: GPL-3.0-or-later
//
// design-rogue-stun-burn-0145 B1 / B2: the game side of the burn look (coop_burn_look.h): its svc caller (registered at
// the first listed body: none listed = no caller, no read, no call), the facts it reads (the actor present, its
// Condition bit 0) and its lines in the log.
#pragma once

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace CoopBurnLookGame {

// B1: CoopRogueItemsGame's StartCond asked Burning (type 0) on our own enemy 'actor' ('main': the game's main base).
void Owner(std::uint64_t actor, std::string name, std::uint64_t main);
// B2 (the objects calc, each frame): the copies of others' enemies StatusLooks wears burning now (actor, name). None
// and none before: nothing (no caller, no read).
void Copies(const std::vector<std::pair<std::uint64_t, std::string>>& worn, std::uint64_t main);
// B2: sharing stopped (StatusLooks' EndAll): every copy's flame stops.
void EndCopies();

}  // namespace CoopBurnLookGame
