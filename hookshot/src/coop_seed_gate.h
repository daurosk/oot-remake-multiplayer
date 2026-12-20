// SPDX-License-Identifier: GPL-3.0-or-later
// The seed gate in the game (docs/seed-gate.md): a join the host's server refused for the randomizer seed (REFUSED
// wrong_world, with what the host plays) becomes an offer on the Join page: build the host's seed and close the game,
// or turn this game's randomizer off and close the game, or (a seed the game cannot build) what to do by hand. This
// file is the offer's logic only (no game, no files): coop_pause.cpp shows it and carries out the answer
// (CoopModsRuntime::AdoptSeed / SeedsOff), the tests drive it.
#pragma once

#include <cstddef>
#include <string>
#include <vector>

#include "coop/protocol/messages/session.hpp"
#include "coop_rando_schema.h"

namespace CoopSeedGate {

enum class Action {
    kBuild,    // the host plays a seed of the Mods tab: this game builds it (the host's values become its own)
    kTurnOff,  // the host plays the base game: this game's randomizer and every seed folder off
    kNone,     // nothing this game can do itself (a hand-put seed, another kit, the host's settings changed): `lines` say
};

// The lines of each page are short: on the title's own menu every line is one of the game's buttons, and a longer line
// is cut ("..."). The automatic Back of that menu is the page's No (CoopPauseMenu::Menu adds no row of its own for it).
inline constexpr std::size_t kLineBytes = 40;   // (CoopPauseMenu::kTitleRowBytes: a title button's width)

struct Offer {
    Action action = Action::kNone;
    std::string host_name;
    std::string title;               // one line for the log: what differs
    std::vector<std::string> lines;  // the question (kBuild, kTurnOff) or what to do by hand (kNone), each <= kLineBytes;
                                     // "" a blank line
    std::string yes;                 // the Yes row's words; empty: no Yes (kNone)
    // kBuild: the host's randomizer values, to become this game's own (the control mod's settings), and the seed
    // folder they make (CoopRando::FolderFor), the host's own.
    std::string seed, preset, settings;
    std::string folder;
    // design-rando-settings-menu-0143 phase 3: what the host's settings string holds (FillSummary, from this game's
    // OOTRR's decode, done on the tool's worker: never waited for here). summary: the Settings line's words
    // ("Custom (12 changed)" or a preset's name); changed: View settings' lines ("Kokiri Forest: Open"). Empty until
    // known, and when the decode failed: the line of today.
    std::string summary;
    std::vector<std::string> changed;
};
void FillSummary(Offer& offer, const CoopRandoSchema::Schema& schema, const CoopRandoSchema::Values& values);

// The offer for a refused join. `world`: the refusal's; `mine`: this game's seeds as its HELLO named them
// (CoopModShare::HelloSeeds); `own_release`: this game's co-op release (coop_release of its build id), "" not known;
// `by_hand`: OOTRR-* folders on in this game (CoopRando::IsOotrrFolder, put in by hand): the question says the first
// does not count and that Yes switches it off (fix-seed-builds-old-one-0144).
Offer Plan(const coop::protocol::JoinWorld& world, const std::vector<coop::protocol::ModEntry>& mine,
           const std::string& own_release, const std::vector<std::string>& by_hand = {});

// The pages after a Yes, each line <= kLineBytes: the build under way (the seed and its settings, cut to fit; what is
// happening in the help line under them, kBuildingHelp), done (the game closes on Okay or Back), and failed (`why` goes
// into the page's help line, not a button).
inline constexpr const char* kBuildingHelp =
    "Building the randomizer seed. This could take a minute or two. Please wait...";   // (<= 100: one hint line)
std::vector<std::string> WorkingLines(const Offer& offer);
std::vector<std::string> DoneLines(Action action);
std::vector<std::string> FailedLines(Action action);
inline constexpr const char* kOkay = "Okay";
// Longshot's own menu (the Multiplayer tab: a row's value in the box on its right, the page's help in the box beside
// the rows) has room the title's buttons have not: the Yes and Okay rows' values, and the question's and the done page's
// help (each <= kHelpLetters, the title's hint line too: one line there, never paged). The title keeps its plain rows.
inline constexpr std::size_t kHelpLetters = 100;
std::string YesValue(Action action);
inline constexpr const char* kOkayValue = "Close Squadala";
std::string AskHelp(Action action);
std::string DoneHelp(const Offer& offer);   // the seed word cut with "..." to keep the line within kHelpLetters
// `text` cut to `n` bytes at a whole UTF-8 letter, "..." at its end when cut.
std::string FitLine(const std::string& text, std::size_t n = kLineBytes);

}  // namespace CoopSeedGate
