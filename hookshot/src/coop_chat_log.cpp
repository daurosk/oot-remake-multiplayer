// SPDX-License-Identifier: GPL-3.0-or-later
// Co-op's chat log in the bottom left corner (coop_chat_log.h).
#include "coop_chat_log.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace CoopChatLog {

namespace ui = CoopNativeUi;
namespace hud = CoopPartyHud::addr;

namespace {
template <typename T>
bool ReadValue(CoopPartyHud::Game& game, std::uint64_t address, T& out) {
    return game.Read(address, &out, sizeof out);
}

// As the game's pane mover (CoopPartyHud MovePane): x, y at +0x6c, then the layout is told.
bool MovePane(CoopPartyHud::Game& game, std::uint64_t pane, const std::array<float, 2>& at) {
    std::uint32_t flags = 0;
    if (pane == 0 || !ReadValue(game, pane + hud::kPaneFlags, flags)) return false;
    if (!game.Write(pane + hud::kPaneXY, at.data(), sizeof(float) * 2)) return false;
    if ((flags & (1u << 20)) == 0) return true;
    std::uint32_t word[2] = {};
    if (!game.Read(pane, word, sizeof word)) return false;
    const std::uint32_t mark = word[1] & 0x40u;
    if ((mark & ~word[0]) != 0) {
        const std::uint32_t set = word[0] | mark;
        game.Write(pane, &set, sizeof set);
        game.Call(game.At(hud::kPaneMarkA), {pane, mark & ~word[0], 0, 0, 0});
    }
    return game.Call(game.At(hud::kPaneMarkB), {pane, 0, 0, 0, 0}).has_value();
}

// The balloon step's part calls (coop_native_tags.h kLayoutOpen / kLayoutState / kLayoutOpenArg; docs/game-ui.md,
// The balloons): a part is a layout with its own open state; one only shown, never opened, is not seen.
constexpr std::uint64_t kLayoutOpen = 0x80020d00 - 0x80020000;
constexpr std::uint64_t kLayoutState = 0x3a;
constexpr std::uint64_t kLayoutOpenArg = 0x30;

int PartState(CoopPartyHud::Game& game, std::uint64_t part) {
    std::uint8_t s = 0;
    return part != 0 && ReadValue(game, part + kLayoutState, s) ? s : -1;
}

std::string RowPart(std::size_t i) { return "Pa_CoopChatText_" + std::to_string(i); }

// Every copy coop_chat.py adds (its names()), for the boot line.
std::vector<std::string> AllParts() {
    std::vector<std::string> out{"Pa_CoopChatBg_0", "Pa_CoopChatScroll_0"};
    for (std::size_t i = 0; i < kRows; ++i) out.push_back("Pa_CoopChatName_" + std::to_string(i));
    for (std::size_t i = 0; i < kRows; ++i) out.push_back(RowPart(i));
    out.push_back("Pa_CoopChatInput_0");
    return out;
}
}  // namespace

// ---------------------------------------------------------------- the plan
float AlphaAt(std::uint64_t came_ms, std::uint64_t now_ms) {
    const std::uint64_t age = now_ms > came_ms ? now_ms - came_ms : 0;
    if (age < kLifeMs) return 1.0f;
    if (age >= kLifeMs + kFadeMs) return 0.0f;
    return 1.0f - static_cast<float>(age - kLifeMs) / static_cast<float>(kFadeMs);
}

std::vector<std::string> RowsOf(std::string_view text) {
    const std::string clean = ui::Clean(text, ui::kTextBytes);
    std::vector<std::string> rows = ui::Wrap(clean, kRowWidth, 1);
    if (rows.size() <= kWrapRows) return rows;
    // The last row shown with "..." (what follows it cut): the rest whole in the open box (phase 4).
    std::string last = rows[kWrapRows - 1];
    for (std::size_t k = kWrapRows; k < rows.size(); ++k) last += " " + rows[k];
    rows.resize(kWrapRows);
    rows.back() = CoopPartyHud::FitLabel(last + " ...", kRoom);
    if (rows.back().size() < 3 || rows.back().compare(rows.back().size() - 3, 3, "...") != 0) rows.back() += "...";
    return rows;
}

float RowX(std::string_view row) {
    return kLeft + static_cast<float>(ui::Width(row)) * kEm / 200.0f;
}

std::vector<Row> Plan(const std::deque<Line>& lines, std::uint64_t now_ms, const State& state) {
    std::vector<Row> out;
    if (state.hidden) return out;
    for (auto it = lines.rbegin(); it != lines.rend() && out.size() < kPassiveRows; ++it) {
        const float alpha = AlphaAt(it->came_ms, now_ms);
        if (it->came_ms > now_ms + kLifeMs) continue;   // (a clock that went back: not shown)
        if (alpha <= 0.0f) break;                        // (older lines are older still)
        const std::vector<std::string> rows = RowsOf(it->text);
        if (rows.empty()) continue;
        if (out.size() + rows.size() > kPassiveRows) break;   // (whole lines only)
        for (auto r = rows.rbegin(); r != rows.rend(); ++r) {   // (its last row lowest)
            Row row;
            row.text = *r;
            row.colour = it->colour;
            row.x = RowX(*r);
            row.y = kLowestY + kRowGap * static_cast<float>(out.size());
            row.alpha = alpha;
            out.push_back(std::move(row));
        }
    }
    return out;
}

void Intake::Update(const std::vector<ui::ChatIn>& in, std::uint64_t now_ms, const Take& take) {
    using Feed = ui::ChatFeed;
    const std::uint64_t keep_from = now_ms > Feed::kForgetMs ? (now_ms - Feed::kForgetMs) / Feed::kSameMs : 0;
    for (const auto& line : in) {
        const std::uint64_t came = now_ms >= line.age_ms ? now_ms - line.age_ms : 0;
        const std::uint64_t step = came / Feed::kSameMs;
        if (keep_from > 0 && step <= keep_from) continue;
        if (seen_.count({line.text, step}) != 0 || seen_.count({line.text, step + 1}) != 0 ||
            (step > 0 && seen_.count({line.text, step - 1}) != 0)) {
            continue;
        }
        seen_.insert({line.text, step});
        if (!primed_) continue;
        if (take && !take(line)) continue;
        lines_.push_back({line.text, line.colour, came});
        while (lines_.size() > kKeep) lines_.pop_front();
    }
    primed_ = true;
    for (auto it = seen_.begin(); it != seen_.end();) it = it->second < keep_from ? seen_.erase(it) : std::next(it);
}

// ---------------------------------------------------------------- the screen
bool Log::Block(CoopPartyHud::Game& game) {
    if (block_ != 0) return true;
    if (block_failed_) return false;
    const auto b = game.Call(game.At(ui::addr::kMalloc), {kBlockBytes + 16, 0, 0, 0, 0});
    if (!b || *b == 0) {
        block_failed_ = true;
        return false;
    }
    block_ = (*b + 15) & ~std::uint64_t{15};
    return true;
}

std::uint64_t Log::NameAt(CoopPartyHud::Game& game, const std::string& s) {
    for (const auto& [n, at] : names_) {
        if (n == s) return at;
    }
    if (block_ == 0 || names_.size() >= kNames || s.size() + 1 > kNameBytes) return 0;
    const std::uint64_t at = block_ + names_.size() * kNameBytes;
    if (!game.Write(at, s.c_str(), s.size() + 1)) return 0;
    names_.emplace_back(s, at);
    return at;
}

// The pane at `path` of `layout` ("Pa_CoopChatText_0/T_Text_00", or a part's own name), found as the game's path
// text call finds each pane it sets (CoopPartyHud Hud::PathPane); `part`: the layout the path's last part is.
std::uint64_t Log::PathPane(CoopPartyHud::Game& game, std::uint64_t layout, const std::string& path,
                            std::uint64_t* part) {
    const std::uint64_t n = NameAt(game, path);
    const std::uint64_t out = block_ + kBlockBytes - kScratch, none = 0;
    if (n == 0 || !game.Write(out, &none, sizeof none)) return 0;
    const auto name = game.Call(game.At(hud::kPathFind), {n, layout, out, 0, 0});
    std::uint64_t in = 0;
    if (!name || *name == 0 || !ReadValue(game, out, in) || in == 0) return 0;
    if (part != nullptr) *part = in;
    const auto table = game.Call(game.At(hud::kPaneTable), {in + 0x40, 0, 0, 0, 0});
    if (!table || *table == 0) return 0;
    const auto pane = game.Call(game.At(hud::kTablePane), {*table, *name, 0, 0, 0});
    return pane ? *pane : 0;
}

bool Log::Find(CoopPartyHud::Game& game) { return ui::ChatLogScreen(game) != 0; }

void Log::Bind(CoopPartyHud::Game& game, std::uint64_t screen, std::vector<std::string>* log) {
    for (auto& p : rows_) {   // (a new screen or layout: every text box of ours may be gone)
        for (auto& s : p.slots) s.Leave(steps_, 0);
        const auto slots = p.slots;
        p = Pane{};
        p.slots = slots;
    }
    screen_ = screen;
    layout_ = ui::ScreenLayout(game, screen);
    npos_ = 0;
    parts_found_ = 0;
    all_parts_.clear();
    if (layout_ == 0) return;
    if (const std::uint64_t n = NameAt(game, "N_Pos_00"); n != 0) {
        const auto p = game.Call(game.At(ui::addr::kPaneByName), {layout_, n, 0, 0, 0});
        npos_ = p ? *p : 0;
    }
    for (const std::string& name : AllParts()) {
        const std::uint64_t pane = PathPane(game, layout_, name, nullptr);
        std::uint64_t own = 0;   // (the part pane's own part layout, +0xa0: the one with the open state)
        if (pane != 0) ReadValue(game, pane + hud::kPartLayout, own);
        if (pane != 0) ++parts_found_;
        all_parts_.emplace_back(name, own);
    }
    for (std::size_t i = 0; i < kRows; ++i) {
        Pane& p = rows_[i];
        p.pane = PathPane(game, layout_, RowPart(i), nullptr);
        if (p.pane != 0) ReadValue(game, p.pane + hud::kPartLayout, p.part);
        p.text[0] = PathPane(game, layout_, RowPart(i) + "/T_Text_00", nullptr);
        p.text[1] = PathPane(game, layout_, RowPart(i) + "/T_Text_01", nullptr);
    }
    if (log) {
        log->push_back("chat log: " + std::string(kLayoutName) + " bound: " + std::to_string(parts_found_) +
                       " parts, N_Pos_00 " + (npos_ != 0 ? "found" : "not found"));
    }
}

void Log::SayParts(CoopPartyHud::Game& game, std::vector<std::string>* log) {
    if (said_boot_ || log == nullptr) return;
    said_boot_ = true;
    std::string states;
    for (const auto& [name, part] : all_parts_) {
        if (!states.empty()) states += ",";
        states += std::to_string(PartState(game, part));
    }
    log->push_back("chat log: " + std::string(kLayoutName) + " found, " + std::to_string(parts_found_) +
                   " parts, open states " + states + " (0 closed, 2 open, -1 unread)");
}

// Design phase 1 fallback (N1): a part of a row that shows but is closed (+0x3a 0) is opened as the balloon step opens
// one, f_80020d00(part, 0, 0, 1, part+0x30 != 0): a part whose root pane is only shown stays closed and is not seen.
void Log::OpenParts(CoopPartyHud::Game& game, std::vector<std::string>* log) {
    for (Pane& p : rows_) {
        if (!p.shown || p.part == 0 || PartState(game, p.part) != 0) continue;
        std::uint64_t arg = 0;
        ReadValue(game, p.part + kLayoutOpenArg, arg);
        game.Call(game.At(kLayoutOpen), {p.part, 0, 0, 1, arg != 0 ? 1u : 0u});
        ++part_opens_;
        if (log && !std::exchange(said_parts_opened_, true)) {
            log->push_back("chat log: a row's part was closed (+0x3a 0): opened as the balloon step does (N1 fallback)");
        }
    }
}

void Log::Tint(CoopPartyHud::Game& game, Pane& p, std::uint32_t colour) {
    if (p.tinted && p.colour == colour) return;
    if (!p.tinted && colour == 0) return;
    const std::uint64_t scratch = block_ + kBlockBytes - kScratch + 16;
    for (const std::uint64_t tp : p.text) {
        std::uint64_t inner = 0, box = 0;
        if (tp == 0 || !ReadValue(game, tp + 8, inner) || inner == 0 || !ReadValue(game, inner + 8, box) || box == 0) {
            continue;
        }
        float now[8] = {};
        if (!game.Read(box + ui::addr::kBoxColour0, now, sizeof now)) continue;
        bool ok = true;
        for (const float v : now) ok = ok && std::isfinite(v) && v >= 0.0f && v <= 1.0f;
        if (!ok) continue;   // (not colours: not the text box we think)
        if (!p.saved) std::memcpy(p.game_colour, now, sizeof now), p.saved = true;
        float want[8];
        if (colour == 0) {
            std::memcpy(want, p.game_colour, sizeof want);
        } else {
            const float r = static_cast<float>((colour >> 16) & 0xFF) / 255.0f;
            const float g = static_cast<float>((colour >> 8) & 0xFF) / 255.0f;
            const float b = static_cast<float>(colour & 0xFF) / 255.0f;
            const float w[8] = {r, g, b, p.game_colour[3], r, g, b, p.game_colour[7]};
            std::memcpy(want, w, sizeof want);
        }
        if (!game.Write(scratch, want, sizeof want)) continue;
        game.Call(game.At(ui::addr::kSetColour0), {box, scratch, 0, 0, 0});
        game.Call(game.At(ui::addr::kSetColour1), {box, scratch + 16, 0, 0, 0});
    }
    p.tinted = colour != 0;
    p.colour = colour;
}

void Log::SetText(CoopPartyHud::Game& game, std::size_t i, const std::string& text) {
    Pane& p = rows_[i];
    if (p.has_text && p.text_now == text) return;
    const std::string clean = ui::Clean(text, kSlotBytes - sizeof(ui::Ref) - 1);
    bool set = false;
    for (std::size_t k = 0; k < p.text.size(); ++k) {
        const std::uint64_t box = p.text[k];
        if (box == 0) continue;
        const auto free = p.slots[k].Free(steps_, 0);
        if (!free) continue;   // (none free: the old text a step longer)
        const std::uint64_t ref = block_ + kNameBytes * kNames + ((i * 2 + k) * kSlots + *free) * kSlotBytes;
        ui::Ref r;
        r.text = ref + sizeof r;
        r.bytes = static_cast<std::uint32_t>(clean.size());
        std::uint64_t attrs = 0;
        ReadValue(game, box + hud::kPaneMsgAttrs, attrs);
        r.end = static_cast<std::int64_t>(attrs);
        if (!game.Write(r.text, clean.c_str(), clean.size() + 1) || !game.Write(ref, &r, sizeof r)) continue;
        if (!game.Call(game.At(hud::kPaneSetMsg), {box, ref, 0, 0, 0})) continue;
        p.slots[k].Shows(*free, steps_, 0);
        set = true;
    }
    if (set) p.text_now = text, p.has_text = true;
}

// Row 379 (coop_show_step.h): a pane never goes from shown straight to hidden (the draw after our hook uses the last
// visible calc: shown again, it would flash its old text for a frame). A row not wanted keeps its visible bit at own
// alpha 0: nothing drawn, and the calc keeps that 0 for when it is lit again.
void Log::Hide(CoopPartyHud::Game& game, Pane& p) {
    if (p.pane == 0 || !p.shown || p.alpha == 0.0f) return;
    if (game.CallFloat(game.At(hud::kPaneAlpha), p.pane, 0.0f)) p.alpha = 0.0f;
}

void Log::SetRow(CoopPartyHud::Game& game, std::size_t i, const Row& row) {
    Pane& p = rows_[i];
    if (p.pane == 0) return;
    SetText(game, i, row.text);
    Tint(game, p, row.colour);
    if (!p.placed || p.at[0] != row.x || p.at[1] != row.y) {
        const std::array<float, 2> at{row.x, row.y};
        if (MovePane(game, p.pane, at)) p.placed = true, p.at = at;
    }
    // Shown the first time with its own alpha 0 (nothing drawn before it is placed and set), lit the step after.
    const float want = p.shown ? row.alpha : 0.0f;
    if (p.alpha != want && game.CallFloat(game.At(hud::kPaneAlpha), p.pane, want)) p.alpha = want;
    if (!p.shown && game.Call(game.At(hud::kPaneShow), {p.pane, 1, 0, 0, 0})) p.shown = true;
}

void Log::Step(CoopPartyHud::Game& game, const std::vector<Row>& rows, std::uint64_t now_ms,
               std::vector<std::string>* log) {
    (void)now_ms;
    ++steps_;
    const std::uint64_t screen = ui::ChatLogScreen(game);
    if (screen == 0) {   // (the title, a load: gone; found again after it)
        if (screen_ != 0) {
            for (auto& p : rows_) {
                for (auto& s : p.slots) s.Leave(steps_, 0);
            }
        }
        screen_ = 0, open_ = false;
        return;
    }
    if (screen != screen_ || ui::ScreenLayout(game, screen) != layout_) {
        if (!Block(game)) return;
        Bind(game, screen, log);
        open_ = false;
    }
    if (rows.empty()) {
        if (open_) {   // (every row at alpha 0 first; the screen closed the step after, so its last calc drew nothing)
            bool dark = true;
            for (auto& p : rows_) {
                dark = dark && (!p.shown || p.alpha == 0.0f);
                Hide(game, p);
            }
            if (dark) {
                ui::ShutScreen(game, screen);
                open_ = false;
            }
        }
        return;
    }
    const auto [state, request] = ui::ScreenLook(game, screen);
    if (!open_) {
        if (!ui::OpenScreen(game, screen, ui::addr::kInfoOpenMode)) return;
        open_ = true;
        if (npos_ != 0) game.Call(game.At(hud::kPaneShow), {npos_, 0, 0, 0, 0});   // (the dialog stays hidden)
    } else if (state == 0 && request < 1) {   // (shut, not by us: design N2, the banner queue's idle close)
        if (ui::OpenScreen(game, screen, ui::addr::kInfoOpenDirect)) {
            ++reopens_;
            if (npos_ != 0) game.Call(game.At(hud::kPaneShow), {npos_, 0, 0, 0, 0});
            if (log && (reopens_ <= 20 || reopens_ % 100 == 0)) {
                log->push_back("chat log: " + std::string(kLayoutName) + " shut not by us: opened again (open_Direct), " +
                               std::to_string(reopens_) + " time(s)");
            }
        }
    }
    for (std::size_t i = 0; i < kRows; ++i) {
        if (i < rows.size()) SetRow(game, i, rows[i]);
        else Hide(game, rows_[i]);
    }
    if (state == ui::addr::kStateOpen) {
        SayParts(game, log);
        OpenParts(game, log);
    }
}

}  // namespace CoopChatLog
