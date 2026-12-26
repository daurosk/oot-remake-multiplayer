// SPDX-License-Identifier: GPL-3.0-or-later
// The other players' hearts on the game's own HUD, from the game's own heart parts.
//
// The game's HUD (PlayerStatus_00, UIPlayerStatusScreen) has one heart gauge object. It makes 20 whole hearts (part
// layout PaHeartGaugeChildNoGauge_00) and one part heart (PaHeartGaugeChildGauge_00), and sets each with its
// stop-at-frame call (main+0x2d2d90) on the heart's animations, read on 1.1.1's main:
//   whole heart, f_833dca10(heart, state): 0 = BaseState 0, HeartState 0 (no heart there); 1 = BaseState 1, HeartState
//     0 (an empty heart); 2 = BaseState 1, HeartState 1 (a full heart);
//   part heart, f_833dcb60(heart, n) = HeartGauge stopped at n; the part heart is moved onto the heart partly filled.
// That object reads Link's own life and sets its hearts again itself, so they cannot show another player (the HUD
// probe's second run). The pack (tools/puppet_pack/party_hud.py) adds our own copies of the same two part layouts to
// PlayerStatus_00, hidden: kSlots players x (kHearts whole hearts + one part heart + one line of the game's text), and
// two more lines ("+N" and our own). This file places, shows and sets them with the same calls. No game object owns the copies, so
// nothing sets them back. Players past the pack's slots, or every player without a pack, get a run-time gauge (Live).
//
// Split for tests (tests/hookshot/party_hud_test.cpp): everything goes through Game.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "coop_hud_hearts.h"
#include "coop_native_ui.h"
#include "coop_text_slots.h"

namespace CoopPartyHud {

// Row 411: text slots per line of the HUD, used in turn (Hud::label_texts_).
inline constexpr std::size_t kLabelTexts = 8;
inline constexpr int kSlots = 15;      // at most: every other player of a full game (16 players); the pack has
                                       // party_hud.py SLOTS of them (Hud::slots_), the rest go to "+N"
inline constexpr int kHearts = 20;     // party_hud.py HEARTS
inline constexpr int kPerRow = 10;

// main+ offsets of build e0f3ccfaf50065ae (game 1.1.1).
namespace addr {
inline constexpr std::uint64_t kStatusVtable = 0x84c0b710 - 0x80020000;   // UIPlayerStatusScreen
inline constexpr std::uint64_t kAnimFind = 0x43d870;       // (layout, "part/animation") -> animation, 0 none
inline constexpr std::uint64_t kAnimPlayer = 0x20;         // animation+: its player
inline constexpr std::uint64_t kAnimLastFrame = 0x2d1340;  // (player) -> s32 its last frame
inline constexpr std::uint64_t kAnimStopAt = 0x2d2d90;     // (animation, s0 frame): stopped at that frame
inline constexpr std::uint64_t kPaneSizeDirty = 0x152b260;   // f_8154b260 (pane): its size marked changed, the end of the
                                                             // game's SetSize f_8154b220 (pane, s0 width, s1 height)
inline constexpr std::uint64_t kPaneShow = 0x8022aea0 - 0x80020000;   // (pane, 0/1)
inline constexpr std::uint64_t kPaneAlpha = 0x2d8ac0;      // (pane, s0 alpha 0..1): its own alpha (coop_pause_tab.h)
inline constexpr std::uint64_t kPaneMarkA = 0x815457d0 - 0x80020000;  // what the game's pane mover calls after a move
inline constexpr std::uint64_t kPaneMarkB = 0x8154d540 - 0x80020000;
inline constexpr std::uint64_t kPaneXY = 0x6c;             // pane+: f32 x, y
// pane+: its global matrix, 3 x 4 by column, as moved for the screen's shape (coop_map_page.h kPaneMatrix, which
// GameHudBottom reads the game's HUD by; Longshot host/hos_wide_ui.c PANE_XX 0x28, the translation at PANE_X 0x4c)
inline constexpr std::uint64_t kPaneMatrix = 0x28;
inline constexpr std::uint64_t kPaneFlags = 0xa8;          // pane+: u32; bit 8 placed elsewhere, bit 20 tell the layout
// Row 434 (main+0x152c890, read for design-heart-ring-434 phase 0): pane+0x74 its own alpha (kPaneAlpha), +0x78 its
// alpha with its parents' as the last calc left it (what the draw uses).
inline constexpr std::uint64_t kPaneOwnAlpha = 0x74;
inline constexpr std::uint64_t kPaneDrawnAlpha = 0x78;
inline constexpr std::uint32_t kOwnAlphaUsed = 1u << 3;     // pane flags: own alpha folded into +0x78 (file bit 1)
inline constexpr float kDrawnMin = 0.001f;                   // the game's draw test (0x3a83126f at main+0x152c9fc)
// A text pane inside one of our part copies ("Pa_CoopName_0/T_Text_00"), set as the game's path text call sets each pane
// it matches (coop_pause_tab.h, the same calls run in the game for the pause pages' copies): f_8045b970 (kSetPaneText)
// takes no path, only a pane of the layout itself, so it set nothing on our labels (0.11.13 row 291).
inline constexpr std::uint64_t kPathFind = 0x43c4a0;       // (path, layout, &layout out) -> the name in the last part
inline constexpr std::uint64_t kPaneTable = 0x43c040;      // (layout + 0x40) -> its pane table
inline constexpr std::uint64_t kTablePane = 0x43e300;      // (table, name) -> the pane, 0 none
inline constexpr std::uint64_t kPaneSetMsg = 0x439520;     // (text pane, &{text, bytes, attributes}, 0)
inline constexpr std::uint64_t kPaneMsgAttrs = 0x10;       // text pane+: the message attributes it keeps
inline constexpr std::uint64_t kPaneTextWidth = 0x13c;     // text pane+: f32 the width its text was drawn
inline constexpr std::uint64_t kPaneTextBox = 0x134;       // text pane+: 4 f32 the game keeps for its text
                                                           //  (left, ?, width, height: docs/game-ui.md; row 429)
inline constexpr std::uint32_t kTextPaneKind = 2;          // pane flags bits 22..25: a text box
// Run-time gauges (R2/R3: a player without a pack copy), made as the status screen makes its own (f_834053e0 at
// 0x83405b70): the HUD's Pa_HeartGauge_00 part layout cloned (f_80791f70), a gauge object built on the clone
// (f_833db800) and set up (f_8078fd00: its 20 whole hearts Pa_NoGauge_00..19 and part hearts Pa_Gauge_00/01, each with
// its 0x78 controller in the layout's animation list). The gauge object's own update (vtable 0x84c011b8 slots 4/5,
// f_8019de20) reads Link's life from the game's data, so ours is taken out of that list at once (its base destructor
// f_80caaf70 only unlinks it) and its children are set with the game's own setters.
inline constexpr std::uint64_t kNew = 0x8005eca0 - 0x80020000;          // (align, bytes): the game's global new
inline constexpr std::uint64_t kClonePart = 0x80791f70 - 0x80020000;    // (0x98 object, part layout, name, 0, 0)
inline constexpr std::uint64_t kAttach = 0x80235dc0 - 0x80020000;       // ([parent+0x18], pane, parent)
inline constexpr std::uint64_t kGaugeMake = 0x833db800 - 0x80020000;    // (0x788 object, part layout)
inline constexpr std::uint64_t kGaugeSetUp = 0x8078fd00 - 0x80020000;   // (gauge, heap 0, 1)
inline constexpr std::uint64_t kGaugeUnlink = 0x80caaf70 - 0x80020000;  // (gauge): out of the animation list
inline constexpr std::uint64_t kHeartSet = 0x833dca10 - 0x80020000;     // (heart, 0 none / 1 empty / 2 full)
inline constexpr std::uint64_t kGaugeFrame = 0x833dcb60 - 0x80020000;   // (part heart, s32 HeartGauge frame)
inline constexpr std::uint64_t kCloneBytes = 0x98, kGaugeBytes = 0x788;
inline constexpr std::uint64_t kPartLayout = 0xa0;         // part pane+: its part layout
inline constexpr std::uint64_t kParentOwner = 0x18;        // pane+: what the attach call takes first
inline constexpr std::uint64_t kGaugeWhole = 0x30;         // gauge+: 20 whole hearts' controllers
inline constexpr std::uint64_t kGaugePart = 0x6c8;         // gauge+: the part heart's controller (then +0x6d0 a second)
inline constexpr std::uint64_t kHeartBase = 0x30;          // controller+: its BaseState animation (the setter's first)
inline constexpr std::uint64_t kHeartGauge = 0x58;         // controller+: HeartGauge (f_833dcb60)
inline constexpr std::uint64_t kPaneScale = 0x84;          // pane+: f32 scale x, y (after translate and rotate; NOT proven)
// (Row 434, pre-gate run 1: +0x84 is NOT the scale: it reads -72 x -72 on a calculated 144 x 144 heart, 0 before any
// calc, so a value the calc derives from the size. The pane's scale is +0x60, kPaneOwnScale: coop_map_icons.h
// kPaneScaleAt, proven by row 383's mark. The run-time gauges' writes here (off: they crash) do nothing lasting.)
inline constexpr std::uint64_t kPaneOwnScale = 0x60;
// No pack: the run-time name lines' text part, from the game's own Common archive (dump romfs UI/Layout2Archive/
// Common.Product.100 *.blarc, read with tools/puppet_pack/ui_pack.read_layout / part_layouts): MenuOverlay_00 (screens
// table UIScreen: LifetimeGroup Resident, ArchiveCategory Common) is the only layout with PaMenuCategory_00 parts
// (Pa_Category_00..03); PaMenuCategory_00's panes: RootPane, N_All_00, N_BgIn_00, N_Bg_00, P_MinusMenuBg_00,
// P_PlusMenuBg_00, N_MenuChangeTextIn_00, N_Text_00, T_Text_00, T_Text_01 (the same two text panes as
// PaEnemyLocation_00, the pack's line). MenuOverlay_00's own top-level text T_BtnL_00 tells its layout from another.
// PaEnemyLocation_00 itself is only in EnemyInfo_00 (Pa_Location_00/01), a screen that is NOT Resident.
inline constexpr const char* kBareScreen = "MenuOverlay_00";
inline constexpr const char* kBarePart = "Pa_Category_00";
inline constexpr const char* kBareCheck = "T_BtnL_00";
inline constexpr const char* kBareHide[] = {"N_BgIn_00", "N_Bg_00", "P_MinusMenuBg_00", "P_PlusMenuBg_00"};
}  // namespace addr

// Where the copies go, in the frame of their parent (N_ScaleL_00: the picture's top left corner, y up; the layout is
// 3840 x 2160). The game's own first heart is at (206, -154) there and its hearts are 78 apart, its rows 61
// (PaHeartGauge_00: Pa_NoGauge_00, Pa_Gauge_00 and Pa_Born_00 sit one heart and one row apart). Ours are kScale of that.
inline constexpr float kScale = 0.75f;                     // party_hud.py HEART_SCALE
inline constexpr float kFirstX = 206.0f - 78.0f * (1.0f - kScale) / 2.0f;
inline constexpr float kStepX = 78.0f * kScale;
inline constexpr float kStepY = 61.0f * kScale;
inline constexpr float kLabelHeight = 76.0f * kScale;      // party_hud.py LABEL_SIZE x LABEL_SCALE
// The lines are LEFT-aligned on the hearts' left edge, as 0.11.12's drawn blocks (coop_draw DrawHud at 8a99851f6: the
// name at the hearts' x, cut with "..." to 30% of the picture's width). The pack's text part (PaEnemyLocation_00) centres
// its text on the pane, so the pane's middle goes half the line's width right of that edge (LabelX). Until hud-fit-0120
// the middle was fixed (541): every line was centred over left-aligned hearts, and the longest one (16 W, "(talking)"
// and "Inside Ganondorf's Castle", 34.7 em) ran 81 px off the screen's left edge (gate-hud shot of 2f734963a, A).
inline constexpr float kLabelLeft = kFirstX - kStepX / 2.0f;   // the first heart's left edge
// The line's em in the parent's units: 14.0 to 15.0 px an em of the 1280 x 720 gate-hud shot of the 3840 layout
// ("Twenty 45/80" 6.27 em 91 px; "(talking)  Inside Ganondorf's Castle 13/40" 18.3 em 273 px; CoopNativeUi::Width with
// the game's font-medium.otf). The larger, so a line is never cut too late.
inline constexpr float kLabelEm = 45.0f;
inline constexpr float kLabelRoom = 0.3f * 3840.0f;            // a line at most 30% of the picture wide (0.11.12's)
inline constexpr float kBlockGap = 45.0f;   // between blocks: a name sits on its own hearts, apart from the hearts
                                            // above it (14 before: a name was as near the last block's hearts)
inline constexpr float kDefaultTop = -330.0f;              // under two rows of hearts and the magic bar
inline constexpr float kLayoutHeight = 2160.0f;
inline constexpr float kLayoutWidth = 3840.0f;

// Row 326 (owner 2026-11-28, split screen halves 8:9 with patch 0047): on a picture narrower than 16:9 Longshot draws
// the HUD's 3840 x 2160 canvas smaller (host/hos_wide_ui.c hos_wide_ui_tick: the projection's rows times k < 1) and
// moves the HUD's corner panes out to the picture's corners, up by 1080 (1/k - 1) and in at the sides; N_ScaleL_00
// moves with them. The game's HUD bottom (GameHudBottom) is a fraction of the canvas's 2160 from its 16:9 top (+1080);
// read as if N_ScaleL_00 still sat there, our blocks went up by that move, into the game's own hearts. So both are
// taken in N_ScaleL_00's frame as it is now: its global matrix's top-left (tx, ty) and scale (sx, sy), in the canvas's
// units, y up from its middle. The 16:9 picture (and a wider one: the HUD keeps the middle 16:9) has it at (-1920, 1080)
// scale 1, which gives the values before row 326 exactly.
struct ParentFrame {
    float left = -kLayoutWidth / 2, top = kLayoutHeight / 2;   // the parent's origin on the canvas (y up)
    float scale_x = 1.0f, scale_y = 1.0f;
};
// The frame from N_ScaleL_00's global matrix (m[0] sx, m[4] sy, m[9] tx, m[10] ty); the 16:9 one when the matrix is
// not believable (not finite, a scale outside 0.25..4, or an origin not in the canvas's top-left quarter or beyond it).
ParentFrame FrameFrom(const float m[12]);
// The picture's height and width in the parent's units: the parent sits at the picture's top-left corner (the HUD's
// corner panes are moved to it), and the picture is centred on the canvas's middle.
float PictureHeight(const ParentFrame& f);
float PictureWidth(const ParentFrame& f);
inline constexpr float kDimAlpha = 150.0f / 255.0f;        // a player not connected: as the drawn blocks (coop_draw)

// The module's game: the chat's, and a call with a float in s0.
class Game : public CoopNativeUi::Game {
public:
    virtual std::optional<std::uint64_t> CallFloat(std::uint64_t function, std::uint64_t x0, float s0) = 0;
};

// One other player.
struct Block {
    std::string text;            // the line over the hearts (name, place, voice)
    std::vector<int> hearts;     // quarters filled in each (CoopHudHearts::Quarters)
    bool dim = false;            // not connected (CoopHudDim): hearts and line at kDimAlpha
    bool double_defence = false; // the Great Fairy's double defence shown on these hearts (see kDefenceUpHash)
};

// PlayerStatus.IsDefenseUP (docs/items.md). Each player's game says its own as MOD_DATA coop/defence
// (CoopHud::SetOwnDefence); a block shows the rim when that player said it, or in co-op (the flag is shared, R::any)
// when our own flag is on: CoopHudHearts::ShowsDefence. In race mode only what each player said counts.
inline constexpr std::uint32_t kDefenceUpHash = CoopHudHearts::kDefenceUpHash;

// A player's hearts as the game sets its own: each whole heart's state (0 none, 1 empty, 2 full), and the part heart.
struct Plan {
    std::array<std::uint8_t, kHearts> whole{};
    int part_at = -1;        // the heart the part heart sits on, -1 none
    int part_quarters = 0;   // 1..3
    int hearts = 0;          // shown (at most kHearts)
    friend bool operator==(const Plan&, const Plan&) = default;
};
Plan PlanHearts(const std::vector<int>& quarters);

// HeartGauge's frame for 1..4 quarters on an animation with this last frame. The animation runs from a FULL heart at
// frame 0 to an EMPTY one at its last frame (PaHeartGaugeChildGauge_00's keys: 1.0 at 0, 0.0 at 100, a straight line;
// GlowGauge is its mirror), and the game rests its own part heart at last - GlowGauge's frame, GlowGauge at fraction x
// last (main+0x33bc8f0 and main+0x33bc830): last x (1 - quarters / 4), so 75, 50, 25, 0 of 100. (It was last x
// quarters / 4, a guess from the length alone: 3/4 drew as 1/4 and 1/4 as 3/4, the owner's rc0130-cand shot.) 0 with
// no last frame read. GlowGauge stands at the real life's fraction x its last frame, at rest too (main+0x1011760 from
// the draw's rest branch 0x2d7e6c): GlowGaugeFrame.
float GaugeFrame(int quarters, std::int32_t last_frame);
float GlowGaugeFrame(int quarters, std::int32_t last_frame);

// A hit as the game shows it (reports/hearts-fable-2.md section 3; the gauge's step main+0x17de20, its draw 0x2d7070):
// on a drop the SHOWN life (float quarters, gauge+0x750) is set to the OLD life (0x17e38c: w21, read from +0x754 at
// 0x17de60 before 0x17e37c stores the new life there), held kHitHoldMs (+0x764 = 30 frames, 0x17e304-0x17e328), then
// eased down to the real life (0x17e1f0-0x17e298): t = 1 - 0.85^frames, shown + t x (real - shown) - frames x 0.001,
// never below real. While it is above, the part heart stands at the shown life's heart with HeartGauge at the shown
// fraction, GlowGauge at the REAL fraction in that heart (0 when the real life is in an earlier heart), GlowState 1 and
// Glow stopped at 0 (0x2d77f8-0x2d78c8, 0x2d7c04-0x2d7c74, vtable +0x60 = 0x2d5eb0).
inline constexpr std::uint64_t kHitHoldMs = 1000;   // 30 frames at 30 a second
inline constexpr float kHitGlowState = 1.0f;        // GlowState while the shown life is above the real (0x2d5eb0, w1 = 1)
float EaseShown(float shown, int real, float frames);
// The heart a (shown) life in quarters stands on: its last heart with anything in it (0 for none); and that life's fill
// of heart `heart` (0..1).
int ShownHeart(float life);
float FillOf(float life, int heart);

// Low life, as the game's own pinching hearts start (the original game's rule, Health_IsCritical: at most 1 heart left
// with up to 5, 1 1/2 with up to 10, 2 with up to 15, 2 3/4 above; not read from this game yet). Nothing left (0) is
// not low: the player is down.
bool LowLife(int life_quarters, int max_quarters);
// The heart a change of life glows on (damage: the heart that lost, heal: the heart that filled), -1 none.
int GlowHeart(int was_quarters, int now_quarters, int hearts);
// The frame of a played animation `ms` after it began, at the layouts' 30 frames a second: held at `last` (once), or
// round again (`loop`).
float PlayedFrame(std::uint64_t ms, std::int32_t last, bool loop);
inline constexpr std::uint64_t kGlowMs = 600;     // a glow's time when its animation has no last frame we could read
// GlowState while a RISE glows: main+0x33bc830 (vtable 0x4be1298 +0x68) sets GlowState 3, plays HeartNoticeLoop and
// stops Glow at 0; the game calls it only for the item heal preview (0x17e90c-0x17eb34), never on a hit. Ours keeps
// GlowState 3 with Glow played for a rise only (the game's heal side is not read); a drop uses kHitGlowState.
inline constexpr float kGlowState = 3.0f;

// Row 434 (rows 379 + 434, reports/design-heart-ring-434.md "calculated before drawn"): the module never makes one of
// our panes visible in play. The game's calc (main+0x1526240) skips a hidden pane, and our hook runs after the calc and
// before the draw, so a pane made visible in the hook is drawn that frame from its LAST calc: a never-calculated one at
// the canvas centre, scale 1. Each pane of ours stays visible (calculated every frame) and is lit and put out by its own
// alpha alone (kPaneAlpha; a part's own alpha 0 hides its whole part: main+0x152c890, phase 0 of the design). A pane an
// older pack stores hidden is made visible ONCE at own alpha 0 ("primed") the first time it is to be lit, and lit from
// the next step on (a calc in between): one possible stale frame per pane per layout, with an old pack only.
struct Lit {
    int vis = -1;               // -1 not read yet, 0 stored hidden (not primed), 1 visible, 2 primed at step `primed`
    std::uint64_t primed = 0;   // the step it was primed at
};

// Where a heart of a block goes, and a block's height, in the parent's frame; `top` is the block's top edge.
std::array<float, 2> HeartAt(float top, int index);
float BlockHeight(int hearts);
// Settings > Map > Party health "Bar" (LICHII_COOP_PARTY_BAR): a slot's hearts give way to the pack's copy of the game's
// magic gauge PaMpGauge_00 (party_hud.py bar, Pa_CoopBar_<slot>), its fill stopped at life / most life with the calls the
// game sets its magic with (coop_rogue_hud.h Bar). Its body W_GaugeSh_00 at full length, from the part's origin:
inline constexpr float kBarBodyLeft = -218.0f, kBarBodyRight = 614.0f;
inline constexpr float kBarScale = 0.5f;                  // party_hud.py BAR_SCALE
inline constexpr float kBarRow = 40.0f, kBarGap = 23.0f;  // the bar's row, and the gap under it
// (a block is 120 units, whole pixels at 1280 x 720 (3 a px) and 1920 x 1080 (2 a px): every bar gets the same edges)
// The body's soft end and a capital's own space before its stem are not the same: at kLabelLeft the bar was seen to start
// 2 px right of the name's first letter at 1280 x 720 (3 units a px), so it goes this much further left.
inline constexpr float kBarNudge = 6.0f;
float BarBlockHeight();                       // the name line, the bar's row and the gap: less than one row of hearts
std::array<float, 2> BarAt(float top);        // the part's place: under the name, its seen left end at the first letter's
float BarRight();                             // the body's right edge
// Where the fill stops: full at 0, empty at `last`. No hearts known: empty.
float BarFrame(const std::vector<int>& quarters, std::int32_t last);
// As the game's pane mover (f_8022a3e0): the pane's own x, y, then its layout is told (also CoopRogueHud::Place).
bool MovePane(CoopNativeUi::Game& game, std::uint64_t pane, const std::array<float, 2>& at);

// The first block's top from the bottom of the game's own HUD (GameHudBottom: a fraction of the canvas's 2160 down
// from its 16:9 top), in the parent's frame `frame` as it is now (row 326); kDefaultTop none or not on the picture.
// `own`: our own line ("You" and our voice state) goes first, so the blocks start one line lower.
float TopFrom(std::optional<double> game_hud_bottom, bool own = false, const ParentFrame& frame = {});

// A line as it shows: cut at its end with "..." to `room` (CoopNativeUi::Width, the game's font), so every line is
// on the picture whatever the name, voice words, place and language; at least "...". kLabelRoom on the 16:9 picture;
// LabelRoom(frame) 30% of the picture's width as it is now (row 326).
std::string FitLabel(const std::string& text, float room = kLabelRoom);
float LabelRoom(const ParentFrame& frame);
// The dark band behind our light text (bright snow and grass took it): the game's own PaMenuMessage_00, whose picture
// P_MessageBase_00 (MenuMessageBase_00, 1467 x 240) is black, one picture stretched to any size. Its alpha rises from 0
// at each side to 0.73 at 14% and is even (0.8 and up) from a quarter in; the top 33 and bottom 31 of its 240 rows are
// clear. So it is larger than what it is to darken: kBackInnerX of its width and kBackInnerY of its height.
// (Not PaImportantInfo_00's W_Bg_00, as before NEXT306: that window's picture is full dark in its middle alone and was
// drawn over a part of the size asked for, a dark block about 90 px wide whatever the text.)
inline constexpr float kBackInnerX = 0.72f, kBackInnerY = 0.72f;
inline constexpr float kBackPad = 10.0f;        // the band over the first line's top and under the last one's bottom
inline constexpr const char* kBackPicture = "/P_MessageBase_00";
inline constexpr const char* kBackText = "/T_Message_00";   // the part's own text: never shown
struct Backing {
    std::array<float, 2> at{}, size{};   // the pane's middle and the picture's size
    bool operator==(const Backing&) const = default;
};
// The band behind the box left..right, bottom..top (y up), its middle on the box's.
Backing BackingFor(float left, float right, float bottom, float top);
// What the game's SetSize does to `pane`: the size kept at +0x58, then the game's own "size changed". Not a call of
// SetSize itself: it takes the size in s0 and s1, and a call of ours gives s0 alone. False when it was not kept.
bool SizePane(Game& game, std::uint64_t pane, const std::array<float, 2>& size);
// The band's part made ready: its own text hidden, its picture at full alpha (stored at 0.5, too light on snow).
bool ReadyBack(Game& game, std::uint64_t picture, std::uint64_t text);

// Where a line's pane goes so its (fitted) text starts at kLabelLeft: the pane's middle, in the parent's units.
float LabelX(const std::string& fitted);
// "+N" for the players not shown (no slot or no room left on the picture); "" none.
std::string MoreText(std::size_t hidden);
// How many of the blocks (their heart counts, in order) are shown from `top` down: at most `slots`, every one on the
// picture, and when some are left out the "+N" line under them too (0.11.12's rule, CoopHudLayout::BlocksThatFit).
std::size_t BlocksThatFit(float top, const std::vector<int>& hearts, std::size_t slots, const ParentFrame& frame = {});
std::size_t HeightsThatFit(float top, const std::vector<float>& heights, std::size_t slots, const ParentFrame& frame = {});

// design-enemy-health-display phase 1 (reports/design-enemy-health-display.md): our Z-target's hearts (the probe's read,
// coop_enemy_hp.h) as one more block of the SAME heart parts, at the top middle of the picture. Phase 3: in the pack's
// own set for it (party_hud.py foe_names, Pa_CoopFoe*), beside any number of players; an older pack without that set
// shows no foe (the borrowed last player slot of phase 1 is gone). Its hearts sit in
// two rows of 10 at kScale, their first row level with the game's own (kFoeRowY), centred on the picture through
// N_ScaleL_00's frame (row 326: 16:9, wider, 8:9 halves) and never left of kFoeClearX (the game's own row of 10 on a
// narrow picture). Its only line is "x<per>" when a quarter counts per > 1 points, centred over the hearts.
struct Foe {
    std::vector<int> hearts;   // quarters filled in each (CoopEnemyHp::HeartQuarters)
    int per = 1;               // life points a quarter: > 1 -> the line says "x<per>"
    std::uint32_t id = 0;      // the target's actor id (another target: no glow or ease carried over)
};
inline constexpr float kFoeRowY = -154.0f;                              // the game's own first row of hearts
inline constexpr float kFoeClearX = 206.0f + 78.0f * 9.5f + kStepX / 2.0f;   // right of the game's own row of 10
std::string FoeText(int per);
// The block top HeartAt takes for the foe (its first row at kFoeRowY), and its first heart's left edge.
float FoeTop();
float FoeLeft(int hearts, const ParentFrame& frame = {});

class Hud {
public:
    // Each frame on the game's thread: the blocks shown on the game's HUD. False when the HUD has no copies of ours
    // (an older pack) or is not there now: the other players' hearts are hidden then (nothing is drawn instead).
    // `log` gets a line for each thing learnt once (found or not, last frames).
    // `now_ms` (any steady clock) plays the glow on a change of life and the pinch at low life.
    // `own`: our own line over the blocks ("You", our voice state as words), "" none; shown only with blocks.
    bool Step(Game& game, const std::vector<Block>& blocks, std::optional<double> game_hud_bottom,
              std::vector<std::string>* log = nullptr, std::uint64_t now_ms = 0, const std::string& own = {},
              const Foe* foe = nullptr);
    bool native() const { return native_; }
    // design-enemy-health-display: the last Step showed `foe` (false: none given, no HUD, or a pack without Pa_CoopFoe*).
    bool foe_shown() const { return foe_shown_; }
    // tag-hud-0130: what the shown lines and hearts cover after the last Step, on the canvas (centre 0, y up, 3840 x
    // 2160; N_ScaleL_00's frame applied): from the picture's left edge to the widest line or heart row, from our own
    // line's top to the last line's bottom. Nothing when none is shown. The name tags keep out of it.
    struct Covered {
        float left = 0.0f, right = 0.0f, bottom = 0.0f, top = 0.0f;
    };
    std::optional<Covered> covered() const { return covered_; }
    // A test's switch (COOP_TEST_PARTY_HUD_NO_PACK=1, scenario hs-party-hud-probe): the pack's panes are not looked
    // for, so a game with the pack shows what a game without it shows (run-time gauges, no name lines).
    void IgnorePack(bool ignore) { ignore_pack_ = ignore; }
    // Run-time gauges and name lines (MakeLive, MakeLiveName: the game's part clone f_80791f70 on the HUD's
    // Pa_HeartGauge_00 / a text part) for players past the pack's slots. OFF in the module (party-hud-crash-c126,
    // reports/party-hud-crash-c126-4.md): the game calls that clone only inside a screen's own set-up, while its
    // layout's archive is built; called from the module afterwards it read data that was no longer the layout's, and
    // every game that ran it crashed in it (6 of 6, at menu -> loading, at a load's end and at play's start). With it
    // off the pack's slots show (hearts and names) and the rest go to "+N", as in 0.11.12. On only in the tests of the
    // clone path itself (tests/hookshot/party_hud_test.cpp), until a clone made in the screen's own set-up is proven.
    void AllowRunTimeClones(bool on) { clones_ = on; }
    // Party health "Bar": the others' health as one bar each, from the next Step on (both ways). A pack without the bars,
    // or a bar whose fill is not found, keeps the hearts (logged once a layout); so does a run-time gauge.
    void ShowBars(bool on) { bars_ = on; }
    // Row 434 watch (log only, reports/design-heart-ring-434.md phase 1): a line when one of our parts or the game's
    // Pa_Born_00 is drawn (visible, alpha with its parents' > 0) while we hold it out, with its name, the pause menu's
    // state (`menu_state`, the tab strip's), its own alpha and scale, our last set animation frames and N_ScaleL_00's
    // frame; and once per pause close (the strip leaving state 3) whether any of ours is drawn. At most kWatchLines lines
    // a session. Call it each frame after Step.
    void Watch(Game& game, int menu_state, std::vector<std::string>* log);
    static constexpr int kWatchLines = 8, kWatchCloses = 16;
    static constexpr float kCentreBox[2] = {200.0f, 150.0f};   // AtCentre: half width and height round the canvas centre

private:
    struct Pane {
        std::uint64_t pane = 0;
        std::uint64_t base = 0, heart = 0, gauge = 0;   // its animations
        std::int32_t gauge_last = 0;
        std::uint64_t glow_gauge = 0;                   // the part heart's GlowGauge (0: not there or a whole heart)
        std::int32_t glow_gauge_last = 0;
        float glow_gauge_at = -1.0f;
        std::uint64_t glow_state = 0, glow = 0, pinch = 0;   // the glow and pinch animations (0: not there)
        std::int32_t glow_last = -1, pinch_last = -1;
        float glow_state_at = -1.0f, glow_at = -1.0f, pinch_at = -1.0f;
        // Double defence's look: DefenceBorn (0: not there), at its last frame with it, 0 without
        std::uint64_t defence = 0;
        std::int32_t defence_last = 0;
        float defence_at = -1.0f;
        Lit lit;                                        // row 434: visible (calculated); lit = own alpha > 0
        float alpha = -1.0f;
        int state = -1;
        float frame = -1.0f;
        std::array<float, 2> at{};
        bool placed = false;
    };
    struct Label {
        std::uint64_t pane = 0;
        Lit lit;
        float alpha = -1.0f;
        bool placed = false;
        std::array<float, 2> at{};
        std::string text;
        bool has_text = false;
        std::array<std::uint64_t, 2> boxes{};   // its text panes T_Text_00, T_Text_01 (0: not found)
        bool said_set = false, said_width = false;   // (logged once per layout)
        int drawn_frames = 0;                        // frames since the text was set, until its width is logged
    };
    bool Find(Game& game, std::uint64_t layout, std::vector<std::string>* log);
    void Hide(Game& game, Pane& p);
    void Hide(Game& game, Label& l);
    // Row 434: a pane lit at its own alpha `want` (0: put out), never shown while lit (Lit). `alpha` is the own alpha
    // last set.
    void Light(Game& game, std::uint64_t pane, Lit& lit, float& alpha, float want);
    int watch_lines_ = 0, watch_closes_ = 0, watch_state_ = -1;
    std::vector<std::string> watch_close_;   // our parts drawn during this pause close
    std::vector<float> watch_held_;          // each watched part's held alpha the frame before
    std::string Drawn(Game& game, std::uint64_t pane, const char* name, float held, int menu_state);
    int primed_ = 0;               // row 434: panes primed on this layout (an older pack), logged once per layout
    bool said_primed_ = false;
    void Set(Game& game, Pane& p, int state, float frame, const std::array<float, 2>& at, float alpha);
    // `hit`: the shown life is above the real one (kHitGlowState, Glow at 0), over `glowing`.
    void Effects(Game& game, Pane& p, bool glowing, std::uint64_t glow_ms, bool pinch, std::uint64_t now_ms,
                 bool defence, bool hit = false);
    static void StopAt(Game& game, std::uint64_t anim, float& had, float frame);
    // A line at height `y` (its middle), left-aligned at kLabelLeft and fitted to kLabelRoom.
    // `centre`: the line's middle at that x instead (the foe's), and not counted in covered().
    void SetLabel(Game& game, std::size_t index, const std::string& text, float y, float alpha,
                  std::vector<std::string>* log, std::optional<float> centre = std::nullopt);
    // The dark band behind the foe's line. A pack without it: nothing. (The pack's Pa_CoopBack_0, behind the other
    // players' set, is never lit: the owner wants no band there, 0.15.2.)
    struct Back {
        std::uint64_t pane = 0, picture = 0;   // the part, its W_Bg_00
        Lit lit;
        float alpha = -1.0f;
        std::optional<Backing> now;
    };
    Back foe_back_;
    void FindBack(Game& game, Back& back, const char* part);
    void SetBack(Game& game, Back& back, const std::optional<Backing>& want);
    int ShowHearts(Game& game, int s, const std::vector<int>& quarters, const std::string& who, float top, float dx,
                   float alpha, bool defence, std::uint64_t now_ms, std::vector<std::string>* log);
    // design-enemy-health-display phase 3: the enemy hearts' own set (hearts_/gauges_/glows_ [kSlots], labels_ after
    // our own line), looked for once a layout at the first foe; shown, and hidden again when no foe comes.
    bool FindFoe(Game& game, std::vector<std::string>* log);
    void HideFoe(Game& game);
    void StepFoe(Game& game, const Foe& foe, std::uint64_t now_ms);
    bool foe_shown_ = false;
    bool foe_looked_ = false, foe_found_ = false, foe_lit_ = false;
    bool foe_left_ = false;   // lit when the layout was found again: put out by the next Step
    struct Bar {
        std::uint64_t pane = 0, fill = 0, trace = 0, max = 0;   // (trace, max: 0 not found, left as they are)
        std::int32_t fill_last = 0, trace_last = 0, max_last = 0;
        float fill_at = -1.0f, trace_at = -1.0f, max_at = -1.0f;
        Lit lit;
        float alpha = -1.0f;
        std::array<float, 2> at{};
        bool placed = false;
    };
    std::array<Bar, kSlots> bar_{};
    bool bars_ = false, bars_looked_ = false, bars_found_ = false, bars_lit_ = false;
    bool FindBars(Game& game, std::vector<std::string>* log);
    void ShowBar(Game& game, Bar& bar, const std::vector<int>& quarters, float top, float alpha);
    void HideBar(Game& game, Bar& bar);
    std::uint64_t TextPane(Game& game, std::uint64_t layout, const std::string& path, std::string& why);
    std::uint64_t PathPane(Game& game, std::uint64_t layout, const std::string& path, std::string& why);
    // Row 434 watch: the game's own heart parts under Pa_HeartGauge_00 on this layout (Pa_NoGauge_00..19, Pa_Gauge_00/01,
    // Pa_Born_00; read only), by their path.
    std::vector<std::pair<std::string, std::uint64_t>> game_hearts_;
    int game_lines_ = 0;
    // heart-ring-434-2: where the last calc put a pane, from its global matrix (+0x28): the column lengths (its scale on
    // the canvas) and its place; all 0 = never calculated. AtCentre: never calculated, or placed near the canvas centre.
    bool AtCentre(Game& game, std::uint64_t pane);
    std::string Pose(Game& game, std::uint64_t pane, const std::string& path);
    static void Alpha(Game& game, std::uint64_t pane, float& had, float alpha);
    std::uint64_t Name(Game& game, const std::string& text);

    std::optional<Covered> covered_;
    float cover_right_ = 0.0f;     // this Step: the right edge of what is shown, in the parent's units
    void CoverHearts(int hearts);
    int slots_ = 0;                // the pack's complete slots on this layout (an older pack: fewer than kSlots)
    bool said_loading_ = false;    // the last scene-load state logged (CoopNativeUi::SceneLoading)
    std::uint64_t layout_ = 0;     // the layout the panes below were found on (the HUD made again: found again)
    bool native_ = false;
    std::uint64_t block_ = 0;      // guest memory of ours: a name's scratch, then the lines' texts
    std::array<std::array<Pane, kHearts>, kSlots + 1> hearts_{};   // (the last: the enemy hearts', FindFoe)
    std::array<Pane, kSlots + 1> gauges_{};
    struct Glow {
        std::string who;          // whose life it was (another player in the slot: no glow for the move)
        int life = -1;            // their last life in quarters, -1 none
        int heart = -1;           // glowing on this heart since `since` (a rise only)
        std::uint64_t since = 0;
        float shown = -1.0f;      // a drop: the shown life in quarters while above `life` (EaseShown), -1 none
        std::uint64_t hold_until = 0, eased_at = 0;
        std::string said;         // the part heart's last log line (one per change)
    };
    std::array<Glow, kSlots + 1> glows_{};
    std::array<Label, kSlots + 3> labels_{};   // then "+N", then our own line, then the enemy hearts' "xN"
    // Row 411: each line's text slots (kLabelTexts a line, used in turn: a text box keeps the pointer, so a line is
    // never rewritten under the box showing it or that showed it a moment ago); kept over Find (a layout found again
    // may still be drawn), with the clock they go by.
    std::array<CoopTextSlots::Rotation<kLabelTexts>, kSlots + 3> label_texts_{};
    std::uint64_t steps_ = 0, now_ms_ = 0;

    // A run-time gauge (a slot past the pack's, or every slot without a pack): made the first time a player needs it,
    // never in solo. It hangs in the HUD's layout: when that layout goes (scene, title, HUD made again) its panes go with
    // it and ours are forgotten (Drop), never freed (the gauge object and clone, 0x820 bytes, stay: freeing them while
    // a layout could still hold the clone's panes would be worse than that).
    struct Live {
        bool tried = false;
        std::uint64_t obj = 0, gauge = 0, root = 0;
        std::array<std::uint64_t, kHearts> whole{}, at{};   // controllers, and their part panes in the clone
        std::uint64_t part = 0, part_pane = 0, part2_pane = 0;
        std::int32_t gauge_last = -1;
        std::array<int, kHearts> state{};
        int part_frame = -1, part_on = -1;
        Lit lit, part_lit;
        float alpha = -1.0f, part_alpha = -1.0f;
        std::array<float, 2> root_at{};
        bool placed = false;
        std::uint64_t name_root = 0;                  // its name line's clone root (MakeLiveName; 0: none)
        std::array<std::uint64_t, 2> name_boxes{};    // and its text panes, given back to labels_ on a kept layout
    };
    bool MakeLive(Game& game, int slot, std::vector<std::string>* log);
    void StepLive(Game& game, int slot, const Plan& plan, float top, float alpha);
    void HideLive(Game& game, Live& v);
    void MakeLiveName(Game& game, int slot, std::vector<std::string>* log);
    void Drop(Game& game);
    std::uint64_t gauge_part_ = 0;   // the HUD's Pa_HeartGauge_00 part layout (0: no run-time gauges)
    std::uint64_t parent_ = 0;       // N_ScaleL_00
    std::uint64_t frame_pane_ = 0;   // N_ScaleL_00 whether run-time clones are on or not: its frame (row 326)
    ParentFrame frame_{};            // its frame this frame (the 16:9 one until read)
    ParentFrame said_frame_{};       // the frame last logged
    bool frame_said_ = false;
    int frame_says_ = 0;
    bool ignore_pack_ = false;
    bool clones_ = false;          // AllowRunTimeClones
    std::uint64_t name_part_ = 0;    // the pack's line of the game's text (PaEnemyLocation_00), else the game's (kBarePart)
    bool name_bare_ = false;         // name_part_ is the game's kBarePart: its backing panes are hidden on each clone
    std::uint64_t BarePart(Game& game, std::uint64_t hud_layout, std::string& why);
    std::array<float, 2> source_at_{};   // Pa_HeartGauge_00's place there
    std::array<Live, kSlots> live_{};
    std::uint64_t live_layout_ = 0;  // the layout live_ hangs in
};

// Test builds, COOP_TEST_PARTY_HUD=1 (scenario hs-party-hud): the blocks of four made-up players, their life going
// down a quarter of a heart every kTestStepMs and round again, so one game alone shows every fill on screenshots;
// the third ("Three") not connected (dimmed); the second has the longest line a player can have (it must fit).
inline constexpr std::uint64_t kTestStepMs = 1500;
std::vector<Block> TestBlocks(std::uint64_t now_ms);
// Our own line then ("You" and a voice state), so the shot shows it over the blocks.
std::string TestOwn();

}  // namespace CoopPartyHud
