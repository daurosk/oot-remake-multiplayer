// SPDX-License-Identifier: GPL-3.0-or-later
// fix-king-dodongo-inhale-fx-0152: a copy's own animation effects and sounds.
//
// King Dodongo's inhale wind (ELink user Enemy_DungeonBoss_Dodongo, asset WindSuction_Loop) is started by the game
// itself when his animation slot enters 'Inhale' or 'Inhale_Loop' (an "action trigger" of the effect user). On another
// player's copy it never showed. What the game's code says (main of the lane1 exefs):
// - An actor's frame, when it is awake and near: main+0x2c1d740 first steps the animation (main+0x2afca0, called at
//   0x2c1e254), which clears bits 4, 5 and 7 of every slot's word +0xcc (0x2b0120: and with ~0xb0); then its AI runs
//   (0xcb9c0, called at 0x2c1e33c); then main+0x2c1fab0 calls 0x2a0540, whose 0x2a07a0 hands the slots to the effect and
//   sound users: 0x2a5750(link, AS controller, 0).
// - With 0 as its last argument 0x2a5750 takes only slots whose bit 5 is set ("a play was made": 0x73a79c, when the
//   animation's name changed). The AI's plays fall between the clear and that call. The Mover's play on a copy is made
//   between two frames, so the next frame clears its bit first: the users never hear of the new animation.
// - The other caller, 0x2a4600 (names compared, every 4th frame), is reached only on the far path (+0x464 bits 0-1).
// So right after the Mover's play the same call is made, with the bit still set, under the game's own conditions.
// Each later play feeds the next name, which is what ends a loop, as on the owner's screen.
#pragma once

#include <cstdint>
#include <optional>

#include "coop_puppet.h"

namespace CoopXlinkFeed {

inline constexpr std::uint64_t kFeedSlots = 0x2a5750;     // main+: (link, AS controller, 0 = only slots just played)
inline constexpr std::uint64_t kTable = 0x270;            // actor+: its component table
inline constexpr std::uint64_t kTableAs = 0x40;           // table+: then +0x18, +0x18 is the AS controller
inline constexpr std::uint64_t kAsStep = 0x18;
inline constexpr std::uint64_t kTableLink = 0x278;        // table+: what ties the animation to the xlink users
inline constexpr std::uint64_t kLinkFlags = 0x18;         // link+: u32
inline constexpr std::uint32_t kLinkHasSlots = 1u << 13;  // it feeds animation slots (tested at 0x2a0780)
inline constexpr std::uint32_t kLinkOff = 1u << 16;       // it does nothing (0x2a0578)
inline constexpr std::uint64_t kLinkXlink = 0x98;         // link+: the XLink component
inline constexpr std::uint64_t kXlinkStopped = 0xc8;      // XLink component+: u32, not 0 = stopped (0x2a0588)
inline constexpr std::uint64_t kRequests = 0x464;         // actor+: the OR of its requests
// The far path (bits 0-1: 0x2a4600 feeds there), the reduced one (0xc4) and 0x2c20f7c's own test (0x400).
inline constexpr std::uint32_t kNotFed = 0x3u | 0xc4u | 0x400u;
inline constexpr std::uint64_t kFlags4a8 = 0x4a8;         // actor+
inline constexpr std::uint32_t kBoneBound = 1u << 24;     // bound to another actor's bone: not fed (0x2c20f74)

// The game's own feed of `actor`'s animation slots to its effect and sound users, or nothing when the game itself
// would not make that call for it now (or something is not readable).
inline std::optional<CoopPuppet::Call> FeedCall(CoopPuppet::Guest& guest, std::uint64_t main, std::uint64_t actor) {
    const auto at = [&guest](std::uint64_t address) {
        std::uint64_t v = 0;
        return address != 0 && guest.Read(address, &v, sizeof v) ? v : std::uint64_t{0};
    };
    std::uint32_t requests = 0;
    std::uint32_t flags = 0;
    if (main == 0 || actor == 0 || !guest.Read(actor + kRequests, &requests, sizeof requests) ||
        (requests & kNotFed) != 0 || !guest.Read(actor + kFlags4a8, &flags, sizeof flags) || (flags & kBoneBound) != 0) {
        return std::nullopt;
    }
    const std::uint64_t table = at(actor + kTable);
    const std::uint64_t link = table != 0 ? at(table + kTableLink) : 0;
    const std::uint64_t as = table != 0 ? at(table + kTableAs) : 0;
    const std::uint64_t inner = as != 0 ? at(as + kAsStep) : 0;
    const std::uint64_t controller = inner != 0 ? at(inner + kAsStep) : 0;
    std::uint32_t link_flags = 0;
    if (link == 0 || controller == 0 || !guest.Read(link + kLinkFlags, &link_flags, sizeof link_flags) ||
        (link_flags & kLinkHasSlots) == 0 || (link_flags & kLinkOff) != 0) {
        return std::nullopt;
    }
    const std::uint64_t xlink = at(link + kLinkXlink);
    std::uint32_t stopped = 0;
    if (xlink == 0 || !guest.Read(xlink + kXlinkStopped, &stopped, sizeof stopped) || stopped != 0) {
        return std::nullopt;
    }
    CoopPuppet::Call c;
    c.function = main + kFeedSlots;
    c.x[0] = link;
    c.x[1] = controller;
    c.x[2] = 0;
    return c;
}

// The Mover's play waiting for its feed: noted with the play, taken once the play (and its frame) is made.
class AfterPlay {
public:
    // `aliased`: a townsperson whose own AI asks for its own name every frame (coop_npc_anim.h): left as it was.
    void Played(std::uint64_t actor, bool aliased) { actor_ = aliased ? 0 : actor; }
    void Drop() { actor_ = 0; }
    std::optional<CoopPuppet::Call> Take(CoopPuppet::Guest& guest, std::uint64_t main) {
        const std::uint64_t actor = actor_;
        actor_ = 0;
        if (actor == 0) {
            return std::nullopt;
        }
        auto call = FeedCall(guest, main, actor);
        if (call) {
            ++fed_;
        } else {
            ++not_fed_;
        }
        return call;
    }
    std::uint64_t Fed() const { return fed_; }
    std::uint64_t NotFed() const { return not_fed_; }

private:
    std::uint64_t actor_ = 0;
    std::uint64_t fed_ = 0;
    std::uint64_t not_fed_ = 0;
};

} // namespace CoopXlinkFeed
