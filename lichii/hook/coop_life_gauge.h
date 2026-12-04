// SPDX-License-Identifier: GPL-3.0-or-later
//
// Row 238 (hearts-238-01112-2; on unless LICHII_COOP_LIFE_GAUGE=0): the hearts and the magic bar on our HUD show what
// co-op wrote into life, max life or magic, as they do for the game's own changes.
//
// The heart gauge (and the magic gauge beside it) keep their own copy of Life and MaxLife: +1876 life, +1880 the shown
// max (float), +1884 the max. They take PlayerStatus.Life / MaxLife in only when the game's own refresh runs
// (main+0x33bc100 for the hearts, main+0x33be680 for magic). The game's refresh action (main+0x28625d0, a virtual)
// finds the HUD by its hash (main+0x837240 on the registry at main+0x4c7e098, hash 0x5c7f1c3c) and calls both. The
// game's own life methods on the game data object (main+0x33a84f0 / 0x33a8630 / 0x33a8760: a set of life, a heart
// container, a refill) send the change to Link's Life component and mark the gauges dirty (+0x3b49 grow, +0x3b4a at
// once) for that refresh. A value co-op writes (the join snapshot, another player's container, a lowering hold, a save
// load window's revert, a reset) goes through the flag setter or Link's component and skips both, so the HUD kept the
// old count (run hs-join-hearts-238 20261123-051052: B's MaxLife and Link at 16, B's HUD still 5 containers).
//
// So after such a write this asks the game's own refresh once, a moment later (after the setter's queue and Link's
// component write-back have landed), on the game's thread through the callers (CoopCallerOrders::kLifeGauge), in play
// only. It logs the gauge's own max before and after (the proof's check). The Runner writes nothing in the gauges
// itself; only FormGauge below does, while an enemy form is on (design-form-damage D1).
//
// design-magic-flash (owner 12-04: "player 2 magic bar flashes rapidly after host spent magic"): the game's action is
// two halves. The start half (main+0x28625d0) runs the two refreshes above; the magic one (main+0x33be680) takes
// nothing in: it zeroes the gauge's timer (+168) and sets bit 3 of its state byte (+181), a timed mode. The update half
// (main+0x2862630) runs every frame after: the hearts step (main+0x33bc220), and in a frame where that returns true the
// magic step (main+0x33be6a0), which alone clears bit 3 again; when it returns true the action ends. Row 238 ran the
// start half only, so the magic gauge stayed in that mode for the life of the HUD. The Runner below runs the action
// whole, in the game's own order (c_232.cpp f_71028625d0 / f_7102862630, c_296.cpp f_71033be680 / f_71033be6a0).
// No emulator or Hookshot code here: standard C++ only (tests/lichii/life_gauge_test.cpp).
#pragma once

#include <cstdint>
#include <mutex>
#include <optional>

namespace CoopLifeGauge {

namespace addr {  // main offsets (dump addresses minus 0x7100000000), and the HUD's own fields
inline constexpr std::uint64_t kHudRegistry = 0x4c7e098;   // pointer to the registry object (*it is the lookup's x0)
inline constexpr std::uint64_t kFindByHash = 0x837240;     // (registry, hash) -> the HUD object or 0
inline constexpr std::uint32_t kHudHash = 0x5c7f1c3c;      // the HUD that holds both gauges
inline constexpr std::uint64_t kHudHearts = 792;           // the heart gauge in it (0: none)
inline constexpr std::uint64_t kHudMagic = 800;            // the magic gauge in it (0: none)
inline constexpr std::uint64_t kHeartsRefresh = 0x33bc100; // (gauge): takes Life / MaxLife in
inline constexpr std::uint64_t kMagicRefresh = 0x33be680;  // (gauge): start of the magic gauge's timed mode
inline constexpr std::uint64_t kHeartsStep = 0x33bc220;    // (gauge) -> bit 0: the hearts' part of the action ended
inline constexpr std::uint64_t kMagicStep = 0x33be6a0;     // (gauge) -> bit 0: the timed mode ended
inline constexpr std::uint64_t kMagicState = 181;          // u8 on the magic gauge: bit 3 = the timed mode (read only)
inline constexpr std::uint64_t kMagicTimer = 168;          // float on the magic gauge: the mode's timer (read only)
inline constexpr std::uint64_t kGaugeLife = 1876;          // s32
inline constexpr std::uint64_t kGaugeShownMax = 1880;      // float
inline constexpr std::uint64_t kGaugeMax = 1884;           // s32
inline constexpr std::uint64_t kGaugeShownLife = 1872;     // float
inline constexpr std::uint64_t kGaugeFlags = 1920;         // u16
}  // namespace addr

// The flags whose change the gauges show: PlayerStatus.MaxLife, Life, MPMax, MP.
inline constexpr std::uint32_t kMaxLife = 0xfbe01da1u, kLife = 0x31ab5580u, kMPMax = 0x12d63a97u,
                               kMP = 0x76b18200u;
inline constexpr bool Shown(std::uint32_t hash) {
    return hash == kMaxLife || hash == kLife || hash == kMPMax || hash == kMP;
}

// The setter's queue and Link's component write-back take a frame or more: the refresh waits this long after the
// last write.
inline constexpr std::uint64_t kDelayMs = 300;
// While MaxLife and our Link's own max still differ (one has not caught up), it waits at most this long after the
// first write it is asked for; writes coming without end never hold it off longer either.
inline constexpr std::uint64_t kMostWaitMs = 2000;

// When to ask the refresh. Any thread.
class Refresher {
public:
    // A co-op write of life, max life or magic (the flag or Link's component).
    void Want(std::uint64_t now_ms) {
        std::lock_guard lock(mutex_);
        if (due_ms_ == 0) first_ms_ = now_ms;
        due_ms_ = now_ms + kDelayMs;
        if (due_ms_ > first_ms_ + kMostWaitMs) due_ms_ = first_ms_ + kMostWaitMs;
    }
    // Link is in play (a scene loaded, our Link there). Off play the refresh waits.
    void SetInPlay(bool in_play) {
        std::lock_guard lock(mutex_);
        in_play_ = in_play;
    }
    // Whether MaxLife and our Link's own max agree (or one is not known): the session's frame says.
    void SetSettled(bool settled) {
        std::lock_guard lock(mutex_);
        settled_ = settled;
    }
    bool InPlay() {
        std::lock_guard lock(mutex_);
        return in_play_;
    }
    // True once when the refresh is to be asked now.
    bool Due(std::uint64_t now_ms) {
        std::lock_guard lock(mutex_);
        if (!in_play_ || due_ms_ == 0 || now_ms < due_ms_) return false;
        if (!settled_ && now_ms < first_ms_ + kMostWaitMs) return false;
        due_ms_ = 0;
        return true;
    }

private:
    std::mutex mutex_;
    std::uint64_t due_ms_ = 0;    // 0: nothing wanted
    std::uint64_t first_ms_ = 0;  // the first write since the last refresh
    bool in_play_ = false;
    bool settled_ = true;
};

// The game's refresh action run whole (design-magic-flash phase 1), one step of the caller at a time. Pure: the
// caller makes the game calls it names and hands back what they return. Each game frame, in play:
//   a refresh wanted (Due) -> the start half: find the HUD, hearts refresh, magic refresh (when there is a magic gauge);
//   then, from the next frame on, the update half: find the HUD, hearts step, and when that returns true the magic step
//   in the same frame; when that returns true (or there is no magic gauge) the action ended.
// The HUD and both gauges are looked up again every frame and only compared with the start's (never called through a
// kept pointer): one changed or gone (a scene load, a warp) ends it without a call. A new want while stepping runs the
// start half again, then steps on. Off play it waits. A frame whose calls ran out in the start half starts it again.
class Runner {
public:
    enum class Call : std::uint8_t { kNone, kFind, kHeartsStart, kMagicStart, kHeartsStep, kMagicStep };
    enum class Event : std::uint8_t { kNone, kStarted, kEnded, kNoGauge, kDropped, kCapped };
    // Stepping frames at most after a start (the game's own timer ends the magic step; this guards a hearts step that
    // never ends).
    static constexpr int kMostStepFrames = 1800;

    // The first ask of a game frame. due: Refresher::Due said a refresh now.
    Call Frame(bool due, bool in_play) {
        if (open_ && starting_) start_again_ = true;  // the last frame's calls ran out in the start half
        open_ = false;
        event_ = Event::kNone;
        if (due) start_again_ = true;
        if (!in_play) return Call::kNone;
        if (start_again_) {
            start_again_ = false;
            starting_ = true;
        } else if (stepping_) {
            starting_ = false;
        } else {
            return Call::kNone;
        }
        open_ = true;
        return cur_ = Call::kFind;
    }
    // After kFind: the HUD (0: none) and its heart and magic gauges, read this frame.
    Call Found(std::uint64_t hud, std::uint64_t hearts, std::uint64_t magic) {
        if (starting_) {
            if (hud == 0 || hearts == 0) return Stop(Event::kNoGauge);
            hud_ = hud;
            hearts_ = hearts;
            magic_ = magic;
            return cur_ = Call::kHeartsStart;
        }
        if (hud == 0 || hud != hud_ || hearts != hearts_ || magic != magic_) return Stop(Event::kDropped);
        if (++step_frames_ > kMostStepFrames) return Stop(Event::kCapped);
        ++hearts_frames_;
        return cur_ = Call::kHeartsStep;
    }
    // A gauge call returned (x0).
    Call Returned(std::uint64_t result) {
        const bool done = (result & 1) != 0;
        switch (cur_) {
        case Call::kHeartsStart:
            if (magic_ != 0) return cur_ = Call::kMagicStart;
            [[fallthrough]];
        case Call::kMagicStart:  // the start half done: the update half from the next frame on
            stepping_ = true;
            starting_ = false;
            step_frames_ = hearts_frames_ = magic_frames_ = 0;
            event_ = Event::kStarted;
            return Close();
        case Call::kHeartsStep:
            if (!done) return Close();
            if (magic_ == 0) return Stop(Event::kEnded);
            ++magic_frames_;
            return cur_ = Call::kMagicStep;
        case Call::kMagicStep:
            return done ? Stop(Event::kEnded) : Close();
        default:
            return Close();
        }
    }
    // What the last Found/Returned did, for the log (kStarted: the start half just ran).
    Event TakeEvent() {
        const Event e = event_;
        event_ = Event::kNone;
        return e;
    }
    bool Idle() const { return !stepping_ && !starting_ && !start_again_; }
    Call Asked() const { return cur_; }  // the call last asked (its result comes next)
    std::uint64_t Hearts() const { return hearts_; }  // the gauges of this frame's calls
    std::uint64_t Magic() const { return magic_; }
    int HeartsFrames() const { return hearts_frames_; }
    int MagicFrames() const { return magic_frames_; }

private:
    Call Close() {
        open_ = false;
        return cur_ = Call::kNone;
    }
    Call Stop(Event e) {
        stepping_ = starting_ = false;
        event_ = e;
        return Close();
    }

    Call cur_ = Call::kNone;  // the call just asked
    bool open_ = false;       // this frame's chain has not ended yet
    bool starting_ = false;   // this frame runs the start half
    bool start_again_ = false;
    bool stepping_ = false;   // the update half runs each frame
    std::uint64_t hud_ = 0, hearts_ = 0, magic_ = 0;
    int step_frames_ = 0, hearts_frames_ = 0, magic_frames_ = 0;
    Event event_ = Event::kNone;
};

// design-form-damage D1 step 4 (D15): while an enemy form is on, the heart gauge shows the FORM's life and max. The
// gauge keeps its own words and draws from them; the game's refresh (main+0x33bc100, dump c_296.cpp f_71033bc100) is
// the only thing that takes Link's PlayerStatus Life / MaxLife in. Its at-once path (L_71033bc204) writes: flags +1920
// = (flags & ~0x30) | 0x21, life +1876, shown life +1872 = (float)life, max +1884, shown max +1880 = (float)max. FormGauge
// writes exactly those words with the form's pair, whenever the gauge's life or max differs from it (a form just
// started, a hit, or the game's own refresh ran: a heart pickup, our row-238 refresher), on the game thread inside the
// life gauge caller (coop_hook.cpp AddLifeGaugeCaller), after the frame's HUD lookup, never through a kept pointer.
// PlayerStatus and Link's Life are never written. When the form ends the game's refresh is asked once (Link's back).
struct FormPair {
    std::int32_t life = 0;
    std::int32_t max = 0;
    bool operator==(const FormPair&) const = default;
};
struct GaugeWords {
    std::int32_t life = 0;       // +1876
    float shown_life = 0.0f;     // +1872
    float shown_max = 0.0f;      // +1880
    std::int32_t max = 0;        // +1884
    std::uint16_t flags = 0;     // +1920
};
inline constexpr std::uint16_t kRefreshClears = 0x30, kRefreshSets = 0x21;  // f_71033bc100's flag writes
// The words to write over `now` for the form's pair; none when the gauge already shows it.
inline std::optional<GaugeWords> FormWords(const GaugeWords& now, FormPair form) {
    if (now.life == form.life && now.max == form.max) return std::nullopt;
    GaugeWords w;
    w.life = form.life;
    w.shown_life = static_cast<float>(form.life);
    w.max = form.max;
    w.shown_max = static_cast<float>(form.max);
    w.flags = static_cast<std::uint16_t>((now.flags & ~kRefreshClears) | kRefreshSets);
    return w;
}
// The forms caller sets the pair each frame (none: no form); the life gauge caller takes it. Any thread.
class FormGauge {
public:
    // True when the form just ended: the caller asks the game's refresh once (TheRefresher().Want).
    bool Set(std::optional<FormPair> pair) {
        std::lock_guard lock(mutex_);
        const bool ended = pair_.has_value() && !pair.has_value();
        pair_ = pair;
        return ended;
    }
    std::optional<FormPair> Pair() {
        std::lock_guard lock(mutex_);
        return pair_;
    }

private:
    std::mutex mutex_;
    std::optional<FormPair> pair_;
};

inline FormGauge& TheFormGauge() {
    static FormGauge gauge;
    return gauge;
}

inline Refresher& TheRefresher() {
    static Refresher refresher;
    return refresher;
}

}  // namespace CoopLifeGauge
