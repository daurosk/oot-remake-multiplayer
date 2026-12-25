// Tests for the Scrub Brothers' hits shared between games (lichii/hook/coop_scrubs.cpp, issue 149).
#include <doctest/doctest.h>

#include <cstring>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "coop/protocol/messages/flags.hpp"
#include "coop_scrubs.h"

namespace {

namespace addr = CoopScrubs::addr;
namespace proto = coop::protocol;
using CoopScrubs::Puzzle;
using CoopScrubs::Seen;

constexpr std::uint64_t kMain = 0x8000000000;
constexpr std::uint64_t kBlock = 0x9000000000;
constexpr std::uint64_t kTwo = 0x927ab536d2e86500ULL;    // Deku Tree, order 1
constexpr std::uint64_t kThree = 0x079a5f22c7ad91c1ULL;  // order 2
constexpr std::uint64_t kOne = 0x9b04ae25f50c7fcaULL;    // order 3
constexpr std::uint64_t kManager = 0xeb15dea71838d33dULL;
constexpr std::uint64_t kTwoAt = 0xa000000000;
constexpr std::uint64_t kThreeAt = 0xa100000000;
constexpr std::uint64_t kOneAt = 0xa200000000;
constexpr std::uint64_t kManagerAt = 0xa300000000;
const std::string kScene = "InsideTheDekuTree";

class Mem : public CoopPuppet::Guest {
public:
    std::map<std::uint64_t, std::uint8_t> bytes;
    bool Read(std::uint64_t address, void* out, std::size_t size) override {
        auto* o = static_cast<std::uint8_t*>(out);
        for (std::size_t i = 0; i < size; ++i) {
            const auto it = bytes.find(address + i);
            if (it == bytes.end()) return false;
            o[i] = it->second;
        }
        return true;
    }
    bool Write(std::uint64_t address, const void* in, std::size_t size) override {
        const auto* p = static_cast<const std::uint8_t*>(in);
        for (std::size_t i = 0; i < size; ++i) bytes[address + i] = p[i];
        return true;
    }
    void Put32(std::uint64_t a, std::uint32_t v) { Write(a, &v, 4); }
    std::uint32_t Get32(std::uint64_t a) {
        std::uint32_t v = 0;
        Read(a, &v, 4);
        return v;
    }
};

Seen Make(std::uint64_t address, std::uint64_t hash, std::uint32_t id, std::string anim) {
    Seen s;
    s.address = address;
    s.hash = hash;
    s.id = id;
    s.animation = std::move(anim);
    s.position = {-29.0f, 53.0f, 41.16f};
    return s;
}

std::vector<Seen> Room(const std::string& two = "Wait", const std::string& three = "Wait",
                       const std::string& one = "Wait") {
    return {Make(kTwoAt, kTwo, 11, two), Make(kThreeAt, kThree, 12, three), Make(kOneAt, kOne, 13, one),
            Make(kManagerAt, kManager, 20, "")};
}

Mem Game() {
    Mem m;
    m.Put32(kTwoAt + addr::kTransceiverId, 11);
    m.Put32(kThreeAt + addr::kTransceiverId, 12);
    m.Put32(kOneAt + addr::kTransceiverId, 13);
    m.Put32(kManagerAt + addr::kTransceiverId, 20);
    return m;
}

proto::WorldHit HitOn(std::uint64_t hash, std::uint8_t player = 2) {
    proto::WorldHit h;
    h.player_number = player;
    h.scene = kScene;
    h.hash = hash;
    return h;
}

// Runs the cave for one frame; returns the sends made (their x registers).
std::vector<CoopPuppet::Call> Frame(Puzzle& p, Mem& m, std::uint64_t now) {
    std::vector<CoopPuppet::Call> sends;
    auto c = p.Step(m, false, 0, kMain, now);
    for (int guard = 0; c && guard < 16; ++guard) {
        std::uint64_t result = 0;
        if (c->function == kMain + addr::kMalloc) {
            CHECK(c->x[0] == addr::kBlockSize);
            result = kBlock;
        } else {
            CHECK(c->function == kMain + addr::kSend);
            sends.push_back(*c);
            result = 1;
        }
        c = p.Step(m, true, result, kMain, now);
    }
    return sends;
}

} // namespace

TEST_CASE("scrubs: the brothers and managers from the Banc") {
    CHECK(CoopScrubs::Brothers().size() == 9);
    REQUIRE(CoopScrubs::FindBrother(kTwo) != nullptr);
    CHECK(CoopScrubs::FindBrother(kTwo)->order == 1);
    CHECK(CoopScrubs::FindBrother(kThree)->order == 2);
    CHECK(CoopScrubs::FindBrother(kOne)->order == 3);
    CHECK(CoopScrubs::FindBrother(kOne)->manager == kManager);
    CHECK(CoopScrubs::IsManager(kManager));
    CHECK_FALSE(CoopScrubs::IsManager(kTwo));
    CHECK(CoopScrubs::FindBrother(kManager) == nullptr);
    for (const auto& b : CoopScrubs::Brothers()) {
        CHECK(CoopScrubs::IsManager(b.manager));
        CHECK(b.order >= 1);
        CHECK(b.order <= 3);
    }
}

TEST_CASE("scrubs: hit animations and their override") {
    const auto names = CoopScrubs::DefaultHitAnimations();
    CHECK(CoopScrubs::IsHitAnimation("Paralysis_Start", names));
    CHECK(CoopScrubs::IsHitAnimation("SmallHit", names));
    CHECK_FALSE(CoopScrubs::IsHitAnimation("Escape", names));
    CHECK(CoopScrubs::IsIdleAnimation("Dig"));
    CHECK_FALSE(CoopScrubs::IsIdleAnimation("Paralysis_Start"));
    CHECK_FALSE(CoopScrubs::IsHitAnimation("Wait", names));
    CHECK_FALSE(CoopScrubs::IsHitAnimation("", names));
    const auto parsed = CoopScrubs::ParseAnimations(" SmallHit , ,Paralysis");
    CHECK(parsed == std::set<std::string>{"SmallHit", "Paralysis"});
    CHECK(CoopScrubs::IsHitAnimation("Paralysis_Hit_Left", parsed));
    CHECK(CoopScrubs::ParseAnimations("").empty());
}

TEST_CASE("scrubs: our hit goes out once, the first look is no hit") {
    Puzzle p;
    Puzzle::Out out;
    p.Look(kScene, Room("Paralysis_Start"), std::nullopt, 1'000'000, out);  // first look: baseline
    CHECK(out.send.empty());
    out = {};
    p.Look(kScene, Room("Wait"), std::nullopt, 1'100'000, out);
    p.Look(kScene, Room("Paralysis_Start"), proto::Vec3{1, 2, 3}, 1'200'000, out);
    REQUIRE(out.send.size() == 1);
    CHECK(out.send[0].hash == kTwo);
    CHECK(out.send[0].scene == kScene);
    CHECK(out.send[0].from == proto::Vec3{1, 2, 3});
    out = {};
    p.Look(kScene, Room("Paralysis_Start"), std::nullopt, 1'300'000, out);  // still in it
    p.Look(kScene, Room("Paralysis_Start_Loop"), std::nullopt, 1'400'000, out);  // hit to hit
    CHECK(out.send.empty());
}

TEST_CASE("scrubs: another game's hit is sent to our manager as our brother") {
    Puzzle p;
    Mem m = Game();
    Puzzle::Out out;
    p.Look(kScene, Room(), std::nullopt, 1'000'000, out);
    p.Look(kScene, Room(), std::nullopt, 5'000'000, out);  // settled
    CHECK(p.Receive(HitOn(kThree), 5'000'000));
    CHECK(p.Pending() == 1);
    const auto sends = Frame(p, m, 5'010'000);
    REQUIRE(sends.size() == 1);
    CHECK(p.Block() == kBlock);
    const auto& c = sends[0];
    CHECK(c.x[0] == kThreeAt + addr::kTransceiver);  // the sender: our brother Three
    CHECK(c.x[2] == kBlock + addr::kHeader);
    CHECK(c.x[3] == kBlock + addr::kPayload);
    CHECK(m.Get32(kBlock + addr::kHeader) == 20);  // our manager's id
    CHECK(m.Get32(kBlock + addr::kHeader + 4) == addr::kDefeatedOrderMessage);
    CHECK(m.bytes[kBlock + addr::kHeader + 8] == 0);
    CHECK(m.Get32(kBlock + addr::kPayload) == 2);  // Three's DefeatedOrder
    for (std::uint64_t i = 4; i < addr::kPayloadSize; ++i) {
        CHECK(m.bytes[kBlock + addr::kPayload + i] == 0);
    }
    CHECK(p.Pending() == 0);
    // Malloc once: the next hit reuses the block.
    CHECK(p.Receive(HitOn(kOne), 5'500'000));
    const auto again = Frame(p, m, 5'510'000);
    REQUIRE(again.size() == 1);
    CHECK(again[0].x[0] == kOneAt + addr::kTransceiver);
    CHECK(m.Get32(kBlock + addr::kPayload) == 3);
}

TEST_CASE("scrubs: the stun the given hit makes here is not sent back") {
    Puzzle p;
    Mem m = Game();
    Puzzle::Out out;
    p.Look(kScene, Room(), std::nullopt, 1'000'000, out);
    p.Look(kScene, Room(), std::nullopt, 5'000'000, out);
    p.Receive(HitOn(kTwo), 5'000'000);
    Frame(p, m, 5'000'000);
    out = {};
    p.Look(kScene, Room("Paralysis_Start"), std::nullopt, 5'500'000, out);
    CHECK(out.send.empty());
    // Later, a hit of our own on it goes out again.
    p.Look(kScene, Room("Wait"), std::nullopt, 12'000'000, out);
    p.Look(kScene, Room("Paralysis_Start"), std::nullopt, 12'100'000, out);
    CHECK(out.send.size() == 1);
}

TEST_CASE("scrubs: hits from another game that are not taken") {
    Puzzle p;
    Mem m = Game();
    Puzzle::Out out;
    // Not a brother: for the world sync.
    CHECK_FALSE(p.Receive(HitOn(0x1234), 0));
    // No brothers here yet.
    p.Look(kScene, {}, std::nullopt, 1'000'000, out);
    CHECK(p.Receive(HitOn(kTwo), 1'000'000));
    CHECK(p.Pending() == 0);
    // Just came: a kept hit of an earlier try.
    p.Look(kScene, Room(), std::nullopt, 2'000'000, out);
    CHECK(p.Receive(HitOn(kTwo), 2'500'000));
    CHECK(p.Pending() == 0);
    // Another scene.
    p.Look(kScene, Room(), std::nullopt, 6'000'000, out);
    auto other = HitOn(kTwo);
    other.scene = "KokiriForest_Child";
    CHECK(p.Receive(other, 6'000'000));
    CHECK(p.Pending() == 0);
    // Settled: taken.
    CHECK(p.Receive(HitOn(kTwo), 6'000'000));
    CHECK(p.Pending() == 1);
    // Waited too long for the cave: dropped, nothing sent.
    CHECK(Frame(p, m, 6'000'000 + Puzzle::kWaitUs + 1).empty());
    CHECK(p.Pending() == 0);
}

TEST_CASE("scrubs: a changed or missing actor gets no call") {
    Puzzle p;
    Mem m = Game();
    Puzzle::Out out;
    p.Look(kScene, Room(), std::nullopt, 1'000'000, out);
    p.Look(kScene, Room(), std::nullopt, 5'000'000, out);
    // The manager's id is another now (the address was reused).
    m.Put32(kManagerAt + addr::kTransceiverId, 99);
    p.Receive(HitOn(kTwo), 5'000'000);
    CHECK(Frame(p, m, 5'000'000).empty());
    m.Put32(kManagerAt + addr::kTransceiverId, 20);
    // The walk is old.
    p.Receive(HitOn(kTwo), 5'000'000);
    CHECK(Frame(p, m, 5'000'000 + Puzzle::kFreshUs + 1).empty());
    // No manager in the walk.
    auto room = Room();
    room.pop_back();
    p.Look(kScene, room, std::nullopt, 9'000'000, out);
    p.Receive(HitOn(kTwo), 9'000'000);
    CHECK(Frame(p, m, 9'000'000).empty());
    const auto notes = p.TakeNotes();
    CHECK_FALSE(notes.empty());
}

TEST_CASE("scrubs: leaving the scene drops the waiting hits") {
    Puzzle p;
    Puzzle::Out out;
    p.Look(kScene, Room(), std::nullopt, 1'000'000, out);
    p.Look(kScene, Room(), std::nullopt, 5'000'000, out);
    p.Receive(HitOn(kTwo), 5'000'000);
    CHECK(p.Pending() == 1);
    p.Look("KokiriForest_Child", {}, std::nullopt, 5'100'000, out);
    CHECK(p.Pending() == 0);
}

TEST_CASE("scrubs: a failed malloc turns the giving off") {
    Puzzle p;
    Mem m = Game();
    Puzzle::Out out;
    p.Look(kScene, Room(), std::nullopt, 1'000'000, out);
    p.Look(kScene, Room(), std::nullopt, 5'000'000, out);
    p.Receive(HitOn(kTwo), 5'000'000);
    auto c = p.Step(m, false, 0, kMain, 5'000'000);
    REQUIRE(c);
    CHECK(c->function == kMain + addr::kMalloc);
    CHECK_FALSE(p.Step(m, true, 0, kMain, 5'000'000));
    p.Receive(HitOn(kTwo), 5'100'000);
    CHECK_FALSE(p.Step(m, false, 0, kMain, 5'100'000));
}

TEST_CASE("scrubs: issue 144, a hit from another game waits for our Link's talk and is dropped once solved here") {
    Puzzle p;
    Mem m = Game();
    Puzzle::Out out;
    p.Look(kScene, Room(), std::nullopt, 1'000'000, out);
    p.Look(kScene, Room(), std::nullopt, 5'000'000, out);
    // Our Link is in an event: B's hit on Three waits, longer than the 2 s wait.
    p.SetEvent(true, 5'000'000);
    CHECK(p.Receive(HitOn(kThree), 5'000'000));
    CHECK(Frame(p, m, 5'100'000).empty());
    CHECK(Frame(p, m, 9'000'000).empty());
    CHECK(p.Pending() == 1);
    p.SetEvent(true, 9'000'000);
    p.SetEvent(false, 9'500'000);  // the event ended: the 2 s tail still waits
    p.Look(kScene, Room(), std::nullopt, 10'900'000, out);  // the walk runs on meanwhile
    p.SetEvent(false, 10'900'000);
    CHECK(Frame(p, m, 10'900'000).empty());
    CHECK(p.Pending() == 1);
    p.Look(kScene, Room(), std::nullopt, 11'100'000, out);
    p.SetEvent(false, 11'100'000);  // the tail is over: given now, the wait starts again
    REQUIRE(Frame(p, m, 11'200'000).size() == 1);
    CHECK(m.Get32(kBlock + addr::kPayload) == 2);
    // Our One takes the last right hit here: the manager is solved, and A talks to One.
    out = {};
    p.Look(kScene, Room("Paralysis", "Paralysis", "SmallHit"), std::nullopt, 12'000'000, out);
    CHECK(p.Solved(kManager));
    p.SetEvent(true, 12'500'000);
    // B's own last hit on One comes in during the talk: dropped, never sent to our manager.
    CHECK(p.Receive(HitOn(kOne), 13'000'000));
    CHECK(p.Pending() == 0);
    p.Look(kScene, Room("Paralysis", "Paralysis", "SmallHit"), std::nullopt, 17'000'000, out);
    p.SetEvent(false, 17'000'000);
    CHECK(Frame(p, m, 17'100'000).empty());
    // A new visit is a new try.
    p.Look("KokiriForest", {}, std::nullopt, 20'000'000, out);
    CHECK_FALSE(p.Solved(kManager));
}

TEST_CASE("scrubs: issue 144, a hit queued before the solve is dropped, not given") {
    Puzzle p;
    Mem m = Game();
    Puzzle::Out out;
    p.Look(kScene, Room(), std::nullopt, 1'000'000, out);
    p.Look(kScene, Room(), std::nullopt, 5'000'000, out);
    p.SetEvent(true, 5'000'000);
    CHECK(p.Receive(HitOn(kOne), 5'000'000));
    p.Look(kScene, Room("Paralysis", "Paralysis", "SmallHit"), std::nullopt, 5'100'000, out);
    p.Look(kScene, Room("Paralysis", "Paralysis", "SmallHit"), std::nullopt, 7'500'000, out);
    p.SetEvent(false, 7'500'000);  // after the tail
    CHECK(Frame(p, m, 7'500'000).empty());
    CHECK(p.Pending() == 0);
}

TEST_CASE("scrubs: issue 144, a SmallHit on a brother before the last does not solve") {
    Puzzle p;
    Puzzle::Out out;
    p.Look(kScene, Room(), std::nullopt, 1'000'000, out);
    p.Look(kScene, Room("SmallHit"), std::nullopt, 2'000'000, out);  // Two (order 1)
    CHECK_FALSE(p.Solved(kManager));
    CHECK(p.Receive(HitOn(kThree), 5'000'000));
    CHECK(p.Pending() == 1);
}

TEST_CASE("scrubs: issue 243, the last right hit sets the game's own solve flags here, after our event") {
    const std::vector<std::uint32_t> kSolve{0xd2f46f66, 0x60c22ed7};  // RoomK_Cleared, _003
    // Our Link in no event: the flags come out on the hit's walk, once.
    {
        Puzzle p;
        Puzzle::Out out;
        p.Look(kScene, Room(), std::nullopt, 1'000'000, out);
        p.Look(kScene, Room("Paralysis", "Paralysis", "Wait"), std::nullopt, 2'000'000, out);
        CHECK(out.solve.empty());  // not solved yet
        p.Look(kScene, Room("Paralysis", "Paralysis", "SmallHit"), std::nullopt, 3'000'000, out);
        CHECK(p.Solved(kManager));
        CHECK(out.solve == kSolve);
        out = {};
        p.Look(kScene, Room("Paralysis", "Paralysis", "Escape"), std::nullopt, 3'300'000, out);
        CHECK(out.solve.empty());  // once
    }
    // Our Link in an event (a talk): they wait for its end and tail (issue 144), then come out.
    {
        Puzzle p;
        Puzzle::Out out;
        p.Look(kScene, Room(), std::nullopt, 1'000'000, out);
        p.SetEvent(true, 2'000'000);
        p.Look(kScene, Room("Paralysis", "Paralysis", "SmallHit"), std::nullopt, 2'000'000, out);
        CHECK(p.Solved(kManager));
        CHECK(out.solve.empty());
        p.SetEvent(false, 3'000'000);  // the 2 s tail
        p.Look(kScene, Room("Paralysis", "Paralysis", "Escape"), std::nullopt, 3'000'000, out);
        CHECK(out.solve.empty());
        p.SetEvent(false, 4'100'000);
        p.Look(kScene, Room("Paralysis", "Paralysis", "Escape"), std::nullopt, 4'100'000, out);
        CHECK(out.solve == kSolve);
    }
    // A scene change before they came out drops them (a new visit is a new try).
    {
        Puzzle p;
        Puzzle::Out out;
        p.Look(kScene, Room(), std::nullopt, 1'000'000, out);
        p.SetEvent(true, 2'000'000);
        p.Look(kScene, Room("Paralysis", "Paralysis", "SmallHit"), std::nullopt, 2'000'000, out);
        p.SetEvent(false, 9'000'000);
        p.Look("KokiriForest", {}, std::nullopt, 9'000'000, out);
        CHECK(out.solve.empty());
    }
    // The Kokiri Forest grotto's brothers have no saved solve flag.
    CHECK(Puzzle::SolveFlags(0xb6df77f3871bf915ULL).empty());
    CHECK(Puzzle::SolveFlags(0xdb89f80f885aa368ULL).empty());
    CHECK(Puzzle::SolveFlags(kManager).size() == 2);
}


// design-deku-scrubs-231-0144: our Link in the brothers' fight, from the game's DekuScrubBrothers_IsBattle.
TEST_CASE("scrubs: Ready: at once when the Bool is true, unready after 2 s false, unreadable = ready") {
    CHECK(coop::protocol::flag_hash("DekuScrubBrothers_IsBattle") == CoopScrubs::Ready::kBattleHash);
    CoopScrubs::Ready r;
    CHECK(r.Update(true, 1'000'000));
    CHECK(r.Update(false, 2'000'000));  // an area edge: not yet
    CHECK(r.Update(false, 3'999'999));
    CHECK_FALSE(r.Update(false, 4'000'000));
    CHECK_FALSE(r.ready());
    CHECK(r.Update(true, 4'100'000));  // back in: at once
    CHECK(r.Update(false, 4'200'000));
    CHECK(r.Update(true, 5'000'000));   // the edge flapped: the 2 s start again
    CHECK(r.Update(false, 6'000'000));
    CHECK(r.Update(false, 7'999'999));
    CHECK_FALSE(r.Update(false, 8'000'000));
    CHECK(r.Update(std::nullopt, 8'100'000));  // unreadable: ready, as before this build
}

namespace {
std::vector<Seen> Copies(std::vector<Seen> room, std::uint8_t owner = 1) {
    for (Seen& s : room) {
        if (CoopScrubs::FindBrother(s.hash) != nullptr) {
            s.copy = true;
            s.owner = owner;
        }
    }
    return room;
}
constexpr std::uint64_t kSettled = Puzzle::kSettleUs + 1'000'000;
} // namespace

TEST_CASE("scrubs: a copy's stun is its owner's (not sent), our own hit on a copy is ours (sent)") {
    Puzzle p;
    Puzzle::Out out;
    p.Look(kScene, Copies(Room()), std::nullopt, 0, out);
    out = {};
    p.Look(kScene, Copies(Room("Paralysis_Start")), std::nullopt, kSettled, out);
    CHECK(out.send.empty());  // its owner's game sends it (and P1's hit reached our manager as a WORLD_HIT)
    out = {};
    auto ours = Copies(Room("Paralysis_Start", "Paralysis_Start"));
    ours[1].own_hit = true;  // our Link's hit on Three: its own reaction here
    p.Look(kScene, ours, std::nullopt, kSettled + 100'000, out);
    REQUIRE(out.send.size() == 1);
    CHECK(out.send[0].hash == kThree);
    // Not a copy (ours, or no co-op owner): as before, our game's own stun is sent.
    Puzzle own;
    out = {};
    own.Look(kScene, Room(), std::nullopt, 0, out);
    out = {};
    own.Look(kScene, Room("Paralysis_Start"), std::nullopt, kSettled, out);
    CHECK(out.send.size() == 1);
}

// fix-shield-nut-r2-0152: a copy never shows its own hit animation (it shows its owner's): our hit on it goes out at the
// hit, once, and its owner's stun shown after it is neither sent nor given again.
TEST_CASE("scrubs: our hit on a copy goes out at the hit, with no animation of its own, once per try") {
    Puzzle p;
    Mem m = Game();
    Puzzle::Out out;
    p.Look(kScene, Copies(Room()), std::nullopt, 1'000, out);
    auto hit = Copies(Room());
    hit[1].own_hit = true;  // some hit of our game's (another player's body): not our Link's
    out = {};
    p.Look(kScene, hit, std::nullopt, kSettled, out);
    CHECK(out.send.empty());
    hit[1].our_hit = true;  // the nut our Link sent back
    out = {};
    p.Look(kScene, hit, std::nullopt, kSettled + 100'000, out);
    REQUIRE(out.send.size() == 1);
    CHECK(out.send[0].hash == kThree);
    // Our own manager is told too, once: the copy's own hit move, which would tell it, is refused.
    const auto told = Frame(p, m, kSettled + 110'000);
    REQUIRE(told.size() == 1);
    CHECK(told[0].x[0] == kThreeAt + addr::kTransceiver);
    CHECK(m.Get32(kBlock + addr::kPayload) == 2);  // Three's DefeatedOrder
    out = {};
    p.Look(kScene, hit, std::nullopt, kSettled + 200'000, out);  // (the flag stays on for a second)
    CHECK(out.send.empty());
    CHECK(Frame(p, m, kSettled + 200'000).empty());
    auto stunned = Copies(Room("Wait", "Paralysis_Start"));
    stunned[1].own_hit = stunned[1].our_hit = true;
    out = {};
    p.Look(kScene, stunned, std::nullopt, kSettled + 500'000, out);
    CHECK(out.send.empty());
    CHECK(Frame(p, m, kSettled + 500'000).empty());
    // Our own brother (not a copy): its own animation says it, as before.
    Puzzle own;
    auto room = Room();
    room[1].own_hit = room[1].our_hit = true;
    out = {};
    own.Look(kScene, Room(), std::nullopt, 1'000, out);
    own.Look(kScene, room, std::nullopt, kSettled, out);
    CHECK(out.send.empty());
    CHECK(own.Pending() == 0);
}

// design-deku-scrubs-231-0144 phase 2: a late joiner's manager is given the hits its owner's game shows stunned.
TEST_CASE("scrubs: catch-up after 0, 1 and 2 hits, lowest order first, once per try") {
    for (int hits = 0; hits <= 2; ++hits) {
        CAPTURE(hits);
        Puzzle p;
        Mem m = Game();
        Puzzle::Out out;
        p.Look(kScene, Copies(Room()), std::nullopt, 0, out);
        // Joined after the hits: Three (order 2) and Two (order 1) stunned, listed Three first.
        const std::string two = hits >= 1 ? "Paralysis_Wait" : "Wait";
        const std::string three = hits >= 2 ? "Paralysis_Wait" : "Wait";
        out = {};
        p.Look(kScene, Copies(Room(two, three)), std::nullopt, 100'000, out);  // settling: nothing yet
        CHECK(Frame(p, m, 100'000).empty());
        out = {};
        p.Look(kScene, Copies(Room(two, three)), std::nullopt, kSettled, out);
        CHECK(out.send.empty());
        const auto sends = Frame(p, m, kSettled);
        REQUIRE(sends.size() == static_cast<std::size_t>(hits));
        if (hits >= 1) CHECK(sends[0].x[0] == kTwoAt + addr::kTransceiver);
        if (hits >= 2) CHECK(sends[1].x[0] == kThreeAt + addr::kTransceiver);
        // Once per try: the next walk, and a late WORLD_HIT for the same brother, give nothing again.
        out = {};
        p.Look(kScene, Copies(Room(two, three)), std::nullopt, kSettled + 100'000, out);
        if (hits >= 1) CHECK(p.Receive(HitOn(kTwo), kSettled + 100'000));
        CHECK(Frame(p, m, kSettled + 100'000).empty());
    }
}

TEST_CASE("scrubs: a WORLD_HIT first, then its owner's stun shown: given once, a reset clears the try") {
    Puzzle p;
    Mem m = Game();
    Puzzle::Out out;
    p.Look(kScene, Copies(Room()), std::nullopt, 1'000, out);  // (0 is "not seen yet")
    p.Look(kScene, Copies(Room()), std::nullopt, kSettled, out);
    CHECK(p.Receive(HitOn(kTwo), kSettled));
    CHECK(Frame(p, m, kSettled).size() == 1);
    out = {};
    p.Look(kScene, Copies(Room("Paralysis_Start")), std::nullopt, kSettled + 200'000, out);  // the owner's stun
    CHECK(out.send.empty());
    CHECK(Frame(p, m, kSettled + 200'000).empty());
    CHECK(p.Given() == 1);
    // All three up again (the manager reset after a wrong order), past the echo time: a new try.
    out = {};
    p.Look(kScene, Copies(Room()), std::nullopt, kSettled + Puzzle::kEchoUs + 300'000, out);
    CHECK(p.Given() == 0);
    out = {};
    p.Look(kScene, Copies(Room("Paralysis_Wait")), std::nullopt, kSettled + Puzzle::kEchoUs + 400'000, out);
    CHECK(Frame(p, m, kSettled + Puzzle::kEchoUs + 400'000).size() == 1);
}

TEST_CASE("scrubs: fix-brothers-guest-hit-lost-0152: a given hit names its brother, One's run is the last hit") {
    Puzzle p;
    Mem m = Game();
    Puzzle::Out out;
    p.Look(kScene, Room(), std::nullopt, 1'000'000, out);
    p.Look(kScene, Room("Paralysis", "Paralysis", "Wait"), std::nullopt, 5'000'000, out);
    CHECK(p.TakeGiven().empty());
    CHECK(p.Receive(HitOn(kOne), 5'000'000));
    CHECK(Frame(p, m, 5'010'000).size() == 1);
    CHECK(p.TakeGiven() == std::vector<std::uint64_t>{kOneAt});
    CHECK(p.TakeGiven().empty());  // once
    out = {};
    p.Look(kScene, Room("Paralysis", "Paralysis", "Escape"), std::nullopt, 5'300'000, out);  // (no SmallHit)
    CHECK(p.Solved(kManager));
    CHECK(out.solve.size() == 2);
    // Another brother's run is not the last hit.
    Puzzle q;
    q.Look(kScene, Room(), std::nullopt, 1'000'000, out);
    q.Look(kScene, Room("Escape", "Wait", "Wait"), std::nullopt, 2'000'000, out);
    CHECK_FALSE(q.Solved(kManager));
}
