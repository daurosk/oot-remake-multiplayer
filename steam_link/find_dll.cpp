// SPDX-License-Identifier: MIT
// squadala-steam-link: a separate program, MIT-licensed (steam_link/LICENSE), not part of the GPL co-op code.
#include "find_dll.hpp"

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>

#ifdef _WIN32
#include <windows.h>
#else
#include <unistd.h>
#endif

namespace fs = std::filesystem;

namespace sqsl {
namespace {

fs::path this_program_folder() {
#ifdef _WIN32
  wchar_t path[MAX_PATH * 4] = {};
  const DWORD n = GetModuleFileNameW(nullptr, path, static_cast<DWORD>(std::size(path)));
  if (n == 0) return {};
  return fs::path(std::wstring(path, n)).parent_path();
#else
  std::error_code ec;
  const fs::path p = fs::read_symlink("/proc/self/exe", ec);
  return ec ? fs::path() : p.parent_path();
#endif
}

std::vector<fs::path> steam_roots() {
  std::vector<fs::path> roots;
#ifdef _WIN32
  wchar_t value[1024] = {};
  DWORD size = sizeof value;
  if (RegGetValueW(HKEY_CURRENT_USER, L"Software\\Valve\\Steam", L"SteamPath", RRF_RT_REG_SZ, nullptr, value, &size) ==
      ERROR_SUCCESS) {
    roots.emplace_back(value);
  }
  roots.emplace_back(L"C:\\Program Files (x86)\\Steam");
#else
  if (const char* home = std::getenv("HOME")) {
    const fs::path h(home);
    roots.push_back(h / ".steam/steam");
    roots.push_back(h / ".local/share/Steam");
    roots.push_back(h / ".var/app/com.valvesoftware.Steam/.local/share/Steam");
  }
#endif
  return roots;
}

std::string read_file(const fs::path& p) {
  std::ifstream in(p, std::ios::binary);
  std::ostringstream s;
  s << in.rdbuf();
  return s.str();
}

}  // namespace

std::string utf8_of(const fs::path& p) {
  const std::u8string u = p.u8string();
  return std::string(u.begin(), u.end());
}

fs::path path_from_utf8(const std::string& s) { return fs::path(std::u8string(s.begin(), s.end())); }

const char* steam_library_name() {
#ifdef _WIN32
  return "steam_api64.dll";
#else
  return "libsteam_api.so";
#endif
}

std::vector<std::string> library_folders_from_vdf(const std::string& vdf) {
  // Lines like:   "path"		"C:\\Program Files (x86)\\Steam"
  std::vector<std::string> out;
  std::istringstream in(vdf);
  std::string line;
  while (std::getline(in, line)) {
    const auto key = line.find("\"path\"");
    if (key == std::string::npos) continue;
    const auto open = line.find('"', key + 6);
    if (open == std::string::npos) continue;
    std::string value;
    for (std::size_t i = open + 1; i < line.size() && line[i] != '"'; ++i) {
      if (line[i] == '\\' && i + 1 < line.size()) ++i;   // VDF escapes a backslash as two
      value += line[i];
    }
    if (!value.empty()) out.push_back(value);
  }
  return out;
}

std::vector<std::string> steam_library_candidates() {
  std::vector<std::string> out;
  const char* name = steam_library_name();
  const fs::path here = this_program_folder();
  if (!here.empty()) out.push_back(utf8_of(here / name));
  std::vector<fs::path> libraries;
  for (const fs::path& root : steam_roots()) {
    libraries.push_back(root);
    for (const std::string& l : library_folders_from_vdf(read_file(root / "steamapps" / "libraryfolders.vdf"))) {
      libraries.push_back(path_from_utf8(l));
    }
  }
  for (const fs::path& lib : libraries) {
    const fs::path spacewar = lib / "steamapps" / "common" / "Spacewar";
#ifdef _WIN32
    out.push_back(utf8_of(spacewar / name));
    out.push_back(utf8_of(spacewar / "win64" / name));
#else
    out.push_back(utf8_of(spacewar / "linux64" / name));
    out.push_back(utf8_of(spacewar / name));
#endif
  }
  return out;
}

std::string find_steam_library() {
  for (const std::string& c : steam_library_candidates()) {
    std::error_code ec;
    if (fs::is_regular_file(path_from_utf8(c), ec)) return c;
  }
  return {};
}

}  // namespace sqsl
