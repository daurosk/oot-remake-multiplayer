// Tests for starting another player's gimmick event here (lichii/hook/coop_live_events.cpp).
#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "coop_boss.h"
#include "coop_boss_scenes.h"
#include "coop_dungeon.h"
#include "coop_fairy.h"
#include "coop_live_events.h"

namespace {

namespace addr = CoopLiveEvents::addr;
constexpr std::uint64_t kMain = 0x8000000000;
constexpr std::uint64_t kBlock = 0x9000000000;
constexpr std::uint64_t kManager = 0x9100000000;
constexpr std::uint64_t kHolder = 0x9200000000;

// Guest memory as bytes.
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
    void Put64(std::uint64_t a, std::uint64_t v) { Write(a, &v, 8); }
    void Put32(std::uint64_t a, std::uint32_t v) { Write(a, &v, 4); }
    std::uint64_t Get64(std::uint64_t a) {
        std::uint64_t v = 0;
        Read(a, &v, 8);
        return v;
    }
    std::string Str(std::uint64_t a) {
        std::string s;
        for (char ch = 0; Read(a + s.size(), &ch, 1) && ch != 0;) s.push_back(ch);
        return s;
    }
};

// The game as the cave would run it: what each call does to memory.
std::uint64_t Run(Mem& m, const CoopPuppet::Call& c) {
    if (c.function == kMain + addr::kMalloc) {
        for (std::uint64_t i = 0; i < c.x[0]; ++i) m.bytes[kBlock + i] = 0;
        return kBlock;
    }
    if (c.function == kMain + addr::kArgBuild) {
        m.Put64(c.x[0] + addr::kArgName, c.x[0] + 0x1a9c);
        m.Put32(c.x[0] + addr::kArgNameCap, 0x80);
        return 0;
    }
    return 1;
}

} // namespace

namespace {
// The Deku Tree slingshot room (romfs): the ladder's asker at -37.5 117.8 12.5,
// the door at about -30.5 110 10, the chest ledge at -54.4 112 12.2; the
// compass room's asker (PlatformUp) at -22.6 122.6 -3.8.
constexpr std::array<float, 3> kSlingDoor{-30.5f, 110.0f, 10.0f};
constexpr std::array<float, 3> kChestLedge{-54.4f, 112.0f, 12.2f};
constexpr std::array<float, 3> kCompassRoom{-22.0f, 120.0f, -3.0f};
constexpr std::array<float, 3> kFarAway{-60.0f, 82.0f, 40.0f};
} // namespace

TEST_CASE("live events: the decider starts a held event once per visit, near its place, never during an event") {
    CoopLiveEvents::Decider d;  // default: every held event with a place
    const std::vector<std::string> held{"InsideTheDekuTree_Gimmick_FallingLadder", "InsideTheDekuTree_Other"};
    CHECK_FALSE(d.Next(held, "InsideTheDekuTree", true, kSlingDoor).has_value());  // an event runs: wait
    CHECK_FALSE(d.Next(held, "InsideTheDekuTree", false, kFarAway).has_value());   // not near: wait
    CHECK_FALSE(d.Next(held, "InsideTheDekuTree", false).has_value());             // no position: wait
    CHECK(d.Next(held, "InsideTheDekuTree", false, kSlingDoor) ==
          std::optional<std::string>("InsideTheDekuTree_Gimmick_FallingLadder"));
    // Once; the other has no place, so it is never started unless named.
    CHECK_FALSE(d.Next(held, "InsideTheDekuTree", false, kSlingDoor).has_value());
    CHECK_FALSE(d.Next(held, "KokiriForest", false, kSlingDoor).has_value());  // no place in that scene
    CHECK(d.Next(held, "InsideTheDekuTree", false, kChestLedge).has_value());  // back: a new visit; the ledge is near
    CoopLiveEvents::Decider named({"WaterTemple_X"});
    CHECK(named.Next({"WaterTemple_X"}, "WaterTemple", false) == std::optional<std::string>("WaterTemple_X"));
}

TEST_CASE("fix-owner-deku-blocks-resync-0152: after the title the decider asks again in the same scene") {
    CoopLiveEvents::Decider d;
    const std::vector<std::string> held{"InsideTheDekuTree_Gimmick_FallingLadder"};
    REQUIRE(d.Next(held, "InsideTheDekuTree", false, kSlingDoor).has_value());
    CHECK_FALSE(d.Next(held, "InsideTheDekuTree", false, kSlingDoor).has_value());  // once a visit
    d.Leave();  // the title: a save loads back into the Deku Tree
    CHECK_FALSE(d.Next(held, "InsideTheDekuTree", false).has_value());  // no Link yet
    CHECK(d.Next(held, "InsideTheDekuTree", false, kSlingDoor) ==
          std::optional<std::string>("InsideTheDekuTree_Gimmick_FallingLadder"));
}

TEST_CASE("live events: the tester's Deku Tree switches each start in their own room only") {
    // Issue 176: the slingshot room eye (ladder), the 2nd eye, the compass
    // room's plate and the plate + torch that burns a web.
    const std::vector<std::string> held{
        "InsideTheDekuTree_Gimmick_FallingLadder", "InsideTheDekuTree_Gimmick_RoomF_EyeSwitch",
        "InsideTheDekuTree_Gimmick_RoomD_PlatformUp", "InsideTheDekuTree_Gimmick_CandleAndSpiderWeb"};
    CoopLiveEvents::Decider d;
    CHECK(d.Next(held, "InsideTheDekuTree", false, kSlingDoor) ==
          std::optional<std::string>("InsideTheDekuTree_Gimmick_FallingLadder"));
    CHECK_FALSE(d.Next(held, "InsideTheDekuTree", false, kSlingDoor).has_value());  // the compass room is 20 m off
    CHECK(d.Next(held, "InsideTheDekuTree", false, kCompassRoom) ==
          std::optional<std::string>("InsideTheDekuTree_Gimmick_RoomD_PlatformUp"));
    CHECK(d.Next(held, "InsideTheDekuTree", false, std::array<float, 3>{-15.0f, 81.0f, 27.0f}) ==
          std::optional<std::string>("InsideTheDekuTree_Gimmick_RoomF_EyeSwitch"));
    CHECK(d.Next(held, "InsideTheDekuTree", false, std::array<float, 3>{-11.0f, 79.5f, -8.0f}) ==
          std::optional<std::string>("InsideTheDekuTree_Gimmick_CandleAndSpiderWeb"));
}

TEST_CASE("live events: an event asked from two rooms under one flag is never started here (Water Temple)") {
    // deku-ladder: WaterTemple_EyeSwitch_Focus is asked by the eye of room 0 and of room 21 (36 m apart), the Dark
    // Link room's door event by both its doors (51 m): which room played it is not known, so neither is started.
    CHECK(CoopLiveEvents::SpansRooms("WaterTemple_EyeSwitch_Focus", "WaterTemple"));
    CHECK(CoopLiveEvents::SpansRooms("WaterTemple_DarkLink_DoorMovement", "WaterTemple"));
    // Two askers in one room stay startable.
    CHECK_FALSE(CoopLiveEvents::SpansRooms("GerudoTrainingGround_10_AppearTreasureBox", "GerudoTrainingGround"));
    CHECK_FALSE(CoopLiveEvents::SpansRooms("SpiritTemple_Level_Room_19_SwitchOn_01", "SpiritTemple"));
    CHECK_FALSE(CoopLiveEvents::SpansRooms("InsideTheDekuTree_Gimmick_FallingLadder", "InsideTheDekuTree"));
    // The same name in two scenes is one place per scene.
    CHECK_FALSE(CoopLiveEvents::SpansRooms("ForestTemple_Room25_FirstTimeBLock", "ForestTemple"));
    int spanning = 0;
    for (const auto& p : CoopLiveEvents::Places()) {
        spanning += CoopLiveEvents::SpansRooms(p.event, p.scene) ? 1 : 0;
    }
    CHECK(spanning == 6);  // the Water Temple lines: 4 for the two doors, 2 for the two eyes
    CoopLiveEvents::Decider d;
    const std::vector<std::string> held{"WaterTemple_EyeSwitch_Focus"};
    CHECK_FALSE(d.Next(held, "WaterTemple", false, std::array<float, 3>{0.7f, 116.1f, -29.3f}).has_value());
    CHECK_FALSE(d.Next(held, "WaterTemple", false, std::array<float, 3>{-33.5f, 118.9f, -40.7f}).has_value());
}

TEST_CASE("live events: a place's own room, not a guess (Jabu-Jabu room 1's switch asker high on the wall)") {
    // deku-ladder LANE1 hs-and-gate: the players at the switch were in room 17, the asker's place was guessed in room 5
    // (nearer that room's placements), so the decider waited forever. Places carry their room (place_rooms.py).
    int known = 0;
    for (const auto& p : CoopLiveEvents::Places()) known += p.room >= 0 ? 1 : 0;
    CHECK(known == 190);  // round 5: ties and rooms our Link is (almost) never guessed in near the place stay -1
    const auto room_of_place = [](std::string_view event) {
        for (const auto& p : CoopLiveEvents::Places()) {
            if (p.event == event) return p.room;
        }
        return -2;
    };
    CHECK(room_of_place("InsideJabuJabuBellyRoom01StepSwitch") == 17);
    CHECK(room_of_place("InsideTheDekuTree_Gimmick_RoomG_WaterLevelDrop") == 6);
    CHECK(room_of_place("InsideTheDekuTree_Gimmick_FallingLadder") == 2);
    // Review round 5: a vote our Link near the place never reaches (one far member), or a tie, is not kept: guessed.
    CHECK(room_of_place("InsideGanonCastle_Dungeon_BarrierRemove_Water") == -1);   // voted 7, Link there: 5/6
    CHECK(room_of_place("InsideGanonCastle_Dungeon_BarrierRemove_Shadow") == -1);  // voted 9, 78 m off
    CHECK(room_of_place("FocusGimmick_GreenTentacleGimmick") == -1);               // a tie {3, 2}
    // Two known rooms decide SpansRooms: the Water Temple eyes' camera is in rooms 0 and 21.
    CHECK(room_of_place("WaterTemple_EyeSwitch_Focus") == 0);
    const CoopLiveEvents::RoomOf wrong_guess = [](const std::array<float, 3>& at) -> std::optional<int> {
        return at[1] > 105.0f ? 5 : 17;  // the asker's place (y 109.7) guessed in room 5; Link (y 102.5) in 17
    };
    CoopLiveEvents::Decider d;
    const std::vector<std::string> held{"InsideJabuJabuBellyRoom01StepSwitch"};
    CHECK(d.Next(held, "InsideJabuJabuBelly", false, std::array<float, 3>{10.2f, 102.4f, -51.4f}, &wrong_guess) ==
          std::optional<std::string>("InsideJabuJabuBellyRoom01StepSwitch"));
    // Still never through a wall: our Link in another room waits.
    CoopLiveEvents::Decider d2;
    const CoopLiveEvents::RoomOf elsewhere = [](const std::array<float, 3>&) -> std::optional<int> { return 5; };
    CHECK_FALSE(d2.Next(held, "InsideJabuJabuBelly", false, std::array<float, 3>{10.2f, 102.4f, -51.4f}, &elsewhere)
                    .has_value());
}

TEST_CASE("live events: every place is a shared gimmick event of a dungeon, in the scene its name says") {
    std::size_t deku = 0;
    for (const auto& p : CoopLiveEvents::Places()) {
        CHECK_FALSE(p.event.empty());
        CHECK(CoopDungeon::IsDungeonScene(p.scene));
        CHECK(std::isfinite(p.x));
        CHECK(std::isfinite(p.y));
        CHECK(std::isfinite(p.z));
        if (p.scene == "InsideTheDekuTree") {
            ++deku;
        }
    }
    CHECK(CoopLiveEvents::Places().size() == 204);
    CHECK(deku == 6);
}

TEST_CASE("live events: the requester makes the node's calls in order, with the name in the arg") {
    Mem m;
    m.Put64(kMain + addr::kManagerPtr, kHolder);
    m.Put64(kHolder, kManager);
    CoopLiveEvents::Requester r;
    CHECK_FALSE(r.Step(m, false, 0, kMain).has_value());  // nothing wanted
    r.Want("InsideTheDekuTree_Gimmick_FallingLadder");

    std::vector<std::uint64_t> order;
    auto call = r.Step(m, false, 0, kMain);
    while (call) {
        order.push_back(call->function - kMain);
        if (call->function == kMain + addr::kRequest) {
            CHECK(call->x[0] == kManager);
            CHECK(call->x[1] == kBlock);
            CHECK(m.Str(m.Get64(kBlock + addr::kArgName)) == "InsideTheDekuTree_Gimmick_FallingLadder");
        }
        if (call->function == kMain + addr::kStringFree) {
            CHECK(m.Get64(call->x[0]) == kMain + addr::kStringVtable);  // base vtable first
        }
        call = r.Step(m, true, Run(m, *call), kMain);
    }
    CHECK(order == std::vector<std::uint64_t>{addr::kMalloc, addr::kArgBuild, addr::kRequest, addr::kStringFree,
                                              addr::kStringFree});
    CHECK(r.Block() == kBlock);
    bool asked = false;
    for (const auto& n : r.TakeNotes()) asked |= n.find("asked of the game") != std::string::npos;
    CHECK(asked);

    // The next event reuses the block: no second malloc.
    r.Want("InsideTheDekuTree_Gimmick_FallingLadder");
    call = r.Step(m, false, 0, kMain);
    REQUIRE(call);
    CHECK(call->function == kMain + addr::kArgBuild);
}

TEST_CASE("live events: no manager or no malloc asks nothing and frees what was built") {
    Mem m;  // no event manager in memory
    CoopLiveEvents::Requester r;
    r.Want("E");
    std::vector<std::uint64_t> order;
    auto call = r.Step(m, false, 0, kMain);
    while (call) {
        order.push_back(call->function - kMain);
        call = r.Step(m, true, Run(m, *call), kMain);
    }
    CHECK(order == std::vector<std::uint64_t>{addr::kMalloc, addr::kArgBuild, addr::kStringFree, addr::kStringFree});

    CoopLiveEvents::Requester q;
    q.Want("E");
    call = q.Step(m, false, 0, kMain);
    REQUIRE(call);
    CHECK_FALSE(q.Step(m, true, 0, kMain).has_value());  // malloc gave nothing
    q.Want("F");
    CHECK_FALSE(q.Step(m, false, 0, kMain).has_value());  // off for the run
    CHECK_FALSE(q.Step(m, false, 0, 0).has_value());
}

TEST_CASE("live events: the names list from the environment") {
    CHECK(CoopLiveEvents::ParseNames("a, b ,,c") == std::set<std::string>{"a", "b", "c"});
    const auto all = CoopLiveEvents::ParseNames(" all ");  // every held gimmick event
    REQUIRE(all.has_value());
    CHECK(all->empty());
    CHECK(CoopLiveEvents::ParseNames("InsideTheDekuTree_Gimmick_FallingLadder") ==
          std::set<std::string>{"InsideTheDekuTree_Gimmick_FallingLadder"});
    // A value that names nothing is no event at all, never "all".
    CHECK_FALSE(CoopLiveEvents::ParseNames("").has_value());
    CHECK_FALSE(CoopLiveEvents::ParseNames(" , ").has_value());
    CHECK_FALSE(CoopLiveEvents::ParseNames(",,").has_value());
    CHECK(CoopLiveEvents::ParseNames("all, a") == std::set<std::string>{"all", "a"});  // only "all" alone
}

TEST_CASE("live events: a build without a name buffer still frees its members before the block is reused") {
    Mem m;
    m.Put64(kMain + addr::kManagerPtr, kHolder);
    m.Put64(kHolder, kManager);
    CoopLiveEvents::Requester r;
    r.Want("E");
    std::vector<std::uint64_t> order;
    auto call = r.Step(m, false, 0, kMain);
    while (call) {
        order.push_back(call->function - kMain);
        // The build leaves no name buffer this time.
        const std::uint64_t ret = call->function == kMain + addr::kArgBuild ? 0 : Run(m, *call);
        call = r.Step(m, true, ret, kMain);
    }
    CHECK(order == std::vector<std::uint64_t>{addr::kMalloc, addr::kArgBuild, addr::kStringFree, addr::kStringFree});
}

TEST_CASE("live events: a queued event waits while an event runs in the game") {
    Mem m;
    constexpr std::uint64_t kState = 0x9300000000;
    m.Put64(kMain + addr::kEventStatePtr, kState);
    m.Put64(kState + addr::kEventSession, 0x1234);  // an event runs
    m.Put64(kMain + addr::kManagerPtr, kHolder);
    m.Put64(kHolder, kManager);
    CoopLiveEvents::Requester r;
    r.Want("E");
    auto call = r.Step(m, false, 0, kMain);
    REQUIRE(call);  // the malloc may go first
    CHECK(call->function == kMain + addr::kMalloc);
    CHECK_FALSE(r.Step(m, true, Run(m, *call), kMain).has_value());  // no build while the event runs
    CHECK_FALSE(r.Step(m, false, 0, kMain).has_value());
    m.Put64(kState + addr::kEventSession, 0);  // it ended
    call = r.Step(m, false, 0, kMain);
    REQUIRE(call);
    CHECK(call->function == kMain + addr::kArgBuild);
}

TEST_CASE("live events: no scene read is the same visit, and an empty name is logged plainly") {
    CoopLiveEvents::Decider d;
    const std::vector<std::string> held{"InsideTheDekuTree_Gimmick_FallingLadder"};
    CHECK(d.Next(held, "InsideTheDekuTree", false, kSlingDoor).has_value());
    CHECK_FALSE(d.Next(held, "", false, kSlingDoor).has_value());
    CHECK_FALSE(d.Next(held, "InsideTheDekuTree", false, kSlingDoor).has_value());  // no second ask
    CoopLiveEvents::Requester r;
    r.Want("");
    const auto notes = r.TakeNotes();
    REQUIRE(notes.size() == 1);
    CHECK(notes[0] == "live event with no name not asked");
}

// ---------------------------------------- deku-dungeon-2: DUNGEON_EVENT (issues 176, 196)

namespace {

constexpr std::uint64_t kSession = 0x9300000000;
constexpr std::uint64_t kEvents = 0x9400000000;
constexpr std::uint64_t kEvent = 0x9500000000;
constexpr std::uint64_t kText = 0x9600000000;
constexpr std::uint64_t kInner = 0x9700000000;
const std::string kDeku = "InsideTheDekuTree";
const std::string kPlatform = "InsideTheDekuTree_Gimmick_RoomD_PlatformUp";
const std::string kLadderEvent = "InsideTheDekuTree_Gimmick_FallingLadder";
const std::array<float, 3> kInRoomD{-22.6f, 122.6f, -3.8f};

bool ReadMem(void* context, std::uint64_t address, void* out, std::size_t size) {
    return static_cast<Mem*>(context)->Read(address, out, size);
}

void Zero(Mem& m, std::uint64_t at, std::size_t n) {
    for (std::size_t i = 0; i < n; ++i) m.bytes[at + i] = 0;
}

void PutStr(Mem& m, std::uint64_t at, const std::string& s) {
    m.Write(at, s.c_str(), s.size() + 1);
}

// A running event: the session with one event, both blocks readable and empty.
Mem Running() {
    Mem m;
    m.Put64(kMain + addr::kEventStatePtr, kManager);
    m.Put64(kManager + addr::kEventSession, kSession);
    Zero(m, kSession, addr::kScanSession);
    Zero(m, kEvent, addr::kScanEvent);
    m.Put64(kSession + addr::kSessionEvents, kEvents);
    m.Put32(kSession + addr::kSessionCount, 1);
    m.Put32(kSession + addr::kSessionCurrent, 0);
    m.Put64(kEvents, kEvent);
    return m;
}

std::optional<std::string> Find(Mem& m, const std::vector<std::string_view>& names) {
    return CoopLiveEvents::FindRunningEvent(&ReadMem, &m, kMain, names);
}

} // namespace

TEST_CASE("live events: the Deku Tree's gimmick events with a place, each once") {
    const auto deku = CoopLiveEvents::EventsIn(kDeku);
    CHECK(std::count(deku.begin(), deku.end(), std::string_view(kPlatform)) == 1);
    CHECK(std::count(deku.begin(), deku.end(), std::string_view(kLadderEvent)) == 1);
    CHECK(CoopLiveEvents::EventsIn("NoSuchScene").empty());
}

TEST_CASE("live events: the running event's name is found in its event, its session or one step on") {
    const std::vector<std::string_view> names{kLadderEvent, kPlatform};
    // Not running: no session.
    Mem none;
    none.Put64(kMain + addr::kEventStatePtr, kManager);
    none.Put64(kManager + addr::kEventSession, 0);
    CHECK_FALSE(Find(none, names));
    // Running, no name anywhere.
    Mem m = Running();
    CHECK_FALSE(Find(m, names));
    // Inline in the event.
    PutStr(m, kEvent + 0x40, kPlatform);
    CHECK(Find(m, names) == kPlatform);
    // A longer name that only starts with a known one is not it.
    Mem longer = Running();
    PutStr(longer, kEvent + 0x40, kPlatform + "_Extra");
    CHECK_FALSE(Find(longer, names));
    // A word of the event points to it.
    Mem pointed = Running();
    PutStr(pointed, kText, kLadderEvent);
    pointed.Put64(kEvent + 0x18, kText);
    CHECK(Find(pointed, names) == kLadderEvent);
    // A word of the session points to it (the string ends right before unmapped memory).
    Mem session = Running();
    PutStr(session, kText, kPlatform);
    session.Put64(kSession + 0x200, kText);
    CHECK(Find(session, names) == kPlatform);
    // One step on from the event: event word -> object -> string.
    Mem inner = Running();
    Zero(inner, kInner, addr::kScanInner);
    PutStr(inner, kText, kPlatform);
    inner.Put64(kInner + 0x28, kText);
    inner.Put64(kEvent + 0x30, kInner);
    CHECK(Find(inner, names) == kPlatform);
    // No names asked: nothing read.
    CHECK_FALSE(Find(m, {}));
}

TEST_CASE("live events: the start watch looks for a while after an event starts, one name per event") {
    CoopLiveEvents::StartWatch w;
    int looked = 0;
    auto never = [&] { ++looked; return std::optional<std::string>{}; };
    CHECK_FALSE(w.Frame(false, never));
    CHECK(looked == 0);
    for (int i = 0; i < 100; ++i) {
        CHECK_FALSE(w.Frame(true, never));
    }
    CHECK(looked == CoopLiveEvents::StartWatch::kTries);  // then gives up for this event
    w.Frame(false, never);
    looked = 0;
    int found = 0;
    auto later = [&] { ++looked; return looked == 3 ? std::optional<std::string>(kPlatform) : std::nullopt; };
    for (int i = 0; i < 50; ++i) {
        if (w.Frame(true, later)) ++found;
    }
    CHECK(found == 1);
    CHECK(looked == 3);
}

TEST_CASE("live events: another player's start is offered at once near its place, our own never again") {
    // Issue 176 / Alex's play-test: the timed platforms came in B only after A's
    // cutscene ended (the played flag comes then). The start now comes first.
    CoopLiveEvents::Decider d;
    d.Started(kPlatform, kDeku);
    CHECK_FALSE(d.Next({}, kDeku, true, kInRoomD));                  // our own event runs: waits
    CHECK_FALSE(d.Next({}, kDeku, false, std::array<float, 3>{0, 0, 0}));  // far from it: waits
    CHECK(d.Next({}, kDeku, false, kInRoomD) == kPlatform);
    // Its played flag comes later: not asked twice in the visit.
    CHECK_FALSE(d.Next({kPlatform}, kDeku, false, kInRoomD));
    // Our own game started it: neither another player's start nor its flag asks it.
    CoopLiveEvents::Decider own;
    own.Ours(kPlatform, kDeku);
    own.Started(kPlatform, kDeku);
    CHECK_FALSE(own.Next({kPlatform}, kDeku, false, kInRoomD));
    // Our own start after theirs came: theirs is dropped.
    CoopLiveEvents::Decider both;
    both.Started(kPlatform, kDeku);
    both.Ours(kPlatform, kDeku);
    CHECK_FALSE(both.Next({}, kDeku, false, kInRoomD));
    // A start for another scene is forgotten when our scene is read.
    CoopLiveEvents::Decider other;
    other.Started(kPlatform, kDeku);
    CHECK_FALSE(other.Next({}, "KokiriForest", false, kInRoomD));
    CHECK_FALSE(other.Next({}, kDeku, false, kInRoomD));
    // Empty names or scenes are ignored.
    CoopLiveEvents::Decider empty;
    empty.Started("", kDeku);
    empty.Started(kPlatform, "");
    CHECK_FALSE(empty.Next({}, kDeku, false, kInRoomD));
}

TEST_CASE("live events: a waiting request is dropped when we left its scene, it is too old, or it was played") {
    CoopLiveEvents::Requester r;
    const auto none = [](const std::string&) { return false; };
    r.Want("Gimmick_A", "InsideTheDekuTree");                       // no age limit
    r.Want("Dm_Kokiri_0030", "KokiriForest", 1'000'000, 3'000'000);  // a story cutscene
    r.Want("Any");                                                   // no scene: kept
    REQUIRE(r.Waiting() == 3);

    // A load (scene not known): nothing dropped for the scene.
    r.Expire("", 2'000'000, none);
    CHECK(r.Waiting() == 3);
    // In the Kokiri Forest within 3 s: the gimmick of the Deku Tree goes.
    r.Expire("KokiriForest", 2'000'000, none);
    CHECK(r.Waiting() == 2);
    // Waited too long behind another event.
    r.Expire("KokiriForest", 4'000'000, none);
    CHECK(r.Waiting() == 1);
    // Played already (its flag came): gone too.
    r.Expire("KokiriForest", 4'000'000, [](const std::string& n) { return n == "Any"; });
    CHECK(r.Waiting() == 0);
    const auto notes = r.TakeNotes();
    REQUIRE(notes.size() == 3);
    CHECK(notes[0].find("Gimmick_A dropped before it was asked (we left its scene)") != std::string::npos);
    CHECK(notes[1].find("Dm_Kokiri_0030") != std::string::npos);
    CHECK(notes[1].find("waited too long") != std::string::npos);
    CHECK(notes[2].find("played already") != std::string::npos);
    // The same name asked twice waits once.
    r.Want("Again", "KokiriForest");
    r.Want("Again", "KokiriForest");
    CHECK(r.Waiting() == 1);
}

TEST_CASE("a gimmick event whose place is near but in another room waits for our room") {
    // The slingshot room's ladder: its asker is at -37.5 117.8 12.5. A Link
    // 11 m from it but in the room next door must not get the event: that
    // room is not loaded there, and the event's camera would show black.
    const std::vector<std::string> held{"InsideTheDekuTree_Gimmick_FallingLadder"};
    const std::array<float, 3> link{-37.5f, 117.8f, 1.5f};
    // deku-ladder: the place carries its own room (2, place_rooms.py); the guess is only asked for our Link.
    int link_room = 5;
    const CoopLiveEvents::RoomOf room_of = [&](const std::array<float, 3>& at) -> std::optional<int> {
        return at == link ? link_room : 9;  // a guess for the place would say 9: not used
    };
    CoopLiveEvents::Decider d;
    CHECK_FALSE(d.Next(held, "InsideTheDekuTree", false, link, &room_of).has_value());
    CHECK_FALSE(d.Next(held, "InsideTheDekuTree", false, link, &room_of).has_value());  // it waits
    link_room = 2;  // we walked in
    CHECK(d.Next(held, "InsideTheDekuTree", false, link, &room_of) ==
          std::optional<std::string>("InsideTheDekuTree_Gimmick_FallingLadder"));
}

TEST_CASE("a gimmick event starts by distance alone where a room is not known") {
    const std::vector<std::string> held{"InsideTheDekuTree_Gimmick_FallingLadder"};
    const std::array<float, 3> link{-37.5f, 117.8f, 1.5f};
    {
        const CoopLiveEvents::RoomOf none = [](const std::array<float, 3>&) { return std::optional<int>(); };
        CoopLiveEvents::Decider d;
        CHECK(d.Next(held, "InsideTheDekuTree", false, link, &none).has_value());
    }
    {
        // Our room known, the place's not: as before.
        const CoopLiveEvents::RoomOf half = [&](const std::array<float, 3>& at) {
            return at == link ? std::optional<int>(2) : std::optional<int>();
        };
        CoopLiveEvents::Decider d;
        CHECK(d.Next(held, "InsideTheDekuTree", false, link, &half).has_value());
    }
    {
        const CoopLiveEvents::RoomOf empty;  // no function at all
        CoopLiveEvents::Decider d;
        CHECK(d.Next(held, "InsideTheDekuTree", false, link, &empty).has_value());
    }
}

TEST_CASE("live events: the game's own requests reach every reader once, the newest kept") {
    CoopLiveEvents::GameRequests requests;
    std::uint64_t a = 0, b = 0;
    CHECK_FALSE(requests.Live());
    CHECK(requests.Since(a).empty());
    requests.Push("Dm_DekuTree_Ladder", true);
    requests.Push("Dm_SY_BancChangeGo", false);
    CHECK(requests.Live());
    auto got = requests.Since(a);
    REQUIRE(got.size() == 2);
    CHECK(std::string(got[0].name) == "Dm_DekuTree_Ladder");
    CHECK(got[0].taken);
    CHECK(std::string(got[1].name) == "Dm_SY_BancChangeGo");
    CHECK_FALSE(got[1].taken);
    CHECK(requests.Since(a).empty());  // each once
    requests.Push("Third", true);
    got = requests.Since(b);  // the second reader gets all three
    REQUIRE(got.size() == 3);
    CHECK(std::string(got[2].name) == "Third");
    got = requests.Since(a);
    REQUIRE(got.size() == 1);
    CHECK(std::string(got[0].name) == "Third");

    // A name longer than the buffer is cut, and still ends.
    requests.Push(std::string(300, 'x'), true);
    got = requests.Since(a);
    REQUIRE(got.size() == 1);
    CHECK(std::string(got[0].name).size() == sizeof got[0].name - 1);
    // A reader far behind gets the newest kKept only.
    for (int round = 0; round < 3; ++round) {
        for (int i = 0; i < 50; ++i) requests.Push("n" + std::to_string(round * 50 + i), true);
        requests.Since(a);
    }
    got = requests.Since(b);
    REQUIRE(got.size() == CoopLiveEvents::GameRequests::kKept);
    CHECK(std::string(got.back().name) == "n149");
    CHECK(std::string(got.front().name) == "n" + std::to_string(150 - CoopLiveEvents::GameRequests::kKept));
}

TEST_CASE("live events: the request that the manager took and that is one of ours names the start") {
    std::vector<CoopLiveEvents::GameRequest> requests(3);
    std::memcpy(requests[0].name, "Dm_Door", sizeof "Dm_Door");
    requests[0].taken = true;
    std::memcpy(requests[1].name, "Dm_DekuTree_Ladder", sizeof "Dm_DekuTree_Ladder");
    requests[1].taken = false;  // refused: an event was running
    std::memcpy(requests[2].name, "Dm_DekuTree_Web", sizeof "Dm_DekuTree_Web");
    requests[2].taken = true;
    const std::vector<std::string_view> names{"Dm_DekuTree_Ladder", "Dm_DekuTree_Web"};
    CHECK(CoopLiveEvents::RequestedOf(requests, names) == "Dm_DekuTree_Web");
    requests[1].taken = true;
    CHECK(CoopLiveEvents::RequestedOf(requests, names) == "Dm_DekuTree_Ladder");
    CHECK_FALSE(CoopLiveEvents::RequestedOf(requests, {"Dm_Other"}));
    CHECK_FALSE(CoopLiveEvents::RequestedOf({}, names));
}

TEST_CASE("live events: a start is given once, by the request when the wrap is there, else by the search") {
    using CoopLiveEvents::StartSource;
    int looked = 0;
    std::optional<std::string> in_session;
    const auto find = [&] {
        ++looked;
        return in_session;
    };
    // No wrap (the emulator, an older Hookshot): the search, as StartWatch alone.
    StartSource plain;
    CHECK_FALSE(plain.Frame(std::nullopt, false, false, find));
    in_session = "Ladder";
    CHECK(plain.Frame(std::nullopt, false, true, find) == "Ladder");
    CHECK_FALSE(plain.Frame(std::nullopt, false, true, find));
    CHECK(plain.ScanOnly() == 0);

    // The wrap: the request names it before the event runs; the search finding it then adds nothing.
    StartSource s;
    looked = 0;
    in_session.reset();
    CHECK(s.Frame(std::string("Ladder"), true, false, find) == "Ladder");
    CHECK_FALSE(s.Frame(std::nullopt, true, false, find));
    in_session = "Ladder";
    for (int i = 0; i < 40; ++i) CHECK_FALSE(s.Frame(std::nullopt, true, true, find));
    CHECK(looked >= 1);
    CHECK(s.ScanOnly() == 0);
    // The event ends; the same event asked again later is a new start.
    CHECK_FALSE(s.Frame(std::nullopt, true, false, find));
    CHECK(s.Frame(std::string("Ladder"), true, false, find) == "Ladder");
    for (int i = 0; i < 5; ++i) CHECK_FALSE(s.Frame(std::nullopt, true, true, find));
    CHECK_FALSE(s.Frame(std::nullopt, true, false, find));

    // deku-sync-fix: a start no request of ours named (a name left in the session): counted, never given.
    in_session = "Web";
    CHECK_FALSE(s.Frame(std::nullopt, true, true, find));
    CHECK(s.ScanOnly() == 1);
    CHECK_FALSE(s.Frame(std::nullopt, true, true, find));
    CHECK_FALSE(s.Frame(std::nullopt, true, false, find));

    // A request whose event runs only after kForgetFrames: the search gives that late start, once.
    CHECK(s.Frame(std::string("Web"), true, false, find) == "Web");
    for (int i = 0; i <= StartSource::kForgetFrames; ++i) CHECK_FALSE(s.Frame(std::nullopt, true, false, find));
    CHECK(s.Frame(std::nullopt, true, true, find) == "Web");
    CHECK(s.ScanOnly() == 1);
    CHECK_FALSE(s.Frame(std::nullopt, true, false, find));
    CHECK_FALSE(s.Frame(std::nullopt, true, true, find));  // the next event with the same name left: not given
    CHECK(s.ScanOnly() == 2);
}

TEST_CASE("deku-sync-fix: after a load or in a new scene, the event of the earlier load left in the session is not sent") {
    using CoopLiveEvents::StartSource;
    std::optional<std::string> in_session;
    const auto find = [&] { return in_session; };
    StartSource s;
    s.Scene("InsideTheDekuTree");
    // The previous run: the game asks for PlatformUp, it plays and ends.
    CHECK(s.Frame(std::string("PlatformUp"), true, false, find) == "PlatformUp");
    in_session = "PlatformUp";
    for (int i = 0; i < 20; ++i) CHECK_FALSE(s.Frame(std::nullopt, true, true, find));
    CHECK_FALSE(s.Frame(std::nullopt, true, false, find));
    // The title, then the save loads into the same dungeon: the session still names PlatformUp when a door's event runs.
    s.Scene("");
    s.Reset();
    s.Scene("InsideTheDekuTree");
    for (int i = 0; i < 20; ++i) CHECK_FALSE(s.Frame(std::nullopt, true, true, find));
    CHECK(s.ScanOnly() == 1);
    CHECK_FALSE(s.Frame(std::nullopt, true, false, find));
    // A request asked before the load, its event never ran: forgotten at the load.
    CHECK(s.Frame(std::string("Ladder"), true, false, find) == "Ladder");
    for (int i = 0; i <= StartSource::kForgetFrames; ++i) CHECK_FALSE(s.Frame(std::nullopt, true, false, find));
    s.Reset();
    in_session = "Ladder";
    CHECK_FALSE(s.Frame(std::nullopt, true, true, find));
    CHECK_FALSE(s.Frame(std::nullopt, true, false, find));
    // A scene change forgets it too.
    CHECK(s.Frame(std::string("Ladder"), true, false, find) == "Ladder");
    for (int i = 0; i <= StartSource::kForgetFrames; ++i) CHECK_FALSE(s.Frame(std::nullopt, true, false, find));
    s.Scene("DekuTreeBoss");
    CHECK_FALSE(s.Frame(std::nullopt, true, true, find));
    CHECK(s.ScanOnly() == 3);
    // A fresh request in this scene is still given at once.
    CHECK_FALSE(s.Frame(std::nullopt, true, false, find));
    CHECK(s.Frame(std::string("BossIn"), true, false, find) == "BossIn");
    // Without the wrap (the emulator) the search is the only way: given.
    StartSource plain;
    plain.Scene("InsideTheDekuTree");
    CHECK(plain.Frame(std::nullopt, false, true, find) == "Ladder");
}

namespace {

constexpr std::uint64_t kEntries = 0x9300000000;
constexpr std::uint64_t kNames = 0x9400000000;

// The build, with room for `capacity` arguments as the game's makes it: each entry's name buffer of 0x40 bytes.
std::uint64_t RunWithArgs(Mem& m, const CoopPuppet::Call& c, std::uint32_t capacity) {
    const std::uint64_t result = Run(m, c);
    if (c.function == kMain + addr::kArgBuild) {
        m.Put32(c.x[0] + addr::kArgCapacity, capacity);
        m.Put64(c.x[0] + addr::kArgEntries, kEntries);
        m.Put32(c.x[0] + addr::kArgCount, 0);
        for (std::uint32_t i = 0; i < capacity; ++i) {
            const std::uint64_t entry = kEntries + addr::kArgEntrySize * i;
            for (std::uint64_t b = 0; b < addr::kArgEntrySize; ++b) m.bytes[entry + b] = 0;
            for (std::uint64_t b = 0; b < 0x40; ++b) m.bytes[kNames + 0x40 * i + b] = 0;
            m.Put64(entry + addr::kEntryName, kNames + 0x40 * i);
            m.Put32(entry + addr::kEntryNameCap, 0x40);
        }
    }
    return result;
}

std::uint32_t Get32(Mem& m, std::uint64_t a) {
    std::uint32_t v = 0;
    m.Read(a, &v, 4);
    return v;
}

// A live actor for a starter (coop_actor_live.h): its record names it with its generation.
void PutStarter(Mem& m, std::uint64_t actor) {
    const std::uint64_t record = actor + 0x10000;
    m.Put32(actor + 0x18, 77);
    m.Put32(actor + 0x2c, 4);
    m.Put64(actor + 0x1b0, record);
    m.Put64(record + 0x40, actor);
    m.Put32(record + 0x48, 77);
}

} // namespace

TEST_CASE("live events: an event with arguments and a starter, as the game's map change is asked") {
    using Arg = CoopLiveEvents::Requester::Arg;
    Mem m;
    m.Put64(kMain + addr::kManagerPtr, kHolder);
    m.Put64(kHolder, kManager);
    CoopLiveEvents::Requester r;
    constexpr std::uint64_t kLink = 0x9500000000;
    PutStarter(m, kLink);
    r.WantWith("Dm_SY_BancChangeGo",
               {Arg{"NextBanc", std::string("HyruleField_Child"), false},
                Arg{"NextStartPos", std::string("HyruleField_FrontOfLostWoodBridge"), false},
                Arg{"BootEventName", std::string("Dm_SY_BancChangeArrive"), false},
                Arg{"IsCheckAir", std::nullopt, false}},
               kLink);
    // Asked again before it ran: one request, with the newer arguments.
    r.WantWith("Dm_SY_BancChangeGo",
               {Arg{"NextBanc", std::string("KokiriForest_Child"), false},
                Arg{"NextStartPos", std::string("LostWoodBridge_FrontOfHyruleField"), false},
                Arg{"BootEventName", std::string("Dm_SY_BancChangeArrive"), false},
                Arg{"IsCheckAir", std::nullopt, true}},
               kLink);
    CHECK(r.Waiting() == 1);

    std::vector<std::uint64_t> order;
    auto call = r.Step(m, false, 0, kMain);
    while (call) {
        order.push_back(call->function - kMain);
        if (call->function == kMain + addr::kMalloc) {
            CHECK(call->x[0] == addr::kArgSize + addr::kStringsSize);  // room for the strings after the arg
        }
        if (call->function == kMain + addr::kSetLink) {
            CHECK(call->x[0] == kBlock + addr::kArgMember2);
            CHECK(call->x[1] == kLink);
            CHECK(call->x[2] == 0);
        }
        if (call->function == kMain + addr::kRequest) {
            CHECK(m.Str(m.Get64(kBlock + addr::kArgName)) == "Dm_SY_BancChangeGo");
            REQUIRE(Get32(m, kBlock + addr::kArgCount) == 4);
            const char* names[] = {"NextBanc", "NextStartPos", "BootEventName", "IsCheckAir"};
            const char* texts[] = {"KokiriForest_Child", "LostWoodBridge_FrontOfHyruleField", "Dm_SY_BancChangeArrive"};
            for (std::uint32_t i = 0; i < 4; ++i) {
                const std::uint64_t entry = kEntries + addr::kArgEntrySize * i;
                CHECK(m.Str(kNames + 0x40 * i) == names[i]);
                if (i < 3) {
                    CHECK(Get32(m, entry + addr::kEntryType) == addr::kTypeString);
                    const std::uint64_t text = m.Get64(entry + addr::kEntryValue);
                    CHECK(text >= kBlock + addr::kArgStrings);  // in our block, after the arg: it stays
                    CHECK(text < kBlock + addr::kArgStrings + addr::kStringsSize);
                    CHECK(m.Str(text) == texts[i]);
                } else {
                    CHECK(Get32(m, entry + addr::kEntryType) == addr::kTypeBool);
                    CHECK(m.bytes[entry + addr::kEntryValue] == 1);
                }
            }
        }
        call = r.Step(m, true, RunWithArgs(m, *call, 8), kMain);
    }
    CHECK(order == std::vector<std::uint64_t>{addr::kMalloc, addr::kArgBuild, addr::kSetLink, addr::kRequest,
                                              addr::kStringFree, addr::kStringFree});

    // The next plain event carries nothing over: no link, no arguments.
    r.Want("InsideTheDekuTree_Gimmick_FallingLadder");
    order.clear();
    call = r.Step(m, false, 0, kMain);
    while (call) {
        order.push_back(call->function - kMain);
        if (call->function == kMain + addr::kRequest) CHECK(Get32(m, kBlock + addr::kArgCount) == 0);
        call = r.Step(m, true, RunWithArgs(m, *call, 8), kMain);
    }
    CHECK(order == std::vector<std::uint64_t>{addr::kArgBuild, addr::kRequest, addr::kStringFree, addr::kStringFree});
}

TEST_CASE("live events: a given starter that went while the ask waited is never linked, the event is asked without it") {
    // fix-crash-gohma-fight-update-0152: its memory in use again (the record names another), or no longer mapped.
    for (const bool reused : {true, false}) {
        Mem m;
        m.Put64(kMain + addr::kManagerPtr, kHolder);
        m.Put64(kHolder, kManager);
        constexpr std::uint64_t kLink = 0x9500000000;
        if (reused) {
            PutStarter(m, kLink);
            m.Put64(kLink + 0x10000 + 0x40, 0x9600000000);
        }
        CoopLiveEvents::Requester r;
        r.WantWith("Dm_SY_BancChangeGo", {}, kLink);
        std::vector<std::uint64_t> order;
        auto call = r.Step(m, false, 0, kMain);
        while (call) {
            order.push_back(call->function - kMain);
            call = r.Step(m, true, RunWithArgs(m, *call, 8), kMain);
        }
        CHECK(order == std::vector<std::uint64_t>{addr::kMalloc, addr::kArgBuild, addr::kRequest, addr::kStringFree,
                                                  addr::kStringFree});
    }
}

TEST_CASE("live events: arguments that do not fit the request are not asked, and what was built is freed") {
    using Arg = CoopLiveEvents::Requester::Arg;
    Mem m;
    m.Put64(kMain + addr::kManagerPtr, kHolder);
    m.Put64(kHolder, kManager);
    for (int which = 0; which < 3; ++which) {
        CoopLiveEvents::Requester r;
        std::vector<Arg> args{Arg{"NextBanc", std::string("A"), false}, Arg{"NextStartPos", std::string("B"), false}};
        if (which == 1) args[0].name = std::string(0x40, 'n');                 // a name past the entry's buffer
        if (which == 2) args[1].text = std::string(addr::kStringsSize, 't');   // a text past our strings' room
        r.WantWith("Dm_SY_BancChangeGo", args, 0);
        std::vector<std::uint64_t> order;
        auto call = r.Step(m, false, 0, kMain);
        while (call) {
            order.push_back(call->function - kMain);
            call = r.Step(m, true, RunWithArgs(m, *call, which == 0 ? 1 : 8), kMain);  // 0: room for one argument only
        }
        CHECK(order == std::vector<std::uint64_t>{addr::kMalloc, addr::kArgBuild, addr::kStringFree, addr::kStringFree});
        bool said = false;
        for (const auto& n : r.TakeNotes()) said |= n.find("do not fit") != std::string::npos;
        CHECK(said);
    }
}

TEST_CASE("live events: with no reader the ring keeps the newest requests and never stays full") {
    CoopLiveEvents::GameRequests requests;
    for (int i = 0; i < 1000; ++i) requests.Push("e" + std::to_string(i), true);  // nobody calls Since
    CHECK(requests.Seen() == 1000);
    CHECK(requests.Dropped() == 1000 - 64);
    std::uint64_t cursor = 0;
    const auto got = requests.Since(cursor);
    REQUIRE(got.size() == 64);
    CHECK(std::string(got.front().name) == "e936");
    CHECK(std::string(got.back().name) == "e999");
    requests.Push("after", true);
    const auto more = requests.Since(cursor);
    REQUIRE(more.size() == 1);
    CHECK(std::string(more[0].name) == "after");
}

namespace {
// A game actor list (CoopFairy::addr): each actor's node, name and place.
struct ActorList {
    Mem& m;
    std::uint64_t lists = 0x9600000000;
    std::uint64_t names = 0x9700000000;
    std::vector<std::uint64_t> nodes;
    explicit ActorList(Mem& mem) : m(mem) {
        namespace fa = CoopFairy::addr;
        constexpr std::uint64_t kActorManager = 0x9650000000;
        m.Put64(kMain + fa::kManagerPtr, kActorManager);
        m.Put64(kActorManager + fa::kLists, lists);
        m.Put64(lists + fa::kListHead, lists + fa::kListHead);  // empty ring
    }
    void Add(std::uint64_t actor, const std::string& name, std::array<float, 3> at, std::uint32_t state = 4) {
        namespace fa = CoopFairy::addr;
        const std::uint64_t head = lists + fa::kListHead;
        const std::uint64_t node = actor + fa::kActorNode;
        m.Put64(node + fa::kNodeOwner, actor);
        m.Put32(actor + fa::kActorState, state);
        const std::uint64_t text = names + 0x40 * nodes.size();
        m.Write(text, name.c_str(), name.size() + 1);
        m.Put64(actor + fa::kActorName, text);
        m.Write(actor + CoopPuppet::addr::kActorPosition, at.data(), sizeof at);
        // Push at the front of the ring.
        m.Put64(node, m.Get64(head));
        m.Put64(head, node);
        nodes.push_back(node);
    }
};
} // namespace

TEST_CASE("carried-warp-269: a room asker's refused event is asked again through its own performer, or not at all") {
    for (const char* const kind : {"EventRequestActor", "EventProxyRequestActor"}) {
        Mem m;
        m.Put64(kMain + addr::kManagerPtr, kHolder);
        m.Put64(kHolder, kManager);
        ActorList list(m);
        constexpr std::uint64_t kAsker = 0x9800000000, kParts = 0x9840000000, kPerformer = 0x9850000000;
        list.Add(kAsker, kind, {1.5f, 95.5f, -73.5f});
        PutStarter(m, kAsker);
        m.Put64(kAsker + CoopPuppet::addr::kActorParts, kParts);
        m.Put64(kParts + addr::kPerformerSlot, kPerformer);
        m.Put64(kPerformer + addr::kPerformerActor, kAsker);
        m.Put32(kPerformer + addr::kPerformerState, 3);   // busy
        CoopLiveEvents::Requester r;
        std::vector<std::uint64_t> order;
        std::uint64_t performer = 0;
        const auto run = [&] {
            order.clear();
            auto call = r.Step(m, false, 0, kMain);
            while (call) {
                order.push_back(call->function - kMain);
                if (call->function == kMain + addr::kPerformerRequest) performer = call->x[0];
                call = r.Step(m, true, RunWithArgs(m, *call, 8), kMain);
            }
        };
        r.WantWith("Gimmick_Story", {}, kAsker, true);
        run();
        CHECK(order == std::vector<std::uint64_t>{addr::kMalloc});
        CHECK(r.Waiting() == 1);
        m.Put32(kPerformer + addr::kPerformerState, 0);
        run();
        CHECK(order == std::vector<std::uint64_t>{addr::kPerformerRequest});
        CHECK(performer == kPerformer);
        // Gone while the ask waited: not asked by name alone.
        r.WantWith("Gimmick_Story", {}, kAsker, true);
        m.Put64(kAsker + 0x10000 + 0x40, 0x9600000000);
        run();
        CHECK(order.empty());
        CHECK(r.Waiting() == 0);
    }
}

TEST_CASE("live events: a room gimmick event is started by our room's asker, so the room's graph moves") {
    Mem m;
    m.Put64(kMain + addr::kManagerPtr, kHolder);
    m.Put64(kHolder, kManager);
    ActorList list(m);
    constexpr std::uint64_t kAsker = 0x9800000000, kOtherAsker = 0x9810000000, kLift = 0x9820000000,
                            kGone = 0x9830000000;
    // The compass room's asker at its place, the slingshot room's elsewhere, a lift on the place, a dead asker.
    list.Add(kAsker, "EventRequestActor", {-22.62f, 122.58f, -3.81f});
    list.Add(kOtherAsker, "EventRequestActor", {-37.5f, 117.8f, 12.5f});
    list.Add(kLift, "Obj_InsideTheDekuTree_ElevatorLift_A_01", {-22.6f, 122.6f, -3.8f});
    list.Add(kGone, "EventRequestActor", {-22.6f, 122.6f, -3.8f}, 2);

    const std::array<std::string_view, 1> names{"EventRequestActor"};
    CHECK(CoopLiveEvents::NearestActor(m, kMain, CoopLiveEvents::kAskerNames, {-22.6f, 122.6f, -3.8f}, 1.0f) ==
          kAsker);
    CHECK(CoopLiveEvents::NearestActor(m, kMain, names, {-22.6f, 122.6f, -3.8f}, 0.001f) == 0);
    CHECK(CoopLiveEvents::NearestActor(m, kMain, names, {0.0f, 0.0f, 0.0f}, 1.0f) == 0);

    CoopLiveEvents::Requester r;
    r.WantFromRoom("InsideTheDekuTree_Gimmick_RoomD_PlatformUp", "InsideTheDekuTree");
    r.WantFromRoom("InsideTheDekuTree_Gimmick_RoomD_PlatformUp", "InsideTheDekuTree");  // once
    CHECK(r.Waiting() == 1);
    std::vector<std::uint64_t> order;
    auto call = r.Step(m, false, 0, kMain);
    while (call) {
        order.push_back(call->function - kMain);
        if (call->function == kMain + addr::kSetLink) {
            CHECK(call->x[0] == kBlock + addr::kArgMember2);
            CHECK(call->x[1] == kAsker);
        }
        call = r.Step(m, true, Run(m, *call), kMain);
    }
    CHECK(order == std::vector<std::uint64_t>{addr::kMalloc, addr::kArgBuild, addr::kSetLink, addr::kRequest,
                                              addr::kStringFree, addr::kStringFree});
    bool said = false;
    for (const auto& n : r.TakeNotes()) said |= n.find("started by our room's asker at -22.6 122.6 -3.8") != std::string::npos;
    CHECK(said);

    // No asker here (its room not loaded, or deleted by the room's clear flag): not asked at all, and said so
    // (dungeon-sync-b: a start by name only plays the camera and kept the Lizalfos room's shutter shut).
    r.WantFromRoom("InsideTheDekuTree_Gimmick_CandleAndSpiderWeb", "InsideTheDekuTree");
    order.clear();
    call = r.Step(m, false, 0, kMain);
    while (call) {
        order.push_back(call->function - kMain);
        call = r.Step(m, true, Run(m, *call), kMain);
    }
    CHECK(order.empty());
    CHECK(r.Waiting() == 0);
    said = false;
    for (const auto& n : r.TakeNotes()) said |= n.find("no asker actor within 1 m of its places here: not asked") != std::string::npos;
    CHECK(said);

    // A plain Want (a story cutscene) never looks for an asker.
    r.Want("InsideTheDekuTree_Gimmick_RoomD_PlatformUp");
    order.clear();
    call = r.Step(m, false, 0, kMain);
    while (call) {
        order.push_back(call->function - kMain);
        call = r.Step(m, true, Run(m, *call), kMain);
    }
    CHECK(order == std::vector<std::uint64_t>{addr::kArgBuild, addr::kRequest, addr::kStringFree, addr::kStringFree});
}

TEST_CASE("deku-sync-fix: a late request is given only for a while, and the title and a new session forget it") {
    using CoopLiveEvents::StartSource;
    std::optional<std::string> in_session = "Ladder";
    const auto find = [&] { return in_session; };
    const auto asked_long_ago = [&](StartSource& s) {
        CHECK(s.Frame(std::string("Ladder"), true, false, find) == "Ladder");
        for (int i = 0; i <= StartSource::kForgetFrames; ++i) CHECK_FALSE(s.Frame(std::nullopt, true, false, find));
    };
    // Asked, never ran, and then nothing for kPendingFrames more: too old, a later find is not sent.
    StartSource s;
    s.Scene("InsideTheDekuTree");
    asked_long_ago(s);
    for (int i = 0; i < StartSource::kPendingFrames; ++i) CHECK_FALSE(s.Frame(std::nullopt, true, false, find));
    CHECK_FALSE(s.Frame(std::nullopt, true, true, find));
    CHECK(s.ScanOnly() == 1);
    // Still within its time: given.
    StartSource young;
    young.Scene("InsideTheDekuTree");
    asked_long_ago(young);
    for (int i = 0; i < StartSource::kPendingFrames - 10; ++i) CHECK_FALSE(young.Frame(std::nullopt, true, false, find));
    CHECK(young.Frame(std::nullopt, true, true, find) == "Ladder");

    // The title (no scene for kTitleFrames) forgets it, once; a short load does not.
    StartSource t;
    t.Scene("InsideTheDekuTree");
    asked_long_ago(t);
    for (int i = 0; i < StartSource::kTitleFrames - 1; ++i) CHECK_FALSE(t.NoScene(false));
    CHECK_FALSE(t.NoScene(true));  // a load between rooms: the scene back
    for (int i = 0; i < StartSource::kTitleFrames - 1; ++i) CHECK_FALSE(t.NoScene(false));
    CHECK(t.NoScene(false));
    CHECK_FALSE(t.NoScene(false));  // once
    t.Scene("InsideTheDekuTree");   // the same dungeon again after the title: still forgotten
    CHECK_FALSE(t.Frame(std::nullopt, true, true, find));
    CHECK(t.ScanOnly() == 1);

    // A new co-op session (the hook calls Reset when welcomed or reconnected) forgets it too.
    StartSource n;
    n.Scene("InsideTheDekuTree");
    asked_long_ago(n);
    n.Reset();
    CHECK_FALSE(n.Frame(std::nullopt, true, true, find));
    CHECK(n.ScanOnly() == 1);
}

TEST_CASE("deku-sync-fix: our room's asker asks the event itself (its performer's own request), so the flow binds it") {
    Mem m;
    m.Put64(kMain + addr::kManagerPtr, kHolder);
    m.Put64(kHolder, kManager);
    ActorList list(m);
    constexpr std::uint64_t kAsker = 0x9800000000, kParts = 0x9840000000, kPerformer = 0x9850000000;
    list.Add(kAsker, "EventRequestActor", {-22.62f, 122.58f, -3.81f});
    m.Put64(kAsker + CoopPuppet::addr::kActorParts, kParts);
    m.Put64(kParts + addr::kPerformerSlot, kPerformer);
    m.Put64(kPerformer + addr::kPerformerActor, kAsker);
    m.Put32(kPerformer + addr::kPerformerState, 0);

    const auto run = [&](CoopLiveEvents::Requester& r, std::vector<std::uint64_t>& order, std::string& name) {
        order.clear();
        auto call = r.Step(m, false, 0, kMain);
        while (call) {
            order.push_back(call->function - kMain);
            if (call->function == kMain + addr::kPerformerRequest) {
                CHECK(call->x[0] == kPerformer);
                name = m.Str(m.Get64(call->x[1]));  // the address of a char*, as the game's callers pass
            }
            call = r.Step(m, true, Run(m, *call), kMain);
        }
    };
    CoopLiveEvents::Requester r;
    std::vector<std::uint64_t> order;
    std::string name;
    r.WantFromRoom("InsideTheDekuTree_Gimmick_RoomD_PlatformUp", "InsideTheDekuTree");
    run(r, order, name);
    // No build, no link, no frees: the performer's call makes and frees its own request.
    CHECK(order == std::vector<std::uint64_t>{addr::kMalloc, addr::kPerformerRequest});
    CHECK(name == "InsideTheDekuTree_Gimmick_RoomD_PlatformUp");
    bool said = false;
    for (const auto& n : r.TakeNotes()) said |= n.find("asked by our room's asker itself (result 1)") != std::string::npos;
    CHECK(said);

    // The asker busy in an event (state 3): linked as before, and said so.
    m.Put32(kPerformer + addr::kPerformerState, 3);
    r.WantFromRoom("InsideTheDekuTree_Gimmick_RoomD_PlatformUp", "InsideTheDekuTree");
    run(r, order, name);
    CHECK(order == std::vector<std::uint64_t>{addr::kArgBuild, addr::kSetLink, addr::kRequest, addr::kStringFree,
                                              addr::kStringFree});
    said = false;
    for (const auto& n : r.TakeNotes()) said |= n.find("busy (state 3)") != std::string::npos;
    CHECK(said);

    // A performer that is not the asker's own (another actor's, a stale slot): never asked through; linked.
    m.Put32(kPerformer + addr::kPerformerState, 0);
    m.Put64(kPerformer + addr::kPerformerActor, 0x9860000000);
    r.WantFromRoom("InsideTheDekuTree_Gimmick_RoomD_PlatformUp", "InsideTheDekuTree");
    run(r, order, name);
    CHECK(order == std::vector<std::uint64_t>{addr::kArgBuild, addr::kSetLink, addr::kRequest, addr::kStringFree,
                                              addr::kStringFree});
    // The player's slot (+0x90) is the second place looked at.
    m.Put64(kParts + addr::kPerformerSlot, 0);
    m.Put64(kParts + addr::kPerformerSlotAlt, kPerformer);
    m.Put64(kPerformer + addr::kPerformerActor, kAsker);
    r.WantFromRoom("InsideTheDekuTree_Gimmick_RoomD_PlatformUp", "InsideTheDekuTree");
    run(r, order, name);
    CHECK(order == std::vector<std::uint64_t>{addr::kPerformerRequest});
}

TEST_CASE("fix-ganon-p2-starter-0144 P1: Ganon's settings are asked by our own body's performer, once, never by name") {
    Mem m;
    m.Put64(kMain + addr::kManagerPtr, kHolder);
    m.Put64(kHolder, kManager);
    ActorList list(m);
    constexpr std::uint64_t kGanon = 0x9800000000, kParts = 0x9840000000, kPerformer = 0x9850000000;
    constexpr std::uint64_t kSecond = 0x9880000000, kParts2 = 0x98c0000000, kPerformer2 = 0x98d0000000;
    list.Add(kGanon, "Enemy_DungeonBoss_Ganon", {0, 0, 0});
    m.Put64(kGanon + CoopPuppet::addr::kActorParts, kParts);
    m.Put64(kParts + addr::kPerformerSlot, kPerformer);
    m.Put64(kPerformer + addr::kPerformerActor, kGanon);
    m.Put32(kPerformer + addr::kPerformerState, 0);

    std::vector<std::uint64_t> order;
    std::string name;
    std::uint64_t performer = 0;
    const auto run = [&](CoopLiveEvents::Requester& r) {
        order.clear();
        auto call = r.Step(m, false, 0, kMain);
        while (call) {
            order.push_back(call->function - kMain);
            if (call->function == kMain + addr::kPerformerRequest) {
                performer = call->x[0];
                name = m.Str(m.Get64(call->x[1]));
            }
            call = r.Step(m, true, Run(m, *call), kMain);
        }
    };
    const auto said = [](CoopLiveEvents::Requester& r, const std::string& what) {
        int n = 0;
        for (const auto& line : r.TakeNotes()) n += line.find(what) != std::string::npos ? 1 : 0;
        return n;
    };

    // (1) GetMasterSword with our Ganon here: his performer asks it; no build, no link, no request by name.
    CoopLiveEvents::Requester r;
    r.WantByBody("InsideGanonCastle_Dungeon_Boss_GetMasterSword", "GanonStage", 0, 0, "Enemy_DungeonBoss_Ganon");
    run(r);
    CHECK(order == std::vector<std::uint64_t>{addr::kMalloc, addr::kPerformerRequest});
    CHECK(performer == kPerformer);
    CHECK(name == "InsideGanonCastle_Dungeon_Boss_GetMasterSword");
    CHECK(said(r, "asked by its starter Enemy_DungeonBoss_Ganon itself (result 1)") == 1);
    CHECK(r.Waiting() == 0);

    // (2) The second half's settings take the second half's body (the first half is not it: exact name).
    list.Add(kSecond, "Enemy_DungeonBoss_Ganon_SecondHalfBattle", {0, 0, 0});
    m.Put64(kSecond + CoopPuppet::addr::kActorParts, kParts2);
    m.Put64(kParts2 + addr::kPerformerSlot, kPerformer2);
    m.Put64(kPerformer2 + addr::kPerformerActor, kSecond);
    m.Put32(kPerformer2 + addr::kPerformerState, 0);
    for (const char* s : {"InsideGanonCastle_Dungeon_BossDie_2", "InsideGanonCastle_Dungeon_BossBind0"}) {
        r.WantByBody(s, "GanonStage", 0, 0, "Enemy_DungeonBoss_Ganon_SecondHalfBattle");
        run(r);
        CHECK(order == std::vector<std::uint64_t>{addr::kPerformerRequest});
        CHECK(performer == kPerformer2);
        CHECK(name == s);
    }

    // (3) The body gone (not present: deleted, dying away) or never made: no call at all, one note, dropped.
    m.Put32(kSecond + CoopFairy::addr::kActorState, 2);
    r.TakeNotes();
    r.WantByBody("InsideGanonCastle_Dungeon_BossDie_2", "GanonStage", 0, 0, "Enemy_DungeonBoss_Ganon_SecondHalfBattle");
    run(r);
    CHECK(order.empty());
    CHECK(r.Waiting() == 0);
    CHECK(said(r, "its starter Enemy_DungeonBoss_Ganon_SecondHalfBattle is not here") == 1);
    // ... and a body with no performer we trust (a stale slot): no call either.
    m.Put64(kPerformer + addr::kPerformerActor, 0x9860000000);
    r.WantByBody("InsideGanonCastle_Dungeon_Boss_GetMasterSword", "GanonStage", 0, 0, "Enemy_DungeonBoss_Ganon");
    run(r);
    CHECK(order.empty());
    CHECK(said(r, "has no event performer we know: not asked") == 1);
    m.Put64(kPerformer + addr::kPerformerActor, kGanon);

    // (4) Its performer busy (state 3): nothing asked, kept, one note; once free: asked exactly once.
    m.Put32(kPerformer + addr::kPerformerState, 3);
    r.WantByBody("InsideGanonCastle_Dungeon_Boss_GetMasterSword", "GanonStage", 0, 0, "Enemy_DungeonBoss_Ganon");
    for (int i = 0; i < 5; ++i) {
        run(r);
        CHECK(order.empty());
        CHECK(r.Waiting() == 1);
    }
    CHECK(said(r, "is busy (state 3): asked once it is free") == 1);
    m.Put32(kPerformer + addr::kPerformerState, 0);
    run(r);
    CHECK(order == std::vector<std::uint64_t>{addr::kPerformerRequest});
    run(r);
    CHECK(order.empty());
    CHECK(r.Waiting() == 0);

    // (5) Every other event keeps its ask: the sisters' merge by name, as today.
    r.Want("SageOfSpirit_BossChange");
    run(r);
    CHECK(order == std::vector<std::uint64_t>{addr::kArgBuild, addr::kRequest, addr::kStringFree, addr::kStringFree});
}

TEST_CASE("live events: an asker deleted between the pick and the link is not handed to the game, nor asked by name") {
    Mem m;
    m.Put64(kMain + addr::kManagerPtr, kHolder);
    m.Put64(kHolder, kManager);
    ActorList list(m);
    constexpr std::uint64_t kAsker = 0x9800000000;
    list.Add(kAsker, "EventRequestActor", {-37.5f, 117.8f, 12.5f});
    CoopLiveEvents::Requester r;
    r.WantFromRoom("InsideTheDekuTree_Gimmick_FallingLadder", "InsideTheDekuTree");
    std::vector<std::uint64_t> order;
    auto call = r.Step(m, false, 0, kMain);
    while (call) {
        order.push_back(call->function - kMain);
        const std::uint64_t x0 = Run(m, *call);
        if (call->function == kMain + addr::kArgBuild) {
            m.Put32(kAsker + CoopFairy::addr::kActorState, 2);  // the room graph's Logic_Delete, this frame
        }
        call = r.Step(m, true, x0, kMain);
    }
    // cutscene-bleed (#251): not asked by name alone either (it would only hold our game): what was built is freed.
    CHECK(order == std::vector<std::uint64_t>{addr::kMalloc, addr::kArgBuild, addr::kStringFree, addr::kStringFree});
    bool said = false;
    for (const auto& n : r.TakeNotes()) {
        said |= n.find("asker went away before the link: not asked") != std::string::npos;
    }
    CHECK(said);
}

TEST_CASE("cutscene-bleed: a start decided in a room waits while our Link is in another room, then may be asked") {
    CoopLiveEvents::Requester r;
    const auto none = [](const std::string&) { return false; };
    int here = 0;
    const auto away = [&](int room) { return room != here; };
    // A story cutscene joined in room 0 (the joiner's same-room check), a gimmick decided in room 0, one with no room.
    r.Want("Dm_Story", "InsideTheDekuTree", 1'000'000, 3'000'000, 0);
    r.WantFromRoom("InsideTheDekuTree_Gimmick_FallingLadder", "InsideTheDekuTree", 0);
    r.Want("Boss_Intro", "InsideTheDekuTree", 1'000'000, 3'000'000);
    REQUIRE(r.Waiting() == 3);
    r.Expire("InsideTheDekuTree", 1'500'000, none, away);
    CHECK(r.TakeNotes().empty());
    // Through the door into room 1 while they waited behind the door's event: kept, but held (one note each).
    here = 1;
    r.Expire("InsideTheDekuTree", 1'600'000, none, away);
    r.Expire("InsideTheDekuTree", 1'700'000, none, away);
    CHECK(r.Waiting() == 3);
    auto notes = r.TakeNotes();
    REQUIRE(notes.size() == 2);
    CHECK(notes[0].find("Dm_Story waits: our Link is in another room") != std::string::npos);
    CHECK(notes[1].find("FallingLadder waits") != std::string::npos);
    // Back in room 0: may be asked again.
    here = 0;
    r.Expire("InsideTheDekuTree", 1'800'000, none, away);
    notes = r.TakeNotes();
    REQUIRE(notes.size() == 2);
    CHECK(notes[0].find("Dm_Story may be asked again") != std::string::npos);
    // Age, scene and played rules still drop a held start: the story join gets too old in room 1.
    here = 1;
    r.Expire("InsideTheDekuTree", 4'500'000, none, away);
    CHECK(r.Waiting() == 1);  // the gimmick (no age limit) waits on; Dm_Story and Boss_Intro too old
    r.Expire("DekuTreeBoss", 4'600'000, none, away);
    CHECK(r.Waiting() == 0);
}

namespace {
// The calls one frame's Steps make (the caller's loop), as offsets from kMain.
std::vector<std::uint64_t> OneFrame(Mem& m, CoopLiveEvents::Requester& r) {
    std::vector<std::uint64_t> order;
    auto call = r.Step(m, false, 0, kMain);
    while (call) {
        order.push_back(call->function - kMain);
        call = r.Step(m, true, Run(m, *call), kMain);
    }
    return order;
}
bool Asked(const std::vector<std::uint64_t>& order) {
    return std::count(order.begin(), order.end(), addr::kRequest) == 1;
}
}  // namespace

TEST_CASE("cutscene-bleed: decided in room 1, Link in room 2: not asked, back in room 1: asked once") {
    Mem m;
    m.Put64(kMain + addr::kManagerPtr, kHolder);
    m.Put64(kHolder, kManager);
    CoopLiveEvents::Requester r;
    const auto none = [](const std::string&) { return false; };
    r.Want("Dm_Story", "InsideTheDekuTree", 1'000'000, 30'000'000, 1);
    // Our Link went through the door into room 2 while it waited (the door's event ran): not asked, kept.
    r.Expire("InsideTheDekuTree", 1'500'000, none, [](int room) { return room != 2; });
    for (int frame = 0; frame < 3; ++frame) {
        CHECK_FALSE(Asked(OneFrame(m, r)));
    }
    CHECK(r.Waiting() == 1);
    // Back in room 1 (same visit): asked once, then gone.
    r.Expire("InsideTheDekuTree", 2'000'000, none, [](int room) { return room != 1; });
    CHECK(Asked(OneFrame(m, r)));
    CHECK(r.Waiting() == 0);
    CHECK_FALSE(Asked(OneFrame(m, r)));
}

TEST_CASE("cutscene-bleed: nothing is asked while our teleport is under way, kept for after the trip (#197)") {
    Mem m;
    m.Put64(kMain + addr::kManagerPtr, kHolder);
    m.Put64(kHolder, kManager);
    CoopLiveEvents::Requester r;
    r.Want("Boss_Intro", "InsideTheDekuTree", 1'000'000, 30'000'000);
    r.Pause(true);
    r.Pause(true);
    CHECK_FALSE(Asked(OneFrame(m, r)));
    CHECK(r.Waiting() == 1);
    r.Pause(false);
    const auto notes = r.TakeNotes();
    REQUIRE(notes.size() == 2);
    CHECK(notes[0].find("paused: our teleport is under way") != std::string::npos);
    CHECK(notes[1].find("resume") != std::string::npos);
    CHECK(Asked(OneFrame(m, r)));
    CHECK(r.Waiting() == 0);
}

TEST_CASE("cutscene-bleed: a held start does not block one of our room behind it") {
    Mem m;
    m.Put64(kMain + addr::kManagerPtr, kHolder);
    m.Put64(kHolder, kManager);
    CoopLiveEvents::Requester r;
    const auto none = [](const std::string&) { return false; };
    r.Want("Dm_Other_Room", "InsideTheDekuTree", 1'000'000, 30'000'000, 1);
    r.Want("Dm_Our_Room", "InsideTheDekuTree", 1'000'000, 30'000'000, 2);
    r.Expire("InsideTheDekuTree", 1'500'000, none, [](int room) { return room != 2; });
    CHECK(Asked(OneFrame(m, r)));
    CHECK(r.Waiting() == 1);  // the held one is still there
}

TEST_CASE("intro-ocarina: while the game runs another event it asked for, a story name left in the session is not given") {
    using CoopLiveEvents::StartSource;
    // The game asks for a pickup's event (not one of ours); the session still holds Saria's gift's name.
    std::vector<CoopLiveEvents::GameRequest> asked(1);
    std::memcpy(asked[0].name, "DmF_GetItem", sizeof "DmF_GetItem");
    asked[0].taken = true;
    const std::vector<std::string_view> names{"Dm_Kokiri_0150", "Dm_Kokiri_0050"};
    CHECK(CoopLiveEvents::RequestedOtherOf(asked, names));
    CHECK_FALSE(CoopLiveEvents::RequestedOf(asked, names));
    asked[0].taken = false;  // refused by the manager: nothing runs from it
    CHECK_FALSE(CoopLiveEvents::RequestedOtherOf(asked, names));
    asked[0].taken = true;
    std::vector<CoopLiveEvents::GameRequest> ours(1);
    std::memcpy(ours[0].name, "Dm_Kokiri_0050", sizeof "Dm_Kokiri_0050");
    ours[0].taken = true;
    CHECK_FALSE(CoopLiveEvents::RequestedOtherOf(ours, names));
    CHECK_FALSE(CoopLiveEvents::RequestedOtherOf({}, names));

    std::optional<std::string> in_session = "Dm_Kokiri_0150";
    const auto find = [&] { return in_session; };
    StartSource s;
    CHECK_FALSE(s.Frame(std::nullopt, true, true, false, find));  // asked, not running yet
    for (int i = 0; i < 40; ++i) CHECK_FALSE(s.Frame(std::nullopt, false, true, true, find));
    CHECK(s.Refused() == 1);
    CHECK(s.ScanOnly() == 0);
    // That event over: a start no request named is still not given (deku-sync-fix), only counted.
    CHECK_FALSE(s.Frame(std::nullopt, false, true, false, find));
    CHECK_FALSE(s.Frame(std::nullopt, false, true, true, find));
    CHECK(s.ScanOnly() == 1);
    CHECK_FALSE(s.Frame(std::nullopt, false, true, false, find));
    // A request for one of ours in the same frames still names it.
    CHECK(s.Frame(std::string("Dm_Kokiri_0050"), true, true, false, find) == "Dm_Kokiri_0050");
    // Without the wrap (the emulator) `other` cannot be known and is ignored.
    StartSource plain;
    CHECK(plain.Frame(std::nullopt, true, false, true, find) == "Dm_Kokiri_0150");
}

// design-boss-door-entry-0142 phase 0: the boss doors table (coop_live_places.cpp kBossDoors, boss_doors.py).
TEST_CASE("boss doors: one row per boss room, in the room's scene, appear setting as the room's appear bodies") {
    const auto doors = CoopLiveEvents::BossDoors();
    REQUIRE(doors.size() == CoopBoss::Rooms().size());
    REQUIRE(doors.size() == 8);
    for (std::uint8_t i = 0; i < doors.size(); ++i) {
        const auto& d = doors[i];
        CAPTURE(d.scene);
        CHECK(d.boss == i);
        CHECK(CoopLiveEvents::BossDoorOf(i) == &d);
        const auto* room = CoopBoss::RoomByIndex(i);
        REQUIRE(room != nullptr);
        CHECK(d.scene == room->scene);
        CHECK(d.door != 0);
        CHECK(std::isfinite(d.x));
        CHECK(std::abs(std::hypot(d.forward_x, d.forward_z) - 1.0f) < 0.02f);
        CHECK_FALSE((d.shutter_event.empty() && d.normal_event.empty()));
        // A placed boss (Gohma) has no appear setting; every event-appear boss has one (row 361).
        CHECK(d.appear.empty() == CoopBoss::AppearBodies(*room).empty());
        if (d.door_asks_appear) {
            CHECK((d.shutter_event == d.appear || d.normal_event == d.appear));
        }
    }
    CHECK(CoopLiveEvents::BossDoorOf(8) == nullptr);
    // Only Jabu-Jabu's door asks the appear setting itself; the others' is asked by an asker in the room.
    CHECK(doors[2].door_asks_appear);
    CHECK(doors[2].appear == "Get_StoneOfWater_BossAppear");
}

TEST_CASE("boss doors: a lock is the door's boss lock, following the door's shared IsChainLockDoorOpen Bool") {
    std::set<std::uint8_t> locked;
    for (const auto& d : CoopLiveEvents::BossDoors()) {
        if (d.lock == 0) {
            continue;
        }
        CAPTURE(d.scene);
        locked.insert(d.boss);
        const auto* lock = CoopDungeon::LockDoorOf(d.lock);
        REQUIRE(lock != nullptr);
        CHECK(lock->boss);
        CHECK_FALSE(d.chain_event.empty());
        const auto flags = CoopDungeon::LockDoorFlags();
        const auto it = std::find_if(flags.begin(), flags.end(), [&](const auto& f) { return f.hash == lock->flag; });
        REQUIRE(it != flags.end());
        CHECK(it->door == d.door);
        CHECK(it->boss);
        CHECK(std::string_view(it->scene) == d.scene);
    }
    // Forest, Fire, Water, Shadow: the boss key's door. Spirit's boss-key door is not the Twinrova room's own
    // door (it leads to room 32, 81 units from the room's centre): its entry door has no lock.
    CHECK(locked == std::set<std::uint8_t>{3, 4, 5, 6});
}

TEST_CASE("boss doors: no door or appear event is a shared played event (a door entry is one game's own)") {
    std::set<std::string_view> names;
    for (const auto& d : CoopLiveEvents::BossDoors()) {
        for (auto n : {d.shutter_event, d.normal_event, d.chain_event, d.appear}) {
            if (!n.empty()) {
                names.insert(n);
            }
        }
    }
    for (const auto& p : CoopLiveEvents::Places()) {
        CHECK(names.count(p.event) == 0);
    }
    for (const auto& f : CoopDungeon::Flags()) {
        CHECK(names.count(CoopDungeon::EventOf(f.hash)) == 0);
    }
}

TEST_CASE("boss doors: the door and the appear asker are in the boss's area (Forest and Shadow doors too, by their height)") {
    const auto bosses = CoopBossScenes::Bosses();
    for (const auto& d : CoopLiveEvents::BossDoors()) {
        CAPTURE(d.scene);
        const auto* room = CoopBoss::RoomByIndex(d.boss);
        REQUIRE(room != nullptr);
        // Around the room's circle: every door is within the antechamber ring.
        const float flat = std::hypot(d.x - room->centre_x, d.z - room->centre_z);
        CHECK(flat <= room->radius + CoopBossScenes::kAnteGrow);
        const auto& b = bosses[d.boss];
        const bool in = CoopBossScenes::InArea(b, d.scene, std::nullopt, d.scene, CoopBoss::Vec{d.x, d.y, d.z});
        // Phase 0 found Forest's door (59.5) below the area's height band (71 - 6) and Shadow's (42.0) above it
        // (6 + 6); phase 2 (build-boss-rooms-0144) stretches the band to the door's own height: every door is in.
        CHECK(in);
        if (!d.appear.empty() && !d.door_asks_appear) {
            CHECK(CoopBossScenes::InArea(b, d.scene, std::nullopt, d.scene,
                                         CoopBoss::Vec{d.asker_x, d.asker_y, d.asker_z}));
        }
    }
}

TEST_CASE("fix-twinrova-merge-0144: an ask by body passes Expire with the event played, one by name is still dropped") {
    CoopLiveEvents::Requester r;
    const auto played = [](const std::string&) { return true; };
    r.WantByBody("SageOfSpirit_BossChange", "", 0, 0, "Enemy_DungeonBoss_Kotake");
    r.WantByBody("InsideGanonCastle_Dungeon_Boss_GetMasterSword", "", 0, 0, "Enemy_DungeonBoss_Ganon");
    r.WantByBody("InsideGanonCastle_Dungeon_BossDie_2", "", 0, 0, "Enemy_DungeonBoss_Ganon_SecondHalfBattle");
    r.WantByBody("InsideGanonCastle_Dungeon_BossBind0", "", 0, 0, "Enemy_DungeonBoss_Ganon_SecondHalfBattle");
    r.Expire("", 1'000'000, played);
    CHECK(r.Waiting() == 4);
    r.Want("Dm_SpiritTemple_BossOut", "", 0, 0);
    r.Expire("", 1'000'000, played);
    CHECK(r.Waiting() == 4);
    bool dropped = false;
    for (const auto& n : r.TakeNotes()) {
        dropped = dropped || (n.find("Dm_SpiritTemple_BossOut dropped") != std::string::npos &&
                              n.find("played already") != std::string::npos);
        CHECK(n.find("SageOfSpirit_BossChange dropped") == std::string::npos);
    }
    CHECK(dropped);
}

TEST_CASE("design-ruto-meeting-under-way-0153: the way back asks through the scene's own asker, or not at all") {
    Mem m;
    m.Put64(kMain + addr::kManagerPtr, kHolder);
    m.Put64(kHolder, kManager);
    ActorList list(m);
    const std::string kRuto = "Get_StoneOfWater_MeetRuto", kJabu = "InsideJabuJabuBelly";
    constexpr std::array<float, 3> kPlace{1.5f, 95.5f, -73.5f};
    constexpr std::uint64_t kAsker = 0x9800000000, kParts = 0x9840000000, kPerformer = 0x9850000000;
    list.Add(0x9880000000, "EventRequestActor", {9.0f, 95.5f, -73.5f});  // another scene's asker in that room

    std::vector<std::uint64_t> order;
    std::uint64_t performer = 0;
    std::string name;
    const auto run = [&](CoopLiveEvents::Requester& r) {
        order.clear();
        auto call = r.Step(m, false, 0, kMain);
        while (call) {
            order.push_back(call->function - kMain);
            if (call->function == kMain + addr::kPerformerRequest) {
                performer = call->x[0];
                name = m.Str(m.Get64(call->x[1]));
            }
            call = r.Step(m, true, Run(m, *call), kMain);
        }
    };
    const auto said = [](CoopLiveEvents::Requester& r, const std::string& what) {
        int n = 0;
        for (const auto& line : r.TakeNotes()) n += line.find(what) != std::string::npos ? 1 : 0;
        return n;
    };

    // Its asker is not here: never asked by name alone, nor through the other one.
    CoopLiveEvents::Requester r;
    r.WantByAsker(kRuto, kJabu, 0, 3'000'000, kPlace);
    run(r);
    CHECK(order == std::vector<std::uint64_t>{addr::kMalloc});
    CHECK(r.Waiting() == 0);
    CHECK(said(r, "its starter EventRequestActor is not here") == 1);

    list.Add(kAsker, "EventRequestActor", {1.52f, 95.48f, -73.5f});
    m.Put64(kAsker + CoopPuppet::addr::kActorParts, kParts);
    m.Put64(kParts + addr::kPerformerSlot, kPerformer);
    m.Put64(kPerformer + addr::kPerformerActor, kAsker);
    m.Put32(kPerformer + addr::kPerformerState, 0);
    r.WantByAsker(kRuto, kJabu, 0, 3'000'000, kPlace);
    run(r);
    CHECK(order == std::vector<std::uint64_t>{addr::kPerformerRequest});
    CHECK(performer == kPerformer);
    CHECK(name == kRuto);
    CHECK(said(r, "asked by its starter EventRequestActor itself (result 1)") == 1);

    // Waiting behind another event: dropped once the scene is over for the group, or after its max age.
    r.WantByAsker(kRuto, kJabu, 0, 3'000'000, kPlace);
    r.Expire(kJabu, 1'000'000, [](const std::string&) { return false; });
    CHECK(r.Waiting() == 1);
    r.Expire(kJabu, 1'000'000, [&](const std::string& n) { return n == kRuto; });
    CHECK(r.Waiting() == 0);
    r.WantByAsker(kRuto, kJabu, 0, 3'000'000, kPlace);
    r.Expire(kJabu, 3'000'000, [](const std::string&) { return false; });
    CHECK(r.Waiting() == 0);
}
