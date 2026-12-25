// SPDX-License-Identifier: GPL-3.0-or-later
#include "coop_dungeon_card_game.h"

#include <algorithm>
#include <atomic>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

#include "common/logging.h"
#include "coop_dbno_game.h"
#include "coop_dungeon_card.h"
#include "coop_enemy_forms_game.h"
#include "coop_hook.h"
#include "coop_i18n.h"
#include "coop_pause_tab.h"
#include "coop_rogue_hud.h"
#include "coop_rogue_levels.h"
#include "coop_rogue_result.h"
#include "coop_rogue_screens.h"
#include "coop_teleport_game.h"

namespace CoopDungeonCardGame {
namespace {

namespace nui = CoopNativeUi;
namespace dc = CoopDungeonCard;
using St = CoopRogueScreens::State;

constexpr const char* kTitlePane = "T_GameOver_00";  // the card's title, drawn through its own capture

std::atomic<bool> g_card{false};

struct State {
    std::mutex mutex;
    CoopRogueScreens::Lifetime card_life{CoopRogueResult::kScreen, CoopRogueResult::kOwnPane};
    CoopRogueHud::TextScreen card{"dungeon report", CardPanes(), nui::addr::kInfoOpenMode};
    CoopRogueResult::Pad pad;
    bool closed = false;  // A was pressed

    static std::vector<std::string> CardPanes() {
        auto panes = CoopRogueResult::Panes();
        panes.push_back(kTitlePane);
        return panes;
    }
};
State& The() {
    static State s;
    return s;
}

void Say(const std::vector<std::string>& lines) {
    for (const auto& l : lines) LOG_INFO(Core, "coop: {}", l);
}

std::string Tr(const char* english) {
    return CoopI18n::Tr(english);
}

// "Name: title", the name cut until the line fits the card.
std::string PlayerLine(const std::string& name, const std::string& title) {
    std::string n = nui::Clean(name, 64);
    const std::string rest = ": " + title;
    while (!n.empty() && nui::Width(n + rest) > CoopRogueResult::kLineWidth) {
        n.pop_back();
        while (!n.empty() && (static_cast<unsigned char>(n.back()) & 0xc0) == 0x80) n.pop_back();  // (UTF-8 tail)
        if (!n.empty() && static_cast<unsigned char>(n.back()) >= 0xc0) n.pop_back();             // (its lead)
    }
    return n + rest;
}

// CardPanes' order: the head line, the player lines, the foot line, the action line, the title.
std::vector<std::string> CardTexts(const dc::Lines& lines, std::size_t page) {
    std::vector<std::string> out{lines.head};
    for (std::size_t i = 0; i < dc::kPlayersPerPage; ++i) {
        const std::size_t at = page * dc::kPlayersPerPage + i;
        out.push_back(at < lines.players.size() ? PlayerLine(lines.players[at].first, lines.players[at].second) : "");
    }
    out.push_back(lines.foot);
    std::string action = Tr("A: Close");
    const std::size_t pages = (lines.players.size() + dc::kPlayersPerPage - 1) / dc::kPlayersPerPage;
    if (pages > 1) action += "   " + std::to_string(page + 1) + "/" + std::to_string(pages);
    out.push_back(action);
    out.push_back(Tr("Dungeon report"));
    return out;
}

}  // namespace

bool Step(nui::Game& game, std::uint64_t now_ms, std::string_view build, bool solo) {
    State& s = The();
    std::lock_guard lock(s.mutex);
    s.closed = s.pad.TakeClosed() || s.closed;
    (void)s.pad.TakeChoice();

    std::optional<std::size_t> page;
    dc::Lines lines;
    {
        dc::State& card = dc::TheState();
        std::lock_guard card_lock(card.mutex);
        const auto room = card.card.Due();
        if (room && !solo) {
            // (not in a Trial run, nor over a cutscene, a load, a menu, a talk or the game's Game Over: it would hold the pad there;
            // nor while we are down: it would hide the way back up)
            CoopHook::MapView map;
            const bool held = CoopRogueLevels::Busy() || nui::PlayUiDown() || !CoopHook::CurrentMapView(map) || map.event ||
                              CoopDbno::OurState() != CoopDbno::State::up ||
                              CoopTeleport::MapUnderway() || CoopPauseTab::GameMenuUp() ||
                              CoopEnemyFormsGame::StripOpen() || nui::ScreenShows(game, nui::kGameTalkVtable) ||
                              nui::ScreenShows(game, nui::kGameOverVtable);
            page = card.card.Show(now_ms, held, s.closed, card.players.size());
            if (s.closed && !held) s.closed = false;
            if (page) lines = dc::Build(*room, card.players, card.card.Chests(), Tr);
        } else {
            s.closed = false;
        }
    }

    const bool want = page.has_value();
    std::optional<std::vector<std::string>> texts;
    if (want && s.card_life.Now() == St::made) texts = CardTexts(lines, *page);
    s.card.Step(game, s.card_life.Screen(), texts, now_ms);
    Say(s.card.TakeLines());
    if (want && s.card.IsOpen() && !s.pad.IsOpen()) {
        s.pad.Open(now_ms, {CoopRogueResult::Role::guest, false, false});
        LOG_INFO(Core, "coop: dungeon report: shown");
    }
    if (!want || !s.card.IsOpen()) s.pad.Close();
    s.card_life.Step(game, want, build, now_ms);
    Say(s.card_life.TakeLines());
    g_card.store(s.pad.IsOpen() || s.pad.Holding(), std::memory_order_release);
    return s.card_life.TakeHeapAsk();
}

std::uint64_t OpenScreen() {
    State& s = The();
    std::lock_guard lock(s.mutex);
    return s.card.IsOpen() ? s.card_life.Screen() : 0;
}

bool PageOpen() noexcept {
    if (!g_card.load(std::memory_order_acquire)) return false;
    try {
        State& s = The();
        std::lock_guard lock(s.mutex);
        return s.pad.IsOpen();
    } catch (...) {
        return false;
    }
}

std::uint64_t OnPad(std::uint64_t buttons, std::int32_t stick[4], std::uint64_t now_ms, bool menu_up) noexcept {
    if (stick == nullptr || menu_up || !g_card.load(std::memory_order_acquire)) return buttons;
    try {
        State& s = The();
        std::lock_guard lock(s.mutex);
        const std::uint64_t out = s.pad.OnPad(buttons, stick, now_ms);
        g_card.store(s.pad.IsOpen() || s.pad.Holding(), std::memory_order_release);
        return out;
    } catch (...) {
        return buttons;
    }
}

}  // namespace CoopDungeonCardGame
