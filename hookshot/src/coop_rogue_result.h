// SPDX-License-Identifier: GPL-3.0-or-later
//
// Trial of Courage: the result card (reports/design-rogue-levelup.md 4.2, 4.3; phase P2).
//
// The pack's CoopRogueResult_00 (tools/puppet_pack/rogue_ui.py) is the game's Game Over card GameOver_00 (its own
// "Game Over" title, its line T_Text_00) with five copies of T_Text_00 where the two buttons were (T_RogueResult_00..04),
// buttons and background captures stored hidden, on a screen of the banner's class. It is made at MY result (the run's
// over/result, from core's run end), only after the pick screen and the HUD are unloaded, and only while the game's own
// Game Over is not up; it shows:
//   T_Text_00:            "Wave 7   Time 12:34   Defeated 85   Level 6"
//   T_RogueResult_00..03: one line per player, "Saria: 5 picks" (up to 4), T_RogueResult_04: "+2 more".
// A closes it (every other button and both sticks are held from Link while it is up; every button down at the close,
// the A that closed it too, is held until let go); then it is unloaded and my picks value (MOD_DATA coop/rogue) is cleared. The run leaving
// over/result closes it too.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "coop_rogue_run.h"
#include "coop_rogue_screens.h"

namespace CoopRogueResult {

inline constexpr const char* kScreen = "CoopRogueResult_00";
inline constexpr const char* kOwnPane = "T_RogueResult_00";   // only our layout has it (how the screen is found)
inline constexpr const char* kTextPane = "T_Text_00";
inline constexpr int kLines = 5;                              // rogue_ui.RESULT_LINES: 4 players and "+N more"
inline constexpr int kPlayers = kLines - 1;
// A line's width in CoopNativeUi::Width units: the box is 2600 wide at the font's size 54 (48 em), less a margin.
inline constexpr std::size_t kLineWidth = 4400;
std::string LinePane(int line);                               // "T_RogueResult_02"
std::vector<std::string> Panes();                             // T_Text_00, then the lines (TextsFor's order)

struct Player {
    std::string name;
    int picks = 0;
};
struct Words {   // (the glue gives them through CoopI18n::Tr)
    std::string wave = "Wave", time = "Time", defeated = "Defeated", level = "Level", picks = "picks",
                more = "more";
};
// [the run line, kLines player lines] (pure, tested). A name too wide is cut to fit.
std::vector<std::string> TextsFor(const CoopRogue::RunInfo& run, const std::vector<Player>& players,
                                  const Words& words);

// The card's make rule (design section 2 lifetime): wanted at my run's over/result (over: and not closed yet); a card
// not made yet waits until the pick screen and the HUD are both unloaded (the peak in a run is pick + HUD, never all
// three) and while the game's own Game Over is up; one already made or making stays wanted.
bool Want(bool over, CoopRogueScreens::State result, CoopRogueScreens::State pick, CoopRogueScreens::State hud,
          bool game_over);

// The card's pad (pure): while open every button and both sticks are held; A (pressed after the card opened) closes
// it. Every button down when it closes (by that A, or by Close() from outside under a hold) stays held until that
// button is let go (fix-form-held-rearm-0144 F1, the pick screen's rule coop_rogue_pick.h held_after_): a B / Y / X /
// ZR / stick press held over the close is no new press for the forms or Link. Never opened: the pad as it came.
inline constexpr std::uint64_t kPadA = 1ull << 0;
class Pad {
public:
    void Open() {
        open_ = true;
        armed_ = false;
        down_ = 0;
    }
    void Close() {
        if (open_) held_after_ = down_;   // (closed from outside under a hold: that hold stays ours too)
        open_ = false;
    }
    bool IsOpen() const { return open_; }
    bool Holding() const { return held_after_ != 0; }   // (a button down at the close not let go yet)
    std::uint64_t OnPad(std::uint64_t buttons, std::int32_t stick[4]);
    bool TakeClosed() {
        const bool c = closed_;
        closed_ = false;
        return c;
    }

private:
    bool open_ = false, armed_ = false, closed_ = false;
    std::uint64_t held_after_ = 0;   // down at the close: kept from Link until let go, each button by itself
    std::uint64_t down_ = 0;         // down at the open card's last read (Close() from outside)
};

}  // namespace CoopRogueResult
