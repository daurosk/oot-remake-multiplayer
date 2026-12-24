// SPDX-License-Identifier: GPL-3.0-or-later
//
// Which world a game plays, from its MOD_LIST (docs/protocol.md "Mods", docs/mods.md "The randomizer"): a randomizer
// seed (OOTRR's mod folder randomizer-<seed word>) makes another world (other items in chests). The one check of a
// player's seed against the host's, so the games and the server cannot differ (row 281): a player whose seed is not
// the host's is held out of the host's world (world_held): its game sends none of the world (race_private's list) and
// the server takes none of it, until it plays the host's seed (its game builds it and starts again).
#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "coop/protocol/messages/session.hpp"

namespace coop::protocol {

// How a mod's hash was made, marked in its last three bytes ('S', 'Q', the way's number). Way 2 (0.12.0, row 274):
// only what decides the mod's world: its game files, with the files the kit rewrites on each PC read from the mod's own
// kept copies, and its size tables left out. Unmarked: way 1 (every file as it was on that PC). Hashes made two ways
// are not compared: the higher way is the newer kit.
inline constexpr std::uint8_t kHashWay = 2;
// Way 3 (0.15.2): a mod with a Link model the kit rewrites (CoopRando::ShareHashWay), its own kept copy read. Only such
// mods are marked so: an older game, which hashed the rewritten file, takes it for another way and does not compare it.
inline constexpr std::uint8_t kHashWayModels = 3;
void mark_hash_way(ModHash& hash, std::uint8_t way = kHashWay);
std::uint8_t hash_way(const ModHash& hash);

// How two players' mod lists differ (the rule of the game's CoopModShare::Compare, which words these; design-hv-setup-
// menu-0144): a host mod missing, another version, other files (both hashes known and made the same way), hashes made
// another way (one kit is older; at most one entry), a mod more. A hash not known yet (zero) is not a difference.
// A host mod missing by id and a mod more with the same known hash are ONE mod under two folder names (a mod without
// mod.json has its folder's name as id): no difference. Never for a randomizer seed (the seed gate goes by its id).
enum class ModDiffKind : std::uint8_t { missing, version, files, host_kit_older, own_kit_older, extra };
struct ModDiff {
  ModDiffKind kind = ModDiffKind::missing;
  const ModEntry* host = nullptr;  // missing, version, files
  const ModEntry* mine = nullptr;  // version, files, extra
};
std::vector<ModDiff> mod_diffs(const ModList& host, const ModList& mine);
inline bool mods_same(const ModList& host, const ModList& mine) { return mod_diffs(host, mine).empty(); }

// A randomizer seed's mod id (the folder OOTRR builds, randomizer-<seed word>; its id is the folder's name in lower
// case), and its seed word in capitals as the chat says it ("randomizer-n2bteykm-keysanity" -> "N2BTEYKM-KEYSANITY").
bool is_seed_id(std::string_view id);
std::string seed_word_of(std::string_view id);

// The host's seed that a player's list lacks: its seed word; empty when the host plays no seed or the player has it.
std::string seed_missing(const ModList& host, const ModList& theirs);
// The host's seed that a player has with other files (both hashes known and made the same way): built by another
// OOTRR, another world; its seed word, else empty.
std::string seed_files_other(const ModList& host, const ModList& theirs);
// The host's seed that a player has hashed another way (one of the two kits is older): its seed word in `seed`, and
// > 0 when the player's kit is the newer one, < 0 when the player's is older; 0: not so (`seed` untouched).
int seed_kit_other(const ModList& host, const ModList& theirs, std::string* seed);
// A seed the player plays that the host's list lacks (the host plays the base game or another seed): its seed word.
std::string seed_extra(const ModList& host, const ModList& theirs);

// Whether a player's world is not the host's (row 281): what differs, first found in this order.
enum class WorldDiff : std::uint8_t {
  same = 0,
  missing = 1,      // seed_missing: the player has not got the host's seed (the base game, or not built yet)
  other_files = 2,  // seed_files_other: the same seed word built by another OOTRR
  extra = 3,        // seed_extra: the player plays a seed the host does not
};
struct World {
  WorldDiff diff = WorldDiff::same;
  std::string seed;  // the seed word it is about (the host's; for extra the player's)
};
// Hashed another way (seed_kit_other) is not a difference here: it can't be checked, and the games only say so.
World world_of(const ModList& host, const ModList& theirs);
inline bool world_held(const ModList& host, const ModList& theirs) {
  return world_of(host, theirs).diff != WorldDiff::same;
}

// Seed gate: the check at join, the server's and the game's alike. A joiner's seeds (its HELLO's) let it
// in only when they are the host's exactly: the same seed ids, each with the same hash, made the same way, and no seed
// more or less. A host's seed whose hash is not known yet (zero), or no host list at all, is not checked yet: wait.
// Then the enemy files (HELLO's `enemies`): both none, or both hashes the same; anything else is refused (enemies).
enum class JoinGate : std::uint8_t { ok, wait, refuse };
struct JoinCheck {
  JoinGate gate = JoinGate::ok;
  WorldMismatch mismatch = WorldMismatch::missing;  // refuse only
  std::string seed;                                 // refuse: the seed word it is about (the host's; extra: the joiner's);
                                                    // empty for enemies
};
JoinCheck join_check(const ModList* host, const std::vector<ModEntry>& joiner_seeds,
                     const std::optional<EnemyFiles>& host_enemies = std::nullopt,
                     const std::optional<EnemyFiles>& joiner_enemies = std::nullopt);
// The same enemy files: both none, or both hashes the same (the bits only say what the hashes hold).
bool same_enemies(const std::optional<EnemyFiles>& a, const std::optional<EnemyFiles>& b);
// A list's seed entries (is_seed_id) as HELLO and REFUSED carry them: id and hash, no version, at most kMaxHelloSeeds.
std::vector<ModEntry> seed_entries(const ModList& list);

// The randomizer's mod id (hookshot/src/coop_rando.h kId).
inline constexpr const char* kRandoModId = "oot-remake-randomizer";
// The host's randomizer settings as a line names them: its preset ("keysanity"), or "settings string OOTRR1-..." cut;
// empty when `values` (the host's MOD_SETTINGS) have no randomizer setting.
std::string rando_settings_name(const std::vector<ModSetting>& values);
// Row 281: the room list's tag for a host playing a randomizer seed (server/relay_wire.hpp kRoomTag): "Randomizer
// SEED (settings name)", at most kMaxWorldTagBytes printable ASCII bytes (the settings name cut, anything else
// turned to '?'); empty when the host plays no seed (the base game: no tag). `values`: the host's MOD_SETTINGS
// values, nullptr when not known yet (the tag names the seed only).
inline constexpr std::size_t kMaxWorldTagBytes = 48;  // (= relay_wire.hpp kMaxRoomTagBytes)
std::string world_tag(const ModList& host, const std::vector<ModSetting>* values);

// What the player of `mine` does about each difference from the host's list (mod_diffs), a line each, at most `max`
// (then "and N more"): "grief 1: the host does not have it: switch it off". Hashes made another way are no line.
// The public game's server says them to a player it closes for its mods (fix-owner-online-kick-rejoin-loop-0152).
std::vector<std::string> mod_fix_lines(const ModList& host, const ModList& mine, std::size_t max);

// Match the host (design-mods-match-host-0144): what a guest's game switches so its needed-alike mods are the host's.
// `installed`: every mod of this game that every player needs alike ("coop" not "own", not co-op's own packs), on or
// off, by its MOD_LIST id and version. A randomizer seed and the randomizer's control mod are the seed gate's
// (docs/seed-gate.md) and never in a plan. A hash not known yet is no difference. The host's mod under another folder
// name here (mod_diffs' rule, by `mine`'s hashes) is that mod: not missing, not switched off.
struct InstalledMod {
  std::string id;
  std::string version;
  bool on = false;
  bool operator==(const InstalledMod&) const = default;
};
struct MatchPlan {
  std::vector<std::string> off;            // on here, the host does not run it: switched off for the session
  std::vector<std::string> on;             // the host runs it, here it is off with the same version: switched on
  std::vector<ModEntry> missing;           // the host runs it, this game has not got it: told (ask the host for it)
  std::vector<ModEntry> other_version;     // the host's entry; this game has another version: told, left as it is
  std::vector<ModEntry> other_files;       // the host's entry; same version, other files: told, left as it is
  bool switches() const { return !off.empty() || !on.empty(); }
  bool empty() const { return !switches() && missing.empty() && other_version.empty() && other_files.empty(); }
  bool operator==(const MatchPlan&) const = default;
};
// `mine`: this game's own MOD_LIST (for the hashes of the mods on now; nullptr: none known).
MatchPlan match_plan(const ModList& host, const std::vector<InstalledMod>& installed, const ModList* mine);

}  // namespace coop::protocol
