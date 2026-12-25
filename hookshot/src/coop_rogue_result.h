// SPDX-License-Identifier: GPL-3.0-or-later
//
// Trial of Courage: the result card (reports/design-rogue-levelup.md 4.2, 4.3; phase P2).
//
// The pack's CoopRogueResult_00 (tools/puppet_pack/rogue_ui.py) is the game's Game Over card GameOver_00 (its own
// "Game Over" title, its line T_Text_00) with six copies of T_Text_00 where the two buttons were (T_RogueResult_00..05),
// buttons and background captures stored hidden, on a screen of the banner's class. It is made at MY result (the run's
// over/result, from core's run end), only after the pick screen and the HUD are unloaded, and only while the game's own
// Game Over is not up; it shows:
// (the lines stand from the top as Panes() names them: rogue_ui.RESULT_ORDER, then T_Text_00 below them)
//   the first line:       "Wave 7   Time 12:34   Defeated 85   Level 6", with shrines filled "..., 3 shrines"
//   the next four:        one line per player, "Saria: 5 picks", with a hero kit "Saria (Bombs): 5 picks" (from 5 players on 3 of them and "+2 more"),
//   the sixth:            the feats this player did in this run (design-trial-feats-0153), between the players' lines and the
//                         last; empty with none. A pack made before it has no such pane: the card is shown without it.
//   T_Text_00 (lowest):   what to press (design-trial-run-pages-0153): "A: Again   B: Back" for who owns the run, "The host
//                         chooses Again or Back.   A: Close   B: Back" for a guest.
// The owner's card stays until the run leaves over/result (his choice does that). A guest's A closes it, his B closes it
// and takes him home (every other button and both sticks are held from Link while it is up; every button down at the close,
// the one that closed it too, is held until let go); then it is unloaded and my picks value (MOD_DATA coop/rogue) is cleared. The run leaving
// over/result closes it too.
#pragma once

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include "coop_rogue_pick.h"
#include "coop_rogue_run.h"
#include "coop_rogue_screens.h"

namespace CoopRogueResult {

inline constexpr const char* kScreen = "CoopRogueResult_00";
inline constexpr const char* kOwnPane = "T_RogueResult_00";   // only our layout has it (how the screen is found)
inline constexpr const char* kTextPane = "T_Text_00";
inline constexpr int kLines = 6;                              // rogue_ui.RESULT_LINES
inline constexpr int kPlayers = 4;                            // the player lines
// A line's width in CoopNativeUi::Width units: the box is 2600 wide at the font's size 54 (48 em), less a margin.
inline constexpr std::size_t kLineWidth = 4400;
std::string LinePane(int line);                               // "T_RogueResult_02"
std::vector<std::string> Panes();                             // the lines from the top, T_Text_00 the last (TextsFor's order)

struct Player {
    std::string name;
    int picks = 0;
    std::string kit = {};   // design-trial-hero-kits-0153: his hero kit's name ("": the Starter kit, a seat, an older game)
};
struct Words {   // (the glue gives them through CoopI18n::Tr)
    std::string wave = "Wave", time = "Time", defeated = "Defeated", level = "Level", picks = "picks",
                more = "more";
    std::string again = "A: Again", back = "B: Back", close = "A: Close", host = "The host chooses Again or Back.";
    std::string shrines = "";   // the run line's tail (ShrineTail)
};
// ", 3 shrines": the shrines the run filled (none: "").
std::string ShrineTail(unsigned filled, const std::string& one, const std::string& many);
// What this player can do on the card. chooser: his game owns the run (solo, host): Again or Back, once the run's state is
// result (ready; not in the seconds of 'over'); no Again for an owner its session names a guest (as the menu's page has
// it). guest: the host chooses (before the result: he can close the card only); orphan: the owner is gone, nobody does.
enum class Role : std::uint8_t { chooser, guest, orphan };
struct Action {
    Role role = Role::guest;
    bool ready = false;
    bool again = true;
};
std::string ActionLine(const Words& words, const Action& action);
// [the run line, kPlayers player lines, the feats line, the action line] (pure, tested). A name too wide is cut to fit.
std::vector<std::string> TextsFor(const CoopRogue::RunInfo& run, const std::vector<Player>& players,
                                  const Words& words, const Action& action, const std::string& feats = {});

// fix-trial-party-pause-and-card-0153: who is on the card. The session's players are not the run's: one who never came
// to the arena has no line. Each watch while the run is played (countdown to over) reads every other player's trial_me
// and trial_seats (a split-screen seat has no trial_me of its own: it goes with the game that lists it).
struct Told {
    std::uint8_t number = 0;
    std::optional<CoopRogue::MeInfo> me = std::nullopt;   // (none: no trial_me)
    std::vector<std::uint8_t> seats = {};
};
using InRun = std::map<std::uint8_t, bool>;   // seen in this run's arena: true; and out of the run since: false
void See(InRun& in_run, const std::vector<Told>& told, std::uint32_t run_id);
// One who left after picking keeps his line; one who left with no pick has none.
bool OnCard(const InRun& in_run, std::uint8_t number, int picks);

// The card's make rule (design section 2 lifetime): wanted at my run's over/result (over: and not closed yet); a card
// not made yet waits until the pick screen and the HUD are both unloaded (the peak in a run is pick + HUD, never all
// three) and while the game's own Game Over is up; one already made or making stays wanted.
bool Want(bool over, CoopRogueScreens::State result, CoopRogueScreens::State pick, CoopRogueScreens::State hud,
          bool game_over);

// The card's pad (pure): while open every button and both sticks are held; A and B (pressed after the card opened) do
// what the action line says: a guest's A closes it, his B closes it and asks to leave; the owner's A / B ask for Again /
// Back and leave the card open (TakeChoice: the glue asks the module, which may refuse). Every button down when it closes (by that press, or by Close() from outside under a hold) stays held until that
// button is let go (fix-form-held-rearm-0144 F1, the pick screen's rule coop_rogue_pick.h held_after_): a B / Y / X /
// ZR / stick press held over the close is no new press for the forms or Link. Never opened: the pad as it came.
// fix-trial-pick-press-guard-0153: a press within the pick's guard (kGuardMs) of the card opening does nothing, also when
// held past the guard's end (everybody is still pressing as the run ends); nor does the owner's before the result, nor a
// guest's B (his record is written as the result comes: leaving in the seconds of 'over' would lose it).
inline constexpr std::uint64_t kPadA = CoopRoguePick::kPadA, kPadB = CoopRoguePick::kPadB;
enum class Choice : std::uint8_t { none, again, back, leave };
class Pad {
public:
    void Open(std::uint64_t now_ms, const Action& action = {}) {
        open_ = true;
        action_ = action;
        choice_ = Choice::none;
        ready_ms_ = now_ms + CoopRoguePick::kGuardMs;
        armed_ = 0;
        down_ = 0;
    }
    void Close() {
        if (open_) held_after_ = down_;   // (closed from outside under a hold: that hold stays ours too)
        open_ = false;
    }
    void SetAction(const Action& action) { action_ = action; }   // (each frame: over -> result, the owner gone)
    bool IsOpen() const { return open_; }
    bool Holding() const { return held_after_ != 0; }   // (a button down at the close not let go yet)
    // `raw` (owner-trial-pick-while-downed-0152): the buttons as the player holds them when `buttons` were cut down
    // before (down but not out: a party that fell reads its card downed); none: `buttons` are his own.
    std::uint64_t OnPad(std::uint64_t buttons, std::int32_t stick[4], std::uint64_t now_ms,
                        const std::optional<std::uint64_t>& raw = std::nullopt);
    bool TakeClosed() {
        const bool c = closed_;
        closed_ = false;
        return c;
    }
    Choice TakeChoice() {
        const Choice c = choice_;
        choice_ = Choice::none;
        return c;
    }

private:
    bool open_ = false, closed_ = false;
    std::uint64_t armed_ = 0;        // of A and B: up since the card could act, so its next press counts
    Action action_{};
    Choice choice_ = Choice::none;
    std::uint64_t ready_ms_ = 0;     // the guard's end: a press from here on counts
    std::uint64_t held_after_ = 0;   // down at the close: kept from Link until let go, each button by itself
    std::uint64_t down_ = 0;         // down at the open card's last read (Close() from outside)
};

}  // namespace CoopRogueResult
