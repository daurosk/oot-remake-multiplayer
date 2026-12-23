// SPDX-License-Identifier: GPL-3.0-or-later
//
// Heroes vs Villains (docs/heroes-villains.md "Sides" and "Winning and losing"), the pure part of the side pick and
// the rounds: the `/side` and `/round` chat commands, and the session's sides and round as SIDE_STATE (581) and
// ROUND_STATE (584) tell them, with the chat lines each change gives. No game, no network: coop_hv_side_game.cpp
// sends SIDE_PICK (580) and the host's ROUND_STATE and feeds the server's answers in.
#pragma once

#include <array>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "coop/protocol/heroes_villains.hpp"
#include "coop/protocol/messages/modes.hpp"

namespace CoopHvSide {

struct Command {
    enum class Kind {
        side_show,    // "/side": this player's side
        side,         // "/side hero", "/side villain", "/side switch": `side` (0, 1 or kHvSideOther)
        side_bad,
        side_set,     // "/side <name> hero|villain" or "/side #3 villain" (the host): `target`, `side`
        round_show,   // "/round": the round
        round_start,  // "/round start" (the host)
        round_stop,   // "/round stop" (the host)
        round_bad,
    };
    Kind kind = Kind::side_show;
    std::uint8_t side = 0;
    std::string target{};  // side_set: the name (lowercased) or "#<player number>"
    bool operator==(const Command&) const = default;
};

// "/side ..." or "/round ..." (case and spaces as the other commands: "/sidex" is not ours, it goes as chat).
std::optional<Command> Parse(std::string_view text);

// The end of a match in Open world, as told (OnRound): banners that "Banners and fanfares" turns off.
inline constexpr std::string_view kHeroesWon = "The Heroes beat the game!";
inline constexpr std::string_view kVillainsWon = "The Villains stopped the Heroes!";
// `line` is one of them.
bool MatchLine(std::string_view line);

// The session's sides and round, as the server last said. One per game (the glue keeps it under its mutex).
class Book {
public:
    using Names = std::function<std::string(std::uint8_t)>;   // a player number's name ("P3" when none)

    // A new connection: every player a Hero, no round.
    void Reset();
    // SIDE_STATE: the lines to show (`self` this game's player number). The first after a Reset says nothing of
    // the others, only this player's own side when it is not a Hero. `staged`: picked before the host's Start, so our
    // own Villain line says it counts from there.
    std::vector<std::string> OnSides(const coop::protocol::SideState& s, std::uint8_t self, const Names& name,
                                     bool staged = false);
    // ROUND_STATE: the lines to show (a start, an end, a stop, and the last minute).
    std::vector<std::string> OnRound(const coop::protocol::RoundState& r, std::uint8_t self,
                                     bool rounds_on = true);  // (off: Open world, an end is the match's news)

    // HV_SCORE: the lines under a round's end.
    static std::vector<std::string> OnScore(const coop::protocol::HvScore& s, const Names& name);

    coop::protocol::HvSide SideOf(std::uint8_t player) const;   // as told: the pick, also before the host's Start
    // The side that counts in the game: a Hero until the mode is in force (`on`), as the server's own side().
    coop::protocol::HvSide SideInForce(std::uint8_t player, bool on) const;
    const coop::protocol::RoundState& Round() const { return round_; }
    // POSSESS_STATE: who is in an enemy.
    void OnPossess(const coop::protocol::PossessState& p);
    bool Possessing(std::uint8_t player) const;
    bool Revealed(std::uint8_t player) const;   // in an enemy a hit has landed on or from
    bool AnyVillain() const;   // (a round needs one to start)
    // Of `players`, those who are not Villains (at least 1): what the automatic difficulty counts.
    // Everyone while the mode is not in force.
    std::size_t Heroes(std::size_t players, bool on = true) const;
    // The respawns (a Villain: the lives) the server says `player` has left; 0 for a player it has not told of.
    std::uint8_t Left(std::uint8_t player) const;
    bool Running() const { return round_.phase == coop::protocol::RoundPhase::running; }

    // The answer to "/side" and "/round" alone (`mode_on`: the host has Heroes vs Villains on).
    std::string SideLine(std::uint8_t self, bool mode_on) const;
    std::string RoundLine(bool rounds_on) const;

private:
    std::array<coop::protocol::HvSide, coop::protocol::kMaxPlayers + 1> sides_{};   // [player], 0 unused
    std::array<bool, coop::protocol::kMaxPlayers + 1> possessing_{};
    std::array<bool, coop::protocol::kMaxPlayers + 1> revealed_{};
    bool told_ = false;   // a SIDE_STATE came since the Reset
    coop::protocol::RoundState round_{};
};

// Whether `viewer` sees the name tag of `other`. Tags are drawn over everything (no wall test), so a Villain who sees
// Heroes' tags sees them through walls.
bool TagShown(const coop::protocol::HvSettings& s, coop::protocol::HvSide viewer, coop::protocol::HvSide other,
              bool other_possessing = false, bool viewer_lens = false, bool other_revealed = false);
// Whether `viewer` sees `other` on the maps: a Villain in an enemy is not marked for a Hero who may not know of it.
bool MapShown(const coop::protocol::HvSettings& s, coop::protocol::HvSide viewer, coop::protocol::HvSide other,
              bool other_possessing, bool viewer_lens, bool other_revealed = false);

// Whether PvP runs between this game (`mine`) and `other` because of the mode (server HeroesVillains::hit_allowed):
// Hero and Villain always, Hero and Hero with friendly fire, Villain and Villain never. The mode does not send
// PVP_MODE, so without this a Villain's form copy on a Hero's game is the plain one and its attack never hurts.
bool PvpWith(const coop::protocol::HvSettings& s, coop::protocol::HvSide mine, coop::protocol::HvSide other);

// PvP with `other` on this game, as the server's Session::pvp_between: with the mode on its sides alone (PvpWith),
// off the session's PvP. `pvp_on` is CoopPvp::On, which is true all the time the mode is on, so it must not count
// then (fix-hv-pvp-off-rest-0153: it did, and every player of our own side passed the gates). Every PvP gate for one
// player uses this: the copy choice, our strikes on their copy, their copy's sword gate and the strike decision
// (Row 4 R4 2026-12-09: with /pvp off a Hero's sword on a Villain's form copy was dropped as "PvP off").
bool PvpFor(bool pvp_on, const coop::protocol::HvSettings& s, coop::protocol::HvSide mine, coop::protocol::HvSide other);

// Whether an enemy form played on this game (`mine`) aims its moves at `other`'s body with no lock-on (Row 4
// 2026-12-09, ef::NearestFoe): with the mode on, only at the other side (never a teammate); off, at any player only
// with the session's PvP on (`pvp_on`): plain co-op forms never aim at a teammate.
bool AimAt(bool pvp_on, const coop::protocol::HvSettings& s, coop::protocol::HvSide mine,
           coop::protocol::HvSide other);
// fix-hv-issue-400-0152 (issue 400 related case): AimAt, and the player up (CoopDbno::StateOfPlayer: not downed, out
// or spectating). A downed Hero is passed over by the moves' aim and the charge, as the _Pvp copies and the ZL hold
// already pass over a player who is not up; before, OtherBodies took a downed Hero's seen copy.
bool AimAtBody(bool pvp_on, const coop::protocol::HvSettings& s, coop::protocol::HvSide mine,
               coop::protocol::HvSide other, bool up);
// fix-hv-issue-400-0152 (issue 400 item 3): whether our form's ZL hold is offered player n (CoopFormAnchor's
// NearPlayers): their copy here is the _Pvp actor (pvp_copies bit n: CoopPvpNative::WantedCopy, so PvP on or Heroes vs
// Villains between the sides (PvpFor), and up), not us (self), and shown in our scene (here). Before, the list was also
// gated on the session's PvP: with Heroes vs Villains on and PvP off a Hero closer than the hold's reach R (at most
// CoopFormAnchor::kLockCapM) was never offered, so our Link stood past them and the lock-on's fan missed them. The
// issue's own 3.5 m is past R: there ZL takes the nearest Hero as the hold's target (fix-form-player-lockon-0144,
// CoopEnemyForms' LockOrHold), after the 0.14.1 build the issue ran.
bool FormLockOffered(std::uint32_t pvp_copies, std::uint8_t n, std::uint8_t self, bool here);

// "3:05" for 185 seconds.
std::string Clock(std::uint16_t seconds);

}  // namespace CoopHvSide
