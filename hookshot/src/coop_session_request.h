// SPDX-License-Identifier: GPL-3.0-or-later
// A one-shot session request (design-launcher-session-ui phase 2): the Windows launcher's Host, Join or Trial of Courage, asked for before
// the game runs. The launcher writes session-request.ini beside coop.ini (CoopFiles::PlayerDir) just before it starts
// the game:
//   request = 1
//   made = <UTC seconds>
//   action = host | join | trial
//   mode = trial             (with host only, no line as a rule: the Trial of Courage page opens once the game is hosted)
// The game takes it once, where auto-rejoin joins at the start (coop_auto_rejoin.h): read, deleted, then checked, then
// CoopPause::HostNow or JoinPasteNow, or the Trial page's Start run (CoopRogueModule::MenuStart), the same calls as the
// menu's. A Trial's arena, kit and shrines are coop-options.ini's own lines, never in here. No code, password, room or address is ever in the
// file, and nothing of it is logged but the action and its age. No file (Start Squadala.bat, Linux, a start with nothing
// asked): nothing changes. The logic only: CoopPause gives it the folder and co-op's state and does what it says.
#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <string_view>

namespace CoopSessionRequest {

inline constexpr const char* kFile = "session-request.ini";
// The oldest request still done. The launcher stamps `made` anew about every 30 s while its start runs (a build may take
// 45 minutes) and deletes the file when that start fails or is cancelled, so only the time from the game's process to its
// first update counts: seconds as a rule, up to about 250 s seen with a cold shader cache. Not longer: a file left by a
// launcher that was closed must not host, or join what is on the clipboard, at a later start of the player's own.
inline constexpr std::int64_t kMaxAgeS = 300;
inline constexpr std::size_t kMaxBytes = 4096;        // (a real one is under 100)
inline constexpr std::uint64_t kStartDelayMs = 4000;  // as CoopAutoRejoin::kStartDelayMs: the title is up

// A trial still waiting for the title's buttons (or for Link in a file) this long after the look is dropped and said: a
// run must not start in the middle of what the player went on to do.
inline constexpr std::uint64_t kTrialWaitMs = 300000;

enum class Action { host, join, trial };   // trial: a run of our own (solo), started as the title's Start run does

struct Read {
    std::optional<Action> action;   // what to do; none: `why` says why not
    std::int64_t age_s = 0;         // (with an action)
    bool trial_page = false;        // (host, mode = trial) the Trial page is opened once hosted; the host starts the run
    bool mode_unknown = false;      // (host) a mode this version does not know: hosted as without one
    const char* why = "";
};
// The file's text checked, at `now_s` (UTC seconds).
Read Check(std::string_view text, std::int64_t now_s);

using Remove = std::function<bool(const std::filesystem::path&)>;   // true: it was there and is gone
// The file read, deleted, then checked. nullopt: there is none. One that cannot be deleted is never acted on: it would
// be done again at the next start.
std::optional<Read> Take(const std::filesystem::path& file, std::int64_t now_s, const Remove& remove = {});

// This start's request, from the game's first update to the moment it is done.
class Start {
public:
    bool Looked() const { return looked_; }
    // The one look at the file (a file read: under no lock). `local_game`: a game of this PC's local co-op session,
    // which has its own host and joins. Returns the line for the log, "" when there was no file.
    std::string Look(const std::filesystem::path& file, std::int64_t now_s, std::uint64_t now_ms, bool local_game,
                     const Remove& remove = {});
    // A request waits to be done: the start's auto-rejoin is not made (CoopAutoRejoin::Facts::asked).
    bool Pending() const { return action_.has_value(); }
    // It is a Trial of Courage one (trial, or host with its page): Longshot's Skip title screen does not choose the
    // title's Continue in this start (CoopTitleMenu::SkipTitleHold). Kept once done.
    bool Trial() const { return trial_; }
    // The Trial page is to be opened once the host asked for here hosts (PageAfterHost).
    bool TrialPage() const { return trial_page_; }
    // What to do now, once. `session_on`: co-op hosts, joins or is in a game already: the request is dropped.
    // `trial_ready`: Start run can be pressed as by hand: the title's buttons are up, or a file is played and Link stands
    // in it. A trial waits for it (at a slow start the title is not up after kStartDelayMs, and the run would be refused).
    // Not for longer than kTrialWaitMs: then it is dropped (TrialLate).
    std::optional<Action> Step(std::uint64_t now_ms, bool session_on, bool trial_ready);
    // The trial was dropped for its time, not for a session.
    bool TrialLate() const { return trial_late_; }
    // Once: a trial asked for in a game of this PC's local co-op was not done; to be said when the chat can show it.
    bool LocalTrial() const { return say_local_; }
    bool SayLocalTrial(std::uint64_t now_ms, bool trial_ready);

private:
    bool looked_ = false;
    bool trial_ = false, trial_page_ = false, say_local_ = false, trial_late_ = false;
    std::uint64_t looked_ms_ = 0;
    std::optional<Action> action_;
};

// host with mode = trial: the Trial page opened once, when that Host really hosts; never when it was refused or failed,
// nor in another session (the player's own Host or Join after it).
class PageAfterHost {
public:
    struct Facts {
        std::uint64_t session = 0;   // Outcome::Facts::session
        bool failed = false;         // co-op's state now: a start failed
        bool hosting = false;        // ... hosting
        bool ready = false;          // a page can be opened (Start::Step's trial_ready)
    };
    // The Host was pressed: `before` and `after` it, Facts::session (the same: refused).
    void Asked(std::uint64_t before, std::uint64_t after) { waits_ = after != before, session_ = after; }
    bool Waits() const { return waits_; }
    // True once: open it now.
    bool Step(const Facts& f);

private:
    bool waits_ = false;
    std::uint64_t session_ = 0;
};

// Whether the request's Host or Join came to nothing, to be said once: it was pressed in no menu, so none is open to say
// it. Only of the request's own: the player's own Host, Join or Leave after it ends this (their page says theirs).
class Outcome {
public:
    enum class Say { nothing, page, failed };   // page: what the page would say; failed: the status line of a failed start
    struct Facts {
        std::uint64_t page_gen = 0;   // one more for each line the page was given
        std::uint64_t session = 0;    // one more for each Host or Join that got as far as starting
        bool failed = false;          // co-op's state now: a start failed
        bool in = false;              // ... hosting, or on the way into the friend's game
    };
    // The request is done now; `before`: the facts just before it (a failure older than it is not its own).
    void Asked(const Facts& before, std::uint64_t now_ms);
    void Forget() { waits_ = false; }
    Say Step(const Facts& f, std::uint64_t now_ms);

private:
    bool waits_ = false;
    std::uint64_t asked_ms_ = 0, page_gen_ = 0, session_ = 0;
};
inline constexpr std::uint64_t kOutcomeMs = 60000;   // (a join still trying after this is said by nobody)

}  // namespace CoopSessionRequest
