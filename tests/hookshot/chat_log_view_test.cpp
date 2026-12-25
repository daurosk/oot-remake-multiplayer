// SPDX-License-Identifier: GPL-3.0-or-later
// Co-op's chat log in the bottom left (hookshot/src/coop_chat_log.h, design-chat-global-private-0143 phase 1): the
// rows plan, the lines in, and the screen's writes on a pretend game; and the chat window CoopTalk_00 never taken for
// the log CoopChat_00 (both are the talk window's layout), flag on or off.
#include <doctest/doctest.h>

#include <cmath>
#include <cstdint>
#include <cstring>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "coop_chat_log.h"
#include "coop_chatbox.h"

namespace cl = CoopChatLog;
namespace ui = CoopNativeUi;
namespace hud = CoopPartyHud::addr;

namespace {

std::deque<cl::Line> Lines(std::initializer_list<std::pair<const char*, std::uint64_t>> l) {
    std::deque<cl::Line> out;
    for (const auto& [t, came] : l) out.push_back({t, 0x40a0ff, came});
    return out;
}

// ---------------------------------------------------------------- a pretend game
constexpr std::uint64_t kMain = 0x80020000;
constexpr std::uint64_t kManager = 0x96000000, kScreens = 0x97000000, kHeap = 0xa0000000;
constexpr std::uint64_t kTalk = 0x93000000, kChat = 0x93100000, kTalkLayout = 0x94000000, kChatLayout = 0x94100000;
constexpr std::uint64_t kOpenFn = 0x85000000, kCloseFn = 0x85000100;

struct FakeGame final : CoopPartyHud::Game {
    std::map<std::uint64_t, std::uint8_t> mem;
    std::map<std::uint64_t, std::set<std::string>> layout_panes;   // layout -> its pane names
    std::map<std::pair<std::uint64_t, std::string>, std::uint64_t> pane_at;
    std::map<std::uint64_t, std::string> pane_name;
    std::map<std::uint64_t, int> shown;
    std::map<std::uint64_t, float> alpha;
    std::map<std::uint64_t, int> size_told;   // pane -> "size changed" calls
    std::map<std::string, std::string> texts;   // "Pa_CoopChatText_0/T_Text_00" -> text
    std::vector<std::pair<std::uint64_t, std::uint64_t>> opens;   // (screen, mode)
    std::vector<std::uint64_t> closes;
    std::uint64_t heap = kHeap;
    bool chat_first = true;   // CoopChat_00 listed before CoopTalk_00 in the UI manager

    FakeGame() {
        ui::SetSceneLoading(false);
        ui::SetRunningScreens(std::vector<std::uint64_t>{}, true);
        Put(kMain + ui::addr::kUiManagerGot, kManager - 0x100);
        Put(kManager - 0x100, kManager);
        const std::uint64_t vt = kMain + ui::addr::kInfoVtable;
        Put(vt + ui::addr::kSlotOpen * 8, kOpenFn);
        Put(vt + ui::addr::kSlotClose * 8, kCloseFn);
        for (const auto& [s, l] : {std::pair{kTalk, kTalkLayout}, std::pair{kChat, kChatLayout}}) {
            Put(s, vt);
            Put(s + ui::addr::kScreenLayout, l);
        }
        Str(kMain + ui::addr::kNameT_Message_00, "T_Message_00");
        const std::set<std::string> talk = {"RootPane", "N_Pos_00", "T_Name_00", "T_Message_00", "Pa_ABtn_00"};
        layout_panes[kTalkLayout] = talk;
        std::set<std::string> chat = talk;
        for (const char* p : {"Pa_CoopChatBack_0", "Pa_CoopChatBg_0", "Pa_CoopChatScroll_0", "Pa_CoopChatInput_0"}) chat.insert(p);
        for (int i = 0; i < 8; ++i) {
            chat.insert("Pa_CoopChatName_" + std::to_string(i));
            chat.insert("Pa_CoopChatText_" + std::to_string(i));
        }
        layout_panes[kChatLayout] = chat;
        List();
    }
    void List() {
        Put(kManager + ui::addr::kUiCount, std::uint32_t{2});
        Put(kManager + ui::addr::kUiScreens, kScreens);
        Put(kScreens, chat_first ? kChat : kTalk);
        Put(kScreens + 8, chat_first ? kTalk : kChat);
    }
    template <typename T>
    void Put(std::uint64_t a, T v) { Write(a, &v, sizeof v); }
    void Str(std::uint64_t a, const std::string& s) { Write(a, s.c_str(), s.size() + 1); }
    std::string CStr(std::uint64_t a) {
        std::string s;
        for (char c = 0; Read(a + s.size(), &c, 1) && c != 0;) s.push_back(c);
        return s;
    }
    std::uint8_t State(std::uint64_t screen) {
        std::uint8_t s = 0;
        Read(screen + ui::addr::kScreenState, &s, 1);
        return s;
    }
    std::uint64_t Pane(std::uint64_t owner, const std::string& name) {
        auto& at = pane_at[{owner, name}];
        if (at == 0) {
            at = 0x98000000 + pane_at.size() * 0x400;
            pane_name[at] = name;
            if (name.rfind("Pa_", 0) == 0) Put(at + hud::kPartLayout, 0x99000000 + pane_at.size() * 0x400);
        }
        return at;
    }

    bool Read(std::uint64_t a, void* out, std::size_t n) override {
        auto* o = static_cast<std::uint8_t*>(out);
        for (std::size_t i = 0; i < n; ++i) {
            const auto it = mem.find(a + i);
            o[i] = it == mem.end() ? 0 : it->second;
        }
        return true;
    }
    bool Write(std::uint64_t a, const void* in, std::size_t n) override {
        const auto* p = static_cast<const std::uint8_t*>(in);
        for (std::size_t i = 0; i < n; ++i) mem[a + i] = p[i];
        return true;
    }
    std::uint64_t Main() const override { return kMain; }
    std::optional<std::uint64_t> CallFloat(std::uint64_t f, std::uint64_t x0, float s0) override {
        if (f == kMain + hud::kPaneAlpha) alpha[x0] = s0;
        return 0;
    }
    std::optional<std::uint64_t> Call(std::uint64_t f, const std::array<std::uint64_t, 5>& x) override {
        if (f == kMain + ui::addr::kMalloc) {
            const std::uint64_t at = heap;
            heap += (x[0] + 0xfff) & ~std::uint64_t{0xfff};
            return at;
        }
        if (f == kMain + ui::addr::kPaneByName) {
            const std::string name = CStr(x[1]);
            return layout_panes[x[0]].count(name) != 0 ? Pane(x[0], name) : 0;
        }
        if (f == kOpenFn) {
            opens.emplace_back(x[0], x[1]);
            Put(x[0] + ui::addr::kScreenState, std::uint8_t{2});
            return 0;
        }
        if (f == kCloseFn) {
            closes.push_back(x[0]);
            Put(x[0] + ui::addr::kScreenState, std::uint8_t{0});
            return 0;
        }
        if (f == kMain + hud::kPathFind) {   // (path, layout, &out): the name in the last part, out its layout
            const std::string path = CStr(x[0]);
            const auto slash = path.find('/');
            if (layout_panes[x[1]].count(path.substr(0, slash)) == 0) return 0;
            const std::uint64_t part = slash == std::string::npos ? x[1] : Pane(x[1], path.substr(0, slash)) + 0x1000000;
            Put(x[2], part);
            return x[0] + (slash == std::string::npos ? 0 : slash + 1);
        }
        if (f == kMain + hud::kPaneTable) return x[0];
        if (f == kMain + hud::kTablePane) {
            const std::uint64_t part = x[0] - 0x40;
            std::string name = CStr(x[1]);
            for (const auto& [k, v] : pane_at) {   // (a part's own text pane: named by its part's path)
                if (v + 0x1000000 == part) name = k.second + "/" + name;
            }
            return Pane(part, name);
        }
        if (f == kMain + hud::kPaneShow) {
            shown[x[0]] = static_cast<int>(x[1]);
            return 0;
        }
        if (f == kMain + hud::kPaneSizeDirty) size_told[x[0]]++;
        if (f == kMain + 0x152b220) {   // (the game's SetSize: w, h in s0, s1, which this call does not give: 0)
            const std::array<float, 2> size{};
            Put(x[0] + ui::addr::kPaneSizeAt, size);
            return 0;
        }
        if (f == kMain + hud::kPaneSetMsg) {
            ui::Ref r;
            Read(x[1], &r, sizeof r);
            std::string t(r.bytes, '\0');
            Read(r.text, t.data(), r.bytes);
            texts[pane_name[x[0]]] = t;
            return 0;
        }
        return 0;   // (the pane mover's marks, colours: done)
    }
};

std::uint64_t MarkIn(FakeGame& g) {
    const std::uint64_t at = 0x9f000000;
    g.Str(at, ui::kChatLogMark);
    return at;
}

}  // namespace

TEST_CASE("chat log: a row is left-aligned on the hearts' edge, in the corner's frame") {
    CHECK(cl::kRowWidth == 2560);
    CHECK(cl::kLeft == doctest::Approx(-1920.0f + 167.0f).epsilon(0.001));
    const std::string row = "Saria: hi";
    CHECK(cl::RowX(row) - static_cast<float>(ui::Width(row)) * cl::kEm / 200.0f == doctest::Approx(cl::kLeft));
}

TEST_CASE("chat log: a long line wraps to three rows at most, the last cut with ...") {
    CHECK(cl::RowsOf("Saria: hello") == std::vector<std::string>{"Saria: hello"});
    std::string longer = "Saria:";
    for (int i = 0; i < 200; ++i) longer += " word";
    const auto rows = cl::RowsOf(longer);
    REQUIRE(rows.size() == cl::kWrapRows);
    for (const auto& r : rows) CHECK(ui::Width(r) <= cl::kRowWidth);
    CHECK(rows.back().size() >= 3);
    CHECK(rows.back().substr(rows.back().size() - 3) == "...");
    std::string two = "Saria:";
    while (ui::Width(two) <= cl::kRowWidth) two += " word";   // (just over one row)
    CHECK(cl::RowsOf(two).size() == 2);
    CHECK(cl::RowsOf(two).back().find("...") == std::string::npos);
    CHECK(cl::RowsOf("bad\x0e\x01tag").front().find('\x0e') == std::string::npos);   // (cleaned: no game tag)
}

TEST_CASE("chat log: the newest line at the bottom, five rows at most, whole lines") {
    const auto lines = Lines({{"a: 1", 1000}, {"b: 2", 2000}, {"c: 3", 3000}, {"d: 4", 4000}, {"e: 5", 5000},
                              {"f: 6", 6000}});
    const auto rows = cl::Plan(lines, 7000, {});
    REQUIRE(rows.size() == cl::kPassiveRows);
    CHECK(rows[0].name == "f:");
    CHECK(rows[0].text == "6");
    CHECK(rows[0].y == doctest::Approx(cl::kLowestY));
    CHECK(rows[4].name == "b:");
    CHECK(rows[4].text == "2");
    CHECK(rows[4].y == doctest::Approx(cl::kLowestY + 4 * cl::kRowGap));
    CHECK(rows[0].colour == 0x40a0ffu);
    std::string longer = "g:";
    for (int i = 0; i < 200; ++i) longer += " word";
    auto more = lines;
    more.push_back({longer, 0, 6500});
    const auto r2 = cl::Plan(more, 7000, {});
    REQUIRE(r2.size() == 5);   // (3 rows of g, then f and e whole; d does not fit)
    CHECK(r2[2].name == "g:");   // (its first row highest)
    CHECK(r2[1].name.empty());
    CHECK(r2[3].text == "6");
    CHECK(r2[4].text == "5");
}

TEST_CASE("chat log: the name in the speaker's colour, the text after it in the game's own (phase 5)") {
    const auto rows = cl::Plan(Lines({{"Saria: hello there", 1000}}), 2000, {});
    REQUIRE(rows.size() == 1);
    CHECK(rows[0].name == "Saria:");
    CHECK(rows[0].text == "hello there");
    CHECK(rows[0].colour == 0x40a0ffu);
    CHECK(rows[0].text_colour == 0u);
    CHECK(rows[0].name_x == doctest::Approx(cl::RowX("Saria:")));
    // (the text starts one space after the name: its left edge at kLeft + Width("Saria: "))
    const float text_left = rows[0].x - static_cast<float>(ui::Width("hello there")) * cl::kEm / 200.0f;
    CHECK(text_left == doctest::Approx(cl::kLeft + static_cast<float>(ui::Width("Saria: ")) * cl::kEm / 100.0f));
    CHECK(text_left > rows[0].name_x);
    // A private line's own copy: the whole "you -> Saria:" is the name.
    const auto w = cl::Plan(Lines({{"you -> Saria: psst", 1000}}), 2000, {});
    REQUIRE(w.size() == 1);
    CHECK(w[0].name == "you -> Saria:");
    CHECK(w[0].text == "psst");
    // A wrapped line: later rows have no name, their text plain too.
    std::string longer = "Saria:";
    for (int i = 0; i < 60; ++i) longer += " word";
    const auto wrapped = cl::Plan(Lines({{longer.c_str(), 1000}}), 2000, {});
    REQUIRE(wrapped.size() >= 2);
    CHECK(wrapped.back().name == "Saria:");
    CHECK(wrapped.front().name.empty());
    CHECK(wrapped.front().text_colour == 0u);
    CHECK(wrapped.front().x == doctest::Approx(cl::RowX(wrapped.front().text)));
    // No speaker: one pane, in the line's colour (as phase 1).
    const auto bare = cl::Plan(Lines({{"no speaker here", 1000}}), 2000, {});
    REQUIRE(bare.size() == 1);
    CHECK(bare[0].name.empty());
    CHECK(bare[0].text == "no speaker here");
    CHECK(bare[0].text_colour == 0x40a0ffu);
}

TEST_CASE("chat log: a line lives 10 s, fades 0.5 s, then is gone, and hidden shows nothing") {
    const auto lines = Lines({{"a: 1", 1000}});
    CHECK(cl::Plan(lines, 1000 + 9999, {}).front().alpha == doctest::Approx(1.0f));
    CHECK(cl::Plan(lines, 1000 + 10250, {}).front().alpha == doctest::Approx(0.5f));
    CHECK(cl::Plan(lines, 1000 + 10500, {}).empty());
    cl::State hidden;
    hidden.hidden = true;
    CHECK(cl::Plan(lines, 2000, hidden).empty());
    CHECK(cl::Plan({}, 2000, {}).empty());   // (solo: no lines, no rows)
}

TEST_CASE("chat log: each new line is taken once, and lines from before the first look are not") {
    cl::Intake in;
    in.Update({{"old: x", false, 500, 0}}, 10000);
    CHECK(in.lines().empty());   // (there before co-op's UI was)
    in.Update({{"old: x", false, 600, 0}, {"Saria: hi", false, 0, 0xff0000}}, 10100);
    REQUIRE(in.lines().size() == 1);
    CHECK(in.lines().back().text == "Saria: hi");
    CHECK(in.lines().back().colour == 0xff0000u);
    CHECK(in.lines().back().came_ms == 10100);
    in.Update({{"Saria: hi", false, 30, 0}}, 10130);   // (the same line a frame older)
    CHECK(in.lines().size() == 1);
    in.Update({{"Ruto joined", true, 0, 0}, {"you: yo", false, 0, 0}}, 10200,
              [](const ui::ChatIn& c) { return !c.notice; });
    REQUIRE(in.lines().size() == 2);   // (the notice stays on the banner)
    CHECK(in.lines().back().text == "you: yo");
    CHECK(in.Live(10200));
    CHECK_FALSE(in.Live(10200 + cl::kLifeMs + cl::kFadeMs));
    for (int i = 0; i < 100; ++i) in.Update({{"n: " + std::to_string(i), false, 0, 0}}, 20000 + i * 1000);
    CHECK(in.lines().size() == cl::kKeep);
}

TEST_CASE("chat log: ON by default, LICHII_COOP_CHAT_LOG=0 turns it off (phase 5)") {
    CHECK(cl::FlagOn("1"));
    CHECK(cl::FlagOn(""));
    CHECK_FALSE(cl::FlagOn("0"));
}

TEST_CASE("chat log: the chat window is never taken for the log, the log never for the chat window") {
    FakeGame g;   // (CoopChat_00 listed first: with no mark it has T_Message_00 too)
    ui::SetChatLogMark(0);
    CHECK(ui::ChatLogScreen(g) == 0);   // (no mark yet: no log)
    ui::SetChatLogMark(MarkIn(g));
    CHECK(ui::TalkScreen(g) == kTalk);
    CHECK(ui::ChatLogScreen(g) == kChat);
    g.chat_first = false;
    g.List();
    CHECK(ui::TalkScreen(g) == kTalk);
    CHECK(ui::ChatLogScreen(g) == kChat);
    ui::SetChatLogMark(0);
}

TEST_CASE("chat log: rows set, shown dark then lit, faded and the screen closed, reopened when shut not by us") {
    FakeGame g;
    ui::SetChatLogMark(MarkIn(g));
    cl::Log log;
    std::vector<std::string> said;
    const auto rows = cl::Plan(Lines({{"Saria: hi", 1000}, {"you: yo", 1100}}), 1200, {});
    log.Step(g, rows, 1200, &said);
    REQUIRE(g.opens.size() == 1);
    CHECK(g.opens[0] == std::pair{kChat, ui::addr::kInfoOpenMode});
    CHECK(g.shown[g.Pane(kChatLayout, "N_Pos_00")] == 0);   // (the dialog stays hidden after the open)
    CHECK(g.texts["Pa_CoopChatText_0/T_Text_00"] == "yo");
    CHECK(g.texts["Pa_CoopChatName_0/T_Text_00"] == "you:");
    CHECK(g.texts["Pa_CoopChatText_1/T_Text_00"] == "hi");
    CHECK(g.texts["Pa_CoopChatText_1/T_Text_01"] == "hi");
    CHECK(g.texts["Pa_CoopChatName_1/T_Text_00"] == "Saria:");
    CHECK(g.shown[g.Pane(kChatLayout, "Pa_CoopChatName_1")] == 1);   // (the name pane shown too, phase 5)
    CHECK(g.shown.count(g.Pane(kChatLayout, "Pa_CoopChatName_2")) == 0);
    const std::uint64_t row0 = g.Pane(kChatLayout, "Pa_CoopChatText_0");
    CHECK(g.shown[row0] == 1);
    CHECK(g.alpha[row0] == 0.0f);   // (shown dark the first step)
    CHECK(g.shown.count(g.Pane(kChatLayout, "Pa_CoopChatText_2")) == 0);   // (no third row)
    log.Step(g, rows, 1233, &said);
    CHECK(g.alpha[row0] == 1.0f);   // (lit)
    const std::uint64_t band = g.Pane(kChatLayout, "Pa_CoopChatBack_0");
    CHECK(g.shown[band] == 1);
    CHECK(g.alpha[band] == 1.0f);
    std::uint64_t picture = 0;
    for (const auto& [at, name] : g.pane_name) {
        if (name == "Pa_CoopChatBack_0/P_MessageBase_00") picture = at;
    }
    REQUIRE(picture != 0);
    std::array<float, 2> kept{};
    g.Read(picture + ui::addr::kPaneSizeAt, kept.data(), sizeof kept);
    CHECK(g.size_told[picture] >= 1);   // (the game told of the size)
    CHECK(kept == cl::BandOf(rows, nullptr, false)->size);
    // (the boot line once the screen is open, state 2)
    const auto has = [&](const char* s) {
        for (const auto& l : said) {
            if (l.find(s) != std::string::npos) return true;
        }
        return false;
    };
    CHECK(has("CoopChat_00 found, 20 parts, open states"));
    CHECK(has("opened as the balloon step does"));   // (the pretend parts are closed: the N1 fallback opens them)

    CHECK(g.opens.size() == 1);     // (up: not opened again)
    CHECK(ui::TalkScreen(g) == kTalk);   // (the chat window untouched)
    // Shut by the game (the banner queue's idle close): opened again at once with open_Direct.
    g.Put(kChat + ui::addr::kScreenState, std::uint8_t{0});
    log.Step(g, rows, 1266, &said);
    REQUIRE(g.opens.size() == 2);
    CHECK(g.opens[1].second == ui::addr::kInfoOpenDirect);
    CHECK(log.reopens() == 1);
    // None left: every row dark first, the screen closed the step after.
    log.Step(g, {}, 20000, &said);
    CHECK(g.alpha[row0] == 0.0f);
    CHECK(g.alpha[band] == 0.0f);
    CHECK(g.closes.empty());
    log.Step(g, {}, 20033, &said);
    REQUIRE(g.closes.size() == 1);
    CHECK(g.closes[0] == kChat);
    CHECK_FALSE(log.open());
    CHECK(g.State(kTalk) == 0);   // (the chat window never opened or closed by the log)
    ui::SetChatLogMark(0);
}

// ---------------------------------------------------------------- phase 4: the open box, the read view, the yield
namespace {
std::vector<cl::Line> History(int n, const char* who = "Saria") {
    std::vector<cl::Line> out;
    for (int i = 0; i < n; ++i) out.push_back({std::string(who) + ": line " + std::to_string(i), 0x40a0ff, 0});
    return out;
}
}  // namespace

TEST_CASE("chat log: the dark band covers every shown row and the typing line, the open box keeps one size") {
    CHECK_FALSE(cl::BandOf({}, nullptr, false).has_value());
    const auto [few, few_box] = cl::PlanBox(History(2), 0, true);
    const auto [many, many_box] = cl::PlanBox(History(12), 0, true);
    CHECK(cl::BandOf(few, nullptr, true) == cl::BandOf(many, nullptr, true));
    const auto passive = cl::BandOf(few, nullptr, false);
    REQUIRE(passive.has_value());
    const float half = passive->size[1] * CoopPartyHud::kBackInnerY / 2.0f;
    for (const auto& r : few) {
        CHECK(r.y + CoopPartyHud::kLabelHeight / 2.0f <= passive->at[1] + half);
        CHECK(r.y - CoopPartyHud::kLabelHeight / 2.0f >= passive->at[1] - half);
    }
    const auto typing = cl::TypingRow("All", "hello", false, "(not sent)", 0x40a0ffu);
    CHECK(cl::BandOf(few, &typing, false)->size[1] > passive->size[1]);
    // Its even part reaches from the first letter to the end of the longest row, and a short row gets a narrower one.
    const auto long_rows = cl::PlanBox({{"Saria: " + std::string(200, 'W'), 0x40a0ff, 0}}, 0, true).first;
    const auto wide = cl::BandOf(long_rows, nullptr, false);
    REQUIRE(wide.has_value());
    const float reach = wide->size[0] * CoopPartyHud::kBackInnerX / 2.0f;
    CHECK(wide->at[0] - reach <= cl::kLeft + 0.1f);
    for (const auto& r : long_rows) {
        CHECK(r.x + static_cast<float>(ui::Width(r.text)) * cl::kEm / 200.0f <= wide->at[0] + reach + 0.1f);
    }
    CHECK(passive->size[0] < wide->size[0]);
}

TEST_CASE("chat log P5: the typing line stays one pane in its colour (no name pane), red after a refusal") {
    const auto r = cl::TypingRow("All", "hello", false, "(not sent)", 0x40a0ffu);
    CHECK(r.name.empty());
    CHECK(r.text_colour == 0x40a0ffu);
    const auto bad = cl::TypingRow("All", "hello", true, "(not sent)", 0x40a0ffu);
    CHECK(bad.text_colour == ui::kFailedColour);
}

TEST_CASE("chat log P5: the open box splits each line's first row at the speaker as the passive rows do") {
    std::vector<cl::Line> h{{"Saria: hi", 0x40a0ff, 0}, {"Link joined", 0, 0}, {"Saria -> you: psst", 0x40a0ff, 0}};
    const auto [rows, box] = cl::PlanBox(h, 0, true);
    REQUIRE(rows.size() == 3);
    CHECK(rows[0].name == "Saria -> you:");
    CHECK(rows[0].text == "psst");
    CHECK(rows[0].colour == 0x40a0ffu);
    CHECK(rows[0].text_colour == 0u);
    CHECK(rows[1].name.empty());   // (a notice: one pane, the game's own colour)
    CHECK(rows[1].text == "Link joined");
    CHECK(rows[1].text_colour == 0u);
    CHECK(rows[2].name == "Saria:");
    CHECK(rows[2].x == doctest::Approx(cl::RowX("hi", ui::Width("Saria: "))));
}

TEST_CASE("chat log P4: the open box shows the newest 8 rows over the backing, the newest lowest, any age") {
    const auto [rows, box] = cl::PlanBox(History(12), 0, true);
    REQUIRE(rows.size() == cl::kRows);
    CHECK(rows[0].name + " " + rows[0].text == "Saria: line 11");   // (the name pane, then the text: phase 5)
    CHECK(rows[7].name + " " + rows[7].text == "Saria: line 4");   // (the name pane, then the text: phase 5)
    CHECK(rows[0].y == cl::kLowestY);
    CHECK(rows[7].y == doctest::Approx(-430.0f));   // (design 4.2: y -864 to -430)
    for (const auto& r : rows) CHECK(r.alpha == 1.0f);
    CHECK(box.backing);
    CHECK(box.scroll);
    CHECK(box.total == 12);
    CHECK(box.back == 0);
    CHECK(box.thumb == doctest::Approx(-cl::kThumbRoom));   // (at the newest: the thumb at the bottom)
    // The read view: the same rows and backing, no scroll mark.
    const auto [read_rows, read_box] = cl::PlanBox(History(12), 0, false);
    CHECK(read_rows == rows);
    CHECK(read_box.backing);
    CHECK_FALSE(read_box.scroll);
    // Fewer lines than rows: all of them, from the bottom.
    const auto [few, few_box] = cl::PlanBox(History(3), 5, true);
    REQUIRE(few.size() == 3);
    CHECK(few[0].name + " " + few[0].text == "Saria: line 2");   // (the name pane, then the text: phase 5)
    CHECK(few_box.back == 0);
    CHECK(few_box.thumb == doctest::Approx(-cl::kThumbRoom));
    CHECK_FALSE(few_box.scroll);   // (nothing to scroll: no scroll mark, fix-chat-scroll-0144)
    CHECK(few_box.backing);
    // No history: the backing alone (the box still opens).
    const auto [none, none_box] = cl::PlanBox({}, 0, true);
    CHECK(none.empty());
    CHECK(none_box.backing);
    // The read view with no history: nothing at all (H in solo or a quiet session shows no empty panel).
    const auto [none_read, none_read_box] = cl::PlanBox({}, 0, false);
    CHECK(none_read.empty());
    CHECK_FALSE(none_read_box.backing);
    CHECK_FALSE(none_read_box.scroll);
}

TEST_CASE("chat log P4: a long line is whole in the open box (no ...), notices and private lines listed") {
    std::string long_text = "Saria:";
    for (int i = 0; i < 80; ++i) long_text += " word";
    std::vector<cl::Line> h{{long_text, 0x40a0ff, 0}, {"Link joined", 0, 0}, {"Saria -> you: psst", 0x40a0ff, 0}};
    const auto all = cl::BoxRows(h);
    REQUIRE(all.size() > cl::kWrapRows + 2);   // (more than the passive 3 rows: whole)
    for (const auto& [t, c] : all) CHECK(t.find("...") == std::string::npos);
    CHECK(all[all.size() - 2].first == "Link joined");
    CHECK(all[all.size() - 2].second == 0u);   // (a notice in the game's own colour)
    CHECK(all.back().first == "Saria -> you: psst");
}

TEST_CASE("chat log fix-chat-scroll-0144: the scroll mark only with more rows than the box shows") {
    CHECK_FALSE(cl::PlanBox(History(cl::kRows), 0, true).second.scroll);
    CHECK(cl::PlanBox(History(cl::kRows), 0, true).second.backing);
    CHECK(cl::PlanBox(History(cl::kRows + 1), 0, true).second.scroll);
    CHECK_FALSE(cl::PlanBox(History(cl::kRows + 1), 0, false).second.scroll);   // (the read view: never)
}

TEST_CASE("chat log fix-chat-scroll-0144: a page clamps at both ends, the write-back leaves no hidden count") {
    // The glue's frame (coop_hookshot.cpp NativeStep): the box's place as a delta on the view, then Clamp, then the
    // clamped place written back to the box (HoldScroll) and kept as last frame's.
    cl::View v;
    CoopChatBox::Box b;
    b.SetChannels(true);
    REQUIRE(b.Key(CoopChatBox::kKeyOpen, false));
    int last = 0;
    const auto h = History(20);   // (12 rows back at most)
    const auto frame = [&] {
        const int asked = b.scroll();
        if (asked == 0) {
            v.Newest();
        } else if (asked != last) {
            v.Scroll(asked - last);
        }
        v.Clamp(cl::PlanBox(h, v.back(), true).second.total);
        const int held = static_cast<int>(v.back());
        b.HoldScroll(asked, held);
        last = held;
    };
    frame();
    b.Key(CoopChatBox::kKeyPageUp, false);
    frame();
    CHECK(v.back() == 7);
    b.Key(CoopChatBox::kKeyPageUp, true);
    frame();
    CHECK(v.back() == 12);   // (clamped at the oldest)
    CHECK(b.scroll() == 12); // (written back: no hidden count above)
    for (int i = 0; i < 30; ++i) b.Key(CoopChatBox::kKeyUp, true);   // (held Up past the oldest)
    frame();
    CHECK(v.back() == 12);
    b.Key(CoopChatBox::kKeyDown, false);   // (one Down moves one row)
    frame();
    CHECK(v.back() == 11);
    b.Wheel(-1);
    frame();
    CHECK(v.back() == 8);
    b.Key(CoopChatBox::kKeyPageDown, false);
    b.Key(CoopChatBox::kKeyPageDown, true);
    frame();
    CHECK(v.back() == 0);   // (clamped at the newest)
    b.Wheel(5);
    frame();
    CHECK(v.back() == 12);
    b.Wheel(-1);
    frame();
    CHECK(v.back() == 9);
}

TEST_CASE("chat log P4: Up / Down scroll one row, clamp at both ends, the thumb walks its track, a send jumps back") {
    cl::View v;
    const auto h = History(20);
    v.Clamp(cl::PlanBox(h, v.back(), true).second.total);
    v.Scroll(-1);
    CHECK(v.back() == 0);   // (already at the newest)
    v.Scroll(1);
    CHECK(v.back() == 1);
    const auto [rows, box] = cl::PlanBox(h, v.back(), true);
    CHECK(rows[0].name + " " + rows[0].text == "Saria: line 18");   // (the name pane, then the text: phase 5)
    CHECK(box.thumb > -cl::kThumbRoom);
    for (int i = 0; i < 50; ++i) v.Scroll(1);   // (held: again on each repeat)
    CHECK(v.back() == 12);                      // (20 rows, 8 shown: the oldest view)
    const auto [old_rows, old_box] = cl::PlanBox(h, v.back(), true);
    CHECK(old_rows[7].name + " " + old_rows[7].text == "Saria: line 0");   // (the name pane, then the text: phase 5)
    CHECK(old_box.thumb == doctest::Approx(cl::kThumbRoom));
    v.Scroll(-3);
    CHECK(v.back() == 9);
    v.Newest();
    CHECK(v.back() == 0);
    // Fewer rows later (a new session): the place clamps.
    for (int i = 0; i < 5; ++i) v.Scroll(1);
    v.Clamp(10);
    CHECK(v.back() == 2);
    CHECK(cl::PlanBox(h, 99, true).second.back == 12);   // (a place past the oldest is clamped in the plan too)
}

TEST_CASE("chat log P4: H shows the read view for 10 s, H again hides it, it takes no key (a time only)") {
    cl::View v;
    CHECK_FALSE(v.Reading(1000));
    v.ToggleRead(1000);
    CHECK(v.Reading(1000));
    CHECK(v.Reading(1000 + cl::kReadMs - 1));
    CHECK_FALSE(v.Reading(1000 + cl::kReadMs));
    v.ToggleRead(20000);
    CHECK(v.Reading(20500));
    v.ToggleRead(20500);   // (H again: hidden)
    CHECK_FALSE(v.Reading(20501));
    v.ToggleRead(30000);
    v.StopRead();
    CHECK_FALSE(v.Reading(30001));
}

TEST_CASE("chat log P4: the passive rows step aside while the corner's place title or tip shows, lines kept") {
    const auto lines = Lines({{"Saria: hi", 1000}});
    cl::State st;
    CHECK(cl::Plan(lines, 1200, st).size() == 1);
    st.yield = true;
    CHECK(cl::Plan(lines, 1200, st).empty());
    st.yield = false;
    CHECK(cl::Plan(lines, 1300, st).size() == 1);   // (back once it is gone, still fresh)
}

TEST_CASE("chat log: the open box has the dark band alone, not the dialogue log's faint panel over it") {
    FakeGame g;
    ui::SetChatLogMark(MarkIn(g));
    cl::Log log;
    std::vector<std::string> said;
    const auto [rows, box] = cl::PlanBox(History(3), 0, true);
    log.Step(g, rows, box, 1000, &said);
    log.Step(g, rows, box, 1033, &said);
    CHECK(g.alpha[g.Pane(kChatLayout, "Pa_CoopChatBack_0")] == 1.0f);
    const std::uint64_t bg = g.Pane(kChatLayout, "Pa_CoopChatBg_0");
    CHECK_FALSE((g.shown.count(bg) && g.shown[bg] == 1));
    ui::SetChatLogMark(0);
}

TEST_CASE("chat log P4: the box shows the backing (split lines hidden) and the scroll mark with no row, then closes") {
    FakeGame g;
    g.layout_panes[kChatLayout].erase("Pa_CoopChatBack_0");   // (an older pack: no band, the dialogue log's panel)
    ui::SetChatLogMark(MarkIn(g));
    cl::Log log;
    std::vector<std::string> said;
    const auto [rows, planned] = cl::PlanBox({}, 0, true);
    CHECK_FALSE(planned.scroll);   // (no history: nothing to scroll, no mark; fix-chat-scroll-0144)
    cl::Box box = planned;
    box.scroll = true;   // (the mark as PlanBox gives it with more than kRows rows: Step draws what it is told)
    log.Step(g, rows, box, 1000, &said);
    REQUIRE(g.opens.size() == 1);   // (opened with no row: the box is up)
    const std::uint64_t bg = g.Pane(kChatLayout, "Pa_CoopChatBg_0");
    const std::uint64_t sc = g.Pane(kChatLayout, "Pa_CoopChatScroll_0");
    CHECK(g.shown[bg] == 1);
    CHECK(g.shown[sc] == 1);
    CHECK(g.alpha[bg] == 0.0f);   // (dark the first step)
    float at[2] = {};
    g.Read(bg + hud::kPaneXY, at, sizeof at);
    CHECK(at[0] == cl::kBackX);
    CHECK(at[1] == cl::kBackY);
    bool split_hidden = false;
    for (const auto& [pane, name] : g.pane_name) {
        if (name.find("P_SplitLine_00") != std::string::npos) split_hidden = g.shown.count(pane) && g.shown[pane] == 0;
    }
    CHECK(split_hidden);
    log.Step(g, rows, box, 1033, &said);
    CHECK(g.alpha[bg] == 1.0f);
    CHECK(g.alpha[sc] == 1.0f);
    // Scrolled back: the thumb moves.
    std::uint64_t thumb = 0;
    for (const auto& [pane, name] : g.pane_name) {
        if (name.find("P_ScrollBar_00") != std::string::npos) thumb = pane;
    }
    REQUIRE(thumb != 0);
    cl::Box up = box;
    up.thumb = 70.0f;
    log.Step(g, rows, up, 1066, &said);
    g.Read(thumb + hud::kPaneXY, at, sizeof at);
    CHECK(at[1] == 70.0f);
    // The read view: backing, no scroll mark.
    cl::Box read = box;
    read.scroll = false;
    log.Step(g, rows, read, 1100, &said);
    CHECK(g.alpha[sc] == 0.0f);
    CHECK(g.alpha[bg] == 1.0f);
    // Closed (T's box shut, no live row): dark first, the screen closed the step after.
    log.Step(g, {}, cl::Box{}, 1133, &said);
    CHECK(g.alpha[bg] == 0.0f);
    CHECK(g.closes.empty());
    log.Step(g, {}, cl::Box{}, 1166, &said);
    CHECK(g.closes.size() == 1);
    ui::SetChatLogMark(0);
}

TEST_CASE("chat log P4: the corner's place title is found on any screen, shows by visible bit + drawn alpha") {
    FakeGame g;
    ui::SetChatLogMark(MarkIn(g));
    cl::Log log;
    std::vector<std::string> said;
    CHECK_FALSE(log.CornerBusy(g, 1000, &said));   // (not there: no screen has it)
    // Location_00 comes (another class): looked for again only after kLookMs.
    constexpr std::uint64_t kLoc = 0x93200000, kLocLayout = 0x94200000;
    g.Put(kLoc, std::uint64_t{0x84000000});
    g.Put(kLoc + ui::addr::kScreenLayout, kLocLayout);
    g.layout_panes[kLocLayout] = {"RootPane", "N_Small_00"};
    g.Put(kManager + ui::addr::kUiCount, std::uint32_t{3});
    g.Put(kScreens + 16, kLoc);
    const std::uint64_t small = g.Pane(kLocLayout, "N_Small_00");
    g.Put(small + hud::kPaneFlags, std::uint32_t{1});
    g.Put(small + hud::kPaneDrawnAlpha, 1.0f);
    g.Put(small + hud::kPaneOwnAlpha, 1.0f);
    g.Put(kLoc + ui::addr::kScreenState, std::uint8_t{2});
    CHECK_FALSE(log.CornerBusy(g, 1500, &said));   // (not looked for yet)
    CHECK(log.CornerBusy(g, 1000 + cl::Corner::kLookMs, &said));
    const auto has = [&](const char* s) {
        for (const auto& l : said) {
            if (l.find(s) != std::string::npos) return true;
        }
        return false;
    };
    CHECK(has("N_Small_00 found"));
    CHECK(has("N_Small_00 shows"));
    g.Put(small + hud::kPaneDrawnAlpha, 0.0f);   // (faded out)
    CHECK_FALSE(log.CornerBusy(g, 3100, &said));
    CHECK(has("N_Small_00 not shown"));
    g.Put(small + hud::kPaneDrawnAlpha, 1.0f);
    g.Put(small + hud::kPaneFlags, std::uint32_t{0});   // (hidden by its visible bit)
    CHECK_FALSE(log.CornerBusy(g, 3200, &said));
    ui::SetChatLogMark(0);
}

namespace {
// Location_00 with its N_Small_00 found and showing (state 2, visible, own 1, drawn 1) at 1000; the pane back.
std::uint64_t CornerShowing(FakeGame& g, cl::Log& log, std::vector<std::string>& said) {
    constexpr std::uint64_t kLoc = 0x93200000, kLocLayout = 0x94200000;
    g.Put(kLoc, std::uint64_t{0x84000000});
    g.Put(kLoc + ui::addr::kScreenLayout, kLocLayout);
    g.Put(kLoc + ui::addr::kScreenState, std::uint8_t{2});
    g.layout_panes[kLocLayout] = {"RootPane", "N_Small_00"};
    g.Put(kManager + ui::addr::kUiCount, std::uint32_t{3});
    g.Put(kScreens + 16, kLoc);
    const std::uint64_t small = g.Pane(kLocLayout, "N_Small_00");
    g.Put(small + hud::kPaneFlags, std::uint32_t{1});
    g.Put(small + hud::kPaneDrawnAlpha, 1.0f);
    g.Put(small + hud::kPaneOwnAlpha, 1.0f);
    CHECK(log.CornerBusy(g, 1000, &said));
    return small;
}
bool Said(const std::vector<std::string>& said, const char* s) {
    for (const auto& l : said) {
        if (l.find(s) != std::string::npos) return true;
    }
    return false;
}
}  // namespace

TEST_CASE("chat log P4: a stale drawn alpha (bit 3, own 0, +0x78 still 1) is not shown") {
    FakeGame g;
    ui::SetChatLogMark(MarkIn(g));
    cl::Log log;
    std::vector<std::string> said;
    const std::uint64_t small = CornerShowing(g, log, said);
    g.Put(small + hud::kPaneFlags, std::uint32_t{1u | hud::kOwnAlphaUsed});
    CHECK(log.CornerBusy(g, 1100, &said));        // (bit 3, own 1: drawn as +0x78)
    g.Put(small + hud::kPaneOwnAlpha, 0.0f);      // (the title hid: own 0, +0x78 left at 1 by the last calc)
    CHECK_FALSE(log.CornerBusy(g, 1200, &said));
    CHECK(Said(said, "N_Small_00 not shown (screen state 2"));
    g.Put(small + hud::kPaneFlags, std::uint32_t{1});   // (no bit 3: drawn x own = 0)
    CHECK_FALSE(log.CornerBusy(g, 1300, &said));
    ui::SetChatLogMark(0);
}

TEST_CASE("chat log P4: the corner's screen closed (state 0) is not shown, whatever its pane says") {
    FakeGame g;
    ui::SetChatLogMark(MarkIn(g));
    cl::Log log;
    std::vector<std::string> said;
    CornerShowing(g, log, said);
    g.Put(std::uint64_t{0x93200000} + ui::addr::kScreenState, std::uint8_t{0});
    CHECK_FALSE(log.CornerBusy(g, 1100, &said));
    CHECK(Said(said, "N_Small_00 not shown (screen state 0"));
    g.Put(std::uint64_t{0x93200000} + ui::addr::kScreenState, std::uint8_t{3});   // (closing: still drawn)
    CHECK(log.CornerBusy(g, 1200, &said));
    ui::SetChatLogMark(0);
}

TEST_CASE("chat log P4: a pane shown past kYieldMaxMs is ignored until it reads not-shown once") {
    FakeGame g;
    ui::SetChatLogMark(MarkIn(g));
    cl::Log log;
    std::vector<std::string> said;
    const std::uint64_t small = CornerShowing(g, log, said);   // (shows from 1000)
    CHECK(log.CornerBusy(g, 1000 + cl::Corner::kYieldMaxMs - 1, &said));
    CHECK_FALSE(Said(said, "ignored"));
    CHECK_FALSE(log.CornerBusy(g, 1000 + cl::Corner::kYieldMaxMs, &said));
    CHECK(Said(said, "N_Small_00 held too long: ignored"));
    CHECK_FALSE(log.CornerBusy(g, 20000, &said));   // (still held: still ignored)
    g.Put(small + hud::kPaneDrawnAlpha, 0.0f);      // (one not-shown read)
    CHECK_FALSE(log.CornerBusy(g, 20100, &said));
    g.Put(small + hud::kPaneDrawnAlpha, 1.0f);      // (a new title: counts again, its own 6 s)
    CHECK(log.CornerBusy(g, 20200, &said));
    CHECK(log.CornerBusy(g, 20200 + cl::Corner::kYieldMaxMs - 1, &said));
    CHECK_FALSE(log.CornerBusy(g, 20200 + cl::Corner::kYieldMaxMs, &said));
    ui::SetChatLogMark(0);
}

// design-chat-global-private-0143 P3 -------------------------------------------------------------------------------

TEST_CASE("chat log P3: FLAG OFF = 0.14.2's routing: notices on the banner, every chat line in the chat window") {
    for (const bool whisper : {false, true}) {
        for (const bool mine : {false, true}) {
            ui::ChatIn chat{"Saria: hi", false, 0, 0, whisper, mine};
            CHECK(cl::RouteOf(chat, true, false) == cl::Route{false, true, false});
            CHECK(cl::RouteOf(chat, false, false) == cl::Route{true, false, false});   // (no CoopTalk_00: the banner)
        }
    }
    const ui::ChatIn notice{"Saria joined", true, 0, 0};
    CHECK(cl::RouteOf(notice, true, false) == cl::Route{true, false, false});
    CHECK(cl::RouteOf(notice, false, false) == cl::Route{true, false, false});
}

TEST_CASE("chat log P3: log on: the room's chat and ours in the log, a private line to us in the chat window only") {
    const ui::ChatIn all{"Saria: hi", false, 0, 0};
    const ui::ChatIn own{"you: hi", false, 0, 0, false, false};
    const ui::ChatIn to_us{"Saria: hi", false, 0, 0, true, false};
    const ui::ChatIn ours{"you -> Saria: hi", false, 0, 0, true, true};
    const ui::ChatIn notice{"Saria joined", true, 0, 0};
    CHECK(cl::RouteOf(all, true, true) == cl::Route{false, false, true});
    CHECK(cl::RouteOf(own, true, true) == cl::Route{false, false, true});
    CHECK(cl::RouteOf(ours, true, true) == cl::Route{false, false, true});    // (the sender sees its own in the log)
    CHECK(cl::RouteOf(to_us, true, true) == cl::Route{false, true, false});   // (never in the passive rows)
    CHECK(cl::RouteOf(to_us, false, true) == cl::Route{true, false, false});  // (no chat window: the banner)
    CHECK(cl::RouteOf(notice, true, true) == cl::Route{true, false, false});  // (notices stay on the banner)
}

TEST_CASE("chat log P3: a private line in the chat window: the sender on the plate, (to ...) for a seat or ours") {
    CHECK(cl::TalkText("Saria -> you: hi there", true) == "Saria: hi there");
    CHECK(cl::TalkText("Saria -> Mido: hi", true) == "Saria: (to Mido) hi");
    CHECK(cl::TalkText("you -> Saria: hi", true) == "you: (to Saria) hi");
    CHECK(cl::TalkText("Saria: a -> b: c", false) == "Saria: a -> b: c");   // (the room's line: as it is)
    CHECK(cl::TalkText("Saria: hi", true) == "Saria: hi");                  // (no arrow: as it is)
    CHECK(cl::TalkText("odd", true) == "odd");
}

TEST_CASE("chat log P3: the typing line under the rows, its end shown with the caret, red after a refusal") {
    const cl::Row r = cl::TypingRow("All", "hello", false, "(not sent)", 0x3366FF);
    CHECK(r.text == "All: hello_");
    CHECK(r.colour == 0x3366FFu);
    CHECK(r.y == doctest::Approx(cl::kTypingY));
    CHECK(r.y < cl::kLowestY);
    CHECK(r.x == doctest::Approx(cl::RowX(r.text)));
    const cl::Row f = cl::TypingRow("To Saria", "hello", true, "(not sent)", 0x3366FF);
    CHECK(f.text == "To Saria: hello_ (not sent)");
    CHECK(f.colour == ui::kFailedColour);
    std::string longer;
    for (int i = 0; i < 40; ++i) longer += "word" + std::to_string(i) + " ";
    longer += "END";
    const cl::Row l = cl::TypingRow("All", longer, false, "(not sent)", 0);
    CHECK(ui::Width(l.text) <= cl::kRowWidth);
    CHECK(l.text.rfind("All: ...", 0) == 0);
    CHECK(l.text.size() >= 4);
    CHECK(l.text.substr(l.text.size() - 4) == "END_");   // (the end, where the caret is)
}
