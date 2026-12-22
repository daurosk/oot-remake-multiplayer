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
// itself; only FormGauge below does, while an enemy form is on (design-form-damage D1). (design-fix-496: the heart
// gauge's own per-frame update main+0x17de20 takes Life / MaxLife in too; see FormGauge.)
//
// design-magic-flash (owner 12-04: "player 2 magic bar flashes rapidly after host spent magic"): the game's action is
// two halves. The start half (main+0x28625d0) runs the two refreshes above; the magic one (main+0x33be680) takes
// nothing in: it zeroes the gauge's timer (+168) and sets bit 3 of its state byte (+181), a timed mode. The update half
// (main+0x2862630) runs every frame after: the hearts step (main+0x33bc220), and in a frame where that returns true the
// magic step (main+0x33be6a0), which alone clears bit 3 again; when it returns true the action ends. Row 238 ran the
// start half only, so the magic gauge stayed in that mode for the life of the HUD. The Runner below runs the action
// whole, in the game's own order (c_232.cpp f_71028625d0 / f_7102862630, c_296.cpp f_71033be680 / f_71033be6a0).
// owner5b U5 (owner 12-08: "magic meter missing part blinks rapidly"): the magic half (its timed mode) runs only when
// co-op wrote a magic flag (MP, MPMax). The magic refresh takes nothing in, so a write of life or max life (a join
// snapshot, another player's container, a form's end) has no reason to put the magic gauge in that mode; the game's
// own magic changes (a spell, a jar) never come here at all.
// No emulator or Hookshot code here: standard C++ only (tests/lichii/life_gauge_test.cpp).
#pragma once

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <deque>
#include <mutex>
#include <optional>
#include <string>
#include <utility>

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
inline constexpr std::uint64_t kGaugeContainerTimer = 1916;  // float: the container change timer (read only)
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
    // A co-op write of life, max life or magic (the flag or Link's component). hash: the flag written (0: Link's
    // component or the form gauge's end, hearts only); a magic flag (MP, MPMax) also asks the magic gauge's half.
    void Want(std::uint64_t now_ms, std::uint32_t hash = 0) {
        std::lock_guard lock(mutex_);
        if (IsMagic(hash)) magic_hash_ = hash;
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
        due_magic_ = std::exchange(magic_hash_, 0u);
        return true;
    }
    // owner5b U5 (symptom 7): the magic flag (MP or MPMax) whose co-op write is in the refresh Due last said yes to;
    // 0: none (life or max life only: the magic gauge is left alone, see Runner::Frame).
    std::uint32_t DueMagic() {
        std::lock_guard lock(mutex_);
        return due_magic_;
    }

private:
    static constexpr bool IsMagic(std::uint32_t hash) { return hash == kMP || hash == kMPMax; }
    std::mutex mutex_;
    std::uint32_t magic_hash_ = 0;  // a magic flag written since the last refresh (0: none)
    std::uint32_t due_magic_ = 0;   // the one Due handed on
    std::uint64_t due_ms_ = 0;    // 0: nothing wanted
    std::uint64_t first_ms_ = 0;  // the first write since the last refresh
    bool in_play_ = false;
    bool settled_ = true;
};

// owner5b U5 (symptom 7, NOT proven: which game blinked and why): our own magic as the game data holds it (MP of MPMax),
// read by the session frame; read only. Each change is a line (the first kChangeLines), then only a bounce: at least
// kBounceChanges changes within one second (a value two writers fight over draws as a blinking bar), said at most once
// a second, kBounceLines times. The next owner log says whether the value moved under the blink.
class MagicWatch {
public:
    static constexpr int kChangeLines = 12;
    static constexpr std::size_t kBounceChanges = 4;
    static constexpr int kBounceLines = 20;
    // A reading; the line to log (without the "coop: " start), if any.
    std::optional<std::string> See(std::int32_t mp, std::int32_t max, std::uint64_t now_ms) {
        if (!seen_) {
            seen_ = true;
            mp_ = mp;
            max_ = max;
            return "magic: MP " + std::to_string(mp) + " of " + std::to_string(max) + " (first reading)";
        }
        if (mp == mp_ && max == max_) return std::nullopt;
        const std::string what = "MP " + std::to_string(mp_) + " of " + std::to_string(max_) + " -> " +
                                 std::to_string(mp) + " of " + std::to_string(max);
        mp_ = mp;
        max_ = max;
        ++changes_;
        times_.push_back(now_ms);
        while (!times_.empty() && now_ms - times_.front() >= 1000) times_.pop_front();
        if (times_.size() >= kBounceChanges && bounce_lines_ < kBounceLines &&
            (last_bounce_ms_ == 0 || now_ms - last_bounce_ms_ >= 1000)) {
            ++bounce_lines_;
            last_bounce_ms_ = now_ms;
            return "magic: BOUNCING: " + std::to_string(times_.size()) + " changes in 1 s (" + what + "; change " +
                   std::to_string(changes_) + ")";
        }
        if (change_lines_ < kChangeLines) {
            ++change_lines_;
            return "magic: " + what + " (change " + std::to_string(changes_) + ")";
        }
        return std::nullopt;
    }

private:
    bool seen_ = false;
    std::int32_t mp_ = 0, max_ = 0;
    int changes_ = 0, change_lines_ = 0, bounce_lines_ = 0;
    std::uint64_t last_bounce_ms_ = 0;
    std::deque<std::uint64_t> times_;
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

    // The first ask of a game frame. due: Refresher::Due said a refresh now; magic: that refresh is for a magic flag
    // too (Refresher::DueMagic), so it runs the magic gauge's half. A run that started the magic half keeps it until
    // it ends (only the magic step ends the timed mode the magic start switched on).
    Call Frame(bool due, bool in_play, bool magic = true) {
        if (open_ && starting_) start_again_ = true;  // the last frame's calls ran out in the start half
        open_ = false;
        event_ = Event::kNone;
        if (due) {
            start_again_ = true;
            want_magic_ = want_magic_ || magic;
        }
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
            use_magic_ = use_magic_ || std::exchange(want_magic_, false);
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
            if (UsesMagic()) return cur_ = Call::kMagicStart;
            [[fallthrough]];
        case Call::kMagicStart:  // the start half done: the update half from the next frame on
            stepping_ = true;
            starting_ = false;
            step_frames_ = hearts_frames_ = magic_frames_ = 0;
            event_ = Event::kStarted;
            return Close();
        case Call::kHeartsStep:
            if (!done) return Close();
            if (!UsesMagic()) return Stop(Event::kEnded);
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
    bool UsesMagic() const { return use_magic_ && magic_ != 0; }  // this run calls the magic gauge
    int HeartsFrames() const { return hearts_frames_; }
    int MagicFrames() const { return magic_frames_; }

private:
    Call Close() {
        open_ = false;
        return cur_ = Call::kNone;
    }
    Call Stop(Event e) {
        stepping_ = starting_ = use_magic_ = false;
        event_ = e;
        return Close();
    }

    Call cur_ = Call::kNone;  // the call just asked
    bool open_ = false;       // this frame's chain has not ended yet
    bool starting_ = false;   // this frame runs the start half
    bool start_again_ = false;
    bool stepping_ = false;   // the update half runs each frame
    bool want_magic_ = false; // a due refresh for a magic flag, not started yet
    bool use_magic_ = false;  // this run has the magic half (until it ends)
    std::uint64_t hud_ = 0, hearts_ = 0, magic_ = 0;
    int step_frames_ = 0, hearts_frames_ = 0, magic_frames_ = 0;
    Event event_ = Event::kNone;
};

// design-form-damage D1 step 4, made whole by design-fix-496 G1-G3 (row 496): while an enemy form is on, the heart gauge
// shows the FORM's life and max. The gauge keeps its own words and draws from them; it takes PlayerStatus Life /
// MaxLife in at its own per-frame update (main+0x17de20, dump c_008.cpp f_710017de20: whenever the pair differs from its
// words it writes them in and drains or refills the shown life) and at the refresh (main+0x33bc100, c_296.cpp
// f_71033bc100). (design-form-damage D15, "the refresh is the only intake", was wrong: superseded by design-fix-496.)
// Patch 0074 (hos_coop_gauge_intake.h, event 17) hands that pair to the module where the gauge has just read it;
// FormGauge::Intake answers with the form's pair while one is on, so the game's own gauge code draws, drains and
// flashes the form's hearts: a hit needs no write of ours. Owner 12-09 (owner8, "when i form swap hp becomes weird"):
// the gauge's words are NEVER written by hand. G3's at-once write (flags, life, max and their shown floats, as the
// refresh's L_71033bc204) skipped the rest of the update's own state (its heart panes' set f_71002d7070, the glow cache
// +1888, the container timer +1916), so after "forms off" from a 2-of-2 Tektite the row kept the form's look on Link's
// 20 hearts. Every start, max change and end is taken in by the game's own update (f_710017de20: a new pair while
// the containers rest; the owner's log shows each form-to-form end already held Link's pair). Only when the pair has
// stood still kSettleFrames frames and the gauge still holds another (another intake took Link's pair in) does the
// life gauge caller ask the game's own refresh (FormGaugeSteps::kRefresh, Refresher), whose intakes (sites 2-3) hand
// it the form's pair. Without patch 0074 (the Lichii emulator, an older Hookshot) site 1 never calls, Hooked() stays
// false and no form pair is published: the gauge keeps Link's hearts (row 475's stop-gap, no loop).
// PlayerStatus and Link's Life are never written.
struct FormPair {
    std::int32_t life = 0;
    std::int32_t max = 0;
    bool operator==(const FormPair&) const = default;
};
// The pair a row of hearts is asked to show: Link's own most is 20 containers and the game's row has no more, but a
// possessed enemy's life with the difficulty and the bonus can pass that: the row then shows the share of it.
inline constexpr std::int32_t kRowMost = 80;  // quarters
inline FormPair RowPair(FormPair p) {
    if (p.max <= kRowMost) return p;
    const std::int64_t life = std::clamp<std::int64_t>(p.life, 0, p.max);
    return {static_cast<std::int32_t>((life * kRowMost + p.max - 1) / p.max), kRowMost};
}
struct GaugeWords {
    std::int32_t life = 0;       // +1876
    float shown_life = 0.0f;     // +1872
    float shown_max = 0.0f;      // +1880
    std::int32_t max = 0;        // +1884
    float container_timer = 0.0f;  // +1916 (the refresh sets 60 to change the containers)
};
// True when the gauge's words hold `pair` (life and max; the shown floats may still be easing toward them).
inline bool Holds(const GaugeWords& now, FormPair pair) { return now.life == pair.life && now.max == pair.max; }

// The forms caller sets the pair each frame (none: no form); the intake hook and the life gauge caller take it. Any
// thread (the hook runs on the game thread that runs the HUD).
class FormGauge {
public:
    // True when the form just ended (the life gauge caller then puts Link's pair on the gauge at once: TakeEnd).
    bool Set(std::optional<FormPair> pair) {
        std::lock_guard lock(mutex_);
        const bool ended = pair_.has_value() && !pair.has_value();
        if (ended) end_pending_ = true;
        if (pair) end_pending_ = false;
        if (!pair_ || !pair) intakes_said_ = false;
        pair_ = pair;
        return ended;
    }
    std::optional<FormPair> Pair() {
        std::lock_guard lock(mutex_);
        return pair_;
    }
    // Patch 0074's answer (HOS_COOP_WORLD_GAUGE_INTAKE / _REFRESH_INTAKE): the gauge just read Link's pair into *life /
    // *max; with a form on they become the form's. Returns true for the first substituted call of a form (one log line).
    bool Intake(std::int32_t* life, std::int32_t* max) {
        std::lock_guard lock(mutex_);
        if (!pair_ || life == nullptr || max == nullptr) return false;
        *life = pair_->life;
        *max = pair_->max;
        return !std::exchange(intakes_said_, true);
    }
    // The run-time switch (design-fix-496 answer to G2): on at the first call from site 1, the gauge's per-frame update
    // (HOS_COOP_WORLD_GAUGE_INTAKE), never from the refresh sites (hooked alone they would bring row 475's loop back).
    // Returns true the first time (one log line). Until then no form pair is published: the gauge keeps Link's hearts.
    bool SeeUpdate() { return !hooked_.exchange(true, std::memory_order_relaxed); }
    bool Hooked() const { return hooked_.load(std::memory_order_relaxed); }
    // The life gauge caller: a form ended and its at-once write of Link's pair is still owed.
    bool EndPending() {
        std::lock_guard lock(mutex_);
        return end_pending_;
    }
    bool TakeEnd() {
        std::lock_guard lock(mutex_);
        return std::exchange(end_pending_, false);
    }

private:
    std::mutex mutex_;
    std::optional<FormPair> pair_;
    bool end_pending_ = false;
    bool intakes_said_ = false;
    std::atomic<bool> hooked_{false};
};

// The life gauge caller's choice each frame with a form on (the gauge's words just read): kRefresh when the pair has
// stood still for kSettleFrames frames and the gauge still holds another (with patch 0074 the game's update takes a new
// pair in by itself, so this means another intake took Link's pair in: the game's refresh takes the form's back in);
// kNone otherwise: a start, a max change and a hit are the game's own update's, never written by us.
class FormGaugeSteps {
public:
    enum class Write { kNone, kRefresh };
    static constexpr int kSettleFrames = 3;
    static constexpr int kFoughtWrites = 8;  // more refreshes than this in one form: STILL FOUGHT (logged once)
    static constexpr int kStuckFrames = 10;      // shown floats still this long with the containers off: refresh
    static constexpr int kEndWatchFrames = 600;  // frames the containers are watched after a form's end

    Write Decide(const GaugeWords& now, FormPair pair) {
        if (!seen_ || last_ != pair) {
            // review fix-form-hp-0140: a new form's first pair gets fresh counters. The end watch of the form before
            // counts its asks in heals_ (and its shown floats / stuck frames); carried over they gave the new form a
            // false STILL FOUGHT at once and hid its "refresh asked" lines. The watch itself ends: a form is on.
            if (!seen_) Reset();
            seen_ = true;
            last_ = pair;
            still_ = 0;
            Containers(now);  // (keeps the shown floats' last frame)
            return Write::kNone;
        }
        if (++still_ >= kSettleFrames && !Holds(now, pair)) {
            still_ = 0;  // one refresh, then kSettleFrames more frames for the game to take it in
            return Ask();
        }
        return Containers(now);
    }
    // A form ended (no pair): the next pair is a new form's start.
    void Reset() { *this = FormGaugeSteps{}; }
    // The form's end: Link's pair is the game's own update's, but a form that ended below its max (died, or let go
    // hurt) can leave the containers stuck: they are watched kEndWatchFrames more frames (DecideEnd).
    void StartEndWatch() {
        Reset();
        end_left_ = kEndWatchFrames;
    }
    bool Watching() const { return end_left_ > 0; }
    Write DecideEnd(const GaugeWords& now) {
        if (end_left_ <= 0) return Write::kNone;
        --end_left_;
        return Containers(now);
    }
    // fix-form-hp-0140 (owner 12-10 "hit player one while they were a form: their max HP became 3"): the game's update
    // (c_008.cpp f_710017de20) changes the containers (shown max +1880) only when the shown life equals the shown max
    // (L_710017e03c -> L_710017e5b0) or while the container timer +1916 runs (flag bit 5, L_710017e5cc), and it
    // REFUSES every new pair while the shown max differs from its max word (L_710017e364 -> L_710017dff8). The game
    // never changes a max below full life, so it never meets this; a form does: a Wolfos that died at 0 of 9 left
    // "shown 0 of 9" under Link's 80 of 80 (owner log 12-10, profile 2989): 3 containers for good, and Link's later
    // life never taken in. Same for a form started while Link is hurt (Link's containers kept, the form's hits
    // refused). The cure is the game's own refresh (c_296.cpp f_71033bc100: max word + container timer 60, or max and
    // shown max at once), asked when the shown max differs from the max, no container timer runs and the shown floats
    // stood still kStuckFrames frames.
    static bool ContainersOff(const GaugeWords& now) {
        return now.shown_max != static_cast<float>(now.max) && !(now.container_timer > 0.0f);
    }
    int Heals() const { return heals_; }
    // True once per form, when its refreshes passed kFoughtWrites.
    bool TakeFought() { return heals_ > kFoughtWrites && !std::exchange(fought_said_, true); }

private:
    Write Ask() {
        ++heals_;
        stuck_ = 0;
        return Write::kRefresh;
    }
    Write Containers(const GaugeWords& now) {
        const bool moved = !shown_seen_ || now.shown_life != last_shown_life_ || now.shown_max != last_shown_max_;
        shown_seen_ = true;
        last_shown_life_ = now.shown_life;
        last_shown_max_ = now.shown_max;
        if (moved || !ContainersOff(now)) {
            stuck_ = 0;
            return Write::kNone;
        }
        if (++stuck_ < kStuckFrames) return Write::kNone;
        return Ask();  // then kStuckFrames more frames for the refresh to start the change
    }

    bool shown_seen_ = false;
    float last_shown_life_ = 0.0f, last_shown_max_ = 0.0f;
    int stuck_ = 0;      // frames the shown floats stood still with the containers off
    int end_left_ = 0;   // frames of the end watch left
    bool seen_ = false;  // a pair seen since the form started
    FormPair last_;      // the pair of the last frame
    int still_ = 0;      // frames the pair stood still
    int heals_ = 0;
    bool fought_said_ = false;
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
