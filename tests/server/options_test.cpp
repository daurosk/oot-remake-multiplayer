#include <doctest/doctest.h>

#include <ostream>
#include <string>
#include <vector>

#include "options.hpp"

using namespace coop::server;

TEST_CASE("command line: defaults, flags and mistakes") {
  std::string error;
  auto none = parse_command_line({}, error);
  REQUIRE(none.has_value());
  CHECK(none->port == 27510);
  CHECK(none->game_build_id.empty());
  CHECK(!none->run_for_ms.has_value());
  CHECK(none->max_half_open == 4u);

  auto set = parse_command_line(
      {"--port", "4000", "--game-build", "abc", "--run-for-ms", "50"}, error);
  REQUIRE(set.has_value());
  CHECK(set->port == 4000);
  CHECK(set->game_build_id == "abc");
  CHECK(set->run_for_ms == 50u);
  auto off = parse_command_line({"--max-half-open", "0"}, error);
  REQUIRE(off.has_value());
  CHECK(off->max_half_open == 0u);
  // The owner hold after a start (stray-hold): its default when not given, 0 turns it off.
  CHECK(!none->owner_hold_ms.has_value());
  auto hold = parse_command_line({"--owner-hold-ms", "0"}, error);
  REQUIRE(hold.has_value());
  CHECK(hold->owner_hold_ms == 0u);

  for (std::vector<std::string> bad : std::vector<std::vector<std::string>>{
           {"--port"}, {"--port", "70000"}, {"--port", "12x"}, {"--port", "-1"},
           {"--game-build"}, {"--run-for-ms", "soon"}, {"--owner-hold-ms"}, {"--owner-hold-ms", "x"},
           {"--max-half-open"}, {"--max-half-open", "-2"}, {"--frobnicate"}}) {
    error.clear();
    CHECK(!parse_command_line(bad, error).has_value());
    CHECK(!error.empty());
  }
}

TEST_CASE("command line: --relay-max-per-address needs --relay and a number from 1 to 64 (row 264)") {
  std::string error;
  auto none = parse_command_line({"--relay"}, error);
  REQUIRE(none.has_value());
  CHECK(none->relay_max_per_address == 0u);
  auto nine = parse_command_line({"--relay", "--relay-max-per-address", "9"}, error);
  REQUIRE(nine.has_value());
  CHECK(nine->relay_max_per_address == 9u);
  // design-perma-ban-0144: --source-key-file, the relay's only.
  std::string why;
  const auto keyed = parse_command_line({"--relay", "--source-key-file", "/var/lib/relay/source.key"}, why);
  REQUIRE(keyed);
  CHECK(keyed->source_key_file == "/var/lib/relay/source.key");
  CHECK_FALSE(parse_command_line({"--relay", "--source-key-file"}, why));
  CHECK_FALSE(parse_command_line({"--password", "hunter2", "--source-key-file", "a.key"}, why));
  CHECK(why.find("needs --relay") != std::string::npos);
  for (std::vector<std::string> bad : std::vector<std::vector<std::string>>{
           {"--relay", "--relay-max-per-address"}, {"--relay", "--relay-max-per-address", "0"},
           {"--relay", "--relay-max-per-address", "65"}, {"--relay", "--relay-max-per-address", "x"},
           {"--relay-max-per-address", "9"}}) {
    error.clear();
    CHECK(!parse_command_line(bad, error).has_value());
    CHECK(!error.empty());
  }
}

TEST_CASE("command line: --relay-room needs --relay-via and a room name (issue 261)") {
  std::string error;
  auto named = parse_command_line({"--relay-via", "relay.example.net", "--relay-room", " Forest-Gang "}, error);
  REQUIRE(named.has_value());
  CHECK(named->relay_room == "Forest-Gang");  // spaces at the ends dropped, case kept
  CHECK(!parse_command_line({"--relay-room", "forest-gang"}, error).has_value());
  CHECK(error.find("--relay-via") != std::string::npos);
  CHECK(!parse_command_line({"--relay-via", "relay.example.net", "--relay-room", "ab"}, error).has_value());
  CHECK(!parse_command_line({"--relay-via", "relay.example.net", "--relay-room", "forest gang"}, error).has_value());
  CHECK(!parse_command_line({"--relay-via", "relay.example.net", "--relay-room"}, error).has_value());
}

TEST_CASE("command line: --relay-list lists the room under a name (the room's without one), and needs --relay-room") {
  std::string error;
  auto listed = parse_command_line(
      {"--relay-via", "relay.example.net", "--relay-room", "forest-gang", "--relay-list", "Saria"}, error);
  REQUIRE(listed.has_value());
  CHECK(listed->relay_list == "Saria");
  auto unlisted = parse_command_line({"--relay-via", "relay.example.net", "--relay-room", "forest-gang"}, error);
  REQUIRE(unlisted.has_value());
  CHECK(unlisted->relay_list.empty());  // (off unless asked)
  CHECK(!parse_command_line({"--relay-via", "relay.example.net", "--relay-list", "Saria"}, error).has_value());
  CHECK(error.find("--relay-room") != std::string::npos);
  CHECK(!parse_command_line({"--relay-via", "relay.example.net", "--relay-list"}, error).has_value());
  CHECK(error.find("--relay-room") != std::string::npos);
  CHECK(!parse_command_line({"--relay-via", "relay.example.net", "--relay-room", "forest-gang", "--relay-list", ""},
                            error)
             .has_value());
  CHECK(!parse_command_line(
             {"--relay-via", "relay.example.net", "--relay-room", "forest-gang", "--relay-list", std::string(33, 'a')},
             error)
             .has_value());
  // Without a name: the room name, whichever comes first; the next option is never taken as the name.
  auto room_named =
      parse_command_line({"--relay-via", "relay.example.net", "--relay-room", "forest-gang", "--relay-list"}, error);
  REQUIRE(room_named.has_value());
  CHECK(room_named->relay_list == "forest-gang");
  auto list_first =
      parse_command_line({"--relay-list", "--relay-via", "relay.example.net", "--relay-room", "Lake_Gang"}, error);
  REQUIRE(list_first.has_value());
  CHECK(list_first->relay_list == list_first->relay_room);
  CHECK(list_first->relay_via == "relay.example.net");
}

TEST_CASE("command line: --bind and --allow") {
  std::string error;
  auto none = parse_command_line({}, error);
  REQUIRE(none.has_value());
  CHECK(!none->bind.has_value());
  CHECK(none->allowed.empty());

  auto set = parse_command_line({"--bind", "25.1.2.3", "--allow", "25.0.0.0/8,192.168.1.20"}, error);
  REQUIRE(set.has_value());
  CHECK(set->bind == 0x19010203u);
  REQUIRE(set->allowed.size() == 2);
  CHECK(set->allowed[0].first == 0x19000000u);
  CHECK(set->allowed[0].prefix == 8);
  CHECK(set->allowed[1].first == 0xC0A80114u);
  CHECK(set->allowed[1].prefix == 32);

  for (std::vector<std::string> bad : std::vector<std::vector<std::string>>{
           {"--bind"}, {"--bind", "25.0.0.0/8"}, {"--bind", "my-pc"}, {"--bind", "::1"},
           {"--allow"}, {"--allow", ""}, {"--allow", "25.1.2.3,"}, {"--allow", ",25.1.2.3"},
           {"--allow", "25.1.2.3,,26.1.2.3"}, {"--allow", "25.1.2.3;26.1.2.3"},
           {"--allow", "everyone"}}) {
    error.clear();
    CHECK(!parse_command_line(bad, error).has_value());
    CHECK(!error.empty());
  }
}

TEST_CASE("command line: --password and --password-env") {
  std::string error;
  auto none = parse_command_line({}, error);
  REQUIRE(none.has_value());
  CHECK(none->password.empty());
  CHECK(none->password_env.empty());

  auto set = parse_command_line({"--password", "hunter2"}, error);
  REQUIRE(set.has_value());
  CHECK(set->password == "hunter2");
  auto env = parse_command_line({"--password-env", "OOT_COOP_SERVER_PASSWORD"}, error);
  REQUIRE(env.has_value());
  CHECK(env->password_env == "OOT_COOP_SERVER_PASSWORD");

  for (std::vector<std::string> bad : std::vector<std::vector<std::string>>{
           {"--password"}, {"--password", ""}, {"--password", std::string(129, 'x')},
           {"--password", "tab\there"}, {"--password-env"}}) {
    error.clear();
    CHECK(!parse_command_line(bad, error).has_value());
    CHECK(!error.empty());
  }
  CHECK(password_problem(std::string(128, 'x')) == nullptr);
  CHECK(password_problem("") == nullptr);
}

TEST_CASE("command line: --dbno on or off, on by default") {
  std::string error;
  CHECK(parse_command_line({}, error)->dbno);
  auto off = parse_command_line({"--dbno", "off"}, error);
  REQUIRE(off.has_value());
  CHECK_FALSE(off->dbno);
  auto on = parse_command_line({"--dbno", "yes"}, error);
  REQUIRE(on.has_value());
  CHECK(on->dbno);
  for (std::vector<std::string> bad : std::vector<std::vector<std::string>>{
           {"--dbno"}, {"--dbno", "maybe"}}) {
    error.clear();
    CHECK(!parse_command_line(bad, error).has_value());
    CHECK(!error.empty());
  }
}

TEST_CASE("command line: --boss-one-owner on or off, on by default (design-boss-owner-model-0144 P1a)") {
  std::string error;
  CHECK(parse_command_line({}, error)->boss_one_owner);
  auto off = parse_command_line({"--boss-one-owner", "off"}, error);
  REQUIRE(off.has_value());
  CHECK_FALSE(off->boss_one_owner);
  auto on = parse_command_line({"--boss-one-owner", "on"}, error);
  REQUIRE(on.has_value());
  CHECK(on->boss_one_owner);
  error.clear();
  CHECK(!parse_command_line({"--boss-one-owner", "maybe"}, error).has_value());
  CHECK(!error.empty());
  CHECK(std::string(usage()).find("--boss-one-owner") != std::string::npos);
  CHECK(parse_command_line({}, error)->boss_parts_follow_root);  // P4
  auto parts_off = parse_command_line({"--boss-parts-follow-root", "off"}, error);
  REQUIRE(parts_off.has_value());
  CHECK_FALSE(parts_off->boss_parts_follow_root);
  CHECK(std::string(usage()).find("--boss-parts-follow-root") != std::string::npos);
}

TEST_CASE("command line: --pvp on or off, on by default") {
  std::string error;
  CHECK(parse_command_line({}, error)->pvp);   // (defaults-show-0130: a bare coop_server's session had PvP off)
  for (const char* on : {"on", "1", "yes"}) {
    auto line = parse_command_line({"--pvp", on}, error);
    REQUIRE(line.has_value());
    CHECK(line->pvp);
  }
  auto off = parse_command_line({"--pvp", "off", "--port", "4000"}, error);
  REQUIRE(off.has_value());
  CHECK_FALSE(off->pvp);
  CHECK(off->port == 4000);
  for (std::vector<std::string> bad : std::vector<std::vector<std::string>>{
           {"--pvp"}, {"--pvp", "maybe"}, {"--pvp", ""}}) {
    error.clear();
    CHECK(!parse_command_line(bad, error).has_value());
    CHECK(!error.empty());
  }
}

TEST_CASE("command line: --party-wait on or off, on by default") {
  // defaults-show-0130: coop_server had no --party-wait, so Host.bat's and every bare server's session had Wait for
  // the party off while the game's own Host had it on.
  std::string error;
  CHECK(parse_command_line({}, error)->party_wait);
  for (const char* on : {"on", "1", "yes"}) {
    auto line = parse_command_line({"--party-wait", on}, error);
    REQUIRE(line.has_value());
    CHECK(line->party_wait);
  }
  auto off = parse_command_line({"--party-wait", "off", "--port", "4000"}, error);
  REQUIRE(off.has_value());
  CHECK_FALSE(off->party_wait);
  CHECK(off->port == 4000);
  for (std::vector<std::string> bad : std::vector<std::vector<std::string>>{
           {"--party-wait"}, {"--party-wait", "maybe"}, {"--party-wait", ""}}) {
    error.clear();
    CHECK(!parse_command_line(bad, error).has_value());
    CHECK(!error.empty());
  }
}

TEST_CASE("command line: --difficulty, the lobby's from the start, Normal and scaled by default") {
  using coop::protocol::DifficultyPreset;
  std::string error;
  CHECK(parse_command_line({}, error)->difficulty == coop::protocol::DifficultyChoice{});
  auto hard = parse_command_line({"--difficulty", "hard"}, error);
  REQUIRE(hard.has_value());
  CHECK(hard->difficulty.auto_scale);
  CHECK_FALSE(parse_difficulty("hard,fixed")->auto_scale);
  CHECK(parse_difficulty("hard,fixed")->preset == DifficultyPreset::hard);
  CHECK(parse_difficulty("custom:150,125,200,fixed")->preset == DifficultyPreset::custom);
  CHECK(hard->difficulty.preset == DifficultyPreset::hard);
  auto custom = parse_command_line({"--difficulty", "custom:150,125,200"}, error);
  REQUIRE(custom.has_value());
  CHECK(custom->difficulty.preset == DifficultyPreset::custom);
  CHECK(custom->difficulty.custom == coop::protocol::DifficultyValues{150, 125, 200, 150, 125});
  CHECK(parse_difficulty("auto") == coop::protocol::DifficultyChoice{});
  for (const char* bad : {"", "medium", "custom:", "custom:150,125", "custom:150,125,200,1", "custom:160,125,200",
                          "custom:600,100,100", "custom:100,100,50", "custom:a,b,c"}) {
    INFO(bad);
    CHECK_FALSE(parse_difficulty(bad).has_value());
  }
  error.clear();
  CHECK_FALSE(parse_command_line({"--difficulty", "medium"}, error).has_value());
  CHECK(!error.empty());
  CHECK_FALSE(parse_command_line({"--difficulty"}, error).has_value());
}

TEST_CASE("command line: --approve-joins, off by default (docs/protocol.md, Host approval)") {
  std::string error;
  CHECK_FALSE(parse_command_line({}, error)->approve_joins);
  auto line = parse_command_line({"--approve-joins", "--port", "4000"}, error);
  REQUIRE(line.has_value());
  CHECK(line->approve_joins);
  CHECK(line->port == 4000);
  CHECK(std::string(usage()).find("--approve-joins") != std::string::npos);
}

TEST_CASE("command line: a host's --password has at least 6 characters, joins keep any (audit B4)") {
  std::string error;
  CHECK_FALSE(parse_command_line({"--password", "12345"}, error).has_value());
  CHECK(error.find("shorter than 6 characters") != std::string::npos);
  CHECK(parse_command_line({"--password", "123456"}, error).has_value());
  CHECK(host_password_problem("1") != nullptr);
  CHECK(host_password_problem("\xC3\xA9\xC3\xA9\xC3\xA9\xC3\xA9\xC3\xA9") != nullptr);   // (5 characters, 10 bytes)
  CHECK(host_password_problem("ABCDEFGHJKLMNPQRSTUV") == nullptr);                  // (a made one)
  CHECK(password_problem("1") == nullptr);   // (a join to an older host's short password still goes)
}

TEST_CASE("command line: --open-joins only with --public and without --approve-joins (fix-public-join-guard-0144)") {
  std::string error;
  CHECK_FALSE(parse_command_line({}, error)->open_joins);
  auto pub = parse_command_line({"--relay-via", "relay.example.net", "--relay-room", "forest-4821", "--public",
                                 "--open-joins"}, error);
  REQUIRE(pub.has_value());
  CHECK(pub->open_joins);
  CHECK_FALSE(parse_command_line({"--open-joins"}, error).has_value());
  CHECK(error.find("--public") != std::string::npos);
  CHECK_FALSE(parse_command_line({"--relay-via", "relay.example.net", "--relay-room", "forest-4821", "--public",
                                  "--open-joins", "--approve-joins"}, error).has_value());
  CHECK(std::string(usage()).find("--open-joins") != std::string::npos);
}

TEST_CASE("command line: --same-network-open, off by default (docs/protocol.md, Same network)") {
  std::string error;
  CHECK_FALSE(parse_command_line({}, error)->same_network_open);
  auto line = parse_command_line({"--same-network-open"}, error);
  REQUIRE(line.has_value());
  CHECK(line->same_network_open);
  CHECK(std::string(usage()).find("--same-network-open") != std::string::npos);
}

TEST_CASE("command line: --public is a listed public game on the relay, with no password and no router forward") {
  std::string error;
  auto pub = parse_command_line({"--relay-via", "relay.example.net", "--relay-room", "forest-4821", "--public"}, error);
  REQUIRE(pub.has_value());
  CHECK(pub->public_game);
  CHECK(pub->relay_list == "forest-4821");   // (always listed, as the room's name)
  CHECK(!parse_command_line({"--public"}, error).has_value());
  CHECK(error.find("--relay-room") != std::string::npos);
  CHECK(!parse_command_line({"--relay-via", "relay.example.net", "--relay-room", "forest-4821", "--public", "--upnp"},
                            error)
             .has_value());
  auto priv = parse_command_line({"--relay-via", "relay.example.net", "--relay-room", "forest-4821"}, error);
  REQUIRE(priv.has_value());
  CHECK_FALSE(priv->public_game);
}

TEST_CASE("command line: --dedicated is the always-on public game (needs --public, no --invite), --bans-file") {
  std::string error;
  auto ded = parse_command_line({"--relay-via", "127.0.0.1:27530", "--relay-room", "squadala", "--public", "--dedicated",
                                 "--bans-file", "/var/lib/coop/bans.txt"},
                                error);
  REQUIRE(ded.has_value());
  CHECK(ded->dedicated);
  CHECK(ded->bans_file == "/var/lib/coop/bans.txt");
  CHECK(!parse_command_line({"--dedicated"}, error).has_value());
  CHECK(error.find("--public") != std::string::npos);
  CHECK(!parse_command_line({"--relay-via", "127.0.0.1:27530", "--relay-room", "squadala", "--public", "--dedicated",
                             "--invite"},
                            error)
             .has_value());
  CHECK(!parse_command_line({"--relay-via", "127.0.0.1:27530", "--relay-room", "squadala", "--public", "--dedicated",
                             "--approve-joins"},
                            error)
             .has_value());
  CHECK(!parse_command_line({"--bans-file"}, error).has_value());
  auto signed_game = parse_command_line({"--relay-via", "127.0.0.1:27530", "--relay-room", "squadala", "--public",
                                         "--official-key-file", "/etc/squadala-public/official-game.key",
                                         "--official-relay", "159.54.182.85:27530"},
                                        error);
  REQUIRE(signed_game.has_value());
  CHECK(signed_game->official_key_file == "/etc/squadala-public/official-game.key");
  CHECK(signed_game->official_relay == "159.54.182.85:27530");
  CHECK(!parse_command_line({"--relay-via", "127.0.0.1:27530", "--relay-room", "squadala", "--public",
                             "--official-key-file", "k.key"},
                            error)
             .has_value());   // (no --official-relay)
  CHECK(!parse_command_line({"--official-key-file", "k.key"}, error).has_value());
  CHECK(error.find("--public") != std::string::npos);
  auto plain = parse_command_line({}, error);
  REQUIRE(plain.has_value());
  CHECK_FALSE(plain->dedicated);
  CHECK(plain->bans_file.empty());
}
