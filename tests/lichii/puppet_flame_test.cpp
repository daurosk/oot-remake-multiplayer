// Tests for another player's lit Deku stick on their puppet (lichii/hook/
// coop_puppet_flame.cpp, issue 248): the game calls that start the stick's own
// flame effect and put it out, and when they are made. Guest memory is fake pages.
#include <doctest/doctest.h>

#include <array>
#include <cstring>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include "coop_puppet.h"
#include "coop_puppet_flame.h"
#include "coop_puppet_sound.h"

namespace {

using namespace CoopPuppetFlame;
using Step = State::Step;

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

private:
    std::map<std::uint64_t, std::array<std::uint8_t, 0x1000>> pages_;
};

namespace pa = CoopPuppet::addr;
namespace sa = CoopPuppetSound::addr;

constexpr std::uint64_t kMain = 0x80020000;
constexpr std::uint64_t kPuppet = 0x100000;
constexpr std::uint64_t kParts = 0x110000;
constexpr std::uint64_t kEu = 0x120000;
constexpr std::uint64_t kHolder = 0x130000;
constexpr std::uint64_t kStick = 0x140000;
constexpr std::uint64_t kStickParts = 0x150000;
constexpr std::uint64_t kXLink = 0x160000;
constexpr std::uint64_t kUser = 0x170000;
constexpr std::uint64_t kResource = 0x180000;
constexpr std::uint64_t kAccessor = 0x190000;
constexpr std::uint64_t kBlock = 0x200000;
constexpr std::uint32_t kId = 0x1234;

// A puppet with a Deku stick in equipment slot 0, its ELink user readable.
FakeGuest PuppetWithStick(std::uint64_t stick = kStick) {
    FakeGuest g;
    g.Put<std::uint64_t>(kPuppet + pa::kActorParts, kParts);
    g.Put<std::uint64_t>(kParts + pa::kPartsEquipmentUser, kEu);
    g.Put<std::uint32_t>(kEu + pa::kEquipSlots + pa::kEquipSlotId, kId);
    g.Put<std::uint64_t>(kEu + pa::kEquipSlots + pa::kEquipSlotHolder, kHolder);
    g.Put<std::uint32_t>(kHolder + pa::kHolderId, kId);
    g.Put<std::uint64_t>(kHolder + pa::kHolderActor, stick);
    g.Put<std::uint32_t>(stick + pa::kActorState, 4);
    g.Put<std::uint64_t>(stick + sa::kActorParts, kStickParts);
    g.Put<std::uint64_t>(kStickParts + sa::kPartsXLink, kXLink);
    g.Put<std::uint64_t>(kXLink + sa::kXLinkEffectUser, kUser);
    g.Put<std::uint64_t>(kUser + sa::kUserResource, kResource);
    g.Put<std::uint64_t>(kResource + sa::kResourceAccessor, kAccessor);
    g.Map(kBlock, CoopPuppet::block::kSize);
    return g;
}

struct Run {
    FakeGuest g = PuppetWithStick();
    State s;
    std::vector<std::string> said;
    std::optional<CoopPuppet::Call> Next(std::uint8_t lit, std::uint8_t drawn = 1, bool shown = true) {
        return CoopPuppetFlame::Next(s, lit, drawn, shown, g, kMain, kPuppet, kBlock, "P2",
                                     [this](const std::string& l) { said.push_back(l); });
    }
    void Finish(std::uint64_t result) {
        CoopPuppetFlame::Finish(s, result, "P2", [this](const std::string& l) { said.push_back(l); });
    }
    // Lights it: FireStart found and played, Fire found and played.
    void Light() {
        REQUIRE(Next(1));
        Finish(1);
        REQUIRE(Next(1));
        Finish(0);
        REQUIRE(Next(1));
        Finish(1);
        REQUIRE(Next(1));
        Finish(0);
        REQUIRE(s.on);
    }
};

}  // namespace

TEST_CASE("puppet flame: block room after the link sounds, inside the block") {
    CHECK(block::kText >= CoopLinkSound::block::kHandle + 8 * CoopLinkSound::block::kHandleSlots);
    CHECK(block::kEnd <= CoopPuppet::block::kSize);
}

TEST_CASE("puppet flame: nothing is asked while their stick is not lit, or not in hand") {
    Run r;
    CHECK_FALSE(r.Next(0));
    CHECK_FALSE(r.Next(1, 0));         // lit but put away
    CHECK_FALSE(r.Next(1, 1, false));  // the puppet is hidden
    CHECK_FALSE(r.Next(2, 3));         // slot 1 lit, but the puppet has no piece there
    CHECK(r.s.pending == Step::none);
}

TEST_CASE("puppet flame: a lit stick plays the stick's own FireStart, then Fire, on its ELink user") {
    Run r;
    auto c = r.Next(1);
    REQUIRE(c);
    CHECK(c->function == kMain + sa::kSearchAsset);
    CHECK(c->x[0] == kAccessor);
    CHECK(c->x[1] == kBlock + block::kAsset);
    CHECK(c->x[2] == kBlock + block::kText);
    CHECK(r.g.TextAt(kBlock + block::kText) == "Chemical_FireStart");
    CHECK_FALSE(r.Next(1));  // one call at a time
    r.Finish(1);
    c = r.Next(1);
    REQUIRE(c);
    CHECK(c->function == kMain + sa::kEmit);
    CHECK(c->x[0] == kUser);
    CHECK(c->x[1] == kBlock + block::kAsset);
    CHECK(c->x[2] == kBlock + block::kHandle);
    CHECK(c->x[3] == 0);
    CHECK(r.g.Get<std::uint8_t>(kBlock + block::kHandle) == 0xff);
    CHECK(r.g.Get<std::uint16_t>(kBlock + block::kHandle + 2) == 0xffff);
    r.Finish(0);
    c = r.Next(1);
    REQUIRE(c);
    CHECK(c->function == kMain + sa::kSearchAsset);
    CHECK(r.g.TextAt(kBlock + block::kText) == "Chemical_Fire");
    r.Finish(1);
    c = r.Next(1);
    REQUIRE(c);
    CHECK(c->function == kMain + sa::kEmit);
    r.Finish(0);
    CHECK(r.s.on);
    CHECK(r.s.actor == kStick);
    CHECK_FALSE(r.Next(1));  // burning as wanted: nothing more
    REQUIRE_FALSE(r.said.empty());
    CHECK(r.said.back().find("a picture only") != std::string::npos);
}

TEST_CASE("puppet flame: a piece without the flash key gets the flame alone") {
    Run r;
    REQUIRE(r.Next(1));
    r.Finish(0);  // no Chemical_FireStart
    auto c = r.Next(1);
    REQUIRE(c);
    CHECK(c->function == kMain + sa::kSearchAsset);
    CHECK(r.g.TextAt(kBlock + block::kText) == "Chemical_Fire");
}

TEST_CASE("puppet flame: a piece without Chemical_Fire is left unlit and not asked again") {
    Run r;
    REQUIRE(r.Next(1));
    r.Finish(0);
    REQUIRE(r.Next(1));
    r.Finish(0);  // no Chemical_Fire either
    CHECK_FALSE(r.s.on);
    CHECK(r.s.refused == kStick);
    CHECK_FALSE(r.Next(1));
    CHECK_FALSE(r.Next(1));
}

TEST_CASE("puppet flame: put out with the game's find by key and kill, as OneShotXLinkFadeByKey") {
    struct Case {
        std::uint8_t lit;
        std::uint8_t drawn;
        bool shown;
    };
    // their stick went out; put away; the puppet hidden
    for (const Case k : {Case{0, 1, true}, Case{1, 0, true}, Case{1, 1, false}}) {
        const std::uint8_t lit = k.lit;
        const std::uint8_t drawn = k.drawn;
        const bool shown = k.shown;
        CAPTURE(lit);
        CAPTURE(drawn);
        CAPTURE(shown);
        Run r;
        r.Light();
        auto c = r.Next(lit, drawn, shown);
        REQUIRE(c);
        CHECK(c->function == kMain + addr::kFindPlaying);
        CHECK(c->x[0] == kUser);
        CHECK(c->x[1] == kBlock + block::kHandle);
        CHECK(c->x[2] == kBlock + block::kText);
        CHECK(r.g.TextAt(kBlock + block::kText) == "Chemical_Fire");
        CHECK(r.g.Get<std::uint16_t>(kBlock + block::kHandle + 2) == 0xffff);
        r.Finish(1);
        c = r.Next(lit, drawn, shown);
        REQUIRE(c);
        CHECK(c->function == kMain + addr::kKill);
        CHECK(c->x[0] == kBlock + block::kHandle);
        r.Finish(0);
        CHECK_FALSE(r.s.on);
        CHECK_FALSE(r.Next(lit, drawn, shown));
    }
}

TEST_CASE("puppet flame: a flame the game already ended needs no kill") {
    Run r;
    r.Light();
    REQUIRE(r.Next(0));
    r.Finish(0);  // the find found nothing playing
    CHECK_FALSE(r.s.on);
    CHECK_FALSE(r.Next(0));
}

TEST_CASE("puppet flame: a piece made again starts unlit, and is lit again while theirs burns") {
    Run r;
    r.Light();
    constexpr std::uint64_t kNewStick = 0x400000;
    FakeGuest fresh = PuppetWithStick(kNewStick);
    r.g = fresh;
    auto c = r.Next(1);  // the old piece's flame went with it: the new one is lit from the start
    REQUIRE(c);
    CHECK(c->function == kMain + sa::kSearchAsset);
    CHECK(r.s.actor == kNewStick);
    CHECK(r.said.front().find("their stick burns") != std::string::npos);
    bool forgot = false;
    for (const auto& l : r.said) {
        forgot = forgot || l.find("gone or made again") != std::string::npos;
    }
    CHECK(forgot);
}

TEST_CASE("puppet flame: a call the cave did not make is asked again") {
    Run r;
    REQUIRE(r.Next(1));
    Dropped(r.s);
    auto c = r.Next(1);
    REQUIRE(c);
    CHECK(c->function == kMain + sa::kSearchAsset);
    CHECK(r.g.TextAt(kBlock + block::kText) == "Chemical_FireStart");
}

TEST_CASE("puppet flame: Forget drops it all (a new puppet actor)") {
    Run r;
    r.Light();
    Forget(r.s);
    CHECK_FALSE(r.s.on);
    CHECK(r.s.actor == 0);
    CHECK(r.s.pending == Step::none);
}

// design-trial-weapon-looks-0144 P3: the same step plays their Trial weapon looks (PLAYER_EQUIP look, 2 bits a
// slot) on the puppet's piece, in the looks' own room of the block.

namespace {

constexpr std::uint64_t kShieldHolder = 0x500000;
constexpr std::uint64_t kShield = 0x510000;
constexpr std::uint64_t kShieldParts = 0x520000;
constexpr std::uint64_t kShieldXLink = 0x530000;
constexpr std::uint64_t kShieldUser = 0x540000;
constexpr std::uint32_t kShieldId = 0x5678;

// The puppet of PuppetWithStick, with a second piece in equipment slot 1 (its own ELink user, the same accessor).
FakeGuest PuppetWithTwo() {
    FakeGuest g = PuppetWithStick();
    const std::uint64_t at = kEu + pa::kEquipSlots + pa::kEquipSlotStride;
    g.Put<std::uint32_t>(at + pa::kEquipSlotId, kShieldId);
    g.Put<std::uint64_t>(at + pa::kEquipSlotHolder, kShieldHolder);
    g.Put<std::uint32_t>(kShieldHolder + pa::kHolderId, kShieldId);
    g.Put<std::uint64_t>(kShieldHolder + pa::kHolderActor, kShield);
    g.Put<std::uint32_t>(kShield + pa::kActorState, 4);
    g.Put<std::uint64_t>(kShield + sa::kActorParts, kShieldParts);
    g.Put<std::uint64_t>(kShieldParts + sa::kPartsXLink, kShieldXLink);
    g.Put<std::uint64_t>(kShieldXLink + sa::kXLinkEffectUser, kShieldUser);
    g.Put<std::uint64_t>(kShieldUser + sa::kUserResource, kResource);
    return g;
}

struct LookRun {
    FakeGuest g = PuppetWithTwo();
    Looks l;
    std::vector<std::string> said;
    std::optional<CoopPuppet::Call> Next(std::uint32_t look, std::uint8_t drawn = 3, bool shown = true) {
        return NextLooks(l, look, drawn, shown, g, kMain, kPuppet, kBlock, "P2",
                         [this](const std::string& line) { said.push_back(line); });
    }
    void Finish(std::uint64_t result) {
        FinishLooks(l, result, "P2", [this](const std::string& line) { said.push_back(line); });
    }
    // Starts the look on slot `slot`: its key found, then played.
    void Wear(std::uint32_t look, int slot, int kind = 0) {
        auto c = Next(look);
        REQUIRE(c);
        REQUIRE(c->function == kMain + sa::kSearchAsset);
        Finish(1);
        c = Next(look);
        REQUIRE(c);
        REQUIRE(c->function == kMain + sa::kEmit);
        Finish(0);
        REQUIRE(l.slots[LookIndex(slot, kind)].on);
    }
};

}  // namespace

TEST_CASE("puppet look: its room after her Navi's voice, inside the block, apart from the flame's") {
    CHECK(block::kLookText >= CoopLinkSound::block::kNaviVoiceEnd);
    CHECK(block::kLookEnd <= CoopPuppet::block::kSize);
    CHECK((block::kLookText >= block::kEnd || block::kLookEnd <= block::kText));
}

TEST_CASE("puppet look: the 4 bits of a slot name the keys (element 0 none, 1 frost, 2 flame, 3 storm, then Edge, Powder)") {
    CHECK(LookKey(0x0000, 0) == nullptr);
    CHECK(std::string(LookKey(0x0001, 0)) == "Coop_Look_Frost");
    CHECK(std::string(LookKey(0x0002, 0)) == "Coop_Look_Flame");
    CHECK(std::string(LookKey(0x0003, 0)) == "Coop_Look_Storm");
    CHECK(std::string(LookKey(0x0030, 1)) == "Coop_Look_Storm");
    CHECK(LookKey(0x0030, 0) == nullptr);
    CHECK(std::string(LookKey(0x20000000u, 7)) == "Coop_Look_Flame");
    CHECK(LookKey(0xffffffffu, 8) == nullptr);
    // Edge (bit 2) and Powder (bit 3) stack with the element (design-trial-weapon-looks-noelem-0144).
    CHECK(std::string(LookKey(0x00d0, 1, 0)) == "Coop_Look_Frost");
    CHECK(std::string(LookKey(0x00d0, 1, 1)) == "Coop_Look_Edge");
    CHECK(std::string(LookKey(0x00d0, 1, 2)) == "Coop_Look_Powder");
    CHECK(LookKey(0x0003, 0, 1) == nullptr);
    CHECK(LookKey(0x0003, 0, 2) == nullptr);
    CHECK(std::string(LookKey(0x0004, 0, 1)) == "Coop_Look_Edge");
    CHECK(LookKey(0x0004, 0, 0) == nullptr);
    CHECK(LookKey(0x000f, 0, 3) == nullptr);
}

TEST_CASE("puppet look: an older sender (no look) or none worn: nothing is asked") {
    LookRun r;
    CHECK_FALSE(r.Next(0));
    CHECK_FALSE(r.Next(0x0001, 0));         // worn but put away
    CHECK_FALSE(r.Next(0x0001, 1, false));  // the puppet is hidden
    CHECK_FALSE(r.Next(0x10000, 0xff));     // slot 4 wears one, but the puppet has no piece there
    CHECK(r.said.empty());
}

TEST_CASE("puppet look: their frost blade plays Coop_Look_Frost on the piece's own user, no flash first") {
    LookRun r;
    auto c = r.Next(0x0001);
    REQUIRE(c);
    CHECK(c->function == kMain + sa::kSearchAsset);
    CHECK(c->x[0] == kAccessor);
    CHECK(c->x[1] == kBlock + block::kLookAsset);
    CHECK(c->x[2] == kBlock + block::kLookText);
    CHECK(r.g.TextAt(kBlock + block::kLookText) == "Coop_Look_Frost");
    CHECK(r.g.TextAt(kBlock + block::kText).empty());  // the flame's room untouched
    CHECK_FALSE(r.Next(0x0001));  // one call at a time
    r.Finish(1);
    c = r.Next(0x0001);
    REQUIRE(c);
    CHECK(c->function == kMain + sa::kEmit);
    CHECK(c->x[0] == kUser);
    CHECK(c->x[1] == kBlock + block::kLookAsset);
    CHECK(c->x[2] == kBlock + block::kLookHandle);
    CHECK(r.g.Get<std::uint16_t>(kBlock + block::kLookHandle + 2) == 0xffff);
    r.Finish(0);
    CHECK(r.l.slots[0].on);
    CHECK(r.l.slots[0].actor == kStick);
    CHECK(LooksBusy(r.l));
    CHECK_FALSE(r.Next(0x0001));  // worn as wanted
    REQUIRE_FALSE(r.said.empty());
    CHECK(r.said.back().find("Coop_Look_Frost") != std::string::npos);
    CHECK(r.said.back().find("P2 look:") == 0);
}

TEST_CASE("puppet look: a slot whose bits change takes the old key off, then wears the new") {
    LookRun r;
    r.Wear(0x0001, 0);
    auto c = r.Next(0x0002);  // frost -> flame
    REQUIRE(c);
    CHECK(c->function == kMain + addr::kFindPlaying);
    CHECK(c->x[0] == kUser);
    CHECK(c->x[1] == kBlock + block::kLookHandle);
    CHECK(r.g.TextAt(kBlock + block::kLookText) == "Coop_Look_Frost");
    r.Finish(1);
    c = r.Next(0x0002);
    REQUIRE(c);
    CHECK(c->function == kMain + addr::kKill);
    CHECK(c->x[0] == kBlock + block::kLookHandle);
    r.Finish(0);
    CHECK_FALSE(r.l.slots[0].on);
    c = r.Next(0x0002);
    REQUIRE(c);
    CHECK(c->function == kMain + sa::kSearchAsset);
    CHECK(r.g.TextAt(kBlock + block::kLookText) == "Coop_Look_Flame");
}

TEST_CASE("puppet look: put away, hidden, or the look gone (an older sender now: 0): taken off") {
    struct Case {
        std::uint32_t look;
        std::uint8_t drawn;
        bool shown;
    };
    for (const Case k : {Case{0, 3, true}, Case{1, 2, true}, Case{1, 3, false}}) {
        const std::uint32_t look = k.look;
        const std::uint8_t drawn = k.drawn;
        CAPTURE(look);
        CAPTURE(drawn);
        LookRun r;
        r.Wear(0x0001, 0);
        auto c = r.Next(look, drawn, k.shown);
        REQUIRE(c);
        CHECK(c->function == kMain + addr::kFindPlaying);
        r.Finish(1);
        c = r.Next(look, drawn, k.shown);
        REQUIRE(c);
        CHECK(c->function == kMain + addr::kKill);
        r.Finish(0);
        CHECK_FALSE(LooksBusy(r.l));
        CHECK_FALSE(r.Next(look, drawn, k.shown));
    }
}

TEST_CASE("puppet look: a piece whose user has no such key (an old pack) is refused once, one line") {
    LookRun r;
    REQUIRE(r.Next(0x0003));
    r.Finish(0);  // no Coop_Look_Storm on this user
    CHECK_FALSE(r.l.slots[0].on);
    CHECK(r.l.slots[0].refused == kStick);
    CHECK_FALSE(r.Next(0x0003));
    CHECK_FALSE(r.Next(0x0003));
    REQUIRE(r.said.size() == 1);
    CHECK(r.said[0].find("no such key") != std::string::npos);
}

TEST_CASE("puppet look: two pieces (sword and shield) each wear their own, one sequence in the room at a time") {
    LookRun r;
    const std::uint32_t look = 0x0001 | (0x0002 << 4);  // slot 0 frost, slot 1 flame
    auto c = r.Next(look);
    REQUIRE(c);
    CHECK(r.g.TextAt(kBlock + block::kLookText) == "Coop_Look_Frost");
    r.Finish(1);
    c = r.Next(look);  // slot 0's emit goes first: its asset is in the room
    REQUIRE(c);
    CHECK(c->function == kMain + sa::kEmit);
    CHECK(c->x[0] == kUser);
    r.Finish(0);
    c = r.Next(look);
    REQUIRE(c);
    CHECK(c->function == kMain + sa::kSearchAsset);
    CHECK(r.g.TextAt(kBlock + block::kLookText) == "Coop_Look_Flame");
    r.Finish(1);
    c = r.Next(look);
    REQUIRE(c);
    CHECK(c->function == kMain + sa::kEmit);
    CHECK(c->x[0] == kShieldUser);
    r.Finish(0);
    CHECK(r.l.slots[0].on);
    CHECK(r.l.slots[LookIndex(1, 0)].on);
    CHECK_FALSE(r.Next(look));
    // The shield put away (drawn 1): only its look is taken off.
    c = r.Next(look, 1);
    REQUIRE(c);
    CHECK(c->function == kMain + addr::kFindPlaying);
    CHECK(c->x[0] == kShieldUser);
    CHECK(r.g.TextAt(kBlock + block::kLookText) == "Coop_Look_Flame");
}

TEST_CASE("puppet look: a call the cave did not make is asked again, and Forget drops them all") {
    LookRun r;
    REQUIRE(r.Next(0x0001));
    DroppedLooks(r.l);
    auto c = r.Next(0x0001);
    REQUIRE(c);
    CHECK(c->function == kMain + sa::kSearchAsset);
    r.Finish(1);
    REQUIRE(r.Next(0x0001));
    r.Finish(0);
    REQUIRE(LooksBusy(r.l));
    ForgetLooks(r.l);
    CHECK_FALSE(LooksBusy(r.l));
    CHECK(r.l.slots[0].look);  // still a look's state (its room, its lines)
}

TEST_CASE("puppet look: beside a burning stick, the flame keeps its own room and key") {
    Run f;
    f.Light();
    LookRun r;
    r.g = f.g;
    r.Wear(0x0001, 0);
    CHECK(r.g.TextAt(kBlock + block::kText) == "Chemical_Fire");
    CHECK(r.g.TextAt(kBlock + block::kLookText) == "Coop_Look_Frost");
}

TEST_CASE("puppet look: element, Edge and Powder stack on one piece, a lost row takes off only its key") {
    LookRun r;
    const std::uint32_t all = 0x1 | 0x4 | 0x8;  // slot 0: frost + Edge + Powder
    r.Wear(all, 0, 0);
    CHECK(r.g.TextAt(kBlock + block::kLookText) == "Coop_Look_Frost");
    r.Wear(all, 0, 1);
    CHECK(r.g.TextAt(kBlock + block::kLookText) == "Coop_Look_Edge");
    r.Wear(all, 0, 2);
    CHECK(r.g.TextAt(kBlock + block::kLookText) == "Coop_Look_Powder");
    CHECK(r.l.slots[LookIndex(0, 0)].on);
    CHECK(r.l.slots[LookIndex(0, 1)].on);
    CHECK(r.l.slots[LookIndex(0, 2)].on);
    CHECK_FALSE(r.Next(all));  // all three worn as wanted
    // The Edge row lost: only Coop_Look_Edge is found and killed.
    const std::uint32_t no_edge = 0x1 | 0x8;
    auto c = r.Next(no_edge);
    REQUIRE(c);
    CHECK(c->function == kMain + addr::kFindPlaying);
    CHECK(r.g.TextAt(kBlock + block::kLookText) == "Coop_Look_Edge");
    r.Finish(1);
    c = r.Next(no_edge);
    REQUIRE(c);
    CHECK(c->function == kMain + addr::kKill);
    r.Finish(0);
    CHECK(r.l.slots[LookIndex(0, 0)].on);
    CHECK_FALSE(r.l.slots[LookIndex(0, 1)].on);
    CHECK(r.l.slots[LookIndex(0, 2)].on);
    CHECK_FALSE(r.Next(no_edge));
    // Edge alone on a piece with no element (a "hits harder" row only).
    LookRun e;
    e.Wear(0x4, 0, 1);
    CHECK_FALSE(e.l.slots[LookIndex(0, 0)].on);
    CHECK(e.g.TextAt(kBlock + block::kLookText) == "Coop_Look_Edge");
}
