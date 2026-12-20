// Host and player ids (coop/protocol/player_id.hpp, design-perma-ban-0144): signatures bound to the join, per-host
// player ids and PC parts, the PLAYER_ID body, filler PC ids.

#include <doctest/doctest.h>

#include <vector>

#include "coop/protocol/codec.hpp"
#include "coop/protocol/player_id.hpp"
#include "coop/protocol/traffic_crypto.hpp"

using namespace coop::protocol;

namespace {

IdSeed seed_of(std::uint8_t b) {
  IdSeed s{};
  s.fill(b);
  return s;
}

JoinNonce nonce_of(std::uint8_t b) {
  JoinNonce n{};
  n.fill(b);
  return n;
}

KeyShare share_of(std::uint8_t b) {
  KeyShare k{};
  k.fill(b);
  return k;
}

}  // namespace

TEST_CASE("player id: the host's signature checks for its own join only") {
  const IdSeed host = seed_of(1);
  const IdPublicKey pub = id_public_key(host);
  const IdSignature sig = host_sign_join(host, nonce_of(2), share_of(3), share_of(4));
  CHECK(host_join_signed(pub, sig, nonce_of(2), share_of(3), share_of(4)));
  // Copied to another connection (another nonce or share): it does not check.
  CHECK_FALSE(host_join_signed(pub, sig, nonce_of(9), share_of(3), share_of(4)));
  CHECK_FALSE(host_join_signed(pub, sig, nonce_of(2), share_of(9), share_of(4)));
  CHECK_FALSE(host_join_signed(pub, sig, nonce_of(2), share_of(3), share_of(9)));
  // Another host's key with this signature: no.
  CHECK_FALSE(host_join_signed(id_public_key(seed_of(5)), sig, nonce_of(2), share_of(3), share_of(4)));
}

TEST_CASE("player id: a player's id and PC parts differ per host, and its signature is bound to the join and host") {
  const IdSeed player = seed_of(7);
  const IdPublicKey host_a = id_public_key(seed_of(1)), host_b = id_public_key(seed_of(2));
  const std::vector<PcHardened> pcs{PcHardened{1, 2, 3}, PcHardened{4, 5, 6}};
  PlayerKey old{};
  old.fill(0x42);
  const PlayerIdBody a = make_player_id(player, host_a, nonce_of(2), share_of(3), share_of(4), pcs, old);
  const PlayerIdBody b = make_player_id(player, host_b, nonce_of(2), share_of(3), share_of(4), pcs, old);
  CHECK(a.key != b.key);
  REQUIRE(a.pcs.size() == 2);
  CHECK(a.pcs[0] != b.pcs[0]);
  CHECK(a.old_key_tag != b.old_key_tag);
  CHECK(a.old_key_tag == old_key_proof(old_key_hk(host_a, old), host_a, nonce_of(2), share_of(3), share_of(4)));
  // The proof is new on each join: no lasting id on the wire.
  CHECK(make_player_id(player, host_a, nonce_of(8), share_of(3), share_of(4), pcs, old).old_key_tag != a.old_key_tag);
  CHECK(player_tag(a.key) != player_tag(b.key));
  // The same player, host and PC: the same ids on every join.
  const PlayerIdBody again = make_player_id(player, host_a, nonce_of(8), share_of(8), share_of(8), pcs, old);
  CHECK(again.key == a.key);
  CHECK(again.pcs == a.pcs);
  CHECK(again.old_key_tag != a.old_key_tag);
  CHECK(player_id_signed(a, host_a, nonce_of(2), share_of(3), share_of(4)));
  // Copied from another connection, or shown to another host: refused.
  CHECK_FALSE(player_id_signed(a, host_a, nonce_of(8), share_of(3), share_of(4)));
  CHECK_FALSE(player_id_signed(a, host_b, nonce_of(2), share_of(3), share_of(4)));
  // No old key: the tag is all 0.
  const PlayerIdBody none = make_player_id(player, host_a, nonce_of(2), share_of(3), share_of(4), {}, std::nullopt);
  CHECK(none.old_key_tag == OldKeyTag{});
  CHECK(none.pcs.empty());
}

TEST_CASE("player id: PLAYER_ID's body reads back, a wrong size or part count does not") {
  const PlayerIdBody body = make_player_id(seed_of(7), id_public_key(seed_of(1)), nonce_of(2), share_of(3),
                                           share_of(4), std::vector<PcHardened>{PcHardened{9}}, std::nullopt);
  const std::vector<std::uint8_t> bytes = player_id_bytes(body);
  CHECK(bytes.size() + 16 == kMinSealedPlayerIdBytes + kPcPartBytes);
  CHECK(read_player_id(bytes) == body);
  std::vector<std::uint8_t> bad = bytes;
  bad.pop_back();
  CHECK_FALSE(read_player_id(bad));
  bad = bytes;
  bad[kIdKeyBytes + kIdSignatureBytes] = 3;   // three parts: more than kMaxPcParts
  CHECK_FALSE(read_player_id(bad));
  CHECK_FALSE(read_player_id(std::vector<std::uint8_t>(10)));
}

TEST_CASE("player id: filler PC ids count as none, real ones harden the same way each time") {
  CHECK(filler_pc_text(""));
  CHECK(filler_pc_text("00000000-0000-0000-0000-000000000000"));
  CHECK(filler_pc_text("FFFFFFFF-FFFF-FFFF-FFFF-FFFFFFFFFFFF"));
  CHECK(filler_pc_text("03000200-0400-0500-0006-000700080009"));
  CHECK(filler_pc_text("{10101010-0101-1010-0101-010101010101}"));
  CHECK_FALSE(filler_pc_text("6f1c2a9e-4b7d-4e2a-9c3b-8d1e5f0a7b26"));
  const IdPublicKey host = id_public_key(seed_of(1));
  CHECK_FALSE(harden_pc_text("board", "00000000-0000-0000-0000-000000000000", host));
  const auto a = harden_pc_text("machine", "6f1c2a9e-4b7d-4e2a-9c3b-8d1e5f0a7b26", host);
  const auto b = harden_pc_text("machine", "6F1C2A9E-4B7D-4E2A-9C3B-8D1E5F0A7B26", host);
  const auto c = harden_pc_text("board", "6f1c2a9e-4b7d-4e2a-9c3b-8d1e5f0a7b26", host);
  const auto d = harden_pc_text("machine", "6f1c2a9e-4b7d-4e2a-9c3b-8d1e5f0a7b26", id_public_key(seed_of(2)));
  REQUIRE(a);
  CHECK(a == b);   // (case and dashes do not matter)
  CHECK(a != c);   // (the kind is in the salt)
  CHECK(a != d);   // (and the host's id: no one table serves all hosts)
  CHECK(id_hex(*a).find("6f1c2a9e") == std::string::npos);
}

TEST_CASE("player id: HOST_ID and PLAYER_ID have their numbers, channel, senders and sizes") {
  CHECK(static_cast<std::uint16_t>(MessageType::host_id) == 527);
  CHECK(static_cast<std::uint16_t>(MessageType::player_id) == 528);
  CHECK(kProtocolVersion == 27);   // (no bump: older builds drop both as unknown types)
  for (const auto t : {MessageType::host_id, MessageType::player_id}) {
    CHECK(channel_of(t) == kChannelSession);
    CHECK_FALSE(allowed_on_channel(t, kChannelProgress));
  }
  CHECK(may_send(Sender::server, MessageType::host_id));
  CHECK_FALSE(may_send(Sender::client, MessageType::host_id));
  CHECK(may_send(Sender::client, MessageType::player_id));
  CHECK_FALSE(may_send(Sender::server, MessageType::player_id));
  CHECK(type_name(527) == "HOST_ID");
  CHECK(type_name(528) == "PLAYER_ID");
  std::vector<std::uint8_t> b;
  REQUIRE(encode(HostId{IdPublicKey{1}, IdSignature{2}}, b) == Error::none);
  CHECK(b.size() == 4 + 32 + 64);
  Message m;
  REQUIRE(decode(b, m) == Error::none);
  CHECK(std::get<HostId>(m).host_key[0] == 1);
  b.pop_back();
  b[2] = static_cast<std::uint8_t>(b.size() - 4);
  CHECK(decode(b, m) != Error::none);
  // PLAYER_ID: the minimum, plus 16 a part, at most two parts; anything else is refused both ways.
  for (std::size_t n : {kMinSealedPlayerIdBytes, kMinSealedPlayerIdBytes + 16, kMaxSealedPlayerIdBytes}) {
    b.clear();
    REQUIRE(encode(PlayerId{std::vector<std::uint8_t>(n, 3)}, b) == Error::none);
    REQUIRE(decode(b, m) == Error::none);
    CHECK(std::get<PlayerId>(m).sealed.size() == n);
  }
  for (std::size_t n : {std::size_t{0}, kMinSealedPlayerIdBytes - 1, kMinSealedPlayerIdBytes + 1, kMaxSealedPlayerIdBytes + 16}) {
    b.clear();
    CHECK(encode(PlayerId{std::vector<std::uint8_t>(n, 3)}, b) == Error::bad_value);
  }
  b.clear();
  REQUIRE(encode(PlayerId{std::vector<std::uint8_t>(kMinSealedPlayerIdBytes, 3)}, b) == Error::none);
  b.push_back(0);
  b[2] = static_cast<std::uint8_t>(b.size() - 4);
  CHECK(decode(b, m) == Error::bad_value);
}

TEST_CASE("player id: sealed under its own subkey, it opens only with this connection's key") {
  std::array<std::uint8_t, 32> key{};
  key.fill(5);
  const PlayerIdBody body = make_player_id(seed_of(7), id_public_key(seed_of(1)), nonce_of(2), share_of(3),
                                           share_of(4), std::vector<PcHardened>{PcHardened{1}, PcHardened{2}}, std::nullopt);
  const std::vector<std::uint8_t> plain = player_id_bytes(body);
  const std::vector<std::uint8_t> sealed = seal_player_id(key, plain);
  CHECK(sealed.size() == kMaxSealedPlayerIdBytes);
  CHECK(open_player_id(key, sealed) == plain);
  std::array<std::uint8_t, 32> other = key;
  other[0] = 6;
  CHECK_FALSE(open_player_id(other, sealed));
  // Not the player key's seal: the same key never seals both under one subkey.
  PlayerKey k{};
  const SealedPlayerKey sk = seal_player_key(key, k);
  const std::vector<std::uint8_t> sealed_k = seal_player_id(key, k);
  CHECK_FALSE(std::equal(sk.begin(), sk.end(), sealed_k.begin()));
}
