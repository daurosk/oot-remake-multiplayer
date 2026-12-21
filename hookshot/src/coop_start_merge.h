// SPDX-License-Identifier: GPL-3.0-or-later
// The module's part of every start on Longshot v4 (design-longshot4-p4 2.9 P-A + P-B): the bridge calls the optional
// export hos_coop_before_mods(game folder, profile folder) once from hos_coop_boot, BEFORE game_init's scan reads
// profile.json (hos_main.c:581 vs :811), so what it changes counts for this start. In order:
//   (1) the boot read of the list (CoopProfileMods::SetBoot) and Original game's boot edit (BootOriginal below);
//   (2) the kit's merge of the mods' shared tables (tools/puppet_pack/merge_tables.py --profile), stamped, at every start
//       but Original game, a confined game (HOS_SANDBOX: it may not start a process; word "confined") or
//       OOT_COOP_START_MERGE=0. (No v4 kit start runs the merge before the builder, so unlike v3 there is no kit start
//       of the same second to skip: design 2.9 P-B's OOT_COOP_KIT_START rule has nothing to act on here.)
//
// Original game on v4 (coop_original.h is the switch): the list is <profile>/profile.json, not coop-mods.list.
// - Switched ON while the module runs (the Co-op settings page): the ids that are on are saved to
//   <profile>/squadala/coop-original.txt (SavedHome; a first time only), then the Squadala window switches off every mod not ours and not
//   required (CoopModsEdits OriginalOn). From the next start the module stays off.
// - At each start with the switch ON (BootOriginal, before the scan): a code-free manual mod found on and not ours (one
//   put in meanwhile, or switched on in Longshot's Mods tab) is switched off in place; a code or downloaded mod is
//   left on and logged (the builder built this run with it; the kit's start switches those before the builder).
// - At the first start with the switch OFF again and a saved list: each saved code-free manual mod that asks no
//   network or IPC permission is switched on in place (on in this start); every other saved mod goes to the Squadala
//   window once it is up (mods_set: "Restart needed"); the saved file is removed once all are done.
// NAMED EXCEPTION (design 2.9, review-design-longshot4-p4-5 CHANGE 3): this is a game process writing profile.json,
// which v4 leaves to the builder; allowed only (a) unconfined (HOS_SANDBOX unset/0 and every open allowed), (b) at boot
// from hos_coop_before_mods, (c) "on" values of entries in the file plus one added entry per folder with none, (d)
// code-free mods asking no net/ipc permission, (e) the kit's start (Sync-KitOriginalMods) staying the main path. It
// takes v4's own edit lock (<profile>/.longshot-edit.lock, 2 s) and writes in place with a .bak first, as
// launcher-profile's write_in_place.
#ifndef COOP_START_MERGE_H
#define COOP_START_MERGE_H
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "coop_profile_mods.h"

namespace CoopModsEdits {
class Edits;
}

namespace CoopStartMerge {

inline constexpr const char* kOriginalFile = "coop-original.txt";   // in SavedHome(profile): the ids Original game saved
inline constexpr const char* kKitFile = "coop-kit.txt";             // one line: the kit's folder (the kit's start writes it)
inline constexpr const char* kOutFile = "coop-start-merge.txt";     // OutFile(): what the merge said, its last line why
inline constexpr const char* kSandboxEnv = "HOS_SANDBOX";
inline constexpr const char* kEditLock = ".longshot-edit.lock";     // launcher-profile edit.rs EDIT_LOCK
inline constexpr unsigned kLockWaitMs = 2000;                       // edit.rs WAIT

// The module's home (design-longshot4-install section 3): <version>/squadala for a game in <version>/builds/<name>/,
// else the game folder itself (a developer's game, v3).
std::filesystem::path Home(const std::filesystem::path& game);

// Squadala's own folder on Longshot 4 (the v4 start's tools/, e.g. tools/ootrr), two above the module home
// <version>/squadala: from api.game_dir, which is that module home itself (patch-v4 0027), or a game folder
// <version>/builds/<name>. Empty: no v4 layout (v3, a developer's game). fix-rc-mods-tab-0141: Home(game_dir) alone
// gave the module home back unchanged, read as "v3", so the randomizer looked for OOTRR in <version>/squadala/tools.
std::filesystem::path SquadalaHome(const std::filesystem::path& game);

// The merge's Python (fix-linux-merge-python-zstd-0151, row 1924): merge_tables.py needs the zstandard package (zs.py),
// so the first of the kit's candidates (HOS_COOP_MODS_KIT_PYTHON_HOME, _PYTHON, _SYSTEM, in that order, only those that
// exist) whose probe says it has it, not merely the first that exists: a Linux kit without the 0.13 builder Python fell
// to /usr/bin/python3 (SteamOS and most distros: no zstandard) and the merge failed at every start. probe(python):
// 1 it ran and imports zstandard, 0 it ran without (or timed out), -1 it could not be started.
// python: the one to run; empty with no_zstd when every one that ran lacks it (no merge then); when none could be
// started at all, the first (its start fails and is said, as before).
struct PythonPick {
    std::filesystem::path python;
    bool no_zstd = false;
};
template <class Probe>
PythonPick PickPython(const std::vector<std::filesystem::path>& existing, Probe&& probe) {
    PythonPick pick;
    bool ran = false;
    for (const std::filesystem::path& p : existing) {
        const int has = probe(p);
        if (has > 0) {
            pick.python = p;
            return pick;
        }
        ran = ran || has == 0;
    }
    if (ran) {
        pick.no_zstd = true;
    } else if (!existing.empty()) {
        pick.python = existing.front();
    }
    return pick;
}

// Where Original game keeps a profile's saved list (kOriginalFile): <profile>/squadala, for the main profile and a local
// co-op player's profileB-D alike (each its own list; the kit's Sync-KitV4OriginalGame uses the same folder).
std::filesystem::path SavedHome(const std::filesystem::path& profile);

// The start merge's out file (kOutFile): the profile's own, SavedHome(profile)/kOutFile, so the games of one install
// (v4 local co-op: profileB-D, one Home) never share it: Spawn holds it, unshared for writing, for the whole merge.
// Home(game)/kOutFile only without a profile (then no merge is started, only "no profile" is written).
std::filesystem::path OutFile(const std::filesystem::path& home, const std::filesystem::path& profile);

// coop-original.txt: one id per line (UTF-8, '\n'). Read: none when the file is missing.
std::vector<std::string> ParseSaved(std::string_view text);
std::string SavedText(const std::vector<std::string>& ids);

// Our packs' ids in the list (hos_coop_mods_own on the entry's name), local/coop-puppet always among them.
std::vector<std::string> OwnIds(const CoopProfileMods::List& list);
bool IsOwn(const CoopProfileMods::Entry& e);
// An entry Original game leaves as it is: ours, or one of Longshot's system mods (v4 loader/mod.rs: an id starting with
// "system/" is a system mod, required mods among them), as the window's originalOn skips system and required rows.
bool KeptByOriginal(const CoopProfileMods::Entry& e);

// Whether a mod.toml's text asks a network or IPC permission (`net:*`, `net:<origin>`, `net.lan`, `ipc` in its
// `permissions` or `optionalPermissions`, docs/modding/permissions.md). A value it cannot make out counts as asking.
bool AsksNetOrIpc(std::string_view mod_toml);
// The same for a mod's folder: no mod.toml = asks nothing; one that cannot be read = asks (the safe side).
bool FolderAsksNetOrIpc(const std::filesystem::path& folder);

// The file system calls of the boot edit, replaceable in tests.
enum class Lock { kOk, kBusy, kDenied };          // kDenied: any error but busy (a confined game's access denied)
enum class Write { kOk, kDenied, kFailed };       // kDenied: nothing changed (the .bak not written); kFailed: .bak kept
class Io {
public:
    virtual ~Io() = default;
    virtual Lock TakeLock(const std::filesystem::path& profile, std::string* error) = 0;   // held until ReleaseLock
    virtual void ReleaseLock() = 0;
    virtual Write WriteInPlace(const std::filesystem::path& file, const std::string& text, std::string* error) = 0;
};
std::unique_ptr<Io> RealIo();   // (coop_start_merge_os.cpp)

struct Boot {
    std::vector<std::string> log;                       // lines for the game log, "coop: ..."
    std::vector<std::string> when_window;               // ids to switch on once the window can edit (Loader)
    std::vector<std::string> left_out;                  // saved ids no longer installed (the page's "Left as they were")
    bool remove_saved_on_ok = false;                    // when_window answered ok: remove coop-original.txt
};

// Original game's boot edit (see the head). original_on: coop-options.ini's switch; confined: HOS_SANDBOX set to
// anything but empty/0. Reads <profile>/profile.json and the saved list in its home argument (SavedHome(profile)); writes them only as said above.
Boot BootOriginal(const std::filesystem::path& profile, const std::filesystem::path& home, bool original_on,
                  bool confined, Io& io);

// The module's own switches saved last run (CoopProfileMods::kSwitchFile, Loader::AskOn: no Squadala window could make
// them; a game the kit starts has none), made in profile.json at boot under the NAMED EXCEPTION's rules above: the
// "on" value of an entry, or one entry added for a folder with none; code-free mods only, and asking no net/ipc
// permission to be switched on. One that may not be made here (or a confined game, a busy lock, a write that failed)
// stays in the file for the Loader (sent to a window that comes) and the next start. The file is removed once every
// switch in it is as asked. Returns the log lines.
std::vector<std::string> BootSwitches(const std::filesystem::path& profile, bool confined, Io& io);

// The Co-op settings page turned Original game ON while the module runs (v4): the on ids saved to the home's file (a
// first time only: a second ON keeps the player's own list), then the window asked to switch the rest off. false and
// `why`: the file could not be written (nothing is asked then).
bool SwitchOn(const std::filesystem::path& profile, const std::filesystem::path& home, CoopModsEdits::Edits& edits,
              std::string* why);

// The kit for the merge (fix-519 3.3 (a)): <home>/coop-kit.txt, <game>/coop-kit.txt, then folders above the game; only a
// folder holding tools/puppet_pack/merge_tables.py counts. (coop_start_merge_module.cpp)
std::optional<std::filesystem::path> FindKit(const std::filesystem::path& game, const std::filesystem::path& home);
// The boot call's log lines (the host's log is not up then): hos_coop_start writes them. (coop_start_merge_module.cpp)
std::vector<std::string> TakeBootLog();

// hos_coop_before_mods itself (the bridge's optional export, coop_start_merge_module.cpp) is declared extern "C" there:
//   void hos_coop_before_mods(const char* game_dir_utf8, const char* profile_dir_utf8);

// The pending boot outcome for the Loader (the Loader is made after the boot call): taken once.
void SetPending(Boot boot, std::filesystem::path saved_file);
bool TakePending(Boot* boot, std::filesystem::path* saved_file);

}  // namespace CoopStartMerge
#endif
