// SPDX-License-Identifier: MIT
// squadala-steam-link: a separate program, MIT-licensed (steam_link/LICENSE), not part of the GPL co-op code.
// Where Steam's library is: --dll, next to this program, or an installed Spacewar (App 480) in a Steam library.
#pragma once

#include <filesystem>
#include <string>
#include <vector>

namespace sqsl {

// The library file name on this system (steam_api64.dll, libsteam_api.so).
const char* steam_library_name();
// The places looked at, in order (exists or not): next to this program, then each Steam library's Spacewar folder.
std::vector<std::string> steam_library_candidates();
// The first candidate that exists; empty when none.
std::string find_steam_library();
// Every path string here is UTF-8. On Windows path::string() is the ANSI code page and throws on a name it cannot
// hold (a user folder in Chinese, say), and libraryfolders.vdf is UTF-8, so paths cross to text only through these.
std::string utf8_of(const std::filesystem::path& p);
std::filesystem::path path_from_utf8(const std::string& s);
// The "path" entries of a Steam libraryfolders.vdf text.
std::vector<std::string> library_folders_from_vdf(const std::string& vdf);

}  // namespace sqsl
