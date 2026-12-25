// The mod loader's library (docs/mods.md): what is in the mods folder, each
// mod's mod.json, the player's order and switches, and what Hookshot will
// index at the next start. Files and text only: no game, no co-op session, no
// threads, so the tests drive all of it in a temporary folder.
//
// The mods folder is Hookshot's own (<game>\mods, or HOS_MODS): a mod made for
// Hookshot or an emulator works as it is. The order and the switches go into
// <mods>\coop-mods.list, which Hookshot's host/mods.c reads at the start
// (patch 0011, hos_coop_mods.h); nothing is ever renamed or moved.
#pragma once

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "coop/protocol/messages/session.hpp"

namespace CoopMods {

// The plugin interface this loader serves (coop_mod_api.h COOP_MOD_API_VERSION).
inline constexpr int kApiVersion = 6;   // (static_assert in coop_mod_plugins.cpp: the two stay equal)

inline constexpr std::size_t kMaxId = 48;
inline constexpr std::size_t kMaxManifestId = 128;  // mod.json's "id" as written, "<namespace>/" included
inline constexpr std::size_t kMaxVersion = 32;
inline constexpr std::size_t kMaxSettings = 32;       // per mod
inline constexpr std::size_t kMaxSettingKey = 32;
// A setting's value (and a text setting's "max_length"): the protocol's MOD_SETTINGS value (row 447: 30000, OOTRR's
// settings string; 512 before), so every value a mod takes can be shared.
inline constexpr std::size_t kMaxSettingValue = coop::protocol::kMaxModSettingValueChars;
inline constexpr std::size_t kMaxManifestBytes = 256 * 1024;
inline constexpr const char* kManifestFile = "mod.json";
inline constexpr const char* kSettingsFile = "coop-mods.settings.json";

std::filesystem::path FromUtf8(std::string_view text);
std::string ToUtf8(const std::filesystem::path& path);  // '/' between the parts

// ---- mod.json ----

enum class SettingType { Toggle, Choice, Number, Text };

// One row of a mod's settings page. Values are text everywhere (the file, the
// plugin interface, the wire): "0"/"1" for a toggle, a choice's value, a
// number as written, the text itself.
struct Setting {
    std::string key;    // [a-z0-9_]{1,32}
    std::string name;   // the row's caption
    std::string help;   // one line under the row
    SettingType type = SettingType::Toggle;
    std::string initial;
    std::vector<std::pair<std::string, std::string>> choices;  // value, caption (Choice)
    double min = 0, max = 0, step = 1;                         // Number
    std::size_t max_length = 64;                               // Text
    bool restart = false;  // a change shows only after a restart
    bool shared = false;   // in co-op the host's value is everyone's
};

// Who needs the mod in a co-op game.
enum class Share {
    Everyone,  // every player needs the same mod (the default: it changes the game)
    Own,       // each player's own business (a HUD, a camera): not compared
};
// A mod's place in co-op is Counts(mod) (below): its mod.json's word, else what its files are.

struct Manifest {
    std::string id;           // [a-z0-9][a-z0-9._-]{0,47}; from the folder's name without one
    std::string name;         // shown; the folder's name without one
    std::string version = "0";
    std::string author;
    std::string description;
    std::string code;         // this system's library, a path inside the mod's folder; empty: none
    int api = 0;              // the plugin interface the code was written for (0: not said)
    Share share = Share::Everyone;
    bool share_said = false;  // the file itself has "coop" (else `share` is only the default)
    bool code_said = false;   // the file itself has "code" (also when it is only for the other system)
    std::vector<Setting> settings;
    // "file_select": true: the code is a save screen's file select that the title's Continue and New Game both open
    // (mod API v2 menu screens): the title's own menu then has one Start row for both (CoopTitleMenu::MenuFor).
    bool file_select = false;
};

// An id made from any name: lower case, everything else '-', never empty.
std::string IdFrom(std::string_view name);
bool ValidId(std::string_view id);
// mod.json's "id" as co-op uses it: the part after a "<namespace>/" (OOTRR writes "local/randomizer-<seed>"),
// A-Z read as a-z; a randomizer seed's folder (its IdFrom is a seed id) keeps the folder's id. Not checked: ValidId.
std::string ManifestId(std::string_view id, std::string_view folder_name);
// A path that stays inside its folder: relative, no "..", no drive; '/' or '\' between the parts.
bool SafeRelative(std::string_view path);
// Whether `value` is one the setting can have.
bool ValidValue(const Setting& setting, std::string_view value);

// A mod.json's text read strictly: nothing, with why in plain English, when it is not valid (the mod's game files
// still load, its code and settings do not). `folder_name` gives the id and the name when the file has none.
std::optional<Manifest> ParseManifest(std::string_view text, std::string_view folder_name, std::string* problem);
// The manifest of a mod without a mod.json.
Manifest PlainManifest(std::string_view folder_name);

// Longshot 4's manifest file. OOTRR >= 0.9.1 writes it into every seed in place of mod.json (its mod_out.rs
// write_mod_toml: id "local/<the seed folder's name in lower case>", name, version, description; an old mod.json is
// deleted). Longshot 4 then names the seed's row by that id (loader/mod.rs find_mods), no longer local/<folder>.
inline constexpr const char* kTomlManifestFile = "mod.toml";
// What co-op reads of a mod.toml: its top-level "id", "name", "version" and "order" strings (the first of each, before any
// [table]); a key that is not there, or not a plain one-line string, is empty. Not a TOML reader: Longshot's is.
struct TomlManifest {
    std::string id;
    std::string name;
    std::string version;
    std::string order;   // "last": below every mod that does not say so, so its files win (loader/mod.rs put_last)
};
TomlManifest ReadTomlManifest(std::string_view text);
// Whether a mod.toml id can be a Longshot row's id as co-op sends it: "<owner>/<name>", both parts non-empty, of
// a-z 0-9 . _ - (OOTRR's mod_id makes no other), at most kMaxManifestId.
bool TomlIdOk(std::string_view id);

// ---- the folder ----

struct Mod {
    std::string name;               // as Hookshot names it: the path under the mods folder with '/'
    std::filesystem::path folder;
    Manifest manifest;
    bool has_manifest = false;
    bool has_romfs = false;
    bool has_exefs = false;         // an exefs folder: code patches, built into the game by a game build
    // its .ips and .pchtxt files there (host/mods.c exefs_status counts the same): file name, FNV-1a 32 of the bytes
    std::vector<std::pair<std::string, unsigned long>> exefs_patches;
    bool internal = false;          // co-op's own packs: always on, not listed, not compared
    bool folder_off = false;        // Hookshot's own switch: a folder name starting with '-' or '_'
    bool listable = false;          // its name can go into coop-mods.list (plain ASCII, short enough)
    std::filesystem::path code;     // the library to load, checked to be a file inside the folder; empty: none
    std::string problem;            // why its mod.json or its code is left out, in plain English; empty: fine
    std::string toml_id;            // its mod.toml's id when TomlIdOk (Longshot 4 names its row so); empty: none
    bool loads_last = false;        // that mod.toml says order = "last"
    // Its files alone (LooksOnly): game files that are all of an own kind (OwnKind), no code or script, no other folder
    // Longshot loads (exefs, cheats, patches, ...). Then `look_files` is how many. Else `world_file` is the first other
    // thing found ("exefs", "code", a romfs path in lower case; empty: no game files at all).
    bool looks_only = false;
    std::size_t look_files = 0;
    std::string world_file;
};

// Whether a game file (`key`: its romfs path, lower case, '/') is only looks, sound, screens or texts, so it cannot
// change the world the players share (docs/mods.md "Mods in co-op"). The one table of these kinds.
bool OwnKind(std::string_view key);
// Who needs the mod in a co-op game: what its mod.json says, else Own for a looks-only mod and Everyone for any other.
Share Counts(const Mod& mod);
// Whether a guest's mod is matched to the host's: one that counts for everyone; and one that is the guest's own only by
// its files, when the host lists it all the same (a host before 0.15.2 lists every mod): as with two such games.
bool Matched(const Mod& mod, bool host_lists_it);
// The mod's place in co-op as the log says it: "looks or sound only (12 files)", "counts for everyone: rsdb/x.byml".
std::string CountsLine(const Mod& mod);
// The same for the player, the help of the mod's row in the Mods tab; empty when there is nothing to say (no game files).
std::string CountsNote(const Mod& mod);

// Every mod under the folder, sorted by name as Hookshot sorts them. As host/mods.c finds them (a folder holding a
// romfs or exefs folder, at most four levels down, names starting with '.' and the kit's own make and keep folders
// skipped, hos_coop_mods_kit_folder), and also a folder holding a mod.json (a code-only mod), and the folders
// Hookshot's own '-' / '_' rule turns off. Two mods with one id: the
// later one gets a problem and "<id>-2". A folder that cannot be read is skipped.
std::vector<Mod> Scan(const std::filesystem::path& mods_root);

// Hookshot's order of two names (ASCII letters without case).
bool NameLess(std::string_view a, std::string_view b);
bool NameSame(std::string_view a, std::string_view b);

// ---- the player's order, switches and settings ----

struct State {
    std::vector<std::string> order;  // mod names, the first wins a file two mods have
    std::vector<std::string> off;    // mod names turned off
    std::map<std::string, std::map<std::string, std::string>> settings;  // by mod id, then key
    // the list's "default off" line (hos_coop_mods.h, Original game): a mod the list does not name is off, so a mod
    // put into the folder later joins the order off, not on (player report 266)
    bool default_off = false;

    bool IsOff(std::string_view name) const;
};

// The state for the mods found: names of mods that are gone dropped, mods the order does not name yet added under
// the named ones in Hookshot's own order (so adding them changes nothing: on, or off with default_off), internal mods
// never named.
void Normalize(State& state, const std::vector<Mod>& mods);

// coop-mods.list's text for the state (hos_coop_mods.h), and the state a list's text gives (order and off only).
std::string ListText(const State& state, const std::vector<Mod>& mods);
bool ReadListText(std::string_view text, State& state);

// Reads coop-mods.list and coop-mods.settings.json from the mods folder; a missing file is an empty state, a broken
// one is said in `problems` and counts as missing.
State Load(const std::filesystem::path& mods_root, std::vector<std::string>* problems);
// Writes both (each to a temporary file first, then renamed over the old one). False with `problem` on failure.
bool Save(const std::filesystem::path& mods_root, const State& state, const std::vector<Mod>& mods,
          std::string* problem);

// coop-mods.settings.json alone (Longshot v4: the list is the profile's, never written here, design-longshot4-p4 2.9).
bool SaveSettings(const std::filesystem::path& mods_root, const State& state, std::string* problem);

// A setting's value now: the player's when valid, else the mod's initial one.
std::string ValueOf(const Mod& mod, const Setting& setting, const State& state);

// ---- what the game uses ----

// The mods Hookshot indexes at the next start with this state, in its order (the last wins): exactly
// hos_coop_mods_rank over ListText, then the name.
std::vector<std::string> IndexOrder(const std::vector<Mod>& mods, const State& state);

// coop-mods.applied (written by a hookshot.exe with patch 0011 at each start). One file per mods folder: games that
// share the folder (local co-op, Nucleus) share it, the host started last wins (Loader::Start, row 486).
struct Applied {
    bool valid = false;
    unsigned long pid = 0;
    std::vector<std::pair<std::string, int>> on;  // name, RomFS files, in the order indexed
    std::vector<std::string> off;
};
Applied ParseApplied(std::string_view text);
// A file that is there but cannot be opened or is not valid is read again, up to 10 times 50 ms apart (another
// game's host may be writing it, share mode 0). No file: no retry.
Applied LoadApplied(const std::filesystem::path& mods_root);
// The same; `wait` does each wait between reads (tests: counted, no real time).
Applied LoadApplied(const std::filesystem::path& mods_root, const std::function<void(std::chrono::milliseconds)>& wait);

// coop-mods.starting: the code mod whose library is being opened and started now. Written before, removed after; a
// file still there at the next start means that mod crashed or hung the game in its start, so it is skipped.
inline constexpr const char* kStartingFile = "coop-mods.starting";
struct Starting {
    unsigned long pid = 0;  // the game that wrote it
    std::string name;       // the mod's folder name
};
std::string StartingText(const Starting& s);
std::optional<Starting> ParseStarting(std::string_view text);
bool WriteStarting(const std::filesystem::path& mods_root, const Starting& s);
std::optional<Starting> LoadStarting(const std::filesystem::path& mods_root);
void ClearStarting(const std::filesystem::path& mods_root);

// ---- what a mod is, for comparing two players' ----

using Hash = std::array<std::uint8_t, 16>;
inline constexpr Hash kNoHash{};

struct Hashes {
    Hash game_files{};  // romfs: every file's path (lower case, '/') and bytes, in path order; zero without files
    Hash code{};        // the library's bytes; zero without one
    std::uint64_t files = 0, bytes = 0;
};
// What stands for one of a mod's game files in its hash (`key`: its romfs path, lower case, '/'): the file itself,
// another file (the mod's own copy of one the kit rewrote on this PC), or nothing (left out: not the mod's content).
using StandIn =
    std::function<std::optional<std::filesystem::path>(const std::filesystem::path& file, const std::string& key)>;
// Reads the whole mod (slow for a big one: call it off the game's threads). `stop`, when given, is asked now and
// then; true ends the work early with nothing. `stand_in`, when given, picks each game file's bytes (StandIn).
std::optional<Hashes> HashMod(const Mod& mod, const std::function<bool()>* stop = nullptr,
                              const StandIn* stand_in = nullptr);
std::string Hex(const Hash& hash);

}  // namespace CoopMods
