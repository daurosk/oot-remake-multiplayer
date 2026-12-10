// SPDX-License-Identifier: GPL-3.0-or-later
//
// Heroes vs Villains (docs/heroes-villains.md): the host's settings and the
// enemy kinds a Villain may take, shared by the games and the server so they
// cannot differ. The settings ride on MOD_SETTINGS (491) under mod id "coop",
// as race mode's does (race.hpp); no entry: the default.
#pragma once

#include <array>
#include <cstdint>
#include <string_view>
#include <vector>

#include "coop/protocol/messages.hpp"

namespace coop::protocol {

inline constexpr std::string_view kHvModId = "coop";
inline constexpr std::uint8_t kHvUnlimited = 255;  // a count with no limit (as ROUND_STATE's kRoundUnlimited)
inline constexpr std::uint8_t kHvByMode = 254;     // Hero respawns not set: unlimited in free play, 3 in rounds
inline constexpr std::uint8_t kHvRoundRespawns = 3;
inline constexpr std::uint16_t kHvMaliceRaise = 100;  // one raise, in Malice points
inline constexpr std::uint16_t kHvMaliceMax = 300;    // a Villain's meter holds three

// When Heroes see who is in an enemy (the Lens of Truth shows it whatever this says).
enum class HvNames : std::uint8_t { always = 0, after_hit = 1, never = 2 };

// Each value in its range; a value out of range is clamped, one that is not a
// number (or the text "unlimited" for the two counts) keeps the default.
// Which enemies count as engaged: any that fought or noticed a Hero, or only one chasing a Hero.
enum class HvEngaged : std::uint8_t { noticed = 0, chasing = 1 };
// What a Hero gets when an enemy is taken: nothing, a sound, or a sound and a glow.
enum class HvWarn : std::uint8_t { off = 0, sound = 1, glow = 2 };

struct HvSettings {
  bool on = false;                        // heroes_villains: "on" / "off"
  std::uint8_t villains = 0;              // hv_villains: 1 to 15, or 0 = "auto": one for every two Heroes
  std::uint8_t villain_lives = kHvUnlimited;  // hv_villain_lives: 1 to 20, "unlimited"
  std::uint8_t hero_respawns = kHvByMode;     // hv_hero_respawns: 0 to 20, "unlimited"
  std::uint16_t bonus_pct = 100;          // hv_bonus_pct: 0 to 400 (% of the enemy's own max life)
  bool friendly_fire = false;             // hv_friendly_fire: Hero to Hero hits
  bool rounds = false;                    // hv_rounds: off is free play
  RoundGoal goal = RoundGoal::survive;    // hv_round_goal: "survive" / "banish"
  std::uint8_t round_min = 10;            // hv_round_min: 2 to 60
  std::uint8_t eject_s = 10;              // hv_eject_s: 0 to 60, the cooldown after the taken enemy died
  std::uint8_t leave_s = 3;               // hv_leave_s: 0 to 30, the cooldown after a leave
  std::uint8_t hop_s = 3;                 // hv_hop_s: 0 to 30, between two hops of a spirit (the games')
  std::uint8_t near_m = 6;                // hv_near_m: 0 to 30, no take of an enemy this near a Hero (0: off)
  bool see_heroes = true;                  // hv_see_heroes: Villains see the Heroes' name tags (the games')
  HvNames show_names = HvNames::after_hit;  // hv_show_names: "always" / "after_hit" / "never" (the games')
  bool host_sides = false;                  // hv_sides: "pick" (players pick) / "host" (the host assigns)
  bool infection = false;                   // hv_infection: in a round a Hero taken out joins the Villains
  // Ambush protection: how fair a take is to the Heroes.
  bool ambush = true;                        // hv_ambush: off, a fighting or watchful enemy is takeable
  std::uint8_t lock_s = 12;                  // hv_lock_s: 0 to 30, how long after its fight an enemy stays untakeable
  HvEngaged engaged = HvEngaged::noticed;    // hv_engaged: "noticed" / "chasing"
  bool protect = true;                       // hv_protect: no take near a downed, away or just-back Hero
  std::uint8_t grace_s = 5;                  // hv_grace_s: 0 to 10, how long a Hero counts as just back
  HvWarn warn = HvWarn::sound;               // hv_warn: "off" / "sound" / "glow" (the games')
  std::uint8_t windup_s = 0;                 // hv_windup_s: 0 to 3, a taken enemy holds still first (the games')
  // Malice: what a Villain spends to raise an enemy. One key, hv_malice: "off" or "start,seconds,loss%,hit%".
  bool malice = true;
  std::uint8_t malice_start = 1;             // 0 to 3 raises on becoming a Villain
  std::uint16_t malice_s = 120;              // 0 (off) to 600 seconds for one raise by time
  std::uint8_t malice_loss_pct = 50;         // 0 to 200 (% of a raise) when the Villain's enemy dies
  std::uint8_t malice_hit_pct = 25;          // 0 to 100 (% of a raise) for a hit on a Hero
  // The rest are words in one key, hv_more (comma separated; a word not known is skipped): other mods share the list.
  bool navi_look = false;                    // "navi": the spirit looks like the Villain's Navi, not a fairy
  bool round_area = false;                   // "area": a round is bound to the scene the host starts it in
  bool swap_sides = false;                   // "swap": after a round with a winner the sides change over
  bool banish_hearts = true;                 // "norefill" turns off: Heroes near a banish get hearts back (games')
  bool score = true;                         // "noscore" turns off: HV_SCORE at a round's end
  bool fanfare = true;                       // "nofanfare" turns off: the game's banner and sound (games')
  bool operator==(const HvSettings&) const = default;
};

HvSettings hv_settings_of(const std::vector<ModSetting>& settings);
// Every key, the defaults too (coop-options.ini's names and values).
std::vector<ModSetting> hv_setting_entries(const HvSettings& s);
// The entries for a host's MOD_SETTINGS, which other mods share (kMaxModSettingEntries): only heroes_villains while
// off, and while on only what differs from the defaults (a missing key reads as the default).
std::vector<ModSetting> hv_wire_entries(const HvSettings& s);
// The Hero respawns in force: kHvUnlimited, or 0 to 20.
std::uint8_t hv_hero_respawns(const HvSettings& s);

// The enemies a Villain may take in the MVP (actor names, as POSSESS_ASK's kind).
inline constexpr std::array<std::string_view, 5> kHvKinds = {"Enemy_Stalchild", "Enemy_Moblin", "Enemy_Stalfos",
                                                             "Enemy_Wolfos", "Enemy_Dinolfos"};
bool hv_kind(std::string_view actor);

}  // namespace coop::protocol
