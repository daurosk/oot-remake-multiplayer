#include "options.hpp"

#include "relay_wire.hpp"

#include "coop/protocol/join_password.hpp"

#include <algorithm>
#include <charconv>
#include <string_view>
#include <limits>
#include <system_error>

namespace coop::server {

namespace {

template <typename T>
bool parse_number(const std::string& text, T& out) {
  const char* first = text.data();
  const char* last = text.data() + text.size();
  auto [end, ec] = std::from_chars(first, last, out);
  return ec == std::errc{} && end == last && !text.empty();
}

}  // namespace

const char* password_problem(std::string_view password) {
  if (password.size() > protocol::kMaxJoinPasswordBytes) return "longer than 128 bytes";
  for (const char ch : password) {
    const auto b = static_cast<unsigned char>(ch);
    if (b < 0x20 || b == 0x7f) return "has a control character";
  }
  return nullptr;
}

const char* host_password_problem(std::string_view password) {
  if (const char* why = password_problem(password)) return why;
  std::size_t chars = 0;
  for (const char ch : password) {
    if ((static_cast<unsigned char>(ch) & 0xC0) != 0x80) ++chars;   // (UTF-8: a character's first byte)
  }
  if (chars < kMinHostPasswordChars) return "shorter than 6 characters";
  return nullptr;
}

std::optional<protocol::DifficultyChoice> parse_difficulty(const std::string& text) {
  using protocol::DifficultyPreset;
  protocol::DifficultyChoice c;
  if (text == "auto") return c;
  // "<level>,fixed": the level does not scale with the players.
  std::string level = text;
  if (level.size() > 6 && level.compare(level.size() - 6, 6, ",fixed") == 0) {
    c.auto_scale = false;
    level.resize(level.size() - 6);
  }
  if (level == "easy" || level == "normal" || level == "hard") {
    c.preset = level == "easy" ? DifficultyPreset::easy : level == "hard" ? DifficultyPreset::hard : DifficultyPreset::normal;
    return c;
  }
  if (level.rfind("custom:", 0) != 0) return std::nullopt;
  std::uint16_t v[3] = {};
  std::size_t start = 7;
  for (int k = 0; k < 3; ++k) {
    const std::size_t comma = k < 2 ? level.find(',', start) : level.size();
    if (comma == std::string::npos || !parse_number(level.substr(start, comma - start), v[k]) ||
        v[k] % protocol::kDifficultyStep != 0) {
      return std::nullopt;
    }
    start = comma + 1;
  }
  c.preset = DifficultyPreset::custom;
  c.custom = protocol::bosses_as_enemies({v[0], v[1], v[2]});
  if (!(protocol::clamp_difficulty(c.custom) == c.custom)) return std::nullopt;   // (each within its slider's ends)
  return c;
}

std::optional<CommandLine> parse_command_line(const std::vector<std::string>& args,
                                              std::string& error) {
  CommandLine line;
  bool list_room = false;   // --relay-list, with a name or without (the room's)
  for (std::size_t i = 0; i < args.size(); ++i) {
    const std::string& arg = args[i];
    bool has_value = i + 1 < args.size();
    if (arg == "--help" || arg == "-h") {
      line.help = true;
    } else if (arg == "--port") {
      if (!has_value || !parse_number(args[++i], line.port)) {
        error = "--port needs a number from 0 to 65535";
        return std::nullopt;
      }
      line.port_given = true;
    } else if (arg == "--game-build") {
      if (!has_value || args[i + 1].empty()) {
        error = "--game-build needs a game build id";
        return std::nullopt;
      }
      line.game_build_id = args[++i];
    } else if (arg == "--run-for-ms") {
      std::uint32_t ms = 0;
      if (!has_value || !parse_number(args[++i], ms)) {
        error = "--run-for-ms needs a number of milliseconds";
        return std::nullopt;
      }
      line.run_for_ms = ms;
    } else if (arg == "--test-delay-ms" || arg == "--test-jitter-ms") {
      // TEST ONLY (test_delay.hpp); main refuses them without OOT_COOP_TEST=1.
      std::uint32_t ms = 0;
      if (!has_value || !parse_number(args[++i], ms) || ms > 10'000) {
        error = arg + " needs a number of milliseconds up to 10000";
        return std::nullopt;
      }
      (arg == "--test-delay-ms" ? line.test_delay.round_trip_ms : line.test_delay.jitter_ms) = ms;
    } else if (arg == "--test-loss-pct") {
      // TEST ONLY (test_delay.hpp), as --test-delay-ms.
      std::uint32_t pct = 0;
      if (!has_value || !parse_number(args[++i], pct) || pct > 100) {
        error = "--test-loss-pct needs a percent from 0 to 100";
        return std::nullopt;
      }
      line.test_delay.loss_pct = pct;
    } else if (arg == "--test-rate-kbps") {
      // TEST ONLY (test_delay.hpp), as --test-delay-ms.
      std::uint32_t kbps = 0;
      if (!has_value || !parse_number(args[++i], kbps) || kbps > 1'000'000) {
        error = "--test-rate-kbps needs a number of kbit/s up to 1000000";
        return std::nullopt;
      }
      line.test_delay.rate_kbps = kbps;
    } else if (arg == "--owner-hold-ms") {
      std::uint32_t ms = 0;
      if (!has_value || !parse_number(args[++i], ms)) {
        error = "--owner-hold-ms needs a number of milliseconds";
        return std::nullopt;
      }
      line.owner_hold_ms = ms;
    } else if (arg == "--max-players") {
      if (!has_value || !parse_number(args[++i], line.max_players) || line.max_players < 1 ||
          line.max_players > 16) {
        error = "--max-players needs a number from 1 to 16";
        return std::nullopt;
      }
    } else if (arg == "--pose-upload-kbps") {
      if (!has_value || !parse_number(args[++i], line.pose_upload_kbps) || line.pose_upload_kbps > 4'000'000) {
        error = "--pose-upload-kbps needs a number of kilobits a second (0 for no cap)";
        return std::nullopt;
      }
    } else if (arg == "--max-half-open") {
      if (!has_value || !parse_number(args[++i], line.max_half_open)) {
        error = "--max-half-open needs a number (0 for no limit)";
        return std::nullopt;
      }
    } else if (arg == "--bind") {
      const auto r = has_value ? parse_address_range(args[i + 1]) : std::nullopt;
      if (!r || r->prefix != 32) {
        error = "--bind needs one IPv4 address of this PC, for example 25.1.2.3";
        return std::nullopt;
      }
      line.bind = r->first;
      ++i;
    } else if (arg == "--allow") {
      if (!has_value || args[i + 1].empty()) {
        error = "--allow needs IPv4 addresses or ranges, for example 25.1.2.3,26.0.0.0/8";
        return std::nullopt;
      }
      const std::string& list = args[++i];
      std::size_t start = 0;
      while (start <= list.size()) {
        const std::size_t comma = std::min(list.find(',', start), list.size());
        const auto r = parse_address_range(std::string_view(list).substr(start, comma - start));
        if (!r) {
          error = "--allow: not an IPv4 address or range: " + list.substr(start, comma - start);
          return std::nullopt;
        }
        line.allowed.push_back(*r);
        start = comma + 1;
      }
    } else if (arg == "--pvp") {
      const std::string value = has_value ? args[i + 1] : std::string();
      if (value == "on" || value == "1" || value == "yes") {
        line.pvp = true;
      } else if (value == "off" || value == "0" || value == "no") {
        line.pvp = false;
      } else {
        error = "--pvp needs on or off";
        return std::nullopt;
      }
      ++i;
    } else if (arg == "--party-wait") {
      const std::string value = has_value ? args[i + 1] : std::string();
      if (value == "on" || value == "1" || value == "yes") {
        line.party_wait = true;
      } else if (value == "off" || value == "0" || value == "no") {
        line.party_wait = false;
      } else {
        error = "--party-wait needs on or off";
        return std::nullopt;
      }
      ++i;
    } else if (arg == "--difficulty") {
      const auto choice = parse_difficulty(has_value ? args[i + 1] : std::string());
      if (!choice) {
        error = "--difficulty needs auto, easy, normal, hard or custom:LIFE,DAMAGE,ENEMIES (percent, steps of 25)";
        return std::nullopt;
      }
      line.difficulty = *choice;
      ++i;
    } else if (arg == "--dbno") {
      const std::string value = has_value ? args[i + 1] : std::string();
      if (value == "on" || value == "1" || value == "yes") {
        line.dbno = true;
      } else if (value == "off" || value == "0" || value == "no") {
        line.dbno = false;
      } else {
        error = "--dbno needs on or off";
        return std::nullopt;
      }
      ++i;
    } else if (arg == "--boss-one-owner") {
      const std::string value = has_value ? args[i + 1] : std::string();
      if (value == "on" || value == "1" || value == "yes") {
        line.boss_one_owner = true;
      } else if (value == "off" || value == "0" || value == "no") {
        line.boss_one_owner = false;
      } else {
        error = "--boss-one-owner needs on or off";
        return std::nullopt;
      }
      ++i;
    } else if (arg == "--boss-parts-follow-root") {
      const std::string value = has_value ? args[i + 1] : std::string();
      if (value == "on" || value == "1" || value == "yes") {
        line.boss_parts_follow_root = true;
      } else if (value == "off" || value == "0" || value == "no") {
        line.boss_parts_follow_root = false;
      } else {
        error = "--boss-parts-follow-root needs on or off";
        return std::nullopt;
      }
      ++i;
    } else if (arg == "--approve-joins") {
      line.approve_joins = true;
    } else if (arg == "--open-joins") {
      line.open_joins = true;
    } else if (arg == "--no-ask-new-players") {
      line.no_ask_new_players = true;
    } else if (arg == "--same-network-open") {
      line.same_network_open = true;
    } else if (arg == "--password" || arg == "--password-env") {
      if (!has_value || args[i + 1].empty()) {
        error = arg + " needs a value";
        return std::nullopt;
      }
      const std::string& value = args[++i];
      if (arg == "--password") {
        if (const char* why = host_password_problem(value)) {
          error = std::string("--password: ") + why;
          return std::nullopt;
        }
        line.password = value;
      } else {
        line.password_env = value;
      }
    } else if (arg == "--upnp") {
      line.upnp = true;
    } else if (arg == "--invite") {
      line.invite = true;
    } else if (arg == "--stun" || arg == "--join") {
      if (!has_value || args[i + 1].empty() || args[i + 1].size() > 260) {
        error = arg + " needs an address, for example stun.example.net:3478";
        return std::nullopt;
      }
      if (arg == "--stun") {
        line.stun.push_back(args[++i]);
      } else {
        line.join = args[++i];
      }
    } else if (arg == "--game-port") {
      if (!has_value || !parse_number(args[i + 1], line.game_port)) {
        error = "--game-port needs a port number";
        return std::nullopt;
      }
      ++i;
    } else if (arg == "--relay") {
      line.relay = true;
    } else if (arg == "--relay-via") {
      if (!has_value || args[i + 1].empty()) {
        error = "--relay-via needs the relay's address, for example relay.example.net:27530";
        return std::nullopt;
      }
      line.relay_via = args[++i];
    } else if (arg == "--relay-room") {
      std::optional<std::string> room;
      if (has_value) room = relay::normalize_room(args[i + 1]);
      if (!room) {
        error = "--relay-room needs a room name: 3 to 24 letters, digits, - or _, for example forest-gang";
        return std::nullopt;
      }
      line.relay_room = *room;
      ++i;
    } else if (arg == "--public") {
      line.public_game = true;
    } else if (arg == "--official-key-file") {
      if (!has_value || args[i + 1].empty()) {
        error = "--official-key-file needs the path of the official game's key file";
        return std::nullopt;
      }
      line.official_key_file = args[++i];
    } else if (arg == "--official-relay") {
      if (!has_value || args[i + 1].empty()) {
        error = "--official-relay needs the relay's address as the kits reach it, for example 159.54.182.85:27530";
        return std::nullopt;
      }
      line.official_relay = args[++i];
    } else if (arg == "--dedicated") {
      line.dedicated = true;
    } else if (arg == "--bans-file") {
      if (!has_value || args[i + 1].empty()) {
        error = "--bans-file needs the path of the file that keeps the bans";
        return std::nullopt;
      }
      line.bans_file = args[++i];
    } else if (arg == "--relay-list") {
      // The name shown in the list is optional (the room name without one); the next option is never taken as it.
      list_room = true;
      if (has_value && args[i + 1].rfind("-", 0) != 0) {
        if (!relay::listable_host_name(args[i + 1])) {
          error = "--relay-list: the name to list the room under is 1 to 32 bytes, no control characters";
          return std::nullopt;
        }
        line.relay_list = args[++i];
      }
    } else if (arg == "--source-key-file") {
      if (!has_value || args[i + 1].empty()) {
        error = "--source-key-file needs the path of the file that keeps the relay's source-tag secret";
        return std::nullopt;
      }
      line.source_key_file = args[++i];
    } else if (arg == "--relay-max-per-address") {
      std::uint32_t n = 0;
      if (!has_value || !parse_number(args[++i], n) || n < 1 || n > 64) {
        error = "--relay-max-per-address needs a number from 1 to 64";
        return std::nullopt;
      }
      line.relay_max_per_address = n;
    } else if (arg == "--relay-key" || arg == "--relay-key-env") {
      if (!has_value || args[i + 1].empty() || args[i + 1].size() > 64) {
        error = arg + " needs a value of at most 64 characters";
        return std::nullopt;
      }
      (arg == "--relay-key" ? line.relay_key : line.relay_key_env) = args[++i];
    } else {
      error = "unknown argument: " + arg;
      return std::nullopt;
    }
  }
  if (!line.relay_room.empty() && line.relay_via.empty()) {
    error = "--relay-room is a name on a relay: it needs --relay-via";
    return std::nullopt;
  }
  if (line.dedicated && !line.public_game) {
    error = "--dedicated is the always-on public game: it needs --public";
    return std::nullopt;
  }
  if (!line.official_key_file.empty() && !line.public_game) {
    error = "--official-key-file signs the public listing: it needs --public";
    return std::nullopt;
  }
  if (line.official_key_file.empty() != line.official_relay.empty()) {
    error = "--official-key-file and --official-relay go together (the proof names the relay the kits use)";
    return std::nullopt;
  }
  if (line.dedicated && line.approve_joins) {
    error = "--dedicated has no host to let players in: leave out --approve-joins";
    return std::nullopt;
  }
  if (line.open_joins && (!line.public_game || line.approve_joins)) {
    error = "--open-joins lets a --public game's players in without the host's answer: it needs --public and no "
            "--approve-joins";
    return std::nullopt;
  }
  if (line.dedicated && line.invite) {
    error = "--dedicated reads commands from its console: leave out --invite";
    return std::nullopt;
  }
  if (line.public_game) {
    if (line.relay_via.empty() || line.relay_room.empty()) {
      error = "--public is a public game on the relay's list: it needs --relay-via and --relay-room";
      return std::nullopt;
    }
    if (line.upnp) {
      error = "--public is through the relay only: leave out --upnp (it would open this PC's port)";
      return std::nullopt;
    }
    list_room = true;   // (a public game is always on the list)
  }
  if (list_room && line.relay_list.empty()) line.relay_list = line.relay_room;
  if (list_room && line.relay_room.empty()) {
    error = "--relay-list lists a room: it needs --relay-room (and --relay-via)";
    return std::nullopt;
  }
  if (line.relay && (line.upnp || !line.relay_via.empty())) {
    error = "--relay runs a relay; it cannot also use --upnp or --relay-via";
    return std::nullopt;
  }
  if (!line.join.empty() && (line.relay || line.upnp || line.invite || !line.relay_via.empty())) {
    error = "--join runs Join.bat's helper; it cannot also host (--upnp, --invite, --relay, --relay-via)";
    return std::nullopt;
  }
  if (!line.source_key_file.empty() && !line.relay) {
    error = "--source-key-file is the relay's: it needs --relay";
    return std::nullopt;
  }
  if (line.relay_max_per_address != 0 && !line.relay) {
    error = "--relay-max-per-address is for a relay: it needs --relay";
    return std::nullopt;
  }
  if (line.relay && line.invite) {
    error = "--relay runs a relay; it cannot also use --invite";
    return std::nullopt;
  }
  if (line.test_delay.on() && (line.relay || !line.join.empty())) {
    error = "--test-delay-ms / --test-jitter-ms / --test-loss-pct / --test-rate-kbps are for a game server, not --relay or --join";
    return std::nullopt;
  }
  if (line.relay && !line.port_given) line.port = 27530;
  return line;
}

const char* usage() {
  return "usage: coop_server [--port N] [--bind ADDRESS] [--allow LIST]\n"
         "                   [--game-build ID] [--max-players N] [--max-half-open N]\n"
         "                   [--pose-upload-kbps N] [--run-for-ms N]\n"
         "                   [--password TEXT | --password-env NAME] [--pvp on|off] [--party-wait on|off]\n"
         "                   [--difficulty WHICH] [--dbno on|off] [--approve-joins] [--open-joins]\n"
         "                   [--no-ask-new-players] [--same-network-open]\n"
         "                   [--boss-one-owner on|off] [--boss-parts-follow-root on|off]\n"
         "  --port N         UDP port to listen on (default 27510, 0 for any)\n"
         "  --bind ADDRESS   listen only on this IPv4 address of this PC, for\n"
         "                   example its Hamachi or Radmin address (default: all)\n"
         "  --allow LIST     only these players' IPv4 addresses may connect,\n"
         "                   comma-separated, ranges as 26.0.0.0/8 (default: any)\n"
         "  --game-build ID  game build every player must run (default: the\n"
         "                   first player to join decides)\n"
         "  --max-players N  most players at once, 1 to 16 (default 16)\n"
         "  --pose-upload-kbps N  most kilobits a second of other players' poses\n"
         "                   this server sends everyone together (your upload);\n"
         "                   far players' poses thin out first (default 0: no cap)\n"
         "  --max-half-open N  most connections one address may hold before\n"
         "                   sending HELLO (default 4, 0 for no limit)\n"
         "  --run-for-ms N   stop by itself after N milliseconds\n"
         "  --owner-hold-ms N  after the start, objects get their first owner\n"
         "                   only after N ms, the lowest player number that lists\n"
         "                   them (default 2000; 0: the first to list owns at once)\n"
         "  --password TEXT  players must give this join password; it also\n"
         "                   encrypts the traffic (required, but not with --relay)\n"
         "  --password-env NAME  the join password is in this environment\n"
         "                   variable (keeps it off the command line)\n"
         "  --upnp           ask the router (UPnP) to forward the port while the\n"
         "                   server runs\n"
         "  --relay-via ADDRESS[:PORT]  host through a relay (default port 27530)\n"
         "                   and print a join code for the players\n"
         "  --relay-room NAME  with --relay-via, also hold this room name on the\n"
         "                   relay (3 to 24 letters, digits, - or _): players join\n"
         "                   with the name instead of the code\n"
         "  --relay-list [NAME]  with --relay-room, put the room on the relay's\n"
         "                   public room list, shown as NAME (the room name\n"
         "                   without one; players and version shown too, never\n"
         "                   the password)\n"
         "  --public         a public game: with --relay-via and --relay-room,\n"
         "                   anyone with the room name joins without a password\n"
         "                   (still encrypted), through the relay only, listed\n"
         "  --dedicated      with --public: always on, no hosting game; type\n"
         "                   /players, /kick N, /ban N, /unban KEYID,\n"
         "                   /mute N voice|chat, /unmute N voice|chat\n"
         "  --bans-file PATH  keep bans by player key in this file across runs\n"
         "  --official-key-file PATH  with --public: sign the listing with the\n"
         "                   official game's key (docs/official-game.md)\n"
         "  --official-relay HOST[:PORT]  the relay as the kits reach it (with\n"
         "                   --official-key-file)\n"
         "  --list-rooms HOST[:PORT]  alone: print that relay's public games as\n"
         "                   JSON and end (the kit's launcher); starts no server\n"
         "  --relay          run as a relay for hosts that use --relay-via\n"
         "                   (UDP port 27530 unless --port), not a game server\n"
         "  --relay-key TEXT | --relay-key-env NAME  the relay's host key: on the\n"
         "                   relay, hosts must give it; with --relay-via, the one\n"
         "                   to give\n"
         "  --relay-max-per-address N  with --relay, N sessions from one address\n"
         "  --source-key-file PATH  with --relay, keep the guests' source-tag secret there over restarts\n"
         "                   (1 to 64, default 2; for a test relay that one PC hosts\n"
         "                   many rooms on, public relays keep 2)\n"
         "  --invite         learn this PC's internet address (STUN), print an invite\n"
         "                   code with it and the join password, and take answer\n"
         "                   codes typed here\n"
         "  --stun NAME:PORT STUN server to ask (more than once; default: Google's\n"
         "                   and Cloudflare's free ones)\n"
         "  --join ADDRESS:PORT [--game-port N]  Join.bat's helper for an invite\n"
         "                   code: the game connects to 127.0.0.1:N (27512)\n"
         "  --pvp on|off     players can hurt each other (default: on); the\n"
         "                   host can change it in the game with /pvp\n"
         "  --party-wait on|off  wait for the party before a boss door, a locked\n"
         "                   room or a big chest (default: on); the host can\n"
         "                   change it in the game with /wait\n"
         "  --boss-one-owner on|off  one owner per boss for the whole fight: no\n"
         "                   turns; it changes hands only when its owner is\n"
         "                   down, paused or gone (default: on)\n"
         "  --boss-parts-follow-root on|off  a boss's own parts (tentacles,\n"
         "                   hands) go with its owner (default: on)\n"
         "  --difficulty WHICH  auto, easy, normal, hard or custom:LIFE,DAMAGE,\n"
         "                   ENEMIES (percent, steps of 25), scaled with the number\n"
         "                   of players unless \",fixed\" follows (default: auto,\n"
         "                   normal scaled); the host can change it in the game\n"
         "                   with /difficulty\n"
         "  --dbno on|off    down but not out: a player at no hearts crawls and\n"
         "                   can be revived (default: on); the host can change\n"
         "                   it in the game with /dbno\n"
         "  --approve-joins  each new player waits until the host lets them in\n"
         "                   (/allow or /deny in the game chat; no answer in\n"
         "                   60 s: turned away). The first player in hosts\n"
         "  --open-joins     a --public game lets new players in at once; without\n"
         "                   it each one waits for the host's answer\n"
         "  --no-ask-new-players  after a ban, players the host has not played\n"
         "                   with join without asking (default: they wait)\n"
         "  --same-network-open  players on this network (a private address)\n"
         "                   join without the join password\n"
         "  --test-delay-ms N --test-jitter-ms J  TESTS ONLY (needs OOT_COOP_TEST=1):\n"
         "                   hold every packet N/2 ms each way, +- up to J ms,\n"
         "                   in order (a bad connection for Longshot autotests)\n"
         "  --test-loss-pct P --test-rate-kbps K  TESTS ONLY (needs OOT_COOP_TEST=1):\n"
         "                   lose P% of the unreliable packets each way; each\n"
         "                   player's line K kbit/s each way, in order\n";
}

}  // namespace coop::server
