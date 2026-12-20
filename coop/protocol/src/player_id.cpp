#include "coop/protocol/player_id.hpp"

#include <algorithm>
#include <cctype>
#include <cstring>
#include <memory>
#include <new>

#include <monocypher-ed25519.h>
#include <monocypher.h>

namespace coop::protocol {

namespace {

constexpr char kHostLabel[] = "squadala host id v1";
constexpr char kPlayerLabel[] = "squadala player id v1";
constexpr char kPlayerSeedLabel[] = "squadala player seed v1";
constexpr char kPcLabel[] = "squadala pc part v1";
constexpr char kOldKeyLabel[] = "squadala old key v1";
constexpr char kOldProofLabel[] = "squadala old key proof v1";
constexpr char kTagLabel[] = "squadala player tag v1";
constexpr std::uint32_t kArgonBlocks = 16 * 1024;   // 16 MiB (chosen)
constexpr std::uint32_t kArgonPasses = 3;           // (chosen)

std::vector<std::uint8_t> signed_bytes(const char* label, const JoinNonce& nonce, const KeyShare& client,
                                       const KeyShare& server, const IdPublicKey* host) {
  std::vector<std::uint8_t> out(label, label + std::strlen(label) + 1);   // (with its 0: no label is another's start)
  out.insert(out.end(), nonce.begin(), nonce.end());
  out.insert(out.end(), client.begin(), client.end());
  out.insert(out.end(), server.begin(), server.end());
  if (host) out.insert(out.end(), host->begin(), host->end());
  return out;
}

template <std::size_t N>
std::array<std::uint8_t, N> keyed(std::span<const std::uint8_t> key, const char* label, std::span<const std::uint8_t> data) {
  std::array<std::uint8_t, N> out{};
  crypto_blake2b_ctx ctx;
  crypto_blake2b_keyed_init(&ctx, N, key.data(), key.size());
  crypto_blake2b_update(&ctx, reinterpret_cast<const std::uint8_t*>(label), std::strlen(label) + 1);
  crypto_blake2b_update(&ctx, data.data(), data.size());
  crypto_blake2b_final(&ctx, out.data());
  return out;
}

struct Pair {
  std::array<std::uint8_t, 64> secret{};
  IdPublicKey pub{};
  ~Pair() { crypto_wipe(secret.data(), secret.size()); }
};

void pair_of(const IdSeed& seed, Pair& pair) {
  IdSeed copy = seed;   // (crypto_ed25519_key_pair wipes the seed it is given)
  crypto_ed25519_key_pair(pair.secret.data(), pair.pub.data(), copy.data());
}

}  // namespace

IdPublicKey id_public_key(const IdSeed& seed) {
  Pair pair;
  pair_of(seed, pair);
  return pair.pub;
}

IdSignature host_sign_join(const IdSeed& host_seed, const JoinNonce& nonce, const KeyShare& client_share,
                           const KeyShare& server_share) {
  Pair pair;
  pair_of(host_seed, pair);
  const auto msg = signed_bytes(kHostLabel, nonce, client_share, server_share, nullptr);
  IdSignature sig{};
  crypto_ed25519_sign(sig.data(), pair.secret.data(), msg.data(), msg.size());
  return sig;
}

bool host_join_signed(const IdPublicKey& host, const IdSignature& signature, const JoinNonce& nonce,
                      const KeyShare& client_share, const KeyShare& server_share) {
  const auto msg = signed_bytes(kHostLabel, nonce, client_share, server_share, nullptr);
  return crypto_ed25519_check(signature.data(), host.data(), msg.data(), msg.size()) == 0;
}

IdSeed player_seed_for_host(const IdSeed& player_secret, const IdPublicKey& host) {
  return keyed<32>(player_secret, kPlayerSeedLabel, host);
}

PlayerIdBody make_player_id(const IdSeed& player_secret, const IdPublicKey& host, const JoinNonce& nonce,
                            const KeyShare& client_share, const KeyShare& server_share,
                            std::span<const PcHardened> pcs, const std::optional<PlayerKey>& old_key) {
  PlayerIdBody body;
  IdSeed seed = player_seed_for_host(player_secret, host);
  Pair pair;
  pair_of(seed, pair);
  crypto_wipe(seed.data(), seed.size());
  body.key = pair.pub;
  const auto msg = signed_bytes(kPlayerLabel, nonce, client_share, server_share, &host);
  crypto_ed25519_sign(body.signature.data(), pair.secret.data(), msg.data(), msg.size());
  for (const PcHardened& part : pcs) {
    if (body.pcs.size() >= kMaxPcParts) break;
    body.pcs.push_back(pc_part_for_host(part, host));
  }
  if (old_key) body.old_key_tag = old_key_proof(old_key_hk(host, *old_key), host, nonce, client_share, server_share);
  return body;
}

bool player_id_signed(const PlayerIdBody& body, const IdPublicKey& host, const JoinNonce& nonce,
                      const KeyShare& client_share, const KeyShare& server_share) {
  const auto msg = signed_bytes(kPlayerLabel, nonce, client_share, server_share, &host);
  return crypto_ed25519_check(body.signature.data(), body.key.data(), msg.data(), msg.size()) == 0;
}

std::vector<std::uint8_t> player_id_bytes(const PlayerIdBody& body) {
  // Made at its final size: gcc 13 gives a false -Wstringop-overflow for insert + push_back here.
  const std::size_t n = std::min(body.pcs.size(), kMaxPcParts);
  std::vector<std::uint8_t> out(kIdKeyBytes + kIdSignatureBytes + 1 + n * kPcPartBytes + kOldKeyTagBytes);
  auto at = std::copy(body.key.begin(), body.key.end(), out.begin());
  at = std::copy(body.signature.begin(), body.signature.end(), at);
  *at++ = static_cast<std::uint8_t>(n);
  for (std::size_t i = 0; i < n; ++i) at = std::copy(body.pcs[i].begin(), body.pcs[i].end(), at);
  std::copy(body.old_key_tag.begin(), body.old_key_tag.end(), at);
  return out;
}

std::optional<PlayerIdBody> read_player_id(std::span<const std::uint8_t> b) {
  constexpr std::size_t kFixed = kIdKeyBytes + kIdSignatureBytes + 1 + kOldKeyTagBytes;
  if (b.size() < kFixed) return std::nullopt;
  PlayerIdBody body;
  std::size_t at = 0;
  std::copy_n(b.begin(), kIdKeyBytes, body.key.begin());
  at += kIdKeyBytes;
  std::copy_n(b.begin() + static_cast<std::ptrdiff_t>(at), kIdSignatureBytes, body.signature.begin());
  at += kIdSignatureBytes;
  const std::size_t n = b[at++];
  if (n > kMaxPcParts || b.size() != kFixed + n * kPcPartBytes) return std::nullopt;
  for (std::size_t i = 0; i < n; ++i) {
    PcPart part{};
    std::copy_n(b.begin() + static_cast<std::ptrdiff_t>(at), kPcPartBytes, part.begin());
    at += kPcPartBytes;
    body.pcs.push_back(part);
  }
  std::copy_n(b.begin() + static_cast<std::ptrdiff_t>(at), kOldKeyTagBytes, body.old_key_tag.begin());
  return body;
}

PcPart pc_part_for_host(const PcHardened& part, const IdPublicKey& host) { return keyed<kPcPartBytes>(host, kPcLabel, part); }

OldKeyTag old_key_hk(const IdPublicKey& host, const PlayerKey& raw_key) {
  return keyed<kOldKeyTagBytes>(host, kOldKeyLabel, raw_key);
}

OldKeyTag old_key_proof(const OldKeyTag& hk, const IdPublicKey& host, const JoinNonce& nonce,
                        const KeyShare& client_share, const KeyShare& server_share) {
  const auto msg = signed_bytes(kPlayerLabel, nonce, client_share, server_share, &host);
  return keyed<kOldKeyTagBytes>(hk, kOldProofLabel, msg);
}

PlayerKey player_tag(const IdPublicKey& player) {
  PlayerKey out{};
  crypto_blake2b_keyed(out.data(), out.size(), reinterpret_cast<const std::uint8_t*>(kTagLabel), std::strlen(kTagLabel),
                       player.data(), player.size());
  return out;
}

bool filler_pc_text(std::string_view text) {
  std::string hex;
  for (const char ch : text) {
    if (std::isxdigit(static_cast<unsigned char>(ch))) hex += static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
  }
  if (hex.size() < 8) return true;
  // The makers' placeholders (and ones like them): too few different digits for a real id.
  std::string digits = hex;
  std::sort(digits.begin(), digits.end());
  digits.erase(std::unique(digits.begin(), digits.end()), digits.end());
  if (digits.size() <= 2) return true;
  static constexpr std::string_view kKnown[] = {
      "03000200040005000006000700080009",   // many boards' SMBIOS default
      "00020003000400050006000700080009",
      "12345678123456781234567812345678",
      "0123456789abcdef0123456789abcdef",
      "4c4c4544000000000000000000000000",
  };
  return std::find(std::begin(kKnown), std::end(kKnown), hex) != std::end(kKnown);
}

std::optional<PcHardened> harden_pc_text(std::string_view kind, std::string_view text, const IdPublicKey& host) {
  if (filler_pc_text(text)) return std::nullopt;
  std::string norm;
  for (const char ch : text) {
    if (std::isxdigit(static_cast<unsigned char>(ch))) norm += static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
  }
  std::unique_ptr<std::uint64_t[]> work(new (std::nothrow) std::uint64_t[kArgonBlocks * 128]);
  if (!work) return std::nullopt;
  std::string salt = "squadala pc ";
  salt += kind;
  salt += ' ';
  salt.append(reinterpret_cast<const char*>(host.data()), host.size());
  crypto_argon2_config config{CRYPTO_ARGON2_ID, kArgonBlocks, kArgonPasses, 1};
  crypto_argon2_inputs inputs{reinterpret_cast<const std::uint8_t*>(norm.data()),
                              reinterpret_cast<const std::uint8_t*>(salt.data()),
                              static_cast<std::uint32_t>(norm.size()), static_cast<std::uint32_t>(salt.size())};
  PcHardened out{};
  crypto_argon2(out.data(), static_cast<std::uint32_t>(out.size()), work.get(), config, inputs, crypto_argon2_no_extras);
  crypto_wipe(work.get(), kArgonBlocks * 1024);
  crypto_wipe(norm.data(), norm.size());
  return out;
}

std::string id_hex(std::span<const std::uint8_t> bytes) {
  static constexpr char kHex[] = "0123456789abcdef";
  std::string out;
  out.reserve(bytes.size() * 2);
  for (const std::uint8_t b : bytes) {
    out += kHex[b >> 4];
    out += kHex[b & 15];
  }
  return out;
}

}  // namespace coop::protocol
