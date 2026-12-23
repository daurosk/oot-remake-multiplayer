// SPDX-License-Identifier: GPL-3.0-or-later
//
// Heroes vs Villains (docs/heroes-villains.md): the host's settings and the
// enemy kinds a Villain may take, shared by the games and the server so they
// cannot differ. The settings ride on MOD_SETTINGS (491) under mod id "coop",
// as race mode's does (race.hpp); no entry: the default.
#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "coop/protocol/messages/session.hpp"
#include "coop/protocol/messages/modes.hpp"

namespace coop::protocol {

inline constexpr std::string_view kHvModId = "coop";
inline constexpr std::uint8_t kHvUnlimited = 255;  // a count with no limit (as ROUND_STATE's kRoundUnlimited)
inline constexpr std::uint8_t kHvByMode = 254;     // Hero respawns not set: unlimited in Open world, 3 in rounds
inline constexpr std::uint8_t kHvRoundRespawns = 3;
inline constexpr std::uint16_t kHvMaliceRaise = 100;  // one raise, in Malice points
inline constexpr std::uint16_t kHvMaliceMax = kMaxMalicePoints;  // a Villain's meter holds three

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
  bool rounds = false;                    // hv_rounds, the Match type: off is Open world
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
  // design-hv-setup-menu-0144 Phase 2: where a Start sends everyone, hv_place: a kHvPlaces scene, "" (no line) the whole
  // world. Kept as sent (a value that is no row is the preflight's kHvSessionPlace, never guessed into one).
  std::string place{};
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

// The enemies a Villain may take (actor names, as POSSESS_ASK's kind). design-hv-villain-world-0143 V3 (owner Q2, 12-13):
// every enemy forms kind (tools/puppet_pack/enemy_forms.py KINDS, the order kept) whose Foe copy swings its attacks, but
// for the mini-bosses (Enemy_MiddleBoss_*: Lizalfos, Big Octo, Dark Link, Meg). design-forms-missing-kinds-0152 phase 1:
// the three Iron Knuckles and the Like Like (its Foe swallows with its own AttackParam, design-form-grab phase 3) are in.
// Only names are compared (hv_kind, the pack's "hv" list), so the order is KINDS' and no index is sent.
// tools/puppet_pack/tests/test_hv_kinds.py checks this list against KINDS by that rule.
inline constexpr std::array<std::string_view, 46> kHvKinds = {
    "Enemy_Stalchild", "Enemy_Moblin",       "Enemy_Stalfos",      "Enemy_Wolfos",   "Enemy_Dinolfos",
    "Enemy_IronKnuckle_Black", "Enemy_LikeLike",
    "Enemy_TorchSlug", "Enemy_ReDead",       "Enemy_Gibdo",        "Enemy_IronKnuckle_Silver", "Enemy_IronKnuckle_White",
    "Enemy_Wolfos_White", "Enemy_Dodongo",
    "Enemy_BabyDodongo", "Enemy_Freezard",   "Enemy_Tektite_Blue", "Enemy_Tektite_Red",
    // design-form-kinds-families-0143 phases 1 to 3 (V3: appended in KINDS' order, the indices above kept).
    "Enemy_Keese",     "Enemy_Keese_Fire",   "Enemy_Keese_Ice",    "Enemy_Guay",     "Enemy_Bubble_Blue",
    "Enemy_Bubble_White", "Enemy_Bubble_Red", "Enemy_Poe",         "Enemy_Biri",     "Enemy_Floormaster",
    "Enemy_Gohma_Larva", "Enemy_Amos",
    // design-form-kinds-families-0143 phase 4 (the shooters and turrets; each with its Foe and Villain).
    "Enemy_Octorok",   "Enemy_Moblin_Club",  "Enemy_Bubble_Green", "Enemy_Dekubaba",
    // design-form-kinds-families-0143 phase 5 (the water kinds).
    "Enemy_Stinger",   "Enemy_ShellBlade",
    // design-form-kinds-families-0143 phase 6 (the wall and thread kinds).
    "Enemy_Skullwalltula", "Enemy_Skulltula",
    // design-form-kinds-families-0143 phase 7 (the Poe sisters; Dark Link and Meg are mini-bosses: later).
    "Enemy_Poe_Amy",   "Enemy_Poe_Beth",     "Enemy_Poe_Joelle",
    // design-forms-missing-kinds-0152 phase 2 (the composer brothers).
    "Enemy_Poe_Sharp", "Enemy_Poe_Flat",
    // design-forms-missing-kinds-0152 phase 3.
    "Enemy_Bubble_Green_Big", "Enemy_Bari",
    // design-forms-missing-kinds-0152 phase 4.
    "Enemy_DeadHand"};
bool hv_kind(std::string_view actor);

// The rules presets (the setup page's Rules row): 0 Casual (the defaults), 1 Hunt (Open world, tougher Villains), 2 Match
// (rounds). A preset sets every value but the mode itself and who picks the sides. No wire key: the row reads which one
// the values are (hv_preset_of: -1 for Custom).
inline constexpr const char* kHvPresetNames[] = {"Casual", "Hunt", "Match"};
HvSettings hv_preset(int which, const HvSettings& keep);
int hv_preset_of(const HvSettings& s);

// The setup page (design-hv-setup-menu-0144): staged (the host wants the mode), checked by the server (HV_PREFLIGHT),
// started by the host's Start (HV_SETUP). HV_READY bits: what the game's pack made (coop_puppet.json "hv").
inline constexpr std::uint8_t kHvReadySpirit = 1u << 0;  // the spirit piece (CoopSpiritFairy)
inline constexpr std::uint8_t kHvReadyKinds = 1u << 1;   // every kHvKinds kind with its Villain + Foe copy
// HV_PREFLIGHT, a player's bits (what fails for it).
inline constexpr std::uint16_t kHvCheckNoReady = 1u << 0;       // no HV_READY yet ("Checking...")
inline constexpr std::uint16_t kHvCheckNoSpirit = 1u << 1;      // its pack has no spirit piece
inline constexpr std::uint16_t kHvCheckKinds = 1u << 2;         // its pack lacks enemy kinds
inline constexpr std::uint16_t kHvCheckModsPending = 1u << 3;   // no MOD_LIST yet, or one not hashed yet
inline constexpr std::uint16_t kHvCheckModsDiffer = 1u << 4;    // its mods are not the host's (mods_same)
inline constexpr std::uint16_t kHvCheckSeed = 1u << 5;          // its randomizer seed is not the host's (world_held)
inline constexpr std::uint16_t kHvCheckRelease = 1u << 6;       // its co-op release is not the host's, or not known
inline constexpr std::uint16_t kHvCheckAll = 0x7f;
// HV_PREFLIGHT, the session's bits.
inline constexpr std::uint8_t kHvSessionRace = 1u << 0;    // race mode is on
inline constexpr std::uint8_t kHvSessionSides = 1u << 1;   // no Hero or no Villain for the chosen sides
inline constexpr std::uint8_t kHvSessionAlone = 1u << 2;   // the host is alone
inline constexpr std::uint8_t kHvSessionPlace = 1u << 3;   // the kept place is not a row of the place table (Phase 2)

// Phase 2, the setup's Place row: the whole world ("") or one of these 12 dungeons, each at its entrance start point
// (lichii/hook/coop_start_points.inc rows whose entrance actor is true: the game's arrival event starts there, never a
// black picture; tests/lichii/hv_place_test.cpp checks every row against that list). None has an _Child/_Adult
// variant, so either age can be sent (coop_teleport.cpp's only age refusal is by that suffix). name: the English
// fallback where the game's own place name (the pack's places.json) is not known. The dungeon's floors flag is
// DungeonInfo.<scene>.EnteredFloorBit (docs/dungeon.md), the host's "this save has been there".
struct HvPlace {
  std::string_view scene;
  std::string_view start;
  std::string_view name;
};
inline constexpr std::array<HvPlace, 12> kHvPlaces = {{
    {"InsideTheDekuTree", "Entrance", "Deku Tree"},
    {"DodongoCavern", "DodongoCavern_MountainTrailSide", "Dodongo's Cavern"},
    {"InsideJabuJabuBelly", "InsideJabuJabuBelly_FromZoraFountain", "Jabu-Jabu's Belly"},
    {"ForestTemple", "ForestTemple", "Forest Temple"},
    {"FireTemple", "FireTemple", "Fire Temple"},
    {"WaterTemple", "WaterTemple_FromLakeHylia", "Water Temple"},
    {"ShadowTemple", "Entrance", "Shadow Temple"},
    {"SpiritTemple", "SpiritTemple_Entrance", "Spirit Temple"},
    {"BottomOfTheWell", "Well_KakarikoSide", "Bottom of the Well"},
    {"IceCavern", "IceCavern_FromZoraFountain", "Ice Cavern"},
    {"GerudoTrainingGround", "GerudoTrainingGround_FromGerudoFortress", "Gerudo Training Ground"},
    {"InsideGanonCastle", "Entrance", "Ganon's Castle"},
}};
// The kHvPlaces row of `scene`, or nothing ("" the whole world is no row, nor is an unknown scene).
std::optional<std::size_t> hv_place_row(std::string_view scene);
// Whether `scene` is a place a setup may keep: "" (the whole world) or a kHvPlaces scene.
bool hv_place_ok(std::string_view scene);
// HV_SETUP flags.
inline constexpr std::uint8_t kHvSetupTestAlone = 1u << 0;  // start with nobody else (the "Test alone" row)

// One player as the server knows it for the preflight.
struct HvPlayerFacts {
  std::uint8_t number = 1;
  bool host = false;
  std::optional<HvReady> ready;   // its game's HV_READY (a seat: its game's)
  const ModList* mods = nullptr;  // its last MOD_LIST (none yet: nullptr)
  std::string release;            // its co-op release (empty: not known)
};
// What fails for one player against the host (kHvCheck*). The host itself is never checked against itself for mods,
// seed or release.
std::uint16_t hv_player_checks(const HvPlayerFacts& p, const ModList* host_mods, const std::string& host_release);
// The whole check. heroes/villains: how many players are on each side now.
// place: the kept hv_place (kHvSessionPlace when it is no row of kHvPlaces).
HvPreflight hv_preflight(const std::vector<HvPlayerFacts>& players, bool race, std::size_t heroes,
                         std::size_t villains, std::string_view place = {});
// Whether a Start may go: no bit set, but "host alone" with the test-alone flag.
bool hv_start_ok(const HvPreflight& p, std::uint8_t flags);
// The bits as words, for the logs and "hv preflight: <player> <check> fail": "no ready", "mods differ", ...
std::string_view hv_check_word(std::uint16_t bit);
std::string_view hv_session_word(std::uint8_t bit);
// The first failing line a page shows, the host's view ("Mika: mods differ from yours (Mods tab says which)") or the
// player's own ("Your mods differ: open the Mods tab"; each own line and each hv_session_line fits a title row, 40
// bytes: the setup page's checklist shows it as the row). bit: one kHvCheck* bit.
std::string hv_check_line(std::uint16_t bit, std::string_view name, bool own);
std::string hv_session_line(std::uint8_t bit);
// The lowest set bit, 0 for none.
std::uint16_t hv_first_bit(std::uint16_t bits);

}  // namespace coop::protocol
