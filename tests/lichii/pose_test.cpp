// Tests for the pose copy's math and its track (lichii/hook/coop_pose.cpp).
#include <doctest/doctest.h>

#include <algorithm>
#include <chrono>
#include <thread>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <random>
#include <sstream>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "coop/presence/presence.hpp"
#include "coop/protocol/codec.hpp"
#include "coop_boss_bones.h"
#include "coop_form_copies_game.h"
#include "coop_pose.h"
#include "coop_puppet.h"

namespace {
// CoopPose keeps one state per process (received tracks by player and time, our outbox, the plan, SetAsShown). A
// test case left it behind for the next one: fairy_test's row 316 case gives player 5 a Navi track at t = 80e6, and
// pose_test's 'a stopped stream' case (player 5, t0 = 3e6) then saw it as fresh (Drives true): it failed only when
// both ran, in file order. Every test case (and each subcase pass) starts from a fresh CoopPose, in every test file
// (the Director's tests reach it too: PoseFrame, Drives).
struct FreshPose : doctest::IReporter {
    explicit FreshPose(const doctest::ContextOptions&) {}
    void report_query(const doctest::QueryData&) override {}
    void test_run_start() override {}
    void test_run_end(const doctest::TestRunStats&) override {}
    void test_case_start(const doctest::TestCaseData&) override { CoopPose::ResetForTests(); }
    void test_case_reenter(const doctest::TestCaseData&) override { CoopPose::ResetForTests(); }
    void test_case_end(const doctest::CurrentTestCaseStats&) override {}
    void test_case_exception(const doctest::TestCaseException&) override {}
    void subcase_start(const doctest::SubcaseSignature&) override {}
    void subcase_end() override {}
    void log_assert(const doctest::AssertData&) override {}
    void log_message(const doctest::MessageData&) override {}
    void test_case_skipped(const doctest::TestCaseData&) override {}
};
REGISTER_LISTENER("fresh-coop-pose", 1, FreshPose);
}  // namespace

namespace {

using CoopPose::Quat;
using CoopPose::Rows;

bool Near(float a, float b, float eps = 1e-3f) { return std::fabs(a - b) <= eps; }

bool SameRotation(const Quat& a, const Quat& b) {
    const float dot = a[0] * b[0] + a[1] * b[1] + a[2] * b[2] + a[3] * b[3];
    return Near(std::fabs(dot), 1.0f, 1e-3f);
}

CoopPose::Pose OneBone(const Quat& q, float x) {
    CoopPose::Pose p;
    p.skeleton = 7;
    CoopPose::BonePose b;
    b.bone = 3;
    b.rotation = q;
    b.translation = CoopPose::Vec3{x, 0, 0};
    p.bones = {b};
    return p;
}

}  // namespace

TEST_CASE("pose: matrix and quaternion round trip") {
    const float s = std::sqrt(0.5f);
    for (const Quat q : {Quat{0, 0, 0, 1}, Quat{s, 0, 0, s}, Quat{0, 1, 0, 0}, Quat{0, 0, 1, 0},
                         Quat{1, 0, 0, 0}, Quat{0.1f, -0.7f, 0.3f, 0.64f}}) {
        const Quat back = CoopPose::RowsToQuat(CoopPose::QuatToRows(q));
        const Quat sent = CoopPose::UnpackRot32(CoopPose::PackRot32(q));  // the wire's packing (pose-rot32)
        float dot = 0.0f, len = 0.0f;
        for (std::size_t k = 0; k < 4; ++k) {
            dot += back[k] * sent[k];
            len += q[k] * q[k];
        }
        CHECK(std::fabs(dot) > 0.99999f);  // within 0.5 degrees
        CHECK(std::fabs(back[0] * q[0] + back[1] * q[1] + back[2] * q[2] + back[3] * q[3]) ==
              doctest::Approx(std::sqrt(len)).epsilon(1e-4));
    }
    // 90 degrees about z turns x into y: column vectors, rows as stored.
    const Rows r = CoopPose::QuatToRows({0, 0, s, s});
    CHECK(Near(r[0], 0));
    CHECK(Near(r[1], -1));
    CHECK(Near(r[3], 1));
    CHECK(CoopPose::RowsToQuat(r)[3] >= 0.0f);
}

TEST_CASE("pose: packing normalises and gives w >= 0") {
    CHECK(CoopPose::UnpackRot32(CoopPose::PackRot32({0, 0, 0, -2})) == Quat{0, 0, 0, 1});
    CHECK(CoopPose::UnpackRot32(CoopPose::PackRot32({0, 0, 0, 0})) == Quat{0, 0, 0, 1});
}

TEST_CASE("pose: nlerp takes the short way") {
    const Quat a{0, 0, 0, 1};
    const Quat b{0, 0, 0, -1};  // the same rotation
    CHECK(SameRotation(CoopPose::Nlerp(a, b, 0.5f), a));
}

TEST_CASE("pose: the track blends the last two over their interval") {
    CoopPose::Track t;
    CHECK_FALSE(t.At(0));
    const float s = std::sqrt(0.5f);
    t.Push(OneBone({0, 0, 0, 1}, 0.0f), 1000);
    CHECK(t.At(1000)->bones[0].translation->at(0) == 0.0f);
    t.Push(OneBone({0, 0, s, s}, 2.0f), 1040);
    const auto mid = t.At(1060);
    REQUIRE(mid);
    CHECK(Near(mid->bones[0].translation->at(0), 1.0f));
    CHECK(SameRotation(*mid->bones[0].rotation, CoopPose::Nlerp({0, 0, 0, 1}, {0, 0, s, s}, 0.5f)));
    CHECK(Near(t.At(2000)->bones[0].translation->at(0), 2.0f));
    // Another skeleton starts over.
    auto other = OneBone({0, 0, 0, 1}, 5.0f);
    other.skeleton = 8;
    t.Push(other, 1100);
    CHECK(Near(t.At(1101)->bones[0].translation->at(0), 5.0f));
}

TEST_CASE("pose: translations and scales pack in 1/8192") {
    const auto p = CoopPose::PackUnit({0.5838f, -1.0f, 9.0f});
    CHECK(p[0] == 4782);
    CHECK(p[1] == -8192);
    CHECK(p[2] == 32767);  // clamped
    CHECK(Near(CoopPose::UnpackUnit(p)[0], 0.5838f, 1e-3f));
}

TEST_CASE("pose: a different bone list starts the blend over") {
    CoopPose::Track t;
    t.Push(OneBone({0, 0, 0, 1}, 0.0f), 0);
    auto other = OneBone({0, 0, 0, 1}, 4.0f);
    other.bones[0].bone = 9;  // bone 3 is gone: nothing to blend from
    t.Push(other, 40);
    CHECK(Near(t.At(50)->bones[0].translation->at(0), 4.0f));
}

// puppet-smooth-a-2: a pose that only adds a bone (one that moved for the first time, the rest of
// a first pose the budget split) keeps the blend; starting over held the puppet, then jumped it.
TEST_CASE("pose: a pose that adds a bone keeps the blend (timed and untimed)") {
    auto two = OneBone({0, 0, 0, 1}, 4.0f);
    two.bones.push_back(two.bones[0]);
    two.bones[1].bone = 9;
    two.bones[1].translation = CoopPose::Vec3{7.0f, 0, 0};
    CoopPose::Track t;
    t.Push(OneBone({0, 0, 0, 1}, 0.0f), 0);
    t.Push(two, 40);
    auto at = t.At(60);
    REQUIRE(at);
    REQUIRE(at->bones.size() == 2);
    CHECK(Near(at->bones[0].translation->at(0), 2.0f));  // half way, not the newest at once
    CHECK(Near(at->bones[1].translation->at(0), 7.0f));  // the new bone as first heard

    CoopPose::Track timed;
    timed.Push(OneBone({0, 0, 0, 1}, 0.0f), 1000, 1000);
    timed.Push(two, 1040, 1040);
    at = timed.At(1020 + CoopPose::kShowDelayMs);
    REQUIRE(at);
    REQUIRE(at->bones.size() == 2);
    CHECK(Near(at->bones[0].translation->at(0), 2.0f));
    CHECK(Near(at->bones[1].translation->at(0), 7.0f));

    // A part a kept bone did not have is added the same way.
    auto more = two;
    more.bones[1].scale = CoopPose::Vec3{1.0f, 1.0f, 1.0f};
    timed.Push(more, 1080, 1080);
    at = timed.At(1060 + CoopPose::kShowDelayMs);
    REQUIRE(at);
    REQUIRE(at->bones.size() == 2);
    CHECK(Near(at->bones[0].translation->at(0), 4.0f));
    CHECK(at->bones[1].scale.has_value());
}

namespace {

// Guest memory as a few flat regions.
class FakeGuest : public CoopPuppet::Guest {
public:
    void Map(std::uint64_t at, std::size_t size) { regions_[at].assign(size, 0); }
    bool Read(std::uint64_t address, void* out, std::size_t size) override {
        auto* p = Find(address, size);
        if (p == nullptr) return false;
        std::memcpy(out, p, size);
        return true;
    }
    bool Write(std::uint64_t address, const void* in, std::size_t size) override {
        auto* p = Find(address, size);
        if (p == nullptr) return false;
        std::memcpy(p, in, size);
        return true;
    }
    template <typename T>
    void Put(std::uint64_t at, T value) { REQUIRE(Write(at, &value, sizeof(T))); }
    template <typename T>
    T Get(std::uint64_t at) {
        T value{};
        REQUIRE(Read(at, &value, sizeof(T)));
        return value;
    }

private:
    std::uint8_t* Find(std::uint64_t address, std::size_t size) {
        auto it = regions_.upper_bound(address);
        if (it == regions_.begin()) return nullptr;
        --it;
        if (address + size > it->first + it->second.size()) return nullptr;
        return it->second.data() + (address - it->first);
    }
    std::map<std::uint64_t, std::vector<std::uint8_t>> regions_;
};

constexpr std::uint64_t kMain = 0x80000000;
constexpr std::uint32_t kBones = 8;
namespace paddr = CoopPose::addr;

// An actor whose skeleton has `count` identity bones; returns the local array.
std::uint64_t MakeActor(FakeGuest& g, std::uint64_t actor, std::string_view model = {},
                        std::uint32_t count = kBones) {
    const std::uint64_t parts = actor + 0x1000, first = actor + 0x2000, second = actor + 0x3000,
                        holder = actor + 0x4000, skel = actor + 0x5000, local = actor + 0x10000,
                        res = actor + 0x7000;
    for (std::uint64_t at : {actor, parts, first, second, holder, skel, res}) g.Map(at, 0x400);
    g.Map(local, count * paddr::kLocalStride);
    g.Put(actor + 0x2c, std::uint32_t{4});
    g.Put(actor + paddr::kSkeletonPath[0], parts);
    g.Put(parts + paddr::kSkeletonPath[1], first);
    g.Put(first + paddr::kSkeletonPath[2], second);
    g.Put(second + paddr::kSkeletonPath[3], holder);
    g.Put(holder + paddr::kSkeletonPath[4], skel);
    g.Put(holder + paddr::kModelResource, res);
    g.Put(res, std::array<char, 4>{'F', 'M', 'D', 'L'});
    if (!model.empty()) {
        const std::uint64_t name = res + 0x100;
        g.Put(res + paddr::kModelName, name);
        g.Put(name, static_cast<std::uint16_t>(model.size()));
        REQUIRE(g.Write(name + 2, model.data(), model.size()));
    }
    g.Put(skel + paddr::kBoneCount, static_cast<std::uint16_t>(count));
    g.Put(skel + paddr::kLocalArray, local);
    for (std::uint32_t i = 0; i < count; ++i) {
        const std::uint64_t b = local + i * paddr::kLocalStride;
        g.Put(b + 0x10, CoopPose::Vec3{1, 1, 1});
        g.Put(b + 0x20, 1.0f);
        g.Put(b + 0x34, 1.0f);
        g.Put(b + 0x48, 1.0f);
    }
    return local;
}

// The scene module's chain down to the local player, as PlayerReader walks it.
void MakePlayerChain(FakeGuest& g, std::uint64_t actor) {
    const std::uint64_t scene = 0x500000000, table = scene + 0x1000, array = scene + 0x2000,
                        manager = scene + 0x3000, link = scene + 0x4000, holder = scene + 0x5000;
    g.Map(kMain + 0x4e97000, 0x1000);
    for (std::uint64_t at : {scene, table, array, manager, link, holder}) g.Map(at, 0x400);
    g.Put(kMain + 0x4e97648, scene);
    g.Put(scene + 0x1f0, table);
    g.Put(table + 0x50, std::uint32_t{0x10});
    g.Put(table + 0x58, array);
    g.Put(array + 0x78, manager);
    g.Put(manager + 0x30, std::uint64_t{1});
    g.Put(manager + 0x40, link);
    g.Put(link + 0x10, std::uint32_t{5});
    g.Put(link + 0x8, holder);
    g.Put(holder + 0x48, std::uint32_t{5});
    g.Put(holder + 0x40, actor);
}

}  // namespace

TEST_CASE("pose: the local skeleton's moving bones reach the debug puppet") {
    FakeGuest g;
    const std::uint64_t player = 0x600000000, puppet = 0x700000000;
    const std::uint64_t mine = MakeActor(g, player);
    const std::uint64_t theirs = MakeActor(g, puppet);
    MakePlayerChain(g, player);
    std::vector<std::string> lines;
    CoopPose::SetLog([&](const std::string& l) { lines.push_back(l); }, true);
    const std::vector<std::pair<std::uint8_t, std::uint64_t>> puppets{{0, puppet}};

    CoopPose::OnCalcFrame(g, kMain, puppets, 1000);  // the first read: nothing moves yet
    const std::uint64_t bone5 = mine + 5 * paddr::kLocalStride;
    const float s = std::sqrt(0.5f);
    const CoopPose::Rows r = CoopPose::QuatToRows({0, 0, s, s});
    for (int row = 0; row < 3; ++row) {
        g.Put(bone5 + 0x20 + row * 16, CoopPose::Vec3{r[row * 3], r[row * 3 + 1], r[row * 3 + 2]});
    }
    g.Put(bone5 + 0x50, CoopPose::Vec3{0.1f, 0.2f, 0.3f});
    g.Put(bone5, std::uint32_t{0x3800000});
    CoopPose::OnCalcFrame(g, kMain, puppets, 1016);

    const std::uint64_t copy5 = theirs + 5 * paddr::kLocalStride;
    CHECK(Near(g.Get<float>(copy5 + 0x24), r[1]));
    CHECK(Near(g.Get<float>(copy5 + 0x30), r[3]));
    CHECK(Near(g.Get<float>(copy5 + 0x54), 0.2f));
    CHECK(g.Get<std::uint32_t>(copy5) == 0x3800000);
    // A bone that never moved is left alone.
    CHECK(g.Get<float>(theirs + 4 * paddr::kLocalStride + 0x20) == 1.0f);

    // Nothing wrote over it: the next frame counts it kept.
    CoopPose::OnCalcFrame(g, kMain, puppets, 2100);
    REQUIRE_FALSE(lines.empty());
    CHECK(lines.back().find("8 bones, 1 moving") != std::string::npos);
    CHECK(lines.back().find("kept 1, overwritten 0") != std::string::npos);
    CoopPose::SetLog({}, false);
}

TEST_CASE("pose: a pose of another model is not written") {
    FakeGuest g;
    const std::uint64_t player = 0x600000000, puppet = 0x700000000;
    const std::uint64_t mine = MakeActor(g, player, "Player_Child");
    const std::uint64_t theirs = MakeActor(g, puppet, "Player_Adult");
    MakePlayerChain(g, player);
    std::vector<std::string> lines;
    CoopPose::SetLog([&](const std::string& l) { lines.push_back(l); }, true);
    const std::vector<std::pair<std::uint8_t, std::uint64_t>> puppets{{0, puppet}};
    CoopPose::OnCalcFrame(g, kMain, puppets, 5000);
    g.Put(mine + 2 * paddr::kLocalStride + 0x50, CoopPose::Vec3{0.5f, 0, 0});
    CoopPose::OnCalcFrame(g, kMain, puppets, 5016);
    CHECK(g.Get<float>(theirs + 2 * paddr::kLocalStride + 0x50) == 0.0f);  // untouched
    CoopPose::OnCalcFrame(g, kMain, puppets, 6100);
    REQUIRE_FALSE(lines.empty());
    CHECK(lines.back().find("Player_Child 8 bones") != std::string::npos);
    CHECK(lines.back().find("0 written/s") != std::string::npos);
    CoopPose::SetLog({}, false);
    CHECK(CoopPose::SkeletonId(309, "Player_Child") != CoopPose::SkeletonId(309, "Player_Adult"));
    CHECK(CoopPose::BoneCountOf(CoopPose::SkeletonId(309, "Player_Adult")) == 309);
}

TEST_CASE("pose: CopySkeleton copies every bone between skeletons of one size") {
    FakeGuest g;
    const std::uint64_t navi = 0x600000000, fairy = 0x700000000, link = 0x800000000;
    const std::uint64_t from = MakeActor(g, navi, "Npc_Navi");
    const std::uint64_t to = MakeActor(g, fairy, "Npc_Navi");
    g.Put(from + 3 * paddr::kLocalStride + 0x50, CoopPose::Vec3{0.25f, 0.5f, 0});
    g.Put(from + 5 * paddr::kLocalStride + 0x24, 0.75f);  // a rotation entry
    std::string note;
    REQUIRE(CoopPose::CopySkeleton(g, navi, fairy, &note));
    CHECK(note == "Npc_Navi 8 bones -> Npc_Navi 8 bones");
    CHECK(g.Get<float>(to + 3 * paddr::kLocalStride + 0x54) == 0.5f);
    CHECK(g.Get<float>(to + 5 * paddr::kLocalStride + 0x24) == 0.75f);

    // No skeleton on one side: nothing copied, and why.
    g.Map(link, 0x400);
    CHECK_FALSE(CoopPose::CopySkeleton(g, link, fairy, &note));
    CHECK(note == "no skeleton on the source");
}

namespace {

// `piece` in `actor`'s hand slot `slot`, in `state` (4 out, 6 put away).
void Hold(FakeGuest& g, std::uint64_t actor, std::uint32_t slot, std::uint64_t piece,
          std::uint32_t state = 4) {
    namespace pa = CoopPuppet::addr;
    const std::uint64_t parts = actor + 0x1000;  // as MakeActor maps it
    const std::uint64_t eu = actor + 0x8000, holder = actor + 0x9000;
    std::uint8_t probe = 0;
    if (!g.Read(eu, &probe, 1)) g.Map(eu, 0x400);  // once: Map clears it
    if (!g.Read(holder, &probe, 1)) g.Map(holder, 0x400);
    g.Put(parts + pa::kPartsEquipmentUser, eu);
    for (std::uint32_t s = 0; s < 8; ++s) {
        if (g.Get<std::uint32_t>(eu + pa::kEquipSlots + pa::kEquipSlotStride * s + pa::kEquipSlotId) == 0) {
            g.Put(eu + pa::kEquipSlots + pa::kEquipSlotStride * s + pa::kEquipSlotId, 0xFFFFFFFFu);
        }
    }
    const std::uint64_t link = eu + pa::kEquipSlots + pa::kEquipSlotStride * slot;
    g.Put(link + pa::kEquipSlotId, std::uint32_t{0x40 + slot});
    g.Put(link + pa::kEquipSlotHolder, holder + 0x40 * slot);
    g.Put(holder + 0x40 * slot + pa::kHolderActor, piece);
    g.Put(piece + pa::kActorState, state);
}

}  // namespace

TEST_CASE("pose: the piece in a hand goes as a pose of its own skeleton (issue 158)") {
    FakeGuest g;
    const std::uint64_t player = 0x600000000, puppet = 0x700000000;
    const std::uint64_t sling = 0x610000000, copy = 0x710000000, sword = 0x620000000;
    MakeActor(g, player, "Player_Child");
    MakeActor(g, puppet, "Player_Child");
    const std::uint64_t mine = MakeActor(g, sling, "Weapon_Range_SlingShot_t158");
    const std::uint64_t theirs = MakeActor(g, copy, "Weapon_Range_SlingShot_t158");
    MakeActor(g, sword, "Weapon_Sword_t158");
    MakePlayerChain(g, player);
    Hold(g, player, 3, sling);
    Hold(g, player, 0, sword);  // the sword is not a piece that is sent
    Hold(g, puppet, 3, copy);
    CoopPose::SetLog({}, false);
    const std::uint32_t id = CoopPose::SkeletonId(kBones, "Weapon_Range_SlingShot_t158");
    const std::vector<std::pair<std::uint8_t, std::uint64_t>> puppets{{3, puppet}};

    // Ours is pulled back: bone 2 moved, and the puppet's copy is still at rest.
    g.Put(mine + 2 * paddr::kLocalStride + 0x50, CoopPose::Vec3{0.0f, -0.3f, 0.0f});
    CoopPose::OnCalcFrame(g, kMain, puppets, 100'000);
    auto out = CoopPose::TakeOutgoing(5, 100'000);
    REQUIRE(out.size() == 2);  // Link's pose, then the slingshot's
    CHECK(out[1].skeleton == id);
    CHECK(out[1].bones.size() == kBones);  // every bone of a piece
    for (auto& m : out) {
        m.player_number = 3;
        CoopPose::Receive(m, 100'000);
    }
    CoopPose::OnCalcFrame(g, kMain, puppets, 100'016);
    CHECK(Near(g.Get<float>(theirs + 2 * paddr::kLocalStride + 0x54), -0.3f));

    // Unchanged: not sent again until kPieceRefreshMs has gone.
    CoopPose::OnCalcFrame(g, kMain, puppets, 100'070);  // one send interval (15/s) on
    CHECK(CoopPose::TakeOutgoing(5, 100'070).size() == 1);
    CoopPose::OnCalcFrame(g, kMain, puppets, 100'000 + CoopPose::kPieceRefreshMs + 10);
    CHECK(CoopPose::TakeOutgoing(5, 100'000 + CoopPose::kPieceRefreshMs + 10).size() == 2);

    // Shot: the band goes back. The puppet's copy lets go too.
    g.Put(mine + 2 * paddr::kLocalStride + 0x50, CoopPose::Vec3{0.0f, 0.0f, 0.0f});
    CoopPose::OnCalcFrame(g, kMain, puppets, 100'400);
    out = CoopPose::TakeOutgoing(5, 100'400);
    REQUIRE(out.size() == 2);
    for (auto& m : out) {
        m.player_number = 3;
        CoopPose::Receive(m, 100'400);
    }
    CoopPose::OnCalcFrame(g, kMain, puppets, 100'800);  // one interval on: the newest
    CHECK(Near(g.Get<float>(theirs + 2 * paddr::kLocalStride + 0x54), 0.0f));

    // Put away (state 6): neither sent nor written.
    Hold(g, player, 3, sling, 6);
    Hold(g, puppet, 3, copy, 6);
    g.Put(theirs + 2 * paddr::kLocalStride + 0x54, 0.7f);
    CoopPose::OnCalcFrame(g, kMain, puppets, 101'000);
    CHECK(CoopPose::TakeOutgoing(5, 101'000).size() == 1);
    CoopPose::OnCalcFrame(g, kMain, puppets, 101'016);
    CHECK(g.Get<float>(theirs + 2 * paddr::kLocalStride + 0x54) == 0.7f);
    // Poses still came lately: the puppet plays no AS command of its own.
    CHECK(CoopPose::Drives(3, 101'016));
}

TEST_CASE("pose: a bone our game holds still at its own value reaches the puppet whole (issue 152)") {
    // held-piece: only bones that moved since the first read went in the moving pose, so a bone held
    // still away from the puppet's value (Weapon_R, the Ocarina's hand bone) was never sent and the
    // Ocarina hung turned. Every bone also goes whole now and then (StillPicker).
    FakeGuest g;
    const std::uint64_t player = 0x600000000, puppet = 0x700000000;
    const std::uint64_t mine = MakeActor(g, player, "Player_t152");  // a new skeleton: a first read of its own
    const std::uint64_t theirs = MakeActor(g, puppet, "Player_t152");
    MakePlayerChain(g, player);
    CoopPose::SetLog({}, false);
    const std::vector<std::pair<std::uint8_t, std::uint64_t>> puppets{{4, puppet}};
    // Bone 4 is held at a turn of its own from the first read on: it never "moves".
    const std::uint64_t bone4 = mine + 4 * paddr::kLocalStride;
    const float h = std::sqrt(0.5f);
    const CoopPose::Rows r = CoopPose::QuatToRows({h, 0, 0, h});
    for (int row = 0; row < 3; ++row) {
        g.Put(bone4 + 0x20 + row * 16, CoopPose::Vec3{r[row * 3], r[row * 3 + 1], r[row * 3 + 2]});
    }
    g.Put(bone4 + 0x50, CoopPose::Vec3{0.0f, 0.25f, 0.0f});
    CoopPose::OnCalcFrame(g, kMain, puppets, 200'000);
    auto out = CoopPose::TakeOutgoing(5, 200'000);
    REQUIRE_FALSE(out.empty());
    bool has4 = false;
    for (const auto& b : out[0].bones) {
        if (b.bone == 4) {
            has4 = b.rotation.has_value() && b.translation.has_value() && b.scale.has_value();
        }
    }
    CHECK(has4);  // whole, though it never moved
    // puppet-budget: the whole bones are inside the send's byte budget, with the moving ones.
    std::size_t send_bytes = 0;
    for (const auto& m : out) send_bytes += CoopPose::WireBytes(m);
    CHECK(send_bytes <= CoopPose::PlanFor(0).bytes);
    for (auto& m : out) {
        m.player_number = 4;
        CoopPose::Receive(m, 200'000);
    }
    CoopPose::OnCalcFrame(g, kMain, puppets, 200'016);
    const std::uint64_t copy4 = theirs + 4 * paddr::kLocalStride;
    CHECK(Near(g.Get<float>(copy4 + 0x24), r[1]));
    CHECK(Near(g.Get<float>(copy4 + 0x28), r[2]));
    CHECK(Near(g.Get<float>(copy4 + 0x54), 0.25f));

    // Sent again only after kStillRefreshMs.
    CoopPose::StillPicker picker;
    std::vector<coop::protocol::PoseBone> all(20);
    for (std::size_t i = 0; i < all.size(); ++i) all[i].bone = static_cast<std::uint16_t>(i);
    CHECK(picker.Pick(1, all, 1000).size() == CoopPose::kStillBones);
    CHECK(picker.Pick(1, all, 1066).front().bone == CoopPose::kStillBones);  // the next ones, never sent
    CHECK(picker.Pick(1, all, 1133).size() == all.size() - 2 * CoopPose::kStillBones);
    CHECK(picker.Pick(1, all, 1200).empty());
    CHECK(picker.Pick(1, all, 1000 + CoopPose::kStillRefreshMs).size() == CoopPose::kStillBones);
    // Merged with the moving pick: one list in bone order, a bone in both once.
    std::vector<coop::protocol::PoseBone> moving(2), whole(2);
    moving[0].bone = 1; moving[1].bone = 5;
    whole[0].bone = 3; whole[1].bone = 5; whole[1].scale.emplace();
    const auto merged = CoopPose::MergeBones(moving, whole);
    REQUIRE(merged.size() == 3);
    CHECK(merged[0].bone == 1);
    CHECK(merged[1].bone == 3);
    CHECK(merged[2].bone == 5);
    CHECK(merged[2].scale.has_value());
}

TEST_CASE("pose: Fill keeps a part a partial pose leaves out (a whole bone sent earlier)") {
    CoopPose::Track track;
    CoopPose::Pose whole;
    whole.skeleton = 9;
    CoopPose::BonePose b;
    b.bone = 2;
    b.rotation = CoopPose::Quat{0, 0, 0, 1};
    b.translation = CoopPose::Vec3{0.5f, 0, 0};
    b.scale = CoopPose::Vec3{1, 1, 1};
    whole.bones.push_back(b);
    track.Push(whole, 100);
    CoopPose::Pose part;
    part.skeleton = 9;
    CoopPose::BonePose p;
    p.bone = 2;
    p.rotation = CoopPose::Quat{1, 0, 0, 0};
    part.bones.push_back(p);
    const auto got = track.Fill(part);
    REQUIRE(got.bones.size() == 1);
    CHECK((*got.bones[0].rotation)[0] == 1.0f);       // the new part
    REQUIRE(got.bones[0].translation.has_value());     // the old one kept
    CHECK((*got.bones[0].translation)[0] == 0.5f);
    CHECK(got.bones[0].scale.has_value());
}

TEST_CASE("pose: poses of the highest player number are kept (16 players), one past it is not") {
    CoopPose::SetLog({}, false);
    const std::uint8_t top = coop::protocol::kMaxPlayers;
    for (const std::uint8_t n : {top, static_cast<std::uint8_t>(top + 1)}) {
        coop::protocol::PlayerPose m;
        m.player_number = n;
        m.skeleton = 0x16161616;
        m.bones.push_back(coop::protocol::PoseBone{1, 0, CoopPose::PackRot32({0, 0, 0, 1}), std::nullopt, std::nullopt});
        CoopPose::Receive(m, 900'000);
        CHECK(CoopPose::Drives(n, 900'010) == (n == top));
    }
}

namespace {
namespace proto16 = coop::protocol;

// A rotation of x = v / 32767 (w = w16 / 32767, then normalised) as the wire packs it: the tests below were written
// in the old s16 units (pose-rot32: the wire is one u32 now, one step = kRot32Step, about 45 of these units).
std::uint32_t Rot16(std::int16_t v, std::int16_t w16) {
    return CoopPose::PackRot32({static_cast<float>(v) / 32767.0f, 0.0f, 0.0f, static_cast<float>(w16) / 32767.0f});
}

// A Link-sized skeleton in motion: 300 moving bones, each turning a little
// every frame (bone i by i % 40 packed units a frame: limbs much, fingers
// little), a third with a moving translation too, as a run plays.
std::vector<proto16::PoseBone> Running(int frame) {
    std::vector<proto16::PoseBone> bones;
    for (std::uint16_t i = 0; i < 300; ++i) {
        proto16::PoseBone b;
        b.bone = i;
        const auto turn = static_cast<std::int16_t>((frame * (i % 40)) % 20000);
        b.rotation = Rot16(turn, 30000);
        if (i % 3 == 0) b.translation = std::array<std::int16_t, 3>{turn, 0, 0};
        bones.push_back(b);
    }
    return bones;
}

std::size_t Bytes(std::vector<proto16::PoseBone> bones) {
    proto16::PlayerPose m;
    m.skeleton = 0x1234;
    m.bones = std::move(bones);
    std::vector<std::uint8_t> out;
    REQUIRE(proto16::encode(proto16::Message{m}, out) == proto16::Error::none);
    return out.size();
}

CoopPose::Pose Unpacked(const std::vector<proto16::PoseBone>& bones) {
    CoopPose::Pose p;
    p.skeleton = 0x1234;
    for (const auto& b : bones) {
        CoopPose::BonePose o;
        o.bone = b.bone;
        o.flags = b.flags;
        if (b.rotation) o.rotation = CoopPose::UnpackRot32(*b.rotation);
        if (b.translation) o.translation = CoopPose::UnpackUnit(*b.translation);
        p.bones.push_back(o);
    }
    return p;
}
}  // namespace

TEST_CASE("pose: 16 players: a running Link costs about 13 KB/s, not 160 (bone budget, 15/s)") {
    // Before: every moving bone, 30 times a second.
    std::size_t before = 0;
    for (int f = 0; f < 60; f += 2) before += Bytes(Running(f));  // 30 sends in 1 s of 60 frames
    // Now: 15 sends a second, at most kFloorSendBytes each (48 bones of 18 bytes).
    CoopPose::BonePicker picker;
    std::size_t now = 0;
    for (int f = 0; f < 60; f += 4) {
        const auto sent = picker.Pick(0x1234, Running(f), static_cast<std::uint64_t>(1000 + f * 1000 / 60));
        CHECK(Bytes(sent) <= CoopPose::kFloorSendBytes);
        now += Bytes(sent);
    }
    MESSAGE("pose bytes per second: before " << before << ", now " << now);
    CHECK(before > 85'000);  // pose-rot32: a rotation is 4 bytes, not 8 (before it, ~117,000 here)
    CHECK(now < 16'000);
    // 16 players together: each game sends to 15, the host relays 16 x 15.
    MESSAGE("16 together, host relays 16 x 15: " << 16 * 15 * now * 8 / 1'000'000 << " Mbit/s");
    CHECK(16 * 15 * now * 8 < 32'000'000);
}

TEST_CASE("pose: the receiver keeps the bones a pose leaves out, and catches up once still") {
    CoopPose::BonePicker picker;
    CoopPose::Track track;
    std::uint64_t ms = 5000;
    auto send = [&](const std::vector<proto16::PoseBone>& full) {
        const auto sent = picker.Pick(0x1234, full, ms);
        CHECK(Bytes(sent) <= CoopPose::kFloorSendBytes);  // the default budget: the floor's bytes
        CoopPose::Pose got = track.Fill(Unpacked(sent));
        track.Push(std::move(got), ms);
        ms += 1000 / CoopPose::kSendHz;
    };
    // The first pose: only what the budget holds of 300, the rest follow in later ones.
    send(Running(0));
    REQUIRE(track.At(ms));
    CHECK(track.At(ms)->bones.size() < 300);
    for (int f = 4; f < 120; f += 4) send(Running(f));
    // Moving: every bone has been sent; the fast ones are near.
    auto shown = *track.At(ms + 1000);
    REQUIRE(shown.bones.size() == 300);
    // Still: within the refresh time every bone matches the sender exactly.
    const auto still = Running(120);
    const std::uint64_t sends = 2 * CoopPose::kBoneRefreshMs * CoopPose::kSendHz / 1000 + 1;
    for (std::uint64_t k = 0; k < sends; ++k) send(still);
    shown = *track.At(ms + 1000);
    const auto want = Unpacked(still);
    REQUIRE(shown.bones.size() == want.bones.size());
    for (std::size_t i = 0; i < want.bones.size(); ++i) {
        INFO("bone " << i);
        CHECK(shown.bones[i].bone == want.bones[i].bone);
        CHECK(*shown.bones[i].rotation == *want.bones[i].rotation);
    }
    // And then, still: only the refreshes go, within the budget.
    CHECK(Bytes(picker.Pick(0x1234, still, ms)) <= CoopPose::kFloorSendBytes);
}

TEST_CASE("pose: Fill puts the newest pose's bones under a partial one, in bone order") {
    CoopPose::Track track;
    CoopPose::Pose full;
    full.skeleton = 7;
    for (std::uint16_t b : {1, 3, 5}) {
        CoopPose::BonePose p;
        p.bone = b;
        p.rotation = CoopPose::Quat{0, 0, 0, 1};
        full.bones.push_back(p);
    }
    track.Push(full, 100);
    CoopPose::Pose part;
    part.skeleton = 7;
    CoopPose::BonePose p;
    p.bone = 3;
    p.rotation = CoopPose::Quat{1, 0, 0, 0};
    part.bones.push_back(p);
    p.bone = 4;
    part.bones.push_back(p);
    const auto got = track.Fill(part);
    REQUIRE(got.bones.size() == 4);
    CHECK(got.bones[0].bone == 1);
    CHECK(got.bones[1].bone == 3);
    CHECK((*got.bones[1].rotation)[0] == 1.0f);
    CHECK(got.bones[2].bone == 4);
    CHECK(got.bones[3].bone == 5);
    part.skeleton = 8;  // another skeleton: nothing of this track's
    CHECK(track.Fill(part).bones.size() == 2);
}

TEST_CASE("pose: with every limb moving fast, a still bone is still sent within the refresh bound") {
    // 80 limb bones turn thousands of packed units a send (a run); 220 others
    // change once, a little (a hand that closed), then hold still. The limbs
    // win every change slot; the refresh tier still gets the others across.
    constexpr std::uint16_t kLimbs = 80, kAll = 300;
    auto pose = [&](int send) {
        std::vector<proto16::PoseBone> bones;
        for (std::uint16_t i = 0; i < kAll; ++i) {
            proto16::PoseBone b;
            b.bone = i;
            std::int16_t v = 0;
            if (i < kLimbs) {
                v = static_cast<std::int16_t>((send * 3001 + i * 97) % 30000 - 15000);
            } else if (send >= 10) {
                v = static_cast<std::int16_t>(i % 2 == 0 ? 5 : 600);  // under kBoneStep, and over it
            }
            b.rotation = Rot16(v, 30000);
            bones.push_back(b);
        }
        return bones;
    };
    const std::uint64_t interval = 1000 / CoopPose::kSendHz;
    const std::uint64_t bound =
        CoopPose::kBoneRefreshMs + (kAll / CoopPose::kRefreshBones + 2) * interval;
    CoopPose::BonePicker picker;
    CoopPose::Track track;
    std::vector<std::uint64_t> last(kAll, 0);
    std::uint64_t worst = 0, ms = 10'000;
    for (int send = 0; send < 120; ++send, ms += interval) {  // 8 s
        const auto full = pose(send);
        const auto sent = picker.Pick(0x1234, full, ms);
        CHECK(Bytes(sent) <= CoopPose::kFloorSendBytes);
        for (const auto& b : sent) last[b.bone] = ms;
        track.Push(track.Fill(Unpacked(sent)), ms);
        if (send >= 10) {  // after everyone was sent once
            for (std::uint16_t i = 0; i < kAll; ++i) worst = std::max(worst, ms - last[i]);
        }
        if (send == 10 + static_cast<int>(bound / interval) + 1) {
            // The hand's change has reached the receiver, small or not.
            const auto shown = *track.At(ms + 1000);
            const auto want = Unpacked(full);
            REQUIRE(shown.bones.size() == kAll);
            for (std::uint16_t i = kLimbs; i < kAll; ++i) {
                INFO("bone " << i);
                CHECK(*shown.bones[i].rotation == *want.bones[i].rotation);
            }
        }
    }
    MESSAGE("longest a bone went unsent: " << worst << " ms (bound " << bound << ")");
    CHECK(worst <= bound);
}

// jitter-3: poses with their sample time are shown at the place's own time.
TEST_CASE("pose: a timed track is shown at now - kShowDelayMs, whenever the poses arrive") {
    CoopPose::Track t;
    // Made 66 ms apart (15 Hz); they arrive unevenly (the network's jitter).
    const std::uint64_t arrive[] = {1010, 1090, 1140, 1230};
    for (int i = 0; i < 4; ++i) {
        t.Push(OneBone({0, 0, 0, 1}, static_cast<float>(i)), arrive[i], 1000 + 66 * static_cast<std::uint64_t>(i));
    }
    CHECK(t.Timed());
    // At 1199 it shows 1099: 1.5 of the way (0 at 1000, 1 at 1066, 2 at 1132).
    const auto mid = t.At(1199);
    REQUIRE(mid);
    CHECK(Near(mid->bones[0].translation->at(0), 1.5f));
    CHECK(Near(t.At(1000)->bones[0].translation->at(0), 0.0f));    // before them all: the first
    CHECK(Near(t.At(5000)->bones[0].translation->at(0), 3.0f));    // past the newest: held
    // Even frames show even steps although the arrivals were not.
    float last = t.At(1150)->bones[0].translation->at(0);
    for (std::uint64_t now = 1166; now <= 1298; now += 16) {
        const float x = t.At(now)->bones[0].translation->at(0);
        CHECK(Near(x - last, 16.0f / 66.0f, 1e-3f));
        last = x;
    }
}

// interactions-smooth P6 (design N5): 30 poses a second (33 ms apart), arriving 5-25 ms after they were made (a LAN
// with jitter), shown 60 ms late (the new floor): the next pose is always in hand, so every 16 ms frame steps evenly.
TEST_CASE("pose: 30 poses a second on a LAN stay even at the 60 ms show delay floor") {
    CoopPose::Track t;
    int pushed = 0;
    const auto made = [](int i) { return 1000 + 33 * static_cast<std::uint64_t>(i); };
    const auto arrives = [&](int i) { return made(i) + 5 + 10 * static_cast<std::uint64_t>(i % 3); };
    std::optional<float> last;
    int frames = 0;
    for (std::uint64_t now = 1100; now <= 1600; now += 16) {
        while (arrives(pushed) <= now) {
            t.Push(OneBone({0, 0, 0, 1}, static_cast<float>(pushed)), arrives(pushed), made(pushed));
            ++pushed;
        }
        const auto pose = t.At(now, 60);
        REQUIRE(pose);
        const float x = pose->bones[0].translation->at(0);
        CHECK(Near(x, static_cast<float>(now - 60 - 1000) / 33.0f, 1e-3f));  // never held at the newest pose
        if (last) {
            CHECK(Near(x - *last, 16.0f / 33.0f, 1e-3f));
        }
        last = x;
        ++frames;
    }
    CHECK(frames > 30);
}

TEST_CASE("pose: a late timed pose is left out, an untimed one goes back to arrival order") {
    CoopPose::Track t;
    t.Push(OneBone({0, 0, 0, 1}, 0.0f), 1000, 900);
    t.Push(OneBone({0, 0, 0, 1}, 2.0f), 1050, 966);
    t.Push(OneBone({0, 0, 0, 1}, 9.0f), 1060, 950);  // made before the newest: out of order
    CHECK(Near(t.At(1033)->bones[0].translation->at(0), 1.0f));  // shows 933: halfway 900..966
    t.Push(OneBone({0, 0, 0, 1}, 4.0f), 1200);  // no time (no clock yet): by arrival, as before
    CHECK_FALSE(t.Timed());
    CHECK(Near(t.At(5000)->bones[0].translation->at(0), 4.0f));
}

TEST_CASE("pose: the evenness number reads an even turn as 0 and an uneven one higher") {
    for (const bool even : {true, false}) {
        CoopPose::Evenness e;
        std::optional<float> u;
        int moving = 0;
        for (int i = 0; i <= 400 && !u; ++i) {
            // Even: 0.05 rad a frame. Uneven: 0.03 and 0.07 in turn.
            const float a = 0.05f * static_cast<float>(i) - (even || i % 2 == 0 ? 0.0f : 0.02f);
            u = e.Step(OneBone({0, 0, std::sin(a / 2), std::cos(a / 2)}, 0.0f), 1000 + 16 * static_cast<std::uint64_t>(i), &moving);
        }
        REQUIRE(u);
        CHECK(moving > 100);
        if (even) {
            CHECK(*u < 0.01f);
        } else {
            CHECK(*u > 0.5f);
        }
    }
}

// idle-twitch (owner: "other puppets still twitch a little while standing still").
namespace {

float SwingAt(std::uint64_t ms) { return std::sin(2.0f * 3.14159265f * static_cast<float>(ms % 1000) / 1000.0f); }

// Standing, breathing: 300 bones each turning +-1.5 degrees about x at 0.3 Hz (their own phase);
// bone 0 swings fast (a real move: +-1 rad at 1 Hz, up to 6 rad a second) when `swing`.
std::vector<proto16::PoseBone> Breathing(std::uint64_t ms, bool swing = false) {
    std::vector<proto16::PoseBone> bones;
    for (std::uint16_t i = 0; i < 300; ++i) {
        const float t = static_cast<float>(ms) / 1000.0f;
        float angle = 0.026f * std::sin(2.0f * 3.14159265f * 0.3f * t + 0.1f * static_cast<float>(i));
        if (i == 0 && swing) angle = SwingAt(ms);
        proto16::PoseBone b;
        b.bone = i;
        b.rotation = CoopPose::PackRot32({std::sin(angle / 2.0f), 0.0f, 0.0f, std::cos(angle / 2.0f)});
        bones.push_back(b);
    }
    return bones;
}

float AngleOf(const Quat& q) { return 2.0f * std::atan2(q[0], q[3]); }

struct Played {
    float worst_step = 0.0f;  // the most any bone turned in one frame, radians
    float swing_lag = 0.0f;   // the most bone 0's shown angle is off its angle at the shown time
};

// Sends at kSendHz through the picker, timed (made = sent), shown every 16 ms frame.
Played Play(bool eased, bool swing) {
    CoopPose::BonePicker picker;
    CoopPose::Track track;
    std::uint64_t next_send = 5000;
    std::optional<CoopPose::Pose> last;
    Played out;
    for (std::uint64_t now = 5000; now < 9000; now += 16) {
        while (next_send <= now) {
            const auto sent = Unpacked(picker.Pick(0x1234, Breathing(next_send, swing), next_send));
            if (eased) {
                track.Add(sent, next_send, next_send);
            } else {
                track.Push(track.Fill(sent), next_send, next_send);
            }
            next_send += 1000 / CoopPose::kSendHz;
        }
        const auto shown = track.At(now);
        if (!shown) continue;
        if (now > 7000 && last && last->bones.size() == shown->bones.size()) {
            for (std::size_t i = swing ? 1 : 0; i < shown->bones.size(); ++i) {
                const float step = std::fabs(AngleOf(*shown->bones[i].rotation) - AngleOf(*last->bones[i].rotation));
                out.worst_step = std::max(out.worst_step, step);
            }
        }
        last = shown;
        if (swing && now > 7000 && !shown->bones.empty()) {
            out.swing_lag = std::max(out.swing_lag, std::fabs(SwingAt(now - CoopPose::kShowDelayMs) -
                                                              AngleOf(*shown->bones[0].rotation)));
        }
    }
    return out;
}

}  // namespace

TEST_CASE("pose: a still player's breathing bones are eased over their own send gap, not stepped") {
    // The true motion: at most 2 pi 0.3 Hz x 0.026 rad a second, ~0.8 mrad a 16 ms frame.
    const float true_step = 2.0f * 3.14159265f * 0.3f * 0.026f * 0.016f;
    const Played before = Play(false, false);
    const Played after = Play(true, false);
    MESSAGE("worst bone step a frame: held and stepped " << before.worst_step << " rad, eased "
                                                          << after.worst_step << " rad (true " << true_step << ")");
    CHECK(before.worst_step > 3.0f * true_step);  // the stepping the owner saw
    // now about the real motion. pose-rot32: the packed rotation moves in steps of 2 x kRot32Step rad (0.0028);
    // breathing at its fastest moves 1.16 of them a send, so some 66 ms sends carry two and the eased bone moves
    // 2 x 0.0028 / 4 frames = 0.0014 rad in a frame (measured 0.00134, 1.71 x true; 16-bit parts: under 1.6 x).
    CHECK(after.worst_step < 1.8f * true_step);
}

TEST_CASE("pose: a fast bone (a real move) is shown as before, with no lag added") {
    const Played before = Play(false, true);
    const Played after = Play(true, true);
    CHECK(before.swing_lag < 0.1f);
    CHECK(after.swing_lag <= before.swing_lag + 1e-4f);
}

TEST_CASE("pose: Add without times or on a new skeleton eases nothing") {
    CoopPose::Track track;
    CHECK(track.Add(Unpacked(Breathing(5000)), 5000, 0) == 0);
    CHECK(track.Add(Unpacked(Breathing(5500)), 5500, 0) == 0);
    REQUIRE(track.At(5500));
    CHECK(!track.Timed());
    CoopPose::Track timed;
    CHECK(timed.Add(Unpacked(Breathing(5000)), 5000, 5000) == 0);  // a first: as sent
    REQUIRE(timed.At(5100));
}

TEST_CASE("pose: a stopped stream or another skeleton leaves the puppet to its AS commands (puppet-anim)") {
    FakeGuest g;
    const std::uint64_t puppet = 0x700000000, other = 0x710000000;
    const std::uint64_t theirs = MakeActor(g, puppet, "Player_Child");
    MakeActor(g, other, "Player_Adult");
    CoopPose::SetLog({}, false);
    auto pose_of = [](std::uint8_t n, std::string_view model, std::int16_t x) {
        coop::protocol::PlayerPose m;
        m.player_number = n;
        m.skeleton = CoopPose::SkeletonId(kBones, model);
        m.bones.push_back(coop::protocol::PoseBone{
            2, 0, std::nullopt, std::array<std::int16_t, 3>{x, 0, 0}, std::nullopt});
        return m;
    };
    const std::uint64_t t0 = 3'000'000;
    const std::uint64_t bone2x = theirs + 2 * paddr::kLocalStride + 0x50;

    // Player 5's poses arrive and are written on its puppet: the copy drives it.
    CoopPose::Receive(pose_of(5, "Player_Child", 2048), t0);
    CoopPose::OnCalcFrame(g, kMain, {{5, puppet}}, t0 + 16);
    CHECK(Near(g.Get<float>(bone2x), 0.25f));
    CHECK(CoopPose::Drives(5, t0 + 16));
    CHECK(CoopPose::Writes(5, t0 + 16));

    // The stream stops. Within kFreshMs the last pose still shows; after it the
    // puppet is not written on any more (no pose held for ever) and the director
    // plays its AS commands again.
    g.Put(bone2x, 0.5f);  // what the puppet's own animation would leave there
    CoopPose::OnCalcFrame(g, kMain, {{5, puppet}}, t0 + CoopPose::kFreshMs + 100);
    CHECK(g.Get<float>(bone2x) == 0.5f);
    CHECK_FALSE(CoopPose::Drives(5, t0 + CoopPose::kFreshMs + 100));
    CHECK_FALSE(CoopPose::Writes(5, t0 + CoopPose::kFreshMs + 100));

    // Player 6's poses arrive, but of a skeleton its puppet does not have: they
    // count as arriving (Drives) but none is written (Writes), so the director does
    // not leave the puppet frozen waiting for the copy.
    const std::uint64_t t1 = t0 + 10'000;
    CoopPose::Receive(pose_of(6, "Player_Child", 2048), t1);
    CoopPose::OnCalcFrame(g, kMain, {{6, other}}, t1 + 16);
    CHECK(CoopPose::Drives(6, t1 + 16));
    CHECK_FALSE(CoopPose::Writes(6, t1 + 16));
}

// puppet-smooth (owner 2026-11-16: "Animations seem a bit jittery and choppy").
TEST_CASE("pose: the stream is sized by who watches it, 16 players keep the floor") {
    struct Want {
        std::size_t watchers;
        int hz;
        std::size_t bytes;
    };
    for (const Want w : {Want{0, 30, 3960}, Want{1, 30, 3960}, Want{2, 15, 2640}, Want{3, 15, 1320},
                         Want{4, CoopPose::kSendHz, CoopPose::kFloorSendBytes},
                         Want{15, CoopPose::kSendHz, CoopPose::kFloorSendBytes}}) {
        INFO("watchers " << w.watchers);
        const CoopPose::StreamPlan p = CoopPose::PlanFor(w.watchers);
        CHECK(p.hz == w.hz);
        CHECK(p.bytes == w.bytes);
        // Each stream within its relay share (kPoseRelayBytes over all streams); the floor above it.
        // A send every IntervalMs() (66 ms at 15 Hz: 15.15 a second).
        CHECK(p.bytes * 1000 <= CoopPose::BudgetFor(w.watchers) * p.IntervalMs());
        if (w.watchers <= 3) CHECK(CoopPose::BudgetFor(w.watchers) == CoopPose::ShareFor(w.watchers));
    }
    // Two players: every bone a walk moves fits 30 times a second, with the whole bones.
    CHECK(CoopPose::PlanFor(1).bytes >= CoopPose::kPoseHeaderBytes + CoopPose::kFullBodyBones * CoopPose::kBoneBytes +
                                            CoopPose::kStillBones * CoopPose::kWholeBoneBytes);
}

namespace {

// A walk: bones 0-119 swing at 1.5 Hz, 0.05 to 0.5 rad (a slow shoulder to a fast leg), each at
// its own phase; bones 120-299 still (face, fingers at rest).
float WalkAngle(std::uint16_t i, std::uint64_t ms) {
    if (i >= 120) return 0.0f;
    const float amp = 0.05f + 0.05f * static_cast<float>(i % 10);
    const float t = static_cast<float>(ms) / 1000.0f;
    return amp * std::sin(2.0f * 3.14159265f * 1.5f * t + 0.37f * static_cast<float>(i));
}

std::vector<proto16::PoseBone> Walking(std::uint64_t ms) {
    std::vector<proto16::PoseBone> bones;
    for (std::uint16_t i = 0; i < 300; ++i) {
        const float a = WalkAngle(i, ms);
        proto16::PoseBone b;
        b.bone = i;
        b.rotation = CoopPose::PackRot32({std::sin(a / 2.0f), 0.0f, 0.0f, std::cos(a / 2.0f)});
        bones.push_back(b);
    }
    return bones;
}

struct Watched {
    float uneven = 0.0f;
    float raw = 0.0f;
    float jumps_per_s = 0.0f;
    float worst_off = 0.0f;   // the most a swinging bone is off its true angle at the shown time
    float worst_rate = 0.0f;  // the fastest any bone turned in one frame, rad/s (a jerk)
};

// The other player walks, sent by the picker at `plan`, timed, through Track::Add; shown on uneven
// frames (15 and 23 ms in turn: ~52 a second, as two games on one PC ran).
Watched Watch(CoopPose::StreamPlan plan) {
    CoopPose::BonePicker picker;
    CoopPose::Track track;
    CoopPose::Evenness even;
    Watched out;
    std::optional<CoopPose::Pose> last;
    std::uint64_t last_ms = 0;
    std::uint64_t next_send = 5000;
    std::uint64_t now = 5000;
    for (int frame = 0; now < 11'000; ++frame) {
        now += frame % 2 ? 23 : 15;
        while (next_send <= now) {
            const auto sent =
                Unpacked(picker.Pick(0x1234, Walking(next_send), next_send, plan.bytes - CoopPose::kPoseHeaderBytes));
            track.Add(sent, next_send, next_send);
            next_send += static_cast<std::uint64_t>(1000 / plan.hz);
        }
        const auto shown = track.At(now);
        if (!shown) continue;
        if (even.Step(*shown, now)) {
            out.uneven = even.Last().uneven;
            out.raw = even.Last().raw;
            out.jumps_per_s = even.Last().jumps_per_s;
        }
        if (now > 7000 && shown->bones.size() == 300 && last && last->bones.size() == 300) {
            const float dt = static_cast<float>(now - last_ms) / 1000.0f;
            for (std::uint16_t i = 0; i < 120; ++i) {
                const float step = std::fabs(AngleOf(*shown->bones[i].rotation) - AngleOf(*last->bones[i].rotation));
                out.worst_rate = std::max(out.worst_rate, step / dt);
                const float off = std::fabs(AngleOf(*shown->bones[i].rotation) -
                                            WalkAngle(i, now - CoopPose::kShowDelayMs));
                out.worst_off = std::max(out.worst_off, off);
            }
        }
        last = shown;
        last_ms = now;
    }
    return out;
}

}  // namespace

TEST_CASE("pose: a walking Link plays smooth for 2 players (no held-then-jumped bones)") {
    // The old stream: 48 bones (rotation only here, 12 bytes each) a pose.
    const CoopPose::StreamPlan old_plan{CoopPose::kSendHz, CoopPose::kPoseHeaderBytes + CoopPose::kMaxSendBones * 12};
    const Watched before = Watch(old_plan);
    const Watched after = Watch(CoopPose::PlanFor(1));
    MESSAGE("before (15/s x 48): uneven " << before.uneven << ", raw " << before.raw << ", jumps "
                                                << before.jumps_per_s << "/s, worst off " << before.worst_off);
    MESSAGE("after (2 players): uneven " << after.uneven << ", raw " << after.raw << ", jumps "
                                         << after.jumps_per_s << "/s, worst off " << after.worst_off);
    CHECK(before.jumps_per_s > 50.0f);                      // the stair-steps the owner saw
    CHECK(after.jumps_per_s < 0.05f * before.jumps_per_s);  // about none
    CHECK(after.worst_off < 0.5f * before.worst_off);
    CHECK(after.worst_off < 0.05f);  // within ~3 degrees of the true walk, shown 100 ms behind
}

TEST_CASE("pose: evenness is taken by frame time: an even move on uneven frames reads even") {
    CoopPose::Evenness e;
    std::optional<float> u;
    std::uint64_t now = 1000;
    float a = 0.0f;
    for (int i = 0; i <= 600 && !u; ++i) {
        const std::uint64_t dt = i % 2 ? 23 : 15;
        now += dt;
        a += 3.0f * static_cast<float>(dt) / 1000.0f;  // 3 rad a second, steady
        u = e.Step(OneBone({std::sin(a / 2), 0, 0, std::cos(a / 2)}, 0.0f), now);
    }
    REQUIRE(u);
    CHECK(e.Last().uneven < 0.05f);
    CHECK(e.Last().raw > 0.3f);  // the old per-frame number read the frame rate
    CHECK(e.Last().jumps_per_s == 0.0f);
}

// puppet-smooth-a-2: the jumps count is a stair-step (moved, held, moved), not a puppet's start.
TEST_CASE("pose: jumps count a bone held between moves, not its first move after a start") {
    auto at = [](float a) { return OneBone({std::sin(a / 2), 0, 0, std::cos(a / 2)}, 0.0f); };
    CoopPose::Evenness e;
    std::uint64_t now = 1000;
    std::optional<float> u;
    // Held on its first pose (as a puppet coming into view is), then moving: no jump.
    float a = 0.0f;
    for (int i = 0; i < 10; ++i) e.Step(at(a), now += 16);
    for (int i = 0; i < 20; ++i) e.Step(at(a += 0.05f), now += 16);
    // Then held 6 frames and on again with a step: one jump.
    for (int i = 0; i < 6; ++i) e.Step(at(a), now += 16);
    for (int i = 0; i <= 600 && !u; ++i) u = e.Step(at(a += 0.05f), now += 16);
    REQUIRE(u);
    CHECK(e.Last().jumps_per_s * static_cast<float>(CoopPose::kEvenReportMs) / 1000.0f == doctest::Approx(1.0f).epsilon(0.02));
}

// carry-smooth-0121 (b): a puppet not written for a while (carried: its AS shows the carried pose) is no frame step:
// rc11 B 8392 'raw 6.13, jumps 33.2/s' was every bone held before the carry counted as one jump the frame after it.
TEST_CASE("pose: a gap between Steps (a carry) is no jump: the count starts again after it") {
    // 150 bones turning at 3 rad/s, each held a few frames before the gap (a pose held at the pick-up).
    auto at = [](float a) {
        CoopPose::Pose p;
        p.skeleton = 7;
        for (std::uint16_t i = 0; i < 150; ++i) {
            CoopPose::BonePose b;
            b.bone = i;
            b.rotation = Quat{std::sin(a / 2), 0, 0, std::cos(a / 2)};
            p.bones.push_back(b);
        }
        return p;
    };
    auto run = [&](std::uint64_t gap_ms) {
        CoopPose::Evenness e;
        std::uint64_t now = 1000;
        float a = 0.0f;
        std::optional<float> u;
        for (int i = 0; i < 20; ++i) e.Step(at(a += 0.05f), now += 16);
        for (int i = 0; i < 6; ++i) e.Step(at(a), now += 16);  // held (the pick-up)
        now += gap_ms;                                          // not written: carried
        a += 3.0f * static_cast<float>(gap_ms) / 1000.0f;
        for (int i = 0; i <= 600 && !u; ++i) u = e.Step(at(a += 0.05f), now += 16);
        REQUIRE(u);
        return e.Last();
    };
    const auto carried = run(2000);
    CHECK(carried.jumps_per_s == 0.0f);
    CHECK(carried.raw < 0.1f);
    // A short hold of the same bones within kEvenGapMs is still a stair-step: 150 jumps.
    const auto held = run(CoopPose::kEvenGapMs / 2);
    CHECK(held.jumps_per_s * static_cast<float>(CoopPose::kEvenReportMs) / 1000.0f > 100.0f);
}

// puppet-smooth-a-2: still bones (face, fingers) are sent together, so they age together; by age
// alone a clump of them outranked limbs turning slowly (near a turning point) every
// kBoneRefreshMs, and those limbs were held a pose or two, then jumped. A changed bone goes first.
TEST_CASE("pose: a bone that changed is sent before still bones that only aged (148 bones a pose)") {
    // 148 bones of 12 bytes a pose at 15/s: room for the 120 moving ones and a clump of aged still ones.
    const CoopPose::StreamPlan plan{15, CoopPose::kPoseHeaderBytes + 148 * 12};
    constexpr std::uint16_t kMoving = 120, kAll = 300;
    auto pose = [&](int send) {
        std::vector<proto16::PoseBone> bones;
        for (std::uint16_t i = 0; i < kAll; ++i) {
            proto16::PoseBone b;
            b.bone = i;
            // A slow limb: 60/32767 of x a send (over one step of the packing, kBoneStep; far under kBoneRefreshMs).
            const std::int16_t v = i < kMoving ? static_cast<std::int16_t>(send * 60 + i) : 0;
            b.rotation = Rot16(v, 30000);
            bones.push_back(b);
        }
        return bones;
    };
    CoopPose::BonePicker picker;
    const std::uint64_t interval = 1000 / static_cast<std::uint64_t>(plan.hz);
    std::uint64_t ms = 10'000;
    int missed = 0;
    for (int send = 0; send < 4 * plan.hz; ++send, ms += interval) {  // 4 s: several clumps aged
        const auto sent = picker.Pick(0x1234, pose(send), ms, plan.bytes - CoopPose::kPoseHeaderBytes);
        CHECK(Bytes(sent) <= plan.bytes);
        if (send < 4) continue;  // everyone sent once first (300 bones, 148 a pose)
        std::vector<bool> in(kAll, false);
        for (const auto& b : sent) in[b.bone] = true;
        for (std::uint16_t i = 0; i < kMoving; ++i) missed += in[i] ? 0 : 1;
    }
    CHECK(missed == 0);
}

// puppet-budget: the whole bones (StillPicker, issue 152) and the held pieces (issue 158) went on top
// of the moving bones' budget (230 B x 30/s x 18 = 124,200 B/s against a 120,000 share at 1 watcher).
// Everything one send carries now fits the plan: measured on the encoded messages TakeOutgoing gives,
// a walking 300-bone Link with still bones and two 64-bone pieces in hand, for 0 to 15 watchers.
TEST_CASE("pose: every pose a send carries stays in the stream's budget, 0 to 15 watchers (puppet-budget)") {
    FakeGuest g;
    const std::uint64_t player = 0x640000000, bow = 0x650000000, tool = 0x660000000;
    constexpr std::uint32_t kLink = 300, kPiece = CoopPose::kMaxPieceBones;
    const std::uint64_t mine = MakeActor(g, player, "Player_budget", kLink);
    const std::uint64_t piece_a = MakeActor(g, bow, "Weapon_budget_a", kPiece);
    const std::uint64_t piece_b = MakeActor(g, tool, "Weapon_budget_b", kPiece);
    MakePlayerChain(g, player);
    Hold(g, player, 3, bow);
    Hold(g, player, 5, tool);
    CoopPose::SetLog({}, false);
    // Bones 0-199 turn (0-59 also move), 200-299 hold still; every piece bone moves.
    auto move = [&](std::uint64_t ms) {
        const float t = static_cast<float>(ms % 100'000) / 1000.0f;
        for (std::uint32_t i = 0; i < 200; ++i) {
            const float a = 0.3f * std::sin(9.0f * t + 0.37f * static_cast<float>(i));
            const CoopPose::Rows r = CoopPose::QuatToRows({std::sin(a / 2), 0, 0, std::cos(a / 2)});
            const std::uint64_t bone = mine + i * paddr::kLocalStride;
            for (int row = 0; row < 3; ++row) {
                g.Put(bone + 0x20 + row * 16, CoopPose::Vec3{r[row * 3], r[row * 3 + 1], r[row * 3 + 2]});
            }
            if (i < 60) g.Put(bone + 0x50, CoopPose::Vec3{0.1f * a, 0.0f, 0.0f});
        }
        for (const std::uint64_t piece : {piece_a, piece_b}) {
            for (std::uint32_t i = 0; i < kPiece; ++i) {
                const float y = 0.2f * std::sin(7.0f * t + static_cast<float>(i));
                g.Put(piece + i * paddr::kLocalStride + 0x50, CoopPose::Vec3{0.0f, y, 0.0f});
            }
        }
    };
    std::uint64_t now = 50'000'000;
    for (const std::size_t watchers : {std::size_t{0}, std::size_t{1}, std::size_t{2}, std::size_t{3},
                                       std::size_t{4}, std::size_t{5}, std::size_t{8}, std::size_t{15}}) {
        INFO("watchers " << watchers);
        now += 100'000;  // the last run's watchers are long gone
        const CoopPose::StreamPlan plan = CoopPose::PlanFor(watchers);
        const std::uint64_t measure = now + 1000, end = measure + 3000;
        std::size_t sends = 0, bytes = 0, most = 0, whole_bones = 0, piece_poses = 0;
        for (int frame = 0; now < end; ++frame) {
            now += frame % 3 ? 17 : 16;
            move(now);
            for (std::size_t n = 1; n <= watchers; ++n) {
                proto16::PlayerPose m;
                m.player_number = static_cast<std::uint8_t>(n);
                m.skeleton = CoopPose::SkeletonId(kLink, "Player_Child");
                m.bones.resize(1);
                m.bones[0].rotation = CoopPose::PackRot32({0, 0, 0, 1});
                CoopPose::Receive(m, now);
            }
            CoopPose::OnCalcFrame(g, kMain, {}, now);
            const auto out = CoopPose::TakeOutgoing(now * 1000, now);
            if (out.empty() || now < measure) continue;
            std::size_t send = 0;
            for (const auto& m : out) {
                const auto wire = proto16::encode(proto16::Message{m});
                REQUIRE(wire);
                CHECK(wire->size() == CoopPose::WireBytes(m));  // the budget counts what goes out
                send += wire->size();
                if (m.skeleton != out[0].skeleton) ++piece_poses;
            }
            for (const auto& b : out[0].bones) whole_bones += b.rotation && b.translation && b.scale ? 1 : 0;
            CHECK(send <= plan.bytes);
            most = std::max(most, send);
            bytes += send;
            ++sends;
        }
        REQUIRE(sends > 0);
        // Bytes a second: n sends fill n intervals of IntervalMs().
        const std::size_t per_second = bytes * 1000 / (sends * plan.IntervalMs());
        MESSAGE("watchers " << watchers << ": " << plan.hz << "/s, " << sends << " sends, " << per_second
                            << " B/s of " << CoopPose::BudgetFor(watchers) << " (share "
                            << CoopPose::ShareFor(watchers) << "), fullest send " << most << " of " << plan.bytes);
        CHECK(sends <= 3000 / plan.IntervalMs() + 1);
        CHECK(per_second <= CoopPose::BudgetFor(watchers));
        if (watchers <= 3) CHECK(per_second <= CoopPose::ShareFor(watchers));
        CHECK(whole_bones > 0);  // both pickers in the measured sends
        CHECK(piece_poses > 0);
        CHECK(most * 10 >= plan.bytes * 9);  // the budget was the limit, not the pose
    }
}

// anim-sync-all P1 (coord reports/design-anim-sync-all.md): the rider's game sends its Epona as a pose of her own
// skeleton (every bone, her own picker); the others write it on their copy of her, which then plays no AS command.
namespace {

constexpr std::uint32_t kHorseBones = 158;
constexpr std::string_view kHorseModel = "Animal_Horse_Epona_Adult";
constexpr std::uint64_t kNoFormPicksHash = 7886744961247681917ull;  // (fix-form-puppet-mirror-0144 (c): the pre-change picks)

// A pose of every bone of the horse, bone 100 lifted by `y`.
coop::protocol::PlayerPose WholeHorse(std::uint8_t number, float y, std::uint16_t bones = kHorseBones) {
    coop::protocol::PlayerPose m;
    m.player_number = number;
    m.skeleton = CoopPose::SkeletonId(kHorseBones, kHorseModel);
    for (std::uint16_t i = 0; i < bones; ++i) {
        coop::protocol::PoseBone b;
        b.bone = i;
        b.rotation = CoopPose::PackRot32({0, 0, 0, 1});
        b.translation = CoopPose::PackUnit({0.0f, i == 100 ? y : 0.0f, 0.0f});
        b.scale = CoopPose::PackUnit({1.0f, 1.0f, 1.0f});
        m.bones.push_back(b);
    }
    return m;
}

float BoneY(FakeGuest& g, std::uint64_t local, std::uint32_t bone) {
    return g.Get<float>(local + bone * paddr::kLocalStride + 0x54);
}

float BoneZ(FakeGuest& g, std::uint64_t local, std::uint32_t bone) {
    return g.Get<float>(local + bone * paddr::kLocalStride + 0x58);
}

}  // namespace

TEST_CASE("anim-sync-all: our Epona goes as a pose of her own skeleton while she is a source, none after") {
    FakeGuest g;
    const std::uint64_t player = 0x6a0000000, horse = 0x6b0000000;
    MakeActor(g, player, "Player_Adult");
    const std::uint64_t mine = MakeActor(g, horse, kHorseModel, kHorseBones);
    MakePlayerChain(g, player);
    CoopPose::SetLog({}, false);
    const std::uint32_t id = CoopPose::SkeletonId(kHorseBones, kHorseModel);
    g.Put(mine + 100 * paddr::kLocalStride + 0x50, CoopPose::Vec3{0.0f, 0.25f, 0.0f});

    // Not a source: nothing of hers goes.
    CoopPose::OnCalcFrame(g, kMain, {}, 200'000);
    auto out = CoopPose::TakeOutgoing(5, 200'000);
    REQUIRE(!out.empty());
    for (const auto& m : out) CHECK(m.skeleton != id);

    CoopPose::SetSources(CoopPose::SourceKind::horse, {horse});
    std::set<std::uint16_t> sent;
    bool lifted = false;
    std::uint64_t now = 200'000;
    for (int frame = 0; frame < 3 * 60; ++frame) {
        now += 16;
        CoopPose::OnCalcFrame(g, kMain, {}, now);
        out = CoopPose::TakeOutgoing(now * 1000, now);
        std::size_t bytes = 0;
        for (const auto& m : out) {
            bytes += CoopPose::WireBytes(m);
            if (m.skeleton != id) continue;
            for (const auto& b : m.bones) {
                sent.insert(b.bone);
                if (b.bone == 100 && b.translation &&
                    Near(CoopPose::UnpackUnit(*b.translation)[1], 0.25f, 1e-3f)) {
                    lifted = true;
                }
            }
        }
        CHECK(bytes <= CoopPose::PlanFor(0).bytes);  // the stream's budget, Link and her together
    }
    CHECK(sent.size() == kHorseBones);  // every bone within 3 s (the refresh tier)
    CHECK(lifted);

    // Off her (no PLAYER_RIDE sent): her poses stop.
    CoopPose::SetSources(CoopPose::SourceKind::horse, {});
    now += 100;
    CoopPose::OnCalcFrame(g, kMain, {}, now);
    for (const auto& m : CoopPose::TakeOutgoing(now * 1000, now)) CHECK(m.skeleton != id);
}

TEST_CASE("anim-sync-all: their Epona's poses go on the newest copy of her only, which then plays no AS command") {
    FakeGuest g;
    const std::uint64_t old_copy = 0x6c0000000, copy = 0x6d0000000;
    const std::uint64_t old_local = MakeActor(g, old_copy, kHorseModel, kHorseBones);
    const std::uint64_t local = MakeActor(g, copy, kHorseModel, kHorseBones);
    CoopPose::SetLog({}, false);
    const std::uint32_t id = CoopPose::SkeletonId(kHorseBones, kHorseModel);
    const std::uint64_t t0 = 300'000;
    const std::vector<CoopPose::CopyTarget> targets{{2, old_copy, 1}, {2, copy, 2}};

    // No pose of hers yet (an older game): neither copy is written, both keep their AS commands.
    CoopPose::WriteCopies(g, targets, t0);
    CHECK_FALSE(CoopPose::DrivesCopyActor(copy, t0));

    CoopPose::Receive(WholeHorse(2, 0.25f), t0);
    CoopPose::WriteCopies(g, targets, t0 + 16);
    CHECK(Near(BoneY(g, local, 100), 0.25f));
    CHECK(Near(BoneY(g, old_local, 100), 0.0f));  // B2: two copies of one id, one written
    CHECK(CoopPose::DrivesCopy(2, id, t0 + 16));
    CHECK(CoopPose::DrivesCopyActor(copy, t0 + 16));
    CHECK_FALSE(CoopPose::DrivesCopyActor(old_copy, t0 + 16));
    CHECK_FALSE(CoopPose::DrivesCopy(3, id, t0 + 16));  // another player's horse: no pose of it came

    // Her poses stop (a lost stream): within kFreshMs the copy holds her pose, then its AS commands again.
    CoopPose::WriteCopies(g, targets, t0 + CoopPose::kFreshMs - 10);
    CHECK(CoopPose::DrivesCopyActor(copy, t0 + CoopPose::kFreshMs - 10));
    g.Put(local + 100 * paddr::kLocalStride + 0x54, 0.5f);  // its AS moved it
    CoopPose::WriteCopies(g, targets, t0 + CoopPose::kFreshMs + 20);
    CHECK_FALSE(CoopPose::DrivesCopyActor(copy, t0 + CoopPose::kFreshMs + 20));
    CHECK(Near(BoneY(g, local, 100), 0.5f));  // not written any more

    // The copy gone from the targets: never driven, even with fresh poses.
    CoopPose::Receive(WholeHorse(2, 0.25f), t0 + 2000);
    CoopPose::WriteCopies(g, {}, t0 + 2016);
    CHECK_FALSE(CoopPose::DrivesCopyActor(copy, t0 + 2016));
}

TEST_CASE("anim-sync-all: a copy waits for every bone of its track (B3) or kCopyWholeMs, never a mixed body") {
    FakeGuest g;
    const std::uint64_t copy = 0x6e0000000;
    const std::uint64_t local = MakeActor(g, copy, kHorseModel, kHorseBones);
    CoopPose::SetLog({}, false);
    const std::uint32_t id = CoopPose::SkeletonId(kHorseBones, kHorseModel);
    const std::vector<CoopPose::CopyTarget> targets{{3, copy, 1}};
    std::uint64_t now = 400'000;
    const std::uint64_t first = now + 16;
    // Only bones 0-120 come (a budgeted first pose): the copy keeps its AS, nothing written.
    for (; now < first + CoopPose::kCopyWholeMs - 100; now += 66) {
        CoopPose::Receive(WholeHorse(3, 0.25f, 121), now);
        CoopPose::WriteCopies(g, targets, now + 16);
        CHECK_FALSE(CoopPose::DrivesCopy(3, id, now + 16));
    }
    CHECK(Near(BoneY(g, local, 100), 0.0f));
    // kCopyWholeMs after the copy first waited: the pose copy drives it all the same.
    for (; now < first + CoopPose::kCopyWholeMs + 200; now += 66) {
        CoopPose::Receive(WholeHorse(3, 0.25f, 121), now);
        CoopPose::WriteCopies(g, targets, now + 16);
    }
    CHECK(CoopPose::DrivesCopy(3, id, now));
    CHECK(Near(BoneY(g, local, 100), 0.25f));

    // A whole track drives at once.
    const std::uint64_t other = 0x6f0000000;
    MakeActor(g, other, kHorseModel, kHorseBones);
    CoopPose::Receive(WholeHorse(4, 0.25f), now);
    CoopPose::WriteCopies(g, {{4, other, 1}}, now + 16);
    CHECK(CoopPose::DrivesCopy(4, id, now + 16));
}

TEST_CASE("anim-sync-all: a copy whose id has no track is logged unmatched with the sender's id, and counted (N5)") {
    FakeGuest g;
    const std::uint64_t player = 0x710000000, horse = 0x720000000, copy = 0x730000000;
    MakeActor(g, player, "Player_Adult");
    MakeActor(g, horse, kHorseModel, kHorseBones);
    MakePlayerChain(g, player);
    // The copy's skeleton has one bone fewer than the real Epona (another FMDL): another id.
    const std::uint64_t copy_local = MakeActor(g, copy, kHorseModel, kHorseBones - 1);
    std::vector<std::string> lines;
    CoopPose::SetLog([&](const std::string& l) { lines.push_back(l); }, true);
    const auto has = [&](std::string_view a, std::string_view b = {}) {
        return std::count_if(lines.begin(), lines.end(), [&](const std::string& l) {
            return l.find(a) != std::string::npos && l.find(b) != std::string::npos;
        });
    };
    const std::uint32_t id = CoopPose::SkeletonId(kHorseBones, kHorseModel);
    const std::uint32_t copy_id = CoopPose::SkeletonId(kHorseBones - 1, kHorseModel);
    REQUIRE(id != copy_id);
    char hex[24], copy_hex[24];
    std::snprintf(hex, sizeof(hex), "0x%x", id);
    std::snprintf(copy_hex, sizeof(copy_hex), "0x%x", copy_id);

    // Sender: the source's model + id, once.
    CoopPose::SetSources(CoopPose::SourceKind::horse, {horse});
    std::uint64_t now = 7'000'000;
    for (int frame = 0; frame < 3; ++frame, now += 16) CoopPose::OnCalcFrame(g, kMain, {}, now);
    CHECK(has("source horse", std::string(kHorseModel) + " id " + hex) == 1);
    CoopPose::SetSources(CoopPose::SourceKind::horse, {});

    // Receiver: P2's real Epona comes; the copy's id has no track: nothing written, logged once, counted.
    const std::vector<CoopPose::CopyTarget> targets{{2, copy, 1}};
    for (int frame = 0; frame < 3; ++frame, now += 16) {
        CoopPose::Receive(WholeHorse(2, 0.25f), now);
        CoopPose::WriteCopies(g, targets, now);
    }
    CHECK_FALSE(CoopPose::DrivesCopyActor(copy, now));
    CHECK(Near(BoneY(g, copy_local, 100), 0.0f));
    CHECK(has(std::string("copy of P2: actor 0x730000000 model ") + std::string(kHorseModel) + " id " + copy_hex,
              std::string("unmatched, no fresh track of it from P2; its fresh bodies: ") + hex + " (158 bones)") == 1);
    now += 1000;
    CoopPose::OnCalcFrame(g, kMain, {}, now);  // the once-a-second debug line, after 3 unmatched frames
    CHECK(has("no track 3") == 1);

    // A copy of the real id: matched, logged once more, counted no more.
    const std::uint64_t real = 0x740000000;
    MakeActor(g, real, kHorseModel, kHorseBones);
    for (int frame = 0; frame < 3; ++frame, now += 16) {
        CoopPose::Receive(WholeHorse(2, 0.25f), now);
        CoopPose::WriteCopies(g, {{2, real, 2}}, now);
    }
    CHECK(has("copy of P2: actor 0x740000000", std::string("id ") + hex + " (158 bones): matched") == 1);
    now += 1000;
    CoopPose::OnCalcFrame(g, kMain, {}, now);
    CHECK(has("no track 0") >= 1);
    CoopPose::SetLog({}, false);
}

TEST_CASE("anim-sync-all: Link riding and his Epona stay in the stream's budget, his body keeps at least half") {
    FakeGuest g;
    const std::uint64_t player = 0x690000000, horse = 0x680000000;
    constexpr std::uint32_t kLink = 300;
    const std::uint64_t link = MakeActor(g, player, "Player_Adult", kLink);
    const std::uint64_t mine = MakeActor(g, horse, kHorseModel, kHorseBones);
    MakePlayerChain(g, player);
    CoopPose::SetLog({}, false);
    CoopPose::SetSources(CoopPose::SourceKind::horse, {horse});
    const std::uint32_t id = CoopPose::SkeletonId(kHorseBones, kHorseModel);
    auto move = [&](std::uint64_t ms) {  // every bone of both turns (a gallop)
        const float t = static_cast<float>(ms % 100'000) / 1000.0f;
        for (const auto& [local, count] : {std::pair{link, kLink}, std::pair{mine, kHorseBones}}) {
            for (std::uint32_t i = 0; i < count; ++i) {
                const float a = 0.3f * std::sin(9.0f * t + 0.37f * static_cast<float>(i));
                const CoopPose::Rows r = CoopPose::QuatToRows({std::sin(a / 2), 0, 0, std::cos(a / 2)});
                for (int row = 0; row < 3; ++row) {
                    g.Put(local + i * paddr::kLocalStride + 0x20 + row * 16,
                          CoopPose::Vec3{r[row * 3], r[row * 3 + 1], r[row * 3 + 2]});
                }
            }
        }
    };
    std::uint64_t now = 60'000'000;
    for (const std::size_t watchers : {std::size_t{1}, std::size_t{3}, std::size_t{15}}) {
        INFO("watchers " << watchers);
        now += 100'000;
        const CoopPose::StreamPlan plan = CoopPose::PlanFor(watchers);
        std::size_t horse_sends = 0;
        for (int frame = 0; frame < 4 * 60; ++frame) {
            now += 16;
            move(now);
            for (std::size_t n = 1; n <= watchers; ++n) {
                coop::protocol::PlayerPose m;
                m.player_number = static_cast<std::uint8_t>(n);
                m.skeleton = CoopPose::SkeletonId(kLink, "Player_Child");
                m.bones.resize(1);
                m.bones[0].rotation = CoopPose::PackRot32({0, 0, 0, 1});
                CoopPose::Receive(m, now);
            }
            CoopPose::OnCalcFrame(g, kMain, {}, now);
            const auto out = CoopPose::TakeOutgoing(now * 1000, now);
            if (out.empty() || frame < 60) continue;
            std::size_t bytes = 0;
            for (const auto& m : out) {
                bytes += CoopPose::WireBytes(m);
                if (m.skeleton == id) ++horse_sends;
            }
            CHECK(bytes <= plan.bytes);
            // B4: her bytes come out of the pieces' half, never what Link's body keeps.
            CHECK(CoopPose::WireBytes(out[0]) >= (plan.bytes - CoopPose::kPoseHeaderBytes) / 2 - CoopPose::kWholeBoneBytes);
        }
        CHECK(horse_sends > 0);
    }
}

// fix-form-puppet-mirror-0144 (a, b, d): our live form's body (a 237-bone Iron Knuckle, every bone moving) picks first
// in its own 3/4 share: with 1 watcher it goes whole beside a moving Link; for 0 to 15 watchers every send stays in
// the plan; the sender's proof line counts its bones.
TEST_CASE("form-puppet-mirror: a form's body picks first in 3/4 of a send, every send in the plan, its proof line") {
    FakeGuest g;
    const std::uint64_t player = 0x690000000, knuckle = 0x6c0000000;
    constexpr std::uint32_t kLink = 300, kForm = 237;
    constexpr std::string_view kFormModel = "Enemy_IronKnuckle_test";
    const std::uint64_t link = MakeActor(g, player, "Player_Adult", kLink);
    const std::uint64_t mine = MakeActor(g, knuckle, kFormModel, kForm);
    MakePlayerChain(g, player);
    std::vector<std::string> lines;
    CoopPose::SetLog([&](const std::string& l) { lines.push_back(l); }, false);
    CoopPose::SetSources(CoopPose::SourceKind::form, {knuckle});
    const std::uint32_t id = CoopPose::SkeletonId(kForm, kFormModel);
    auto move = [&](std::uint64_t ms) {  // every bone of both turns (a swing)
        const float t = static_cast<float>(ms % 100'000) / 1000.0f;
        for (const auto& [local, count] : {std::pair{link, kLink}, std::pair{mine, kForm}}) {
            for (std::uint32_t i = 0; i < count; ++i) {
                const float a = 0.3f * std::sin(9.0f * t + 0.37f * static_cast<float>(i));
                const CoopPose::Rows r = CoopPose::QuatToRows({std::sin(a / 2), 0, 0, std::cos(a / 2)});
                for (int row = 0; row < 3; ++row) {
                    g.Put(local + i * paddr::kLocalStride + 0x20 + row * 16,
                          CoopPose::Vec3{r[row * 3], r[row * 3 + 1], r[row * 3 + 2]});
                }
            }
        }
    };
    std::uint64_t now = 70'000'000;
    for (std::size_t watchers = 0; watchers <= 15; ++watchers) {
        INFO("watchers " << watchers);
        now += 100'000;
        lines.clear();
        const CoopPose::StreamPlan plan = CoopPose::PlanFor(watchers);
        std::size_t form_sends = 0, form_bones_least = SIZE_MAX, link_least = SIZE_MAX;
        for (int frame = 0; frame < 12 * 60; ++frame) {
            now += 16;
            move(now);
            for (std::size_t n = 1; n <= watchers; ++n) {
                coop::protocol::PlayerPose m;
                m.player_number = static_cast<std::uint8_t>(n);
                m.skeleton = CoopPose::SkeletonId(kLink, "Player_Child");
                m.bones.resize(1);
                m.bones[0].rotation = CoopPose::PackRot32({0, 0, 0, 1});
                CoopPose::Receive(m, now);
            }
            CoopPose::OnCalcFrame(g, kMain, {}, now);
            const auto out = CoopPose::TakeOutgoing(now * 1000, now);
            if (out.empty() || frame < 60) continue;
            std::size_t bytes = 0;
            for (const auto& m : out) {
                bytes += CoopPose::WireBytes(m);
                if (m.skeleton == id) {
                    ++form_sends;
                    form_bones_least = std::min(form_bones_least, m.bones.size());
                }
            }
            CHECK(bytes <= plan.bytes);  // (b)
            CHECK(out[0].skeleton != id);  // Link's body first, as before
            link_least = std::min(link_least, CoopPose::WireBytes(out[0]));
        }
        CHECK(form_sends > 0);
        CHECK(link_least > CoopPose::kPoseHeaderBytes);  // his hidden body still goes (a game that shows Link)
        if (watchers == 1) {
            CHECK(form_bones_least >= 200);  // (a): whole, not the pieces' half (~1968 B, capped before)
        }
        // (d): one line in the window (12 s), deciding fields first.
        const auto said = std::count_if(lines.begin(), lines.end(), [](const std::string& l) {
            return l.rfind("pose: form body ", 0) == 0;
        });
        CHECK(said == 1);
        for (const std::string& l : lines) {
            if (l.rfind("pose: form body ", 0) != 0) continue;
            INFO(l);
            CHECK(l.size() < 300);
            CHECK(l.find(std::string(kFormModel) + ": 237 bones, changed ") != std::string::npos);
            CHECK(l.find(" a send (max), cap ") != std::string::npos);
            if (watchers == 1) CHECK(l.find("left out 0 a send") != std::string::npos);
            if (watchers >= 4) CHECK(l.find("left out 0 a send") == std::string::npos);  // the 864 B floor: capped
        }
    }
    CoopPose::SetSources(CoopPose::SourceKind::form, {});
}

// fix-form-puppet-mirror-0144: a lean picker (our form's body) leaves out a picked bone's translation and scale while
// each equals the value last sent (the receiver's Track::Fill keeps them), and sends it whole again past its refresh.
TEST_CASE("form-puppet-mirror: a lean pick leaves out unchanged parts, whole again after the refresh") {
    CoopPose::BonePicker picker{CoopPose::kBoneRefreshMs};
    picker.SetLean(true);
    auto bone = [](std::uint16_t i, float a, float y) {
        coop::protocol::PoseBone b;
        b.bone = i;
        b.rotation = CoopPose::PackRot32({std::sin(a / 2), 0, 0, std::cos(a / 2)});
        b.translation = CoopPose::PackUnit({0.0f, y, 0.0f});
        b.scale = CoopPose::PackUnit({1.0f, 1.0f, 1.0f});
        return b;
    };
    auto first = picker.Pick(7, {bone(0, 0.0f, 0.1f), bone(1, 0.0f, 0.2f)}, 1000);
    REQUIRE(first.size() == 2);
    CHECK(first[0].translation.has_value());  // never sent: whole
    CHECK(first[0].scale.has_value());
    auto next = picker.Pick(7, {bone(0, 0.3f, 0.1f), bone(1, 0.3f, 0.25f)}, 1033);
    REQUIRE(next.size() == 2);
    CHECK(next[0].rotation.has_value());
    CHECK_FALSE(next[0].translation.has_value());  // unchanged: left out
    CHECK_FALSE(next[0].scale.has_value());
    CHECK(next[1].translation.has_value());  // changed: goes
    CHECK_FALSE(next[1].scale.has_value());
    CHECK(picker.LastChanged() == 2);
    CHECK(picker.LastLeftOut() == 0);
    auto later = picker.Pick(7, {bone(0, 0.6f, 0.1f), bone(1, 0.6f, 0.25f)}, 1000 + CoopPose::kBoneRefreshMs);
    REQUIRE(later.size() == 2);
    CHECK(later[0].translation.has_value());  // its last whole send is kBoneRefreshMs old: whole again
    CHECK(later[0].scale.has_value());
    // A plain picker (Link, Epona, the pieces) sends every part it is given, as before.
    CoopPose::BonePicker plain{CoopPose::kBoneRefreshMs};
    plain.Pick(7, {bone(0, 0.0f, 0.1f)}, 1000);
    const auto again = plain.Pick(7, {bone(0, 0.3f, 0.1f)}, 1033);
    REQUIRE(again.size() == 1);
    CHECK(again[0].translation.has_value());
}

// fix-form-puppet-mirror-0144 (c): with no form source the send's picks are byte-identical to before the form's
// own share (Link and his Epona, :1458's ride): a hash of every message's skeleton, bones and packed values over
// 4 s, for 1 and 3 watchers, taken on the code before the change.
TEST_CASE("form-puppet-mirror: no form source, the same bones picked as before (Epona ride)") {
    FakeGuest g;
    const std::uint64_t player = 0x690000000, horse = 0x680000000;
    constexpr std::uint32_t kLink = 300;
    const std::uint64_t link = MakeActor(g, player, "Player_Adult", kLink);
    const std::uint64_t mine = MakeActor(g, horse, kHorseModel, kHorseBones);
    MakePlayerChain(g, player);
    CoopPose::SetLog({}, false);
    CoopPose::SetSources(CoopPose::SourceKind::horse, {horse});
    auto move = [&](std::uint64_t ms) {
        const float t = static_cast<float>(ms % 100'000) / 1000.0f;
        for (const auto& [local, count] : {std::pair{link, kLink}, std::pair{mine, kHorseBones}}) {
            for (std::uint32_t i = 0; i < count; ++i) {
                const float a = 0.3f * std::sin(9.0f * t + 0.37f * static_cast<float>(i));
                const CoopPose::Rows r = CoopPose::QuatToRows({std::sin(a / 2), 0, 0, std::cos(a / 2)});
                for (int row = 0; row < 3; ++row) {
                    g.Put(local + i * paddr::kLocalStride + 0x20 + row * 16,
                          CoopPose::Vec3{r[row * 3], r[row * 3 + 1], r[row * 3 + 2]});
                }
            }
        }
    };
    std::uint64_t hash = 1469598103934665603ull;
    const auto mix = [&](std::uint64_t v) { hash = (hash ^ v) * 1099511628211ull; };
    std::uint64_t now = 60'000'000;
    for (const std::size_t watchers : {std::size_t{1}, std::size_t{3}}) {
        now += 100'000;
        for (int frame = 0; frame < 4 * 60; ++frame) {
            now += 16;
            move(now);
            for (std::size_t n = 1; n <= watchers; ++n) {
                coop::protocol::PlayerPose m;
                m.player_number = static_cast<std::uint8_t>(n);
                m.skeleton = CoopPose::SkeletonId(kLink, "Player_Child");
                m.bones.resize(1);
                m.bones[0].rotation = CoopPose::PackRot32({0, 0, 0, 1});
                CoopPose::Receive(m, now);
            }
            CoopPose::OnCalcFrame(g, kMain, {}, now);
            for (const auto& m : CoopPose::TakeOutgoing(now * 1000, now)) {
                mix(m.skeleton);
                mix(m.bones.size());
                for (const auto& b : m.bones) {
                    mix(b.bone);
                    mix(b.rotation.value_or(0));
                }
            }
        }
    }
    MESSAGE("form-puppet-mirror picks hash " << hash);
    CHECK(hash == kNoFormPicksHash);
}

// anim-sync-all P2 (coord reports/design-anim-sync-all.md "Phase 2: shot poses"): our hookshot tip (its model is the
// whole chain, 128 bones) goes as a pose of its own skeleton while it lives, by the same source list as the horse.
TEST_CASE("anim-sync-all P2: our hookshot chain goes as a pose of its own skeleton while the tip lives, none after") {
    FakeGuest g;
    constexpr std::uint32_t kChainBones = 128;
    constexpr std::string_view kChainModel = "Item_Hookshot_Chain";
    const std::uint64_t player = 0x6e0000000, tip = 0x6f0000000;
    MakeActor(g, player, "Player_Adult");
    const std::uint64_t local = MakeActor(g, tip, kChainModel, kChainBones);
    MakePlayerChain(g, player);
    CoopPose::SetLog({}, false);
    const std::uint32_t id = CoopPose::SkeletonId(kChainBones, kChainModel);
    g.Put(local + 127 * paddr::kLocalStride + 0x50, CoopPose::Vec3{0.0f, 0.0f, 0.35f});  // the tip's bone out

    CoopPose::SetSources(CoopPose::SourceKind::shot, {tip});
    std::set<std::uint16_t> sent;
    bool out_far = false;
    std::uint64_t now = 400'000;
    for (int frame = 0; frame < 3 * 60; ++frame) {
        now += 16;
        CoopPose::OnCalcFrame(g, kMain, {}, now);
        std::size_t bytes = 0;
        for (const auto& m : CoopPose::TakeOutgoing(now * 1000, now)) {
            bytes += CoopPose::WireBytes(m);
            if (m.skeleton != id) continue;
            for (const auto& b : m.bones) {
                sent.insert(b.bone);
                if (b.bone == 127 && b.translation && Near(CoopPose::UnpackUnit(*b.translation)[2], 0.35f, 1e-3f)) {
                    out_far = true;
                }
            }
        }
        CHECK(bytes <= CoopPose::PlanFor(0).bytes);  // Link and the chain in one budget
    }
    CHECK(sent.size() == kChainBones);
    CHECK(out_far);

    // The tip back in the hand (off the list: no source): its poses stop.
    CoopPose::SetSources(CoopPose::SourceKind::shot, {});
    now += 100;
    CoopPose::OnCalcFrame(g, kMain, {}, now);
    for (const auto& m : CoopPose::TakeOutgoing(now * 1000, now)) CHECK(m.skeleton != id);
}

// fix-hookshot-chain-puppet-0144 (owner play 12-14, 5 players: "the others see only the hook tip, not the whole
// chain"): at 4 watchers (the 864 B floor), with Link's body walking and the hookshot's own body in his hand, a chain
// whose 128 bones all move comes whole on the other game's copy (B3) and drives it within ~400 ms of the shot, and
// keeps every bone within ~300 ms of fresh while it flies, every send inside the plan.
TEST_CASE("hookshot chain puppet: at 4 watchers the flying chain drives the others' copy within 400 ms, in budget") {
    FakeGuest g;
    constexpr std::uint32_t kChainBones = 128, kLink = 300, kBody = 19;
    constexpr std::string_view kChainModel = "Item_Hookshot_Chain";
    const std::uint64_t player = 0x730000000, tip = 0x740000000, hook_body = 0x750000000, copy = 0x760000000;
    const std::uint64_t mine = MakeActor(g, player, "Player_Adult", kLink);
    const std::uint64_t chain = MakeActor(g, tip, kChainModel, kChainBones);
    const std::uint64_t held = MakeActor(g, hook_body, "Item_Hookshot_Body", kBody);
    const std::uint64_t theirs = MakeActor(g, copy, kChainModel, kChainBones);
    MakePlayerChain(g, player);
    Hold(g, player, 1, hook_body);
    CoopPose::SetLog({}, false);
    const std::uint32_t id = CoopPose::SkeletonId(kChainBones, kChainModel);
    constexpr std::uint8_t kShooter = 5;  // our own stream, looped back as the shooter's on the other game
    const CoopPose::StreamPlan plan = CoopPose::PlanFor(4);
    auto move = [&](std::uint64_t ms, float out) {
        const float t = static_cast<float>(ms % 100'000) / 1000.0f;
        for (std::uint32_t i = 0; i < 120; ++i) {
            const float a = 0.3f * std::sin(9.0f * t + 0.37f * static_cast<float>(i));
            const CoopPose::Rows r = CoopPose::QuatToRows({std::sin(a / 2), 0, 0, std::cos(a / 2)});
            const std::uint64_t bone = mine + i * paddr::kLocalStride;
            for (int row = 0; row < 3; ++row) {
                g.Put(bone + 0x20 + row * 16, CoopPose::Vec3{r[row * 3], r[row * 3 + 1], r[row * 3 + 2]});
            }
        }
        for (std::uint32_t i = 0; i < kBody; ++i) {
            g.Put(held + i * paddr::kLocalStride + 0x50, CoopPose::Vec3{0.0f, 0.05f * std::sin(5.0f * t + i), 0.0f});
        }
        for (std::uint32_t i = 0; i < kChainBones; ++i) {  // every link spaced out as the chain extends
            g.Put(chain + i * paddr::kLocalStride + 0x50, CoopPose::Vec3{0.0f, 0.0f, out / kChainBones});
        }
    };
    std::uint64_t now = 70'000'000;
    const std::uint64_t shot = now + 1000, back = shot + 1200;  // a 1.2 s flight, as the owner's longer ones
    std::uint64_t driven_ms = 0;
    std::size_t fresh_checks = 0, stale = 0;
    for (int frame = 0; now < back; ++frame) {
        now += frame % 3 ? 17 : 16;
        const float out = now < shot ? 0.0f : 8.0f * static_cast<float>(now - shot) / 1200.0f;
        move(now, out);
        for (std::uint8_t n = 1; n <= 4; ++n) {
            proto16::PlayerPose m;
            m.player_number = n;
            m.skeleton = CoopPose::SkeletonId(kLink, "Player_Child");
            m.bones.resize(1);
            m.bones[0].rotation = CoopPose::PackRot32({0, 0, 0, 1});
            CoopPose::Receive(m, now);
        }
        CoopPose::SetSources(CoopPose::SourceKind::shot, now >= shot ? std::vector<std::uint64_t>{tip}
                                                                     : std::vector<std::uint64_t>{});
        CoopPose::OnCalcFrame(g, kMain, {}, now);
        std::size_t bytes = 0;
        for (auto m : CoopPose::TakeOutgoing(now * 1000, now)) {
            bytes += CoopPose::WireBytes(m);
            if (m.skeleton != id) continue;
            m.player_number = kShooter;
            CoopPose::Receive(m, now);
        }
        CHECK(bytes <= plan.bytes);
        if (now < shot) continue;
        const std::vector<CoopPose::CopyTarget> targets{{kShooter, copy, 1}};
        CoopPose::WriteCopies(g, targets, now);
        if (driven_ms == 0 && CoopPose::DrivesCopyActor(copy, now)) driven_ms = now - shot;
        if (driven_ms != 0 && now - shot >= driven_ms + 100) {
            // Every link of the copy as the chain was at most ~300 ms (+ the show delay) ago.
            ++fresh_checks;
            for (std::uint32_t i = 0; i < kChainBones; ++i) {
                const float want_min = 8.0f * static_cast<float>(now - shot - std::min<std::uint64_t>(now - shot, 400)) /
                                       1200.0f;
                if (BoneZ(g, theirs, i) * kChainBones + 1e-3f < want_min) ++stale;
            }
        }
    }
    MESSAGE("hookshot chain puppet: copy driven " << driven_ms << " ms after the shot, " << stale
                                                  << " stale links in " << fresh_checks << " checks");
    REQUIRE(driven_ms != 0);
    CHECK(driven_ms <= 400);
    CHECK(fresh_checks > 30);
    CHECK(stale == 0);
}

TEST_CASE("anim-sync-all P2: their chain's poses go on their newest hook copy, which then plays no AS command") {
    FakeGuest g;
    constexpr std::uint32_t kChainBones = 128;
    constexpr std::string_view kChainModel = "Item_Hookshot_Chain";
    const std::uint64_t copy = 0x700000000;
    const std::uint64_t local = MakeActor(g, copy, kChainModel, kChainBones);
    CoopPose::SetLog({}, false);
    const std::uint32_t id = CoopPose::SkeletonId(kChainBones, kChainModel);
    coop::protocol::PlayerPose m;
    m.player_number = 3;
    m.skeleton = id;
    for (std::uint16_t i = 0; i < kChainBones; ++i) {
        coop::protocol::PoseBone b;
        b.bone = i;
        b.rotation = CoopPose::PackRot32({0, 0, 0, 1});
        b.translation = CoopPose::PackUnit({0.0f, i == 127 ? 0.5f : 0.0f, 0.0f});
        b.scale = CoopPose::PackUnit({1.0f, 1.0f, 1.0f});
        m.bones.push_back(b);
    }
    const std::uint64_t t0 = 500'000;
    CHECK(!CoopPose::DrivesCopyActor(copy, t0));
    CoopPose::Receive(m, t0);
    const std::vector<CoopPose::CopyTarget> targets{{3, copy, 41}};
    CoopPose::WriteCopies(g, targets, t0 + 200);
    CHECK(Near(BoneY(g, local, 127), 0.5f, 1e-3f));
    CHECK(CoopPose::DrivesCopyActor(copy, t0 + 200));
    CHECK(CoopPose::DrivesCopy(3, id, t0 + 200));
    // Its player stops sending (the tip gone): the copy plays its AS command again.
    CoopPose::WriteCopies(g, targets, t0 + CoopPose::kFreshMs + 300);
    CHECK_FALSE(CoopPose::DrivesCopyActor(copy, t0 + CoopPose::kFreshMs + 300));
}

TEST_CASE("anim-sync-all P2: of two live hook copies of one player only the newer (higher key) takes the poses") {
    FakeGuest g;
    constexpr std::uint32_t kChainBones = 128;
    constexpr std::string_view kChainModel = "Item_Hookshot_Chain";
    const std::uint64_t older = 0x710000000;
    const std::uint64_t newer = 0x720000000;
    const std::uint64_t older_local = MakeActor(g, older, kChainModel, kChainBones);
    const std::uint64_t newer_local = MakeActor(g, newer, kChainModel, kChainBones);
    CoopPose::SetLog({}, false);
    coop::protocol::PlayerPose m;
    m.player_number = 4;
    m.skeleton = CoopPose::SkeletonId(kChainBones, kChainModel);
    for (std::uint16_t i = 0; i < kChainBones; ++i) {
        coop::protocol::PoseBone b;
        b.bone = i;
        b.rotation = CoopPose::PackRot32({0, 0, 0, 1});
        b.translation = CoopPose::PackUnit({0.0f, i == 127 ? 0.75f : 0.0f, 0.0f});
        b.scale = CoopPose::PackUnit({1.0f, 1.0f, 1.0f});
        m.bones.push_back(b);
    }
    const std::uint64_t t0 = 900'000;
    CoopPose::Receive(m, t0);
    // The older copy first in the list: the order (Sync key), not the list place, picks (B2, receiver).
    const std::vector<CoopPose::CopyTarget> targets{{4, older, 51}, {4, newer, 52}};
    CoopPose::WriteCopies(g, targets, t0 + 200);
    CHECK(Near(BoneY(g, newer_local, 127), 0.75f, 1e-3f));
    CHECK_FALSE(Near(BoneY(g, older_local, 127), 0.75f, 1e-3f));
    CHECK(CoopPose::DrivesCopyActor(newer, t0 + 200));
    CHECK_FALSE(CoopPose::DrivesCopyActor(older, t0 + 200));  // it keeps its AS command
}

// anim-sync P4 (design-anim-sync-p4-r3, review-design-anim-sync-p4-r3 item 2): the write point is the skeleton's world
// build (the wrap, ApplyAtWorldBuild), after the copy's own AS wrote its locals.
TEST_CASE("anim-sync P4: with the world wrap a copy's pose is prepared, then written at its world build over its AS (T8)") {
    FakeGuest g;
    const std::uint64_t copy = 0x6f0000000, skel = copy + 0x5000;
    const std::uint64_t local = MakeActor(g, copy, kHorseModel, kHorseBones);
    CoopPose::SetLog({}, false);
    CoopPose::SetWorldWrap(true);
    REQUIRE(CoopPose::AtWorldBuild());
    const std::vector<CoopPose::CopyTarget> targets{{2, copy, 1}};
    const std::uint64_t t0 = 500'000;
    CoopPose::Receive(WholeHorse(2, 0.25f), t0);
    CoopPose::WriteCopies(g, targets, t0 + 16);
    CHECK(Near(BoneY(g, local, 100), 0.0f));  // only prepared: nothing written at the first SVC
    CHECK(CoopPose::DrivesCopyActor(copy, t0 + 16));
    CoopPose::PublishPoses();
    // The copy's AS writes its locals after the first SVC (probe-anim-p4: the AS's own locals won)...
    g.Put(local + 100 * paddr::kLocalStride + 0x54, 0.5f);
    g.Put(local + 100 * paddr::kLocalStride + 0x4, std::uint32_t{0xabcd});  // (a word the pose has no part of)
    // ...then the world build: ours written into the locals, before the matrices.
    CHECK(CoopPose::ApplyAtWorldBuild(g, skel));
    CHECK(Near(BoneY(g, local, 100), 0.25f));
    CHECK(g.Get<std::uint32_t>(local + 100 * paddr::kLocalStride + 0x4) == 0xabcd);  // only the posed parts
    // Another skeleton's build (not in the snapshot) gets nothing (T9); a skeleton 0 neither.
    FakeGuest other;
    const std::uint64_t stranger = 0x700000000;
    const std::uint64_t stranger_local = MakeActor(other, stranger, kHorseModel, kHorseBones);
    CHECK_FALSE(CoopPose::ApplyAtWorldBuild(other, stranger + 0x5000));
    CHECK(Near(BoneY(other, stranger_local, 100), 0.0f));
    CHECK_FALSE(CoopPose::ApplyAtWorldBuild(g, 0));
    // No reader inside: the old snapshot is freed at the next publish.
    CoopPose::PublishPoses();
    CHECK(CoopPose::RetiredForTests() == 0);
}

TEST_CASE("anim-sync P4: a skeleton address reused by another model gets nothing (T9b: locals pointer, bone count)") {
    FakeGuest g;
    const std::uint64_t copy = 0x710000000, skel = copy + 0x5000;
    const std::uint64_t local = MakeActor(g, copy, kHorseModel, kHorseBones);
    CoopPose::SetLog({}, false);
    CoopPose::SetWorldWrap(true);
    const std::vector<CoopPose::CopyTarget> targets{{4, copy, 1}};
    const std::uint64_t t0 = 600'000;
    CoopPose::Receive(WholeHorse(4, 0.25f), t0);
    CoopPose::WriteCopies(g, targets, t0 + 16);
    CoopPose::PublishPoses();
    // Same x0, another local array (the skeleton freed, its address taken by another model's): nothing written.
    const std::uint64_t moved = copy + 0x20000;
    g.Map(moved, kHorseBones * paddr::kLocalStride);
    g.Put(skel + paddr::kLocalArray, moved);
    CHECK_FALSE(CoopPose::ApplyAtWorldBuild(g, skel));
    CHECK(Near(BoneY(g, moved, 100), 0.0f));
    CHECK(Near(BoneY(g, local, 100), 0.0f));
    // Same x0 and local array, another bone count: nothing either.
    g.Put(skel + paddr::kLocalArray, local);
    g.Put(skel + paddr::kBoneCount, static_cast<std::uint16_t>(kHorseBones - 1));
    CHECK_FALSE(CoopPose::ApplyAtWorldBuild(g, skel));
    CHECK(Near(BoneY(g, local, 100), 0.0f));
    // Both ours again: written.
    g.Put(skel + paddr::kBoneCount, static_cast<std::uint16_t>(kHorseBones));
    CHECK(CoopPose::ApplyAtWorldBuild(g, skel));
    CHECK(Near(BoneY(g, local, 100), 0.25f));
}

TEST_CASE("anim-sync P4: a snapshot older than kSnapshotMaxMs is not written (the poses stopped being published)") {
    FakeGuest g;
    const std::uint64_t copy = 0x720000000, skel = copy + 0x5000;
    const std::uint64_t local = MakeActor(g, copy, kHorseModel, kHorseBones);
    CoopPose::SetLog({}, false);
    CoopPose::SetWorldWrap(true);
    const std::uint64_t t0 = 700'000;
    CoopPose::Receive(WholeHorse(5, 0.25f), t0);
    CoopPose::WriteCopies(g, {{5, copy, 1}}, t0 + 16);
    CoopPose::PublishPoses();
    std::this_thread::sleep_for(std::chrono::milliseconds(CoopPose::kSnapshotMaxMs + 60));
    CHECK_FALSE(CoopPose::ApplyAtWorldBuild(g, skel));
    CHECK(Near(BoneY(g, local, 100), 0.0f));
}

// design-boss-copies-0152 P5 (coop_boss_bones.cpp): our boss read, sent, received, and written at the copy's world build.
TEST_CASE("boss bones: two copies of one model each take their own owner's bones, blended in, and give them back") {
    namespace bb = CoopBossBones;
    using coop::protocol::ObjectId;
    bb::Reset();
    bb::SetOn(true);
    CoopPose::SetLog({}, false);
    CoopPose::SetWorldWrap(true);
    // The owner's game: two of one model, at different heights.
    FakeGuest owner;
    const std::uint64_t a = 0x740000000, b = 0x750000000;
    const std::uint64_t a_local = MakeActor(owner, a, kHorseModel, kHorseBones);
    const std::uint64_t b_local = MakeActor(owner, b, kHorseModel, kHorseBones);
    const auto y = [](std::uint64_t local) { return local + 100 * paddr::kLocalStride + 0x54; };
    owner.Put(y(a_local), 0.25f);
    owner.Put(y(b_local), 0.75f);
    bb::SetSources({{a, ObjectId{coop::protocol::ObjectKind::placed, 0, 1}, false}, {b, ObjectId{coop::protocol::ObjectKind::placed, 0, 2}, false}});
    coop::protocol::ObjectSample sa, sb;
    sa.id = ObjectId{coop::protocol::ObjectKind::placed, 0, 1};
    sb.id = ObjectId{coop::protocol::ObjectKind::placed, 0, 2};
    sa.epoch = sb.epoch = 1;
    const std::uint64_t t0 = 80'000'000;
    std::uint64_t t = t0;
    std::vector<coop::protocol::ObjectPose> all;
    for (int i = 0; i < 12; ++i, t += 33'000) {
        bb::OnCalcFrame(owner, t);
        sa.state.time = sb.state.time = {t, static_cast<std::uint32_t>(i + 1)};
        for (auto& p : bb::Outgoing({sa, sb}, 1, t, t)) all.push_back(p);
    }
    CHECK(all.size() >= 16);
    // A dying one's body is its game's own: no pose.
    sa.state.life.emplace();
    sa.state.life->life = 0;
    sa.state.life->max = 40;
    bb::OnCalcFrame(owner, t);
    for (const auto& p : bb::Outgoing({sa, sb}, 1, t, t)) CHECK(p.id == ObjectId{coop::protocol::ObjectKind::placed, 0, 2});

    // The other game.
    bb::Reset();
    FakeGuest g;
    const std::uint64_t ca = 0x760000000, cb = 0x770000000;
    const std::uint64_t ca_local = MakeActor(g, ca, kHorseModel, kHorseBones);
    const std::uint64_t cb_local = MakeActor(g, cb, kHorseModel, kHorseBones);
    for (auto p : all) {
        p.player_number = 2;
        bb::Receive(p, p.time.server_time_us);
    }
    const std::uint64_t shown = t - 50'000;
    std::uint64_t now = t;
    const auto frame = [&](bool named) {
        if (named) {
            bb::Show({{ca, ObjectId{coop::protocol::ObjectKind::placed, 0, 1}, 2, shown}, {cb, ObjectId{coop::protocol::ObjectKind::placed, 0, 2}, 2, shown}}, now);
        } else {
            bb::Show({}, now);
        }
        bb::OnCalcFrame(g, now);
        CoopPose::PublishPoses();
        g.Put(y(ca_local), 0.05f);  // its own animation writes, then the world build
        g.Put(y(cb_local), 0.05f);
        CoopPose::ApplyAtWorldBuild(g, ca + 0x5000);
        CoopPose::ApplyAtWorldBuild(g, cb + 0x5000);
        now += 25'000;
    };
    frame(true);
    CHECK(Near(BoneY(g, ca_local, 100), 0.05f));
    frame(true);
    const float part = BoneY(g, ca_local, 100);
    CHECK(part > 0.06f);
    CHECK(part < 0.24f);
    CHECK_FALSE(bb::Drives(ca));
    for (int i = 0; i < 4; ++i) frame(true);
    CHECK(Near(BoneY(g, ca_local, 100), 0.25f, 1e-3f));
    CHECK(Near(BoneY(g, cb_local, 100), 0.75f, 1e-3f));
    CHECK(bb::Drives(ca));
    // Its own reaction shows: the bones give way on that one only.
    for (int i = 0; i < 6; ++i) {
        bb::GiveWay(ca, now);
        frame(true);
    }
    CHECK(Near(BoneY(g, ca_local, 100), 0.05f));
    CHECK(Near(BoneY(g, cb_local, 100), 0.75f, 1e-3f));
    // Not named any more (ours now, dying, in our event): back to its animation.
    for (int i = 0; i < 6; ++i) frame(false);
    CHECK(Near(BoneY(g, cb_local, 100), 0.05f));
    CHECK_FALSE(bb::Drives(cb));
    // Switched off: nothing is read or written.
    bb::SetOn(false);
    for (int i = 0; i < 6; ++i) frame(true);
    CHECK(Near(BoneY(g, cb_local, 100), 0.05f));
    bb::Reset();
}

TEST_CASE("boss bones: a game without the world wrap, and another skeleton, take none") {
    FakeGuest g;
    const std::uint64_t copy = 0x780000000;
    const std::uint64_t local = MakeActor(g, copy, kHorseModel, kHorseBones);
    CoopPose::SetLog({}, false);
    auto pose = CoopPose::ReadBody(g, copy);
    REQUIRE(pose);
    CHECK(pose->bones.size() == kHorseBones);
    pose->bones[100].translation = CoopPose::Vec3{0.0f, 0.5f, 0.0f};
    CHECK_FALSE(CoopPose::StageBody(g, copy, *pose, 2, 1.0f));
    CHECK(Near(BoneY(g, local, 100), 0.0f));
    CoopPose::SetWorldWrap(true);
    CHECK(CoopPose::StageBody(g, copy, *pose, 2, 1.0f));
    pose->skeleton ^= 1u << 20;
    CHECK_FALSE(CoopPose::StageBody(g, copy, *pose, 2, 1.0f));
}

TEST_CASE("anim-sync P4: without the wrap (an older game) the copy is written at once, as before (T10)") {
    FakeGuest g;
    const std::uint64_t copy = 0x730000000;
    const std::uint64_t local = MakeActor(g, copy, kHorseModel, kHorseBones);
    CoopPose::SetLog({}, false);
    CHECK_FALSE(CoopPose::AtWorldBuild());
    const std::uint64_t t0 = 800'000;
    CoopPose::Receive(WholeHorse(6, 0.25f), t0);
    CoopPose::WriteCopies(g, {{6, copy, 1}}, t0 + 16);
    CHECK(Near(BoneY(g, local, 100), 0.25f));
    CoopPose::PublishPoses();  // (nothing to publish)
    CHECK_FALSE(CoopPose::ApplyAtWorldBuild(g, copy + 0x5000));
}

TEST_CASE("anim-sync P4: the form copies in the copy director's live map are their players' pose targets (T11)") {
    const std::uint64_t bit = std::uint64_t{1} << 58, foe = std::uint64_t{1} << 40;
    const std::map<std::uint64_t, std::uint64_t> live{
        {bit | (std::uint64_t{2} << 32) | 7, 0x1000},          // P2's form copy, epoch 7
        {bit | foe | (std::uint64_t{3} << 32) | 9, 0x2000},    // P3's Foe copy, epoch 9
        {(bit << 1) | (std::uint64_t{2} << 32) | 1, 0x3000},   // another kind of key (bit 59)
        {bit | (std::uint64_t{0} << 32) | 1, 0x4000},          // no player
        {bit | (std::uint64_t{17} << 32) | 1, 0x5000},         // past kMaxPlayers
        {bit | (std::uint64_t{4} << 32) | 1, 0},               // not made yet
        {0x1234, 0x6000},                                       // a shot's stand-in
    };
    const auto t = CoopFormCopiesGame::PoseTargets(live);
    REQUIRE(t.size() == 2);
    CHECK(t[0].number == 2);
    CHECK(t[0].actor == 0x1000);
    CHECK(t[0].order == 7);
    CHECK(t[1].number == 3);
    CHECK(t[1].actor == 0x2000);
    CHECK(t[1].order == 9);
}

// fix-v4-17-audit-risks (audit-v4-17-crash-risks finding 2): the snapshot hand-over (SnapshotRcu, coop_pose.h).
namespace {
struct RcuItem {
    int id = 0;
    std::set<int>* freed = nullptr;
    ~RcuItem() {
        if (freed != nullptr) freed->insert(id);
    }
};
std::unique_ptr<const RcuItem> MakeRcuItem(int id, std::set<int>& freed) {
    auto p = std::make_unique<RcuItem>();
    p->id = id;
    p->freed = &freed;
    return p;
}
}  // namespace

TEST_CASE("audit v4-17 #2: builds overlapping every publish no longer keep every snapshot (bounded, freed)") {
    std::set<int> freed;
    CoopPose::SnapshotRcu<RcuItem> rcu;
    // A build is inside at each publish (counted in before it, out after it): the old single counter never read 0.
    auto inside = rcu.Enter();
    std::size_t most = 0;
    for (int i = 1; i <= 200; ++i) {
        rcu.Publish(MakeRcuItem(i, freed));
        const auto next = rcu.Enter();
        rcu.Leave(inside);
        inside = next;
        most = std::max(most, rcu.Held());
    }
    rcu.Leave(inside);
    CHECK(most <= 3);
    CHECK(freed.size() >= 195);
    // Nothing staged: null published, the fast path is back, the rest freed in two publishes.
    rcu.Publish(nullptr);
    rcu.Publish(nullptr);
    CHECK(rcu.Empty());
    CHECK(rcu.Held() == 0);
    CHECK(freed.size() == 200);
}

TEST_CASE("audit v4-17 #2: a snapshot a build still holds is never freed, freed once it leaves") {
    std::set<int> freed;
    CoopPose::SnapshotRcu<RcuItem> rcu;
    rcu.Publish(MakeRcuItem(1, freed));
    const auto held = rcu.Enter();
    REQUIRE(held.snap != nullptr);
    CHECK(held.snap->id == 1);
    for (int i = 2; i <= 20; ++i) {
        rcu.Publish(MakeRcuItem(i, freed));
        // a short build in the new slot comes and goes meanwhile
        const auto quick = rcu.Enter();
        CHECK(quick.snap->id == i);
        rcu.Leave(quick);
    }
    CHECK(freed.count(1) == 0);
    CHECK(held.snap->id == 1);
    rcu.Leave(held);
    rcu.Publish(MakeRcuItem(21, freed));
    rcu.Publish(MakeRcuItem(22, freed));
    for (int i = 1; i <= 21; ++i) CHECK(freed.count(i) == 1);
    CHECK(freed.count(22) == 0);
    rcu.Reset();
    CHECK(freed.count(22) == 1);
}

TEST_CASE("audit v4-17 #2 round 2: the replaced snapshot is alive while Publish hands it over (no reader inside)") {
    // PublishPoses tallies the replaced snapshot. With no reader inside, Publish's Reclaim frees it in the same call,
    // so the hand-over must come before that: on_old sees it not freed yet, and it is freed by the time Publish returns.
    std::set<int> freed;
    CoopPose::SnapshotRcu<RcuItem> rcu;
    std::vector<int> seen;
    bool alive_when_seen = true;
    int expect = 1;  // the id handed over next, known without reading the object (a freed one's id is garbage)
    const auto on_old = [&](const RcuItem& old) {
        alive_when_seen = alive_when_seen && freed.count(expect) == 0;
        ++expect;
        if (alive_when_seen) seen.push_back(old.id);
    };
    rcu.Publish(MakeRcuItem(1, freed), on_old);
    CHECK(seen.empty());  // nothing replaced
    for (int i = 2; i <= 10; ++i) {
        rcu.Publish(MakeRcuItem(i, freed), on_old);
        CHECK(freed.count(i - 1) == 1);  // no reader inside: freed in this very call (the case the old code read)
    }
    CHECK(alive_when_seen);
    CHECK(seen == std::vector<int>{1, 2, 3, 4, 5, 6, 7, 8, 9});
    rcu.Publish(nullptr, on_old);  // null published: the last one handed over too
    CHECK(alive_when_seen);
    CHECK(seen.back() == 10);
    rcu.Publish(nullptr, on_old);  // nothing replaced: not called
    CHECK(seen.size() == 10);
    CHECK(rcu.Held() == 0);
    CHECK(freed.size() == 10);
}

TEST_CASE("audit v4-17 #2 round 2: a replaced snapshot a build still holds is handed over once, freed after it leaves") {
    std::set<int> freed;
    CoopPose::SnapshotRcu<RcuItem> rcu;
    int calls = 0;
    bool alive_when_seen = true;
    const auto on_old = [&](const RcuItem&) {
        ++calls;  // handed over in order 1, 2, 3, 4: id == calls
        alive_when_seen = alive_when_seen && freed.count(calls) == 0;
    };
    rcu.Publish(MakeRcuItem(1, freed), on_old);
    const auto held = rcu.Enter();
    rcu.Publish(MakeRcuItem(2, freed), on_old);
    rcu.Publish(MakeRcuItem(3, freed), on_old);
    CHECK(calls == 2);
    CHECK(freed.count(1) == 0);
    rcu.Leave(held);
    rcu.Publish(MakeRcuItem(4, freed), on_old);
    rcu.Publish(MakeRcuItem(5, freed), on_old);
    CHECK(calls == 4);  // each replaced snapshot handed over exactly once, never again at its free
    CHECK(alive_when_seen);
    CHECK(freed.count(1) == 1);
    rcu.Reset();
}

TEST_CASE("audit v4-17 #2: readers on other threads while the calc thread publishes (no freed snapshot read)") {
    struct Item {
        std::atomic<std::uint32_t> magic{0x600du};
        ~Item() { magic.store(0xdeadu); }
    };
    CoopPose::SnapshotRcu<Item> rcu;
    std::atomic<bool> stop{false};
    std::atomic<int> bad{0};
    std::vector<std::thread> readers;
    for (int t = 0; t < 3; ++t) {
        readers.emplace_back([&] {
            while (!stop.load()) {
                const auto pin = rcu.Enter();
                if (pin.snap != nullptr && pin.snap->magic.load() != 0x600du) bad.fetch_add(1);
                rcu.Leave(pin);
            }
        });
    }
    std::size_t most = 0;
    for (int i = 0; i < 20000; ++i) {
        rcu.Publish(i % 7 == 0 ? nullptr : std::make_unique<const Item>());
        most = std::max(most, rcu.Held());
    }
    stop.store(true);
    for (auto& r : readers) r.join();
    rcu.Publish(nullptr);
    rcu.Publish(nullptr);
    CHECK(bad.load() == 0);
    CHECK(rcu.Held() == 0);
    // (no bound on 'most' here: a reader thread preempted while inside holds every snapshot replaced meanwhile, which is
    // right; 1111 seen once in 20000 on MSVC Release. The bound is proven without timing in the first #2 test, most <= 3.)
    (void)most;
}

// ------------------------------------------------------------------ design-pose-rot32 P0 (proof in numbers)
// A rotation as one u32 (PackRot32 / UnpackRot32, on the wire since phase 1). Limits (design "Not proven (1)"): 0.2 degrees a
// bone, 6 mm (0.006 model units) at any hand or foot bone, no bone flipping sign between two sends.
namespace {

using DQuat = std::array<double, 4>;

DQuat ToD(const Quat& q) { return {q[0], q[1], q[2], q[3]}; }

double Degrees(const DQuat& a, const DQuat& b) {  // the angle between two rotations (q and -q are one)
    const double na = std::sqrt(a[0] * a[0] + a[1] * a[1] + a[2] * a[2] + a[3] * a[3]);
    const double nb = std::sqrt(b[0] * b[0] + b[1] * b[1] + b[2] * b[2] + b[3] * b[3]);
    const double dot = std::fabs(a[0] * b[0] + a[1] * b[1] + a[2] * b[2] + a[3] * b[3]) / (na * nb);
    return 2.0 * std::acos(std::min(1.0, dot)) * 57.29577951308232;
}

DQuat Mul(const DQuat& a, const DQuat& b) {  // x y z w
    return {a[3] * b[0] + a[0] * b[3] + a[1] * b[2] - a[2] * b[1], a[3] * b[1] - a[0] * b[2] + a[1] * b[3] + a[2] * b[0],
            a[3] * b[2] + a[0] * b[1] - a[1] * b[0] + a[2] * b[3], a[3] * b[3] - a[0] * b[0] - a[1] * b[1] - a[2] * b[2]};
}

Quat RoundTrip32(const Quat& q) { return CoopPose::UnpackRot32(CoopPose::PackRot32(q)); }

Quat Unit(Quat q) {
    const float len = std::sqrt(q[0] * q[0] + q[1] * q[1] + q[2] * q[2] + q[3] * q[3]);
    if (len == 0.0f) return {0, 0, 0, 1};
    for (float& v : q) v /= len;
    return q;
}

// The old wire (protocol 25): 4 x s16 scaled by 32767, for the "s16 today" numbers only.
Quat S16RoundTrip(const Quat& in) {
    Quat q = Unit(in);
    for (float& v : q) v = static_cast<float>(std::lround(std::clamp(v, -1.0f, 1.0f) * 32767.0f)) / 32767.0f;
    return Unit(q);
}

// P0's encoder: each sent part rounded on its own (the decoder is the same). For "never worse than plain".
std::uint32_t PlainRot32(const Quat& in) {
    Quat q = Unit(in);
    std::uint32_t largest = 0;
    for (std::uint32_t i = 1; i < 4; ++i) {
        if (std::fabs(q[i]) > std::fabs(q[largest])) largest = i;
    }
    if (q[largest] < 0.0f) {
        for (float& v : q) v = -v;
    }
    const float range = CoopPose::kRot32Range;
    std::uint32_t out = largest << 30;
    int shift = 20;
    for (std::uint32_t i = 0; i < 4; ++i) {
        if (i == largest) continue;
        const float unit = (std::clamp(q[i], -range, range) + range) / (2.0f * range);
        const auto v = static_cast<std::uint32_t>(std::lround(unit * static_cast<float>(CoopPose::kRot32Steps)));
        out |= std::min(v, CoopPose::kRot32Steps) << shift;
        shift -= 10;
    }
    return out;
}

Quat RandomRotation(std::mt19937& rng) {  // uniform over rotations, w >= 0 as RowsToQuat gives them
    std::normal_distribution<float> n(0.0f, 1.0f);
    Quat q{n(rng), n(rng), n(rng), n(rng)};
    const float len = std::sqrt(q[0] * q[0] + q[1] * q[1] + q[2] * q[2] + q[3] * q[3]);
    for (float& v : q) v /= len;
    if (q[3] < 0.0f) {
        for (float& v : q) v = -v;
    }
    return q;
}

}  // namespace

TEST_CASE("pose: rot32 keeps 100k random rotations within 0.2 degrees, a 4-bone chain within 0.6") {
    std::mt19937 rng(20261212);
    double worst = 0.0, worst_s16 = 0.0, chain = 0.0;
    int wrong_sign = 0, negative_w = 0;
    for (int i = 0; i < 100000; ++i) {
        const Quat q = RandomRotation(rng);
        const Quat d = RoundTrip32(q);
        worst = std::max(worst, Degrees(ToD(q), ToD(d)));
        worst_s16 = std::max(worst_s16, Degrees(ToD(q), ToD(S16RoundTrip(q))));
        const float dot = q[0] * d[0] + q[1] * d[1] + q[2] * d[2] + q[3] * d[3];
        if (q[3] > 0.003f && dot <= 0.0f) ++wrong_sign;  // (|w| under ~2 steps: q and -q, both w ~ 0)
        if (d[3] < 0.0f) ++negative_w;
    }
    for (int i = 0; i < 25000; ++i) {  // a shoulder-to-hand chain: four bones, each with its own error
        DQuat exact{0, 0, 0, 1}, packed{0, 0, 0, 1};
        for (int k = 0; k < 4; ++k) {
            const Quat q = RandomRotation(rng);
            exact = Mul(exact, ToD(q));
            packed = Mul(packed, ToD(RoundTrip32(q)));
        }
        chain = std::max(chain, Degrees(exact, packed));
    }
    MESSAGE("rot32: worst bone " << worst << " deg (s16 today " << worst_s16 << "), worst 4-bone chain " << chain
                                 << " deg, wrong sign " << wrong_sign);
    CHECK(worst < 0.2);
    CHECK(chain < 0.6);
    CHECK(wrong_sign == 0);
    CHECK(negative_w == 0);
}

TEST_CASE("pose: rot32 search (r2): one q always packs the same, never decodes worse than plain rounding") {
    std::mt19937 rng(20261213);
    int differs = 0, worse = 0;
    double plain = 0.0, searched = 0.0;
    for (int i = 0; i < 100000; ++i) {
        const Quat q = RandomRotation(rng);
        const std::uint32_t p = CoopPose::PackRot32(q);
        if (i < 1000 && CoopPose::PackRot32(q) != p) ++differs;
        const double a = Degrees(ToD(q), ToD(CoopPose::UnpackRot32(p)));
        const double b = Degrees(ToD(q), ToD(CoopPose::UnpackRot32(PlainRot32(q))));
        if (a > b + 1e-3) ++worse;  // (float decodes: the angle itself is measured to ~1e-3 degrees)
        plain = std::max(plain, b);
        searched = std::max(searched, a);
    }
    double corner = 0.0;  // near (1/2, 1/2, 1/2, 1/2), where plain rounding is worst
    std::uniform_real_distribution<float> near(-0.002f, 0.002f);
    for (int i = 0; i < 100000; ++i) {
        const Quat q = Unit({0.5f + near(rng), 0.5f + near(rng), 0.5f + near(rng), 0.5f + near(rng)});
        corner = std::max(corner, Degrees(ToD(q), ToD(RoundTrip32(q))));
    }
    MESSAGE("rot32 search: worst " << searched << " deg (plain rounding " << plain << "), near the corner " << corner
                                   << " deg (FCC bound 0.1586)");
    CHECK(differs == 0);
    CHECK(worse == 0);
    CHECK(searched < 0.2);
    CHECK(corner < 0.1587);
}

TEST_CASE("pose: rot32 edge cases: identity and half turns exact, ties, zero, -q") {
    const float s = std::sqrt(0.5f);
    CHECK(RoundTrip32({0, 0, 0, 1}) == Quat{0, 0, 0, 1});   // the middle value is 0 exactly
    CHECK(RoundTrip32({0, 0, 0, -1}) == Quat{0, 0, 0, 1});  // -q: the same rotation, w >= 0
    CHECK(RoundTrip32({0, 0, 0, 0}) == Quat{0, 0, 0, 1});   // not a rotation: identity, as Pack
    CHECK(RoundTrip32({0, 0, 0, 7}) == Quat{0, 0, 0, 1});   // normalised first
    for (const Quat q : {Quat{1, 0, 0, 0}, Quat{0, 1, 0, 0}, Quat{0, 0, 1, 0}}) {  // half turns: w = 0
        CHECK(Degrees(ToD(q), ToD(RoundTrip32(q))) < 1e-4);
    }
    for (const Quat q : {Quat{0.5f, 0.5f, 0.5f, 0.5f}, Quat{s, 0, 0, s}, Quat{0, -s, 0, s},
                         Quat{-0.5f, 0.5f, -0.5f, 0.5f}}) {
        CHECK(Degrees(ToD(q), ToD(RoundTrip32(q))) < 0.2);  // two or four parts tie for the largest
    }
    // Every packed part is 0..kRot32Steps; the left-out part's index sits in bits 31-30.
    std::mt19937 rng(7);
    for (int i = 0; i < 1000; ++i) {
        const std::uint32_t p = CoopPose::PackRot32(RandomRotation(rng));
        for (int shift : {0, 10, 20}) CHECK(((p >> shift) & 1023u) <= CoopPose::kRot32Steps);
    }
    CHECK((CoopPose::PackRot32({0, 0, 1, 0}) >> 30) == 2u);
}

TEST_CASE("pose: rot32 on a smooth turn: no step jumps, the blend between two sends stays short") {
    // 2000 slow turns (300 sends each, some through w = 0): the decoded step between two sends is the true step
    // within twice the packing error, and Nlerp of two decoded sends lands where Nlerp of the true ones does.
    std::mt19937 rng(11);
    double worst_step = 0.0, worst_mid = 0.0;
    int flips = 0, flips_off_zero = 0;
    for (int path = 0; path < 2000; ++path) {
        const Quat a = RandomRotation(rng);
        const Quat b = RandomRotation(rng);
        Quat prev_q{}, prev_d{};
        for (int k = 0; k <= 300; ++k) {
            Quat q = CoopPose::Nlerp(a, b, static_cast<float>(k) / 300.0f);
            if (q[3] < 0.0f) {
                for (float& v : q) v = -v;  // as RowsToQuat gives it
            }
            const Quat d = RoundTrip32(q);
            if (k > 0) {
                worst_step =
                    std::max(worst_step, std::fabs(Degrees(ToD(prev_d), ToD(d)) - Degrees(ToD(prev_q), ToD(q))));
                worst_mid = std::max(worst_mid, Degrees(ToD(CoopPose::Nlerp(prev_q, q, 0.5f)),
                                                        ToD(CoopPose::Nlerp(prev_d, d, 0.5f))));
                const float dot = prev_d[0] * d[0] + prev_d[1] * d[1] + prev_d[2] * d[2] + prev_d[3] * d[3];
                if (dot < 0.0f) {
                    ++flips;
                    if (std::fabs(d[3]) > 0.003f && std::fabs(prev_d[3]) > 0.003f) ++flips_off_zero;
                }
            }
            prev_q = q;
            prev_d = d;
        }
    }
    MESSAGE("rot32 smooth turns: step error " << worst_step << " deg, blend error " << worst_mid << " deg, sign flips "
                                              << flips << ", of them away from w ~ 0: " << flips_off_zero);
    CHECK(worst_step < 0.4);
    CHECK(worst_mid < 0.2);
    CHECK(flips_off_zero == 0);  // a flip only where the sender's own (w >= 0) flips too; Nlerp takes the short way
}

namespace {

struct CapturedSkeleton {
    std::vector<int> parents;
    std::vector<std::string> names;
    std::vector<std::vector<std::array<float, 10>>> frames;  // per frame, per bone: q4 t3 s3
};

// The file LICHII_COOP_POSE_CAPTURE wrote (coop_pose.cpp CaptureFrame): its first skeleton.
std::optional<CapturedSkeleton> ReadCapture(const char* path) {
    std::ifstream in(path);
    if (!in) return std::nullopt;
    CapturedSkeleton c;
    std::string line;
    bool skeleton_seen = false;
    while (std::getline(in, line)) {
        std::istringstream ls(line);
        std::string word;
        ls >> word;
        if (word == "skeleton") {
            if (skeleton_seen) break;  // the other age: the first one is enough
            skeleton_seen = true;
        } else if (word == "bone") {
            std::size_t i = 0;
            int parent = -1;
            std::string name;
            ls >> i >> parent >> name;
            c.parents.push_back(parent);
            c.names.push_back(name);
        } else if (word == "frame") {
            c.frames.emplace_back(c.parents.size(), std::array<float, 10>{0, 0, 0, 1, 0, 0, 0, 1, 1, 1});
        } else if (!word.empty() && word[0] != '#' && !c.frames.empty()) {
            const std::size_t bone = std::stoul(word);
            std::array<float, 10> v{};
            for (float& x : v) ls >> x;
            if (bone < c.frames.back().size()) c.frames.back()[bone] = v;
        }
    }
    if (c.parents.empty() || c.frames.empty()) return std::nullopt;
    return c;
}

using Affine = std::array<double, 12>;  // 3 rows of 4

Affine Local(const Quat& q, const std::array<float, 10>& v) {
    const Rows r = CoopPose::QuatToRows(q);
    Affine m{};
    for (int row = 0; row < 3; ++row) {
        for (int col = 0; col < 3; ++col) m[row * 4 + col] = r[row * 3 + col] * v[7 + col];
        m[row * 4 + 3] = v[4 + row];
    }
    return m;
}

Affine Times(const Affine& a, const Affine& b) {
    Affine o{};
    for (int row = 0; row < 3; ++row) {
        for (int col = 0; col < 4; ++col) {
            double x = col == 3 ? a[row * 4 + 3] : 0.0;
            for (int k = 0; k < 3; ++k) x += a[row * 4 + k] * b[k * 4 + col];
            o[row * 4 + col] = x;
        }
    }
    return o;
}

// Each bone's model-space place with every rotation sent through pack.
template <class Pack>
std::vector<std::array<double, 3>> Places(const CapturedSkeleton& c, const std::vector<std::array<float, 10>>& f,
                                          Pack pack) {
    std::vector<Affine> world(f.size());
    std::vector<std::array<double, 3>> out(f.size());
    for (std::size_t i = 0; i < f.size(); ++i) {  // bfres: a parent comes before its children
        const Affine local = Local(pack(Quat{f[i][0], f[i][1], f[i][2], f[i][3]}), f[i]);
        const int p = c.parents[i];
        world[i] = p >= 0 && static_cast<std::size_t>(p) < i ? Times(world[static_cast<std::size_t>(p)], local) : local;
        out[i] = {world[i][3], world[i][7], world[i][11]};
    }
    return out;
}

bool HandOrFoot(std::string name) {
    std::transform(name.begin(), name.end(), name.begin(),
                   [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
    return name.find("hand") != std::string::npos || name.find("foot") != std::string::npos ||
           name.find("toe") != std::string::npos || name.find("finger") != std::string::npos;
}

}  // namespace

TEST_CASE("pose: rot32 on a captured pose stream (POSE_CAPTURE=<file of LICHII_COOP_POSE_CAPTURE>)") {
    const char* path = std::getenv("POSE_CAPTURE");
    if (path == nullptr || *path == '\0') {
        MESSAGE("rot32 capture: none (POSE_CAPTURE unset): the real-pose numbers wait for one capture");
        return;
    }
    const auto c = ReadCapture(path);
    REQUIRE(c);
    const auto exact = [](const Quat& q) { return q; };
    const auto s16 = [](const Quat& q) { return S16RoundTrip(q); };
    double bone_deg = 0.0, any_off = 0.0, limb_off = 0.0, s16_limb_off = 0.0;
    std::size_t worst_bone = 0, limbs = 0;
    int flips_off_zero = 0;
    for (const std::string& name : c->names) limbs += HandOrFoot(name) ? 1 : 0;
    std::vector<Quat> prev;
    for (const auto& f : c->frames) {
        const auto want = Places(*c, f, exact);
        const auto got = Places(*c, f, RoundTrip32);
        const auto old = Places(*c, f, s16);
        std::vector<Quat> now(f.size());
        for (std::size_t i = 0; i < f.size(); ++i) {
            const Quat q{f[i][0], f[i][1], f[i][2], f[i][3]};
            now[i] = RoundTrip32(q);
            bone_deg = std::max(bone_deg, Degrees(ToD(q), ToD(now[i])));
            const auto dist = [&](const std::vector<std::array<double, 3>>& o) {
                const double dx = o[i][0] - want[i][0], dy = o[i][1] - want[i][1], dz = o[i][2] - want[i][2];
                return std::sqrt(dx * dx + dy * dy + dz * dz);
            };
            if (dist(got) > any_off) {
                any_off = dist(got);
                worst_bone = i;
            }
            if (HandOrFoot(c->names[i])) {
                limb_off = std::max(limb_off, dist(got));
                s16_limb_off = std::max(s16_limb_off, dist(old));
            }
            if (prev.size() == f.size()) {
                const Quat& p = prev[i];
                const float dot = p[0] * now[i][0] + p[1] * now[i][1] + p[2] * now[i][2] + p[3] * now[i][3];
                if (dot < 0.0f && std::fabs(p[3]) > 0.003f && std::fabs(now[i][3]) > 0.003f) ++flips_off_zero;
            }
        }
        prev = std::move(now);
    }
    MESSAGE("rot32 capture " << path << ": " << c->frames.size() << " poses x " << c->names.size() << " bones ("
                             << limbs << " hand/foot): worst bone " << bone_deg << " deg; worst hand/foot offset "
                             << limb_off << " units (s16 today " << s16_limb_off << "); worst of any bone " << any_off
                             << " at " << c->names[worst_bone] << "; sign flips off w ~ 0: " << flips_off_zero);
    CHECK(limbs > 0);
    CHECK(bone_deg < 0.2);
    CHECK(limb_off < 0.006);
    CHECK(flips_off_zero == 0);
}

// fix-players-choppy-0144: at 4+ watchers a pose carries ~60 of Link's ~120 moving bones, so a fast bone comes in
// every 2nd-4th pose. Fill held it between (drawn still for 2-4 intervals, then a jump: the 5-player log's "limbs:
// uneven 0.3-0.6, jumps 17-220/s"); now it is blended between the poses that carried it. Bone 1 goes in every pose,
// bone 2 (a limb's swing, 0.8 rad once a second: past idle-twitch's slow ramp) in every 3rd; 15 poses a second, each
// 120 ms old when it comes; drawn every 16 ms. Before: at the samples' delay (230 ms). After: blended by bone, at the
// delay that covers the bone's resend gap (338 ms); at 230 ms blending by bone alone is worse (checked).
TEST_CASE("pose: a fast bone left out of poses is drawn between its own sends, not held and jumped") {
    auto angle_of = [](const CoopPose::Quat& q) { return 2.0f * std::atan2(q[2], q[3]); };
    auto quat = [](float a) { return CoopPose::Quat{0.0f, 0.0f, std::sin(a / 2), std::cos(a / 2)}; };
    struct Out {
        float worst_step = 0.0f;   // the largest frame step of bone 2 (radians)
        float worst_error = 0.0f;  // the largest distance from where it really was at the shown time
        int held_then_jumped = 0;  // frames bone 2 moved after 3+ still frames
    };
    auto run = [&](bool tell_sent, std::uint64_t delay_ms) {
        CoopPose::Track t;
        const std::uint64_t interval = 66;
        const std::uint64_t start = 10'000;
        std::uint64_t made = start;
        int k = 0;
        Out o;
        std::optional<float> last;
        int still = 0;
        // Each pose comes 120 ms after it was made; a frame every 16 ms draws now - 230 ms.
        for (std::uint64_t now = start; now < start + 3'000; now += 16) {
            for (; made + 120 <= now; made += interval, ++k) {
                CoopPose::Pose p;
                p.skeleton = 7;
                // a limb's swing: 0.8 rad either way, once a second (a run's step)
                const float a = 0.8f * std::sin(6.2831853f * static_cast<float>(made - start) / 1000.0f);
                CoopPose::BonePose b1;
                b1.bone = 1;
                b1.rotation = quat(a);
                p.bones.push_back(b1);
                if (k % 3 == 0) {
                    CoopPose::BonePose b2;
                    b2.bone = 2;
                    b2.rotation = quat(a);
                    p.bones.push_back(b2);
                }
                if (tell_sent) {
                    t.Add(std::move(p), now, made);
                } else {
                    t.Push(t.Fill(std::move(p)), now, made);  // the old way: every bone of the filled pose counts
                }
            }
            if (now < start + 600) continue;  // settled
            const auto shown = t.At(now, delay_ms);
            REQUIRE(shown);
            REQUIRE(shown->bones.size() == 2);
            const float a = angle_of(*shown->bones[1].rotation);
            const float truth = 0.8f * std::sin(6.2831853f * static_cast<float>(now - delay_ms - start) / 1000.0f);
            o.worst_error = std::max(o.worst_error, std::fabs(a - truth));
            if (last) {
                const float step = std::fabs(a - *last);
                o.worst_step = std::max(o.worst_step, step);
                if (step < 1e-5f) {
                    ++still;
                } else {
                    if (still >= 3) ++o.held_then_jumped;
                    still = 0;
                }
            }
            last = a;
        }
        return o;
    };
    const Out before = run(false, 230);
    const Out after_230 = run(true, 230);
    // The delay the fix sets for this stream (ShowDelay: 90th percentile age 120 + the bone's resend gap 198 +
    // kPoseMarginUs 20).
    const Out after = run(true, 338);
    MESSAGE("same 230 ms delay, blended by bone: worst step " << after_230.worst_step << " rad, "
                                                              << after_230.held_then_jumped << " held-then-jumped");
    MESSAGE("bone sent every 3rd pose: worst frame step " << before.worst_step << " rad, " << before.held_then_jumped
                                                           << " held-then-jumped, worst error " << before.worst_error
                                                           << " rad -> " << after.worst_step << " rad, "
                                                           << after.held_then_jumped << ", " << after.worst_error << " rad");
    CHECK(before.held_then_jumped > 5);
    CHECK(after.held_then_jumped == 0);
    CHECK(after.worst_step < before.worst_step);
    CHECK(after.worst_error < before.worst_error);
}

// fix-players-choppy-0144 (review): the delay Presence sets for the stream Link's own picker makes (BonePicker, PlanFor):
// 300 bones, 120 of them swinging `swing` rad once a second, the rest breathing (0.02 rad every 4 s). Slow bones go
// every 100-500 ms (their change is under a packed step for long) and are eased by the track: they must not set the
// delay, or every session's players, and the enemies they own, are drawn later for bones that need none of it.
TEST_CASE("pose: only bones that really move set the show delay: a small or still session keeps the samples' aim") {
    auto delay_ms = [](std::size_t watchers, std::uint64_t age_us, float swing) {
        coop::presence::Presence p;
        coop::protocol::Welcome w;
        w.player_number = 1;
        p.on_welcome(w);
        coop::protocol::PlayerJoined join;
        join.player_number = 2;
        join.nickname = "Zelda";
        REQUIRE(p.on_joined(join));
        const CoopPose::StreamPlan plan = CoopPose::PlanFor(watchers);
        CoopPose::BonePicker picker;
        std::uint32_t seq = 0;
        for (std::uint64_t ms = 100'000; ms < 110'000; ms += plan.IntervalMs()) {
            const float t = static_cast<float>(ms - 100'000) / 1000.0f;
            coop::protocol::PlayerPose pose;
            for (std::uint16_t i = 0; i < 300; ++i) {
                const float breath = 0.02f * std::sin(1.5708f * t + 0.1f * i);
                const float a = i < 120 && swing > 0.0f ? swing * std::sin(6.2832f * t + 0.3f * i) : breath;
                coop::protocol::PoseBone b;
                b.bone = i;
                b.rotation = CoopPose::PackRot32({0.0f, 0.0f, std::sin(a / 2), std::cos(a / 2)});
                pose.bones.push_back(b);
            }
            pose.bones = picker.Pick(7, pose.bones, ms, plan.bytes - CoopPose::kPoseHeaderBytes);
            const std::uint64_t made = ms * 1000, now = made + age_us;
            coop::protocol::PlayerSample s;
            s.player_number = 2;
            s.position = coop::protocol::Vec3{0, 0, 0};
            s.time = {made, ++seq};
            p.on_sample(s);
            p.seen(2, made, now);
            pose.player_number = 2;
            pose.skeleton = 7;
            pose.time = {made, seq};
            p.seen_pose(2, pose, now);
            p.shown(2, now);
        }
        return p.show_delay_us(2) / 1000;
    };
    const auto lan_still = delay_ms(1, 5'000, 0.0f), lan_run = delay_ms(1, 5'000, 0.8f);
    const auto net_still = delay_ms(4, 120'000, 0.0f), net_run = delay_ms(4, 120'000, 0.8f);
    MESSAGE("delay ms: 2 players still " << lan_still << ", running " << lan_run << "; 5 players still " << net_still
                                          << ", running " << net_run);
    CHECK(lan_still <= 100);   // the samples' aim: 5 + 60, or presence's floor
    CHECK(lan_run <= 100);
    CHECK(net_still == 180);   // 120 + 60
    CHECK(net_run > 220);      // a bone in every 2nd-4th pose: its gap is covered
    CHECK(net_run <= 120 + 250 + 20);
    static_assert(coop::presence::ShowDelay::kFastRad == CoopPose::kRampRad);
    static_assert(coop::presence::ShowDelay::kFastUnit == CoopPose::kRampUnit);
}

TEST_CASE("pose: a late PLAYER_POSE (order-free) is not taken as the newest (design-sync-smoothness-0152 P2)") {
    CoopPose::SetLog({}, false);
    const std::uint32_t skel = CoopPose::SkeletonId(kBones, "Player_Adult");
    auto pose = [&](std::uint64_t sent, std::uint16_t bone) {
        coop::protocol::PlayerPose m;
        m.player_number = 9;
        m.skeleton = skel;
        m.time.server_time_us = sent;
        m.bones.push_back(coop::protocol::PoseBone{
            bone, 0, std::nullopt, std::array<std::int16_t, 3>{100, 0, 0}, std::nullopt});
        return m;
    };
    const std::uint64_t t0 = 7'000'000;
    CoopPose::Receive(pose(50'000'000, 2), t0);
    CoopPose::Receive(pose(49'950'000, 3), t0 + 100);  // sent 50 ms before the one taken: late, dropped
    CHECK(CoopPose::BonesHeard(9, skel, t0 + 50).empty());
    CoopPose::Receive(pose(50'000'000, 3), t0 + 200);  // the same stamp (another part of one send): taken
    CHECK(CoopPose::BonesHeard(9, skel, t0 + 150) == std::vector<std::uint16_t>{3});
    CoopPose::Receive(pose(40'000'000, 4), t0 + 300);  // 10 s back: the sender's clock set back, taken
    CHECK(CoopPose::BonesHeard(9, skel, t0 + 250) == std::vector<std::uint16_t>{4});
}

// fix-playable-npc-carry-0152 (owner, 0.15.2 rc4: "playable NPCs ... dont play at all like a link puppet. When you hold
// a player they are completely horizontal in your right hand"): a Character Select character's body takes its player's
// poses at the world build. Zelda (child) has 570 bones: over kMaxBones nothing was read, so nothing was ever sent.
namespace {

constexpr std::uint32_t kZelda = 570;

// `actor` wears a character's model: Link's model name, `count` bones, each at a rest place of its own (`seed`).
std::uint64_t MakeCharacter(FakeGuest& g, std::uint64_t actor, std::uint32_t count, float seed) {
    const std::uint64_t local = MakeActor(g, actor, "Player_Child", count);
    const std::uint64_t res = actor + 0x7000, fskl = actor + 0x100000, bones = actor + 0x110000;
    g.Map(fskl, 0x100);
    g.Map(bones, std::size_t{count} * 0x58);
    g.Put(res + 0x18, fskl);
    g.Put(fskl, std::array<char, 4>{'F', 'S', 'K', 'L'});
    g.Put(fskl + 0x10, bones);
    g.Put(fskl + 0x38, static_cast<std::uint16_t>(count));
    for (std::uint32_t i = 0; i < count; ++i) {
        g.Put(bones + 0x58 * i + 0x22, static_cast<std::uint16_t>(i == 0 ? 0xffff : i - 1));
        g.Put(bones + 0x58 * i + 0x4c, CoopPose::Vec3{seed, 0.0f, 0.01f * static_cast<float>(i)});
    }
    return local;
}

}  // namespace

TEST_CASE("character pose: a body of over 512 bones sends its pose, and the same character's body takes it") {
    FakeGuest g;
    const std::uint64_t player = 0x600000000, body = 0x700000000, other = 0x710000000;
    const std::uint64_t mine = MakeCharacter(g, player, kZelda, 0.1f);
    const std::uint64_t theirs = MakeCharacter(g, body, kZelda, 0.1f);
    const std::uint64_t others = MakeCharacter(g, other, kZelda, 0.2f);  // another character, as many bones
    MakePlayerChain(g, player);
    std::vector<std::string> lines;
    CoopPose::SetLog([&](const std::string& l) { lines.push_back(l); }, false);
    CoopPose::SetWorldWrap(true);
    const std::uint64_t t0 = 300'000;
    CoopPose::OnCalcFrame(g, kMain, {}, t0);  // the first read
    const float s = std::sqrt(0.5f);
    const CoopPose::Rows arm = CoopPose::QuatToRows({0, 0, s, s});
    for (const std::uint32_t bone : {400u, 540u}) {  // the raised arm, and a bone past the wire's
        for (int row = 0; row < 3; ++row) {
            g.Put(mine + bone * paddr::kLocalStride + 0x20 + row * 16,
                  CoopPose::Vec3{arm[row * 3], arm[row * 3 + 1], arm[row * 3 + 2]});
        }
    }
    g.Put(mine + 401 * paddr::kLocalStride + 0x50, CoopPose::Vec3{0.0f, 11.0f, 0.0f});  // past the wire's +-4
    CoopPose::OnCalcFrame(g, kMain, {}, t0 + 20);
    auto out = CoopPose::TakeOutgoing(5, t0 + 20);
    REQUIRE(out.size() == 1);
    CHECK(CoopPose::BoneCountOf(out[0].skeleton) > CoopPose::kMaxPieceBones);  // never taken for a held piece
    CHECK(out[0].skeleton != CoopPose::SkeletonId(kZelda, "Player_Child"));
    bool arm_sent = false;
    for (const auto& b : out[0].bones) {
        CHECK(b.bone < coop::protocol::kMaxPoseBones);
        if (b.bone == 400) arm_sent = b.rotation.has_value();
        if (b.bone == 401) CHECK_FALSE(b.translation.has_value());  // left out, not clamped
    }
    CHECK(arm_sent);
    out[0].player_number = 2;
    CoopPose::Receive(out[0], t0 + 20);
    const std::vector<std::pair<std::uint8_t, std::uint64_t>> bodies{{2, body}};
    CHECK_FALSE(CoopPose::Fits(2, t0 + 30));
    CoopPose::OnCalcFrame(g, kMain, bodies, t0 + 40);
    CoopPose::NoteBodies(g, bodies, t0 + 40);
    CHECK(CoopPose::Fits(2, t0 + 40));
    CHECK(CoopPose::Writes(2, t0 + 40));
    CoopPose::PublishPoses();
    CHECK(CoopPose::ApplyAtWorldBuild(g, body + 0x5000));
    CHECK(Near(g.Get<float>(theirs + 400 * paddr::kLocalStride + 0x24), -1.0f));  // the arm is up on the copy
    CHECK(Near(g.Get<float>(theirs + 540 * paddr::kLocalStride + 0x24), 0.0f));
    CHECK(std::count_if(lines.begin(), lines.end(), [](const std::string& l) {
              return l.find("takes its player's poses") != std::string::npos;
          }) == 1);

    // Another character with as many bones, and Link's model name too: refused, its own animation shows it.
    CoopPose::OnCalcFrame(g, kMain, {{2, other}}, t0 + 60);
    CoopPose::PublishPoses();
    CHECK_FALSE(CoopPose::ApplyAtWorldBuild(g, other + 0x5000));
    CHECK(Near(g.Get<float>(others + 400 * paddr::kLocalStride + 0x24), 0.0f));
    CoopPose::NoteBodies(g, {{2, other}}, t0 + 60 + CoopPose::kFreshMs / 2);
    CHECK_FALSE(CoopPose::Fits(2, t0 + 40 + CoopPose::kFreshMs));
    CHECK(lines.back().find("does not take its player's poses") != std::string::npos);

    // Another model at a freed one's address (the kept hash is not taken for it).
    CoopPose::NoteBodies(g, bodies, t0 + 600);
    CHECK(lines.back().find("does not take") == std::string::npos);
    MakeCharacter(g, body, kZelda, 0.2f);
    CoopPose::NoteBodies(g, bodies, t0 + 620);
    CHECK(lines.back().find("does not take its player's poses") != std::string::npos);
}

TEST_CASE("character pose: without the world build's wrap no character fits (its animation commands, as before)") {
    FakeGuest g;
    const std::uint64_t body = 0x700000000;
    MakeCharacter(g, body, 497, 0.1f);
    CoopPose::SetLog({}, false);
    CHECK_FALSE(CoopPose::CharacterPoseOn());
    CoopPose::NoteBodies(g, {{2, body}}, 1000);
    CHECK_FALSE(CoopPose::Fits(2, 1000));
}

TEST_CASE("character pose: Link's own skeleton ids are as they were") {
    FakeGuest g;
    for (const auto& [model, count] : {std::pair{"Player_Child", 309u}, std::pair{"Player_Adult", 327u}}) {
        const std::uint32_t id = CoopPose::SkeletonId(count, model);
        CHECK(CoopPose::BoneCountOf(id) == count);
        CHECK(CoopPose::LayoutSkeletonId(count, model, 0) == id);
    }
    CHECK(CoopPose::SkeletonId(570, "Player_Child") != CoopPose::SkeletonId(571, "Player_Child"));
    CHECK(CoopPose::BoneCountOf(CoopPose::SkeletonId(512, "Player_Child")) == 511);
}

TEST_CASE("character pose: a character whose poses fit is shown as Link is: its real Player in plain move, else its donor") {
    FakeGuest g;
    const std::uint64_t player = 0x600000000, body = 0x700000000;
    MakeCharacter(g, player, kZelda, 0.1f);
    MakeCharacter(g, body, kZelda, 0.1f);
    MakePlayerChain(g, player);
    CoopPose::SetLog({}, false);
    CoopPose::SetWorldWrap(true);
    CoopPuppet::PlannerSettings s;
    s.native_player = true;
    s.character_files = {{7, 5}};
    s.character_actors = {"CoopPuppet_Child_C005"};
    s.native_characters = {"CoopNative_Child_C005"};
    CoopPuppet::Planner p(s);
    std::vector<CoopPuppet::Remote> remotes(1);
    remotes[0].number = 2;
    remotes[0].young = true;
    remotes[0].scene = "Kokiri";
    remotes[0].character = 7;
    remotes[0].position = {10.0f, 0.0f, 10.0f};
    remotes[0].anim = CoopPuppet::Anim{"Wait"};
    remotes[0].drawn = std::uint8_t{1};  // the sword out: no plain move
    CoopPuppet::SetNativeAllowed(1u << 2);
    const auto parked = [&](std::uint64_t now, bool fits) {
        CoopPose::OnCalcFrame(g, kMain, {}, now);
        for (auto& m : CoopPose::TakeOutgoing(5, now)) {
            m.player_number = 2;
            CoopPose::Receive(m, now);
        }
        if (fits) CoopPose::NoteBodies(g, {{2, body}}, now);
        auto in = p.Plan(0x80000000, std::string("Kokiri"), CoopPuppet::Vec3{60.0f, 0, 10}, false, remotes, now);
        REQUIRE(in.targets.size() == 1);
        CHECK(in.targets[0].actor == "CoopNative_Child_C005");
        CHECK(in.targets[0].donor == "CoopPuppet_Child_C005");
        return in.targets[0].native_parked;
    };
    CHECK_FALSE(parked(400'000, false));  // their poses are of another body: as before
    CHECK(parked(400'100, true));         // of this one: the donor shows the action's pose
    remotes[0].anim = CoopPuppet::Anim{"LiftReady"};
    CHECK_FALSE(parked(400'200, true));   // holding: the real Player, whose Lifter holds
    CoopPuppet::SetNativeAllowed(0);
}
