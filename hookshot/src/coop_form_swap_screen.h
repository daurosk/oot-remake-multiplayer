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
//    not ours: found by its class's vtable AND its layout having our own Pa_FormSlot_00 (kOwnPane). Never by the list
//    part Pa_SlideListB_00: the Trial's CoopRoguePick_00 is the same class on the same game layout, so once a run had
//    made it the strip opened the shut pick page and wrote the form's name on it (fix-trial-swap-opens-picks-0152);
//  - each slot shown when SwapView::slots has an entry for it, hidden past either end of the list; its count
//    (N_Num_00) hidden; its picture (N_ReplaceIcon_00, fix-form-swap-screen-0144) shown for a slot with a picture: the game's
//    own picture object (coop_native_icon.h) on the slot's Pa_ReplaceIcon_00/P_ReplaceIcon_00, named the entry's form
//    actor (SwapView::actors, the pack's UI/Tex/Icon/CoopForm_<X>, tools/puppet_pack/form_icons.py), set again only
//    when a slot's name changes; Link's slot shows the game's icon of his tunic (CoopEnemyFormsUi::LinkPicture); no
//    name (an older glue) and an object the game did not make: hidden;
//  - the name under the cursor in Pa_SlideListB_00/T_Text_00 (SwapView::names, the game's own enemy names); the arrows
//    N_Arrow_00 / N_Arrow_01 shown while there is more to that side.
// A pack without the screen: Present is false and nothing is called (the glue keeps P1's hold toggle).
// CanShow (any thread): the screen is there and its last open did not fail; the banner holds the strip's old line
// (top of the screen) only while it is false (CoopNativeUi::StripOnBanner).
#pragma once

#include <array>
#include <atomic>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "coop_enemy_forms_ui.h"
#include "coop_native_icon.h"
#include "coop_native_ui.h"

namespace CoopFormSwapScreen {

namespace addr {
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
inline constexpr std::uint64_t kPaneAlphaAll = 0x78;   // pane+: float, its alpha with its parents' (CoopMapPage::kPaneAlpha)
}  // namespace addr

// The pane paths, as the pack names them (form_swap_ui.py SLOT_NAME, LIST_PART; the game's PaItemBtn_00 and
// PaShortCutSlideList_00 panes).
std::string SlotPath(std::size_t slot);                          // "Pa_FormSlot_03"
std::string SlotPanePath(std::size_t slot, const char* pane);    // "Pa_FormSlot_03/N_ReplaceIcon_00"
inline constexpr const char* kOwnPane = "Pa_FormSlot_00";   // only our layout has it (how the screen is found)
inline constexpr const char* kNamePath = "Pa_SlideListB_00/T_Text_00";
inline constexpr const char* kArrowLeftPath = "Pa_SlideListB_00/N_Arrow_00";
inline constexpr const char* kArrowRightPath = "Pa_SlideListB_00/N_Arrow_01";
inline constexpr const char* kSlotPicture = "N_ReplaceIcon_00";
inline constexpr const char* kSlotCount = "N_Num_00";
// The picture pane inside the slot's picture part (the layout the game's picture object is made on: kPathFind's out).
inline constexpr const char* kSlotPicturePart = "Pa_ReplaceIcon_00/P_ReplaceIcon_00";

// What one frame writes, from the view and what is shown (pure, tested).
struct Shown {
    std::array<bool, CoopEnemyFormsUi::kSwapSlots> slots{};   // each slot shown
    bool left = false, right = false;                         // the arrows
    std::string name;                                         // under the cursor
    std::array<std::string, CoopEnemyFormsUi::kSwapSlots> pictures;   // each slot's texture ("": none)
    bool operator==(const Shown&) const = default;
};
Shown ShownFor(const CoopEnemyFormsUi::SwapView& v);

// The screen: one per game (the game's thread only).
class Screen {
public:
    // Each frame: `view` the open strip, none when closed. Opens, fills and closes the screen.
    // now_ms: for the pictures' second log line (~1 s after the first Set; the load is async).
    void Step(CoopNativeUi::Game& game, const std::optional<CoopEnemyFormsUi::SwapView>& view, std::uint64_t now_ms = 0);
    // Each frame before Step: CanShow = Present and no failed open since the last good one.
    void Publish(CoopNativeUi::Game& game, std::uint64_t now_ms);
    bool can_show() const { return can_show_.load(); }
    static bool CanShow();   // TheScreen()'s, from any thread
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
    // Then the picture objects' scratch (CoopNativeIcon: the pane name, a char* slot, one name).
    static constexpr std::size_t kIconAt = kTextsAt + kTexts * (sizeof(CoopNativeUi::Ref) + kTextBytes);
    // Then our own pane's name (kOwnPane), what the finder asks every layout of the class for.
    static constexpr std::size_t kOwnAt = kIconAt + CoopNativeIcon::kScratchBytes;
    static constexpr std::size_t kOwnBytes = 32;
    static constexpr std::size_t kBlockBytes = kOwnAt + kOwnBytes;

private:
    bool Block(CoopNativeUi::Game& game);   // the guest block, made once
    std::uint64_t Find(CoopNativeUi::Game& game);
    std::uint64_t Path(CoopNativeUi::Game& game, std::uint64_t layout, const std::string& path);
    std::uint64_t PartLayout(CoopNativeUi::Game& game, std::uint64_t layout, const std::string& path,
                             std::uint64_t* name = nullptr);
    void SayPictures(CoopNativeUi::Game& game, const char* when);
    bool Fill(CoopNativeUi::Game& game, std::uint64_t screen, const Shown& s, bool all);
    bool SetName(CoopNativeUi::Game& game, std::uint64_t pane, const std::string& name);
    void Say(const std::string& line);

    std::uint64_t block_ = 0;
    std::uint64_t layout_ = 0;    // the layout the panes below were found in
    std::array<std::uint64_t, CoopEnemyFormsUi::kSwapSlots> slot_{}, picture_{}, count_{};
    std::array<std::uint64_t, CoopEnemyFormsUi::kSwapSlots> icon_{};   // the picture objects (0: none)
    std::array<std::string, CoopEnemyFormsUi::kSwapSlots> set_;        // the name last set on each (reset on close)
    std::size_t icon_layouts_ = 0;   // layouts picture objects were made on
    bool pictures_said_ = false, pictures_later_ = false;   // the pictures' log line, and its second one due
    std::uint64_t pictures_ms_ = 0, now_ms_ = 0;
    std::size_t pictures_slot_ = 0;   // the slot of the first Set
    bool failed_ = false;             // an open failed (or its layout was not readable) since the last good one
    std::atomic<bool> can_show_{false};
    std::uint64_t name_ = 0, left_ = 0, right_ = 0;
    bool open_ = false;           // ours is open (we opened it and have not closed it)
    std::optional<Shown> shown_;  // what it shows
    std::size_t next_text_ = 0;
    std::uint64_t present_screen_ = 0, present_gen_ = 0, present_at_ms_ = 0;
    bool present_looked_ = false;
    std::vector<std::string> lines_;
    std::vector<std::string> said_;
};

Screen& TheScreen();

}  // namespace CoopFormSwapScreen
