// SPDX-License-Identifier: GPL-3.0-or-later
// build-twinrova-sisters-idle-0144 P2 (rca-twinrova-sisters-idle-0144): Twinrova's sisters whose battle manager went
// silent. The manager counts down to its next attack order only while neither sister has her lock flag set (nor an attack
// on). A flag left on, as after an owner change in the middle of her move, stops the orders for good: both only fly, no
// beam comes to reflect, and the fight cannot be won. Table::Publish's P1 clears it at every hand-over. This is the net for
// every other way there.
// build-twinrova-idle-2-0144 (rca-twinrova-idle-2-0144): the manager also gives orders while no attack can start (12-17,
// try 3: orders went on, no attack for 374 s), so the net judges by attack starts too. It acts only while our game owns
// and fights both (a game no longer their owner never acts), when no order came for 25 s or no attack started for 45 s
// (healthy gaps 11-37 s), at most three times until the next attack start. The cause of the lasting idle is not proven,
// so its line names the state (both sisters' blackboard bools, verbs and places, our Link's place, the frames since the
// last order and attack) and each try acts differently, so the log shows which one frees them:
//   try 1: both flags cleared, both choose again (as before);
//   try 2: flags cleared, Kotake chooses again now, Koume kStaggerSteps later (they no longer turn in step);
//   try 3: flags cleared, our manager's newest order of each type put into both again (the take-over's replay path).
// Solo lists no boss: nothing runs.
#pragma once

#include <cstdio>
#include <optional>
#include <string>
#include <vector>

#include "coop_boss_native.h"
#include "coop_boss_orders.h"
#include "coop_brain_state.h"

namespace CoopBossSisters {

inline constexpr std::uint64_t kStaggerSteps = 240;  // try 2: Koume's re-choice after Kotake's (4 s)

// fix-boss-takeover-edges-0145 (1): the one consumer of the native table's lock clears, in a session (TakeLockClears)
// and at its end (EndSession's): each sister's flag through the board's ClearLock (its write: the game's own setter, in
// CoopBrainState::Table::Step; at a session's end the board keeps her entry for that write only). Returns the sisters
// not on the board (gone or loading: not cleared).
inline std::vector<std::uint64_t> DeliverLockClears(CoopBrainState::Table& board,
                                                    const std::vector<std::uint64_t>& sisters) {
    std::vector<std::uint64_t> missing;
    for (const std::uint64_t sister : sisters) {
        if (!board.ClearLock(sister)) {
            missing.push_back(sister);
        }
    }
    return missing;
}

// Once a frame. `blocked`: an event runs, our Link is down, a Mirror Shield cycle is on, our menu is open, no session.
// `link`: our Link's place (the line). Returns the log line when it acted.
inline std::optional<std::string> Step(CoopBossOrders::Table& orders, CoopBossNative::Table& bosses,
                                       CoopBrainState::Table& board, bool blocked,
                                       const std::optional<coop::protocol::Vec3>& link = std::nullopt) {
    const std::uint64_t attacks = bosses.TakeSisterAttackStarts();  // (taken every frame: never kept for later)
    const auto ours = orders.OurSisters();
    const bool fight = ours && bosses.OwnsFight(ours->kotake) && bosses.OwnsFight(ours->koume);
    const auto silent = orders.ManagerSilent(blocked || !fight, attacks);
    if (!silent) {
        return std::nullopt;
    }
    const auto secs = [](std::uint64_t frames) { return std::to_string(frames / 60); };
    std::string place = "?";
    if (link) {
        char at[64];
        std::snprintf(at, sizeof at, "(%.0f, %.0f, %.0f)", (*link)[0], (*link)[1], (*link)[2]);
        place = at;
    }
    std::string line = "boss: the sisters: " +
                       std::string(silent->no_attack ? "no attack for " + secs(silent->since_attack) + " s"
                                                     : "no order for " + secs(silent->since_order) + " s") +
                       " (last order " + secs(silent->since_order) + " s, last attack " + secs(silent->since_attack) +
                       " s ago): Kotake [" + board.SisterStateRead(silent->kotake) + "; " +
                       bosses.StateLine(silent->kotake) + "] Koume [" + board.SisterStateRead(silent->koume) + "; " +
                       bosses.StateLine(silent->koume) + "]; our Link at " + place + "; try " +
                       std::to_string(silent->tries) + " of " + std::to_string(CoopBossOrders::Table::kMaxSilentTries) +
                       ": both locks cleared, ";
    for (const std::uint64_t actor : {silent->kotake, silent->koume}) {
        board.ClearLock(actor);
    }
    if (silent->tries == 2) {
        const bool k = bosses.ChooseAgain(silent->kotake);
        const bool m = bosses.ChooseAgain(silent->koume, kStaggerSteps);
        line += std::string("Kotake chooses again now") + (k ? "" : " (refused)") + ", Koume in " +
                secs(kStaggerSteps) + " s" + (m ? "" : " (refused)");
    } else if (silent->tries >= 3) {
        const std::size_t k = orders.ReplayNewest(silent->kotake);
        const std::size_t m = orders.ReplayNewest(silent->koume);
        line += "our manager's newest orders put in again (Kotake " + std::to_string(k) + ", Koume " +
                std::to_string(m) + ")";
    } else {
        const bool k = bosses.ChooseAgain(silent->kotake);
        const bool m = bosses.ChooseAgain(silent->koume);
        line += std::string("both choose again") + (k && m ? "" : " (refused)");
    }
    return line;
}

}  // namespace CoopBossSisters
