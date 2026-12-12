// Tests for the other Links' sounds (lichii/hook/coop_link_sound.cpp): what the
// emit wrap keeps, the sender's and the listener's limits, and the game calls
// that start a sound on a puppet. Guest memory is fake pages.
#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <cstring>
#include <map>
#include <string>
#include <vector>

#include "coop/protocol/messages.hpp"
#include "coop_link_sound.h"
#include "coop_puppet.h"
#include "coop_puppet_sound.h"

namespace {

using namespace CoopLinkSound;

class FakeGuest : public CoopPuppet::Guest {
public:
    void Map(std::uint64_t address, std::size_t size) {
        for (std::uint64_t p = address & ~0xfffULL; p < address + size; p += 0x1000) {
            pages_[p];
        }
    }
    bool Read(std::uint64_t address, void* out, std::size_t size) override {
        auto* o = static_cast<std::uint8_t*>(out);
        for (std::size_t i = 0; i < size; ++i) {
            const auto it = pages_.find((address + i) & ~0xfffULL);
            if (it == pages_.end()) {
                return false;
            }
            o[i] = it->second[(address + i) & 0xfff];
        }
        return true;
    }
    bool Write(std::uint64_t address, const void* in, std::size_t size) override {
        const auto* p = static_cast<const std::uint8_t*>(in);
        for (std::size_t i = 0; i < size; ++i) {
            const auto it = pages_.find((address + i) & ~0xfffULL);
            if (it == pages_.end()) {
                return false;
            }
            it->second[(address + i) & 0xfff] = p[i];
        }
        return true;
    }
    template <typename T>
    void Put(std::uint64_t address, T value) {
        Map(address, sizeof(T));
        Write(address, &value, sizeof(T));
    }
    void PutText(std::uint64_t address, const std::string& text) {
        Map(address, text.size() + 1);
        Write(address, text.c_str(), text.size() + 1);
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
        while (Read(address + out.size(), &c, 1) && c != '\0') {
            out += c;
        }
        return out;
    }
    CoopLinkSound::Read AsRead() {
        return [this](std::uint64_t a, void* out, std::size_t n) { return this->Read(a, out, n); };
    }

private:
    std::map<std::uint64_t, std::array<std::uint8_t, 0x1000>> pages_;
};

constexpr std::uint64_t kOurUser = 0x10000;
constexpr std::uint64_t kCell = 0x20000;   // the emit's asset cell
constexpr std::uint64_t kAsset = 0x21000;  // the asset: its name's char* first
constexpr std::uint64_t kName = 0x22000;

void PutAsset(FakeGuest& g, const std::string& name) {
    g.Put<std::uint64_t>(kCell, kAsset);
    g.Put<std::uint64_t>(kAsset, kName);
    g.PutText(kName, name);
}

void Reset() {
    SetOurUser(0);
    SetOurEffectUser(0);
    SetOurPieceEffectUsers({});
    SetOurNaviEffectUser(0);
    SetProbe(false);
    TakeCaught();
    TrackOurEffects("", ~std::uint64_t{0});  // every watched key ends
    for (std::uint8_t piece = 1; piece <= kNaviPiece; ++piece) {
        TrackOurEffects("", ~std::uint64_t{0}, piece);
    }
    TakeCaughtEffects();
    TakeProbeLines();
    SetFormBody(0, {});
    SetFormCopies({});
    TakeFormLines();
    ResetSoundCounts();
}

struct Clean {  // the catcher is global: each test starts and ends with it empty
    Clean() { Reset(); }
    ~Clean() { Reset(); }
};

}  // namespace

TEST_CASE("link sound: the emit wrap keeps only our own Link's names, read through the cell's two pointers") {
    Clean clean;
    FakeGuest g;
    PutAsset(g, "Pl_Voice_Attack_00");
    CHECK_FALSE(OnEmit(kOurUser, kCell, g.AsRead()));  // our user not known yet
    SetOurUser(kOurUser);
    CHECK_FALSE(OnEmit(kOurUser + 8, kCell, g.AsRead()));  // another actor's user
    CHECK(OnEmit(kOurUser, kCell, g.AsRead()));
    CHECK_FALSE(OnEmit(kOurUser, 0, g.AsRead()));
    CHECK_FALSE(OnEmit(kOurUser, 0x90000, g.AsRead()));  // unreadable
    CHECK(TakeCaught() == std::vector<std::string>{"Pl_Voice_Attack_00"});
    CHECK(TakeCaught().empty());
}

TEST_CASE("link sound: names the protocol refuses are not kept") {
    Clean clean;
    FakeGuest g;
    SetOurUser(kOurUser);
    PutAsset(g, "Pl Voice");
    CHECK_FALSE(OnEmit(kOurUser, kCell, g.AsRead()));
    PutAsset(g, "");
    CHECK_FALSE(OnEmit(kOurUser, kCell, g.AsRead()));
    PutAsset(g, std::string(kNameMax + 1, 'a'));  // no end within the longest name
    CHECK(NameAt(kCell, g.AsRead()).empty());
    PutAsset(g, std::string(kNameMax, 'a'));
    CHECK(NameAt(kCell, g.AsRead()) == std::string(kNameMax, 'a'));
    CHECK(TakeCaught().empty());
}

TEST_CASE("link sound: the Lens of Truth is on or off by its sounds") {
    CHECK(CoopLinkSound::LensFromSound("GlassTruth_On") == true);
    CHECK(CoopLinkSound::LensFromSound("GlassTruth_MP_On") == true);
    CHECK(CoopLinkSound::LensFromSound("GlassTruth_Off") == false);
    CHECK(CoopLinkSound::LensFromSound("GlassTruth_MP_Off_UnEquip") == false);
    CHECK_FALSE(CoopLinkSound::LensFromSound("HeartAlert").has_value());
}

TEST_CASE("link sound: the player's own system sounds (the low-health beep) are never sent (row 163)") {
    Clean clean;
    FakeGuest g;
    SetOurUser(kOurUser);
    for (const char* own : {"HeartAlert", "HeartRecover", "HeartReduce", "GlassTruth_On", "GlassTruth_MP_Off"}) {
        CHECK(OwnOnly(own));
        PutAsset(g, own);
        CHECK_FALSE(OnEmit(kOurUser, kCell, g.AsRead()));
    }
    // Link's own world sounds stay heard, the heal's sparkle (SE_Pl_HeartRecoverEffect) too.
    for (const char* world : {"FootStep", "Healing_HP", "SleepParalysis_Mashing", "Heart", "HeartAlert_"}) {
        CHECK_FALSE(OwnOnly(world));
    }
    PutAsset(g, "Healing_HP");
    CHECK(OnEmit(kOurUser, kCell, g.AsRead()));
    CHECK(TakeCaught() == std::vector<std::string>{"Healing_HP"});
}

TEST_CASE("link sound: at most kCaughtMax names wait between two frames") {
    Clean clean;
    FakeGuest g;
    SetOurUser(kOurUser);
    PutAsset(g, "Pl_FootStep");
    for (std::size_t i = 0; i < kCaughtMax + 10; ++i) {
        OnEmit(kOurUser, kCell, g.AsRead());
    }
    CHECK(TakeCaught().size() == kCaughtMax);
}

TEST_CASE("link sound: the probe names each user's sound once, ours marked") {
    Clean clean;
    FakeGuest g;
    SetOurUser(kOurUser);
    SetProbe(true);
    PutAsset(g, "Ocarina_D");
    CHECK_FALSE(OnEmit(0x30000, kCell, g.AsRead()));  // logged, not sent
    OnEmit(0x30000, kCell, g.AsRead());
    CHECK(OnEmit(kOurUser, kCell, g.AsRead()));
    const auto lines = TakeProbeLines();
    REQUIRE(lines.size() == 2);
    CHECK(lines[0] == "coop: sound probe: user 0x30000 emits 'Ocarina_D'");
    CHECK(lines[1] == "coop: sound probe: user 0x10000 (our Link) emits 'Ocarina_D'");
    CHECK(TakeCaught().size() == 1);
}

TEST_CASE("link sound: the sender drops a quick repeat and keeps to kSendPerSecond") {
    Limiter l;
    CHECK(l.Allow("Pl_FootStep", 1000));
    CHECK_FALSE(l.Allow("Pl_FootStep", 1000 + kRepeatMs - 1));
    CHECK(l.Allow("Pl_FootStep", 1000 + kRepeatMs));
    CHECK(l.Allow("Pl_Voice", 1000 + kRepeatMs));  // another name: its own repeat time
    Limiter r;
    std::uint32_t sent = 0;
    for (std::uint32_t i = 0; i < 100; ++i) {
        sent += r.Allow("S" + std::to_string(i), 5000 + i) ? 1 : 0;  // 100 names in 100 ms
    }
    CHECK(sent == kSendPerSecond);
    CHECK_FALSE(r.Allow("late", 5999));
    CHECK(r.Allow("later", 6000));  // the first of that second has gone
}

TEST_CASE("link sound: heard only near our Link") {
    const std::array<float, 3> from{100.0f, 0.0f, 0.0f};
    CHECK_FALSE(InHearing(std::nullopt, from));
    CHECK(InHearing(std::array<float, 3>{100.0f, 0.0f, kHearDistance}, from));
    CHECK_FALSE(InHearing(std::array<float, 3>{100.0f, 0.0f, kHearDistance + 0.5f}, from));
}

TEST_CASE("link sound: a player's queue keeps the newest and drops stale ones") {
    Heard h;
    for (std::size_t i = 0; i < kHeardMax + 2; ++i) {
        h.Push("S" + std::to_string(i), 1000);
    }
    CHECK(h.Size() == kHeardMax);
    CHECK(h.Pop(1000)->name == "S2");  // the two oldest went
    Heard s;
    s.Push("old", 1000);
    s.Push("new", 1000 + kHeardStaleMs);
    CHECK(s.Pop(1000 + kHeardStaleMs + 1)->name == "new");
    CHECK_FALSE(s.Pop(1000 + kHeardStaleMs + 1));
}

TEST_CASE("link sound: the listener's budget is kPlayPerSecond for all puppets") {
    Budget b;
    std::uint32_t taken = 0;
    for (std::uint32_t i = 0; i < 100; ++i) {
        taken += b.Take(1000 + i) ? 1 : 0;
    }
    CHECK(taken == kPlayPerSecond);
    CHECK(b.Take(2000));
}

TEST_CASE("link sound: a list of playing names is matched name by name") {
    CHECK(AlreadyPlaying("Pl_FootStep, Pl_Voice", "Pl_Voice"));
    CHECK(AlreadyPlaying("Pl_FootStep", "Pl_FootStep"));
    CHECK_FALSE(AlreadyPlaying("Pl_FootStep_Grass", "Pl_FootStep"));
    CHECK_FALSE(AlreadyPlaying("", "Pl_FootStep"));
}

namespace {

constexpr std::uint64_t kMain = 0x80020000;
constexpr std::uint64_t kActor = 0x40000;
constexpr std::uint64_t kUser = 0x50000;
constexpr std::uint64_t kResource = 0x51000;
constexpr std::uint64_t kAccessor = 0x52000;
constexpr std::uint64_t kBlock = 0x60000;

FakeGuest Puppet() {
    FakeGuest g;
    g.Put<std::uint64_t>(kUser + addr::kUserResource, kResource);
    g.Put<std::uint64_t>(kResource + addr::kResourceAccessor, kAccessor);
    g.Map(kBlock, CoopPuppet::block::kSize);
    return g;
}

}  // namespace

TEST_CASE("link sound: a puppet looks the asset up once, then starts it with the game's emit") {
    FakeGuest g = Puppet();
    Player p;
    Budget b;
    std::vector<std::string> said;
    const auto say = [&said](const std::string& s) { said.push_back(s); };
    const auto none = [] { return std::string(); };
    p.heard.Push("Pl_Voice_Attack_00", 1000);
    // 1. the search, in its sound user's accessor, the name in the block's text
    auto c = Next(p, b, g, kMain, kActor, kUser, kBlock, 1000, none, "P2", say, true);
    REQUIRE(c);
    CHECK(c->function == kMain + addr::kSearchAsset);
    CHECK(c->x[0] == kAccessor);
    CHECK(c->x[1] == kBlock + CoopPuppetSound::block::kAsset);
    CHECK(c->x[2] == kBlock + CoopPuppetSound::block::kText);
    CHECK(g.TextAt(kBlock + CoopPuppetSound::block::kText) == "Pl_Voice_Attack_00");
    CHECK_FALSE(Next(p, b, g, kMain, kActor, kUser, kBlock, 1000, none, "P2", say, true));  // one at a time
    g.Put<std::uint64_t>(kBlock + CoopPuppetSound::block::kAsset, 0xa55e7);  // what the game's search wrote
    Finish(p, 1, g, kBlock, "P2", say, true);
    // 2. the emit at once, on the puppet's user, with a fresh handle
    c = Next(p, b, g, kMain, kActor, kUser, kBlock, 1001, none, "P2", say, true);
    REQUIRE(c);
    CHECK(c->function == kMain + addr::kEmit);
    CHECK(c->x[0] == kUser);
    CHECK(c->x[1] == kBlock + CoopPuppetSound::block::kAsset);
    CHECK(c->x[2] == kBlock + block::kHandle);
    CHECK(c->x[3] == 0);
    CHECK(g.Get<std::uint32_t>(kBlock + block::kHandle) == 0xffff00ffu);
    Finish(p, 1, g, kBlock, "P2", say, true);
    CHECK_FALSE(Next(p, b, g, kMain, kActor, kUser, kBlock, 1002, none, "P2", say, true));
    // 3. the same name again: no search, the asset kept; the one still in its
    // handle is stopped first with the game's kill (a loop never stacks)
    g.Put<std::uint64_t>(kBlock + CoopPuppetSound::block::kAsset, 0);
    p.heard.Push("Pl_Voice_Attack_00", 2000);
    c = Next(p, b, g, kMain, kActor, kUser, kBlock, 2000, none, "P2", say, true);
    REQUIRE(c);
    CHECK(c->function == kMain + CoopPuppetSound::addr::kKill);
    CHECK(c->x[0] == kBlock + block::kHandle);
    Finish(p, 0, g, kBlock, "P2", say, true);
    c = Next(p, b, g, kMain, kActor, kUser, kBlock, 2000, none, "P2", say, true);
    REQUIRE(c);
    CHECK(c->function == kMain + addr::kEmit);
    CHECK(c->x[2] == kBlock + block::kHandle);
    CHECK(g.Get<std::uint64_t>(kBlock + CoopPuppetSound::block::kAsset) == 0xa55e7);
    Finish(p, 1, g, kBlock, "P2", say, true);
    CHECK(said == std::vector<std::string>{"P2 sound 'Pl_Voice_Attack_00'", "P2 sound 'Pl_Voice_Attack_00'"});
}

TEST_CASE("link sound: a sound its own animation already plays, or one not in its user, is not started") {
    FakeGuest g = Puppet();
    Player p;
    Budget b;
    const auto say = [](const std::string&) {};
    const auto none = [] { return std::string(); };
    p.heard.Push("Missing", 1000);
    REQUIRE(Next(p, b, g, kMain, kActor, kUser, kBlock, 1000, none, "P2", say, false));
    Finish(p, 0, g, kBlock, "P2", say, false);  // the search found nothing
    p.heard.Push("Missing", 1100);
    CHECK_FALSE(Next(p, b, g, kMain, kActor, kUser, kBlock, 1100, none, "P2", say, false));  // not looked for again
    p.assets["Pl_FootStep"] = 0xf00;
    p.heard.Push("Pl_FootStep", 1200);
    CHECK_FALSE(Next(p, b, g, kMain, kActor, kUser, kBlock, 1200,
                     [] { return std::string("Pl_FootStep, Pl_Voice"); }, "P2", say, false));
    CHECK(p.heard.Empty());
}

TEST_CASE("link sound: a body that steps by itself gets no relayed step names (row 707 phase 2)") {
    FakeGuest g = Puppet();
    Player p;
    Budget b;
    const auto say = [](const std::string&) {};
    const auto none = [] { return std::string(); };
    CHECK(OwnStep("FootStep"));
    CHECK(OwnStep("EquipmentNoise_FootStep"));
    CHECK_FALSE(OwnStep("FootStep_Grass"));
    CHECK_FALSE(OwnStep("Pl_Voice"));
    p.assets["FootStep"] = 0xf00;
    p.assets["EquipmentNoise_FootStep"] = 0xf08;
    p.assets["Pl_Voice"] = 0xf10;
    // A native copy with its own footstep param: its player's relayed steps are dropped, their voice still starts.
    p.heard.Push("FootStep", 1000);
    p.heard.Push("EquipmentNoise_FootStep", 1000);
    DropOwnSteps(p.heard);
    CHECK(p.heard.Empty());
    CHECK_FALSE(Next(p, b, g, kMain, kActor, kUser, kBlock, 1000, none, "P2", say, false));
    CHECK(p.heard.Empty());
    p.heard.Push("FootStep", 1100);
    p.heard.Push("Pl_Voice", 1100);
    DropOwnSteps(p.heard);
    CHECK(p.heard.Size() == 1);
    auto c = Next(p, b, g, kMain, kActor, kUser, kBlock, 1100, none, "P2", say, false);
    REQUIRE(c);
    CHECK(p.name == "Pl_Voice");
    Finish(p, 0, g, kBlock, "P2", say, false);
    // The player's file on the copy (--player-footsteps, an older pack) or a puppet: the step starts, as before.
    Player q;
    q.assets["FootStep"] = 0xf00;
    q.heard.Push("FootStep", 1200);
    REQUIRE(Next(q, b, g, kMain, kActor, kUser, kBlock, 1200, none, "P2", say, false));
    CHECK(q.name == "FootStep");
}

TEST_CASE("link sound: a new puppet forgets the assets, and no sound user plays nothing") {
    FakeGuest g = Puppet();
    Player p;
    Budget b;
    std::vector<std::string> said;
    const auto say = [&said](const std::string& s) { said.push_back(s); };
    const auto none = [] { return std::string(); };
    p.actor = kActor;
    p.user = kUser;
    p.assets["Pl_FootStep"] = 0xf00;
    p.heard.Push("Pl_FootStep", 1000);
    auto c = Next(p, b, g, kMain, kActor + 0x1000, kUser, kBlock, 1000, none, "P2", say, false);
    REQUIRE(c);
    CHECK(c->function == kMain + addr::kSearchAsset);  // looked up again for the new puppet
    Finish(p, 0, g, kBlock, "P2", say, false);
    p.heard.Push("Pl_FootStep", 1100);
    CHECK_FALSE(Next(p, b, g, kMain, kActor + 0x1000, 0, kBlock, 1100, none, "P2", say, false));
    CHECK(p.heard.Empty());
    CHECK(said == std::vector<std::string>{"P2 has no sound user: the player's sounds are not played"});
}

TEST_CASE("link sound: past the budget a sound waits for a later frame, its age kept") {
    FakeGuest g = Puppet();
    Player p;
    Budget b;
    for (std::uint32_t i = 0; i < kPlayPerSecond; ++i) {
        b.Take(1000);
    }
    const auto say = [](const std::string&) {};
    const auto none = [] { return std::string(); };
    p.assets["Pl_FootStep"] = 0xf00;
    p.heard.Push("Pl_FootStep", 1000);
    CHECK_FALSE(Next(p, b, g, kMain, kActor, kUser, kBlock, 1100, none, "P2", say, false));
    CHECK(p.heard.Size() == 1);
    CHECK(Next(p, b, g, kMain, kActor, kUser, kBlock, 2000, none, "P2", say, false) == std::nullopt);  // stale by then
    CHECK(p.heard.Empty());
}

TEST_CASE("link sound: a short name at the end of a mapped page is read") {
    Clean clean;
    FakeGuest g;
    constexpr std::uint64_t kEnd = 0x23000 + 0x1000 - 7;  // "Pl_Run" + 0 fills the page's last 7 bytes
    g.Put<std::uint64_t>(kCell, kAsset);
    g.Put<std::uint64_t>(kAsset, kEnd);
    g.PutText(kEnd, "Pl_Run");
    SetOurUser(kOurUser);
    CHECK(OnEmit(kOurUser, kCell, g.AsRead()));
    CHECK(TakeCaught() == std::vector<std::string>{"Pl_Run"});
}

TEST_CASE("link sound: each started sound has its own handle, and when all are taken the oldest is stopped first") {
    FakeGuest g = Puppet();
    Player p;
    Budget b;
    const auto say = [](const std::string&) {};
    const auto none = [] { return std::string(); };
    p.actor = kActor;
    p.user = kUser;
    for (std::size_t i = 0; i < block::kHandleSlots; ++i) {
        const std::string name = "Pl_S" + std::to_string(i);
        p.assets[name] = 0x100 + i;
        p.heard.Push(name, 1000 + i);
        auto c = Next(p, b, g, kMain, kActor, kUser, kBlock, 1000 + i, none, "P2", say, false);
        REQUIRE(c);
        CHECK(c->function == kMain + addr::kEmit);
        CHECK(c->x[2] == kBlock + block::kHandle + 8 * i);
        Finish(p, 1, g, kBlock, "P2", say, false);
    }
    p.assets["Pl_New"] = 0x200;
    p.heard.Push("Pl_New", 1100);
    auto c = Next(p, b, g, kMain, kActor, kUser, kBlock, 1100, none, "P2", say, false);
    REQUIRE(c);
    CHECK(c->function == kMain + CoopPuppetSound::addr::kKill);
    CHECK(c->x[0] == kBlock + block::kHandle);  // Pl_S0, the oldest
    Finish(p, 0, g, kBlock, "P2", say, false);
    c = Next(p, b, g, kMain, kActor, kUser, kBlock, 1100, none, "P2", say, false);
    REQUIRE(c);
    CHECK(c->function == kMain + addr::kEmit);
    CHECK(c->x[2] == kBlock + block::kHandle);
    Finish(p, 1, g, kBlock, "P2", say, false);
    // kLongestMs after Pl_S1 started, it is stopped with nothing heard
    c = Next(p, b, g, kMain, kActor, kUser, kBlock, 1001 + kLongestMs, none, "P2", say, false);
    REQUIRE(c);
    CHECK(c->function == kMain + CoopPuppetSound::addr::kKill);
    CHECK(c->x[0] == kBlock + block::kHandle + 8);
    Finish(p, 0, g, kBlock, "P2", say, false);
    CHECK(p.started[1].name.empty());
}

TEST_CASE("link sound: a call not made is never left waiting") {
    FakeGuest g = Puppet();
    Player p;
    Budget b;
    const auto say = [](const std::string&) {};
    const auto none = [] { return std::string(); };
    p.actor = kActor;
    p.user = kUser;
    p.heard.Push("Pl_Voice_Attack_00", 1000);
    REQUIRE(Next(p, b, g, kMain, kActor, kUser, kBlock, 1000, none, "P2", say, false));  // the search
    Dropped(p);  // the cave did not make it: that sound is lost
    CHECK(p.pending == Player::Step::none);
    CHECK_FALSE(p.found);
    p.heard.Push("Pl_Voice_Damage_00", 1010);
    auto c = Next(p, b, g, kMain, kActor, kUser, kBlock, 1010, none, "P2", say, false);
    REQUIRE(c);
    CHECK(c->function == kMain + addr::kSearchAsset);
    // A kill not made is asked again: its slot stays taken until the kill runs.
    p.pending = Player::Step::none;
    p.started[0] = {"Pl_Loop", 0};
    c = Next(p, b, g, kMain, kActor, kUser, kBlock, kLongestMs, none, "P2", say, false);
    REQUIRE(c);
    CHECK(c->function == kMain + CoopPuppetSound::addr::kKill);
    Dropped(p);
    c = Next(p, b, g, kMain, kActor, kUser, kBlock, kLongestMs + 10, none, "P2", say, false);
    REQUIRE(c);
    CHECK(c->function == kMain + CoopPuppetSound::addr::kKill);
}

// --- Effects (row 310) ---------------------------------------------------------

TEST_CASE("link effect: the emit wrap keeps our Link's effect keys apart from its sounds") {
    Clean clean;
    FakeGuest g;
    constexpr std::uint64_t kOurEffects = 0x11000;
    PutAsset(g, "Charge_RotationCut_Full");
    CHECK_FALSE(OnEmit(kOurEffects, kCell, g.AsRead()));  // not known yet
    SetOurUser(kOurUser);
    SetOurEffectUser(kOurEffects);
    CHECK(OnEmit(kOurEffects, kCell, g.AsRead()));
    CHECK_FALSE(OnEmit(kOurEffects + 8, kCell, g.AsRead()));  // another actor's effects
    CHECK(TakeCaught().empty());                               // not a sound
    CHECK(TakeCaughtEffects() == std::vector<EffectOut>{{"Charge_RotationCut_Full", false}});
    CHECK(OnEmit(kOurUser, kCell, g.AsRead()));                // the sound user still goes as a sound
    CHECK(TakeCaught().size() == 1);
    CHECK(TakeCaughtEffects().empty());
}

TEST_CASE("link effect: a sent key the user no longer plays gets one end, a held one does not") {
    EffectEnds e;
    e.Started("Charge_RotationCut_Loop", 1000);
    e.Started("DinFire", 1000);
    CHECK(e.Check("", 1200).empty());  // too soon: a start not yet in the list
    CHECK(e.Check("Charge_RotationCut_Loop, DinFire", 1400).empty());
    CHECK(e.Check("Charge_RotationCut_Loop", 1500) == std::vector<std::string>{"DinFire"});
    CHECK(e.Check("Charge_RotationCut_Loop", 1600).empty());  // once
    e.Started("Charge_RotationCut_Loop", 1600);              // started again: counted from now
    CHECK(e.Check("", 1800).empty());
    CHECK(e.Check("", 1900) == std::vector<std::string>{"Charge_RotationCut_Loop"});
    CHECK(e.Size() == 0);
    for (int i = 0; i < static_cast<int>(kTrackedMax) + 4; ++i) {
        e.Started("Key_" + std::to_string(i), 2000 + i);
    }
    CHECK(e.Size() == kTrackedMax);  // the oldest go
}

TEST_CASE("link effect: the module's tracker turns a gone key into an end to send") {
    Clean clean;
    FakeGuest g;
    constexpr std::uint64_t kOurEffects = 0x11000;
    SetOurEffectUser(kOurEffects);
    PutAsset(g, "Chm_Magic_Item_NayruLove_Sphere_00");
    REQUIRE(OnEmit(kOurEffects, kCell, g.AsRead()));
    TakeCaughtEffects();
    TrackOurEffects("", ~std::uint64_t{0});
    CHECK(TakeCaughtEffects() == std::vector<EffectOut>{{"Chm_Magic_Item_NayruLove_Sphere_00", true}});
}

TEST_CASE("link effect: a puppet plays a key in the effect cells on its effect user, and an end stops it") {
    FakeGuest g = Puppet();
    Player p = EffectPlayer();
    Budget b;
    std::vector<std::string> said;
    const auto say = [&said](const std::string& s) { said.push_back(s); };
    const auto none = [] { return std::string(); };
    p.heard.Push("DinFire", 1000);
    auto c = Next(p, b, g, kMain, kActor, kUser, kBlock, 1000, none, "P2", say, true);
    REQUIRE(c);
    CHECK(c->function == kMain + addr::kSearchAsset);
    CHECK(c->x[1] == kBlock + block::kEffectAsset);
    CHECK(c->x[2] == kBlock + block::kEffectText);
    CHECK(g.TextAt(kBlock + block::kEffectText) == "DinFire");
    CHECK(g.TextAt(kBlock + CoopPuppetSound::block::kText).empty());  // the sound cells untouched
    g.Put<std::uint64_t>(kBlock + block::kEffectAsset, 0xd1f);
    Finish(p, 1, g, kBlock, "P2", say, true);
    c = Next(p, b, g, kMain, kActor, kUser, kBlock, 1001, none, "P2", say, true);
    REQUIRE(c);
    CHECK(c->function == kMain + addr::kEmit);
    CHECK(c->x[0] == kUser);
    CHECK(c->x[1] == kBlock + block::kEffectAsset);
    CHECK(c->x[2] == kBlock + block::kEffectHandle);
    Finish(p, 1, g, kBlock, "P2", say, true);
    // Still playing long past a sound's kLongestMs: an effect waits for its end.
    CHECK_FALSE(Next(p, b, g, kMain, kActor, kUser, kBlock, 1001 + kLongestMs, none, "P2", say, true));
    End(p, "DinFire");
    c = Next(p, b, g, kMain, kActor, kUser, kBlock, 1001 + kLongestMs, none, "P2", say, true);
    REQUIRE(c);
    CHECK(c->function == kMain + CoopPuppetSound::addr::kKill);
    CHECK(c->x[0] == kBlock + block::kEffectHandle);
    Finish(p, 0, g, kBlock, "P2", say, true);
    CHECK(p.started[0].name.empty());
    CHECK(said == std::vector<std::string>{"P2 effect 'DinFire'",
                                           "link effect: 'DinFire' of P2 started (the game's emit returned 0x1), "
                                           "effect user 0x50000 '' (owner5c U2; once per key)",
                                           // owner5c U2 round 2: 2 s later its user did not list it (this fake plays nothing)
                                           "link effect: 'DinFire' of P2 started but not playing 2 s later (the emit made "
                                           "no effect), effect user 0x50000 '' (owner5c U2; once per key)",
                                           "P2 effect 'DinFire' ended"});
}

TEST_CASE("link effect: an end for a key still waiting drops it, and one without an end stops at kEffectLongestMs") {
    FakeGuest g = Puppet();
    Player p = EffectPlayer();
    Budget b;
    const auto say = [](const std::string&) {};
    const auto none = [] { return std::string(); };
    p.heard.Push("Charge_RotationCut", 1000);
    End(p, "Charge_RotationCut");
    CHECK(p.heard.Empty());
    CHECK_FALSE(Next(p, b, g, kMain, kActor, kUser, kBlock, 1000, none, "P2", say, false));  // nothing to stop
    p.assets["Blur_Default"] = 0xb1;
    p.heard.Push("Blur_Default", 2000);
    auto c = Next(p, b, g, kMain, kActor, kUser, kBlock, 2000, none, "P2", say, false);
    REQUIRE(c);
    CHECK(c->function == kMain + addr::kEmit);
    Finish(p, 1, g, kBlock, "P2", say, false);
    CHECK_FALSE(Next(p, b, g, kMain, kActor, kUser, kBlock, 2000 + kEffectLongestMs - 1, none, "P2", say, false));
    c = Next(p, b, g, kMain, kActor, kUser, kBlock, 2000 + kEffectLongestMs, none, "P2", say, false);
    REQUIRE(c);
    CHECK(c->function == kMain + CoopPuppetSound::addr::kKill);
}

TEST_CASE("link effect: what a player casts is kept until its end or kEffectLongestMs (the PvP hand-over)") {
    NoteEffect(5, "DinFire", false, 1000);
    NoteEffect(5, "Charge_RotationCut_Loop", false, 1100);
    auto now = Casting(5, 1200);
    REQUIRE(now.size() == 2);
    CHECK(now[0].name == "DinFire");
    CHECK(now[0].at_ms == 1000);
    NoteEffect(5, "DinFire", true, 1300);
    now = Casting(5, 1300);
    REQUIRE(now.size() == 1);
    CHECK(now[0].name == "Charge_RotationCut_Loop");
    CHECK(Casting(5, 1100 + kEffectLongestMs).empty());
    CHECK(Casting(0, 1000).empty());
    CHECK(Casting(17, 1000).empty());
}

TEST_CASE("link effect: the effect cells sit after the dress cells, inside the puppet's block") {
    CHECK(block::kEffectAsset >= CoopPuppet::block::kDress + 0x100);
    CHECK(block::kEffectEnd <= CoopPuppet::block::kSize);
    CHECK(EffectCells().handle != Player{}.cells.handle);
    // The held pieces' cells: after the Link's, inside the block, their own handles.
    const Player piece = PieceEffectPlayer();
    CHECK(piece.cells.asset == block::kEffectEnd);
    CHECK(piece.cells.text == block::kPieceText);
    CHECK(piece.cells.handle == block::kPieceHandle);
    CHECK(piece.cells.longest_ms == kEffectLongestMs);
    CHECK(block::kPieceEnd <= CoopPuppet::block::kSize);
    CHECK(piece.piece == 0);
}

TEST_CASE("link effect: a held piece's key (the sword trail) is caught as that slot's, and ends on its own user") {
    Clean clean;
    FakeGuest g;
    constexpr std::uint64_t kOurEffects = 0x11000;
    constexpr std::uint64_t kSword = 0x12000;
    PutAsset(g, "Blur_Default");
    CHECK_FALSE(OnEmit(kSword, kCell, g.AsRead()));  // no piece known: not ours
    SetOurEffectUser(kOurEffects);
    std::array<std::uint64_t, kPieces> pieces{};
    pieces[0] = kSword;  // slot 0: the sword
    SetOurPieceEffectUsers(pieces);
    CHECK(OurPieceEffectUser(0) == kSword);
    CHECK(OurPieceEffectUser(kPieces) == 0);
    REQUIRE(OnEmit(kSword, kCell, g.AsRead()));
    CHECK(TakeCaughtEffects() == std::vector<EffectOut>{{"Blur_Default", false, 1}});
    // Still on the sword's list: no end; the Link's own tracker does not end it either.
    TrackOurEffects("Blur_Default", ~std::uint64_t{0}, 1);
    TrackOurEffects("", ~std::uint64_t{0});
    CHECK(TakeCaughtEffects().empty());
    TrackOurEffects("", ~std::uint64_t{0}, 1);
    CHECK(TakeCaughtEffects() == std::vector<EffectOut>{{"Blur_Default", true, 1}});
    TrackOurEffects("", ~std::uint64_t{0}, static_cast<std::uint8_t>(kNaviPiece + 1));  // no such piece: nothing
    CHECK(TakeCaughtEffects().empty());
}

TEST_CASE("link effect: our Navi's key (her lock-on) is caught as piece kNaviPiece and ends on her own user (row 316)") {
    Clean clean;
    FakeGuest g;
    constexpr std::uint64_t kOurEffects = 0x11000;
    constexpr std::uint64_t kNavi = 0x13000;
    static_assert(kNaviPiece == coop::protocol::kLinkEffectNavi);
    PutAsset(g, "LockOn_St");
    SetOurEffectUser(kOurEffects);
    CHECK_FALSE(OnEmit(kNavi, kCell, g.AsRead()));  // her user not known (she is not out): not ours
    CHECK(TakeCaughtEffects().empty());
    SetOurNaviEffectUser(kNavi);
    CHECK(OurNaviEffectUser() == kNavi);
    REQUIRE(OnEmit(kNavi, kCell, g.AsRead()));
    CHECK(TakeCaughtEffects() == std::vector<EffectOut>{{"LockOn_St", false, kNaviPiece}});
    // Our Link's own key is still the Link's (piece 0), not hers.
    PutAsset(g, "Charge_RotationCut");
    REQUIRE(OnEmit(kOurEffects, kCell, g.AsRead()));
    CHECK(TakeCaughtEffects() == std::vector<EffectOut>{{"Charge_RotationCut", false, 0}});
    // Still on her list: no end; the Link's tracker does not end hers.
    TrackOurEffects("LockOn_St", ~std::uint64_t{0}, kNaviPiece);
    CHECK(TakeCaughtEffects().empty());
    TrackOurEffects("", ~std::uint64_t{0}, kNaviPiece);  // gone (or she was put away: an empty list)
    CHECK(TakeCaughtEffects() == std::vector<EffectOut>{{"LockOn_St", true, kNaviPiece}});
    TrackOurEffects("", ~std::uint64_t{0});
    CHECK(TakeCaughtEffects() == std::vector<EffectOut>{{"Charge_RotationCut", true, 0}});
}

TEST_CASE("link effect: the Navi Player plays on the fairy's user in its own cells (row 316)") {
    FakeGuest g = Puppet();
    Player p = NaviEffectPlayer();
    Budget b;
    std::vector<std::string> said;
    const auto say = [&said](const std::string& s) { said.push_back(s); };
    const auto none = [] { return std::string(); };
    p.heard.Push("Talk", 1000);
    auto c = Next(p, b, g, kMain, kActor, kUser, kBlock, 1000, none, "P2", say, true);
    REQUIRE(c);
    CHECK(c->function == kMain + addr::kSearchAsset);
    CHECK(c->x[1] == kBlock + block::kNaviAsset);
    CHECK(g.TextAt(kBlock + block::kNaviText) == "Talk");
    CHECK(g.TextAt(kBlock + block::kEffectText).empty());  // the Link's and the pieces' cells untouched
    CHECK(g.TextAt(kBlock + block::kPieceText).empty());
    g.Put<std::uint64_t>(kBlock + block::kNaviAsset, 0xb2);
    Finish(p, 1, g, kBlock, "P2", say, true);
    c = Next(p, b, g, kMain, kActor, kUser, kBlock, 1001, none, "P2", say, true);
    REQUIRE(c);
    CHECK(c->function == kMain + addr::kEmit);
    CHECK(c->x[2] == kBlock + block::kNaviHandle);
    Finish(p, 1, g, kBlock, "P2", say, true);
    CHECK(said == std::vector<std::string>{"P2 Navi effect 'Talk'"});
    // A new fairy (another actor): the old one's handles and assets are forgotten, nothing is killed on it.
    End(p, "Talk");
    c = Next(p, b, g, kMain, kActor + 0x1000, kUser, kBlock, 1002, none, "P2", say, true);
    CHECK_FALSE(c);
}

TEST_CASE("link effect: the piece Player stops the old piece's key before it moves to another slot (review-c123-22)") {
    FakeGuest g = Puppet();
    Player p = PieceEffectPlayer();
    Budget b;
    std::vector<std::string> said;
    const auto say = [&said](const std::string& s) { said.push_back(s); };
    const auto none = [] { return std::string(); };
    p.want = 1;  // the first key, slot 0: no call, it moves at once
    CHECK_FALSE(Leave(p, kMain, kBlock));
    CHECK(p.piece == 1);
    p.heard.Push("Blur_Default", 1000);
    auto c = Next(p, b, g, kMain, kActor, kUser, kBlock, 1000, none, "P2", say, false);
    REQUIRE(c);
    g.Put<std::uint64_t>(kBlock + block::kPieceAsset, 0xb1);
    Finish(p, 1, g, kBlock, "P2", say, false);
    c = Next(p, b, g, kMain, kActor, kUser, kBlock, 1001, none, "P2", say, false);
    REQUIRE(c);
    CHECK(c->function == kMain + addr::kEmit);
    Finish(p, 1, g, kBlock, "P2", say, false);
    REQUIRE(p.started[0].name == "Blur_Default");
    p.want = 2;  // a key for slot 1 while slot 0's still plays: its kill first, then the move
    c = Leave(p, kMain, kBlock);
    REQUIRE(c);
    CHECK(c->function == kMain + CoopPuppetSound::addr::kKill);
    CHECK(c->x[0] == kBlock + block::kPieceHandle);
    CHECK(p.piece == 1);
    CHECK_FALSE(Leave(p, kMain, kBlock));  // the kill call waits: nothing more
    Finish(p, 0, g, kBlock, "P2", say, false);
    CHECK(p.started[0].name.empty());
    CHECK_FALSE(Leave(p, kMain, kBlock));
    CHECK(p.piece == 2);
}

TEST_CASE("link effect: the piece Player plays on the piece's user in its own cells") {
    FakeGuest g = Puppet();
    Player p = PieceEffectPlayer();
    p.piece = 1;
    Budget b;
    std::vector<std::string> said;
    const auto say = [&said](const std::string& s) { said.push_back(s); };
    const auto none = [] { return std::string(); };
    p.heard.Push("Blur_Default", 1000);
    auto c = Next(p, b, g, kMain, kActor, kUser, kBlock, 1000, none, "P2", say, true);
    REQUIRE(c);
    CHECK(c->function == kMain + addr::kSearchAsset);
    CHECK(c->x[1] == kBlock + block::kPieceAsset);
    CHECK(g.TextAt(kBlock + block::kPieceText) == "Blur_Default");
    CHECK(g.TextAt(kBlock + block::kEffectText).empty());  // the Link's effect cells untouched
    g.Put<std::uint64_t>(kBlock + block::kPieceAsset, 0xb1);
    Finish(p, 1, g, kBlock, "P2", say, true);
    c = Next(p, b, g, kMain, kActor, kUser, kBlock, 1001, none, "P2", say, true);
    REQUIRE(c);
    CHECK(c->function == kMain + addr::kEmit);
    CHECK(c->x[2] == kBlock + block::kPieceHandle);
    Finish(p, 1, g, kBlock, "P2", say, true);
    CHECK(said == std::vector<std::string>{"P2 piece effect 'Blur_Default'"});
}

TEST_CASE("link effect: a full received queue drops the oldest non-end, never an effect's end (review-mod-153)") {
    std::vector<Sound> q;
    q.push_back(Sound{"Charge_RotationCut", 1, true, true});  // the held charge's end, oldest
    for (std::uint64_t i = 0; i < 5; ++i) {
        q.push_back(Sound{"Pl_Voice_Attack_0" + std::to_string(i), 2 + i, false, false});
    }
    MakeRoom(q, 6);
    REQUIRE(q.size() == 5);
    CHECK(q.front().name == "Charge_RotationCut");  // the end stays
    CHECK(q[1].name == "Pl_Voice_Attack_01");        // the oldest sound went
    std::vector<Sound> ends;
    for (std::uint64_t i = 0; i < 3; ++i) {
        ends.push_back(Sound{"E" + std::to_string(i), i, true, true});
    }
    MakeRoom(ends, 3);  // only ends: the oldest goes
    REQUIRE(ends.size() == 2);
    CHECK(ends.front().name == "E1");
    std::vector<Sound> small{Sound{"A", 0, false, false}};
    MakeRoom(small, 4);  // room already: nothing goes
    CHECK(small.size() == 1);
}

TEST_CASE("link effect: ends waiting are kept once each, and a full list drops an end for a key not started first") {
    Player p = EffectPlayer();
    p.started[0] = {"Charge_RotationCut", 0};
    End(p, "Charge_RotationCut");
    End(p, "Charge_RotationCut");
    CHECK(p.ended.size() == 1);  // once
    for (std::size_t i = 1; i < kEndedMax; ++i) {
        End(p, "NotStarted_" + std::to_string(i));
    }
    REQUIRE(p.ended.size() == kEndedMax);
    End(p, "Blur_Default");
    REQUIRE(p.ended.size() == kEndedMax);
    CHECK(p.ended.front() == "Charge_RotationCut");  // the started key's end is kept, though the oldest
    CHECK(std::find(p.ended.begin(), p.ended.end(), "NotStarted_1") == p.ended.end());
    CHECK(p.ended.back() == "Blur_Default");
}

// --- Row 316: her Navi's red (Status_Red) --------------------------------------------------------------------------

TEST_CASE("navi red: the sender sends the start, again every kNaviRedRepeatMs while red, and one end (row 316)") {
    CHECK(IsNaviRed("Mat_Status_Red"));
    CHECK(IsNaviRed("Status_Red"));
    CHECK_FALSE(IsNaviRed("Mat_Status_Default"));
    CHECK_FALSE(IsNaviRed(""));
    NaviRedSender s;
    CHECK_FALSE(s.Step(false, 1000).has_value());  // never red: nothing
    CHECK(s.Step(true, 1000) == EffectOut{"Status_Red", false, kNaviPiece});
    CHECK_FALSE(s.Step(true, 1100).has_value());
    CHECK_FALSE(s.Step(true, 1000 + kNaviRedRepeatMs - 1).has_value());
    CHECK(s.Step(true, 1000 + kNaviRedRepeatMs) == EffectOut{"Status_Red", false, kNaviPiece});  // a late joiner
    CHECK(s.Step(false, 3200) == EffectOut{"Status_Red", true, kNaviPiece});
    CHECK_FALSE(s.Step(false, 3300).has_value());  // one end only
    CHECK(s.Step(true, 3400) == EffectOut{"Status_Red", false, kNaviPiece});  // red again: at once
    // The module's sender puts them with the caught effects (sent next frame); not on the ELink tracker.
    Clean clean;
    NoteOurNaviRed(true, 5000);
    CHECK(TakeCaughtEffects() == std::vector<EffectOut>{{"Status_Red", false, kNaviPiece}});
    TrackOurEffects("", ~std::uint64_t{0}, kNaviPiece);  // her ELink list never has it: no end from the tracker
    CHECK(TakeCaughtEffects().empty());
    NoteOurNaviRed(false, 5100);
    CHECK(TakeCaughtEffects() == std::vector<EffectOut>{{"Status_Red", true, kNaviPiece}});
}

namespace {
// A fairy with an AS controller (CoopPuppet::addr::kControllerPath) and an ASB file of `commands` commands whose
// partials are `partials` (as OneShotASPlay's lookup reads them).
constexpr std::uint64_t kRedFairy = 0x40000;
constexpr std::uint64_t kRedCtrl = 0x45000;
constexpr std::uint64_t kAsFileAt = 0x48000;
constexpr std::uint64_t kRedBlock = 0x50000;
constexpr std::uint64_t kRedMain = 0x7100000000;

void PutFairy(FakeGuest& g, std::uint32_t commands, const std::vector<std::string>& partials, std::uint8_t blend = 0,
              std::uint64_t fairy = kRedFairy) {
    namespace pa = CoopPuppet::addr;
    std::uint64_t at = fairy;
    std::uint64_t next = 0x41000;
    for (std::size_t i = 0; i < pa::kControllerPath.size(); ++i) {
        const std::uint64_t to = i + 1 == pa::kControllerPath.size() ? kRedCtrl : next;
        g.Put<std::uint64_t>(at + pa::kControllerPath[i], to);
        at = to;
        next += 0x1000;
    }
    g.Put<std::uint8_t>(kRedCtrl + addr::kAsBlendKind, blend);
    constexpr std::uint64_t kRes = 0x46000, kR = 0x47000, kNames = 0x47800;
    g.Put<std::uint64_t>(kRedCtrl + addr::kAsResource, kRes);
    g.Put<std::uint64_t>(kRes + addr::kAsResourceInner, kR);
    g.Put<std::uint64_t>(kR + addr::kAsFile, kAsFileAt);
    g.Put<std::uint64_t>(kR + addr::kAsPartials, kNames);
    g.Put<std::uint32_t>(kAsFileAt + addr::kAsbCommandCount, commands);
    g.Put<std::int32_t>(kAsFileAt + addr::kAsbPartialCount, static_cast<std::int32_t>(partials.size()));
    constexpr std::uint32_t kPool = 0x400;
    g.Put<std::uint32_t>(kAsFileAt + addr::kAsbPool, kPool);
    std::int32_t offset = 0x10;
    for (std::size_t i = 0; i < partials.size(); ++i) {
        g.Put<std::int32_t>(kNames + 16 * i, offset);
        g.PutText(kAsFileAt + kPool + static_cast<std::uint64_t>(offset), partials[i]);
        offset += static_cast<std::int32_t>(partials[i].size()) + 1;
    }
    g.Map(kRedBlock, CoopPuppet::block::kSize);
}
}  // namespace

TEST_CASE("navi red: the partial's slot is found the game's way, and the game's own fairy file has no commands") {
    FakeGuest g;
    PutFairy(g, 40, {"Upper", "MaterialAnim"});
    CHECK(AsController(g, kRedFairy) == kRedCtrl);
    CHECK(PartialSlot(g, kRedCtrl, "MaterialAnim") == 1);
    CHECK(PartialSlot(g, kRedCtrl, "Upper") == 0);
    CHECK(PartialSlot(g, kRedCtrl, "Material") == -1);  // a whole name only
    CHECK(PartialSlot(g, 0, "MaterialAnim") == -1);
    FakeGuest dm;
    PutFairy(dm, 0, {"Upper", "MaterialAnim"});  // AS/Dm_Npc_Navi.root.asb: 0 commands
    CHECK(PartialSlot(dm, kRedCtrl, "MaterialAnim") == -2);
}

TEST_CASE("navi red: a heard start plays Mat_Status_Red on the fairy's MaterialAnim slot, and an end removes it") {
    FakeGuest g;
    PutFairy(g, 40, {"Upper", "MaterialAnim"}, 1);
    NaviRed red;
    CHECK_FALSE(NaviRedNext(red, g, kRedMain, kRedFairy, kRedBlock, 1000).has_value());  // nothing heard
    HeardNaviRed(red, false, 1000);
    auto c = NaviRedNext(red, g, kRedMain, kRedFairy, kRedBlock, 1000);
    REQUIRE(c.has_value());
    CHECK(c->function == kRedMain + CoopPuppet::addr::kPlayAs);
    const std::uint64_t at = kRedBlock + block::kNaviRedRequest;
    CHECK(c->x[0] == at);
    CHECK(g.Get<std::uint64_t>(at + 0x00) == kRedFairy);
    CHECK(g.TextAt(g.Get<std::uint64_t>(at + 0x08)) == "Mat_Status_Red");
    CHECK(g.Get<std::int32_t>(at + 0x10) == 1);
    CHECK(g.Get<float>(at + 0x14) == 1.0f);
    CHECK(g.Get<float>(at + 0x18) == -1.0f);
    CHECK(g.Get<float>(at + 0x1c) == -1.0f);
    CHECK(g.Get<std::uint8_t>(at + 0x20) == 1);
    CHECK(g.Get<std::uint64_t>(at + 0x28) == 0);
    NaviRedDropped(red);  // not made: asked again
    REQUIRE(NaviRedNext(red, g, kRedMain, kRedFairy, kRedBlock, 1010).has_value());
    NaviRedFinish(red);
    CHECK(red.shown);
    CHECK_FALSE(NaviRedNext(red, g, kRedMain, kRedFairy, kRedBlock, 1020).has_value());  // shown: nothing more
    HeardNaviRed(red, false, 3000);  // the sender's repeat keeps it
    CHECK_FALSE(NaviRedNext(red, g, kRedMain, kRedFairy, kRedBlock, 3000 + kNaviRedHoldMs - 1).has_value());
    HeardNaviRed(red, true, 4000);
    c = NaviRedNext(red, g, kRedMain, kRedFairy, kRedBlock, 4000);
    REQUIRE(c.has_value());
    CHECK(c->function == kRedMain + addr::kRemoveAs);
    CHECK(c->x[0] == kRedCtrl);
    CHECK(c->x[1] == 1);
    CHECK(c->x[2] == 3);  // b == 1: 3, as OneShotASRemove
    CHECK(c->s0 == -1.0f);
    NaviRedFinish(red);
    CHECK_FALSE(red.shown);
    CHECK_FALSE(NaviRedNext(red, g, kRedMain, kRedFairy, kRedBlock, 4010).has_value());
}

TEST_CASE("navi red: a new fairy plays it again, a lost end ends at kNaviRedHoldMs, the remove keeps the blend byte") {
    FakeGuest g;
    PutFairy(g, 40, {"Upper", "MaterialAnim"}, 0xff);
    constexpr std::uint64_t kOther = 0x60000;
    PutFairy(g, 40, {"Upper", "MaterialAnim"}, 0xff, kOther);  // a second fairy (made again), same controller
    NaviRed red;
    HeardNaviRed(red, false, 1000);
    REQUIRE(NaviRedNext(red, g, kRedMain, kRedFairy, kRedBlock, 1000).has_value());
    NaviRedFinish(red);
    CHECK(red.shown);
    // The fairy made again at another address: her AS has no red, so it is played on her.
    auto c = NaviRedNext(red, g, kRedMain, kOther, kRedBlock, 1100);
    REQUIRE(c.has_value());
    CHECK(c->function == kRedMain + CoopPuppet::addr::kPlayAs);
    CHECK(g.Get<std::uint64_t>(kRedBlock + block::kNaviRedRequest) == kOther);
    NaviRedFinish(red);
    // No fairy: nothing, and nothing shown.
    CHECK_FALSE(NaviRedNext(red, g, kRedMain, 0, kRedBlock, 1200).has_value());
    CHECK_FALSE(red.shown);
    // Her AS not readable (a fairy being made): nothing now, asked again later.
    FakeGuest empty;
    empty.Map(kRedBlock, CoopPuppet::block::kSize);
    CHECK_FALSE(NaviRedNext(red, empty, kRedMain, kRedFairy, kRedBlock, 1250).has_value());
    CHECK(red.unable == 0);
    c = NaviRedNext(red, g, kRedMain, kRedFairy, kRedBlock, 1300);
    REQUIRE(c.has_value());
    NaviRedFinish(red);
    // No start for kNaviRedHoldMs (the end was lost): removed, with w2 = (s8)b (here -1, as the game's own call).
    c = NaviRedNext(red, g, kRedMain, kRedFairy, kRedBlock, 1000 + kNaviRedHoldMs);
    REQUIRE(c.has_value());
    CHECK(c->function == kRedMain + addr::kRemoveAs);
    CHECK(c->x[2] == 0xffffffffu);
}

TEST_CASE("navi red: a fairy of the game's own file (no commands) is never asked") {
    FakeGuest g;
    PutFairy(g, 0, {"Upper", "MaterialAnim"});
    NaviRed red;
    HeardNaviRed(red, false, 1000);
    CHECK_FALSE(NaviRedNext(red, g, kRedMain, kRedFairy, kRedBlock, 1000).has_value());
    CHECK(red.unable == kRedFairy);
    CHECK_FALSE(NaviRedNext(red, g, kRedMain, kRedFairy, kRedBlock, 1100).has_value());
    CHECK_FALSE(red.shown);
}

TEST_CASE("navi red: its cells sit after the Navi's effect cells, inside the puppet's block") {
    CHECK(block::kNaviRedText == block::kNaviEnd);
    CHECK(block::kNaviRedRequest == block::kNaviRedText + 0x20);
    CHECK(block::kNaviRedEnd <= CoopPuppet::block::kSize);
}

// --- design-nayru-puppet: held Link effects (Nayru's Love) follow the body shown ---------------------------------

TEST_CASE("held effect: the sender repeats a key its user still plays every 2 s, never Din's Fire, end timing kept") {
    EffectEnds e;
    e.Started("NayruLove", 1000);
    CHECK(e.Refresh("NayruLove", 1000 + kRefreshAfterMs - 1).empty());
    CHECK(e.Refresh("NayruLove", 1000 + kRefreshAfterMs) == std::vector<std::string>{"NayruLove"});
    CHECK(e.Refresh("NayruLove", 1000 + kRefreshAfterMs + kRefreshEveryMs - 1).empty());  // once per 2 s
    CHECK(e.Refresh("NayruLove", 1000 + kRefreshAfterMs + kRefreshEveryMs) == std::vector<std::string>{"NayruLove"});
    CHECK(e.Refresh("Charge", 9000).empty());  // no longer in the list: nothing
    CHECK(e.Check("", 9000) == std::vector<std::string>{"NayruLove"});
    CHECK(e.Refresh("NayruLove", 20000).empty());  // ended: not repeated
    // A repeat does not move Check's end: started at 1000, repeated at 3000, gone at 3100 -> ended at once.
    EffectEnds f;
    f.Started("NayruLove", 1000);
    REQUIRE(f.Refresh("NayruLove", 3000).size() == 1);
    CHECK(f.Check("", 3100) == std::vector<std::string>{"NayruLove"});
    // Din's Fire (a stand-in actor, its own dome) is never repeated.
    EffectEnds d;
    d.Started("DinFire", 1000);
    CHECK(d.Refresh("DinFire", 10000).empty());
}

TEST_CASE("held effect: the module's tracker sends the repeat as a plain start of our Link's key, not a piece's") {
    Clean clean;
    FakeGuest g;
    constexpr std::uint64_t kOurEffects = 0x11000;
    SetOurEffectUser(kOurEffects);
    PutAsset(g, "NayruLove");
    REQUIRE(OnEmit(kOurEffects, kCell, g.AsRead()));
    CHECK(TakeCaughtEffects() == std::vector<EffectOut>{{"NayruLove", false, 0}});
    // (OnEmit stamps the steady clock: a far later 'now' is past every wait.)
    TrackOurEffects("NayruLove", ~std::uint64_t{0} / 2);
    CHECK(TakeCaughtEffects() == std::vector<EffectOut>{{"NayruLove", false, 0}});
    TrackOurEffects("NayruLove", ~std::uint64_t{0} / 2 + 1);  // not again so soon
    CHECK(TakeCaughtEffects().empty());
}

TEST_CASE("held effect: each key our Link's effects user plays is named once, and a held key's first repeat (owner5b U5)") {
    Clean clean;
    FakeGuest g;
    constexpr std::uint64_t kOurEffects = 0x11000;
    SetOurEffectUser(kOurEffects);
    PutAsset(g, "U5_HeldKey");  // a name no other test plays (the once-only set lives for the whole run)
    REQUIRE(OnEmit(kOurEffects, kCell, g.AsRead()));
    REQUIRE(OnEmit(kOurEffects, kCell, g.AsRead()));  // the second start: no second line
    TrackOurEffects("U5_HeldKey", ~std::uint64_t{0} / 2);
    TrackOurEffects("U5_HeldKey", ~std::uint64_t{0} / 2 + kRefreshEveryMs);  // a second repeat: no second line
    const auto lines = TakeProbeLines();
    REQUIRE(lines.size() == 2);
    CHECK(lines[0] == "coop: link effect: our Link's effects user plays 'U5_HeldKey' (first time; owner5b U5)");
    CHECK(lines[1] == "coop: link effect: held key 'U5_HeldKey' still played after 2 s: sent again every 2 s "
                      "(design-nayru-puppet; first repeat)");
    CHECK(TakeCaughtEffects().size() == 4);  // two starts, two repeats: sending is unchanged
}

TEST_CASE("held effect: a received repeat renews the started key's life (34 s with repeats is never stopped)") {
    FakeGuest g = Puppet();
    Player p = EffectPlayer();
    Budget b;
    const auto say = [](const std::string&) {};
    const auto playing = [] { return std::string("NayruLove"); };
    p.actor = kActor;  // (this body: Next keeps the assets)
    p.user = kUser;
    p.assets["NayruLove"] = 0xa1;
    HeardStart(p, "NayruLove", 1000);
    auto c = Next(p, b, g, kMain, kActor, kUser, kBlock, 1000, [] { return std::string(); }, "P2", say, false);
    REQUIRE(c);
    CHECK(c->function == kMain + addr::kEmit);
    Finish(p, 1, g, kBlock, "P2", say, false);
    Player q = p;  // the same start, no repeats
    for (std::uint64_t t = 3000; t <= 35000; t += kRefreshEveryMs) {
        HeardStart(p, "NayruLove", t);
        CHECK(p.started[0].at_ms == t);
        // Still played on the puppet: not started twice, not stopped.
        CHECK_FALSE(Next(p, b, g, kMain, kActor, kUser, kBlock, t, playing, "P2", say, false));
    }
    CHECK(p.started[0].name == "NayruLove");
    c = Next(q, b, g, kMain, kActor, kUser, kBlock, 1000 + kEffectLongestMs, playing, "P2", say, false);
    REQUIRE(c);  // without repeats: stopped at 30 s
    CHECK(c->function == kMain + CoopPuppetSound::addr::kKill);
}

TEST_CASE("held effect: a received start of a key that no longer plays starts it again (no one-shot is lost)") {
    FakeGuest g = Puppet();
    Player p = EffectPlayer();
    Budget b;
    const auto say = [](const std::string&) {};
    const auto none = [] { return std::string(); };
    p.actor = kActor;
    p.user = kUser;
    p.assets["Slash"] = 0xa2;
    HeardStart(p, "Slash", 1000);
    REQUIRE(Next(p, b, g, kMain, kActor, kUser, kBlock, 1000, none, "P2", say, false));
    Finish(p, 1, g, kBlock, "P2", say, false);
    HeardStart(p, "Slash", 1100);  // the sender's game started it again; the puppet's has ended
    auto c = Next(p, b, g, kMain, kActor, kUser, kBlock, 1100, none, "P2", say, false);
    REQUIRE(c);
    CHECK(c->function == kMain + CoopPuppetSound::addr::kKill);  // its old handle, then the emit
    Finish(p, 0, g, kBlock, "P2", say, false);
    c = Next(p, b, g, kMain, kActor, kUser, kBlock, 1100, none, "P2", say, false);
    REQUIRE(c);
    CHECK(c->function == kMain + addr::kEmit);
}

TEST_CASE("held effect: StopAll on a hidden body gives one kill per started key, then none, and drops the queue") {
    FakeGuest g = Puppet();
    Player p = EffectPlayer();
    Budget b;
    const auto say = [](const std::string&) {};
    const auto none = [] { return std::string(); };
    p.actor = kActor;
    p.user = kUser;
    p.assets["NayruLove"] = 0xa1;
    p.assets["Charge"] = 0xa3;
    p.heard.Push("NayruLove", 1000);
    p.heard.Push("Charge", 1000);
    for (int i = 0; i < 2; ++i) {
        REQUIRE(Next(p, b, g, kMain, kActor, kUser, kBlock, 1000, none, "P2", say, false));
        Finish(p, 1, g, kBlock, "P2", say, false);
    }
    p.heard.Push("Late", 1001);
    for (int i = 0; i < 2; ++i) {
        auto c = StopAll(p, kMain, kBlock);
        REQUIRE(c);
        CHECK(c->function == kMain + CoopPuppetSound::addr::kKill);
        CHECK_FALSE(StopAll(p, kMain, kBlock));  // a call waits
        Finish(p, 0, g, kBlock, "P2", say, false);
    }
    CHECK_FALSE(StopAll(p, kMain, kBlock));
    CHECK(p.heard.Empty());
    CHECK(std::all_of(p.started.begin(), p.started.end(), [](const auto& s) { return s.name.empty(); }));
}

TEST_CASE("held effect: a repeat keeps the first start, an end removes it, a player who left is forgotten") {
    NoteEffect(6, "NayruLove", false, 1000);
    NoteEffect(6, "NayruLove", false, 3000);
    auto now = Casting(6, 3000);
    REQUIRE(now.size() == 1);
    CHECK(now[0].since_ms == 1000);
    CHECK(now[0].at_ms == 3000);
    CHECK(Casting(6, 3000 + kEffectLongestMs - 1).size() == 1);  // the repeat keeps it past 30 s from the first
    NoteEffect(6, "NayruLove", true, 4000);
    CHECK(Casting(6, 4000).empty());
    NoteEffect(6, "NayruLove", false, 5000);
    NoteEffect(6, "Charge", false, 5000);
    ForgetPlayer(6);
    CHECK(Casting(6, 5000).empty());
    ForgetPlayer(0);   // no player: nothing
    ForgetPlayer(17);
}

TEST_CASE("held effect: the carry skips young keys, Din's Fire, and keys started, being started or missing") {
    Player p = EffectPlayer();
    const std::vector<Cast> held{{"NayruLove", 2000, 1000}, {"DinFire", 2000, 0},   {"Young", 2000, 1500},
                                 {"Started", 2000, 0},      {"Missing", 2000, 0},   {"Busy", 2000, 0}};
    p.started[0] = {"Started", 100};
    p.assets["Missing"] = 0;  // not in this body's user
    p.found = true;
    p.name = "Busy";
    CHECK(CarryNames(p, held, 2000) == std::vector<std::string>{"NayruLove"});
    Carry(p, held, 2000);
    CHECK(p.heard.Size() == 1);
    Carry(p, held, 2400);  // waiting in the queue: not pushed again ("Young" is still under 1 s)
    CHECK(p.heard.Size() == 1);
    CHECK(CarryNames(p, held, 2000 + kCarryAfterMs) == std::vector<std::string>{"NayruLove", "Young"});  // (dropped: again)
}

TEST_CASE("held effect: a body swap with no key arriving carries the held key to the new body that frame") {
    FakeGuest g = Puppet();
    Budget b;
    const auto say = [](const std::string&) {};
    const auto none = [] { return std::string(); };
    Player real = EffectPlayer();   // slot n: the real Player
    Player donor = EffectPlayer();  // slot kDonorBase + n: their look donor
    real.actor = kActor;
    real.user = kUser;
    donor.actor = kActor + 0x1000;
    donor.user = kUser;
    real.assets["NayruLove"] = 0xa1;
    donor.assets["NayruLove"] = 0xb1;
    NoteEffect(3, "NayruLove", false, 1000);
    CoopPuppet::Target t;
    t.number = 3;
    t.effects_heard = true;
    // Frame 1 (2000): the real Player is shown: the held key starts there.
    REQUIRE(CoopPuppet::HeldEffectsSlot(t, true) == 3);
    Carry(real, Casting(3, 2000), 2000);
    REQUIRE(Next(real, b, g, kMain, kActor, kUser, kBlock, 2000, none, "P3", say, false));
    Finish(real, 1, g, kBlock, "P3", say, false);
    CHECK(real.started[0].name == "NayruLove");
    // Frame 2 (2016): they roll, the donor stands in. No key arrives this frame.
    REQUIRE(CoopPuppet::HeldEffectsSlot(t, false) == CoopPuppet::kDonorBase + 3);
    Carry(donor, Casting(3, 2016), 2016);
    auto c = Next(donor, b, g, kMain, kActor + 0x1000, kUser, kBlock, 2016, none, "P67", say, false);
    REQUIRE(c);
    CHECK(c->function == kMain + addr::kEmit);  // on the donor, that frame
    c = StopAll(real, kMain, kBlock);           // the real Player is hidden now
    REQUIRE(c);
    CHECK(c->function == kMain + CoopPuppetSound::addr::kKill);
    // Not heard (hidden, or out of hearing): no body gets it.
    t.effects_heard = false;
    CHECK(CoopPuppet::HeldEffectsSlot(t, true) == 0);
    CHECK(CoopPuppet::HeldEffectsSlot(t, false) == 0);
    ForgetPlayer(3);
}

TEST_CASE("held effect: a started held key its body no longer plays is forgotten, so the carry starts it again") {
    Player p = EffectPlayer();
    const std::vector<Cast> held{{"NayruLove", 2000, 1000}};
    p.started[0] = {"NayruLove", 1000};
    p.started[1] = {"Slash", 1000};  // not held: left alone
    CHECK(HeldCheckDue(p, 1000));
    ForgetStopped(p, held, "NayruLove", 1000);  // still plays
    CHECK(p.started[0].name == "NayruLove");
    CHECK_FALSE(HeldCheckDue(p, 1000 + kHeldCheckMs - 1));
    ForgetStopped(p, held, "", 2000);
    CHECK(p.started[0].name.empty());
    CHECK(p.started[1].name == "Slash");
    CHECK(CarryNames(p, held, 2000) == std::vector<std::string>{"NayruLove"});
}

// --- Form sounds (design-form-sound phase 1) ---

TEST_CASE("form sound: our Link's sound, effect and piece users are muted, our Navi's and others' are not") {
    Clean clean;
    CHECK_FALSE(MuteOurLink(kOurUser, "Pl_Voice_Jump"));  // no user known yet
    CHECK_FALSE(MuteOurLink(0, "Pl_Voice_Jump"));
    SetOurUser(kOurUser);
    SetOurEffectUser(kOurUser + 0x100);
    std::array<std::uint64_t, kPieces> pieces{};
    pieces[2] = kOurUser + 0x200;
    SetOurPieceEffectUsers(pieces);
    SetOurNaviEffectUser(kOurUser + 0x300);
    CHECK(MuteOurLink(kOurUser, "FootStep"));
    CHECK(MuteOurLink(kOurUser, "Jump"));
    CHECK(MuteOurLink(kOurUser + 0x100, "FootEffect"));
    CHECK(MuteOurLink(kOurUser + 0x200, "Blur_Default"));
    CHECK_FALSE(MuteOurLink(kOurUser + 0x300, "LockOn_St"));  // her keys stay (review-0140-d-2 B2)
    CHECK_FALSE(MuteOurLink(kOurUser + 0x400, "Walk"));       // the form body's / any other actor's
    CHECK_FALSE(MuteOurLink(0, "FootStep"));
    // The player's own system sounds stay on our sound user (row 163).
    CHECK_FALSE(MuteOurLink(kOurUser, "HeartAlert"));
    CHECK_FALSE(MuteOurLink(kOurUser, "HeartReduce"));
    CHECK_FALSE(MuteOurLink(kOurUser, "GlassTruth_On"));
}

TEST_CASE("form sound: an answered emit is counted and never caught, OwnOnly goes on to the catcher") {
    Clean clean;
    FakeGuest g;
    SetOurUser(kOurUser);
    SetFormBody(0x50000, "Enemy_Wolfos");  // a form begins: the count is from 0
    PutAsset(g, "Pl_Voice_Jump");
    CHECK(AnswerFormEmit(kOurUser, kCell, g.AsRead()));
    CHECK(FormEmitsAnswered() == 1);
    PutAsset(g, "HeartAlert");
    CHECK_FALSE(AnswerFormEmit(kOurUser, kCell, g.AsRead()));  // the wrap then hands it to OnEmit as today
    CHECK_FALSE(OnEmit(kOurUser, kCell, g.AsRead()));         // OwnOnly: kept by nobody, played by the game
    CHECK_FALSE(AnswerFormEmit(0x50000, kCell, g.AsRead()));  // the form body's own: the game runs it
    CHECK(TakeCaught().empty());
    CHECK(FormEmitsAnswered() == 1);
    // The form ends: one line with the count, then from 0 again.
    TakeFormLines();
    SetFormBody(0, {});
    const auto lines = TakeFormLines();
    REQUIRE(lines.size() == 1);
    CHECK(lines[0] == "coop: form sound: our Link muted (1 emits answered this form)");
    CHECK(FormEmitsAnswered() == 0);
}

TEST_CASE("form sound: our body's and the copies' emits are logged per key, first and every kFormLogEvery-th") {
    Clean clean;
    FakeGuest g;
    PutAsset(g, "Walk");
    OnFormEmit(0x50000, kCell, g.AsRead());  // no form around: nothing
    CHECK(TakeFormLines().empty());
    SetFormBody(0x50000, "Enemy_Wolfos");
    SetFormCopies({{0x60000, "P2's Enemy_Moblin"}, {0, "P3's Enemy_Stalfos"}});
    for (std::uint64_t i = 0; i < kFormLogEvery; ++i) {
        OnFormEmit(0x50000, kCell, g.AsRead());
    }
    PutAsset(g, "Run_St");
    OnFormEmit(0x60000, kCell, g.AsRead());
    OnFormEmit(0x70000, kCell, g.AsRead());  // not a form user
    const auto lines = TakeFormLines();
    REQUIRE(lines.size() == 3);
    CHECK(lines[0] == "coop: form sound: our Enemy_Wolfos body emitted 'Walk' (1)");
    CHECK(lines[1] == "coop: form sound: our Enemy_Wolfos body emitted 'Walk' (200)");
    CHECK(lines[2] == "coop: form sound: P2's Enemy_Moblin copy emitted 'Run_St' (1)");
    // The same copy next frame keeps its count; a copy that goes is forgotten, and made again counts from 1.
    SetFormCopies({{0x60000, "P2's Enemy_Moblin"}});
    OnFormEmit(0x60000, kCell, g.AsRead());
    CHECK(TakeFormLines().empty());
    SetFormCopies({});
    OnFormEmit(0x60000, kCell, g.AsRead());
    CHECK(TakeFormLines().empty());
    SetFormCopies({{0x60000, "P2's Enemy_Moblin"}});
    OnFormEmit(0x60000, kCell, g.AsRead());
    CHECK(TakeFormLines() == std::vector<std::string>{"coop: form sound: P2's Enemy_Moblin copy emitted 'Run_St' (1)"});
    // The body goes (SetFormBody(0)): its user is never compared again.
    SetFormBody(0, {});
    TakeFormLines();
    PutAsset(g, "Walk");
    OnFormEmit(0x50000, kCell, g.AsRead());
    CHECK(TakeFormLines().empty());
}

TEST_CASE("form sound: an actor's sound user is read through its parts and xlink") {
    FakeGuest g;
    namespace sa = CoopPuppetSound::addr;
    constexpr std::uint64_t kActor = 0x30000, kParts = 0x31000, kXLink = 0x32000;
    CHECK(SoundUserOf(kActor, g.AsRead()) == 0);  // unreadable
    g.Put<std::uint64_t>(kActor + sa::kActorParts, kParts);
    g.Put<std::uint64_t>(kParts + sa::kPartsXLink, kXLink);
    g.Put<std::uint64_t>(kXLink + sa::kXLinkSoundUser, 0x50000);
    CHECK(SoundUserOf(kActor, g.AsRead()) == 0x50000);
    CHECK(SoundUserOf(0, g.AsRead()) == 0);
}

TEST_CASE("link effect: owner5c U2: each receiver outcome is said once, ungated, and a refused key is looked for again") {
    FakeGuest g = Puppet();
    Player p = EffectPlayer();
    p.user_name = "Player";
    Budget b;
    std::vector<std::string> said;
    const auto say = [&said](const std::string& s) { said.push_back(s); };
    const auto none = [] { return std::string(); };
    p.heard.Push("NayruLove", 1000);
    REQUIRE(Next(p, b, g, kMain, kActor, kUser, kBlock, 1000, none, "P2 on P66", say, false));
    Finish(p, 0, g, kBlock, "P66", say, false);  // the search found nothing (debug off)
    REQUIRE(said.size() == 1);
    CHECK(said[0] == "link effect: 'NayruLove' of P2 on P66 not started (not in this body's effect user; looked for "
                     "again in 5 s), effect user 0x50000 'Player' (owner5c U2; once per key)");
    // Within kMissingRetryMs: neither started from the queue nor carried.
    p.heard.Push("NayruLove", 2000);
    CHECK_FALSE(Next(p, b, g, kMain, kActor, kUser, kBlock, 2000, none, "P2 on P66", say, false));
    CHECK(CarryNames(p, {Cast{"NayruLove", 2000, 500}}, 2000).empty());
    // After it: carried and looked for again (before owner5c a refused key stayed muted on that body for good).
    CHECK(CarryNames(p, {Cast{"NayruLove", 6000, 500}}, 6000) == std::vector<std::string>{"NayruLove"});
    p.heard.Push("NayruLove", 6000);
    auto c = Next(p, b, g, kMain, kActor, kUser, kBlock, 6000, none, "P2 on P66", say, false);
    REQUIRE(c);
    CHECK(c->function == kMain + addr::kSearchAsset);
    Finish(p, 0, g, kBlock, "P66", say, false);  // refused again: not said twice
    CHECK(said.size() == 1);
    p.heard.Push("NayruLove", 11000);
    c = Next(p, b, g, kMain, kActor, kUser, kBlock, 11000, none, "P2 on P66", say, false);
    REQUIRE(c);
    CHECK(c->function == kMain + addr::kSearchAsset);
    g.Put<std::uint64_t>(kBlock + block::kEffectAsset, 0xa11);
    Finish(p, 1, g, kBlock, "P66", say, false);  // found this time
    CHECK(p.missing_ms.empty());
    c = Next(p, b, g, kMain, kActor, kUser, kBlock, 11001, none, "P2 on P66", say, false);
    REQUIRE(c);
    CHECK(c->function == kMain + addr::kEmit);
    Finish(p, 1, g, kBlock, "P66", say, false);
    REQUIRE(said.size() == 2);
    CHECK(said[1] == "link effect: 'NayruLove' of P2 on P66 started (the game's emit returned 0x1), effect user 0x50000 "
                     "'Player' (owner5c U2; once per key)");
}

TEST_CASE("link effect: owner5c U2: no effect user is said per key, and sounds and pieces say no outcome lines") {
    FakeGuest g = Puppet();
    Player p = EffectPlayer();
    Budget b;
    std::vector<std::string> said;
    const auto say = [&said](const std::string& s) { said.push_back(s); };
    const auto none = [] { return std::string(); };
    p.heard.Push("NayruLove", 1000);
    CHECK_FALSE(Next(p, b, g, kMain, kActor, 0, kBlock, 1000, none, "P2 on P2", say, false));
    REQUIRE(said.size() == 2);
    CHECK(said[0] == "link effect: 'NayruLove' of P2 on P2 not started (no effect user on this body), effect user 0x0 '' "
                     "(owner5c U2; once per key)");
    Player s;      // a sound Player
    Player piece = PieceEffectPlayer();
    said.clear();
    for (Player* q : {&s, &piece}) {
        q->heard.Push("Missing", 1000);
        REQUIRE(Next(*q, b, g, kMain, kActor, kUser, kBlock, 1000, none, "P2", say, false));
        Finish(*q, 0, g, kBlock, "P2", say, false);
    }
    CHECK(said.empty());
}

TEST_CASE("link effect: owner5c U2 round 2: each refusal reason is its own line, and a body made again says them again") {
    FakeGuest bad = Puppet();
    bad.Put<std::uint64_t>(kUser + addr::kUserResource, 0);  // no asset accessor
    FakeGuest g = Puppet();
    Player p = EffectPlayer();
    p.user_name = "Player";
    std::vector<std::string> said;
    const auto say = [&said](const std::string& s) { said.push_back(s); };
    const auto none = [] { return std::string(); };
    Budget b1;
    p.heard.Push("NayruLove", 1000);
    CHECK_FALSE(Next(p, b1, bad, kMain, kActor, kUser, kBlock, 1000, none, "P2 on P66", say, false));
    REQUIRE(said.size() == 1);
    CHECK(said[0].find("not started (its effect user has no asset accessor)") != std::string::npos);
    Budget b2;
    p.heard.Push("NayruLove", 1100);
    REQUIRE(Next(p, b2, g, kMain, kActor, kUser, kBlock, 1100, none, "P2 on P66", say, false));
    Finish(p, 0, g, kBlock, "P66", say, false);  // a second, other reason: said too (round 1 kept only the first)
    REQUIRE(said.size() == 2);
    CHECK(said[1].find("not started (not in this body's effect user; looked for again in 5 s)") != std::string::npos);
    // Made again at the same address (a scene load): the assets, started names and lines start over.
    MadeAgain(p);
    Budget b3;
    p.heard.Push("NayruLove", 1200);
    auto c = Next(p, b3, g, kMain, kActor, kUser, kBlock, 1200, none, "P2 on P66", say, false);
    REQUIRE(c);
    CHECK(c->function == kMain + addr::kSearchAsset);  // looked for at once, no 5 s wait from the old body
    Finish(p, 0, g, kBlock, "P66", say, false);
    REQUIRE(said.size() == 3);
    CHECK(said[2] == said[1]);
}

TEST_CASE("link effect: owner5c U2 round 3: a body made again forgets its held piece's assets and started keys too") {
    FakeGuest g = Puppet();
    std::vector<std::string> said;
    const auto say = [&said](const std::string& s) { said.push_back(s); };
    const auto none = [] { return std::string(); };
    Player p = PieceEffectPlayer();
    p.piece = p.want = 1;  // the sword
    Budget b;
    p.heard.Push("SwordTrail", 1000);
    REQUIRE(Next(p, b, g, kMain, kActor, kUser, kBlock, 1000, none, "P2 on P66", say, false));
    g.Put<std::uint64_t>(kBlock + p.cells.asset, 0xa11);
    Finish(p, 1, g, kBlock, "P66", say, false);  // found: cached for this piece
    auto c = Next(p, b, g, kMain, kActor, kUser, kBlock, 1001, none, "P2 on P66", say, false);
    REQUIRE(c);
    CHECK(c->function == kMain + addr::kEmit);  // the cached asset is emitted
    Finish(p, 1, g, kBlock, "P66", say, false);
    const auto any_started = [&p] {
        return std::any_of(p.started.begin(), p.started.end(), [](const auto& s) { return !s.name.empty(); });
    };
    CHECK(any_started());
    // Made again at the same piece and user addresses: the old piece's asset is not emitted, it is looked for again.
    MadeAgain(p);
    CHECK(p.piece == 1);  // which piece it holds stays (Leave does not depend on it)
    CHECK(p.want == 1);
    Budget b2;
    p.heard.Push("SwordTrail", 1200);
    c = Next(p, b2, g, kMain, kActor, kUser, kBlock, 1200, none, "P2 on P66", say, false);
    REQUIRE(c);
    CHECK(c->function == kMain + addr::kSearchAsset);
    CHECK_FALSE(any_started());
}

TEST_CASE("link effect: owner5c U2 round 2: 2 s after a start the body says whether its effect user plays the key") {
    FakeGuest g = Puppet();
    std::vector<std::string> said;
    const auto say = [&said](const std::string& s) { said.push_back(s); };
    std::string playing;
    const auto list = [&playing] { return playing; };
    for (const bool plays : {true, false}) {
        Player p = EffectPlayer();
        Budget b;
        said.clear();
        p.heard.Push("NayruLove", 1000);
        REQUIRE(Next(p, b, g, kMain, kActor, kUser, kBlock, 1000, list, "P2 on P66", say, false));
        g.Put<std::uint64_t>(kBlock + block::kEffectAsset, 0xa11);
        Finish(p, 1, g, kBlock, "P66", say, false);
        auto c = Next(p, b, g, kMain, kActor, kUser, kBlock, 1001, list, "P2 on P66", say, false);
        REQUIRE(c);
        CHECK(c->function == kMain + addr::kEmit);
        Finish(p, 1, g, kBlock, "P66", say, false);
        REQUIRE(said.size() == 1);
        CHECK(Next(p, b, g, kMain, kActor, kUser, kBlock, 2000, list, "P2 on P66", say, false) == std::nullopt);
        CHECK(said.size() == 1);  // not yet due
        playing = plays ? "Other, NayruLove" : "Other";
        CHECK_FALSE(Next(p, b, g, kMain, kActor, kUser, kBlock, 3001, list, "P2 on P66", say, false));
        REQUIRE(said.size() == 2);
        CHECK(said[1].find(plays ? "'NayruLove' of P2 on P66 started and playing 2 s later"
                                 : "'NayruLove' of P2 on P66 started but not playing 2 s later (the emit made no effect)") !=
              std::string::npos);
        CHECK(p.verify_ms.empty());
        CHECK_FALSE(Next(p, b, g, kMain, kActor, kUser, kBlock, 9000, list, "P2 on P66", say, false));
        CHECK(said.size() == 2);  // once
        playing.clear();
    }
}

namespace {
// fix-owner6-nayru: a body with an xlink whose first property table holds kNayruTimeProp at `index`.
constexpr std::uint64_t kNActor = 0x40000, kNHolder = 0x41000, kNXLink = 0x42000, kNTable = 0x43000,
                        kNEntries = 0x44000, kNUser = 0x46000, kNValues = 0x47000;
void PutNayruBody(FakeGuest& g, std::int32_t index) {
    g.Put<std::uint64_t>(kNActor + 0x270, kNHolder);
    g.Put<std::uint64_t>(kNHolder + 0x68, kNXLink);
    g.Put<std::uint64_t>(kNXLink + 0x60, kNTable);
    g.Put<std::uint64_t>(kNXLink + 0x68, 0);
    g.Put<std::int32_t>(kNTable + 0x18, index + 1);
    g.Put<std::uint64_t>(kNTable + 0x20, kNEntries);
    for (std::int32_t i = 0; i <= index; ++i) {
        const std::uint64_t entry = 0x45000 + 0x100u * static_cast<std::uint64_t>(i);
        const std::string name = i == index ? std::string(kNayruTimeProp) : "other" + std::to_string(i);
        g.Put<std::uint64_t>(kNEntries + 8u * static_cast<std::uint64_t>(i), entry);
        g.Put<std::uint64_t>(entry + 0x8, entry + 0x20);
        g.Put<std::int32_t>(entry + 0x10, static_cast<std::int32_t>(name.size() + 1));
        g.PutText(entry + 0x20, name);
    }
    g.Put<std::uint64_t>(kNUser + addr::kUserFloats, kNValues);
    g.Put<std::uint64_t>(kNUser + addr::kUserDirty, 0);
    g.Put<std::uint64_t>(kNUser + addr::kUserDirty + 8, 0);
    g.Map(kNValues, 0x400);
}
}  // namespace

TEST_CASE("link effect: fix-owner6-nayru: the time left is from the held key's first start, -1 without one") {
    CHECK(NayruTimeLeft({}, 5000) == kNayruOff);
    CHECK(NayruTimeLeft({Cast{"DinFire", 1000, 1000}}, 5000) == kNayruOff);
    CHECK(NayruTimeLeft({Cast{"NayruLove", 9000, 1000}}, 5000) == doctest::Approx(30.0f));  // since_ms, not at_ms
    CHECK(NayruTimeLeft({Cast{"NayruLove", 99000, 1000}}, 99000) == doctest::Approx(kNayruLeastLeft));
}

TEST_CASE("link effect: fix-owner6-nayru: the write sets the value and its dirty bit in word 0 or 1, nothing when equal") {
    FakeGuest g;
    PutNayruBody(g, 0);
    CHECK(WriteUserFloat(g, kNUser, 5, 12.5f));
    CHECK(g.Get<float>(kNValues + 20) == 12.5f);
    CHECK(g.Get<std::uint64_t>(kNUser + addr::kUserDirty) == (1ull << 5));
    g.Put<std::uint64_t>(kNUser + addr::kUserDirty, 0);
    CHECK_FALSE(WriteUserFloat(g, kNUser, 5, 12.5f));  // it holds it: no write, no dirty bit
    CHECK(g.Get<std::uint64_t>(kNUser + addr::kUserDirty) == 0);
    CHECK(WriteUserFloat(g, kNUser, 100, -1.0f));  // 100: word 1, bit 36 (the upper half)
    CHECK(g.Get<float>(kNValues + 400) == -1.0f);
    CHECK(g.Get<std::uint64_t>(kNUser + addr::kUserDirty + 8) == (1ull << 36));
    CHECK_FALSE(WriteUserFloat(g, 0, 5, 1.0f));
    CHECK_FALSE(WriteUserFloat(g, kNUser, -1, 1.0f));
}

TEST_CASE("link effect: fix-owner6-nayru: the body is fed while the key is held, -1 once after, and says the read-back") {
    FakeGuest g;
    PutNayruBody(g, 3);
    std::vector<std::string> said;
    const auto say = [&said](const std::string& s) { said.push_back(s); };
    NayruFeed f;
    FeedNayru(f, g, kNActor, kNUser, {}, 1000, "P2 on P66", say);  // never cast: nothing written
    CHECK(g.Get<std::uint64_t>(kNUser + addr::kUserDirty) == 0);
    CHECK(f.index == 3);
    const std::vector<Cast> held{Cast{"NayruLove", 1000, 1000}};
    FeedNayru(f, g, kNActor, kNUser, held, 2000, "P2 on P66", say);
    CHECK(g.Get<float>(kNValues + 12) == doctest::Approx(33.0f));
    CHECK(g.Get<std::uint64_t>(kNUser + addr::kUserDirty) == (1ull << 3));
    REQUIRE(said.size() == 1);
    g.Put<float>(kNValues + 12, -1.0f);  // the body's own Player code wrote over it
    FeedNayru(f, g, kNActor, kNUser, held, 4500, "P2 on P66", say);
    REQUIRE(said.size() == 2);
    CHECK(said[1].find("overwritten") != std::string::npos);
    CHECK(g.Get<float>(kNValues + 12) == doctest::Approx(30.5f));  // fed again
    FeedNayru(f, g, kNActor, kNUser, held, 9000, "P2 on P66", say);
    CHECK(said.size() == 2);  // the read-back is said once per body
    FeedNayru(f, g, kNActor, kNUser, {}, 10000, "P2 on P66", say);  // ended: -1 once
    CHECK(g.Get<float>(kNValues + 12) == kNayruOff);
    g.Put<float>(kNValues + 12, 7.0f);
    FeedNayru(f, g, kNActor, kNUser, {}, 11000, "P2 on P66", say);  // not ours any more: left alone
    CHECK(g.Get<float>(kNValues + 12) == 7.0f);
}

namespace {
constexpr std::uint64_t kTBase = 0x7100000000;
constexpr std::uint64_t kTActor = 0x640000000;
constexpr std::uint64_t kTParts = 0x641000000;
constexpr std::uint64_t kTPart = 0x642000000;
void PutPlayerBody(FakeGuest& g, float frames) {
    g.Put<std::uint64_t>(kTActor + addr::kBodyParts, kTParts);
    g.Put<std::uint64_t>(kTParts + addr::kBodyPlayerPart, kTPart);
    g.Put<float>(kTPart + addr::kNayruTimer, frames);
}
}  // namespace

TEST_CASE("link effect: fix-owner6-nayru-3: a real Player body gets the game's start, its own countdown, the game's stop") {
    FakeGuest g;
    PutPlayerBody(g, 0.0f);
    std::vector<std::string> said;
    const auto say = [&said](const std::string& s) { said.push_back(s); };
    NayruTimer t;
    CHECK_FALSE(NayruTimerNext(t, g, kTBase, kTActor, {}, 1000, "P2 on P1", say));  // never cast: nothing
    const std::vector<Cast> held{Cast{"NayruLove", 1000, 1000}};
    auto c = NayruTimerNext(t, g, kTBase, kTActor, held, 1100, "P2 on P1", say);
    REQUIRE(c);
    CHECK(c->function == kTBase + addr::kNayruStart);
    CHECK(c->x[0] == kTPart);  // the Player part, as the game's caller gives it
    CHECK_FALSE(NayruTimerNext(t, g, kTBase, kTActor, held, 1110, "P2 on P1", say));  // waits for its Finish
    NayruTimerFinish(t);
    CHECK(t.on);
    g.Put<float>(kTPart + addr::kNayruTimer, 34.0f * 60.0f - 6.0f);  // the game's start, then its own countdown
    CHECK_FALSE(NayruTimerNext(t, g, kTBase, kTActor, held, 1200, "P2 on P1", say));
    CHECK(g.Get<float>(kTPart + addr::kNayruTimer) == doctest::Approx(34.0f * 60.0f - 6.0f));  // left to the game
    // Far off (a key heard late, a countdown that did not run): set to the time left, in frames.
    g.Put<float>(kTPart + addr::kNayruTimer, 34.0f * 60.0f);
    CHECK_FALSE(NayruTimerNext(t, g, kTBase, kTActor, held, 11000, "P2 on P1", say));
    CHECK(g.Get<float>(kTPart + addr::kNayruTimer) == doctest::Approx(24.0f * 60.0f));
    // The end: the game's stop once.
    c = NayruTimerNext(t, g, kTBase, kTActor, {}, 12000, "P2 on P1", say);
    REQUIRE(c);
    CHECK(c->function == kTBase + addr::kNayruStop);
    CHECK(c->x[0] == kTPart);
    NayruTimerFinish(t);
    CHECK_FALSE(t.on);
    g.Put<float>(kTPart + addr::kNayruTimer, 0.0f);  // what the stop does
    CHECK_FALSE(NayruTimerNext(t, g, kTBase, kTActor, {}, 12100, "P2 on P1", say));
    CHECK(said.size() == 2);
}

TEST_CASE("link effect: fix-owner6-nayru-3: a call not made is asked again, a new body starts over") {
    FakeGuest g;
    PutPlayerBody(g, 0.0f);
    NayruTimer t;
    const std::vector<Cast> held{Cast{"NayruLove", 1000, 1000}};
    REQUIRE(NayruTimerNext(t, g, kTBase, kTActor, held, 1100, "P2 on P1", nullptr));
    NayruTimerDropped(t);
    CHECK_FALSE(t.on);
    auto c = NayruTimerNext(t, g, kTBase, kTActor, held, 1133, "P2 on P1", nullptr);
    REQUIRE(c);
    CHECK(c->function == kTBase + addr::kNayruStart);
    NayruTimerFinish(t);
    // Made again (scene change, remade body): another Player part, nothing of ours on it: started there again.
    g.Put<std::uint64_t>(kTParts + addr::kBodyPlayerPart, kTPart + 0x10000);
    g.Put<float>(kTPart + 0x10000 + addr::kNayruTimer, 0.0f);
    c = NayruTimerNext(t, g, kTBase, kTActor, held, 2000, "P2 on P1", nullptr);
    REQUIRE(c);
    CHECK(c->function == kTBase + addr::kNayruStart);
    CHECK(c->x[0] == kTPart + 0x10000);
    // Not a Player (no part) or no game: nothing.
    NayruTimer none;
    g.Put<std::uint64_t>(kTParts + addr::kBodyPlayerPart, 0);
    CHECK_FALSE(NayruTimerNext(none, g, kTBase, kTActor, held, 2000, "P2 on P1", nullptr));
    CHECK_FALSE(NayruTimerNext(none, g, 0, kTActor, held, 2000, "P2 on P1", nullptr));
}

TEST_CASE("link effect: fix-owner6-nayru-3: a timer they did not cast (our own spell's PlayerStatus value) is stopped") {
    FakeGuest g;
    PutPlayerBody(g, 900.0f);  // a Player made while our Link's spell ran starts from it (main+0x2e72038)
    NayruTimer t;
    auto c = NayruTimerNext(t, g, kTBase, kTActor, {}, 5000, "P2 on P1", nullptr);
    REQUIRE(c);
    CHECK(c->function == kTBase + addr::kNayruStop);
    NayruTimerFinish(t);
    CHECK_FALSE(NayruTimerNext(t, g, kTBase, kTActor, {}, 5100, "P2 on P1", nullptr));  // not more often than 1 s
    c = NayruTimerNext(t, g, kTBase, kTActor, {}, 5000 + kNayruStopRetryMs, "P2 on P1", nullptr);
    REQUIRE(c);  // still running a second later: stopped again
    NayruTimerFinish(t);
    g.Put<float>(kTPart + addr::kNayruTimer, 0.0f);
    CHECK_FALSE(NayruTimerNext(t, g, kTBase, kTActor, {}, 9000, "P2 on P1", nullptr));
}

TEST_CASE("link effect: fix-owner6-nayru-4: our Link made again with another player's Nayru time gets the game's stop once") {
    FakeGuest g;
    PutPlayerBody(g, 0.0f);  // our Link (kTActor here), not casting
    std::vector<std::string> said;
    const auto say = [&said](const std::string& s) { said.push_back(s); };
    OurNayru our;
    CHECK_FALSE(OurNayruNext(our, g, kTBase, kTActor, false, say));  // first Link seen: nothing
    CHECK_FALSE(OurNayruNext(our, g, kTBase, kTActor, true, say));   // a remote body's timer runs (start on it)
    CHECK_FALSE(OurNayruNext(our, g, kTBase, 0, true, say));         // a door / load: no Link for a while
    // Made again: another part, which took the remote's 900 frames from PlayerStatus (main+0x2e72038).
    const std::uint64_t part2 = kTPart + 0x10000;
    g.Put<std::uint64_t>(kTParts + addr::kBodyPlayerPart, part2);
    g.Put<float>(part2 + addr::kNayruTimer, 900.0f);
    auto c = OurNayruNext(our, g, kTBase, kTActor, true, say);
    REQUIRE(c);
    CHECK(c->function == kTBase + addr::kNayruStop);
    CHECK(c->x[0] == part2);
    // Not made (the cave's limit): asked again on the next pass, without a second line.
    c = OurNayruNext(our, g, kTBase, kTActor, true, say);
    REQUIRE(c);
    CHECK(c->x[0] == part2);
    OurNayruFinish(our);
    g.Put<float>(part2 + addr::kNayruTimer, 0.0f);  // what the stop does
    CHECK_FALSE(OurNayruNext(our, g, kTBase, kTActor, true, say));
    // Even if the remote's countdown runs on, our same Link is never stopped again (it reads PlayerStatus only when made).
    g.Put<float>(part2 + addr::kNayruTimer, 500.0f);
    CHECK_FALSE(OurNayruNext(our, g, kTBase, kTActor, true, say));
    CHECK(said.size() == 1);
}

TEST_CASE("link effect: fix-owner6-nayru-4: our own spell carried over a remake is never stopped") {
    FakeGuest g;
    PutPlayerBody(g, 0.0f);
    OurNayru our;
    CHECK_FALSE(OurNayruNext(our, g, kTBase, kTActor, true, nullptr));
    g.Put<float>(kTPart + addr::kNayruTimer, 1200.0f);  // we cast (while a remote's spell runs too)
    CHECK_FALSE(OurNayruNext(our, g, kTBase, kTActor, true, nullptr));
    CHECK_FALSE(OurNayruNext(our, g, kTBase, 0, true, nullptr));  // a door
    const std::uint64_t part2 = kTPart + 0x10000;
    g.Put<std::uint64_t>(kTParts + addr::kBodyPlayerPart, part2);
    g.Put<float>(part2 + addr::kNayruTimer, 1100.0f);  // the game's restore of OUR time
    CHECK_FALSE(OurNayruNext(our, g, kTBase, kTActor, true, nullptr));
    // No remote timer ran since then: a later remake with time left (ours again) is left alone too.
    OurNayru quiet;
    PutPlayerBody(g, 0.0f);
    CHECK_FALSE(OurNayruNext(quiet, g, kTBase, kTActor, false, nullptr));
    g.Put<std::uint64_t>(kTParts + addr::kBodyPlayerPart, part2);
    g.Put<float>(part2 + addr::kNayruTimer, 900.0f);
    CHECK_FALSE(OurNayruNext(quiet, g, kTBase, kTActor, false, nullptr));
    // A remote's timer that ran and was reset with its body (its slot no longer on) still counts until our next remake.
    OurNayru gone;
    PutPlayerBody(g, 0.0f);
    CHECK_FALSE(OurNayruNext(gone, g, kTBase, kTActor, true, nullptr));
    CHECK_FALSE(OurNayruNext(gone, g, kTBase, kTActor, false, nullptr));
    g.Put<std::uint64_t>(kTParts + addr::kBodyPlayerPart, part2);
    g.Put<float>(part2 + addr::kNayruTimer, 900.0f);
    CHECK(OurNayruNext(gone, g, kTBase, kTActor, false, nullptr));
}

// design-fix-coop-sfx-dropout phase 1 (row 707): the sound count line.
namespace {
constexpr std::uint64_t kCopyUser = 0x30000;  // P2's real Player copy's sound user
const TakeRefused kNoRefused = [] { return std::pair<std::uint64_t, std::string>{0, {}}; };
}  // namespace

TEST_CASE("sound count: our emits, our steps and a copy's own emits are counted, the line every 60 s") {
    Clean clean;
    FakeGuest g;
    SetOurUser(kOurUser);
    NoteCopyUser(2, kCopyUser, 1000);
    CHECK(CopyListed());
    CHECK_FALSE(SoundCountDue(1000, true, kNoRefused));  // the window starts
    PutAsset(g, "FootStep");
    OnEmit(kOurUser, kCell, g.AsRead());
    PutAsset(g, "EquipmentNoise_FootStep");
    OnEmit(kOurUser, kCell, g.AsRead());
    PutAsset(g, "Pl_Voice_Attack_00");
    OnEmit(kOurUser, kCell, g.AsRead());
    PutAsset(g, "FootStep");
    CHECK_FALSE(OnEmit(kCopyUser, kCell, g.AsRead()));  // a copy's: counted, never kept or sent
    PutAsset(g, "Wait_Idle");
    OnEmit(kCopyUser, kCell, g.AsRead());
    OnEmit(kOurUser + 8, kCell, g.AsRead());  // neither ours nor a copy's: not counted
    NoteCopyUser(2, kCopyUser, 1500);
    CHECK_FALSE(SoundCountDue(1500 + 1000, true, kNoRefused));  // not due yet (and the copy is fresh)
    CHECK(CopyListed());
    const auto line = SoundCountDue(1000 + kSoundCountEveryMs, true, [] {
        return std::pair<std::uint64_t, std::string>{7040, "DmF_SY_FallDown"};
    });
    REQUIRE(line);
    CHECK(*line == "coop: sound count 60 s: ours 3 emits (steps 2), copies' own 2 (steps 1), relayed started 0 / "
                   "still playing 0 / dropped 0; system-actor pauses kept 0 (SoundSystemActor 0, last event ''); "
                   "copy event asks refused 7040 ('DmF_SY_FallDown')");
    CHECK_FALSE(CopyListed());  // not listed again for kCopyUserStaleMs: gone
    TakeCaught();
}

TEST_CASE("sound count: no copy listed, no count and no line (Solo, co-op idle)") {
    Clean clean;
    FakeGuest g;
    SetOurUser(kOurUser);
    PutAsset(g, "FootStep");
    CHECK_FALSE(SoundCountDue(1000, true, kNoRefused));
    CHECK(OnEmit(kOurUser, kCell, g.AsRead()));  // still kept and sent as always
    NoteSystemPauseKept("SoundSystemActor", "DmF_SY_FallDown");
    CHECK_FALSE(CopyListed());
    CHECK_FALSE(SoundCountDue(1000 + kSoundCountEveryMs, true, kNoRefused));
    CHECK_FALSE(SoundCountDue(1000 + 2 * kSoundCountEveryMs, true, kNoRefused));
    // A copy listed later: the earlier emits and pauses were never counted.
    NoteCopyUser(3, kCopyUser, 1000 + 2 * kSoundCountEveryMs + 10);
    const auto line = SoundCountDue(1000 + 3 * kSoundCountEveryMs, true, kNoRefused);
    REQUIRE(line);
    CHECK(line->find("ours 0 emits (steps 0)") != std::string::npos);
    CHECK(line->find("system-actor pauses kept 0 ") != std::string::npos);
    // The copy gone the whole next window: no line.
    CHECK_FALSE(SoundCountDue(1000 + 4 * kSoundCountEveryMs, true, kNoRefused));
    TakeCaught();
}

TEST_CASE("sound count: system-actor pauses kept K (SoundSystemActor k, the event's name), n/a while World runs is off") {
    Clean clean;
    NoteCopyUser(2, kCopyUser, 1000);
    CHECK_FALSE(SoundCountDue(1000, true, kNoRefused));
    NoteSystemPauseKept("SoundSystemActor", "DmF_SY_FallDown");
    NoteSystemPauseKept("SoundSystemActor", "");  // the lock was busy: the last name stays
    NoteSystemPauseKept("MapSystemActor", "DmF_SY_FallDown");
    NoteCopyUser(2, kCopyUser, 1000 + kSoundCountEveryMs);
    auto line = SoundCountDue(1000 + kSoundCountEveryMs, true, kNoRefused);
    REQUIRE(line);
    CHECK(line->find("system-actor pauses kept 3 (SoundSystemActor 2, last event 'DmF_SY_FallDown')") !=
          std::string::npos);
    // World runs off: the event run's wrap returns before its branch, so a 0 is never shown as a count.
    NoteCopyUser(2, kCopyUser, 1000 + 2 * kSoundCountEveryMs);
    line = SoundCountDue(1000 + 2 * kSoundCountEveryMs, false, kNoRefused);
    REQUIRE(line);
    CHECK(line->find("; system-actor pauses: n/a (World runs off); copy event asks refused 0 ('')") !=
          std::string::npos);
}

TEST_CASE("sound count: relayed sounds dropped as stale are counted by the queue") {
    Heard h;
    h.Push("FootStep", 1000);
    h.Push("Pl_Voice_Attack_00", 1000 + kHeardStaleMs + 50);
    const auto s = h.Pop(1000 + kHeardStaleMs + 100);
    REQUIRE(s);
    CHECK(s->name == "Pl_Voice_Attack_00");
    CHECK(h.Dropped() == 1);
    CHECK(StepName("FootStep"));
    CHECK(StepName("EquipmentNoise_FootStep"));
    CHECK_FALSE(StepName("Pl_Voice_Attack_00"));
}
