// Tests for the game's own event member test (lichii/hook/coop_event_member.h, row 97, G1).
#include <doctest/doctest.h>

#include <cstdint>
#include <cstring>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "coop_event_member.h"

namespace {

// Guest memory as 8-byte words; anything not put cannot be read.
struct Memory {
    std::map<std::uint64_t, std::uint64_t> words;
    void Put(std::uint64_t at, std::uint64_t v) { words[at] = v; }
    void PutText(std::uint64_t at, const std::string& text) {
        std::string padded = text;
        padded.resize((text.size() / 8 + 1) * 8, '\0');
        for (std::size_t i = 0; i < padded.size(); i += 8) {
            std::uint64_t w = 0;
            std::memcpy(&w, padded.data() + i, 8);
            Put(at + i, w);
        }
    }
    CoopEventMember::ReadWord Reader() const {
        return [this](std::uint64_t at) -> std::optional<std::uint64_t> {
            const auto it = words.find(at);
            if (it == words.end()) {
                return std::nullopt;
            }
            return it->second;
        };
    }
};

constexpr std::uint64_t kActor = 0x10'0000;
constexpr std::uint64_t kParts = 0x20'0000;
constexpr std::uint64_t kPerformer = 0x30'0000;

} // namespace

TEST_CASE("event member: our running event's kind and the names it points at, for the log") {
    using namespace CoopEventMember;
    constexpr std::uint64_t kMain = 0x7100000000;
    constexpr std::uint64_t kManager = 0x50'0000, kSession = 0x60'0000, kEvents = 0x70'0000;
    constexpr std::uint64_t kEvent = 0x80'0000, kName = 0x90'0000, kJunk = 0xa0'0000;
    Memory m;
    CHECK(ReadRunning(m.Reader(), kMain).event == 0);  // nothing readable
    m.Put(kMain + kEventManagerPtr, kManager);
    m.Put(kManager + kEventSession, 0);
    CHECK(ReadRunning(m.Reader(), kMain).event == 0);  // no event runs
    m.Put(kManager + kEventSession, kSession);
    m.Put(kSession + kSessionEvents, kEvents);
    m.Put(kSession + kSessionCount, 2);
    m.Put(kSession + kSessionCurrent, 1);
    m.Put(kEvents + 8, kEvent);
    m.Put(kEvent + kEventKind, 0);
    m.Put(kEvent + 0x10, kName);
    m.PutText(kName, "InsideTheDekuTree_Scrub_Talk");
    m.Put(kEvent + 0x18, kJunk);
    m.PutText(kJunk, "\x01\x02zz");          // not a name
    m.Put(kEvent + 0x20, kName);             // the same name again: once
    const Running r = ReadRunning(m.Reader(), kMain);
    CHECK(r.event == kEvent);
    CHECK(r.count == 2);
    REQUIRE(r.kind);
    CHECK(*r.kind == 0);
    REQUIRE(r.names.size() == 1);
    CHECK(r.names[0] == "InsideTheDekuTree_Scrub_Talk");
    m.Put(kSession + kSessionCurrent, 2);  // past the count: none
    CHECK(ReadRunning(m.Reader(), kMain).event == 0);
}

TEST_CASE("event member: the game's own test, a slot pointer with its flag bit (G1)") {
    using namespace CoopEventMember;
    constexpr std::uint64_t kRecord = 0x40'0000, kEventA = 0x41'0000, kEventB = 0x42'0000;
    const auto slot = [&](std::size_t i) { return kRecord + kRecordSlots + kMemberSlotSize * i; };
    Memory m;
    CHECK_FALSE(IsMember(m.Reader(), kActor));  // nothing readable
    CHECK_FALSE(IsMember(m.Reader(), 0));
    CHECK(ReadMember(m.Reader(), kActor).member == 0);
    CHECK(MemberText(ReadMember(m.Reader(), kActor)) == "no member");
    m.Put(kActor + kActorParts, kParts);
    m.Put(kParts + kMemberSlot, kPerformer);
    m.Put(kPerformer + kMemberState, 0xffffffff'00000003ull);  // u32: the high half is another field
    m.Put(kPerformer + kMemberRecord, 0);
    {
        const MemberRead r = ReadMember(m.Reader(), kActor);
        CHECK(r.member == kPerformer);
        CHECK(r.state == 3);
        CHECK(r.record == 0);  // no record: in no event
        CHECK_FALSE(r.Member());
        CHECK_FALSE(r.SomeReason());
        CHECK(MemberText(r) == "state 3 record 0x0 slots none");
        CHECK(MemberDump(m.Reader(), r) == "no slot used");
    }
    // A record whose slots are all free: not a member.
    m.Put(kPerformer + kMemberRecord, kRecord);
    for (std::size_t i = 0; i < kMemberSlots; ++i) {
        m.Put(slot(i), 0);
        m.Put(slot(i) + kSlotFlags, 0);
    }
    CHECK_FALSE(IsMember(m.Reader(), kActor));
    // A flag without a pointer: free. A pointer without the flag: "some reason" only.
    m.Put(slot(0) + kSlotFlags, 1);
    CHECK_FALSE(IsMember(m.Reader(), kActor));
    CHECK_FALSE(ReadMember(m.Reader(), kActor).SomeReason());
    m.Put(slot(1), kEventA);
    m.Put(slot(1) + kSlotFlags, 0xffffffff'ffffff02ull);  // u8, bit 0 clear
    CHECK_FALSE(IsMember(m.Reader(), kActor));
    CHECK(ReadMember(m.Reader(), kActor).SomeReason());
    CHECK(MemberText(ReadMember(m.Reader(), kActor)) == "state 3 record 0x400000 slots 1:0x410000/0x2");
    // Pointer and flag in any of the four slots: a member.
    for (std::size_t i = 0; i < kMemberSlots; ++i) {
        CAPTURE(i);
        m.Put(slot(i), kEventB);
        m.Put(slot(i) + kSlotFlags, 0x101);  // only the low byte is the flag
        CHECK(IsMember(m.Reader(), kActor));
        CHECK(ReadMember(m.Reader(), kActor).slots[i].flags == 1);
        m.Put(slot(i), i == 1 ? kEventA : 0);
        m.Put(slot(i) + kSlotFlags, i == 1 ? 2 : 0);
        CHECK_FALSE(IsMember(m.Reader(), kActor));
    }
    // A slot that cannot be read is free, never a member.
    m.Put(slot(3), kEventB);
    m.words.erase(slot(3) + kSlotFlags);
    CHECK_FALSE(IsMember(m.Reader(), kActor));
    CHECK(ReadMember(m.Reader(), kActor).slots[3].pointer == 0);
    // Past the fourth slot nothing is read.
    m.Put(slot(3), 0);
    m.Put(slot(3) + kSlotFlags, 0);
    m.Put(slot(4), kEventB);
    m.Put(slot(4) + kSlotFlags, 1);
    CHECK_FALSE(IsMember(m.Reader(), kActor));
    // The dump: the slot's seven words, then four words its pointer leads to ('?' unread).
    m.Put(kEventA, 0x1234);
    const std::string dump = MemberDump(m.Reader(), ReadMember(m.Reader(), kActor));
    CHECK(dump == "slot 1: 0x410000 0x2 ? ? ? ? ? -> 0x1234 ? ? ?");
}

TEST_CASE("event member: the EventPerformer bits are the u16 at +0x8c of the 0x90 component (G1)") {
    using namespace CoopEventMember;
    Memory m;
    CHECK_FALSE(PerformerBits(m.Reader(), kActor));
    CHECK_FALSE(PerformerBits(m.Reader(), 0));
    m.Put(kActor + kActorParts, kParts);
    m.Put(kParts + kEventPerformerSlot, 0);
    CHECK_FALSE(PerformerBits(m.Reader(), kActor));  // no component there
    m.Put(kParts + kEventPerformerSlot, kPerformer);
    CHECK_FALSE(PerformerBits(m.Reader(), kActor));  // unreadable
    m.Put(kPerformer + 0x88, 0xaaaa'0003'5555'5555ull);  // +0x88 u32, +0x8c u16, +0x8e u16
    REQUIRE(PerformerBits(m.Reader(), kActor));
    CHECK(*PerformerBits(m.Reader(), kActor) == 3);
    // The member component (0x88) is not read for it.
    m.Put(kParts + kMemberSlot, 0x99'0000);
    CHECK(*PerformerBits(m.Reader(), kActor) == 3);
}

TEST_CASE("event member: the ring of live events and hex, for the log (G1)") {
    using namespace CoopEventMember;
    constexpr std::uint64_t kMain = 0x7100000000;
    Memory m;
    CHECK(Hex(0) == "0x0");
    CHECK(Hex(0x106d7f9dd0) == "0x106d7f9dd0");
    CHECK(EventRingText(m.Reader(), kMain) == "? ? ? ?");
    m.Put(kMain + kEventRing, 0x80'0000);
    m.Put(kMain + kEventRing + 8, 0);
    m.Put(kMain + kEventRing + 24, 0x81'0000);
    CHECK(EventRingText(m.Reader(), kMain) == "0x800000 0x0 ? 0x810000");
}

namespace {

// One actor with an EventMember M and a record L, as the game keeps them.
struct MemberActor {
    std::uint64_t actor, parts, member, record;
    std::uint64_t Slot(std::size_t i) const {
        return record + CoopEventMember::kRecordSlots + CoopEventMember::kMemberSlotSize * i;
    }
    void Make(Memory& m) const {
        m.Put(actor + CoopEventMember::kActorParts, parts);
        m.Put(parts + CoopEventMember::kMemberSlot, member);
        m.Put(member + CoopEventMember::kMemberState, 0);
        m.Put(member + CoopEventMember::kMemberRecord, record);
        for (std::size_t i = 0; i < CoopEventMember::kMemberSlots; ++i) {
            m.Put(Slot(i), 0);
            m.Put(Slot(i) + CoopEventMember::kSlotFlags, 0);
        }
    }
    void Set(Memory& m, std::size_t i, std::uint64_t event, std::uint64_t flags) const {
        m.Put(Slot(i), event);
        m.Put(Slot(i) + CoopEventMember::kSlotFlags, flags);
    }
};

} // namespace

TEST_CASE("event member: in our Link's event when a member slot of each holds the same event (G1, row 97)") {
    using namespace CoopEventMember;
    // Pointers and records as the offline run fable-g1-events read them.
    constexpr std::uint64_t kTalk = 0x106d85b750, kNested = 0x106d85c970, kOther = 0x106d862270;
    const MemberActor link{0x50'0000, 0x51'0000, 0x52'0000, 0x106d7f9dd0};
    const MemberActor navi{0x60'0000, 0x61'0000, 0x62'0000, 0x106d7f9f98};
    Memory m;
    link.Make(m);
    navi.Make(m);
    const auto in = [&] { return InSameEvent(m.Reader(), navi.actor, ReadMember(m.Reader(), link.actor)); };

    // Our Link in no event: nothing is ours, even an actor that is a member of some event.
    navi.Set(m, 0, kTalk, 1);
    REQUIRE(in());
    CHECK_FALSE(*in());

    // The same event in both: ours.
    link.Set(m, 0, kTalk, 1);
    CHECK(*in());

    // Different events: not ours (another player's replay, or an event of the actor's own).
    navi.Set(m, 0, kOther, 1);
    CHECK_FALSE(*in());

    // An always-there actor holds our event's pointer without the member flag (a butterfly 0x6,
    // Link's sword 0x2, a scene area 0x4): not a member, never ours.
    for (const std::uint64_t flags : {std::uint64_t{0x6}, std::uint64_t{0x2}, std::uint64_t{0x4}}) {
        CAPTURE(flags);
        navi.Set(m, 0, kTalk, flags);
        CHECK_FALSE(*in());
    }
    // Our Link's slot without the flag: our Link is not a member, so nothing is ours.
    navi.Set(m, 0, kTalk, 1);
    link.Set(m, 0, kTalk, 2);
    CHECK_FALSE(*in());
    link.Set(m, 0, kTalk, 1);

    // Two live events in different slots: an event nested in ours (the revival fairy's in A's
    // death) sits in our Link's slot 1 and in the actor's slot 0; still the same event.
    link.Set(m, 1, kNested, 1);
    navi.Set(m, 0, kNested, 1);
    CHECK(*in());
    navi.Set(m, 0, 0, 0);
    navi.Set(m, 2, kTalk, 1);
    CHECK(*in());
    navi.Set(m, 2, 0, 0);
    CHECK_FALSE(*in());  // in no event at all

    // Unreadable memory fails closed: the actor's record or slots gone -> not ours.
    navi.Set(m, 0, kTalk, 1);
    CHECK(*in());
    m.words.erase(navi.Slot(0) + kSlotFlags);
    CHECK_FALSE(*in());
    m.Put(navi.Slot(0) + kSlotFlags, 1);
    m.words.erase(navi.member + kMemberRecord);
    REQUIRE(in());
    CHECK_FALSE(*in());
    m.Put(navi.member + kMemberRecord, navi.record);
    // ... our Link's unreadable: not ours either.
    m.words.erase(link.Slot(0) + kSlotFlags);
    m.words.erase(link.Slot(1) + kSlotFlags);
    CHECK_FALSE(*in());
    m.Put(link.Slot(0) + kSlotFlags, 1);

    // No EventMember component at all: nothing to ask (nullopt), never a claim.
    m.Put(navi.parts + kMemberSlot, 0);
    CHECK_FALSE(in());
    m.words.erase(navi.actor + kActorParts);
    CHECK_FALSE(in());
    CHECK_FALSE(InSameEvent(m.Reader(), 0, ReadMember(m.Reader(), link.actor)));

    // Records are per actor: our Link's and the actor's are never equal, and do not need to be.
    CHECK(link.record != navi.record);
}

TEST_CASE("event member: log fold, an actor of the same name, state and slots is said once an event (log-spam-0140)") {
    CoopEventMember::MemberRead area;
    area.member = 0x1000;
    area.record = 0x2000;
    area.slots[0] = {0x106da11c90, 0x1};
    CoopEventMember::MemberRead area2 = area;
    area2.member = 0x1100;
    area2.record = 0x2100;  // another actor's own record: not part of the shape
    CoopEventMember::MemberRead other_slot = area;
    other_slot.slots[0].flags = 0x4;
    CoopEventMember::MemberLogFold fold;
    CHECK(CoopEventMember::MemberLogFold::Shape(area) == CoopEventMember::MemberLogFold::Shape(area2));
    CHECK_FALSE(fold.Fold("Area", area));
    for (int i = 0; i < 121; ++i) {
        CHECK(fold.Fold("Area", area2));  // owner rc0130 A: 122 Areas said one by one
    }
    CHECK_FALSE(fold.Fold("Area", other_slot));           // another slot: said
    CHECK_FALSE(fold.Fold("BuildingParts_A_43", area));   // another name: said
    CHECK_FALSE(fold.Fold("Area", CoopEventMember::MemberRead{}));  // no member: said once
    CHECK(fold.Fold("Area", CoopEventMember::MemberRead{}));
    CHECK(fold.End() == 122);
    CHECK(fold.End() == 0);
    CHECK_FALSE(fold.Fold("Area", area2));  // a new event: said again
}

TEST_CASE("event member: log fold remembers at most kMax kinds, past it every line is said") {
    CoopEventMember::MemberLogFold fold;
    CoopEventMember::MemberRead m;
    m.member = 0x1000;
    m.slots[0] = {0x5000, 0x1};
    for (std::size_t i = 0; i < CoopEventMember::MemberLogFold::kMax; ++i) {
        CHECK_FALSE(fold.Fold("A" + std::to_string(i), m));
    }
    CHECK_FALSE(fold.Fold("past", m));
    CHECK_FALSE(fold.Fold("past", m));
    CHECK(fold.Fold("A0", m));
    CHECK(fold.End() == 1);
}

TEST_CASE("event member: fix-scene-stuck-partner-0152 a cast entry whose one request was refused is lost, no other is") {
    using namespace CoopEventMember;
    constexpr std::uint64_t kEvent = 0x80'0000, kCast = 0x81'0000, kEntries = 0x82'0000, kE = 0x83'0000, kN = 0x86'0004;
    Memory m;
    CHECK(LostCast(m.Reader(), 0).empty());
    CHECK(LostCast(m.Reader(), kEvent).empty());
    m.Put(kEvent + kEventCast, kCast);
    m.Put(kCast + kCastCount, 4);
    m.Put(kCast + kCastReady, 0);
    m.Put(kCast + kCastEntries, kEntries);
    const auto entry = [&](std::uint64_t i, std::uint64_t state, std::uint64_t flags, std::uint64_t request) {
        const std::uint64_t at = kE + i * 0x1000;
        m.Put(kEntries + 8 * i, at);
        m.Put(at + kEntryName, kN);  // (not 8-byte aligned, as the game's are)
        m.Put(at + kEntryState, state);
        m.Put(at + kEntryFlags, flags);
        m.Put(at + kEntryRequest, request);
    };
    m.Put(kN - 4, 0x676d'0000'0000ull);  // "mg" at +4
    entry(0, 5, 0x15004, 0);         // here
    entry(1, 0, 0x10002, 0);         // asked, no request: never (the log of 2026-12-25)
    entry(2, 0, 0x10002, 0x90'0000);  // asked, being made
    entry(3, 0, 0x4001, 0);          // nothing asked yet
    const auto lost = LostCast(m.Reader(), kEvent);
    REQUIRE(lost.size() == 1);
    CHECK(lost[0].entry == kE + 0x1000);
    CHECK(GateEngineReady(kEntryNoActor));
    m.Put(kCast + kCastReady, 1);
    CHECK(LostCast(m.Reader(), kEvent).empty());

    CastWatch watch;
    CHECK_FALSE(watch.Due(kEvent, true, 1'000'000));
    CHECK_FALSE(watch.Due(kEvent, true, 1'000'000 + kCastLostUs - 1));
    CHECK(watch.Due(kEvent, true, 1'000'000 + kCastLostUs));
    CHECK_FALSE(watch.Due(kEvent, true, 9'000'000));  // once an event
    CHECK_FALSE(watch.Due(kEvent + 8, true, 10'000'000));
    CHECK_FALSE(watch.Due(kEvent + 8, false, 12'000'000));  // it came
    CHECK_FALSE(watch.Due(kEvent + 8, true, 14'000'000));   // from the start again
}

TEST_CASE("event member: fix-scene-stuck-partner-0152 a scene that plays normally is never cut, one whose actor cannot come goes on") {
    using namespace CoopEventMember;
    constexpr std::uint64_t kEvent = 0x80'0000, kCast = 0x81'0000, kEntries = 0x82'0000, kE = 0x83'0000;
    Memory m;
    m.Put(kEvent + kEventCast, kCast);
    m.Put(kCast + kCastCount, 2);
    m.Put(kCast + kCastReady, 0);
    m.Put(kCast + kCastEntries, kEntries);
    m.Put(kEntries, kE);
    m.Put(kEntries + 8, kE + 0x1000);
    const auto entry = [&](std::uint64_t i, std::uint64_t state, std::uint64_t flags, std::uint64_t request) {
        m.Put(kE + i * 0x1000 + kEntryState, state);
        m.Put(kE + i * 0x1000 + kEntryFlags, flags);
        m.Put(kE + i * 0x1000 + kEntryRequest, request);
    };
    // As the frame does it: a look every half second; returns when it let go, 0 for never.
    CastWatch watch;
    std::uint64_t now = 1'000'000;
    const auto play = [&](std::uint64_t event, std::uint64_t for_us) -> std::uint64_t {
        for (const std::uint64_t from = now; now < from + for_us; now += 500'000) {
            if (watch.Due(event, !LostCast(m.Reader(), event).empty(), now)) return now - from;
        }
        return 0;
    };
    // Its actor takes a whole minute to load (its request stands), waits for a found one (state 4), then plays long.
    entry(0, 5, 0x15004, 0);
    entry(1, 0, 0x10002, 0x90'0000);
    CHECK(play(kEvent, 60'000'000) == 0);
    entry(1, 4, 0x4001, 0);
    CHECK(play(kEvent, 60'000'000) == 0);
    // Between the request taken in and the actor bound: a moment only.
    entry(1, 0, 0x10002, 0);
    CHECK(play(kEvent, 1'000'000) == 0);
    entry(1, 5, 0x14002, 0);
    m.Put(kCast + kCastReady, 1);
    CHECK(play(kEvent, 300'000'000) == 0);
    // Playing, whatever its entries hold later: not touched.
    entry(1, 0, 0x10002, 0);
    CHECK(play(kEvent, 300'000'000) == 0);
    // The log's scene: asked, no request, never ready. Let go after 3 s, once.
    m.Put(kCast + kCastReady, 0);
    CHECK(play(kEvent, 60'000'000) == kCastLostUs);
    for (const auto& l : LostCast(m.Reader(), kEvent)) m.Put(l.entry + kEntryState, kEntryNoActor);
    CHECK(LostCast(m.Reader(), kEvent).empty());
    CHECK(play(kEvent, 60'000'000) == 0);
}

TEST_CASE("event member: row 483 the event's start gate and its cast entries, for the 30 s line") {
    using namespace CoopEventMember;
    constexpr std::uint64_t kEvent = 0x80'0000, kCast = 0x81'0000, kEntries = 0x82'0000;
    constexpr std::uint64_t kE0 = 0x83'0000, kE1 = 0x84'0000, kN0 = 0x85'0000, kN1 = 0x86'0000;
    Memory m;
    CHECK(EventGateText(m.Reader(), 0) == "no event");
    CHECK(EventGateText(m.Reader(), kEvent) == "gate unreadable cast unreadable");
    m.Put(kEvent + kEventGateBits, 0x2);
    m.Put(kEvent + kEventCast, 0);
    CHECK(EventGateText(m.Reader(), kEvent) == "gate 0x2 cast 0 (not built)");
    m.Put(kEvent + kEventCast, kCast);
    CHECK(EventGateText(m.Reader(), kEvent) == "gate 0x2 cast 0x810000 ready unreadable, count unreadable");
    m.Put(kCast + kCastCount, 0xffffffffull);  // -1
    m.Put(kCast + kCastReady, 0);
    CHECK(EventGateText(m.Reader(), kEvent) == "gate 0x2 cast 0x810000 ready 0, count -1 not believed");
    m.Put(kCast + kCastCount, 3);
    CHECK(EventGateText(m.Reader(), kEvent) == "gate 0x2 cast 0x810000 ready 0 (3 entries): entries unreadable");
    m.Put(kCast + kCastEntries, kEntries);
    m.Put(kEntries, kE0);
    m.Put(kEntries + 8, kE1);
    m.Put(kEntries + 16, 0x3);  // a bad pointer
    m.Put(kE0 + kEntryName, kN0);
    m.PutText(kN0, "Npc_Hylia_065_Child");
    m.Put(kE0 + kEntryState, 0xdead'0000'0000'0004ull);  // the low u32 only
    m.Put(kE0 + kEntryFlags, 0x1);
    m.Put(kE0 + kEntryFrames, 12);
    m.Put(kE1 + kEntryName, kN1);
    m.PutText(kN1, "Player_\x01");  // not printable
    m.Put(kE1 + kEntryState, 5);
    const std::string text = EventGateText(m.Reader(), kEvent);
    CHECK(text == "gate 0x2 cast 0x810000 ready 0 (3 entries): wait Npc_Hylia_065_Child (state 4, flags 0x1, frames 12); "
                  "ok name unreadable (state 5, flags unreadable, frames unreadable); entry 2 unreadable");
    m.Put(kCast + kCastReady, 1);  // every entry ready: no entry list
    CHECK(EventGateText(m.Reader(), kEvent) == "gate 0x2 cast 0x810000 ready 1 (3 entries)");
    // the cap and a long name
    m.Put(kCast + kCastReady, 0);
    m.Put(kCast + kCastCount, 20);
    m.PutText(kN0, std::string(60, 'A'));
    const std::string capped = EventGateText(m.Reader(), kEvent);
    CHECK(capped.find("wait " + std::string(kGateMaxName, 'A') + "... (state 4") != std::string::npos);
    CHECK(capped.find("entry 15 unreadable; 4 more") != std::string::npos);
    CHECK(GateEngineReady(3));
    CHECK_FALSE(GateEngineReady(4));
    CHECK(GateEngineReady(7));
    CHECK_FALSE(GateEngineReady(0xffffffffu));  // -1
}
