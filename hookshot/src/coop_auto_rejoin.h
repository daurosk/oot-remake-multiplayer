// SPDX-License-Identifier: GPL-3.0-or-later
// Auto-rejoin (the pause menu's Multiplayer page, "Auto-rejoin"): with it on, this game joins the last friend's game
// again by itself (coop.ini's last_invite, the page's "Join <host> again"): once a few seconds after the game starts,
// and when the connection to that game drops without the player leaving it (a few tries, further apart). The drop's
// tries are on by default even with Auto-rejoin off (defaults-0130, OWNER 2026-11-29 "everything should be on by
// default"; coop-options.ini reconnect = off turns them off): they follow a game the player joined, so a solo game
// never joins anything; the start's join stays the setting's alone (a solo start must never join by itself). Never when
// co-op came with the game's start (Host.bat, Join.bat, coop.ini), and every Host, Join or Leave of the player's own
// stops what is planned. Row 281: a restart the randomizer asked for to play the host's seed (a guest held out of the
// host's world) joins that game again once at the next start, with the setting on or off (Facts::once, kept in
// coop.ini by RestartMark). The logic only: CoopPause feeds it co-op's state every update and joins when it says so.
#pragma once

#include <cctype>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

namespace CoopAutoRejoin {

inline constexpr std::uint64_t kStartDelayMs = 4000;   // after the game's first update: the title is up
inline constexpr std::uint64_t kFirstRetryMs = 5000;   // after a drop, the first try
inline constexpr std::uint64_t kRetryMs = 15000;       // between the tries after that
inline constexpr int kTries = 5;
inline constexpr std::uint64_t kRaceToldWaitMs = 3000;   // JoinDecision: the host's settings waited for, at most

// The one rule for a join the player did not press (the start's, a drop's tries, a taken name's "(2)", a PC name tried as
// a room): none once a session turned this game away for a reason joining again cannot change (CoopLobby::StopsRejoin,
// counted by Seen::refusals) since the player's own last Host or Join.
inline bool MayJoinByItself(std::uint32_t refusals_at_own_join, std::uint32_t refusals_now) {
    return refusals_now == refusals_at_own_join;
}

// What co-op is doing now, as the planner needs it.
struct Facts {
    bool enabled = false;       // the setting (coop-options.ini auto_rejoin): the start's join, and the drop's tries
    bool reconnect = true;      // the drop's tries alone (coop-options.ini reconnect; on unless off: defaults-0130)
    bool code = false;          // a last game is kept to join again
    bool launcher = false;      // co-op came with the game's start: never
    bool idle = false;          // co-op neither hosts nor joins nor is in a session (a failed try counts as idle)
    bool guest_in = false;      // this game is in a friend's game now (joined, connected)
    bool player_left = false;   // the player stopped co-op (Leave) since the last update
    bool player_acted = false;  // the player hosted or joined since the last update
    bool turned_away = false;   // the session turned this game away since the last update (the host's Kick or ban,
                                // a full server, a wrong password): the host's choice, not a drop to undo
    bool relay_no_game = false; // the relay said no host has the code or room joined (the host stopped: its code never
                                // works again), or that this address asked for too many such, since the last update:
                                // no try by itself, until the player's own Host or Join (each ask counts toward the
                                // relay's limit, and over it Join is shut for 10 minutes: v0.14.0 rows 783, 799)
    bool once = false;          // this start follows a restart the randomizer asked for to play the host's seed (row
                                // 281, coop.ini rejoin_once): the start's join is made even with the setting off
    bool asked = false;         // the launcher's Host or Join waits to be done (coop_session_request.h): it is this
                                // start's session, so the start's join is not made (a later drop is tried as ever)
    bool saving = false;        // a join waits for the player's game to be saved first (BeforeJoined): no other try
                                // meanwhile, and the next one kRetryMs after that wait ended
};

class Planner {
public:
    // True: join the last game now. `Why` then says why, for the log.
    bool Tick(const Facts& f, std::uint64_t now_ms);
    const std::string& Why() const { return why_; }
    // A drop is being tried again (for the page's row: "Rejoining...").
    bool Retrying() const { return next_ms_ != 0; }
    // True once after the drop's last try failed: the player is told (fix-reconnect-loop-breaker-0152).
    bool TakeGaveUp() { return std::exchange(gave_up_, false); }

private:
    std::uint64_t first_ms_ = 0;
    bool start_done_ = false;   // the start's join was made, or is not wanted any more
    bool was_in_ = false;       // this game was in a friend's game: a drop is noticed when it is idle again
    int tries_ = 0;
    std::uint64_t next_ms_ = 0; // the next try after a drop (0: none planned)
    bool gave_up_ = false;
    bool turned_away_ = false;  // the session turned this game away; until the player's own Host or Join
    std::string why_;
};

// Row 281: coop.ini rejoin_once, as it is to be kept: on while a restart for the host's seed is due in a friend's game
// this game joined; off again when it is due no more (the host changed its settings, the connection ended: the seed is
// off again too) and at the player's own Leave, Host or Join, or the host's turning it away.
class RestartMark {
public:
    // What to write now; nullopt: as it is. `due`: the randomizer's word (Rando::Hooks::restart_for_host).
    std::optional<bool> Tick(bool due, const Facts& f);

private:
    bool kept_ = false;   // (a start finds it off: it is read and cleared first)
};

// What a join does once it is in (CoopPause::Joined, from a later update than the Join itself: row 385).
enum class AfterJoin {
    own_save,     // race mode: this game's own save, at the title or played on
    title_load,   // at the title: the host's save loads there
    to_title,     // a file is loaded: back to the title, where the host's save loads
    stay,         // the game being played goes on; the host's save is used from the title on
};
// `keeps_game`: a join made again after a drop (the planner's tries, a name taken on the way back in, the player's own
// after the link kept dropping: WayBack), not a new one.
constexpr AfterJoin AfterJoined(bool race, bool title_up, bool keeps_game) {
    if (race) return AfterJoin::own_save;
    if (title_up) return AfterJoin::title_load;
    return keeps_game ? AfterJoin::stay : AfterJoin::to_title;
}

// The host's name kept with the joined game's code ("Join <host> again"): given once, when the player list first has
// it (at the join the list may still be empty). The first host seen is the one: a later host has another address.
class KeptHost {
public:
    void Start() { due_ = true, number_ = 0; }
    // `host`: the server's host number (0: not heard yet); `players`: rows with number, name and self.
    template <class Rows>
    std::optional<std::string> Tick(unsigned host, bool no_host, const Rows& players) {
        if (!due_ || no_host) return std::nullopt;
        if (number_ == 0) number_ = host;
        if (number_ == 0) return std::nullopt;
        for (const auto& row : players) {
            if (row.number != number_ || row.name.empty()) continue;
            due_ = false;
            if (row.self) return std::nullopt;
            return row.name;
        }
        return std::nullopt;
    }

private:
    bool due_ = false;
    unsigned number_ = 0;
};

// Whether a join made again keeps the game being played (fix-race-drop-before-told-0153). `asked`: it is made again
// after a drop (the planner's tries, a taken name's "(2)", WayBack). That holds only while the file being played is the
// session's: kept with the player's own file, the join never went to the title, and nothing was shared (or the host's
// flags came into that file).
// `own_file`: that file is known to be the player's own (CoopOwnFile::Hold::Waiting: the link dropped before the race
// mode was told, or on the way to the title). `title_since`: the title was up since the link went, so another file may
// have been picked; `own_folder`: the game saves into the player's own folder now (as BeforeJoined's).
constexpr bool KeepsGame(bool asked, bool own_file, bool title_since, bool own_folder) {
    return asked && !own_file && !(title_since && own_folder);
}

// What a Join does before anything of it is started (design-join-in-game-save-first-0153): a join of a friend's game while
// the player's own file is played ends in a trip to the title (AfterJoin::to_title), so their game is saved first. Before
// the connect: once connected, the host's flags are applied to the file being played. Whoever asked for the join: a
// drop's try that finds the player's own file loaded closes it the same way (fix-retry-saves-own-file-first-0152).
enum class BeforeJoin { join_now, save_first };
// `keeps_game`: as AfterJoined's. `own_folder`: the game saves into the player's own folder now (not a friend's save's,
// not a Trial run's). `saved_or_waived`: the save was made (also when this join's walk to the title is on already), or
// the player chose to join without it.
constexpr BeforeJoin BeforeJoined(bool keeps_game, bool on_title, bool own_folder, bool saved_or_waived) {
    return !keeps_game && !on_title && own_folder && !saved_or_waived ? BeforeJoin::save_first : BeforeJoin::join_now;
}

// The drive to the title a join asked for (AfterJoin::to_title) has an owner, that join: dropped when its session is
// over before the game left, so the player stays in their game. `ours`: the join asked for the drive; `going`: a drive
// runs; `joined`: the session is not over (a drop that is being tried again is not the end).
enum class JoinTrip { keep, clear, cancel };
constexpr JoinTrip JoinTripStep(bool ours, bool going, bool joined, bool on_title) {
    if (!ours) return JoinTrip::keep;
    if (on_title || !going) return JoinTrip::clear;   // (done, or given up: a later drive is not ours)
    return joined ? JoinTrip::keep : JoinTrip::cancel;
}
// A join that asks for the drive while one runs: still ours when an earlier try of the same join asked for it, else its
// own asker's (a Trial's).
constexpr bool JoinTripOurs(bool ours, bool going) { return ours || !going; }

// The walk to the title a guest's own Leave asked for (guest-leave-to-title-0153: the file played is the friend's save).
// `ours`: that walk was asked; `going`: a drive runs; `title`: the title is up, or the drive ended there; `joined` /
// `hosting`: co-op was started again meanwhile (a new join ends at the title too; a host plays on in this file: cancel).
// not_there: it gave up on the way, so the player is still in the friend's save and is told so.
enum class LeaveTrip { keep, clear, cancel, not_there };
constexpr LeaveTrip LeaveTripStep(bool ours, bool going, bool title, bool joined, bool hosting) {
    if (!ours) return LeaveTrip::keep;
    if (title) return LeaveTrip::clear;
    if (going) return hosting ? LeaveTrip::cancel : LeaveTrip::keep;
    return joined || hosting ? LeaveTrip::clear : LeaveTrip::not_there;
}

// The session's race mode is told: by this session, not left from the one before (CoopRaceMode::Epoch at the Join and
// now, CoopRaceMode::Told).
constexpr bool ToldForJoin(std::uint32_t epoch_at_join, std::uint32_t epoch_now, bool told) {
    return epoch_now != epoch_at_join && told;
}

// When a join that is in does its AfterJoined (fix-race-join-to-title-0153): once the race mode is told. The host's
// settings come after the welcome, and "not told yet" read as "no race" closed the file a racer was playing. A host
// that never tells it (an older one) is taken as no race after kRaceToldWaitMs. One answer per Start.
class JoinDecision {
public:
    void Start(std::uint64_t now_ms, bool title_up, bool keeps_game) {
        waiting_ = true;
        timed_out_ = false;
        since_ms_ = now_ms;
        title_up_ = title_up;
        keeps_game_ = keeps_game;
    }
    void Cancel() { waiting_ = false; }
    // The link is down during the wait: the settings cannot come now, so the wait counts from when it is back.
    void Hold(std::uint64_t now_ms) { since_ms_ = now_ms; }
    bool Waiting() const { return waiting_; }
    // The last answer was the limit's, not the host's.
    bool TimedOut() const { return timed_out_; }
    // `title_up_now`: the player may have gone to the title during the wait: nothing to close then.
    std::optional<AfterJoin> Tick(std::uint64_t now_ms, bool told, bool race, bool title_up_now) {
        if (!waiting_) return std::nullopt;
        if (!told && now_ms - since_ms_ < kRaceToldWaitMs) return std::nullopt;
        waiting_ = false;
        timed_out_ = !told;
        return AfterJoined(told && race, title_up_ || title_up_now, keeps_game_);
    }

private:
    bool waiting_ = false;
    bool timed_out_ = false;
    bool title_up_ = false;
    bool keeps_game_ = false;
    std::uint64_t since_ms_ = 0;
};

// The way back into a game whose link kept dropping (coop::net::LinkLoopRule: co-op stopped and told the player to
// choose Join again). That Join is the player's own, but it only does what the planner's next try would have done, so
// it keeps the game being played as that try did (AfterJoined). Kept until a game is joined, this one hosts, or the
// title comes up (another file may be picked there). A join that fails on the way keeps it.
class WayBack {
public:
    // The link to the game joined with `text` kept dropping ("" not known: nothing is kept).
    void Looped(std::string_view text) { game_ = Game(text); }
    void Forget() { game_.clear(); }
    // A join with `text` goes back into that game.
    bool Keeps(std::string_view text) const { return !game_.empty() && Game(text) == game_; }

private:
    // The code, room or address: the line's first word, without the password (the host may have changed it).
    static std::string Game(std::string_view text) {
        std::string word;
        for (const char c : text) {
            const auto u = static_cast<unsigned char>(c);
            if (std::isspace(u) == 0) word += static_cast<char>(std::tolower(u));
            else if (!word.empty()) break;
        }
        return word;
    }
    std::string game_;
};

}  // namespace CoopAutoRejoin
