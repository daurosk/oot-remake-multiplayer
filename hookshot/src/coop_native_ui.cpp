// SPDX-License-Identifier: GPL-3.0-or-later
// Co-op's chat as the game's own UI (coop_native_ui.h).
#include "coop_native_ui.h"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cmath>
#include <cstring>
#include <memory>
#include <mutex>
#include <unordered_map>

namespace CoopNativeUi {

namespace {

// Bytes in the UTF-8 sequence `lead` starts; 0 for a byte that cannot start one.
std::size_t SequenceBytes(unsigned char lead) {
    if (lead < 0x80) return 1;
    if (lead >= 0xC2 && lead <= 0xDF) return 2;
    if (lead >= 0xE0 && lead <= 0xEF) return 3;
    if (lead >= 0xF0 && lead <= 0xF4) return 4;
    return 0;
}

// Whether s[i..i+n) is a whole, shortest-form, non-surrogate UTF-8 character.
bool WholeCharacter(std::string_view s, std::size_t i, std::size_t n) {
    if (i + n > s.size()) return false;
    for (std::size_t k = 1; k < n; ++k) {
        if ((static_cast<unsigned char>(s[i + k]) & 0xC0) != 0x80) return false;
    }
    const auto b0 = static_cast<unsigned char>(s[i]);
    const auto b1 = n > 1 ? static_cast<unsigned char>(s[i + 1]) : 0;
    if (n == 3 && ((b0 == 0xE0 && b1 < 0xA0) || (b0 == 0xED && b1 >= 0xA0))) return false;  // overlong, surrogate
    if (n == 4 && ((b0 == 0xF0 && b1 < 0x90) || (b0 == 0xF4 && b1 >= 0x90))) return false;  // overlong, > U+10FFFF
    return true;
}

// The code point at s[i] of clean text (whole characters only), and its bytes.
std::pair<std::uint32_t, std::size_t> CodePoint(std::string_view s, std::size_t i) {
    const auto b0 = static_cast<unsigned char>(s[i]);
    std::size_t n = SequenceBytes(b0);
    if (n == 0 || !WholeCharacter(s, i, n)) return {'?', 1};
    if (n == 1) return {b0, 1};
    std::uint32_t c = b0 & (0xFF >> (n + 1));
    for (std::size_t k = 1; k < n; ++k) c = (c << 6) | (static_cast<unsigned char>(s[i + k]) & 0x3F);
    return {c, n};
}

std::size_t Wide(std::uint32_t c) {
    const bool wide = (c >= 0x1100 && c <= 0x115F) || (c >= 0x2E80 && c <= 0xA4CF) || (c >= 0xAC00 && c <= 0xD7A3) ||
                      (c >= 0xF900 && c <= 0xFAFF) || (c >= 0xFE30 && c <= 0xFE4F) || (c >= 0xFF00 && c <= 0xFF60) ||
                      (c >= 0xFFE0 && c <= 0xFFE6) || (c >= 0x20000 && c <= 0x3FFFD);
    return wide ? 2 : 1;
}

// The text's characters, each with its columns.
std::vector<std::pair<std::string_view, std::size_t>> Characters(std::string_view s) {
    std::vector<std::pair<std::string_view, std::size_t>> out;
    for (std::size_t i = 0; i < s.size();) {
        const auto [c, n] = CodePoint(s, i);
        out.emplace_back(s.substr(i, n), Wide(c));
        i += n;
    }
    return out;
}

// The advances SetFontWidths read (hundredths of an em by code point), none before it.
using WidthTable = std::unordered_map<std::uint32_t, std::uint16_t>;
std::mutex g_widths_mutex;
std::shared_ptr<const WidthTable> g_widths;

std::shared_ptr<const WidthTable> Widths() {
    std::lock_guard lock(g_widths_mutex);
    return g_widths;
}

// The guess for a character no font told us (Width): at least its advance in each of the game's Latin fonts.
std::size_t Guess(std::uint32_t c) {
    if (c == ' ') return kGuessSpace;
    if (c >= 0x80) return kGuessWidest;   // accented, Cyrillic, Greek...: as wide as the widest Latin letter
    const auto in = [c](std::string_view set) { return set.find(static_cast<char>(c)) != std::string_view::npos; };
    if (in("ilj',.I!:;f")) return kGuessNarrow;
    if (in("tr()[]{}|-/\\J`")) return kGuessSlim;
    if (in("W@")) return kGuessWidest;
    if (in("wm%M")) return kGuessBroad;
    if ((c >= 'A' && c <= 'Z' && !in("LFSET")) || in("#&")) return kGuessUpper;
    return kGuessLower;   // the other lower-case letters, the digits, L F S E T and the rest of the punctuation
}

// One character's width (Width): a wide one 1 em; else the font's advance, else the guess.
std::size_t Units(std::uint32_t c, const WidthTable* table) {
    if (Wide(c) == 2) return kWideWidth;
    if (table != nullptr) {
        if (const auto it = table->find(c); it != table->end()) return it->second;
    }
    return Guess(c);
}

// The text cut to `width` (Width) at a character.
std::string CutWidth(std::string_view s, std::size_t width) {
    const auto table = Widths();
    std::string out;
    std::size_t used = 0;
    for (std::size_t i = 0; i < s.size();) {
        const auto [c, n] = CodePoint(s, i);
        const std::size_t w = Units(c, table.get());
        if (used + w > width) break;
        out.append(s.substr(i, n));
        used += w;
        i += n;
    }
    return out;
}

// Big-endian reads of a font's bytes; 0 past its end.
std::uint32_t Be(const std::vector<std::uint8_t>& b, std::size_t at, int n) {
    if (at > b.size() || static_cast<std::size_t>(n) > b.size() - at) return 0;
    std::uint32_t v = 0;
    for (int k = 0; k < n; ++k) v = (v << 8) | b[at + static_cast<std::size_t>(k)];
    return v;
}

template <typename T>
bool ReadValue(Game& game, std::uint64_t address, T& out) {
    return game.Read(address, &out, sizeof out);
}

template <typename T>
bool WriteValue(Game& game, std::uint64_t address, const T& in) {
    return game.Write(address, &in, sizeof in);
}

// The screen's open call (vtable slot kSlotOpen) with `mode`.
bool Open(Game& game, std::uint64_t screen, std::uint64_t mode) {
    std::uint64_t vtable = 0, open = 0;
    if (!ReadValue(game, screen, vtable) || vtable == 0 || !ReadValue(game, vtable + addr::kSlotOpen * 8, open) ||
        open == 0) {
        return false;
    }
    return game.Call(open, {screen, mode, 0, 0, 0}).has_value();
}

// Sets the pane named by the game's string at main+`pane_name` in the screen's layout.
bool SetPane(Game& game, std::uint64_t screen, std::uint64_t pane_name, std::uint64_t ref) {
    const std::uint64_t layout = ScreenLayout(game, screen);
    if (layout == 0) return false;
    return game.Call(game.At(addr::kSetPaneText), {layout, game.At(pane_name), ref, 1, 0}).has_value();
}

}  // namespace

std::string Clean(std::string_view utf8, std::size_t max_bytes, bool keep_breaks) {
    std::string out;
    out.reserve(std::min(utf8.size(), max_bytes));
    std::size_t i = 0;
    while (i < utf8.size()) {
        const auto lead = static_cast<unsigned char>(utf8[i]);
        std::size_t n = SequenceBytes(lead);
        std::string_view piece;
        if (n == 0 || !WholeCharacter(utf8, i, n)) {
            piece = "?";
            n = 1;  // and start again at the next byte
        } else if (n == 1 && lead == '\n' && keep_breaks) {
            piece = "\n";
        } else if (n == 1 && (lead < 0x20 || lead == 0x7F)) {
            piece = lead == '\t' || lead == '\n' || lead == '\r' ? " " : "";  // tags (0x0E) and controls go
        } else {
            piece = utf8.substr(i, n);
        }
        if (out.size() + piece.size() > max_bytes) break;
        out.append(piece);
        i += n;
    }
    return out;
}

Said SplitSpeaker(std::string_view line) {
    const auto at = line.find(": ");
    if (at == std::string_view::npos || at == 0) return {"", std::string(line)};
    return {std::string(line.substr(0, at)), std::string(line.substr(at + 2))};
}

std::size_t Columns(std::string_view utf8) {
    std::size_t n = 0;
    for (const auto& c : Characters(utf8)) n += c.second;
    return n;
}

std::size_t Width(std::string_view utf8) {
    const auto table = Widths();
    std::size_t n = 0;
    for (std::size_t i = 0; i < utf8.size();) {
        const auto [c, bytes] = CodePoint(utf8, i);
        n += Units(c, table.get());
        i += bytes;
    }
    return n;
}

std::vector<std::pair<std::uint32_t, std::uint16_t>> FontWidths(const std::vector<std::uint8_t>& font) {
    // The table directory: 12 bytes, then 16 a table (tag, checksum, offset, length).
    std::size_t head = 0, hhea = 0, hmtx = 0, cmap = 0, hmtx_len = 0;
    const std::size_t tables = Be(font, 4, 2);
    for (std::size_t i = 0; i < tables && 12 + 16 * (i + 1) <= font.size(); ++i) {
        const std::size_t at = 12 + 16 * i;
        const std::uint32_t tag = Be(font, at, 4), off = Be(font, at + 8, 4), len = Be(font, at + 12, 4);
        if (off >= font.size() || len > font.size() - off) continue;
        if (tag == 0x68656164u && len >= 54) {          // 'head'
            head = off;
        } else if (tag == 0x68686561u && len >= 36) {   // 'hhea'
            hhea = off;
        } else if (tag == 0x686d7478u) {                // 'hmtx'
            hmtx = off;
            hmtx_len = len;
        } else if (tag == 0x636d6170u && len >= 4) {    // 'cmap'
            cmap = off;
        }
    }
    std::vector<std::pair<std::uint32_t, std::uint16_t>> out;
    const std::uint32_t upm = head != 0 ? Be(font, head + 18, 2) : 0;
    const std::size_t metrics = hhea != 0 ? Be(font, hhea + 34, 2) : 0;
    if (upm < 16 || metrics == 0 || hmtx == 0 || cmap == 0 || hmtx_len < 4 * metrics) return out;
    const auto advance = [&](std::uint32_t glyph) -> std::uint16_t {
        const std::size_t g = std::min<std::size_t>(glyph, metrics - 1);   // (past the last: the last's advance)
        const std::uint32_t a = Be(font, hmtx + 4 * g, 2);
        return static_cast<std::uint16_t>(std::min<std::uint32_t>((a * 100 + upm - 1) / upm, 1000));   // rounded up
    };
    // The cmap: a Unicode subtable (platform 0, or 3 with encoding 1 or 10), format 12 (all planes) before 4 (BMP).
    std::size_t f4 = 0, f12 = 0;
    const std::size_t subtables = Be(font, cmap + 2, 2);
    for (std::size_t i = 0; i < subtables; ++i) {
        const std::uint32_t platform = Be(font, cmap + 4 + 8 * i, 2), encoding = Be(font, cmap + 6 + 8 * i, 2);
        const std::size_t at = cmap + Be(font, cmap + 8 + 8 * i, 4);
        if (at >= font.size() || !(platform == 0 || (platform == 3 && (encoding == 1 || encoding == 10)))) continue;
        const std::uint32_t format = Be(font, at, 2);
        if (format == 12 && f12 == 0) f12 = at;
        if (format == 4 && f4 == 0) f4 = at;
    }
    constexpr std::uint32_t kLast = 0x2FFFF;   // (past every plane a chat line uses)
    constexpr std::size_t kMost = 70000;       // a damaged table never takes the memory
    if (f12 != 0) {
        const std::size_t groups = Be(font, f12 + 12, 4);
        for (std::size_t g = 0; g < groups && 16 + 12 * (g + 1) <= font.size() - f12; ++g) {
            const std::size_t at = f12 + 16 + 12 * g;
            const std::uint32_t first = Be(font, at, 4), last = std::min(Be(font, at + 4, 4), kLast);
            const std::uint32_t glyph = Be(font, at + 8, 4);
            for (std::uint32_t c = first; c <= last && out.size() < kMost; ++c) {
                if (glyph + (c - first) != 0) out.emplace_back(c, advance(glyph + (c - first)));
            }
        }
    } else if (f4 != 0) {
        const std::size_t segs = Be(font, f4 + 6, 2) / 2;
        const std::size_t ends = f4 + 14, starts = ends + 2 * segs + 2, deltas = starts + 2 * segs,
                          ranges = deltas + 2 * segs;
        if (ranges + 2 * segs > font.size()) return {};
        for (std::size_t k = 0; k < segs; ++k) {
            const std::uint32_t first = Be(font, starts + 2 * k, 2), last = Be(font, ends + 2 * k, 2);
            const std::uint32_t delta = Be(font, deltas + 2 * k, 2), range = Be(font, ranges + 2 * k, 2);
            for (std::uint32_t c = first; c <= last && c != 0xFFFF && out.size() < kMost; ++c) {
                std::uint32_t glyph = 0;
                if (range == 0) {
                    glyph = (c + delta) & 0xFFFF;
                } else {
                    glyph = Be(font, ranges + 2 * k + range + 2 * (c - first), 2);
                    if (glyph != 0) glyph = (glyph + delta) & 0xFFFF;
                }
                if (glyph != 0) out.emplace_back(c, advance(glyph));
            }
        }
    }
    return out;
}

bool SetFontWidths(const std::vector<std::uint8_t>& font) {
    const auto widths = FontWidths(font);
    if (widths.empty()) return false;
    auto table = std::make_shared<const WidthTable>(widths.begin(), widths.end());
    std::lock_guard lock(g_widths_mutex);
    g_widths = std::move(table);
    return true;
}

void ResetFontWidths() {
    std::lock_guard lock(g_widths_mutex);
    g_widths.reset();
}

namespace {
bool Digit(std::uint32_t c) { return c >= '0' && c <= '9'; }
// A letter of a script written without spaces (Chinese, Japanese), not its punctuation.
bool WideLetter(std::uint32_t c) {
    return (c >= 0x3040 && c <= 0x30FF) || (c >= 0x3400 && c <= 0x9FFF) || (c >= 0x20000 && c <= 0x3FFFD);
}

// The end of the word at `i`: up to a space, or one wide character.
std::size_t WordEnd(std::string_view s, std::size_t i) {
    std::size_t end = i;
    while (end < s.size() && s[end] != ' ') {
        const auto [c, n] = CodePoint(s, end);
        const bool wide = Wide(c) == 2;
        if (wide && end > i) break;  // a wide character is a word of its own
        end += n;
        if (wide) break;
    }
    return end;
}

// True when the word [i, end) and the one at `next` say one thing, a number and its word: "life 112%", "2 players",
// "生命112%", "16人". Not after a comma or another end ("52%, 3 songs").
bool NumberAndWord(std::string_view s, std::size_t i, std::size_t end, std::size_t next) {
    const std::string_view word = s.substr(i, end - i);
    const std::uint32_t first = CodePoint(word, 0).first, after = CodePoint(s, next).first;
    if (Digit(after)) {
        if (Wide(first) == 2) return WideLetter(first) || first == 0xFF08;   // (the wide opening bracket)
        return std::string_view(",;.!?)%").find(word.back()) == std::string_view::npos;
    }
    if (WideLetter(first) && WideLetter(after) && next == end) {   // (a two-letter word before its number)
        const std::size_t number = WordEnd(s, next);
        return number < s.size() && Digit(CodePoint(s, number).first);
    }
    const std::string_view digits = word.front() == '(' ? word.substr(1) : word;
    const bool number = !digits.empty() && std::all_of(digits.begin(), digits.end(),
                                                       [](char c) { return Digit(static_cast<unsigned char>(c)); });
    return number && (WideLetter(after) || (after < 0x80 && std::isalpha(static_cast<int>(after)) != 0));
}

// The end of what a line may not break inside at `i`: the word, with the words that NumberAndWord joins to it while all
// of it is at most `keep` wide (0: the word alone).
std::size_t UnitEnd(std::string_view s, std::size_t i, std::size_t keep) {
    std::size_t word = i, end = WordEnd(s, i);
    while (keep > 0) {
        const std::size_t next = s.find_first_not_of(' ', end);
        if (next == std::string_view::npos || !NumberAndWord(s, word, end, next)) break;
        const std::size_t longer = WordEnd(s, next);
        if (Width(s.substr(i, longer - i)) > keep) break;
        word = next;
        end = longer;
    }
    return end;
}

std::vector<std::string> WrapKeeping(std::string_view clean, std::size_t width, std::size_t lines, std::size_t keep) {
    const auto table = Widths();
    width = std::max<std::size_t>(width, kWideWidth + kGuessWidest);   // (room for any one character)
    lines = std::max<std::size_t>(lines, 1);
    const std::size_t space = Units(' ', table.get());
    // The lines, broken at spaces; a word wider than a line is broken inside, at a character. A wide (CJK) character
    // may break anywhere, as the game's own Chinese and Japanese texts do.
    std::vector<std::string> rows;
    std::string row;
    std::size_t used = 0;
    const auto flush = [&] {
        while (!row.empty() && row.back() == ' ') row.pop_back();
        if (!row.empty()) rows.push_back(row);
        row.clear();
        used = 0;
    };
    std::size_t i = 0;
    while (i < clean.size()) {
        if (clean[i] == ' ') {
            if (used > 0 && used + space <= width) {
                row.push_back(' ');
                used += space;
            }
            ++i;
            continue;
        }
        const std::size_t end = UnitEnd(clean, i, keep);
        const std::string_view piece = clean.substr(i, end - i);
        const std::size_t word = Width(piece);
        if (used + word <= width) {
            row.append(piece);
            used += word;
        } else if (word <= width) {
            flush();
            row.append(piece);
            used = word;
        } else {
            for (std::size_t k = 0; k < piece.size();) {  // too long for any line: broken at a character
                const auto [c, n] = CodePoint(piece, k);
                const std::size_t w = Units(c, table.get());
                if (used + w > width) flush();
                row.append(piece.substr(k, n));
                used += w;
                k += n;
            }
        }
        i = end;
    }
    flush();
    std::vector<std::string> pages;
    for (std::size_t r = 0; r < rows.size(); r += lines) {
        std::string page;
        for (std::size_t k = r; k < std::min(rows.size(), r + lines); ++k) {
            if (!page.empty()) page.push_back('\n');
            page += rows[k];
        }
        pages.push_back(std::move(page));
    }
    return pages;
}
}  // namespace

std::vector<std::string> Wrap(std::string_view clean, std::size_t width, std::size_t lines) {
    return WrapKeeping(clean, width, lines, 0);
}

std::vector<std::string> BannerPages(std::string_view clean, std::size_t width) {
    std::vector<std::string> pages = WrapKeeping(clean, width, 1, width);
    if (pages.size() <= 1) return pages;
    const std::size_t mark = Width(kMoreMark) + Width(" ");   // a mark and its space, on each side of a page
    const std::size_t room = width > 2 * mark + kWideWidth + kGuessWidest ? width - 2 * mark : width;
    const std::size_t n = WrapKeeping(clean, room, 1, room).size();
    // The narrowest width that still makes n pages (a greedy wrap needs no fewer pages on a narrower line).
    // Never narrower than what must stay whole (a number with its word), or that would be broken to make it fit.
    std::size_t lo = 1, hi = room;
    for (std::size_t i = clean.find_first_not_of(' '); i < clean.size();) {
        const std::size_t end = UnitEnd(clean, i, room);
        lo = std::max(lo, std::min(Width(clean.substr(i, end - i)), room));
        i = clean.find_first_not_of(' ', end);
    }
    while (lo < hi) {
        const std::size_t mid = lo + (hi - lo) / 2;
        if (WrapKeeping(clean, mid, 1, room).size() <= n) hi = mid;
        else lo = mid + 1;
    }
    pages = WrapKeeping(clean, hi, 1, room);
    for (std::size_t k = 0; k < pages.size(); ++k) {
        if (k > 0) pages[k] = std::string(kMoreMark) + " " + pages[k];
        if (k + 1 < pages.size()) pages[k] += std::string(" ") + kMoreMark;
    }
    return pages;
}

float ChatFeed::Seconds(std::size_t columns) {
    return std::min(6.0f, 3.0f + 0.06f * static_cast<float>(columns));
}

std::string BannerText(const Shown& page) {
    return page.speaker.empty() ? page.text : page.speaker + ": " + page.text;
}

namespace {
// The width left on the banner's line after "speaker: " (a speaker is at most kNameWidth).
std::size_t TextWidth(std::string_view speaker) {
    const std::size_t room = BannerWidth();
    return speaker.empty() ? room : room - std::min(Width(std::string(speaker) + ": "), room);
}
// A dropped line the unread notice counts: chat from others. Our own line ("you: ", lichii/hook/coop_hook.cpp SendChat)
// was typed here, and a notice is never in the chat window (msg-notice-0131: "N new messages" names only lines
// H brings back that the player has not read).
bool Unread(const Shown& page) {
    return !page.notice && page.speaker != "you";
}
}  // namespace

void ChatFeed::Update(const std::vector<ChatIn>& lines, std::uint64_t now_ms, const Take& take) {
    // What is older than this is forgotten below. The hook serves its last few lines at ANY age (CoopChat::Log::Lines,
    // kKeep), so a line past it is never new: taken as new it came again every frame once forgotten, was dropped as
    // stale and counted unread, and "1 new message (H)" never stopped (msg-notice-0131).
    const std::uint64_t keep_from = now_ms > kForgetMs ? (now_ms - kForgetMs) / kSameMs : 0;
    for (const auto& line : lines) {
        const std::uint64_t came = now_ms >= line.age_ms ? now_ms - line.age_ms : 0;
        // Two looks at one line can differ by a frame in age: the step absorbs it, and the step either side is
        // checked too.
        const std::uint64_t step = came / kSameMs;
        // (seen long ago, or from before: never shown, never counted; the step at the edge too, as a look a frame
        // older finds its mark forgotten)
        if (keep_from > 0 && step <= keep_from) continue;
        if (seen_.count({line.text, step}) != 0 || seen_.count({line.text, step + 1}) != 0 ||
            (step > 0 && seen_.count({line.text, step - 1}) != 0)) {
            continue;
        }
        seen_.insert({line.text, step});
        if (!primed_) continue;  // there before co-op's UI was
        if (take && !take(line)) continue;   // (another feed's: seen here too, so never queued twice)
        Queue(line, came);
    }
    primed_ = true;
    // Forget what is past keep_from: such a line is skipped above whenever it comes again.
    for (auto it = seen_.begin(); it != seen_.end();) {
        it = it->second < keep_from ? seen_.erase(it) : std::next(it);
    }
}

void ChatFeed::Again(const std::vector<ChatIn>& lines, std::uint64_t now_ms) {
    // (the replay is what H shows; lines still waiting that it does not bring back are not counted as new: a
    // "N new messages (H)" after H would name lines H never shows, B #185)
    waiting_.clear();
    busy_until_ = 0;
    for (const auto& line : lines) Queue(line, now_ms);
}

void ChatFeed::Queue(const ChatIn& line, std::uint64_t came) {
    {
        std::string speaker, text;
        if (line.notice) {
            text = Clean(line.text, kTextBytes);
        } else {
            const Said said = SplitSpeaker(line.text);
            speaker = CutWidth(Clean(said.speaker, kSpeakerBytes), kNameWidth);
            text = Clean(said.text, kTextBytes);
        }
        // The banner: one line after "speaker: " (kBannerLines); the chat window: three under the name plate.
        const auto pages = talk_ ? TalkPages(text) : BannerPages(text, TextWidth(speaker));
        for (std::size_t k = 0; k < pages.size(); ++k) {
            Shown shown;
            shown.notice = line.notice;
            shown.first = k == 0;
            shown.speaker = speaker;
            shown.text = pages[k];
            shown.colour = line.notice ? 0 : line.colour;
            shown.seconds = talk_ ? TalkSeconds(Columns(shown.text)) : Seconds(Columns(BannerText(shown)));
            shown.came_ms = came;
            waiting_.push_back(std::move(shown));
        }
        // Too many waiting: the oldest line goes, all of it (never half a line).
        while (waiting_.size() > kWaiting) {
            if (waiting_.front().first && Unread(waiting_.front())) ++dropped_;
            waiting_.pop_front();
            while (!waiting_.empty() && !waiting_.front().first) waiting_.pop_front();
        }
    }
}

void ChatFeed::PutBack(Shown line) {
    waiting_.push_front(std::move(line));
    busy_until_ = 0;
}

std::optional<Shown> ChatFeed::Next(std::uint64_t now_ms) {
    if (Busy(now_ms)) return std::nullopt;
    while (!waiting_.empty()) {
        Shown w = std::move(waiting_.front());
        waiting_.pop_front();
        if (w.first && now_ms > w.came_ms + kStaleMs) {
            // Stale before it began: the whole line goes.
            if (Unread(w)) ++dropped_;
            while (!waiting_.empty() && !waiting_.front().first) waiting_.pop_front();
            continue;
        }
        busy_until_ = now_ms + static_cast<std::uint64_t>(w.seconds * 1000.0f);
        return w;
    }
    return std::nullopt;
}

Shown TypingLine(std::string_view speaker, std::string_view typed, bool failed, std::string_view not_sent) {
    Shown s;
    s.speaker = CutWidth(Clean(speaker, kSpeakerBytes), kNameWidth);
    const std::string tail = failed ? "_ " + Clean(not_sent, 64) : "_";   // the caret: the game font's own underscore
    const std::size_t line = TextWidth(s.speaker);
    const std::size_t room = line - std::min(Width(tail), line);
    const std::string text = Clean(typed, kTextBytes);
    std::string shown = text;
    if (Width(text) > room) {
        // The end of what is typed, where the caret is: "..." and as much as fits before it.
        const auto chars = Characters(text);
        std::size_t used = Width("..."), from = chars.size();
        while (from > 0 && used + Width(chars[from - 1].first) <= room) used += Width(chars[--from].first);
        shown = "...";
        for (std::size_t k = from; k < chars.size(); ++k) shown.append(chars[k].first);
    }
    s.text = CutWidth(shown + tail, line);   // (one line: a "(not sent)" longer than the room is cut)
    s.colour = failed ? kFailedColour : 0;
    s.seconds = kTypingSeconds;
    return s;
}

std::uint64_t TextRing::Put(Game& game, std::string_view text) {
    if (base_ == 0) return 0;
    const std::string cut = Clean(text, kSlotText, true);  // already clean text stays as it is
    const std::uint64_t slot = base_ + (next_ % kSlots) * kSlotBytes;
    next_ = (next_ + 1) % kSlots;
    const std::uint64_t at = slot + sizeof(Ref);
    std::string bytes = cut;
    bytes.push_back('\0');
    Ref ref;
    ref.text = at;
    ref.bytes = static_cast<std::uint32_t>(cut.size());
    if (!game.Write(at, bytes.data(), bytes.size()) || !WriteValue(game, slot, ref)) return 0;
    return slot;
}

std::uint64_t TextRing::PutFixed(Game& game, std::size_t index, std::string_view text) {
    if (base_ == 0 || index >= kFixed) return 0;
    const std::string cut = Clean(text, kSlotText, true);
    const std::uint64_t slot = base_ + (kSlots + index) * kSlotBytes;
    std::string bytes = cut;
    bytes.push_back('\0');
    Ref ref;
    ref.text = slot + sizeof(Ref);
    ref.bytes = static_cast<std::uint32_t>(cut.size());
    if (!game.Write(ref.text, bytes.data(), bytes.size()) || !WriteValue(game, slot, ref)) return 0;
    return slot;
}

std::uint64_t PaneTextBox(Game& game, std::uint64_t screen, std::uint64_t pane_name) {
    std::uint64_t inner = 0, box = 0;
    std::uint32_t flags = 0;
    const std::uint64_t layout = ScreenLayout(game, screen);
    if (layout == 0) return 0;
    const auto found = game.Call(game.At(addr::kPaneByName), {layout, game.At(pane_name), 0, 0, 0});
    const std::uint64_t pane = found ? *found : 0;
    // Only a text pane's text box, as the docs have it: *(*(pane+8)+8), checked by the pane's kind.
    if (pane == 0 || !ReadValue(game, pane + addr::kPaneFlags, flags) || ((flags >> 22) & 0xF) != 2 ||
        !ReadValue(game, pane + 8, inner) || inner == 0 || !ReadValue(game, inner + 8, box)) {
        return 0;
    }
    return box;
}

namespace {
std::atomic<bool> g_scene_loading{false};
std::atomic<bool> g_title_up{false};   // (party-hud-crash-c126-6: the title's menu is up)
std::atomic<bool> g_ui_up{false};        // patch 0018's HUD screen ran since the last scene load ended
std::atomic<std::uint64_t> g_down_gen{0};   // PlayUiGeneration: +1 each time the play UI goes down
std::mutex g_running_mutex;
std::vector<std::uint64_t> g_running;   // patch 0018's running screens (empty: none, or not said)
}  // namespace

void SetSceneLoading(bool on) {
    if (on && !g_scene_loading.exchange(true) && !g_title_up.load()) g_down_gen.fetch_add(1);
    g_scene_loading.store(on);
    if (on) g_ui_up.store(false);   // (a load: the play UI is up again only once the HUD screen has run after it)
}
bool SceneLoading() { return g_scene_loading.load(); }

void SetTitleUp(bool up) {
    if (up && !g_title_up.exchange(true) && !g_scene_loading.load()) g_down_gen.fetch_add(1);
    g_title_up.store(up);
    if (up) g_ui_up.store(false);   // (the title: the play UI is up again only once the HUD screen has run after it)
}
bool PlayUiDown() { return g_scene_loading.load() || g_title_up.load(); }
std::uint64_t PlayUiGeneration() { return g_down_gen.load(); }

void SetRunningScreens(std::optional<std::vector<std::uint64_t>> screens, std::optional<bool> hud_runs) {
    {
        std::lock_guard lock(g_running_mutex);
        g_running = screens ? std::move(*screens) : std::vector<std::uint64_t>{};
    }
    if (hud_runs.value_or(false) && !PlayUiDown()) g_ui_up.store(true);
}

bool GameUiUp() { return !PlayUiDown() && g_ui_up.load(); }

bool ScreenLive(std::uint64_t screen) {
    if (screen == 0 || PlayUiDown()) return false;
    if (g_ui_up.load()) return true;
    std::lock_guard lock(g_running_mutex);
    return std::find(g_running.begin(), g_running.end(), screen) != g_running.end();
}

std::uint64_t ScreenLayout(Game& game, std::uint64_t screen) {
    std::uint64_t layout = 0;
    if (!ScreenLive(screen) || !ReadValue(game, screen + addr::kScreenLayout, layout)) return 0;
    return layout;
}

std::uint64_t ScreenByVtable(Game& game, std::uint64_t vtable_offset) {
    if (PlayUiDown()) return 0;   // (nothing is live: ScreenLive)
    const std::uint64_t vtable = game.At(vtable_offset);
    std::uint64_t got = 0, manager = 0, screens = 0;
    std::uint32_t count = 0;
    if (!ReadValue(game, game.At(addr::kUiManagerGot), got) || got == 0 || !ReadValue(game, got, manager) ||
        manager == 0 || !ReadValue(game, manager + addr::kUiCount, count) ||
        !ReadValue(game, manager + addr::kUiScreens, screens) || screens == 0 || count > 512) {
        return 0;
    }
    for (std::uint32_t i = 0; i < count; ++i) {
        std::uint64_t screen = 0, vt = 0;
        if (ReadValue(game, screens + i * 8ull, screen) && screen != 0 && ReadValue(game, screen, vt) && vt == vtable &&
            ScreenLive(screen)) {
            return screen;
        }
    }
    return 0;
}

namespace {
std::atomic<std::uint64_t> g_chat_mark{0};   // guest address of kChatLogMark (SetChatLogMark)

// Whether a layout has the pane named at guest address `name`. Kept per (screen, layout) for the few screens asked
// about (the game's thread asks every frame; a Resident screen keeps its layout).
bool LayoutHas(Game& game, std::uint64_t screen, std::uint64_t layout, std::uint64_t name) {
    struct Seen {
        std::uint64_t screen = 0, layout = 0, name = 0;
        bool has = false;
    };
    thread_local std::array<Seen, 8> seen{};
    thread_local std::size_t next = 0;
    for (const Seen& s : seen) {
        if (s.screen == screen && s.layout == layout && s.name == name && screen != 0) return s.has;
    }
    const auto pane = game.Call(game.At(addr::kPaneByName), {layout, name, 0, 0, 0});
    if (!pane) return false;   // (no answer: not kept)
    seen[next] = {screen, layout, name, *pane != 0};
    next = (next + 1) % seen.size();
    return *pane != 0;
}

// The live screen of the class whose layout has the pane named at guest address `must` and not the one at
// `must_not` (0: not asked).
std::uint64_t FindScreen(Game& game, std::uint64_t vtable_offset, std::uint64_t must, std::uint64_t must_not) {
    if (PlayUiDown()) return 0;
    const std::uint64_t vtable = game.At(vtable_offset);
    std::uint64_t got = 0, manager = 0, screens = 0;
    std::uint32_t count = 0;
    if (!ReadValue(game, game.At(addr::kUiManagerGot), got) || got == 0 || !ReadValue(game, got, manager) ||
        manager == 0 || !ReadValue(game, manager + addr::kUiCount, count) ||
        !ReadValue(game, manager + addr::kUiScreens, screens) || screens == 0 || count > 512) {
        return 0;
    }
    for (std::uint32_t i = 0; i < count; ++i) {
        std::uint64_t screen = 0, vt = 0;
        if (!ReadValue(game, screens + i * 8ull, screen) || screen == 0 || !ReadValue(game, screen, vt) ||
            vt != vtable || !ScreenLive(screen)) {
            continue;
        }
        const std::uint64_t layout = ScreenLayout(game, screen);
        if (layout == 0) continue;
        const auto pane = game.Call(game.At(addr::kPaneByName), {layout, must, 0, 0, 0});
        if (!pane || *pane == 0) continue;
        if (must_not != 0 && LayoutHas(game, screen, layout, must_not)) continue;
        return screen;
    }
    return 0;
}
}  // namespace

void SetChatLogMark(std::uint64_t guest_name) { g_chat_mark.store(guest_name); }

std::uint64_t ChatLogScreen(Game& game) {
    const std::uint64_t mark = g_chat_mark.load();
    return mark == 0 ? 0 : FindScreen(game, addr::kInfoVtable, mark, 0);
}

std::uint64_t ScreenByVtable(Game& game, std::uint64_t vtable_offset, std::uint64_t pane_name) {
    if (PlayUiDown()) return 0;
    const std::uint64_t vtable = game.At(vtable_offset);
    std::uint64_t got = 0, manager = 0, screens = 0;
    std::uint32_t count = 0;
    if (!ReadValue(game, game.At(addr::kUiManagerGot), got) || got == 0 || !ReadValue(game, got, manager) ||
        manager == 0 || !ReadValue(game, manager + addr::kUiCount, count) ||
        !ReadValue(game, manager + addr::kUiScreens, screens) || screens == 0 || count > 512) {
        return 0;
    }
    for (std::uint32_t i = 0; i < count; ++i) {
        std::uint64_t screen = 0, vt = 0;
        if (!ReadValue(game, screens + i * 8ull, screen) || screen == 0 || !ReadValue(game, screen, vt) ||
            vt != vtable || !ScreenLive(screen)) {
            continue;
        }
        const std::uint64_t layout = ScreenLayout(game, screen);
        if (layout == 0) continue;
        const auto pane = game.Call(game.At(addr::kPaneByName), {layout, game.At(pane_name), 0, 0, 0});
        if (pane && *pane != 0) return screen;
    }
    return 0;
}

std::uint64_t ScreenByVtableName(Game& game, std::uint64_t vtable_offset, std::uint64_t guest_name) {
    return guest_name == 0 ? 0 : FindScreen(game, vtable_offset, guest_name, 0);
}

std::uint64_t BannerScreen(Game& game) { return ScreenByVtable(game, addr::kInfoVtable, addr::kNameT_Text_00); }
std::uint64_t TalkScreen(Game& game) {
    return FindScreen(game, addr::kInfoVtable, game.At(addr::kNameT_Message_00), g_chat_mark.load());
}

bool TextTint::Colours(Game& game, const TextRing& ring, const float (&rgba)[8]) {
    const std::uint64_t scratch = ring.Scratch();
    if (scratch == 0 || box_ == 0 || !game.Write(scratch, rgba, sizeof rgba)) return false;
    return game.Call(game.At(addr::kSetColour0), {box_, scratch, 0, 0, 0}).has_value() &&
           game.Call(game.At(addr::kSetColour1), {box_, scratch + 16, 0, 0, 0}).has_value();
}

bool TextTint::Set(Game& game, const TextRing& ring, std::uint64_t screen, std::uint64_t pane_name,
                   std::uint32_t rgb) {
    const std::uint64_t box = PaneTextBox(game, screen, pane_name);
    if (box == 0) return false;
    float now[8] = {};
    if (!game.Read(box + addr::kBoxColour0, now, sizeof now)) return false;
    for (const float v : now) {
        if (!std::isfinite(v) || v < 0.0f || v > 1.0f) return false;  // not colours: not the text box we think
    }
    if (box != box_) {
        box_ = box;
        saved_ = tinted_ = false;
    }
    if (!saved_) {
        std::memcpy(game_, now, sizeof now);
        saved_ = true;
    }
    if (tinted_ && now_ == rgb) return true;
    const float r = static_cast<float>((rgb >> 16) & 0xFF) / 255.0f, g = static_cast<float>((rgb >> 8) & 0xFF) / 255.0f,
                b = static_cast<float>(rgb & 0xFF) / 255.0f;
    // Both colours (the text's top and bottom), each with the game's own alpha.
    const float want[8] = {r, g, b, game_[3], r, g, b, game_[7]};
    if (!Colours(game, ring, want)) return false;
    tinted_ = true;
    now_ = rgb;
    return true;
}

bool TextTint::Restore(Game& game, const TextRing& ring) {
    if (!tinted_ || !saved_) return true;
    if (!Colours(game, ring, game_)) return false;
    tinted_ = false;
    return true;
}

Holds Banner::Holding(Game& game, const TextRing& ring) {
    const std::uint64_t screen = BannerScreen(game);
    if (screen == 0) {
        ours_ = 0;   // (gone: whatever comes next is not ours)
        return Holds::kGames;  // (none: nothing to show on)
    }
    std::int8_t request = 0;
    std::uint8_t state = 0;
    if (!ReadValue(game, screen + addr::kScreenRequest, request) || !ReadValue(game, screen + addr::kScreenState, state)) {
        return Holds::kGames;  // (unreadable: never cover it)
    }
    if (state == 0 && request < 1) {
        // Shut, no open asked: free. Our last text is done: a game that keeps its text in one buffer of its own shows
        // its next banner from the same pointer, and that one is the game's, never ours.
        ours_ = 0;
        return Holds::kNothing;
    }
    // Up, or opening: whose text? Unreadable counts as the game's.
    const std::uint64_t box = PaneTextBox(game, screen, addr::kNameT_Text_00);
    std::uint64_t text = 0;
    if (box == 0 || !ReadValue(game, box + addr::kBoxText, text)) return Holds::kGames;
    return (text != 0 && (ring.Owns(text) || text == ours_)) ? Holds::kOurs : Holds::kGames;
}

namespace {
std::mutex g_stats_mutex;
BannerStats g_stats;                  // (under g_stats_mutex)
std::vector<std::string> g_lines;     // (under g_stats_mutex) TakeBannerLines
std::uint64_t g_line_count = 0;

const char* HoldsWord(Holds h) {
    switch (h) {
    case Holds::kNothing: return "shut";
    case Holds::kOurs: return "ours";
    case Holds::kGames: return "the game's";
    }
    return "?";
}

void AddLine(std::string line) {   // (under g_stats_mutex)
    ++g_line_count;
    if (g_line_count > 300 && g_line_count % 100 != 0) return;
    if (g_lines.size() < 64) g_lines.push_back("coop: native ui: banner: " + std::move(line));
}

// The screen's state and request now (-1, 0 when unreadable).
std::pair<int, int> Look(Game& game, std::uint64_t screen) {
    std::int8_t request = 0;
    std::uint8_t state = 0;
    if (screen == 0 || !ReadValue(game, screen + addr::kScreenRequest, request) ||
        !ReadValue(game, screen + addr::kScreenState, state)) {
        return {-1, 0};
    }
    return {state, request};
}

// revive-bar-0131-2: the game's banner queue, 0 when unreadable (no menu manager or queue yet). The manager holds a
// POINTER to it at addr::kInfoQueue (every game use: 'ldr x0, [manager, #0x520]', a null check, then the queue).
std::uint64_t InfoQueue(Game& game) {
    std::uint64_t manager = 0, queue = 0;
    if (!ReadValue(game, game.At(addr::kMenuManagerAt), manager) || manager == 0 ||
        !ReadValue(game, manager + addr::kInfoQueue, queue)) {
        return 0;
    }
    return queue;
}

// A line of ours is up: its time on the queue's idle clock back to 0, as the game does for a line of its own it
// posts again (f_804d4180), so the queue's idle close (past 180, about 3 s) never shuts it. Never for the game's own.
void HoldIdle(Game& game) {
    const std::uint64_t queue = InfoQueue(game);
    float idle = 0.0f;
    if (queue != 0 && ReadValue(game, queue + addr::kInfoQueueIdle, idle) && idle != 0.0f) {
        WriteValue(game, queue + addr::kInfoQueueIdle, 0.0f);
    }
}

// The game wants the banner for a line of its own: the queue closes ours for it (request -4), or the banner is shut
// and the queue holds a line it is about to show. Then the game wins: ours waits and comes back once it is gone.
bool GameLineWaits(Game& game, int request, bool shut) {
    if (request == addr::kCloseForQueued) return true;
    if (!shut) return false;
    const std::uint64_t queue = InfoQueue(game);
    std::int32_t count = 0;
    return queue != 0 && ReadValue(game, queue + addr::kInfoQueueCount, count) && count > 0;
}
}  // namespace

BannerStats Stats() {
    std::lock_guard lock(g_stats_mutex);
    return g_stats;
}

std::string StatsJson(const BannerStats& s) {
    const auto b = [](bool v) { return v ? "true" : "false"; };
    return std::string("{\"opens\":") + std::to_string(s.opens) + ",\"reopens\":" + std::to_string(s.reopens) +
           ",\"shut_by_game\":" + std::to_string(s.shut_by_game) + ",\"taken_by_game\":" +
           std::to_string(s.taken_by_game) + ",\"put_back\":" + std::to_string(s.put_back) + ",\"sets\":" + std::to_string(s.sets) + ",\"type_resets\":" + std::to_string(s.type_resets) + ",\"state\":" +
           std::to_string(s.state) + ",\"request\":" + std::to_string(s.request) + ",\"holds\":\"" +
           (s.holds == Holds::kOurs ? "ours" : s.holds == Holds::kGames ? "game" : "shut") + "\",\"page\":" +
           b(s.page) + ",\"held\":" + b(s.held) + "}";
}

std::vector<std::string> TakeBannerLines() {
    std::lock_guard lock(g_stats_mutex);
    return std::exchange(g_lines, {});
}

bool Banner::KeptUp(Game& game, std::uint64_t screen) {
    const auto [state, request] = Look(game, screen);
    // Up (1 opening, 2 open) or an open already asked, and no close of ours pending (request below 0): it shows, or
    // is about to. The game's open would play its "open" again, and the Type reset would replay too (BannerStats):
    // it stays as it is, the text set is all.
    const bool up = ((state == 1 || state == addr::kStateOpen) && request >= 0) || (state == 0 && request >= 1);
    if (!up) return false;
    std::lock_guard lock(g_stats_mutex);
    ++g_stats.reopens;
    AddLine("open asked while up (state " + std::to_string(state) + ", request " + std::to_string(request) + ", " +
            (up_ ? "held line" : page_ ? "page" : "new") + "): kept up, not opened again");
    return true;
}

bool Banner::KeepUp(Game& game, std::uint64_t screen, int state, int request, const char* what) {
    {
        std::lock_guard lock(g_stats_mutex);
        ++g_stats.put_back;
        // (its own count: the banner's log is sampled after 300 lines, these are the proof of who closed it)
        static std::uint64_t said = 0;
        if ((said < 50 || said % 100 == 0) && g_lines.size() < 64) {
            g_lines.push_back(std::string("coop: native ui: banner: the game closed the ") + what + " (state " +
                              std::to_string(state) + ", request " + std::to_string(request) +
                              "): put back up at once (open_Direct)");
        }
        ++said;
    }
    closed_ = false;
    return Open(game, screen, addr::kInfoOpenDirect);
}

bool Banner::Raise(Game& game, std::uint64_t screen) {
    {
        std::lock_guard lock(g_stats_mutex);
        ++g_stats.opens;
    }
    closed_ = false;
    return Open(game, screen, addr::kInfoOpenMode);
}

void Banner::Note(Game& game, std::uint64_t screen, Holds holds) {
    const auto [state, request] = Look(game, screen);
    std::lock_guard lock(g_stats_mutex);
    const bool ours_up = page_ || up_;
    if (holds != noted_) {
        if (ours_up && noted_ == Holds::kOurs && holds == Holds::kNothing && !closed_) ++g_stats.shut_by_game;
        if (ours_up && noted_ == Holds::kOurs && holds == Holds::kGames) ++g_stats.taken_by_game;
        AddLine(std::string(HoldsWord(noted_)) + " -> " + HoldsWord(holds) + " (state " + std::to_string(state) +
                ", request " + std::to_string(request) + (up_ ? ", held line" : "") + (page_ ? ", page" : "") +
                (closed_ ? ", our close asked" : "") + ")");
        noted_ = holds;
    }
    g_stats.state = state;
    g_stats.request = request;
    g_stats.holds = holds;
    g_stats.page = page_;
    g_stats.held = up_;
}

bool Banner::Set(Game& game, std::uint64_t screen, std::uint64_t ref, bool opening) {
    {
        std::lock_guard lock(g_stats_mutex);
        ++g_stats.sets;
    }
    // As the game's f_83419b10 puts up a banner of an ordinary kind: its Type animation at its first frame (only
    // kind 0x1d plays it to its end), then T_Text_00. A banner the game showed last as that kind looks ordinary again.
    // Only when it is put up: on a banner of ours that is up the Type is ordinary already, and putting it back at its
    // first frame again made the banner blink at each new text (revive-flicker-0121).
    std::uint64_t type = 0;
    if (opening && ReadValue(game, screen + addr::kInfoType, type) && type != 0) {
        game.Call(game.At(addr::kAnimFirstFrame), {type, 0, 0, 0, 0});
        std::lock_guard lock(g_stats_mutex);
        ++g_stats.type_resets;
    }
    if (!SetPane(game, screen, addr::kNameT_Text_00, ref)) return false;
    Widen(game, screen);   // (owner-top-text-cut-short-0152: ours on the wide line from its first frame)
    // What the text box holds after our set: ours from now on, even when the game keeps a copy of its own.
    const std::uint64_t box = PaneTextBox(game, screen, addr::kNameT_Text_00);
    std::uint64_t text = 0;
    ours_ = box != 0 && ReadValue(game, box + addr::kBoxText, text) ? text : 0;
    return true;
}

namespace {
std::atomic<bool> g_banner_wide{false};
std::uint64_t g_wide_block = 0;   // game memory (the game's malloc, once): kWideNames
// The frame, and the two panes the line is drawn through: T_Text_00 is a child of the capture C_Capture_00 (drawn into a
// texture of that pane's size), which the picture P_Capture_00 shows.
constexpr char kWideNames[] = "W_Bg_00\0C_Capture_00\0P_Capture_00";
constexpr std::array<std::uint64_t, 2> kStripNames{8, 21};   // (C_Capture_00, P_Capture_00 in it)
constexpr float kTextScale = 0.8f;                           // T_Text_00's own scale in the layout
float WideTextWidth(float own) {
    return std::min(own * static_cast<float>(kBannerWideWidth) / static_cast<float>(kBannerWidth), 3840.0f);
}
constexpr float kPicture = 3840.0f;   // the layout's width (3840x2160)

// kWideNames in game memory (g_wide_block), once.
bool WideNames(Game& game) {
    if (g_wide_block != 0) return true;
    const auto block = game.Call(game.At(addr::kMalloc), {64, 0, 0, 0, 0});
    if (!block || *block == 0 || !game.Write(*block, kWideNames, sizeof kWideNames)) return false;
    g_wide_block = *block;
    return true;
}

// What the game's SetSize (f_8154b220) does to `pane`: the size kept at +0x58, then the game's own "size changed"
// (f_8154b260). Not a call of SetSize itself: it takes the width and height in s0 and s1, and a call of ours gives s0
// alone (given a pointer instead, it kept 0 as the width: no banner was ever widened). Read back: false when the game
// did not keep the size.
bool SetSize(Game& game, std::uint64_t pane, float w, float h) {
    const float size[2] = {w, h};
    if (!game.Write(pane + addr::kPaneSizeAt, size, sizeof size)) return false;
    const auto done = game.Call(game.At(addr::kPaneSizeDirty), {pane, 0, 0, 0, 0});
    float back[2] = {-1.0f, -1.0f};
    if (done && game.Read(pane + addr::kPaneSizeAt, back, sizeof back) && back[0] == w && back[1] == h) return true;
    return false;
}
}  // namespace

std::uint64_t BannerFrame(Game& game, std::uint64_t screen) {
    const std::uint64_t layout = ScreenLayout(game, screen);
    if (layout == 0 || !WideNames(game)) return 0;
    return game.Call(game.At(addr::kPaneByName), {layout, g_wide_block, 0, 0, 0}).value_or(0);
}

std::size_t BannerWidth() { return g_banner_wide.load() ? kBannerWideWidth : kBannerWidth; }
void ResetBannerWidth() {
    g_banner_wide = false;
    g_wide_block = 0;
}

bool Banner::FindWide(Game& game, std::uint64_t screen) {
    if (wide_failed_) return false;
    if (screen == wide_screen_) return wide_found_;
    wide_screen_ = screen;
    wide_found_ = widened_ = false;
    wide_ = {};
    const std::uint64_t layout = ScreenLayout(game, screen);
    if (layout == 0) return false;
    const auto text = game.Call(game.At(addr::kPaneByName), {layout, game.At(addr::kNameT_Text_00), 0, 0, 0});
    float t[2] = {};
    // (the text pane first: no game memory taken for a banner whose line has no size of its own)
    if (!text || *text == 0 || !game.Read(*text + addr::kPaneSizeAt, t, sizeof t) || !(t[0] > 100.0f) ||
        !(t[0] < kPicture) || !(t[1] > 0.0f)) {
        g_banner_wide = false;   // (this banner's line: the game's width)
        std::lock_guard lock(g_stats_mutex);
        AddLine("wide line: T_Text_00 not found with a size (the line stays " + std::to_string(kBannerWidth) + ")");
        return false;
    }
    if (!WideNames(game)) {
        g_banner_wide = false;
        return false;
    }
    const auto frame = game.Call(game.At(addr::kPaneByName), {layout, g_wide_block, 0, 0, 0});
    float f[2] = {};
    if (!frame || *frame == 0 || *frame == *text || !game.Read(*frame + addr::kPaneSizeAt, f, sizeof f) ||
        !(f[0] > 100.0f) || !(f[0] < kPicture) || !(f[1] > 0.0f)) {
        g_banner_wide = false;
        std::lock_guard lock(g_stats_mutex);
        AddLine("wide line: W_Bg_00 not found with a size (the line stays " + std::to_string(kBannerWidth) + ")");
        return false;
    }
    // Still at the wide size we set (the same banner object back after a load): its own size is the one seen first.
    const float own_t = (set_w_[0] > 0.0f && t[0] == set_w_[0]) ? own_w_[0] : t[0];
    const float own_f = (set_w_[1] > 0.0f && f[0] == set_w_[1]) ? own_w_[1] : f[0];
    // The strip the line is drawn on, wide enough (stored so by the pack: tools/puppet_pack/banner_wide.py)? The game's own
    // is 1700: a longer line was cut at both ends. Without the room our lines keep the game's width.
    for (const std::uint64_t name : kStripNames) {
        const auto strip = game.Call(game.At(addr::kPaneByName), {layout, g_wide_block + name, 0, 0, 0});
        float s = 0.0f;
        if (strip && *strip != 0 && game.Read(*strip + addr::kPaneSizeAt, &s, sizeof s) &&
            s >= WideTextWidth(own_t) * kTextScale) {
            continue;
        }
        g_banner_wide = false;
        std::lock_guard lock(g_stats_mutex);
        AddLine(std::string("wide line: no room on ") + (kWideNames + name) + " (" + std::to_string(static_cast<int>(s)) +
                " wide; the line stays " + std::to_string(kBannerWidth) + ")");
        return false;
    }
    widened_ = own_t != t[0] || own_f != f[0];   // (so Narrow gives it back for the game's own line)
    wide_[0] = {*text, own_t, t[1]};
    wide_[1] = {*frame, own_f, f[1]};
    own_w_ = {own_t, own_f};
    wide_found_ = true;
    g_banner_wide = true;
    return true;
}

void Banner::Widen(Game& game, std::uint64_t screen) {
    if (!FindWide(game, screen)) return;
    const float text_w = WideTextWidth(wide_[0].w);
    const float frame_w = std::min(wide_[1].w + (text_w - wide_[0].w), 0.95f * kPicture);
    const std::array<float, 2> want{text_w, frame_w};
    set_w_ = want;
    bool changed = false;
    for (std::size_t k = 0; k < wide_.size(); ++k) {
        float now = 0.0f;
        if (game.Read(wide_[k].pane + addr::kPaneSizeAt, &now, sizeof now) && now == want[k]) continue;
        if (!SetSize(game, wide_[k].pane, want[k], wide_[k].h)) {
            widened_ = true;   // (so Narrow gives back both, whatever the game kept)
            Narrow(game);
            wide_failed_ = true;
            wide_found_ = false;
            g_banner_wide = false;
            std::lock_guard lock(g_stats_mutex);
            AddLine(std::string("wide line: SetSize not kept on ") + (k == 0 ? "T_Text_00" : "W_Bg_00") +
                    ": own sizes back, the line stays " + std::to_string(kBannerWidth));
            return;
        }
        changed = true;
    }
    if (changed && !widened_) {
        std::lock_guard lock(g_stats_mutex);
        AddLine("wide line: T_Text_00 " + std::to_string(static_cast<int>(wide_[0].w)) + " -> " +
                std::to_string(static_cast<int>(text_w)) + ", W_Bg_00 " + std::to_string(static_cast<int>(wide_[1].w)) +
                " -> " + std::to_string(static_cast<int>(frame_w)) + " (room " + std::to_string(kBannerWideWidth) + ")");
    }
    widened_ = true;
}

void Banner::Narrow(Game& game) {
    if (!widened_) return;
    widened_ = false;
    for (const auto& p : wide_) {
        if (p.pane == 0) continue;
        if (!SetSize(game, p.pane, p.w, p.h)) {
            const float own[2] = {p.w, p.h};   // (the game did not keep a set: its own size written back as it was)
            game.Write(p.pane + addr::kPaneSizeAt, own, sizeof own);
        }
    }
}

void Banner::Close(Game& game, std::uint64_t screen) {
    std::uint64_t vtable = 0, close = 0;
    if (ReadValue(game, screen, vtable) && vtable != 0 && ReadValue(game, vtable + addr::kSlotClose * 8, close) &&
        close != 0) {
        game.Call(close, {screen, static_cast<std::uint64_t>(-1), 0, 0, 0});
    }
    closed_ = true;
}

bool Banner::Show(Game& game, TextRing& ring, const Shown& page, std::uint64_t now_ms) {
    if (up_) return false;  // the held line has the banner
    const Holds holds = Holding(game, ring);
    if (holds == Holds::kGames) return false;  // the game's own banner (or none): the page waits
    const std::uint64_t screen = BannerScreen(game);
    // revive-bar-0131-2: the game is about to show a line of its own (or closes ours for it): the page waits too.
    if (screen != 0 && GameLineWaits(game, Look(game, screen).second, holds == Holds::kNothing)) return false;
    const std::uint64_t ref = ring.Put(game, BannerText(page));
    // (a page of ours up already, or a banner of ours that shows: only the text changes, typing-blink-0121)
    const bool reopen = !(page_ && holds == Holds::kOurs) && !(screen != 0 && KeptUp(game, screen));
    if (screen == 0 || ref == 0 || !Set(game, screen, ref, reopen)) return false;
    // The speaker's colour on the line; a notice (or a text box not found) the game's own.
    if (page.notice || page.colour == 0 || !tint_.Set(game, ring, screen, addr::kNameT_Text_00, page.colour)) {
        tint_.Restore(game, ring);
    }
    // Up with ours already (open, or opening): only the text changed. Shut: opened, with the game's in animation.
    if (reopen && !Raise(game, screen)) return false;
    page_ = true;
    until_ = now_ms + static_cast<std::uint64_t>(page.seconds * 1000.0f);
    return true;
}

void Banner::End(Game& game, const TextRing& ring) {
    if (!page_) return;
    page_ = false;
    const std::uint64_t screen = BannerScreen(game);
    if (screen != 0 && Holding(game, ring) == Holds::kOurs) Close(game, screen);  // (never the game's own)
    ours_ = 0;
    tint_.Restore(game, ring);
}

namespace {
std::mutex g_held_mutex;
std::optional<std::string> g_held;
std::optional<std::string> g_cue;
std::uint64_t g_cue_until = 0;
}  // namespace

void CueBanner(std::string_view text, std::uint64_t until_ms) {
    std::lock_guard lock(g_held_mutex);
    g_cue = std::string(text);
    g_cue_until = until_ms;
}

void EndCue() {
    std::lock_guard lock(g_held_mutex);
    g_cue.reset();
}

std::optional<std::string> CuedBanner(std::uint64_t now_ms) {
    std::lock_guard lock(g_held_mutex);
    if (g_cue && now_ms >= g_cue_until) g_cue.reset();
    return g_cue;
}

void HoldBanner(std::string_view text) {
    std::lock_guard lock(g_held_mutex);
    g_held = std::string(text);
}

void EndBanner() {
    std::lock_guard lock(g_held_mutex);
    g_held.reset();
}

std::optional<std::string> HeldBanner() {
    std::lock_guard lock(g_held_mutex);
    return g_held;
}

bool Banner::Step(Game& game, TextRing& ring, const std::optional<std::string>& held, std::uint64_t now_ms) {
    ++steps_;   // (row 411: the fixed slots' clock in steps)
    const std::uint64_t screen = BannerScreen(game);
    if (screen == 0) {
        {
            std::lock_guard lock(g_stats_mutex);
            g_stats.state = -1;
            g_stats.page = g_stats.held = false;
        }
        noted_ = Holds::kNothing;
        up_ = page_ = false;   // (no banner now: the title, a load; shown again once it is back)
        wide_screen_ = 0;      // (its panes looked for again on the next banner)
        wide_found_ = widened_ = false;
        shown_.clear();
        return held.has_value();
    }
    Holds holds = Holding(game, ring);
    Note(game, screen, holds);
    // owner-top-text-cut-short-0152: the panes looked for before any line of ours is paged (BannerWidth), wide while
    // ours is up (again if the game set its own size back), their own size for the game's lines and once shut.
    FindWide(game, screen);
    if (holds == Holds::kOurs && (page_ || up_)) Widen(game, screen);
    else if (holds != Holds::kOurs) Narrow(game);
    if (holds != Holds::kOurs && tint_.tinted()) {
        tint_.Restore(game, ring);   // (the game's own banner, or shut: its own colour)
    }
    // revive-bar-0131-2: a page of ours in its time (a chat page, a notice, the typed line Show keeps up) that the game
    // closes, not for a line of its own: back up at once, nothing replayed (before, the typed line came back with its
    // 'open' played again). For a game line it goes (pages are one-shot; the typed line comes back by Show after it).
    if (page_ && !held && !closed_ && now_ms < until_ && holds != Holds::kGames) {
        const auto [state, request] = Look(game, screen);
        const bool shut = holds == Holds::kNothing;
        if (!GameLineWaits(game, request, shut) && (shut || state == addr::kStateClosing || request < 0) &&
            KeepUp(game, screen, state, request, "page")) {
            holds = Holds::kOurs;
        }
    }
    // The root cause of the blinks (revive-bar-0131-2): the game's queue closes ANY open banner after about 3 s idle.
    // While a line of ours is up, its idle clock stays at 0, as the game's own repost does: never for the game's own.
    if (holds == Holds::kOurs && (page_ || up_)) HoldIdle(game);
    if (holds == Holds::kNothing) page_ = false;   // (our page closed by itself)
    if (page_ && !held && now_ms >= until_) End(game, ring);   // the page's time is over
    if (!held) {
        if (up_ && holds == Holds::kOurs) Close(game, screen);   // (closes only a banner of ours: never the game's own)
        if (up_) ours_ = 0;   // (let go: what the banner shows from now on is not the held line's)
        up_ = false;   // (let go: pages may have the banner again)
        shown_.clear();
        return false;
    }
    page_ = false;   // (the held line takes the banner over from a page of ours)
    // One line: what fits the banner; a longer held line ends " ..." on its first page (as a page of BannerPages), never
    // a silent cut.
    const auto pages = BannerPages(Clean(*held, kTextBytes), BannerWidth());
    const std::string text = pages.empty() ? std::string() : pages.front();
    if (holds == Holds::kGames) {
        up_ = false;   // the game's own banner: the held line waits for it, set again once it is gone
        shown_.clear();
        return true;
    }
    // revive-bar-0131: the held line was up and the game closed it (no close of ours: we never close a held line):
    // it was put up again only once shut, with the Type reset and the 'open' played after the game's 'close': the
    // line blinked out and back while a player was helped up (row 381, owner-final3 game-out-A 218710: "ours -> shut
    // (state 0, request 0, held line)" mid-revive). revive-bar-0131-2: that close was the queue's idle close (HoldIdle
    // above stops it at its source).
    bool shut = holds == Holds::kNothing;  // closed (by itself, or never opened) and no open asked
    const auto [state, request] = Look(game, screen);
    if (GameLineWaits(game, request, shut)) {
        // The game wants the banner for a line of its own: it wins, the held line waits (as for kGames above) and is
        // put up again once the game's line is gone. Never fought over (an open of ours now: closed again, -4).
        up_ = false;
        shown_.clear();
        return true;
    }
    // Any other close not ours (none known once the idle close is held off): back up at once, nothing replayed.
    if (up_ && !closed_ && (shut || state == addr::kStateClosing || request < 0)) {
        if (!KeepUp(game, screen, state, request, "held line")) return true;
        shut = false;   // (up again: only its text may change below)
    }
    if (text != shown_ || !up_ || shut) {
        // Up with the held line already: only its text changes (the revive's share, the clock), nothing replayed.
        const bool opening = (!up_ || shut) && !KeptUp(game, screen);   // (shows already: typing-blink-0121)
        // Into the fixed slot the box does NOT show (banner-steady-0121): the game keeps the shown text's pointer and
        // length (game-ui.md Text: +0xf0, +0x124) and lays it out from there, so the text it shows is never rewritten
        // under it. Before, each change rewrote the one shown buffer in place (0.12.0's blank line after each set,
        // revive-flicker-0121: the leading cause; the owner's rc check proves it).
        // give-revive-0130 / row 411: a slot the box showed less than 4 steps AND kFixedReuseMs ago may still be on a
        // picture being drawn (rc9: stalls of 150 to 225 ms): the text waits for a later step (the box keeps showing
        // the last one, unchanged). Only for a banner of ours that is up: a banner put up now shows nothing of ours
        // yet, so the next slot after the one set last is taken then.
        const auto free = fixed_.Free(steps_, now_ms);
        if (!free && up_ && !shut) return true;
        const std::size_t shown = fixed_.shown();
        const std::size_t next = free ? *free : (shown < TextRing::kFixed ? shown + 1 : 0) % TextRing::kFixed;
        const std::uint64_t ref = ring.PutFixed(game, next, text);
        if (ref == 0 || !Set(game, screen, ref, opening)) return true;
        fixed_.Shows(next, steps_, now_ms);   // (only once set: a failed set leaves the box on the slot it shows)
        tint_.Restore(game, ring);   // (the held line in the game's own colour)
        if (opening && !Raise(game, screen)) return true;
        shown_ = text;
        up_ = true;
        // trial-hud-look: a timed line (CueBanner) says in the log when the banner really took it, on every game.
        bool cue = false;
        {
            std::lock_guard lock(g_held_mutex);
            cue = g_cue && *g_cue == *held;
        }
        if (cue) {
            std::lock_guard lock(g_stats_mutex);
            AddLine("timed line shown: " + text);
        }
    }
    return true;
}

// ---------------------------------------------------------------- the chat window (chat-box-340)
float TalkSeconds(std::size_t columns) {
    return std::min(8.0f, 3.0f + 0.06f * static_cast<float>(columns));
}

std::vector<std::string> TalkPages(std::string_view clean) {
    return Wrap(clean, kTalkWidth, kTalkLines);
}

Shown TalkTypingPage(std::string_view speaker, std::string_view typed, bool failed, std::string_view not_sent) {
    Shown s;
    s.speaker = CutWidth(Clean(speaker, kSpeakerBytes), kNameWidth);
    const std::string tail = failed ? "_ " + Clean(not_sent, 64) : "_";   // the caret: the game font's own underscore
    // Every line of what is typed as the window breaks it; the last kTalkLines show (where the caret is).
    const auto lines = Wrap(Clean(typed, kTextBytes) + tail, kTalkWidth, 1);
    const std::size_t from = lines.size() > kTalkLines ? lines.size() - kTalkLines : 0;
    for (std::size_t k = from; k < lines.size(); ++k) {
        if (k > from) s.text.push_back('\n');
        s.text += lines[k];
    }
    s.colour = failed ? kFailedColour : 0;
    s.seconds = kTypingSeconds;
    return s;
}

namespace {
void CloseScreen(Game& game, std::uint64_t screen) {
    std::uint64_t vtable = 0, close = 0;
    if (ReadValue(game, screen, vtable) && vtable != 0 && ReadValue(game, vtable + addr::kSlotClose * 8, close) &&
        close != 0) {
        game.Call(close, {screen, static_cast<std::uint64_t>(-1), 0, 0, 0});
    }
}

// Up (1 opening, 2 open) with no close pending, or an open asked: an open now would replay its "open" (BannerStats).
bool UpOrAsked(Game& game, std::uint64_t screen) {
    const auto [state, request] = Look(game, screen);
    return ((state == 1 || state == addr::kStateOpen) && request >= 0) || (state == 0 && request >= 1);
}
}  // namespace

bool ScreenShows(Game& game, std::uint64_t vtable_offset) {
    const std::uint64_t screen = ScreenByVtable(game, vtable_offset);
    if (screen == 0) return false;
    const auto [state, request] = Look(game, screen);
    return state != 0 || request >= 1;   // (unreadable, -1: counted as showing, never covered)
}

Holds TalkWindow::Holding(Game& game, const TextRing& ring) {
    const std::uint64_t screen = TalkScreen(game);
    if (screen == 0) {
        ours_ = 0;
        return Holds::kGames;   // (none: nothing to show on)
    }
    const auto [state, request] = Look(game, screen);
    if (state < 0) return Holds::kGames;
    if (state == 0 && request < 1) {
        ours_ = 0;
        return Holds::kNothing;
    }
    const std::uint64_t box = PaneTextBox(game, screen, addr::kNameT_Message_00);
    std::uint64_t text = 0;
    if (box == 0 || !ReadValue(game, box + addr::kBoxText, text)) return Holds::kGames;
    return (text != 0 && (ring.Owns(text) || text == ours_)) ? Holds::kOurs : Holds::kGames;
}

bool TalkWindow::Show(Game& game, TextRing& ring, const Shown& page, std::uint64_t now_ms) {
    const Holds holds = Holding(game, ring);
    if (holds == Holds::kGames) return false;
    const std::uint64_t screen = TalkScreen(game);
    if (screen == 0) return false;
    // A page of ours up already (or opening): only the texts change, nothing replayed.
    const bool up = page_ && holds == Holds::kOurs && UpOrAsked(game, screen);
    const std::uint64_t name = ring.Put(game, page.speaker);
    const std::uint64_t text = ring.Put(game, page.text);
    if (name == 0 || text == 0) return false;
    std::uint64_t type = 0;   // (the layout's Type animation, if the screen found one: its ordinary look)
    if (!up && ReadValue(game, screen + addr::kInfoType, type) && type != 0) {
        game.Call(game.At(addr::kAnimFirstFrame), {type, 0, 0, 0, 0});
    }
    if (!SetPane(game, screen, addr::kNameT_Name_00, name) || !SetPane(game, screen, addr::kNameT_Message_00, text)) {
        return false;
    }
    const std::uint64_t box = PaneTextBox(game, screen, addr::kNameT_Message_00);
    std::uint64_t shown = 0;
    ours_ = box != 0 && ReadValue(game, box + addr::kBoxText, shown) ? shown : 0;
    if (page.colour == 0 || !tint_.Set(game, ring, screen, addr::kNameT_Name_00, page.colour)) tint_.Restore(game, ring);
    if (!up && !Open(game, screen, addr::kInfoOpenMode)) return false;
    if (!up) since_ = now_ms;
    page_ = true;
    until_ = now_ms + static_cast<std::uint64_t>(page.seconds * 1000.0f);
    return true;
}

void TalkWindow::End(Game& game, const TextRing& ring) {
    if (!page_) return;
    page_ = false;
    const std::uint64_t screen = TalkScreen(game);
    if (screen != 0 && Holding(game, ring) == Holds::kOurs) CloseScreen(game, screen);   // (never a text not ours)
    ours_ = 0;
    tint_.Restore(game, ring);
}

bool TalkWindow::Step(Game& game, TextRing& ring, std::uint64_t now_ms) {
    if (!page_) return false;
    if (TalkScreen(game) == 0) {   // (gone: the title, a load)
        page_ = false;
        ours_ = 0;
        return false;
    }
    if (Holding(game, ring) != Holds::kOurs) {   // (shut without us, or showing a text not ours)
        page_ = false;
        tint_.Restore(game, ring);
        return false;
    }
    if (now_ms >= until_) {
        End(game, ring);
        return false;
    }
    return true;
}

bool OpenScreen(Game& game, std::uint64_t screen, std::uint64_t mode) { return Open(game, screen, mode); }

void ShutScreen(Game& game, std::uint64_t screen) { CloseScreen(game, screen); }

std::pair<int, int> ScreenLook(Game& game, std::uint64_t screen) { return Look(game, screen); }

}  // namespace CoopNativeUi
