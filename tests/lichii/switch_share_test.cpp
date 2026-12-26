// Tests for the timed switches' presses (lichii/hook/coop_switch_share.cpp, room-objects).
#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "coop_dungeon.h"
#include "coop_room_objects.h"
#include "coop_switch_share.h"

using namespace CoopSwitchShare;
namespace proto = coop::protocol;

namespace {

constexpr const char* kScene = "DodongoCavern";

// Dodongo's Cavern's moving-ground plate: Obj_StepSwitch_A_01 OnState through a timer (GroundControlActor_SimpleMoveTo).
const CoopRoomObjects::SwitchPlug* Plate() {
    const auto lines = CoopRoomObjects::SwitchPlugsOf(kScene, "Obj_StepSwitch_A_01", {17.2f, 112.3f, -23.0f});
    REQUIRE(lines.size() == 1);
    return lines[0];
}

struct Game {
    Sharer sharer;
    std::uint8_t self = 1;
    bool on = false;  // our switch's plug as the game has it
    std::vector<proto::SwitchState> sent;
    std::vector<Hold> holds;
    std::vector<std::string> notes;
    std::set<std::uint8_t> away;  // the players whose world stands still (PLAYER_STATUS paused or loading)

    void Tick(std::uint64_t now_ms, bool others = true, const std::string& scene = kScene) {
        std::vector<proto::SwitchState> out;
        const std::vector<Seen> seen{Seen{Plate(), 0x1000, on, true, true, std::nullopt}};
        holds = sharer.Tick(scene, seen, others, self, now_ms, out, notes, away);
        for (auto& m : out) {
            m.player_number = self;  // the server's relay writes the sender
            sent.push_back(m);
        }
    }
};

bool Has(const std::vector<std::string>& notes, const char* text) {
    for (const auto& n : notes) {
        if (n.find(text) != std::string::npos) return true;
    }
    return false;
}

}  // namespace

TEST_CASE("switch share: the generated lines are the timed switches no CoopEyeSwitch line covers") {
    // 10 timed + 5 behind an asker guard (g3-objects, Jabu room 7) + 55 fire plugs (sync-holes p1) + 1 light plug (p2)
    // + 4 eyes of a statue (census-families-rest p10)
    CHECK(CoopRoomObjects::SwitchPlugs().size() == 75);
    CHECK(Plate()->plug == "OnState");
    // The Water Temple's fountain crystals are toggles: one plug is on all the time, so a hold would turn the other
    // player's hit back. Their saved flags (Room04_01, Room10_01), shared both ways, turn them in every game.
    CHECK(CoopRoomObjects::SwitchPlugsOf("WaterTemple", "Obj_SwitchHit_A_06", {52.1f, 110.0f, -23.2f}).empty());
    CHECK(CoopRoomObjects::SwitchPlugsOf("WaterTemple", "Obj_SwitchHit_A_06", {-28.5f, 111.5f, 3.5f}).empty());
    for (const std::string_view flag : {"WaterTemple_Room04_01", "WaterTemple_Room10_01"}) {
        CHECK(std::ranges::any_of(CoopDungeon::Flags(), [&](const auto& f) { return flag == f.name; }));
    }
    // A switch elsewhere, or another scene: no line.
    CHECK(CoopRoomObjects::SwitchPlugsOf(kScene, "Obj_StepSwitch_A_01", {0.0f, 0.0f, 0.0f}).empty());
    CHECK(CoopRoomObjects::SwitchPlugsOf("ForestTemple", "Obj_StepSwitch_A_01", {17.2f, 112.3f, -23.0f}).empty());
    CHECK(CoopRoomObjects::SharedSwitchName("Obj_SwitchHit_A_02"));
    CHECK_FALSE(CoopRoomObjects::SharedSwitchName("Obj_DiveSwitch_A_01"));  // a CoopEyeSwitch line only
}

TEST_CASE("switch share: a presser whose world stands still is not held, and is again when back (row 164 follow-up)") {
    Game a;
    Game b;
    b.self = 2;
    std::uint64_t t = 1000;
    a.on = true;
    a.Tick(t += 100);
    REQUIRE(a.sent.size() == 1);
    b.sharer.Receive(a.sent[0], t);
    b.Tick(t += 100);
    REQUIRE(b.holds.size() == 1);  // A stands on the plate: B's held
    // A opens the pause or quick-switch menu: its own timer stands still, B's plate is let go at once (not after
    // kRemoteHoldMs), so B's own timer runs as when A steps off.
    b.away = {1};
    b.Tick(t += 100);
    CHECK(b.holds.empty());
    b.Tick(t += 1000);
    CHECK(b.holds.empty());
    // A is back, still on the plate: held again, with no new press needed within kRemoteHoldMs.
    b.away.clear();
    b.Tick(t += 100);
    CHECK(b.holds.size() == 1);
    // Another player away changes nothing for A's press.
    b.away = {3};
    b.Tick(t += 100);
    CHECK(b.holds.size() == 1);
}

TEST_CASE("switch share: our press is sent, held on the other game's switch while on, let go when off") {
    Game a;
    Game b;
    b.self = 2;
    std::uint64_t t = 1000;
    a.Tick(t);
    b.Tick(t);
    CHECK(a.sent.empty());
    // A's player steps on the plate.
    a.on = true;
    a.Tick(t += 100);
    REQUIRE(a.sent.size() == 1);
    CHECK(a.sent[0].on);
    CHECK(a.sent[0].name == "Obj_StepSwitch_A_01");
    CHECK(a.sent[0].plug == PlugKey("OnState"));
    CHECK(Has(a.notes, "our player's press: sent"));
    b.sharer.Receive(a.sent[0], t);
    b.Tick(t += 50);
    REQUIRE(b.holds.size() == 1);
    CHECK(b.holds[0] == Hold{0x1000, PlugKey("OnState")});
    CHECK(Has(b.notes, "another player's is on"));
    // Our set made B's plug 1: still held (nothing to set while 1), and never sent back.
    b.on = true;
    for (int i = 0; i < 30; ++i) b.Tick(t += 100);
    CHECK(b.sent.empty());
    // A sends again while on (a later player gets it).
    for (int i = 0; i < 25; ++i) a.Tick(t += 100);
    CHECK(a.sent.size() >= 2);
    // A's plate goes off: off sent, B lets go; B's own 0 comes back and B sends nothing.
    a.on = false;
    a.Tick(t += 100);
    REQUIRE(!a.sent.empty());
    CHECK_FALSE(a.sent.back().on);
    b.sharer.Receive(a.sent.back(), t);
    b.Tick(t += 50);
    CHECK(b.holds.empty());
    CHECK(Has(b.notes, "let go after"));
    CHECK(Has(a.notes, "our player's press ended after"));
    b.on = false;
    for (int i = 0; i < 20; ++i) b.Tick(t += 100);
    CHECK(b.sent.empty());
}

TEST_CASE("switch share: our plug still 1 just after we held it is not a press of ours (echo)") {
    Game b;
    b.self = 2;
    std::uint64_t t = 1000;
    proto::SwitchState on;
    on.player_number = 1;
    on.scene = kScene;
    on.name = "Obj_StepSwitch_A_01";
    on.place = {17.2f, 112.3f, -23.0f};
    on.plug = PlugKey("OnState");
    on.on = true;
    b.sharer.Receive(on, t);
    b.on = true;
    b.Tick(t += 50);
    auto off = on;
    off.on = false;
    b.sharer.Receive(off, t);
    b.Tick(t += 50);  // our plug says 1 for a moment more
    b.Tick(t += 300);
    CHECK(b.sent.empty());
    // Later our own player presses it: that is ours.
    b.on = false;
    b.Tick(t += kEchoMs);
    b.on = true;
    b.Tick(t += 100);
    CHECK(b.sent.size() == 1);
}

TEST_CASE("switch share: solo sends nothing and holds nothing, and a remote on not sent again is let go") {
    Game a;
    std::uint64_t t = 1000;
    a.on = true;
    for (int i = 0; i < 30; ++i) a.Tick(t += 100, false);
    CHECK(a.sent.empty());
    CHECK(a.holds.empty());
    Game b;
    b.self = 2;
    proto::SwitchState on;
    on.player_number = 1;
    on.scene = kScene;
    on.name = "Obj_StepSwitch_A_01";
    on.place = {17.2f, 112.3f, -23.0f};
    on.plug = PlugKey("OnState");
    on.on = true;
    b.sharer.Receive(on, t);
    b.Tick(t += 100);
    CHECK(b.holds.size() == 1);
    b.Tick(t += kRemoteHoldMs + 100);  // the sender left without an off
    CHECK(b.holds.empty());
    // Another plug key or a far place is no line of ours.
    auto other = on;
    other.plug = PlugKey("FirstOn");
    b.sharer.Receive(other, t);
    other = on;
    other.place = {0.0f, 0.0f, 0.0f};
    b.sharer.Receive(other, t);
    b.Tick(t += 100);
    CHECK(b.holds.empty());
}

TEST_CASE("switch share: a player who leaves is let go at once, not after the timeout") {
    Game b;
    b.self = 2;
    std::uint64_t t = 1000;
    proto::SwitchState on;
    on.player_number = 1;
    on.scene = kScene;
    on.name = "Obj_StepSwitch_A_01";
    on.place = {17.2f, 112.3f, -23.0f};
    on.plug = PlugKey("OnState");
    on.on = true;
    b.sharer.Receive(on, t);
    auto three = on;
    three.player_number = 3;
    b.sharer.Receive(three, t);
    b.Tick(t += 100);
    REQUIRE(b.holds.size() == 1);
    b.sharer.Forget(1);
    b.Tick(t += 100);
    CHECK(b.holds.size() == 1);  // player 3's is still on
    b.sharer.Forget(3);
    b.Tick(t += 100);  // well before kRemoteHoldMs
    CHECK(b.holds.empty());
    CHECK(Has(b.notes, "let go after"));
}

TEST_CASE("switch share: a new scene forgets what was held") {
    Game b;
    b.self = 2;
    std::uint64_t t = 1000;
    proto::SwitchState on;
    on.player_number = 1;
    on.scene = kScene;
    on.name = "Obj_StepSwitch_A_01";
    on.place = {17.2f, 112.3f, -23.0f};
    on.plug = PlugKey("OnState");
    on.on = true;
    b.Tick(t);
    b.sharer.Receive(on, t);
    b.Tick(t += 100, true, "KokiriForest");
    b.Tick(t += 100);
    CHECK(b.holds.empty());
}

TEST_CASE("switch share: a plug that also raises our event asker is held only once its guard flags are on here") {
    // g3-objects, one line per class: a step switch's OnState read by shutters (Jabu-Jabu room 1), by lifts (Deku Tree
    // room D) and by a chest (GTG room 5), and a sun switch's isLightMax (Spirit room 19). Before the presser's guard
    // flag reaches our game our own asker could still fire on the plug (a replay): no hold, and a note.
    struct Line {
        const char* scene;
        const char* name;
        std::array<float, 3> at;
        const char* plug;
    };
    const Line lines[] = {
        {"InsideJabuJabuBelly", "Obj_InsideJabu_Jabu_StepSwitch_A_03", {8.5f, 102.5f, -51.4f}, "OnState"},
        {"InsideJabuJabuBelly", "Obj_InsideJabu_Jabu_StepSwitch_A_03", {7.7f, 92.3f, -141.3f}, "OnState"},
        {"InsideTheDekuTree", "Obj_StepSwitch_A_02", {-17.5f, 119.6f, -4.9f}, "OnState"},
        {"GerudoTrainingGround", "Obj_StepSwitch_A_04", {52.2f, 97.5f, -86.0f}, "OnState"},
        {"SpiritTemple", "Obj_SolarSwitch_A_02", {45.8f, 121.5f, -47.5f}, "isLightMax"},
        // review-a38-3: askers with no live place: Forest room 11's step switch (shared guard) and a Dodongo room 17
        // eye switch (its own NaviHelp flag guard)
        {"ForestTemple", "Obj_StepSwitch_A_01", {-74.0f, 125.5f, -1.0f}, "OnState"},
        {"DodongoCavern", "Obj_EyeSwitch_A_05", {65.7f, 121.8f, -23.0f}, "OnState"},
    };
    for (const Line& l : lines) {
        CAPTURE(l.name);
        const auto found = CoopRoomObjects::SwitchPlugsOf(l.scene, l.name, l.at);
        REQUIRE(found.size() == 1);
        REQUIRE_FALSE(found[0]->guard.empty());
        Sharer b;
        std::vector<proto::SwitchState> out;
        std::vector<std::string> notes;
        std::uint64_t t = 1000;
        proto::SwitchState on;
        on.player_number = 1;
        on.scene = l.scene;
        on.name = l.name;
        on.place = l.at;
        on.plug = PlugKey(l.plug);
        on.on = true;
        b.Receive(on, t);
        // objects-next-a-6: the Deku Tree room D guard is read by the room only at its load (Seen::load_on)
        const bool at_load = CoopRoomObjects::GuardFlags(*found[0])[0].at_load;
        CHECK(at_load == (std::string_view(l.scene) == "InsideTheDekuTree"));
        const auto seen = [&](bool plug, bool guard_on) {
            return std::vector<Seen>{
                Seen{found[0], 0x2000, plug, at_load || guard_on, !at_load || guard_on, std::nullopt}};
        };
        // Not armed: nothing held, nothing sent (our plug is 0), the wait is logged once.
        for (int i = 0; i < 5; ++i) {
            const auto holds = b.Tick(l.scene, seen(false, false), true, 2, t += 100, out, notes);
            CHECK(holds.empty());
        }
        CHECK(out.empty());
        CHECK(Has(notes, "waiting for"));
        if (at_load) {
            // The load guard came live: our asker still exists (it is deleted only at a load): still no hold.
            b.Receive(on, t);
            CHECK(b.Tick(l.scene, seen(false, true), true, 2, t += 100, out, notes).empty());
            b.Tick(l.scene, {}, true, 2, t += 100, out, notes);  // the room reloads: a walk without the switch
        }
        // The guard flag came (our asker is gone or its trigger is false): the hold runs the room objects only.
        b.Receive(on, t);
        auto holds = b.Tick(l.scene, seen(false, true), true, 2, t += 100, out, notes);
        const bool pair = !found[0]->clears.empty();
        REQUIRE(holds.size() == (pair ? 2u : 1u));
        CHECK(holds[0] == Hold{0x2000, PlugKey(l.plug)});
        if (pair) CHECK(holds[1] == Hold{0x2000, PlugKey(found[0]->clears), 0});
        CHECK(Has(notes, "ours held on"));
        // Our plug now 1 from that hold is not sent back as a press of ours; its opposite is still kept off.
        holds = b.Tick(l.scene, seen(true, true), true, 2, t += 100, out, notes);
        CHECK(holds.size() == (pair ? 1u : 0u));
        CHECK(out.empty());
        // The presser's off: neither plug is set any more, the switch's AI writes its own.
        on.on = false;
        b.Receive(on, t);
        CHECK(b.Tick(l.scene, seen(true, true), true, 2, t += 100, out, notes).empty());
        CHECK(out.empty());
    }
}

namespace {
// The Deku Tree room D compass lifts' plate: its asker is deleted by RoomD_StepSwitch_On_01 only at the room's load.
struct DekuD {
    const CoopRoomObjects::SwitchPlug* line = nullptr;
    Sharer b;
    std::vector<proto::SwitchState> out;
    std::vector<std::string> notes;
    std::uint64_t t = 1000;
    DekuD() {
        const auto found =
            CoopRoomObjects::SwitchPlugsOf("InsideTheDekuTree", "Obj_StepSwitch_A_02", {-17.5f, 119.6f, -4.9f});
        REQUIRE(found.size() == 1);
        line = found[0];
    }
    void Press() {
        proto::SwitchState on;
        on.player_number = 1;
        on.scene = "InsideTheDekuTree";
        on.name = "Obj_StepSwitch_A_02";
        on.place = {-17.5f, 119.6f, -4.9f};
        on.plug = PlugKey("OnState");
        on.on = true;
        b.Receive(on, t);
    }
    // One walk: our switch at `address`, the load guard on in our game now or not.
    bool Held(bool flag_on, std::uint64_t address = 0x2000) {
        Press();
        const std::vector<Seen> seen{Seen{line, address, false, true, flag_on, std::nullopt}};
        return !b.Tick("InsideTheDekuTree", seen, true, 2, t += 100, out, notes).empty();
    }
    // Issue 194: one walk with our asker read (here or not).
    bool HeldAsker(bool flag_on, std::optional<bool> asker, std::uint64_t address = 0x2000) {
        Press();
        Seen v{line, address, false, true, flag_on, asker};
        return !b.Tick("InsideTheDekuTree", {v}, true, 2, t += 100, out, notes).empty();
    }
    // One walk of this room without the switch (its room unloaded, or the game is reloading).
    void Gone() { b.Tick("InsideTheDekuTree", {}, true, 2, t += 100, out, notes); }
    // Another player's press ends (SWITCH_STATE off), seen at one walk with our asker `asker`.
    void Release(bool flag_on, std::optional<bool> asker) {
        proto::SwitchState off;
        off.player_number = 1;
        off.scene = "InsideTheDekuTree";
        off.name = "Obj_StepSwitch_A_02";
        off.place = {-17.5f, 119.6f, -4.9f};
        off.plug = PlugKey("OnState");
        off.on = false;
        b.Receive(off, t);
        Seen v{line, 0x2000, false, true, flag_on, asker};
        b.Tick("InsideTheDekuTree", {v}, true, 2, t += 100, out, notes);
    }
};
}  // namespace

TEST_CASE("switch share: issue 194: each new press with our asker still here asks one re-pulse of its result") {
    // fix-194-asker-repulse: our asker survived the result path (its outputs set by us, not its event's flow), so the
    // plate is never held this visit; each later press of another player must still move our lifts: one re-pulse of
    // the line's event per press (not per walk), and never while held or in probe mode.
    DekuD d;
    CHECK_FALSE(d.HeldAsker(false, true));  // loaded with the flag off, our asker here; the press rises
    auto r = d.b.TakeRepulses();
    REQUIRE(r.size() == 1);
    CHECK(r[0] == Repulse{"InsideTheDekuTree", "InsideTheDekuTree_Gimmick_RoomD_PlatformUp", 1});
    CHECK(Has(d.notes, "switch: timed Obj_StepSwitch_A_02 start by=P1"));
    CHECK(Has(d.notes, "(our asker's re-pulse)"));
    for (int i = 0; i < 10; ++i) CHECK_FALSE(d.HeldAsker(true, true));  // the same press: nothing more
    CHECK(d.b.TakeRepulses().empty());
    d.Release(true, true);
    CHECK_FALSE(d.HeldAsker(true, true));  // the next press
    CHECK(d.b.TakeRepulses().size() == 1);
    // Probe mode (LICHII_COOP_SWITCH_SHARE=2): logged, nothing asked.
    d.Release(true, true);
    d.b.SetsPlugs(false);
    CHECK_FALSE(d.HeldAsker(true, true));
    CHECK(d.b.TakeRepulses().empty());
    d.b.SetsPlugs(true);
    // Our asker gone (our own press ran its event): the plate is held, no re-pulse.
    d.Release(true, false);
    CHECK(d.HeldAsker(true, false));
    CHECK(d.b.TakeRepulses().empty());
    CHECK(Has(d.notes, "(held)"));
}

TEST_CASE("switch share: issue 194: no re-pulse without an asker read, nor for a line with no asker") {
    DekuD unread;  // asker not read: the old wait alone
    CHECK_FALSE(unread.HeldAsker(false, std::nullopt));
    CHECK(unread.b.TakeRepulses().empty());
    CHECK(Has(unread.notes, "(waiting)"));
    DekuD late;  // loaded with the flag on (a late joiner): held at once, no re-pulse
    CHECK(late.HeldAsker(true, std::nullopt));
    CHECK(late.b.TakeRepulses().empty());
}

TEST_CASE("switch share: a load guard that lands mid-visit never arms, a room load with it on does") {
    // objects-next-a-6 (events-next-a-5, Room_D_Prefab_b6c3): the lifts are ORPulse(asker.EventBool, AND(flag,
    // plate)) and the asker's delete reads the flag through UpdateOnce 1. The other player's press lands the flag here
    // mid-visit: our asker still exists, so holding our plate would make it ask the event again (a replay).
    DekuD d;
    CHECK_FALSE(d.Held(false));  // the room loaded with the flag off
    CHECK(Has(d.notes, "load guard off"));
    for (int i = 0; i < 20; ++i) CHECK_FALSE(d.Held(true));  // the flag came live: never armed this visit
    CHECK(Has(d.notes, "waiting for load:InsideTheDekuTree_RoomD_StepSwitch_On_01"));
    // No walk for a long time (a pause menu) is no room load: still not armed.
    d.t += 60000;
    CHECK_FALSE(d.Held(true));
    // The room loads again (a reload, or the player came back after it unloaded): a walk without the switch, then
    // seen with the flag on; our asker was deleted at that load: the hold gives the result.
    d.Gone();
    CHECK(d.Held(true));
    CHECK(Has(d.notes, "load guard on"));
    CHECK(d.Held(true));
}

TEST_CASE("switch share: issue 194: a load guard off at the load arms once our asker, seen this visit, is gone") {
    // Lifts = ORPulse(asker.EventBool, AND(flag, plate)): our own press played the event and its flow deleted our
    // asker (b21 A 9116 / B 7586). Nothing can replay now, so the other player's later (timed) presses are held.
    DekuD d;
    CHECK_FALSE(d.HeldAsker(false, true));  // loaded with the flag off, our asker here
    CHECK_FALSE(d.HeldAsker(true, true));   // the flag landed live, our asker still here: a hold would replay
    CHECK_FALSE(Has(d.notes, "our asker is gone"));
    CHECK(d.HeldAsker(true, false));  // our event ran here: its flow deleted our asker
    CHECK(Has(d.notes, "our asker is gone"));
    CHECK(d.HeldAsker(true, false));
    // A new load latches again (a new switch actor): not armed until its asker is seen and gone again.
    CHECK_FALSE(d.HeldAsker(false, true, 0x5000));
    CHECK_FALSE(d.HeldAsker(true, true, 0x5000));
}

TEST_CASE("switch share: issue 194: an asker never seen, not read, or gone with the flag off does not arm") {
    DekuD never;  // loaded with the flag off, our asker never seen in a walk (not loaded yet): gone is not proven
    CHECK_FALSE(never.HeldAsker(false, false));
    CHECK_FALSE(never.HeldAsker(true, false));
    CHECK_FALSE(never.HeldAsker(true, false));
    DekuD unread;  // not read (nullopt): the old latch alone
    CHECK_FALSE(unread.HeldAsker(false, std::nullopt));
    CHECK_FALSE(unread.HeldAsker(true, std::nullopt));
    DekuD off;  // asker gone but the flag off here: the room's AND(flag, plate) would not move the lifts
    CHECK_FALSE(off.HeldAsker(false, true));
    CHECK_FALSE(off.HeldAsker(false, false));
}

TEST_CASE("switch share: a load guard on at the room's load arms at once, a new switch actor is a new load") {
    DekuD d;
    CHECK(d.Held(true));  // the save had the flag: the asker never came
    // A new switch actor (the room reloaded from an older save, the flag off): latched again, not held.
    CHECK_FALSE(d.Held(false, 0x5000));
    CHECK_FALSE(d.Held(true, 0x5000));  // and the flag landing live afterwards changes nothing
    // Back to a new load with it on.
    CHECK(d.Held(true, 0x6000));
}

TEST_CASE("switch share: a new scene forgets the load guard's latch") {
    DekuD d;
    CHECK_FALSE(d.Held(false));
    std::vector<proto::SwitchState> out;
    std::vector<std::string> notes;
    d.b.Tick("KokiriForest", {}, true, 2, d.t += 50, out, notes);  // another scene, then back
    CHECK(d.Held(true));
}

TEST_CASE("switch share: a remote press that ends while not armed logs the next wait again") {
    // review-a38-3 nit: told_waiting was reset only once armed, so a second unarmed press went unlogged.
    const auto found = CoopRoomObjects::SwitchPlugsOf("InsideTheDekuTree", "Obj_StepSwitch_A_02", {-17.5f, 119.6f, -4.9f});
    REQUIRE(found.size() == 1);
    Sharer b;
    std::vector<proto::SwitchState> out;
    std::vector<std::string> notes;
    std::uint64_t t = 1000;
    proto::SwitchState on;
    on.player_number = 1;
    on.scene = "InsideTheDekuTree";
    on.name = "Obj_StepSwitch_A_02";
    on.place = {-17.5f, 119.6f, -4.9f};
    on.plug = PlugKey("OnState");
    on.on = true;
    const auto waits = [&notes] {
        std::size_t n = 0;
        for (const std::string& s : notes) n += s.find("waiting for") != std::string::npos ? 1 : 0;
        return n;
    };
    // its load guard off at the load
    const std::vector<Seen> unarmed{Seen{found[0], 0x2000, false, true, false, std::nullopt}};
    b.Receive(on, t);
    b.Tick("InsideTheDekuTree", unarmed, true, 2, t += 100, out, notes);
    b.Tick("InsideTheDekuTree", unarmed, true, 2, t += 100, out, notes);
    CHECK(waits() == 1);
    proto::SwitchState off = on;
    off.on = false;
    b.Receive(off, t);
    b.Tick("InsideTheDekuTree", unarmed, true, 2, t += 100, out, notes);
    CHECK(waits() == 1);
    b.Receive(on, t);
    b.Tick("InsideTheDekuTree", unarmed, true, 2, t += 100, out, notes);
    CHECK(waits() == 2);
}

TEST_CASE("switch share: a guarded line not armed is still our own: our press is sent") {
    // The presser's game: its own guard flag is not on yet when its player steps on (its asker plays the event).
    const auto found = CoopRoomObjects::SwitchPlugsOf("InsideTheDekuTree", "Obj_StepSwitch_A_02", {-17.5f, 119.6f, -4.9f});
    REQUIRE(found.size() == 1);
    Sharer a;
    std::vector<proto::SwitchState> out;
    std::vector<std::string> notes;
    const std::vector<Seen> seen{Seen{found[0], 0x3000, true, true, false, std::nullopt}};
    const auto holds = a.Tick("InsideTheDekuTree", seen, true, 2, 1000, out, notes);
    CHECK(holds.empty());
    REQUIRE(out.size() == 1);
    CHECK(out[0].on);
    CHECK(out[0].plug == PlugKey("OnState"));
}

TEST_CASE("switch share: two players on one switch keep a third game's hold (row 244)") {
    // piscesgamer97 (0.11.9, Dodongo's Cavern): two others stood on the moving-ground plate; each game held it for
    // the other and sent nothing, so the third game let go every ~5 s and the plate's logic ran again.
    std::array<Game, 3> g;
    for (std::uint8_t i = 0; i < 3; ++i) g[i].self = static_cast<std::uint8_t>(i + 1);
    std::array<bool, 3> pressing{true, true, false};
    std::array<bool, 3> held{};  // our hold keeps the plug 1 from the first set until we let go
    std::array<std::size_t, 3> delivered{};
    std::array<std::size_t, 3> let_go{};
    std::uint64_t t = 1000;
    const auto count = [](const Game& x, const char* text) {
        std::size_t n = 0;
        for (const auto& line : x.notes) n += line.find(text) != std::string::npos ? 1 : 0;
        return n;
    };
    const auto step = [&] {
        t += 100;
        for (std::size_t i = 0; i < 3; ++i) {
            g[i].on = pressing[i] || held[i];
            g[i].Tick(t);
            if (!g[i].holds.empty()) held[i] = true;
            const std::size_t n = count(g[i], "let go after");
            if (n != let_go[i]) held[i] = false;
            let_go[i] = n;
        }
        for (std::size_t i = 0; i < 3; ++i) {
            for (; delivered[i] < g[i].sent.size(); ++delivered[i]) {
                for (std::size_t j = 0; j < 3; ++j) {
                    if (j != i) g[j].sharer.Receive(g[i].sent[delivered[i]], t);
                }
            }
        }
    };
    // Both press in the same walk: both sent before either heard the other.
    step();
    CHECK(Has(g[0].notes, "our player's press: sent"));
    CHECK(Has(g[1].notes, "our player's press: sent"));
    for (int i = 0; i < 300; ++i) {  // 30 s
        step();
        CHECK(held[2]);
    }
    CHECK(count(g[2], "let go after") == 0);
    CHECK(Has(g[0].notes, "ours is resent while held"));
    CHECK_FALSE(Has(g[1].notes, "ours is resent while held"));
    // The lowest number steps off: the other still presses, so the third game is held again after a short handover.
    pressing[0] = false;
    for (int i = 0; i < 100; ++i) step();
    CHECK(held[2]);
    const std::size_t lapses = count(g[2], "let go after");
    for (int i = 0; i < 200; ++i) step();
    CHECK(count(g[2], "let go after") == lapses);  // steady again: no lapse every ~5 s
    // Both off: nothing latches; every game lets go and stays let go.
    pressing[1] = false;
    for (int i = 0; i < 150; ++i) step();
    for (std::size_t i = 0; i < 3; ++i) CHECK_FALSE(held[i]);
    const std::size_t sent = g[0].sent.size() + g[1].sent.size() + g[2].sent.size();
    for (int i = 0; i < 100; ++i) step();
    CHECK(g[0].sent.size() + g[1].sent.size() + g[2].sent.size() == sent);
}

TEST_CASE("switch share: without our number (0) nothing is resent while held, as before") {
    Game a;
    a.self = 0;
    std::uint64_t t = 1000;
    a.on = true;
    a.Tick(t);
    REQUIRE(a.sent.size() == 1);
    proto::SwitchState on = a.sent[0];
    on.player_number = 2;
    for (int i = 0; i < 50; ++i) {
        a.sharer.Receive(on, t);
        a.Tick(t += 100);
    }
    CHECK(a.sent.size() == 1);
}

// sync-holes p1: the fire plugs. Helpers for a torch line by its scene and place.
namespace {
const CoopRoomObjects::SwitchPlug* Torch(const char* scene, const char* name, std::array<float, 3> at) {
    const auto lines = CoopRoomObjects::SwitchPlugsOf(scene, name, at);
    REQUIRE(lines.size() == 1);
    return lines[0];
}
Seen At(const CoopRoomObjects::SwitchPlug* line, std::uint64_t address, bool on) {
    return Seen{line, address, on, true, true, std::nullopt};
}
proto::SwitchState TorchState(const CoopRoomObjects::SwitchPlug* line, std::uint8_t by, bool on) {
    proto::SwitchState m;
    m.player_number = by;
    m.scene = std::string(line->scene);
    m.name = std::string(line->name);
    m.place = line->place;
    m.plug = PlugKey(line->plug);
    m.on = on;
    return m;
}
}  // namespace

TEST_CASE("switch share: sync-holes p1: every line is one plug of one object (no twin within the match distance)") {
    for (const CoopRoomObjects::SwitchPlug& l : CoopRoomObjects::SwitchPlugs()) {
        CAPTURE(l.scene);
        CAPTURE(l.name);
        int same_plug = 0;
        for (const auto* other : CoopRoomObjects::SwitchPlugsOf(l.scene, l.name, l.place)) {
            if (other->plug == l.plug) ++same_plug;
        }
        CHECK(same_plug == 1);
        // "own" is no flag: the objects walk reads no flag named "own".
        for (const CoopRoomObjects::GuardFlag& g : CoopRoomObjects::GuardFlags(l)) CHECK(g.flag != CoopRoomObjects::kOwnGuard);
    }
    // The torch families are in, the fire walls and spider webs are not (room_objects.py FIRE_PLUGS).
    CHECK(CoopRoomObjects::SharedSwitchName("Obj_CandleStick_TimeExtinguish_A_01"));
    CHECK(CoopRoomObjects::SharedSwitchName("Obj_CandleStick_GlassTruth_A_02"));
    CHECK(CoopRoomObjects::SharedSwitchName("Obj_ShadowTemple_SpikeBoard_A_01"));
    CHECK_FALSE(CoopRoomObjects::SharedSwitchName("Obj_GerudoTrainingGround_FireWall_A_01"));
    CHECK_FALSE(CoopRoomObjects::SharedSwitchName("Obj_InsideTheDekuTree_SpiderWeb_A_01"));
    // Dodongo's torch room: three timed torches whose AND asks the shutter's event: guard "own".
    const auto* t = Torch("DodongoCavern", "Obj_CandleStick_TimeExtinguish_A_01", {36.2f, 100.0f, -59.7f});
    CHECK(CoopRoomObjects::OwnGuarded(*t));
    CHECK(CoopRoomObjects::FireLine(*t));
    CHECK(t->asks == "DodongoCavern_Gimmick_CandleStickShutter");
    CHECK(CoopRoomObjects::GuardFlags(*t).empty());
    // Zora's Domain: the torches set a flag, and the flag asks the chest's event: guarded too.
    const auto* z = Torch("ZoraDomain", "Obj_CandleStick_TimeExtinguish_A_01", {-14.3f, 103.8f, 17.8f});
    CHECK(CoopRoomObjects::OwnGuarded(*z));
    CHECK(z->asks == "TreasureBoxAppear_Magic_Big_Distance");
    CHECK_FALSE(CoopRoomObjects::OwnGuarded(*Plate()));
    CHECK_FALSE(CoopRoomObjects::FireLine(*Plate()));
}

TEST_CASE("switch share: sync-holes p1: a torch lit in A is held in B until A's goes out (no asker: the torch near the Goron)") {
    const auto* t = Torch("GoronCity", "Obj_CandleStick_A_02", {-2.7f, 102.2f, 22.1f});
    REQUIRE_FALSE(CoopRoomObjects::OwnGuarded(*t));
    Sharer a, b;
    std::vector<proto::SwitchState> out;
    std::vector<std::string> notes;
    std::uint64_t now = 1000;
    // A's player lights it: sent on.
    a.Tick("GoronCity", {At(t, 0x10, true)}, true, 1, now, out, notes);
    REQUIRE(out.size() == 1);
    CHECK(out[0].on);
    out[0].player_number = 1;
    b.Receive(out[0], now);
    // B holds it on its own torch every walk while A's burns (A resends every kResendMs).
    for (int i = 0; i < 30; ++i) {
        now += 100;
        const bool plug = i > 0;  // our set-bool made it 1 from the second walk
        const auto holds = b.Tick("GoronCity", {At(t, 0x20, plug)}, true, 2, now, out, notes);
        if (!plug) CHECK(holds == std::vector<Hold>{Hold{0x20, PlugKey("Burning")}});
        if (now % kResendMs == 0) b.Receive(TorchState(t, 1, true), now);
    }
    CHECK(Has(notes, "sync: torch from P1: Obj_CandleStick_A_02 Burning"));
    CHECK(Has(notes, "(held)"));
    // A's goes out: off. B lets go, and its own 0 is not sent (echo).
    b.Receive(TorchState(t, 1, false), now);
    out.clear();
    CHECK(b.Tick("GoronCity", {At(t, 0x20, true)}, true, 2, now += 100, out, notes).empty());
    CHECK(b.Tick("GoronCity", {At(t, 0x20, false)}, true, 2, now += 100, out, notes).empty());
    CHECK(out.empty());
    CHECK(Has(notes, "let go after"));
}

TEST_CASE("switch share: sync-holes p1: a torch that asks an event is held only while one of our own torches of it burns") {
    const auto* t1 = Torch("DodongoCavern", "Obj_CandleStick_TimeExtinguish_A_01", {36.2f, 100.0f, -59.7f});
    const auto* t2 = Torch("DodongoCavern", "Obj_CandleStick_TimeExtinguish_A_01", {40.8f, 100.0f, -41.1f});
    const auto* t3 = Torch("DodongoCavern", "Obj_CandleStick_TimeExtinguish_A_01", {49.5f, 100.0f, -64.1f});
    Sharer b;
    std::vector<proto::SwitchState> out;
    std::vector<std::string> notes;
    std::uint64_t now = 1000;
    bool p1 = false, p2 = false, p3 = false;  // B's torches as its game has them
    const auto walk = [&]() {
        return b.Tick("DodongoCavern", {At(t1, 0x31, p1), At(t2, 0x32, p2), At(t3, 0x33, p3)}, true, 2,
                      now += 100, out, notes);
    };
    // A lit torches 1 and 3; B's player lit nothing: nothing held (B's asker would ask the event: a replay; B gets
    // the result by the event's path), and the wait is logged once.
    b.Receive(TorchState(t1, 1, true), now);
    b.Receive(TorchState(t3, 1, true), now);
    for (int i = 0; i < 5; ++i) CHECK(walk().empty());
    CHECK(Has(notes, "no torch of ours for DodongoCavern_Gimmick_CandleStickShutter burns"));
    CHECK(Has(notes, "(not held)"));
    CHECK(out.empty());
    // B's player lights torch 2: sent, and from the next walk A's two are held: B's own AND completes, B's own asker
    // asks its own event (its player took part).
    p2 = true;
    walk();
    REQUIRE(out.size() == 1);
    CHECK(out[0].on);
    const auto holds = walk();
    CHECK(holds == std::vector<Hold>{Hold{0x31, PlugKey("Burning")}, Hold{0x33, PlugKey("Burning")}});
    // A lights torch 2 as well (both burn it): it stays ours, the holds of 1 and 3 do not flap.
    b.Receive(TorchState(t2, 1, true), now);
    p1 = p3 = true;
    for (int i = 0; i < 40; ++i) {
        walk();
        if (i % 10 == 0) {
            for (const auto* t : {t1, t2, t3}) b.Receive(TorchState(t, 1, true), now);
        }
    }
    CHECK_FALSE(Has(notes, "let go after"));
    // A's all go out: let go.
    for (const auto* t : {t1, t2, t3}) b.Receive(TorchState(t, 1, false), now);
    walk();
    CHECK(Has(notes, "let go after"));
    // After the echo, B's torches read 0 (out): B's player has no torch lit, a new press of A is not held.
    p1 = p2 = p3 = false;
    now += kEchoMs;
    walk();
    notes.clear();
    b.Receive(TorchState(t1, 1, true), now);
    CHECK(walk().empty());
    CHECK(Has(notes, "(not held)"));
}

TEST_CASE("switch share: sync-holes p2: the Spirit Temple's big mirror lit in A is held lit in B until A's light leaves it") {
    const auto* m = Torch("SpiritTemple", "Obj_SpiritTemple_Mirror_A_01", {0.0f, 159.3f, -54.7f});
    CHECK(m->plug == "LightHit");
    CHECK(m->asks.empty());
    CHECK(CoopRoomObjects::LightLine(*m));
    CHECK_FALSE(CoopRoomObjects::FireLine(*m));
    CHECK_FALSE(CoopRoomObjects::LightLine(*Plate()));
    Sharer a, b;
    std::vector<proto::SwitchState> out;
    std::vector<std::string> notes;
    std::uint64_t now = 1000;
    // Alone in the scene: nothing is sent.
    Sharer solo;
    CHECK(solo.Tick("SpiritTemple", {At(m, 0x10, true)}, false, 1, now, out, notes).empty());
    CHECK(out.empty());
    a.Tick("SpiritTemple", {At(m, 0x10, true)}, true, 1, now, out, notes);
    REQUIRE(out.size() == 1);
    CHECK(out[0].on);
    CHECK(out[0].plug == PlugKey("LightHit"));
    out[0].player_number = 1;
    b.Receive(out[0], now);
    CHECK(b.Tick("SpiritTemple", {At(m, 0x20, false)}, true, 2, now += 100, out, notes) ==
          std::vector<Hold>{Hold{0x20, PlugKey("LightHit")}});
    CHECK(Has(notes, "sync: light from P1: Obj_SpiritTemple_Mirror_A_01 LightHit"));
    CHECK(Has(notes, "(held)"));
    b.Receive(TorchState(m, 1, false), now);
    out.clear();
    CHECK(b.Tick("SpiritTemple", {At(m, 0x20, true)}, true, 2, now += 100, out, notes).empty());
    CHECK(b.Tick("SpiritTemple", {At(m, 0x20, false)}, true, 2, now += 100, out, notes).empty());
    CHECK(out.empty());  // our hold's echo is not sent back
    // B's own light on it afterwards is B's own: sent.
    b.Tick("SpiritTemple", {At(m, 0x20, true)}, true, 2, now += kEchoMs + 100, out, notes);
    REQUIRE(out.size() == 1);
    CHECK(out[0].on);
}

TEST_CASE("switch share: sync-holes p2: a light that asks an event has no line (a hold would replay it)") {
    CHECK_FALSE(CoopRoomObjects::SharedSwitchName("Obj_SpiritTemple_GoddessStatueFace_A_01"));
    CHECK(CoopRoomObjects::SwitchPlugsOf("SpiritTemple", "Obj_SolarSwitch_A_02", {-8.5f, 155.3f, -55.0f}).empty());
}

TEST_CASE("switch share: census-families-rest p10: two players who hit two eyes each finish the statue in both games") {
    constexpr const char* kStatue = "Obj_Gerudo_StoneStatue_B_01";
    // One actor, four lines (one per eye).
    const auto lines = CoopRoomObjects::SwitchPlugsOf("GerudoTrainingGround", kStatue, {-2.3f, 92.0f, -82.4f});
    REQUIRE(lines.size() == 4);
    for (const auto* l : lines) {
        CHECK(CoopRoomObjects::EyeLine(*l));
        CHECK_FALSE(CoopRoomObjects::FireLine(*l));
        CHECK_FALSE(CoopRoomObjects::LightLine(*l));
    }
    struct Game {
        Sharer sharer{};
        std::uint8_t number;
        std::uint64_t address;
        std::array<bool, 4> hit{};   // the eyes its own player hit
        std::array<bool, 4> plug{};  // the plugs as its game has them
        std::array<std::uint64_t, 4> set_until{};  // the Setter keeps setting a hold this long (kSetHoldMs)
        std::vector<proto::SwitchState> out{};
        std::vector<std::string> notes{};
        bool done() const { return plug[0] && plug[1] && plug[2] && plug[3]; }
    };
    Game a{.number = 1, .address = 0x51}, b{.number = 2, .address = 0x52}, c{.number = 3, .address = 0x53};
    std::uint64_t now = 1000;
    const auto walk = [&](std::initializer_list<Game*> games) {
        now += 100;
        for (Game* g : games) {
            std::vector<Seen> seen;
            for (std::size_t i = 0; i < 4; ++i) seen.push_back(At(lines[i], g->address, g->plug[i]));
            const auto holds = g->sharer.Tick("GerudoTrainingGround", seen, true, g->number, now, g->out, g->notes);
            // The statue's AI writes its own eye state each frame; the Setter sets a hold on top of it.
            for (std::size_t i = 0; i < 4; ++i) {
                for (const Hold& h : holds) {
                    if (h.key == PlugKey(lines[i]->plug)) g->set_until[i] = now + kSetHoldMs;
                }
                g->plug[i] = g->hit[i] || now < g->set_until[i];
            }
        }
        for (Game* g : games) {
            for (auto m : g->out) {
                m.player_number = g->number;
                for (Game* other : games) {
                    if (other != g) other->sharer.Receive(m, now);
                }
            }
            g->out.clear();
        }
    };
    // A hits two eyes; nobody else hit one yet: neither B nor C holds any (their askers would replay the event).
    a.hit = {true, true, false, false};
    for (int i = 0; i < 5; ++i) walk({&a, &b, &c});
    CHECK(b.plug == std::array<bool, 4>{});
    CHECK(Has(b.notes, "no eye of ours for GerudoTrainingGround_Room04_StoneGimmick is lit"));
    CHECK(Has(b.notes, "sync: eye from P1: Obj_Gerudo_StoneStatue_B_01 IsOn_"));
    CHECK_FALSE(a.done());
    // B hits the other two: all four are on in A's game and in B's, though neither player hit more than two.
    b.hit = {false, false, true, true};
    bool a_done = false, b_done = false, c_any = false;
    for (int i = 0; i < 10; ++i) {
        walk({&a, &b, &c});
        a_done = a_done || a.done();
        b_done = b_done || b.done();
        for (const bool on : c.plug) c_any = c_any || on;
    }
    CHECK(a_done);
    CHECK(b_done);
    // C's player hit none: nothing is held there, its game gets the result by the shared flag.
    CHECK_FALSE(c_any);
    // The statue goes down: each game's AI clears its own eyes, both let go and nothing stays on.
    a.hit = b.hit = {};
    for (int i = 0; i < 80; ++i) walk({&a, &b, &c});
    CHECK(a.plug == std::array<bool, 4>{});
    CHECK(b.plug == std::array<bool, 4>{});
}

TEST_CASE("switch share: sync-holes p1: a torch we lit before the room loaded again is no torch of ours") {
    const auto* t1 = Torch("DodongoCavern", "Obj_CandleStick_TimeExtinguish_A_01", {36.2f, 100.0f, -59.7f});
    const auto* t2 = Torch("DodongoCavern", "Obj_CandleStick_TimeExtinguish_A_01", {40.8f, 100.0f, -41.1f});
    for (const bool same_address : {false, true}) {
        CAPTURE(same_address);
        Sharer b;
        std::vector<proto::SwitchState> out;
        std::vector<std::string> notes;
        std::uint64_t now = 1000;
        // Our player lit torch 2, then player 1 lit it too: held, still ours, so torch 1 (player 1's) is held.
        b.Tick("DodongoCavern", {At(t1, 0x31, false), At(t2, 0x32, true)}, true, 2, now, out, notes);
        b.Receive(TorchState(t2, 1, true), now);
        b.Receive(TorchState(t1, 1, true), now);
        CHECK(b.Tick("DodongoCavern", {At(t1, 0x31, false), At(t2, 0x32, true)}, true, 2, now += 100, out, notes).size() == 1);
        // Our player leaves the room and comes back: new torches, out. Player 1's still burn: nothing is held.
        b.Tick("DodongoCavern", {}, true, 2, now += 100, out, notes);
        const std::uint64_t base = same_address ? 0x30 : 0x40;
        for (int i = 0; i < 20; ++i) {
            CHECK(b.Tick("DodongoCavern", {At(t1, base + 1, false), At(t2, base + 2, false)}, true, 2, now += 100, out,
                         notes).empty());
        }
    }
}

TEST_CASE("switch share: sync-holes p1: a SWITCH_STATE naming an object not in the table is dropped (N3)") {
    Sharer b;
    std::vector<proto::SwitchState> out;
    std::vector<std::string> notes;
    proto::SwitchState m;
    m.player_number = 1;
    m.scene = "GerudoTrainingGround";
    m.name = "Obj_GerudoTrainingGround_FireWall_A_01";
    m.place = {0.0f, 0.0f, 0.0f};
    m.plug = PlugKey("Burning");
    m.on = true;
    b.Receive(m, 1000);
    CHECK(CoopRoomObjects::SwitchPlugsOf(m.scene, m.name, m.place).empty());
    // Nothing of ours to hold: the walk keeps no such actor, and a known torch elsewhere is not touched.
    const auto* t = Torch("ZoraDomain", "Obj_CandleStick_TimeExtinguish_A_01", {-14.3f, 103.8f, 17.8f});
    CHECK(b.Tick("ZoraDomain", {At(t, 0x40, false)}, true, 2, 1100, out, notes).empty());
    CHECK(out.empty());
}

TEST_CASE("switch share: sync-holes p6: the held fire lines are given to the flame, whatever their plug reads") {
    const auto* t = Torch("GoronCity", "Obj_CandleStick_A_02", {-2.7f, 102.2f, 22.1f});
    Sharer b;
    std::vector<proto::SwitchState> out;
    std::vector<std::string> notes;
    b.Tick("GoronCity", {At(t, 0x20, false)}, true, 2, 1000, out, notes);
    CHECK(b.TakeFlames().empty());
    b.Receive(TorchState(t, 1, true), 1000);
    for (const bool plug : {false, true}) {
        b.Tick("GoronCity", {At(t, 0x20, plug)}, true, 2, 1100, out, notes);
        CHECK(b.TakeFlames() == std::vector<CoopTorchFlame::Torch>{{0x20, t}});
    }
    b.Receive(TorchState(t, 1, false), 1200);
    b.Tick("GoronCity", {At(t, 0x20, true)}, true, 2, 1200, out, notes);
    CHECK(b.TakeFlames().empty());
    // A timed switch is no torch.
    Game g;
    g.self = 2;
    proto::SwitchState m = TorchState(Plate(), 1, true);
    g.sharer.Receive(m, 1000);
    g.Tick(1000);
    CHECK(g.holds.size() == 1);
    CHECK(g.sharer.TakeFlames().empty());
}

TEST_CASE("switch share: sync-holes p6: a fire that began under a hold is never sent as our player's") {
    const auto* t = Torch("GoronCity", "Obj_CandleStick_A_02", {-2.7f, 102.2f, 22.1f});
    Sharer b;
    std::vector<proto::SwitchState> out;
    std::vector<std::string> notes;
    std::uint64_t now = 1000;
    b.Receive(TorchState(t, 1, true), now);
    b.Tick("GoronCity", {At(t, 0x20, false)}, true, 2, now, out, notes);
    b.Tick("GoronCity", {At(t, 0x20, true)}, true, 2, now += 100, out, notes);
    b.Receive(TorchState(t, 1, false), now);
    // Ours burns on long after the echo time: still the other player's fire.
    for (int i = 0; i < 60; ++i) b.Tick("GoronCity", {At(t, 0x20, true)}, true, 2, now += 100, out, notes);
    CHECK(out.empty());
    // It is out; then our player lights it: sent.
    b.Tick("GoronCity", {At(t, 0x20, false)}, true, 2, now += 100, out, notes);
    CHECK(out.empty());
    b.Tick("GoronCity", {At(t, 0x20, true)}, true, 2, now += 100, out, notes);
    REQUIRE(out.size() == 1);
    CHECK(out[0].on);
}

TEST_CASE("switch share: sync-holes p6: our own torch that went out under a hold and is lit again is the other's") {
    const auto* t = Torch("ZoraDomain", "Obj_CandleStick_TimeExtinguish_A_01", {-14.3f, 103.8f, 17.8f});
    Sharer b;
    std::vector<proto::SwitchState> out;
    std::vector<std::string> notes;
    std::uint64_t now = 1000;
    const auto walk = [&](bool plug) { b.Tick("ZoraDomain", {At(t, 0x20, plug)}, true, 2, now += 100, out, notes); };
    walk(true);  // our player's: sent
    REQUIRE(out.size() == 1);
    b.Receive(TorchState(t, 1, true), now);
    walk(true);
    walk(false);  // our fire's own 15 s ended under the hold; ours is lit again for player 1
    walk(true);
    b.Receive(TorchState(t, 1, false), now);
    walk(true);
    out.clear();
    now += kEchoMs;
    for (int i = 0; i < 30; ++i) walk(true);
    CHECK(out.empty());
    walk(false);  // out: our own press is told off, once
    REQUIRE(out.size() == 1);
    CHECK_FALSE(out[0].on);
}

TEST_CASE("switch share: sync-holes p6: a torch lit for another player does not count as ours for its event") {
    const auto* t1 = Torch("DodongoCavern", "Obj_CandleStick_TimeExtinguish_A_01", {36.2f, 100.0f, -59.7f});
    const auto* t2 = Torch("DodongoCavern", "Obj_CandleStick_TimeExtinguish_A_01", {40.8f, 100.0f, -41.1f});
    Sharer b;
    std::vector<proto::SwitchState> out;
    std::vector<std::string> notes;
    std::uint64_t now = 1000;
    const auto walk = [&](bool p1, bool p2) {
        return b.Tick("DodongoCavern", {At(t1, 0x31, p1), At(t2, 0x32, p2)}, true, 2, now += 100, out, notes);
    };
    walk(false, true);  // B's player lit torch 2
    b.Receive(TorchState(t1, 1, true), now);
    CHECK(walk(false, true).size() == 1);
    b.Receive(TorchState(t1, 1, false), now);
    walk(true, true);
    now += kEchoMs;
    // B's own torch 2 is out, torch 1 still burns from the hold: a new torch of A's is not held.
    walk(true, false);
    b.Receive(TorchState(t2, 1, true), now);
    walk(true, false);
    CHECK(walk(true, false).empty());
}

TEST_CASE("switch share: timed-torch-seen: a torch that is not held is given to the look, never to the hold") {
    const auto* t = Torch("DodongoCavern", "Obj_CandleStick_TimeExtinguish_A_01", {36.2f, 100.0f, -59.7f});
    const auto* mine = Torch("DodongoCavern", "Obj_CandleStick_TimeExtinguish_A_01", {40.8f, 100.0f, -41.1f});
    const std::vector<CoopTorchFlame::Torch> theirs{{0x20, t}};
    Sharer b;
    std::vector<proto::SwitchState> out;
    std::vector<std::string> notes;
    const auto tick = [&](bool my_torch, std::uint64_t now, std::set<std::uint8_t> away = {}) {
        return b.Tick("DodongoCavern", {At(t, 0x20, false), At(mine, 0x40, my_torch)}, true, 2, now, out, notes, away);
    };
    CHECK(tick(false, 1000).empty());
    CHECK(b.TakeTorchLooks().empty());
    b.Receive(TorchState(t, 1, true), 1000);  // also what a player who comes in later hears: it is resent
    CHECK(tick(false, 1100).empty());         // our asker is never raised
    CHECK(b.TakeTorchLooks() == theirs);
    CHECK(b.TakeFlames().empty());
    CHECK(out.empty());
    // The lighter's world stands still, then goes on.
    CHECK(tick(false, 1200, {1}).empty());
    CHECK(b.TakeTorchLooks().empty());
    CHECK(tick(false, 1300).empty());
    CHECK(b.TakeTorchLooks() == theirs);
    // Our player lights another torch of the set: theirs is held and burns for real.
    CHECK(tick(true, 1400).size() == 1);
    CHECK(b.TakeTorchLooks().empty());
    CHECK(b.TakeFlames() == theirs);
    // Ours is out first: let go, shown again. The lighter leaves: out.
    CHECK(tick(false, 1500).empty());
    CHECK(b.TakeTorchLooks() == theirs);
    b.Forget(1);
    CHECK(tick(false, 1600).empty());
    CHECK(b.TakeTorchLooks().empty());
    // A statue's eye is no torch: nothing to look at.
    const CoopRoomObjects::SwitchPlug* eye = nullptr;
    for (const auto& line : CoopRoomObjects::SwitchPlugs()) {
        if (line.plug == "IsOn_Xm" && CoopRoomObjects::OwnGuarded(line)) eye = &line;
    }
    REQUIRE(eye != nullptr);
    b.Receive(TorchState(eye, 1, true), 1700);
    b.Tick("GerudoTrainingGround", {At(eye, 0x60, false)}, true, 2, 1700, out, notes);
    CHECK(b.TakeTorchLooks().empty());
}

TEST_CASE("switch share: the torches of a place with a child and an adult scene are shared by the running scene's name") {
    // NEXT2-300 row 5: the table says GoronCity, the game runs GoronCity_Child: nothing was sent or taken there.
    const std::array<float, 3> places[] = {{2.5f, 99.0f, -8.8f}, {7.0f, 99.0f, 1.8f}, {1.8f, 99.0f, 9.7f}, {-4.7f, 99.0f, 8.7f}};
    for (const char* scene : {"GoronCity_Child", "GoronCity_Adult"}) {
        for (const auto& at : places) Torch(scene, "Obj_CandleStick_TimeExtinguish_A_01", at);
        Torch(scene, "Obj_CandleStick_A_02", {-2.7f, 102.2f, 22.1f});
    }
    Torch("ZoraDomain_Adult_Alternative", "Obj_CandleStick_TimeExtinguish_A_01", {-14.3f, 103.8f, 17.8f});
    Torch("HyruleField_Child", "Obj_CandleStick_TimeExtinguish_A_01", {-220.0f, 97.9f, 445.9f});
    Torch("HountedWasteland_Adult", "Obj_CandleStick_A_02", {12.7f, 86.9f, -98.5f});
    CHECK(CoopRoomObjects::SwitchPlugsOf("GoronCityX", "Obj_CandleStick_A_02", {-2.7f, 102.2f, 22.1f}).empty());

    const auto* t = Torch("GoronCity_Child", "Obj_CandleStick_TimeExtinguish_A_01", places[0]);
    Sharer a, b;
    std::vector<proto::SwitchState> out;
    std::vector<std::string> notes;
    a.Tick("GoronCity_Child", {At(t, 0x10, true)}, true, 1, 1000, out, notes);
    REQUIRE(out.size() == 1);
    CHECK(out[0].scene == "GoronCity_Child");
    auto on = out[0];
    on.player_number = 1;
    out.clear();
    const auto looks = [&](const char* scene, std::uint64_t now) {
        CHECK(b.Tick(scene, {At(t, 0x20, false)}, true, 2, now, out, notes).empty());  // our asker: never held
        return b.TakeTorchLooks().size();
    };
    // An adult in the same place is in another world: not lit there. Walking over to the child's scene shows it (the
    // press came before our first walk there), and going back drops it.
    b.Receive(on, 1000);
    CHECK(looks("GoronCity_Adult", 1100) == 0);
    b.Receive(on, 1200);
    CHECK(looks("GoronCity_Adult", 1300) == 0);
    CHECK(looks("GoronCity_Child", 1400) == 1);
    CHECK(looks("GoronCity_Adult", 1500) == 0);
    CHECK(out.empty());
}

TEST_CASE("switch share: both players light part of Goron City's torches: each holds the other's") {
    const auto* t1 = Torch("GoronCity_Child", "Obj_CandleStick_TimeExtinguish_A_01", {2.5f, 99.0f, -8.8f});
    const auto* t2 = Torch("GoronCity_Child", "Obj_CandleStick_TimeExtinguish_A_01", {7.0f, 99.0f, 1.8f});
    Sharer b;
    std::vector<proto::SwitchState> out;
    std::vector<std::string> notes;
    auto on = TorchState(t1, 1, true);
    on.scene = "GoronCity_Child";
    b.Receive(on, 1000);
    const auto holds = b.Tick("GoronCity_Child", {At(t1, 0x31, false), At(t2, 0x32, true)}, true, 2, 1100, out, notes);
    CHECK(holds == std::vector<Hold>{Hold{0x31, PlugKey("Burning")}});
    REQUIRE(out.size() == 1);
    CHECK(out[0].place == t2->place);
}

TEST_CASE("switch share: switch-look: a held plate is given to the look, and staying down is not our press") {
    Game g;
    g.self = 2;
    proto::SwitchState m;
    m.player_number = 1;
    m.scene = kScene;
    m.name = std::string(Plate()->name);
    m.place = Plate()->place;
    m.plug = PlugKey(Plate()->plug);
    m.on = true;
    g.sharer.Receive(m, 1000);
    g.Tick(1000);
    CHECK(g.sharer.TakeLooks() == std::vector<CoopSwitchLook::Look>{{0x1000, "Obj_StepSwitch_A_01"}});
    g.on = true;  // its own AI keeps it on now
    g.Tick(1100);
    m.on = false;
    g.sharer.Receive(m, 1200);
    for (std::uint64_t now = 1200; now < 6000; now += 100) g.Tick(now);
    CHECK(g.sharer.TakeLooks().empty());
    CHECK(g.sent.empty());
    // The room loaded again, the plate is up; our own press is sent.
    g.on = false;
    g.Tick(6000);
    g.on = true;
    g.Tick(6100);
    REQUIRE(g.sent.size() == 1);
    CHECK(g.sent[0].on);
}

TEST_CASE("switch share: NEXT2-222: a timed plate that waits for its load guard is shown pressed, not held") {
    const CoopRoomObjects::SwitchPlug* line = nullptr;
    for (const auto& l : CoopRoomObjects::SwitchPlugs()) {
        if (l.name == "Obj_StepSwitch_A_02" && l.scene == "InsideTheDekuTree") line = &l;
    }
    REQUIRE(line != nullptr);
    Sharer b;
    std::vector<proto::SwitchState> out;
    std::vector<std::string> notes;
    Seen seen{line, 0x2000, false, true, false, std::nullopt};  // its load guard is off
    b.Tick("InsideTheDekuTree", {seen}, true, 2, 1000, out, notes);
    CHECK(b.TakeLooks().empty());
    proto::SwitchState m;
    m.player_number = 1;
    m.scene = "InsideTheDekuTree";
    m.name = std::string(line->name);
    m.place = line->place;
    m.plug = PlugKey(line->plug);
    m.on = true;
    b.Receive(m, 1050);
    CHECK(b.Tick("InsideTheDekuTree", {seen}, true, 2, 1100, out, notes).empty());
    const auto looks = b.TakeLooks();
    REQUIRE(looks.size() == 1);
    CHECK(looks[0].address == 0x2000);
    CHECK(looks[0].look_only);
    CHECK_FALSE(looks[0].ours);
    m.on = false;
    b.Receive(m, 1150);
    for (std::uint64_t now = 1200; now < 4000; now += 100) b.Tick("InsideTheDekuTree", {seen}, true, 2, now, out, notes);
    CHECK(b.TakeLooks().empty());
    CHECK(out.empty());
}

TEST_CASE("switch share: another player's weight on our plate is not sent back as our press") {
    Sharer b;
    std::vector<proto::SwitchState> out;
    std::vector<std::string> notes;
    const auto tick = [&](bool on, bool weight, std::uint64_t now) {
        Seen seen{Plate(), 0x1000, on, true, true, std::nullopt};
        seen.others_weight = weight;
        return b.Tick(kScene, {seen}, true, 2, now, out, notes);
    };
    // The stander sets our OnState before the other player's message is here.
    tick(false, false, 1000);
    tick(true, true, 1100);
    CHECK(out.empty());
    proto::SwitchState m;
    m.player_number = 1;
    m.scene = kScene;
    m.name = std::string(Plate()->name);
    m.place = Plate()->place;
    m.plug = PlugKey(Plate()->plug);
    m.on = true;
    b.Receive(m, 1150);
    CHECK(tick(true, true, 1200).size() == 1);
    const auto looks = b.TakeLooks();
    REQUIRE(looks.size() == 1);
    CHECK_FALSE(looks[0].ours);
    // They step off. This plate stays on by itself: still not our press.
    m.on = false;
    b.Receive(m, 1300);
    for (std::uint64_t now = 1300; now < 5000; now += 100) tick(true, false, now);
    CHECK(out.empty());
    // Up again (a new load), pressed by our own player, who steps off while the other stands on it: on, then off.
    tick(false, false, 5000);
    tick(true, false, 5100);
    REQUIRE(out.size() == 1);
    CHECK(out[0].on);
    tick(true, true, 5200);
    REQUIRE(out.size() == 2);
    CHECK_FALSE(out[1].on);
}
