// SPDX-License-Identifier: GPL-3.0-or-later
// Enemy forms' strip, the pure part (coop_enemy_forms_ui.h).
#include "coop_enemy_forms_ui.h"

#include <algorithm>
#include <cmath>

namespace CoopEnemyFormsUi {

std::vector<Entry> StripEntries(const std::vector<Entry>& kinds, const std::set<std::string>& pack_forms,
                                const UnlockedFn& unlocked, const ProgressFn& progress) {
    std::vector<Entry> out{Entry{}};
    std::vector<Entry> on_the_way;  // (design-form-unlock-counts: after the unlocked kinds)
    // fix-owner7-forms-hold (owner 12-09: "forms were on but when I held left stick it didn't do anything"): a kind
    // not killed yet (0 of its number) comes last, so a save with nothing killed still has a menu that says what to
    // beat (the game's name and "0/50": nothing to translate) instead of a hold that does nothing.
    std::vector<Entry> not_started;
    const auto listed = [&](std::string_view enemy) {
        const auto same = [&](const Entry& e) { return e.enemy == enemy; };
        return std::find_if(out.begin(), out.end(), same) != out.end() ||
               std::find_if(on_the_way.begin(), on_the_way.end(), same) != on_the_way.end() ||
               std::find_if(not_started.begin(), not_started.end(), same) != not_started.end();
    };
    for (const Entry& k : kinds) {
        if (k.IsLink() || k.actor.empty() || pack_forms.count(std::string(k.actor)) == 0 || listed(k.enemy)) {
            continue;
        }
        const std::optional<Count> c = progress ? progress(k.enemy) : std::nullopt;
        Entry e(k.enemy, k.actor);
        if (c && c->needed > 0) {
            e.kills = c->kills;
            e.needed = c->needed;
        }
        if (unlocked && unlocked(k.enemy)) {
            out.push_back(e);
        } else if (c && c->needed > 0 && c->kills < c->needed) {
            e.locked = true;
            (c->kills >= 1 ? on_the_way : not_started).push_back(e);
        }
    }
    out.insert(out.end(), on_the_way.begin(), on_the_way.end());
    out.insert(out.end(), not_started.begin(), not_started.end());
    return out;
}

std::size_t Takeable(const std::vector<Entry>& entries) {
    return static_cast<std::size_t>(
        std::count_if(entries.begin(), entries.end(), [](const Entry& e) { return !e.locked; }));
}

std::size_t Follow(const std::vector<Entry>& before, std::size_t cursor, const std::vector<Entry>& after) {
    if (after.empty()) {
        return 0;
    }
    if (cursor < before.size()) {
        for (std::size_t i = 0; i < after.size(); ++i) {
            if (after[i].enemy == before[cursor].enemy) {
                return i;
            }
        }
    }
    return std::min(cursor, after.size() - 1);
}

std::string NameLabel(const Entry& e) {
    return e.IsLink() ? std::string() : std::string(e.enemy) + "_Name";
}

std::string ShownName(const Entry& e) {
    if (e.IsLink()) {
        return "Link";
    }
    constexpr std::string_view kPrefix = "CoopForm_";
    std::string_view a = e.actor.empty() ? e.enemy : e.actor;
    if (a.substr(0, kPrefix.size()) == kPrefix) {
        a.remove_prefix(kPrefix.size());
    } else if (a.substr(0, 6) == "Enemy_") {
        a.remove_prefix(6);
    }
    return std::string(a);
}

std::string BannerLine(const std::vector<Entry>& entries, std::size_t cursor) {
    return BannerLine(entries, cursor, nullptr);
}

std::string BannerLine(const std::vector<Entry>& entries, std::size_t cursor,
                       const std::function<std::string(std::string_view)>& word) {
    return BannerLine(entries, cursor, word, FormNames{}, {});
}

FormNames ParseFormNames(std::string_view text) {
    FormNames out;
    while (!text.empty()) {
        const std::size_t end = text.find('\n');
        std::string_view line = text.substr(0, end);
        text = end == std::string_view::npos ? std::string_view{} : text.substr(end + 1);
        if (!line.empty() && line.back() == '\r') {
            line.remove_suffix(1);
        }
        const std::size_t a = line.find('\t');
        const std::size_t b = a == std::string_view::npos ? a : line.find('\t', a + 1);
        if (b == std::string_view::npos || a == 0 || b == a + 1 || b + 1 >= line.size() ||
            line.find('\t', b + 1) != std::string_view::npos) {
            continue;
        }
        out[std::string(line.substr(0, a))][std::string(line.substr(a + 1, b - a - 1))] =
            std::string(line.substr(b + 1));
    }
    return out;
}

namespace {

std::string Lower(std::string_view s) {
    std::string out(s);
    for (char& c : out) {
        if (c >= 'A' && c <= 'Z') {
            c = static_cast<char>(c - 'A' + 'a');
        }
    }
    return out;
}

std::string_view MalsExact(std::string_view code) {
    struct Row {
        std::string_view code;
        std::string_view mals;
    };
    static constexpr Row kRows[] = {
        {"en", "USen"},    {"en-us", "USen"},   {"en-gb", "EUen"},   {"ja", "JPja"},      {"fr", "EUfr"},
        {"fr-ca", "USfr"}, {"de", "EUde"},      {"it", "EUit"},      {"es", "EUes"},      {"es-419", "USes"},
        {"nl", "EUnl"},    {"ru", "EUru"},      {"pl", "EUpl"},      {"pt", "USpt"},      {"pt-br", "USpt"},
        {"ko", "KRko"},    {"zh", "CNzh"},      {"zh-cn", "CNzh"},   {"zh-hans", "CNzh"}, {"zh-tw", "TWzh"},
        {"zh-hk", "TWzh"}, {"zh-hant", "TWzh"},
    };
    for (const Row& r : kRows) {
        if (r.code == code) {
            return r.mals;
        }
    }
    return {};
}

}  // namespace

std::string_view MalsFor(std::string_view game_code) {
    std::string code = Lower(game_code);
    std::replace(code.begin(), code.end(), '_', '-');
    if (const auto m = MalsExact(code); !m.empty()) {
        return m;
    }
    const std::size_t first = code.find('-');
    if (first == std::string::npos) {
        return {};
    }
    if (const std::size_t second = code.find('-', first + 1); second != std::string::npos) {
        if (const auto m = MalsExact(std::string_view(code).substr(0, second)); !m.empty()) {
            return m;
        }
    }
    return MalsExact(std::string_view(code).substr(0, first));
}

std::string GameName(const FormNames& names, std::string_view actor, std::string_view game_code) {
    const auto it = names.find(actor);
    if (it == names.end()) {
        return {};
    }
    for (const std::string_view code : {MalsFor(game_code), std::string_view("USen"), std::string_view("EUen")}) {
        if (code.empty()) {
            continue;
        }
        if (const auto n = it->second.find(code); n != it->second.end() && !n->second.empty()) {
            return n->second;
        }
    }
    return {};
}

std::string BannerLine(const std::vector<Entry>& entries, std::size_t cursor,
                       const std::function<std::string(std::string_view)>& word, const FormNames& names,
                       std::string_view game_code, const std::function<bool(std::string_view)>& fits) {
    if (cursor >= entries.size()) {
        return {};
    }
    const auto shown = [&](const Entry& e) { return SlotName(e, word, names, game_code); };
    const std::string left = cursor > 0 ? shown(entries[cursor - 1]) + "  " : std::string();
    const std::string mid = "[ " + shown(entries[cursor]) + " ]";
    const std::string right = cursor + 1 < entries.size() ? "  " + shown(entries[cursor + 1]) : std::string();
    const std::string where = "  " + std::to_string(cursor + 1) + "/" + std::to_string(entries.size());
    // Too wide for the banner (a long name in a long language): the left neighbour goes first, then the right one;
    // the slot under the cursor and where it is stay.
    for (const std::string& line : {left + mid + right + where, mid + right + where}) {
        if (!fits || fits(line)) {
            return line;
        }
    }
    return mid + where;
}

std::size_t IndexOf(const std::vector<Entry>& entries, std::string_view enemy) {
    if (enemy.empty()) {
        return 0;
    }
    for (std::size_t i = 0; i < entries.size(); ++i) {
        if (entries[i].enemy == enemy) {
            return i;
        }
    }
    return 0;
}

std::string SlotName(const Entry& e, const std::function<std::string(std::string_view)>& word, const FormNames& names,
                     std::string_view game_code) {
    if (!e.IsLink()) {
        if (std::string game = GameName(names, e.actor, game_code); !game.empty()) {
            // (the game's own text, already in its language: never through `word`)
            return e.ShowsCount() ? game + "  " + std::to_string(e.kills) + "/" + std::to_string(e.needed) : game;
        }
    }
    const std::string en = ShownName(e);
    std::string name = word ? word(en) : en;
    if (!e.IsLink() && e.ShowsCount()) {
        name += "  " + std::to_string(e.kills) + "/" + std::to_string(e.needed);
    }
    return name;
}

std::array<int, kSwapSlots> SwapWindow(std::size_t count, std::size_t cursor) {
    std::array<int, kSwapSlots> out;
    out.fill(kNoEntry);
    if (cursor >= count) {
        return out;
    }
    for (std::size_t s = 0; s < kSwapSlots; ++s) {
        // (slot s shows entry cursor + s - kSwapMiddle, when there is one)
        if (cursor + s >= kSwapMiddle && cursor + s - kSwapMiddle < count) {
            out[s] = static_cast<int>(cursor + s - kSwapMiddle);
        }
    }
    return out;
}

std::string_view LinkPicture(bool child, std::optional<std::string_view> armor) {
    if (child) return "Obj_Armor_Child_Normal";
    if (armor && armor->starts_with("Armor_Adult_Goron")) return "Armor_Adult_Goron";
    if (armor && armor->starts_with("Armor_Adult_Zora")) return "Armor_Adult_Zora";
    return "Armor_Adult_Normal";
}

SwapView MakeSwapView(const std::vector<Entry>& entries, std::size_t cursor,
                      const std::function<std::string(std::string_view)>& word, const FormNames& names,
                      std::string_view game_code, std::string_view link_picture) {
    SwapView v;
    v.cursor = cursor;
    for (const Entry& e : entries) {
        v.names.push_back(SlotName(e, word, names, game_code));
        v.actors.emplace_back(e.actor.empty() ? link_picture : e.actor);
    }
    v.slots = SwapWindow(entries.size(), cursor);
    return v;
}

bool Strip::Move(int step, std::size_t count) {
    const std::size_t was = cursor_;
    if (step < 0 && cursor_ > 0) {
        --cursor_;
    } else if (step > 0 && cursor_ + 1 < count) {
        ++cursor_;
    }
    return cursor_ != was;
}

void Strip::Close() {
    open_ = false;
    held_dir_ = Dir::none;
    stick_out_ = false;
}

Strip::Out Strip::Step(const StripPad& p, std::uint64_t now_ms, bool armed, std::size_t count, bool in_form,
                       std::size_t current, std::size_t open_on, const std::vector<bool>& locked) {
    Out o = Decide(p, now_ms, armed, count, in_form, current, open_on, locked);
    if (o.eat) {
        o.eat_mask |= pad::EatenWhileOpen(p.opener_bit);
    }
    // design-ootrr-buttons 4.3 (B0): the forms button's press (design-form-buttons-0143: its bit) is kept from the game from the first armed read of a hold
    // until it is let go, also when arming ends under the hold (the game's events read a held press as "hide the text
    // box": Sequence/Event.module.ainb HoldLSPush).
    if (stick_ours_) {
        o.eat_mask |= p.opener_bit;
    }
    // What was kept from the game stays kept while it is held (never a new press for the game at the let go).
    const std::uint64_t held = (p.select ? pad::a : 0) | (p.cancel ? pad::b : 0) | (p.left ? pad::left : 0) |
                               (p.up ? pad::up : 0) | (p.right ? pad::right : 0) | (p.down ? pad::down : 0);
    kept_ = (kept_ | (o.eat_mask & pad::kKeptUntilLetGo)) & held;
    o.eat_mask |= kept_;
    // fix-owner8-swap-camera (the owner 12-09: "when quick swapping, prevent the right stick from moving the camera"):
    // the open strip already kept both sticks from the game (o.eat), but the right stick, the thumb that moves the
    // cursor, still turned the camera on both sides of it: in the kOpenMs of the hold before it opens (the player
    // already pushing to pick), and at the let go that takes, the stick still out from the last step. Now the right
    // stick is kept from the camera from the hold's first armed read (stick_ours_, as the press itself) while the hold
    // is the strip's, and after it ends until the stick is back under kStickOff: at once when it is already centred, so
    // the camera is never held by a stick at rest. Not the left stick: it is Link's walk, the hold never had it.
    if (stick_ours_ || o.eat) {
        right_kept_ = true;
    } else if (right_kept_ && std::fabs(p.stick_rx) < kStickOff && std::fabs(p.stick_ry) < kStickOff) {
        right_kept_ = false;
    }
    o.keep_right = right_kept_;
    return o;
}

Strip::Out Strip::Decide(const StripPad& p, std::uint64_t now_ms, bool armed, std::size_t count, bool in_form,
                         std::size_t current, std::size_t open_on, const std::vector<bool>& locked) {
    Out o;
    count = std::max<std::size_t>(count, 1);  // (Link is always there)
    if (!in_form || current >= count) {
        current = 0;
    }
    // Whether slot c is what the player is now (no pick for it).
    const auto is_now = [&](std::size_t c) { return in_form ? c != 0 && c == current : c == 0; };
    // A slot on the way (design-form-unlock-counts): shown, never taken.
    const auto on_the_way = [&](std::size_t c) { return c < locked.size() && locked[c]; };
    if (cursor_ >= count) {
        cursor_ = count - 1;
    }
    if (!p.opener) {
        stick_ours_ = false;
        game_hold_ = false;
    }
    if (!armed) {
        if (open_) {
            Close();
            o.closed = true;
            o.closed_by = "not armed";
        }
        since_ms_.reset();
        spent_ = p.opener;  // a hold that began (or went on) unarmed is never counted
        ours_ = false;
        if (p.opener && !stick_ours_) {
            game_hold_ = true;  // (begun unarmed: the game's as it comes until let go)
        }
        return o;
    }
    if (open_ && in_form != open_in_form_) {
        // design-fix-496 F2 (row 497): the form ended (or one started) under the open strip, not by its own pick: what
        // the player is changed, so a slot that was "no change" (the form's own) would read as a pick. Closed with no
        // pick; the hold is spent (as the unarmed close) and stays the strip's until let go.
        Close();
        o.closed = true;
        o.closed_by = in_form ? "a form started" : "the form ended";
        o.cursor = cursor_;
        if (p.opener) {
            spent_ = true;
        } else {
            since_ms_.reset();
            spent_ = false;
            ours_ = false;
        }
        o.eat = ours_;
        return o;
    }
    // A stick past kStickOn left / right (until back under kStickOff) is a direction, as the D-pad's: the right stick
    // (row 467: the thumb that is free while the left one holds the stick in) or the left one, whichever is further out.
    const float stick_x = std::fabs(p.stick_rx) > std::fabs(p.stick_x) ? p.stick_rx : p.stick_x;
    if (std::fabs(stick_x) >= kStickOn) {
        stick_out_ = true;
    } else if (std::fabs(stick_x) < kStickOff) {
        stick_out_ = false;
    }
    const Dir stick_dir = stick_out_ ? (stick_x < 0 ? Dir::left : Dir::right) : Dir::none;
    const Dir pad_dir = p.left != p.right ? (p.left ? Dir::left : Dir::right) : Dir::none;
    const Dir dir = pad_dir != Dir::none ? pad_dir : stick_dir;
    if (!p.opener) {
        if (open_) {
            // Row 467 (owner 12-04, "like how it works with equipment swap": the game's R item choice shows only while
            // R is held, ls32-src/host/oot_menu.c:436): letting go of the stick takes the slot under the cursor; a let
            // go with no move is the slot it opened on: no change as plain Link, back to Link in a form.
            o.closed = true;
            o.closed_by = "let go";
            if (on_the_way(cursor_)) {
                o.refused = true;  // (not yet its number: no change)
            } else if (!is_now(cursor_)) {
                o.pick = cursor_;
            }
            Close();
        }
        // (a tap does nothing, plain Link and in a form: design-ootrr-buttons 2.5)
        since_ms_.reset();
        spent_ = false;
        ours_ = false;
        return o;
    }
    if (!game_hold_ && !open_ && !ours_ && p.other) {
        // R3 (design-ootrr-buttons 4.3) / R1 (design-form-buttons-0143): both sticks in is OOTRR's Spawn enemies
        // chord; the hold is the game's.
        game_hold_ = true;
        spent_ = true;
        stick_ours_ = false;
    }
    if (!game_hold_) {
        stick_ours_ = true;
    }
    if (!since_ms_) {
        since_ms_ = now_ms;
    }
    if (!open_ && since_ms_ && !spent_ && now_ms - *since_ms_ >= kOpenMs) {
        spent_ = true;
        if (count >= 2) {
            open_ = true;
            open_in_form_ = in_form;
            ours_ = true;
            o.opened = true;
            // (design-form-unlock-counts 4.3: the glue's slot; in a form Link's, so "back to Link" is hold then let go,
            // as Link the last form's)
            cursor_ = std::min(open_on, count - 1);
            // What is already held when it opens does not step: a new press does.
            held_dir_ = dir;
            next_repeat_ms_ = now_ms + kRepeatFirstMs;
            cancel_held_ = p.cancel;
            select_held_ = p.select;
        } else if (in_form) {
            o.pick = 0;  // in a form with nothing else to take: the hold is back to Link
            ours_ = true;
        }
    }
    const bool cancel_press = p.cancel && !cancel_held_;
    cancel_held_ = p.cancel;
    const bool select_press = p.select && !select_held_;
    select_held_ = p.select;
    if (open_ && cancel_press) {
        Close();
        o.closed = true;
        o.closed_by = "B";
    } else if (open_ && select_press && on_the_way(cursor_)) {
        o.refused = true;  // (A on a slot on the way: nothing, the strip stays open)
    } else if (open_ && select_press) {
        // (A: the slot under the cursor now; the rest of the hold stays ours)
        o.closed = true;
        o.closed_by = "A";
        if (!is_now(cursor_)) {
            o.pick = cursor_;
        }
        Close();
    } else if (open_) {
        // The D-pad or the stick (the D-pad first when both): one step per new push, held again after kRepeatFirstMs,
        // then every kRepeatMs (forms-p0-452: the stick repeats as the D-pad).
        int step = 0;
        const Dir d = dir;
        if (d != held_dir_) {
            held_dir_ = d;
            if (d != Dir::none) {
                step = d == Dir::left ? -1 : 1;
                next_repeat_ms_ = now_ms + kRepeatFirstMs;
            }
        } else if (d != Dir::none && now_ms >= next_repeat_ms_) {
            step = d == Dir::left ? -1 : 1;
            next_repeat_ms_ = now_ms + kRepeatMs;
        }
        if (step != 0) {
            o.moved = Move(step, count);
        }
    }
    o.open = open_;
    o.cursor = cursor_;
    o.eat = ours_;
    // (the D-pad is the game's and OOTRR's until the strip is open: design-ootrr-buttons 4.3)
    return o;
}

}  // namespace CoopEnemyFormsUi
