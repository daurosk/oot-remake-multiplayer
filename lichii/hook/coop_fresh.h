// SPDX-License-Identifier: GPL-3.0-or-later
// When a reading one thread left for another is too old to use (hud-fresh-0121).
//
// The hook's frame (markers, map view, our own scene) and the party HUD's blocks are written once a present and read
// on the game's own thread. They used to be dropped once a second old by the wall clock alone. A game that runs one
// frame a second or slower (a slow PC, a long hitch, the play-test bridge stepping frames: testkit-0120's kit-in-play
// shots, about 1.5 s a frame, had no party HUD and no name tags) then read every frame's reading as stale and hid them,
// although nothing newer could exist. Now a reading is stale only when it is old by the wall clock AND that many
// presents went by without a new one: a load or a menu (presents go on, the reading stops) still drops it as before,
// a slow game keeps its last one. Header only, standard C++ only, so the tests build it.
#pragma once

#include <atomic>
#include <cstdint>

namespace CoopFresh {

// Presents so far: ticked once a present by the hook's OnFrame (CoopHook, every host, solo too).
inline std::atomic<std::uint64_t> g_presents{0};
inline void Present() { g_presents.fetch_add(1, std::memory_order_relaxed); }
inline std::uint64_t Presents() { return g_presents.load(std::memory_order_relaxed); }

// A reading written once a present: two presents without a new one is a present that left it out.
inline constexpr std::uint64_t kStalePresents = 2;

// A reading `age_ms` old by the wall clock, written at present `made_at`, read at present `now`: stale only when it
// is at least `max_ms` old AND at least `max_presents` presents older than now.
inline constexpr bool Stale(std::uint64_t age_ms, std::uint64_t max_ms, std::uint64_t made_at, std::uint64_t now,
                            std::uint64_t max_presents = kStalePresents) {
    return age_ms >= max_ms && now > made_at && now - made_at >= max_presents;
}

// Row 394 (owner rc4: name tags, markers and the typing mark blinked all through play; game-out-A: 104 'camera lost,
// markers off' / 'camera found' with 4 scene loads, beside 'frame work took over 25 ms ... the slowest 250-300 ms'
// every 5 s): a reading another thread hands over with a serial of its own (the renderer's camera: its frame
// counter), judged by Stale. It counts from the present a new serial was first seen at, so a hitch (no presents, or
// the first present after it) keeps it; only presents going on with no new serial (a menu, a load: the scene is no
// longer drawn) drop it. One per reader; the reader's thread only.
class Serial {
public:
    bool Stale(std::uint64_t serial, std::uint64_t age_ms, std::uint64_t max_ms, std::uint64_t now,
               std::uint64_t max_presents = kStalePresents) {
        if (!seen_ || serial != serial_) {
            seen_ = true;
            serial_ = serial;
            made_at_ = now;
        }
        return CoopFresh::Stale(age_ms, max_ms, made_at_, now, max_presents);
    }

private:
    bool seen_ = false;
    std::uint64_t serial_ = 0;
    std::uint64_t made_at_ = 0;
};

// When a walk last saw something of our own Link (run NEXT268: his address was dropped by the wall clock alone, so in the
// first frame after the game stood still he was no fighter, and the boss's larva went to the other player for good).
// Walks are not made every present: half a second of presents without a new one. Any thread; never set: stale.
inline constexpr std::uint64_t kWalkPresents = 30;
class Stamp {
public:
    void Set(std::uint64_t now) {
        present_.store(Presents(), std::memory_order_relaxed);
        at_.store(now == 0 ? 1 : now, std::memory_order_release);
    }
    // `now` and `max` in the unit Set was given.
    bool Old(std::uint64_t now, std::uint64_t max) const {
        const std::uint64_t at = at_.load(std::memory_order_acquire);
        return at == 0 || Stale(now > at ? now - at : 0, max, present_.load(std::memory_order_relaxed), Presents(),
                                kWalkPresents);
    }

private:
    std::atomic<std::uint64_t> at_{0}, present_{0};
};

}  // namespace CoopFresh
