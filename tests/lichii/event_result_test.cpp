// SPDX-License-Identifier: GPL-3.0-or-later
// CoopEventResult (row 98(2), owner 07:40 UTC 2026-11-17): another player's room gimmick event gives our room its
// RESULT only (our asker's outputs, set with the game's set-bool), never a replay that binds our Link.
#include <doctest/doctest.h>

#include <array>
#include <map>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include "coop/protocol/codec.hpp"
#include "coop_event_result.h"
#include "coop_eye_switch.h"
#include "coop_live_events.h"
#include "coop_logic_probe.h"
#include "coop_logic_set.h"

namespace {
namespace p = CoopLogicProbe::addr;
namespace ls = CoopLogicSet::addr;

class FakeGuest : public CoopPuppet::Guest {
public:
    bool Read(std::uint64_t address, void* out, std::size_t size) override {
        auto* b = static_cast<std::uint8_t*>(out);
        for (std::size_t i = 0; i < size; ++i) {
            const auto it = bytes.find(address + i);
            b[i] = it == bytes.end() ? 0 : it->second;
        }
        return true;
    }
    bool Write(std::uint64_t address, const void* in, std::size_t size) override {
        const auto* b = static_cast<const std::uint8_t*>(in);
        for (std::size_t i = 0; i < size; ++i) bytes[address + i] = b[i];
        return true;
    }
    template <typename T>
    void Put(std::uint64_t address, T v) {
        Write(address, &v, sizeof v);
    }
    template <typename T>
    T Get(std::uint64_t address) {
        T v{};
        Read(address, &v, sizeof v);
        return v;
    }
    std::map<std::uint64_t, std::uint8_t> bytes;
};

constexpr std::uint64_t kMain = 0x7100000000;
constexpr std::uint64_t kAsker = 0x20000;
constexpr std::uint64_t kBlock = 0x9000;
const std::string kLadder = "InsideTheDekuTree_Gimmick_FallingLadder";
const std::string kDeku = "InsideTheDekuTree";
const std::string kWater = "InsideTheDekuTree_Gimmick_RoomG_WaterLevelDrop";

// Our asker's live logic: two bool output plugs, EventBool (root) and EventFinish (its right child), both 0.
struct Asker {
    std::uint64_t base = kAsker + 0x1000;
    std::uint64_t ValueAt(int plug) const { return base + 0x5000 + 0x100 * static_cast<std::uint64_t>(plug); }
    void Build(FakeGuest& g) const {
        g.Put<std::uint64_t>(kAsker + p::kActorLogic, base);
        g.Put<std::uint64_t>(base + p::kLogicInner, base + 0x1000);
        g.Put<std::uint64_t>(base + 0x1000 + p::kLogicState, 5);
        g.Put<std::uint64_t>(base + 0x1000 + p::kLogicTable, base + 0x2000);
        g.Put<std::uint64_t>(base + 0x2000 + p::kTableRootHolder, base + 0x3000);
        g.Put<std::uint64_t>(base + 0x3000 + p::kRoot, base + 0x4000);
        const std::uint32_t keys[] = {coop::protocol::flag_hash("EventBool"), coop::protocol::flag_hash("EventFinish")};
        for (int i = 0; i < 2; ++i) {
            const std::uint64_t node = base + 0x4000 + 0x100 * static_cast<std::uint64_t>(i);
            g.Put<std::uint32_t>(node + p::kKey, keys[i] ^ 7u);
            g.Put<std::uint8_t>(node + p::kType, CoopLogicProbe::kBool);
            g.Put<std::uint64_t>(node + p::kValue, ValueAt(i) | 2);
            g.Put<std::uint8_t>(ValueAt(i), 0);
        }
        g.Put<std::uint64_t>(base + 0x4000 + p::kRight, base + 0x4100);
    }
    // The plug index of a key the set-bool node names (the name's key), or -1.
    static int PlugOf(std::uint32_t key) {
        if (key == coop::protocol::flag_hash("EventBool")) return 0;
        if (key == coop::protocol::flag_hash("EventFinish")) return 1;
        return -1;
    }
};

// The svc cave for one frame: Step, run each call it asks as the game would, give back the result, until it asks
// nothing more. The game's set-bool writes 1 into the plug the node names, unless `sticks` is false (the asker's own
// AI writes it back to 0 at once).
struct Cave {
    FakeGuest g;
    Asker asker;
    bool present = true;
    bool sticks = true;
    bool takes_zero = true;  // issue 194: the set-bool writes the node's value byte, 0 too (false: a 0 is not taken)
    std::uint64_t dead_value = 0;  // fix-lizalfos-room-clear-guest-0152: a dead enemy's Dead output (0: none)
    int executes = 0;
    int zero_executes = 0;
    int mallocs = 0;
    std::uint64_t malloc_size = 0;
    // Row 165: performers (name -> address) and the game's AS play: slot 0 then shows the name it was given, unless
    // `shows` is false (another AS took slot 0 at once).
    std::map<std::string, std::uint64_t, std::less<>> performers;
    bool shows = true;
    std::vector<std::pair<std::uint64_t, std::string>> plays;  // (actor, AS) per play request
    CoopEyeSwitch::Finder Finder() {
        return [this](CoopPuppet::Guest&, std::uint64_t, std::span<const std::string_view> names,
                      const std::array<float, 3>&, float) {
            const bool asked = names.front() == "EventRequestActor";
            if (const auto it = performers.find(names.front()); it != performers.end()) {
                return std::vector<std::uint64_t>{it->second};
            }
            return asked && present ? std::vector<std::uint64_t>{kAsker} : std::vector<std::uint64_t>{};
        };
    }
    // A performer at `actor` with an AS controller whose slot 0 plays `name` (kept in its own cell here).
    void Performer(const std::string& name, std::uint64_t actor) {
        namespace pa = CoopPuppet::addr;
        performers[name] = actor;
        std::uint64_t at = actor;
        for (std::size_t i = 0; i < pa::kControllerPath.size(); ++i) {
            const std::uint64_t next = actor + 0x1000 * (i + 1);
            g.Put<std::uint64_t>(at + pa::kControllerPath[i], next);
            at = next;
        }
        g.Put<std::uint64_t>(at + pa::kSlots, actor + 0x6000);
        g.Put<std::uint64_t>(actor + 0x6000, actor + 0x7000);  // slot 0
        g.Put<std::uint64_t>(actor + 0x7000 + pa::kSlotName, actor + 0x8000);
        const char wait[] = "Wait";
        g.Write(actor + 0x8000, wait, sizeof wait);
    }
    std::string Text(std::uint64_t at) {
        std::string out;
        for (char c = g.Get<char>(at); c != 0 && out.size() < 80; c = g.Get<char>(at + out.size())) out += c;
        return out;
    }
    void Frame(CoopEventResult::Setter& s, std::uint64_t now_ms) {
        auto call = s.Step(g, false, 0, kMain, now_ms);
        for (int guard = 0; call && guard < 8; ++guard) {
            std::uint64_t result = 0;
            if (call->function == kMain + ls::kMalloc) {
                ++mallocs;
                malloc_size = call->x[0];
                result = kBlock;
            } else if (call->function == kMain + CoopPuppet::addr::kPlayAs) {
                const auto actor = g.Get<std::uint64_t>(call->x[0]);
                const auto name = g.Get<std::uint64_t>(call->x[0] + 8);
                plays.emplace_back(actor, Text(name));
                CHECK(name >= kBlock);
                CHECK(name + CoopEventResult::kPlayNameCell <= kBlock + malloc_size);  // in our block
                if (shows) g.Put<std::uint64_t>(actor + 0x7000 + CoopPuppet::addr::kSlotName, name);
            } else if (call->function == kMain + ls::kExecute) {
                ++executes;
                const int plug = Asker::PlugOf(g.Get<std::uint32_t>(kBlock + ls::kNodeKey));
                const auto value = g.Get<std::uint8_t>(kBlock + ls::kValueByte);
                if (dead_value != 0 && g.Get<std::uint32_t>(kBlock + ls::kNodeKey) == coop::protocol::flag_hash("Dead")) {
                    g.Put<std::uint8_t>(dead_value, value);
                }
                if (value == 0) ++zero_executes;
                if (plug >= 0 && sticks && (value != 0 || takes_zero)) g.Put<std::uint8_t>(asker.ValueAt(plug), value);
            }
            call = s.Step(g, true, result, kMain, now_ms);
        }
    }
    std::uint8_t Value(int plug) { return g.Get<std::uint8_t>(asker.ValueAt(plug)); }
};

bool Noted(const std::vector<std::string>& notes, const std::string& part) {
    for (const auto& n : notes) {
        if (n.find(part) != std::string::npos) return true;
    }
    return false;
}

}  // namespace

TEST_CASE("event result: the classes from the room graphs") {
    CHECK(CoopEventResult::IsLive(kWater));  // the basement water: its flags are its result (player test 6)
    CHECK(CoopEventResult::IsLive("InsideTheDekuTree_Gimmick_RoomH_CandleStick"));
    CHECK_FALSE(CoopEventResult::IsLive(kLadder));  // the ladder hangs on our asker's EventBool
    CHECK_FALSE(CoopEventResult::IsLive("NotAnEvent"));  // unknown: not live (held as before)
    const auto lines = CoopEventResult::AskerLines(kLadder, kDeku);
    REQUIRE_FALSE(lines.empty());
    CHECK(lines.front()->outputs == "EventBool+EventFinish");
    CHECK(CoopEventResult::AskerLines(kWater, kDeku).empty());
    CHECK(CoopEventResult::AskerLines(kLadder, "ForestTemple").empty());
    for (const auto& r : CoopEventResult::Results()) {
        CAPTURE(r.event);
        CHECK_FALSE(r.event.starts_with("HavePlayedEvent."));
        CHECK_FALSE(r.scene.empty());
    }
}

TEST_CASE("event result: the outputs split in order") {
    const auto two = CoopEventResult::SplitOutputs("EventBool+EventFinish");
    REQUIRE(two.size() == 2);
    CHECK(two[0] == "EventBool");
    CHECK(two[1] == "EventFinish");
    CHECK(CoopEventResult::SplitOutputs("EventBool").size() == 1);
    CHECK(CoopEventResult::SplitOutputs("").empty());
}

TEST_CASE("event result: the hold: a result guard waits until our result is set or we played it") {
    const auto cleared = coop::protocol::flag_hash("InsideTheDekuTree_RoomC_Cleared");
    const auto played_ladder = coop::protocol::flag_hash("HavePlayedEvent." + kLadder);
    const auto none = [](const std::string&) { return false; };

    auto h = CoopEventResult::HoldFor(kDeku, {}, none);
    CHECK(h.Waits(cleared));  // it would delete our asker before our result is set
    CHECK_FALSE(h.Releases(played_ladder));

    h = CoopEventResult::HoldFor(kDeku, {kLadder}, none);
    CHECK(h.Releases(played_ladder));  // our result is set: the played flag lands in the room
    CHECK(h.Releases(cleared));
    CHECK_FALSE(h.Waits(cleared));

    h = CoopEventResult::HoldFor(kDeku, {}, [&](const std::string& e) { return e == kLadder; });
    CHECK_FALSE(h.Waits(cleared));  // our game played it: our asker has run

    h = CoopEventResult::HoldFor("KokiriForest", {}, none);
    CHECK_FALSE(h.Waits(cleared));  // only in its scene
}

TEST_CASE("event result: fix-forest-0013: a marked event's played mark is what its own asker sets") {
    const std::string kPuzzle = "Dm_ForestTemple_0014";
    const std::string kUnlock = "IceCavern_Room06_SilverToken_Unlock";
    const auto solved = coop::protocol::flag_hash("ForestTemple_AmyPuzzleBoxCleard");
    const auto unlocked = coop::protocol::flag_hash("IceCavern_Room06_Unlocked");
    CHECK(CoopEventResult::PlayedFlag(kPuzzle) == "ForestTemple_AmyPuzzleBoxCleard");
    CHECK(CoopEventResult::PlayedHash(kPuzzle) == solved);
    CHECK(CoopEventResult::PlayedHash(kUnlock) == unlocked);
    CHECK(CoopEventResult::PlayedFlag(kLadder) == "HavePlayedEvent." + kLadder);
    CHECK(CoopEventResult::MarkerOf(kLadder) == nullptr);
    REQUIRE(CoopEventResult::MarkerOf(kPuzzle) != nullptr);
    CHECK(CoopEventResult::MarkerOf(kPuzzle)->writer == "Dm_ForestTemple_0013");

    // Our result set: the mark lands, not the other scene's flag (which is not held at all).
    const auto none = [](const std::string&) { return false; };
    auto h = CoopEventResult::HoldFor("ForestTemple", {kPuzzle}, none);
    CHECK(h.Releases(solved));
    CHECK_FALSE(h.Releases(coop::protocol::flag_hash("HavePlayedEvent." + kPuzzle)));
    h = CoopEventResult::HoldFor("IceCavern", {}, none);
    CHECK(h.Waits(unlocked));  // the mark is its result guard too: one hold, one release
    h = CoopEventResult::HoldFor("IceCavern", {kUnlock}, none);
    CHECK(h.Releases(unlocked));
    CHECK_FALSE(h.Waits(unlocked));

    // The box puzzle's corner keeper waits while the puzzle is not SOLVED in our game (the hook's played() reads the
    // mark), not only until the painting scene set it up: another game's pushes alone never complete ours.
    CHECK_FALSE(CoopEventResult::FollowKeepers("ForestTemple", none).empty());
    const auto before = CoopEventResult::FollowKeepers("ForestTemple", none).size();
    const auto after =
        CoopEventResult::FollowKeepers("ForestTemple", [&](const std::string& e) { return e == kPuzzle; }).size();
    CHECK(after + 1 == before);
}

TEST_CASE("event result: the eye switch path's guards wait only for a class-asker event") {
    const auto none = [](const std::string&) { return false; };
    // GTG room 03's step switch (the trigger reads it negated): its shutter event hangs on our asker.
    const auto gtg = coop::protocol::flag_hash("GerudoTrainingGround_Dungeon_Room03_StepSwitch");
    REQUIRE_FALSE(CoopEventResult::AskerLines("GerudoTrainingGround_03_ShutterOpen", "GerudoTrainingGround").empty());
    CHECK(CoopEventResult::HoldFor("GerudoTrainingGround", {}, none).Waits(gtg));
    CHECK(CoopEventResult::HoldFor("GerudoTrainingGround", {"GerudoTrainingGround_03_ShutterOpen"}, none).Releases(gtg));
    // Forest Temple room 02's gold eye: its shutter event is class live, its guard no longer waits (it waited for the
    // retired replay).
    const auto gold = coop::protocol::flag_hash("ForestTemple_Room02_GoldEyeSwitch_On");
    REQUIRE(CoopEventResult::IsLive("ForestTemple_Room02_ShutterOpen"));
    CHECK_FALSE(CoopEventResult::HoldFor("ForestTemple", {}, none).Waits(gold));
}

TEST_CASE("event result: a class-live event has nothing to set") {
    Cave cave;
    CoopEventResult::Setter s(cave.Finder());
    CHECK_FALSE(s.Want(kWater, kDeku));
    cave.Frame(s, 100);
    CHECK(cave.mallocs == 0);  // nothing asked of the game
}

namespace {
const std::string kStairs = "Dm_DodongoCave_0010";
const std::string kDodongo = "DodongoCavern";
const std::string kStair = "Obj_DodongoCave_BrokenStair_A_01";
const std::string kStairAs = "Obj_DodongoCave_BrokenStair_A_01_Demo_Anim";
constexpr std::uint64_t kStairActor = 0x100000;
}  // namespace

TEST_CASE("event result: row 165: an event whose performer's AS is its result is class asker") {
    // Run hs-dc-break: the played flag landing changed nothing in a loaded room (the room swaps the stair only at its
    // load); the event's own EventPlayAS on the stair is the live result.
    CHECK_FALSE(CoopEventResult::IsLive(kStairs));
    REQUIRE(CoopEventResult::AskerLines(kStairs, kDodongo).size() == 1);
    const auto plays = CoopEventResult::PlaysOf(kStairs, kDodongo);
    REQUIRE(plays.size() == 1);
    CHECK(plays[0]->actor == kStair);
    CHECK(plays[0]->as == kStairAs);
    // The same pattern elsewhere: the Forest Temple's box puzzle boxes, Ganon's Castle's lift rock.
    CHECK(CoopEventResult::PlaysOf("Dm_ForestTemple_0014", "ForestTemple").size() == 4);
    CHECK(CoopEventResult::PlaysOf("Dm_InsideGanonCastle_0035", "InsideGanonCastle").size() == 1);
    CHECK_FALSE(CoopEventResult::IsLive("Dm_ForestTemple_0014"));
    CHECK_FALSE(CoopEventResult::IsLive("Dm_InsideGanonCastle_0035"));
    // The Fire Temple's hammer stair is a door whose isOpen reads the shared flag live: no play, still live.
    CHECK(CoopEventResult::PlaysOf("Dm_FireTemple_0029", "FireTemple").empty());
    CHECK(CoopEventResult::IsLive("Dm_FireTemple_0029"));
    // Its played flag waits in its scene until our result is set (a result guard).
    const auto hold = CoopEventResult::HoldFor(kDodongo, {}, [](const std::string&) { return false; });
    CHECK(hold.Waits(coop::protocol::flag_hash("HavePlayedEvent." + kStairs)));
    const auto done = CoopEventResult::HoldFor(kDodongo, {kStairs}, [](const std::string&) { return false; });
    CHECK(done.Releases(coop::protocol::flag_hash("HavePlayedEvent." + kStairs)));
}

TEST_CASE("event result: row 165: our stair plays the event's AS once, then the result counts as set") {
    Cave cave;
    cave.Performer(kStair, kStairActor);
    CoopEventResult::Setter s(cave.Finder());
    s.Visit(kDodongo);
    REQUIRE(s.Want(kStairs, kDodongo));
    std::uint64_t now = 1000;
    for (int f = 0; f < 20 && !s.Applied().contains(kStairs); ++f) cave.Frame(s, now += 16);
    CHECK(s.Applied().contains(kStairs));
    REQUIRE(cave.plays.size() == 1);  // once: slot 0 showed it
    CHECK(cave.plays[0].first == kStairActor);
    CHECK(cave.plays[0].second == kStairAs);
    CHECK(cave.executes == 0);  // no asker output to set
    CHECK(cave.malloc_size >= CoopLogicSet::addr::kBlockSize + 0x30 + CoopEventResult::kPlayNameCell);
    const auto notes = s.TakeNotes();
    CHECK(Noted(notes, "our " + kStair + " plays " + kStairAs));
    CHECK(Noted(notes, "set (its performers' AS)"));
    // Asked again this visit: not played again.
    CHECK(s.Want(kStairs, kDodongo));
    cave.Frame(s, now += 16);
    CHECK(cave.plays.size() == 1);
}

namespace {
// Row 335: the room graph's fixed node output our stair's Logic_Delete input reads (one byte, the node's own memory).
constexpr std::uint64_t kLatchByte = 0x300000;

// Gives `actor` (a Cave performer) a live logic with one input plug, Logic_Delete, whose value address is `byte`.
void DeleteInput(FakeGuest& g, std::uint64_t actor, std::uint64_t byte) {
    const std::uint64_t holder = g.Get<std::uint64_t>(actor + p::kActorLogic);  // also its controller path's first hop
    const std::uint64_t base = actor + 0x10000;
    g.Put<std::uint64_t>(holder + p::kLogicInner, base);
    g.Put<std::uint64_t>(base + p::kLogicState, 5);
    g.Put<std::uint64_t>(base + p::kLogicTable, base + 0x1000);
    g.Put<std::uint64_t>(base + 0x1000 + p::kTableRootHolder, base + 0x2000);
    g.Put<std::uint64_t>(base + 0x2000 + p::kRoot, base + 0x3000);
    const std::uint64_t node = base + 0x3000;
    g.Put<std::uint32_t>(node + p::kKey, coop::protocol::flag_hash("Logic_Delete") ^ 7u);
    g.Put<std::uint8_t>(node + p::kType, CoopLogicSet::kInputType);
    g.Put<std::uint64_t>(node + p::kValue, byte);
    g.Put<std::uint8_t>(byte, 0);
}

// Runs frames from `now` (16 ms apart) until `until`.
void RunUntil(Cave& cave, CoopEventResult::Setter& s, std::uint64_t& now, std::uint64_t until) {
    while (now < until) cave.Frame(s, now += 16);
}
}  // namespace

TEST_CASE("event result: row 335: once its AS is done our stair gets its room graph's own delete (the swap)") {
    Cave cave;
    cave.Performer(kStair, kStairActor);
    DeleteInput(cave.g, kStairActor, kLatchByte);
    CoopEventResult::Setter s(cave.Finder());
    s.Visit(kDodongo);
    REQUIRE(s.Want(kStairs, kDodongo));
    std::uint64_t now = 1000;
    for (int f = 0; f < 20 && !s.Applied().contains(kStairs); ++f) cave.Frame(s, now += 16);
    REQUIRE(s.Applied().contains(kStairs));
    const std::uint64_t shown = now;
    // Its AS holds slot 0: no swap before kSwapAfterMs (the partner sees the stair go down first).
    RunUntil(cave, s, now, shown + CoopEventResult::kSwapAfterMs - 100);
    CHECK(cave.g.Get<std::uint8_t>(kLatchByte) == 0);
    RunUntil(cave, s, now, shown + CoopEventResult::kSwapAfterMs + 100);
    CHECK(cave.g.Get<std::uint8_t>(kLatchByte) == 1);
    CHECK(cave.plays.size() == 1);  // no replay, no other game call
    CHECK(cave.executes == 0);
    CHECK(Noted(s.TakeNotes(), "its room graph's Logic_Delete source 0x300000 set 1"));
    // The game deletes it (and makes the down stair): noted once, nothing more written.
    cave.performers.erase(kStair);
    cave.Frame(s, now += 16);
    CHECK(Noted(s.TakeNotes(), "is gone after our swap: its room graph made its end actor"));
    cave.g.Put<std::uint8_t>(kLatchByte, 0);
    RunUntil(cave, s, now, now + 1000);
    CHECK(cave.g.Get<std::uint8_t>(kLatchByte) == 0);
}

TEST_CASE("event result: row 335: the swap comes as soon as slot 0 leaves the AS") {
    Cave cave;
    cave.Performer(kStair, kStairActor);
    DeleteInput(cave.g, kStairActor, kLatchByte);
    CoopEventResult::Setter s(cave.Finder());
    s.Visit(kDodongo);
    REQUIRE(s.Want(kStairs, kDodongo));
    std::uint64_t now = 1000;
    for (int f = 0; f < 20 && !s.Applied().contains(kStairs); ++f) cave.Frame(s, now += 16);
    REQUIRE(s.Applied().contains(kStairs));
    cave.Frame(s, now += 16);
    CHECK(cave.g.Get<std::uint8_t>(kLatchByte) == 0);
    cave.g.Put<std::uint64_t>(kStairActor + 0x7000 + CoopPuppet::addr::kSlotName, kStairActor + 0x8000);  // "Wait"
    cave.Frame(s, now += 16);
    CHECK(cave.g.Get<std::uint8_t>(kLatchByte) == 1);
}

TEST_CASE("event result: row 335: no swap through a constant, without a logic, or after the room loads again") {
    {
        Cave cave;  // its Logic_Delete reads the game's static image (a constant): never written
        cave.Performer(kStair, kStairActor);
        const std::uint64_t constant = kMain + 0x4000000;
        DeleteInput(cave.g, kStairActor, constant);
        CoopEventResult::Setter s(cave.Finder());
        s.Visit(kDodongo);
        REQUIRE(s.Want(kStairs, kDodongo));
        std::uint64_t now = 1000;
        RunUntil(cave, s, now, now + CoopEventResult::kSwapAfterMs + 500);
        CHECK(cave.g.Get<std::uint8_t>(constant) == 0);
        CHECK(Noted(s.TakeNotes(), "static image"));
    }
    {
        Cave cave;  // a change-marked value word (bit 1): not ours to store into
        cave.Performer(kStair, kStairActor);
        DeleteInput(cave.g, kStairActor, kLatchByte | 2);
        CoopEventResult::Setter s(cave.Finder());
        s.Visit(kDodongo);
        REQUIRE(s.Want(kStairs, kDodongo));
        std::uint64_t now = 1000;
        RunUntil(cave, s, now, now + CoopEventResult::kSwapAfterMs + 500);
        CHECK(cave.g.Get<std::uint8_t>(kLatchByte) == 0);
        CHECK(Noted(s.TakeNotes(), "not swapped"));
    }
    {
        Cave cave;  // no logic read: given up after the wait, nothing written
        cave.Performer(kStair, kStairActor);
        CoopEventResult::Setter s(cave.Finder());
        s.Visit(kDodongo);
        REQUIRE(s.Want(kStairs, kDodongo));
        std::uint64_t now = 1000;
        RunUntil(cave, s, now, now + CoopEventResult::kSwapAfterMs + CoopEventResult::kSwapWaitMs + 500);
        CHECK(Noted(s.TakeNotes(), "has no Logic_Delete input we can read"));
    }
    {
        Cave cave;  // the room loads again before the swap: its load makes the end state, we write nothing
        cave.Performer(kStair, kStairActor);
        DeleteInput(cave.g, kStairActor, kLatchByte);
        CoopEventResult::Setter s(cave.Finder());
        s.Visit(kDodongo);
        REQUIRE(s.Want(kStairs, kDodongo));
        std::uint64_t now = 1000;
        for (int f = 0; f < 20 && !s.Applied().contains(kStairs); ++f) cave.Frame(s, now += 16);
        s.Visit("DodongoCavernBoss");
        s.Visit(kDodongo);
        RunUntil(cave, s, now, now + CoopEventResult::kSwapAfterMs + 500);
        CHECK(cave.g.Get<std::uint8_t>(kLatchByte) == 0);
    }
}

TEST_CASE("event result: p14: a floor another player dropped is swapped in our loaded room, by its shared flag") {
    REQUIRE(CoopEventResult::FlagSwaps().size() == 1);
    const auto& line = CoopEventResult::FlagSwaps()[0];
    const std::string floor(line.actor), scene(line.scene);
    constexpr std::uint64_t kFloor = 0x500000;
    const std::array<float, 3> away{line.at[0] + 8.0f, line.at[1], line.at[2]};
    const std::array<float, 3> on_it{line.at[0] + 1.0f, line.at[1], line.at[2] - 2.0f};
    bool flag = false;
    int asked = 0;
    const auto on = [&](std::string_view n) {
        ++asked;
        return flag && n == line.flag;
    };
    Cave cave;
    cave.Performer(floor, kFloor);
    DeleteInput(cave.g, kFloor, kLatchByte);
    cave.g.Put<char>(kFloor + 0x8000, 0);  // it plays no AS: nothing to wait for
    CoopEventResult::Setter s(cave.Finder());
    std::uint64_t now = 1000;
    const auto run = [&](const std::optional<std::array<float, 3>>& link, std::uint64_t ms) {
        for (const std::uint64_t until = now + ms; now < until;) {
            s.Visit(scene);
            s.Flags(on, link);
            cave.Frame(s, now += 16);
        }
    };
    SUBCASE("flag off: nothing, on: written once, no game call, the game takes it") {
        run(away, 3000);
        CHECK(cave.g.Get<std::uint8_t>(kLatchByte) == 0);
        flag = true;
        run(away, 100);
        CHECK(cave.g.Get<std::uint8_t>(kLatchByte) == 1);
        CHECK(cave.plays.empty());
        CHECK(cave.executes == 0);
        cave.performers.erase(floor);
        run(away, 100);
        CHECK(Noted(s.TakeNotes(), "is gone after our swap"));
        cave.g.Put<std::uint8_t>(kLatchByte, 0);
        run(away, 3000);
        CHECK(cave.g.Get<std::uint8_t>(kLatchByte) == 0);  // once a visit
    }
    SUBCASE("our Link on it, or his place not known: it waits until he is off") {
        flag = true;
        run(on_it, 15000);
        CHECK(cave.g.Get<std::uint8_t>(kLatchByte) == 0);
        run(std::nullopt, 1000);
        CHECK(cave.g.Get<std::uint8_t>(kLatchByte) == 0);
        run(away, 100);
        CHECK(cave.g.Get<std::uint8_t>(kLatchByte) == 1);
    }
    SUBCASE("our own floor fell (not at its placement): never written, a room loaded later still is") {
        flag = true;
        cave.performers.erase(floor);
        run(away, 5000);
        CHECK(cave.g.Get<std::uint8_t>(kLatchByte) == 0);
        cave.Performer(floor, kFloor);
        DeleteInput(cave.g, kFloor, kLatchByte);
        run(away, CoopEventResult::kSwapLookMs + 100);
        CHECK(cave.g.Get<std::uint8_t>(kLatchByte) == 1);
    }
    SUBCASE("another scene asks no flag") {
        flag = true;
        s.Visit(kDeku);  // no line of Gones either
        s.Flags(on, away);
        cave.Frame(s, now += 16);
        CHECK(asked == 0);
        CHECK(cave.g.Get<std::uint8_t>(kLatchByte) == 0);
    }
    // Under the floor, where the fallen one lies, is not on it.
    CHECK_FALSE(CoopEventResult::OverSwap(line, {line.at[0], line.at[1] - 5.3f, line.at[2]}));
}

TEST_CASE("event result: row 335: SwapByteNot") {
    CoopLogicProbe::Plug plug;
    plug.value = 0;
    plug.value_word = kLatchByte;
    CHECK(CoopEventResult::SwapByteNot(plug, kMain) == nullptr);
    plug.value_word = kLatchByte | 2;
    CHECK(CoopEventResult::SwapByteNot(plug, kMain) != nullptr);
    plug.value_word = 0;
    CHECK(CoopEventResult::SwapByteNot(plug, kMain) != nullptr);
    plug.value_word = kMain + 0x100;
    CHECK(CoopEventResult::SwapByteNot(plug, kMain) != nullptr);
    plug.value_word = kLatchByte;
    plug.value.reset();
    CHECK(CoopEventResult::SwapByteNot(plug, kMain) != nullptr);
}

TEST_CASE("event result: row 165: a performer not at its place is skipped, one that never shows is played twice") {
    {
        Cave cave;  // no stair here (our room shows its end already)
        CoopEventResult::Setter s(cave.Finder());
        s.Visit(kDodongo);
        REQUIRE(s.Want(kStairs, kDodongo));
        std::uint64_t now = 1000;
        for (int f = 0; f < 10; ++f) cave.Frame(s, now += 16);
        CHECK(s.Applied().contains(kStairs));
        CHECK(cave.plays.empty());
        CHECK(Noted(s.TakeNotes(), "is not at its place: skipped"));
    }
    {
        Cave cave;
        cave.Performer(kStair, kStairActor);
        cave.shows = false;
        CoopEventResult::Setter s(cave.Finder());
        s.Visit(kDodongo);
        REQUIRE(s.Want(kStairs, kDodongo));
        std::uint64_t now = 1000;
        for (int f = 0; f < 20; ++f) cave.Frame(s, now += 16);
        CHECK(cave.plays.size() == static_cast<std::size_t>(CoopEventResult::kMaxPlayCalls));
        CHECK(s.Applied().contains(kStairs));
        CHECK(Noted(s.TakeNotes(), "did not show " + kStairAs));
    }
}

TEST_CASE("event result: our asker's EventBool then EventFinish, each read 1 for 3 frames, then set") {
    Cave cave;
    cave.asker.Build(cave.g);
    CoopEventResult::Setter s(cave.Finder());
    s.Visit(kDeku);
    REQUIRE(s.Want(kLadder, kDeku));
    std::uint64_t now = 1000;
    for (int f = 0; f < 20 && !s.Applied().contains(kLadder); ++f) cave.Frame(s, now += 16);
    CHECK(s.Applied().contains(kLadder));
    CHECK(cave.mallocs == 1);  // one block, kept
    CHECK(cave.executes == 2);  // one set-bool per output
    CHECK(cave.Value(0) == 1);
    CHECK(cave.Value(1) == 1);
    const auto notes = s.TakeNotes();
    CHECK(Noted(notes, "no replay"));
    CHECK(Noted(notes, "set (EventBool+EventFinish)"));
    // Asked again this visit: nothing more is set.
    CHECK(s.Want(kLadder, kDeku));
    cave.Frame(s, now += 16);
    CHECK(cave.executes == 2);
}

TEST_CASE("event result: an output the asker writes back to 0 is not set, its flags stay held") {
    Cave cave;
    cave.asker.Build(cave.g);
    cave.sticks = false;
    CoopEventResult::Setter s(cave.Finder());
    s.Visit(kDeku);
    REQUIRE(s.Want(kLadder, kDeku));
    std::uint64_t now = 1000;
    for (int f = 0; f < 1500; ++f) cave.Frame(s, now += 16);  // past kSetTries tries of kTryMs, kRetryGapMs apart
    CHECK_FALSE(s.Applied().contains(kLadder));
    const auto notes = s.TakeNotes();
    CHECK(Noted(notes, "try 1 of 3 ended, again in 5 s"));
    CHECK(Noted(notes, "(an output did not stay 1; output "));
    CHECK(Noted(notes, "its flags stay held until we leave the dungeon or load"));
    // Not tried again this visit; a new visit tries again.
    const int before = cave.executes;
    s.Want(kLadder, kDeku);
    cave.Frame(s, now += 16);
    CHECK(cave.executes == before);
    s.Visit("KokiriForest");
    s.Visit(kDeku);
    CHECK(s.Want(kLadder, kDeku));
    cave.Frame(s, now += 16);
    CHECK(cave.executes == before + 1);
}

TEST_CASE("event result: no asker here: nothing set, the flags stay held") {
    Cave cave;
    cave.present = false;
    CoopEventResult::Setter s(cave.Finder());
    s.Visit(kDeku);
    REQUIRE(s.Want(kLadder, kDeku));
    std::uint64_t now = 1000;
    for (int f = 0; f < 1500; ++f) cave.Frame(s, now += 16);
    CHECK_FALSE(s.Applied().contains(kLadder));
    CHECK(cave.executes == 0);
    CHECK(Noted(s.TakeNotes(), "(our asker not found; output 0: 0 set-bools, read 0 after a set on 0 frames): its flags"));
}

TEST_CASE("fix-block-waits-room-event-0152: an asker deleted by its own result's flag counts as set") {
    // Owner, rc3, Dodongo's Cavern room 19: the other game's Room19_EventFinish landed and deleted our asker before our
    // set; three tries missed, the played flag stayed held and the pushed block never moved here.
    const std::string event = "DodongoCavern_Gimmick_SwitchShutter_Room19";
    Cave cave;
    cave.present = false;
    CoopEventResult::Setter s(cave.Finder());
    bool flag = true;
    const auto on = [&](std::string_view n) { return flag && n == "DodongoCavern_Room19_EventFinish"; };
    std::uint64_t now = 1000;
    const auto run = [&](int frames) {
        for (int f = 0; f < frames; ++f) {
            s.Visit(kDodongo);
            s.Flags(on, std::nullopt);
            cave.Frame(s, now += 16);
        }
    };
    run(1);
    REQUIRE(s.Want(event, kDodongo));
    SUBCASE("the flag is on: set, at once, no game call of ours") {
        run(5);
        CHECK(s.Applied().contains(event));
        CHECK(cave.executes == 0);
        CHECK(Noted(s.TakeNotes(), "our asker is gone by its own result: DodongoCavern_Room19_EventFinish"));
        // Its played flag lands then, and no block of the room waits any more.
        const auto none = [](const std::string&) { return false; };
        CHECK(CoopEventResult::HoldFor(kDodongo, s.Applied(), none).Releases(CoopEventResult::PlayedHash(event)));
        CHECK_FALSE(CoopEventResult::FollowKeepers(kDodongo, [&](const std::string& e) {
                        return s.Applied().contains(e);
                    }).contains(0xfc81551012767634ULL));
    }
    SUBCASE("the flag is off: our room may load yet, held as before") {
        flag = false;
        run(1500);
        CHECK_FALSE(s.Applied().contains(event));
        CHECK(Noted(s.TakeNotes(), "its flags stay held"));
    }
    SUBCASE("our asker is still here: our own set, as before") {
        cave.asker.Build(cave.g);
        cave.present = true;
        run(300);
        CHECK(s.Applied().contains(event));
        CHECK(cave.executes > 0);
    }
}

TEST_CASE("fix-owner-deku-blocks-resync-0152: a set that missed is tried again: our asker that loads later is set") {
    // The Deku basement block's event: our Link came near before its room was in; one miss held its flags and the
    // block (a follow keeper) for the whole visit.
    Cave cave;
    cave.asker.Build(cave.g);
    cave.present = false;
    CoopEventResult::Setter s(cave.Finder());
    s.Visit(kDeku);
    REQUIRE(s.Want(kLadder, kDeku));
    std::uint64_t now = 1000;
    for (int f = 0; f < 250; ++f) cave.Frame(s, now += 16);  // past kTryMs: the first try ends
    CHECK(Noted(s.TakeNotes(), "(our asker not found; output 0: 0 set-bools, read 0 after a set on 0 frames): try 1 of 3"));
    cave.present = true;  // the room loads
    for (int f = 0; f < 200; ++f) cave.Frame(s, now += 16);  // the gap waits: nothing set yet
    CHECK(cave.executes == 0);
    for (int f = 0; f < 300; ++f) cave.Frame(s, now += 16);  // the second try
    CHECK(s.Applied().contains(kLadder));
    const auto notes = s.TakeNotes();
    CHECK(Noted(notes, "try 2 of 3"));
    CHECK_FALSE(Noted(notes, "its flags stay held"));
}

TEST_CASE("fix-owner-deku-blocks-resync-0152: the title ends the visit, also back in the same scene") {
    Cave cave;
    cave.asker.Build(cave.g);
    cave.sticks = false;
    CoopEventResult::Setter s(cave.Finder());
    s.Visit(kDeku);
    REQUIRE(s.Want(kLadder, kDeku));
    std::uint64_t now = 1000;
    for (int f = 0; f < 1500; ++f) cave.Frame(s, now += 16);  // every try ends unset
    REQUIRE_FALSE(s.Applied().contains(kLadder));
    const int before = cave.executes;
    s.Want(kLadder, kDeku);
    cave.Frame(s, now += 16);
    CHECK(cave.executes == before);  // not again this visit
    s.Leave();  // the title; the save loads back into the Deku Tree
    CHECK(Noted(s.TakeNotes(), "the visit in InsideTheDekuTree ends"));
    s.Visit(kDeku);
    CHECK(s.Want(kLadder, kDeku));
    cave.Frame(s, now += 16);
    CHECK(cave.executes == before + 1);
}

TEST_CASE("fix-owner-deku-blocks-resync-0152: a set under way when the title comes counts nowhere") {
    Cave cave;
    cave.asker.Build(cave.g);
    cave.present = false;
    CoopEventResult::Setter s(cave.Finder());
    s.Visit(kDeku);
    REQUIRE(s.Want(kLadder, kDeku));
    std::uint64_t now = 1000;
    cave.Frame(s, now += 16);  // begun, our asker not loaded yet
    s.Leave();
    cave.Frame(s, now += 16);  // it ends now
    s.Visit(kDeku);
    cave.present = true;
    CHECK(s.Want(kLadder, kDeku));  // not ended in the new visit: wanted again
    for (int f = 0; f < 20; ++f) cave.Frame(s, now += 16);
    CHECK(s.Applied().contains(kLadder));
}

TEST_CASE("event result: our asker gone after our set (its graph took the result) counts as set") {
    Cave cave;
    cave.asker.Build(cave.g);
    CoopEventResult::Setter s(cave.Finder());
    s.Visit(kDeku);
    REQUIRE(s.Want(kLadder, kDeku));
    std::uint64_t now = 1000;
    cave.Frame(s, now += 16);  // malloc + the first set-bool
    REQUIRE(cave.executes == 1);
    cave.present = false;  // EventBool -> Logic_Delete: the room graph deleted our asker
    for (int f = 0; f < 5; ++f) cave.Frame(s, now += 16);
    CHECK(s.Applied().contains(kLadder));
    CHECK(Noted(s.TakeNotes(), "our asker is gone after our set"));
}

TEST_CASE("event result: nothing is set while an event of ours runs") {
    Cave cave;
    cave.asker.Build(cave.g);
    cave.g.Put<std::uint64_t>(kMain + CoopLiveEvents::addr::kEventStatePtr, 0x40000);
    cave.g.Put<std::uint64_t>(0x40000 + CoopLiveEvents::addr::kEventSession, 0x50000);
    CoopEventResult::Setter s(cave.Finder());
    s.Visit(kDeku);
    REQUIRE(s.Want(kLadder, kDeku));
    std::uint64_t now = 1000;
    for (int f = 0; f < 10; ++f) cave.Frame(s, now += 16);
    CHECK(cave.executes == 0);
    cave.g.Put<std::uint64_t>(0x40000 + CoopLiveEvents::addr::kEventSession, 0);  // it ended
    for (int f = 0; f < 20; ++f) cave.Frame(s, now += 16);
    CHECK(s.Applied().contains(kLadder));
}

TEST_CASE("event result: issue 194: an event of ours longer than kTryMs does not end the try, its clock waits too") {
    // A door or an item cutscene starting just after the decision: the try's 3 s ran out behind it and the timed lifts
    // never rose here ("not set here").
    Cave cave;
    cave.asker.Build(cave.g);
    cave.g.Put<std::uint64_t>(kMain + CoopLiveEvents::addr::kEventStatePtr, 0x40000);
    CoopEventResult::Setter s(cave.Finder());
    s.Visit(kDeku);
    REQUIRE(s.Want(kLadder, kDeku));
    std::uint64_t now = 1000;
    cave.Frame(s, now += 16);  // the try begins (malloc + its first frame), no event yet
    cave.g.Put<std::uint64_t>(0x40000 + CoopLiveEvents::addr::kEventSession, 0x50000);
    const int before = cave.executes;
    for (int f = 0; f < 400; ++f) cave.Frame(s, now += 16);  // 6.4 s, twice kTryMs
    CHECK(cave.executes == before);
    CHECK_FALSE(Noted(s.TakeNotes(), "not set here"));
    cave.g.Put<std::uint64_t>(0x40000 + CoopLiveEvents::addr::kEventSession, 0);  // it ended
    for (int f = 0; f < 20; ++f) cave.Frame(s, now += 16);
    CHECK(s.Applied().contains(kLadder));
    CHECK(Noted(s.TakeNotes(), "behind an event of ours"));
}

namespace {
const std::string kLifts = "InsideTheDekuTree_Gimmick_RoomD_PlatformUp";
// The room D lifts' result set once this visit (EventBool 1, our asker still here).
void LiftsSet(Cave& cave, CoopEventResult::Setter& s, std::uint64_t& now) {
    cave.asker.Build(cave.g);
    s.Visit(kDeku);
    REQUIRE(s.Want(kLifts, kDeku));
    for (int f = 0; f < 20 && !s.Applied().contains(kLifts); ++f) cave.Frame(s, now += 16);
    REQUIRE(s.Applied().contains(kLifts));
    REQUIRE(cave.Value(0) == 1);
    s.TakeNotes();
}
}  // namespace

TEST_CASE("event result: issue 194: a later press re-pulses a result set this visit: EventBool 0 then 1") {
    // fix-194-asker-repulse: lifts = ORPulse(asker.EventBool, AND(flag, plate)); our asker survived our set, so a later
    // press of another player moves our lifts only through a new rising edge of EventBool.
    Cave cave;
    CoopEventResult::Setter s(cave.Finder());
    CHECK_FALSE(s.Repulse(kLifts, kDeku));  // not set this visit: the first press's played flag sets it
    std::uint64_t now = 1000;
    LiftsSet(cave, s, now);
    const int before = cave.executes;
    const auto played = [](const std::string&) { return true; };  // our game has the played flag by now
    REQUIRE(s.Repulse(kLifts, kDeku));
    CHECK(s.Repulse(kLifts, kDeku));  // asked twice at once: one re-pulse
    std::vector<std::uint8_t> seen;
    for (int f = 0; f < 30; ++f) {
        s.Visit(kDeku, played);  // never dropped for the played flag
        cave.Frame(s, now += 16);
        if (seen.empty() || seen.back() != cave.Value(0)) seen.push_back(cave.Value(0));
    }
    CHECK(seen == std::vector<std::uint8_t>{0, 1});  // a falling edge, then one rise
    CHECK(cave.executes == before + 2);              // one set of 0, one of 1
    CHECK(cave.zero_executes == 1);
    const auto notes = s.TakeNotes();
    CHECK(Noted(notes, "re-pulse for another player's later press"));
    CHECK(Noted(notes, "re-pulse: our asker's EventBool is 0"));
    CHECK(Noted(notes, "re-pulse: set (EventBool)"));
    CHECK(s.Applied().contains(kLifts));
    // The next press re-pulses again; a new visit (the room loads again) has nothing to re-pulse.
    CHECK(s.Repulse(kLifts, kDeku));
    for (int f = 0; f < 30; ++f) cave.Frame(s, now += 16);
    CHECK(cave.executes == before + 4);
    s.Visit("KokiriForest");
    s.Visit(kDeku);
    CHECK_FALSE(s.Repulse(kLifts, kDeku));
}

TEST_CASE("event result: issue 194: a re-pulse whose 0 or 1 is not taken ends with a probe line, the result stands") {
    {
        Cave cave;
        CoopEventResult::Setter s(cave.Finder());
        std::uint64_t now = 1000;
        LiftsSet(cave, s, now);
        cave.takes_zero = false;  // the set-bool of 0 does not change the plug
        REQUIRE(s.Repulse(kLifts, kDeku));
        for (int f = 0; f < 300; ++f) cave.Frame(s, now += 16);  // past kTryMs
        const auto notes = s.TakeNotes();
        CHECK(Noted(notes, "re-pulse: not done (no 0"));
        CHECK(s.Applied().contains(kLifts));  // the first set stands, nothing given up
        CHECK(s.Repulse(kLifts, kDeku));      // and the next press tries again
    }
    {
        Cave cave;
        CoopEventResult::Setter s(cave.Finder());
        std::uint64_t now = 1000;
        LiftsSet(cave, s, now);
        REQUIRE(s.Repulse(kLifts, kDeku));
        for (int f = 0; f < 4; ++f) cave.Frame(s, now += 16);  // the 0 is in
        REQUIRE(cave.Value(0) == 0);
        cave.sticks = false;  // the asker's own AI writes 0 back at once
        for (int f = 0; f < 300; ++f) cave.Frame(s, now += 16);
        CHECK(Noted(s.TakeNotes(), "re-pulse: not done (no 1 after the 0"));
        CHECK(s.Applied().contains(kLifts));
    }
}

TEST_CASE("event result: a wanted event is dropped once our game played it or we left its scene") {
    Cave cave;
    cave.asker.Build(cave.g);
    cave.present = false;  // not loaded yet: it waits
    CoopEventResult::Setter s(cave.Finder());
    s.Visit(kDeku);
    REQUIRE(s.Want(kLadder, kDeku));
    std::uint64_t now = 1000;
    cave.Frame(s, now += 16);
    s.Visit(kDeku, [&](const std::string& e) { return e == kLadder; });  // our own asker ran it
    cave.present = true;
    for (int f = 0; f < 5; ++f) cave.Frame(s, now += 16);
    CHECK(cave.executes == 0);
    CHECK_FALSE(s.Applied().contains(kLadder));
}

TEST_CASE("event result: fix-forest-0013: our own set of a marked event's EventFinish raises its mark: still counts as set") {
    // The mark is what our asker's EventFinish sets, so "played" turns true in the middle of our own set.
    for (const bool deleted : {false, true}) {  // room 06's graph also deletes its asker by the mark
        const std::string event = deleted ? "IceCavern_Room06_SilverToken_Unlock" : "Dm_ForestTemple_0014";
        const std::string scene = deleted ? "IceCavern" : "ForestTemple";
        Cave cave;
        cave.asker.Build(cave.g);
        CoopEventResult::Setter s(cave.Finder());
        const auto played = [&](const std::string& e) { return e == event && cave.Value(1) == 1; };
        s.Visit(scene, played);
        REQUIRE(s.Want(event, scene));
        std::uint64_t now = 1000;
        for (int f = 0; f < 20 && !s.Applied().contains(event); ++f) {
            s.Visit(scene, played);
            cave.Frame(s, now += 16);
            if (deleted && cave.Value(1) == 1) cave.present = false;
        }
        CHECK(s.Applied().contains(event));
        CHECK(cave.executes == 2);
        CHECK_FALSE(Noted(s.TakeNotes(), "not set here"));
    }
}

namespace {
constexpr std::uint64_t kGtg02Counter = 0xb1f683aa91daf209ULL;
const std::vector<std::uint64_t> kGtg02Tokens = {0x0e741bc26e2c0697ULL, 0x1da71f60ac02ec12ULL, 0x4ab44ec9fa62841eULL,
                                                 0x77f9feaac7f28534ULL, 0xe09a166c192d8995ULL};
const std::vector<std::uint64_t> kFire15Slugs = {0x524d8f690c11944aULL, 0x7955892af6fcf0a2ULL, 0x8515bd766b65e010ULL,
                                                 0xa36a08d01e93953cULL, 0xf8119818b5e22a95ULL, 0xfc367bdaeb7524efULL};
}  // namespace

TEST_CASE("event result: the trigger table covers silver rupees, kills and shared flags (both classes)") {
    std::set<std::uint64_t> tokens;
    bool counter = false, flag = false, live_kill = false, jabu14 = false;
    for (const auto& t : CoopEventResult::Triggers()) {
        if (t.event == "GerudoTrainingGround_02_SilverToken_Unlock") {
            if (t.kind == CoopEventResult::Trigger::key) counter = counter || t.id == kGtg02Counter;
            if (t.kind == CoopEventResult::Trigger::token && t.group == kGtg02Counter) tokens.insert(t.id);
        }
        if (t.kind == CoopEventResult::Trigger::flag && t.name == "Gimmick_Insidejabujabu_Updown_MoveWater") flag = true;
        // fix-eye-switches-invert-bool-0153: read through an inverter, these only lower their trigger: no line
        CHECK(t.name != "ForestTemple_AmyPuzzleBoxCleard");
        CHECK(t.name != "ForestTemple_DefeatAmy");
        // g3-objects shares Jabu room 14's water flags: the upper switch's trigger reads one, so it waits too
        if (t.kind == CoopEventResult::Trigger::flag && t.name == "Gimmick_Insidejabujabu_Updown_MoveWater" &&
            t.event == "InsideJabuJabuBellyRoom14StepSwitch")
            jabu14 = true;
        // a class-live event's kills too (its played flag lands live, but our asker asks at the kill)
        if (t.kind == CoopEventResult::Trigger::kill && t.event == "GerudoTrainingGround_10_AppearTreasureBox") live_kill = true;
    }
    CHECK(counter);
    CHECK(tokens == std::set<std::uint64_t>(kGtg02Tokens.begin(), kGtg02Tokens.end()));
    CHECK(flag);
    CHECK(jabu14);
    CHECK(live_kill);
    CHECK(CoopEventResult::IsLive("GerudoTrainingGround_10_AppearTreasureBox"));
    // the silver rupee line is class asker: its result is set, and its trigger is covered too
    CHECK_FALSE(CoopEventResult::AskerLines("GerudoTrainingGround_02_SilverToken_Unlock", "GerudoTrainingGround").empty());
}

TEST_CASE("event result: shared silver rupees never complete our counter before our game played the event") {
    std::set<std::uint64_t> have;
    bool played = false;
    const auto is_played = [&](const std::string& e) {
        return played && e == "GerudoTrainingGround_02_SilverToken_Unlock";
    };
    const auto have_key = [&](std::uint64_t k) { return have.contains(k); };
    const auto hold = [&] { return CoopEventResult::HoldFor("GerudoTrainingGround", {}, is_played, have_key); };
    // nothing taken here: the counter's key and only the largest token wait; the other four land (a split collection)
    auto h = hold();
    CHECK(h.WaitsKey(kGtg02Counter));
    CHECK(h.WaitsKey(0xe09a166c192d8995ULL));
    for (std::size_t i = 0; i + 1 < kGtg02Tokens.size(); ++i) CHECK_FALSE(h.WaitsKey(kGtg02Tokens[i]));
    // the other player took four (they landed), ours never took the largest: it still waits, the counter is one short
    have.insert(kGtg02Tokens.begin(), kGtg02Tokens.end() - 1);
    CHECK(hold().WaitsKey(0xe09a166c192d8995ULL));
    // the largest landed first (our Link took it: our own key), then the last one missing waits instead
    have = {0xe09a166c192d8995ULL, 0x0e741bc26e2c0697ULL, 0x1da71f60ac02ec12ULL, 0x4ab44ec9fa62841eULL};
    h = hold();
    CHECK(h.WaitsKey(0x77f9feaac7f28534ULL));
    CHECK_FALSE(h.WaitsKey(0x0e741bc26e2c0697ULL));
    // our game played it (the played flag landed: our asker is disarmed): everything lands
    played = true;
    h = hold();
    CHECK_FALSE(h.WaitsKey(kGtg02Counter));
    CHECK_FALSE(h.WaitsKey(0x77f9feaac7f28534ULL));
    // another scene: nothing of it waits
    played = false;
    CHECK_FALSE(CoopEventResult::HoldFor("IceCavern", {}, is_played, have_key).WaitsKey(kGtg02Counter));
}

TEST_CASE("event result: a shared trigger flag waits until our game played the event, also once our result is set") {
    const auto water = coop::protocol::flag_hash("Gimmick_Insidejabujabu_Updown_MoveWater");
    bool played = false;
    const auto is_played = [&](const std::string&) { return played; };  // the flag has more than one reader: all of them played
    CHECK(CoopEventResult::HoldFor("InsideJabuJabuBelly", {}, is_played).Waits(water));
    CHECK_FALSE(CoopEventResult::HoldFor("DodongoCavern", {}, is_played).Waits(water));
    played = true;
    CHECK_FALSE(CoopEventResult::HoldFor("InsideJabuJabuBelly", {}, is_played).Waits(water));
    // Owner option A: an enemy clear's trigger flag (Amy's defeat for room 25's shutter) never waits: it lands live and
    // our own asker plays the clear.
    REQUIRE(CoopEventResult::IsEnemyClear("ForestTemple_Room25_CandleLight_ShutterOpen"));
    CHECK_FALSE(CoopEventResult::HoldFor("ForestTemple", {}, [](const std::string&) { return false; })
                    .Waits(coop::protocol::flag_hash("ForestTemple_DefeatAmy")));
    // the solved flag of the Forest Temple's box puzzle, which its trigger reads negated: not held for the trigger (in
    // the temple it still waits as its event's played mark: PlayedMarkers, CoopDungeon::HeldIn)
    CHECK_FALSE(CoopEventResult::HoldFor("ForestTemple", {}, [](const std::string&) { return false; })
                    .Waits(coop::protocol::flag_hash("ForestTemple_AmyPuzzleBoxCleard")));
    // a class-asker event's counter: our result set this visit but the played flag not landed yet: still waits
    const auto h = CoopEventResult::HoldFor("GerudoTrainingGround", {"GerudoTrainingGround_02_SilverToken_Unlock"},
                                            [](const std::string&) { return false; });
    CHECK(h.Releases(coop::protocol::flag_hash("HavePlayedEvent.GerudoTrainingGround_02_SilverToken_Unlock")));
    CHECK(h.WaitsKey(kGtg02Counter));
}

TEST_CASE("event result: the kill keeper: the largest live enemy of an unplayed event waits, the others die") {
    std::set<std::uint64_t> alive(kFire15Slugs.begin(), kFire15Slugs.end());
    bool played = false;
    const auto is_played = [&](const std::string& e) { return played && e == "FireTemple_15_OpenShutter"; };
    const auto keepers = [&] {
        return CoopEventResult::KillKeepers("FireTemple", [&](std::uint64_t h) { return alive.contains(h); }, is_played);
    };
    auto k = keepers();
    CHECK(k.contains(0xfc367bdaeb7524efULL));
    for (std::size_t i = 0; i + 1 < kFire15Slugs.size(); ++i) CHECK_FALSE(k.contains(kFire15Slugs[i]));
    // our Link killed the largest itself: the next largest live one keeps the event
    alive.erase(0xfc367bdaeb7524efULL);
    k = keepers();
    CHECK(k.contains(0xf8119818b5e22a95ULL));
    CHECK_FALSE(k.contains(0xfc367bdaeb7524efULL));
    // played here: nothing is kept; another scene: nothing either
    played = true;
    CHECK(keepers().empty());
    played = false;
    CHECK(CoopEventResult::KillKeepers("WaterTemple", [&](std::uint64_t h) { return alive.contains(h); }, is_played)
              .count(0xf8119818b5e22a95ULL) == 0);
}

TEST_CASE("event result: the kill keeper: an enemy our game owns is never kept, and no copy while one of ours lives") {
    // Rows 160/161: two owners of one event's enemies (Fire Temple room 15's slugs: the largest and the next one).
    constexpr std::uint64_t kA = 0xfc367bdaeb7524efULL;  // the largest: owned by the host
    constexpr std::uint64_t kB = 0xf8119818b5e22a95ULL;  // owned by player 2
    std::set<std::uint64_t> alive{kA, kB};
    std::set<std::uint64_t> mine;
    bool played = false;
    const auto keepers = [&] {
        return CoopEventResult::KillKeepers(
            "FireTemple", [&](std::uint64_t h) { return alive.contains(h); },
            [&](const std::string& e) { return played && e == "FireTemple_15_OpenShutter"; },
            [&](std::uint64_t h) { return mine.contains(h); });
    };
    // Player 2's game: B is ours, A a copy. The host's kill of A lands (B, ours, still lives).
    mine = {kB};
    CHECK(keepers().empty());
    alive.erase(kA);
    CHECK(keepers().empty());  // B's death (a remote hit too) is our own game's: never kept; our asker plays it
    // The host's game: A dead (ours), B a copy and the last one: its kill waits until the event's flags come.
    mine = {kA};
    CHECK(keepers() == std::set<std::uint64_t>{kB});
    played = true;
    CHECK(keepers().empty());
    // A game that owns neither (a third player): the largest live copy waits, as before.
    played = false;
    mine.clear();
    alive = {kA, kB};
    CHECK(keepers() == std::set<std::uint64_t>{kA});
    // Both ours (the owner of the whole fight): nothing is kept, a teammate's last hit lands here.
    mine = {kA, kB};
    CHECK(keepers().empty());
}

TEST_CASE("event result: owner option A: an enemy clear lock room keeps no kill, sets no result, its clear flag waits") {
    // Forest Temple room 4 (owner play 2026-12-14): P5 killed the last Stalfos; our copy's kill was kept, our result's
    // EventFinish raised the clear flag, which deleted that Stalfos and our asker before the death counted: the exit
    // stayed locked until a load. Now every game's kill lands and each game's own asker plays the clear.
    constexpr std::uint64_t kStalfosA = 0x16bf797c856ddcc9ULL;  // 1639162365107625161
    constexpr std::uint64_t kStalfosB = 0x921691d2cb1ba63bULL;  // 10526761513561859643
    const std::string event = "ForestTemple_Room04_OpenDoor_AppearTBox";
    REQUIRE(CoopEventResult::IsLockOnly(event));
    REQUIRE(CoopEventResult::IsEnemyClear(event));
    const auto none = [](const std::string&) { return false; };
    const auto all_alive = [](std::uint64_t) { return true; };
    const auto keepers = CoopEventResult::KillKeepers("ForestTemple", all_alive, none);
    CHECK_FALSE(keepers.contains(kStalfosA));
    CHECK_FALSE(keepers.contains(kStalfosB));
    // Dodongo's Lizalfos rooms (rows 160/161's case): no copy is kept by any game, whoever owns them.
    CHECK(CoopEventResult::KillKeepers("DodongoCavern", all_alive, none).count(0x23456e4b5b005315ULL) == 0);
    // No kill to redo either (nothing kept).
    CHECK(CoopEventResult::KillsToRedo("ForestTemple", {kStalfosA, kStalfosB}, {kStalfosB}, none).empty());
    // No result set: the setter refuses it, so the caller logs our own clear instead.
    CoopEventResult::Setter s([](CoopPuppet::Guest&, std::uint64_t, std::span<const std::string_view>,
                                 const std::array<float, 3>&, float) { return std::vector<std::uint64_t>{}; });
    s.Visit("ForestTemple");
    CHECK_FALSE(s.Want(event, "ForestTemple"));
    CHECK(s.Want("ForestTemple_Room27_ShutterOpen", "ForestTemple"));  // an eye switch: result only, as before
    // The clear flag (it deletes the Stalfos and the asker) and the played flag wait until our game played it.
    const auto clear = coop::protocol::flag_hash("Gimmick_DefeatEnemy_Open_ForestTemple_01");
    const auto h = CoopEventResult::HoldFor("ForestTemple", {}, none);
    CHECK(h.Waits(clear));
    CHECK_FALSE(h.Releases(coop::protocol::flag_hash("HavePlayedEvent." + event)));
    const auto ours = CoopEventResult::HoldFor("ForestTemple", {}, [&](const std::string& e) { return e == event; });
    CHECK_FALSE(ours.Waits(clear));
    // Switch and plate locks are no enemy clears.
    for (const auto* e : {"DodongoCavern_Gimmick_SwitchShutter_Room01", "SpritTemple_Room08_OpenShutter",
                          "SpiritTemple_Room19_SunSwitchShutterOpen", "ForestTemple_Room27_ShutterOpen"}) {
        CAPTURE(e);
        CHECK(CoopEventResult::IsLockOnly(e));
        CHECK_FALSE(CoopEventResult::IsEnemyClear(e));
    }
}

TEST_CASE("B1 Dark Link: his room runs its own clear, each game's Dark Link dies by itself") {
    // design-boss-darklink-morpha-0144 B1: tester-01111 longshot_log.4.txt: the copy's game kept the owner's kill,
    // set EventBool+EventFinish at once: WaterTemple_Room22_Cleared deleted the living Dark Link (still in DamageL).
    constexpr std::uint64_t kDarkLink = 0x4974202072beaec6ULL;
    const std::string event = "WaterTempleRoom22Clear";
    REQUIRE(CoopEventResult::IsEnemyClear(event));
    const auto none = [](const std::string&) { return false; };
    const auto all_alive = [](std::uint64_t) { return true; };
    CHECK_FALSE(CoopEventResult::KillKeepers("WaterTemple", all_alive, none).contains(kDarkLink));
    CoopEventResult::Setter s([](CoopPuppet::Guest&, std::uint64_t, std::span<const std::string_view>,
                                 const std::array<float, 3>&, float) { return std::vector<std::uint64_t>{}; });
    s.Visit("WaterTemple");
    CHECK_FALSE(s.Want(event, "WaterTemple"));
    // WaterTemple_Room22_Cleared (it deletes him) still waits until our game played the clear.
    const auto cleared = coop::protocol::flag_hash("WaterTemple_Room22_Cleared");
    CHECK(CoopEventResult::HoldFor("WaterTemple", {}, none).Waits(cleared));
    CHECK_FALSE(CoopEventResult::HoldFor("WaterTemple", {}, [&](const std::string& e) { return e == event; })
                    .Waits(cleared));
    // A player in the temple with no Dark Link: after kClearFallbackMs the clear replays here (fix-lockroom-clear-0152);
    // a replay that ends without landing gives it up, and his flags land.
    const std::vector<std::string> held{event};
    CHECK(s.GivenUp(held, 1000).empty());
    CHECK(s.GivenUp(held, 1000 + CoopEventResult::kLockFallbackMs).empty());
    s.TakeNotes();
    CHECK(s.GivenUp(held, 1000 + CoopEventResult::kClearFallbackMs).empty());
    const auto replayed = s.TakeNotes();
    REQUIRE(replayed.size() == 1);
    CHECK(replayed[0].find("the room clear replays for everyone") != std::string::npos);
    CHECK(CoopEventResult::HoldFor("WaterTemple", {}, none, nullptr, {event}).Releases(cleared));
    // kTriggers: Dark Link is the only kill row reading IsDeathEventPlay; it is no copy kept, no result set.
}

TEST_CASE("B1 Dark Link: another game's room lock waits at the door until our Link is well inside room 22") {
    const auto lock = coop::protocol::flag_hash(CoopEventResult::kFightLock);
    const auto none = [](const std::string&) { return false; };
    const auto at = [&](float x, float y, float z, bool our_lock = false) {
        return CoopEventResult::HoldFor("WaterTemple", {}, none, nullptr, {},
                                        CoopEventResult::FightHere{{x, y, z}, our_lock})
            .Waits(lock);
    };
    CHECK(at(-77.9f, 125.5f, -90.0f));    // room 7, before the door
    CHECK(at(-77.9f, 125.5f, -86.0f));    // in the doorway
    CHECK_FALSE(at(-77.9f, 125.5f, -62.0f));  // inside: it lands, the doors shut behind him
    CHECK_FALSE(at(-70.0f, 128.0f, -40.0f));
    CHECK(at(-77.9f, 125.5f, -33.0f));    // room 6, before the other door
    CHECK(at(-80.0f, 108.0f, -62.0f));    // room 21, under room 22
    CHECK(at(-50.0f, 125.5f, -62.0f));    // 28 m off the doors' line
    CHECK_FALSE(at(-77.9f, 125.5f, -90.0f, true));  // our own 1: a 0 (a clear) lands
    // The clear drops the wait: ours played, or given up.
    const std::string clear = "WaterTempleRoom22Clear";
    CHECK_FALSE(CoopEventResult::HoldFor("WaterTemple", {}, [&](const std::string& e) { return e == clear; }, nullptr,
                                         {}, CoopEventResult::FightHere{{-77.9f, 125.5f, -90.0f}, false})
                    .Waits(lock));
    CHECK_FALSE(CoopEventResult::HoldFor("WaterTemple", {}, none, nullptr, {clear},
                                         CoopEventResult::FightHere{{-77.9f, 125.5f, -90.0f}, false})
                    .Waits(lock));
    // Another scene, or no Link known: nothing waits.
    CHECK_FALSE(CoopEventResult::HoldFor("ForestTemple", {}, none, nullptr, {},
                                         CoopEventResult::FightHere{{-77.9f, 125.5f, -90.0f}, false})
                    .Waits(lock));
    CHECK_FALSE(CoopEventResult::HoldFor("WaterTemple", {}, none).Waits(lock));
    CHECK(CoopEventResult::InFightRoom({-78.5f, 126.3f, -63.5f}));  // his own placement
}

TEST_CASE("event result: crossing last kills: only the lowest-numbered owner lets the other's kill land, after a wait") {
    // review-dc-0118: P1 owns A, P2 owns B; each kills its own within one round trip, so each keeps the other's kill.
    constexpr std::uint64_t kA = 0x23456e4b5b005315ULL;
    constexpr std::uint64_t kB = 0x155ce1b2ba5028cfULL;
    constexpr auto kLong = CoopEventResult::kCrossingUs;
    const auto died = [](std::uint64_t own) { return [own](std::uint64_t h) { return h == own; }; };
    // P1's game keeps B's kill (B owned by 2), its own A died: lands once kept long enough.
    CHECK_FALSE(CoopEventResult::CrossingKillLands("DodongoCavern", kB, kLong - 1, 1, 2, died(kA)));
    CHECK(CoopEventResult::CrossingKillLands("DodongoCavern", kB, kLong, 1, 2, died(kA)));
    // P2's game keeps A's kill (A owned by 1): never by this rule; P1's flags end it.
    CHECK_FALSE(CoopEventResult::CrossingKillLands("DodongoCavern", kA, kLong * 4, 2, 1, died(kB)));
    // A third player who owned neither (or whose own died long before: the caller's gap check says false): waits.
    CHECK_FALSE(CoopEventResult::CrossingKillLands("DodongoCavern", kB, kLong * 4, 1, 2,
                                                   [](std::uint64_t) { return false; }));
    // Our own "died" enemy must be another kill actor of the same event, in the same scene.
    CHECK_FALSE(CoopEventResult::CrossingKillLands("DodongoCavern", kB, kLong, 1, 2, died(kB)));
    CHECK_FALSE(CoopEventResult::CrossingKillLands("DodongoCavern", kB, kLong, 1, 2, died(0x9cbd9c524b24df87ULL)));
    CHECK_FALSE(CoopEventResult::CrossingKillLands("FireTemple", kB, kLong, 1, 2, died(kA)));
    // Unknown numbers or owner: no tiebreak.
    CHECK_FALSE(CoopEventResult::CrossingKillLands("DodongoCavern", kB, kLong, 0, 2, died(kA)));
    CHECK_FALSE(CoopEventResult::CrossingKillLands("DodongoCavern", kB, kLong, 1, std::nullopt, died(kA)));
    CHECK_FALSE(CoopEventResult::CrossingKillLands("DodongoCavern", kB, kLong, 1, 0, died(kA)));
    CHECK_FALSE(CoopEventResult::CrossingKillLands("DodongoCavern", kB, kLong, 2, 2, died(kA)));
    // The first room's pair goes the same way (every kill line shares the rule).
    CHECK(CoopEventResult::CrossingKillLands("DodongoCavern", 0x9cbd9c524b24df87ULL, kLong, 1, 3,
                                             died(0x01fa0074fddbc182ULL)));
    // review-dc-0118 MUST 2: the lowest owner (1) left mid-wait. Player 2 keeps 1's kill of A: with 1 gone from our
    // scene, the scene's decider (now 2) lets it land; a third player who does not decide still waits.
    const auto none = [](std::uint64_t) { return false; };
    CHECK(CoopEventResult::CrossingKillLands("DodongoCavern", kA, kLong, 2, 1, died(kB), false, true));
    CHECK_FALSE(CoopEventResult::CrossingKillLands("DodongoCavern", kA, kLong - 1, 2, 1, died(kB), false, true));
    CHECK_FALSE(CoopEventResult::CrossingKillLands("DodongoCavern", kA, kLong, 3, 1, none, false, false));
    CHECK(CoopEventResult::CrossingKillLands("DodongoCavern", kA, kLong, 3, std::nullopt, none, false, true));
    // ... but only for a kill line of our scene.
    CHECK_FALSE(CoopEventResult::CrossingKillLands("FireTemple", kA, kLong, 2, 1, died(kB), false, true));
}

TEST_CASE("event result: the follow keepers: blocks on press switches wait, the box puzzle's largest corner waits") {
    std::set<std::string> played;
    const auto is_played = [&](const std::string& e) { return played.contains(e); };
    // Forest Temple Dm_ForestTemple_0014 (ForestTemple_MovableBox_Puzzle_Manager.CorrectPos): its four corners; only
    // the largest waits, so another game's pushes alone never complete our puzzle.
    constexpr std::array<std::uint64_t, 4> kCorners{0x1f0b64dac1bb1499ULL, 0x794f8e0396597b84ULL,
                                                    0x9340d4ba68f5feccULL, 0xebddc3cef6e36708ULL};
    auto k = CoopEventResult::FollowKeepers("ForestTemple", is_played);
    CHECK(k.contains(0xebddc3cef6e36708ULL));
    for (std::size_t i = 0; i + 1 < kCorners.size(); ++i) CHECK_FALSE(k.contains(kCorners[i]));
    // Dodongo's Cavern room 19: every block in the press switch's room waits (any of them can rest on it).
    constexpr std::array<std::uint64_t, 4> kRoom19{0x0f6a348ed7daaef4ULL, 0x244fd0ef8c5e5e01ULL,
                                                   0x641bc828409e0c24ULL, 0xfc81551012767634ULL};
    k = CoopEventResult::FollowKeepers("DodongoCavern", is_played);
    for (const auto h : kRoom19) CHECK(k.contains(h));
    CHECK(k.contains(0x8342f68da2a61311ULL));  // room 12's statue
    // A hammer switch (Spirit Temple room 8): the switch itself.
    CHECK(CoopEventResult::FollowKeepers("SpiritTemple", is_played).contains(0xcb61a9de736c9e1cULL));
    // Played here: that event's keepers go, the others stay; another scene: none of them.
    played.insert("DodongoCavern_Gimmick_SwitchShutter_Room19");
    k = CoopEventResult::FollowKeepers("DodongoCavern", is_played);
    for (const auto h : kRoom19) CHECK_FALSE(k.contains(h));
    CHECK(k.contains(0x8342f68da2a61311ULL));
    CHECK_FALSE(CoopEventResult::FollowKeepers("WaterTemple", is_played).contains(0xebddc3cef6e36708ULL));
    // The flag hold never takes a follow line (the world sync holds them).
    const auto h = CoopEventResult::HoldFor("ForestTemple", {}, is_played);
    for (const auto c : kCorners) CHECK_FALSE(h.WaitsKey(c));
    std::size_t follows = 0;
    for (const auto& t : CoopEventResult::Triggers()) follows += t.kind == CoopEventResult::Trigger::follow;
    CHECK(follows == 22);
}

TEST_CASE("event result: row 160: an owner downed, out, spectating, dead or loading cannot play the event") {
    namespace st = coop::protocol::status;
    CHECK(CoopEventResult::AbleToPlay(true, true, 0));
    CHECK(CoopEventResult::AbleToPlay(true, true, st::in_cutscene));  // the room event itself
    CHECK(CoopEventResult::AbleToPlay(true, true, st::paused | st::in_menu));
    CHECK_FALSE(CoopEventResult::AbleToPlay(false, true, 0));          // gone from our scene, as before
    CHECK_FALSE(CoopEventResult::AbleToPlay(true, false, 0));          // DBNO downed / spectating / out
    CHECK_FALSE(CoopEventResult::AbleToPlay(true, true, st::dead));
    CHECK_FALSE(CoopEventResult::AbleToPlay(true, true, st::loading)); // a void-out's respawn, a Try Again
    // Run 20261120-132403: B (2) owned and killed the last Lizalfos, then went down; A (1) kept its kill. With B
    // not able, A (the lowest able game) decides: the kept kill lands there after kCrossingUs.
    constexpr std::uint64_t kA = 0x23456e4b5b005315ULL;
    constexpr std::uint64_t kB = 0x155ce1b2ba5028cfULL;
    const auto none = [](std::uint64_t) { return false; };
    const std::array<std::uint8_t, 1> two{2};
    const auto able_but = [](std::uint8_t down) { return [down](std::uint8_t p) { return p != down; }; };
    CHECK(CoopEventResult::DeciderAmongAble(1, two, able_but(2)) == 1);
    CHECK(CoopEventResult::CrossingKillLands("DodongoCavern", kB, CoopEventResult::kCrossingUs, 1, 2, none,
                                             CoopEventResult::AbleToPlay(true, false, 0), true));
    // Player 1 is the one down: player 2 decides for the scene, though 1 is lower.
    CHECK(CoopEventResult::DeciderAmongAble(2, std::array<std::uint8_t, 1>{1}, able_but(1)) == 2);
    CHECK(CoopEventResult::DeciderAmongAble(1, two, able_but(1)) == 2);
    // Nobody able: nobody decides (the first game up again does).
    CHECK(CoopEventResult::DeciderAmongAble(1, two, [](std::uint8_t) { return false; }) == 0);
    // Everyone up: the lowest number, as Sync::DeciderOf.
    CHECK(CoopEventResult::DeciderAmongAble(3, std::array<std::uint8_t, 2>{2, 5}, [](std::uint8_t) { return true; }) == 2);
    CHECK(CoopEventResult::DeciderAmongAble(0, two, [](std::uint8_t) { return true; }) == 2);
    // An owner that is up and here still plays it: the other games only wait (no landing before its flags).
    CHECK_FALSE(CoopEventResult::CrossingKillLands("DodongoCavern", kB, CoopEventResult::kCrossingUs * 4, 1, 2, none,
                                                   CoopEventResult::AbleToPlay(true, true, 0), true));
    (void)kA;
}

TEST_CASE("event result: row 160: a whole room killed in this visit is killed again when a reload makes it") {
    constexpr std::uint64_t kA = 0x23456e4b5b005315ULL;
    constexpr std::uint64_t kB = 0x155ce1b2ba5028cfULL;
    const auto never = [](const std::string&) { return false; };
    CHECK(CoopEventResult::KillEventOf("DodongoCavern", kA) == "DodongoCavern_Gimmick_DefeatLizalfos02");
    CHECK_FALSE(CoopEventResult::KillEventOf("FireTemple", kA));
    CHECK_FALSE(CoopEventResult::KillEventOf("DodongoCavern", 0x1234ULL));
    // A's game: its own A seen dead, B's kill kept: both of the event are dead for the group.
    // Owner option A (12-15): an enemy clear lock room keeps no kill, so nothing of it is redone (each game's own
    // clear); the rule stays for every other kill event (the loop below).
    REQUIRE(CoopEventResult::IsEnemyClear("DodongoCavern_Gimmick_DefeatLizalfos02"));
    CHECK(CoopEventResult::KillsToRedo("DodongoCavern", {kA}, {kB}, never).empty());
    // Only one killed: the re-made room is a native refight.
    CHECK(CoopEventResult::KillsToRedo("DodongoCavern", {kA}, {}, never).empty());
    CHECK(CoopEventResult::KillsToRedo("DodongoCavern", {}, {kB}, never).empty());
    // Co-op idle (C #49): a host in a session, alone in the room, killed both itself and reloads before its event
    // played (no other game's kill kept here): no redo, the game's own refight, as solo.
    CHECK(CoopEventResult::KillsToRedo("DodongoCavern", {kA, kB}, {}, never).empty());
    // The event played here: nothing to redo.
    CHECK(CoopEventResult::KillsToRedo("DodongoCavern", {kA}, {kB},
                                       [](const std::string& e) { return e == "DodongoCavern_Gimmick_DefeatLizalfos02"; })
              .empty());
    // Another scene's hashes do not count.
    CHECK(CoopEventResult::KillsToRedo("FireTemple", {kA}, {kB}, never).empty());
    // Every 'last enemy -> event' line (kind kill) of every room: all its actors dead with one kept -> all of them;
    // all dead by our own game only -> none; one missing -> none of that event's.
    std::map<std::pair<std::string_view, std::string_view>, std::set<std::uint64_t>> events;
    for (const auto& t : CoopEventResult::Triggers()) {
        if (t.kind == CoopEventResult::Trigger::kill) events[{t.scene, t.event}].insert(t.id);
    }
    CHECK(events.size() >= 43);  // 43 kill events: the bow room's door waits for no kill (#611)
    for (const auto& [key, ids] : events) {
        CAPTURE(key.second);
        const std::set<std::uint64_t> one_kept{*ids.rbegin()};
        const auto redo = CoopEventResult::KillsToRedo(key.first, ids, one_kept, never);
        if (CoopEventResult::IsEnemyClear(key.second)) {
            bool shared = false;  // an id another event of the scene also names may come from that one
            for (const auto& [k2, ids2] : events) {
                if (k2 != key && k2.first == key.first && !CoopEventResult::IsEnemyClear(k2.second)) {
                    for (const auto id : ids) shared = shared || ids2.contains(id);
                }
            }
            if (!shared) CHECK(redo.empty());  // option A: never kept, never redone
            continue;
        }
        for (const auto id : ids) CHECK(redo.contains(id));
        const auto own_only = CoopEventResult::KillsToRedo(key.first, ids, {}, never);
        for (const auto id : ids) {
            bool shared = false;  // an id another event of the scene also names may come from that one
            for (const auto& [k2, ids2] : events) {
                if (k2 != key && k2.first == key.first && ids2.contains(id)) shared = true;
            }
            if (!shared) CHECK_FALSE(own_only.contains(id));
        }
        if (ids.size() > 1) {
            std::set<std::uint64_t> one_short = ids;
            const std::uint64_t missing = *one_short.begin();
            one_short.erase(one_short.begin());
            const auto partial = CoopEventResult::KillsToRedo(key.first, one_short, {*ids.rbegin()}, never);
            for (const auto id : ids) {
                // an id shared with another event of the scene may still come from that one
                bool shared = false;
                for (const auto& [k2, ids2] : events) {
                    if (k2 != key && k2.first == key.first && ids2.contains(id)) shared = true;
                }
                if (!shared) CHECK_FALSE(partial.contains(id));
            }
            (void)missing;
        }
    }
}

TEST_CASE("event result: row 160 (b): a kept kill's copy holds our key while kept, the key comes out before it lands") {
    CoopEventResult::KeptShield shield;
    using Step = CoopEventResult::KeptShield::Step;
    const std::set<std::uint64_t> live{0x100, 0x200};
    // Kept: our key goes in, one component at a time.
    auto next = shield.Next({0x100}, live);
    REQUIRE(next);
    CHECK(*next == Step{0x100, true});
    shield.Called(*next, true);
    CHECK(shield.On(0x100));
    CHECK_FALSE(shield.Next({0x100}, live));
    // Its kill is to land (no longer wanted): the key comes out first.
    next = shield.Next({}, live);
    REQUIRE(next);
    CHECK(*next == Step{0x100, false});
    shield.Called(*next, true);
    CHECK_FALSE(shield.On(0x100));
    // An actor that went (a reload): never called on, forgotten.
    shield.Called(Step{0x200, true}, true);
    CHECK(shield.On(0x200));
    CHECK_FALSE(shield.Next({}, {0x100}));
    CHECK_FALSE(shield.On(0x200));
    // Not in the walk: never asked.
    CHECK_FALSE(shield.Next({0x300}, live));
    // Failed calls are given up after kKeptShieldTries.
    for (unsigned i = 0; i < CoopEventResult::kKeptShieldTries; ++i) {
        next = shield.Next({0x100}, live);
        REQUIRE(next);
        shield.Called(*next, false);
    }
    CHECK(shield.GivenUp(Step{0x100, true}));
    CHECK_FALSE(shield.Next({0x100}, live));
    CHECK(CoopEventResult::kKeptShieldKey != 0xC0DB0D01u);  // not dbno's
    CHECK(CoopEventResult::kKeptShieldKey != 0xC0DB0D02u);  // not the PvP copies'
}

TEST_CASE("row 336: a lock-only event's set given up lands its flags as class live did (bounded fallback)") {
    using CoopEventResult::HoldFor;
    const std::string event = "DodongoCavern_Gimmick_DefeatLizalfos02";
    const std::uint32_t clear = coop::protocol::flag_hash("Gimmick_DefeatEnemy_Open_DodongoCave_02");
    const std::uint32_t played = coop::protocol::flag_hash("HavePlayedEvent." + event);
    REQUIRE(CoopEventResult::IsLockOnly(event));
    const auto none = [](const std::string&) { return false; };
    // not set yet: the clear flag waits for our asker's result
    CHECK(HoldFor("DodongoCavern", {}, none).Waits(clear));
    // given up: the clear flag and the played flag land, as in 0.12.0 (class live)
    const auto h = HoldFor("DodongoCavern", {}, none, nullptr, {event});
    CHECK_FALSE(h.Waits(clear));
    CHECK(h.Releases(clear));
    CHECK(h.Releases(played));
    // a class-asker event that was class asker before row 336 keeps its old floor (held until a leave or a load);
    // an own clear (B1, OWN_CLEARS: Dark Link's room) has the enemy clears' 30 s fallback instead
    for (const auto& g : CoopEventResult::Guards()) {
        const std::string e(g.event);
        if (CoopEventResult::IsLockOnly(e) || CoopEventResult::IsEnemyClear(e)) continue;
        CAPTURE(e);
        const std::uint32_t f = coop::protocol::flag_hash(std::string(g.flag));
        CHECK(HoldFor(g.scene, {}, none).Waits(f) == HoldFor(g.scene, {}, none, nullptr, {e}).Waits(f));
    }
}

TEST_CASE("row 336: Setter::GivenUp gives a lock-only event up kLockFallbackMs after it waits, per visit") {
    CoopEventResult::Setter s([](CoopPuppet::Guest&, std::uint64_t, std::span<const std::string_view>,
                                 const std::array<float, 3>&, float) { return std::vector<std::uint64_t>{}; });
    const std::string lock = "DodongoCavern_Gimmick_SwitchShutter_Room12";  // a plate's lock: no enemy clear
    const std::string other = "DodongoCavern_Gimmick_EyeSwitch";  // class asker before row 336
    REQUIRE(CoopEventResult::IsLockOnly(lock));
    REQUIRE_FALSE(CoopEventResult::IsEnemyClear(lock));
    REQUIRE_FALSE(CoopEventResult::IsLockOnly(other));
    s.Visit("DodongoCavern");
    const std::vector<std::string> held{lock, other};
    CHECK(s.GivenUp(held, 1000).empty());
    CHECK(s.GivenUp(held, 1000 + CoopEventResult::kLockFallbackMs - 1).empty());
    const auto up = s.GivenUp(held, 1000 + CoopEventResult::kLockFallbackMs);
    CHECK(up == std::set<std::string>{lock});
    CHECK(s.TakeNotes().size() == 1);  // noted once
    CHECK(s.GivenUp(held, 99999) == std::set<std::string>{lock});
    CHECK(s.TakeNotes().empty());
    // nothing waits (co-op idle, solo): nothing is given up, the clock never starts
    s.Visit("FireTemple");
    CHECK(s.GivenUp({}, 50000).empty());
    CHECK(s.GivenUp({}, 99999).empty());
    // a new visit starts the clock again
    s.Visit("DodongoCavern");
    CHECK(s.GivenUp(held, 200000).empty());
}

TEST_CASE("owner option A: an enemy clear is given up kClearFallbackMs after it waits, its clock started again in an event") {
    CoopEventResult::Setter s([](CoopPuppet::Guest&, std::uint64_t, std::span<const std::string_view>,
                                 const std::array<float, 3>&, float) { return std::vector<std::uint64_t>{}; });
    const std::string clear = "DodongoCavern_Gimmick_DefeatLizalfos02";
    REQUIRE(CoopEventResult::IsEnemyClear(clear));
    s.Visit("DodongoCavern");
    const std::vector<std::string> held{clear};
    CHECK(s.GivenUp(held, 1000).empty());
    CHECK(s.GivenUp(held, 1000 + CoopEventResult::kLockFallbackMs).empty());  // not the 10 s of a plain lock
    // our Link in an event (a kill near it waits): the clock stops
    CHECK(s.GivenUp(held, 20000, true).empty());
    CHECK(s.GivenUp(held, 1000 + CoopEventResult::kClearFallbackMs).empty());
    CHECK(s.Wanted().empty());
    // fix-lizalfos-room-clear-guest-0152: only the event's own time (9 s here) is added, not the whole 30 s again
    CHECK(s.GivenUp(held, 10000 + CoopEventResult::kClearFallbackMs - 1).empty());
    CHECK(s.Wanted().empty());
    // fix-lockroom-clear-0152: the fallback sets our asker's result (the room clear replays here); its flags land
    // only if that set ends without landing
    CHECK(s.GivenUp(held, 10000 + CoopEventResult::kClearFallbackMs).empty());
    CHECK(s.Wanted() == std::vector<std::string>{clear});
    const auto notes = s.TakeNotes();
    REQUIRE(notes.size() == 1);
    CHECK(notes[0].find("never died in our walk") != std::string::npos);
    CHECK(s.GivenUp(held, 99999).empty());
    CHECK(s.Wanted().size() == 1);  // asked once
}

TEST_CASE("fix-deku-blocks-0152: a follow keeper's step switch is known, a hammer switch's is not") {
    const auto deku = CoopEventResult::FollowSpots("InsideTheDekuTree");
    REQUIRE(deku.contains(0x83a1177e914c9c03ULL));
    CHECK(deku.at(0x83a1177e914c9c03ULL)[0] == doctest::Approx(-10.2f));
    CHECK(deku.at(0x83a1177e914c9c03ULL)[2] == doctest::Approx(-9.0f));
    CHECK(!CoopEventResult::FollowSpots("FireTemple").contains(0x036315ba2c3705b6ULL));  // hammer switch: held whole
    // The only other one: Dodongo room 12's Amos statue. A new switch line that lets one more keeper follow shows here.
    CHECK(deku.size() == 1);
    const auto dodongo = CoopEventResult::FollowSpots("DodongoCavern");
    CHECK(dodongo.size() == 5);  // and room 19's four push blocks (fix-block-waits-room-event-0152)
    REQUIRE(dodongo.contains(0xfc81551012767634ULL));
    CHECK(dodongo.at(0xfc81551012767634ULL)[0] == doctest::Approx(0.3f));
    CHECK_FALSE(dodongo.contains(0x56b7b1d67ffe622bULL));  // room 2's Armos statue: held whole
    REQUIRE(dodongo.contains(0x8342f68da2a61311ULL));
    CHECK(dodongo.at(0x8342f68da2a61311ULL)[0] == doctest::Approx(-49.0f));
    for (const char* scene : {"FireTemple", "ForestTemple", "InsideGanonCastle", "SpiritTemple"}) {
        CHECK(CoopEventResult::FollowSpots(scene).empty());
    }
    const auto water = CoopEventResult::FollowSpots("WaterTemple");
    CHECK(water.size() == 1);
    CHECK(water.contains(0xce77a8f0da18626cULL));  // room 14's block
}

TEST_CASE("fix-owner-dodongo-lizalfos-chest-0152: an enemy clear's kill actors as our walk shows them, one line a change") {
    const std::string clear = "DodongoCavern_Gimmick_DefeatLizalfos02";
    REQUIRE(CoopEventResult::IsEnemyClear(clear));
    constexpr std::uint64_t kA = 0x155ce1b2ba5028cf;  // its two Lizalfos (kTriggers)
    constexpr std::uint64_t kB = 0x23456e4b5b005315;
    std::map<std::uint64_t, bool> walk{{kA, true}};  // A alive, B not in our walk
    const auto seen = [&walk](std::uint64_t h) -> std::optional<bool> {
        const auto w = walk.find(h);
        return w == walk.end() ? std::nullopt : std::optional<bool>(w->second);
    };
    const auto not_played = [](const std::string&) { return false; };
    auto foes = CoopEventResult::EnemyClearFoes("DodongoCavern", seen, not_played);
    std::map<std::uint64_t, CoopEventResult::ClearFoe> state;
    for (const auto& f : foes) {
        if (f.event == clear) state[f.hash] = f.state;
    }
    REQUIRE(state.size() == 2);
    CHECK(state[kA] == CoopEventResult::ClearFoe::alive);
    CHECK(state[kB] == CoopEventResult::ClearFoe::absent);
    // another scene, or the event played here: nothing
    for (const auto& f : CoopEventResult::EnemyClearFoes("ForestTemple", seen, not_played)) CHECK(f.event != clear);
    const auto played = [&clear](const std::string& e) { return e == clear; };
    for (const auto& f : CoopEventResult::EnemyClearFoes("DodongoCavern", seen, played)) CHECK(f.event != clear);
    // the lines
    using CoopEventResult::ClearFoe;
    const CoopEventResult::ClearFoeSeen a{clear, kA, ClearFoe::alive};
    CHECK(CoopEventResult::ClearFoeLine(a, std::nullopt)->find("is in our walk, alive") != std::string::npos);
    const CoopEventResult::ClearFoeSeen gone{clear, kA, ClearFoe::absent};
    CHECK(CoopEventResult::ClearFoeLine(gone, ClearFoe::alive)->find("no death seen here") != std::string::npos);
    CHECK_FALSE(CoopEventResult::ClearFoeLine(gone, ClearFoe::dead));    // gone after its death: counted
    CHECK_FALSE(CoopEventResult::ClearFoeLine(gone, std::nullopt));      // never in our walk: no line
    const CoopEventResult::ClearFoeSeen dead{clear, kA, ClearFoe::dead};
    CHECK(CoopEventResult::ClearFoeLine(dead, ClearFoe::alive)->find("0x155ce1b2ba5028cf died here") != std::string::npos);
    CHECK(CoopEventResult::ClearFoeLine(a, ClearFoe::dead)->find("alive again") != std::string::npos);
}

TEST_CASE("fix-owner-dodongo-lizalfos-chest-0152: an enemy clear's fallback held back by our Link's event is said once") {
    CoopEventResult::Setter s([](CoopPuppet::Guest&, std::uint64_t, std::span<const std::string_view>,
                                 const std::array<float, 3>&, float) { return std::vector<std::uint64_t>{}; });
    const std::string clear = "DodongoCavern_Gimmick_DefeatLizalfos01";
    REQUIRE(CoopEventResult::IsEnemyClear(clear));
    s.Visit("DodongoCavern");
    const std::vector<std::string> held{clear};
    CHECK(s.GivenUp(held, 1000, true).empty());
    CHECK(s.TakeNotes().empty());
    CHECK(s.GivenUp(held, 1000 + CoopEventResult::kClearFallbackMs, true).empty());
    const auto notes = s.TakeNotes();
    REQUIRE(notes.size() == 1);
    CHECK(notes[0].find("our Link is in an event") != std::string::npos);
    CHECK(s.GivenUp(held, 2000 + CoopEventResult::kClearFallbackMs, true).empty());
    CHECK(s.TakeNotes().empty());  // once
    // the event ends: the fallback runs kClearFallbackMs from its last frame, as before
    const std::uint64_t last = 2000 + CoopEventResult::kClearFallbackMs;
    CHECK(s.GivenUp(held, last + CoopEventResult::kClearFallbackMs).empty());  // fix-lockroom-clear-0152: replays
    const auto replayed = s.TakeNotes();
    REQUIRE(replayed.size() == 1);
    CHECK(replayed[0].find("the room clear replays for everyone") != std::string::npos);
}

TEST_CASE("fix-lockroom-clear-0152: every enemy of a lock room dead here: the room clear replays for everyone") {
    using CoopEventResult::ClearFoe;
    const std::string clear = "DodongoCavern_Gimmick_DefeatLizalfos02";
    constexpr std::uint64_t kA = 0x155ce1b2ba5028cf;  // its two Lizalfos (kTriggers)
    constexpr std::uint64_t kB = 0x23456e4b5b005315;
    // which rooms are all dead: each enemy dead now, or gone after our walk showed it dead
    const std::vector<CoopEventResult::ClearFoeSeen> both_dead{{clear, kA, ClearFoe::dead}, {clear, kB, ClearFoe::dead}};
    CHECK(CoopEventResult::ClearsAllDead(both_dead, {}) == std::set<std::string>{clear});
    const std::vector<CoopEventResult::ClearFoeSeen> one_gone{{clear, kA, ClearFoe::dead}, {clear, kB, ClearFoe::absent}};
    CHECK(CoopEventResult::ClearsAllDead(one_gone, {kB}) == std::set<std::string>{clear});
    const std::vector<CoopEventResult::ClearFoeSeen> one_up{{clear, kA, ClearFoe::dead}, {clear, kB, ClearFoe::alive}};
    CHECK(CoopEventResult::ClearsAllDead(one_up, {kA, kB}).empty());
    // one that left our walk alive (unloaded, or never made here) did not die here: the 30 s fallback's case
    CHECK(CoopEventResult::ClearsAllDead(one_gone, {}).empty());
    CHECK(CoopEventResult::ClearsAllDead(one_gone, {kA}).empty());
    const std::vector<CoopEventResult::ClearFoeSeen> elsewhere{{clear, kA, ClearFoe::absent}, {clear, kB, ClearFoe::absent}};
    CHECK(CoopEventResult::ClearsAllDead(elsewhere, {}).empty());  // another room: never seen here
    CoopEventResult::SetAllDead("DodongoCavern", {clear});
    CHECK(CoopEventResult::AllDead("DodongoCavern") == std::set<std::string>{clear});
    CHECK(CoopEventResult::AllDead("ForestTemple").empty());
    CoopEventResult::SetAllDead("", {});

    // the host cleared the room (its played flag waits here), both Lizalfos are dead in our walk and our own clear
    // does not play: kClearReplayMs later our asker's result is set, long before the 30 s fallback
    CoopEventResult::Setter s([](CoopPuppet::Guest&, std::uint64_t, std::span<const std::string_view>,
                                 const std::array<float, 3>&, float) { return std::vector<std::uint64_t>{}; });
    s.Visit("DodongoCavern");
    const std::vector<std::string> held{clear};
    const std::set<std::string> dead{clear};
    CHECK(s.GivenUp(held, 1000, false, {}).empty());
    CHECK(s.GivenUp(held, 2000, false, dead).empty());
    CHECK(s.GivenUp(held, 2000 + CoopEventResult::kClearReplayMs - 1, false, dead).empty());
    CHECK(s.Wanted().empty());
    CHECK(s.GivenUp(held, 2000 + CoopEventResult::kClearReplayMs, false, dead).empty());  // set, not given up
    CHECK(s.Wanted() == std::vector<std::string>{clear});
    const auto notes = s.TakeNotes();
    REQUIRE(notes.size() == 1);
    CHECK(notes[0].find("every enemy of the room is dead in our walk") != std::string::npos);
    CHECK(notes[0].find("the room clear replays for everyone") != std::string::npos);
    CHECK(s.GivenUp(held, 99999, false, dead).empty());
    CHECK(s.Wanted().size() == 1);  // asked once a visit

    // an enemy alive again (a reload re-made it) starts the clock again; our Link in an event holds it
    CoopEventResult::Setter t([](CoopPuppet::Guest&, std::uint64_t, std::span<const std::string_view>,
                                 const std::array<float, 3>&, float) { return std::vector<std::uint64_t>{}; });
    t.Visit("DodongoCavern");
    CHECK(t.GivenUp(held, 1000, false, dead).empty());
    CHECK(t.GivenUp(held, 3000, false, {}).empty());
    CHECK(t.GivenUp(held, 4000, false, dead).empty());
    CHECK(t.GivenUp(held, 1000 + CoopEventResult::kClearReplayMs, false, dead).empty());
    CHECK(t.Wanted().empty());
    CHECK(t.GivenUp(held, 4000 + CoopEventResult::kClearReplayMs, true, dead).empty());  // in an event
    CHECK(t.Wanted().empty());
    // that event over: our room's own clear, which waited behind it, has the whole time again
    CHECK(t.GivenUp(held, 4001 + CoopEventResult::kClearReplayMs, false, dead).empty());
    CHECK(t.Wanted().empty());
    CHECK(t.GivenUp(held, 4000 + 2 * CoopEventResult::kClearReplayMs, false, dead).empty());
    CHECK(t.Wanted() == std::vector<std::string>{clear});

    // a save loaded back into the same scene before the set was done: the new visit asks the replay again
    t.Leave();
    t.TakeNotes();
    t.Visit("DodongoCavern");
    CHECK(t.GivenUp(held, 50000, false, dead).empty());
    CHECK(t.TakeNotes().empty());
    CHECK(t.GivenUp(held, 50000 + CoopEventResult::kClearReplayMs, false, dead).empty());
    const auto again = t.TakeNotes();
    REQUIRE(again.size() == 1);
    CHECK(again[0].find("the room clear replays for everyone") != std::string::npos);
}

namespace {
// One bool output plug "Dead" in the live logic of the enemy at `actor`; returns its value's address.
std::uint64_t BuildDead(FakeGuest& g, std::uint64_t actor) {
    const std::uint64_t base = actor + 0x1000;
    g.Put<std::uint64_t>(actor + p::kActorLogic, base);
    g.Put<std::uint64_t>(base + p::kLogicInner, base + 0x1000);
    g.Put<std::uint64_t>(base + 0x1000 + p::kLogicState, 5);
    g.Put<std::uint64_t>(base + 0x1000 + p::kLogicTable, base + 0x2000);
    g.Put<std::uint64_t>(base + 0x2000 + p::kTableRootHolder, base + 0x3000);
    g.Put<std::uint64_t>(base + 0x3000 + p::kRoot, base + 0x4000);
    g.Put<std::uint32_t>(base + 0x4000 + p::kKey, coop::protocol::flag_hash("Dead") ^ 7u);
    g.Put<std::uint8_t>(base + 0x4000 + p::kType, CoopLogicProbe::kBool);
    g.Put<std::uint64_t>(base + 0x4000 + p::kValue, (base + 0x5000) | 2);
    g.Put<std::uint8_t>(base + 0x5000, 0);
    return base + 0x5000;
}
}  // namespace

TEST_CASE("fix-lizalfos-room-clear-guest-0152: a dead copy still standing is counted, then the result is set") {
    // Player log 12-23, the second Lizalfos room: the copy's life was 0, its body stood for over 8 s, its Dead never rose.
    const std::string clear = "DodongoCavern_Gimmick_DefeatLizalfos02";
    const std::string foe = "Enemy_MiddleBoss_Lizalfos";
    constexpr std::uint64_t kFoe = 0x60000;
    Cave cave;
    cave.performers[foe] = kFoe;
    cave.dead_value = BuildDead(cave.g, kFoe);
    CoopEventResult::Setter s(cave.Finder());
    s.Visit("DodongoCavern");
    const std::vector<std::string> held{clear};
    const std::set<std::string> dead{clear};
    CoopEventResult::DeadCopies copies;
    copies.standing.push_back({clear, 0x23456e4b5b005315, kFoe, foe, {94.3f, 114.9f, -49.0f}});
    copies.copies.insert(clear);
    CHECK(s.GivenUp(held, 1000, false, dead, std::nullopt, copies).empty());
    cave.Frame(s, 1000);
    CHECK(cave.executes == 0);  // its own death may still end
    const std::uint64_t due = 1000 + CoopEventResult::kClearReplayMs;
    CHECK(s.GivenUp(held, due, false, dead, std::nullopt, copies).empty());
    CHECK(s.Wanted().empty());  // our room's own clear first
    for (std::uint64_t f = 0; f < 6; ++f) cave.Frame(s, due + 16 * f);
    CHECK(cave.g.Get<std::uint8_t>(cave.dead_value) == 1);
    CHECK(cave.executes == 1);
    CHECK(Noted(s.TakeNotes(), "its Dead is 1"));
    CHECK(s.GivenUp(held, due + CoopEventResult::kCountedMs - 1, false, dead, std::nullopt, copies).empty());
    CHECK(s.Wanted().empty());
    CHECK(s.GivenUp(held, due + CoopEventResult::kCountedMs, false, dead, std::nullopt, copies).empty());
    CHECK(s.Wanted() == held);  // our room did not take it: the result, as before

    // gone from the walk before it was counted: nothing is written into it
    CoopEventResult::Setter t(cave.Finder());
    t.Visit("DodongoCavern");
    CHECK(t.GivenUp(held, 1000, false, dead, std::nullopt, copies).empty());
    CHECK(t.GivenUp(held, due, false, dead, std::nullopt, copies).empty());
    CHECK(t.GivenUp(held, due + 16, false, dead, std::nullopt, {}).empty());
    const int before = cave.executes;
    cave.Frame(t, due + 16);
    CHECK(cave.executes == before);
}

TEST_CASE("fix-lizalfos-room-clear-guest-0152: a clear no other player's played flag came for replays after 30 s") {
    const auto none = [](CoopPuppet::Guest&, std::uint64_t, std::span<const std::string_view>,
                         const std::array<float, 3>&, float) { return std::vector<std::uint64_t>{}; };
    const std::string clear = "DodongoCavern_Gimmick_DefeatLizalfos01";
    const std::set<std::string> dead{clear};
    CoopEventResult::DeadCopies copies;
    copies.copies.insert(clear);
    CoopEventResult::Setter s(none);  // the owner killed them and left before its clear played
    s.Visit("DodongoCavern");
    CHECK(s.GivenUp({}, 1000, false, dead, std::nullopt, copies).empty());
    CHECK(s.GivenUp({}, 999 + CoopEventResult::kClearFallbackMs, false, dead, std::nullopt, copies).empty());
    CHECK(s.Wanted().empty());
    CHECK(s.GivenUp({}, 1000 + CoopEventResult::kClearFallbackMs, false, dead, std::nullopt, copies).empty());
    CHECK(s.Wanted() == std::vector<std::string>{clear});

    CoopEventResult::Setter solo(none);  // our own kills (solo, co-op idle): the game's own clear, never ours
    solo.Visit("DodongoCavern");
    CHECK(solo.GivenUp({}, 1000, false, dead).empty());
    CHECK(solo.GivenUp({}, 1000 + 4 * CoopEventResult::kClearFallbackMs, false, dead).empty());
    CHECK(solo.Wanted().empty());

    CHECK(CoopEventResult::OnlyKills(clear));
    CHECK(CoopEventResult::OnlyKills("ForestTemple_Room04_OpenDoor_AppearTBox"));
    CHECK_FALSE(CoopEventResult::OnlyKills("SpritTemple_Room22_OpenShutter"));  // it waits for more than its kill
    CHECK_FALSE(CoopEventResult::OnlyKills("FocusOnGimmick_FireTemple_FlareDancer02"));  // a counter, no kill line

    CoopEventResult::SetDeadCopies("DodongoCavern", copies);
    CHECK(CoopEventResult::DeadCopiesOf("DodongoCavern").copies == dead);
    CHECK(CoopEventResult::DeadCopiesOf("ForestTemple").copies.empty());
    CoopEventResult::SetDeadCopies("", {});
}

TEST_CASE("fix-lizalfos-room-clear-guest-0152: a lock room's doors have our EventBool 2 s before the finish") {
    const std::string clear = "SpritTemple_Room12_OpenShutter";
    REQUIRE(CoopEventResult::IsEnemyClear(clear));
    Cave cave;
    cave.asker.Build(cave.g);
    CoopEventResult::Setter s(cave.Finder());
    s.Visit("SpiritTemple");
    const std::vector<std::string> held{clear};
    const std::set<std::string> dead{clear};
    CHECK(s.GivenUp(held, 1000, false, dead).empty());
    CHECK(s.GivenUp(held, 1000 + CoopEventResult::kClearReplayMs, false, dead).empty());
    REQUIRE(s.Wanted() == held);
    std::uint64_t now = 7000;
    for (int f = 0; f < 60; ++f) cave.Frame(s, now += 16);  // about 1 s
    CHECK(cave.Value(0) == 1);
    CHECK(cave.Value(1) == 0);
    cave.g.Put<std::uint8_t>(cave.asker.ValueAt(0), 0);  // the asker's own AI writes it back: set again
    cave.Frame(s, now += 16);
    CHECK(cave.Value(0) == 1);
    CHECK(cave.Value(1) == 0);
    CHECK_FALSE(s.Applied().contains(clear));
    for (int f = 0; f < 90; ++f) cave.Frame(s, now += 16);
    CHECK(cave.Value(1) == 1);
    CHECK(s.Applied().contains(clear));
}

namespace {
// #611: the Forest Temple bow room's two Stalfos (D is the larger placement hash, the one that was held).
constexpr std::uint64_t kBowE = 0x551f0ba3582714eaULL;
constexpr std::uint64_t kBowD = 0xd8eddfbe6a1d8c7bULL;
struct BowRoom {
    std::set<std::uint64_t> alive{kBowE, kBowD}, mine, coming, landed;
    std::set<std::string> played;
    std::set<std::uint64_t> Keepers() const {
        return CoopEventResult::KillKeepers(
            "ForestTemple", [this](std::uint64_t h) { return alive.contains(h); },
            [this](const std::string& e) { return played.contains(e); },
            [this](std::uint64_t h) { return mine.contains(h); },
            [this](std::uint64_t h) {
                return landed.contains(h)   ? CoopEventResult::KillState::landed
                       : coming.contains(h) ? CoopEventResult::KillState::coming
                                            : CoopEventResult::KillState::standing;
            });
    }
};
}  // namespace

TEST_CASE("event result: #611: the bow room's door needs an eye shot, so no kill and no chest flag waits for it") {
    for (const auto& t : CoopEventResult::Triggers()) {
        if (t.event != "ForestTemple_Room17_ShutterOpen") continue;
        CHECK(t.kind != CoopEventResult::Trigger::kill);
        CHECK(t.kind != CoopEventResult::Trigger::flag);
    }
    // the chest's event played (its flags came): nothing of the Stalfos waits, whether or not the door is open
    BowRoom room;
    room.played = {"ForestTemple_Room17_BigTBoxAppear"};
    room.coming = {kBowD};
    CHECK_FALSE(room.Keepers().contains(kBowD));
    CHECK_FALSE(CoopEventResult::HoldFor("ForestTemple", {}, [](const std::string&) { return false; })
                    .Waits(coop::protocol::flag_hash("ForestTemple_After_Appearance_TreasureChest")));
}

TEST_CASE("event result: #611: another player kills both, one each: the last one standing waits, not the first killed") {
    BowRoom room;  // a game that owns neither
    // D dies first: E still stands, so D is not the last one and its kill lands
    room.coming = {kBowD};
    CHECK(room.Keepers() == std::set<std::uint64_t>{kBowE});
    // then E: the last one, its kill waits for the chest's event (D has landed or is gone)
    room.landed = {kBowD};
    room.coming = {kBowE};
    CHECK(room.Keepers() == std::set<std::uint64_t>{kBowE});
    room.alive.erase(kBowD);
    CHECK(room.Keepers() == std::set<std::uint64_t>{kBowE});
    // the event's flags came: it lands
    room.played = {"ForestTemple_Room17_BigTBoxAppear"};
    CHECK(room.Keepers().empty());
    // the other order, and both in one walk: exactly one waits
    BowRoom other;
    other.coming = {kBowE};
    CHECK(other.Keepers() == std::set<std::uint64_t>{kBowD});
    other.coming = {kBowE, kBowD};
    CHECK(other.Keepers() == std::set<std::uint64_t>{kBowD});
}

TEST_CASE("event result: #611: a late joiner finds one Stalfos dead for its owner and one standing") {
    BowRoom room;
    room.coming = {kBowD};  // the joiner's copy: the owner said it died before it came
    CHECK_FALSE(room.Keepers().contains(kBowD));
}

TEST_CASE("event result: #611: crossing kills still keep one in each game, and one game plays") {
    BowRoom a;  // owns E, killed it; D is the other's kill
    a.mine = {kBowE};
    a.alive = {kBowD};
    a.coming = {kBowD};
    CHECK(a.Keepers() == std::set<std::uint64_t>{kBowD});
    CHECK(CoopEventResult::CrossingKillLands("ForestTemple", kBowD, CoopEventResult::kCrossingUs, 1, std::uint8_t{2},
                                             [](std::uint64_t h) { return h == kBowE; }));
    CHECK_FALSE(CoopEventResult::CrossingKillLands("ForestTemple", kBowE, CoopEventResult::kCrossingUs, 2,
                                                   std::uint8_t{1}, [](std::uint64_t h) { return h == kBowD; }));
}

TEST_CASE("event result: #611: a kept kill's copy hurts nobody while it is kept") {
    CoopEventResult::HarmlessActors held;
    const auto by = [](std::uint64_t who) { return [who] { return who; }; };
    CHECK(held.Taken(4, 100, by(7)) == 4);
    held.Set({7, 9}, 100);
    CHECK(held.Taken(4, 200, by(7)) == 0);
    CHECK(held.Taken(4, 200, by(9)) == 0);
    CHECK(held.Taken(4, 200, by(8)) == 4);
    CHECK(held.Taken(4, 200, by(0)) == 4);
    CHECK(held.Taken(-4, 200, by(7)) == -4);  // a heal
    CHECK(held.Taken(4, 100 + CoopEventResult::kHarmlessUs, by(7)) == 4);  // not renewed: the session or scene ended
    held.Set({}, 300);
    CHECK(held.Taken(4, 300, by(7)) == 4);
}
