// SPDX-License-Identifier: GPL-3.0-or-later
//
// Chests outside the dungeons (docs/items.md, "Chests"). A chest's opened
// state is the 64-bit key of its placement; the dungeons' chests are shared
// by coop_dungeon, these by this list. Opened in one game, the key is written
// in every game (one way: it never goes back to 0), and a game that has the
// chest loaded removes it (FlagWatcher::take_written_for_others,
// CoopObjects::TakenForOthers): it cannot be opened a second time, and it is
// open when the room loads again. LICHII_COOP_CHESTS=0 turns this list off.
#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

#include "coop/host/flags.hpp"

namespace CoopChests {

struct Key {
    std::uint64_t key;
    const char* area;   // the Banc folder
    const char* actor;  // the placement's Gyaml
};

// The chest keys outside the dungeons, sorted by area, actor and key.
std::span<const Key> Keys();

// A chest's "opened" flag: the named Bool its game sets when it is opened
// (issue 87; not the placement's 64-bit key), and the chest's placement key.
struct Opened {
    std::uint32_t flag;  // the Bool's name hash
    std::uint64_t key;   // the placement hash (the actor's, in the objects walk)
    const char* area;
    const char* actor;
};

// Every chest's opened flag, in and outside the dungeons (194), sorted by
// area, actor and key.
std::span<const Opened> OpenedFlags();
// A chest a randomizer seed made (docs/items.md, "Chests a seed makes"): a trap chest or a boss's heart container
// turned into a chest. The seed gives it an unused saved Bool, another one in another seed, so it is in no list
// here: the kit's start reads it from the seed's own saved values list (CoopPickups::OneTime::chests).
struct SeedOpened {
    std::uint32_t flag;  // the Bool's name hash
    std::uint64_t key;   // the placement hash
};
// The session's seed chests (empty: none). Set at the session's start, before KeyOfOpened is asked.
void SetSeedOpened(std::vector<SeedOpened> chests);
std::vector<SeedOpened> SeedOpenedFlags();

// The placement key of the chest whose opened flag is `flag` (the game's own or the seed's), or nothing.
std::optional<std::uint64_t> KeyOfOpened(std::uint32_t flag);

// Adds the keys and the opened flags to `shared` (made when empty). Returns
// how many were new.
std::size_t Merge(std::optional<coop::host::SharedFlags>& shared, bool on);

// Merge with On(), logged.
void AddShared(std::optional<coop::host::SharedFlags>& shared);

// False when LICHII_COOP_CHESTS=0.
bool On();

} // namespace CoopChests
