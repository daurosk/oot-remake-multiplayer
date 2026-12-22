// Tests for the emulator hook's settings parser (lichii/hook/coop_settings.cpp).
// That file has no emulator code, so it is built straight into coop_tests.
#include <doctest/doctest.h>

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include "coop_settings.h"
#include "coop/protocol/os_random.hpp"
#include "coop/protocol/player_id.hpp"
#include "../test_temp.h"

using CoopHook::ApplyEnvironment;
using CoopHook::ApplyIni;
using CoopHook::LoadSettings;
using CoopHook::Settings;

namespace {

using Env = std::map<std::string, std::string>;

void apply_env(const Env& env, Settings& s, std::vector<std::string>& errors) {
  ApplyEnvironment(
      [&env](const char* name) -> std::optional<std::string> {
        const auto it = env.find(name);
        if (it == env.end()) return std::nullopt;
        return it->second;
      },
      s, errors);
}

bool process_env_set(const char* name) {
#ifdef _MSC_VER
  char* value = nullptr;
  std::size_t size = 0;
  const bool set = _dupenv_s(&value, &size, name) == 0 && value != nullptr;
  std::free(value);
  return set;
#else
  return std::getenv(name) != nullptr;
#endif
}

bool any_coop_env() {
  return process_env_set("LICHII_COOP_SERVER") || process_env_set("LICHII_COOP_PORT") ||
         process_env_set("LICHII_COOP_NAME");
}

std::filesystem::path write_temp(const std::string& name, const std::string& text) {
  const auto path = ModTestDir(name);
  std::ofstream(path, std::ios::binary) << text;
  return path;
}

}  // namespace

TEST_CASE("settings: defaults are off") {
  Settings s;
  CHECK_FALSE(s.enabled());
  CHECK(s.port == 27510);
  CHECK(s.name == "Player");
}

TEST_CASE("settings: ini values") {
  Settings s;
  std::vector<std::string> errors;
  ApplyIni("# comment\n; other comment\n[coop]\n\n  server = 192.168.1.20  \r\n"
           "port=27599\nname = Saria\n",
           s, errors);
  CHECK(errors.empty());
  CHECK(s.enabled());
  CHECK(s.server == "192.168.1.20");
  CHECK(s.port == 27599);
  CHECK(s.name == "Saria");
}

TEST_CASE("settings: comments after a value, as in the docs' example") {
  Settings s;
  std::vector<std::string> errors;
  ApplyIni("server = 192.168.1.20      # IP or host name; host:port also works\n"
           "port = 27510\t; optional, the default\n"
           "name = Saria               # 1 to 16 characters, different for each player\n",
           s, errors);
  CHECK(errors.empty());
  CHECK(s.enabled());
  CHECK(s.server == "192.168.1.20");
  CHECK(s.port == 27510);
  CHECK(s.name == "Saria");

  // A '#' or ';' with no space before it is part of the value.
  ApplyIni("name = Link#2;b", s, errors);
  CHECK(errors.empty());
  CHECK(s.name == "Link#2;b");
}

TEST_CASE("settings: host:port in server, last line wins") {
  Settings s;
  std::vector<std::string> errors;
  ApplyIni("server = coop.example-host.net:4000", s, errors);
  CHECK(errors.empty());
  CHECK(s.server == "coop.example-host.net");
  CHECK(s.port == 4000);

  ApplyIni("port = 5000\nserver = other_host", s, errors);
  CHECK(errors.empty());
  CHECK(s.server == "other_host");
  CHECK(s.port == 5000);
}

TEST_CASE("settings: names count code points, not bytes") {
  Settings s;
  std::vector<std::string> errors;
  // 16 two-byte characters (32 bytes) is still 16 characters.
  std::string name;
  for (int i = 0; i < 16; ++i) name += "\xc3\xa9";
  ApplyIni("name = " + name, s, errors);
  CHECK(errors.empty());
  CHECK(s.name == name);

  ApplyIni("name = " + name + "x", s, errors);
  REQUIRE(errors.size() == 1);
  CHECK(s.name == name);  // a bad value leaves the old one
}

TEST_CASE("settings: each bad ini line is an error with its line number") {
  struct Case {
    const char* text;
    const char* message;
  };
  const Case cases[] = {
      {"server = a b", "bad server address"},
      {"server = bad/host", "bad server address"},
      {"server = host:", "bad port in server"},
      {"server = host:0", "bad port in server"},
      {"server = host:65536", "bad port in server"},
      {"server = host:12x", "bad port in server"},
      {"server =", "bad server address"},
      {"port = 0", "port must be 1 to 65535"},
      {"port = 70000", "port must be 1 to 65535"},
      {"port = -1", "port must be 1 to 65535"},
      {"port = 123456", "port must be 1 to 65535"},
      {"port =", "port must be 1 to 65535"},
      {"name =", "name must be 1 to 16 characters"},
      {"name = 12345678901234567", "name must be 1 to 16 characters"},
      {"name = tab\there", "name must be 1 to 16 characters"},
      {"nmae = Saria", "unknown key 'nmae'"},
      {"just some words", "expected key = value"},
  };
  for (const auto& c : cases) {
    CAPTURE(c.text);
    Settings s;
    std::vector<std::string> errors;
    ApplyIni(std::string("\n# first line is blank\n") + c.text + "\n", s, errors);
    REQUIRE(errors.size() == 1);
    CHECK(errors[0].find("coop.ini line 3") == 0);
    CHECK(errors[0].find(c.message) != std::string::npos);
  }
}

TEST_CASE("settings: a hand-saved coop.ini (UTF-8 mark, CRLF, UTF-16) keeps every setting") {
  // fix-coop-ini-bom-0152 (row 2003: '2x warning: coop: coop.ini line 1: expected key = value').
  const std::string bom = "\xEF\xBB\xBF";
  {
    Settings s;
    std::vector<std::string> errors;
    ApplyIni(bom + "# Squadala co-op\r\nserver = 10.0.0.1\r\nname = Saria\r\n", s, errors);
    CHECK(errors.empty());
    CHECK(s.server == "10.0.0.1");
    CHECK(s.name == "Saria");
  }
  {
    Settings s;
    std::vector<std::string> errors;
    ApplyIni(bom + "name = Saria\r\nport = 4000\r\n", s, errors);
    CHECK(errors.empty());
    CHECK(s.name == "Saria");
    CHECK(s.port == 4000);
  }
  for (const bool le : {true, false}) {
    std::string utf16 = le ? "\xFF\xFE" : "\xFE\xFF";
    for (const char c : std::string("# comment\r\nserver = 10.0.0.2\r\nname = Mido\r\n")) {
      if (!le) utf16 += '\0';
      utf16 += c;
      if (le) utf16 += '\0';
    }
    Settings s;
    std::vector<std::string> errors;
    ApplyIni(utf16, s, errors);
    CHECK(errors.empty());
    CHECK(s.server == "10.0.0.2");
    CHECK(s.name == "Mido");
  }
  {
    // A name past ASCII in UTF-16 comes out as its UTF-8 (U+00E9, U+1F600 as a surrogate pair).
    Settings s;
    std::vector<std::string> errors;
    ApplyIni(std::string("\xFF\xFEn\0=\0\xE9\0", 8), s, errors);   // "n=\u00e9": an unknown key, read whole
    REQUIRE(errors.size() == 1);
    CHECK(errors[0].find("unknown key 'n'") != std::string::npos);
    Settings t;
    std::vector<std::string> errors2;
    ApplyIni(std::string("\xFF\xFEn\0a\0m\0e\0=\0\x3D\xD8\x00\xDE", 16), t, errors2);
    CHECK(errors2.empty());
    CHECK(t.name == "\xF0\x9F\x98\x80");
  }
  {
    // A clean file reads as before.
    Settings s;
    std::vector<std::string> errors;
    ApplyIni("name = Saria\nport = 4000\n", s, errors);
    CHECK(errors.empty());
    CHECK(s.name == "Saria");
  }
}

TEST_CASE("settings: port bounds") {
  Settings s;
  std::vector<std::string> errors;
  ApplyIni("port = 1", s, errors);
  CHECK(s.port == 1);
  ApplyIni("port = 65535", s, errors);
  CHECK(s.port == 65535);
  CHECK(errors.empty());
}

TEST_CASE("settings: environment wins over the ini") {
  Settings s;
  std::vector<std::string> errors;
  ApplyIni("server = 10.0.0.1\nport = 1000\nname = Saria", s, errors);
  apply_env({{"LICHII_COOP_SERVER", " 10.0.0.2 "}, {"LICHII_COOP_NAME", "Mido"}}, s, errors);
  CHECK(errors.empty());
  CHECK(s.server == "10.0.0.2");
  CHECK(s.port == 1000);  // not set in the environment: the ini's stays
  CHECK(s.name == "Mido");
}

TEST_CASE("settings: LICHII_COOP_PORT wins over a port inside LICHII_COOP_SERVER") {
  Settings s;
  std::vector<std::string> errors;
  apply_env({{"LICHII_COOP_SERVER", "host:2000"}, {"LICHII_COOP_PORT", "3000"}}, s, errors);
  CHECK(errors.empty());
  CHECK(s.server == "host");
  CHECK(s.port == 3000);
}

TEST_CASE("settings: a bad environment value is an error naming the variable") {
  Settings s;
  std::vector<std::string> errors;
  apply_env({{"LICHII_COOP_PORT", "lots"}}, s, errors);
  REQUIRE(errors.size() == 1);
  CHECK(errors[0].find("LICHII_COOP_PORT") == 0);
  CHECK(s.port == 27510);
}

TEST_CASE("settings: LoadSettings reads the file, a missing one is fine") {
  if (any_coop_env()) {
    MESSAGE("LICHII_COOP_* set in this environment; skipped");
    return;
  }
  std::vector<std::string> errors;
  const auto missing = ModTestDir("coop_tests_missing_dir") / "coop.ini";
  Settings off = LoadSettings(missing, errors);
  CHECK(errors.empty());
  CHECK_FALSE(off.enabled());

  const auto good = write_temp("coop_tests_good.ini", "server = 127.0.0.1\nname = Saria\n");
  Settings on = LoadSettings(good, errors);
  std::filesystem::remove(good);
  CHECK(errors.empty());
  CHECK(on.enabled());
  CHECK(on.server == "127.0.0.1");
  CHECK(on.name == "Saria");
}

TEST_CASE("settings: a problem drops only its own line") {
  if (any_coop_env()) {
    MESSAGE("LICHII_COOP_* set in this environment; skipped");
    return;
  }
  std::vector<std::string> errors;
  // An unknown key and a bad name are said, and passed over: co-op stays on
  // with the rest (the name stays the default).
  const auto bad = write_temp("coop_tests_bad.ini",
                              "server = 127.0.0.1\nprot = 27510\nname = 12345678901234567\nport = 27520\n");
  Settings s = LoadSettings(bad, errors);
  std::filesystem::remove(bad);
  REQUIRE(errors.size() == 2);
  CHECK(errors[0].find("unknown key 'prot'") != std::string::npos);
  CHECK(errors[1].find("name must be") != std::string::npos);
  CHECK(s.enabled());
  CHECK(s.server == "127.0.0.1");
  CHECK(s.port == 27520);
  CHECK(s.name == "Player");
  // A bad server is dropped too, and with no server co-op is off.
  errors.clear();
  Settings off;
  ApplyIni("server = bad/host\nname = Saria\n", off, errors);
  CHECK(errors.size() == 1);
  CHECK_FALSE(off.enabled());
  CHECK(off.name == "Saria");
}

TEST_CASE("settings: the keys the co-op module writes are read without a word") {
  Settings s;
  std::vector<std::string> errors;
  ApplyIni("server = 127.0.0.1\nname = AlexA\ncolor = black\nlook_hylian_frame = #E0C030\n"
           "look_hylian_emblem = red\nlast_invite = ABCDE-FGHJK\nlast_host = 26.1.2.3:27510\n"
           "client_id = 0123456789abcdef0123456789abcdef\nrejoin_once = 0\njoin_lan = first\n",
           s, errors);
  CHECK(errors.empty());
  CHECK(s.enabled());
  CHECK(s.name == "AlexA");
  CHECK(s.color.has_value());
}

TEST_CASE("settings: the join password from coop.ini and LICHII_COOP_PASSWORD") {
  Settings s;
  std::vector<std::string> errors;
  CHECK(s.password.empty());
  ApplyIni("server = 26.1.2.3\npassword = hunter2\n", s, errors);
  CHECK(errors.empty());
  CHECK(s.password == "hunter2");
  // A '#' with no space before it stays part of the password.
  ApplyIni("password = a#b  # the comment\n", s, errors);
  CHECK(errors.empty());
  CHECK(s.password == "a#b");
  apply_env({{"LICHII_COOP_PASSWORD", "fromenv"}}, s, errors);
  CHECK(errors.empty());
  CHECK(s.password == "fromenv");
  ApplyIni(std::string("password = ") + std::string(129, 'x') + "\n", s, errors);
  CHECK(errors.size() == 1);
  CHECK(s.password == "fromenv");
}

TEST_CASE("settings: color, a name or #RRGGBB") {
  Settings s;
  std::vector<std::string> errors;
  CHECK_FALSE(s.color);
  ApplyIni("color = #12AB7F\n", s, errors);
  CHECK(errors.empty());
  CHECK(s.color == 0x12AB7Fu);
  ApplyIni("color = Purple  # mine\n", s, errors);
  CHECK(errors.empty());
  CHECK(s.color == 0xA040FFu);
  // Empty: none chosen.
  ApplyIni("color =\n", s, errors);
  CHECK(errors.empty());
  CHECK_FALSE(s.color);
  // The environment wins; a bad one is an error naming the variable.
  apply_env({{"LICHII_COOP_COLOR", "green"}}, s, errors);
  CHECK(errors.empty());
  CHECK(s.color == 0x30D040u);
  apply_env({{"LICHII_COOP_COLOR", "blurple"}}, s, errors);
  REQUIRE(errors.size() == 1);
  CHECK(errors[0].find("LICHII_COOP_COLOR") != std::string::npos);
  CHECK(s.color == 0x30D040u);  // kept
}

TEST_CASE("settings: the player key is 32 hex digits, kept in its own file and made once") {
    using CoopHook::LoadPlayerKey;
    using CoopHook::ParsePlayerKey;
    using CoopHook::PlayerKeyText;
    CHECK_FALSE(ParsePlayerKey(""));
    CHECK_FALSE(ParsePlayerKey("00112233445566778899aabbccddeef"));    // 31
    CHECK_FALSE(ParsePlayerKey("00112233445566778899aabbccddeeffx"));  // 33
    CHECK_FALSE(ParsePlayerKey("g0112233445566778899aabbccddeeff"));
    const auto key = ParsePlayerKey("  00112233445566778899AABBCCDDEEFF\r\n");
    REQUIRE(key);
    CHECK((*key)[0] == 0x00);
    CHECK((*key)[10] == 0xaa);
    CHECK((*key)[15] == 0xff);
    CHECK(PlayerKeyText(*key) == "00112233445566778899aabbccddeeff");

    const auto dir = ModTestDir("coop-player-key-test");
    std::filesystem::remove_all(dir);
    const auto file = dir / "player-key.txt";
    std::string note;
    const auto made = LoadPlayerKey(file, note);
    CHECK(note.find("a new player key was made") == 0);
    REQUIRE(std::filesystem::is_regular_file(file));
    note.clear();
    CHECK(LoadPlayerKey(file, note) == made);  // kept: the same key next time
    CHECK(note.empty());
    {
        std::ofstream broken(file, std::ios::binary | std::ios::trunc);
        broken << "not a key";
    }
    const auto again = LoadPlayerKey(file, note);
    CHECK(again != made);  // a broken file gets a new one (16 random bytes: never the same)
    CHECK(note.find("a new player key was made") == 0);
    std::filesystem::remove_all(dir);
}

TEST_CASE("settings: a player key the faulty source made is made anew once, game-key.txt keeps the old one") {
    using CoopHook::LoadPlayerKey;
    using CoopHook::PlayerKeyText;
    const auto dir = ModTestDir("coop-weak-key-test");
    const auto file = dir / "player-key.txt";
    const auto game_file = dir / "game-key.txt";
    std::filesystem::create_directories(dir);
    const std::string weak = "00000000a1b2c3d4000000005e6f7081";   // two zero draws
    {
        std::ofstream out(file, std::ios::binary | std::ios::trunc);
        out << weak << "\n";
    }
    std::string note;
    std::optional<std::array<std::uint8_t, 16>> game;
    // Windows, Wine, Switch (renew_weak false): the file stays byte for byte, no game key.
    CHECK(PlayerKeyText(LoadPlayerKey(file, note, &game, false)) == weak);
    CHECK(note.empty());
    CHECK_FALSE(game);
    CHECK_FALSE(std::filesystem::exists(game_file));
    // Linux: made anew, the old one kept for the game ids, one note without either key.
    const auto fresh = LoadPlayerKey(file, note, &game, true);
    CHECK(PlayerKeyText(fresh) != weak);
    CHECK_FALSE(coop::protocol::zero_draw(fresh));
    REQUIRE(game);
    CHECK(PlayerKeyText(*game) == weak);
    CHECK(note.find("faulty random source: a new one is in") != std::string::npos);
    CHECK(note.find(weak) == std::string::npos);
    CHECK(note.find(PlayerKeyText(fresh)) == std::string::npos);
    // Next start: the new key and the same game key, nothing renewed again.
    note.clear();
    game.reset();
    CHECK(LoadPlayerKey(file, note, &game, true) == fresh);
    CHECK(note.empty());
    REQUIRE(game);
    CHECK(PlayerKeyText(*game) == weak);
    // A game-key.txt already there (an earlier start stopped before player-key.txt was written) is never replaced.
    {
        std::ofstream out(file, std::ios::binary | std::ios::trunc);
        out << "00000000111111112222222233333334\n";
    }
    CHECK(PlayerKeyText(LoadPlayerKey(file, note, &game, true)) != "00000000111111112222222233333334");
    REQUIRE(game);
    CHECK(PlayerKeyText(*game) == weak);
    // A good key is never touched.
    {
        std::ofstream out(file, std::ios::binary | std::ios::trunc);
        out << "11111111222222223333333344444444\n";
    }
    note.clear();
    CHECK(PlayerKeyText(LoadPlayerKey(file, note, &game, true)) == "11111111222222223333333344444444");
    CHECK(note.empty());
    std::filesystem::remove_all(dir);
}

TEST_CASE("settings: the player id secret is kept in player-id.txt, made once, never in the note") {
    using CoopHook::LoadPlayerSecret;
    const auto dir = ModTestDir("coop-player-id-test");
    std::filesystem::remove_all(dir);
    const auto file = dir / "player-id.txt";
    std::string note;
    const auto made = LoadPlayerSecret(file, note);
    CHECK(note.find("a new player id was made") == 0);
    CHECK(note.find(coop::protocol::id_hex(made)) == std::string::npos);
    REQUIRE(std::filesystem::is_regular_file(file));
    note.clear();
    CHECK(LoadPlayerSecret(file, note) == made);
    CHECK(note.empty());
    {
        std::ofstream broken(file, std::ios::binary | std::ios::trunc);
        broken << "# a comment\nnot a secret\n";
    }
    CHECK(LoadPlayerSecret(file, note) != made);
    std::filesystem::remove_all(dir);
}
