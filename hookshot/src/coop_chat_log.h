// SPDX-License-Identifier: GPL-3.0-or-later
// Co-op's chat log in the bottom left corner (design-chat-global-private-0143, phase 1): the room's chat as short lines
// of the game's own HUD text, stacked, newest at the bottom, each fading out 10 s after it came.
//
// The pack's CoopChat_00 (tools/puppet_pack/coop_chat.py): the game's small layout PlayerStatus3D_00 (since 0.15.0; the
// talk window's MessageDialog_00 in 0.14.3, whose hidden dialog took 1.3 MB of the screens' heap) on a screen of
// the banner's class UISimpleInfoScreen (reads no pad, slots 5 / 6 open and close it, sort key 2998: every screen of
// the game's draws over it), its N_Pos_00 stored hidden, and 20 hidden part copies under RootPane: the
// game's dark band Pa_CoopChatBack_0 (PaMenuMessage_00), the dialogue log's backing Pa_CoopChatBg_0 and scroll mark Pa_CoopChatScroll_0, 8 lines Pa_CoopChatName_0..7 and 8
// Pa_CoopChatText_0..7 (PaEnemyLocation_00: T_Text_00 / T_Text_01, the party HUD's line) and the typing line
// Pa_CoopChatInput_0. A row's speaker ("Saria:") goes on Pa_CoopChatName_N in the speaker's colour, what was said
// right after it on Pa_CoopChatText_N in the game's own (phase 5, as the party HUD's names); a wrapped line's later
// rows and a line with no speaker are on Pa_CoopChatText_N alone.
//
// FLAG RULE (design 3): the chat goes here while CoopChat_00 is found (ON by default from phase 5;
// LICHII_COOP_CHAT_LOG=0 turns it off); else 0.14.2's path runs untouched (coop_hookshot.cpp NativeStep).
//
// Split for tests (tests/hookshot/chat_log_view_test.cpp): Plan and Intake are pure; Log goes through the party HUD's
// Game (the module's guest memory, its game calls, a call with a float).
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <optional>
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
inline constexpr float kTypingY = -926.0f;                  // the typing line (Pa_CoopChatInput_0), under the rows
inline constexpr std::size_t kTypedBytes = 4 * 200 + 1;     // the chat box's whole text (kMaxChars, UTF-8)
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

// One row on the screen: the speaker on the name pane (only a line's first row), then the text.
struct Row {
    std::string name;            // "Saria:" ("" none: the name pane stays dark)
    std::string text;            // what follows it
    std::uint32_t colour = 0;    // the name's: the speaker's colour, 0xRRGGBB; 0: the game's own
    std::uint32_t text_colour = 0;   // the text's: 0 (the game's own) after a name; the speaker's for a row with none
    float name_x = 0.0f;         // the name pane's middle (RowX of the name)
    float x = 0.0f, y = 0.0f;    // the text pane's middle (the part centres its text: RowX, after the name)
    float alpha = 1.0f;
    bool operator==(const Row&) const = default;
};

struct State {
    bool hidden = false;   // a load, the title, a game menu, a cutscene or talk, game over: no rows (lines kept)
    // Phase 4: the game's small place title or a tutorial tip shows in that corner (Corner::Busy): the passive rows
    // and the read view step aside (lines kept); the open box does not (the player is typing in it).
    bool yield = false;
};

// ---------------------------------------------------------------- phase 4: the open box and the read view
// The open box (T) and the read view (H) show the session's history (every line, notices and private lines too),
// each line wrapped whole (no "..."), the newest kRows rows unless scrolled back; over the dialogue log's backing.
// The open box adds the scroll mark (and the typing line, phase 3); the read view takes no key.
inline constexpr std::uint64_t kReadMs = 10000;     // the read view hides itself after this
// Where the backing and the scroll mark go (design 4.2): the backing 1258 x 558 (the pack's 2552 x 640 at
// coop_chat.py BACKING_SCALE) at -1177,-678 behind the 8 rows and the typing line; the mark at its right edge,
// centred on the rows; its thumb within +-kThumbRoom of its 312-long track (+ the oldest, - the newest).
inline constexpr float kBackX = -1177.0f, kBackY = -678.0f;
inline constexpr float kScrollX = kBackX + 1258.0f / 2.0f - 40.0f;
inline constexpr float kScrollY = kLowestY + kRowGap * static_cast<float>(kRows - 1) / 2.0f;
inline constexpr float kThumbRoom = 140.0f;

// What the screen shows besides the rows.
struct Box {
    bool backing = false;   // Pa_CoopChatBg_0 (open box and read view)
    bool scroll = false;    // Pa_CoopChatScroll_0 (open box only)
    float thumb = 0.0f;     // the thumb's y in its part
    std::size_t total = 0;  // rows the history makes (for View::Clamp)
    std::size_t back = 0;   // rows scrolled back from the newest, clamped
    bool operator==(const Box&) const = default;
};

// Every row the history makes, oldest first: each line wrapped to kRowWidth whole.
std::vector<std::pair<std::string, std::uint32_t>> BoxRows(const std::vector<Line>& history);
// The open box's / read view's rows (bottom first, kRows at most, alpha 1), "back" rows from the newest (clamped to
// what is there), and its Box. scroll_mark: the open box (true) or the read view (false).
std::pair<std::vector<Row>, Box> PlanBox(const std::vector<Line>& history, std::size_t back, bool scroll_mark);
// The dark band behind what shows (CoopPartyHud::BackingFor): the passive rows' own box, or for the open box and the
// read view the whole box (every row's place and the typing line's, so it keeps its size while the rows scroll).
// Nothing with no row and no line typed.
std::optional<CoopPartyHud::Backing> BandOf(const std::vector<Row>& rows, const Row* typing, bool box);
// The thumb's y: -kThumbRoom at the newest, +kThumbRoom at the oldest; -kThumbRoom when nothing to scroll.
float ThumbAt(std::size_t back, std::size_t total);

// The open box's scroll place and the read view's time (each player's own; the game's thread).
class View {
public:
    // Up (by > 0: older) / Down (by < 0), one row a key and again on each repeat; clamped to the last total seen.
    void Scroll(int by);
    void Newest() { back_ = 0; }                 // a send, the box opened
    void Clamp(std::size_t total);               // the rows there now (PlanBox's Box::total)
    std::size_t back() const { return back_; }
    // H: shows the read view, or hides it when it shows; it hides itself kReadMs after.
    void ToggleRead(std::uint64_t now_ms) { read_until_ = Reading(now_ms) ? 0 : now_ms + kReadMs; }
    void StopRead() { read_until_ = 0; }
    bool Reading(std::uint64_t now_ms) const { return now_ms < read_until_; }

private:
    std::size_t back_ = 0, total_ = 0;
    std::uint64_t read_until_ = 0;
};

// The game's own lines in that corner (design N5): Location_00's small place title N_Small_00 and
// ActionGuideTips_00's tip N_Guide_00, each found once on whichever live screen's layout has it (looked for again
// every kLookMs while not found, and when its screen's layout changes). It shows when its screen is open (state != 0),
// its visible bit is set and the game's own draw test passes (CoopPartyHud Hud::Drawn): +0x78 x (bit 3 ? 1 : own alpha)
// above kDrawnMin, and with bit 3 an own alpha at or below kDrawnMin is a stale +0x78 (not shown). +0x78 alone stayed
// 1.000 after the place title was gone (rc-0143-2 owner logs). Its parents' visible bits are not walked: the hook layer
// has no proven parent link. Bound: a pane that shows for kYieldMaxMs without a break is ignored until it reads
// not-shown once, so a wrong signal costs one title's length, never the chat.
class Corner {
public:
    static constexpr std::uint64_t kLookMs = 2000;
    static constexpr std::uint64_t kYieldMaxMs = 6000;   // (the place title is ~3 s)
    Corner() {
        for (std::size_t i = 0; i < seen_.size(); ++i) seen_[i].name = kNames[i];
    }
    // Whether either shows now. names: the guest copies of "N_Small_00", "N_Guide_00" (0: not looked for). Lines for
    // the log: each pane found, and each change of what shows.
    bool Busy(CoopPartyHud::Game& game, const std::array<std::uint64_t, 2>& names, std::uint64_t now_ms,
              std::vector<std::string>* log);
    static constexpr std::array<const char*, 2> kNames{"N_Small_00", "N_Guide_00"};

private:
    struct Seen {
        const char* name = "";
        std::uint64_t screen = 0, layout = 0, pane = 0;
        std::uint64_t looked_ms = 0;
        bool looked = false;
        int drawn = -1;              // -1 unknown, 0 not drawn, 1 drawn (logged on change)
        std::uint64_t since_ms = 0;  // when it began to show (drawn 1)
        bool ignored = false;        // shown past kYieldMaxMs: no longer counts until it reads not-shown once
    };
    std::array<Seen, 2> seen_{};
};

// The rows (bottom first) of the newest lines still alive at now_ms: each line wrapped to kRowWidth in at most
// kWrapRows rows (the last cut with "..." when more would follow), whole lines only, at most kPassiveRows rows; a
// line's alpha 1 for kLifeMs, then down to 0 over kFadeMs, then gone. A line is wrapped whole ("Saria: hello"), then
// its first row split at the speaker (ui::SplitSpeaker): the name, and the text placed one space after it by
// CoopNativeUi::Width (the game's font table; the drawn width +0x13c is read a frame late and stays 0 on these
// panes, row 429, so it is not waited for).
std::vector<Row> Plan(const std::deque<Line>& lines, std::uint64_t now_ms, const State& state);
// A line's rows (kRowWidth each, at most kWrapRows; "..." at the end of the last when cut).
std::vector<std::string> RowsOf(std::string_view text);
// The text pane's middle x for a left-aligned row: kLeft + half the row's width; `after`: starting that many
// hundredths of an em (Width) right of kLeft.
float RowX(std::string_view row, std::size_t after = 0);
float AlphaAt(std::uint64_t came_ms, std::uint64_t now_ms);   // 1, fading, 0
// The name pane's text for a line whose first row is first_row: "Saria:" when the line has a speaker
// (ui::SplitSpeaker) and that row starts with it; else "" (one pane).
std::string NameOf(std::string_view line, std::string_view first_row);
// One row of a line: the name (only its first row's; "" none) and the text after it, placed (x; y is the caller's).
// named_line: the line has a name, so every row's text is in the game's own colour; else in `colour`.
Row RowOf(std::string_view row_text, const std::string& name, bool named_line, std::uint32_t colour);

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
    // "chat log: CoopChat_00 found, 20 parts, open states ...").
    // P3: `typing` (the chat box open) on Pa_CoopChatInput_0, the screen open for it as for a row.
    void Step(CoopPartyHud::Game& game, const std::vector<Row>& rows, std::uint64_t now_ms,
              std::vector<std::string>* log, const Row* typing = nullptr) {
        Step(game, rows, Box{}, now_ms, log, typing);
    }
    // Phase 4: with the backing and the scroll mark (box): the screen stays open while either shows, even with no
    // row; the backing's split lines (P_SplitLine_00, P_SplitLineWhite_00) hidden in it, as the HUD hides kBareHide.
    void Step(CoopPartyHud::Game& game, const std::vector<Row>& rows, const Box& box, std::uint64_t now_ms,
              std::vector<std::string>* log, const Row* typing = nullptr);
    // The corner's game lines (design N5), with this log's guest memory for their names.
    bool CornerBusy(CoopPartyHud::Game& game, std::uint64_t now_ms, std::vector<std::string>* log);
    // Whether CoopChat_00 is there now (the screen of the banner's class whose layout has Pa_CoopChatText_0).
    bool Find(CoopPartyHud::Game& game);
    bool open() const { return open_; }
    std::uint64_t reopens() const { return reopens_; }

    static constexpr std::size_t kSlots = 4;              // text slots per text pane
    static constexpr std::size_t kSlotBytes = 256;        // a Ref, then the text and its 0
    static constexpr std::size_t kNameBytes = 48;         // a name or path
    static constexpr std::size_t kNames = 72;
    static constexpr std::size_t kScratch = 64;
    static constexpr std::size_t kPanes = kRows + 1;      // the rows, then the typing line (kInput)
    static constexpr std::size_t kInput = kRows;
    // (text slots: kPanes text panes, then kRows name panes, 2 text boxes each)
    static constexpr std::size_t kBlockBytes =
        kNameBytes * kNames + (kPanes + kRows) * 2 * kSlots * kSlotBytes + kScratch;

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
    // Every text pane, then every name pane.
    template <typename F>
    void EachPane(F&& f) {
        for (Pane& p : rows_) f(p);
        for (Pane& p : heads_) f(p);
    }
    // One pane of a row (`slot`: its text slots' place in the block, 0 .. kPanes + kRows - 1: the text panes, the
    // typing line, then the name panes at kPanes + i).
    void SetPane(CoopPartyHud::Game& game, Pane& p, std::size_t slot, const std::string& text, std::uint32_t colour,
                 float x, float y, float alpha);
    void SetText(CoopPartyHud::Game& game, Pane& p, std::size_t slot, const std::string& text);
    void Tint(CoopPartyHud::Game& game, Pane& p, std::uint32_t colour);
    void Hide(CoopPartyHud::Game& game, Pane& p);
    void SayParts(CoopPartyHud::Game& game, std::vector<std::string>* log);
    void SetPart(CoopPartyHud::Game& game, Pane& p, bool want, const std::array<float, 2>& at);
    void OpenPart(CoopPartyHud::Game& game, Pane& p, std::vector<std::string>* log);
    void OpenParts(CoopPartyHud::Game& game, std::vector<std::string>* log);

    std::uint64_t block_ = 0;
    bool block_failed_ = false;
    std::vector<std::pair<std::string, std::uint64_t>> names_;
    std::uint64_t screen_ = 0, layout_ = 0, npos_ = 0;
    std::array<Pane, kPanes> rows_{};   // Pa_CoopChatText_N, then Pa_CoopChatInput_0 (kInput)
    std::array<Pane, kRows> heads_{};   // Pa_CoopChatName_N
    Pane bg_{}, scroll_{}, back_{};    // back_: the dark band behind the rows (Pa_CoopChatBack_0)
    std::uint64_t band_ = 0;           // its picture (kBackPicture)
    std::optional<CoopPartyHud::Backing> band_now_;
    void SetBand(CoopPartyHud::Game& game, const std::optional<CoopPartyHud::Backing>& want, float alpha);
    std::uint64_t thumb_ = 0;          // Pa_CoopChatScroll_0/P_ScrollBar_00
    std::array<float, 2> thumb_at_{};
    bool thumb_placed_ = false, split_hidden_ = false;
    std::array<std::uint64_t, 2> split_{};   // the backing's P_SplitLine_00, P_SplitLineWhite_00
    Corner corner_;
    std::size_t parts_found_ = 0;
    std::vector<std::pair<std::string, std::uint64_t>> all_parts_;   // the 20 copies' part layouts (the boot line)
    bool open_ = false, said_boot_ = false, said_parts_opened_ = false;
    std::uint64_t steps_ = 0, reopens_ = 0, part_opens_ = 0;
};

// design-chat-global-private-0143 P3: where a chat line goes. The FLAG RULE: `log_mode` (CoopChat_00 found in a
// session, LICHII_COOP_CHAT_LOG not 0: P5) false = 0.14.2's routing exactly: a notice on the banner, every chat line in the chat window
// (`talk_mode`: CoopTalk_00 found), else on the banner. log_mode: a private line to us (whisper, not ours) in the chat
// window only (the banner with no chat window), everything else of the chat (ours to anyone, the room's) in the log.
struct Route {
    bool banner = false, talk = false, log = false;
    bool operator==(const Route&) const = default;
};
Route RouteOf(const CoopNativeUi::ChatIn& line, bool talk_mode, bool log_mode);
// A private line as the chat window shows it: the sender on the plate, "(to <seat>)" before the text when it is for a
// seat of our game, "(to <name>)" for our own copy ("Saria -> you: hi" -> "Saria: hi"; "Saria -> Mido: hi" -> "Saria:
// (to Mido) hi"; "you -> Saria: hi" -> "you: (to Saria) hi"). Any other line as it is.
std::string TalkText(std::string_view text, bool whisper);
// The typing line (design 4.2): "<to>: <the end of what is typed>_", "(not sent)" after it and kFailedColour after a
// refusal, else `colour`; one row of kRowWidth at kTypingY, left-aligned as the rows.
Row TypingRow(std::string_view to, std::string_view typed, bool failed, std::string_view not_sent, std::uint32_t colour);

// LICHII_COOP_CHAT_LOG (read once by the caller), design 3's FLAG RULE: ON unless "0" (phase 5: default ON; "0"
// keeps 0.14.2's chat in the talk window).
inline bool FlagOn(std::string_view env) { return env != "0"; }

}  // namespace CoopChatLog
