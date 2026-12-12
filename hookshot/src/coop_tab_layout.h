// The native tabs' frame (design-native-tabs-redesign P1): pure code over the one table (coop_tab_layout_table.h,
// written by tools/puppet_pack/tab_layout.py). The pack puts every pane of our - page under one parent
// (N_CoopPanel_00) at the table's rects; the module only shows / hides panes and sub-panes from Look() and moves the
// panel as ONE pane for the tab slide. Nothing inside the panel is placed at run time. Mouse boxes and the probe line
// read the same table.
#pragma once

#include <array>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

#include "coop_tab_layout_table.h"

namespace CoopTabLayout {

// What a row looks like (one part, PaOptionBtnLevel_00; the sub-panes shown per kind):
// kButton  a row that does something, no value: its name, no box, the right arrow only
// kInfo    a value to read or copy ("Copy invite code" | the code, "In force: enemies" | "150% / 100%"): name + value in
//          its box, no arrows (the box stays: the game's row has the value's words inside it, see RowLook)
// kChoice  a setting between arrows: box + both arrows
// kToggle  On / Off: box + both arrows, On in the game's gold
// kField   a typed field: box + its text
// kNote    words only: the strip hidden
enum class Kind : std::uint8_t { kButton, kInfo, kChoice, kToggle, kField, kNote };

// In the game's row (PaOptionBtnLevel_00) the value's words T_Text_00 are a child of the box W_Base_01, so a hidden box
// hides the value too: a kind that shows its value shows its box (#363 step 7: info rows had no box and drew blank).
struct RowLook {
    bool box;       // W_Base_01 / W_Base_03 (the value's box; W_Base_01 is T_Text_00's parent)
    bool value;     // T_Text_00 (the value's words)
    bool arrow_l;   // N_Content_00/Pa_ArrowL_00
    bool arrow_r;   // N_Content_00/Pa_ArrowR_00
    bool strip;     // the row's own frame (N_SunLight_00, its glow and flame; the cursor's frame)
};

constexpr RowLook LookOf(Kind k) {
    switch (k) {
        case Kind::kButton: return {false, false, false, true, true};
        case Kind::kInfo: return {true, true, false, false, true};
        case Kind::kChoice: return {true, true, true, true, true};
        case Kind::kToggle: return {true, true, true, true, true};
        case Kind::kField: return {true, true, false, false, true};
        case Kind::kNote: return {false, false, false, false, false};
    }
    return {false, false, false, false, false};
}

// The kind of a row from what the page model says of it: a note; a typed field; a toggle; arrows (a choice); a value
// beside a row that does something or nothing (info); else a button.
constexpr Kind KindOf(bool note, bool field, bool toggle, bool arrows, bool has_value) {
    if (note) return Kind::kNote;
    if (field) return Kind::kField;
    if (toggle) return Kind::kToggle;
    if (arrows) return Kind::kChoice;
    if (has_value) return Kind::kInfo;
    return Kind::kButton;
}

inline constexpr float kFixedAlpha = 0.45f;   // (a row that cannot be used now: the help says why)

struct RowIn {
    Kind kind = Kind::kButton;
    bool fixed = false;
};

struct PageIn {
    std::vector<RowIn> rows;   // the rows of the page (or of its shown page, for the 4 long lists)
    bool note = false;         // the note box over slots 1-2 (rows then start at slot 3)
    bool paged = false;        // a long list: ZL / ZR + its count on FOOT
    bool typed = false;        // a field typing: its text on FOOT
};

struct SlotOut {
    bool shown = false;
    Kind kind = Kind::kButton;
    float alpha = 1.0f;
    int row = -1;   // the page's row in this slot
};

struct PageOut {
    std::array<SlotOut, kSlots> slots{};
    bool note = false;
    bool foot = false;   // FOOT (slot 7's place) in use: the foot line, and keys (paged) or the typed text
    bool keys = false;
    int rows_shown = 0;
    int rows_cut = 0;    // rows that had no slot (a model bug: P2 caps pages at 7; the module logs it once)
};

// The first slot rows go in, and how many slots they have.
constexpr int FirstSlot(bool note) { return note ? 2 : 0; }
constexpr int SlotRoom(bool note, bool foot) { return kSlots - FirstSlot(note) - (foot ? 1 : 0); }

inline PageOut Look(const PageIn& in) {
    PageOut out;
    out.note = in.note;
    out.foot = in.paged || in.typed;
    out.keys = in.paged;
    const int first = FirstSlot(in.note), room = SlotRoom(in.note, out.foot);
    const int n = static_cast<int>(in.rows.size());
    for (int i = 0; i < n; ++i) {
        if (i >= room) {
            out.rows_cut = n - room;
            break;
        }
        SlotOut& s = out.slots[static_cast<std::size_t>(first + i)];
        s.shown = true;
        s.kind = in.rows[static_cast<std::size_t>(i)].kind;
        s.alpha = in.rows[static_cast<std::size_t>(i)].fixed ? kFixedAlpha : 1.0f;
        s.row = i;
        ++out.rows_shown;
    }
    return out;
}

// The page's row under (x, y) (layout units, LayoutPoint), -1 none: a shown slot's rect.
inline int HitRow(const PageOut& page, float x, float y) {
    for (std::size_t i = 0; i < page.slots.size(); ++i) {
        const SlotOut& s = page.slots[i];
        if (s.shown && s.kind != Kind::kNote && kSlotRects[i].Contains(x, y)) return s.row;
    }
    return -1;
}

// Layout units -> window pixels (LayoutPoint's inverse: the layout fitted by the larger of the two scales).
struct Px {
    float x, y;
};
inline Px WindowPoint(float x, float y, int w, int h) {
    if (w <= 0 || h <= 0) return {0.0f, 0.0f};
    const float sw = 3840.0f / static_cast<float>(w), sh = 2160.0f / static_cast<float>(h);
    const float scale = sw > sh ? sw : sh;
    return {static_cast<float>(w / 2) + x / scale, static_cast<float>(h / 2) - y / scale};
}
// Pixels per layout unit at a window size (the probe line's fit).
inline float FitScale(int w, int h) {
    if (w <= 0 || h <= 0) return 0.0f;
    const float sw = static_cast<float>(w) / 3840.0f, sh = static_cast<float>(h) / 2160.0f;
    return sw < sh ? sw : sh;
}

// The probe line on a page's opening: "tabs: page=<id> rows=<n> panel=<x,y,w,h> first=<x,y,w,h> fit=<scale>".
inline std::string ProbeLine(const char* page, const PageOut& out, float fit) {
    const Rect* first = nullptr;
    for (std::size_t i = 0; i < out.slots.size(); ++i) {
        if (out.slots[i].shown) {
            first = &kSlotRects[i];
            break;
        }
    }
    if (first == nullptr && out.note) first = &kNote;
    char buf[256];
    const Rect none{0, 0, 0, 0};
    const Rect& f = first != nullptr ? *first : none;
    std::snprintf(buf, sizeof buf, "tabs: page=%s rows=%d panel=%g,%g,%g,%g first=%g,%g,%g,%g fit=%.3f", page,
                  out.rows_shown, kPanel.x, kPanel.y, kPanel.w, kPanel.h, f.x, f.y, f.w, f.h, fit);
    return buf;
}

inline constexpr const char* kNoPanelLine = "tabs: no N_CoopPanel_00, old pack: rows only";

}  // namespace CoopTabLayout
