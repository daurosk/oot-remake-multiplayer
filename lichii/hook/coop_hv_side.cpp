// SPDX-License-Identifier: GPL-3.0-or-later
//
// Heroes vs Villains: the side pick and the rounds, the pure part (coop_hv_side.h).

#include "coop_hv_side.h"

#include <algorithm>
#include <cctype>

namespace CoopHvSide {
namespace {

namespace proto = coop::protocol;

std::string Lower(std::string_view s) {
    std::string out(s);
    for (char& c : out) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return out;
}

std::string_view Trim(std::string_view s) {
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.front()))) s.remove_prefix(1);
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back()))) s.remove_suffix(1);
    return s;
}

// The text after `word` when `t` is that command ("" for the word alone); nullopt when it is not.
std::optional<std::string> After(std::string_view t, std::string_view word) {
    if (t.size() < word.size() || Lower(t.substr(0, word.size())) != word) return std::nullopt;
    if (t.size() > word.size() && !std::isspace(static_cast<unsigned char>(t[word.size()]))) return std::nullopt;
    return Lower(Trim(t.substr(word.size())));
}

const char* SideWord(proto::HvSide s) {
    return s == proto::HvSide::villain ? "a Villain" : "a Hero";
}

bool Valid(std::uint8_t player) {
    return player >= 1 && player <= proto::kMaxPlayers;
}

}  // namespace

std::optional<Command> Parse(std::string_view text) {
    const std::string_view t = Trim(text);
    Command c;
    if (const auto arg = After(t, "/side")) {
        if (arg->empty()) {
            c.kind = Command::Kind::side_show;
        } else if (*arg == "hero") {
            c.kind = Command::Kind::side;
            c.side = static_cast<std::uint8_t>(proto::HvSide::hero);
        } else if (*arg == "villain") {
            c.kind = Command::Kind::side;
            c.side = static_cast<std::uint8_t>(proto::HvSide::villain);
        } else if (*arg == "switch") {
            c.kind = Command::Kind::side;
            c.side = proto::kHvSideOther;
        } else {
            c.kind = Command::Kind::side_bad;
            const std::string_view rest = *arg;
            const auto space = rest.find_last_of(' ');
            if (space != std::string_view::npos) {
                const std::string_view word = rest.substr(space + 1), who = Trim(rest.substr(0, space));
                if (!who.empty() && (word == "hero" || word == "villain")) {
                    c.kind = Command::Kind::side_set;
                    c.side = static_cast<std::uint8_t>(word == "hero" ? proto::HvSide::hero : proto::HvSide::villain);
                    c.target = std::string(who);
                }
            }
        }
        return c;
    }
    if (const auto arg = After(t, "/round")) {
        if (arg->empty()) {
            c.kind = Command::Kind::round_show;
        } else if (*arg == "start") {
            c.kind = Command::Kind::round_start;
        } else if (*arg == "stop") {
            c.kind = Command::Kind::round_stop;
        } else {
            c.kind = Command::Kind::round_bad;
        }
        return c;
    }
    return std::nullopt;
}

std::string Clock(std::uint16_t seconds) {
    const std::string s = std::to_string(seconds % 60);
    return std::to_string(seconds / 60) + ":" + (s.size() < 2 ? "0" + s : s);
}

bool MapShown(const proto::HvSettings& s, proto::HvSide viewer, proto::HvSide other, bool other_possessing,
              bool viewer_lens, bool other_revealed) {
    const bool named = s.show_names == proto::HvNames::always ||
                       (s.show_names == proto::HvNames::after_hit && other_revealed);
    return !s.on || named || viewer_lens || viewer != proto::HvSide::hero || other != proto::HvSide::villain ||
           !other_possessing;
}

bool TagShown(const proto::HvSettings& s, proto::HvSide viewer, proto::HvSide other, bool other_possessing,
              bool viewer_lens, bool other_revealed) {
    if (!MapShown(s, viewer, other, other_possessing, viewer_lens, other_revealed)) return false;
    return !s.on || s.see_heroes || viewer != proto::HvSide::villain || other != proto::HvSide::hero;
}

bool PvpWith(const proto::HvSettings& s, proto::HvSide mine, proto::HvSide other) {
    if (!s.on) return false;
    if (mine != other) return true;
    return mine == proto::HvSide::hero && s.friendly_fire;
}

bool AimAt(bool pvp_on, const proto::HvSettings& s, proto::HvSide mine, proto::HvSide other) {
    return s.on ? mine != other : pvp_on;
}

bool AimAtBody(bool pvp_on, const proto::HvSettings& s, proto::HvSide mine, proto::HvSide other, bool up) {
    return up && AimAt(pvp_on, s, mine, other);
}

bool FormLockOffered(std::uint32_t pvp_copies, std::uint8_t n, std::uint8_t self, bool here) {
    return n != self && n < 32 && (pvp_copies & (1u << n)) != 0 && here;
}

bool PvpFor(bool pvp_on, const proto::HvSettings& s, proto::HvSide mine, proto::HvSide other) {
    return s.on ? PvpWith(s, mine, other) : pvp_on;
}

void Book::OnPossess(const proto::PossessState& p) {
    if (!Valid(p.player_number) || p.status == proto::PossessStatus::refused) return;
    possessing_[p.player_number] = p.status == proto::PossessStatus::possessed;
    revealed_[p.player_number] = p.revealed;
}

bool Book::Revealed(std::uint8_t player) const {
    return Valid(player) && revealed_[player];
}

bool Book::Possessing(std::uint8_t player) const {
    return Valid(player) && possessing_[player];
}

void Book::Reset() {
    sides_.fill(proto::HvSide::hero);
    possessing_.fill(false);
    revealed_.fill(false);
    told_ = false;
    round_ = {};
}

proto::HvSide Book::SideOf(std::uint8_t player) const {
    return Valid(player) ? sides_[player] : proto::HvSide::hero;
}

std::uint8_t Book::Left(std::uint8_t player) const {
    for (const proto::RoundEntry& e : round_.players) {
        if (e.player == player) return e.left;
    }
    return 0;
}

proto::HvSide Book::SideInForce(std::uint8_t player, bool on) const {
    return on ? SideOf(player) : proto::HvSide::hero;
}

std::vector<std::string> Book::OnSides(const proto::SideState& s, std::uint8_t self, const Names& name, bool staged) {
    std::vector<std::string> lines;
    std::array<proto::HvSide, proto::kMaxPlayers + 1> now{};
    now.fill(proto::HvSide::hero);
    std::optional<proto::SideReason> own_reason;
    for (const proto::SideEntry& e : s.players) {
        if (!Valid(e.player)) continue;
        now[e.player] = e.side;
        if (e.player == self) own_reason = e.reason;
    }
    for (std::uint8_t p = 1; p <= proto::kMaxPlayers; ++p) {
        const bool changed = now[p] != sides_[p];
        if (p == self) {
            if (changed && own_reason == proto::SideReason::lowered) {
                lines.push_back("The host lowered the number of Villains: you are a Hero now.");
            } else if (changed && own_reason == proto::SideReason::mode_off) {
                lines.push_back("Heroes vs Villains is off: you are a Hero again.");
            } else if (changed || (!told_ && now[p] == proto::HvSide::villain)) {
                lines.push_back(now[p] != proto::HvSide::villain ? "You are a Hero now."
                                : own_reason == proto::SideReason::infected
                                    ? "You were taken out: you are a Villain now. Run into an enemy to take it over."
                                : staged
                                    ? "You are a Villain once the host starts: then run into an enemy to take it over."
                                    : "You are a Villain: run into an enemy to take it over.");
                if (now[p] == proto::HvSide::villain) {
                    lines.push_back("Left stick press: leave an enemy, or hop to the next Hero.");
                }
            } else if (own_reason == proto::SideReason::villains_full) {
                lines.push_back("Every Villain place is taken: you stay a Hero.");
            } else if (own_reason == proto::SideReason::host_picks) {
                lines.push_back("The host picks the sides.");
            } else if (own_reason == proto::SideReason::downed) {
                lines.push_back("You change sides once you are up.");
            } else if (own_reason == proto::SideReason::round_running) {
                lines.push_back("You change sides when the round ends.");
            }
        } else if (changed && told_) {
            const bool infected = std::any_of(s.players.begin(), s.players.end(), [p](const proto::SideEntry& e) {
                return e.player == p && e.reason == proto::SideReason::infected;
            });
            lines.push_back(infected ? name(p) + " was taken out and joins the Villains."
                                     : name(p) + " is " + SideWord(now[p]) + " now.");
        }
    }
    sides_ = now;
    told_ = true;
    return lines;
}

bool MatchLine(std::string_view line) {
    return line == kHeroesWon || line == kVillainsWon;
}

std::vector<std::string> Book::OnRound(const proto::RoundState& r, std::uint8_t self, bool rounds_on) {
    std::vector<std::string> lines;
    const proto::RoundPhase was = round_.phase;
    const std::uint16_t was_left = round_.seconds_left;
    if (r.phase == proto::RoundPhase::running && was != proto::RoundPhase::running) {
        lines.push_back(std::string("The round starts: ") +
                        (r.goal == proto::RoundGoal::banish ? "the Heroes win by banishing every Villain"
                                                            : "the Heroes win if one is up at the end") +
                        ", " + Clock(r.seconds_left) + ".");
    } else if (r.phase == proto::RoundPhase::ended && was != proto::RoundPhase::ended) {
        if (r.winner == proto::RoundWinner::none) {
            lines.push_back("The round is over.");
        } else if (!rounds_on) {
            lines.emplace_back(r.winner == proto::RoundWinner::heroes ? kHeroesWon : kVillainsWon);
        } else {
            const bool heroes = r.winner == proto::RoundWinner::heroes;
            const bool mine = (SideOf(self) == proto::HvSide::hero) == heroes;
            lines.push_back(std::string("The round is over: the ") + (heroes ? "Heroes" : "Villains") + " win." +
                            (mine ? " Your side won." : ""));
        }
    } else if (r.phase == proto::RoundPhase::none && was == proto::RoundPhase::running) {
        lines.push_back("The host stopped the round.");
    } else if (r.phase == proto::RoundPhase::running && was_left > 60 && r.seconds_left <= 60) {
        lines.push_back("One minute left in the round.");
    }
    round_ = r;
    return lines;
}

std::vector<std::string> Book::OnScore(const proto::HvScore& s, const Names& name) {
    std::string banished, taken;
    const auto add = [&](std::string& to, std::uint8_t player, std::uint8_t count) {
        if (count == 0) return;
        to += (to.empty() ? "" : ", ") + name(player) + " " + std::to_string(count);
    };
    for (const proto::ScoreEntry& e : s.players) {
        add(banished, e.player, e.banished);
        add(taken, e.player, e.taken_out);
    }
    std::vector<std::string> lines;
    if (!banished.empty()) lines.push_back("Villains banished: " + banished + ".");
    if (!taken.empty()) lines.push_back("Taken out: " + taken + ".");
    return lines;
}

bool Book::AnyVillain() const {
    for (const proto::HvSide s : sides_) {
        if (s == proto::HvSide::villain) return true;
    }
    return false;
}

std::size_t Book::Heroes(std::size_t players, bool on) const {
    std::size_t villains = 0;
    for (const proto::HvSide s : sides_) {
        if (on && s == proto::HvSide::villain) ++villains;
    }
    return players > villains ? players - villains : 1;
}

std::string Book::SideLine(std::uint8_t self, bool mode_on) const {
    if (!mode_on) return "side: Heroes vs Villains is off (the host turns it on in Game rules > Game modes)";
    return std::string("side: you are ") + SideWord(SideOf(self)) + ". /side hero, /side villain or /side switch";
}

std::string Book::RoundLine(bool rounds_on) const {
    switch (round_.phase) {
    case proto::RoundPhase::running:
        return "round: " + Clock(round_.seconds_left) + " left. The host ends it with /round stop";
    case proto::RoundPhase::ended:
        if (!rounds_on) break;
        return std::string("round: over, ") +
               (round_.winner == proto::RoundWinner::none     ? "no winner"
                : round_.winner == proto::RoundWinner::heroes ? "the Heroes won"
                                                              : "the Villains won") +
               ". The host starts the next with /round start";
    case proto::RoundPhase::none:
        break;
    }
    return rounds_on ? "round: none running. The host starts one with /round start"
                     : "round: Open world, no rounds (the host sets Match type in Game rules > Game modes)";
}

}  // namespace CoopHvSide
