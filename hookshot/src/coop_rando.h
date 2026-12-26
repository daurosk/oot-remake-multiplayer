// The OoT Remake randomizer as the mod loader's first built-in mod
// (docs/mods.md "The randomizer"). The randomizer itself is OOTRR
// (github.com/REALAZK/ootrr, GPL-3.0-or-later since 0.5.0): a program that makes a seed and builds a
// RomFS mod from it and the player's own game files. This file drives it:
//
// - mods\oot-remake-randomizer\mod.json (written here when missing) holds the
//   switch and the settings: the seed and the preset are "shared", so in co-op
//   the host's are everyone's (MOD_SETTINGS);
// - each seed is built once, by `ootrr generate` + `ootrr build --host
//   hookshot`, into its own mod folder mods\randomizer-<seed>; the Mods tab's
//   list turns that one on and every other seed off. Hookshot reads the mods
//   at its start, so a new seed plays after a restart of the game, never after
//   a game build;
// - nothing of the game is in this repository or the kit: OOTRR reads the
//   player's own game files, by default the ones the kit's build unpacked
//   beside the game (<game>\romfs). The kit brings OOTRR (<game>\tools\ootrr,
//   hookshot\OOTRR.txt), so a player sets nothing up.
//
// The rules (what to build, which folders to switch, the command lines) are
// plain functions for the tests; Rando runs them in the game.
#pragma once

#include <atomic>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <mutex>
#include <optional>
#include <utility>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <map>
#include <vector>

#include "coop_mods.h"

namespace CoopRando {

inline constexpr const char* kFolder = "oot-remake-randomizer";  // the switch and the settings
inline constexpr const char* kId = "oot-remake-randomizer";
inline constexpr const char* kSeedPrefix = "randomizer-";          // + the seed word: one built seed
// OOTRR's own output folder (OOTRR-<seed word>), copied into mods by hand: no seed of co-op's (only kSeedPrefix folders
// the Mods tab built are; the server never counts it), so the seed gate says so and its Yes switches it off
// (fix-seed-builds-old-one-0144). Any case.
inline bool IsOotrrFolder(std::string_view name) {
    constexpr std::string_view kOotrr = "ootrr-";
    if (name.size() <= kOotrr.size()) return false;
    for (std::size_t i = 0; i < kOotrr.size(); ++i) {
        const char c = name[i];
        if ((c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c) != kOotrr[i]) return false;
    }
    return true;
}
inline constexpr const char* kSeedFile = "coop-seed.txt";          // OOTRR writes it into a Hookshot mod
inline constexpr const char* kPresetFile = "coop-rando.txt";       // we write the preset it was built with
inline constexpr const char* kLogFile = "last-build.txt";          // in kFolder: OOTRR's output
// In kFolder: the seed folders a host's world switched off in this guest's game, one per line, switched on again
// when it plays alone (Decide: Want::restore, Plan::remember / forget).
inline constexpr const char* kHostOffFile = "host-switched-off.txt";
// In kFolder: the host's hand-put seed folder a host's world switched ON in this guest's game (it had it off), switched
// off again when it plays alone (Want::host_on, Plan::remember_on / forget).
inline constexpr const char* kHostOnFile = "host-switched-on.txt";
// fix-rando-old-seed-merge-0144 (rows 1240, 1260): in kFolder, the one seed folder this game keeps (Plan::merge_seed;
// merge_tables.py SEED_KEEP_FILE). With another seed still on above it the start merge goes into that one, whose files
// the game reads, and names this one as the seed the settings ask for (row 2308).
inline constexpr const char* kMergeSeedFile = "merge-seed.txt";
inline constexpr const char* kTablesFile = "coop-tables.txt";      // in a seed: the size tables it was built beside
// In a seed, for the players to share (player report: no spoiler log to post): OOTRR's own spoiler log (`generate
// --spoiler`, kept as <seed folder>.spoiler.txt beside the seed file in kFolder) and the seed's OOTRR1- settings string
// (the seed file's "settings"). Every build writes both, host and guest alike (each builds the same seed).
inline constexpr const char* kSpoilerFile = "spoiler.txt";
inline constexpr const char* kSettingsFile = "settings.txt";
inline constexpr const char* kPresets[] = {"default", "races", "easy", "open_world", "keysanity", "full_shuffle", "open", "open_fast", "full_open", "dungeons_hard"};
// The kit's own presets (rows 250/255): OOTRR's easy and open_world presets ask for settings its build cannot apply
// (small keys removed, adult start, open bridge: "This build cannot apply these settings yet"), so these two are
// OOTRR1- settings strings made of only the openness settings it does apply (forest, Kakariko, Zora, Door of Time,
// Gerudo Fortress open or fast, Ganon's trials skipped, boss keys removed). Each is given to `generate` in place of
// its name; the Settings row uses the name, the folder the name and the string's hash (FolderFor). Empty: not one of
// ours (OOTRR's own preset id). Both set door_of_time_escape "moat" (row 53: the Ocarina of Time lies in the castle
// moat from the start, so the two ocarina checks need no Spiritual Stones) and differ only in gerudo_fortress (open
// / fast): open_fast had door_of_time_condition "vanilla" until 0.12.0 (made again with OOTRR 0.8.2's own encoder,
// every other setting the same). full_open (0.13.0, owner 11-29 "Full shuffle (all open)"): every shuffle OOTRR 0.8.2
// builds (chests, pots, crates, grass, rocks, freestanding items, songs, rewards, Skulltulas, shops, cows, beehives,
// merchants, frogs, ocarinas, Kokiri Sword, small keys anywhere) with every area open as in open; Silver Rupee shuffle
// stays off (OOTRR's build fails on it: SeedSilverRupees). Made and built with OOTRR 0.8.2 (the settings coord refs
// full-shuffle-0121 all.json); OOTRR 0.9.0 retired its setting 53 (adult trade quest checks: "Adult trade quest checks
// now always shuffle the adult trade items") and reads it as adult_trade_shuffle on, so the string is the one 0.9.0's
// own encoder writes for it (a seed's "settings"): the same settings with adult_trade_shuffle in place of 53, nothing
// else changed (settings-dump --decode of both). races (0.13.0) is OOTRR 0.9.0's own preset. tools/rando/
// check_presets.py decodes every own string with the pinned OOTRR in CI (no warnings). dungeons_hard (row 498, owner
// "Shuffled dungeons (hard)"): OOTRR 0.9.1's defaults + shuffle_entrances dungeons, pots / crates / rocks / grass all,
// forest, Kakariko, Zora's Fountain and Door of Time open, enemy_health and enemy_damage 125 (escape moat is the
// default); written by 0.9.1's own encoder (serve --stdio /api/settings/encode), generated and built once with it.
inline const char* OwnPresetString(std::string_view name) {
    if (name == "open") return "OOTRR1-AMAQABABAADACAQHAEBA6AIACAAQCEQBAEPACAJGAEASOAIBGMAQCTABAFHACATJAEAG2AIDQ4AQCADGXY";
    if (name == "open_fast") return "OOTRR1-AMAQABABAADACAQHAEAQ6AIACAAQCEQBAEPACAJGAEASOAIBGMAQCTABAFHACATJAEAG2AIDQ4AQCAEDLQ";
    if (name == "dungeons_hard") return "OOTRR1-AMAQABABAADACAQJAEBQUAIDEYAQCJYBAEZQCAKOAEBFKAIBKYAQGVYBANUQCADNAEBW4AX2AFXQF6QBQ4AQCAF6IE";
    if (name == "full_open") return "OOTRR1-AMAQABABAADACAQHAEBASAIDBIAQGDABAIHACBQPAEABAAIBCIAQCHQBAETACAJHAEASQAICFYAQCMYBAE2ACARWAEATQAIBHIAQKQIBAFBACAKDAEAUSAIBJIAQCSYBAFHACASTAEAVIAIBKYAQGVYBANOQCAK6AEAV6AIAMEAQG3IBAOVQCAIB266Q";
    return "";
}
inline constexpr const char* kPresetsFile = "presets-ok.txt";   // in kFolder: which presets the installed OOTRR builds

// The control mod's mod.json.
std::string ManifestText();

// The seed as OOTRR writes it into coop-seed.txt and as the folder is named: ASCII letters, digits, '_' and '-',
// at most 63, "seed" when nothing is left.
std::string SeedWord(std::string_view seed);
// The seed's folder: "randomizer-<word>", with "-<preset>" for a preset other than "default", or "-s<8 hex digits>"
// (a hash) for a settings string (IsSettingsString: too long for a folder name). A kit preset (OwnPresetString) is
// "-<preset>-<8 hex digits>", the hash of its string (row 53, 0.12.0): Decide finds a built seed by its folder, so a
// string changed under the same name kept the old world in a folder built before and gave a fresh build another one
// for the same seed (the row 274 mismatch). A seed built before 0.12.0 under "-open" is made once again under the new
// name (the same string and seed: OOTRR is deterministic, the same world); the old folder is switched off and stays.
std::string FolderFor(std::string_view seed, std::string_view preset);
// OOTRR's settings string, as its own page shows it and as `ootrr generate` takes in place of a preset (the .ootrr
// file's "settings", "OOTRR1-EYAQCTABAHIHE" for default with OOTRR 0.5.0; player report #48: a seed made on OOTRR's
// page for its extra settings). The "settings" setting holds one: when set and valid it is used in place of the
// preset (shared, so a guest builds the host's). Valid: "OOTRR" then letters, digits, '-' and '_', at most
// kSettingsMax, spaces around it left out (SettingsString gives it trimmed; empty when not valid).
// Row 447: 400 was too short (a string with excluded locations); this is the one shared cap, the mods tab's, the
// settings file's and MOD_SETTINGS' (coop/protocol messages.hpp kMaxModSettingValueChars says how it was found).
inline constexpr std::size_t kSettingsMax = CoopMods::kMaxSettingValue;
bool IsSettingsString(std::string_view text);
std::string SettingsString(std::string_view text);
// The settings as the tab and the log name them: a preset, or "settings OOTRR1-EYAQCT..." (cut).
std::string SettingsName(std::string_view preset);
// rando-log-full-settings-0153: the log's lines of what a build makes, once per build: "seed AB12 is made from the preset
// default" or its whole settings string, so a player's log makes the seed again ("ootrr generate <string> <seed>"). A long
// string goes in parts of kSettingsLogPart, "... (1/3): ...", as one log line may be cut.
inline constexpr std::size_t kSettingsLogPart = 800;
std::vector<std::string> SettingsLogLines(std::string_view seed, std::string_view preset);
// A new seed for a host who has none: 8 letters and digits from `entropy`.
std::string NewSeed(std::uint64_t entropy);

// A seed built before, as found in the mods folder.
struct Built {
    std::string name;    // the mod's folder name (randomizer-...)
    std::string seed;    // coop-seed.txt
    std::string preset;  // coop-rando.txt; empty when not ours
    std::string tables;  // coop-tables.txt (TablesStamp); empty when built before it
    bool shared_files = true;  // settings.txt is there (kSettingsFile; false: built before it)
    std::string merged_in = {};  // SeedMergedIn: the other mods' tables the kit merged into its live table; empty: none
};
std::vector<Built> Scan(const std::filesystem::path& mods_root);

struct Want {
    Want() = default;
    Want(bool on_, std::string seed_, std::string preset_)
        : on(on_), seed(std::move(seed_)), preset(std::move(preset_)) {}
    bool on = false;
    std::string seed;    // empty: none yet
    std::string preset;  // a preset, or a settings string (IsSettingsString) in its place
    // Row 145: a seed folder is only switched off behind the player's back when the player asked for it.
    bool guest = false;       // the host's values decide `on` (a guest in the host's world)
    bool turned_off = false;  // the player turned our switch from on to off in this run
    std::vector<std::string> restore;  // kHostOffFile: what a host's world switched off here
    std::vector<std::string> host_on;  // kHostOnFile: what a host's world switched on here
    // A guest whose host plays a seed folder put in by hand (kHandSeedKey): that folder, and `keep` the same when this
    // game has it with the same files (SeedFilesHash): kept on in the host's world. `hand_pending`: this game has the
    // folder, its hash is not known yet (Decide waits).
    std::string host_hand;
    std::string keep;
    bool hand_pending = false;
    // Row 470: a guest whose run plays a seed (`keep` = that folder). The server let it in, so the host's run plays the
    // same seed whatever the host's settings say (a row off, On turned off, another seed word): it stays on, the
    // host's on / seed / preset are not used to build or switch in this run, and no restart is asked for.
    bool run_same = false;
    // fix-rando-players-0142: Loader::Move can put the seed first in this run (Hookshot with the Mods list). False on
    // Longshot 4, where a move waits for a window or the next start: Decide then never plans a switch for the order
    // alone (Work looped on it for ever, the seed gate's Join page stuck on "Building").
    bool can_move = true;
};

struct Plan {
    // use: only switch the folders (on / off). refresh: the seed is built, but beside other size tables than now
    // (a puppet pack made or made again after it): it is built again and only its size table is taken.
    enum class Do { nothing, build, refresh, use } what = Do::nothing;
    std::string folder;                 // the seed's folder (build / use)
    std::vector<std::string> on;        // folders the list turns on (first wins: the seed's)
    std::vector<std::string> off;       // folders the list turns off (every other seed; all when the randomizer is off)
    std::string why;                    // one plain line for the log and the tab
    bool for_tables = true;             // refresh: for the size tables (false: only for spoiler.txt / settings.txt)
    std::vector<std::string> remember;  // a guest: `off` goes into kHostOffFile, to come back on alone
    std::vector<std::string> remember_on;  // a guest: the host's hand-put seed switched on, into kHostOnFile
    bool forget = false;                // kHostOffFile and kHostOnFile are done with (removed)
    // fix-rando-old-seed-merge-0144: the seed folder this game keeps (folder; a guest's host hand-put seed: Want::keep),
    // "" none. Written to kMergeSeedFile (the start merge names it when another seed is on above it).
    std::string merge_seed;
};
// What the game must do for `want`, given the seeds built and which mods are on now (Loader rows). `tables`: the
// TablesStamp of the other mods' size tables now; a built seed with another one is refreshed (none: not compared),
// unless it is current by the kit's merge (BuiltCurrent, `inputs`: MergeInputs of the same tables).
Plan Decide(const Want& want, const std::vector<Built>& built, const std::vector<CoopMods::Row>& rows,
            const std::optional<std::string>& tables = std::nullopt,
            const std::optional<std::string>& inputs = std::nullopt);

// A seed put in by hand (Nax 2026-11-20: built with an OOTRR from source, or made on OOTRR's page, its folder copied to
// every player): a seed folder without kPresetFile. The host tells the guests which one this run plays, as one more
// MOD_SETTINGS value of the control mod (key kHandSeedKey, "<SeedFilesHash> <folder>"; a key no manifest has, so an
// older guest keeps it unread). A guest with the same folder and the same files keeps it on; any other guest switches
// its seeds off for the host's world, as before, and both chats say why.
inline constexpr const char* kHandSeedKey = "hand_seed";
// The seed folder this run plays, when it is one put in by hand: the first row (the winner) of the seed folders the
// game indexed at its start; empty when none, or when it is ours (built by the kit: kPresetFile).
std::string HandPlaying(const std::vector<Built>& built, const std::vector<CoopMods::Row>& rows);
std::string HandSeedValue(std::string_view hash, std::string_view folder);  // empty when too long to send
bool ParseHandSeed(std::string_view value, std::string* hash, std::string* folder);
// What makes two copies of a seed the same world: every file under <folder>/romfs, by path (lower case, '/') and
// bytes, in path order, as FNV-1a 64 (16 lower-case hex). The files the kit's start rewrites in a winning mod are read
// from the copies it keeps of the mod's own (merge_tables.py: romfs/System/Resource/<f> from _coop-size-table/<f>,
// romfs/RSDB/<f> from _coop-rows/<f>, and the GameData lists and Mals archives from _coop-gamedata, _coop-archives), so
// two players match after their own merges. A kept copy counts only while its stamp names the file now (a seed built
// again in the folder is read as it is). Nothing outside romfs counts
// (coop-seed.txt, the kit's marks). Empty: no files, one could not be read, or `stop` turned true.
std::string SeedFilesHash(const std::filesystem::path& folder, const std::function<bool()>* stop = nullptr);
// What stands for a mod's game file `file` (romfs path `key`, lower case, '/') in the hash co-op compares
// (CoopMods::StandIn, row 274: one seed on one kit hashed alike on every PC): nothing for its size tables
// (romfs/System/Resource/<f>: file sizes, into which the kit, OOTRR and the button prompts merge the other mods' entries
// on each PC, e.g. Character Select's own looks), the mod's own kept copy of a file the kit's start merged other mods'
// rows, saved values or archive members into (as SeedFilesHash), else the file itself. Any mod's folder. For Character
// Select (IsCharacterSelectMod) also nothing for its look files (IsLookFile): each player's own choice (its NPC
// part is an opt-in download, its looks are per player), never the world; its UI, menus (Sequence), saved values
// (GameData), actor tables (RSDB), text (Mals), SLink2 and actor packs (Pack) still count. A Link model the kit's start
// rewrote (merge_tables.py merge_self_models, _coop-models) is read from the mod's own kept copy, but for seeds.
std::optional<std::filesystem::path> ShareStandIn(const std::filesystem::path& folder,
                                                  const std::filesystem::path& file, const std::string& key);
// The way ShareStandIn's hash of that mod is made, for its mark (coop/protocol/mod_world.hpp mark_hash_way):
// kHashWayModels when the mod has a Link model the kit rewrites (rewritten on this PC or not), else kHashWay.
std::uint8_t ShareHashWay(const std::filesystem::path& folder);
// Character Select's folder: a mod whose name has "character select" in any case (the kit installs it as "OoT Character
// Select"; the same rule as coop_pause_tab.h SnailCodeBuiltIn).
bool IsCharacterSelectFolder(std::string_view name);
// Character Select's folder by its name (IsCharacterSelectFolder) or by its own files, so a renamed copy is still known:
// its characters.json (the mod's own list of characters) or the kit's install stamp coop-charsel.txt.
bool IsCharacterSelectMod(const std::filesystem::path& folder);
// A look file by its romfs path (lower case, '/'): textures (Tex/), models and skeletons (Model/), cloth (Phive/Cloth/;
// the rest of Phive/ holds collision shapes, which change the world, so they count), sounds and voices (Sound/).
bool IsLookFile(std::string_view key);
// The chat lines about the host's hand-put seed: this game's (a guest) and the one the host gets (TellLine's limit).
enum class HandMatch { same, missing, different };
std::string HandLine(HandMatch match, std::string_view folder, bool restart);
std::string HandTellLine(HandMatch match, std::string_view folder);

// OOTRR's command lines (arguments after the program).
// `spoiler`: where OOTRR writes its spoiler log (--spoiler, in every OOTRR release); empty: none.
std::vector<std::string> GenerateArgs(const std::string& preset, const std::string& seed,
                                      const std::filesystem::path& seed_file,
                                      const std::filesystem::path& spoiler = {});
// The settings string a seed file (.ootrr, JSON) was made with: its "settings" (IsSettingsString), empty when none.
std::string SeedSettings(std::string_view seed_file_text);
// Whether a seed file (.ootrr, JSON) places shop items (shopsanity: a top-level "shops" object with an entry). Such a seed
// sells its one-time shelves once (lichii/hook/coop_shop_sale.h: co-op shares their sold counters).
bool SeedShops(std::string_view seed_file_text);
// Whether a seed file (.ootrr, JSON) places Silver Rupees as items ("Silver Rupee (<room>)": OOTRR's
// shuffle_silver_rupees, on in a pasted settings string). OOTRR 0.8.2 makes such a seed but cannot build it ("chest ...
// Silver Rupee not found in the scenes"; 0.9.0 and 0.9.1 too, slice/silver.rs), so the build is not tried and
// SilverRupeesLine says what to change.
bool SeedSilverRupees(std::string_view seed_file_text);
// Whether a seed file (.ootrr, JSON) shuffles the adult trade items (OOTRR 0.9.0+ adult_trade_shuffle, on in full_open):
// a "placements" value is an adult trade item after the Pocket Egg ("Pocket Cucco" ... "Claim Check"), which only that
// setting puts in the pool (with it off the trade chain is the game's and no trade spot or item is listed). OOTRR then
// settles the trade quest's step itself (open_world/trade_shuffle.rs settle: the item that is out, else the earliest
// held), so co-op's own step raise (lichii/hook/coop_hook.cpp FollowTradeItem, row 117) stays out of it.
bool SeedTradeShuffle(std::string_view seed_file_text);
inline constexpr const char* kSilverRupeesLine =
    "Silver Rupee shuffle (shuffle_silver_rupees) is on in the Settings string, and this OOTRR cannot build it yet: "
    "turn Silver Rupee shuffle off in Customize settings (or on OOTRR's page and paste the new string), or pick a preset";
// Whether a settings string has Triforce Hunt on and "Also requires beating Ganon" off: the piece that reaches the goal
// rolls the credits, and only for the player who picks it up. Co-op refuses such a seed; alone it is made and played.
bool HuntAlone(std::string_view settings);
inline constexpr const char* kHuntAloneLine =
    "In co-op, Triforce Hunt needs \"Also requires beating Ganon\" on: without it the game ends for one player only.";
// Row 331: whether a seed file (.ootrr, JSON) places a "Gold Skulltula Token" at a location that is not a Gold
// Skulltula's (its "placements" name has no "GS " and does not end in " GS"): tokens shuffled into chests, pots and rewards (OOTRR
// shuffle_skulltulas). Co-op's token guard then lets another one-time pickup pay for a token gain
// (coop::host::FlagWatcher::set_tokens_anywhere).
bool SeedTokensOffSkulltulas(std::string_view seed_file_text);
// The item a seed file (.ootrr, JSON) places at `location` (its top-level "placements" object, OOTRR settings/seed.rs:
// location name -> item name), or none when the location is not listed (it keeps its vanilla item) or the file has
// no placements. lichii/hook/coop_story.h GiftShuffled (row 237): Saria's gift and the moat's ocarina.
std::optional<std::string> SeedPlacement(std::string_view seed_file_text, std::string_view location);
// The folder of extra enemy files beside an OOTRR program (extra-behaviors; the kit puts enemies/extra there when its
// OOTRR knows the option), empty when there is none or it holds no enemy file (a .json that is not one of the builder's
// two own names). There: every seed build with that program takes it (kit-paths.ps1 Get-KitExtraBehaviors, lib.sh
// kit_extra_behaviors: one rule).
std::filesystem::path ExtraBehaviors(const std::filesystem::path& ootrr);
// extra: ExtraBehaviors of the program that builds; empty = no such arguments.
std::vector<std::string> BuildArgs(const std::filesystem::path& seed_file, const std::filesystem::path& game_folder,
                                   const std::filesystem::path& mods_root, const std::string& folder,
                                   const std::filesystem::path& extra = {});
// The game uses one resource size table, the one of the mod that wins (the seed), so the seed's must hold every
// other mod's entries. OOTRR 0.5.0 merges those only from mods/<name>/romfs, and the puppet pack is deeper
// (mods/contents/<title>/coop-puppet): without its entries the game aborts while it loads; 0.6.0 reads deeper
// folders too, but not the Mods tab's switches (a row switched off would still count). So the seed is built in
// `stage`, where this copies the size tables (romfs/System/Resource/*.rsizetable.zs) of every other mod under
// `mods_root` the game loads next time, each into <stage>/<n>/romfs/System/Resource. Left out: seeds
// (randomizer-*), the control folder, a folder whose name starts with '-' or '_' (Longshot skips those) and a row
// switched off. The count of tables copied; -1 when one could not be copied.
// Also copied (after those): MergedSeedTables. A seed made again in the game for the other mods' tables (Plan::Do::
// refresh) replaced its table with OOTRR's, built from the other mods' own tables alone: every entry the kit's
// merge_tables.py had raised in it (the Character Select archive merged with the pack's members: Player_Child.pack
// 1,474,696 bytes on Character Select's own 1,471,864, rc12 lane1-A 2026-12-02) was gone until the next merge, and a
// start without that merge loaded the pack bigger than its entry. OOTRR keeps every staged table's larger entry.
int StageSizeTables(const std::filesystem::path& mods_root, const std::vector<CoopMods::Row>& rows,
                    const std::filesystem::path& stage);
// The size tables of seed folders (on, or with no row) that merge_tables.py wrote: its stamp
// <seed>/_coop-size-table/merged.txt names the live table in its `out` (or `prev`) line, with the seed's own copy kept
// beside (merge_one, fit_in_place). They hold the merge's raised entries (its one source: no copy of its rules here),
// so a seed made again keeps them. Sorted. Not in TablesStamp: each merge rewrites them (no refresh loop).
inline constexpr const char* kSizeTableKeep = "_coop-size-table";   // (merge_tables.py KEEP_DIR)
inline constexpr const char* kSizeTableStamp = "merged.txt";        // (merge_tables.py STAMP)
std::vector<std::filesystem::path> MergedSeedTables(const std::filesystem::path& mods_root,
                                                    const std::vector<CoopMods::Row>& rows);
// The other mods' size tables (StageSizeTables' first choice), in the order found.
std::vector<std::filesystem::path> OtherSizeTables(const std::filesystem::path& mods_root,
                                                   const std::vector<CoopMods::Row>& rows);
// What a seed was built beside, as kept in its coop-tables.txt: each table's path under `mods_root`, length and a
// hash of its bytes, sorted. A seed is only as good as its size table: the game reads that one table (the seed sorts
// first), so a puppet pack made after the seed has no sizes there and its actors cannot load (the other players
// invisible with the randomizer on).
std::string TablesStamp(const std::filesystem::path& mods_root, const std::vector<std::filesystem::path>& tables);
// seed-rows-fit: merge_tables.py merges every other mod's size table into our seed when it wins (merge_one), its
// stamp (<seed>/_coop-size-table/merged.txt) naming each input as `in <path under the mods folder> <length> <FNV-1a
// 64>`, read as the mod shipped it (its own table kept in its _coop-size-table when the kit rewrote it there).
// SeedMergedIn: those `in` lines as a TablesStamp ("coop-tables 1\n" + sorted lines) when the stamp names the seed's
// live table now (KeptCopy's rule); empty when it does not, or names no input (fit_in_place: nothing merged).
std::string SeedMergedIn(const std::filesystem::path& mods_root, const std::filesystem::path& seed_folder);
// TablesStamp of `tables`, each line's length and hash those of the table as its mod shipped it (the kept copy while
// the mod's stamp names the table: merge_tables.py original_table / in_line), so it compares with SeedMergedIn.
std::string MergeInputs(const std::filesystem::path& mods_root, const std::vector<std::filesystem::path>& tables);
// A built seed is current for the other mods' size tables now: built beside them (`tables`, its coop-tables.txt), or
// the kit merged exactly them into its live table (`inputs` == its merged_in): the game reads every entry of theirs
// in the seed's table, so no refresh, no hold, no restart after a new kit. fix-rando-players-0142: also when its
// coop-tables.txt is `inputs` itself (a seed stamps MergeInputs since: the tables as their mods shipped them, which the
// kit's start merge does not rewrite).
bool BuiltCurrent(const Built& built, const std::string& tables, const std::optional<std::string>& inputs);
// The mod whose resource size table this run of the game reads, when it is none of co-op's own: any mod with its
// own size table above the puppet pack (player report #48: a seed made on OOTRR's own page, put into mods by hand).
// Longshot serves one size table, the last indexed mod's. With the Mods list (patch 0011) `indexed` is what the game
// indexed, in its order (Loader::Indexed): the list's rows ranked first row last, under them, at rank 0, the mods the
// list does not name (one dropped in since the list was written; the pack, never listed) by name, so such a mod loses
// to the pack when its name sorts under contents/0400486024DEC000/coop-puppet. Null: Hookshot's own order, from
// `rows` (by name, the last wins; only a row the game indexed, Row::on_now). Only a mod holding
// romfs/System/Resource/*.rsizetable.zs counts. That mod's table was made without the pack's entries, so the puppets
// cannot load (invisible, or a crash when the map loads). Empty when the winner is one of our seeds, the control
// folder or the pack, and when the kit merged the pack's entries into the winner's table (MergedByKit; the module
// reads no zstd, so it trusts that mark; `merged`, when given, gets that winner's name and `rule` the mark's rule). A
// seed of ours is built beside every other mod's table, StageSizeTables.
std::optional<std::string> OutsideSizeTable(const std::filesystem::path& mods_root,
                                            const std::vector<CoopMods::Row>& rows,
                                            const std::vector<std::string>* indexed,
                                            std::string* merged = nullptr, std::string* rule = nullptr);
// fix-rando-players-0142: whether `seed`'s size table is the one this run of the game reads (the winner by
// OutsideSizeTable's order among the mods holding one). `winner`, when given, gets that winner ("" when none).
// When it is not, the seed's coop-tables.txt says nothing about what the game reads: no hold, no refresh for it.
bool SeedTableWins(const std::filesystem::path& mods_root, const std::vector<CoopMods::Row>& rows,
                   const std::vector<std::string>* indexed, std::string_view seed, std::string* winner = nullptr);
// The kit's size-table merge (#48 step 2: a seed folder from OOTRR's site just works): the kit start writes ONE table,
// the mod's entries and the puppet pack's (and any other mod's), into the winning mod, and beside its romfs the mark
// kMergedFile: "coop-merged 1", "table <file in romfs/System/Resource> <FNV-1a 64 of it, 16 lower-case hex>", "pack
// <FNV-1a 64 of the pack's table of that name>". True only while both files are still those bytes: a new table
// dropped in or a rebuilt pack makes the mark stale (held and said again until the next kit start merges). Since
// 0.11.3 a fourth line "rule merged|contains" says which rule let the table through: "merged" (the kit wrote it) or
// "contains" (it held every pack entry at no smaller a size already, e.g. a skins mod whose maker merged them in by
// hand; left as it was). No rule line reads as "merged" (an older kit); any other rule is not trusted. `rule`, when
// given, gets it.
inline constexpr const char* kMergedFile = "coop-merged.txt";
inline constexpr const char* kPackFolder = CoopProfileMods::kPackV3;   // (v3's row name; the code uses PackName())
std::string Fnv64Hex(std::string_view bytes);
bool MergedByKit(const std::filesystem::path& mods_root, std::string_view mod, std::string* rule = nullptr);
// fix-rando-tag-table-rows-check (row 1994): whether the game refuses to create an actor with no row in this RSDB
// table (its file name): ActorInfo and GameActorInfo. The pack ships other RSDB tables too (Tag: the _Pvp actors'
// enemy lock-on cursor, pvp-cursor; UIScreen: its menus' screens). A mod that wins one of those without the pack's rows
// costs that feature only, never the puppets, so it must not hold the pack (it held every puppet as a fairy).
bool GatesPuppetCreate(std::string_view table);
// The RSDB tables the puppet pack adds rows to whose rows the game needs to create its actors (ActorInfo,
// GameActorInfo: CoopPuppet_*, ...; GatesPuppetCreate), file names in its romfs/RSDB, sorted.
std::vector<std::string> PackActorTables(const std::filesystem::path& mods_root);
// Player report 144/145: Longshot serves each RSDB file from the winning mod (OutsideSizeTable's order), so a mod
// with its own copy of a pack table (an OOTRR seed whose settings change actors) hides the pack's rows and the game
// refuses every puppet. The kit's start merges the pack's rows into the winner (tools/puppet_pack/merge_tables.py
// merge_rows) and writes kRowsFile beside its romfs: "coop-rows 1", then per table "table <file in romfs/RSDB>
// <FNV-1a 64 of it> <FNV-1a 64 of the pack's copy>". True only while both files are still those bytes.
inline constexpr const char* kRowsFile = "coop-rows.txt";
bool RowsMergedByKit(const std::filesystem::path& mods_root, std::string_view mod, std::string_view table);
// fix-rando-rows-not-merged-0143 (rows 1029/1030): which of RowsMergedByKit's checks failed, "" when none did: no
// kRowsFile, one the kit did not write, no line for the table, a file gone, the table's bytes or the pack copy's
// bytes not the ones the kit merged (a new pack since: the next merge writes them again). Said in the module's line,
// so the next report tells the case.
std::string RowsNotMergedWhy(const std::filesystem::path& mods_root, std::string_view mod, std::string_view table);
// The first pack table whose winning copy (not the pack's) lacks the kit's mark: {mod, table}. Seeds count too.
// why (optional): RowsNotMergedWhy's words, or that the pack is not in this run's indexing order (`indexed`: off in the
// list, or not in it), when the game does not load the pack at all and no merge could have helped.
std::optional<std::pair<std::string, std::string>> OutsideActorRows(const std::filesystem::path& mods_root,
                                                                    const std::vector<CoopMods::Row>& rows,
                                                                    const std::vector<std::string>* indexed,
                                                                    std::string* why = nullptr);
// A refresh replaced a seed's size table (Plan::Do::refresh): the actor tables the kit merged (kept as they were in
// <folder>/_coop-rows) go back and kRowsFile goes. How many went back; -1 when one could not be copied.
int PutBackKeptRows(const std::filesystem::path& folder);
// seed-rows-fit (0.13.1, part C): whether a refresh keeps the kit's merged rows. The new table (OOTRR's) was built with this
// seed's own merged table staged (MergedSeedTables: `merged`), and OOTRR keeps every staged table's larger entry, so the
// merged rows', saved values' and archives' raised sizes are in it: their files stay (no put-back). True only when every
// table the refresh replaced (`changed`: file names in <folder>/romfs/System/Resource) was one of them.
bool RefreshKeepsMerged(const std::vector<std::filesystem::path>& merged, const std::filesystem::path& folder,
                        const std::vector<std::filesystem::path>& changed);
// Its chat line (repeats when joining).
std::string RowsLine(std::string_view mod, std::string_view table);
// Row 288: Longshot serves the menus' layout archive (romfs/UI/Layout2Archive/Common.Product.*.blarc.zs) whole from
// the winning mod (OutsideSizeTable's order). The Characters page's layouts are in the copy of the mod whose code
// makes the page: Character Select's, or the puppet pack's (co-op's own Characters tab). When another mod's copy wins
// (a seed made in the game, then the game started again without the kit's start, whose merge puts every mod's
// members into the winner: merge_tables.py merge_members) the page's layouts are not in the game, and opening the
// page makes a layout from nothing: the game crashes. Merged by the kit = the winner's
// `_coop-archives/UI/Layout2Archive/<file>.txt` stamp still names the file (KeptCopy's rule).
enum class CharactersCode { none, character_select, pack };  // whose Characters tab code the game holds
// The mod whose layout archive wins without the Characters page's layouts; none when the page's own mod wins, the
// winner was merged by the kit, no mod has the archive, or no Characters code is in the game.
std::optional<std::string> OutsideLayouts(const std::filesystem::path& mods_root,
                                          const std::vector<CoopMods::Row>& rows,
                                          const std::vector<std::string>* indexed, CharactersCode code);
// The mod (or the pack) whose layout archive should win with co-op's own - menu tabs in it: one the kit merged whose
// stamp says so (`tabs co-op`), or the pack's own when its coop_puppet.json does ("minus_tabs"). None when another mod's
// own copy wins, when the tabs are not known to be in it (the pack off or made without them, a strip edit that failed,
// an older kit), or when no Characters code is in the game. When the - menu then opens
// without those tabs, the game reads another file than this order says (Rando::StripWithoutOurs).
std::optional<std::string> LayoutsWithOurs(const std::filesystem::path& mods_root,
                                           const std::vector<CoopMods::Row>& rows,
                                           const std::vector<std::string>* indexed, CharactersCode code);
// fix-ootrr-menu-3: the mod whose Sequence/MinusMenu.module.ainb (which page the - menu opens from which) the game reads
// without a way to the Characters page (CharacterMenu.module): an OOTRR seed's own, not merged by the kit. L onto the
// page then goes to a page nothing opens and the menu takes no button any more, so the page is held. None when the way
// is in it, no mod ships the file, or no Characters code is in the game. Read from the file, not from a stamp.
std::optional<std::string> MenuWithoutPage(const std::filesystem::path& mods_root,
                                           const std::vector<CoopMods::Row>& rows,
                                           const std::vector<std::string>* indexed, CharactersCode code);
std::string MenuWithoutPageLine(std::string_view mod);
// Its chat line (at the start, and again when the page is asked for).
std::string LayoutsLine(std::string_view mod);
// This game's chat line for it (it repeats when joining), and the line the other players get (at most kTellChars).
std::string OutsideLine(std::string_view mod);
std::string OutsideTellLine(std::string_view mod);

// The Windows command line of a program and its arguments (each quoted as CommandLineToArgvW reads it back).
std::wstring CommandLine(const std::filesystem::path& program, const std::vector<std::string>& args);

// Runs a program with no window to its end, its output appended to `log_file`; its exit code, -1 when it could not
// start, kStopped when `stop` turned true (the game closes: not a failure, the seed is made again at the next start),
// kTimedOut when it ran longer than `limit` (a failure); either way it is then ended (Rando::Hooks::run).
// Windows and Linux.
inline constexpr int kStopped = -2;
inline constexpr int kTimedOut = -3;
// OOTRR's time limits (coop_mods_runtime.cpp): a generate or build, and one preset's try (#16).
inline constexpr std::chrono::minutes kRunLimit{10};
inline constexpr std::chrono::seconds kProbeLimit{90};
// What a failed run's code says: "exit N", "ran longer than 10 minutes" (kTimedOut), "did not start" (-1).
std::string ExitText(int code, std::chrono::seconds limit = kRunLimit);
// design-rando-settings-menu-0143 (F1, F3): `stdin_file`, when not empty, is opened (read only) as the child's stdin
// in place of none / /dev/null (a file, never a pipe); `env` lines ("NAME=value") are added to the CHILD's
// environment only (a copy of the game's with them in place of the same names): the game's own is never written (other
// threads read it). Callers that pass neither run as before.
int RunProgram(const std::filesystem::path& program, const std::vector<std::string>& args,
               const std::filesystem::path& log_file, std::chrono::milliseconds limit, const std::atomic<bool>* stop,
               const std::filesystem::path& stdin_file = {}, const std::vector<std::string>& env = {});
// The child's environment: `base` ("NAME=value" each) without the names `extra` sets (any case when `fold_case`,
// as Windows reads names), then `extra`. Entries without '=' past their first letter (Windows' "=C:=C:\\") are kept.
std::vector<std::string> MergeEnvironment(const std::vector<std::string>& base, const std::vector<std::string>& extra,
                                          bool fold_case);

// OOTRR's program name on this system: ootrr.exe (Windows) or ootrr.
const char* OotrrName();
// Where OOTRR is: the "ootrr" setting when set, else <game>\tools\ootrr (where the v3 kit puts it, hookshot\OOTRR.txt),
// else <squadala_home>\tools\ootrr (Longshot 4: the v4 start's place, design-v4-kit-mods P2/P3; empty on v3), else
// <mods>\oot-remake-randomizer.
// Where the game is for ootrr build (a folder or a file; design-v4-kit-mods-p2b): the "game_folder" setting when set,
// else OOT_ROMFS (a named place is that place or none: never passed over), else Longshot 4's game file (game_file: the
// .nup of Squadala's profile, profile.json "game"; empty on v3), else <game>\romfs or <game>\..\romfs (the files the
// v3 kit's build unpacked). A folder counts when it has Pack and System; a named file when it ends .nup or .nx (any
// case); game_file when it is an existing file (OOTRR checks the package itself and says "game: <why>"), or its romfs when
// it is a folder with romfs and exefs (an earlier kit's game files). OOTRR only reads.
std::optional<std::filesystem::path> FindOotrr(const std::string& setting, const std::filesystem::path& game_dir,
                                               const std::filesystem::path& mods_root,
                                               const std::filesystem::path& squadala_home = {});
std::optional<std::filesystem::path> FindGame(const std::string& setting, const std::filesystem::path& game_dir,
                                              const std::filesystem::path& game_file = {});
// The kit's last OOTRR setup result, beside the game: <game>\tools\ootrr-setup.txt (v4: <squadala_home>\tools\, "ok <release>" or
// "failed <release>: <why>", kit-paths.ps1 Install-KitOotrr / build.sh).
inline constexpr const char* kOotrrStatusFile = "ootrr-setup.txt";
// What the tab and the chat say when the kit's OOTRR is not beside the game: why the kit's last setup failed when it
// wrote that down (a player who never saw the start window's line, Velvet 2026-11-19), and what to do: close the game,
// run Update.bat (it repairs the game's co-op parts), or start the kit.
// Longshot 4 (`squadala_home` set): the status file and the words are the v4 start's (Start Squadala sets it up).
std::string OotrrMissingText(const std::filesystem::path& game_dir, const std::filesystem::path& squadala_home = {});

// What to do about a failed `ootrr build`, from its output: game files of another version than 1.1.1 (OOTRR says
// "the game folder has no ...") say so plainly; anything else is empty (the caller gives the exit code).
std::string BuildFailureHint(std::string_view ootrr_output);
// What a failed OOTRR run said, for the one logged line a problem report keeps: its first error line and its last
// line, absolute paths cut to their file names, at most 200 bytes.
std::string OotrrSaid(std::string_view ootrr_output);
// Which presets an OOTRR builds (player report #16: OOTRR 0.5.0's own full_shuffle preset exits 1, "This build cannot
// apply these settings yet"). Tried once per OOTRR (its size and write time: `key`), kept in kPresetsFile as
// "ootrr <key>" then "<preset> ok" or "<preset> bad" lines.
struct PresetCache {
    std::string key;
    std::map<std::string, bool> ok;
};
PresetCache ReadPresetCache(std::string_view text);
std::string PresetCacheText(const PresetCache& cache);
std::string OotrrKey(const std::filesystem::path& ootrr);
// The control mod's manifest offering only `presets` (default always, first).
std::string ManifestText(const std::vector<std::string>& presets);
// The last `n` non-empty lines of OOTRR's output (for longshot_log.txt when it fails), oldest first, without carriage returns.
std::vector<std::string> LastLines(std::string_view text, std::size_t n);
// The tab's line for OOTRR's own failure: `head` and where its output is, by file name (player report: a full path
// was cut off in the tab). The full path goes to the chat and the log.
std::string SeeLogLine(const std::string& head);
// A line for the co-op chat (others may see a screenshot): the user's profile folder (Users<name>, /home/<name>)
// masked as <user>, as collect-logs does, and cut to at most `max_chars` bytes (its "..." included) at a whole UTF-8
// character.
std::string ChatSafe(std::string line, std::size_t max_chars = 100);
// Whether a probe's run means OOTRR refused the preset: a real exit code above 0 with something said. A stop, a
// timeout, a program that did not start (kStopped, kTimedOut, -1) or a silent exit are not known: never cached as refused.
bool PresetRefused(int code, std::string_view output);
// At most the last `max_bytes` of a file (OOTRR's output can be long): empty when it cannot be read.
inline constexpr std::size_t kTailBytes = 64 * 1024;
std::string ReadTail(const std::filesystem::path& file, std::size_t max_bytes);
// OOTRR's own error lines (player report #16: "This build cannot apply these settings yet: ..."): the first `n` lines
// that say error, cannot, can't or failed; none: the last `n` lines.
std::vector<std::string> ErrorLines(std::string_view text, std::size_t n);
// The chat line a guest sends when it cannot build the host's seed (Hooks::tell_others): at most kTellChars bytes
// (a chat line's limit), cut at a whole UTF-8 character.
inline constexpr std::size_t kTellChars = 200;
std::string TellLine(std::string_view why);
// The guest's own loud chat line when the host's seed could not be made (#59: guests played the base game without
// knowing it): no seed, the base game, why, and what to do. For this game's chat only (`why` may name a local file).
std::string NoSeedLine(std::string_view seed, std::string_view why);

// What the tab and the chat say when the randomizer is switched (by the player, or the host's switch reaching a guest).
// A seed plays only after a restart, and only from a new save (a save from before has the items of the plain game).
std::string SwitchLine(bool on);
// The switch's note (the Mods tab's "Restart needed") when the seed it wants failed to build in this run: the reason.
std::string NoSeedNote(std::string_view why);
// The chat line once the seed is ready to play (built, or switched on): reset now, naming the menu rows that do it (the
// Mods tab's Reset game, Longshot's Gameplay Restart: both go through the kit's start file, rows 472 + 473). Said again when this game joins
// a host and every kRepeat until the restart.
std::string ReadyLine(std::string_view seed);
// The chat line when a seed in use was made again for the size tables of now (the co-op puppets'): restart.
std::string RefreshLine(std::string_view seed);
inline constexpr std::chrono::seconds kRepeat{180};

// In the game: watches the randomizer's settings and builds a seed in the background when they change.
class Rando {
public:
    struct Hooks {
        std::function<void(const std::string&)> log;
        std::filesystem::path game_dir;
        // Runs a program to its end (any thread); its output appended to `log_file`. The exit code, or -1 when it
        // could not start. Real processes in the game, fakes in the tests.
        std::function<int(const std::filesystem::path& program, const std::vector<std::string>& args,
                          const std::filesystem::path& log_file)>
            run;
        std::function<std::uint64_t()> entropy;
        // A guest whose game could not build the host's seed tells the others, so the host's chat names the player
        // and why: one chat line (any thread). False when it could not be sent (not connected): tried again at the
        // next Recheck. Empty: said only in this game.
        std::function<bool(const std::string& line)> tell_others;
        // Whether this game is in a co-op game now (kHuntAloneLine). Any thread. Empty: no.
        std::function<bool()> in_coop;
        // Row 281: whether a restart is due now to play the host's values (its seed, or its switch): the next start
        // joins the host's game again once (CoopPause::RejoinAfterRestart). Told at each check, also when it is due no
        // more. Any thread. Empty: nothing.
        std::function<void(bool due)> restart_for_host;
        // The clock for repeating the restart line (tests); empty: steady_clock.
        std::function<std::chrono::steady_clock::time_point()> now;
        // Try every preset once per OOTRR before its first build (#16): the Settings row then offers only the ones it
        // builds. (Off in tests that count OOTRR's runs.)
        bool probe_presets = true;
        // The probe's runs (a shorter time limit than a build's: ~90 s each); empty: `run`.
        std::function<int(const std::filesystem::path& program, const std::vector<std::string>& args,
                          const std::filesystem::path& log_file)>
            probe_run;
        // Row 288: whose Characters tab code this game holds (its exefs_patches.txt; coop_pause_tab.h
        // SnailCodeBuiltIn / CharselCodeBuiltIn). Asked once, at Start. Empty: none.
        std::function<CharactersCode()> characters_code;
        // The move of a built seed from its stage into the mods folder, and the copy tried when it fails (tests: a
        // move or copy that fails). Empty: fs::rename / fs::copy (recursive).
        std::function<void(const std::filesystem::path& from, const std::filesystem::path& to, std::error_code& ec)>
            rename;
        std::function<void(const std::filesystem::path& from, const std::filesystem::path& to, std::error_code& ec)>
            copy;
        // Longshot 4: Squadala home (two folders above the module home <version>\squadala), where the v4 start keeps
        // OOTRR (tools\ootrr) and its setup result. Empty: v3 (the game folder's tools\ootrr).
        std::filesystem::path squadala_home;
        // Longshot 4 only: the game file of Squadala's profile (profile.json "game", the player's .nup), which ootrr build
        // reads in place (FindGame). Empty: v3 (<game>\romfs).
        std::filesystem::path game_file;
    };
    Rando(CoopMods::Loader& loader, Hooks hooks);
    ~Rando();  // waits for a build that runs
    Rando(const Rando&) = delete;
    Rando& operator=(const Rando&) = delete;

    // Once, after the Loader started: writes the control mod when missing, switches folders, and listens.
    void Start();
    // Whether a build runs now, and the last line said (for the tab).
    bool Building() const;
    // Whether OOTRR makes a seed now (a build or refresh step of the worker; its files are not final). False while the
    // worker only switches rows.
    bool Generating() const;
    std::string Status() const;
    // Seed gate (CoopModsRuntime::AdoptSeed, row 643): the player asks for a seed again (Yes on the offer): a folder
    // whose build failed earlier in this run is built again (Check passes over last_failed_ silently otherwise), and
    // the switch lines are said again.
    void Retry();
    // How `folder` (the seed a Yes asked for) stands, from its build's own end or the plan now, never from the last
    // line said (Status: row 643 showed AdoptSeed's own "the randomizer is off" step): `building` (a build runs, or one
    // the plan wants is started now), else `why` it is not there: its last build's failure line, the game's close, or
    // what the settings plan instead. The caller looks at the rows for the folder switched on first.
    struct Outcome {
        bool building = false;
        std::string why;
    };
    Outcome For(const std::string& folder);
    // Looks at the settings again: after the host's values came or went (a host without the randomizer changes no
    // value of ours, so no setting call comes).
    void Recheck() {
        Check();  // first: drops a line no longer true (the host left, another seed)
        SayOutside();  // joined: the others hear about an outside size table too
        TellOthers();
        RepeatRestart();  // joined: a restart still due is said again, in the chat the player now looks at
    }
    // Whether the puppet pack's actors must not be made in this run: the seed it plays was built beside other size
    // tables than there are now, so the size table the game read at its start may lack the pack's entries, and making
    // a puppet then crashes the game when the map loads (lane1 2026-11-15: a tunic model's buffer too small). Set at
    // Start until the seed is checked (a refresh); cleared when its table was right after all, kept until the restart
    // when it was made again (RefreshLine) or could not be. The other players show as their fairies meanwhile.
    // Also kept for the whole run when another mod's size table wins (OutsideSizeTable).
    // Also when a pack actor table wins without the pack's rows (OutsideActorRows, RowsMissing).
    // This run plays one of our seeds whose seed file places shop items (SeedShops; set at Start).
    bool SeedHasShops() const { return seed_shops_.load(); }
    // Whether this run plays a seed (one of ours on, or a hand-put seed folder), and whether its seed file was read
    // (a hand-put folder has none). Set at Start.
    bool PlaysSeed() const;
    bool SeedRead() const;
    // The item this run's seed places at `location` (SeedPlacement of its seed file), none when not listed or unread.
    std::optional<std::string> PlacementAt(std::string_view location) const;
    // Row 331: SeedTokensOffSkulltulas of this run's seed file (false when unread).
    bool SeedTokensElsewhere() const;
    // SeedSettings of this run's seed file (empty when unread or no seed).
    std::string PlayedSettings() const;
    // SeedTradeShuffle of this run's seed file (false when unread or no seed).
    bool SeedShufflesTrade() const;
    bool HoldPack() const { return hold_pack_.load() || outside_.load() || rows_out_.load(); }
    // A mod's RSDB table wins without the pack's rows this run (OutsideActorRows): the game would refuse the puppets.
    bool RowsMissing() const { return rows_out_.load(); }
    // Row 288: another mod's layout archive wins without the Characters page's layouts this run (OutsideLayouts): the
    // page must not be opened (the pause tab keeps the game from it: coop_pause_tab.h CharactersHold). Set at Start.
    bool LayoutsMissing() const { return layouts_out_.load(); }
    // The - menu's strip opened without co-op's tabs. Where they had to be there (LayoutsWithOurs) the game reads some
    // other archive, so the Characters page's layouts are not known to be in it either: the page is held from now on
    // (opening it would lock the menu or crash). True when this call held it. Any thread.
    bool StripWithoutOurs();
    // LayoutsLine into the chat again (the page was asked for). Any thread.
    void SayLayouts();
    // fix-form-held-pack-0141 (row 576): a form swap was refused because the pack is held (HoldPack): the line that
    // says why into the chat again (RowsLine, OutsideLine, the restart still due). Nothing while the seed is only being
    // checked (no line yet: the hold ends with that check or its RefreshLine). Any thread.
    void SayHeld();
    // The host's MOD_SETTINGS value for the hand-put seed this run plays (kHandSeedKey), once its files are hashed (the
    // first call starts that, off the caller's thread); nullopt meanwhile and when none. Cheap: called every frame.
    std::optional<std::string> HandValue();
    // The chat lines since the last call (SwitchLine when the switch changed).
    std::vector<std::string> TakeLines();
    // Waits until no build runs (tests, exit).
    void Wait();

private:
    Want Wanted(bool* seed_locked) const;
    void Check();                         // settings -> Plan -> act (a setting's thread)
    std::string switch_said_;             // Switch: the last plan it acted on and said (under mutex_), said once
    void Switch(const Plan& plan);        // the list's switches for a plan that builds nothing
    void Remember(const Plan& plan);      // Switch's kHostOffFile / kHostOnFile part
    void SwitchOthersOff(const Plan& plan);   // a build / refresh plan: the other seeds off before it (row 1260)
    void SwitchOthersBack(const Plan& plan);  // ... and on again when it made no seed (fix-regress-hookshot-0144)
    void NoteMergeSeed(const Plan& plan);     // kMergeSeedFile = plan.merge_seed (removed when empty)
    void Work(Plan plan, Want want);      // the worker: builds until the settings stop changing
    void Build(const Plan& plan, const Want& want);
    void Say(std::string line, std::string_view log_detail = {});
    void TellOthers();                    // sends tell_ and outside_tell_ (Hooks::tell_others)
    void SayOutside();                    // outside_line_ into the chat again, outside_tell_ armed (mutex_ not held)
    void SayRestart(std::string line);    // a restart line for the chat, kept to repeat (mutex_ not held)
    void RestartForHost(bool due);        // Hooks::restart_for_host, false without a host's values (mutex_ free)
    void RepeatRestart();                 // restart_ into the chat now (mutex_ not held)
    std::chrono::steady_clock::time_point Now() const;
    std::string CurrentTables() const;    // TablesStamp of the other mods' size tables now
    std::string CurrentInputs() const;    // MergeInputs of the same tables (BuiltCurrent)
    // Decide's `tables`: CurrentTables, or none when `want`'s seed is the one this run plays and its size table is
    // not the one the game reads (table_loses_): nothing to refresh it for.
    std::optional<std::string> TablesFor(const Want& want) const;
    // The presets the OOTRR at `ootrr` builds, tried and kept in kPresetsFile when it is new (#16); the manifest
    // offers only those.
    std::map<std::string, bool> ProbePresets(const std::filesystem::path& ootrr, const std::filesystem::path& control);

    CoopMods::Loader& loader_;
    const Hooks hooks_;
    mutable std::mutex mutex_;
    std::thread worker_;
    bool building_ = false;    // a worker runs (mutex_)
    bool again_ = false;       // the settings changed while it ran (mutex_)
    bool generating_ = false;  // the worker is in Build (mutex_; Generating)
    std::string table_loses_;  // set at Start (mutex_): the seed this run plays when another mod's size table wins
    std::string last_failed_;  // the folder whose build failed last (mutex_)
    std::string failed_why_;   // the line its failure said (mutex_; For)
    std::string switch_failed_;  // Switch: the last plan's "not switched" line, empty when every switch took (mutex_)
    bool stopped_ = false;     // an OOTRR run was ended by the game's close: nothing more is built in this run (mutex_)
    std::string status_;
    bool on_now_ = false;      // the switch as the game started (mutex_)
    bool on_said_ = false;     // the switch as last said (mutex_)
    mutable std::mutex own_mutex_;              // own_on_ / turned_off_ (Wanted runs on the worker too)
    mutable std::optional<bool> own_on_;        // our own switch as last read (not the host's)
    mutable bool turned_off_ = false;           // the player turned it from on to off in this run
    std::vector<std::string> lines_;  // mutex_
    std::string probed_key_;               // the OOTRR the presets were tried for in this run (mutex_)
    std::map<std::string, bool> probed_;  // what that found (mutex_)
    bool log_in_chat_ = false;        // OOTRR's log path said in the chat this run (mutex_)
    std::string tell_;                // a line for the others not sent yet (mutex_): never a path
    std::string tell_seed_;           // the host's seed it is about (mutex_)
    std::atomic<bool> hold_pack_{false};  // HoldPack
    std::atomic<bool> seed_shops_{false};  // SeedHasShops
    std::atomic<bool> outside_{false};    // another mod's size table wins this run (HoldPack)
    std::string outside_mod_;         // that mod (mutex_): empty when none
    std::atomic<bool> rows_out_{false};  // a pack actor table wins without the pack's rows (RowsMissing)
    std::string rows_mod_, rows_table_;  // that mod and table (mutex_): empty when none
    std::atomic<bool> layouts_out_{false};  // a layout archive wins without the Characters page's (LayoutsMissing)
    std::string layouts_mod_;         // that mod (mutex_): empty when none
    std::string sequence_mod_;        // MenuWithoutPage at Start (mutex_): empty when none
    std::string layouts_ours_;        // LayoutsWithOurs at Start (mutex_): empty when none
    bool outside_tell_ = false;       // OutsideTellLine not sent yet (mutex_)
    std::string bad_settings_;        // the "settings" value said to be no settings string (mutex_)
    std::string restart_;             // the restart line until this game restarts (mutex_): empty when none
    std::chrono::steady_clock::time_point restart_said_{};  // when it was last put in the chat (mutex_)
    // Hand-put seeds (HandValue, Want::keep): each folder's SeedFilesHash this run ("" none), hashed one at a time on
    // hasher_ (a guest's Check runs again when it ends).
    void HashLater(const std::string& folder);  // hand_mutex_ not held
    void HashWork();                            // hasher_: hand_job_, then hand_next_
    // A guest's chat line about the host's hand-put seed (mutex_ not held); `restart_said`: Switch said one already.
    void SayHand(const Want& want, bool restart_said);
    mutable std::mutex hand_mutex_;
    std::map<std::string, std::string> hand_hash_;  // hand_mutex_
    std::string hand_job_;                          // the folder hashed now (hand_mutex_)
    std::string hand_next_;                         // the folder asked for meanwhile (hand_mutex_)
    bool hasher_running_ = false;                   // until hasher_'s last step (hand_mutex_)
    std::thread hasher_;                            // hand_mutex_
    std::atomic<bool> stop_hash_{false};
    std::string hand_playing_;  // set at Start: HandPlaying
    std::string run_seed_;      // set at Start: the seed folder this run plays (its first row), ours or hand-put
    bool plays_seed_ = false;   // set at Start (mutex_): PlaysSeed
    std::string seed_text_;     // set at Start (mutex_): the seed file of the seed this run plays, empty when unread
    std::string hand_said_;     // the host's folder the guest's chat line was said for, with its match (mutex_)
    std::string hand_tell_;     // a HandTellLine not sent yet (mutex_)
};

}  // namespace CoopRando
