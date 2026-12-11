// SPDX-License-Identifier: GPL-3.0-or-later
// Original game's boot edit and the start's pending outcome (coop_start_merge.h). OS calls: coop_start_merge_os.cpp.
#include "coop_start_merge.h"

#include <algorithm>
#include <fstream>
#include <mutex>
#include <sstream>
#include <system_error>
#include <utility>

#include "coop_mod_library.h"
#include "coop_mods_edits.h"
#include "hos_coop_mods.h"

namespace CoopStartMerge {

namespace fs = std::filesystem;

namespace {

bool ReadAll(const fs::path& p, std::string& out) {
    std::ifstream in(p, std::ios::binary);
    if (!in) return false;
    std::ostringstream s;
    s << in.rdbuf();
    if (in.bad()) return false;
    out = s.str();
    return true;
}

fs::path FromUtf8(const std::string& s) {
    return fs::path(std::u8string(s.begin(), s.end()));
}

std::string Utf8(const fs::path& p) {
    const std::u8string u = p.u8string();
    return std::string(u.begin(), u.end());
}

std::string Join(const std::vector<std::string>& ids) {
    std::string s;
    for (const auto& id : ids) s += (s.empty() ? "" : ", ") + id;
    return s;
}

const CoopProfileMods::Entry* Find(const CoopProfileMods::List& list, std::string_view id) {
    for (const auto& e : list.entries) {
        if (e.id == id) return &e;   // (an id twice: its first entry counts, list.rs)
    }
    return nullptr;
}

// A manual mod's folder under <profile>/mods, empty for a store mod (no "path": "mods/<folder>").
fs::path FolderOf(const fs::path& profile, const CoopProfileMods::Entry& e) {
    const std::string folder = CoopProfileMods::Folder(e);
    return folder.empty() ? fs::path() : profile / "mods" / FromUtf8(folder);
}

// Code-free (no file mods-stamp counts, review G7 CHANGES 3) and, when it is to be switched ON, asking no net/ipc
// permission (the builder's copy follows only its own set_mods, review-design-longshot4-p4-5 CHANGE 2).
bool BootMay(const fs::path& folder, bool on) {
    if (folder.empty()) return false;   // a store mod
    std::error_code ec;
    if (!fs::is_directory(folder, ec)) return false;
    if (CoopProfileMods::HasCode(folder)) return false;
    return !on || !FolderAsksNetOrIpc(folder);
}

constexpr const char* kConfinedLine =
    "coop: confined game: profile.json is the builder's to write; saved mods go through Longshot (Restart needed)";
constexpr const char* kBusyLine =
    "coop: original game: another change to the profile is going on (its edit lock is held): the mods list is left as "
    "it is; the next start tries again";

std::string LeftOnLine(const std::string& id) {
    return "coop: original game: " + id +
           " is on and has code (or is a downloaded mod): left on; switch it off in Longshot's Mods tab";
}

std::mutex g_pending_mutex;
bool g_pending = false;
Boot g_pending_boot;
fs::path g_pending_saved;

}  // namespace

fs::path Home(const fs::path& game) {
    fs::path g = game;
    if (!g.has_filename()) g = g.parent_path();   // (a last separator)
    const fs::path builds = g.parent_path();
    if (!g.filename().empty() && builds.filename() == "builds" && !builds.parent_path().empty()) {
        return builds.parent_path() / "squadala";
    }
    return g;
}

fs::path SquadalaHome(const fs::path& game) {
    fs::path g = game;
    if (!g.has_filename()) g = g.parent_path();   // (a last separator)
    // (the module home itself, api.game_dir since patch-v4 0027, or a game folder <version>/builds/<name> before it)
    const fs::path home = Home(g);
    if (home.filename() != "squadala") return {};
    const fs::path version = home.parent_path();
    if (version.empty() || version.parent_path().empty() || version.parent_path() == version) return {};
    return version.parent_path();
}

std::vector<std::string> ParseSaved(std::string_view text) {
    std::vector<std::string> ids;
    std::size_t i = 0;
    while (i < text.size()) {
        std::size_t end = text.find('\n', i);
        if (end == std::string_view::npos) end = text.size();
        std::string_view line = text.substr(i, end - i);
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ' || line.back() == '\t')) line.remove_suffix(1);
        while (!line.empty() && (line.front() == ' ' || line.front() == '\t')) line.remove_prefix(1);
        if (!line.empty() && line.front() != '#' &&
            std::find(ids.begin(), ids.end(), line) == ids.end()) {
            ids.emplace_back(line);
        }
        i = end + 1;
    }
    return ids;
}

std::string SavedText(const std::vector<std::string>& ids) {
    std::string s = "# Original game: the mods that were on when it was switched on (Squadala puts them back)\n";
    for (const auto& id : ids) s += id + "\n";
    return s;
}

bool IsOwn(const CoopProfileMods::Entry& e) {
    return e.id == "local/coop-puppet" || hos_coop_mods_own(CoopProfileMods::NameOf(e).c_str()) != 0;
}

fs::path SavedHome(const fs::path& profile) {
    return profile / "squadala";
}

fs::path OutFile(const fs::path& home, const fs::path& profile) {
    return (profile.empty() ? home : SavedHome(profile)) / kOutFile;
}

bool KeptByOriginal(const CoopProfileMods::Entry& e) {
    return IsOwn(e) || e.id.rfind("system/", 0) == 0;
}

std::vector<std::string> OwnIds(const CoopProfileMods::List& list) {
    std::vector<std::string> own{"local/coop-puppet"};
    for (const auto& e : list.entries) {
        if (IsOwn(e) && std::find(own.begin(), own.end(), e.id) == own.end()) own.push_back(e.id);
    }
    return own;
}

bool AsksNetOrIpc(std::string_view t) {
    // Every `permissions = [...]` / `optionalPermissions = [...]` (bare or quoted key, any table): their strings.
    const auto asks = [](std::string_view v) {
        return v == "ipc" || v == "net.lan" || v.substr(0, 4) == "net:";
    };
    for (const std::string_view key : {std::string_view("permissions"), std::string_view("optionalPermissions")}) {
        std::size_t at = 0;
        while ((at = t.find(key, at)) != std::string_view::npos) {
            const std::size_t start = at;
            at += key.size();
            // the key starts a line (after blanks, maybe a quote) and is followed by '=' (after blanks, maybe a quote)
            std::size_t b = start;
            if (b > 0 && (t[b - 1] == '"' || t[b - 1] == '\'')) --b;
            while (b > 0 && (t[b - 1] == ' ' || t[b - 1] == '\t')) --b;
            if (b > 0 && t[b - 1] != '\n') continue;
            std::size_t i = at;
            if (i < t.size() && (t[i] == '"' || t[i] == '\'')) ++i;
            while (i < t.size() && (t[i] == ' ' || t[i] == '\t')) ++i;
            if (i >= t.size() || t[i] != '=') continue;
            ++i;
            while (i < t.size() && (t[i] == ' ' || t[i] == '\t')) ++i;
            if (i >= t.size() || t[i] != '[') return true;   // (not an array: cannot be made out)
            ++i;
            bool closed = false;
            while (i < t.size()) {
                const char c = t[i];
                if (c == ']') {
                    closed = true;
                    break;
                }
                if (c == '#') {   // a comment to the line's end
                    while (i < t.size() && t[i] != '\n') ++i;
                    continue;
                }
                if (c == '"' || c == '\'') {
                    const std::size_t end = t.find(c, i + 1);
                    if (end == std::string_view::npos) return true;
                    if (asks(t.substr(i + 1, end - i - 1))) return true;
                    i = end + 1;
                    continue;
                }
                if (c != ' ' && c != '\t' && c != '\r' && c != '\n' && c != ',') return true;   // (an odd value)
                ++i;
            }
            if (!closed) return true;
        }
    }
    return false;
}

// Longshot 4's id for a mods/ folder (loader/mod.rs find_mods): its mod.toml's id when it has a usable one (OOTRR
// >= 0.9.1's seeds: "local/randomizer-<seed in lower case>"; that row starts off), else local/<folder>. The same rule
// as the module's CoopMods::Loader::IdOf and the kit's Get-KitModId (TomlIdOk).
// (empty: none, the row is local/<folder>)
std::string TomlId(const fs::path& folder) {
    std::string text;
    std::error_code ec;
    if (fs::is_regular_file(folder / CoopMods::kTomlManifestFile, ec) &&
        ReadAll(folder / CoopMods::kTomlManifestFile, text) && text.size() <= CoopMods::kMaxManifestBytes) {
        CoopMods::TomlManifest m = CoopMods::ReadTomlManifest(text);
        if (CoopMods::TomlIdOk(m.id)) return std::move(m.id);
    }
    return {};
}

bool FolderAsksNetOrIpc(const fs::path& folder) {
    const fs::path toml = folder / "mod.toml";
    std::error_code ec;
    if (!fs::exists(toml, ec)) return ec ? true : false;
    std::string text;
    if (!ReadAll(toml, text)) return true;
    return AsksNetOrIpc(text);
}

Boot BootOriginal(const fs::path& profile, const fs::path& home, bool original_on, bool confined, Io& io) {
    Boot out;
    const fs::path list_file = profile / CoopProfileMods::kFile;
    const fs::path saved_file = home / kOriginalFile;
    std::vector<std::string> saved;
    if (!original_on) {
        std::string text;
        if (!ReadAll(saved_file, text)) return out;   // (no saved list: nothing to put back)
        saved = ParseSaved(text);
        if (saved.empty()) {
            std::error_code ec;
            fs::remove(saved_file, ec);
            return out;
        }
    }
    // The confined way (writes nothing): OFF sends every saved mod through the window; ON only logs.
    const auto confined_way = [&](const CoopProfileMods::List& list) {
        if (original_on) {
            for (const auto& e : list.entries) {
                if (e.on && !KeptByOriginal(e)) out.log.push_back(LeftOnLine(e.id));
            }
            return;
        }
        out.log.emplace_back(kConfinedLine);
        out.when_window.clear();
        out.left_out.clear();
        for (const auto& id : saved) {
            (Find(list, id) ? out.when_window : out.left_out).push_back(id);
        }
        out.remove_saved_on_ok = true;
        if (out.when_window.empty()) {
            std::error_code ec;
            fs::remove(saved_file, ec);
        }
    };
    if (confined) {
        confined_way(CoopProfileMods::Read(profile));
    } else {
        std::string error;
        const Lock lock = io.TakeLock(profile, &error);
        if (lock == Lock::kBusy) {
            out.log.emplace_back(kBusyLine);
            return out;
        }
        if (lock == Lock::kDenied) {
            out.log.push_back("coop: original game: the profile's edit lock cannot be made (" + error + ")");
            confined_way(CoopProfileMods::Read(profile));
        } else {
            std::string text;
            const bool had = ReadAll(list_file, text);
            const CoopProfileMods::List list = had ? CoopProfileMods::Parse(text) : CoopProfileMods::List{true, false, {}, {}};
            std::string next = text;
            if (!list.ok) {
                out.log.push_back("coop: original game: profile.json is not a mods list (" + list.why +
                                  "): left as it is");
                io.ReleaseLock();
                return out;
            }
            if (original_on) {
                for (const auto& e : list.entries) {
                    if (!e.on || KeptByOriginal(e)) continue;
                    if (BootMay(FolderOf(profile, e), false)) {
                        if (auto t = CoopProfileMods::SetOnText(next, e.id, false)) next = std::move(*t);
                    } else {
                        out.log.push_back(LeftOnLine(e.id));
                    }
                }
                if (!list.recorded) {   // (v4 adds a folder with no entry as on, loader/mod.rs:1840; a mod.toml one off)
                    std::error_code ec;
                    for (fs::directory_iterator it(profile / "mods", ec), end; !ec && it != end; it.increment(ec)) {
                        if (!it->is_directory(ec)) continue;
                        const std::string folder = Utf8(it->path().filename());
                        if (folder.empty() || folder[0] == '.' || hos_coop_mods_own(folder.c_str())) continue;
                        const std::string toml = TomlId(it->path());
                        CoopProfileMods::Entry e{toml.empty() ? "local/" + folder : toml, "mods/" + folder, false};
                        bool named = false;
                        for (const auto& x : list.entries) {
                            named = named || x.id == e.id;   // (by id only, as Longshot: mod.rs:1849; coop_mods.cpp FolderRows)
                        }
                        if (named) continue;
                        if (BootMay(it->path(), false)) {
                            if (auto t = CoopProfileMods::AddEntryText(next, e)) next = std::move(*t);
                        } else if (toml.empty()) {   // (a mod.toml row with no entry is off already: nothing to say)
                            out.log.push_back(LeftOnLine(e.id));
                        }
                    }
                }
            } else {
                for (const auto& id : saved) {
                    const CoopProfileMods::Entry* e = Find(list, id);
                    if (e == nullptr) {
                        out.left_out.push_back(id);
                    } else if (e->on) {
                        // (on already: nothing to do)
                    } else if (BootMay(FolderOf(profile, *e), true)) {
                        if (auto t = CoopProfileMods::SetOnText(next, id, true)) next = std::move(*t);
                    } else {
                        out.when_window.push_back(id);
                    }
                }
                out.remove_saved_on_ok = true;
            }
            bool written = true;
            if (next != text) {
                const Write w = io.WriteInPlace(list_file, next, &error);
                if (w == Write::kDenied) {
                    out.log.push_back("coop: original game: profile.json cannot be written (" + error + ")");
                    io.ReleaseLock();
                    confined_way(list);   // (nothing changed: the .bak is the first write)
                    if (!out.left_out.empty()) {
                        out.log.push_back("coop: original game off: left as they were: " + Join(out.left_out) +
                                          " (no longer installed)");
                    }
                    return out;
                }
                if (w == Write::kFailed) {
                    written = false;
                    out.log.push_back("coop: profile.json write failed (" + error + "); its copy is " +
                                      Utf8(list_file) + ".bak");
                } else {
                    out.log.push_back(std::string("coop: original game ") + (original_on ? "on" : "off") +
                                      ": profile.json put in step with it before the game read it");
                }
            }
            io.ReleaseLock();
            if (!original_on && written && out.when_window.empty()) {
                std::error_code ec;
                fs::remove(saved_file, ec);
            }
            if (!written) out.remove_saved_on_ok = false;   // (the next start tries again)
        }
    }
    if (!out.left_out.empty()) {
        out.log.push_back("coop: original game off: left as they were: " + Join(out.left_out) + " (no longer installed)");
    }
    return out;
}

std::vector<std::string> BootSwitches(const fs::path& profile, bool confined, Io& io) {
    std::vector<std::string> log;
    const fs::path file = CoopProfileMods::SwitchFile(profile);
    std::string saved;
    if (!ReadAll(file, saved)) return log;   // (nothing asked)
    const std::vector<CoopProfileMods::Switch> asked = CoopProfileMods::ParseSwitches(saved);
    std::error_code ec;
    if (asked.empty()) {
        fs::remove(file, ec);
        return log;
    }
    const auto ids = [&](const std::vector<CoopProfileMods::Switch>& v) {
        std::string s;
        for (const auto& x : v) s += (s.empty() ? "" : ", ") + x.id + (x.on ? " on" : " off");
        return s;
    };
    if (confined) {
        log.push_back("coop: mods: switches asked last run (" + ids(asked) +
                      ") left to Squadala's window: a confined game writes no profile.json");
        return log;
    }
    std::string error;
    const Lock lock = io.TakeLock(profile, &error);
    if (lock != Lock::kOk) {
        log.push_back("coop: mods: switches asked last run (" + ids(asked) + ") not made now (" +
                      (lock == Lock::kBusy ? std::string("another change to the profile is going on") : error) +
                      "): the next start tries again");
        return log;
    }
    const fs::path list_file = profile / CoopProfileMods::kFile;
    std::string text;
    const bool had = ReadAll(list_file, text);
    const CoopProfileMods::List list = had ? CoopProfileMods::Parse(text) : CoopProfileMods::List{true, false, {}, {}};
    if (!list.ok) {
        io.ReleaseLock();
        log.push_back("coop: mods: switches asked last run not made: profile.json is not a mods list (" + list.why + ")");
        return log;
    }
    std::string next = text;
    std::vector<CoopProfileMods::Switch> left, made;
    for (const CoopProfileMods::Switch& s : asked) {
        const CoopProfileMods::Entry* e = Find(list, s.id);
        if (e != nullptr ? e->on == s.on : (!s.on && list.recorded)) continue;   // (as asked already)
        // (the folder: the entry's, or the saved "mods/<folder>" of one with no entry; nothing outside mods/)
        fs::path folder;
        if (e != nullptr) {
            folder = FolderOf(profile, *e);
        } else if (s.path.rfind("mods/", 0) == 0 && s.path.find("..") == std::string::npos &&
                   s.path.find('/', 5) == std::string::npos && s.path.size() > 5) {
            folder = profile / FromUtf8(s.path);
        }
        if (!BootMay(folder, s.on)) {
            left.push_back(s);
            continue;
        }
        std::optional<std::string> t = e != nullptr
                                           ? CoopProfileMods::SetOnText(next, s.id, s.on)
                                           : CoopProfileMods::AddEntryText(next, CoopProfileMods::Entry{s.id, s.path, s.on});
        if (!t) {
            left.push_back(s);
            continue;
        }
        next = std::move(*t);
        made.push_back(s);
    }
    bool written = true;
    if (next != text) {
        const Write w = io.WriteInPlace(list_file, next, &error);
        if (w != Write::kOk) {
            written = false;
            log.push_back("coop: mods: switches asked last run (" + ids(made) + ") not made: profile.json " +
                          (w == Write::kDenied ? "cannot be written (" + error + ")"
                                               : "write failed (" + error + "); its copy is " + Utf8(list_file) + ".bak"));
        } else {
            log.push_back("coop: mods: " + ids(made) + ": switched as this game asked last run, before the game read the list");
        }
    }
    io.ReleaseLock();
    if (!left.empty()) {
        log.push_back("coop: mods: " + ids(left) +
                      ": asked last run, but it has code or asks net/ipc (Longshot's to switch): left to Squadala's "
                      "window, or switch it in Squadala's Mods tab");
    }
    if (!written) return log;   // (the file kept whole: the next start tries again)
    if (left.empty()) {
        fs::remove(file, ec);
    } else {
        std::ofstream out(file, std::ios::binary | std::ios::trunc);
        out << CoopProfileMods::SwitchesText(left);
    }
    return log;
}

bool SwitchOn(const fs::path& profile, const fs::path& home, CoopModsEdits::Edits& edits, std::string* why) {
    const CoopProfileMods::List list = CoopProfileMods::Read(profile);
    const fs::path saved_file = home / kOriginalFile;
    std::error_code ec;
    if (!fs::exists(saved_file, ec)) {   // (a first time only: a second ON keeps the player's own list)
        std::vector<std::string> on;
        for (const auto& e : list.entries) {
            if (e.on && !KeptByOriginal(e)) on.push_back(e.id);
        }
        fs::create_directories(home, ec);
        std::ofstream f(saved_file, std::ios::binary | std::ios::trunc);
        f << SavedText(on);
        f.flush();
        if (!f) {
            if (why) *why = "could not write " + Utf8(saved_file);
            return false;
        }
    }
    edits.OriginalOn(OwnIds(list));
    return true;
}

void SetPending(Boot boot, fs::path saved_file) {
    const std::lock_guard lock(g_pending_mutex);
    g_pending = true;
    g_pending_boot = std::move(boot);
    g_pending_saved = std::move(saved_file);
}

bool TakePending(Boot* boot, fs::path* saved_file) {
    const std::lock_guard lock(g_pending_mutex);
    if (!g_pending) return false;
    g_pending = false;
    *boot = std::move(g_pending_boot);
    *saved_file = std::move(g_pending_saved);
    return true;
}

}  // namespace CoopStartMerge
