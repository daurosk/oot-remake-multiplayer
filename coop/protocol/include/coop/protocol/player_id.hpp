#pragma once

// The host's and the player's ids (design-perma-ban-0144, HOST_ID 527 and PLAYER_ID 528; docs/protocol.md "Player ids").
// The host's id is an Ed25519 public key; it signs each join (label, nonce, the game's share, the server's share), so a
// HOST_ID shown by another host (or copied from another connection) does not check. The player's key pair is made from
// the player's own secret (player-id.txt) and the host's public key, so it differs per host and two hosts cannot match
// players; it signs the same bytes plus the host's key. PC id parts are hardened once per start (Argon2, off the game
// thread) and then keyed with the host's public key: each host sees another value, and none is the PC's raw id.

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "coop/protocol/key_bytes.hpp"

namespace coop::protocol {

using IdSeed = std::array<std::uint8_t, 32>;        // a host's private key (coop-host-key.txt) or a player's secret
using PcHardened = std::array<std::uint8_t, 32>;    // one PC id part after Argon2 (never sent)

struct PlayerIdBody {
  IdPublicKey key{};               // the player's public key for this host
  IdSignature signature{};
  std::vector<PcPart> pcs;         // 0 to kMaxPcParts, keyed with the host's key
  // The old player key's proof (review 12-17): BLAKE2b keyed with hk = old_key_hk(host, raw key) over this join's signed
  // bytes, so it is new on each connection and no lasting id on the wire; all 0: no old key.
  OldKeyTag old_key_tag{};
  bool operator==(const PlayerIdBody&) const = default;
};

IdPublicKey id_public_key(const IdSeed& seed);
IdSignature host_sign_join(const IdSeed& host_seed, const JoinNonce& nonce, const KeyShare& client_share,
                           const KeyShare& server_share);
bool host_join_signed(const IdPublicKey& host, const IdSignature& signature, const JoinNonce& nonce,
                      const KeyShare& client_share, const KeyShare& server_share);

// The player's key pair seed for this host: BLAKE2b keyed with the player's secret over the host's public key.
IdSeed player_seed_for_host(const IdSeed& player_secret, const IdPublicKey& host);
PlayerIdBody make_player_id(const IdSeed& player_secret, const IdPublicKey& host, const JoinNonce& nonce,
                            const KeyShare& client_share, const KeyShare& server_share,
                            std::span<const PcHardened> pcs, const std::optional<PlayerKey>& old_key);
bool player_id_signed(const PlayerIdBody& body, const IdPublicKey& host, const JoinNonce& nonce,
                      const KeyShare& client_share, const KeyShare& server_share);

// PLAYER_ID's sealed bytes, before sealing (traffic_crypto seal_player_id) and after opening.
std::vector<std::uint8_t> player_id_bytes(const PlayerIdBody& body);
std::optional<PlayerIdBody> read_player_id(std::span<const std::uint8_t> bytes);

PcPart pc_part_for_host(const PcHardened& part, const IdPublicKey& host);
// hk: what the ban list keeps of an old raw key (never the raw key), and the proof a new game shows of it.
OldKeyTag old_key_hk(const IdPublicKey& host, const PlayerKey& raw_key);
OldKeyTag old_key_proof(const OldKeyTag& hk, const IdPublicKey& host, const JoinNonce& nonce,
                        const KeyShare& client_share, const KeyShare& server_share);
// What the server knows a proven player by (its lobby key, "k:" ids, the ban list's "p:"): BLAKE2b-128 of its key.
PlayerKey player_tag(const IdPublicKey& player);

// A PC id text as read (a MachineGuid, /etc/machine-id, an SMBIOS UUID): filler values (empty, all 0, all F, the
// makers' known placeholders, two or fewer different digits) count as none.
bool filler_pc_text(std::string_view text);
// Argon2id (16 MiB, 3 passes) over the text, salted with its kind ("machine", "board") and the host's public id (review
// 12-17: no one table serves all hosts; the caller keeps it per host for the run); none: filler, or no memory for it.
std::optional<PcHardened> harden_pc_text(std::string_view kind, std::string_view text, const IdPublicKey& host);

std::string id_hex(std::span<const std::uint8_t> bytes);

}  // namespace coop::protocol
