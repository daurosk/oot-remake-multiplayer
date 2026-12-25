// SPDX-License-Identifier: GPL-3.0-or-later
//
// Row 97 / G1 (event ownership): which actors are in the same event as our
// Link, read with the game's own event member test (ReadMember, InSameEvent
// below): no distance, no clock, no event names.
//
// No emulator code: coop_objects.cpp reads it in its walk, tests in
// tests/lichii/event_member_test.cpp.
#pragma once

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <iterator>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace CoopEventMember {

inline constexpr std::uint64_t kActorParts = 0x270;      // the actor's component table

// One 8-byte word of guest memory; nullopt when it cannot be read.
using ReadWord = std::function<std::optional<std::uint64_t>(std::uint64_t address)>;

// For the log (row 97: the stuck event had no name in the log). Our running
// event as the event manager has it (docs player-state-map, "The event
// object"): [main + 0x4e94840] +0x68 the session S; S +0xeb8 its events,
// +0xeb0 their count, +0xf18 the current one; an event's kind at +0x254
// (0 flowchart, 1 timeline, 2 movie). Its name is not mapped: the words of
// the event's first kScanWords that point at a C string that looks like a
// name (a letter, then letters, digits, '_', '-', '.' or '/', kMinName to
// kMaxName long) are given as candidates, at most kMaxNames.
inline constexpr std::uint64_t kEventManagerPtr = 0x4e94840;
inline constexpr std::uint64_t kEventSession = 0x68;
inline constexpr std::uint64_t kSessionCount = 0xeb0;
inline constexpr std::uint64_t kSessionEvents = 0xeb8;
inline constexpr std::uint64_t kSessionCurrent = 0xf18;
inline constexpr std::uint64_t kEventKind = 0x254;
inline constexpr std::uint64_t kScanWords = 0x80;
inline constexpr std::size_t kMinName = 4;
inline constexpr std::size_t kMaxName = 63;
inline constexpr std::size_t kMaxNames = 4;

struct Running {
    std::uint64_t event = 0;           // 0: none read
    std::optional<std::uint32_t> kind;
    std::uint32_t count = 0;           // events in the session
    std::vector<std::string> names;    // name-like strings the event points at
};

// The C string at `at` when it looks like a name; empty otherwise.
inline std::string NameAt(const ReadWord& read, std::uint64_t at) {
    std::string out;
    for (std::size_t i = 0; i <= kMaxName; i += 8) {
        const auto word = read(at + i);
        if (!word) {
            return {};
        }
        for (int b = 0; b < 8; ++b) {
            const char c = static_cast<char>((*word >> (8 * b)) & 0xff);
            if (c == '\0') {
                return out.size() >= kMinName ? out : std::string{};
            }
            const bool letter = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z');
            const bool other = (c >= '0' && c <= '9') || c == '_' || c == '-' || c == '.' || c == '/';
            if (!(letter || (!out.empty() && other)) || out.size() >= kMaxName) {
                return {};
            }
            out.push_back(c);
        }
    }
    return {};
}

inline Running ReadRunning(const ReadWord& read, std::uint64_t main) {
    Running out;
    const auto manager = read(main + kEventManagerPtr);
    const auto session = manager && *manager ? read(*manager + kEventSession) : std::nullopt;
    if (!session || *session == 0) {
        return out;
    }
    const auto events = read(*session + kSessionEvents);
    const auto count = read(*session + kSessionCount);    // u32 in the low half
    const auto current = read(*session + kSessionCurrent);  // u32 in the low half
    if (!events || *events == 0 || !count || !current) {
        return out;
    }
    out.count = static_cast<std::uint32_t>(*count);
    const auto index = static_cast<std::uint32_t>(*current);
    if (index >= out.count) {
        return out;
    }
    const auto event = read(*events + 8ull * index);
    if (!event || *event == 0) {
        return out;
    }
    out.event = *event;
    if (const auto kind = read(*event + kEventKind)) {
        out.kind = static_cast<std::uint32_t>(*kind);
    }
    for (std::uint64_t w = 0; w < kScanWords && out.names.size() < kMaxNames; ++w) {
        const auto p = read(*event + 8 * w);
        if (!p || *p < 0x10000 || (*p & 7) != 0) {
            continue;
        }
        std::string name = NameAt(read, *p);
        if (!name.empty() && std::find(out.names.begin(), out.names.end(), name) == out.names.end()) {
            out.names.push_back(std::move(name));
        }
    }
    return out;
}

// Row 483 (design-fix-483-3 section 5 item 2): the event's start gate, for the 30 s "still in its event"
// line. Read only. main (build e0f3ccfaf50065ae):
// - the first frame (0x3b3aa40) builds the cast at [event+0x230] and sets event +0x3b8 bit 1;
// - the cast: s32 count at +0, +8 a pointer to the array of entry pointers, +0x10 u32 1 once every entry said
//   ready (main+0xaaaa00: 0xaaae00-0xaaae34 calls entry vtable +0x28 for each);
// - an entry: +8 a pointer to its actor name (C string; 0x4be950-0x4be98c compares it with actor+0x260),
//   +0x3f8 u32 state (the engine test main+0x3b37910 says ready only at 3 or above 4: 0x3b37bd8-0x3b37bfc;
//   4 = wait, no time limit), +0x410 u32 flags, +0x468 u32 the frame count the model wait gives up at 0x708.
// Each entry is said while the cast is not ready (an engine-ready entry can still hold the cast in the later
// tests of the entry's slot 5, main+0x2bda820), at most kGateMaxEntries; nothing is said per entry once ready.
inline constexpr std::uint64_t kEventGateBits = 0x3b8;
inline constexpr std::uint64_t kEventCast = 0x230;
inline constexpr std::uint64_t kCastCount = 0x0;
inline constexpr std::uint64_t kCastEntries = 0x8;
inline constexpr std::uint64_t kCastReady = 0x10;
inline constexpr std::uint64_t kEntryName = 0x8;
inline constexpr std::uint64_t kEntryState = 0x3f8;
inline constexpr std::uint64_t kEntryFlags = 0x410;
inline constexpr std::uint64_t kEntryFrames = 0x468;
inline constexpr std::size_t kGateMaxEntries = 16;
inline constexpr std::size_t kGateMaxName = 48;
inline constexpr std::int32_t kGateMaxCount = 256;  // above it (or below 0) the count is not believed

// A plausible guest pointer: not small, 8-byte aligned.
inline bool GatePointer(std::uint64_t p) {
    return p >= 0x10000 && (p & 7) == 0;
}

// The printable C string at `at`, at most kGateMaxName long ("..." added when cut); nullopt when a word cannot
// be read or a byte is not printable ASCII.
inline std::optional<std::string> GateString(const ReadWord& read, std::uint64_t at) {
    std::string out;
    const std::uint64_t base = at & ~std::uint64_t{7};
    for (std::uint64_t w = base; w < at + kGateMaxName + 8; w += 8) {
        const auto word = read(w);
        if (!word) {
            return std::nullopt;
        }
        for (std::uint64_t b = 0; b < 8; ++b) {
            if (w + b < at) {
                continue;
            }
            const char c = static_cast<char>((*word >> (8 * b)) & 0xff);
            if (c == '\0') {
                return out;
            }
            if (c < 0x20 || c > 0x7e) {
                return std::nullopt;
            }
            if (out.size() >= kGateMaxName) {
                return out + "...";
            }
            out.push_back(c);
        }
    }
    return out + "...";
}

// The low u32 of the 8-byte word at `at` (every offset above is 8-aligned), as text; "unreadable" if not.
inline std::string GateU32(const ReadWord& read, std::uint64_t at, bool hex) {
    const auto word = read(at);
    if (!word) {
        return "unreadable";
    }
    const auto v = static_cast<std::uint32_t>(*word);
    if (!hex) {
        return std::to_string(v);
    }
    char buf[16];
    std::snprintf(buf, sizeof buf, "%#x", v);
    return buf;
}

// The engine test's verdict on an entry state (0x3b37be0-0x3b37bfc): ready at 3 or above 4 (signed).
inline bool GateEngineReady(std::uint32_t state) {
    const auto s = static_cast<std::int32_t>(state);
    return s == 3 || s > 4;
}

// One text for the log: "gate 0x.. cast 0x.. ready 0 (7 entries): wait Npc_X (state 4, flags 0x.., frames 12);
// ok Player_Event (...)". Never throws on bad memory: an unreadable part is said as "unreadable".
inline std::string EventGateText(const ReadWord& read, std::uint64_t event) {
    if (!GatePointer(event)) {
        return "no event";
    }
    std::string out = "gate " + GateU32(read, event + kEventGateBits, true);
    const auto cast = read(event + kEventCast);
    if (!cast) {
        return out + " cast unreadable";
    }
    char buf[32];
    std::snprintf(buf, sizeof buf, "%#llx", static_cast<unsigned long long>(*cast));
    out += std::string(" cast ") + buf;
    if (!GatePointer(*cast)) {
        return out + " (not built)";
    }
    const auto ready_word = read(*cast + kCastReady);
    out += " ready " + GateU32(read, *cast + kCastReady, false);
    const auto count_word = read(*cast + kCastCount);
    if (!count_word) {
        return out + ", count unreadable";
    }
    const auto count = static_cast<std::int32_t>(static_cast<std::uint32_t>(*count_word));
    if (count < 0 || count > kGateMaxCount) {
        return out + ", count " + std::to_string(count) + " not believed";
    }
    out += " (" + std::to_string(count) + " entries)";
    if (ready_word && static_cast<std::uint32_t>(*ready_word) == 1) {
        return out;  // every entry said ready
    }
    const auto entries = read(*cast + kCastEntries);
    if (!entries || !GatePointer(*entries)) {
        return count == 0 ? out : out + ": entries unreadable";
    }
    std::string list;
    const std::size_t shown = std::min<std::size_t>(static_cast<std::size_t>(count), kGateMaxEntries);
    for (std::size_t i = 0; i < shown; ++i) {
        list += list.empty() ? ": " : "; ";
        const auto entry = read(*entries + 8 * i);
        if (!entry || !GatePointer(*entry)) {
            list += "entry " + std::to_string(i) + " unreadable";
            continue;
        }
        const auto name_ptr = read(*entry + kEntryName);
        const auto name = name_ptr && *name_ptr >= 0x10000 ? GateString(read, *name_ptr) : std::nullopt;  // (any alignment)
        const auto state = read(*entry + kEntryState);
        list += state ? (GateEngineReady(static_cast<std::uint32_t>(*state)) ? "ok " : "wait ") : "? ";
        list += name ? (name->empty() ? std::string("(no name)") : *name) : std::string("name unreadable");
        list += " (state " + GateU32(read, *entry + kEntryState, false) + ", flags " +
                GateU32(read, *entry + kEntryFlags, true) + ", frames " + GateU32(read, *entry + kEntryFrames, false) +
                ")";
    }
    if (static_cast<std::size_t>(count) > shown) {
        list += "; " + std::to_string(static_cast<std::size_t>(count) - shown) + " more";
    }
    return out + list;
}

// fix-scene-stuck-partner-0152: the cast entries that can never get ready. The event asks the game ONCE for an actor it
// brings itself (main+0x3b377a0 sets flags 0x10000, its callers 0x2) and keeps the request at +0x330. When the game
// took no request, that word is 0 and the engine test (main+0x3b37910) leaves at 0x3b379b4 every frame: state 0, "wait",
// with no time limit and no second ask. The event then never starts, and its own skip does nothing before the start.
inline constexpr std::uint64_t kEntryRequest = 0x330;
inline constexpr std::uint32_t kEntryAsked = 0x10002;
// The engine's own state for an entry that goes on with no actor (set at 0x3b37994): ready, and the game's later test
// (main+0x2bda820) lets an entry with no actor through at 0x2bda864-0x2bdae34.
inline constexpr std::uint32_t kEntryNoActor = 6;
inline constexpr std::uint64_t kCastLostUs = 3'000'000;  // stands so this long: lost

struct LostEntry {
    std::uint64_t entry = 0;
    std::string name = {};
};
inline std::vector<LostEntry> LostCast(const ReadWord& read, std::uint64_t event) {
    std::vector<LostEntry> out;
    const auto cast = GatePointer(event) ? read(event + kEventCast) : std::nullopt;
    if (!cast || !GatePointer(*cast)) {
        return out;
    }
    const auto ready = read(*cast + kCastReady);
    const auto count = read(*cast + kCastCount);
    const auto entries = read(*cast + kCastEntries);
    if (!ready || static_cast<std::uint32_t>(*ready) == 1 || !count || !entries || !GatePointer(*entries)) {
        return out;
    }
    const auto n = static_cast<std::int32_t>(static_cast<std::uint32_t>(*count));
    for (std::int32_t i = 0; n <= kGateMaxCount && i < n; ++i) {
        const auto entry = read(*entries + 8 * static_cast<std::uint64_t>(i));
        if (!entry || !GatePointer(*entry)) {
            continue;
        }
        const auto state = read(*entry + kEntryState);
        const auto flags = read(*entry + kEntryFlags);
        const auto request = read(*entry + kEntryRequest);
        if (!state || static_cast<std::uint32_t>(*state) != 0 || !flags || (*flags & kEntryAsked) != kEntryAsked ||
            !request || *request != 0) {
            continue;
        }
        const auto name = read(*entry + kEntryName);
        out.push_back({*entry, name && *name >= 0x10000 ? GateString(read, *name).value_or("?") : std::string("?")});
    }
    return out;
}

// Says once per event when its lost entries stood so for kCastLostUs: then they are to go on with no actor.
class CastWatch {
public:
    bool Due(std::uint64_t event, bool lost, std::uint64_t now_us) {
        if (event != event_) {
            event_ = event;
            since_us_ = 0;
            done_ = false;
        }
        if (!lost || done_) {
            since_us_ = 0;
            return false;
        }
        if (since_us_ == 0 || now_us < since_us_) {
            since_us_ = now_us;
            return false;
        }
        done_ = now_us - since_us_ >= kCastLostUs;
        return done_;
    }
    void Reset() { *this = CastWatch{}; }

private:
    std::uint64_t event_ = 0;
    std::uint64_t since_us_ = 0;
    bool done_ = false;
};

// G1 (event ownership): the game's own membership test, read in main (build e0f3ccfaf50065ae).
// The component at [[actor + 0x270] + 0x88] is the game's EventMember M (older notes called it
// the performer); the one at + 0x90 is a separate EventPerformer P. The game's AI queries:
// - QueryEventMemberIsEventMemver (0x29f3770, and the same test inlined in the actors' own code,
//   for example 0x4b7690): L = [M + 0x18], false when 0. L holds kMemberSlots slots of
//   kMemberSlotSize bytes from L + 0x10; the actor is an event member when any slot has a pointer
//   at +0 that is not 0 AND bit 0 of the byte at +8.
// - QueryEventMemberIsEventMemberSomeReason (0x29f3580): any slot pointer that is not 0.
// - QueryEventMemberGetEventRequestState (0x29f3410): u32 [M + 0x28] (0 none, 1 asked, 3 busy).
// - QueryEventMemberIsEventPerformer (0x29f3980): bit 0 of u16 [P + 0x8c].
// So [M + 0x18] is the member's own record (one per actor while it is in events, one slot per
// live event), not "the event": two actors never share it at the same time.
// What a slot's pointer is, read in the offline run fable-g1-events (2026-11-17, Deku Tree, both
// games, offline/fable-g1-events.members.txt): the running event itself. In every event of the run
// (the ~1 s event after each scene load, A's death with the revival fairy and the event nested in
// it, the Ocarina take-out) our Link's slot pointer equalled the event manager's running event,
// and every other member (Navi, Saria's voice, the event/system actors) held that same pointer in
// its own slot. Flag bit 0 marks the members; the rest of the scene holds the pointer without it
// (scene areas, cameras, foliage 0x4; Link's sword, shield and Ocarina 0x2; butterflies 0x6), so
// "some reason" alone is not membership. Two actors are in the same event when a member slot of
// each holds the same pointer (InSameEvent).
inline constexpr std::uint64_t kMemberSlot = 0x88;          // M: the game's EventMember
inline constexpr std::uint64_t kEventPerformerSlot = 0x90;  // P: the game's EventPerformer
inline constexpr std::uint64_t kMemberRecord = 0x18;        // M: its record L; 0 when it has none
inline constexpr std::uint64_t kMemberState = 0x28;         // M: u32 request state
inline constexpr std::uint64_t kRecordSlots = 0x10;         // L: the first slot
inline constexpr std::uint64_t kMemberSlotSize = 0x38;
inline constexpr std::size_t kMemberSlots = 4;
inline constexpr std::uint64_t kSlotFlags = 0x8;            // slot: u8, bit 0 = a member of that event
inline constexpr std::uint64_t kPerformerBits = 0x8c;       // P: u16, bit 0 = an event performer now
// For the log only: the event base class keeps its live events in a ring of four here.
inline constexpr std::uint64_t kEventRing = 0x4e93080;
inline constexpr std::size_t kEventRingSize = 4;

struct MemberSlotRead {
    std::uint64_t pointer = 0;  // 0: the slot is free
    std::uint8_t flags = 0;
    bool Member() const { return pointer != 0 && (flags & 1) != 0; }
};

struct MemberRead {
    std::uint64_t member = 0;  // M; 0: the actor has none (or it could not be read)
    std::uint64_t record = 0;  // L; 0: in no event
    std::uint32_t state = 0;
    MemberSlotRead slots[kMemberSlots]{};
    // The game's IsEventMemver.
    bool Member() const {
        return std::any_of(std::begin(slots), std::end(slots), [](const MemberSlotRead& s) { return s.Member(); });
    }
    // The game's IsEventMemberSomeReason.
    bool SomeReason() const {
        return std::any_of(std::begin(slots), std::end(slots), [](const MemberSlotRead& s) { return s.pointer != 0; });
    }
};

// The actor's EventMember, read the game's way (no back-pointer test: the game makes none).
// A slot that cannot be read counts as free, so a bad pointer never makes a member.
inline MemberRead ReadMember(const ReadWord& read, std::uint64_t actor) {
    MemberRead out;
    if (actor == 0) {
        return out;
    }
    const auto parts = read(actor + kActorParts);
    const auto member = parts && *parts ? read(*parts + kMemberSlot) : std::nullopt;
    if (!member || *member == 0) {
        return out;
    }
    out.member = *member;
    if (const auto state = read(*member + kMemberState)) {
        out.state = static_cast<std::uint32_t>(*state);
    }
    const auto record = read(*member + kMemberRecord);
    if (!record || *record == 0) {
        return out;
    }
    out.record = *record;
    for (std::size_t i = 0; i < kMemberSlots; ++i) {
        const std::uint64_t at = *record + kRecordSlots + kMemberSlotSize * i;
        const auto pointer = read(at);
        const auto flags = read(at + kSlotFlags);
        if (!pointer || !flags) {
            continue;
        }
        out.slots[i].pointer = *pointer;
        out.slots[i].flags = static_cast<std::uint8_t>(*flags & 0xff);
    }
    return out;
}

// The game's IsEventMemver for one actor.
inline bool IsMember(const ReadWord& read, std::uint64_t actor) {
    return ReadMember(read, actor).Member();
}

// Whether two members are in the same event: a member slot (pointer AND flag bit 0) of each holds
// the same event pointer, in any of the four slots (an event nested in another uses the next one).
inline bool SameEvent(const MemberRead& a, const MemberRead& b) {
    for (const MemberSlotRead& x : a.slots) {
        if (!x.Member()) {
            continue;
        }
        for (const MemberSlotRead& y : b.slots) {
            if (y.Member() && y.pointer == x.pointer) {
                return true;
            }
        }
    }
    return false;
}

// Whether the actor is in our Link's event (link: our Link's ReadMember). nullopt: the actor has
// no EventMember at all (nothing to ask). Anything unreadable, or our Link in no event, is false:
// no claim.
inline std::optional<bool> InSameEvent(const ReadWord& read, std::uint64_t actor, const MemberRead& link) {
    const MemberRead m = ReadMember(read, actor);
    if (m.member == 0) {
        return std::nullopt;
    }
    return SameEvent(m, link);
}

// The actor's EventPerformer bits (u16 [P + 0x8c]; bit 0 = the game's IsEventPerformer);
// nullopt when the actor has no component there or it cannot be read. The game checks P's
// class first; we do not, so this is for the log, never for a decision.
inline std::optional<std::uint16_t> PerformerBits(const ReadWord& read, std::uint64_t actor) {
    if (actor == 0) {
        return std::nullopt;
    }
    const auto parts = read(actor + kActorParts);
    const auto performer = parts && *parts ? read(*parts + kEventPerformerSlot) : std::nullopt;
    if (!performer || *performer == 0) {
        return std::nullopt;
    }
    const auto word = read(*performer + kPerformerBits - 4);  // the aligned word that holds +0x8c
    if (!word) {
        return std::nullopt;
    }
    return static_cast<std::uint16_t>((*word >> 32) & 0xffff);
}

inline std::string Hex(std::uint64_t v) {
    static const char* const digits = "0123456789abcdef";
    std::string out;
    do {
        out.insert(out.begin(), digits[v & 0xf]);
        v >>= 4;
    } while (v != 0);
    return "0x" + out;
}

// For the log, one line that changes exactly when the actor's membership changes: its state,
// L and each used slot as "index:pointer/flags"; "no member" when the actor has no M.
inline std::string MemberText(const MemberRead& m) {
    if (m.member == 0) {
        return "no member";
    }
    std::string out = "state " + std::to_string(m.state) + " record " + Hex(m.record) + " slots";
    bool any = false;
    for (std::size_t i = 0; i < kMemberSlots; ++i) {
        if (m.slots[i].pointer == 0) {
            continue;
        }
        any = true;
        out += " " + std::to_string(i) + ":" + Hex(m.slots[i].pointer) + "/" + Hex(m.slots[i].flags);
    }
    return any ? out : out + " none";
}

// For the log, once per change (never read for a decision): the seven words of each used slot
// and the first four words its pointer leads to, so one run shows whether a slot's pointer is
// the event itself, or leads to it, and what else a slot keeps.
inline std::string MemberDump(const ReadWord& read, const MemberRead& m) {
    std::string out;
    for (std::size_t i = 0; i < kMemberSlots; ++i) {
        if (m.record == 0 || m.slots[i].pointer == 0) {
            continue;
        }
        const std::uint64_t at = m.record + kRecordSlots + kMemberSlotSize * i;
        out += (out.empty() ? "slot " : "; slot ") + std::to_string(i) + ":";
        for (std::uint64_t w = 0; w < kMemberSlotSize; w += 8) {
            const auto v = read(at + w);
            out += " " + (v ? Hex(*v) : std::string("?"));
        }
        out += " ->";
        for (std::uint64_t w = 0; w < 0x20; w += 8) {
            const auto v = read(m.slots[i].pointer + w);
            out += " " + (v ? Hex(*v) : std::string("?"));
        }
    }
    return out.empty() ? std::string("no slot used") : out;
}

// For the log: the event base class's ring of live events.
inline std::string EventRingText(const ReadWord& read, std::uint64_t main) {
    std::string out;
    for (std::size_t i = 0; i < kEventRingSize; ++i) {
        const auto v = read(main + kEventRing + 8 * i);
        out += (out.empty() ? "" : " ") + (v ? Hex(*v) : std::string("?"));
    }
    return out;
}

// log-spam-0140 (owner rc0130 game A: 416 "event: member" lines a game; 122 Area actors and 29
// Land_Kakariko_BuildingParts_A_43 each said with the same state and slot, once per actor): within one event, an actor
// whose name, state and used slots match one already said is left out of the log, counted, and the count said once at
// the event's end. Each actor's own change is still tracked by the caller (its last text), only the line is folded.
class MemberLogFold {
public:
    static constexpr std::size_t kMax = 160;  // kinds remembered in one event; past it nothing more is folded
    // What a line says apart from the actor's own address and record: its state and each used slot.
    static std::string Shape(const MemberRead& m) {
        if (m.member == 0) {
            return "no member";
        }
        std::string out = "state " + std::to_string(m.state);
        for (std::size_t i = 0; i < kMemberSlots; ++i) {
            if (m.slots[i].pointer != 0) {
                out += " " + std::to_string(i) + ":" + Hex(m.slots[i].pointer) + "/" + Hex(m.slots[i].flags);
            }
        }
        return out;
    }
    // True: one of this name and shape was already said in this event (its line is left out).
    bool Fold(const std::string& name, const MemberRead& m) {
        std::string key = name + " " + Shape(m);
        if (said_.contains(key)) {
            ++folded_;
            return true;
        }
        if (said_.size() < kMax) {
            said_.insert(std::move(key));
        }
        return false;
    }
    // The event is over: how many lines were left out in it; forgets it.
    std::size_t End() {
        const std::size_t n = folded_;
        folded_ = 0;
        said_.clear();
        return n;
    }

private:
    std::set<std::string> said_;
    std::size_t folded_ = 0;
};

} // namespace CoopEventMember
