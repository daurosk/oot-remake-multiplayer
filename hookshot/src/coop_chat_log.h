// SPDX-License-Identifier: GPL-3.0-or-later
// Co-op's chat log in the bottom left corner (design-chat-global-private-0143, phase 1): the room's chat as short lines
// of the game's own HUD text, stacked, newest at the bottom, each fading out 10 s after it came.
//
// The pack's CoopChat_00 (tools/puppet_pack/coop_chat.py): the talk window's layout MessageDialog_00 on a screen of
// the banner's class UISimpleInfoScreen (reads no pad, slots 5 / 6 open and close it, sort key 2998: every screen of
// the game's draws over it), its whole dialog N_Pos_00 stored hidden, and 19 hidden part copies under RootPane: the
// dialogue log's backing Pa_CoopChatBg_0 and scroll mark Pa_CoopChatScroll_0, 8 lines Pa_CoopChatName_0..7 and 8
// Pa_CoopChatText_0..7 (PaEnemyLocation_00: T_Text_00 / T_Text_01, the party HUD's line) and the typing line
// Pa_CoopChatInput_0. Phase 1 writes whole rows ("Name: text", the speaker's colour) on Pa_CoopChatText_N; the rest
// stay hidden (phases 3 to 5).
//
// FLAG RULE (design 3): the chat goes here only while LICHII_COOP_CHAT_LOG=1 and CoopChat_00 is found; else 0.14.2's
// path runs untouched (coop_hookshot.cpp NativeStep).
//
// Split for tests (tests/hookshot/chat_log_view_test.cpp): Plan and Intake are pure; Log goes through the party HUD's
// Game (the module's guest memory, its game calls, a call with a float).
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "coop_native_ui.h"
#include "coop_party_hud.h"
#include "coop_text_slots.h"

namespace CoopChatLog {

inline constexpr const char* kLayoutName = "CoopChat_00";   // coop_chat.py SCREEN
inline constexpr std::size_t kRows = 8;                     // coop_chat.py ROWS: the open box's rows (phase 4)
inline constexpr std::size_t kPassiveRows = 5;              // rows shown with nobody typing
inline constexpr std::size_t kWrapRows = 3;                 // a long line wraps to at most this many rows
inline constexpr std::uint64_t kLifeMs = 10000;             // a line stays this long ...
inline constexpr std::uint64_t kFadeMs = 500;               // ... then fades out (pane alpha) in this
// Where the rows go, in the layout's frame (RootPane: the 3840 x 2160 canvas, its middle 0,0, y up): left-aligned on
// the hearts' left edge (CoopPartyHud::kLabelLeft from the picture's left), the lowest row's middle at -864 (one row
// above the typing line's -926, 154 above the bottom as the hearts are 154 under the top), rows 62 apart (a 57-high
// line, 76 x 0.75, and 5).
inline constexpr float kLeft = -CoopPartyHud::kLayoutWidth / 2.0f + CoopPartyHud::kLabelLeft;
inline constexpr float kLowestY = -864.0f;
inline constexpr float kRowGap = 62.0f;
inline constexpr float kEm = CoopPartyHud::kLabelEm;        // 45 units an em (the line's 0.75 scale)
inline constexpr float kRoom = CoopPartyHud::kLabelRoom;    // 1152 units: 30% of the picture
// kRoom in CoopNativeUi::Width's units (hundredths of an em): 2560.
inline constexpr std::size_t kRowWidth = static_cast<std::size_t>(kRoom / kEm * 100.0f + 0.5f);
inline constexpr std::size_t kKeep = 64;                    // lines kept for the rows (the history is the hook's)

// One chat line as the log keeps it.
struct Line {
    std::string text;            // "Saria: hello" (as the hook keeps it; cleaned when shown)
    std::uint32_t colour = 0;    // the speaker's, 0xRRGGBB; 0: the game's own
    std::uint64_t came_ms = 0;   // steady ms
};

// One row on the screen.
struct Row {
    std::string text;
    std::uint32_t colour = 0;
    float x = 0.0f, y = 0.0f;    // the text pane's middle (the part centres its text: RowX)
    float alpha = 1.0f;
    bool operator==(const Row&) const = default;
};

struct State {
    bool hidden = false;   // a load, the title, a game menu, a cutscene or talk, game over: no rows (lines kept)
};

// The rows (bottom first) of the newest lines still alive at now_ms: each line wrapped to kRowWidth in at most
// kWrapRows rows (the last cut with "..." when more would follow), whole lines only, at most kPassiveRows rows; a
// line's alpha 1 for kLifeMs, then down to 0 over kFadeMs, then gone.
std::vector<Row> Plan(const std::deque<Line>& lines, std::uint64_t now_ms, const State& state);
// A line's rows (kRowWidth each, at most kWrapRows; "..." at the end of the last when cut).
std::vector<std::string> RowsOf(std::string_view text);
// The text pane's middle x for a left-aligned row: kLeft + half the row's width.
float RowX(std::string_view row);
float AlphaAt(std::uint64_t came_ms, std::uint64_t now_ms);   // 1, fading, 0

// The chat lines in, each new one once, as ChatFeed tells them apart (text and the time it came, in kSameMs steps);
// the lines there before the first Update are not taken (shown before co-op's UI was).
class Intake {
public:
    using Take = std::function<bool(const CoopNativeUi::ChatIn&)>;
    // The new lines taken (take: none given, all) into lines(); at most kKeep kept.
    void Update(const std::vector<CoopNativeUi::ChatIn>& in, std::uint64_t now_ms, const Take& take = {});
    const std::deque<Line>& lines() const { return lines_; }
    // A row still to show at now_ms (cheap: the newest line's time).
    bool Live(std::uint64_t now_ms) const {
        return !lines_.empty() && now_ms < lines_.back().came_ms + kLifeMs + kFadeMs;
    }

private:
    std::set<std::pair<std::string, std::uint64_t>> seen_;
    std::deque<Line> lines_;
    bool primed_ = false;
};

// Every write of ours to CoopChat_00. Its own guest memory (the game's malloc, once): the pane names and paths it
// looks up, each row's text slots (CoopTextSlots: a text box keeps the pointer, never written under it) and scratch.
class Log {
public:
    // Each frame on the game's thread with the rows to show (Plan). Opens the screen (slot 5, mode 2) while a row
    // shows and closes it (slot 6) when none; after each open N_Pos_00 is hidden again (kPaneShow 0); a screen shut
    // not by us while rows show is opened again at once with open_Direct (mode 3, design N2). Each row's text,
    // colour, place and alpha are set only on change. Lines for the log go to `log` (the boot line once:
    // "chat log: CoopChat_00 found, 19 parts, open states ...").
    void Step(CoopPartyHud::Game& game, const std::vector<Row>& rows, std::uint64_t now_ms,
              std::vector<std::string>* log);
    // Whether CoopChat_00 is there now (the screen of the banner's class whose layout has Pa_CoopChatText_0).
    bool Find(CoopPartyHud::Game& game);
    bool open() const { return open_; }
    std::uint64_t reopens() const { return reopens_; }

    static constexpr std::size_t kSlots = 4;              // text slots per text pane
    static constexpr std::size_t kSlotBytes = 256;        // a Ref, then the text and its 0
    static constexpr std::size_t kNameBytes = 48;         // a name or path
    static constexpr std::size_t kNames = 64;
    static constexpr std::size_t kScratch = 64;
    static constexpr std::size_t kBlockBytes = kNameBytes * kNames + kRows * 2 * kSlots * kSlotBytes + kScratch;

private:
    struct Pane {
        std::uint64_t pane = 0;            // the part's pane in CoopChat_00's layout
        std::uint64_t part = 0;            // its part layout (open state at +0x3a)
        std::array<std::uint64_t, 2> text{};   // T_Text_00, T_Text_01 inside it
        bool shown = false;              // its visible bit set by us (then never cleared: Hide is alpha 0)
        bool has_text = false, placed = false;
        std::string text_now;
        std::uint32_t colour = 0;
        bool tinted = false, saved = false;
        float game_colour[8] = {};
        std::array<float, 2> at{};
        float alpha = -1.0f;
        std::array<CoopTextSlots::Rotation<kSlots>, 2> slots;
    };
    bool Block(CoopPartyHud::Game& game);
    std::uint64_t NameAt(CoopPartyHud::Game& game, const std::string& s);   // guest copy of a name (cached)
    std::uint64_t PathPane(CoopPartyHud::Game& game, std::uint64_t layout, const std::string& path, std::uint64_t* part);
    void Bind(CoopPartyHud::Game& game, std::uint64_t screen, std::vector<std::string>* log);
    void SetRow(CoopPartyHud::Game& game, std::size_t i, const Row& row);
    void SetText(CoopPartyHud::Game& game, std::size_t i, const std::string& text);
    void Tint(CoopPartyHud::Game& game, Pane& p, std::uint32_t colour);
    void Hide(CoopPartyHud::Game& game, Pane& p);
    void SayParts(CoopPartyHud::Game& game, std::vector<std::string>* log);
    void OpenParts(CoopPartyHud::Game& game, std::vector<std::string>* log);

    std::uint64_t block_ = 0;
    bool block_failed_ = false;
    std::vector<std::pair<std::string, std::uint64_t>> names_;
    std::uint64_t screen_ = 0, layout_ = 0, npos_ = 0;
    std::array<Pane, kRows> rows_{};
    std::size_t parts_found_ = 0;
    std::vector<std::pair<std::string, std::uint64_t>> all_parts_;   // the 19 copies' part layouts (the boot line)
    bool open_ = false, said_boot_ = false, said_parts_opened_ = false;
    std::uint64_t steps_ = 0, reopens_ = 0, part_opens_ = 0;
};

// LICHII_COOP_CHAT_LOG=1 (read once by the caller): the flag of design 3's FLAG RULE.
inline bool FlagOn(std::string_view env) { return env == "1"; }

}  // namespace CoopChatLog
