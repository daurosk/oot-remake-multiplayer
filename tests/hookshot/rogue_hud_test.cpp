// SPDX-License-Identifier: GPL-3.0-or-later
// Trial of Courage P2 (design-rogue-levelup): the run HUD (hookshot/src/coop_rogue_hud.h) and the result card
// (coop_rogue_result.h): their texts (and that they fit, Width), the card's pad and make rule, and the shared text
// screen against a pretend game: made with our own pane, opened, written (never into the slot a pane shows), closed,
// unloaded; nothing called while nothing is asked.
#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "coop_form_swap_screen.h"
#include "coop_rogue_hud.h"
#include "coop_rogue_result.h"
#include "coop_rogue_screens.h"
#include "coop_native_icon.h"
#include "coop_party_hud.h"
#include "coop_ui_heap.h"

namespace {

namespace nui = CoopNativeUi;
namespace rs = CoopRogueScreens;
namespace hud = CoopRogueHud;
namespace res = CoopRogueResult;
namespace fsa = CoopFormSwapScreen::addr;

constexpr std::uint64_t kMain = 0x80020000;
constexpr std::uint64_t kBlock = 0x90000000, kGlobal = 0x91000000, kManager = 0x91100000, kUiGlobal = 0x91200000,
                        kUiManager = 0x91300000, kScreens = 0x92000000, kOurs = 0x93000000, kLayout = 0x94000000,
                        kOpenFn = 0x804d6100, kCloseFn = 0x802f6990;
constexpr const char* kBuild = "e0f3ccfaf50065ae4ea01eb5aeb13b1a45da3348";

std::uint64_t At(std::uint64_t off) { return kMain + off; }

std::uint64_t PaneOf(const std::string& name) {
    std::uint64_t h = 0;
    for (char c : name) h = (h * 31 + static_cast<unsigned char>(c)) & 0xffffff;
    return 0x98000000 + h * 0x100;
}

struct FakeGame final : nui::Game {
    std::map<std::uint64_t, std::uint8_t> mem;
    struct Made {
        std::uint64_t function;
        std::array<std::uint64_t, 5> x;
    };
    std::vector<Made> calls;
    std::map<std::uint64_t, std::string> texts;        // text pane -> what it shows
    std::map<std::uint64_t, std::uint64_t> shown_ref;  // text pane -> the Ref it points at
    bool made = false;
    int pending_fill = -1;
    std::uint64_t next_block = kBlock;

    FakeGame() {
        nui::SetSceneLoading(false);
        nui::SetRunningScreens(std::vector<std::uint64_t>{}, true);
        for (const auto& [off, word] : rs::addr::kWords) Put<std::uint32_t>(At(off), word);
        Put<std::uint64_t>(At(rs::addr::kManagerSlot), kGlobal);
        Put<std::uint64_t>(kGlobal, kManager);
        Put<std::uint64_t>(At(nui::addr::kUiManagerGot), kUiGlobal);
        Put<std::uint64_t>(kUiGlobal, kUiManager);
        Put<std::uint64_t>(kUiManager + nui::addr::kUiScreens, kScreens);
        Put<std::uint64_t>(At(nui::addr::kInfoVtable) + 5 * 8, kOpenFn);
        Put<std::uint64_t>(At(nui::addr::kInfoVtable) + 6 * 8, kCloseFn);
        Put<std::uint64_t>(kOurs, At(nui::addr::kInfoVtable));
        Put<std::uint8_t>(kOurs + nui::addr::kScreenState, 0);
        Put<std::int8_t>(kOurs + nui::addr::kScreenRequest, 0);
        Put<std::uint64_t>(kOurs + nui::addr::kScreenLayout, kLayout);
        List();
    }
    void List() {
        std::vector<std::uint64_t> s;
        if (made) s.push_back(kOurs);
        Put<std::uint32_t>(kUiManager + nui::addr::kUiCount, static_cast<std::uint32_t>(s.size()));
        for (std::size_t i = 0; i < s.size(); ++i) Put<std::uint64_t>(kScreens + i * 8, s[i]);
    }
    void Frame() {
        if (pending_fill > 0 && --pending_fill == 0) {
            made = true;
            List();
        }
        if (mem[kOurs + nui::addr::kScreenState] == 3) Put<std::uint8_t>(kOurs + nui::addr::kScreenState, 0);
    }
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
    std::string Text(std::uint64_t a) {
        std::string s;
        for (char c; Read(a + s.size(), &c, 1) && c != 0;) s.push_back(c);
        return s;
    }
    template <typename T>
    void Put(std::uint64_t a, T v) {
        Write(a, &v, sizeof v);
    }
    std::optional<std::uint64_t> Call(std::uint64_t f, const std::array<std::uint64_t, 5>& x) override {
        calls.push_back({f, x});
        if (f == At(nui::addr::kMalloc)) {
            const std::uint64_t b = next_block;
            next_block += 0x10000;
            return b;
        }
        if (f == At(fsa::kFindPane)) {
            const std::string name = Text(x[1]);
            if (x[0] != kLayout || name.rfind("T_", 0) != 0) return 0;
            Put<std::uint32_t>(PaneOf(name) + fsa::kPaneFlags, 2u << 22);
            return PaneOf(name);
        }
        if (f == At(fsa::kPaneSetMsg)) {
            std::uint64_t text = 0;
            Read(x[1], &text, sizeof text);
            texts[x[0]] = Text(text);
            shown_ref[x[0]] = x[1];
            return 1;
        }
        if (f == At(rs::addr::kMake)) {
            pending_fill = 1;
            return 0;
        }
        if (f == At(rs::addr::kUnload)) {
            made = false;
            List();
            return 0;
        }
        if (f == kOpenFn) Put<std::uint8_t>(x[0] + nui::addr::kScreenState, nui::addr::kStateOpen);
        if (f == kCloseFn) Put<std::uint8_t>(x[0] + nui::addr::kScreenState, 3);
        return 0;
    }
    std::uint64_t Main() const override { return kMain; }
    std::size_t Count(std::uint64_t f) const {
        return static_cast<std::size_t>(std::count_if(calls.begin(), calls.end(), [&](const Made& m) { return m.function == f; }));
    }
};

CoopRogue::RunInfo Run(std::uint16_t wave, std::uint16_t level, std::uint32_t xp, std::uint32_t need,
                       std::uint32_t kills, std::uint32_t ms) {
    CoopRogue::RunInfo r;
    r.state = CoopRogue::RunState::waves;
    r.wave = wave;
    r.party_level = level;
    r.xp = xp;
    r.xp_need = need;
    r.kills = kills;
    r.elapsed_ms = ms;
    return r;
}

}  // namespace

TEST_CASE("rogue hud: clock, wave, level and my picks") {
    CHECK(hud::Clock(0) == "0:00");
    CHECK(hud::Clock(754999) == "12:34");
    CHECK(hud::Clock(3723000) == "1:02:03");
    const auto t = hud::TextsFor(Run(7, 5, 34, 60, 0, 754000), {"Bomb Bloom 2", "Heart Container 1"}, {});
    REQUIRE(t.size() == hud::Panes().size());
    CHECK(t[0] == "12:34");
    CHECK(t[1] == "Wave 7   Level 5   34 / 60");
    CHECK(t[2].empty());   // (fix-trial-level-bar-0152: the level bar's place)
    CHECK(t[3] == "Bomb Bloom 2, Heart Container 1");
    CHECK(hud::TextsFor(Run(0, 0, 0, 6, 0, 0), {}, {})[1] == "Get ready!   Level 1   0 / 6");   // (the countdown)
    CHECK(hud::Panes() == std::vector<std::string>{"T_NumLoop_00", "T_RogueHud_00", "T_RogueHud_01", "T_RogueHud_02"});
}

TEST_CASE("rogue hud: who is choosing while my world waits, in place of the wave") {
    const auto run = Run(7, 5, 34, 60, 0, 754000);
    const auto line = [&](std::vector<std::string> names) {
        const auto t = hud::TextsFor(run, {"Bomb Bloom 2"}, {}, std::nullopt,
                                     {hud::Status::Kind::choosing, std::move(names)});
        CHECK(t[0] == "12:34");   // (the other lines as ever)
        CHECK(t[2].empty());
        CHECK(t[3] == "Bomb Bloom 2");
        CHECK(nui::Width(t[1]) <= hud::kLineWidth);
        const std::string level = "   Level 5   34 / 60";
        REQUIRE(t[1].size() > level.size());
        CHECK(t[1].substr(t[1].size() - level.size()) == level);
        return t[1].substr(0, t[1].size() - level.size());
    };
    CHECK(line({"Saria"}) == "Saria is choosing");
    CHECK(line({"Saria", "Ruto"}) == "Saria, Ruto are choosing");
    CHECK(line(std::vector<std::string>(3, std::string(30, 'W'))) == "3 players are choosing");
    CHECK(line({}) == "Wave 7");
    CHECK(line({"On"}) == "On is choosing");   // (a name is no word of a table)
    CHECK(hud::TextsFor(run, {}, {}, std::nullopt, hud::Status{})[1] == "Wave 7   Level 5   34 / 60");
}

TEST_CASE("rogue hud: who the gather waits for") {
    using K = hud::Status::Kind;
    const auto run = Run(0, 0, 0, 6, 0, 0);
    const auto of = [&](std::vector<std::string> names, int count) {
        const auto t = hud::TextsFor(run, {}, {}, 0, {K::gather, std::move(names), count});
        REQUIRE(t.size() == hud::Panes().size());
        CHECK(t[0].empty());   // (no clock, no level, no picks yet)
        CHECK(t[3].empty());
        CHECK(nui::Width(t[2]) <= hud::kLineWidth);
        return t[1] + "|" + t[2];
    };
    CHECK(of({}, 0) == "Get ready!|");
    CHECK(of({"Saria"}, 1) == "Waiting for Saria|");
    CHECK(of({}, 1) == "Waiting for 1 player|");             // (a seat of this PC: no name)
    CHECK(of({"Saria", "Ruto"}, 2) == "Waiting for 2 players|Saria, Ruto");
    CHECK(of({"Saria"}, 3) == "Waiting for 3 players|Saria");   // (with her two seats)
    CHECK(of(std::vector<std::string>(20, std::string(20, 'W')), 20).rfind("Waiting for 20 players|", 0) == 0);
}

TEST_CASE("rogue hud: a joiner's wait for the next wave") {
    using K = hud::Status::Kind;
    const auto run = Run(7, 5, 34, 60, 0, 754000);
    auto t = hud::TextsFor(run, {}, {}, 0, {K::joining});
    CHECK(t == std::vector<std::string>{"12:34", "Wave 7", "You join at the next wave", ""});
    t = hud::TextsFor(run, {}, {}, 0, {K::joining, {"Saria"}});
    CHECK(t == std::vector<std::string>{"12:34", "Saria is choosing", "You join at the next wave", ""});
}

TEST_CASE("rogue hud: a shrine's line stands in place of the wave (design-trial-six-merge-0153)") {
    using K = hud::Status::Kind;
    const auto run = Run(7, 5, 34, 60, 0, 754000);
    hud::Status s{.kind = K::shrine, .line = "Shrine of Power 60 %"};
    const auto t = hud::TextsFor(run, {"Bomb Bloom 2"}, {}, std::nullopt, s);
    CHECK(t == std::vector<std::string>{"12:34", "Shrine of Power 60 %   Level 5   34 / 60", "", "Bomb Bloom 2"});
    s.line.clear();
    CHECK(hud::TextsFor(run, {}, {}, std::nullopt, s)[1] == "Wave 7   Level 5   34 / 60");
    s.line = std::string(400, 'W');
    CHECK(nui::Width(hud::TextsFor(run, {}, {}, std::nullopt, s)[1]) <= hud::kLineWidth);
}

TEST_CASE("rogue hud: up from my arrival in the arena to the end of the waves") {
    using S = CoopRogue::RunState;
    for (const S s : {S::idle, S::gather, S::countdown, S::waves, S::over, S::result, S::leaving}) {
        CHECK(hud::Want(s, true, false, false) == (s == S::gather || s == S::countdown || s == S::waves));
        CHECK(hud::Want(s, false, true, false) == (s == S::waves));   // (a joiner)
        CHECK_FALSE(hud::Want(s, false, true, true));                 // (who left)
        CHECK_FALSE(hud::Want(s, false, false, false));               // (on my way)
    }
}

TEST_CASE("rogue hud: a long picks line fits its width, the rest as +N") {
    std::vector<std::string> many;
    for (int i = 0; i < 30; ++i) many.push_back("Great Fairy's Defence " + std::to_string(i % 3 + 1));
    const std::string line = hud::Fit(many, hud::kLineWidth);
    CHECK(nui::Width(line) <= hud::kLineWidth);
    REQUIRE(line.rfind(" +") != std::string::npos);
    const int rest = std::stoi(line.substr(line.rfind(" +") + 2));
    const auto shown = static_cast<int>(std::count(line.begin(), line.end(), ',')) + 1;
    CHECK(shown + rest == 30);
    CHECK(hud::Fit({}, hud::kLineWidth).empty());
    CHECK(hud::Fit({std::string(400, 'W')}, hud::kLineWidth) == "+1");   // (not even one fits)
}

TEST_CASE("rogue result: the run line and one line per player, +N past the lines") {
    const auto run = Run(7, 6, 0, 0, 85, 754000);
    const res::Action host{res::Role::chooser, true, true};
    auto t = res::TextsFor(run, {{"Saria", 5}, {"Link", 3}}, {}, host);
    REQUIRE(t.size() == res::Panes().size());
    CHECK(t[0] == "Wave 7   Time 12:34   Defeated 85   Level 6");
    CHECK(t[1] == "Saria: 5 picks");
    CHECK(t[2] == "Link: 3 picks");
    CHECK(t[3].empty());
    CHECK(t[4].empty());
    CHECK(t[5].empty());   // (no feat done in this run)
    CHECK(t[6] == "A: Again   B: Back");
    t = res::TextsFor(run, {{"Saria", 5}}, {}, host, "Feats: Reach wave 10 (+2 more)");
    CHECK(t[5] == "Feats: Reach wave 10 (+2 more)");
    CHECK(t[6] == "A: Again   B: Back");
    // (the pane of each text: the feats' own, new one stands over the buttons' line, which keeps its number)
    CHECK(res::Panes() == std::vector<std::string>{"T_Text_00", "T_RogueResult_00", "T_RogueResult_01", "T_RogueResult_02",
                                                   "T_RogueResult_03", "T_RogueResult_05", "T_RogueResult_04"});
    const auto of = [&](std::size_t n) { return res::TextsFor(run, std::vector<res::Player>(n, {"P", 1}), {}, host); };
    for (const std::size_t n : {std::size_t{0}, std::size_t{1}, std::size_t{4}, std::size_t{5}, std::size_t{9}}) {
        CHECK(of(n).size() == res::Panes().size());
        CHECK(of(n).back() == "A: Again   B: Back");   // (always the last line)
    }
    CHECK(of(4)[4] == "P: 1 picks");      // (four fit the four lines)
    CHECK(of(5)[3] == "P: 1 picks");
    CHECK(of(5)[4] == "+2 more");
    CHECK(of(9)[4] == "+6 more");
    t = res::TextsFor(run, {{std::string(300, 'M'), 2}}, {}, host);
    CHECK(nui::Width(t[1]) <= res::kLineWidth);
    CHECK(t[1].size() > 10);
    CHECK(t[1].substr(t[1].size() - 9) == ": 2 picks");
    CHECK(nui::Width(t[0]) <= res::kLineWidth);
    // design-trial-hero-kits-0153: a hero kit after the name, none for the Starter kit; a wide name is cut, not the kit
    t = res::TextsFor(run, {{"Saria", 5, "Bombs"}, {"Link", 3, ""}, {std::string(300, 'M'), 2, "Sticks / Hammer"}}, {}, host);
    CHECK(t[1] == "Saria (Bombs): 5 picks");
    CHECK(t[2] == "Link: 3 picks");
    CHECK(nui::Width(t[3]) <= res::kLineWidth);
    CHECK(t[3].ends_with("M (Sticks / Hammer): 2 picks"));
}

TEST_CASE("rogue result: the shrines the run filled end its line (design-trial-arena-shrines-0153)") {
    CHECK(res::ShrineTail(0, "shrine", "shrines").empty());
    CHECK(res::ShrineTail(1, "shrine", "shrines") == ", 1 shrine");
    CHECK(res::ShrineTail(3, "shrine", "shrines") == ", 3 shrines");
    res::Words words;
    words.shrines = res::ShrineTail(3, "shrine", "shrines");
    const auto first = [&words](const CoopRogue::RunInfo& run) { return res::TextsFor(run, {}, words, {})[0]; };
    CHECK(first(Run(7, 6, 0, 0, 85, 754000)) == "Wave 7   Time 12:34   Defeated 85   Level 6, 3 shrines");
    CHECK(nui::Width(first(Run(99, 50, 0, 0, 65535, 35999000))) <= res::kLineWidth);
    CHECK(first(Run(99, 50, 0, 0, 65535, 35999000)).ends_with(", 3 shrines"));   // (a long run still has room for it)
    words.shrines = std::string(400, 'W');   // (a language too wide: the run's numbers stay whole)
    CHECK(first(Run(7, 6, 0, 0, 85, 754000)) == "Wave 7   Time 12:34   Defeated 85   Level 6");
}

TEST_CASE("rogue result: the last line says what to press, by who may choose") {
    using R = res::Role;
    const auto line = [](R role, bool ready, bool again = true) { return res::ActionLine({}, {role, ready, again}); };
    CHECK(line(R::chooser, true) == "A: Again   B: Back");
    CHECK(line(R::chooser, false).empty());               // (the run is over, its result not there yet)
    CHECK(line(R::chooser, true, false) == "B: Back");    // (an owner its session names a guest)
    CHECK(line(R::guest, true) == "The host chooses Again or Back.   A: Close   B: Back");
    CHECK(nui::Width(line(R::guest, true)) <= res::kLineWidth);
    CHECK(line(R::guest, false) == "A: Close");           // (his record comes with the result)
    CHECK(line(R::orphan, true) == "A: Close   B: Back");
    res::Words wide;
    wide.host = std::string(200, 'W');
    CHECK(res::ActionLine(wide, {R::guest, true, true}) == "A: Close   B: Back");
}

TEST_CASE("rogue result: the owner's A and B choose once each press, only at the result, and leave the card open") {
    using C = res::Choice;
    res::Pad pad;
    std::int32_t stick[4] = {};
    const res::Action over{res::Role::chooser, false, true}, result{res::Role::chooser, true, true};
    pad.Open(0, over);
    CHECK(pad.OnPad(0, stick, 5000) == 0);
    CHECK(pad.OnPad(res::kPadB, stick, 5016) == 0);       // (mashed while the run is over: nothing)
    CHECK(pad.TakeChoice() == C::none);
    pad.SetAction(result);
    CHECK(pad.OnPad(res::kPadB, stick, 5032) == 0);       // (still held as the result comes: nothing)
    CHECK(pad.TakeChoice() == C::none);
    CHECK(pad.OnPad(0, stick, 5048) == 0);
    CHECK(pad.OnPad(res::kPadA, stick, 5064) == 0);
    CHECK(pad.OnPad(res::kPadA, stick, 5080) == 0);
    CHECK(pad.TakeChoice() == C::again);
    CHECK(pad.TakeChoice() == C::none);
    CHECK(pad.OnPad(res::kPadA, stick, 5096) == 0);       // (held: not again)
    CHECK(pad.TakeChoice() == C::none);
    CHECK(pad.IsOpen());                                  // (a refused Again: the card and B are still there)
    CHECK_FALSE(pad.TakeClosed());
    CHECK(pad.OnPad(res::kPadA | res::kPadB, stick, 5112) == 0);
    CHECK(pad.TakeChoice() == C::back);
    pad.Close();                                          // (the run left the result)
    CHECK(pad.OnPad(res::kPadB, stick, 5128) == 0);       // (that B swings no sword)
    CHECK(pad.OnPad(0, stick, 5144) == 0);
    CHECK(pad.OnPad(res::kPadB, stick, 5160) == res::kPadB);
}

TEST_CASE("rogue result: an owner that is no host has B alone, the guard holds for B too") {
    using C = res::Choice;
    res::Pad pad;
    std::int32_t stick[4] = {};
    pad.Open(1000, {res::Role::chooser, true, false});
    CHECK(pad.OnPad(0, stick, 1016) == 0);
    CHECK(pad.OnPad(res::kPadB, stick, 1032) == 0);       // (in the guard)
    CHECK(pad.OnPad(res::kPadB, stick, 1000 + CoopRoguePick::kGuardMs) == 0);
    CHECK(pad.TakeChoice() == C::none);
    CHECK(pad.OnPad(res::kPadA, stick, 3000) == 0);
    CHECK(pad.TakeChoice() == C::none);
    CHECK(pad.IsOpen());
    CHECK(pad.OnPad(res::kPadB, stick, 3016) == 0);
    CHECK(pad.TakeChoice() == C::back);
}

TEST_CASE("rogue result: a guest's A only closes, his B closes and leaves, the same with the owner gone") {
    using C = res::Choice;
    for (const res::Role role : {res::Role::guest, res::Role::orphan}) {
        for (const std::uint64_t button : {res::kPadA, res::kPadB}) {
            res::Pad pad;
            std::int32_t stick[4] = {};
            pad.Open(0, {role, true, true});
            CHECK(pad.OnPad(0, stick, 5000) == 0);
            CHECK(pad.OnPad(button, stick, 5016) == 0);
            CHECK_FALSE(pad.IsOpen());
            CHECK(pad.TakeClosed());
            CHECK(pad.TakeChoice() == (button == res::kPadA ? C::none : C::leave));
            CHECK(pad.OnPad(button, stick, 5032) == 0);   // (held over the close)
            CHECK(pad.OnPad(0, stick, 5048) == 0);
            CHECK(pad.OnPad(button, stick, 5064) == button);
        }
    }
}

TEST_CASE("rogue result: a guest's B before the result does nothing (his record is not written yet), his A closes") {
    using C = res::Choice;
    res::Pad pad;
    std::int32_t stick[4] = {};
    pad.Open(0, {res::Role::guest, false, true});
    CHECK(pad.OnPad(0, stick, 5000) == 0);
    CHECK(pad.OnPad(res::kPadB, stick, 5016) == 0);
    CHECK(pad.IsOpen());
    pad.SetAction({res::Role::guest, true, true});
    CHECK(pad.OnPad(res::kPadB, stick, 5032) == 0);       // (still held as the result comes: nothing)
    CHECK(pad.IsOpen());
    CHECK(pad.TakeChoice() == C::none);
    CHECK(pad.OnPad(0, stick, 5048) == 0);
    CHECK(pad.OnPad(res::kPadB, stick, 5064) == 0);
    CHECK(pad.TakeClosed());
    CHECK(pad.TakeChoice() == C::leave);
    pad.Open(6000, {res::Role::guest, false, true});
    CHECK(pad.OnPad(0, stick, 9000) == 0);
    CHECK(pad.OnPad(res::kPadA, stick, 9016) == 0);
    CHECK(pad.TakeClosed());
    CHECK(pad.TakeChoice() == C::none);
}

TEST_CASE("rogue result: the card lists the players of the run, not of the session") {
    using CoopRogue::Phase;
    const auto me = [](Phase phase, std::uint16_t out = 0) {
        CoopRogue::MeInfo m;
        m.phase = phase;
        m.out_run = out;
        return m;
    };
    const std::uint32_t run = 77;
    const std::uint16_t out = CoopRogue::OutTag(run);
    res::InRun in;
    // 2 plays (with the split-screen seat 6), 3 never joined, 4 is on the way, 5 and 7 leave later, 8 has an older game
    res::See(in, {{2, me(Phase::in_arena), {6}}, {3, me(Phase::idle, out), {}}, {4, me(Phase::travelling), {}},
                  {5, me(Phase::in_arena), {}}, {7, me(Phase::in_arena), {}}, {8, std::nullopt, {}}}, run);
    CHECK(res::OnCard(in, 2, 0));         // (in the run with no pick yet: listed)
    CHECK(res::OnCard(in, 6, 0));
    CHECK_FALSE(res::OnCard(in, 3, 0));
    CHECK_FALSE(res::OnCard(in, 3, 4));   // (a picks value left from an earlier run)
    CHECK_FALSE(res::OnCard(in, 4, 0));
    CHECK_FALSE(res::OnCard(in, 8, 0));
    CHECK(res::OnCard(in, 5, 0));
    res::See(in, {{5, me(Phase::idle, out), {}}, {7, me(Phase::idle, out), {}}, {2, me(Phase::result_seen), {6}}}, run);
    CHECK_FALSE(res::OnCard(in, 5, 0));   // (left with no pick)
    CHECK(res::OnCard(in, 7, 3));         // (left after three: his line stays)
    CHECK(res::OnCard(in, 2, 0));         // (his result came first: still a player of the run)
    CHECK(res::OnCard(in, 6, 0));
    res::See(in, {{5, me(Phase::in_arena), {}}}, run);
    CHECK(res::OnCard(in, 5, 0));         // (back by Rejoin run)
}

TEST_CASE("rogue result: made only after the pick screen and the HUD are gone, not over the game's Game Over") {
    using St = rs::State;
    CHECK_FALSE(res::Want(false, St::none, St::none, St::none, false));
    CHECK(res::Want(true, St::none, St::none, St::none, false));
    CHECK_FALSE(res::Want(true, St::none, St::made, St::none, false));     // (pick still made)
    CHECK_FALSE(res::Want(true, St::none, St::none, St::closing, false));  // (HUD being unloaded)
    CHECK_FALSE(res::Want(true, St::none, St::none, St::none, true));      // (the game's own Game Over up)
    CHECK(res::Want(true, St::made, St::none, St::none, true));            // (made: stays)
    CHECK_FALSE(res::Want(false, St::made, St::none, St::none, false));    // (the run left over/result: unloaded)
}

// The card opened at 0 and its guard over (fix-trial-pick-press-guard-0153).
constexpr std::uint64_t kLater = CoopRoguePick::kGuardMs;

TEST_CASE("rogue result: the card's pad holds everything, A closes it, that A stays held until let go") {
    res::Pad pad;
    std::int32_t stick[4] = {5, 6, 7, 8};
    CHECK(pad.OnPad(0x3, stick, kLater) == 0x3);   // (closed: as it came)
    CHECK(stick[0] == 5);
    pad.Open(0);
    CHECK(pad.OnPad(res::kPadA, stick, kLater) == 0);   // (an A held from before: does not close)
    CHECK(pad.IsOpen());
    CHECK(stick[0] == 0);
    CHECK(pad.OnPad(1ull << 12, stick, kLater) == 0);
    CHECK(pad.OnPad(res::kPadA, stick, kLater) == 0);   // (pressed now: closes)
    CHECK_FALSE(pad.IsOpen());
    CHECK(pad.TakeClosed());
    CHECK_FALSE(pad.TakeClosed());
    CHECK(pad.OnPad(res::kPadA | 0x2, stick, kLater) == 0x2);   // (the closing A held)
    CHECK(pad.OnPad(0, stick, kLater) == 0);
    CHECK(pad.OnPad(res::kPadA, stick, kLater) == res::kPadA);   // (a new A is Link's)
}

// fix-form-held-rearm-0144 F1: a button held over the card's close (the stick click, B, ...) is no new press.
TEST_CASE("rogue result F1: buttons held over the A close stay held until each is let go") {
    constexpr std::uint64_t kB = 1ull << 1, kLS = 1ull << 4;
    res::Pad pad;
    std::int32_t stick[4] = {1, 2, 3, 4};
    pad.Open(0);
    CHECK(pad.OnPad(kLS | kB, stick, kLater) == 0);                 // (open: everything held)
    CHECK(pad.OnPad(kLS | kB | res::kPadA, stick, kLater) == 0);    // A closes it
    CHECK(pad.TakeClosed());
    CHECK_FALSE(pad.IsOpen());
    CHECK(pad.OnPad(kLS | kB, stick, kLater) == 0);                 // (before F1: LS | B reached the forms and Link)
    CHECK(pad.OnPad(kLS, stick, kLater) == 0);                      // B let go, LS still held: still ours
    CHECK(pad.OnPad(kLS | kB, stick, kLater) == kB);                // a NEW B is Link's; LS still ours
    CHECK(pad.OnPad(0, stick, kLater) == 0);                        // all let go
    stick[0] = 9;
    CHECK(pad.OnPad(kLS, stick, kLater) == kLS);                    // a new LS: the game's
    CHECK(stick[0] == 9);                                   // (closed: the sticks as they came)
}

TEST_CASE("rogue result F1 (review): Holding() while a button down at the close is not let go (levels keep the pad then)") {
    constexpr std::uint64_t kB = 1ull << 1;
    res::Pad pad;
    std::int32_t stick[4] = {};
    CHECK_FALSE(pad.Holding());                             // (never opened: levels off = the pad as it came)
    pad.Open(0);
    CHECK(pad.OnPad(kB, stick, kLater) == 0);
    CHECK_FALSE(pad.Holding());                             // (open: not a hold over a close yet)
    CHECK(pad.OnPad(kB | res::kPadA, stick, kLater) == 0);
    CHECK(pad.Holding());                                   // B + A over the close
    CHECK(pad.OnPad(kB, stick, kLater) == 0);
    CHECK(pad.Holding());
    CHECK(pad.OnPad(0, stick, kLater) == 0);
    CHECK_FALSE(pad.Holding());                             // all let go: nothing kept, no dead button
    pad.Open(0);
    CHECK(pad.OnPad(kB, stick, kLater) == 0);
    pad.Close();                                            // (from outside under B)
    CHECK(pad.Holding());
    CHECK(pad.OnPad(0, stick, kLater) == 0);
    CHECK_FALSE(pad.Holding());
}

TEST_CASE("rogue result F1: A alone closes, that A held, a new A is Link's (today's rule)") {
    res::Pad pad;
    std::int32_t stick[4] = {};
    pad.Open(0);
    CHECK(pad.OnPad(0, stick, kLater) == 0);
    CHECK(pad.OnPad(res::kPadA, stick, kLater) == 0);
    CHECK(pad.TakeClosed());
    CHECK(pad.OnPad(res::kPadA, stick, kLater) == 0);
    CHECK(pad.OnPad(0, stick, kLater) == 0);
    CHECK(pad.OnPad(res::kPadA, stick, kLater) == res::kPadA);
}

TEST_CASE("rogue result F1: never opened, every button and the sticks as they came") {
    res::Pad pad;
    for (const std::uint64_t b : std::array<std::uint64_t, 6>{0, res::kPadA, 0x2, 0x10, 0x3FFFFF, ~std::uint64_t{0}}) {
        std::int32_t stick[4] = {-7, 8, -9, 10};
        CHECK(pad.OnPad(b, stick, kLater) == b);
        CHECK(stick[0] == -7);
        CHECK(stick[3] == 10);
    }
    CHECK_FALSE(pad.TakeClosed());
    pad.Close();   // (closed when not open: nothing held)
    std::int32_t stick[4] = {};
    CHECK(pad.OnPad(0x12, stick, kLater) == 0x12);
}

TEST_CASE("rogue result F1: an A held from before the card does not close it, nor is it Link's until let go") {
    res::Pad pad;
    std::int32_t stick[4] = {};
    pad.Open(0);
    for (int i = 0; i < 10; ++i) CHECK(pad.OnPad(res::kPadA, stick, kLater) == 0);
    CHECK(pad.IsOpen());
    CHECK_FALSE(pad.TakeClosed());
    CHECK(pad.OnPad(0, stick, kLater) == 0);
    CHECK(pad.OnPad(res::kPadA, stick, kLater) == 0);
    CHECK(pad.TakeClosed());
}

TEST_CASE("rogue result F1: closed from outside (the run left the result) under a hold: that hold stays held") {
    constexpr std::uint64_t kB = 1ull << 1, kLS = 1ull << 4;
    res::Pad pad;
    std::int32_t stick[4] = {};
    pad.Open(0);
    CHECK(pad.OnPad(kB | kLS, stick, kLater) == 0);
    pad.Close();
    CHECK_FALSE(pad.TakeClosed());                          // (not by A: the result is not taken)
    CHECK(pad.OnPad(kB | kLS, stick, kLater) == 0);
    CHECK(pad.OnPad(kLS, stick, kLater) == 0);
    CHECK(pad.OnPad(0, stick, kLater) == 0);
    CHECK(pad.OnPad(kB | kLS, stick, kLater) == (kB | kLS));
    pad.Open(0);                                             // (opened and closed with no read: nothing held)
    pad.Close();
    CHECK(pad.OnPad(kB, stick, kLater) == kB);
}

TEST_CASE("rogue hud: the text screen made, opened direct, written, never into a shown slot, closed, unloaded") {
    FakeGame g;
    rs::Lifetime life{hud::kScreen, hud::kOwnPane};
    hud::TextScreen screen{"hud", hud::Panes(), nui::addr::kInfoOpenDirect};
    std::uint64_t t = 1000;
    // nothing asked: nothing called
    for (int i = 0; i < 5; ++i, t += 16) {
        screen.Step(g, life.Screen(), std::nullopt, t);
        life.Step(g, false, kBuild, t);
    }
    CHECK(g.calls.empty());
    // asked: made, found by our own pane, opened mode 3, every pane written
    auto texts = hud::TextsFor(Run(1, 1, 0, 6, 0, 0), {}, {});
    for (int i = 0; i < 10 && !screen.IsOpen(); ++i, t += 16) {
        g.Frame();
        screen.Step(g, life.Screen(), life.Now() == rs::State::made ? std::optional(texts) : std::nullopt, t);
        life.Step(g, true, kBuild, t);
    }
    REQUIRE(screen.IsOpen());
    CHECK(g.Count(At(rs::addr::kMake)) == 1);
    REQUIRE(g.Count(kOpenFn) == 1);
    const auto open = std::find_if(g.calls.begin(), g.calls.end(), [](const auto& c) { return c.function == kOpenFn; });
    CHECK(open->x[1] == nui::addr::kInfoOpenDirect);
    for (std::size_t i = 0; i < texts.size(); ++i) CHECK(g.texts[PaneOf(hud::Panes()[i])] == texts[i]);
    // the same texts: nothing written again
    const std::size_t sets = g.Count(At(fsa::kPaneSetMsg));
    screen.Step(g, life.Screen(), texts, t += 16);
    CHECK(g.Count(At(fsa::kPaneSetMsg)) == sets);
    // the clock changing every frame: each write goes into a slot the pane does not show (and did not just show)
    std::set<std::uint64_t> used;
    for (int i = 0; i < 60; ++i, t += 16) {
        const std::uint64_t before = g.shown_ref[PaneOf("T_NumLoop_00")];
        texts[0] = hud::Clock(static_cast<std::uint32_t>(i) * 1000);
        screen.Step(g, life.Screen(), texts, t);
        const std::uint64_t after = g.shown_ref[PaneOf("T_NumLoop_00")];
        if (after != before) used.insert(after);
    }
    for (int i = 0; i < 30; ++i, t += 16) screen.Step(g, life.Screen(), texts, t);   // (a slot frees up: the last shows)
    CHECK(used.size() <= hud::TextScreen::kSlotsPerPane);
    CHECK(g.texts[PaneOf("T_NumLoop_00")] == "0:59");   // (the last one shown, once a slot was free)
    // closed, then unloaded only once closed
    for (int i = 0; i < 20 && life.Now() != rs::State::none; ++i, t += 16) {
        g.Frame();
        screen.Step(g, life.Screen(), std::nullopt, t);
        life.Step(g, false, kBuild, t);
    }
    CHECK_FALSE(screen.IsOpen());
    CHECK(g.Count(kCloseFn) == 1);
    CHECK(g.Count(At(rs::addr::kUnload)) == 1);
    CHECK(life.Now() == rs::State::none);
}

// kept-screen-close-0153: the run left by the pause menu's Title Screen with its screens open. No step of the text screen
// runs while the title is up; the first one after it closes.
TEST_CASE("rogue hud: open over a load or the title: a freed screen is never called, one still there is closed") {
    for (const bool freed : {true, false}) {
        CAPTURE(freed);
        FakeGame g;
        rs::Lifetime life{hud::kScreen, hud::kOwnPane};
        hud::TextScreen screen{"hud", hud::Panes(), nui::addr::kInfoOpenDirect};
        const auto texts = hud::TextsFor(Run(1, 1, 0, 6, 0, 0), {}, {});
        std::uint64_t t = 1000;
        for (int i = 0; i < 10 && !screen.IsOpen(); ++i, t += 16) {
            g.Frame();
            screen.Step(g, life.Screen(), life.Now() == rs::State::made ? std::optional(texts) : std::nullopt, t);
            life.Step(g, true, kBuild, t);
        }
        REQUIRE(screen.IsOpen());
        nui::SetTitleUp(true);   // (its memory still reads as an open screen)
        if (freed) {
            g.made = false;
            g.List();
        }
        nui::SetTitleUp(false);
        nui::SetRunningScreens(std::vector<std::uint64_t>{}, true);
        CHECK(life.Screen() == 0);   // (even with no step of its own while the title was up)
        for (int i = 0; i < 5; ++i, t += 16) {   // (still made: the run's screen stays, only closed)
            screen.Step(g, life.Screen(), std::nullopt, t);
            life.Step(g, true, kBuild, t);
        }
        CHECK_FALSE(screen.IsOpen());
        CHECK(g.Count(kCloseFn) == (freed ? 0 : 1));
    }
}

// ---- P5: the level bar ----

namespace {

// A pretend game for the bar: the HUD's layout with (or without) Pa_RogueBar_00 and its animations, float calls kept.
struct BarGame final : nui::Game {
    static constexpr std::uint64_t kLay = 0x94000000, kPane = 0x95000000, kPlayer = 0x96000000,
                                   kRoot = 0x95100000;
    std::map<std::uint64_t, std::uint8_t> mem;
    std::map<std::string, std::uint64_t> anims;   // path -> animation
    std::map<std::uint64_t, std::int32_t> last;   // player -> its last frame
    bool has_pane = true, floats = true;
    std::uint64_t part_layout = 0;   // F14: the bar part's own layout (kPathFind's out), 0 none
    std::vector<std::pair<std::uint64_t, float>> stops;
    std::vector<std::uint64_t> shows, hides;
    std::size_t calls = 0;

    void Anim(const std::string& name, std::int32_t frames) {
        const std::uint64_t a = 0x97000000 + anims.size() * 0x100, p = kPlayer + anims.size() * 0x100;
        anims[std::string(hud::kBarPane) + "/" + name] = a;
        Write(a + hud::addr::kAnimPlayer, &p, sizeof p);
        last[p] = frames;
    }
    // F14: an animation made in code (not in the lookup's list).
    std::uint64_t CodeAnim(std::int32_t frames) {
        const std::uint64_t a = 0x9a000000 + code_anims * 0x100, p = 0x9b000000 + code_anims * 0x100;
        ++code_anims;
        Write(a + hud::addr::kAnimPlayer, &p, sizeof p);
        last[p] = frames;
        return a;
    }
    // F14: the parts list of layout's screen (layout+0x28; head screen+0x40, each linked at part+8) with these parts.
    struct Part {
        std::uint64_t vtable;
        std::string name;
        std::uint64_t fill = 0, trace = 0;
    };
    void Parts(std::uint64_t layout, const std::vector<Part>& parts) {
        const std::uint64_t screen = layout + 0x800000, head = screen + hud::addr::kScreenParts;
        Write(layout + hud::addr::kLayoutScreen, &screen, 8);
        std::uint64_t prev = head;
        for (const Part& p : parts) {
            const std::uint64_t at = 0x98000000 + next_part++ * 0x100, link = at + hud::addr::kPartLink,
                                name = at + 0x80;
            Write(at, &p.vtable, 8);
            Write(at + hud::addr::kPartName, &name, 8);
            Write(name, p.name.c_str(), p.name.size() + 1);
            Write(at + hud::addr::kGaugeFill, &p.fill, 8);
            Write(at + hud::addr::kGaugeTrace, &p.trace, 8);
            Write(prev + 8, &link, 8);
            prev = link;
        }
        Write(prev + 8, &head, 8);
    }
    std::uint64_t GaugeVtable() const { return kMain + hud::addr::kTraceGaugeVtable; }
    std::size_t code_anims = 0, next_part = 0;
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
    std::string Text(std::uint64_t a) {
        std::string s;
        for (char c; Read(a + s.size(), &c, 1) && c != 0;) s.push_back(c);
        return s;
    }
    std::optional<std::uint64_t> Call(std::uint64_t f, const std::array<std::uint64_t, 5>& x) override {
        ++calls;
        if (f == At(nui::addr::kMalloc)) return 0x90000000;
        if (f == At(fsa::kFindPane) && x[0] == kLay && Text(x[1]) == hud::kRootPane) return kRoot;
        if (f == At(fsa::kFindPane)) return x[0] == kLay && has_pane && Text(x[1]) == hud::kBarPane ? kPane : 0;
        if (f == At(hud::addr::kAnimFind)) {
            const auto it = anims.find(Text(x[1]));
            return x[0] == kLay && it != anims.end() ? it->second : 0;
        }
        if (f == At(hud::addr::kPathFind)) {
            if (x[1] != kLay || part_layout == 0 || Text(x[0]).rfind(std::string(hud::kBarPane) + "/", 0) != 0) return 0;
            Write(x[2], &part_layout, sizeof part_layout);
            return x[0];
        }
        if (f == At(hud::addr::kAnimLastFrame)) {
            const auto it = last.find(x[0]);
            return it == last.end() ? 0 : static_cast<std::uint64_t>(static_cast<std::uint32_t>(it->second));
        }
        if (f == At(hud::addr::kPaneShow)) {
            (x[1] == 1 ? shows : hides).push_back(x[0]);
            return 0;
        }
        return 0;
    }
    std::optional<std::uint64_t> CallFloat(std::uint64_t f, std::uint64_t x0, float s0) override {
        ++calls;
        if (!floats || f != At(hud::addr::kAnimStopAt)) return std::nullopt;
        stops.emplace_back(x0, s0);
        return 0;
    }
    std::uint64_t Main() const override { return kMain; }
    std::uint64_t AnimOf(const char* name) const { return anims.at(std::string(hud::kBarPane) + "/" + name); }
};

}  // namespace

TEST_CASE("rogue hud bar: xp of need -> the fill's frame (full at 0, empty at the last frame)") {
    CHECK(hud::BarFrame(0, 60, 100) == doctest::Approx(100.0f));
    CHECK(hud::BarFrame(30, 60, 100) == doctest::Approx(50.0f));
    CHECK(hud::BarFrame(45, 60, 120) == doctest::Approx(30.0f));
    CHECK(hud::BarFrame(60, 60, 100) == doctest::Approx(0.0f));
    CHECK(hud::BarFrame(90, 60, 100) == doctest::Approx(0.0f));    // (never past full)
    CHECK(hud::BarFrame(5, 0, 100) == doctest::Approx(0.0f));      // (no need: full)
    CHECK(hud::BarFrame(30, 60, 0) == doctest::Approx(0.0f));      // (no last frame read)
    CHECK(hud::BarFrame(30, 60, -4) == doctest::Approx(0.0f));
}

TEST_CASE("rogue hud bar: found, its length at the gauge's last frame, fill and trail stopped, shown once") {
    BarGame g;
    g.Anim(hud::kBarFill, 100);
    g.Anim(hud::kBarTrace, 100);
    g.Anim(hud::kBarMax, 40);
    hud::Bar bar;
    bar.Step(g, BarGame::kLay, 15, 60);
    REQUIRE(g.stops.size() == 3);
    CHECK(g.stops[0] == std::make_pair(g.AnimOf(hud::kBarMax), 40.0f));
    CHECK(g.stops[1].first == g.AnimOf(hud::kBarFill));
    CHECK(g.stops[1].second == doctest::Approx(75.0f));
    CHECK(g.stops[2].first == g.AnimOf(hud::kBarTrace));
    CHECK(g.stops[2].second == doctest::Approx(75.0f));
    CHECK(g.shows == std::vector<std::uint64_t>{BarGame::kPane});
    CHECK(bar.Shown());
    const auto lines = bar.TakeLines();
    CHECK(std::find(lines.begin(), lines.end(), "rogue: hud bar: shown") != lines.end());

    const std::size_t calls = g.calls;
    bar.Step(g, BarGame::kLay, 15, 60);   // (the same xp: nothing called)
    CHECK(g.calls == calls);
    bar.Step(g, BarGame::kLay, 30, 60);
    REQUIRE(g.stops.size() == 5);
    CHECK(g.stops[3].second == doctest::Approx(50.0f));
    CHECK(g.shows.size() == 1);           // (shown once per layout)

    bar.Step(g, 0, 0, 0);                 // (the HUD closed: forgotten, nothing called)
    CHECK(!bar.Shown());
    CHECK(g.stops.size() == 5);
    bar.Step(g, BarGame::kLay, 30, 60);   // (open again: found again, shown again)
    CHECK(g.shows.size() == 2);
}

TEST_CASE("rogue hud bar: hidden while a text stands on its line, then filled and shown again") {
    BarGame g;
    g.Anim(hud::kBarFill, 100);
    hud::Bar bar;
    hud::Icons icons;
    hud::Place place;
    const auto step = [&](bool on, std::uint32_t xp) {
        hud::StepParts(g, place, bar, icons, true, 0x71000000, BarGame::kLay, std::nullopt, on, xp, 60, {}, 1000);
    };
    step(false, 15);   // (joining: never shown)
    CHECK(g.shows.empty());
    step(true, 15);
    CHECK(bar.Shown());
    step(false, 15);
    CHECK_FALSE(bar.Shown());
    CHECK(g.hides == std::vector<std::uint64_t>{BarGame::kPane});
    step(false, 15);
    CHECK(g.hides.size() == 1);
    step(true, 15);
    CHECK(bar.Shown());
    CHECK(g.shows.size() == 2);
}

TEST_CASE("rogue hud place: up right under the hearts on a narrow picture, nothing moved at 16:9 and wider") {
    CHECK(hud::Rise(std::nullopt, 1.0f) == 0.0f);
    CHECK(hud::Rise(790.0f, 1.0f) == 0.0f);      // (16:9, 21:9)
    CHECK(hud::Rise(790.0f, 0.9f) == 0.0f);      // (16:10: the hearts are not higher there)
    // Longshot's numbers for a picture of ratio r under 3:2: the HUD up by 1080 (1.5 / r - 1), a menu's layout fitted
    // to 1.5 / (16 / 9). 1080 x 1896 (rc4 hand test, "its top and bottom 1764 canvas units"), 8:9, 4:3.
    const float fit = 1.5f / (16.0f / 9.0f);
    for (const float r : {1080.0f / 1896.0f, 8.0f / 9.0f, 4.0f / 3.0f}) {
        const float ey = 1080.0f * (1.5f / r - 1.0f), hearts = 790.0f + ey, rise = hud::Rise(hearts, fit);
        CHECK(rise > 0.0f);
        // (as Longshot places a fitted root: its place times the fit too. The timer right under the hearts)
        CHECK(fit * (rise + hud::kHudTop) == doctest::Approx(hearts - CoopPartyHud::kBlockGap));
        // (the bar, at 747 of its layout, in the upper quarter of the picture)
        CHECK((1080.0f + ey - fit * (rise + 747.0f)) / (2.0f * (1080.0f + ey)) < 0.25f);
    }
    CHECK(1080.0f * (1.5f / (1080.0f / 1896.0f) - 1.0f) == doctest::Approx(1764.0f));

    BarGame g;
    hud::Place place;
    const auto matrix = [&](float scale) {
        float m[12] = {};
        m[0] = m[4] = m[8] = scale;
        g.Write(BarGame::kRoot + 0x28, m, sizeof m);
    };
    const auto y = [&] {
        float xy[2] = {};
        g.Read(BarGame::kRoot + 0x6c, xy, sizeof xy);
        return xy[1];
    };
    const float zero[2] = {};
    const std::uint32_t flags = 0;
    g.Write(BarGame::kRoot + 0x6c, zero, sizeof zero);
    g.Write(BarGame::kRoot + 0xa8, &flags, sizeof flags);
    matrix(0.0f);
    place.Step(g, BarGame::kLay, 2554.0f);   // (not drawn yet: its scale not known)
    CHECK(y() == 0.0f);
    matrix(fit);
    place.Step(g, BarGame::kLay, 2554.0f);
    CHECK(y() == doctest::Approx(hud::Rise(2554.0f, fit)));
    place.Step(g, BarGame::kLay, 2554.0f);   // (from its own place each time, never added up)
    CHECK(y() == doctest::Approx(hud::Rise(2554.0f, fit)));
    CHECK(place.TakeLines().size() == 1);
    matrix(1.0f);
    place.Step(g, BarGame::kLay, 790.0f);    // (back at 16:9)
    CHECK(y() == 0.0f);
}

TEST_CASE("rogue hud bar: no fill animation, no bar pane or no float calls: hidden, the numbers only, said once") {
    SUBCASE("the fill animation is not in the lookup's list (read-rogue-icon-set NOT proven)") {
        BarGame g;
        g.Anim(hud::kBarMax, 40);
        hud::Bar bar;
        bar.Step(g, BarGame::kLay, 15, 60);
        CHECK(g.stops.empty());
        CHECK(g.shows.empty());
        const auto lines = bar.TakeLines();
        REQUIRE(lines.size() == 1);
        CHECK(lines[0] == "rogue: hud bar: no FunctionalAnimGaugeRatio in Pa_RogueBar_00: the numbers only");
        const std::size_t calls = g.calls;
        bar.Step(g, BarGame::kLay, 30, 60);   // (not looked for again on this layout)
        CHECK(g.calls == calls);
        CHECK(bar.TakeLines().empty());
    }
    SUBCASE("a pack before P5") {
        BarGame g;
        g.has_pane = false;
        g.Anim(hud::kBarFill, 100);
        hud::Bar bar;
        bar.Step(g, BarGame::kLay, 15, 60);
        CHECK(g.stops.empty());
        CHECK(g.shows.empty());
        CHECK(bar.TakeLines() == std::vector<std::string>{"rogue: hud bar: no Pa_RogueBar_00 (a pack before P5): the "
                                                          "numbers only"});
    }
    SUBCASE("a game with no float calls") {
        BarGame g;
        g.floats = false;
        g.Anim(hud::kBarFill, 100);
        hud::Bar bar;
        bar.Step(g, BarGame::kLay, 15, 60);
        CHECK(g.shows.empty());
        CHECK(!bar.Shown());
    }
}

// audit-trial-run-0144 F14 (LOG 48320 "no FunctionalAnimGaugeRatio in Pa_RogueBar_00: the numbers only"): the game makes
// the gauge's Functional animations in code, in its TraceGauge part on the screen's parts list; the lookup never lists them.
TEST_CASE("rogue hud bar: the fill made in code: found on the screen's TraceGauge named Pa_RogueBar_00, driven, shown") {
    BarGame g;
    g.Anim(hud::kBarMax, 40);
    const std::uint64_t fill = g.CodeAnim(100), trace = g.CodeAnim(100), other = g.CodeAnim(50);
    g.Parts(BarGame::kLay, {{0x1234, std::string(hud::kBarPane), other, other},       // (not a TraceGauge)
                            {g.GaugeVtable(), "Pa_MpGauge_00", other, other},         // (another gauge)
                            {g.GaugeVtable(), std::string(hud::kBarPane), fill, trace}});
    hud::Bar bar;
    bar.Step(g, BarGame::kLay, 15, 60);
    REQUIRE(g.stops.size() == 3);
    CHECK(g.stops[0] == std::make_pair(g.AnimOf(hud::kBarMax), 40.0f));
    CHECK(g.stops[1].first == fill);
    CHECK(g.stops[1].second == doctest::Approx(75.0f));
    CHECK(g.stops[2].first == trace);
    CHECK(g.stops[2].second == doctest::Approx(75.0f));
    CHECK(g.shows == std::vector<std::uint64_t>{BarGame::kPane});
    CHECK(bar.Shown());
    const auto lines = bar.TakeLines();
    CHECK(std::find(lines.begin(), lines.end(),
                    "rogue: hud bar: found its TraceGauge (fill last frame 100, trail, length 40)") != lines.end());
    bar.Step(g, BarGame::kLay, 45, 60);
    REQUIRE(g.stops.size() == 5);
    CHECK(g.stops[3] == std::make_pair(fill, 25.0f));
}

TEST_CASE("rogue hud bar: the TraceGauge on the bar part's own layout when the HUD's list has none") {
    BarGame g;
    g.part_layout = 0x9c000000;
    const std::uint64_t fill = g.CodeAnim(80);
    g.Parts(BarGame::kLay, {});
    g.Parts(g.part_layout, {{g.GaugeVtable(), std::string(hud::kBarPane), fill, 0}});
    hud::Bar bar;
    bar.Step(g, BarGame::kLay, 30, 60);
    REQUIRE(g.stops.size() == 1);   // (no length animation, no trail)
    CHECK(g.stops[0] == std::make_pair(fill, 40.0f));
    CHECK(bar.Shown());
}

TEST_CASE("rogue hud bar: a parts list with no TraceGauge of ours (or a list that never ends): the numbers only") {
    BarGame g;
    const std::uint64_t other = g.CodeAnim(50);
    g.Parts(BarGame::kLay, {{g.GaugeVtable(), "Pa_MpGauge_00", other, other}, {0x1234, std::string(hud::kBarPane), other, 0}});
    hud::Bar bar;
    bar.Step(g, BarGame::kLay, 15, 60);
    CHECK(g.stops.empty());
    CHECK(g.shows.empty());
    CHECK(bar.TakeLines() ==
          std::vector<std::string>{"rogue: hud bar: no FunctionalAnimGaugeRatio in Pa_RogueBar_00: the numbers only"});

    BarGame loop;   // (a list whose last link points back at its first part, never the head: the walk stops)
    loop.Parts(BarGame::kLay, {{0x1234, "x", 0, 0}});
    const std::uint64_t first = 0x98000000 + hud::addr::kPartLink;
    loop.Write(first + 8, &first, 8);
    hud::Bar bar2;
    bar2.Step(loop, BarGame::kLay, 15, 60);
    CHECK(!bar2.Shown());
}

// ---- design-trial-hud-icons-0152 Phase 1: my picks as the HUD's item buttons ----

namespace {

// A small table: 1 Bomb Bloom (3 levels), 2 Heart Container (1), 3 Boomerang (2), 4 a combo of 1 + 3, 5 an effect row
// (of 3, 2 levels), 9 a filler, 7 no picture.
std::optional<hud::RowInfo> TestRow(std::uint8_t id) {
    switch (id) {
        case 1: return hud::RowInfo{3, false, 0, 0, false};
        case 2: return hud::RowInfo{1, false, 0, 0, false};
        case 3: return hud::RowInfo{2, false, 0, 0, false};
        case 4: return hud::RowInfo{2, true, 1, 3, false};
        case 5: return hud::RowInfo{2, false, 0, 0, false};
        case 6: return hud::RowInfo{1, false, 0, 0, false};
        case 7: return hud::RowInfo{1, false, 0, 0, false};
        case 9: return hud::RowInfo{1, false, 0, 0, true};
        default: return std::nullopt;
    }
}

std::string TestPicture(std::uint8_t id, int level) {
    if (id == 7) return {};
    return "Pic" + std::to_string(id) + (level > 1 ? "_" + std::to_string(level) : "");
}

std::vector<std::uint8_t> Ids(const hud::SlotList& l) {
    std::vector<std::uint8_t> out;
    for (const auto& s : l.shown) out.push_back(s.id);
    return out;
}

}  // namespace

TEST_CASE("rogue hud icons: my picks as slots: first taken first, levels, +k past the slots") {
    const auto l = hud::SlotsFor({{1, 2}, {2, 1}, {3, 1}, {5, 2}, {6, 1}}, TestRow, TestPicture, 4);
    CHECK(!l.text);
    CHECK(Ids(l) == std::vector<std::uint8_t>{1, 2, 3, 5});   // (an effect row is its own slot)
    CHECK(l.more == 1);
    CHECK(l.shown[0].level == "2");
    CHECK(l.shown[0].picture == "Pic1_2");    // (the pick card's picture for that level)
    CHECK(l.shown[1].level.empty());          // (a one-level row: no count, as the game shows none on single items)
    CHECK(l.shown[2].level == "1");
    const auto all = hud::SlotsFor({{1, 2}, {2, 1}}, TestRow, TestPicture, 10);
    CHECK(Ids(all) == std::vector<std::uint8_t>{1, 2});
    CHECK(all.more == 0);
    CHECK(hud::SlotsFor({}, TestRow, TestPicture, 6) == hud::SlotList{});
}

TEST_CASE("rogue hud icons: a combo I own takes its first partner's place, both partners dropped") {
    const auto l = hud::SlotsFor({{2, 1}, {1, 3}, {6, 1}, {3, 2}, {4, 1}}, TestRow, TestPicture, 6);
    CHECK(Ids(l) == std::vector<std::uint8_t>{2, 4, 6});
    CHECK(l.shown[1].level == "1");
    CHECK(l.more == 0);
    // fillers and ids of another version are no slot (the names line left them out too)
    CHECK(Ids(hud::SlotsFor({{9, 1}, {200, 1}, {2, 1}}, TestRow, TestPicture, 6)) == std::vector<std::uint8_t>{2});
}

TEST_CASE("rogue hud icons: no slots or a row with no picture: the names line (one rule, no mixed row)") {
    CHECK(hud::SlotsFor({{1, 1}}, TestRow, TestPicture, 0).text);
    const auto l = hud::SlotsFor({{1, 1}, {7, 1}}, TestRow, TestPicture, 6);
    CHECK(l.text);
    CHECK(l.shown.empty());
}

TEST_CASE("rogue hud icons: my Momentum's button after the last pick, only with a level and a button left") {
    const auto picks = hud::SlotsFor({{1, 2}, {2, 1}}, TestRow, TestPicture, 4);
    const auto l = hud::WithMomentum(picks, 3, 4);
    REQUIRE(l.shown.size() == 3);
    CHECK(l.shown[0] == picks.shown[0]);   // (no pick moves)
    CHECK(l.shown[1] == picks.shown[1]);
    CHECK(l.shown[2].picture == "Armor_Child_Mask_Bunny");
    CHECK(l.shown[2].level == "3");
    CHECK(l.more == 0);
    CHECK(hud::WithMomentum(picks, 0, 4) == picks);
    CHECK(hud::WithMomentum(picks, 3, 2) == picks);   // (every button a pick's)
    const auto over = hud::SlotsFor({{1, 2}, {2, 1}, {3, 1}}, TestRow, TestPicture, 2);
    CHECK(hud::WithMomentum(over, 5, 2) == over);
    CHECK(hud::WithMomentum(hud::SlotsFor({}, TestRow, TestPicture, 4), 1, 4).shown.size() == 1);   // (no pick yet)
    const auto names = hud::SlotsFor({{1, 1}}, TestRow, TestPicture, 0);
    CHECK(hud::WithMomentum(names, 5, 4) == names);
}

TEST_CASE("rogue hud icons: the picks line is +k (or nothing) beside the buttons, the names line without them") {
    const auto run = Run(3, 2, 1, 6, 0, 1000);
    CHECK(hud::TextsFor(run, {"Bomb Bloom 2"}, {}, 3)[3] == "+3");
    CHECK(hud::TextsFor(run, {"Bomb Bloom 2"}, {}, 0)[3].empty());
    CHECK(hud::TextsFor(run, {"Bomb Bloom 2"}, {}, std::nullopt)[3] == "Bomb Bloom 2");
    CHECK(hud::TextsFor(run, {"Bomb Bloom 2"}, {})[3] == "Bomb Bloom 2");
    CHECK(hud::IconPath(3) == "Pa_RogueIcon_03");
}

namespace {

struct IconGame final : nui::Game {
    static constexpr std::uint64_t kLay = 0x94000000, kLay2 = 0x94100000, kPart = 0x96000000, kTable = 0x97000000;
    static constexpr std::uint64_t kUiHeap = 0x70300000;
    std::map<std::uint64_t, std::uint8_t> mem;
    struct Made {
        std::uint64_t function;
        std::array<std::uint64_t, 5> x;
        std::string text;
    };
    std::vector<Made> calls;
    int icons = 4;   // Pa_RogueIcon_00.. in the layout
    std::uint64_t next_obj = 0x9a000000, next_block = 0x90000000;
    std::string last_path;
    std::map<std::uint64_t, std::string> texts;   // text pane -> what it shows
    std::map<std::uint64_t, bool> shown;          // pane -> its last show
    std::map<std::uint64_t, float> stops;         // animation -> the frame it was stopped at last

    IconGame() { PutUiHeap(); }
    std::optional<std::uint64_t> CallFloat(std::uint64_t f, std::uint64_t x0, float s0) override {
        calls.push_back({f, {x0}, {}});
        if (f == At(CoopNativeIcon::addr::kAnimStopAt)) stops[x0] = s0;
        return 0;
    }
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
    std::string Text(std::uint64_t a) {
        std::string s;
        for (char c; Read(a + s.size(), &c, 1) && c != 0;) s.push_back(c);
        return s;
    }
    template <typename T>
    void Put(std::uint64_t a, T v) {
        Write(a, &v, sizeof v);
    }
    void PutUiHeap() {
        Put<std::uint64_t>(At(CoopUiHeap::kUiScreensSlot), 0x70000000);
        Put<std::uint64_t>(0x70000000, 0x70100000);
        Put<std::uint64_t>(0x70100000 + CoopUiHeap::kMakerOffset, 0x70200000);
        Put<std::uint64_t>(0x70200000 + CoopUiHeap::kParentOffset, kUiHeap);
        Put<std::uint64_t>(kUiHeap, At(CoopUiHeap::kVtFrame));
        Put<std::uint64_t>(kUiHeap + 0x20, 0x70400000);
        Write(0x70400000, "StaticScreenHeap", 17);
        Put<std::uint64_t>(kUiHeap + 0x28, 0x60000000);
        Put<std::uint64_t>(kUiHeap + 0x30, 29ull << 20);
        Put<std::uint64_t>(kUiHeap + 0xb0, 0x60000000);
        Put<std::uint64_t>(kUiHeap + 0xb8, 0x60000000 + (8ull << 20));
    }
    void NoUiHeap() {
        for (std::uint64_t i = 0; i < 8; ++i) mem.erase(0x70100000 + CoopUiHeap::kMakerOffset + i);
    }
    std::optional<std::uint64_t> Call(std::uint64_t f, const std::array<std::uint64_t, 5>& x) override {
        Made m{f, x, {}};
        std::uint64_t r = 0;
        if (f == At(nui::addr::kMalloc)) {
            r = next_block;
            next_block += 0x10000;
        } else if (f == At(fsa::kFindPane)) {
            m.text = Text(x[1]);
            const bool ours = m.text.rfind("Pa_RogueIcon_", 0) == 0 && std::stoi(m.text.substr(13)) < icons;
            r = ours ? PaneOf(m.text) : 0;
            if (x[0] == kPart && m.text == CoopNativeIcon::kShadowPane) r = PaneOf(last_path + "/" + m.text);
        } else if (f == At(fsa::kPathFind)) {
            m.text = last_path = Text(x[0]);
            Put<std::uint64_t>(x[2], kPart);
            r = 1;
        } else if (f == At(fsa::kPaneTable)) {
            r = kTable;
        } else if (f == At(fsa::kTablePane)) {
            m.text = last_path;
            r = PaneOf(last_path);
            if (last_path.find("T_ItemNum_00") != std::string::npos) Put<std::uint32_t>(r + fsa::kPaneFlags, 2u << 22);
        } else if (f == At(CoopNativeIcon::addr::kNew)) {
            r = next_obj;
            next_obj += 0x100;
            Put<std::uint8_t>(r + CoopNativeIcon::addr::kFlags, 0);
        } else if (f == At(CoopNativeIcon::addr::kSet)) {
            std::uint64_t p = 0;
            Read(x[1], &p, sizeof p);
            m.text = Text(p);
        } else if (f == At(fsa::kPaneSetMsg)) {
            std::uint64_t t = 0;
            Read(x[1], &t, sizeof t);
            texts[x[0]] = Text(t);
        } else if (f == At(hud::addr::kPaneShow)) {
            shown[x[0]] = x[1] != 0;
        } else if (f == At(CoopNativeIcon::addr::kAnimFind)) {
            m.text = Text(x[1]);
            r = PaneOf(m.text);
        }
        calls.push_back(m);
        return r;
    }
    std::optional<std::uint64_t> CallWide(std::uint64_t f, const std::array<std::uint64_t, 8>& x) override {
        calls.push_back({f, {x[0], x[1], x[2], x[3], x[4]}, {}});
        if (f == At(CoopNativeIcon::addr::kCtor)) {
            Put<std::uint64_t>(x[0] + CoopNativeIcon::addr::kPane, x[0] + 0x10000);
            Put<std::uint64_t>(x[0] + CoopNativeIcon::addr::kHolder, x[0] + 0x20000);
        }
        return 0;
    }
    std::uint64_t Main() const override { return kMain; }
    std::size_t Count(std::uint64_t f) const {
        return static_cast<std::size_t>(std::count_if(calls.begin(), calls.end(), [&](const Made& c) { return c.function == f; }));
    }
    std::vector<std::string> Sets() const {
        std::vector<std::string> out;
        for (const auto& c : calls) {
            if (c.function == At(CoopNativeIcon::addr::kSet)) out.push_back(c.text);
        }
        return out;
    }
    static std::uint64_t Button(int i) { return PaneOf(hud::IconPath(i)); }
    static std::uint64_t Digits(int i) { return PaneOf(hud::IconPath(i) + "/T_ItemNum_00"); }
    static std::uint64_t CountNode(int i) { return PaneOf(hud::IconPath(i) + "/N_Num_00"); }
};

hud::SlotList Two() {
    return hud::SlotsFor({{1, 2}, {2, 1}}, TestRow, TestPicture, 4);
}

bool Said(std::vector<std::string> lines, const std::string& part) {
    return std::any_of(lines.begin(), lines.end(), [&](const std::string& l) { return l.find(part) != std::string::npos; });
}

}  // namespace

TEST_CASE("rogue hud icons: each picture at its item's own size on the button (fix-trial-images-0152)") {
    IconGame g;
    hud::Icons icons;
    const auto picture = [](std::uint8_t id, int) { return std::string(id == 1 ? "Item_DekuNut" : "Item_Boomerang"); };
    icons.Step(g, IconGame::kLay, hud::SlotsFor({{1, 2}, {2, 1}}, TestRow, picture, 4), 1000);
    CHECK(g.stops.size() == 2);
    CHECK(g.stops[PaneOf(hud::IconPath(0) + "/ItemPattern")] == 6.0f);
    CHECK(g.stops[PaneOf(hud::IconPath(1) + "/ItemPattern")] == 3.0f);
    CHECK_FALSE(Said(icons.TakeLines(), "not sized"));
}

TEST_CASE("rogue hud icons: the buttons found, pictures made once, set, levels in the count digits, the rest hidden") {
    IconGame g;
    hud::Icons icons;
    CHECK(icons.Slots() == 0);
    icons.Step(g, IconGame::kLay, Two(), 1000);
    CHECK(icons.Slots() == 4);
    CHECK(g.Count(At(CoopNativeIcon::addr::kCtor)) == 4);   // (one picture object per button, on the UI heap)
    CHECK(g.Sets() == std::vector<std::string>{"Pic1_2", "Pic2"});
    for (int i = 0; i < 4; ++i) {   // (fix-trial-images-0152: the pictureless shadow pane, a black box, hidden)
        const std::uint64_t shadow = PaneOf(hud::IconPath(i) + "/" + hud::kIconPicturePart + "/P_ReplaceIconSh_00");
        CHECK(g.shown.count(shadow) == 1);
        CHECK(!g.shown[shadow]);
    }
    CHECK(g.texts[IconGame::Digits(0)] == "2");
    CHECK(g.texts.count(IconGame::Digits(1)) == 0);
    CHECK(g.shown[IconGame::CountNode(0)]);
    CHECK(!g.shown[IconGame::CountNode(1)]);   // (a one-level row: its count hidden)
    CHECK(g.shown[IconGame::Button(0)]);
    CHECK(g.shown[IconGame::Button(1)]);
    CHECK(!g.shown[IconGame::Button(2)]);
    CHECK(!g.shown[IconGame::Button(3)]);
    CHECK(Said(icons.TakeLines(), "rogue: hud icons: 4 slots"));
    // nothing changed: no game call at all
    std::size_t n = g.calls.size();
    icons.Step(g, IconGame::kLay, Two(), 1016);
    CHECK(g.calls.size() == n);
    // a level up: its digits written (into a slot the box does not show), and its picture when the card's differs
    icons.Step(g, IconGame::kLay, hud::SlotsFor({{1, 3}, {2, 1}}, TestRow, TestPicture, 4), 1032);
    CHECK(g.texts[IconGame::Digits(0)] == "3");
    CHECK(g.Sets() == std::vector<std::string>{"Pic1_2", "Pic2", "Pic1_3"});
    // the same picture at a new level (Heart Container's stays "Pic2" here: a one-level row has no digits): no Set
    n = g.Count(At(CoopNativeIcon::addr::kSet));
    icons.Step(g, IconGame::kLay, hud::SlotsFor({{1, 3}, {2, 1}}, TestRow, TestPicture, 4), 1048);
    CHECK(g.Count(At(CoopNativeIcon::addr::kSet)) == n);
    // a load (same layout): everything written again, no new picture object
    icons.Drop();
    n = g.Count(At(CoopNativeIcon::addr::kSet));
    icons.Step(g, IconGame::kLay, Two(), 2000);
    CHECK(g.Count(At(CoopNativeIcon::addr::kCtor)) == 4);
    CHECK(g.Count(At(CoopNativeIcon::addr::kSet)) == n + 2);
    // closed (the run's end): forgotten, no call; a new layout: made anew
    n = g.calls.size();
    icons.Step(g, 0, Two(), 3000);
    CHECK(g.calls.size() == n);
    CHECK(icons.Slots() == 0);
    icons.Step(g, IconGame::kLay2, Two(), 4000);
    CHECK(g.Count(At(CoopNativeIcon::addr::kCtor)) == 8);
}

TEST_CASE("rogue hud parts: after a load or the title nothing is asked of the old layout before our screen is found") {
    IconGame g;
    hud::Icons icons;
    hud::Bar bar;
    hud::Place place;
    constexpr std::uint64_t kOurScreen = 0x71000000;
    const auto step = [&](std::uint64_t screen, std::uint64_t t) {
        hud::StepParts(g, place, bar, icons, true, screen, IconGame::kLay, 790.0f, true, 15, 60, Two(), t);
    };
    step(kOurScreen, 1000);
    REQUIRE(icons.Slots() == 4);
    bar.Step(g, 0, 0, 0);   // (the load, as StepHud does)
    icons.Drop();
    const std::size_t n = g.calls.size();
    step(0, 2000);          // (kept-screen-close-0153: the texts are wanted, our screen not found yet)
    CHECK(g.calls.size() == n);
    step(kOurScreen, 2016);   // found: written again, the picture objects kept
    CHECK(icons.Slots() == 4);
    CHECK(g.calls.size() > n);
    CHECK(g.Count(At(CoopNativeIcon::addr::kCtor)) == 4);
}

TEST_CASE("rogue hud icons: the names line: every button hidden") {
    IconGame g;
    hud::Icons icons;
    icons.Step(g, IconGame::kLay, Two(), 1000);
    hud::SlotList text;
    text.text = true;
    icons.Step(g, IconGame::kLay, text, 1016);
    for (int i = 0; i < 4; ++i) CHECK(!g.shown[IconGame::Button(i)]);
}

TEST_CASE("rogue hud icons: an older pack (no buttons) or no picture heap: no slots, the names line, said once") {
    SUBCASE("older pack") {
        IconGame g;
        g.icons = 0;
        hud::Icons icons;
        icons.Step(g, IconGame::kLay, Two(), 1000);
        icons.Step(g, IconGame::kLay, Two(), 1016);
        CHECK(icons.Slots() == 0);
        CHECK(g.Count(At(CoopNativeIcon::addr::kCtor)) == 0);
        const auto lines = icons.TakeLines();
        CHECK(std::count_if(lines.begin(), lines.end(), [](const std::string& l) {
                  return l == "rogue: hud icons: none in the layout (older pack): the names line";
              }) == 1);
    }
    SUBCASE("no heap") {
        IconGame g;
        g.NoUiHeap();
        hud::Icons icons;
        icons.Step(g, IconGame::kLay, Two(), 1000);
        CHECK(icons.Slots() == 0);
        CHECK(g.Count(At(CoopNativeIcon::addr::kNew)) == 0);
        CHECK(Said(icons.TakeLines(), "no picture heap: the names line"));
    }
}

TEST_CASE("owner-trial-pick-while-downed-0152: the card closes by the player's own A though down but not out keeps it back") {
    res::Pad pad;
    std::int32_t stick[4] = {};
    pad.Open(0);
    CHECK(pad.OnPad(0, stick, kLater, std::uint64_t{0}) == 0);
    CHECK(pad.OnPad(0, stick, kLater, std::uint64_t{res::kPadA}) == 0);   // (downed: the game's read has no A)
    CHECK_FALSE(pad.IsOpen());
    CHECK(pad.TakeClosed());
    CHECK(pad.OnPad(res::kPadA, stick, kLater, std::uint64_t{res::kPadA}) == 0);   // (up again, that A still down: held)
    CHECK(pad.OnPad(0, stick, kLater, std::uint64_t{0}) == 0);
    CHECK(pad.OnPad(res::kPadA, stick, kLater, std::uint64_t{res::kPadA}) == res::kPadA);
}

// fix-trial-pick-press-guard-0153: everybody is still pressing as the run ends.
TEST_CASE("rogue result guard: an A tapped as the card opens does not close it, held past the guard neither, a fresh one does") {
    res::Pad pad;
    std::int32_t stick[4] = {};
    pad.Open(1000);
    for (std::uint64_t at = 1016; at < 1000 + kLater; at += 100) {
        CHECK(pad.OnPad(0, stick, at) == 0);
        CHECK(pad.OnPad(res::kPadA, stick, at + 50) == 0);
    }
    CHECK(pad.IsOpen());
    CHECK(pad.OnPad(res::kPadA, stick, 1000 + kLater) == 0);   // (the last tap still down as the guard ends)
    CHECK(pad.OnPad(res::kPadA, stick, 3000) == 0);
    CHECK(pad.IsOpen());
    CHECK_FALSE(pad.TakeClosed());
    CHECK(pad.OnPad(0, stick, 3016) == 0);
    CHECK(pad.OnPad(res::kPadA, stick, 3032) == 0);
    CHECK_FALSE(pad.IsOpen());
    CHECK(pad.TakeClosed());
}
