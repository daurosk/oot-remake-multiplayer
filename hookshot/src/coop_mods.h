// The Mods tab's interface (docs/mods.md): the mods as rows, their switches,
// order and settings, and whether the game must be started again. The tab
// (the pause menu's second tab, right after Multiplayer) draws from these calls
// and nothing else; the plugin host and co-op's mod list use the same object.
//
// Every call may come from any thread. Nothing here touches the game: a change
// is written to <mods>\coop-mods.list and coop-mods.settings.json at once and
// shows in the game at its next start (RestartNeeded says so), except a mod's
// settings without "restart", which its code gets at once.
#pragma once

#include <cstddef>
#include <filesystem>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "coop_mod_library.h"
#include "coop_profile_mods.h"

namespace CoopModsEdits {
class Edits;
}

namespace CoopMods {

// The page's lines for the Mods page's edits on Longshot v4 (design-longshot4-p4 2.9 P-A).
inline constexpr const char* kOldWindowLine =
    "Squadala's window is older than the game: update the kit to edit mods here";
inline constexpr const char* kUnreadableLine = "The mods list cannot be read";
inline constexpr const char* kSavingLine = "Saving...";
// v4: SetOn(off) of a module-only row (Loader::ModuleOnlyLocked)
inline constexpr const char* kModuleOnlyLine = "Longshot does not list this mod: its own On setting is its switch.";

// A mod as a guest's match sees it (Loader::MatchRows): its MOD_LIST id and version, its name, on as wanted now.
struct MatchRow {
    std::string id;
    std::string name;
    std::string version;
    bool on = false;
};

// One row of the tab. The first row wins a game file two mods have.
struct Row {
    std::string name;         // the mod's name in the folder: what the calls below take
    std::string id;
    std::string title;
    std::string version;
    std::string author;
    std::string description;
    bool on = false;          // wanted
    bool on_now = false;      // the running game uses it (its files indexed, or its code loaded)
    bool has_files = false;
    bool has_code = false;
    bool can_switch = false;  // SetOn works; when not, `note` says why
    std::size_t settings = 0;
    std::string note;         // a problem or a hint in plain English; empty: none
    // what the mod is for co-op (CountsNote), for the list's help only: with no `note`; empty: nothing to say
    std::string coop_note;
};

struct SettingRow {
    Setting setting;
    std::string value;
    bool locked = false;  // in a co-op game the host's value: Set is refused for a guest
};

// A "shared" setting's value (mod.json "shared": in co-op the host's value is everyone's).
struct SharedValue {
    std::string id;  // the mod's id
    std::string key;
    std::string value;
    bool operator==(const SharedValue&) const = default;
};

struct Restart {
    bool needed = false;
    std::vector<std::string> why;  // plain English, one line each, at most 8
};

class Loader {
public:
    struct Hooks {
        // One line for the game's log (the caller adds its "coop: mods: " prefix).
        std::function<void(const std::string&)> log;
        // This process: coop-mods.applied of another process that does not run now is a file from an earlier run.
        unsigned long pid = 0;
        // Whether that process runs now: a coop-mods.starting of a game that still starts is not a crash, and a
        // coop-mods.applied of a running game sharing this mods folder (local co-op, Nucleus) is this run's (row 486).
        // Unset: no.
        std::function<bool(unsigned long)> running;
        // The game's build list, <game>/exefs_patches.txt ("" when the build wrote none), read once at Start: a mod with
        // code patches is used as the game was built for it until Start Squadala builds again (hos_coop_mods_as_built,
        // patch 0011). Unset: not known, and nothing is said about it.
        std::function<std::string()> exefs_list;
    };
    // Longshot v4 (design-longshot4-p4 2.9 P-A). `profile` (<LONGSHOT_PROFILE>) set: the list is profile.json's "mods"
    // (read only: v4's loader owns the file), a switch or a move is a request to the Squadala window (`edits`,
    // mods-host), and coop-mods.list / coop-mods.applied are neither read nor written. Empty: Longshot v3.
    // (A struct of its own, not more Hooks members: Hooks is built positionally in many places.)
    struct Profile {
        std::filesystem::path profile;
        CoopModsEdits::Edits* edits = nullptr;
        // the list the game started with (CoopProfileMods::Boot). Unset or nullopt: the list Start reads
        std::function<std::optional<CoopProfileMods::List>()> boot_list;
    };

    Loader(std::filesystem::path mods_root, Hooks hooks);
    Loader(std::filesystem::path mods_root, Hooks hooks, Profile v4);
    Loader(const Loader&) = delete;
    Loader& operator=(const Loader&) = delete;

    // Once, when the module starts: reads the folder, the list and what this run of the game indexed, and logs one
    // line per mod. From then on "now" in Row::on_now and RestartNeeded means that moment.
    void Start();
    // The folder read again (the tab does it when it opens: a mod dropped in shows without a restart of the tab).
    void Refresh();

    std::filesystem::path Root() const;
    // Whether this hookshot.exe reads the list (patch 0011): coop-mods.applied was written by this process or by
    // another game that runs now from the same mods folder. Without it the mods load in Hookshot's own order and the
    // tab cannot switch or move them; code mods and settings work all the same.
    bool ExeReadsList() const;
    // What this run's game indexed, in its order (the last one wins a file), the pack included: coop-mods.applied's
    // "on" rows. Only when ExeReadsList; else the mods it sees by name.
    std::vector<std::string> Indexed() const;

    std::vector<Row> Rows() const;
    bool SetOn(std::string_view name, bool on, std::string* problem = nullptr);
    // The module's own switch (a randomizer seed, the seed gate), not the player's: SetOn is the page's. v4: through
    // the Squadala window when it can edit, else (a game the kit starts has no window) asked at the next start
    // (CoopProfileMods::AskAtStart: the boot call makes it before the game reads the list) and sent to a window that
    // comes in this run. Either way the row shows it at once (Rows' `on`; on_now stays this run's, so "Restart
    // needed"), so a caller that plans from the rows asks once. v3: SetOn.
    bool AskOn(std::string_view name, bool on, std::string* problem = nullptr);
    // v4: a row as a switch the boot can make (CoopProfileMods::AskAtStart): its profile id, "mods/<folder>" and whether
    // it is on as saved now (not as asked). Match host records the player's own value with it before AskOn
    // (coop_match_host.h). nullopt on v3, for no such mod, a module-only row or one switched by its folder's name.
    std::optional<CoopProfileMods::Switch> SwitchOf(std::string_view name) const;
    // The rows a guest's match compares with the host's list (CoopMods::Matched), in the tab's order. One the host does
    // not list counts only when a host could list it and this game can switch it: a module-only row (Enemy forms) or a
    // folder with no game files and no code is in nobody's list, so it is no difference.
    std::vector<MatchRow> MatchRows(const std::function<bool(const std::string& id)>& host_lists) const;
    // Match host's record: `ids` (SwitchOf's) are the player's own on, switched off for `host`'s game. While one is off its
    // row's note says so. Empty ids: none.
    void SetMatchedOff(std::string host, std::vector<std::string> ids);
    // Whether one of them is off now.
    bool AnyMatchedOff() const;
    // A mod whose row is always on (the randomizer's control mod: its own On setting is the switch, row 470). Switched
    // on now when its row was off (saved), then SetOn(off) is refused and its row cannot be switched. True when its row
    // was off. No manifest field: a mod cannot pin itself.
    bool PinOn(std::string_view name);
    // Moves a row up (by < 0) or down (by > 0) that many places, as far as it goes.
    bool Move(std::string_view name, int by, std::string* problem = nullptr);

    std::vector<SettingRow> Settings(std::string_view name) const;
    bool Set(std::string_view name, std::string_view key, std::string_view value, std::string* problem = nullptr);
    // A setting's value by the mod's id (the plugin interface); empty when there is no such setting.
    std::string Value(std::string_view id, std::string_view key) const;
    // The player's own saved value of a setting by the mod's id (not the host's, not the manifest's default): nullopt
    // when none was ever saved (or the saved one is no longer valid). For a one-time move to a new default
    // (design-form-kill-gate-on-0143 phase 3: a player who had Enemy forms on keeps All open).
    std::optional<std::string> Saved(std::string_view id, std::string_view key) const;
    // Called after every Set that changed a value, on the thread that made the change, with no lock held.
    using SettingFn = std::function<void(const std::string& id, const std::string& key, const std::string& value)>;
    void OnSetting(SettingFn fn);

    // Co-op (coop_mod_share.h). This game's own values of the shared settings of the mods that are on, for the host
    // to send. Then, in a guest's game, the host's values (nullopt: none, as when hosting or alone): a shared setting
    // the host has a valid value for shows it, locked, and the mods hear each value that changes by it (OnSetting).
    std::vector<SharedValue> SharedValues() const;
    void SetHostValues(std::optional<std::vector<SharedValue>> values);
    // Whether host values are set: this game is a guest in a co-op game.
    bool HostValuesSet() const;
    // One of the host's values as it came, also for a key no manifest of this game has (the randomizer's hand_seed):
    // nullopt when not a guest or the host sent none.
    std::optional<std::string> HostValue(std::string_view id, std::string_view key) const;
    // A shared setting whose host value is never kept as this player's own (SetHostValues keeps the others'): leaving
    // the co-op game brings the player's own saved value back. For a switch the player opts in to (Enemy forms,
    // forms-default-off-0140 r2: a guest of a host with forms on must not have them on in their own games after).
    void KeepOwn(std::string_view id, std::string_view key);

    Restart RestartNeeded() const;
    // Something changed a mod's files under the running game (the randomizer made a new seed): a restart is needed
    // until the game is started again. One reason per mod, the last one given. An empty reason takes it back.
    void NoteChanged(std::string_view name, std::string reason);

    // The plugin host's part. The mods whose code is to be loaded now, first row first; then, per mod, what became of
    // it (an empty problem: loaded).
    std::vector<Mod> CodeToLoad() const;
    void NoteCode(std::string_view name, std::string problem);
    // Around each mod's library open and start: writes coop-mods.starting, then removes it. When the game dies or is
    // killed in between, the next Start skips that mod's code, switches the mod off and says so (log and tab).
    void CodeStarting(std::string_view name);
    void CodeStarted();

    // Longshot v4 (Hooks::profile set). The page thread, at each page build: the window's answers as page lines
    // ("This mod cannot be switched off", "Left as they were: ..."), and profile.json read again when an answer or a
    // mods_changed came. Empty and nothing done on v3.
    std::vector<std::string> PollEdits();
    // v4: switches to make as soon as the window can edit (its hello had caps "mods"), e.g. a pinned mod found off at
    // the start. Tick (every frame) sends them then, once.
    void SetWhenWindow(std::vector<std::pair<std::string, bool>> names_on);
    // v4: the same by profile id, with what to do once the window answered (ok: every switch made). Original game's
    // way back at a start (coop_start_merge.h): a saved mod the boot could not switch on itself. Sent as its own
    // request; `done` is called from Tick (no lock held).
    // v4: a line for the page's next build (PollEdits gives it once), e.g. the boot's "Left as they were".
    void AddPageLine(std::string line);
    void SetWhenWindowIds(std::vector<std::pair<std::string, bool>> ids_on, std::function<void(bool ok)> done);
    void Tick();
    bool V4() const { return v4_; }

    // The mods as found, for co-op's list and the tests.
    std::vector<Mod> Mods() const;
    State Current() const;

private:
    const Mod* Find(std::string_view name) const;  // locked
    bool Pinned(std::string_view name) const;      // locked
    std::string Effective(const Mod& m, const Setting& s) const;  // locked: the host's value or the player's
    bool HostSets(const Mod& m, const Setting& s) const;          // locked
    bool SaveLocked(std::string* problem);
    void Say(const std::string& line) const;
    // locked: the build's state of this mod's code (HOS_COOP_MODS_BUILT_*, hos_coop_mods_built_changed); -1 when not
    // known (no build list, an older hookshot.exe, no patch file, a mod the game does not see)
    int BuiltState(const Mod& m) const;
    // locked: -1 when the running game uses this mod as switched; else 0 or 1, what it uses instead (its code waits for a
    // game build, hos_coop_mods_as_built)
    int Held(const Mod& m) const;
    // locked: its code in the game is older than its patch files (a new release put in by hand): a build is needed
    bool CodeChanged(const Mod& m) const;

    // v4: profile.json read into state_ (order, off, default_off) and ids_; nothing written. Locked.
    void ReadProfileLocked(std::vector<std::string>* problems);
    std::string IdOf(std::string_view name) const;   // locked: the profile's id of a row (a folder with no entry:
                                                     // its mod.toml's id, else "local/<folder>": v4's id for it)
    bool CanEditLocked(std::string* why) const;      // locked: v4 edits possible now; else why not (a page line)
    // locked, v4 (design-v4-kit-mods R2): a folder Longshot makes no row for (no profile.json entry and no romfs,
    // exefs, cheats or mod.toml: the randomizer's control folder, mod.json and files only). Its own setting is its
    // switch: never off by the list's default-off rule, never a mods-host request (Longshot would answer unknown_mod).
    bool ModuleOnlyLocked(const Mod& m) const;
    bool MatchedOffLocked(const Mod& m) const;            // locked: off, and one of matched_off_
    bool ModuleOnlyIdLocked(std::string_view id) const;   // locked: the row with that IdOf is module-only
    void DropModuleOnlyLocked(State& state) const;        // locked: module-only rows taken out of state.off
    void ApplyAskedLocked();                              // locked, v4: asked_ over state_ (dropped once the list has it)
    // locked, v4: m's earlier ask is done with: out of asked_ and when_window_, and (`file`) out of the profile's
    // coop-switch.txt, so the next boot never makes an older choice. True when there was one in asked_ or when_window_.
    bool ForgetAskLocked(const Mod& m, bool file);

    const std::filesystem::path root_;
    const Hooks hooks_;
    const Profile p4_;
    const bool v4_;
    bool list_ok_ = true;                           // v4: profile.json is a list
    CoopProfileMods::List list_;                    // v4: profile.json as last read (LongshotOrder)
    std::string read_only_;                         // v4: the window said edits cannot be made now (safe start)
    std::map<std::string, std::string> ids_;        // v4: row name -> profile id
    std::vector<std::pair<std::string, bool>> when_window_;   // v4: SetWhenWindow's, by row name
    std::vector<std::pair<std::string, bool>> asked_;         // v4: AskOn's (and the boot's leftovers), by row name, until
                                                              // profile.json has them
    struct WhenIds {
        std::vector<std::pair<std::string, bool>> ids_on;
        std::function<void(bool ok)> done;
        std::uint64_t seq = 0;   // sent: its request
    };
    std::vector<WhenIds> when_ids_;                    // v4: SetWhenWindowIds's
    std::vector<std::string> page_lines_;              // v4: AddPageLine's, until PollEdits
    mutable std::mutex mutex_;
    std::vector<Mod> mods_;
    State state_;
    bool started_ = false;
    bool exe_reads_list_ = false;
    std::vector<std::string> files_now_;                 // what this run indexed, in its order
    std::optional<std::string> exefs_list_;              // Hooks::exefs_list at Start
    std::map<std::string, std::string> code_now_;        // name -> problem ("" loaded), of the code tried at the start
    std::map<std::string, std::string> restart_values_;  // "id\nkey" -> the value at the start, "restart" settings
    std::map<std::string, std::string> changed_;         // name -> reason (NoteChanged)
    std::map<std::string, std::string> skipped_;         // name -> why: its code crashed or hung the last start
    std::vector<SettingFn> on_setting_;
    std::vector<std::string> pinned_;                    // PinOn
    std::vector<std::string> keep_own_;                  // "id\nkey": KeepOwn
    std::vector<std::string> matched_off_;               // SetMatchedOff
    std::string matched_host_;
    std::optional<std::map<std::string, std::string>> host_values_;  // id + newline + key -> the host's value
};

}  // namespace CoopMods
