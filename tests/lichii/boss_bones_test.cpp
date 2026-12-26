// SPDX-License-Identifier: GPL-3.0-or-later
// design-boss-copies-0152 P5: a boss copy drawn by its owner's bones (lichii/hook/coop_boss_bones.cpp). The game side
// (a skeleton read, staged and written at its world build) is in pose_test.cpp, beside its made-up skeletons.
#include <doctest/doctest.h>

#include <cmath>
#include <set>
#include <vector>

#include "coop/protocol/codec.hpp"
#include "coop_boss_bones.h"
#include "coop_objects_sync.h"

using namespace CoopBossBones;
using coop::protocol::ObjectId;
using coop::protocol::ObjectPose;

namespace {

constexpr std::uint32_t kSkeleton = 0x1234u << 9 | 100u;
constexpr std::uint64_t kStart = 50'000'000;

// `n` bones, all turned by `angle` about z, moved by `x`.
Body BodyAt(std::size_t n, float angle, float x = 0.0f) {
    Body out(n);
    for (std::size_t i = 0; i < n; ++i) {
        out[i].bone = static_cast<std::uint16_t>(i);
        out[i].rotation = CoopPose::Quat{0.0f, 0.0f, std::sin(angle / 2), std::cos(angle / 2)};
        out[i].translation = CoopPose::Vec3{x, 0.0f, 0.0f};
        out[i].scale = CoopPose::Vec3{1.0f, 1.0f, 1.0f};
    }
    return out;
}
float Angle(const CoopPose::BonePose& b) { return 2.0f * std::atan2((*b.rotation)[2], (*b.rotation)[3]); }

ObjectPose Stamped(ObjectPose pose, std::uint64_t t, std::uint32_t sequence, std::uint8_t player = 2,
                   std::uint16_t epoch = 1, std::uint64_t id = 7) {
    pose.player_number = player;
    pose.id = ObjectId{coop::protocol::ObjectKind::placed, 0, id};
    pose.epoch = epoch;
    pose.time = {t, sequence};
    return pose;
}
// A whole body in one pose.
ObjectPose Whole(std::uint64_t t, std::uint32_t sequence, float angle, std::uint8_t player = 2, std::uint16_t epoch = 1,
                 std::uint64_t id = 7) {
    ObjectPose p;
    p.skeleton = kSkeleton;
    p.total = 4;
    for (const auto& b : BodyAt(4, angle, angle)) {
        coop::protocol::PoseBone w;
        w.bone = b.bone;
        w.rotation = CoopPose::PackRot32(*b.rotation);
        w.translation = CoopPose::PackUnit(*b.translation);
        w.scale = CoopPose::PackUnit(*b.scale);
        p.bones.push_back(w);
    }
    return Stamped(p, t, sequence, player, epoch, id);
}

}  // namespace

TEST_CASE("boss bones: the first sends carry every bone whole, then only what changed, and each bone whole again in time") {
    Encoder e;
    std::uint64_t t = kStart;
    std::set<std::uint16_t> came;
    for (std::size_t k = 0; k < kFirstSends; ++k, t += 33'000) {
        const ObjectPose p = e.Next(kSkeleton, BodyAt(237, 0.1f), t);
        CHECK(p.total == 237);
        for (const auto& b : p.bones) {
            CHECK((b.rotation && b.translation && b.scale));
            came.insert(b.bone);
        }
        CHECK(coop::protocol::encode(Stamped(p, t, 1)).has_value());  // what the wire takes
    }
    CHECK(came.size() == 237);
    // At rest: only the round of whole ones goes on, every bone within half a second.
    std::set<std::uint16_t> again;
    std::size_t most = 0;
    for (const std::uint64_t until = t + 500'000; t < until; t += 33'000) {
        const ObjectPose p = e.Next(kSkeleton, BodyAt(237, 0.1f), t);
        most = std::max(most, p.bones.size());
        for (const auto& b : p.bones) again.insert(b.bone);
    }
    CHECK(again.size() == 237);
    CHECK(most <= 237 / 10);
    // One turning body: every bone goes, those out of their turn with the rotation only.
    const ObjectPose moved = e.Next(kSkeleton, BodyAt(237, 0.4f), t);
    CHECK(moved.bones.size() == 237);
    std::size_t lean = 0;
    for (const auto& b : moved.bones) lean += b.rotation && !b.translation && !b.scale ? 1 : 0;
    CHECK(lean >= 200);
    // A changed value goes twice (one may be lost), then no more.
    CHECK(e.Next(kSkeleton, BodyAt(237, 0.4f), t + 33'000).bones.size() == 237);
    CHECK(e.Next(kSkeleton, BodyAt(237, 0.4f), t + 66'000).bones.size() < 30);
}

TEST_CASE("boss bones: a pose is blended at the time asked for, held after the newest, none before the first") {
    Track track;
    CHECK(track.Add(Whole(kStart, 1, 0.0f), kStart) == Track::Took::yes);
    CHECK(track.Add(Whole(kStart + 40'000, 2, 0.4f), kStart + 40'000) == Track::Took::yes);
    CHECK(track.Add(Whole(kStart + 80'000, 3, 0.6f), kStart + 80'000) == Track::Took::yes);
    CHECK_FALSE(track.At(kStart - 1));
    const auto quarter = track.At(kStart + 10'000);
    REQUIRE(quarter);
    CHECK(quarter->skeleton == kSkeleton);
    CHECK(Angle(quarter->bones[2]) == doctest::Approx(0.1f).epsilon(0.02));
    CHECK((*quarter->bones[2].translation)[0] == doctest::Approx(0.1f).epsilon(0.02));
    CHECK(Angle(track.At(kStart + 60'000)->bones[0]) == doctest::Approx(0.5f).epsilon(0.02));
    CHECK(Angle(track.At(kStart + 80'000 + kQuietUs)->bones[0]) == doctest::Approx(0.6f).epsilon(0.02));
    CHECK_FALSE(track.At(kStart + 80'001 + kQuietUs));
}

TEST_CASE("boss bones: a late, a repeated and an old owner's pose are dropped, a new owner starts anew") {
    Track track;
    CHECK(track.Add(Whole(kStart, 1, 0.0f), kStart) == Track::Took::yes);
    CHECK(track.Add(Whole(kStart + 66'000, 3, 0.4f), kStart + 66'000) == Track::Took::yes);
    CHECK(track.Add(Whole(kStart + 33'000, 2, 3.0f), kStart + 70'000) == Track::Took::late);
    CHECK(track.Add(Whole(kStart + 66'000, 3, 3.0f), kStart + 70'000) == Track::Took::late);
    CHECK(Angle(track.At(kStart + 33'000)->bones[0]) == doctest::Approx(0.2f).epsilon(0.02));
    // Handed over in the middle of a move: the new owner's poses only, no blend across the two.
    CHECK(track.Add(Whole(kStart + 90'000, 1, 1.0f, 3, 2), kStart + 90'000) == Track::Took::yes);
    CHECK(track.Player() == 3);
    CHECK_FALSE(track.At(kStart + 80'000));
    CHECK(track.Add(Whole(kStart + 99'000, 4, 0.5f, 2, 1), kStart + 99'000) == Track::Took::stale);
    CHECK(Angle(track.At(kStart + 95'000)->bones[0]) == doctest::Approx(1.0f).epsilon(0.02));
    // After a silence no slide from the pose before it.
    CHECK(track.Add(Whole(kStart + 900'000, 2, 2.0f, 3, 2), kStart + 900'000) == Track::Took::yes);
    CHECK_FALSE(track.At(kStart + 500'000));
}

TEST_CASE("boss bones: with poses lost, and from the middle of a stream, a copy has every bone within half a second") {
    Encoder e;
    Track track;
    std::uint64_t t = kStart;
    std::uint32_t n = 0;
    for (int i = 0; i < 30; ++i, t += 33'000) e.Next(kSkeleton, BodyAt(120, 0.0f), t);  // before we came
    std::uint64_t whole_at = 0;
    const std::uint64_t came = t;
    for (int i = 0; i < 60; ++i, t += 33'000) {
        const float angle = 0.02f * static_cast<float>(i);
        const ObjectPose p = Stamped(e.Next(kSkeleton, BodyAt(120, angle), t), t, ++n);
        if (i % 5 == 4) continue;  // lost
        track.Add(p, t);
        if (track.Whole() && whole_at == 0) whole_at = t;
        if (const auto at = track.At(t); at && i > 30) {
            for (const auto& b : at->bones) CHECK(std::fabs(Angle(b) - angle) < 0.01f);
        }
    }
    REQUIRE(whole_at != 0);
    CHECK(whole_at - came <= 1'000'000);  // (a lost pose's whole bones wait one more round)
}

TEST_CASE("boss bones: over the budget fewer poses go, the boss before its parts, never fewer bones") {
    CHECK(StepUs(1) < 33'000);
    CHECK(StepUs(3) == 50'000);
    CHECK(StepUs(15) == 60'000);
    CHECK(BudgetFor(1) == kOwnerBytes);
    CHECK(BudgetFor(3) <= kOwnerBytes);
    CHECK(BudgetFor(15) * 15 <= kRelayBytes);
    const auto placed = coop::protocol::ObjectKind::placed;
    const ObjectId boss{placed, 0, 9}, part_a{placed, 0, 1}, part_b{placed, 0, 2};
    const std::vector<Load> loads{{part_a, true, 1'500, false}, {part_b, true, 1'500, false}, {boss, false, 2'000, false}};
    CHECK(Fit(loads, BudgetFor(1)) == std::vector<ObjectId>{boss, part_a, part_b});
    CHECK(Fit(loads, BudgetFor(3)) == std::vector<ObjectId>{boss, part_a, part_b});
    CHECK(Fit(loads, 36'000) == std::vector<ObjectId>{boss, part_a});
    CHECK(Fit(loads, BudgetFor(15)).empty());  // 15 receivers: none at 10 a second; the animation, as before
    CHECK(Fit({{boss, false, 1'050, true}}, 10'000).size() == 1);  // one that had them keeps them a little over it
    CHECK(Fit({{boss, false, 1'050, false}}, 10'000).empty());
}

TEST_CASE("boss bones: off, and with no other player here, nothing goes") {
    Reset();
    SetOn(false);
    coop::protocol::ObjectSample s;
    s.id = ObjectId{coop::protocol::ObjectKind::placed, 0, 7};
    SetSources({{0x1000, ObjectId{coop::protocol::ObjectKind::placed, 0, 7}, false}});
    CHECK(Outgoing({s}, 1, kStart, kStart).empty());
    SetOn(true);
    SetSources({{0x1000, ObjectId{coop::protocol::ObjectKind::placed, 0, 7}, false}});
    CHECK(Outgoing({s}, 0, kStart, kStart).empty());
    CHECK(Outgoing({s}, 1, kStart, kStart).empty());  // nothing read yet
    SetOn(false);
    Reset();
}

TEST_CASE("boss bones: the fade takes its time both ways") {
    Fade f;
    CHECK(f.Step(true, kStart) == 0.0f);
    CHECK(f.Step(true, kStart + kFadeUs / 2) == doctest::Approx(0.5f));
    CHECK(f.Step(true, kStart + kFadeUs) == 1.0f);
    CHECK(f.Step(false, kStart + kFadeUs + kFadeUs / 4) == doctest::Approx(0.75f));
    CHECK(f.Step(false, kStart + 9 * kFadeUs) == 0.0f);
}

TEST_CASE("boss bones: a copy drawn by them may have its own animation further off") {
    CoopObjects::PlayWish p;
    CHECK(CoopObjects::FrameSlack(p) < kFrameSlack);
    p.by_bones = true;
    CHECK(CoopObjects::FrameSlack(p) == kFrameSlack);
}
