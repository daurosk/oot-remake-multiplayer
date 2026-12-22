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
