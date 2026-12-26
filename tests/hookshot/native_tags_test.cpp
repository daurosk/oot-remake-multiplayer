// SPDX-License-Identifier: GPL-3.0-or-later
// The name tags on the game's balloons (hookshot/src/coop_native_tags.h): the plan, and the steps against a made-up
// game memory (the UI manager, the balloon screen and its parts) that records the game calls.
#include <doctest/doctest.h>

#include <cmath>
#include <cstring>
#include <limits>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include "coop_native_tags.h"
#include "coop_native_ui.h"
#include "coop_pane_alpha.h"

namespace {

namespace T = CoopNativeTags;
constexpr std::uint64_t kBase = 0x80020000;

struct FakeGame final : T::Game {
    // A pretend game in play: the game's play UI is up (patch 0018's HUD screen ran since the last load), so its
    // listed screens are live (CoopNativeUi::ScreenLive, party-hud-crash-c126).
    FakeGame() {
        CoopNativeUi::SetSceneLoading(false);
        CoopNativeUi::SetRunningScreens(std::vector<std::uint64_t>{}, true);
    }
    std::map<std::uint64_t, std::uint8_t> mem;
    struct Called {
        std::uint64_t f;
        std::array<std::uint64_t, 5> x;
    };
    std::vector<Called> calls;
    std::uint64_t next_malloc = 0x90000000;
    bool malloc_ok = true;
    std::uint64_t text_pane = 0;   // what kPaneByName returns
    std::uint64_t text_box = 0;    // row 430: kSetPaneText stores the ref's text pointer at text_box + kTextBoxText
    std::uint64_t ms = 0;          // Game::NowMs (row 411; 0: no clock)
    bool slow_close = false;       // row 449: kLayoutClose leaves the part closing (3), not closed
    bool own_boxes = false;        // row 468: each part its own text pane (part + 0x2000) and box (part + 0x3000)
    std::uint64_t NowMs() override { return ms; }
    // Row 379: panes hidden while still lit (shown, own alpha not 0): the game draws such a pane, shown again, one
    // frame where and as its last calc left it.
    int hidden_lit = 0;

    std::uint64_t parent = 0;      // A277: every pane's parent (CoopPaneAlpha::kParent)

    std::uint64_t MainBase() const override { return kBase; }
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
    std::optional<std::uint64_t> Call(std::uint64_t f, const std::array<std::uint64_t, 5>& x) override {
        calls.push_back({f, x});
        if (f == kBase + CoopPaneAlpha::kParent) return parent;
        if (f == kBase + T::addr::kMalloc) return malloc_ok ? next_malloc : 0;
        if (f == kBase + T::addr::kPartRootPane) return x[0] - 0x40 + 0x1000;   // a part's root pane: part + 0x1000
        if (f == kBase + T::addr::kPaneByName) return own_boxes ? x[0] + 0x2000 : text_pane;
        if (f == kBase + T::addr::kSetPaneText && own_boxes) {
            Put<std::uint64_t>(x[0] + 0x3000 + T::addr::kTextBoxText, Get<std::uint64_t>(x[2]));
        } else if (f == kBase + T::addr::kSetPaneText && text_box != 0) {
            Put<std::uint64_t>(text_box + T::addr::kTextBoxText, Get<std::uint64_t>(x[2]));
        }
        if (f == kBase + T::addr::kPaneShow) {   // as f_8022aea0: bit 0 of the pane's flags
            const auto flags = Get<std::uint32_t>(x[0] + T::addr::kPaneFlags);
            hidden_lit += x[1] == 0 && (flags & 1u) != 0 && Get<float>(x[0] + T::addr::kPaneOwnAlpha) != 0.0f;
            Put<std::uint32_t>(x[0] + T::addr::kPaneFlags, x[1] != 0 ? flags | 1u : flags & ~1u);
        }
        if (f == kBase + T::addr::kLayoutOpen) Put<std::uint8_t>(x[0] + T::addr::kLayoutState, 2);
        // (row 449: slow_close: the close plays its animation, closing (3) until the test says it ended)
        if (f == kBase + T::addr::kLayoutClose) Put<std::uint8_t>(x[0] + T::addr::kLayoutState, slow_close ? 3 : 0);
        return 0;
    }
    std::optional<std::uint64_t> CallFloat(std::uint64_t f, std::uint64_t x0, float s0) override {
        calls.push_back({f, {x0, 0, 0, 0, 0}});
        if (f == kBase + T::addr::kPaneAlpha) Put<float>(x0 + T::addr::kPaneOwnAlpha, s0);   // (main+0x2d8ac0)
        return 0;
    }
    template <typename V>
    void Put(std::uint64_t a, V v) { Write(a, &v, sizeof v); }
    template <typename V>
    V Get(std::uint64_t a) {
        V v{};
        Read(a, &v, sizeof v);
        return v;
    }
    std::size_t Count(std::uint64_t offset) const {
        std::size_t n = 0;
        for (const auto& c : calls) n += c.f == kBase + offset;
        return n;
    }
    std::string Str(std::uint64_t a) {
        std::string s;
        for (char ch; (ch = Get<char>(a)) != 0; ++a) s.push_back(ch);
        return s;
    }
};

constexpr std::uint64_t kManager = 0xa0000000, kScreens = 0xa0001000, kScreen = 0xa0002000;
constexpr std::uint64_t kLayout = 0xa0100000;   // the balloon screen's layout; its root pane at kLayout + 0x1000
std::uint64_t PartObj(std::size_t i) { return 0xb0000000 + i * 0x10000; }

// A game with the UI manager holding two screens, the second the balloon screen with its 16 parts.
void SetUp(FakeGame& g) {
    g.Put<std::uint64_t>(kBase + T::addr::kUiManagerGot, 0xa0000f00);
    g.Put<std::uint64_t>(0xa0000f00, kManager);
    g.Put<std::uint32_t>(kManager + T::addr::kUiCount, 2);
    g.Put<std::uint64_t>(kManager + T::addr::kUiScreens, kScreens);
    g.Put<std::uint64_t>(kScreens, 0xa0003000);
    g.Put<std::uint64_t>(0xa0003000, 0x1234);
    g.Put<std::uint64_t>(kScreens + 8, kScreen);
    g.Put<std::uint64_t>(kScreen, kBase + T::addr::kBalloonVtable);
    g.Put<std::uint64_t>(kScreen + T::addr::kScreenLayout, kLayout);
    for (std::size_t i = 0; i < T::addr::kParts; ++i) {
        g.Put<std::uint64_t>(kScreen + T::addr::kPartTable + i * T::addr::kPartStride, PartObj(i));
        g.Put<float>(PartObj(i) + 0x1000 + T::addr::kPaneOwnAlpha, 1.0f);   // (each part root's own alpha)
    }
    g.Put<float>(kLayout + 0x1000 + T::addr::kPaneOwnAlpha, 1.0f);           // (the screen root's)
}

}  // namespace

TEST_CASE("native tags: names are cleaned of the game's tag byte and controls, cut at a whole character") {
    CHECK(T::Clean("Sa\x0E\x01ria", 48) == "Saria");
    CHECK(T::Clean("a\tb", 48) == "a b");
    CHECK(T::Clean("\xC3\xA9t\xC3\xA9", 4) == "\xC3\xA9t");  // "été" cut before the second é
    CHECK(T::Clean("\xFF" "x", 48) == "?x");
}

TEST_CASE("native tags: a scene pixel as the layout's point (3840 x 2160 canvas, centre 0, y up)") {
    auto p = T::LayoutPoint(640, 360, 1280, 720);
    CHECK(p[0] == doctest::Approx(0.0f));
    CHECK(p[1] == doctest::Approx(0.0f));
    p = T::LayoutPoint(0, 0, 1280, 720);
    CHECK(p[0] == doctest::Approx(-1920.0f));
    CHECK(p[1] == doctest::Approx(1080.0f));
    p = T::LayoutPoint(1280, 720, 1280, 720);
    CHECK(p[0] == doctest::Approx(1920.0f));
    CHECK(p[1] == doctest::Approx(-1080.0f));
    p = T::LayoutPoint(960, 540, 1280, 720);   // a quarter in from the bottom right
    CHECK(p[0] == doctest::Approx(960.0f));
    CHECK(p[1] == doctest::Approx(-540.0f));
}

TEST_CASE("native tags: minimap-blink-0130, a tag's point on a picture not 16:9 is where Longshot draws a speech bubble") {
    // Longshot draws the 2D screens with the UI projection's rows times {qx, qy} (host/hos_wide_ui.c hos_wide_ui_tick)
    // and divides the game's own bubble point by them (nx2/oot_wide.py BUBBLE). 16:9: unchanged.
    auto q = T::PictureScale(1920, 1080);
    CHECK(q[0] == doctest::Approx(1.0f));
    CHECK(q[1] == doctest::Approx(1.0f));
    // local co-op's half (owner 0.13.0 test, HOS_OUTPUT_RES=1920x2160): k = (8/9) / 1.5, qx = k * (16/9) / (8/9)
    q = T::PictureScale(1920, 2160);
    CHECK(q[0] == doctest::Approx(32.0f / 27.0f));
    CHECK(q[1] == doctest::Approx(16.0f / 27.0f));
    // 21:9: across only
    q = T::PictureScale(2560, 1080);
    CHECK(q[0] == doctest::Approx(0.75f));
    CHECK(q[1] == doctest::Approx(1.0f));
    // the picture's top-left corner at 8:9: (-1620, 1822.5), the owner's log's 'frame: N_ScaleL_00 at (-1920.0, 1822.5)'
    // height (the HUD's corner moved up by 1080 (1/k - 1) = 742.5). The 16:9 mapping gave (-1920, 1080): a tag 0.59 of
    // the way to the middle up and down (monitor-full4.png: B's tag in the sky, B above the picture)
    auto p = T::LayoutPoint(0, 0, 1920, 2160);
    CHECK(p[0] == doctest::Approx(-1620.0f));
    CHECK(p[1] == doctest::Approx(1822.5f));
    p = T::LayoutPoint(1440, 540, 1920, 2160);   // a quarter in from the top right
    CHECK(p[0] == doctest::Approx(810.0f));
    CHECK(p[1] == doctest::Approx(911.25f));
    CHECK(T::PictureHalf(1920, 2160)[1] == doctest::Approx(1822.5f));
    // 21:9: the picture's right edge at 2560
    CHECK(T::LayoutPoint(2560, 540, 2560, 1080)[0] == doctest::Approx(2560.0f));
    // a player near the top of the 8:9 picture keeps a tag over them, above the canvas's 1080 (the picture is taller)
    std::vector<T::Spot> spots{{"B", 960.0f, 100.0f, 1.0f, 0x112233, ""}};
    auto plan = T::PlanParts(spots, 1920, 2160);
    REQUIRE(plan.size() == 1);
    CHECK(plan[0].at[1] == doctest::Approx(1822.5f - T::TagReach("B").top));   // (its balloon whole under the top edge)
    // one at the far right of a 21:9 picture too (past the canvas's 1920, still on the picture)
    spots = {{"B", 2500.0f, 540.0f, 1.0f, 0x112233, ""}};
    plan = T::PlanParts(spots, 2560, 1080);
    REQUIRE(plan.size() == 1);
    CHECK(plan[0].at[0] == doctest::Approx(2560.0f - T::TagReach("B").right));   // (whole at the right edge)
    // above the picture: no tag (was drawn in the sky over nobody)
    spots = {{"B", 960.0f, -50.0f, 1.0f, 0x112233, ""}};
    CHECK(T::PlanParts(spots, 1920, 2160).empty());
    // a HUD box near the 8:9 picture's top: the tag moves out of it and may stay above 1080 (on the picture)
    const T::Box hud{-300.0f, 300.0f, 1500.0f, 1700.0f};
    const auto moved = T::Avoid("B", {0.0f, 1600.0f}, {hud}, T::PictureHalf(1920, 2160));
    REQUIRE(moved);
    CHECK(std::fabs((*moved)[1]) <= 1822.5f);
}

TEST_CASE("native tags: the nearest get the last parts first, at most 15, the unnamed and faded left out") {
    std::vector<T::Spot> far_to_near;
    for (int i = 0; i < 20; ++i) far_to_near.push_back({"P" + std::to_string(i), 100.0f, 100.0f, 1.0f, 0x112233, ""});
    far_to_near[19].alpha = 0;        // the nearest: faded out
    far_to_near[18].name = "\x0E";    // nothing left once cleaned
    far_to_near[17].x = 5000.0f;      // off the canvas
    const auto plan = T::PlanParts(far_to_near, 1280, 720);
    REQUIRE(plan.size() == T::kMaxTags);
    CHECK(plan[0].name == "P16");
    CHECK(plan[0].part == 15);
    CHECK(plan[14].part == 1);   // part 0 stays the game's
    CHECK(plan[14].name == "P2");
    CHECK(plan[0].rgb == 0x112233);
    CHECK(T::PlanParts(far_to_near, 0, 720).empty());
}

TEST_CASE("native tags: tag-hud-0130, a tag over a HUD panel moves just out of it, never over it") {
    // the party HUD of rc17's hand shot 368-A-moves-A.png: the left edge, "You (mic on)" and B's block under it
    const T::Box hud{-1920.0f, -1920.0f + 500.0f, 1080.0f - 1120.0f, 1080.0f - 830.0f};
    const T::Box reach = T::TagReach("B");
    const auto clear_of = [&](const std::array<float, 2>& p, const T::Box& b) {
        return p[0] <= b.left - reach.right || p[0] >= b.right - reach.left || p[1] <= b.bottom - reach.top ||
               p[1] >= b.top - reach.bottom;
    };
    // the shot's tag: B at the screen's left edge, its balloon on "You (mic on)"
    const auto at = T::LayoutPoint(84.0f, 311.0f, 1280.0f, 720.0f);
    REQUIRE_FALSE(clear_of(at, hud));
    const auto moved = T::Avoid("B", at, {hud});
    REQUIRE(moved);
    CHECK(clear_of(*moved, hud));
    CHECK(std::fabs((*moved)[0]) <= 1920.0f);
    CHECK(std::fabs((*moved)[1]) <= 1080.0f);
    // moved across the nearest side only (here: up, over the panel's top edge), x kept
    CHECK((*moved)[0] == doctest::Approx(at[0]));
    CHECK((*moved)[1] == doctest::Approx(hud.top - reach.bottom));
    // a tag already clear is not moved
    const std::array<float, 2> far{800.0f, 0.0f};
    CHECK(T::Avoid("B", far, {hud}) == far);
    CHECK(T::Avoid("B", far, {}) == far);
    // a longer name: a wider balloon, moved further
    CHECK(T::TagWidth("Sheik the Wanderer") > T::TagWidth("B"));
    // a tag at a tall panel's right side goes right, by its own (wider) balloon
    const T::Box tall{-1920.0f, -1420.0f, -600.0f, 600.0f};
    const std::array<float, 2> low{tall.right - 10.0f, 0.0f};
    CHECK(T::Avoid("Sheik the Wanderer", low, {tall}) ==
          std::array<float, 2>{tall.right - T::TagReach("Sheik the Wanderer").left, 0.0f});
    // and at a panel on the right it goes left by its whole balloon, which grows to the right of its point
    const T::Box right{1420.0f, 1920.0f, -600.0f, 600.0f};
    CHECK(T::Avoid("Sheik the Wanderer", {1000.0f, 0.0f}, {right}) ==
          std::array<float, 2>{right.left - T::TagReach("Sheik the Wanderer").right, 0.0f});
}

TEST_CASE("native tags: tag-hud-0130, every screen edge and the minimap corner") {
    const T::Box reach = T::TagReach("B");
    // a box on the bottom edge (a minimap-like corner, 552 wide, 690 right and below the middle as the dungeon frame)
    const T::Box mini{1536.0f - 276.0f, 1536.0f + 276.0f, -690.0f - 276.0f, -690.0f + 276.0f};
    // inside its lower right: right is off the canvas, down is off the canvas: the nearest that stays on it
    const auto m = T::Avoid("B", {1700.0f, -900.0f}, {mini});
    REQUIRE(m);
    CHECK((*m)[0] >= -1920.0f);
    CHECK((*m)[0] <= 1920.0f);
    CHECK((*m)[1] <= 1080.0f);
    CHECK((*m)[1] >= -1080.0f);
    CHECK(((*m)[0] <= mini.left - reach.right || (*m)[1] >= mini.top - reach.bottom));
    // a box over the whole top edge: pushed down under it
    const T::Box top{-1920.0f, 1920.0f, 700.0f, 1080.0f};
    const auto t = T::Avoid("B", {0.0f, 1000.0f}, {top});
    REQUIRE(t);
    CHECK((*t)[1] == doctest::Approx(700.0f - reach.top));
    // a box the whole canvas: no place, the tag is left out
    const T::Box all{-1920.0f, 1920.0f, -1080.0f, 1080.0f};
    CHECK_FALSE(T::Avoid("B", {0.0f, 0.0f}, {all}));
    // two boxes side by side: out of both (not pushed from one into the other)
    // (their reaches overlap: going right out of a lands in b, going left out of b lands in a)
    const T::Box a{-1920.0f, -1000.0f, -200.0f, 200.0f}, b{-900.0f, 0.0f, -200.0f, 200.0f};
    const auto ab = T::Avoid("B", {-1010.0f, 0.0f}, {a, b});
    REQUIRE(ab);
    for (const T::Box& x : {a, b}) {
        CHECK(((*ab)[0] <= x.left - reach.right || (*ab)[0] >= x.right - reach.left ||
               (*ab)[1] <= x.bottom - reach.top || (*ab)[1] >= x.top - reach.bottom));
    }
}

TEST_CASE("native tags: tag-hud-0130, a shown pane (global matrix + own size) as a keep-out box") {
    // a banner-like text pane: 1600 x 120, scale 1, its place 0 across and 700 up (the canvas: centre 0, y up)
    float m[12] = {1, 0, 0, 0, 1, 0, 0, 0, 1, 0.0f, 700.0f, 0};
    auto b = T::PaneBox(m, 1600.0f, 120.0f);
    REQUIRE(b);
    CHECK(b->left == doctest::Approx(-800.0f));
    CHECK(b->right == doctest::Approx(800.0f));
    CHECK(b->bottom == doctest::Approx(640.0f));
    CHECK(b->top == doctest::Approx(760.0f));
    // scaled (row 326's narrower picture: the UI drawn at k < 1) and moved: the size goes with the scale
    float k[12] = {0.6f, 0, 0, 0, 0.5f, 0, 0, 0, 1, -300.0f, -500.0f, 0};
    b = T::PaneBox(k, 1000.0f, 400.0f);
    REQUIRE(b);
    CHECK(b->left == doctest::Approx(-600.0f));
    CHECK(b->right == doctest::Approx(0.0f));
    CHECK(b->bottom == doctest::Approx(-600.0f));
    CHECK(b->top == doctest::Approx(-400.0f));
    // not believable: no size, a size or matrix not finite, larger than the canvas
    CHECK_FALSE(T::PaneBox(m, 0.0f, 120.0f));
    CHECK_FALSE(T::PaneBox(m, 1600.0f, std::nanf("")));
    float bad[12] = {1, 0, 0, 0, 1, 0, 0, 0, 1, std::numeric_limits<float>::infinity(), 0, 0};
    CHECK_FALSE(T::PaneBox(bad, 100.0f, 100.0f));
    CHECK_FALSE(T::PaneBox(m, 5000.0f, 100.0f));
    // a tag over the banner's box goes out of it
    const auto at = T::Avoid("B", {0.0f, 700.0f}, {*T::PaneBox(m, 1600.0f, 120.0f)});
    REQUIRE(at);
    // (up is nearest: the balloon stands just over the box, whole on the picture)
    CHECK((*at)[1] == doctest::Approx(760.0f - T::TagReach("B").bottom));
    CHECK((*at)[1] + T::TagReach("B").top <= 1080.0f);
}

// Seen in the game 2026-12-23: a 16-letter name's balloon ran off the picture's right edge (only its point was kept on
// the picture, and the balloon was taken as centred on it), and a tag showed behind the banner's line.
TEST_CASE("native tags: the whole balloon stays on the picture and off the banner's frame, a long name too") {
    const std::string name(16, 'W');
    const T::Box reach = T::TagReach(name);
    CHECK(reach.right - 2.0f * T::kTagMargin >= 1082.0f);   // (as measured)
    CHECK(reach.left <= 0.0f);
    // the picture's right half, nothing to keep out of: 785 of 960 px across
    std::vector<T::Spot> spots = {{name, 1046.0f, 420.0f, 1.0f, 0xFFFFFF, ""}};
    auto plan = T::PlanParts(spots, 1280, 720);
    REQUIRE(plan.size() == 1);
    CHECK(plan[0].at[0] + reach.right <= 1920.5f);
    CHECK(plan[0].at[1] == doctest::Approx(T::LayoutPoint(1046.0f, 420.0f, 1280, 720)[1]));
    // at the left edge it is whole as it is: not moved
    spots[0].x = 2.0f;
    plan = T::PlanParts(spots, 1280, 720);
    REQUIRE(plan.size() == 1);
    CHECK(plan[0].at[0] == doctest::Approx(-1914.0f));
    // the banner's frame, widened (3010 x 136 at y 568): a tag whose balloon would lie on it goes under or over it
    const float m[12] = {1, 0, 0, 0, 1, 0, 0, 0, 1, 0.0f, 568.0f, 0};
    const auto frame = T::PaneBox(m, 3010.0f, 136.0f);
    REQUIRE(frame);
    for (float y = 0.0f; y < 720.0f; y += 20.0f) {
        CAPTURE(y);
        spots[0].x = 665.0f, spots[0].y = y;
        plan = T::PlanParts(spots, 1280, 720, {*frame});
        REQUIRE(plan.size() == 1);
        CHECK((plan[0].at[1] + T::kTagBottom >= frame->top || plan[0].at[1] + T::kTagBottom + T::kTagHeight <= frame->bottom));
        CHECK(plan[0].at[1] + reach.top <= 1080.5f);
    }
}

// NEXT2-202: a tag at the right edge lay partly under the game's item box. The game's HUD with everything shown, as its
// layouts place it, a banner and a minimap: a tag anywhere is whole on the picture, off all of it, and never left out.
TEST_CASE("native tags: off the item box and every other piece of the game's HUD, at all four edges") {
    const auto box = [](float x, float y, float w, float h) {
        const float m[12] = {1, 0, 0, 0, 1, 0, 0, 0, 1, x, y, 0};
        return *T::PaneBox(m, w, h);
    };
    const T::Box item = box(1626, 822, 323, 418);
    const std::vector<T::Box> hud = {item, box(1270, 886, 332, 180), box(-1140, 896, 1300, 212), box(-1560, 918, 1256, 155),
                                     box(-1743, 302, 354, 530), box(-1632, 294, 200, 200), box(1199, 926, 760, 120),
                                     box(1199, 738, 760, 120), box(0, -792, 1062, 177), box(0, 904, 990, 130),
                                     box(0, 568, 3010, 136), box(1536, -690, 552, 552)};
    for (const std::string& name : {std::string("B"), std::string(16, 'W')}) {
        const T::Box reach = T::TagReach(name);
        for (float x = -1920.0f; x <= 1920.0f; x += 60.0f) {
            for (float y = -1080.0f; y <= 1080.0f; y += 60.0f) {
                CAPTURE(name);
                CAPTURE(x);
                CAPTURE(y);
                const auto p = T::Avoid(name, {x, y}, hud);
                REQUIRE(p);
                CHECK((*p)[0] + reach.right <= 1920.5f);
                CHECK((*p)[1] + reach.top <= 1080.5f);
                for (const T::Box& b : hud) {
                    CHECK(((*p)[0] + reach.right <= b.left + 0.5f || (*p)[0] + reach.left >= b.right - 0.5f ||
                           (*p)[1] + reach.top <= b.bottom + 0.5f || (*p)[1] + reach.bottom >= b.top - 0.5f));
                }
            }
        }
    }
    // the item box alone: a tag beside it is not moved, one that runs under it is
    CHECK(T::Avoid("B", {1000.0f, 822.0f}, {item}) == std::array<float, 2>{1000.0f, 822.0f});
    CHECK(T::Avoid("B", {1400.0f, 750.0f}, {item}) != std::array<float, 2>{1400.0f, 750.0f});
    // a part of a wide pane, scaled and moved with it
    const float half[12] = {0.5f, 0, 0, 0, 0.5f, 0, 0, 0, 1, 100.0f, 10.0f, 0};
    const auto part = T::PaneBox(half, -1000.0f, 200.0f, 100.0f, 40.0f);
    REQUIRE(part);
    CHECK(part->left == doctest::Approx(-425.0f));
    CHECK(part->right == doctest::Approx(-375.0f));
    CHECK(part->bottom == doctest::Approx(100.0f));
    CHECK(part->top == doctest::Approx(120.0f));
}

TEST_CASE("native tags: tag-hud-0130, PlanParts keeps every tag out of the HUD panels") {
    const T::Box hud{-1920.0f, -1420.0f, -40.0f, 250.0f};
    std::vector<T::Spot> spots = {{"B", 84.0f, 311.0f, 1.0f, 0xFFFFFF, ""}, {"C", 640.0f, 360.0f, 1.0f, 0xFFFFFF, ""}};
    const auto plain = T::PlanParts(spots, 1280, 720);
    const auto kept = T::PlanParts(spots, 1280, 720, {hud});
    REQUIRE(plain.size() == 2);
    REQUIRE(kept.size() == 2);
    CHECK(kept[0].at == plain[0].at);           // C, in the middle: untouched
    CHECK(kept[1].at != plain[1].at);           // B, on the HUD: moved
    CHECK(kept[1].at == *T::Avoid("B", plain[1].at, {hud}));
    // no room anywhere: left out
    CHECK(T::PlanParts(spots, 1280, 720, {T::Box{-1920.0f, 1920.0f, -1080.0f, 1080.0f}}).empty());
}

TEST_CASE("native tags: row 341, the typing / talking mark goes after the name, kept whole after the cut") {
    std::vector<T::Spot> spots{{std::string(80, 'W'), 100.0f, 100.0f, 1.0f, 0x112233, " … ♪"},
                               {"Zelda", 120.0f, 100.0f, 1.0f, 0x112233, ""}};
    const auto plan = T::PlanParts(spots, 1280, 720);
    REQUIRE(plan.size() == 2);
    CHECK(plan[0].name == "Zelda");   // no mark: as before
    CHECK(plan[1].name == std::string(T::kNameBytes, 'W') + " … ♪");
}

TEST_CASE("native tags: the balloon screen found by its vtable among the UI manager's screens") {
    FakeGame g;
    CHECK(T::ScreenByVtable(g, T::addr::kBalloonVtable) == 0);   // no manager yet
    SetUp(g);
    CHECK(T::ScreenByVtable(g, T::addr::kBalloonVtable) == kScreen);
    CHECK(T::ScreenByVtable(g, 0x42) == 0);
    CoopNativeUi::SetSceneLoading(true);   // party-hud-crash-c126: no screen handed out while a scene loads
    CHECK(T::ScreenByVtable(g, T::addr::kBalloonVtable) == 0);
    CoopNativeUi::SetSceneLoading(false);
    // (after the load: listed but not live until the game's HUD screen has run, or the screen itself runs)
    CoopNativeUi::SetRunningScreens(std::vector<std::uint64_t>{}, false);
    CHECK(T::ScreenByVtable(g, T::addr::kBalloonVtable) == 0);
    CoopNativeUi::SetRunningScreens(std::vector<std::uint64_t>{kScreen}, false);
    CHECK(T::ScreenByVtable(g, T::addr::kBalloonVtable) == kScreen);
    CoopNativeUi::SetRunningScreens(std::vector<std::uint64_t>{}, true);
    CHECK(T::ScreenByVtable(g, T::addr::kBalloonVtable) == kScreen);
}

TEST_CASE("native tags: a pane moved as f_8022a3e0 does") {
    FakeGame g;
    const std::uint64_t pane = 0xc0000000;
    g.Put<std::uint32_t>(pane + T::addr::kPaneFlags, 1u << 8);
    CHECK_FALSE(T::MovePane(g, pane, {10, 20}));   // placed another way: left alone
    CHECK(g.Get<float>(pane + T::addr::kPaneXY) == 0.0f);
    g.Put<std::uint32_t>(pane + T::addr::kPaneFlags, 1u << 20);
    g.Put<std::uint32_t>(pane, 0);
    g.Put<std::uint32_t>(pane + 4, 0x40);
    CHECK(T::MovePane(g, pane, {10, 20}));
    CHECK(g.Get<float>(pane + T::addr::kPaneXY) == 10.0f);
    CHECK(g.Get<float>(pane + T::addr::kPaneXY + 4) == 20.0f);
    CHECK(g.Get<std::uint32_t>(pane) == 0x40);   // the dirty bit set as the game does
    CHECK(g.Count(T::addr::kPaneMarkA) == 1);
    CHECK(g.Count(T::addr::kPaneMarkB) == 1);
    g.calls.clear();
    CHECK(T::MovePane(g, pane, {10, 20}));   // same place: nothing told
    CHECK(g.calls.empty());
}

TEST_CASE("native tags: balloons named, coloured, moved and shown, hidden again when no longer needed") {
    FakeGame g;
    T::Balloons b;
    // Solo or before a load: no screen, nothing touched, no memory asked.
    CHECK_FALSE(b.Step(g, {{"Saria", 640, 300, 1.0f, 0xFF0000, ""}}, 1280, 720));
    CHECK(g.Count(T::addr::kMalloc) == 0);
    SetUp(g);
    // No tags: no memory asked either.
    CHECK(b.Step(g, {}, 1280, 720));
    CHECK(g.Count(T::addr::kMalloc) == 0);

    const std::uint64_t text = 0xd0000000;
    g.text_pane = text;
    g.Put<std::uint32_t>(text + T::addr::kPaneFlags, 2u << 22);   // a text pane
    g.Put<std::uint64_t>(text + 8, text + 0x100);
    g.Put<std::uint64_t>(text + 0x108, 0xd0001000);               // its text box
    REQUIRE(b.Step(g, {{"Mido", 320, 300, 1.0f, 0x00FF00, ""}, {"Saria", 640, 300, 1.0f, 0xFF0000, ""}}, 1280, 720));
    CHECK(g.Count(T::addr::kMalloc) == 1);
    CHECK(b.shown() == 2);
    // Saria (the nearest) on part 15: her name from the block's slot 15, as the game's text setter takes it.
    const std::uint64_t block = g.next_malloc;
    const std::uint64_t slot = block + T::Balloons::NameSlot(15, 0);
    CHECK(g.Get<std::uint64_t>(slot) == slot + 24);
    CHECK(g.Get<std::uint32_t>(slot + 8) == 5);
    CHECK(g.Get<std::int64_t>(slot + 16) == -1);
    CHECK(g.Str(slot + 24) == "Saria");
    bool named = false;
    for (const auto& c : g.calls) {
        if (c.f == kBase + T::addr::kSetPaneText && c.x[0] == PartObj(15)) {
            named = c.x[2] == slot && g.Str(c.x[1]) == "T_Text_00" && c.x[3] == 1;
        }
    }
    CHECK(named);
    // Her colour on both of the text box's colours.
    CHECK(g.Count(T::addr::kTextColour0) == 2);
    CHECK(g.Count(T::addr::kTextColour1) == 2);
    const std::uint64_t rgba = block + T::Balloons::NameSlot(16, 0) + 15 * 16;
    CHECK(g.Get<float>(rgba) == 1.0f);
    CHECK(g.Get<float>(rgba + 4) == 0.0f);
    // Her part's root pane at her layout point, shown.
    const std::uint64_t root = PartObj(15) + 0x1000;
    CHECK(g.Get<float>(root + T::addr::kPaneXY) == doctest::Approx(0.0f));
    CHECK(g.Get<float>(root + T::addr::kPaneXY + 4) == doctest::Approx(1080.0f - 300.0f / 720.0f * 2160.0f));
    std::size_t shows = 0;
    for (const auto& c : g.calls) shows += c.f == kBase + T::addr::kPaneShow && c.x[1] == 1;
    CHECK(shows == 3);   // the two parts' roots and the screen's root (hidden: no NPC balloon ran)
    // nametags-300: each part opened as the balloon step opens its own (f_80020d00(part, 0, 0, 1, part+0x30 != 0)):
    // a part only shown stays closed and is not seen.
    std::size_t opens = 0;
    for (const auto& c : g.calls) {
        opens += c.f == kBase + T::addr::kLayoutOpen && (c.x[0] == PartObj(15) || c.x[0] == PartObj(14)) &&
                 c.x[1] == 0 && c.x[2] == 0 && c.x[3] == 1 && c.x[4] == 0;
    }
    CHECK(opens == 2);
    CHECK(g.Get<std::uint8_t>(PartObj(15) + T::addr::kLayoutState) == 2);
    CHECK((g.Get<std::uint32_t>(kLayout + 0x1000 + T::addr::kPaneFlags) & 1u) == 1u);
    CHECK(b.seen().shown == 2);
    CHECK(b.seen().open == 2);
    CHECK(b.seen().screen_root);

    // Next frame, only Mido: he takes part 15 (renamed), part 14 fades (row 379) and is hidden at the next frame;
    // nothing new asked of the game's memory.
    g.calls.clear();
    REQUIRE(b.Step(g, {{"Mido", 320, 300, 1.0f, 0x00FF00, ""}}, 1280, 720));
    CHECK(g.Count(T::addr::kMalloc) == 0);
    CHECK(b.shown() == 1);
    // give-revive-0130: renamed in the part's next slot; the one the box showed (Saria) is not written over.
    CHECK(g.Str(slot + 24) == "Saria");
    CHECK(g.Str(block + T::Balloons::NameSlot(15, 1) + 24) == "Mido");
    CHECK(g.Get<float>(PartObj(14) + 0x1000 + T::addr::kPaneOwnAlpha) == 0.0f);
    CHECK_FALSE(b.Settled());
    REQUIRE(b.Step(g, {{"Mido", 320, 300, 1.0f, 0x00FF00, ""}}, 1280, 720));
    CHECK(g.Get<float>(PartObj(14) + 0x1000 + T::addr::kPaneOwnAlpha) == 1.0f);
    bool hid14 = false;
    for (const auto& c : g.calls) hid14 |= c.f == kBase + T::addr::kPaneShow && c.x[0] == PartObj(14) + 0x1000 && c.x[1] == 0;
    CHECK(hid14);
    // ... and closed as the balloon step closes its own (f_80220320(part, 0, 0, 1)); part 15, open, not opened again.
    CHECK(g.Count(T::addr::kLayoutClose) == 1);
    CHECK(g.Get<std::uint8_t>(PartObj(14) + T::addr::kLayoutState) == 0);
    CHECK(g.Count(T::addr::kLayoutOpen) == 0);
    // The game hid the screen's root (its NPC behind the camera): shown again while ours are up.
    g.Put<std::uint32_t>(kLayout + 0x1000 + T::addr::kPaneFlags, 0);
    b.Step(g, {{"Mido", 320, 300, 1.0f, 0x00FF00, ""}}, 1280, 720);
    CHECK(b.seen().screen_root);
    // The same again: no new name and no new colour.
    g.calls.clear();
    b.Step(g, {{"Mido", 320, 300, 1.0f, 0x00FF00, ""}}, 1280, 720);
    CHECK(g.Count(T::addr::kSetPaneText) == 0);
    CHECK(g.Count(T::addr::kTextColour0) == 0);
    b.HideAll(g);
    CHECK(b.shown() == 0);
    CHECK(g.Get<std::uint8_t>(PartObj(15) + T::addr::kLayoutState) == 0);
    // We showed the screen's root: given back hidden with our last tag (row 379: faded first, hidden at the next
    // call, its own alpha put back for the game's own balloons).
    CHECK((g.Get<std::uint32_t>(kLayout + 0x1000 + T::addr::kPaneFlags) & 1u) == 1u);
    CHECK(g.Get<float>(kLayout + 0x1000 + T::addr::kPaneOwnAlpha) == 0.0f);
    CHECK_FALSE(b.Settled());
    b.HideAll(g);
    CHECK((g.Get<std::uint32_t>(kLayout + 0x1000 + T::addr::kPaneFlags) & 1u) == 0u);
    CHECK(g.Get<float>(kLayout + 0x1000 + T::addr::kPaneOwnAlpha) == 1.0f);
    CHECK(b.Settled());
    CHECK(g.hidden_lit == 0);
}

TEST_CASE("native tags: row 379, a tag's root and the forced screen root are never hidden lit") {
    FakeGame g;
    SetUp(g);
    T::Balloons b;
    const std::uint64_t root14 = PartObj(14) + 0x1000, screen_root = kLayout + 0x1000;
    const auto lit = [&](std::uint64_t p) { return (g.Get<std::uint32_t>(p + T::addr::kPaneFlags) & 1u) != 0; };
    const auto own = [&](std::uint64_t p) { return g.Get<float>(p + T::addr::kPaneOwnAlpha); };
    const std::vector<T::Spot> two = {{"Mido", 320, 300, 1.0f, 0x00FF00, ""}, {"Saria", 640, 300, 1.0f, 0xFF0000, ""}};
    const std::vector<T::Spot> one = {{"Mido", 320, 300, 1.0f, 0x00FF00, ""}};
    REQUIRE(b.Step(g, two, 1280, 720));
    CHECK(lit(root14));
    // Saria's tag goes and comes back while it fades: shown again at once, its own alpha back, never hidden.
    b.Step(g, one, 1280, 720);
    CHECK(lit(root14));
    CHECK(own(root14) == 0.0f);
    b.Step(g, two, 1280, 720);
    CHECK(lit(root14));
    CHECK(own(root14) == 1.0f);
    // Everyone goes: the tags' roots and the screen root we showed fade, then are hidden with their alpha put back.
    b.Step(g, {}, 1280, 720);
    CHECK(lit(screen_root));
    CHECK(own(screen_root) == 0.0f);
    CHECK_FALSE(b.Settled());
    b.Step(g, {}, 1280, 720);
    CHECK_FALSE(lit(screen_root));
    CHECK_FALSE(lit(root14));
    CHECK(own(screen_root) == 1.0f);
    CHECK(own(root14) == 1.0f);
    CHECK(b.Settled());
    // The game hides the screen root itself while ours fades: shown again with its alpha back when a tag comes.
    b.Step(g, one, 1280, 720);
    CHECK(lit(screen_root));
    b.Step(g, {}, 1280, 720);
    g.Put<std::uint32_t>(screen_root + T::addr::kPaneFlags, 0u);   // (its NPC behind the camera)
    b.Step(g, one, 1280, 720);
    CHECK(lit(screen_root));
    CHECK(own(screen_root) == 1.0f);
    CHECK(g.hidden_lit == 0);
}

TEST_CASE("native tags: give-revive-0130, a name whose typing mark comes and goes never rewrites a slot still drawn") {
    // Balloons::Name rewrote the part's ONE slot in place on each change of the name (row 341's mark " …" coming and
    // going while a player types), while the box (which keeps the pointer) and a picture drawn 1 to 3 frames later
    // could still read it.
    FakeGame g;
    T::Balloons b;
    SetUp(g);
    const std::uint64_t text = 0xd0000000;
    g.text_pane = text;
    g.Put<std::uint32_t>(text + T::addr::kPaneFlags, 2u << 22);
    g.Put<std::uint64_t>(text + 8, text + 0x100);
    g.Put<std::uint64_t>(text + 0x108, 0xd0001000);
    std::uint64_t shown = 0;                       // the slot the box points at
    std::string shown_name;
    std::map<std::uint64_t, int> left_at;          // slot -> the step the box stopped showing it
    std::string want;
    int sets = 0;
    for (int step = 0; step < 60; ++step) {
        // The mark changes every step, every 2nd step, then every 5th: each pattern a player's typing can make.
        const int every = step < 20 ? 1 : step < 40 ? 2 : 5;
        const bool typing = (step / every) % 2 == 1;
        g.calls.clear();
        REQUIRE(b.Step(g, {{"Saria", 640, 300, 1.0f, 0xFF0000, typing ? " …" : ""}}, 1280, 720));
        want = typing ? "Saria …" : "Saria";
        if (shown != 0) CHECK(g.Str(shown + 24) == shown_name);   // the box's text is never written under it
        for (const auto& c : g.calls) {
            if (c.f != kBase + T::addr::kSetPaneText || c.x[0] != PartObj(15)) continue;
            const std::uint64_t slot = c.x[2];
            ++sets;
            CHECK(slot != shown);
            if (const auto it = left_at.find(slot); it != left_at.end()) {
                CHECK(step - it->second >= static_cast<int>(T::Balloons::kNameReuseSteps));
            }
            if (shown != 0) left_at[shown] = step;
            shown = slot;
            shown_name = g.Str(slot + 24);
        }
        CHECK(shown_name.rfind("Saria", 0) == 0);
    }
    CHECK(sets >= 12);   // (the name still follows: at most a few steps behind)
    // Steady: the last name is set within kNameReuseSteps steps.
    for (int k = 0; k < 8; ++k) {
        g.calls.clear();
        b.Step(g, {{"Saria", 640, 300, 1.0f, 0xFF0000, ""}}, 1280, 720);
        for (const auto& c : g.calls) {
            if (c.f == kBase + T::addr::kSetPaneText && c.x[0] == PartObj(15)) shown = c.x[2];
        }
    }
    CHECK(g.Str(shown + 24) == "Saria");
}

TEST_CASE("native tags: a part with animations: opened by the game's call, its root left to the animation") {
    FakeGame g;
    SetUp(g);
    g.Put<std::uint64_t>(PartObj(15) + T::addr::kLayoutAnims, 0xe0000000);   // an in animation
    g.Put<std::uint64_t>(PartObj(15) + T::addr::kLayoutOpenArg, 0xe0001000);
    g.Put<std::uint32_t>(kLayout + 0x1000 + T::addr::kPaneFlags, 1u);      // an NPC balloon showed the screen root
    T::Balloons b;
    REQUIRE(b.Step(g, {{"Saria", 640, 300, 1.0f, 0xFF0000, ""}}, 1280, 720));
    bool opened = false;
    for (const auto& c : g.calls) opened |= c.f == kBase + T::addr::kLayoutOpen && c.x[0] == PartObj(15) && c.x[4] == 1;
    CHECK(opened);
    for (const auto& c : g.calls) CHECK_FALSE((c.f == kBase + T::addr::kPaneShow && c.x[0] == PartObj(15) + 0x1000));
    CHECK_FALSE((g.Count(T::addr::kPaneShow) != 0));   // the screen root was shown already: left as the game has it
    b.HideAll(g);
    CHECK(g.Count(T::addr::kLayoutClose) == 1);
    CHECK((g.Get<std::uint32_t>(kLayout + 0x1000 + T::addr::kPaneFlags) & 1u) == 1u);   // not ours to hide
}

TEST_CASE("native tags: a part with animations left pale after a load is worked out again by the game") {
    FakeGame g;
    SetUp(g);
    g.Put<std::uint64_t>(PartObj(15) + T::addr::kLayoutAnims, 0xe0000000);   // an in animation
    const std::uint64_t root = PartObj(15) + 0x1000;
    g.parent = 0xe1000000;
    g.Put<std::uint32_t>(root + CoopPaneAlpha::kFlags, CoopPaneAlpha::kShown | CoopPaneAlpha::kOwnUsed);
    g.Put<float>(root + CoopPaneAlpha::kOwn, 1.0f);
    g.Put<float>(root + CoopPaneAlpha::kDrawn, 0.3f);
    g.Put<float>(g.parent + CoopPaneAlpha::kDrawn, 1.0f);
    T::Balloons balloons;
    REQUIRE(balloons.Step(g, {{"Saria", 640, 300, 1.0f, 0xFF0000, ""}}, 1280, 720));
    std::size_t marked = 0;
    for (const auto& c : g.calls) marked += c.f == kBase + CoopPaneAlpha::kMarkAgain && c.x[0] == root;
    CHECK(marked == 1);
}

TEST_CASE("native tags: no colour on a pane that is not a text pane, no memory: said, nothing shown") {
    FakeGame g;
    SetUp(g);
    g.text_pane = 0xd0000000;   // flags 0: a null pane
    T::Balloons b;
    REQUIRE(b.Step(g, {{"Saria", 640, 300, 1.0f, 0xFF0000, ""}}, 1280, 720));
    CHECK(g.Count(T::addr::kTextColour0) == 0);
    CHECK(b.shown() == 1);

    FakeGame h;
    SetUp(h);
    h.malloc_ok = false;
    T::Balloons c;
    CHECK_FALSE(c.Step(h, {{"Saria", 640, 300, 1.0f, 0xFF0000, ""}}, 1280, 720));
    CHECK(c.no_memory());
    CHECK(c.shown() == 0);
    CHECK(h.Count(T::addr::kSetPaneText) == 0);
}

TEST_CASE("native tags: the map probe lists the MapIcon layouts a screen points at, with their offsets") {
    FakeGame g;
    const std::uint64_t screen = 0xe0000000;
    const auto layout = [&](std::uint64_t at, const char* name) {
        g.Put<std::uint64_t>(at + 0xf8, at + 0x800);           // its resource
        g.Put<std::uint64_t>(at + 0x800 + 0x18, at + 0x900);   // the resource's name
        g.Write(at + 0x900, name, std::strlen(name) + 1);
    };
    layout(0xe1000000, "PaMapIconPlayer_00");
    layout(0xe2000000, "PaMapFloorTabBtn_00");
    g.Put<std::uint64_t>(screen + 0x10, 0xe1000000);
    g.Put<std::uint64_t>(screen + 0x18, 0xe2000000);
    g.Put<std::uint64_t>(screen + 0x20, 0x1234);       // not a guest pointer
    g.Put<std::uint64_t>(screen + 0x28, 0xe3000000);   // a pointer to something with no name
    const auto held = T::LayoutsHeld(g, screen, 0x100, "MapIcon");
    REQUIRE(held.size() == 1);
    CHECK(held[0].offset == 0x10);
    CHECK(held[0].layout == 0xe1000000);
    CHECK(held[0].name == "PaMapIconPlayer_00");
    CHECK(T::LayoutsHeld(g, screen, 0x100, "").size() == 2);
    CHECK(T::LayoutsHeld(g, 0, 0x100, "").empty());
}

// Row 379 (flash-379-big): CoopShowStep::Step, the one fade step the pause menu's - page (the Players rows' hearts,
// lines, title, note, help, column) and the + page's lists now share with the tags. A pane on a page that slid or
// changed words while it was hidden must never come back for a frame as its last calc left it.
namespace {
struct StepPane {
    bool visible = false;
    float own = 1.0f;
    int hidden_lit = 0;       // hidden while lit (visible, own alpha not 0): its next show draws the old frame
    int calls = 0;
};
struct StepOps {
    StepPane& p;
    bool shown() { return p.visible; }
    std::optional<float> own() { return p.own; }
    bool alpha(float a) { return ++p.calls, p.own = a, true; }
    bool show(bool on) {
        ++p.calls;
        if (!on && p.visible && p.own != 0.0f) ++p.hidden_lit;
        p.visible = on;
        return true;
    }
};
}  // namespace

TEST_CASE("row 379: CoopShowStep::Step fades a pane to alpha 0 before it hides it, and gives its alpha back") {
    StepPane p;
    StepOps ops{p};
    CoopShowStep::Fade f;
    f.shown = 0;
    CoopShowStep::Step(ops, f, true);   // shown
    CHECK(p.visible);
    CHECK(f.shown == 1);
    p.own = 0.55f;                      // (the page's dim line alpha)
    CoopShowStep::Step(ops, f, false);  // hide: alpha 0 first, still visible
    CHECK(p.visible);
    CHECK(p.own == 0.0f);
    CHECK(f.Fading());
    CoopShowStep::Step(ops, f, false);  // hidden at the next step, its alpha back for the next calc
    CHECK_FALSE(p.visible);
    CHECK(p.own == doctest::Approx(0.55f));
    CHECK(f.shown == 0);
    CHECK(p.hidden_lit == 0);
    const int calls = p.calls;
    CoopShowStep::Step(ops, f, false);  // settled: no calls every frame
    CHECK(p.calls == calls);
    // Shown again while fading: its alpha back at once, never left at 0.
    CoopShowStep::Step(ops, f, true);
    CoopShowStep::Step(ops, f, false);
    CHECK(f.Fading());
    CoopShowStep::Step(ops, f, true);
    CHECK(p.visible);
    CHECK(p.own == doctest::Approx(0.55f));
    CHECK(f.shown == 1);
    CHECK(p.hidden_lit == 0);
    // Unknown state (-1, a page found again): a visible pane is faded too, a hidden one left alone.
    CoopShowStep::Fade u;
    CoopShowStep::Step(ops, u, false);
    CHECK(u.Fading());
    CoopShowStep::Step(ops, u, false);
    CHECK(p.hidden_lit == 0);
    CoopShowStep::Fade h;
    const int before = p.calls;
    CoopShowStep::Step(ops, h, false);
    CHECK(h.shown == 0);
    CHECK(p.calls == before);
}

TEST_CASE("review-b212-2: a fade cut short (its Fade forgotten mid-fade) never leaves the pane unseen when shown") {
    StepPane p;
    StepOps ops{p};
    CoopShowStep::Fade f;
    f.shown = 0;
    p.own = 0.8f;
    CoopShowStep::Step(ops, f, true);
    CoopShowStep::Step(ops, f, false);   // fading: visible, own alpha 0
    REQUIRE(f.Fading());
    REQUIRE(p.own == 0.0f);
    f = {};                              // forgotten (a page closed, a screen looked up again)
    CoopShowStep::Step(ops, f, true);    // shown from "unknown"
    CHECK(p.visible);
    CHECK(p.own == doctest::Approx(1.0f));
    // The pane hidden by its owner at alpha 0 (a page's look-up), its state "hidden": shown again, seen.
    CoopShowStep::Step(ops, f, false);
    p.visible = false;
    CoopShowStep::Fade g;
    g.shown = 0;
    CoopShowStep::Step(ops, g, true);
    CHECK(p.visible);
    CHECK(p.own > 0.0f);
    // A pane whose own alpha is not 0 is left as its caller set it.
    p.visible = false, p.own = 0.45f;
    CoopShowStep::Fade h;
    h.shown = 0;
    CoopShowStep::Step(ops, h, true);
    CHECK(p.own == doctest::Approx(0.45f));
}

TEST_CASE("review-b212-2: the balloon screen gone a step mid-fade and back: its root is never left lit at alpha 0") {
    FakeGame g;
    SetUp(g);
    T::Balloons b;
    const std::uint64_t screen_root = kLayout + 0x1000;
    const auto lit = [&](std::uint64_t p) { return (g.Get<std::uint32_t>(p + T::addr::kPaneFlags) & 1u) != 0; };
    const auto own = [&](std::uint64_t p) { return g.Get<float>(p + T::addr::kPaneOwnAlpha); };
    const std::vector<T::Spot> one = {{"Mido", 320, 300, 1.0f, 0x00FF00, ""}};
    REQUIRE(b.Step(g, one, 1280, 720));
    REQUIRE(lit(screen_root));
    b.Step(g, {}, 1280, 720);   // ours gone: the root we showed fades
    REQUIRE(lit(screen_root));
    REQUIRE(own(screen_root) == 0.0f);
    g.Put<std::uint32_t>(kManager + T::addr::kUiCount, 0);   // no screen found this step
    b.Step(g, {}, 1280, 720);
    g.Put<std::uint32_t>(kManager + T::addr::kUiCount, 2);   // the same screen back
    b.Step(g, {}, 1280, 720);
    b.Step(g, {}, 1280, 720);
    CHECK_FALSE((lit(screen_root) && own(screen_root) == 0.0f));
    CHECK(own(screen_root) == 1.0f);
    // The game shows its root for its own balloon: seen (its alpha was put back).
    g.Put<std::uint32_t>(screen_root + T::addr::kPaneFlags, 1u);
    CHECK(own(screen_root) == 1.0f);
    // A tag again: the root lit and seen.
    b.Step(g, one, 1280, 720);
    CHECK(lit(screen_root));
    CHECK(own(screen_root) == 1.0f);
}

TEST_CASE("review-b212-2: a new balloon screen made at an old one's address after a load is not faded or hidden by the old fade") {
    FakeGame g;
    SetUp(g);
    CoopNativeUi::SetSceneLoading(false);
    CoopNativeUi::SetRunningScreens(std::vector<std::uint64_t>{}, true);   // (the play UI up)
    T::Balloons b;
    const std::uint64_t screen_root = kLayout + 0x1000;
    const auto lit = [&](std::uint64_t p) { return (g.Get<std::uint32_t>(p + T::addr::kPaneFlags) & 1u) != 0; };
    const auto own = [&](std::uint64_t p) { return g.Get<float>(p + T::addr::kPaneOwnAlpha); };
    const std::vector<T::Spot> one = {{"Mido", 320, 300, 1.0f, 0x00FF00, ""}};
    REQUIRE(b.Step(g, one, 1280, 720));
    REQUIRE(lit(screen_root));
    b.Step(g, {}, 1280, 720);   // ours gone: the root we showed fades
    REQUIRE(own(screen_root) == 0.0f);
    // A load: every play screen freed; the new balloon screen made at the same address, its root lit by the game for
    // its own NPC balloon, at its own alpha.
    CoopNativeUi::SetSceneLoading(true);
    b.Step(g, {}, 1280, 720);
    CoopNativeUi::SetSceneLoading(false);
    CoopNativeUi::SetRunningScreens(std::vector<std::uint64_t>{}, true);
    g.Put<std::uint32_t>(screen_root + T::addr::kPaneFlags, 1u);
    g.Put<float>(screen_root + T::addr::kPaneOwnAlpha, 1.0f);
    b.Step(g, {}, 1280, 720);
    b.Step(g, {}, 1280, 720);
    CHECK(lit(screen_root));                  // the game's to show: not hidden by our old fade
    CHECK(own(screen_root) == 1.0f);          // nor faded
    CHECK(b.Settled());
    // Not a load (the screen not found for a step): the same screen, its fade kept and ended (as before).
    REQUIRE(b.Step(g, one, 1280, 720));
    g.Put<std::uint32_t>(screen_root + T::addr::kPaneFlags, 0u);   // (the game hid it: ours shows it)
    b.Step(g, one, 1280, 720);
    REQUIRE(lit(screen_root));
    b.Step(g, {}, 1280, 720);
    REQUIRE(own(screen_root) == 0.0f);
    g.Put<std::uint32_t>(kManager + T::addr::kUiCount, 0);
    b.Step(g, {}, 1280, 720);
    g.Put<std::uint32_t>(kManager + T::addr::kUiCount, 2);
    b.Step(g, {}, 1280, 720);
    b.Step(g, {}, 1280, 720);
    CHECK_FALSE(lit(screen_root));
    CHECK(own(screen_root) == 1.0f);
    CHECK(b.Settled());
}

TEST_CASE("row 387: a name tag's colour is its player's tunic, exactly, the Goron and Zora Tunics too") {
    using CoopNativeTags::TagColour;
    // The Kokiri tunic as painted (rc4: P2's red copy FF3030); never lightened (before: Lifted, FF7878)
    CHECK(TagColour("", 0xFF3030, 0xA83030, 0x3C5A96) == 0xFF3030u);
    CHECK(TagColour("Armor_Adult_Normal", 0x3070FF, 0xA83030, 0x3C5A96) == 0x3070FFu);
    // Worn mid-game: the Goron / Zora Tunic in its cloth colour (their look's, else the game's own)
    CHECK(TagColour("Armor_Adult_Goron", 0x3070FF, 0xA83030, 0x3C5A96) == 0xA83030u);
    CHECK(TagColour("Armor_Adult_Zora", 0x3070FF, 0xA83030, 0x12AB34) == 0x12AB34u);
    // Gauntlets or boots are no tunic; the colour is 0xRRGGBB (no alpha)
    CHECK(TagColour("Armor_Child_Gauntlet_Goron", 0x20D0E0, 0xA83030, 0x3C5A96) == 0x20D0E0u);
    CHECK(TagColour("", 0xFF123456, 0, 0) == 0x123456u);
}

namespace {

// Row 411: the slots part 15's box was pointed at by this step's kSetPaneText calls (in order).
std::vector<std::uint64_t> SetSlots(const FakeGame& g) {
    std::vector<std::uint64_t> out;
    for (const auto& c : g.calls) {
        if (c.f == kBase + T::addr::kSetPaneText && c.x[0] == PartObj(15)) out.push_back(c.x[2]);
    }
    return out;
}

}  // namespace

TEST_CASE("native tags: row 430, a part the game's own balloon wrote or holds is named again or left to it") {
    // Owner rc0130: a tag turned into random letters when an NPC had a speech bubble. The game's balloon step sets
    // its own text on a closed part and frees that text later; we believed our name was still set.
    FakeGame g;
    SetUp(g);
    const std::uint64_t pane = 0xc0000000, inner = 0xc0001000, box = 0xc0002000;
    g.text_pane = pane, g.text_box = box;
    g.Put<std::uint32_t>(pane + T::addr::kPaneFlags, 2u << 22);
    g.Put<std::uint64_t>(pane + 8, inner);
    g.Put<std::uint64_t>(inner + 8, box);
    const std::uint64_t record15 = kScreen + T::addr::kPartTable + 15 * T::addr::kPartStride;
    const std::uint64_t record14 = kScreen + T::addr::kPartTable + 14 * T::addr::kPartStride;
    T::Balloons b;
    const std::vector<T::Spot> one = {{"B", 960.0f, 540.0f, 1.0f, 0xFFFFFF, ""}};
    g.ms = 1000;
    REQUIRE(b.Step(g, one, 1920.0f, 1080.0f));
    CHECK(g.Count(T::addr::kSetPaneText) == 1);
    CHECK(g.Get<std::uint8_t>(record15 + T::addr::kPartTaken) == 1);   // the game's record says the part is taken
    const std::uint64_t ours = g.Get<std::uint64_t>(box + T::addr::kTextBoxText);
    CHECK(g.Str(ours) == "B");
    // The same name, the box untouched: nothing set again.
    g.ms += 16, g.calls.clear();
    REQUIRE(b.Step(g, one, 1920.0f, 1080.0f));
    CHECK(g.Count(T::addr::kSetPaneText) == 0);
    CHECK(b.renamed() == 0);
    // The game's balloon set its own text on the box: our name is set again, in another slot, at once.
    g.Put<std::uint64_t>(box + T::addr::kTextBoxText, 0x7000000);
    g.ms += 16, g.calls.clear();
    REQUIRE(b.Step(g, one, 1920.0f, 1080.0f));
    CHECK(g.Count(T::addr::kSetPaneText) == 1);
    CHECK(b.renamed() == 1);
    const std::uint64_t again = g.Get<std::uint64_t>(box + T::addr::kTextBoxText);
    CHECK(again != ours);
    CHECK(g.Str(again) == "B");
    // No tag: the part goes back to the game.
    g.ms += 16;
    b.Step(g, {}, 1920.0f, 1080.0f);
    CHECK(g.Get<std::uint8_t>(record15 + T::addr::kPartTaken) == 0);
    // The game's own balloon has part 15: the tag goes on part 14, part 15 is never opened, moved or named by us.
    g.Put<std::uint8_t>(record15 + T::addr::kPartTaken, 1);
    g.ms += 1000, g.calls.clear();
    REQUIRE(b.Step(g, one, 1920.0f, 1080.0f));
    CHECK(b.shown() == 1);
    CHECK(b.moved_parts() == 1);
    CHECK(g.Get<std::uint8_t>(record14 + T::addr::kPartTaken) == 1);
    for (const auto& c : g.calls) CHECK(c.x[0] != PartObj(15));
    // Tags off: ours given back, the game's mark left alone.
    b.HideAll(g);
    CHECK(g.Get<std::uint8_t>(record14 + T::addr::kPartTaken) == 0);
    CHECK(g.Get<std::uint8_t>(record15 + T::addr::kPartTaken) == 1);
}

TEST_CASE("native tags: row 449, a part goes back to the game only once closed, never with our name on it") {
    // Owner (owner-0140): "Player 2 had the blue player 1 name tag over themselves the entire time." A part given back
    // while still closing was taken by one of the game's own balloons, which sets its own text only on a closed part:
    // its bubble showed our name (P1's, in P1's colour) over its own speaker.
    FakeGame g;
    SetUp(g);
    g.slow_close = true;
    const std::uint64_t pane = 0xc0000000, inner = 0xc0001000, box = 0xc0002000;
    g.text_pane = pane, g.text_box = box;
    g.Put<std::uint32_t>(pane + T::addr::kPaneFlags, 2u << 22);
    g.Put<std::uint64_t>(pane + 8, inner);
    g.Put<std::uint64_t>(inner + 8, box);
    const std::uint64_t record15 = kScreen + T::addr::kPartTable + 15 * T::addr::kPartStride;
    T::Balloons b;
    const std::vector<T::Spot> one = {{"Gerudo", 960.0f, 540.0f, 1.0f, 0x3030FF, ""}};
    g.ms = 1000;
    REQUIRE(b.Step(g, one, 1920.0f, 1080.0f));
    REQUIRE(g.Get<std::uint8_t>(record15 + T::addr::kPartTaken) == 1);
    // The tag goes (P1 hidden for a moment): the part closes, and stays ours while it is still closing.
    g.ms += 16;
    b.Step(g, {}, 1920.0f, 1080.0f);
    CHECK(g.Get<std::uint8_t>(PartObj(15) + T::addr::kLayoutState) == 3);
    CHECK(g.Get<std::uint8_t>(record15 + T::addr::kPartTaken) == 1);
    CHECK_FALSE(b.Settled());   // (the steps keep coming until it is given back)
    // Closed: given back, with the game free to set its own text on it.
    g.Put<std::uint8_t>(PartObj(15) + T::addr::kLayoutState, 0);
    g.ms += 16;
    b.Step(g, {}, 1920.0f, 1080.0f);
    CHECK(g.Get<std::uint8_t>(record15 + T::addr::kPartTaken) == 0);
    // A part that never closes is blanked before it goes back: no name of ours is left for a game balloon to show.
    g.ms += 1000;
    REQUIRE(b.Step(g, one, 1920.0f, 1080.0f));
    REQUIRE(g.Get<std::uint8_t>(record15 + T::addr::kPartTaken) == 1);
    for (std::uint32_t step = 0; step < T::Balloons::kGiveBackWaitSteps + 2; ++step) {
        g.ms += 16;
        b.Step(g, {}, 1920.0f, 1080.0f);
    }
    CHECK(g.Get<std::uint8_t>(record15 + T::addr::kPartTaken) == 0);
    CHECK(g.Str(g.Get<std::uint64_t>(box + T::addr::kTextBoxText)).empty());
    CHECK(b.Settled());
}

TEST_CASE("native tags: row 411, a name slot is written again only kReuseMs after its box left it, however fast the steps") {
    // rc9 (owner: a tag "glitched out into a bunch of random stuff"): a slot was reusable 4 steps after the box left
    // it, while a stalled frame (rc9's log: 150 to 225 ms) could still draw it: the mark coming and going with the
    // voice ("Saria ♪") rewrote it under the picture.
    FakeGame g;
    T::Balloons b;
    SetUp(g);
    std::uint64_t shown = 0;
    std::map<std::uint64_t, std::uint64_t> left_ms;   // slot -> when the box stopped showing it
    int sets = 0;
    for (int step = 0; step < 600; ++step) {
        g.ms = 1000 + static_cast<std::uint64_t>(step) * 2;   // (steps 2 ms apart: frames run while the picture lags)
        g.calls.clear();
        const bool talking = step % 2 == 1;
        REQUIRE(b.Step(g, {{"Saria", 640, 300, 1.0f, 0xFF0000, talking ? " âª" : ""}}, 1280, 720));
        for (const std::uint64_t slot : SetSlots(g)) {
            ++sets;
            CHECK(slot != shown);
            if (const auto it = left_ms.find(slot); it != left_ms.end()) {
                CHECK(g.ms >= it->second + CoopTextSlots::kReuseMs);
            }
            if (shown != 0) left_ms[shown] = g.ms;
            shown = slot;
        }
    }
    CHECK(sets >= 20);   // (the name still follows, at most kReuseMs behind)
}

TEST_CASE("native tags: row 411, the screen found again never has a slot written under its box") {
    // A balloon screen not found for a step (CoopNativeUi::ScreenLive, the UI list read) and found again: before row
    // 411 every slot's age was forgotten and the name written at once into slot 0, which the box had shown a step
    // before (or still showed).
    FakeGame g;
    T::Balloons b;
    SetUp(g);
    g.ms = 1000;
    REQUIRE(b.Step(g, {{"Saria", 640, 300, 1.0f, 0xFF0000, ""}}, 1280, 720));
    const auto first = SetSlots(g);
    REQUIRE(first.size() == 1);
    g.ms += 16, g.calls.clear();
    REQUIRE(b.Step(g, {{"Saria", 640, 300, 1.0f, 0xFF0000, " â¦"}}, 1280, 720));
    const auto second = SetSlots(g);
    REQUIRE(second.size() == 1);
    CHECK(second[0] != first[0]);
    g.ms += 16, g.calls.clear();
    g.Put<std::uint32_t>(kManager + T::addr::kUiCount, 1);   // (the screen not in the list this step)
    b.Step(g, {{"Saria", 640, 300, 1.0f, 0xFF0000, " â¦"}}, 1280, 720);
    CHECK(SetSlots(g).empty());
    g.ms += 16, g.calls.clear();
    g.Put<std::uint32_t>(kManager + T::addr::kUiCount, 2);   // (found again: the same screen, its boxes as they were)
    REQUIRE(b.Step(g, {{"Saria", 640, 300, 1.0f, 0xFF0000, " â¦"}}, 1280, 720));
    const auto again = SetSlots(g);
    REQUIRE(again.size() == 1);
    CHECK(again[0] != first[0]);    // (left 2 steps, 32 ms ago)
    CHECK(again[0] != second[0]);   // (the box still points at it)
    CHECK(g.Str(second[0] + 24) == "Saria â¦");
    CHECK(g.Str(first[0] + 24) == "Saria");
}

TEST_CASE("text slots: row 411, Rotation never hands out the shown slot or one left too recently") {
    CoopTextSlots::Rotation<3> r;
    CHECK(r.shown() == 3);
    REQUIRE(r.Free(1, 100) == std::optional<std::size_t>(0));
    r.Shows(0, 1, 100);
    REQUIRE(r.Free(2, 110) == std::optional<std::size_t>(1));
    r.Shows(1, 2, 110);                       // slot 0 left at step 2, 110 ms
    REQUIRE(r.Free(3, 120) == std::optional<std::size_t>(2));
    r.Shows(2, 3, 120);                       // slot 1 left at step 3, 120 ms
    CHECK_FALSE(r.Free(100, 359).has_value());   // (slot 0: 249 ms; slot 1 too soon; slot 2 shown)
    CHECK(r.Free(5, 360) == std::nullopt);       // (250 ms but only 3 steps)
    CHECK(r.Free(6, 360) == std::optional<std::size_t>(0));
    CHECK(r.Free(6, 0) == std::optional<std::size_t>(0));   // (no clock: the steps alone)
    r.Leave(7, 400);                          // (the box gone: slot 2 waits, none shown)
    CHECK(r.shown() == 3);
    CHECK(r.Free(8, 410) == std::optional<std::size_t>(0));
    CHECK(r.Free(8, 0) == std::optional<std::size_t>(0));
    r.Shows(0, 8, 410);
    CHECK(r.Free(9, 420) == std::optional<std::size_t>(1));   // (slot 1: left at step 3, 120 ms)
    CHECK(r.Free(9, 420) != std::optional<std::size_t>(2));   // (slot 2: left at 400 ms)
}

namespace {

// Row 468: every part its own text pane and text box (as the game's: one T_Text_00 per part).
void OwnBoxes(FakeGame& g) {
    g.own_boxes = true;
    for (std::size_t i = 0; i < T::addr::kParts; ++i) {
        g.Put<std::uint32_t>(PartObj(i) + 0x2000 + T::addr::kPaneFlags, 2u << 22);
        g.Put<std::uint64_t>(PartObj(i) + 0x2000 + 8, PartObj(i) + 0x2100);
        g.Put<std::uint64_t>(PartObj(i) + 0x2100 + 8, PartObj(i) + 0x3000);
    }
}
std::uint64_t Record(std::size_t i) { return kScreen + T::addr::kPartTable + i * T::addr::kPartStride; }
std::size_t Marks(FakeGame& g) {
    std::size_t n = 0;
    for (std::size_t i = 0; i < T::addr::kParts; ++i) n += g.Get<std::uint8_t>(Record(i) + T::addr::kPartTaken) != 0;
    return n;
}
std::vector<std::size_t> OpenParts(FakeGame& g) {
    std::vector<std::size_t> out;
    for (std::size_t i = 0; i < T::addr::kParts; ++i) {
        const auto state = g.Get<std::uint8_t>(PartObj(i) + T::addr::kLayoutState);
        if (state == 1 || state == 2) out.push_back(i);
    }
    return out;
}
std::string BoxName(FakeGame& g, std::size_t i) {
    return g.Str(g.Get<std::uint64_t>(PartObj(i) + 0x3000 + T::addr::kTextBoxText));
}
// A scene load as the game runs it: the balloon screen not handed out while it loads, the play UI up again after
// (a new CoopNativeUi::PlayUiGeneration), the SAME screen object with its records found again.
void Load(FakeGame& g, T::Balloons& b, const std::vector<T::Spot>& during) {
    CoopNativeUi::SetSceneLoading(true);
    for (int frame = 0; frame < 30; ++frame) {   // (a load: half a second of frames at the least)
        g.ms += 16;
        b.Step(g, during, 1920.0f, 1080.0f);
    }
    CoopNativeUi::SetSceneLoading(false);
    CoopNativeUi::SetRunningScreens(std::vector<std::uint64_t>{}, true);
}

}  // namespace

TEST_CASE("native tags: row 468, a scene load with a tag up never leaves a second bubble") {
    // foia (0.13.1): ~14 'Suus' bubbles for one player. Each load forgot the open, marked part; the tag went to the
    // next part down and the old one stayed open with the name, owned by nobody.
    FakeGame g;
    SetUp(g);
    OwnBoxes(g);
    T::Balloons b;
    g.ms = 1000;
    REQUIRE(b.Step(g, {{"Suus", 960.0f, 540.0f, 1.0f, 0x3070FF, ""}}, 1920.0f, 1080.0f));
    REQUIRE(OpenParts(g) == std::vector<std::size_t>{15});
    REQUIRE(Marks(g) == 1);
    for (int round = 0; round < 10; ++round) {
        CAPTURE(round);
        const std::vector<T::Spot> one = {{"Suus", 600.0f + 40.0f * round, 500.0f, 1.0f, 0x3070FF, ""}};
        Load(g, b, one);
        g.ms += 16;
        REQUIRE(b.Step(g, one, 1920.0f, 1080.0f));
        CHECK(b.shown() == 1);
        CHECK(OpenParts(g) == std::vector<std::size_t>{15});
        CHECK(Marks(g) == 1);
        CHECK(g.Get<std::uint8_t>(Record(15) + T::addr::kPartTaken) == 1);
        CHECK(BoxName(g, 15) == "Suus");
        CHECK(b.moved_parts() == 0);
    }
}

TEST_CASE("native tags: row 468, the tag gone after the load: closed, given back, the root we lit hidden") {
    FakeGame g;
    SetUp(g);
    OwnBoxes(g);
    T::Balloons b;
    const std::uint64_t screen_root = kLayout + 0x1000;
    const auto lit = [&](std::uint64_t p) { return (g.Get<std::uint32_t>(p + T::addr::kPaneFlags) & 1u) != 0; };
    g.ms = 1000;
    const std::vector<T::Spot> one = {{"Suus", 960.0f, 540.0f, 1.0f, 0x3070FF, ""}};
    REQUIRE(b.Step(g, one, 1920.0f, 1080.0f));
    REQUIRE(lit(screen_root));   // (hidden by the game: shown by us)
    // A load starts with the tag up; after it nobody is in view.
    Load(g, b, {});
    CHECK_FALSE(b.Settled());   // (our mark waits for its screen: the steps keep coming through the load)
    int steps = 0;
    // (as coop_hookshot.cpp: stepped until nothing of ours is shown and Settled)
    while (!(b.shown() == 0 && b.Settled()) && steps < 300) {
        g.ms += 16;
        b.Step(g, {}, 1920.0f, 1080.0f);
        ++steps;
    }
    CHECK(steps < 300);
    CHECK(OpenParts(g).empty());
    CHECK(Marks(g) == 0);
    CHECK_FALSE(lit(screen_root));   // review-0140-g note 1: the root we lit before the load given back hidden
    CHECK(g.Get<float>(screen_root + T::addr::kPaneOwnAlpha) == 1.0f);
    CHECK(g.hidden_lit == 0);
}

TEST_CASE("native tags: row 468, parts orphaned before are taken back at the next screen find") {
    // A session already hit (0.13.1): parts left open, marked, with our name, that we no longer remember.
    FakeGame g;
    SetUp(g);
    OwnBoxes(g);
    T::Balloons b;
    g.ms = 1000;
    const std::vector<T::Spot> one = {{"Suus", 960.0f, 540.0f, 1.0f, 0x3070FF, ""}};
    REQUIRE(b.Step(g, one, 1920.0f, 1080.0f));
    const std::uint64_t block = g.next_malloc;
    for (std::size_t i : {12u, 13u, 14u}) {
        const std::uint64_t text = block + T::Balloons::NameSlot(i, 0) + 24;
        g.Put<std::uint32_t>(text, 0x73755553);   // "Suus"
        g.Put<std::uint8_t>(text + 4, 0);
        g.Put<std::uint64_t>(PartObj(i) + 0x3000 + T::addr::kTextBoxText, text);
        g.Put<std::uint8_t>(Record(i) + T::addr::kPartTaken, 1);
        g.Put<std::uint8_t>(PartObj(i) + T::addr::kLayoutState, 2);
    }
    // One part of the game's own (marked, its own text, open) is left alone.
    g.Put<std::uint64_t>(PartObj(11) + 0x3000 + T::addr::kTextBoxText, 0x7000000);
    g.Put<std::uint8_t>(Record(11) + T::addr::kPartTaken, 1);
    g.Put<std::uint8_t>(PartObj(11) + T::addr::kLayoutState, 2);
    // The screen not found for a step, then found again.
    g.Put<std::uint32_t>(kManager + T::addr::kUiCount, 0);
    g.ms += 16;
    b.Step(g, one, 1920.0f, 1080.0f);
    g.Put<std::uint32_t>(kManager + T::addr::kUiCount, 2);
    g.ms += 16;
    REQUIRE(b.Step(g, one, 1920.0f, 1080.0f));
    CHECK(OpenParts(g) == std::vector<std::size_t>{11, 15});
    CHECK(Marks(g) == 2);
    CHECK(g.Get<std::uint8_t>(Record(15) + T::addr::kPartTaken) == 1);
    CHECK(g.Get<std::uint8_t>(Record(11) + T::addr::kPartTaken) == 1);
    CHECK(b.moved_parts() == 0);
}

// ---- mod API v5: the code mods' labels share the parts (design-mod-balloon-text-api phase 1) ----

namespace {
std::vector<T::Spot> TwentyTags() {
    std::vector<T::Spot> far_to_near;
    for (int i = 0; i < 20; ++i) far_to_near.push_back({"P" + std::to_string(i), 100.0f + i * 40.0f, 100.0f, 1.0f, 0x112233, ""});
    far_to_near[19].alpha = 0;
    far_to_near[18].name = "\x0E";
    far_to_near[17].x = 5000.0f;
    return far_to_near;
}
}  // namespace

TEST_CASE("mod labels: with no labels PlanParts plans exactly as before (tags alone, HUD boxes or not)") {
    const T::Box hud{-1920.0f, -1920.0f + 500.0f, 1080.0f - 1120.0f, 1080.0f - 830.0f};
    const std::vector<std::vector<T::Spot>> fixtures = {
        TwentyTags(), {{"Mido", 320, 300, 1.0f, 0x00FF00, ""}, {"Saria", 640, 300, 1.0f, 0xFF0000, " …"}}, {}};
    for (const auto& spots : fixtures) {
        for (const auto& keep : {std::vector<T::Box>{}, std::vector<T::Box>{hud}}) {
            const auto before = T::PlanParts(spots, 1280, 720, keep);
            std::vector<T::LabelFate> fates{T::LabelFate::shown};
            const auto now = T::PlanParts(spots, 1280, 720, keep, {}, &fates);
            REQUIRE(now.size() == before.size());
            for (std::size_t i = 0; i < now.size(); ++i) {
                CHECK(now[i].part == before[i].part);
                CHECK(now[i].name == before[i].name);
                CHECK(now[i].at == before[i].at);
                CHECK(now[i].rgb == before[i].rgb);
                CHECK(now[i].label == -1);
            }
            CHECK(fates.empty());
        }
    }
}

TEST_CASE("mod labels: the tags keep parts 15 down in their order, labels follow nearest first, 8 at most") {
    const std::vector<T::Spot> tags = {{"Mido", 320, 300, 1.0f, 0x00FF00, ""}, {"Saria", 640, 300, 1.0f, 0xFF0000, ""}};
    std::vector<T::Spot> labels;
    for (int i = 0; i < 10; ++i) labels.push_back({"L" + std::to_string(i), 100.0f + i * 100.0f, 500.0f, 1.0f, 0xFF40C0FFu, ""});
    std::vector<T::LabelFate> fates;
    const auto plan = T::PlanParts(tags, 1280, 720, {}, labels, &fates);
    REQUIRE(plan.size() == 2 + T::kMaxLabels);
    CHECK(plan[0].name == "Saria");
    CHECK(plan[0].part == 15);
    CHECK(plan[1].name == "Mido");
    CHECK(plan[1].part == 14);
    for (std::size_t i = 0; i < T::kMaxLabels; ++i) {
        CHECK(plan[2 + i].label == static_cast<int>(i));
        CHECK(plan[2 + i].name == "L" + std::to_string(i));
        CHECK(plan[2 + i].part == 13 - i);
        CHECK(plan[2 + i].rgb == 0x40C0FFu);   // (higher bits dropped)
    }
    REQUIRE(fates.size() == 10);
    for (std::size_t i = 0; i < 8; ++i) CHECK(fates[i] == T::LabelFate::shown);
    CHECK(fates[8] == T::LabelFate::over_cap);
    CHECK(fates[9] == T::LabelFate::over_cap);
}

TEST_CASE("mod labels: 15 tags in view leave no part for a label (over the cap), 13 leave two") {
    std::vector<T::Spot> tags;
    for (int i = 0; i < 15; ++i) tags.push_back({"P" + std::to_string(i), 100.0f + i * 50.0f, 300.0f, 1.0f, 0x112233, ""});
    const std::vector<T::Spot> labels = {{"a", 640, 500, 1.0f, 1, ""}, {"b", 700, 500, 1.0f, 1, ""}, {"c", 800, 500, 1.0f, 1, ""}};
    std::vector<T::LabelFate> fates;
    auto plan = T::PlanParts(tags, 1280, 720, {}, labels, &fates);
    CHECK(plan.size() == T::kMaxTags);
    for (const auto& t : plan) CHECK(t.label == -1);
    CHECK(fates == std::vector<T::LabelFate>(3, T::LabelFate::over_cap));
    tags.resize(13);
    plan = T::PlanParts(tags, 1280, 720, {}, labels, &fates);
    REQUIRE(plan.size() == T::kMaxTags);
    CHECK(plan[13].label == 0);
    CHECK(plan[13].part == 2);
    CHECK(plan[14].label == 1);
    CHECK(plan[14].part == 1);   // (part 0 stays the game's)
    CHECK(fates == std::vector<T::LabelFate>{T::LabelFate::shown, T::LabelFate::shown, T::LabelFate::over_cap});
}

TEST_CASE("mod labels: off the picture, not finite or empty after Clean are left out with why, the text is cleaned") {
    const float nan = std::numeric_limits<float>::quiet_NaN();
    const std::vector<T::Spot> labels = {{"a\x0E" "b\x7F", 640, 300, 1.0f, 1, ""},
                                         {"off", 5000, 300, 1.0f, 1, ""},
                                         {"nan", nan, 300, 1.0f, 1, ""},
                                         {"\x0E\x01", 640, 300, 1.0f, 1, ""},
                                         {std::string(60, 'x'), 640, 400, 1.0f, 1, ""}};
    std::vector<T::LabelFate> fates;
    const auto plan = T::PlanParts({}, 1280, 720, {}, labels, &fates);
    REQUIRE(plan.size() == 2);
    CHECK(plan[0].name == "ab");
    CHECK(plan[0].part == 15);
    CHECK(plan[1].name == std::string(T::kNameBytes, 'x'));
    CHECK(plan[1].label == 4);
    CHECK(fates == std::vector<T::LabelFate>{T::LabelFate::shown, T::LabelFate::off_picture, T::LabelFate::bad,
                                             T::LabelFate::bad, T::LabelFate::shown});
}

TEST_CASE("mod labels: a label keeps out of the HUD panels as a tag does, or is left out (in the HUD)") {
    const T::Box hud{-1920.0f, -1920.0f + 500.0f, 1080.0f - 1120.0f, 1080.0f - 830.0f};
    const std::vector<T::Spot> labels = {{"label", 100, 300, 1.0f, 1, ""}};   // (layout -1620, 180: in the HUD box)
    std::vector<T::LabelFate> fates;
    auto plan = T::PlanParts({}, 1280, 720, {hud}, labels, &fates);
    REQUIRE(plan.size() == 1);
    const auto at = T::LayoutPoint(100, 300, 1280, 720);
    CHECK(plan[0].at != at);
    CHECK(plan[0].at == *T::Avoid("label", at, {hud}, T::PictureHalf(1280, 720)));
    CHECK(fates[0] == T::LabelFate::shown);
    const T::Box all{-1920.0f, 1920.0f, -1080.0f, 1080.0f};
    plan = T::PlanParts({}, 1280, 720, {all}, labels, &fates);
    CHECK(plan.empty());
    CHECK(fates[0] == T::LabelFate::in_hud);
}

TEST_CASE("mod labels: a label's part is taken, named and opened after the tags', cleared, it closes and goes back") {
    FakeGame g;
    SetUp(g);
    const std::uint64_t pane = 0xc0000000, inner = 0xc0001000, box = 0xc0002000;
    g.text_pane = pane, g.text_box = box;
    g.Put<std::uint32_t>(pane + T::addr::kPaneFlags, 2u << 22);
    g.Put<std::uint64_t>(pane + 8, inner);
    g.Put<std::uint64_t>(inner + 8, box);
    const std::uint64_t record14 = kScreen + T::addr::kPartTable + 14 * T::addr::kPartStride;
    T::Balloons b;
    const std::vector<T::Spot> tag = {{"Gerudo", 960.0f, 540.0f, 1.0f, 0x3030FF, ""}};
    const std::vector<T::Spot> label = {{"label-mod", 400.0f, 600.0f, 1.0f, 0x40C0FF, ""}};
    g.ms = 1000;
    REQUIRE(b.Step(g, tag, 1920.0f, 1080.0f, {}, label));
    CHECK(b.shown() == 2);
    CHECK(b.label_fates() == std::vector<T::LabelFate>{T::LabelFate::shown});
    CHECK(g.Get<std::uint8_t>(record14 + T::addr::kPartTaken) == 1);
    CHECK(g.Get<std::uint8_t>(PartObj(14) + T::addr::kLayoutState) == 2);
    CHECK(g.Str(g.next_malloc + T::Balloons::NameSlot(14, 0) + 24) == "label-mod");
    // The label cleared (the tag stays): its part closes and is given back to the game.
    g.ms += 16;
    REQUIRE(b.Step(g, tag, 1920.0f, 1080.0f));
    CHECK(b.shown() == 1);
    CHECK(b.label_fates().empty());
    CHECK(g.Get<std::uint8_t>(PartObj(14) + T::addr::kLayoutState) == 0);
    CHECK(g.Get<std::uint8_t>(record14 + T::addr::kPartTaken) == 0);
    // The game holds part 14 (its own balloon): the label takes the last free part instead (row 430's rule).
    g.Put<std::uint8_t>(record14 + T::addr::kPartTaken, 1);
    g.ms += 1000;
    REQUIRE(b.Step(g, tag, 1920.0f, 1080.0f, {}, label));
    CHECK(b.label_fates() == std::vector<T::LabelFate>{T::LabelFate::shown});
    CHECK(g.Get<std::uint8_t>(kScreen + T::addr::kPartTable + 13 * T::addr::kPartStride + T::addr::kPartTaken) == 1);
    // No balloon screen (the title, a load): no fates at all.
    T::Balloons none;
    FakeGame empty;
    CHECK_FALSE(none.Step(empty, {}, 1920.0f, 1080.0f, {}, label));
    CHECK(none.label_fates().empty());
}
