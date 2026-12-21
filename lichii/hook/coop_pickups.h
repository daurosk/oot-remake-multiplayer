// SPDX-License-Identifier: GPL-3.0-or-later
//
// One-time pickups (docs/items.md, "One-time pickups"): a Gold Skulltula, its
// token, a heart container, a heart piece. Each is gone for good once taken,
// and the game remembers that in a 64-bit-key flag keyed by the actor's
// placement hash. No list names those keys, so the object walk notes the
// hash of every such actor it sees loaded, and the hook hands the new ones to
// the flag watcher (coop::host::Session::share_pickup): from then on the key
// turning 1 in any game is written in all, and each game deletes its own
// copy of the actor (coop_objects_sync.cpp, "taken"). No emulator code.

#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace CoopPickups {

// True for the one-time pickups (by actor name).
bool IsPickup(std::string_view name);

// fix-owner-rando-kak-gs-item-stays-0152: a randomizer seed's Gold Skulltula item that needs room the player may not
// have. With OOTRR's shuffle_skulltulas a Skulltula drops "<world pickup>_GS" (OOTRR pickup_pack/kit.rs SUFFIX) in
// place of its token, and only that item's pick-up saves the Skulltula (OOTRR slice/skulls.rs NOTE). The game's own
// pouch takes a bomb, nut, stick, seed or arrow only with room for it, so with no bag the item is never picked up:
// it stays, comes back with its Skulltula after a scene change, and a Boomerang brings it to Link, where it hangs.
// Returns what gives the room ("Bomb Bag", ...), or "" for any other actor.
std::string_view GsDropNeeds(std::string_view name);

// Any thread: an actor the walk saw. Kept when it is a pickup with a
// placement hash (not 0, not all ones) that was not noted before.
void Note(std::string_view name, std::uint64_t hash);

// Any thread: the noted keys from the `from`-th on, in the order noted. The
// list only grows until Reset.
std::vector<std::uint64_t> Since(std::size_t from);

// Forgets every key (a new game process), the one-time list too.
void Reset();

// Row 1180 (fix-pickup-key-write-loop-0144): which of the noted keys `keys` (Since) to share as flags now. A placed
// pickup is shared only when our own game's 64-bit key list holds its key (`in_list`: true, false, or nothing while
// the list is not in): a key the list lacks can never be set in any game's flags (its take goes by the drops
// channel, coop_objects_sync "taken"), and shared it was written into every other game each frame, refused each time.
// Stops at the first key whose answer is nothing (the next frame asks again from there). `taken`: how many of
// `keys` were decided (add to the Since index).
struct ShareSplit {
    std::vector<std::uint64_t> share;
    std::vector<std::uint64_t> not_listed;  // not in our list: not shared (said once each)
    std::size_t taken = 0;
};
template <typename InList>
ShareSplit SplitByList(const std::vector<std::uint64_t>& keys, InList&& in_list) {
    ShareSplit out;
    for (const std::uint64_t key : keys) {
        const std::optional<bool> in = in_list(key);
        if (!in) break;
        ++out.taken;
        (*in ? out.share : out.not_listed).push_back(key);
    }
    return out;
}

// Row 219 (#84): the one-time placements of the game as it is served, listed by the kit's start
// (tools/puppet_pack/merge_tables.py one_time_keys) in <mods>/kOneTimeFile. Learning them from the walk alone
// missed every placement no game had loaded since its start: one taken before a save + reload never loads again,
// so no game shared its key and another player's copy was taken again; and a randomizer seed's shuffled pots,
// crates, flying pots and beehives (made saved-once by the seed) were never shared at all.
//   coop-one-time-keys 4   (1: an older kit's list, no twin/flag lines; 2: no heart lines; 3: no chest/reward heart
//                          lines; all still read)
//   game <FNV-1a 64 of the game's own saved values list>
//   served <path under the mods folder> <FNV-1a 64 of it>   (or "served - -": the game's own list)
//   pickup <hex>   a placed one-time pickup (rupee, heart, heart piece, Gold Skulltula, token, ...)
//   holder <hex>   a placement the served list saves once and the game's own list resets (a seed's pot)
//   twin <hex>     row 471: the pickup a gold twin reveals (OOTRR >= 0.9.0 pot_slice/twin.rs pick_hash), saved once
//   flag <hex>     row 471: the spot's named Bool `RandoBrk.<16 hex>` (Murmur3 hash, 1-8 hex), on once taken
//   heart <hex> piece|container   rows 514/515: a pickup key that is a heart piece or a heart container
//   heart <8 hex> chest|reward     a heart piece's source by its saved Bool (named, Murmur3 hash): a chest's opened
//                  flag (the chest holds the piece) or a reward's flag (NPC, minigame, scrub). Both come from the
//                  game's own heart piece map anchors (HeartPieceAnchor, Banc): one anchor, one piece
//                  (coop_heart_restore.h: the host's save check counts the taken ones)
inline constexpr const char* kOneTimeFile = "coop-one-time-keys.txt";

// Rows 514/515: a heart piece's or heart container's source (a `heart` line).
enum class HeartSource : std::uint8_t {
    piece,      // a placed heart piece: `key` is its 64-bit key
    container,  // a placed heart container: `key` is its 64-bit key
    chest,      // a chest that holds a heart piece: `key` is the chest's opened Bool (issue 87, coop_chests.h)
    reward,     // a reward heart piece (NPC, minigame, scrub): `key` is its map anchor's Bool
};
struct OneTimeHeart {
    std::uint64_t key = 0;  // a 64-bit key, or a named Bool's hash (chest, reward)
    HeartSource source = HeartSource::piece;
};

struct OneTime {
    std::vector<std::uint64_t> pickups;
    std::vector<std::uint64_t> holders;
    std::vector<std::uint64_t> twins;  // row 471: gold-twin pickup keys (one-time, not holders)
    std::vector<std::uint32_t> flags;  // row 471: gold-twin spot flags (named Bool hashes)
    std::vector<OneTimeHeart> hearts;  // rows 514/515: heart pieces' and containers' sources (game's own, kept always)
    std::string served;      // the served list's path under the mods folder; empty: the game's own
    std::string served_fnv;  // its FNV-1a 64, 16 lower-case hex
};

// The list's text; nothing on a bad line (`why` says which).
std::optional<OneTime> ParseOneTime(std::string_view text, std::string* why = nullptr);

// FNV-1a 64 of bytes, 16 lower-case hex (merge_tables.py fnv64_bytes).
std::string Fnv64Hex(std::string_view bytes);

// Reads `file` (UTF-8 path). Its holders, twins and flags are dropped (`note` says so) when the served list is no longer the one it
// was made from (a seed built or taken out since the kit's start): kept, a pot the served game resets would break
// for everyone. Nothing when the file is missing or bad (`note` says which).
std::optional<OneTime> LoadOneTime(const std::string& file, std::string& note);

// fix-local-coop-profile-files-0141 (row 543): what the start merge (merge_tables.py, Longshot 4: each profile's game
// runs its own at boot, coop_start_merge.h) said about a file it writes, for the refusal lines its absence causes
// (no heart list; our Link with no LiftableRef). The problem report keeps only problem lines, never the merge's own, so
// these lines carry them. The out file: LICHII_COOP_START_MERGE_OUT (coop_hookshot sets it, CoopStartMerge::OutFile).
inline constexpr const char* kStartMergeOutEnv = "LICHII_COOP_START_MERGE_OUT";
// Pure: the lines of `text` that begin with `head` (and hold `needle` when it is not empty), at most `most` of them,
// and at most `most` of its why lines (starting "Size tables: not merged" or "Game files:", or holding "wins it"), in
// the file's order, then its last line (the merge's end word: "ended 0", "cut after N ms", "no kit", ...), by "; ".
std::string MergeSaidOf(std::string_view text, std::string_view head, std::string_view needle = {}, std::size_t most = 2);
// The same of the out file; "the start merge left no out file" when the variable is set and the file cannot be read,
// "" when the variable is unset (Lichii, a v3 game).
std::string StartMergeSaid(std::string_view head, std::string_view needle = {});

// fix-lift-rando-seed-pack-0144 (rows 1149 1150, v0.14.2: 'our Link has no Liftable' while the start merge said the
// winner's Player_Child had the pack's members already): whether the file the merge names as the winner of `rel` is
// still the one it wrote. `said`: the merge's words (MergeSaidOf, before the hook shortens them); `mods_dir`: the
// folder the merge's paths are under (CoopPackDir::ModsDir). Reads <mod>/_coop-archives/<rel>.txt (merge_tables.py
// MEMBERS_KEEP stamp, its 'out <path> <length> <FNV-1a 64>' line) and the file it names. "" when the words name no
// winner; else 'served <mod>'s as merged' / '<mod>'s changed since the merge (<now> bytes, merged <then>)' /
// '<mod>'s has no merge stamp' / '<mod>'s is gone'.
std::string MergedFileNow(const std::filesystem::path& mods_dir, std::string_view said, std::string_view rel);

// Any thread: the list the walk's removal and the world sync go by (SetOneTime at a session's start).
void SetOneTime(const OneTime& list);
// A listed placement (pickup, holder or gold-twin pickup): a copy still loaded here goes when another game took it.
bool IsOneTime(std::uint64_t hash);
// A seed's one-time holder: its item is given once, so another player's break deletes ours (no second drop).
bool IsOneTimeHolder(std::uint64_t hash);

} // namespace CoopPickups