// SPDX-License-Identifier: GPL-3.0-or-later
#include "coop_puppet_config.h"
#include "coop_char_ages.h"
#include "coop_char_slots.h"

#include <utility>

namespace CoopPuppetConfig {
namespace {

bool On(const std::string& v) {
    return !v.empty() && v != "0";
}

}  // namespace

CoopPuppet::PlannerSettings Settings(const EnvFn& env, const std::function<bool()>& pack_green,
                                     std::vector<std::string>* log, const PackTunicsFn& pack_tunics,
                                     const PackLookFn& pack_look) {
    CoopPuppet::PlannerSettings settings;
    // The test puppet has its own switch: the logs alone must not put a
    // second Link in the game (Alex's run of 2026-11-09 with the logs on).
    settings.debug = On(env("LICHII_COOP_TEST_PUPPET"));
    settings.debug_anim = On(env("LICHII_COOP_DEBUG_ANIM"));
    settings.as_vars_probe = On(env("LICHII_COOP_AS_VARS_PROBE"));
    settings.debug_voice = On(env("LICHII_COOP_DEBUG_VOICE"));
    if (auto actor = env("LICHII_COOP_PUPPET_ACTOR"); !actor.empty()) {
        settings.actor = std::move(actor);
    }
    // Row 11: ON unless turned off (0/off). Row 438 (owner, Coordinator #250, 0.13.2): carrying another player needs
    // it, and native-veto keeps co-op talk and chests working with it on (0.13.0/0.13.1 shipped it off: native-off-0130);
    // unset or a '#' line (v0.12.0's Linux update.sh adds new keys behind '#') is on. Only where the game has the input wraps (Hookshot) and only for a Link with the game's own
    // look (Planner::NativeShows); every other copy, and every copy after a failure this session, is the usual
    // puppet. CoopNativePlayerGame::Switch reads it the same way.
    const auto native = env("LICHII_COOP_NATIVE_PLAYER");
    settings.native_player = !(native == "0" || native == "off" || native == "OFF" || native == "Off");
    // design-native-copies-default-0144 P1 (Planner::PlainMove): on unless 0/off; =0 brings back the row-431 rule.
    const auto body = env("LICHII_COOP_NATIVE_BODY");
    settings.native_body = !(body == "0" || body == "off" || body == "OFF" || body == "Off");
    const auto keep = env("LICHII_COOP_FIGHT_KEEP");  // design-boss-target-all-0151 T1
    settings.fight_keep = !(keep == "0" || keep == "off" || keep == "OFF" || keep == "Off");
    // design-native-copies-uses-0144 U1 (Planner::LiveUse): on unless 0/off (CoopNativeInput::LiveUsesSwitch reads it
    // the same way for the words sent and given); =0: every use their look donor's, as before.
    const auto uses = env("LICHII_COOP_LIVE_USES");
    settings.live_uses = !(uses == "0" || uses == "off" || uses == "OFF" || uses == "Off");
    bool pack_plain = false;
    if (const auto tunics = env("LICHII_COOP_TUNICS"); tunics == "0" || tunics == "off") {
        settings.tunics = false;
    } else if (pack_tunics) {
        // A pack without the tunic puppets: the game refuses CoopPuppet_<Age>_<Colour>
        // (not in its ActorInfo), so every puppet is the plain one it has.
        if (const auto has = pack_tunics(); has && !*has) {
            settings.tunics = false;
            pack_plain = true;
            if (log != nullptr) {
                log->push_back("coop: the puppet pack has no tunic colours (made before them): every puppet is "
                               "the plain one; run make-puppet-pack again for the colours");
            }
        }
    }
    // Green players get CoopPuppet_<Age>_Green whenever the pack has both
    // (player report 47, 0.11.0: "whatever I picked we all were"). The plain
    // puppet's model is the game's Model/Player_<Age>.Player_<Age>.bfres, and
    // since colour-agree the kit (kit-paths.ps1 Set-KitSelfTunic,
    // puppet_pack/self_tunic.py) puts your own Link's model copy there at
    // every start, green or none included, naming your own S textures: the
    // plain puppet wore your own tunic, repainted live in the colour you
    // pick. Only with a pack that has the green puppets (an older pack must
    // not leave green players without a puppet; a pack with no tunic puppets
    // has none).
    settings.green_puppet = !pack_plain && pack_green();
    if (log != nullptr && !pack_plain) {
        const auto self = env("LICHII_COOP_SELF_TUNIC");
        log->push_back("coop: your Link wears " + (self.empty() ? std::string("green") : self) +
                       " at the start; green players " +
                       (settings.green_puppet ? "get CoopPuppet_<Age>_Green"
                                              : "get the plain puppet (the pack has no green puppet; make it again)"));
    }
    if (const auto items = env("LICHII_COOP_LOOK_ITEMS"); pack_look && items != "0" && items != "off") {
        auto look = pack_look();
        settings.look_items = std::move(look.actors);
        settings.look_copies = settings.look_items.empty() ? 0 : look.copies;
        settings.look_neutral = settings.look_items.empty() ? 0 : look.neutral;
        settings.look_twins = settings.look_items.empty() ? std::vector<std::string>{} : std::move(look.twins);
        if (log != nullptr && settings.look_copies > 0) {
            log->push_back("coop: the puppet pack has " + std::to_string(settings.look_items.size()) +
                           " coloured items in " + std::to_string(settings.look_copies) +
                           " copies (gear colours on the puppets)");
        }
    }
    if (log != nullptr) {
        log->push_back(std::string("coop: puppets on, actor ") +
                       (settings.actor.empty() ? "by age" : settings.actor) +
                       (settings.tunics  ? ""
                        : pack_plain     ? ", tunics off (the pack has none)"
                                         : ", tunics off (LICHII_COOP_TUNICS=0)") +
                       (settings.native_player && settings.actor.empty()
                            ? ", native player: a Link with the game's own look moves as the game's own Link "
                              "where the game has the input wraps (LICHII_COOP_NATIVE_PLAYER=0 turns it off)"
                            : "") +
                       (settings.debug ? ", test puppet beside you" : ""));
    }
    return settings;
}

}  // namespace CoopPuppetConfig

#ifdef LICHII_COOP

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "common/fs/path_util.h"
#include "coop_pack_dir.h"
#include "common/logging.h"
#include "coop_background_scan.h"
#include "coop_manifest_cache.h"
#include "coop_pvp_native.h"
#include "coop_pvp_native_game.h"
#include "coop_mod_data.h"  // design-custom-models-0145: MOD_DATA coop/skin (our own model)

namespace CoopPuppetConfig {
namespace {

std::string Env(const char* name) {
#ifdef _MSC_VER
    char* value = nullptr;
    std::size_t size = 0;
    if (_dupenv_s(&value, &size, name) != 0 || value == nullptr) {
        return {};
    }
    std::string out(value);
    std::free(value);
    return out;
#else
    const char* value = std::getenv(name);
    return value != nullptr ? std::string(value) : std::string();
#endif
}

// Every mod folder's coop_puppet.json under LoadDir/<title id>, as
// coop_spawn's PackStandIns looks. LoadDir is the emulator's load/ or
// Hookshot's mods\contents (hookshot/compat/common/fs/path_util.h).
// Row 407: read once and kept (coop_manifest_cache.h); again only when a file's size or write time changes. The
// owner's pack's manifest is 16 MB and the game's present thread asks every 10 s (PickGuardFrame).
CoopManifestCache::Cache& Manifests() {
    static CoopManifestCache::Cache cache;
    return cache;
}
std::vector<std::string_view> PackManifests() {
    return Manifests().Texts(CoopPackDir::ModsDir());
}

bool PackGreenPuppets() {
    for (const auto& text : PackManifests()) {
        if (CoopPuppet::PackHasGreenPuppets(text)) {
            return true;
        }
    }
    return false;
}

// Any manifest with tunic puppets; std::nullopt with no manifest at all.
std::optional<bool> PackTunicPuppets() {
    const auto manifests = PackManifests();
    if (manifests.empty()) {
        return std::nullopt;
    }
    for (const auto& text : manifests) {
        if (CoopPuppet::PackHasTunicPuppets(text)) {
            return true;
        }
    }
    return false;
}

// The first manifest with quiet scenes.
std::vector<std::string> PackQuiet() {
    for (const auto& text : PackManifests()) {
        if (auto scenes = CoopPuppet::PackQuietScenes(text); !scenes.empty()) {
            return scenes;
        }
    }
    return {};
}

// The character puppets of every manifest (the Character Select mod's characters, tools/puppet_pack).
std::vector<std::string> PackCharacters() {
    std::vector<std::string> out;
    for (const auto& text : PackManifests()) {
        for (auto& name : CoopPuppet::PackCharacterActors(text)) {
            out.push_back(std::move(name));
        }
    }
    std::sort(out.begin(), out.end());
    out.erase(std::unique(out.begin(), out.end()), out.end());
    return out;
}

// The Character Select folder a manifest names ("characters": {"mod": "<folder>", ...}); "" when none.
std::string PackCharacterMod(std::string_view manifest) {
    const auto chars = manifest.find("\"characters\"");
    if (chars == std::string_view::npos) return {};
    const auto key = manifest.find("\"mod\"", chars);
    if (key == std::string_view::npos) return {};
    const auto colon = manifest.find(':', key + 5);
    const auto open = colon == std::string_view::npos ? colon : manifest.find('"', colon);
    const auto close = open == std::string_view::npos ? open : manifest.find('"', open + 1);
    if (close == std::string_view::npos) return {};
    return std::string(manifest.substr(open + 1, close - open - 1));
}

// The folders whose subfolders are mods: beside the pack (LoadDir/<title>) and, for Hookshot's mods/contents layout,
// in mods. The character functions below look here.
std::vector<std::filesystem::path> ModRoots() {
    std::filesystem::path load = Common::FS::GetEdenPath(Common::FS::EdenPath::LoadDir);
    if (load.filename().empty()) load = load.parent_path();
    std::vector<std::filesystem::path> roots{CoopPackDir::ModsDir()};
    // Longshot v3 (mods/contents/<title id>): also mods. Longshot 4 (<profile>/mods) and Lichii: the one folder.
    if (load.filename() == "contents" && roots.front().parent_path() == load) roots.push_back(load.parent_path());
    return roots;
}

// The mod's stored character numbers -> the pack's model files, from every manifest (PackCharacterNumbers), each one
// kept only while its model file is on disk in that mod's romfs/Model (C #58, lane 051234: a pack made while the NPC
// characters were there, then a UI-only kit, must never let a pick or a puppet name a model that is gone). The mod is
// looked for where tools/puppet_pack find_characters looks: beside the pack (LoadDir/<title>) and, for Hookshot's
// mods/contents layout, in mods.
std::map<std::uint16_t, std::uint16_t> PackCharacterFiles() {
    // Row 407: each manifest's mod and numbers parsed once (PerText), each mod's Model folder listed once a call (in
    // place of a look per number, age and root: up to 456 for the owner's 114 characters).
    struct Parsed {
        std::string mod;
        std::map<std::uint16_t, std::uint16_t> numbers;
    };
    static CoopManifestCache::PerText<Parsed> parsed;
    std::map<std::uint16_t, std::uint16_t> out;
    const auto roots = ModRoots();
    for (const auto& text : PackManifests()) {
        const Parsed& p = parsed.Get(text, [](std::string_view t) {
            Parsed made{PackCharacterMod(t), {}};
            if (!made.mod.empty()) made.numbers = CoopPuppet::PackCharacterNumbers(t);
            return made;
        });
        const std::string& mod = p.mod;
        if (mod.empty() || mod.find_first_of("/\\") != std::string::npos || mod == "." || mod == "..") continue;
        std::vector<std::set<std::string>> models;
        for (const auto& root : roots) models.push_back(CoopManifestCache::FileNames(root / mod / "romfs" / "Model"));
        for (const auto& [number, file] : p.numbers) {
            bool there = false;
            char name[64];
            for (const char* v : {"Child", "Adult"}) {
                std::snprintf(name, sizeof name, "Player_%s_C%03u.Player_%s.bfres.zs", v, static_cast<unsigned>(file), v);
                const std::string key = CoopManifestCache::Lower(name);
                for (const auto& names : models) {
                    if (names.count(key) != 0) there = true;
                }
            }
            if (there) out.emplace(number, file);
        }
    }
    return out;
}

// A manifest of a pack built with perception.
bool PackPerceived() {
    for (const auto& text : PackManifests()) {
        if (CoopPuppet::PackPerception(text)) {
            return true;
        }
    }
    return false;
}

// Every pack's actors that have a body (build.py --puppet-body, and --puppet-pvp's `_Pvp` copies).
std::vector<std::string> PackBodyActors() {
    std::vector<std::string> out;
    for (const auto& text : PackManifests()) {
        for (auto& name : CoopPuppetBody::PackBodyActors(text)) {
            out.push_back(std::move(name));
        }
    }
    return out;
}

// Every pack's no-lift twins (build.py, beside each lifting young copy; row 317's safety net), sorted.
// Every pack's carry twins (build.py --puppet-carry, beside each lifting young copy; row 7), sorted.
std::vector<std::string> PackCarryActors() {
    std::vector<std::string> out;
    for (const auto& text : PackManifests()) {
        for (auto& name : CoopPuppet::PackCarryActors(text)) {
            out.push_back(std::move(name));
        }
    }
    std::sort(out.begin(), out.end());
    out.erase(std::unique(out.begin(), out.end()), out.end());
    return out;
}

std::vector<std::string> PackNoLiftActors() {
    std::vector<std::string> out;
    for (const auto& text : PackManifests()) {
        for (auto& name : CoopPuppet::PackNoLiftActors(text)) {
            out.push_back(std::move(name));
        }
    }
    std::sort(out.begin(), out.end());
    out.erase(std::unique(out.begin(), out.end()), out.end());
    return out;
}

// The first manifest with blade copies.
CoopPuppet::LookItems PackBlades() {
    for (const auto& text : PackManifests()) {
        if (auto items = CoopPuppet::PackLookItems(text, "blade_items"); items.copies > 0) {
            return items;
        }
    }
    return {};
}

// The first manifest with item copies.
CoopPuppet::LookItems PackLook() {
    for (const auto& text : PackManifests()) {
        if (auto items = CoopPuppet::PackLookItems(text); items.copies > 0) {
            return items;
        }
    }
    return {};
}

}  // namespace

bool HasPack() { return !PackManifests().empty(); }
std::vector<std::string> PackManifestTexts() {
    const auto views = PackManifests();
    return std::vector<std::string>(views.begin(), views.end());
}

CoopPuppet::LookItems LookItems() {
    const std::string items = Env("LICHII_COOP_LOOK_ITEMS");
    return items == "0" || items == "off" ? CoopPuppet::LookItems{} : PackLook();
}

namespace {
// The Character Select mod's folder (the first one with a characters.json, beside the pack or in mods: where
// tools/puppet_pack find_characters looks), or empty.
std::filesystem::path CharacterModFolder() {
    std::error_code ec;
    for (const auto& root : ModRoots()) {
        for (std::filesystem::directory_iterator it(root, ec), end; !ec && it != end; it.increment(ec)) {
            std::error_code fec;
            if (std::filesystem::is_regular_file(it->path() / "characters.json", fec)) return it->path();
        }
    }
    return {};
}
std::optional<std::string> ReadWhole(const std::filesystem::path& file) {
    std::ifstream in(file, std::ios::binary);
    if (!in) return std::nullopt;
    std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    if (in.bad()) return std::nullopt;
    return text;
}

// Row 519 (3.2): our own pick's map = the Character Select mod's own romfs/Model files (CoopCharAges::OwnFiles), never
// the pack's: the pack's map is only for other players' puppets (CharacterFiles). No such mod: an empty map (every NPC
// pick has no model here: Link, rows 239-241). characters.json there but unreadable or damaged: nothing (unknown: a pick
// is kept). Scanned on the worker every 600 frames: the list's parse is kept per text, the Model folder listed once a
// call (as PackCharacterFiles).
std::optional<std::map<std::uint16_t, std::uint16_t>> OwnCharacterFiles() {
    const auto mod = CharacterModFolder();
    if (mod.empty()) return std::map<std::uint16_t, std::uint16_t>{};
    const auto text = ReadWhole(mod / "characters.json");
    if (!text) return std::nullopt;
    static std::mutex mutex;
    static bool parsed = false, parsed_ok = false;
    static std::string parsed_text;
    static std::vector<CoopCharAges::CharacterRow> parsed_rows;
    std::vector<CoopCharAges::CharacterRow> rows;
    {
        std::lock_guard lock(mutex);
        if (!parsed || parsed_text != *text) {
            parsed_rows.clear();
            parsed_ok = CoopCharAges::detail::ReadRows(*text, parsed_rows);
            parsed_text = *text;
            parsed = true;
        }
        if (!parsed_ok) return std::nullopt;
        rows = parsed_rows;
    }
    return CoopCharAges::OwnFilesOfRows(rows, CoopManifestCache::FileNames(mod / "romfs" / "Model"));
}

// The Character Select mod's characters.json text (the first one found where OwnCharacterFiles looks), or empty.
std::string CharacterListText() {
    const auto mod = CharacterModFolder();
    if (mod.empty()) return {};
    return ReadWhole(mod / "characters.json").value_or(std::string{});
}

CoopBackgroundScan::Scan<CharacterScan>& CharacterScans() {
    // Never destroyed: CoopHook::Shutdown stops and joins it (StopCharacterScans) before any static goes. Longshot ends
    // the game with ExitProcess, which kills the worker before the module's static destructors run
    // (hookshot/src/coop_exit_thread.h): a destructor's join there could wait on a lock the dead worker held.
    static auto* scans = new CoopBackgroundScan::Scan<CharacterScan>(
        [] {
            CharacterScan out;
            out.own = OwnCharacterFiles();
            out.list = CharacterListText();
            out.pack = PackCharacterFiles();
            out.has_pack = HasPack();
            return out;
        },
        [](const char* what) {
            static bool said = false;   // (the worker alone)
            if (!std::exchange(said, true)) LOG_ERROR(Core, "coop: characters: the mods folders not scanned: {}", what);
        });
    return *scans;
}
}  // namespace

void RescanCharacters() { CharacterScans().Request(); }
void StopCharacterScans() { CharacterScans().Stop(); }
std::shared_ptr<const CharacterScan> Characters() { return CharacterScans().Latest(); }
std::shared_ptr<const CharacterScan> CharactersWait() { return CharacterScans().First(); }

std::optional<std::string> CharselValuesText() {
    for (const auto& root : ModRoots()) {
        if (auto text = ReadWhole(root / "coop-charsel-values.txt")) return text;
    }
    return std::nullopt;
}

void NoteWantedPick(std::int32_t pick) {
    if (pick <= 0) return;
    const auto mod = CharacterModFolder();
    if (mod.empty()) return;
    std::ofstream out(mod.parent_path() / "coop-charsel-wanted.txt", std::ios::binary | std::ios::trunc);
    if (out) out << "coop-charsel-wanted 1\npick " << pick << "\n";
}

// A manifest of a pack built with --puppet-pvp (native puppets phase 4).
// Row 11 G2: a pack whose manifest lists both CoopNative_<Age> copies (tools/puppet_pack/native_copy.py).
bool PackNativeCopies() {
    for (const auto& text : PackManifests()) {
        if (CoopNativePlayer::PackNativeCopies(text)) {
            return true;
        }
    }
    return false;
}

// Row 707 phase 2: a manifest whose native copies step by themselves ("native_footsteps": "puppet").
bool PackNativeOwnSteps() {
    for (const auto& text : PackManifests()) {
        if (CoopNativePlayer::PackNativeOwnSteps(text)) {
            return true;
        }
    }
    return false;
}

// rc17 (native-pvp-0130): a manifest that also lists both CoopNative_<Age>_Pvp.
bool PackNativePvpCopies() {
    for (const auto& text : PackManifests()) {
        if (CoopNativePlayer::PackNativePvpCopies(text)) {
            return true;
        }
    }
    return false;
}

bool PackPvp() {
    for (const auto& text : PackManifests()) {
        if (CoopPvpNative::PackHasPvp(text)) {
            return true;
        }
    }
    return false;
}

void Configure(bool perceived_safe) {
    CoopPvpNativeGame::SetPackPvp(PackPvp());
    std::vector<std::string> lines;
    auto settings = Settings(Env, PackGreenPuppets, &lines, PackTunicPuppets, PackLook);
    settings.null_reads_zero = perceived_safe;
    if (const auto v = Env("LICHII_COOP_BLADE_COPIES"); v != "0" && v != "off") {
        auto blades = PackBlades();
        settings.blade_items = std::move(blades.actors);
        settings.blade_copies = settings.blade_items.empty() ? 0 : blades.copies;
        settings.blade_twins = settings.blade_items.empty() ? std::vector<std::string>{} : std::move(blades.twins);
        lines.push_back(settings.blade_copies > 0
                            ? "coop: the puppet pack has blade copies of " + std::to_string(settings.blade_items.size()) +
                                  " swords for " + std::to_string(settings.blade_copies) +
                                  " player numbers: every puppet's blade is its own"
                            : std::string("coop: the puppet pack has no blade copies (make it again): a puppet without "
                                          "gear colours shows its sword's blade only while yours is out"));
    }
    if (!perceived_safe) {
        lines.push_back("coop: null-pointer reads cannot give 0 here: other players' Hookshot and Longshot stay off "
                        "their puppets (issue 232)");
    }
    // Character Select: a player's picked character on their puppet. LICHII_COOP_CHARACTERS=0: off.
    if (const auto v = Env("LICHII_COOP_CHARACTERS"); v != "0" && v != "off") {
        settings.character_actors = PackCharacters();
        settings.character_files = PackCharacterFiles();
        for (const auto& text : PackManifests()) {
            for (auto& name : CoopNativePlayer::PackNativeCharacters(text)) {
                settings.native_characters.push_back(std::move(name));
            }
        }
        std::sort(settings.native_characters.begin(), settings.native_characters.end());
        settings.native_characters.erase(
            std::unique(settings.native_characters.begin(), settings.native_characters.end()),
            settings.native_characters.end());
        for (const auto& text : PackManifests()) {
            if (const auto colours = CoopPuppet::PackCharacterColours(text)) {
                settings.character_apply = colours->first;
                settings.character_apply_head = colours->second;
            }
        }
        for (const auto& text : PackManifests()) {
            for (auto& [actor, list] : CoopPuppet::PackSoundLists(text)) {
                settings.sound_lists.emplace(actor, std::move(list));
            }
        }
        if (!settings.sound_lists.empty()) {
            lines.push_back("coop: the puppet pack gives " + std::to_string(settings.sound_lists.size()) +
                            " puppets their own sound lists: each character speaks with its own voice");
        }
        if (!settings.character_actors.empty()) {
            lines.push_back("coop: the puppet pack has " + std::to_string(settings.character_actors.size()) +
                            " puppets for the Character Select mod's characters: a player who picked one is shown "
                            "as that character");
        }
        if (!settings.native_characters.empty()) {
            // (the list holds their PvP twins CoopNative_<Age>_C<nnn>_Pvp too: counted apart)
            const auto twins = static_cast<std::size_t>(
                std::count_if(settings.native_characters.begin(), settings.native_characters.end(),
                              [](const std::string& n) { return CoopPvpNative::IsPvpActor(n); }));
            lines.push_back("coop: the puppet pack has " + std::to_string(settings.native_characters.size() - twins) +
                            " real Players for those characters (G4; " + std::to_string(twins) +
                            " PvP twins): with the real Player on, a player who picked one is a real Player with "
                            "that character's model");
        }
    }
    // design-custom-models-0145: the custom models this pack has (each coop_puppet.json "skins") and the one we wear
    // (LICHII_COOP_SKIN, the kit's coop-model.txt), sent as MOD_DATA coop/skin so a player with the same files sees
    // it. LICHII_COOP_SKINS=0: off (none shown, none sent).
    {
        const auto off = Env("LICHII_COOP_SKINS");
        std::optional<CoopSkins::Value> own;
        if (off != "0" && off != "off") {
            for (const auto& text : PackManifests()) {
                for (auto& s : CoopSkins::PackSkins(text)) settings.skins.push_back(std::move(s));
            }
            if (!settings.skins.empty()) {
                std::string ids;
                for (const auto& s : settings.skins) ids += (ids.empty() ? "" : ", ") + s.id;
                lines.push_back("coop: custom models: the puppet pack has " + std::to_string(settings.skins.size()) +
                                " installed (" + ids + "): a player wearing one of them is shown in it");
                // Phase 3: their real Player copies (lifted and carried by the game's own lift), the cap of models shown
                // at once (N2), and the pack-form ones that take no pose copy (N4).
                for (const auto& text : PackManifests()) {
                    for (auto& name : CoopNativePlayer::PackNativeSkins(text)) settings.native_skins.push_back(std::move(name));
                }
                std::sort(settings.native_skins.begin(), settings.native_skins.end());
                settings.native_skins.erase(std::unique(settings.native_skins.begin(), settings.native_skins.end()),
                                            settings.native_skins.end());
                settings.skins_cap = CoopSkins::CapFrom(Env("LICHII_COOP_SKINS_MAX"));
                std::size_t posed = 0;
                for (const auto& s : settings.skins) posed += s.own_skeleton ? 0 : 1;
                lines.push_back("coop: custom models: " + std::to_string(settings.native_skins.size()) +
                                " real Player copies (lift and carry), at most " + std::to_string(settings.skins_cap) +
                                " models shown at once (lowest player numbers first), " + std::to_string(posed) + " of " +
                                std::to_string(settings.skins.size()) + " with Link's skeleton (posed as Link)");
            }
            if (const auto id = Env("LICHII_COOP_SKIN"); !id.empty()) {
                own = CoopSkins::Own(settings.skins, id);
                for (const auto& s : settings.skins) {
                    if (own && s.id == own->id && s.hash == own->hash) settings.game_gear = s.game_gear;
                }
                lines.push_back(own ? "coop: custom models: you wear " + own->id + " (files " +
                                          CoopSkins::HashHead(own->hash) +
                                          "): players with the same model installed see it"
                                    : "coop: custom models: you chose " + id + ", which the puppet pack has not "
                                      "made (its line in the pack's make says why): the others see you as Link");
            }
            // Phase 2: "Show others' custom models" Off (LICHII_COOP_OTHERS_MODELS=0): every other player as without a
            // model; ours is still worn and sent.
            if (const auto others = Env("LICHII_COOP_OTHERS_MODELS");
                (others == "0" || others == "off") && !settings.skins.empty()) {
                settings.skins.clear();
                lines.push_back("coop: custom models: Show others' custom models is off: every other player as Link");
            }
        }
        const auto bytes = own ? CoopSkins::Encode(*own) : std::vector<std::uint8_t>{};
        if (const auto r = CoopModData::Set(CoopModData::kCoopModId, CoopModData::kSkinKey, bytes);
            r != CoopModData::SetResult::done) {
            lines.push_back(std::string("coop: custom models: not sent (") + CoopModData::Words(r) + ")");
        }
    }
    // Row 11 G2: a remote copy is only ever the pack's CoopNative_<Age> (off this game's world), never the plain
    // Player_<Age>: a pack made before them keeps every copy on the puppet.
    if (settings.native_player && !PackNativeCopies()) {
        settings.native_player = false;
        lines.push_back("coop: native player: the puppet pack has no CoopNative copies (made before row 11 G2): "
                        "every copy stays the puppet");
    }
    // rc17 (native-pvp-0130): PvP is on by default; the native copy's _Pvp twin keeps the real Player under PvP.
    const bool native_pvp = settings.native_player && PackNativePvpCopies();
    CoopPuppet::SetNativePvpCopies(native_pvp);
    // Row 707 phase 2: copies with their own footstep param get no relayed step names (one source per step).
    const bool own_steps = settings.native_player && PackNativeOwnSteps();
    CoopPuppet::SetNativeOwnSteps(own_steps);
    // design-native-copies-uses-0144 U1/U2: the harmless gear twins (<item>_CopyGear, every sensor NoHit) a remote
    // player's real Player wears (Director::WornWant); its sword family plays live only with its twin worn.
    {
        std::vector<std::string> gear;
        if (settings.native_player) {
            for (const auto& text : PackManifests()) {
                for (auto& name : CoopNativePlayer::PackNativeGear(text)) gear.push_back(std::move(name));
            }
        }
        if (settings.native_player) {
            lines.push_back("coop: native player: " + std::to_string(gear.size()) + " harmless gear twins in the pack "
                            "(native_gear): " + (gear.empty() ? std::string("their copies' sword swings stay on their donor")
                                                              : std::string("their real Player copies wear them")) +
                            "; live uses " + (settings.live_uses ? "on" : "off (LICHII_COOP_LIVE_USES=0)"));
        }
        CoopPuppet::SetNativeGear(std::move(gear));
    }
    if (settings.native_player) {
        lines.push_back(own_steps ? "coop: native player: the copies step by themselves (the pack's own footstep "
                                    "param): their player's relayed steps are not started on them"
                                  : "coop: native player: the copies keep the player's footstep param: their "
                                    "player's relayed steps play on them");
    }
    if (settings.native_player) {
        lines.push_back(native_pvp ? "coop: native player: the pack has CoopNative_<Age>_Pvp: with PvP on, a player's "
                                     "copy stays the real Player (its _Pvp twin)"
                                   : "coop: native player: the pack has no CoopNative_<Age>_Pvp (made before rc17): "
                                     "with PvP on, every copy is the puppet's _Pvp copy");
    }
    if (settings.actor.empty()) {  // (row 11: also with the real Player on: it is per player, the rest plain)
        settings.quiet_scenes = PackQuiet();
        if (!settings.quiet_scenes.empty()) {
            std::string names;
            for (const auto& s : settings.quiet_scenes) {
                names += (names.empty() ? "" : ", ") + s;
            }
            lines.push_back("coop: puppets are seen by enemies; quiet puppets (no guard sees them) in " + names);
        }
        settings.body_actors = PackBodyActors();
        settings.no_lift_actors = PackNoLiftActors();
        if (!settings.no_lift_actors.empty()) {
            lines.push_back("coop: the puppet pack has " + std::to_string(settings.no_lift_actors.size()) +
                            " no-lift twins (a lifting copy the game drops 3x is shown without lifting)");
        }
        settings.carry_actors = PackCarryActors();
        if (!settings.carry_actors.empty()) {
            lines.push_back("coop: the puppet pack has " + std::to_string(settings.carry_actors.size()) +
                            " carry twins (a carried young player in Ruto's carried pose; one the game does not make "
                            "-> the plain copies)");
        }
        settings.perceived = PackPerceived();  // row 177: a hit's attacker may be the hitter's puppet
        if (!perceived_safe && PackPerceived()) {
            settings.quiet_everywhere = true;
            lines.push_back("coop: null-pointer reads cannot give 0 here (HOS_COOP_NULL_READS=0, or the guest's first "
                            "MB is not free): quiet puppets everywhere, enemies see only their own Link");
        }
    }
    for (const auto& line : lines) {
        LOG_INFO(Core, "{}", line);
    }
    // docs/puppet.md names LICHII_COOP_DEBUG_EQUIP for the equipment slots; the
    // switch the code has is LICHII_COOP_DEBUG_PUPPET (the same lines). Either
    // turns them on.
    const std::string verbose = Env("LICHII_COOP_DEBUG_PUPPET").empty() ? Env("LICHII_COOP_DEBUG_EQUIP")
                                                                      : Env("LICHII_COOP_DEBUG_PUPPET");
    CoopPuppet::Configure(std::move(settings), On(verbose),
                          [](const std::string& line) { LOG_INFO(Core, "{}", line); });
    // fix-fairy-no-pack-0142: a pack actor's refused create names the missing pack, not a guess.
    CoopPuppet::TheDirector().SetRefusedWhy(CoopPackDir::PackMissingWhy());
    // design-no-pack-visible-players-0143 rule (a): no puppet pack known at start: other players are the game's own
    // pause-menu Link (PouchPlayer_<Age>) from their first create, not names only.
    const std::string missing = CoopPackDir::PackMissingWhy();
    CoopPuppet::TheDirector().SetStandInPack(!HasPack() || !missing.empty(), missing);
}

}  // namespace CoopPuppetConfig

#endif  // LICHII_COOP
