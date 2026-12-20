// SPDX-License-Identifier: GPL-3.0-or-later
// A load that never ends (black-01112, rows 242/256): the game's own scene load (Sequence_IsLoadingBanc, which
// BeforeChangeBanc sets while a scene loads) still on after kStuckMs. Row 242's cause was a mod's model that named
// textures no folder had (Character Select's default part without Link's textures): the game waited for them for
// good, the world stayed black, and nothing told the player or the log why, solo or co-op. Solo and co-op alike
// (every frame of the module): one log line, a record in bug-reports/coop-stuck (CoopProblemAsk::StuckName), so the
// next title asks for /bugreport once, and one chat line in a session. A load that ends after all (a slow PC) takes
// its record back. A marked load the player leaves for the title (quit or reset from the black screen) never ended:
// its record is kept for good, so no later Link (a save loaded, a retry, a new file) can take it back
// (review-fix-stuck-load-path); one record a run until a load ends after all.
//
// Keyed on the game's own load state, never on "no Link" alone: cutscenes without Link (the New Game intro, the Deku
// Tree, the staff roll, the title demo, the collapse, warp cutscenes) are not a scene load, so they never count. One
// exception: the opening's movie plays inside New Game's load, so that load gets the movie's time on top (kOpeningMs).
// The time only counts once the title has been up this run (the boot before the first title is the game's own
// start: shader caches made on a fresh install can take minutes there), and the title stops it.
// fix-stuck-load-title-subscreen-0144 (rows 1287 1297 1336 1343 1348): Sequence_IsLoadingBanc stays on from the boot
// through the whole boot title, and a page of the title (Options) stops the title's step (its menu is not "up") while
// its screen stays. So "the title" is its menu up OR its screen still there (Sample::title_screen): only once the
// screen is gone (a file's load starts: CloseTitle.module unloads it) does a load count. Two minutes on Options was
// a "stuck load" before.
// "No Link, not loading, not the title" for kStuckMs is only logged (Unclear), never asked about: it tells a log
// reader whether a black screen had the loading flag on or not.
// Time is the game's running time, not the wall clock (review-01111-a-2): each sample adds the time since the one
// before, at most kMaxStepMs. The module's frame does not run while the game is paused (the emulator's pause, the
// window in the background with pause-on-unfocus, the PC asleep), so such a gap counts kMaxStepMs, never its length.
// A stuck load still presents frames (a black picture at the game's rate), so its time counts in full.
//
// tooling-stuck-load-record-0143 (rows 927 950 952: three stuck loads whose reports could not tell why): the record and
// the log say what the load was (About: where it began, the time since the title's menu went away, co-op state, the
// opening, free memory); a marked load the player leaves with the load still on (the title, the game's end) adds
// "left with the load on after N s" (Step::left); one still on at kStillMs adds "still loading" once (Step::still).
//
// Logic only (tests/hookshot/stuck_load_test.cpp); the frame's reads are in coop_hook.cpp (StuckLoadFrame).
#pragma once

#include <cstdint>
#include <optional>
#include <string>

namespace CoopStuckLoad {

// A scene load this long is a load that does not end (a normal one takes seconds; a slow disk's first load of a big
// scene well under a minute).
inline constexpr std::uint64_t kStuckMs = 120'000;
// fix-stuck-load-0141 (rows 537-554): a new file's opening plays inside a scene load. New Game's load takes the game's
// own request for the opening (CoopNgPlus::IsNewFileOpening: the log's "New Game+: a new file (its opening)" right
// after "scene load began") and its movie (9254 pictures at 60 a second: 154 s; player logs akira-20261201 and
// kortez-0132) plays with Sequence_IsLoadingBanc still on; the load ends a second after the movie. So such a load is
// given the movie's length on top: a player who watches the opening is not told the load is stuck.
inline constexpr std::uint64_t kOpeningMs = 160'000;
// The most one sample adds (the module samples every 100 ms; a longer gap is a pause, not a load's time).
inline constexpr std::uint64_t kMaxStepMs = 1'000;
// A marked load still on this long adds one line to its record (tooling-stuck-load-record-0143).
inline constexpr std::uint64_t kStillMs = 300'000;

struct Sample {
    bool title_up = false;   // the title's menu is up (CoopSave::TitleUp)
    bool loading = false;    // Sequence_IsLoadingBanc
    bool link = false;       // our Link was read this frame
    bool opening = false;    // the game took its request for a new file's opening since the last sample
    bool title_screen = false;   // the title's screen lives: its menu up or a page of it open (CoopSave::TitleScreen)
};

enum class Step {
    none,
    stuck,     // the load has run kStuckMs: log, record, chat line (once a load)
    ended,     // a load that was marked stuck ended with Link in the world: take its record back
    unclear,   // no Link, no load, no title for kStuckMs: log only (once a stretch)
    left,      // the marked load was still on when the title came up or the game ended (Exit): LeftMs()
    still,     // the marked load is still on at kStillMs (once a load)
};

// Where the current load began (tooling-stuck-load-record-0143): from the run's first title (no Link in the world yet
// this run: Continue / New Game / a join's host save picked at the boot title), from a title reached from play (quit
// or reset), or in play (a door, a warp: our Link was in the world since the title went away).
enum class Began { boot_title, title_from_play, play };

class Watch {
public:
    // `wall_ms`: a steady clock; only the capped step since the last sample is used (run_ms_).
    Step Frame(const Sample& s, std::uint64_t wall_ms) {
        if (sampled_) {
            const std::uint64_t step = wall_ms > last_wall_ ? wall_ms - last_wall_ : 0;
            run_ms_ += step < kMaxStepMs ? step : kMaxStepMs;
        }
        sampled_ = true, last_wall_ = wall_ms;
        const std::uint64_t now_ms = run_ms_;
        if (s.title_up || s.title_screen) {   // (on the title: its menu, or a page of it such as Options)
            const bool left = marked_ && loading_;   // (a marked load only begins with the screen gone: a new title)
            if (left) left_ms_ = LoadMs();
            title_seen_ = title_up_ = true;
            link_since_title_ = false;
            load_since_ = unclear_since_ = 0;
            loading_ = unclear_said_ = opening_ = false;
            marked_ = false;   // (the player quit to the title from a black screen: that load never ended, its
                               //  record stays; recorded_ stays set, so no second record this run)
            return left ? Step::left : Step::none;
        }
        if (!title_seen_) return Step::none;
        if (title_up_) title_up_ = false, title_gone_at_ = now_ms;
        if (s.opening) opening_ = true;   // (kept until Link is in the world: the request may come just before the load)
        if (s.loading) {
            unclear_since_ = 0, unclear_said_ = false;
            if (!loading_) {
                loading_ = true, load_since_ = now_ms, still_said_ = false;
                began_ = link_since_title_ ? Began::play : link_ever_ ? Began::title_from_play : Began::boot_title;
            }
            if (!recorded_ && now_ms - load_since_ >= LimitMs()) {
                marked_ = recorded_ = true;
                return Step::stuck;
            }
            if (marked_ && !still_said_ && now_ms - load_since_ >= kStillMs) {
                still_said_ = true;
                return Step::still;
            }
            return Step::none;
        }
        loading_ = false;
        if (s.link) {
            link_ever_ = link_since_title_ = true;
            unclear_since_ = 0, unclear_said_ = false, opening_ = false;
            if (marked_) {
                marked_ = recorded_ = false;   // (its record goes: a later stuck load makes a new one)
                return Step::ended;
            }
            return Step::none;
        }
        if (unclear_since_ == 0) unclear_since_ = now_ms == 0 ? 1 : now_ms;
        if (!unclear_said_ && now_ms - unclear_since_ >= kStuckMs) {
            unclear_said_ = true;
            return Step::unclear;
        }
        return Step::none;
    }
    // The game ends (the process goes or the module stops): a marked load still on is left (Step::left, LeftMs).
    Step Exit() {
        if (!marked_ || !loading_) return Step::none;
        left_ms_ = LoadMs();
        marked_ = loading_ = false;
        return Step::left;
    }
    // How long the current load has run in the game's running time (0: none), for the log line.
    std::uint64_t LoadMs() const { return loading_ ? run_ms_ - load_since_ : 0; }
    // How long the current load may run before it is stuck: kStuckMs, plus the opening's movie in a new file's opening.
    std::uint64_t LimitMs() const { return kStuckMs + (opening_ ? kOpeningMs : 0); }
    // The current load plays a new file's opening (its movie counted in LimitMs).
    bool Opening() const { return opening_; }
    // The current load was marked stuck and may still end (Step::ended takes its record back).
    bool Marked() const { return marked_; }
    // A record of this run's stuck load is on disk and stays (marked, or left for the title).
    bool Recorded() const { return recorded_; }
    // Where the current (or last) load began.
    Began BeganAt() const { return began_; }
    // The game's running time since the title (its menu and its screen) last went away (0: on the title, or never seen).
    std::uint64_t MenuGoneMs() const { return title_seen_ && !title_up_ ? run_ms_ - title_gone_at_ : 0; }
    // The load's time when Step::left was given.
    std::uint64_t LeftMs() const { return left_ms_; }

private:
    bool sampled_ = false;
    std::uint64_t last_wall_ = 0;
    std::uint64_t run_ms_ = 0;   // the game's running time: the samples' steps, each at most kMaxStepMs
    bool title_seen_ = false;
    bool loading_ = false;
    bool marked_ = false;     // the load marked stuck is still the current one (only it can give Step::ended)
    bool recorded_ = false;   // a stuck record was made this run and not taken back
    bool unclear_said_ = false;
    bool opening_ = false;    // a new file's opening was asked for in this load (or just before it)
    bool title_up_ = false;          // the last sample was on the title (its menu up or its screen still there)
    bool link_ever_ = false;         // our Link was in the world this run (after a title)
    bool link_since_title_ = false;  // ... since the title last went away
    bool still_said_ = false;        // Step::still given for the current load
    Began began_ = Began::boot_title;
    std::uint64_t title_gone_at_ = 0;   // run_ms_ when the title (its screen) last went away
    std::uint64_t left_ms_ = 0;
    std::uint64_t load_since_ = 0;
    std::uint64_t unclear_since_ = 0;
};

// What a stuck load was, for its record and log line (tooling-stuck-load-record-0143). Filled by StuckLoadFrame.
enum class CoopState { solo, host, guest };
// fix-stuck-load-title-subscreen-0144: the title at the mark (CoopSave::TitleUp / TitleScreen).
enum class TitleState { up, page, gone };
struct About {
    Began began = Began::boot_title;
    std::string map;                     // Began::play: the last map our Link was read in ("" not read)
    std::uint64_t menu_gone_ms = 0;      // Watch::MenuGoneMs at the stuck mark
    CoopState coop = CoopState::solo;
    bool save_coming = false;            // CoopSave::HostSaveComing: a join's host save on its way / waiting
    bool session_live = false;           // CoopSave::SessionLive: a session's save folder chosen and connected
    bool opening = false;                // Watch::Opening
    std::optional<std::uint64_t> free_mb;   // the PC's free memory, as 'memory: low' reads it (CommitFreeMb)
    TitleState title = TitleState::gone;   // the title screen: its menu up, a page of it (screen still there), gone
    int title_focus = -1;                  // the title's last focused button (CoopSave::TitleFocus; -1 none)
};

inline std::string AboutText(const About& a) {
    std::string t = "began ";
    switch (a.began) {
    case Began::boot_title: t += "at the boot title"; break;
    case Began::title_from_play: t += "at a title reached from play"; break;
    case Began::play: t += "in play (last map: " + (a.map.empty() ? std::string("not read") : a.map) + ")"; break;
    }
    t += ", " + std::to_string(a.menu_gone_ms / 1000) + " s after the title's menu went away; ";
    t += a.coop == CoopState::host ? "co-op host" : a.coop == CoopState::guest ? "co-op guest" : "solo";
    t += std::string(", host's save coming: ") + (a.save_coming ? "yes" : "no");
    t += std::string(", session live: ") + (a.session_live ? "yes" : "no");
    t += std::string("; opening: ") + (a.opening ? "yes" : "no");
    t += "; free memory: " + (a.free_mb ? std::to_string(*a.free_mb) + " MB" : std::string("not read"));
    t += std::string("; title screen: ") +
         (a.title == TitleState::up ? "up" : a.title == TitleState::page ? "a page (screen still there)" : "gone");
    t += ", focus " + (a.title_focus < 0 ? std::string("none") : "on button " + std::to_string(a.title_focus));
    return t;
}

// The record's line when the marked load is left with the load on (Step::left).
inline std::string LeftLine(std::uint64_t load_ms, bool exit) {
    return "left with the load on after " + std::to_string(load_ms / 1000) + " s (" + (exit ? "exit" : "title") + ")";
}

// The record's line at kStillMs (Step::still).
inline std::string StillLine() {
    return "still loading at " + std::to_string(kStillMs / 1000) + " s";
}

// fix-load-window-opening-0141 (rows 557/621): the flags' load window line (coop_hook.cpp, "a load window open for
// N s"). The window runs from the first frame without our Link to the settle after it, so a new file's opening (its
// movie inside New Game's load, then the intro's cutscenes without Link) holds it open minutes: that is the game,
// not a fault. While Watch::Opening() holds (the one read: the game's own opening request, kept until Link is in the
// world) the line is said once as an info line naming the opening, and never warns: the opening's allowance ends when
// the opening ends, not after a fixed time (review note 2: a slow intro, movie plus dialogue, ran past the old 280 s
// counted from the window's start and warned each minute). An opening that truly hangs is the stuck watch's (Watch:
// its load past LimitMs is Step::stuck, no Link and no load past kStuckMs is Step::unclear). When the opening ends
// with the window still open (the flags' settle after Link appears) the minute counts from the opening's end, so the
// settle's tail never warns and a window that stays open a minute after it warns as before. Any other window (no
// opening) warns every kLongWindowFrames as before.
enum class WindowLine {
    none,
    opening,   // the window is a new file's opening: one info line
    warn,      // the window has run another kLongWindowFrames: the warning
};

inline constexpr std::uint64_t kLongWindowFrames = 60 * 60;   // a load window open a minute is logged

class WindowLog {
public:
    // window_frames: FlagWatcher's open window (1/60 s; 0: none). opening: Watch::Opening() this frame.
    WindowLine Frame(std::uint64_t window_frames, bool opening) {
        if (window_frames == 0) {
            *this = {};
            return WindowLine::none;
        }
        if (opening) {
            in_opening_ = true;
            logged_ = window_frames;   // (the minute counts from the opening's end, below)
            if (opening_said_ || window_frames < kLongWindowFrames) return WindowLine::none;
            opening_said_ = true;
            return WindowLine::opening;
        }
        if (in_opening_) in_opening_ = false, logged_ = window_frames;   // the opening ended: a fresh minute from here
        if (window_frames < logged_ + kLongWindowFrames) return WindowLine::none;
        logged_ = window_frames;
        return WindowLine::warn;
    }

private:
    std::uint64_t logged_ = 0;   // the open window's length last logged (or the opening's last frame in it)
    bool in_opening_ = false;    // the last frame was inside a new file's opening
    bool opening_said_ = false;
};

}  // namespace CoopStuckLoad
