// SPDX-License-Identifier: GPL-3.0-or-later
// Row 11 G1 (lichii/hook/coop_native_guard.h): the remote native copies' component tables that Hookshot's patch 0053
// guard reads, so the game's contact and step-switch queries never take a copy for the player.
#include <doctest/doctest.h>

#include "coop_native_guard.h"
#include "hos_coop_native_guard.h"
#include "hos_coop_seat_links.h"
#include "hos_coop_seat_bodies.h"

#include <cstring>
#include <limits>
#include <map>
#include <string>
#include <vector>

TEST_CASE("native guard: one word per player 1-16, Hookshot's slot count") {
    CHECK(CoopNativeGuard::kSlots == static_cast<std::size_t>(HOS_COOP_NATIVE_GUARD_SLOTS));
    CoopNativeGuard::ClearAll();
    const std::uint64_t* words = CoopNativeGuard::Words();
    REQUIRE(words != nullptr);
    for (std::size_t i = 0; i < CoopNativeGuard::kSlots; ++i) CHECK(words[i] == 0);
}

TEST_CASE("native guard: a listed copy's table is a copy, nothing else is") {
    CoopNativeGuard::ClearAll();
    CHECK(CoopNativeGuard::Set(2, 0x1234560, 0x7777770));
    CHECK(CoopNativeGuard::Words()[1] == 0x1234560);
    CHECK(CoopNativeGuard::IsCopy(0x1234560));
    CHECK_FALSE(CoopNativeGuard::IsCopy(0x7777770));  // our Link
    CHECK_FALSE(CoopNativeGuard::IsCopy(0));           // 0 never is (no table)
    CHECK(CoopNativeGuard::Set(16, 0x2000000, 0));
    CHECK(CoopNativeGuard::Words()[15] == 0x2000000);
    CoopNativeGuard::Clear(2);
    CHECK_FALSE(CoopNativeGuard::IsCopy(0x1234560));
    CHECK(CoopNativeGuard::IsCopy(0x2000000));
    CoopNativeGuard::ClearAll();
    CHECK_FALSE(CoopNativeGuard::IsCopy(0x2000000));
}

TEST_CASE("native guard: never our Link, never a 0 table, never a number outside 1-16") {
    CoopNativeGuard::ClearAll();
    CHECK(CoopNativeGuard::Set(3, 0x1000000, 0));
    // The copy's slot read as our own Link's table (a lookup that found the copy): cleared, not listed.
    CHECK_FALSE(CoopNativeGuard::Set(3, 0x5000000, 0x5000000));
    CHECK(CoopNativeGuard::Words()[2] == 0);
    CHECK_FALSE(CoopNativeGuard::IsCopy(0x5000000));
    // A failed read (0): the old table goes too.
    CHECK(CoopNativeGuard::Set(3, 0x1000000, 0));
    CHECK_FALSE(CoopNativeGuard::Set(3, 0, 0));
    CHECK_FALSE(CoopNativeGuard::IsCopy(0x1000000));
    CHECK_FALSE(CoopNativeGuard::Set(0, 0x3000000, 0));
    CHECK_FALSE(CoopNativeGuard::Set(17, 0x3000000, 0));
    CHECK_FALSE(CoopNativeGuard::IsCopy(0x3000000));
    CoopNativeGuard::Clear(0);   // nothing (no slot 0)
    CoopNativeGuard::Clear(17);  // nothing
    for (std::size_t i = 0; i < CoopNativeGuard::kSlots; ++i) CHECK(CoopNativeGuard::Words()[i] == 0);
}

// Row 353: a copy never starts an event (coop_hookshot.cpp's HOS_COOP_WRAP_EVENT_REQUEST refuses a request whose
// starter link holds a listed copy's unit and id, coop_native_guard.h RequestStarter).
namespace {
struct FakeArg {
    std::map<std::uint64_t, std::uint64_t> words;  // 8-byte aligned guest words
    bool Read(std::uint64_t a, void* out, std::size_t n) const {
        const auto it = words.find(a & ~7ull);
        if (it == words.end()) return false;
        const std::uint64_t w = it->second >> (8 * (a & 7));
        std::memcpy(out, &w, n);
        return true;
    }
    // A link as main+0x2bc440 fills it: +8 the actor's unit, +0x10 its u32 id (an empty one: id 0xffffffff).
    void Link(std::uint64_t at, std::uint64_t unit, std::uint32_t id) {
        words[at + CoopNativeGuard::kLinkUnit] = unit;
        words[at + CoopNativeGuard::kLinkId] = id;
    }
};
}  // namespace

TEST_CASE("native guard: an event request a copy starts is the copy's, ours, an NPC's, an empty one are not") {
    CoopNativeGuard::ClearAll();
    const auto read = [](const FakeArg& f) {
        return [&f](std::uint64_t a, void* out, std::size_t n) { return f.Read(a, out, n); };
    };
    constexpr std::uint64_t kArg = 0x10000000;
    // The copy of player 2 is listed with its key; our Link (table 0x7777770) is never.
    REQUIRE(CoopNativeGuard::Set(2, 0x1234560, 0x7777770));
    CoopNativeGuard::SetStarter(2, 0x106d939dd0, 0x4512);
    CHECK(CoopNativeGuard::CopyStarter(0x106d939dd0, 0x4512) == 2);
    CHECK(CoopNativeGuard::CopyStarter(0x106d939dd0, 0x4513) == 0);  // same unit, another id: a new actor
    CHECK(CoopNativeGuard::CopyStarter(0, 0) == 0);

    FakeArg copy;  // the parked copy's own void-out (the performer's main+0x4aa890: arg + 0x1950)
    copy.Link(kArg + CoopNativeGuard::kArgStarter, 0x106d939dd0, 0x4512);
    copy.Link(kArg + CoopNativeGuard::kArgStarter2, 0, 0xffffffffu);
    CHECK(CoopNativeGuard::RequestStarter(read(copy), kArg) == 2);

    FakeArg second;  // the component asker (main+0xfe40f0) links both: the second one alone still counts
    second.Link(kArg + CoopNativeGuard::kArgStarter, 0, 0xffffffffu);
    second.Link(kArg + CoopNativeGuard::kArgStarter2, 0x106d939dd0, 0x4512);
    CHECK(CoopNativeGuard::RequestStarter(read(second), kArg) == 2);

    FakeArg ours;  // our Link's or an NPC's request: another actor
    ours.Link(kArg + CoopNativeGuard::kArgStarter, 0x104fd39870, 0x11);
    ours.Link(kArg + CoopNativeGuard::kArgStarter2, 0x104fd39870, 0x11);
    CHECK(CoopNativeGuard::RequestStarter(read(ours), kArg) == 0);

    FakeArg empty;  // a request by name with no starter (a scene's own), or an arg that cannot be read
    empty.Link(kArg + CoopNativeGuard::kArgStarter, 0, 0xffffffffu);
    CHECK(CoopNativeGuard::RequestStarter(read(empty), kArg) == 0);
    CHECK(CoopNativeGuard::RequestStarter(read(FakeArg{}), kArg) == 0);
    CHECK(CoopNativeGuard::RequestStarter(read(copy), 0) == 0);

    // The copy gone (Clear), its table no longer listed (a failed Set), or all off: its key goes with it.
    CoopNativeGuard::Clear(2);
    CHECK(CoopNativeGuard::RequestStarter(read(copy), kArg) == 0);
    REQUIRE(CoopNativeGuard::Set(2, 0x1234560, 0x7777770));
    CHECK(CoopNativeGuard::RequestStarter(read(copy), kArg) == 0);  // listed again, key not yet read
    CoopNativeGuard::SetStarter(2, 0x106d939dd0, 0x4512);
    CHECK(CoopNativeGuard::RequestStarter(read(copy), kArg) == 2);
    CHECK_FALSE(CoopNativeGuard::Set(2, 0, 0x7777770));
    CHECK(CoopNativeGuard::RequestStarter(read(copy), kArg) == 0);
    REQUIRE(CoopNativeGuard::Set(2, 0x1234560, 0x7777770));
    CoopNativeGuard::SetStarter(2, 0x106d939dd0, 0x4512);
    CoopNativeGuard::ClearAll();
    CHECK(CoopNativeGuard::RequestStarter(read(copy), kArg) == 0);
    // A player with no listed table (a local co-op player, our Link) never gets a key.
    CoopNativeGuard::SetStarter(5, 0x106d939dd0, 0x4512);
    CHECK(CoopNativeGuard::CopyStarter(0x106d939dd0, 0x4512) == 0);
    CoopNativeGuard::SetStarter(0, 0x1, 1);
    CoopNativeGuard::SetStarter(17, 0x1, 1);
    CHECK(CoopNativeGuard::CopyStarter(0x1, 1) == 0);
}

TEST_CASE("native guard: refused events are logged once per player and name, then every 600th") {
    CoopNativeGuard::TakeRefusedLines();
    for (int i = 0; i < 1200; ++i) CoopNativeGuard::NoteRefused(7, "DmF_SY_FallDown_guardtest");
    CoopNativeGuard::NoteRefused(8, "DmF_SY_FallDown_guardtest");
    CoopNativeGuard::NoteRefused(7, "");
    const std::vector<std::string> lines = CoopNativeGuard::TakeRefusedLines();
    REQUIRE(lines.size() == 5);
    CHECK(lines[0] == "P7's copy asked for the event DmF_SY_FallDown_guardtest: refused (a copy never starts an event "
                      "here), 1 time");
    CHECK(lines[1].find("600 times") != std::string::npos);
    CHECK(lines[2].find("1200 times") != std::string::npos);
    CHECK(lines[3].rfind("P8's copy", 0) == 0);
    CHECK(lines[4].find("(no name)") != std::string::npos);
    CHECK(CoopNativeGuard::TakeRefusedLines().empty());
}

TEST_CASE("native guard: a copy key equal to our Link's or another copy's is never listed, our events never refused") {
    CoopNativeGuard::ClearAll();
    const auto read = [](const FakeArg& f) {
        return [&f](std::uint64_t a, void* out, std::size_t n) { return f.Read(a, out, n); };
    };
    constexpr std::uint64_t kArg = 0x10000000;
    FakeArg ours;  // our Link's talk: its own key
    ours.Link(kArg + CoopNativeGuard::kArgStarter, 0x104fd39870, 0x11);
    // The copy's key read equal to ours (a shared unit and a kind id): not listed, our request goes through.
    REQUIRE(CoopNativeGuard::Set(2, 0x1234560, 0x7777770));
    CHECK(CoopNativeGuard::SetStarter(2, 0x104fd39870, 0x11, 0x104fd39870, 0x11) == CoopNativeGuard::Starter::ours);
    CHECK(CoopNativeGuard::CopyStarter(0x104fd39870, 0x11) == 0);
    CHECK(CoopNativeGuard::RequestStarter(read(ours), kArg) == 0);
    // A key of its own is listed.
    CHECK(CoopNativeGuard::SetStarter(2, 0x106d939dd0, 0x4512, 0x104fd39870, 0x11) ==
          CoopNativeGuard::Starter::listed);
    CHECK(CoopNativeGuard::CopyStarter(0x106d939dd0, 0x4512) == 2);
    CHECK(CoopNativeGuard::RequestStarter(read(ours), kArg) == 0);
    // A second copy with the same key: neither is listed (which actor asks cannot be told).
    REQUIRE(CoopNativeGuard::Set(3, 0x2234560, 0x7777770));
    CHECK(CoopNativeGuard::SetStarter(3, 0x106d939dd0, 0x4512, 0x104fd39870, 0x11) ==
          CoopNativeGuard::Starter::shared);
    CHECK(CoopNativeGuard::CopyStarter(0x106d939dd0, 0x4512) == 0);
    // Not listed tables give none.
    CHECK(CoopNativeGuard::SetStarter(9, 0x306d939dd0, 0x1, 0x104fd39870, 0x11) == CoopNativeGuard::Starter::none);
    CoopNativeGuard::ClearAll();
}

// design-native-veto (patch 0069, Hookshot wrap HOS_COOP_WRAP_EVENT_VETO): every Player's slot on the event manager's
// veto signal answers "is this Player busy", and one "busy" refuses an NPC talk, sign or chest. A remote copy's vote
// is dropped (x0 = the Player component; [comp+0x18] its actor, [actor+0x270] its table); every other Player keeps it.
namespace {
struct VetoMemory {
    std::map<std::uint64_t, std::uint64_t> words;
    bool operator()(std::uint64_t a, void* out, std::size_t n) const {
        const auto it = words.find(a);
        if (it == words.end() || n != sizeof(std::uint64_t)) return false;
        std::memcpy(out, &it->second, n);
        return true;
    }
    // A Player component `comp` of actor `actor` whose component table is `table`.
    void Player(std::uint64_t comp, std::uint64_t actor, std::uint64_t table) {
        words[comp + CoopNativeGuard::kCompActor] = actor;
        words[actor + CoopNativeGuard::kActorTable] = table;
    }
};
}  // namespace

TEST_CASE("native guard: the veto vote of a listed copy's Player is dropped, every other Player keeps its own") {
    CHECK(CoopNativeGuard::kCompActor == 0x18);
    CHECK(CoopNativeGuard::kActorTable == 0x270);
    constexpr std::uint64_t kOurTable = 0x104fa13000, kCopyTable = 0x1056309400, kLocalTable = 0x1057000000;
    VetoMemory m;
    m.Player(0x10503fbbd8, 0x104fa12d20, kOurTable);   // our Link (probe v6's 'OUR LINK')
    m.Player(0x10566b46e0, 0x1056309148, kCopyTable);  // P1's CoopNative_Child_Pvp copy (probe v6)
    m.Player(0x1057100000, 0x1057200000, kLocalTable); // a local co-op player's Player (never listed)
    m.Player(0x1058000000, 0x1058100000, 0);           // an actor with no table yet

    CoopNativeGuard::ClearAll();
    // Nothing listed (solo, Host/Join idle, the native player off): every vote is the game's.
    CHECK(CoopNativeGuard::DropVetoVote(m, 0x10566b46e0, kOurTable) == 0);
    CHECK(CoopNativeGuard::DropVetoVote(m, 0x10503fbbd8, kOurTable) == 0);

    REQUIRE(CoopNativeGuard::Set(1, kCopyTable, kOurTable));
    CHECK(CoopNativeGuard::DropVetoVote(m, 0x10566b46e0, kOurTable) == 1);  // the copy: dropped, as P1's
    CHECK(CoopNativeGuard::DropVetoVote(m, 0x10503fbbd8, kOurTable) == 0);  // our Link: kept
    CHECK(CoopNativeGuard::DropVetoVote(m, 0x1057100000, kOurTable) == 0);  // a local co-op player: kept
    CHECK(CoopNativeGuard::DropVetoVote(m, 0x1058000000, kOurTable) == 0);  // a 0 table: kept
    CHECK(CoopNativeGuard::DropVetoVote(m, 0, kOurTable) == 0);             // no component
    CHECK(CoopNativeGuard::DropVetoVote(m, 0x1059000000, kOurTable) == 0);  // a failed read
    // Our Link's table answered as ours even when listed (a reuse slip): our Link's vote is never silenced, and our
    // Link's table not known (0) still drops the copy's.
    REQUIRE(CoopNativeGuard::Set(2, kOurTable, 0));
    CHECK(CoopNativeGuard::DropVetoVote(m, 0x10503fbbd8, kOurTable) == 0);
    CHECK(CoopNativeGuard::DropVetoVote(m, 0x10566b46e0, 0) == 1);
    // Gone (the Director's Clear): its vote is the game's again.
    CoopNativeGuard::Clear(1);
    CHECK(CoopNativeGuard::DropVetoVote(m, 0x10566b46e0, kOurTable) == 0);
    CoopNativeGuard::ClearAll();
    CHECK(CoopNativeGuard::DropVetoVote(m, 0x10503fbbd8, 0) == 0);
}

TEST_CASE("native guard: a dropped veto vote is logged at a player's first, then every 600th, again after ClearAll") {
    CoopNativeGuard::ClearAll();
    CoopNativeGuard::TakeRefusedLines();
    for (int i = 0; i < 1200; ++i) CoopNativeGuard::NoteVetoDropped(3);
    CoopNativeGuard::NoteVetoDropped(0);   // outside 1-16: nothing
    CoopNativeGuard::NoteVetoDropped(17);
    auto lines = CoopNativeGuard::TakeRefusedLines();
    REQUIRE(lines.size() == 3);  // the 1st, 600th and 1200th
    CHECK(lines[0] == "native player: P3's copy's Player vote on an event dropped (it would have held our NPC/chest "
                      "event; 1 time)");
    CHECK(lines[1].find("600 times") != std::string::npos);
    CHECK(lines[2].find("1200 times") != std::string::npos);
    CoopNativeGuard::ClearAll();
    CoopNativeGuard::NoteVetoDropped(3);
    lines = CoopNativeGuard::TakeRefusedLines();
    REQUIRE(lines.size() == 1);
    CHECK(lines[0].find("1 time)") != std::string::npos);
}

TEST_CASE("native guard: row 509 seat Links (patch 0078): listed apart from the copies, never our Link, cleared with the slot") {
    static_assert(CoopNativeGuard::kSeatSlots == HOS_COOP_SEAT_SLOTS);
    static_assert(CoopNativeGuard::kSeatFirst == 17);  // = CoopLocalGame::LocalNumber(1) (coop_hookshot.cpp asserts it)
    constexpr std::uint64_t kOurTable = 0x10503fbbd8;
    constexpr std::uint64_t kSeatTable = 0x10577aa000;
    CoopNativeGuard::ClearAll();
    CoopNativeGuard::ClearSeats();
    CHECK(CoopNativeGuard::IsSeatNumber(17));
    CHECK(CoopNativeGuard::IsSeatNumber(20));
    CHECK_FALSE(CoopNativeGuard::IsSeatNumber(16));
    CHECK_FALSE(CoopNativeGuard::IsSeatNumber(21));
    // A seat's Link: a seat, not a copy (its switches and events stay real).
    REQUIRE(CoopNativeGuard::SetSeat(18, kSeatTable, kOurTable));
    CHECK(CoopNativeGuard::IsSeat(kSeatTable));
    CHECK_FALSE(CoopNativeGuard::IsCopy(kSeatTable));
    CHECK(CoopNativeGuard::SeatWords()[1] == kSeatTable);
    CHECK(CoopNativeGuard::SeatTable(1) == kSeatTable);
    CHECK(CoopNativeGuard::SeatTable(9) == 0);
    for (std::size_t i = 0; i < CoopNativeGuard::kSlots; ++i) CHECK(CoopNativeGuard::Words()[i] == 0);
    // Our Link, an unknown table, 0: never.
    CHECK_FALSE(CoopNativeGuard::IsSeat(kOurTable));
    CHECK_FALSE(CoopNativeGuard::IsSeat(0x10599990000));
    CHECK_FALSE(CoopNativeGuard::IsSeat(0));
    CHECK_FALSE(CoopNativeGuard::SetSeat(19, kOurTable, kOurTable));
    CHECK_FALSE(CoopNativeGuard::SetSeat(19, 0, kOurTable));
    CHECK_FALSE(CoopNativeGuard::SetSeat(5, kSeatTable, kOurTable));  // a player's number is no seat's
    CHECK_FALSE(CoopNativeGuard::IsCopy(kSeatTable));
    // Our Link's table now equal to the seat's (reused): listing it again lists nothing.
    CHECK_FALSE(CoopNativeGuard::SetSeat(18, kSeatTable, kSeatTable));
    CHECK_FALSE(CoopNativeGuard::IsSeat(kSeatTable));
    // ClearAll (the native switch off) keeps the seats; Clear(number) and ClearSeats end them.
    REQUIRE(CoopNativeGuard::SetSeat(18, kSeatTable, kOurTable));
    CoopNativeGuard::ClearAll();
    CHECK(CoopNativeGuard::IsSeat(kSeatTable));
    CoopNativeGuard::Clear(18);
    CHECK_FALSE(CoopNativeGuard::IsSeat(kSeatTable));
    REQUIRE(CoopNativeGuard::SetSeat(17, kSeatTable, kOurTable));
    CoopNativeGuard::ClearSeats();
    CHECK_FALSE(CoopNativeGuard::IsSeat(kSeatTable));
}

namespace {
// Byte-addressed fake guest memory for row 521 (a missing byte = a failed read; writes counted).
struct RoomMemory {
    std::map<std::uint64_t, std::uint8_t> bytes;
    int writes = 0;
    void Put(std::uint64_t a, const void* in, std::size_t size) {
        const auto* p = static_cast<const std::uint8_t*>(in);
        for (std::size_t i = 0; i < size; ++i) bytes[a + i] = p[i];
    }
    void Word(std::uint64_t a, std::uint64_t v) { Put(a, &v, sizeof v); }
    void Byte(std::uint64_t a, std::uint8_t v) { Put(a, &v, 1); }
    // A Player: its table's room tracker, the tracker's actor, the actor's table, the IsSetDungeonRoomID byte.
    void Player(std::uint64_t actor, std::uint64_t table, std::uint64_t tracker, std::uint8_t sets) {
        Word(actor + CoopNativeGuard::kActorTable, table);
        Word(table + CoopNativeGuard::kTableRoomTracker, tracker);
        if (tracker != 0) {
            Word(tracker + CoopNativeGuard::kTrackerActor, actor);
            Byte(tracker + CoopNativeGuard::kTrackerSetsRoom, sets);
        }
    }
    std::uint8_t Sets(std::uint64_t tracker) { return bytes.at(tracker + CoopNativeGuard::kTrackerSetsRoom); }
    auto Reader() {
        return [this](std::uint64_t a, void* out, std::size_t size) {
            auto* p = static_cast<std::uint8_t*>(out);
            for (std::size_t i = 0; i < size; ++i) {
                const auto it = bytes.find(a + i);
                if (it == bytes.end()) return false;
                p[i] = it->second;
            }
            return true;
        };
    }
    auto Writer() {
        return [this](std::uint64_t a, const void* in, std::size_t size) {
            ++writes;
            Put(a, in, size);
            return true;
        };
    }
};
}  // namespace

TEST_CASE("native guard: row 521, only our Link sets the game's dungeon room (VolumeStatsUser IsSetDungeonRoomID)") {
    CHECK(CoopNativeGuard::kTableRoomTracker == 0x440);  // main+0x2c1dd6c
    CHECK(CoopNativeGuard::kTrackerActor == 0x18);       // main+0x2ec6190
    CHECK(CoopNativeGuard::kTrackerSetsRoom == 0x22);    // main+0x2ec60d0
    constexpr std::uint64_t kOurActor = 0x104fa12d20, kOurTable = 0x104fa13000, kOurTracker = 0x104fa14000;
    constexpr std::uint64_t kCopyActor = 0x1056309148, kCopyTable = 0x1056309400, kCopyTracker = 0x1056310000;
    RoomMemory m;
    m.Player(kOurActor, kOurTable, kOurTracker, 1);
    m.Player(kCopyActor, kCopyTable, kCopyTracker, 1);
    const auto read = m.Reader();
    const auto write = m.Writer();

    // Another player's copy: its room write is cleared once; the next pass finds it 0 and writes nothing.
    CHECK(CoopNativeGuard::ClearSetsRoom(read, write, kCopyTable, kOurTable));
    CHECK(m.Sets(kCopyTracker) == 0);
    CHECK(m.writes == 1);
    CHECK_FALSE(CoopNativeGuard::ClearSetsRoom(read, write, kCopyTable, kOurTable));
    CHECK(m.writes == 1);
    // A re-init brings it back to 1: the next pass clears it again.
    m.Byte(kCopyTracker + CoopNativeGuard::kTrackerSetsRoom, 1);
    CHECK(CoopNativeGuard::ClearSetsRoom(read, write, kCopyTable, kOurTable));
    CHECK(m.Sets(kCopyTracker) == 0);
    m.writes = 0;

    // Our Link: never touched.
    CHECK_FALSE(CoopNativeGuard::ClearSetsRoom(read, write, kOurTable, kOurTable));
    CHECK(m.Sets(kOurTracker) == 1);
    // A table of 0: nothing.
    CHECK_FALSE(CoopNativeGuard::ClearSetsRoom(read, write, 0, kOurTable));
    // A tracker of 0: nothing.
    m.Player(0x1060000000, 0x1060000400, 0, 0);
    CHECK_FALSE(CoopNativeGuard::ClearSetsRoom(read, write, 0x1060000400, kOurTable));
    // A tracker whose actor's table is another one (not the layout read): nothing.
    m.Player(0x1061000000, 0x1061000400, 0x1061001000, 1);
    m.Word(0x1061000000 + CoopNativeGuard::kActorTable, 0x1062000000);
    CHECK_FALSE(CoopNativeGuard::ClearSetsRoom(read, write, 0x1061000400, kOurTable));
    CHECK(m.Sets(0x1061001000) == 1);
    // A flag byte of 7 (not a bool: not the layout read): nothing.
    m.Player(0x1063000000, 0x1063000400, 0x1063001000, 7);
    CHECK_FALSE(CoopNativeGuard::ClearSetsRoom(read, write, 0x1063000400, kOurTable));
    CHECK(m.Sets(0x1063001000) == 7);
    // A failed read (table not mapped): nothing.
    CHECK_FALSE(CoopNativeGuard::ClearSetsRoom(read, write, 0x1064000400, kOurTable));
    CHECK(m.writes == 0);
}

TEST_CASE("native guard: row 521 seat case (patch-v4 0030): a seat Link's entity and sensor bodies, as the game's lists hold them") {
    CHECK(CoopNativeGuard::kTablePhysics == 0x50);  // coop_form_anchor.h addr (main+0x295f0d0's walk)
    CHECK(CoopNativeGuard::kPhysicsBodies == 0x20);
    CHECK(CoopNativeGuard::kEntityCount == 0x18);
    CHECK(CoopNativeGuard::kEntityList == 0x20);
    CHECK(CoopNativeGuard::kSensorCount == 0x38);
    CHECK(CoopNativeGuard::kSensorList == 0x40);
    constexpr std::uint64_t kTable = 0x1057000000, kPhysics = 0x1057001000, kLists = 0x1057002000;
    RoomMemory m;
    const auto s32 = [&m](std::uint64_t a, std::int32_t v) { m.Put(a, &v, sizeof v); };
    m.Word(kTable + CoopNativeGuard::kTablePhysics, kPhysics);
    m.Word(kPhysics + CoopNativeGuard::kPhysicsBodies, kLists);
    // A group: n bodies at items + 0x18 * j + 8 (entry [+8] = group, group +0x10 n, +0x18 items).
    const auto group = [&](std::uint64_t entry, std::uint64_t g, std::uint64_t items, std::vector<std::uint64_t> bodies) {
        m.Word(entry + 8, g);
        s32(g + 0x10, static_cast<std::int32_t>(bodies.size()));
        m.Word(g + 0x18, items);
        for (std::size_t j = 0; j < bodies.size(); ++j) m.Word(items + 0x18 * j + 8, bodies[j]);
    };
    // Entities: 2 entries (the 2nd has a null body and one under 1 MB, both skipped); sensors: 1 entry.
    s32(kLists + CoopNativeGuard::kEntityCount, 2);
    m.Word(kLists + CoopNativeGuard::kEntityList, 0x1057003000);
    m.Word(0x1057003000, 0x1057004000);
    m.Word(0x1057003008, 0x1057005000);
    group(0x1057004000, 0x1057004100, 0x1057004200, {0x1058000000, 0x1058000400});
    group(0x1057005000, 0x1057005100, 0x1057005200, {0, 0x1058000800, 0x8000});
    s32(kLists + CoopNativeGuard::kSensorCount, 1);
    m.Word(kLists + CoopNativeGuard::kSensorList, 0x1057006000);
    m.Word(0x1057006000, 0x1057007000);
    group(0x1057007000, 0x1057007100, 0x1057007200, {0x1059000000});
    const auto read = m.Reader();
    CHECK(CoopNativeGuard::SeatBodies(read, kTable) ==
          std::vector<std::uint64_t>{0x1058000000, 0x1058000400, 0x1058000800, 0x1059000000});

    // A sensor count past the bound: the sensors are skipped, the entities kept.
    s32(kLists + CoopNativeGuard::kSensorCount, CoopNativeGuard::kMaxBodyList + 1);
    CHECK(CoopNativeGuard::SeatBodies(read, kTable).size() == 3);
    // A group count of 0 or past the bound: that group skipped.
    s32(0x1057004100 + 0x10, CoopNativeGuard::kMaxBodyList + 1);
    CHECK(CoopNativeGuard::SeatBodies(read, kTable) == std::vector<std::uint64_t>{0x1058000800});
    s32(0x1057004100 + 0x10, 0);
    CHECK(CoopNativeGuard::SeatBodies(read, kTable) == std::vector<std::uint64_t>{0x1058000800});
    // Table 0, an unreadable table, physics 0: nothing.
    CHECK(CoopNativeGuard::SeatBodies(read, 0).empty());
    CHECK(CoopNativeGuard::SeatBodies(read, 0x1070000000).empty());
    m.Word(kTable + CoopNativeGuard::kTablePhysics, 0);
    CHECK(CoopNativeGuard::SeatBodies(read, kTable).empty());
}

TEST_CASE("native guard: row 521 seat case (patch-v4 0030): seat body words per seat, cleared with the seat") {
    static_assert(CoopNativeGuard::kSeatBodySlots == HOS_COOP_SEAT_BODY_SLOTS);
    constexpr std::uint64_t kOurTable = 0x104fa13000, kSeatTable = 0x10577aa000;
    const std::vector<std::uint64_t> bodies{0x1058000000, 0x1058000400, 0x1059000000};
    CoopNativeGuard::ClearSeats();
    const std::uint64_t* w = CoopNativeGuard::SeatBodyWords();
    REQUIRE(CoopNativeGuard::SetSeat(18, kSeatTable, kOurTable));
    CHECK(CoopNativeGuard::SetSeatBodies(18, bodies) == 3);
    // Seat 2 (number 18) at words 32..63.
    CHECK(w[CoopNativeGuard::kSeatBodySlots + 0] == 0x1058000000);
    CHECK(w[CoopNativeGuard::kSeatBodySlots + 2] == 0x1059000000);
    CHECK(w[CoopNativeGuard::kSeatBodySlots + 3] == 0);
    CHECK(w[0] == 0);
    CHECK(CoopNativeGuard::IsSeatBody(0x1058000400));
    CHECK_FALSE(CoopNativeGuard::IsSeatBody(0x1058000800));
    CHECK_FALSE(CoopNativeGuard::IsSeatBody(0));
    // A re-made Link: the next pass's list replaces the old one (the old words 0).
    CHECK(CoopNativeGuard::SetSeatBodies(18, {0x1060000000}) == 1);
    CHECK(CoopNativeGuard::IsSeatBody(0x1060000000));
    CHECK_FALSE(CoopNativeGuard::IsSeatBody(0x1058000000));
    CHECK(w[CoopNativeGuard::kSeatBodySlots + 1] == 0);
    // More than kSeatBodySlots: the first ones listed.
    std::vector<std::uint64_t> many;
    for (std::uint64_t i = 0; i < 40; ++i) many.push_back(0x1061000000 + 0x100 * i);
    CHECK(CoopNativeGuard::SetSeatBodies(17, many) == CoopNativeGuard::kSeatBodySlots);
    CHECK(CoopNativeGuard::IsSeatBody(0x1061000000 + 0x100 * 31));
    CHECK_FALSE(CoopNativeGuard::IsSeatBody(0x1061000000 + 0x100 * 32));
    // Not a seat's number: nothing listed.
    CHECK(CoopNativeGuard::SetSeatBodies(5, {0x1062000000}) == 0);
    CHECK_FALSE(CoopNativeGuard::IsSeatBody(0x1062000000));
    // Clear(number): that seat's bodies end, the other seat's stay.
    CoopNativeGuard::Clear(18);
    CHECK_FALSE(CoopNativeGuard::IsSeatBody(0x1060000000));
    CHECK(CoopNativeGuard::IsSeatBody(0x1061000000));
    // A SetSeat that lists nothing (our Link's table) ends that seat's bodies too.
    CHECK_FALSE(CoopNativeGuard::SetSeat(17, kOurTable, kOurTable));
    CHECK_FALSE(CoopNativeGuard::IsSeatBody(0x1061000000));
    // ClearAll (the native switch off) keeps them; ClearSeats ends them.
    REQUIRE(CoopNativeGuard::SetSeat(19, kSeatTable, kOurTable));
    CoopNativeGuard::SetSeatBodies(19, bodies);
    CoopNativeGuard::ClearAll();
    CHECK(CoopNativeGuard::IsSeatBody(0x1059000000));
    CoopNativeGuard::ClearSeats();
    CHECK_FALSE(CoopNativeGuard::IsSeatBody(0x1059000000));
    for (std::size_t i = 0; i < CoopNativeGuard::kSeatSlots * CoopNativeGuard::kSeatBodySlots; ++i) CHECK(w[i] == 0);
}

TEST_CASE("ride-command: CopySeatedSkipsVerb: 33/34/35 only while seated, 32/40/156 unchanged") {
    CoopNativeGuard::ClearAll();
    CHECK(CoopNativeGuard::kSeatedFallVerbs.size() == 3);
    for (const std::int32_t v : {33, 34, 35, 32, 40, 156, 141}) CHECK_FALSE(CoopNativeGuard::CopySeatedSkipsVerb(2, v));
    CoopNativeGuard::SetSeated(2, true);
    CHECK(CoopNativeGuard::Seated(2));
    CHECK_FALSE(CoopNativeGuard::Seated(3));
    for (const std::int32_t v : {33, 34, 35}) CHECK(CoopNativeGuard::CopySeatedSkipsVerb(2, v));
    for (const std::int32_t v : {32, 40, 156, 141, 24, 0}) CHECK_FALSE(CoopNativeGuard::CopySeatedSkipsVerb(2, v));
    CHECK_FALSE(CoopNativeGuard::CopySeatedSkipsVerb(3, 33));  // another player's copy: its own fall runs
    // Its judged verbs keep their own rule.
    CHECK(CoopNativeGuard::CopySkipsVerb(156));
    CHECK_FALSE(CoopNativeGuard::CopySkipsVerb(33));
    // Outside 1-16: nothing.
    CoopNativeGuard::SetSeated(0, true);
    CoopNativeGuard::SetSeated(17, true);
    CHECK_FALSE(CoopNativeGuard::Seated(0));
    CHECK_FALSE(CoopNativeGuard::Seated(17));
    // The lines: first, then every 600th, per verb.
    CoopNativeGuard::TakeRefusedLines();
    for (int i = 0; i < 600; ++i) CoopNativeGuard::NoteCopySeatedVerbSkipped(2, 33);
    CoopNativeGuard::NoteCopySeatedVerbSkipped(2, 35);
    CoopNativeGuard::NoteCopySeatedVerbSkipped(2, 40);  // not a fall verb: nothing
    CoopNativeGuard::NoteCopySeatedVerbSkipped(0, 33);
    std::vector<std::string> lines = CoopNativeGuard::TakeRefusedLines();
    REQUIRE(lines.size() == 3);
    CHECK(lines[0] == "P2's copy's own Fall not taken: it is seated on their horse copy (1 time; parked ?)");
    CHECK(lines[1] == "P2's copy's own Fall not taken: it is seated on their horse copy (600 times; parked ?)");
    CHECK(lines[2] == "P2's copy's own Slide not taken: it is seated on their horse copy (1 time; parked ?)");
    // Cleared at the get-off and by ClearAll.
    CoopNativeGuard::SetSeated(2, false);
    CHECK_FALSE(CoopNativeGuard::CopySeatedSkipsVerb(2, 33));
    CoopNativeGuard::SetSeated(2, true);
    CoopNativeGuard::ClearAll();
    CHECK_FALSE(CoopNativeGuard::Seated(2));
}

TEST_CASE("rows 548/828: a listed copy's PreAbyss and PreDie (its own end judges) are answered as taken, nothing else") {
    CHECK(CoopNativeGuard::kPreAbyssVerb == 156);  // coop_dbno_body.h:199 verb::kPreAbyss
    CHECK(CoopNativeGuard::kPreDieVerb == 141);    // coop_dbno_body.h:198 verb::kPreDie (the game's InterruptDie)
    CHECK(CoopNativeGuard::kCopyJudgedVerbs.size() == 2);
    CHECK(CoopNativeGuard::CopySkipsVerb(156));
    CHECK(CoopNativeGuard::CopySkipsVerb(141));
    // Fall, Land, Swim, PreEvent, WaterDive, the hits, Wait: run as before.
    for (const std::int32_t v : {33, 32, 84, 159, 18, 134, 135, 136, 148, 114, 46, 40, 0}) {
        CHECK_FALSE(CoopNativeGuard::CopySkipsVerb(v));
    }
    CoopNativeGuard::ClearAll();
    // No listed table: no BSA.
    CHECK_FALSE(CoopNativeGuard::SetBsa(2, 0xb5a000, 0xb5a111));
    CHECK(CoopNativeGuard::CopyOfBsa(0xb5a000) == 0);
    REQUIRE(CoopNativeGuard::Set(2, 0x1234560, 0x7777770));
    CHECK_FALSE(CoopNativeGuard::SetBsa(2, 0xb5a111, 0xb5a111));  // our Link's BSA: never
    CHECK_FALSE(CoopNativeGuard::SetBsa(2, 0, 0xb5a111));
    CHECK_FALSE(CoopNativeGuard::SetBsa(0, 0xb5a000, 0xb5a111));
    CHECK_FALSE(CoopNativeGuard::SetBsa(17, 0xb5a000, 0xb5a111));
    CHECK(CoopNativeGuard::SetBsa(2, 0xb5a000, 0xb5a111));
    CHECK(CoopNativeGuard::CopyOfBsa(0xb5a000) == 2);
    CHECK(CoopNativeGuard::CopyOfBsa(0xb5a111) == 0);
    CHECK(CoopNativeGuard::CopyOfBsa(0) == 0);
    // Cleared with the table.
    CoopNativeGuard::Clear(2);
    CHECK(CoopNativeGuard::CopyOfBsa(0xb5a000) == 0);
    REQUIRE(CoopNativeGuard::Set(2, 0x1234560, 0x7777770));
    CHECK(CoopNativeGuard::CopyOfBsa(0xb5a000) == 0);  // a re-listed table needs its BSA again
    REQUIRE(CoopNativeGuard::SetBsa(2, 0xb5a000, 0xb5a111));
    CHECK_FALSE(CoopNativeGuard::Set(2, 0, 0x7777770));
    CHECK(CoopNativeGuard::CopyOfBsa(0xb5a000) == 0);
    REQUIRE(CoopNativeGuard::Set(2, 0x1234560, 0x7777770));
    REQUIRE(CoopNativeGuard::SetBsa(2, 0xb5a000, 0xb5a111));
    CoopNativeGuard::ClearAll();
    CHECK(CoopNativeGuard::CopyOfBsa(0xb5a000) == 0);
    // The skip's lines: first, then every 600th (with the refusals).
    CoopNativeGuard::TakeRefusedLines();
    for (int i = 0; i < 600; ++i) CoopNativeGuard::NoteCopyVerbSkipped(3, 156);
    CoopNativeGuard::NoteCopyVerbSkipped(0, 156);
    CoopNativeGuard::NoteCopyVerbSkipped(17, 141);
    CoopNativeGuard::NoteCopyVerbSkipped(3, 33);  // not a judged verb: nothing
    std::vector<std::string> lines = CoopNativeGuard::TakeRefusedLines();
    REQUIRE(lines.size() == 2);
    CHECK(lines[0] == "P3's copy's own PreAbyss (the game's void-out reaction) not taken: its player's game judges its "
                      "fall (1 time; parked ?)");
    CHECK(lines[1].find("(600 times; parked ?)") != std::string::npos);
    // Row 828: PreDie counted on its own (its first line though P3's PreAbyss already has 600).
    CoopNativeGuard::NoteCopyVerbSkipped(3, 141);
    CoopNativeGuard::NoteCopyVerbSkipped(3, 141);
    lines = CoopNativeGuard::TakeRefusedLines();
    REQUIRE(lines.size() == 1);
    CHECK(lines[0] == "P3's copy's own PreDie (the game's death reaction, it would ask Delayed_GameOver) not taken: its "
                      "player's game judges its death (1 time; parked ?)");
    // ClearAll starts both counts again.
    CoopNativeGuard::ClearAll();
    CoopNativeGuard::NoteCopyVerbSkipped(3, 156);
    CoopNativeGuard::NoteCopyVerbSkipped(3, 141);
    lines = CoopNativeGuard::TakeRefusedLines();
    REQUIRE(lines.size() == 2);
    CHECK(lines[0].find("PreAbyss") != std::string::npos);
    CHECK(lines[0].find("(1 time; parked ?)") != std::string::npos);
    CHECK(lines[1].find("PreDie") != std::string::npos);
}

TEST_CASE("fix-parked-copy-preabyss-0144: the own-verb lines say whether the copy is parked and its height") {
    CoopNativeGuard::ClearAll();
    CoopNativeGuard::TakeRefusedLines();
    CHECK(CoopNativeGuard::PlaceWords(3) == "parked ?");
    CHECK(CoopNativeGuard::PlaceWords(0) == "parked ?");
    CHECK(CoopNativeGuard::PlaceWords(17) == "parked ?");
    CoopNativeGuard::SetPlace(17, true, 1.0f, 2.0f);  // outside 1-16: nothing
    CoopNativeGuard::SetPlace(3, false, 152.091f, 152.284f);
    CHECK(CoopNativeGuard::PlaceWords(3) == "parked no, y 152.09 (their place y 152.28)");
    CoopNativeGuard::NoteCopyVerbSkipped(3, 156);
    CoopNativeGuard::SetPlace(3, true, 652.28f, 152.28f);
    CoopNativeGuard::NoteCopyVerbSkipped(3, 141);
    CoopNativeGuard::SetPlace(3, true, std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::quiet_NaN());
    CoopNativeGuard::SetSeated(3, true);
    CoopNativeGuard::NoteCopySeatedVerbSkipped(3, 33);
    std::vector<std::string> lines = CoopNativeGuard::TakeRefusedLines();
    REQUIRE(lines.size() == 3);
    CHECK(lines[0] == "P3's copy's own PreAbyss (the game's void-out reaction) not taken: its player's game judges its "
                      "fall (1 time; parked no, y 152.09 (their place y 152.28))");
    CHECK(lines[1].find("(1 time; parked yes, y 652.28 (their place y 152.28))") != std::string::npos);
    CHECK(lines[2] == "P3's copy's own Fall not taken: it is seated on their horse copy (1 time; parked yes, y ? "
                      "(their place y ?))");
    // Cleared with the copy's table (Clear, a Set that lists nothing, ClearAll).
    CoopNativeGuard::Clear(3);
    CHECK(CoopNativeGuard::PlaceWords(3) == "parked ?");
    CoopNativeGuard::SetPlace(3, false, 1.0f, 1.0f);
    CHECK_FALSE(CoopNativeGuard::Set(3, 0, 0x7777770));
    CHECK(CoopNativeGuard::PlaceWords(3) == "parked ?");
    CoopNativeGuard::SetPlace(3, false, 1.0f, 1.0f);
    CoopNativeGuard::ClearAll();
    CHECK(CoopNativeGuard::PlaceWords(3) == "parked ?");
}

TEST_CASE("native guard: design-fix-coop-sfx-dropout: the refused event asks per window, the most asked named") {
    CoopNativeGuard::TakeRefusedWindow();  // (earlier tests' refusals)
    for (int i = 0; i < 5; ++i) CoopNativeGuard::NoteRefused(2, "DmF_SY_FallDown_windowtest");
    CoopNativeGuard::NoteRefused(3, "Talk_windowtest");
    CoopNativeGuard::NoteRefused(3, "Talk_windowtest");
    auto w = CoopNativeGuard::TakeRefusedWindow();
    CHECK(w.first == 7);
    CHECK(w.second == "DmF_SY_FallDown_windowtest");
    w = CoopNativeGuard::TakeRefusedWindow();
    CHECK(w.first == 0);
    CHECK(w.second.empty());
    CoopNativeGuard::NoteRefused(4, "");
    w = CoopNativeGuard::TakeRefusedWindow();
    CHECK(w.first == 1);
    CHECK(w.second == "(no name)");
    CoopNativeGuard::TakeRefusedLines();
}
