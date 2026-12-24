// SPDX-License-Identifier: GPL-3.0-or-later
// fix-phantom-no-attack-r5-0152 (LOG BUILD): the attack gate's readings (coop_boss_attack_gate.h).
#include <doctest/doctest.h>

#include <cstring>
#include <map>
#include <string>
#include <vector>

#include "coop_boss_attack_gate.h"

namespace G = CoopBossAttackGate;
namespace A = CoopBossAttackGate::addr;

namespace {

// A guest memory of single bytes; a byte never written is not read.
struct Memory {
    std::map<std::uint64_t, std::uint8_t> bytes;
    template <typename T>
    void Put(std::uint64_t at, T v) {
        std::uint8_t b[sizeof v];
        std::memcpy(b, &v, sizeof v);
        for (std::size_t i = 0; i < sizeof v; ++i) bytes[at + i] = b[i];
    }
    G::Reader Reader() const {
        return [this](std::uint64_t at, void* out, std::size_t size) {
            for (std::size_t i = 0; i < size; ++i) {
                const auto it = bytes.find(at + i);
                if (it == bytes.end()) return false;
                static_cast<std::uint8_t*>(out)[i] = it->second;
            }
            return true;
        };
    }
};

constexpr std::uint64_t kBoss = 0x10000, kParts = 0x20000, kTarget = 0x30000, kShooter = 0x40000, kMap = 0x50000;
constexpr std::uint64_t kRecords = 0x60000, kHolder = 0x70000, kBullet = 0x80000, kLink = 0x90000;
constexpr std::uint64_t kLinkParts = 0xa0000, kBalance = 0xb0000;
constexpr std::uint32_t kSlots = 7;
constexpr std::uint32_t kKeys[] = {G::kKeyLightBall};

// Phantom Ganon as his owner's game holds him between two throws: our Link in slot 0 with leave to attack, his one
// ball asleep (g445-pgA: record state 0 at the return; bullet states 3 / 6 are the game's "asleep", main+0x3ab15d0).
Memory AtPeace() {
    Memory m;
    m.Put<std::uint64_t>(kBoss + A::kActorComponents, kParts);
    m.Put<std::uint64_t>(kParts + A::kComponentTarget, kTarget);
    m.Put<std::uint64_t>(kParts + A::kComponentShooter, kShooter);
    const std::uint64_t slot = kTarget + A::kSlots;
    m.Put<std::uint8_t>(slot + A::kSlotKind, 2);
    m.Put<std::uint8_t>(slot + A::kSlotForbid, 0);
    m.Put<std::uint32_t>(slot + A::kSlotPermission, 3);
    m.Put<std::uint64_t>(kLink + A::kActorComponents, kLinkParts);
    m.Put<std::uint64_t>(kLinkParts + A::kComponentBalance, kBalance);
    m.Put<std::uint16_t>(kBalance + A::kBalanceNew, 0);
    m.Put<std::uint16_t>(kBalance + A::kBalanceNow, 0);
    m.Put<std::uint64_t>(kShooter + A::kShooterMap, kMap);
    m.Put<std::uint32_t>(kShooter + A::kShooterSlots, kSlots);
    for (std::uint32_t i = 0; i < kSlots; ++i) m.Put<std::uint32_t>(kMap + A::kEntrySize * i, 0);
    const std::uint64_t entry = kMap + A::kEntrySize * (G::kKeyLightBall % kSlots);
    m.Put<std::uint32_t>(entry, G::kKeyLightBall);
    m.Put<std::uint32_t>(entry + A::kEntryCount, 1);
    m.Put<std::uint8_t>(entry + A::kEntryMax, 1);
    m.Put<std::uint8_t>(entry + A::kEntryFlags, 0x2);
    m.Put<std::int32_t>(entry + A::kEntryReserve, -1);
    m.Put<std::uint64_t>(entry + A::kEntryRecords, kRecords);
    m.Put<std::uint8_t>(kRecords + A::kRecordState, 0);
    m.Put<std::uint8_t>(kRecords + A::kRecordState + 1, 0);
    m.Put<std::uint8_t>(kRecords + A::kRecordState + 2, 0);
    m.Put<std::uint64_t>(kRecords + A::kRecordHandle + A::kHandleHolder, kHolder);
    m.Put<std::uint32_t>(kRecords + A::kRecordHandle + A::kHandleId, 0x55);
    m.Put<std::uint32_t>(kHolder + A::kHolderId, 0x55);
    m.Put<std::uint64_t>(kHolder + A::kHolderActor, kBullet);
    m.Put<std::uint32_t>(kBullet + A::kActorState, 6);
    m.Put<std::uint32_t>(kBullet + A::kActorState + 4, 0);
    return m;
}

G::Gate Gate(const Memory& m, std::uint64_t target = kLink) { return G::ReadGate(m.Reader(), kBoss, target, kKeys); }

constexpr std::uint64_t kTeam = 0xc0000, kSense = 0xd0000, kPlaces = 0xe0000;
constexpr std::uint32_t kLinkId = 0x6b8, kCopyId = 0x7b5;

// r6: the slot as the game's own update leaves it for our Link (gb2a-pgB B 16552: byte 0x2, he attacks).
Memory UpToDate() {
    Memory m = AtPeace();
    const std::uint64_t slot = kTarget + A::kSlots;
    m.Put<std::uint8_t>(slot + A::kSlotForbid, 0x2);
    m.Put<std::uint32_t>(slot + A::kSlotActorId, kLinkId);
    m.Put<float>(slot + A::kSlotSinceUpdate, 0.0f);
    m.Put<float>(slot + A::kSlotSinceSet, 120.0f);
    m.Put<std::uint8_t>(slot + A::kSlotAffiliation, 3);
    for (int i = 0; i < 3; ++i) {
        m.Put<std::uint8_t>(slot + A::kSlotModes + i, 0);
        m.Put<float>(slot + A::kSlotPos + 4 * i, 1.0f + i);
        m.Put<float>(slot + A::kSlotAttackPos + 4 * i, 2.0f + i);
    }
    m.Put<std::uint32_t>(kLink + A::kActorId, kLinkId);
    m.Put<std::uint32_t>(kLink + A::kActorState, 4);
    m.Put<std::uint64_t>(kLinkParts + A::kComponentTeam, kTeam);
    m.Put<std::uint32_t>(kTeam + A::kTeamValue, 3);
    m.Put<std::uint64_t>(kLinkParts + A::kComponentSense, kSense);
    m.Put<std::uint32_t>(kSense + A::kSenseFlags, 0);
    m.Put<std::uint64_t>(kLinkParts + A::kComponentPlaces, kPlaces);
    m.Put<std::uint32_t>(kPlaces + A::kPlacesCount, 1);
    m.Put<std::uint32_t>(kPlaces + A::kPlacesOff, 0);
    m.Put<std::uint32_t>(kPlaces + A::kPlacesSkip, 0);
    return m;
}

}  // namespace

TEST_CASE("attack gate: our Link with leave to attack and his ball asleep is open") {
    const auto g = Gate(AtPeace());
    REQUIRE(g.slot);
    REQUIRE(g.balls.size() == 1);
    CHECK(g.balance);
    CHECK(G::AtRest(g.balls[0]));
    CHECK(G::Verdict(g) == G::Closed::open);
}

TEST_CASE("attack gate: bit 0 of the slot's byte closes it, the target's flags are shown beside it") {
    Memory m = AtPeace();
    m.Put<std::uint8_t>(kTarget + A::kSlots + A::kSlotForbid, 0x41);  // other bits of the byte do not count
    m.Put<std::uint16_t>(kBalance + A::kBalanceNow, 0x4);
    const auto g = Gate(m);
    CHECK(G::Verdict(g) == G::Closed::permission);
    const std::string t = G::Text(g, "ours");
    CHECK(t.find("CLOSED by his target's attack permission") != std::string::npos);
    CHECK(t.find("forbid byte 0x41 (bit 0 SET)") != std::string::npos);
    CHECK(t.find("flags +0x36 0x4 (bits 1|2 SET)") != std::string::npos);
    m.Put<std::uint8_t>(kTarget + A::kSlots + A::kSlotForbid, 0x40);
    CHECK(G::Verdict(Gate(m)) == G::Closed::open);
}

TEST_CASE("attack gate: a target with no component at +0x248 is said so") {
    Memory m = AtPeace();
    m.Put<std::uint64_t>(kLinkParts + A::kComponentBalance, 0);
    const auto g = Gate(m);
    CHECK_FALSE(g.balance);
    CHECK(G::Text(g, "copy P2").find("no component at +0x248") != std::string::npos);
    CHECK(G::Text(Gate(m, 0), "none").find("no target actor") != std::string::npos);
}

TEST_CASE("attack gate: his ball is at rest only as the game's own rule reads it") {
    Memory m = AtPeace();
    SUBCASE("a record in flight (state 2) or reflected (4)") {
        m.Put<std::uint8_t>(kRecords + A::kRecordState, 4);
        CHECK(G::Verdict(Gate(m)) == G::Closed::ball);
    }
    SUBCASE("the bullet awake though the record says asleep") {
        m.Put<std::uint32_t>(kBullet + A::kActorState, 4);
        CHECK(G::Verdict(Gate(m)) == G::Closed::ball);
    }
    SUBCASE("the bullet asleep in state 3") {
        m.Put<std::uint32_t>(kBullet + A::kActorState, 3);
        CHECK(G::Verdict(Gate(m)) == G::Closed::open);
    }
    SUBCASE("a request word bit the game refuses") {
        m.Put<std::uint32_t>(kBullet + A::kActorState + 4, 0x80000);
        CHECK(G::Verdict(Gate(m)) == G::Closed::ball);
        m.Put<std::uint32_t>(kBullet + A::kActorState + 4, 0x10000);
        CHECK(G::Verdict(Gate(m)) == G::Closed::ball);
    }
    SUBCASE("the handle's id is another bullet's by now") {
        m.Put<std::uint32_t>(kHolder + A::kHolderId, 0x56);
        const auto g = Gate(m);
        CHECK(G::Verdict(g) == G::Closed::ball);
        CHECK(G::Text(g, "ours").find("its handle holds no bullet") != std::string::npos);
    }
    SUBCASE("the entry's bit 1 is gone") {
        m.Put<std::uint8_t>(kMap + A::kEntrySize * (G::kKeyLightBall % kSlots) + A::kEntryFlags, 0);
        CHECK(G::Verdict(Gate(m)) == G::Closed::ball);
    }
    SUBCASE("state 3 counts only with the entry's +0x24 not negative") {
        m.Put<std::uint8_t>(kRecords + A::kRecordState, 3);
        CHECK(G::Verdict(Gate(m)) == G::Closed::ball);
        m.Put<std::int32_t>(kMap + A::kEntrySize * (G::kKeyLightBall % kSlots) + A::kEntryReserve, 0);
        CHECK(G::Verdict(Gate(m)) == G::Closed::open);
    }
    SUBCASE("both closed") {
        m.Put<std::uint8_t>(kRecords + A::kRecordState, 2);
        m.Put<std::uint8_t>(kTarget + A::kSlots + A::kSlotForbid, 1);
        CHECK(G::Verdict(Gate(m)) == G::Closed::both);
    }
}

TEST_CASE("attack gate: nothing read is said as not read, never as open") {
    Memory m;
    CHECK(G::Verdict(Gate(m)) == G::Closed::unread);
    m = AtPeace();
    m.Put<std::uint32_t>(kMap + A::kEntrySize * (G::kKeyLightBall % kSlots), 0);  // no such key in his Shooter
    CHECK(G::Verdict(Gate(m)) == G::Closed::unread);
}

TEST_CASE("attack gate: one line at first, at a change, and every 5 s") {
    Memory m = AtPeace();
    G::Watch w;
    const std::string name = "Enemy_DungeonBoss_PhantomGanon";
    auto first = w.Step(0, kBoss, name, Gate(m), "ours");
    REQUIRE(first);
    CHECK(first->find("boss gate: Enemy_DungeonBoss_PhantomGanon: attack OPEN") == 0);
    CHECK(first->find("(first)") != std::string::npos);
    CHECK_FALSE(w.Step(1'000'000, kBoss, name, Gate(m), "ours"));
    // The verdict changes: said at once, also inside the gap.
    m.Put<std::uint8_t>(kTarget + A::kSlots + A::kSlotForbid, 1);
    auto closed = w.Step(1'016'000, kBoss, name, Gate(m), "ours");
    REQUIRE(closed);
    CHECK(closed->find("(changed)") != std::string::npos);
    // A value that changes under the same verdict waits for the gap.
    m.Put<std::uint16_t>(kBalance + A::kBalanceNew, 0x2);
    CHECK_FALSE(w.Step(1'032'000, kBoss, name, Gate(m), "ours"));
    CHECK(w.Step(1'016'000 + G::kSayGapUs, kBoss, name, Gate(m), "ours"));
    // Nothing changes: again after 5 s.
    const std::uint64_t t = 1'016'000 + G::kSayGapUs;
    CHECK_FALSE(w.Step(t + G::kSayEveryUs - 1, kBoss, name, Gate(m), "ours"));
    auto again = w.Step(t + G::kSayEveryUs, kBoss, name, Gate(m), "ours");
    REQUIRE(again);
    CHECK(again->find("(every 5 s)") != std::string::npos);
    // A boss that left is forgotten: its next line is a first one.
    w.Forget({});
    auto back = w.Step(t + G::kSayEveryUs + 1, kBoss, name, Gate(m), "ours");
    REQUIRE(back);
    CHECK(back->find("(first)") != std::string::npos);
}

// fix-phantom-no-attack-r6-0152 (LOG BUILD). Gate runs 1 and 2 (g2d1-pgA1, gb2a-pgB): both older checks open in every
// line after the bad falls and no attack; his sequence's node 59 waits on IsTargetInfoUpToDate first.
TEST_CASE("attack gate r6: target info not up to date closes it before the other two checks") {
    Memory m = UpToDate();
    CHECK(G::Verdict(Gate(m)) == G::Closed::open);
    CHECK(G::Text(Gate(m), "ours").find("info up to date") != std::string::npos);
    CHECK(G::Text(Gate(m), "ours").find("NO UPDATE") == std::string::npos);
    m.Put<float>(kTarget + A::kSlots + A::kSlotSinceUpdate, 0.5f);
    const auto g = Gate(m);
    CHECK(G::Verdict(g) == G::Closed::stale);
    CHECK(G::Text(g, "ours").find("CLOSED by his target info") != std::string::npos);
    // It is asked first: a forbidden target or a flying ball does not hide it.
    m.Put<std::uint8_t>(kTarget + A::kSlots + A::kSlotForbid, 0x1);
    m.Put<std::uint8_t>(kRecords + A::kRecordState, 2);
    CHECK(G::Verdict(Gate(m)) == G::Closed::stale);
    // A slot with no actor target (kind 0) is not judged by it.
    m.Put<std::uint8_t>(kTarget + A::kSlots + A::kSlotKind, 0);
    CHECK(G::Verdict(Gate(m)) != G::Closed::stale);
}

TEST_CASE("attack gate r6: the first of the game's update checks that fails is named, in the game's order") {
    Memory m = UpToDate();
    const std::uint64_t slot = kTarget + A::kSlots;
    const auto why = [&m] {
        const auto g = Gate(m);
        return G::StaleWhy(g.info, g.kind, g.forbid);
    };
    CHECK(why().empty());
    SUBCASE("the link was set to another actor and the slot kept the old id (a put-back by the link alone)") {
        m.Put<std::uint32_t>(kLink + A::kActorId, kCopyId);
        CHECK(why().find("another actor's") != std::string::npos);
        CHECK(G::Text(Gate(m), "copy P1").find("slot id 0x6b8 its actor's 0x7b5 (ANOTHER)") != std::string::npos);
        // It comes before the later checks.
        m.Put<std::uint8_t>(slot + A::kSlotModes + 1, 0x4);
        CHECK(why().find("another actor's") != std::string::npos);
    }
    SUBCASE("its actor's state") {
        m.Put<std::uint32_t>(kLink + A::kActorState, 6);
        CHECK(why().find("state is not 2 to 5") != std::string::npos);
    }
    SUBCASE("its actor's side") {
        m.Put<std::uint32_t>(kTeam + A::kTeamValue, 1);
        CHECK(why().find("side is not the slot's") != std::string::npos);
    }
    SUBCASE("the slot's own switch: (b & 5) == 4, and bit 0 apart") {
        m.Put<std::uint8_t>(slot + A::kSlotModes + 1, 0x6);
        CHECK(why().find("switches its update off") != std::string::npos);
        // Bit 0 by itself stops nothing (the lane's good time had +0x12d 0x3): only with these bits of +0x12c.
        m.Put<std::uint8_t>(slot + A::kSlotModes + 1, 0x5);
        CHECK(why().empty());
        m.Put<std::uint8_t>(slot + A::kSlotModes, 0x8);
        CHECK(why().find("+0x12c bit 3") != std::string::npos);
        m.Put<std::uint8_t>(slot + A::kSlotModes + 1, 0x3);
        CHECK(why().empty());
        m.Put<std::uint8_t>(slot + A::kSlotModes, 0x18);
        CHECK(why().find("bits 3 and 4") != std::string::npos);
        m.Put<std::uint8_t>(slot + A::kSlotModes, 0x4);  // gbc7-pgA after our old refill: no check read explains it
        CHECK(why().empty());
        m.Put<std::uint8_t>(slot + A::kSlotModes + 1, 0x2);
        CHECK(why().empty());
    }
    SUBCASE("no target actor") {
        const auto g = Gate(m, 0);
        CHECK(G::StaleWhy(g.info, g.kind, g.forbid).find("not read") != std::string::npos);
    }
}

TEST_CASE("attack gate r6: the times and places ride a line and never make one") {
    Memory m = UpToDate();
    const std::uint64_t slot = kTarget + A::kSlots;
    m.Put<float>(slot + A::kSlotSinceUpdate, 10.0f);
    G::Watch w;
    const auto first = w.Step(0, 1, "boss", Gate(m), "ours");
    REQUIRE(first);
    CHECK(first->find("[since update 10.0, since set 120.0, pos 1.0 2.0 3.0, attack pos 2.0 3.0 4.0]") != std::string::npos);
    m.Put<float>(slot + A::kSlotSinceUpdate, 40.0f);
    m.Put<float>(slot + A::kSlotPos, 9.0f);
    CHECK_FALSE(w.Step(1'000'000, 1, "boss", Gate(m), "ours"));
    const auto later = w.Step(G::kSayEveryUs, 1, "boss", Gate(m), "ours");
    REQUIRE(later);
    CHECK(later->find("since update 40.0") != std::string::npos);
    // Up to date again is a change, said at once.
    m.Put<float>(slot + A::kSlotSinceUpdate, 0.0f);
    const auto healed = w.Step(G::kSayEveryUs + 1, 1, "boss", Gate(m), "ours");
    REQUIRE(healed);
    CHECK(healed->find("attack OPEN") != std::string::npos);
}
