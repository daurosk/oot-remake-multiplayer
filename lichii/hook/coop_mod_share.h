// SPDX-License-Identifier: GPL-3.0-or-later
//
// Mods in a co-op session (docs/mods.md "Mods in co-op", docs/protocol.md
// "Mods"): each game sends the mods it runs (MOD_LIST, ids, versions and
// hashes), a guest whose mods differ from the host's is warned (and the host
// is told which guest differs), and the host's "shared" mod settings
// (MOD_SETTINGS: a randomizer's seed) become every guest's.
//
// The game's mod loader (hookshot/src/coop_mods_runtime.cpp) gives its part
// through a Provider; without one (the emulator) nothing is sent and lists
// that come are only compared with an empty list of our own.
#pragma once

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "coop/protocol/messages/session.hpp"
#include "coop/protocol/mod_world.hpp"

namespace coop::host {
class Session;
}
namespace coop::net {
class Client;
struct Event;
}  // namespace coop::net

namespace CoopModShare {

// How a mod's hash was made, marked in its last three bytes ('S', 'Q', the way's number). Way 2 (0.12.0, row 274):
// only what decides the mod's world: its game files, with the files the kit rewrites on each PC read from the mod's own
// kept copies, and its size tables left out (they hold file sizes, and the kit, OOTRR and the button prompts merge the
// other mods' entries into them on each PC). Unmarked: way 1 (every file as it was on that PC). Hashes made two ways
// are not compared: the higher way is the newer kit.
inline constexpr std::uint8_t kHashWay = coop::protocol::kHashWay;  // (coop/protocol/mod_world.hpp)
void MarkHashWay(coop::protocol::ModHash& hash);
std::uint8_t HashWay(const coop::protocol::ModHash& hash);

// How two lists differ, in plain English, one line per mod (at most `max`, then "and N more"). Empty: the same. The
// order of the mods is not compared (it decides which mod wins a file, but a different order of mods that share no
// file plays the same; the Mods tab shows it).
std::vector<std::string> Compare(const coop::protocol::ModList& host, const coop::protocol::ModList& mine,
                                 std::size_t max = 6);

// A guest's list for a host that lists some of the guest's looks-only mods (`looks`, Provider::look): `mine` with those
// entries added. A host before 0.15.2 lists every mod it runs: a mod both run is then no difference, as between two such
// games. A host from 0.15.2 lists none of them, so nothing is added. One hashed another way than the host's goes with a
// zero hash (not known). At most kMaxModEntries.
coop::protocol::ModList WithLooks(coop::protocol::ModList mine, const coop::protocol::ModList& looks,
                                  const coop::protocol::ModList& host);

// The host's MOD_SETTINGS list made to fit one message (protocol 20, row 447): whole entries are left out, a value is
// never cut. The randomizer's entries (kRandoModId) are kept first and always fit; then, in order, any other entry
// past kMaxModSettingEntries, with a value longer than kMaxModSettingValueChars, or one that would take all values
// past kMaxModSettingValuesBytes, is left out (each player keeps its own, docs/mods.md). Kept entries keep their order.
void FitSettings(std::vector<coop::protocol::ModSetting>& settings);

// A randomizer seed's mod id (the folder OOTRR builds, randomizer-<seed word>; its id is the folder's name in lower
// case).
bool IsSeedId(std::string_view id);
// The host's randomizer seed that a player's list lacks (#59: guests whose game could not build it played the base
// game, another world, and nobody knew): its seed word in capitals; empty when the host plays no seed or the player
// has it.
std::string SeedMissing(const coop::protocol::ModList& host, const coop::protocol::ModList& theirs);
// The host's seed that a player has with other files (both hashes known and made the same way, HashWay): built by
// another OOTRR (a player on another co-op kit: the same seed word is another world); its seed word, else empty.
std::string SeedFilesOther(const coop::protocol::ModList& host, const coop::protocol::ModList& theirs);
// The host's seed that a player has hashed another way (one of the two kits is older, HashWay): its seed word in
// `seed`, and > 0 when the player's kit is the newer one (the host's is older), < 0 when the player's is older; 0: not
// so (`seed` untouched).
int SeedKitOther(const coop::protocol::ModList& host, const coop::protocol::ModList& theirs, std::string* seed);
// The chat lines for it: to the host and the other players (about player `number`, `name` may be empty), to the
// player itself, and when the player has the seed after all.
std::string SeedlessLine(std::uint8_t number, std::string_view name, std::string_view seed);
std::string SeedlessMineLine(std::string_view seed);
std::string SeedOtherLine(std::uint8_t number, std::string_view name, std::string_view seed);
std::string SeedOtherMineLine(std::string_view seed);
// SeedKitOther's lines: about player `number` (`newer`: its kit is newer than the host's), and to the player itself
// (`newer`: its kit is the newer one, so the host's is older).
std::string SeedKitLine(std::uint8_t number, std::string_view name, std::string_view seed, bool newer);
std::string SeedKitMineLine(std::string_view seed, bool newer);
std::string SeedBackLine(std::uint8_t number, std::string_view name);
// SeedExtraLine: about player `number`, who plays a seed the host does not. (Seed gate, docs/seed-gate.md: a game on
// another seed than the host's is refused at join, so these lines are for a host who changed its seed mid-session.)
inline constexpr const char* kRandoModId = coop::protocol::kRandoModId;  // (hookshot/src/coop_rando.h kId)
std::string SeedExtraLine(std::uint8_t number, std::string_view name, std::string_view seed);
// The host's randomizer settings as a line names them: its preset ("keysanity"), or "settings string OOTRR1-..." cut;
// empty when the host's values have no randomizer (or are not known).
std::string RandoSettingsName(const std::optional<std::vector<coop::protocol::ModSetting>>& host_values);

// Seed gate (docs/seed-gate.md): the seeds HELLO names (coop::net::ClientConfig::seeds): this game's seed entries
// (coop/protocol/mod_world.hpp seed_entries) once its mods are hashed; nullopt until then (the join waits). Without a
// mod loader (no Provider): none, the base game. Any thread.
std::optional<std::vector<coop::protocol::ModEntry>> HelloSeeds();
// The host's world from the last join refused for its seed (REFUSED wrong_world), once; kept from the network thread
// until the menu takes it (coop_seed_gate.h).
std::optional<coop::protocol::JoinWorld> TakeRefusal();
// Mods gate (public games, design-mods-match-host-0144): the host's list and name as they were when this game was
// refused with mods_differ, once; so the game can still match the host at the title after it was closed.
struct ModsRefusal {
    coop::protocol::ModList host;
    std::string host_name;
};
std::optional<ModsRefusal> TakeModsRefusal();

struct Provider {
    // This game's list (any thread, often: cheap): its mods from the start, all hashes zero ("not known") until
    // `hashed`, then with them; nullopt: this game shares none.
    std::function<std::optional<coop::protocol::ModList>()> mine;
    // This game's looks-only mods that are on (never sent by themselves: WithLooks), hashes as in `mine` but known a while
    // after `hashed`. Empty: none.
    std::function<std::optional<coop::protocol::ModList>()> look;
    // The mods are hashed: `mine` is final. Empty: it is from the start.
    std::function<bool()> hashed;
    // This game's own values of its shared settings (the present thread).
    std::function<std::vector<coop::protocol::ModSetting>()> shared;
    // The host's values for a guest's game; nullopt when this game hosts, is alone or left (the present thread).
    std::function<void(std::optional<std::vector<coop::protocol::ModSetting>>)> host_values;
    // The mods' own chat lines since the last call (the randomizer switched: restart the game), alone or in co-op
    // (the present thread).
    std::function<std::vector<std::string>()> notes;
};
void SetProvider(Provider provider);
// Seed gate (release gate 0.13.0, seed-gate-0130): a mod loader is coming (Hookshot, before co-op starts): until its
// SetProvider, HelloSeeds is nullopt (the join waits) instead of "none, the base game". Without it a join made at the
// game's start (Join.bat, coop.ini's server, rejoin_once) sent no seed and the host refused it. SetProvider({})
// (no loader) ends the wait too.
void ExpectProvider();

// Network thread, from the session's on_event (the network lock is held).
void OnEvent(const coop::net::Event& event, coop::net::Client& client);
// Present thread, once per frame: sends our list on each connection (again once hashed), the host's shared
// settings when they change, hands the host's values on, and compares. `session` null when not connected.
void Frame(coop::host::Session* session);
// The chat lines since the last call.
std::vector<std::string> TakeLines();

// For the Mods tab.
struct View {
    bool connected = false;
    bool hosting = false;
    bool host_list_known = false;
    std::vector<std::string> differences;  // this game's against the host's (guest), empty when the same
    std::vector<std::string> guests_differ;  // host: "Player 2 (Zelda): 1 mod differs"
    std::size_t mods = 0;  // this game's shared mods (its MOD_LIST)
    std::string seed;      // the randomizer seed word it plays, "" none
    // A guest's: the host's MOD_LIST once it came, and the host's name (design-mods-match-host-0144). Empty otherwise.
    std::optional<coop::protocol::ModList> host_list;
    std::string host_name;
};
View Now();

}  // namespace CoopModShare
