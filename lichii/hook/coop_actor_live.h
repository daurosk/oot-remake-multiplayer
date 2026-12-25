// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// fix-crash-gohma-fight-update-0152: whether an actor address we kept is still that actor, before the game is given it.
// ActorLink::Set (main+0x2bc440) copies [actor+0x1b0] (the actor's record) and [actor+0x18] (its generation) into the
// link and refuses only an actor with no record yet or in state 7-11: the address of an actor already deleted (a
// real-Player copy, our Link or a boss from before a save load) puts whatever its memory holds now in the link. The next step that takes the link (main+0x37a9e0: a
// Target slot's, in every action update main+0xcb9c0) then reads [record+0x48] through it and crashes. The test is the
// game's own (main+0x37a9e0): the record names the actor (+0x40) with the actor's generation (+0x48), and the actor is
// not being deleted (+0x2c is not 7-11, main+0x37cca0).

#include <cstddef>
#include <cstdint>
#include <optional>

namespace CoopActorLive {

inline constexpr std::uint64_t kGeneration = 0x18;        // u32, -1 none
inline constexpr std::uint64_t kState = 0x2c;             // u32
inline constexpr std::uint64_t kRecord = 0x1b0;           // u64, 0: none given yet (Set then binds nothing)
inline constexpr std::uint64_t kRecordActor = 0x40;       // u64
inline constexpr std::uint64_t kRecordGeneration = 0x48;  // u32
inline constexpr std::uint32_t kDeletingFirst = 7, kDeletingLast = 11;

// `read(at, out, size) -> bool` (the guest's Read). False: no actor, not readable, going, or its record names another.
// An actor with no record yet passes: Set does nothing with it.
template <class Read>
bool Live(std::uint64_t actor, Read&& read) {
    if (actor == 0) return false;
    std::uint32_t generation = 0, state = 0;
    std::uint64_t record = 0;
    if (!read(actor + kGeneration, &generation, sizeof generation) || !read(actor + kState, &state, sizeof state) ||
        !read(actor + kRecord, &record, sizeof record)) {
        return false;
    }
    if (generation == 0xffffffffu || (state >= kDeletingFirst && state <= kDeletingLast)) return false;
    if (record == 0) return true;
    std::uint64_t named = 0;
    std::uint32_t held = 0;
    return read(record + kRecordActor, &named, sizeof named) && read(record + kRecordGeneration, &held, sizeof held) &&
           named == actor && held == generation;
}

// The same with a guest that has Read(at, out, size).
template <class Guest>
bool LiveIn(Guest& guest, std::uint64_t actor) {
    return Live(actor, [&guest](std::uint64_t at, auto* out, std::size_t size) { return guest.Read(at, out, size); });
}

// Which actor stands at an address: its record and generation, what the game's own links tell actors apart by. An actor
// that leaves the actor list asleep and comes back is the same one; another actor given its address is not.
struct Body {
    std::uint64_t record = 0;
    std::uint32_t generation = 0;
    bool operator==(const Body&) const = default;
};

// The body of the live actor at `actor`; nullopt when it is not live, or has no record yet.
template <class Read>
std::optional<Body> BodyOf(std::uint64_t actor, Read&& read) {
    Body b;
    if (!Live(actor, read) || !read(actor + kRecord, &b.record, sizeof b.record) || b.record == 0 ||
        !read(actor + kGeneration, &b.generation, sizeof b.generation)) {
        return std::nullopt;
    }
    return b;
}

}  // namespace CoopActorLive
