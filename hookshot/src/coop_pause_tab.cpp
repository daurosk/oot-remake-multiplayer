// SPDX-License-Identifier: GPL-3.0-or-later
// coop_pause_tab.h's logic: no game reads or calls, no log (the tests drive it).
#include "coop_pause_tab.h"
#include "coop/net/link_end.hpp"

#include "coop_browse.h"
#include "coop_version_names.h"
#include "coop_i18n.h"
#include "coop_chat_history.h"
#include "coop_fresh.h"
#include "coop_list_pages.h"
#include "coop_mods_tab.h"
#include "coop_native_ui.h"
#include "coop_text_fit.h"

#include "hos_coop_host.h"
#include "options.hpp"   // (coop::server::kMinHostPasswordChars)

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <utility>

namespace CoopPauseTab {

namespace {

// A screen whose updates stopped this long ago is taken as gone (the game updates an open menu once a frame).
constexpr std::uint64_t kStaleMs = 250;
constexpr std::uint64_t kTypingStartMs = 400;   // (an A this soon after typing began is the one that began it)
// A window over the page keeps it away this long after its last opening, open or closing update.
constexpr std::uint64_t kBlockMs = 250;

std::string Hex(std::uint64_t v) {
    char b[24];
    std::snprintf(b, sizeof b, "%#llx", static_cast<unsigned long long>(v));
    return b;
}

// What a screen shows, as one line (the part that is compared).
std::string Shows(const Facts& f) {
    char b[160];
    if (f.kind == Kind::kStrip) {
        std::snprintf(b, sizeof b, "%d tabs, %s menu, lights category %d, state %d", f.tabs,
                      f.mode == kPlusMode ? "the Plus" : "the Minus", f.lit, f.state);
    } else {
        std::snprintf(b, sizeof b, "page %d, asked %d, state %d", f.page, f.asked, f.state);
    }
    return b;
}

}  // namespace

Kind KindOf(std::uint64_t vtable_offset) {
    if (vtable_offset == kPagesVtable) return Kind::kPages;
    if (vtable_offset == kStripVtable) return Kind::kStrip;
    for (const std::uint64_t v : kBlockerVtables) {
        if (vtable_offset == v) return Kind::kBlocker;
    }
    return Kind::kOther;
}

// --- TextField ---

const std::string& TextField::Letters() const {
    static const std::string room = "abcdefghijklmnopqrstuvwxyz0123456789.:-_";   // (. and : for an address)
    // (a host's own password is 20 of the first 32, the letters of its codes, coop::server::nat::kLetters: those come
    // first, so the pad's up and down reach them soonest)
    static const std::string password =
        "ABCDEFGHJKLMNPQRSTUVWXYZ23456789IO01abcdefghijklmnopqrstuvwxyz!#$%&*+-.=?@_";
    static const std::string port = "0123456789";
    static const std::string address = "abcdefghijklmnopqrstuvwxyz0123456789.-:";
    return kind_ == Kind::kRoom ? room : kind_ == Kind::kPort ? port : kind_ == Kind::kAddress ? address : password;
}

int TextField::PortValue() const {
    if (kind_ != Kind::kPort || text_.empty() || text_.size() > 5) return 0;
    const int v = std::atoi(text_.c_str());
    return v >= 1 && v <= 65535 ? v : 0;
}

bool TextField::Allowed(char c) const {
    if (kind_ != Kind::kPassword) return Letters().find(c) != std::string::npos;
    return c > 0x20 && c < 0x7f;
}

void TextField::Cycle(int dir) {
    const std::string& letters = Letters();
    if (cursor_ >= text_.size()) {
        if (text_.size() >= Max()) return;
        text_.push_back(dir >= 0 ? letters.front() : letters.back());
        return;
    }
    const auto at = letters.find(text_[cursor_]);
    const std::size_t n = letters.size();
    const std::size_t i = at == std::string::npos ? 0 : (at + n + (dir >= 0 ? 1 : n - 1)) % n;
    text_[cursor_] = letters[i];
}

void TextField::Move(int dir) {
    if (dir < 0) {
        if (cursor_ > 0) --cursor_;
        return;
    }
    const std::size_t last = text_.size() < Max() ? text_.size() : text_.size() - 1;
    if (cursor_ < last) {
        ++cursor_;
    } else {
        cursor_ = last;   // (a full text: the cursor on its last letter, not past it)
    }
}

void TextField::Delete() {
    if (text_.empty()) return;
    if (cursor_ >= text_.size()) cursor_ = text_.size() - 1;
    text_.erase(cursor_, 1);
}

void TextField::Backspace() {
    if (cursor_ == 0 || text_.empty()) return;
    --cursor_;
    text_.erase(cursor_, 1);
}

bool TextField::Type(std::uint32_t cp) {
    if (cp >= 0x80) return false;
    char c = static_cast<char>(cp);
    if ((kind_ == Kind::kRoom || kind_ == Kind::kAddress) && c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');   // (any case)
    if (!Allowed(c) || text_.size() >= Max()) return false;
    if (cursor_ > text_.size()) cursor_ = text_.size();
    text_.insert(text_.begin() + static_cast<std::ptrdiff_t>(cursor_), c);
    ++cursor_;
    return true;
}

std::string TextField::Shown(bool typing, std::size_t room) const {
    std::string shown;
    std::size_t mark = std::string::npos;   // where the cursor's bracket went (a password may hold '[' itself)
    for (std::size_t i = 0; i <= text_.size(); ++i) {
        const bool here = typing && i == cursor_;
        if (here) mark = shown.size();
        if (i == text_.size()) {
            if (here) shown += "[ ]";
            break;
        }
        const char c = kind_ == Kind::kPassword && !here ? '*' : text_[i];
        shown += here ? std::string("[") + c + "]" : std::string(1, c);
    }
    if (shown.size() <= room) return shown;
    // (too long: the part around the cursor, so its letter stays in view)
    if (mark == std::string::npos) mark = shown.size();
    std::size_t from = mark > room / 2 ? mark - room / 2 : 0;
    if (from + room > shown.size()) from = shown.size() - room;
    return shown.substr(from, room);
}

// --- Page ---

// The menu open on System, the strip with its five tabs: R shows our page.
bool Page::CanShow(std::uint64_t now_ms) const {
    return CanStay(now_ms) && pages_.state == 2 && strip_.state == 2;
}

// The menu open, or opening, on System: our page stays, or comes back as the menu opens again. (Opening too: the menu
// opening again shows our page from its first update, and a run showed the pages open, state 2, while the strip still
// opens, state 1.)
bool Page::CanStay(std::uint64_t now_ms) const {
    // The menu's first frames (a run, 2026-11-19): the strip's first update of the opening comes a frame before the
    // pages', whose last update is still the closed one (state 0, old); then the pages are at 0 while the strip
    // opens, System's page already drawn. Both are the menu opening, on the page the pages last had.
    const bool pages_fresh = now_ms - pages_ms_ < kStaleMs;
    const bool pages_open = pages_fresh ? pages_.state == 1 || pages_.state == 2 || (pages_.state == 0 && strip_.state == 1)
                                        : strip_.state == 1;
    return usable_ && pages_.screen != 0 && strip_.screen != 0 && now_ms - strip_ms_ < kStaleMs && pages_open &&
           pages_.page == kSystemPage && pages_.asked == kSystemPage && (strip_.state == 1 || strip_.state == 2) &&
           strip_.mode == kPlusMode && strip_.tabs >= 4 && now_ms >= blocked_until_ms_;
}

bool Page::CanMinus(std::uint64_t now_ms) const {
    return minus_ok_ && strip_.screen != 0 && now_ms - strip_ms_ < kStaleMs && strip_.mode != kPlusMode &&
           (strip_.state == 1 || strip_.state == 2) && now_ms >= blocked_until_ms_;
}

// The pad while the - menu is up and ours can be used: R on Map onto ours, R / L among ours, L off the first back to
// Map. Buttons the module took are kept from the game until let go.
void Page::SetMinusRows(std::uint32_t shown) {
    minus_rows_ = shown & ((1u << kRows) - 1);
    if (minus_rows_ != 0 && (minus_rows_ & (1u << minus_row_)) == 0) MinusStep(1);   // (its row gone: the next shown)
}

void Page::MinusStep(int dir) {
    if (minus_rows_ == 0) return;
    for (int k = 1; k <= kRows; ++k) {
        const int r = ((minus_row_ + dir * k) % kRows + kRows) % kRows;
        if ((minus_rows_ & (1u << r)) == 0) continue;
        // (no wrap, as System's buttons; a row gone from under the cursor finds the next one around)
        if ((minus_rows_ & (1u << minus_row_)) != 0 && (dir > 0 ? r < minus_row_ : r > minus_row_)) return;
        minus_row_ = r;
        return;
    }
}

void Page::SetMinusLines(std::uint32_t pickable, bool raw) {
    minus_lines_ = pickable, minus_raw_ = raw;
    if (raw) return;   // (co-op's menu's own page: its selection is its own)
    if (pickable == 0) {
        minus_list_ = false, minus_line_ = -1;
        return;
    }
    if (minus_line_ < 0 || (pickable & (1u << minus_line_)) == 0) {   // (its line gone: the nearest after, else before)
        // (in the order the lines stand on screen: line 0 at the list's foot, row 365, FootOrder)
        const std::uint32_t shown = FootOrderMask(pickable);
        const int was = minus_line_ < 0 ? -1 : FootOrder(minus_line_);
        int at = -1;
        for (int k = std::max(was, 0); k < 32 && at < 0; ++k) {
            if ((shown & (1u << k)) != 0) at = k;
        }
        for (int k = std::min(was, 31); k >= 0 && at < 0; --k) {
            if ((shown & (1u << k)) != 0) at = k;
        }
        minus_line_ = at < 0 ? -1 : FootLine(at);
    }
}

void Page::MinusViewChanged(int row) {
    minus_row_ = row >= 0 && row < kRows ? row : 0;
    minus_list_ = false, minus_line_ = -1, minus_line_decide_ = -1, minus_moves_ = 0, minus_list_back_ = false;
}

void Page::MinusShowTab(int tab) {
    if (minus_tab_ < 0 || tab < 0 || tab >= kMinusTabs || tab == minus_tab_) return;
    minus_slide_ = tab > minus_tab_ ? 1 : -1;
    strip_sound_ = tab > minus_tab_ ? CoopMenuNav::kSoundTabRight : CoopMenuNav::kSoundTabLeft;
    minus_tab_ = tab;
    MinusTabMoved();
}

void Page::MinusEnterList() {
    if (minus_lines_ == 0 || minus_tab_ < 0) return;
    minus_list_ = true;
    if (!minus_raw_) SetMinusLines(minus_lines_, false);
}

void Page::MinusLineStep(int dir) {
    // (no wrap, as the rows; in the order the lines stand on screen: line 0, the Refresh line, at the foot, row 365)
    const int at = CoopMenuNav::StepMask(FootOrderMask(minus_lines_), minus_line_ < 0 ? -1 : FootOrder(minus_line_), dir);
    minus_line_ = at < 0 ? -1 : FootLine(at);
}

void Page::MinusTabMoved() {
    // (another page: the row its cursor was on when it was left, its first the first time, as the game's pages keep
    // theirs; the module sets its rows, and a row gone since finds the next shown: SetMinusRows)
    if (minus_row_tab_ >= 0 && minus_row_tab_ < kMinusTabs) minus_row_kept_[static_cast<std::size_t>(minus_row_tab_)] = minus_row_;
    minus_row_ = minus_tab_ >= 0 && minus_tab_ < kMinusTabs ? minus_row_kept_[static_cast<std::size_t>(minus_tab_)] : 0;
    // (design-menu-ux 3.2, G3a: the Multiplayer tab opens on its first button, always: in a game that is Your game,
    // whose page starts with who asks to join; the tree remembers nothing else)
    if (minus_tab_ == static_cast<int>(MinusPage::kMultiplayer)) minus_row_ = 0;
    minus_row_tab_ = minus_tab_;
    minus_rows_ = 0;
    minus_list_ = false, minus_line_ = -1, minus_lines_ = 0, minus_raw_ = false, minus_raw_back_ = false;
    minus_raw_back_keeps_ = false;
    minus_list_back_ = false, minus_moves_ = 0, minus_line_decide_ = -1;
    minus_decide_ = -1;
    minus_tab_changed_ = true;
}

std::uint64_t Page::MinusPad(std::uint64_t buttons, std::uint64_t down) {
    if (minus_tab_ < 0) {
        const std::uint64_t right = minus_native_ ? kPadR | kPadZR : kPadR;   // (the sequence's own R / ZR)
        if ((down & right) != 0 && strip_.lit == kMapCategory) {
            minus_tab_ = 0, minus_slide_ = 1;
            MinusTabMoved();
            if (minus_native_) {   // (the game's: the Map sequence opens CoopMenu_00)
                // (on every read while held: the game reads the pad several times a frame, and its step may take a
                // later read than this one; a held R is no new press, so no second step for the game or for ours)
                minus_pass_ |= down & right;
                return buttons & ~swallow_;
            }
            strip_sound_ = CoopMenuNav::kSoundTabRight;
            swallow_ |= buttons & ~kPadPassed;
            return buttons & kPadPassed & ~swallow_;
        }
        return buttons & ~swallow_;
    }
    if (typing_ >= 0) {   // (a field of a view typed into: every button is its, none reaches the game)
        TypingPad(down, buttons, pad_ms_);
        if (pages_sound_ != nullptr) strip_sound_ = std::exchange(pages_sound_, nullptr);   // (the strip plays ours)
        swallow_ |= buttons;
        return 0;
    }
    if (minus_rows_ == 0 && minus_lines_ != 0 && !minus_list_) {   // (a tab whose list is its page: the list's)
        minus_list_ = true;
        if (!minus_raw_) SetMinusLines(minus_lines_, false);
    }
    const bool up = (down & (kPadUp | kPadStickUp)) != 0, dn = (down & (kPadDown | kPadStickDown)) != 0;
    const bool left = (down & (kPadLeft | kPadStickLeft)) != 0, right = (down & (kPadRight | kPadStickRight)) != 0;
    if ((down & kPadR) != 0) {
        if (minus_tab_ < kMinusTabs - 1) {
            ++minus_tab_, minus_slide_ = 1;
            strip_sound_ = CoopMenuNav::kSoundTabRight;
            MinusTabMoved();
        }
        swallow_ |= kPadR;
    } else if ((down & (kPadZL | kPadZR)) != 0 && !(minus_list_ && minus_raw_)) {
        // (a list's page: the games list's 6 at a time, as the game's own long lists page)
        // (swallowed on every tab and view, but it clicks only when the list really pages: review-01110-c)
        minus_page_step_ = (down & kPadZR) != 0 ? 1 : -1;
        if (minus_pageable_) strip_sound_ = CoopMenuNav::kSoundMove;
        swallow_ |= kPadZL | kPadZR;
    } else if ((down & kPadL) != 0) {
        --minus_tab_, minus_slide_ = -1;   // (off the first: Map again)
        MinusTabMoved();
        if (minus_native_ && minus_tab_ < 0) {   // (the game's too: the Map sequence closes CoopMenu_00)
            swallow_ |= buttons & ~(kPadL | kPadB | kPadPlus | kPadMinus);
            return buttons & (kPadL | kPadB | kPadPlus | kPadMinus) & ~swallow_;
        }
        strip_sound_ = CoopMenuNav::kSoundTabLeft;
        swallow_ |= kPadL;
    } else if (minus_list_ && minus_raw_) {   // (co-op's menu's own page: the moves are its events)
        if ((down & kPadB) != 0 && (minus_rows_ != 0 || minus_raw_back_)) {
            // (back to the rows; a tab with none keeps the list; the tree's: the module, once its menu is on its first
            // page again, MinusLeaveList)
            if (minus_rows_ != 0 && !minus_raw_back_keeps_) minus_list_ = false;
            minus_list_back_ = true;
            strip_sound_ = CoopMenuNav::kSoundBack;
            swallow_ |= kPadB;
        } else if ((down & kPadB) == 0) {
            // (a held Up or Down: only while the menu's selection can go that way without going round)
            const bool rep_up = (minus_repeated_ & (kPadUp | kPadStickUp)) != 0;
            const bool rep_dn = (minus_repeated_ & (kPadDown | kPadStickDown)) != 0;
            const bool go_up = up && (!rep_up || minus_raw_up_), go_dn = dn && (!rep_dn || minus_raw_down_);
            const std::uint32_t moves = (go_up ? kMinusMoveUp : 0u) | (go_dn ? kMinusMoveDown : 0u) |
                                        (left ? kMinusMoveLeft : 0u) | (right ? kMinusMoveRight : 0u) |
                                        ((down & kPadA) != 0 ? kMinusMoveA : 0u);
            minus_moves_ |= moves;
            if ((moves & kMinusMoveA) != 0) strip_sound_ = CoopMenuNav::kSoundDecide;
            else if (moves != 0) strip_sound_ = CoopMenuNav::kSoundMove;
        }
    } else if (minus_list_) {
        if (((down & kPadB) != 0 || left) && minus_rows_ != 0) {
            minus_list_ = false;
            strip_sound_ = CoopMenuNav::kSoundBack;
            if ((down & kPadB) != 0) swallow_ |= kPadB;
        } else if (up || dn) {
            const int was = minus_line_;
            MinusLineStep(up ? -1 : 1);
            if (minus_line_ != was) strip_sound_ = CoopMenuNav::kSoundMove;
        } else if ((down & kPadA) != 0 && minus_line_ >= 0) {
            minus_line_decide_ = minus_line_;
            strip_sound_ = CoopMenuNav::kSoundDecide;
        }
    } else if (right && minus_lines_ != 0) {   // (into the list on the right)
        minus_list_ = true;
        if (!minus_raw_) SetMinusLines(minus_lines_, false);   // (a line picked)
        strip_sound_ = CoopMenuNav::kSoundMove;
    } else if ((up || dn) && minus_rows_ != 0) {
        const int was = minus_row_;
        MinusStep(up ? -1 : 1);
        if (minus_row_ != was) strip_sound_ = CoopMenuNav::kSoundMove;
    } else if ((down & kPadA) != 0 && (minus_rows_ & (1u << minus_row_)) != 0) {
        minus_decide_ = minus_row_;
        strip_sound_ = CoopMenuNav::kSoundDecide;
    }
    // (ours shows: its page has the pad; B (on the tab's own rows), + and - stay the game's, which close or change
    // the menu)
    const std::uint64_t game = kPadB | kPadPlus | kPadMinus | minus_pass_;   // (and the R / ZR that opened ours)
    swallow_ |= buttons & ~game;
    return buttons & game & ~swallow_;
}

std::uint64_t Page::Track(const Facts& f) {
    if (f.kind != Kind::kPages && f.kind != Kind::kStrip) return 0;
    Seen& s = f.kind == Kind::kPages ? pages_seen_ : strip_seen_;
    // (a new opening: the screen opening or open after it was closed or closing. The pages went from 0 straight to
    // 2 on the menu's second opening in a run (2026-11-20), never 1: the first opening's state was kept, our page did
    // not show, and the game took the A on our Multiplayer button and stopped taking B, + and A)
    const bool reopened = (f.state == 1 || f.state == 2) && (s.state == 0 || s.state == 3);
    if (s.gen == 0 || f.screen != s.screen || f.layout != s.layout || reopened) {
        s.screen = f.screen, s.layout = f.layout, s.gen = ++next_gen_;
    }
    s.state = f.state;
    return s.gen;
}

// The whole game stalled: no pad call and no screen update came for a while (a run: a game frozen for 40 s;
// a shader build or a save can take a few hundred ms). The screens are as fresh as they were before it, so their
// times move on by the gap; the first call after it would otherwise find them stale and give System back with
// the menu still open. That first call may be the pad's or any screen's update (the stall can end between the pad
// poll and the UI's updates of a frame), so both note it here first. Screens that stop while the other calls go on
// are still stale after kStaleMs.
void Page::AfterStall(std::uint64_t now_ms) {
    if (call_ms_ != 0 && now_ms > call_ms_ + kStaleMs) {
        const std::uint64_t gap = now_ms - call_ms_;
        if (pages_ms_ != 0) pages_ms_ = std::min(now_ms, pages_ms_ + gap);
        if (strip_ms_ != 0) strip_ms_ = std::min(now_ms, strip_ms_ + gap);
    }
    if (now_ms > call_ms_) call_ms_ = now_ms;
}

Page::Do Page::OnScreen(const Facts& f, std::uint64_t now_ms) {
    AfterStall(now_ms);
    Do d;
    Track(f);
    switch (f.kind) {
    case Kind::kBlocker:
        if (f.state >= 1 && f.state <= 3) {
            blocked_until_ms_ = now_ms + kBlockMs;
        }
        return d;
    case Kind::kPages: {
        pages_ = f, pages_ms_ = now_ms;
        return d;
    }
    case Kind::kStrip: {
        strip_ = f, strip_ms_ = now_ms;
        // (the - menu's tabs of ours: shown while its strip is open; gone with it, and ours with them)
        if (minus_ok_) {
            const bool minus_open = f.mode != kPlusMode && (f.state == 1 || f.state == 2);
            if (!minus_open && minus_tab_ >= 0) minus_tab_ = -1, MinusTabMoved();   // (closed: the view with it)
            if (!minus_open && typing_ >= 0) EndTyping(false);
            const int state = !minus_open ? -2 : minus_tab_;
            const std::uint64_t gen = strip_seen_.gen;
            if (state != minus_set_ || (minus_open && minus_gen_ != gen)) {
                d.set_minus = true, d.minus_shown = minus_open, d.minus_lit = minus_open ? minus_tab_ : -1;
                d.fill_minus = minus_open && minus_gen_ != gen;
                if (d.fill_minus) minus_gen_ = gen;
                d.minus_slide = std::exchange(minus_slide_, 0);
                minus_set_ = state;
            }
        }
        return d;
    }
    case Kind::kOther:
        break;
    }
    return d;
}

std::uint64_t Page::OnPad(std::uint64_t buttons, std::uint64_t now_ms) {
    AfterStall(now_ms);
    pad_ms_ = now_ms;
    const std::uint64_t down = buttons & ~pad_last_;
    pad_last_ = buttons;
    // (the - page's rows and list: a held Up or Down steps again, as the game's own lists; never round, since
    // MinusStep and MinusLineStep stop at the ends. Typing has its own repeat: TypingPad)
    const std::uint64_t vertical = kPadUp | kPadDown | kPadStickUp | kPadStickDown;
    const std::uint64_t repeated = minus_repeat_.Presses(buttons, now_ms, vertical) & ~down;
    minus_repeated_ = repeated;
    swallow_ &= buttons;   // (let go: the game gets it again)
    minus_pass_ &= buttons;   // (the R / ZR that opened ours: let go, a new one is ours)
    if (CanMinus(now_ms)) {   // (the - menu: its tabs of ours)
        return MinusPad(buttons, minus_tab_ >= 0 && typing_ < 0 ? down | repeated : down);
    }
    if ((down & kPadA) != 0 && system_button_ == 1 && settings_ok_ && longshot_menu_ && CanShow(now_ms)) {
        // (player report 261: Longshot Settings is Longshot's own menu, opened over the pause menu by the module.
        // The A is ours: the game does not know the button)
        open_longshot_ = true;
        pages_sound_ = CoopMenuNav::kSoundDecide;
        swallow_ |= kPadA;
        return buttons & ~swallow_;
    }
    if ((down & kPadA) != 0 && system_button_ >= 0 && now_ms >= blocked_until_ms_) {   // (a window's own A: its)
        // (A on System's button of ours, Longshot's menu not to open now: never the game's. It does not know the
        // button, and after an A on it its System page took no B, + or A any more: the menu stuck open)
        swallow_ |= kPadA;
        refused_a_ = true;
    }
    return buttons & ~swallow_;
}

void Page::StartTyping(int which) {
    if (minus_tab_ < 0) return;   // (a view on the - menu's)
    typing_ = which >= 0 && which < kFields ? which : 0;
    typing_was_ = Field(typing_).text();
    rows_ = CoopMenuNav::MakeKeyRows(Field(typing_).Letters());
    key_ = CoopMenuNav::KeyRowsHome(rows_);   // (the q row: a name starts on letters, the number row above it)
    letter_ = 0;
    // (a password starts in capitals: a host's join codes are capitals and digits, coop::server::nat::kLetters)
    caps_ = rows_.caps && Field(typing_).kind() == TextField::Kind::kPassword;
    typing_repeat_.Forget(pad_last_);   // (the direction held as typing starts is not a press of the keys)
    swallow_ |= pad_last_;   // (the A that started it is not the first key's press)
    typing_from_ms_ = pad_ms_;   // (nor the same A coming again: a click's A, in two pulses, typed the first key)
}

void Page::EndTyping(bool ok) {
    if (typing_ < 0) return;
    if (!ok) Field(typing_).Set(typing_was_);
    typed_ = ok ? typing_ : -1;
    typing_ = -1;
    rows_ = {};
    pages_sound_ = CoopMenuNav::kSoundDecide;
}

char Page::TypingLetter() const {
    if (typing_ < 0) return 0;
    return CoopMenuNav::KeyAt(rows_, key_, letter_, caps_);
}

void Page::HoverKey(int row) {
    if (typing_ < 0 || row < 0 || row >= static_cast<int>(rows_.rows.size()) || row == key_) return;
    key_ = row;
    CoopMenuNav::KeyRowsStep(0, 0, false, rows_, &key_, &letter_);   // (the letter's place kept within the row)
    pages_sound_ = CoopMenuNav::kSoundMove;
}

void Page::PressKey(int row) {
    if (typing_ < 0 || row < 0 || row >= static_cast<int>(rows_.rows.size())) return;
    key_ = row;
    CoopMenuNav::KeyRowsStep(0, 0, false, rows_, &key_, &letter_);   // (the letter's place kept within the row)
    if (const char c = TypingLetter(); c != 0) Field(typing_).Type(static_cast<unsigned char>(c));
    pages_sound_ = CoopMenuNav::kSoundDecide;
}

const char* TypingTitle(int which) {
    switch (which) {
    case 1: return "Join password";
    case 2: return "New join password";
    case 3: return "Port";
    case 4: return "Relay";
    case 5: return "Search";
    case 6: return "Your room name";
    default: return "Room name";
    }
}

std::vector<ListLine> KeyLines(const CoopMenuNav::KeyRows& keys, int row, std::size_t col, bool caps) {
    std::vector<ListLine> out(kListRows);
    const int n = std::min(static_cast<int>(keys.rows.size()), kListRows - 1);
    for (int i = 0; i < n; ++i) {
        ListLine& l = out[static_cast<std::size_t>(i) + 1];
        // (the picked row's letter in brackets; the others plain, dimmed by the module as the browser's games)
        l.name = CoopMenuNav::KeyRowText(keys, i, i == row ? static_cast<int>(col) : -1, caps);
        l.own_name = true;   // (letters, never the table's words)
    }
    return out;
}

std::vector<ListLine> TypingLines(int which, const TextField& f, const CoopMenuNav::KeyRows& keys, int row,
                                  std::size_t col, bool caps) {
    std::vector<ListLine> out = KeyLines(keys, row, col, caps);
    out[0] = {TypingTitle(which), f.Shown(true, kListValueChars)};
    out[0].own_value = true;   // (what is typed: the player's own text, never looked up)
    return out;
}

void Page::TypingPad(std::uint64_t down, std::uint64_t held, std::uint64_t now_ms) {
    TextField& f = Field(typing_);
    if ((down & kPadPlus) != 0) {   // (done: the row shows what was typed)
        EndTyping(true);
        return;
    }
    if ((down & kPadA) != 0 && now_ms - typing_from_ms_ >= kTypingStartMs) {
        PressKey(key_);
        if (typing_ < 0) return;
    }
    // B is Cancel, the field as it was (a tester: B should back out of typing, not take letters off); Y takes
    // the letter before the cursor off, as the Backspace key does; X switches capitals where the field takes them.
    if ((down & kPadB) != 0) {
        EndTyping(false);
        return;
    }
    if ((down & kPadY) != 0) {
        f.Backspace();
        pages_sound_ = CoopMenuNav::kSoundMove;
    }
    if ((down & kPadX) != 0 && rows_.caps) {
        caps_ = !caps_;
        pages_sound_ = CoopMenuNav::kSoundMove;
    }
    if ((down & (kPadL | kPadZL)) != 0) f.Move(-1);
    if ((down & (kPadR | kPadZR)) != 0) f.Move(+1);
    const std::uint64_t up = kPadUp | kPadStickUp, dn = kPadDown | kPadStickDown;
    const std::uint64_t left = kPadLeft | kPadStickLeft, right = kPadRight | kPadStickRight;
    const std::uint64_t dirs = up | dn | left | right;
    // (one cursor model, coop_menu_nav.h: up and down the letter row, round on a fresh press only; Left and Right the
    // letter in it, round held too; a held direction again and again, as the game's own lists)
    std::uint64_t held_again = 0;
    const std::uint64_t moves = typing_repeat_.Presses(held, now_ms, dirs, &held_again);
    const int dy = (moves & dn) != 0 ? 1 : (moves & up) != 0 ? -1 : 0;
    const int dx = (moves & right) != 0 ? 1 : (moves & left) != 0 ? -1 : 0;
    if (CoopMenuNav::KeyRowsStep(dy, dx, (held_again & (up | dn)) != 0, rows_, &key_, &letter_)) {
        pages_sound_ = CoopMenuNav::kSoundMove;
    }
}

bool Page::Key(std::uint32_t vk, bool repeat) {
    if (typing_ < 0) return false;
    TextField& f = Field(typing_);
    switch (vk) {
    case 0x25: f.Move(-1); return true;      // VK_LEFT
    case 0x27: f.Move(+1); return true;      // VK_RIGHT
    case 0x26: CoopMenuNav::KeyRowsStep(-1, 0, repeat, rows_, &key_, &letter_); return true;   // VK_UP, VK_DOWN: the row
    case 0x28: CoopMenuNav::KeyRowsStep(+1, 0, repeat, rows_, &key_, &letter_); return true;
    case 0x08: f.Backspace(); return true;   // VK_BACK
    case 0x2e: f.Delete(); return true;      // VK_DELETE
    case 0x0d:                               // VK_RETURN: done
        if (!repeat) EndTyping(true);
        return true;
    case 0x1b:                               // VK_ESCAPE: as it was
        if (!repeat) EndTyping(false);
        return true;
    default:
        return false;   // (a letter comes as its character, Char)
    }
}

bool Page::Char(std::uint32_t cp) {
    if (typing_ < 0) return false;
    Field(typing_).Type(cp);
    return true;   // (every character is the field's while it is typed into, taken or not)
}

const char* Page::TakePagesSound() {
    return std::exchange(pages_sound_, nullptr);
}

// --- the rows ---

int RowOfButton(const std::string& name) {
    if (name.size() != 12 || name.compare(0, 11, "Pa_Button_0") != 0) return -1;
    const int row = name[11] - '0';
    return row >= 0 && row < kButtonRows ? row : -1;
}

float SlideProgress(std::uint64_t ms) {
    // (the measured progress at each 1/60 s update after the press: Items to System, 2026-11-19)
    static constexpr float kCurve[] = {0.0f,   0.179f, 0.319f, 0.426f, 0.508f, 0.570f, 0.619f, 0.662f, 0.706f,
                                       0.749f, 0.788f, 0.823f, 0.854f, 0.881f, 0.904f, 0.924f, 0.941f, 0.956f,
                                       0.967f, 0.977f, 0.984f, 0.990f, 0.994f, 0.997f, 0.9987f, 0.9996f, 1.0f};
    constexpr std::size_t kLast = sizeof kCurve / sizeof kCurve[0] - 1;
    const float at = static_cast<float>(ms) * 60.0f / 1000.0f;
    if (at >= static_cast<float>(kLast)) return 1.0f;
    const std::size_t i = static_cast<std::size_t>(at);
    const float frac = at - static_cast<float>(i);
    return kCurve[i] + (kCurve[i + 1] - kCurve[i]) * frac;
}

MinusSlideOffsets MinusSlideAt(int from, int to, float p) {
    p = std::clamp(p, 0.0f, 1.0f);
    MinusSlideOffsets o;
    if (from < 0 && to >= 0) {   // (R on Map: ours in from the right, the Map out to the left)
        o.page = kPageWidth * (1.0f - p), o.map = -kPageWidth * p;
    } else if (from >= 0 && to < 0) {   // (L on our first: ours out to the right, the Map back from the left)
        o.page = kPageWidth * p, o.map = -kPageWidth * (1.0f - p);
    } else if (from >= 0 && to >= 0 && from != to) {   // (between ours: the next from the side it lies on)
        o.page = (to > from ? kPageWidth : -kPageWidth) * (1.0f - p), o.map = -kPageWidth;
    }
    return o;
}

bool MenuUpFrom(int strip_state, std::uint64_t seen_ms, std::uint64_t now_ms) {
    return (strip_state == 1 || strip_state == 2) && seen_ms != 0 && now_ms >= seen_ms && now_ms - seen_ms < kMenuUpMs;
}

bool MenuUpFrom(int strip_state, std::uint64_t seen_ms, std::uint64_t now_ms, std::uint64_t seen_present,
                std::uint64_t now_present) {
    return (strip_state == 1 || strip_state == 2) && seen_ms != 0 && now_ms >= seen_ms &&
           !CoopFresh::Stale(now_ms - seen_ms, kMenuUpMs, seen_present, now_present);
}

bool PagesUpFrom(std::uint64_t seen_ms, std::uint64_t now_ms, std::uint64_t seen_present, std::uint64_t now_present) {
    return seen_ms != 0 && now_ms >= seen_ms &&
           !CoopFresh::Stale(now_ms - seen_ms, kPagesUpMs, seen_present, now_present);
}

bool FreePlayFresh(bool free_play, std::uint64_t made_ms, std::uint64_t now_ms, std::uint64_t made_present,
                   std::uint64_t now_present) {
    return free_play && made_ms != 0 && now_ms >= made_ms &&
           !CoopFresh::Stale(now_ms - made_ms, kFreePlayFreshMs, made_present, now_present);
}

bool MapUnderHidden(bool hide, bool up, bool sliding, bool native, std::uint64_t open_ms, std::uint64_t seen_ms,
                    std::uint64_t now_ms) {
    if (!hide || !up || sliding) return false;
    if (!native) return true;
    return open_ms != 0 && now_ms >= open_ms && now_ms - open_ms >= kMapUnderAfterMs && seen_ms != 0 &&
           now_ms >= seen_ms && now_ms - seen_ms < kMenuUpMs;
}

bool MapUnderHidden(bool hide, bool up, bool sliding, bool native, std::uint64_t open_ms, std::uint64_t seen_ms,
                    std::uint64_t now_ms, std::uint64_t seen_present, std::uint64_t now_present) {
    if (!hide || !up || sliding) return false;
    if (!native) return true;
    return open_ms != 0 && now_ms >= open_ms && now_ms - open_ms >= kMapUnderAfterMs && seen_ms != 0 &&
           now_ms >= seen_ms && !CoopFresh::Stale(now_ms - seen_ms, kMenuUpMs, seen_present, now_present);
}

bool CoopMenuNewOpening(bool known, bool same, std::uint64_t seen_ms, std::uint64_t now_ms, std::uint64_t seen_present,
                        std::uint64_t now_present) {
    if (!known || !same || seen_ms == 0 || now_ms < seen_ms) return true;   // (a clock that went back: a gap)
    return CoopFresh::Stale(now_ms - seen_ms, kCoopMenuGapMs, seen_present, now_present);
}

bool CoopMenuGivenUp(std::uint64_t ours_ms, std::uint64_t ours_present, std::uint64_t seen_ms, std::uint64_t seen_present,
                     std::uint64_t now_ms, std::uint64_t now_present) {
    if (ours_ms == 0 || now_ms < ours_ms || now_ms - ours_ms < kCoopMenuWaitMs) return false;
    if (now_present < ours_present || now_present - ours_present < kCoopMenuWaitPresents) return false;
    if (seen_ms == 0 || now_ms < seen_ms) return true;
    return CoopFresh::Stale(now_ms - seen_ms, kCoopMenuWaitMs, seen_present, now_present);
}

MapPaneBack MapPaneOnLookAgain(std::uint64_t was_pane, std::uint64_t pane, bool hidden, bool was_shown, bool sliding) {
    MapPaneBack b;
    if (pane == 0 || pane != was_pane) return b;
    b.show = hidden && was_shown;
    b.place = sliding;
    return b;
}

bool MapPaneGiveBack(bool was_shown, bool map_type_keyed, bool menu_mode) {
    return was_shown && (!map_type_keyed || menu_mode);
}

bool MapOldPanesTouched(std::uint64_t known_layout, std::uint64_t layout, bool reopened) {
    // (a layout change: never; the same layout: only by the reopened look-up's own pane-by-pane rule)
    return known_layout != 0 && layout == known_layout && reopened;
}

bool LayoutOwnShown(int* seen, bool shown_now) {
    if (*seen < 0) *seen = shown_now ? 1 : 0;
    return *seen != 0;
}

namespace {
// Whether a code line's mod name (exefs_patches.txt, see ModCodeBuiltIn) is one `take` wants.
template <class F>
bool AnyCodeLine(std::string_view list, F take) {
    while (!list.empty()) {
        const std::size_t end = list.find('\n');
        std::string_view line = list.substr(0, end);
        list = end == std::string_view::npos ? std::string_view{} : list.substr(end + 1);
        if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
        if (line.empty() || line.front() == '#') continue;
        // (mod, file, hash, kind, note: the fourth field)
        std::size_t at = 0;
        for (int i = 0; i < 3 && at != std::string_view::npos; ++i) {
            at = line.find('\t', at);
            if (at != std::string_view::npos) ++at;
        }
        if (at == std::string_view::npos) continue;
        if (line.substr(at, line.find('\t', at) - at) == "code" && take(line.substr(0, line.find('\t')))) return true;
    }
    return false;
}
}  // namespace

bool ModCodeBuiltIn(std::string_view list) {
    return AnyCodeLine(list, [](std::string_view) { return true; });
}

bool SnailCodeBuiltIn(std::string_view list) {
    return AnyCodeLine(list, [](std::string_view mod) {
        std::string m(mod);
        for (char& c : m) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        return m.find("character select") != std::string::npos;
    });
}

bool CharselCodeBuiltIn(std::string_view list) {
    if (SnailCodeBuiltIn(list)) return true;
    return AnyCodeLine(list, [](std::string_view mod) {
        const std::size_t slash = mod.rfind('/');
        std::string leaf(slash == std::string_view::npos ? mod : mod.substr(slash + 1));
        for (char& c : leaf) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        return leaf == "coop-puppet";
    });
}

bool NameStuck(int strip_state, std::uint64_t open_ms, float own, float text) {
    const auto real = [](float a) { return std::isfinite(a) && a >= 0.0f && a <= 1.0f; };
    return strip_state == 2 && open_ms > kNameFadeMs && real(own) && real(text) && (own < 1.0f || text < 1.0f);
}

std::vector<float> TabRowX(float first, float step, int game, int n) {
    std::vector<float> x;
    if (n <= 0) return x;
    game = std::clamp(game, 1, n);
    // (centred where the game's shown tabs were)
    const float left = first + step * static_cast<float>(game - n) / 2.0f;
    for (int i = 0; i < n; ++i) x.push_back(left + step * static_cast<float>(i));
    return x;
}

bool LayoutLookAgain(bool known, std::uint64_t known_screen, int known_state, std::uint64_t screen, int state) {
    if (!known || known_screen != screen) return true;
    const auto open = [](int s) { return s == 1 || s == 2; };
    if (state == 1 && known_state != 1) return true;   // (an opening: maybe another screen at this place)
    return open(state) && !open(known_state);          // (open again after closing or closed)
}

HopStep CharactersHopNext(CharactersHop& h, bool ours, bool minus_open, int lit, std::uint64_t now_ms) {
    if (!minus_open) return HopStep::kGiveUp;   // (not the open screen any more: not one tap more)
    if (h.started_ms == 0) h.started_ms = now_ms;
    if (now_ms - h.started_ms > kHopMaxMs) return HopStep::kGiveUp;
    if (now_ms < h.tap_until_ms) return HopStep::kTapL;   // (the last L still held)
    if (h.taps >= kHopMaxTaps) return HopStep::kGiveUp;
    if (now_ms < h.next_ms) return HopStep::kWait;
    if (!ours) {
        if (lit < 0) return HopStep::kWait;
        if (!GameMinusCategory(lit)) return HopStep::kDone;   // (not Key Items, Threads or Map: Characters)
        if (h.off_taps > 0 && lit == h.prev_lit) return HopStep::kDone;   // (the left edge: the last tap moved nothing)
        h.prev_lit = lit;
        ++h.off_taps;
    }
    ++h.taps;
    h.next_ms = now_ms + kHopGapMs;
    h.tap_until_ms = now_ms + kHopTapMs;
    return HopStep::kTapL;
}

std::uint64_t CharactersHoldPad(CharactersHold& h, bool minus_open, bool ours, int category, std::uint64_t buttons,
                                std::uint64_t now_ms, bool* held) {
    constexpr std::uint64_t left = kPadL | kPadZL, right = kPadR | kPadZR;
    const std::uint64_t now_keys = buttons & (left | right);
    const std::uint64_t down = now_keys & ~h.last;
    h.last = now_keys;
    h.kept &= now_keys;   // (let go: decided again at its next press)
    if (held != nullptr) *held = false;
    if (!minus_open || ours) return buttons & ~h.kept;
    std::uint64_t tap = 0;
    if (down != 0) {
        const bool l = (down & left) != 0, r = (down & right) != 0;
        const bool settled = h.passed_ms == 0 || now_ms < h.passed_ms || now_ms - h.passed_ms >= kHoldSettleMs;
        // (L from Map or Threads of Time, R from Key Items or Threads of Time: never onto the page, either way round)
        const bool l_ok = !l || category == 1 || category == 2, r_ok = !r || category == 6 || category == 1;
        if (settled && l_ok && r_ok) {
            h.passed_ms = now_ms;
            tap = down;
        } else if (held != nullptr) {
            *held = l && category == 6;
        }
    }
    h.kept |= now_keys;   // (a tap goes through at this read only; a key held from before not at all)
    return buttons & ~(h.kept & ~tap);
}

PerformanceAct PerformanceNext(PerformanceWatch& w, bool on, int step, bool pressed, std::uint64_t now_ms) {
    if (!on) {
        const bool was = w.on;
        w = PerformanceWatch{};
        return was ? PerformanceAct::kSay : PerformanceAct::kNone;   // (its end said once)
    }
    if (!w.on || step != w.step) {
        w.on = true, w.step = step, w.step_ms = now_ms;
        return PerformanceAct::kSay;
    }
    const bool stuck = step >= 0 && step < kPerformanceDone && now_ms >= w.step_ms &&
                       now_ms - w.step_ms >= kPerformanceStuckMs;
    if (!stuck || !pressed) return PerformanceAct::kNone;
    w.step_ms = now_ms;   // (once per stuck spell: the next only after another kPerformanceStuckMs)
    return PerformanceAct::kUnstick;
}

SnailEdge SnailEdgeFrom(bool open, std::uint64_t edge_ms, int strip_state, std::uint64_t strip_seen_ms, std::uint64_t now_ms) {
    const bool up = MenuUpFrom(strip_state, strip_seen_ms, now_ms);
    if (open) {
        if (strip_state != 1 && strip_state != 2) return SnailEdge::kClose;
        return up ? SnailEdge::kOpen : SnailEdge::kWait;   // (the strip not seen lately, still up: a stall)
    }
    return up && strip_seen_ms > edge_ms ? SnailEdge::kOpen : SnailEdge::kWait;
}

SnailPadState SnailPadFrom(std::uint64_t seen_ms, std::uint64_t now_ms, std::uint64_t reads) {
    if (reads <= kSnailStaleReads) return SnailPadState::kDrive;   // (the game held still, not his screen gone)
    const std::uint64_t since = now_ms >= seen_ms ? now_ms - seen_ms : 0;   // (a clock that went back: just seen)
    if (since > kSnailGoneMs) return SnailPadState::kGone;
    return since > kSnailPauseMs ? SnailPadState::kPause : SnailPadState::kDrive;
}

float Ahead(float prev, float now, float limit) {
    const float step = now - prev, next = now + step;
    if ((step > 0 && now <= limit && next > limit) || (step < 0 && now >= limit && next < limit)) {
        return limit;
    }
    return next;
}

std::pair<float, float> LayoutPoint(int px, int py, int w, int h) {
    if (w <= 0 || h <= 0) return {0.0f, 0.0f};
    const float sw = 3840.0f / static_cast<float>(w), sh = 2160.0f / static_cast<float>(h);
    const float scale = sw > sh ? sw : sh;
    return {static_cast<float>(px - w / 2) * scale, static_cast<float>(h / 2 - py) * scale};
}

int PlayerPages(int listed, int slots) {
    slots = std::clamp(slots, 2, kRows - 1);
    return listed <= slots ? 1 : (listed + slots - 2) / (slots - 1);
}

int PlayerIndex(int listed, int page, int row, int slots) {
    slots = std::clamp(slots, 2, kRows - 1);
    if (row < 0 || row >= slots || listed <= 0) return -1;
    if (listed <= slots) return row < listed ? row : -1;
    if (row == slots - 1) return -1;   // (the page's turn)
    const int pages = PlayerPages(listed, slots);
    const int i = ((page % pages + pages) % pages) * (slots - 1) + row;
    return i < listed ? i : -1;
}

int PlayerSlots(const Session& s) {
    return s.in_one ? kPlayersRowChat : kRows - 1;   // (in a session row 3 is Chat: three players, or two and the turn)
}

namespace {

// At most kRowChars letters of width (and bytes), with "..." when cut (coop_text_fit.h).
std::string Fit(std::string t) { return CoopTextFit::Fit(t, kRowChars); }

// At most `n` letters of width (and bytes), with "..." when cut.
std::string FitWidth(std::string t, std::size_t n) { return CoopTextFit::Fit(t, n); }

// A line over up to `rows` rows of `width` bytes, broken at spaces (a word longer than a row is cut); the last row ends
// in "..." when more is left.
std::vector<std::string> Wrap(const std::string& text, std::size_t rows, std::size_t width = kRowChars) {
    std::vector<std::string> out;
    std::size_t at = 0;
    while (out.size() < rows) {
        while (at < text.size() && text[at] == ' ') ++at;
        if (at >= text.size()) break;
        if (out.size() + 1 == rows) {   // (the last row: the rest, cut to fit)
            out.push_back(FitWidth(text.substr(at), width));
            break;
        }
        const std::size_t end = CoopTextFit::LineEnd(text, at, width);   // (by width; never inside a letter)
        out.push_back(text.substr(at, end - at));
        at = end;
    }
    return out;
}

}  // namespace

std::vector<std::string> RowTexts(const SessionView& v) {
    std::vector<std::string> rows(kRows);
    std::vector<char> done(kRows, 0);   // (a row already in the player's language: built around a name)
    // (0.11.9: five fixed entries; a word of what co-op does now only where it changes what the entry opens)
    rows[kRowFind] = "Find a game";
    if (v.s.failed && !v.s.in_one) {
        rows[kRowHost] = "Co-op failed: why";
    } else if (v.connecting && v.s.hosting) {
        rows[kRowHost] = "Starting to host...";
    } else if (v.s.hosting) {
        if (v.asking.size() == 1) {
            rows[kRowHost] = CoopI18n::TrAround("Your game: ", v.asking.front(), " asks");   // (a name: put in as it is)
            done[kRowHost] = true;
        } else {
            rows[kRowHost] = v.asking.empty() ? std::string("Your game") : "Your game: " + std::to_string(v.asking.size()) + " ask";
        }
    } else {
        rows[kRowHost] = "Host a game";
    }
    if (!v.turned_away.empty()) {
        rows[kRowJoin] = v.link_loop ? kLinkLostHeader : "Turned away";   // (co-op is still on: the Join view leaves it)
    } else if (v.s.wait_host) {
        rows[kRowJoin] = !v.note.empty() ? v.note : "Copy answer code";   // (what the copy on this row did)
    } else if (v.connecting && !v.s.hosting) {
        rows[kRowJoin] = "Connecting...";
    } else if (v.s.by_launcher) {
        rows[kRowJoin] = "Your game";
    } else if (v.s.in_one && !v.s.hosting) {
        rows[kRowJoin] = "Your game";
    } else {
        rows[kRowJoin] = "Join a game";
    }
    rows[kRowPlayers] = v.players <= 0 ? "Players"
                        : v.players == 1 ? "Players (just you)"
                                         : "Players (" + std::to_string(v.players) + ")";
    rows[kRowSettings] = "Co-op settings";
    // (the rows in the player's language before the cut: the composed ones are the
    // table's shapes, a player's own name comes back as it is)
    for (std::size_t i = 0; i < rows.size(); ++i) rows[i] = Fit(done[i] ? std::move(rows[i]) : CoopI18n::Tr(std::move(rows[i])));
    return rows;
}

const char* RowHelp(RowAction a) {
    switch (a) {
    case RowAction::kOpenMain: return "Co-op's own menu: what co-op is doing now, with Host, Join, Stop and Leave.";
    case RowAction::kCopyCode: return "Copies your game's room name or code. Send it to your friends so they can join.";
    case RowAction::kAllow: return "Lets in the first player who asks to join your game.";
    case RowAction::kHost: return "Starts hosting a game on this PC now. Your friends play on your save.";
    case RowAction::kPasteAnswer: return "Pastes the answer code a friend sent you back, so they can come in.";
    case RowAction::kCopyAnswer: return "Copies this game's answer code. Send it to the host so they can let you in.";
    case RowAction::kBack: return "Back to the rows before. B does the same.";
    case RowAction::kDeny: return "Refuses the first player who asks to join your game.";
    case RowAction::kJoinPaste: return "Joins with the code you copied. You play on the host's save; yours are not touched.";
    case RowAction::kRejoin: return "Joins the last game you played in again.";
    case RowAction::kCopyLan: return "Copies your address on this network. Friends paste it in Join a game's Room row.";
    case RowAction::kCopyVpn: return "Copies your address on your VPN. Friends paste it in Join a game's Room row.";
    case RowAction::kMorePlayers: return "The next page of players.";
    case RowAction::kHostControls: return "The host's controls for this player: mute them for everyone, kick or ban.";
    case RowAction::kTeleport: return "Takes you to this player.";
    case RowAction::kOwnVoice: return "Mutes this player's voice for you only, or lets you hear it again.";
    case RowAction::kOwnChat: return "Hides this player's chat for you only, or shows it again.";
    case RowAction::kHostVoice: return "Mutes this player's voice for everyone, or unmutes it.";
    case RowAction::kHostChat: return "Mutes this player's chat for everyone, or unmutes it.";
    case RowAction::kTypeRoom: return "Type the room name your friend gave you, or their address (192.168.1.5:27510).";
    case RowAction::kTypePassword: return "Type the game's join password, if it has one.";
    case RowAction::kJoinRoom: return "Joins that room with the password typed.";
    case RowAction::kJoinLan: return "This game: type its join password if it has one, then join.";
    case RowAction::kJoinLanGame: return "Joins this game with the password typed.";
    case RowAction::kMoreLan: return "The next page of games.";
    case RowAction::kAutoRejoin: return "When on, co-op joins the game again by itself if the connection drops.";
    case RowAction::kShowPassword: return "Shows your game's join password, or hides it again.";
    case RowAction::kChangePassword:
        static_assert(coop::server::kMinHostPasswordChars == 6);   // (the text's number)
        return "Type a new join password, at least 6 characters. Players who join from now on need it.";
    case RowAction::kChangePort: return "Type the port your game uses when you host. Hosting starts again on it.";
    case RowAction::kTypeRelay: return "Type the relay's address to see its public rooms. It is saved.";
    case RowAction::kTypeSearch: return "Type words to find rooms with them in their names.";
    case RowAction::kBrowseLan: return "Lists the games on your network.";
    case RowAction::kBrowseOnline: return "Lists the public rooms online.";
    case RowAction::kBrowsePage: return "The next page of games.";
    case RowAction::kChatPage: return "Older chat lines (ZL and ZR turn the pages).";
    case RowAction::kBrowseRefresh: return "Looks for games again.";
    case RowAction::kListRoom: return "When on, your game's room is listed online while you host, so anyone can find it.";
    case RowAction::kBrowseList: return "Switches between the public rooms online and the games on your network.";
    case RowAction::kBrowseFilter: return "Which games the list shows: all, open ones, or this version only.";
    case RowAction::kBrowseSort: return "The list's order: most players, fewest players, or by name.";
    case RowAction::kTypeRoomName: return "Type the room name your game has when you host. It is saved.";
    case RowAction::kMenuTab: return "This page's rows are on the list. Right or A to pick one.";
    case RowAction::kNone: break;
    }
    return "";
}

const char* MenuTabHelp(int tab) {
    switch (tab) {
    case 0: return CoopPauseMenu::kCustomizeHelp;
    case 1: return CoopPauseMenu::kSettingsHelp;
    case 2: return CoopPauseMenu::kCommandsHelp;
    case 3: return CoopPauseMenu::kLocalHelp;
    default: return RowHelp(RowAction::kMenuTab);
    }
}

std::string MinusHelp(const HelpAt& at) {
    if (at.tab == MinusPage::kMods) return at.list ? at.menu : std::string();   // (its list only: it has no rows)
    if (at.typing) return kTypingHelp;
    // (G3a/G3b: the Multiplayer tab's tree and the Lobby tab's pages give their own help, for a row or a page's row;
    // the Lobby's fell through to the old Find/Host/Join rows' help before, Players showing "Games on your network")
    return at.menu;
}

std::string HelpWithNote(const std::string& note, const std::string& help) {
    if (note.empty() || help.compare(0, note.size(), note) == 0) return help;
    return help.empty() ? note : note + "\n" + help;
}

namespace {
// The letter at `i` of `t`: its bytes, how wide it shows (CoopNativeUi::Width: the game's font) and whether a line may
// break before or after it (a Chinese letter or a full-width mark).
struct HelpLetter {
    std::size_t bytes, width;
    bool wide;
};
HelpLetter Letter(const std::string& t, std::size_t i) {
    std::size_t n = 1;
    CoopTextFit::Decode(t, i, &n);
    const std::string_view letter = std::string_view(t).substr(i, n);
    return {n, CoopNativeUi::Width(letter), CoopNativeUi::Columns(letter) == 2};
}
}  // namespace

std::string HelpText(const std::string& utf8, std::size_t width_max, std::size_t lines) {
    // Letters in order onto lines; a line that would grow past `width_max` ends at its last space (the word goes on to
    // the next) or, with no space in it (Chinese), before the letter.
    std::vector<std::string> out{std::string()};
    std::size_t width = 0;
    bool cut = false;
    for (std::size_t i = 0; i < utf8.size() && !cut;) {
        const auto [n, w, wide] = Letter(utf8, i);
        const std::string letter = utf8.substr(i, n);
        i += n;
        std::string& line = out.back();
        const bool newline = letter == "\n";
        if (newline || width + w > width_max) {
            std::string rest;
            if (!newline && letter != " ") {
                if (const std::size_t sp = line.rfind(' '); sp != std::string::npos && !wide) {
                    rest = line.substr(sp + 1);
                    line.resize(sp);
                }
                rest += letter;
            }
            if (out.size() == lines) {
                cut = true;
                break;
            }
            out.push_back(rest);
            width = CoopNativeUi::Width(out.back());
            continue;
        }
        if (letter == " " && line.empty()) continue;   // (no line starts with a space)
        line += letter;
        width += w;
    }
    while (!out.empty() && out.back().empty()) out.pop_back();
    if (cut && !out.empty()) {   // (longer than its lines: the last ends with "...")
        std::string& last = out.back();
        while (!last.empty() && CoopNativeUi::Width(last) + CoopNativeUi::Width("...") > width_max) {
            std::size_t k = last.size() - 1;
            while (k > 0 && (static_cast<unsigned char>(last[k]) & 0xc0) == 0x80) --k;   // (a whole letter off)
            last.resize(k);
        }
        while (!last.empty() && last.back() == ' ') last.pop_back();
        last += "...";
    }
    std::string text;
    for (std::size_t k = 0; k < out.size(); ++k) text += (k ? "\n" : "") + out[k];
    return text;
}

std::vector<std::string> LinePages(const std::string& utf8, std::size_t letters, std::size_t bytes) {
    std::vector<std::string> out;
    const auto blank = [&](std::size_t i) { return utf8[i] == ' ' || utf8[i] == '\n'; };
    std::size_t at = 0;
    while (at < utf8.size()) {
        if (blank(at)) {
            ++at;
            continue;
        }
        std::size_t end = at + CoopTextFit::PrefixEnd(std::string_view(utf8).substr(at), bytes, 2 * letters);
        if (end < utf8.size() && !blank(end)) {   // (a word left whole when a space is in the page's second half)
            const std::size_t space = utf8.find_last_of(" \n", end);
            if (space != std::string::npos && space > at && (space - at) * 2 >= end - at) end = space;
        }
        if (end == at) {   // (no letter fits: one, so the loop moves on)
            std::size_t n = 1;
            CoopTextFit::Decode(utf8, at, &n);
            end = at + n;
        }
        std::string page = utf8.substr(at, end - at);
        std::replace(page.begin(), page.end(), '\n', ' ');
        while (!page.empty() && page.back() == ' ') page.pop_back();
        out.push_back(std::move(page));
        at = end;
    }
    return out;
}

std::string HelpPager::Shown(const std::string& utf8, std::uint64_t now_ms, std::size_t line_letters,
                             std::size_t line_bytes) {
    if (utf8 != text_ || line_letters != letters_ || line_bytes != bytes_) {
        text_ = utf8, letters_ = line_letters, bytes_ = line_bytes;
        pages_ = utf8.empty()        ? std::vector<std::string>{}
                 : line_letters == 0 ? CoopModsTab::HelpPages(utf8)
                                     : LinePages(utf8, line_letters, line_bytes);
        since_ms_ = now_ms;
    }
    if (pages_.empty()) return {};
    const std::uint64_t turns = now_ms >= since_ms_ ? (now_ms - since_ms_) / kHelpPageMs : 0;
    const std::string& page = pages_[static_cast<std::size_t>(turns % pages_.size())];
    return line_letters == 0 ? HelpText(page) : page;
}

const char* ActionWords(RowAction a) {
    switch (a) {
    case RowAction::kOpenMain: return "co-op's menu, its main page";
    case RowAction::kCopyCode: return "the room name, join code or invite code to the clipboard";
    case RowAction::kAllow: return "the oldest player who asks to join let in (/allow)";
    case RowAction::kHost: return "host now, with the kit's settings";
    case RowAction::kPasteAnswer: return "a friend's answer code from the clipboard (Paste answer), then co-op's main page";
    case RowAction::kCopyAnswer: return "this game's answer code to the clipboard (Copy answer)";
    case RowAction::kBack: return "back";
    case RowAction::kDeny: return "the oldest player who asks to join refused (/deny)";
    case RowAction::kJoinPaste: return "join with the code on the clipboard";
    case RowAction::kRejoin: return "join the last game again";
    case RowAction::kCopyLan: return "the same-network join line to the clipboard";
    case RowAction::kCopyVpn: return "the VPN join line to the clipboard";
    case RowAction::kMorePlayers: return "the Players view's next page";
    case RowAction::kHostControls: return "the host's controls for that player";
    case RowAction::kTeleport: return "teleport to that player (/teleport)";
    case RowAction::kOwnVoice: return "their voice muted or heard again (only here)";
    case RowAction::kOwnChat: return "their chat muted or shown again (only here)";
    case RowAction::kHostVoice: return "their voice muted or unmuted for everyone";
    case RowAction::kHostChat: return "their chat muted or unmuted for everyone";
    case RowAction::kTypeRoom: return "the room name typed on its row";
    case RowAction::kJoinLan: return "that game's view: its password, then Join this game";
    case RowAction::kJoinLanGame: return "join that game on this network, with the password typed";
    case RowAction::kMoreLan: return "the next page of games on this network";
    case RowAction::kAutoRejoin: return "auto-rejoin on or off";
    case RowAction::kShowPassword: return "the join password shown or hidden";
    case RowAction::kChangePassword: return "a new join password typed with the typing keys";
    case RowAction::kChangePort: return "the port when hosting typed with the typing keys";
    case RowAction::kTypeRelay: return "the relay's address typed with the typing keys";
    case RowAction::kTypeSearch: return "the browser's search typed with the typing keys";
    case RowAction::kBrowseList: return "the browser's other list";
    case RowAction::kBrowseFilter: return "the browser's next filter";
    case RowAction::kBrowseSort: return "the browser's next order";
    case RowAction::kTypeRoomName: return "this game's room name typed with the typing keys (saved)";
    case RowAction::kBrowseLan: return "the browser lists the games on this network";
    case RowAction::kBrowseOnline: return "the browser lists the relay's public rooms";
    case RowAction::kBrowsePage: return "the browser's next page of games";
    case RowAction::kChatPage: return "the chat list's page of older lines";
    case RowAction::kBrowseRefresh: return "the browser's list asked again";
    case RowAction::kListRoom: return "this game's room listed online when it hosts, on or off (saved)";
    case RowAction::kTypePassword: return "the join password typed on its row";
    case RowAction::kJoinRoom: return "join that room through the kit's relay";
    case RowAction::kMenuTab: return "that page's rows on the list, the list has the pad";
    case RowAction::kNone: break;
    }
    return "nothing";
}

// --- ScreenGuard ---

namespace {
thread_local bool t_in_screen = false;
}  // namespace

ScreenGuard::ScreenGuard() : nested_(t_in_screen) {
    t_in_screen = true;
}

ScreenGuard::~ScreenGuard() {
    if (!nested_) t_in_screen = false;
}

// --- Probe ---

std::vector<std::string> Census::Seen(std::uint64_t vtable_offset, int state, const Menu& menu, std::uint64_t now_ms) {
    std::vector<std::string> out;
    char line[160];
    const auto menu_words = [&](const Menu& m) {
        std::snprintf(line, sizeof line, "census: menu plus=%d minus=%d minus_on=%d", m.plus, m.minus, m.minus_on);
        return std::string(line);
    };
    if (!menu_ || !(*menu_ == menu)) {
        menu_ = menu;
        out.push_back(menu_words(menu));
    }
    for (auto it = screens_.begin(); it != screens_.end();) {
        if (it->vtable != vtable_offset && now_ms > it->last_ms + kCensusGoneMs) {
            std::snprintf(line, sizeof line, "census: screen 0x%llx gone", static_cast<unsigned long long>(it->vtable));
            out.emplace_back(line);
            it = screens_.erase(it);
        } else {
            ++it;
        }
    }
    auto it = std::find_if(screens_.begin(), screens_.end(), [&](const Screen& s) { return s.vtable == vtable_offset; });
    if (it == screens_.end()) {
        screens_.push_back({vtable_offset, state, now_ms});
        std::snprintf(line, sizeof line, "census: screen 0x%llx seen, state %d", static_cast<unsigned long long>(vtable_offset),
                      state);
        out.emplace_back(line);
        return out;
    }
    if (it->state != state) {
        std::snprintf(line, sizeof line, "census: screen 0x%llx state %d -> %d", static_cast<unsigned long long>(vtable_offset),
                      it->state, state);
        out.emplace_back(line);
        it->state = state;
    }
    it->last_ms = now_ms;
    return out;
}

std::vector<std::string> Probe::Seen(const Facts& f, std::uint64_t now_ms) {
    std::vector<std::string> out;
    if ((f.kind != Kind::kPages && f.kind != Kind::kStrip) || f.screen == 0) {
        return out;
    }
    Last& last = f.kind == Kind::kPages ? pages_ : strip_;
    const char* what = f.kind == Kind::kPages ? "the pause menu's pages (PlusMenu_00)" : "the tab strip (MenuOverlay_00)";
    if (last.screen != f.screen) {
        last = Last{};
        last.screen = f.screen;
        last.first_ms = now_ms;
        out.push_back("coop: pause tab: " + std::string(what) + ", screen " + Hex(f.screen) +
                      ": its updates reach the module (patch 0030); " + Shows(f));
        last.facts = f;
    } else if (Shows(f) != Shows(last.facts)) {
        out.push_back("coop: pause tab: " + std::string(what) + ": " + Shows(f) + " (was " + Shows(last.facts) + ")");
        last.facts = f;
    }
    ++last.updates;
    if (!last.counted && now_ms - last.first_ms >= 1000) {
        last.counted = true;
        out.push_back("coop: pause tab: " + std::string(what) + ": " + std::to_string(last.updates) +
                      " updates in its first " + std::to_string(now_ms - last.first_ms) + " ms");
    }
    return out;
}

namespace {
// At most `n` bytes, cut before a UTF-8 sequence's start, with "..." when cut (the list's columns are wider than a row).
std::string FitTo(std::string t, std::size_t n) { return CoopTextFit::Fit(t, n); }

}  // namespace

std::string ListValue(int players, int max, int protocol, int my_protocol) {
    if (protocol != my_protocol) return CoopVersionNames::Value(protocol, my_protocol);
    if (max > 0 && players >= max) return "Full";
    return max > 0 ? std::to_string(players) + "/" + std::to_string(max) : std::to_string(players);
}

std::string ListWhy(int players, int max, int protocol, int my_protocol) {
    if (protocol != my_protocol) return CoopVersionNames::Why(protocol, my_protocol);
    if (max > 0 && players >= max) return CoopVersionNames::kFullWhy;
    return {};
}

std::string ListName(const std::string& shown, const std::string& room) {
    // (room names are the same name in any case on the relay: room_key)
    const auto lower = [](char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; };
    const bool same = shown.size() == room.size() &&
                      std::equal(shown.begin(), shown.end(), room.begin(),
                                 [&](char a, char b) { return lower(a) == lower(b); });
    if (shown.empty()) return room;
    return same ? shown : shown + " (" + room + ")";
}

// Lines built here are already in the player's language where they hold the tab's words, and hold a player's, a room's
// or a mod's own text as it is: the module draws them as they are (no second look-up in the table, which would turn a
// name that is also a word of it, "Link", into 林克).
static void MarkShown(std::vector<ListLine>* lines) {
    for (ListLine& l : *lines) l.own_name = l.own_value = true;
}

ListLine BottomHeading(const ListLine& head, bool field) {
    if (head.name.empty()) return ListLine{};
    if (head.act == RowAction::kBrowseRefresh) return head;   // (its name and its Refresh box: a row, picked)
    if (field) {   // (the field's name and what is typed: its box shown while nothing is typed yet)
        ListLine out = head;
        out.act = RowAction::kNone;
        if (out.value.empty()) out.value = " ";
        return out;
    }
    const auto cut_tail = [&](std::string words) {   // (the name without its page line)
        if (!head.name_tail.empty() && words.size() >= head.name_tail.size() &&
            words.compare(words.size() - head.name_tail.size(), head.name_tail.size(), head.name_tail) == 0) {
            words.erase(words.size() - head.name_tail.size());
        }
        return words;
    };
    if (!head.state) {
        // (a list's pages: its name and its page as a row, "Chat" | "Page 3/3" between the ZL / ZR keys, co-op's
        // menu's "Motion" | "< 2 of 5 >", the Mods tab's "Mods" | "< 1 of 2 >"; a plain heading is the banner: not
        // shown, row 370)
        std::string page = head.name_tail;
        page.erase(0, page.find_first_not_of(' '));
        if ((!head.paged && !head.counted) || page.empty()) return ListLine{};
        ListLine out = head;
        out.act = RowAction::kNone;
        out.name = cut_tail(head.name), out.name_tail.clear();
        out.value = page;
        return out;
    }
    ListLine out = head;
    out.act = RowAction::kNone;
    if (!out.value.empty()) return out;   // ("Hosting" | "Online": already a name and its value)
    // (the state's word as the value of a "Co-op" row; the details' page kept after the name)
    const std::string word = !head.state_word.empty() ? head.state_word : cut_tail(head.name);
    out.name = head.name_tail.empty() ? CoopI18n::Tr("Co-op") : CoopI18n::Tr("Co-op") + head.name_tail;
    out.value = FitTo(word, kStateValueChars);
    return out;
}

int NoteLine(const std::vector<ListLine>& lines) {
    int note = -1;
    for (std::size_t k = 1; k < lines.size(); ++k) {
        if (lines[k].name.empty()) continue;
        if (!lines[k].note || lines[k].act != RowAction::kNone || note >= 0) return -1;
        note = static_cast<int>(k);
    }
    return note;
}

DetailPaging DetailPages(const SessionView& v) {
    DetailPaging p;
    p.pages = v.tally_ok ? 2 : 1;
    p.page = CoopListPages::Wrap(v.detail_page, p.pages);
    return p;
}

std::vector<ListLine> DetailLines(const SessionView& v) {
    std::vector<ListLine> lines(kListRows);
    // (menu-parity-0119, a lane shot: co-op that came with the game's start left the Lobby's Host and Join views with
    // one row and an empty right half: they say there why nothing starts or stops here)
    // (row 339b, plan 2b: the Host and Join views always show the status card, as the five rows' view does: what
    // co-op does now, its room and players when hosting, why the last Host or Join failed; their right half was
    // empty unless co-op came with the game's start)
    std::size_t at = 1;
    // Row 223: the details list's pages (ZL / ZR), on the Main and Session views only: page 1 is the session's lines
    // below, page 2 the key items the game holds, "Songs  8 of 13" (a list of ours, English keys through Tr; only
    // with a game loaded, else the list has the one page).
    const DetailPaging paging = DetailPages(v);
    const int detail_pages = paging.pages > 0 ? paging.pages : 1;
    const int detail_page = paging.page;
    // (co-op's state: the details' heading on both pages, row 370)
    // (the release a short value: "Squadala! v0.11.6" is "v0.11.6")
    std::string release = v.version;
    if (const std::string brand = "Squadala! "; release.rfind(brand, 0) == 0) release.erase(0, brand.size());
    std::string header, why = v.why;
    // (the save's line after the note: taken off here, so the note is still known by its words, and put back below)
    std::string says = v.says;
    const bool coop_save = says.ends_with(kStillInCoopSave);
    if (coop_save) {
        says.resize(says.size() - std::string_view(kStillInCoopSave).size());
        while (!says.empty() && says.back() == ' ') says.pop_back();
    }
    if (!v.says.empty()) {
        header = says == kHostEndedSays ? kHostEndedHeader
                 : says == kGaveUpSays || says.starts_with(coop::net::kLinkLoopSays) ? kLinkLostHeader
                                                                                     : "Could not start";
        why = says;
    } else if (v.s.failed && !v.s.in_one) {
        header = "Co-op failed";
    } else if (!v.turned_away.empty()) {
        header = v.link_loop ? kLinkLostHeader : "Turned away";
        why = v.turned_away + "." + (!v.banned && !v.turned_next.empty()
                                         ? " " + CoopI18n::Tr(v.turned_next)
                                         : CoopI18n::Tr(v.banned ? " Leave." : " Leave, then join again."));
    } else if (v.s.hosting) {
        header = "Hosting";
    } else if (v.s.wait_host) {
        header = "Waiting for the host";
    } else if (v.connecting) {
        header = "Connecting...";
    } else if (v.s.in_one) {
        header = "In a session";
    } else {
        header = v.s.by_launcher ? "Started with the game" : "Not in a session";
        if (v.s.by_launcher && why.empty()) why = CoopI18n::Tr("Restart the game to change it");
    }
    // (the header's value: hosting, who can reach this game. The header had none: the game's cursor frame, which
    // Longshot's mouse puts on the line under it, framed an empty box there, a tester's screenshot 2026-11-19)
    std::string reach;
    if (v.s.hosting && v.says.empty()) {
        if (v.port_open || !v.room.empty() || v.s.invite) {
            reach = "Online";
        } else if (v.problem == HOS_COOP_PROBLEM_NO_INVITE_CODE) {
            reach = "This network";
        } else {
            reach = "Starting...";
        }
    }
    if (detail_page == 1) {
        using coop::host::TallyGroup;
        // (row 370: co-op's state on this page too, its page after it: the - page shows it as a row at the list's
        // foot, BottomHeading; the key items' lines say what the page is)
        lines[0] = ListLine{CoopListPages::Heading(CoopI18n::Tr(header), CoopListPages::Line(1, 2), kListNameChars),
                            FitTo(CoopI18n::Tr(reach), kListValueChars), RowAction::kNone};
        lines[0].paged = true, lines[0].state = true, lines[0].state_word = CoopI18n::Tr(header);
        lines[0].name_tail = CoopListPages::Tail(CoopListPages::Line(1, 2));   // (kept whole by the width fit)
        for (const TallyGroup g : {TallyGroup::songs, TallyGroup::medallions, TallyGroup::stones, TallyGroup::dungeon_items}) {
            const auto& n = v.tally.at(g);
            if (at < lines.size())
                lines[at++] = ListLine{FitTo(CoopI18n::Tr(std::string(coop::host::tally_group_label(g))), kListNameChars),
                                       FitTo(std::to_string(n.owned) + CoopI18n::Tr(" of ") + std::to_string(n.total),
                                             kListValueChars)};
        }
        MarkShown(&lines);
        return lines;
    }
    // (each line in the player's language before the cut: the names and the short values are
    // the table's words, a room's own name comes back as it is)
    // (`own`: the value is a room's, a host's or a password: shown as it is, never looked up)
    const auto add = [&](const std::string& name, const std::string& value, bool own = false) {
        if (at < lines.size())
            lines[at++] = ListLine{FitTo(CoopI18n::Tr(name), kListNameChars),
                                   FitTo(own ? value : CoopI18n::Tr(value), kListValueChars)};
    };
    lines[0] = ListLine{FitTo(CoopI18n::Tr(header), kListNameChars), FitTo(CoopI18n::Tr(reach), kListValueChars)};
    lines[0].state = true;   // (row 365: co-op's state, kept at the list's foot: BottomHeading)
    lines[0].state_word = CoopI18n::Tr(header);   // (row 370: whole, the value of the foot's "Co-op" row)
    // The host's known problems and hints in words of ours, one line each (the Router line above says the port's
    // state): the server's message ("the router did not open the port (UPnP, PCP and NAT-PMP are off on it, or it said
    // no)") cut over three lines read as pieces of a sentence (a tester's screenshot, 2026-11-19). Other messages as
    // they are, with a capital letter.
    if (v.s.hosting && v.says.empty()) {
        if (v.problem == HOS_COOP_PROBLEM_UPNP_REFUSED) {
            // (what to forward by hand; the invite code or a room still gets friends in meanwhile)
            why = v.port > 0 ? "Forward UDP " + std::to_string(v.port) + " to this PC" : "Forward the port to this PC";
        } else if (v.problem == HOS_COOP_PROBLEM_UPNP_PORT_TAKEN) {
            // (UPnP is on: the router already sends the port to another device, or an old address of this PC; the
            // Port row's A picks another one)
            why = v.port > 0 ? "UDP " + std::to_string(v.port) + " forwarded elsewhere" : "Port forwarded elsewhere";
        } else if (v.problem == HOS_COOP_PROBLEM_NO_INVITE_CODE) {
            why = "Only this network can join";
        } else if (v.problem == HOS_COOP_PROBLEM_SYMMETRIC_NAT) {
            why = "Strict router: try a relay";
        } else if (!why.empty() && why[0] >= 'a' && why[0] <= 'z') {
            why[0] = static_cast<char>(why[0] - 'a' + 'A');
        }
    }
    if (v.s.hosting && v.says.empty()) {
        // (each line that can do something does it on an A or a click, as a tester expected of rows that look like
        // the game's Options: the room's name or code copied, the players listed, a new join password, another port)
        if (!v.room.empty()) {
            add("Room", v.room, true);
        } else {
            add("Room", v.s.invite ? "Invite code" : "Coming...");
        }
        if (v.s.code) lines[at - 1].act = RowAction::kCopyCode;
        add("Players in", std::to_string(std::max(v.players, 1)));
        if (!v.s.has_password) {
            add("Join password", "None");
        } else if (!v.s.password_shown || v.host_password.empty()) {
            add("Join password", "Hidden");
            lines[at - 1].act = RowAction::kChangePassword;
        } else {
            // (in fives, ten letters a line: a made one is 20, two lines; a longer one cut on its third)
            for (std::size_t r = 0; r < 3 && r * 10 < v.host_password.size(); ++r) {
                std::string line;
                for (std::size_t i = r * 10; i < v.host_password.size() && i < r * 10 + 10; ++i) {
                    if (i > r * 10 && (i - r * 10) % 5 == 0) line += ' ';
                    line += v.host_password[i];
                }
                if (r == 2 && v.host_password.size() > 30) line = FitTo(line + "...", kListValueChars);
                add(r == 0 ? "Join password" : " ", line, true);
                lines[at - 1].act = RowAction::kChangePassword;
            }
        }
        if (!v.asking.empty()) add("Asking to join", std::to_string(v.asking.size()));   // (nobody: the Let in row says so)
        // (the port itself: a shut one is forwarded by hand; an A types another, and hosting starts again on it)
        const std::string port = v.port > 0 ? std::to_string(v.port) + " " : std::string();
        const std::size_t before = at;
        if (v.port_open) {
            add("Port", port + CoopI18n::Tr("open"));
        } else if (v.problem == HOS_COOP_PROBLEM_UPNP_REFUSED || v.problem == HOS_COOP_PROBLEM_UPNP_PORT_TAKEN ||
                   v.problem == HOS_COOP_PROBLEM_NO_INVITE_CODE) {
            add("Port", port + CoopI18n::Tr("shut"));
        } else if (v.port > 0) {
            add("Port", std::to_string(v.port));
        }
        if (at > before) lines[at - 1].act = RowAction::kChangePort;
    } else if (v.s.in_one && !v.connecting && v.says.empty() && v.turned_away.empty()) {
        if (!v.host_name.empty()) add("Host", v.host_name, true);
        if (v.players > 0) add("Players", std::to_string(v.players));
    } else if (!v.s.in_one && !v.s.by_launcher && !v.s.failed && v.says.empty() && v.turned_away.empty()) {
        // (the room this game hosts under, and whether the relay lists it: set here as on the title's Co-op Settings,
        // a tester asked why it could not be set in the game; row 339b: the Join view's card has the join settings
        // instead, the Host view's the host's)
        {   // (the host's settings: the room's name and whether it is listed)
            if (v.room_name.empty()) {
                add("Room name", "None");
            } else {
                add("Room name", v.room_name, true);
            }
            lines[at - 1].act = RowAction::kTypeRoomName;
            add("List my room", v.s.list_room ? "On" : "Off");
            lines[at - 1].act = RowAction::kListRoom;
        }
        {
            add("Auto-rejoin", v.s.rejoining ? "Trying..." : !v.s.auto_rejoin ? "Off" : "On");
            // (it looks like a setting of the game's Options, so an A on it turns it on or off, as the row of the same
            // name: a tester pressed it there and nothing happened)
            lines[at - 1].act = RowAction::kAutoRejoin;
        }
    }
    // (co-op's problem or hint as lines of text on the lines left, the release on the last when it is free: the hint
    // takes it when it needs it)
    // (the why lines above ("Forward UDP 27510 to this PC", the server's words) were composed in English here and
    // never went through add(), so they must be in the player's language before the wrap cuts them)
    why = CoopI18n::Tr(why);
    if (coop_save) why += (why.empty() ? "" : " ") + CoopI18n::Tr(kStillInCoopSave);
    const std::size_t left = lines.size() - at;
    if (!why.empty() && left > 0) {
        const bool all = release.empty() || Wrap(why, left, kListLineChars).size() >= left;
        for (const std::string& l : Wrap(why, all ? left : left - 1, kListLineChars)) lines[at++] = ListLine{l, ""};
    }
    if (!release.empty()) add("Release", release);
    // (page 1 of two: the heading says so, with the game's ZL / ZR icons beside it)
    if (detail_pages > 1) {
        lines[0].name = CoopListPages::Heading(CoopI18n::Tr(header), CoopListPages::Line(0, 2), kListNameChars);
        lines[0].paged = true;
        lines[0].name_tail = CoopListPages::Tail(CoopListPages::Line(0, 2));   // (kept whole by the width fit)
    }
    MarkShown(&lines);
    return lines;
}

CoopPauseMenu::Page MenuTabPage(int tab) {
    switch (tab) {
    case kTabTree: return CoopPauseMenu::Page::kMain;   // (G3a: the Multiplayer tab's tree)
    case 0: return CoopPauseMenu::Page::kCustomize;
    case 1: return CoopPauseMenu::Page::kSettings;
    case 2: return CoopPauseMenu::Page::kCommands;
    default: return CoopPauseMenu::Page::kLocal;
    }
}

std::string MenuValue(const CoopPauseMenu::Row& r, bool typing) {
    using CoopPauseMenu::RowKind;
    // (what is typed is the player's: never looked up, "On" typed stays "On_")
    if (typing) return !r.value.empty() && r.value.back() == '_' ? r.value : r.value + "_";   // (some end in it already)
    // (the tab's own words in the player's language, a player's or a mod's own text as it is)
    const auto said = [&](const std::string& s) { return r.own_value ? s : CoopI18n::Tr(s); };
    switch (r.kind) {
    // (the value in the player's language before the arrows go around it: "< 按玩家编号 >")
    case RowKind::kToggle: return !r.value.empty() ? said(r.value) : CoopI18n::Tr(r.on ? "On" : "Off");
    case RowKind::kChoice: {
        const std::string bare = said(r.value);
        std::string v = std::string(r.left ? "< " : "") + bare + (r.right ? " >" : "");
        // (with its arrows it would be cut: "< 按玩家编..."; the value alone when that fits)
        return v.size() > kMenuValueChars && bare.size() <= kMenuValueChars ? bare : v;
    }
    case RowKind::kHeading:
    case RowKind::kNote: return "";
    case RowKind::kAction: break;
    }
    return said(r.value);
}

std::string MenuHeadingOf(const CoopPauseMenu::View& menu, int row) {
    for (int i = std::min(row, static_cast<int>(menu.rows.size()) - 1); i >= 0; --i) {
        if (menu.rows[static_cast<std::size_t>(i)].kind == CoopPauseMenu::RowKind::kHeading) {
            return menu.rows[static_cast<std::size_t>(i)].name;
        }
    }
    return "";
}

bool ArrowsFit(const CoopPauseMenu::Row& r, bool typing) {
    if (typing || r.kind != CoopPauseMenu::RowKind::kChoice || !r.left || !r.right) return false;
    const std::string bare = r.own_value ? r.value : CoopI18n::Tr(r.value);
    return !bare.empty() && bare.size() <= kArrowValueChars;
}

void TypedArrows(ListLine* line) {
    if (!line->arrows) return;
    line->arrows = false;
    if (std::string typed = "< " + line->value + " >"; typed.size() <= kMenuValueChars) line->value = std::move(typed);
}

MenuList MenuLines(const CoopPauseMenu::View& menu, int tab, int top, bool list, int per_page) {
    using CoopPauseMenu::RowKind;
    const int cells = std::clamp(per_page, 1, kMenuMost);
    MenuList out;
    out.lines.assign(kMenuMost + 1, ListLine{});
    out.rows.fill(-1);
    out.selectable.fill(false);
    const int n = static_cast<int>(menu.rows.size());
    const int most = std::max(0, n - cells);
    top = std::clamp(top, 0, most);
    const int sel = menu.selected;
    if (list && sel >= 0 && sel < n) {   // (the selected row in view: the list scrolls with it)
        if (sel < top) top = sel;
        if (sel >= top + cells) top = sel - cells + 1;
        // (a heading just above it shown too, when there is room: its part's name)
        if (top > 0 && top == sel && menu.rows[static_cast<std::size_t>(top - 1)].kind == RowKind::kHeading) --top;
    }
    out.top = top;
    std::string head = tab >= 0 && tab < kMenuTabs ? kMenuTabNames[static_cast<std::size_t>(tab)] : "";
    // (A293: the Multiplayer tab's tree and the Lobby tab hand no page name: the count's row is then "Page" | "< 1 of 2 >".
    // With no name the foot was not shown at all, so nothing said the page has more rows)
    if (head.empty() && n > cells) head = "Page";
    const std::string word = head;
    bool count = false;   // (row 370: the count, the value of the foot's row, BottomHeading)
    if (n > cells) {
        const int pages = (n + cells - 1) / cells;
        // (A304: the page of the row the pad is on; it was the top row's, one behind while the list scrolled down)
        const int page = list && sel >= 0 && sel < n ? sel / cells + 1
                         : top + cells >= n          ? pages
                                                     : std::min(pages, (top + cells / 2) / cells + 1);
        head += "  < " + std::to_string(page) + " of " + std::to_string(pages) + " >";
        count = true;
    }
    // (the header in the player's language after it is built: the module's split shape reads
    // "name  < 1 of 3 >" whole, the name is the table's word, before the cut)
    out.lines[0] = ListLine{FitTo(CoopI18n::Tr(head), kListLineChars), ""};
    out.lines[0].counted = n > cells;   // (row 365: its count stays, at the list's foot: BottomHeading)
    // (row 370: the count as the line translated it, "  < 2 of 5 >" / zh "  < 2/5 >": what follows the page's own word,
    // as the Longshot Settings heading's tail; the foot's row shows it as its value, BottomHeading)
    if (count) out.lines[0].name_tail = WordTail(out.lines[0].name, CoopI18n::Tr(word));
    for (int c = 0; c < cells; ++c) {
        const int i = top + c;
        if (i >= n) break;
        // (the row's words in the player's language before the cut: a note's line is
        // long, and a cut line is not the table's line any more)
        // (a player's, a room's or a mod's own text, flagged on the row, is not looked up: the row's name beside
        // a text field is the tab's word, the field's value is not)
        const CoopPauseMenu::Row& tr = menu.rows[static_cast<std::size_t>(i)];
        const std::size_t k = static_cast<std::size_t>(c) + 1;
        const bool typing = menu.typing && i == sel;
        std::string name = tr.own_name ? tr.name : CoopI18n::Tr(tr.name);
        if (tr.kind == RowKind::kNote && name.empty()) {   // (a note's words, whichever holds them)
            name = tr.own_value ? tr.value : CoopI18n::Tr(tr.value);
        }
        std::string value = tr.kind == RowKind::kNote ? std::string() : MenuValue(tr, typing);
        // (row 339b, plan 2e: a choice that goes both ways shows its value between the Options row's own arrows
        // (N_Content_00's Pa_ArrowL_00 / Pa_ArrowR_00, where a click already turns it), not typed "< >"; a value too
        // wide for the space between them, or a choice at an end, keeps the typed form: never less than before)
        const bool arrows = ArrowsFit(tr, typing);
        if (arrows) value = tr.own_value ? tr.value : CoopI18n::Tr(tr.value);
        out.lines[k] = ListLine{FitTo(name.empty() ? std::string(" ") : name, value.empty() ? kListLineChars : kListNameChars),
                                FitTo(value, kMenuValueChars)};   // (row 357: a menu value's own budget)
        out.lines[k].arrows = arrows;
        out.rows[k] = i;
        out.selectable[k] = tr.kind != RowKind::kHeading && tr.kind != RowKind::kNote;
        out.lines[k].plain = tr.kind == RowKind::kNote;   // (a note draws as one: no strip, no arrow)
        out.lines[k].unusable = tr.fixed && out.selectable[k];
        if (list && i == sel) out.picked = c;
    }
    MarkShown(&out.lines);   // (all in the player's language now: the module draws them as they are)
    return out;
}

TreeButtons TreeRows(const CoopPauseMenu::View& first) {
    using CoopPauseMenu::RowKind;
    TreeButtons out;
    out.rows.assign(kRows, std::string());
    out.menu_row.fill(-1);
    int k = 0;
    for (std::size_t i = 0; i < first.rows.size(); ++i) {
        const CoopPauseMenu::Row& r = first.rows[i];
        if (r.kind == RowKind::kHeading || r.kind == RowKind::kNote) {
            // (a note of the page's: its words, whichever holds them, for the help; the buttons hold no notes)
            // (as the menu says them: the help line looks the whole up in the player's language, MinusHelp's caller)
            const std::string& said = !r.name.empty() ? r.name : r.value;
            if (!said.empty()) out.note += (out.note.empty() ? "" : " ") + said;
            continue;
        }
        if (k >= kRows) continue;   // (the first page has at most 5 rows to pick: design-menu-ux 3.1, G2's test)
        out.rows[static_cast<std::size_t>(k)] = Fit(r.own_name ? r.name : CoopI18n::Tr(r.name));
        out.menu_row[static_cast<std::size_t>(k)] = static_cast<int>(i);
        ++k;
    }
    return out;
}

bool TreeLeftLeaves(const CoopPauseMenu::View& page) {
    using CoopPauseMenu::RowKind;
    if (page.typing) return false;
    if (page.selected < 0 || page.selected >= static_cast<int>(page.rows.size())) return true;
    const RowKind kind = page.rows[static_cast<std::size_t>(page.selected)].kind;
    return kind != RowKind::kChoice && kind != RowKind::kToggle;
}

int OurSystemButton(bool framed, const std::array<bool, kOwnButtonNames>& have) {
    if (!framed) return -1;
    for (int i = kOwnButtonNames - 1; i >= 0; --i) {
        if (have[static_cast<std::size_t>(i)]) return kOwnButtonFirst + i;
    }
    return -1;
}

float SystemRowStep(float top, float step, int rows) {
    return rows < 2 ? step : std::min(step, (top - kLowestRowY) / static_cast<float>(rows - 1));
}

int SystemButtonOf(const std::vector<SystemButtonSeen>& seen, std::optional<std::pair<float, float>> mouse) {
    std::vector<const SystemButtonSeen*> at;
    for (const SystemButtonSeen& b : seen) {
        if (CursorOnState(b.state)) at.push_back(&b);
    }
    if (at.empty()) return -1;
    if (at.size() == 1) return at.front()->ours;
    if (mouse) {
        const auto [x, y] = *mouse;
        for (const SystemButtonSeen* b : at) {
            if (x >= std::min(b->x0, b->x1) && x <= std::max(b->x0, b->x1) && y >= std::min(b->y0, b->y1) &&
                y <= std::max(b->y0, b->y1)) {
                return b->ours;
            }
        }
    }
    const SystemButtonSeen* coming = nullptr;
    for (const SystemButtonSeen* b : at) {
        if (b->state != 1) continue;
        if (coming != nullptr) return -1;   // (two coming: not one to choose)
        coming = b;
    }
    return coming != nullptr ? coming->ours : -1;
}


PageCursor CursorAt(int row, std::uint32_t rows_shown, bool list, int line) {
    PageCursor c;
    c.list = list;
    if (row >= 0 && row < kRows && ((rows_shown >> row) & 1u) != 0) c.open_row = row;
    if (list) {
        if (line >= 0 && line < kCursorLines) c.frame_line = line;
        return c;
    }
    if (row >= 0 && row < kRows && ((rows_shown >> row) & 1u) != 0) c.frame_row = row;
    return c;
}

bool MinusWordsAgain(bool lobby, bool fresh) {
    return lobby && !fresh;
}

float MinusRowAlpha(const PageCursor& c, int r) {
    if (r == c.open_row) return 1.0f;
    return c.list ? 0.7f : 0.8f;
}

float MinusLineAlpha(int i, std::uint32_t pickable, int picked, bool list, std::uint32_t unusable) {
    // (dim; the one the cursor is on still easy to read: a guest reads the host's rules and mods there)
    if (i >= 0 && i < 32 && ((unusable >> i) & 1u) != 0) return list && picked == i ? 0.7f : 0.45f;
    const bool pick = i >= 0 && i < 32 && ((pickable >> i) & 1u) != 0;
    if (i == 0 && !pick) return 0.7f;               // (a header, as a table's)
    if (!pick && picked != i) return 0.8f;          // (a line of text, a heading)
    return !list || picked == i ? 1.0f : 0.8f;
}


GameFrame GameFrameOf(std::string_view focused) {
    GameFrame g;
    const auto number = [&](std::string_view prefix) {
        if (focused.size() != prefix.size() + 2 || focused.substr(0, prefix.size()) != prefix) return -1;
        const char a = focused[prefix.size()], b = focused[prefix.size() + 1];
        if (a < '0' || a > '9' || b < '0' || b > '9') return -1;
        return (a - '0') * 10 + (b - '0');
    };
    if (const int r = number("Pa_Button_"); r >= 0 && r < kRows) g.row = r;
    if (const int l = number("Pa_List_"); l >= 0 && l < kCursorLines) g.line = l;
    return g;
}

bool GivenBackShown(bool all_own, int index, int game_focus) { return all_own || (index >= 0 && index == game_focus); }

}  // namespace CoopPauseTab
