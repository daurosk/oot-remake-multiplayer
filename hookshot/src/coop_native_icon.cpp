// SPDX-License-Identifier: GPL-3.0-or-later
#include "coop_native_icon.h"

#include <algorithm>
#include <array>
#include <cstring>
#include <string>

#include "coop_ui_heap.h"

namespace CoopNativeIcon {

namespace nui = CoopNativeUi;

PictureHeap UiHeap(nui::Game& game) {
    const auto read = [&game](std::uint64_t a, void* out, std::size_t n) { return game.Read(a, out, n); };
    const CoopUiHeap::Reading r = CoopUiHeap::Read(read, game.Main());
    PictureHeap h;
    if (!r.ok || r.heap == 0) {
        h.note = "pictures off: no heap (the ui screens' heap is not readable)";
        return h;
    }
    if (r.name != kHeapName) {   // (a wrong pointer chain must never reach the game's allocator)
        h.note = "pictures off: not the screens' heap: " + CoopUiHeap::Line(r);
        return h;
    }
    h.note = "pictures on " + CoopUiHeap::Line(r);
    if (r.has_free && r.largest < kMinBlock) {
        h.note = "pictures off: heap full: " + CoopUiHeap::Line(r);
        return h;
    }
    if (!r.has_free) h.note += " (free not read for this class)";
    h.heap = r.heap;
    return h;
}

std::uint64_t Make(nui::Game& game, std::uint64_t layout, std::uint64_t scratch, std::uint64_t heap) {
    if (layout == 0 || scratch == 0 || heap == 0) return 0;
    const std::uint64_t name = scratch + kPaneNameAt, slot = scratch + kSlotAt;
    if (!game.Write(name, kPicturePane, std::strlen(kPicturePane) + 1) || !game.Write(slot, &name, sizeof name)) {
        return 0;
    }
    const auto obj = game.Call(game.At(addr::kNew), {8, addr::kObjBytes, 0, 0, 0});
    if (!obj || *obj == 0) return 0;
    // (the game's part make passes the heap it got, then 0, the name cap and 2; never 0: the ctor's name buffer and
    // texture holder would come from the thread's current heap, unchecked)
    if (!game.CallWide(game.At(addr::kCtor), {*obj, layout, slot, heap, 0, addr::kNameCap, 2, 0})) return 0;
    const std::uint64_t vtable = game.At(addr::kVtable);
    std::uint8_t flags = 0;
    const std::uint32_t type = 0;
    if (!game.Write(*obj, &vtable, sizeof vtable) || !game.Read(*obj + addr::kFlags, &flags, sizeof flags)) return 0;
    flags |= 1;
    if (!game.Write(*obj + addr::kFlags, &flags, sizeof flags) || !game.Write(*obj + addr::kType, &type, sizeof type)) {
        return 0;
    }
    std::uint64_t pane = 0, holder = 0;
    if (!game.Read(*obj + addr::kPane, &pane, sizeof pane) || !game.Read(*obj + addr::kHolder, &holder, sizeof holder) ||
        pane == 0 || holder == 0) {
        return 0;
    }
    const std::uint64_t shadow_name = scratch + kNameAt;
    if (game.Write(shadow_name, kShadowPane, std::strlen(kShadowPane) + 1)) {
        const auto shadow = game.Call(game.At(nui::addr::kPaneByName), {layout, shadow_name, 0, 0, 0});
        if (shadow && *shadow != 0) game.Call(game.At(addr::kSetVisible), {*shadow, 0, 0, 0, 0});
    }
    return *obj;
}

bool Set(nui::Game& game, std::uint64_t obj, std::string_view name, std::uint64_t scratch) {
    if (obj == 0 || scratch == 0) return false;
    const std::string text(name.substr(0, std::min<std::size_t>(name.size(), addr::kNameCap - 1)));
    const std::uint64_t at = scratch + kNameAt, slot = scratch + kSlotAt;
    if (!game.Write(at, text.c_str(), text.size() + 1) || !game.Write(slot, &at, sizeof at)) return false;
    return game.Call(game.At(addr::kSet), {obj, slot, 1, 0, 0}).has_value();
}

float TileFrame(std::string_view name) {
    struct Step {
        std::string_view prefix;   // (a texture name or the start of several)
        float frame;
    };
    static constexpr std::array<Step, 22> kSteps{{
        // the game's own (f_80a96170's table by item number, main 1.1.1; the scale at the frame)
        {"Item_DekuNut", 6.0f},                                   // 0.30
        {"Item_Bombchu", 5.0f}, {"Item_Bomb", 4.0f},              // 0.55 (the bags below: Item_BombBag_)
        {"Item_Boomerang", 3.0f},                                 // 0.67
        {"Weapon_Range_SlingShot", 1.0f},                         // 0.48
        {"Weapon_Range_Bow", 28.0f},                              // 0.63
        {"Item_Hookshot", 33.0f}, {"Item_Longshot", 34.0f},       // 0.63
        {"Item_DinFire", 8.0f}, {"Item_FaroreWind", 8.0f}, {"Item_NayruLove", 8.0f},   // 0.69
        {"Item_Arrow_Fire", 29.0f}, {"Item_Arrow_Ice", 30.0f}, {"Item_Arrow_Light", 31.0f},   // 0.72
        {"Item_Bottle_", 23.0f},                                  // 0.44
        // not on the game's item choice, a picture smaller than most: 0.63
        {"Item_Arrow_Normal", 28.0f}, {"Item_FairyBless_", 28.0f}, {"Armor_Child_Mask_Goron", 28.0f},
        // not on it, about a bomb's size: 0.55
        {"Armor_Adult_", 4.0f}, {"Armor_Child_", 4.0f}, {"Obj_Armor_", 4.0f},
        // the pack's form pictures (form_icons.py leaves a margin around each): 0.63
        {"CoopForm_", 28.0f},
    }};
    if (name.starts_with("Item_BombBag_")) return 1.0f;
    for (const Step& s : kSteps) {
        if (name.starts_with(s.prefix)) return s.frame;
    }
    return 1.0f;   // (0.48: a picture filling its 512 units is 246 wide, inside the tile)
}

bool FitTile(nui::Game& game, std::uint64_t layout, std::string_view button, std::string_view name,
             std::uint64_t scratch) {
    if (layout == 0 || scratch == 0) return false;
    const std::string path = std::string(button) + "/" + kItemPattern;
    const std::uint64_t at = scratch + kNameAt;
    if (path.size() + 1 > addr::kNameCap || !game.Write(at, path.c_str(), path.size() + 1)) return false;
    const auto anim = game.Call(game.At(addr::kAnimFind), {layout, at, 0, 0, 0});
    if (!anim || *anim == 0) return false;
    return game.CallFloat(game.At(addr::kAnimStopAt), *anim, TileFrame(name)).has_value();
}

std::optional<std::uint32_t> LoadState(nui::Game& game, std::uint64_t obj) {
    std::uint32_t s = 0;
    if (obj == 0 || !game.Read(obj + addr::kLoadState, &s, sizeof s)) return std::nullopt;
    return s;
}

std::uint64_t Pane(nui::Game& game, std::uint64_t obj) {
    std::uint64_t p = 0;
    if (obj == 0 || !game.Read(obj + addr::kPane, &p, sizeof p)) return 0;
    return p;
}

}  // namespace CoopNativeIcon
