// SPDX-License-Identifier: GPL-3.0-or-later
//
// The three core co-op switches: the other players as Link (LICHII_COOP_PUPPET), shared enemies and objects
// (LICHII_COOP_OBJECTS) and shared spawns (LICHII_COOP_SPAWN). On by default (OWNER 2026-11-29: "everything that
// works on as default", defaults-sweep-0121): before, each was on only when the kit's coop-options.ini set it to 1,
// so a game started without that file (a game folder copied out of its kit, a Nucleus Co-op copy without the ini)
// had none of them. "0" or "off" turns one off (coop-options.ini, the kit's launcher or the player's own variable).
// Solo and co-op idle: nothing changes against the kit, which has always started every game with these at 1.
#pragma once

#include <cstdlib>
#include <string_view>

namespace CoopCoreSwitches {

// A switch's text (empty when unset): on unless "0", "off", "OFF" or "Off". Empty is the default: on.
constexpr bool OnUnlessOff(std::string_view v) {
    return v != "0" && v != "off" && v != "OFF" && v != "Off";
}
// The same for a getenv value (nullptr when unset).
constexpr bool OnUnlessOff(const char* value) {
    return value == nullptr || OnUnlessOff(std::string_view(value));
}

inline bool EnvOnUnlessOff(const char* name) {
    return OnUnlessOff(std::getenv(name));  // NOLINT(concurrency-mt-unsafe): read once at start, as every switch
}

// The other players as Link (the emulator's code cave, coop_svc.cpp; Hookshot's puppet config).
inline bool Puppets() { return EnvOnUnlessOff("LICHII_COOP_PUPPET"); }
// Shared enemies, townspeople, pots, crates and rocks (coop_objects.cpp).
inline bool Objects() { return EnvOnUnlessOff("LICHII_COOP_OBJECTS"); }
// Objects a player makes (seeds, nuts, bombs, arrows) shown in the other games (coop_spawn.cpp).
inline bool Spawn() { return EnvOnUnlessOff("LICHII_COOP_SPAWN"); }
// design-rogue-bosses B1: Trial of Courage boss waves (every 10th wave a real mini-boss) in the runs this game hosts;
// off ("0"): those waves stay champion waves. The host's value rides its trial_run (flags kFlagBosses).
inline bool TrialBosses() { return EnvOnUnlessOff("LICHII_COOP_TRIAL_BOSSES"); }
// design-rogue-bosses B3 (an optional proof, OFF unless "1"): BarinadeStage's and GanondorfStage's own dungeon boss on
// their boss waves from wave 30, in place of the mini-boss. Rides trial_run's flags (kFlagArenaBoss).
inline bool TrialArenaBoss() {
    const char* v = std::getenv("LICHII_COOP_TRIAL_ARENA_BOSS");  // NOLINT(concurrency-mt-unsafe): read at a run's start
    return v != nullptr && std::string_view(v) == "1";
}
// design-boss-owner-model-0144 phase 1b (key boss_steer_all): every boss whose N4 check passed is steered
// (CoopBossAim::kSteeredAllBosses), not only the first six. "0"/"off": only the first six, as before.
inline bool BossSteerAll() { return EnvOnUnlessOff("LICHII_COOP_BOSS_STEER_ALL"); }
// Trial of Courage (build-unhide-trial-0144: on in 0.15.0, like the switches above). "0"/"off" hides the mode: Game
// modes has no Trial of Courage row, Start is refused and a guest never follows a host's run (coop_rogue_module.cpp).
// Read once.
inline bool TrialSwitch() {
    static const bool on = EnvOnUnlessOff("LICHII_COOP_TRIAL");
    return on;
}

}  // namespace CoopCoreSwitches
