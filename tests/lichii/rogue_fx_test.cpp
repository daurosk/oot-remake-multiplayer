// Tests for the element band (lichii/hook/coop_rogue_fx.cpp, design-element-fx-0152 phases 2 and 3): its maths, and the calls it
// asks a fake game for. Guest memory is fake pages; the fake answers a call as the game's function does.
#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <limits>
#include <map>
#include <string>
#include <vector>

#include "coop_puppet.h"
#include "coop_rogue_fx.h"

namespace {

using namespace CoopRogueFx;

constexpr std::uint64_t kMain = 0x80020000, kSystem = 0x10000000, kManager = 0x20000000, kSets = 0x30000000,
                        kBlock = 0x40000000, kResult = 0x50000000, kLink = 0x60000000;

class FakeGame : public CoopPuppet::Guest {
public:
    FakeGame() {
        Put<std::uint64_t>(kMain + addr::kFxSystem, kSystem);
        Put<std::uint64_t>(kSystem + addr::kFxManager, kManager);
        Put<std::uint8_t>(kManager + addr::kNoMake, 0);
        Map(kBlock, kBlockSize);
        Map(kResult, 128);
        in.main = kMain;
        in.link = kLink;
        in.result = kResult;
        in.now_ms = 1000;
        in.blade = Blade{{0.0f, 1.0f, 0.0f}, {0.0f, 0.0f, 1.0f}, 1.0f};
        in.foe = Vec3{0.0f, 1.0f, 6.5f};  // 6 m from the blade's middle
    }
    void Map(std::uint64_t address, std::size_t size) {
        for (std::uint64_t p = address & ~0xfffULL; p < address + size; p += 0x1000) pages_[p];
    }
    bool Read(std::uint64_t address, void* out, std::size_t size) override {
        auto* o = static_cast<std::uint8_t*>(out);
        for (std::size_t i = 0; i < size; ++i) {
            const auto it = pages_.find((address + i) & ~0xfffULL);
            if (it == pages_.end()) return false;
            o[i] = it->second[(address + i) & 0xfff];
        }
        return true;
    }
    bool Write(std::uint64_t address, const void* in_, std::size_t size) override {
        const auto* p = static_cast<const std::uint8_t*>(in_);
        for (std::size_t i = 0; i < size; ++i) {
            const auto it = pages_.find((address + i) & ~0xfffULL);
            if (it == pages_.end()) return false;
            it->second[(address + i) & 0xfff] = p[i];
        }
        return true;
    }
    template <typename T>
    void Put(std::uint64_t address, T value) {
        Map(address, sizeof(T));
        Write(address, &value, sizeof(T));
    }
    template <typename T>
    T Get(std::uint64_t address) {
        T v{};
        Read(address, &v, sizeof v);
        return v;
    }

    // A frame: every call the bands ask for is answered. `fail`: a function the runtime does not have (the frame ends).
    std::string Frame(Bands& bands, std::uint64_t ms = 0, std::uint64_t fail = 0) {
        in.now_ms += ms;
        std::string made;
        auto call = bands.Next(*this, false, 0, in, say);
        while (call) {
            const std::uint64_t f = call->function - kMain;
            if (fail != 0 && f == fail) return made + "!";
            made += Letter(f);
            call = bands.Next(*this, true, Answer(f, *call), in, say);
        }
        return made;
    }
    std::uint64_t Set(int i) const { return kSets + 0x1000ULL * static_cast<std::uint64_t>(i); }

    In in;
    bool have_set = true, full = false;
    bool have_files = true;  // false: the ice look's own set is in no loaded file
    int sets = 0;
    std::string searched;
    std::vector<std::string> lines;
    std::map<std::uint64_t, Matrix> placed;
    Bands::Say say = [this](const std::string& l) { lines.push_back(l); };

private:
    static char Letter(std::uint64_t f) {
        return f == CoopPuppet::addr::kMalloc ? 'm'
               : f == addr::kFindSet          ? 's'
               : f == addr::kLockMutex        ? 'L'
               : f == addr::kMake             ? 'c'
               : f == addr::kPlace            ? 'p'
               : f == addr::kUnlockMutex      ? 'U'
               : f == addr::kFade             ? 'f'
                                              : '?';
    }
    std::uint64_t Answer(std::uint64_t f, const CoopPuppet::Call& c) {
        if (f == CoopPuppet::addr::kMalloc) return kBlock;
        if (f == addr::kFindSet) {
            CHECK(c.x[1] == kManager);
            std::array<char, kNameMax> t{};
            Read(c.x[2], t.data(), t.size());
            searched = t.data();
            const bool found = have_set && (have_files || searched.find("_Arrow") == std::string::npos ||
                                            searched.starts_with("Wpn_"));
            if (found) Put<std::int32_t>(c.x[3], 2), Put<std::int32_t>(c.x[4], 41);
            return found ? 1 : 0;
        }
        if (f == addr::kLockMutex || f == addr::kUnlockMutex) CHECK(c.x[0] == kManager + addr::kMakeMutex);
        if (f == addr::kMake) {
            CHECK(c.x[0] == kManager);
            CHECK(c.x[1] == 2);
            CHECK(c.x[2] == 41);
            CHECK(c.x[3] == kGroup);
            const std::uint64_t set = full ? 0 : Set(sets++);
            Put<std::uint64_t>(kResult, set);
            Put<std::uint32_t>(kResult + 8, full ? 0xffffffffu : static_cast<std::uint32_t>(100 + sets));
            if (!full) {
                Put<std::uint8_t>(set + addr::kSetOn, 1);
                Put<std::uint8_t>(set + addr::kSetKilled, 0);
                Put<std::uint32_t>(set + addr::kSetSerial, static_cast<std::uint32_t>(100 + sets));
            }
        }
        if (f == addr::kPlace) placed[c.x[0]] = Get<Matrix>(c.x[1]);
        if (f == addr::kFade) CHECK(c.x[1] == 0);
        return 0;
    }
    std::map<std::uint64_t, std::array<std::uint8_t, 0x1000>> pages_;
};

}  // namespace

TEST_CASE("element band: the command") {
    CHECK_FALSE(ParseCommand("/rogue effect bomb_bloom"));
    CHECK_FALSE(ParseCommand("/rogue"));
    CHECK(ParseCommand("/rogue fx storm")->element == Element::storm);
    CHECK(ParseCommand(" /rogue  fx flame ")->element == Element::flame);
    CHECK(ParseCommand("/rogue fx")->bad);
    CHECK(ParseCommand("/rogue fx water")->bad);
    CHECK(ParseCommand("/rogue fx storm now")->bad);
}

TEST_CASE("element band: range, time and the five places") {
    CHECK_FALSE(InRange(2.3f));
    CHECK(InRange(2.4f));
    CHECK(InRange(14.0f));
    CHECK_FALSE(InRange(14.1f));
    CHECK_FALSE(InRange(std::numeric_limits<float>::quiet_NaN()));
    CHECK(FlightSeconds(6.0f, 30.0f) == doctest::Approx(0.2f));
    CHECK(FlightSeconds(3.0f, 30.0f) == doctest::Approx(kMinSeconds));
    CHECK(FlightSeconds(14.0f, 2.0f) == doctest::Approx(kMaxSeconds));
    const auto f = Plan({{0.0f, 1.0f, 0.0f}, {0.0f, 0.0f, 2.0f}, 1.0f}, {0.0f, 1.0f, 6.5f}, 20.0f);
    REQUIRE(f);
    CHECK(f->from == Vec3{0.0f, 1.0f, 0.5f});
    CHECK(f->seconds == doctest::Approx(0.3f));
    // The middle one goes straight, over a low arc.
    CHECK(AnchorAt(*f, 2, 0.0f)[2] == doctest::Approx(0.5f));
    CHECK(AnchorAt(*f, 2, 0.15f)[2] == doctest::Approx(3.5f));
    CHECK(AnchorAt(*f, 2, 0.15f)[1] == doctest::Approx(1.12f));
    CHECK(AnchorAt(*f, 2, 9.0f)[2] == doctest::Approx(6.5f));
    // The ends stand across the way, trail and are tilted; narrower at the start.
    CHECK(AnchorAt(*f, 0, 9.0f)[0] == doctest::Approx(-0.81f));
    CHECK(AnchorAt(*f, 4, 9.0f)[0] == doctest::Approx(0.81f));
    CHECK(AnchorAt(*f, 4, 9.0f)[2] == doctest::Approx(6.5f - 0.43f));
    CHECK(AnchorAt(*f, 4, 9.0f)[1] == doctest::Approx(1.32f).epsilon(0.001));
    CHECK(AnchorAt(*f, 4, 0.0f)[0] == doctest::Approx(0.81f * 0.46f));
    CHECK_FALSE(Plan({{0.0f, 1.0f, 0.0f}, {0.0f, 0.0f, 1.0f}, 1.0f}, {0.0f, 1.0f, 2.0f}, 20.0f));
    CHECK_FALSE(Between({0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 90.0f}, 20.0f));  // (another game's wave is judged the same)
}

TEST_CASE("element band: it leans as the blade lay across the flight") {
    auto f = *Between({0.0f, 1.0f, 0.0f}, {0.0f, 1.0f, 6.0f}, 20.0f);
    const auto lean = [&](Vec3 along) { return LeanOf({{}, along, 1.0f}, f); };
    CHECK(lean({1.0f, 0.0f, 0.0f}) == 128);  // level
    CHECK(lean({-1.0f, 0.0f, 0.0f}) == 128);  // (a line: either end)
    CHECK(lean({0.0f, 1.0f, 0.0f}) == 255);
    CHECK(lean({1.0f, 1.0f, 0.0f}) == lean({-1.0f, -1.0f, 0.0f}));
    CHECK(std::abs(lean({1.0f, -1.0f, 0.0f}) - 64) <= 1);  // (45 degrees down: between two steps)
    CHECK(lean({0.1f, 0.1f, 1.0f}) == 0);  // along the flight: not known
    CHECK(lean({}) == 0);
    CHECK(lean({std::numeric_limits<float>::quiet_NaN(), 0.0f, 0.0f}) == 0);
    // The band's end follows it, as long as before; 0 keeps the usual tilt.
    const float half = std::hypot(0.81f, 0.32f);
    CHECK(AnchorAt(f, 4, 9.0f)[1] == doctest::Approx(1.32f).epsilon(0.001));
    f.lean = 128;
    CHECK(AnchorAt(f, 4, 9.0f)[0] == doctest::Approx(half));
    CHECK(AnchorAt(f, 4, 9.0f)[1] == doctest::Approx(1.0f).epsilon(0.001));
    f.lean = 255;
    CHECK(AnchorAt(f, 4, 9.0f)[0] == doctest::Approx(0.0f));
    CHECK(AnchorAt(f, 4, 9.0f)[1] == doctest::Approx(1.0f + half).epsilon(0.001));
    // The blade's own line, on every heading: the ends lie along it.
    const auto g0 = Between({2.0f, 1.0f, 3.0f}, {-4.0f, 1.0f, 1.0f}, 20.0f);
    REQUIRE(g0);
    Flight g = *g0;
    const float n = std::hypot(-6.0f, -2.0f), c = std::cos(0.6f), s = std::sin(0.6f);
    const Vec3 blade{c * -2.0f / n, s, c * 6.0f / n};
    g.lean = LeanOf({{}, blade, 1.0f}, g);
    const Vec3 a = AnchorAt(g, 0, 9.0f), b = AnchorAt(g, 4, 9.0f);
    for (std::size_t k = 0; k < 3; ++k) CHECK((b[k] - a[k]) / Distance(a, b) == doctest::Approx(blade[k]).epsilon(0.02));
}

TEST_CASE("element band: sizes") {
    for (int i = 0; i < 200; ++i) {
        const float t = static_cast<float>(i) * 0.01f;
        CHECK(SizeAt(Element::frost, t) == doctest::Approx(0.48f).epsilon(0.02));
        CHECK(SizeAt(Element::flame, t) == doctest::Approx(0.48f).epsilon(0.025));
        const float storm = SizeAt(Element::storm, t);
        CHECK((storm == doctest::Approx(0.32f * 0.955f) || storm == doctest::Approx(0.32f * 1.06f)));
    }
    const Matrix m = UprightMatrix({7.0f, 8.0f, 9.0f}, 0.5f, 2.0f);
    CHECK(m == Matrix{0.5f, 0, 0, 0, 0, 1.0f, 0, 0, 0, 0, 0.5f, 0, 7.0f, 8.0f, 9.0f, 1.0f});
}

TEST_CASE("sword wave: a new swing, and the gap") {
    Caster c;
    CHECK_FALSE(c.NewSwing(5));  // (learned)
    CHECK_FALSE(c.NewSwing(5));
    CHECK(c.NewSwing(6));
    CHECK_FALSE(c.NewSwing(6));
    CHECK(c.Cast(1000) == std::uint8_t{1});
    CHECK_FALSE(c.Cast(1000 + kGapMs - 1));
    CHECK(c.Cast(1000 + kGapMs) == std::uint8_t{2});
}

TEST_CASE("element band: the matrix is three unit axes with +Z along the way, then the place") {
    for (const Vec3 way : {Vec3{3.0f, 0.0f, 4.0f}, Vec3{0.0f, 5.0f, 0.0f}, Vec3{-1.0f, 2.0f, -2.0f}}) {
        const Matrix m = PlaceMatrix({7.0f, 8.0f, 9.0f}, way);
        const float n = Distance(way, {});
        for (int i = 0; i < 3; ++i) CHECK(m[8 + i] == doctest::Approx(way[i] / n));
        for (int a = 0; a < 3; ++a) {
            for (int b = 0; b < 3; ++b) {
                const float dot = m[a * 4] * m[b * 4] + m[a * 4 + 1] * m[b * 4 + 1] + m[a * 4 + 2] * m[b * 4 + 2];
                CHECK(dot == doctest::Approx(a == b ? 1.0f : 0.0f));
            }
        }
        CHECK(m[12] == 7.0f);
        CHECK(m[14] == 9.0f);
        CHECK(m[15] == 1.0f);
    }
}

namespace {
const std::string kMade = "LcpcpcpcpcpU";  // the lock, five sets made and placed, the unlock
Flight Way(float speed = 20.0f) { return *Between({0.0f, 1.0f, 0.5f}, {0.0f, 1.0f, 6.5f}, speed); }
}  // namespace

TEST_CASE("element band: search, make under the manager's mutex, fly, hold, fade") {
    FakeGame game;
    Bands bands;
    CHECK(game.Frame(bands) == "");
    CHECK_FALSE(bands.Busy());
    bands.Ask(Element::storm, game.in.now_ms);
    CHECK(game.Frame(bands, 16) == "ms" + kMade + "ppppp");
    CHECK(game.searched == "Enm_Bari_Electric_Wear_01");
    CHECK(bands.Count() == 1);
    CHECK(game.placed[game.Set(2)][14] == doctest::Approx(0.5f));
    CHECK(game.Frame(bands, 100) == "ppppp");  // 6 m at 30 m/s, 0.1 s on: half way
    CHECK(game.placed[game.Set(2)][14] == doctest::Approx(3.5f));
    CHECK(game.Frame(bands, 100) == "ppppp");  // there
    CHECK(game.Frame(bands, 60) == "ppppp");   // stands
    CHECK(game.Frame(bands, 60) == "fffff");
    CHECK_FALSE(bands.Busy());
    CHECK(game.Frame(bands, 100) == "");
    bands.Throw(0, Element::frost, Way());
    CHECK(game.Frame(bands, 16) == "s" + kMade + "ppppp");  // (our memory is kept)
    CHECK(game.searched == "Obj_Magic_Item_Arrow_Ice_Core_00");
}

TEST_CASE("element band: a pack without the element files shows the spare set") {
    FakeGame game;
    game.have_files = false;
    Bands bands;
    bands.Throw(1, Element::frost, Way());
    CHECK(game.Frame(bands, 16) == "mss" + kMade + "ppppp");
    CHECK(game.searched == "Wpn_Item_Arrow_Ice_Shoot_01");
    CHECK(game.placed[game.Set(2)][0] == doctest::Approx(1.0f));  // (its own size)
}

TEST_CASE("element band: a set that ended, or is another's now, gets no call") {
    FakeGame game;
    Bands bands;
    bands.Throw(0, Element::flame, Way());
    game.Frame(bands, 16);
    game.Put<std::uint8_t>(game.Set(0) + addr::kSetOn, 0);
    game.Put<std::uint32_t>(game.Set(1) + addr::kSetSerial, 999);
    CHECK(game.Frame(bands, 50) == "ppp");
    for (int i = 2; i < 5; ++i) game.Put<std::uint8_t>(game.Set(i) + addr::kSetKilled, 1);
    CHECK(game.Frame(bands, 50) == "");
    for (int i = 0; i < 5; ++i) CHECK(game.Frame(bands, 100) == "");
    CHECK_FALSE(bands.Busy());
    CHECK(game.lines.back().find("5 ended by themselves in flight, 0 faded") != std::string::npos);
}

TEST_CASE("element band: a scene change, a load, another Link, a menu or an event fades every set at once") {
    for (int edge = 0; edge < 4; ++edge) {
        FakeGame game;
        Bands bands;
        bands.Throw(0, Element::storm, Way());
        game.Frame(bands, 16);
        REQUIRE(bands.Count() == 1);
        game.Put<std::uint8_t>(game.Set(4) + addr::kSetOn, 0);  // (one the game ended with its scene)
        if (edge == 0) bands.Forget();
        if (edge == 1) game.in.link = 0;
        if (edge == 2) game.in.link = kLink + 0x1000;
        if (edge == 3) game.in.held = true;
        CHECK(game.Frame(bands, 16) == "ffff");
        CHECK(bands.Count() == 0);
        game.in.link = kLink;
        game.in.held = false;
        bands.Throw(0, Element::storm, Way());
        CHECK(game.Frame(bands, 16) == "s" + kMade + "ppppp");  // and the next one still works
    }
}

TEST_CASE("element band: no game waits for it, another effect manager forgets with no call") {
    FakeGame game;
    Bands bands;
    bands.Throw(0, Element::storm, Way());
    game.Frame(bands, 16);
    game.in.main = 0;
    CHECK(game.Frame(bands, 16) == "");
    CHECK(bands.Busy());
    game.in.main = kMain;
    CHECK(game.Frame(bands, 16) == "fffff");
    bands.Throw(0, Element::storm, Way());
    game.Frame(bands, 16);
    REQUIRE(bands.Count() == 1);
    game.Put<std::uint64_t>(kSystem + addr::kFxManager, kManager + 0x10000);
    CHECK(game.Frame(bands, 16) == "");
    CHECK(bands.Count() == 0);
}

TEST_CASE("element band: the caps, and nothing is thrown in a menu") {
    FakeGame game;
    Bands bands;
    for (std::size_t i = 0; i < kBandsEach + 1; ++i) bands.Throw(0, Element::flame, Way(5.0f));
    for (int i = 0; i < 4; ++i) game.Frame(bands);
    CHECK(bands.Count() == kBandsEach);
    CHECK_FALSE(bands.Room(0));
    CHECK(bands.Room(1));
    for (std::uint8_t who = 1; who < 6; ++who) {
        for (std::size_t i = 0; i < kBandsEach; ++i) bands.Throw(who, Element::frost, Way(5.0f));
        for (std::size_t i = 0; i < kBandsEach; ++i) game.Frame(bands);
    }
    CHECK(bands.Count() == kBandsAll);
    game.in.held = true;
    bands.Throw(0, Element::flame, Way());
    game.Frame(bands, 100);
    game.in.held = false;
    CHECK(game.Frame(bands, 100) == "");
    CHECK_FALSE(bands.Busy());
}

TEST_CASE("element band: an ask waits for a sword and a foe, then says why nothing came") {
    FakeGame game;
    Bands bands;
    const Vec3 foe = *game.in.foe;
    game.in.foe.reset();
    bands.Ask(Element::storm, game.in.now_ms);
    CHECK(game.Frame(bands, 5000) == "");
    CHECK(bands.Asked());
    game.in.foe = foe;
    CHECK(game.Frame(bands, 100) == "ms" + kMade + "ppppp");
    game.in.blade.reset();
    bands.Ask(Element::storm, game.in.now_ms);
    game.Frame(bands, kAskMs);
    CHECK_FALSE(bands.Asked());
    CHECK(std::any_of(game.lines.begin(), game.lines.end(),
                      [](const std::string& l) { return l.find("no drawn sword") != std::string::npos; }));
}

TEST_CASE("element band: not made, and why: three in a row end the waves until the next scene") {
    FakeGame game;
    Bands bands;
    const auto why = [&](const char* text) {
        game.lines.clear();
        bands.Throw(0, Element::storm, Way());
        const std::string calls = game.Frame(bands, 16);
        CHECK(std::any_of(game.lines.begin(), game.lines.end(),
                          [&](const std::string& l) { return l.find(text) != std::string::npos; }));
        CHECK_FALSE(bands.Busy());
        return calls;
    };
    game.in.result = 0;
    CHECK(why("no place for the make's result") == "");
    game.in.result = kResult;
    game.Put<std::uint8_t>(kManager + addr::kNoMake, 1);
    CHECK(why("makes nothing now") == "");
    game.Put<std::uint8_t>(kManager + addr::kNoMake, 0);
    CHECK_FALSE(bands.Bad());
    game.have_set = false;
    CHECK(why("no loaded effect file has") == "mss");
    CHECK(bands.Bad());
    game.have_set = true;
    bands.Throw(0, Element::storm, Way());
    CHECK(game.Frame(bands, 16) == "");
    bands.Forget();
    CHECK_FALSE(bands.Bad());
    game.Frame(bands, 16);
    game.full = true;
    CHECK(why("0 of 5 made") == "sLcccccU");  // (the mutex is given back)
}

TEST_CASE("element band: a call that cannot be made never keeps the mutex") {
    FakeGame game;
    Bands bands;
    bands.Throw(0, Element::storm, Way());
    CHECK(game.Frame(bands, 16, addr::kMake) == "msL!");
    CHECK(bands.Busy());
    CHECK(game.Frame(bands, 16) == "U");
    CHECK_FALSE(bands.Busy());
}
