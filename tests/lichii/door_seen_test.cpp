// Tests for a door another player opens, open here as theirs (lichii/hook/coop_door_seen.cpp,
// design-door-open-seen-0142 phases 1 + 2, build-sync-world-0144 P1: the opener's open state).
#include <doctest/doctest.h>

#include <set>
#include <string>
#include <vector>

#include "coop_door_seen.h"

using namespace CoopDoorSeen;
namespace proto = coop::protocol;

namespace {

constexpr std::uint64_t kMs = 1000;
constexpr std::uint64_t kHouse = 0x508e2bd85d7a21eaull;  // an Obj_Kokiri_Door_A_03 placement (made up)
constexpr std::uint64_t kAddress = 0x2140001000ull;

Door House(std::string command) {
    Door d;
    d.address = kAddress;
    d.placement = kHouse;
    d.name = "Obj_Kokiri_Door_A_03";
    d.command = std::move(command);
    d.at = {10.0f, 0.0f, 10.0f};
    return d;
}

const proto::Vec3 kBeside{11.0f, 0.0f, 10.0f};  // 1 m from the door
const proto::Vec3 kFar{30.0f, 0.0f, 10.0f};

struct Game {
    DoorSeen seen;
    std::vector<proto::DoorPlay> sent;
    std::vector<std::string> notes;
    std::optional<proto::Vec3> link = kBeside;
    std::vector<proto::Vec3> others{kFar};

    void Tick(std::uint64_t now_us, const std::vector<Door>& doors) {
        DoorSeen::Out out;
        seen.Tick(now_us, doors, link, others, "Door_Push_R", out);
        for (const auto& m : out.send) sent.push_back(m);
        for (const auto& n : out.notes) notes.push_back(n);
    }
    bool Said(const std::string& part) const {
        for (const auto& n : notes) {
            if (n.find(part) != std::string::npos) return true;
        }
        return false;
    }
};

proto::DoorPlay Message(std::string_view command, std::uint64_t placement = kHouse) {
    proto::DoorPlay m;
    m.player_number = 2;
    m.placement = placement;
    m.command = CommandHash(command);
    return m;
}

}  // namespace

TEST_CASE("door seen: the table and its commands (romfs: AS/Door and AS/DoorKokiri)") {
    CHECK(AsOf("Obj_Kokiri_Door_A_01") == "Door");
    CHECK(AsOf("Obj_Kokiri_Door_A_03") == "DoorKokiri");
    CHECK(AsOf("Obj_Kokiri_Door_A_02").empty());  // a door that never opens: no AS
    CHECK(AsOf("Obj_SwitchShutter_A_01").empty());  // a room-flag shutter: follows the flags
    CHECK(AsOf("Obj_ForestTemple_Door_A_01") == "DoorDungeon");
    CHECK(AsOf("Obj_FireTemple_Door_A_01") == "DoorDungeonBig");
    CHECK(AsOf("Obj_Kakariko_Door_A_05") == "Door");
    CHECK(AsOf("Obj_Graveyard_Door_A_01") == "Door");
    CHECK(AsOf("Obj_Door_A_05").empty());  // NPC only
    CHECK(AsOf("Obj_Door_ShopMask") == "Door");  // Market shop doors (restricted)
    CHECK(AsOf("Obj_Door_NPCHouseA") == "Door");
    CHECK(AsOf("Obj_Door_PodsRoom") == "Door");
    CHECK(AsOf("Obj_Door_Shop").empty());  // a prefix is no name
    CHECK(AsOf("Obj_TimeTemple_Door_A_01").empty());  // a gate with its own AS
    CHECK(AsOf("Obj_Kakariko_Door_A_09").empty());    // a frame: never opens
    CHECK(ShuttingOf("Push_L") == "Close_L");
    CHECK(AtRest(""));
    std::set<std::uint32_t> hashes;
    for (const char* c : {"Close_L", "Close_L_ByNpc", "Close_L_ByPlayer", "Close_R", "Close_R_ByNpc",
                          "Close_R_ByPlayer", "Push_L", "Push_L_ByNpc", "Push_L_ByPlayer", "Push_R", "Push_R_ByNpc",
                          "Push_R_ByPlayer", "Wait"}) {
        const std::uint32_t h = CommandHash(c);
        CHECK(h != 0);
        CHECK(CommandOf(h) == c);
        hashes.insert(h);
    }
    CHECK(hashes.size() == 13);
    CHECK(CommandOf(0).empty());
    CHECK(CommandOf(CommandHash("FrontOpen")).empty());
    CHECK(ShuttingOf("Push_R_ByPlayer") == "Close_R_ByPlayer");
    CHECK(ShuttingOf("Wait").empty());
    CHECK(AtRest("Wait"));
    CHECK(AtRest(""));
    CHECK(AtRest("Close_L_ByPlayer"));
    CHECK_FALSE(AtRest("Push_L_ByPlayer"));
}

TEST_CASE("door seen: our Link's opening is sent once, then its shutting") {
    Game a;
    a.Tick(0, {House("Wait")});
    CHECK(a.sent.empty());
    a.Tick(100 * kMs, {House("Push_R_ByPlayer")});
    REQUIRE(a.sent.size() == 1);
    CHECK(a.sent[0].placement == kHouse);
    CHECK(a.sent[0].command == CommandHash("Push_R_ByPlayer"));
    CHECK(a.Said("opener"));
    // Held open: nothing more within kResendUs.
    a.Tick(200 * kMs, {House("Push_R_ByPlayer")});
    a.Tick(900 * kMs, {House("Push_R_ByPlayer")});
    CHECK(a.sent.size() == 1);
    a.Tick(1500 * kMs, {House("Close_R_ByPlayer")});
    REQUIRE(a.sent.size() == 2);
    CHECK(a.sent[1].command == CommandHash("Close_R_ByPlayer"));
    a.Tick(2500 * kMs, {House("Wait")});
    CHECK(a.sent.size() == 2);
}

TEST_CASE("door seen: nothing sent alone in the scene (solo), nor for a door our Link is not at") {
    Game solo;
    solo.others.clear();
    solo.Tick(0, {House("Wait")});
    solo.Tick(100 * kMs, {House("Push_R_ByPlayer")});
    solo.Tick(1500 * kMs, {House("Close_R_ByPlayer")});
    CHECK(solo.sent.empty());

    Game far;
    far.link = kFar;
    far.others = {kBeside};
    far.Tick(0, {House("Wait")});
    far.Tick(100 * kMs, {House("Push_R_ByPlayer")});
    CHECK(far.sent.empty());

    // Both near, the other nearer: theirs, not sent.
    Game nearer;
    nearer.link = proto::Vec3{12.5f, 0.0f, 10.0f};
    nearer.others = {kBeside};
    nearer.Tick(0, {House("Wait")});
    nearer.Tick(100 * kMs, {House("Push_R_ByPlayer")});
    CHECK(nearer.sent.empty());
    CHECK(nearer.Said("another player is nearer"));

    // No place known for our Link: not sent.
    Game unknown;
    unknown.link.reset();
    unknown.Tick(0, {House("Wait")});
    unknown.Tick(100 * kMs, {House("Push_R_ByPlayer")});
    CHECK(unknown.sent.empty());
}

TEST_CASE("door seen: another player's opening is played only over rest, then their shutting over it") {
    Game b;
    b.link = kFar;
    b.Tick(0, {House("Wait")});
    b.seen.Receive(Message("Push_R_ByPlayer"), 50 * kMs);
    b.Tick(100 * kMs, {House("Wait")});
    REQUIRE(b.seen.Plays().size() == 1);
    CHECK(b.seen.Plays()[0].address == kAddress);
    CHECK(b.seen.Plays()[0].command == "Push_R_ByPlayer");
    CHECK(b.seen.Plays()[0].only_over == "Wait|Close_");
    // It shows: kept (the Mover finds it shown and does nothing).
    b.Tick(200 * kMs, {House("Push_R_ByPlayer")});
    REQUIRE(b.seen.Plays().size() == 1);
    // Not a move of our Link's: nothing sent back, even with our Link beside it later.
    b.link = kBeside;
    b.Tick(300 * kMs, {House("Push_R_ByPlayer")});
    CHECK(b.sent.empty());
    b.seen.Receive(Message("Close_R_ByPlayer"), 1400 * kMs);
    b.Tick(1500 * kMs, {House("Push_R_ByPlayer")});
    REQUIRE(b.seen.Plays().size() == 1);
    CHECK(b.seen.Plays()[0].command == "Close_R_ByPlayer");
    CHECK(b.seen.Plays()[0].only_over == "Push_R_ByPlayer");
    b.Tick(1600 * kMs, {House("Close_R_ByPlayer")});
    CHECK(b.seen.Plays().empty());
    CHECK(b.sent.empty());  // the shutting we played is not sent back either
    CHECK(b.Said("watch"));  // slot 0 logged after the plays (proof)
}

TEST_CASE("door seen: an opening shown once is not played again over the rest it went back to once the opener is quiet") {
    Game b;
    b.link = kFar;
    b.Tick(0, {House("Wait")});
    b.seen.Receive(Message("Push_R_ByPlayer"), 50 * kMs);
    b.Tick(100 * kMs, {House("Wait")});
    REQUIRE(b.seen.Plays().size() == 1);
    CHECK(b.seen.Plays()[0].only_over == "Wait|Close_");
    b.Tick(200 * kMs, {House("Push_R_ByPlayer")});
    REQUIRE(b.seen.Plays().size() == 1);
    CHECK(b.seen.Plays()[0].only_over == "Push_R_ByPlayer");
    // The door's own graph goes back to rest after the opener's word lapsed: left to the door, not played again.
    b.Tick(100 * kMs + DoorSeen::kOwnerLiveUs + 1, {House("Wait")});  // its word was taken at the 100 ms tick
    CHECK(b.seen.Plays().empty());
    CHECK(b.Said("took over"));
    CHECK_FALSE(b.Said("opened again"));
    CHECK(b.sent.empty());
}

TEST_CASE("door seen: the opener's open state: a door that shuts itself here while theirs stays open is opened again") {
    Game b;
    b.link = kFar;
    b.Tick(0, {House("Wait")});
    b.seen.Receive(Message("Push_R_ByPlayer"), 0);
    b.Tick(100 * kMs, {House("Wait")});
    b.Tick(200 * kMs, {House("Push_R_ByPlayer")});
    // The opener's door is still open: its opening comes again (kResendUs); only the word is refreshed, no new play.
    b.seen.Receive(Message("Push_R_ByPlayer"), 1000 * kMs);
    b.Tick(1000 * kMs, {House("Push_R_ByPlayer")});
    REQUIRE(b.seen.Plays().size() == 1);
    CHECK(b.seen.Plays()[0].since_us == 100 * kMs);
    CHECK(b.seen.Plays()[0].heard_us == 1000 * kMs);
    // Our door shuts itself (its own AI): the opener's state wins, opened again from its start.
    b.Tick(1200 * kMs, {House("Close_R")});
    REQUIRE(b.seen.Plays().size() == 1);
    CHECK(b.seen.Plays()[0].command == "Push_R_ByPlayer");
    CHECK(b.seen.Plays()[0].only_over == "Wait|Close_");
    CHECK(b.seen.Plays()[0].since_us == 1200 * kMs);
    CHECK(b.seen.Plays()[0].reopens == 1);
    CHECK(b.Said("opened again (1)"));
    // It keeps shutting itself: at most kMaxReopens, then left to the door, and the opener's resends stay quiet.
    std::uint64_t t = 1200 * kMs;
    for (int i = 1; i < DoorSeen::kMaxReopens; ++i) {
        t += 100 * kMs;
        b.Tick(t, {House("Push_R_ByPlayer")});
        t += 100 * kMs;
        b.Tick(t, {House("Wait")});
    }
    REQUIRE(b.seen.Plays().size() == 1);
    CHECK(b.seen.Plays()[0].reopens == DoorSeen::kMaxReopens);
    t += 100 * kMs;
    b.Tick(t, {House("Push_R_ByPlayer")});
    t += 100 * kMs;
    b.Tick(t, {House("Wait")});
    CHECK(b.seen.Plays().empty());
    CHECK(b.Said("took over"));
    const std::size_t notes = b.notes.size();
    b.seen.Receive(Message("Push_R_ByPlayer"), t + 100 * kMs);
    b.Tick(t + 200 * kMs, {House("Wait")});
    CHECK(b.seen.Plays().empty());
    CHECK(b.notes.size() == notes);  // quiet
    // The opener's door rests (its shutting): the next opening of theirs is played again.
    b.seen.Receive(Message("Close_R_ByPlayer"), t + 300 * kMs);
    b.Tick(t + 300 * kMs, {House("Wait")});
    CHECK(b.seen.Plays().empty());
    b.seen.Receive(Message("Push_L_ByPlayer"), t + 400 * kMs);
    b.Tick(t + 400 * kMs, {House("Wait")});
    REQUIRE(b.seen.Plays().size() == 1);
    CHECK(b.seen.Plays()[0].command == "Push_L_ByPlayer");
    CHECK(b.sent.empty());
}

TEST_CASE("door seen: the opener sends an open door's opening again, stops for a door that never rests") {
    Game a;
    a.Tick(0, {House("Wait")});
    a.Tick(100 * kMs, {House("Push_R_ByPlayer")});
    REQUIRE(a.sent.size() == 1);
    a.Tick(100 * kMs + DoorSeen::kResendUs, {House("Push_R_ByPlayer")});
    REQUIRE(a.sent.size() == 2);
    CHECK(a.sent[1].command == CommandHash("Push_R_ByPlayer"));
    // Not due yet: nothing.
    a.Tick(200 * kMs + DoorSeen::kResendUs, {House("Push_R_ByPlayer")});
    CHECK(a.sent.size() == 2);
    // Never back at rest: after kNeverRestUs no longer sent.
    std::uint64_t t = 100 * kMs + DoorSeen::kResendUs;
    while (t < 100 * kMs + DoorSeen::kNeverRestUs + 3 * DoorSeen::kResendUs) {
        t += DoorSeen::kResendUs;
        a.Tick(t, {House("Push_R_ByPlayer")});
    }
    const std::size_t sent = a.sent.size();
    CHECK(sent <= DoorSeen::kNeverRestUs / DoorSeen::kResendUs + 1);
    CHECK(a.Said("no longer sent"));
    a.Tick(t + DoorSeen::kResendUs, {House("Push_R_ByPlayer")});
    CHECK(a.sent.size() == sent);

    // Back at rest with no shutting command (the dungeon doors have no Wait): its shutting is sent.
    Game c;
    Door dungeon = House("");
    dungeon.name = "Obj_ForestTemple_Door_A_01";
    c.Tick(0, {dungeon});
    dungeon.command = "Push_L";
    c.Tick(100 * kMs, {dungeon});
    REQUIRE(c.sent.size() == 1);
    CHECK(c.sent[0].command == CommandHash("Push_L"));
    dungeon.command = "";
    c.Tick(600 * kMs, {dungeon});
    REQUIRE(c.sent.size() == 2);
    CHECK(c.sent[1].command == CommandHash("Close_L"));
    CHECK(c.Said("back at rest with no shutting"));

    // Alone at the opening, a player comes while it stays open: they get its open state at the next resend.
    Game solo;
    solo.others.clear();
    solo.Tick(0, {House("Wait")});
    solo.Tick(100 * kMs, {House("Push_R_ByPlayer")});
    CHECK(solo.sent.empty());
    solo.others = {kFar};
    solo.Tick(100 * kMs + DoorSeen::kResendUs, {House("Push_R_ByPlayer")});
    REQUIRE(solo.sent.size() == 1);
    CHECK(solo.sent[0].command == CommandHash("Push_R_ByPlayer"));
}

TEST_CASE("door seen: our own opening is never fought") {
    Game b;
    b.Tick(0, {House("Push_L_ByPlayer")});
    b.seen.Receive(Message("Push_R_ByPlayer"), 50 * kMs);
    b.Tick(100 * kMs, {House("Push_L_ByPlayer")});
    CHECK(b.seen.Plays().empty());
    CHECK(b.Said("not at rest"));
    // A shutting with no opening of theirs shown here: dropped.
    b.seen.Receive(Message("Close_R_ByPlayer"), 150 * kMs);
    b.Tick(200 * kMs, {House("Push_L_ByPlayer")});
    CHECK(b.seen.Plays().empty());
}

TEST_CASE("door seen: echo guard, a door not loaded here, an unknown command") {
    Game b;
    b.Tick(0, {House("Wait")});
    b.seen.Receive(Message("Push_R_ByPlayer"), 0);
    b.Tick(100 * kMs, {House("Wait")});
    // The play took and the door's own shutting followed it (its AI), then rest; the door opens again within
    // kEchoUs with the command we played: still not sent (echo).
    b.Tick(200 * kMs, {House("Push_R_ByPlayer")});
    b.Tick(300 * kMs, {House("Close_R_ByPlayer")});
    CHECK(b.Said("opened again"));  // the opener's is still open (build-sync-world-0144 P1)
    b.Tick(400 * kMs, {House("Push_R_ByPlayer")});
    CHECK(b.sent.empty());

    Game c;
    c.seen.Receive(Message("Push_R_ByPlayer", 0x1234), 0);
    c.Tick(100 * kMs, {House("Wait")});
    CHECK(c.seen.Plays().empty());
    c.Tick(DoorSeen::kPendingUs + 1, {House("Wait")});
    CHECK(c.Said("not loaded here: dropped"));
    // Loaded within the wait: played.
    Game d;
    d.seen.Receive(Message("Push_R_ByPlayer"), 0);
    d.Tick(100 * kMs, {});
    d.Tick(500 * kMs, {House("Wait")});
    CHECK(d.seen.Plays().size() == 1);

    Game e;
    proto::DoorPlay m = Message("Wait");
    e.seen.Receive(m, 0);
    m.command = 12345;
    e.seen.Receive(m, 0);  // the latest for the door only
    e.Tick(100 * kMs, {House("Wait")});
    CHECK(e.seen.Plays().empty());
    CHECK(e.Said("no opening or shutting"));
}

TEST_CASE("door seen: a play that never shows is given up, and with no shutting the door's own shutting here") {
    Game b;
    b.seen.Receive(Message("Push_R_ByPlayer"), 0);
    b.Tick(0, {House("Wait")});
    REQUIRE(b.seen.Plays().size() == 1);
    b.Tick(DoorSeen::kTakeUs + 1, {House("Wait")});
    CHECK(b.seen.Plays().empty());
    CHECK(b.Said("did not take"));

    Game c;
    c.seen.Receive(Message("Push_L_ByPlayer"), 0);
    c.Tick(0, {House("Wait")});
    c.Tick(100 * kMs, {House("Push_L_ByPlayer")});
    c.Tick(DoorSeen::kOwnerLiveUs + 1, {House("Push_L_ByPlayer")});
    REQUIRE(c.seen.Plays().size() == 1);
    CHECK(c.seen.Plays()[0].command == "Close_L_ByPlayer");
    CHECK(c.seen.Plays()[0].only_over == "Push_L_ByPlayer");
    c.Tick(DoorSeen::kOwnerLiveUs + 200 * kMs, {House("Close_L_ByPlayer")});
    CHECK(c.seen.Plays().empty());
    // Unloaded meanwhile: the play goes.
    Game d;
    d.seen.Receive(Message("Push_L_ByPlayer"), 0);
    d.Tick(0, {House("Wait")});
    d.Tick(100 * kMs, {});
    CHECK(d.seen.Plays().empty());
}

TEST_CASE("door seen: at most two sends a second, a scene change forgets everything") {
    Game a;
    std::vector<Door> doors;
    for (std::uint64_t i = 0; i < 3; ++i) {
        Door d = House("Wait");
        d.placement = kHouse + i;
        d.address = kAddress + 0x1000 * i;
        doors.push_back(d);
    }
    a.Tick(0, doors);
    for (auto& d : doors) d.command = "Push_R_ByPlayer";
    a.Tick(100 * kMs, doors);
    CHECK(a.sent.size() == DoorSeen::kSendsPerWindow);
    CHECK(a.Said("not sent (more than"));
    a.seen.Receive(Message("Push_R_ByPlayer"), 200 * kMs);
    a.seen.Reset();
    a.Tick(300 * kMs, {House("Wait")});
    CHECK(a.seen.Plays().empty());
}

TEST_CASE("fix-boss-end-black-0153: door seen: a new session's clock starts low: our opening is sent") {
    Game a;
    std::vector<Door> doors;
    for (std::uint64_t i = 0; i < DoorSeen::kSendsPerWindow; ++i) {
        Door d = House("Wait");
        d.placement = kHouse + i;
        d.address = kAddress + 0x1000 * i;
        doors.push_back(d);
    }
    const std::uint64_t old_clock = 840'000 * kMs;  // 14 minutes hosted
    a.Tick(old_clock, doors);
    for (auto& d : doors) d.command = "Push_R_ByPlayer";
    a.Tick(old_clock + 100 * kMs, doors);
    REQUIRE(a.sent.size() == DoorSeen::kSendsPerWindow);
    a.seen.Reset();  // the session ended; we host again: the clock is at 5 s
    a.sent.clear();
    a.Tick(5'000 * kMs, {House("Wait")});
    a.Tick(5'100 * kMs, {House("Push_R_ByPlayer")});
    CHECK(a.sent.size() == 1);
}
