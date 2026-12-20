// SPDX-License-Identifier: GPL-3.0-or-later
#include "coop_native_icon.h"

#include <algorithm>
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
    return *obj;
}

bool Set(nui::Game& game, std::uint64_t obj, std::string_view name, std::uint64_t scratch) {
    if (obj == 0 || scratch == 0) return false;
    const std::string text(name.substr(0, std::min<std::size_t>(name.size(), addr::kNameCap - 1)));
    const std::uint64_t at = scratch + kNameAt, slot = scratch + kSlotAt;
    if (!game.Write(at, text.c_str(), text.size() + 1) || !game.Write(slot, &at, sizeof at)) return false;
    return game.Call(game.At(addr::kSet), {obj, slot, 1, 0, 0}).has_value();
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
