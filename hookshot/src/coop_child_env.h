// SPDX-License-Identifier: GPL-3.0-or-later
// The environment of the helper programs the module starts on Linux (fix-linux-child-env-steam-0152, row 2098): the
// kit's Python (the start merge and its zstandard probe, coop_start_merge_os.cpp Spawn), OOTRR (CoopRando::RunProgram)
// and the clipboard tools (coop_clipboard_posix.cpp). A game started from Steam (a non-Steam game shortcut, Game Mode)
// carries Steam's LD_PRELOAD (its 32- and 64-bit overlay: every 64-bit helper's ld.so then printed "ERROR: ld.so:
// object '.../steamrt32/gameoverlayrenderer.so' from LD_PRELOAD cannot be preloaded (wrong ELF class: ELFCLASS32):
// ignored."), Steam runtime folders in LD_LIBRARY_PATH (its libssl/libcurl/libpython for programs that are not Steam's)
// and PYTHON* values. The game keeps them (the overlay and Steam Input in the game are wanted); a helper gets none.
// Not used for the Steam link helper (coop_steam_link.cpp: it needs Steam's own environment) nor for local co-op's
// launcher (coop_local_start_os.cpp: it starts games; the kit's lib.sh cleans its own helpers). Header only, no OS calls
// but FromEnviron, so the rules are tested on every OS (tests/hookshot/child_env_test.cpp).
#pragma once

#include <initializer_list>
#include <string>
#include <string_view>
#include <vector>

#ifndef _WIN32
extern char** environ;
#endif

namespace CoopChildEnv {

// A folder of Steam's runtime or client (the same words as the kit's lib.sh kit_helper_env).
inline bool SteamRuntimeDir(std::string_view dir) {
    for (std::string_view w : {"steamrt", "steam-runtime", "ubuntu12_32", "ubuntu12_64", "pressure-vessel", "/.steam/",
                               "/Steam/"}) {
        if (dir.find(w) != std::string_view::npos) return true;
    }
    return false;
}

// `base` ("NAME=value" each) for a helper: without LD_PRELOAD and every PYTHON* name, LD_LIBRARY_PATH without Steam's
// folders (and without empty parts; gone when nothing is left). Everything else (PATH, HOME, XDG_*, DISPLAY,
// WAYLAND_DISPLAY, DBUS_*, proxies, LANG) as it was, in the same order.
inline std::vector<std::string> Clean(const std::vector<std::string>& base) {
    std::vector<std::string> out;
    out.reserve(base.size());
    for (const std::string& e : base) {
        const std::size_t eq = e.find('=');
        const std::string_view name = std::string_view(e).substr(0, eq);
        if (name == "LD_PRELOAD" || name.rfind("PYTHON", 0) == 0) continue;
        if (name == "LD_LIBRARY_PATH" && eq != std::string::npos) {
            std::string kept;
            std::string_view rest = std::string_view(e).substr(eq + 1);
            for (;;) {
                const std::size_t colon = rest.find(':');
                const std::string_view part = rest.substr(0, colon);
                if (!part.empty() && !SteamRuntimeDir(part)) {
                    if (!kept.empty()) kept += ':';
                    kept += part;
                }
                if (colon == std::string_view::npos) break;
                rest.remove_prefix(colon + 1);
            }
            if (!kept.empty()) out.push_back("LD_LIBRARY_PATH=" + kept);
            continue;
        }
        out.push_back(e);
    }
    return out;
}

// A helper's output line for the game's log: the loader's own notice of an LD_PRELOAD object it skipped ("ERROR: ld.so:
// object ... from LD_PRELOAD cannot be preloaded (...): ignored.", glibc's words) is no error of the helper: it is said
// as "ld.so note (not an error): ...". Every other line as it is.
inline std::string LoaderNote(std::string_view line) {
    constexpr std::string_view head = "ERROR: ld.so: ";
    if (line.rfind(head, 0) == 0 && line.find("from LD_PRELOAD cannot be preloaded") != std::string_view::npos) {
        return "ld.so note (not an error): " + std::string(line.substr(head.size()));
    }
    return std::string(line);
}

#ifndef _WIN32
// This process's environment, Clean for a helper (read before a fork: nothing after it allocates).
inline std::vector<std::string> FromEnviron() {
    std::vector<std::string> base;
    for (char** e = environ; e != nullptr && *e != nullptr; ++e) base.emplace_back(*e);
    return Clean(base);
}
#endif

}  // namespace CoopChildEnv
