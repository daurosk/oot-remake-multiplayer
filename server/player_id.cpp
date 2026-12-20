#include "player_id.hpp"

#include <filesystem>
#include <fstream>
#include <sstream>

#include "coop/protocol/join_password.hpp"
#include "monocypher.h"

namespace coop::server {

HostIdentity::HostIdentity(const protocol::IdSeed& seed) : seed_(seed), public_(protocol::id_public_key(seed)) {}

HostIdentity::~HostIdentity() { crypto_wipe(seed_.data(), seed_.size()); }

std::shared_ptr<const HostIdentity> HostIdentity::fresh() {
  protocol::IdSeed seed = protocol::random_nonce();
  auto out = std::make_shared<const HostIdentity>(seed);
  crypto_wipe(seed.data(), seed.size());
  return out;
}

std::string host_key_text(const protocol::IdSeed& seed) {
  return "# This host's private key (design-perma-ban-0144). Keep it with coop-banlist.txt; never share it.\n"
         "# Without it the ban list stops knowing the players it holds (their names stay).\n" +
         protocol::id_hex(seed) + "\n";
}

bool parse_host_key(std::string_view text, protocol::IdSeed& out) {
  std::istringstream in{std::string(text)};
  std::string line;
  while (std::getline(in, line)) {
    while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
    if (line.empty() || line[0] == '#') continue;
    if (line.size() != 64 || line.find_first_not_of("0123456789abcdef") != std::string::npos) return false;
    for (std::size_t i = 0; i < 32; ++i) out[i] = static_cast<std::uint8_t>(std::stoi(line.substr(2 * i, 2), nullptr, 16));
    return true;
  }
  return false;
}

std::shared_ptr<const HostIdentity> HostIdentity::load_or_make(const std::string& path, std::string& note) {
  const std::filesystem::path file(std::u8string(path.begin(), path.end()));
  std::error_code ec;
  protocol::IdSeed seed{};
  if (std::filesystem::is_regular_file(file, ec)) {
    std::ifstream in(file, std::ios::binary);
    std::ostringstream text;
    text << in.rdbuf();
    if (parse_host_key(text.str(), seed)) {
      auto out = std::make_shared<const HostIdentity>(seed);
      crypto_wipe(seed.data(), seed.size());
      return out;
    }
    note = "the host key file does not read; a new key is made (bans by player id and PC no longer match)";
  }
  seed = protocol::random_nonce();
  std::filesystem::create_directories(file.parent_path(), ec);
  {
    std::ofstream out(file, std::ios::binary | std::ios::trunc);
    out << host_key_text(seed);
    if (!out.good()) note = "the host key could not be written: it holds for this run only";
    else if (note.empty()) note = "a new host key was made";
  }
  auto out = std::make_shared<const HostIdentity>(seed);
  crypto_wipe(seed.data(), seed.size());
  return out;
}

protocol::IdSignature HostIdentity::sign_join(const protocol::JoinNonce& nonce, const protocol::KeyShare& client_share,
                                              const protocol::KeyShare& server_share) const {
  return protocol::host_sign_join(seed_, nonce, client_share, server_share);
}

std::string HostIdentity::keyed_hex(std::string_view label, std::span<const std::uint8_t> data) const {
  // Key separation (review 12-17): a subkey with its own label, never the signing key itself.
  static constexpr char kHashKey[] = "squadala host hash key v1";
  std::uint8_t sub[32];
  crypto_blake2b_keyed(sub, sizeof sub, seed_.data(), seed_.size(), reinterpret_cast<const std::uint8_t*>(kHashKey),
                       sizeof kHashKey - 1);
  std::uint8_t out[16];
  crypto_blake2b_ctx ctx;
  crypto_blake2b_keyed_init(&ctx, sizeof out, sub, sizeof sub);
  crypto_wipe(sub, sizeof sub);
  crypto_blake2b_update(&ctx, reinterpret_cast<const std::uint8_t*>(label.data()), label.size());
  const std::uint8_t zero = 0;
  crypto_blake2b_update(&ctx, &zero, 1);
  crypto_blake2b_update(&ctx, data.data(), data.size());
  crypto_blake2b_final(&ctx, out);
  return protocol::id_hex(out);
}

}  // namespace coop::server
