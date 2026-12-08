// SPDX-License-Identifier: GPL-3.0-or-later
// hookshot/compat: the emulator's folders, as a Hookshot game folder has them.
// ConfigDir: this game's own co-op folder, CoopFiles::PlayerDir() (the folder of the coop.ini the module reads:
// on v4 the bridge's choice, patches-v4 0028, so a local co-op player 2-4's <profile>/squadala). Before, it was the
// game folder (the module home) for every game, so CoopHook::Start read the module home's coop.ini (no server) while
// the Multiplayer tab read the profile's, and player 2 never joined player 1 (0.14.0-rc1: "not in the same world").
// LoadDir: mods\contents, so LoadDir\0400486024DEC000\<mod>\romfs is a mod Hookshot loads (its host/mods.c takes
// that deeper layout too).
#pragma once
#include <filesystem>

#include "coop_runtime.h"

namespace CoopFiles {
std::filesystem::path PlayerDir();   // (coop_pause_files.cpp)
}

namespace Common::FS {
enum class EdenPath { ConfigDir, LoadDir };
inline std::filesystem::path GetEdenPath(EdenPath which) {
    return which == EdenPath::LoadDir ? CoopRuntime::GameDir() / "mods" / "contents" : CoopFiles::PlayerDir();
}
}  // namespace Common::FS
