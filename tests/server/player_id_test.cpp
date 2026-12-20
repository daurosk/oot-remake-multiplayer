// The host's id (server/player_id.hpp): kept in a file, a broken file makes a new one, signs joins, keys hashes.

#include <doctest/doctest.h>

#include <filesystem>
#include <fstream>
#include <string>

#include "player_id.hpp"
#include "../test_temp.h"

using namespace coop::server;

TEST_CASE("host id: made once in its file, read back the same, never written into the note") {
  const std::filesystem::path dir = ModTestDir("host-id");
  const std::string path = (dir / "coop-host-key.txt").string();
  std::string note;
  const auto first = HostIdentity::load_or_make(path, note);
  CHECK(note == "a new host key was made");
  note.clear();
  const auto again = HostIdentity::load_or_make(path, note);
  CHECK(note.empty());
  CHECK(first->public_key() == again->public_key());
  // The hashes are keyed with the private key: another host gets others.
  const std::uint8_t addr[4] = {1, 2, 3, 4};
  CHECK(first->keyed_hex("net", addr) == again->keyed_hex("net", addr));
  CHECK(first->keyed_hex("net", addr) != HostIdentity::fresh()->keyed_hex("net", addr));
  CHECK(first->keyed_hex("net", addr).size() == 32);
  // A file that does not read: a new key, said so.
  { std::ofstream(path, std::ios::trunc) << "not a key\n"; }
  const auto broken = HostIdentity::load_or_make(path, note);
  CHECK(note.find("does not read") != std::string::npos);
  CHECK(broken->public_key() != first->public_key());
}
