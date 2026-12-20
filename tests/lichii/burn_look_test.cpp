// Tests for the burn look (lichii/hook/coop_burn_look.cpp, design-rogue-stun-burn-0145 B1): the enemy's own
// Chemical_Fire played with the chemistry's own start / stop while the Burning bit is on; B2: the same on the copies
// StatusLooks wears burning. Guest memory is fake pages.
#include <doctest/doctest.h>

#include <array>
#include <cstring>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "coop_burn_look.h"
#include "coop_puppet.h"
#include "coop_puppet_sound.h"

namespace {

using namespace CoopBurnLook;

class FakeGuest : public CoopPuppet::Guest {
public:
    void Map(std::uint64_t address, std::size_t size) {
        for (std::uint64_t p = address & ~0xfffULL; p < address + size; p += 0x1000) pages_[p];
    }
    bool Read(std::uint64_t address, void* out, std::size_t size) override {
        ++reads;
        auto* o = static_cast<std::uint8_t*>(out);
        for (std::size_t i = 0; i < size; ++i) {
            const auto it = pages_.find((address + i) & ~0xfffULL);
            if (it == pages_.end()) return false;
            o[i] = it->second[(address + i) & 0xfff];
        }
        return true;
    }
    bool Write(std::uint64_t address, const void* in, std::size_t size) override {
        const auto* p = static_cast<const std::uint8_t*>(in);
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
    std::string TextAt(std::uint64_t address) {
        std::string out;
        char c = 0;
        while (Read(address + out.size(), &c, 1) && c != '\0') out += c;
        return out;
    }
    std::size_t reads = 0;

private:
    std::map<std::uint64_t, std::array<std::uint8_t, 0x1000>> pages_;
};

namespace sa = CoopPuppetSound::addr;

constexpr std::uint64_t kMain = 0x80020000;
constexpr std::uint64_t kBlock = 0x900000;

// One enemy: actor -> parts -> xlink -> effect user -> resource -> accessor.
struct Enemy {
    std::uint64_t actor, xlink, user, accessor;
};
Enemy MakeEnemy(FakeGuest& g, std::uint64_t at) {
    Enemy e{at, at + 0x20000, at + 0x30000, at + 0x50000};
    const std::uint64_t parts = at + 0x10000, resource = at + 0x40000;
    g.Put(at + sa::kActorParts, parts);
    g.Put(parts + sa::kPartsXLink, e.xlink);
    g.Put(e.xlink + sa::kXLinkEffectUser, e.user);
    g.Put(e.user + sa::kUserResource, resource);
    g.Put(resource + sa::kResourceAccessor, e.accessor);
    return e;
}

struct World {
    FakeGuest g;
    std::set<std::uint64_t> present;
    std::map<std::uint64_t, bool> burning;
    std::vector<std::string> lines;
    std::size_t fact_reads = 0;
    Facts facts() {
        Facts f;
        f.present = [this](std::uint64_t a) { ++fact_reads; return present.contains(a); };
        f.burning = [this](std::uint64_t a) -> std::optional<bool> {
            ++fact_reads;
            const auto it = burning.find(a);
            if (it == burning.end()) return std::nullopt;
            return it->second;
        };
        return f;
    }
    Say say() {
        return [this](const std::string& l) { lines.push_back(l); };
    }
    World() { g.Map(kBlock, Look::kBlockSize); }
    std::optional<CoopPuppet::Call> Frame(Look& l, std::uint64_t now) {
        return l.Next(g, false, 0, now, kMain, facts(), say());
    }
    std::optional<CoopPuppet::Call> After(Look& l, std::uint64_t result, std::uint64_t now) {
        return l.Next(g, true, result, now, kMain, facts(), say());
    }
    bool Has(const std::string& part) const {
        for (const auto& l : lines) if (l.find(part) != std::string::npos) return true;
        return false;
    }
};

// From the first frame to the start call (search found, find not playing): the start call.
CoopPuppet::Call ToStart(World& w, Look& l, const Enemy& e, std::uint64_t now) {
    auto c = w.Frame(l, now);
    REQUIRE(c);
    if (c->function == kMain + CoopPuppet::addr::kMalloc) {
        CHECK(c->x[0] == Look::kBlockSize);
        c = w.After(l, kBlock, now);
        REQUIRE(c);
    }
    CHECK(c->function == kMain + addr::kSearchAsset);
    CHECK(c->x[0] == e.accessor);
    CHECK(c->x[1] == kBlock + Look::kAsset);
    CHECK(c->x[2] == kBlock + Look::kText);
    CHECK(w.g.TextAt(kBlock + Look::kText) == "Chemical_Fire");
    CHECK(w.g.Get<std::uint64_t>(kBlock + Look::kKeyCell) == kBlock + Look::kText);
    w.g.Put<std::uint64_t>(kBlock + Look::kAsset, 0x1234);
    c = w.After(l, 1, now);
    REQUIRE(c);
    CHECK(c->function == kMain + addr::kFindPlaying);
    CHECK(c->x[0] == e.user);
    CHECK(c->x[1] == kBlock + Look::kFind);
    CHECK(c->x[2] == kBlock + Look::kText);
    c = w.After(l, 0, now);
    REQUIRE(c);
    CHECK(c->function == kMain + addr::kStart);
    CHECK(c->x[0] == e.xlink);
    CHECK(c->x[1] == kBlock + Look::kKeyCell);
    CHECK(c->x[3] == 2);
    // fresh handles: 0xff / 0xffff in both halves
    CHECK(w.g.Get<std::uint8_t>(c->x[2]) == 0xff);
    CHECK(w.g.Get<std::int16_t>(c->x[2] + 2) == -1);
    CHECK(w.g.Get<std::int16_t>(c->x[2] + 0xa) == -1);
    return *c;
}

void Started(World& w, const CoopPuppet::Call& start) {
    w.g.Put<std::int16_t>(start.x[2] + 2, 7);   // the game filled the ELink half
    w.g.Put<std::uint32_t>(start.x[2] + 4, 99);
}

}  // namespace

TEST_CASE("burn look: idle makes no calls and no reads") {
    Look l;
    World w;
    for (int i = 0; i < 3; ++i) CHECK(!w.Frame(l, 1000 + i));
    CHECK(w.g.reads == 0);
    CHECK(w.fact_reads == 0);
    CHECK(!l.Busy());
}

TEST_CASE("burn look: started once, on while the bit is on, off when it clears") {
    Look l;
    World w;
    const Enemy e = MakeEnemy(w.g, 0x100000);
    w.present.insert(e.actor);
    REQUIRE(l.List(e.actor, Side::owner, "Enemy_Moblin", 1000) == Look::Listed::ok);
    CHECK(l.List(e.actor, Side::owner, "Enemy_Moblin", 1000) == Look::Listed::again);
    // the bit not on yet: no call (the game takes the request at its next update)
    CHECK(!w.Frame(l, 1000));
    w.burning[e.actor] = true;
    const auto start = ToStart(w, l, e, 1016);
    CHECK(start.x[2] == kBlock + Look::kHandles);
    Started(w, start);
    CHECK(!w.After(l, 0, 1016));
    CHECK(w.Has("burn look: Enemy_Moblin side=owner on (Chemical_Fire)"));
    // on: no more calls while it burns (started once)
    for (int i = 1; i < 30; ++i) CHECK(!w.Frame(l, 1016 + 16 * i));
    w.burning[e.actor] = false;
    const auto stop = w.Frame(l, 2516);
    REQUIRE(stop);
    CHECK(stop->function == kMain + addr::kStop);
    CHECK(stop->x[0] == kBlock + Look::kHandles);
    CHECK(static_cast<std::int32_t>(stop->x[1] & 0xffffffffu) == -1);
    CHECK(!w.After(l, 0, 2516));
    CHECK(w.Has("burn look: Enemy_Moblin side=owner off after 1500 ms why=ended"));
    CHECK(l.Bodies() == 0);
    // idle again: no reads
    const std::size_t reads = w.g.reads;
    CHECK(!w.Frame(l, 2600));
    CHECK(w.g.reads == reads);
}

TEST_CASE("burn look: a real fire already playing is left alone") {
    Look l;
    World w;
    const Enemy e = MakeEnemy(w.g, 0x100000);
    w.present.insert(e.actor);
    w.burning[e.actor] = true;
    l.List(e.actor, Side::owner, "Enemy_Wolfos", 0);
    auto c = w.Frame(l, 10);
    c = w.After(l, kBlock, 10);   // malloc -> search
    REQUIRE(c);
    w.g.Put<std::uint64_t>(kBlock + Look::kAsset, 0x1234);
    c = w.After(l, 1, 10);        // search found -> find
    REQUIRE(c);
    CHECK(c->function == kMain + addr::kFindPlaying);
    CHECK(!w.After(l, 1, 10));    // already playing: no start
    CHECK(w.Has("already plays (a real fire): left alone"));
    CHECK(l.Bodies() == 0);
}

TEST_CASE("burn look: it catches fire for real while ours plays: ours stops, only the game's flame stays") {
    Look l;
    World w;
    const Enemy e = MakeEnemy(w.g, 0x100000);
    w.present.insert(e.actor);
    w.burning[e.actor] = true;
    // its chemistry component, its flame handle empty; the event pools (pool 1, 0x100 bytes an event)
    const std::uint64_t chem = 0x180000, bases = 0x190000, strides = 0x191000, events = 0x192000;
    w.g.Put(w.g.Get<std::uint64_t>(e.actor + sa::kActorParts) + addr::kPartsChemistry, chem);
    w.g.Put(chem + addr::kChemActor, e.actor);
    w.g.Put<std::int8_t>(chem + addr::kChemHandle, -1);
    w.g.Put<std::int16_t>(chem + addr::kChemHandle + 2, -1);
    w.g.Put<std::uint32_t>(chem + addr::kChemHandle + 4, 0);
    w.g.Put(kMain + addr::kPoolBases, bases);
    w.g.Put(kMain + addr::kPoolStrides, strides);
    w.g.Put(bases + 8, events);
    w.g.Put<std::uint64_t>(strides + 8, 0x100);
    w.g.Put<std::uint32_t>(events + 3 * 0x100 + addr::kEventSerial, 42);
    auto facts = w.facts();
    facts.real_fire = [&](std::uint64_t a) { return RealFire(w.g, a, kMain); };
    l.List(e.actor, Side::owner, "Enemy_Moblin", 0);
    Started(w, ToStart(w, l, e, 0));
    CHECK(!w.After(l, 0, 0));
    CHECK(!l.Next(w.g, false, 0, 16, kMain, facts, w.say()));   // not alight: ours stays
    w.g.Put<std::int8_t>(chem + addr::kChemHandle, 1);
    w.g.Put<std::int16_t>(chem + addr::kChemHandle + 2, 3);
    w.g.Put<std::uint32_t>(chem + addr::kChemHandle + 4, 41);
    CHECK(!l.Next(w.g, false, 0, 32, kMain, facts, w.say()));   // a stale handle: no flame of the game's
    w.g.Put<std::uint32_t>(chem + addr::kChemHandle + 4, 42);
    const auto stop = l.Next(w.g, false, 0, 48, kMain, facts, w.say());
    REQUIRE(stop);
    CHECK(stop->function == kMain + addr::kStop);
    CHECK(stop->x[0] == kBlock + Look::kHandles);   // our handles, never the chemistry's
    CHECK(!w.After(l, 0, 48));
    CHECK(w.Has("off after 48 ms why=real"));
    CHECK(l.Bodies() == 0);
}

TEST_CASE("burn look: no Chemical_Fire key: burn refused for the kind") {
    Look l;
    World w;
    const Enemy e = MakeEnemy(w.g, 0x100000);
    w.present.insert(e.actor);
    w.burning[e.actor] = true;
    l.List(e.actor, Side::owner, "Enemy_Tektite_Red", 0);
    w.Frame(l, 10);
    REQUIRE(w.After(l, kBlock, 10));   // the search
    CHECK(!w.After(l, 0, 10));         // not found
    CHECK(w.Has("burn look: Enemy_Tektite_Red side=owner has no Chemical_Fire: burn refused"));
    CHECK(l.List(0x200000, Side::owner, "Enemy_Tektite_Red", 20) == Look::Listed::refused);
}

TEST_CASE("burn look: the actor dies or leaves while it burns: stopped, why=gone") {
    Look l;
    World w;
    const Enemy e = MakeEnemy(w.g, 0x100000);
    w.present.insert(e.actor);
    w.burning[e.actor] = true;
    l.List(e.actor, Side::owner, "Enemy_Stalfos", 0);
    Started(w, ToStart(w, l, e, 100));
    w.After(l, 0, 100);
    w.present.erase(e.actor);
    const auto stop = w.Frame(l, 500);
    REQUIRE(stop);
    CHECK(stop->function == kMain + addr::kStop);
    w.After(l, 0, 500);
    CHECK(w.Has("off after 400 ms why=gone"));
}

TEST_CASE("burn look: an empty handle after the start = no flame, said once, not asked again") {
    Look l;
    World w;
    const Enemy e = MakeEnemy(w.g, 0x100000);
    w.present.insert(e.actor);
    w.burning[e.actor] = true;
    l.List(e.actor, Side::owner, "Enemy_Dodongo", 0);
    ToStart(w, l, e, 0);
    CHECK(!w.After(l, 0, 0));   // handles unchanged
    CHECK(w.Has("the start gave no effect handle: no flame"));
    CHECK(l.Bodies() == 0);
    CHECK(l.List(e.actor, Side::owner, "Enemy_Dodongo", 10) == Look::Listed::refused);
}

TEST_CASE("burn look: the 9th body is refused") {
    Look l;
    for (std::uint64_t i = 0; i < Look::kMaxBodies; ++i) {
        CHECK(l.List(0x100000 + i * 0x100000, Side::owner, "Enemy_Moblin", 0) == Look::Listed::ok);
    }
    CHECK(l.List(0x9000000, Side::owner, "Enemy_Moblin", 0) == Look::Listed::full);
    CHECK(l.Bodies() == Look::kMaxBodies);
}

TEST_CASE("burn look: two bodies get their own handles, EndAll stops every flame of its side") {
    Look l;
    World w;
    const Enemy a = MakeEnemy(w.g, 0x100000);
    const Enemy b = MakeEnemy(w.g, 0x200000);
    for (const Enemy* e : {&a, &b}) {
        w.present.insert(e->actor);
        w.burning[e->actor] = true;
    }
    l.List(a.actor, Side::owner, "Enemy_Moblin", 0);
    const auto sa_ = ToStart(w, l, a, 0);
    Started(w, sa_);
    CHECK(!w.After(l, 0, 0));
    l.List(b.actor, Side::owner, "Enemy_Wolfos", 16);
    const auto sb_ = ToStart(w, l, b, 16);
    CHECK(sb_.x[2] == sa_.x[2] + Look::kHandleSize);
    Started(w, sb_);
    CHECK(!w.After(l, 0, 16));
    l.EndAll(Side::owner);
    auto c = w.Frame(l, 100);
    REQUIRE(c);
    CHECK(c->function == kMain + addr::kStop);
    c = w.After(l, 0, 100);
    REQUIRE(c);
    CHECK(c->function == kMain + addr::kStop);
    CHECK(!w.After(l, 0, 100));
    CHECK(w.Has("why=all"));
    CHECK(l.Bodies() == 0);
}

TEST_CASE("burn look: a body whose Burning never comes on is dropped without a call") {
    Look l;
    World w;
    const Enemy e = MakeEnemy(w.g, 0x100000);
    w.present.insert(e.actor);
    l.List(e.actor, Side::owner, "Enemy_Moblin", 0);
    for (std::uint64_t t = 0; t <= Look::kWaitMs + 16; t += 16) CHECK(!w.Frame(l, t));
    CHECK(w.Has("never came on"));
    CHECK(l.Bodies() == 0);
    CHECK(l.Block() == 0);   // no memory asked either
}

TEST_CASE("burn look B2: a copy StatusLooks wears burning gets the flame, off with the owner's end") {
    Look l;
    World w;
    const Enemy e = MakeEnemy(w.g, 0x100000);
    w.present.insert(e.actor);
    // StatusLooks started Burning on the copy (its Worn() has it) and the game took it: the bit is on
    w.burning[e.actor] = true;
    CHECK(l.Copies({{e.actor, "Enemy_Moblin"}}, 0) == 0);
    Started(w, ToStart(w, l, e, 0));
    CHECK(!w.After(l, 0, 0));
    CHECK(w.Has("burn look: Enemy_Moblin side=copy on (Chemical_Fire)"));
    // still worn next frames: listed once, no second start
    for (int i = 1; i < 10; ++i) {
        CHECK(l.Copies({{e.actor, "Enemy_Moblin"}}, 16 * i) == 0);
        CHECK(!w.Frame(l, 16 * i));
    }
    CHECK(l.Bodies() == 1);
    // the owner's end: StatusLooks' heal request clears the bit (it leaves the worn set too)
    w.burning[e.actor] = false;
    l.Copies({}, 1500);
    const auto stop = w.Frame(l, 1500);
    REQUIRE(stop);
    CHECK(stop->function == kMain + addr::kStop);
    CHECK(!w.After(l, 0, 1500));
    CHECK(w.Has("burn look: Enemy_Moblin side=copy off after 1500 ms why=ended"));
}

TEST_CASE("burn look B2: the owner lost, the guard's end clears the bit: the flame stops by the same rule") {
    Look l;
    World w;
    const Enemy e = MakeEnemy(w.g, 0x100000);
    w.present.insert(e.actor);
    w.burning[e.actor] = true;
    l.Copies({{e.actor, "Enemy_Wolfos"}}, 0);
    Started(w, ToStart(w, l, e, 0));
    w.After(l, 0, 0);
    // stale owner: still worn while the guard waits, the flame stays
    for (int i = 1; i < 5; ++i) {
        l.Copies({{e.actor, "Enemy_Wolfos"}}, 400 * i);
        CHECK(!w.Frame(l, 400 * i));
    }
    // the guard ends it (heal request): bit off
    w.burning[e.actor] = false;
    l.Copies({}, 2500);
    REQUIRE(w.Frame(l, 2500));
    w.After(l, 0, 2500);
    CHECK(w.Has("side=copy off after 2500 ms why=ended"));
}

TEST_CASE("burn look B2: sharing stops: the copies' flames stop, the owner's stay") {
    Look l;
    World w;
    const Enemy mine = MakeEnemy(w.g, 0x100000);
    const Enemy copy = MakeEnemy(w.g, 0x200000);
    for (const Enemy* e : {&mine, &copy}) {
        w.present.insert(e->actor);
        w.burning[e->actor] = true;
    }
    l.List(mine.actor, Side::owner, "Enemy_Moblin", 0);
    Started(w, ToStart(w, l, mine, 0));
    w.After(l, 0, 0);
    l.Copies({{copy.actor, "Enemy_Stalfos"}}, 16);
    Started(w, ToStart(w, l, copy, 16));
    w.After(l, 0, 16);
    l.EndAll(Side::copy);
    const auto stop = w.Frame(l, 100);
    REQUIRE(stop);
    CHECK(stop->x[0] == kBlock + Look::kHandles + Look::kHandleSize);   // the copy's slot
    CHECK(!w.After(l, 0, 100));
    CHECK(w.Has("Enemy_Stalfos side=copy off after 84 ms why=all"));
    CHECK(l.Bodies() == 1);
    // the next share lists the copy again
    CHECK(l.Copies({{copy.actor, "Enemy_Stalfos"}}, 200) == 0);
    CHECK(l.Bodies() == 2);
}

TEST_CASE("burn look B2: a copy over the room is counted, not listed") {
    Look l;
    for (std::uint64_t i = 0; i < Look::kMaxBodies; ++i) l.List(0x100000 + i * 0x100000, Side::owner, "Enemy_Moblin", 0);
    CHECK(l.Copies({{0x9000000, "Enemy_Wolfos"}}, 0) == 1);
    CHECK(l.Copies({{0x9000000, "Enemy_Wolfos"}}, 16) == 0);   // (seen: not asked again while worn)
}
