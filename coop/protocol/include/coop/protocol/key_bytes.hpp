#pragma once

// The fixed-size keys and nonces the messages carry (HELLO, JOIN_CHALLENGE,
// JOIN_PROOF, REJOIN_TOKEN): only their sizes and array types, so the message
// headers need neither the join password's rules (join_password.hpp) nor the
// traffic encryption (traffic_crypto.hpp).

#include <array>
#include <cstddef>
#include <cstdint>

namespace coop::protocol {

inline constexpr std::size_t kJoinNonceBytes = 32;
inline constexpr std::size_t kJoinProofBytes = 32;
using JoinNonce = std::array<std::uint8_t, kJoinNonceBytes>;
using JoinProofBytes = std::array<std::uint8_t, kJoinProofBytes>;

inline constexpr std::size_t kKeyShareBytes = 32;
using KeyShare = std::array<std::uint8_t, kKeyShareBytes>;

// A player's own key (protocol 11, the Lobby): 16 random bytes a kit makes
// once and keeps (player-key.txt beside coop.ini), so the host's mutes and
// bans follow the player, not the name. It goes to the server sealed in
// JOIN_PROOF (seal_player_key), never in the plain HELLO, so nobody on the
// way (a relay) reads it, and the server never relays it.
inline constexpr std::size_t kPlayerKeyBytes = 16;
using PlayerKey = std::array<std::uint8_t, kPlayerKeyBytes>;
inline constexpr std::size_t kSealedPlayerKeyBytes = kPlayerKeyBytes + 16;  // the key, then its tag
using SealedPlayerKey = std::array<std::uint8_t, kSealedPlayerKeyBytes>;

// Player ids (design-perma-ban-0144, HOST_ID and PLAYER_ID; player_id.hpp): Ed25519 keys and signatures, the PC id
// parts and the old key's tag as PLAYER_ID carries them.
inline constexpr std::size_t kIdKeyBytes = 32;
inline constexpr std::size_t kIdSignatureBytes = 64;
inline constexpr std::size_t kPcPartBytes = 16;
inline constexpr std::size_t kMaxPcParts = 2;
inline constexpr std::size_t kOldKeyTagBytes = 16;
using IdPublicKey = std::array<std::uint8_t, kIdKeyBytes>;
using IdSignature = std::array<std::uint8_t, kIdSignatureBytes>;
using PcPart = std::array<std::uint8_t, kPcPartBytes>;
using OldKeyTag = std::array<std::uint8_t, kOldKeyTagBytes>;
// PLAYER_ID's sealed body: key, signature, u8 part count, the parts, the old key's tag, then the seal's 16-byte tag.
inline constexpr std::size_t kMinSealedPlayerIdBytes = kIdKeyBytes + kIdSignatureBytes + 1 + kOldKeyTagBytes + 16;
inline constexpr std::size_t kMaxSealedPlayerIdBytes = kMinSealedPlayerIdBytes + kMaxPcParts * kPcPartBytes;

}  // namespace coop::protocol
