// SPDX-License-Identifier: GPL-3.0-or-later
// The folder whose subfolders are the mods the game reads: each mod's coop_puppet.json, coop_form_names.txt,
// coop_rooms.txt, coop_maps.txt and coop_hud (the co-op puppet pack's), and the Character Select mod.
// Lichii: the emulator's load/<title id>. Hookshot: where the game itself reads the pack (CoopProfileMods::ModsDir):
// Longshot 4 <profile>/mods (design-v4-kit-mods P2), Longshot v3 <game>/mods/contents/<title id>.
// Every pack reader takes its folder from here (fix-form-menu-access: on Longshot 4 they still looked in
// <game>/mods/contents/<title id>, found no pack, and the forms menu, form copies, stand-ins, rooms, maps, HUD and the
// pack's manifest rows were all off).
#pragma once
#include <filesystem>
#include <string>
#include <string_view>

#ifdef COOP_HOOKSHOT
#include "coop_profile_mods.h"
#include "coop_runtime.h"
#else
#include "common/fs/path_util.h"
#endif

namespace CoopPackDir {

inline std::filesystem::path ModsDir() {
#ifdef COOP_HOOKSHOT
    return CoopProfileMods::ModsDir(CoopRuntime::GameDir());
#else
    return Common::FS::GetEdenPath(Common::FS::EdenPath::LoadDir) / "0400486024DEC000";
#endif
}

// fix-fairy-no-pack-0142: why the pack's actors cannot be made here, in CoopProfileMods::PackMissingLine's words
// without its "coop: look: " head ("no puppet pack at <profile>/mods/coop-puppet (Longshot 4) ..."), or "" with the
// pack in place. Lichii: "" (its pack is any mod folder under load/<title id>: not known to be missing).
inline std::string PackMissingWhy() {
#ifdef COOP_HOOKSHOT
    std::string line = CoopProfileMods::PackMissingLine(CoopRuntime::GameDir());
    constexpr std::string_view kHead = "coop: look: ";
    if (line.rfind(kHead, 0) == 0) line.erase(0, kHead.size());
    return line;
#else
    return {};
#endif
}

}  // namespace CoopPackDir
