// SPDX-License-Identifier: GPL-3.0-or-later
// Trial of Courage: the result card's texts and pad (coop_rogue_result.h; design-rogue-levelup P2).
#include "coop_rogue_result.h"

#include <algorithm>
#include <cstdio>

#include "coop_native_ui.h"
#include "coop_rogue_hud.h"

namespace CoopRogueResult {

namespace nui = CoopNativeUi;

std::string LinePane(int line) {
    char b[32];
    std::snprintf(b, sizeof b, "T_RogueResult_%02d", line);
    return b;
}

std::vector<std::string> Panes() {
    // (rogue_ui.RESULT_ORDER puts the copies from the top in this order between the title and T_Text_00)
    std::vector<std::string> p;
    for (const int line : {0, 1, 2, 3, 5, 4}) p.push_back(LinePane(line));
    p.push_back(kTextPane);
    return p;
}

namespace {

// The name cut (at a whole character) until "<name><rest>" fits.
std::string PlayerLine(const std::string& name, const std::string& rest) {
    std::string n = nui::Clean(name, 64);
    while (!n.empty() && nui::Width(n + rest) > kLineWidth) {
        n.pop_back();
        while (!n.empty() && (static_cast<unsigned char>(n.back()) & 0xc0) == 0x80) n.pop_back();   // (UTF-8 tail)
        if (!n.empty() && static_cast<unsigned char>(n.back()) >= 0xc0) n.pop_back();             // (its lead)
    }
    return n + rest;
}

}  // namespace

std::string ActionLine(const Words& words, const Action& action) {
    const std::string gap = "   ";
    if (action.role == Role::chooser) {
        if (!action.ready) return {};
        return action.again ? words.again + gap + words.back : words.back;
    }
    if (!action.ready) return words.close;   // (leaving now would miss the result, and its record)
    const std::string own = words.close + gap + words.back;
    const std::string line = words.host + gap + own;
    return action.role == Role::orphan || nui::Width(line) > kLineWidth ? own : line;
}

std::string ShrineTail(unsigned filled, const std::string& one, const std::string& many) {
    return filled == 0 ? std::string() : ", " + std::to_string(filled) + " " + (filled == 1 ? one : many);
}

std::vector<std::string> TextsFor(const CoopRogue::RunInfo& run, const std::vector<Player>& players,
                                  const Words& words, const Action& action, const std::string& feats) {
    std::vector<std::string> t;
    t.push_back(words.wave + " " + std::to_string(run.wave) + "   " + words.time + " " +
                CoopRogueHud::Clock(run.elapsed_ms) + "   " + words.defeated + " " + std::to_string(run.kills) + "   " +
                words.level + " " + std::to_string(std::max<int>(run.party_level, 1)));
    if (nui::Width(t[0] + words.shrines) <= kLineWidth) t[0] += words.shrines;
    const std::size_t n = players.size(), lines = kPlayers;
    const std::size_t shown = n > lines ? lines - 1 : n;
    for (std::size_t i = 0; i < shown; ++i) {
        t.push_back(PlayerLine(players[i].name, (players[i].kit.empty() ? "" : " (" + players[i].kit + ")") + ": " +
                                                    std::to_string(std::max(players[i].picks, 0)) + " " + words.picks));
    }
    if (n > shown) t.push_back("+" + std::to_string(n - shown) + " " + words.more);
    while (t.size() < lines + 1) t.emplace_back();
    t.push_back(feats);
    t.push_back(ActionLine(words, action));
    return t;
}

void See(InRun& in_run, const std::vector<Told>& told, std::uint32_t run_id) {
    for (const Told& t : told) {
        if (!t.me) continue;
        if (t.me->phase == CoopRogue::Phase::in_arena) {
            in_run[t.number] = true;
            for (const std::uint8_t seat : t.seats) in_run[seat] = true;
        } else if (CoopRogue::OutOf(*t.me, run_id)) {
            const auto out = [&in_run](std::uint8_t n) {
                if (const auto it = in_run.find(n); it != in_run.end()) it->second = false;
            };
            out(t.number);
            for (const std::uint8_t seat : t.seats) out(seat);
        }
    }
}

bool OnCard(const InRun& in_run, std::uint8_t number, int picks) {
    const auto it = in_run.find(number);
    return it != in_run.end() && (it->second || picks > 0);
}

bool Want(bool over, CoopRogueScreens::State result, CoopRogueScreens::State pick, CoopRogueScreens::State hud,
          bool game_over) {
    using St = CoopRogueScreens::State;
    if (!over) return false;
    if (result != St::none) return true;
    return pick == St::none && hud == St::none && !game_over;
}

std::uint64_t Pad::OnPad(std::uint64_t buttons, std::int32_t stick[4], std::uint64_t now_ms,
                         const std::optional<std::uint64_t>& raw) {
    const std::uint64_t held = raw.value_or(buttons);
    held_after_ &= held;   // (let go: the game's again)
    if (!open_) return buttons & ~held_after_;
    down_ = held;
    // (a button held from before the card opened, or pressed in the guard or before the result, does nothing until let go
    // and pressed again; before the result only a guest's A counts)
    const std::uint64_t can = action_.ready ? kPadA | kPadB : action_.role == Role::chooser ? 0 : kPadA;
    const std::uint64_t mine = held & (kPadA | kPadB);
    const std::uint64_t acts = now_ms >= ready_ms_ ? mine & armed_ & can : 0;
    armed_ = (kPadA | kPadB) & ~mine;
    if (action_.role == Role::chooser) {
        if ((acts & kPadA) != 0 && action_.again) {
            choice_ = Choice::again;
        } else if ((acts & kPadB) != 0) {
            choice_ = Choice::back;
        }
    } else if (acts != 0) {   // (all that is down, the closing press too, is Link's only once let go)
        if ((acts & kPadA) == 0) choice_ = Choice::leave;
        open_ = false;
        closed_ = true;
        held_after_ = held;
    }
    if (stick != nullptr) {
        for (int i = 0; i < 4; ++i) stick[i] = 0;
    }
    return 0;
}

}  // namespace CoopRogueResult
