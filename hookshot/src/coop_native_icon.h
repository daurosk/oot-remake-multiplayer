// SPDX-License-Identifier: GPL-3.0-or-later
//
// The game's own picture object (its "ReplaceIcon", 0x58 bytes) on a picture pane P_ReplaceIcon_00, as the game's item
// choice and HUD buttons make and name it (reports/read-rogue-icon-set.md section 1, main 1.1.1). Shared: the form swap
// screen's slots (coop_form_swap_screen.cpp) and, later, the Trial of Courage pick screen (coop_rogue_pick_ui.h).
//  - Make: the object on the layout holding P_ReplaceIcon_00 (a PaReplaceIcon_00 part's layout), as the game's part
//    make f_80a57320 makes its icon: kNew(8, 0x58), the base ctor (which makes the texture holder at +0x20 and joins
//    the layout's component list), then the icon vtable, flags +0x4c |= 1 and type +0x50 = 0 (folder UI/Tex/Icon).
//  - Set: the texture's name (e.g. "CoopForm_Stalchild"): the game copies it (cap 0x40) and loads it async, the picture
//    kept at alpha 0 until it is in (hide bit 1, as the HUD buttons set theirs).
// No shadow object: the pack ships no _Sh pictures. So Make hides the part's shadow pane P_ReplaceIconSh_00: with no
// object it keeps its stored placeholder texture in solid black, 616 wide behind the 512 wide picture: a black box
// around every picture (fix-trial-images-0152, the Trial HUD's icons). Every call on the game's thread (CoopNativeUi::Game).
#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

#include "coop_native_ui.h"

namespace CoopNativeIcon {

namespace addr {
inline constexpr std::uint64_t kNew = 0x3eca0;        // (align, bytes): the game's global new (coop_party_hud.h kNew)
inline constexpr std::uint64_t kCtor = 0xa37520;      // f_80a57520 (obj, layout, &ptr -> pane name, heap, 0, 0x40, 2)
inline constexpr std::uint64_t kVtable = 0x4be2cb8;   // 0x84c02cb8: the icon's vtable (main+)
inline constexpr std::uint64_t kSet = 0xa73920;       // f_80a93920 (obj, const char** name, u32 hide)
inline constexpr std::uint64_t kSetVisible = 0x20aea0;   // (pane, visible) (coop_form_swap_screen.h kSetVisible)
inline constexpr std::uint64_t kAnimFind = 0x43d870;     // (layout, "part/animation") (coop_rogue_hud.h kAnimFind)
inline constexpr std::uint64_t kAnimStopAt = 0x2d2d90;   // (animation, s0 frame) (coop_rogue_hud.h kAnimStopAt)
inline constexpr std::uint64_t kObjBytes = 0x58;
inline constexpr std::uint64_t kPane = 0x18;          // obj+: the picture pane
inline constexpr std::uint64_t kHolder = 0x20;        // obj+: the texture holder (0: Set does nothing)
inline constexpr std::uint64_t kLoadState = 0x48;     // obj+: u32 load state
inline constexpr std::uint64_t kFlags = 0x4c;         // obj+: u8 flags (bit 0 set by the part make)
inline constexpr std::uint64_t kType = 0x50;          // obj+: u32 folder (0 UI/Tex/Icon)
inline constexpr std::uint64_t kNameCap = 0x40;       // the name buffer's cap (copies cap - 1)
}  // namespace addr

inline constexpr const char* kPicturePane = "P_ReplaceIcon_00";
inline constexpr const char* kShadowPane = "P_ReplaceIconSh_00";

// The guest scratch Make and Set use (one per caller, never freed): the pane name (written by Make, kept: the game
// may keep its pointer), a char* slot, then one name (Set's, copied by the game, or the shadow pane's in Make's
// lookup: the next call may reuse it).
inline constexpr std::size_t kPaneNameAt = 0;
inline constexpr std::size_t kSlotAt = 32;
inline constexpr std::size_t kNameAt = 48;
inline constexpr std::size_t kScratchBytes = kNameAt + addr::kNameCap;

// rca-trial-levelup-crash-0144 fault 9: the heap a picture is made in. The game's part make given heap 0 does not use
// kNew: it takes the calling thread's current heap and runs the ctor on what it gives, unchecked (a null object or name
// buffer = 'write guest 0x10'); our calls come from NativeStep, outside the game's heap scopes. So every picture is made
// in the UI screens' parent heap (coop_ui_heap.h: [[main+kUiScreensSlot]] -> manager +0xf0 -> maker +0x18, the heap the
// game cuts every screen from; its tryAlloc returns 0 when full). heap 0: unreadable, or its largest free block reads
// under kMinBlock (the game does not check its make's result): no make, names only. note: the heap's line for the log
// (with its class, size and, where the class is known, free and largest block), or why there is none. Build e0f3ccfa
// only: the callers run on that build alone (their screens are made only there).
// Its name in every log (main+0x4bf72c8's class, whose free size is not read): another name = no make.
inline constexpr std::uint64_t kMinBlock = 64 * 1024;
inline constexpr std::string_view kHeapName = "StaticScreenHeap";
struct PictureHeap {
    std::uint64_t heap = 0;
    std::string note;
};
PictureHeap UiHeap(CoopNativeUi::Game& game);

// The object on 'layout' (the layout holding P_ReplaceIcon_00) with its name buffer and texture holder from 'heap'
// (UiHeap; the ctor's x3), or 0 when heap is 0, the game made none or the object has no pane or no texture holder.
std::uint64_t Make(CoopNativeUi::Game& game, std::uint64_t layout, std::uint64_t scratch, std::uint64_t heap);
// Names the object's texture (truncated to the cap); false when the call did not run.
bool Set(CoopNativeUi::Game& game, std::uint64_t obj, std::string_view name, std::uint64_t scratch);
// fix-trial-images-0152: the size of a picture on the game's item button (PaItemBtn_00). The icon textures are drawn to
// fill their 512 units, the button's tile is about 298 wide, and the game sizes each item by the button's animation
// "ItemPattern": f_80a96170 (button, item number) stops it at the item's own frame, whose key is the picture's scale
// (nut 0.30, slingshot 0.48, boomerang 0.67). A button of ours that never stopped it kept frame 0, the Deku Stick's
// scale 1.0: every picture far over its tile. kItemPattern's frame for a texture name: the game's own frame for an item
// its item choice shows; for what it never shows there (swords, shields, bags, our CoopPick_ pictures) the frame of
// those 37 that keeps the picture in the tile. The stick and the hammer, which the game lets stick out of the tile (the
// hammer's frame also moves the button), take a frame that fits as well.
inline constexpr const char* kItemPattern = "ItemPattern";
float TileFrame(std::string_view name);
// Stops the ItemPattern of the button part 'button' on 'layout' at name's frame; false when not found or not run.
bool FitTile(CoopNativeUi::Game& game, std::uint64_t layout, std::string_view button, std::string_view name,
             std::uint64_t scratch);
// The object's load state (for the log) and its picture pane; none / 0 when unreadable.
std::optional<std::uint32_t> LoadState(CoopNativeUi::Game& game, std::uint64_t obj);
std::uint64_t Pane(CoopNativeUi::Game& game, std::uint64_t obj);

}  // namespace CoopNativeIcon
