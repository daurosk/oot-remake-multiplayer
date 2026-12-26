// SPDX-License-Identifier: GPL-3.0-or-later
// Chat as the game's own UI (hookshot/src/coop_native_ui.h), against a pretend game: guest memory as a map of bytes
// and a list of the calls made.
#include <doctest/doctest.h>

#include <cstdint>
#include <cstring>
#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "coop_native_ui.h"

namespace ui = CoopNativeUi;

namespace {

constexpr std::uint64_t kMain = 0x80020000;

struct FakeGame final : ui::Game {
    // A pretend game in play: the game's play UI is up (patch 0018's HUD screen ran since the last load), so its
    // listed screens are live (CoopNativeUi::ScreenLive, party-hud-crash-c126).
    FakeGame() {
        CoopNativeUi::SetSceneLoading(false);
        CoopNativeUi::SetRunningScreens(std::vector<std::uint64_t>{}, true);
    }
    std::map<std::uint64_t, std::uint8_t> mem;
    struct Made {
        std::uint64_t function;
        std::array<std::uint64_t, 5> x;
    };
    std::vector<Made> calls;
    std::map<std::uint64_t, std::uint64_t> returns;  // function -> x0
    std::set<std::uint64_t> missing;                 // functions that are not there
    // chat-box-340: the pane lookup (f_8078e2b0) by (layout, name string); empty: `returns` answers every lookup.
    std::map<std::pair<std::uint64_t, std::uint64_t>, std::uint64_t> panes;
    // The text box the game's pane setter writes: it keeps the text's pointer at +0xf0 (f_80459680), or a copy's
    // (copy_to) when a game kept its own.
    std::uint64_t set_box = 0, copy_to = 0;
    bool keep_size = true;   // the pane keeps the size it was given (false: a game that puts another there)

    bool Read(std::uint64_t a, void* out, std::size_t n) override {
        auto* o = static_cast<std::uint8_t*>(out);
        for (std::size_t i = 0; i < n; ++i) {
            const auto it = mem.find(a + i);
            if (it == mem.end()) return false;
            o[i] = it->second;
        }
        return true;
    }
    bool Write(std::uint64_t a, const void* in, std::size_t n) override {
        const auto* p = static_cast<const std::uint8_t*>(in);
        for (std::size_t i = 0; i < n; ++i) mem[a + i] = p[i];
        return true;
    }
    std::optional<std::uint64_t> Call(std::uint64_t f, const std::array<std::uint64_t, 5>& x) override {
        if (missing.count(f) != 0) return std::nullopt;
        calls.push_back({f, x});
        if (f == kMain + ui::addr::kSetPaneText && set_box != 0) {
            std::uint64_t text = copy_to;
            if (text == 0) Read(x[2], &text, sizeof text);   // (the Ref's first word)
            Put<std::uint64_t>(set_box + ui::addr::kBoxText, text);
        }
        if (f == kMain + 0x152b220) {   // (the game's SetSize: w, h in s0, s1, which this call does not give: 0)
            const float size[2] = {};
            Write(x[0] + ui::addr::kPaneSizeAt, size, sizeof size);
        }
        if (f == kMain + ui::addr::kPaneSizeDirty && !keep_size) {
            const float size[2] = {};
            Write(x[0] + ui::addr::kPaneSizeAt, size, sizeof size);
        }
        if (f == kMain + ui::addr::kPaneByName && !panes.empty()) {
            const auto p = panes.find({x[0], x[1]});
            return p != panes.end() ? p->second : 0;
        }
        const auto it = returns.find(f);
        return it != returns.end() ? it->second : 0;
    }
    std::uint64_t Main() const override { return kMain; }
    template <typename T>
    void Put(std::uint64_t a, T v) {
        Write(a, &v, sizeof v);
    }
    template <typename T>
    T Get(std::uint64_t a) {
        T v{};
        REQUIRE(Read(a, &v, sizeof v));
        return v;
    }
    std::string Text(std::uint64_t a) {
        std::string s;
        for (char c; Read(a + s.size(), &c, 1) && c != 0;) s.push_back(c);
        return s;
    }
    std::vector<Made> CallsTo(std::uint64_t f) const {
        std::vector<Made> out;
        for (const auto& c : calls) {
            if (c.function == f) out.push_back(c);
        }
        return out;
    }
};

constexpr std::uint64_t kBlock = 0x90000000;
constexpr std::uint64_t kBanner = 0x93000000;
constexpr std::uint64_t kLayout = 0x94000000;
constexpr std::uint64_t kOther = 0x95000000;  // another screen in the manager's list
constexpr std::uint64_t kManager = 0x96000000;
constexpr std::uint64_t kScreens = 0x97000000;
constexpr std::uint64_t kPane = 0x98000000;
constexpr std::uint64_t kInner = 0x98100000;
constexpr std::uint64_t kBox = 0x98200000;
constexpr std::uint64_t kType = 0x98300000;  // the banner's Type animation
constexpr std::uint64_t kOpen = 0x804d6100, kClose = 0x802f6990;

std::uint64_t At(std::uint64_t main_offset) { return kMain + main_offset; }

// A game with the banner loaded and shut.
struct World {
    FakeGame g;
    ui::TextRing ring;
    World() {
        ring.SetBlock(kBlock);
        g.Put<std::uint64_t>(kBanner + ui::addr::kScreenLayout, kLayout);
        g.Put<std::int8_t>(kBanner + ui::addr::kScreenRequest, 0);
        g.Put<std::uint8_t>(kBanner + ui::addr::kScreenState, 0);
        g.Put<std::uint64_t>(kBanner + ui::addr::kInfoType, kType);
        // The banner, found in the UI manager's list by its vtable (after another screen).
        g.Put<std::uint64_t>(At(ui::addr::kUiManagerGot), kManager - 8);
        g.Put<std::uint64_t>(kManager - 8, kManager);
        g.Put<std::uint32_t>(kManager + ui::addr::kUiCount, 2);
        g.Put<std::uint64_t>(kManager + ui::addr::kUiScreens, kScreens);
        g.Put<std::uint64_t>(kScreens, kOther);
        g.Put<std::uint64_t>(kOther, 0x84c09678);
        g.Put<std::uint64_t>(kScreens + 8, kBanner);
        g.Put<std::uint64_t>(kBanner, At(ui::addr::kInfoVtable));
        g.Put<std::uint64_t>(At(ui::addr::kInfoVtable) + 5 * 8, kOpen);
        g.Put<std::uint64_t>(At(ui::addr::kInfoVtable) + 6 * 8, kClose);
        // T_Text_00: a text pane (kind 2) and its text box with the game's own colours.
        g.returns[At(ui::addr::kPaneByName)] = kPane;
        g.Put<std::uint32_t>(kPane + ui::addr::kPaneFlags, 2u << 22);
        g.Put<std::uint64_t>(kPane + 8, kInner);
        g.Put<std::uint64_t>(kInner + 8, kBox);
        const float game[8] = {1, 1, 1, 1, 0.9f, 0.9f, 0.9f, 1};
        g.Write(kBox + ui::addr::kBoxColour0, game, sizeof game);
        g.set_box = kBox;
        g.Put<std::uint64_t>(kBox + ui::addr::kBoxText, 0);
    }
    ui::Ref RefAt(std::uint64_t a) { return g.Get<ui::Ref>(a); }
    std::string LastText() {
        const auto sets = g.CallsTo(At(ui::addr::kSetPaneText));
        REQUIRE_FALSE(sets.empty());
        return g.Text(RefAt(sets.back().x[2]).text);
    }
    void Up() {  // open, the open taken
        g.Put<std::uint8_t>(kBanner + ui::addr::kScreenState, ui::addr::kStateOpen);
        g.Put<std::int8_t>(kBanner + ui::addr::kScreenRequest, 1);
    }
    void Shut() {
        g.Put<std::uint8_t>(kBanner + ui::addr::kScreenState, 0);
        g.Put<std::int8_t>(kBanner + ui::addr::kScreenRequest, 0);
    }
};

ui::Shown Line(std::string speaker, std::string text, std::uint32_t colour = 0) {
    ui::Shown s;
    s.speaker = std::move(speaker);
    s.text = std::move(text);
    s.seconds = 4.0f;
    s.colour = colour;
    return s;
}

ui::Shown Notice(std::string text) {
    ui::Shown s;
    s.notice = true;
    s.text = std::move(text);
    s.seconds = 4.0f;
    return s;
}

}  // namespace

TEST_CASE("native ui: the game's addresses as checked on the 1.1.1 main (main+ offsets)") {
    CHECK(kMain + ui::addr::kInfoVtable == 0x84c0d7c8);  // what the constructor stores, not slot 2 (0x84c0d7d8)
    CHECK(kMain + ui::addr::kSetPaneText == 0x8045b970);
    CHECK(kMain + ui::addr::kPaneByName == 0x8078e2b0);
    CHECK(kMain + ui::addr::kSetColour0 == 0x8152c740);
    CHECK(kMain + ui::addr::kSetColour1 == 0x8152c810);
    CHECK(kMain + ui::addr::kNameT_Text_00 == 0x83de2306);
    CHECK(kMain + ui::addr::kUiManagerGot == 0x84c9e098);
    CHECK(kMain + ui::addr::kAnimFirstFrame == 0x802f0fe0);
    CHECK(ui::addr::kInfoType == 0x2b0);  // f_80de2490 stores the Type animation there
    CHECK(ui::addr::kMalloc == 0x14c6c90);
}

TEST_CASE("native ui: other players' text never carries a game tag or a control byte") {
    // A colour tag (0x0E, u16 group 0, u16 type 3, u16 size 2, u16 index 1) as it could come: its bytes all go.
    const std::string tag("hi \x0E\x00\x00\x03\x00\x02\x00\x01\x00there", 3 + 9 + 5);
    CHECK(ui::Clean(tag, 100) == "hi there");
    CHECK(ui::Clean(std::string("a\x0E" "b", 3), 100) == "ab");
    CHECK(ui::Clean("tab\there", 100) == "tab here");
    CHECK(ui::Clean("line\nbreak", 100) == "line break");
    CHECK(ui::Clean("line\nbreak", 100, true) == "line\nbreak");
    CHECK(ui::Clean("del\x7f!", 100) == "del!");
    CHECK(ui::Clean("bad \xC3(", 100) == "bad ?(");
    CHECK(ui::Clean("\xE0\x80\x80", 100) == "???");     // overlong
    CHECK(ui::Clean("\xED\xA0\x80", 100) == "???");     // a surrogate
    CHECK(ui::Clean("caf\xC3\xA9 ok", 4) == "caf");     // cut at a whole character
    CHECK(ui::Clean("\xE4\xBD\xA0\xE5\xA5\xBD", 5) == "\xE4\xBD\xA0");
}

TEST_CASE("native ui: a chat line's speaker and text") {
    CHECK(ui::SplitSpeaker("Saria: hello: there").speaker == "Saria");
    CHECK(ui::SplitSpeaker("Saria: hello: there").text == "hello: there");
    CHECK(ui::SplitSpeaker("Mido joined").speaker.empty());
    CHECK(ui::SplitSpeaker(": odd").speaker.empty());
}

TEST_CASE("native ui: columns: Latin 1, Chinese, Japanese and Korean 2") {
    CHECK(ui::Columns("Link") == 4);
    CHECK(ui::Columns("\xE4\xBD\xA0\xE5\xA5\xBD") == 4);           // 你好
    CHECK(ui::Columns("\xEC\x95\x88\xEB\x85\x95") == 4);           // 안녕
    CHECK(ui::Columns("\xD0\x9F\xD1\x80\xD0\xB8") == 3);           // При (Cyrillic: narrow)
    CHECK(ui::Columns("\xEF\xBC\x81") == 2);                        // a full-width !
}

TEST_CASE("native ui: width: the game font's advances, else guesses never narrower than its Latin fonts") {
    ui::ResetFontWidths();
    CHECK(ui::Width("") == 0);
    CHECK(ui::Width("W") == ui::kGuessWidest);   // (1.10 em in Clarimo UD PE DemiBold: the widest Latin letter)
    CHECK(ui::kGuessWidest >= 110);
    CHECK(ui::Width("i") == ui::kGuessNarrow);
    CHECK(ui::Width(" ") == ui::kGuessSpace);
    CHECK(ui::Width("a") == ui::kGuessLower);
    CHECK(ui::Width("A") == ui::kGuessUpper);
    CHECK(ui::Width("m") == ui::kGuessBroad);
    CHECK(ui::Width("t") == ui::kGuessSlim);
    CHECK(ui::Width("\xE4\xBD\xA0\xE5\xA5\xBD") == 2 * ui::kWideWidth);   // 你好: 1 em each
    CHECK(ui::Width("\xC3\xA9") == ui::kGuessWidest);                     // é: no font, the widest guess
    CHECK(ui::Width("\xD0\x9F") == ui::kGuessWidest);                     // П
    // The bar: never wider than the game's own widest banner line (27.3 em), every guess at least the game's.
    CHECK(ui::kBannerWidth <= 2731);
    CHECK(ui::kNameWidth + 300 < ui::kBannerWidth);
}

TEST_CASE("native ui: the form unlock notice fits at most two banner pages, the name first (design-form-unlock-banner)") {
    ui::ResetFontWidths();
    // With the guesses (never narrower than the game's Latin fonts) the longest lines are wider than one page
    // ("Iron Knuckle ..." 3048 > 2600); the game's own font is narrower, so in game it may be one page. Either way
    // BannerPages splits it as every notice: at most two pages, each fits, the enemy's name on the first.
    for (const char* line : {"Iron Knuckle form unlocked! Hold the left stick down to swap.",
                             "Stalchild form unlocked! Child Link can swap to it.",
                             "Stalfos form unlocked! Hold the left stick down to swap."}) {
        CAPTURE(line);
        const auto pages = ui::BannerPages(line, ui::kBannerWidth);
        REQUIRE_FALSE(pages.empty());
        CHECK(pages.size() <= 2);
        for (const auto& p : pages) {
            CHECK(ui::Width(p) <= ui::kBannerWidth);
        }
        const std::string l(line);
        CHECK(pages[0].rfind(l.substr(0, l.find(" form")), 0) == 0);
    }
}

namespace {
// A small OpenType font: 'head' (units per em 1000), 'hhea' (3 advances), 'hmtx' (500, 700, 1234), 'cmap' format 4
// mapping A -> glyph 1 and B -> glyph 2.
std::vector<std::uint8_t> TinyFont() {
    std::vector<std::uint8_t> b(222, 0);
    const auto be = [&](std::size_t at, std::uint32_t v, int n) {
        for (int k = n - 1; k >= 0; --k, v >>= 8) b[at + static_cast<std::size_t>(k)] = static_cast<std::uint8_t>(v);
    };
    be(0, 0x00010000, 4);
    be(4, 4, 2);
    const std::uint32_t tags[4] = {0x68656164u, 0x68686561u, 0x686d7478u, 0x636d6170u};   // head hhea hmtx cmap
    const std::uint32_t offs[4] = {76, 130, 166, 178}, lens[4] = {54, 36, 12, 44};
    for (std::size_t i = 0; i < 4; ++i) {
        be(12 + 16 * i, tags[i], 4);
        be(12 + 16 * i + 8, offs[i], 4);
        be(12 + 16 * i + 12, lens[i], 4);
    }
    be(76 + 18, 1000, 2);    // unitsPerEm
    be(130 + 34, 3, 2);      // numberOfHMetrics
    be(166, 500, 2);
    be(170, 700, 2);
    be(174, 1234, 2);
    be(178 + 2, 1, 2);       // one subtable: platform 3, encoding 1, at +12
    be(178 + 4, 3, 2);
    be(178 + 6, 1, 2);
    be(178 + 8, 12, 4);
    const std::size_t f = 190;
    be(f, 4, 2);
    be(f + 2, 32, 2);
    be(f + 6, 4, 2);         // two segments
    be(f + 14, 0x42, 2);     // ends
    be(f + 16, 0xFFFF, 2);
    be(f + 20, 0x41, 2);     // starts (after the pad)
    be(f + 22, 0xFFFF, 2);
    be(f + 24, 0x10000 - 0x40, 2);   // deltas: A (0x41) -> 1
    be(f + 26, 1, 2);
    return b;
}
}  // namespace

TEST_CASE("native ui: width: the font's own advances (cmap + hmtx), rounded up, bad bytes leave the guesses") {
    const auto w = ui::FontWidths(TinyFont());
    REQUIRE(w.size() == 2);
    CHECK(w[0] == std::pair<std::uint32_t, std::uint16_t>{0x41, 70});
    CHECK(w[1] == std::pair<std::uint32_t, std::uint16_t>{0x42, 124});   // 1.234 em, rounded up
    REQUIRE(ui::SetFontWidths(TinyFont()));
    CHECK(ui::Width("AB") == 194);
    CHECK(ui::Width("AC") == 70 + ui::kGuessUpper);   // C: not in the font, guessed
    CHECK(ui::Width("\xE4\xBD\xA0") == ui::kWideWidth);
    auto cut = TinyFont();
    cut.resize(100);
    CHECK(ui::FontWidths(cut).empty());
    CHECK_FALSE(ui::SetFontWidths(cut));
    CHECK(ui::Width("AB") == 194);   // (a bad file keeps what was read)
    CHECK_FALSE(ui::SetFontWidths({}));
    CHECK(ui::FontWidths(std::vector<std::uint8_t>(64, 0xFF)).empty());
    ui::ResetFontWidths();
    CHECK(ui::Width("A") == ui::kGuessUpper);
}

TEST_CASE("native ui: wrapping fits the game's pane: whole words, pages, nothing lost") {
    ui::ResetFontWidths();
    const auto one = ui::Wrap("hello there", 4400, 2);
    REQUIRE(one.size() == 1);
    CHECK(one[0] == "hello there");
    const auto two = ui::Wrap("aaaa bbbb cccc", 600, 2);   // (aaaa bbbb: 558)
    REQUIRE(two.size() == 1);
    CHECK(two[0] == "aaaa bbbb\ncccc");
    const auto pages = ui::Wrap("aaaa bbbb cccc dddd eeee", 600, 2);
    REQUIRE(pages.size() == 2);
    CHECK(pages[0] == "aaaa bbbb\ncccc dddd");
    CHECK(pages[1] == "eeee");
    // A word longer than a line breaks inside, at a character; every row fits.
    const std::string longword(100, 'x');
    const auto cut = ui::Wrap(longword, 2904, 2);
    std::string joined;
    for (const auto& p : cut) {
        std::size_t from = 0;
        while (from <= p.size()) {
            const auto nl = p.find('\n', from);
            const std::string row = p.substr(from, nl == std::string::npos ? std::string::npos : nl - from);
            CHECK(ui::Width(row) <= 2904);
            joined += row;
            if (nl == std::string::npos) break;
            from = nl + 1;
        }
    }
    CHECK(joined == longword);
    // Chinese: 1 em a character, broken anywhere.
    std::string zh;
    for (int i = 0; i < 30; ++i) zh += "\xE4\xBD\xA0";
    const auto zp = ui::Wrap(zh, 2200, 2);
    REQUIRE(zp.size() == 1);
    const auto nl = zp[0].find('\n');
    REQUIRE(nl != std::string::npos);
    CHECK(ui::Width(zp[0].substr(0, nl)) == 2200);
    CHECK(ui::Width(zp[0].substr(nl + 1)) == 800);
    CHECK(ui::Wrap("", 4400, 2).empty());
    CHECK(ui::Wrap("   ", 4400, 2).empty());
    // The worst line: 200 of the widest letter, each page inside the banner's line (48 columns of W were 48.7 em, past
    // the game's pane), and nothing lost.
    const std::string ws(200, 'W');
    std::string back;
    for (const auto& p : ui::Wrap(ws, ui::kBannerWidth, 1)) {
        CHECK(ui::Width(p) <= ui::kBannerWidth);
        back += p;
    }
    CHECK(back == ws);
}

TEST_CASE("native ui: the feed shows each line once, in banner pages, game-paced, and drops stale ones") {
    ui::ChatFeed f;
    f.Update({{"Saria: old", false, 100, 0}}, 1000);  // there before: not shown again
    CHECK(f.waiting() == 0);
    f.Update({{"Saria: old", false, 150, 0}, {"Saria: hi", false, 0, 0x3070FF}}, 1050);
    f.Update({{"Saria: hi", false, 30, 0x3070FF}}, 1080);  // the same line a frame later
    REQUIRE(f.waiting() == 1);
    auto a = f.Next(1100);
    REQUIRE(a);
    CHECK(a->speaker == "Saria");
    CHECK(a->text == "hi");
    CHECK(ui::BannerText(*a) == "Saria: hi");
    CHECK(a->colour == 0x3070FF);
    CHECK(a->first);
    CHECK(f.Busy(1100));
    CHECK_FALSE(f.Next(1200));
    // A 200-character line (the protocol's most): pages of one banner line, each "Mido: " and what fits after it.
    std::string words;
    for (int i = 0; i < 40; ++i) words += "word ";
    f.Update({{"Mido: " + words, false, 0, 0}}, 20000);
    const std::size_t pages = f.waiting();
    CHECK(pages == 7);  // 40 words after "Mido: ", 6 a page with the "... " marks (hud-fit-0120: 6 pages of 7 before)
    std::uint64_t t = 20000;
    for (std::size_t k = 0; k < pages; ++k) {
        const auto p = f.Next(t);
        REQUIRE(p);
        CHECK(p->speaker == "Mido");
        CHECK(p->first == (k == 0));
        CHECK(p->text.find('\n') == std::string::npos);
        CHECK(ui::Width(ui::BannerText(*p)) <= ui::kBannerWidth);
        CHECK(p->seconds <= 6.0f);
        t += static_cast<std::uint64_t>(p->seconds * 1000.0f) + 1;
    }
    CHECK(t > 20000 + ui::ChatFeed::kStaleMs);  // the line outlasts the stale time: begun, so shown to its end
    // A notice stale before it began: dropped.
    f.Update({{"Ruto joined the game", true, 0, 0x123456}}, 60000);
    CHECK_FALSE(f.Next(2'000'000));
    f.Update({{"Ruto left", true, 0, 0}}, 3'000'000);
    const auto m = f.Next(3'000'000);
    REQUIRE(m);
    CHECK(m->notice);
    CHECK(m->speaker.empty());
    CHECK(m->colour == 0);
    CHECK(ui::BannerText(*m) == "Ruto left");
    // A long line stale before it began: all of its pages go.
    f.Update({{"Mido: " + words, false, 0, 0}, {"Saria: after", false, 0, 0}}, 4'000'000);
    CHECK_FALSE(f.Next(4'000'000 + ui::ChatFeed::kStaleMs + 1));
    CHECK(f.waiting() == 0);
    // Never more than kWaiting wait, and never half a line.
    std::vector<ui::ChatIn> burst;
    for (int i = 0; i < 40; ++i) burst.push_back({"P" + std::to_string(i) + ": x", false, 0, 0});
    burst.push_back({"Mido: " + words, false, 0, 0});
    f.Update(burst, 5'000'000);
    CHECK(f.waiting() <= ui::ChatFeed::kWaiting);
    auto first = f.Next(5'000'000);
    REQUIRE(first);
    CHECK(first->first);
    // A page put back is first again.
    f.PutBack(*first);
    CHECK_FALSE(f.Busy(5'000'000));
    CHECK(f.Next(5'000'000)->speaker == first->speaker);
}

TEST_CASE("native ui: a line the held line says is never a page, every other page stays in order") {
    ui::ChatFeed f;
    f.Update({}, 1000);
    ui::ChatIn down{"You gave up: you watch Saria", true, 0, 0};
    down.held = true;
    const auto take = [](const ui::ChatIn& c) { return !c.held; };   // (as coop_hookshot.cpp's feed)
    f.Update({{"Ruto joined", true, 0, 0}, down, {"Saria revived you", true, 0, 0}}, 2000, take);
    CHECK(f.waiting() == 2);
    CHECK(f.Next(2000)->text == "Ruto joined");
    CHECK(f.Next(9000)->text == "Saria revived you");
    CHECK(f.waiting() == 0);
    f.Update({down}, 2050, take);   // (the hook still serves it: seen, never queued again)
    CHECK(f.waiting() == 0);
}

TEST_CASE("native ui: the typed line: the end that fits the banner line, a caret, (not sent)") {
    const auto t = ui::TypingLine("you", "hello", false);
    CHECK(t.speaker == "you");
    CHECK(t.text == "hello_");
    CHECK(ui::BannerText(t) == "you: hello_");
    CHECK(t.seconds == ui::kTypingSeconds);
    CHECK(t.colour == 0);   // (the caller gives it the speaker's colour)
    const auto failed = ui::TypingLine("you", "hi", true, "(pas envoy\xC3\xA9)");
    CHECK(failed.text == "hi_ (pas envoy\xC3\xA9)");
    CHECK(failed.colour == ui::kFailedColour);   // a send that failed: plain at a glance
    const auto l = ui::TypingLine("you", std::string(200, 'y'), false);
    CHECK(l.text.substr(0, 3) == "...");
    CHECK(l.text.substr(l.text.size() - 2) == "y_");
    CHECK(l.text.find('\n') == std::string::npos);
    // The line full (one more y would not fit), never past it.
    CHECK(ui::Width(ui::BannerText(l)) <= ui::kBannerWidth);
    CHECK(ui::Width(ui::BannerText(l)) + ui::Width("y") > ui::kBannerWidth);
    std::string zh;
    for (int i = 0; i < 20; ++i) zh += "\xE4\xBD\xA0";  // 20 em
    CHECK(ui::TypingLine("you", zh, false).text == zh + "_");
    CHECK(ui::Width(ui::BannerText(ui::TypingLine("you", zh, false))) <= ui::kBannerWidth);
    CHECK(ui::TypingLine("you", std::string("a\x0E" "b", 3), false).text == "ab_");
    // A long name: cut, and the line still fits.
    const auto n = ui::TypingLine(std::string(60, 'N'), std::string(100, 'y'), true);
    CHECK(n.speaker == std::string(10, 'N'));   // (10 x 0.82 em of the 9 a name has)
    CHECK(ui::Width(n.speaker) <= ui::kNameWidth);
    CHECK(ui::Width(ui::BannerText(n)) <= ui::kBannerWidth);
}

TEST_CASE("native ui: texts live in the game's memory, the Ref as the game reads it") {
    FakeGame g;
    ui::TextRing r;
    CHECK(r.Put(g, "x") == 0);  // no block yet
    r.SetBlock(kBlock);
    const auto a = r.Put(g, "hello\nthere");
    REQUIRE(a == kBlock);
    const auto ref = g.Get<ui::Ref>(a);
    CHECK(ref.text == a + sizeof(ui::Ref));
    CHECK(ref.bytes == 11);
    CHECK(ref.end == -1);
    CHECK(g.Text(ref.text) == "hello\nthere");
    CHECK(r.Put(g, "b") == kBlock + ui::TextRing::kSlotBytes);
    CHECK(r.Owns(ref.text));
    CHECK_FALSE(r.Owns(kBlock + ui::TextRing::kBlockBytes));
    CHECK(r.Scratch() == kBlock + ui::TextRing::kSlotBytes * (ui::TextRing::kSlots + ui::TextRing::kFixed));
    for (std::size_t i = 2; i < ui::TextRing::kSlots; ++i) r.Put(g, "z");
    CHECK(r.Put(g, "again") == kBlock);  // round again, long after
}

TEST_CASE("native ui: chat-box-340: the banner and the chat window, two screens of one class, told apart by layout") {
    World w;
    // CoopTalk_00 (the pack's, UISimpleInfoScreen on the talk window's layout) listed BEFORE the banner.
    constexpr std::uint64_t kTalk = 0x99000000, kTalkLayout = 0x99100000;
    w.g.Put<std::uint32_t>(kManager + ui::addr::kUiCount, 3);
    w.g.Put<std::uint64_t>(kScreens + 8, kTalk);
    w.g.Put<std::uint64_t>(kScreens + 16, kBanner);
    w.g.Put<std::uint64_t>(kTalk, At(ui::addr::kInfoVtable));
    w.g.Put<std::uint64_t>(kTalk + ui::addr::kScreenLayout, kTalkLayout);
    w.g.panes[{kLayout, At(ui::addr::kNameT_Text_00)}] = kPane;                 // SimpleInfo_00: T_Text_00
    w.g.panes[{kTalkLayout, At(ui::addr::kNameT_Message_00)}] = kPane + 0x100;  // the talk layout: T_Message_00
    w.g.panes[{kTalkLayout, At(ui::addr::kNameT_Name_00)}] = kPane + 0x200;
    CHECK(ui::ScreenByVtable(w.g, ui::addr::kInfoVtable) == kTalk);   // (the first of the class: why not this)
    CHECK(ui::BannerScreen(w.g) == kBanner);
    CHECK(ui::TalkScreen(w.g) == kTalk);
    // The banner's chat line goes on the banner, never on the chat window.
    ui::Banner b;
    REQUIRE(b.Show(w.g, w.ring, Line("Saria", "hi", 0), 1000));
    for (const auto& c : w.g.CallsTo(At(ui::addr::kSetPaneText))) CHECK(c.x[0] == kLayout);
    for (const auto& c : w.g.CallsTo(kOpen)) CHECK(c.x[0] == kBanner);
    // A pack without the chat window: no talk screen, the banner as before.
    w.g.Put<std::uint32_t>(kManager + ui::addr::kUiCount, 2);
    w.g.Put<std::uint64_t>(kScreens + 8, kBanner);
    CHECK(ui::TalkScreen(w.g) == 0);
    CHECK(ui::BannerScreen(w.g) == kBanner);
}

TEST_CASE("native ui: a chat line on the game's banner, as f_83419b10 puts one up, in the speaker's colour") {
    World w;
    REQUIRE(ui::ScreenByVtable(w.g, ui::addr::kInfoVtable) == kBanner);
    ui::Banner b;
    CHECK(b.Holding(w.g, w.ring) == ui::Holds::kNothing);  // shut, no open asked
    REQUIRE(b.Show(w.g, w.ring, Line("Saria", "hi", 0x30D040), 1000));
    CHECK(b.showing());
    // The ordinary look first: the Type animation at its first frame, as the game does for its own kinds.
    const auto type = w.g.CallsTo(At(ui::addr::kAnimFirstFrame));
    REQUIRE(type.size() == 1);
    CHECK(type[0].x[0] == kType);
    const auto sets = w.g.CallsTo(At(ui::addr::kSetPaneText));
    REQUIRE(sets.size() == 1);
    CHECK(sets[0].x[0] == kLayout);
    CHECK(sets[0].x[1] == 0x83de2306);  // T_Text_00
    CHECK(w.g.Text(w.RefAt(sets[0].x[2]).text) == "Saria: hi");
    const auto opens = w.g.CallsTo(kOpen);
    REQUIRE(opens.size() == 1);
    CHECK(opens[0].x[0] == kBanner);
    CHECK(opens[0].x[1] == ui::addr::kInfoOpenMode);
    // The line in the speaker's colour: both of the text box's colours, the game's alpha kept.
    const auto c0 = w.g.CallsTo(At(ui::addr::kSetColour0));
    const auto c1 = w.g.CallsTo(At(ui::addr::kSetColour1));
    REQUIRE(c0.size() == 1);
    REQUIRE(c1.size() == 1);
    CHECK(c0[0].x[0] == kBox);
    CHECK(c0[0].x[1] == w.ring.Scratch());
    float top[4] = {}, bottom[4] = {};
    REQUIRE(w.g.Read(c0[0].x[1], top, sizeof top));
    REQUIRE(w.g.Read(c1[0].x[1], bottom, sizeof bottom));
    CHECK(top[0] == doctest::Approx(0x30 / 255.0f));
    CHECK(top[1] == doctest::Approx(0xD0 / 255.0f));
    CHECK(top[2] == doctest::Approx(0x40 / 255.0f));
    CHECK(top[3] == doctest::Approx(1.0f));
    CHECK(bottom[1] == doctest::Approx(0xD0 / 255.0f));
    // Up with ours: the next page only changes the text (no opening again); the same colour: no colour call.
    w.Up();
    CHECK(b.Holding(w.g, w.ring) == ui::Holds::kOurs);
    REQUIRE(b.Show(w.g, w.ring, Line("Saria", "again", 0x30D040), 2000));
    CHECK(w.LastText() == "Saria: again");
    CHECK(w.g.CallsTo(kOpen).size() == 1);
    CHECK(w.g.CallsTo(At(ui::addr::kSetColour0)).size() == 1);
    // A notice: the game's own colour back.
    REQUIRE(b.Show(w.g, w.ring, Notice("Ruto joined"), 3000));
    CHECK(w.LastText() == "Ruto joined");
    const auto back = w.g.CallsTo(At(ui::addr::kSetColour1));
    REQUIRE(back.size() == 2);
    REQUIRE(w.g.Read(back[1].x[1], bottom, sizeof bottom));
    CHECK(bottom[0] == doctest::Approx(0.9f));  // the game's own second colour
}

TEST_CASE("native ui: our page closes when its time is over, only while the banner is ours") {
    World w;
    ui::Banner b;
    REQUIRE(b.Show(w.g, w.ring, Line("Saria", "hi", 0x30D040), 1000));  // 4 s
    w.Up();
    CHECK_FALSE(b.Step(w.g, w.ring, std::nullopt, 4999));
    CHECK(w.g.CallsTo(kClose).empty());
    CHECK(b.showing());
    CHECK_FALSE(b.Step(w.g, w.ring, std::nullopt, 5000));
    const auto closes = w.g.CallsTo(kClose);
    REQUIRE(closes.size() == 1);
    CHECK(closes[0].x[0] == kBanner);
    CHECK(closes[0].x[1] == static_cast<std::uint64_t>(-1));
    CHECK_FALSE(b.showing());
    CHECK(w.g.CallsTo(At(ui::addr::kSetColour1)).size() == 2);  // the game's colour back
    CHECK_FALSE(b.Step(w.g, w.ring, std::nullopt, 9000));
    CHECK(w.g.CallsTo(kClose).size() == 1);  // once
    // The next page right after a close (not taken yet): opened again.
    w.g.Put<std::int8_t>(kBanner + ui::addr::kScreenRequest, -1);
    REQUIRE(b.Show(w.g, w.ring, Line("Saria", "more"), 9000));
    CHECK(w.g.CallsTo(kOpen).size() == 2);
    // The game takes the banner over before our time is out: never closed by us, its colour its own.
    w.Up();
    w.g.Put<std::uint64_t>(kBox + ui::addr::kBoxText, 0x88000000);
    CHECK_FALSE(b.Step(w.g, w.ring, std::nullopt, 20000));
    CHECK(w.g.CallsTo(kClose).size() == 1);
    // Closed by the game for a line of its own (its queue holds one, revive-bar-0131-2): not ours any more, not put
    // back. (Any other close in the page's time puts it back: the revive-bar-0131 test.)
    World v;
    ui::Banner c;
    v.g.Put<std::uint64_t>(At(ui::addr::kMenuManagerAt), 0x9B000000);
    v.g.Put<std::uint64_t>(0x9B000000 + ui::addr::kInfoQueue, 0x9C000000);   // (a pointer to the queue)
    REQUIRE(c.Show(v.g, v.ring, Line("Saria", "hi"), 0));
    v.g.Put<std::int32_t>(0x9C000000 + ui::addr::kInfoQueueCount, 1);
    v.Shut();
    CHECK_FALSE(c.Step(v.g, v.ring, std::nullopt, 100));
    CHECK(v.g.CallsTo(kOpen).size() == 1);
    CHECK_FALSE(c.showing());
    c.End(v.g, v.ring);
    CHECK(v.g.CallsTo(kClose).empty());
}

TEST_CASE("native ui: the typed line ends at once when the box closes") {
    World w;
    ui::Banner b;
    REQUIRE(b.Show(w.g, w.ring, ui::TypingLine("you", "hel", false), 0));
    w.Up();
    REQUIRE(b.Show(w.g, w.ring, ui::TypingLine("you", "hello", false), 100));
    CHECK(w.LastText() == "you: hello_");
    CHECK(w.g.CallsTo(kOpen).size() == 1);  // typing: no opening again
    b.End(w.g, w.ring);
    CHECK(w.g.CallsTo(kClose).size() == 1);
    CHECK_FALSE(b.showing());
}

TEST_CASE("native ui: the colour only on a text pane whose box holds colours") {
    World w;
    ui::TextTint t;
    w.g.Put<std::uint32_t>(kPane + ui::addr::kPaneFlags, 1u << 22);  // a picture pane
    CHECK_FALSE(t.Set(w.g, w.ring, kBanner, ui::addr::kNameT_Text_00, 0xFF0000));
    w.g.Put<std::uint32_t>(kPane + ui::addr::kPaneFlags, 2u << 22);
    w.g.Put<float>(kBox + ui::addr::kBoxColour0, 300.0f);  // not a colour: not the box we think
    CHECK_FALSE(t.Set(w.g, w.ring, kBanner, ui::addr::kNameT_Text_00, 0xFF0000));
    CHECK(w.g.CallsTo(At(ui::addr::kSetColour0)).empty());
    // And the line still shows, in the game's colour.
    ui::Banner b;
    CHECK(b.Show(w.g, w.ring, Line("Saria", "hi", 0xFF0000), 0));
    CHECK(w.g.CallsTo(At(ui::addr::kSetColour0)).empty());
}

TEST_CASE("native ui: no banner, or none of this build's: nothing changed") {
    World w;
    w.g.Put<std::uint64_t>(kBanner, 0x84c09678);  // another screen's vtable
    ui::Banner b;
    CHECK(b.Holding(w.g, w.ring) == ui::Holds::kGames);
    CHECK_FALSE(b.Show(w.g, w.ring, Notice("Ruto joined"), 0));
    CHECK(w.g.calls.size() == 0);
    w.g.Put<std::uint32_t>(kManager + ui::addr::kUiCount, 1);  // the banner not loaded
    CHECK_FALSE(b.Show(w.g, w.ring, Notice("Ruto joined"), 0));
    CHECK(b.Step(w.g, w.ring, std::string("You are down"), 0));  // held: waits for a banner
    CHECK(w.g.calls.empty());
}

TEST_CASE("native ui: name tags keep clear of any text on the banner: a held line, a page, the game's own line") {
    World w;
    ui::Banner b;
    b.Step(w.g, w.ring, std::nullopt, 0);
    CHECK_FALSE(b.any_text());   // shut
    REQUIRE(b.Step(w.g, w.ring, std::string("You are down  0:40  Hold A: give up"), 10));
    CHECK_FALSE(b.showing());    // (no page: the held line had no box, so a tag was drawn over it)
    CHECK(b.any_text());
    ui::Banner page;
    World w2;
    REQUIRE(page.Show(w2.g, w2.ring, Notice("Ruto joined"), 0));
    CHECK(page.any_text());
    // The game's own line, with nothing of ours.
    World w3;
    ui::Banner games;
    w3.Up();
    w3.g.Put<std::uint64_t>(kBox + ui::addr::kBoxText, 0x88000000);
    games.Step(w3.g, w3.ring, std::nullopt, 0);
    CHECK(games.any_text());
}

TEST_CASE("native ui: the game's own banner is never covered: a page waits for it") {
    World w;
    ui::Banner b;
    // The game shows its own banner text (a pointer that is not ours).
    w.Up();
    w.g.Put<std::uint64_t>(kBox + ui::addr::kBoxText, 0x88000000);
    CHECK(b.Holding(w.g, w.ring) == ui::Holds::kGames);
    CHECK_FALSE(b.Show(w.g, w.ring, Notice("Ruto joined"), 0));
    CHECK(w.g.CallsTo(At(ui::addr::kSetPaneText)).empty());
    CHECK(w.g.CallsTo(kOpen).empty());
    // Opening (state 0, an open asked) with the game's text: still the game's.
    w.g.Put<std::uint8_t>(kBanner + ui::addr::kScreenState, 0);
    CHECK(b.Holding(w.g, w.ring) == ui::Holds::kGames);
    // Its text box unreadable: counted as the game's.
    w.g.Put<std::uint32_t>(kPane + ui::addr::kPaneFlags, 1u << 22);
    CHECK(b.Holding(w.g, w.ring) == ui::Holds::kGames);
    w.g.Put<std::uint32_t>(kPane + ui::addr::kPaneFlags, 2u << 22);
    // Gone (shut, no open asked): the page goes.
    w.g.Put<std::int8_t>(kBanner + ui::addr::kScreenRequest, 0);
    CHECK(b.Show(w.g, w.ring, Notice("Ruto joined"), 0));
    CHECK(w.g.CallsTo(kOpen).size() == 1);
}

TEST_CASE("native ui: a game that keeps its own copy of our text: ours until the game sets another") {
    World w;
    w.g.copy_to = 0x77000000;  // the text box points at the game's copy, not at our block
    ui::Banner b;
    REQUIRE(b.Show(w.g, w.ring, Notice("Ruto joined"), 0));
    w.Up();
    CHECK(b.Holding(w.g, w.ring) == ui::Holds::kOurs);
    w.g.Put<std::uint64_t>(kBox + ui::addr::kBoxText, 0x88000000);  // the game's own text now
    CHECK(b.Holding(w.g, w.ring) == ui::Holds::kGames);
    CHECK_FALSE(b.Show(w.g, w.ring, Notice("Ruto left"), 0));
}

TEST_CASE("native ui: once our banner is shut or let go, the game's next one from the same buffer is the game's") {
    World w;
    w.g.copy_to = 0x77000000;  // the game shows every banner text from one buffer of its own
    ui::Banner b;
    REQUIRE(b.Show(w.g, w.ring, Notice("Ruto joined"), 0));
    w.Up();
    CHECK(b.Holding(w.g, w.ring) == ui::Holds::kOurs);
    // Our notice ends (shut, no open asked) ...
    w.Shut();
    CHECK(b.Holding(w.g, w.ring) == ui::Holds::kNothing);
    // ... and the game opens its own banner, its text in the same buffer: the game's.
    w.Up();
    CHECK(b.Holding(w.g, w.ring) == ui::Holds::kGames);
    CHECK_FALSE(b.Show(w.g, w.ring, Notice("Ruto left"), 0));

    // The same after a held line is let go: the game's banner from that buffer is never closed by us.
    World v;
    v.g.copy_to = 0x77000000;
    ui::Banner h;
    ui::HoldBanner("You are down  0:05");
    REQUIRE(h.Step(v.g, v.ring, ui::HeldBanner(), 0));
    REQUIRE(h.up());
    v.Up();
    ui::EndBanner();
    CHECK_FALSE(h.Step(v.g, v.ring, ui::HeldBanner(), 0));
    CHECK(v.g.CallsTo(kClose).size() == 1);  // ours: closed
    // The close not taken yet, the game puts its own text up in the same buffer: the game's, never closed again.
    CHECK(h.Holding(v.g, v.ring) == ui::Holds::kGames);
    CHECK_FALSE(h.Step(v.g, v.ring, ui::HeldBanner(), 0));
    CHECK(v.g.CallsTo(kClose).size() == 1);
}

TEST_CASE("native ui: a held banner line stays, changes its text in the other fixed slot, closes when let go") {
    World w;
    ui::Banner b;
    CHECK_FALSE(ui::HeldBanner());
    ui::HoldBanner("You are down  0:32");
    REQUIRE(ui::HeldBanner());
    CHECK(b.Step(w.g, w.ring, ui::HeldBanner(), 0));
    CHECK(b.up());
    CHECK(w.g.CallsTo(kOpen).size() == 1);
    CHECK(w.g.CallsTo(At(ui::addr::kSetPaneText)).size() == 1);
    CHECK(w.g.CallsTo(At(ui::addr::kAnimFirstFrame)).size() == 1);  // the ordinary look, as the game's own
    // Pages wait while it is held.
    CHECK_FALSE(b.Show(w.g, w.ring, Line("Saria", "hi"), 0));
    w.g.Put<std::int8_t>(kBanner + ui::addr::kScreenRequest, 1);  // the open taken
    CHECK(b.Step(w.g, w.ring, ui::HeldBanner(), 100));
    CHECK(w.g.CallsTo(At(ui::addr::kSetPaneText)).size() == 1);  // the same text: nothing set
    ui::HoldBanner("You are down  0:31");
    CHECK(b.Step(w.g, w.ring, ui::HeldBanner(), 1000));
    const auto sets = w.g.CallsTo(At(ui::addr::kSetPaneText));
    REQUIRE(sets.size() == 2);
    // The fixed slots, in turn (banner-steady-0121): the new text in the one the box does not show; the ring does not move.
    CHECK(sets[0].x[2] == kBlock + ui::TextRing::kSlotBytes * ui::TextRing::kSlots);
    CHECK(sets[1].x[2] == kBlock + ui::TextRing::kSlotBytes * (ui::TextRing::kSlots + 1));
    CHECK(w.g.Text(w.RefAt(sets[1].x[2]).text) == "You are down  0:31");
    CHECK(w.g.Text(w.RefAt(sets[0].x[2]).text) == "You are down  0:32");   // the text shown till the set: untouched
    CHECK(w.ring.Put(w.g, "chat") == kBlock);  // the ring's first slot still next
    CHECK(w.g.CallsTo(kOpen).size() == 1);  // up already: not opened again
    CHECK(w.g.CallsTo(At(ui::addr::kAnimFirstFrame)).size() == 1);  // nor its Type put back (revive-flicker-0121)
    // The banner closed by the game (state 0, nothing asked): straight back up with open_Direct, nothing replayed
    // (revive-bar-0131).
    w.g.Put<std::int8_t>(kBanner + ui::addr::kScreenRequest, 0);
    CHECK(b.Step(w.g, w.ring, ui::HeldBanner(), 2000));
    REQUIRE(w.g.CallsTo(kOpen).size() == 2);
    CHECK(w.g.CallsTo(kOpen).back().x[1] == ui::addr::kInfoOpenDirect);
    CHECK(w.g.CallsTo(At(ui::addr::kAnimFirstFrame)).size() == 1);  // its Type as it was
    w.g.Put<std::int8_t>(kBanner + ui::addr::kScreenRequest, 1);
    ui::EndBanner();
    CHECK_FALSE(ui::HeldBanner());
    CHECK_FALSE(b.Step(w.g, w.ring, ui::HeldBanner(), 3000));
    const auto closes = w.g.CallsTo(kClose);
    REQUIRE(closes.size() == 1);
    CHECK(closes[0].x[0] == kBanner);
    CHECK(closes[0].x[1] == static_cast<std::uint64_t>(-1));
    CHECK_FALSE(b.up());
    CHECK_FALSE(b.Step(w.g, w.ring, std::nullopt, 4000));
    CHECK(w.g.CallsTo(kClose).size() == 1);  // once
}

TEST_CASE("native ui: the game closing the held line mid-revive puts it straight back, nothing replayed (revive-bar-0131)") {
    // Row 381 (rc1, owner-final3 game-out-A 218710): mid-revive the game shut the downed player's held line with no
    // close of ours ("ours -> shut (state 0, request 0, held line)"); co-op opened it again only once shut, with the
    // Type at its first frame and the 'open' played after the game's 'close': the line blinked out and back.
    const ui::BannerStats before = ui::Stats();
    (void)ui::TakeBannerLines();
    World w;
    ui::Banner b;
    ui::HoldBanner("Saria is reviving you  0:45  10%");
    REQUIRE(b.Step(w.g, w.ring, ui::HeldBanner(), 0));
    w.Up();
    REQUIRE(b.Step(w.g, w.ring, ui::HeldBanner(), 33));
    REQUIRE(w.g.CallsTo(kOpen).size() == 1);
    const auto opens = [&] { return w.g.CallsTo(kOpen); };
    // 1. A close asked, not ours (request below 0, still open): back at once, the close never plays.
    w.g.Put<std::int8_t>(kBanner + ui::addr::kScreenRequest, -1);
    ui::HoldBanner("Saria is reviving you  0:45  11%");
    CHECK(b.Step(w.g, w.ring, ui::HeldBanner(), 66));
    REQUIRE(opens().size() == 2);
    CHECK(opens().back().x[0] == kBanner);
    CHECK(opens().back().x[1] == ui::addr::kInfoOpenDirect);
    CHECK(w.LastText() == "Saria is reviving you  0:45  11%");   // the text kept current too
    w.Up();
    // 2. Its 'close' playing (state 3): back at once.
    w.g.Put<std::uint8_t>(kBanner + ui::addr::kScreenState, ui::addr::kStateClosing);
    w.g.Put<std::int8_t>(kBanner + ui::addr::kScreenRequest, 0);
    CHECK(b.Step(w.g, w.ring, ui::HeldBanner(), 99));
    REQUIRE(opens().size() == 3);
    CHECK(opens().back().x[1] == ui::addr::kInfoOpenDirect);
    // 3. Shut already (state 0, nothing asked): back at once, the same way.
    w.Shut();
    CHECK(b.Step(w.g, w.ring, ui::HeldBanner(), 132));
    REQUIRE(opens().size() == 4);
    CHECK(opens().back().x[1] == ui::addr::kInfoOpenDirect);
    // The open_Direct asked (state 0, request 3): up, not put back again.
    w.g.Put<std::int8_t>(kBanner + ui::addr::kScreenRequest, static_cast<std::int8_t>(ui::addr::kInfoOpenDirect));
    CHECK(b.Step(w.g, w.ring, ui::HeldBanner(), 165));
    CHECK(opens().size() == 4);
    // Never the 'open' with its Type reset after the first, never a close of ours while held.
    CHECK(w.g.CallsTo(At(ui::addr::kAnimFirstFrame)).size() == 1);
    CHECK(w.g.CallsTo(kClose).empty());
    CHECK(ui::Stats().put_back - before.put_back == 3);
    CHECK(ui::StatsJson(ui::Stats()).find("\"put_back\":") != std::string::npos);
    bool said = false;
    for (const auto& l : ui::TakeBannerLines()) said = said || l.find("the game closed the held line") != std::string::npos;
    CHECK(said);
    // Let go: our own close, and a shut after it is not put back.
    ui::EndBanner();
    w.Up();
    CHECK_FALSE(b.Step(w.g, w.ring, ui::HeldBanner(), 200));
    CHECK(w.g.CallsTo(kClose).size() == 1);
    w.Shut();
    CHECK_FALSE(b.Step(w.g, w.ring, ui::HeldBanner(), 233));
    CHECK(opens().size() == 4);
    // A page of ours the game shuts in its time (the typed line too): back up the same way (revive-bar-0131-2).
    REQUIRE(b.Show(w.g, w.ring, Line("Saria", "hi"), 300));
    w.Up();
    CHECK_FALSE(b.Step(w.g, w.ring, std::nullopt, 333));
    w.Shut();
    CHECK_FALSE(b.Step(w.g, w.ring, std::nullopt, 366));
    REQUIRE(opens().size() == 6);   // the page's own open, then the put back
    CHECK(opens().back().x[1] == ui::addr::kInfoOpenDirect);
    CHECK(b.showing());
    // Past its time: ours ends it, a shut after that is not put back.
    w.Up();
    CHECK_FALSE(b.Step(w.g, w.ring, std::nullopt, 5000));
    CHECK(w.g.CallsTo(kClose).size() == 2);
    w.Shut();
    CHECK_FALSE(b.Step(w.g, w.ring, std::nullopt, 5033));
    CHECK(opens().size() == 6);
}

TEST_CASE("native ui: the game's banner queue never idles a line of ours shut, a game line wins (revive-bar-0131-2)") {
    // The cause of row 381 (main 1.1.1, f_833ce070): while nothing is posted the queue adds each frame's delta to its
    // +0x2c8 while the banner is open and, past 180 (about 3 s), closes the banner, whoever's it is.
    constexpr std::uint64_t kMenu = 0x9B000000, kQueue = 0x9C000000;
    CHECK(kMain + ui::addr::kMenuManagerAt == 0x84e9cfa8);
    World w;
    ui::Banner b;
    // No queue yet (the manager's pointer null): nothing read through it, nothing written.
    w.g.Put<std::uint64_t>(At(ui::addr::kMenuManagerAt), kMenu);
    w.g.Put<std::uint64_t>(kMenu + ui::addr::kInfoQueue, 0);
    {
        ui::Banner n;
        ui::HoldBanner("You are down  0:30");
        REQUIRE(n.Step(w.g, w.ring, ui::HeldBanner(), 0));
        w.Up();
        CHECK(n.Step(w.g, w.ring, ui::HeldBanner(), 33));
        CHECK(w.g.Get<std::uint64_t>(kMenu + ui::addr::kInfoQueue) == 0);
        CHECK(w.g.mem.count(ui::addr::kInfoQueueIdle) == 0);
        ui::EndBanner();
        CHECK_FALSE(n.Step(w.g, w.ring, ui::HeldBanner(), 66));
        w.Shut();
        w.g.calls.clear();
    }
    // The manager holds a POINTER to its queue at +0x520 (every game use: 'ldr x0, [manager, #0x520]').
    w.g.Put<std::uint64_t>(kMenu + ui::addr::kInfoQueue, kQueue);
    w.g.Put<float>(kMenu + ui::addr::kInfoQueue + ui::addr::kInfoQueueIdle, 77.0f);   // manager+0x7e8: not ours
    const std::uint64_t queue = kQueue;
    w.g.Put<std::int32_t>(queue + ui::addr::kInfoQueueCount, 0);
    w.g.Put<float>(queue + ui::addr::kInfoQueueIdle, 0.0f);
    const auto idle = [&] { return w.g.Get<float>(queue + ui::addr::kInfoQueueIdle); };
    const auto opens = [&] { return w.g.CallsTo(kOpen); };
    // The game's own banner up: its idle clock is the game's, never touched.
    w.Up();
    w.g.Put<std::uint64_t>(kBox + ui::addr::kBoxText, 0x84000000);
    w.g.Put<float>(queue + ui::addr::kInfoQueueIdle, 90.0f);
    ui::HoldBanner("Saria is reviving you  0:45  10%");
    CHECK(b.Step(w.g, w.ring, ui::HeldBanner(), 0));
    CHECK(idle() == 90.0f);
    CHECK(opens().empty());
    w.Shut();
    // The held line up: every step its idle clock back to 0 (the game's frames add to it in between), never 180.
    REQUIRE(b.Step(w.g, w.ring, ui::HeldBanner(), 33));
    w.Up();
    for (int frame = 2; frame < 400; ++frame) {
        w.g.Put<float>(queue + ui::addr::kInfoQueueIdle, idle() + 1.0f);   // the game's frame
        REQUIRE(idle() < 180.0f);
        ui::HoldBanner("Saria is reviving you  0:45  " + std::to_string(10 + frame / 10) + "%");
        CHECK(b.Step(w.g, w.ring, ui::HeldBanner(), static_cast<std::uint64_t>(frame) * 33));
        CHECK(idle() == 0.0f);
    }
    CHECK(opens().size() == 1);
    // A game line posted: the queue closes ours for it (-4). The game wins: no put back, no close of ours, the held
    // line waits while the line is queued and while the game's shows, then comes back.
    w.g.Put<std::int32_t>(queue + ui::addr::kInfoQueueCount, 1);
    w.g.Put<std::int8_t>(kBanner + ui::addr::kScreenRequest, static_cast<std::int8_t>(ui::addr::kCloseForQueued));
    CHECK(b.Step(w.g, w.ring, ui::HeldBanner(), 20000));
    w.Shut();
    CHECK(b.Step(w.g, w.ring, ui::HeldBanner(), 20033));
    CHECK(opens().size() == 1);
    CHECK(w.g.CallsTo(kClose).empty());
    CHECK_FALSE(b.up());
    // A page waits for it too.
    CHECK_FALSE(b.Show(w.g, w.ring, Line("Saria", "hi"), 20040));
    // The game's line shows (dequeued): still waits, its clock untouched.
    w.g.Put<std::int32_t>(queue + ui::addr::kInfoQueueCount, 0);
    w.Up();
    w.g.Put<std::uint64_t>(kBox + ui::addr::kBoxText, 0x84000000);
    w.g.Put<float>(queue + ui::addr::kInfoQueueIdle, 50.0f);
    CHECK(b.Step(w.g, w.ring, ui::HeldBanner(), 20066));
    CHECK(opens().size() == 1);
    CHECK(idle() == 50.0f);
    // Gone (its own idle close): the held line up again, with the game's ordinary open.
    w.Shut();
    CHECK(b.Step(w.g, w.ring, ui::HeldBanner(), 26000));
    REQUIRE(opens().size() == 2);
    CHECK(opens().back().x[1] == ui::addr::kInfoOpenMode);
    CHECK(b.up());
    w.Up();
    w.g.Put<float>(queue + ui::addr::kInfoQueueIdle, 7.0f);
    CHECK(b.Step(w.g, w.ring, ui::HeldBanner(), 26033));
    CHECK(idle() == 0.0f);
    ui::EndBanner();
    CHECK_FALSE(b.Step(w.g, w.ring, ui::HeldBanner(), 26066));
    // The typed line (a page Show keeps up): its clock held too.
    w.Shut();
    REQUIRE(b.Show(w.g, w.ring, Line("Saria", "typing_"), 27000));
    w.Up();
    w.g.Put<float>(queue + ui::addr::kInfoQueueIdle, 120.0f);
    CHECK_FALSE(b.Step(w.g, w.ring, std::nullopt, 27033));
    CHECK(idle() == 0.0f);
    // The manager's own field at +0x520 + 0x2c8 never written (2dc3d2399 wrote it: one dereference short).
    CHECK(w.g.Get<float>(kMenu + ui::addr::kInfoQueue + ui::addr::kInfoQueueIdle) == 77.0f);
    CHECK(w.g.Get<std::uint64_t>(kMenu + ui::addr::kInfoQueue) == kQueue);
}

TEST_CASE("native ui: a held line whose text changes every frame never replays the banner (revive-flicker-0121)") {
    // 0.12.0: the downed player's line while revived ('Saria is reviving you  0:45  NN%') changes its share every frame;
    // each change put the banner's Type animation back at its first frame (Banner::Set), and the banner blinked.
    World w;
    ui::Banner b;
    ui::HoldBanner("Saria is reviving you  0:45  0%");
    REQUIRE(b.Step(w.g, w.ring, ui::HeldBanner(), 0));
    w.Up();
    for (int frame = 1; frame <= 100; ++frame) {
        ui::HoldBanner("Saria is reviving you  0:45  " + std::to_string(frame) + "%");
        CHECK(b.Step(w.g, w.ring, ui::HeldBanner(), static_cast<std::uint64_t>(frame) * 33));
    }
    CHECK(w.g.CallsTo(kOpen).size() == 1);
    CHECK(w.g.CallsTo(At(ui::addr::kAnimFirstFrame)).size() == 1);   // once, when it was put up
    CHECK(w.g.CallsTo(kClose).empty());
    CHECK(w.g.CallsTo(At(ui::addr::kSetPaneText)).size() == 101);    // the text kept current, every frame
    CHECK(w.LastText() == "Saria is reviving you  0:45  100%");
    // The reviver's line ('Reviving Saria'), the downed clock, spectating's next player: the same held path.
    ui::HoldBanner("Reviving Saria  0:45  50%");
    CHECK(b.Step(w.g, w.ring, ui::HeldBanner(), 4000));
    CHECK(w.g.CallsTo(At(ui::addr::kAnimFirstFrame)).size() == 1);
    ui::EndBanner();
}

TEST_CASE("native ui: a held line's next text never rewrites the text the box shows (banner-steady-0121)") {
    // 0.12.0 and 53d40ab3e: every change of the held line rewrote the ONE fixed buffer the text box points at (it keeps
    // the pointer and the length, game-ui.md Text) in place, then set it; the line was blank after each set.
    World w;
    ui::Banner b;
    ui::HoldBanner("Saria is reviving you  0:45  0%");
    REQUIRE(b.Step(w.g, w.ring, ui::HeldBanner(), 0));
    w.Up();
    for (int frame = 1; frame <= 9; ++frame) {
        const auto before = w.g.CallsTo(At(ui::addr::kSetPaneText));
        REQUIRE_FALSE(before.empty());
        const std::uint64_t shown = before.back().x[2];
        const std::string shown_text = w.g.Text(w.RefAt(shown).text);
        ui::HoldBanner("Saria is reviving you  0:45  " + std::to_string(frame) + "%");
        REQUIRE(b.Step(w.g, w.ring, ui::HeldBanner(), static_cast<std::uint64_t>(frame) * 33));
        const auto after = w.g.CallsTo(At(ui::addr::kSetPaneText));
        REQUIRE(after.size() == before.size() + 1);
        CHECK(after.back().x[2] != shown);                          // another slot
        CHECK(w.g.Text(w.RefAt(shown).text) == shown_text);         // the shown one untouched until the set
        CHECK(w.ring.Owns(after.back().x[2]));                      // still ours (Holding)
    }
    CHECK(b.Holding(w.g, w.ring) == ui::Holds::kOurs);
    // Never round the ring: the chat's next slot is still the ring's first.
    CHECK(w.ring.Put(w.g, "chat") == kBlock);
    ui::EndBanner();
}

TEST_CASE("native ui: a held line changing every frame never rewrites a slot shown within kFixedReuseMs (give-revive-0130)") {
    // rc17s: with two fixed slots the revive's share ('Saria is reviving you  0:45  NN%', a new text each frame) went
    // back into the slot the box showed one frame before, while the picture of that frame (drawn 1 to 3 frames after
    // the game's step, from the pointer the box keeps) could still read it: the line blinked while being helped up.
    for (const std::uint64_t frame_ms : {std::uint64_t{33}, std::uint64_t{16}, std::uint64_t{7}}) {
        CAPTURE(frame_ms);
        World w;
        ui::Banner b;
        ui::HoldBanner("Saria is reviving you  0:45  0%");
        REQUIRE(b.Step(w.g, w.ring, ui::HeldBanner(), 1000));
        w.Up();
        std::map<std::uint64_t, std::uint64_t> set_ms;        // slot -> when it was set last
        std::map<std::uint64_t, std::uint64_t> left_box_ms;   // slot -> when the box stopped showing it
        std::uint64_t shown = w.g.CallsTo(At(ui::addr::kSetPaneText)).back().x[2];
        std::size_t sets = 1;
        std::uint64_t now = 1000;
        set_ms[shown] = now;
        for (int frame = 1; frame <= 150; ++frame) {
            now += frame_ms;
            ui::HoldBanner("Saria is reviving you  0:45  " + std::to_string(frame) + "%");
            REQUIRE(b.Step(w.g, w.ring, ui::HeldBanner(), now));
            const auto calls = w.g.CallsTo(At(ui::addr::kSetPaneText));
            if (calls.size() == sets) {
                CHECK(w.g.Text(w.RefAt(shown).text) == w.LastText());   // waited: the box's text untouched
                continue;
            }
            REQUIRE(calls.size() == sets + 1);
            sets = calls.size();
            const std::uint64_t slot = calls.back().x[2];
            CHECK(slot != shown);
            CHECK(w.ring.Owns(slot));
            if (const auto it = set_ms.find(slot); it != set_ms.end()) {
                // set again only kFixedReuseMs after the box stopped showing it: never while a picture 3 frames of
                // 33 ms behind the box could still be drawing it
                CHECK(now >= left_box_ms.at(slot) + ui::TextRing::kFixedReuseMs);
                CHECK(ui::TextRing::kFixedReuseMs >= 100);
            }
            set_ms[slot] = now;
            left_box_ms[shown] = now;
            shown = slot;
        }
        // The line still follows: at 30 fps every frame's text is set; faster, at least one every 2 * (kFixedReuseMs /
        // (kFixed - 1) + a frame), about 45 ms at 144 fps.
        const std::uint64_t pace = ui::TextRing::kFixedReuseMs / (ui::TextRing::kFixed - 1) + 1;
        CHECK(sets * 2 * (pace + frame_ms) >= 150 * frame_ms);
        if (frame_ms == 33) CHECK(sets == 151);
        ui::HoldBanner("Saria is reviving you  0:45  100%");
        for (int k = 0; k < 40 && w.LastText() != "Saria is reviving you  0:45  100%"; ++k) {
            now += frame_ms;
            REQUIRE(b.Step(w.g, w.ring, ui::HeldBanner(), now));
        }
        CHECK(w.LastText() == "Saria is reviving you  0:45  100%");
        CHECK(w.g.CallsTo(kOpen).size() == 1);   // never opened again meanwhile
        CHECK(w.ring.Put(w.g, "chat") == kBlock);   // the ring untouched
        ui::EndBanner();
    }
}

TEST_CASE("native ui: a page of ours up already: the next page changes only the text (revive-flicker-0121)") {
    World w;
    ui::Banner b;
    REQUIRE(b.Show(w.g, w.ring, Line("Saria", "one"), 0));
    w.Up();
    REQUIRE(b.Show(w.g, w.ring, Line("Saria", "two"), 100));
    CHECK(w.g.CallsTo(kOpen).size() == 1);
    CHECK(w.g.CallsTo(At(ui::addr::kAnimFirstFrame)).size() == 1);
    CHECK(w.g.CallsTo(At(ui::addr::kSetPaneText)).size() == 2);
}

TEST_CASE("native ui: the held line takes the banner from a page of ours, in the game's own colour") {
    World w;
    ui::Banner b;
    REQUIRE(b.Show(w.g, w.ring, Line("Saria", "hi", 0x30D040), 0));
    w.Up();
    ui::HoldBanner("You are down  0:45");
    CHECK(b.Step(w.g, w.ring, ui::HeldBanner(), 100));
    CHECK(b.up());
    CHECK_FALSE(b.showing());
    CHECK(w.LastText() == "You are down  0:45");
    // typing-blink-0121: the page's banner is up: the held line only sets its text. (Before: opened again, and the
    // game's open on a banner that shows plays its "open" animation from the start: the banner went out and in.)
    CHECK(w.g.CallsTo(kOpen).size() == 1);
    CHECK(w.g.CallsTo(At(ui::addr::kSetColour1)).size() == 2);  // the game's colour back
    CHECK(b.Step(w.g, w.ring, ui::HeldBanner(), 60000));  // the page's time long over: the held line is not closed
    CHECK(w.g.CallsTo(kClose).empty());
    ui::EndBanner();
}

TEST_CASE("native ui: the held line waits for the game's own banner, and never closes it") {
    World w;
    ui::Banner b;
    w.Up();
    w.g.Put<std::uint64_t>(kBox + ui::addr::kBoxText, 0x88000000);  // the game's own banner text
    ui::HoldBanner("You are down  0:20");
    CHECK(b.Step(w.g, w.ring, ui::HeldBanner(), 0));  // held (pages wait) ...
    CHECK_FALSE(b.up());                               // ... but not shown
    CHECK(w.g.CallsTo(At(ui::addr::kSetPaneText)).empty());
    CHECK(w.g.CallsTo(kOpen).empty());
    // The game's banner gone: the held line shows.
    w.Shut();
    CHECK(b.Step(w.g, w.ring, ui::HeldBanner(), 0));
    CHECK(b.up());
    CHECK(w.g.CallsTo(kOpen).size() == 1);
    // The game takes the banner over, then the line is let go: the game's banner stays.
    w.Up();
    w.g.Put<std::uint64_t>(kBox + ui::addr::kBoxText, 0x88000000);
    ui::EndBanner();
    CHECK_FALSE(b.Step(w.g, w.ring, ui::HeldBanner(), 0));
    CHECK(w.g.CallsTo(kClose).empty());
    CHECK_FALSE(b.up());  // (pages are free to wait for it again)
}

// hud-fit-0120 (gate-hud shot of 2f734963a, B: the banner showed a page of only "things changed)"): a long line's
// pages are about the same width, each but the last ends " ..." and each but the first starts "... ", none wider than
// the banner, and the words are all there in order.
TEST_CASE("native ui: banner pages are balanced and marked as going on") {
    ui::ResetFontWidths();
    const std::string notice = "A loaded a save - the group follows it (26 items, 2 songs, 1 maps and compasses, "
                               "1 heart containers, 1 tokens, 5 other things changed)";
    const auto pages = ui::BannerPages(notice, ui::kBannerWidth);
    REQUIRE(pages.size() >= 2);
    CHECK(pages.size() == ui::Wrap(notice, ui::kBannerWidth - 2 * (ui::Width("...") + ui::Width(" ")), 1).size());
    std::string back;
    std::size_t narrowest = ui::kBannerWidth, widest = 0;
    for (std::size_t k = 0; k < pages.size(); ++k) {
        CAPTURE(pages[k]);
        CHECK(ui::Width(pages[k]) <= ui::kBannerWidth);
        std::string body = pages[k];
        if (k > 0) {
            REQUIRE(body.rfind("... ", 0) == 0);
            body = body.substr(4);
        }
        if (k + 1 < pages.size()) {
            REQUIRE(body.size() > 4);
            CHECK(body.substr(body.size() - 4) == " ...");
            body.resize(body.size() - 4);
        }
        back += (back.empty() ? "" : " ") + body;
        narrowest = std::min(narrowest, ui::Width(body));
        widest = std::max(widest, ui::Width(body));
    }
    CHECK(back == notice);
    CHECK(narrowest * 2 >= widest);   // no page a short tail of the line ("things changed)" alone)
    CHECK(pages.back() != "... things changed)");
    // A line that fits: one page, unmarked.
    CHECK(ui::BannerPages("Ruto joined", ui::kBannerWidth) == std::vector<std::string>{"Ruto joined"});
    CHECK(ui::BannerPages("", ui::kBannerWidth).empty());
    // One word longer than any page: still every page fits.
    for (const auto& p : ui::BannerPages(std::string(300, 'W'), ui::kBannerWidth)) CHECK(ui::Width(p) <= ui::kBannerWidth);
}

// owner-top-text-cut-short-0152 (owner, v0.15.1: "Wolf got the Deku Nuts, the ..."; "The text should go across the
// screen"): while a line of ours is up the banner's own T_Text_00 and W_Bg_00 are widened by the game's SetSize, and
// a line of ours has kBannerWideWidth; the game's own line gets their own sizes back; a game that does not keep the
// size: both back and the line stays kBannerWidth.
TEST_CASE("native ui: a line of ours goes across the screen on the widened banner, the game's own line is not widened") {
    ui::ResetFontWidths();
    ui::ResetBannerWidth();
    for (const bool keeps : {true, false}) {
        CAPTURE(keeps);
        ui::ResetBannerWidth();
        World w;
        w.g.keep_size = keeps;
        constexpr std::uint64_t kFrame = 0x98400000, kNames = 0x9a000000;
        w.g.returns[At(ui::addr::kMalloc)] = kNames;
        w.g.panes[{kLayout, At(ui::addr::kNameT_Text_00)}] = kPane;
        w.g.panes[{kLayout, kNames}] = kFrame;
        const float text[2] = {2100.0f, 86.0f}, frame[2] = {1880.0f, 136.0f};
        w.g.Write(kPane + ui::addr::kPaneSizeAt, text, sizeof text);
        w.g.Write(kFrame + ui::addr::kPaneSizeAt, frame, sizeof frame);
        constexpr std::uint64_t kCapture = 0x98500000, kStrip = 0x98600000;
        w.g.panes[{kLayout, kNames + 8}] = kCapture;
        w.g.panes[{kLayout, kNames + 21}] = kStrip;
        for (const std::uint64_t pane : {kCapture, kStrip}) w.g.Put<float>(pane + ui::addr::kPaneSizeAt, 2606.0f);
        CHECK(ui::BannerWidth() == ui::kBannerWidth);
        ui::Banner b;
        CHECK_FALSE(b.Step(w.g, w.ring, std::nullopt, 0));   // (shut: the panes looked for, nothing widened)
        CHECK(w.g.Text(kNames) == "W_Bg_00");
        CHECK(w.g.Text(kNames + 8) == "C_Capture_00");
        CHECK(w.g.Text(kNames + 21) == "P_Capture_00");
        CHECK(w.g.Get<float>(kPane + ui::addr::kPaneSizeAt) == 2100.0f);
        CHECK(ui::BannerWidth() == ui::kBannerWideWidth);
        // The owner's line: one page on the wide line (it was two at kBannerWidth, the first ending "the ...").
        const std::string line = "Wolf got the Deku Nuts, the Deku Sticks - you got them too!";
        CHECK(ui::BannerPages(line, ui::kBannerWideWidth).size() == 1);
        REQUIRE(b.Show(w.g, w.ring, Line("", line, 0), 1000));
        if (keeps) {
            CHECK(ui::BannerWidth() == ui::kBannerWideWidth);
            const float tw = w.g.Get<float>(kPane + ui::addr::kPaneSizeAt);
            CHECK(tw == doctest::Approx(2100.0f * 4000.0f / 2600.0f));
            CHECK(tw <= 3840.0f);
            CHECK(w.g.Get<float>(kFrame + ui::addr::kPaneSizeAt) == doctest::Approx(1880.0f + tw - 2100.0f));
            CHECK(w.g.Get<float>(kFrame + ui::addr::kPaneSizeAt) <= 0.95f * 3840.0f);
            CHECK(w.g.Get<float>(kFrame + ui::addr::kPaneSizeAt + 4) == 136.0f);   // (the height its own)
            // The game told of both, once each.
            const auto told = w.g.CallsTo(At(ui::addr::kPaneSizeDirty));
            REQUIRE(told.size() == 2);
            CHECK(told[0].x[0] == kPane);
            CHECK(told[1].x[0] == kFrame);
            // A load while ours is wide (no banner screen), then the same banner object back: the panes still at our
            // wide size are not taken as their own (review on top): the game's own line still gets 2100 / 1880 back.
            const auto vt = w.g.Get<std::uint64_t>(kBanner);
            w.g.Put<std::uint64_t>(kBanner, 0);
            b.Step(w.g, w.ring, std::nullopt, 1050);
            w.g.Put<std::uint64_t>(kBanner, vt);
            // The game's own line takes the banner: its own sizes back.
            w.g.Put<std::uint64_t>(kBox + ui::addr::kBoxText, 0x12345678);
            b.Step(w.g, w.ring, std::nullopt, 1100);
            CHECK(w.g.Get<float>(kPane + ui::addr::kPaneSizeAt) == 2100.0f);
            CHECK(w.g.Get<float>(kFrame + ui::addr::kPaneSizeAt) == 1880.0f);
            CHECK(w.g.CallsTo(At(ui::addr::kPaneSizeDirty)).size() == 4);   // (told of these too)
        } else {
            // Not kept: both their own size, and the line stays the game's width from now on.
            CHECK(ui::BannerWidth() == ui::kBannerWidth);
            CHECK(w.g.Get<float>(kPane + ui::addr::kPaneSizeAt) == 2100.0f);
            CHECK(w.g.Get<float>(kFrame + ui::addr::kPaneSizeAt) == 1880.0f);
        }
    }
    ui::ResetBannerWidth();
}

// The name tags keep out of the banner by its frame: T_Text_00 lies in the capture at the layout's middle, so its place
// is not the banner's (a tag showed behind the line, seen in the game 2026-12-23). Found before any line of ours too.
TEST_CASE("native ui: the banner's place is its frame's, never its text pane's") {
    ui::ResetBannerWidth();
    World w;
    constexpr std::uint64_t kFrame = 0x98400000, kNames = 0x9a000000;
    w.g.returns[At(ui::addr::kMalloc)] = kNames;
    w.g.panes[{kLayout, At(ui::addr::kNameT_Text_00)}] = kPane;
    w.g.panes[{kLayout, kNames}] = kFrame;
    CHECK(ui::BannerFrame(w.g, ui::BannerScreen(w.g)) == kFrame);
    CHECK(w.g.Text(kNames) == "W_Bg_00");
    CHECK(ui::BannerFrame(w.g, ui::BannerScreen(w.g)) == kFrame);
    CHECK(w.g.CallsTo(At(ui::addr::kMalloc)).size() == 1);   // (the names once)
    CHECK(ui::BannerFrame(w.g, 0) == 0);
    ui::ResetBannerWidth();
}

// The banner's line is drawn through C_Capture_00 and P_Capture_00: at the game's own 1700 (no pack, an older one) a wide
// line was cut at both ends (seen in the game 2026-12-23), so nothing is widened and a line keeps the game's width.
TEST_CASE("native ui: the banner is not widened when the strip its line is drawn on has no room") {
    for (const float strip : {1700.0f, 2606.0f}) {   // (C_Capture_00; P_Capture_00 at the game's own in both)
        CAPTURE(strip);
        ui::ResetBannerWidth();
        World w;
        constexpr std::uint64_t kFrame = 0x98400000, kNames = 0x9a000000, kCapture = 0x98500000, kStrip = 0x98600000;
        w.g.returns[At(ui::addr::kMalloc)] = kNames;
        w.g.panes[{kLayout, At(ui::addr::kNameT_Text_00)}] = kPane;
        w.g.panes[{kLayout, kNames}] = kFrame;
        w.g.panes[{kLayout, kNames + 8}] = kCapture;
        w.g.panes[{kLayout, kNames + 21}] = kStrip;
        const float text[2] = {2100.0f, 86.0f}, frame[2] = {1880.0f, 136.0f};
        w.g.Write(kPane + ui::addr::kPaneSizeAt, text, sizeof text);
        w.g.Write(kFrame + ui::addr::kPaneSizeAt, frame, sizeof frame);
        w.g.Put<float>(kCapture + ui::addr::kPaneSizeAt, strip);
        w.g.Put<float>(kStrip + ui::addr::kPaneSizeAt, 1700.0f);
        ui::Banner b;
        CHECK_FALSE(b.Step(w.g, w.ring, std::nullopt, 0));
        REQUIRE(b.Show(w.g, w.ring, Line("", "Wolf got the Deku Nuts", 0), 1000));
        CHECK(ui::BannerWidth() == ui::kBannerWidth);
        CHECK(w.g.Get<float>(kPane + ui::addr::kPaneSizeAt) == 2100.0f);
        CHECK(w.g.Get<float>(kFrame + ui::addr::kPaneSizeAt) == 1880.0f);
        CHECK(w.g.CallsTo(At(ui::addr::kPaneSizeDirty)).empty());
    }
    ui::ResetBannerWidth();
}

// typing-blink-0121 (owner, v0.12.0: "when typing the typing indicator blinks in and out"). The game's open (slot 5)
// with mode 2 plays the banner's "open" animation from the start even on a banner that shows (f_802f1380 -> slot 70
// f_80795d20 -> f_802f62e0 "open", state 1): Banner never asks it of a banner that is up or opening, whatever asks.
TEST_CASE("native ui: a banner that is up is never opened again: the typed line, a page, the held line") {
    const ui::BannerStats before = ui::Stats();
    World w;
    ui::Banner b;
    REQUIRE(b.Show(w.g, w.ring, ui::TypingLine("you", "h", false), 0));
    CHECK(w.g.CallsTo(kOpen).size() == 1);
    // The game took the open: opening (state 1, request back to 0, as f_802f1380 leaves them), then open (state 2).
    w.g.Put<std::uint8_t>(kBanner + ui::addr::kScreenState, 1);
    w.g.Put<std::int8_t>(kBanner + ui::addr::kScreenRequest, 0);
    CHECK_FALSE(b.Step(w.g, w.ring, std::nullopt, 10));
    REQUIRE(b.Show(w.g, w.ring, ui::TypingLine("you", "he", false), 20));
    w.g.Put<std::uint8_t>(kBanner + ui::addr::kScreenState, ui::addr::kStateOpen);
    std::string typed = "he";
    for (int i = 0; i < 40; ++i) {   // a line typed, a step between each key
        typed += 'y';
        CHECK_FALSE(b.Step(w.g, w.ring, std::nullopt, 30 + 10 * i));
        REQUIRE(b.Show(w.g, w.ring, ui::TypingLine("you", typed, false), 35 + 10 * i));
    }
    CHECK(w.LastText().find("y_") != std::string::npos);
    CHECK(w.g.CallsTo(kOpen).size() == 1);
    // typing-blink-0121 + revive-flicker-0121: one Type reset for the whole line (v0.12.0: one per key, 42 here: each
    // put the banner's Type animation back at its first frame on a banner that showed, the blink)
    CHECK(w.g.CallsTo(At(ui::addr::kAnimFirstFrame)).size() == 1);
    // A Banner with no page of its own (as after the held line took the banner and let it go) on a banner that
    // shows ours: kept up, the text set, no open. (Before: opened again.)
    ui::Banner c;
    REQUIRE(c.Show(w.g, w.ring, ui::TypingLine("you", "ok", false), 1000));
    CHECK(w.g.CallsTo(kOpen).size() == 1);
    CHECK(w.LastText() == "you: ok_");
    // The held line takes the banner that shows: its text only. (Before: opened again.)
    ui::HoldBanner("Saria is helping you up  40%");
    CHECK(b.Step(w.g, w.ring, ui::HeldBanner(), 2000));
    CHECK(w.g.CallsTo(kOpen).size() == 1);
    CHECK(w.LastText() == "Saria is helping you up  40%");
    ui::HoldBanner("Saria is helping you up  41%");
    CHECK(b.Step(w.g, w.ring, ui::HeldBanner(), 2010));
    CHECK(w.g.CallsTo(kOpen).size() == 1);
    // Shut (by the game): straight back up with open_Direct, nothing replayed (revive-bar-0131).
    w.Shut();
    CHECK(b.Step(w.g, w.ring, ui::HeldBanner(), 2030));
    REQUIRE(w.g.CallsTo(kOpen).size() == 2);
    CHECK(w.g.CallsTo(kOpen).back().x[1] == ui::addr::kInfoOpenDirect);
    // Our close asked and not taken yet (request -1, still up): a new page opens it again, or it would shut.
    ui::EndBanner();
    w.Up();
    CHECK_FALSE(b.Step(w.g, w.ring, ui::HeldBanner(), 2040));   // let go: our close
    w.g.Put<std::int8_t>(kBanner + ui::addr::kScreenRequest, -1);
    REQUIRE(b.Show(w.g, w.ring, Line("Saria", "hi"), 2050));
    CHECK(w.g.CallsTo(kOpen).size() == 3);
    const ui::BannerStats after = ui::Stats();
    CHECK(after.opens - before.opens == 2);         // the held line's first, the page's
    CHECK(after.put_back - before.put_back == 1);   // the held line the game shut
    CHECK(after.reopens - before.reopens >= 2);   // the asks kept (c's Show, the held line taking over)
}

TEST_CASE("native ui: the banner's stats and lines say when the game shut or took a banner of ours") {
    (void)ui::TakeBannerLines();
    const ui::BannerStats before = ui::Stats();
    World w;
    ui::Banner b;
    REQUIRE(b.Show(w.g, w.ring, ui::TypingLine("you", "hi", false), 0));
    w.Up();
    CHECK_FALSE(b.Step(w.g, w.ring, std::nullopt, 10));
    ui::BannerStats s = ui::Stats();
    CHECK(s.holds == ui::Holds::kOurs);
    CHECK(s.page);
    CHECK(s.state == ui::addr::kStateOpen);
    // Shut without a close of ours: the game's.
    w.Shut();
    CHECK_FALSE(b.Step(w.g, w.ring, std::nullopt, 20));
    s = ui::Stats();
    CHECK(s.shut_by_game - before.shut_by_game == 1);
    CHECK(s.holds == ui::Holds::kNothing);
    const auto lines = ui::TakeBannerLines();
    REQUIRE(lines.size() >= 2);
    // (then put back in its time, revive-bar-0131-2: "the game closed the page ... put back up at once")
    bool shut_line = false, put_back_line = false;
    for (const auto& l : lines) {
        shut_line = shut_line || l.find("coop: native ui: banner: ours -> shut (state 0, request 0") == 0;
        put_back_line = put_back_line || l.find("coop: native ui: banner: the game closed the page") == 0;
    }
    CHECK(shut_line);
    CHECK(put_back_line);
    // Taken: up with the game's text.
    REQUIRE(b.Show(w.g, w.ring, ui::TypingLine("you", "hi", false), 30));
    w.Up();
    CHECK_FALSE(b.Step(w.g, w.ring, std::nullopt, 40));
    w.g.Put<std::uint64_t>(kBox + ui::addr::kBoxText, 0x88000000);
    CHECK_FALSE(b.Step(w.g, w.ring, std::nullopt, 50));
    CHECK(ui::Stats().taken_by_game - before.taken_by_game == 1);
    // Our own close is not the game's.
    World v;
    ui::Banner c;
    const std::uint64_t shut_before = ui::Stats().shut_by_game;
    REQUIRE(c.Show(v.g, v.ring, Line("Saria", "hi"), 0));
    v.Up();
    CHECK_FALSE(c.Step(v.g, v.ring, std::nullopt, 10));
    CHECK_FALSE(c.Step(v.g, v.ring, std::nullopt, 5000));   // time over: our close
    v.Shut();
    CHECK_FALSE(c.Step(v.g, v.ring, std::nullopt, 5010));
    CHECK(ui::Stats().shut_by_game == shut_before);
    const std::string json = ui::StatsJson(ui::Stats());
    CHECK(json.find("\"opens\":") != std::string::npos);
    CHECK(json.find("\"reopens\":") != std::string::npos);
    CHECK(json.find("\"type_resets\":") != std::string::npos);
    CHECK(json.find("\"shut_by_game\":") != std::string::npos);
    CHECK(json.find("\"holds\":\"shut\"") != std::string::npos);
}

namespace {
// chat-box-340: a game with the banner and the pack's chat window (CoopTalk_00), both shut.
constexpr std::uint64_t kTalk = 0x99000000, kTalkLayout = 0x99100000;
constexpr std::uint64_t kMsgPane = 0x99200000, kNamePane = 0x99300000;
constexpr std::uint64_t kMsgBox = 0x99400000, kNameBox = 0x99500000;
constexpr std::uint64_t kDialog = 0x99600000;   // the game's own talk window (MessageDialogScreen)

struct TalkWorld : World {
    TalkWorld() {
        g.Put<std::uint32_t>(kManager + ui::addr::kUiCount, 4);
        g.Put<std::uint64_t>(kScreens + 16, kTalk);
        g.Put<std::uint64_t>(kScreens + 24, kDialog);
        g.Put<std::uint64_t>(kTalk, At(ui::addr::kInfoVtable));
        g.Put<std::uint64_t>(kTalk + ui::addr::kScreenLayout, kTalkLayout);
        g.Put<std::uint64_t>(kTalk + ui::addr::kInfoType, 0);   // (our layout: no Type animation found)
        TalkShut();
        g.Put<std::uint64_t>(kDialog, At(ui::kGameTalkVtable));
        g.Put<std::uint8_t>(kDialog + ui::addr::kScreenState, 0);
        g.Put<std::int8_t>(kDialog + ui::addr::kScreenRequest, 0);
        g.panes[{kLayout, At(ui::addr::kNameT_Text_00)}] = kPane;
        Pane(kTalkLayout, ui::addr::kNameT_Message_00, kMsgPane, kMsgBox);
        Pane(kTalkLayout, ui::addr::kNameT_Name_00, kNamePane, kNameBox);
        g.set_box = kMsgBox;   // (the fake setter writes one box: the message's, set last)
    }
    void Pane(std::uint64_t layout, std::uint64_t name, std::uint64_t pane, std::uint64_t box) {
        g.panes[{layout, At(name)}] = pane;
        g.Put<std::uint32_t>(pane + ui::addr::kPaneFlags, 2u << 22);
        g.Put<std::uint64_t>(pane + 8, pane + 0x1000);
        g.Put<std::uint64_t>(pane + 0x1000 + 8, box);
        const float game[8] = {1, 1, 1, 1, 0.9f, 0.9f, 0.9f, 1};
        g.Write(box + ui::addr::kBoxColour0, game, sizeof game);
        g.Put<std::uint64_t>(box + ui::addr::kBoxText, 0);
    }
    void TalkUp() {
        g.Put<std::uint8_t>(kTalk + ui::addr::kScreenState, ui::addr::kStateOpen);
        g.Put<std::int8_t>(kTalk + ui::addr::kScreenRequest, 1);
    }
    void TalkShut() {
        g.Put<std::uint8_t>(kTalk + ui::addr::kScreenState, 0);
        g.Put<std::int8_t>(kTalk + ui::addr::kScreenRequest, 0);
    }
    std::vector<std::string> TextsOn(std::uint64_t layout, std::uint64_t name) {
        std::vector<std::string> out;
        for (const auto& c : g.CallsTo(At(ui::addr::kSetPaneText))) {
            if (c.x[0] == layout && c.x[1] == At(name)) out.push_back(g.Text(RefAt(c.x[2]).text));
        }
        return out;
    }
};

std::size_t LinesOf(const std::string& s) {
    std::size_t n = 1;
    for (const char c : s) n += c == '\n';
    return n;
}
}  // namespace

TEST_CASE("native ui: chat-box-340: a chat line in the chat window: the name on its plate in their colour, then open") {
    TalkWorld w;
    REQUIRE(ui::TalkScreen(w.g) == kTalk);
    ui::TalkWindow t;
    CHECK(t.Holding(w.g, w.ring) == ui::Holds::kNothing);
    REQUIRE(t.Show(w.g, w.ring, Line("Saria", "hi there", 0x30D040), 1000));
    CHECK(t.showing());
    CHECK(t.since() == 1000);
    CHECK(t.until() == 5000);
    CHECK(w.TextsOn(kTalkLayout, ui::addr::kNameT_Name_00) == std::vector<std::string>{"Saria"});
    CHECK(w.TextsOn(kTalkLayout, ui::addr::kNameT_Message_00) == std::vector<std::string>{"hi there"});
    CHECK(w.TextsOn(kLayout, ui::addr::kNameT_Text_00).empty());   // (never the banner)
    CHECK(w.g.CallsTo(At(ui::addr::kAnimFirstFrame)).empty());     // (no Type animation on our layout: none reset)
    const auto opens = w.g.CallsTo(kOpen);
    REQUIRE(opens.size() == 1);
    CHECK(opens[0].x[0] == kTalk);
    CHECK(opens[0].x[1] == ui::addr::kInfoOpenMode);
    const auto c0 = w.g.CallsTo(At(ui::addr::kSetColour0));
    REQUIRE(c0.size() == 1);
    CHECK(c0[0].x[0] == kNameBox);   // the name plate in the speaker's colour, the message in the game's
    // Up with ours: the next page changes only the texts.
    w.TalkUp();
    CHECK(t.Holding(w.g, w.ring) == ui::Holds::kOurs);
    REQUIRE(t.Show(w.g, w.ring, Line("Saria", "again", 0x30D040), 2000));
    CHECK(w.g.CallsTo(kOpen).size() == 1);
    CHECK(t.since() == 1000);
    CHECK(w.TextsOn(kTalkLayout, ui::addr::kNameT_Message_00).back() == "again");
    // Its time over: closed (ours), colours back.
    CHECK(t.Step(w.g, w.ring, 5000));
    CHECK_FALSE(t.Step(w.g, w.ring, 6000));
    const auto closes = w.g.CallsTo(kClose);
    REQUIRE(closes.size() == 1);
    CHECK(closes[0].x[0] == kTalk);
    CHECK_FALSE(t.showing());
}

TEST_CASE("native ui: chat-box-340: the chat window never covers a text not ours, and a shut one is forgotten") {
    TalkWorld w;
    ui::TalkWindow t;
    w.TalkUp();
    w.g.Put<std::uint64_t>(kMsgBox + ui::addr::kBoxText, 0x12345678);   // a text that is not ours
    CHECK(t.Holding(w.g, w.ring) == ui::Holds::kGames);
    CHECK_FALSE(t.Show(w.g, w.ring, Line("Saria", "hi"), 1000));
    CHECK(w.g.CallsTo(At(ui::addr::kSetPaneText)).empty());
    CHECK(w.g.CallsTo(kOpen).empty());
    // Ours, then shut by the game: forgotten, nothing closed.
    w.TalkShut();
    w.g.Put<std::uint64_t>(kMsgBox + ui::addr::kBoxText, 0);
    REQUIRE(t.Show(w.g, w.ring, Line("Saria", "hi"), 1000));
    w.TalkShut();
    CHECK_FALSE(t.Step(w.g, w.ring, 1500));
    CHECK_FALSE(t.showing());
    t.End(w.g, w.ring);
    CHECK(w.g.CallsTo(kClose).empty());
}

TEST_CASE("native ui: chat-box-340: no chat window (an older pack): nothing shown, nothing called") {
    World w;   // (the banner only)
    w.g.panes[{kLayout, At(ui::addr::kNameT_Text_00)}] = kPane;
    REQUIRE(ui::TalkScreen(w.g) == 0);
    ui::TalkWindow t;
    CHECK_FALSE(t.Show(w.g, w.ring, Line("Saria", "hi"), 1000));
    CHECK(w.g.CallsTo(kOpen).empty());
    CHECK(w.g.CallsTo(At(ui::addr::kSetPaneText)).empty());
    CHECK_FALSE(t.Step(w.g, w.ring, 2000));
}

TEST_CASE("native ui: chat-box-340: the game's own talk window and game over are seen while they show") {
    TalkWorld w;
    CHECK_FALSE(ui::ScreenShows(w.g, ui::kGameTalkVtable));
    w.g.Put<std::uint8_t>(kDialog + ui::addr::kScreenState, 1);   // opening
    CHECK(ui::ScreenShows(w.g, ui::kGameTalkVtable));
    w.g.Put<std::uint8_t>(kDialog + ui::addr::kScreenState, 3);   // closing
    CHECK(ui::ScreenShows(w.g, ui::kGameTalkVtable));
    w.g.Put<std::uint8_t>(kDialog + ui::addr::kScreenState, 0);
    w.g.Put<std::int8_t>(kDialog + ui::addr::kScreenRequest, 1);  // asked
    CHECK(ui::ScreenShows(w.g, ui::kGameTalkVtable));
    CHECK_FALSE(ui::ScreenShows(w.g, ui::kGameOverVtable));      // (none listed)
}

TEST_CASE("native ui: chat-box-340: talk pages are three lines, the typed line shows its end, the caret, (not sent)") {
    std::string words;
    for (int i = 0; i < 60; ++i) words += "word ";
    const auto pages = ui::TalkPages(ui::Clean(words, ui::kTextBytes));
    REQUIRE(pages.size() >= 2);
    for (const auto& p : pages) {
        CHECK(LinesOf(p) <= ui::kTalkLines);
        std::size_t at = 0;
        while (at <= p.size()) {
            const auto end = std::min(p.find('\n', at), p.size());
            CHECK(ui::Width(p.substr(at, end - at)) <= ui::kTalkWidth);
            at = end + 1;
        }
    }
    CHECK(ui::TalkSeconds(10) == doctest::Approx(3.6f));
    CHECK(ui::TalkSeconds(500) == doctest::Approx(8.0f));
    const auto t = ui::TalkTypingPage("you", "hello", false);
    CHECK(t.speaker == "you");
    CHECK(t.text == "hello_");
    CHECK(t.colour == 0);
    const auto f = ui::TalkTypingPage("you", "hello", true);
    CHECK(f.text == "hello_ (not sent)");
    CHECK(f.colour == ui::kFailedColour);
    const auto l = ui::TalkTypingPage("you", words, false);
    CHECK(LinesOf(l.text) == ui::kTalkLines);
    CHECK(l.text.back() == '_');   // (its end, where the caret is)
}

TEST_CASE("native ui: chat-box-340: chat to the chat window, notices to the banner, each line queued once") {
    ui::ChatFeed banner, talk(true);
    const auto to_banner = [](const ui::ChatIn& c) { return c.notice; };
    const auto to_talk = [](const ui::ChatIn& c) { return !c.notice; };
    banner.Update({}, 1000, to_banner);
    talk.Update({}, 1000, to_talk);   // (both primed)
    const std::vector<ui::ChatIn> in = {{"Saria: hi", false, 0, 0x30D040}, {"Ruto joined", true, 0, 0}};
    banner.Update(in, 1100, to_banner);
    talk.Update(in, 1100, to_talk);
    banner.Update(in, 1120, to_banner);   // (the same lines a frame later)
    talk.Update(in, 1120, to_talk);
    REQUIRE(banner.waiting() == 1);
    REQUIRE(talk.waiting() == 1);
    const auto n = banner.Next(1200);
    REQUIRE(n);
    CHECK(n->notice);
    CHECK(n->text == "Ruto joined");
    const auto c = talk.Next(1200);
    REQUIRE(c);
    CHECK(c->speaker == "Saria");
    CHECK(c->text == "hi");
    CHECK(c->colour == 0x30D040);
    CHECK(c->seconds == doctest::Approx(ui::TalkSeconds(2)));
    // A long line: pages of up to three window lines, the speaker on each (its plate), the line's whole text kept.
    std::string words;
    for (int i = 0; i < 40; ++i) words += "word ";
    talk.Update({{"Mido: " + words, false, 0, 0}}, 5000, to_talk);
    std::string all;
    std::size_t pages = 0;
    for (std::uint64_t t = 5000; auto p = talk.Next(t); t += 9000, ++pages) {
        CHECK(p->speaker == "Mido");
        CHECK(p->first == (pages == 0));
        CHECK(LinesOf(p->text) <= ui::kTalkLines);
        for (char ch : p->text) all.push_back(ch == '\n' ? ' ' : ch);
        all.push_back(' ');
    }
    CHECK(pages == 2);   // (the banner needs 7 for the same line)
    CHECK(all.find("word word") != std::string::npos);
    std::size_t count = 0;
    for (std::size_t at = all.find("word"); at != std::string::npos; at = all.find("word", at + 1)) ++count;
    CHECK(count == 40);
}

TEST_CASE("native ui: chat-box-340: lines never shown (stale, too many) are counted for the unread notice") {
    ui::ChatFeed talk(true);
    talk.Update({}, 1000);
    CHECK(talk.TakeDropped() == 0);
    talk.Update({{"Saria: one", false, 0, 0}, {"Saria: two", false, 0, 0}}, 2000);
    // A long cutscene: their turn comes after kStaleMs.
    CHECK_FALSE(talk.Next(2000 + ui::ChatFeed::kStaleMs + 1));
    CHECK(talk.TakeDropped() == 2);
    CHECK(talk.TakeDropped() == 0);
    std::vector<ui::ChatIn> burst;
    for (int i = 0; i < 20; ++i) burst.push_back({"Saria: line " + std::to_string(i), false, 0, 0});
    talk.Update(burst, 30000);
    CHECK(talk.waiting() == ui::ChatFeed::kWaiting);
    CHECK(talk.TakeDropped() == 4);
}

TEST_CASE("native ui: msg-notice-0131: a line the hook still serves long after is never new again, never unread") {
    // The owner's rc (owner-final3): CoopChat::Log::Lines serves its last kKeep lines at ANY age; 200 s after the
    // last chat line its seen mark was forgotten, so it came again every frame, went stale and was counted: "1 new
    // message (H)" without end.
    ui::ChatFeed talk(true), banner;
    const auto talk_only = [](const ui::ChatIn& c) { return !c.notice; };
    const auto notices = [](const ui::ChatIn& c) { return c.notice; };
    const std::uint64_t t0 = 1'000'000;
    talk.Update({}, t0, talk_only);
    banner.Update({}, t0, notices);
    const std::vector<ui::ChatIn> at0 = {{"Saria: hello", false, 0, 0}, {"Mido joined", true, 0, 0}};
    talk.Update(at0, t0, talk_only);
    banner.Update(at0, t0, notices);
    REQUIRE(talk.Next(t0));
    REQUIRE(banner.Next(t0));
    // Every frame (16 ms) for 10 minutes the hook serves the same two lines, older each time.
    std::size_t dropped = 0;
    for (std::uint64_t now = t0 + 16; now < t0 + 600'000; now += 16) {
        std::vector<ui::ChatIn> in = at0;
        for (auto& c : in) c.age_ms = now - t0;
        talk.Update(in, now, talk_only);
        banner.Update(in, now, notices);
        CHECK_FALSE(talk.Next(now + 10'000));
        CHECK_FALSE(banner.Next(now + 10'000));
        dropped += talk.TakeDropped() + banner.TakeDropped();
    }
    CHECK(dropped == 0);
    CHECK(talk.waiting() == 0);
    CHECK(banner.waiting() == 0);
}

TEST_CASE("native ui: msg-notice-0131: our own line and notices that go stale are not counted as new messages") {
    ui::ChatFeed talk(true), banner;
    talk.Update({}, 1000);
    banner.Update({}, 1000);
    talk.Update({{"you: on my way", false, 0, 0}, {"Saria: wait", false, 0, 0}}, 2000);
    banner.Update({{"Mido joined", true, 0, 0}}, 2000);
    CHECK_FALSE(talk.Next(2000 + ui::ChatFeed::kStaleMs + 1));
    CHECK_FALSE(banner.Next(2000 + ui::ChatFeed::kStaleMs + 1));
    CHECK(talk.TakeDropped() == 1);   // Saria's only
    CHECK(banner.TakeDropped() == 0);
    std::vector<ui::ChatIn> burst;
    for (int i = 0; i < 20; ++i) burst.push_back({"you: line " + std::to_string(i), false, 0, 0});
    talk.Update(burst, 30000);
    CHECK(talk.waiting() == ui::ChatFeed::kWaiting);
    CHECK(talk.TakeDropped() == 0);
}

TEST_CASE("native ui: chat-box-340: H: the last lines again, in place of what waits, seen or not, never stale") {
    ui::ChatFeed talk(true);
    talk.Update({}, 1000);
    talk.Update({{"Saria: one", false, 0, 0}}, 2000);
    REQUIRE(talk.Next(2000));
    talk.Update({{"Mido: waits", false, 0, 0}}, 3000);
    talk.Again({{"Saria: one", false, 0, 0x30D040}, {"Ruto: two", false, 0, 0}}, 60000);
    REQUIRE(talk.waiting() == 2);
    const auto a = talk.Next(60000);
    REQUIRE(a);
    CHECK(a->speaker == "Saria");
    CHECK(a->text == "one");
    CHECK(a->colour == 0x30D040);
    const auto b = talk.Next(60000 + 9000);
    REQUIRE(b);
    CHECK(b->speaker == "Ruto");
    CHECK(talk.TakeDropped() == 0);
}

TEST_CASE("native ui: host-approval-unanswered P2: the held banner's order is down but not out, a knock, the strip") {
    using CoopNativeUi::HeldSource;
    using CoopNativeUi::PickHeld;
    CHECK(PickHeld(false, false, false) == HeldSource::kNone);   // (Solo, nothing held: the banner is let go)
    CHECK(PickHeld(true, true, true) == HeldSource::kDbno);
    CHECK(PickHeld(false, true, true) == HeldSource::kKnock);    // (review: the open strip no longer hides a knock)
    CHECK(PickHeld(false, false, true) == HeldSource::kStrip);   // (answered: the strip comes back)
    CHECK(PickHeld(true, false, false) == HeldSource::kDbno);
    CHECK(PickHeld(false, true, false) == HeldSource::kKnock);
}

TEST_CASE("native ui: fix-form-swap-screen-0144: the strip's line is on the banner only without the swap screen") {
    using CoopNativeUi::StripOnBanner;
    CHECK_FALSE(StripOnBanner(false, false));   // (closed)
    CHECK_FALSE(StripOnBanner(false, true));
    CHECK(StripOnBanner(true, false));          // (an older pack, or the screen's open failed: the banner line)
    CHECK_FALSE(StripOnBanner(true, true));     // (the screen names the slot at the bottom: nothing at the top)
}

TEST_CASE("native ui: host-approval-unanswered P2: a knock is held, let go a few seconds each half minute, held again") {
    using namespace CoopNativeUi;
    const std::uint64_t t0 = 1000000;
    CHECK(KnockHoldOn(t0, t0));
    CHECK(KnockHoldOn(t0, t0 + kKnockHoldMs - 1));
    CHECK_FALSE(KnockHoldOn(t0, t0 + kKnockHoldMs));                 // (chat that waited shows)
    CHECK_FALSE(KnockHoldOn(t0, t0 + kKnockHoldMs + kKnockFreeMs - 1));
    CHECK(KnockHoldOn(t0, t0 + kKnockHoldMs + kKnockFreeMs));          // (held again)
    CHECK(KnockHoldOn(t0, t0 - 5));                                    // (a clock read before the start: held)
    CHECK(kKnockFreeMs < 20000);   // (shorter than kStaleMs: no waiting chat line goes stale in a free spell)
}

TEST_CASE("native ui: a timed banner line takes the banner at once and lets go by itself") {
    using CoopNativeUi::CuedBanner;
    using CoopNativeUi::HeldSource;
    using CoopNativeUi::PickHeld;
    CoopNativeUi::EndCue();
    CHECK(!CuedBanner(100));
    CoopNativeUi::CueBanner("3", 2000);
    CHECK(CuedBanner(1000) == std::optional<std::string>("3"));
    CoopNativeUi::CueBanner("2", 3000);   // (the next one replaces it, never waits for it)
    CHECK(CuedBanner(1999) == std::optional<std::string>("2"));
    CHECK(!CuedBanner(3000));
    CHECK(!CuedBanner(1000));   // (over is over)
    CoopNativeUi::CueBanner("Wave 1", 9000);
    CoopNativeUi::EndCue();
    CHECK(!CuedBanner(4000));
    CHECK(PickHeld(false, false, false, true) == HeldSource::kCue);
    CHECK(PickHeld(false, true, true, true) == HeldSource::kCue);     // (seconds long: a knock waits)
    CHECK(PickHeld(true, false, false, true) == HeldSource::kDbno);   // (down but not out keeps the banner)
}
