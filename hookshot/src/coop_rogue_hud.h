// SPDX-License-Identifier: GPL-3.0-or-later
//
// Trial of Courage: the run HUD (reports/design-rogue-levelup.md 4.2; phase P2) and the text screen it shares with the
// result card (coop_rogue_result.h).
//
// The pack's CoopRogueHud_00 (tools/puppet_pack/rogue_ui.py) is the game's mini-game timer layout MiniGameTimer_00 (its
// frame W_Base_01 and the time T_NumLoop_00 in the game's Number font) with three copies of its own text pane T_Good_00
// under the frame (T_RogueHud_00..02: wave and level, a wait's second line, my picks), on a screen of the banner's class UISimpleInfoScreen
// (reads no pad, fills nothing). It is made with the pick screen when I arrive in the arena and unloaded at my run's
// end (coop_rogue_levels.cpp, coop_rogue_screens.h Lifetime), opened 'direct' (slot 5 mode 3: up at once) and written
// each frame on the game's thread: "12:34", "Wave 7   Level 5   34 / 60", "", "Bomb Bloom 2, Heart Container 1 +3".
// Found by the class's vtable AND our own pane T_RogueHud_00 (no game screen has it); never a screen not ours.
//
// P5 (design-rogue-levelup, the party level BAR): the pack puts a part of the game's magic gauge PaMpGauge_00 under the
// first line (Pa_RogueBar_00, stored hidden). Its fill is the way the game's own status screen drives the magic gauge
// (reports/read-rogue-icon-set.md part 2: f_802ee1f0 stops the CODE-made animation FunctionalAnimGaugeRatio at
// last x (1 - value/last), FULL at frame 0, EMPTY at its last frame; the plain GaugeRatio is only played, never driven).
// Bar finds FunctionalAnimGaugeRatio (and FunctionalAnimTraceRatio, the drain trail, stopped at the same place) by path
// with the layouts' animation lookup, stops GaugeMax at its last frame (the gauge's full length), and shows the part
// only after the fill was stopped once. audit-trial-run-0144 F14 (LOG "no FunctionalAnimGaugeRatio in Pa_RogueBar_00"):
// the lookup lists only the layout file's animations; the two Functional ones are made in code by the layout build's
// "TraceGauge" part (f_8078e3a0: +0x18 its pane's name, +0x28 the fill, +0x30 the trail) and kept on the SCREEN's list
// of such parts (f_80459730 builds it: head screen+0x40, first at +0x48, each linked at part+8; a layout's screen is at
// layout+0x28: the status screen's f_833ddce0 finds its Pa_MpGauge_00 there by name). So the lookup first, then that
// TraceGauge named Pa_RogueBar_00 on the screen of the HUD's layout, then on that of the bar part's own layout. No fill found either way, no float calls, or a pack before P5: the bar stays hidden and
// the numbers line is the level (the design's fallback), said once in the log.
//
// design-trial-hud-icons-0152 Phase 1 (owner: "instead of the names at the top, we should also have their icons"): the pack
// copies PlayerStatus_00's Pa_SelectItem_00 (the game's own HUD item button, a PaItemBtn_00 part) kMaxIcons times at
// most into the HUD as Pa_RogueIcon_00.. (stored hidden), in one row where the picks line was; line T_RogueHud_02 sits
// at the row's right end and shows only "+k". SlotsFor turns my picks into the slots (pure); Icons puts each slot's
// picture with the game's own picture object (coop_native_icon.h, the name the pick card shows), its level in the
// button's own count digits T_ItemNum_00 (none for a one-level row, as the game shows no count on single items), shows
// the used slots and hides the rest, writing only what changed. No icon panes (an older pack), no picture heap or a
// row with no picture: the names line as before (Fit), said once.
#pragma once

#include <array>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "coop_native_ui.h"
#include "coop_rogue_run.h"
#include "coop_text_slots.h"

namespace CoopRogueHud {

inline constexpr const char* kScreen = "CoopRogueHud_00";
inline constexpr const char* kOwnPane = "T_RogueHud_00";    // only our layout has it (how the screen is found)
inline constexpr const char* kTimePane = "T_NumLoop_00";
inline constexpr int kLines = 3;                            // rogue_ui.HUD_LINES
// A line's width in CoopNativeUi::Width units (hundredths of an em): the line box is 1600 wide at the font's size 44
// (36 em), less a margin.
inline constexpr std::size_t kLineWidth = 3400;
std::string LinePane(int line);                             // "T_RogueHud_01"
std::vector<std::string> Panes();                           // the time, then the lines (TextsFor's order)

// The run's clock as the HUD shows it: "0:00", "12:34", "1:02:03".
std::string Clock(std::uint32_t ms);
// Items joined by ", " while the line stays within width (CoopNativeUi::Width), the rest as " +N".
std::string Fit(const std::vector<std::string>& items, std::size_t width);

struct Words {   // (the glue gives them through CoopI18n::Tr)
    std::string wave = "Wave", level = "Level", ready = "Get ready!", join = "You join at the next wave";
};
// design-trial-run-pages-0153: what my world waits for, said on the HUD's first line. choosing: the party's pause is
// another player's pick (names: theirs). gather: I am in the arena first (count: the players still on their way, names:
// those of them that have one: a split-screen seat is in the count only). joining: I came while a wave ran and am in from
// the next (names: who is choosing, "" none). shrine (design-trial-six-merge-0153 section 2; the lowest: only when nothing
// above is on): 'line', ready to show, in place of the wave.
struct Status {
    enum class Kind : std::uint8_t { none, choosing, gather, joining, shrine };
    Kind kind = Kind::none;
    std::vector<std::string> names = {};
    int count = 0;
    std::string line = {};
};
// When the HUD is wanted: in the arena from the gather to the end of the waves; or waiting there for the next wave.
bool Want(CoopRogue::RunState state, bool in_arena, bool waiting, bool left);
// The gather's first line: "Waiting for Saria" (one, with a name), "Waiting for 2 players"; nobody: words.ready.
std::string GatherLine(const Status& status, const Words& words);
// "Saria is choosing", "Saria, Ruto are choosing" while the line fits, else "3 players are choosing"; no name: "".
std::string ChoosingLine(const std::vector<std::string>& names);

// What the HUD shows: [time, wave and level line, second line, my picks line] (pure, tested). A status' line is in place
// of the wave; the second line is empty while I play: the level bar stands there (fix-trial-level-bar-0152). In the gather and while joining there is no level and no pick of mine yet: the second line names who the
// gather waits for (more than one), or says when I join. icons_more (Phase 1 icons): my picks
// are the HUD's buttons, so the picks line is only "+k" for the rows past them ("" none); none: the names line (Fit).
std::vector<std::string> TextsFor(const CoopRogue::RunInfo& run, const std::vector<std::string>& picks,
                                  const Words& words, std::optional<int> icons_more = std::nullopt,
                                  const Status& status = {});

// ---- design-trial-hud-icons-0152 Phase 1: my picks as the game's HUD item buttons ----
inline constexpr int kMaxIcons = 10;                                    // rogue_ui.HUD_ICON_MAX
std::string IconPath(int slot);                                         // "Pa_RogueIcon_03" (rogue_ui.HUD_ICON)
inline constexpr const char* kIconPicturePart = "Pa_ReplaceIcon_00/P_ReplaceIcon_00";   // (the picture object's layout)
inline constexpr const char* kIconPicture = "N_ReplaceIcon_00";         // PaItemBtn_00's picture node
inline constexpr const char* kIconCountNode = "N_Num_00";               // ... its count node
inline constexpr const char* kIconCount = "T_ItemNum_00";               // ... its count digits
struct Slot {
    std::string picture;   // the texture name (the pick card's own: CoopRoguePickUi::PictureFor)
    std::string level;     // the count digits ("" none: a one-level row)
    std::uint8_t id = 0;
    bool operator==(const Slot&) const = default;
};
struct SlotList {
    std::vector<Slot> shown;   // the first slots, in first-taken order
    int more = 0;              // the rows past them ("+k")
    bool text = false;         // the names line instead (no slots, or a row with no picture: one rule, no mixed row)
    bool operator==(const SlotList&) const = default;
};
// What SlotsFor needs of a table row (CoopRogueLevel::Row's).
struct RowInfo {
    int max_level = 1;
    bool combo = false;
    std::uint8_t partner_a = 0, partner_b = 0;
    bool filler = false;
};
using FindRow = std::function<std::optional<RowInfo>(std::uint8_t id)>;
using PictureOfRow = std::function<std::string(std::uint8_t id, int level)>;   // "" none
// My picks (row id, level; first-taken order) as the row of buttons (pure, tested): a combo I own takes the place of
// its partner that came first and both partners are dropped; an effect row is its own slot; a filler or an unknown id
// (another version) is no slot; level digits only when the row's max level is over 1; the first 'slots' shown, the
// rest counted in more; slots 0 or any row with no picture: text.
SlotList SlotsFor(const std::vector<std::pair<std::uint8_t, std::uint8_t>>& rows, const FindRow& find_row,
                  const PictureOfRow& picture_of, int slots);

// design-trial-momentum-0153: my Momentum as one more button right after the last pick (the Bunny Hood, the level in its
// digits; design-trial-six-merge-0153 2: the row's one status button), so no pick's button ever moves for it. Level 0, no
// button left ('slots' all picks) or the names line: the list as it is.
inline constexpr const char* kMomentumPicture = "Armor_Child_Mask_Bunny";
SlotList WithMomentum(SlotList list, int level, int slots);

// ---- P5: the level bar ----
inline constexpr const char* kBarPane = "Pa_RogueBar_00";   // rogue_ui.HUD_BAR
namespace addr {   // (1.1.1's main; the same calls as coop_party_hud.h's hearts)
inline constexpr std::uint64_t kAnimFind = 0x43d870;        // (layout, "part/animation") -> animation, 0 none
inline constexpr std::uint64_t kAnimPlayer = 0x20;          // animation+: its player
inline constexpr std::uint64_t kAnimLastFrame = 0x2d1340;   // (player) -> s32 its last frame
inline constexpr std::uint64_t kAnimStopAt = 0x2d2d90;      // (animation, s0 frame): stopped at that frame
inline constexpr std::uint64_t kPaneShow = 0x8022aea0 - 0x80020000;   // (pane, 0/1)
// F14: the game's TraceGauge part (made in f_80790920's "TraceGauge" branch: its vtable [0x84cb7290] + 0x10).
inline constexpr std::uint64_t kTraceGaugeVtable = 0x84c416a8 - 0x80020000;
inline constexpr std::uint64_t kLayoutScreen = 0x28;  // layout+: the screen it belongs to
inline constexpr std::uint64_t kScreenParts = 0x40;   // screen+: the parts list's head (its first at head+8)
inline constexpr std::uint64_t kPartLink = 0x8;       // part+: its link (next at link+8)
inline constexpr std::uint64_t kPartName = 0x18;      // part+: char* the name of the pane it drives
inline constexpr std::uint64_t kGaugeFill = 0x28;     // TraceGauge+: FunctionalAnimGaugeRatio
inline constexpr std::uint64_t kGaugeTrace = 0x30;    // TraceGauge+: FunctionalAnimTraceRatio
inline constexpr std::uint64_t kPathFind = 0x43c4a0;  // (path, layout, &layout out) -> the name in the last part
inline constexpr int kMaxParts = 256;                 // (a walk never longer: a list we misread ends there)
}  // namespace addr
inline constexpr const char* kBarFill = "FunctionalAnimGaugeRatio";
inline constexpr const char* kBarTrace = "FunctionalAnimTraceRatio";
inline constexpr const char* kBarMax = "GaugeMax";
// The fill's frame for xp of need on an animation with this last frame: last x (1 - xp/need), full at 0 (need 0: full).
float BarFrame(std::uint32_t xp, std::uint32_t need, std::int32_t last);

// The bar on the HUD's layout (the game's thread only). Step each frame the HUD is open with its layout (0: closed or
// gone: everything found is forgotten, found again on the next layout).
class Bar {
public:
    static constexpr std::size_t kNameBytes = 96;
    void Step(CoopNativeUi::Game& game, std::uint64_t layout, std::uint32_t xp, std::uint32_t need);
    void Hide(CoopNativeUi::Game& game);   // hidden until the next Step on this layout
    bool Shown() const { return shown_; }
    std::vector<std::string> TakeLines() { return std::exchange(lines_, {}); }

private:
    struct Anim {
        std::uint64_t anim = 0;
        std::int32_t last = 0;
    };
    void Forget();
    void Find(CoopNativeUi::Game& game);
    Anim FindAnim(CoopNativeUi::Game& game, const char* name);
    Anim AnimAt(CoopNativeUi::Game& game, std::uint64_t anim);
    std::uint64_t FindGauge(CoopNativeUi::Game& game, std::uint64_t layout);
    std::uint64_t PartLayout(CoopNativeUi::Game& game);
    void Say(const std::string& line);

    std::uint64_t block_ = 0, layout_ = 0, pane_ = 0;
    Anim fill_, trace_;
    std::optional<float> had_;
    bool shown_ = false, dead_ = false;   // dead: this layout has no bar we can drive (the numbers only)
    std::vector<std::string> lines_, said_;
};

// The HUD's buttons on its layout (the game's thread only). Step each frame the HUD is open with its layout (0: closed
// or gone: everything forgotten, the picture objects never called again); Drop at a load (the panes found and every
// slot written again; the picture objects kept while the layout is the same: rca-trial-levelup-crash-0144 fault 9d,
// the game never frees them).
class Icons {
public:
    static constexpr std::size_t kPathBytes = 128;
    static constexpr std::size_t kOutAt = kPathBytes;
    static constexpr std::size_t kIconAt = kPathBytes + 16;                          // CoopNativeIcon's scratch
    static constexpr std::size_t kTextsAt = kIconAt + 128;
    static constexpr std::size_t kSlotsPerCount = 3;
    static constexpr std::size_t kTextBytes = 16;
    static constexpr std::size_t kTextSlotBytes = sizeof(CoopNativeUi::Ref) + kTextBytes;
    static constexpr std::size_t kBlockBytes = kTextsAt + kMaxIcons * kSlotsPerCount * kTextSlotBytes;
    static_assert(kIconAt + 0x70 <= kTextsAt, "CoopNativeIcon::kScratchBytes fits");

    void Step(CoopNativeUi::Game& game, std::uint64_t layout, const SlotList& list, std::uint64_t now_ms);
    void Drop();
    // The buttons usable on the layout found last (0: none: the names line).
    int Slots() const { return static_cast<int>(slots_.size()); }
    std::vector<std::string> TakeLines() { return std::exchange(lines_, {}); }

private:
    struct One {
        std::uint64_t part = 0, picture = 0, count_node = 0, count = 0;
        CoopTextSlots::Rotation<kSlotsPerCount> rot;
        std::optional<std::string> picture_set, level_set;   // what it shows of ours (none: written on the next Step)
        std::optional<bool> on;
    };
    void Forget();
    void Find(CoopNativeUi::Game& game);
    std::uint64_t PartLayout(CoopNativeUi::Game& game, const std::string& path, std::uint64_t* name);
    std::uint64_t Path(CoopNativeUi::Game& game, const std::string& path);
    bool SetLevel(CoopNativeUi::Game& game, std::size_t i, const std::string& text, std::uint64_t now_ms);
    void Say(const std::string& line);

    std::uint64_t block_ = 0, layout_ = 0, step_ = 0;
    std::uint64_t made_on_ = 0;              // the layout icons_ were made on (0: none)
    std::vector<std::uint64_t> icons_;       // the picture objects, one per button (kept through Drop)
    std::vector<One> slots_;
    std::vector<std::string> lines_, said_;
};

// ---- the HUD's place (fix-trial-level-bar-0152) ----
// On a picture narrower than 3:2 Longshot moves the game's HUD layouts, which it knows by name, up to the picture's top;
// ours is none of them, so all of it stayed in the 16:9 canvas in the middle (1080 x 1896: the bar 45% down). So its
// root pane goes up by itself, by the game's own hearts as they are drawn (CoopMapPage::HeartsBottom): the HUD's top
// right under their two rows, since there the hearts reach in over the middle, as soon as that is higher than its own
// place, never lower. 16:9 and wider: 0, nothing moved.
inline constexpr const char* kRootPane = "RootPane";
inline constexpr float kHudTop = 969.0f;   // the timer frame's upper edge (MiniGameTimer_00 W_Base_01; test_rogue_ui)
// How far up in the root pane's own units, for the hearts' lower edge on the canvas and our layout's scale as drawn: on
// the canvas the HUD's top is then at scale * (kHudTop + this) (pure, tested).
float Rise(std::optional<float> hearts_bottom, float scale);

class Place {
public:
    static constexpr std::size_t kNameBytes = 32;
    void Step(CoopNativeUi::Game& game, std::uint64_t layout, std::optional<float> hearts_bottom);
    std::vector<std::string> TakeLines() { return std::exchange(lines_, {}); }

private:
    std::uint64_t block_ = 0, layout_ = 0, root_ = 0;
    float said_ = -1.0f;
    std::vector<std::string> lines_;
};

// The place's, the bar's and the buttons' step beside the HUD's text screen, each frame no load or title is up. bar_on:
// I play and no text stands on the bar's line. wanted: the HUD has
// texts; screen: the one CoopRogueScreens::Lifetime found since the last load or title; layout: TextScreen::Layout().
// kept-screen-close-0153: wanted with no screen yet: `layout` is still the one from before the load, freed by the title,
// so nothing is looked for on it and both forget, as in a load.
void StepParts(CoopNativeUi::Game& game, Place& place, Bar& bar, Icons& icons, bool wanted, std::uint64_t screen,
               std::uint64_t layout, std::optional<float> hearts_bottom, bool bar_on, std::uint32_t xp,
               std::uint32_t need, const SlotList& slots, std::uint64_t now_ms);

// A screen of ours whose panes are found by name and given texts (the game's thread only). Each pane has its own
// text slots (CoopTextSlots: a text box keeps our pointer, so a slot is never written while it is shown or just was).
class TextScreen {
public:
    static constexpr std::size_t kSlotsPerPane = 3;
    static constexpr std::size_t kTextBytes = 192;
    static constexpr std::size_t kNameBytes = 64;
    static constexpr std::size_t kSlotBytes = sizeof(CoopNativeUi::Ref) + kTextBytes;

    // tag: the log's name ("hud"); panes: the text panes' names; open_mode: slot 5's mode.
    TextScreen(std::string tag, std::vector<std::string> panes, std::uint64_t open_mode)
        : tag_(std::move(tag)), panes_(std::move(panes)), mode_(open_mode), pane_(panes_.size()), rot_(panes_.size()),
          set_(panes_.size()) {}

    // Each frame: screen the live screen (0: none yet), texts one per pane (none: closed). Opens, writes, closes.
    void Step(CoopNativeUi::Game& game, std::uint64_t screen, const std::optional<std::vector<std::string>>& texts,
              std::uint64_t now_ms);
    bool IsOpen() const { return open_; }
    std::uint64_t Layout() const { return open_ ? layout_ : 0; }   // (P5: the bar's layout; 0 while closed)
    std::vector<std::string> TakeLines() { return std::exchange(lines_, {}); }
    std::size_t BlockBytes() const { return kNameBytes + panes_.size() * kSlotsPerPane * kSlotBytes; }

private:
    bool Find(CoopNativeUi::Game& game, std::uint64_t screen);
    bool Set(CoopNativeUi::Game& game, std::size_t i, const std::string& text, std::uint64_t now_ms);
    void LeaveAll(std::uint64_t now_ms);
    void Say(const std::string& line);

    std::string tag_;
    std::vector<std::string> panes_;
    std::uint64_t mode_;
    std::uint64_t block_ = 0, layout_ = 0, open_screen_ = 0, step_ = 0;
    std::vector<std::uint64_t> pane_;
    std::vector<CoopTextSlots::Rotation<kSlotsPerPane>> rot_;
    std::vector<std::optional<std::string>> set_;   // what each pane shows of ours
    bool open_ = false;
    bool close_due_ = false;   // closed for us, its screen not found again yet: shut once it is
    std::vector<std::string> lines_, said_;
};

}  // namespace CoopRogueHud
