// SPDX-License-Identifier: GPL-3.0-or-later
// Co-op's chat log in the bottom left corner (coop_chat_log.h).
#include "coop_chat_log.h"
#include "coop_pane_alpha.h"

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

std::string RowPart(std::size_t i) { return i < kRows ? "Pa_CoopChatText_" + std::to_string(i) : "Pa_CoopChatInput_0"; }
std::string NamePart(std::size_t i) { return "Pa_CoopChatName_" + std::to_string(i); }

// Every copy coop_chat.py adds (its names()), for the boot line.
std::vector<std::string> AllParts() {
    std::vector<std::string> out{"Pa_CoopChatBack_0", "Pa_CoopChatBg_0", "Pa_CoopChatScroll_0"};
    for (std::size_t i = 0; i < kRows; ++i) out.push_back(NamePart(i));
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

float RowX(std::string_view row, std::size_t after) {
    return kLeft + static_cast<float>(2 * after + ui::Width(row)) * kEm / 200.0f;
}

std::string NameOf(std::string_view line, std::string_view first_row) {
    const ui::Said said = ui::SplitSpeaker(line);
    if (said.speaker.empty()) return {};
    const std::string head = ui::Clean(said.speaker, ui::kTextBytes) + ":";
    return first_row.size() >= head.size() && first_row.compare(0, head.size(), head) == 0 ? head : std::string();
}

Row RowOf(std::string_view row_text, const std::string& name, bool named_line, std::uint32_t colour) {
    Row row;
    row.colour = colour;
    row.text_colour = named_line ? 0 : colour;   // (a named line's text is the game's own colour)
    if (name.empty()) {
        row.text = std::string(row_text);
        row.x = RowX(row.text);
        return row;
    }
    row.name = name;
    row.name_x = RowX(name);
    std::string_view rest = row_text.substr(std::min(name.size(), row_text.size()));
    while (!rest.empty() && rest.front() == ' ') rest.remove_prefix(1);
    row.text = std::string(rest);
    row.x = RowX(row.text, ui::Width(name + " "));
    return row;
}

std::vector<Row> Plan(const std::deque<Line>& lines, std::uint64_t now_ms, const State& state) {
    std::vector<Row> out;
    if (state.hidden || state.yield) return out;
    for (auto it = lines.rbegin(); it != lines.rend() && out.size() < kPassiveRows; ++it) {
        const float alpha = AlphaAt(it->came_ms, now_ms);
        if (it->came_ms > now_ms + kLifeMs) continue;   // (a clock that went back: not shown)
        if (alpha <= 0.0f) break;                        // (older lines are older still)
        const std::vector<std::string> rows = RowsOf(it->text);
        if (rows.empty()) continue;
        if (out.size() + rows.size() > kPassiveRows) break;   // (whole lines only)
        const std::string name = NameOf(it->text, rows.front());
        for (auto r = rows.rbegin(); r != rows.rend(); ++r) {   // (its last row lowest)
            Row row = RowOf(*r, r + 1 == rows.rend() ? name : std::string(), !name.empty(), it->colour);
            row.y = kLowestY + kRowGap * static_cast<float>(out.size());
            row.alpha = alpha;
            out.push_back(std::move(row));
        }
    }
    return out;
}

Route RouteOf(const ui::ChatIn& line, bool talk_mode, bool log_mode) {
    Route r;
    if (line.notice) {
        r.banner = true;
    } else if (!log_mode || (line.whisper && !line.mine)) {
        (talk_mode ? r.talk : r.banner) = true;
    } else {
        r.log = true;
    }
    return r;
}

std::string TalkText(std::string_view text, bool whisper) {
    const std::size_t colon = text.find(": ");
    if (!whisper || colon == std::string_view::npos) return std::string(text);
    const std::string_view head = text.substr(0, colon), said = text.substr(colon + 2);
    const std::size_t arrow = head.find(" -> ");
    if (arrow == std::string_view::npos) return std::string(text);
    const std::string_view from = head.substr(0, arrow), to = head.substr(arrow + 4);
    std::string out(from);
    out += ": ";
    if (to != "you") out.append("(to ").append(to).append(") ");
    out += said;
    return out;
}

Row TypingRow(std::string_view to, std::string_view typed, bool failed, std::string_view not_sent, std::uint32_t colour) {
    const std::string head = ui::Clean(to, 64) + ": ";
    const std::string tail = failed ? "_ " + ui::Clean(not_sent, 64) : "_";   // (the caret: the font's own underscore)
    std::string text = ui::Clean(typed, kTypedBytes);   // (all of it: its end is what shows)
    if (ui::Width(head + text + tail) > kRowWidth) {
        // The end of what is typed, where the caret is: "..." and as much as fits before it.
        std::size_t from = 0;
        while (from < text.size() && ui::Width(head + "..." + text.substr(from) + tail) > kRowWidth) {
            ++from;
            while (from < text.size() && (static_cast<unsigned char>(text[from]) & 0xC0) == 0x80) ++from;
        }
        text = "..." + text.substr(from);
    }
    Row row;
    row.text = CoopPartyHud::FitLabel(head + text + tail, kRoom);   // (a "(not sent)" longer than the room is cut)
    row.colour = failed ? ui::kFailedColour : colour;
    row.text_colour = row.colour;   // (one pane, no name pane: the whole line in that colour)
    row.x = RowX(row.text);
    row.y = kTypingY;
    return row;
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

// ---------------------------------------------------------------- phase 4: the open box, the read view
namespace {
// Every row the history makes, oldest first, split at the speaker as Plan's (RowOf; x set, y not).
std::vector<Row> BoxRowsSplit(const std::vector<Line>& history) {
    std::vector<Row> out;
    for (const Line& l : history) {
        const std::vector<std::string> rows = ui::Wrap(ui::Clean(l.text, ui::kTextBytes), kRowWidth, 1);
        if (rows.empty()) continue;
        const std::string name = NameOf(l.text, rows.front());
        for (std::size_t k = 0; k < rows.size(); ++k) {
            out.push_back(RowOf(rows[k], k == 0 ? name : std::string(), !name.empty(), l.colour));
        }
    }
    return out;
}
}  // namespace

std::vector<std::pair<std::string, std::uint32_t>> BoxRows(const std::vector<Line>& history) {
    std::vector<std::pair<std::string, std::uint32_t>> out;
    for (const Line& l : history) {
        for (std::string& r : ui::Wrap(ui::Clean(l.text, ui::kTextBytes), kRowWidth, 1)) {
            out.emplace_back(std::move(r), l.colour);
        }
    }
    return out;
}

std::optional<CoopPartyHud::Backing> BandOf(const std::vector<Row>& rows, const Row* typing, bool box) {
    constexpr float half = CoopPartyHud::kLabelHeight / 2.0f;
    if (box) {
        return CoopPartyHud::BackingFor(kLeft, kLeft + kRoom, kTypingY - half,
                                        kLowestY + kRowGap * static_cast<float>(kRows - 1) + half);
    }
    if (rows.empty() && typing == nullptr) return std::nullopt;
    float right = kLeft, bottom = 0.0f, top = 0.0f;
    bool any = false;
    const auto add = [&](const Row& r) {
        right = std::max(right, r.x + static_cast<float>(ui::Width(r.text)) * kEm / 200.0f);
        bottom = any ? std::min(bottom, r.y - half) : r.y - half;
        top = any ? std::max(top, r.y + half) : r.y + half;
        any = true;
    };
    for (const Row& r : rows) add(r);
    if (typing != nullptr) add(*typing);
    return CoopPartyHud::BackingFor(kLeft, right, bottom, top);
}

float ThumbAt(std::size_t back, std::size_t total) {
    const std::size_t most = total > kRows ? total - kRows : 0;
    if (most == 0) return -kThumbRoom;
    const float f = static_cast<float>(std::min(back, most)) / static_cast<float>(most);
    return -kThumbRoom + 2.0f * kThumbRoom * f;
}

std::pair<std::vector<Row>, Box> PlanBox(const std::vector<Line>& history, std::size_t back, bool scroll_mark) {
    const auto all = BoxRowsSplit(history);
    Box box;
    // The open box always has its backing (the player types in it); the read view with no line shows nothing (H in a
    // quiet session or solo: no empty panel).
    box.backing = scroll_mark || !history.empty();
    box.scroll = scroll_mark && all.size() > kRows;   // (the mark only with something to scroll: fix-chat-scroll-0144)
    box.total = all.size();
    const std::size_t most = all.size() > kRows ? all.size() - kRows : 0;
    box.back = std::min(back, most);
    box.thumb = ThumbAt(box.back, box.total);
    std::vector<Row> out;
    const std::size_t end = all.size() - box.back;   // (one past the newest row shown)
    for (std::size_t k = 0; k < kRows && k < end; ++k) {
        Row row = all[end - 1 - k];
        row.y = kLowestY + kRowGap * static_cast<float>(k);
        out.push_back(std::move(row));
    }
    return {std::move(out), box};
}

void View::Clamp(std::size_t total) {
    total_ = total;
    const std::size_t most = total > kRows ? total - kRows : 0;
    back_ = std::min(back_, most);
}

void View::Scroll(int by) {
    const std::size_t most = total_ > kRows ? total_ - kRows : 0;
    if (by < 0) {
        const std::size_t down = static_cast<std::size_t>(-static_cast<long long>(by));
        back_ = back_ > down ? back_ - down : 0;
    } else {
        back_ = std::min(back_ + static_cast<std::size_t>(by), most);
    }
}

bool Corner::Busy(CoopPartyHud::Game& game, const std::array<std::uint64_t, 2>& names, std::uint64_t now_ms,
                  std::vector<std::string>* log) {
    bool any = false;
    for (std::size_t i = 0; i < seen_.size(); ++i) {
        Seen& s = seen_[i];
        if (names[i] == 0) continue;
        if (s.pane != 0 && ui::ScreenLayout(game, s.screen) != s.layout) {   // (its screen gone or remade: look again)
            const char* name = s.name;
            s = Seen{};
            s.name = name;
        }
        if (s.pane == 0 && (!s.looked || now_ms >= s.looked_ms + kLookMs)) {
            s.looked = true;
            s.looked_ms = now_ms;
            std::uint64_t got = 0, manager = 0, screens = 0;
            std::uint32_t count = 0;
            if (ReadValue(game, game.At(ui::addr::kUiManagerGot), got) && got != 0 && ReadValue(game, got, manager) &&
                manager != 0 && ReadValue(game, manager + ui::addr::kUiCount, count) &&
                ReadValue(game, manager + ui::addr::kUiScreens, screens) && screens != 0 && count <= 512) {
                for (std::uint32_t k = 0; k < count && s.pane == 0; ++k) {
                    std::uint64_t screen = 0;
                    if (!ReadValue(game, screens + k * 8ull, screen) || screen == 0) continue;
                    const std::uint64_t layout = ui::ScreenLayout(game, screen);
                    if (layout == 0) continue;
                    const auto pane = game.Call(game.At(ui::addr::kPaneByName), {layout, names[i], 0, 0, 0});
                    if (!pane || *pane == 0) continue;
                    s.screen = screen, s.layout = layout, s.pane = *pane;
                    if (log) {
                        log->push_back("chat log: the corner's " + std::string(s.name) + " found (screen " +
                                       std::to_string(k) + " of " + std::to_string(count) + "): rows step aside while it shows");
                    }
                }
            }
        }
        if (s.pane == 0) continue;
        // The screen open (state != 0; unreadable = not shown), the visible bit, and the game's draw test (Hud::Drawn).
        std::uint8_t state = 0;
        std::int8_t request = 0;
        std::uint32_t flags = 0;
        float drawn = 0.0f, own = -1.0f;
        const bool open = ReadValue(game, s.screen + ui::addr::kScreenState, state) && state != 0;
        ReadValue(game, s.screen + ui::addr::kScreenRequest, request);
        const bool read = ReadValue(game, s.pane + hud::kPaneFlags, flags) &&
                          ReadValue(game, s.pane + hud::kPaneDrawnAlpha, drawn) &&
                          ReadValue(game, s.pane + hud::kPaneOwnAlpha, own);
        const bool own_used = (flags & hud::kOwnAlphaUsed) != 0;
        const float shown = drawn * (own_used ? 1.0f : own);
        const bool stale = own_used && !(own > hud::kDrawnMin);
        const bool shows = open && read && (flags & 1u) != 0 && shown > hud::kDrawnMin && !stale;
        char v[160];
        std::snprintf(v, sizeof v, "screen state %u, request %d, visible %u, flags 0x%x, own %.3f, drawn alpha %.3f",
                      static_cast<unsigned>(state), static_cast<int>(request), flags & 1u, flags,
                      static_cast<double>(own), static_cast<double>(drawn));
        if (log && s.drawn != (shows ? 1 : 0)) {   // (design N5: logged on change)
            log->push_back("chat log: the corner's " + std::string(s.name) + (shows ? " shows" : " not shown") + " (" + v +
                           ")");
        }
        if (shows && s.drawn != 1) s.since_ms = now_ms;
        if (!shows) s.ignored = false;   // (one not-shown read: it counts again)
        s.drawn = shows ? 1 : 0;
        if (shows && !s.ignored && now_ms >= s.since_ms + kYieldMaxMs) {
            s.ignored = true;
            if (log) {
                log->push_back("chat log: the corner's " + std::string(s.name) + " held too long: ignored (shows for " +
                               std::to_string(now_ms - s.since_ms) + " ms; " + v + ")");
            }
        }
        any = any || (shows && !s.ignored);
    }
    return any;
}

bool Log::CornerBusy(CoopPartyHud::Game& game, std::uint64_t now_ms, std::vector<std::string>* log) {
    if (!Block(game)) return false;
    const std::array<std::uint64_t, 2> names{NameAt(game, Corner::kNames[0]), NameAt(game, Corner::kNames[1])};
    return corner_.Busy(game, names, now_ms, log);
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
    EachPane([this](Pane& p) {   // (a new screen or layout: every text box of ours may be gone)
        for (auto& s : p.slots) s.Leave(steps_, 0);
        const auto slots = p.slots;
        p = Pane{};
        p.slots = slots;
    });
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
    bg_ = Pane{};
    scroll_ = Pane{};
    back_ = Pane{};
    band_now_.reset();
    const std::string band = "Pa_CoopChatBack_0";
    band_ = PathPane(game, layout_, band + CoopPartyHud::kBackPicture, nullptr);
    // (its own text hidden before it is ever lit; an older pack has no band: the rows as before)
    if (const std::uint64_t text = PathPane(game, layout_, band + CoopPartyHud::kBackText, nullptr);
        CoopPartyHud::ReadyBack(game, band_, text)) {
        back_.pane = PathPane(game, layout_, "Pa_CoopChatBack_0", nullptr);
        if (back_.pane != 0) ReadValue(game, back_.pane + hud::kPartLayout, back_.part);
    }
    thumb_ = 0, thumb_placed_ = false, split_hidden_ = false, split_ = {};
    bg_.pane = PathPane(game, layout_, "Pa_CoopChatBg_0", nullptr);
    if (bg_.pane != 0) ReadValue(game, bg_.pane + hud::kPartLayout, bg_.part);
    split_[0] = PathPane(game, layout_, "Pa_CoopChatBg_0/P_SplitLine_00", nullptr);
    split_[1] = PathPane(game, layout_, "Pa_CoopChatBg_0/P_SplitLineWhite_00", nullptr);
    scroll_.pane = PathPane(game, layout_, "Pa_CoopChatScroll_0", nullptr);
    if (scroll_.pane != 0) ReadValue(game, scroll_.pane + hud::kPartLayout, scroll_.part);
    thumb_ = PathPane(game, layout_, "Pa_CoopChatScroll_0/P_ScrollBar_00", nullptr);
    if (thumb_ != 0) game.Read(thumb_ + hud::kPaneXY, thumb_at_.data(), sizeof(float) * 2);   // (its x kept)
    for (std::size_t i = 0; i < kPanes; ++i) {
        Pane& p = rows_[i];
        p.pane = PathPane(game, layout_, RowPart(i), nullptr);
        if (p.pane != 0) ReadValue(game, p.pane + hud::kPartLayout, p.part);
        p.text[0] = PathPane(game, layout_, RowPart(i) + "/T_Text_00", nullptr);
        p.text[1] = PathPane(game, layout_, RowPart(i) + "/T_Text_01", nullptr);
        if (i >= kRows) continue;   // (the typing line has no name pane)
        Pane& h = heads_[i];
        h.pane = PathPane(game, layout_, NamePart(i), nullptr);
        if (h.pane != 0) ReadValue(game, h.pane + hud::kPartLayout, h.part);
        h.text[0] = PathPane(game, layout_, NamePart(i) + "/T_Text_00", nullptr);
        h.text[1] = PathPane(game, layout_, NamePart(i) + "/T_Text_01", nullptr);
    }
    if (log) {
        log->push_back("chat log: " + std::string(kLayoutName) + " bound: " + std::to_string(parts_found_) +
                       " parts, N_Pos_00 " + (npos_ != 0 ? "found" : "not found") + ", backing " +
                       (bg_.pane != 0 ? "found" : "not found") + " (split lines " +
                       std::to_string((split_[0] != 0) + (split_[1] != 0)) + "/2), dark band " +
                       (back_.pane != 0 ? "found" : "not found") + ", scroll thumb " +
                       (thumb_ != 0 ? "found" : "not found"));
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
void Log::OpenPart(CoopPartyHud::Game& game, Pane& p, std::vector<std::string>* log) {
    if (!p.shown || p.part == 0 || PartState(game, p.part) != 0) return;
    std::uint64_t arg = 0;
    ReadValue(game, p.part + kLayoutOpenArg, arg);
    game.Call(game.At(kLayoutOpen), {p.part, 0, 0, 1, arg != 0 ? 1u : 0u});
    ++part_opens_;
    if (log && !std::exchange(said_parts_opened_, true)) {
        log->push_back("chat log: a row's part was closed (+0x3a 0): opened as the balloon step does (N1 fallback)");
    }
}

void Log::OpenParts(CoopPartyHud::Game& game, std::vector<std::string>* log) {
    for (Pane& p : rows_) OpenPart(game, p, log);
    for (Pane& p : heads_) OpenPart(game, p, log);
    OpenPart(game, back_, log);
    OpenPart(game, bg_, log);
    OpenPart(game, scroll_, log);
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

void Log::SetText(CoopPartyHud::Game& game, Pane& p, std::size_t slot, const std::string& text) {
    if (p.has_text && p.text_now == text) return;
    const std::string clean = ui::Clean(text, kSlotBytes - sizeof(ui::Ref) - 1);
    bool set = false;
    for (std::size_t k = 0; k < p.text.size(); ++k) {
        const std::uint64_t box = p.text[k];
        if (box == 0) continue;
        const auto free = p.slots[k].Free(steps_, 0);
        if (!free) continue;   // (none free: the old text a step longer)
        const std::uint64_t ref = block_ + kNameBytes * kNames + ((slot * 2 + k) * kSlots + *free) * kSlotBytes;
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

void Log::SetPane(CoopPartyHud::Game& game, Pane& p, std::size_t slot, const std::string& text, std::uint32_t colour,
                  float x, float y, float alpha) {
    if (p.pane == 0) return;
    SetText(game, p, slot, text);
    Tint(game, p, colour);
    if (!p.placed || p.at[0] != x || p.at[1] != y) {
        const std::array<float, 2> at{x, y};
        if (MovePane(game, p.pane, at)) p.placed = true, p.at = at;
    }
    // Shown the first time with its own alpha 0 (nothing drawn before it is placed and set), lit the step after.
    const float want = p.shown ? alpha : 0.0f;
    if (p.alpha != want && game.CallFloat(game.At(hud::kPaneAlpha), p.pane, want)) p.alpha = want;
    if (p.shown && want > 0.0f) CoopPaneAlpha::Refresh(game, game.At(0), p.pane);   // (A277)
    if (!p.shown && game.Call(game.At(hud::kPaneShow), {p.pane, 1, 0, 0, 0})) p.shown = true;
}

// The text pane, and the name pane before it (dark on a row with no name); the typing line (kInput) has none.
void Log::SetRow(CoopPartyHud::Game& game, std::size_t i, const Row& row) {
    SetPane(game, rows_[i], i, row.text, row.text_colour, row.x, row.y, row.alpha);
    if (i >= kRows) return;   // (the typing line: one pane)
    if (row.name.empty()) {
        Hide(game, heads_[i]);
    } else {
        SetPane(game, heads_[i], kPanes + i, row.name, row.colour, row.name_x, row.y, row.alpha);
    }
}

// The backing or the scroll mark: placed, shown dark the first time and lit the step after (as a row), or at alpha 0.
void Log::SetPart(CoopPartyHud::Game& game, Pane& p, bool want, const std::array<float, 2>& at) {
    if (p.pane == 0) return;
    if (!want) {
        Hide(game, p);
        return;
    }
    if (!p.placed || p.at != at) {
        if (MovePane(game, p.pane, at)) p.placed = true, p.at = at;
    }
    const float a = p.shown ? 1.0f : 0.0f;
    if (p.alpha != a && game.CallFloat(game.At(hud::kPaneAlpha), p.pane, a)) p.alpha = a;
    if (p.shown) CoopPaneAlpha::Refresh(game, game.At(0), p.pane);   // (A277)
    if (!p.shown && game.Call(game.At(hud::kPaneShow), {p.pane, 1, 0, 0, 0})) p.shown = true;
}

// The dark band: sized and placed to `want`, shown dark the first time and lit the step after (as a row).
void Log::SetBand(CoopPartyHud::Game& game, const std::optional<CoopPartyHud::Backing>& want, float alpha) {
    if (back_.pane == 0) return;
    if (want && band_now_ != want) {
        const bool set = CoopPartyHud::SizePane(game, band_, want->size) && MovePane(game, back_.pane, want->at);
        band_now_ = set ? want : std::nullopt;
    }
    if (!want || !band_now_) {   // (never at a size not ours)
        Hide(game, back_);
        return;
    }
    const float a = back_.shown ? alpha : 0.0f;
    if (back_.alpha != a && game.CallFloat(game.At(hud::kPaneAlpha), back_.pane, a)) back_.alpha = a;
    if (!back_.shown && game.Call(game.At(hud::kPaneShow), {back_.pane, 1, 0, 0, 0})) back_.shown = true;
}

void Log::Step(CoopPartyHud::Game& game, const std::vector<Row>& rows, const Box& box, std::uint64_t now_ms,
               std::vector<std::string>* log, const Row* typing) {
    (void)now_ms;
    ++steps_;
    const std::uint64_t screen = ui::ChatLogScreen(game);
    if (screen == 0) {   // (the title, a load: gone; found again after it)
        if (screen_ != 0) {
            EachPane([this](Pane& p) {
                for (auto& s : p.slots) s.Leave(steps_, 0);
            });
        }
        screen_ = 0, open_ = false;
        return;
    }
    if (screen != screen_ || ui::ScreenLayout(game, screen) != layout_) {
        if (!Block(game)) return;
        Bind(game, screen, log);
        open_ = false;
    }
    if (rows.empty() && typing == nullptr && !box.backing && !box.scroll) {
        if (open_) {   // (every row at alpha 0 first; the screen closed the step after, so its last calc drew nothing)
            bool dark = true;
            for (Pane* p : {&back_, &bg_, &scroll_}) {
                dark = dark && (!p->shown || p->alpha == 0.0f);
                Hide(game, *p);
            }
            EachPane([&](Pane& p) {
                dark = dark && (!p.shown || p.alpha == 0.0f);
                Hide(game, p);
            });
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
    // The backing (its split lines hidden once: they would cut across our rows) and the scroll mark (design P4).
    if (box.backing && !split_hidden_) {
        for (const std::uint64_t s : split_) {
            if (s != 0) game.Call(game.At(hud::kPaneShow), {s, 0, 0, 0, 0});
        }
        split_hidden_ = true;
    }
    float lit = box.backing || typing != nullptr ? 1.0f : 0.0f;   // (as bright as the brightest row: it fades with the last)
    for (const Row& r : rows) lit = std::max(lit, r.alpha);
    SetBand(game, BandOf(rows, typing, box.backing), lit);
    // (the dialogue log's panel is a faint light tint: only where there is no band, an older pack)
    SetPart(game, bg_, box.backing && back_.pane == 0, {kBackX, kBackY});
    SetPart(game, scroll_, box.scroll, {kScrollX, kScrollY});
    if (box.scroll && thumb_ != 0 && (!thumb_placed_ || thumb_at_[1] != box.thumb)) {
        const std::array<float, 2> at{thumb_at_[0], box.thumb};
        if (MovePane(game, thumb_, at)) thumb_placed_ = true, thumb_at_ = at;
    }
    for (std::size_t i = 0; i < kRows; ++i) {
        if (i < rows.size()) {
            SetRow(game, i, rows[i]);
        } else {
            Hide(game, rows_[i]);
            Hide(game, heads_[i]);
        }
    }
    if (typing != nullptr) SetRow(game, kInput, *typing);
    else Hide(game, rows_[kInput]);
    if (state == ui::addr::kStateOpen) {
        SayParts(game, log);
        OpenParts(game, log);
    }
}

}  // namespace CoopChatLog
