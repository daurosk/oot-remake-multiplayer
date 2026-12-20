// Tests for the fairies (lichii/hook/coop_fairy.cpp): where a fairy goes
// beside its puppet, and how it trails.
#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <map>
#include <string>
#include <string_view>
#include <vector>

#include "coop/protocol/codec.hpp"
#include "coop_fairy.h"
#include "coop_pose.h"

namespace {

using CoopFairy::Follower;
using CoopFairy::Settings;
using CoopPuppet::Input;
using CoopPuppet::Target;

Settings Still() {
    Settings s;
    s.bob = 0.0f;
    s.circle = 0.0f;
    return s;
}

Input Puppets(std::uint8_t number, CoopPuppet::Vec3 at,
              CoopPuppet::Mat3 rot = {1, 0, 0, 0, 1, 0, 0, 0, 1}, std::string scene = "S") {
    Input in;
    in.main_base = 0x80000000;
    in.scene = std::move(scene);
    Target t;
    t.number = number;
    t.actor = "CoopPuppet_Child";
    t.position = at;
    t.rotation = rot;
    in.targets.push_back(t);
    return in;
}

} // namespace

TEST_CASE("fairy: hovers at the offset beside its puppet, as the fairy actor") {
    Follower f(Still());
    const auto out = f.Follow(Puppets(2, {10, 0, 5}), 1000);
    REQUIRE(out.targets.size() == 1);
    const auto& t = out.targets[0];
    CHECK(t.number == 2);
    CHECK(t.actor == "Dm_Npc_Navi");
    CHECK(out.scene == "S");
    CHECK(out.main_base == 0x80000000);
    const auto off = Still().offset;
    CHECK(t.position[0] == doctest::Approx(10 + off[0]));
    CHECK(t.position[1] == doctest::Approx(0 + off[1]));
    CHECK(t.position[2] == doctest::Approx(5 + off[2]));
}

TEST_CASE("fairy: row 316, each fairy wears her player's copy, else the neutral one, never the game's with copies") {
    Settings plain = Still();
    CHECK(CoopFairy::FairyActorFor(plain, 3) == "Dm_Npc_Navi");   // a pack without copies: the game's actor
    CHECK(CoopFairy::FairyActorFor(plain, std::nullopt) == "Dm_Npc_Navi");
    Settings s = Still();
    s.look_copies = 8;
    s.look_neutral = 9;
    CHECK(CoopFairy::FairyActorFor(s, 3) == "Dm_Npc_Navi_Look3");
    CHECK(CoopFairy::FairyActorFor(s, std::nullopt) == "Dm_Npc_Navi_Look9");   // not painted yet / no slot
    CHECK(CoopFairy::FairyActorFor(s, 0) == "Dm_Npc_Navi_Look9");
    CHECK(CoopFairy::FairyActorFor(s, 9) == "Dm_Npc_Navi_Look9");   // never a copy number past the slots'
    s.look_neutral = 0;   // a pack made before the neutral copy
    CHECK(CoopFairy::FairyActorFor(s, std::nullopt) == "Dm_Npc_Navi");
    s.look_neutral = 9;
    s.copy_of = [](std::uint8_t number) -> std::optional<std::size_t> {
        return number == 2 ? std::optional<std::size_t>(4) : std::nullopt;
    };
    Follower f(s);
    CHECK(f.Follow(Puppets(2, {0, 0, 0}), 0).targets.at(0).actor == "Dm_Npc_Navi_Look4");
    Follower g(s);
    CHECK(g.Follow(Puppets(1, {0, 0, 0}), 0).targets.at(0).actor == "Dm_Npc_Navi_Look9");
}

TEST_CASE("fairy: the offset turns with the puppet") {
    Follower f(Still());
    // Half a turn about y: x and z flip.
    const auto out = f.Follow(Puppets(1, {0, 0, 0}, {-1, 0, 0, 0, 1, 0, 0, 0, -1}), 0);
    const auto off = Still().offset;
    CHECK(out.targets[0].position[0] == doctest::Approx(-off[0]));
    CHECK(out.targets[0].position[1] == doctest::Approx(off[1]));
    CHECK(out.targets[0].position[2] == doctest::Approx(-off[2]));
    CHECK(out.targets[0].rotation[0] == doctest::Approx(-1));
}

TEST_CASE("fairy: trails a moving puppet, jumps when it is far") {
    Follower f(Still());
    f.Follow(Puppets(1, {0, 0, 0}), 0);
    // The puppet steps 1 unit; 100 ms later the fairy has closed part of it.
    auto out = f.Follow(Puppets(1, {1, 0, 0}), 100);
    const float x0 = Still().offset[0];
    const float x = out.targets[0].position[0];
    CHECK(x > x0 + 0.1f);
    CHECK(x < x0 + 1.0f);
    // A second later it is nearly there.
    out = f.Follow(Puppets(1, {1, 0, 0}), 1100);
    CHECK(std::abs(out.targets[0].position[0] - (x0 + 1)) < 0.1f);
    // A warp of 50 units: no flight across the map.
    out = f.Follow(Puppets(1, {51, 0, 0}), 1133);
    CHECK(out.targets[0].position[0] == doctest::Approx(x0 + 51));
}

TEST_CASE("fairy: a new scene or a returning player starts at the puppet") {
    Follower f(Still());
    f.Follow(Puppets(1, {0, 0, 0}), 0);
    auto out = f.Follow(Puppets(1, {2, 0, 0}, {1, 0, 0, 0, 1, 0, 0, 0, 1}, "T"), 33);
    CHECK(out.targets[0].position[0] == doctest::Approx(2 + Still().offset[0]));
    // Player 1 leaves for a frame and comes back elsewhere.
    Input none = Puppets(1, {0, 0, 0}, {1, 0, 0, 0, 1, 0, 0, 0, 1}, "T");
    none.targets.clear();
    CHECK(f.Follow(none, 66).targets.empty());
    out = f.Follow(Puppets(1, {3, 0, 0}, {1, 0, 0, 0, 1, 0, 0, 0, 1}, "T"), 99);
    CHECK(out.targets[0].position[0] == doctest::Approx(3 + Still().offset[0]));
}

TEST_CASE("fairy: bobs within its range") {
    Follower f;  // default bob and loop
    const auto& s = f.settings();
    Target p;
    p.position = {0, 0, 0};
    float lo = 1e9f, hi = -1e9f;
    for (int ms = 0; ms < 3000; ms += 50) {
        const auto g = f.Goal(p, static_cast<float>(ms) / 1000.0f, 1);
        lo = std::min(lo, g[1]);
        hi = std::max(hi, g[1]);
        CHECK(std::abs(g[0] - s.offset[0]) <= s.circle + 1e-4f);
        CHECK(std::abs(g[2] - s.offset[2]) <= s.circle + 1e-4f);
    }
    CHECK(hi - lo > s.bob);
    CHECK(hi <= s.offset[1] + s.bob + 1e-4f);
    CHECK(lo >= s.offset[1] - s.bob - 1e-4f);
}


TEST_CASE("an adult puppet's fairy sits higher, by its shoulder") {
    Follower f(Still());
    Target child;
    child.actor = "CoopPuppet_Child";
    Target adult = child;
    adult.actor = "CoopPuppet_Adult";
    const auto c = f.Goal(child, 0.0f, 1);
    const auto a = f.Goal(adult, 0.0f, 1);
    CHECK(c[1] == doctest::Approx(1.05f));
    CHECK(a[1] == doctest::Approx(1.05f * Settings{}.adult_scale));
    CHECK(a[0] > c[0]);
}

TEST_CASE("a call (/here): the caller's Navi flies up over their head for call_ms, then back by the shoulder") {
    Settings s = Still();
    s.call_bob = 0.0f;
    Follower f(s);
    const std::uint64_t t0 = 10000;
    Input in = Puppets(2, {0, 0, 0});
    CHECK(f.Follow(in, t0).targets[0].position[1] == doctest::Approx(s.offset[1]));   // by the shoulder
    f.Call(2, t0);
    CHECK(f.Calling(2, t0));
    CHECK_FALSE(f.Calling(3, t0));   // only the caller's
    CHECK(f.Calling(2, t0 + s.call_ms - 1));
    CHECK_FALSE(f.Calling(2, t0 + s.call_ms));
    // Over the head, centred, well above the shoulder spot; flown there smoothly, not snapped.
    Target p;
    const auto up = f.Goal(p, 0.0f, 2, true);
    CHECK(up[1] == doctest::Approx(s.call_offset[1]));
    CHECK(up[1] > s.offset[1] + 0.8f);
    CHECK(up[0] == doctest::Approx(0.0f));
    const float first = f.Follow(in, t0 + 50).targets[0].position[1];
    CHECK(first > s.offset[1]);
    CHECK(first < s.call_offset[1]);
    float y = first;
    for (std::uint64_t ms = t0 + 100; ms < t0 + 2000; ms += 50) y = f.Follow(in, ms).targets[0].position[1];
    CHECK(y == doctest::Approx(s.call_offset[1]).epsilon(0.02));
    // The call over: back by the shoulder.
    for (std::uint64_t ms = t0 + s.call_ms; ms < t0 + s.call_ms + 3000; ms += 50) {
        y = f.Follow(in, ms).targets[0].position[1];
    }
    CHECK(y == doctest::Approx(s.offset[1]).epsilon(0.02));
    CHECK_FALSE(f.Calling(2, t0 + s.call_ms + 3000));
    // A new call restarts it.
    f.Call(2, t0 + 9000);
    CHECK(f.Calling(2, t0 + 9000 + s.call_ms - 1));
}

TEST_CASE("an adult caller's Navi hovers higher over the head") {
    Follower f(Still());
    Target child;
    child.actor = "CoopPuppet_Child";
    Target adult = child;
    adult.actor = "CoopPuppet_Adult";
    const auto c = f.Goal(child, 0.0f, 1, true);
    const auto a = f.Goal(adult, 0.0f, 1, true);
    CHECK(a[1] > c[1]);
}

// The wing beat: finding the local Navi on the actor list and copying her
// skeleton onto each fairy.
namespace {

class WingGuest : public CoopPuppet::Guest {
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

namespace fa = CoopFairy::addr;
namespace pa = CoopPose::addr;
constexpr std::uint64_t kMain = 0x80000000;
constexpr std::uint32_t kBones = 4;

// A named, present actor with a kBones skeleton; returns its local array.
std::uint64_t MakeActor(WingGuest& g, std::uint64_t actor, std::string_view name) {
    const std::uint64_t parts = actor + 0x1000, first = actor + 0x2000, second = actor + 0x3000,
                        holder = actor + 0x4000, skel = actor + 0x5000, local = actor + 0x6000,
                        res = actor + 0x7000, text = actor + 0x8000;
    for (std::uint64_t at : {actor, parts, first, second, holder, skel, res, text}) g.Map(at, 0x600);
    g.Map(local, kBones * pa::kLocalStride);
    g.Put(actor + fa::kActorState, fa::kStatePresent);
    g.Put(actor + fa::kActorName, text);
    REQUIRE(g.Write(text, name.data(), name.size()));
    g.Put(actor + pa::kSkeletonPath[0], parts);
    g.Put(parts + pa::kSkeletonPath[1], first);
    g.Put(first + pa::kSkeletonPath[2], second);
    g.Put(second + pa::kSkeletonPath[3], holder);
    g.Put(holder + pa::kSkeletonPath[4], skel);
    g.Put(holder + pa::kModelResource, res);
    g.Put(res, std::array<char, 4>{'F', 'M', 'D', 'L'});
    g.Put(skel + pa::kBoneCount, static_cast<std::uint16_t>(kBones));
    g.Put(skel + pa::kLocalArray, local);
    return local;
}

// The actor list: a ring through each actor's node, in order.
void MakeList(WingGuest& g, const std::vector<std::uint64_t>& actors) {
    const std::uint64_t manager = 0x500000000, lists = manager + 0x1000;
    g.Map(kMain + 0x4e91000, 0x1000);
    g.Map(manager, 0x400);
    g.Map(lists, 0x1000);
    g.Put(kMain + fa::kManagerPtr, manager);
    g.Put(manager + fa::kLists, lists);
    const std::uint64_t head = lists + fa::kListHead;
    std::uint64_t prev = head;
    for (const std::uint64_t a : actors) {
        const std::uint64_t node = a + fa::kActorNode;
        g.Put(prev, node);
        g.Put(node + fa::kNodeOwner, a);
        prev = node;
    }
    g.Put(prev, head);
}

} // namespace

TEST_CASE("fairy: FindActor walks the list for a present actor by name") {
    WingGuest g;
    const std::uint64_t link = 0x600000000, navi = 0x700000000, fairy = 0x900000000;
    MakeActor(g, link, "Player_Child");
    MakeActor(g, fairy, "Dm_Npc_Navi");
    MakeActor(g, navi, "Npc_Navi");
    MakeList(g, {link, fairy, navi});
    CHECK(CoopFairy::FindActor(g, kMain, "Npc_Navi") == navi);
    CHECK(CoopFairy::FindActor(g, kMain, "Dm_Npc_Navi") == fairy);
    CHECK(CoopFairy::FindActor(g, kMain, "Npc_Nav") == 0);  // a prefix is not the name
    g.Put(navi + fa::kActorState, std::uint32_t{2});          // not present
    CHECK(CoopFairy::FindActor(g, kMain, "Npc_Navi") == 0);
    CHECK(CoopFairy::FindActor(g, 0, "Npc_Navi") == 0);
}

TEST_CASE("fairy: Wings copies the local Navi's pose onto every fairy each frame") {
    WingGuest g;
    const std::uint64_t navi = 0x700000000, f1 = 0x900000000, f2 = 0xa00000000;
    const std::uint64_t from = MakeActor(g, navi, "Npc_Navi");
    const std::uint64_t to1 = MakeActor(g, f1, "Dm_Npc_Navi");
    const std::uint64_t to2 = MakeActor(g, f2, "Dm_Npc_Navi");
    MakeList(g, {f1, f2, navi});
    std::vector<std::string> lines;
    CoopFairy::Wings wings("Npc_Navi", [&](const std::string& l) { lines.push_back(l); });

    // A wing bone turns: each frame's pose reaches both fairies.
    for (int frame = 0; frame < 3; ++frame) {
        const float angle = 0.1f * static_cast<float>(frame + 1);
        g.Put(from + 2 * pa::kLocalStride + 0x24, angle);
        wings.Frame(g, kMain, {{1, f1}, {2, f2}}, 1000 + 16 * frame);
        CHECK(g.Get<float>(to1 + 2 * pa::kLocalStride + 0x24) == angle);
        CHECK(g.Get<float>(to2 + 2 * pa::kLocalStride + 0x24) == angle);
    }
    CHECK(wings.navi() == navi);
    CHECK(wings.copies() == 6);
    // One "copying" line and one per fairy, not one per frame.
    CHECK(lines.size() == 3);

    // Navi gone (a scene change): no copy, a line, and a search again later.
    g.Put(navi + fa::kActorState, std::uint32_t{0});
    wings.Frame(g, kMain, {{1, f1}, {2, f2}}, 2000);
    CHECK(wings.navi() == 0);
    CHECK(wings.copies() == 6);
    g.Put(navi + fa::kActorState, fa::kStatePresent);
    wings.Frame(g, kMain, {{1, f1}, {2, f2}}, 2100);  // searched at 2000: too soon
    CHECK(wings.navi() == 0);
    wings.Frame(g, kMain, {{1, f1}, {2, f2}}, 2600);
    CHECK(wings.navi() == navi);
    CHECK(wings.copies() == 8);
}

namespace {

// The scene module's chain down to the local player (as pose_test's MakePlayerChain), away from MakeList's pages.
void MakePlayerChain(WingGuest& g, std::uint64_t actor) {
    const std::uint64_t scene = 0x510000000, table = scene + 0x1000, array = scene + 0x2000,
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

const coop::protocol::PlayerPose* NaviPoseIn(const std::vector<coop::protocol::PlayerPose>& out) {
    for (const auto& m : out) {
        if (m.skeleton == CoopPose::NaviSkeletonId(kBones)) return &m;
    }
    return nullptr;
}

}  // namespace

TEST_CASE("fairy: our own Navi goes to the others as a pose of her own id, every bone, while out (row 316)") {
    WingGuest g;
    const std::uint64_t link = 0x600000000, navi = 0x700000000;
    MakeActor(g, link, "Player_Child");
    const std::uint64_t from = MakeActor(g, navi, "Npc_Navi");
    MakeList(g, {link, navi});
    MakePlayerChain(g, link);
    CoopPose::SetLog({}, false);
    CHECK(CoopPose::NaviSkeletonId(kBones) != CoopPose::SkeletonId(kBones, "Dm_Npc_Navi"));
    CHECK(CoopPose::BoneCountOf(CoopPose::NaviSkeletonId(22)) == 22);  // her 22 bones (game log: wings copied 22)

    const std::uint64_t t = 70'000'000;
    g.Put(from + 2 * pa::kLocalStride + 0x50, CoopPose::Vec3{0.0f, 0.25f, 0.0f});
    CoopPose::OnCalcFrame(g, kMain, {}, t);
    const auto out = CoopPose::TakeOutgoing(5, t);
    const auto* m = NaviPoseIn(out);
    REQUIRE(m != nullptr);
    CHECK(m->bones.size() == kBones);
    REQUIRE(m->bones[2].translation);
    CHECK(CoopPose::UnpackUnit(*m->bones[2].translation)[1] == doctest::Approx(0.25f).epsilon(0.001));

    // Not out (put away, state 2): not sent.
    g.Put(navi + fa::kActorState, std::uint32_t{2});
    CoopPose::OnCalcFrame(g, kMain, {}, t + 1000);
    CHECK(NaviPoseIn(CoopPose::TakeOutgoing(5, t + 1000)) == nullptr);
    // Another actor at her address (a load): found again by name, not taken as her.
    g.Put(navi + fa::kActorState, fa::kStatePresent);
    REQUIRE(g.Write(navi + 0x8000, "Npc_Fake", 9));
    CoopPose::OnCalcFrame(g, kMain, {}, t + 2000);
    CHECK(NaviPoseIn(CoopPose::TakeOutgoing(5, t + 2000)) == nullptr);
}

TEST_CASE("fairy: each fairy shows her own player's Navi pose, the local Navi's beat until one comes (row 316)") {
    WingGuest g;
    const std::uint64_t navi = 0x700000000, f1 = 0x900000000, f2 = 0xa00000000;
    const std::uint64_t from = MakeActor(g, navi, "Npc_Navi");
    const std::uint64_t to1 = MakeActor(g, f1, "Dm_Npc_Navi");
    const std::uint64_t to2 = MakeActor(g, f2, "Dm_Npc_Navi_Look3");
    MakeList(g, {f1, f2, navi});
    CoopPose::SetLog({}, false);
    std::vector<std::string> lines;
    CoopFairy::Wings wings("Npc_Navi", [&](const std::string& l) { lines.push_back(l); });
    const std::uint64_t t = 80'000'000;

    // P5's game sent its Navi's pose (bone 2 raised); P6's did not (an older build).
    coop::protocol::PlayerPose m;
    m.player_number = 5;
    m.skeleton = CoopPose::NaviSkeletonId(kBones);
    coop::protocol::PoseBone b;
    b.bone = 2;
    b.translation = CoopPose::PackUnit({0.0f, 0.5f, 0.0f});
    m.bones = {b};
    CoopPose::Receive(m, t);
    g.Put(from + 2 * pa::kLocalStride + 0x54, 0.125f);  // our own Navi's beat
    wings.Frame(g, kMain, {{5, f1}, {6, f2}}, t + 16);
    CHECK(g.Get<float>(to1 + 2 * pa::kLocalStride + 0x54) == doctest::Approx(0.5f).epsilon(0.001));
    CHECK(g.Get<float>(to2 + 2 * pa::kLocalStride + 0x54) == 0.125f);
    CHECK(wings.theirs() == 1);
    CHECK(wings.copies() == 1);
    CHECK(std::count_if(lines.begin(), lines.end(), [](const std::string& l) {
              return l.find("in P5's own Navi pose") != std::string::npos;
          }) == 1);

    // Her pose is not taken by another player's fairy.
    wings.Frame(g, kMain, {{6, f1}}, t + 32);
    CHECK(g.Get<float>(to1 + 2 * pa::kLocalStride + 0x54) == 0.125f);

    // P5's stream stops (their Navi put away, a load): after kFreshMs the local beat again, never held for ever.
    wings.Frame(g, kMain, {{5, f1}}, t + 48);
    CHECK(g.Get<float>(to1 + 2 * pa::kLocalStride + 0x54) == doctest::Approx(0.5f).epsilon(0.001));
    wings.Frame(g, kMain, {{5, f1}}, t + CoopPose::kFreshMs + 16);
    CHECK(g.Get<float>(to1 + 2 * pa::kLocalStride + 0x54) == 0.125f);
}

TEST_CASE("fairy: hidden, held or shown with her puppet") {
    Follower f(Still());
    for (const auto show : {CoopPuppet::Show::hide, CoopPuppet::Show::hold, CoopPuppet::Show::show}) {
        Input in = Puppets(2, {10, 0, 5});
        in.targets[0].show = show;
        in.targets[0].why = "why";
        const auto out = f.Follow(in, 1000);
        REQUIRE(out.targets.size() == 1);
        CHECK(out.targets[0].show == show);
        CHECK(std::string(out.targets[0].why) == "why");
    }
}

TEST_CASE("fairy: carries her puppet's wait for the drawing (issue 93)") {
    Follower f(Still());
    Input in = Puppets(1, {0, 0, 0});
    in.camera = true;
    in.drawn_since_ms = 1234;
    in.settle_ms = 1000;
    const auto out = f.Follow(in, 2000);
    CHECK(out.camera);
    CHECK(out.drawn_since_ms == 1234);
    CHECK(out.settle_ms == 1000);
}

TEST_CASE("fairy: parked while her puppet is not live, placed from the puppet (issue 145)") {
    Follower f(Still());
    Input in = Puppets(1, {10, 0, 5});
    // Puppet 1 is still being made (or refused, or gone): no bit.
    auto out = f.Follow(in, 1000, 0u);
    REQUIRE(out.targets.size() == 1);
    CHECK(out.targets[0].show == CoopPuppet::Show::hide);
    CHECK(std::string(out.targets[0].why) == "her puppet is not shown");
    // Still placed from the puppet's spot (the director parks her under it).
    CHECK(out.targets[0].position[0] == doctest::Approx(10 + Still().offset[0]));
    // Another player's puppet is live, not hers.
    out = f.Follow(in, 1033, 1u << 2);
    CHECK(out.targets[0].show == CoopPuppet::Show::hide);
    // Her puppet is live: she shows.
    out = f.Follow(in, 1066, 1u << 1);
    CHECK(out.targets[0].show == CoopPuppet::Show::show);
    // A puppet hidden by the plan keeps its own reason.
    in.targets[0].show = CoopPuppet::Show::hide;
    in.targets[0].why = "our cutscene";
    out = f.Follow(in, 1100, 0u);
    CHECK(out.targets[0].show == CoopPuppet::Show::hide);
    CHECK(std::string(out.targets[0].why) == "our cutscene");
    // Held with a live puppet: held.
    in.targets[0].show = CoopPuppet::Show::hold;
    out = f.Follow(in, 1133, 1u << 1);
    CHECK(out.targets[0].show == CoopPuppet::Show::hold);
}

namespace {

// A synthetic dungeon "D": room 0 around the origin, room 3 up and 40 units
// west, rooms 5 and 6 side by side 5 units apart.
CoopRooms::Table Dungeon() {
    return CoopRooms::Table(std::vector<CoopRooms::Point>{
        {"D", 0, 0.0f, 100.0f, 0.0f},
        {"D", 0, 5.0f, 100.0f, 5.0f},
        {"D", 3, -40.0f, 120.0f, 0.0f},
        {"D", 3, -25.0f, 120.0f, 0.0f},
        {"D", 5, 0.0f, 80.0f, 30.0f},
        {"D", 6, -5.0f, 80.0f, 30.0f},
    });
}

}  // namespace

TEST_CASE("fairy (row 469): a player whose copy will not come here keeps her out at their place") {
    Follower f(Still());
    Input in = Puppets(1, {10, 0, 5});
    // coop_fairy.cpp passes LivePuppets() | NoCopyPuppets(): the live bit clear, the no-copy bit set.
    const std::uint32_t live = 0u;
    const std::uint32_t no_copy = 1u << 1;
    auto out = f.Follow(in, 1000, live | no_copy);
    REQUIRE(out.targets.size() == 1);
    CHECK(out.targets[0].show == CoopPuppet::Show::show);
    CHECK(out.targets[0].position[0] == doctest::Approx(10 + Still().offset[0]));
    // Without it (a create still coming): parked, as issue 145 (a Follower that never saw her out).
    Follower g(Still());
    CHECK(g.Follow(in, 1000, live).targets[0].show == CoopPuppet::Show::hide);
}

TEST_CASE("fairy: only in our room of a dungeon (issue 145)") {
    std::vector<std::string> lines;
    Follower f(Still(), Dungeon(), [&](const std::string& l) { lines.push_back(l); });
    const CoopPuppet::Vec3 ours{0.0f, 100.0f, 2.0f};  // room 0
    // A in room 3, about 40 units off: her Navi is parked, placed from A's
    // puppet, and the log names both rooms.
    Input in = Puppets(1, {-40.0f, 120.0f, 0.0f}, {1, 0, 0, 0, 1, 0, 0, 0, 1}, "D");
    auto out = f.Follow(in, 1000, ~0u, ours);
    REQUIRE(out.targets.size() == 1);
    CHECK(out.targets[0].show == CoopPuppet::Show::hide);
    CHECK(std::string(out.targets[0].why) == "her player is in another room");
    CHECK(out.targets[0].position[0] == doctest::Approx(-40.0f + Still().offset[0]));
    REQUIRE(lines.size() == 1);
    CHECK(lines[0] == "rooms: P1 in room 3, we in room 0: Navi parked");
    f.Follow(in, 1016, ~0u, ours);
    CHECK(lines.size() == 1);  // once, not each frame
    // Both in room 3, 15 units apart (more than room_near): shown.
    in.targets[0].position = {-40.0f, 120.0f, 0.0f};
    out = f.Follow(in, 1033, ~0u, CoopPuppet::Vec3{-25.0f, 120.0f, 0.0f});
    CHECK(out.targets[0].show == CoopPuppet::Show::show);
    REQUIRE(lines.size() == 2);
    CHECK(lines[1] == "rooms: P1 in room 3, we in room 3: no longer parked for the room");
    // Without our position, with the rule off, or with no table: no rule.
    CHECK(f.Follow(in, 1066).targets[0].show == CoopPuppet::Show::show);
    Settings off = Still();
    off.rooms = false;
    Follower g(off, Dungeon());
    CHECK(g.Follow(in, 1066, ~0u, ours).targets[0].show == CoopPuppet::Show::show);
    Follower none(Still());
    CHECK(none.Follow(in, 1066, ~0u, ours).targets[0].show == CoopPuppet::Show::show);
    // A scene with no rooms in the table (a field): shown at any distance.
    Input field = Puppets(1, {40.0f, 0.0f, 0.0f}, {1, 0, 0, 0, 1, 0, 0, 0, 1}, "Field");
    CHECK(f.Follow(field, 1100, ~0u, CoopPuppet::Vec3{0, 0, 0}).targets[0].show ==
          CoopPuppet::Show::show);
    // Back in D: a plan's own hide and the not-live park keep their reasons.
    in.targets[0].show = CoopPuppet::Show::hide;
    in.targets[0].why = "our cutscene";
    out = f.Follow(in, 1133, ~0u, ours);
    CHECK(std::string(out.targets[0].why) == "our cutscene");
    in.targets[0].show = CoopPuppet::Show::show;
    out = f.Follow(in, 1166, 0u, ours);
    CHECK(std::string(out.targets[0].why) == "her puppet is not shown");
}

TEST_CASE("fairy: her player's body made again keeps her out, not blinking (row 395)") {
    Follower f(Still());
    Input in = Puppets(1, {10, 0, 5});
    CHECK(f.Follow(in, 1000, 1u << 1).targets.at(0).show == CoopPuppet::Show::show);
    // The stand-in deleted and made anew (the owner's rc4 log: ~170 ms with no live body): she stays out.
    auto out = f.Follow(in, 1033, 0u);
    CHECK(out.targets.at(0).show == CoopPuppet::Show::show);
    CHECK(f.Follow(in, 1200, 0u).targets.at(0).show == CoopPuppet::Show::show);
    CHECK(f.Follow(in, 1233, 1u << 1).targets.at(0).show == CoopPuppet::Show::show);
    // No body back within the hold: parked as before (issue 145).
    CHECK(f.Follow(in, 2233, 0u).targets.at(0).show == CoopPuppet::Show::show);
    out = f.Follow(in, 2234, 0u);
    CHECK(out.targets.at(0).show == CoopPuppet::Show::hide);
    CHECK(std::string(out.targets.at(0).why) == "her puppet is not shown");
    // A plan's hide ends the hold: wanted shown again with no live body, she is parked at once.
    CHECK(f.Follow(in, 2300, 1u << 1).targets.at(0).show == CoopPuppet::Show::show);
    in.targets[0].show = CoopPuppet::Show::hide;
    in.targets[0].why = "our cutscene";
    f.Follow(in, 2333, 1u << 1);
    in.targets[0].show = CoopPuppet::Show::show;
    CHECK(f.Follow(in, 2366, 0u).targets.at(0).show == CoopPuppet::Show::hide);
    // Never live yet (a fairy made before her player's body): no hold.
    Follower g(Still());
    CHECK(g.Follow(in, 1000, 0u).targets.at(0).show == CoopPuppet::Show::hide);
}

TEST_CASE("fairy: a player's room is tracked while ours is not known") {
    Follower f(Still(), Dungeon());
    // Our spot is not known (far from every placement) while A walks from
    // room 0 into room 3; once ours is known again, A is in room 3 at once.
    Input in = Puppets(1, {0.0f, 100.0f, 0.0f}, {1, 0, 0, 0, 1, 0, 0, 0, 1}, "D");
    const CoopPuppet::Vec3 lost{200.0f, 0.0f, 200.0f};
    f.Follow(in, 1000, ~0u, lost);
    in.targets[0].position = {-40.0f, 120.0f, 0.0f};
    f.Follow(in, 1033, ~0u, lost);
    const auto out = f.Follow(in, 1066, ~0u, CoopPuppet::Vec3{0.0f, 100.0f, 2.0f});
    CHECK(out.targets[0].show == CoopPuppet::Show::hide);
}

TEST_CASE("fairy: another room but within room_near of us is shown (a doorway)") {
    const CoopPuppet::Vec3 ours{0.0f, 80.0f, 30.0f};  // room 5
    Input in = Puppets(1, {-5.0f, 80.0f, 30.0f}, {1, 0, 0, 0, 1, 0, 0, 0, 1}, "D");  // room 6
    Follower loose(Still(), Dungeon());
    CHECK(loose.Follow(in, 1000, ~0u, ours).targets[0].show == CoopPuppet::Show::show);
    Settings s = Still();
    s.room_near = 0.0f;
    Follower strict(s, Dungeon());
    CHECK(strict.Follow(in, 1000, ~0u, ours).targets[0].show == CoopPuppet::Show::hide);
}

// ---------------------------------------------------------------- row 316: NAVI_SAMPLE

namespace {
namespace proto = coop::protocol;
using CoopFairy::NaviSamples;
using CoopFairy::NaviSeen;
using CoopFairy::NaviSender;

proto::NaviSample Sampled(std::uint8_t number, CoopPuppet::Vec3 offset,
                          proto::Quat turn = {0.0f, 0.0f, 0.0f, 1.0f}) {
    return proto::NaviSample{number, proto::kNaviShown, offset, turn};
}
}  // namespace

TEST_CASE("navi sample: the fairy sits where her player's game has her, turned with the puppet (row 316)") {
    Follower f;  // the real settings: bob and circle on, which a sampled place never gets
    const std::map<std::uint8_t, proto::NaviSample> navis{{2, Sampled(2, {0.5f, 1.2f, -0.4f})}};
    auto out = f.Follow(Puppets(2, {10, 0, 5}), 1000, ~0u, std::nullopt, navis);
    REQUIRE(out.targets.size() == 1);
    CHECK(out.targets[0].position[0] == doctest::Approx(10.5f));
    CHECK(out.targets[0].position[1] == doctest::Approx(1.2f));
    CHECK(out.targets[0].position[2] == doctest::Approx(4.6f));
    CHECK(out.targets[0].show == CoopPuppet::Show::show);
    // Half a turn about y: the offset turns with the puppet, and so does she.
    out = f.Follow(Puppets(2, {10, 0, 5}, {-1, 0, 0, 0, 1, 0, 0, 0, -1}), 1500, ~0u, std::nullopt, navis);
    CHECK(out.targets[0].position[0] == doctest::Approx(9.5f));
    CHECK(out.targets[0].position[1] == doctest::Approx(1.2f));
    CHECK(out.targets[0].position[2] == doctest::Approx(5.4f));
    CHECK(out.targets[0].rotation[0] == doctest::Approx(-1.0f));
    CHECK(out.targets[0].rotation[8] == doctest::Approx(-1.0f));
    // No trailing on top of hers: a moved puppet has her at once where its game has her.
    out = f.Follow(Puppets(2, {13, 0, 5}), 1533, ~0u, std::nullopt, navis);
    CHECK(out.targets[0].position[0] == doctest::Approx(13.5f));
}

TEST_CASE("navi sample: her turn is the puppet's turned by the sample's") {
    // A quarter turn about y for her, relative to her Link; the puppet unturned: hers exactly.
    const float h = std::sqrt(0.5f);
    const auto m = Sampled(1, {0, 1, 0}, {0.0f, h, 0.0f, h});
    Target p;
    const auto r = Follower::SampledTurn(p, m);
    CHECK(r[0] == doctest::Approx(0.0f).epsilon(1e-5));
    CHECK(r[2] == doctest::Approx(1.0f));
    CHECK(r[6] == doctest::Approx(-1.0f));
    // The puppet half turned: both turns, three quarters.
    p.rotation = {-1, 0, 0, 0, 1, 0, 0, 0, -1};
    const auto r2 = Follower::SampledTurn(p, m);
    CHECK(r2[2] == doctest::Approx(-1.0f));
    CHECK(r2[6] == doctest::Approx(1.0f));
}

TEST_CASE("navi sample: an adult's fairy gets no shoulder scale, only her own place") {
    Follower f;
    Input in = Puppets(3, {0, 0, 0});
    in.targets[0].actor = "CoopPuppet_Adult";
    const auto out = f.Follow(in, 1000, ~0u, std::nullopt, {{3, Sampled(3, {0.3f, 1.6f, 0.2f})}});
    CHECK(out.targets[0].position[0] == doctest::Approx(0.3f));
    CHECK(out.targets[0].position[1] == doctest::Approx(1.6f));
    CHECK(out.targets[0].position[2] == doctest::Approx(0.2f));
}

TEST_CASE("navi sample: their Navi not out parks ours of them, her puppet's own hide still wins") {
    Follower f(Still());
    const std::map<std::uint8_t, proto::NaviSample> hidden{{2, proto::NaviSample{2, 0, {}, {0, 0, 0, 1}}}};
    auto out = f.Follow(Puppets(2, {10, 0, 5}), 1000, ~0u, std::nullopt, hidden);
    CHECK(out.targets[0].show == CoopPuppet::Show::hide);
    CHECK(std::string(out.targets[0].why) == "her player's Navi is not out");
    Input in = Puppets(2, {10, 0, 5});
    in.targets[0].show = CoopPuppet::Show::hide;
    in.targets[0].why = "our cutscene";
    out = f.Follow(in, 1100, ~0u, std::nullopt, hidden);
    CHECK(std::string(out.targets[0].why) == "our cutscene");
    // Out again: shown at her place.
    out = f.Follow(Puppets(2, {10, 0, 5}), 1200, ~0u, std::nullopt, {{2, Sampled(2, {0, 1, 0})}});
    CHECK(out.targets[0].show == CoopPuppet::Show::show);
    CHECK(out.targets[0].position[1] == doctest::Approx(1.0f));
}

TEST_CASE("navi sample: no sample (an older build) is the shoulder place, said nothing about, then each change logged") {
    std::vector<std::string> lines;
    Follower f(Still(), {}, [&](const std::string& l) { lines.push_back(l); });
    auto out = f.Follow(Puppets(2, {10, 0, 5}), 1000);
    CHECK(out.targets[0].position[0] == doctest::Approx(10 + Still().offset[0]));
    f.Follow(Puppets(2, {10, 0, 5}), 1033);
    CHECK(lines.empty());  // never sent one: as before, no new line in the older fairy logs
    f.Follow(Puppets(2, {10, 0, 5}), 1066, ~0u, std::nullopt, {{2, Sampled(2, {0, 1, 0})}});
    f.Follow(Puppets(2, {10, 0, 5}), 1100, ~0u, std::nullopt, {{2, Sampled(2, {0, 1, 0})}});
    REQUIRE(lines.size() == 1);
    CHECK(lines[0].find("P2's Navi placed from their game") != std::string::npos);
    f.Follow(Puppets(2, {10, 0, 5}), 1800);  // her samples stale
    f.Follow(Puppets(2, {10, 0, 5}), 1833);
    REQUIRE(lines.size() == 2);
    CHECK(lines[1].find("no fresh NAVI_SAMPLE from P2") != std::string::npos);
}

TEST_CASE("navi sample: a call still flies her up over their head") {
    Settings s = Still();
    s.call_bob = 0.0f;
    Follower f(s);
    f.Call(2, 1000);
    float y = 0.0f;
    for (std::uint64_t ms = 1000; ms < 3000; ms += 50) {
        y = f.Follow(Puppets(2, {0, 0, 0}), ms, ~0u, std::nullopt, {{2, Sampled(2, {0.4f, 0.9f, 0})}})
                .targets[0].position[1];
    }
    CHECK(y == doctest::Approx(s.call_offset[1]).epsilon(0.02));
}

// design-navi-target phase 2: a Navi locked on a player sits over that player's body as shown here.
TEST_CASE("navi state: a fairy over the player her Navi is locked on, back to her sample place when let go") {
    std::vector<std::string> lines;
    Follower f(Still(), {}, [&](const std::string& l) { lines.push_back(l); });
    const std::map<std::uint8_t, proto::NaviSample> navis{{2, Sampled(2, {0.5f, 1.2f, -0.4f})}};
    // P2's puppet at (10, 0, 5); their Navi is on a player whose body is at (30, 0, 5): she sits 1.8 m over it.
    Follower::OnPlayer over{{2, {3, CoopPuppet::Vec3{30.0f, 1.8f, 5.0f}}}};
    auto out = f.Follow(Puppets(2, {10, 0, 5}), 1000, ~0u, std::nullopt, navis, over);
    REQUIRE(out.targets.size() == 1);
    // 20 m from her sampled place: past `snap`, so she is there at once (no fairy dragged across the field).
    CHECK(out.targets[0].position[0] == doctest::Approx(30.0f));
    CHECK(out.targets[0].position[1] == doctest::Approx(1.8f));
    CHECK(out.targets[0].show == CoopPuppet::Show::show);
    REQUIRE_FALSE(lines.empty());
    CHECK(lines.back().find("P2's Navi over P3's head") != std::string::npos);
    // The target runs on 1 m: she closes on the new place at follow_rate, not a jump.
    over[2].second = CoopPuppet::Vec3{31.0f, 1.8f, 5.0f};
    out = f.Follow(Puppets(2, {10, 0, 5}), 1100, ~0u, std::nullopt, navis, over);
    CHECK(out.targets[0].position[0] > 30.0f);
    CHECK(out.targets[0].position[0] < 31.0f);
    for (std::uint64_t ms = 1200; ms <= 3000; ms += 100) {
        out = f.Follow(Puppets(2, {10, 0, 5}), ms, ~0u, std::nullopt, navis, over);
    }
    CHECK(out.targets[0].position[0] == doctest::Approx(31.0f).epsilon(0.01));
    // Her player's own puppet moving does not move her while she is on the other player.
    out = f.Follow(Puppets(2, {12, 0, 5}), 3100, ~0u, std::nullopt, navis, over);
    CHECK(out.targets[0].position[0] == doctest::Approx(31.0f).epsilon(0.01));
    // That body has no place here (another scene): her NAVI_SAMPLE place, logged.
    const std::size_t before = lines.size();
    out = f.Follow(Puppets(2, {12, 0, 5}), 3200, ~0u, std::nullopt, navis, {{2, {3, std::nullopt}}});
    CHECK(out.targets[0].position[0] == doctest::Approx(12.5f));
    REQUIRE(lines.size() == before + 1);
    CHECK(lines.back().find("no place here: placed from NAVI_SAMPLE") != std::string::npos);
    // Let go: her sample place again, logged once.
    out = f.Follow(Puppets(2, {12, 0, 5}), 3300, ~0u, std::nullopt, navis, over);
    out = f.Follow(Puppets(2, {12, 0, 5}), 3400, ~0u, std::nullopt, navis);
    CHECK(out.targets[0].position[0] == doctest::Approx(12.5f));
    CHECK(lines.back().find("let go of the player") != std::string::npos);
    f.Follow(Puppets(2, {12, 0, 5}), 3500, ~0u, std::nullopt, navis);
    CHECK(lines.back().find("let go of the player") != std::string::npos);
}

TEST_CASE("navi state: her player's Navi not out still parks the fairy on a player, and a call comes first") {
    Follower f(Still());
    const std::map<std::uint8_t, proto::NaviSample> hidden{{2, proto::NaviSample{2, 0, {}, {0, 0, 0, 1}}}};
    const Follower::OnPlayer over{{2, {3, CoopPuppet::Vec3{30.0f, 1.8f, 5.0f}}}};
    auto out = f.Follow(Puppets(2, {10, 0, 5}), 1000, ~0u, std::nullopt, hidden, over);
    CHECK(out.targets[0].show == CoopPuppet::Show::hide);
    Settings s = Still();
    s.call_bob = 0.0f;
    Follower g(s);
    g.Call(2, 1000);
    out = g.Follow(Puppets(2, {0, 0, 0}), 1000, ~0u, std::nullopt, {{2, Sampled(2, {0.4f, 0.9f, 0})}}, over);
    CHECK(out.targets[0].position[0] < 5.0f);  // over her own player, not 30 m off
}

TEST_CASE("navi samples: kept per player, stale after kStaleMs, forgotten when the player leaves") {
    NaviSamples k;
    k.Receive(Sampled(2, {0, 1, 0}), 1000);
    k.Receive(Sampled(0, {0, 1, 0}), 1000);  // our own (unrelayed): never kept
    k.Receive(Sampled(4, {1, 1, 0}), 1200);
    auto fresh = k.Fresh(1000 + NaviSamples::kStaleMs - 1);
    CHECK(fresh.size() == 2);
    CHECK(fresh.count(0) == 0);
    fresh = k.Fresh(1000 + NaviSamples::kStaleMs);
    CHECK(fresh.size() == 1);
    CHECK(fresh.count(4) == 1);
    k.Forget(4);
    CHECK(k.Fresh(1300).empty() == false);  // player 2 still fresh at 1300
    CHECK(k.Fresh(1300).count(4) == 0);
}

TEST_CASE("navi samples: puppet-smooth-405-2, the offset as of the puppet's show delay, between two samples") {
    // Owner rc7 field run: her offset (in her Link's frame as sent) was put on the puppet's turn a show delay older,
    // newest only: a quick turn swung her 1-3.7 m. Now the offset is the one of the puppet's shown time.
    NaviSamples k;
    k.Receive(Sampled(2, {0, 0, -2}), 1000);
    k.Receive(Sampled(2, {2, 0, 0}), 1100);
    k.Receive(Sampled(2, {0, 0, 2}), 1200);
    const auto delay = [](std::uint8_t) -> std::uint64_t { return 100; };
    auto at = k.Fresh(1200, delay);  // shown time 1100: exactly the middle sample
    REQUIRE(at.count(2) == 1);
    CHECK(at[2].offset[0] == doctest::Approx(2.0f));
    CHECK(at[2].offset[2] == doctest::Approx(0.0f));
    at = k.Fresh(1250, delay);  // 1150: half way to the newest, never a jump
    CHECK(at[2].offset[0] == doctest::Approx(1.0f));
    CHECK(at[2].offset[2] == doctest::Approx(1.0f));
    float len2 = 0.0f;
    for (float f : at[2].rotation) len2 += f * f;
    CHECK(len2 == doctest::Approx(1.0f));
    CHECK(k.Fresh(1250)[2].offset[2] == doctest::Approx(2.0f));      // no delay: the newest, as before
    CHECK(k.Fresh(1050, delay)[2].offset[2] == doctest::Approx(-2.0f));  // before the oldest: the oldest
    // Frame to frame at 60 a second, the offset moves at most its own speed (2 m per 100 ms here) a frame.
    float worst = 0.0f;
    auto last = k.Fresh(1100, delay)[2].offset;
    for (std::uint64_t t = 1116; t <= 1300; t += 16) {
        const auto o = k.Fresh(t, delay)[2].offset;
        float d2 = 0.0f;
        for (int i = 0; i < 3; ++i) d2 += (o[i] - last[i]) * (o[i] - last[i]);
        worst = std::max(worst, std::sqrt(d2));
        last = o;
    }
    CHECK(worst < 0.5f);
    // Stale after kStaleMs from the newest, whatever the delay.
    CHECK(k.Fresh(1200 + NaviSamples::kStaleMs, delay).empty());
}

TEST_CASE("navi sender: her place and turn in our Link's frame, out or not, at its rates") {
    NaviSender s;
    NaviSeen seen;
    seen.present = true;
    seen.position = {10.0f, 1.0f, 4.0f};  // 1 m up, 1 m behind (world -z) our Link at (10, 0, 5)
    seen.rotation = {-1, 0, 0, 0, 1, 0, 0, 0, -1};  // turned as our Link is
    // Our Link turned half about y: world -z is his forward +z, world x his -x.
    const CoopPuppet::Quat half{0.0f, 1.0f, 0.0f, 0.0f};
    auto m = s.Tick(seen, CoopPuppet::Vec3{10, 0, 5}, half, 0);
    REQUIRE(m);
    CHECK(m->flags == proto::kNaviShown);
    CHECK(m->offset[0] == doctest::Approx(0.0f).epsilon(1e-5));
    CHECK(m->offset[1] == doctest::Approx(1.0f));
    CHECK(m->offset[2] == doctest::Approx(1.0f));
    // Her own turn the same as his: identity relative to him.
    CHECK(std::fabs(m->rotation[3]) == doctest::Approx(1.0f).epsilon(1e-4));
    // The same again within kStillEveryMs: nothing; moving: every kEveryMs.
    CHECK_FALSE(s.Tick(seen, CoopPuppet::Vec3{10, 0, 5}, half, NaviSender::kEveryMs));
    CHECK(s.Tick(seen, CoopPuppet::Vec3{10, 0, 5}, half, NaviSender::kStillEveryMs));
    const std::uint64_t t = NaviSender::kStillEveryMs;
    CHECK_FALSE(s.Tick(seen, CoopPuppet::Vec3{10.5f, 0, 5}, half, t + NaviSender::kEveryMs - 1));
    CHECK(s.Tick(seen, CoopPuppet::Vec3{10.5f, 0, 5}, half, t + NaviSender::kEveryMs));
    // Not out: sent at once, as zero offset and identity (a message the codec takes), then at the still rate.
    seen.present = false;
    m = s.Tick(seen, CoopPuppet::Vec3{10.5f, 0, 5}, half, t + NaviSender::kEveryMs + 1);
    REQUIRE(m);
    CHECK(m->flags == 0);
    CHECK(m->offset == CoopPuppet::Vec3{0, 0, 0});
    CHECK(m->rotation == proto::Quat{0, 0, 0, 1});
    CHECK_FALSE(s.Tick(seen, CoopPuppet::Vec3{10.5f, 0, 5}, half, t + 100));
    CHECK(s.Tick(seen, CoopPuppet::Vec3{10.5f, 0, 5}, half, t + NaviSender::kEveryMs + 1 + NaviSender::kStillEveryMs));
    // Our place unread: nothing (her place would be a guess).
    seen.present = true;
    CHECK_FALSE(s.Tick(seen, std::nullopt, half, 100000));
    // Far (a Z-target beyond kMaxNaviOffset): held at the bound, never a refused message.
    seen.position = {10.0f, 0.0f, 500.0f};
    m = s.Tick(seen, CoopPuppet::Vec3{10, 0, 5}, std::nullopt, 200000);
    REQUIRE(m);
    CHECK(m->offset[2] == doctest::Approx(proto::kMaxNaviOffset));
    std::vector<std::uint8_t> bytes;
    CHECK(proto::encode(proto::Message{*m}, bytes) == proto::Error::none);
}

namespace {

// navi-pose-budget: an actor named `name` whose skeleton (model `model`) has `count` identity bones; the local array.
std::uint64_t MakeSized(WingGuest& g, std::uint64_t actor, std::string_view name, std::string_view model,
                        std::uint32_t count) {
    const std::uint64_t parts = actor + 0x1000, first = actor + 0x2000, second = actor + 0x3000,
                        holder = actor + 0x4000, skel = actor + 0x5000, res = actor + 0x7000, text = actor + 0x8000,
                        local = actor + 0x10000;
    for (std::uint64_t at : {actor, parts, first, second, holder, skel, res, text}) g.Map(at, 0x600);
    g.Map(local, count * pa::kLocalStride);
    g.Put(actor + fa::kActorState, fa::kStatePresent);
    g.Put(actor + fa::kActorName, text);
    REQUIRE(g.Write(text, name.data(), name.size()));
    g.Put(actor + pa::kSkeletonPath[0], parts);
    g.Put(parts + pa::kSkeletonPath[1], first);
    g.Put(first + pa::kSkeletonPath[2], second);
    g.Put(second + pa::kSkeletonPath[3], holder);
    g.Put(holder + pa::kSkeletonPath[4], skel);
    g.Put(holder + pa::kModelResource, res);
    g.Put(res, std::array<char, 4>{'F', 'M', 'D', 'L'});
    const std::uint64_t model_name = res + 0x100;
    g.Put(res + pa::kModelName, model_name);
    g.Put(model_name, static_cast<std::uint16_t>(model.size()));
    REQUIRE(g.Write(model_name + 2, model.data(), model.size()));
    g.Put(skel + pa::kBoneCount, static_cast<std::uint16_t>(count));
    g.Put(skel + pa::kLocalArray, local);
    for (std::uint32_t i = 0; i < count; ++i) {
        const std::uint64_t b = local + i * pa::kLocalStride;
        g.Put(b + 0x10, CoopPose::Vec3{1, 1, 1});
        g.Put(b + 0x20, 1.0f);
        g.Put(b + 0x34, 1.0f);
        g.Put(b + 0x48, 1.0f);
    }
    return local;
}

void TurnBone(WingGuest& g, std::uint64_t bone, float a) {
    const CoopPose::Rows r = CoopPose::QuatToRows({std::sin(a / 2), 0, 0, std::cos(a / 2)});
    for (int row = 0; row < 3; ++row) {
        g.Put(bone + 0x20 + row * 16, CoopPose::Vec3{r[row * 3], r[row * 3 + 1], r[row * 3 + 2]});
    }
}

struct BudgetRun {
    std::vector<std::size_t> link_bones;  // Link's bones in each send
    std::size_t navi_sends = 0, most_bytes = 0;
    std::uint64_t navi_gap = 0;  // the longest time between two of her poses (from the first one measured)
};

// One run of `ms` (after a second to settle) at `watchers` other players: a 300-bone Link (bones 0-199 turn
// when `walking`, 0-59 also move) and, when `navi_out`, a 22-bone Navi whose every bone turns each frame (her
// wings and hover). The motion depends on `now` % 100'000 only, so runs 100'000 ms apart move alike.
BudgetRun RunBudget(WingGuest& g, std::uint64_t link, std::uint64_t navi, std::uint64_t now, std::size_t watchers,
                    bool walking, bool navi_out, std::uint64_t ms) {
    constexpr std::uint32_t kLink = 300, kNavi = 22;
    const std::uint64_t link_local = link + 0x10000, navi_local = navi + 0x10000;
    g.Put(navi + fa::kActorState, navi_out ? fa::kStatePresent : std::uint32_t{2});
    const CoopPose::StreamPlan plan = CoopPose::PlanFor(watchers);
    const std::uint64_t measure = now + 1000, end = measure + ms;
    BudgetRun run;
    std::uint64_t navi_last = 0;
    for (int frame = 0; now < end; ++frame) {
        now += frame % 3 ? 17 : 16;
        const float t = static_cast<float>(now % 100'000) / 1000.0f;
        if (walking) {
            for (std::uint32_t i = 0; i < 200; ++i) {
                const float a = 0.3f * std::sin(9.0f * t + 0.37f * static_cast<float>(i));
                const std::uint64_t bone = link_local + i * pa::kLocalStride;
                TurnBone(g, bone, a);
                if (i < 60) g.Put(bone + 0x50, CoopPose::Vec3{0.1f * a, 0.0f, 0.0f});
            }
        }
        for (std::uint32_t i = 0; i < kNavi; ++i) {
            TurnBone(g, navi_local + i * pa::kLocalStride, 0.6f * std::sin(40.0f * t + static_cast<float>(i)));
        }
        for (std::size_t n = 1; n <= watchers; ++n) {
            coop::protocol::PlayerPose m;
            m.player_number = static_cast<std::uint8_t>(n);
            m.skeleton = CoopPose::SkeletonId(kLink, "Player_Child");
            m.bones.resize(1);
            m.bones[0].rotation = std::uint32_t{0xDFF7FDFFu};  // identity
            CoopPose::Receive(m, now);
        }
        CoopPose::OnCalcFrame(g, kMain, {}, now);
        const auto out = CoopPose::TakeOutgoing(now * 1000, now);
        if (out.empty() || now < measure) continue;
        std::size_t send = 0;
        for (const auto& m : out) {
            send += CoopPose::WireBytes(m);
            if (m.skeleton != CoopPose::NaviSkeletonId(kNavi)) continue;
            ++run.navi_sends;
            if (navi_last != 0) run.navi_gap = std::max(run.navi_gap, now - navi_last);
            navi_last = now;
        }
        CHECK(send <= plan.bytes);
        run.most_bytes = std::max(run.most_bytes, send);
        run.link_bones.push_back(out[0].bones.size());
    }
    return run;
}

}  // namespace

// navi-pose-budget (next-audit F1): Navi's pose (row 316) went as a held piece, in up to half of each send,
// and her wings change every frame, so at 3+ players Link's moving bones per send fell by about half (the
// 864 B floor: ~46 -> ~23). Now, with Link WALKING at 2, 3, 4, 8 and 16 players (his moving bones fill every
// send there): his bones over the run stay >= 90% of those without her (as on rc17c, no Navi pose); she
// still goes at least every kNaviMinGapMs and a send (never kFreshMs without her: no flip to the other games'
// local beat); every send fits plan.bytes.
TEST_CASE("fairy: our Navi's pose keeps Link's body bones and her own stream, 2 to 16 players (navi-pose-budget)") {
    WingGuest g;
    const std::uint64_t navi = 0x700000000;
    MakeSized(g, navi, "Npc_Navi", "Npc_Navi", 22);
    CoopPose::SetLog({}, false);
    std::uint64_t now = 90'000'000;
    std::uint64_t link = 0x1000000000;
    int run_n = 0;
    for (const std::size_t watchers : {std::size_t{1}, std::size_t{2}, std::size_t{3}, std::size_t{7},
                                       std::size_t{15}}) {
        INFO("players " << watchers + 1);
        BudgetRun alone, with;
        for (const bool navi_out : {false, true}) {
            // A Link of his own per run (a new skeleton: fresh pickers), the same motion 1'000'000 ms later.
            link += 0x100000000;
            const std::string model = "Player_navi_budget_" + std::to_string(run_n++);
            MakeSized(g, link, "Player", model, 300);
            MakeList(g, {link, navi});
            MakePlayerChain(g, link);
            now += 1'000'000;
            (navi_out ? with : alone) = RunBudget(g, link, navi, now, watchers, true, navi_out, 3000);
        }
        REQUIRE(alone.link_bones.size() == with.link_bones.size());
        REQUIRE(!alone.link_bones.empty());
        CHECK(alone.navi_sends == 0);
        std::size_t sum_alone = 0, sum_with = 0;
        for (std::size_t i = 0; i < alone.link_bones.size(); ++i) {
            sum_alone += alone.link_bones[i];
            sum_with += with.link_bones[i];
        }
        const std::uint64_t interval = CoopPose::PlanFor(watchers).IntervalMs();
        MESSAGE("players " << watchers + 1 << ": " << alone.link_bones.size() << " sends, Link bones "
                           << sum_with << " with Navi out of " << sum_alone << " alone ("
                           << sum_with * 100 / sum_alone << "%); Navi in " << with.navi_sends
                           << " sends, longest gap " << with.navi_gap << " ms; fullest " << with.most_bytes
                           << " of " << CoopPose::PlanFor(watchers).bytes);
        CHECK(sum_with * 100 >= sum_alone * 90);
        REQUIRE(with.navi_sends >= 2);
        // Her slot comes on the first send after kNaviMinGapMs (a send beat late at most, and a frame).
        CHECK(with.navi_gap <= CoopPose::kNaviMinGapMs + interval + 17);
        CHECK(with.navi_gap < CoopPose::kFreshMs);
    }
}

// She still goes when Link leaves room: standing (only the still-bone refresh and his aged bones), even at
// the 16-player floor, nearly every send carries her, so her stream stays fresh (kFreshMs) and the
// other games show her own animation.
TEST_CASE("fairy: our Navi's pose goes in what a still Link leaves, even at 16 players (navi-pose-budget)") {
    WingGuest g;
    const std::uint64_t navi = 0x700000000, link = 0x1800000000;
    MakeSized(g, navi, "Npc_Navi", "Npc_Navi", 22);
    MakeSized(g, link, "Player", "Player_navi_still", 300);
    MakeList(g, {link, navi});
    MakePlayerChain(g, link);
    CoopPose::SetLog({}, false);
    std::uint64_t now = 95'000'000;
    for (const std::size_t watchers : {std::size_t{1}, std::size_t{3}, std::size_t{15}}) {
        INFO("players " << watchers + 1);
        now += 1'000'000;
        const BudgetRun run = RunBudget(g, link, navi, now, watchers, false, true, 3000);
        REQUIRE(!run.link_bones.empty());
        MESSAGE("players " << watchers + 1 << ", Link still: Navi in " << run.navi_sends << " of "
                           << run.link_bones.size() << " sends");
        CHECK(run.navi_sends * 10 >= run.link_bones.size() * 9);
    }
}

TEST_CASE("fairy: row 482, a held player's Navi by the shoulder of the copy as shown, eased, then her sample again") {
    std::vector<std::string> lines;
    Follower f(Still(), {}, [&](const std::string& l) { lines.push_back(l); });
    bool held = true;
    std::optional<CoopPuppet::Vec3> in_hands = CoopPuppet::Vec3{10.0f, 1.0f, 5.0f};
    f.SetHeld([&](std::uint8_t n) { return n == 2 && held; });
    f.SetHeldPlace([&](std::uint8_t n) { return n == 2 ? in_hands : std::nullopt; });
    // Their game's Navi chases their Link moved in network steps: 18 m off; and their game auto-targets the carrier.
    const std::map<std::uint8_t, proto::NaviSample> navis{{2, Sampled(2, {18.0f, 1.2f, 0.0f})}};
    const Follower::OnPlayer over{{2, {1, CoopPuppet::Vec3{40.0f, 2.4f, 5.0f}}}};
    // The planner's place of their Link: far away (their own game's place, not where the copy is drawn).
    const CoopPuppet::Vec3 planner{60.0f, 0.0f, 5.0f};
    const auto near = [](const CoopPuppet::Vec3& a, const CoopPuppet::Vec3& b) {
        return std::sqrt((a[0] - b[0]) * (a[0] - b[0]) + (a[1] - b[1]) * (a[1] - b[1]) +
                         (a[2] - b[2]) * (a[2] - b[2]));
    };
    auto out = f.Follow(Puppets(2, planner), 1000, ~0u, std::nullopt, navis, over);
    REQUIRE(out.targets.size() == 1);
    Target at_hands = Puppets(2, *in_hands).targets[0];
    // Our own shoulder offset beside the held copy: neither 18 m off nor over the carrier.
    CHECK(near(out.targets[0].position, f.Goal(at_hands, 1.0f, 2)) < 0.01f);
    CHECK(near(out.targets[0].position, *in_hands) < 1.5f);
    CHECK(std::any_of(lines.begin(), lines.end(),
                      [](const std::string& l) { return l.find("P2 is held") != std::string::npos; }));
    // The held copy moves 0.1 m in a frame: she follows eased, less than 0.1 m.
    CoopPuppet::Vec3 was = out.targets[0].position;
    in_hands = CoopPuppet::Vec3{10.1f, 1.0f, 5.0f};
    out = f.Follow(Puppets(2, planner), 1016, ~0u, std::nullopt, navis, over);
    CHECK(near(out.targets[0].position, was) > 0.0f);
    CHECK(near(out.targets[0].position, was) < 0.1f);
    // F3: the held place lost for a moment (GamePlaces older than 250 ms) while still held: the last one kept.
    in_hands.reset();
    was = out.targets[0].position;
    out = f.Follow(Puppets(2, planner), 1300, ~0u, std::nullopt, navis, over);
    CHECK(near(out.targets[0].position, was) < 0.2f);
    // Past kHeldKeepMs with no held place: beside the planner's place (still held: no sample, not over anyone).
    out = f.Follow(Puppets(2, planner), 1600, ~0u, std::nullopt, navis, over);
    CHECK(near(out.targets[0].position, f.Goal(Puppets(2, planner).targets[0], 1.6f, 2)) < 0.01f);
    // F4: let go. For kAfterHeldMs still the shoulder place, eased; then her sample again, logged.
    held = false;
    out = f.Follow(Puppets(2, planner), 1700, ~0u, std::nullopt, navis);
    CHECK(near(out.targets[0].position, f.Goal(Puppets(2, planner).targets[0], 1.7f, 2)) < 0.01f);
    out = f.Follow(Puppets(2, planner), 2000, ~0u, std::nullopt, navis);
    CHECK(out.targets[0].position[0] < 61.0f);
    out = f.Follow(Puppets(2, planner), 2200, ~0u, std::nullopt, navis);
    CHECK(out.targets[0].position[0] == doctest::Approx(78.0f));
    CHECK(std::any_of(lines.begin(), lines.end(),
                      [](const std::string& l) { return l.find("P2 no longer held") != std::string::npos; }));
}

TEST_CASE("fairy: row 482, nobody held: nothing changes (solo, co-op idle)") {
    Follower f(Still());
    f.SetHeld([](std::uint8_t) { return false; });
    f.SetHeldPlace([](std::uint8_t) { return std::optional<CoopPuppet::Vec3>{}; });
    const std::map<std::uint8_t, proto::NaviSample> navis{{2, Sampled(2, {0.5f, 1.2f, -0.4f})}};
    auto out = f.Follow(Puppets(2, {10, 0, 5}), 1000, ~0u, std::nullopt, navis);
    REQUIRE(out.targets.size() == 1);
    CHECK(out.targets[0].position[0] == doctest::Approx(10.5f));
    CHECK(out.targets[0].position[2] == doctest::Approx(4.6f));
    CHECK(f.Follow(Input{}, 1100).targets.empty());
}

TEST_CASE("fairy (fix-fairy-no-pack-0142): copies the game will not make: the game's own fairy, said once per player") {
    Settings s = Still();
    s.look_copies = 8;
    s.look_neutral = 9;
    bool off = false;
    s.copies_off = [&off] { return off; };
    CHECK(CoopFairy::FairyActorFor(s, 3) == "Dm_Npc_Navi_Look3");
    off = true;
    CHECK(CoopFairy::FairyActorFor(s, 3) == "Dm_Npc_Navi");
    CHECK(CoopFairy::FairyActorFor(s, std::nullopt) == "Dm_Npc_Navi");
    off = false;
    std::vector<std::string> log;
    Follower f(s, {}, [&log](const std::string& line) { log.push_back(line); });
    CHECK(f.Follow(Puppets(2, {0, 0, 0}), 0).targets.at(0).actor == "Dm_Npc_Navi_Look9");
    off = true;
    for (std::uint64_t t = 100; t < 2000; t += 100) {
        CHECK(f.Follow(Puppets(2, {0, 0, 0}), t).targets.at(0).actor == "Dm_Npc_Navi");
    }
    int said = 0;
    for (const auto& line : log) said += line.find("P2's fairy is the game's own Dm_Npc_Navi") != std::string::npos;
    CHECK(said == 1);
}

TEST_CASE("navi sender: the rate falls with the nearest other player in our place (build-sync-net-lanes-0144 P3)") {
    using S = NaviSender;
    CHECK(S::EveryMs(true, 0.0f) == S::kEveryMs);
    CHECK(S::EveryMs(false, 0.0f) == S::kStillEveryMs);
    CHECK(S::EveryMs(true, S::kNearM) == S::kEveryMs);
    CHECK(S::EveryMs(true, S::kNearM + 1.0f) == S::kMidEveryMs);
    CHECK(S::EveryMs(false, S::kNearM + 1.0f) == S::kStillEveryMs);  // never faster than still
    CHECK(S::EveryMs(true, S::kMidM + 1.0f) == S::kStillEveryMs);
    CHECK(S::EveryMs(true, S::kFarM + 1.0f) == S::kFarEveryMs);
    CHECK(S::EveryMs(true, std::nullopt) == S::kFarEveryMs);  // nobody here
    // Always under the others' stale time: their copy never falls back to its guess.
    CHECK(S::kFarEveryMs < NaviSamples::kStaleMs);
    // In a Tick: nobody here, moving, sent every kFarEveryMs; out/not out still at once.
    NaviSender s;
    NaviSeen seen;
    seen.present = true;
    seen.position = {10.0f, 1.0f, 4.0f};
    REQUIRE(s.Tick(seen, CoopPuppet::Vec3{10, 0, 5}, std::nullopt, 0, std::nullopt));
    CHECK_FALSE(s.Tick(seen, CoopPuppet::Vec3{11, 0, 5}, std::nullopt, S::kEveryMs, std::nullopt));
    CHECK_FALSE(s.Tick(seen, CoopPuppet::Vec3{12, 0, 5}, std::nullopt, S::kFarEveryMs - 1, std::nullopt));
    CHECK(s.Tick(seen, CoopPuppet::Vec3{13, 0, 5}, std::nullopt, S::kFarEveryMs, std::nullopt));
    seen.present = false;
    CHECK(s.Tick(seen, CoopPuppet::Vec3{13, 0, 5}, std::nullopt, S::kFarEveryMs + 1, std::nullopt));
}

TEST_CASE("navi: the nearest other player's copy from our Link, none when nobody is here (build-sync-net-lanes-0144 P3)") {
    std::vector<CoopPuppet::Target> targets(3);
    targets[0].number = 0;  // the debug puppet: nobody's
    targets[0].position = {1, 0, 0};
    targets[1].number = 2;
    targets[1].position = {0, 0, 30};
    targets[2].number = 3;
    targets[2].position = {0, 0, 12};
    const auto d = CoopFairy::NearestOther(targets, CoopPuppet::Vec3{0, 0, 0});
    REQUIRE(d);
    CHECK(*d == doctest::Approx(12.0f));
    CHECK_FALSE(CoopFairy::NearestOther({}, CoopPuppet::Vec3{0, 0, 0}));
    CHECK_FALSE(CoopFairy::NearestOther(targets, std::nullopt));
    CoopFairy::SetNearestOther(5.0f);
    REQUIRE(CoopFairy::NearestOtherM());
    CHECK(*CoopFairy::NearestOtherM() == doctest::Approx(5.0f));
    CoopFairy::SetNearestOther(std::nullopt);
    CHECK_FALSE(CoopFairy::NearestOtherM());
}
