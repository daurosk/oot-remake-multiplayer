// Row 294 family (B #212): Epona registered by co-op in the middle of an area is asked of the game's horse manager as
// the area load asks (lichii/hook/coop_horse_call.h), so Epona's Song finds her there. Before this, the registration
// only wrote the save's OwnedHorseList: nothing asked the manager, and the song found no horse until the next area
// load (the first case below asks for that call).
#include <doctest/doctest.h>
#include "coop_test_paths.hpp"

#include <cmath>
#include <cstdio>
#include <cstring>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include "coop_horse_call.h"

using namespace CoopHorseCall;

namespace {

constexpr std::uint64_t kMain = 0x80020000;
constexpr std::uint64_t kGlobal = 0x2000000;
constexpr std::uint64_t kSystem = 0x3000000;
constexpr std::uint64_t kMgr = 0x5000000;

class FakeGuest : public CoopPuppet::Guest {
public:
    bool Read(std::uint64_t address, void* out, std::size_t size) override {
        auto* o = static_cast<std::uint8_t*>(out);
        for (std::size_t i = 0; i < size; ++i) {
            const auto it = bytes.find(address + i);
            o[i] = it == bytes.end() ? 0 : it->second;
        }
        return true;
    }
    bool Write(std::uint64_t address, const void* in, std::size_t size) override {
        const auto* b = static_cast<const std::uint8_t*>(in);
        for (std::size_t i = 0; i < size; ++i) {
            bytes[address + i] = b[i];
        }
        return true;
    }
    template <typename T>
    void Put(std::uint64_t address, T value) {
        Write(address, &value, sizeof value);
    }
    template <typename T>
    T Get(std::uint64_t address) {
        T v{};
        Read(address, &v, sizeof v);
        return v;
    }
    std::map<std::uint64_t, std::uint8_t> bytes;
};

// A game with its system and a manager built for this area (state: the reset's 1, no ask yet).
FakeGuest Game(std::uint8_t built = 1, std::uint32_t state = 1) {
    FakeGuest g;
    g.Put<std::uint64_t>(kMain + kGameSystemGot, kGlobal);
    g.Put<std::uint64_t>(kGlobal, kSystem);
    g.Put<std::uint8_t>(kMgr + kMgrBuilt, built);
    g.Put<std::uint32_t>(kMgr + kMgrState, state);
    return g;
}

void Settle(Asker& a, bool owned = true, bool ready = true, int frames = kSettleFrames) {
    for (int i = 0; i < frames; ++i) a.Frame(owned, ready);
}

bool NoteHas(Asker& a, const std::string& part) {
    for (const auto& n : a.TakeNotes()) {
        if (n.find(part) != std::string::npos) return true;
    }
    return false;
}

}  // namespace

TEST_CASE("horse call: Epona registered mid-area is asked of the manager as the area load asks (row 294)") {
    Asker a;
    auto g = Game();
    a.Want();
    Settle(a);
    auto c = a.Step(g, false, 0, kMain);
    REQUIRE(c);
    CHECK(c->function == kMain + 0xb3cc40);  // the OwnedHorseMgr getter
    CHECK(c->x[0] == kSystem);
    c = a.Step(g, true, kMgr, kMain);
    REQUIRE(c);
    CHECK(c->function == kMain + 0x329c010);  // the area load's own ask (SeqOneShotInitializeOwnedHorseMgr's call)
    CHECK(c->x[0] == kMgr);
    CHECK(c->x[1] == 0);
    CHECK(c->x[2] == 0);
    CHECK(c->x[3] == kMgr + kMgrPlace);
    CHECK(std::isnan(g.Get<float>(kMgr + kMgrPlace)));  // NaN: her saved place, as the build passes it
    CHECK_FALSE(a.Step(g, true, 0, kMain));
    CHECK(NoteHas(a, "asked the game's horse manager for her"));
    CHECK_FALSE(a.Waiting());
    Settle(a);
    CHECK_FALSE(a.Step(g, false, 0, kMain));  // once only
}

TEST_CASE("horse call: nothing before the want, the settle frames, a ready Link, or a game system") {
    Asker a;
    auto g = Game();
    Settle(a);
    CHECK_FALSE(a.Step(g, false, 0, kMain));  // no want: a won save's own horse is the game's
    a.Want();
    Settle(a, true, true, kSettleFrames - 1);
    CHECK_FALSE(a.Step(g, false, 0, kMain));
    Settle(a, true, false, 1);  // busy (event, menu, load, a child): the count starts again
    Settle(a, true, true, kSettleFrames - 1);
    CHECK_FALSE(a.Step(g, false, 0, kMain));
    Settle(a, false, true, 1);  // the live list does not read her yet
    Settle(a, true, true, kSettleFrames - 1);
    CHECK_FALSE(a.Step(g, false, 0, kMain));
    Settle(a, true, true, 1);
    CHECK_FALSE(a.Step(g, false, 0, 0));  // no main
    FakeGuest none;
    CHECK_FALSE(a.Step(none, false, 0, kMain));  // no game system yet
    CHECK(a.Step(g, false, 0, kMain));
}

TEST_CASE("horse call: an area build that asked already is never asked again (no second horse)") {
    Asker a;
    auto g = Game(1, 1 | kStateAsked);  // an area load after the registration made her
    a.Want();
    Settle(a);
    REQUIRE(a.Step(g, false, 0, kMain));
    CHECK_FALSE(a.Step(g, true, kMgr, kMain));
    CHECK(NoteHas(a, "already asked"));
    CHECK_FALSE(a.Waiting());
    auto with_flag = Game(1, 1 | 0x500);  // the build's ask with its flag
    a.Want();
    Settle(a);
    REQUIRE(a.Step(with_flag, false, 0, kMain));
    CHECK_FALSE(a.Step(with_flag, true, kMgr, kMain));
    CHECK_FALSE(a.Waiting());
}

TEST_CASE("horse call: no manager or one not built for this area waits, and asks later") {
    Asker a;
    auto g = Game(0);  // torn down (the area unloading): its load's build makes her
    a.Want();
    Settle(a);
    REQUIRE(a.Step(g, false, 0, kMain));
    CHECK_FALSE(a.Step(g, true, kMgr, kMain));
    CHECK(a.Waiting());
    CHECK_FALSE(a.Step(g, false, 0, kMain));  // the settle frames again
    Settle(a);
    REQUIRE(a.Step(g, false, 0, kMain));
    CHECK_FALSE(a.Step(g, true, 0, kMain));  // the getter gave none
    CHECK(a.Waiting());
    g.Put<std::uint8_t>(kMgr + kMgrBuilt, 1);
    Settle(a);
    REQUIRE(a.Step(g, false, 0, kMain));
    const auto c = a.Step(g, true, kMgr, kMain);
    REQUIRE(c);
    CHECK(c->function == kMain + kCreateFromSave);
}

TEST_CASE("horse call: the hook asks for it where co-op registers her (EnsureEpona), as its own caller") {
    // Source check (as caller_orders_test): the registration's success arms the asker, the frame feeds it, and its
    // caller is listed. Before this fix none of the three existed and the song found no horse until an area load.
    const auto text = [](const char* rel) {
        std::string path = std::string(COOP_TEST_SOURCE_DIR) + "/../" + rel;
        std::FILE* f = std::fopen(path.c_str(), "rb");
        REQUIRE(f != nullptr);
        std::string s;
        char buf[4096];
        for (std::size_t n; (n = std::fread(buf, 1, sizeof buf, f)) > 0;) s.append(buf, n);
        std::fclose(f);
        return s;
    };
    const std::string hook = text("lichii/hook/coop_hook.cpp");
    const auto ensure = hook.find("bool EnsureEpona(");
    REQUIRE(ensure != std::string::npos);
    const auto ensure_end = hook.find("\n}\n", ensure);
    const std::string body = hook.substr(ensure, ensure_end - ensure);
    CHECK(body.find("CoopHorseCall::TheAsker().Want()") != std::string::npos);
    CHECK(hook.find("FollowHorseCall(") != std::string::npos);
    CHECK(hook.find("CoopCallerOrders::kHorseCall") != std::string::npos);
}

TEST_CASE("horse call: U14 probe reads the manager once per area and asks nothing") {
    Asker a;
    auto g = Game(1, 1 | kStateAsked);
    Settle(a);
    CHECK_FALSE(a.Step(g, false, 0, kMain));  // no probe: nothing
    a.Probe("HyruleField_Adult");
    CHECK(a.Probing());
    Settle(a, true, true, kSettleFrames - 1);
    CHECK_FALSE(a.Step(g, false, 0, kMain));  // not settled
    Settle(a, true, false, 1);                // not ready: the count starts again
    Settle(a);
    auto c = a.Step(g, false, 0, kMain);
    REQUIRE(c);
    CHECK(c->function == kMain + 0xb3cc40);  // the getter only
    g.Put<std::uint64_t>(kMgr + kMgrHorse, 0);
    CHECK_FALSE(a.Step(g, true, kMgr, kMain));  // never the create
    CHECK(NoteHas(a, "finds no horse here"));
    CHECK_FALSE(a.Probing());
    Settle(a);
    CHECK_FALSE(a.Step(g, false, 0, kMain));  // once per area
    a.Probe("LakeHylia_Adult");
    g.Put<std::uint64_t>(kMgr + kMgrHorse, 0x1234);
    Settle(a);
    REQUIRE(a.Step(g, false, 0, kMain));
    CHECK_FALSE(a.Step(g, true, kMgr, kMain));
    CHECK(NoteHas(a, "finds her here"));
    a.Probe("Kakariko");
    auto blocked = Game(1, 1 | 0x500);
    blocked.Put<std::uint64_t>(kMgr + kMgrHorse, 0x1234);
    Settle(a);
    REQUIRE(a.Step(blocked, false, 0, kMain));
    CHECK_FALSE(a.Step(blocked, true, kMgr, kMain));
    CHECK(NoteHas(a, "call block 1"));
}

TEST_CASE("horse call: U14 a want and a probe together: the want's ask wins, the probe comes after") {
    Asker a;
    auto g = Game();
    a.Want();
    a.Probe("HyruleField_Adult");
    Settle(a);
    REQUIRE(a.Step(g, false, 0, kMain));
    auto c = a.Step(g, true, kMgr, kMain);
    REQUIRE(c);
    CHECK(c->function == kMain + 0x329c010);  // the ask
    CHECK_FALSE(a.Step(g, true, 0, kMain));
    CHECK_FALSE(a.Waiting());
    CHECK(a.Probing());
    Settle(a);
    REQUIRE(a.Step(g, false, 0, kMain));
    CHECK_FALSE(a.Step(g, true, kMgr, kMain));
    CHECK(NoteHas(a, "Epona's Song in HyruleField_Adult"));
}

TEST_CASE("horse call: U14 probe with no Epona in the live list: one note at the settle, no manager call") {
    Asker a;
    auto g = Game();
    a.Probe("HyruleField_Adult");
    Settle(a, false, false);  // never ready (a child, an event): nothing yet
    CHECK(a.Probing());
    CHECK(a.TakeNotes().empty());
    Settle(a, false, true, kSettleFrames - 1);
    CHECK(a.Probing());
    CHECK_FALSE(a.Step(g, false, 0, kMain));
    a.Frame(false, true, "is full (10 other horses, no Epona)");
    CHECK_FALSE(a.Probing());                 // ended: no list reads per frame after
    CHECK_FALSE(a.Step(g, false, 0, kMain));  // no manager call
    const auto notes = a.TakeNotes();
    REQUIRE(notes.size() == 1);
    CHECK(notes[0].find("Epona's Song in HyruleField_Adult: OwnedHorseList is full") != std::string::npos);
    Settle(a, false, true);
    CHECK(a.TakeNotes().empty());  // once per area
}

// build-sync-epona-0144 P3: our own Epona gone from this area (she was on our actor list, now is not) is asked of the
// game's horse manager again, a few metres behind our Link. Before: nothing asked her until the next area load.
namespace {
constexpr std::uint64_t kBuf = 0x6000000;
LinkPlace LinkAt(float x, float y, float z) {
    LinkPlace l;
    l.position = {x, y, z};
    return l;  // identity: facing +z (rows[2] 0, rows[8] 1)
}
void Lose(Asker& a, int frames, bool ready = true, std::optional<bool> out = false) {
    for (int i = 0; i < frames; ++i) a.Watch(ready, out, LinkAt(10.0f, 5.0f, 20.0f));
}
}  // namespace

TEST_CASE("sync-epona P3: our Epona gone from the area for 2 s is asked for behind Link, once for that loss") {
    Asker a;
    FakeGuest g = Game();
    a.NewArea();
    a.Watch(true, true, LinkAt(0, 0, 0));  // she is here
    Lose(a, kRescueLostFrames - 1);
    CHECK_FALSE(a.Rescuing());
    CHECK_FALSE(a.Step(g, false, 0, kMain).has_value());
    Lose(a, 1);
    REQUIRE(a.Rescuing());
    // A buffer for the place from the game's malloc, once.
    auto c = a.Step(g, false, 0, kMain);
    REQUIRE(c);
    CHECK(c->function == kMain + kMalloc);
    CHECK(c->x[0] == kPlaceBytes);
    CHECK_FALSE(a.Step(g, true, kBuf, kMain).has_value());
    // The manager, then its create at the place behind Link.
    c = a.Step(g, false, 0, kMain);
    REQUIRE(c);
    CHECK(c->function == kMain + kOwnedHorseMgr);
    c = a.Step(g, true, kMgr, kMain);
    REQUIRE(c);
    CHECK(c->function == kMain + kCreateFromSave);
    CHECK(c->x[0] == kMgr);
    CHECK(c->x[3] == kBuf);
    CHECK(g.Get<float>(kBuf + 0) == doctest::Approx(10.0f));
    CHECK(g.Get<float>(kBuf + 4) == doctest::Approx(5.0f));
    CHECK(g.Get<float>(kBuf + 8) == doctest::Approx(20.0f - kRescueBehindM));
    CHECK(g.Get<float>(kBuf + 12) == doctest::Approx(1.0f));  // her turn: Link's (rows)
    CHECK(g.Get<float>(kBuf + 44) == doctest::Approx(1.0f));
    CHECK_FALSE(a.Step(g, true, 0, kMain).has_value());
    CHECK_FALSE(a.Rescuing());
    CHECK(NoteHas(a, "our Epona was gone from this area: asked the game's horse manager for her 4 m behind Link"));
    // Not again for the same loss: she must be on the list again first.
    Lose(a, kRescueLostFrames * 2);
    CHECK_FALSE(a.Rescuing());
    a.Watch(true, true, LinkAt(0, 0, 0));
    Lose(a, kRescueLostFrames);
    CHECK(a.Rescuing());
    c = a.Step(g, false, 0, kMain);  // the buffer is kept: straight to the manager
    REQUIRE(c);
    CHECK(c->function == kMain + kOwnedHorseMgr);
}

TEST_CASE("sync-epona P3: no rescue while the manager links her, in an event, unseen here, unwon, or past the limit") {
    // The manager still links a horse (asleep or far): nothing asked, one note.
    {
        Asker a;
        FakeGuest g = Game();
        g.Put<std::uint64_t>(kMgr + kMgrHorse, 0x7700);
        a.Watch(true, true, LinkAt(0, 0, 0));
        Lose(a, kRescueLostFrames);
        REQUIRE(a.Rescuing());
        REQUIRE(a.Step(g, false, 0, kMain));
        a.Step(g, true, kBuf, kMain);
        REQUIRE(a.Step(g, false, 0, kMain));
        CHECK_FALSE(a.Step(g, true, kMgr, kMain).has_value());
        CHECK_FALSE(a.Rescuing());
        CHECK(NoteHas(a, "still links her"));
    }
    // Not ready (an event, a menu, a child) resets the count; never seen in this area; Epona not won (none).
    {
        Asker a;
        a.Watch(true, true, LinkAt(0, 0, 0));
        Lose(a, kRescueLostFrames - 1);
        Lose(a, 1, false);
        Lose(a, kRescueLostFrames - 1);
        CHECK_FALSE(a.Rescuing());
        a.NewArea();  // a new area: she was not seen here
        Lose(a, kRescueLostFrames * 2);
        CHECK_FALSE(a.Rescuing());
        a.Watch(true, true, LinkAt(0, 0, 0));
        Lose(a, kRescueLostFrames * 2, true, std::nullopt);
        CHECK_FALSE(a.Rescuing());
    }
    // At most kMaxRescues an area.
    {
        Asker a;
        FakeGuest g = Game();
        for (int i = 0; i < kMaxRescues + 1; ++i) {
            a.Watch(true, true, LinkAt(0, 0, 0));
            Lose(a, kRescueLostFrames);
            if (i == kMaxRescues) {
                CHECK_FALSE(a.Rescuing());
                break;
            }
            REQUIRE(a.Rescuing());
            for (int s = 0; s < 4 && a.Rescuing(); ++s) {
                // A frame: the call, then each call its answer asks for (malloc -> buffer, manager -> create -> done).
                for (auto c = a.Step(g, false, 0, kMain); c;) {
                    const std::uint64_t result = c->function == kMain + kMalloc          ? kBuf
                                                 : c->function == kMain + kOwnedHorseMgr ? kMgr
                                                                                         : 0;
                    c = a.Step(g, true, result, kMain);
                }
            }
            CHECK_FALSE(a.Rescuing());
        }
    }
}

TEST_CASE("sync-epona P3: a rescue not asked yet is called off by a load/event or by her coming back (review-0144-o)") {
    // Not ready (a load, event, menu or a child) after the 2 s: nothing created then.
    {
        Asker a;
        FakeGuest g = Game();
        a.Watch(true, true, LinkAt(0, 0, 0));
        Lose(a, kRescueLostFrames);
        REQUIRE(a.Rescuing());
        Lose(a, 1, false);
        CHECK_FALSE(a.Rescuing());
        CHECK_FALSE(a.Step(g, false, 0, kMain).has_value());
    }
    // She is on the list again while the manager is being asked: its answer creates nothing.
    {
        Asker a;
        FakeGuest g = Game();
        a.Watch(true, true, LinkAt(0, 0, 0));
        Lose(a, kRescueLostFrames);
        REQUIRE(a.Step(g, false, 0, kMain));  // the buffer
        a.Step(g, true, kBuf, kMain);
        const auto c = a.Step(g, false, 0, kMain);
        REQUIRE(c);
        CHECK(c->function == kMain + kOwnedHorseMgr);
        a.Watch(true, true, LinkAt(0, 0, 0));
        CHECK_FALSE(a.Rescuing());
        CHECK_FALSE(a.Step(g, true, kMgr, kMain).has_value());
        CHECK_FALSE(a.Step(g, false, 0, kMain).has_value());
    }
}

TEST_CASE("sync-epona P3: the rescue place is behind Link's facing, level with him") {
    LinkPlace l;
    l.position = {1.0f, 2.0f, 3.0f};
    l.rotation = {0, 0, 1, 0, 1, 0, -1, 0, 0};  // facing +x (rows[2] 1, rows[8] 0)
    const auto p = RescuePlace(l);
    CHECK(p[0] == doctest::Approx(1.0f - kRescueBehindM));
    CHECK(p[1] == doctest::Approx(2.0f));
    CHECK(p[2] == doctest::Approx(3.0f));
    l.rotation = {0, 0, 0, 0, 1, 0, 0, 0, 0};  // no forward: behind along +z
    CHECK(RescuePlace(l)[2] == doctest::Approx(3.0f - kRescueBehindM));
}

TEST_CASE("sync-epona P3: the hook watches our Epona for the rescue each area (source check)") {
    std::string path = std::string(COOP_TEST_SOURCE_DIR) + "/../lichii/hook/coop_hook.cpp";
    std::FILE* f = std::fopen(path.c_str(), "rb");
    REQUIRE(f != nullptr);
    std::string s;
    char buf[4096];
    for (std::size_t n; (n = std::fread(buf, 1, sizeof buf, f)) > 0;) s.append(buf, n);
    std::fclose(f);
    CHECK(s.find("asker.NewArea()") != std::string::npos);
    CHECK(s.find("asker.Watch(true, epona_out, link)") != std::string::npos);
    CHECK(s.find("CoopRide::OurEponaOut()") != std::string::npos);
}

// design-epona-native-seat-0144 P1, read guard (c): with another player's horse copy live, the manager is read every
// kGuardEvery frames; a copy linked as owned (+0x70) or last ridden (+0xa0) is refused (deleted) with one note.
TEST_CASE("native-seat P1: the read guard finds a copy the horse manager links, and reads nothing with no copy") {
    Asker a;
    FakeGuest g = Game();
    constexpr std::uint64_t kCopy = 0x7700, kOurs = 0x8800;
    // No copy: never a call.
    for (int i = 0; i < kGuardEvery * 2; ++i) {
        CHECK_FALSE(a.Step(g, false, 0, kMain).has_value());
    }
    a.SetCopies({kCopy});
    g.Put<std::uint64_t>(kMgr + kMgrHorse, kOurs);
    g.Put<std::uint64_t>(kMgr + kMgrLastRidden, kOurs);
    int calls = 0;
    for (int i = 0; i < kGuardEvery; ++i) {
        if (auto c = a.Step(g, false, 0, kMain)) {
            ++calls;
            CHECK(c->function == kMain + kOwnedHorseMgr);
            CHECK_FALSE(a.Step(g, true, kMgr, kMain).has_value());
        }
    }
    CHECK(calls == 1);
    CHECK(a.TakeRefused().empty());  // our own Epona linked: fine
    g.Put<std::uint64_t>(kMgr + kMgrLastRidden, kCopy);
    for (int i = 0; i < kGuardEvery; ++i) {
        if (a.Step(g, false, 0, kMain)) {
            a.Step(g, true, kMgr, kMain);
        }
    }
    CHECK(a.TakeRefused() == std::vector<std::uint64_t>{kCopy});
    CHECK(NoteHas(a, "links another player's horse copy 0x7700 as last ridden (+0xa0)"));
    g.Put<std::uint64_t>(kMgr + kMgrLastRidden, 0);
    g.Put<std::uint64_t>(kMgr + kMgrHorse, kCopy);
    for (int i = 0; i < kGuardEvery; ++i) {
        if (a.Step(g, false, 0, kMain)) {
            a.Step(g, true, kMgr, kMain);
        }
    }
    CHECK(a.TakeRefused() == std::vector<std::uint64_t>{kCopy});
    CHECK(NoteHas(a, "as owned (+0x70, Epona's Song)"));
    a.SetCopies({});
    for (int i = 0; i < kGuardEvery * 2; ++i) {
        CHECK_FALSE(a.Step(g, false, 0, kMain).has_value());
    }
}
