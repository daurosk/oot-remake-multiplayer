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
        for (const char* p : {"Pa_CoopChatBg_0", "Pa_CoopChatScroll_0", "Pa_CoopChatInput_0"}) chat.insert(p);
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
    CHECK(rows[0].text == "f: 6");
    CHECK(rows[0].y == doctest::Approx(cl::kLowestY));
    CHECK(rows[4].text == "b: 2");
    CHECK(rows[4].y == doctest::Approx(cl::kLowestY + 4 * cl::kRowGap));
    CHECK(rows[0].colour == 0x40a0ffu);
    std::string longer = "g:";
    for (int i = 0; i < 200; ++i) longer += " word";
    auto more = lines;
    more.push_back({longer, 0, 6500});
    const auto r2 = cl::Plan(more, 7000, {});
    REQUIRE(r2.size() == 5);   // (3 rows of g, then f and e whole; d does not fit)
    CHECK(r2[2].text.substr(0, 2) == "g:");   // (its first row highest)
    CHECK(r2[3].text == "f: 6");
    CHECK(r2[4].text == "e: 5");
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

TEST_CASE("chat log: the flag is LICHII_COOP_CHAT_LOG=1 only") {
    CHECK(cl::FlagOn("1"));
    CHECK_FALSE(cl::FlagOn(""));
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
    CHECK(g.texts["Pa_CoopChatText_0/T_Text_00"] == "you: yo");
    CHECK(g.texts["Pa_CoopChatText_1/T_Text_00"] == "Saria: hi");
    CHECK(g.texts["Pa_CoopChatText_1/T_Text_01"] == "Saria: hi");
    const std::uint64_t row0 = g.Pane(kChatLayout, "Pa_CoopChatText_0");
    CHECK(g.shown[row0] == 1);
    CHECK(g.alpha[row0] == 0.0f);   // (shown dark the first step)
    CHECK(g.shown.count(g.Pane(kChatLayout, "Pa_CoopChatText_2")) == 0);   // (no third row)
    log.Step(g, rows, 1233, &said);
    CHECK(g.alpha[row0] == 1.0f);   // (lit)
    // (the boot line once the screen is open, state 2)
    const auto has = [&](const char* s) {
        for (const auto& l : said) {
            if (l.find(s) != std::string::npos) return true;
        }
        return false;
    };
    CHECK(has("CoopChat_00 found, 19 parts, open states"));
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
    CHECK(g.closes.empty());
    log.Step(g, {}, 20033, &said);
    REQUIRE(g.closes.size() == 1);
    CHECK(g.closes[0] == kChat);
    CHECK_FALSE(log.open());
    CHECK(g.State(kTalk) == 0);   // (the chat window never opened or closed by the log)
    ui::SetChatLogMark(0);
}
