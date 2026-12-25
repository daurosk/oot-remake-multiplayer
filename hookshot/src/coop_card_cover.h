// SPDX-License-Identifier: GPL-3.0-or-later
//
// What stands behind a result card of ours (the dungeon report card, the Trial of Courage's result card): nothing, as
// behind the game's own Game Over page. The game closes its HUD for that page with a Sequence (CloseHUD,
// docs/game-ui.md); ours is no Sequence, so while a card is open the root pane of every other open screen is hidden
// (the game's own "pane visible" call), and shown again once the card is gone. That takes the HUD with the party list,
// the place title, the prompts, the save notice, the chat window and the notices at once. A screen that takes the pad
// (a question, a menu) is never hidden, nor the balloons' screen: the name tags leave by themselves (NativeTags).
// Logic on CoopNativeUi::Game; tests/hookshot/card_cover_test.cpp drives it.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "coop_native_ui.h"

namespace CoopCardCover {

class Cover {
public:
    // Each frame on the game's thread. `open_cards`: the screens of our open cards (empty: none up, all given back).
    // `menu_up`: the pause menu is up (the Trial's card can open over it): nothing is hidden, all given back.
    void Step(CoopNativeUi::Game& game, const std::vector<std::uint64_t>& open_cards, bool menu_up);
    std::size_t hidden() const { return taken_.size(); }
    std::vector<std::string> TakeLines();

private:
    struct Taken {
        std::uint64_t screen = 0, layout = 0, vtable = 0;
        std::uint64_t gen = 0;   // CoopNativeUi::PlayUiGeneration when hidden
    };
    std::vector<Taken> taken_;   // shown when we hid them: ours to show again, on the same layout only
    std::vector<std::string> lines_;
};

// Whether a card is open now: the chat, the notices and the name tags wait. Any thread.
bool Up() noexcept;
void SetUp(bool up) noexcept;

}  // namespace CoopCardCover
