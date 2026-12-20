// SPDX-License-Identifier: GPL-3.0-or-later
//
// build-epona-seat-ride-verb-b0-0144 (design-epona-seat-ride-verb-0144 phase B0): a READ-ONLY probe of what the game's
// own ride needs on a Player, for the design's Q1 (which verb the real Player holds through a whole ride) and Q2 (when
// its link work+0x6d8 turns valid, and whether a copy standing beside its horse copy ever has it). Only with
// LICHII_COOP_HORSE_SEAT on: the rider's own game logs 'coop: ride: probe ours: ...' (coop_ride.cpp, ProbeOurs) and the
// watcher's game adds the same fields to its 'horse seat:' lines (coop_puppet.cpp, HorseRideCall). No call into the
// game, no write, no new wire field. Pure: the reads go through a callable (address, out, size) -> bool.
//
// Reads (Player work = [[actor+0x270]+0x358]):
//   main verb   = s32 [[actor+0x270]+0x188] + 0x54 (the BSA's action slot 0, as CopyMainVerb / ActionVerbAt(bsa, 0))
//   link 6d8 id = u32 work+0x6d8+0x10 (-1: empty; the link the Ride node 0x27f6760 reads)
//   link 710 id = u32 work+0x710+0x10 (the Player node 0x28050b0's link)
//   flag b0     = u32 work+0xe58 bit 0 (set by the three riding nodes themselves)
//   rider state = u32 [[actor+0x270]+0x3a8]+0x38 (1: riding)

#pragma once

#include <cstdint>
#include <cstdio>
#include <optional>
#include <string>

namespace CoopRideProbe {

inline constexpr std::uint64_t kActorComponents = 0x270;  // CoopBossNative::addr::kActorComponents (pinned in tests)
inline constexpr std::uint64_t kComponentBsa = 0x188;     // CoopBossNative::addr::kComponentBsa
inline constexpr std::uint64_t kBsaActionVerbs = 0x54;    // CoopBossNative::addr::kBsaActionVerbs, slot 0 = main
inline constexpr std::uint64_t kComponentWork = 0x358;    // CoopDbnoBody kComponentWork, the Player's work
inline constexpr std::uint64_t kComponentRider = 0x3a8;   // CoopLiftPlayer::seat::kComponentRider
inline constexpr std::uint64_t kRiderState = 0x38;        // CoopLiftPlayer::seat::kRiderState
inline constexpr std::uint64_t kLinkA = 0x6d8;            // the Ride node's link (design section 2)
inline constexpr std::uint64_t kLinkB = 0x710;            // the Player node's link
inline constexpr std::uint64_t kLinkId = 0x10;            // a link's id, u32
inline constexpr std::uint64_t kFlags = 0xe58;            // u32, bit 0 = riding (riding nodes only)
inline constexpr std::uint32_t kNoId = 0xffffffffu;

inline constexpr float kNearM = 6.0f;  // ours: logged while an Animal_Epona_Adult is this close, or we ride
inline constexpr int kOursEvery = 60;  // ours: a line at least this often while near or riding
inline constexpr int kWaitEvery = 30;  // watcher: a wait line every this many frames of the ground-first wait

// The five values, each unset when its read failed.
struct ProbeValues {
    std::optional<std::int32_t> verb;
    std::optional<std::uint32_t> link_a;
    std::optional<std::uint32_t> link_b;
    std::optional<std::uint32_t> flags;
    std::optional<std::uint32_t> rider_state;
    bool operator==(const ProbeValues&) const = default;
};

// Reads only (read(address, out, size) -> bool); an actor of 0 or an unread table reads nothing.
template <class Read>
ProbeValues ReadValues(Read&& read, std::uint64_t actor) {
    ProbeValues v;
    auto get = [&read](std::uint64_t at, auto& out) { return at >= 0x1000 && read(at, &out, sizeof out); };
    std::uint64_t table = 0;
    if (actor == 0 || !get(actor + kActorComponents, table) || table == 0) return v;
    if (std::uint64_t bsa = 0; get(table + kComponentBsa, bsa) && bsa != 0) {
        if (std::int32_t x = 0; get(bsa + kBsaActionVerbs, x)) v.verb = x;
    }
    if (std::uint64_t work = 0; get(table + kComponentWork, work) && work != 0) {
        if (std::uint32_t x = 0; get(work + kLinkA + kLinkId, x)) v.link_a = x;
        if (std::uint32_t x = 0; get(work + kLinkB + kLinkId, x)) v.link_b = x;
        if (std::uint32_t x = 0; get(work + kFlags, x)) v.flags = x;
    }
    if (std::uint64_t rider = 0; get(table + kComponentRider, rider) && rider != 0) {
        if (std::uint32_t x = 0; get(rider + kRiderState, x)) v.rider_state = x;
    }
    return v;
}

// A link id: '?' unread, '-1' empty, else hex.
inline std::string Id(const std::optional<std::uint32_t>& id) {
    if (!id) return "?";
    if (*id == kNoId) return "-1";
    char buf[16];
    std::snprintf(buf, sizeof buf, "0x%x", static_cast<unsigned>(*id));
    return buf;
}

inline std::string Num(const std::optional<std::int64_t>& n) { return n ? std::to_string(*n) : std::string("?"); }

// ", link 6d8 id X, link 710 id Y, flag b0 Z" (added to the watcher's seat and ride-call lines).
inline std::string LinkFields(const ProbeValues& v) {
    return ", link 6d8 id " + Id(v.link_a) + ", link 710 id " + Id(v.link_b) + ", flag b0 " +
           (v.flags ? std::to_string(*v.flags & 1u) : std::string("?"));
}

// "main verb V, link 6d8 id X, link 710 id Y, flag b0 Z"
inline std::string Fields(const ProbeValues& v) {
    return "main verb " + Num(v.verb ? std::optional<std::int64_t>(*v.verb) : std::nullopt) + LinkFields(v);
}

// The rider's own game, after 'coop: ride: ': horse_m is the nearest Animal_Epona_Adult (not a copy), none: no horse.
inline std::string OursLine(const ProbeValues& v, const std::optional<float>& horse_m) {
    char m[24] = "none";
    if (horse_m) std::snprintf(m, sizeof m, "%.1f m", static_cast<double>(*horse_m));
    return "probe ours: " + Fields(v) + ", rider state " +
           Num(v.rider_state ? std::optional<std::int64_t>(*v.rider_state) : std::nullopt) + ", horse " + m;
}

// The watcher's game: its copy in the ground-first wait (who = "P<n>").
inline std::string WaitLine(const std::string& who, const ProbeValues& v) {
    return "horse seat: " + who + "'s copy waits beside their horse copy: " + Fields(v);
}

// The rider's own game: a line when any value changed, else at least every kOursEvery frames, only while active (a
// horse within kNearM or we ride), at most one a frame. Not active: nothing said, and the next active frame says.
class OursGate {
public:
    bool Due(std::uint64_t frame, bool active, const ProbeValues& v) {
        if (!active) {
            have_ = false;
            return false;
        }
        if (have_ && frame == said_) return false;
        const bool due = !have_ || !(v == last_) || frame - said_ >= static_cast<std::uint64_t>(kOursEvery);
        if (due) {
            have_ = true;
            last_ = v;
            said_ = frame;
        }
        return due;
    }

private:
    bool have_ = false;
    ProbeValues last_{};
    std::uint64_t said_ = 0;
};

}  // namespace CoopRideProbe
