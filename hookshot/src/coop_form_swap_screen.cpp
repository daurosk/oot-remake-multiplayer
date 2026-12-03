// SPDX-License-Identifier: GPL-3.0-or-later
#include "coop_form_swap_screen.h"

#include <algorithm>
#include <cstdio>
#include <utility>

namespace CoopFormSwapScreen {

namespace ui = CoopEnemyFormsUi;
namespace nui = CoopNativeUi;

namespace {

template <typename T>
bool ReadValue(nui::Game& game, std::uint64_t address, T& out) {
    return game.Read(address, &out, sizeof out);
}

// The screen's vtable slot `slot` called with (screen, arg), as CoopNativeUi opens (slot 5, the banner's mode) and
// closes (slot 6, -1) the banner and the chat window (coop_native_ui.cpp Open / CloseScreen).
bool CallSlot(nui::Game& game, std::uint64_t screen, int slot, std::uint64_t arg) {
    std::uint64_t vtable = 0, fn = 0;
    if (!ReadValue(game, screen, vtable) || vtable == 0 || !ReadValue(game, vtable + slot * 8ull, fn) || fn == 0) {
        return false;
    }
    return game.Call(fn, {screen, arg, 0, 0, 0}).has_value();
}

// Up (opening or open) or an open asked, as coop_native_ui.cpp UpOrAsked reads it.
bool UpOrAsked(nui::Game& game, std::uint64_t screen) {
    std::int8_t request = 0;
    std::uint8_t state = 0;
    if (!ReadValue(game, screen + nui::addr::kScreenRequest, request) ||
        !ReadValue(game, screen + nui::addr::kScreenState, state)) {
        return false;
    }
    return ((state == 1 || state == nui::addr::kStateOpen) && request >= 0) || (state == 0 && request >= 1);
}

}  // namespace

std::string SlotPath(std::size_t slot) {
    char b[32];
    std::snprintf(b, sizeof b, "Pa_FormSlot_%02u", static_cast<unsigned>(slot));
    return b;
}

std::string SlotPanePath(std::size_t slot, const char* pane) { return SlotPath(slot) + "/" + pane; }

Shown ShownFor(const ui::SwapView& v) {
    Shown s;
    const std::size_t n = v.names.size();
    for (std::size_t i = 0; i < ui::kSwapSlots; ++i) {
        s.slots[i] = v.slots[i] != ui::kNoEntry && static_cast<std::size_t>(v.slots[i]) < n;
    }
    if (v.cursor < n) {
        s.name = v.names[v.cursor];
        s.left = v.cursor > 0;
        s.right = v.cursor + 1 < n;
    }
    return s;
}

void Screen::Say(const std::string& line) {
    if (std::find(said_.begin(), said_.end(), line) != said_.end()) return;
    if (said_.size() < 64) said_.push_back(line);
    if (lines_.size() < 64) lines_.push_back("form swap screen: " + line);
}

std::vector<std::string> Screen::TakeLines() { return std::exchange(lines_, {}); }

std::uint64_t Screen::Find(nui::Game& game) {
    return nui::ScreenByVtable(game, nui::addr::kInfoVtable, addr::kNamePa_SlideListB_00);
}

bool Screen::Present(nui::Game& game, std::uint64_t now_ms) {
    if (present_screen_ != 0 && nui::ScreenLive(present_screen_)) return true;
    if (present_looked_ && now_ms - present_at_ms_ < 1000) return false;
    present_looked_ = true;
    present_at_ms_ = now_ms;
    present_screen_ = Find(game);
    return present_screen_ != 0;
}

// The pane at `path` of `layout` ("Part/Pane"), found as the game's path text call finds each pane it sets (the path
// lookup: the last part's layout and the pane's name there; its pane table; the pane by that name), as
// coop_party_hud.cpp Hud::TextPane; 0 when there is none.
std::uint64_t Screen::Path(nui::Game& game, std::uint64_t layout, const std::string& path) {
    const std::uint64_t none = 0, out = block_ + kOutAt;
    if (path.size() + 1 > kPathBytes || !game.Write(block_, path.c_str(), path.size() + 1) ||
        !game.Write(out, &none, sizeof none)) {
        return 0;
    }
    const auto name = game.Call(game.At(addr::kPathFind), {block_, layout, out, 0, 0});
    std::uint64_t part = 0;
    if (!name || *name == 0 || !ReadValue(game, out, part) || part == 0) return 0;
    const auto table = game.Call(game.At(addr::kPaneTable), {part + 0x40, 0, 0, 0, 0});
    if (!table || *table == 0) return 0;
    const auto pane = game.Call(game.At(addr::kTablePane), {*table, *name, 0, 0, 0});
    return pane ? *pane : 0;
}

// The name's text in the next text slot, set on the text pane as the game's path text call sets it: {text, bytes, the
// pane's own attributes} (coop_party_hud.cpp, the party HUD's lines).
bool Screen::SetName(nui::Game& game, std::uint64_t pane, const std::string& name) {
    std::uint32_t flags = 0;
    if (pane == 0 || !ReadValue(game, pane + addr::kPaneFlags, flags) ||
        ((flags >> 22) & 0xfu) != addr::kTextPaneKind) {
        Say("no text pane " + std::string(kNamePath));
        return false;
    }
    const std::string clean = nui::Clean(name, kTextBytes - 1);
    const std::uint64_t ref = block_ + kTextsAt + next_text_ * (sizeof(nui::Ref) + kTextBytes);
    next_text_ = (next_text_ + 1) % kTexts;
    nui::Ref r;
    r.text = ref + sizeof r;
    r.bytes = static_cast<std::uint32_t>(clean.size());
    std::uint64_t attrs = 0;
    ReadValue(game, pane + addr::kPaneMsgAttrs, attrs);
    r.end = static_cast<std::int64_t>(attrs);
    if (!game.Write(r.text, clean.c_str(), clean.size() + 1) || !game.Write(ref, &r, sizeof r) ||
        !game.Call(game.At(addr::kPaneSetMsg), {pane, ref, 0, 0, 0})) {
        Say("name not set");
        return false;
    }
    return true;
}

bool Screen::Fill(nui::Game& game, std::uint64_t screen, const Shown& s, bool all) {
    const std::uint64_t layout = nui::ScreenLayout(game, screen);
    if (layout == 0) return false;
    if (layout != layout_) {   // (the panes of this layout, found once)
        layout_ = layout;
        for (std::size_t i = 0; i < ui::kSwapSlots; ++i) {
            const std::string p = SlotPath(i);
            if (p.size() + 1 > kPathBytes || !game.Write(block_, p.c_str(), p.size() + 1)) return false;
            const auto slot = game.Call(game.At(addr::kFindPane), {layout, block_, 0, 0, 0});
            slot_[i] = slot ? *slot : 0;
            picture_[i] = Path(game, layout, SlotPanePath(i, kSlotPicture));
            count_[i] = Path(game, layout, SlotPanePath(i, kSlotCount));
            if (slot_[i] == 0) Say("no " + p + " (an older pack?)");
        }
        name_ = Path(game, layout, kNamePath);
        left_ = Path(game, layout, kArrowLeftPath);
        right_ = Path(game, layout, kArrowRightPath);
        all = true;
    }
    const auto show = [&](std::uint64_t pane, bool on) {
        if (pane != 0) game.Call(game.At(addr::kSetVisible), {pane, on ? 1ull : 0ull, 0, 0, 0});
    };
    for (std::size_t i = 0; i < ui::kSwapSlots; ++i) {
        if (all || !shown_ || shown_->slots[i] != s.slots[i]) show(slot_[i], s.slots[i]);
        if (all) {
            show(picture_[i], false);   // (P-ICONS shows the enemy's picture here)
            show(count_[i], false);
        }
    }
    if (all || !shown_ || shown_->left != s.left) show(left_, s.left);
    if (all || !shown_ || shown_->right != s.right) show(right_, s.right);
    if (all || !shown_ || shown_->name != s.name) SetName(game, name_, s.name);
    shown_ = s;
    return true;
}

void Screen::Step(nui::Game& game, const std::optional<ui::SwapView>& view) {
    if (!view) {
        if (open_) {
            open_ = false;
            shown_.reset();
            const std::uint64_t screen = Find(game);
            if (screen != 0 && UpOrAsked(game, screen)) CallSlot(game, screen, nui::addr::kSlotClose, ~0ull);
            Say("closed");
            said_.erase(std::remove(said_.begin(), said_.end(), "closed"), said_.end());
            said_.erase(std::remove(said_.begin(), said_.end(), "opened"), said_.end());
        }
        return;
    }
    const std::uint64_t screen = Find(game);
    if (screen == 0) {
        Say("not found (no CoopFormSwap_00 in the pack)");
        open_ = false;
        shown_.reset();
        return;
    }
    if (block_ == 0) {
        const auto block = game.Call(game.At(nui::addr::kMalloc), {kBlockBytes, 0, 0, 0, 0});
        if (!block || *block == 0) {
            Say("the game gave no memory");
            return;
        }
        block_ = *block;
    }
    const Shown s = ShownFor(*view);
    const bool opening = !open_;
    if (opening || !shown_ || *shown_ != s) {
        if (!Fill(game, screen, s, opening)) {
            Say("its layout is not readable");
            return;
        }
    }
    if (opening) {
        if (!UpOrAsked(game, screen) && !CallSlot(game, screen, nui::addr::kSlotOpen, nui::addr::kInfoOpenMode)) {
            Say("open failed");
            return;
        }
        open_ = true;
        Say("opened");
    }
}

Screen& TheScreen() {
    static Screen screen;
    return screen;
}

}  // namespace CoopFormSwapScreen
