// coop_rando.h: the rules first, then Rando, which acts on them with one
// worker thread at a time.
#include "coop_rando.h"

#include "coop/protocol/mod_world.hpp"
#include "coop_pickups.h"
#include "coop_rando_modes.h"
#include "coop_child_env.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <chrono>
#include <cwchar>
#include <fstream>
#include <iterator>
#include <sstream>
#include <system_error>
#include <thread>
#include <utility>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <fcntl.h>
#include <signal.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>

#include <thread>

extern char** environ;
#endif

namespace CoopRando {

namespace fs = std::filesystem;

namespace {

std::string ReadLine(const fs::path& file) {
    std::ifstream in(file, std::ios::binary);
    std::string line;
    std::getline(in, line);
    while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) {
        line.pop_back();
    }
    return line;
}

std::string ReadAll(const fs::path& file) {
    std::ifstream in(file, std::ios::binary);
    std::ostringstream out;
    out << in.rdbuf();
    return out.str();
}

bool WriteText(const fs::path& file, const std::string& text) {
    std::ofstream out(file, std::ios::binary | std::ios::trunc);
    return static_cast<bool>(out << text) && static_cast<bool>(out.flush());
}

// The file's text, or "" when it cannot be read (a missing file: the caller writes it).
std::string ReadFileText(const fs::path& file) {
    std::ifstream in(file, std::ios::binary);
    if (!in) {
        return {};
    }
    return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

bool IsSeedFolder(std::string_view name) {
    return name.size() > std::string_view(kSeedPrefix).size() && name.rfind(kSeedPrefix, 0) == 0 &&
           name.find('/') == std::string_view::npos;
}

const CoopMods::Row* RowOf(const std::vector<CoopMods::Row>& rows, std::string_view name) {
    for (const CoopMods::Row& r : rows) {
        if (CoopMods::NameSame(r.name, name)) return &r;
    }
    return nullptr;
}

std::string Quote(const std::string& arg) {
    // CommandLineToArgvW: backslashes count only before a quote.
    if (!arg.empty() && arg.find_first_of(" \t\"") == std::string::npos) {
        return arg;
    }
    std::string out = "\"";
    std::size_t slashes = 0;
    for (const char c : arg) {
        if (c == '\\') {
            ++slashes;
            continue;
        }
        if (c == '"') {
            out.append(slashes * 2 + 1, '\\');
        } else {
            out.append(slashes, '\\');
        }
        slashes = 0;
        out += c;
    }
    out.append(slashes * 2, '\\');
    out += '"';
    return out;
}

}  // namespace

// Each choice is {"value", "name", "name_zh-Hans", "name_zh-Hant"}: the value is
// what OOTRR is given and what the folder is named after; the names are what the Mods
// tab shows, the loader picking the one for the player's language (TextIn in
// coop_mod_library.cpp). A preset the installed OOTRR cannot build is not offered, so
// its line is left out here and the table's line for it is simply unused.
std::string PresetNames(const std::string& value) {
    // (nullptr: no zh name; we add no new zh strings, the loader then shows the English one)
    static constexpr const char* kValues[] = {"default", "races", "easy", "open_world", "keysanity", "full_shuffle", "open", "open_fast", "full_open", "dungeons_hard"};
    static constexpr const char* kNames[] = {"Default", "Races (pre-release ruleset)", "Easy", "Open world", "Keysanity", "Full shuffle", "Open areas", "Open areas, fast fortress", "Full shuffle (all open)", "Shuffled dungeons (hard)"};
    static constexpr const char* kNamesHans[] = {"默认", nullptr, "简单", "开放世界", "钥匙乱序", "完全乱序", "区域全开", "区域全开（速通要塞）", nullptr, nullptr};
    static constexpr const char* kNamesHant[] = {"預設", nullptr, "簡單", "開放世界", "鑰匙亂序", "完全亂序", "區域全開", "區域全開（速通要塞）", nullptr, nullptr};
    static_assert(std::size(kValues) == std::size(kPresets) && std::size(kNames) == std::size(kValues) &&
                  std::size(kNamesHans) == std::size(kValues) && std::size(kNamesHant) == std::size(kValues));
    for (std::size_t i = 0; i < std::size(kValues); ++i) {
        if (value == kValues[i]) {
            std::string out = "{\"value\": \"" + value + "\", \"name\": \"" + kNames[i] + "\"";
            if (kNamesHans[i]) out += ", \"name_zh-Hans\": \"" + std::string(kNamesHans[i]) + "\"";
            if (kNamesHant[i]) out += ", \"name_zh-Hant\": \"" + std::string(kNamesHant[i]) + "\"";
            out += "}";
            return out;
        }
    }
    return "\"" + value + "\"";
}

std::string ManifestText() { return ManifestText(std::vector<std::string>(std::begin(kPresets), std::end(kPresets))); }

std::string ManifestText(const std::vector<std::string>& offered) {
    std::string presets = PresetNames("default");
    for (const std::string& p : offered) {
        if (p != "default") presets += ", " + PresetNames(p);
    }
    return std::string(R"({
  "id": "oot-remake-randomizer",
  "name": "OoT Remake Randomizer",
  "name_zh-Hans": "OoT 重制版随机模式",
  "name_zh-Hant": "OoT 重製版隨機模式",
  "version": "1",
  "author": "OOTRR by REALAZK (GPL-3.0-or-later), run by the co-op mod loader",
  "author_zh-Hans": "OOTRR by REALAZK（GPL-3.0-or-later），由联机模组加载器运行",
  "author_zh-Hant": "OOTRR by REALAZK（GPL-3.0-or-later），由連線模組載入器執行",
  "description": "Shuffles chests, dungeon items and rewards (OOTRR). In co-op everyone plays the host's seed and every pickup is shared. A new seed needs a restart of the game, never a game build.",
  "description_zh-Hans": "打乱宝箱、迷宫道具和奖励（OOTRR）。联机时所有人玩房主的种子，拾取共享。换种子只需重启游戏，不用重新构建。",
  "description_zh-Hant": "打亂寶箱、迷宮道具和獎勵（OOTRR）。連線時所有人玩房主的種子，拾取共享。換種子只需重新啟動遊戲，不用重新建置。",
  "coop": "everyone",
  "settings": [
    {"key": "on", "name": "Randomizer", "type": "toggle", "shared": true, "restart": true,
     "name_zh-Hans": "随机模式", "name_zh-Hant": "隨機模式",
     "help": "On: the game plays a randomized seed (start a new save for it).",
     "help_zh-Hans": "开启：游戏按随机种子运行（需要开一个新存档）。",
     "help_zh-Hant": "開啟：遊戲按隨機種子執行（需要開一個新存檔）。"},
    {"key": "seed", "name": "Seed", "type": "text", "max_length": 63, "shared": true, "restart": true,
     "name_zh-Hans": "种子", "name_zh-Hant": "種子",
     "help": "Letters and digits. Empty: a new one is made. In co-op the host's seed is everyone's.",
     "help_zh-Hans": "字母和数字。留空：自动生成。联机时所有人用房主的种子。",
     "help_zh-Hant": "字母和數字。留空：自動產生。連線時所有人用房主的種子。"},
    {"key": "preset", "name": "Settings", "type": "choice", "choices": [)") +
           presets + R"(], "shared": true, "restart": true,
     "name_zh-Hans": "设定", "name_zh-Hant": "設定",
     "help": "OOTRR's presets: only the ones the installed OOTRR can build are offered.",
     "help_zh-Hans": "OOTRR 的预设：只列出已安装的 OOTRR 能构建的那些。",
     "help_zh-Hant": "OOTRR 的預設：只列出已安裝的 OOTRR 能建置的那些。"},
    {"key": "settings", "name": "Settings string", "type": "text", "max_length": )" +
           std::to_string(kSettingsMax) + R"(, "shared": true, "restart": true,
     "name_zh-Hans": "设定字符串", "name_zh-Hant": "設定字串",
     "help": "Optional: a settings string from OOTRR's own page (OOTRR1-...), used in place of Settings. In co-op the host's is everyone's.",
     "help_zh-Hans": "可选：OOTRR 官网的设定字符串（OOTRR1-...），代替上面的设定。联机时所有人用房主的。",
     "help_zh-Hant": "選填：OOTRR 官網的設定字串（OOTRR1-...），取代上面的設定。連線時所有人用房主的。"},
    {"key": "game_folder", "name": "Game folder", "type": "text", "max_length": 260,
     "name_zh-Hans": "游戏文件夹", "name_zh-Hant": "遊戲資料夾",
     "help": "Only for other game files (1.1.1, with Pack, Banc, Event and System), or a .nup/.nx file. Empty: the kit's own (romfs beside the game; on Longshot 4 your profile's game file).",
     "help_zh-Hans": "只在用别的游戏文件时填（1.1.1，含 Pack、Banc、Event 和 System）。留空：用工具包自带的（游戏旁边的 romfs）。",
     "help_zh-Hant": "只在用別的遊戲檔案時填（1.1.1，含 Pack、Banc、Event 和 System）。留空：用工具包自帶的（遊戲旁邊的 romfs）。"},
    {"key": "ootrr", "name": "OOTRR program", "type": "text", "max_length": 260,
     "name_zh-Hans": "OOTRR 程序", "name_zh-Hant": "OOTRR 程式",
     "help": "Only for another OOTRR. Empty: the one the kit brings (tools\\ootrr beside the game).",
     "help_zh-Hans": "只在用别的 OOTRR 时填。留空：用工具包自带的（游戏旁边的 tools\\ootrr）。",
     "help_zh-Hant": "只在用別的 OOTRR 時填。留空：用工具包自帶的（遊戲旁邊的 tools\\ootrr）。"}
  ]
}
)";
}

std::string SeedWord(std::string_view seed) {
    std::string out;
    for (const char c : seed) {
        const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' ||
                        c == '-';
        if (ok && out.size() < 63) out += c;
    }
    return out.empty() ? "seed" : out;
}

bool IsSettingsString(std::string_view text) {
    if (text.size() <= 5 || text.size() > kSettingsMax || text.substr(0, 5) != "OOTRR") return false;
    return std::all_of(text.begin(), text.end(), [](char c) {
        return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_';
    });
}

std::string SettingsString(std::string_view text) {
    const auto first = text.find_first_not_of(" \t\r\n");
    if (first == std::string_view::npos) return {};
    text = text.substr(first, text.find_last_not_of(" \t\r\n") - first + 1);
    return IsSettingsString(text) ? std::string(text) : std::string();
}

std::string SettingsName(std::string_view preset) {
    if (!IsSettingsString(preset)) return std::string(preset.empty() ? "default" : preset);
    return "settings " + std::string(preset.substr(0, 16)) + (preset.size() > 16 ? "..." : "");
}

std::vector<std::string> SettingsLogLines(std::string_view seed, std::string_view preset) {
    const std::string head = "seed " + SeedWord(seed) + " is made from the ";
    if (!IsSettingsString(preset)) return {head + "preset " + SettingsName(preset)};
    std::vector<std::string> lines;
    const std::size_t parts = (preset.size() + kSettingsLogPart - 1) / kSettingsLogPart;
    for (std::size_t i = 0; i < parts; ++i) {
        lines.push_back(head + "settings string" +
                        (parts > 1 ? " (" + std::to_string(i + 1) + "/" + std::to_string(parts) + ")" : "") + ": " +
                        std::string(preset.substr(i * kSettingsLogPart, kSettingsLogPart)));
    }
    return lines;
}

namespace {
std::string StringHash(std::string_view settings) {
    std::uint32_t hash = 0x811c9dc5u;  // FNV-1a
    for (const char c : settings) hash = (hash ^ static_cast<unsigned char>(c)) * 0x01000193u;
    char hex[9];
    std::snprintf(hex, sizeof hex, "%08x", static_cast<unsigned>(hash));
    return hex;
}
} // namespace

std::string FolderFor(std::string_view seed, std::string_view preset) {
    std::string out = std::string(kSeedPrefix) + SeedWord(seed);
    if (IsSettingsString(preset)) {
        out += "-s" + StringHash(preset);
    } else if (!preset.empty() && preset != "default") {
        out += "-" + std::string(preset);
        const std::string_view own = OwnPresetString(preset);
        if (!own.empty()) out += "-" + StringHash(own);  // a changed string is another world (FolderFor in the .h)
    }
    return out;
}

std::string NewSeed(std::uint64_t entropy) {
    static constexpr char kChars[] = "ABCDEFGHJKLMNPQRSTUVWXYZ23456789";  // no 0/O, 1/I
    std::string out;
    for (int i = 0; i < 8; ++i) {
        out += kChars[entropy % 32];
        entropy /= 32;
        entropy ^= entropy << 13;  // stays varied once the first bits are used
    }
    return out;
}

std::vector<Built> Scan(const fs::path& mods_root) {
    std::vector<Built> out;
    std::error_code ec;
    for (fs::directory_iterator it(mods_root, ec), end; !ec && it != end; it.increment(ec)) {
        const std::string name = CoopMods::ToUtf8(it->path().filename());
        if (!it->is_directory(ec) || !IsSeedFolder(name)) continue;
        const fs::path seed_file = it->path() / kSeedFile;
        if (!fs::is_regular_file(seed_file, ec)) continue;
        out.push_back({name, ReadLine(seed_file), ReadLine(it->path() / kPresetFile), ReadAll(it->path() / kTablesFile),
                       fs::is_regular_file(it->path() / kSettingsFile, ec), SeedMergedIn(mods_root, it->path())});
    }
    std::sort(out.begin(), out.end(), [](const Built& a, const Built& b) { return CoopMods::NameLess(a.name, b.name); });
    return out;
}

Plan Decide(const Want& want, const std::vector<Built>& built, const std::vector<CoopMods::Row>& rows,
            const std::optional<std::string>& tables, const std::optional<std::string>& inputs) {
    Plan plan;
    const auto switch_off_all_but = [&](std::string_view keep) {
        for (const CoopMods::Row& r : rows) {
            if (IsSeedFolder(r.name) && r.on && !CoopMods::NameSame(r.name, keep)) {
                plan.off.push_back(r.name);
            }
        }
    };
    // Row 145: a seed is switched off only when the player asked for it (our switch turned off, or another seed of
    // ours on), when our kit built it (a seed of ours left on, our switch off), or for a host's world (remembered and
    // switched on again alone). A seed folder put in by hand (no kPresetFile) stays as the Mods tab has it.
    const auto ours = [&](std::string_view name) {
        return std::any_of(built.begin(), built.end(),
                           [&](const Built& b) { return CoopMods::NameSame(b.name, name) && !b.preset.empty(); });
    };
    if (!want.on) {
        if (want.guest && want.hand_pending) {
            plan.why = "the host plays the seed " + want.host_hand + ": checking that yours is the same";
            return plan;  // nothing switched until the hash is known (Rando::Check runs again then)
        }
        if (want.guest || want.turned_off) {
            switch_off_all_but(want.guest ? want.keep : "");
            if (want.guest) plan.merge_seed = want.keep;
            if (want.guest && !want.keep.empty()) {
                // The host's hand-put seed, the same files here: it plays in the host's world (switched on when the
                // player had it off; first row, so its size table wins as on the host's).
                plan.remember = plan.off;
                const CoopMods::Row* row = RowOf(rows, want.keep);
                if (row != nullptr && !row->on) {
                    plan.on.push_back(row->name);
                    // Off by the player's choice (not by an earlier host's world, kHostOffFile): off again alone.
                    const auto same = [&](const std::string& n) { return CoopMods::NameSame(n, row->name); };
                    const bool was_on = std::any_of(want.restore.begin(), want.restore.end(), same);
                    if (!was_on) plan.remember_on.push_back(row->name);
                }
                plan.why = (want.run_same ? "the host's game plays the seed " : "the host plays the seed ") +
                           want.keep + ", the same as yours: it stays on";
                if (!plan.off.empty()) plan.why += " (your other seeds are switched off for its world)";
            } else if (want.guest) {
                plan.remember = plan.off;
                plan.why = "the host plays without the randomizer: your seeds are switched off for its world (they "
                           "are switched on again when you play alone)";
            } else {
                plan.forget = !want.restore.empty() || !want.host_on.empty();
                plan.why = "the randomizer is off: its seeds are switched off";
            }
        } else {
            for (const CoopMods::Row& r : rows) {
                if (IsSeedFolder(r.name) && r.on && ours(r.name)) plan.off.push_back(r.name);
            }
            for (const std::string& name : want.restore) {
                const CoopMods::Row* row = RowOf(rows, name);
                if (row != nullptr && !row->on && IsSeedFolder(row->name) && !ours(row->name)) {
                    plan.on.push_back(row->name);
                }
            }
            // A host's hand-put seed this game had off, switched on for the host's world: off again.
            for (const std::string& name : want.host_on) {
                const CoopMods::Row* row = RowOf(rows, name);
                if (row != nullptr && row->on && IsSeedFolder(row->name) && !ours(row->name) &&
                    std::find(plan.off.begin(), plan.off.end(), row->name) == plan.off.end()) {
                    plan.off.push_back(row->name);
                }
            }
            plan.forget = !want.restore.empty() || !want.host_on.empty();
            if (!plan.off.empty()) plan.why = "the randomizer is off: its seeds are switched off";
            if (!plan.on.empty()) {
                plan.why += std::string(plan.why.empty() ? "" : "; ") +
                            "back from the host's world: your seeds are switched on again";
            }
        }
        plan.what = plan.on.empty() && plan.off.empty() && !plan.forget ? Plan::Do::nothing : Plan::Do::use;
        return plan;
    }
    if (want.seed.empty()) {
        plan.why = "the randomizer waits for a seed";
        return plan;
    }
    const std::string preset = want.preset.empty() ? "default" : want.preset;
    plan.folder = FolderFor(want.seed, preset);
    plan.merge_seed = plan.folder;
    // fix-rando-old-seed-merge-0144 (row 1260: a preset changed, same seed word): every other seed folder goes off
    // before the build / refresh too, not only once the new seed is built and current. Left on, the old preset's folder
    // was in the merge beside the new one (both add the seed's saved values: "room twice", Character Select's and the
    // seed's values missing), and the new folder, not in the list yet, is on at the next start.
    switch_off_all_but(plan.folder);
    if (want.guest) {
        plan.remember = plan.off;  // the host's seed in its world; ours come back on alone
    } else {
        plan.forget = !want.restore.empty() || !want.host_on.empty();  // our switch picks the one seed now
    }
    const auto have = std::find_if(built.begin(), built.end(), [&](const Built& b) {
        return CoopMods::NameSame(b.name, plan.folder) && b.seed == SeedWord(want.seed) &&
               (b.preset.empty() ? "default" : b.preset) == preset;
    });
    if (have == built.end()) {
        plan.what = Plan::Do::build;
        plan.why = "seed " + SeedWord(want.seed) + " (" + SettingsName(preset) + ") is built now";
        return plan;
    }
    if (tables && !BuiltCurrent(*have, *tables, inputs)) {
        plan.what = Plan::Do::refresh;
        plan.why = "seed " + SeedWord(want.seed) + " (" + SettingsName(preset) +
                   ") is made again for the other mods' size tables (the co-op puppets')";
        return plan;
    }
    if (!have->shared_files) {
        // Built before seeds carried spoiler.txt and settings.txt: made again once (the same seed: OOTRR is
        // deterministic), which writes both. settings.txt is written by every build, so this does not repeat.
        plan.what = Plan::Do::refresh;
        plan.for_tables = false;
        plan.why =
            "seed " + SeedWord(want.seed) + " (" + SettingsName(preset) + ") gets its spoiler.txt and settings.txt";
        return plan;
    }
    // On, and the first row: its size table (which keeps the larger entry of every other mod) must win.
    // fix-rando-players-0142: the first of the rows that are on (a queued switch-on shows on), and the order only where
    // a move takes effect in this run (Want::can_move; Longshot 4 leaves it: the module and the kit's merge do not need
    // the seed first, and a plan for it never settled).
    const CoopMods::Row* row = RowOf(rows, plan.folder);
    const auto first_on = std::find_if(rows.begin(), rows.end(), [](const CoopMods::Row& r) { return r.on; });
    if (row == nullptr || !row->on ||
        (want.can_move && (first_on == rows.end() || !CoopMods::NameSame(first_on->name, plan.folder)))) {
        plan.on.push_back(plan.folder);
    }
    plan.what = plan.on.empty() && plan.off.empty() ? Plan::Do::nothing : Plan::Do::use;
    if (plan.what == Plan::Do::nothing && plan.forget) plan.what = Plan::Do::use;
    plan.why = !plan.on.empty() || !plan.off.empty()
                   ? "seed " + SeedWord(want.seed) + " (" + SettingsName(preset) + ") is switched on"
                   : "";
    return plan;
}

std::vector<std::string> GenerateArgs(const std::string& preset, const std::string& seed, const fs::path& seed_file,
                                      const fs::path& spoiler) {
    const std::string own = OwnPresetString(preset);
    std::vector<std::string> args = {"generate", !own.empty() ? own : preset.empty() ? "default" : preset, SeedWord(seed),
                                     CoopMods::ToUtf8(seed_file)};
    if (!spoiler.empty()) {
        args.push_back("--spoiler");
        args.push_back(CoopMods::ToUtf8(spoiler));
    }
    return args;
}

std::string SeedSettings(std::string_view text) {
    // {"format": "ootrr-seed", ..., "settings": "OOTRR1-...", ...}: the key at the top level, before "placements".
    const auto key = text.find("\"settings\"");
    if (key == std::string_view::npos) return {};
    auto at = text.find_first_not_of(" \t\r\n", key + 10);
    if (at == std::string_view::npos || text[at] != ':') return {};
    at = text.find_first_not_of(" \t\r\n", at + 1);
    if (at == std::string_view::npos || text[at] != '"') return {};
    const auto end = text.find('"', at + 1);
    if (end == std::string_view::npos) return {};
    return SettingsString(text.substr(at + 1, end - at - 1));
}

bool SeedSilverRupees(std::string_view text) {
    // {"placements": {"Bottom of the Well Basement Silver Rupee Ladders Top": "Silver Rupee (Bottom of the Well
    // Basement)", ...}}: only shuffle_silver_rupees places the item (a location such as "Shadow Temple Early Silver
    // Rupee Chest" is in every seed, never inside quotes right after "Silver Rupee (").
    return text.find("\"Silver Rupee (") != std::string_view::npos;
}

bool HuntAlone(std::string_view settings) {
    const CoopRandoModes::Hunt hunt = CoopRandoModes::HuntOf(settings);
    return hunt.read && hunt.on && !hunt.ganon;
}

bool SeedShops(std::string_view text) {
    // {"format": "ootrr-seed", ..., "shops": {"KF Shop Right Side Top Left": {...}, ...}, ...} (slots named by their place
    // on the shelf since OOTRR 0.9.0, "KF Shop Item 1" ... before; only the object is read) (OOTRR settings/seed.rs shops_json,
    // written only when a slot is placed). The first "shops" key followed by ':' and an object.
    for (auto key = text.find("\"shops\""); key != std::string_view::npos; key = text.find("\"shops\"", key + 7)) {
        auto at = text.find_first_not_of(" \t\r\n", key + 7);
        if (at == std::string_view::npos || text[at] != ':') continue;
        at = text.find_first_not_of(" \t\r\n", at + 1);
        if (at == std::string_view::npos || text[at] != '{') return false;
        at = text.find_first_not_of(" \t\r\n", at + 1);
        return at != std::string_view::npos && text[at] == '"';
    }
    return false;
}

bool SeedTradeShuffle(std::string_view text) {
    // In the first "placements" object (as SeedPlacement), a value that is an adult trade item after the Pocket Egg
    // (OOTRR 0.9.0 open_world/trade_shuffle.rs ORDER; the egg itself is never in the pool: the Pocket Cucco stands in).
    static constexpr std::string_view kTrade[] = {"\"Pocket Cucco\"", "\"Cojiro\"",       "\"Odd Mushroom\"", "\"Odd Potion\"",
                                                  "\"Poachers Saw\"", "\"Broken Sword\"", "\"Prescription\"",
                                                  "\"Eyeball Frog\"", "\"Eyedrops\"",     "\"Claim Check\""};
    for (auto key = text.find("\"placements\""); key != std::string_view::npos;
         key = text.find("\"placements\"", key + 12)) {
        auto at = text.find_first_not_of(" \t\r\n", key + 12);
        if (at == std::string_view::npos || text[at] != ':') continue;
        at = text.find_first_not_of(" \t\r\n", at + 1);
        if (at == std::string_view::npos || text[at] != '{') return false;
        const auto end = text.find('}', at);  // the values are plain strings: no nested object
        const std::string_view body = text.substr(at, end == std::string_view::npos ? std::string_view::npos : end - at);
        for (const std::string_view item : kTrade) {
            for (auto v = body.find(item); v != std::string_view::npos; v = body.find(item, v + item.size())) {
                const auto colon = body.find_last_not_of(" \t\r\n", v - 1);  // v > 0: body starts with '{'
                if (colon != std::string_view::npos && body[colon] == ':') return true;  // a value, not a key
            }
        }
        return false;
    }
    return false;
}

bool SeedTokensOffSkulltulas(std::string_view text) {
    // In the first "placements" object (as SeedPlacement), each value "Gold Skulltula Token" and its key before it.
    static constexpr std::string_view kToken = "\"Gold Skulltula Token\"";
    for (auto key = text.find("\"placements\""); key != std::string_view::npos;
         key = text.find("\"placements\"", key + 12)) {
        auto at = text.find_first_not_of(" \t\r\n", key + 12);
        if (at == std::string_view::npos || text[at] != ':') continue;
        at = text.find_first_not_of(" \t\r\n", at + 1);
        if (at == std::string_view::npos || text[at] != '{') return false;
        const auto end = text.find('}', at);
        const std::string_view body = text.substr(at, end == std::string_view::npos ? std::string_view::npos : end - at);
        for (auto v = body.find(kToken); v != std::string_view::npos; v = body.find(kToken, v + kToken.size())) {
            const auto colon = body.find_last_not_of(" \t\r\n", v - 1);
            if (colon == std::string_view::npos || body[colon] != ':') continue;  // a key, not a value
            const auto close = body.find_last_not_of(" \t\r\n", colon - 1);
            if (close == std::string_view::npos || body[close] != '"') continue;
            const auto open = body.rfind('"', close - 1);
            if (open == std::string_view::npos) continue;
            const std::string_view location = body.substr(open + 1, close - open - 1);
            // OOTRR data/locations.json kind "gs": 96 names, each with "GS " or ending in " GS" ("SFM GS").
            if (location.find("GS ") == std::string_view::npos && !location.ends_with(" GS")) return true;
        }
        return false;
    }
    return false;
}

std::optional<std::string> SeedPlacement(std::string_view text, std::string_view location) {
    // {"format": "ootrr-seed", ..., "placements": {"KF Midos Top Left Chest": "Bow", ...}, ...}: the first
    // "placements" key followed by ':' and an object, then the location's key in it (names hold no quotes).
    for (auto key = text.find("\"placements\""); key != std::string_view::npos;
         key = text.find("\"placements\"", key + 12)) {
        auto at = text.find_first_not_of(" \t\r\n", key + 12);
        if (at == std::string_view::npos || text[at] != ':') continue;
        at = text.find_first_not_of(" \t\r\n", at + 1);
        if (at == std::string_view::npos || text[at] != '{') return std::nullopt;
        const auto end = text.find('}', at);  // the values are plain strings: no nested object
        const std::string_view body = text.substr(at, end == std::string_view::npos ? std::string_view::npos : end - at);
        const std::string quoted = "\"" + std::string(location) + "\"";
        for (auto k = body.find(quoted); k != std::string_view::npos; k = body.find(quoted, k + 1)) {
            const auto prev = body.find_last_not_of(" \t\r\n", k - 1);  // k > 0: body starts with '{'
            if (prev == std::string_view::npos || (body[prev] != '{' && body[prev] != ',')) continue;  // a value
            auto v = body.find_first_not_of(" \t\r\n", k + quoted.size());
            if (v == std::string_view::npos || body[v] != ':') continue;
            v = body.find_first_not_of(" \t\r\n", v + 1);
            if (v == std::string_view::npos || body[v] != '"') return std::nullopt;
            std::string item;
            for (std::size_t i = v + 1; i < body.size(); ++i) {
                if (body[i] == '"') return item;
                if (body[i] == '\\' && i + 1 < body.size()) ++i;
                item += body[i];
            }
            return std::nullopt;
        }
        return std::nullopt;
    }
    return std::nullopt;
}

fs::path ExtraBehaviors(const fs::path& ootrr) {
    const fs::path dir = ootrr.parent_path() / "extra-behaviors";
    std::error_code ec;
    for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
        const fs::path name = it->path().filename();
        std::error_code fec;
        if (name.extension() == ".json" && name != "fight_cards.json" && name != "multiplayer.schema.json" &&
            it->is_regular_file(fec)) {
            return dir;
        }
    }
    return {};
}

std::vector<std::string> BuildArgs(const fs::path& seed_file, const fs::path& game_folder, const fs::path& mods_root,
                                   const std::string& folder, const fs::path& extra) {
    std::vector<std::string> args{"build", CoopMods::ToUtf8(seed_file), CoopMods::ToUtf8(game_folder),
                                  CoopMods::ToUtf8(mods_root), folder, "--host", "hookshot"};
    if (!extra.empty()) args.insert(args.end(), {"--extra-behaviors", CoopMods::ToUtf8(extra)});
    return args;
}

std::vector<fs::path> OtherSizeTables(const fs::path& mods_root, const std::vector<CoopMods::Row>& rows) {
    std::vector<fs::path> out;
    std::error_code ec;
    fs::recursive_directory_iterator it(mods_root, ec), end;
    for (; !ec && it != end; it.increment(ec)) {
        if (std::error_code dec; !it->is_directory(dec)) continue;
        const std::string name = CoopMods::ToUtf8(it->path().filename());
        const bool top = it.depth() == 0;
        if (name.empty() || name[0] == '-' || name[0] == '_' || it.depth() > 3 ||
            (top && (CoopMods::NameSame(name, kFolder) || IsSeedFolder(name)))) {
            it.disable_recursion_pending();
            continue;
        }
        if (top) {
            const CoopMods::Row* row = RowOf(rows, name);
            if (row != nullptr && !row->on) {
                it.disable_recursion_pending();
                continue;
            }
        }
        if (name != "romfs") continue;
        it.disable_recursion_pending();  // (a mod's own files: no mod inside)
        std::error_code fec;
        for (fs::directory_iterator files(it->path() / "System" / "Resource", fec), last; !fec && files != last;
             files.increment(fec)) {
            const fs::directory_entry& f = *files;
            const std::string file = CoopMods::ToUtf8(f.path().filename());
            const std::string_view tail = ".rsizetable.zs";
            if (f.is_regular_file(fec) && file.size() > tail.size() &&
                file.compare(file.size() - tail.size(), tail.size(), tail) == 0) {
                out.push_back(f.path());
            }
        }
    }
    return out;
}

int StageSizeTables(const fs::path& mods_root, const std::vector<CoopMods::Row>& rows, const fs::path& stage) {
    int count = 0;
    std::vector<fs::path> tables = OtherSizeTables(mods_root, rows);
    const std::vector<fs::path> merged = MergedSeedTables(mods_root, rows);  // (the kit's raised entries: kept)
    tables.insert(tables.end(), merged.begin(), merged.end());
    for (const fs::path& table : tables) {
        const fs::path to = stage / std::to_string(count) / "romfs" / "System" / "Resource" / table.filename();
        std::error_code cec;
        fs::create_directories(to.parent_path(), cec);
        if (cec || !fs::copy_file(table, to, fs::copy_options::overwrite_existing, cec)) return -1;
        ++count;
    }
    return count;
}

namespace {
bool HasSizeTable(const fs::path& mod) {
    std::error_code ec;
    for (fs::directory_iterator files(mod / "romfs" / "System" / "Resource", ec), last; !ec && files != last;
         files.increment(ec)) {
        const std::string file = CoopMods::ToUtf8(files->path().filename());
        const std::string_view tail = ".rsizetable.zs";
        if (std::error_code fec; files->is_regular_file(fec) && file.size() > tail.size() &&
                                 file.compare(file.size() - tail.size(), tail.size(), tail) == 0) {
            return true;
        }
    }
    return false;
}

// A mod name cut for a chat line (a folder name can be long).
std::string ShortName(std::string_view mod) {
    constexpr std::size_t kMost = 48;
    if (mod.size() <= kMost) return std::string(mod);
    std::size_t cut = kMost;
    while (cut > 0 && (static_cast<unsigned char>(mod[cut]) & 0xC0) == 0x80) --cut;  // a whole UTF-8 character
    return std::string(mod.substr(0, cut)) + "...";
}
}  // namespace

std::string Fnv64Hex(std::string_view bytes) {
    std::uint64_t h = 0xcbf29ce484222325ull;
    for (const char c : bytes) h = (h ^ static_cast<unsigned char>(c)) * 0x100000001b3ull;
    char out[17];
    std::snprintf(out, sizeof out, "%016llx", static_cast<unsigned long long>(h));
    return out;
}

std::string HandPlaying(const std::vector<Built>& built, const std::vector<CoopMods::Row>& rows) {
    for (const CoopMods::Row& r : rows) {
        if (!IsSeedFolder(r.name) || !r.on_now) continue;
        const bool ours = std::any_of(built.begin(), built.end(), [&](const Built& b) {
            return CoopMods::NameSame(b.name, r.name) && !b.preset.empty();
        });
        return ours ? std::string() : r.name;  // the first row wins: the seed this run plays
    }
    return {};
}

std::string HandSeedValue(std::string_view hash, std::string_view folder) {
    if (hash.size() != 16 || !IsSeedFolder(folder)) return {};
    std::string value = std::string(hash) + " " + std::string(folder);
    return value.size() <= 256 ? value : std::string();  // (MOD_SETTINGS' value limit)
}

bool ParseHandSeed(std::string_view value, std::string* hash, std::string* folder) {
    if (value.size() < 18 || value[16] != ' ') return false;
    const std::string_view h = value.substr(0, 16), f = value.substr(17);
    if (h.find_first_not_of("0123456789abcdef") != std::string_view::npos || !IsSeedFolder(f) ||
        f.find_first_of("\\:") != std::string_view::npos || f == "." || f == "..") {
        return false;
    }
    if (hash != nullptr) *hash = std::string(h);
    if (folder != nullptr) *folder = std::string(f);
    return true;
}

namespace {
// The mod's own copy of a file merge_tables.py rewrote in the mod (size table, actor rows, saved values, archive), kept
// beside with a stamp whose second line `out <file path under the mods folder> <length> <FNV-1a 64>` names the file it
// wrote. The kept copy counts only while that line names the file now: a seed built again in the same folder leaves the
// old copy and stamp behind, and the new file is the seed. A `prev <file path> <length> <FNV-1a 64>` line (after `out`)
// names the file the stamp replaced when that was the kit's own earlier output; a merge that stopped after its stamp
// leaves that file live and `out` naming one never written, so either line counts. Same rule as merge_tables.py
// stamp_names. Empty path: use the file itself.
fs::path KeptCopyUnder(const fs::path& mods_root, const fs::path& live, const fs::path& kept, const fs::path& stamp) {
    std::error_code ec;
    if (!fs::is_regular_file(kept, ec)) return {};
    std::ifstream in(stamp, std::ios::binary);
    std::string head, line;
    if (!in || !std::getline(in, head)) return {};
    std::vector<std::string> lines;  // the stamp's lines after the head, `out` first
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        lines.push_back(line);
    }
    if (lines.empty()) return {};
    const std::string now = TablesStamp(mods_root, {live});  // "coop-tables 1\n<path> <length> <hash>\n"
    const std::size_t at = now.find('\n');
    const std::size_t end = now.find('\n', at + 1);
    if (at == std::string::npos || end == std::string::npos) return {};
    const std::string file = now.substr(at + 1, end - at - 1);
    if (lines[0] == "out " + file) return kept;
    for (std::size_t i = 1; i < lines.size(); ++i) {
        if (lines[i] == "prev " + file) return kept;
    }
    return {};
}

fs::path KeptCopy(const fs::path& folder, const fs::path& live, const fs::path& kept, const fs::path& stamp) {
    return KeptCopyUnder(folder.parent_path(), live, kept, stamp);
}
}  // namespace

namespace {
// The mod's own copy of a file merge_tables.py merged other mods' rows, saved values or archive members into (kept
// under `folder`, KeptCopy), else empty. `rel`: the file's romfs path (lower case, '/'); `rel_path`: the same as found.
fs::path KitKeptCopy(const fs::path& folder, const fs::path& file, const fs::path& rel_path, const std::string& rel) {
    const fs::path name = file.filename();
    // Each only while its stamp names the file now (KeptCopy); the stamps are `<kept file>.txt`.
    const auto per_file = [&](const fs::path& kept) {
        fs::path stamp = kept;
        return KeptCopy(folder, file, kept, stamp += ".txt");
    };
    if (rel.rfind("rsdb/", 0) == 0 && rel.find('/', 5) == std::string::npos) {
        if (fs::path kept = per_file(folder / "_coop-rows" / name); !kept.empty()) return kept;
    }
    if (rel.rfind("gamedata/", 0) == 0 && rel.find('/', 9) == std::string::npos) {
        if (fs::path kept = per_file(folder / "_coop-gamedata" / name); !kept.empty()) {
            return kept;  // (player report 206: other mods' saved values merged in)
        }
    }
    return per_file(folder / "_coop-archives" / rel_path);  // (the pack's or another mod's archive members merged in)
}

bool IsSizeTablePath(std::string_view rel) {
    constexpr std::string_view dir = "system/resource/";
    return rel.substr(0, dir.size()) == dir && rel.find('/', dir.size()) == std::string_view::npos;
}
}  // namespace

namespace {
std::string LengthHash(const fs::path& file);   // (TablesStamp's line tail)
}  // namespace

std::string SeedMergedIn(const fs::path& mods_root, const fs::path& seed_folder) {
    const fs::path keep = seed_folder / kSizeTableKeep;
    const fs::path stamp = keep / kSizeTableStamp;
    std::error_code ec;
    for (fs::directory_iterator f(seed_folder / "romfs" / "System" / "Resource", ec), end; !ec && f != end;
         f.increment(ec)) {
        const std::string file = CoopMods::ToUtf8(f->path().filename());
        const std::string_view tail = ".rsizetable.zs";
        std::error_code rec;
        if (!f->is_regular_file(rec) || file.size() <= tail.size() ||
            file.compare(file.size() - tail.size(), tail.size(), tail) != 0) {
            continue;
        }
        if (KeptCopyUnder(mods_root, f->path(), keep / f->path().filename(), stamp).empty()) continue;
        std::vector<std::string> lines;
        std::istringstream text(ReadAll(stamp));
        for (std::string line; std::getline(text, line);) {
            if (!line.empty() && line.back() == '\r') line.pop_back();
            if (line.rfind("in ", 0) == 0) lines.push_back(line.substr(3) + "\n");
        }
        if (lines.empty()) return {};  // (fit_in_place: only raised, nothing merged in)
        std::sort(lines.begin(), lines.end());
        std::string out = "coop-tables 1\n";
        for (const std::string& l : lines) out += l;
        return out;  // (one stamp per seed: the table it names)
    }
    return {};
}

std::string MergeInputs(const fs::path& mods_root, const std::vector<fs::path>& tables) {
    std::vector<std::string> lines;
    for (const fs::path& table : tables) {
        // <mod>/romfs/System/Resource/<file>: the mod's kept copy while its stamp names the table (original_table)
        const fs::path mod = table.parent_path().parent_path().parent_path().parent_path();
        const fs::path keep = mod / kSizeTableKeep;
        fs::path source = KeptCopyUnder(mods_root, table, keep / table.filename(), keep / kSizeTableStamp);
        if (source.empty()) source = table;
        // (the table's own name, the length and hash of the copy it was read from)
        lines.push_back(CoopMods::ToUtf8(table.lexically_relative(mods_root)) + LengthHash(source));
    }
    std::sort(lines.begin(), lines.end());
    std::string out = "coop-tables 1\n";
    for (const std::string& l : lines) out += l;
    return out;
}

bool BuiltCurrent(const Built& built, const std::string& tables, const std::optional<std::string>& inputs) {
    if (built.tables == tables) return true;
    if (inputs.has_value() && built.tables == *inputs) return true;   // (stamped as the tables shipped: MergeInputs)
    return inputs.has_value() && !built.merged_in.empty() && built.merged_in == *inputs;
}

std::vector<fs::path> MergedSeedTables(const fs::path& mods_root, const std::vector<CoopMods::Row>& rows) {
    std::vector<fs::path> out;
    std::error_code ec;
    for (fs::directory_iterator d(mods_root, ec), last; !ec && d != last; d.increment(ec)) {
        std::error_code dec;
        if (!d->is_directory(dec)) continue;
        const std::string name = CoopMods::ToUtf8(d->path().filename());
        if (!IsSeedFolder(name)) continue;
        if (const CoopMods::Row* row = RowOf(rows, name); row != nullptr && !row->on) continue;
        const fs::path keep = d->path() / kSizeTableKeep;
        std::error_code fec;
        for (fs::directory_iterator f(d->path() / "romfs" / "System" / "Resource", fec), end; !fec && f != end;
             f.increment(fec)) {
            const std::string file = CoopMods::ToUtf8(f->path().filename());
            const std::string_view tail = ".rsizetable.zs";
            std::error_code rec;
            if (!f->is_regular_file(rec) || file.size() <= tail.size() ||
                file.compare(file.size() - tail.size(), tail.size(), tail) != 0) {
                continue;
            }
            // merge_tables.py's own output (its stamp's `out`/`prev` names this file now): it holds every entry the
            // kit's merge raised (merge_one / fit_in_place: archive members, rows, saved values, menus)
            if (!KeptCopy(d->path(), f->path(), keep / f->path().filename(), keep / kSizeTableStamp).empty()) {
                out.push_back(f->path());
            }
        }
    }
    std::sort(out.begin(), out.end());
    return out;
}

bool IsCharacterSelectFolder(std::string_view name) {
    std::string lower(name);
    std::transform(lower.begin(), lower.end(), lower.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return lower.find("character select") != std::string::npos;
}

bool IsCharacterSelectMod(const fs::path& folder) {
    std::error_code ec;
    return IsCharacterSelectFolder(CoopMods::ToUtf8(folder.filename())) ||
           fs::is_regular_file(folder / "characters.json", ec) || fs::is_regular_file(folder / "coop-charsel.txt", ec);
}

bool IsLookFile(std::string_view key) {
    for (const std::string_view dir : {"tex/", "model/", "phive/cloth/", "sound/"}) {
        if (key.substr(0, dir.size()) == dir) return true;
    }
    return false;
}

namespace {
// The two Link models the kit's start gives co-op's own tunic names in every mod that ships one (merge_tables.py
// SELF_MODELS, merge_self_models).
constexpr const char* kSelfModels[] = {"Model/Player_Child.Player_Child.bfres.zs",
                                       "Model/Player_Adult.Player_Adult.bfres.zs"};

// Whether `folder`'s Link models count by its own kept copies. Not a seed's: its hash gates who joins (a seed hashed
// another way than an older game's is refused), so it stays as it was. Not Character Select's: no look file counts.
bool KeepsSelfModels(const fs::path& folder) {
    return !IsSeedFolder(CoopMods::ToUtf8(folder.filename())) && !IsCharacterSelectMod(folder);
}

// The mod's own Link model where the kit rewrote it (_coop-models, KeptCopyUnder's stamp rule), else empty. The stamp
// names the file from the mods folder, which is one to four folders up (merge_tables.py MAX_DEPTH: contents/<title
// id>/<mod>), so each is asked; its length and hash must be the file's all the same.
fs::path KeptSelfModel(const fs::path& folder, const fs::path& file, const fs::path& rel_path, const std::string& key) {
    const bool one = std::any_of(std::begin(kSelfModels), std::end(kSelfModels), [&](std::string_view model) {
        return std::equal(model.begin(), model.end(), key.begin(), key.end(), [](unsigned char a, unsigned char b) {
            return std::tolower(a) == b;
        });
    });
    if (!one) return {};
    const fs::path kept = folder / "_coop-models" / rel_path;
    std::error_code ec;
    if (!fs::is_regular_file(kept, ec)) return {};
    fs::path stamp = kept;
    stamp += ".txt";
    fs::path root = folder.parent_path();
    for (int up = 0; up < 4 && !root.empty(); ++up) {
        if (fs::path own = KeptCopyUnder(root, file, kept, stamp); !own.empty()) return own;
        const fs::path parent = root.parent_path();
        if (parent == root) break;
        root = parent;
    }
    return {};
}
}  // namespace

std::uint8_t ShareHashWay(const fs::path& folder_in) {
    fs::path folder = folder_in;
    if (!folder.has_filename()) folder = folder.parent_path();  // (a trailing separator)
    if (!KeepsSelfModels(folder)) return coop::protocol::kHashWay;
    for (const char* model : kSelfModels) {
        std::error_code ec;
        if (fs::is_regular_file(folder / "romfs" / model, ec)) return coop::protocol::kHashWayModels;
    }
    return coop::protocol::kHashWay;
}

std::optional<fs::path> ShareStandIn(const fs::path& folder_in, const fs::path& file, const std::string& key) {
    if (IsSizeTablePath(key) && key.find(".rsizetable") != std::string::npos) return std::nullopt;
    fs::path folder = folder_in;
    if (!folder.has_filename()) folder = folder.parent_path();  // (a trailing separator)
    if (IsLookFile(key) && IsCharacterSelectMod(folder)) return std::nullopt;
    const fs::path rel_path = file.lexically_relative(folder / "romfs");
    if (rel_path.empty() || rel_path.begin()->string() == "..") return file;  // (not under its romfs)
    if (fs::path kept = KitKeptCopy(folder, file, rel_path, key); !kept.empty()) return kept;
    if (KeepsSelfModels(folder)) {
        if (fs::path kept = KeptSelfModel(folder, file, rel_path, key); !kept.empty()) return kept;
    }
    return file;
}

std::string SeedFilesHash(const fs::path& folder_in, const std::function<bool()>* stop) {
    fs::path folder = folder_in;
    if (!folder.has_filename()) folder = folder.parent_path();  // (a trailing separator)
    // path (lower case, '/') -> the file whose bytes stand for it
    std::vector<std::pair<std::string, fs::path>> files;
    std::error_code ec;
    const fs::path romfs = folder / "romfs";
    for (fs::recursive_directory_iterator it(romfs, ec), end; !ec && it != end; it.increment(ec)) {
        if (!it->is_regular_file(ec)) continue;
        const fs::path rel_path = it->path().lexically_relative(romfs);
        std::string rel = CoopMods::ToUtf8(rel_path);
        std::replace(rel.begin(), rel.end(), '\\', '/');
        std::transform(rel.begin(), rel.end(), rel.begin(),
                       [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        fs::path from = it->path();
        // The kit's start rewrites these in the mod whose tables win and keeps the mod's own beside (merge_tables.py).
        // The size table's stamp is one for the mod (KeptCopy).
        fs::path kept_copy;
        if (IsSizeTablePath(rel)) {
            kept_copy = KeptCopy(folder, it->path(), folder / "_coop-size-table" / it->path().filename(),
                                 folder / "_coop-size-table" / "merged.txt");
        } else {
            kept_copy = KitKeptCopy(folder, it->path(), rel_path, rel);
        }
        if (!kept_copy.empty()) from = kept_copy;
        ec.clear();
        files.emplace_back(std::move(rel), std::move(from));
    }
    if (ec || files.empty()) return {};
    std::sort(files.begin(), files.end());
    std::uint64_t h = 0xcbf29ce484222325ull;
    const auto mix = [&h](const char* data, std::size_t n) {
        for (std::size_t i = 0; i < n; ++i) h = (h ^ static_cast<unsigned char>(data[i])) * 0x100000001b3ull;
    };
    std::vector<char> buffer(1 << 20);
    for (const auto& [rel, from] : files) {
        if (stop != nullptr && *stop && (*stop)()) return {};
        mix(rel.c_str(), rel.size() + 1);  // with its 0: a path is never the start of the bytes
        std::ifstream in(from, std::ios::binary);
        if (!in) return {};
        std::uint64_t size = 0;
        while (in) {
            in.read(buffer.data(), static_cast<std::streamsize>(buffer.size()));
            const auto got = static_cast<std::size_t>(in.gcount());
            mix(buffer.data(), got);
            size += got;
            if (got == 0) break;
        }
        if (in.bad()) return {};
        for (int i = 0; i < 8; ++i) {
            const char byte = static_cast<char>((size >> (8 * i)) & 0xff);
            mix(&byte, 1);
        }
    }
    char out[17];
    std::snprintf(out, sizeof out, "%016llx", static_cast<unsigned long long>(h));
    return out;
}

std::string HandLine(HandMatch match, std::string_view folder, bool restart) {
    const std::string f(folder);
    switch (match) {
    case HandMatch::same:
        return "Randomizer: the host plays the seed " + f + ", and yours is the same: it stays on" +
               (restart ? ". RESTART the game now and start a NEW save to play it" : "");
    case HandMatch::missing:
        return "Randomizer: the host plays the seed " + f + ", which you don't have: you play the base game's chests. "
               "To play it, copy the host's " + f + " folder into your mods, then restart";
    case HandMatch::different:
        break;
    }
    return "Randomizer: the host plays the seed " + f + ", and yours is not the same as the host's: it is switched off "
           "for this world (the base game's chests). To play it, delete your " + f + " folder, copy the host's in, then "
           "restart";
}

std::string HandTellLine(HandMatch match, std::string_view folder) {
    return ChatSafe("[randomizer] I play without your seed " + std::string(folder) +
                        (match == HandMatch::missing ? ": I don't have it" : ": mine is not the same as yours"),
                    kTellChars);
}

bool MergedByKit(const fs::path& mods_root, std::string_view mod, std::string* rule) {
    const fs::path folder = mods_root / CoopMods::FromUtf8(std::string(mod));
    std::string version, table, table_hash, pack_hash, why = "merged";  // (no rule line: a kit before 0.11.3)
    for (const std::string& line : LastLines(ReadAll(folder / kMergedFile), static_cast<std::size_t>(-1))) {
        std::istringstream words(line);
        std::string key;
        words >> key;
        if (key == "coop-merged") words >> version;
        else if (key == "table") words >> table >> table_hash;
        else if (key == "pack") words >> pack_hash;
        else if (key == "rule") words >> why;
    }
    if (why != "merged" && why != "contains") return false;
    if (version != "1" || table.empty() || table_hash.size() != 16 || pack_hash.size() != 16) return false;
    if (table.find_first_of("/\\") != std::string::npos || table == "." || table == "..") return false;
    const fs::path in_mod = folder / "romfs" / "System" / "Resource" / CoopMods::FromUtf8(table);
    const fs::path in_pack =
        mods_root / CoopMods::FromUtf8(CoopProfileMods::PackName()) / "romfs" / "System" / "Resource" / CoopMods::FromUtf8(table);
    std::error_code ec;
    if (!fs::is_regular_file(in_mod, ec) || !fs::is_regular_file(in_pack, ec)) return false;
    if (Fnv64Hex(ReadAll(in_mod)) != table_hash || Fnv64Hex(ReadAll(in_pack)) != pack_hash) return false;
    if (rule != nullptr) *rule = why;
    return true;
}

namespace {
// The game writes a nested folder's name with '\' (patch 0011 counts it as '/'; the pack is one).
std::string Slashed(std::string name) {
    std::replace(name.begin(), name.end(), '\\', '/');
    return name;
}

// The mod whose copy of a file the game reads, among the mods `has_file` holds for; "" when none sorts over the pack.
template <typename Has>
std::string WinnerOf(const std::vector<CoopMods::Row>& rows, const std::vector<std::string>* indexed, Has has_file) {
    std::string winner;
    if (indexed != nullptr) {
        // The game's own indexing order (coop-mods.applied): the Mods list's rows from the last to the first, under
        // them the mods it does not name (a mod dropped in since; the pack, never listed) by name. The last one wins.
        for (auto it = indexed->rbegin(); it != indexed->rend() && winner.empty(); ++it) {
            if (has_file(*it)) winner = *it;
        }
    } else {
        // Hookshot's order: by name, case folded, the last wins; the pack is a mod of its own in it.
        const auto folded = [](std::string_view s) {
            std::string out(s);
            for (char& c : out) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            return out;
        };
        std::string best = "contents/0400486024dec000/coop-puppet";
        for (const CoopMods::Row& r : rows) {
            if (!r.on_now || !has_file(r.name)) continue;
            if (const std::string f = folded(r.name); f > best) {
                best = f;
                winner = r.name;
            }
        }
    }
    return winner;
}
}  // namespace

bool SeedTableWins(const fs::path& mods_root, const std::vector<CoopMods::Row>& rows,
                   const std::vector<std::string>* indexed, std::string_view seed, std::string* winner) {
    const std::string w = WinnerOf(rows, indexed, [&](const std::string& name) {
        return HasSizeTable(mods_root / CoopMods::FromUtf8(Slashed(name)));
    });
    if (winner != nullptr) *winner = Slashed(w);
    return !w.empty() && CoopMods::NameSame(Slashed(w), seed);
}

std::optional<std::string> OutsideSizeTable(const fs::path& mods_root, const std::vector<CoopMods::Row>& rows,
                                            const std::vector<std::string>* indexed, std::string* merged, std::string* rule) {
    const std::string winner = WinnerOf(rows, indexed, [&](const std::string& name) {
        return HasSizeTable(mods_root / CoopMods::FromUtf8(Slashed(name)));
    });
    // A seed of ours is built beside every other mod's table (StageSizeTables); one put in by hand (no kPresetFile)
    // was not, so it counts as any other mod's table.
    std::error_code pec;
    const bool our_seed = IsSeedFolder(winner) &&
                          fs::is_regular_file(mods_root / CoopMods::FromUtf8(winner) / kPresetFile, pec);
    if (winner.empty() || CoopMods::NameSame(Slashed(winner), CoopProfileMods::PackName()) || our_seed ||
        CoopMods::NameSame(winner, kFolder)) {
        return std::nullopt;
    }
    if (MergedByKit(mods_root, winner, rule)) {
        if (merged != nullptr) *merged = winner;
        return std::nullopt;
    }
    return winner;
}

bool GatesPuppetCreate(std::string_view table) {
    // (by the name before ".Product": a mod's copy may carry another game version's number)
    for (const std::string_view name : {"ActorInfo.", "GameActorInfo."}) {
        if (table.substr(0, name.size()) == name) return true;
    }
    return false;
}

std::vector<std::string> PackActorTables(const fs::path& mods_root) {
    std::vector<std::string> out;
    std::error_code ec;
    for (fs::directory_iterator files(mods_root / CoopMods::FromUtf8(CoopProfileMods::PackName()) / "romfs" / "RSDB", ec), last;
         !ec && files != last; files.increment(ec)) {
        const std::string file = CoopMods::ToUtf8(files->path().filename());
        const std::string_view tail = ".rstbl.byml.zs";
        if (std::error_code fec; files->is_regular_file(fec) && file.size() > tail.size() &&
                                 file.compare(file.size() - tail.size(), tail.size(), tail) == 0 &&
                                 GatesPuppetCreate(file)) {
            out.push_back(file);
        }
    }
    std::sort(out.begin(), out.end());
    return out;
}

std::string RowsNotMergedWhy(const fs::path& mods_root, std::string_view mod, std::string_view table) {
    const fs::path folder = mods_root / CoopMods::FromUtf8(Slashed(std::string(mod)));
    std::error_code fec;
    if (!fs::is_regular_file(folder / kRowsFile, fec)) {
        return std::string("no ") + kRowsFile + " from the kit's start for it";
    }
    const std::vector<std::string> lines = LastLines(ReadAll(folder / kRowsFile), static_cast<std::size_t>(-1));
    if (lines.empty() || lines.front() != "coop-rows 1") {
        return std::string("its ") + kRowsFile + " is not one the kit's start wrote";
    }
    for (const std::string& line : lines) {
        std::istringstream words(line);
        std::string key, name, table_hash, pack_hash;
        words >> key >> name >> table_hash >> pack_hash;
        if (key != "table" || name != table || table_hash.size() != 16 || pack_hash.size() != 16) continue;
        const fs::path in_mod = folder / "romfs" / "RSDB" / CoopMods::FromUtf8(name);
        const fs::path in_pack =
            mods_root / CoopMods::FromUtf8(CoopProfileMods::PackName()) / "romfs" / "RSDB" / CoopMods::FromUtf8(name);
        std::error_code ec;
        if (!fs::is_regular_file(in_mod, ec)) return "the mod's table is gone since the kit's merge";
        if (!fs::is_regular_file(in_pack, ec)) return "the puppet pack's copy is gone since the kit's merge";
        if (Fnv64Hex(ReadAll(in_mod)) != table_hash) {
            return std::string("its ") + kRowsFile + " names other bytes of the table: it changed after the kit's merge";
        }
        if (Fnv64Hex(ReadAll(in_pack)) != pack_hash) {
            return std::string("its ") + kRowsFile +
                   " names another puppet pack's copy: the pack changed after the kit's merge (the next start merges again)";
        }
        return "";
    }
    return std::string("its ") + kRowsFile + " has no line for this table";
}

bool RowsMergedByKit(const fs::path& mods_root, std::string_view mod, std::string_view table) {
    return RowsNotMergedWhy(mods_root, mod, table).empty();
}

std::optional<std::pair<std::string, std::string>> OutsideActorRows(const fs::path& mods_root,
                                                                    const std::vector<CoopMods::Row>& rows,
                                                                    const std::vector<std::string>* indexed,
                                                                    std::string* why) {
    // (the game indexes no pack this run: off in the list, or not in it; no merge gives a table rows of a pack the game
    // does not load, so that is the cause to say, not the mark)
    const bool pack_indexed =
        indexed == nullptr || std::any_of(indexed->begin(), indexed->end(), [](const std::string& n) {
            return CoopMods::NameSame(Slashed(n), CoopProfileMods::PackName());
        });
    for (const std::string& table : PackActorTables(mods_root)) {
        const std::string winner = WinnerOf(rows, indexed, [&](const std::string& name) {
            std::error_code ec;
            return fs::is_regular_file(
                mods_root / CoopMods::FromUtf8(Slashed(name)) / "romfs" / "RSDB" / CoopMods::FromUtf8(table), ec);
        });
        if (winner.empty() || CoopMods::NameSame(Slashed(winner), CoopProfileMods::PackName())) continue;
        std::string missing = RowsNotMergedWhy(mods_root, winner, table);
        if (missing.empty()) continue;
        if (why != nullptr) {
            *why = pack_indexed ? std::move(missing)
                                : "the co-op puppet pack (" + CoopProfileMods::PackName() +
                                      ") is not in this run's mods list: off, or not listed";
        }
        return std::make_pair(winner, table);
    }
    return std::nullopt;
}

namespace {
// A mod folder's copy of the menus' layout archive, as found (romfs/UI/Layout2Archive/Common.Product.*.blarc.zs: the
// number in the name is the game version's); empty when it has none.
fs::path LayoutArchive(const fs::path& folder) {
    std::error_code ec;
    for (fs::directory_iterator f(folder / "romfs" / "UI" / "Layout2Archive", ec), last; !ec && f != last;
         f.increment(ec)) {
        std::string name = CoopMods::ToUtf8(f->path().filename());
        for (char& c : name) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        constexpr std::string_view head = "common.product.", tail = ".blarc.zs";
        std::error_code fec;
        if (name.size() > head.size() + tail.size() && name.compare(0, head.size(), head) == 0 &&
            name.compare(name.size() - tail.size(), tail.size(), tail) == 0 && f->is_regular_file(fec)) {
            return f->path();
        }
    }
    return {};
}
}  // namespace

std::optional<std::string> OutsideLayouts(const fs::path& mods_root, const std::vector<CoopMods::Row>& rows,
                                          const std::vector<std::string>* indexed, CharactersCode code) {
    if (code == CharactersCode::none) return std::nullopt;
    const auto folder_of = [&](const std::string& name) { return mods_root / CoopMods::FromUtf8(Slashed(name)); };
    const auto own = [&](const std::string& name) {   // (the mod whose code makes the page)
        return code == CharactersCode::pack ? CoopMods::NameSame(Slashed(name), CoopProfileMods::PackName())
                                            : IsCharacterSelectMod(folder_of(name));
    };
    const std::string winner =
        WinnerOf(rows, indexed, [&](const std::string& name) { return !LayoutArchive(folder_of(name)).empty(); });
    if (winner.empty() || own(winner)) return std::nullopt;   // (none over the pack's or the game's own; or the page's)
    // The page's mod has no copy among the mods the game reads: its screens are not in the game either, no page.
    const bool there =
        code == CharactersCode::pack
            ? !LayoutArchive(mods_root / CoopMods::FromUtf8(CoopProfileMods::PackName())).empty()
            : !WinnerOf(rows, indexed, [&](const std::string& name) {
                   return own(name) && !LayoutArchive(folder_of(name)).empty();
               }).empty();
    if (!there) return std::nullopt;
    const fs::path folder = folder_of(winner), file = LayoutArchive(folder);
    const fs::path rel_path = fs::path("UI") / "Layout2Archive" / file.filename();
    std::string rel = CoopMods::ToUtf8(rel_path);
    std::replace(rel.begin(), rel.end(), '\\', '/');
    for (char& c : rel) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    if (!KitKeptCopy(folder, file, rel_path, rel).empty()) return std::nullopt;   // (the kit merged every mod's in)
    return winner;
}

namespace {
// The kit's stamp for the layout archive `file` (folder / "romfs" / rel_path) says co-op's - menu tabs are in it: its
// `out` line names the file as it is now and it has the line `tabs co-op` (merge_tables.py STAMP_TABS). A `prev` file
// (a merge that stopped) is not promised to have them.
bool StampHasTabs(const fs::path& mods_root, const fs::path& folder, const fs::path& file, const fs::path& rel_path) {
    fs::path stamp = folder / "_coop-archives" / rel_path;
    std::ifstream in(stamp += ".txt", std::ios::binary);
    std::string line;
    if (!in || !std::getline(in, line)) return false;
    bool tabs = false, now = false;
    const std::string live = TablesStamp(mods_root, {file});  // "coop-tables 1\n<path> <length> <hash>\n"
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line == "tabs co-op") tabs = true;
        if (line.rfind("out ", 0) == 0 && live.find("\n" + line.substr(4) + "\n") != std::string::npos) now = true;
    }
    return tabs && now;
}

// The puppet pack's coop_puppet.json says its own strip has the tabs ("minus_tabs": true, build.py). An older pack does
// not say: false.
bool PackHasTabs(const fs::path& folder) {
    std::ifstream in(folder / "coop_puppet.json", std::ios::binary);
    const std::string text{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
    constexpr std::string_view key = "\"minus_tabs\"";
    std::size_t at = text.find(key);
    if (at == std::string::npos) return false;
    at = text.find_first_not_of(" \t\r\n:", at + key.size());
    return at != std::string::npos && text.compare(at, 4, "true") == 0;
}
}  // namespace

std::optional<std::string> LayoutsWithOurs(const fs::path& mods_root, const std::vector<CoopMods::Row>& rows,
                                           const std::vector<std::string>* indexed, CharactersCode code) {
    if (code == CharactersCode::none) return std::nullopt;
    const auto folder_of = [&](const std::string& name) { return mods_root / CoopMods::FromUtf8(Slashed(name)); };
    const std::string winner =
        WinnerOf(rows, indexed, [&](const std::string& name) { return !LayoutArchive(folder_of(name)).empty(); });
    if (winner.empty()) return std::nullopt;
    const fs::path folder = folder_of(winner), file = LayoutArchive(folder);
    const fs::path rel_path = fs::path("UI") / "Layout2Archive" / file.filename();
    // (the stamp's path is from the mods folder: the pack's own folder can be two levels down, contents/<title id>)
    const fs::path kept = folder / "_coop-archives" / rel_path;
    fs::path stamp = kept;
    const bool merged = !KeptCopyUnder(mods_root, file, kept, stamp += ".txt").empty();
    const bool pack = CoopMods::NameSame(Slashed(winner), CoopProfileMods::PackName());
    if (merged ? StampHasTabs(mods_root, folder, file, rel_path) : pack && PackHasTabs(folder)) return winner;
    return std::nullopt;   // (another mod's own, or no tabs known in it: nothing is expected, the page is not held)
}

std::optional<std::string> MenuWithoutPage(const fs::path& mods_root, const std::vector<CoopMods::Row>& rows,
                                           const std::vector<std::string>* indexed, CharactersCode code) {
    if (code == CharactersCode::none) return std::nullopt;
    const auto file_of = [&](const std::string& name) {
        return mods_root / CoopMods::FromUtf8(Slashed(name)) / "romfs" / "Sequence" / "MinusMenu.module.ainb";
    };
    std::string winner = WinnerOf(rows, indexed, [&](const std::string& name) {
        std::error_code ec;
        return fs::is_regular_file(file_of(name), ec);
    });
    if (winner.empty()) return std::nullopt;
    std::ifstream in(file_of(winner), std::ios::binary);
    if (!in) return std::nullopt;
    const std::string bytes{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
    if (bytes.find("CharacterMenu.module") != std::string::npos) return std::nullopt;
    return winner;
}

std::string MenuWithoutPageLine(std::string_view mod) {
    return "Co-op: the Characters page is held. The mod \"" + ShortName(mod) +
           "\" has its own - menu, without the way to that page, so opening it would lock the menu. Close the game and "
           "start it with Start Squadala (it merges them).";
}

std::string LayoutsLine(std::string_view mod) {
    return "Co-op: the Characters page is held. The mod \"" + ShortName(mod) +
           "\" has its own menu layouts, without the page's, so opening it would crash the game. Close the game and "
           "start it with Start Squadala (it merges them in).";
}

namespace {
// Every file kept under `keep` (but the stamps, *.txt) back over the same path under `to_root`; the kept folder goes.
bool PutBackKeptTree(const fs::path& keep, const fs::path& to_root) {
    std::error_code ec;
    if (!fs::is_directory(keep, ec)) return true;
    for (fs::recursive_directory_iterator f(keep, ec), last; !ec && f != last; f.increment(ec)) {
        std::error_code fec;
        if (!f->is_regular_file(fec) || f->path().extension() == ".txt") continue;
        if (!fs::copy_file(f->path(), to_root / f->path().lexically_relative(keep),
                           fs::copy_options::overwrite_existing, fec)) {
            return false;  // (the kept folder stays: the kit's next start sorts it out)
        }
    }
    fs::remove_all(keep, ec);
    return true;
}
}  // namespace

int PutBackKeptRows(const fs::path& folder) {
    int back = 0;
    // Player report 206: the kit merges other mods' saved values and archive members into a seed too
    // (merge_tables.py GAMEDATA_KEEP, MEMBERS_KEEP); their sizes were in the table just replaced as well.
    if (!PutBackKeptTree(folder / "_coop-gamedata", folder / "romfs" / "GameData") ||
        !PutBackKeptTree(folder / "_coop-archives", folder / "romfs")) {
        return -1;
    }
    const fs::path keep = folder / "_coop-rows";  // (merge_tables.py ROWS_KEEP)
    std::error_code ec;
    if (!fs::is_directory(keep, ec)) return 0;
    for (fs::directory_iterator f(keep, ec), last; !ec && f != last; f.increment(ec)) {
        const std::string name = CoopMods::ToUtf8(f->path().filename());
        const std::string_view tail = ".rstbl.byml.zs";
        if (name.size() <= tail.size() || name.compare(name.size() - tail.size(), tail.size(), tail) != 0) continue;
        std::error_code cec;
        if (!fs::copy_file(f->path(), folder / "romfs" / "RSDB" / f->path().filename(),
                           fs::copy_options::overwrite_existing, cec)) {
            return -1;  // (the kept folder stays: the kit's next start sorts it out)
        }
        ++back;
    }
    fs::remove(folder / kRowsFile, ec);
    fs::remove_all(keep, ec);
    return back;
}

bool RefreshKeepsMerged(const std::vector<fs::path>& merged, const fs::path& folder, const std::vector<fs::path>& changed) {
    if (changed.empty()) return false;
    for (const fs::path& file : changed) {
        const fs::path live = folder / "romfs" / "System" / "Resource" / file.filename();
        if (std::find(merged.begin(), merged.end(), live) == merged.end()) return false;
    }
    return true;
}

std::string RowsLine(std::string_view mod, std::string_view table) {
    const std::string_view name = table.substr(0, std::min(table.find(".Product"), table.size()));
    return "Co-op: the mod \"" + ShortName(mod) + "\" has its own " + std::string(name) +
           " table, without the puppet pack's rows, so the game can't make the other players' bodies (they show as "
           "fairies). Start the game with Start Squadala (it merges the rows in), or turn the mod off.";
}

std::string OutsideLine(std::string_view mod) {
    return "Randomizer: \"" + ShortName(mod) +
           "\" is a mod with its own size table (e.g. a randomizer seed from OOTRR's site): other players can't be "
           "shown. Make the seed in Mods > OoT Remake Randomizer > Settings, or turn this mod off.";
}

std::string OutsideTellLine(std::string_view mod) {
    std::string line = "[randomizer] my mod \"" + ShortName(mod) +
                       "\" has its own size table (e.g. a seed from OOTRR's site): I can't see the others. Make the "
                       "seed in Mods > OoT Remake Randomizer > Settings.";
    if (line.size() > kTellChars) {
        std::size_t cut = kTellChars;
        while (cut > 0 && (static_cast<unsigned char>(line[cut]) & 0xC0) == 0x80) --cut;
        line.resize(cut);
    }
    return line;
}

namespace {
// " <length> <FNV-1a 64, 16 lower-case hex>\n" of a file's bytes, " unreadable\n" when it cannot be read.
std::string LengthHash(const fs::path& file) {
    std::ifstream in(file, std::ios::binary);
    if (!in) return " unreadable\n";
    std::uint64_t hash = 0xcbf29ce484222325ull, length = 0;  // FNV-1a
    char buffer[1 << 16];
    while (in.read(buffer, sizeof buffer) || in.gcount() > 0) {
        for (std::streamsize i = 0; i < in.gcount(); ++i) {
            hash = (hash ^ static_cast<unsigned char>(buffer[i])) * 0x100000001b3ull;
        }
        length += static_cast<std::uint64_t>(in.gcount());
    }
    char tail[48];
    std::snprintf(tail, sizeof tail, " %llu %016llx\n", static_cast<unsigned long long>(length),
                  static_cast<unsigned long long>(hash));
    return tail;
}
}  // namespace

std::string TablesStamp(const fs::path& mods_root, const std::vector<fs::path>& tables) {
    std::vector<std::string> lines;
    for (const fs::path& table : tables) {
        lines.push_back(CoopMods::ToUtf8(table.lexically_relative(mods_root)) + LengthHash(table));
    }
    std::sort(lines.begin(), lines.end());
    std::string out = "coop-tables 1\n";
    for (const std::string& l : lines) out += l;
    return out;
}

std::wstring CommandLine(const fs::path& program, const std::vector<std::string>& args) {
    // ToUtf8 writes '/': Windows paths back to '\' before quoting (a trailing '\' is doubled by Quote).
    const auto windows = [](std::string s) {
        std::replace(s.begin(), s.end(), '/', '\\');
        return s;
    };
    std::string line = Quote(windows(CoopMods::ToUtf8(program)));
    for (const std::string& a : args) {
        line += " " + Quote(windows(a));
    }
    return CoopMods::FromUtf8(line).wstring();
}

const char* OotrrName() {
#ifdef _WIN32
    return "ootrr.exe";
#else
    return "ootrr";
#endif
}

std::optional<fs::path> FindOotrr(const std::string& setting, const fs::path& game_dir, const fs::path& mods_root,
                                 const fs::path& squadala_home) {
    std::error_code ec;
    if (!setting.empty()) {
        const fs::path p = CoopMods::FromUtf8(setting);
        return fs::is_regular_file(p, ec) ? std::optional<fs::path>(p) : std::nullopt;
    }
    std::vector<fs::path> places{game_dir / "tools" / "ootrr" / OotrrName()};
    if (!squadala_home.empty()) places.push_back(squadala_home / "tools" / "ootrr" / OotrrName());
    places.push_back(mods_root / kFolder / OotrrName());
    for (const fs::path& p : places) {
        if (fs::is_regular_file(p, ec)) return p;
    }
    return std::nullopt;
}

std::string OotrrMissingText(const fs::path& game_dir, const fs::path& squadala_home) {
    const bool v4 = !squadala_home.empty();
    std::string why;
    {
        std::ifstream in((v4 ? squadala_home : game_dir) / "tools" / kOotrrStatusFile, std::ios::binary);
        std::getline(in, why);
    }
    while (!why.empty() && (why.back() == '\r' || why.back() == '\n' || why.back() == ' ')) why.pop_back();
    const std::string fix = v4 ? "close the game and start it with \"Start Squadala.bat\" (it sets the randomizer up "
                                 "again)"
                               : "close the game and run Update.bat in the kit folder (it sets the randomizer up again), "
                                 "or start the game with \"Start Squadala.bat\"";
    if (why.rfind("failed ", 0) == 0) {
        // (the kit's own words, e.g. "failed v0.7.3: ootrr.exe was removed right after it was unpacked (an antivirus
        // took it)"; cut so a damaged file cannot flood the tab)
        return "OOTRR (the randomizer the kit brings) is missing: the kit's last setup " + why.substr(0, 300) + ". " + fix;
    }
    return std::string("OOTRR (the randomizer the kit brings) is not in tools/ootrr ") +
           (v4 ? "in Squadala's folder: " : "beside the game: ") + fix;
}

std::optional<fs::path> FindGame(const std::string& setting, const fs::path& game_dir, const fs::path& game_file) {
    const auto game_files = [](const fs::path& p) {
        std::error_code ec;
        for (const char* part : {"Pack", "System"}) {
            if (!fs::is_directory(p / part, ec)) return false;
        }
        return true;
    };
    const auto is_file = [](const fs::path& p) {
        std::error_code ec;
        return fs::is_regular_file(p, ec);
    };
    // A game package OOTRR reads in place (game_input::check: a folder, a .nup or a .nx).
    const auto package = [&](const fs::path& p) {
        std::string ext = CoopMods::ToUtf8(p.extension());
        for (char& c : ext) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        return (ext == ".nup" || ext == ".nx") && is_file(p);
    };
    std::string where = setting;
    if (where.empty()) {
        const char* env = std::getenv("OOT_ROMFS");
        where = env != nullptr ? env : "";
    }
    if (!where.empty()) {
        // Named: that folder or none (a wrong setting is said, not passed over for another folder).
        const fs::path p = CoopMods::FromUtf8(where);
        return game_files(p) || package(p) ? std::optional<fs::path>(p) : std::nullopt;
    }
    // Longshot 4: the game Longshot itself builds from (the profile's .nup) comes before any romfs near the build
    // (review-design-v4-kit-mods-p2b B2). v3: no game file, so the order below is v3's own.
    if (!game_file.empty()) {
        if (is_file(game_file)) return game_file;
        // (fix-merge-game-files-unread-0152: a game built from an earlier kit's files is a folder with romfs and exefs)
        for (const fs::path& p : {game_file / "romfs", game_file}) {
            if (game_files(p)) return p;
        }
    }
    // The kit's own: Longshot's build unpacks the player's game beside the program (<game>\romfs).
    // (a builder's bin\ layout has the program one folder down: <game>\bin\longshot.exe, <game>\romfs)
    if (game_dir.empty()) return std::nullopt;
    for (const fs::path& p : {game_dir / "romfs", game_dir.parent_path() / "romfs"}) {
        if (game_files(p)) return p;
    }
    return std::nullopt;
}

std::string TellLine(std::string_view why) {
    std::string line = "[randomizer] I play without the host's seed: " + std::string(why);
    if (line.size() > kTellChars) {
        std::size_t cut = kTellChars;
        while (cut > 0 && (static_cast<unsigned char>(line[cut]) & 0xC0) == 0x80) --cut;  // a whole UTF-8 character
        line.resize(cut);
    }
    return line;
}

std::string NoSeedLine(std::string_view seed, std::string_view why) {
    return "Randomizer: NO SEED - you play the BASE GAME, not the host's seed " + SeedWord(seed) +
           " (other items in chests, bombs need the Goron Bracelet): " + std::string(why) +
           ". To fix: start the game again to try once more; if it still fails, ask the host for other Settings or "
           "send " + kLogFile + " with a report.";
}

std::vector<std::string> LastLines(std::string_view text, std::size_t n) {
    std::vector<std::string> all;
    std::size_t at = 0;
    while (at < text.size()) {
        std::size_t end = text.find('\n', at);
        if (end == std::string_view::npos) end = text.size();
        std::string line(text.substr(at, end - at));
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.find_first_not_of(" \t") != std::string::npos) all.push_back(std::move(line));
        at = end + 1;
    }
    if (all.size() > n) all.erase(all.begin(), all.end() - static_cast<std::ptrdiff_t>(n));
    return all;
}

std::vector<std::string> ErrorLines(std::string_view text, std::size_t n) {
    std::vector<std::string> out;
    for (std::string& line : LastLines(text, static_cast<std::size_t>(-1))) {
        std::string low = line;
        std::transform(low.begin(), low.end(), low.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        if (low.find("error") != std::string::npos || low.find("cannot") != std::string::npos ||
            low.find("can't") != std::string::npos || low.find("failed") != std::string::npos) {
            out.push_back(std::move(line));
            if (out.size() == n) break;
        }
    }
    return out.empty() ? LastLines(text, n) : out;
}

PresetCache ReadPresetCache(std::string_view text) {
    PresetCache c;
    for (const std::string& line : LastLines(text, static_cast<std::size_t>(-1))) {
        const auto sp = line.find(' ');
        if (sp == std::string::npos) continue;
        const std::string a = line.substr(0, sp), b = line.substr(sp + 1);
        if (a == "ootrr") c.key = b;
        else if (b == "ok" || b == "bad") c.ok[a] = b == "ok";
    }
    return c;
}

std::string PresetCacheText(const PresetCache& cache) {
    std::string out = "ootrr " + cache.key + "\n";
    for (const auto& [preset, ok] : cache.ok) out += preset + (ok ? " ok\n" : " bad\n");
    return out;
}

std::string OotrrKey(const fs::path& ootrr) {
    std::error_code ec;
    const auto size = fs::file_size(ootrr, ec);
    if (ec) return {};
    const auto when = fs::last_write_time(ootrr, ec);
    if (ec) return {};
    return std::to_string(size) + "-" + std::to_string(static_cast<long long>(when.time_since_epoch().count()));
}

std::string ChatSafe(std::string line, std::size_t max_chars) {
    // No control characters (a tab, a stray carriage return, escape codes): a space each.
    for (char& c : line) {
        if (static_cast<unsigned char>(c) < 0x20 || c == 0x7F) c = ' ';
    }
    // The user's profile folder: ...Users\<name>\ (either slash, any case) and /home/<name>/ become <user>.
    for (const std::string_view mark : {std::string_view("users"), std::string_view("home")}) {
        std::size_t from = 0;
        for (;;) {
            std::string low = line;
            std::transform(low.begin(), low.end(), low.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            const std::size_t at = low.find(mark, from);
            if (at == std::string::npos) break;
            const std::size_t name = at + mark.size() + 1;
            const auto sep = [](char c) { return c == '\\' || c == '/'; };
            const bool sep_before = at > 0 && sep(line[at - 1]);
            const bool sep_after = name - 1 < line.size() && sep(line[name - 1]);
            if (!sep_before || !sep_after || name >= line.size()) {
                from = at + 1;
                continue;
            }
            std::size_t end = name;
            while (end < line.size() && !sep(line[end]) && line[end] != '"') ++end;
            line.replace(name, end - name, "<user>");
            from = name + 6;
        }
    }
    if (line.size() > max_chars) {  // ("..." counts: at most max_chars bytes in all, as a chat line's limit wants)
        std::size_t cut = max_chars > 3 ? max_chars - 3 : 0;
        while (cut > 0 && (static_cast<unsigned char>(line[cut]) & 0xC0) == 0x80) --cut;  // a whole UTF-8 character
        line.resize(cut);
        line += std::string("...").substr(0, max_chars - cut < 3 ? max_chars - cut : 3);
    }
    return line;
}

std::string ExitText(int code, std::chrono::seconds limit) {
    if (code == kTimedOut) {
        const long long s = limit.count();
        return "ran longer than " + (s % 60 == 0 ? std::to_string(s / 60) + (s == 60 ? " minute" : " minutes")
                                                 : std::to_string(s) + " s");
    }
    if (code == kStopped) return "ended by the game's close";
    if (code == -1) return "did not start";
    return "exit " + std::to_string(code);
}

bool PresetRefused(int code, std::string_view output) {
    return code > 0 && output.find_first_not_of(" \t\r\n") != std::string_view::npos;
}

std::string ReadTail(const fs::path& file, std::size_t max_bytes) {
    std::ifstream in(file, std::ios::binary | std::ios::ate);
    if (!in) return {};
    const std::streamoff size = in.tellg();
    if (size < 0) return {};  // (tellg failed)
    const auto cap = static_cast<std::streamoff>(max_bytes);
    const std::streamoff from = size > cap ? size - cap : 0;
    in.seekg(from);
    std::string out(static_cast<std::size_t>(size - from), '\0');
    in.read(out.data(), static_cast<std::streamsize>(out.size()));
    out.resize(static_cast<std::size_t>(in.gcount()));
    return out;
}

std::string SeeLogLine(const std::string& head) {
    return head + ": see " + kLogFile + " in the game's mods folder, " + kFolder + " (the chat has its full path)";
}

std::string OotrrSaid(std::string_view output) {
    // An absolute path keeps its file name only: the folders name the player's disks and people.
    const auto short_paths = [](std::string line) {
        // (a profile folder's name first: cut at a space, "Users\John Smith" would leave it where no mask looks)
        line = ChatSafe(std::move(line), std::string::npos);
        const auto sep = [](char c) { return c == '\\' || c == '/'; };
        for (std::size_t i = 0; i < line.size(); ++i) {
            if (i > 0 && std::string_view(" '\"(=[").find(line[i - 1]) == std::string_view::npos) continue;
            const bool drive = i + 2 < line.size() && std::isalpha(static_cast<unsigned char>(line[i])) &&
                               line[i + 1] == ':' && sep(line[i + 2]);
            if (!drive && !sep(line[i])) continue;
            // (a quoted path may hold spaces: it ends at its quote)
            const char quote = i > 0 && (line[i - 1] == '\'' || line[i - 1] == '"') ? line[i - 1] : ' ';
            std::size_t end = line.find(quote, i);
            if (end == std::string::npos) end = line.size();
            std::size_t last = end;
            while (last > i && !sep(line[last - 1])) --last;
            line.replace(i, last - i, "<path>/");
            i += 6;
        }
        return line;
    };
    std::vector<std::string> lines = LastLines(output, static_cast<std::size_t>(-1));
    // (a Rust panic ends in a "note: run with RUST_BACKTRACE" hint: its message is the line before)
    std::erase_if(lines, [](const std::string& l) { return l.rfind("note: ", 0) == 0; });
    if (lines.empty()) return "it printed nothing";
    const std::string last = ChatSafe(short_paths(lines.back()), 110);
    for (const std::string& line : lines) {
        if (line.find("Error") == std::string::npos && line.find("error") == std::string::npos &&
            line.find("Traceback") == std::string::npos && line.find("panicked") == std::string::npos) {
            continue;
        }
        if (line == lines.back()) break;
        return ChatSafe(short_paths(line), 80) + " ... " + last;
    }
    return last;
}

std::string BuildFailureHint(std::string_view out) {
    if (out.find("the game folder has no") != std::string_view::npos) {
        return "your game files are not version 1.1.1 (co-op's game is update v131072): dump the game with that "
               "update and build the kit's game again (Build-Hookshot-Coop)";
    }
    if (out.find("Silver Rupee not found in the scenes") != std::string_view::npos) return kSilverRupeesLine;
    return {};
}

std::vector<std::string> MergeEnvironment(const std::vector<std::string>& base, const std::vector<std::string>& extra,
                                          bool fold_case) {
    const auto name_of = [&](const std::string& e) {
        const std::size_t eq = e.find('=', 1);  // (Windows' hidden "=C:=C:\\" entries start with '=')
        std::string n = e.substr(0, eq == std::string::npos ? e.size() : eq);
        if (fold_case) {
            std::transform(n.begin(), n.end(), n.begin(), [](unsigned char c) { return static_cast<char>(std::toupper(c)); });
        }
        return n;
    };
    std::vector<std::string> names;
    for (const std::string& e : extra) names.push_back(name_of(e));
    std::vector<std::string> out;
    for (const std::string& e : base) {
        if (std::find(names.begin(), names.end(), name_of(e)) == names.end()) out.push_back(e);
    }
    out.insert(out.end(), extra.begin(), extra.end());
    return out;
}

int RunProgram(const fs::path& program, const std::vector<std::string>& args, const fs::path& log_file,
               std::chrono::milliseconds limit, const std::atomic<bool>* stop, const fs::path& stdin_file,
               const std::vector<std::string>& env) {
#ifdef _WIN32
    const std::wstring command_line = CommandLine(program, args);
    SECURITY_ATTRIBUTES sa{sizeof sa, nullptr, TRUE};  // the child writes into it
    HANDLE log = CreateFileW(log_file.c_str(), FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa,
                             OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (log == INVALID_HANDLE_VALUE) {
        return -1;
    }
    // (a request file as stdin, inheritable as the log is: a file, never a pipe, design F1)
    HANDLE input = INVALID_HANDLE_VALUE;
    if (!stdin_file.empty()) {
        input = CreateFileW(stdin_file.c_str(), GENERIC_READ, FILE_SHARE_READ, &sa, OPEN_EXISTING,
                            FILE_ATTRIBUTE_NORMAL, nullptr);
        if (input == INVALID_HANDLE_VALUE) {
            CloseHandle(log);
            return -1;
        }
    }
    // (the child's own environment block: the game's copied with `env` in; the game's is never written, F3)
    std::wstring block;
    if (!env.empty()) {
        const auto wide = [](const std::string& s) {
            std::wstring w(static_cast<std::size_t>(MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0)), L'\0');
            if (!w.empty()) MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), w.data(), static_cast<int>(w.size()));
            return w;
        };
        const auto narrow = [](const wchar_t* w, std::size_t n) {
            std::string s(static_cast<std::size_t>(WideCharToMultiByte(CP_UTF8, 0, w, static_cast<int>(n), nullptr, 0, nullptr, nullptr)), '\0');
            if (!s.empty()) WideCharToMultiByte(CP_UTF8, 0, w, static_cast<int>(n), s.data(), static_cast<int>(s.size()), nullptr, nullptr);
            return s;
        };
        std::vector<std::string> base;
        if (wchar_t* all = GetEnvironmentStringsW()) {
            for (const wchar_t* p = all; *p != L'\0'; p += std::wcslen(p) + 1) base.push_back(narrow(p, std::wcslen(p)));
            FreeEnvironmentStringsW(all);
        }
        for (const std::string& e : MergeEnvironment(base, env, true)) {
            block += wide(e);
            block += L'\0';
        }
        block += L'\0';
    }
    STARTUPINFOW si{};
    si.cb = sizeof si;
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdInput = input;
    si.hStdOutput = log;
    si.hStdError = log;
    PROCESS_INFORMATION pi{};
    std::wstring line = command_line;  // CreateProcessW may write into it
    const DWORD flags = CREATE_NO_WINDOW | (block.empty() ? 0 : CREATE_UNICODE_ENVIRONMENT);
    const BOOL started = CreateProcessW(nullptr, line.data(), nullptr, nullptr, TRUE, flags,
                                        block.empty() ? nullptr : block.data(), nullptr, &si, &pi);
    CloseHandle(log);
    if (input != INVALID_HANDLE_VALUE) CloseHandle(input);
    if (!started) {
        return -1;
    }
    const auto until = std::chrono::steady_clock::now() + limit;
    bool ended = false;
    for (;;) {
        ended = WaitForSingleObject(pi.hProcess, 200) != WAIT_TIMEOUT;
        if (ended || (stop != nullptr && stop->load()) || std::chrono::steady_clock::now() >= until) {
            break;
        }
    }
    DWORD code = 1;
    if (!ended) {
        TerminateProcess(pi.hProcess, 1);
        WaitForSingleObject(pi.hProcess, 5000);
    } else {
        GetExitCodeProcess(pi.hProcess, &code);
    }
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    if (ended) return static_cast<int>(code);
    return stop != nullptr && stop->load() ? kStopped : kTimedOut;
#else
    const int log = open(log_file.c_str(), O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0644);
    if (log < 0) {
        return -1;
    }
    posix_spawn_file_actions_t actions;
    posix_spawn_file_actions_init(&actions);
    // (a request file as stdin in place of /dev/null: a file, never a pipe, design F1)
    const std::string input = stdin_file.empty() ? std::string("/dev/null") : stdin_file.string();
    posix_spawn_file_actions_addopen(&actions, 0, input.c_str(), O_RDONLY, 0);
    posix_spawn_file_actions_adddup2(&actions, log, 1);
    posix_spawn_file_actions_adddup2(&actions, log, 2);
    std::string path = program.string();
    std::vector<std::string> owned = args;
    std::vector<char*> argv;
    argv.push_back(path.data());
    for (std::string& a : owned) argv.push_back(a.data());
    argv.push_back(nullptr);
    pid_t pid = 0;
    // (the child's own environment: a copy of the game's with `env` in; the game's is never written, F3. The copy is a
    // helper's (coop_child_env.h, fix-linux-child-env-steam-0152): no Steam LD_PRELOAD, runtime LD_LIBRARY_PATH, PYTHON*)
    std::vector<std::string> child_env = CoopChildEnv::FromEnviron();
    if (!env.empty()) child_env = MergeEnvironment(child_env, env, false);
    std::vector<char*> envp;
    for (std::string& e : child_env) envp.push_back(e.data());
    envp.push_back(nullptr);
    const int spawned = posix_spawn(&pid, path.c_str(), &actions, nullptr, argv.data(), envp.data());
    posix_spawn_file_actions_destroy(&actions);
    close(log);
    if (spawned != 0) {
        return -1;
    }
    const auto until = std::chrono::steady_clock::now() + limit;
    int status = 0;
    for (;;) {
        const pid_t done = waitpid(pid, &status, WNOHANG);
        if (done == pid) {
            if (WIFEXITED(status)) return WEXITSTATUS(status);
            return 1;  // ended by a signal
        }
        if (done < 0 || (stop != nullptr && stop->load()) || std::chrono::steady_clock::now() >= until) {
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(200));
    }
    kill(pid, SIGKILL);
    waitpid(pid, &status, 0);
    return stop != nullptr && stop->load() ? kStopped : kTimedOut;
#endif
}

std::string SwitchLine(bool on) {
    return on ? "Randomizer on: keep the game open until this chat says the seed is ready, then restart it and "
                "start a new save"
              : "Randomizer off: restart the game to play without it";
}

// The switch's note when the seed it wants could not be made (row 643, Discord 12-10: "restart needed randomizer on"
// stayed while no seed was ever made): a restart does not help, the reason does.
std::string NoSeedNote(std::string_view why) {
    return "Randomizer on, but its seed could not be made, so a restart plays without it: " + std::string(why);
}

std::string ReadyLine(std::string_view seed) {
    return "Randomizer seed " + SeedWord(seed) +
           " is ready: RESET the game now (Mods tab: Reset game, or Gameplay: Restart) and start a NEW save (until then "
           "this game plays without it)";
}

std::string RefreshLine(std::string_view seed) {
    return "Randomizer seed " + SeedWord(seed) +
           " was made again for the co-op puppets: RESTART the game to see the other players (your save stays)";
}

// ---- Rando ----

Rando::Rando(CoopMods::Loader& loader, Hooks hooks) : loader_(loader), hooks_(std::move(hooks)) {}

Rando::~Rando() {
    stop_hash_ = true;  // no hasher starts from now on (HashLater)
    for (;;) {
        std::thread hasher;
        {
            const std::lock_guard lock(hand_mutex_);
            hasher = std::move(hasher_);
        }
        if (!hasher.joinable()) break;
        hasher.join();
    }
    Wait();
}

void Rando::Say(std::string line, std::string_view log_detail) {
    if (hooks_.log) hooks_.log("randomizer: " + line + std::string(log_detail));
    const std::lock_guard lock(mutex_);
    status_ = std::move(line);
}

void Rando::Start() {
    const fs::path folder = loader_.Root() / kFolder;
    std::error_code ec;
    // The manifest is rewritten when its text changes, not only when it is missing:
    // the text carries the settings' names and helps in the player's language, and a
    // mod folder installed by an older build has the English one. The presets an earlier
    // try found this OOTRR cannot make (kPresetsFile) stay left out: the probe that would
    // trim them again is skipped on a cache hit. A new OOTRR is tried again before its
    // first build, and that probe writes the manifest anew.
    std::vector<std::string> offered;
    {
        const PresetCache cache = ReadPresetCache(ReadFileText(folder / kPresetsFile));
        for (const char* p : kPresets) {
            if (const auto known = cache.ok.find(p); known == cache.ok.end() || known->second) offered.emplace_back(p);
        }
    }
    const std::string manifest = ManifestText(offered);
    if (!fs::exists(folder / CoopMods::kManifestFile, ec)) {
        fs::create_directories(folder, ec);
    }
    if (std::string have = ReadFileText(folder / CoopMods::kManifestFile); have != manifest) {
        if (!WriteText(folder / CoopMods::kManifestFile, manifest)) {
            Say("could not write " + CoopMods::ToUtf8(folder / CoopMods::kManifestFile));
            return;
        }
        loader_.Refresh();
    } else if (std::ifstream in(folder / CoopMods::kManifestFile, std::ios::binary); in) {
        // A control mod written before the Settings string (#48): written again with it, offering the presets the
        // probe found (kPresetsFile), all when none was tried.
        std::ostringstream text;
        text << in.rdbuf();
        in.close();
        if (text.str().find("\"key\": \"settings\"") == std::string::npos) {
            std::ifstream cache_in(folder / kPresetsFile, std::ios::binary);
            std::ostringstream cache_text;
            cache_text << cache_in.rdbuf();
            const PresetCache cache = ReadPresetCache(cache_text.str());
            std::vector<std::string> offered;
            for (const char* p : kPresets) {
                const auto it = cache.ok.find(p);
                if (it == cache.ok.end() || it->second) offered.emplace_back(p);
            }
            if (WriteText(folder / CoopMods::kManifestFile, ManifestText(offered))) loader_.Refresh();
        }
    }
    // Row 470: the control mod's row is always on, its own On setting is the switch (a row off made the host send no
    // randomizer values, so its guests were told it plays without one). Before the first MOD_SETTINGS (StartSharing).
    if (loader_.PinOn(kFolder) && hooks_.log) {
        hooks_.log("randomizer: its row in the Mods tab was off: switched on (the Randomizer's own On setting is the "
                   "switch)");
    }
    {
        // Whether this run of the game plays a seed: one of ours was indexed at its start.
        bool on_now = false;
        std::string playing;
        for (const CoopMods::Row& r : loader_.Rows()) {
            if (IsSeedFolder(r.name) && r.on_now) {
                on_now = true;
                playing = r.name;
            }
        }
        // Its seed file places shop items: co-op shares the one-time shelves' sold counters (coop_shop_sale.h).
        seed_shops_ = on_now && SeedShops(ReadFileText(folder / CoopMods::FromUtf8(playing + ".ootrr")));
        if (seed_shops_ && hooks_.log) {
            hooks_.log("randomizer: " + playing + " places shop items: each one-time shelf sells once for the group");
        }
        // The seed this run plays, built beside other size tables than now: no pack actor until it is checked.
        hand_playing_ = HandPlaying(Scan(loader_.Root()), loader_.Rows());
        run_seed_.clear();
        for (const CoopMods::Row& r : loader_.Rows()) {
            if (IsSeedFolder(r.name) && r.on_now) {
                run_seed_ = r.name;  // the first row wins: the seed this run plays
                break;
            }
        }
        {
            // Row 237 (coop_story.h GiftShuffled): what the seed places at the story gifts' spots.
            std::lock_guard lock(mutex_);
            plays_seed_ = on_now || !hand_playing_.empty();
            seed_text_ = on_now ? ReadFileText(folder / CoopMods::FromUtf8(playing + ".ootrr")) : std::string();
        }
        if (on_now) {
            const std::string now = CurrentTables();
            const std::string inputs = CurrentInputs();
            // fix-rando-players-0142: the seed's coop-tables.txt only matters when its size table is the one the game
            // reads. Another winner (the pack after it in the list): no hold and no refresh for it (it looped: the
            // start merge rewrote the pack's table, the seed was made again, RESTART, the same at the next start).
            // Another mod's table that wins is OutsideSizeTable's, below.
            const std::vector<std::string> indexed_now = loader_.Indexed();
            std::string winner;
            bool wins = SeedTableWins(loader_.Root(), loader_.Rows(),
                                      loader_.ExeReadsList() ? &indexed_now : nullptr, playing, &winner);
            std::string checked = playing;   // (the seed of ours whose table the game reads)
            if (!wins) {
                {
                    const std::lock_guard lock(mutex_);
                    table_loses_ = playing;
                }
                // Two of our seeds on: the one that wins is checked (its table is the one the game reads).
                std::error_code wec;
                if (IsSeedFolder(winner) &&
                    fs::is_regular_file(loader_.Root() / CoopMods::FromUtf8(winner) / kPresetFile, wec)) {
                    checked = winner;
                    wins = true;
                }
            }
            for (const Built& b : Scan(loader_.Root())) {
                // (only ours: a refresh checks it; a hand-put seed's table is the kit merge's, OutsideSizeTable)
                if (!CoopMods::NameSame(b.name, checked) || b.preset.empty() || b.tables == now || b.tables == inputs) {
                    continue;
                }
                if (!wins) {
                    if (hooks_.log) {
                        hooks_.log("randomizer: " + playing + "'s size table is not the one the game reads (" +
                                   (winner.empty() ? std::string("the puppet pack's or the game's") : winner + "'s") +
                                   " is): no check, puppets on");
                    }
                } else if (BuiltCurrent(b, now, inputs)) {
                    if (hooks_.log) {
                        hooks_.log("randomizer: " + checked + " was built beside other size tables than now, but the "
                                   "kit merged every one of them into its table: no refresh, puppets on");
                    }
                } else {
                    hold_pack_ = true;
                    if (hooks_.log) {
                        hooks_.log("randomizer: " + checked + " was built beside other size tables than now: the "
                                   "co-op puppets wait until it is checked (they could crash the game)");
                    }
                }
            }
        }
        // Another mod's size table wins (#48: a seed made on OOTRR's page, dropped in by hand): no pack actor this run.
        std::string merged, rule;
        const std::vector<std::string> indexed = loader_.Indexed();
        const auto outside = OutsideSizeTable(loader_.Root(), loader_.Rows(),
                                              loader_.ExeReadsList() ? &indexed : nullptr, &merged, &rule);
        if (!merged.empty() && hooks_.log) {
            hooks_.log("randomizer: the game reads the size table of the mod " + merged +
                       (rule == "contains" ? ", which the kit found holds every co-op puppet entry already"
                                           : ", which the kit merged with the co-op puppets' entries") +
                       " (" + kMergedFile + ", rule " + rule + "): puppets on");
        }
        if (outside) {
            outside_ = true;
            if (hooks_.log) {
                hooks_.log("randomizer: the game reads the size table of the mod " + *outside +
                           ", made without the co-op puppets' entries: no puppet this run (the others show as fairies)");
            }
            const std::lock_guard lock(mutex_);
            outside_mod_ = *outside;
            outside_tell_ = true;
            lines_.push_back(ChatSafe(OutsideLine(*outside), 300));
        }
        // Player report 144/145: a mod whose RSDB table (ActorInfo, GameActorInfo) wins without the pack's rows (an
        // OOTRR seed made with settings that change actors ships its own, built from the game's): the game refuses
        // every puppet create, so the others show as fairies this run and the chat says why. The kit's start merges
        // the rows in (merge_tables.py merge_rows) and marks it (kRowsFile).
        std::string rows_why;
        if (const auto missing = OutsideActorRows(loader_.Root(), loader_.Rows(),
                                                  loader_.ExeReadsList() ? &indexed : nullptr, &rows_why)) {
            rows_out_ = true;
            if (hooks_.log) {
                // (fix-rando-rows-not-merged-0143: which check failed, so the next report tells the case; and what this
                // game's start merge said of the table, or its end word: "no kit", "no python", "confined" leave no
                // problem line of their own, and the problem report keeps only problem lines)
                const std::string said = CoopPickups::StartMergeSaid("Actor tables:", missing->second);
                hooks_.log("randomizer: the game reads RSDB/" + missing->second + " of the mod " + missing->first +
                           ", without the co-op puppet pack's rows (" + rows_why + (said.empty() ? "" : "; " + said) +
                           "): the game would refuse every puppet; the others show as their fairy this run");
            }
            const std::lock_guard lock(mutex_);
            rows_mod_ = missing->first;
            rows_table_ = missing->second;
            lines_.push_back(ChatSafe(RowsLine(rows_mod_, rows_table_), 300));
        }
        // Row 288: another mod's layout archive wins without the Characters page's layouts (a seed made in the game,
        // then the game started again without the kit's start): the page is held this run and the chat says why.
        if (const auto layouts = OutsideLayouts(loader_.Root(), loader_.Rows(),
                                                loader_.ExeReadsList() ? &indexed : nullptr,
                                                hooks_.characters_code ? hooks_.characters_code()
                                                                       : CharactersCode::none)) {
            layouts_out_ = true;
            if (hooks_.log) {
                hooks_.log("randomizer: the game reads the menus' layout archive (UI/Layout2Archive/Common) of the mod " +
                           *layouts + ", without the Characters page's layouts (no _coop-archives stamp from the "
                           "kit's start for it): opening the page would crash the game; it is held this run");
            }
            const std::lock_guard lock(mutex_);
            layouts_mod_ = *layouts;
            lines_.push_back(ChatSafe(LayoutsLine(layouts_mod_), 300));
        }
        if (const auto menu = MenuWithoutPage(loader_.Root(), loader_.Rows(),
                                              loader_.ExeReadsList() ? &indexed : nullptr,
                                              hooks_.characters_code ? hooks_.characters_code()
                                                                     : CharactersCode::none)) {
            const bool held = layouts_out_.exchange(true);   // (the layouts' line is said already)
            if (hooks_.log) {
                hooks_.log("randomizer: the game reads Sequence/MinusMenu.module.ainb of the mod " + *menu +
                           ", without a way to the Characters page: opening the page would lock the - menu; it is held "
                           "this run");
            }
            const std::lock_guard lock(mutex_);
            sequence_mod_ = *menu;
            if (!held) lines_.push_back(ChatSafe(MenuWithoutPageLine(sequence_mod_), 300));
        }
        const auto ours = LayoutsWithOurs(loader_.Root(), loader_.Rows(), loader_.ExeReadsList() ? &indexed : nullptr,
                                          hooks_.characters_code ? hooks_.characters_code() : CharactersCode::none);
        const std::lock_guard lock(mutex_);
        layouts_ours_ = ours.value_or("");
        on_now_ = on_said_ = on_now;
    }
    loader_.OnSetting([this](const std::string& id, const std::string&, const std::string&) {
        if (id == kId) Check();
    });
    Check();
}

std::map<std::string, bool> Rando::ProbePresets(const fs::path& ootrr, const fs::path& control) {
    const fs::path file = control / kPresetsFile;
    const std::string key = OotrrKey(ootrr);
    std::ifstream in(file, std::ios::binary);
    std::ostringstream text;
    text << in.rdbuf();
    in.close();
    PresetCache cache = ReadPresetCache(text.str());
    if (!key.empty() && cache.key == key && cache.ok.size() == std::size(kPresets)) return cache.ok;
    {
        // Tried in this run already (a preset left unsure is tried again at the next start, not at every build).
        const std::lock_guard lock(mutex_);
        if (!key.empty() && probed_key_ == key) return probed_;
    }
    // A new OOTRR (or none tried yet): each preset made once into a stage ('_': Longshot never loads it). Only
    // `generate` is run: OOTRR 0.5.0 refuses full_shuffle there ("error: This build cannot apply these settings
    // yet: ...", exit 1), as the kit's ootrr.exe did when tried by hand (2026-11-15).
    Say("trying OOTRR's presets once (this OOTRR is new here)");
    if (cache.key != key) cache = PresetCache{key, {}};
    const fs::path stage = control / "_preset-probe";
    std::error_code ec;
    fs::remove_all(stage, ec);
    fs::create_directories(stage, ec);
    std::vector<std::string> good;
    const auto& run = hooks_.probe_run ? hooks_.probe_run : hooks_.run;
    for (const char* p : kPresets) {
        if (const auto known = cache.ok.find(p); known != cache.ok.end()) {
            if (known->second) good.emplace_back(p);
            continue;  // known for this OOTRR (an earlier start left only some unsure)
        }
        const fs::path out = stage / (std::string(p) + ".txt");
        const int code = run(ootrr, GenerateArgs(p, "PROBE", stage / (std::string(p) + ".ootrr")), out);
        if (code == kStopped) {
            // The game closes: nothing is written (the cache and the manifest stay as they were; the next start
            // tries the rest), and the build that asked for it ends here (Build: no generate is started at the close).
            fs::remove_all(stage, ec);
            const std::lock_guard lock(mutex_);
            stopped_ = true;
            return {};
        }
        if (code == 0) {
            cache.ok[p] = true;
            good.emplace_back(p);
        } else if (PresetRefused(code, ReadTail(out, kTailBytes))) {
            cache.ok[p] = false;
            if (hooks_.log) hooks_.log(std::string("randomizer: OOTRR cannot make the ") + p + " preset: not offered");
        } else {
            // Stopped, timed out, not started, or an exit with nothing said: not known, offered, tried again next start.
            good.emplace_back(p);
            if (hooks_.log) {
                hooks_.log(std::string("randomizer: the ") + p + " preset could not be tried (" +
                           ExitText(code, kProbeLimit) + "): offered, tried again at the next start");
            }
        }
    }
    fs::remove_all(stage, ec);
    if (!key.empty()) WriteText(file, PresetCacheText(cache));
    WriteText(control / CoopMods::kManifestFile, ManifestText(good));  // the Settings row (read with the next Refresh)
    loader_.Refresh();
    const std::lock_guard lock(mutex_);
    probed_key_ = key;
    probed_ = cache.ok;
    return cache.ok;
}

void Rando::TellOthers() {
    if (!hooks_.tell_others) return;
    std::string outside;
    {
        const std::lock_guard lock(mutex_);
        if (outside_tell_) outside = ChatSafe(OutsideTellLine(outside_mod_), kTellChars);
    }
    if (!outside.empty() && hooks_.tell_others(outside)) {  // (not connected: the next Recheck tries again)
        const std::lock_guard lock(mutex_);
        outside_tell_ = false;
    }
    std::string hand;
    {
        const std::lock_guard lock(mutex_);
        hand = hand_tell_;
    }
    if (!hand.empty() && hooks_.tell_others(hand)) {
        const std::lock_guard lock(mutex_);
        if (hand_tell_ == hand) hand_tell_.clear();
    }
    std::string line;
    {
        const std::lock_guard lock(mutex_);
        if (tell_.empty()) return;
        line = tell_;
    }
    if (!hooks_.tell_others(line)) return;  // not connected: the next Recheck tries again
    const std::lock_guard lock(mutex_);
    if (tell_ == line) tell_.clear();
}

namespace {
constexpr const char* kStripWithoutOursLine =
    "Co-op: the Characters page is held. The game reads menu layouts without co-op's tabs, so opening it could lock "
    "the menu. Close the game and start it with Start Squadala (it merges your mods' menus).";
}  // namespace

bool Rando::StripWithoutOurs() {
    std::string ours;
    {
        const std::lock_guard lock(mutex_);
        if (layouts_ours_.empty() || layouts_out_.exchange(true)) return false;
        ours = layouts_ours_;
        lines_.push_back(ChatSafe(kStripWithoutOursLine, 300));
    }
    if (hooks_.log) {
        hooks_.log("randomizer: the - menu opened without co-op's tabs, but the menus' layout archive of " + ours +
                   " has them: the game reads another one; the Characters page is held this run");
    }
    return true;
}

void Rando::SayLayouts() {
    const std::lock_guard lock(mutex_);
    if (!layouts_mod_.empty()) {
        lines_.push_back(ChatSafe(LayoutsLine(layouts_mod_), 300));
    } else if (!sequence_mod_.empty()) {
        lines_.push_back(ChatSafe(MenuWithoutPageLine(sequence_mod_), 300));
    } else if (layouts_out_.load()) {
        lines_.push_back(ChatSafe(kStripWithoutOursLine, 300));
    }
}

void Rando::SayHeld() {
    {
        const std::lock_guard lock(mutex_);
        if (!rows_mod_.empty()) lines_.push_back(ChatSafe(RowsLine(rows_mod_, rows_table_), 300));
        if (!outside_mod_.empty()) lines_.push_back(ChatSafe(OutsideLine(outside_mod_), 300));
    }
    RepeatRestart();  // (the restart line: the seed's table made again this run)
}

void Rando::SayOutside() {
    const std::lock_guard lock(mutex_);
    if (!rows_mod_.empty()) lines_.push_back(ChatSafe(RowsLine(rows_mod_, rows_table_), 300));
    if (outside_mod_.empty()) return;
    lines_.push_back(ChatSafe(OutsideLine(outside_mod_), 300));
    outside_tell_ = true;  // a player who joined since hears it too
}

std::chrono::steady_clock::time_point Rando::Now() const {
    return hooks_.now ? hooks_.now() : std::chrono::steady_clock::now();
}

void Rando::RestartForHost(bool due) {
    if (hooks_.restart_for_host) hooks_.restart_for_host(due && loader_.HostValuesSet());
}

void Rando::SayRestart(std::string line) {
    RestartForHost(true);  // (said already too: it may be another join to the same host)
    const auto now = Now();
    {
        const std::lock_guard lock(mutex_);
        if (line == restart_) return;  // said already (a build, then its switch): it repeats on its own
        lines_.push_back(line);
        restart_ = line;
        restart_said_ = now;
    }
    if (hooks_.log) hooks_.log("randomizer: " + line);
}

void Rando::RepeatRestart() {
    const auto now = Now();
    const std::lock_guard lock(mutex_);
    if (restart_.empty()) return;
    lines_.push_back(restart_);
    restart_said_ = now;
}

std::vector<std::string> Rando::TakeLines() {
    const auto now = Now();  // (the chat asks every frame: a restart still due comes back every kRepeat)
    const std::lock_guard lock(mutex_);
    if (!restart_.empty() && now - restart_said_ >= kRepeat) {
        lines_.push_back(restart_);
        restart_said_ = now;
    }
    return std::exchange(lines_, {});
}

bool Rando::Building() const {
    const std::lock_guard lock(mutex_);
    return building_;
}

bool Rando::Generating() const {
    const std::lock_guard lock(mutex_);
    return generating_;
}

std::string Rando::Status() const {
    const std::lock_guard lock(mutex_);
    return status_;
}

void Rando::Retry() {
    const std::lock_guard lock(mutex_);
    last_failed_.clear();
    failed_why_.clear();
    switch_said_.clear();
}

Rando::Outcome Rando::For(const std::string& folder) {
    Outcome o;
    const auto settled = [&] {  // mutex_ held: a build runs, or it ended without the folder
        if (building_) {
            o.building = true;
            return true;
        }
        if (stopped_) {
            o.why = "the game closes: the seed is made at its next start";
            return true;
        }
        if (!last_failed_.empty() && CoopMods::NameSame(last_failed_, folder)) {
            o.why = failed_why_.empty() ? std::string("its build failed") : failed_why_;
            return true;
        }
        return false;
    };
    {
        const std::lock_guard lock(mutex_);
        if (settled()) return o;
    }
    const Want want = Wanted(nullptr);
    const Plan plan = Decide(want, Scan(loader_.Root()), loader_.Rows(), TablesFor(want), CurrentInputs());
    if (!want.on) {
        o.why = !plan.why.empty() ? plan.why : std::string("the randomizer is switched off");
        return o;
    }
    if (plan.folder.empty() || !CoopMods::NameSame(plan.folder, folder)) {
        o.why = plan.folder.empty() ? plan.why : "the randomizer's settings ask for another seed: " + plan.folder;
        return o;
    }
    if (plan.what == Plan::Do::build || plan.what == Plan::Do::refresh) {
        Check();  // (a check that returned before its build: it starts now, or says why not)
        const std::lock_guard lock(mutex_);
        if (!settled()) o.why = "the randomizer did not start the build: " + status_;
        return o;
    }
    const std::lock_guard lock(mutex_);
    o.why = !switch_failed_.empty() ? switch_failed_
            : !plan.why.empty()     ? plan.why + ": not switched on"
                                    : folder + " is built but not switched on";
    return o;
}

void Rando::Wait() {
    // Not from the worker itself. A build started while waiting is waited for too, and a hand-put seed's hash
    // (HashLater) first: its end may start one.
    for (;;) {
        std::thread hasher;
        {
            const std::lock_guard lock(hand_mutex_);
            hasher = std::move(hasher_);
        }
        const bool hashed = hasher.joinable();
        if (hashed) hasher.join();
        std::thread t;
        {
            const std::lock_guard lock(mutex_);
            t = std::move(worker_);
        }
        if (!t.joinable() && !hashed) return;
        if (t.joinable()) t.join();
    }
}

Want Rando::Wanted(bool* seed_locked) const {
    Want want;
    bool on_locked = false;  // the host's value (a guest): not the player's own switch
    for (const CoopMods::SettingRow& s : loader_.Settings(kFolder)) {
        if (s.setting.key == "on") {
            want.on = s.value == "1";
            on_locked = s.locked;
        }
        if (s.setting.key == "seed") {
            want.seed = s.value;
            if (seed_locked != nullptr) *seed_locked = s.locked;
        }
        if (s.setting.key == "preset") want.preset = s.value;
    }
    // A settings string from OOTRR's page, when set, in place of the preset (#48); one not valid is left out (Check
    // says so).
    for (const CoopMods::SettingRow& s : loader_.Settings(kFolder)) {
        if (s.setting.key == "settings") {
            if (std::string settings = SettingsString(s.value); !settings.empty()) want.preset = std::move(settings);
        }
    }
    {
        // Our own switch, not the host's: turned from on to off by the player in this run (row 145).
        const std::lock_guard lock(own_mutex_);
        if (!on_locked) {
            if (own_on_ && *own_on_ != want.on) turned_off_ = !want.on;
            own_on_ = want.on;
        }
        want.turned_off = turned_off_;
    }
    {
        std::istringstream lines(ReadFileText(loader_.Root() / kFolder / kHostOffFile));
        for (std::string line; std::getline(lines, line);) {
            while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
            if (IsSeedFolder(line)) want.restore.push_back(line);
        }
        std::istringstream on_lines(ReadFileText(loader_.Root() / kFolder / kHostOnFile));
        for (std::string line; std::getline(on_lines, line);) {
            while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
            if (IsSeedFolder(line)) want.host_on.push_back(line);
        }
    }
    want.can_move = !loader_.V4() && loader_.ExeReadsList();   // (Loader::Move: v4 waits; no list, no order)
    want.guest = loader_.HostValuesSet();
    if (want.guest) {
        std::string hash, folder;
        if (const auto value = loader_.HostValue(kId, kHandSeedKey); value && ParseHandSeed(*value, &hash, &folder)) {
            want.host_hand = folder;
            const CoopMods::Row* row = nullptr;
            const std::vector<CoopMods::Row> rows = loader_.Rows();
            for (const CoopMods::Row& r : rows) {
                if (CoopMods::NameSame(r.name, folder)) row = &r;
            }
            if (row != nullptr) {
                const std::lock_guard lock(hand_mutex_);
                const auto have = hand_hash_.find(row->name);
                if (have == hand_hash_.end()) {
                    want.hand_pending = true;  // Check hashes it (HashLater)
                } else if (!have->second.empty() && have->second == hash) {
                    want.keep = row->name;
                }
            }
        }
    }
    // Row 470: the server admits a guest only when its run plays the host's run's seeds (join_check), so the seed this
    // run plays is the host's, whatever the host's values say: kept on, nothing built or switched for them. A host's
    // hand_seed naming a folder is answered as before (its hash decides `keep`).
    if (want.guest && !run_seed_.empty() && want.host_hand.empty()) {
        want.keep = run_seed_;
        want.on = false;
        want.run_same = true;
        return want;
    }
    // A guest plays the host's world: a host whose randomizer is off or missing sends no switch, so ours is off too
    // (our own value is kept for a game alone).
    if (want.on && loader_.HostValuesSet()) {
        bool host_sets = false;
        for (const CoopMods::SettingRow& s : loader_.Settings(kFolder)) {
            if (s.setting.key == "on") host_sets = s.locked;
        }
        if (!host_sets) want.on = false;
    }
    return want;
}

void Rando::HashLater(const std::string& folder) {
    std::thread old;
    {
        const std::lock_guard lock(hand_mutex_);
        if (stop_hash_ || hand_hash_.count(folder) != 0 || hand_job_ == folder) return;
        if (hasher_running_) {
            hand_next_ = folder;  // one at a time: the hasher takes it next
            return;
        }
        old = std::move(hasher_);
    }
    if (old.joinable()) old.join();  // (ended: it cleared hasher_running_ as its last step)
    const std::lock_guard lock(hand_mutex_);
    if (stop_hash_ || hand_hash_.count(folder) != 0 || hand_job_ == folder) return;
    if (hasher_running_) {
        hand_next_ = folder;
        return;
    }
    hasher_running_ = true;
    hand_job_ = folder;
    hasher_ = std::thread([this] { HashWork(); });
}

void Rando::HashWork() {
    for (;;) {
        std::string folder;
        {
            const std::lock_guard lock(hand_mutex_);
            folder = hand_job_;
        }
        const std::function<bool()> stop = [this] { return stop_hash_.load(); };
        std::string hash = SeedFilesHash(loader_.Root() / CoopMods::FromUtf8(folder), &stop);
        if (!stop_hash_) {
            if (hooks_.log) {
                hooks_.log("randomizer: seed folder " + folder + ": " +
                           (hash.empty() ? std::string("no files to compare") : "files hash " + hash));
            }
            {
                const std::lock_guard lock(hand_mutex_);
                hand_hash_[folder] = std::move(hash);
                hand_job_.clear();
            }
            if (loader_.HostValuesSet()) Recheck();  // a guest waits for it (a host: HandValue is asked every frame)
        }
        const std::lock_guard lock(hand_mutex_);
        hand_job_.clear();
        if (!stop_hash_ && !hand_next_.empty() && hand_hash_.count(hand_next_) == 0) {
            hand_job_ = std::move(hand_next_);
            hand_next_.clear();
            continue;
        }
        hand_next_.clear();
        hasher_running_ = false;
        return;
    }
}

std::optional<std::string> Rando::HandValue() {
    if (hand_playing_.empty() || loader_.HostValuesSet()) return std::nullopt;
    {
        const std::lock_guard lock(hand_mutex_);
        if (const auto have = hand_hash_.find(hand_playing_); have != hand_hash_.end()) {
            if (std::string value = HandSeedValue(have->second, hand_playing_); !value.empty()) return value;
            return std::nullopt;
        }
    }
    HashLater(hand_playing_);
    return std::nullopt;
}

void Rando::SayHand(const Want& want, bool restart_said) {
    if (!want.guest || want.on || want.host_hand.empty() || want.hand_pending) {
        const std::lock_guard lock(mutex_);
        hand_said_.clear();
        hand_tell_.clear();
        return;
    }
    std::error_code ec;
    const HandMatch match = !want.keep.empty() ? HandMatch::same
                            : fs::is_directory(loader_.Root() / CoopMods::FromUtf8(want.host_hand), ec)
                                ? HandMatch::different
                                : HandMatch::missing;
    const std::string key = want.host_hand + "\n" + std::to_string(static_cast<int>(match));
    std::string line;
    {
        const std::lock_guard lock(mutex_);
        if (hand_said_ == key) return;  // once per host seed and match (a restart line repeats on its own)
        hand_said_ = key;
        hand_tell_ = match == HandMatch::same ? std::string() : HandTellLine(match, want.host_hand);
        if (match == HandMatch::same && restart_said) return;  // (that line says it, and to restart)
        line = HandLine(match, want.host_hand, false);
        lines_.push_back(line);
    }
    if (hooks_.log) hooks_.log("randomizer: " + line);
}

std::string Rando::CurrentTables() const {
    return TablesStamp(loader_.Root(), OtherSizeTables(loader_.Root(), loader_.Rows()));
}

std::string Rando::CurrentInputs() const {
    return MergeInputs(loader_.Root(), OtherSizeTables(loader_.Root(), loader_.Rows()));
}

std::optional<std::string> Rando::TablesFor(const Want& want) const {
    if (want.on && !want.seed.empty()) {
        const std::string folder = FolderFor(want.seed, want.preset.empty() ? "default" : want.preset);
        const std::lock_guard lock(mutex_);
        if (!table_loses_.empty() && CoopMods::NameSame(table_loses_, folder)) return std::nullopt;
    }
    return CurrentTables();
}

void Rando::Remember(const Plan& plan) {
    const fs::path host_off = loader_.Root() / kFolder / kHostOffFile;
    if (!plan.remember.empty()) {
        std::string text = ReadFileText(host_off);
        for (const std::string& name : plan.remember) {
            if (("\n" + text).find("\n" + name + "\n") == std::string::npos) text += name + "\n";
        }
        WriteText(host_off, text);
    } else if (plan.forget) {
        std::error_code ec;
        fs::remove(host_off, ec);
    }
    const fs::path host_on = loader_.Root() / kFolder / kHostOnFile;
    if (!plan.remember_on.empty()) {
        std::string text = ReadFileText(host_on);
        for (const std::string& name : plan.remember_on) {
            if (("\n" + text).find("\n" + name + "\n") == std::string::npos) text += name + "\n";
        }
        WriteText(host_on, text);
    } else if (plan.forget) {
        std::error_code ec;
        fs::remove(host_on, ec);
    }
}

// fix-rando-old-seed-merge-0144: a build / refresh plan's other seeds (Decide: every seed folder on but its own) go off
// before the build, so neither OOTRR's staging nor the next start has two seeds on. AskOn: the rows show it at
// once (Longshot 4: made at the next start, before the start merge), so the Decide after the build plans no more off.
void Rando::SwitchOthersOff(const Plan& plan) {
    if (plan.off.empty()) return;
    Remember(plan);
    std::string failed;
    for (const std::string& name : plan.off) {
        std::string problem;
        if (!loader_.AskOn(name, false, &problem)) failed += (failed.empty() ? "" : "; ") + name + ": " + problem;
    }
    if (hooks_.log) {
        std::string names;
        for (const std::string& n : plan.off) names += (names.empty() ? "" : ", ") + n;
        hooks_.log("randomizer: " + plan.folder + " is made: the other seeds are switched off first (" + names + ")" +
                   (failed.empty() ? std::string() : "; not switched: " + failed +
                                              " (still on at the next start: switch them off in the Mods tab)"));
    }
}

// fix-regress-hookshot-0144: a build that made no seed (OOTRR failed, a held file, no seed file, the game's close)
// switches the seeds it switched off on again, so the seed played before plays on at the next start (as v0.14.3, which
// switched them off only once the new seed was made). The merge takes one seed's copy of a
// file, the topmost seed's that is on (merge_tables.py copies). A refresh keeps its seed whatever happens: the others
// stay off.
void Rando::SwitchOthersBack(const Plan& plan) {
    if (plan.what != Plan::Do::build || plan.off.empty()) return;
    std::error_code ec;
    if (fs::is_regular_file(loader_.Root() / CoopMods::FromUtf8(plan.folder) / kSeedFile, ec)) return;
    std::string failed;
    for (const std::string& name : plan.off) {
        std::string problem;
        if (!loader_.AskOn(name, true, &problem)) failed += (failed.empty() ? "" : "; ") + name + ": " + problem;
    }
    if (hooks_.log) {
        std::string names;
        for (const std::string& n : plan.off) names += (names.empty() ? "" : ", ") + n;
        hooks_.log("randomizer: " + plan.folder + " was not made: the seeds switched off for it are on again (" + names +
                   ")" + (failed.empty() ? std::string() : "; not switched: " + failed));
    }
}

void Rando::NoteMergeSeed(const Plan& plan) {
    const fs::path path = loader_.Root() / kFolder / kMergeSeedFile;
    std::error_code ec;
    if (plan.merge_seed.empty()) {
        fs::remove(path, ec);
        return;
    }
    if (!fs::is_directory(loader_.Root() / kFolder, ec)) return;  // (no control folder: nothing of ours to keep)
    const std::string text = plan.merge_seed + "\n";
    if (ReadFileText(path) != text) WriteText(path, text);
}

void Rando::Switch(const Plan& plan) {
    Remember(plan);
    // AskOn, not the page's SetOn: on Longshot 4 a game the kit starts has no Squadala window to make the switch, so it
    // is made at the next start (Loader::AskOn); the rows show it at once, so the next Check plans nothing more.
    std::string failed, not_moved;
    for (const std::string& name : plan.off) {
        std::string problem;
        if (!loader_.AskOn(name, false, &problem)) failed += (failed.empty() ? "" : "; ") + name + ": " + problem;
    }
    for (const std::string& name : plan.on) {
        std::string problem;
        if (!loader_.AskOn(name, true, &problem)) {
            failed += (failed.empty() ? "" : "; ") + name + ": " + problem;
            continue;
        }
        // first row: its size table wins (v4: the window's; the start's merge otherwise)
        if (std::string why; !loader_.Move(name, -100000, &why)) {
            not_moved += (not_moved.empty() ? "" : "; ") + name + ": " + why;
        }
    }
    {
        // Said once per plan: a plan the rows cannot take in (a switch refused, a move with no window) comes back at
        // every Check, and its lines must not (rc1: one line 352k times).
        std::string key = plan.why + "\n" + failed;
        for (const std::string& n : plan.on) key += "\n+" + n;
        for (const std::string& n : plan.off) key += "\n-" + n;
        const std::lock_guard lock(mutex_);
        switch_failed_ = failed.empty() ? std::string() : plan.why + ": not switched (" + failed + ")";
        if (key == switch_said_) return;
        switch_said_ = std::move(key);
    }
    if (!not_moved.empty() && hooks_.log) {
        hooks_.log("randomizer: not moved to the first row (" + not_moved + "); the list's order stays as it is");
    }
    if (!failed.empty()) {
        Say(plan.why + ": not switched (" + failed + ")");
        return;
    }
    // Row 359: switched back to the seed this run plays (it was indexed at the start): nothing to restart for. The
    // "is ready" note and restart line of the seed taken back are not true any more.
    bool back_as_started = false;
    if (!plan.on.empty()) {
        const std::vector<CoopMods::Row> rows = loader_.Rows();
        back_as_started = std::all_of(plan.on.begin(), plan.on.end(), [&](const std::string& name) {
            const CoopMods::Row* row = RowOf(rows, name);
            return row != nullptr && row->on_now;
        });
        if (back_as_started) {
            loader_.NoteChanged(kFolder, "");
            bool due = false;
            {
                const std::lock_guard lock(mutex_);
                restart_.clear();
                due = on_said_ != on_now_;
            }
            RestartForHost(due);
            Say(plan.why + ": the game plays it already");
            return;
        }
    }
    if (!plan.on.empty() || !plan.off.empty()) {
        Say(plan.why + ": start the game again to play it");
        // A seed switched on (or to the first row, where its size table wins) plays only after a restart.
        if (!plan.on.empty()) {
            const Want want = Wanted(nullptr);
            if (want.on) {
                SayRestart(ReadyLine(want.seed));
            } else if (!want.keep.empty()) {
                SayRestart(HandLine(HandMatch::same, want.keep, true));
            }
        }
    } else if (!plan.why.empty()) {
        Say(plan.why);
    }
}

void Rando::Check() {
    bool seed_locked = false;
    const Want want = Wanted(&seed_locked);
    {
        // A line for the others not sent yet is about the host's seed it named: gone with the host's values, or
        // when the host's seed changed.
        const std::lock_guard lock(mutex_);
        if (!tell_.empty() && (!seed_locked || !loader_.HostValuesSet() || want.seed != tell_seed_)) tell_.clear();
    }
    if (!hooks_.in_coop || !hooks_.in_coop()) {
        // A seed refused only for co-op is made once the player is alone again.
        const std::lock_guard lock(mutex_);
        if (failed_why_ == kHuntAloneLine) {
            last_failed_.clear();
            failed_why_.clear();
        }
    }
    bool due = false;
    bool want_on = want.on;
    {
        // Said once per change of the switch, in the tab until the restart and in the chat.
        const std::lock_guard lock(mutex_);
        if (want.run_same) want_on = on_now_;
        // Back as this run started (a guest restarted on the host's seed, then joined): nothing to restart for.
        // Row 470: a guest whose run plays the host's seed (run_same) keeps the switch as the game started.
        if (want_on != on_said_) {
            on_said_ = want_on;
            restart_.clear();  // a restart line said before is about the other switch
            // Switched on (the player's box, the seed gate's Yes, a host's switch): a seed whose build failed before in
            // this run is tried again (row 643 / Discord 12-10: "restart needed: randomizer on" and never a seed).
            if (want_on) {
                last_failed_.clear();
                failed_why_.clear();
            }
            if (want_on != on_now_) {
                lines_.push_back(SwitchLine(want_on));
                if (hooks_.log) hooks_.log("randomizer: " + lines_.back());
            }
        }
        due = want_on != on_now_ || !restart_.empty();
    }
    RestartForHost(due);   // (row 281)
    {
        std::string note = want_on == on_now_ ? std::string() : SwitchLine(want_on);
        if (want_on && !want.seed.empty()) {
            // Its seed failed to build in this run: the note says why, not "restart" (Build's fail says it too).
            const std::string folder = FolderFor(want.seed, want.preset.empty() ? "default" : want.preset);
            const std::lock_guard lock(mutex_);
            if (!on_now_ && !last_failed_.empty() && CoopMods::NameSame(last_failed_, folder)) {
                note = NoSeedNote(failed_why_);
            }
        }
        loader_.NoteChanged(std::string(kFolder) + "/switch", note);
    }
    {
        // A settings string that is not one (#48): said once per value; the preset is used meanwhile.
        std::string bad;
        for (const CoopMods::SettingRow& s : loader_.Settings(kFolder)) {
            if (s.setting.key == "settings" && SettingsString(s.value).empty() &&
                s.value.find_first_not_of(" \t\r\n") != std::string::npos) {
                bad = s.value;
            }
        }
        const std::lock_guard lock(mutex_);
        if (bad != bad_settings_) {
            bad_settings_ = bad;
            if (!bad.empty()) {
                lines_.push_back("Randomizer: the Settings string is not one of OOTRR's (it starts with OOTRR, "
                                 "letters, digits and '-' only): Settings is used instead");
                if (hooks_.log) {
                    // (owner-rando-settings-string-too-long-0152: its length and ends say whether a text field cut
                    // it, "...<its end>" or a "_" cursor kept, or it was typed wrong)
                    hooks_.log("randomizer: " + lines_.back() + " (" + std::to_string(bad.size()) + " characters, \"" +
                               bad.substr(0, 12) + "\" ... \"" + bad.substr(bad.size() > 12 ? bad.size() - 12 : 0) + "\")");
                }
            }
        }
    }
    if (want.on && want.seed.empty() && !seed_locked) {
        // Our own seed (we host or play alone): made once, kept as our setting, sent to the guests.
        const std::string seed = NewSeed(hooks_.entropy ? hooks_.entropy() : 0x9E3779B97F4A7C15ull);
        if (loader_.Set(kFolder, "seed", seed)) {
            return;  // the change calls Check again
        }
    }
    {
        const std::lock_guard lock(mutex_);
        if (building_) {
            again_ = true;  // the worker looks again when its build ends
            return;
        }
    }
    if (want.guest && !want.on && want.hand_pending) {
        HashLater(want.host_hand);  // its end runs Check again
        return;
    }
    const Plan plan = Decide(want, Scan(loader_.Root()), loader_.Rows(), TablesFor(want), CurrentInputs());
    NoteMergeSeed(plan);   // (the next start's merge names it when another seed is above it)
    if (plan.what != Plan::Do::build && plan.what != Plan::Do::refresh) {
        Switch(plan);
        SayHand(want, !plan.on.empty());  // (a seed switched on: Switch said the restart line)
        return;
    }
    std::thread old;
    {
        const std::lock_guard lock(mutex_);
        if (building_) {
            again_ = true;
            return;
        }
        if (plan.folder == last_failed_ || stopped_) {
            return;  // said already; a change of the settings (or a restart) tries again. (stopped_: the game closes)
        }
        building_ = true;
        generating_ = true;   // (a build or refresh: its folder is not final from now on; Adopting)
        again_ = false;
        old = std::move(worker_);  // a worker that has ended
    }
    if (old.joinable()) old.join();
    const std::lock_guard lock(mutex_);
    worker_ = std::thread([this, plan, want] { Work(plan, want); });
}

void Rando::Work(Plan plan, Want want) {
    // fix-rando-players-0142: a switch plan is carried out once. The same plan again right after it is one the rows
    // cannot take in this run (Longshot 4: a move or a switch waits for the next start): the worker settles instead of
    // switching again without end (Building() stayed true, the seed gate's Join page waited for ever).
    const auto same = [](const Plan& a, const Plan& b) {
        return a.what == b.what && a.folder == b.folder && a.on == b.on && a.off == b.off && a.why == b.why;
    };
    for (;;) {
        std::optional<Plan> switched;
        if (plan.what == Plan::Do::build || plan.what == Plan::Do::refresh) {
            {
                const std::lock_guard lock(mutex_);
                generating_ = true;
            }
            SwitchOthersOff(plan);   // fix-rando-old-seed-merge-0144: before the build, not once it is current
            Build(plan, want);
            SwitchOthersBack(plan);  // fix-regress-hookshot-0144: no seed made: the one played before plays on
            {
                const std::lock_guard lock(mutex_);
                generating_ = false;
            }
            loader_.Refresh();
        } else {
            Switch(plan);
            switched = plan;
        }
        // What next: the settings as they are now. A change that came meanwhile set again_ (its Check saw a worker).
        for (;;) {
            want = Wanted(nullptr);
            plan = Decide(want, Scan(loader_.Root()), loader_.Rows(), TablesFor(want), CurrentInputs());
            NoteMergeSeed(plan);
            const std::lock_guard lock(mutex_);
            if (stopped_) {
                building_ = false;  // the game closes: the seed is made at the next start
                generating_ = false;
                return;
            }
            const bool failed = (plan.what == Plan::Do::build || plan.what == Plan::Do::refresh) &&
                                plan.folder == last_failed_;
            const bool repeat = plan.what == Plan::Do::use && switched && same(plan, *switched);
            if (!failed && !repeat && plan.what != Plan::Do::nothing) {
                again_ = false;
                generating_ = plan.what == Plan::Do::build || plan.what == Plan::Do::refresh;   // (before the build)
                break;
            }
            if (!again_) {
                building_ = false;
                return;
            }
            again_ = false;
        }
    }
}

// One seed: generate, build, check. A failure is said and remembered, so the same settings are not built again in a
// loop (a change of the settings tries again).
void Rando::Build(const Plan& plan, const Want& want) {
    const fs::path root = loader_.Root();
    const fs::path control = root / kFolder;
    const fs::path log = control / kLogFile;
    // The host's seed (a guest): a failure is also said in the chat and told to the others, so the host knows which
    // player plays without it and why (the chat line carries the player's name).
    bool hosts_seed = false;
    if (loader_.HostValuesSet()) {
        for (const CoopMods::SettingRow& s : loader_.Settings(kFolder)) {
            if (s.setting.key == "seed") hosts_seed = s.locked;
        }
    }
    // `line` is for this game only (the tab and the log: it may name local folders); `reason` is what the others
    // are told, a fixed plain text with no path or setting value in it (a path can hold the Windows user name).
    const bool refresh = plan.what == Plan::Do::refresh;  // the seed stays: only its size table is taken
    const auto fail = [&](std::string line, std::string_view reason, std::string_view log_detail = {}) {
        std::string switch_note;  // (the seed this run would play after a restart: none)
        {
            const std::lock_guard lock(mutex_);
            last_failed_ = plan.folder;
            failed_why_ = line;
            if (!refresh && !on_now_) switch_note = NoSeedNote(line);
            if (refresh && !plan.for_tables) {
                // The seed plays as it is: only its spoiler.txt / settings.txt are missing.
                lines_.push_back(ChatSafe("Randomizer: the seed's spoiler.txt and settings.txt could not be made "
                                          "(the seed still plays): " + line));
            } else if (refresh) {
                // The seed still plays, with its old size table: only the co-op puppets may not show.
                lines_.push_back(ChatSafe("Randomizer: the seed could not be made again for the co-op puppets (the "
                                          "other players may be invisible): " + line));
            } else if (hosts_seed) {
                // (sent, the line shows in this game's chat too, as "you: ...")
                tell_ = TellLine(reason);
                tell_seed_ = want.seed;
                if (!hooks_.tell_others) lines_.push_back(tell_);
                // and loudly here, with what to do (#59: the guests did not know they played the base game)
                lines_.push_back(ChatSafe(NoSeedLine(want.seed, line), 400));
            } else {
                // A host or a player alone: in the chat too, not only in the Mods tab.
                lines_.push_back(ChatSafe("Randomizer: no seed, this game plays without it: " + line));
            }
        }
        if (!switch_note.empty()) loader_.NoteChanged(std::string(kFolder) + "/switch", switch_note);
        Say(std::move(line), log_detail);
        TellOthers();
    };
    const auto exit_text = [](int code) { return ExitText(code); };
    // A run ended by the game's close (Stop): not a failure. Nothing is said in the chat, told to the others or
    // remembered as failed; the half-made files go (the caller), and Decide builds the seed (or its refresh) again at
    // the next start, as its folder has no finished seed (or its tables are still not current).
    const auto closed = [&](std::string_view step) {
        {
            const std::lock_guard lock(mutex_);
            stopped_ = true;
        }
        Say("the seed's " + std::string(step) + " was ended by the game's close: the next start makes it again");
    };
    // OOTRR's own failure (player report: the tab cut the log's path off): the tab names the file plainly, the chat has
    // its full path (once per run) and its first error lines (#16), longshot_log.txt the path and OOTRR's last lines.
    const auto ootrr_failed = [&](const std::string& head, std::string_view reason, const std::string& output) {
        const std::string where = head + ": OOTRR's output is in " + CoopMods::ToUtf8(log);
        if (hooks_.log) {
            hooks_.log("randomizer: " + where);
            for (const std::string& l : LastLines(output, 10)) hooks_.log("randomizer: ootrr: " + l);
        }
        {
            const std::lock_guard lock(mutex_);
            if (!log_in_chat_) {
                log_in_chat_ = true;
                lines_.push_back(ChatSafe(where, 400));  // (the whole path: masked, not cut)
            }
            for (const std::string& l : ErrorLines(output, 5)) lines_.push_back(ChatSafe("OOTRR: " + l));  // what it said, each time
        }
        // (the problem report keeps only this line of the run: OOTRR's own words go with it, in the log alone)
        fail(SeeLogLine(head), reason, "; OOTRR said: " + OotrrSaid(output));
    };
    const auto read_log = [&] { return ReadTail(log, kTailBytes); };
    std::string ootrr_setting, game_setting;
    for (const CoopMods::SettingRow& s : loader_.Settings(kFolder)) {
        if (s.setting.key == "ootrr") ootrr_setting = s.value;
        if (s.setting.key == "game_folder") game_setting = s.value;
    }
    const auto ootrr = FindOotrr(ootrr_setting, hooks_.game_dir, root, hooks_.squadala_home);
    if (!ootrr) {
        return fail(ootrr_setting.empty()
                        ? OotrrMissingText(hooks_.game_dir, hooks_.squadala_home)
                        : "OOTRR not found at \"" + ootrr_setting + "\" (the OOTRR program setting): empty it to use "
                                                                    "the kit's own",
                    "OOTRR not found");
    }
    const auto game = FindGame(game_setting, hooks_.game_dir, hooks_.game_file);
    if (!game) {
        return fail(!game_setting.empty()
                        ? "no game files (Pack and System, or a .nup/.nx file) in \"" + game_setting +
                              "\" (the Game folder setting): empty it to use the kit's own"
                    : !hooks_.squadala_home.empty()
                        ? std::string("your game file (the .nup in Squadala's profile) is not there: start the game with "
                                      "\"Start Squadala.bat\" and drag your .nup into its window")
                        : std::string("the game's files (romfs beside the game, with Pack and System) are not there: "
                                      "build the kit's game again (Build-Hookshot-Coop)"),
                    "game files not found");
    }
    bool in_use = false;
    for (const CoopMods::Row& r : loader_.Rows()) {
        if (CoopMods::NameSame(r.name, plan.folder) && r.on_now) in_use = true;
    }
    if (in_use && !refresh) {
        return fail(plan.folder + " is in use by this game and not a finished seed: start the game again first",
                    "the seed's folder is in use: a restart is needed");
    }
    // A preset this OOTRR cannot make (#16): ours goes back to default (the change builds again: Work), the host's
    // is said plainly.
    if (hooks_.probe_presets) {
        const auto ok = ProbePresets(*ootrr, control);
        bool closing = false;
        {
            const std::lock_guard lock(mutex_);
            closing = stopped_;
        }
        if (closing) return closed("presets' try");  // (the seed is made at the next start)
        const std::string preset = want.preset.empty() ? "default" : want.preset;
        if (const auto it = ok.find(preset); it != ok.end() && !it->second && preset != "default") {
            bool hosts_preset = false;
            for (const CoopMods::SettingRow& s : loader_.Settings(kFolder)) {
                if (s.setting.key == "preset") hosts_preset = s.locked;
            }
            if (hosts_preset) {
                return fail("the host's Settings (" + preset + ") are not in this OOTRR yet: ask the host for another",
                            "the host's Settings preset is not in my OOTRR yet");
            }
            const std::string note = "Randomizer Settings " + preset + " are not in this OOTRR yet: back to default.";
            if (hooks_.log) hooks_.log("randomizer: " + note);
            {
                const std::lock_guard lock(mutex_);
                lines_.push_back(note);
            }
            Say(note);
            loader_.Set(kFolder, "preset", "default");
            return;
        }
    }
    std::error_code ec;
    const fs::path target = root / CoopMods::FromUtf8(plan.folder);
    if (!refresh) fs::remove_all(target, ec);  // a build cut off before: not in use (checked above)
    fs::remove(log, ec);
    Say(plan.why + " (about a minute)");
    if (hooks_.log) {   // (the log alone: the tab's line keeps the short name)
        for (const std::string& l : SettingsLogLines(want.seed, want.preset)) hooks_.log("randomizer: " + l);
    }
    const fs::path seed_file = control / (plan.folder + ".ootrr");
    const fs::path spoiler = control / (plan.folder + ".spoiler.txt");  // kept beside the seed file (kSpoilerFile)
    fs::remove(spoiler, ec);  // (one an older run left is not this generate's)
    const int made = hooks_.run(*ootrr, GenerateArgs(want.preset, want.seed, seed_file, spoiler), log);
    if (made == kStopped) {
        fs::remove(seed_file, ec);
        fs::remove(spoiler, ec);
        return closed("generate");
    }
    if (made != 0) {
        const std::string head = "OOTRR could not make the seed (" + exit_text(made) + ")";
        return ootrr_failed(head, head, read_log());
    }
    // A pasted Settings string with Silver Rupee shuffle on: OOTRR 0.8.2 makes the seed but its build fails on it
    // (owner 11-29). Said plainly before a build that cannot work; the seed file goes, so nothing half made stays.
    if (SeedSilverRupees(ReadAll(seed_file))) {
        fs::remove(seed_file, ec);
        fs::remove(spoiler, ec);
        return fail(std::string(kSilverRupeesLine), "the host's Settings string has Silver Rupee shuffle on");
    }
    if (!refresh && hooks_.in_coop && hooks_.in_coop() && HuntAlone(SeedSettings(ReadAll(seed_file)))) {
        fs::remove(seed_file, ec);
        fs::remove(spoiler, ec);
        return fail(kHuntAloneLine, "the host's Triforce Hunt does not require beating Ganon");
    }
    // Built in a stage beside the other mods' size tables (StageSizeTables), then moved in. ('_': Longshot never
    // loads it, if a closed game leaves it behind)
    const fs::path stage = control / "_seed-build";
    fs::remove_all(stage, ec);
    // fix-rando-players-0142: stamped as the tables shipped (MergeInputs: a mod's kept copy while the kit's merge has
    // one), which the start merge does not rewrite at each boot; BuiltCurrent takes it.
    const std::string stamp = MergeInputs(root, OtherSizeTables(root, loader_.Rows()));
    const std::vector<fs::path> merged_staged = MergedSeedTables(root, loader_.Rows());   // (StageSizeTables stages them)
    if (StageSizeTables(root, loader_.Rows(), stage) < 0) {
        fs::remove_all(stage, ec);
        return fail("could not copy the other mods' size tables into " + CoopMods::ToUtf8(stage),
                    "the other mods' size tables could not be copied");
    }
    const int built = hooks_.run(*ootrr, BuildArgs(seed_file, *game, stage, plan.folder, ExtraBehaviors(*ootrr)), log);
    const fs::path made_at = stage / CoopMods::FromUtf8(plan.folder);
    // A built seed into the mods folder (player row 1296: the move's error went unchecked, so a seed folder held
    // by another program, or a move that cannot be done, read as "could not build the seed (exit 0)"). A target left
    // from before (its remove above failed) goes first; a move a scanner holds for a moment is tried again; one that
    // cannot be done (another volume) is a copy. "" when the seed is there, else why not (the held file named).
    const auto MoveBuiltSeed = [&](const fs::path& from, const fs::path& to) -> std::string {
        std::error_code why;
        for (int attempt = 0; attempt < 3; ++attempt) {
            if (attempt > 0) std::this_thread::sleep_for(std::chrono::milliseconds(300 * attempt));
            std::error_code rec;
            if (fs::exists(to, rec)) fs::remove_all(to, rec);
            if (fs::exists(to, rec)) {
                why = rec ? rec : std::make_error_code(std::errc::directory_not_empty);
                continue;  // (still there: held)
            }
            why.clear();
            if (hooks_.rename) {
                hooks_.rename(from, to, why);
            } else {
                fs::rename(from, to, why);
            }
            if (!why) return {};
        }
        std::error_code rec;
        if (fs::exists(to, rec)) {
            // Something in it is open in another program: named, so the player knows what to close.
            for (fs::recursive_directory_iterator f(to, rec), last; !rec && f != last; f.increment(rec)) {
                std::error_code fec;
                if (!f->is_regular_file(fec)) continue;
                if (!fs::remove(f->path(), fec) && fec) {
                    return CoopMods::ToUtf8(f->path()) + " is held open by another program (close it, then start "
                           "the game again)";
                }
            }
            return "its old folder could not be removed (" + why.message() + ")";
        }
        std::error_code cec;
        if (hooks_.copy) {
            hooks_.copy(from, to, cec);
        } else {
            fs::copy(from, to, fs::copy_options::recursive | fs::copy_options::overwrite_existing, cec);
        }
        if (!cec && fs::is_regular_file(to / kSeedFile, rec)) {
            if (hooks_.log) hooks_.log("randomizer: " + plan.folder + " copied in (its move failed: " + why.message() + ")");
            return {};
        }
        return "the move failed (" + why.message() + ") and so did a copy (" +
               (cec ? cec.message() : std::string("no ") + kSeedFile + " after it") + ")";
    };
    bool table_changed = false;
    bool copied = true;
    // OOTRR's exit 0 with no seed in its folder (its stage): not built, whatever its exit says (player row 1296).
    // Said as that, not as "could not build (exit 0)", and a refresh keeps the seed's tables as they were.
    std::error_code mec;
    const bool made_seed = built == 0 && fs::is_regular_file(made_at / kSeedFile, mec);
    std::string move_failed;  // why the built seed could not go into target (it named the held file when one is)
    if (built == 0 && !made_seed) {
        copied = false;
    } else if (built == 0 && refresh) {
        // Only the new size table(s) over the seed's: its other files are the same seed's (and the game may be
        // reading them now); Longshot opens the table at its start, so this one plays after a restart.
        const fs::path from = made_at / "romfs" / "System" / "Resource";
        std::vector<fs::path> changed;
        std::error_code fec;
        for (fs::directory_iterator f(from, fec), last; !fec && f != last; f.increment(fec)) {
            const fs::path to = target / "romfs" / "System" / "Resource" / f->path().filename();
            if (ReadAll(f->path()) == ReadAll(to)) continue;
            std::error_code cec;
            fs::create_directories(to.parent_path(), cec);
            if (cec || !fs::copy_file(f->path(), to, fs::copy_options::overwrite_existing, cec)) copied = false;
            table_changed = true;
            changed.push_back(f->path().filename());
        }
        // The kit merged the pack's rows into this seed's actor tables and raised their sizes in the table just
        // replaced (merge_tables.py merge_rows, player report 144/145): their own copies go back, so the seed's files
        // agree again (the game is not left reading a merged table with too small a size); the kit's next start
        // merges them again, and a start without the kit shows the others as fairies and says why.
        // seed-rows-fit (part C): unless the new table was built with this seed's merged table staged (its raised
        // entries kept by OOTRR): then the merged files fit it and stay, and a start without the kit keeps the
        // other players' rows too.
        if (copied && table_changed && RefreshKeepsMerged(merged_staged, target, changed)) {
            if (hooks_.log) {
                hooks_.log("randomizer: " + plan.folder +
                           ": its new size table was built with the kit's merged one (raised entries kept): the merged "
                           "actor tables stay");
            }
        } else if (copied && table_changed) {
            const int back = PutBackKeptRows(target);
            if (back != 0 && hooks_.log) {
                hooks_.log("randomizer: " + plan.folder +
                           (back > 0 ? ": its own actor tables are back (the kit's next start merges the puppet rows "
                                       "in again)"
                                     : ": its own actor tables could not be put back (the kit's next start merges "
                                       "the puppet rows in again)"));
            }
        }
    } else if (built == 0) {
        move_failed = MoveBuiltSeed(made_at, target);
    }
    fs::remove_all(stage, ec);
    if (built == kStopped) {
        if (!refresh) fs::remove_all(target, ec);  // (a refresh keeps the seed as it was; the stage went above)
        return closed(refresh ? "refresh" : "build");
    }
    if (built == 0 && !made_seed) {
        if (!refresh) fs::remove_all(target, ec);  // (a refresh keeps the seed as it was)
        const std::string head = "OOTRR said it built the seed (exit 0) but wrote no " + std::string(kSeedFile) +
                                 " into " + plan.folder;
        return ootrr_failed(head, "OOTRR's build made no seed", read_log());
    }
    if (!move_failed.empty()) {
        fs::remove_all(target, ec);  // (only a new seed moves: a refresh copies its tables above)
        return fail("the built seed could not be moved into " + CoopMods::ToUtf8(target) + ": " + move_failed,
                    "the built seed could not be moved into the mods folder");
    }
    if (refresh && built == 0 && !copied) {
        return fail("the seed's new size table could not be copied into " + CoopMods::ToUtf8(target),
                    "the seed's size table could not be updated");
    }
    if (built != 0 || !fs::is_regular_file(target / kSeedFile, ec)) {
        if (!refresh) fs::remove_all(target, ec);  // (a refresh keeps the seed as it was)
        const std::string output = read_log();
        const std::string hint = BuildFailureHint(output);
        const std::string head = "OOTRR could not build the seed (" + exit_text(built) + ")";
        if (hint.empty()) return ootrr_failed(head, head, output);
        return fail(head + ": " + hint, hint == kSilverRupeesLine ? "the host's Settings string has Silver Rupee shuffle on"
                                                                  : "game files not version 1.1.1");
    }
    WriteText(target / kPresetFile, (want.preset.empty() ? std::string("default") : want.preset) + "\n");
    WriteText(target / kTablesFile, stamp);
    // For the players to share (player report: no spoiler log, no settings string to post): the seed's OOTRR1-
    // string (the seed file's; the preset's name when it has none) and OOTRR's spoiler log. settings.txt is written
    // last and always, so Decide does not make this seed again for it.
    std::error_code sec;
    if (fs::is_regular_file(spoiler, sec)) {
        fs::copy_file(spoiler, target / kSpoilerFile, fs::copy_options::overwrite_existing, sec);
        if (sec && hooks_.log) {
            hooks_.log("randomizer: " + std::string(kSpoilerFile) + " not copied into " + plan.folder);
        }
    } else if (hooks_.log) {
        hooks_.log("randomizer: OOTRR wrote no spoiler log for " + plan.folder);
    }
    const std::string settings = SeedSettings(ReadAll(seed_file));
    WriteText(target / kSettingsFile, (settings.empty() ? (want.preset.empty() ? std::string("default") : want.preset)
                                                        : settings) +
                                          "\n");
    {
        const std::lock_guard lock(mutex_);
        last_failed_.clear();
        tell_.clear();  // built after all: a line not sent yet is not true any more
    }
    if (!refresh) {
        loader_.NoteChanged(kFolder,
                            "Randomizer seed " + SeedWord(want.seed) + " is ready: start the game again to play it.");
        SayRestart(ReadyLine(want.seed));
    } else if (table_changed && in_use) {
        loader_.NoteChanged(kFolder, RefreshLine(want.seed));
        SayRestart(RefreshLine(want.seed));  // (HoldPack stays: this run's table is the old one)
    } else {
        Say(plan.why + ": done");
        if (in_use && hold_pack_.exchange(false) && hooks_.log) {
            hooks_.log("randomizer: " + plan.folder + "'s size table was right: the co-op puppets are made now");
        }
    }
}

bool Rando::PlaysSeed() const {
    std::lock_guard lock(mutex_);
    return plays_seed_;
}

bool Rando::SeedRead() const {
    std::lock_guard lock(mutex_);
    return !seed_text_.empty();
}

std::optional<std::string> Rando::PlacementAt(std::string_view location) const {
    std::lock_guard lock(mutex_);
    return SeedPlacement(seed_text_, location);
}

bool Rando::SeedTokensElsewhere() const {
    std::lock_guard lock(mutex_);
    return SeedTokensOffSkulltulas(seed_text_);
}

std::string Rando::PlayedSettings() const {
    std::lock_guard lock(mutex_);
    return SeedSettings(seed_text_);
}

bool Rando::SeedShufflesTrade() const {
    std::lock_guard lock(mutex_);
    return SeedTradeShuffle(seed_text_);
}

}  // namespace CoopRando
