// coop_mods.h: one mutex around the library's data; callbacks run after it
// is released.
#include "coop_mods.h"

#include "coop/protocol/mod_world.hpp"
#include "coop_mods_edits.h"
#include "hos_coop_mods.h"

#include <algorithm>
#include <iterator>
#include <utility>

namespace CoopMods {

namespace {

inline constexpr std::size_t kMaxReasons = 8;

bool Has(const std::vector<std::string>& names, std::string_view name) {
    return std::any_of(names.begin(), names.end(), [&](const std::string& n) { return NameSame(n, name); });
}

bool GameSees(const Mod& m) {
    return (m.has_romfs || m.has_exefs) && !m.folder_off;
}

bool Wanted(const Mod& m, const State& state) {
    return !m.folder_off && !state.IsOff(m.name);
}

void SetOffIn(State& state, const std::string& name, bool on) {
    const auto at = std::find_if(state.off.begin(), state.off.end(), [&](const std::string& n) { return NameSame(n, name); });
    if (on && at != state.off.end()) {
        state.off.erase(at);
    } else if (!on && at == state.off.end()) {
        state.off.push_back(name);
    }
}

// The mods in the tab's order: the state's, then the ones no list can name.
std::vector<const Mod*> InOrder(const std::vector<Mod>& mods, const State& state) {
    std::vector<const Mod*> out;
    for (const std::string& name : state.order) {
        for (const Mod& m : mods) {
            if (NameSame(m.name, name)) {
                out.push_back(&m);
                break;
            }
        }
    }
    for (const Mod& m : mods) {
        if (!m.internal && !Has(state.order, m.name)) {
            out.push_back(&m);
        }
    }
    return out;
}

constexpr const char* kPinnedNote = "Always on: use its own On setting.";

// Longshot v4: the profile's list as our state (design-longshot4-p4 2.9 P-A): rows in reverse array order (v4: the
// last entry wins; ours: the first row), off = "on": false, and a mods/ folder the list does not name starts off once
// the list is recorded (loader/mod.rs:1840, the same rule as coop-mods.list's "default off").
void FromList(const CoopProfileMods::List& list, State& state, std::map<std::string, std::string>* ids) {
    state.order.clear();
    state.off.clear();
    if (ids != nullptr) {
        ids->clear();
    }
    for (auto it = list.entries.rbegin(); it != list.entries.rend(); ++it) {
        std::string name = CoopProfileMods::NameOf(*it);
        if (!it->on) {
            state.off.push_back(name);
        }
        if (ids != nullptr) {
            (*ids)[name] = it->id;
        }
        state.order.push_back(std::move(name));
    }
    state.default_off = list.recorded;
}

// Longshot v4's rule for a mods/ folder (loader/mod.rs find_mods :1567 + read_state :1840/:1849): its row's id is the
// mod.toml's id when it has a usable one, else local/<folder>, and only an entry with exactly that id switches it (on: as
// that entry says). With no such entry a mod.toml row starts OFF, a plain one off once the list is recorded, else on.
// FromList names an entry by its path's folder, so an entry for the folder under another id (local/<folder>, written
// before OOTRR 0.9.1's seeds carried a mod.toml; a mod.toml id the folder no longer has) would read as the row's switch
// and its id would be what SetOn asks for: wrong. One place for the rule; every reader of the state (Wanted, rows, SetOn,
// the boot list) follows, and coop_start_merge.cpp (Original game, list not recorded) names a folder by the same id.
void FolderRows(const CoopProfileMods::List& list, const std::vector<Mod>& mods, State& state,
                std::map<std::string, std::string>* ids) {
    for (const Mod& m : mods) {
        if (m.internal) {
            continue;
        }
        const std::string id = m.toml_id.empty() ? "local/" + m.name : m.toml_id;
        const auto e = std::find_if(list.entries.begin(), list.entries.end(),
                                    [&](const CoopProfileMods::Entry& x) { return x.id == id; });
        // (the first entry places the row: mod.rs:1849; none: a mod.toml row off, a plain one as mods_recorded says)
        const bool on = e != list.entries.end() ? e->on : m.toml_id.empty() && !list.recorded;
        state.off.erase(std::remove_if(state.off.begin(), state.off.end(),
                                       [&](const std::string& n) { return NameSame(n, m.name); }),
                        state.off.end());
        if (!on) {
            state.off.push_back(m.name);
        }
        if (ids != nullptr) {
            for (auto it = ids->begin(); it != ids->end();) {
                it = NameSame(it->first, m.name) ? ids->erase(it) : std::next(it);
            }
            if (e != list.entries.end()) {
                (*ids)[m.name] = id;
            }
        }
    }
}

// Longshot v4's order of the mods that load (loader/mod.rs read_state; the RomFS layers' order, the LAST one wins a file
// two mods have): the rows profile.json names, in its order (an id's first entry places it), then every other row by its
// id, ASCII case folded (local/<folder> for a plain folder). `order` is IndexOrder's: the mods this state loads; only
// their order is Longshot's here. IndexOrder ranks a folder the list does not name UNDER every listed one (Normalize:
// Hookshot's rule), so a plain folder dropped into mods/ after the list was written (not recorded, so on) lost to a
// listed one here while the game served its file (row 1224: the kit merged the puppet rows into the unnamed
// MajorasMask-v1.0.2/MajorasMask-v1.0.2/MajorasMask's ActorInfo, as merge_tables.py profile_order orders, and the module
// said the game read the listed 'Fierce Deity Mask - OG''s, without them: everyone a fairy). Co-op's own packs (the
// puppet pack) are rows like any other (the state never names them, Normalize: internal): one the list names goes to
// its entry's place, one it lists off is not indexed (lane-v4, mod order: "OoT Character Select" listed before
// coop-puppet). A mod whose mod.toml says order = "last" (a randomizer seed) goes below every row that does not, wherever
// the list has it (put_last): its files win. A list that cannot be read: every row by id, as v4 orders them with no list.
std::vector<std::string> LongshotOrder(std::vector<std::string> order, const CoopProfileMods::List& list,
                                       const std::vector<Mod>& mods) {
    const auto id_of = [&](const std::string& name) -> std::string {
        for (const Mod& m : mods) {
            if (NameSame(m.name, name)) return m.toml_id.empty() ? "local/" + m.name : m.toml_id;
        }
        return name;
    };
    const auto entry_of = [&](const std::string& id) -> std::ptrdiff_t {
        if (!list.ok) return -1;
        for (std::size_t i = 0; i < list.entries.size(); ++i) {
            if (list.entries[i].id == id) return static_cast<std::ptrdiff_t>(i);   // (the first entry counts)
        }
        return -1;
    };
    // (an own pack is never in the state, so IndexOrder ranks it as a folder no list names: left out once the list is
    // recorded; the game loads it where its entry says, so its entry decides)
    for (const Mod& m : mods) {
        if (!m.internal || m.folder_off || !(m.has_romfs || m.has_exefs)) continue;   // (IndexOrder: the game sees it)
        const std::ptrdiff_t at = entry_of(id_of(m.name));
        if (at < 0) continue;
        order.erase(std::remove_if(order.begin(), order.end(), [&](const std::string& n) { return NameSame(n, m.name); }),
                    order.end());
        if (list.entries[static_cast<std::size_t>(at)].on) order.push_back(m.name);
    }
    struct Placed {
        bool last;              // it asks to load last
        std::ptrdiff_t entry;   // -1: not named
        std::string key;        // its id, ASCII case folded
        std::string name;
    };
    std::vector<Placed> placed;
    for (std::string& name : order) {
        const std::string id = id_of(name);
        const std::ptrdiff_t at = entry_of(id);
        if (at >= 0 && !list.entries[static_cast<std::size_t>(at)].on) continue;   // (off by its entry)
        std::string key = id;
        for (char& c : key) {
            if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
        }
        const bool last = std::any_of(mods.begin(), mods.end(),
                                      [&](const Mod& m) { return m.loads_last && NameSame(m.name, name); });
        placed.push_back({last, at, std::move(key), std::move(name)});
    }
    std::stable_sort(placed.begin(), placed.end(), [](const Placed& a, const Placed& b) {
        if (a.last != b.last) return b.last;
        if ((a.entry < 0) != (b.entry < 0)) return a.entry >= 0;   // (the named rows first: the unnamed ones win)
        return a.entry >= 0 ? a.entry < b.entry : a.key < b.key;
    });
    std::vector<std::string> out;
    for (Placed& p : placed) out.push_back(std::move(p.name));
    return out;
}

std::string RestartKey(const Mod& m, const Setting& s) {
    return m.manifest.id + "\n" + s.key;
}

}  // namespace

Loader::Loader(std::filesystem::path mods_root, Hooks hooks) : Loader(std::move(mods_root), std::move(hooks), Profile{}) {}

Loader::Loader(std::filesystem::path mods_root, Hooks hooks, Profile v4)
    : root_(std::move(mods_root)), hooks_(std::move(hooks)), p4_(std::move(v4)), v4_(!p4_.profile.empty()) {}

void Loader::ReadProfileLocked(std::vector<std::string>* problems) {
    const CoopProfileMods::List list = CoopProfileMods::Read(p4_.profile);
    list_ = list;
    const bool was_ok = list_ok_;
    list_ok_ = list.ok;
    if (!list.ok) {
        if (was_ok && problems != nullptr) {
            problems->push_back(std::string(kUnreadableLine) + " (" + ToUtf8(p4_.profile / CoopProfileMods::kFile) +
                                "): " + list.why + "; it is not written here");
        }
        FromList(CoopProfileMods::List{}, state_, &ids_);
        FolderRows(CoopProfileMods::List{}, mods_, state_, &ids_);
    } else {
        FromList(list, state_, &ids_);
        FolderRows(list, mods_, state_, &ids_);
    }
    Normalize(state_, mods_);
    DropModuleOnlyLocked(state_);
    ApplyAskedLocked();
}

void Loader::ApplyAskedLocked() {
    std::vector<std::string> made;
    for (auto it = asked_.begin(); it != asked_.end();) {
        if (it->second != state_.IsOff(it->first)) {
            made.push_back(IdOf(it->first));
            it = asked_.erase(it);   // (profile.json has it now: the window made it, or the boot did)
            continue;
        }
        SetOffIn(state_, it->first, it->second);
        ++it;
    }
    // (made: the next start has nothing to make, and a later switch through the window must not be undone by it)
    if (!made.empty() && list_ok_) {
        (void)CoopProfileMods::ForgetAtStart(p4_.profile, made, nullptr);
    }
}

bool Loader::ForgetAskLocked(const Mod& m, bool file) {
    const auto same = [&](const std::pair<std::string, bool>& a) { return NameSame(a.first, m.name); };
    const std::size_t before = asked_.size() + when_window_.size();
    asked_.erase(std::remove_if(asked_.begin(), asked_.end(), same), asked_.end());
    when_window_.erase(std::remove_if(when_window_.begin(), when_window_.end(), same), when_window_.end());
    if (file) {
        (void)CoopProfileMods::ForgetAtStart(p4_.profile, {IdOf(m.name)}, nullptr);
    }
    return asked_.size() + when_window_.size() != before;
}

bool Loader::ModuleOnlyLocked(const Mod& m) const {
    if (!v4_) {
        return false;
    }
    for (const auto& [n, id] : ids_) {
        if (NameSame(n, m.name)) {
            return false;
        }
    }
    if (m.has_romfs || m.has_exefs) {
        return false;
    }
    std::error_code ec;
    if (std::filesystem::exists(m.folder / "mod.toml", ec)) {
        return false;
    }
    return !std::filesystem::is_directory(m.folder / "cheats", ec);
}

bool Loader::ModuleOnlyIdLocked(std::string_view id) const {
    for (const Mod& m : mods_) {
        if (IdOf(m.name) == id) {
            return ModuleOnlyLocked(m);
        }
    }
    return false;
}

void Loader::DropModuleOnlyLocked(State& state) const {
    for (const Mod& m : mods_) {
        if (!ModuleOnlyLocked(m)) {
            continue;
        }
        state.off.erase(std::remove_if(state.off.begin(), state.off.end(),
                                       [&](const std::string& n) { return NameSame(n, m.name); }),
                        state.off.end());
    }
}

std::string Loader::IdOf(std::string_view name) const {
    for (const auto& [n, id] : ids_) {
        if (NameSame(n, name)) {
            return id;
        }
    }
    // (no entry: Longshot's own id for the folder, loader/mod.rs find_mods: its mod.toml's id when it has one, as
    // OOTRR >= 0.9.1's seeds do, "local/randomizer-<seed in lower case>"; else local/<folder>)
    if (const Mod* m = Find(name); m != nullptr && !m->toml_id.empty()) {
        return m->toml_id;
    }
    return "local/" + std::string(name);
}

bool Loader::CanEditLocked(std::string* why) const {
    const char* line = !list_ok_ ? kUnreadableLine
                       : p4_.edits == nullptr || !p4_.edits->CapsMods() ? kOldWindowLine
                       : nullptr;
    if (line == nullptr && read_only_.empty()) {
        return true;
    }
    if (why != nullptr) {
        *why = line != nullptr ? line : read_only_;
    }
    return false;
}

void Loader::Say(const std::string& line) const {
    if (hooks_.log) {
        hooks_.log(line);
    }
}

std::filesystem::path Loader::Root() const {
    return root_;
}

void Loader::Start() {
    std::vector<std::string> lines;
    {
        const std::lock_guard lock(mutex_);
        mods_ = Scan(root_);
        std::vector<std::string> problems;
        state_ = Load(root_, &problems);   // (v4: its settings; the order and switches are the profile's, below)
        if (v4_) {
            ReadProfileLocked(&problems);
            // What AskOn saved for a start that the boot could not make (a confined game, a busy lock, a code mod):
            // shown as asked and sent to a window that comes; the file stays until a boot makes it.
            std::vector<std::string> made;
            for (const CoopProfileMods::Switch& s : CoopProfileMods::ReadSwitches(p4_.profile)) {
                for (const Mod& m : mods_) {
                    if (IdOf(m.name) != s.id || ModuleOnlyLocked(m)) {
                        continue;
                    }
                    if (s.on != state_.IsOff(m.name)) {
                        if (list_ok_) made.push_back(s.id);   // (profile.json has it already: nothing left to ask)
                        break;
                    }
                    asked_.emplace_back(m.name, s.on);
                    when_window_.emplace_back(m.name, s.on);
                    break;
                }
            }
            if (!made.empty()) {
                (void)CoopProfileMods::ForgetAtStart(p4_.profile, made, nullptr);
            }
            ApplyAskedLocked();
        }
        Normalize(state_, mods_);
        const Applied applied = v4_ ? Applied{} : LoadApplied(root_);
        // The file is this run's when this process wrote it, or when another game that runs now wrote it (row 486):
        // on v3, local co-op and Nucleus games share ONE mods folder (junctions), so they share ONE coop-mods.applied and
        // the host started last overwrites it. (v4 reads no coop-mods.applied: each game reads its own profile's mods/,
        // ModsRoot; local co-op gives players 2-4 a real copy of player 1's, local-coop.ps1 Sync-KitV4LocalMods.)
        // That game indexed the same folder with the same list seconds apart, so its
        // rows are ours too. Left open on purpose: a list changed between the two hosts' starts (only the module's own
        // Start writes it in that window: a crashed code mod switched off, a new folder added, neither a game-file
        // winner) can make the sibling's rows differ; the full cure is a game patch (the host hands its list over in
        // memory, or one file per process), not done for a case nobody has hit.
        // A dead writer's pid reused by a running process only matters for an exe without patch 0011: with it, our own
        // host rewrites the file at its start, before this module reads it.
        const bool mine = applied.valid && applied.pid == hooks_.pid;
        const bool sibling = applied.valid && !mine && hooks_.running && hooks_.running(applied.pid);
        exe_reads_list_ = v4_ || mine || sibling;   // (v4: its loader reads profile.json, always)
        exefs_list_.reset();
        if (hooks_.exefs_list) {
            exefs_list_ = hooks_.exefs_list();
        }
        files_now_.clear();
        if (v4_) {
            // What this run uses: the list the game started with (the boot call kept it before v4's loader read the
            // file), as v3 read coop-mods.applied. No boot call (an older game): the list read now.
            State boot = state_;
            std::optional<CoopProfileMods::List> b = p4_.boot_list ? p4_.boot_list() : std::nullopt;
            if (b && b->ok) {
                FromList(*b, boot, nullptr);
                FolderRows(*b, mods_, boot, nullptr);
                Normalize(boot, mods_);
                DropModuleOnlyLocked(boot);
            } else {
                b = list_;
            }
            files_now_ = LongshotOrder(IndexOrder(mods_, boot), *b, mods_);
        } else if (exe_reads_list_) {
            for (const auto& [name, files] : applied.on) {
                files_now_.push_back(name);
            }
        } else {
            for (const Mod& m : mods_) {  // Hookshot's own order: by name
                if (GameSees(m)) {
                    files_now_.push_back(m.name);
                }
            }
        }
        restart_values_.clear();
        for (const Mod& m : mods_) {
            for (const Setting& s : m.manifest.settings) {
                if (s.restart) {
                    restart_values_[RestartKey(m, s)] = ValueOf(m, s, state_);
                }
            }
        }
        code_now_.clear();
        changed_.clear();
        skipped_.clear();
        const std::optional<Starting> crashed = LoadStarting(root_);
        if (crashed && crashed->pid != hooks_.pid && !(hooks_.running && hooks_.running(crashed->pid))) {
            ClearStarting(root_);
            if (const Mod* m = Find(crashed->name); m != nullptr && !m->code.empty()) {
                std::string why = "Its code crashed or hung the game at the last start, so it was not loaded";
                // (v4: never switched here at the start: the list is v4's; the code is skipped this time)
                const bool can_switch = !v4_ && m->listable && !m->folder_off && (exe_reads_list_ || !GameSees(*m));
                if (can_switch && !state_.IsOff(m->name)) {
                    state_.off.push_back(m->name);
                    why += " and the mod is switched off: switch it on to try again.";
                } else {
                    why += " this time.";
                }
                lines.push_back(m->name + ": " + why + " (HOS_COOP_MODS_CODE=0 loads no code mod at all)");
                skipped_[m->name] = std::move(why);
            }
        }
        started_ = true;
        std::string problem;
        if (!SaveLocked(&problem)) {
            problems.push_back(problem);
        }
        lines.push_back(std::to_string(mods_.size()) + " mods in " + ToUtf8(root_) +
                        (v4_ ? "; the list is " + ToUtf8(p4_.profile / CoopProfileMods::kFile) + " (Longshot's)"
                         : exe_reads_list_ ? "" : "; this hookshot.exe does not read the Mods tab's list (patch 0011): "
                                                "Hookshot's own order, no switches"));
        if (sibling) {
            lines.push_back("coop-mods.applied is from another game on this PC that runs now (process " +
                            std::to_string(applied.pid) + ", the same mods folder): its list is this game's too");
        }
        for (const Mod* m : InOrder(mods_, state_)) {
            std::string line = m->name + " (" + m->manifest.id + " " + m->manifest.version + "): ";
            line += Wanted(*m, state_) ? "on" : "off";
            line += m->has_romfs ? ", game files" : "";
            line += m->code.empty() ? "" : ", code";
            if (!m->problem.empty()) {
                line += "; " + m->problem;
            }
            lines.push_back(std::move(line));
        }
        for (std::string& p : problems) {
            lines.push_back(std::move(p));
        }
    }
    for (const std::string& line : lines) {
        Say(line);
    }
}

void Loader::Refresh() {
    std::string problem;
    {
        const std::lock_guard lock(mutex_);
        const std::string before = ListText(state_, mods_);
        mods_ = Scan(root_);
        if (v4_) {
            std::vector<std::string> problems;
            ReadProfileLocked(&problems);
            for (std::string& p : problems) {
                problem += (problem.empty() ? "" : "; ") + p;
            }
        } else {
            Normalize(state_, mods_);
            if (ListText(state_, mods_) != before) {
                SaveLocked(&problem);
            }
        }
    }
    if (!problem.empty()) {
        Say(problem);
    }
}

bool Loader::ExeReadsList() const {
    const std::lock_guard lock(mutex_);
    return exe_reads_list_;
}

std::vector<std::string> Loader::Indexed() const {
    const std::lock_guard lock(mutex_);
    return files_now_;
}

int Loader::BuiltState(const Mod& m) const {
    if (!exefs_list_ || !exe_reads_list_ || m.exefs_patches.empty() || !GameSees(m)) {
        return -1;
    }
    const std::string& list = *exefs_list_;
    int waiting = 0;
    for (const auto& [file, hash] : m.exefs_patches) {
        waiting += hos_coop_mods_built_file(list.data(), list.size(), m.name.c_str(), file.c_str(), hash) ? 0 : 1;
    }
    return hos_coop_mods_built_changed(hos_coop_mods_built(list.data(), list.size(), m.name.c_str()), waiting);
}

int Loader::Held(const Mod& m) const {
    const int built = BuiltState(m);
    if (built < 0) {
        return -1;
    }
    const bool on = Wanted(m, state_);
    const int use = hos_coop_mods_as_built(on ? 1 : 0, built, static_cast<int>(m.exefs_patches.size()), m.name.c_str());
    return use == (on ? 1 : 0) ? -1 : use;
}

bool Loader::CodeChanged(const Mod& m) const {
    return BuiltState(m) == HOS_COOP_MODS_BUILT_CHANGED && !m.internal;
}

const Mod* Loader::Find(std::string_view name) const {
    for (const Mod& m : mods_) {
        if (NameSame(m.name, name)) {
            return &m;
        }
    }
    return nullptr;
}

bool Loader::Pinned(std::string_view name) const {
    return std::any_of(pinned_.begin(), pinned_.end(), [&](const std::string& n) { return NameSame(n, name); });
}

bool Loader::PinOn(std::string_view name) {
    std::string problem;
    bool was_off = false;
    {
        const std::lock_guard lock(mutex_);
        if (!Pinned(name)) {
            pinned_.emplace_back(name);
        }
        const auto at = std::find_if(state_.off.begin(), state_.off.end(),
                                     [&](const std::string& n) { return NameSame(n, name); });
        if (at != state_.off.end()) {
            was_off = true;
            if (v4_) {
                when_window_.emplace_back(std::string(name), true);   // (v4: a request once the window can edit)
            } else {
                state_.off.erase(at);
                SaveLocked(&problem);
            }
        }
    }
    if (!problem.empty()) {
        Say(problem);
    }
    return was_off;
}

bool Loader::SaveLocked(std::string* problem) {
    // (v4: the settings alone; the list is profile.json, v4's loader's)
    return v4_ ? SaveSettings(root_, state_, problem) : Save(root_, state_, mods_, problem);
}

std::vector<Row> Loader::Rows() const {
    const std::lock_guard lock(mutex_);
    std::vector<Row> rows;
    for (const Mod* m : InOrder(mods_, state_)) {
        Row r;
        r.name = m->name;
        r.id = m->manifest.id;
        r.title = m->manifest.name;
        r.version = m->manifest.version;
        r.author = m->manifest.author;
        r.description = m->manifest.description;
        r.on = Wanted(*m, state_);
        const auto code = code_now_.find(m->name);
        r.on_now = Has(files_now_, m->name) || (code != code_now_.end() && code->second.empty());
        r.has_files = m->has_romfs;
        r.has_code = !m->code.empty();
        r.settings = m->manifest.settings.size();
        const bool reachable = m->listable && !m->folder_off;
        const bool pinned = Pinned(m->name);
        std::string edit_why;
        const bool can_edit = !v4_ || CanEditLocked(&edit_why);
        r.can_switch = reachable && !pinned && (exe_reads_list_ || !GameSees(*m)) && can_edit && !ModuleOnlyLocked(*m);
        const int held = Held(*m);
        if (v4_ && p4_.edits != nullptr && p4_.edits->Pending(IdOf(m->name))) {
            r.note = kSavingLine;   // (its request waits for the window's answer)
        } else if (!m->problem.empty()) {
            r.note = m->problem;
        } else if (held == 0) {
            r.note = "It has code, which is not in the game yet: start the game with Start Squadala to build it in "
                     "(5 to 25 minutes). Until then the game leaves this mod out, its files too.";
        } else if (held == 1) {
            r.note = "Its code is built into the game: start the game with Start Squadala to build it out. Until then "
                     "the game keeps this mod on, its files too.";
        } else if (CodeChanged(*m)) {
            r.note = "Its code changed since the game was built: start the game with Start Squadala to build the new code "
                     "in. Until then the game runs its old code.";
        } else if (code != code_now_.end() && !code->second.empty()) {
            r.note = code->second;
        } else if (const auto skip = skipped_.find(m->name); skip != skipped_.end()) {
            r.note = skip->second;
        } else if (m->folder_off) {
            r.note = "Off by its folder's name (a name starting with '-' or '_'): rename the folder to use it.";
        } else if (!m->listable) {
            r.note = "Its folder's name has characters the mods list cannot hold: rename it with plain letters to "
                     "switch or move it.";
        } else if (!exe_reads_list_ && GameSees(*m)) {
            r.note = "This hookshot.exe was built before the mod loader: build the game again to switch or move mods.";
        } else if (BuiltState(*m) == HOS_COOP_MODS_BUILT_NAMED) {
            r.note = "Its code patches are for another version of the game: they change nothing.";
        } else if (MatchedOffLocked(*m)) {
            const std::string who = matched_host_.empty() ? std::string("the host") : matched_host_;
            r.note = "Off for " + who + "'s game: it changes the game and " + who + " does not run it. It comes back on "
                     "when you host or play alone. To keep it on, ask " + who + " to run it too.";
        } else if (!can_edit) {
            r.note = edit_why;
        } else if (pinned) {
            r.note = kPinnedNote;
        } else if (!coop::protocol::is_seed_id(r.id) && r.id != coop::protocol::kRandoModId && !ModuleOnlyLocked(*m)) {
            r.coop_note = CountsNote(*m);   // (a seed is the seed gate's, the kit's own pages say what they do)
        }
        rows.push_back(std::move(r));
    }
    return rows;
}

bool Loader::MatchedOffLocked(const Mod& m) const {
    if (matched_off_.empty() || Wanted(m, state_)) {
        return false;
    }
    const std::string id = IdOf(m.name);
    return std::find(matched_off_.begin(), matched_off_.end(), id) != matched_off_.end();
}

void Loader::SetMatchedOff(std::string host, std::vector<std::string> ids) {
    const std::lock_guard lock(mutex_);
    matched_host_ = std::move(host);
    matched_off_ = std::move(ids);
}

bool Loader::AnyMatchedOff() const {
    const std::lock_guard lock(mutex_);
    return std::any_of(mods_.begin(), mods_.end(), [&](const Mod& m) { return MatchedOffLocked(m); });
}

bool Loader::SetOn(std::string_view name, bool on, std::string* problem) {
    const std::lock_guard lock(mutex_);
    const Mod* m = Find(name);
    const auto fail = [&](const char* why) {
        if (problem != nullptr) {
            *problem = why;
        }
        return false;
    };
    if (m == nullptr) {
        return fail("There is no such mod (any more).");
    }
    if (!m->listable || m->folder_off) {
        return fail("This mod is switched by its folder's name.");
    }
    if (!exe_reads_list_ && GameSees(*m)) {
        return fail("This hookshot.exe was built before the mod loader: build the game again to switch mods.");
    }
    if (!on && Pinned(m->name)) {
        return fail(kPinnedNote);
    }
    if (v4_) {
        // (v4: a request to the Squadala window, mods-host setMods; the row says "Saving..." until its answer, and
        // profile.json is read again then. Never a wait here.)
        std::string why;
        if (!CanEditLocked(&why)) {
            if (problem != nullptr) {
                *problem = why;
            }
            return false;
        }
        if (ModuleOnlyLocked(*m)) {   // (no Longshot row: its own setting is the switch, never a request)
            return on ? true : fail(kModuleOnlyLine);
        }
        // (the player's switch is the last choice: an ask of the module's still waiting, for a window that comes or
        // for the next start, is dropped, so neither the boot nor a queued request undoes it; the row is profile.json's
        // again at the answer. With an ask the row showed the ask, so it is sent even when it looks as asked.)
        const bool had_ask = ForgetAskLocked(*m, true);
        if (!had_ask && on != state_.IsOff(m->name)) {
            return true;
        }
        p4_.edits->SetMods({{IdOf(m->name), on}});
        return true;
    }
    const auto at = std::find_if(state_.off.begin(), state_.off.end(),
                                 [&](const std::string& n) { return NameSame(n, m->name); });
    if (on == (at == state_.off.end())) {
        return true;
    }
    if (on) {
        state_.off.erase(at);
    } else {
        state_.off.push_back(m->name);
    }
    return SaveLocked(problem);
}

std::optional<CoopProfileMods::Switch> Loader::SwitchOf(std::string_view name) const {
    if (!v4_) return std::nullopt;
    const std::lock_guard lock(mutex_);
    const Mod* m = Find(name);
    if (m == nullptr || !m->listable || m->folder_off || ModuleOnlyLocked(*m)) return std::nullopt;
    const std::string id = IdOf(m->name);
    // (as saved: the profile's entry; a folder with no entry is on unless the list records folders off)
    bool on = !list_.recorded;
    for (const CoopProfileMods::Entry& e : list_.entries) {
        if (e.id == id) {
            on = e.on;   // (an id twice: its first entry counts, list.rs)
            break;
        }
    }
    return CoopProfileMods::Switch{id, "mods/" + ToUtf8(m->folder.filename()), on};
}

std::vector<MatchRow> Loader::MatchRows(const std::function<bool(const std::string& id)>& host_lists) const {
    const std::lock_guard lock(mutex_);
    std::vector<MatchRow> out;
    for (const Mod* m : InOrder(mods_, state_)) {
        if (m->internal || m->folder_off || !m->listable) continue;
        const bool listed = host_lists(m->manifest.id);
        if (!Matched(*m, listed)) continue;
        const bool has_any = m->has_romfs || m->has_exefs || !m->code.empty();
        if (!listed && (!has_any || ModuleOnlyLocked(*m))) continue;
        out.push_back({m->manifest.id, m->name, m->manifest.version, Wanted(*m, state_)});
    }
    return out;
}

bool Loader::AskOn(std::string_view name, bool on, std::string* problem) {
    if (!v4_) {
        return SetOn(name, on, problem);
    }
    std::string said;
    {
        const std::lock_guard lock(mutex_);
        const Mod* m = Find(name);
        const auto fail = [&](const char* why) {
            if (problem != nullptr) {
                *problem = why;
            }
            return false;
        };
        if (m == nullptr) {
            return fail("There is no such mod (any more).");
        }
        if (!m->listable || m->folder_off) {
            return fail("This mod is switched by its folder's name.");
        }
        if (!on && Pinned(m->name)) {
            return fail(kPinnedNote);
        }
        if (!list_ok_) {
            return fail(kUnreadableLine);
        }
        if (ModuleOnlyLocked(*m)) {   // (no Longshot row: its own setting is the switch, never a request)
            return on ? true : fail(kModuleOnlyLine);
        }
        const std::string id = IdOf(m->name);
        // fix-rando-players-0142: a folder Longshot has not recorded yet (a seed built in this run: no profile.json
        // entry). Longshot adds it OFF when it finds it, after a window's switch, so a switch-on is also kept for the
        // next start (the boot makes it before the game reads the list; dropped once profile.json has it on).
        const bool unrecorded = on && std::none_of(list_.entries.begin(), list_.entries.end(),
                                                   [&](const CoopProfileMods::Entry& e) { return e.id == id; });
        const auto keep_for_start = [&] {
            const CoopProfileMods::Switch s{id, "mods/" + ToUtf8(m->folder.filename()), true};
            for (const CoopProfileMods::Switch& had : CoopProfileMods::ReadSwitches(p4_.profile)) {
                if (had.id == s.id && had.on && had.path == s.path) return;   // (kept already)
            }
            (void)CoopProfileMods::AskAtStart(p4_.profile, s, nullptr);
        };
        if (on != state_.IsOff(m->name)) {
            const bool ours = std::any_of(asked_.begin(), asked_.end(), [&](const std::pair<std::string, bool>& a) {
                return NameSame(a.first, m->name) && a.second;
            });
            if (unrecorded && ours && list_ok_) keep_for_start();
            return true;   // (as asked already: the list has it, or an earlier ask the rows show)
        }
        const bool window = p4_.edits != nullptr && CanEditLocked(nullptr);
        (void)ForgetAskLocked(*m, window);   // (window: an older ask saved for the next start must not undo this one)
        asked_.emplace_back(m->name, on);
        SetOffIn(state_, m->name, on);
        if (window) {
            p4_.edits->SetMods({{id, on}});
            if (unrecorded) keep_for_start();
        } else {
            // (no window that can edit now: the next start makes it, and a window that comes in this run does)
            when_window_.emplace_back(m->name, on);
            std::string error;
            const std::string path = "mods/" + ToUtf8(m->folder.filename());
            if (!CoopProfileMods::AskAtStart(p4_.profile, CoopProfileMods::Switch{id, path, on}, &error)) {
                said = id + " is to be switched " + (on ? "on" : "off") +
                       " at the next start, but " + error + ": switch it in Squadala's Mods tab";
            } else {
                said = id + " switched " + (on ? "on" : "off") +
                       " for the next start (no Squadala window to make it now; the start makes it before the game "
                       "reads the list)";
            }
        }
    }
    if (!said.empty()) {
        Say(said);
    }
    return true;
}

bool Loader::Move(std::string_view name, int by, std::string* problem) {
    const std::lock_guard lock(mutex_);
    const auto fail = [&](const char* why) {
        if (problem != nullptr) {
            *problem = why;
        }
        return false;
    };
    const auto at = std::find_if(state_.order.begin(), state_.order.end(),
                                 [&](const std::string& n) { return NameSame(n, name); });
    if (at == state_.order.end()) {
        return fail("This mod cannot be moved.");
    }
    if (!exe_reads_list_) {
        return fail("This hookshot.exe was built before the mod loader: build the game again to order mods.");
    }
    if (v4_) {
        // (v4: mods-host moveTo, to the place of the row `by` places away on the page; our rows are v4's list
        // reversed, and moveTo names a mod, so the direction needs no turning)
        std::string why;
        if (!CanEditLocked(&why)) {
            if (problem != nullptr) {
                *problem = why;
            }
            return false;
        }
        const std::vector<const Mod*> rows = InOrder(mods_, state_);
        const auto here = std::find_if(rows.begin(), rows.end(), [&](const Mod* r) { return NameSame(r->name, name); });
        if (here == rows.end()) {
            return fail("This mod cannot be moved.");
        }
        const auto i = here - rows.begin();
        const auto j = std::clamp<std::ptrdiff_t>(i + by, 0, static_cast<std::ptrdiff_t>(rows.size()) - 1);
        if (i == j) {
            return true;
        }
        p4_.edits->Move(IdOf((*here)->name), IdOf(rows[static_cast<std::size_t>(j)]->name));
        return true;
    }
    const auto from = at - state_.order.begin();
    const auto last = static_cast<std::ptrdiff_t>(state_.order.size()) - 1;
    const auto to = std::clamp<std::ptrdiff_t>(from + by, 0, last);
    if (to == from) {
        return true;
    }
    std::string moved = std::move(*at);
    state_.order.erase(at);
    state_.order.insert(state_.order.begin() + to, std::move(moved));
    return SaveLocked(problem);
}

std::vector<SettingRow> Loader::Settings(std::string_view name) const {
    const std::lock_guard lock(mutex_);
    std::vector<SettingRow> rows;
    if (const Mod* m = Find(name); m != nullptr) {
        for (const Setting& s : m->manifest.settings) {
            rows.push_back({s, Effective(*m, s), HostSets(*m, s)});
        }
    }
    return rows;
}

bool Loader::Set(std::string_view name, std::string_view key, std::string_view value, std::string* problem) {
    std::vector<SettingFn> tell;
    std::string id;
    {
        const std::lock_guard lock(mutex_);
        const auto fail = [&](const char* why) {
            if (problem != nullptr) {
                *problem = why;
            }
            return false;
        };
        const Mod* m = Find(name);
        if (m == nullptr) {
            return fail("There is no such mod (any more).");
        }
        const auto s = std::find_if(m->manifest.settings.begin(), m->manifest.settings.end(),
                                    [&](const Setting& have) { return have.key == key; });
        if (s == m->manifest.settings.end()) {
            return fail("This mod has no such setting.");
        }
        if (HostSets(*m, *s)) {
            return fail("In this co-op game the host sets this.");
        }
        if (!ValidValue(*s, value)) {
            return fail("That is not a value this setting can have.");
        }
        if (ValueOf(*m, *s, state_) == value) {
            return true;
        }
        id = m->manifest.id;
        state_.settings[id][std::string(key)] = std::string(value);
        if (!SaveLocked(problem)) {
            return false;
        }
        tell = on_setting_;
    }
    for (const SettingFn& fn : tell) {
        fn(id, std::string(key), std::string(value));
    }
    return true;
}

std::string Loader::Value(std::string_view id, std::string_view key) const {
    const std::lock_guard lock(mutex_);
    for (const Mod& m : mods_) {
        if (m.manifest.id != id) {
            continue;
        }
        for (const Setting& s : m.manifest.settings) {
            if (s.key == key) {
                return Effective(m, s);
            }
        }
    }
    return {};
}

std::optional<std::string> Loader::Saved(std::string_view id, std::string_view key) const {
    const std::lock_guard lock(mutex_);
    for (const Mod& m : mods_) {
        if (m.manifest.id != id) {
            continue;
        }
        for (const Setting& s : m.manifest.settings) {
            if (s.key != key) {
                continue;
            }
            const auto values = state_.settings.find(m.manifest.id);
            if (values == state_.settings.end()) {
                return std::nullopt;
            }
            const auto value = values->second.find(s.key);
            if (value == values->second.end() || !ValidValue(s, value->second)) {
                return std::nullopt;
            }
            return value->second;
        }
    }
    return std::nullopt;
}

bool Loader::HostSets(const Mod& m, const Setting& s) const {
    if (!s.shared || !host_values_) {
        return false;
    }
    const auto it = host_values_->find(RestartKey(m, s));
    return it != host_values_->end() && ValidValue(s, it->second);
}

std::string Loader::Effective(const Mod& m, const Setting& s) const {
    return HostSets(m, s) ? host_values_->at(RestartKey(m, s)) : ValueOf(m, s, state_);
}

std::vector<SharedValue> Loader::SharedValues() const {
    const std::lock_guard lock(mutex_);
    std::vector<SharedValue> out;
    for (const Mod* m : InOrder(mods_, state_)) {
        if (!Wanted(*m, state_) || Counts(*m) != Share::Everyone) {
            continue;
        }
        for (const Setting& s : m->manifest.settings) {
            if (s.shared) {
                out.push_back({m->manifest.id, s.key, ValueOf(*m, s, state_)});
            }
        }
    }
    return out;
}

void Loader::KeepOwn(std::string_view id, std::string_view key) {
    const std::lock_guard lock(mutex_);
    std::string k = std::string(id) + "\n" + std::string(key);
    if (std::find(keep_own_.begin(), keep_own_.end(), k) == keep_own_.end()) {
        keep_own_.push_back(std::move(k));
    }
}

void Loader::SetHostValues(std::optional<std::vector<SharedValue>> values) {
    std::vector<SettingFn> tell;
    std::vector<SharedValue> changed;
    std::vector<std::string> lines;
    {
        const std::lock_guard lock(mutex_);
        std::map<std::string, std::string> before;
        for (const Mod& m : mods_) {
            for (const Setting& s : m.manifest.settings) {
                if (s.shared) {
                    before[RestartKey(m, s)] = Effective(m, s);
                }
            }
        }
        if (values) {
            host_values_.emplace();
            for (SharedValue& v : *values) {
                (*host_values_)[v.id + "\n" + v.key] = std::move(v.value);
            }
        } else {
            host_values_.reset();
        }
        // The host's values become this player's own too: a restart before joining again (or a game alone after it)
        // plays the same seed instead of making one of its own. Not a KeepOwn setting: its own value stays saved and
        // counts again once the host's is gone.
        bool keep = false;
        for (const Mod& m : mods_) {
            for (const Setting& s : m.manifest.settings) {
                if (HostSets(m, s) && ValueOf(m, s, state_) != Effective(m, s) &&
                    std::find(keep_own_.begin(), keep_own_.end(), RestartKey(m, s)) == keep_own_.end()) {
                    state_.settings[m.manifest.id][s.key] = Effective(m, s);
                    keep = true;
                }
            }
        }
        if (keep) {
            std::string problem;
            if (!SaveLocked(&problem)) {
                lines.push_back(std::move(problem));
            }
        }
        for (const Mod& m : mods_) {
            for (const Setting& s : m.manifest.settings) {
                if (s.shared) {
                    std::string now = Effective(m, s);
                    if (now != before[RestartKey(m, s)]) {
                        changed.push_back({m.manifest.id, s.key, std::move(now)});
                    }
                }
            }
        }
        tell = on_setting_;
    }
    for (const std::string& line : lines) {
        Say(line);
    }
    for (const SharedValue& v : changed) {
        for (const SettingFn& fn : tell) {
            fn(v.id, v.key, v.value);
        }
    }
}

void Loader::OnSetting(SettingFn fn) {
    const std::lock_guard lock(mutex_);
    on_setting_.push_back(std::move(fn));
}

Restart Loader::RestartNeeded() const {
    const std::lock_guard lock(mutex_);
    Restart r;
    if (!started_) {
        return r;
    }
    const auto say = [&](std::string line) {
        r.needed = true;
        if (r.why.size() < kMaxReasons) {
            r.why.push_back(std::move(line));
        }
    };
    const auto title = [&](std::string_view name) {
        const Mod* m = Find(name);
        return m != nullptr ? m->manifest.name : std::string(name);
    };
    // Game files: what the next start would index against what this run did.
    std::vector<std::string> next;
    if (exe_reads_list_) {
        next = IndexOrder(mods_, state_);
        if (v4_) next = LongshotOrder(std::move(next), list_, mods_);
    } else {
        for (const Mod& m : mods_) {
            if (GameSees(m)) {
                next.push_back(m.name);
            }
        }
    }
    // (a mod whose code waits for a game build: a start from longshot.exe keeps it as the game was built, Held)
    const auto held = [&](std::string_view name) {
        const Mod* m = Find(name);
        return m != nullptr ? Held(*m) : -1;
    };
    bool same_set = next.size() == files_now_.size();
    for (const std::string& name : next) {
        if (!Has(files_now_, name)) {
            same_set = false;
            say(held(name) == 0 ? title(name) + " is on, and its code is not in the game yet: start the game with Start "
                                                "Squadala to build it in."
                                : title(name) + " is on: the game uses its files from the next start.");
        }
    }
    for (const std::string& name : files_now_) {
        if (!Has(next, name)) {
            same_set = false;
            say(held(name) == 1 ? title(name) + " is off, but its code is built into the game: start the game with "
                                                "Start Squadala to build it out."
                                : title(name) + " is off or gone: the game uses its files until it is started again.");
        }
    }
    for (const Mod& m : mods_) {
        if (Wanted(m, state_) && held(m.name) < 0 && CodeChanged(m)) {
            say(m.manifest.name + "'s code changed since the game was built: start the game with Start Squadala to build "
                                  "it in.");
        }
    }
    if (same_set && !std::equal(next.begin(), next.end(), files_now_.begin(),
                                [](const std::string& a, const std::string& b) { return NameSame(a, b); })) {
        say("The order of the mods changed: it counts from the next start.");
    }
    // Code: loaded once, at the start, and never unloaded.
    for (const Mod& m : mods_) {
        const auto tried = code_now_.find(m.name);
        const bool wanted = !m.code.empty() && Wanted(m, state_);
        if (wanted && tried == code_now_.end()) {
            say(m.manifest.name + "'s code is loaded at the next start.");
        } else if (!wanted && tried != code_now_.end() && tried->second.empty()) {
            say(m.manifest.name + "'s code stays loaded until the game is started again.");
        }
    }
    for (const auto& [name, problem] : code_now_) {
        if (problem.empty() && Find(name) == nullptr) {
            say(name + "'s code stays loaded until the game is started again.");
        }
    }
    for (const Mod& m : mods_) {
        for (const Setting& s : m.manifest.settings) {
            const auto was = restart_values_.find(RestartKey(m, s));
            if (s.restart && was != restart_values_.end() && was->second != Effective(m, s)) {
                say(m.manifest.name + ": \"" + s.name + "\" changes at the next start.");
            }
        }
    }
    for (const auto& [name, reason] : changed_) {
        say(reason);
    }
    return r;
}

void Loader::NoteChanged(std::string_view name, std::string reason) {
    const std::lock_guard lock(mutex_);
    if (reason.empty()) {
        changed_.erase(std::string(name));  // back as it was at the start
    } else {
        changed_[std::string(name)] = std::move(reason);
    }
}

bool Loader::HostValuesSet() const {
    const std::lock_guard lock(mutex_);
    return host_values_.has_value();
}

std::optional<std::string> Loader::HostValue(std::string_view id, std::string_view key) const {
    const std::lock_guard lock(mutex_);
    if (!host_values_) return std::nullopt;
    const auto it = host_values_->find(std::string(id) + "\n" + std::string(key));
    if (it == host_values_->end()) return std::nullopt;
    return it->second;
}

std::vector<Mod> Loader::CodeToLoad() const {
    const std::lock_guard lock(mutex_);
    std::vector<Mod> out;
    for (const Mod* m : InOrder(mods_, state_)) {
        if (!m->code.empty() && Wanted(*m, state_) && skipped_.count(m->name) == 0) {
            out.push_back(*m);
        }
    }
    return out;
}

void Loader::NoteCode(std::string_view name, std::string problem) {
    const std::lock_guard lock(mutex_);
    code_now_[std::string(name)] = std::move(problem);
}

void Loader::CodeStarting(std::string_view name) {
    if (!WriteStarting(root_, Starting{hooks_.pid, std::string(name)})) {
        Say("could not write " + ToUtf8(root_ / kStartingFile) + ": a mod that crashes at its start is not skipped");
    }
}

void Loader::CodeStarted() {
    ClearStarting(root_);
}

std::vector<std::string> Loader::PollEdits() {
    std::vector<std::string> lines;
    if (!v4_ || p4_.edits == nullptr) {
        return lines;
    }
    bool again = p4_.edits->TakeChanged();
    const std::vector<CoopModsEdits::Result> results = p4_.edits->TakeResults();
    std::vector<std::string> problems;
    {
        const std::lock_guard lock(mutex_);
        lines = std::move(page_lines_);
        page_lines_.clear();
        const auto name_of = [&](const std::string& id) {
            for (const auto& [n, i] : ids_) {
                if (i == id) {
                    return n;
                }
            }
            return id;
        };
        for (const CoopModsEdits::Result& r : results) {
            again = true;   // (every answer: the rows show profile.json as it is now, made or not)
            if (!r.ok) {   // (an AskOn the window did not make: the row is profile.json's again)
                asked_.erase(std::remove_if(asked_.begin(), asked_.end(),
                                            [&](const std::pair<std::string, bool>& a) {
                                                return std::find(r.ids.begin(), r.ids.end(), IdOf(a.first)) != r.ids.end();
                                            }),
                             asked_.end());
            }
            if (r.ok) {
                read_only_.clear();
            } else if (r.why == "refused") {
                lines.emplace_back("This mod cannot be switched off");
            } else if (r.why == "unknown_mod") {
                lines.emplace_back("This mod is no longer installed");
            } else if (r.why == CoopModsEdits::kNoAnswer) {
                lines.emplace_back("No answer from Squadala's window");
            } else if (r.why == CoopModsEdits::kOldWindow) {
                lines.emplace_back(kOldWindowLine);
            } else if (r.why == "bad request" || r.why == "bad_edit") {
                lines.push_back("Squadala's window did not take the change (" + r.why + ")");
            } else {
                // (state().why when mods-host cannot change the list now, e.g. a safe start: read-only until an
                // answer is ok, design 2.9 (f))
                read_only_ = r.why.empty() || r.why == "read_only" || r.why == "closed" ? "Mods cannot be changed now"
                                                                                       : r.why;
                lines.push_back(read_only_);
            }
            if (!r.skipped.empty()) {
                std::string names;
                for (const std::string& id : r.skipped) {
                    names += (names.empty() ? "" : ", ") + name_of(id);
                }
                lines.push_back("Left as they were: " + names + " (required / no longer installed)");
            }
        }
        if (again) {
            ReadProfileLocked(&problems);
        }
    }
    for (const std::string& p : problems) {
        Say(p);
    }
    return lines;
}

void Loader::SetWhenWindow(std::vector<std::pair<std::string, bool>> names_on) {
    const std::lock_guard lock(mutex_);
    for (auto& n : names_on) {
        when_window_.push_back(std::move(n));
    }
}

void Loader::AddPageLine(std::string line) {
    const std::lock_guard lock(mutex_);
    page_lines_.push_back(std::move(line));
}

void Loader::SetWhenWindowIds(std::vector<std::pair<std::string, bool>> ids_on, std::function<void(bool ok)> done) {
    if (ids_on.empty()) {
        return;
    }
    const std::lock_guard lock(mutex_);
    when_ids_.push_back(WhenIds{std::move(ids_on), std::move(done), 0});
}

void Loader::Tick() {
    if (!v4_ || p4_.edits == nullptr) {
        return;
    }
    // (answers first: a done one's callback runs with no lock held)
    std::vector<std::pair<std::function<void(bool)>, bool>> answered;
    std::vector<std::size_t> unsent;
    std::vector<std::pair<std::string, bool>> send;
    {
        const std::lock_guard lock(mutex_);
        for (auto it = when_ids_.begin(); it != when_ids_.end();) {
            if (it->seq == 0) {
                // (a module-only row has no Longshot entry: never asked for, design-v4-kit-mods R2; nothing left to
                // ask: done at once)
                auto& ids = it->ids_on;
                ids.erase(std::remove_if(ids.begin(), ids.end(),
                                         [&](const std::pair<std::string, bool>& p) { return ModuleOnlyIdLocked(p.first); }),
                          ids.end());
                if (ids.empty()) {
                    answered.emplace_back(std::move(it->done), true);
                    it = when_ids_.erase(it);
                    continue;
                }
            }
            if (it->seq != 0) {
                if (auto r = p4_.edits->TakeWatched(it->seq)) {
                    answered.emplace_back(std::move(it->done), r->ok);
                    it = when_ids_.erase(it);
                    continue;
                }
            }
            ++it;
        }
        if (list_ok_ && p4_.edits->CapsMods()) {
            for (const auto& [name, on] : when_window_) {
                if (const Mod* m = Find(name); m != nullptr && ModuleOnlyLocked(*m)) continue;   // (no Longshot row)
                send.emplace_back(IdOf(name), on);
            }
            when_window_.clear();
            for (std::size_t i = 0; i < when_ids_.size(); ++i) {
                if (when_ids_[i].seq == 0) unsent.push_back(i);
            }
        }
    }
    for (auto& [done, ok] : answered) {
        if (done) done(ok);
    }
    if (!send.empty()) {
        p4_.edits->SetMods(send);
    }
    for (const std::size_t i : unsent) {
        std::vector<std::pair<std::string, bool>> ids;
        {
            const std::lock_guard lock(mutex_);
            if (i >= when_ids_.size() || when_ids_[i].seq != 0) continue;
            ids = when_ids_[i].ids_on;
        }
        const std::uint64_t seq = p4_.edits->SetMods(ids, true);
        const std::lock_guard lock(mutex_);
        when_ids_[i].seq = seq;
    }
}

std::vector<Mod> Loader::Mods() const {
    const std::lock_guard lock(mutex_);
    return mods_;
}

State Loader::Current() const {
    const std::lock_guard lock(mutex_);
    return state_;
}

}  // namespace CoopMods
