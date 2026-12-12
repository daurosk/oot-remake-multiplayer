// SPDX-License-Identifier: GPL-3.0-or-later
// One cursor model for every list of co-op's own on the game's menu pages (menu-polish-01113, the owner: "Our custom
// menus are pretty buggy ... The quality should be as good as in game menus"). Before it, each list (the - page's
// rows and list, the + page's Find a game cells, Settings, Settings and look, the typing keys) worked out its own
// presses, ends and sounds: holding a direction moved one step only (the typing keys alone repeated), and a list that
// went round at its ends did so again and again while held.
//
// The rules, the game's own lists':
// - A press moves at once. Held, the same direction moves again after kRepeatDelayMs, then every kRepeatEveryMs
//   (the typing keys' timing since 0.11.5, which matches the game's Options list when held).
// - Only a fresh press may go round from the last line to the first (where a list goes round at all); a held
//   direction stops at the end (Presses tells the two apart: `repeats`).
// - Lines that cannot be picked (headings, notes, blank lines) are stepped over; with none in that direction the
//   cursor stays (Step).
// - One sound each: kSoundMove when the cursor really moved, kSoundDecide on a choice, kSoundBack on B / back.
//   Sounds are the game's own, played by name on the screen's xlink user (coop_pause_tab.h kScreenSound).
//
// Logic only (no game calls): tests/hookshot/menu_nav_test.cpp.
#pragma once

#include <cstddef>
#include <algorithm>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace CoopMenuNav {

inline constexpr std::uint64_t kRepeatDelayMs = 400;   // held this long: the first repeat
inline constexpr std::uint64_t kRepeatEveryMs = 90;    // then one step this often

// The game's menu sounds by name (heard in runs, 2026-11-19: "button_on" at a cursor step, "button_decide" at a
// choice; the strip's "mc_TabToRight" / "mc_TabToLeft"). Back is "mc_ReturnFromDetail", the game's own back from a
// detail (docs/game-ui.md "Sounds"): the "button_cancel" our pages played since 0.11.9 is in no table of the game's
// (the sound link file SLink2/slink2.Product.111.bslnk.zs, read 2026-11-24: button_on, button_decide,
// button_decide_Cancel, mc_OpenDetail, mc_ReturnFromDetail, SE_Sys_Cancel00; no button_cancel), so B was silent.
inline constexpr const char* kSoundMove = "button_on";
inline constexpr const char* kSoundDecide = "button_decide";
inline constexpr const char* kSoundBack = "mc_ReturnFromDetail";
inline constexpr const char* kSoundTabRight = "mc_TabToRight";
inline constexpr const char* kSoundTabLeft = "mc_TabToLeft";
// A refused press (A on a choice that cannot be taken now): the game's "no effect", as its Options page and its + pages
// have it.
inline constexpr const char* kSoundRefused = "button_noeffect";

// Row 424: the names above are the ACTS our menus make (named by the + pages' own names); each screen's sound user
// knows only its own names, and a name it does not know is silent (CoopModScreens::PlaySound: kUnknown). Runs of 0.13
// and 0.14.0 logged "NOT known" for button_on, button_decide and mc_ReturnFromDetail on the title and in the - menu.
// The sound link file (SLink2/slink2.Product.111.bslnk.zs, read 2026-12-11: its users are keyed by the CRC32 of
// "UI_" + the screen's RSDB UIScreen name) says what each of ours knows:
//  - UI_Title_00 (the title): mc_button_on, button_decide, Pa_Button_00_decide, mc_Title_Active. No back, no "no effect".
//  - UI_PlusMenu_00 (the + pages, Resident): button_on, button_decide, button_noeffect, Slide_L, Slide_R. No back.
//  - UI_MenuOverlay_00 (the tab strip, Resident): open, close_Direct, mc_TabToRight, mc_TabToLeft. No cursor sounds.
//  - (for the record) UI_SystemOption_00: button_on, button_decide, close_Direct, button_noeffect, button_check,
//    button_uncheck; UI_ImportantMenu_00 (Key Items): mc_CursorMove, mc_OpenDetail, mc_ReturnFromDetail. Co-op's own
//    CoopMenu_00 has no user in the file (UI_CoopMenu_00): it knows nothing.
enum class SoundScreen { kTitle, kPages, kStrip };

// The name the screen's own sound user has for the act (one of the kSound* above), or nullptr when that screen has
// none (then nothing is asked: the game's own page makes no sound there either). Pure: menu_nav_test.
inline const char* SoundOn(SoundScreen screen, const char* act) {
    if (act == nullptr) return nullptr;
    const std::string_view a(act);
    switch (screen) {
    case SoundScreen::kTitle:
        if (a == kSoundMove) return "mc_button_on";   // (the title's own cursor step)
        if (a == kSoundDecide) return kSoundDecide;
        return nullptr;
    case SoundScreen::kPages:
        if (a == kSoundMove || a == kSoundDecide || a == kSoundRefused) return act;
        return nullptr;
    case SoundScreen::kStrip:
        if (a == kSoundTabRight || a == kSoundTabLeft) return act;
        return nullptr;
    }
    return nullptr;
}

// Presses from the buttons held at each pad read: the buttons just pressed, plus the held `repeat_bits` again and
// again (one at a time, as the game's lists scroll). `repeats` (optional) gets the bits that are repeats only, not
// fresh presses: a list that goes round at its ends does so on a fresh press only.
class Repeat {
public:
    std::uint64_t Presses(std::uint64_t held, std::uint64_t now_ms, std::uint64_t repeat_bits,
                          std::uint64_t* repeats = nullptr) {
        const std::uint64_t fresh = held & ~last_;
        last_ = held;
        const std::uint64_t dirs = held & repeat_bits;
        std::uint64_t again = 0;
        if ((fresh & repeat_bits) != 0) {   // (a new direction pressed: its own delay from now)
            dirs_ = dirs, since_ = now_ms, last_step_ = now_ms, armed_ = true;
        } else if (dirs != dirs_) {   // (one of two let go: the rest waits for a press again)
            dirs_ = dirs, armed_ = false;
        } else if (armed_ && dirs != 0 && now_ms - since_ >= kRepeatDelayMs && now_ms - last_step_ >= kRepeatEveryMs) {
            again = dirs;
            last_step_ = now_ms;
        }
        if (repeats != nullptr) *repeats = again;
        return fresh | again;
    }
    // Everything held now counts as already pressed (a page just opened, or the pad given to another list): no press
    // and no repeat until it is let go and pressed again.
    void Forget(std::uint64_t held) {
        last_ = held;
        dirs_ = held, armed_ = false;
    }

private:
    std::uint64_t last_ = 0, dirs_ = 0, since_ = 0, last_step_ = 0;
    bool armed_ = false;   // a direction pressed while on this list: its hold repeats
};

// The left stick as one held direction for a menu (fix-owner7-stick-nav, the owner 2026-12-09: "When navigating the
// native tabs with a control stick, there's two separate highlights, one that goes normal speed and another that goes
// really fast ... When I use the dpad to navigate this issue doesn't occur"). Before, each pad read turned the stick
// into directions at one line (|axis| > 20000), while the axes still reached the game, whose own menus work out the
// stick's directions from the axes (Fritchii puts no stick bits 16-19 in the game's state: patch 0004): the game's
// focus walked at its own stick speed under ours. Now the pages give the game no axes while they hold the pad (or the
// d-pad bit of the direction where the game's cursor should follow), and this class gives ours one direction, as the
// d-pad: pushed past kPushed, held until back under kLetGo (no flicker at the line, which made fresh presses), one
// axis at a time (a diagonal is the bigger axis; the held one stays until the other leads by kSwitchBy).
inline constexpr std::int32_t kStickPushed = 20000;    // (about 61 %: the line the pages always used)
inline constexpr std::int32_t kStickLetGo = 12000;     // (about 37 %: held until back under this)
inline constexpr std::int32_t kStickSwitchBy = 4000;   // (a diagonal: the other axis leads by this to take over)
struct StickBits {
    std::uint64_t up, down, left, right;
};
class StickDirs {
public:
    // The direction bit held now from `x`, `y` (nn::hid: y up), 0 for none.
    std::uint64_t Bits(std::int32_t x, std::int32_t y, const StickBits& b) {
        const std::int64_t ax = x < 0 ? -std::int64_t{x} : x, ay = y < 0 ? -std::int64_t{y} : y;
        // (the held direction: kept while its axis stays past kLetGo the same way, and the other axis does not lead)
        if (held_ == 'x' && ax >= kStickLetGo && (x > 0) == positive_ && !(ay >= kStickPushed && ay > ax + kStickSwitchBy)) {
            return positive_ ? b.right : b.left;
        }
        if (held_ == 'y' && ay >= kStickLetGo && (y > 0) == positive_ && !(ax >= kStickPushed && ax > ay + kStickSwitchBy)) {
            return positive_ ? b.up : b.down;
        }
        held_ = 0;
        if (ax < kStickPushed && ay < kStickPushed) return 0;
        if (ay >= ax) {
            held_ = 'y', positive_ = y > 0;
            return positive_ ? b.up : b.down;
        }
        held_ = 'x', positive_ = x > 0;
        return positive_ ? b.right : b.left;
    }

private:
    char held_ = 0;   // (0, 'x' or 'y')
    bool positive_ = false;
};
// The d-pad bits of the stick directions in `bits` (the game's cursor follows our stick as it follows the d-pad).
inline std::uint64_t StickAsDpad(std::uint64_t bits, const StickBits& stick, const StickBits& dpad) {
    std::uint64_t out = 0;
    if ((bits & stick.up) != 0) out |= dpad.up;
    if ((bits & stick.down) != 0) out |= dpad.down;
    if ((bits & stick.left) != 0) out |= dpad.left;
    if ((bits & stick.right) != 0) out |= dpad.right;
    return out;
}

// The next line from `at` that `pickable(i)` allows, going `dir` (-1 or +1) among `count` lines; `at` when there is
// none that way. `wrap`: past the end, on round from the other end (only for a fresh press: see Presses).
template <typename Pickable>
int Step(int at, int dir, int count, bool wrap, Pickable pickable) {
    if (count <= 0 || dir == 0) return at;
    dir = dir < 0 ? -1 : 1;
    for (int k = 1; k <= count; ++k) {
        int i = at + dir * k;
        if (i < 0 || i >= count) {
            if (!wrap) return at;
            i = ((i % count) + count) % count;
        }
        if (i == at) return at;
        if (pickable(i)) return i;
    }
    return at;
}

// Whether a step from `at` going `dir` would move without going round (a held direction's repeat may be sent).
template <typename Pickable>
bool CanStep(int at, int dir, int count, Pickable pickable) {
    return Step(at, dir, count, false, pickable) != at;
}

// Typing with a pad: letter rows (design-menu-ux 3.2, G4; was one Letter row whose Left and Right walked the whole
// alphabet, up to 19 steps a letter). The list's rows are the keys, as a QWERTY keyboard (owner 2026-12-07, G4-qwerty):
// `1 2 3 4 5 6 7 8 9 0` / `q w e r t y u i o p` / `a s d f g h j k l` / `z x c v b n m` with the field's other signs
// after the last letter row while it fits, then the signs left over (a space last, on its own: "Space"). A letter or
// digit the field does not take is left out, a row left empty dropped. Up and Down pick the row, Left and Right the
// letter in it (about 3 steps a letter). X switches capitals where the field takes them (a password, co-op's menu's
// names): the small-letter rows show them then.
inline constexpr std::size_t kKeyRowChars = 24;   // a row's words with the picked letter's brackets (kRowChars)
inline constexpr int kKeyRowsMost = 6;            // the list's rows under the field's own (kCells)
inline constexpr std::string_view kKeyboardRows[4] = {"1234567890", "qwertyuiop", "asdfghjkl", "zxcvbnm"};
struct KeyRows {
    std::vector<std::string> rows;   // each row's letters (small letters; capitals with X)
    std::string set;                 // every letter the field takes from the pad
    bool caps = false;               // X switches capitals: some small letter's capital is in `set` too
};
// A letter as a row shows it ("Space" for a space).
inline std::string KeyWord(char c) { return c == ' ' ? std::string("Space") : std::string(1, c); }
inline KeyRows MakeKeyRows(std::string_view letters) {
    KeyRows k;
    k.set.assign(letters.begin(), letters.end());
    const auto has = [&](char c) { return letters.find(c) != std::string_view::npos; };
    std::string other;
    bool space = false;
    for (const char c : letters) {
        if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')) {
            if (c >= 'a' && c <= 'z' && has(static_cast<char>(c - 'a' + 'A'))) k.caps = true;   // (its row's place below)
        } else if (c >= 'A' && c <= 'Z' && has(static_cast<char>(c - 'A' + 'a'))) {
            // (reached by X on its small letter)
        } else if (c == ' ') {
            space = true;
        } else if (other.find(c) == std::string::npos) {
            other.push_back(c);   // (a sign, or a capital whose small letter the field does not take)
        }
    }
    // (a row of single letters: its width with the picked one's brackets)
    const auto fits = [](const std::string& row) { return row.size() * 2 - 1 + 2 <= kKeyRowChars; };
    int last_letters = -1;   // (the last letter row: the field's signs follow its letters)
    for (const std::string_view keys : kKeyboardRows) {
        std::string row;
        for (const char c : keys) {
            if (has(c)) row.push_back(c);
        }
        if (row.empty()) continue;
        k.rows.push_back(row);
        if (row.front() >= 'a' && row.front() <= 'z') last_letters = static_cast<int>(k.rows.size()) - 1;
    }
    if (last_letters >= 0) {
        std::string& row = k.rows[static_cast<std::size_t>(last_letters)];
        while (!other.empty() && fits(row + other.front())) row.push_back(other.front()), other.erase(0, 1);
    }
    while (!other.empty()) {
        std::string row;
        while (!other.empty() && (row.empty() || fits(row + other.front()))) row.push_back(other.front()), other.erase(0, 1);
        k.rows.push_back(row);
    }
    if (space) k.rows.emplace_back(1, ' ');
    return k;
}
// The row typing starts on: the first letter row (the q row, as a keyboard's hands), else the first row.
inline int KeyRowsHome(const KeyRows& k) {
    for (std::size_t i = 0; i < k.rows.size(); ++i) {
        if (!k.rows[i].empty() && k.rows[i].front() >= 'a' && k.rows[i].front() <= 'z') return static_cast<int>(i);
    }
    return 0;
}
// The letter at `row`, `col` (`col` past the row's end: its last), a capital when `caps` and the field takes it.
inline char KeyAt(const KeyRows& k, int row, std::size_t col, bool caps) {
    if (row < 0 || static_cast<std::size_t>(row) >= k.rows.size() || k.rows[static_cast<std::size_t>(row)].empty()) return 0;
    const std::string& r = k.rows[static_cast<std::size_t>(row)];
    const char c = r[col < r.size() ? col : r.size() - 1];
    if (caps && c >= 'a' && c <= 'z') {
        const char up = static_cast<char>(c - 'a' + 'A');
        if (k.set.find(up) != std::string::npos) return up;
    }
    return c;
}
// A row's words: its letters with a space between, the picked one (`picked` >= 0) in brackets: "q w [e] r t y u i o p".
inline std::string KeyRowText(const KeyRows& k, int row, int picked, bool caps) {
    std::string out;
    if (row < 0 || static_cast<std::size_t>(row) >= k.rows.size()) return out;
    const std::size_t n = k.rows[static_cast<std::size_t>(row)].size();
    const std::size_t at = picked < 0 ? n : std::min(static_cast<std::size_t>(picked), n - 1);
    for (std::size_t i = 0; i < n; ++i) {
        if (i > 0) out.push_back(' ');
        const std::string w = KeyWord(KeyAt(k, row, i, caps));
        out += i == at ? "[" + w + "]" : w;
    }
    return out;
}
// The letter rows' cursor: `dy` / `dx` one step (-1, 0, 1). Up and Down the row: a fresh press goes round the rows, a
// held one (`dy_held`) stops at the ends, as every list; the letter keeps its place (the row's last when shorter).
// Left and Right the letter in the row, round held too (a value turned, as the game's own number wheels). True when
// something moved (its sound then).
inline bool KeyRowsStep(int dy, int dx, bool dy_held, const KeyRows& k, int* row, std::size_t* col) {
    const int rows = static_cast<int>(k.rows.size());
    if (rows <= 0) return false;
    bool moved = false;
    if (*row < 0 || *row >= rows) *row = 0;
    if (dy != 0) {
        const int to = *row + (dy < 0 ? -1 : 1);
        if (to >= 0 && to < rows) {
            *row = to, moved = true;
        } else if (!dy_held && rows > 1) {
            *row = (to % rows + rows) % rows, moved = true;
        }
    }
    const std::size_t n = k.rows[static_cast<std::size_t>(*row)].size();
    if (*col >= n) *col = n - 1;
    if (dx != 0 && n > 1) {
        *col = (*col + (dx < 0 ? n - 1 : 1)) % n;
        moved = true;
    }
    return moved;
}

// What a list owned by someone else (the Mods tab's) last showed: which lines can be picked and the selected one, as
// read at the page's own refresh (its view is built then, never at each pad read: review-01112-h). `sent` counts the
// moves given to that list; a reading is only trusted while no move was given after it (Fill takes the count read
// BEFORE the view was built, so a refresh that raced a move is stale, never fresh). A held direction repeats only on a
// trusted reading; a stale one waits for the next refresh (asked for at each move).
struct ListReading {
    std::vector<bool> pickable;
    int selected = -1;
    std::uint64_t sent = ~std::uint64_t{0};   // (none yet: never trusted)

    void Fill(std::uint64_t sent_before_view, std::vector<bool> lines, int picked) {
        pickable = std::move(lines), selected = picked, sent = sent_before_view;
    }
    bool Trusted(std::uint64_t sent_now) const {
        return sent == sent_now && selected >= 0 && selected < static_cast<int>(pickable.size());
    }
    // A held Up (dir -1) or Down (+1) may go on: trusted, and a pickable line that way without going round.
    bool CanRepeat(int dir, std::uint64_t sent_now) const {
        if (!Trusted(sent_now)) return false;
        const auto& p = pickable;
        return CanStep(selected, dir, static_cast<int>(p.size()), [&p](int i) { return p[static_cast<std::size_t>(i)]; });
    }
};

// A bit mask of pickable lines (bit i: line i), as the - page keeps its rows and lines.
inline int StepMask(std::uint32_t mask, int at, int dir, bool wrap = false) {
    return Step(at, dir, 32, wrap, [mask](int i) { return (mask & (1u << i)) != 0; });
}

}  // namespace CoopMenuNav
