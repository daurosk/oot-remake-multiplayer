// SPDX-License-Identifier: GPL-3.0-or-later
//
// Trial of Courage, the run kit (reports/design-rogue-core.md sections 2-3, phase P0). A run is played on its own save
// file in its own save folder (<title>-trial, coop/host save_transfer.hpp kTrialSuffix): the run file is the story
// slot's files with the starter kit written into progress.sav. Pure: no game, no emulator; tests/lichii/rogue_kit_test.cpp.
#pragma once

#include <array>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "coop/host/game_items.hpp"
#include "coop/host/save_transfer.hpp"

namespace CoopRogue {

enum class Age : std::uint8_t { child, adult };

// One value of the kit: an item flag of coop/host game_items (item_flags()) and what the run file gets.
struct KitRow {
    std::uint32_t hash;
    std::uint32_t value;
    bool operator==(const KitRow&) const = default;
};
// The kit of each age. Every item value the kit names is set to its row; every other kit-scope value is "not owned"
// (KitScope, NotOwned). design-rogue-arsenal may change the rows, never kit().
struct KitTable {
    std::vector<KitRow> child;
    std::vector<KitRow> adult;
    const std::vector<KitRow>& of(Age age) const { return age == Age::adult ? adult : child; }
};
// The P1 default (design-rogue-core 3): the age's first sword and first shield (child: Kokiri Sword + Deku Shield;
// adult: Master Sword + Hylian Shield), the plain tunics and boots worn (both ages: Link is never without clothes),
// 3 hearts (MaxLife = Life = 12 quarters), no magic (MPMax = MP = 0), 0 ammo, 0 rupees.
KitTable DefaultKit();

// Whether an item flag is the run's to set (an item, equipment, upgrade, ammo, heart, magic, rupee or bottle value),
// as opposed to a story flag the kit leaves exactly as the story save has it: songs, medals, spiritual stones, Gold
// Skulltula and Gerudo tokens, heart pieces, dungeon maps/compasses/keys/floors, mini-game prizes, and the trade and
// quest items (the items whose pouch count follows the mirror rule, Zelda's Letter, Ruto's Letter).
bool KitScope(const coop::host::ItemFlag& f);
// "Not owned" for a kit-scope flag: false / 0; a bottle's content is the game's "Empty" (murmur3 0xbe69de49).
std::uint32_t NotOwned(const coop::host::ItemFlag& f);

// design-rogue-core-p2-rows-0145 phase D (one load): where a saved game loads (read-trial-p2-proofs-0145 N1): the scene
// String64 Sequence_CurrentBanc and the spot Vector3 PlayerStatus.SavePos, with its two unnamed Vector3 twins that a
// save holds at the same value. A run file that says 'the arena' is loaded by Continue straight into it.
inline constexpr std::uint32_t kSaveTypeVector3 = 10;
inline constexpr std::uint32_t kSaveTypeString64 = 16;
inline constexpr std::uint32_t kSaveBanc = 0x1d6189da;      // String64 Sequence_CurrentBanc
inline constexpr std::uint32_t kSavePos = 0xc884818d;       // Vector3 PlayerStatus.SavePos
inline constexpr std::array<std::uint32_t, 2> kSavePosTwins{0x8773f02d, 0x960ad56a};   // (no names; = SavePos)
struct Place {
    std::string banc;                  // the scene (a String64: at most 63 bytes)
    std::array<float, 3> pos{};        // x, y (height), z
    bool operator==(const Place&) const = default;
};
// The place of an arena row (CoopRogueArena::RowOf, an unknown id: the first) for the run file's age: a sealed room is
// its scene at the row's start point (none named: the scene's own, CoopTeleport::DefaultStart); a circle (Hyrule
// Field) is the age's field scene at the row's land point. Nothing when the start point is not in the table.
std::optional<Place> ArenaPlace(std::uint8_t arena, Age age);
// The place a progress.sav holds (nothing: not a save, or no Sequence_CurrentBanc / SavePos in it).
std::optional<Place> ReadPlace(std::span<const std::uint8_t> progress);
// 'place' written where that save has its values (the banc's 64 bytes, SavePos and each twin it has). All or nothing:
// no banc or no SavePos in the save, or a banc over 63 bytes: nothing written. Returns how many values were written.
int PutPlace(std::vector<std::uint8_t>& progress, const Place& place);

// build-trial-child-start-0144 (owner rc-0144-3: "Trial runs should start as CHILD Link"): the run file is the kit's
// age. The game keeps Link's age in the Bool Sequence_IsChildhood (the flag its own age change flips; the area load
// after it makes Player_Child or Player_Adult) and what Link wears in the String64s PlayerStatus.EquipWeapon /
// EquipShield (what the game equips at a save load). WearOf: the age's kit sword and shield (DefaultKit's).
struct Wear {
    std::string_view weapon, shield;
};
Wear WearOf(Age age);
// 'age' written where that save has its values: Sequence_IsChildhood (child 1, adult 0) and each Equip String64 it
// has (WearOf). Returns how many values were written (0: not a save, or none of them in it).
int PutAge(std::vector<std::uint8_t>& progress, Age age);

// The values kit() writes for 'age': every kit-scope item flag, in item_flags() order, at its row or NotOwned.
std::vector<coop::host::save::OwnValue> KitValues(Age age, const KitTable& table);
// The run file's progress.sav: 'progress' with KitValues written where that save has each value
// (save::put_values: no own-limit clamp). Story flags and everything not an item flag are untouched; idempotent.
// 'written' (optional): how many item values were written. 'place' (phase D): also written (PutPlace); nothing: the
// save's own place stays (a dev /trial kit, today's trip by map change). The age is always written (PutAge).
std::vector<std::uint8_t> kit(std::span<const std::uint8_t> progress, Age age, const KitTable& table,
                              int* written = nullptr, const std::optional<Place>& place = std::nullopt);
// The same on a whole slot (progress.sav kitted; caption.sav as it is). Nothing when the slot has no progress.sav.
std::optional<coop::host::save::SaveSlot> KitSlot(const coop::host::save::SaveSlot& slot, Age age,
                                                  const KitTable& table, int* written = nullptr,
                                                  const std::optional<Place>& place = std::nullopt);

// FolderHash: FNV-1a 64 of each slot file (kSlotFiles) of a slot folder, by name and bytes, in kSlotFiles order. A
// file that is not there is left out. The story slot is hashed when a run leaves it and when the run comes back.
struct FileHash {
    std::string name;
    std::uint64_t hash;
    bool operator==(const FileHash&) const = default;
};
std::uint64_t Fnv1a64(std::string_view name, std::span<const std::uint8_t> bytes);
std::vector<FileHash> FolderHash(const std::filesystem::path& slot_dir);

// The marker the trip keeps while a run is on (trial-run.txt): the story slot folder it left and that slot's hashes.
// Text: "trial-run 1", "slot <path>", then "file <name> <16 hex digits>" per file.
struct Marker {
    std::filesystem::path slot_dir;
    std::vector<FileHash> files;
};
std::string MarkerText(const Marker& m);
std::optional<Marker> ParseMarker(std::string_view text);
// The marker's file for a story folder: beside it, "<folder name>-trial-run.txt" (never inside the story folder, which
// stays byte for byte as it was; never inside the trial folder, which the game plays from).
std::filesystem::path MarkerPath(const std::filesystem::path& own_dir);

// Back from a run: how the story slot compares with the marker. 'files' = files hashed then, 'differ' = of them, the
// ones whose hash is not the same now (or that are gone), plus files that are there now and were not then.
struct Restored {
    int files = 0;
    int differ = 0;
};
Restored Compare(const std::vector<FileHash>& before, const std::vector<FileHash>& now);

}  // namespace CoopRogue
