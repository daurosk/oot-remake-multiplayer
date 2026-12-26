// SPDX-License-Identifier: GPL-3.0-or-later
#include <doctest/doctest.h>

#include <map>
#include <optional>
#include <string>
#include <vector>

#include "coop/host/flag_watcher.hpp"
#include "coop_fairy.h"
#include "coop_hallway.h"
#include "coop_logic_probe.h"
#include "coop_puppet.h"

namespace {

using CoopHallway::Other;
using CoopHallway::Vec;

constexpr Vec kWestInside{-56.4f, 124.5f, -30.0f};
constexpr Vec kEastInside{56.6f, 124.5f, -30.0f};
constexpr Vec kWestEye{-56.5f, 124.5f, -6.0f};  // in front of the west door, shooting up at its eye
constexpr Vec kEastEye{56.5f, 124.5f, -6.0f};

Other In(std::uint8_t number, const char* name, const Vec& at, bool can_move = true) {
    Other o;
    o.number = number;
    o.name = name;
    o.position = at;
    o.scene = std::string(CoopHallway::kScene);
    o.can_move = can_move;
    return o;
}

} // namespace

TEST_CASE("hallway: the two hallways' boxes, and nothing outside the Forest Temple") {
    CHECK(CoopHallway::HallwayAt("ForestTemple", kWestInside) == 0);
    CHECK(CoopHallway::HallwayAt("ForestTemple", kEastInside) == 1);
    CHECK(CoopHallway::HallwayAt("ForestTemple", Vec{-56.4f, 127.5f, -50.0f}) == 0);  // turned floor, far end
    CHECK_FALSE(CoopHallway::HallwayAt("ForestTemple", kWestEye));                    // before its door
    CHECK_FALSE(CoopHallway::HallwayAt("ForestTemple", Vec{-56.4f, 124.5f, -60.0f}));  // the room beyond
    CHECK_FALSE(CoopHallway::HallwayAt("ForestTemple", Vec{0.0f, 124.5f, -30.0f}));    // the main hall
    CHECK_FALSE(CoopHallway::HallwayAt("WaterTemple", kWestInside));
    CHECK(CoopHallway::HallwayOfShooter(kWestEye) == 0);
    CHECK(CoopHallway::HallwayOfShooter(kEastEye) == 1);
    CHECK(CoopHallway::IsTurn("ForestTemple_Room11_RoomSpin"));  // what the eye asks
    CHECK(CoopHallway::IsTurn("ForestTemple_Room22_RoomSpin"));
    CHECK(CoopHallway::IsTurn("Dm_ForestTemple_0005"));
    CHECK(CoopHallway::IsTurn("Dm_ForestTemple_0007"));
    CHECK_FALSE(CoopHallway::IsTurn("Dm_ForestTemple_0010"));
}

TEST_CASE("hallway: a turn is refused while a player who can move is in that hallway") {
    const std::vector<Other> saria{In(2, "Saria", kWestInside)};
    auto v = CoopHallway::Decide("ForestTemple_Room11_RoomSpin", "ForestTemple", kWestEye, saria);
    CHECK(v.refuse);
    CHECK(v.hallway == 0);
    REQUIRE(v.who.size() == 1);
    CHECK(v.who[0] == "Saria");
    CHECK(CoopHallway::OurLine(v) == "The west hallway can't turn: Saria is in it.");
    CHECK(CoopHallway::TheirLine(v) == "Saria, step out of the west hallway: I want to turn it.");

    // The other hallway's eye: Saria is not in that one.
    CHECK_FALSE(CoopHallway::Decide("Dm_ForestTemple_0007", "ForestTemple", kEastEye, saria).refuse);
    // Nobody inside: turns.
    CHECK_FALSE(CoopHallway::Decide("Dm_ForestTemple_0005", "ForestTemple", kWestEye,
                                    std::vector<Other>{In(2, "Saria", kWestEye)})
                    .refuse);
    // Not a turn, or not the Forest Temple: never refused.
    CHECK_FALSE(CoopHallway::Decide("Dm_ForestTemple_0010", "ForestTemple", kWestEye, saria).refuse);
    CHECK_FALSE(CoopHallway::Decide("Dm_ForestTemple_0005", "WaterTemple", kWestEye, saria).refuse);
}

TEST_CASE("hallway: a player who cannot move never blocks it, two inside are both named") {
    // Down, spectating or away (paused, in a menu, loading...): the turn goes on.
    CHECK_FALSE(CoopHallway::Decide("Dm_ForestTemple_0005", "ForestTemple", kWestEye,
                                    std::vector<Other>{In(2, "Saria", kWestInside, false)})
                    .refuse);
    // Another scene's player with the same coordinates: not in this hallway.
    Other far = In(3, "Mido", kWestInside);
    far.scene = "KokiriForest";
    CHECK_FALSE(CoopHallway::Decide("Dm_ForestTemple_0005", "ForestTemple", kWestEye, std::vector<Other>{far}).refuse);
    // Two inside, by number; one with no name yet.
    const auto v = CoopHallway::Decide("Dm_ForestTemple_0005", "ForestTemple", kWestEye,
                                       std::vector<Other>{In(4, "", kWestInside), In(2, "Saria", kWestInside)});
    REQUIRE(v.refuse);
    CHECK(CoopHallway::OurLine(v) == "The west hallway can't turn: Saria and player 4 are in it.");
}

TEST_CASE("hallway: the lines are said once every 4 s per hallway") {
    CoopHallway::Lines lines;
    const auto v = CoopHallway::Decide("Dm_ForestTemple_0005", "ForestTemple", kWestEye,
                                       std::vector<Other>{In(2, "Saria", kWestInside)});
    lines.Refused(v, 1'000'000);
    lines.Refused(v, 2'000'000);  // shot again at once: not said again
    CHECK(lines.TakeOurs().size() == 1);
    CHECK(lines.TakeChats().size() == 1);
    lines.Refused(v, 5'100'000);
    CHECK(lines.TakeOurs().size() == 1);
    CoopHallway::Verdict open;  // no refusal: nothing said
    lines.Refused(open, 20'000'000);
    CHECK(lines.TakeOurs().empty());
}

TEST_CASE("hallway: another player's turn waits only under our Link or in our event (A368)") {
    using CoopHallway::Here;
    const auto flag = [](const char* n) {
        return CoopHallway::HallwayOfFlag(
            coop::host::flag_hash(std::string("ForestTemple_SageOfForest_TwistedCorridor_") + n));
    };
    // The room graphs: the west corridor (actor A_01) reads flag A_02, the east one (actor A_02) flag A_01.
    CHECK(flag("A_02") == 0);
    CHECK(flag("A_03") == 0);
    CHECK(flag("A_04") == 0);
    CHECK(flag("A_01") == 1);
    CHECK(CoopHallway::HallwayOfFlag(CoopHallway::kTurnFlags[0]) == 0);
    CHECK(CoopHallway::HallwayOfFlag(CoopHallway::kTurnFlags[1]) == 1);
    for (const char* own : {"ForestTemple_TwistCorridor_IsReverse", "ForestTemple_TwistCorridor01_IsConstraint",
                            "ForestTemple_TwistCorridor02_IsConstraint"}) {
        CHECK_FALSE(CoopHallway::HallwayOfFlag(coop::host::flag_hash(own)).has_value());
    }
    CHECK_FALSE(CoopHallway::TurnWaits(0, Here{"ForestTemple", kWestEye, false}));  // beside the shooter: at once
    CHECK(CoopHallway::TurnWaits(0, Here{"ForestTemple", kWestInside, false}));     // never round our Link
    CHECK_FALSE(CoopHallway::TurnWaits(1, Here{"ForestTemple", kWestInside, false}));  // the other hallway may turn
    CHECK(CoopHallway::TurnWaits(1, Here{"ForestTemple", kEastInside, false}));
    // The chamber at the far end turns with the hallway: beside the Boss Key's chest (west), and its twin (east).
    const Vec west_chest{-50.5f, 124.5f, -62.5f}, east_end{62.0f, 124.5f, -59.5f};
    CHECK_FALSE(CoopHallway::HallwayAt("ForestTemple", west_chest).has_value());
    CHECK(CoopHallway::TurnWaits(0, Here{"ForestTemple", west_chest, false}));
    CHECK_FALSE(CoopHallway::TurnWaits(1, Here{"ForestTemple", west_chest, false}));
    CHECK(CoopHallway::TurnWaits(1, Here{"ForestTemple", east_end, false}));
    CHECK_FALSE(CoopHallway::TurnWaits(0, Here{"ForestTemple", Vec{-43.0f, 124.5f, -59.5f}, false}));  // out by its door
    CHECK_FALSE(CoopHallway::TurnWaits(1, Here{"ForestTemple", Vec{43.0f, 124.5f, -59.5f}, false}));
    CHECK_FALSE(CoopHallway::TurnWaits(0, Here{"ForestTemple", Vec{-56.5f, 107.0f, -59.5f}, false}));  // the room below
    CHECK(CoopHallway::TurnWaits(0, Here{"ForestTemple", std::nullopt, false}));  // our place not read
    CHECK(CoopHallway::TurnWaits(0, Here{"ForestTemple", kWestEye, true}));
    CHECK_FALSE(CoopHallway::TurnWaits(0, Here{"KokiriForest", kWestInside, false}));
}

TEST_CASE("hallway: each game says once whose turn it was, and nothing for a load") {
    using CoopHallway::Here;
    CoopHallway::TurnWatch watch;
    const Here out{"ForestTemple", kWestEye, false};
    CHECK(watch.Frame(out, {true, false}).empty());  // what the room loaded with
    const auto theirs = watch.Frame(out, {false, false});
    REQUIRE(theirs.size() == 1);
    CHECK(theirs[0] == "the west hallway's turn taken over from another player (turn flag now 0)");
    CHECK(watch.Frame(out, {false, false}).empty());
    const auto ours = watch.Frame(Here{"ForestTemple", kEastEye, true}, {false, true});
    REQUIRE(ours.size() == 1);
    CHECK(ours[0] == "our turn of the east hallway (turn flag now 1): the others take it over");
    CHECK(watch.Frame(Here{"ForestTemple", std::nullopt, false}, {false, false}).empty());  // a load
    CHECK(watch.Frame(out, {true, false}).empty());
}

TEST_CASE("hallway: our eye's answer to another player's turn is not run, an arrow's is, whenever it comes (A368)") {
    using CoopHallway::Answers;
    using CoopHallway::Eye;
    CHECK(CoopHallway::HallwayOfTurn("ForestTemple_Room11_RoomSpin") == 0);
    CHECK(CoopHallway::HallwayOfTurn("Dm_ForestTemple_0005") == 0);
    CHECK(CoopHallway::HallwayOfTurn("ForestTemple_Room22_RoomSpin") == 1);
    CHECK(CoopHallway::HallwayOfTurn("Dm_ForestTemple_0007") == 1);
    CHECK_FALSE(CoopHallway::HallwayOfTurn("Dm_ForestTemple_0010").has_value());
    // The room: a flag, and an eye that acts as the game's AI does. It changes its own state, then asks for 2.5 s.
    struct Room {
        int side;
        bool flag = false;
        bool eye = Told();
        int turns = 0;
        bool session = true;
        Answers answers{};
        std::vector<std::string> said{};
        [[nodiscard]] bool Told() const { return side == 0 ? !flag : flag; }  // the west graph gives the opposite
        void Frames(int n, bool world = true) {
            for (int f = 0; f < n; ++f) {
                for (auto& line : answers.Frame(world)) said.push_back(std::move(line));
            }
        }
        void Ask(int frames) {
            for (int f = 0; f < frames; ++f) {
                if (!answers.Refuses(side, Eye{eye, Told()}, session)) {
                    flag = !flag;  // the turn's flow writes the opposite flag
                    ++turns;
                    return;
                }
                Frames(1);
            }
        }
        void Awake() {  // an awake eye with no arrow
            if (eye != Told()) {
                eye = !eye;
                Ask(150);
            }
        }
        void Arrow() {  // `isHit` is up a frame before the state changes (run NEXT2-325, all four arrows)
            Ask(1);
            eye = !eye;
            Ask(150);
        }
    };
    for (const int side : {0, 1}) {
        CAPTURE(side);
        Room b{side};
        b.eye = b.Told();
        b.Arrow();  // solo, or our own shot: runs, and the eye agrees with the flag after it
        CHECK(b.turns == 1);
        b.Awake();
        CHECK(b.turns == 1);
        // Run NEXT2-291 row 9: a friend's turn, and B comes to the eye minutes later (asleep, not loaded or iced).
        b.flag = !b.flag;
        b.Frames(20000);
        b.Awake();
        CHECK(b.turns == 1);
        b.Frames(Answers::kBreak + 1);
        REQUIRE(b.said.size() == 1);
        CHECK(b.said[0] == std::string("our ") + (side == 0 ? "west" : "east") +
                               " eye only followed the turn flag (150 asks): not run");
        b.Arrow();  // the next arrow turns it
        CHECK(b.turns == 2);
        // Two turns while B is away: nothing to follow, and the next arrow turns it.
        b.flag = !b.flag;
        b.flag = !b.flag;
        b.Awake();
        CHECK(b.turns == 2);
        b.Arrow();
        CHECK(b.turns == 3);
        // An arrow at once after a followed turn.
        b.flag = !b.flag;
        b.Awake();
        b.Arrow();
        CHECK(b.turns == 4);
        // A second turn elsewhere while our eye still asks for the first: neither is run.
        b.flag = !b.flag;
        b.eye = !b.eye;
        b.Ask(60);
        b.flag = !b.flag;
        b.Ask(90);
        b.Frames(3);
        b.Awake();
        CHECK(b.turns == 4);
        // Made anew by a load meanwhile: it takes the flag as its state and asks nothing; an arrow turns it.
        b.flag = !b.flag;
        b.Awake();
        b.Frames(300);
        b.flag = !b.flag;
        b.eye = b.Told();
        b.Arrow();
        CHECK(b.turns == 5);
        // `isHit` a frame before the state changes: refused once, then run.
        CHECK(b.answers.Refuses(side, Eye{b.Told(), b.Told()}, true));
        CHECK_FALSE(b.answers.Refuses(side, Eye{!b.Told(), b.Told()}, true));
        // Run NEXT2-325 (NEXT2-323 row 4): a far eye wakes for two frames at a friend's first turn, changes its state and
        // sleeps again; it asks only when the friend's second turn wakes it, its state then the opposite of the flag.
        b.Frames(Answers::kBreak + 2);
        b.said.clear();
        const int before = b.turns;
        b.eye = b.Told();
        b.flag = !b.flag;
        b.eye = !b.eye;
        b.Frames(4800);
        b.flag = !b.flag;
        b.Ask(102);
        CHECK(b.turns == before);
        b.Frames(Answers::kBreak + 1);
        REQUIRE(b.said.size() == 1);
        CHECK(b.said[0] == std::string("our ") + (side == 0 ? "west" : "east") +
                               " eye answered an earlier turn late (102 asks): not run");
        b.Awake();  // then it follows the second one
        CHECK(b.turns == before);
        b.Arrow();
        CHECK(b.turns == before + 1);
        // Our own turn done, the eye still asks as a friend turns it back: not the arrow again.
        b.Ask(5);
        b.flag = !b.flag;
        b.Ask(50);
        CHECK(b.turns == before + 1);
        b.eye = b.Told();
        b.Frames(Answers::kBreak + 2);
        // Not read: run, as in solo, and said once.
        b.said.clear();
        CHECK_FALSE(b.answers.Refuses(side, std::nullopt, true));
        CHECK_FALSE(b.answers.Refuses(side, std::nullopt, true));
        b.Frames(1);
        REQUIRE(b.said.size() == 1);
        CHECK(b.said[0].find("could not be read") != std::string::npos);
        // The session ends between the two halves of a far eye's answer: still not run, and our next arrow is.
        b.session = false;
        b.answers.Forget();
        CHECK(b.answers.Refuses(side, Eye{!b.Told(), b.Told()}, false));
        CHECK(b.answers.Refuses(side, Eye{!b.Told(), b.Told()}, false));
        CHECK(b.answers.Refuses(side, Eye{b.Told(), b.Told()}, false));
        CHECK_FALSE(b.answers.Refuses(side, Eye{!b.Told(), b.Told()}, false));
        // Solo, no session since the game started: every ask is run, whatever the eye looks like.
        Answers solo{};
        CHECK_FALSE(solo.Refuses(side, Eye{true, true}, false));
        CHECK_FALSE(solo.Refuses(side, Eye{true, false}, false));
        CHECK_FALSE(solo.Refuses(side, std::nullopt, false));
    }
}

namespace {
class WordGuest : public CoopPuppet::Guest {
public:
    std::map<std::uint64_t, std::uint8_t> bytes;
    bool Read(std::uint64_t at, void* out, std::size_t size) override {
        for (std::size_t i = 0; i < size; ++i) {
            const auto it = bytes.find(at + i);
            if (it == bytes.end()) return false;
            static_cast<std::uint8_t*>(out)[i] = it->second;
        }
        return true;
    }
    bool Write(std::uint64_t at, const void* in, std::size_t size) override {
        for (std::size_t i = 0; i < size; ++i) bytes[at + i] = static_cast<const std::uint8_t*>(in)[i];
        return true;
    }
    void Put(std::uint64_t at, std::uint64_t v) { Write(at, &v, sizeof v); }
};
} // namespace

TEST_CASE("hallway: the eye is read by its name and place, its state and what the room tells it by their plugs (A368)") {
    namespace fa = CoopFairy::addr;
    namespace la = CoopLogicProbe::addr;
    constexpr std::uint64_t kMain = 0x100000000, kManager = 0x1000, kLists = 0x2000;
    WordGuest g;
    g.Put(kMain + fa::kManagerPtr, kManager);
    g.Put(kManager + fa::kLists, kLists);
    g.Put(kLists + fa::kListHead, kLists + fa::kListHead);
    // One actor at `at` (0x10000 bytes each), with the two plugs.
    const auto add = [&](std::uint64_t actor, std::string_view name, const Vec& at, bool state, bool told) {
        const std::uint64_t head = kLists + fa::kListHead;
        std::uint64_t first = 0;
        REQUIRE(g.Read(head, &first, sizeof first));
        g.Put(actor + fa::kActorNode, first);
        g.Put(head, actor + fa::kActorNode);
        g.Put(actor + fa::kActorNode + fa::kNodeOwner, actor);
        g.Write(actor + fa::kActorState, &fa::kStatePresent, sizeof fa::kStatePresent);
        const std::string text(name);
        g.Write(actor + 0x4000, text.c_str(), text.size() + 1);
        g.Put(actor + fa::kActorName, actor + 0x4000);
        g.Write(actor + CoopPuppet::addr::kActorPosition, at.data(), sizeof at);
        const std::uint64_t outer = actor + 0x5000, logic = actor + 0x5200, table = actor + 0x5400;
        const std::uint64_t holder = actor + 0x5600, on = actor + 0x6000, boot = actor + 0x6100;
        g.Put(actor + la::kActorLogic, outer);
        g.Put(outer + la::kLogicInner, logic);
        g.Put(logic + la::kLogicState, 5);
        g.Put(logic + la::kLogicFlags, 0);
        g.Put(logic + la::kLogicTable, table);
        g.Put(table + la::kTableRootHolder, holder);
        g.Put(holder + la::kRoot, on);
        const auto plug = [&](std::uint64_t node, std::string_view key, std::uint64_t right, std::uint8_t type, bool v) {
            g.Put(node + la::kLeft, 0);
            g.Put(node + la::kRight, right);
            // As the live tree lists them (run NEXT2-62): an output under hash ^ 7, an input under the plain hash.
            g.Put(node + la::kKey, coop::host::flag_hash(std::string(key)) ^ type);
            g.Put(node + la::kType, type);
            g.Put(node + la::kValue, (node + 0x80) | 2);
            g.Put(node + 0x80, v ? 1 : 0);
        };
        plug(on, "OnState", boot, CoopLogicProbe::kBool, state);
        plug(boot, "BootUp", 0, 0, told);
    };
    CHECK((coop::host::flag_hash("BootUp") ^ 0u) == 0x93c13518u);  // (the two keys that run's log shows)
    CHECK((coop::host::flag_hash("OnState") ^ 7u) == 0xf1792ec4u);
    std::string why;
    CHECK_FALSE(CoopHallway::ReadEye(g, kMain, 0, &why).has_value());  // not loaded
    CHECK(why == "no such actor at its place");
    add(0x100000, "Obj_EyeSwitch_A_01", CoopHallway::kEyes[0].at, true, false);
    add(0x200000, "Obj_EyeSwitch_A_07", CoopHallway::kEyes[1].at, true, true);
    add(0x300000, "Obj_EyeSwitch_A_01", Vec{-52.8f, 119.5f, 5.9f}, false, false);  // another place: not the eye
    const auto west = CoopHallway::ReadEye(g, kMain, 0);
    REQUIRE(west.has_value());
    CHECK(west->state);
    CHECK_FALSE(west->told);
    const auto east = CoopHallway::ReadEye(g, kMain, 1);
    REQUIRE(east.has_value());
    CHECK(east->state);
    CHECK(east->told);
    // A part that cannot be read is named.
    g.Put(0x200000 + 0x6100 + la::kKey, 0x12345678);
    CHECK_FALSE(CoopHallway::ReadEye(g, kMain, 1, &why).has_value());
    CHECK(why == "no BootUp among its plugs (key:type): f1792ec4:7 12345678:0");
    g.Put(0x200000 + 0x5200 + la::kLogicFlags, 1);
    CHECK_FALSE(CoopHallway::ReadEye(g, kMain, 1, &why).has_value());
    CHECK(why == "its logic is not live");
}

TEST_CASE("hallway: the eye judges the room's settings only, never the twist flow they play (A368)") {
    using CoopHallway::Answers;
    using CoopHallway::Eye;
    struct Twist {
        int side;
        const char* setting;
        const char* flow;
    };
    for (const Twist& w : {Twist{0, "ForestTemple_Room11_RoomSpin", "Dm_ForestTemple_0005"},
                           Twist{1, "ForestTemple_Room22_RoomSpin", "Dm_ForestTemple_0007"}}) {
        CAPTURE(w.side);
        CHECK(CoopHallway::HallwayOfEyeAsk(w.setting) == w.side);
        CHECK_FALSE(CoopHallway::HallwayOfEyeAsk(w.flow).has_value());
        Answers answers{};
        Eye eye{};
        const auto refused = [&](const char* event) {
            const auto hallway = CoopHallway::HallwayOfEyeAsk(event);
            return hallway && answers.Refuses(*hallway, eye, true);
        };
        answers.Frame(true);
        CHECK(refused(w.setting));  // the arrow's first ask, before the state changed
        answers.Frame(true);
        eye.state = true;
        CHECK_FALSE(refused(w.setting));
        eye.told = true;  // the flow wrote the flag
        for (std::uint64_t f = 0; f <= Answers::kBreak; ++f) {
            answers.Frame(true);
        }
        CHECK_FALSE(refused(w.flow));
    }
}
