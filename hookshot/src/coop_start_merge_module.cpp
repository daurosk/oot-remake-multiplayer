// SPDX-License-Identifier: GPL-3.0-or-later
// hos_coop_before_mods (coop_start_merge.h): the bridge's one optional call before the game reads its mods list
// (patches-v4 0026, host/coop_bridge.c hos_coop_boot). The module's runtime is not up yet (no host API: its log lines
// are kept and written by hos_coop_start, TakeBootLog), so this uses only the folders it is given and files.
#include <chrono>
#include <cstdlib>
#include <fstream>
#include <mutex>
#include <sstream>
#include <string>
#include <system_error>
#include <vector>

#include "coop/protocol/ini_text.hpp"
#include "coop_match_host.h"
#include "coop_original.h"
#include "coop_profile_mods.h"
#include "coop_start_merge.h"
#include "coop_start_merge_os.h"
#include "coop_child_env.h"
#include "hos_coop_mods.h"

#if defined(_WIN32)   // (coop_hookshot.h's COOP_HOOKSHOT_EXPORT; that header is not needed here)
#define COOP_START_MERGE_EXPORT __declspec(dllexport)
#else
#define COOP_START_MERGE_EXPORT __attribute__((visibility("default")))
#endif

namespace fs = std::filesystem;

namespace CoopStartMerge {
namespace {

std::mutex g_log_mutex;
std::vector<std::string> g_log;
constexpr unsigned long kProbeMs = 30000;   // a Python's zstandard probe (PickPython): ~0.1 s; a stuck one is not used

void Say(std::string line) {
    const std::lock_guard lock(g_log_mutex);
    g_log.push_back(std::move(line));
}

std::string Env(const char* name) {
    const char* v = std::getenv(name);
    return v != nullptr ? v : "";
}

fs::path PathOf(const std::string& s) {
    return fs::path(std::u8string(s.begin(), s.end()));
}

std::string Utf8(const fs::path& p) {
    const std::u8string u = p.u8string();
    return std::string(u.begin(), u.end());
}

std::string FirstLine(const fs::path& p) {
    std::ifstream in(p, std::ios::binary);
    std::string line;
    std::getline(in, line);
    if (line.size() >= 3 && line.compare(0, 3, "\xEF\xBB\xBF") == 0) line.erase(0, 3);
    while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
    return line;
}

bool Exists(const fs::path& p) {
    std::error_code ec;
    return fs::exists(p, ec);
}

fs::path KitFile(const fs::path& kit, int which) {
    char out[4096];
    const std::string k = Utf8(kit);
    return hos_coop_mods_kit_file(k.c_str(), which, out, sizeof out) ? PathOf(out) : fs::path();
}

}  // namespace

// The kit (fix-519 3.3 (a)): <home>/coop-kit.txt, then <game>/coop-kit.txt, then HOS_COOP_MODS_KIT_UP folders up. A
// path from a file is only a place to look: the tool's and Python's names under it are fixed (hos_coop_mods_kit_file).
std::optional<fs::path> FindKit(const fs::path& game, const fs::path& home) {
    std::vector<fs::path> tries;
    for (const fs::path& f : {home / kKitFile, game / kKitFile}) {
        if (const std::string line = FirstLine(f); !line.empty()) tries.push_back(PathOf(line));
    }
    fs::path d = game;
    for (int up = 0; up <= HOS_COOP_MODS_KIT_UP && !d.empty(); ++up) {
        tries.push_back(d);
        if (d.parent_path() == d) break;
        d = d.parent_path();
    }
    for (const fs::path& t : tries) {
        const fs::path tool = KitFile(t, HOS_COOP_MODS_KIT_TOOL);
        if (!tool.empty() && Exists(tool)) return t;
    }
    return std::nullopt;
}

std::vector<std::string> TakeBootLog() {
    const std::lock_guard lock(g_log_mutex);
    std::vector<std::string> out = std::move(g_log);
    g_log.clear();
    return out;
}

}  // namespace CoopStartMerge

namespace {

using namespace CoopStartMerge;

// The merge's last line in the out file: the word the held page reads (fix-519 3.3 (b)).
void LastWord(const fs::path& out, const std::string& word) {
    std::ofstream f(out, std::ios::binary | std::ios::app);
    f << word << "\n";
}

void BeforeMods(const fs::path& game, const fs::path& profile_given) {
    const fs::path home = Home(game);
    std::error_code ec;
    fs::create_directories(home, ec);
    fs::path profile = profile_given;
    if (profile.empty()) profile = PathOf(Env(CoopProfileMods::kProfileEnv));
    // (the profile's own: two games of one install starting together never open the same out file)
    const fs::path out = OutFile(home, profile);
    fs::create_directories(out.parent_path(), ec);
    if (profile.empty()) {
        std::ofstream(out, std::ios::binary | std::ios::trunc) << "no profile\n";
        Say("coop: start: no profile (LONGSHOT_PROFILE unset): no boot read, Original game fix-up or merge");
        return;
    }
    const std::optional<fs::path> kit = FindKit(game, home);
    // Original game's switch: coop-options.ini as the kit has it (OOT_COOP_KIT, the kit found, beside the game, home).
    std::string options;
    {
        std::vector<fs::path> tries;
        if (const std::string e = Env("OOT_COOP_KIT"); !e.empty()) tries.push_back(PathOf(e) / "coop-options.ini");
        if (kit) tries.push_back(*kit / "coop-options.ini");
        tries.push_back(game / "coop-options.ini");
        tries.push_back(home / "coop-options.ini");
        for (const fs::path& t : tries) {
            if (!Exists(t)) continue;
            std::ifstream in(t, std::ios::binary);
            std::ostringstream s;
            s << in.rdbuf();
            options = coop::protocol::ini_text(s.str());   // (fix-coop-ini-bom-0152)
            break;
        }
    }
    const bool original = CoopOriginal::OnIn(options);
    const std::string sandbox = Env(kSandboxEnv);
    const bool confined = !sandbox.empty() && sandbox != "0";
    {
        auto io = RealIo();
        Boot boot = BootOriginal(profile, SavedHome(profile), original, confined, *io);
        for (auto& l : boot.log) Say(std::move(l));
        boot.log.clear();
        if (!original && (!boot.when_window.empty() || !boot.left_out.empty())) {
            SetPending(std::move(boot), SavedHome(profile) / kOriginalFile);
        }
        // The module's own switches of last run (a randomizer seed on or off) that no window could make: now, before
        // the game reads the list. (Original game on: kept for the first start with it off.)
        if (!original) {
            // Match host (design-mods-match-host-0144): a start that joins no game by itself gets the player's own
            // switches back (asked into coop-switch.txt, made just below). coop.ini as the bridge picks it: the
            // profile's own first, else the module home's (CoopPauseFiles::CoopIni).
            std::string coop_ini;
            for (const fs::path& t : {SavedHome(profile) / "coop.ini", home / "coop.ini"}) {
                if (!Exists(t)) continue;
                std::ifstream in(t, std::ios::binary);
                std::ostringstream s;
                s << in.rdbuf();
                coop_ini = coop::protocol::ini_text(s.str());   // (fix-coop-ini-bom-0152)
                break;
            }
            for (auto& l : CoopMatchHost::BootRestore(profile, SavedHome(profile), coop_ini, options)) Say(std::move(l));
            for (auto& l : BootSwitches(profile, confined, *io)) Say(std::move(l));
        }
    }
    // (1) the boot read: the list this run uses (after the edit above, before the game reads it)
    CoopProfileMods::SetBoot(CoopProfileMods::Read(profile));
    // (2) the merge
    if (original) return;   // (Original game: no merge, as the kit's start)
    const std::string sw = Env(HOS_COOP_MODS_START_MERGE_ENV);
    if (!sw.empty() && !hos_coop_mods_env_on(sw.c_str())) return;
    if (confined) {   // (design 2.9 related case (d): a confined game may not start a process; say so, start none)
        std::ofstream(out, std::ios::binary | std::ios::trunc) << "confined\n";
        Say("coop: merge: not run, the game is confined");
        return;
    }
    if (!kit) {
        std::ofstream(out, std::ios::binary | std::ios::trunc) << "no kit\n";
        Say("coop: merge: no co-op kit found (" + Utf8(home / kKitFile) + ", " + Utf8(game / kKitFile) +
            ", folders above the game): the mods' shared files are not merged again; the game starts with them as they are");
        return;
    }
    const fs::path tool = KitFile(*kit, HOS_COOP_MODS_KIT_TOOL);
    // Python, first found: Squadala home's (Longshot 4: the v4 start keeps the pinned one there, design-v4-kit-mods P2;
    // only for a module home that is not the game folder itself), then the kit's own, then the system's (Linux).
    // (fix-linux-merge-python-zstd-0151: the first that has the zstandard package the tool needs, PickPython; each one
    // probed by one '-I -c "import zstandard"', as the kit's squadala_py_zstd and puppet-pack.ps1 check it)
    std::vector<fs::path> pythons, existing;
    if (home != game) pythons.push_back(KitFile(home, HOS_COOP_MODS_KIT_PYTHON_HOME));
    pythons.push_back(KitFile(*kit, HOS_COOP_MODS_KIT_PYTHON));
    pythons.push_back(KitFile(*kit, HOS_COOP_MODS_KIT_PYTHON_SYSTEM));
    for (const fs::path& p : pythons) {
        if (!p.empty() && Exists(p)) existing.push_back(p);
    }
    std::string lacking;   // (the ones that ran without it, for the line below)
    const PythonPick pick = PickPython(existing, [&](const fs::path& p) {
        unsigned long c = 1;
        const int r = Spawn(Utf8(p), {"-I", "-c", "import zstandard"}, out, kProbeMs, &c);
        if (r == 0) return -1;
#ifndef _WIN32
        if (r == 1 && c == 127) return -1;   // (execv failed in the child: not a program)
#endif
        if (r == 1 && c == 0) return 1;
        lacking += (lacking.empty() ? "" : ", ") + Utf8(p);
        return 0;
    });
    const fs::path python = pick.python;
    if (pick.no_zstd) {
        std::ofstream(out, std::ios::binary | std::ios::trunc) << "no zstandard\n";
        Say("coop: merge: not run: no Python here has the zstandard package the merge needs (" + lacking +
            "): the mods' shared files are not merged again (with a mod that has its own size table the other players "
            "can't be shown). Start the game once through the kit's start (it gets Longshot's builder Python, which has "
            "it), or install it for that Python (your distro's python3-zstandard package)");
        return;
    }
    if (python.empty()) {
        std::ofstream(out, std::ios::binary | std::ios::trunc) << "no python\n";
        Say("coop: merge: the kit has no Python for " + Utf8(tool) + ": the mods' shared files are not merged again");
        return;
    }
    // (HOS_COOP_MODS_START_MERGE_MS, fix-rc-menu-tabs-0141: 180 s cut the owner's first 0.14.1 starts (the whole merge
    // again, ~115 s for one game, his two games at once about twice that); a cut merge left the menus unmerged: the
    // pack's MenuOverlay_00 without Character Select's header (no Map tab) and no Common stamp (the Characters page
    // held). 600 s now; only a first start after an update takes long, later starts find their stamps.)
    // (-u: unbuffered, so a merge cut at its time limit still left its lines in the out file for the log; fix-rc-menu-tabs-0141:
    // the owner's cut merges left it empty)
    std::vector<std::string> args{"-I", "-B", "-u", Utf8(tool), "--in-game", "--profile", Utf8(profile)};
    for (const fs::path& r : {game, game.parent_path()}) {   // (the game's files, as the kit's start finds them)
        if (Exists(r / "romfs" / "Pack")) {
            args.push_back("--romfs");
            args.push_back(Utf8(r / "romfs"));
            break;
        }
    }
    Say("coop: merge: merging the mods' shared files as the kit's start does (" + Utf8(tool) + ", at most " +
        std::to_string(HOS_COOP_MODS_START_MERGE_MS / 1000) + " s)");
    const auto t0 = std::chrono::steady_clock::now();
    unsigned long code = 1;
    const int ran = Spawn(Utf8(python), args, out, HOS_COOP_MODS_START_MERGE_MS, &code);
    const auto ms = static_cast<unsigned long>(
        std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count());
    if (ran != 0) {
        std::ifstream in(out, std::ios::binary);
        std::string line;
        // (200: one pass says 30 to 60 lines and merge_tables.py merges up to MERGE_PASSES times when the mods change
        // under it; at 60 its last lines, what the player has to do, were cut. fix-merge-seed-gone-0152)
        for (int n = 0; n < 200 && std::getline(in, line); ++n) {
            if (!line.empty() && line.back() == '\r') line.pop_back();
            // (a loader notice of the Python's own start, e.g. Steam's 32-bit overlay in LD_PRELOAD, is said as a note,
            // never as the merge's ERROR: coop_child_env.h LoaderNote, fix-linux-child-env-steam-0152)
            if (!line.empty()) Say("coop: merge: " + CoopChildEnv::LoaderNote(line));
        }
    }
    if (ran == 1) {
        LastWord(out, "ended " + std::to_string(code));
        // (fix-local-coop-profile-files-0141: "failed"/"timed out", words the problem report keeps: a merge that did not
        // finish leaves no heart list and no LiftableRef in a mod's Player_Child, and only its lines say why)
        Say("coop: merge: ended with " + std::to_string(code) + " after " + std::to_string(ms) + " ms" +
            (code ? " (failed: it said why above)" : ""));
    } else if (ran < 0) {
        LastWord(out, "cut after " + std::to_string(ms) + " ms");
        Say("coop: merge: did not end in " + std::to_string(ms) + " ms (timed out) and was stopped; the game starts with the mods as they are");
    } else {
        std::ofstream(out, std::ios::binary | std::ios::trunc) << "no python\n";
        Say("coop: merge: could not be started (" + Utf8(python) + "); the game starts with the mods as they are");
    }
}

}  // namespace

extern "C" COOP_START_MERGE_EXPORT void hos_coop_before_mods(const char* game_dir, const char* profile_dir) {
    try {
        if (game_dir == nullptr || *game_dir == '\0') return;
        BeforeMods(PathOf(game_dir), profile_dir != nullptr ? PathOf(profile_dir) : fs::path());
    } catch (...) {
        Say("coop: start: the boot call stopped on an error; the game starts as it is");
    }
}
