#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>
#include <ostream>  // doctest prints string_view through it
#include <string>
#include <utility>
#include <vector>

#include "coop/protocol/codec.hpp"
#include "coop/protocol/difficulty.hpp"
#include "samples.hpp"

using namespace coop::protocol;
using Bytes = std::vector<std::uint8_t>;

namespace {

Bytes must_encode(const Message& m) {
  Bytes out;
  REQUIRE(encode(m, out) == Error::none);
  return out;
}

Error decode_bytes(const Bytes& b) {
  Message m;
  return decode(b, m);
}

void put_u16(Bytes& b, std::uint16_t v) {
  b.push_back(static_cast<std::uint8_t>(v));
  b.push_back(static_cast<std::uint8_t>(v >> 8));
}

void set_u16(Bytes& b, std::size_t at, std::uint16_t v) {
  b[at] = static_cast<std::uint8_t>(v);
  b[at + 1] = static_cast<std::uint8_t>(v >> 8);
}

// Rewrites the header length after the body was changed by hand.
void fix_length(Bytes& b) { set_u16(b, 2, static_cast<std::uint16_t>(b.size() - kHeaderSize)); }

Bytes encoded_sample(const PlayerSample& s) { return must_encode(Message{s}); }

}  // namespace

TEST_CASE("every message survives a round trip") {
  for (const Message& m : test::every_message()) {
    CAPTURE(m.index());
    const Bytes b = must_encode(m);
    Message back;
    REQUIRE(decode(b, back) == Error::none);
    CHECK(back == m);
    CHECK(type_of(back) == type_of(m));
  }
}

TEST_CASE("the header is little-endian type then body length") {
  const Bytes b = must_encode(Ping{0x0102030405060708ull});
  REQUIRE(b.size() == kHeaderSize + 8);
  CHECK(b[0] == 6);  // PING
  CHECK(b[1] == 0);
  CHECK(b[2] == 8);
  CHECK(b[3] == 0);
  CHECK(b[4] == 0x08);  // lowest byte first, whatever the host
  CHECK(b[11] == 0x01);
}

TEST_CASE("floats are IEEE-754 little-endian") {
  PlayerSample s;
  s.position = Vec3{1.0f, 0.0f, 0.0f};
  const Bytes b = encoded_sample(s);
  // header 4, player 1, time component 4+12, position header 4
  const std::size_t at = 4 + 1 + 16 + 4;
  CHECK(b[at + 0] == 0x00);
  CHECK(b[at + 1] == 0x00);
  CHECK(b[at + 2] == 0x80);
  CHECK(b[at + 3] == 0x3F);
}

TEST_CASE("channels follow the transport table") {
  CHECK(channel_of(Hello{}) == kChannelSession);
  CHECK(channel_of(Chat{}) == kChannelSession);
  CHECK(channel_of(PlayerStatus{}) == kChannelSession);
  CHECK(channel_of(PlayerSample{}) == kChannelPlayerSamples);
}

TEST_CASE("an unknown sample component is skipped by its length") {
  Bytes b = encoded_sample(test::full_sample());
  // Append component 999 with 5 bytes of data, and component 0 with none.
  put_u16(b, 999);
  put_u16(b, 5);
  for (int i = 0; i < 5; ++i) b.push_back(0xAB);
  put_u16(b, 0);
  put_u16(b, 0);
  fix_length(b);
  Message back;
  REQUIRE(decode(b, back) == Error::none);
  CHECK(back == Message{test::full_sample()});
}

TEST_CASE("fix-twinrova-0140: a sample carries the Mirror Shield state, component 11 (no bump)") {
  PlayerSample s = test::full_sample();
  s.shield_state = 3;
  Message back;
  REQUIRE(decode(encoded_sample(s), back) == Error::none);
  CHECK(back == Message{s});
  // An older sender: no component, nothing.
  REQUIRE(decode(encoded_sample(test::full_sample()), back) == Error::none);
  CHECK_FALSE(std::get<PlayerSample>(back).shield_state.has_value());
  // A wrong length is refused.
  Bytes b = encoded_sample(test::full_sample());
  put_u16(b, 11);
  put_u16(b, 2);
  b.push_back(1);
  b.push_back(2);
  fix_length(b);
  CHECK(decode(b, back) == Error::bad_length);
}

TEST_CASE("fix-twinrova-0140: an older peer skips component 11 and keeps the rest of the sample") {
  PlayerSample s = test::full_sample();
  s.shield_state = 3;
  const Bytes old_bytes = encoded_sample(test::full_sample());
  Bytes b = encoded_sample(s);
  // The new component is one trailing record (id, length 4, u32) after everything an older build sends.
  REQUIRE(b.size() == old_bytes.size() + 8);
  CHECK(std::equal(old_bytes.begin() + kHeaderSize, old_bytes.end(), b.begin() + kHeaderSize));
  Bytes tail;
  put_u16(tail, 11);
  put_u16(tail, 4);
  CHECK(std::equal(tail.begin(), tail.end(), b.begin() + old_bytes.size()));
  // An older build does not know id 11: the same record under an id it does not know is skipped by its length.
  const std::size_t id_at = old_bytes.size();
  Bytes probe;
  put_u16(probe, 999);
  b[id_at] = probe[0];
  b[id_at + 1] = probe[1];
  Message back;
  REQUIRE(decode(b, back) == Error::none);
  CHECK(back == Message{test::full_sample()});
}

TEST_CASE("build-pvp-shield-block-p1: a sample carries the Link's guard, component 12 (no bump)") {
  PlayerSample s = test::full_sample();
  s.guard_state = kGuardStateGuarding | kGuardStateLockOn;
  Message back;
  REQUIRE(decode(encoded_sample(s), back) == Error::none);
  CHECK(back == Message{s});
  s.guard_state = 0;
  REQUIRE(decode(encoded_sample(s), back) == Error::none);
  CHECK(std::get<PlayerSample>(back).guard_state == std::optional<std::uint8_t>(0));
  // An older sender: no component, nothing.
  REQUIRE(decode(encoded_sample(test::full_sample()), back) == Error::none);
  CHECK_FALSE(std::get<PlayerSample>(back).guard_state.has_value());
  // A wrong length is refused.
  Bytes b = encoded_sample(test::full_sample());
  put_u16(b, 12);
  put_u16(b, 2);
  b.push_back(1);
  b.push_back(0);
  fix_length(b);
  CHECK(decode(b, back) == Error::bad_length);
  // Bits past 0 and 1: a reader drops them (a later build may add some) and keeps the sample; a writer refuses them.
  Bytes c = encoded_sample(test::full_sample());
  put_u16(c, 12);
  put_u16(c, 1);
  c.push_back(0x05);
  fix_length(c);
  REQUIRE(decode(c, back) == Error::none);
  CHECK(std::get<PlayerSample>(back).guard_state == std::optional<std::uint8_t>(kGuardStateGuarding));
  PlayerSample bad = test::full_sample();
  bad.guard_state = 0x80;
  Bytes out;
  CHECK(encode(Message{bad}, out) == Error::bad_value);
}

TEST_CASE("build-pvp-shield-block-p1: an older peer skips component 12 and keeps the rest of the sample") {
  PlayerSample s = test::full_sample();
  s.guard_state = kGuardStateGuarding;
  const Bytes old_bytes = encoded_sample(test::full_sample());
  Bytes b = encoded_sample(s);
  // The new component is one trailing record (id, length 1, u8) after everything an older build sends.
  REQUIRE(b.size() == old_bytes.size() + 5);
  CHECK(std::equal(old_bytes.begin() + kHeaderSize, old_bytes.end(), b.begin() + kHeaderSize));
  Bytes tail;
  put_u16(tail, 12);
  put_u16(tail, 1);
  CHECK(std::equal(tail.begin(), tail.end(), b.begin() + old_bytes.size()));
  // An older build does not know id 12: the same record under an id it does not know is skipped by its length.
  const std::size_t id_at = old_bytes.size();
  Bytes probe;
  put_u16(probe, 999);
  b[id_at] = probe[0];
  b[id_at + 1] = probe[1];
  Message back;
  REQUIRE(decode(b, back) == Error::none);
  CHECK(back == Message{test::full_sample()});
}

TEST_CASE("an unknown message type is reported, not decoded") {
  Bytes b;
  put_u16(b, 60000);  // no type there (500 is LINK_SOUND)
  put_u16(b, 2);
  b.push_back(1);
  b.push_back(2);
  CHECK(decode_bytes(b) == Error::unknown_type);
}

TEST_CASE("bad lengths are refused") {
  SUBCASE("header length past the end") {
    Bytes b = must_encode(Ping{1});
    set_u16(b, 2, 9);
    CHECK(decode_bytes(b) == Error::truncated);
  }
  SUBCASE("header length short of the end") {
    Bytes b = must_encode(Ping{1});
    b.push_back(0);
    CHECK(decode_bytes(b) == Error::trailing_bytes);
  }
  SUBCASE("body longer than the message needs") {
    Bytes b = must_encode(Ping{1});
    b.push_back(0);
    fix_length(b);
    CHECK(decode_bytes(b) == Error::trailing_bytes);
  }
  SUBCASE("component length past the body") {
    Bytes b = encoded_sample(test::full_sample());
    put_u16(b, 999);
    put_u16(b, 50);
    b.push_back(0);
    fix_length(b);
    CHECK(decode_bytes(b) == Error::bad_length);
  }
  SUBCASE("known component with the wrong length") {
    PlayerSample s;
    s.age = Age::child;
    Bytes b = encoded_sample(s);
    // The age component is last: id, length 1, value. Make it length 2.
    const std::size_t len_at = b.size() - 3;
    set_u16(b, len_at, 2);
    b.push_back(0);
    fix_length(b);
    CHECK(decode_bytes(b) == Error::bad_length);
    // And length 0.
    b.resize(b.size() - 2);
    set_u16(b, len_at, 0);
    fix_length(b);
    CHECK(decode_bytes(b) == Error::bad_length);
  }
  SUBCASE("string length past the body") {
    Bytes b = must_encode(Chat{0, "abc"});
    set_u16(b, kHeaderSize + 1, 4);
    CHECK(decode_bytes(b) == Error::bad_length);
  }
  SUBCASE("string over its maximum") {
    Bytes b;
    put_u16(b, static_cast<std::uint16_t>(MessageType::chat));
    put_u16(b, 0);
    b.push_back(0);
    put_u16(b, 201);
    for (int i = 0; i < 201; ++i) b.push_back('a');
    fix_length(b);
    CHECK(decode_bytes(b) == Error::string_too_long);
  }
}

TEST_CASE("truncated buffers are refused at every length") {
  for (const Message& m : test::every_message()) {
    const Bytes full = must_encode(m);
    for (std::size_t n = 0; n < full.size(); ++n) {
      CAPTURE(m.index());
      CAPTURE(n);
      const Bytes cut(full.begin(), full.begin() + static_cast<std::ptrdiff_t>(n));
      CHECK(decode_bytes(cut) == Error::truncated);
      // Also cut, with the header length fixed to match: the body is short.
      if (n >= kHeaderSize) {
        Bytes fixed = cut;
        fix_length(fixed);
        Message back;
        const Error e = decode(fixed, back);
        // A TEST_PAYLOAD filler or an optional sample component can be cut
        // off cleanly, and so can any PLAYER_EQUIP component; anything else must
        // be refused. A VOICE_FRAME's Opus packet is the rest of the body, so
        // a shorter one is still a packet (Opus refuses it when decoding).
        if (e == Error::none) {
          const bool may_shrink = std::holds_alternative<TestPayload>(m) ||
                                  std::holds_alternative<PlayerSample>(m) ||
                                  std::holds_alternative<PlayerEquip>(m) ||
                                  std::holds_alternative<HandoverState>(m) ||
                                  std::holds_alternative<ObjectSpawn>(m) ||
                                  std::holds_alternative<ObjectSample>(m) ||
                                  std::holds_alternative<VoiceFrame>(m) ||
                                  // PLAYER_ID is sealed: a cut of whole PC parts is still a sealed size (its seal
                                  // then does not open, design-perma-ban-0144)
                                  (std::holds_alternative<PlayerId>(m) && (full.size() - n) % kPcPartBytes == 0) ||
                                  // DAMAGE without its optional hit place (protocol 12), and only that
                                  (std::holds_alternative<Damage>(m) && std::get<Damage>(m).hit_at &&
                                   n == full.size() - 12) ||
                                  // BOSS_SCENE without its optional start_in_ms (protocol 28, P-D), and only that
                                  (std::holds_alternative<BossScene>(m) && std::get<BossScene>(m).start_in_ms != 0 &&
                                   n == full.size() - 2);
          CHECK(may_shrink);
        }
      }
    }
  }
}

TEST_CASE("values out of range are refused") {
  CHECK(encode(Message{Welcome{0, 0, 60, {}}}) == std::nullopt);
  CHECK(encode(Message{Welcome{17, 0, 60, {}}}) == std::nullopt);
  CHECK(encode(Message{PlayerJoined{1, ""}}) == std::nullopt);
  CHECK(encode(Message{Chat{17, "x"}}) == std::nullopt);
  CHECK(encode(Message{Chat{0, std::string(201, 'a')}}) == std::nullopt);
  CHECK(encode(Message{Chat{0, std::string(200, 'a')}}) != std::nullopt);
  CHECK(encode(Message{Hello{0, "b", "g", "v", std::string(17, 'n')}}) == std::nullopt);
  // 16 characters of 3 bytes each is still 16 characters.
  std::string stars;
  for (int i = 0; i < 16; ++i) stars += "\xE2\x98\x85";
  CHECK(encode(Message{Hello{0, "b", "g", "v", stars}}) != std::nullopt);

  PlayerSample s;
  s.position = Vec3{0.0f, std::numeric_limits<float>::quiet_NaN(), 0.0f};
  CHECK(encode(Message{s}) == std::nullopt);
  s.position.reset();
  s.velocity = Vec3{std::numeric_limits<float>::infinity(), 0.0f, 0.0f};
  CHECK(encode(Message{s}) == std::nullopt);

  SUBCASE("non-finite float on the wire") {
    PlayerSample ok;
    ok.position = Vec3{0.0f, 0.0f, 0.0f};
    Bytes b = encoded_sample(ok);
    // Last float's top bytes to 0x7F80: +infinity.
    b[b.size() - 2] = 0x80;
    b[b.size() - 1] = 0x7F;
    CHECK(decode_bytes(b) == Error::bad_value);
  }
  SUBCASE("age 2 on the wire") {
    PlayerSample ok;
    ok.age = Age::child;
    Bytes b = encoded_sample(ok);
    b.back() = 2;
    CHECK(decode_bytes(b) == Error::bad_value);
  }
  SUBCASE("player 17 on the wire") {
    Bytes b = must_encode(PlayerLeft{1, LeaveReason::left});
    b[kHeaderSize] = 17;
    CHECK(decode_bytes(b) == Error::bad_value);
  }
  SUBCASE("bad UTF-8 on the wire") {
    Bytes b = must_encode(Chat{0, "ab"});
    b.back() = 0xFF;
    CHECK(decode_bytes(b) == Error::bad_utf8);
    b.back() = 0xC0;  // lead byte with no continuation
    CHECK(decode_bytes(b) == Error::bad_utf8);
  }
  SUBCASE("overlong and surrogate UTF-8") {
    CHECK(encode(Message{Chat{0, "\xC0\xAF"}}) == std::nullopt);
    CHECK(encode(Message{Chat{0, "\xED\xA0\x80"}}) == std::nullopt);
    CHECK(encode(Message{Chat{0, "\xF4\x90\x80\x80"}}) == std::nullopt);
  }
}

TEST_CASE("a WELCOME a client could trip over is refused") {
  // Tick rate 0 would make a client divide by zero.
  CHECK(encode(Message{Welcome{1, 0, 0, {}}}) == std::nullopt);
  // The same player twice, or the new player in the list of those already in.
  CHECK(encode(Message{Welcome{1, 0, 60, {{2, "a"}, {2, "b"}}}}) == std::nullopt);
  CHECK(encode(Message{Welcome{1, 0, 60, {{1, "a"}}}}) == std::nullopt);

  SUBCASE("on the wire") {
    Bytes b = must_encode(Welcome{1, 0, 60, {{2, "a"}, {3, "b"}}});
    // header 4, player 1, time 8, tick 2, count 1, then (number, u16 len, 'a')
    const std::size_t first = kHeaderSize + 1 + 8 + 2 + 1;
    const std::size_t second = first + 1 + 2 + 1;
    Bytes dup = b;
    dup[second] = 2;
    CHECK(decode_bytes(dup) == Error::bad_value);
    Bytes self = b;
    self[first] = 1;
    CHECK(decode_bytes(self) == Error::bad_value);
    Bytes zero_tick = b;
    zero_tick[kHeaderSize + 1 + 8] = 0;
    CHECK(decode_bytes(zero_tick) == Error::bad_value);
  }
}

TEST_CASE("control characters are refused in every string") {
  CHECK(encode(Message{Chat{0, std::string("a\0b", 3)}}) == std::nullopt);
  CHECK(encode(Message{Chat{0, "line\nbreak"}}) == std::nullopt);
  CHECK(encode(Message{Chat{0, "esc\x1B[2J"}}) == std::nullopt);
  CHECK(encode(Message{Chat{0, "del\x7F"}}) == std::nullopt);
  CHECK(encode(Message{Chat{0, "c1 \xC2\x9B"}}) == std::nullopt);  // U+009B
  CHECK(encode(Message{PlayerJoined{1, "Na\tvi"}}) == std::nullopt);
  CHECK(encode(Message{Chat{0, "plain \xC2\xA0 text"}}) != std::nullopt);  // U+00A0

  Bytes b = must_encode(PlayerJoined{1, "Navi"});
  b.back() = 0x00;  // "Nav\0" on the wire
  CHECK(decode_bytes(b) == Error::bad_value);
}

TEST_CASE("a sample needs its time component, once") {
  SUBCASE("missing") {
    Bytes b;
    put_u16(b, static_cast<std::uint16_t>(MessageType::player_sample));
    put_u16(b, 0);
    b.push_back(0);
    fix_length(b);
    CHECK(decode_bytes(b) == Error::missing_component);
  }
  SUBCASE("twice") {
    PlayerSample s;
    Bytes b = encoded_sample(s);
    const Bytes time_component(b.begin() + kHeaderSize + 1, b.end());
    b.insert(b.end(), time_component.begin(), time_component.end());
    fix_length(b);
    CHECK(decode_bytes(b) == Error::duplicate_component);
  }
}

TEST_CASE("every refuse reason has its number on the wire and round trips") {
  const std::pair<RefuseReason, std::uint8_t> reasons[] = {
      {RefuseReason::wrong_protocol_version, 1}, {RefuseReason::wrong_game_build, 2},
      {RefuseReason::server_full, 3},            {RefuseReason::name_taken, 4},
      {RefuseReason::bad_name, 5}};
  for (const auto& [reason, number] : reasons) {
    Bytes b = must_encode(Refused{reason});
    REQUIRE(b.size() == 5);
    CHECK(b.back() == number);
    Message m;
    REQUIRE(decode(b, m) == Error::none);
    CHECK(std::get<Refused>(m).reason == reason);
  }
}

TEST_CASE("unknown reasons and status bits are kept, not refused") {
  Bytes b = must_encode(Refused{RefuseReason::name_taken});
  b.back() = 200;
  Message m;
  REQUIRE(decode(b, m) == Error::none);
  CHECK(static_cast<int>(std::get<Refused>(m).reason) == 200);

  const Bytes s = must_encode(PlayerStatus{1, 0xFF});
  REQUIRE(decode(s, m) == Error::none);
  CHECK(std::get<PlayerStatus>(m).flags == 0xFF);
}

TEST_CASE("a client's name with a long version is cut to HELLO's limit, so the HELLO can always be sent") {
  // (docs/crossplay.md) "coop hookshot " + a long `git describe` (a mirror tag, many commits, a long hash, dirty)
  const std::string long_id =
      "coop hookshot longshot-mirror-v3.0.0-rc.4-1234-gbd02dd49a1b2c3d4e5f6a7b8c9d0e1f2a3b4c5d6-dirty";
  REQUIRE(long_id.size() > kMaxBuildIdChars);
  Hello hello{kProtocolVersion, long_id, "e0f3ccfaf50065ae", "1.1.1", "Link"};
  CHECK(encode(Message{hello}) == std::nullopt);   // (the reason: unclamped, it could never be sent)

  hello.build_id = clamp_build_id(long_id);
  CHECK(hello.build_id.size() == kMaxBuildIdChars);
  CHECK(long_id.rfind(hello.build_id, 0) == 0);   // (its start, unchanged)
  CHECK(encode(Message{hello}) != std::nullopt);

  CHECK(clamp_build_id("coop hookshot 0.11.3") == "coop hookshot 0.11.3");   // (short: as it is)
  CHECK(clamp_build_id("").empty());

  // A launcher's version in other scripts: cut at a character, never inside one, and still sendable
  std::string wide = "coop ";
  for (int i = 0; i < 70; ++i) wide += "\xC3\xA9";   // (é, two bytes each)
  hello.build_id = clamp_build_id(wide);
  CHECK(hello.build_id.size() == 5 + 2 * (kMaxBuildIdChars - 5));
  CHECK(encode(Message{hello}) != std::nullopt);
}

TEST_CASE("the co-op release a build_id names") {
  CHECK(coop_release("coop hookshot v0.11.7") == "v0.11.7");
  CHECK(coop_release("coop hookshot v0.11.7-86-gab12cd34-dirty") == "v0.11.7");
  CHECK(coop_release("coop hookshot 0.11.3") == "v0.11.3");
  CHECK(coop_release("coop fritchii-v5 0.11.3") == "v0.11.3");
  CHECK(coop_release("coop hookshot b614270-dirty (Navi)").empty());
  CHECK(coop_release("coop hookshot longshot-mirror-v3.0.0-rc.5").empty());
  CHECK(coop_release("test 0.0") == "v0.0");
  CHECK(coop_release("recomp 0.1") == "v0.1");
  CHECK(coop_release("coop hookshot unknown").empty());
  CHECK(coop_release("").empty());
  CHECK(coop_release("coop v.1 1. .2 1..2 v12").empty());
  // 0.12.0, the release after 0.11.12: its own name, never taken for 0.11.12 (equal names only play together).
  CHECK(coop_release("coop hookshot v0.12.0") == "v0.12.0");
  CHECK(coop_release("coop hookshot v0.12.0-3-g1234abcd") == "v0.12.0");
  CHECK(coop_release("coop hookshot v0.12.0") != coop_release("coop hookshot v0.11.12"));
}

TEST_CASE("the protocol version check") {
  Hello hello{kProtocolVersion, "recomp 0.1", "e0f3ccfaf50065ae", "1.1.1", "Link"};
  CHECK(check_hello(hello, "e0f3ccfaf50065ae") == std::nullopt);
  // (the co-op release is the server's own check: check_hello does not look at build_id)
  hello.build_id = "coop hookshot v0.0.1";
  CHECK(check_hello(hello, "e0f3ccfaf50065ae") == std::nullopt);
  CHECK(check_hello(hello, "0000000000000000") == RefuseReason::wrong_game_build);

  hello.protocol_version = kProtocolVersion + 1;
  CHECK(check_hello(hello, "e0f3ccfaf50065ae") == RefuseReason::wrong_protocol_version);

  // A HELLO from a newer protocol whose layout this build cannot read still
  // gives up its version, so the server can refuse it with the right reason.
  Bytes future;
  put_u16(future, static_cast<std::uint16_t>(MessageType::hello));
  put_u16(future, 0);
  put_u16(future, 7);
  future.push_back(0xEE);  // something this build cannot read
  fix_length(future);
  CHECK(decode_bytes(future) != Error::none);
  CHECK(hello_protocol_version(future) == std::optional<std::uint16_t>{7});

  CHECK(hello_protocol_version(must_encode(hello)) ==
        std::optional<std::uint16_t>{kProtocolVersion + 1});
  CHECK(hello_protocol_version(must_encode(Ping{1})) == std::nullopt);
  CHECK(hello_protocol_version(Bytes{1, 0, 2, 0, 9}) == std::nullopt);
}

TEST_CASE("encode leaves the buffer alone on an error") {
  Bytes out{9, 9};
  CHECK(encode(Message{Chat{17, "x"}}, out) == Error::bad_value);
  CHECK(out == Bytes{9, 9});

  TestPayload big;
  big.filler.assign(70'000, 0);
  CHECK(encode(Message{big}, out) == Error::too_large);
  CHECK(out == Bytes{9, 9});

  TestPayload biggest;
  biggest.filler.assign(65'535 - 4, 0);
  CHECK(encode(Message{biggest}, out) == Error::none);
  CHECK(out.size() == 2 + kHeaderSize + 65'535);
}

TEST_CASE("every error has a name") {
  for (int e = 0; e <= static_cast<int>(Error::wrong_sender); ++e) {
    CHECK(to_string(static_cast<Error>(e)) != "unknown error");
  }
}

TEST_CASE("channel of a message type") {
  CHECK(channel_of(MessageType::hello) == kChannelSession);
  CHECK(channel_of(MessageType::player_sample) == kChannelPlayerSamples);
  CHECK(channel_of(MessageType::test_payload) == kChannelPlayerSamples);
  for (const Message& m : test::every_message()) {
    CHECK(channel_of(type_of(m)) == channel_of(m));
    CHECK(allowed_on_channel(type_of(m), channel_of(m)));
  }
  CHECK(allowed_on_channel(MessageType::test_payload, kChannelSession));
  CHECK_FALSE(allowed_on_channel(MessageType::chat, kChannelPlayerSamples));
  CHECK_FALSE(allowed_on_channel(MessageType::player_sample, kChannelSession));
  CHECK_FALSE(allowed_on_channel(MessageType::hello, kChannelCount));
  CHECK_FALSE(allowed_on_channel(static_cast<MessageType>(999), kChannelSession));
}

TEST_CASE("who may send what") {
  CHECK(may_send(Sender::client, MessageType::hello));
  CHECK_FALSE(may_send(Sender::server, MessageType::hello));
  for (MessageType t : {MessageType::welcome, MessageType::refused,
                        MessageType::player_joined, MessageType::player_left,
                        MessageType::host}) {
    CHECK(may_send(Sender::server, t));
    CHECK_FALSE(may_send(Sender::client, t));
  }
  for (MessageType t : {MessageType::ping, MessageType::pong, MessageType::player_status,
                        MessageType::chat, MessageType::player_sample,
                        MessageType::test_payload}) {
    CHECK(may_send(Sender::client, t));
    CHECK(may_send(Sender::server, t));
  }
  CHECK_FALSE(may_send(Sender::client, static_cast<MessageType>(999)));
}

TEST_CASE("check_received checks direction, channel and player field") {
  CHECK(check_received(Chat{0, "hi"}, Sender::client, kChannelSession) == Error::none);
  CHECK(check_received(Chat{2, "hi"}, Sender::server, kChannelSession) == Error::none);
  // A client may not claim to be someone; the server always says who.
  CHECK(check_received(Chat{2, "hi"}, Sender::client, kChannelSession) == Error::wrong_sender);
  // (a CHAT with 0 from the server is its own line: fix-public-automod-0144; any other type with 0 is not)
  CHECK(check_received(Chat{0, "hi"}, Sender::server, kChannelSession) == Error::none);
  CHECK(check_received(Whisper{0, 2, "hi"}, Sender::server, kChannelSession) == Error::wrong_sender);
  CHECK(check_received(PlayerStatus{3, 0}, Sender::client, kChannelSession) ==
        Error::wrong_sender);
  CHECK(check_received(test::full_sample(), Sender::client, kChannelPlayerSamples) ==
        Error::wrong_sender);
  // Only the server sends these.
  CHECK(check_received(Welcome{1, 0, 60, {}}, Sender::client, kChannelSession) ==
        Error::wrong_sender);
  CHECK(check_received(Hello{}, Sender::server, kChannelSession) == Error::wrong_sender);
  // Wrong channel.
  CHECK(check_received(Chat{0, "hi"}, Sender::client, kChannelPlayerSamples) ==
        Error::wrong_channel);
  CHECK(check_received(PlayerSample{}, Sender::client, kChannelSession) == Error::wrong_channel);
  CHECK(check_received(TestPayload{}, Sender::client, kChannelSession) == Error::none);
  CHECK(check_received(Ping{}, Sender::server, kChannelSession) == Error::none);
}

TEST_CASE("the server stamps the sender on a relayed message") {
  Message m = Chat{0, "hi"};
  CHECK(sender_of(m) == std::optional<std::uint8_t>{0});
  CHECK(set_sender(m, 3));
  CHECK(std::get<Chat>(m).player_number == 3);
  CHECK(sender_of(m) == std::optional<std::uint8_t>{3});
  CHECK_FALSE(set_sender(m, 0));
  CHECK_FALSE(set_sender(m, 17));
  CHECK(std::get<Chat>(m).player_number == 3);

  Message s = PlayerSample{};
  CHECK(set_sender(s, 4));
  CHECK(std::get<PlayerSample>(s).player_number == 4);
  Message st = PlayerStatus{};
  CHECK(set_sender(st, 1));
  CHECK(std::get<PlayerStatus>(st).player_number == 1);

  Message p = Ping{};
  CHECK_FALSE(set_sender(p, 1));
  CHECK(sender_of(p) == std::nullopt);
}

// ---------------------------------------------------------------- stage 1 steps 3 and 4

TEST_CASE("join partner and flag messages have their numbers, channels and senders") {
  CHECK(static_cast<int>(MessageType::join_partner) == 12);
  CHECK(static_cast<int>(MessageType::flag_set) == 13);
  CHECK(static_cast<int>(MessageType::flag_state) == 14);
  CHECK(static_cast<int>(MessageType::flag_snapshot) == 15);
  CHECK(channel_of(MessageType::join_partner) == kChannelSession);
  for (MessageType t : {MessageType::flag_set, MessageType::flag_state,
                        MessageType::flag_snapshot}) {
    CHECK(channel_of(t) == kChannelProgress);
    CHECK(allowed_on_channel(t, kChannelProgress));
    CHECK_FALSE(allowed_on_channel(t, kChannelSession));
    CHECK(may_send(Sender::client, t));
    CHECK(may_send(Sender::server, t));
  }
  CHECK_FALSE(allowed_on_channel(MessageType::join_partner, kChannelProgress));
  CHECK(may_send(Sender::client, MessageType::join_partner));
  CHECK(may_send(Sender::server, MessageType::join_partner));
}

TEST_CASE("join partner layout on the wire") {
  const Bytes ask = must_encode(test::join_messages()[0]);
  // player 0, other 2, request id 7, kind 0, nothing more.
  CHECK(ask == Bytes{12, 0, 5, 0, 0, 2, 7, 0, 0});
  const Bytes no = must_encode(test::join_messages()[2]);
  CHECK(no == Bytes{12, 0, 6, 0, 0, 3, 8, 0, 2, 3});
  const Bytes yes = must_encode(test::join_messages()[1]);
  // header, 5 fixed bytes, scene (2 + 6), 7 floats.
  CHECK(yes.size() == kHeaderSize + 5 + 8 + 28);
}

TEST_CASE("bad join partner messages are refused") {
  auto refused = [](const JoinPartner& j) { return encode(Message{j}) == std::nullopt; };
  JoinPartner j = test::join_messages()[0];
  j.other_player = 0;
  CHECK(refused(j));
  j.other_player = 17;
  CHECK(refused(j));
  j = test::join_messages()[0];
  j.player_number = 2;  // relayed: asks to join itself
  CHECK(refused(j));
  j = test::join_messages()[0];
  j.target = JoinTarget{"spot00", {}, {}};  // only an accept carries a place
  CHECK(refused(j));
  j = test::join_messages()[1];
  j.target.reset();
  CHECK(refused(j));
  j = test::join_messages()[1];
  j.target->scene = "";
  CHECK(refused(j));
  j = test::join_messages()[1];
  j.target->position[1] = std::numeric_limits<float>::infinity();
  CHECK(refused(j));
  j = test::join_messages()[1];
  j.target->rotation[3] = std::numeric_limits<float>::quiet_NaN();
  CHECK(refused(j));
  j = test::join_messages()[0];
  j.kind = static_cast<JoinKind>(3);
  CHECK(refused(j));

  // The same on decode, from hand-made bytes.
  Bytes b = must_encode(test::join_messages()[0]);
  b[kHeaderSize + 4] = 3;  // unknown kind: the rest cannot be read
  CHECK(decode_bytes(b) == Error::bad_value);
  b = must_encode(test::join_messages()[0]);
  b[kHeaderSize + 1] = 0;
  CHECK(decode_bytes(b) == Error::bad_value);
  b = must_encode(test::join_messages()[0]);
  b[kHeaderSize] = 2;  // from player 2, naming player 2
  CHECK(decode_bytes(b) == Error::bad_value);
  b = must_encode(test::join_messages()[0]);
  b.push_back(0);  // a request has nothing after its kind
  fix_length(b);
  CHECK(decode_bytes(b) == Error::trailing_bytes);
  b = must_encode(test::join_messages()[1]);
  set_u16(b, kHeaderSize + 5, 0);  // an empty scene
  b.erase(b.begin() + kHeaderSize + 7, b.begin() + kHeaderSize + 13);
  fix_length(b);
  CHECK(decode_bytes(b) == Error::bad_value);
}

TEST_CASE("an unknown join refuse reason is kept") {
  JoinPartner j = test::join_messages()[2];
  j.reason = static_cast<JoinRefuseReason>(200);
  const Bytes b = must_encode(j);
  Message back;
  REQUIRE(decode(b, back) == Error::none);
  CHECK(static_cast<int>(std::get<JoinPartner>(back).reason) == 200);
}

TEST_CASE("join partner is relayed with the asker stamped in") {
  Message m = test::join_messages()[0];  // player 0 asks to join player 2
  CHECK(check_received(m, Sender::client, kChannelSession) == Error::none);
  CHECK(check_received(m, Sender::server, kChannelSession) == Error::wrong_sender);
  CHECK_FALSE(set_sender(m, 2));  // player 2 asking to join itself
  CHECK(std::get<JoinPartner>(m).player_number == 0);
  CHECK(set_sender(m, 1));
  CHECK(check_received(m, Sender::server, kChannelSession) == Error::none);
  const Bytes b = must_encode(m);
  Message back;
  REQUIRE(decode(b, back) == Error::none);
  CHECK(std::get<JoinPartner>(back).player_number == 1);
  CHECK(std::get<JoinPartner>(back).other_player == 2);
}

TEST_CASE("flag entry layout on the wire") {
  const Bytes b = must_encode(FlagSet{0, {{0x04030201u, 0x0605, FlagKind::int32, 0x0A090807u}}});
  CHECK(b == Bytes{13, 0, 15, 0, 0, 1, 0, 0, 1, 2, 3, 4, 5, 6, 1, 7, 8, 9, 10});
  const Bytes s = must_encode(FlagSnapshot{1, 2, {}});
  CHECK(s == Bytes{15, 0, 6, 0, 1, 0, 2, 0, 0, 0});
  // A 64-bit key: key kind 1, u64 key, u32 table, then kind and value.
  const Bytes k = must_encode(FlagState{
      0, {{FlagKey::key64_flag(0x0807060504030201ull, 0x0C0B0A09u), FlagKind::boolean, 1}}});
  CHECK(k == Bytes{14, 0, 21, 0, 0, 1, 0, 1, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 0,
                   1, 0, 0, 0});
  CHECK(k.size() == kHeaderSize + 3 + kFlagEntryKey64Size);
}

TEST_CASE("64-bit-key flags") {
  auto refused = [](const Message& m) { return encode(m) == std::nullopt; };
  const FlagKey chest = FlagKey::key64_flag(0x2fa4c1d09b7e6a35ull);
  CHECK(chest.kind == FlagKeyKind::key64);
  CHECK(chest.hash == 0);
  CHECK(chest.index == 0);
  CHECK(chest.table == 0);
  CHECK(valid_flag({chest, FlagKind::boolean, 1}));
  CHECK(valid_flag({0x1234u, 0, FlagKind::int32, 5}));

  // Always a bool, 0 or 1.
  CHECK(refused(FlagSet{0, {{chest, FlagKind::boolean, 2}}}));
  CHECK(refused(FlagSet{0, {{chest, FlagKind::int32, 1}}}));
  CHECK(refused(FlagSet{0, {{chest, FlagKind::uint32, 1}}}));
  CHECK(refused(FlagSet{0, {{chest, FlagKind::float32, 0}}}));
  // The fields of the other kind stay 0, so one flag has one key.
  FlagKey stray = chest;
  stray.hash = 1;
  CHECK(refused(FlagSet{0, {{stray, FlagKind::boolean, 1}}}));
  stray = chest;
  stray.index = 1;
  CHECK(refused(FlagSet{0, {{stray, FlagKind::boolean, 1}}}));
  FlagKey named{0x10u, 0};
  named.key = 5;
  CHECK(refused(FlagSet{0, {{named, FlagKind::boolean, 1}}}));
  named = FlagKey{0x10u, 0};
  named.table = 5;
  CHECK(refused(FlagSet{0, {{named, FlagKind::boolean, 1}}}));
  FlagKey unknown = chest;
  unknown.kind = static_cast<FlagKeyKind>(2);
  CHECK(refused(FlagSet{0, {{unknown, FlagKind::boolean, 1}}}));

  // The same key twice is refused; the same key in another table, or a
  // named flag with the same number, is another flag.
  CHECK(refused(FlagState{0, {{chest, FlagKind::boolean, 1}, {chest, FlagKind::boolean, 0}}}));
  CHECK(split_snapshot(std::vector<FlagEntry>{{chest, FlagKind::boolean, 1},
                                              {chest, FlagKind::boolean, 0}}) == std::nullopt);
  CHECK_FALSE(refused(FlagState{0, {{chest, FlagKind::boolean, 1},
                                    {FlagKey::key64_flag(chest.key, 7), FlagKind::boolean, 1},
                                    {FlagKey::key64_flag(1), FlagKind::boolean, 0},
                                    {1u, 0, FlagKind::boolean, 0}}}));

  // Named and 64-bit keys mixed in one list survive a round trip.
  const FlagSnapshot mixed{0, 1, {{0x99u, 3, FlagKind::int32, 7}, {chest, FlagKind::boolean, 1}}};
  Message back;
  REQUIRE(decode(must_encode(mixed), back) == Error::none);
  CHECK(std::get<FlagSnapshot>(back) == mixed);

  SUBCASE("on decode") {
    Bytes b = must_encode(FlagSet{0, {{chest, FlagKind::boolean, 1}}});
    const std::size_t entry = kHeaderSize + 1 + 2;
    b[entry] = 2;  // an unknown key kind: the rest cannot be read
    CHECK(decode_bytes(b) == Error::bad_value);
    b[entry] = 1;
    b[entry + 13] = 1;  // kind int32
    CHECK(decode_bytes(b) == Error::bad_value);
    b[entry + 13] = 0;
    b[entry + 14] = 2;  // a boolean of 2
    CHECK(decode_bytes(b) == Error::bad_value);
    b[entry + 14] = 1;
    CHECK(decode_bytes(b) == Error::none);
    // A key64 entry cut short: the count says one, the bytes hold less.
    Bytes cut = b;
    cut.resize(cut.size() - 3);
    fix_length(cut);
    CHECK(decode_bytes(cut) == Error::truncated);
    // A named entry read as a key64 one runs past the body.
    Bytes named_as64 = must_encode(FlagSet{0, {{1u, 0, FlagKind::boolean, 1}}});
    named_as64[entry] = 1;
    CHECK(decode_bytes(named_as64) == Error::truncated);
  }
}

TEST_CASE("count deltas: FLAG_SET only, named keys only") {
  auto refused = [](const Message& m) { return encode(m) == std::nullopt; };
  const FlagEntry minus_one{0x90237092u, 0, FlagKind::count_delta, 0xFFFFFFFFu};
  CHECK(static_cast<int>(FlagKind::count_delta) == 4);
  CHECK(valid_flag(minus_one));
  CHECK_FALSE(valid_flag({FlagKey::key64_flag(5), FlagKind::count_delta, 1}));

  // Layout: kind 4, then the change as s32.
  const Bytes b = must_encode(FlagSet{0, {minus_one}});
  CHECK(b == Bytes{13, 0, 15, 0, 0, 1, 0, 0, 0x92, 0x70, 0x23, 0x90, 0, 0, 4, 0xFF, 0xFF,
                   0xFF, 0xFF});
  Message back;
  REQUIRE(decode(b, back) == Error::none);
  CHECK(std::get<FlagSet>(back) == FlagSet{0, {minus_one}});

  // An answer or a snapshot carries totals, never a change.
  CHECK(refused(FlagState{0, {minus_one}}));
  CHECK(refused(FlagSnapshot{0, 1, {minus_one}}));
  CHECK(refused(FlagSet{0, {{FlagKey::key64_flag(5), FlagKind::count_delta, 1}}}));
  // A delta and a total of the same key in one list is still the key twice.
  CHECK(refused(FlagSet{0, {minus_one, {0x90237092u, 0, FlagKind::int32, 2}}}));

  SUBCASE("on decode") {
    Bytes s = must_encode(FlagState{0, {{0x90237092u, 0, FlagKind::int32, 2}}});
    const std::size_t kind = kHeaderSize + 1 + 2 + 7;
    REQUIRE(s[kind] == 1);
    s[kind] = 4;
    CHECK(decode_bytes(s) == Error::bad_value);
    Bytes p = must_encode(FlagSnapshot{0, 1, {{0x90237092u, 0, FlagKind::int32, 2}}});
    p[kHeaderSize + 4 + 2 + 7] = 4;
    CHECK(decode_bytes(p) == Error::bad_value);
    s[0] = 13;  // the same bytes as FLAG_SET are fine
    CHECK(decode_bytes(s) == Error::none);
  }
}

TEST_CASE("bad flag messages are refused") {
  auto refused = [](const Message& m) { return encode(m) == std::nullopt; };
  CHECK(refused(FlagSet{0, {}}));  // a change of nothing
  CHECK(refused(FlagState{0, {}}));
  CHECK(refused(FlagSet{17, {test::flag_entries()[0]}}));
  CHECK(refused(FlagSet{0, {{1, 0, FlagKind::boolean, 2}}}));
  CHECK(refused(FlagSet{0, {{1, 0, static_cast<FlagKind>(5), 0}}}));
  CHECK(refused(FlagSet{0, {{1, 0, FlagKind::float32, 0x7F800000u}}}));  // infinity
  CHECK(refused(FlagSet{0, {{1, 0, FlagKind::float32, 0x7FC00000u}}}));  // NaN
  CHECK(refused(FlagState{0, {{1, 2, FlagKind::int32, 5}, {1, 2, FlagKind::int32, 6}}}));
  CHECK_FALSE(refused(FlagState{0, {{1, 2, FlagKind::int32, 5}, {1, 3, FlagKind::int32, 6}}}));
  CHECK(refused(FlagSnapshot{0, 0, {}}));
  CHECK(refused(FlagSnapshot{3, 3, {}}));

  SUBCASE("on decode") {
    Bytes b = must_encode(FlagSet{0, {{1, 0, FlagKind::boolean, 1}}});
    b[kHeaderSize + 1 + 2 + 7] = 5;  // kind (4 is a count delta)
    CHECK(decode_bytes(b) == Error::bad_value);
    b[kHeaderSize + 1 + 2 + 7] = 0;
    b[kHeaderSize + 1 + 2 + 8] = 2;  // a boolean of 2
    CHECK(decode_bytes(b) == Error::bad_value);
    b = must_encode(FlagSet{0, {{1, 0, FlagKind::boolean, 1}}});
    set_u16(b, kHeaderSize + 1, 0);  // count 0, an entry left over
    CHECK(decode_bytes(b) == Error::bad_value);
    set_u16(b, kHeaderSize + 1, 2);  // count past the body
    CHECK(decode_bytes(b) == Error::truncated);
    b = must_encode(FlagSet{0, {{1, 0, FlagKind::boolean, 1}}});
    b.push_back(0);  // part of an entry more than the count says
    fix_length(b);
    CHECK(decode_bytes(b) == Error::trailing_bytes);
    // The same flag twice.
    b = must_encode(FlagSet{0, {{1, 0, FlagKind::boolean, 1}, {2, 0, FlagKind::boolean, 1}}});
    b[kHeaderSize + 1 + 2 + kFlagEntrySize + 1] = 1;  // the second hash, past its key kind
    CHECK(decode_bytes(b) == Error::bad_value);
    // A part number past the part count, and a part count of 0.
    b = must_encode(FlagSnapshot{1, 2, {}});
    b[kHeaderSize] = 2;
    CHECK(decode_bytes(b) == Error::bad_value);
    b[kHeaderSize] = 0;
    b[kHeaderSize + 2] = 0;
    CHECK(decode_bytes(b) == Error::bad_value);
  }
}

namespace {
std::vector<FlagEntry> many_flags(std::size_t n) {
  std::vector<FlagEntry> flags(n);
  for (std::size_t i = 0; i < n; ++i) {
    flags[i] = {static_cast<std::uint32_t>(i * 2654435761u), static_cast<std::uint16_t>(i),
                FlagKind::int32, static_cast<std::uint32_t>(i)};
  }
  return flags;
}
}  // namespace

TEST_CASE("a flag message holds at most kMaxFlagEntries") {
  const auto full = many_flags(kMaxFlagEntries);
  const Bytes b = must_encode(FlagSnapshot{0, 1, full});
  CHECK(b.size() == kHeaderSize + 6 + kMaxFlagEntries * kFlagEntrySize);
  Message back;
  REQUIRE(decode(b, back) == Error::none);
  CHECK(std::get<FlagSnapshot>(back).flags == full);

  const auto over = many_flags(kMaxFlagEntries + 1);
  Bytes out;
  CHECK(encode(FlagSnapshot{0, 1, over}, out) == Error::too_large);
  CHECK(encode(FlagState{0, over}, out) == Error::too_large);
  CHECK(encode(FlagSet{0, over}, out) == Error::too_large);
  CHECK(out.empty());

  // A full message of 64-bit keys still fits the u16 body length.
  std::vector<FlagEntry> keys(kMaxFlagEntries);
  for (std::size_t i = 0; i < keys.size(); ++i) {
    keys[i] = {FlagKey::key64_flag(0xffff'0000'0000'0000ull + i), FlagKind::boolean, 1};
  }
  const Bytes k = must_encode(FlagSnapshot{0, 1, keys});
  CHECK(k.size() == kHeaderSize + 6 + kMaxFlagEntries * kFlagEntryKey64Size);
  CHECK(k.size() - kHeaderSize <= 0xffffu);
  REQUIRE(decode(k, back) == Error::none);
  CHECK(std::get<FlagSnapshot>(back).flags == keys);

  // A hand-made oversize snapshot: one entry past the limit, all there.
  Bytes big;
  put_u16(big, static_cast<std::uint16_t>(MessageType::flag_snapshot));
  put_u16(big, 0);
  put_u16(big, 0);
  put_u16(big, 1);
  put_u16(big, static_cast<std::uint16_t>(kMaxFlagEntries + 1));
  big.resize(big.size() + (kMaxFlagEntries + 1) * kFlagEntrySize, 0);
  fix_length(big);
  CHECK(decode_bytes(big) == Error::bad_value);
}

TEST_CASE("a large flag table is split into snapshot parts") {
  const auto table = many_flags(kMaxFlagEntries * 2 + 5);
  const auto parts = split_snapshot(table);
  REQUIRE(parts.has_value());
  REQUIRE(parts->size() == 3);
  std::vector<FlagEntry> joined;
  for (std::size_t i = 0; i < parts->size(); ++i) {
    const FlagSnapshot& p = (*parts)[i];
    CHECK(p.part == i);
    CHECK(p.part_count == 3);
    const Bytes b = must_encode(p);
    Message back;
    REQUIRE(decode(b, back) == Error::none);
    CHECK(std::get<FlagSnapshot>(back) == p);
    joined.insert(joined.end(), p.flags.begin(), p.flags.end());
  }
  CHECK(joined == table);
  CHECK((*parts)[2].flags.size() == 5);

  const auto empty = split_snapshot({});
  REQUIRE(empty.has_value());
  REQUIRE(empty->size() == 1);
  CHECK((*empty)[0] == FlagSnapshot{0, 1, {}});

  auto twice = many_flags(10);
  twice.push_back(twice[3]);
  CHECK_FALSE(split_snapshot(twice).has_value());
}

TEST_CASE("flag hash is Murmur3 x86 32-bit with seed 0") {
  CHECK(flag_hash("") == 0u);
  CHECK(flag_hash("hello") == 0x248bfa47u);
  CHECK(flag_hash("The quick brown fox jumps over the lazy dog") == 0x2e4ff723u);
}

TEST_CASE("flag set and state carry the relaying player") {
  Message m = FlagSet{0, test::flag_entries()};
  CHECK(check_received(m, Sender::client, kChannelProgress) == Error::none);
  CHECK(check_received(m, Sender::client, kChannelSession) == Error::wrong_channel);
  CHECK(set_sender(m, 4));
  CHECK(check_received(m, Sender::server, kChannelProgress) == Error::none);
  Message st = FlagState{0, test::flag_entries()};
  CHECK(set_sender(st, 1));
  CHECK(sender_of(st) == std::optional<std::uint8_t>{1});
  Message snap = FlagSnapshot{0, 1, {}};
  CHECK(sender_of(snap) == std::nullopt);
  CHECK_FALSE(set_sender(snap, 1));
  CHECK(check_received(snap, Sender::server, kChannelProgress) == Error::none);
}

namespace {
// A reader of protocol version 0 as it was before types 12 to 15: it knows
// types 1 to 11 only, and reads the header of anything else to skip it.
Error stage0_decode(const Bytes& b, Message& out) {
  if (b.size() < kHeaderSize) return Error::truncated;
  const auto type = static_cast<std::uint16_t>(b[0] | (b[1] << 8));
  if (type < 1 || type > static_cast<std::uint16_t>(MessageType::test_payload)) {
    const auto length = static_cast<std::size_t>(b[2] | (b[3] << 8));
    if (length != b.size() - kHeaderSize) return Error::truncated;
    return Error::unknown_type;
  }
  return decode(b, out);
}
}  // namespace

TEST_CASE("a reader without the new types skips them") {
  std::vector<Message> fresh;
  for (const JoinPartner& j : test::join_messages()) fresh.push_back(j);
  fresh.push_back(FlagSet{0, test::flag_entries()});
  fresh.push_back(FlagState{2, test::flag_entries()});
  fresh.push_back(FlagSnapshot{0, 1, many_flags(kMaxFlagEntries)});
  for (const Message& m : fresh) {
    const Bytes b = must_encode(m);
    // Numbered after every stage 0 type, so an old dispatch never claims it,
    // and its header length says exactly where it ends.
    const auto type = static_cast<std::uint16_t>(b[0] | (b[1] << 8));
    CHECK(type > static_cast<std::uint16_t>(MessageType::test_payload));
    Message old;
    CHECK(stage0_decode(b, old) == Error::unknown_type);
  }
  // A stage 0 message still reads the same.
  Message back;
  CHECK(stage0_decode(must_encode(Chat{0, "hi"}), back) == Error::none);
  // And this build in turn skips a type newer than itself.
  Bytes future;
  put_u16(future, 39);
  put_u16(future, 0);
  CHECK(decode_bytes(future) == Error::unknown_type);
}

TEST_CASE("host names the hosting player, from the server on the progress channel") {
  CHECK(static_cast<int>(MessageType::host) == 16);
  CHECK(channel_of(MessageType::host) == kChannelProgress);
  CHECK_FALSE(allowed_on_channel(MessageType::host, kChannelSession));
  CHECK(may_send(Sender::server, MessageType::host));
  CHECK_FALSE(may_send(Sender::client, MessageType::host));
  const Bytes b = must_encode(Host{3});
  CHECK(b == Bytes{16, 0, 1, 0, 3});
  Message back;
  REQUIRE(decode(b, back) == Error::none);
  CHECK(std::get<Host>(back) == Host{3});
  CHECK(check_received(back, Sender::server, kChannelProgress) == Error::none);
  CHECK(check_received(back, Sender::client, kChannelProgress) == Error::wrong_sender);
  CHECK(sender_of(back) == std::nullopt);
  Bytes out;
  CHECK(encode(Host{0}, out) == Error::bad_value);
  CHECK(encode(Host{17}, out) == Error::bad_value);
  CHECK(decode_bytes(Bytes{16, 0, 1, 0, 0}) == Error::bad_value);
  CHECK(decode_bytes(Bytes{16, 0, 2, 0, 1, 0}) == Error::trailing_bytes);
  // A stage 0 reader skips it like the other new types.
  Message old;
  CHECK(stage0_decode(b, old) == Error::unknown_type);
}

TEST_CASE("player equip: number, channel, senders and layout") {
  CHECK(static_cast<int>(MessageType::player_equip) == 17);
  CHECK(channel_of(MessageType::player_equip) == kChannelSession);
  CHECK_FALSE(allowed_on_channel(MessageType::player_equip, kChannelPlayerSamples));
  CHECK(may_send(Sender::client, MessageType::player_equip));
  CHECK(may_send(Sender::server, MessageType::player_equip));

  PlayerEquip m;
  m.equipment.weapon = "Ab";
  m.equipment.armor = "";
  m.equipment.drawn = 0x81;
  const Bytes b = must_encode(m);
  // type 17, length; player 0; weapon (1) "Ab"; armor (3) ""; drawn (9) 0x81.
  CHECK(b == Bytes{17, 0, 20, 0, 0,
                   1, 0, 4, 0, 2, 0, 'A', 'b',
                   3, 0, 2, 0, 0, 0,
                   9, 0, 1, 0, 0x81});
  Message back;
  REQUIRE(decode(b, back) == Error::none);
  CHECK(std::get<PlayerEquip>(back) == m);
  CHECK(check_received(back, Sender::client, kChannelSession) == Error::none);
  CHECK(check_received(back, Sender::server, kChannelSession) == Error::wrong_sender);
  CHECK(check_received(back, Sender::client, kChannelProgress) == Error::wrong_channel);
  REQUIRE(set_sender(back, 2));
  CHECK(sender_of(back) == 2);
  CHECK(check_received(back, Sender::server, kChannelSession) == Error::none);

  const PlayerEquip full = test::equip_message();
  REQUIRE(decode(must_encode(full), back) == Error::none);
  CHECK(std::get<PlayerEquip>(back) == full);
  // Nothing known is also a message: the player field alone.
  CHECK(must_encode(PlayerEquip{}) == Bytes{17, 0, 1, 0, 0});
}

TEST_CASE("player equip: unknown components are skipped, bad ones refused") {
  Message back;
  // An unknown component 200 between two known ones.
  CHECK(decode(Bytes{17, 0, 18, 0, 0, 2, 0, 3, 0, 1, 0, 'x', 200, 0, 1, 0, 7, 9, 0, 1, 0, 2},
               back) == Error::none);
  CHECK(std::get<PlayerEquip>(back).equipment.shield == "x");
  CHECK(std::get<PlayerEquip>(back).equipment.drawn == 2);
  // The held item (10).
  CHECK(decode(Bytes{17, 0, 8, 0, 0, 10, 0, 3, 0, 1, 0, 's'}, back) == Error::none);
  CHECK(std::get<PlayerEquip>(back).equipment.held == "s");
  // The other hand slots (11 to 15), each a string like the held item.
  CHECK(decode(Bytes{17, 0, 35, 0, 0, 11, 0, 3, 0, 1, 0, 'a', 12, 0, 3, 0, 1, 0, 'b',
                     13, 0, 3, 0, 1, 0, 'c', 14, 0, 3, 0, 1, 0, 'd', 15, 0, 2, 0, 0, 0},
               back) == Error::none);
  CHECK(std::get<PlayerEquip>(back).equipment.weapon_slot == "a");
  CHECK(std::get<PlayerEquip>(back).equipment.sub_weapon == "b");
  CHECK(std::get<PlayerEquip>(back).equipment.third_weapon == "c");
  CHECK(std::get<PlayerEquip>(back).equipment.tool == "d");
  CHECK(std::get<PlayerEquip>(back).equipment.sub_tool == "");
  CHECK_FALSE(std::get<PlayerEquip>(back).equipment.held);
  CHECK_FALSE(std::get<PlayerEquip>(back).equipment.weapon);
  // The colour (16): red, green, blue.
  CHECK(decode(Bytes{17, 0, 8, 0, 0, 16, 0, 3, 0, 0xFF, 0x80, 0x01}, back) == Error::none);
  CHECK(std::get<PlayerEquip>(back).equipment.color == 0xFF8001u);
  CHECK_FALSE(std::get<PlayerEquip>(back).equipment.drawn);
  // Lit (17, issue 248): one byte of slot bits, like drawn.
  CHECK(decode(Bytes{17, 0, 6, 0, 0, 17, 0, 1, 0, 0x01}, back) == Error::none);
  CHECK(std::get<PlayerEquip>(back).equipment.lit == 1);
  CHECK_FALSE(std::get<PlayerEquip>(back).equipment.drawn);
  CHECK(decode_bytes(Bytes{17, 0, 7, 0, 0, 17, 0, 2, 0, 1, 1}) == Error::bad_length);
  CHECK(decode_bytes(Bytes{17, 0, 11, 0, 0, 17, 0, 1, 0, 1, 17, 0, 1, 0, 1}) ==
        Error::duplicate_component);
  PlayerEquip lit;
  lit.equipment.drawn = 1;
  lit.equipment.lit = 1;
  CHECK(must_encode(lit) == Bytes{17, 0, 11, 0, 0, 9, 0, 1, 0, 1, 17, 0, 1, 0, 1});
  REQUIRE(decode(must_encode(lit), back) == Error::none);
  CHECK(std::get<PlayerEquip>(back) == lit);
  // Item (18, design-carry-slot P3a): an s32, -1 none.
  CHECK(decode(Bytes{17, 0, 9, 0, 0, 18, 0, 4, 0, 0xFF, 0xFF, 0xFF, 0xFF}, back) == Error::none);
  CHECK(std::get<PlayerEquip>(back).equipment.item == -1);
  CHECK_FALSE(std::get<PlayerEquip>(back).equipment.lit);
  CHECK(decode_bytes(Bytes{17, 0, 8, 0, 0, 18, 0, 3, 0, 1, 2, 3}) == Error::bad_length);
  CHECK(decode_bytes(Bytes{17, 0, 17, 0, 0, 18, 0, 4, 0, 1, 0, 0, 0, 18, 0, 4, 0, 1, 0, 0, 0}) ==
        Error::duplicate_component);
  PlayerEquip item;
  item.equipment.held = "Weapon_Range_Bow";
  item.equipment.item = 0x2e;
  REQUIRE(decode(must_encode(item), back) == Error::none);
  CHECK(std::get<PlayerEquip>(back) == item);
  // Look (19, design-trial-weapon-looks-0144 P3 + noelem): a u32, 4 bits per slot (slot 0 frost, slot 2 storm +
  // Edge + Powder, slot 7 Edge here).
  CHECK(decode(Bytes{17, 0, 9, 0, 0, 19, 0, 4, 0, 0x01, 0x0f, 0x00, 0x40}, back) == Error::none);
  CHECK(std::get<PlayerEquip>(back).equipment.look == 0x40000f01u);
  CHECK_FALSE(std::get<PlayerEquip>(back).equipment.lit);
  CHECK(decode_bytes(Bytes{17, 0, 6, 0, 0, 19, 0, 1, 0, 1}) == Error::bad_length);
  CHECK(decode_bytes(Bytes{17, 0, 7, 0, 0, 19, 0, 2, 0, 1, 0}) == Error::bad_length);
  CHECK(decode_bytes(Bytes{17, 0, 17, 0, 0, 19, 0, 4, 0, 1, 0, 0, 0, 19, 0, 4, 0, 1, 0, 0, 0}) ==
        Error::duplicate_component);
  PlayerEquip look;
  look.equipment.drawn = 1;
  look.equipment.look = 0x0002;  // slot 0: flame
  CHECK(must_encode(look) == Bytes{17, 0, 14, 0, 0, 9, 0, 1, 0, 1, 19, 0, 4, 0, 2, 0, 0, 0});
  REQUIRE(decode(must_encode(look), back) == Error::none);
  CHECK(std::get<PlayerEquip>(back) == look);
  // An older sender (no 19): no look, so a receiver starts none.
  REQUIRE(decode(must_encode(lit), back) == Error::none);
  CHECK_FALSE(std::get<PlayerEquip>(back).equipment.look);
  // Aura (20, design-trial-upgrade-aura-0144 P2): a u16 of upgrade-look kinds, length 2 only.
  CHECK(decode(Bytes{17, 0, 7, 0, 0, 20, 0, 2, 0, 0x03, 0x01}, back) == Error::none);
  CHECK(std::get<PlayerEquip>(back).equipment.aura == 0x0103);
  CHECK_FALSE(std::get<PlayerEquip>(back).equipment.item);
  CHECK(decode_bytes(Bytes{17, 0, 6, 0, 0, 20, 0, 1, 0, 3}) == Error::bad_length);
  CHECK(decode_bytes(Bytes{17, 0, 8, 0, 0, 20, 0, 3, 0, 3, 0, 0}) == Error::bad_length);
  CHECK(decode_bytes(Bytes{17, 0, 13, 0, 0, 20, 0, 2, 0, 1, 0, 20, 0, 2, 0, 1, 0}) == Error::duplicate_component);
  PlayerEquip aura;
  aura.equipment.lit = 0;
  aura.equipment.aura = 0x83;
  CHECK(must_encode(aura) == Bytes{17, 0, 12, 0, 0, 17, 0, 1, 0, 0, 20, 0, 2, 0, 0x83, 0});
  REQUIRE(decode(must_encode(aura), back) == Error::none);
  CHECK(std::get<PlayerEquip>(back) == aura);
  aura.equipment.aura = 0;  // (sent as 0 once the looks go: never left out by a new sender)
  REQUIRE(decode(must_encode(aura), back) == Error::none);
  CHECK(std::get<PlayerEquip>(back).equipment.aura == 0);
  // An older sender leaves it out: unset (read as none).
  REQUIRE(decode(must_encode(item), back) == Error::none);
  CHECK_FALSE(std::get<PlayerEquip>(back).equipment.aura);
  // A reader that does not know a component skips it by its length (as an older build skips 18).
  CHECK(decode(Bytes{17, 0, 14, 0, 0, 30, 0, 4, 0, 1, 2, 3, 4, 17, 0, 1, 0, 0x01}, back) == Error::none);
  CHECK(std::get<PlayerEquip>(back).equipment.lit == 1);
  CHECK_FALSE(std::get<PlayerEquip>(back).equipment.item);
  // The same component twice.
  CHECK(decode_bytes(Bytes{17, 0, 11, 0, 0, 9, 0, 1, 0, 1, 9, 0, 1, 0, 1}) ==
        Error::duplicate_component);
  CHECK(decode_bytes(Bytes{17, 0, 15, 0, 0, 16, 0, 3, 0, 1, 2, 3, 16, 0, 3, 0, 1, 2, 3}) ==
        Error::duplicate_component);
  // A colour of two or four bytes.
  CHECK(decode_bytes(Bytes{17, 0, 7, 0, 0, 16, 0, 2, 0, 1, 2}) == Error::bad_length);
  CHECK(decode_bytes(Bytes{17, 0, 9, 0, 0, 16, 0, 4, 0, 1, 2, 3, 4}) == Error::bad_length);
  // Drawn of two bytes, and a name whose string runs past its component.
  CHECK(decode_bytes(Bytes{17, 0, 7, 0, 0, 9, 0, 2, 0, 1, 1}) == Error::bad_length);
  CHECK(decode_bytes(Bytes{17, 0, 8, 0, 0, 1, 0, 3, 0, 5, 0, 'a'}) == Error::bad_length);
  // A component longer than the body.
  CHECK(decode_bytes(Bytes{17, 0, 6, 0, 0, 1, 0, 9, 0, 0}) == Error::bad_length);
  // Player 5, a control character, a name over 64 characters.
  CHECK(decode_bytes(Bytes{17, 0, 1, 0, 17}) == Error::bad_value);
  CHECK(decode_bytes(Bytes{17, 0, 8, 0, 0, 1, 0, 3, 0, 1, 0, 0x01}) == Error::bad_value);
  Bytes out;
  PlayerEquip big;
  big.equipment.ocarina = std::string(kMaxEquipNameChars + 1, 'o');
  CHECK(encode(big, out) == Error::string_too_long);
  big.equipment.ocarina = std::string(kMaxEquipNameChars, 'o');
  CHECK(encode(big, out) == Error::none);
  CHECK(encode(PlayerEquip{17, {}}, out) == Error::bad_value);
  PlayerEquip colored;
  colored.equipment.color = 0x1000000u;  // more than 24 bits
  CHECK(encode(colored, out) == Error::bad_value);
  colored.equipment.color = 0x0000FFu;
  CHECK(must_encode(colored) == Bytes{17, 0, 8, 0, 0, 16, 0, 3, 0, 0, 0, 0xFF});
  // A stage 0 reader skips it like the other new types.
  Message old;
  CHECK(stage0_decode(must_encode(test::equip_message()), old) == Error::unknown_type);
}

TEST_CASE("merge_equipment keeps what a message leaves out") {
  Equipment before;
  before.weapon = "Weapon_Sword_Kokiri";
  before.shield = "Weapon_Shield_Deku";
  before.drawn = 1;
  Equipment now;
  now.shield = "";  // took the shield off
  now.drawn = 0;
  const Equipment e = merge_equipment(before, now);
  CHECK(e.weapon == "Weapon_Sword_Kokiri");
  CHECK(e.shield == "");
  CHECK(e.drawn == 0);
  CHECK_FALSE(e.boots);
  // The colour is kept like a name.
  before.color = 0x3070FFu;
  CHECK(merge_equipment(before, now).color == 0x3070FFu);
  now.color = 0xFF0000u;
  CHECK(merge_equipment(before, now).color == 0xFF0000u);
  // Lit is kept the same way (a message without it: an older sender).
  before.lit = 1;
  CHECK(merge_equipment(before, now).lit == 1);
  now.lit = 0;
  CHECK(merge_equipment(before, now).lit == 0);
  // Look too (design-trial-weapon-looks-0144 P3).
  before.look = 0x0001;
  CHECK(merge_equipment(before, now).look == 0x0001);
  now.look = 0;
  CHECK(merge_equipment(before, now).look == 0);
  // Item too (design-carry-slot P3a).
  before.item = 5;
  CHECK(merge_equipment(before, now).item == 5);
  now.item = -1;
  CHECK(merge_equipment(before, now).item == -1);
  // Aura too (design-trial-upgrade-aura-0144 P2).
  before.aura = 3;
  CHECK(merge_equipment(before, now).aura == 3);
  now.aura = 0;
  CHECK(merge_equipment(before, now).aura == 0);
}

TEST_CASE("slot_color gives each player number its own colour") {
  CHECK(slot_color(1) != slot_color(2));
  CHECK(slot_color(2) != slot_color(3));
  CHECK(slot_color(3) != slot_color(4));
  CHECK(slot_color(1) != slot_color(4));
  CHECK(slot_color(0) == 0xFFFFFFu);
  CHECK(slot_color(17) == 0xFFFFFFu);
  // All 16 different, and none the white of "no player".
  for (std::uint8_t a = 1; a <= kMaxPlayers; ++a) {
    CHECK(slot_color(a) != 0xFFFFFFu);
    for (std::uint8_t b = static_cast<std::uint8_t>(a + 1); b <= kMaxPlayers; ++b) CHECK(slot_color(a) != slot_color(b));
  }
  for (std::uint8_t n = 1; n <= kMaxPlayers; ++n) CHECK(slot_color(n) <= 0xFFFFFFu);
}

TEST_CASE("object messages have their numbers, channels and senders") {
  CHECK(static_cast<int>(MessageType::object_present) == 18);
  CHECK(static_cast<int>(MessageType::damage) == 25);
  CHECK(channel_of(MessageType::object_sample) == kChannelObjectSamples);
  CHECK(channel_of(MessageType::object_pose) == kChannelObjectSamples);
  CHECK(channel_of(MessageType::damage) == kChannelOwnership);
  CHECK(channel_of(MessageType::object_owner) == kChannelOwnership);
  CHECK_FALSE(allowed_on_channel(MessageType::object_sample, kChannelOwnership));
  CHECK_FALSE(allowed_on_channel(MessageType::object_spawn, kChannelSession));
  CHECK_FALSE(may_send(Sender::client, MessageType::object_owner));
  CHECK_FALSE(may_send(Sender::client, MessageType::handover_ask));
  CHECK(may_send(Sender::client, MessageType::damage));
  Message d = Damage{0, test::kPlacedId, 1, 2, 1, {}, {}};
  CHECK(check_received(d, Sender::client, kChannelOwnership) == Error::none);
  CHECK(set_sender(d, 3));
  CHECK(sender_of(d) == 3);
  CHECK(check_received(d, Sender::server, kChannelOwnership) == Error::none);
}

TEST_CASE("damage carries where the hit landed, optional (protocol 12)") {
  // boss-intro: a copy's hit on Gohma's eye reaches the owner at the eye (her headshot check), not at her feet.
  Damage d{0, test::kPlacedId, 1, 2, 1, {1.0f, 2.0f, 3.0f}, {}};
  const Bytes plain = must_encode(d);
  d.hit_at = Vec3{18.5f, 61.0f, 67.8f};
  const Bytes with = must_encode(d);
  CHECK(with.size() == plain.size() + 12);
  Message back;
  REQUIRE(decode(with, back) == Error::none);
  CHECK(std::get<Damage>(back) == d);
  REQUIRE(decode(plain, back) == Error::none);
  CHECK_FALSE(std::get<Damage>(back).hit_at);
  Bytes cut = with;  // a part of it: refused
  cut.resize(cut.size() - 4);
  fix_length(cut);
  CHECK(decode_bytes(cut) == Error::trailing_bytes);
  Bytes out;
  d.hit_at = Vec3{std::numeric_limits<float>::infinity(), 0.0f, 0.0f};
  CHECK(encode(d, out) == Error::bad_value);
}

TEST_CASE("damage carries the hit record, optional, alone or after the hit place (protocol 14)") {
  // Every hit shows on every screen: the owner's game takes the hit that happened (bomb, arrow, fire ...).
  CHECK(kProtocolVersion >= 14);  // 15: the platform node keys (0.11.6)
  Damage d{0, test::kPlacedId, 1, 2, 1, {1.0f, 2.0f, 3.0f}, {}};
  const Bytes plain = must_encode(d);
  HitRecord rec{};
  for (std::size_t i = 0; i < rec.size(); ++i) rec[i] = 0x01000000u * static_cast<std::uint32_t>(i) + 7;
  d.hit_record = rec;
  const Bytes alone = must_encode(d);
  CHECK(alone.size() == plain.size() + kHitRecordWords * 4);
  Message back;
  REQUIRE(decode(alone, back) == Error::none);
  CHECK(std::get<Damage>(back) == d);
  CHECK_FALSE(std::get<Damage>(back).hit_at);
  d.hit_at = Vec3{18.5f, 61.0f, 67.8f};
  const Bytes both = must_encode(d);
  CHECK(both.size() == plain.size() + 12 + kHitRecordWords * 4);
  REQUIRE(decode(both, back) == Error::none);
  CHECK(std::get<Damage>(back) == d);
  Bytes cut = both;  // any other tail: refused
  cut.resize(cut.size() - 4);
  fix_length(cut);
  CHECK(decode_bytes(cut) == Error::trailing_bytes);
}

TEST_CASE("boss rally P-A: DAMAGE rally_return carries its ball, a reflect call rides component 30 (protocol 28)") {
  // The sender's Link sent a rally ball back on its copy: the owner learns which shooter record and shot it was.
  Damage d{0, test::kPlacedId, 1, 0, static_cast<std::uint8_t>(DamageCause::rally_return), {1.0f, 2.0f, 3.0f}, {}};
  d.rally = RallyReturn{0x1234u, 2, 7, 1.5f};
  Damage plain{0, test::kPlacedId, 1, 0, 1, {1.0f, 2.0f, 3.0f}, {}};
  const Bytes with = must_encode(d);
  CHECK(with.size() == must_encode(plain).size() + 16);
  Message back;
  REQUIRE(decode(with, back) == Error::none);
  CHECK(std::get<Damage>(back) == d);
  // fix-rally-ball-waits-for-player-0152: rally_over names its ball the same way.
  Damage over = d;
  over.cause = static_cast<std::uint8_t>(DamageCause::rally_over);
  REQUIRE(decode(must_encode(over), back) == Error::none);
  CHECK(std::get<Damage>(back) == over);
  d.hit_at = Vec3{18.5f, 61.0f, 67.8f};  // the hit place and the ball together (tail 28)
  REQUIRE(decode(must_encode(d), back) == Error::none);
  CHECK(std::get<Damage>(back) == d);
  d.hit_at.reset();
  Bytes out;
  Damage no_tail = d;  // the cause without the ball: refused
  no_tail.rally.reset();
  CHECK(encode(no_tail, out) == Error::bad_value);
  Damage no_cause = plain;  // a ball without the cause: refused
  no_cause.rally = RallyReturn{0x1234u, 2, 7, 1.5f};
  CHECK(encode(no_cause, out) == Error::bad_value);
  Damage negative = d;  // a negative distance: refused, on both sides
  negative.rally->link_distance = -1.0f;
  CHECK(encode(negative, out) == Error::bad_value);
  Bytes raw = with;
  const float minus = -1.0f;
  std::memcpy(raw.data() + raw.size() - 4, &minus, 4);
  CHECK(decode_bytes(raw) == Error::bad_value);
  Bytes cut = with;  // the cause with a short tail: refused
  cut.resize(cut.size() - 16);
  fix_length(cut);
  CHECK(decode_bytes(cut) == Error::bad_value);
  Bytes extra = must_encode(plain);  // another cause with 16 more bytes: not read as a ball
  extra.insert(extra.end(), with.end() - 16, with.end());
  fix_length(extra);
  CHECK(decode_bytes(extra) != Error::none);

  // Component 30 kind 4: the owner sent shot (key, asked) back; no tail.
  ObjectSample s{0, test::kPlacedId, 3, {}};
  s.state.time = {100, 1};
  BossShooterCall f{6, BossShooterKind::shoot, 0x1234u, 2, 2, {}};
  BossShooterCall r{7, BossShooterKind::reflect, 0x1234u, 2, 2, {}};
  s.state.shooter = BossShooterCalls{7, {f, r}};
  REQUIRE(decode(must_encode(s), back) == Error::none);
  CHECK(std::get<ObjectSample>(back) == s);
  s.state.shooter->recent[1].tail[0] = 1;  // no bytes past its (empty) tail
  CHECK(encode(s, out) == Error::bad_value);
}

TEST_CASE("object samples carry the owner's newest hit, component 21 (protocol 14)") {
  ObjectSample s{0, test::kPlacedId, 3, {}};
  s.state.time = {100, 1};
  s.state.life = ObjectLife{4, 8};
  ObjectHit hit;
  hit.seq = 5;
  hit.record[4] = 0x00060001;
  hit.record[37] = 0xffffffffu;
  s.state.hit = hit;
  const Bytes b = must_encode(s);
  Message back;
  REQUIRE(decode(b, back) == Error::none);
  CHECK(std::get<ObjectSample>(back) == s);
  Bytes out;
  s.state.hit->seq = 0;  // seqs count from 1
  CHECK(encode(s, out) == Error::bad_value);
}

TEST_CASE("object samples carry a scream that froze the owner's Link, component 22 (row 230)") {
  ObjectSample s{0, test::kPlacedId, 3, {}};
  s.state.time = {100, 1};
  ObjectStrike strike;
  strike.seq = 2;
  strike.kind[0] = 0x00110003;
  strike.kind[10] = 0xffffffffu;
  s.state.strike = strike;
  const Bytes b = must_encode(s);
  Message back;
  REQUIRE(decode(b, back) == Error::none);
  CHECK(std::get<ObjectSample>(back) == s);
  Bytes out;
  s.state.strike->seq = 0;  // seqs count from 1
  CHECK(encode(s, out) == Error::bad_value);
}

TEST_CASE("object samples carry a boss Shooter's calls, component 30 (rows 222, 286)") {
  CHECK(static_cast<int>(ObjectComponent::shooter) == 30);
  ObjectSample s{0, test::kPlacedId, 3, {}};
  s.state.time = {100, 1};
  BossShooterCall p{3, BossShooterKind::prepare, 0x1234u, -1, 2, {}};
  for (std::size_t i = 0; i < p.tail.size(); ++i) p.tail[i] = static_cast<std::uint8_t>(0x10 + i);
  BossShooterCall f{4, BossShooterKind::shoot, 0x1234u, 2, 2, {}};
  for (std::size_t i = 0; i < kBossShooterShootTail; ++i) f.tail[i] = static_cast<std::uint8_t>(0x80 + i);
  BossShooterCall z{5, BossShooterKind::sleep, 0x1234u, 2, 2, {}};
  s.state.shooter = BossShooterCalls{5, {p, f, z}};
  const Bytes bytes = must_encode(s);
  Message back;
  REQUIRE(decode(bytes, back) == Error::none);
  CHECK(std::get<ObjectSample>(back) == s);
  // Only each kind's tail goes out: prepare 0x48, shoot 0x20, sleep none (17 bytes a call before it, 5 for the list).
  ObjectSample plain{0, test::kPlacedId, 3, {}};
  plain.state.time = {100, 1};
  const Bytes none = must_encode(plain);
  CHECK(bytes.size() == none.size() + 4 + 5 + 3 * 17 + kBossShooterPrepareTail + kBossShooterShootTail);
  REQUIRE(decode(none, back) == Error::none);
  CHECK_FALSE(std::get<ObjectSample>(back).state.shooter);
  // An empty list is valid with any seq (it tells a copy its owner shares shots).
  s.state.shooter = BossShooterCalls{0, {}};
  REQUIRE(decode(must_encode(s), back) == Error::none);
  CHECK(std::get<ObjectSample>(back) == s);
  // Refused: seqs from 1, rising, none above seq; a kind 1 to 4; no bytes past the kind's tail; at most 8.
  Bytes out;
  s.state.shooter = BossShooterCalls{5, {p, f, z}};
  s.state.shooter->recent[0].seq = 0;
  CHECK(encode(s, out) == Error::bad_value);
  s.state.shooter->recent[0].seq = 4;
  CHECK(encode(s, out) == Error::bad_value);
  s.state.shooter->recent[0].seq = 3;
  s.state.shooter->seq = 4;
  CHECK(encode(s, out) == Error::bad_value);
  s.state.shooter->seq = 5;
  s.state.shooter->recent[2].kind = static_cast<BossShooterKind>(5);  // kinds 1 to 4 (4: reflect, P-A)
  CHECK(encode(s, out) == Error::bad_value);
  s.state.shooter->recent[2].kind = BossShooterKind::sleep;
  s.state.shooter->recent[1].kind = BossShooterKind::shoot;
  s.state.shooter->recent[1].tail[kBossShooterShootTail] = 1;
  CHECK(encode(s, out) == Error::bad_value);
  s.state.shooter->recent[1].tail[kBossShooterShootTail] = 0;
  s.state.shooter->recent[2].tail[0] = 1;
  CHECK(encode(s, out) == Error::bad_value);
  s.state.shooter = BossShooterCalls{20, std::vector<BossShooterCall>(kMaxBossShooterCalls + 1)};
  for (std::size_t i = 0; i < s.state.shooter->recent.size(); ++i) {
    s.state.shooter->recent[i].seq = static_cast<std::uint32_t>(i + 1);
  }
  CHECK(encode(s, out) == Error::bad_value);
  // The decoder refuses a count above the limit too (the count byte follows the u32 seq).
  s.state.shooter = BossShooterCalls{1, {}};
  Bytes raw = must_encode(s);
  raw.back() = static_cast<std::uint8_t>(kMaxBossShooterCalls + 1);
  CHECK(decode_bytes(raw) == Error::bad_value);
}

TEST_CASE("object samples carry where a boss turns its look-IK bones, component 45 (fix-twinrova-beam)") {
  CHECK(static_cast<int>(ObjectComponent::look_ik) == 45);
  ObjectSample s{0, test::kPlacedId, 3, {}};
  s.state.time = {100, 1};
  const Bytes none = must_encode(s);
  LookIkSlot broom{0x11111111, 0, 1, {1.5f, 2.0f, -3.0f}, {0.0f, 0.5f, 0.0f}, 0, true, 1};
  LookIkSlot head{0x22222222, 7, 1, {4.0f, 5.0f, 6.0f}, {}, 1, false, 3};
  s.state.look_ik = BossLookIk{{broom, head}};
  const Bytes bytes = must_encode(s);
  CHECK(bytes.size() == none.size() + 4 + 1 + 2 * 39);
  Message back;
  REQUIRE(decode(bytes, back) == Error::none);
  CHECK(std::get<ObjectSample>(back) == s);
  REQUIRE(decode(none, back) == Error::none);
  CHECK_FALSE(std::get<ObjectSample>(back).state.look_ik);
  Bytes out;
  const auto refused = [&](auto&& change) {
    ObjectSample bad = s;
    change(bad.state.look_ik->slots);
    return encode(bad, out) == Error::bad_value;
  };
  using Slots = std::vector<LookIkSlot>;
  CHECK(refused([](Slots& l) { l.clear(); }));
  CHECK(refused([](Slots& l) { l.resize(5, l[0]); }));
  CHECK(refused([](Slots& l) { l[1] = l[0]; }));
  CHECK(refused([](Slots& l) { l[0].controller = 0; }));
  CHECK(refused([](Slots& l) { l[0].index = 8; }));
  CHECK(refused([](Slots& l) { l[0].at[1] = std::numeric_limits<float>::infinity(); }));
  CHECK(refused([](Slots& l) { l[0].offset[0] = std::numeric_limits<float>::quiet_NaN(); }));
  // The decoder refuses a count over 4 and an `active` that is no bool.
  const std::size_t at = none.size() + 4;
  REQUIRE(bytes[at] == 2);
  Bytes bad = bytes;
  bad[at] = 5;
  CHECK(decode(bad, back) != Error::none);
  bad = bytes;
  bad[at + 1 + 37] = 2;
  CHECK(decode(bad, back) != Error::none);
}

TEST_CASE("object samples carry the fields a boss's shots left, component 51 (fix-twinrova-field)") {
  CHECK(static_cast<int>(ObjectComponent::shot_fields) == 51);
  ObjectSample s{0, test::kPlacedId, 3, {}};
  s.state.time = {100, 1};
  Message back;
  s.state.shot_fields = ShotFields{};
  REQUIRE(decode(must_encode(s), back) == Error::none);
  CHECK(std::get<ObjectSample>(back) == s);
  ShotField f{2, 77, 1, {}, {2, BossShooterKind::shoot, 2, "", std::vector<std::uint8_t>(0x78, 0x11), {}}};
  f.tail.fill(0xff);  // (the game's NaNs)
  s.state.shot_fields = ShotFields{2, {f}, {1, 2}};
  REQUIRE(decode(must_encode(s), back) == Error::none);
  CHECK(std::get<ObjectSample>(back) == s);
  Bytes out;
  const auto refused = [&](auto&& change) {
    ObjectSample bad = s;
    change(*bad.state.shot_fields);
    return encode(bad, out) == Error::bad_value;
  };
  CHECK(refused([](ShotFields& v) { v.seq = 1; }));
  CHECK(refused([](ShotFields& v) { v.live = {2, 1}; }));
  CHECK(refused([](ShotFields& v) { v.live = {3}; }));
  CHECK(refused([](ShotFields& v) { v.live = {0}; }));
  CHECK(refused([](ShotFields& v) { v.recent[0].seq = 1; }));
  CHECK(refused([](ShotFields& v) { v.recent[0].shot_key = 0; }));
  CHECK(refused([](ShotFields& v) { v.recent[0].shot_index = -1; }));
  CHECK(refused([](ShotFields& v) { v.recent.push_back(v.recent[0]); }));
  CHECK(refused([](ShotFields& v) { std::fill_n(v.recent[0].shoot.plain.begin() + kShotFieldPlace, 4, 0xff); }));
}

TEST_CASE("object samples carry the bodies of a boss Shooter's calls, component 39 (design-ganon-copy-shots-0144)") {
  CHECK(static_cast<int>(ObjectComponent::shooter_body) == 39);
  ObjectSample s{0, test::kPlacedId, 3, {}};
  s.state.time = {100, 1};
  const Bytes none = must_encode(s);
  const auto value = [](ShooterValueType type, const char* name, std::initializer_list<std::uint8_t> bytes) {
    ShooterValue v{type, name, {}};
    std::copy(bytes.begin(), bytes.end(), v.value.begin());
    return v;
  };
  BossShooterBody p{3, BossShooterKind::prepare, 0, "Wrist_R", {}, {}};
  p.list = {value(ShooterValueType::s32, "AttackSignFrame", {12, 0, 0, 0}),
            value(ShooterValueType::vec3, "CenterPos", {0, 0, 0x80, 0x3f, 0, 0, 0, 0x40, 0, 0, 0x40, 0x40}),
            value(ShooterValueType::f32, "BattleFieldRadius", {0, 0, 0x80, 0x3f}),
            value(ShooterValueType::boolean, "LightBall_IsStrong", {1})};
  BossShooterBody a{4, BossShooterKind::shoot, 1, "", std::vector<std::uint8_t>(0x60, 0xff), {}};  // (NaNs are the game's)
  BossShooterBody b{6, BossShooterKind::shoot, 2, "", std::vector<std::uint8_t>(0x78, 0x11), {}};
  s.state.shooter_body = BossShooterBodies{std::vector<BossShooterBody>{p, a, b}};
  const Bytes bytes = must_encode(s);
  Message back;
  REQUIRE(decode(bytes, back) == Error::none);
  CHECK(std::get<ObjectSample>(back) == s);
  CHECK(bytes.size() == none.size() + 4 + 1 + ShooterBodyBytes(p) + ShooterBodyBytes(a) + ShooterBodyBytes(b));
  // A state without it is as before.
  REQUIRE(decode(none, back) == Error::none);
  CHECK_FALSE(std::get<ObjectSample>(back).state.shooter_body);
  // Refused.
  Bytes out;
  const auto refused = [&](auto&& change) {
    ObjectSample bad = s;
    change(bad.state.shooter_body->recent);
    return encode(bad, out) == Error::bad_value;
  };
  using Recent = std::vector<BossShooterBody>;
  CHECK(refused([](Recent& r) { r[0].seq = 0; }));
  CHECK(refused([](Recent& r) { r[1].seq = 3; }));
  CHECK(refused([](Recent& r) { r[0].kind = BossShooterKind::sleep; }));
  CHECK(refused([](Recent& r) { r[0].cls = 1; }));
  CHECK(refused([](Recent& r) { r[1].cls = 3; }));
  CHECK(refused([](Recent& r) { r[1].plain.push_back(0); }));
  CHECK(refused([](Recent& r) { r[1].name = "Bone"; }));
  CHECK(refused([](Recent& r) { r[0].name = std::string(kMaxShooterBodyName + 1, 'a'); }));
  CHECK(refused([](Recent& r) { r[0].name = "a\n"; }));
  CHECK(refused([](Recent& r) { r[0].list.assign(kMaxShooterBodyValues + 1, r[0].list[0]); }));
  CHECK(refused([](Recent& r) { r[0].list[0].type = static_cast<ShooterValueType>(6); }));
  CHECK(refused([](Recent& r) { r[0].list[0].name = std::string(kMaxShooterBodyValueName + 1, 'a'); }));
  CHECK(refused([](Recent& r) { r[0].list[0].name.clear(); }));
  CHECK(refused([](Recent& r) { r[0].list[0].value[4] = 1; }));
  CHECK(refused([](Recent& r) { r[0].list[1].value = {0, 0, 0xc0, 0x7f}; }));
  CHECK(refused([](Recent& r) { r[0].list[3].value[0] = 2; }));
  CHECK(refused([](Recent& r) {  // together over one sample's room
    BossShooterBody big = r[0];
    big.list.assign(kMaxShooterBodyValues, r[0].list[1]);
    for (ShooterValue& v : big.list) v.name = std::string(kMaxShooterBodyValueName, 'a');
    r = {big, big};
    r[1].seq = 9;
  }));
  // The decoder refuses them too: the count and, in the first body, the kind and the class.
  const std::size_t at = none.size() + 4;
  REQUIRE(bytes[at] == 3);
  for (const std::size_t i : {at, at + 5, at + 6}) {
    Bytes raw = bytes;
    raw[i] = 9;
    CHECK(decode_bytes(raw) == Error::bad_value);
  }
}

TEST_CASE("object samples carry a battle manager's orders, component 23 (protocol 16, row 222)") {
  CHECK(kProtocolVersion >= 16);
  CHECK(static_cast<int>(ObjectComponent::orders) == 23);
  ObjectSample s{0, test::kPlacedId, 3, {}};
  s.state.time = {100, 1};
  BossOrder a{4, 0x70210000u, {}};
  for (std::size_t i = 0; i < a.payload.size(); ++i) a.payload[i] = static_cast<std::uint8_t>(0xa0 + i);
  BossOrder b{6, 0x70210001u, {}};
  b.payload[0x15] = 1;
  s.state.orders = BossOrders{6, {a, b}};
  const Bytes bytes = must_encode(s);
  Message back;
  REQUIRE(decode(bytes, back) == Error::none);
  CHECK(std::get<ObjectSample>(back) == s);
  // No orders component: none after decoding (an older sender).
  ObjectSample plain{0, test::kPlacedId, 3, {}};
  plain.state.time = {100, 1};
  REQUIRE(decode(must_encode(plain), back) == Error::none);
  CHECK_FALSE(std::get<ObjectSample>(back).state.orders);
  // Refused: seqs from 1, rising, none above seq; at most kMaxBossOrders.
  Bytes out;
  s.state.orders->recent[0].seq = 0;
  CHECK(encode(s, out) == Error::bad_value);
  s.state.orders->recent[0].seq = 6;
  CHECK(encode(s, out) == Error::bad_value);
  s.state.orders->recent[0].seq = 4;
  s.state.orders->seq = 5;
  CHECK(encode(s, out) == Error::bad_value);
  s.state.orders = BossOrders{20, std::vector<BossOrder>(kMaxBossOrders + 1)};
  for (std::size_t i = 0; i < s.state.orders->recent.size(); ++i) {
    s.state.orders->recent[i].seq = static_cast<std::uint32_t>(i + 1);
  }
  CHECK(encode(s, out) == Error::bad_value);
  // The decoder refuses a count above the limit too (the count byte follows the u32 seq).
  s.state.orders = BossOrders{1, {}};
  Bytes raw = must_encode(s);
  raw.back() = static_cast<std::uint8_t>(kMaxBossOrders + 1);
  CHECK(decode_bytes(raw) == Error::bad_value);
}

TEST_CASE("object samples carry the owner's boss shots, component 29 (Twinrova hand-over, no bump)") {
  CHECK(static_cast<int>(ObjectComponent::shots) == 29);
  ObjectSample s{0, test::kPlacedId, 3, {}};
  s.state.time = {100, 1};
  s.state.shots = BossShots{5, {{4, "Twinrova_Bullet_FireBullet", {8.5f, 151.0f, -149.5f}},
                                {5, "Twinrova_Bullet_IceBullet", {-1.0f, 142.0f, -158.5f}}}};
  const Bytes bytes = must_encode(s);
  Message back;
  REQUIRE(decode(bytes, back) == Error::none);
  CHECK(std::get<ObjectSample>(back) == s);
  // Refused: seqs from 1, rising, none above seq; a name; at most kMaxBossShots.
  Bytes out;
  s.state.shots->recent[0].seq = 0;
  CHECK(encode(s, out) == Error::bad_value);
  s.state.shots->recent[0].seq = 4;
  s.state.shots->recent[1].name.clear();
  CHECK(encode(s, out) == Error::bad_value);
  s.state.shots->recent[1].name = "Twinrova_Bullet_IceBullet";
  s.state.shots->recent[1].position[0] = std::numeric_limits<float>::infinity();
  CHECK(encode(s, out) == Error::bad_value);
  s.state.shots->recent[1].position[0] = 0.0f;
  CHECK(encode(s, out) == Error::none);
  s.state.shots = BossShots{20, std::vector<BossShot>(kMaxBossShots + 1)};
  for (std::size_t i = 0; i < s.state.shots->recent.size(); ++i) {
    s.state.shots->recent[i].seq = static_cast<std::uint32_t>(i + 1);
    s.state.shots->recent[i].name = "Twinrova_Bullet_Fire";
  }
  CHECK(encode(s, out) == Error::bad_value);
}

TEST_CASE("object samples carry the owner's boss action variations, component 24 (row 222 part 2, protocol 17)") {
  CHECK(kProtocolVersion >= 17);  // 17: component 24 (0.11.12 is 16 and keeps only the components it knows)
  CHECK(static_cast<int>(ObjectComponent::variants) == 24);
  ObjectSample s{0, test::kPlacedId, 3, {}};
  s.state.time = {100, 1};
  s.state.variants = BossVariants{{BossVariant{7, ""}, BossVariant{9, "Ice"}, BossVariant{12, "1FeintFire"}}};
  const Bytes bytes = must_encode(s);
  Message back;
  REQUIRE(decode(bytes, back) == Error::none);
  CHECK(std::get<ObjectSample>(back) == s);
  // An older build (no component 24) skips it by its length and reads the rest: the same sample with the
  // component's id turned into one it does not know.
  ObjectSample older = s;
  older.state.variants.reset();
  older.state.life = ObjectLife{3, 10};
  s.state.life = older.state.life;
  Bytes raw = must_encode(s);
  const Bytes without = must_encode(older);
  bool patched = false;
  for (std::size_t i = 0; i + 1 < raw.size(); ++i) {
    // The component header: u16 id 24 (little-endian) then u16 length; the one that is not in `without`.
    if (raw[i] == 24 && raw[i + 1] == 0 && raw.size() > without.size()) {
      Bytes probe = raw;
      probe[i] = 200;  // an id no build knows yet (30 is the boss shooter's, 31 the model look's, 40 a shot's look)
      Message m;
      if (decode(probe, m) == Error::none && std::get<ObjectSample>(m) == older) {
        patched = true;
        break;
      }
    }
  }
  CHECK(patched);
  // No component: none after decoding (an older sender).
  REQUIRE(decode(without, back) == Error::none);
  CHECK_FALSE(std::get<ObjectSample>(back).state.variants);
  // Refused: seqs from 1 and rising, at most kMaxBossVariants, names printable ASCII up to kMaxBossVariantChars.
  Bytes out;
  s.state.variants = BossVariants{{BossVariant{0, "Ice"}}};
  CHECK(encode(s, out) == Error::bad_value);
  s.state.variants = BossVariants{{BossVariant{3, "Ice"}, BossVariant{3, "Fire"}}};
  CHECK(encode(s, out) == Error::bad_value);
  s.state.variants = BossVariants{{BossVariant{1, "with space"}}};
  CHECK(encode(s, out) == Error::bad_value);
  s.state.variants = BossVariants{{BossVariant{1, std::string(kMaxBossVariantChars + 1, 'a')}}};
  CHECK(encode(s, out) == Error::bad_value);
  s.state.variants = BossVariants{std::vector<BossVariant>(kMaxBossVariants + 1)};
  for (std::size_t i = 0; i < s.state.variants->recent.size(); ++i) {
    s.state.variants->recent[i].seq = static_cast<std::uint32_t>(i + 1);
  }
  CHECK(encode(s, out) == Error::bad_value);
  CHECK(ValidVariantName(""));
  CHECK(ValidVariantName("StartBattle"));
  CHECK_FALSE(ValidVariantName("a	b"));
}

TEST_CASE("component 24 carries a named ask's places (row 222: Twinrova's 'Ice' aims at the Link they name)") {
  ObjectSample s{0, test::kPlacedId, 3, {}};
  s.state.time = {100, 1};
  BossVariant ice{9, "Ice"};
  ice.places[0] = Vec3{-0.79f, 142.16f, -158.71f};
  ice.places[1] = Vec3{-0.60f, 142.47f, -158.53f};
  ice.kind = 0;  // (run 20261124-011531: Twinrova's 121 node asks with place kind 0)
  BossVariant other_kind{7, ""};
  other_kind.kind = 0x10;
  s.state.variants = BossVariants{{other_kind, ice}};
  const Bytes bytes = must_encode(s);
  Message back;
  REQUIRE(decode(bytes, back) == Error::none);
  CHECK(std::get<ObjectSample>(back) == s);
  CHECK(std::get<ObjectSample>(back).state.variants->recent[1].kind == 0);
  CHECK(std::get<ObjectSample>(back).state.variants->recent[0].kind == 0x10);
  // Refused: places on a plain ask (bsa's action has them), a place not finite.
  Bytes out;
  BossVariant plain{7, ""};
  plain.places[0] = Vec3{1.0f, 2.0f, 3.0f};
  s.state.variants = BossVariants{{plain}};
  CHECK(encode(s, out) == Error::bad_value);
  ice.places[2] = Vec3{std::numeric_limits<float>::infinity(), 0.0f, 0.0f};
  s.state.variants = BossVariants{{ice}};
  CHECK(encode(s, out) == Error::bad_value);
}

TEST_CASE("object id layout on the wire") {
  const Bytes b = must_encode(ObjectOwner{test::kMadeId, 2, 0x0102, 0x0a0b0c0d});
  REQUIRE(b.size() == kHeaderSize + 10 + 1 + 2 + 4);
  CHECK(b[4] == 1);  // made
  CHECK(b[5] == 2);  // maker
  CHECK(b[6] == 7);  // counter, little-endian
  CHECK(b[14] == 2);  // owner
  CHECK(b[15] == 0x02);
  CHECK(b[16] == 0x01);
}

TEST_CASE("bad object messages are refused") {
  Bytes out;
  // A placed id names no maker; a made id names one.
  CHECK(encode(ObjectOwner{{ObjectKind::placed, 1, 5}, 1, 0, 0}, out) == Error::bad_value);
  CHECK(encode(ObjectOwner{{ObjectKind::made, 0, 5}, 1, 0, 0}, out) == Error::bad_value);
  CHECK(encode(ObjectOwner{{ObjectKind::made, 17, 5}, 1, 0, 0}, out) == Error::bad_value);
  CHECK(encode(ObjectOwner{test::kPlacedId, 17, 0, 0}, out) == Error::bad_value);
  CHECK(encode(HandoverAsk{test::kPlacedId, 0, 0}, out) == Error::bad_value);
  // A spawn names its actor; a placed id names no maker (version 2).
  Bytes placed_spawn;
  CHECK(encode(ObjectSpawn{0, test::kPlacedId, "Enemy_Skulltula_Gold", 0, {}}, placed_spawn) ==
        Error::none);
  CHECK(encode(ObjectSpawn{0, {ObjectKind::placed, 1, 5}, "Enemy_Skulltula_Gold", 0, {}}, out) ==
        Error::bad_value);
  CHECK(encode(ObjectSpawn{0, test::kMadeId, "", 0, {}}, out) == Error::bad_value);
  CHECK(encode(ObjectSpawn{0, test::kMadeId, std::string(65, 'a'), 0, {}}, out) ==
        Error::string_too_long);
  CHECK(encode(Damage{0, test::kPlacedId, 0, -1, 0, {}, {}}, out) == Error::bad_value);
  const float nan = std::numeric_limits<float>::quiet_NaN();
  CHECK(encode(ObjectRemove{0, test::kMadeId, 0, RemoveReason::hit, {nan, 0, 0}}, out) ==
        Error::bad_value);
  CHECK(encode(ObjectRemove{0, test::kMadeId, 0, static_cast<RemoveReason>(5), {}}, out) ==
        Error::bad_value);
  // The breaker of a Trial run's pot: a last byte only when known.
  Bytes plain;
  Bytes named;
  REQUIRE(encode(ObjectRemove{2, test::kMadeId, 1, RemoveReason::dead, {1, 2, 3}}, plain) == Error::none);
  REQUIRE(encode(ObjectRemove{2, test::kMadeId, 1, RemoveReason::dead, {1, 2, 3}, 3}, named) == Error::none);
  CHECK(named.size() == plain.size() + 1);
  Message back;
  REQUIRE(decode(plain, back) == Error::none);
  CHECK(std::get<ObjectRemove>(back).breaker == 0);
  REQUIRE(decode(named, back) == Error::none);
  CHECK(std::get<ObjectRemove>(back).breaker == 3);
  CHECK_FALSE(std::get<ObjectRemove>(back).own_hit);
  // By his own hit: the same bytes but the reason (hit), which a game that does not know it reads too.
  Bytes own;
  const ObjectRemove hit{2, test::kMadeId, 1, RemoveReason::dead, {1, 2, 3}, 3, true};
  REQUIRE(encode(hit, own) == Error::none);
  CHECK(own.size() == named.size());
  REQUIRE(decode(own, back) == Error::none);
  CHECK(std::get<ObjectRemove>(back) == hit);
  CHECK(encode(ObjectRemove{2, test::kMadeId, 1, RemoveReason::dead, {}, 0, true}, out) == Error::bad_value);
  CHECK(encode(ObjectRemove{2, test::kMadeId, 1, RemoveReason::gone, {}, 3, true}, out) == Error::bad_value);
  CHECK(encode(ObjectRemove{2, test::kMadeId, 1, RemoveReason::hit, {}, 3}, out) == Error::bad_value);
  CHECK(encode(ObjectRemove{0, test::kMadeId, 0, RemoveReason::dead, {}, kMaxPlayers + 1}, out) == Error::bad_value);
  ObjectSample s{0, test::kMadeId, 0, {}};
  s.state.fuse = nan;
  CHECK(encode(s, out) == Error::bad_value);
  // The same id twice in one presence list.
  ObjectPresent twice{0, "Scene", {{test::kPlacedId, 0}, {test::kPlacedId, 1}}};
  CHECK(encode(twice, out) == Error::bad_value);
  ObjectPresent many{0, "Scene", {}};
  for (std::uint64_t i = 0; i <= kMaxPresentObjects; ++i) many.objects.push_back({{ObjectKind::placed, 0, i}, 0});
  CHECK(encode(many, out) == Error::bad_value);
  CHECK(out.empty());

  // On the wire: kind 2, and a present list with a duplicate.
  Bytes b = must_encode(ObjectOwner{test::kPlacedId, 1, 0, 0});
  b[4] = 2;
  CHECK(decode_bytes(b) == Error::bad_value);
  Bytes p = must_encode(ObjectPresent{0, "S", {{test::kPlacedId, 0}, {test::kMadeId, 0}}});
  // Copy the first entry (11 bytes after u8 player, str "S", u16 count) over the second.
  const std::size_t first = kHeaderSize + 1 + 2 + 1 + 2;
  std::copy(p.begin() + first, p.begin() + first + 11, p.begin() + first + 11);
  CHECK(decode_bytes(p) == Error::bad_value);
}

TEST_CASE("row 344: object samples carry the owner's model stun look, component 31") {
  CHECK(static_cast<int>(ObjectComponent::look) == 31);
  ObjectSample s{0, test::kPlacedId, 3, {}};
  s.state.time = {100, 1};
  s.state.look = ObjectLook{0.75f, 0.5f, {}, 0.0f, 0.0f};
  const Bytes b = must_encode(s);
  Message back;
  REQUIRE(decode(b, back) == Error::none);
  CHECK(std::get<ObjectSample>(back) == s);
  ObjectSample plain{0, test::kPlacedId, 3, {}};
  plain.state.time = {100, 1};
  const Bytes none = must_encode(plain);
  CHECK(b.size() == none.size() + 4 + 1 + 2 * 4);  // id, length; mask; two f32s
  REQUIRE(decode(none, back) == Error::none);
  CHECK_FALSE(std::get<ObjectSample>(back).state.look);
  // Row 349: bit 2 (the hurt flash's red) read by its f32, the others of the hurt group left 0.
  Bytes later = none;
  put_u16(later, 31);
  put_u16(later, 1 + 3 * 4);
  later.push_back(0x07);
  for (const float f : {0.25f, 0.125f, 9.0f}) {
    std::uint32_t u = 0;
    std::memcpy(&u, &f, sizeof u);
    for (int i = 0; i < 4; ++i) later.push_back(static_cast<std::uint8_t>(u >> (8 * i)));
  }
  fix_length(later);
  REQUIRE(decode(later, back) == Error::none);
  REQUIRE(std::get<ObjectSample>(back).state.look);
  CHECK(*std::get<ObjectSample>(back).state.look == ObjectLook{0.25f, 0.125f, {9.0f, 0.0f, 0.0f, 0.0f}, 0.0f, 0.0f});
  // Refused: a value that is not finite.
  Bytes out;
  s.state.look->stun = std::numeric_limits<float>::infinity();
  CHECK(encode(s, out) == Error::bad_value);
}

TEST_CASE("design-enemy-status-looks P1/P2: object component 34 and player component 13 carry a body's bad condition") {
  CHECK(static_cast<int>(ObjectComponent::status) == 34);
  CHECK(static_cast<int>(SampleComponent::status) == 13);
  ObjectSample s{0, test::kPlacedId, 3, {}};
  s.state.time = {100, 1};
  s.state.status = StatusLook{status_kind::frozen, 1500};
  const Bytes b = must_encode(s);
  Message back;
  REQUIRE(decode(b, back) == Error::none);
  CHECK(std::get<ObjectSample>(back) == s);
  ObjectSample plain{0, test::kPlacedId, 3, {}};
  plain.state.time = {100, 1};
  const Bytes none = must_encode(plain);
  CHECK(b.size() == none.size() + 4 + 4);  // id, length; kind, flags, left_ms
  // A kind this build does not know is no status (not a refusal); flags are ignored.
  Bytes later = none;
  put_u16(later, 34);
  put_u16(later, 4);
  later.push_back(9);
  later.push_back(0x55);
  put_u16(later, 100);
  fix_length(later);
  REQUIRE(decode(later, back) == Error::none);
  CHECK_FALSE(std::get<ObjectSample>(back).state.status.has_value());
  // Wrong length refused; a second 34 refused.
  Bytes shortish = none;
  put_u16(shortish, 34);
  put_u16(shortish, 3);
  shortish.push_back(1);
  shortish.push_back(0);
  shortish.push_back(0);
  fix_length(shortish);
  CHECK(decode(shortish, back) == Error::bad_length);
  Bytes twice = b;
  put_u16(twice, 34);
  put_u16(twice, 4);
  twice.push_back(1);
  twice.push_back(0);
  put_u16(twice, 10);
  fix_length(twice);
  CHECK(decode(twice, back) == Error::duplicate_component);
  // A sender never puts none, an unknown kind or a time over 60 s (but 0xFFFF, no timer, goes).
  Bytes out;
  s.state.status = StatusLook{status_kind::none, 0};
  CHECK(encode(s, out) == Error::bad_value);
  s.state.status = StatusLook{6, 0};
  CHECK(encode(s, out) == Error::bad_value);
  s.state.status = StatusLook{status_kind::burning, 60'001};
  CHECK(encode(s, out) == Error::bad_value);
  s.state.status = StatusLook{status_kind::burning, kStatusNoTimer};
  CHECK(encode(s, out) == Error::none);
  // The player's: round trip, and a second 13 refused.
  PlayerSample p = test::full_sample();
  p.status = StatusLook{status_kind::shocked, 900};
  const Bytes pb = must_encode(p);
  REQUIRE(decode(pb, back) == Error::none);
  CHECK(std::get<PlayerSample>(back).status == p.status);
  Bytes ptwice = pb;
  put_u16(ptwice, 13);
  put_u16(ptwice, 4);
  ptwice.push_back(1);
  ptwice.push_back(0);
  put_u16(ptwice, 10);
  fix_length(ptwice);
  CHECK(decode(ptwice, back) == Error::duplicate_component);
}

TEST_CASE("row 349: the look component carries the owner's hit flash and damage look, each group when not 0") {
  ObjectSample plain{0, test::kPlacedId, 3, {}};
  plain.state.time = {100, 1};
  const Bytes none = must_encode(plain);
  ObjectSample s = plain;
  // The red flash only: the stun pair (always) and the four colour floats.
  s.state.look = ObjectLook{0.0f, 0.0f, {1.0f, 0.0f, 0.0f, 1.0f}, 0.0f, 0.0f};
  Bytes b = must_encode(s);
  CHECK(b.size() == none.size() + 4 + 1 + 6 * 4);
  Message back;
  REQUIRE(decode(b, back) == Error::none);
  CHECK(std::get<ObjectSample>(back) == s);
  // Everything: eight floats.
  s.state.look = ObjectLook{0.5f, 0.25f, {1.0f, 0.0f, 0.0f, 0.25f}, 0.75f, 0.5f};
  b = must_encode(s);
  CHECK(b.size() == none.size() + 4 + 1 + 8 * 4);
  REQUIRE(decode(b, back) == Error::none);
  CHECK(std::get<ObjectSample>(back) == s);
  // The damage look alone: the stun pair and the damage pair.
  s.state.look = ObjectLook{0.0f, 0.0f, {}, 0.75f, 0.5f};
  b = must_encode(s);
  CHECK(b.size() == none.size() + 4 + 1 + 4 * 4);
  REQUIRE(decode(b, back) == Error::none);
  CHECK(std::get<ObjectSample>(back) == s);
  // A stun-only look is the row-344 bytes (mask 0x03, two floats): older 0.13.0 builds read it the same.
  s.state.look = ObjectLook{0.5f, 0.5f, {}, 0.0f, 0.0f};
  b = must_encode(s);
  CHECK(b.size() == none.size() + 4 + 1 + 2 * 4);
  // Refused: a flash value that is not finite.
  Bytes out;
  s.state.look->hurt[3] = std::numeric_limits<float>::quiet_NaN();
  CHECK(encode(s, out) == Error::bad_value);
  s.state.look->hurt[3] = 0.0f;
  s.state.look->damage_shown = std::numeric_limits<float>::infinity();
  CHECK(encode(s, out) == Error::bad_value);
}

TEST_CASE("an object sample needs its time component, and skips unknown ones") {
  Bytes b = must_encode(ObjectSample{0, test::kMadeId, 1, {}});
  // Unknown component 200 with 2 bytes: skipped (30 is the boss shooter's, 31 the model look's, 40 a shot's look).
  put_u16(b, 200);
  put_u16(b, 2);
  b.push_back(0xaa);
  b.push_back(0xbb);
  fix_length(b);
  Message m;
  REQUIRE(decode(b, m) == Error::none);
  // Drop the time component (4 + 12 bytes after player, id and epoch).
  Bytes no_time = must_encode(ObjectSample{0, test::kMadeId, 1, {}});
  const std::size_t at = kHeaderSize + 1 + 10 + 2;
  no_time.erase(no_time.begin() + at, no_time.begin() + at + 16);
  fix_length(no_time);
  CHECK(decode_bytes(no_time) == Error::missing_component);
}

TEST_CASE("issue 150: an object sample carries a boss's other AS slots") {
  ObjectSample s{0, test::kPlacedId, 3, {}};
  s.state.time = {5, 1};
  s.state.animation = Animation{"Stun_Lp", 4.0f, 1.0f};
  s.state.slots = std::vector<SlotAnimation>{{1, {"GuardArm", 2.5f, 1.0f}}, {3, {"", 0.0f, 0.0f}}};
  Bytes b = must_encode(s);
  Message m;
  REQUIRE(decode(b, m) == Error::none);
  CHECK(std::get<ObjectSample>(m) == s);
  // No slots component: none after decoding (older senders).
  Message plain;
  REQUIRE(decode(must_encode(ObjectSample{0, test::kPlacedId, 3, {}}), plain) == Error::none);
  CHECK_FALSE(std::get<ObjectSample>(plain).state.slots);
  // Refused: slot 0 (that is the animation component), a slot twice, too many.
  Bytes out;
  ObjectSample bad = s;
  bad.state.slots = std::vector<SlotAnimation>{{0, {"Wait", 0.0f, 1.0f}}};
  CHECK(encode(bad, out) == Error::bad_value);
  bad.state.slots = std::vector<SlotAnimation>{{2, {"A", 0.0f, 1.0f}}, {2, {"B", 0.0f, 1.0f}}};
  CHECK(encode(bad, out) == Error::bad_value);
  bad.state.slots = std::vector<SlotAnimation>{};
  for (std::uint8_t i = 1; i <= kMaxObjectSlots + 1; ++i) bad.state.slots->push_back({i, {"A", 0.0f, 1.0f}});
  CHECK(encode(bad, out) == Error::bad_value);
  bad.state.slots = std::vector<SlotAnimation>{{static_cast<std::uint8_t>(kMaxSlotIndex + 1), {"A", 0.0f, 1.0f}}};
  CHECK(encode(bad, out) == Error::bad_value);
  CHECK(out.empty());
}

TEST_CASE("native boss sync: an object sample carries a boss's brain and action verbs") {
  ObjectSample s{0, test::kPlacedId, 3, {}};
  s.state.time = {5, 1};
  s.state.bsa = BossBsa{7, 2, std::nullopt, {}};
  Message m;
  REQUIRE(decode(must_encode(s), m) == Error::none);
  CHECK(std::get<ObjectSample>(m) == s);
  // With an action: one place missing (NaN in the game), the extra pair there.
  BossAction a;
  a.verb = 11;
  a.slot = 1;
  a.flags = 0x101;
  a.places[0] = Vec3{1.0f, 2.0f, 3.0f};
  a.places[2] = Vec3{-4.0f, 5.5f, 0.0f};
  a.extra = std::array<float, 2>{0.5f, 30.0f};
  a.changed = false;
  s.state.bsa->action = a;
  REQUIRE(decode(must_encode(s), m) == Error::none);
  CHECK(std::get<ObjectSample>(m) == s);
  CHECK_FALSE(std::get<ObjectSample>(m).state.bsa->action->places[1]);
  // The newest changes, brain and action, in order (seqs rising, none above seq).
  s.state.bsa->recent = {BossChange{5, BossBrain{3, true}}, BossChange{6, a}, BossChange{7, BossBrain{2, false}}};
  REQUIRE(decode(must_encode(s), m) == Error::none);
  CHECK(std::get<ObjectSample>(m) == s);
  const std::vector<BossChange> kept_recent = s.state.bsa->recent;
  for (const auto& recent : {std::vector<BossChange>{BossChange{6, BossBrain{}}, BossChange{6, BossBrain{}}},
                             std::vector<BossChange>{BossChange{8, BossBrain{}}},
                             std::vector<BossChange>{BossChange{0, BossBrain{}}},
                             std::vector<BossChange>(kMaxBossChanges + 1, BossChange{1, BossBrain{}})}) {
    Bytes refused;
    s.state.bsa->recent = recent;  // (in place: a copy of s made gcc 15 see the copy's vector as maybe uninitialized)
    CHECK(encode(s, refused) == Error::bad_value);
  }
  s.state.bsa->recent = kept_recent;
  // No bsa component: none after decoding (older senders).
  Message plain;
  REQUIRE(decode(must_encode(ObjectSample{0, test::kPlacedId, 3, {}}), plain) == Error::none);
  CHECK_FALSE(std::get<ObjectSample>(plain).state.bsa);
  // Refused: a place that is not finite.
  Bytes out;
  ObjectSample bad = s;
  bad.state.bsa->action->places[1] = Vec3{std::numeric_limits<float>::quiet_NaN(), 0.0f, 0.0f};
  CHECK(encode(bad, out) == Error::bad_value);
  CHECK(out.empty());
  // Refused on decode: a has-action byte other than 0 or 1, too many changes.
  ObjectSample plain_bsa{0, test::kPlacedId, 3, {}};
  plain_bsa.state.time = {5, 1};
  plain_bsa.state.bsa = BossBsa{1, 2, std::nullopt, {}};
  Bytes b = must_encode(plain_bsa);
  REQUIRE_GE(b.size(), 2u);
  b[b.size() - 2] = 2;  // (the has-action byte: seq, verb, has-action, count last)
  CHECK(decode_bytes(b) == Error::bad_value);
  b[b.size() - 2] = 0;
  b[b.size() - 1] = static_cast<std::uint8_t>(kMaxBossChanges + 1);  // (the count)
  CHECK(decode_bytes(b) == Error::bad_value);
}

TEST_CASE("player pose has its number, channel and layout") {
  CHECK(static_cast<int>(MessageType::player_pose) == 26);
  CHECK(channel_of(MessageType::player_pose) == kChannelPlayerSamples);
  CHECK_FALSE(allowed_on_channel(MessageType::player_pose, kChannelSession));
  CHECK(may_send(Sender::client, MessageType::player_pose));
  Message p = PlayerPose{0, {5, 6}, 9, {}};
  CHECK(check_received(p, Sender::client, kChannelPlayerSamples) == Error::none);
  CHECK(set_sender(p, 2));
  CHECK(sender_of(p) == 2);
  // The rotation as one u32 (protocol 26): w left out (3), the other three parts at 511 (0): identity.
  PoseBone bone{4, 0x10, std::uint32_t{0xDFF7FDFFu}, std::nullopt, std::array<std::int16_t, 3>{5, 6, 7}};
  const Bytes b = must_encode(PlayerPose{0, {5, 6}, 9, {bone}});
  // header, player, time 12, skeleton 4, count 2; bone 2, parts 1, flags 1, rotation 4, scale 6
  REQUIRE(b.size() == kHeaderSize + 1 + 12 + 4 + 2 + 4 + 4 + 6);
  CHECK(b[kHeaderSize + 19] == 4);     // the bone, little-endian
  CHECK(b[kHeaderSize + 21] == 0x05);  // rotation and scale
  CHECK(b[kHeaderSize + 22] == 0x10);  // flags
  CHECK(b[kHeaderSize + 23] == 0xff);  // the rotation, little-endian
  CHECK(b[kHeaderSize + 26] == 0xdf);
  CHECK(b[kHeaderSize + 27] == 5);     // then the scale
  Message back;
  REQUIRE(decode(b, back) == Error::none);
  CHECK(std::get<PlayerPose>(back).bones[0] == bone);
}

TEST_CASE("bad player poses are refused") {
  const auto bone = [](std::size_t n) {
    PoseBone b;
    b.bone = static_cast<std::uint16_t>(n);
    return b;
  };
  Bytes out;
  PlayerPose p;
  p.bones.resize(kMaxPoseBones + 1);
  for (std::size_t i = 0; i < p.bones.size(); ++i) p.bones[i].bone = static_cast<std::uint16_t>(i);
  CHECK(encode(p, out) == Error::bad_value);
  p.bones = {bone(2), bone(2)};  // not increasing
  CHECK(encode(p, out) == Error::bad_value);
  p.bones = {bone(kMaxPoseBones)};
  CHECK(encode(p, out) == Error::bad_value);
  p.bones = {bone(1)};
  // A rotation part of 1023 (never made: the top value is 1022) is refused, in each of the three places.
  for (const std::uint32_t bad : {0x3ffu, 0x3ffu << 10, 0x3ffu << 20, (3u << 30) | 0x3ffu}) {
    p.bones[0].rotation = bad;
    CHECK(encode(p, out) == Error::bad_value);
  }
  p.bones[0].rotation = (3u << 30) | (1022u << 20) | (1022u << 10) | 1022u;
  CHECK(encode(p, out) == Error::none);
  // ... and on decode.
  p.bones[0].rotation = 0x3feu;
  Bytes r32 = must_encode(p);
  r32[kHeaderSize + 23] = 0xff;
  Message m32;
  CHECK(decode(r32, m32) == Error::bad_value);
  // An unknown part bit is refused on decode.
  p.bones = {bone(1)};
  Bytes b = must_encode(p);
  b[kHeaderSize + 21] = 0x08;
  Message m;
  CHECK(decode(b, m) == Error::bad_value);
}

TEST_CASE("time of day has its number, channel and layout") {
  CHECK(static_cast<int>(MessageType::time_of_day) == 27);
  CHECK(channel_of(MessageType::time_of_day) == kChannelSession);
  CHECK_FALSE(allowed_on_channel(MessageType::time_of_day, kChannelPlayerSamples));
  CHECK(may_send(Sender::client, MessageType::time_of_day));
  CHECK(may_send(Sender::server, MessageType::time_of_day));
  Message t = TimeOfDay{0, 6 * 3600, time_of_day::jump};
  CHECK(check_received(t, Sender::client, kChannelSession) == Error::none);
  CHECK(set_sender(t, 2));
  CHECK(sender_of(t) == 2);
  const Bytes b = must_encode(TimeOfDay{0, 0x01020304 % kSecondsPerDay, 1});
  REQUIRE(b.size() == kHeaderSize + 1 + 4 + 1);
  Message back;
  REQUIRE(decode(b, back) == Error::none);
  CHECK(std::get<TimeOfDay>(back).seconds == 0x01020304 % kSecondsPerDay);
  // Issue 385: the test gate bit (protocol 24) goes through with the jump bit.
  const std::uint8_t both = time_of_day::jump | time_of_day::test_gate;
  REQUIRE(decode(must_encode(TimeOfDay{0, 0, both}), back) == Error::none);
  CHECK(std::get<TimeOfDay>(back).flags == both);
}

TEST_CASE("an ocarina note has its number, channel and layout") {
  CHECK(static_cast<int>(MessageType::ocarina_note) == 140);
  CHECK(channel_of(MessageType::ocarina_note) == kChannelSession);
  CHECK_FALSE(allowed_on_channel(MessageType::ocarina_note, kChannelPlayerSamples));
  CHECK(may_send(Sender::client, MessageType::ocarina_note));
  CHECK(may_send(Sender::server, MessageType::ocarina_note));
  Message n = OcarinaNote{0, 4};
  CHECK(check_received(n, Sender::client, kChannelSession) == Error::none);
  CHECK(set_sender(n, 3));
  CHECK(sender_of(n) == 3);
  const Bytes b = must_encode(OcarinaNote{0, kOcarinaNotes});
  REQUIRE(b.size() == kHeaderSize + 1 + 1);
  Message back;
  REQUIRE(decode(b, back) == Error::none);
  CHECK(std::get<OcarinaNote>(back).note == kOcarinaNotes);
  Bytes out;
  CHECK(encode(OcarinaNote{0, kOcarinaNotes + 1}, out) == Error::bad_value);
  CHECK(encode(OcarinaNote{17, 1}, out) == Error::bad_value);
  Bytes bad = must_encode(OcarinaNote{0, 1});
  bad[kHeaderSize + 1] = 20;  // past the last note
  Message m;
  CHECK(decode(bad, m) == Error::bad_value);
}

TEST_CASE("an ocarina sound has its number, channel and layout") {
  CHECK(static_cast<int>(MessageType::ocarina_sound) == 141);
  CHECK(channel_of(MessageType::ocarina_sound) == kChannelSession);
  CHECK_FALSE(allowed_on_channel(MessageType::ocarina_sound, kChannelPlayerSamples));
  CHECK(may_send(Sender::client, MessageType::ocarina_sound));
  CHECK(may_send(Sender::server, MessageType::ocarina_sound));
  Message n = OcarinaSound{0, 32, ocarina_sound::start, 7};
  CHECK(check_received(n, Sender::client, kChannelSession) == Error::none);
  CHECK(set_sender(n, 3));
  CHECK(sender_of(n) == 3);
  const Bytes b = must_encode(OcarinaSound{0, 43, ocarina_sound::stop, 255});
  REQUIRE(b.size() == kHeaderSize + 4);
  Message back;
  REQUIRE(decode(b, back) == Error::none);
  CHECK(std::get<OcarinaSound>(back) == OcarinaSound{0, 43, ocarina_sound::stop, 255});
  CHECK(decode(must_encode(OcarinaSound{0, 0, ocarina_sound::stop_all, 1}), back) == Error::none);
  Bytes out;
  CHECK(encode(OcarinaSound{0, 19, ocarina_sound::start, 0}, out) == Error::bad_value);   // a note: never
  CHECK(encode(OcarinaSound{0, 64, ocarina_sound::start, 0}, out) == Error::bad_value);
  CHECK(encode(OcarinaSound{0, 32, 0, 0}, out) == Error::bad_value);
  CHECK(encode(OcarinaSound{0, 32, 4, 0}, out) == Error::bad_value);
  CHECK(encode(OcarinaSound{0, 32, ocarina_sound::stop_all, 0}, out) == Error::bad_value);
  CHECK(encode(OcarinaSound{17, 32, ocarina_sound::start, 0}, out) == Error::bad_value);
  Bytes bad = must_encode(OcarinaSound{0, 32, ocarina_sound::start, 0});
  bad[kHeaderSize + 1] = 4;  // a note number
  Message m;
  CHECK(decode(bad, m) == Error::bad_value);
}

TEST_CASE("an ocarina sound is skipped by a build without it (no version bump)") {
  // A reader of protocol 21 as it was before OCARINA_SOUND: 141 was no type, so its dispatch reads the header and
  // gives unknown_type ("skip it", codec.hpp), and the session goes on (the next message reads normally).
  const Bytes b = must_encode(OcarinaSound{0, 32, ocarina_sound::start, 0});
  const auto type = static_cast<std::uint16_t>(b[0] | (b[1] << 8));
  CHECK(type == 141);
  const auto old_decode = [](const Bytes& bytes, Message& out) {
    if (bytes.size() < kHeaderSize) return Error::truncated;
    const auto t = static_cast<std::uint16_t>(bytes[0] | (bytes[1] << 8));
    if (t == 141) {
      const auto length = static_cast<std::size_t>(bytes[2] | (bytes[3] << 8));
      return length == bytes.size() - kHeaderSize ? Error::unknown_type : Error::truncated;
    }
    return decode(bytes, out);
  };
  Message old;
  CHECK(old_decode(b, old) == Error::unknown_type);
  CHECK(old_decode(must_encode(OcarinaNote{0, 4}), old) == Error::none);
  CHECK(std::get<OcarinaNote>(old).note == 4);
  // And this build skips a type in the Ocarina range it does not know yet (143, kept for the Ocarina).
  Bytes future;
  put_u16(future, 143);
  put_u16(future, 0);
  CHECK(decode_bytes(future) == Error::unknown_type);
}

TEST_CASE("a whisper has its number, channel, layout and refusals (protocol 26)") {
  CHECK(kProtocolVersion >= 26);
  CHECK(static_cast<int>(MessageType::whisper) == 650);
  CHECK(channel_of(MessageType::whisper) == kChannelSession);
  CHECK(allowed_on_channel(MessageType::whisper, kChannelSession));
  CHECK_FALSE(allowed_on_channel(MessageType::whisper, kChannelPlayerSamples));
  CHECK(may_send(Sender::client, MessageType::whisper));
  CHECK(may_send(Sender::server, MessageType::whisper));
  Message n = Whisper{0, 2, "hi"};
  CHECK(check_received(n, Sender::client, kChannelSession) == Error::none);
  CHECK(check_received(Whisper{1, 2, "hi"}, Sender::client, kChannelSession) == Error::wrong_sender);
  CHECK(check_received(Whisper{1, 2, "hi"}, Sender::server, kChannelSession) == Error::none);
  CHECK_FALSE(set_sender(n, 2));  // never to itself
  CHECK(set_sender(n, 3));
  CHECK(sender_of(n) == 3);
  CHECK(std::get<Whisper>(n).target == 2);  // the target kept
  const std::string longest(kMaxChatChars, 'a');
  for (const Whisper& m : {Whisper{0, 1, "x"}, Whisper{16, 1, "hello"}, Whisper{3, 16, longest}}) {
    const Bytes b = must_encode(m);
    REQUIRE(b.size() == kHeaderSize + 2 + 2 + m.text.size());
    Message back;
    REQUIRE(decode(b, back) == Error::none);
    CHECK(std::get<Whisper>(back) == m);
  }
  Bytes out;
  CHECK(encode(Whisper{0, 0, "x"}, out) == Error::bad_value);    // target 0
  CHECK(encode(Whisper{0, 17, "x"}, out) == Error::bad_value);   // target 17
  CHECK(encode(Whisper{4, 4, "x"}, out) == Error::bad_value);    // to the sender itself
  CHECK(encode(Whisper{17, 4, "x"}, out) == Error::bad_value);   // player 17
  CHECK(encode(Whisper{0, 4, ""}, out) == Error::bad_value);     // nothing said
  CHECK(encode(Whisper{0, 4, longest + "a"}, out) != Error::none);  // 201 characters
  Bytes self = must_encode(Whisper{3, 4, "x"});
  self[kHeaderSize + 1] = 3;  // the target made the sender
  Message m;
  CHECK(decode(self, m) == Error::bad_value);
  Bytes zero = must_encode(Whisper{3, 4, "x"});
  zero[kHeaderSize + 1] = 0;
  CHECK(decode(zero, m) == Error::bad_value);
}

TEST_CASE("an ocarina bend has its number, channel and layout") {
  CHECK(static_cast<int>(MessageType::ocarina_bend) == 142);
  CHECK(channel_of(MessageType::ocarina_bend) == kChannelSession);
  CHECK_FALSE(allowed_on_channel(MessageType::ocarina_bend, kChannelPlayerSamples));
  CHECK(may_send(Sender::client, MessageType::ocarina_bend));
  CHECK(may_send(Sender::server, MessageType::ocarina_bend));
  Message n = OcarinaBend{0, -5, 9};
  CHECK(check_received(n, Sender::client, kChannelSession) == Error::none);
  CHECK(set_sender(n, 3));
  CHECK(sender_of(n) == 3);
  for (const OcarinaBend& m : {OcarinaBend{3, -128, kOcarinaVibratoMost}, OcarinaBend{0, 127, 0}, OcarinaBend{16, 0, 0}}) {
    const Bytes b = must_encode(m);
    REQUIRE(b.size() == kHeaderSize + 3);
    Message back;
    REQUIRE(decode(b, back) == Error::none);
    CHECK(std::get<OcarinaBend>(back) == m);
  }
  Bytes out;
  CHECK(encode(OcarinaBend{0, 0, kOcarinaVibratoMost + 1}, out) == Error::bad_value);
  CHECK(encode(OcarinaBend{17, 0, 0}, out) == Error::bad_value);
  Bytes bad = must_encode(OcarinaBend{0, 0, 0});
  bad[kHeaderSize + 2] = 200;  // vibrato above 127
  Message m;
  CHECK(decode(bad, m) == Error::bad_value);
}

TEST_CASE("flag digest and its ask: numbers, channel, layout, checks (design-flag-heal-0142)") {
  CHECK(static_cast<int>(MessageType::flag_digest) == 640);
  CHECK(static_cast<int>(MessageType::flag_digest_ask) == 641);
  for (const MessageType t : {MessageType::flag_digest, MessageType::flag_digest_ask}) {
    CHECK(channel_of(t) == kChannelProgress);
    CHECK_FALSE(allowed_on_channel(t, kChannelSession));
    CHECK(may_send(Sender::client, t));
    CHECK(may_send(Sender::server, t));
  }
  FlagDigest d{0, 0xabcdef01u, 321, 0x10ull, {}};
  d.buckets[0] = 1;
  d.buckets[63] = 0xffffffffu;
  Message n = d;
  CHECK(check_received(n, Sender::client, kChannelProgress) == Error::none);
  CHECK(check_received(n, Sender::client, kChannelSession) == Error::wrong_channel);
  CHECK(set_sender(n, 4));
  CHECK(sender_of(n) == 4);
  const Bytes b = must_encode(n);
  CHECK(b.size() == kHeaderSize + 1 + 4 + 2 + 8 + 64 * 4);  // about 280 bytes (the design's size)
  Message back;
  REQUIRE(decode(b, back) == Error::none);
  d.player_number = 4;
  CHECK(std::get<FlagDigest>(back) == d);
  Bytes cut(b.begin(), b.end() - 1);
  cut[2] = static_cast<std::uint8_t>(cut.size() - kHeaderSize);
  cut[3] = 0;
  CHECK(decode(cut, back) != Error::none);

  Bytes out;
  CHECK(encode(FlagDigest{17, 0, 0, 0, {}}, out) == Error::bad_value);
  const Bytes a = must_encode(FlagDigestAsk{0, 7, {1, 2, 63}});
  CHECK(a.size() == kHeaderSize + 1 + 4 + 1 + 3);
  REQUIRE(decode(a, back) == Error::none);
  CHECK(std::get<FlagDigestAsk>(back) == FlagDigestAsk{0, 7, {1, 2, 63}});
  CHECK(encode(FlagDigestAsk{0, 7, {}}, out) == Error::bad_value);       // none asked
  CHECK(encode(FlagDigestAsk{0, 7, {64}}, out) == Error::bad_value);     // no such bucket
  CHECK(encode(FlagDigestAsk{0, 7, {3, 3}}, out) == Error::bad_value);   // twice
  Bytes bad = must_encode(FlagDigestAsk{0, 7, {1, 2}});
  bad[kHeaderSize + 7] = 1;  // the second bucket the same as the first
  CHECK(decode(bad, back) == Error::bad_value);
}

TEST_CASE("an ocarina bend is skipped by a build without it (no version bump)") {
  // A reader of the protocol as it was before OCARINA_BEND: 142 was no type, so its dispatch reads the header and gives
  // unknown_type ("skip it", codec.hpp), and the next message reads normally.
  const Bytes b = must_encode(OcarinaBend{0, 12, 3});
  const auto type = static_cast<std::uint16_t>(b[0] | (b[1] << 8));
  CHECK(type == 142);
  const auto old_decode = [](const Bytes& bytes, Message& out) {
    if (bytes.size() < kHeaderSize) return Error::truncated;
    const auto t = static_cast<std::uint16_t>(bytes[0] | (bytes[1] << 8));
    if (t == 142) {
      const auto length = static_cast<std::size_t>(bytes[2] | (bytes[3] << 8));
      return length == bytes.size() - kHeaderSize ? Error::unknown_type : Error::truncated;
    }
    return decode(bytes, out);
  };
  Message old;
  CHECK(old_decode(b, old) == Error::unknown_type);
  CHECK(old_decode(must_encode(OcarinaNote{0, 4}), old) == Error::none);
  CHECK(std::get<OcarinaNote>(old).note == 4);
}

TEST_CASE("a voice frame has its number, channel and layout") {
  CHECK(static_cast<int>(MessageType::voice_frame) == 420);
  CHECK(channel_of(MessageType::voice_frame) == kChannelVoice);
  CHECK(kChannelVoice < kChannelCount);
  CHECK_FALSE(allowed_on_channel(MessageType::voice_frame, kChannelPlayerSamples));
  CHECK(allowed_on_channel(MessageType::voice_frame, kChannelVoice));
  CHECK(may_send(Sender::client, MessageType::voice_frame));
  CHECK(may_send(Sender::server, MessageType::voice_frame));
  Message v = VoiceFrame{0, 9, 0, {1, 2, 3}};
  CHECK(check_received(v, Sender::client, kChannelVoice) == Error::none);
  CHECK(check_received(v, Sender::client, kChannelSession) == Error::wrong_channel);
  CHECK(set_sender(v, 2));
  CHECK(sender_of(v) == 2);
  const VoiceFrame full{0, 0xBEEF, 0, std::vector<std::uint8_t>(kMaxVoiceBytes, 0x5a)};
  const Bytes b = must_encode(full);
  REQUIRE(b.size() == kHeaderSize + 1 + 2 + 1 + kMaxVoiceBytes);
  Message back;
  REQUIRE(decode(b, back) == Error::none);
  CHECK(std::get<VoiceFrame>(back) == full);
  const Bytes e = must_encode(VoiceFrame{0, 3, voice::end, {}});
  REQUIRE(e.size() == kHeaderSize + 1 + 2 + 1);
  REQUIRE(decode(e, back) == Error::none);
  CHECK(std::get<VoiceFrame>(back).flags == voice::end);
  Bytes out;
  CHECK(encode(VoiceFrame{0, 1, 0, {}}, out) == Error::bad_value);  // audio with no bytes
  CHECK(encode(VoiceFrame{0, 1, voice::end, {1}}, out) == Error::bad_value);  // end with audio
  CHECK(encode(VoiceFrame{0, 1, 0x80, {1}}, out) == Error::bad_value);  // unknown flag
  CHECK(encode(VoiceFrame{0, 1, 0, std::vector<std::uint8_t>(kMaxVoiceBytes + 1, 0)}, out) ==
        Error::bad_value);
  CHECK(encode(VoiceFrame{200, 1, 0, {1}}, out) == Error::bad_value);
}

TEST_CASE("a Link sound has its number, channel and layout, and only the game's own names pass") {
  CHECK(static_cast<int>(MessageType::link_sound) == 500);
  CHECK(channel_of(MessageType::link_sound) == kChannelSession);
  CHECK_FALSE(allowed_on_channel(MessageType::link_sound, kChannelPlayerSamples));
  CHECK(may_send(Sender::client, MessageType::link_sound));
  CHECK(may_send(Sender::server, MessageType::link_sound));
  Message n = LinkSound{0, "Ocarina_D"};
  CHECK(check_received(n, Sender::client, kChannelSession) == Error::none);
  CHECK(set_sender(n, 16));
  CHECK(sender_of(n) == 16);
  const std::string longest(kMaxLinkSoundChars, 'a');
  const Bytes b = must_encode(LinkSound{0, longest});
  REQUIRE(b.size() == kHeaderSize + 1 + 2 + kMaxLinkSoundChars + 1);  // player, the name, piece (protocol 27)
  Message back;
  REQUIRE(decode(b, back) == Error::none);
  CHECK(std::get<LinkSound>(back).name == longest);
  CHECK(std::get<LinkSound>(back).piece == 0);
  // build-sync-net-lanes-0144 P3: her Navi's voice rides piece kLinkEffectNavi; any other piece is refused.
  const Bytes navi = must_encode(LinkSound{0, "Voice_LockOnEnemy_Hey", kLinkEffectNavi});
  REQUIRE(decode(navi, back) == Error::none);
  CHECK(std::get<LinkSound>(back) == LinkSound{0, "Voice_LockOnEnemy_Hey", kLinkEffectNavi});
  {
    Bytes o;
    CHECK(encode(LinkSound{0, "Ocarina_D", 1}, o) == Error::bad_value);
    CHECK(encode(LinkSound{0, "Ocarina_D", kLinkEffectNavi + 1}, o) == Error::bad_value);
    Bytes held = navi;
    held.back() = 1;  // a held piece has no sound user of its own
    Message m1;
    CHECK(decode(held, m1) == Error::bad_value);
    Bytes cut = navi;
    cut.pop_back();  // a build before protocol 27: no piece byte
    CHECK(decode(cut, m1) != Error::none);
  }
  Bytes out;
  CHECK(encode(LinkSound{0, ""}, out) == Error::bad_value);
  CHECK(encode(LinkSound{0, longest + "a"}, out) == Error::bad_value);
  CHECK(encode(LinkSound{0, "Pl Voice"}, out) == Error::bad_value);
  CHECK(encode(LinkSound{0, "a/b"}, out) == Error::bad_value);
  CHECK(encode(LinkSound{17, "Ocarina_D"}, out) == Error::bad_value);
  Bytes bad = must_encode(LinkSound{0, "Ocarina_D"});
  bad[kHeaderSize + 1 + 2] = '%';  // a name the game never has
  Message m;
  CHECK(decode(bad, m) == Error::bad_value);
}

TEST_CASE("a Link effect has its number, channel and layout, its end flag, and only the game's own keys pass") {
  CHECK(static_cast<int>(MessageType::link_effect) == 501);
  CHECK(channel_of(MessageType::link_effect) == kChannelSession);
  CHECK_FALSE(allowed_on_channel(MessageType::link_effect, kChannelPlayerSamples));
  CHECK(may_send(Sender::client, MessageType::link_effect));
  CHECK(may_send(Sender::server, MessageType::link_effect));
  Message n = LinkEffect{0, 0, "DinFire"};
  CHECK(check_received(n, Sender::client, kChannelSession) == Error::none);
  CHECK(set_sender(n, 16));
  CHECK(sender_of(n) == 16);
  const std::string longest(kMaxLinkSoundChars, 'a');
  const Bytes b = must_encode(LinkEffect{3, kLinkEffectEnd, longest});
  REQUIRE(b.size() == kHeaderSize + 1 + 1 + 1 + 2 + kMaxLinkSoundChars);  // player, flags, piece, the key
  Message back;
  REQUIRE(decode(b, back) == Error::none);
  CHECK(std::get<LinkEffect>(back) == LinkEffect{3, kLinkEffectEnd, longest});
  Bytes out;
  CHECK(encode(LinkEffect{0, 0, ""}, out) == Error::bad_value);
  CHECK(encode(LinkEffect{0, 0, longest + "a"}, out) == Error::bad_value);
  CHECK(encode(LinkEffect{0, 0, "Din Fire"}, out) == Error::bad_value);
  CHECK(encode(LinkEffect{0, 0x02, "DinFire"}, out) == Error::bad_value);  // a flag this build does not know
  CHECK(encode(LinkEffect{17, 0, "DinFire"}, out) == Error::bad_value);
  // A held piece's key (the sword trail on slot 0's sword: piece 1), round trip; past the last slot: refused.
  const Bytes p = must_encode(LinkEffect{2, 0, "Blur_Default", 1});
  Message pb;
  CHECK(decode(p, pb) == Error::none);
  CHECK(std::get<LinkEffect>(pb) == LinkEffect{2, 0, "Blur_Default", 1});
  CHECK(encode(LinkEffect{0, 0, "Blur_Default", kLinkEffectPieces}, out) == Error::none);
  // Row 316: piece kLinkEffectNavi (9) is the sender's own Navi's user; past it: refused.
  CHECK(kLinkEffectNavi == kLinkEffectPieces + 1);
  const Bytes nv = must_encode(LinkEffect{3, kLinkEffectEnd, "LockOn_St", kLinkEffectNavi});
  Message nb;
  CHECK(decode(nv, nb) == Error::none);
  CHECK(std::get<LinkEffect>(nb) == LinkEffect{3, kLinkEffectEnd, "LockOn_St", kLinkEffectNavi});
  CHECK(encode(LinkEffect{0, 0, "Blur_Default", kLinkEffectNavi + 1}, out) == Error::bad_value);
  Bytes bad = must_encode(LinkEffect{0, 0, "DinFire"});
  bad[kHeaderSize + 1] = 0x80;
  Message m;
  CHECK(decode(bad, m) == Error::bad_value);
}

TEST_CASE("an emote has its number, channel and layout, and only a known range of ids passes") {
  CHECK(static_cast<int>(MessageType::rogue_wave) == 503);
  CHECK(channel_of(MessageType::rogue_wave) == kChannelSession);
  CHECK_FALSE(ring_lane_of(MessageType::rogue_wave));
  {
    Bytes w;
    CHECK(encode(RogueWave{0, 0, 1, {}, {}}, w) == Error::bad_value);
    CHECK(encode(RogueWave{0, 1, 1, {kMaxWavePlace * 2, 0, 0}, {}}, w) == Error::bad_value);
    CHECK(encode(RogueWave{0, 1, 1, {}, {0, std::nanf(""), 0}}, w) == Error::bad_value);
  }
  CHECK(static_cast<int>(MessageType::emote) == 615);
  CHECK(channel_of(MessageType::emote) == kChannelSession);
  CHECK_FALSE(allowed_on_channel(MessageType::emote, kChannelPlayerSamples));
  CHECK(may_send(Sender::client, MessageType::emote));
  CHECK(may_send(Sender::server, MessageType::emote));
  Message n = Emote{0, 3};
  CHECK(check_received(n, Sender::client, kChannelSession) == Error::none);
  CHECK(set_sender(n, 7));
  CHECK(sender_of(n) == 7);
  const Bytes b = must_encode(Emote{7, kMaxEmoteId});
  REQUIRE(b.size() == kHeaderSize + 2);
  Message back;
  REQUIRE(decode(b, back) == Error::none);
  CHECK(std::get<Emote>(back) == Emote{7, kMaxEmoteId});
  Bytes out;
  CHECK(encode(Emote{0, 0}, out) == Error::bad_value);
  CHECK(encode(Emote{0, kMaxEmoteId + 1}, out) == Error::bad_value);
  CHECK(encode(Emote{17, 1}, out) == Error::bad_value);
}

TEST_CASE("a report offer has its number, channel and layout, and an id") {
  CHECK(static_cast<int>(MessageType::report_offer) == 675);
  CHECK(channel_of(MessageType::report_offer) == kChannelSession);
  CHECK_FALSE(allowed_on_channel(MessageType::report_offer, kChannelProgress));
  CHECK(may_send(Sender::client, MessageType::report_offer));
  CHECK(may_send(Sender::server, MessageType::report_offer));
  CHECK(type_name(675) == "REPORT_OFFER");
  ReportOffer o{0, {}};
  for (std::size_t i = 0; i < o.id.size(); ++i) o.id[i] = static_cast<std::uint8_t>(i);
  Message n = o;
  CHECK(check_received(n, Sender::client, kChannelSession) == Error::none);
  CHECK(check_received(n, Sender::server, kChannelSession) == Error::wrong_sender);
  CHECK(set_sender(n, 7));
  CHECK(sender_of(n) == 7);
  const Bytes b = must_encode(n);
  REQUIRE(b.size() == kHeaderSize + 17);
  Message back;
  REQUIRE(decode(b, back) == Error::none);
  CHECK(back == n);
  Bytes out;
  CHECK(encode(ReportOffer{0, {}}, out) == Error::bad_value);
  o.player_number = 17;
  CHECK(encode(o, out) == Error::bad_value);
}

TEST_CASE("a name change has its number, channel and layout, and holds a name") {
  CHECK(static_cast<int>(MessageType::player_name) == 630);
  CHECK(channel_of(MessageType::player_name) == kChannelSession);
  CHECK(may_send(Sender::client, MessageType::player_name));
  CHECK(may_send(Sender::server, MessageType::player_name));
  Message n = PlayerName{0, "Zelda"};
  CHECK(check_received(n, Sender::client, kChannelSession) == Error::none);
  CHECK(set_sender(n, 7));
  CHECK(sender_of(n) == 7);
  Message back;
  REQUIRE(decode(must_encode(PlayerName{16, "Zelda"}), back) == Error::none);
  CHECK(std::get<PlayerName>(back) == PlayerName{16, "Zelda"});
  Bytes out;
  CHECK(encode(PlayerName{0, ""}, out) != Error::none);
  CHECK(encode(PlayerName{0, std::string(kMaxNicknameChars + 1, 'a')}, out) != Error::none);
  CHECK(encode(PlayerName{17, "a"}, out) != Error::none);
}

TEST_CASE("a player's look has its number, channel and layout, each part once") {
  CHECK(static_cast<int>(MessageType::player_look) == 430);
  CHECK(channel_of(MessageType::player_look) == kChannelSession);
  CHECK_FALSE(allowed_on_channel(MessageType::player_look, kChannelPlayerSamples));
  CHECK(may_send(Sender::client, MessageType::player_look));
  CHECK(may_send(Sender::server, MessageType::player_look));
  Message n = PlayerLook{0, {{3, 0xE0C030}, {4, 0x20A040}}};
  CHECK(check_received(n, Sender::client, kChannelSession) == Error::none);
  CHECK(set_sender(n, 16));
  CHECK(sender_of(n) == 16);
  const Bytes b = must_encode(PlayerLook{2, {{3, 0xE0C030}, {4, 0x20A040}}});
  REQUIRE(b.size() == kHeaderSize + 2 + 2 * 4);
  CHECK(b[kHeaderSize + 2] == 3);
  CHECK(b[kHeaderSize + 3] == 0xE0);  // red, green, blue
  CHECK(b[kHeaderSize + 5] == 0x30);
  Message back;
  REQUIRE(decode(b, back) == Error::none);
  CHECK(std::get<PlayerLook>(back) == PlayerLook{2, {{3, 0xE0C030}, {4, 0x20A040}}});
  // every part number a build may grow to, once each
  PlayerLook all{0, {}};
  for (std::uint8_t i = 0; i < kMaxLookParts; ++i) all.parts.push_back({i, 0x010203u * i});
  REQUIRE(decode(must_encode(all), back) == Error::none);
  CHECK(std::get<PlayerLook>(back) == all);
  Bytes out;
  CHECK(encode(PlayerLook{0, {{3, 1}, {3, 2}}}, out) == Error::bad_value);   // a part twice
  CHECK(encode(PlayerLook{0, {{64, 1}}}, out) == Error::bad_value);          // past the numbers kept
  CHECK(encode(PlayerLook{0, {{1, 0x1000000}}}, out) == Error::bad_value);   // not 0xRRGGBB
  CHECK(encode(PlayerLook{17, {}}, out) == Error::bad_value);
  Bytes bad = must_encode(PlayerLook{0, {{3, 1}, {4, 2}}});
  bad[kHeaderSize + 2 + 4] = 3;  // the second part as the first
  Message m;
  CHECK(decode(bad, m) == Error::bad_value);
  Bytes cut = must_encode(PlayerLook{0, {{3, 1}}});
  cut.pop_back();
  CHECK(decode(cut, m) != Error::none);
}

TEST_CASE("bad times of day are refused") {
  Bytes out;
  CHECK(encode(TimeOfDay{0, kSecondsPerDay, 0}, out) == Error::bad_value);
  CHECK(encode(TimeOfDay{0, 10, 8}, out) == Error::bad_value);  // bit 2 is test_gate since PR #385
  CHECK(encode(TimeOfDay{0, 10, time_of_day::held}, out) == Error::none);  // clock-gate (protocol 25)
  CHECK(encode(TimeOfDay{0, 10, time_of_day::test_gate}, out) == Error::none);  // PR #385 (protocol 26)
  CHECK(encode(TimeOfDay{17, 10, 0}, out) == Error::bad_value);
  Bytes b = must_encode(TimeOfDay{0, 10, 0});
  b[kHeaderSize + 5] = 0x80;  // an unknown flag
  Message m;
  CHECK(decode(b, m) == Error::bad_value);
  b = must_encode(TimeOfDay{0, 10, 0});
  b[kHeaderSize + 4] = 0xff;  // seconds past one day
  CHECK(decode(b, m) == Error::bad_value);
}

TEST_CASE("object group has its number, channel and layout, only a client sends it") {
  CHECK(static_cast<int>(MessageType::object_group) == 29);
  CHECK(channel_of(MessageType::object_group) == kChannelOwnership);
  CHECK_FALSE(allowed_on_channel(MessageType::object_group, kChannelSession));
  CHECK(may_send(Sender::client, MessageType::object_group));
  CHECK_FALSE(may_send(Sender::server, MessageType::object_group));
  const ObjectId part{ObjectKind::placed, 0, 0x0102030405060708ull};
  const ObjectId boss{ObjectKind::made, 2, 9};
  const Message g = ObjectGroup{0, {{part, boss, object_group::boss}}};
  CHECK(check_received(g, Sender::client, kChannelOwnership) == Error::none);
  CHECK(check_received(g, Sender::server, kChannelOwnership) == Error::wrong_sender);
  const Bytes b = must_encode(g);
  // u8 player, u16 count, then member id, root id (10 bytes each), u8 flags.
  REQUIRE(b.size() == kHeaderSize + 3 + 21);
  CHECK(b[kHeaderSize + 1] == 1);
  CHECK(b[kHeaderSize + 3] == 0);      // member: placed
  CHECK(b[kHeaderSize + 5] == 0x08);   // its hash, little-endian
  CHECK(b[kHeaderSize + 13] == 1);     // root: made
  CHECK(b[kHeaderSize + 14] == 2);     // by player 2
  CHECK(b[kHeaderSize + 23] == object_group::boss);
  Message back;
  REQUIRE(decode(b, back) == Error::none);
  CHECK(back == g);
}

TEST_CASE("bad object groups are refused") {
  const ObjectId a{ObjectKind::placed, 0, 1};
  const ObjectId c{ObjectKind::placed, 0, 2};
  Bytes out;
  CHECK(encode(ObjectGroup{0, {}}, out) == Error::bad_value);                    // empty
  CHECK(encode(ObjectGroup{0, {{a, c, 0}, {a, a, 0}}}, out) == Error::bad_value);  // a member twice
  CHECK(encode(ObjectGroup{0, {{a, c, 4}}}, out) == Error::bad_value);           // an unknown flag
  Bytes own;
  // 6a: object_state::parts_join (bit 6) rides in the state byte and comes back on decode (protocol 25); an older
  // reader keeps the byte as it is (no check on the state's bits), so a protocol 24 server relays it and never joins.
  CHECK(kProtocolVersion >= 25);
  CHECK(object_state::parts_join == 0x40);
  {
    ObjectState js;
    js.time.server_time_us = 5;
    js.state = static_cast<std::uint8_t>(object_state::parts_join | object_state::attack_read);
    Message js_back;
    REQUIRE(decode(must_encode(ObjectSample{0, a, 3, js}), js_back) == Error::none);
    const auto* sample = std::get_if<ObjectSample>(&js_back);
    REQUIRE(sample != nullptr);
    CHECK(sample->state.state == js.state);
    js.state = object_state::attack_read;  // an older game: the bit never set
    REQUIRE(decode(must_encode(ObjectSample{0, a, 3, js}), js_back) == Error::none);
    CHECK((std::get<ObjectSample>(js_back).state.state.value_or(0) & object_state::parts_join) == 0);
  }
  // own_owner (SH5) is a bit a protocol 20 reader refuses with its whole message: it needs protocol 21.
  CHECK(kProtocolVersion >= 21);
  CHECK(encode(ObjectGroup{0, {{a, c, object_group::boss | object_group::own_owner}}}, own) == Error::none);  // SH5
  Message own_back;  // and the bit comes back on decode
  CHECK((decode(own, own_back) == Error::none &&
         own_back == Message{ObjectGroup{0, {{a, c, object_group::boss | object_group::own_owner}}}}));
  CHECK(encode(ObjectGroup{17, {{a, c, 0}}}, out) == Error::bad_value);
  CHECK(encode(ObjectGroup{0, {{a, ObjectId{ObjectKind::placed, 1, 2}, 0}}}, out) ==
        Error::bad_value);  // a placed id with a maker
  std::vector<ObjectGroupEntry> many;
  for (std::uint64_t i = 0; i <= kMaxGroupEntries; ++i) {
    many.push_back({ObjectId{ObjectKind::placed, 0, i}, c, 0});
  }
  CHECK(encode(ObjectGroup{0, many}, out) == Error::bad_value);
  many.pop_back();
  CHECK(encode(ObjectGroup{0, many}, out) == Error::none);
  CHECK(out.size() == kHeaderSize + 3 + 21 * kMaxGroupEntries);

  Message m;
  Bytes b = must_encode(ObjectGroup{0, {{a, c, 0}}});
  b[kHeaderSize + 23] = 0x80;  // an unknown flag
  CHECK(decode(b, m) == Error::bad_value);
  b = must_encode(ObjectGroup{0, {{a, c, 0}}});
  b[kHeaderSize + 1] = 2;  // two entries said, one sent
  CHECK(decode(b, m) == Error::truncated);
  b = must_encode(ObjectGroup{0, {{a, c, 0}}});
  b[kHeaderSize + 1] = 0;  // none said
  CHECK(decode(b, m) == Error::bad_value);
}

namespace {
GrassCut Cut() {
  GrassCut c;
  c.scene = "HyruleField_Child";
  c.position = {189.57f, 157.52f, 24.04f};
  c.radius = 0.525f;
  c.flags = 0x0c;
  const float nan = std::numeric_limits<float>::quiet_NaN();
  c.sweep = {Vec3{189.0f, 157.9f, 24.5f}, Vec3{190.1f, 157.6f, 23.8f}, Vec3{nan, nan, nan}};
  return c;
}
}  // namespace

TEST_CASE("grass cuts have their number, channel and layout") {
  CHECK(static_cast<int>(MessageType::grass_cut) == 28);
  CHECK(kProtocolVersion >= 8);  // grass came in 4; later versions keep its layout
  CHECK(channel_of(MessageType::grass_cut) == kChannelSession);
  CHECK_FALSE(allowed_on_channel(MessageType::grass_cut, kChannelPlayerSamples));
  CHECK(may_send(Sender::client, MessageType::grass_cut));
  CHECK(may_send(Sender::server, MessageType::grass_cut));
  Message g = Cut();
  CHECK(check_received(g, Sender::client, kChannelSession) == Error::none);
  CHECK(set_sender(g, 2));
  CHECK(sender_of(g) == 2);
  const Bytes b = must_encode(Cut());
  REQUIRE(b.size() == kHeaderSize + 1 + 2 + 17 + 12 + 4 + 1 + 36);
  Message back;
  REQUIRE(decode(b, back) == Error::none);
  CHECK(std::get<GrassCut>(back) == Cut());  // NaN comes back as NaN
  CHECK(std::isnan(std::get<GrassCut>(back).sweep[2][1]));
}

TEST_CASE("bad grass cuts are refused") {
  Bytes out;
  GrassCut c = Cut();
  c.scene.clear();
  CHECK(encode(c, out) == Error::bad_value);
  c = Cut();
  c.radius = 0.0f;
  CHECK(encode(c, out) == Error::bad_value);
  c.radius = kMaxGrassCutRadius * 2;
  CHECK(encode(c, out) == Error::bad_value);
  c = Cut();
  c.position[1] = std::numeric_limits<float>::quiet_NaN();
  CHECK(encode(c, out) == Error::bad_value);
  c = Cut();
  c.sweep[0][0] = std::numeric_limits<float>::infinity();
  CHECK(encode(c, out) == Error::bad_value);
  c = Cut();
  c.player_number = 17;
  CHECK(encode(c, out) == Error::bad_value);
}

namespace {
WorldBreak Broke() {
  WorldBreak b;
  b.scene = "KakarikoVillage_Child";
  b.hash = 0x8796851d6bbe37cull;
  b.position = {-16.6f, 30.7f, 4.0f};
  return b;
}
WorldMove Moved() {
  WorldMove v;
  v.scene = "ForestTemple";
  v.hash = 0x1122334455667788ull;
  v.time_us = 123'456'789;
  v.position = {1.0f, 2.0f, 3.0f};
  v.rotation = {0.0f, 0.70710678f, 0.0f, 0.70710678f};
  v.flags = world_move::carried;
  return v;
}
WorldPlace Rested() {
  WorldPlace p;
  p.scene = "ForestTemple";
  p.hash = 0x1122334455667788ull;
  p.position = {4.0f, 2.0f, 3.0f};
  return p;
}
}  // namespace

TEST_CASE("world messages have their numbers, channels and layouts") {
  CHECK(static_cast<int>(MessageType::world_break) == 32);
  CHECK(static_cast<int>(MessageType::world_move) == 33);
  CHECK(static_cast<int>(MessageType::world_place) == 34);
  CHECK(channel_of(MessageType::world_break) == kChannelSession);
  CHECK(channel_of(MessageType::world_place) == kChannelSession);
  CHECK(channel_of(MessageType::world_move) == kChannelObjectSamples);
  CHECK_FALSE(allowed_on_channel(MessageType::world_move, kChannelSession));
  CHECK_FALSE(allowed_on_channel(MessageType::world_break, kChannelObjectSamples));
  for (const Message& m : {Message{Broke()}, Message{Moved()}, Message{Rested()}}) {
    CHECK(may_send(Sender::client, type_of(m)));
    CHECK(may_send(Sender::server, type_of(m)));
    Message stamped = m;
    CHECK(check_received(m, Sender::client, channel_of(m)) == Error::none);
    CHECK(check_received(m, Sender::server, channel_of(m)) == Error::wrong_sender);
    CHECK(set_sender(stamped, 3));
    CHECK(sender_of(stamped) == 3);
    Message back;
    REQUIRE(decode(must_encode(stamped), back) == Error::none);
    CHECK(back == stamped);
  }
  CHECK(must_encode(Broke()).size() == kHeaderSize + 1 + 2 + 21 + 8 + 12 + 1);
  CHECK(must_encode(Moved()).size() == kHeaderSize + 1 + 2 + 12 + 8 + 8 + 12 + 16 + 1);
  CHECK(must_encode(Rested()).size() == kHeaderSize + 1 + 2 + 12 + 8 + 12 + 16);
}

TEST_CASE("bad world messages are refused") {
  Bytes out;
  WorldBreak b = Broke();
  b.hash = 0;
  CHECK(encode(b, out) == Error::bad_value);
  b.hash = ~std::uint64_t{0};
  CHECK(encode(b, out) == Error::bad_value);
  b = Broke();
  b.scene.clear();
  CHECK(encode(b, out) == Error::bad_value);
  b = Broke();
  b.flags = 4;
  CHECK(encode(b, out) == Error::bad_value);
  // A lock's break is kept, never restored: both bits at once are refused.
  b.flags = world_break::kept;
  Message kept_back;
  REQUIRE(decode(must_encode(Message{b}), kept_back) == Error::none);
  CHECK(std::get<WorldBreak>(kept_back).flags == world_break::kept);
  b.flags = world_break::kept | world_break::restored;
  CHECK(encode(b, out) == Error::bad_value);
  b = Broke();
  b.position[2] = std::numeric_limits<float>::infinity();
  CHECK(encode(b, out) == Error::bad_value);
  b = Broke();
  b.player_number = 17;
  CHECK(encode(b, out) == Error::bad_value);
  WorldMove v = Moved();
  v.rotation = {0.0f, 0.0f, 0.0f, 0.0f};
  CHECK(encode(v, out) == Error::bad_value);
  v = Moved();
  v.flags = 0x80;
  CHECK(encode(v, out) == Error::bad_value);
  WorldPlace p = Rested();
  p.rotation[0] = std::numeric_limits<float>::quiet_NaN();
  CHECK(encode(p, out) == Error::bad_value);
  p = Rested();
  p.hash = 0;
  CHECK(encode(p, out) == Error::bad_value);
  CHECK(out.empty());
}

TEST_CASE("a world hit has its number, channel and layout") {
  CHECK(static_cast<int>(MessageType::world_hit) == 35);
  WorldHit h;
  h.scene = "Kakariko";
  h.hash = 0x70;
  h.at = {1.0f, 2.0f, 3.0f};
  h.from = {1.5f, 2.0f, 4.0f};
  CHECK(channel_of(Message{h}) == kChannelSession);
  CHECK(check_received(Message{h}, Sender::client, kChannelSession) == Error::none);
  const Bytes b = must_encode(h);
  CHECK(b.size() == kHeaderSize + 1 + 2 + 8 + 8 + 12 + 12);
  Message back;
  REQUIRE(decode(b, back) == Error::none);
  CHECK(std::get<WorldHit>(back) == h);
  Bytes out;
  h.from[1] = std::numeric_limits<float>::infinity();
  CHECK(encode(h, out) == Error::bad_value);
  h.from[1] = 0.0f;
  h.hash = 0;
  CHECK(encode(h, out) == Error::bad_value);
}

TEST_CASE("the drop messages have their numbers, channel and layout") {
  CHECK(static_cast<int>(MessageType::drop_spawn) == 36);
  CHECK(static_cast<int>(MessageType::drop_take) == 37);
  CHECK(static_cast<int>(MessageType::drop_ask) == 38);
  for (const MessageType type :
       {MessageType::drop_spawn, MessageType::drop_take, MessageType::drop_ask}) {
    CHECK(channel_of(type) == kChannelOwnership);
    CHECK_FALSE(allowed_on_channel(type, kChannelSession));
    CHECK(may_send(Sender::client, type));
    CHECK(may_send(Sender::server, type));
  }
  const ObjectId id{ObjectKind::made, 2, 7};
  Message spawn = DropSpawn{0, id, "Graveyard", "Obj_Heart", {1.0f, 2.0f, 3.0f}, 99, drop_spawn::owned};
  CHECK(check_received(spawn, Sender::client, kChannelOwnership) == Error::none);
  CHECK(set_sender(spawn, 2));
  CHECK(sender_of(spawn) == 2);
  const Bytes b = must_encode(spawn);
  // player, id, two strings, position, time, flags
  REQUIRE(b.size() == kHeaderSize + 1 + 10 + (2 + 9) + (2 + 9) + 12 + 8 + 1);
  Message back;
  REQUIRE(decode(b, back) == Error::none);
  CHECK(back == spawn);
  CHECK(must_encode(DropTake{0, id, DropTakeReason::gone}).size() == kHeaderSize + 1 + 10 + 1);
  // A placed drop's take (a bush's loot, protocol 10): the placement hash.
  const Message placed_take = DropTake{0, ObjectId{ObjectKind::placed, 0, 0x3e4fb463e9948383ULL},
                                       DropTakeReason::picked_up};
  REQUIRE(decode(must_encode(placed_take), back) == Error::none);
  CHECK(back == placed_take);
  CHECK(must_encode(DropAsk{0, "Graveyard"}).size() == kHeaderSize + 1 + 2 + 9);
}

TEST_CASE("a sourced drop names the thing that left it (design-drop-owner-roll-0142 P1, protocol 27)") {
  CHECK(kProtocolVersion >= 27);
  const ObjectId id{ObjectKind::made, 2, 7};
  DropSpawn s{0, id, "Graveyard", "Obj_Rupee_Blue", {1.0f, 2.0f, 3.0f}, 99, drop_spawn::sourced};
  s.source = ObjectId{ObjectKind::placed, 0, 0x1234};
  const Bytes b = must_encode(s);
  CHECK(b.size() == kHeaderSize + 1 + 10 + (2 + 9) + (2 + 14) + 12 + 8 + 1 + 10);
  Message back;
  REQUIRE(decode(b, back) == Error::none);
  CHECK(std::get<DropSpawn>(back) == s);
  Bytes out;
  s.source = ObjectId{ObjectKind::placed, 3, 0x1234};  // a placed id with a maker: refused
  CHECK(encode(s, out) == Error::bad_value);
  s.flags = 1u << 3;  // still no other bit
  CHECK(encode(s, out) == Error::bad_value);
}

TEST_CASE("bad drop messages are refused") {
  const ObjectId made{ObjectKind::made, 2, 7};
  const ObjectId placed{ObjectKind::placed, 0, 7};
  Bytes out;
  CHECK(encode(DropSpawn{0, placed, "s", "Obj_Heart", {}, 0, 0}, out) == Error::bad_value);
  CHECK(encode(DropSpawn{0, made, "", "Obj_Heart", {}, 0, 0}, out) == Error::bad_value);
  CHECK(encode(DropSpawn{0, made, "s", "", {}, 0, 0}, out) == Error::bad_value);
  CHECK(encode(DropSpawn{0, made, "s", "Obj_Heart", {}, 0, 8}, out) == Error::bad_value);  // bit 2 is sourced since 27
  CHECK(encode(DropSpawn{0, made, "s", "Obj_Heart", {std::numeric_limits<float>::infinity(), 0, 0}, 0, 0},
               out) == Error::bad_value);
  CHECK(encode(DropSpawn{17, made, "s", "Obj_Heart", {}, 0, 0}, out) == Error::bad_value);
  CHECK(encode(DropTake{0, ObjectId{ObjectKind::placed, 1, 7}, DropTakeReason::gone}, out) ==
        Error::bad_value);
  CHECK(encode(DropTake{0, made, static_cast<DropTakeReason>(2)}, out) == Error::bad_value);
  CHECK(encode(DropAsk{0, ""}, out) == Error::bad_value);
  Message m;
  Bytes b = must_encode(DropTake{0, made, DropTakeReason::gone});
  b.back() = 2;  // an unknown reason
  CHECK(decode(b, m) == Error::bad_value);
  b = must_encode(DropSpawn{0, made, "s", "Obj_Heart", {}, 0, 0});
  b.back() = 0x80;  // an unknown flag
  CHECK(decode(b, m) == Error::bad_value);
  b = must_encode(DropAsk{0, "s"});
  b.push_back(0);
  CHECK(decode(b, m) != Error::none);
}

TEST_CASE("boss room messages have their number, channel and layout") {
  CHECK(static_cast<int>(MessageType::boss_room) == 50);
  CHECK(channel_of(MessageType::boss_room) == kChannelSession);
  CHECK_FALSE(allowed_on_channel(MessageType::boss_room, kChannelOwnership));
  CHECK(may_send(Sender::client, MessageType::boss_room));
  CHECK(may_send(Sender::server, MessageType::boss_room));
  Message m = BossRoom{0, "ForestTemple", 3, BossState::intro_end};
  CHECK(check_received(m, Sender::client, kChannelSession) == Error::none);
  CHECK(set_sender(m, 2));
  CHECK(sender_of(m) == 2);
  const Bytes b = must_encode(m);
  REQUIRE(b.size() == kHeaderSize + 1 + (2 + 12) + 1 + 1);
  Message back;
  REQUIRE(decode(b, back) == Error::none);
  CHECK(back == m);
}

TEST_CASE("bad boss room messages are refused") {
  Bytes out;
  CHECK(encode(BossRoom{0, "", 0, BossState::in_room}, out) == Error::bad_value);
  CHECK(encode(BossRoom{0, "s", kMaxBossRoom + 1, BossState::in_room}, out) == Error::bad_value);
  CHECK(encode(BossRoom{0, "s", 0, static_cast<BossState>(0)}, out) == Error::bad_value);
  CHECK(encode(BossRoom{0, "s", 0, static_cast<BossState>(6)}, out) == Error::bad_value);
  CHECK(encode(BossRoom{17, "s", 0, BossState::left}, out) == Error::bad_value);
  Message m;
  Bytes b = must_encode(BossRoom{0, "s", 0, BossState::defeated});
  b.back() = 6;  // an unknown state
  CHECK(decode(b, m) == Error::bad_value);
  b = must_encode(BossRoom{0, "s", 0, BossState::defeated});
  b[b.size() - 2] = kMaxBossRoom + 1;
  CHECK(decode(b, m) == Error::bad_value);
}

TEST_CASE("flag reset: type 135, progress channel, both ways, the same entries as flag state") {
  CHECK(static_cast<int>(MessageType::flag_reset) == 135);
  CHECK(channel_of(MessageType::flag_reset) == kChannelProgress);
  CHECK(allowed_on_channel(MessageType::flag_reset, kChannelProgress));
  CHECK_FALSE(allowed_on_channel(MessageType::flag_reset, kChannelSession));
  CHECK(may_send(Sender::client, MessageType::flag_reset));
  CHECK(may_send(Sender::server, MessageType::flag_reset));
  const FlagEntry zero{FlagKey(0x1234u, std::uint16_t{0}), FlagKind::boolean, 0};
  Message m = FlagReset{2, {zero}};
  std::vector<std::uint8_t> out;
  REQUIRE(encode(m, out) == Error::none);
  Message back;
  REQUIRE(decode(out, back) == Error::none);
  CHECK(back == m);
  CHECK(type_of(back) == MessageType::flag_reset);
  CHECK(encode(FlagReset{0, {}}, out) == Error::bad_value);  // at least one entry
  const FlagEntry delta{FlagKey(0x1234u, std::uint16_t{0}), FlagKind::count_delta, 1};
  CHECK(encode(FlagReset{0, {delta}}, out) == Error::bad_value);  // totals only
  // design-reset-fence-seq-0144 (protocol 27): the server's load number goes with it, after the player field.
  m = FlagReset{1, {zero}, 0x01020304u};
  out.clear();
  REQUIRE(encode(m, out) == Error::none);
  REQUIRE(decode(out, back) == Error::none);
  CHECK(std::get<FlagReset>(back).load == 0x01020304u);
  CHECK(back == m);
}

TEST_CASE("flag load: type 136, progress channel, both ways, room and load number") {
  CHECK(static_cast<int>(MessageType::flag_load) == 136);
  CHECK(kProtocolVersion >= 27);
  CHECK(channel_of(MessageType::flag_load) == kChannelProgress);
  CHECK(allowed_on_channel(MessageType::flag_load, kChannelProgress));
  CHECK_FALSE(allowed_on_channel(MessageType::flag_load, kChannelSession));
  CHECK(may_send(Sender::client, MessageType::flag_load));
  CHECK(may_send(Sender::server, MessageType::flag_load));
  CHECK(type_name(static_cast<std::uint16_t>(MessageType::flag_load)) == "FLAG_LOAD");
  const Message m = FlagLoad{0xdeadbeefu, 42};
  std::vector<std::uint8_t> out;
  REQUIRE(encode(m, out) == Error::none);
  Message back;
  REQUIRE(decode(out, back) == Error::none);
  CHECK(back == m);
  CHECK(type_of(back) == MessageType::flag_load);
  out.pop_back();  // 8 bytes of body, no fewer
  CHECK(decode(out, back) != Error::none);
}

TEST_CASE("flag delta and its ack: types 137 and 138, progress channel, one count change with its numbers") {
  CHECK(static_cast<int>(MessageType::flag_delta) == 137);
  CHECK(static_cast<int>(MessageType::flag_delta_ack) == 138);
  for (const MessageType t : {MessageType::flag_delta, MessageType::flag_delta_ack}) {
    CHECK(channel_of(t) == kChannelProgress);
    CHECK(allowed_on_channel(t, kChannelProgress));
    CHECK_FALSE(allowed_on_channel(t, kChannelSession));
    CHECK(may_send(Sender::client, t));
    CHECK(may_send(Sender::server, t));
  }
  CHECK(type_name(137) == "FLAG_DELTA");
  CHECK(type_name(138) == "FLAG_DELTA_ACK");
  const FlagEntry up{7, 0, FlagKind::count_delta, 1};
  const FlagEntry total{7, 0, FlagKind::int32, 3};
  std::vector<std::uint8_t> out;
  CHECK(encode(Message{FlagDelta{0, 1, 1, 0, up}}, out) == Error::none);
  CHECK(encode(Message{FlagDelta{0, 0, 1, 0, up}}, out) != Error::none);     // no stream
  CHECK(encode(Message{FlagDelta{0, 1, 0, 0, up}}, out) != Error::none);     // no number
  CHECK(encode(Message{FlagDelta{0, 1, 1, 0, total}}, out) != Error::none);  // a value is no change
  CHECK(encode(Message{FlagDelta{0, 1, 1, 0, FlagEntry{7, 0, FlagKind::count_delta, 0}}}, out) != Error::none);
  CHECK(encode(Message{FlagDeltaAck{1, 1, 1, total}}, out) == Error::none);
  CHECK(encode(Message{FlagDeltaAck{0, 1, 1, total}}, out) != Error::none);  // for nobody
  CHECK(encode(Message{FlagDeltaAck{1, 1, 1, up}}, out) != Error::none);     // a change is no total
  CHECK(encode(Message{FlagDeltaAck{1, 1, 1, FlagEntry{7, 0, FlagKind::boolean, 1}}}, out) != Error::none);
}

TEST_CASE("save ask and save part: types 206 and 207, session channel, both ways, parts checked") {
  CHECK(static_cast<int>(MessageType::save_ask) == 206);
  CHECK(static_cast<int>(MessageType::save_part) == 207);
  CHECK(channel_of(MessageType::save_part) == kChannelSession);
  CHECK(allowed_on_channel(MessageType::save_ask, kChannelSession));
  CHECK_FALSE(allowed_on_channel(MessageType::save_part, kChannelProgress));
  CHECK(may_send(Sender::client, MessageType::save_part));
  CHECK(may_send(Sender::server, MessageType::save_ask));

  CHECK(save_part_count(0) == 0);
  CHECK(save_part_count(1) == 1);
  CHECK(save_part_count(kMaxSavePart) == 1);
  CHECK(save_part_count(kMaxSavePart + 1) == 2);
  CHECK(save_part_count(kMaxSaveBytes) == kMaxSaveParts);
  CHECK(save_part_count(kMaxSaveBytes + 1) == 0);
  CHECK(save_part_size(kMaxSavePart + 5, 0) == kMaxSavePart);
  CHECK(save_part_size(kMaxSavePart + 5, 1) == 5);
  CHECK(save_part_size(kMaxSavePart + 5, 2) == 0);

  Message back;
  Message ask = SaveAsk{3};
  REQUIRE(decode(must_encode(ask), back) == Error::none);
  CHECK(back == ask);

  SavePart p;
  p.player_number = 1;
  p.to_player = 2;
  p.transfer_id = 0xABCDEF01u;
  p.reason = SaveReason::join;
  p.total_size = kMaxSavePart + 5;
  p.crc32 = 0xDEADBEEFu;
  p.index = 1;
  p.count = 2;
  p.data = {1, 2, 3, 4, 5};
  Message m = p;
  REQUIRE(decode(must_encode(m), back) == Error::none);
  CHECK(back == m);
  CHECK(type_of(back) == MessageType::save_part);

  Bytes out;
  SavePart bad = p;
  bad.data.push_back(6);  // the last part is 5 bytes
  CHECK(encode(bad, out) == Error::bad_value);
  bad = p;
  bad.count = 3;  // the size has 2 parts
  CHECK(encode(bad, out) == Error::bad_value);
  bad = p;
  bad.to_player = 0;  // a join answer goes to the one who asked
  CHECK(encode(bad, out) == Error::bad_value);
  bad.reason = SaveReason::host_load;  // a reload goes to everyone
  CHECK(encode(bad, out) == Error::none);
  bad = p;
  bad.total_size = kMaxSaveBytes + 1;
  CHECK(encode(bad, out) == Error::bad_value);
  Bytes b = must_encode(m);
  b.pop_back();  // one byte short
  CHECK(decode(b, back) != Error::none);
}

TEST_CASE("save offer: types 208 and 209, and a save part with reason offered has one receiver") {
  CHECK(static_cast<int>(MessageType::save_offer) == 208);
  CHECK(static_cast<int>(MessageType::save_offer_answer) == 209);
  for (const MessageType type : {MessageType::save_offer, MessageType::save_offer_answer}) {
    CHECK(channel_of(type) == kChannelSession);
    CHECK(allowed_on_channel(type, kChannelSession));
    CHECK_FALSE(allowed_on_channel(type, kChannelProgress));
    CHECK(may_send(Sender::client, type));
    CHECK(may_send(Sender::server, type));
  }
  CHECK(type_name(208) == "SAVE_OFFER");
  CHECK(type_name(209) == "SAVE_OFFER_ANSWER");

  Message back;
  Bytes out;
  const SaveOffer offer{2, 7, 0x0123456789abcdefull, 7200, 170'000, 0xDEADBEEFu, 0x1234u, true};
  REQUIRE(decode(must_encode(offer), back) == Error::none);
  CHECK(back == Message{offer});
  Message relayed = SaveOffer{0, 7, 1, 0, 1, 0, 0, false};
  CHECK(set_sender(relayed, 3));
  CHECK(std::get<SaveOffer>(relayed).player_number == 3);
  SaveOffer bad = offer;
  bad.total_size = 0;
  CHECK(encode(bad, out) == Error::bad_value);
  bad.total_size = kMaxSaveBytes + 1;
  CHECK(encode(bad, out) == Error::bad_value);
  bad = offer;
  bad.offer_id = 0;
  CHECK(encode(bad, out) == Error::bad_value);
  bad = offer;
  bad.game_id = 0;
  CHECK(encode(bad, out) == Error::bad_value);
  Bytes b = must_encode(offer);
  b.back() = 2;  // gold_own: 0 or 1
  CHECK(decode(b, back) == Error::bad_value);
  b.back() = 0;
  b[b.size() - 2] = 2;  // led: 0 or 1
  CHECK(decode(b, back) == Error::bad_value);
  b.pop_back();
  CHECK(decode(b, back) != Error::none);

  const SaveOfferAnswer answer{2, 7, SaveAnswer::take};
  REQUIRE(decode(must_encode(answer), back) == Error::none);
  CHECK(back == Message{answer});
  CHECK(encode(SaveOfferAnswer{0, 7, SaveAnswer::take}, out) == Error::bad_value);
  CHECK(encode(SaveOfferAnswer{2, 0, SaveAnswer::take}, out) == Error::bad_value);
  CHECK(encode(SaveOfferAnswer{2, 7, static_cast<SaveAnswer>(3)}, out) == Error::bad_value);

  SavePart part;
  part.to_player = 1;
  part.reason = SaveReason::offered;
  part.total_size = 3;
  part.data = {1, 2, 3};
  REQUIRE(decode(must_encode(part), back) == Error::none);
  CHECK(back == Message{part});
  part.to_player = 0;
  CHECK(encode(part, out) == Error::bad_value);
  part.to_player = 1;
  part.reason = static_cast<SaveReason>(4);
  CHECK(encode(part, out) == Error::bad_value);
}

TEST_CASE("player life: type 251, session channel, quarter hearts, both ways") {
  CHECK(static_cast<int>(MessageType::player_life) == 251);
  CHECK(channel_of(MessageType::player_life) == kChannelSession);
  CHECK(allowed_on_channel(MessageType::player_life, kChannelSession));
  CHECK_FALSE(allowed_on_channel(MessageType::player_life, kChannelPlayerSamples));
  CHECK(may_send(Sender::client, MessageType::player_life));
  CHECK(may_send(Sender::server, MessageType::player_life));

  Message back;
  Message m = PlayerLife{2, 13, 20};
  const Bytes b = must_encode(m);
  CHECK(b.size() == 4 + 5);  // type, length, then u8 player, u16 life, u16 max
  REQUIRE(decode(b, back) == Error::none);
  CHECK(back == m);
  CHECK(type_of(back) == MessageType::player_life);
  CHECK(sender_of(back) == std::optional<std::uint8_t>{2});
  CHECK(check_received(Message{PlayerLife{0, 4, 12}}, Sender::client, kChannelSession) == Error::none);
  CHECK(check_received(Message{PlayerLife{3, 4, 12}}, Sender::client, kChannelSession) == Error::wrong_sender);

  Bytes out;
  CHECK(encode(PlayerLife{0, 0, kMaxLifeQuarters + 1}, out) == Error::bad_value);
  CHECK(encode(PlayerLife{17, 4, 12}, out) == Error::bad_value);
  Bytes short_one = b;
  short_one.pop_back();
  CHECK(decode(short_one, back) != Error::none);
}

TEST_CASE("party wait mode: type 560, protocol 19, the session channel, both sides, two bytes") {
  CHECK(kProtocolVersion >= 19);  // party-wait-298's bump (PARTY_WAIT_MODE); 20 is row 447's (long setting values)
  CHECK(static_cast<int>(MessageType::party_wait_mode) == 560);
  CHECK(channel_of(MessageType::party_wait_mode) == kChannelSession);
  CHECK_FALSE(allowed_on_channel(MessageType::party_wait_mode, kChannelOwnership));
  CHECK(may_send(Sender::client, MessageType::party_wait_mode));
  CHECK(may_send(Sender::server, MessageType::party_wait_mode));
  Message mode = PartyWaitMode{2, true};
  Bytes b = must_encode(mode);
  REQUIRE(b.size() == kHeaderSize + 2);
  Message back;
  REQUIRE(decode(b, back) == Error::none);
  CHECK(back == mode);
  Bytes bad = b;
  bad.back() = 2;  // a mode other than 0 or 1
  CHECK(decode(bad, back) != Error::none);
  CHECK(encode(PartyWaitMode{kMaxPlayers + 1, true}, b) == Error::bad_value);
}

TEST_CASE("pvp messages: types 241 to 243, mode on the session channel, hits and hurts on ownership") {
  CHECK(static_cast<int>(MessageType::pvp_mode) == 241);
  CHECK(static_cast<int>(MessageType::pvp_hit) == 242);
  CHECK(static_cast<int>(MessageType::pvp_hurt) == 243);
  CHECK(channel_of(MessageType::pvp_mode) == kChannelSession);
  CHECK(channel_of(MessageType::pvp_hit) == kChannelOwnership);
  CHECK(channel_of(MessageType::pvp_hurt) == kChannelOwnership);
  CHECK_FALSE(allowed_on_channel(MessageType::pvp_hit, kChannelSession));
  CHECK_FALSE(allowed_on_channel(MessageType::pvp_mode, kChannelOwnership));
  for (const auto t : {MessageType::pvp_mode, MessageType::pvp_hit, MessageType::pvp_hurt}) {
    CHECK(may_send(Sender::client, t));
    CHECK(may_send(Sender::server, t));
  }

  Message mode = PvpMode{0, true};
  CHECK_FALSE(sender_of(mode));  // no player field: the server says who set it
  Bytes b = must_encode(mode);
  REQUIRE(b.size() == kHeaderSize + 2);
  Message back;
  REQUIRE(decode(b, back) == Error::none);
  CHECK(back == mode);

  Message hit = PvpHit{0, 2, static_cast<std::uint8_t>(DamageCause::sword), 4, {1, 2, 3}, {4, 5, 6}};
  CHECK(check_received(hit, Sender::client, kChannelOwnership) == Error::none);
  CHECK_FALSE(set_sender(hit, 2));  // nobody hits themselves
  CHECK(set_sender(hit, 1));
  CHECK(sender_of(hit) == 1);
  b = must_encode(hit);
  REQUIRE(b.size() == kHeaderSize + 3 + 4 + 24);
  REQUIRE(decode(b, back) == Error::none);
  CHECK(back == hit);

  Message hurt = PvpHurt{0, 1, 4, 8, pvp_hurt::died};
  CHECK_FALSE(set_sender(hurt, 1));
  CHECK(set_sender(hurt, 3));
  b = must_encode(hurt);
  REQUIRE(b.size() == kHeaderSize + 2 + 8 + 1);
  REQUIRE(decode(b, back) == Error::none);
  CHECK(back == hurt);
}

TEST_CASE("down but not out: types 470 to 472, mode and state on the session channel, revive on ownership") {
  CHECK(static_cast<int>(MessageType::dbno_mode) == 470);
  CHECK(static_cast<int>(MessageType::dbno_state) == 471);
  CHECK(static_cast<int>(MessageType::dbno_revive) == 472);
  CHECK(channel_of(MessageType::dbno_mode) == kChannelSession);
  CHECK(channel_of(MessageType::dbno_state) == kChannelSession);
  CHECK(channel_of(MessageType::dbno_revive) == kChannelOwnership);
  CHECK_FALSE(allowed_on_channel(MessageType::dbno_revive, kChannelSession));
  CHECK_FALSE(allowed_on_channel(MessageType::dbno_state, kChannelOwnership));
  CHECK_FALSE(allowed_on_channel(MessageType::dbno_mode, kChannelPlayerSamples));
  for (const auto t : {MessageType::dbno_mode, MessageType::dbno_state, MessageType::dbno_revive}) {
    CHECK(may_send(Sender::client, t));
    CHECK(may_send(Sender::server, t));
  }

  // The defaults are the ones a server starts with: on, 45 s, 5 s (row 174), three hearts.
  Message mode = DbnoMode{};
  CHECK(std::get<DbnoMode>(mode) == DbnoMode{0, true, 45, 50, 12, 25});  // 25: boss fights grow the hold (protocol 26)
  CHECK_FALSE(sender_of(mode));  // no player field: the server says who set it
  Bytes b = must_encode(mode);
  REQUIRE(b.size() == kHeaderSize + 6);
  Message back;
  REQUIRE(decode(b, back) == Error::none);
  CHECK(back == mode);

  Message state = DbnoStatus{0, DbnoState::downed, 123, 2, 200, 63};
  CHECK(check_received(state, Sender::client, kChannelSession) == Error::none);
  CHECK_FALSE(set_sender(state, 2));  // nobody revives themselves
  CHECK(set_sender(state, 1));
  CHECK(sender_of(state) == 1);
  CHECK(check_received(state, Sender::client, kChannelSession) == Error::wrong_sender);
  CHECK(check_received(state, Sender::server, kChannelSession) == Error::none);
  b = must_encode(state);
  REQUIRE(b.size() == kHeaderSize + 7);
  REQUIRE(decode(b, back) == Error::none);
  CHECK(back == state);

  Message revive = DbnoRevive{0, 2, true};
  CHECK(check_received(revive, Sender::client, kChannelOwnership) == Error::none);
  CHECK_FALSE(set_sender(revive, 2));
  CHECK(set_sender(revive, 3));
  b = must_encode(revive);
  REQUIRE(b.size() == kHeaderSize + 3);
  REQUIRE(decode(b, back) == Error::none);
  CHECK(back == revive);
}

TEST_CASE("bad down but not out messages are refused") {
  Bytes out;
  CHECK(encode(DbnoMode{kMaxPlayers + 1, true, 45, 30, 12}, out) == Error::bad_value);
  CHECK(encode(DbnoMode{0, true, kDbnoMinBleedS - 1, 30, 12}, out) == Error::bad_value);
  CHECK(encode(DbnoMode{0, true, kDbnoMaxBleedS + 1, 30, 12}, out) == Error::bad_value);
  CHECK(encode(DbnoMode{0, true, 45, kDbnoMinReviveTenths - 1, 12}, out) == Error::bad_value);
  CHECK(encode(DbnoMode{0, true, 45, kDbnoMaxReviveTenths + 1, 12}, out) == Error::bad_value);
  CHECK(encode(DbnoMode{0, true, 45, 30, 0}, out) == Error::bad_value);
  CHECK(encode(DbnoMode{0, true, 45, 30, kDbnoMaxReviveLife + 1}, out) == Error::bad_value);
  // Off still carries rules within the limits, so turning it on again needs no second message.
  CHECK(encode(DbnoMode{0, false, 0, 30, 12}, out) == Error::bad_value);
  CHECK(encode(DbnoMode{0, true, 45, 30, 12, kDbnoMaxBossGrow + 1}, out) == Error::bad_value);  // protocol 26

  CHECK(encode(DbnoStatus{kMaxPlayers + 1, DbnoState::up, 0, 0, 0}, out) == Error::bad_value);
  CHECK(encode(DbnoStatus{0, static_cast<DbnoState>(4), 0, 0, 0}, out) == Error::bad_value);
  CHECK(encode(DbnoStatus{0, DbnoState::spectating, 0, 2, 0}, out) == Error::bad_value);  // a reviver while spectating
  CHECK(encode(DbnoStatus{0, DbnoState::downed, kDbnoMaxLeftTenths + 1, 0, 0, 50}, out) == Error::bad_value);
  CHECK(encode(DbnoStatus{0, DbnoState::up, 1, 0, 0}, out) == Error::bad_value);      // time left while up
  CHECK(encode(DbnoStatus{0, DbnoState::out, 0, 2, 0}, out) == Error::bad_value);     // a reviver while out
  CHECK(encode(DbnoStatus{0, DbnoState::downed, 10, 0, 9, 50}, out) == Error::bad_value); // progress, nobody reviving
  CHECK(encode(DbnoStatus{2, DbnoState::downed, 10, 2, 9, 50}, out) == Error::bad_value); // itself
  CHECK(encode(DbnoStatus{0, DbnoState::downed, 10, kMaxPlayers + 1, 9, 50}, out) == Error::bad_value);
  // Protocol 26, the hold: a downed player tells one within the rules' limits, nobody else any.
  CHECK(encode(DbnoStatus{0, DbnoState::downed, 10, 0, 0, 0}, out) == Error::bad_value);
  CHECK(encode(DbnoStatus{0, DbnoState::downed, 10, 0, 0, kDbnoMinReviveTenths - 1}, out) == Error::bad_value);
  CHECK(encode(DbnoStatus{0, DbnoState::downed, 10, 0, 0, kDbnoMaxReviveTenths + 1}, out) == Error::bad_value);
  CHECK(encode(DbnoStatus{0, DbnoState::up, 0, 0, 0, 50}, out) == Error::bad_value);
  CHECK(encode(DbnoStatus{0, DbnoState::spectating, 0, 0, 0, 50}, out) == Error::bad_value);

  CHECK(encode(DbnoRevive{0, 0, true}, out) == Error::bad_value);                // nobody
  CHECK(encode(DbnoRevive{2, 2, true}, out) == Error::bad_value);                // itself
  CHECK(encode(DbnoRevive{0, kMaxPlayers + 1, true}, out) == Error::bad_value);
  CHECK(out.empty());

  // The same from the wire.
  Message back;
  Bytes b = must_encode(DbnoMode{});
  b[kHeaderSize + 1] = 2;  // mode
  CHECK(decode(b, back) == Error::bad_value);
  b = must_encode(DbnoMode{});
  b[kHeaderSize + 2] = 0;  // bleed-out seconds
  CHECK(decode(b, back) == Error::bad_value);
  b = must_encode(DbnoMode{});
  b[kHeaderSize + 5] = kDbnoMaxBossGrow + 1;  // boss grow
  CHECK(decode(b, back) == Error::bad_value);
  b = must_encode(DbnoMode{});
  b.pop_back();  // a protocol 25 DBNO_MODE: no boss grow
  CHECK(decode(b, back) != Error::none);
  b = must_encode(DbnoStatus{0, DbnoState::downed, 10, 0, 0, 50});
  b[kHeaderSize + 1] = 4;  // state
  CHECK(decode(b, back) == Error::bad_value);
  b = must_encode(DbnoStatus{0, DbnoState::downed, 10, 0, 0, 50});
  b[kHeaderSize + 1] = 0;  // up, with time left
  CHECK(decode(b, back) == Error::bad_value);
  b = must_encode(DbnoStatus{0, DbnoState::downed, 10, 0, 0, 50});
  b[kHeaderSize + 6] = 101;  // hold past 10 s
  CHECK(decode(b, back) == Error::bad_value);
  b[kHeaderSize + 6] = 0;    // downed with no hold
  CHECK(decode(b, back) == Error::bad_value);
  b = must_encode(DbnoStatus{0, DbnoState::downed, 10, 0, 0, 50});
  b.pop_back();  // a protocol 25 DBNO_STATE: no hold
  CHECK(decode(b, back) != Error::none);
  b = must_encode(DbnoStatus{0, DbnoState::downed, 10, 0, 0, 100});
  REQUIRE(decode(b, back) == Error::none);
  CHECK(std::get<DbnoStatus>(back).hold_tenths == 100);
  b = must_encode(DbnoRevive{0, 2, true});
  b[kHeaderSize + 2] = 2;  // holding
  CHECK(decode(b, back) == Error::bad_value);
  b = must_encode(DbnoRevive{0, 2, true});
  b[kHeaderSize + 1] = 0;  // target
  CHECK(decode(b, back) == Error::bad_value);
}

TEST_CASE("down but not out: type 473 DBNO_THREAT on the session channel, both ways, and state 3 spectating") {
  CHECK(static_cast<int>(MessageType::dbno_threat) == 473);
  CHECK(static_cast<int>(DbnoState::spectating) == 3);
  CHECK(channel_of(MessageType::dbno_threat) == kChannelSession);
  CHECK_FALSE(allowed_on_channel(MessageType::dbno_threat, kChannelOwnership));
  CHECK(may_send(Sender::client, MessageType::dbno_threat));
  CHECK(may_send(Sender::server, MessageType::dbno_threat));
  Message threat = DbnoThreat{0, true};
  Bytes b = must_encode(threat);
  REQUIRE(b.size() == kHeaderSize + 2);
  CHECK(set_sender(threat, 3));
  CHECK(sender_of(threat) == std::optional<std::uint8_t>{3});
  Message back;
  REQUIRE(decode(must_encode(threat), back) == Error::none);
  CHECK(back == threat);
  b[kHeaderSize + 1] = 2;  // near
  CHECK(decode(b, back) == Error::bad_value);
  Bytes out;
  CHECK(encode(DbnoThreat{kMaxPlayers + 1, false}, out) == Error::bad_value);
  // Spectating: no time, no reviver.
  REQUIRE(decode(must_encode(DbnoStatus{0, DbnoState::spectating, 0, 0, 0}), back) == Error::none);
  CHECK(std::get<DbnoStatus>(back).state == DbnoState::spectating);
  CHECK(encode(DbnoStatus{0, DbnoState::spectating, 5, 0, 0}, out) == Error::bad_value);
}

TEST_CASE("difficulty message: type 480, on the session channel, both ways") {
  CHECK(static_cast<int>(MessageType::difficulty) == 480);
  CHECK(channel_of(MessageType::difficulty) == kChannelSession);
  CHECK(allowed_on_channel(MessageType::difficulty, kChannelSession));
  CHECK_FALSE(allowed_on_channel(MessageType::difficulty, kChannelOwnership));
  CHECK(may_send(Sender::client, MessageType::difficulty));
  CHECK(may_send(Sender::server, MessageType::difficulty));

  Message m = Difficulty{2, false, DifficultyPreset::hard, {200, 150, 150}};
  CHECK_FALSE(sender_of(m));  // no player field: the server says who set it
  Bytes b = must_encode(m);
  REQUIRE(b.size() == kHeaderSize + 3 + 20);   // (the values in force, then the host's Custom level)
  Message back;
  REQUIRE(decode(b, back) == Error::none);
  CHECK(back == m);
  m = Difficulty{};  // automatic, the game as it is
  REQUIRE(decode(must_encode(m), back) == Error::none);
  CHECK(back == m);

  Bytes out;
  CHECK(encode(Difficulty{kMaxPlayers + 1, true, DifficultyPreset::normal, {}}, out) == Error::bad_value);
  CHECK(encode(Difficulty{0, false, static_cast<DifficultyPreset>(4), {}}, out) == Error::bad_value);
  CHECK(encode(Difficulty{0, false, DifficultyPreset::custom, {24, 100, 100}}, out) == Error::bad_value);
  CHECK(encode(Difficulty{0, false, DifficultyPreset::custom, {100, 401, 100}}, out) == Error::bad_value);
  CHECK(encode(Difficulty{0, false, DifficultyPreset::custom, {100, 100, 99}}, out) == Error::bad_value);
  b = must_encode(Difficulty{});
  b[kHeaderSize + 1] = 2;  // neither automatic nor not
  CHECK(decode(b, back) == Error::bad_value);
  b = must_encode(Difficulty{});
  b[kHeaderSize + 2] = 4;  // no such preset
  CHECK(decode(b, back) == Error::bad_value);
  b = must_encode(Difficulty{});
  b[b.size() - 1] = 0;  // the Custom level's boss damage 0%: under its least
  b[b.size() - 2] = 0;
  CHECK(decode(b, back) == Error::bad_value);
  b = must_encode(Difficulty{});
  b.resize(b.size() - 10);
  CHECK(decode(b, back) != Error::none);   // (without the Custom level)
  b = must_encode(Difficulty{});
  b[b.size() - 11] = 0;  // boss damage in force 0%
  b[b.size() - 12] = 0;
  b.resize(b.size());
  CHECK(decode(b, back) == Error::bad_value);
  b = must_encode(Difficulty{});
  b[b.size() - 1] = 0;
  b[b.size() - 2] = 0;
  CHECK(decode(b, back) == Error::bad_value);
  b = must_encode(Difficulty{});
  b[b.size() - 15] = 0;  // enemies 0%: under the slider
  b[b.size() - 16] = 0;
  CHECK(decode(b, back) == Error::bad_value);
  // The bosses' values: the automatic scaler's at 16 players are the most.
  m = Difficulty{0, true, DifficultyPreset::normal, auto_difficulty(kMaxPlayers)};
  REQUIRE(decode(must_encode(m), back) == Error::none);
  CHECK(back == m);
  CHECK(encode(Difficulty{0, true, DifficultyPreset::normal, {100, 100, 100, 1601, 100}}, out) == Error::bad_value);
  CHECK(encode(Difficulty{0, true, DifficultyPreset::normal, {100, 100, 100, 100, 401}}, out) == Error::bad_value);
  b = must_encode(Difficulty{});
  b.pop_back();
  CHECK(decode(b, back) != Error::none);
}

TEST_CASE("bad pvp messages are refused") {
  Bytes out;
  CHECK(encode(PvpMode{kMaxPlayers + 1, true}, out) == Error::bad_value);
  CHECK(encode(PvpHit{0, 0, 1, 4, {}, {}}, out) == Error::bad_value);   // no victim
  CHECK(encode(PvpHit{2, 2, 1, 4, {}, {}}, out) == Error::bad_value);   // itself
  CHECK(encode(PvpHit{0, 1, 1, 0, {}, {}}, out) == Error::bad_value);   // nothing
  CHECK(encode(PvpHit{0, 1, 1, kMaxPvpLife + 1, {}, {}}, out) == Error::bad_value);
  CHECK(encode(PvpHit{0, 1, 1, 4, {std::nanf(""), 0, 0}, {}}, out) == Error::bad_value);
  CHECK(encode(PvpHurt{0, 0, 1, 1, 0}, out) == Error::bad_value);
  CHECK(encode(PvpHurt{0, 1, -1, 1, 0}, out) == Error::bad_value);
  CHECK(encode(PvpHurt{0, 1, 1, kMaxPvpLife + 1, 0}, out) == Error::bad_value);
  CHECK(encode(PvpHurt{0, 1, 1, 1, 4}, out) == Error::bad_value);  // unknown flag

  Message m;
  Bytes b = must_encode(PvpMode{0, true});
  b.back() = 2;  // neither off nor on
  CHECK(decode(b, m) == Error::bad_value);
  b = must_encode(PvpHurt{0, 1, 1, 1, 0});
  b.back() = 4;
  CHECK(decode(b, m) == Error::bad_value);
  b = must_encode(PvpHit{0, 1, 1, 4, {}, {}});
  b[kHeaderSize + 3] = 0xff;  // amount far over the most
  CHECK(decode(b, m) == Error::bad_value);
}

TEST_CASE("lobby messages have their numbers, channel, senders and layout") {
  CHECK(static_cast<std::uint16_t>(MessageType::lobby_action) == 510);
  CHECK(static_cast<std::uint16_t>(MessageType::lobby_mutes) == 511);
  CHECK(static_cast<std::uint16_t>(MessageType::lobby_result) == 512);
  CHECK(static_cast<std::uint8_t>(RefuseReason::kicked) == 7);
  CHECK(static_cast<std::uint8_t>(RefuseReason::banned) == 8);
  for (const auto t : {MessageType::lobby_action, MessageType::lobby_mutes,
                       MessageType::lobby_result}) {
    CHECK(channel_of(t) == kChannelSession);
    CHECK_FALSE(allowed_on_channel(t, kChannelOwnership));
  }
  CHECK(may_send(Sender::client, MessageType::lobby_action));
  CHECK_FALSE(may_send(Sender::server, MessageType::lobby_action));
  CHECK(may_send(Sender::server, MessageType::lobby_mutes));
  CHECK_FALSE(may_send(Sender::client, MessageType::lobby_mutes));
  CHECK(may_send(Sender::server, MessageType::lobby_result));
  CHECK_FALSE(may_send(Sender::client, MessageType::lobby_result));

  Message action = LobbyAction{LobbyActionKind::mute_chat, 3};
  CHECK_FALSE(sender_of(action));  // no player field: the server knows who sent it
  Bytes b = must_encode(action);
  REQUIRE(b.size() == kHeaderSize + 2);
  CHECK(b[kHeaderSize] == 5);
  CHECK(b[kHeaderSize + 1] == 3);
  b = must_encode(LobbyResult{LobbyActionKind::kick, 2, LobbyResultCode::is_host});
  REQUIRE(b.size() == kHeaderSize + 3);
  CHECK(b[kHeaderSize + 2] == 3);
  b.back() = 99;  // a newer server's result: kept
  Message back;
  REQUIRE(decode(b, back) == Error::none);
  CHECK(static_cast<std::uint8_t>(std::get<LobbyResult>(back).result) == 99);
  b = must_encode(LobbyMutes{2, 0x80});  // unknown bits kept
  REQUIRE(decode(b, back) == Error::none);
  CHECK(std::get<LobbyMutes>(back).flags == 0x80);
}

TEST_CASE("join proof: the sealed player key (protocol 11) comes after the proof, or nothing") {
  JoinProof p{};
  p.proof[0] = 1;
  const Bytes plain = must_encode(p);
  SealedPlayerKey sealed{};
  sealed[0] = 7;
  p.player_key = sealed;
  const Bytes with_key = must_encode(p);
  CHECK(with_key.size() == plain.size() + kSealedPlayerKeyBytes);
  Message back;
  REQUIRE(decode(with_key, back) == Error::none);
  CHECK(std::get<JoinProof>(back) == p);
  REQUIRE(decode(plain, back) == Error::none);
  CHECK_FALSE(std::get<JoinProof>(back).player_key);
  Bytes odd = plain;
  odd.insert(odd.end(), 16, 0);  // half a sealed key
  set_u16(odd, 2, static_cast<std::uint16_t>(odd.size() - kHeaderSize));
  CHECK(decode(odd, back) != Error::none);
}

TEST_CASE("bad lobby messages are refused") {
  Bytes out;
  CHECK(encode(LobbyAction{static_cast<LobbyActionKind>(0), 2}, out) == Error::bad_value);
  CHECK(encode(LobbyAction{static_cast<LobbyActionKind>(kMaxLobbyAction + 1), 2}, out) ==
        Error::bad_value);
  CHECK(encode(LobbyAction{LobbyActionKind::kick, 0}, out) == Error::bad_value);
  CHECK(encode(LobbyAction{LobbyActionKind::kick, kMaxPlayers + 1}, out) == Error::bad_value);
  CHECK(encode(LobbyMutes{0, 1}, out) == Error::bad_value);
  CHECK(encode(LobbyResult{LobbyActionKind::kick, 0, LobbyResultCode::done}, out) ==
        Error::bad_value);
  Message m;
  Bytes b = must_encode(LobbyAction{LobbyActionKind::ban, 2});
  b[kHeaderSize] = 7;  // no such action
  CHECK(decode(b, m) == Error::bad_value);
  b[kHeaderSize] = 2;
  b[kHeaderSize + 1] = 0;  // nobody
  CHECK(decode(b, m) == Error::bad_value);
}

TEST_CASE("banned players messages have their numbers, senders and layout (design-perma-ban-0144 Phase 3)") {
  CHECK(static_cast<std::uint16_t>(MessageType::lobby_bans) == 513);
  CHECK(static_cast<std::uint16_t>(MessageType::lobby_ban_edit) == 514);
  for (const auto t : {MessageType::lobby_bans, MessageType::lobby_ban_edit}) {
    CHECK(channel_of(t) == kChannelSession);
    CHECK_FALSE(allowed_on_channel(t, kChannelOwnership));
  }
  CHECK(may_send(Sender::server, MessageType::lobby_bans));
  CHECK_FALSE(may_send(Sender::client, MessageType::lobby_bans));
  CHECK(may_send(Sender::client, MessageType::lobby_ban_edit));
  CHECK_FALSE(may_send(Sender::server, MessageType::lobby_ban_edit));

  // LOBBY_BANS: u8 flags, u16 total, u16 first, u8 rows; a row: u8 kind, u16 number, i32 day, u8 why, u8 ids,
  // u8 flags, name, other.
  const Message bans = LobbyBans{lobby_bans::rules, 1, 0, {LobbyBanRow{BanRowKind::ban, 1, 20804, BanWhy::none, 3, 0, "Riley", ""}}};
  CHECK(check_received(bans, Sender::server, kChannelSession) == Error::none);
  Bytes b = must_encode(bans);
  REQUIRE(b.size() == kHeaderSize + 1 + 2 + 2 + 1 + (1 + 2 + 4 + 1 + 1 + 1 + 2 + 5 + 2));
  CHECK(b[kHeaderSize] == lobby_bans::rules);
  b[kHeaderSize + 6] = 9;   // a kind a newer server sends: kept (the page shows only the kinds it knows)
  Message back;
  REQUIRE(decode(b, back) == Error::none);
  CHECK(static_cast<std::uint8_t>(std::get<LobbyBans>(back).rows.at(0).kind) == 9);
  // design-official-game-host-rows-0145: no_host (bit 2) goes round, alone (no page) or with an admin's page; a bit
  // a newer server sends is kept too.
  for (const std::uint8_t flags : {lobby_bans::no_host,
                                   static_cast<std::uint8_t>(lobby_bans::rules | lobby_bans::admin | lobby_bans::no_host),
                                   static_cast<std::uint8_t>(lobby_bans::no_host | 0x80)}) {
    const Message told = LobbyBans{flags, 0, 0, {}};
    const Bytes tb = must_encode(told);
    CHECK(tb[kHeaderSize] == flags);
    Message told_back;
    REQUIRE(decode(tb, told_back) == Error::none);
    CHECK(told_back == told);
  }
  CHECK(lobby_bans::no_host == 4);

  // Too many rows, an empty name, a name over 32 letters.
  Bytes out;
  LobbyBans many;
  many.rows.assign(kMaxBanPageRows + kMaxTurnedAwayRows + 1, LobbyBanRow{BanRowKind::ban, 1, 0, BanWhy::none, 1, 0, "A", ""});
  CHECK(encode(many, out) == Error::bad_value);
  CHECK(encode(LobbyBans{0, 1, 0, {LobbyBanRow{}}}, out) == Error::bad_value);
  CHECK(encode(LobbyBans{0, 1, 0, {LobbyBanRow{BanRowKind::ban, 1, 0, BanWhy::none, 1, 0,
                                               std::string(33, 'a'), ""}}}, out) == Error::string_too_long);
  CHECK(out.empty());

  // LOBBY_BAN_EDIT: u8 op (raw kept), u16 number, name.
  const Message edit = LobbyBanEdit{LobbyBanOp::unban, 2, "Riley"};
  CHECK_FALSE(sender_of(edit));
  CHECK(check_received(edit, Sender::client, kChannelSession) == Error::none);
  b = must_encode(edit);
  REQUIRE(b.size() == kHeaderSize + 1 + 2 + 2 + 5);
  b[kHeaderSize] = 77;
  REQUIRE(decode(b, back) == Error::none);
  CHECK(static_cast<std::uint8_t>(std::get<LobbyBanEdit>(back).op) == 77);
}

TEST_CASE("host approval messages have their numbers, channel, senders and layout (protocol 13)") {
  CHECK(kProtocolVersion >= 13);
  CHECK(static_cast<std::uint16_t>(MessageType::join_knock) == 525);
  CHECK(static_cast<std::uint16_t>(MessageType::join_allow) == 526);
  CHECK(static_cast<std::uint8_t>(RefuseReason::not_let_in) == 9);
  for (const auto t : {MessageType::join_knock, MessageType::join_allow}) {
    CHECK(channel_of(t) == kChannelSession);
    CHECK_FALSE(allowed_on_channel(t, kChannelProgress));
  }
  CHECK(may_send(Sender::server, MessageType::join_knock));
  CHECK_FALSE(may_send(Sender::client, MessageType::join_knock));
  CHECK(may_send(Sender::client, MessageType::join_allow));
  CHECK_FALSE(may_send(Sender::server, MessageType::join_allow));

  // JOIN_KNOCK: u32 knock, u16 wait, u8 flags, nickname.
  const Message knock = JoinKnock{0x01020304, 60, join_knock::known, "Riley"};
  CHECK_FALSE(sender_of(knock));  // no player field
  CHECK(check_received(knock, Sender::server, kChannelSession) == Error::none);
  Bytes b = must_encode(knock);
  REQUIRE(b.size() == kHeaderSize + 4 + 2 + 1 + 2 + 5);
  CHECK(b[kHeaderSize] == 0x04);  // little-endian
  CHECK(b[kHeaderSize + 4] == 60);
  CHECK(b[kHeaderSize + 6] == join_knock::known);
  b[kHeaderSize + 6] = 0x81;  // a newer server's bits: kept
  Message back;
  REQUIRE(decode(b, back) == Error::none);
  CHECK(std::get<JoinKnock>(back).flags == 0x81);

  // JOIN_ALLOW: u32 knock, u8 allow, u8 remember.
  const Message allow = JoinAllow{9, true, false};
  CHECK_FALSE(sender_of(allow));
  CHECK(check_received(allow, Sender::client, kChannelSession) == Error::none);
  b = must_encode(allow);
  REQUIRE(b.size() == kHeaderSize + 6);
  CHECK(b[kHeaderSize] == 9);
  CHECK(b[kHeaderSize + 4] == 1);
  CHECK(b[kHeaderSize + 5] == 0);
}

TEST_CASE("bad host approval messages are refused") {
  Bytes out;
  CHECK(encode(JoinKnock{0, 60, 0, "Riley"}, out) == Error::bad_value);  // knock 0
  CHECK(encode(JoinKnock{1, kMaxKnockWaitSeconds + 1, 0, "Riley"}, out) == Error::bad_value);
  CHECK(encode(JoinKnock{1, 60, 0, ""}, out) == Error::bad_value);
  CHECK(encode(JoinKnock{1, 60, 0, "a name far over sixteen"}, out) == Error::string_too_long);
  CHECK(encode(JoinAllow{0, true, false}, out) == Error::bad_value);
  CHECK(out.empty());
  Message m;
  Bytes b = must_encode(JoinKnock{1, 60, 0, "Riley"});
  set_u16(b, kHeaderSize + 4, kMaxKnockWaitSeconds + 1);
  CHECK(decode(b, m) == Error::bad_value);
  b = must_encode(JoinKnock{1, 60, 0, "Riley"});
  b[kHeaderSize] = 0;  // knock 0
  CHECK(decode(b, m) == Error::bad_value);
  b = must_encode(JoinAllow{3, false, false});
  b[kHeaderSize + 4] = 2;  // neither yes nor no
  CHECK(decode(b, m) == Error::bad_value);
  b = must_encode(JoinAllow{3, false, false});
  b[kHeaderSize + 5] = 2;
  CHECK(decode(b, m) == Error::bad_value);
  b = must_encode(JoinAllow{3, false, false});
  b.push_back(0);
  set_u16(b, 2, static_cast<std::uint16_t>(b.size() - kHeaderSize));
  CHECK(decode(b, m) == Error::trailing_bytes);
  // The server may not send JOIN_ALLOW, nor a client JOIN_KNOCK.
  CHECK(check_received(JoinAllow{3, true, false}, Sender::server, kChannelSession) == Error::wrong_sender);
  CHECK(check_received(JoinKnock{3, 60, 0, "Riley"}, Sender::client, kChannelSession) == Error::wrong_sender);
}

TEST_CASE("fish lure has its number, channel and layout, only a client sends it (issue 151)") {
  CHECK(static_cast<int>(MessageType::fish_lure) == 320);
  CHECK(channel_of(MessageType::fish_lure) == kChannelOwnership);
  CHECK_FALSE(allowed_on_channel(MessageType::fish_lure, kChannelSession));
  CHECK(may_send(Sender::client, MessageType::fish_lure));
  CHECK_FALSE(may_send(Sender::server, MessageType::fish_lure));
  const ObjectId fish{ObjectKind::placed, 0, 0x0102030405060708ull};
  const ObjectId other{ObjectKind::placed, 0, 9};
  const Message f = FishLure{0, {{fish, 0x0123, fish_lure::hooked}, {other, kFishLureNone, 0}}};
  CHECK(check_received(f, Sender::client, kChannelOwnership) == Error::none);
  CHECK(check_received(f, Sender::server, kChannelOwnership) == Error::wrong_sender);
  const Bytes b = must_encode(f);
  // u8 player, u16 count, then per fish: id (10 bytes), u16 cm, u8 flags.
  REQUIRE(b.size() == kHeaderSize + 3 + 2 * 13);
  CHECK(b[kHeaderSize + 1] == 2);
  CHECK(b[kHeaderSize + 5] == 0x08);  // its hash, little-endian
  CHECK(b[kHeaderSize + 13] == 0x23);  // 0x123 cm, little-endian
  CHECK(b[kHeaderSize + 14] == 0x01);
  CHECK(b[kHeaderSize + 15] == fish_lure::hooked);
  Message back;
  REQUIRE(decode(b, back) == Error::none);
  CHECK(back == f);
  // An empty list is allowed: the last fish went.
  const Message none = FishLure{0, {}};
  REQUIRE(decode(must_encode(none), back) == Error::none);
  CHECK(back == none);
}

TEST_CASE("bad fish lures are refused (issue 151)") {
  const ObjectId a{ObjectKind::placed, 0, 1};
  Bytes out;
  CHECK(encode(FishLure{0, {{a, 10, 0}, {a, 20, 0}}}, out) == Error::bad_value);  // a fish twice
  CHECK(encode(FishLure{0, {{a, 10, 4}}}, out) == Error::bad_value);  // an unknown flag
  CHECK(encode(FishLure{0, {{a, kFishLureNone, fish_lure::drawn}}}, out) ==
        Error::bad_value);  // drawn to no lure
  CHECK(encode(FishLure{17, {{a, 10, 0}}}, out) == Error::bad_value);
  std::vector<FishLureEntry> many;
  for (std::uint64_t i = 0; i <= kMaxFishLures; ++i) {
    many.push_back({ObjectId{ObjectKind::placed, 0, i}, 10, 0});
  }
  CHECK(encode(FishLure{0, many}, out) == Error::bad_value);
  Message m;
  Bytes b = must_encode(FishLure{0, {{a, 10, 0}}});
  b[kHeaderSize + 1] = 2;  // two said, one sent
  CHECK(decode(b, m) == Error::truncated);
}

TEST_CASE("dungeon event has its number, the session channel and checked strings (deku-dungeon-2)") {
  CHECK(static_cast<int>(MessageType::dungeon_event) == 355);
  CHECK(channel_of(MessageType::dungeon_event) == kChannelSession);
  CHECK(allowed_on_channel(MessageType::dungeon_event, kChannelSession));
  CHECK_FALSE(allowed_on_channel(MessageType::dungeon_event, kChannelProgress));
  CHECK(may_send(Sender::client, MessageType::dungeon_event));
  CHECK(may_send(Sender::server, MessageType::dungeon_event));
  Bytes out;
  CHECK(encode(DungeonEvent{0, "", "A"}, out) == Error::bad_value);       // no scene
  CHECK(encode(DungeonEvent{0, "InsideTheDekuTree", ""}, out) == Error::bad_value);  // no name
  CHECK(encode(DungeonEvent{0, "InsideTheDekuTree", std::string(kMaxEventNameChars + 1, 'a')}, out) ==
        Error::string_too_long);
  CHECK(encode(DungeonEvent{0, "InsideTheDekuTree", std::string(kMaxEventNameChars, 'a')}, out) ==
        Error::none);
}

TEST_CASE("story runs: type 366, the session channel, checked fields, skipped by a build without it") {
  CHECK(static_cast<int>(MessageType::story_runs) == 366);
  CHECK(channel_of(MessageType::story_runs) == kChannelSession);
  CHECK(allowed_on_channel(MessageType::story_runs, kChannelSession));
  CHECK_FALSE(allowed_on_channel(MessageType::story_runs, kChannelPlayerSamples));
  CHECK(may_send(Sender::client, MessageType::story_runs));
  CHECK(may_send(Sender::server, MessageType::story_runs));
  // An older game cannot count it: in no lost-message count, or its count would read as losses.
  CHECK_FALSE(ring_lane_of(MessageType::story_runs));
  const StoryRuns good{0, "ForestTemple", "Dm_ForestTemple_0015", {1.5f, 100.0f, -3.5f}, story_runs::running};
  Message n = good;
  CHECK(set_sender(n, 3));
  CHECK(sender_of(n) == 3);
  const Bytes b = must_encode(good);
  Message back;
  REQUIRE(decode(b, back) == Error::none);
  CHECK(std::get<StoryRuns>(back) == good);
  Bytes out;
  const auto refused = [&](auto change, Error why) {
    StoryRuns m = good;
    change(m);
    CHECK(encode(m, out) == why);
  };
  refused([](StoryRuns& m) { m.scene.clear(); }, Error::bad_value);
  refused([](StoryRuns& m) { m.name.clear(); }, Error::bad_value);
  refused([](StoryRuns& m) { m.name = std::string(kMaxEventNameChars + 1, 'a'); }, Error::string_too_long);
  refused([](StoryRuns& m) { m.name = std::string(kMaxEventNameChars, 'a'); }, Error::none);
  refused([](StoryRuns& m) { m.place[1] = std::numeric_limits<float>::infinity(); }, Error::bad_value);
  refused([](StoryRuns& m) { m.bits = 2; }, Error::bad_value);
  refused([](StoryRuns& m) { m.player_number = 17; }, Error::bad_value);
  Bytes bad = b;
  bad.back() = 3;  // an unknown bit
  CHECK(decode(bad, back) == Error::bad_value);
  // A type of this range this build does not know (367) is skipped the same way an older build skips 366.
  Bytes future;
  put_u16(future, 367);
  put_u16(future, 0);
  CHECK(decode_bytes(future) == Error::unknown_type);
}

TEST_CASE("door play: type 590, the session channel, both ways, checked fields (design-door-open-seen-0142)") {
  CHECK(static_cast<int>(MessageType::door_play) == 590);
  CHECK(channel_of(MessageType::door_play) == kChannelSession);
  CHECK(allowed_on_channel(MessageType::door_play, kChannelSession));
  CHECK(may_send(Sender::client, MessageType::door_play));
  CHECK(may_send(Sender::server, MessageType::door_play));
  Bytes out;
  CHECK(encode(DoorPlay{0, 0, 1}, out) == Error::bad_value);                      // no placement
  CHECK(encode(DoorPlay{0, ~std::uint64_t{0}, 1}, out) == Error::bad_value);      // a made actor's
  CHECK(encode(DoorPlay{0, 0x508e2bd85d7a21eaull, 0}, out) == Error::bad_value);  // no command
  const DoorPlay m{2, 0x508e2bd85d7a21eaull, 0x9c2d1f00u};
  REQUIRE(encode(m, out) == Error::none);
  Message back;
  REQUIRE(decode(out, back) == Error::none);
  REQUIRE(std::holds_alternative<DoorPlay>(back));
  CHECK(std::get<DoorPlay>(back) == m);
}

TEST_CASE("pickup share: type 595, the session channel, 12 bytes, a round trip and checked fields (shared pickups)") {
  CHECK(static_cast<int>(MessageType::pickup_share) == 595);
  CHECK(type_name(595) == "PICKUP_SHARE");
  CHECK(channel_of(MessageType::pickup_share) == kChannelSession);
  CHECK(allowed_on_channel(MessageType::pickup_share, kChannelSession));
  CHECK_FALSE(allowed_on_channel(MessageType::pickup_share, kChannelPlayerSamples));
  CHECK(may_send(Sender::client, MessageType::pickup_share));
  CHECK(may_send(Sender::server, MessageType::pickup_share));
  Bytes out;
  CHECK(encode(PickupShare{0, 0, 1, 0, 1}, out) == Error::bad_value);       // no epoch
  CHECK(encode(PickupShare{0, 1, 1, 9, 1}, out) == Error::bad_value);       // no such kind
  CHECK(encode(PickupShare{0, 1, 1, 0, 0}, out) == Error::bad_value);       // nothing
  CHECK(encode(PickupShare{0, 1, 1, 0, 1001}, out) == Error::bad_value);    // more than a wallet
  CHECK(encode(PickupShare{17, 1, 1, 0, 1}, out) == Error::bad_value);      // player 17
  const PickupShare m{3, 0xdeadbeefu, 41, 8, 1000};
  REQUIRE(encode(m, out) == Error::none);
  CHECK(out.size() == kHeaderSize + 12);
  Message back;
  REQUIRE(decode(out, back) == Error::none);
  REQUIRE(std::holds_alternative<PickupShare>(back));
  CHECK(std::get<PickupShare>(back) == m);
  Message relayed = PickupShare{0, 5, 0, 1, 4};
  CHECK(set_sender(relayed, 2));  // the server writes the taker
  CHECK(std::get<PickupShare>(relayed).player_number == 2);
}

TEST_CASE("story end: type 365, the session channel, a round trip and checked fields (story-skip-together)") {
  CHECK(static_cast<int>(MessageType::story_end) == 365);
  CHECK(channel_of(MessageType::story_end) == kChannelSession);
  CHECK(allowed_on_channel(MessageType::story_end, kChannelSession));
  CHECK_FALSE(allowed_on_channel(MessageType::story_end, kChannelPlayerSamples));
  CHECK(may_send(Sender::client, MessageType::story_end));
  CHECK(may_send(Sender::server, MessageType::story_end));
  for (const StoryEnd& m : {StoryEnd{0, flag_hash("KokiriForest_Meet_DekuTree_MeetDekuTree_01"), 0},
                            StoryEnd{16, 0xffffffffu, story_end::skipped}}) {
    Bytes b = must_encode(m);
    CHECK(b.size() == kHeaderSize + 6);
    Message back;
    REQUIRE(decode(b, back) == Error::none);
    CHECK(std::get<StoryEnd>(back) == m);
  }
  Bytes out;
  CHECK(encode(StoryEnd{0, 0, 0}, out) == Error::bad_value);   // no name
  CHECK(encode(StoryEnd{0, 5, 2}, out) == Error::bad_value);   // an unknown bit
  CHECK(encode(StoryEnd{17, 5, 0}, out) == Error::bad_value);  // no such player
}

TEST_CASE("switch state: type 356, the session channel, a round trip and checked fields (room-objects)") {
  CHECK(static_cast<int>(MessageType::switch_state) == 356);
  CHECK(channel_of(MessageType::switch_state) == kChannelSession);
  CHECK(allowed_on_channel(MessageType::switch_state, kChannelSession));
  CHECK_FALSE(allowed_on_channel(MessageType::switch_state, kChannelProgress));
  CHECK(may_send(Sender::client, MessageType::switch_state));
  CHECK(may_send(Sender::server, MessageType::switch_state));
  const SwitchState s{3, "DodongoCavern", "Obj_StepSwitch_A_01", {17.2f, 112.3f, -23.0f}, 0x1234abcdu, true};
  Message back;
  REQUIRE(decode(must_encode(s), back) == Error::none);
  CHECK(std::get<SwitchState>(back) == s);
  Message n = s;
  CHECK(set_sender(n, 5));
  CHECK(sender_of(n) == 5);
  Bytes out;
  CHECK(encode(SwitchState{0, "", "A", {}, 1, true}, out) == Error::bad_value);               // no scene
  CHECK(encode(SwitchState{0, "DodongoCavern", "", {}, 1, true}, out) == Error::bad_value);   // no name
  CHECK(encode(SwitchState{0, "DodongoCavern", "A", {}, 0, true}, out) == Error::bad_value);  // no plug
  CHECK(encode(SwitchState{0, "DodongoCavern", "A", {std::nanf(""), 0.0f, 0.0f}, 1, true}, out) == Error::bad_value);
  CHECK(encode(SwitchState{0, "DodongoCavern", std::string(kMaxSwitchNameChars + 1, 'a'), {}, 1, true}, out) ==
        Error::string_too_long);
  Bytes b = must_encode(SwitchState{0, "D", "A", {}, 1, false});
  b.back() = 2;  // on is 0 or 1
  CHECK(decode(b, back) == Error::bad_value);
}

TEST_CASE("player ride: type 385, samples channel, horse and offset, both ways") {
  CHECK(static_cast<int>(MessageType::player_ride) == 385);
  CHECK(channel_of(MessageType::player_ride) == kChannelPlayerSamples);
  CHECK(allowed_on_channel(MessageType::player_ride, kChannelPlayerSamples));
  CHECK_FALSE(allowed_on_channel(MessageType::player_ride, kChannelSession));
  CHECK(may_send(Sender::client, MessageType::player_ride));
  CHECK(may_send(Sender::server, MessageType::player_ride));

  Message back;
  const PlayerRide ride{3, kRideRiding, "Animal_Epona_Adult", {0.0f, -1.1f, 0.2f},
                        {0.0f, 0.38f, 0.0f, 0.92f}, Animation{"Gallop", 12.0f, 1.5f}};
  const Bytes b = must_encode(Message{ride});
  // type, length; u8 player, u8 flags, name (2 + 18), 7 floats, u8 1, anim (2 + 6 + 8)
  CHECK(b.size() == 4 + 2 + 20 + 28 + 1 + 16);
  REQUIRE(decode(b, back) == Error::none);
  CHECK(back == Message{ride});
  CHECK(sender_of(back) == std::optional<std::uint8_t>{3});

  PlayerRide off{0, 0, "", {}, {0, 0, 0, 1}, std::nullopt};
  REQUIRE(decode(must_encode(Message{off}), back) == Error::none);
  CHECK(back == Message{off});
  CHECK(check_received(Message{off}, Sender::client, kChannelPlayerSamples) == Error::none);

  Bytes out;
  PlayerRide bad = ride;
  bad.player_number = 0;
  bad.flags = 0x04;
  CHECK(encode(Message{bad}, out) == Error::bad_value);  // unknown flag bit
  bad.flags = kRideRiding | kRideFree;
  CHECK(encode(Message{bad}, out) == Error::bad_value);  // ridden or free, never both

  // Protocol 18 (epona-sync): the player's own Epona while nobody rides her, at a place in the world.
  CHECK(kProtocolVersion >= 17);
  const PlayerRide free_horse{4, kRideFree, "Animal_Epona_Adult", {}, {0.0f, 0.7f, 0.0f, 0.7f},
                              Animation{"Wait", 3.0f, 1.0f}, {-100.5f, 150.6f, 264.5f}};
  const Bytes fb = must_encode(Message{free_horse});
  // type, length; u8 player, u8 flags, name (2 + 18), 7 floats, u8 1, anim (2 + 4 + 8), place 3 floats
  CHECK(fb.size() == 4 + 2 + 20 + 28 + 1 + 14 + 12);
  REQUIRE(decode(fb, back) == Error::none);
  CHECK(back == Message{free_horse});
  CHECK(sender_of(back) == std::optional<std::uint8_t>{4});
  bad = free_horse;
  bad.offset[0] = 1.0f;
  CHECK(encode(Message{bad}, out) == Error::bad_value);  // a free horse has no rider to be offset from
  bad = free_horse;
  bad.place[2] = kMaxRidePlace + 1.0f;
  CHECK(encode(Message{bad}, out) == Error::bad_value);  // outside any world
  bad = free_horse;
  bad.horse.clear();
  CHECK(encode(Message{bad}, out) == Error::bad_value);
  bad = ride;
  bad.place[0] = 5.0f;
  CHECK(encode(Message{bad}, out) == Error::bad_value);  // a place only with kRideFree
  Bytes short_free = fb;
  short_free.pop_back();
  CHECK(decode(short_free, back) != Error::none);
  bad = ride;
  bad.player_number = 0;
  bad.horse.clear();
  CHECK(encode(Message{bad}, out) == Error::bad_value);  // riding nothing
  bad = ride;
  bad.player_number = 0;
  bad.offset[1] = -kMaxRideOffset - 1.0f;
  CHECK(encode(Message{bad}, out) == Error::bad_value);  // too far from the rider
  bad = ride;
  bad.player_number = 0;
  bad.rotation[3] = std::numeric_limits<float>::infinity();
  CHECK(encode(Message{bad}, out) == Error::bad_value);
  Bytes short_one = b;
  short_one.pop_back();
  CHECK(decode(short_one, back) != Error::none);
  Bytes flag_two = b;
  flag_two[4 + 1] = 0x03;  // flags byte: both bits, refused as a bad value before any place is looked for
  CHECK(decode(flag_two, back) == Error::bad_value);
  flag_two[4 + 1] = 0x04;  // a bit nobody knows
  CHECK(decode(flag_two, back) == Error::bad_value);
  flag_two[4 + 1] = kRideFree;  // free, but the place was never sent
  CHECK(decode(flag_two, back) != Error::none);
}

TEST_CASE("navi state: type 546, samples channel, her XLink look state and target, both ways (design-navi-target)") {
  CHECK(static_cast<std::uint16_t>(MessageType::navi_state) == 546);
  CHECK(channel_of(MessageType::navi_state) == kChannelPlayerSamples);
  CHECK(allowed_on_channel(MessageType::navi_state, kChannelPlayerSamples));
  CHECK_FALSE(allowed_on_channel(MessageType::navi_state, kChannelSession));
  CHECK(may_send(Sender::client, MessageType::navi_state));
  CHECK(may_send(Sender::server, MessageType::navi_state));

  Message back;
  const NaviState locked{3, kNaviAttentionEnemy, kNaviLockingOn, 0, {}};
  const Bytes b = must_encode(Message{locked});
  CHECK(b.size() == 4 + 4 + 12);  // type, length; u8 player, type, flags, target; 3 floats
  REQUIRE(decode(b, back) == Error::none);
  CHECK(back == Message{locked});
  CHECK(sender_of(back) == std::optional<std::uint8_t>{3});

  const NaviState on_player{0, kNaviAttentionAsEnemyGimmick, kNaviLockingOn | kNaviHidden, 7, {0.2f, 1.8f, -49.5f}};
  REQUIRE(decode(must_encode(Message{on_player}), back) == Error::none);
  CHECK(back == Message{on_player});
  CHECK(check_received(Message{on_player}, Sender::client, kChannelPlayerSamples) == Error::none);
  CHECK(check_received(Message{locked}, Sender::client, kChannelPlayerSamples) == Error::wrong_sender);
  CHECK(check_received(Message{locked}, Sender::server, kChannelPlayerSamples) == Error::none);

  Bytes out;
  NaviState bad = locked;
  bad.type = kNaviAttentionAsEnemyGimmick + 1;
  CHECK(encode(Message{bad}, out) == Error::bad_value);  // past the game's enum
  bad = locked;
  bad.flags = 0x04;
  CHECK(encode(Message{bad}, out) == Error::bad_value);  // unknown flag bit
  bad = locked;
  bad.target = kMaxPlayers + 1;
  CHECK(encode(Message{bad}, out) == Error::bad_value);
  bad = locked;
  bad.target = 3;
  CHECK(encode(Message{bad}, out) == Error::bad_value);  // never locked on herself
  bad = locked;
  bad.rel[1] = 1.0f;
  CHECK(encode(Message{bad}, out) == Error::bad_value);  // no target: no place
  bad = on_player;
  bad.rel[0] = kMaxNaviOffset + 0.5f;
  CHECK(encode(Message{bad}, out) == Error::bad_value);
  bad = on_player;
  bad.rel[2] = std::numeric_limits<float>::quiet_NaN();
  CHECK(encode(Message{bad}, out) == Error::bad_value);
  bad = locked;
  bad.player_number = kMaxPlayers + 1;
  CHECK(encode(Message{bad}, out) == Error::bad_value);
  Bytes short_state = b;
  short_state.pop_back();
  CHECK(decode(short_state, back) != Error::none);
  Bytes odd = b;
  odd[5] = 9;  // type byte
  CHECK(decode(odd, back) == Error::bad_value);
}

TEST_CASE("navi sample: type 545, samples channel, offset and turn in its Link's frame, both ways (row 316)") {
  CHECK(static_cast<std::uint16_t>(MessageType::navi_sample) == 545);
  CHECK(channel_of(MessageType::navi_sample) == kChannelPlayerSamples);
  CHECK(allowed_on_channel(MessageType::navi_sample, kChannelPlayerSamples));
  CHECK_FALSE(allowed_on_channel(MessageType::navi_sample, kChannelSession));
  CHECK(may_send(Sender::client, MessageType::navi_sample));
  CHECK(may_send(Sender::server, MessageType::navi_sample));

  Message back;
  const NaviSample navi{2, kNaviShown, {0.3f, 0.9f, -0.2f}, {0.0f, 0.38f, 0.0f, 0.92f}};
  const Bytes b = must_encode(Message{navi});
  CHECK(b.size() == 4 + 2 + 28);  // type, length; u8 player, u8 flags, 7 floats
  REQUIRE(decode(b, back) == Error::none);
  CHECK(back == Message{navi});
  CHECK(sender_of(back) == std::optional<std::uint8_t>{2});

  const NaviSample hidden{0, 0, {}, {0, 0, 0, 1}};
  REQUIRE(decode(must_encode(Message{hidden}), back) == Error::none);
  CHECK(back == Message{hidden});
  CHECK(check_received(Message{hidden}, Sender::client, kChannelPlayerSamples) == Error::none);
  CHECK(check_received(Message{navi}, Sender::client, kChannelPlayerSamples) == Error::wrong_sender);
  CHECK(check_received(Message{navi}, Sender::server, kChannelPlayerSamples) == Error::none);

  Bytes out;
  NaviSample bad = navi;
  bad.flags = 0x02;
  CHECK(encode(Message{bad}, out) == Error::bad_value);  // unknown flag bit
  bad = navi;
  bad.offset[1] = kMaxNaviOffset + 0.5f;
  CHECK(encode(Message{bad}, out) == Error::bad_value);  // farther than any Z-target
  bad = navi;
  bad.rotation[3] = std::numeric_limits<float>::infinity();
  CHECK(encode(Message{bad}, out) == Error::bad_value);
  bad = navi;
  bad.offset[0] = std::numeric_limits<float>::quiet_NaN();
  CHECK(encode(Message{bad}, out) == Error::bad_value);
  bad = hidden;
  bad.offset[2] = 1.0f;
  CHECK(encode(Message{bad}, out) == Error::bad_value);  // a hidden fairy has no place
  bad = hidden;
  bad.rotation = {0.0f, 0.7f, 0.0f, 0.7f};
  CHECK(encode(Message{bad}, out) == Error::bad_value);
  bad = navi;
  bad.player_number = kMaxPlayers + 1;
  CHECK(encode(Message{bad}, out) == Error::bad_value);
  Bytes short_navi = b;
  short_navi.pop_back();
  CHECK(decode(short_navi, back) != Error::none);
  // A flags byte with an unknown bit is refused on the way in too.
  Bytes odd = b;
  odd[5] = 0x03;
  CHECK(decode(odd, back) == Error::bad_value);
  // An older reader (0.12.0 knows types up to 564 but not 545) skips it by its header length.
  Message old;
  CHECK(stage0_decode(b, old) == Error::unknown_type);
}

TEST_CASE("player input: type 550, samples channel, a frame batch with its sequence and view, both ways (row 11)") {
  CHECK(static_cast<std::uint16_t>(MessageType::player_input) == 550);
  CHECK(channel_of(MessageType::player_input) == kChannelPlayerSamples);
  CHECK(allowed_on_channel(MessageType::player_input, kChannelPlayerSamples));
  CHECK_FALSE(allowed_on_channel(MessageType::player_input, kChannelSession));
  CHECK(may_send(Sender::client, MessageType::player_input));
  CHECK(may_send(Sender::server, MessageType::player_input));

  // Two runs: 3 frames of one (held B), 1 frame of another (A pressed).
  std::vector<std::uint8_t> batch(1 + 2 * (1 + kPlayerInputFrameBytes), 0);
  batch[0] = 2;
  batch[1] = 3;
  batch[2] = 0x02;
  batch[1 + 22] = 1;
  batch[1 + 22 + 1] = 0x01;
  batch[1 + 22 + 3] = 0x01;
  Message back;
  const PlayerInput input{2, 1234, {1.0f, 0.0f, 0.0f, 1.0f}, batch};
  const Bytes b = must_encode(Message{input});
  CHECK(b.size() == 4 + 1 + 4 + 16 + batch.size());  // type, length; u8 player, u32 sequence, 4 floats, the batch
  REQUIRE(decode(b, back) == Error::none);
  CHECK(back == Message{input});
  CHECK(sender_of(back) == std::optional<std::uint8_t>{2});
  PlayerInput own = input;
  own.player_number = 0;
  CHECK(check_received(Message{own}, Sender::client, kChannelPlayerSamples) == Error::none);
  CHECK(check_received(Message{input}, Sender::client, kChannelPlayerSamples) == Error::wrong_sender);
  CHECK(check_received(Message{input}, Sender::server, kChannelPlayerSamples) == Error::none);

  Bytes out;
  PlayerInput bad = input;
  bad.frames.clear();
  CHECK(encode(Message{bad}, out) == Error::bad_value);  // no frame
  bad = input;
  bad.frames.pop_back();
  CHECK(encode(Message{bad}, out) == Error::bad_value);  // not whole frames
  bad = input;
  bad.frames[1] = 0;
  CHECK(encode(Message{bad}, out) == Error::bad_value);  // a run of 0
  bad = input;
  bad.frames[0] = 0;
  CHECK(encode(Message{bad}, out) == Error::bad_value);
  bad.frames.assign(1 + (kMaxPlayerInputRuns + 1) * (1 + kPlayerInputFrameBytes), 1);
  bad.frames[0] = static_cast<std::uint8_t>(kMaxPlayerInputRuns + 1);
  CHECK(encode(Message{bad}, out) == Error::bad_value);  // too many runs
  bad = input;
  bad.view[2] = std::numeric_limits<float>::quiet_NaN();
  CHECK(encode(Message{bad}, out) == Error::bad_value);
  bad = input;
  bad.view[0] = 3.0f;
  CHECK(encode(Message{bad}, out) == Error::bad_value);  // not a direction
}

TEST_CASE("platform clock: type 400, object samples channel, checked keys and floats (platforms-b)") {
  CHECK(static_cast<int>(MessageType::platform_clock) == 400);
  CHECK(channel_of(MessageType::platform_clock) == kChannelObjectSamples);
  CHECK(allowed_on_channel(MessageType::platform_clock, kChannelObjectSamples));
  CHECK_FALSE(allowed_on_channel(MessageType::platform_clock, kChannelSession));
  CHECK(may_send(Sender::client, MessageType::platform_clock));
  CHECK(may_send(Sender::server, MessageType::platform_clock));

  PlatformClock m;
  m.player_number = 2;
  m.scene = "DodongoCavern";
  m.server_time_us = 123'456'789;
  m.ticks.push_back({0x7f36b7404e6b5890ull, (std::uint64_t{5} << 32) | 0x44, 3.25f, 1.0f, 6.0f});
  m.ticks.push_back({0x8eddec7d2165a41dull, std::uint64_t{0x1c4}, 1.5f, -0.75f, 0.0f});
  m.ticks.push_back({0xa20f9483567524d2ull, kPlatformAsFrameRegion << 32, 12.0f, 30.0f, 0.0f});
  const Bytes b = must_encode(Message{m});
  // type, length; u8 player, scene (2 + 13), u64 time, u8 count, 3 x (8 + 8 + 12)
  CHECK(b.size() == 4 + 1 + 15 + 8 + 1 + 3 * 28);
  Message back;
  REQUIRE(decode(b, back) == Error::none);
  CHECK(back == Message{m});
  CHECK(sender_of(back) == std::optional<std::uint8_t>{2});

  Bytes out;
  const auto bad = [&](auto change) {
    PlatformClock c = m;
    change(c);
    return encode(c, out) == Error::bad_value;
  };
  CHECK(bad([](PlatformClock& c) { c.scene.clear(); }));
  CHECK(bad([](PlatformClock& c) { c.server_time_us = 0; }));
  CHECK(bad([](PlatformClock& c) { c.ticks.clear(); }));
  CHECK(bad([](PlatformClock& c) { c.ticks.resize(kMaxPlatformTicks + 1, c.ticks[0]); }));
  CHECK(bad([](PlatformClock& c) { c.ticks[1].hash = c.ticks[0].hash; }));  // twice
  CHECK(bad([](PlatformClock& c) { c.ticks[0].hash = 0; }));
  CHECK(bad([](PlatformClock& c) { c.ticks[0].key = (std::uint64_t{5} << 32) | 0x46; }));  // not a float's place
  CHECK(bad([](PlatformClock& c) { c.ticks[0].key = (std::uint64_t{1} << 32) | 0x8; }));   // the table
  CHECK(bad([](PlatformClock& c) { c.ticks[0].key = (std::uint64_t{5} << 32) | 0x200; })); // past the component
  CHECK(bad([](PlatformClock& c) { c.ticks[0].key = 0x600; }));                             // past the actor
  CHECK(bad([](PlatformClock& c) { c.ticks[0].key = (kPlatformAsFrameRegion << 32) | 4; }));
  // #196: a GroundControl node's words, kPlatformNodeFrom .. kPlatformNodeTo only.
  CHECK_FALSE(bad([](PlatformClock& c) { c.ticks[0].key = (kPlatformWaveNodeRegion << 32) | 0xf8; }));
  CHECK_FALSE(bad([](PlatformClock& c) { c.ticks[0].key = (kPlatformRotateNodeRegion << 32) | 0xd4; }));
  CHECK(bad([](PlatformClock& c) { c.ticks[0].key = (kPlatformWaveNodeRegion << 32) | 0xbc; }));
  CHECK(bad([](PlatformClock& c) { c.ticks[0].key = (kPlatformWaveNodeRegion << 32) | 0x140; }));
  CHECK(bad([](PlatformClock& c) { c.ticks[0].key = (kPlatformRotateNodeRegion << 32) | 0xd6; }));
  CHECK(bad([](PlatformClock& c) { c.ticks[0].key = (std::uint64_t{0xfffc} << 32) | 0xd4; }));
  CHECK(bad([](PlatformClock& c) { c.ticks[0].rate = 0.0f; }));
  CHECK(bad([](PlatformClock& c) { c.ticks[0].rate = kMaxPlatformRate * 2; }));
  CHECK(bad([](PlatformClock& c) { c.ticks[0].value = std::numeric_limits<float>::quiet_NaN(); }));
  CHECK(bad([](PlatformClock& c) { c.ticks[0].cycle = -1.0f; }));
  CHECK(bad([](PlatformClock& c) { c.player_number = 17; }));

  // A count larger than the ticks sent is cut short.
  Bytes cut = must_encode(Message{m});
  cut[kHeaderSize + 1 + 15 + 8] = 4;
  CHECK(decode(cut, back) == Error::truncated);
}

TEST_CASE("platform counter: type 401, object samples channel, checked ticks (platforms-b2)") {
  CHECK(static_cast<int>(MessageType::platform_counter) == 401);
  CHECK(channel_of(MessageType::platform_counter) == kChannelObjectSamples);
  CHECK(allowed_on_channel(MessageType::platform_counter, kChannelObjectSamples));
  CHECK_FALSE(allowed_on_channel(MessageType::platform_counter, kChannelSession));
  CHECK(may_send(Sender::client, MessageType::platform_counter));
  CHECK(may_send(Sender::server, MessageType::platform_counter));
  PlatformCounter m;
  m.player_number = 3;
  m.scene = "DodongoCavern";
  m.server_time_us = 77'000'000;
  m.ticks.push_back({0x1234567890abcdefull, 3'000'000, 1'250'000, 7});
  m.ticks.push_back({0x2ull, 4'500'000, 0, 1});
  const Bytes b = must_encode(Message{m});
  // type, length; u8 player, scene (2 + 13), u64 time, u8 count, 2 x (8 + 4 + 4 + 4)
  CHECK(b.size() == 4 + 1 + 15 + 8 + 1 + 2 * 20);
  Message back;
  REQUIRE(decode(b, back) == Error::none);
  CHECK(back == Message{m});
  CHECK(sender_of(back) == std::optional<std::uint8_t>{3});
  Bytes out;
  const auto bad = [&](auto change) {
    PlatformCounter c = m;
    change(c);
    return encode(c, out) == Error::bad_value;
  };
  CHECK(bad([](PlatformCounter& c) { c.scene.clear(); }));
  CHECK(bad([](PlatformCounter& c) { c.server_time_us = 0; }));
  CHECK(bad([](PlatformCounter& c) { c.ticks.clear(); }));
  CHECK(bad([](PlatformCounter& c) { c.ticks.resize(kMaxPlatformCounters + 1, c.ticks[0]); }));
  CHECK(bad([](PlatformCounter& c) { c.ticks[1].key = c.ticks[0].key; }));
  CHECK(bad([](PlatformCounter& c) { c.ticks[0].key = 0; }));
  CHECK(bad([](PlatformCounter& c) { c.ticks[0].period_us = kMinCounterPeriodUs - 1; }));
  CHECK(bad([](PlatformCounter& c) { c.ticks[0].starts = 0; }));
  Bytes cut = must_encode(Message{m});
  cut[kHeaderSize + 1 + 15 + 8] = 3;
  CHECK(decode(cut, back) == Error::truncated);
}

TEST_CASE("mod list: type 490, session channel, ids checked, relayed with the sender (modloader)") {
  CHECK(static_cast<int>(MessageType::mod_list) == 490);
  CHECK(channel_of(MessageType::mod_list) == kChannelSession);
  CHECK(allowed_on_channel(MessageType::mod_list, kChannelSession));
  CHECK_FALSE(allowed_on_channel(MessageType::mod_list, kChannelProgress));
  CHECK(may_send(Sender::client, MessageType::mod_list));
  CHECK(may_send(Sender::server, MessageType::mod_list));
  ModList m;
  m.player_number = 5;
  m.mods.push_back({"oot-remake-rando", "1.2", {}});
  m.mods[0].hash[15] = 0xEE;
  const Bytes b = must_encode(Message{m});
  // type, length; u8 player, u8 count, id (2 + 16), version (2 + 3), hash 16
  CHECK(b.size() == 4 + 1 + 1 + 18 + 5 + 16);
  Message back;
  REQUIRE(decode(b, back) == Error::none);
  CHECK(back == Message{m});
  CHECK(sender_of(back) == std::optional<std::uint8_t>{5});
  Bytes out;
  const auto bad = [&](auto change) {
    ModList c = m;
    change(c);
    return encode(c, out) == Error::bad_value;
  };
  CHECK(bad([](ModList& c) { c.mods[0].id.clear(); }));
  CHECK(bad([](ModList& c) { c.mods[0].id = "Upper"; }));
  CHECK(bad([](ModList& c) { c.mods[0].id = "-dash-first"; }));
  CHECK(bad([](ModList& c) { c.mods[0].id = std::string(kMaxModIdChars + 1, 'a'); }));
  CHECK(bad([](ModList& c) { c.mods.push_back(c.mods[0]); }));
  CHECK(bad([](ModList& c) { c.mods.resize(kMaxModEntries + 1); }));
  CHECK(bad([](ModList& c) { c.player_number = kMaxPlayers + 1; }));
  CHECK(encode(ModList{0, {{"a.b_c-9", "", {}}}}, out) == Error::none);
  Bytes cut = must_encode(Message{m});
  cut[kHeaderSize + 1] = 2;  // two mods said, one there
  CHECK(decode(cut, back) == Error::truncated);
}

TEST_CASE("mod settings: type 491, session channel, unique keys (modloader)") {
  CHECK(static_cast<int>(MessageType::mod_settings) == 491);
  CHECK(channel_of(MessageType::mod_settings) == kChannelSession);
  CHECK(may_send(Sender::client, MessageType::mod_settings));
  ModSettings m{1, {{"rando", "seed", "Z9"}, {"rando", "shuffle_chests", "1"}}};
  const Bytes b = must_encode(Message{m});
  Message back;
  REQUIRE(decode(b, back) == Error::none);
  CHECK(back == Message{m});
  Bytes out;
  const auto bad = [&](auto change) {
    ModSettings c = m;
    change(c);
    return encode(c, out) == Error::bad_value;
  };
  CHECK(bad([](ModSettings& c) { c.settings[1].key = "seed"; }));
  CHECK(bad([](ModSettings& c) { c.settings[0].key = "Seed"; }));
  CHECK(bad([](ModSettings& c) { c.settings[0].key.clear(); }));
  CHECK(bad([](ModSettings& c) { c.settings[0].mod_id = "x y"; }));
  CHECK(bad([](ModSettings& c) { c.settings.resize(kMaxModSettingEntries + 1, c.settings[0]); }));
  ModSettings longer = m;
  longer.settings[0].value = std::string(kMaxModSettingValueChars + 1, 'v');
  CHECK(encode(longer, out) == Error::string_too_long);
}

TEST_CASE("mod settings: a long OOTRR settings string goes whole, all values within one packet (row 447, protocol 20)") {
  CHECK(kProtocolVersion >= 20);  // row 447's bump (MOD_SETTINGS values past 400); 21 keeps this layout
  // The player's string was about 700 characters (OOTRR1-AMAQABABAAD...AQD365): refused at 400 before.
  const std::string player = "OOTRR1-" + std::string(700, 'Q');
  const std::string longest = "OOTRR1-" + std::string(kMaxModSettingValueChars - 7, 'Q');
  for (const std::string& value : {player, longest}) {
    ModSettings m{0, {{"oot-remake-randomizer", "seed", "abcd1234"}, {"oot-remake-randomizer", "settings", value}}};
    const Bytes b = must_encode(Message{m});
    Message back;
    REQUIRE(decode(b, back) == Error::none);
    CHECK(std::get<ModSettings>(back).settings[1].value == value);
    JoinWorld w;
    w.host_name = "Saria";
    w.rando = m.settings;
    const Bytes rb = must_encode(Message{Refused{RefuseReason::wrong_world, w}});
    REQUIRE(decode(rb, back) == Error::none);
    REQUIRE(std::get<Refused>(back).world.has_value());
    CHECK(std::get<Refused>(back).world->rando[1].value == value);
  }
  // Every entry's budget does not grow: all values of one message together at most kMaxModSettingValuesBytes.
  Bytes out;
  ModSettings two{0, {{"a", "x", longest}, {"a", "y", longest}}};
  CHECK(encode(two, out) == Error::string_too_long);
  JoinWorld w2;
  w2.host_name = "Saria";
  w2.rando = two.settings;
  CHECK(encode(Refused{RefuseReason::wrong_world, w2}, out) == Error::string_too_long);
  // The fullest message the rules let through still fits one packet (a body of at most 65535 bytes): 32 entries
  // with the longest ids and keys, values of exactly kMaxModSettingValuesBytes together.
  ModSettings full;
  std::size_t left = kMaxModSettingValuesBytes;
  for (std::size_t i = 0; i < kMaxModSettingEntries; ++i) {
    std::string id(kMaxModIdChars, 'm');
    id.replace(0, 2, std::to_string(10 + i));
    const std::size_t n = i == 0 ? std::min(left, kMaxModSettingValueChars) : left / (kMaxModSettingEntries - i);
    full.settings.push_back({id, std::string(kMaxModSettingKeyChars, 'k'), std::string(n, 'v')});
    left -= n;
  }
  CHECK(left == 0);
  const Bytes fb = must_encode(Message{full});
  CHECK(fb.size() <= 4 + 0xffff);
  Message back;
  REQUIRE(decode(fb, back) == Error::none);
  CHECK(std::get<ModSettings>(back) == full);
  full.settings[1].value += "v";   // one byte past the budget
  CHECK(encode(full, out) == Error::string_too_long);
}

TEST_CASE("mod data: type 492, session channel, 0 to 64 bytes, a mod id and key (issue 250)") {
  CHECK(static_cast<int>(MessageType::mod_data) == 492);
  CHECK(channel_of(MessageType::mod_data) == kChannelSession);
  CHECK(allowed_on_channel(MessageType::mod_data, kChannelSession));
  CHECK_FALSE(allowed_on_channel(MessageType::mod_data, kChannelPlayerSamples));
  CHECK(may_send(Sender::client, MessageType::mod_data));
  CHECK(may_send(Sender::server, MessageType::mod_data));
  ModData m{2, "hello-mod", "wave_2", Bytes(kMaxModDataBytes, 0x5a)};
  const Bytes b = must_encode(Message{m});
  Message back;
  REQUIRE(decode(b, back) == Error::none);
  CHECK(back == Message{m});
  const ModData clear{0, "hello-mod", "wave_2", {}};
  REQUIRE(decode(must_encode(Message{clear}), back) == Error::none);
  CHECK(back == Message{clear});
  // The server writes the sender's number.
  Message relayed{clear};
  CHECK(set_sender(relayed, 5));
  CHECK(std::get<ModData>(relayed).player_number == 5);
  Bytes out;
  const auto bad = [&](auto change) {
    ModData c = m;
    change(c);
    return encode(c, out) == Error::bad_value;
  };
  CHECK(bad([](ModData& c) { c.value.push_back(0); }));  // 65 bytes
  CHECK(bad([](ModData& c) { c.key = "Wave"; }));
  CHECK(bad([](ModData& c) { c.key.clear(); }));
  CHECK(bad([](ModData& c) { c.key = std::string(kMaxModSettingKeyChars + 1, 'k'); }));
  CHECK(bad([](ModData& c) { c.mod_id = "x y"; }));
  CHECK(bad([](ModData& c) { c.mod_id.clear(); }));
  CHECK(bad([](ModData& c) { c.player_number = kMaxPlayers + 1; }));
  // A length past 64 or past the end does not decode.
  Bytes cut = must_encode(Message{ModData{1, "a", "k", {1, 2, 3}}});
  const std::size_t len_at = kHeaderSize + 1 + 2 + 1 + 2 + 1;  // player, "a", "k" (u16 length each)
  REQUIRE(cut.size() == len_at + 1 + 3);
  CHECK(cut[len_at] == 3);
  cut[len_at] = 4;
  CHECK(decode(cut, back) != Error::none);
  cut[len_at] = 65;
  CHECK(decode(cut, back) != Error::none);
  CHECK(is_mod_id("oot-remake-randomizer"));
  CHECK_FALSE(is_mod_id("-x"));
  CHECK(is_mod_key("skin"));
  CHECK_FALSE(is_mod_key("a.b"));
}

TEST_CASE("local players: types 460 to 464, their channels and senders (split screen)") {
  CHECK(static_cast<int>(MessageType::local_join) == 460);
  CHECK(static_cast<int>(MessageType::local_message) == 464);
  CHECK(channel_of(MessageType::local_sample) == kChannelPlayerSamples);
  CHECK(allowed_on_channel(MessageType::local_sample, kChannelPlayerSamples));
  CHECK_FALSE(allowed_on_channel(MessageType::local_sample, kChannelSession));
  for (MessageType t : {MessageType::local_join, MessageType::local_joined, MessageType::local_leave,
                        MessageType::local_message}) {
    CHECK(channel_of(t) == kChannelSession);
    CHECK(allowed_on_channel(t, kChannelSession));
    CHECK_FALSE(allowed_on_channel(t, kChannelPlayerSamples));
  }
  CHECK(may_send(Sender::client, MessageType::local_join));
  CHECK_FALSE(may_send(Sender::server, MessageType::local_join));
  CHECK(may_send(Sender::server, MessageType::local_joined));
  CHECK_FALSE(may_send(Sender::client, MessageType::local_joined));
  CHECK_FALSE(may_send(Sender::server, MessageType::local_sample));
}

TEST_CASE("local players: seats are 1 to 3, a refusal names why, a join names no reason") {
  Bytes out;
  CHECK(encode(Message{LocalJoin{0, "Mido"}}, out) == Error::bad_value);
  CHECK(encode(Message{LocalJoin{4, "Mido"}}, out) == Error::bad_value);
  CHECK(encode(Message{LocalJoin{1, ""}}, out) == Error::bad_value);
  CHECK(encode(Message{LocalJoin{1, std::string(17, 'a')}}, out) != Error::none);
  CHECK(encode(Message{LocalLeave{0}}, out) == Error::bad_value);
  CHECK(encode(Message{LocalJoined{1, 17, RefuseReason::server_full}}, out) == Error::bad_value);
  // A join with a reason byte, or a refusal without one, does not decode.
  Bytes joined = must_encode(LocalJoined{1, 5, RefuseReason::server_full});
  joined.back() = 3;
  CHECK(decode_bytes(joined) == Error::bad_value);
  Bytes refused = must_encode(LocalJoined{1, 0, RefuseReason::server_full});
  refused.back() = 0;
  CHECK(decode_bytes(refused) == Error::bad_value);
}

TEST_CASE("trial seats S3: LOCAL_MESSAGE carries a seat's DBNO_STATE and DBNO_REVIVE (protocol 27, no layout change)") {
  const DbnoStatus state{0, DbnoState::downed, 400, 1, 128, 50};
  const auto s = local_envelope(2, state);
  REQUIRE(s.has_value());
  REQUIRE(std::holds_alternative<LocalMessage>(*s));
  CHECK(std::get<LocalMessage>(*s).seat == 2);
  Message back;
  CHECK(decode(must_encode(*s), back) == Error::none);
  CHECK(local_inner(back) == Message{state});
  const auto r = local_envelope(1, DbnoRevive{0, 4, true});
  REQUIRE(r.has_value());
  CHECK(decode(must_encode(*r), back) == Error::none);
  CHECK(local_inner(back) == Message{DbnoRevive{0, 4, true}});
  CHECK_FALSE(local_envelope(1, DbnoThreat{0, true}).has_value());   // no DBNO_THREAT for a seat (design 4.4)
  CHECK_FALSE(local_envelope(1, Chat{0, "hi"}).has_value());          // chat still the connection's player's
}

TEST_CASE("local players: an envelope carries only its own kinds, whole, and never another envelope") {
  PlayerSample sample;
  sample.time = {5, 1};
  sample.position = Vec3{1.0f, 2.0f, 3.0f};
  const auto s = local_envelope(2, sample);
  REQUIRE(s.has_value());
  REQUIRE(std::holds_alternative<LocalSample>(*s));
  CHECK(std::get<LocalSample>(*s).seat == 2);
  CHECK(local_inner(*s) == Message{sample});
  const auto m = local_envelope(1, PlayerEquip{0, {}});
  REQUIRE(m.has_value());
  CHECK(std::holds_alternative<LocalMessage>(*m));
  CHECK(local_inner(*m) == Message{PlayerEquip{0, {}}});
  CHECK_FALSE(local_envelope(1, Chat{0, "hi"}).has_value());          // chat stays the connection's player's
  CHECK_FALSE(local_envelope(1, FlagSet{0, {}}).has_value());        // the world is the game's, not a seat's
  CHECK_FALSE(local_envelope(0, sample).has_value());                // no seat 0
  CHECK_FALSE(local_envelope(1, *s).has_value());                    // no envelope in an envelope
  CHECK_FALSE(local_inner(Message{Ping{1}}).has_value());
  // A wrong kind inside, written by hand, is refused on decode.
  Bytes body{1};
  const Bytes chat = must_encode(Chat{0, "hi"});
  body.insert(body.end(), chat.begin(), chat.end());
  Bytes wire{static_cast<std::uint8_t>(464 & 0xff), static_cast<std::uint8_t>(464 >> 8),
             static_cast<std::uint8_t>(body.size()), 0};
  wire.insert(wire.end(), body.begin(), body.end());
  CHECK(decode_bytes(wire) == Error::bad_value);
  // The right kind in the wrong envelope too: a sample in LOCAL_MESSAGE.
  Bytes body2{1};
  const Bytes sb = must_encode(sample);
  body2.insert(body2.end(), sb.begin(), sb.end());
  Bytes wire2{static_cast<std::uint8_t>(464 & 0xff), static_cast<std::uint8_t>(464 >> 8),
              static_cast<std::uint8_t>(body2.size()), 0};
  wire2.insert(wire2.end(), body2.begin(), body2.end());
  CHECK(decode_bytes(wire2) == Error::bad_value);
}

TEST_CASE("boss cutscene messages: types 520 and 521, on the session channel, both ways") {
  CHECK(static_cast<int>(MessageType::boss_scene) == 520);
  CHECK(static_cast<int>(MessageType::boss_heart) == 521);
  CHECK(channel_of(MessageType::boss_scene) == kChannelSession);
  CHECK(channel_of(MessageType::boss_heart) == kChannelSession);
  CHECK_FALSE(allowed_on_channel(MessageType::boss_heart, kChannelOwnership));

  Message scene = BossScene{0, "DodongoCavern", 1, BossSceneKind::intro_end, {24.0f, 73.4f, -77.5f}};
  CHECK(check_received(scene, Sender::client, kChannelSession) == Error::none);
  CHECK(set_sender(scene, 3));
  CHECK(check_received(scene, Sender::server, kChannelSession) == Error::none);
  Bytes b = must_encode(scene);
  Message back;
  REQUIRE(decode(b, back) == Error::none);
  CHECK(back == scene);

  Message claim = BossHeart{0, 4, false, 20};
  CHECK(check_received(claim, Sender::client, kChannelSession) == Error::none);
  b = must_encode(claim);
  REQUIRE(b.size() == kHeaderSize + 7);
  REQUIRE(decode(b, back) == Error::none);
  CHECK(back == claim);
  Message given = BossHeart{2, 4, true, 20};
  CHECK(check_received(given, Sender::server, kChannelSession) == Error::none);
  CHECK(check_received(given, Sender::client, kChannelSession) == Error::wrong_sender);  // a client names itself 0
}

TEST_CASE("BOSS_ALIVE: the host's save load, its bosses alive (row 159)") {
  const Message alive = BossAlive{0, 0x03e0, 0x0060};
  CHECK(type_of(alive) == MessageType::boss_alive);
  CHECK(static_cast<std::uint16_t>(MessageType::boss_alive) == 522);
  CHECK(channel_of(alive) == kChannelProgress);  // after the FLAG_RESET it follows
  CHECK(check_received(alive, Sender::client, kChannelProgress) == Error::none);
  CHECK(check_received(alive, Sender::client, kChannelSession) != Error::none);
  Message relayed = alive;
  CHECK(set_sender(relayed, 1));
  CHECK(check_received(relayed, Sender::server, kChannelProgress) == Error::none);
  Bytes b = must_encode(alive);
  CHECK(b.size() == kHeaderSize + 5);
  Message back;
  REQUIRE(decode(b, back) == Error::none);
  CHECK(back == alive);
  Bytes out;
  CHECK(encode(BossAlive{0, 0x0400, 0}, out) == Error::bad_value);       // past the ten bosses
  CHECK(encode(BossAlive{0, 0x0001, 0x0002}, out) == Error::bad_value);  // alive but not read
  CHECK(encode(BossAlive{kMaxPlayers + 1, 1, 1}, out) == Error::bad_value);
  CHECK(out.empty());
  b[kHeaderSize + 2] = 0x07;  // known's high byte (little end): bit 10, past the ten bosses
  CHECK(decode(b, back) == Error::bad_value);
  b = must_encode(alive);
  b[kHeaderSize + 3] = 0x01;  // alive's low byte: boss 0, not read by the host
  CHECK(decode(b, back) == Error::bad_value);
}

TEST_CASE("BOSS_SCENE start_in_ms: round trip, absent reads as 0 (build-boss-rally-pd)") {
  BossScene timed{0, "FireTemple", 4, BossSceneKind::intro_start, {-82.0f, 40.0f, 0.0f}};
  timed.start_in_ms = 250;
  Bytes b = must_encode(timed);
  Message back;
  REQUIRE(decode(b, back) == Error::none);
  CHECK(std::get<BossScene>(back).start_in_ms == 250);
  CHECK(back == Message{timed});
  // start_in_ms 0 is not written: the same body a 0.15.1 game writes and reads (2 bytes shorter), read back as 0.
  BossScene plain{0, "FireTemple", 4, BossSceneKind::intro_start, {-82.0f, 40.0f, 0.0f}};
  Bytes old = must_encode(plain);
  CHECK(old.size() + 2 == b.size());
  REQUIRE(decode(old, back) == Error::none);
  CHECK(std::get<BossScene>(back).start_in_ms == 0);
  CHECK(kProtocolVersion >= 28);
}

TEST_CASE("bad boss cutscene messages are refused") {
  Bytes out;
  CHECK(encode(BossScene{0, "", 0, BossSceneKind::intro_start, {}}, out) == Error::bad_value);
  CHECK(encode(BossScene{0, "X", kMaxSceneBoss + 1, BossSceneKind::intro_start, {}}, out) == Error::bad_value);
  CHECK(encode(BossScene{0, "X", 0, static_cast<BossSceneKind>(0), {}}, out) == Error::bad_value);
  CHECK(encode(BossScene{0, "X", 0, static_cast<BossSceneKind>(5), {}}, out) == Error::bad_value);
  CHECK(encode(BossScene{0, "X", 0, BossSceneKind::intro_start, {std::nanf(""), 0.0f, 0.0f}}, out) ==
        Error::bad_value);
  CHECK(encode(BossHeart{0, 0, false, 0}, out) == Error::bad_value);
  CHECK(encode(BossHeart{0, 0, false, kMaxBossHeartLife + 1}, out) == Error::bad_value);
  CHECK(encode(BossHeart{0, kMaxSceneBoss + 1, false, 16}, out) == Error::bad_value);
  CHECK(encode(BossHeart{kMaxPlayers + 1, 0, true, 16}, out) == Error::bad_value);
  CHECK(out.empty());

  Message back;
  Bytes b = must_encode(BossScene{0, "X", 0, BossSceneKind::intro_start, {}});
  b[kHeaderSize + 5] = 9;  // kind: after u8 player, u16 length + "X", u8 boss
  CHECK(decode(b, back) == Error::bad_value);
  b = must_encode(BossScene{0, "X", 0, BossSceneKind::intro_start, {}});
  b[kHeaderSize + 4] = kMaxSceneBoss + 1;  // boss
  CHECK(decode(b, back) == Error::bad_value);
  b = must_encode(BossHeart{0, 0, false, 16});
  b[kHeaderSize + 2] = 2;  // given
  CHECK(decode(b, back) == Error::bad_value);
  b = must_encode(BossHeart{0, 0, false, 16});
  b[kHeaderSize + 3] = 81;  // max life (u32 little end first byte)
  CHECK(decode(b, back) == Error::bad_value);
}

TEST_CASE("bomb hand-over messages round-trip and refuse bad values") {
  const ObjectId bomb{ObjectKind::made, 2, 99};
  const Message take = BombTake{bomb, 3};
  CHECK(check_received(take, Sender::client, kChannelOwnership) == Error::none);
  CHECK(check_received(take, Sender::server, kChannelOwnership) == Error::wrong_sender);
  Bytes b = must_encode(take);
  CHECK(b.size() == kHeaderSize + 12);
  Message back;
  REQUIRE(decode(b, back) == Error::none);
  CHECK(std::get<BombTake>(back) == std::get<BombTake>(take));

  const Message answer = BombAnswer{bomb, 4, BombRefusal::busy};
  CHECK(check_received(answer, Sender::server, kChannelOwnership) == Error::none);
  CHECK(check_received(answer, Sender::client, kChannelOwnership) == Error::wrong_sender);
  b = must_encode(answer);
  CHECK(b.size() == kHeaderSize + 13);
  REQUIRE(decode(b, back) == Error::none);
  CHECK(std::get<BombAnswer>(back) == std::get<BombAnswer>(answer));
  b[kHeaderSize + 12] = 0;  // no such refusal
  CHECK(decode(b, back) == Error::bad_value);
  b[kHeaderSize + 12] = kBombRefusalMax + 1;
  CHECK(decode(b, back) == Error::bad_value);

  const Message share = BombShare{true};
  CHECK(check_received(share, Sender::client, kChannelOwnership) == Error::none);
  CHECK(check_received(share, Sender::client, kChannelSession) != Error::none);
  b = must_encode(share);
  CHECK(b.size() == kHeaderSize + 1);
  REQUIRE(decode(b, back) == Error::none);
  CHECK(std::get<BombShare>(back).on);
  b[kHeaderSize] = 2;
  CHECK(decode(b, back) == Error::bad_value);

  // Only a made object can be taken.
  Bytes out;
  CHECK(encode(BombTake{ObjectId{ObjectKind::placed, 0, 5}, 0}, out) == Error::bad_value);
}

TEST_CASE("player lift messages: types 535 to 538, round-trip and refuse bad values") {
  const Message ask = LiftAsk{0, 2, 7};
  CHECK(check_received(ask, Sender::client, kChannelOwnership) == Error::none);
  CHECK(check_received(ask, Sender::client, kChannelSession) == Error::wrong_channel);
  CHECK(check_received(LiftAsk{1, 2, 0}, Sender::server, kChannelOwnership) == Error::none);
  Bytes b = must_encode(ask);
  CHECK(b.size() == kHeaderSize + 4);  // lift-model: u16 lift last
  Message back;
  REQUIRE(decode(b, back) == Error::none);
  CHECK(std::get<LiftAsk>(back) == std::get<LiftAsk>(ask));
  b[kHeaderSize + 1] = 0;  // nobody lifted
  CHECK(decode(b, back) == Error::bad_value);

  const Message answer = LiftAnswer{0, 1, LiftRefusal::event, 7};
  CHECK(check_received(answer, Sender::client, kChannelOwnership) == Error::none);
  b = must_encode(answer);
  CHECK(b.size() == kHeaderSize + 5);
  REQUIRE(decode(b, back) == Error::none);
  CHECK(std::get<LiftAnswer>(back) == std::get<LiftAnswer>(answer));
  b[kHeaderSize + 2] = kLiftRefusalMax + 1;
  CHECK(decode(b, back) == Error::bad_value);

  const Message place = LiftPlace{0, 3, LiftPhase::flying, {1.5f, 2.0f, -3.0f}, 7, {}, {}};
  CHECK(check_received(place, Sender::client, kChannelPlayerSamples) == Error::none);
  CHECK(check_received(place, Sender::client, kChannelOwnership) == Error::wrong_channel);
  b = must_encode(place);
  CHECK(b.size() == kHeaderSize + 17);
  REQUIRE(decode(b, back) == Error::none);
  CHECK(std::get<LiftPlace>(back) == std::get<LiftPlace>(place));
  b[kHeaderSize + 2] = 0;  // no such phase
  CHECK(decode(b, back) == Error::bad_value);
  b[kHeaderSize + 2] = kLiftPhaseMax + 1;
  CHECK(decode(b, back) == Error::bad_value);

  const Message share = LiftShare{true};
  CHECK(check_received(share, Sender::client, kChannelOwnership) == Error::none);
  CHECK(check_received(share, Sender::server, kChannelOwnership) == Error::wrong_sender);
  b = must_encode(share);
  CHECK(b.size() == kHeaderSize + 1);
  b[kHeaderSize] = 2;
  CHECK(decode(b, back) == Error::bad_value);

  // Nobody lifts, answers or places itself.
  Bytes out;
  CHECK(encode(LiftAsk{2, 2, 0}, out) == Error::bad_value);
  CHECK(encode(LiftAnswer{1, 1, LiftRefusal::none, 0}, out) == Error::bad_value);
  CHECK(encode(LiftPlace{0, 1, LiftPhase::held, {std::numeric_limits<float>::quiet_NaN(), 0, 0}, 0, {}, {}}, out) == Error::bad_value);
  Message self = LiftAsk{0, 2, 0};
  CHECK_FALSE(set_sender(self, 2));
  CHECK(set_sender(self, 1));
  CHECK(sender_of(self) == std::optional<std::uint8_t>(1));
}

// lift-model: the lift's number is the last u16 of LIFT_ASK, LIFT_ANSWER and LIFT_PLACE; a body without it (a game
// before it) reads as lift 0, which matches any lift.
TEST_CASE("player lift messages: the lift number, and a body without it") {
  const Message messages[] = {LiftAsk{0, 2, 0x1234}, LiftAnswer{0, 1, LiftRefusal::freed, 0x1234},
                              LiftPlace{0, 3, LiftPhase::landed, {1.0f, 2.0f, 3.0f}, 0x1234, {}, {}}};
  for (const Message& m : messages) {
    Bytes b = must_encode(m);
    Message back;
    REQUIRE(decode(b, back) == Error::none);
    CHECK(back == m);
    CHECK(b[b.size() - 2] == 0x34);  // little-endian, last
    CHECK(b[b.size() - 1] == 0x12);
    // Without the number: as an older game sends it.
    b.resize(b.size() - 2);
    const std::uint16_t length = static_cast<std::uint16_t>(b.size() - kHeaderSize);
    b[2] = static_cast<std::uint8_t>(length & 0xff);
    b[3] = static_cast<std::uint8_t>(length >> 8);
    REQUIRE(decode(b, back) == Error::none);
    std::visit(
        [](const auto& v) {
          using T = std::decay_t<decltype(v)>;
          if constexpr (std::is_same_v<T, LiftAsk> || std::is_same_v<T, LiftAnswer> || std::is_same_v<T, LiftPlace>) {
            CHECK(v.lift == 0);
          } else {
            FAIL("not a lift message");
          }
        },
        back);
    // One byte of a number: truncated, not read as a number.
    b.push_back(0x34);
    b[2] = static_cast<std::uint8_t>((length + 1) & 0xff);
    CHECK(decode(b, back) == Error::truncated);
  }
}

// lift-view-0131: a held place carries its hold (the lifter's frame) after the lift number; only a held one.
TEST_CASE("player lift messages: a held place carries its hold") {
  LiftPlace held{0, 3, LiftPhase::held, {1.0f, 2.0f, 3.0f}, 0x1234, {}, LiftHold{{0.1f, 1.2f, 0.4f}, {0.6f, 0.0f, 0.8f}}};
  Bytes b = must_encode(Message{held});
  CHECK(b.size() == kHeaderSize + 17 + 20);
  Message back;
  REQUIRE(decode(b, back) == Error::none);
  CHECK(std::get<LiftPlace>(back) == held);
  CHECK_FALSE(std::get<LiftPlace>(back).velocity.has_value());
  Bytes out;
  LiftPlace flying = held;
  flying.phase = LiftPhase::flying;  // only a held place has a hold
  CHECK(encode(Message{flying}, out) == Error::bad_value);
  LiftPlace bad = held;
  bad.hold->facing = Vec3{0.0f, 0.0f, 0.2f};  // not a unit facing
  CHECK(encode(Message{bad}, out) == Error::bad_value);
  bad = held;
  bad.hold->offset[0] = std::numeric_limits<float>::infinity();
  CHECK(encode(Message{bad}, out) == Error::bad_value);
  // A cut hold does not decode.
  b.resize(b.size() - 4);
  const std::uint16_t length = static_cast<std::uint16_t>(b.size() - kHeaderSize);
  b[2] = static_cast<std::uint8_t>(length & 0xff);
  b[3] = static_cast<std::uint8_t>(length >> 8);
  CHECK(decode(b, back) != Error::none);
}

// lift-throw-0131-2: a throw's first flying place carries the throw velocity after the lift number; a place without
// it (every other place, and every game before it) reads as none.
TEST_CASE("player lift messages: a throw's flying place carries its velocity") {
  const LiftPlace thrown{0, 3, LiftPhase::flying, {1.0f, 2.0f, 3.0f}, 0x1234, Vec3{4.5f, 0.0f, -2.0f}, {}};
  Bytes b = must_encode(Message{thrown});
  CHECK(b.size() == kHeaderSize + 17 + 12);
  Message back;
  REQUIRE(decode(b, back) == Error::none);
  CHECK(std::get<LiftPlace>(back) == thrown);
  REQUIRE(std::get<LiftPlace>(back).velocity.has_value());
  CHECK((*std::get<LiftPlace>(back).velocity)[0] == 4.5f);
  // A plain place: no velocity on the wire, none read.
  LiftPlace plain = thrown;
  plain.velocity.reset();
  b = must_encode(Message{plain});
  CHECK(b.size() == kHeaderSize + 17);
  REQUIRE(decode(b, back) == Error::none);
  CHECK_FALSE(std::get<LiftPlace>(back).velocity.has_value());
  // Only a flying place is thrown; a velocity must be finite; a cut velocity is truncated.
  Bytes out;
  LiftPlace held = thrown;
  held.phase = LiftPhase::held;
  CHECK(encode(Message{held}, out) == Error::bad_value);
  LiftPlace nan = thrown;
  nan.velocity = Vec3{std::numeric_limits<float>::quiet_NaN(), 0.0f, 0.0f};
  CHECK(encode(Message{nan}, out) == Error::bad_value);
  b = must_encode(Message{thrown});
  b[kHeaderSize + 2] = static_cast<std::uint8_t>(LiftPhase::landed);  // a landed place with a velocity
  CHECK(decode(b, back) == Error::bad_value);
  b = must_encode(Message{thrown});
  b.resize(b.size() - 4);
  const std::uint16_t length = static_cast<std::uint16_t>(b.size() - kHeaderSize);
  b[2] = static_cast<std::uint8_t>(length & 0xff);
  b[3] = static_cast<std::uint8_t>(length >> 8);
  CHECK(decode(b, back) == Error::truncated);
}

TEST_CASE("pvp on real bodies: types 540 to 542, round-trip and refuse bad values") {
  PvpStrike strike;
  strike.victim = 2;
  strike.seq = 7;
  strike.seen_us = 123456789012ull;
  for (std::size_t i = 0; i < kPvpKindWords; ++i) strike.kind[i] = 0x1000u + static_cast<std::uint32_t>(i);
  strike.amount = 4;
  strike.source = PvpSource::shot;
  strike.object = ObjectId{ObjectKind::made, 1, 42};  // made by player 1, the attacker once relayed
  strike.at = {1.0f, 2.0f, 3.0f};
  strike.copy_at = {1.5f, 2.0f, 3.0f};
  strike.from = {-1.0f, 0.0f, 4.0f};
  const Message m = strike;
  CHECK(check_received(m, Sender::client, kChannelOwnership) == Error::none);
  CHECK(check_received(m, Sender::client, kChannelSession) == Error::wrong_channel);
  Bytes b = must_encode(m);
  CHECK(b.size() == kHeaderSize + 109);
  Message back;
  REQUIRE(decode(b, back) == Error::none);
  CHECK(std::get<PvpStrike>(back) == strike);
  Bytes bad = b;
  bad[kHeaderSize + 62] = 0;  // no such source
  CHECK(decode(bad, back) == Error::bad_value);
  bad = b;
  bad[kHeaderSize + 62] = kPvpSourceMax + 1;
  CHECK(decode(bad, back) == Error::bad_value);
  bad = b;
  bad[kHeaderSize + 58] = 81;  // amount over 80 (little end first)
  CHECK(decode(bad, back) == Error::bad_value);
  bad = b;
  bad[kHeaderSize + 63] = 0;  // a shot naming a placed object
  CHECK(decode(bad, back) == Error::bad_value);
  bad = b;
  bad[kHeaderSize + 1] = 0;  // nobody struck
  CHECK(decode(bad, back) == Error::bad_value);

  PvpResult result;
  result.attacker = 1;
  result.seq = 7;
  result.outcome = PvpOutcome::guarded;
  result.life = 12;
  result.kind = strike.kind;
  result.at = strike.at;
  const Message r = result;
  CHECK(check_received(r, Sender::client, kChannelOwnership) == Error::none);
  CHECK(check_received(PvpResult{3, 1, 7, PvpOutcome::taken, 2, 10, {}, {}}, Sender::server, kChannelOwnership) ==
        Error::none);
  b = must_encode(r);
  CHECK(b.size() == kHeaderSize + 71);
  REQUIRE(decode(b, back) == Error::none);
  CHECK(std::get<PvpResult>(back) == result);
  bad = b;
  bad[kHeaderSize + 6] = kPvpOutcomeMax + 1;
  CHECK(decode(bad, back) == Error::bad_value);

  const Message native = PvpNative{0, true};
  CHECK(check_received(native, Sender::client, kChannelOwnership) == Error::none);
  CHECK(check_received(PvpNative{2, true}, Sender::server, kChannelOwnership) == Error::none);
  CHECK(check_received(PvpNative{2, true}, Sender::client, kChannelOwnership) == Error::wrong_sender);
  b = must_encode(native);
  CHECK(b.size() == kHeaderSize + 2);
  b[kHeaderSize + 1] = 2;
  CHECK(decode(b, back) == Error::bad_value);

  // Nobody strikes itself or answers itself; places must be finite.
  Bytes out;
  PvpStrike self_strike = strike;
  self_strike.player_number = 2;
  CHECK(encode(self_strike, out) == Error::bad_value);
  PvpStrike nan = strike;
  nan.copy_at[1] = std::numeric_limits<float>::quiet_NaN();
  CHECK(encode(nan, out) == Error::bad_value);
  CHECK(encode(PvpResult{1, 1, 0, PvpOutcome::taken, 0, 0, {}, {}}, out) == Error::bad_value);
  CHECK(encode(PvpResult{0, 1, 0, PvpOutcome::taken, 0, 81, {}, {}}, out) == Error::bad_value);
  PvpStrike sword = strike;
  sword.source = PvpSource::sword;
  CHECK(encode(sword, out) == Error::bad_value);  // a sword names no object
  sword.object = ObjectId{};
  CHECK(encode(sword, out) == Error::none);
  Message relayed = strike;
  CHECK_FALSE(set_sender(relayed, 2));
  CHECK(set_sender(relayed, 1));
  CHECK(sender_of(relayed) == std::optional<std::uint8_t>(1));
  Message answered = result;
  CHECK_FALSE(set_sender(answered, 1));
  CHECK(set_sender(answered, 2));
}

TEST_CASE("object components 25-28 carry keyed values (protocol 18, sync plan S1)") {
  CHECK(kProtocolVersion >= 18);  // one bump for the whole sync plan: 25-28 kept by the server (19: the seed gate)
  CHECK(static_cast<int>(ObjectComponent::brain) == 25);
  CHECK(static_cast<int>(ObjectComponent::plugs) == 26);
  CHECK(static_cast<int>(ObjectComponent::clocks) == 27);
  CHECK(static_cast<int>(ObjectComponent::events) == 28);
  ObjectSample s{0, test::kPlacedId, 3, {}};
  s.state.time = {100, 1};
  s.state.plugs = KeyedValues{true, {{7, 1, std::int32_t{1}}, {7, 2, std::int32_t{-5}}, {9, 1, 2.5f}}};
  s.state.clocks = KeyedValues{false, {{3, 0xc0, Vec3{1, 2, 3}}, {3, 0xc4, KeyedRemove{}}}};
  s.state.events = KeyedValues{true, {{0x1234567890abcdefull, 0xffffffffu, std::uint64_t{123456789012}}}};
  s.state.brain = KeyedValues{false, {{0, 0x9e3779b9u, std::int32_t{3}}, {0, 0xa1b2c3d4u, std::int32_t{1}}}};
  const Bytes bytes = must_encode(s);
  Message back;
  REQUIRE(decode(bytes, back) == Error::none);
  CHECK(std::get<ObjectSample>(back) == s);
  // An older build skips each by its length: the same sample with the ids turned into ones it does not know.
  ObjectSample older = s;
  older.state.plugs.reset();
  older.state.clocks.reset();
  older.state.events.reset();
  older.state.brain.reset();
  Bytes probe = bytes;
  int patched = 0;
  // The time component comes first (4 + 12 bytes after the message header); walk the component headers.
  ObjectState time_only{};
  time_only.time = {100, 1};
  const Bytes header = must_encode(ObjectSample{0, test::kPlacedId, 3, time_only});
  for (std::size_t at = header.size(); at + 4 <= probe.size();) {
    const std::uint16_t id = static_cast<std::uint16_t>(probe[at] | (probe[at + 1] << 8));
    const std::uint16_t length = static_cast<std::uint16_t>(probe[at + 2] | (probe[at + 3] << 8));
    if (id >= 25 && id <= 28) {
      probe[at] = static_cast<std::uint8_t>(id + 32);  // 57-60: ids no build knows (41 is anim_plays since protocol 28)
      ++patched;
    }
    at += 4 + length;
  }
  CHECK(patched == 4);
  REQUIRE(decode(probe, back) == Error::none);
  CHECK(std::get<ObjectSample>(back) == older);
  // Refused: keys not rising or twice, a remove in a full list, a float not finite, more than kMaxKeyedValues.
  Bytes out;
  ObjectSample bad = s;
  bad.state.clocks.reset();
  bad.state.events.reset();
  bad.state.brain.reset();
  bad.state.plugs = KeyedValues{false, {{7, 2, std::int32_t{1}}, {7, 1, std::int32_t{1}}}};
  CHECK(encode(bad, out) == Error::bad_value);
  bad.state.plugs = KeyedValues{false, {{7, 1, std::int32_t{1}}, {7, 1, std::int32_t{2}}}};
  CHECK(encode(bad, out) == Error::bad_value);
  bad.state.plugs = KeyedValues{true, {{7, 1, KeyedRemove{}}}};
  CHECK(encode(bad, out) == Error::bad_value);
  bad.state.plugs = KeyedValues{false, {{7, 1, std::numeric_limits<float>::infinity()}}};
  CHECK(encode(bad, out) == Error::bad_value);
  bad.state.plugs = KeyedValues{false, {{7, 1, Vec3{0, std::numeric_limits<float>::quiet_NaN(), 0}}}};
  CHECK(encode(bad, out) == Error::bad_value);
  bad.state.plugs = KeyedValues{false, {}};
  for (std::uint32_t i = 0; i <= kMaxKeyedValues; ++i) bad.state.plugs->values.push_back({1, i, std::int32_t{0}});
  CHECK(encode(bad, out) == Error::bad_value);
  bad.state.plugs->values.pop_back();
  CHECK(encode(bad, out) == Error::none);  // kMaxKeyedValues fit
  // The decoder refuses an unknown value type and a mode other than 0 or 1.
  bad.state.plugs = KeyedValues{false, {{7, 1, std::int32_t{1}}}};
  Bytes raw = must_encode(bad);
  raw[raw.size() - 5] = 5;  // the type byte before the s32
  CHECK(decode_bytes(raw) == Error::bad_value);
  raw = must_encode(bad);
  raw[raw.size() - 1 - 4 - 1 - 4 - 8 - 2] = 2;  // the mode byte
  CHECK(decode_bytes(raw) == Error::bad_value);
}

TEST_CASE("keyed values merge: a full list replaces, a delta changes the keys it names (protocol 18)") {
  std::size_t dropped = 0;
  const KeyedValues kept{true, {{1, 1, std::int32_t{1}}, {1, 2, std::int32_t{2}}, {2, 1, 1.5f}}};
  // A delta: one changed, one removed, one added (in key order), the rest kept.
  KeyedValues merged = MergeKeyed(&kept, KeyedValues{false, {{1, 1, std::int32_t{9}}, {1, 2, KeyedRemove{}},
                                                              {1, 5, std::uint64_t{77}}}},
                                  dropped);
  CHECK(merged == KeyedValues{true, {{1, 1, std::int32_t{9}}, {1, 5, std::uint64_t{77}}, {2, 1, 1.5f}}});
  // A full list replaces all; a remove of a key not kept changes nothing.
  merged = MergeKeyed(&kept, KeyedValues{true, {{3, 3, std::int32_t{3}}}}, dropped);
  CHECK(merged == KeyedValues{true, {{3, 3, std::int32_t{3}}}});
  merged = MergeKeyed(nullptr, KeyedValues{false, {{4, 4, KeyedRemove{}}, {5, 5, std::int32_t{5}}}}, dropped);
  CHECK(merged == KeyedValues{true, {{5, 5, std::int32_t{5}}}});
  CHECK(dropped == 0);
  // Past kMaxKeyedValues new keys are left out and counted; changes to kept keys still go in.
  KeyedValues full{true, {}};
  for (std::uint32_t i = 0; i < kMaxKeyedValues; ++i) full.values.push_back({1, i, std::int32_t{0}});
  merged = MergeKeyed(&full, KeyedValues{false, {{1, 0, std::int32_t{8}}, {2, 0, std::int32_t{1}}}}, dropped);
  CHECK(merged.values.size() == kMaxKeyedValues);
  CHECK(merged.values.front().value == KeyedData{std::int32_t{8}});
  CHECK(dropped == 1);
  // KeepKeyed: a list the new state lacks stays as kept; one it has is merged; others are left alone.
  ObjectState old;
  old.plugs = kept;
  old.events = KeyedValues{true, {{9, 9, std::uint64_t{1}}}};
  old.brain = KeyedValues{true, {{0, 5, std::int32_t{2}}}};
  ObjectState next;
  next.plugs = KeyedValues{false, {{2, 1, KeyedRemove{}}}};
  next.position = Vec3{1, 2, 3};
  CHECK(KeepKeyed(&old, next) == 0);
  CHECK(next.plugs == KeyedValues{true, {{1, 1, std::int32_t{1}}, {1, 2, std::int32_t{2}}}});
  CHECK(next.events == old.events);
  CHECK(next.brain == old.brain);
  CHECK_FALSE(next.clocks);
  CHECK(next.position == Vec3{1, 2, 3});
}

TEST_CASE("player sample: the row 307 AS variables round trip, an older build skips them") {
  PlayerSample s;
  s.time = {100, 1};
  s.animation = Animation{"Move", 3.0f, 1.0f};
  s.as_vars = AsVars{0.8f, 4.5f, 4.25f, static_cast<std::uint8_t>(kAsVarLeftStickInput | kAsVarDash | 0x80), std::nullopt,
                    std::nullopt};
  const Bytes raw = encoded_sample(s);
  Message back;
  REQUIRE(decode(raw, back) == Error::none);
  CHECK(std::get<PlayerSample>(back) == s);  // bits kept raw, 0x80 (unknown) too
  // The component is written last: u16 id 8, u16 length 13, 3 x f32 + u8. An older build does not know id 8.
  REQUIRE(raw.size() > 17);
  const std::size_t at = raw.size() - 17;
  CHECK(raw[at] == 8);
  CHECK(raw[at + 2] == 13);
  Bytes older = raw;
  older[at] = 200;
  PlayerSample without = s;
  without.as_vars.reset();
  REQUIRE(decode(older, back) == Error::none);
  CHECK(std::get<PlayerSample>(back) == without);
  // Floats must be finite, on encode and on the wire.
  PlayerSample bad = s;
  bad.as_vars->xz_speed = std::numeric_limits<float>::quiet_NaN();
  CHECK(encode(Message{bad}) == std::nullopt);
  Bytes wire = raw;
  wire[raw.size() - 3] = 0x80;  // xz_speed's top bytes to 0x7F80: +infinity
  wire[raw.size() - 2] = 0x7F;
  CHECK(decode_bytes(wire) == Error::bad_value);
}

TEST_CASE("player sample: row 324's s32 AS variables ride in their own component, an older build skips it") {
  PlayerSample s;
  s.time = {100, 1};
  s.as_vars = AsVars{0.0f, 0.0f, 0.0f, kAsVarServiceWait, std::nullopt, std::nullopt};
  s.as_vars->ints = std::array<std::int32_t, kAsVarIntNames.size()>{-3};
  const Bytes raw = encoded_sample(s);
  Message back;
  REQUIRE(decode(raw, back) == Error::none);
  CHECK(std::get<PlayerSample>(back) == s);
  // Written last: u16 id 9, u16 length, one s32 a name. An older build skips id 9 and keeps the rest.
  constexpr std::size_t kIntsLen = 4 * kAsVarIntNames.size();
  REQUIRE(raw.size() > 4 + kIntsLen);
  const std::size_t at = raw.size() - 4 - kIntsLen;
  CHECK(raw[at] == 9);
  CHECK(raw[at + 2] == kIntsLen);
  // carry-walk-fable-4: an older sender's component holds the first name only: the others arrive as unsent.
  Bytes one = raw;
  one[at + 2] = 4;  // (the bytes after it become a component this build does not know: id 201, 8 bytes)
  one[at + 8] = 201;
  one[at + 9] = 0;
  one[at + 10] = 8;
  one[at + 11] = 0;
  PlayerSample first_only = s;
  first_only.as_vars->ints->fill(kAsVarIntUnsent);
  (*first_only.as_vars->ints)[0] = -3;
  REQUIRE(decode(one, back) == Error::none);
  CHECK(std::get<PlayerSample>(back) == first_only);
  Bytes older = raw;
  older[at] = 201;
  PlayerSample without = s;
  without.as_vars->ints.reset();
  REQUIRE(decode(older, back) == Error::none);
  CHECK(std::get<PlayerSample>(back) == without);
  // A component shorter than one s32 a name is refused.
  Bytes cut = raw;
  cut[at + 2] = 2;
  cut.resize(at + 4 + 2);
  CHECK(decode_bytes(cut) != Error::none);
}

TEST_CASE("player sample: row 380's Move variables ride in their own component, an older build skips it") {
  PlayerSample s;
  s.time = {100, 1};
  s.as_vars = AsVars{1.0f, 0.0f, 0.0f, 0, std::array<std::int32_t, kAsVarIntNames.size()>{2}, AsMove{}};
  for (std::size_t i = 0; i < kAsVarMoveFloatNames.size(); ++i) s.as_vars->move->f[i] = 0.5f + static_cast<float>(i);
  s.as_vars->move->bits = (1u << 6) | 0x80000000u;  // IsIce, and a newer build's bit (kept raw)
  const Bytes raw = encoded_sample(s);
  Message back;
  REQUIRE(decode(raw, back) == Error::none);
  CHECK(std::get<PlayerSample>(back) == s);
  // Written last: u16 id 10, u16 length 49 = u8 count 11 + 11 x f32 + u32 bits.
  constexpr std::size_t kLen = 1 + 4 * kAsVarMoveFloatNames.size() + 4;
  static_assert(kLen == 49);
  REQUIRE(raw.size() > kLen + 4);
  const std::size_t at = raw.size() - kLen - 4;
  CHECK(raw[at] == 10);
  CHECK(raw[at + 2] == kLen);
  CHECK(raw[at + 4] == kAsVarMoveFloatNames.size());
  // An older build skips id 10 and keeps the rest (row 307's and 324's values).
  Bytes older = raw;
  older[at] = 202;
  PlayerSample without = s;
  without.as_vars->move.reset();
  REQUIRE(decode(older, back) == Error::none);
  CHECK(std::get<PlayerSample>(back) == without);
  // A newer build with one more name: it is read and dropped, the bits still arrive.
  Bytes newer = raw;
  newer.insert(newer.end() - 4, {0x00, 0x00, 0x80, 0x3f});  // a 12th float, 1.0
  newer[at + 2] = static_cast<std::uint8_t>(kLen + 4);
  newer[at + 4] = static_cast<std::uint8_t>(kAsVarMoveFloatNames.size() + 1);
  const std::uint16_t body = static_cast<std::uint16_t>(newer[2] | (newer[3] << 8)) + 4;
  newer[2] = static_cast<std::uint8_t>(body);
  newer[3] = static_cast<std::uint8_t>(body >> 8);
  REQUIRE(decode(newer, back) == Error::none);
  CHECK(std::get<PlayerSample>(back) == s);
  // Fewer names than this build knows, or a length that does not match the count: refused.
  Bytes fewer = raw;
  fewer[at + 4] = static_cast<std::uint8_t>(kAsVarMoveFloatNames.size() - 1);
  CHECK(decode_bytes(fewer) == Error::bad_length);
  // Floats must be finite, on encode and on the wire.
  PlayerSample bad = s;
  bad.as_vars->move->f[3] = std::numeric_limits<float>::infinity();
  CHECK(encode(Message{bad}) == std::nullopt);
  Bytes wire = raw;
  wire[at + 5 + 3] = 0x7f;  // the first float's top bytes to 0x7FC0: NaN
  wire[at + 5 + 2] = 0xc0;
  CHECK(decode_bytes(wire) == Error::bad_value);
  // Only the move values set (row 307 values at rest): they round trip.
  PlayerSample only_move;
  only_move.time = {100, 2};
  only_move.as_vars = AsVars{};
  only_move.as_vars->move = AsMove{};
  only_move.as_vars->move->f[0] = 1.0f;
  REQUIRE(decode(encoded_sample(only_move), back) == Error::none);
  CHECK(std::get<PlayerSample>(back) == only_move);
  // Row 501 (design-fix-501 F4b): EquipShield is bit 7, in the same u32 (no length or number change); with and
  // without it the sample round trips, and an older sender's sample simply has the bit 0.
  static_assert(kAsVarMoveBools.size() == 8 && kAsVarMoveBools[7] == "EquipShield");
  for (const std::uint32_t bits : {0u, 1u << 7, (1u << 7) | (1u << 6)}) {
    PlayerSample shield = s;
    shield.as_vars->move->bits = bits;
    REQUIRE(decode(encoded_sample(shield), back) == Error::none);
    CHECK(std::get<PlayerSample>(back) == shield);
    CHECK(encoded_sample(shield).size() == raw.size());
  }
}

TEST_CASE("player form + form moves: types 570/571, session and samples channels, both ways (row 342 P3)") {
  CHECK(static_cast<std::uint16_t>(MessageType::player_form) == 570);
  CHECK(static_cast<std::uint16_t>(MessageType::form_moves) == 571);
  CHECK(channel_of(MessageType::player_form) == kChannelSession);
  CHECK(channel_of(MessageType::form_moves) == kChannelPlayerSamples);
  CHECK(allowed_on_channel(MessageType::player_form, kChannelSession));
  CHECK_FALSE(allowed_on_channel(MessageType::player_form, kChannelPlayerSamples));
  CHECK(allowed_on_channel(MessageType::form_moves, kChannelPlayerSamples));
  CHECK_FALSE(allowed_on_channel(MessageType::form_moves, kChannelSession));
  for (MessageType t : {MessageType::player_form, MessageType::form_moves}) {
    CHECK(may_send(Sender::client, t));
    CHECK(may_send(Sender::server, t));
  }

  Message back;
  const PlayerForm on{0, 3, true, "Enemy_Stalchild", "HyruleField"};
  const Bytes b = must_encode(Message{on});
  CHECK(b.size() == 4 + 1 + 4 + 1 + (2 + 15) + (2 + 11));  // type, length; player, epoch, on, two u16-sized strings
  REQUIRE(decode(b, back) == Error::none);
  CHECK(back == Message{on});
  CHECK(check_received(Message{on}, Sender::client, kChannelSession) == Error::none);
  PlayerForm relayed = on;
  relayed.player_number = 2;
  CHECK(check_received(Message{relayed}, Sender::client, kChannelSession) == Error::wrong_sender);
  CHECK(check_received(Message{relayed}, Sender::server, kChannelSession) == Error::none);
  const PlayerForm off{2, 3, false, "", ""};
  REQUIRE(decode(must_encode(Message{off}), back) == Error::none);
  CHECK(back == Message{off});

  Bytes out;
  PlayerForm bad = on;
  bad.epoch = 0;
  CHECK(encode(Message{bad}, out) == Error::bad_value);
  bad = on;
  bad.kind.clear();
  CHECK(encode(Message{bad}, out) == Error::bad_value);  // on needs a kind
  bad = on;
  bad.scene.clear();
  CHECK(encode(Message{bad}, out) == Error::bad_value);  // and a scene
  bad = off;
  bad.kind = "Enemy_Stalchild";
  CHECK(encode(Message{bad}, out) == Error::bad_value);  // off has no kind
  bad = on;
  bad.kind = std::string(kMaxActorNameChars + 1, 'a');
  CHECK(encode(Message{bad}, out) != Error::none);
  Bytes on_byte = b;
  on_byte[4 + 1 + 4] = 2;  // the on byte: 0 or 1 only
  CHECK(decode(on_byte, back) == Error::bad_value);

  BossAction walk{0x2a, 0, 0x1, {Vec3{1.0f, 2.0f, 3.0f}, std::nullopt, std::nullopt}, std::nullopt, true};
  BossAction swing{0x2b, 0, 0, {}, std::array<float, 2>{0.5f, -1.0f}, false};
  const FormMoves moves{0, 3, 9, {FormMove{8, walk, ""}, FormMove{9, swing, "Fast"}}};
  const Bytes mb = must_encode(Message{moves});
  // player, epoch, seq, count; per move seq + verb, slot, flags, mask + floats (3 for walk, 2 for swing), then its
  // variation (u16 length + chars: design-form-actions-all P2)
  CHECK(mb.size() == 4 + 1 + 4 + 4 + 1 + (4 + 4 + 4 + 2 + 1 + 12 + 2) + (4 + 4 + 4 + 2 + 1 + 8 + 2 + 4));
  REQUIRE(decode(mb, back) == Error::none);
  CHECK(back == Message{moves});
  CHECK(check_received(Message{moves}, Sender::client, kChannelPlayerSamples) == Error::none);

  FormMoves bad_moves = moves;
  bad_moves.epoch = 0;
  CHECK(encode(Message{bad_moves}, out) == Error::bad_value);
  bad_moves = moves;
  bad_moves.recent[1].seq = 8;  // not rising
  CHECK(encode(Message{bad_moves}, out) == Error::bad_value);
  bad_moves = moves;
  bad_moves.seq = 8;  // a move above seq
  CHECK(encode(Message{bad_moves}, out) == Error::bad_value);
  bad_moves = moves;
  bad_moves.recent[0].seq = 0;
  CHECK(encode(Message{bad_moves}, out) == Error::bad_value);
  bad_moves = moves;
  bad_moves.recent[0].action.places[0] = Vec3{std::numeric_limits<float>::quiet_NaN(), 0.0f, 0.0f};
  CHECK(encode(Message{bad_moves}, out) == Error::bad_value);
  // design-form-actions-all P2: a bad variation name drops the whole message.
  bad_moves = moves;
  bad_moves.recent[1].variant = "Has space";
  CHECK(encode(Message{bad_moves}, out) == Error::bad_value);
  bad_moves.recent[1].variant = std::string(kMaxBossVariantChars + 1, 'a');
  CHECK(encode(Message{bad_moves}, out) == Error::bad_value);
  Bytes bad_name = mb;
  bad_name[bad_name.size() - 2] = ' ';  // ("Fast" -> "Fa t" on the wire)
  CHECK(decode(bad_name, back) == Error::bad_value);
  bad_moves = moves;
  bad_moves.recent[1].variant = std::string(kMaxBossVariantChars, 'a');
  CHECK(encode(Message{bad_moves}, out) == Error::none);
  bad_moves = FormMoves{0, 1, 20, {}};
  for (std::uint32_t s = 11; s <= 20; ++s) bad_moves.recent.push_back(FormMove{s, walk, ""});
  CHECK(encode(Message{bad_moves}, out) == Error::bad_value);  // more than kMaxBossChanges
  Bytes count_byte = mb;
  count_byte[4 + 1 + 4 + 4] = static_cast<std::uint8_t>(kMaxBossChanges + 1);
  CHECK(decode(count_byte, back) == Error::bad_value);
  Bytes short_moves = mb;
  short_moves.pop_back();
  CHECK(decode(short_moves, back) != Error::none);
}

TEST_CASE("scene enemies: SCENE_ENEMIES 482, from the server only, every refused field") {
  CHECK(static_cast<std::uint16_t>(MessageType::scene_enemies) == 482);
  CHECK(kProtocolVersion >= 30);  // no bump: an older game skips it, an older server never sends it
  CHECK(channel_of(MessageType::scene_enemies) == kChannelSession);
  CHECK(may_send(Sender::server, MessageType::scene_enemies));
  CHECK_FALSE(may_send(Sender::client, MessageType::scene_enemies));
  Bytes out;
  Message back;
  const auto refused = [&](const Message& m) { return encode(m, out) == Error::bad_value; };
  const auto reads = [&](const Message& m) { return decode(must_encode(m), back) == Error::none && back == m; };
  CHECK(reads(SceneEnemies{}));
  CHECK(reads(SceneEnemies{"Field", 0}));
  CHECK(reads(SceneEnemies{"Field", 101}));
  CHECK(reads(SceneEnemies{"Field", kMaxCountPct}));
  CHECK(refused(SceneEnemies{"Field", 1}));
  CHECK(refused(SceneEnemies{"Field", 100}));
  CHECK(refused(SceneEnemies{"Field", kMaxCountPct + 1}));
  CHECK(refused(SceneEnemies{"", 150}));  // a count of no scene
  Bytes b = must_encode(Message{SceneEnemies{"Field", 150}});
  b[b.size() - 2] = 100;
  CHECK(decode(b, back) == Error::bad_value);
  // An older game: a type of this block it does not know is skipped whole, nothing else happens.
  Message old;
  CHECK(stage0_decode(must_encode(Message{SceneEnemies{"Field", 150}}), old) == Error::unknown_type);
}

TEST_CASE("heroes villains: MALICE_STATE 600 and RAISE_ASK 601 (protocol 30), who sends what, every refused field") {
  CHECK(static_cast<std::uint16_t>(MessageType::malice_state) == 600);
  CHECK(static_cast<std::uint16_t>(MessageType::raise_ask) == 601);
  CHECK(kProtocolVersion >= 30);
  for (MessageType type : {MessageType::malice_state, MessageType::raise_ask}) {
    CHECK(channel_of(type) == kChannelSession);
    CHECK(allowed_on_channel(type, kChannelSession));
    CHECK_FALSE(allowed_on_channel(type, kChannelOwnership));
  }
  CHECK(may_send(Sender::server, MessageType::malice_state));
  CHECK_FALSE(may_send(Sender::client, MessageType::malice_state));
  CHECK(may_send(Sender::client, MessageType::raise_ask));
  CHECK_FALSE(may_send(Sender::server, MessageType::raise_ask));

  Bytes out;
  Message back;
  const auto refused = [&](const Message& m) { return encode(m, out) == Error::bad_value; };
  const auto reads = [&](const Message& m) { return decode(must_encode(m), back) == Error::none && back == m; };
  CHECK(reads(MaliceState{2, 0, 0, PossessReason::none}));
  CHECK(reads(MaliceState{2, kMaxMalicePoints, 255, PossessReason::no_malice}));
  CHECK(check_received(Message{MaliceState{2, 1, 0, PossessReason::none}}, Sender::server, kChannelSession) ==
        Error::none);
  CHECK(refused(MaliceState{0, 0, 0, PossessReason::none}));                          // nobody's
  CHECK(refused(MaliceState{2, kMaxMalicePoints + 1, 0, PossessReason::none}));
  CHECK(refused(MaliceState{2, 0, 0, PossessReason::no_malice}));                     // a reason with no ask
  CHECK(refused(MaliceState{2, 0, 1, static_cast<PossessReason>(kMaxRaiseReason + 1)}));
  Bytes state = must_encode(Message{MaliceState{2, 0, 1, PossessReason::range}});
  state.back() = kMaxRaiseReason + 1;
  CHECK(decode(state, back) == Error::bad_value);

  const RaiseAsk ask{0, 1, "Enemy_Moblin", {1.0f, 0.0f, -2.0f}};
  CHECK(reads(ask));
  CHECK(check_received(Message{ask}, Sender::client, kChannelSession) == Error::none);
  RaiseAsk bad = ask;
  bad.ask = 0;
  CHECK(refused(bad));
  bad = ask;
  bad.kind.clear();
  CHECK(refused(bad));
  bad.kind = std::string(kMaxActorNameChars + 1, 'x');
  CHECK(encode(Message{bad}, out) != Error::none);
  bad = ask;
  bad.at[2] = std::numeric_limits<float>::quiet_NaN();
  CHECK(refused(bad));
  // The new reason is a raise's only: POSSESS_STATE still refuses it.
  CHECK(refused(PossessState{2, ObjectId{ObjectKind::placed, 0, 7}, 0, PossessStatus::refused, PossessReason::no_malice,
                             0, 0}));
}

TEST_CASE("heroes villains: types 580 to 584, session channel, who sends what, every refused field") {
  CHECK(static_cast<std::uint16_t>(MessageType::side_pick) == 580);
  CHECK(static_cast<std::uint16_t>(MessageType::round_state) == 584);
  CHECK(kProtocolVersion >= 24);  // 24 took types 580-584; 25 (bpt 6a parts_join, clock-gate held) keeps them
  for (MessageType type : {MessageType::side_pick, MessageType::side_state, MessageType::possess_ask,
                           MessageType::possess_state, MessageType::round_state}) {
    CHECK(channel_of(type) == kChannelSession);
    CHECK(allowed_on_channel(type, kChannelSession));
    CHECK_FALSE(allowed_on_channel(type, kChannelOwnership));
  }
  CHECK(may_send(Sender::client, MessageType::side_pick));
  CHECK_FALSE(may_send(Sender::server, MessageType::side_pick));
  CHECK(may_send(Sender::server, MessageType::side_state));
  CHECK_FALSE(may_send(Sender::client, MessageType::side_state));
  CHECK(may_send(Sender::client, MessageType::possess_ask));
  CHECK_FALSE(may_send(Sender::server, MessageType::possess_ask));
  CHECK(may_send(Sender::client, MessageType::possess_state));
  CHECK(may_send(Sender::server, MessageType::possess_state));
  CHECK(may_send(Sender::client, MessageType::round_state));
  CHECK(may_send(Sender::server, MessageType::round_state));

  Bytes out;
  CHECK(encode(Message{SidePick{3}}, out) == Error::bad_value);
  Message back;
  Bytes pick = must_encode(Message{SidePick{kHvSideOther}});
  pick.back() = 3;  // a side past 2
  CHECK(decode(pick, back) == Error::bad_value);

  SideState sides{{SideEntry{1, HvSide::villain, SideReason::taken}, SideEntry{1, HvSide::hero, SideReason::taken}}};
  CHECK(encode(Message{sides}, out) == Error::bad_value);  // a player twice
  sides.players = {SideEntry{0, HvSide::hero, SideReason::taken}};
  CHECK(encode(Message{sides}, out) == Error::bad_value);
  sides.players = {SideEntry{1, static_cast<HvSide>(2), SideReason::taken}};
  CHECK(encode(Message{sides}, out) == Error::bad_value);
  sides.players = {SideEntry{1, HvSide::hero, static_cast<SideReason>(8)}};
  CHECK(encode(Message{sides}, out) == Error::bad_value);

  CHECK(check_received(Message{SideSet{16, kHvSideOther}}, Sender::client, kChannelSession) == Error::none);
  CHECK(check_received(Message{SideSet{2, 1}}, Sender::server, kChannelSession) != Error::none);
  CHECK(encode(Message{SideSet{0, 1}}, out) == Error::bad_value);
  CHECK(encode(Message{SideSet{2, 3}}, out) == Error::bad_value);
  // design-hv-setup-menu-0144 (protocol 27): HV_READY from a game, HV_PREFLIGHT from the server, HV_SETUP both ways.
  CHECK(static_cast<int>(MessageType::hv_ready) == 586);
  CHECK(static_cast<int>(MessageType::hv_preflight) == 587);
  CHECK(static_cast<int>(MessageType::hv_setup) == 589);
  CHECK(check_received(Message{HvReady{3, 0}}, Sender::client, kChannelSession) == Error::none);
  CHECK(check_received(Message{HvReady{3, 0}}, Sender::server, kChannelSession) != Error::none);
  CHECK(check_received(Message{HvPreflight{}}, Sender::server, kChannelSession) == Error::none);
  CHECK(check_received(Message{HvPreflight{}}, Sender::client, kChannelSession) != Error::none);
  CHECK(check_received(Message{HvSetup{}}, Sender::client, kChannelSession) == Error::none);
  CHECK(check_received(Message{HvSetup{}}, Sender::server, kChannelSession) == Error::none);
  CHECK(check_received(Message{HvSetup{}}, Sender::server, kChannelProgress) != Error::none);
  CHECK(encode(Message{HvReady{4, 0}}, out) == Error::bad_value);
  CHECK(encode(Message{HvPreflight{0x10, {}}}, out) == Error::bad_value);
  CHECK(encode(Message{HvPreflight{0, {{1, 0x80}}}}, out) == Error::bad_value);
  CHECK(encode(Message{HvPreflight{0, {{1, 0}, {1, 1}}}}, out) == Error::bad_value);  // a player twice
  CHECK(encode(Message{HvSetup{static_cast<HvStage>(3), 0, 0, {}, {}}}, out) == Error::bad_value);
  CHECK(encode(Message{HvSetup{HvStage::started, 0, 2, {}, {}}}, out) == Error::bad_value);
  CHECK(type_name(589) == "HV_SETUP");
  const HvScore score{{{1, 2, 0}, {16, 0, 255}}};
  CHECK(check_received(Message{score}, Sender::server, kChannelSession) == Error::none);
  CHECK(check_received(Message{score}, Sender::client, kChannelSession) != Error::none);
  CHECK(encode(Message{HvScore{{{1, 1, 0}, {1, 0, 1}}}}, out) == Error::bad_value);  // a player twice

  const PossessAsk ask{0, ObjectId{ObjectKind::placed, 0, 7}, "Enemy_Stalfos", {1.0f, 0.0f, -2.0f}, 96};
  const Bytes b = must_encode(Message{ask});
  REQUIRE(decode(b, back) == Error::none);
  CHECK(back == Message{ask});
  CHECK(check_received(Message{ask}, Sender::client, kChannelSession) == Error::none);
  PossessAsk bad_ask = ask;
  bad_ask.kind.clear();
  CHECK(encode(Message{bad_ask}, out) == Error::bad_value);
  bad_ask = ask;
  bad_ask.at[1] = std::numeric_limits<float>::infinity();
  CHECK(encode(Message{bad_ask}, out) == Error::bad_value);

  PossessState st{2, ObjectId{ObjectKind::placed, 0, 7}, 4, PossessStatus::possessed, PossessReason::none, 0, 0};
  CHECK(must_encode(Message{st}).size() > 0);
  st.reason = PossessReason::taken;  // possessed with a reason
  CHECK(encode(Message{st}, out) == Error::bad_value);
  st.status = PossessStatus::refused;
  CHECK(must_encode(Message{st}).size() > 0);
  st.reason = PossessReason::none;  // refused with none
  CHECK(encode(Message{st}, out) == Error::bad_value);
  st.reason = static_cast<PossessReason>(kMaxPossessReason + 1);
  CHECK(encode(Message{st}, out) == Error::bad_value);
  st = PossessState{2, ObjectId{ObjectKind::placed, 0, 7}, 4, PossessStatus::released, PossessReason::none, 1, 0};
  CHECK(encode(Message{st}, out) == Error::bad_value);  // a killer outside a death
  st.status = PossessStatus::died;
  CHECK(must_encode(Message{st}).size() > 0);
  st.killer = 2;  // itself
  CHECK(encode(Message{st}, out) == Error::bad_value);
  st.killer = 0;
  st.revealed = true;  // revealed outside a possession
  CHECK(encode(Message{st}, out) == Error::bad_value);
  st.revealed = false;
  st.status = static_cast<PossessStatus>(4);
  CHECK(encode(Message{st}, out) == Error::bad_value);

  RoundState round{RoundPhase::running, RoundWinner::heroes, RoundGoal::survive, 10, {}};
  CHECK(encode(Message{round}, out) == Error::bad_value);  // a winner while running
  round.winner = RoundWinner::none;
  round.seconds_left = kMaxRoundSeconds + 1;
  CHECK(encode(Message{round}, out) == Error::bad_value);
  round.seconds_left = 0;
  round.goal = static_cast<RoundGoal>(2);
  CHECK(encode(Message{round}, out) == Error::bad_value);
  round.goal = RoundGoal::banish;
  round.players = {RoundEntry{3, 1}, RoundEntry{3, 2}};
  CHECK(encode(Message{round}, out) == Error::bad_value);
  round.players = {RoundEntry{3, 1}};
  round.phase = RoundPhase::ended;
  round.winner = RoundWinner::villains;
  REQUIRE(decode(must_encode(Message{round}), back) == Error::none);
  CHECK(back == Message{round});
}

TEST_CASE("kill owed: type 574, session channel, both ways, numbered, never to the sender (fix-kill-credit-sent-once-0153)") {
  CHECK(static_cast<std::uint16_t>(MessageType::kill_owed) == 574);
  CHECK(channel_of(MessageType::kill_owed) == channel_of(MessageType::kill_credit));  // in order after its KILL_CREDIT
  CHECK(may_send(Sender::client, MessageType::kill_owed));
  CHECK(may_send(Sender::server, MessageType::kill_owed));
  Message back;
  const KillOwed k{0, 2, 7, 1, true, "Enemy_Stalchild_Big"};
  Bytes b = must_encode(Message{k});
  REQUIRE(decode(b, back) == Error::none);
  CHECK(back == Message{k});
  b[4 + 1 + 1 + 8 + 4] = 2;  // settled is 0 or 1
  CHECK(decode(b, back) == Error::bad_value);
  Bytes out;
  for (const KillOwed& bad : {KillOwed{0, 0, 7, 1, false, "E"}, KillOwed{3, 3, 7, 1, false, "E"}, KillOwed{0, 2, 0, 1, false, "E"},
                              KillOwed{0, 2, 7, 0, false, "E"}, KillOwed{0, 2, 7, 1, false, ""}}) {
    CHECK(encode(Message{bad}, out) == Error::bad_value);
  }
}

TEST_CASE("kill credit: type 572, session channel, both ways, the killer never the sender (row 342 P3)") {
  CHECK(static_cast<std::uint16_t>(MessageType::kill_credit) == 572);
  CHECK(channel_of(MessageType::kill_credit) == kChannelSession);
  CHECK(allowed_on_channel(MessageType::kill_credit, kChannelSession));
  CHECK_FALSE(allowed_on_channel(MessageType::kill_credit, kChannelPlayerSamples));
  CHECK(may_send(Sender::client, MessageType::kill_credit));
  CHECK(may_send(Sender::server, MessageType::kill_credit));

  Message back;
  const KillCredit k{0, 2, "Enemy_Stalchild_Big"};
  const Bytes b = must_encode(Message{k});
  CHECK(b.size() == 4 + 1 + 1 + 2 + 19);
  REQUIRE(decode(b, back) == Error::none);
  CHECK(back == Message{k});
  CHECK(check_received(Message{k}, Sender::client, kChannelSession) == Error::none);
  KillCredit relayed = k;
  relayed.player_number = 3;
  CHECK(check_received(Message{relayed}, Sender::server, kChannelSession) == Error::none);
  CHECK(check_received(Message{relayed}, Sender::client, kChannelSession) == Error::wrong_sender);

  Bytes out;
  KillCredit bad = k;
  bad.killer = 0;
  CHECK(encode(Message{bad}, out) == Error::bad_value);
  bad.killer = kMaxPlayers + 1;
  CHECK(encode(Message{bad}, out) == Error::bad_value);
  bad = relayed;
  bad.killer = 3;  // itself
  CHECK(encode(Message{bad}, out) == Error::bad_value);
  bad = k;
  bad.enemy.clear();
  CHECK(encode(Message{bad}, out) == Error::bad_value);
  Bytes short_k = b;
  short_k.pop_back();
  CHECK(decode(short_k, back) != Error::none);
}

TEST_CASE("grab state: type 573, session channel, both ways, 9 bytes, the holder never the held (design-form-grab P2)") {
  CHECK(static_cast<std::uint16_t>(MessageType::grab_state) == 573);
  CHECK(type_name(573) == "GRAB_STATE");
  CHECK(channel_of(MessageType::grab_state) == kChannelSession);
  CHECK(allowed_on_channel(MessageType::grab_state, kChannelSession));
  CHECK_FALSE(allowed_on_channel(MessageType::grab_state, kChannelPlayerSamples));
  CHECK(may_send(Sender::client, MessageType::grab_state));
  CHECK(may_send(Sender::server, MessageType::grab_state));

  Message back;
  const GrabState on{0, 2, 7, 1, kGrabOn};
  const Bytes b = must_encode(Message{on});
  CHECK(b.size() == 4 + 1 + 1 + 4 + 2 + 1);
  REQUIRE(decode(b, back) == Error::none);
  CHECK(back == Message{on});
  CHECK(std::get<GrabState>(back).On());
  CHECK(check_received(Message{on}, Sender::client, kChannelSession) == Error::none);
  GrabState relayed = on;
  relayed.player_number = 3;
  CHECK(check_received(Message{relayed}, Sender::server, kChannelSession) == Error::none);
  CHECK(check_received(Message{relayed}, Sender::client, kChannelSession) == Error::wrong_sender);

  GrabState off = relayed;
  off.seq = 2;
  off.flags = static_cast<std::uint8_t>(static_cast<std::uint8_t>(GrabEnd::released) << 1);
  REQUIRE(decode(must_encode(Message{off}), back) == Error::none);
  CHECK_FALSE(std::get<GrabState>(back).On());
  CHECK(std::get<GrabState>(back).End() == GrabEnd::released);

  Bytes out;
  GrabState bad = on;
  bad.holder = 0;
  CHECK(encode(Message{bad}, out) == Error::bad_value);
  bad = relayed;
  bad.holder = 3;  // itself
  CHECK(encode(Message{bad}, out) == Error::bad_value);
  bad = on;
  bad.epoch = 0;
  CHECK(encode(Message{bad}, out) == Error::bad_value);
  bad = on;
  bad.flags = kGrabOn | (1 << 1);  // on with an end
  CHECK(encode(Message{bad}, out) == Error::bad_value);
  bad = on;
  bad.flags = 0x10;  // a bit no build knows
  CHECK(encode(Message{bad}, out) == Error::bad_value);
  bad = on;
  bad.flags = static_cast<std::uint8_t>(4 << 1);  // no such end
  CHECK(encode(Message{bad}, out) == Error::bad_value);
}

// The enemy files of a join (protocol 31, docs/seed-gate.md "Enemy files").
TEST_CASE("enemy gate: HELLO and REFUSED wrong_world carry the enemy files, with and without what follows") {
  Hello h;
  h.build_id = "coop test";
  h.game_build_id = "e0f3ccfaf50065ae";
  h.game_version = "1.1.1";
  h.nickname = "Link";
  const std::size_t none = must_encode(h).size();
  EnemyFiles files;
  files.built.fill(0x11);
  files.extra.fill(0x22);
  files.bits = EnemyFiles::kCustom | EnemyFiles::kExtra;
  Message m;
  for (const bool share : {false, true}) {
    for (const bool number : {false, true}) {
      CAPTURE(share);
      CAPTURE(number);
      h.key_share.reset();
      h.previous_number.reset();
      if (share) h.key_share = KeyShare{};
      if (number) h.previous_number = 3;
      for (const bool has : {false, true}) {
        h.enemies = has ? std::optional(files) : std::nullopt;
        const Bytes b = must_encode(h);
        CHECK(b.size() == none + (has ? 65 : 0) + (share ? kKeyShareBytes : 0) + (number ? 1 : 0));
        REQUIRE(decode(b, m) == Error::none);
        CHECK(std::get<Hello>(m) == h);
      }
    }
  }
  // Unknown bits, and a "has" byte that is neither 0 nor 1.
  Bytes out;
  Hello bad = h;
  bad.enemies->bits = 8;
  CHECK(encode(bad, out) == Error::bad_value);
  h.enemies = files;
  h.key_share.reset();
  h.previous_number.reset();
  const Bytes good = must_encode(h);
  Bytes b = good;
  b.back() = 8;
  CHECK(decode(b, m) == Error::bad_value);
  b = good;
  b[b.size() - 66] = 2;
  CHECK(decode(b, m) == Error::bad_value);
  b = good;
  b.resize(b.size() - 1);   // (cut short)
  b[2] = static_cast<std::uint8_t>(b[2] - 1);
  CHECK(decode(b, m) != Error::none);

  JoinWorld w;
  w.mismatch = WorldMismatch::enemies;
  w.host_name = "Saria";
  for (const bool has : {false, true}) {
    w.host_enemies = has ? std::optional(files) : std::nullopt;
    const Refused r{RefuseReason::wrong_world, w};
    REQUIRE(decode(must_encode(r), m) == Error::none);
    CHECK(std::get<Refused>(m) == r);
  }
  w.mismatch = static_cast<WorldMismatch>(5);
  CHECK(encode(Refused{RefuseReason::wrong_world, w}, out) == Error::bad_value);
}

// Seed gate (docs/seed-gate.md): HELLO's seeds and REFUSED wrong_world's world.
TEST_CASE("seed gate: HELLO carries the seeds, REFUSED wrong_world the host's world, and both round-trip") {
  Hello h;
  h.build_id = "coop test";
  h.game_build_id = "e0f3ccfaf50065ae";
  h.game_version = "1.1.1";
  h.nickname = "Link";
  ModEntry seed{"randomizer-abc", "", {}};
  seed.hash[0] = 5;
  h.seeds = {seed};
  h.key_share = KeyShare{};
  h.previous_number = 3;
  Bytes b = must_encode(h);
  Message m;
  REQUIRE(decode(b, m) == Error::none);
  CHECK(std::get<Hello>(m) == h);
  // Without seeds (the base game), and without the tail.
  Hello plain = h;
  plain.seeds.clear();
  plain.key_share.reset();
  plain.previous_number.reset();
  b = must_encode(plain);
  REQUIRE(decode(b, m) == Error::none);
  CHECK(std::get<Hello>(m) == plain);
  // Refused: a seed with a zero hash (not hashed yet), a version, the same id twice, too many.
  Bytes out;
  Hello bad = h;
  bad.seeds[0].hash = {};
  CHECK(encode(bad, out) == Error::bad_value);
  bad = h;
  bad.seeds[0].version = "1";
  CHECK(encode(bad, out) == Error::bad_value);
  bad = h;
  bad.seeds = {seed, seed};
  CHECK(encode(bad, out) == Error::bad_value);
  bad = h;
  bad.seeds.clear();
  for (int i = 0; i < 5; ++i) {
    ModEntry e = seed;
    e.id = "randomizer-" + std::to_string(i);
    bad.seeds.push_back(e);
  }
  CHECK(encode(bad, out) == Error::bad_value);

  JoinWorld w;
  w.mismatch = WorldMismatch::other_files;
  w.host_name = "Saria";
  w.host_release = "v0.12.0";
  w.host_seeds = {ModEntry{"randomizer-abc", "", {}}};   // (a hash may be zero here)
  w.rando = {{"oot-remake-randomizer", "seed", "abc"},
             {"oot-remake-randomizer", "settings", "OOTRR1-" + std::string(kMaxModSettingValueChars - 7, 'A')}};
  Refused r{RefuseReason::wrong_world, w};
  b = must_encode(r);
  REQUIRE(decode(b, m) == Error::none);
  CHECK(std::get<Refused>(m) == r);
  // The world only with wrong_world, and always with it.
  CHECK(encode(Refused{RefuseReason::server_full, w}, out) == Error::bad_value);
  CHECK(encode(Refused{RefuseReason::wrong_world}, out) == Error::bad_value);
  CHECK(encode(Refused{RefuseReason::world_not_ready}, out) == Error::none);
  JoinWorld no_name = w;
  no_name.host_name.clear();
  CHECK(encode(Refused{RefuseReason::wrong_world, no_name}, out) == Error::bad_value);
  JoinWorld long_value = w;
  long_value.rando[1].value += "A";   // one past kMaxModSettingValueChars
  CHECK(encode(Refused{RefuseReason::wrong_world, long_value}, out) == Error::string_too_long);
  // A MOD_SETTINGS value of kMaxModSettingValueChars goes (256 before protocol 19, 400 in 19), one more does not.
  ModSettings settings{0, {{"oot-remake-randomizer", "settings", std::string(kMaxModSettingValueChars, 'A')}}};
  CHECK(encode(settings, out) == Error::none);
  settings.settings[0].value += "A";
  CHECK(encode(settings, out) == Error::string_too_long);
}

TEST_CASE("horse hits: type 575, round-trip and refuse bad values") {
  CHECK(static_cast<std::uint16_t>(MessageType::horse_hit) == 575);
  CHECK(channel_of(MessageType::horse_hit) == kChannelOwnership);
  HorseHit hit;
  hit.owner = 2;
  hit.seq = 9;
  hit.amount = 4;
  for (std::size_t i = 0; i < kHitRecordWords; ++i) hit.record[i] = 0x2000u + static_cast<std::uint32_t>(i);
  hit.at = {1.0f, 2.0f, 3.0f};
  hit.from = {0.0f, 2.0f, 2.0f};
  const Message m = hit;
  CHECK(check_received(m, Sender::client, kChannelOwnership) == Error::none);
  CHECK(check_received(m, Sender::client, kChannelSession) == Error::wrong_channel);
  Bytes b = must_encode(m);
  CHECK(b.size() == kHeaderSize + 186);
  Message back;
  REQUIRE(decode(b, back) == Error::none);
  CHECK(std::get<HorseHit>(back) == hit);
  b[kHeaderSize + 1] = 0;  // no owner
  CHECK(decode(b, back) == Error::bad_value);
  Bytes out;
  HorseHit own = hit;
  own.player_number = 2;
  CHECK(encode(own, out) == Error::bad_value);  // nobody hits its own horse here
  HorseHit nan = hit;
  nan.from[2] = std::numeric_limits<float>::quiet_NaN();
  CHECK(encode(nan, out) == Error::bad_value);
  HorseHit less = hit;
  less.amount = -1;
  CHECK(encode(less, out) == Error::bad_value);
  Message relayed = hit;
  CHECK_FALSE(set_sender(relayed, 2));
  CHECK(set_sender(relayed, 1));
  CHECK(std::get<HorseHit>(relayed).player_number == 1);
}

TEST_CASE("object samples carry a steered boss's pick and hits, component 35 (design-boss-target-steer-0142 P1)") {
  CHECK(static_cast<int>(ObjectComponent::aim) == 35);
  CHECK(kProtocolVersion >= 27);
  ObjectSample s{0, test::kPlacedId, 3, {}};
  s.state.time = {100, 1};
  s.state.aim = BossAim{2, {BossAimHit{1, 2, 4, Vec3{1.0f, 2.0f, 3.0f}, std::nullopt}, BossAimHit{3, 3, 8, Vec3{4.0f, 5.0f, 6.0f}, std::nullopt}}};
  Message back;
  REQUIRE(decode(must_encode(s), back) == Error::none);
  CHECK(std::get<ObjectSample>(back) == s);
  ObjectSample plain{0, test::kPlacedId, 3, {}};
  plain.state.time = {100, 1};
  REQUIRE(decode(must_encode(plain), back) == Error::none);
  CHECK_FALSE(std::get<ObjectSample>(back).state.aim);
  // Refused: seqs not rising, a hit on player 0, too many quarters, too many hits, a player past kMaxPlayers.
  Bytes out;
  s.state.aim->hits[1].seq = 1;
  CHECK(encode(s, out) == Error::bad_value);
  s.state.aim->hits[1].seq = 3;
  s.state.aim->hits[0].player = 0;
  CHECK(encode(s, out) == Error::bad_value);
  s.state.aim->hits[0].player = 2;
  s.state.aim->hits[0].quarters = kMaxBossAimQuarters + 1;
  CHECK(encode(s, out) == Error::bad_value);
  s.state.aim->hits[0].quarters = 4;
  for (std::uint32_t i = 0; i < kMaxBossAimHits; ++i) s.state.aim->hits.push_back(BossAimHit{10 + i, 2, 1, Vec3{}, std::nullopt});
  CHECK(encode(s, out) == Error::bad_value);
  s.state.aim->hits.resize(2);
  s.state.aim->player = static_cast<std::uint8_t>(kMaxPlayers + 1);
  CHECK(encode(s, out) == Error::bad_value);
}

TEST_CASE("object samples carry a boss hit's kind words, component 42 (fix-boss-target-t2-0151)") {
  CHECK(static_cast<int>(ObjectComponent::aim_kinds) == 42);
  ObjectSample s{0, test::kPlacedId, 3, {}};
  s.state.time = {100, 1};
  s.state.aim = BossAim{2, {BossAimHit{1, 2, 4, Vec3{1.0f, 2.0f, 3.0f}, std::nullopt}, BossAimHit{3, 3, 8, Vec3{4.0f, 5.0f, 6.0f}, std::nullopt}}};
  std::array<std::uint32_t, kStrikeKindWords> kind{};
  for (std::size_t i = 0; i < kind.size(); ++i) kind[i] = 0x100 + static_cast<std::uint32_t>(i);
  s.state.aim->hits[1].kind = kind;  // one hit with its kind, one without (an older owner's hit looks like it)
  Message back;
  const Bytes with = must_encode(s);
  REQUIRE(decode(with, back) == Error::none);
  CHECK(std::get<ObjectSample>(back) == s);
  CHECK_FALSE(std::get<ObjectSample>(back).state.aim->hits[0].kind);
  // Without kinds the sample is the plain component 35 one (no component 42 written).
  ObjectSample plain = s;
  plain.state.aim->hits[1].kind.reset();
  const Bytes without = must_encode(plain);
  CHECK(without.size() + 4 + 1 + 4 * (1 + kStrikeKindWords) == with.size());
  REQUIRE(decode(without, back) == Error::none);
  CHECK(std::get<ObjectSample>(back) == plain);
  // A kind for a hit `aim` does not carry is refused: component 42's seq (3) changed to 5.
  Bytes bad = with;
  const std::uint8_t head[] = {42, 0, static_cast<std::uint8_t>(1 + 4 * (1 + kStrikeKindWords)), 0, 1, 3, 0, 0, 0};
  const auto at = std::search(bad.begin(), bad.end(), std::begin(head), std::end(head));
  REQUIRE(at != bad.end());
  *(at + 5) = 5;
  CHECK(decode(bad, back) == Error::bad_value);
}

TEST_CASE("object samples carry the owner's scene ask, component 36 (design-boss-event-flag-0142 P1)") {
  CHECK(static_cast<int>(ObjectComponent::ask) == 36);
  ObjectSample s{0, test::kPlacedId, 3, {}};
  s.state.time = {100, 1};
  s.state.ask = BossAskMark{7};
  Message back;
  REQUIRE(decode(must_encode(s), back) == Error::none);
  CHECK(std::get<ObjectSample>(back) == s);
  Bytes out;
  s.state.ask->seq = 0;  // a mark is 1 or more
  CHECK(encode(s, out) == Error::bad_value);
}

TEST_CASE("a made child's spawn names its maker slot, component 37 (design-child-ids-0142 P1)") {
  CHECK(static_cast<int>(ObjectComponent::slot) == 37);
  ObjectSpawn s;
  s.player_number = 0;
  s.id = ObjectId{ObjectKind::made, 2, 7};
  s.actor = "Enemy_Floormaster_Little";
  s.state.time = {100, 1};
  s.state.position = Vec3{1.0f, 2.0f, 3.0f};
  s.state.slot = ObjectSlot{test::kPlacedId, 0xabf86a0du, 2};
  Message back;
  const Bytes wire = must_encode(s);
  REQUIRE(decode(wire, back) == Error::none);
  CHECK(std::get<ObjectSpawn>(back) == s);
  // 2 + 2 header + 10 (id) + 4 + 1 bytes over the plain spawn.
  ObjectSpawn plain = s;
  plain.state.slot.reset();
  CHECK(wire.size() == must_encode(plain).size() + 19);
  REQUIRE(decode(must_encode(plain), back) == Error::none);
  CHECK_FALSE(std::get<ObjectSpawn>(back).state.slot);
  // A maker id the object id rules refuse is refused here too.
  Bytes out;
  s.state.slot->maker = ObjectId{ObjectKind::made, 0, 7};
  CHECK(encode(s, out) == Error::bad_value);
}

TEST_CASE("object samples carry a root's orders to each of its parts, component 32 (design-boss-part-targets S4)") {
  CHECK(static_cast<int>(ObjectComponent::part_orders) == 32);
  // A protocol 21 server re-encodes samples without 32 (relay and kept state): it needs protocol 22.
  CHECK(kProtocolVersion >= 22);
  ObjectSample s{0, test::kPlacedId, 3, {}};
  s.state.time = {100, 1};
  BossOrder a{4, 0x70210000u, {}};
  for (std::size_t i = 0; i < a.payload.size(); ++i) a.payload[i] = static_cast<std::uint8_t>(0x30 + i);
  BossOrder b{2, 0x70210001u, {}};
  s.state.orders = BossOrders{4, {a}};  // component 23 beside it
  s.state.part_orders = BossPartOrders{{{0, BossOrders{4, {a}}}, {1, BossOrders{2, {b}}}}};
  Message back;
  REQUIRE(decode(must_encode(s), back) == Error::none);
  CHECK(std::get<ObjectSample>(back) == s);
  // An older sender: none.
  ObjectSample plain{0, test::kPlacedId, 3, {}};
  plain.state.time = {100, 1};
  REQUIRE(decode(must_encode(plain), back) == Error::none);
  CHECK_FALSE(std::get<ObjectSample>(back).state.part_orders);
  // Refused: a `to` twice, a part's orders as component 23 refuses them, more than kMaxBossPartOrders.
  Bytes out;
  s.state.part_orders->parts[1].to = 0;
  CHECK(encode(s, out) == Error::bad_value);
  s.state.part_orders->parts[1].to = 1;
  s.state.part_orders->parts[1].orders.recent[0].seq = 3;  // above its seq
  CHECK(encode(s, out) == Error::bad_value);
  s.state.part_orders->parts[1].orders.recent[0].seq = 2;
  s.state.part_orders->parts.clear();
  for (std::size_t i = 0; i <= kMaxBossPartOrders; ++i) {
    s.state.part_orders->parts.push_back({static_cast<std::uint8_t>(i), BossOrders{2, {b}}});
  }
  CHECK(encode(s, out) == Error::bad_value);
  // The decoder refuses a `to` twice too.
  s.state.part_orders->parts.resize(2);
  s.state.part_orders->parts[1].to = 7;
  s.state.orders.reset();
  Bytes raw = must_encode(s);
  REQUIRE(decode(raw, back) == Error::none);
  // The second part's `to` byte: the one byte that differs from the same sample with `to` 9.
  s.state.part_orders->parts[1].to = 9;
  const Bytes nine = must_encode(s);
  REQUIRE(nine.size() == raw.size());
  std::vector<std::size_t> differ;
  for (std::size_t i = 0; i < raw.size(); ++i) {
    if (raw[i] != nine[i]) differ.push_back(i);
  }
  REQUIRE(differ.size() == 1);
  REQUIRE(raw[differ[0]] == 7);
  raw[differ[0]] = 0;
  CHECK(decode_bytes(raw) == Error::bad_value);
}

TEST_CASE("an event ring has its number, channel, layout and refusals (build-sync-net-lanes-0144 P1)") {
  CHECK(static_cast<int>(MessageType::event_ring) == 660);
  CHECK(type_name(660) == "EVENT_RING");
  CHECK(channel_of(MessageType::event_ring) == kChannelSession);
  CHECK(allowed_on_channel(MessageType::event_ring, kChannelSession));
  CHECK_FALSE(allowed_on_channel(MessageType::event_ring, kChannelPlayerSamples));
  CHECK(may_send(Sender::client, MessageType::event_ring));
  CHECK(may_send(Sender::server, MessageType::event_ring));
  Message n = EventRing{0, {{0, 5}, {1, 0x01020304u}}};
  Bytes bytes;
  REQUIRE(encode(n, bytes) == Error::none);
  // u16 type, u16 length, u8 player, u8 count, then (u8 lane, u32 sent) each.
  CHECK(bytes == Bytes{0x94, 0x02, 12, 0, 0, 2, 0, 5, 0, 0, 0, 1, 0x04, 0x03, 0x02, 0x01});
  Message back;
  REQUIRE(decode(bytes, back) == Error::none);
  CHECK(back == n);
  CHECK(check_received(n, Sender::client, kChannelSession) == Error::none);
  CHECK(check_received(EventRing{2, {{0, 1}}}, Sender::client, kChannelSession) == Error::wrong_sender);
  CHECK(sender_of(EventRing{3, {{0, 1}}}) == std::uint8_t{3});
  // Refused: no lane, a lane twice, a lane past kMaxRingEntries, more than kMaxRingEntries entries.
  for (const EventRing& bad : {EventRing{0, {}}, EventRing{0, {{1, 1}, {1, 2}}}, EventRing{0, {{8, 1}}}}) {
    Bytes out;
    CHECK(encode(Message{bad}, out) == Error::bad_value);
  }
  EventRing many;
  for (std::uint8_t i = 0; i < 9; ++i) many.lanes.push_back({static_cast<std::uint8_t>(i % 8), 0});
  Bytes out;
  CHECK(encode(Message{many}, out) == Error::bad_value);
  // The ring lanes: what everyone in the sender's scene gets; a stream or a one-owner hit has none.
  CHECK(ring_lane_of(MessageType::link_sound) == RingLane::sounds);
  CHECK(ring_lane_of(MessageType::emote) == RingLane::sounds);
  CHECK(ring_lane_of(MessageType::world_break) == RingLane::world);
  CHECK(ring_lane_of(MessageType::door_play) == RingLane::world);
  CHECK_FALSE(ring_lane_of(MessageType::damage));
  CHECK_FALSE(ring_lane_of(MessageType::player_pose));
  CHECK_FALSE(ring_lane_of(MessageType::event_ring));
}

TEST_CASE("object samples carry the owner's boss guard, component 38 (design-boss-owner-model-0144 P2)") {
  CHECK(static_cast<int>(ObjectComponent::guard) == 38);
  ObjectSample s{0, test::kPlacedId, 3, {}};
  s.state.time = {100, 1};
  s.state.guard = object_guard::takes_no_hit;
  Message back;
  const Bytes wire = must_encode(s);
  REQUIRE(decode(wire, back) == Error::none);
  CHECK(std::get<ObjectSample>(back) == s);
  s.state.guard = std::uint8_t{0};  // (open: sent too, so a copy opens with its owner)
  REQUIRE(decode(must_encode(s), back) == Error::none);
  REQUIRE(std::get<ObjectSample>(back).state.guard);
  CHECK(*std::get<ObjectSample>(back).state.guard == 0);
  // 2 + 2 header + 1 byte over the plain sample; none: absent.
  ObjectSample plain = s;
  plain.state.guard.reset();
  CHECK(wire.size() == must_encode(plain).size() + 5);
  REQUIRE(decode(must_encode(plain), back) == Error::none);
  CHECK_FALSE(std::get<ObjectSample>(back).state.guard);
}

TEST_CASE("object samples carry who has returned a ball in a boss's final volley, component 44") {
  CHECK(static_cast<int>(ObjectComponent::rally_done) == 44);
  ObjectSample s{0, test::kPlacedId, 3, {}};
  s.state.time = {100, 1};
  const Bytes plain = must_encode(s);
  s.state.rally_done = std::uint16_t{0x8001};  // players 1 and 16
  const Bytes wire = must_encode(s);
  CHECK(wire.size() == plain.size() + 6);
  Message back;
  REQUIRE(decode(wire, back) == Error::none);
  CHECK(std::get<ObjectSample>(back) == s);
  REQUIRE(decode(plain, back) == Error::none);
  CHECK_FALSE(std::get<ObjectSample>(back).state.rally_done);
}

TEST_CASE("mirror body: type 670, samples channel (off on the session one too), both ways (design-boss-darklink-morpha-0144 B2)") {
  CHECK(static_cast<std::uint16_t>(MessageType::mirror_body) == 670);
  CHECK(type_name(670) == "MIRROR_BODY");
  CHECK(channel_of(MessageType::mirror_body) == kChannelPlayerSamples);
  CHECK(allowed_on_channel(MessageType::mirror_body, kChannelPlayerSamples));
  CHECK(allowed_on_channel(MessageType::mirror_body, kChannelSession));  // (its off, reliable)
  CHECK_FALSE(allowed_on_channel(MessageType::mirror_body, kChannelOwnership));
  CHECK(may_send(Sender::client, MessageType::mirror_body));
  CHECK(may_send(Sender::server, MessageType::mirror_body));

  Message back;
  const MirrorBody on{0, 4, kMirrorOn, "WaterTemple", {-77.9f, 125.5f, -61.0f}, -1.25f, "Attack_A", 17.5f};
  const Bytes b = must_encode(Message{on});
  // type, length; u8 player, u32 epoch, u8 flags, scene (u16 + 11), place 3 x f32, yaw, animation (u16 + 8), frame
  CHECK(b.size() == 4 + 1 + 4 + 1 + (2 + 11) + 12 + 4 + (2 + 8) + 4);
  REQUIRE(decode(b, back) == Error::none);
  CHECK(back == Message{on});
  CHECK(check_received(Message{on}, Sender::client, kChannelPlayerSamples) == Error::none);
  MirrorBody relayed = on;
  relayed.player_number = 2;
  CHECK(sender_of(Message{relayed}) == std::optional<std::uint8_t>{2});
  CHECK(check_received(Message{relayed}, Sender::client, kChannelPlayerSamples) == Error::wrong_sender);
  CHECK(check_received(Message{relayed}, Sender::server, kChannelPlayerSamples) == Error::none);
  const MirrorBody off{2, 4, 0, "WaterTemple", {}, 0.0f, "", 0.0f};
  REQUIRE(decode(must_encode(Message{off}), back) == Error::none);
  CHECK(back == Message{off});
  CHECK(check_received(Message{off}, Sender::server, kChannelSession) == Error::none);

  Bytes out;
  MirrorBody bad = on;
  bad.epoch = 0;
  CHECK(encode(Message{bad}, out) == Error::bad_value);
  bad = on;
  bad.flags = 0x02;
  CHECK(encode(Message{bad}, out) == Error::bad_value);  // unknown flag bit
  bad = on;
  bad.animation.clear();
  CHECK(encode(Message{bad}, out) == Error::bad_value);  // on plays something
  bad = on;
  bad.scene.clear();
  CHECK(encode(Message{bad}, out) == Error::bad_value);  // and is somewhere
  bad = on;
  bad.animation = std::string(kMaxMirrorAnimationChars + 1, 'a');
  CHECK(encode(Message{bad}, out) == Error::string_too_long);  // a name a 0x40 cell holds
  bad = on;
  bad.yaw = 7.0f;
  CHECK(encode(Message{bad}, out) == Error::bad_value);
  bad = on;
  bad.frame = -1.0f;
  CHECK(encode(Message{bad}, out) == Error::bad_value);
  bad = on;
  bad.place[1] = std::numeric_limits<float>::infinity();
  CHECK(encode(Message{bad}, out) == Error::bad_value);
  bad = off;
  bad.animation = "Wait";
  CHECK(encode(Message{bad}, out) == Error::bad_value);  // off plays nothing
  bad = off;
  bad.place = {1.0f, 0.0f, 0.0f};
  CHECK(encode(Message{bad}, out) == Error::bad_value);  // and is nowhere
}

TEST_CASE("object samples carry a boss's play count per slot, component 41 (design-boss-copy-smooth-0151 S1)") {
  CHECK(static_cast<int>(ObjectComponent::anim_plays) == 41);
  ObjectSample m{0, test::kMadeId, 2, {}};
  m.state.time = {120, 2};
  const Bytes none = must_encode(m);
  m.state.anim_plays = std::vector<std::uint8_t>{3, 0, 255};
  const Bytes bytes = must_encode(m);
  CHECK(bytes.size() == none.size() + 4 + 1 + 3);
  Message back;
  REQUIRE(decode(bytes, back) == Error::none);
  CHECK(std::get<ObjectSample>(back) == m);
  REQUIRE(decode(none, back) == Error::none);  // (an older sender: none)
  CHECK_FALSE(std::get<ObjectSample>(back).state.anim_plays);
  Bytes out;
  m.state.anim_plays = std::vector<std::uint8_t>{};
  CHECK(encode(Message{m}, out) == Error::bad_value);
  m.state.anim_plays = std::vector<std::uint8_t>(1 + kMaxObjectSlots + 1, 1);
  CHECK(encode(Message{m}, out) == Error::bad_value);
}

TEST_CASE("object samples carry their enemy's kind, component 43 (fix-brain-root-null-c9a58-0152)") {
  CHECK(static_cast<int>(ObjectComponent::actor) == 43);
  static_assert(ActorKind("Enemy_SkullKid") != ActorKind("Enemy_Spike"));
  ObjectSample m{0, test::kPlacedId, 2, {}};
  m.state.time = {120, 2};
  const Bytes none = must_encode(m);
  m.state.actor = ActorKind("Enemy_SkullKid");
  const Bytes bytes = must_encode(m);
  CHECK(bytes.size() == none.size() + 4 + 4);
  Message back;
  REQUIRE(decode(bytes, back) == Error::none);
  CHECK(std::get<ObjectSample>(back) == m);
  REQUIRE(decode(none, back) == Error::none);  // (an older sender: none)
  CHECK_FALSE(std::get<ObjectSample>(back).state.actor);
  Bytes out;
  m.state.actor = 0;
  CHECK(encode(Message{m}, out) == Error::bad_value);
}

TEST_CASE("object spawns and samples carry a thing's Trial weapon look, component 40 (design-trial-weapon-looks-0144 P5)") {
  CHECK(static_cast<int>(ObjectComponent::shot_look) == 40);
  ObjectSpawn s{0, test::kMadeId, "NormalArrow", 0, {}};
  s.state.time = {100, 1};
  s.state.position = Vec3{1.0f, 2.0f, 3.0f};
  const Bytes none = must_encode(s);
  s.state.shot_look = std::uint8_t{0x1 | 0x4};  // frost + Edge
  const Bytes bytes = must_encode(s);
  CHECK(bytes.size() == none.size() + 4 + 1);
  Message back;
  REQUIRE(decode(bytes, back) == Error::none);
  CHECK(std::get<ObjectSpawn>(back) == s);
  REQUIRE(decode(none, back) == Error::none);  // (an older sender: none)
  CHECK_FALSE(std::get<ObjectSpawn>(back).state.shot_look);
  ObjectSample m{0, test::kMadeId, 2, {}};
  m.state.time = {120, 2};
  m.state.shot_look = std::uint8_t{0xb};  // storm + Powder
  REQUIRE(decode(must_encode(m), back) == Error::none);
  CHECK(std::get<ObjectSample>(back) == m);
  // Only the four look bits.
  Bytes raw = must_encode(m);
  raw.back() = 0x10;
  CHECK(decode_bytes(raw) == Error::bad_value);
  m.state.shot_look = std::uint8_t{0x10};
  Bytes out;
  CHECK(encode(Message{m}, out) == Error::bad_value);
}

TEST_CASE("OBJECT_POSE: a bone past the body, an empty body and one too big are refused, no bones at all is a pose") {
  ObjectPose p{0, test::kPlacedId, 3, {5'000'000, 9}, 0x1234u << 9 | 4u, 4, {}};
  REQUIRE(encode(p).has_value());  // "the same as before"
  PoseBone b;
  b.bone = 3;
  b.rotation = std::uint32_t{0xDFF7FDFFu};
  p.bones = {b};
  const auto bytes = encode(p);
  REQUIRE(bytes.has_value());
  Message back;
  REQUIRE(decode(*bytes, back) == Error::none);
  CHECK(std::get<ObjectPose>(back) == p);
  p.bones[0].bone = 4;
  CHECK_FALSE(encode(p).has_value());
  p.bones.clear();
  p.total = 0;
  CHECK_FALSE(encode(p).has_value());
  p.total = 513;
  CHECK_FALSE(encode(p).has_value());
}
