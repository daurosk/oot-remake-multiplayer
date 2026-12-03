// SPDX-License-Identifier: GPL-3.0-or-later
//
// Row 342 P-MENU (reports/forms-design-342.md section 4): the playable-enemies swap menu on the game's own screen.
//
// The pack's CoopFormSwap_00 (tools/puppet_pack/form_swap_ui.py) is the game's item choice layout ShortCut_01 (its
// list part Pa_SlideListB_00 with the fixed cursor, arrows and the name T_Text_00; the Select / Back guides) with
// CoopEnemyFormsUi::kSwapSlots slots Pa_FormSlot_00.. of the game's PaItemBtn_00 in a row, the middle one under the
// cursor, on a screen of the banner's class UISimpleInfoScreen (it reads no pad and fills nothing: the strip's own pad
// path, coop_enemy_forms_game.cpp OnPad, moves it). This file opens and closes it and writes what it shows, each frame on
// the game's thread (coop_hookshot.cpp NativeStep), from the glue's StripView:
//  - opened (vtable slot 5, the banner's mode) when the strip opens, closed (slot 6) when it closes; never a screen
//    not ours (found by its class's vtable AND its layout having Pa_SlideListB_00, which SimpleInfo_00 and the chat
//    window CoopTalk_00 do not);
//  - each slot shown when SwapView::slots has an entry for it, hidden past either end of the list; its picture
//    (N_ReplaceIcon_00) and count (N_Num_00) hidden: P-ICONS (forms-icons-342) shows the picture in Pa_ReplaceIcon_00;
//  - the name under the cursor in Pa_SlideListB_00/T_Text_00 (SwapView::names, the game's own enemy names); the arrows
//    N_Arrow_00 / N_Arrow_01 shown while there is more to that side.
// A pack without the screen: Present is false and nothing is called (the glue keeps P1's hold toggle).
#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "coop_enemy_forms_ui.h"
#include "coop_native_ui.h"

namespace CoopFormSwapScreen {

namespace addr {
// "Pa_SlideListB_00" in the 1.1.1 main: at file offset 0x3d804bf of the plain main (dump/main.plain), main+ = file +
// 0xd30 in that segment, as CoopNativeUi::addr::kNameT_Message_00 0x3d2fef3 (file 0x3d2f1c3) and kNameT_Name_00
// 0x3cf41c6 (file 0x3cf3496). Found once there (the item choice's code names its list part).
inline constexpr std::uint64_t kNamePa_SlideListB_00 = 0x3d811ef;
// The game's calls this file makes, each already run in the game by another co-op screen:
inline constexpr std::uint64_t kFindPane = 0x76e2b0;    // (layout, "name") -> pane (a part: its inner root), 0 none
                                                        //  (CoopNativeUi::addr::kPaneByName; coop_pause_tab.h kFindPane)
inline constexpr std::uint64_t kPathFind = 0x43c4a0;    // (path, layout, &layout out) -> the name in the last part
inline constexpr std::uint64_t kPaneTable = 0x43c040;   // (layout + 0x40) -> its pane table
inline constexpr std::uint64_t kTablePane = 0x43e300;   // (table, name) -> the pane, 0 none (coop_party_hud.h, the three)
inline constexpr std::uint64_t kSetVisible = 0x20aea0;  // (pane, visible) (coop_pause_tab.h)
inline constexpr std::uint64_t kPaneSetMsg = 0x439520;  // (text pane, &{text, bytes, attributes}, 0) (coop_party_hud.h)
inline constexpr std::uint64_t kPaneMsgAttrs = 0x10;    // text pane+: its message attributes (coop_party_hud.h)
inline constexpr std::uint64_t kPaneFlags = 0xa8;       // pane+: u32, bits 22..25 the kind (coop_party_hud.h)
inline constexpr std::uint32_t kTextPaneKind = 2;
}  // namespace addr

// The pane paths, as the pack names them (form_swap_ui.py SLOT_NAME, LIST_PART; the game's PaItemBtn_00 and
// PaShortCutSlideList_00 panes).
std::string SlotPath(std::size_t slot);                          // "Pa_FormSlot_03"
std::string SlotPanePath(std::size_t slot, const char* pane);    // "Pa_FormSlot_03/N_ReplaceIcon_00"
inline constexpr const char* kNamePath = "Pa_SlideListB_00/T_Text_00";
inline constexpr const char* kArrowLeftPath = "Pa_SlideListB_00/N_Arrow_00";
inline constexpr const char* kArrowRightPath = "Pa_SlideListB_00/N_Arrow_01";
inline constexpr const char* kSlotPicture = "N_ReplaceIcon_00";
inline constexpr const char* kSlotCount = "N_Num_00";

// What one frame writes, from the view and what is shown (pure, tested).
struct Shown {
    std::array<bool, CoopEnemyFormsUi::kSwapSlots> slots{};   // each slot shown
    bool left = false, right = false;                         // the arrows
    std::string name;                                         // under the cursor
    bool operator==(const Shown&) const = default;
};
Shown ShownFor(const CoopEnemyFormsUi::SwapView& v);

// The screen: one per game (the game's thread only).
class Screen {
public:
    // Each frame: `view` the open strip, none when closed. Opens, fills and closes the screen.
    void Step(CoopNativeUi::Game& game, const std::optional<CoopEnemyFormsUi::SwapView>& view);
    // Whether the pack's screen is there now (looked up at most once a second while not found; any thread's frame).
    bool Present(CoopNativeUi::Game& game, std::uint64_t now_ms);
    // Lines for the module's log (the first failure of each kind, opens and closes), taken once.
    std::vector<std::string> TakeLines();

    // The guest block: a path string, kPathFind's out word, then kTexts text slots (a Ref and its text) used in turn
    // (a text box keeps the pointer, not a copy: CoopNativeUi::TextRing; a slot is written again only kTexts changes
    // later, at the strip's quickest repeat (150 ms) more than a second after it left the box).
    static constexpr std::size_t kPathBytes = 128;
    static constexpr std::size_t kOutAt = kPathBytes;
    static constexpr std::size_t kTextsAt = kPathBytes + 16;
    static constexpr std::size_t kTextBytes = 128;
    static constexpr std::size_t kTexts = 8;
    static constexpr std::size_t kBlockBytes = kTextsAt + kTexts * (sizeof(CoopNativeUi::Ref) + kTextBytes);

private:
    std::uint64_t Find(CoopNativeUi::Game& game);
    std::uint64_t Path(CoopNativeUi::Game& game, std::uint64_t layout, const std::string& path);
    bool Fill(CoopNativeUi::Game& game, std::uint64_t screen, const Shown& s, bool all);
    bool SetName(CoopNativeUi::Game& game, std::uint64_t pane, const std::string& name);
    void Say(const std::string& line);

    std::uint64_t block_ = 0;
    std::uint64_t layout_ = 0;    // the layout the panes below were found in
    std::array<std::uint64_t, CoopEnemyFormsUi::kSwapSlots> slot_{}, picture_{}, count_{};
    std::uint64_t name_ = 0, left_ = 0, right_ = 0;
    bool open_ = false;           // ours is open (we opened it and have not closed it)
    std::optional<Shown> shown_;  // what it shows
    std::size_t next_text_ = 0;
    std::uint64_t present_screen_ = 0, present_at_ms_ = 0;
    bool present_looked_ = false;
    std::vector<std::string> lines_;
    std::vector<std::string> said_;
};

Screen& TheScreen();

}  // namespace CoopFormSwapScreen
