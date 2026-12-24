// Phantom Ganon's paintings (the ride phase of his fight), read from the game's code (build e0f3ccfa, main+X).
//
// His ride is a chain of his AI's: 'Run' (verb 40) with a request for the next painting, the jump out of it, his attack,
// then the way back into a painting ('disappear', verb 96). His MetaAI (main+0x2783200) works the requests off, one bit
// each in his native block (+0x2c). The next painting (bit 1) is picked only when no painting is busy. A painting told to
// take him in is busy until he sends it the disappear notification (bit 2: message 0x75f70001), which 'disappear' does
// about 37 frames after its start. Cut in between (made ours inside it, and his AI starts its chain from the top, or a
// hit), nobody sends it: the painting stays busy, the request stays open, and he is in 'Run' for good. A new choice of
// his AI only asks the same again.
//
// The way out is the game's own: ask for the notification he owes. The painting plays its end and the request goes on.
#pragma once

#include <cstdint>
#include <optional>
#include <string_view>

#include "coop_morpha_ride.h"

namespace CoopPhantomPainting {

inline constexpr std::string_view kPhantomGanon = "Enemy_DungeonBoss_PhantomGanon";
inline constexpr std::string_view kBlockName = "PhantomGanonCustomType";
inline constexpr std::uint64_t kRequests = 0x2c;         // one byte
inline constexpr std::uint8_t kNextPainting = 1u << 1;   // set when 'Run' starts, cleared when one is picked
inline constexpr std::uint8_t kSendDisappear = 1u << 2;  // his 'disappear' sets it (main+0x28fe410)

// His ride by the move he is in: into a painting (96), in it (40, asked with 'Run' and at times played as 'Wait'), out of
// it (4). By the move, not the animation: verb 103 plays 'Wait' too and is no ride.
constexpr bool RideVerb(std::int32_t verb) { return verb == 96 || verb == 40 || verb == 4; }

inline std::optional<std::uint64_t> Find(CoopPuppet::Guest& guest, std::uint64_t actor) {
    return CoopMorphaRide::Find(guest, actor, kBlockName);
}

// None when not read.
inline std::optional<bool> WaitsForPainting(CoopPuppet::Guest& guest, std::uint64_t block) {
    std::uint8_t requests = 0;
    if (!guest.Read(block + kRequests, &requests, sizeof requests)) {
        return std::nullopt;
    }
    return (requests & kNextPainting) != 0;
}

inline bool SendDisappear(CoopPuppet::Guest& guest, std::uint64_t block) {
    std::uint8_t requests = 0;
    if (!guest.Read(block + kRequests, &requests, sizeof requests)) {
        return false;
    }
    requests |= kSendDisappear;
    return guest.Write(block + kRequests, &requests, sizeof requests);
}

}  // namespace CoopPhantomPainting
