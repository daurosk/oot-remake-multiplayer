// SPDX-License-Identifier: GPL-3.0-or-later
// Row 11 G1 (lichii/hook/coop_native_guard.h): the remote native copies' component tables that Hookshot's patch 0053
// guard reads, so the game's contact and step-switch queries never take a copy for the player.
#include <doctest/doctest.h>

#include "coop_native_guard.h"
#include "hos_coop_native_guard.h"

#include <cstring>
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
