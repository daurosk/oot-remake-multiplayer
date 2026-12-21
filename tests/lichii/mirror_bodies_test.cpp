// SPDX-License-Identifier: GPL-3.0-or-later
// design-boss-darklink-morpha-0144 phase B2: the other players' Dark Link bodies (lichii/hook/coop_mirror_bodies.h).
#include <doctest/doctest.h>

#include <cmath>
#include <cstring>
#include <map>
#include <optional>
#include <ostream>
#include <string>
#include <vector>

#include "coop/protocol/codec.hpp"
#include "coop_mirror_bodies.h"

using namespace CoopMirrorBodies;
namespace proto = coop::protocol;

namespace {

const proto::Vec3 kInRoom{-77.9f, 125.5f, -62.0f};   // between the doors of room 22
const proto::Vec3 kAtDoor{-77.9f, 125.5f, -90.0f};   // past the far door: the corridor

Ours Mirror(std::uint64_t actor, std::string anim = "Wait", float frame = 3.0f, bool alive = true) {
    Ours o;
    o.actor = actor;
    o.alive = alive;
    o.place = {-76.0f, 125.5f, -55.0f};
    o.yaw = 1.0f;
    o.animation = std::move(anim);
    o.frame = frame;
    return o;
}

proto::MirrorBody On(std::uint8_t player, std::uint32_t epoch, proto::Vec3 at = kInRoom, std::string anim = "Wait") {
    proto::MirrorBody m;
    m.player_number = player;
    m.epoch = epoch;
    m.flags = proto::kMirrorOn;
    m.scene = "WaterTemple";
    m.place = at;
    m.animation = std::move(anim);
    m.frame = 10.0f;
    return m;
}

proto::MirrorBody Off(std::uint8_t player, std::uint32_t epoch) {
    proto::MirrorBody m;
    m.player_number = player;
    m.epoch = epoch;
    m.scene = "WaterTemple";
    return m;
}

bool Encodes(const proto::MirrorBody& m) {
    std::vector<std::uint8_t> out;
    return proto::encode(proto::Message{m}, out) == proto::Error::none;
}

}  // namespace

TEST_CASE("mirror bodies: Dark Link's room is between room 22's doors, any other scene is his whole room") {
    CHECK(InMirrorRoom("WaterTemple", kInRoom));
    CHECK_FALSE(InMirrorRoom("WaterTemple", kAtDoor));
    CHECK_FALSE(InMirrorRoom("WaterTemple", {-77.9f, 125.5f, -30.0f}));  // past the near door
    CHECK_FALSE(InMirrorRoom("WaterTemple", {-50.0f, 125.5f, -62.0f}));  // over 20 m off the doors' line
    CHECK_FALSE(InMirrorRoom("WaterTemple", {-77.9f, 90.0f, -62.0f}));   // another floor
    CHECK(InMirrorRoom("DarkLinkStage", {0.0f, 0.0f, 0.0f}));            // the boss rush's own stage
    CHECK_FALSE(InMirrorRoom("", kInRoom));
}

TEST_CASE("mirror bodies: the sender says our Dark Link 10 a second while he lives, and off once at his end") {
    Sender s;
    auto out = s.Tick(Mirror(0x100), "WaterTemple", true, 1000);
    REQUIRE(out.body);
    CHECK_FALSE(out.reliable);
    CHECK(out.body->epoch == 1);
    CHECK(out.body->flags == proto::kMirrorOn);
    CHECK(out.body->animation == "Wait");
    CHECK(out.body->scene == "WaterTemple");
    CHECK(out.line.find("said to the others (epoch 1") != std::string::npos);
    CHECK(Encodes(*out.body));
    CHECK_FALSE(s.Tick(Mirror(0x100), "WaterTemple", true, 1050).body);  // not yet 100 ms
    out = s.Tick(Mirror(0x100, "Attack_A", 7.0f), "WaterTemple", true, 1100);
    REQUIRE(out.body);
    CHECK(out.body->epoch == 1);
    CHECK(out.body->animation == "Attack_A");
    CHECK(out.line.empty());
    // Dead: off, reliable, once.
    out = s.Tick(Mirror(0x100, "Dead", 0.0f, false), "WaterTemple", true, 1200);
    REQUIRE(out.body);
    CHECK(out.reliable);
    CHECK(out.body->flags == 0);
    CHECK(out.body->epoch == 1);
    CHECK(out.line.find("dead") != std::string::npos);
    CHECK(Encodes(*out.body));
    CHECK_FALSE(s.Tick(Mirror(0x100, "Dead", 0.0f, false), "WaterTemple", true, 1400).body);
    CHECK_FALSE(s.Tick(std::nullopt, "WaterTemple", true, 1500).body);
    // A new Dark Link (the room again): a new epoch.
    out = s.Tick(Mirror(0x200), "WaterTemple", true, 5000);
    REQUIRE(out.body);
    CHECK(out.body->epoch == 2);
}

TEST_CASE("mirror bodies: a scene change, a lost session or race mode end our epoch, nothing is said with no mirror") {
    Sender s;
    CHECK_FALSE(s.Tick(std::nullopt, "WaterTemple", true, 0).body);
    CHECK_FALSE(s.Tick(Mirror(0x100), "WaterTemple", false, 0).body);  // never on: nothing to end
    REQUIRE(s.Tick(Mirror(0x100), "WaterTemple", true, 100).body);
    auto out = s.Tick(Mirror(0x100), "DarkLinkStage", true, 300);
    REQUIRE(out.body);
    CHECK(out.reliable);
    CHECK(out.body->scene == "WaterTemple");  // the off of the old place's epoch
    CHECK(out.line.find("scene change") != std::string::npos);
    out = s.Tick(Mirror(0x100), "DarkLinkStage", true, 320);
    REQUIRE(out.body);
    CHECK(out.body->epoch == 2);
    CHECK(out.body->scene == "DarkLinkStage");
    out = s.Tick(Mirror(0x100), "DarkLinkStage", false, 500);  // session gone, switch off or race mode
    REQUIRE(out.body);
    CHECK(out.reliable);
    CHECK(out.body->flags == 0);
    // Out-of-range values are bounded, never a message the codec refuses.
    Sender t;
    Ours wild = Mirror(0x300);
    wild.yaw = 40.0f;
    wild.frame = -3.0f;
    out = t.Tick(wild, "WaterTemple", true, 0);
    REQUIRE(out.body);
    CHECK(Encodes(*out.body));
    wild.animation = std::string(proto::kMaxMirrorAnimationChars + 1, 'a');
    CHECK(t.Tick(wild, "WaterTemple", true, 200).body->flags == 0);  // a name the wire cannot hold: off
}

TEST_CASE("mirror bodies: shown while on, fresh, in our scene and room, nearest kMaxShown first") {
    Bodies b;
    CHECK(b.Heard(On(2, 1), 1000).value_or("").find("P2's Dark Link: heard (epoch 1") != std::string::npos);
    CHECK_FALSE(b.Heard(On(2, 1), 1100));  // a repeat says nothing
    auto plan = b.Plan("WaterTemple", kInRoom, 1200);
    REQUIRE(plan.size() == 1);
    CHECK(plan[0].player == 2);
    CHECK(plan[0].animation == "Wait");
    CHECK(plan[0].heard_ms == 1100);
    CHECK(b.Plan("WaterTemple", kAtDoor, 1200).empty());       // our Link outside his room
    CHECK(b.Plan("WaterTemple", std::nullopt, 1200).empty());  // our Link not read
    CHECK(b.Plan("DarkLinkStage", kInRoom, 1200).empty());     // another scene
    CHECK(b.Plan("WaterTemple", kInRoom, 1100 + kStaleMs + 1).empty());  // stale
    CHECK(b.Heard(On(3, 1, kAtDoor), 1200).has_value());
    CHECK(b.Plan("WaterTemple", kInRoom, 1300).size() == 1);  // P3's is outside the room
    // Five in the room: the four nearest.
    Bodies many;
    for (std::uint8_t p = 1; p <= 5; ++p) {
        many.Heard(On(p, 1, {-77.9f, 125.5f, -62.0f - 4.0f * p}), 0);
    }
    plan = many.Plan("WaterTemple", kInRoom, 10);
    REQUIRE(plan.size() == kMaxShown);
    CHECK(plan.front().player == 1);
    CHECK(plan.back().player == 4);
}

TEST_CASE("mirror bodies: an off ends its epoch for good, a later epoch wins, a leave forgets the player") {
    Bodies b;
    b.Heard(On(2, 3), 0);
    CHECK_FALSE(b.Heard(On(2, 2), 10));  // an older mirror's late sample
    CHECK(b.Plan("WaterTemple", kInRoom, 20).front().epoch == 3);
    CHECK(b.Heard(Off(2, 3), 30).value_or("").find("ended (epoch 3)") != std::string::npos);
    CHECK(b.Plan("WaterTemple", kInRoom, 40).empty());
    CHECK_FALSE(b.Heard(On(2, 3), 50));  // its sample, late on the other channel: dropped
    CHECK(b.Plan("WaterTemple", kInRoom, 60).empty());
    CHECK(b.Heard(On(2, 4), 70).has_value());  // his next Dark Link
    CHECK(b.Plan("WaterTemple", kInRoom, 80).front().epoch == 4);
    b.Left(2);
    CHECK(b.Plan("WaterTemple", kInRoom, 90).empty());
    CHECK_FALSE(b.Heard(On(0, 1), 0));  // never our own (unrelayed) number
    b.Heard(On(5, 1), 0);
    b.Clear();
    CHECK(b.Plan("WaterTemple", kInRoom, 1).empty());
}

TEST_CASE("mirror bodies: the play step: the sent name by the play call, then its frame when off by more than the slack") {
    CHECK(Decide("Wait", 3.0f, "Attack_A", 0.0f) == PlayStep::play);
    CHECK(Decide("", std::nullopt, "Wait", 0.0f) == PlayStep::play);  // nothing read: played
    CHECK(Decide("Attack_A", 3.0f, "Attack_A", 3.0f + kFrameSlack + 0.5f) == PlayStep::frame);
    CHECK(Decide("Attack_A", 3.0f, "Attack_A", 5.0f) == PlayStep::none);
    CHECK(Decide("Attack_A", std::nullopt, "Attack_A", 50.0f) == PlayStep::none);  // its frame unread: left to run
    CHECK(Decide("Wait", 3.0f, "", 0.0f) == PlayStep::none);
    // design-boss-copy-smooth-0151 P1: the sent playing frame is a timer; past its start window it is no place to
    // seek (before: set to 300, a frozen pose).
    CHECK(Decide("Attack_A", 3.0f, "Attack_A", 300.0f) == PlayStep::none);
    CHECK(Decide("Attack_A", 3.0f, "Attack_A", CoopNpcAnim::kStartWindow) == PlayStep::frame);
    CHECK(FrameNow(10.0f, 1000, 1000) == doctest::Approx(10.0f));
    CHECK(FrameNow(10.0f, 1000, 1100) == doctest::Approx(13.0f));
    CHECK(FrameNow(10.0f, 1000, 5000) == doctest::Approx(10.0f + kLeadCapMs * kFramesPerMs));  // capped
    CHECK(FrameNow(10.0f, 1000, 900) == doctest::Approx(10.0f));
}

TEST_CASE("mirror bodies: slot 0 read through the AS chain, the play request's layout, facing rows") {
    std::map<std::uint64_t, std::vector<std::uint8_t>> mem;
    const auto put = [&](std::uint64_t at, const void* data, std::size_t n) {
        const auto* p = static_cast<const std::uint8_t*>(data);
        for (std::size_t i = 0; i < n; ++i) mem[at + i] = {p[i]};
    };
    const ReadFn read = [&](std::uint64_t at, void* out, std::size_t n) {
        auto* p = static_cast<std::uint8_t*>(out);
        for (std::size_t i = 0; i < n; ++i) {
            const auto it = mem.find(at + i);
            p[i] = it == mem.end() ? 0 : it->second[0];
        }
        return true;
    };
    const std::uint64_t actor = 0x1000, table = 0x2000, as = 0x3000, inner = 0x4000, controller = 0x5000,
                        array = 0x6000, slot = 0x7000, name = 0x8000;
    const std::int32_t count = 3;
    const float frame = 21.5f;
    put(actor + addr::kActorComponents, &table, 8);
    put(table + addr::kComponentsAs, &as, 8);
    put(as + addr::kAsInner, &inner, 8);
    put(inner + addr::kAsController, &controller, 8);
    put(controller + addr::kAsSlotCount, &count, 4);
    put(controller + addr::kAsSlotArray, &array, 8);
    put(array, &slot, 8);
    put(slot + addr::kAsSlotName, &name, 8);
    put(name, "Attack_B", 9);
    const float other = 99.0f;  // +0xe8: not the playing frame (design-boss-copy-smooth-0151 P1)
    put(slot + 0xe8, &other, 4);
    put(slot + addr::kAsSlotPlayFrame, &frame, 4);
    CHECK(AsController(read, actor) == controller);
    CHECK(SlotName(read, controller) == "Attack_B");
    CHECK(SlotFrame(read, controller).value_or(-1.0f) == doctest::Approx(21.5f));
    CHECK(AsController(read, 0) == 0);
    CHECK(AsController(read, 0x9000) == 0);  // no components

    const auto req = PlayRequest(actor, name);
    std::uint64_t a = 0, n = 0;
    std::int32_t s = -1;
    float rate = 0.0f, unset = 0.0f;
    std::memcpy(&a, req.data(), 8);
    std::memcpy(&n, req.data() + 8, 8);
    std::memcpy(&s, req.data() + 0x10, 4);
    std::memcpy(&rate, req.data() + 0x14, 4);
    std::memcpy(&unset, req.data() + 0x18, 4);
    CHECK(a == actor);
    CHECK(n == name);
    CHECK(s == 0);
    CHECK(rate == 1.0f);
    CHECK(unset == -1.0f);

    for (float yaw : {0.0f, 1.0f, -2.5f, 3.0f}) {
        CHECK(YawOf(RowsOfYaw(yaw)) == doctest::Approx(yaw).epsilon(1e-4));
    }
    const Rows r = RowsOfYaw(0.0f);
    CHECK(r[0] == 1.0f);
    CHECK(r[4] == 1.0f);
    CHECK(r[8] == 1.0f);
}

TEST_CASE("mirror bodies: LICHII_COOP_DARKLINK_SHOW is on unless 0, the body is the Dark Link form's copy") {
    CHECK(ShowSwitch(""));
    CHECK(ShowSwitch("1"));
    CHECK_FALSE(ShowSwitch("0"));
    CHECK(kCopyActor == "CoopFormCopy_MiddleBoss_DarkLink");
}
