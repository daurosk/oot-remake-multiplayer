#pragma once

// The host's id (design-perma-ban-0144): an Ed25519 key kept in coop-host-key.txt beside coop.ini (the official game:
// beside bans.txt). Its public half goes to every joining game (HOST_ID), which makes its player id and PC id parts
// for this host from it; its private half signs each join and hashes the ban list's network and Steam ids, so the list
// alone gives away no address or Steam id. Never logged, never in a report.

#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <string_view>

#include "coop/protocol/player_id.hpp"

namespace coop::server {

class HostIdentity {
 public:
  explicit HostIdentity(const protocol::IdSeed& seed);
  ~HostIdentity();
  HostIdentity(const HostIdentity&) = default;
  HostIdentity& operator=(const HostIdentity&) = default;

  // A key for this run only (no file: a test, or a host that keeps no list).
  static std::shared_ptr<const HostIdentity> fresh();
  // The key in `path`, or a new one written there. `note`: what happened, never the key. A key that cannot be written
  // holds for this run only.
  static std::shared_ptr<const HostIdentity> load_or_make(const std::string& path, std::string& note);

  const protocol::IdPublicKey& public_key() const { return public_; }
  protocol::IdSignature sign_join(const protocol::JoinNonce& nonce, const protocol::KeyShare& client_share,
                                  const protocol::KeyShare& server_share) const;
  // 16 bytes of BLAKE2b keyed with the private key over (label, data), as hex: the ban list's "net:" and "m:".
  std::string keyed_hex(std::string_view label, std::span<const std::uint8_t> data) const;

 private:
  protocol::IdSeed seed_{};
  protocol::IdPublicKey public_{};
};

// The host key's text in a file, and back (64 hex digits; other lines are comments).
std::string host_key_text(const protocol::IdSeed& seed);
bool parse_host_key(std::string_view text, protocol::IdSeed& out);

}  // namespace coop::server
