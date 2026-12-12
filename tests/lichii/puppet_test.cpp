// Tests for the puppet director and planner (lichii/hook/coop_puppet.cpp)
// and the cave's encoding (lichii/hook/coop_svc.h). No emulator code: guest
// memory is a set of fake pages.
#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <tuple>
#include <vector>

#include "coop/host/player_reader.hpp"
#include "coop/presence/presence.hpp"
#include "coop_show_delay.h"
#include "coop_char_colours.h"
#include "coop_look_share.h"
#include "coop/net/client.hpp"
#include "coop_fairy.h"
#include "coop_lift_player.h"
#include "coop_native_guard.h"
#include "coop_move_probe.h"
#include "coop_pose.h"
#include "coop_callers.h"
#include "coop_puppet.h"
#include "coop_puppet_own.h"
#include "coop_pvp_native.h"
#include "coop_sites.h"
#include "coop_svc.h"

namespace {

using CoopPuppet::Call;
using CoopPuppet::Director;
using CoopPuppet::Phase;
using CoopPuppet::Target;
namespace addr = CoopPuppet::addr;
namespace block = CoopPuppet::block;

constexpr std::uint64_t kBase = 0x80000000;    // main
constexpr std::uint64_t kHeap = 0x200000000;   // what the fake malloc gives
constexpr std::uint64_t kManager = 0x300000000;
constexpr std::uint64_t kDefault = kBase + 0x3ee4f8c;
constexpr std::uint64_t kRequest = 0x400000000;
constexpr std::uint64_t kActor = 0x400002000;
constexpr std::uint64_t kVtable = kBase + 0x4000000;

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
        writes.emplace_back(address, size);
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
    T Get(std::uint64_t address) {
        T v{};
        REQUIRE(Read(address, &v, sizeof(T)));
        return v;
    }
    template <typename T>
    void Set(std::uint64_t address, const T& v) {
        REQUIRE(Write(address, &v, sizeof(T)));
    }
    std::vector<std::pair<std::uint64_t, std::size_t>> writes;   // every write, the tests' Set too (address, size)

private:
    std::map<std::uint64_t, std::array<std::uint8_t, 0x1000>> pages_;
};

// A game with the manager pointer, the walker's default and a create
// request that is not filled in until Spawn().
struct Game {
    FakeGuest guest;
    std::uint64_t create_result = 1;  // what the game's create returns
    bool queue_anyway = false;        // a request in the handle even so
    std::uint64_t unequip_result = 1; // what the game's armor take-off returns
    std::uint64_t equip_result = 0;   // what the game's equip call returns (1: worn)
    std::array<std::uint64_t, 8> slot_state{};  // what the game's state read (kEquipState) returns per slot
    std::vector<Call> state_checks;            // those reads, in order
    Game() {
        guest.Map(kBase + addr::kActorManagerPtr, 8);
        guest.Map(kBase + addr::kGotCreateDefault, 8);
        guest.Map(kHeap, 0x1000);
        guest.Map(kManager, 0x200);
        guest.Map(kRequest, 0x30);
        guest.Map(kActor, 0x400);
        guest.Set(kBase + addr::kActorManagerPtr, kManager);
        guest.Set(kBase + addr::kGotCreateDefault, kDefault);
        BootsFlag(true);   // (the GameDataList default: boots are worn)
    }
    // Looks G3: our save's Bool addr::kBootsWriteFlag in a one-entry GameData Bool table (coop/host/game_flags.cpp's
    // layout: manager at main + 0x4e842a8, table at +0x10), or no GameData manager at all (nullopt).
    static constexpr std::uint64_t kGameData = 0x600000000;
    static constexpr std::uint64_t kGameDataPtr = kBase + 0x4e842a8;
    static constexpr std::uint64_t kEntries = kGameData + 0x1000, kSlots = kGameData + 0x2000;
    static constexpr std::uint64_t kBootsLive = kEntries + 0x16;   // its live byte (+0x17 the saved copy)
    void BootsFlag(std::optional<bool> v) {
        guest.Map(kGameDataPtr, 8);
        if (!v) {
            guest.Set(kGameDataPtr, std::uint64_t{0});
            return;
        }
        guest.Map(kGameData, 0x3000);
        guest.Set(kGameDataPtr, kGameData);
        constexpr std::uint32_t kCap = 7;
        guest.Set(kGameData + 0x10, std::uint32_t{1});   // count
        guest.Set(kGameData + 0x18, kEntries);
        guest.Set(kGameData + 0x20, kSlots);
        guest.Set(kGameData + 0x2c, kCap);
        guest.Set(kSlots + 8 * (addr::kBootsWriteFlag % kCap), addr::kBootsWriteFlag);
        guest.Set(kSlots + 8 * (addr::kBootsWriteFlag % kCap) + 4, std::uint32_t{0});
        guest.Set(kBootsLive, static_cast<std::uint8_t>(*v ? 1 : 0));
        guest.Set(kBootsLive + 1, static_cast<std::uint8_t>(*v ? 1 : 0));
    }
    // What the manager does: a request in the handle slot at once, loading
    // (state 2); later ready (3) with the actor, which is alive.
    void Request(std::uint64_t handle) {
        guest.Set(kRequest, std::uint32_t{2});
        guest.Set(handle, kRequest);
    }
    void Spawn(std::uint64_t handle, std::uint32_t state = 4) {
        Request(handle);
        guest.Set(kRequest, std::uint32_t{0x10000 | addr::kRequestReady});
        guest.Set(kRequest + addr::kRequestActor, kActor);
        guest.Set(kActor, kVtable);
        guest.Set(kActor + addr::kActorState, state);
    }
};

Target At(std::uint8_t number, float x, float y, float z, std::string actor = "Animal_Cow_LinkHouse") {
    Target t;
    t.number = number;
    t.actor = std::move(actor);
    t.position = {x, y, z};
    return t;
}

CoopPuppet::Input Wants(std::vector<Target> targets, std::string scene = "KokiriForest_Child") {
    CoopPuppet::Input in;
    in.main_base = kBase;
    in.scene = std::move(scene);
    in.targets = std::move(targets);
    return in;
}

// Runs the cave's loop for one frame as the cave would, with the game's
// functions faked. Returns the calls made.
// Most tests stand 10 s for one frame (a jump of now_ms): the create timeout on wall time only. The stall tests
// (stall 352b) turn the game-frame floor on (StallGuardOn).
bool g_stall_guard = false;
struct StallGuardOn {
    StallGuardOn() { g_stall_guard = true; }
    ~StallGuardOn() { g_stall_guard = false; }
};

std::vector<Call> Frame(Director& d, Game& g, std::uint64_t now_ms) {
    d.SetStallGuard(g_stall_guard);
    std::vector<Call> calls;
    auto call = d.Step(g.guest, false, 0, now_ms);
    while (call) {
        calls.push_back(*call);
        std::uint64_t result = 0;
        if (call->function == kBase + addr::kMalloc) {
            result = kHeap;
        } else if (call->function == kBase + addr::kCreate) {
            result = g.create_result;
            if (g.queue_anyway) {
                g.Request(call->x[3]);
            }
        } else if (call->function == kBase + addr::kRequestDelete) {
            result = 1;
        } else if (call->function == kBase + addr::kEquip) {
            result = g.equip_result;
        } else if (call->function == kBase + addr::kUnequipArmor) {
            result = g.unequip_result;
        } else if (call->function == kBase + addr::kTakeCreated) {
            REQUIRE(g.guest.Read(call->x[0] + addr::kRequestActor, &result, 8));
        } else if (call->function == kBase + addr::kEquipState) {
            // The game's read of a slot's state, from the fake's slot states;
            // kept apart from the calls a test counts.
            result = g.slot_state[call->x[1] & 7];
            g.state_checks.push_back(*call);
            calls.pop_back();
        }
        call = d.Step(g.guest, true, result, now_ms);
        REQUIRE(calls.size() < 16);
    }
    return calls;
}


}  // namespace

namespace {
void CheckPosition(FakeGuest& guest, std::uint64_t at, float x, float y, float z) {
    const auto p = guest.Get<std::array<float, 3>>(at);
    CHECK(p[0] == doctest::Approx(x));
    CHECK(p[1] == doctest::Approx(y));
    CHECK(p[2] == doctest::Approx(z));
}
}  // namespace

TEST_CASE("puppet cave: the call and the cave decode to the right places") {
    CHECK(CoopSvc::HookWord(0x6e6dd8) == 0x94d57d2au);
    for (const auto& h : CoopSvc::kHooks) {
        // The game's word is bl 0x3b4e300, ours lands on the cave.
        auto target = [&](std::uint32_t word) {
            REQUIRE((word & 0xfc000000u) == 0x94000000u);
            std::int64_t imm = word & 0x3ffffff;
            if (imm & 0x2000000) imm -= 0x4000000;
            return static_cast<std::uint64_t>(static_cast<std::int64_t>(h.offset) + imm * 4);
        };
        CHECK(target(h.original) == 0x3b4e300);
        CHECK(target(CoopSvc::HookWord(h.offset)) == CoopSvc::kCaveOffset);
    }
    CHECK(CoopSvc::kHooks[1].offset == 0x6e70f8);

    const auto& cave = CoopSvc::kCave;
    CHECK(CoopSvc::kCaveOffset >= 0x3c46278);  // after Dynamic FPS
    CHECK(CoopSvc::kCaveOffset + cave.size() <= CoopSvc::kCaveEnd);
    std::uint32_t last = 0;
    std::memcpy(&last, cave.data() + cave.size() - 4, 4);
    REQUIRE((last & 0xfc000000u) == 0x14000000u);  // b
    std::int64_t b = last & 0x3ffffff;
    if (b & 0x2000000) b -= 0x4000000;
    CHECK(CoopSvc::kCaveOffset + cave.size() - 4 + b * 4 == 0x3b4e300);  // the game's call
    bool svc = false;
    for (std::size_t i = 0; i + 4 <= cave.size(); i += 4) {
        std::uint32_t w = 0;
        std::memcpy(&w, cave.data() + i, 4);
        svc = svc || w == (0xd4000001u | (CoopSvc::kPuppetSvc << 5));
    }
    CHECK(svc);
}

TEST_CASE("puppet cave: a game mod at a place co-op patches is found, others' bytes are not (#136)") {
    const auto put = [](std::vector<std::uint8_t>& v, std::uint64_t at, std::uint32_t word) {
        std::memcpy(v.data() + at, &word, 4);
    };
    // A main as shipped: the hooked calls hold the game's words, the caves are zero.
    std::vector<std::uint8_t> main(CoopSvc::kCaveEnd, 0);
    for (const auto& h : CoopSvc::kHooks) put(main, h.offset, h.original);
    put(main, CoopHold::kHookOffset, CoopHold::kHookOriginal);
    put(main, CoopCounters::kStartOffset, CoopCounters::kStartOriginal);
    CHECK_FALSE(CoopSites::ChangedSite(main).has_value());
    // The emulator's own built-ins and other bytes in the padding are not ours.
    main[0x3c46200] = 0xff;  // Dynamic FPS
    main[0x3c46e00] = 0xff;  // Fritchii v5.7 high refresh
    CHECK_FALSE(CoopSites::ChangedSite(main).has_value());
    // The Hyrule Cheat Menu v0.1 writes its stubs from main+0x3c46280: our cave.
    auto mod = main;
    put(mod, 0x3c46280, 0xd503201f);
    CHECK(CoopSites::ChangedSite(mod) == std::optional<std::uint64_t>(0x3c46280));
    // A changed hook word, the hold hook, a byte of the hold table.
    mod = main;
    put(mod, CoopSvc::kHooks[1].offset, 0x94000000);
    CHECK(CoopSites::ChangedSite(mod) == std::optional<std::uint64_t>(CoopSvc::kHooks[1].offset));
    mod = main;
    mod[CoopHold::kHookOffset] ^= 1;
    CHECK(CoopSites::ChangedSite(mod) == std::optional<std::uint64_t>(CoopHold::kHookOffset));
    mod = main;
    mod[CoopHold::kTableOffset + CoopHold::kTableSize - 1] = 1;
    CHECK(CoopSites::ChangedSite(mod) ==
          std::optional<std::uint64_t>(CoopHold::kTableOffset + CoopHold::kTableSize - 1));
    // The pause counters' start, its cave and the ring's address (platforms-b2).
    mod = main;
    put(mod, CoopCounters::kStartOffset, 0xd503201f);
    CHECK(CoopSites::ChangedSite(mod) == std::optional<std::uint64_t>(CoopCounters::kStartOffset));
    mod = main;
    mod[CoopCounters::kCaveOffset + 4] = 1;
    CHECK(CoopSites::ChangedSite(mod) == std::optional<std::uint64_t>(CoopCounters::kCaveOffset + 4));
    mod = main;
    mod[CoopCounters::kRingPointer + 7] = 1;
    CHECK(CoopSites::ChangedSite(mod) == std::optional<std::uint64_t>(CoopCounters::kRingPointer + 7));
    // With the NSO header in front, and a module too short to tell.
    std::vector<std::uint8_t> nso(0x100, 0);
    nso.insert(nso.end(), main.begin(), main.end());
    CHECK_FALSE(CoopSites::ChangedSite(nso, 0x100).has_value());
    CHECK_FALSE(CoopSites::ChangedSite(std::vector<std::uint8_t>(16, 0xff)).has_value());
}

TEST_CASE("puppet cave: co-op that already runs stops once when a code mod is found later (#136)") {
    // The emulator started directly: co-op connected before the game's main was patched.
    CHECK_FALSE(CoopSites::MustStopForMod(true, false, ""));             // main as shipped
    CHECK(CoopSites::MustStopForMod(true, false, "main+0x3c46280"));     // the patcher refused
    CHECK_FALSE(CoopSites::MustStopForMod(true, true, "main+0x3c46280"));   // stopped already
    CHECK_FALSE(CoopSites::MustStopForMod(false, false, "main+0x3c46280"));  // never started
}

TEST_CASE("row 529: the boots Bool is the one PlayerStatus names in the GameDataList") {
    // PlayerStatus (0x060890b0) member 0x8fc90019 -> Bool 0x68a50809 in the base game's, OoT Character Select's
    // and the Randomizer's GameDataList.Product.110 alike. 0x68a52a09 (0.13.0-0.13.7) is in none of them, so
    // every co-op copy's boots were held back ("not worn yet ... is not found").
    CHECK(addr::kBootsWriteFlag == 0x68a50809u);
    CHECK(addr::kBootsWriteFlag != 0x68a52a09u);
}

TEST_CASE("puppet: a quaternion turns into the matrix the reader reads back") {
    const float s = std::sqrt(0.5f);
    for (const CoopPuppet::Quat q : {CoopPuppet::Quat{0, 0, 0, 1}, CoopPuppet::Quat{0, s, 0, s},
                                     CoopPuppet::Quat{0.1f, 0.7f, -0.2f, 0.67f}}) {
        const auto m = CoopPuppet::QuatToMatrix(q);
        coop::host::Mat3 rows{};
        for (int r = 0; r < 3; ++r) {
            for (int c = 0; c < 3; ++c) {
                rows[r][c] = m[r * 3 + c];
            }
        }
        const auto back = coop::host::matrix_to_quaternion(rows);
        REQUIRE(back);
        const double n = std::sqrt(double(q[0]) * q[0] + q[1] * q[1] + q[2] * q[2] + q[3] * q[3]);
        double dot = 0;
        for (int i = 0; i < 4; ++i) dot += (*back)[i] * q[i] / n;
        CHECK(std::fabs(dot) == doctest::Approx(1.0).epsilon(1e-4));
    }
    // Zero gives the identity.
    const auto id = CoopPuppet::QuatToMatrix({0, 0, 0, 0});
    CHECK(id[0] == 1.0f);
    CHECK(id[4] == 1.0f);
    CHECK(id[8] == 1.0f);
}

TEST_CASE("row 430: a name tag takes the drawn copy's place only while that copy was drawn lately") {
    // Owner rc0130: the tag of a carried player floated beside the pair (it stood at the network place while the body
    // was in the hands). A place older than kShownFreshMs (the copy hidden or gone) is not used: the network place.
    const CoopPuppet::ShownAt never{};
    CHECK_FALSE(CoopPuppet::FreshShown(never, 1000).has_value());
    const CoopPuppet::ShownAt at{{1.0f, 2.0f, 3.0f}, 1000};
    REQUIRE(CoopPuppet::FreshShown(at, 1000).has_value());
    CHECK((*CoopPuppet::FreshShown(at, 1000 + CoopPuppet::kShownFreshMs))[1] == 2.0f);
    CHECK_FALSE(CoopPuppet::FreshShown(at, 1001 + CoopPuppet::kShownFreshMs).has_value());
    CHECK_FALSE(CoopPuppet::FreshShown(at, 999).has_value());  // (a clock behind the write: not trusted)
    // No main director drew a copy in this test: nothing, so the tag keeps the network place (co-op idle too).
    CHECK_FALSE(CoopPuppet::ShownPlace(1).has_value());
    CHECK_FALSE(CoopPuppet::ShownPlace(200).has_value());
}

TEST_CASE("row 449: a carrier's name tag goes over the player it holds up, not on them") {
    // Owner (owner-0140): "Player two has player one's name tag above their character." P2's game, P1's real Player
    // holds P2's real Link up over its head (row 419), and P1's tag sat just over P1's head: on P2's Link.
    using CoopPuppet::CarrierTagHead;
    using CoopPuppet::kTagCarriesUs;
    CHECK(CarrierTagHead(1.35f, 0, 1.9f) == 1.35f);                       // carries nobody: their own head
    CHECK(CarrierTagHead(1.35f, kTagCarriesUs, 1.35f) == 1.35f + 1.35f);  // our Link (no tag of its own here)
    CHECK(CarrierTagHead(1.9f, 3, 1.35f) == 1.9f + 1.35f + CoopPuppet::kTagLineRise);  // a copy: over its tag too
    // Who: nothing outside a connected session (co-op idle, solo); our carrier while it HOLDS our Link (not thrown:
    // our Link has flown off); a third game's held carry by its holder.
    CoopPuppet::WatchGamePlaces(false);
    CoopPuppet::SetOurCarrier(1);
    CoopPuppet::SetOurCarry(CoopPuppet::OurCarry::held);
    CHECK(CoopPuppet::CarriedForTag(1) == 0);
    CoopPuppet::WatchGamePlaces(true);
    CoopPuppet::SetOurCarrier(1);
    CoopPuppet::SetOurCarry(CoopPuppet::OurCarry::held);
    CHECK(CoopPuppet::CarriedForTag(1) == kTagCarriesUs);
    CHECK(CoopPuppet::CarriedForTag(2) == 0);
    CHECK(CoopPuppet::CarriedForTag(0) == 0);
    CoopPuppet::SetOurCarry(CoopPuppet::OurCarry::thrown);
    CHECK(CoopPuppet::CarriedForTag(1) == 0);
    CoopPuppet::SetOurCarry(CoopPuppet::OurCarry::none);
    CoopPuppet::SetOurCarrier(0);
    std::array<std::uint8_t, 32> held_by{};
    held_by[3] = 2 + 1;  // player 2 holds player 3
    CoopPuppet::SetThirdHolders(held_by);
    CHECK(CoopPuppet::CarriedForTag(2) == 3);
    CHECK(CoopPuppet::CarriedForTag(3) == 0);
    CoopPuppet::SetThirdHolders({});
    CHECK(CoopPuppet::CarriedForTag(2) == 0);
    CoopPuppet::WatchGamePlaces(false);
}

TEST_CASE("row 423: a copy wanted hidden is made where it is parked, not beside their drawn copy") {
    // rc11 owner A: row 408's hidden spare P194 was made at its player's place and drawn there, unposed, until its first
    // park: a second puppet beside the moving one. Hidden: made kHideDrop under their place; shown: at their place; a
    // real Player hidden: at their place (its own park rule, above, kNativeParkLift).
    struct Case {
        CoopPuppet::Show show;
        std::string actor;
        float y;
    };
    for (const Case& c : {Case{CoopPuppet::Show::hide, "Animal_Cow_LinkHouse", 1.0f - Director::kHideDrop},
                          Case{CoopPuppet::Show::show, "Animal_Cow_LinkHouse", 1.0f},
                          Case{CoopPuppet::Show::hide, std::string(CoopNativePlayer::kNativeChild), 1.0f}}) {
        CAPTURE(c.actor);
        Game g;
        Director d([](const std::string&) {});
        Target t = At(2, 10, 1, -5, c.actor);
        t.show = c.show;
        d.SetInput(Wants({t}));
        const auto calls = Frame(d, g, 100);
        REQUIRE(calls.size() == 2);
        CHECK(calls[1].function == kBase + addr::kCreate);
        CheckPosition(g.guest, kHeap + 0x00, 10, c.y, -5);
    }
}

TEST_CASE("puppet: malloc, create, live, follow, delete") {
    Game g;
    std::vector<std::string> log;
    Director d([&](const std::string& line) { log.push_back(line); });

    // Nothing without a game.
    CHECK(Frame(d, g, 0).empty());

    d.SetInput(Wants({At(2, 10, 1, -5)}));
    auto calls = Frame(d, g, 100);
    REQUIRE(calls.size() == 2);
    CHECK(calls[0].function == kBase + addr::kMalloc);
    CHECK(calls[0].x[0] == block::kSize);
    const Call& create = calls[1];
    CHECK(create.function == kBase + addr::kCreate);
    CHECK(create.x[0] == kManager);
    CHECK(create.x[1] == kHeap + block::kName);
    CHECK(create.x[2] == kHeap + block::kCreateArg);
    const std::uint64_t handle = create.x[3];
    CHECK(handle >= kHeap + block::kHandles);
    CHECK(create.x[4] == 1);
    CHECK(create.x[5] == 0);
    CHECK(create.stack == std::array<std::uint64_t, 4>{});

    // The create argument and the name, as the walker fills them.
    CheckPosition(g.guest, kHeap + 0x00, 10, 1, -5);
    CHECK(g.guest.Get<float>(kHeap + 0x0c) == 1.0f);  // rotation row 0
    CHECK(g.guest.Get<float>(kHeap + 0x1c) == 1.0f);  // row 1, column 1
    CheckPosition(g.guest, kHeap + 0x30, 1, 1, 1);    // scale
    CHECK(g.guest.Get<std::uint64_t>(kHeap + 0x40) == kDefault);
    CHECK(g.guest.Get<std::uint32_t>(kHeap + 0x48) == 0u);
    CHECK(g.guest.Get<std::uint8_t>(kHeap + 0x98) == 1u);
    CHECK(g.guest.Get<std::uint64_t>(kHeap + block::kName) == kHeap + block::kNameText);
    CHECK(g.guest.Get<std::uint32_t>(kHeap + block::kName + 8) == block::kNameCapacity);
    std::array<char, 32> name{};
    g.guest.Read(kHeap + block::kNameText, name.data(), name.size());
    CHECK(std::string(name.data()) == "Animal_Cow_LinkHouse");
    REQUIRE(d.Slots().size() == 1);
    CHECK(d.Slots()[0].phase == Phase::creating);

    // Not there yet: nothing to do, also while the request loads.
    CHECK(Frame(d, g, 200).empty());
    g.Request(handle);
    CHECK(Frame(d, g, 250).empty());
    CHECK(d.Slots()[0].phase == Phase::creating);

    // The request is ready: the actor is taken, as the game does, and the
    // handle slot cleared; then it is live.
    g.Spawn(handle);
    calls = Frame(d, g, 300);
    REQUIRE(calls.size() == 1);
    CHECK(calls[0].function == kBase + addr::kTakeCreated);
    CHECK(calls[0].x[0] == kRequest);
    CHECK(calls[0].x[1] == 1);
    CHECK(calls[0].x[2] == 0);
    CHECK(g.guest.Get<std::uint64_t>(handle) == 0);
    CHECK(Frame(d, g, 310).empty());
    CHECK(d.Slots()[0].phase == Phase::live);
    CHECK(d.Slots()[0].actor == kActor);

    // It follows: the pose is written every frame.
    // (A step under CoopSnap::kSnapM: drawn as given, not eased; issue 194.)
    Target moved = At(2, 10.5f, 1.25f, -5.25f);
    moved.rotation = CoopPuppet::QuatToMatrix({0, std::sqrt(0.5f), 0, std::sqrt(0.5f)});
    d.SetInput(Wants({moved}));
    CHECK(Frame(d, g, 400).empty());
    CheckPosition(g.guest, kActor + addr::kActorPosition, 10.5f, 1.25f, -5.25f);
    CHECK(g.guest.Get<float>(kActor + addr::kActorRotation + 4 * 2) ==
          doctest::Approx(moved.rotation[2]));

    // A moment out of the plan (a stalled peer) deletes nothing, and coming
    // back resets the wait.
    d.SetInput(Wants({}));
    CHECK(Frame(d, g, 410).empty());
    CHECK(Frame(d, g, 410 + Director::kLeaveGraceMs - 1).empty());
    CHECK(d.Slots()[0].phase == Phase::live);
    d.SetInput(Wants({moved}));
    CHECK(Frame(d, g, 2500).empty());

    // The player leaves: after the grace, one delete request, with the actor.
    d.SetInput(Wants({}));
    CHECK(Frame(d, g, 2510).empty());
    calls = Frame(d, g, 2510 + Director::kLeaveGraceMs);
    REQUIRE(calls.size() == 1);
    CHECK(calls[0].function == kBase + addr::kRequestDelete);
    CHECK(calls[0].x[0] == kActor);
    CHECK(calls[0].x[1] == 0);
    CHECK(d.Slots()[0].phase == Phase::deleting);
    g.guest.Set(kActor + addr::kActorState, std::uint32_t{8});
    CHECK(Frame(d, g, 4600).empty());
    CHECK(d.Slots()[0].phase == Phase::idle);

    // Back again: the block is kept, only a create, in a new handle slot.
    d.SetInput(Wants({At(2, 0, 0, 0)}));
    calls = Frame(d, g, 4700);
    REQUIRE(calls.size() == 1);
    CHECK(calls[0].function == kBase + addr::kCreate);
    CHECK(calls[0].x[3] != handle);

    bool spawned = false;
    for (const auto& line : log) {
        spawned = spawned || line.find("spawned") != std::string::npos;
    }
    CHECK(spawned);
}

TEST_CASE("puppet: a scene change deletes what survived it, then creates anew") {
    Game g;
    Director d;
    d.SetInput(Wants({At(1, 0, 0, 0)}, "A"));
    auto calls = Frame(d, g, 0);
    REQUIRE(calls.size() == 2);
    g.Spawn(calls[1].x[3]);
    Frame(d, g, 10);
    Frame(d, g, 15);
    REQUIRE(d.Slots()[0].phase == Phase::live);

    // Loading: no scene, nothing is touched.
    d.SetInput(Wants({}, ""));
    CHECK(Frame(d, g, 20).empty());
    CHECK(d.Slots()[0].phase == Phase::live);

    // The new scene, the actor still alive: delete it first.
    d.SetInput(Wants({At(1, 5, 0, 0)}, "B"));
    calls = Frame(d, g, 30);
    REQUIRE(calls.size() == 1);
    CHECK(calls[0].function == kBase + addr::kRequestDelete);
    g.guest.Set(kActor + addr::kActorState, std::uint32_t{9});
    calls = Frame(d, g, 40);
    REQUIRE(calls.size() == 1);
    CHECK(calls[0].function == kBase + addr::kCreate);
}

TEST_CASE("puppet: a player who changes age gets the other puppet, in the same scene") {
    Game g;
    Director d;
    d.SetInput(Wants({At(1, 0, 0, 0, "CoopPuppet_Child")}));
    auto calls = Frame(d, g, 0);
    REQUIRE(calls.size() == 2);
    g.Spawn(calls[1].x[3]);
    Frame(d, g, 10);
    Frame(d, g, 15);
    REQUIRE(d.Slots()[0].phase == Phase::live);

    // Now an adult: the child puppet is deleted at once, no leave grace.
    d.SetInput(Wants({At(1, 0, 0, 0, "CoopPuppet_Adult")}));
    calls = Frame(d, g, 20);
    REQUIRE(calls.size() == 1);
    CHECK(calls[0].function == kBase + addr::kRequestDelete);
    CHECK(calls[0].x[0] == kActor);
    g.guest.Set(kActor + addr::kActorState, std::uint32_t{9});
    calls = Frame(d, g, 30);
    REQUIRE(calls.size() == 1);
    CHECK(calls[0].function == kBase + addr::kCreate);
    CHECK(d.Slots()[0].actor_name == "CoopPuppet_Adult");
}

TEST_CASE("puppet: a tunic puppet without a Player_ model falls back to the plain one") {
    Game g;
    Director d;
    d.SetInput(Wants({At(1, 0, 0, 0, "CoopPuppet_Adult_Red")}));
    auto calls = Frame(d, g, 0);
    REQUIRE(calls.size() == 2);
    g.Spawn(calls[1].x[3]);  // the fake actor has no skeleton or model
    Frame(d, g, 10);
    Frame(d, g, 15);
    REQUIRE(d.Slots()[0].phase == Phase::live);
    Frame(d, g, 1000);
    CHECK(d.FailedTunics().empty());  // checked only after kTunicModelCheckMs
    Frame(d, g, 15 + Director::kTunicModelCheckMs + 10);
    CHECK(d.FailedTunics() == std::vector<std::string>{"CoopPuppet_Adult_Red"});
}

TEST_CASE("puppet: the plain puppet's model is not checked") {
    Game g;
    Director d;
    d.SetInput(Wants({At(1, 0, 0, 0, "CoopPuppet_Adult")}));
    auto calls = Frame(d, g, 0);
    REQUIRE(calls.size() == 2);
    g.Spawn(calls[1].x[3]);
    for (std::uint64_t t = 10; t < 10000; t += 500) Frame(d, g, t);
    CHECK(d.FailedTunics().empty());
}

TEST_CASE("puppet: a tunic actor that is never made falls back after two timeouts") {
    Game g;
    Director d;
    d.SetInput(Wants({At(1, 0, 0, 0, "CoopPuppet_Child_Blue")}));
    for (std::uint64_t t = 0; t < 2 * (Director::kCreateTimeoutMs + 5000) + 2000; t += 250) {
        Frame(d, g, t);
    }
    CHECK(d.FailedTunics() == std::vector<std::string>{"CoopPuppet_Child_Blue"});
}

TEST_CASE("puppet: a tunic actor the game keeps refusing falls back (an older pack, Hookshot proof 3)") {
    Game g;
    g.create_result = 0;  // the game refuses: no such actor in its ActorInfo
    Director d;
    d.SetInput(Wants({At(1, 0, 0, 0, "CoopPuppet_Child_Blue")}));
    std::uint64_t t = 0;
    for (; t < 60000 && d.FailedTunics().empty(); t += 250) {
        Frame(d, g, t);
    }
    CHECK(d.FailedTunics() == std::vector<std::string>{"CoopPuppet_Child_Blue"});
    // About 3 x 1 s + 3 x 5 s: longer than a load's refusals, well before a minute.
    CHECK(t > 3 * Director::kRefusedRetryMs + 2 * Director::kRefusedSlowMs);
    CHECK(t < 30000);
}

TEST_CASE("puppet: refusals do not cost the plain puppet or a tunic one that is made in time") {
    {
        Game g;
        g.create_result = 0;
        Director d;
        d.SetInput(Wants({At(1, 0, 0, 0, "CoopPuppet_Child")}));
        for (std::uint64_t t = 0; t < 60000; t += 250) Frame(d, g, t);
        CHECK(d.FailedTunics().empty());  // the plain one has nothing to fall back to: it keeps asking
    }
    {
        Game g;
        g.create_result = 0;  // refused while the scene loads ...
        Director d;
        d.SetInput(Wants({At(1, 0, 0, 0, "CoopPuppet_Child_Blue")}));
        std::uint64_t t = 0;
        for (; t < 8000; t += 250) Frame(d, g, t);  // 3 fast refusals and one slow one
        g.create_result = 1;  // ... then accepted (the refusal count starts again)
        for (; t < 8000 + Director::kCreateTimeoutMs; t += 250) Frame(d, g, t);
        CHECK(d.FailedTunics().empty());
        CHECK(d.Slots()[0].actor_name == "CoopPuppet_Child_Blue");
    }
}

namespace {
// The create just asked for (its handle) is dropped by the game (state 4) at `t`; the next create comes 5 s later.
void DropCreate(Director& d, Game& g, const std::vector<Call>& calls, std::uint64_t t) {
    std::uint64_t handle = 0;
    for (const auto& c : calls) {
        if (c.function == kBase + addr::kCreate) handle = c.x[3];
    }
    REQUIRE(handle != 0);
    g.Request(handle);
    g.guest.Set(kRequest, std::uint32_t{addr::kRequestDrop});
    const auto dropped = Frame(d, g, t);
    REQUIRE(dropped.size() == 1);
    CHECK(dropped[0].function == kBase + addr::kDropCreate);
}
}  // namespace

TEST_CASE("puppet: a young lifting copy the game drops 3x switches to its no-lift twin (lift-create-0121-2)") {
    Game g;
    Director d;
    d.SetNoLiftActors({"CoopPuppet_Child_Red_NoLift"});
    d.SetInput(Wants({At(1, 0, 0, 0, "CoopPuppet_Child_Red")}));
    std::uint64_t t = 0;
    for (int drop = 1; drop <= Director::kLiftDropsFallback; ++drop) {
        CHECK(d.FailedLifts().empty());
        DropCreate(d, g, Frame(d, g, t), t + 100);
        t += 5200;
    }
    CHECK(d.FailedLifts() == std::vector<std::string>{"CoopPuppet_Child_Red"});
    // The planner then asks for the twin (the next create is CoopPuppet_Child_Red_NoLift).
    d.SetInput(Wants({At(1, 0, 0, 0, CoopPuppet::NoLiftActor("CoopPuppet_Child_Red"))}));
    const auto calls = Frame(d, g, t);
    REQUIRE(!calls.empty());
    CHECK(d.Slots()[0].actor_name == "CoopPuppet_Child_Red_NoLift");
    // The twin's own drops never count (nothing to fall back to: it keeps asking).
    DropCreate(d, g, calls, t + 100);
    CHECK(d.FailedLifts() == std::vector<std::string>{"CoopPuppet_Child_Red"});
}

TEST_CASE("puppet: no switch without a twin in the pack, or for an actor that was made once") {
    {
        Game g;
        Director d;  // a pack without twins (lifting off, or an older pack)
        d.SetInput(Wants({At(1, 0, 0, 0, "CoopPuppet_Child_Red")}));
        std::uint64_t t = 0;
        for (int drop = 0; drop < 2 * Director::kLiftDropsFallback; ++drop, t += 5200) {
            DropCreate(d, g, Frame(d, g, t), t + 100);
        }
        CHECK(d.FailedLifts().empty());
    }
    {
        Game g;
        Director d;
        d.SetNoLiftActors({"CoopPuppet_Child_NoLift"});
        d.SetInput(Wants({At(1, 0, 0, 0, "CoopPuppet_Child")}));
        auto calls = Frame(d, g, 0);
        REQUIRE(calls.size() == 2);
        g.Spawn(calls[1].x[3]);
        Frame(d, g, 10);
        Frame(d, g, 15);
        REQUIRE(d.Slots()[0].phase == Phase::live);  // taken: the pack's lifting copy works
        g.guest.Set(kActor, kVtable + 0x100);         // gone (a load) ...
        calls = Frame(d, g, 20);
        std::uint64_t t = 20;
        for (int drop = 0; drop < 2 * Director::kLiftDropsFallback; ++drop) {  // ... and dropped while it loads
            DropCreate(d, g, calls, t + 100);
            t += 5200;
            calls = Frame(d, g, t);
        }
        CHECK(d.FailedLifts().empty());
    }
}

TEST_CASE("puppet: the no-lift twin's name, and the pack's twins") {
    CHECK(CoopPuppet::NoLiftActor("CoopPuppet_Child") == "CoopPuppet_Child_NoLift");
    CHECK(CoopPuppet::NoLiftActor("CoopPuppet_ChildQuiet_Red") == "CoopPuppet_ChildQuiet_Red_NoLift");
    CHECK(CoopPuppet::NoLiftActor("CoopPuppet_Child_C007") == "CoopPuppet_Child_C007_NoLift");
    CHECK(CoopPuppet::NoLiftActor("CoopPuppet_Child_Pvp") == "CoopPuppet_Child_NoLift_Pvp");  // build.py's order
    CHECK(CoopPuppet::NoLiftActor("CoopPuppet_Child_NoLift") == "CoopPuppet_Child_NoLift");
    CHECK(CoopPvpNative::PvpActor(CoopPuppet::NoLiftActor("CoopPuppet_Child_Red")) ==
          CoopPuppet::NoLiftActor(CoopPvpNative::PvpActor("CoopPuppet_Child_Red")));
    CHECK(CoopPvpNative::IsPvpActor(CoopPuppet::NoLiftActor("CoopPuppet_Child_Pvp")));
    CHECK(CoopPuppet::IsNoLiftActor("CoopPuppet_Child_NoLift_Pvp"));
    CHECK_FALSE(CoopPuppet::IsNoLiftActor("CoopPuppet_Child_Red"));
    CHECK_FALSE(CoopPuppet::IsNoLiftActor("_NoLift"));
    // A character's twin is the same character (its look), never a character of its own in the pack's list.
    CHECK(CoopPuppet::IsCharacterActor("CoopPuppet_Child_C007_NoLift"));
    CHECK(CoopPuppet::IsCharacterActor("CoopPuppet_Child_C007_NoLift_Pvp"));
    const std::string manifest =
        R"({"actors": [{"actor": "CoopPuppet_Child_Red", "liftable": {}}, {"actor": "CoopPuppet_Child_Red_NoLift",)"
        R"( "no_lift_of": "CoopPuppet_Child_Red"}, {"actor": "CoopPuppet_Child_C007"},)"
        R"( {"actor": "CoopPuppet_Child_C007_NoLift", "no_lift_of": "CoopPuppet_Child_C007"}, {"actor": "CoopPuppet_Adult"}]})";
    CHECK(CoopPuppet::PackNoLiftActors(manifest) ==
          std::vector<std::string>{"CoopPuppet_Child_C007_NoLift", "CoopPuppet_Child_Red_NoLift"});
    CHECK(CoopPuppet::PackCharacterActors(manifest) == std::vector<std::string>{"CoopPuppet_Child_C007"});
    CHECK(CoopPuppet::PackNoLiftActors(R"({"actors": [{"actor": "CoopPuppet_Child"}]})").empty());
}

TEST_CASE("puppet: the planner shows a player whose lifting copy failed on its no-lift twin") {
    CoopPuppet::Planner p;
    std::vector<CoopPuppet::Remote> remotes(1);
    remotes[0].number = 2;
    remotes[0].scene = "Kokiri";
    remotes[0].color = 0xFF3030u;
    auto in = p.Plan(0x8000000, std::string("Kokiri"), CoopPuppet::Vec3{0, 0, 0}, false, remotes, 1000);
    REQUIRE(in.targets.size() == 1);
    const std::string lifting = in.targets[0].actor;
    CHECK(lifting == "CoopPuppet_Child_Red");
    p.SetFailedLifts({lifting});
    in = p.Plan(0x8000000, std::string("Kokiri"), CoopPuppet::Vec3{0, 0, 0}, false, remotes, 1100);
    REQUIRE(in.targets.size() == 1);
    CHECK(in.targets[0].actor == "CoopPuppet_Child_Red_NoLift");
}

TEST_CASE("puppet: a carry twin the game drops turns the carried pose off for the session (row 7)") {
    Game g;
    Director d;
    d.SetCarryActors({"CoopPuppet_Child_Red_Carry"});
    d.SetNoLiftActors({"CoopPuppet_Child_Red_NoLift"});
    d.SetInput(Wants({At(1, 0, 0, 0, "CoopPuppet_Child_Red_Carry")}));
    CHECK_FALSE(d.CarryOff());
    DropCreate(d, g, Frame(d, g, 0), 100);
    CHECK(d.CarryOff());                 // the first drop: no carry twin was ever made
    CHECK(d.FailedLifts().empty());      // ... and it never counts as the lifting copy's drop
    // A plain copy's drops do not touch the carry switch.
    Game g2;
    Director d2;
    d2.SetCarryActors({"CoopPuppet_Child_Red_Carry"});
    d2.SetInput(Wants({At(1, 0, 0, 0, "CoopPuppet_Child_Red")}));
    DropCreate(d2, g2, Frame(d2, g2, 0), 100);
    CHECK_FALSE(d2.CarryOff());
}

TEST_CASE("puppet: a carry twin made once never turns the pose off (a later drop is a load's)") {
    Game g;
    Director d;
    d.SetCarryActors({"CoopPuppet_Child_Carry"});
    d.SetInput(Wants({At(1, 0, 0, 0, "CoopPuppet_Child_Carry")}));
    auto calls = Frame(d, g, 0);
    REQUIRE(calls.size() == 2);
    g.Spawn(calls[1].x[3]);
    Frame(d, g, 10);
    Frame(d, g, 15);
    REQUIRE(d.Slots()[0].phase == Phase::live);
    g.guest.Set(kActor, kVtable + 0x100);  // gone (a load) ...
    calls = Frame(d, g, 20);
    DropCreate(d, g, calls, 120);         // ... and dropped while it loads
    CHECK_FALSE(d.CarryOff());
}

TEST_CASE("puppet: a carry twin the game keeps refusing turns the pose off") {
    Game g;
    Director d;
    d.SetCarryActors({"CoopPuppet_Child_Carry"});
    d.SetInput(Wants({At(1, 0, 0, 0, "CoopPuppet_Child_Carry")}));
    g.create_result = 0;
    std::uint64_t t = 0;
    for (; t < 4000 && !d.CarryOff(); t += 250) Frame(d, g, t);
    CHECK(d.CarryOff());
}

TEST_CASE("puppet: the carry twin's name, and the pack's carry twins") {
    CHECK(CoopPuppet::CarryActor("CoopPuppet_Child") == "CoopPuppet_Child_Carry");
    CHECK(CoopPuppet::CarryActor("CoopPuppet_ChildQuiet_Red") == "CoopPuppet_ChildQuiet_Red_Carry");
    CHECK(CoopPuppet::CarryActor("CoopPuppet_Child_Pvp") == "CoopPuppet_Child_Carry_Pvp");  // build.py's order
    CHECK(CoopPuppet::CarryActor("CoopPuppet_Child_Carry") == "CoopPuppet_Child_Carry");
    CHECK(CoopPvpNative::PvpActor(CoopPuppet::CarryActor("CoopPuppet_Child_Red")) ==
          CoopPuppet::CarryActor(CoopPvpNative::PvpActor("CoopPuppet_Child_Red")));
    CHECK(CoopPvpNative::IsPvpActor(CoopPuppet::CarryActor("CoopPuppet_Child_Pvp")));
    CHECK(CoopPuppet::IsCarryActor("CoopPuppet_Child_Carry_Pvp"));
    CHECK_FALSE(CoopPuppet::IsCarryActor("CoopPuppet_Child_Red"));
    CHECK_FALSE(CoopPuppet::IsCarryActor("CoopPuppet_Child_NoLift"));
    CHECK_FALSE(CoopPuppet::IsNoLiftActor("CoopPuppet_Child_Carry"));
    CHECK_FALSE(CoopPuppet::IsCarryActor("_Carry"));
    CHECK(CoopPuppet::IsCharacterActor("CoopPuppet_Child_C007_Carry"));
    CHECK(CoopPuppet::IsCharacterActor("CoopPuppet_Child_C007_Carry_Pvp"));
    const std::string manifest =
        R"({"actors": [{"actor": "CoopPuppet_Child_Red", "liftable": {}}, {"actor": "CoopPuppet_Child_Red_Carry",)"
        R"( "carry_of": "CoopPuppet_Child_Red"}, {"actor": "CoopPuppet_Child_C007"},)"
        R"( {"actor": "CoopPuppet_Child_C007_Carry", "carry_of": "CoopPuppet_Child_C007"}, {"actor": "CoopPuppet_Adult"}]})";
    CHECK(CoopPuppet::PackCarryActors(manifest) ==
          std::vector<std::string>{"CoopPuppet_Child_C007_Carry", "CoopPuppet_Child_Red_Carry"});
    CHECK(CoopPuppet::PackCharacterActors(manifest) == std::vector<std::string>{"CoopPuppet_Child_C007"});
    CHECK(CoopPuppet::PackNoLiftActors(manifest).empty());
    CHECK(CoopPuppet::PackCarryActors(R"({"actors": [{"actor": "CoopPuppet_Child"}]})").empty());
}

TEST_CASE("puppet: the planner shows a young player on the carry twin, the copy once carry is off") {
    CoopPuppet::PlannerSettings s;
    s.carry_actors = {"CoopPuppet_Child_Red_Carry"};
    CoopPuppet::Planner p(s);
    std::vector<CoopPuppet::Remote> remotes(1);
    remotes[0].number = 2;
    remotes[0].scene = "Kokiri";
    remotes[0].color = 0xFF3030u;
    auto in = p.Plan(0x8000000, std::string("Kokiri"), CoopPuppet::Vec3{0, 0, 0}, false, remotes, 1000);
    REQUIRE(in.targets.size() == 1);
    CHECK(in.targets[0].actor == "CoopPuppet_Child_Red_Carry");
    p.SetCarryOff(true);
    in = p.Plan(0x8000000, std::string("Kokiri"), CoopPuppet::Vec3{0, 0, 0}, false, remotes, 1100);
    REQUIRE(in.targets.size() == 1);
    CHECK(in.targets[0].actor == "CoopPuppet_Child_Red");
    // A failed lift wins: the no-lift twin, never a carry twin.
    p.SetCarryOff(false);
    p.SetFailedLifts({"CoopPuppet_Child_Red"});
    in = p.Plan(0x8000000, std::string("Kokiri"), CoopPuppet::Vec3{0, 0, 0}, false, remotes, 1200);
    REQUIRE(in.targets.size() == 1);
    CHECK(in.targets[0].actor == "CoopPuppet_Child_Red_NoLift");
    // An adult player: no carry twin in the pack, the plain copy.
    remotes[0].adult = true;
    in = p.Plan(0x8000000, std::string("Kokiri"), CoopPuppet::Vec3{0, 0, 0}, false, remotes, 1300);
    REQUIRE(in.targets.size() == 1);
    CHECK_FALSE(CoopPuppet::IsCarryActor(in.targets[0].actor));
}

TEST_CASE("puppet: an engine-deleted actor is noticed and created again") {
    Game g;
    Director d;
    d.SetInput(Wants({At(1, 0, 0, 0)}));
    auto calls = Frame(d, g, 0);
    g.Spawn(calls[1].x[3]);
    Frame(d, g, 10);
    Frame(d, g, 15);
    REQUIRE(d.Slots()[0].phase == Phase::live);
    // Freed and reused for something else (another vtable): gone.
    g.guest.Set(kActor, kVtable + 0x100);
    CHECK(Frame(d, g, 20).size() == 1);  // gone, and at once a new create
    CHECK(d.Slots()[0].phase == Phase::creating);
}

TEST_CASE("puppet: a failed or dropped request is cleared and tried again") {
    Game g;
    Director d;
    d.SetInput(Wants({At(1, 0, 0, 0)}));
    auto calls = Frame(d, g, 0);
    const std::uint64_t handle = calls[1].x[3];
    g.Request(handle);
    g.guest.Set(kRequest, std::uint32_t{5});
    CHECK(Frame(d, g, 10).empty());
    CHECK(d.Slots()[0].phase == Phase::idle);
    CHECK(g.guest.Get<std::uint64_t>(handle) == 0);

    calls = Frame(d, g, 5100);
    REQUIRE(calls.size() == 1);
    const std::uint64_t again = calls[0].x[3];
    g.Request(again);
    g.guest.Set(kRequest, std::uint32_t{addr::kRequestDrop});
    calls = Frame(d, g, 5200);
    REQUIRE(calls.size() == 1);
    CHECK(calls[0].function == kBase + addr::kDropCreate);
    CHECK(calls[0].x[0] == kRequest);
    CHECK(d.Slots()[0].phase == Phase::idle);
    CHECK(g.guest.Get<std::uint64_t>(again) == 0);
}

TEST_CASE("puppet: a call the cave did not make is undone next frame") {
    Game g;
    Director d;
    d.SetInput(Wants({At(1, 0, 0, 0)}));
    auto first = d.Step(g.guest, false, 0, 0);
    REQUIRE(first);
    CHECK(d.Slots()[0].phase == Phase::allocating);
    // Next frame, with no result: the malloc is asked again.
    auto again = d.Step(g.guest, false, 0, 10);
    REQUIRE(again);
    CHECK(again->function == kBase + addr::kMalloc);
}

TEST_CASE("puppet: a create that never arrives is tried again later") {
    Game g;
    Director d;
    d.SetInput(Wants({At(1, 0, 0, 0)}));
    Frame(d, g, 0);
    CHECK(Frame(d, g, Director::kCreateTimeoutMs + 1).empty());
    CHECK(d.Slots()[0].phase == Phase::idle);
    CHECK(Frame(d, g, Director::kCreateTimeoutMs + 100).empty());  // waits 5 s
    const auto calls = Frame(d, g, Director::kCreateTimeoutMs + 6000);
    REQUIRE(calls.size() == 1);
    CHECK(calls[0].function == kBase + addr::kCreate);
}

TEST_CASE("puppet: a create the old scene asked for ends at the scene change and is made again at once (rc14 B1)") {
    Game g;
    std::vector<std::string> log;
    Director d([&](const std::string& line) { log.push_back(line); });
    d.SetInput(Wants({At(1, 0, 0, 0)}, "Graveyard_Child"));
    auto calls = Frame(d, g, 0);
    REQUIRE(calls.size() == 2);  // block, then the create (never landed: the warp's load ends it)
    const std::uint64_t old_handle = calls[1].x[3];
    REQUIRE(d.Slots()[0].phase == Phase::creating);
    Frame(d, g, 500);
    // The load (no scene), then the new scene with the player there.
    d.SetInput(Wants({}, ""));
    CHECK(Frame(d, g, 1000).empty());
    CHECK(d.Slots()[0].phase == Phase::creating);  // a load alone ends nothing
    d.SetInput(Wants({At(1, 5, 0, 0)}, "KakarikoVillage_Child"));
    std::uint64_t t = 3000;
    std::uint64_t made_at = 0;
    std::uint64_t new_handle = 0;
    for (; t < 3000 + Director::kCreateTimeoutMs && made_at == 0; t += 250) {
        for (const auto& c : Frame(d, g, t)) {
            if (c.function == kBase + addr::kCreate) {
                made_at = t;
                new_handle = c.x[3];
            }
        }
    }
    REQUIRE(made_at != 0);
    CHECK(made_at < 3000 + 5000);  // not after the 10 s timeout nor its 5 s retry wait
    CHECK(new_handle != old_handle);
    CHECK(g.guest.Get<std::uint64_t>(old_handle) == 0);  // the old request forgotten (LateStep)
    bool timed_out = false, ended = false;
    for (const auto& line : log) {
        timed_out = timed_out || line.find("not spawned after") != std::string::npos;
        ended = ended || line.find("not made before the scene changed") != std::string::npos;
    }
    CHECK_FALSE(timed_out);
    CHECK(ended);
}

TEST_CASE("puppet: no more than the frame's limit of calls") {
    Game g;
    Director d;
    std::vector<Target> many;
    for (std::uint8_t n = 0; n < 10; ++n) many.push_back(At(n, 0, 0, 0));
    d.SetInput(Wants(many));
    CHECK(Frame(d, g, 0).size() == Director::kMaxCallsPerFrame);
}

TEST_CASE("puppet planner: remote players in this scene, and the debug puppet") {
    CoopPuppet::PlannerSettings s;
    s.debug = true;
    CoopPuppet::Planner p(s);
    std::vector<CoopPuppet::Remote> remotes(3);
    remotes[0].number = 2;
    remotes[0].scene = "Kokiri";
    remotes[0].position = {1, 2, 3};
    remotes[0].rotation = CoopPuppet::Quat{0, 1, 0, 0};
    remotes[1].number = 3;
    remotes[1].scene = "Field";  // another scene
    remotes[2].number = 4;
    remotes[2].scene = "Kokiri";
    remotes[2].fade = 0.0f;  // faded out

    // No game: nothing.
    CHECK(p.Plan(0, std::string("Kokiri"), CoopPuppet::Vec3{0, 0, 0}, false, remotes, 0).main_base == 0);

    auto in = p.Plan(kBase, std::string("Kokiri"), CoopPuppet::Vec3{10, 0, 10}, false, remotes, 1000);
    REQUIRE(in.targets.size() == 1);  // the debug puppet waits for the delay
    CHECK(in.targets[0].number == 2);
    CHECK(in.targets[0].actor == "CoopPuppet_Child_Red");  // by age, player 2 red
    CHECK(in.targets[0].rotation[0] == doctest::Approx(-1.0f));  // half a turn about y

    in = p.Plan(kBase, std::string("Kokiri"), CoopPuppet::Vec3{10, 0, 10}, false, remotes, 4000);
    REQUIRE(in.targets.size() == 2);
    CHECK(in.targets[1].number == 0);
    CHECK(in.targets[1].position == CoopPuppet::Vec3{12, 0, 10});
    // It stays where it was put while you walk.
    in = p.Plan(kBase, std::string("Kokiri"), CoopPuppet::Vec3{20, 0, 10}, false, remotes, 5000);
    CHECK(in.targets[1].position == CoopPuppet::Vec3{12, 0, 10});

    // A new scene starts the delay again; an unknown scene plans nothing.
    in = p.Plan(kBase, std::string("Field"), CoopPuppet::Vec3{0, 0, 0}, false, remotes, 6000);
    REQUIRE(in.targets.size() == 1);
    CHECK(in.targets[0].number == 3);
    CHECK(p.Plan(kBase, std::nullopt, CoopPuppet::Vec3{0, 0, 0}, false, remotes, 7000).targets.empty());
}

namespace {
// The AS chain of kActor (actor +0x270, +0x40, +0x18, +0x18), with one slot
// whose frame is `frame`.
constexpr std::uint64_t kAs = 0x500000000;
constexpr std::uint64_t kController = kAs + 0x100;
constexpr std::uint64_t kSlot0 = kAs + 0x200;
void GiveAnimation(Game& g, float frame) {
    g.guest.Map(kAs, 0x1000);
    g.guest.Set(kActor + 0x270, kAs);
    g.guest.Set(kAs + 0x40, kAs + 0x40);
    g.guest.Set(kAs + 0x40 + 0x18, kAs + 0x80);
    g.guest.Set(kAs + 0x80 + 0x18, kController);
    g.guest.Set(kController + addr::kSlotCount, std::int32_t{1});
    g.guest.Set(kController + addr::kSlots, kAs + 0x300);
    g.guest.Set(kAs + 0x300, kSlot0);
    g.guest.Set(kSlot0 + addr::kSlotFrame, frame);
}

Target Playing(std::string name, float frame, std::uint32_t serial,
               CoopPuppet::Show show = CoopPuppet::Show::show) {
    Target t = At(1, 4, 5, 6);
    t.anim = CoopPuppet::Anim{std::move(name), frame, 1.5f};
    t.anim_serial = serial;
    t.show = show;
    return t;
}

// A live puppet P1 at frame 15.
void MakeLive(Director& d, Game& g) {
    d.SetInput(Wants({At(1, 4, 5, 6)}));
    auto calls = Frame(d, g, 0);
    REQUIRE(calls.size() == 2);
    g.Spawn(calls[1].x[3]);
    Frame(d, g, 10);
    Frame(d, g, 15);
    REQUIRE(d.Slots()[0].phase == Phase::live);
}
}  // namespace

TEST_CASE("puppet animation: play the command, set its frame, correct only when far off") {
    Game g;
    std::vector<std::string> log;
    Director d([&](const std::string& line) { log.push_back(line); }, false, true);
    MakeLive(d, g);
    // No AS chain yet: nothing to play on.
    d.SetInput(Wants({Playing("Wait", 4.0f, 1)}));
    CHECK(Frame(d, g, 20).empty());
    // owner8 boomerang stun: nothing played yet, but the slot view carries their command (what CoopColors::ShownAnim
    // reads first)
    CHECK(d.Slots()[0].anim_name.empty());
    CHECK(d.Slots()[0].their_anim == "Wait");

    GiveAnimation(g, 0.0f);
    auto calls = Frame(d, g, 30);
    REQUIRE(calls.size() == 2);
    CHECK(calls[0].function == kBase + addr::kPlayAs);
    const std::uint64_t request = calls[0].x[0];
    CHECK(request == kHeap + block::kPlayRequest);
    CHECK(g.guest.Get<std::uint64_t>(request + 0x00) == kActor);
    const auto name_at = g.guest.Get<std::uint64_t>(request + 0x08);
    CHECK(name_at == kHeap + block::kAnimText);
    std::array<char, block::kAnimCapacity> name{};
    REQUIRE(g.guest.Read(name_at, name.data(), name.size()));
    CHECK(std::string(name.data()) == "Wait");
    CHECK(g.guest.Get<std::int32_t>(request + 0x10) == 0);
    CHECK(g.guest.Get<float>(request + 0x14) == 1.5f);
    CHECK(g.guest.Get<float>(request + 0x18) == -1.0f);
    CHECK(g.guest.Get<float>(request + 0x1c) == -1.0f);
    CHECK(g.guest.Get<std::uint8_t>(request + 0x20) == 0u);
    CHECK(g.guest.Get<std::uint64_t>(request + 0x28) == 0u);
    CHECK(d.Slots()[0].anim_name == "Wait");
    // Then, in the same frame, the received frame set on slot 0.
    CHECK(calls[1].function == kBase + addr::kSetAsFrame);
    CHECK(calls[1].x[0] == kController);
    CHECK(calls[1].x[1] == 0u);
    CHECK(calls[1].s0 == 4.0f);
    CHECK(Frame(d, g, 40).empty());
    g.guest.Set(kSlot0 + addr::kSlotFrame, 6.0f);  // the game plays it on
    CHECK(Frame(d, g, 50).empty());

    // A new sample close to the puppet's frame: left alone. Far off: set.
    d.SetInput(Wants({Playing("Wait", 7.0f, 2)}));
    CHECK(Frame(d, g, 60).empty());
    d.SetInput(Wants({Playing("Wait", 20.0f, 3)}));
    calls = Frame(d, g, 70);
    REQUIRE(calls.size() == 1);
    CHECK(calls[0].s0 == 20.0f);
    CHECK(Frame(d, g, 80).empty());

    // A new command goes in the other name buffer.
    d.SetInput(Wants({Playing("Run", 1.0f, 4)}));
    calls = Frame(d, g, 90);
    REQUIRE(calls.size() == 2);
    CHECK(calls[0].function == kBase + addr::kPlayAs);
    CHECK(g.guest.Get<std::uint64_t>(request + 0x08) ==
          kHeap + block::kAnimText + block::kAnimCapacity);
    CHECK(d.Slots()[0].anim_name == "Run");
    CHECK(g.guest.Get<float>(request + 0x1c) == -1.0f);  // a playing command: the game's own fade-in

    // crawl-adult-pose: a sender's held pose (a downed adult's DamageLStand at rate 0, frame 0) is played with
    // ForceFadeInFrame 0: at rate 0 the game's fade-in from the copy's pose before never finishes (rc17j: the
    // downed adult knelt between standing and lying).
    Target held = Playing("DamageLStand", 0.0f, 6);
    held.anim->rate = 0.0f;
    d.SetInput(Wants({held}));
    calls = Frame(d, g, 95);
    REQUIRE_FALSE(calls.empty());
    CHECK(calls[0].function == kBase + addr::kPlayAs);
    CHECK(d.Slots()[0].anim_name == "DamageLStand");
    CHECK(g.guest.Get<float>(request + 0x14) == 0.0f);
    CHECK(g.guest.Get<float>(request + 0x18) == -1.0f);  // the slot's default morph is not changed
    CHECK(g.guest.Get<float>(request + 0x1c) == 0.0f);
    // Playing again afterwards: the default fade-in again.
    d.SetInput(Wants({Playing("Run", 1.0f, 7)}));
    calls = Frame(d, g, 97);
    REQUIRE_FALSE(calls.empty());
    CHECK(g.guest.Get<float>(request + 0x1c) == -1.0f);
    CHECK(d.Slots()[0].anim_name == "Run");

    // A name too long for the buffer is not played.
    d.SetInput(Wants({Playing(std::string(block::kAnimCapacity, 'x'), 1.0f, 5)}));
    CHECK(Frame(d, g, 100).empty());
    CHECK(d.Slots()[0].anim_name == "Run");
}

TEST_CASE("puppet animation: the backstop plays their command again when the puppet's own slot 0 left it (puppet-anim)") {
    Game g;
    std::vector<std::string> log;
    Director d([&](const std::string& line) { log.push_back(line); }, false, false);
    MakeLive(d, g);
    GiveAnimation(g, 0.0f);
    d.SetInput(Wants({Playing("Wait", 4.0f, 1)}));
    auto calls = Frame(d, g, 1000);
    REQUIRE(calls.size() == 2);
    REQUIRE(calls[0].function == kBase + addr::kPlayAs);
    const std::uint64_t played = g.guest.Get<std::uint64_t>(calls[0].x[0] + 0x08);
    // The game took it: slot 0 names the command we played.
    g.guest.Set(kSlot0 + addr::kSlotName, played);
    for (std::uint64_t ms = 2000; ms <= 6000; ms += 500) {
        CHECK(Frame(d, g, ms).empty());  // the same command: nothing to do
    }
    // The puppet's own animation moved on to another command (a one-shot ended, a play
    // dropped). One read finding it is not enough; the second, kBackstopMs on, plays theirs.
    const std::uint64_t other = kAs + 0x800;
    const char fall[] = "Fall";
    for (std::size_t i = 0; i < sizeof(fall); ++i) {
        g.guest.Set(other + i, static_cast<std::uint8_t>(fall[i]));
    }
    g.guest.Set(kSlot0 + addr::kSlotName, other);
    CHECK(Frame(d, g, 7000).empty());
    calls = Frame(d, g, 7000 + Director::kBackstopMs);
    REQUIRE(calls.size() == 2);
    CHECK(calls[0].function == kBase + addr::kPlayAs);
    CHECK(calls[1].function == kBase + addr::kSetAsFrame);
    CHECK(d.Slots()[0].anim_name == "Wait");
    REQUIRE_FALSE(log.empty());
    bool said = false;
    for (const auto& l : log) said = said || l.find("backstop: its own animation is 'Fall', not 'Wait'") != std::string::npos;
    CHECK(said);
}

TEST_CASE("puppet animation: the other slots synced from slot 0, pose request written") {
    Game g;
    Director d;
    MakeLive(d, g);
    GiveAnimation(g, 0.0f);
    g.guest.Set(kController + addr::kSlotCount, std::int32_t{3});
    d.SetInput(Wants({Playing("Wait", 4.0f, 1)}));
    auto calls = Frame(d, g, 20);
    REQUIRE(calls.size() == 4);
    CHECK(calls[0].function == kBase + addr::kPlayAs);
    CHECK(calls[1].function == kBase + addr::kSetAsFrame);
    for (std::size_t i = 2; i < 4; ++i) {
        CHECK(calls[i].function == kBase + addr::kSyncAsSlot);
        CHECK(calls[i].x[0] == kActor);
        CHECK(calls[i].x[1] == 0u);
        CHECK(calls[i].x[2] == i - 1);
    }
    CHECK(Frame(d, g, 30).empty());
    // The pending transform carries the pose too, so the actor's calc keeps it.
    CheckPosition(g.guest, kActor + addr::kActorPositionRequest, 4, 5, 6);
    CHECK(g.guest.Get<float>(kActor + addr::kActorRotationRequest) ==
          g.guest.Get<float>(kActor + addr::kActorRotation));

    // A new command syncs them again.
    d.SetInput(Wants({Playing("Run", 1.0f, 2)}));
    calls = Frame(d, g, 40);
    REQUIRE(calls.size() == 4);
    CHECK(calls[3].function == kBase + addr::kSyncAsSlot);
}

TEST_CASE("puppet gear: each known piece worn once, on its own name cell") {
    Game g;
    Director d;
    MakeLive(d, g);
    constexpr std::uint64_t kParts = 0x500000000;
    constexpr std::uint64_t kEu = kParts + 0x800;
    Target t = At(1, 4, 5, 6);
    t.gear[0] = "Weapon_Sword_Kokiri";
    t.gear[1] = "Weapon_Shield_Deku";
    t.gear[2] = "";  // nothing: left as it is
    d.SetInput(Wants({t}));
    CHECK(Frame(d, g, 20).empty());  // no EquipmentUser yet
    g.guest.Map(kParts, 0x1000);
    g.guest.Set(kActor + addr::kActorParts, kParts);
    g.guest.Set(kParts + addr::kPartsEquipmentUser, kEu);
    auto calls = Frame(d, g, 30);
    REQUIRE(calls.size() == 2);
    for (std::size_t i = 0; i < 2; ++i) {
        CHECK(calls[i].function == kBase + addr::kEquip);
        CHECK(calls[i].x[0] == kEu);
        CHECK(calls[i].x[1] == CoopPuppet::kGearKinds[i]);
        CHECK(calls[i].x[2] == kHeap + block::kGearPtr + 8 * i);
        CHECK(calls[i].x[3] == 2u);
        CHECK(calls[i].x[4] == 0xFFFFFFFFu);
        CHECK(calls[i].x[5] == 1u);
        const auto text = g.guest.Get<std::uint64_t>(calls[i].x[2]);
        CHECK(text == kHeap + block::kGearText + block::kGearCapacity * i);
        std::array<char, block::kGearCapacity> name{};
        g.guest.Read(text, name.data(), name.size());
        CHECK(std::string(name.data()) == *t.gear[i]);
    }
    CHECK(Frame(d, g, 40).empty());  // worn: not again
    t.gear[1] = "Weapon_Shield_Hylian";
    d.SetInput(Wants({t}));
    calls = Frame(d, g, 50);
    REQUIRE(calls.size() == 1);
    CHECK(calls[0].x[1] == 6u);
}


// Looks G3 (review-looks-0130, A #105): the game's boots equip sets our save's PlayerStatus Bool
// addr::kBootsWriteFlag (its get reads the live byte; 0 -> a push into the Bool queue) whoever wears the boots. A
// co-op copy (puppet, donor, real Player: the same Equip) still wears their boots, and the game never writes: the
// call carries that live byte as hold_one, and the runtime's guard (CoopCallers::Invoke, as Hookshot's RunCalls
// makes every call) makes it read 1 around the game call alone. The fake below does what the game's call does.
TEST_CASE("puppet gear: a friend's boots are worn and our save's Bool is never written (the game's boots equip)") {
    Game g;
    std::vector<std::string> log;
    Director d([&](const std::string& line) { log.push_back(line); });
    MakeLive(d, g);
    constexpr std::uint64_t kParts = 0x500000000;
    constexpr std::uint64_t kEu = kParts + 0x800;
    g.guest.Map(kParts, 0x1000);
    g.guest.Set(kActor + addr::kActorParts, kParts);
    g.guest.Set(kParts + addr::kPartsEquipmentUser, kEu);
    Target t = At(1, 4, 5, 6);
    t.gear[0] = "Weapon_Sword_Kokiri";
    t.gear[4] = "Armor_Adult_Lower_Boots_Iron";
    // One frame with the game's equip as f_7101013f20 has it for kind 9: the live byte 0 -> "set true" (counted).
    int game_writes = 0;
    std::vector<std::uint8_t> live_at_boots;
    const auto game = [&](const Call& c) {
        if (c.function == kBase + addr::kEquip && c.x[1] == addr::kBootsKind) {
            const auto live = g.guest.Get<std::uint8_t>(Game::kBootsLive);
            live_at_boots.push_back(live);
            if (live == 0) ++game_writes;
        }
        return std::optional<std::uint64_t>(1);
    };
    const auto frame = [&](std::uint64_t now) {
        std::vector<Call> calls;
        auto call = d.Step(g.guest, false, 0, now);
        while (call) {
            calls.push_back(*call);
            const bool boots = call->function == kBase + addr::kEquip && call->x[1] == addr::kBootsKind;
            CHECK(call->hold_one == (boots ? Game::kBootsLive : 0u));
            const auto x0 = CoopCallers::Invoke(g.guest, *call, game);
            REQUIRE(x0);
            call = d.Step(g.guest, true, *x0, now);
            REQUIRE(calls.size() < 16);
        }
        return calls;
    };
    const auto boots_calls = [](const std::vector<Call>& calls) {
        return std::count_if(calls.begin(), calls.end(), [](const Call& c) {
            return c.function == kBase + addr::kEquip && c.x[1] == addr::kBootsKind;
        });
    };
    SUBCASE("our Bool false (we never wore boots): their boots are worn, the game writes nothing, ours stays false") {
        g.BootsFlag(false);
        d.SetInput(Wants({t}));
        g.guest.writes.clear();
        const auto calls = frame(30);
        CHECK(calls.size() == 2);
        CHECK(boots_calls(calls) == 1);
        REQUIRE(live_at_boots.size() == 1);
        CHECK(live_at_boots[0] == 1);
        CHECK(game_writes == 0);
        CHECK(g.guest.Get<std::uint8_t>(Game::kBootsLive) == 0);       // back at once
        CHECK(g.guest.Get<std::uint8_t>(Game::kBootsLive + 1) == 0);   // the saved copy: never touched
        for (const auto& [at, size] : g.guest.writes) {
            // Of the GameData only the live byte (no saved copy, no queue, no mask, no change ring).
            const bool game_data = at + size > Game::kGameData && at < Game::kGameData + 0x3000;
            CHECK((!game_data || (at == Game::kBootsLive && size == 1)));
        }
        for (std::uint64_t now = 63; now < 1000; now += 33) CHECK(frame(now).empty());   // worn: not again
        CHECK(game_writes == 0);
        CHECK(g.guest.Get<std::uint8_t>(Game::kBootsLive) == 0);
    }
    SUBCASE("our Bool false, the call made the old way (no guard): the fake counts the game's write") {
        g.BootsFlag(false);   // (what be9fe1b36 did for every puppet and donor with boots)
        d.SetInput(Wants({t}));
        auto call = d.Step(g.guest, false, 0, 30);
        while (call) {
            game(*call);
            call = d.Step(g.guest, true, 1, 30);
        }
        CHECK(game_writes == 1);
    }
    SUBCASE("our Bool true: worn, the live byte left alone") {
        d.SetInput(Wants({t}));
        g.guest.writes.clear();
        CHECK(boots_calls(frame(30)) == 1);
        CHECK(game_writes == 0);
        CHECK(std::none_of(g.guest.writes.begin(), g.guest.writes.end(),
                           [](const auto& w) { return w.first == Game::kBootsLive; }));
        CHECK(g.guest.Get<std::uint8_t>(Game::kBootsLive) == 1);
    }
    SUBCASE("no GameData manager (the Bool not found): no boots yet, said once, the sword worn") {
        g.BootsFlag(std::nullopt);
        d.SetInput(Wants({t}));
        const auto calls = frame(30);
        CHECK(calls.size() == 1);
        CHECK(boots_calls(calls) == 0);
        frame(63);
        CHECK(std::count_if(log.begin(), log.end(), [](const std::string& l) {
                  return l.find("boots 'Armor_Adult_Lower_Boots_Iron' not worn yet") != std::string::npos;
              }) == 1);
        g.BootsFlag(false);   // found again: worn, no write
        CHECK(boots_calls(frame(96)) == 1);
        CHECK(game_writes == 0);
    }
}

TEST_CASE("puppet gear: a mask is worn in state 1, other pieces in state 2") {
    Game g;
    Director d;
    MakeLive(d, g);
    constexpr std::uint64_t kParts = 0x500000000;
    constexpr std::uint64_t kEu = kParts + 0x800;
    g.guest.Map(kParts, 0x1000);
    g.guest.Set(kActor + addr::kActorParts, kParts);
    g.guest.Set(kParts + addr::kPartsEquipmentUser, kEu);
    Target t = At(1, 4, 5, 6);
    t.gear[2] = "Armor_Child_Mask_Keaton";  // head, kind 7
    t.gear[3] = "Armor_Adult_Goron";        // tunic, kind 8
    d.SetInput(Wants({t}));
    const auto calls = Frame(d, g, 30);
    REQUIRE(calls.size() == 2);
    CHECK(calls[0].x[1] == 7u);
    CHECK(calls[0].x[3] == 1u);
    CHECK(calls[1].x[1] == 8u);
    CHECK(calls[1].x[3] == 2u);
}
TEST_CASE("puppet gear: where null reads cannot give 0, the Hookshot is left off the puppet, and its slot is not ours (issue 232)") {
    Game g;
    Director d;
    d.SetNullReadsZero(false);
    MakeLive(d, g);
    constexpr std::uint64_t kParts = 0x500000000;
    constexpr std::uint64_t kEu = kParts + 0x800;
    g.guest.Map(kParts, 0x1000);
    g.guest.Set(kActor + addr::kActorParts, kParts);
    g.guest.Set(kParts + addr::kPartsEquipmentUser, kEu);
    Target t = At(1, 4, 5, 6);
    t.gear[2] = "Armor_Child_Mask_Skull";
    d.SetInput(Wants({t}));
    auto calls = Frame(d, g, 20);
    REQUIRE(calls.size() == 1);  // the mask only
    CHECK(calls[0].x[1] == 7u);

    // The held slot is the Hookshot: no call is made for it, now or later.
    t.gear[CoopPuppet::kGearHeld] = "Weapon_Range_Hookshot";
    d.SetInput(Wants({t}));
    CHECK(Frame(d, g, 100).empty());
    CHECK(Frame(d, g, 3000).empty());
    CHECK(Frame(d, g, 9000).empty());

    // Its going away is no take-off either: the mask stays, nothing is made again.
    t.gear[CoopPuppet::kGearHeld] = "";
    d.SetInput(Wants({t}));
    CHECK(Frame(d, g, 10000).empty());
    CHECK(Frame(d, g, 20000).empty());

    // Any other piece of the same slot is worn as before: the slingshot, kind 5.
    t.gear[CoopPuppet::kGearHeld] = "Weapon_Range_SlingShot";
    d.SetInput(Wants({t}));
    calls = Frame(d, g, 30000);
    REQUIRE(calls.size() == 1);
    CHECK(calls[0].function == kBase + addr::kEquip);
    CHECK(calls[0].x[1] == 5u);

    // Slingshot -> Hookshot: the slingshot must not stay in slot 3, and no
    // call is known to take a held piece away, so the puppet is made again
    // without it (daurosk, PR 233: "the slingshot stays in slot 3").
    // (the frame that learns it only marks the remake: the delete is the next
    // frame's, as for a mask taken off)
    t.gear[CoopPuppet::kGearHeld] = "Weapon_Range_Hookshot";
    d.SetInput(Wants({t}));
    CHECK(Frame(d, g, 40000).empty());
    calls = Frame(d, g, 41000);
    REQUIRE(calls.size() == 1);
    CHECK(calls[0].function == kBase + addr::kRequestDelete);
    // Made again (a delete, then a malloc and a create over the next frames),
    // and the Hookshot is never worn on it.
    bool equipped = false;
    for (std::uint64_t ms = 42000; ms <= 60000; ms += 1000) {
        for (const auto& c : Frame(d, g, ms)) {
            if (c.function == kBase + addr::kEquip) {
                equipped = true;
            }
        }
    }
    CHECK_FALSE(equipped);
}
TEST_CASE("puppet gear: where null reads give 0, the Hookshot and the Longshot are worn like any held item (issue 232)") {
    // The crash was the missing-Player read every held piece makes (guest
    // 0x7d8); with the null page armed (or on the emulator) it reads 0, so
    // the piece is worn, put away and drawn as the slingshot is.
    for (const char* name : {"Weapon_Range_Hookshot", "Weapon_Range_Longshot"}) {
        Game g;
        Director d;
        MakeLive(d, g);
        constexpr std::uint64_t kParts = 0x500000000;
        constexpr std::uint64_t kEu = kParts + 0x800;
        g.guest.Map(kParts, 0x1000);
        g.guest.Set(kActor + addr::kActorParts, kParts);
        g.guest.Set(kParts + addr::kPartsEquipmentUser, kEu);
        Target t = At(1, 4, 5, 6);
        t.gear[CoopPuppet::kGearHeld] = name;
        d.SetInput(Wants({t}));
        auto calls = Frame(d, g, 20);
        REQUIRE(calls.size() == 1);
        CHECK(calls[0].function == kBase + addr::kEquip);
        CHECK(calls[0].x[1] == 5u);
        CHECK(d.LeftOff(name) == false);

        // Switched to the slingshot: worn in its place, no remake.
        t.gear[CoopPuppet::kGearHeld] = "Weapon_Range_SlingShot";
        d.SetInput(Wants({t}));
        calls = Frame(d, g, 1000);
        REQUIRE(calls.size() == 1);
        CHECK(calls[0].function == kBase + addr::kEquip);
        CHECK(calls[0].x[1] == 5u);
    }
    Director off;
    off.SetNullReadsZero(false);
    CHECK(off.LeftOff("Weapon_Range_Hookshot"));
    CHECK(off.LeftOff("Weapon_Range_Longshot"));
    CHECK_FALSE(off.LeftOff("Weapon_Range_SlingShot"));
}
TEST_CASE("puppet gear: a mask taken off is taken off with the game's call, a held item is only put away") {
    Game g;
    Director d;
    MakeLive(d, g);
    constexpr std::uint64_t kParts = 0x500000000;
    constexpr std::uint64_t kEu = kParts + 0x800;
    g.guest.Map(kParts, 0x1000);
    g.guest.Set(kActor + addr::kActorParts, kParts);
    g.guest.Set(kParts + addr::kPartsEquipmentUser, kEu);
    Target t = At(1, 4, 5, 6);
    t.gear[CoopPuppet::kGearHeld] = "Weapon_Range_SlingShot";
    t.gear[2] = "Armor_Child_Mask_Skull";
    d.SetInput(Wants({t}));
    auto calls = Frame(d, g, 20);
    REQUIRE(calls.size() == 2);  // the mask and the slingshot

    // The slingshot's slot empties: put away as its player's, nothing made again.
    t.gear[CoopPuppet::kGearHeld] = "";
    d.SetInput(Wants({t}));
    CHECK(Frame(d, g, 100).empty());
    CHECK(Frame(d, g, 3000).empty());

    // The mask comes off: a moment of "" (a load) is nothing...
    t.gear[2] = "";
    d.SetInput(Wants({t}));
    CHECK(Frame(d, g, 3100).empty());
    t.gear[2] = "Armor_Child_Mask_Skull";
    d.SetInput(Wants({t}));
    CHECK(Frame(d, g, 3200).empty());  // still worn: no call
    t.gear[2] = "";
    d.SetInput(Wants({t}));
    CHECK(Frame(d, g, 3300).empty());
    CHECK(Frame(d, g, 3300 + Director::kTakeOffMs - 10).empty());
    // ...gone this long, the game's own call takes it off (head: index 0).
    calls = Frame(d, g, 3300 + Director::kTakeOffMs);
    REQUIRE(calls.size() == 1);
    CHECK(calls[0].function == kBase + addr::kUnequipArmor);
    CHECK(calls[0].x[0] == kEu);
    CHECK(calls[0].x[1] == 0u);
    CHECK(calls[0].x[2] == 0u);
    // Taken off: no remake, nothing more.
    CHECK(Frame(d, g, 3300 + Director::kTakeOffMs + 10).empty());
    CHECK(Frame(d, g, 3300 + Director::kTakeOffMs + 5000).empty());
    // Put on again later: worn with the equip call.
    t.gear[2] = "Armor_Child_Mask_Bunny";
    d.SetInput(Wants({t}));
    calls = Frame(d, g, 9000);
    REQUIRE(calls.size() == 1);
    CHECK(calls[0].function == kBase + addr::kEquip);
    CHECK(calls[0].x[1] == 7u);
}

TEST_CASE("puppet gear: a mask worn is shown with the game's own call, the hair put back when it comes off (#91)") {
    Game g;
    g.equip_result = 1;
    Director d;
    MakeLive(d, g);
    constexpr std::uint64_t kParts = 0x500000000;
    constexpr std::uint64_t kEu = kParts + 0x800;
    g.guest.Map(kParts, 0x1000);
    g.guest.Set(kActor + addr::kActorParts, kParts);
    g.guest.Set(kParts + addr::kPartsEquipmentUser, kEu);
    Target t = At(1, 4, 5, 6);
    t.gear[CoopPuppet::kGearHead] = "Armor_Child_Mask_Skull";
    d.SetInput(Wants({t}));
    auto calls = Frame(d, g, 20);
    REQUIRE(calls.size() == 2);
    CHECK(calls[0].function == kBase + addr::kEquip);
    // 0x33abfa0(owner) reads the EquipmentUser at owner + 0x470: a cell of the block
    CHECK(calls[1].function == kBase + addr::kShowHeadArmor);
    CHECK(calls[1].x[0] + addr::kShowHeadArmorEu == kHeap + block::kHeadOwnerEu);
    CHECK(g.guest.Get<std::uint64_t>(kHeap + block::kHeadOwnerEu) == kEu);
    CHECK(Frame(d, g, 100).empty());   // once

    // Another mask: worn and shown again.
    t.gear[CoopPuppet::kGearHead] = "Armor_Child_Mask_Bunny";
    d.SetInput(Wants({t}));
    calls = Frame(d, g, 200);
    REQUIRE(calls.size() == 2);
    CHECK(calls[0].function == kBase + addr::kEquip);
    CHECK(calls[1].function == kBase + addr::kShowHeadArmor);

    // Taken off: the game's take-off, then the hair as without a mask, once.
    t.gear[CoopPuppet::kGearHead] = "";
    d.SetInput(Wants({t}));
    CHECK(Frame(d, g, 300).empty());
    calls = Frame(d, g, 300 + Director::kTakeOffMs);
    REQUIRE(calls.size() == 2);
    CHECK(calls[0].function == kBase + addr::kUnequipArmor);
    CHECK(calls[1].function == kBase + addr::kHeadArmorHairBack);
    CHECK(calls[1].x[0] == kEu);
    CHECK(Frame(d, g, 400 + Director::kTakeOffMs).empty());

    // A piece the equip call did not wear is not shown.
    g.equip_result = 0;
    t.gear[CoopPuppet::kGearHead] = "Armor_Child_Mask_Keaton";
    d.SetInput(Wants({t}));
    calls = Frame(d, g, 9000);
    REQUIRE(calls.size() == 1);
    CHECK(calls[0].function == kBase + addr::kEquip);
}

TEST_CASE("puppet gear: the head show call's addresses are the game's (#91)") {
    // 0x33abfa0: eu = [x0 + 0x470]; byte eu + 0x13c4 = (byte & ~3) | 2; 0x4b84b0(eu).
    CHECK(addr::kShowHeadArmor == 0x33abfa0u);
    CHECK(addr::kShowHeadArmorEu == 0x470u);
    CHECK(addr::kHeadArmorHairBack == 0x4b8240u);
    // the armor links' shown bytes follow the 8 hand slots' bytes
    CHECK(addr::kArmorShownBytes == addr::kEquipSlotBits + 8);
    CHECK(CoopPuppet::kGearKinds[CoopPuppet::kGearHead] == addr::kArmorKindFirst);
}

TEST_CASE("puppet gear: tunic, boots and gauntlets come off by their armor index") {
    Game g;
    Director d;
    MakeLive(d, g);
    constexpr std::uint64_t kParts = 0x500000000;
    constexpr std::uint64_t kEu = kParts + 0x800;
    g.guest.Map(kParts, 0x1000);
    g.guest.Set(kActor + addr::kActorParts, kParts);
    g.guest.Set(kParts + addr::kPartsEquipmentUser, kEu);
    Target t = At(1, 4, 5, 6);
    t.gear[3] = "Armor_Adult_Goron";
    t.gear[4] = "Armor_Adult_HoverBoot";
    t.gear[CoopPuppet::kGearHand] = "Armor_Adult_Gauntlet_Silver";
    d.SetInput(Wants({t}));
    REQUIRE(Frame(d, g, 20).size() == 3);
    t.gear[3] = "";
    t.gear[4] = "";
    t.gear[CoopPuppet::kGearHand] = "";
    d.SetInput(Wants({t}));
    CHECK(Frame(d, g, 100).empty());
    auto calls = Frame(d, g, 100 + Director::kTakeOffMs);
    REQUIRE(calls.size() == 3);
    CHECK(calls[0].function == kBase + addr::kUnequipArmor);
    CHECK(calls[0].x[1] == 1u);  // upper
    CHECK(calls[1].x[1] == 2u);  // lower
    CHECK(calls[2].x[1] == 3u);  // hand
    CHECK(Frame(d, g, 200 + Director::kTakeOffMs).empty());
}

TEST_CASE("puppet gear: the child's Goron's Bracelet is worn as Accessory2, as the game wears it") {
    using namespace CoopPuppet;
    CHECK(GearKind(kGearHand, "Armor_Child_Gauntlet_Goron") == 14u);
    CHECK(GearKind(kGearHand, "Armor_Adult_Gauntlet_Silver") == 10u);
    CHECK(GearKind(kGearHand, "Armor_Adult_Gauntlet_Gold") == 10u);
    CHECK(GearKind(kGearHand, "") == 10u);
    CHECK(GearKind(kGearHeld, "Armor_Child_Gauntlet_Goron") == 5u);  // only the hand piece
    CHECK(GearIsArmor(kGearHand, "Armor_Adult_Gauntlet_Silver"));
    CHECK_FALSE(GearIsArmor(kGearHand, "Armor_Child_Gauntlet_Goron"));
    CHECK_FALSE(GearIsArmor(kGearOcarina, "Item_Ocarina_Fairy"));
    CHECK(GearIsArmor(2, "Armor_Child_Mask_Keaton"));

    Game g;
    Director d;
    MakeLive(d, g);
    constexpr std::uint64_t kParts = 0x500000000;
    constexpr std::uint64_t kEu = kParts + 0x800;
    g.guest.Map(kParts, 0x1000);
    g.guest.Set(kActor + addr::kActorParts, kParts);
    g.guest.Set(kParts + addr::kPartsEquipmentUser, kEu);
    Target t = At(1, 4, 5, 6);
    t.gear[kGearHand] = "Armor_Child_Gauntlet_Goron";
    d.SetInput(Wants({t}));
    auto calls = Frame(d, g, 20);
    REQUIRE(calls.size() == 1);
    CHECK(calls[0].function == kBase + addr::kEquip);
    CHECK(calls[0].x[0] == kEu);
    CHECK(calls[0].x[1] == 14u);
    CHECK(calls[0].x[3] == 2u);  // worn as the belt pieces are
    CHECK(Frame(d, g, 30).empty());  // worn: not again
    // Taken off: no armor index for an accessory, so the puppet is made again.
    t.gear[kGearHand] = "";
    d.SetInput(Wants({t}));
    CHECK(Frame(d, g, 100).empty());
    CHECK(Frame(d, g, 100 + Director::kTakeOffMs).empty());
    calls = Frame(d, g, 110 + Director::kTakeOffMs);
    REQUIRE(calls.size() == 1);
    CHECK(calls[0].function == kBase + addr::kRequestDelete);
}

TEST_CASE("puppet gear: each hand item is worn in the same hand slot as on its player") {
    using namespace CoopPuppet;
    // The game's two enums (rodata): the 8 hand slots (0x3ef2000) and the 18
    // slot kinds of the equip call (0x3ef9490). A piece sent from hand slot
    // n is worn with the kind of the same name, so it lands in slot n on the
    // puppet whichever item it is.
    const char* const slot_names[8] = {"Weapon", "SubWeapon", "ThirdWeapon", "Bow",
                                       "Shield", "Tool",      "SubTool",     "Helmet"};
    const char* const kind_names[18] = {
        "Weapon",     "SubWeapon",  "ThirdWeapon", "Sheath",     "Quiver",     "Bow",
        "Shield",     "ArmorHead",  "ArmorUpper",  "ArmorLower", "ArmorHand",  "Tool",
        "SubTool",    "Accessory1", "Accessory2",  "Accessory3", "Accessory4", "Extra"};
    for (std::size_t i = 0; i < kGearCount; ++i) {
        if (kGearSlots[i] >= 0) {
            CAPTURE(i);
            CHECK(std::string(kind_names[kGearKinds[i]]) == slot_names[kGearSlots[i]]);
        }
    }
    // Item by item: the piece that carries it and the kind it is worn with.
    // Only the rows marked (run) are slots seen on a player. The hookshot,
    // longshot, boomerang and hammer have not been seen in a slot: their
    // rows put them in slots of our choosing, and only show that any slot
    // routes the same way (GearOf and kGearKinds do not look at the name).
    struct Item {
        const char* name;
        std::optional<std::string> coop::protocol::Equipment::*field;
        std::size_t piece;
        std::uint32_t kind;
    };
    using E = coop::protocol::Equipment;
    const Item items[] = {
        {"Weapon_Bottle", &E::sub_weapon, kGearSubWeapon, 1},  // held up: slot 1 (run)
        {"Weapon_Bottle_Fairy", &E::sub_weapon, kGearSubWeapon, 1},
        {"Weapon_DekuStick", &E::sub_weapon, kGearSubWeapon, 1},  // slot 1 (run)
        {"Weapon_DekuStick", &E::weapon_slot, 0, 0},  // or in the sword hand
        {"Weapon_Range_SlingShot", &E::held, kGearHeld, 5},  // slot 3 (run)
        {"Weapon_Range_Bow", &E::held, kGearHeld, 5},  // a BowParam like the slingshot: not run
        {"Weapon_Range_Hookshot", &E::tool, kGearTool, 11},  // slot chosen here
        {"Weapon_Range_Longshot", &E::third_weapon, kGearThirdWeapon, 2},  // chosen here
        {"Weapon_Boomerang", &E::tool, kGearTool, 11},  // chosen here
        {"Weapon_Hammer", &E::sub_tool, kGearSubTool, 12},  // chosen here
        {"Armor_Child_Mask_Keaton", &E::head, 2, 7},  // a mask is head armor
    };
    for (const Item& it : items) {
        CAPTURE(it.name);
        E e;
        e.*it.field = it.name;
        const Gear g = GearOf(e);
        REQUIRE(g[it.piece]);
        CHECK(*g[it.piece] == it.name);
        CHECK(GearKind(it.piece, it.name) == it.kind);
        for (std::size_t i = 0; i < kGearCount; ++i) {
            if (i != it.piece) {
                CHECK_FALSE(g[i]);  // in no other piece
            }
        }
    }
    // Not covered here: Deku Nuts, bombs, bombchus and the Lens of Truth.
    // They are in no hand slot (thrown objects, which the objects sync
    // shows, and magic with no actor), so there is nothing to send and no
    // puppet test for them.
}

TEST_CASE("puppet gear: a refused take-off and a sword taken off make the puppet again") {
    Game g;
    Director d;
    MakeLive(d, g);
    constexpr std::uint64_t kParts = 0x500000000;
    constexpr std::uint64_t kEu = kParts + 0x800;
    g.guest.Map(kParts, 0x1000);
    g.guest.Set(kActor + addr::kActorParts, kParts);
    g.guest.Set(kParts + addr::kPartsEquipmentUser, kEu);
    g.unequip_result = 0;
    Target t = At(1, 4, 5, 6);
    t.gear[2] = "Armor_Child_Mask_Skull";
    d.SetInput(Wants({t}));
    REQUIRE(Frame(d, g, 20).size() == 1);
    t.gear[2] = "";
    d.SetInput(Wants({t}));
    CHECK(Frame(d, g, 100).empty());
    auto calls = Frame(d, g, 100 + Director::kTakeOffMs);
    // Asked and refused; the next frame deletes it, to make it again.
    REQUIRE(calls.size() == 1);
    CHECK(calls[0].function == kBase + addr::kUnequipArmor);
    calls = Frame(d, g, 110 + Director::kTakeOffMs);
    REQUIRE(calls.size() == 1);
    CHECK(calls[0].function == kBase + addr::kRequestDelete);

    // A sword has no take-off call: made again without it.
    Game g2;
    Director d2;
    MakeLive(d2, g2);
    g2.guest.Map(kParts, 0x1000);
    g2.guest.Set(kActor + addr::kActorParts, kParts);
    g2.guest.Set(kParts + addr::kPartsEquipmentUser, kEu);
    Target t2 = At(1, 4, 5, 6);
    t2.gear[0] = "Weapon_Sword_Kokiri";
    d2.SetInput(Wants({t2}));
    REQUIRE(Frame(d2, g2, 20).size() == 1);
    t2.gear[0] = "";
    d2.SetInput(Wants({t2}));
    CHECK(Frame(d2, g2, 100).empty());
    CHECK(Frame(d2, g2, 100 + Director::kTakeOffMs).empty());
    calls = Frame(d2, g2, 110 + Director::kTakeOffMs);
    REQUIRE(calls.size() == 1);
    CHECK(calls[0].function == kBase + addr::kRequestDelete);
}

TEST_CASE("puppet gear: a worn piece goes into the hand and back as its player's does") {
    Game g;
    Director d;
    MakeLive(d, g);
    constexpr std::uint64_t kParts = 0x500000000;
    constexpr std::uint64_t kEu = kParts + 0x800;
    g.guest.Map(kParts, 0x3000);
    g.guest.Set(kActor + addr::kActorParts, kParts);
    g.guest.Set(kParts + addr::kPartsEquipmentUser, kEu);
    auto slot_id = [&](int s) {
        return kEu + addr::kEquipSlots + addr::kEquipSlotStride * s + addr::kEquipSlotId;
    };
    g.guest.Set(slot_id(4), std::uint32_t{0xFFFFFFFF});  // no shield actor yet
    Target t = At(1, 4, 5, 6);
    t.gear[0] = "Weapon_Sword_Kokiri";
    t.gear[1] = "Weapon_Shield_Deku";
    t.drawn = std::uint8_t{0};
    d.SetInput(Wants({t}));
    CHECK(Frame(d, g, 20).size() == 2);  // worn, put away
    CHECK(Frame(d, g, 30).empty());      // as its player: nothing asked

    // The sword is drawn: asked into the hand until the game takes it.
    t.drawn = std::uint8_t{0x11};
    d.SetInput(Wants({t}));
    auto calls = Frame(d, g, 40);
    REQUIRE(calls.size() == 1);  // the shield has no actor: not asked
    CHECK(calls[0].function == kBase + addr::kEquipChangeState);
    CHECK(calls[0].x[0] == kEu);
    CHECK(calls[0].x[1] == 0u);
    CHECK(calls[0].x[2] == addr::kEquipStateInHand);
    CHECK(Frame(d, g, 50).empty());  // not taken: waits before asking again
    g.guest.Set(kEu + addr::kEquipSlotBits + 0, addr::kEquipBitInHand);
    CHECK(Frame(d, g, 400).size() == 1);
    CHECK(Frame(d, g, 410).empty());  // taken: not again

    // The shield's actor is there now.
    g.guest.Set(slot_id(4), std::uint32_t{7});
    g.guest.Set(kEu + addr::kEquipSlotBits + 4, addr::kEquipBitInHand);
    calls = Frame(d, g, 420);
    REQUIRE(calls.size() == 1);
    CHECK(calls[0].x[1] == 4u);
    CHECK(calls[0].x[2] == addr::kEquipStateInHand);

    // Put away again.
    t.drawn = std::uint8_t{0x10};
    d.SetInput(Wants({t}));
    g.guest.Set(kEu + addr::kEquipSlotBits + 0, addr::kEquipBitAway);
    calls = Frame(d, g, 430);
    REQUIRE(calls.size() == 1);
    CHECK(calls[0].x[1] == 0u);
    CHECK(calls[0].x[2] == addr::kEquipStateAway);
    CHECK(Frame(d, g, 440).empty());

    // A new shield is worn put away: asked into the hand again.
    t.gear[1] = "Weapon_Shield_Hylian";
    d.SetInput(Wants({t}));
    calls = Frame(d, g, 450);
    REQUIRE(calls.size() == 2);
    CHECK(calls[0].function == kBase + addr::kEquip);
    CHECK(calls[1].function == kBase + addr::kEquipChangeState);
    CHECK(calls[1].x[1] == 4u);

    // Drawn bits not known: nothing asked.
    t.drawn.reset();
    d.SetInput(Wants({t}));
    CHECK(Frame(d, g, 460).empty());
}

TEST_CASE("puppet move: the game's setter once a frame when asked for") {
    Game g;
    Director d;
    d.SetMatrixCall(true);
    MakeLive(d, g);
    d.SetInput(Wants({At(1, 4, 5, 6)}));
    // kVtable is not the actor class the setter is known for: not called.
    CHECK(Frame(d, g, 20).empty());

    // An actor of that class: once a frame, after the transform is written.
    Game g2;
    Director d2;
    d2.SetMatrixCall(true);
    d2.SetInput(Wants({At(1, 4, 5, 6)}));
    auto calls = Frame(d2, g2, 0);
    REQUIRE(calls.size() == 2);
    g2.Spawn(calls[1].x[3]);
    g2.guest.Set(kActor, kBase + addr::kActorVtable);
    Frame(d2, g2, 10);
    Frame(d2, g2, 15);
    REQUIRE(d2.Slots()[0].phase == Phase::live);
    for (std::uint64_t now : {20, 30}) {
        calls = Frame(d2, g2, now);
        REQUIRE(calls.size() == 1);
        CHECK(calls[0].function == kBase + addr::kSetMatrix);
        CHECK(calls[0].x[0] == kActor);
        CHECK(calls[0].x[1] == 0u);
    }
    CheckPosition(g2.guest, kActor + addr::kActorPosition, 4, 5, 6);

    // Row 268: parked (hidden), then held (their cutscene): the setter still runs once a frame in both,
    // so the physics body follows the place we write and does not pull it back to the parked spot.
    Target t = At(1, 4, 5, 6);
    std::uint64_t now = 40;
    for (const auto show : {CoopPuppet::Show::hide, CoopPuppet::Show::hold, CoopPuppet::Show::hold,
                            CoopPuppet::Show::show}) {
        t.show = show;
        d2.SetInput(Wants({t}));
        now += 10;
        calls = Frame(d2, g2, now);
        REQUIRE(calls.size() == 1);
        CHECK(calls[0].function == kBase + addr::kSetMatrix);
        CHECK(calls[0].x[0] == kActor);
    }
    CheckPosition(g2.guest, kActor + addr::kActorPosition, 4, 5, 6);
}


static void PointFindPlayerAt(Game& g, std::uint64_t actor);  // (below)
namespace {
// The setter's queue: actor +0x270 -> components, +0x50 -> physics, +0x20 -> controller set, +0x228 & 3 waiting.
constexpr std::uint64_t kQueueParts = 0x400010000;
constexpr std::uint64_t kQueuePhysics = 0x400011000;
constexpr std::uint64_t kQueueSet = 0x400012000;

// A live body copy of player 1 at rest on (4, 5, 6), the setter's queue mapped.
void LiveBodyCopy(Director& d, Game& g, Target& t, std::uint64_t& now) {
    namespace m = CoopMoveProbe::addr;
    g.guest.Map(kQueueParts, 0x100);
    g.guest.Map(kQueuePhysics, 0x100);
    g.guest.Map(kQueueSet, 0x400);
    g.guest.Set(kActor + m::kActorComponents, kQueueParts);
    g.guest.Set(kQueueParts + m::kComponentPhysics, kQueuePhysics);
    g.guest.Set(kQueuePhysics + m::kPhysicsInner, kQueueSet);
    d.SetBodyActors({"Animal_Cow_LinkHouse"});
    t = At(1, 4, 5, 6);
    d.SetInput(Wants({t}));
    auto calls = Frame(d, g, 0);
    REQUIRE(calls.size() == 2);
    g.Spawn(calls[1].x[3]);
    g.guest.Set(kActor, kBase + addr::kActorVtable);
    Frame(d, g, 10);
    Frame(d, g, 15);
    REQUIRE(d.Slots()[0].phase == Phase::live);
    now = 20;
    for (int i = 0; i < 20; ++i) Frame(d, g, now += 10);  // at rest on its place
}

std::ptrdiff_t Setters(const std::vector<Call>& cs) {
    return std::count_if(cs.begin(), cs.end(), [](const Call& c) { return c.function == kBase + addr::kSetMatrix; });
}

std::ptrdiff_t Said(const std::vector<std::string>& log, const char* what) {
    return std::count_if(log.begin(), log.end(),
                         [&](const std::string& l) { return l.find(what) != std::string::npos; });
}
}  // namespace

TEST_CASE("puppet body: shown after a park while the game has a teleport queued, the setter is asked every frame, never held (carry-body-0121-2, sync-lag-0131-2)") {
    Game g;
    std::vector<std::string> log;
    Director d([&](const std::string& line) { log.push_back(line); });
    Target t;
    std::uint64_t now = 0;
    LiveBodyCopy(d, g, t, now);
    // Hidden: parked 500 m down through the setter, once.
    t.show = CoopPuppet::Show::hide;
    d.SetInput(Wants({t}));
    CHECK(Setters(Frame(d, g, now += 10)) == 1);
    CHECK(Setters(Frame(d, g, now += 10)) == 0);
    // The game has not taken the park's teleport yet when the copy is shown again: ours is asked each frame and replaces its place
    // (the game may drop it; the next frame asks again), and the copy is drawn on its place every frame.
    g.guest.Set(kQueueSet + Director::kSetQueueWord, std::uint32_t{3});
    t.show = CoopPuppet::Show::show;
    d.SetInput(Wants({t}));
    for (int i = 0; i < 3; ++i) {
        CHECK(Setters(Frame(d, g, now += 10)) == 1);
        CheckPosition(g.guest, kActor + addr::kActorPosition, 4, 5, 6);
    }
    CHECK(Said(log, "teleport still waits in the game: ours replaced its place") == 1);
    // The queue is taken: the setter goes on for the rest of the settle frames, then nothing at rest.
    g.guest.Set(kQueueSet + Director::kSetQueueWord, std::uint32_t{0});
    int after = 0;
    for (int i = 0; i < 30; ++i) after += static_cast<int>(Setters(Frame(d, g, now += 10)));
    CHECK(after >= 1);
    CHECK(3 + after <= Director::kBodySettleFrames + 1);
    CheckPosition(g.guest, kActor + addr::kActorPosition, 4, 5, 6);
    for (int i = 0; i < 5; ++i) CHECK(Setters(Frame(d, g, now += 10)) == 0);
}

TEST_CASE("puppet body: a teleport queue word that never clears never holds a move, said once a busy run (sync-lag-0131-2)") {
    Game g;
    std::vector<std::string> log;
    Director d([&](const std::string& line) { log.push_back(line); });
    Target t;
    std::uint64_t now = 0;
    LiveBodyCopy(d, g, t, now);
    g.guest.Set(kQueueSet + Director::kSetQueueWord, std::uint32_t{1});
    // Walking: every frame a new place, every frame drawn there and its setter asked (rc1 held it up to 30 frames).
    float x = 4.0f;
    for (int i = 1; i <= 40; ++i) {
        x += 0.1f;
        t = At(1, x, 5, 6);
        d.SetInput(Wants({t}));
        INFO("walk frame " << i);
        CHECK(Setters(Frame(d, g, now += 33)) == 1);
        float drawn_x = 0.0f;
        REQUIRE(g.guest.Read(kActor + addr::kActorPosition, &drawn_x, 4));
        CHECK(drawn_x > x - 0.5f);   // (the follower eases it; never left behind the way a held setter left it)
    }
    CHECK(Said(log, "ours replaced its place") == 1);
    CHECK(Said(log, "did not clear") == 0);
    CHECK(Said(log, "ours waits") == 0);
}

TEST_CASE("puppet body: drawn on the synced place every frame, also at rest and after the game moved it (sync-lag-0131-2, row 380)") {
    Game g;
    Director d;
    Target t;
    std::uint64_t now = 0;
    LiveBodyCopy(d, g, t, now);
    // The game's physics moved it 1 mm (under kRestM: no setter owed). rc1 wrote nothing at rest, so it was drawn
    // where the physics had it; now the synced place is written every frame.
    g.guest.Set(kActor + addr::kActorPosition, std::array<float, 3>{4.001f, 5.0f, 6.0f});
    CHECK(Setters(Frame(d, g, now += 10)) == 0);
    CheckPosition(g.guest, kActor + addr::kActorPosition, 4, 5, 6);
    // Pushed 20 cm: drawn back on the place this frame, and the body is teleported there.
    g.guest.Set(kActor + addr::kActorPosition, std::array<float, 3>{4.2f, 5.0f, 6.0f});
    CHECK(Setters(Frame(d, g, now += 10)) == 1);
    CheckPosition(g.guest, kActor + addr::kActorPosition, 4, 5, 6);
}

TEST_CASE("puppet body: only the body gives way to our Link, the picture stays on their place (sync-lag-0131-2, row 380)") {
    Game g;
    std::vector<std::string> log;
    Director d([&](const std::string& line) { log.push_back(line); });
    Target t;
    std::uint64_t now = 0;
    LiveBodyCopy(d, g, t, now);
    // Our Link stands on the copy's spot: CoopPose::FindPlayer's chain to our own Link (named, so OwnBody reads it).
    constexpr std::uint64_t kOurLink = 0x400030000;
    g.guest.Map(kOurLink, 0x1000);
    PointFindPlayerAt(g, kOurLink);
    g.guest.Set(kOurLink + addr::kActorPosition, std::array<float, 3>{4.0f, 5.0f, 6.0f});
    g.guest.Set(kOurLink + 0x260, kOurLink + 0x800);
    g.guest.Set(kOurLink + 0x800, std::array<char, 8>{'P', 'l', 'a', 'y', 'e', 'r', 0, 0});
    // The setter takes the give-way place from the transform at its call; after the frame the transform is their
    // synced place again (drawn there) and the engine's request keeps the body's.
    d.SetStallGuard(g_stall_guard);
    std::optional<std::array<float, 3>> at_setter;
    auto call = d.Step(g.guest, false, 0, now += 10);
    int calls = 0;
    while (call) {
        if (call->function == kBase + addr::kSetMatrix) {
            std::array<float, 3> p{};
            REQUIRE(g.guest.Read(kActor + addr::kActorPosition, p.data(), sizeof p));
            at_setter = p;
        }
        call = d.Step(g.guest, true, 0, now);
        REQUIRE(++calls < 16);
    }
    REQUIRE(at_setter.has_value());
    const float side = CoopPuppetBody::kChildRadius * 2;   // both young capsules on one spot: it goes along x
    CHECK((*at_setter)[0] == doctest::Approx(4.0f + side).epsilon(0.001));
    CheckPosition(g.guest, kActor + addr::kActorPosition, 4, 5, 6);
    std::array<float, 3> request{};
    REQUIRE(g.guest.Read(kActor + addr::kActorPositionRequest, request.data(), sizeof request));
    CHECK(request[0] == doctest::Approx(4.0f + side).epsilon(0.001));
    // Next frames (the physics has the body beside our Link): no setter owed, the picture still on their place.
    for (int i = 0; i < 3; ++i) {
        g.guest.Set(kActor + addr::kActorPosition, std::array<float, 3>{4.0f + side, 5.0f, 6.0f});
        CHECK(Setters(Frame(d, g, now += 10)) == 0);
        CheckPosition(g.guest, kActor + addr::kActorPosition, 4, 5, 6);
    }
    CHECK(Said(log, "gave way") == 0);   // (the 'body:' line comes every 300 frames)
}

TEST_CASE("puppet: parking a hidden puppet takes its held pieces with it") {
    // A held piece is an actor of its own, and the game keeps stepping it. Parked with
    // the puppet left behind, the game follows a piece whose owner is 500 m below it;
    // seen 2026-11-15 as the other player changed to the Hookshot while the puppet came
    // and went: 0xc0000005 reading a null + 0x7d8 on a guest thread.
    Game g;
    Director d;
    MakeLive(d, g);

    // The puppet's equipment: one slot with a piece actor in it (after MakeLive: it
    // writes the actor's own state as the game does).
    const std::uint64_t kParts = 0x500000000;
    const std::uint64_t kEu = 0x500001000;
    const std::uint64_t kHolder = 0x500002000;
    const std::uint64_t kPiece = 0x500003000;
    g.guest.Map(kParts, 0x400);
    g.guest.Map(kEu, 0x1600);
    g.guest.Map(kHolder, 0x100);
    g.guest.Map(kPiece, 0x600);
    g.guest.Set(kActor + addr::kActorParts, kParts);
    g.guest.Set(kParts + addr::kPartsEquipmentUser, kEu);
    g.guest.Set(kEu + addr::kEquipSlots + addr::kEquipSlotStride * 3 + addr::kEquipSlotId,
                std::uint32_t{0x1234});
    g.guest.Set(kEu + addr::kEquipSlots + addr::kEquipSlotStride * 3 + addr::kEquipSlotHolder, kHolder);
    g.guest.Set(kHolder + addr::kHolderActor, kPiece);
    g.guest.Set(kPiece + addr::kActorState, std::uint32_t{addr::kStatePresent});
    const float at[3] = {4.0f, 5.0f, 6.0f};
    for (std::uint64_t i = 0; i < 3; ++i) {
        g.guest.Set(kPiece + addr::kActorPosition + 4 * i, at[i]);
    }

    // Parked: the piece moves down with it, not left where the puppet was.
    Target hidden = At(1, 40, 5, 6);
    hidden.show = CoopPuppet::Show::hide;
    // (the piece's own record: what the test wrote must still be there)
    CHECK(g.guest.Get<std::uint64_t>(kActor + addr::kActorParts) == kParts);
    CHECK(g.guest.Get<std::uint64_t>(kParts + addr::kPartsEquipmentUser) == kEu);
    CHECK(g.guest.Get<std::uint32_t>(kEu + addr::kEquipSlots + addr::kEquipSlotStride * 3 +
                                    addr::kEquipSlotId) == 0x1234u);
    d.SetInput(Wants({hidden}));
    Frame(d, g, 100);
    CheckPosition(g.guest, kActor + addr::kActorPosition, 40, 5 - Director::kHideDrop, 6);
    CheckPosition(g.guest, kPiece + addr::kActorPosition, 40, 5 - Director::kHideDrop, 6);

    // Shown again at their place: the puppet comes back up (the piece follows the
    // game's own bone bind from there, so it is not parked again).
    Target shown = At(1, 40, 5, 6);
    d.SetInput(Wants({shown}));
    Frame(d, g, 200);
    CheckPosition(g.guest, kActor + addr::kActorPosition, 40, 5, 6);
}

TEST_CASE("puppet scene filter: hold freezes its frame and follows its place, hide parks it") {
    Game g;
    Director d;
    MakeLive(d, g);
    GiveAnimation(g, 9.0f);
    d.SetInput(Wants({Playing("Wait", 9.0f, 1)}));
    Frame(d, g, 20);
    Frame(d, g, 30);
    CheckPosition(g.guest, kActor + addr::kActorPosition, 4, 5, 6);

    // Hold: its frame set back to where it was every frame, and (issue 194) it follows their
    // place, so it is not left behind for a snap at the end. A jump while held is a real
    // teleport (their samples move smoothly in a cutscene): drawn at once, not eased.
    // puppet-anim: their cutscene's command is tried first; the puppet's slot 0 does not name
    // it the next frame (it has no such animation), so it is held at its frame from then on.
    Target held = Playing("Walk", 2.0f, 2, CoopPuppet::Show::hold);
    held.position = {6, 5, 6};
    d.SetInput(Wants({held}));
    g.guest.Set(kSlot0 + addr::kSlotFrame, 11.0f);
    auto tried = Frame(d, g, 35);
    REQUIRE_FALSE(tried.empty());
    CHECK(tried[0].function == kBase + addr::kPlayAs);
    for (std::uint64_t now : {40, 50}) {
        auto calls = Frame(d, g, now);
        REQUIRE(calls.size() == 1);
        CHECK(calls[0].function == kBase + addr::kSetAsFrame);
        CHECK(calls[0].s0 == 11.0f);
        g.guest.Set(kSlot0 + addr::kSlotFrame, 12.0f);
    }
    CheckPosition(g.guest, kActor + addr::kActorPosition, 6, 5, 6);
    CHECK(d.Slots()[0].anim_name.empty());  // played again once the hold ends
    // Their event walks them on: followed.
    held.position = {6.2f, 5, 6};
    d.SetInput(Wants({held}));
    Frame(d, g, 100);
    CheckPosition(g.guest, kActor + addr::kActorPosition, 6.2f, 5, 6);

    // Hide: parked below its spot, no animation calls, not deleted.
    Target hidden = Playing("Walk", 2.0f, 2, CoopPuppet::Show::hide);
    hidden.position = {40, 5, 6};
    d.SetInput(Wants({hidden}));
    CHECK(Frame(d, g, 400).empty());
    CheckPosition(g.guest, kActor + addr::kActorPosition, 40, 5 - Director::kHideDrop, 6);
    CHECK(d.Slots()[0].phase == Phase::live);

    // Shown again: moves, and plays what it missed.
    held.show = CoopPuppet::Show::show;
    held.position = {40, 5, 6};
    d.SetInput(Wants({held}));
    auto calls = Frame(d, g, 410);
    REQUIRE(calls.size() == 2);
    CHECK(calls[0].function == kBase + addr::kPlayAs);
    CheckPosition(g.guest, kActor + addr::kActorPosition, 40, 5, 6);  // where it was hidden: no ease
}

TEST_CASE("puppet animation: in their cutscene the puppet plays their command when it has it (item-get, puppet-anim)") {
    Game g;
    Director d;
    MakeLive(d, g);
    GiveAnimation(g, 9.0f);
    d.SetInput(Wants({Playing("Wait", 9.0f, 1)}));
    Frame(d, g, 20);
    Frame(d, g, 30);

    // Their chest opens: the item-get command arrives with the hold. It is played, and the
    // puppet's slot 0 names it (the game took it), so it is not frozen: no calls after that.
    Target held = Playing("DemoItemGet_t36", 0.0f, 2, CoopPuppet::Show::hold);
    d.SetInput(Wants({held}));
    auto calls = Frame(d, g, 40);
    REQUIRE(calls.size() == 2);
    CHECK(calls[0].function == kBase + addr::kPlayAs);
    CHECK(calls[1].function == kBase + addr::kSetAsFrame);
    g.guest.Set(kSlot0 + addr::kSlotName, g.guest.Get<std::uint64_t>(calls[0].x[0] + 0x08));
    for (std::uint64_t now : {50, 60, 70}) {
        CHECK(Frame(d, g, now).empty());
    }
    CHECK(d.Slots()[0].anim_name == "DemoItemGet_t36");
}

TEST_CASE("puppet: LiveMask has a live puppet shown or held, not one parked or gone (issue 145)") {
    Game g;
    Director d;
    CHECK(d.LiveMask() == 0u);
    MakeLive(d, g);
    d.SetInput(Wants({Playing("Wait", 9.0f, 1)}));
    Frame(d, g, 20);
    REQUIRE(d.Slots()[0].phase == Phase::live);
    const std::uint32_t bit = 1u << d.Slots()[0].number;
    CHECK(d.LiveMask() == bit);

    Target held = Playing("Walk", 2.0f, 2, CoopPuppet::Show::hold);
    d.SetInput(Wants({held}));
    Frame(d, g, 30);
    CHECK(d.LiveMask() == bit);  // held: still there to see

    Target hidden = Playing("Walk", 2.0f, 2, CoopPuppet::Show::hide);
    d.SetInput(Wants({hidden}));
    Frame(d, g, 40);
    CHECK(d.LiveMask() == 0u);  // parked under the floor

    held.show = CoopPuppet::Show::show;
    d.SetInput(Wants({held}));
    Frame(d, g, 50);
    CHECK(d.LiveMask() == bit);

    d.SetInput(Wants({}));  // the player left: kept for the grace, but not shown
    Frame(d, g, 60);
    CHECK(d.Slots()[0].phase == Phase::live);
    CHECK(d.LiveMask() == 0u);
}

TEST_CASE("puppet (row 469): NoCopyMask after 3 refusals in a row, cleared by a made create and by leaving") {
    Game g;
    std::vector<std::string> log;
    Director d([&](const std::string& line) { log.push_back(line); });
    d.SetInput(Wants({At(1, 0, 0, 0)}));
    g.create_result = 0;  // the game refuses (no row for the actor in the table it reads)
    Frame(d, g, 0);       // the block, refused 1
    CHECK(d.NoCopyMask() == 0u);
    Frame(d, g, 1000);  // refused 2
    CHECK(d.NoCopyMask() == 0u);
    Frame(d, g, 2000);  // refused 3 (counted after this frame's mask)
    CHECK(d.NoCopyMask() == 0u);
    Frame(d, g, 3000);  // the next frame: marked
    CHECK(d.NoCopyMask() == 1u << 1);
    CHECK(d.LiveMask() == 0u);
    int said = 0;
    for (const auto& line : log) said += line == "coop: P1: no copy here (refused 3x): shown by name tag and fairy";
    CHECK(said == 1);
    Frame(d, g, 3500);
    CHECK(d.NoCopyMask() == 1u << 1);
    said = 0;
    for (const auto& line : log) said += line.find("no copy here") != std::string::npos ? 1 : 0;
    CHECK(said == 1);  // once while it stays set

    // The player leaves our place: cleared, and the count starts again when they come back.
    d.SetInput(Wants({}));
    Frame(d, g, 4000);
    CHECK(d.NoCopyMask() == 0u);
    d.SetInput(Wants({At(1, 0, 0, 0)}));
    Frame(d, g, 7000);  // refused 1 of a new streak
    CHECK(d.NoCopyMask() == 0u);

    // A made create ends the streak; the copy goes live and the bit stays clear.
    Game g2;
    Director d2;
    d2.SetInput(Wants({At(1, 0, 0, 0)}));
    g2.create_result = 0;
    Frame(d2, g2, 0);
    Frame(d2, g2, 1000);
    Frame(d2, g2, 2000);
    Frame(d2, g2, 3000);
    REQUIRE(d2.NoCopyMask() == 1u << 1);
    g2.create_result = 1;
    for (std::uint64_t t = 7000; t <= 7300; t += 50) Frame(d2, g2, t);
    CHECK(d2.NoCopyMask() == 0u);
}

TEST_CASE("puppet (row 469): a create still pending is no 'no copy' before 15 s, a hidden target never is") {
    Game g;
    Director d;
    // Wanted, never refused, never live (the create not asked yet: Input::settle_ms, as any copy still coming).
    const auto wants = [](std::string scene = "KokiriForest_Child", CoopPuppet::Show show = CoopPuppet::Show::show) {
        Target t = At(1, 0, 0, 0);
        t.show = show;
        auto in = Wants({t}, std::move(scene));
        in.settle_ms = 1000000;
        return in;
    };
    d.SetInput(wants());
    Frame(d, g, 1000);
    Frame(d, g, 10000);  // 9 s
    CHECK(d.NoCopyMask() == 0u);
    Frame(d, g, 15999);
    CHECK(d.NoCopyMask() == 0u);
    Frame(d, g, 16000);  // 15 s wanted, never live
    CHECK(d.NoCopyMask() == 1u << 1);
    // Hidden by the plan (another scene, our cutscene): no bit, the wait starts again.
    d.SetInput(wants("KokiriForest_Child", CoopPuppet::Show::hide));
    Frame(d, g, 16100);
    CHECK(d.NoCopyMask() == 0u);
    d.SetInput(wants());
    Frame(d, g, 16200);
    CHECK(d.NoCopyMask() == 0u);
    // A scene change starts the wait again too.
    Frame(d, g, 31200);
    REQUIRE(d.NoCopyMask() == 1u << 1);
    d.SetInput(wants("KakarikoVillage_Child"));
    Frame(d, g, 31300);
    CHECK(d.NoCopyMask() == 0u);
    // The pack off for a frame (no game): nothing.
    CoopPuppet::Input none;
    d.SetInput(none);
    Frame(d, g, 50000);
    CHECK(d.NoCopyMask() == 0u);
}

TEST_CASE("puppet (row 469): the tunic fallback zeroes the slot's refusals, not the NoCopyMask streak") {
    Game g;
    g.create_result = 0;
    Director d;
    d.SetInput(Wants({At(1, 0, 0, 0, "CoopPuppet_Child_Blue")}));
    std::uint64_t t = 0;
    for (; t < 60000 && d.FailedTunics().empty(); t += 250) Frame(d, g, t);
    REQUIRE(d.FailedTunics() == std::vector<std::string>{"CoopPuppet_Child_Blue"});
    CHECK(d.NoCopyMask() == 1u << 1);
    Frame(d, g, t + 250);  // the plain puppet asked at once, refused too
    CHECK(d.NoCopyMask() == 1u << 1);
}

namespace {
struct CreatesHeldFor {  // row 469: the module's hold for one test (a global flag), always released after
    explicit CreatesHeldFor(const char* why) { CoopPuppet::SetCreatesHeld(true, why); }
    ~CreatesHeldFor() { CoopPuppet::SetCreatesHeld(false); }
    CreatesHeldFor(const CreatesHeldFor&) = delete;
    CreatesHeldFor& operator=(const CreatesHeldFor&) = delete;
};
}  // namespace

TEST_CASE("puppet (row 469 step 7/8): held bodies are never asked for, no fallback, a no-copy bit at once") {
    Game g;
    std::vector<std::string> log;
    Director d([&](const std::string& line) { log.push_back(line); });
    d.SetInput(Wants({At(1, 0, 0, 0, "CoopPuppet_Child_Cyan_Pvp")}));
    {
        CreatesHeldFor hold("the randomizer seed's size table");
        CHECK(CoopPuppet::CreateHeld("CoopPuppet_Child_Cyan_Pvp"));
        CHECK_FALSE(CoopPuppet::CreateHeld("Dm_Npc_Navi_Look1"));  // the Navi copy is the game's own actor
        std::size_t creates = 0;
        for (std::uint64_t t = 0; t < 60000; t += 250) {
            for (const auto& call : Frame(d, g, t)) creates += call.function == kBase + addr::kCreate ? 1 : 0;
            if (t == 0) CHECK(d.NoCopyMask() == 1u << 1);  // the first frame
        }
        CHECK(creates == 0);
        CHECK(d.FailedTunics().empty());  // no false 'no tunic colours'
        CHECK(d.NoCopyMask() == 1u << 1);
        int held = 0, refused = 0, no_copy = 0;
        for (const auto& line : log) {
            held += line.find("bodies held (the randomizer seed's size table)") != std::string::npos ? 1 : 0;
            refused += line.find("refused") != std::string::npos ? 1 : 0;
            no_copy += line == "coop: P1: no copy here (bodies held: the randomizer seed's size table): shown by name "
                               "tag and fairy";
        }
        CHECK(held == 1);
        CHECK(refused == 0);
        CHECK(no_copy == 1);
    }
    // Released: the create is asked at once.
    auto calls = Frame(d, g, 60000);
    bool asked = false;
    for (const auto& call : calls) asked = asked || call.function == kBase + addr::kCreate;
    CHECK(asked);
}

TEST_CASE("puppet (row 469 step 8): only a player whose own body is held is a no-copy bit at once") {
    Game g;
    Director d;
    d.SetInput(Wants({At(1, 0, 0, 0, "CoopNative_Child"), At(2, 0, 0, 0, "CoopPuppet_Child_Blue")}));
    CoopPuppet::SetCreatesHeld(true, "no puppet guard", "CoopPuppet_");  // (Hookshot: Link puppets only)
    Frame(d, g, 0);
    CoopPuppet::SetCreatesHeld(false);
    CHECK(d.NoCopyMask() == 1u << 2);  // P1's real Player is not held: it may still come
}

TEST_CASE("puppet (row 469 step 7): a refusal answered by our hold is not counted as the game's") {
    Game g;
    g.create_result = 0;
    Director d;
    d.SetInput(Wants({At(1, 0, 0, 0, "CoopPuppet_Child_Blue")}));
    Frame(d, g, 0);  // the block + refused 1 (the game's own)
    {
        // The module set the hold in the same call that answered 0 (coop_hookshot.cpp Refused -> HoldBodies).
        CreatesHeldFor hold("no puppet guard");
        for (std::uint64_t t = 250; t < 60000; t += 250) Frame(d, g, t);
        CHECK(d.FailedTunics().empty());
    }
}

TEST_CASE("puppet planner (row 469 step 9): a failed _Pvp tunic copy falls back to the plain copy") {
    CoopPuppet::PlannerSettings s;
    s.tunics = true;
    s.green_puppet = false;
    CoopPuppet::Planner p(s);
    const std::optional<std::string> cyan = std::string("Cyan");
    CHECK(p.ActorFor(false, std::nullopt, 0, cyan, false, true) == "CoopPuppet_Child_Cyan");
    // Velvet's log L22698: the Director put the name it made, with _Pvp, on the failed list.
    p.SetFailedTunics({"CoopPuppet_Child_Cyan_Pvp"});
    CHECK(p.ActorFor(false, std::nullopt, 0, cyan, false, true) == "CoopPuppet_Child");  // its twin: _Child_Pvp
    // Without PvP the _Pvp copy's failure says nothing about the plain tunic copy.
    CHECK(p.ActorFor(false, std::nullopt, 0, cyan, false, false) == "CoopPuppet_Child_Cyan");
    // The plain name failing still falls back with PvP on (as before).
    p.SetFailedTunics({"CoopPuppet_Child_Cyan"});
    CHECK(p.ActorFor(false, std::nullopt, 0, cyan, false, true) == "CoopPuppet_Child");
}

TEST_CASE("puppet planner: scene and cutscene rules, actor by age, animation passed on") {
    CoopPuppet::Planner p;
    std::vector<CoopPuppet::Remote> remotes(3);
    remotes[0].number = 1;
    remotes[0].scene = "Kokiri";
    remotes[0].anim = CoopPuppet::Anim{"Wait", 3.0f, 1.0f};
    remotes[0].anim_serial = 7;
    remotes[1].number = 2;
    remotes[1].scene = "Kokiri";
    remotes[1].adult = true;
    remotes[1].status = coop::protocol::status::in_cutscene;
    remotes[2].number = 3;  // scene not known

    auto in = p.Plan(kBase, std::string("Kokiri"), std::nullopt, false, remotes, 0);
    REQUIRE(in.targets.size() == 2);
    CHECK(in.targets[0].show == CoopPuppet::Show::show);
    CHECK(in.targets[0].actor == "CoopPuppet_Child_Blue");  // player 1: blue
    REQUIRE(in.targets[0].anim);
    CHECK(in.targets[0].anim->name == "Wait");
    CHECK(in.targets[0].anim_serial == 7u);
    CHECK(in.targets[1].show == CoopPuppet::Show::hold);  // their cutscene
    CHECK(in.targets[1].actor == "CoopPuppet_Adult_Red");  // player 2: red

    // Our cutscene: every puppet here kept but hidden.
    in = p.Plan(kBase, std::string("Kokiri"), std::nullopt, true, remotes, 10);
    REQUIRE(in.targets.size() == 2);
    CHECK(in.targets[0].show == CoopPuppet::Show::hide);
    CHECK(in.targets[1].show == CoopPuppet::Show::hide);

    // An actor named in the settings wins over age.
    CoopPuppet::PlannerSettings s;
    s.actor = "Animal_Cow_LinkHouse";
    CoopPuppet::Planner cow(s);
    in = cow.Plan(kBase, std::string("Kokiri"), std::nullopt, false, remotes, 0);
    REQUIRE(in.targets.size() == 2);
    CHECK(in.targets[1].actor == "Animal_Cow_LinkHouse");
}

TEST_CASE("puppet planner: riding shows (issue 199), the Ocarina plays through their cutscene") {
    CoopPuppet::Planner p;
    std::vector<CoopPuppet::Remote> remotes(3);
    remotes[0].number = 1;
    remotes[0].scene = "HyruleField_Adult";
    remotes[0].adult = true;
    remotes[0].anim = CoopPuppet::Anim{"HorseMove", 0.0f, 1.0f};
    remotes[1].number = 2;
    remotes[1].scene = "HyruleField_Child";
    remotes[1].status = coop::protocol::status::in_cutscene;
    remotes[1].anim = CoopPuppet::Anim{"OcarinaReadyStart", 0.0f, 1.0f};
    remotes[2].number = 3;
    remotes[2].scene = "HyruleField_Child";
    remotes[2].status = coop::protocol::status::in_cutscene;
    remotes[2].anim = CoopPuppet::Anim{"DemoOcarinaMelodyGet", 0.0f, 1.0f};  // a song taught

    auto in = p.Plan(kBase, std::string("HyruleField_Child"), std::nullopt, false, remotes, 0);
    REQUIRE(in.targets.size() == 3);
    CHECK(in.targets[0].show == CoopPuppet::Show::show);  // on its horse copy, never parked
    CHECK(std::string(in.targets[0].why) == "riding");
    CHECK(in.targets[1].show == CoopPuppet::Show::show);
    CHECK(std::string(in.targets[1].why) == "ocarina");
    CHECK(in.targets[2].show == CoopPuppet::Show::hold);
    CHECK(std::string(in.targets[2].why) == "their cutscene");

    // Getting off: shown again.
    remotes[0].anim = CoopPuppet::Anim{"DismountHorse", 0.0f, 1.0f};
    in = p.Plan(kBase, std::string("HyruleField_Child"), std::nullopt, false, remotes, 10);
    CHECK(in.targets[0].show == CoopPuppet::Show::show);

    // Our cutscene hides them all, with why.
    in = p.Plan(kBase, std::string("HyruleField_Child"), std::nullopt, true, remotes, 20);
    REQUIRE(in.targets.size() == 3);
    for (const auto& t : in.targets) {
        CHECK(t.show == CoopPuppet::Show::hide);
        CHECK(std::string(t.why) == "our cutscene");
    }
}

TEST_CASE("puppet planner: a crawlspace hides the crawler, a downed crawl and the way out show (issue 86)") {
    CoopPuppet::Planner p;
    std::vector<CoopPuppet::Remote> remotes(4);
    const char* kCommands[] = {"Crouch", "CrouchLockOnMove", "CrouchLockOnMove", "CrouchLockOnMoveEnd"};
    for (int i = 0; i < 4; ++i) {
        remotes[i].number = static_cast<std::uint8_t>(i + 1);
        remotes[i].scene = "KokiriForest_Child";
        remotes[i].anim = CoopPuppet::Anim{kCommands[i], 0.0f, 1.0f};
    }
    remotes[1].status = coop::protocol::status::in_cutscene;  // a crawl their game runs as an event: not held
    remotes[2].downed = true;                                  // DBNO's crawl in the open

    auto in = p.Plan(kBase, std::string("KokiriForest_Child"), std::nullopt, false, remotes, 0);
    REQUIRE(in.targets.size() == 4);
    CHECK(in.targets[0].show == CoopPuppet::Show::hide);
    CHECK(std::string(in.targets[0].why) == "crawlspace");
    CHECK(in.targets[1].show == CoopPuppet::Show::hide);
    CHECK(std::string(in.targets[1].why) == "crawlspace");
    CHECK(in.targets[2].show == CoopPuppet::Show::show);  // downed: never hidden
    CHECK(in.targets[3].show == CoopPuppet::Show::show);  // the get-up at the way out

    // Out of the tunnel: shown again.
    remotes[0].anim = CoopPuppet::Anim{"Wait", 0.0f, 1.0f};
    in = p.Plan(kBase, std::string("KokiriForest_Child"), std::nullopt, false, remotes, 10);
    CHECK(in.targets[0].show == CoopPuppet::Show::show);

    // Our cutscene still reads as ours for a crawler.
    remotes[0].anim = CoopPuppet::Anim{"Crouch", 0.0f, 1.0f};
    in = p.Plan(kBase, std::string("KokiriForest_Child"), std::nullopt, true, remotes, 20);
    CHECK(in.targets[0].show == CoopPuppet::Show::hide);
    CHECK(std::string(in.targets[0].why) == "our cutscene");
}

TEST_CASE("puppet show changes are logged once each, with why") {
    std::vector<std::string> log;
    Game g;
    Director d([&](const std::string& line) { log.push_back(line); });
    MakeLive(d, g);
    GiveAnimation(g, 9.0f);
    d.SetInput(Wants({Playing("Wait", 9.0f, 1)}));
    Frame(d, g, 20);
    auto count = [&](const std::string& text) {
        return std::count_if(log.begin(), log.end(), [&](const std::string& l) {
            return l.find(text) != std::string::npos;
        });
    };
    CHECK(count("show -> ") == 0);
    Target parked = Playing("Wait", 9.0f, 1, CoopPuppet::Show::hide);
    parked.why = "riding";
    d.SetInput(Wants({parked}));
    Frame(d, g, 30);
    Frame(d, g, 40);
    CHECK(count("P1 show -> hide (riding)") == 1);
    d.SetInput(Wants({Playing("Wait", 9.0f, 1)}));
    Frame(d, g, 50);
    CHECK(count("P1 hide -> show") == 1);
}

namespace {
CoopPuppet::Input Drawing(std::vector<Target> targets, std::uint64_t drawn_since_ms,
                          std::string scene = "KokiriForest_Child") {
    auto in = Wants(std::move(targets), std::move(scene));
    in.camera = true;
    in.drawn_since_ms = drawn_since_ms;
    return in;
}
}  // namespace

TEST_CASE("puppet join: no create while the game loads, at once when it draws") {
    Game g;
    Director d;
    // The scene is readable at 0 but the loading screen has no camera.
    d.SetInput(Drawing({At(1, 0, 0, 0)}, 0));
    auto calls = Frame(d, g, 0);
    REQUIRE(calls.size() == 1);  // the block only
    CHECK(calls[0].function == kBase + addr::kMalloc);
    CHECK(Frame(d, g, 3000).empty());
    CHECK(d.Slots()[0].phase == Phase::idle);
    // Drawn again from 3400: not yet...
    d.SetInput(Drawing({At(1, 0, 0, 0)}, 3400));
    CHECK(Frame(d, g, 3400 + Director::kDrawnMs - 1).empty());
    // ...then created, in the same scene, no retry wait.
    calls = Frame(d, g, 3400 + Director::kDrawnMs);
    REQUIRE(calls.size() == 1);
    CHECK(calls[0].function == kBase + addr::kCreate);
}

TEST_CASE("puppet join: drawing that never broke over a scene change waits the steady time") {
    Game g;
    Director d;
    d.SetInput(Drawing({}, 100, "A"));
    Frame(d, g, 1000);
    // New scene at 2000, the camera unbroken since 100 (begun before it).
    d.SetInput(Drawing({At(1, 0, 0, 0)}, 100, "B"));
    auto calls = Frame(d, g, 2000);
    REQUIRE(calls.size() == 1);  // the block only
    CHECK(Frame(d, g, 2000 + Director::kSteadyMs - 1).empty());
    calls = Frame(d, g, 2000 + Director::kSteadyMs);
    REQUIRE(calls.size() == 1);
    CHECK(calls[0].function == kBase + addr::kCreate);
}

TEST_CASE("puppet join: one already drawing creates at once (the other player joins)") {
    Game g;
    Director d;
    d.SetInput(Drawing({}, 100));
    Frame(d, g, 50);
    d.SetInput(Drawing({At(1, 0, 0, 0)}, 100));
    const auto calls = Frame(d, g, 60000);
    REQUIRE(calls.size() == 2);
    CHECK(calls[1].function == kBase + addr::kCreate);
}

TEST_CASE("puppet join: deleted by a load before the camera goes, made again after it") {
    Game g;
    Director d;
    d.SetInput(Drawing({At(1, 0, 0, 0)}, 100));
    CHECK(Frame(d, g, 50).size() == 1);  // the block; not drawn yet
    auto calls = Frame(d, g, 1000);
    REQUIRE(calls.size() == 1);
    g.Spawn(calls[0].x[3]);
    Frame(d, g, 1010);
    Frame(d, g, 1015);
    REQUIRE(d.Slots()[0].phase == Phase::live);
    // The engine deletes it at 5000; the camera is still fresh then.
    g.guest.Set(kActor + addr::kActorState, std::uint32_t{7});
    CHECK(Frame(d, g, 5000).empty());
    CHECK(d.Slots()[0].phase == Phase::idle);
    // The loading screen, then drawn from 9000.
    d.SetInput(Drawing({At(1, 0, 0, 0)}, 0));
    CHECK(Frame(d, g, 5100).empty());
    d.SetInput(Drawing({At(1, 0, 0, 0)}, 9000));
    CHECK(Frame(d, g, 9000 + Director::kDrawnMs - 1).empty());
    calls = Frame(d, g, 9000 + Director::kDrawnMs);
    REQUIRE(calls.size() == 1);
    CHECK(calls[0].function == kBase + addr::kCreate);
}

TEST_CASE("puppet join: a dropped create of the wrong age is followed by the right one at once") {
    Game g;
    Director d;
    d.SetInput(Wants({At(1, 0, 0, 0, "CoopPuppet_Adult")}));
    auto calls = Frame(d, g, 0);
    REQUIRE(calls.size() == 2);
    g.Request(calls[1].x[3]);
    g.guest.Set(kRequest, std::uint32_t{addr::kRequestDrop});
    calls = Frame(d, g, 100);
    REQUIRE(calls.size() == 1);
    CHECK(calls[0].function == kBase + addr::kDropCreate);
    REQUIRE(d.Slots()[0].phase == Phase::idle);
    // The same actor waits 5 s...
    CHECK(Frame(d, g, 200).empty());
    // ...the child, now that the age is read right, does not.
    d.SetInput(Wants({At(1, 0, 0, 0, "CoopPuppet_Child")}));
    calls = Frame(d, g, 300);
    REQUIRE(calls.size() == 1);
    CHECK(calls[0].function == kBase + addr::kCreate);
    CHECK(d.Slots()[0].actor_name == "CoopPuppet_Child");
}

TEST_CASE("puppet join: the wanted actor must settle before a create (age read while loading)") {
    Game g;
    Director d;
    auto in = Wants({At(1, 0, 0, 0, "CoopPuppet_Adult")});
    in.settle_ms = 1000;
    d.SetInput(in);
    auto calls = Frame(d, g, 0);
    REQUIRE(calls.size() == 1);  // the block only
    CHECK(calls[0].function == kBase + addr::kMalloc);
    CHECK(Frame(d, g, 500).empty());
    // The age is read right at 600: the wait starts again, no adult is made.
    in = Wants({At(1, 0, 0, 0, "CoopPuppet_Child")});
    in.settle_ms = 1000;
    d.SetInput(in);
    CHECK(Frame(d, g, 600).empty());
    CHECK(Frame(d, g, 1599).empty());
    calls = Frame(d, g, 1600);
    REQUIRE(calls.size() == 1);
    CHECK(calls[0].function == kBase + addr::kCreate);
    CHECK(d.Slots()[0].actor_name == "CoopPuppet_Child");
}

TEST_CASE("puppet gear: the held item is worn as a bow and follows drawn bit 3") {
    Game g;
    Director d;
    MakeLive(d, g);
    constexpr std::uint64_t kParts = 0x500000000;
    constexpr std::uint64_t kEu = kParts + 0x800;
    g.guest.Map(kParts, 0x3000);
    g.guest.Set(kActor + addr::kActorParts, kParts);
    g.guest.Set(kParts + addr::kPartsEquipmentUser, kEu);
    const std::uint64_t id3 =
        kEu + addr::kEquipSlots + addr::kEquipSlotStride * 3 + addr::kEquipSlotId;
    g.guest.Set(id3, std::uint32_t{0xFFFFFFFF});
    Target t = At(1, 4, 5, 6);
    t.gear[CoopPuppet::kGearHeld] = "";  // nothing held: nothing asked
    t.drawn = std::uint8_t{0};
    d.SetInput(Wants({t}));
    CHECK(Frame(d, g, 20).empty());

    t.gear[CoopPuppet::kGearHeld] = "Weapon_Range_SlingShot";
    d.SetInput(Wants({t}));
    auto calls = Frame(d, g, 30);
    REQUIRE(calls.size() == 1);
    CHECK(calls[0].function == kBase + addr::kEquip);
    CHECK(calls[0].x[0] == kEu);
    CHECK(calls[0].x[1] == 5u);  // the bow kind
    CHECK(calls[0].x[2] == kHeap + block::kGearPtr + 8 * CoopPuppet::kGearHeld);
    std::uint64_t text = 0;
    text = g.guest.Get<std::uint64_t>(calls[0].x[2]);
    CHECK(text == kHeap + block::kGearText + block::kGearCapacity * CoopPuppet::kGearHeld);
    CHECK(text + block::kGearCapacity <= kHeap + block::kGearPtr);  // names end before the cells
    CHECK(block::kGearPtr + 8 * CoopPuppet::kGearCount <= block::kSize);
    CHECK(Frame(d, g, 40).empty());  // worn put away, as its player has it

    // Its player aims: into the hand, once its actor is there.
    t.drawn = std::uint8_t{0x08};
    d.SetInput(Wants({t}));
    CHECK(Frame(d, g, 50).empty());
    g.guest.Set(id3, std::uint32_t{9});
    g.guest.Set(kEu + addr::kEquipSlotBits + 3, addr::kEquipBitInHand);
    calls = Frame(d, g, 60);
    REQUIRE(calls.size() == 1);
    CHECK(calls[0].function == kBase + addr::kEquipChangeState);
    CHECK(calls[0].x[1] == 3u);
    CHECK(calls[0].x[2] == addr::kEquipStateInHand);
    CHECK(Frame(d, g, 70).empty());

    // Put away, also when the player's slot is empty by then.
    t.drawn = std::uint8_t{0};
    t.gear[CoopPuppet::kGearHeld] = "";
    d.SetInput(Wants({t}));
    g.guest.Set(kEu + addr::kEquipSlotBits + 3, addr::kEquipBitAway);
    calls = Frame(d, g, 80);
    REQUIRE(calls.size() == 1);
    CHECK(calls[0].x[1] == 3u);
    CHECK(calls[0].x[2] == addr::kEquipStateAway);
    CHECK(Frame(d, g, 90).empty());
}

TEST_CASE("puppet gear: slingshot out, then the sword: the slingshot goes away, the sword in hand") {
    // held-fix (owner, 0.11): the puppet's slingshot stayed out in the other
    // hand when its player used the sword, and the sword never showed in hand.
    Game g;
    Director d;
    MakeLive(d, g);
    constexpr std::uint64_t kParts = 0x500000000;
    constexpr std::uint64_t kEu = kParts + 0x800;
    g.guest.Map(kParts, 0x3000);
    g.guest.Set(kActor + addr::kActorParts, kParts);
    g.guest.Set(kParts + addr::kPartsEquipmentUser, kEu);
    auto slot_id = [&](int s) {
        return kEu + addr::kEquipSlots + addr::kEquipSlotStride * s + addr::kEquipSlotId;
    };
    auto take = [&](int s, bool in_hand) {  // the game takes a change
        g.guest.Set(kEu + addr::kEquipSlotBits + s,
                    in_hand ? addr::kEquipBitInHand : addr::kEquipBitAway);
        g.slot_state[s] = in_hand ? addr::kEquipStateInHand : addr::kEquipStateAway;
    };
    for (int s = 0; s < 8; ++s) g.guest.Set(slot_id(s), std::uint32_t{0xFFFFFFFF});
    g.guest.Set(slot_id(0), std::uint32_t{3});  // the sword
    g.guest.Set(slot_id(3), std::uint32_t{4});  // the slingshot
    g.slot_state[0] = addr::kEquipStateAway;
    g.slot_state[3] = addr::kEquipStateAway;
    Target t = At(1, 4, 5, 6);
    t.gear[0] = "Weapon_Sword_Kokiri";
    t.gear[CoopPuppet::kGearHeld] = "Weapon_Range_SlingShot";
    t.drawn = std::uint8_t{0};
    d.SetInput(Wants({t}));
    CHECK(Frame(d, g, 20).size() == 2);  // both worn, put away
    CHECK(Frame(d, g, 30).empty());

    // The slingshot out.
    t.drawn = std::uint8_t{0x08};
    d.SetInput(Wants({t}));
    auto calls = Frame(d, g, 40);
    REQUIRE(calls.size() == 1);
    CHECK(calls[0].function == kBase + addr::kEquipChangeState);
    CHECK(calls[0].x[1] == 3u);
    CHECK(calls[0].x[2] == addr::kEquipStateInHand);
    take(3, true);
    CHECK(Frame(d, g, 300).size() == 1);  // asked again, now seen taken
    CHECK(Frame(d, g, 310).empty());

    // The sword out (the reader sends the slingshot put away): both change.
    t.drawn = std::uint8_t{0x01};
    d.SetInput(Wants({t}));
    calls = Frame(d, g, 320);
    REQUIRE(calls.size() == 1);
    CHECK(calls[0].x[1] == 0u);
    CHECK(calls[0].x[2] == addr::kEquipStateInHand);
    take(0, true);
    calls = Frame(d, g, 600);
    REQUIRE(calls.size() == 2);  // the sword seen taken, then the slingshot
    CHECK(calls[1].x[1] == 3u);
    CHECK(calls[1].x[2] == addr::kEquipStateAway);
    take(3, false);
    CHECK(Frame(d, g, 900).size() == 1);
    CHECK(Frame(d, g, 910).empty());

    // The puppet's own animation puts its sword away: the game's state read
    // shows it, and the sword is asked into the hand again.
    g.slot_state[0] = addr::kEquipStateAway;
    g.guest.Set(kEu + addr::kEquipSlotBits + 0, std::uint8_t{0});
    g.state_checks.clear();
    calls.clear();
    std::uint64_t now = 1000;
    for (; now < 4000 && calls.empty(); now += 100) {
        calls = Frame(d, g, now);
    }
    REQUIRE(calls.size() == 1);
    CHECK(now <= 2600);  // within two check rounds
    CHECK(calls[0].function == kBase + addr::kEquipChangeState);
    CHECK(calls[0].x[1] == 0u);
    CHECK(calls[0].x[2] == addr::kEquipStateInHand);
    REQUIRE_FALSE(g.state_checks.empty());
    CHECK(g.state_checks.back().function == kBase + addr::kEquipState);
    CHECK(g.state_checks.back().x[0] == kEu);
    CHECK(g.state_checks.back().x[1] == 0u);
    take(0, true);

    // Both put away: the sword goes away (the game took the last ask late,
    // so a check finds it in hand), and nothing is asked again after.
    t.drawn = std::uint8_t{0};
    d.SetInput(Wants({t}));
    calls.clear();
    for (now = 3000; now < 6000 && calls.empty(); now += 100) {
        calls = Frame(d, g, now);
    }
    REQUIRE(calls.size() == 1);
    CHECK(calls[0].x[1] == 0u);
    CHECK(calls[0].x[2] == addr::kEquipStateAway);
    take(0, false);
    CHECK(Frame(d, g, now + 300).size() == 1);  // asked again, now seen taken
    g.state_checks.clear();
    for (now += 400; now < 9000; now += 300) {
        CHECK(Frame(d, g, now).empty());  // checks only: the game has both as set
    }
    CHECK(g.state_checks.size() >= 4);
}

TEST_CASE("puppet gear: a piece its animation keeps undoing is set again, said once until it holds") {
    Game g;
    std::vector<std::string> log;
    Director d([&](const std::string& line) { log.push_back(line); });
    MakeLive(d, g);
    constexpr std::uint64_t kParts = 0x500000000;
    constexpr std::uint64_t kEu = kParts + 0x800;
    g.guest.Map(kParts, 0x3000);
    g.guest.Set(kActor + addr::kActorParts, kParts);
    g.guest.Set(kParts + addr::kPartsEquipmentUser, kEu);
    for (int s = 0; s < 8; ++s) {
        g.guest.Set(kEu + addr::kEquipSlots + addr::kEquipSlotStride * s + addr::kEquipSlotId,
                    std::uint32_t{s == 0 ? 3u : 0xFFFFFFFFu});
    }
    g.guest.Set(kEu + addr::kEquipSlotBits + 0, addr::kEquipBitInHand);  // every ask taken
    g.slot_state[0] = addr::kEquipStateAway;  // but the game keeps putting it away
    Target t = At(1, 4, 5, 6);
    t.gear[0] = "Weapon_Sword_Kokiri";
    t.drawn = std::uint8_t{0x01};
    d.SetInput(Wants({t}));
    auto said = [&] {
        return std::count_if(log.begin(), log.end(), [](const std::string& l) {
            return l.find("not as set: set again") != std::string::npos;
        });
    };
    int asks = 0;
    for (std::uint64_t now = 20; now < 5000; now += 100) {
        for (const Call& c : Frame(d, g, now)) {
            asks += c.function == kBase + addr::kEquipChangeState ? 1 : 0;
        }
    }
    CHECK(asks >= 5);    // asked again each time a check finds it away
    CHECK(said() == 1);  // said once
    // It holds for a check, then is undone again: said again.
    g.slot_state[0] = addr::kEquipStateInHand;
    for (std::uint64_t now = 5000; now < 6500; now += 100) Frame(d, g, now);
    CHECK(said() == 1);
    g.slot_state[0] = addr::kEquipStateAway;
    for (std::uint64_t now = 6500; now < 8000; now += 100) Frame(d, g, now);
    CHECK(said() == 2);
}

TEST_CASE("puppet gear: a piece the game made anew is put into the hand again") {
    Game g;
    Director d;
    MakeLive(d, g);
    constexpr std::uint64_t kParts = 0x500000000;
    constexpr std::uint64_t kEu = kParts + 0x800;
    g.guest.Map(kParts, 0x3000);
    g.guest.Set(kActor + addr::kActorParts, kParts);
    g.guest.Set(kParts + addr::kPartsEquipmentUser, kEu);
    const std::uint64_t sword_id = kEu + addr::kEquipSlots + addr::kEquipSlotId;
    const std::uint64_t record = kEu + addr::kEquipRecords + addr::kEquipRecordInHand;
    g.guest.Set(sword_id, std::uint32_t{3});
    Target t = At(1, 4, 5, 6);
    t.gear[0] = "Weapon_Sword_Kokiri";
    t.drawn = std::uint8_t{0x01};
    d.SetInput(Wants({t}));
    auto calls = Frame(d, g, 20);
    REQUIRE(calls.size() == 2);  // worn, then into the hand
    CHECK(calls[1].function == kBase + addr::kEquipChangeState);
    // The slot record's byte is not the state: it does not count as taken.
    g.guest.Set(record, std::uint8_t{1});
    CHECK(Frame(d, g, 300).size() == 1);  // not taken yet: asked again
    g.guest.Set(kEu + addr::kEquipSlotBits + 0, addr::kEquipBitInHand);
    CHECK(Frame(d, g, 600).size() == 1);
    CHECK(Frame(d, g, 900).empty());  // taken

    // The game makes the sword again (another id): the new one is put away.
    g.guest.Set(sword_id, std::uint32_t{9});
    calls = Frame(d, g, 910);
    REQUIRE(calls.size() == 1);
    CHECK(calls[0].function == kBase + addr::kEquipChangeState);
    CHECK(calls[0].x[1] == 0u);
    CHECK(calls[0].x[2] == addr::kEquipStateInHand);
}

TEST_CASE("puppet gear: the debug log lists every slot that holds a piece") {
    Game g;
    std::vector<std::string> log;
    Director d([&](const std::string& line) { log.push_back(line); }, false, true);
    MakeLive(d, g);
    constexpr std::uint64_t kParts = 0x500000000;
    constexpr std::uint64_t kEu = kParts + 0x800;
    constexpr std::uint64_t kPiece = kParts + 0x2800;
    g.guest.Map(kParts, 0x3000);
    g.guest.Set(kActor + addr::kActorParts, kParts);
    g.guest.Set(kParts + addr::kPartsEquipmentUser, kEu);
    for (std::uint32_t s = 0; s < 8; ++s) {
        g.guest.Set(kEu + addr::kEquipSlots + addr::kEquipSlotStride * s + addr::kEquipSlotId,
                    std::uint32_t{0xFFFFFFFF});
    }
    // A piece in slot 2 (not one of the drawable ones), 1 above the puppet.
    const std::uint64_t link = kEu + addr::kEquipSlots + addr::kEquipSlotStride * 2;
    g.guest.Set(link + addr::kEquipSlotId, std::uint32_t{0x21});
    g.guest.Set(link + addr::kEquipSlotHolder, kPiece);  // holder and piece in one place
    g.guest.Set(kPiece + addr::kHolderActor, kPiece + 0x100);
    g.guest.Set(kPiece + 0x100 + addr::kActorState, std::uint32_t{4});
    CoopPuppet::Vec3 own{};
    g.guest.Read(kActor + addr::kActorPosition, &own, sizeof(own));
    g.guest.Set(kPiece + 0x100 + addr::kActorPosition, CoopPuppet::Vec3{own[0], own[1] + 1.0f, own[2]});
    g.guest.Set(kEu + addr::kEquipRecords + addr::kEquipRecordStride * 2 + addr::kEquipRecordFlags,
                std::uint32_t{0x800});
    Frame(d, g, 5000);
    std::string slots;
    for (const auto& line : log) {
        if (line.find("slots (puppet") != std::string::npos) {
            slots = line;
        }
    }
    CHECK(slots.find("slot 2: id 0x21") != std::string::npos);
    CHECK(slots.find(" state 4 up ") != std::string::npos);
    CHECK(slots.find("flags 0x800") != std::string::npos);
    CHECK(slots.find("slot 0:") == std::string::npos);
}

TEST_CASE("puppet gear: nothing is worn while parked, a piece left behind is worn again") {
    Game g;
    std::vector<std::string> log;
    Director d([&](const std::string& line) { log.push_back(line); });
    MakeLive(d, g);
    constexpr std::uint64_t kParts = 0x500000000;
    constexpr std::uint64_t kEu = kParts + 0x800;
    constexpr std::uint64_t kHolder = kParts + 0x2800;
    constexpr std::uint64_t kPiece = kParts + 0x2900;
    g.guest.Map(kParts, 0x3000);
    g.guest.Set(kActor + addr::kActorParts, kParts);
    g.guest.Set(kParts + addr::kPartsEquipmentUser, kEu);
    for (std::uint32_t s = 0; s < 8; ++s) {
        g.guest.Set(kEu + addr::kEquipSlots + addr::kEquipSlotStride * s + addr::kEquipSlotId,
                    std::uint32_t{0xFFFFFFFF});
    }
    Target t = At(1, 4, 5, 6);
    t.gear[0] = "Weapon_Sword_Kokiri";
    t.drawn = std::uint8_t{0};

    // Parked (our event): no equip call.
    t.show = CoopPuppet::Show::hide;
    d.SetInput(Wants({t}));
    CHECK(Frame(d, g, 20).empty());

    // Shown: worn.
    t.show = CoopPuppet::Show::show;
    d.SetInput(Wants({t}));
    auto calls = Frame(d, g, 30);
    REQUIRE(calls.size() == 1);
    CHECK(calls[0].function == kBase + addr::kEquip);
    CHECK(Frame(d, g, 40).empty());

    // The game's sword is next to the puppet: nothing more.
    const std::uint64_t link = kEu + addr::kEquipSlots;
    g.guest.Set(link + addr::kEquipSlotId, std::uint32_t{0x30});
    g.guest.Set(link + addr::kEquipSlotHolder, kHolder);
    g.guest.Set(kHolder + addr::kHolderActor, kPiece);
    g.guest.Set(kPiece + addr::kActorState, addr::kStatePresent);
    CoopPuppet::Vec3 own{};
    g.guest.Read(kActor + addr::kActorPosition, &own, sizeof(own));
    g.guest.Set(kPiece + addr::kActorPosition, CoopPuppet::Vec3{own[0], own[1] + 0.9f, own[2]});
    CHECK(Frame(d, g, 50).empty());

    // Far for one reading only (a frame behind a jump): nothing.
    g.guest.Set(kPiece + addr::kActorPosition, CoopPuppet::Vec3{own[0], own[1] - 499.0f, own[2]});
    CHECK(Frame(d, g, 60).empty());
    g.guest.Set(kPiece + addr::kActorPosition, CoopPuppet::Vec3{own[0], own[1] + 0.9f, own[2]});
    CHECK(Frame(d, g, 200).empty());

    // It stays 500 below (made while parked): still far 100 ms later, worn again.
    g.guest.Set(kPiece + addr::kActorPosition, CoopPuppet::Vec3{own[0], own[1] - 499.0f, own[2]});
    CHECK(Frame(d, g, 300).empty());  // first far reading
    calls = Frame(d, g, 400);
    REQUIRE(calls.size() == 1);
    CHECK(calls[0].function == kBase + addr::kEquip);
    CHECK(Frame(d, g, 450).empty());
    CHECK(Frame(d, g, 1300).empty());  // at most once a second

    // Wearing it again does not bring it up: two more tries, then given up with one line.
    CHECK(Frame(d, g, 1400).empty());
    CHECK(Frame(d, g, 1500).size() == 1);  // try 2
    CHECK(Frame(d, g, 2600).empty());
    CHECK(Frame(d, g, 2700).size() == 1);  // try 3
    CHECK(Frame(d, g, 3800).empty());
    CHECK(Frame(d, g, 3900).empty());       // given up
    CHECK(Frame(d, g, 6000).empty());
    int tries = 0;
    int given_up = 0;
    for (const auto& line : log) {
        tries += line.find("worn again") != std::string::npos ? 1 : 0;
        given_up += line.find("given up") != std::string::npos ? 1 : 0;
    }
    CHECK(tries == 3);
    CHECK(given_up == 1);
}

TEST_CASE("puppet gear (row 320): a twin the game did not make falls back to the 0.12.0 copy, made twins stay") {
    Game g;
    std::vector<std::string> log;
    Director d([&](const std::string& line) { log.push_back(line); });
    MakeLive(d, g);
    constexpr std::uint64_t kParts = 0x500000000;
    constexpr std::uint64_t kEu = kParts + 0x800;
    constexpr std::uint64_t kHolder = kParts + 0x2800;
    constexpr std::uint64_t kPiece = kParts + 0x2900;
    constexpr std::uint64_t kName = kParts + 0x2a00;
    g.guest.Map(kParts, 0x3000);
    g.guest.Set(kActor + addr::kActorParts, kParts);
    g.guest.Set(kParts + addr::kPartsEquipmentUser, kEu);
    for (std::uint32_t s = 0; s < 8; ++s) {
        g.guest.Set(kEu + addr::kEquipSlots + addr::kEquipSlotStride * s + addr::kEquipSlotId,
                    std::uint32_t{0xFFFFFFFF});
    }
    const auto worn_name = [&](const Call& c) {
        std::uint64_t text = 0;
        REQUIRE(g.guest.Read(c.x[2], &text, 8));
        std::array<char, 64> name{};
        REQUIRE(g.guest.Read(text, name.data(), name.size() - 1));
        return std::string(name.data());
    };
    const auto made = [&](const std::string& name) {   // the game's piece in the shield's slot (4), next to the puppet
        const std::uint64_t link = kEu + addr::kEquipSlots + addr::kEquipSlotStride * 4;
        g.guest.Set(link + addr::kEquipSlotId, std::uint32_t{0x40});
        g.guest.Set(link + addr::kEquipSlotHolder, kHolder);
        g.guest.Set(kHolder + addr::kHolderActor, kPiece);
        g.guest.Set(kPiece + addr::kActorState, addr::kStatePresent);
        CoopPuppet::Vec3 own{};
        g.guest.Read(kActor + addr::kActorPosition, &own, sizeof(own));
        g.guest.Set(kPiece + addr::kActorPosition, own);
        std::array<char, 64> text{};
        std::memcpy(text.data(), name.data(), name.size());
        g.guest.Write(kName, text.data(), text.size());
        g.guest.Set(kPiece + addr::kActorName, kName);
    };
    Target t = At(1, 4, 5, 6);
    t.gear[1] = "Weapon_Shield_Hylian_Look1_A";
    t.drawn = std::uint8_t{0};
    t.show = CoopPuppet::Show::show;
    d.SetInput(Wants({t}));
    g.equip_result = 1;
    auto calls = Frame(d, g, 30);
    REQUIRE(calls.size() == 1);
    CHECK(worn_name(calls[0]) == "Weapon_Shield_Hylian_Look1_A");

    // Made: nothing more, however long.
    made("Weapon_Shield_Hylian_Look1_A");
    CHECK(Frame(d, g, 100).empty());
    CHECK(Frame(d, g, 5000).empty());

    // Not made (our save's shield in its slot): first reading, then still so kRefusedForMs later: worn again once
    // (gear-refused-0130: the game's own equip from our save may have come after ours), not judged yet.
    made("Weapon_Shield_Hylian");
    CHECK(Frame(d, g, 6000).empty());
    CHECK(Frame(d, g, 6000 + Director::kRefusedForMs - 1).empty());
    calls = Frame(d, g, 6000 + Director::kRefusedForMs);
    REQUIRE(calls.size() == 1);
    CHECK(worn_name(calls[0]) == "Weapon_Shield_Hylian_Look1_A");
    // Still not made after that: the twin is judged, the copy is worn.
    CHECK(Frame(d, g, 8100).empty());
    CHECK(Frame(d, g, 8100 + Director::kRefusedForMs - 1).empty());
    calls = Frame(d, g, 8100 + Director::kRefusedForMs);
    REQUIRE(calls.size() == 1);
    CHECK(calls[0].function == kBase + addr::kEquip);
    CHECK(worn_name(calls[0]) == "Weapon_Shield_Hylian_Look1");
    made("Weapon_Shield_Hylian_Look1");
    CHECK(Frame(d, g, 11000).empty());
    CHECK(Frame(d, g, 20000).empty());   // the copy is not a twin: never judged so
    int said = 0;
    for (const auto& line : log) {
        said += line.find("twin 'Weapon_Shield_Hylian_Look1_A' was not made by the game (its slot holds "
                          "'Weapon_Shield_Hylian')") != std::string::npos ? 1 : 0;
    }
    CHECK(said == 1);

    // For the whole run: a later ask for that twin wears the copy at once; another twin is still asked.
    t.gear[1] = "Weapon_Shield_Hylian_Look2_A";
    d.SetInput(Wants({t}));
    calls = Frame(d, g, 21000);
    REQUIRE(calls.size() == 1);
    CHECK(worn_name(calls[0]) == "Weapon_Shield_Hylian_Look2_A");
    t.gear[1] = "Weapon_Shield_Hylian_Look1_A";
    d.SetInput(Wants({t}));
    calls = Frame(d, g, 22000);
    REQUIRE(calls.size() == 1);
    CHECK(worn_name(calls[0]) == "Weapon_Shield_Hylian_Look1");

    // Nothing in the slot at all counts as not made too.
    t.gear[1] = "Weapon_Shield_Deku_Look3_A";
    d.SetInput(Wants({t}));
    REQUIRE(Frame(d, g, 23000).size() == 1);
    g.guest.Set(kEu + addr::kEquipSlots + addr::kEquipSlotStride * 4 + addr::kEquipSlotId, std::uint32_t{0xFFFFFFFF});
    CHECK(Frame(d, g, 23100).empty());
    calls = Frame(d, g, 23100 + Director::kRefusedForMs);
    REQUIRE(calls.size() == 1);
    CHECK(worn_name(calls[0]) == "Weapon_Shield_Deku_Look3_A");   // (worn again once first)
    CHECK(Frame(d, g, 25200).empty());
    calls = Frame(d, g, 25200 + Director::kRefusedForMs);
    REQUIRE(calls.size() == 1);
    CHECK(worn_name(calls[0]) == "Weapon_Shield_Deku_Look3");
    int again = 0;
    int row198 = 0;
    for (const auto& line : log) {
        again += line.find("(the game's equip from our save, after ours on a new actor): worn again") !=
                         std::string::npos ? 1 : 0;
        row198 += line.find("copy 'Weapon_Shield_Hylian_Look1_A' was not made") != std::string::npos ? 1 : 0;
    }
    CHECK(again == 2);    // once per twin, never twice for the same one
    CHECK(row198 == 0);   // a twin is judged by row 320 alone
}

TEST_CASE("puppet gear (gear-refused-0130): a copy our save's piece replaced is worn again once, then said as row 198") {
    Game g;
    std::vector<std::string> log;
    Director d([&](const std::string& line) { log.push_back(line); });
    MakeLive(d, g);
    constexpr std::uint64_t kParts = 0x500000000;
    constexpr std::uint64_t kEu = kParts + 0x800;
    constexpr std::uint64_t kHolder = kParts + 0x2800;
    constexpr std::uint64_t kPiece = kParts + 0x2900;
    constexpr std::uint64_t kName = kParts + 0x2a00;
    g.guest.Map(kParts, 0x3000);
    g.guest.Set(kActor + addr::kActorParts, kParts);
    g.guest.Set(kParts + addr::kPartsEquipmentUser, kEu);
    for (std::uint32_t s = 0; s < 8; ++s) {
        g.guest.Set(kEu + addr::kEquipSlots + addr::kEquipSlotStride * s + addr::kEquipSlotId,
                    std::uint32_t{0xFFFFFFFF});
    }
    const auto worn_name = [&](const Call& c) {
        std::uint64_t text = 0;
        REQUIRE(g.guest.Read(c.x[2], &text, 8));
        std::array<char, 64> name{};
        REQUIRE(g.guest.Read(text, name.data(), name.size() - 1));
        return std::string(name.data());
    };
    const auto made = [&](const std::string& name) {   // the game's piece in the sword's slot (0), next to the puppet
        const std::uint64_t link = kEu + addr::kEquipSlots;
        g.guest.Set(link + addr::kEquipSlotId, std::uint32_t{0x30});
        g.guest.Set(link + addr::kEquipSlotHolder, kHolder);
        g.guest.Set(kHolder + addr::kHolderActor, kPiece);
        g.guest.Set(kPiece + addr::kActorState, addr::kStatePresent);
        CoopPuppet::Vec3 own{};
        g.guest.Read(kActor + addr::kActorPosition, &own, sizeof(own));
        g.guest.Set(kPiece + addr::kActorPosition, own);
        std::array<char, 64> text{};
        std::memcpy(text.data(), name.data(), name.size());
        g.guest.Write(kName, text.data(), text.size());
        g.guest.Set(kPiece + addr::kActorName, kName);
    };
    const auto count = [&](const std::string& what) {
        int n = 0;
        for (const auto& line : log) n += line.find(what) != std::string::npos ? 1 : 0;
        return n;
    };
    Target t = At(1, 4, 5, 6);
    t.gear[0] = "Weapon_Sword_Kokiri_Look1";
    t.drawn = std::uint8_t{0};
    t.show = CoopPuppet::Show::show;
    d.SetInput(Wants({t}));
    g.equip_result = 1;
    auto calls = Frame(d, g, 30);
    REQUIRE(calls.size() == 1);
    CHECK(worn_name(calls[0]) == "Weapon_Sword_Kokiri_Look1");
    made("Weapon_Sword_Kokiri_Look1");
    CHECK(Frame(d, g, 100).empty());

    // The new actor's setup wears our save's sword over it (rc0121-f775cce75 lane2 A:6285): worn again once.
    made("Weapon_Sword_Kokiri");
    CHECK(Frame(d, g, 1000).empty());
    CHECK(Frame(d, g, 1000 + Director::kRefusedForMs - 1).empty());
    calls = Frame(d, g, 1000 + Director::kRefusedForMs);
    REQUIRE(calls.size() == 1);
    CHECK(worn_name(calls[0]) == "Weapon_Sword_Kokiri_Look1");
    CHECK(count("weapon 'Weapon_Sword_Kokiri_Look1': its slot holds 'Weapon_Sword_Kokiri' (the game's equip from our "
                "save, after ours on a new actor): worn again") == 1);
    CHECK(count("was not made by the game") == 0);

    // Made then: nothing more.
    made("Weapon_Sword_Kokiri_Look1");
    CHECK(Frame(d, g, 3500).empty());
    CHECK(Frame(d, g, 9000).empty());

    // Not made again on this actor: a real refusal, said once (row 198), not worn again.
    made("Weapon_Sword_Kokiri");
    CHECK(Frame(d, g, 10000).empty());
    CHECK(Frame(d, g, 10000 + Director::kRefusedForMs).empty());
    CHECK(Frame(d, g, 20000).empty());
    CHECK(count("weapon copy 'Weapon_Sword_Kokiri_Look1' was not made by the game") == 1);
    CHECK(count("worn again") == 1);
}

TEST_CASE("puppet gear (gear-refused-0130, patch 0058): the actors we dress are published for the equip skip") {
    Game g;
    Director d;
    CHECK_FALSE(d.DressedByUs(kActor));
    MakeLive(d, g);
    CHECK(d.DressedByUs(kActor));          // our puppet: the game's equip from our save is skipped for it
    CHECK_FALSE(d.DressedByUs(0));
    CHECK_FALSE(d.DressedByUs(kActor + 8));  // any other actor (our own Link among them): the game's equip runs
    // The player leaves: while it is being deleted and once gone, no longer skipped.
    d.SetInput(Wants({}));
    CHECK(Frame(d, g, 100).empty());
    const auto calls = Frame(d, g, 100 + Director::kLeaveGraceMs);
    REQUIRE(calls.size() == 1);
    CHECK(calls[0].function == kBase + addr::kRequestDelete);
    CHECK(d.Slots()[0].phase == Phase::deleting);
    Frame(d, g, 200 + Director::kLeaveGraceMs);
    CHECK_FALSE(d.DressedByUs(kActor));
    g.guest.Set(kActor + addr::kActorState, std::uint32_t{8});
    Frame(d, g, 4000 + Director::kLeaveGraceMs);
    CHECK(d.Slots()[0].phase == Phase::idle);
    CHECK_FALSE(d.DressedByUs(kActor));
}

TEST_CASE("puppet: a create the game refuses is asked again after 1 s") {
    Game g;
    Director d;
    d.SetInput(Wants({At(1, 0, 0, 0)}));
    g.create_result = 0;  // the old scene is still going
    auto calls = Frame(d, g, 0);
    REQUIRE(calls.size() == 2);  // the block, the create
    CHECK(calls[1].function == kBase + addr::kCreate);
    CHECK(d.Slots()[0].phase == Phase::idle);
    CHECK(Frame(d, g, Director::kRefusedRetryMs - 1).empty());
    g.create_result = 1;
    calls = Frame(d, g, Director::kRefusedRetryMs);
    REQUIRE(calls.size() == 1);
    CHECK(calls[0].function == kBase + addr::kCreate);
    CHECK(d.Slots()[0].phase == Phase::creating);
}

TEST_CASE("puppet: refused creates slow down, one with a request is waited for") {
    Game g;
    std::vector<std::string> log;
    Director d([&](const std::string& line) { log.push_back(line); });
    d.SetInput(Wants({At(1, 0, 0, 0)}));
    g.create_result = 0;
    REQUIRE(Frame(d, g, 0).size() == 2);  // the block, refused 1
    REQUIRE(Frame(d, g, 1000).size() == 1);  // refused 2
    REQUIRE(Frame(d, g, 2000).size() == 1);  // refused 3: now every 5 s
    CHECK(Frame(d, g, 3000).empty());
    CHECK(Frame(d, g, 6999).empty());
    auto calls = Frame(d, g, 7000);
    REQUIRE(calls.size() == 1);
    CHECK(calls[0].function == kBase + addr::kCreate);
    int said = 0;
    for (const auto& line : log) {
        // (row 469's 'no copy here (refused 3x)' line is the mask's, not a refusal line)
        said += line.find("refused") != std::string::npos && line.find("no copy here") == std::string::npos ? 1 : 0;
    }
    CHECK(said == 1);  // fix-fairy-no-pack-0142: one line (each second, then every 5 s), not every try or step

    // Returned 0 but a request is in the handle: it is waited for, no new create.
    Game g2;
    Director d2;
    d2.SetInput(Wants({At(1, 0, 0, 0)}));
    g2.create_result = 0;
    g2.queue_anyway = true;
    calls = Frame(d2, g2, 0);
    REQUIRE(calls.size() == 2);
    CHECK(d2.Slots()[0].phase == Phase::creating);
    CHECK(Frame(d2, g2, 1500).empty());
}

TEST_CASE("puppet gear: every hand slot and the gauntlets have a piece, kind and name cell") {
    using namespace CoopPuppet;
    // The game's slot kinds: weapon 0, shield 6, head 7, armor 8, boots 9,
    // bow 5, gauntlets 10, sub weapon 1, third weapon 2, tool 11, sub tool 12,
    // the Ocarina's holder as Accessory4 (16) and the Ocarina as Accessory1 (13),
    // the player's own slots for them.
    CHECK(kGearKinds ==
          std::array<std::uint32_t, kGearCount>{0, 6, 7, 8, 9, 5, 10, 1, 2, 11, 12, 16, 13});
    CHECK(kGearKinds[kGearOcarina] == 13);
    CHECK(kGearKinds[kGearOcarinaHolder] == 16);
    // Each kind once, each hand slot at most once, none past the drawn bits.
    for (std::size_t i = 0; i < kGearCount; ++i) {
        for (std::size_t j = i + 1; j < kGearCount; ++j) {
            CHECK(kGearKinds[i] != kGearKinds[j]);
            CHECK((kGearSlots[i] < 0 || kGearSlots[i] != kGearSlots[j]));
        }
        CHECK(kGearSlots[i] < 8);
    }
    CHECK(kGearSlots[kGearSubWeapon] == 1);
    CHECK(kGearSlots[kGearThirdWeapon] == 2);
    CHECK(kGearSlots[kGearTool] == 5);
    CHECK(kGearSlots[kGearSubTool] == 6);
    CHECK(kGearSlots[kGearHand] == -1);
    CHECK(kGearSlots[kGearOcarinaHolder] == -1);  // accessories: no hand slot
    CHECK(kGearSlots[kGearOcarina] == -1);
    // Carried pieces are looked at for "left behind" only while in hand.
    CHECK(GearIsCarried(kGearHeld));
    CHECK(GearIsCarried(kGearTool));
    CHECK_FALSE(GearIsCarried(0));
    CHECK_FALSE(GearIsCarried(kGearHand));
    CHECK_FALSE(GearIsCarried(kGearOcarina));  // worn on the belt, like the sword
    // The block holds a name cell and a pointer for each.
    CHECK(block::kGearText + block::kGearCapacity * kGearCount <= block::kGearPtr);
    CHECK(block::kGearPtr + 8 * kGearCount <= block::kSize);
}

TEST_CASE("puppet gear: a PLAYER_EQUIP becomes the pieces, the sword hand's own actor first") {
    using namespace CoopPuppet;
    coop::protocol::Equipment e;
    e.weapon = "Weapon_Sword_Kokiri";
    e.shield = "Weapon_Shield_Deku";
    e.hand = "Armor_Adult_Gauntlet_Silver";
    e.held = "Weapon_Range_Bow";
    e.tool = "Weapon_Boomerang";
    e.sub_tool = "";
    Gear g = GearOf(e);
    CHECK(g[0] == "Weapon_Sword_Kokiri");  // slot 0 not known: the flag's sword
    CHECK(g[1] == "Weapon_Shield_Deku");
    CHECK(g[kGearHeld] == "Weapon_Range_Bow");
    CHECK(g[kGearHand] == "Armor_Adult_Gauntlet_Silver");
    CHECK(g[kGearTool] == "Weapon_Boomerang");
    CHECK(g[kGearSubTool] == "");
    CHECK_FALSE(g[kGearSubWeapon]);  // not sent: not known
    e.weapon_slot = "";  // nothing in the hand slot: still the flag's sword
    CHECK(GearOf(e)[0] == "Weapon_Sword_Kokiri");
    e.weapon_slot = "Weapon_Sword_DekuStick";  // a stick in the sword hand
    CHECK(GearOf(e)[0] == "Weapon_Sword_DekuStick");
    // Only a mask is worn on the head (row 197): a 0.11.8 sender's Lens of
    // Truth flag is taken off, a mask stays, nothing sent stays unknown.
    CHECK_FALSE(GearOf(e)[kGearHead]);
    e.head = "Armor_GlassTruth";
    CHECK(GearOf(e)[kGearHead] == "");
    e.head = "Armor_Child_GlassTruth";
    CHECK(GearOf(e)[kGearHead] == "");
    e.head = "Armor_Adult_Default_Head";
    CHECK(GearOf(e)[kGearHead] == "");
    e.head = "Armor_Mask_Base";  // the masks' base actor is no mask
    CHECK(GearOf(e)[kGearHead] == "");
    e.head = "Armor_Child_Mask_";
    CHECK(GearOf(e)[kGearHead] == "");
    e.head = "Armor_Child_Mask_Truth";
    CHECK(GearOf(e)[kGearHead] == "Armor_Child_Mask_Truth");
    e.head = "";
    CHECK(GearOf(e)[kGearHead] == "");
}

TEST_CASE("puppet gear: the Ocarina and its belt holder come from PLAYER_EQUIP's ocarina (issue 152)") {
    using namespace CoopPuppet;
    coop::protocol::Equipment e;
    CHECK_FALSE(GearOf(e)[kGearOcarina]);  // not sent: not known
    CHECK_FALSE(GearOf(e)[kGearOcarinaHolder]);
    e.ocarina = "";  // no Ocarina: nothing to wear
    CHECK_FALSE(GearOf(e)[kGearOcarina]);
    e.ocarina = "Item_Ocarina_Fairy";
    Gear g = GearOf(e);
    CHECK(g[kGearOcarina] == "Item_Ocarina_Fairy");
    CHECK(g[kGearOcarinaHolder] == "Item_Ocarina_Fairy_Holder");
    e.ocarina = "Item_Ocarina_Time";
    g = GearOf(e);
    CHECK(g[kGearOcarina] == "Item_Ocarina_Time");
    CHECK(g[kGearOcarinaHolder] == "Item_Ocarina_Time_Holder");
    e.ocarina = "Weapon_Sword_Kokiri";  // not an Ocarina: not worn as one
    CHECK_FALSE(GearOf(e)[kGearOcarina]);
}

TEST_CASE("puppet gear: the Ocarina is equipped as Accessory1 and its holder as Accessory4, as the player wears them") {
    Game g;
    Director d;
    MakeLive(d, g);
    constexpr std::uint64_t kParts = 0x500000000;
    constexpr std::uint64_t kEu = kParts + 0x800;
    g.guest.Map(kParts, 0x3000);
    g.guest.Set(kActor + addr::kActorParts, kParts);
    g.guest.Set(kParts + addr::kPartsEquipmentUser, kEu);
    Target t = At(1, 4, 5, 6);
    t.gear[CoopPuppet::kGearOcarinaHolder] = "Item_Ocarina_Fairy_Holder";
    t.gear[CoopPuppet::kGearOcarina] = "Item_Ocarina_Fairy";
    d.SetInput(Wants({t}));
    const auto calls = Frame(d, g, 30);
    REQUIRE(calls.size() == 2);
    const std::size_t index[] = {CoopPuppet::kGearOcarinaHolder, CoopPuppet::kGearOcarina};
    for (std::size_t k = 0; k < 2; ++k) {
        CHECK(calls[k].function == kBase + addr::kEquip);
        CHECK(calls[k].x[0] == kEu);
        CHECK(calls[k].x[1] == (k == 0 ? 16u : 13u));  // holder Accessory4, Ocarina Accessory1
        CHECK(calls[k].x[2] == kHeap + block::kGearPtr + 8 * index[k]);
        const auto text = g.guest.Get<std::uint64_t>(calls[k].x[2]);
        std::array<char, block::kGearCapacity> name{};
        g.guest.Read(text, name.data(), name.size());
        CHECK(std::string(name.data()) == *t.gear[index[k]]);
    }
    CHECK(Frame(d, g, 40).empty());  // worn: not again
}

TEST_CASE("puppet gear: pieces in hand are put away while the puppet plays the Ocarina") {
    Game g;
    Director d;
    MakeLive(d, g);
    constexpr std::uint64_t kParts = 0x500000000;
    constexpr std::uint64_t kEu = kParts + 0x800;
    g.guest.Map(kParts, 0x3000);
    g.guest.Set(kActor + addr::kActorParts, kParts);
    g.guest.Set(kParts + addr::kPartsEquipmentUser, kEu);
    g.guest.Set(kEu + addr::kEquipSlots + addr::kEquipSlotStride * 4 + addr::kEquipSlotId,
                std::uint32_t{7});
    auto holds = [&](std::uint64_t at) {
        std::vector<Call> out;
        for (const auto& c : Frame(d, g, at)) {
            if (c.function == kBase + addr::kEquipChangeState) {
                out.push_back(c);
            }
        }
        return out;
    };
    Target t = At(1, 4, 5, 6);
    t.gear[1] = "Weapon_Shield_Hylian";
    t.drawn = std::uint8_t{0x10};  // their shield in hand
    d.SetInput(Wants({t}));
    auto calls = holds(20);  // worn and, its actor there, asked into the hand
    REQUIRE(calls.size() == 1);
    CHECK(calls[0].x[1] == 4u);
    CHECK(calls[0].x[2] == addr::kEquipStateInHand);
    g.guest.Set(kEu + addr::kEquipSlotBits + 4, addr::kEquipBitInHand);
    CHECK(holds(400).size() == 1);  // asked again after the wait, the bit seen: taken
    CHECK(holds(410).empty());

    // They play the Ocarina with the shield bit still set: put away.
    t.anim = CoopPuppet::Anim{"DemoOcarina", 0.0f, 1.0f};
    d.SetInput(Wants({t}));
    g.guest.Set(kEu + addr::kEquipSlotBits + 4, addr::kEquipBitAway);
    calls = holds(420);
    REQUIRE(calls.size() == 1);
    CHECK(calls[0].x[1] == 4u);
    CHECK(calls[0].x[2] == addr::kEquipStateAway);
    CHECK(holds(430).empty());

    // The song ends: back in the hand as their bits say.
    t.anim = CoopPuppet::Anim{"Wait", 0.0f, 1.0f};
    d.SetInput(Wants({t}));
    g.guest.Set(kEu + addr::kEquipSlotBits + 4, addr::kEquipBitInHand);
    calls = holds(440);
    REQUIRE(calls.size() == 1);
    CHECK(calls[0].x[2] == addr::kEquipStateInHand);
}

TEST_CASE("puppet gear: a tool is equipped with the tool kind and drawn on its own slot") {
    Game g;
    Director d;
    MakeLive(d, g);
    constexpr std::uint64_t kParts = 0x500000000;
    constexpr std::uint64_t kEu = kParts + 0x800;
    g.guest.Map(kParts, 0x3000);
    g.guest.Set(kActor + addr::kActorParts, kParts);
    g.guest.Set(kParts + addr::kPartsEquipmentUser, kEu);
    Target t = At(1, 4, 5, 6);
    t.gear[CoopPuppet::kGearTool] = "Weapon_Boomerang";
    t.drawn = std::uint8_t{0};
    d.SetInput(Wants({t}));
    auto calls = Frame(d, g, 30);
    REQUIRE(calls.size() == 1);
    CHECK(calls[0].function == kBase + addr::kEquip);
    CHECK(calls[0].x[1] == 11u);  // the tool kind
    CHECK(calls[0].x[2] == kHeap + block::kGearPtr + 8 * CoopPuppet::kGearTool);
    const std::uint64_t text = g.guest.Get<std::uint64_t>(calls[0].x[2]);
    CHECK(text == kHeap + block::kGearText + block::kGearCapacity * CoopPuppet::kGearTool);
    std::array<char, block::kGearCapacity> name{};
    g.guest.Read(text, name.data(), name.size());
    CHECK(std::string(name.data()) == "Weapon_Boomerang");
}

TEST_CASE("fairy join: the fairy waits for the drawing after a load, as her puppet (issue 93)") {
    // The fairies' director is fed by CoopFairy::Follower. Before issue 93 the
    // follower dropped the camera fields, so a fairy was asked for during the
    // loading screen: refused, or made and never drawn.
    Game g;
    Director d;
    CoopFairy::Follower follower;
    auto puppets = Drawing({At(1, 0, 0, 0)}, 0);
    puppets.settle_ms = 1000;
    d.SetInput(follower.Follow(puppets, 0));
    auto calls = Frame(d, g, 0);
    REQUIRE(calls.size() == 1);  // the block only
    CHECK(calls[0].function == kBase + addr::kMalloc);
    CHECK(Frame(d, g, 3000).empty());
    CHECK(d.Slots()[0].phase == Phase::idle);
    // Drawn again from 3400: created once it has drawn kDrawnMs.
    puppets.drawn_since_ms = 3400;
    d.SetInput(follower.Follow(puppets, 3400));
    CHECK(Frame(d, g, 3400 + Director::kDrawnMs - 1).empty());
    calls = Frame(d, g, 3400 + Director::kDrawnMs);
    REQUIRE(calls.size() == 1);
    CHECK(calls[0].function == kBase + addr::kCreate);
}

TEST_CASE("puppet planner: the Ocarina played freely (DemoOcarina) shows through their event bit (#86)") {
    CoopPuppet::Planner p;
    std::vector<CoopPuppet::Remote> remotes(1);
    remotes[0].number = 1;
    remotes[0].scene = "Graveyard_Child";
    remotes[0].status = coop::protocol::status::in_cutscene;
    remotes[0].anim = CoopPuppet::Anim{"EvtWait", 0.0f, 1.0f};  // taking it out: any event
    auto in = p.Plan(kBase, std::string("Graveyard_Child"), std::nullopt, false, remotes, 0);
    REQUIRE(in.targets.size() == 1);
    CHECK(in.targets[0].show == CoopPuppet::Show::hold);
    remotes[0].anim = CoopPuppet::Anim{"DemoOcarina", 0.0f, 1.0f};  // playing
    in = p.Plan(kBase, std::string("Graveyard_Child"), std::nullopt, false, remotes, 10);
    REQUIRE(in.targets.size() == 1);
    CHECK(in.targets[0].show == CoopPuppet::Show::show);
    CHECK(std::string(in.targets[0].why) == "ocarina");
}

TEST_CASE("puppet: up to 15 puppets (16 players) all get made, within the frame's call budget") {
    Game g;
    Director d;
    std::vector<Target> targets;
    for (std::uint8_t n = 2; n <= coop::protocol::kMaxPlayers; ++n) {
        targets.push_back(At(n, n, 0, 0));
    }
    d.SetInput(Wants(targets));
    // Each puppet needs two calls (malloc, create): the budget spreads them over frames.
    const std::size_t frames = (2 * targets.size() + Director::kMaxCallsPerFrame - 1) /
                               Director::kMaxCallsPerFrame;
    for (std::size_t f = 0; f < frames; ++f) {
        CHECK(Frame(d, g, 100 + f).size() <= static_cast<std::size_t>(Director::kMaxCallsPerFrame));
    }
    const auto slots = d.Slots();
    REQUIRE(slots.size() == targets.size());
    for (const auto& s : slots) {
        INFO("P" << int(s.number));
        CHECK(s.phase == Phase::creating);
    }
    CHECK(coop::protocol::kMaxPlayers < 32);  // LiveMask: one bit per player number
}

// LICHII_COOP_NATIVE_PLAYER (coop_native_player.h): the game's own Player_<Age> is made as any
// puppet is, then nothing of ours touches it.
TEST_CASE("native player: Player_Child is created, then left alone and only watched") {
    Game g;
    std::vector<std::string> log;
    Director d([&](const std::string& line) { log.push_back(line); });
    d.SetInput(Wants({At(1, 3, 0, 0, "Player_Child")}));
    auto calls = Frame(d, g, 100);
    REQUIRE(calls.size() == 2);
    CHECK(calls[1].function == kBase + addr::kCreate);
    std::array<char, 32> name{};
    g.guest.Read(kHeap + block::kNameText, name.data(), name.size());
    CHECK(std::string(name.data()) == "Player_Child");
    g.Spawn(calls[1].x[3]);
    CHECK(Frame(d, g, 200).size() == 1);  // the take
    CHECK(Frame(d, g, 210).empty());
    REQUIRE(d.Slots()[0].phase == Phase::live);

    // The other player moves, wears things, plays an animation: no call, no write. (Its EquipmentUser is not
    // there in this fake; with one, their gear is worn: "native look G3" below.)
    Target moved = At(1, 8, 2, -4, "Player_Child");
    moved.anim = CoopPuppet::Anim{};
    moved.anim->name = "Run";
    moved.anim_serial = 1;
    moved.gear[0] = "Weapon_Sword_001";
    moved.drawn = std::uint8_t{1};
    moved.color = 0xff0000u;
    d.SetInput(Wants({moved}));
    for (std::uint64_t t = 300; t < 3000; t += 33) {
        CHECK(Frame(d, g, t).empty());
    }
    CheckPosition(g.guest, kActor + addr::kActorPosition, 0, 0, 0);
    CheckPosition(g.guest, kActor + addr::kActorPositionRequest, 0, 0, 0);
    CHECK(d.LiveMask() == 0u);  // nothing of the puppets' follows it (fairy, pose copy)
    const auto said = [&](const char* what) {
        return std::any_of(log.begin(), log.end(),
                           [&](const std::string& l) { return l.find(what) != std::string::npos; });
    };
    CHECK(said("native player: second 0x400002000 state 4"));
    CHECK(said("first look"));

    // Gone from the plan: deleted as any puppet.
    d.SetInput(Wants({}));
    bool deleted = false;
    for (std::uint64_t t = 3000; t < 3000 + 2 * Director::kLeaveGraceMs && !deleted; t += 100) {
        for (const Call& c : Frame(d, g, t)) {
            deleted = deleted || c.function == kBase + addr::kRequestDelete;
        }
    }
    CHECK(deleted);
}

// design-native-veto section 3 (carry-design-a 12:13): a remote copy's table stays listed while its delete runs (its
// lingering body's event veto vote stays dropped, patch 0053's queries stay off it) and is Cleared on the very
// Director step that sees the actor gone, so no later step finds a freed table listed (a Player made at that address,
// our Link or a local co-op player, keeps its vote).
TEST_CASE("native player: a copy's table is listed until the Director sees it gone, then cleared on that step") {
    CoopNativeGuard::ClearAll();
    Game g;
    Director d;
    constexpr std::uint64_t kParts = 0x500000000;
    d.SetInput(Wants({At(1, 3, 0, 0, "Player_Child")}));
    auto calls = Frame(d, g, 100);
    REQUIRE(calls.size() == 2);
    g.Spawn(calls[1].x[3]);
    CHECK(Frame(d, g, 200).size() == 1);  // the take
    g.guest.Map(kParts, 0x1000);
    g.guest.Set(kActor + addr::kActorParts, kParts);
    for (std::uint64_t t = 210; t < 300; t += 33) CHECK(Frame(d, g, t).empty());
    REQUIRE(d.Slots()[0].phase == Phase::live);
    CHECK(CoopNativeGuard::IsCopy(kParts));  // a remote real Player: listed

    // Gone from the plan: the delete is asked, and while the game still has the body it stays listed.
    d.SetInput(Wants({}));
    bool deleted = false;
    std::uint64_t t = 300;
    for (; t < 300 + 2 * Director::kLeaveGraceMs && !deleted; t += 100) {
        for (const Call& c : Frame(d, g, t)) deleted = deleted || c.function == kBase + addr::kRequestDelete;
    }
    REQUIRE(deleted);
    REQUIRE(d.Slots()[0].phase == Phase::deleting);
    CHECK(Frame(d, g, t).empty());
    CHECK(CoopNativeGuard::IsCopy(kParts));

    // The game is done with it: cleared on this very step (not only by the native player's next frame).
    g.guest.Set(kActor + addr::kActorState, std::uint32_t{8});
    Frame(d, g, t + 100);
    CHECK(d.Slots()[0].phase == Phase::idle);
    CHECK_FALSE(CoopNativeGuard::IsCopy(kParts));
    CoopNativeGuard::ClearAll();
}

TEST_CASE("native player: a live copy seen gone without a delete (a load freed it) is cleared on that step") {
    CoopNativeGuard::ClearAll();
    Game g;
    Director d;
    constexpr std::uint64_t kParts = 0x500000000;
    d.SetInput(Wants({At(1, 3, 0, 0, "Player_Child")}));
    auto calls = Frame(d, g, 100);
    REQUIRE(calls.size() == 2);
    g.Spawn(calls[1].x[3]);
    CHECK(Frame(d, g, 200).size() == 1);
    g.guest.Map(kParts, 0x1000);
    g.guest.Set(kActor + addr::kActorParts, kParts);
    for (std::uint64_t t = 210; t < 300; t += 33) CHECK(Frame(d, g, t).empty());
    REQUIRE(CoopNativeGuard::IsCopy(kParts));
    g.guest.Set(kActor + addr::kActorState, std::uint32_t{9});
    Frame(d, g, 333);
    CHECK(d.Slots()[0].phase != Phase::live);
    CHECK_FALSE(CoopNativeGuard::IsCopy(kParts));
    CoopNativeGuard::ClearAll();
}

TEST_CASE("native player: the planner asks for Player_<Age> only with the switch") {
    CoopPuppet::PlannerSettings s;
    CHECK(CoopPuppet::Planner(s).ActorFor(false, 0xff0000u) != "Player_Child");
    s.native_player = true;
    CHECK(CoopPuppet::Planner(s).ActorFor(false, 0xff0000u) == "CoopNative_Child");  // G2: never Player_<Age>
    CHECK(CoopPuppet::Planner(s).ActorFor(true) == "CoopNative_Adult");
    s.actor = "CoopPuppet_Adult";  // LICHII_COOP_PUPPET_ACTOR still wins
    CHECK(CoopPuppet::Planner(s).ActorFor(false) == "CoopPuppet_Adult");
    CHECK(CoopNativePlayer::IsPlayerActor("Player_Adult"));
    CHECK(CoopNativePlayer::IsPlayerActor("CoopNative_Child"));
    CHECK(CoopNativePlayer::IsPlayerActor("CoopNative_Adult"));
    CHECK_FALSE(CoopNativePlayer::IsPlayerActor("CoopPuppet_Child"));
    CHECK_FALSE(CoopNativePlayer::IsPlayerActor("Player_Child_Red"));
    CHECK_FALSE(CoopNativePlayer::IsPlayerActor("CoopNative_Child_Red"));
    CHECK(CoopNativePlayer::ActorFor(false) == "Player_Child");  // a local co-op player stays the game's own
    CHECK(CoopNativePlayer::RemoteActorFor(true) == "CoopNative_Adult");
    // rc17 (native-pvp-0130): the native copy's PvP twin is a real Player too; the game's own Player is never copied.
    CHECK(CoopPvpNative::PvpActor("CoopNative_Adult") == "CoopNative_Adult_Pvp");
    CHECK(CoopPvpNative::PvpActor("Player_Adult") == "Player_Adult");
    CHECK(CoopNativePlayer::IsPlayerActor("CoopNative_Child_Pvp"));
    CHECK(CoopNativePlayer::IsPlayerActor("CoopNative_Adult_Pvp"));
    CHECK_FALSE(CoopNativePlayer::IsPlayerActor("Player_Child_Pvp"));
    CHECK_FALSE(CoopNativePlayer::IsPlayerActor("CoopPuppet_Child_Pvp"));
}

TEST_CASE("native player G2: the pack's native_copies list, both ages or none") {
    using CoopNativePlayer::PackNativeCopies;
    CHECK(PackNativeCopies(R"({"actors": [], "native_copies": ["CoopNative_Adult", "CoopNative_Child"], "x": 1})"));
    CHECK_FALSE(PackNativeCopies(R"({"actors": [], "native_copies": ["CoopNative_Adult"]})"));  // one age left out
    CHECK_FALSE(PackNativeCopies(R"({"actors": [], "native_copies": []})"));
    CHECK_FALSE(PackNativeCopies(R"({"actors": ["CoopNative_Adult", "CoopNative_Child"]})"));  // a pack before G2
    CHECK_FALSE(PackNativeCopies(R"({"native_copies": ["CoopNative_Adult", ], "a": ["CoopNative_Child"]})"));
    // rc17 (native-pvp-0130): the PvP twins, both ages, beside the plain copies.
    using CoopNativePlayer::PackNativeOwnSteps;  // row 707 phase 2 (build.py json.dumps)
    CHECK(PackNativeOwnSteps(R"({"footsteps": "puppet", "native_footsteps": "puppet", "perception": true})"));
    CHECK_FALSE(PackNativeOwnSteps(R"({"footsteps": "player", "native_footsteps": "player"})"));
    CHECK_FALSE(PackNativeOwnSteps(R"({"footsteps": "puppet"})"));  // a pack made before phase 2
    using CoopNativePlayer::PackNativePvpCopies;
    CHECK(PackNativePvpCopies(R"({"native_copies": ["CoopNative_Adult", "CoopNative_Adult_Pvp", "CoopNative_Child",
                                  "CoopNative_Child_Pvp"], "pvp": true})"));
    CHECK(PackNativeCopies(R"({"native_copies": ["CoopNative_Adult", "CoopNative_Adult_Pvp", "CoopNative_Child",
                               "CoopNative_Child_Pvp"]})"));
    CHECK_FALSE(PackNativePvpCopies(R"({"native_copies": ["CoopNative_Adult", "CoopNative_Child"]})"));  // before rc17
    CHECK_FALSE(PackNativePvpCopies(R"({"native_copies": ["CoopNative_Adult", "CoopNative_Adult_Pvp",
                                        "CoopNative_Child"]})"));  // one age's twin left out
    CHECK_FALSE(PackNativePvpCopies(R"({"native_copies": ["CoopNative_Adult_Pvp", "CoopNative_Child_Pvp"]})"));
}

TEST_CASE("native player: the probe says when the second one moves, with the local Link or alone") {
    FakeGuest guest;
    const std::uint64_t second = 0x500000000, local = 0x500010000, parts = 0x500020000;
    guest.Map(second, 0x400);
    guest.Map(local, 0x400);
    guest.Map(parts, 0x400);
    guest.Set(second + 0x2c, std::uint32_t{4});
    guest.Set(second + 0x270, parts);
    guest.Set(parts + 0x358, std::uint64_t{0x77000});
    const CoopNativePlayer::ReadFn read = [&](std::uint64_t a, void* out, std::size_t n) {
        return guest.Read(a, out, n);
    };
    const auto put = [&](std::uint64_t actor, float x) {
        guest.Set(actor + 0x31c, std::array<float, 3>{x, 0, 0});
    };
    CoopNativePlayer::Probe probe;
    auto line = probe.Step(read, kBase, second, local, 0);
    REQUIRE(line);
    CHECK(line->find("player 0x77000") != std::string::npos);
    CHECK(line->find("preload lists -1/-1") != std::string::npos);  // not readable here
    CHECK_FALSE(probe.Step(read, kBase, second, local, 2000));      // nothing changed, not due
    line = probe.Step(read, kBase, second, local, 5000);
    REQUIRE(line);
    CHECK(line->find("no change") != std::string::npos);
    put(second, 1.0f);  // alone
    line = probe.Step(read, kBase, second, local, 6500);
    REQUIRE(line);
    CHECK(line->find("the second one moved") != std::string::npos);
    CHECK(line->find("WITH") == std::string::npos);
    put(second, 2.0f);  // both, the same way: it reads the local pad
    put(local, 1.0f);
    line = probe.Step(read, kBase, second, local, 8000);
    REQUIRE(line);
    CHECK(line->find("moved WITH the local Link") != std::string::npos);
    CHECK(line->find("2.00 m from where it was made") != std::string::npos);
    // The game's own lookup now gives the second one: the worst case, said loudly.
    line = probe.Step(read, kBase, second, second, 9500);
    REQUIRE(line);
    CHECK(line->find("THE GAME'S PLAYER IS NOW THE SECOND ONE") != std::string::npos);
    // sweep-fix-a B5: parked by us (500 m up, put back, following their place): our moves are not reported; only the
    // 5 s line.
    CoopNativePlayer::Probe parked;
    put(second, 0.0f);
    put(local, 0.0f);
    REQUIRE(parked.Step(read, kBase, second, local, 0, true));
    put(second, 500.0f);
    CHECK_FALSE(parked.Step(read, kBase, second, local, 1500, true));
    put(second, 501.5f);
    CHECK_FALSE(parked.Step(read, kBase, second, local, 3000, true));
    line = parked.Step(read, kBase, second, local, 5000, true);
    REQUIRE(line);
    CHECK(line->find("no change") != std::string::npos);
    put(second, 3.0f);  // shown again: the game's own moves are reported as before
    line = parked.Step(read, kBase, second, local, 6500, false);
    REQUIRE(line);
    CHECK(line->find("the second one moved") != std::string::npos);
}

// Row 11 (3/n): when a copy may be the real Player, and what ends the session's real Players.
namespace {
struct NativeReset {
    NativeReset() { Clear(); }
    ~NativeReset() { Clear(); }
    static void Clear() {
        CoopPose::ResetForTests();  // row 431: the planner asks whether a player's poses come (CoopPose::Comes)
        CoopPuppet::SetNativeAllowed(0);
        CoopPuppet::SetNativeFail(nullptr);
        CoopPuppet::SetPvpCopies(0);
        CoopPuppet::SetNativePvpCopies(false);
        CoopPuppet::SetGameHolds(0);
        CoopPuppet::WatchGamePlaces(false);
        for (std::uint8_t n = 1; n < 32; ++n) CoopPuppet::ForgetNative(n);
    }
};
std::vector<std::pair<int, std::string>> g_native_fails;
void RecordNativeFail(std::uint8_t number, const std::string& why) { g_native_fails.emplace_back(number, why); }

// A spawned real Player's three components (Player, Life, Physics).
void GiveComponents(Game& g) {
    constexpr std::uint64_t kParts = 0x500000000;
    g.guest.Map(kParts, 0x400);
    g.guest.Set(kActor + CoopNativePlayer::addr::kActorParts, kParts);
    g.guest.Set(kParts + CoopNativePlayer::addr::kPartPlayer, std::uint64_t{0x77000});
    g.guest.Set(kParts + CoopNativePlayer::addr::kPartLife, std::uint64_t{0x78000});
    g.guest.Set(kParts + CoopNativePlayer::addr::kPartPhysics, std::uint64_t{0x79000});
}

// Created and taken; `vtable` as the game would leave it.
void MakeNativeLive(Director& d, Game& g, const Target& t, std::uint64_t vtable, bool components) {
    d.SetInput(Wants({t}));
    auto calls = Frame(d, g, 100);
    REQUIRE(calls.size() == 2);
    REQUIRE(calls[1].function == kBase + addr::kCreate);
    g.Spawn(calls[1].x[3]);
    g.guest.Set(kActor, vtable);
    if (components) GiveComponents(g);
    Frame(d, g, 200);  // the take
    Frame(d, g, 205);
    REQUIRE(d.Slots()[0].phase == Phase::live);
}
}  // namespace

TEST_CASE("native player: a copy is the real Player only for Link (any colour or tunic) standing in the world") {
    NativeReset reset;
    using CoopPuppet::Planner;
    using CoopPuppet::Show;
    CoopPuppet::Remote r;
    r.number = 3;
    CHECK_FALSE(Planner::NativeShows(r, Show::show, nullptr));  // not allowed (no wraps, the emulator)
    CoopPuppet::SetNativeAllowed(1u << 2);
    CHECK_FALSE(Planner::NativeShows(r, Show::show, nullptr));  // allowed, but for another number
    CoopPuppet::SetNativeAllowed(1u << 3);
    CHECK(Planner::NativeShows(r, Show::show, nullptr));
    SUBCASE("row 11 looks: colours, tunic and look copies are worn by the real Player, a character's is its own") {
        CoopPuppet::Remote c = r;
        c.color = 0xff0000u;
        CHECK(Planner::NativeShows(c, Show::show, nullptr));
        c.tunic_copy = "CoopPuppet_Child_Red";
        CHECK(Planner::NativeShows(c, Show::show, nullptr));
        c.look_copy = std::size_t{1};
        CHECK(Planner::NativeShows(c, Show::show, nullptr));
        c = r;
        c.character = 2;  // another mesh: kept (G4), Planner::ActorFor gives its own real Player or its puppet
        CHECK(Planner::NativeShows(c, Show::show, nullptr));
    }
    SUBCASE("row 11 looks: a refused look is the plain copy for that player only, until the look changes") {
        CoopPuppet::Remote c = r;
        c.color = 0xff0000u;
        CoopPuppet::Remote other = r;
        other.number = 4;
        CoopPuppet::SetNativeAllowed((1u << 3) | (1u << 4));
        CoopPuppet::NativeLookFailed(3, Planner::LookKey(c));
        CHECK_FALSE(Planner::NativeShows(c, Show::show, nullptr));
        CHECK_FALSE(Planner::NativeShows(c, Show::show, nullptr));  // still the same look
        CHECK(Planner::NativeShows(other, Show::show, nullptr));     // another player: still the real Player
        CHECK(CoopPuppet::NativeAllowed() == ((1u << 3) | (1u << 4)));  // the session's real Players go on
        c.gear[0] = "Sword_Master";  // another sword: tried again
        CHECK(Planner::NativeShows(c, Show::show, nullptr));
        CHECK(Planner::NativeShows(c, Show::show, nullptr));
    }
    SUBCASE("row 11 looks: the look key follows each part of the look") {
        CoopPuppet::Remote c = r;
        const auto k = Planner::LookKey(c);
        CHECK(Planner::LookKey(c) == k);
        c.adult = true;
        CHECK(Planner::LookKey(c) != k);
        c = r;
        c.color = 0x00ff00u;
        CHECK(Planner::LookKey(c) != k);
        c = r;
        c.tunic_copy = "CoopPuppet_Child_C001";
        CHECK(Planner::LookKey(c) != k);
        c = r;
        c.look_copy = std::size_t{0};
        CHECK(Planner::LookKey(c) != k);
        c = r;
        c.gear[3] = "";
        CHECK(Planner::LookKey(c) != k);
    }
    SUBCASE("hidden, held or riding") {
        CHECK_FALSE(Planner::NativeShows(r, Show::hide, nullptr));
        CHECK_FALSE(Planner::NativeShows(r, Show::hold, nullptr));
        CHECK_FALSE(Planner::NativeShows(r, Show::show, "riding"));
        CHECK(Planner::NativeShows(r, Show::show, "near"));  // another reason: still shown
    }
    SUBCASE("PvP on real bodies") {
        // A pack without CoopNative_<Age>_Pvp: a PvP copy is the puppet's _Pvp one.
        CoopPuppet::SetPvpCopies(1u << 3);
        CHECK_FALSE(Planner::NativeShows(r, Show::show, nullptr));
        CHECK_FALSE(Planner::NativeKept(r));
        CoopPuppet::SetPvpCopies(1u << 4);
        CHECK(Planner::NativeShows(r, Show::show, nullptr));
        // rc17 (native-pvp-0130, PvP on by default): with the native PvP twins the real Player stays.
        CoopPuppet::SetNativePvpCopies(true);
        CoopPuppet::SetPvpCopies(1u << 3);
        CHECK(Planner::NativeShows(r, Show::show, nullptr));
        CHECK(Planner::NativeKept(r));
        CHECK_FALSE(Planner::NativeShows(r, Show::show, "riding"));  // Epona: still the stand-in while riding
        CoopPuppet::WatchGamePlaces(true);
        CoopPuppet::SetGameHolds(3);  // carried by our Link: parked (its donor, the _Pvp / Carry puppet, shows) ...
        CHECK_FALSE(Planner::NativeShows(r, Show::show, nullptr));
        CHECK(Planner::NativeKept(r));  // ... and kept (row 312: no delete of the donor being carried)
        CoopPuppet::Remote c = r;
        // A Character Select character: kept (G4); Planner::ActorFor gives its real Player's _Pvp twin when the pack
        // has it, else the character puppet's _Pvp copy ("native player G4 + PvP" below).
        c.character = 2;
        CoopPuppet::SetGameHolds(0);
        CHECK(Planner::NativeKept(c));
    }
    SUBCASE("our Link holds that copy") {
        CoopPuppet::WatchGamePlaces(true);
        CoopPuppet::SetGameHolds(3);
        CHECK_FALSE(Planner::NativeShows(r, Show::show, nullptr));
        CoopPuppet::SetGameHolds(4);
        CHECK(Planner::NativeShows(r, Show::show, nullptr));
    }
    SUBCASE("numbers outside the mask") {
        CoopPuppet::SetNativeAllowed(0xffffffffu);
        CoopPuppet::Remote z = r;
        z.number = 0;
        CHECK_FALSE(Planner::NativeShows(z, Show::show, nullptr));
        z.number = 32;
        CHECK_FALSE(Planner::NativeShows(z, Show::show, nullptr));
    }
    SUBCASE("the actor: Player_<Age> only when it shows, with the switch on") {
        CoopPuppet::PlannerSettings s;
        s.native_player = true;
        CHECK(Planner(s).ActorFor(false, std::nullopt, 0, std::nullopt, true) == "CoopNative_Child");
        CHECK(Planner(s).ActorFor(false, std::nullopt, 0, std::nullopt, false) != "CoopNative_Child");
        s.quiet_everywhere = true;  // guards: always the quiet copy, never the real Player
        CHECK(Planner(s).ActorFor(false, std::nullopt, 0, std::nullopt, true) != "Player_Child");
        s.quiet_everywhere = false;
        s.native_player = false;
        CHECK(Planner(s).ActorFor(true, std::nullopt, 0, std::nullopt, true) != "Player_Adult");
    }
}

// G4 (g4-charsel-step2): a Character Select pick is shown as that character's real Player, CoopNative_<Age>_C<nnn>
// (tools/puppet_pack/native_copy.py), when the pack made it; else the character's puppet as before.
TEST_CASE("native player G4: the characters' real Players by name, and the pack's list of them") {
    namespace N = CoopNativePlayer;
    CHECK(N::IsNativeCharacter("CoopNative_Adult_C005"));
    CHECK(N::IsNativeCharacter("CoopNative_Child_C120"));
    CHECK(N::IsPlayerActor("CoopNative_Adult_C005"));
    CHECK_FALSE(N::IsNativeCharacter("CoopNative_Adult"));
    CHECK_FALSE(N::IsNativeCharacter("CoopNative_Adult_C05"));
    CHECK_FALSE(N::IsNativeCharacter("CoopNative_Adult_C0050"));
    CHECK_FALSE(N::IsNativeCharacter("CoopNative_Adult_Red"));
    CHECK_FALSE(N::IsNativeCharacter("CoopNative_Adult_X005"));
    CHECK_FALSE(N::IsNativeCharacter("CoopPuppet_Adult_C005"));   // the character's puppet is no real Player
    CHECK_FALSE(N::IsPlayerActor("CoopPuppet_Adult_C005"));
    CHECK(N::IsPlayerActor("CoopNative_Adult_C005_Pvp"));   // its PvP twin (g4-charsel-step2-r)
    CHECK(N::NativeCharacterFor(true, 5) == "CoopNative_Adult_C005");
    CHECK(N::NativeCharacterFor(false, 120) == "CoopNative_Child_C120");
    CHECK(N::NativeCharacterFor(false, 1000).empty());
    const auto list = N::PackNativeCharacters(
        R"({"native_copies": ["CoopNative_Adult", "CoopNative_Child", "CoopNative_Child_C005", "CoopNative_Adult_C005"],)"
        R"( "actors": ["CoopNative_Adult_C009"]})");
    CHECK(list == std::vector<std::string>{"CoopNative_Adult_C005", "CoopNative_Child_C005"});
    CHECK(N::PackNativeCopies(R"({"native_copies": ["CoopNative_Adult", "CoopNative_Child", "CoopNative_Adult_C005"]})"));
    CHECK(N::PackNativeCharacters(R"({"native_copies": ["CoopNative_Adult", "CoopNative_Child"]})").empty());
    CHECK(N::PackNativeCharacters(R"({"actors": []})").empty());   // a pack before G2
}

TEST_CASE("native player G4: the planner gives a picked character its real Player when the pack has it") {
    CoopPuppet::PlannerSettings s;
    s.native_player = true;
    s.character_files = {{7, 5}};   // the mod's character number 7 is file 5
    s.character_actors = {"CoopPuppet_Adult_C005", "CoopPuppet_Child_C005"};
    s.native_characters = {"CoopNative_Adult_C005"};
    using CoopPuppet::Planner;
    CHECK(Planner(s).ActorFor(true, std::nullopt, 7, std::nullopt, true) == "CoopNative_Adult_C005");
    CHECK(Planner(s).ActorFor(true, std::nullopt, 7, std::nullopt, false) == "CoopPuppet_Adult_C005");  // the donor
    CHECK(Planner(s).ActorFor(true, std::nullopt, 0, std::nullopt, true) == "CoopNative_Adult");       // Link
    // No real Player of that character in this pack: its puppet, as before G4 (never Link's real Player).
    CHECK(Planner(s).ActorFor(false, std::nullopt, 7, std::nullopt, true) == "CoopPuppet_Child_C005");
    // A pick this pack has no file for: not a real Player (the colour/plain puppet, as before G4).
    CHECK_FALSE(CoopNativePlayer::IsPlayerActor(Planner(s).ActorFor(true, std::nullopt, 8, std::nullopt, true)));
    SUBCASE("it failed here (Director::NativeFails): the character's puppet") {
        Planner p(s);
        p.SetFailedTunics({"CoopNative_Adult_C005"});
        CHECK(p.ActorFor(true, std::nullopt, 7, std::nullopt, true) == "CoopPuppet_Adult_C005");
        CHECK(p.ActorFor(true, std::nullopt, 0, std::nullopt, true) == "CoopNative_Adult");  // Link's stays
    }
    SUBCASE("guards: the quiet copy, never a real Player") {
        s.quiet_everywhere = true;
        CHECK_FALSE(CoopNativePlayer::IsPlayerActor(Planner(s).ActorFor(true, std::nullopt, 7, std::nullopt, true)));
    }
    SUBCASE("the real Player off: the character's puppet") {
        s.native_player = false;
        CHECK(Planner(s).ActorFor(true, std::nullopt, 7, std::nullopt, true) == "CoopPuppet_Adult_C005");
    }
}

TEST_CASE("native player G4: a planned character is its real Player, its puppet the donor, its colours sent") {
    NativeReset reset;
    CoopPuppet::PlannerSettings s;
    s.native_player = true;
    s.character_files = {{7, 5}};
    s.character_actors = {"CoopPuppet_Adult_C005"};
    s.native_characters = {"CoopNative_Adult_C005"};
    CoopPuppet::Planner p(s);
    std::vector<CoopPuppet::Remote> remotes(1);
    remotes[0].number = 2;
    remotes[0].scene = "Kokiri";
    remotes[0].adult = true;
    remotes[0].character = 7;
    remotes[0].custom = 0x123456u;
    CoopPuppet::SetNativeAllowed(1u << 2);
    auto in = p.Plan(kBase, std::string("Kokiri"), CoopPuppet::Vec3{10, 0, 10}, false, remotes, 1000);
    REQUIRE(in.targets.size() == 1);
    CHECK(in.targets[0].actor == "CoopNative_Adult_C005");
    CHECK(in.targets[0].donor == "CoopPuppet_Adult_C005");
    CHECK(in.targets[0].custom == ((std::uint64_t{7} << 32) | 0x123456u));
    CHECK(in.targets[0].look_key == CoopPuppet::Planner::LookKey(remotes[0]));
    CoopPuppet::Remote link = remotes[0];
    link.character = 0;
    CHECK(CoopPuppet::Planner::LookKey(link) != CoopPuppet::Planner::LookKey(remotes[0]));  // its own look
    SUBCASE("its look refused: the character's puppet") {
        CoopPuppet::NativeLookFailed(2, CoopPuppet::Planner::LookKey(remotes[0]));
        in = p.Plan(kBase, std::string("Kokiri"), CoopPuppet::Vec3{10, 0, 10}, false, remotes, 1100);
        REQUIRE(in.targets.size() == 1);
        CHECK(in.targets[0].actor == "CoopPuppet_Adult_C005");
    }
}

// g4-charsel-step2-r (G4 + rc17 native-pvp-0130): PvP is on by default, so a character pick under PvP is shown as its
// real Player's PvP twin CoopNative_<Age>_C<nnn>_Pvp when the pack lists that twin; else the character's puppet's
// _Pvp copy (never Link's real Player, never a twin the pack does not have).
TEST_CASE("native player G4 + PvP: a character's real Player under PvP is its _Pvp twin when the pack has it") {
    NativeReset reset;
    CoopPuppet::PlannerSettings s;
    s.native_player = true;
    s.character_files = {{7, 5}};
    s.character_actors = {"CoopPuppet_Adult_C005", "CoopPuppet_Adult_C005_Pvp"};
    s.native_characters = {"CoopNative_Adult_C005", "CoopNative_Adult_C005_Pvp"};
    std::vector<CoopPuppet::Remote> remotes(1);
    remotes[0].number = 2;
    remotes[0].scene = "Kokiri";
    remotes[0].adult = true;
    remotes[0].character = 7;
    remotes[0].custom = 0x123456u;
    CoopPuppet::SetNativeAllowed(1u << 2);
    CoopPuppet::SetNativePvpCopies(true);
    CoopPuppet::SetPvpCopies(1u << 2);
    const auto plan = [&](const CoopPuppet::PlannerSettings& with, std::uint64_t now) {
        CoopPuppet::Planner p(with);
        return p.Plan(kBase, std::string("Kokiri"), CoopPuppet::Vec3{10, 0, 10}, false, remotes, now);
    };
    auto in = plan(s, 1000);
    REQUIRE(in.targets.size() == 1);
    CHECK(in.targets[0].actor == "CoopNative_Adult_C005_Pvp");
    CHECK(in.targets[0].donor == "CoopPuppet_Adult_C005_Pvp");
    CHECK(in.targets[0].custom == ((std::uint64_t{7} << 32) | 0x123456u));  // the character's parts and colours
    CHECK(CoopPuppet::Planner(s).ActorFor(true, std::nullopt, 7, std::nullopt, true, true) == "CoopNative_Adult_C005");
    SUBCASE("a pack without the character's twin: its puppet's _Pvp copy") {
        CoopPuppet::PlannerSettings old = s;
        old.native_characters = {"CoopNative_Adult_C005"};
        in = plan(old, 1000);
        REQUIRE(in.targets.size() == 1);
        CHECK(in.targets[0].actor == "CoopPuppet_Adult_C005_Pvp");
        // (PvP off for them: the plain character copy is still theirs)
        CHECK(CoopPuppet::Planner(old).ActorFor(true, std::nullopt, 7, std::nullopt, true, false) ==
              "CoopNative_Adult_C005");
    }
    SUBCASE("the twin failed here (Director::NativeFails): its puppet's _Pvp copy") {
        CoopPuppet::Planner p(s);
        p.SetFailedTunics({"CoopNative_Adult_C005_Pvp"});
        CHECK(p.ActorFor(true, std::nullopt, 7, std::nullopt, true, true) == "CoopPuppet_Adult_C005");
        CHECK(p.ActorFor(true, std::nullopt, 7, std::nullopt, true, false) == "CoopNative_Adult_C005");
    }
    SUBCASE("names: the twin is a character's real Player, listed by the pack") {
        namespace N = CoopNativePlayer;
        CHECK(N::IsNativeCharacter("CoopNative_Adult_C005_Pvp"));
        CHECK(N::IsPlayerActor("CoopNative_Child_C120_Pvp"));
        CHECK_FALSE(N::IsNativeCharacter("CoopNative_Adult_Pvp"));     // Link's twin: a real Player, no character
        CHECK(N::IsPlayerActor("CoopNative_Adult_Pvp"));
        CHECK_FALSE(N::IsNativeCharacter("CoopNative_Adult_C005_Red"));
        CHECK_FALSE(N::IsNativeCharacter("CoopPuppet_Adult_C005_Pvp"));
        CHECK(CoopPvpNative::PvpActor("CoopNative_Adult_C005") == "CoopNative_Adult_C005_Pvp");
        CHECK(N::PackNativeCharacters(R"({"native_copies": ["CoopNative_Adult", "CoopNative_Adult_Pvp", )"
                                      R"("CoopNative_Adult_C005", "CoopNative_Adult_C005_Pvp"]})") ==
              std::vector<std::string>{"CoopNative_Adult_C005", "CoopNative_Adult_C005_Pvp"});
        CHECK(N::PackNativePvpCopies(R"({"native_copies": ["CoopNative_Adult", "CoopNative_Adult_Pvp", )"
                                     R"("CoopNative_Child", "CoopNative_Child_Pvp", "CoopNative_Adult_C005"]})"));
        CHECK_FALSE(N::PackNativePvpCopies(R"({"native_copies": ["CoopNative_Adult", "CoopNative_Child", )"
                                           R"("CoopNative_Adult_C005_Pvp"]})"));
    }
}

TEST_CASE("native player G4: a character's real Player not made twice drops only that copy") {
    NativeReset reset;
    g_native_fails.clear();
    CoopPuppet::SetNativeAllowed(0xffffu);
    CoopPuppet::SetNativeFail(&RecordNativeFail);
    Game g;
    Director d;
    d.SetInput(Wants({At(1, 0, 0, 0, "CoopNative_Child_C005")}));
    Frame(d, g, 0);
    Frame(d, g, Director::kCreateTimeoutMs + 1);          // timeout 1
    const auto again = Frame(d, g, Director::kCreateTimeoutMs + 6000);
    REQUIRE(again.size() == 1);
    CHECK(again[0].function == kBase + addr::kCreate);
    Frame(d, g, 2 * Director::kCreateTimeoutMs + 6001);   // timeout 2
    CHECK(CoopPuppet::NativeAllowed() == 0xffffu);        // the session's real Players go on
    CHECK(g_native_fails.empty());
    const auto failed = d.FailedTunics();
    CHECK(std::find(failed.begin(), failed.end(), "CoopNative_Child_C005") != failed.end());
    CHECK(d.NativeTimeouts(1) == 0);   // (Link's real Player of that player counts its own timeouts from 0)
}

TEST_CASE("native player: a real Player without its components ends the session's real Players") {
    NativeReset reset;
    g_native_fails.clear();
    CoopPuppet::SetNativeAllowed(0xffffu);
    CoopPuppet::SetNativeFail(&RecordNativeFail);
    Game g;
    Director d;
    MakeNativeLive(d, g, At(1, 0, 0, 0, "Player_Child"), kBase + addr::kActorVtable, false);
    for (std::uint64_t t = 240; t < 600; t += 33) Frame(d, g, t);
    CHECK(CoopPuppet::NativeAllowed() == 0u);  // every copy plain at the next plan
    REQUIRE_FALSE(g_native_fails.empty());
    CHECK(g_native_fails[0].first == 1);
    CHECK(g_native_fails[0].second.find("component") != std::string::npos);
}

// rc6 smoke (f3e9d638b, A): the main thread held its core 10.5 s at the warp, so every create timed out (the plain
// puppet's too). One slow create is a slow load, not a real Player the game cannot make: only the kNativeTimeouts-th
// timeout before any real Player spawned ends the session's real Players.
TEST_CASE("native player: one create timeout (a slow load) keeps the real Players, the second ends them") {
    NativeReset reset;
    g_native_fails.clear();
    CoopPuppet::SetNativeAllowed(0xffffu);
    CoopPuppet::SetNativeFail(&RecordNativeFail);
    Game g;
    Director d;
    d.SetInput(Wants({At(1, 0, 0, 0, CoopNativePlayer::RemoteActorFor(false))}));
    Frame(d, g, 0);
    Frame(d, g, Director::kCreateTimeoutMs + 1);          // timeout 1: retried in 5 s
    CHECK(d.Slots()[0].phase == Phase::idle);
    CHECK(CoopPuppet::NativeAllowed() == 0xffffu);
    CHECK(g_native_fails.empty());
    const auto again = Frame(d, g, Director::kCreateTimeoutMs + 6000);
    REQUIRE(again.size() == 1);
    CHECK(again[0].function == kBase + addr::kCreate);    // the real Player asked again
    Frame(d, g, 2 * Director::kCreateTimeoutMs + 6001);   // timeout 2: the fallback
    CHECK(CoopPuppet::NativeAllowed() == 0u);
    REQUIRE(g_native_fails.size() == 1);
    CHECK(g_native_fails[0].first == 1);
    CHECK(g_native_fails[0].second.find("2x") != std::string::npos);
}

// review-c123-29: in a row per player: a timeout, a spawn, then one more timeout keeps the real Players (a spawn resets
// the count). Row 724 (auto-dc59fa3e): a real Player made for this player this session proves the pack, so later
// timeouts in a row (slow phases of the game) never end it for the session; the retry goes on.
TEST_CASE("native player: create timeouts count in a row per player, reset by a spawn") {
    NativeReset reset;
    g_native_fails.clear();
    CoopPuppet::SetNativeAllowed(0xffffu);
    CoopPuppet::SetNativeFail(&RecordNativeFail);
    Game g;
    Director d;
    d.SetInput(Wants({At(1, 0, 0, 0, CoopNativePlayer::RemoteActorFor(false))}));
    std::uint64_t t = 0;
    Frame(d, g, t);
    Frame(d, g, t += Director::kCreateTimeoutMs + 1);                // timeout 1
    const auto again = Frame(d, g, t += 6000);                       // asked again
    REQUIRE(again.size() == 1);
    REQUIRE(again[0].function == kBase + addr::kCreate);
    g.Spawn(again[0].x[3]);                                          // ... and made (a real Player)
    g.guest.Set(kActor, kBase + addr::kActorVtable);
    GiveComponents(g);
    for (int i = 0; i < 30 && d.Slots()[0].phase != Phase::live; ++i) Frame(d, g, t += 33);
    REQUIRE(d.Slots()[0].phase == Phase::live);
    CHECK(g_native_fails.empty());
    g.guest.Set(kActor + addr::kActorState, std::uint32_t{7});      // gone (a load)
    const auto made = [&] {
        for (int i = 0; i < 400; ++i) {
            for (const auto& c : Frame(d, g, t += 33)) {
                if (c.function == kBase + addr::kCreate) return true;
            }
        }
        return false;
    };
    REQUIRE(made());                                                  // asked again after the load
    Frame(d, g, t += Director::kCreateTimeoutMs + 1);                // timeout 1 again (the spawn reset the count)
    CHECK(CoopPuppet::NativeAllowed() == 0xffffu);
    CHECK(g_native_fails.empty());
    REQUIRE(made());
    Frame(d, g, t += Director::kCreateTimeoutMs + 1);                // timeout 2 in a row: made once, kept (row 724)
    CHECK(CoopPuppet::NativeAllowed() == 0xffffu);
    CHECK(g_native_fails.empty());
    REQUIRE(made());                                                  // still asked again every 5 s
    d.ResetNativeTimeouts(1u << 1);                                   // a new session: not proven any more
    Frame(d, g, t += 1);
    Frame(d, g, t += Director::kCreateTimeoutMs + 1);                // timeout 1 of the new session
    REQUIRE(made());
    Frame(d, g, t += Director::kCreateTimeoutMs + 1);                // timeout 2 in a row: the plain puppet
    CHECK(CoopPuppet::NativeAllowed() == 0u);
    CHECK(g_native_fails.size() == 1);
}


// Row 724 round 2: Link's real Player for player 1 made and live at t (then gone again by a load).
static void LinkSpawnedThenGone(Director& d, Game& g, std::uint64_t& t) {
    d.SetInput(Wants({At(1, 0, 0, 0, CoopNativePlayer::RemoteActorFor(false))}));
    const auto asked = Frame(d, g, t);
    REQUIRE_FALSE(asked.empty());
    REQUIRE(asked.back().function == kBase + addr::kCreate);
    g.Spawn(asked.back().x[3]);
    g.guest.Set(kActor, kBase + addr::kActorVtable);
    GiveComponents(g);
    for (int i = 0; i < 30 && d.Slots()[0].phase != Phase::live; ++i) Frame(d, g, t += 33);
    REQUIRE(d.Slots()[0].phase == Phase::live);
    g.guest.Set(kActor + addr::kActorState, std::uint32_t{7});      // gone (a load)
}

// The next create asked within 400 frames (its Call), or none.
static std::optional<Call> NextCreate(Director& d, Game& g, std::uint64_t& t) {
    for (int i = 0; i < 400; ++i) {
        for (const auto& c : Frame(d, g, t += 33)) {
            if (c.function == kBase + addr::kCreate) return c;
        }
    }
    return std::nullopt;
}

// Row 724 round 2 (review must-fix): the proof is per actor. Link's real Player spawning for player 1 proves nothing
// for a Character Select character's real Player (its own model project the pack may not make): two timeouts in a row
// of that character still show it as its puppet (the other real Players stay); before, the player stayed unseen.
TEST_CASE("native player: a spawned Link does not prove a character's real Player: it still falls back to its puppet") {
    NativeReset reset;
    g_native_fails.clear();
    CoopPuppet::SetNativeAllowed(0xffffu);
    CoopPuppet::SetNativeFail(&RecordNativeFail);
    Game g;
    Director d;
    std::uint64_t t = 0;
    LinkSpawnedThenGone(d, g, t);
    const std::string character = CoopNativePlayer::NativeCharacterFor(false, 5);
    d.SetInput(Wants({At(1, 0, 0, 0, character)}));                  // they pick a Character Select character
    const auto first = NextCreate(d, g, t);
    REQUIRE(first);
    Frame(d, g, t += Director::kCreateTimeoutMs + 1);                 // no actor: timeout 1
    CHECK(d.FailedTunics().empty());
    REQUIRE(NextCreate(d, g, t));
    Frame(d, g, t += Director::kCreateTimeoutMs + 1);                 // timeout 2 in a row: that character's puppet
    CHECK(d.FailedTunics() == std::vector<std::string>{character});
    CHECK(CoopPuppet::NativeAllowed() == 0xffffu);                    // Link's real Players stay
    CHECK(g_native_fails.empty());
}

// The reverse: a character's real Player spawning proves only that character, never Link's real Player.
TEST_CASE("native player: a spawned character does not prove Link's real Player: two timeouts still fall back") {
    NativeReset reset;
    g_native_fails.clear();
    CoopPuppet::SetNativeAllowed(0xffffu);
    CoopPuppet::SetNativeFail(&RecordNativeFail);
    Game g;
    Director d;
    std::uint64_t t = 0;
    d.SetInput(Wants({At(1, 0, 0, 0, CoopNativePlayer::NativeCharacterFor(false, 5))}));
    const auto asked = Frame(d, g, t);
    REQUIRE_FALSE(asked.empty());
    REQUIRE(asked.back().function == kBase + addr::kCreate);
    g.Spawn(asked.back().x[3]);
    g.guest.Set(kActor, kBase + addr::kActorVtable);
    GiveComponents(g);
    for (int i = 0; i < 30 && d.Slots()[0].phase != Phase::live; ++i) Frame(d, g, t += 33);
    REQUIRE(d.Slots()[0].phase == Phase::live);
    g.guest.Set(kActor + addr::kActorState, std::uint32_t{7});      // gone (a load)
    d.SetInput(Wants({At(1, 0, 0, 0, CoopNativePlayer::RemoteActorFor(false))}));  // back to Link
    REQUIRE(NextCreate(d, g, t));
    Frame(d, g, t += Director::kCreateTimeoutMs + 1);                 // timeout 1
    CHECK(CoopPuppet::NativeAllowed() == 0xffffu);
    REQUIRE(NextCreate(d, g, t));
    Frame(d, g, t += Director::kCreateTimeoutMs + 1);                 // timeout 2: the plain puppet
    CHECK(CoopPuppet::NativeAllowed() == 0u);
    CHECK(g_native_fails.size() == 1);
}

// Row 724 (auto-dc59fa3e): a phase of the game that holds new actors (made, taken, not run: state below 4) is not a
// failed create: the actor is kept and waited for, and becomes the copy when the game runs it; held past kMadeWaitMs it
// is made again. Round 2 (review should-fix): a hold of the whole kMadeWaitMs counts as one timeout while that real
// Player is not proven, so a pack actor the game makes but never runs falls back after kNativeTimeouts holds (never an
// unseen player for the session); once proven (it spawned this session), holds never count.
TEST_CASE("native player: a made actor the game has not run yet is kept, held out it counts only while unproven") {
    NativeReset reset;
    g_native_fails.clear();
    CoopPuppet::SetNativeAllowed(0xffffu);
    CoopPuppet::SetNativeFail(&RecordNativeFail);
    Game g;
    Director d;
    d.SetInput(Wants({At(1, 0, 0, 0, CoopNativePlayer::RemoteActorFor(false))}));
    std::uint64_t t = 0;
    const auto made_held = [&](const std::vector<Call>& asked) {
        REQUIRE_FALSE(asked.empty());
        REQUIRE(asked.back().function == kBase + addr::kCreate);
        g.Spawn(asked.back().x[3], 2);                                    // made, not run yet (state 2)
        g.guest.Set(kActor, kBase + addr::kActorVtable);
        for (int i = 0; i < 10 && d.Slots()[0].actor == 0; ++i) Frame(d, g, t += 33);
        REQUIRE(d.Slots()[0].actor == kActor);
    };
    bool proven = false;
    SUBCASE("unproven: two whole holds are the fallback") {}
    SUBCASE("proven (spawned this session): holds never count") {
        LinkSpawnedThenGone(d, g, t);
        proven = true;
        const auto first = NextCreate(d, g, t);
        REQUIRE(first);
        made_held({*first});
    }
    if (!proven) made_held(Frame(d, g, t));
    Frame(d, g, t += Director::kCreateTimeoutMs + 1);                // past the timeout: kept, waited for
    CHECK(d.Slots()[0].phase == Phase::creating);
    CHECK(d.Slots()[0].actor == kActor);
    CHECK(d.NativeTimeouts(1) == 0);
    Frame(d, g, t += Director::kMadeWaitMs - Director::kCreateTimeoutMs);  // held past kMadeWaitMs: made again
    CHECK(d.Slots()[0].phase == Phase::idle);
    CHECK(d.Slots()[0].strays == 1);                                  // the held actor deleted (no second copy)
    CHECK(d.NativeTimeouts(1) == (proven ? 0 : 1));
    CHECK(CoopPuppet::NativeAllowed() == 0xffffu);
    g.guest.Set(kActor + addr::kActorState, std::uint32_t{7});      // (the stray deleted)
    std::vector<Call> again;
    for (int i = 0; i < 400 && again.empty(); ++i) {
        for (const auto& c : Frame(d, g, t += 33)) {
            if (c.function == kBase + addr::kCreate) again.push_back(c);
        }
    }
    made_held(again);                                                 // held again
    Frame(d, g, t += Director::kMadeWaitMs + 1);
    if (proven) {
        CHECK(d.NativeTimeouts(1) == 0);
        CHECK(CoopPuppet::NativeAllowed() == 0xffffu);                // no fallback for slow phases
        CHECK(g_native_fails.empty());
    } else {
        CHECK(CoopPuppet::NativeAllowed() == 0u);                     // never run twice: the plain puppet
        REQUIRE(g_native_fails.size() == 1);
        CHECK(g_native_fails[0].second.find("not run by the game") != std::string::npos);
    }
}

TEST_CASE("native player: a made actor run late by the game becomes the copy (not deleted and made again)") {
    NativeReset reset;
    g_native_fails.clear();
    CoopPuppet::SetNativeAllowed(0xffffu);
    CoopPuppet::SetNativeFail(&RecordNativeFail);
    Game g;
    Director d;
    d.SetInput(Wants({At(1, 0, 0, 0, CoopNativePlayer::RemoteActorFor(false))}));
    std::uint64_t t = 0;
    const auto asked = Frame(d, g, t);
    REQUIRE_FALSE(asked.empty());
    REQUIRE(asked.back().function == kBase + addr::kCreate);
    g.Spawn(asked.back().x[3], 2);
    g.guest.Set(kActor, kBase + addr::kActorVtable);
    GiveComponents(g);
    for (int i = 0; i < 10 && d.Slots()[0].actor == 0; ++i) Frame(d, g, t += 33);
    REQUIRE(d.Slots()[0].actor == kActor);
    Frame(d, g, t += 2 * Director::kCreateTimeoutMs);                 // two timeouts' worth: still waited for
    REQUIRE(d.Slots()[0].phase == Phase::creating);
    g.guest.Set(kActor + addr::kActorState, addr::kStatePresent);    // the game runs it at last
    Frame(d, g, t += 33);
    CHECK(d.Slots()[0].phase == Phase::live);
    CHECK(d.Slots()[0].actor == kActor);
    CHECK(d.Slots()[0].strays == 0);
    CHECK(d.NativeTimeouts(1) == 0);
    CHECK(g_native_fails.empty());
}

// CoopPose::FindPlayer's chain (as the own-drawn test) ending at `actor`: the game's local Link is `actor`.
static void PointFindPlayerAt(Game& g, std::uint64_t actor) {
    constexpr std::uint64_t kScene = 0x500000000;
    g.guest.Map(kBase + 0x4e97648, 8);
    g.guest.Map(kScene, 0x1000);
    g.guest.Set(kBase + 0x4e97648, kScene);
    g.guest.Set(kScene + 0x1f0, kScene + 0x100);
    g.guest.Set(kScene + 0x100 + 0x50, std::uint32_t{0x20});
    g.guest.Set(kScene + 0x100 + 0x58, kScene + 0x200);
    g.guest.Set(kScene + 0x200 + 0x78, kScene + 0x300);
    g.guest.Set(kScene + 0x300 + 0x30, std::uint64_t{1});
    g.guest.Set(kScene + 0x300 + 0x40, kScene + 0x400);
    g.guest.Set(kScene + 0x400 + 0x10, std::uint32_t{7});
    g.guest.Set(kScene + 0x400 + 0x8, kScene + 0x500);
    g.guest.Set(kScene + 0x500 + 0x48, std::uint32_t{7});
    g.guest.Set(kScene + 0x500 + 0x40, actor);
    g.guest.Set(actor + addr::kActorState, addr::kStatePresent);  // (our Link is present: FindPlayer wants state 4)
}

// Row 423: a real Player deleted while drawn (made again as something else) is drawn off on the delete's frame: its
// donor stands in from then, and the game removes the old body only frames later (no second model meanwhile).
TEST_CASE("row 423: a real Player is drawn off the frame its delete is asked") {
    NativeReset reset;
    CoopPuppet::SetNativeAllowed(0xffffu);
    Game g;
    Director d;
    MakeNativeLive(d, g, At(1, 0, 0, 0, "Player_Child"), kBase + addr::kActorVtable, true);
    const std::uint64_t flags = kActor + CoopCharColours::kActorFlags;
    g.guest.Set(flags, std::uint32_t{0x810000u});
    d.SetInput(Wants({At(1, 0, 0, 0, "CoopPuppet_Child")}));
    bool deleted = false;
    for (std::uint64_t t = 240; t < 600 && !deleted; t += 33) {
        for (const auto& c : Frame(d, g, t)) {
            if (c.function == kBase + addr::kRequestDelete && c.x[0] == kActor) deleted = true;
        }
    }
    REQUIRE(deleted);
    CHECK((g.guest.Get<std::uint32_t>(flags) & Director::kNativeHideBits) == 0u);
}

// Row 11 first run: after a load the copy's actor is freed and our own new Link may be made at its address (the
// same Player class, so Resolve's vtable check passes): the slot forgets it, never deletes or poses it.
TEST_CASE("native player: our own Link at a freed copy's address is never taken for the copy") {
    NativeReset reset;
    CoopPuppet::SetNativeAllowed(0xffffu);
    Game g;
    Director d;
    MakeNativeLive(d, g, At(1, 0, 0, 0, "Player_Child"), kBase + addr::kActorVtable, true);
    PointFindPlayerAt(g, kActor);  // our new Link is at the copy's address
    // The copy is now wanted as something else (a plain puppet): the old code would delete kActor = our Link.
    d.SetInput(Wants({At(1, 0, 0, 0, "CoopPuppet_Child")}));
    for (std::uint64_t t = 240; t < 600; t += 33) {
        for (const auto& c : Frame(d, g, t)) {
            CHECK_FALSE((c.function == kBase + addr::kRequestDelete && c.x[0] == kActor));
            for (int i = 0; i < 8; ++i) CHECK_FALSE((c.function != kBase + addr::kCreate && c.x[i] == kActor));
        }
    }
    CHECK(d.Slots()[0].actor != kActor);
}

TEST_CASE("native player: an actor class without the known setter ends the session's real Players") {
    NativeReset reset;
    g_native_fails.clear();
    CoopPuppet::SetNativeAllowed(0xffffu);
    CoopPuppet::SetNativeFail(&RecordNativeFail);
    Game g;
    Director d;
    MakeNativeLive(d, g, At(2, 0, 0, 0, "Player_Child"), kVtable, true);
    for (std::uint64_t t = 240; t < 600; t += 33) Frame(d, g, t);
    CHECK(CoopPuppet::NativeAllowed() == 0u);
    REQUIRE_FALSE(g_native_fails.empty());
    CHECK(g_native_fails[0].first == 2);
    CHECK(g_native_fails[0].second.find("setter") != std::string::npos);
}

TEST_CASE("native player: put back on its player's place with the game's setter, given up after 5 put-backs") {
    NativeReset reset;
    g_native_fails.clear();
    CoopPuppet::SetNativeAllowed(0xffffu);
    CoopPuppet::SetNativeFail(&RecordNativeFail);
    Game g;
    Director d;
    MakeNativeLive(d, g, At(1, 0, 0, 0, "Player_Child"), kBase + addr::kActorVtable, true);
    for (std::uint64_t t = 240; t < 400; t += 33) {
        CHECK(Frame(d, g, t).empty());  // on its place: the game runs it, no call of ours
    }
    CHECK(g_native_fails.empty());
    CHECK(CoopPuppet::NativeAllowed() == 0xffffu);

    // Its player 1 m away: nudged a small step toward them (row 405, coop_native_keep.h; at most kNudgeMaxMps).
    d.SetInput(Wants({At(1, 1.0f, 0, 0, "Player_Child")}));
    const auto nudge = Frame(d, g, 400);
    REQUIRE(nudge.size() == 1);
    CHECK(nudge[0].function == kBase + addr::kSetMatrix);
    CHECK(nudge[0].x[0] == kActor);
    const auto stepped = g.guest.Get<std::array<float, 3>>(kActor + addr::kActorPosition);
    CHECK(stepped[0] > 0.0f);
    CHECK(stepped[0] <= CoopNativeKeep::kNudgeMaxMps * static_cast<float>(CoopNativeKeep::kMaxStepMs) / 1000.0f);
    // design-native-keep-patience-0142: 3 m away (past kNativeFarM, under kFarNowM): no put at once, it walks
    // (a nudge on the ground plane) while the wait runs; 7 m away: put there at once with the game's setter.
    d.SetInput(Wants({At(1, 3.0f, 0, 0, "Player_Child")}));
    const auto waits = Frame(d, g, 433);
    REQUIRE(waits.size() == 1);
    const auto walked = g.guest.Get<std::array<float, 3>>(kActor + addr::kActorPosition);
    CHECK(walked[0] > stepped[0]);
    CHECK(walked[0] - stepped[0] <= CoopNativeKeep::kNudgeMaxMps * 0.033f + 1e-5f);
    d.SetInput(Wants({At(1, 7.0f, 0, 0, "Player_Child")}));
    auto calls = Frame(d, g, 466);
    REQUIRE(calls.size() == 1);
    CHECK(calls[0].function == kBase + addr::kSetMatrix);
    CHECK(calls[0].x[0] == kActor);
    CheckPosition(g.guest, kActor + addr::kActorPosition, 7.0f, 0, 0);
    CHECK(Frame(d, g, 499).empty());  // it stayed there: nothing more
    CHECK(g_native_fails.empty());

    // It never follows (the game has it back where it was each frame): put back once every kFarWaitMs, and after
    // kNativeFarPuts in a row (~3 s, as the 90 frames before) the session's real Players end.
    d.SetInput(Wants({At(1, 5.0f, 0, 0, "Player_Child")}));
    std::uint64_t t = 532;
    const std::uint64_t from = t;
    int puts = 0;
    for (std::uint32_t i = 0; i < 400 && g_native_fails.empty(); ++i, t += 33) {
        g.guest.Set(kActor + addr::kActorPosition, std::array<float, 3>{0, 0, 0});
        Frame(d, g, t);
        if (g.guest.Get<std::array<float, 3>>(kActor + addr::kActorPosition)[0] > 4.9f) ++puts;
    }
    REQUIRE(g_native_fails.size() == 1);
    CHECK(puts == static_cast<int>(Director::kNativeFarPuts));
    CHECK(t - from >= Director::kNativeFarPuts * static_cast<std::uint64_t>(CoopNativeKeep::kFarWaitMs) - 200);
    CHECK(g_native_fails[0].first == 1);
    CHECK(g_native_fails[0].second.find("does not follow") != std::string::npos);
    CHECK(CoopPuppet::NativeAllowed() == 0u);
}

TEST_CASE("native player: a local co-op player's real Player is never checked or put back") {
    NativeReset reset;
    g_native_fails.clear();
    CoopPuppet::SetNativeAllowed(0xffffu);
    CoopPuppet::SetNativeFail(&RecordNativeFail);
    Game g;
    Director d;
    const auto local = static_cast<std::uint8_t>(coop::protocol::kMaxPlayers + 1);
    MakeNativeLive(d, g, At(local, 0, 0, 0, "Player_Child"), kVtable, false);  // no components, other class
    d.SetInput(Wants({At(local, 9.0f, 0, 0, "Player_Child")}));
    for (std::uint64_t t = 240; t < 3000; t += 33) {
        for (const Call& c : Frame(d, g, t)) CHECK(c.function != kBase + addr::kSetMatrix);
    }
    CHECK(g_native_fails.empty());
    CHECK(CoopPuppet::NativeAllowed() == 0xffffu);

    // (looks G3) Its gear is its own save's, the game's: never equipped by us, whatever the target says.
    constexpr std::uint64_t kParts = 0x500000000;
    constexpr std::uint64_t kEu = 0x510000000;
    g.guest.Map(kParts, 0x400);
    g.guest.Map(kEu, 0x1000);
    g.guest.Set(kActor + addr::kActorParts, kParts);
    g.guest.Set(kParts + addr::kPartsEquipmentUser, kEu);
    Target geared = At(local, 0, 0, 0, "Player_Child");
    geared.gear[0] = "Weapon_Sword_Kokiri";
    geared.gear[1] = "Weapon_Shield_Deku";
    d.SetInput(Wants({geared}));
    for (std::uint64_t t = 3000; t < 3500; t += 33) {
        for (const Call& c : Frame(d, g, t)) CHECK(c.function != kBase + addr::kEquip);
    }
}

// Looks G3: another player's real Player was made wearing OUR save's gear and was never equipped, so
// CoopNativeLook::Copy found a gear mismatch against its donor whenever their gear differed from ours, and the
// player was the plain copy. It now wears their gear with the puppets' own equip call and rules, and the module
// writes only the slot's own block (the piece's name and its cell): never anything of our save.
TEST_CASE("native look G3: another player's real Player wears their gear, with the puppets' equip call only") {
    NativeReset reset;
    g_native_fails.clear();
    CoopPuppet::SetNativeAllowed(0xffffu);
    CoopPuppet::SetNativeFail(&RecordNativeFail);
    Game g;
    std::vector<std::string> log;
    Director d([&](const std::string& line) { log.push_back(line); });
    Target t = At(1, 0, 0, 0, "Player_Child");
    MakeNativeLive(d, g, t, kBase + addr::kActorVtable, true);
    constexpr std::uint64_t kParts = 0x500000000;   // (GiveComponents' table)
    constexpr std::uint64_t kEu = 0x510000000;
    g.guest.Map(kEu, 0x1000);
    g.guest.Set(kParts + addr::kPartsEquipmentUser, kEu);
    const std::uint64_t block = d.Slots()[0].block;
    REQUIRE(block != 0);

    t.gear[0] = "Weapon_Sword_Kokiri";
    t.gear[1] = "Weapon_Shield_Deku";
    t.gear[4] = "Armor_Child_Lower_Boots_Iron";
    d.SetInput(Wants({t}));
    g.guest.writes.clear();
    const auto calls = Frame(d, g, 300);
    REQUIRE(calls.size() == 3);
    const std::array<std::size_t, 3> pieces{0, 1, 4};
    for (std::size_t k = 0; k < pieces.size(); ++k) {
        const std::size_t i = pieces[k];
        CHECK(calls[k].function == kBase + addr::kEquip);
        CHECK(calls[k].x[0] == kEu);   // the real Player's own EquipmentUser
        CHECK(calls[k].x[1] == CoopPuppet::kGearKinds[i]);
        CHECK(calls[k].x[2] == block + block::kGearPtr + 8 * i);
        std::array<char, block::kGearCapacity> name{};
        g.guest.Read(g.guest.Get<std::uint64_t>(calls[k].x[2]), name.data(), name.size());
        CHECK(std::string(name.data()) == *t.gear[i]);
    }
    // Every write of the module is in the slot's own block: no GameData, no save, nothing of our Link.
    REQUIRE_FALSE(g.guest.writes.empty());
    for (const auto& [at, size] : g.guest.writes) {
        CHECK(at >= block);
        CHECK(at + size <= block + block::kSize);
    }
    CHECK(Frame(d, g, 333).empty());   // worn: not asked again
    CHECK(d.Slots()[0].actor == kActor);

    SUBCASE("their gear changes mid-session: only that piece is worn again") {
        t.gear[1] = "Weapon_Shield_Hylian";
        d.SetInput(Wants({t}));
        const auto again = Frame(d, g, 366);
        REQUIRE(again.size() == 1);
        CHECK(again[0].function == kBase + addr::kEquip);
        CHECK(again[0].x[0] == kEu);
        CHECK(again[0].x[1] == CoopPuppet::kGearKinds[1]);
    }
    SUBCASE("their boots taken off: the game's own armor take-off, as on a puppet") {
        t.gear[4] = "";
        d.SetInput(Wants({t}));
        std::vector<Call> off;
        for (std::uint64_t now = 366; now < 366 + Director::kTakeOffMs + 200; now += 33) {
            for (const Call& c : Frame(d, g, now)) off.push_back(c);
        }
        REQUIRE(off.size() == 1);
        CHECK(off[0].function == kBase + addr::kUnequipArmor);
        CHECK(off[0].x[0] == kEu);
        CHECK(off[0].x[1] == CoopPuppet::kGearKinds[4] - addr::kArmorKindFirst);
    }
    SUBCASE("their sword put away for good (no take-off call): the real Player keeps it, never made again") {
        t.gear[0] = "";
        d.SetInput(Wants({t}));
        for (std::uint64_t now = 366; now < 366 + 3 * Director::kTakeOffMs; now += 33) {
            for (const Call& c : Frame(d, g, now)) {
                CHECK(c.function != kBase + addr::kRequestDelete);
                CHECK(c.function != kBase + addr::kCreate);
                CHECK(c.function != kBase + addr::kEquip);
            }
        }
        CHECK(d.Slots()[0].actor == kActor);
        CHECK(d.Slots()[0].phase == Phase::live);
        CHECK(std::count_if(log.begin(), log.end(), [](const std::string& l) {
                  return l.find("real Player keeps weapon 'Weapon_Sword_Kokiri'") != std::string::npos;
              }) == 1);
    }
    CHECK(g_native_fails.empty());
}

TEST_CASE("row 510: a shown real Player plays its player's relayed sounds, as a puppet does, parked none") {
    NativeReset reset;
    g_native_fails.clear();
    CoopPuppet::SetNativeAllowed(0xffffu);
    CoopPuppet::SetNativeFail(&RecordNativeFail);
    Game g;
    Director d;
    Target t = At(1, 0, 0, 0, "Player_Child");
    MakeNativeLive(d, g, t, kBase + addr::kActorVtable, true);
    constexpr std::uint64_t kParts = 0x500000000;  // (GiveComponents' table)
    constexpr std::uint64_t kSound = 0x520000000;
    constexpr std::uint64_t kXLink = kSound;
    constexpr std::uint64_t kUser = kSound + 0x400;
    constexpr std::uint64_t kResource = kSound + 0x800;
    g.guest.Map(kSound, 0x1000);
    g.guest.Set(kParts + CoopPuppetSound::addr::kPartsXLink, kXLink);
    g.guest.Set(kXLink + CoopPuppetSound::addr::kXLinkSoundUser, kUser);
    g.guest.Set(kUser + CoopLinkSound::addr::kUserResource, kResource);
    g.guest.Set(kResource + CoopLinkSound::addr::kResourceAccessor, kSound + 0xc00);
    const auto searches = [](const std::vector<Call>& calls) {  // on the real Player's own sound user
        return std::count_if(calls.begin(), calls.end(), [](const Call& c) {
            return c.function == kBase + CoopLinkSound::addr::kSearchAsset && c.x[0] == kSound + 0xc00;
        });
    };
    SUBCASE("shown: their step is looked up on the real Player's own sound user") {
        t.sounds.push_back({"Pl_FootStep_Soil", 300});
        d.SetInput(Wants({t}));
        const auto calls = Frame(d, g, 300);
        REQUIRE(searches(calls) == 1);
        CHECK(d.Slots()[0].actor == kActor);
        CHECK(d.Slots()[0].phase == Phase::live);
    }
    SUBCASE("parked (their donor stands in): nothing started on the real Player") {
        t.donor = "CoopPuppet_Child_Red";
        t.native_parked = true;
        d.SetInput(Wants({t}));
        for (std::uint64_t now = 300; now < 500; now += 33) Frame(d, g, now);
        REQUIRE(d.Slots()[0].parked);
        t.sounds.push_back({"Pl_FootStep_Soil", 500});
        d.SetInput(Wants({t}));
        std::vector<Call> calls;
        for (std::uint64_t now = 500; now < 700; now += 33) {
            for (const Call& c : Frame(d, g, now)) calls.push_back(c);
        }
        CHECK(searches(calls) == 0);
    }
    CHECK(g_native_fails.empty());
}

TEST_CASE("fix-owner6-nayru-3: a shown real Player gets the game's Nayru start/stop on its Player part, a puppet none") {
    NativeReset reset;
    g_native_fails.clear();
    CoopPuppet::SetNativeAllowed(0xffffu);
    CoopPuppet::SetNativeFail(&RecordNativeFail);
    Game g;
    Director d;
    constexpr std::uint64_t kPart = 0x77000;  // (GiveComponents' Player part)
    const auto count = [](const std::vector<Call>& calls, std::uint64_t at) {
        return std::count_if(calls.begin(), calls.end(), [at](const Call& c) {
            return c.function == kBase + at && c.x[0] == kPart;
        });
    };
    SUBCASE("real Player (RemoteNative): the timer, not the property") {
        Target t = At(1, 0, 0, 0, "Player_Child");
        MakeNativeLive(d, g, t, kBase + addr::kActorVtable, true);
        g.guest.Map(kPart, 0x2000);
        CoopLinkSound::NoteEffect(1, "NayruLove", false, 300);
        d.SetInput(Wants({t}));
        auto calls = Frame(d, g, 300);
        CHECK(count(calls, CoopLinkSound::addr::kNayruStart) == 1);
        g.guest.Set(kPart + CoopLinkSound::addr::kNayruTimer, 34.0f * 60.0f);  // the game's start
        std::vector<Call> later;
        for (std::uint64_t now = 333; now < 700; now += 33) {
            for (const Call& c : Frame(d, g, now)) later.push_back(c);
        }
        CHECK(count(later, CoopLinkSound::addr::kNayruStart) == 0);  // started once
        CoopLinkSound::NoteEffect(1, "NayruLove", true, 700);
        calls = Frame(d, g, 733);
        CHECK(count(calls, CoopLinkSound::addr::kNayruStop) == 1);
    }
    SUBCASE("puppet: no timer call even with a Player part there (fed instead, FeedNayru)") {
        MakeLive(d, g);
        GiveComponents(g);
        g.guest.Map(kPart, 0x2000);
        CoopLinkSound::NoteEffect(1, "NayruLove", false, 300);
        std::vector<Call> calls;
        for (std::uint64_t now = 300; now < 600; now += 33) {
            for (const Call& c : Frame(d, g, now)) calls.push_back(c);
        }
        CHECK(count(calls, CoopLinkSound::addr::kNayruStart) == 0);
        CoopLinkSound::NoteEffect(1, "NayruLove", true, 600);
    }
    CHECK(g_native_fails.empty());
}

TEST_CASE("puppet link sound: a sound call the cave did not make does not silence the puppet") {
    Game g;
    Director d;
    MakeLive(d, g);
    constexpr std::uint64_t kParts = 0x500000000;
    constexpr std::uint64_t kXLink = kParts + 0x400;
    constexpr std::uint64_t kUser = kParts + 0x800;
    constexpr std::uint64_t kResource = kParts + 0xa00;
    g.guest.Map(kParts, 0x1000);
    g.guest.Set(kActor + addr::kActorParts, kParts);
    g.guest.Set(kParts + CoopPuppetSound::addr::kPartsXLink, kXLink);
    g.guest.Set(kXLink + CoopPuppetSound::addr::kXLinkSoundUser, kUser);
    g.guest.Set(kUser + CoopLinkSound::addr::kUserResource, kResource);
    g.guest.Set(kResource + CoopLinkSound::addr::kResourceAccessor, kParts + 0xc00);
    Target t = At(1, 4, 5, 6);
    t.sounds.push_back({"Pl_Voice_Attack_00", 100});
    d.SetInput(Wants({t}));
    auto first = d.Step(g.guest, false, 0, 100);
    REQUIRE(first);
    CHECK(first->function == kBase + CoopLinkSound::addr::kSearchAsset);
    // The cave never made it (no result): the next frame undoes it, and the
    // next sound is still looked up (the first is lost).
    t.sounds = {{"Pl_Voice_Damage_00", 120}};
    d.SetInput(Wants({t}));
    auto again = d.Step(g.guest, false, 0, 120);
    REQUIRE(again);
    CHECK(again->function == kBase + CoopLinkSound::addr::kSearchAsset);
    CHECK(d.Slots()[0].phase == Phase::live);
}

namespace {
constexpr std::uint64_t kRequest2 = 0x500000000;
constexpr std::uint64_t kActor2 = 0x500002000;

// A second request and actor, for the create after a retry.
void SpawnSecond(Game& g, std::uint64_t handle, std::uint32_t state = 4) {
    g.guest.Map(kRequest2, 0x30);
    g.guest.Map(kActor2, 0x400);
    g.guest.Set(kRequest2, std::uint32_t{0x10000 | addr::kRequestReady});
    g.guest.Set(kRequest2 + addr::kRequestActor, kActor2);
    g.guest.Set(kActor2, kVtable);
    g.guest.Set(kActor2 + addr::kActorState, state);
    g.guest.Set(handle, kRequest2);
}

int Deletes(const std::vector<Call>& calls, std::uint64_t actor) {
    int n = 0;
    for (const auto& c : calls) {
        n += c.function == kBase + addr::kRequestDelete && c.x[0] == actor;
    }
    return n;
}

const Call* Find(const std::vector<Call>& calls, std::uint64_t function) {
    for (const auto& c : calls) {
        if (c.function == kBase + function) {
            return &c;
        }
    }
    return nullptr;
}
}  // namespace

TEST_CASE("puppet stray: an actor that spawns late after a retry is deleted, one puppet stays") {
    Game g;
    std::vector<std::string> log;
    Director d([&](const std::string& line) { log.push_back(line); });
    d.SetInput(Wants({At(2, 0, 0, 0)}));
    auto calls = Frame(d, g, 0);
    REQUIRE(calls.size() == 2);
    // Taken, but still loading (state 3), as in the owner's playtest (row 724: waited for kMadeWaitMs, then made again).
    g.Spawn(calls[1].x[3], 3);
    calls = Frame(d, g, 10);
    REQUIRE(calls.size() == 1);
    CHECK(calls[0].function == kBase + addr::kTakeCreated);

    // The create times out: its actor is asked to go with the game's delete.
    const std::uint64_t timeout = Director::kMadeWaitMs + 20;
    calls = Frame(d, g, timeout);
    CHECK(Deletes(calls, kActor) == 1);
    CHECK(d.Slots()[0].phase == Phase::idle);
    CHECK(d.Slots()[0].strays == 1);

    // The retry: a new actor, live.
    calls = Frame(d, g, timeout + 5100);
    const Call* create = Find(calls, addr::kCreate);
    REQUIRE(create != nullptr);
    CHECK(Deletes(calls, kActor) == 1);  // still there: asked again (once a second)
    SpawnSecond(g, create->x[3]);
    Frame(d, g, timeout + 5200);
    Frame(d, g, timeout + 5210);
    REQUIRE(d.Slots()[0].phase == Phase::live);
    CHECK(d.Slots()[0].actor == kActor2);

    // The old one finishes loading late: still deleted, never a second puppet.
    g.guest.Set(kActor + addr::kActorState, std::uint32_t{4});
    calls = Frame(d, g, timeout + 6200);
    CHECK(Deletes(calls, kActor) == 1);
    CHECK(Deletes(calls, kActor2) == 0);
    // The game deletes it: no more calls for it, the puppet stays.
    g.guest.Set(kActor + addr::kActorState, std::uint32_t{8});
    calls = Frame(d, g, timeout + 7300);
    CHECK(Deletes(calls, kActor) == 0);
    CHECK(d.Slots()[0].strays == 0);
    CHECK(d.Slots()[0].phase == Phase::live);
    CHECK(d.Slots()[0].actor == kActor2);
    CHECK(Deletes(Frame(d, g, timeout + 9000), kActor) == 0);

    bool said = false;
    for (const auto& line : log) {
        said = said || line.find("is a stray (its create timed out)") != std::string::npos;
    }
    CHECK(said);
}

TEST_CASE("puppet stray: a rejoin whose old puppet is not deleted in time keeps one puppet") {
    Game g;
    Director d;
    d.SetInput(Wants({At(1, 0, 0, 0)}));
    auto calls = Frame(d, g, 0);
    g.Spawn(calls[1].x[3]);
    Frame(d, g, 10);
    Frame(d, g, 15);
    REQUIRE(d.Slots()[0].phase == Phase::live);

    // The player leaves; the game leaves the actor standing past the 5 s wait.
    d.SetInput(Wants({}));
    Frame(d, g, 100);
    calls = Frame(d, g, 100 + Director::kLeaveGraceMs);
    CHECK(Deletes(calls, kActor) == 1);
    Frame(d, g, 8000);
    CHECK(d.Slots()[0].phase == Phase::idle);
    CHECK(d.Slots()[0].strays == 1);

    // They join again: the old one is asked to go first, then the new create.
    d.SetInput(Wants({At(1, 0, 0, 0)}));
    calls = Frame(d, g, 9000);
    REQUIRE(calls.size() == 2);
    CHECK(Deletes(calls, kActor) == 1);
    CHECK(calls[1].function == kBase + addr::kCreate);
    SpawnSecond(g, calls[1].x[3]);
    Frame(d, g, 9100);
    Frame(d, g, 9110);
    REQUIRE(d.Slots()[0].phase == Phase::live);
    CHECK(d.Slots()[0].actor == kActor2);
    g.guest.Set(kActor + addr::kActorState, std::uint32_t{9});
    Frame(d, g, 10100);
    CHECK(d.Slots()[0].strays == 0);
    CHECK(d.Slots()[0].actor == kActor2);
}

TEST_CASE("puppet stray: an address the engine reused for another actor is left alone") {
    Game g;
    Director d;
    d.SetInput(Wants({At(1, 0, 0, 0)}));
    auto calls = Frame(d, g, 0);
    g.Spawn(calls[1].x[3], 3);
    Frame(d, g, 10);
    CHECK(Deletes(Frame(d, g, Director::kMadeWaitMs + 20), kActor) == 1);
    REQUIRE(d.Slots()[0].strays == 1);
    g.guest.Set(kActor, kVtable + 0x100);  // freed and made into something else
    CHECK(Deletes(Frame(d, g, Director::kMadeWaitMs + 2000), kActor) == 0);
    CHECK(d.Slots()[0].strays == 0);
}

TEST_CASE("puppet stray: an actor of another name at the address is left alone") {
    Game g;
    Director d;
    d.SetInput(Wants({At(1, 0, 0, 0)}));
    auto calls = Frame(d, g, 0);
    g.Spawn(calls[1].x[3], 3);
    Frame(d, g, 10);
    Frame(d, g, Director::kMadeWaitMs + 20);
    REQUIRE(d.Slots()[0].strays == 1);
    // Same class, another actor (an NPC on the same vtable): its name differs.
    constexpr std::uint64_t kText = 0x400003000;
    g.guest.Map(kText, 0x40);
    const char other[] = "Npc_Kokiri";
    REQUIRE(g.guest.Write(kText, other, sizeof(other)));
    g.guest.Set(kActor + 0x260, kText);
    CHECK(Deletes(Frame(d, g, Director::kMadeWaitMs + 2000), kActor) == 0);
    CHECK(d.Slots()[0].strays == 0);
}

// B #188 nit: our own Link is kept off the stray-delete list by its pointer, not only by class or name.
TEST_CASE("puppet stray: our own Link at a stray's address is never deleted, whatever its name") {
    SUBCASE("it became our Link after it was listed") {
        Game g;
        Director d;
        d.SetInput(Wants({At(1, 0, 0, 0)}));
        auto calls = Frame(d, g, 0);
        g.Spawn(calls[1].x[3], 3);
        Frame(d, g, 10);
        CHECK(Deletes(Frame(d, g, Director::kMadeWaitMs + 20), kActor) == 1);
        REQUIRE(d.Slots()[0].strays == 1);
        PointFindPlayerAt(g, kActor);  // same class and name: only the pointer tells
        CHECK(Deletes(Frame(d, g, Director::kMadeWaitMs + 2000), kActor) == 0);
        CHECK(d.Slots()[0].strays == 0);
    }
    SUBCASE("it is our Link when its delete did not finish (it would be listed)") {
        Game g;
        Director d;
        d.SetInput(Wants({At(1, 0, 0, 0)}));
        auto calls = Frame(d, g, 0);
        g.Spawn(calls[1].x[3]);
        Frame(d, g, 10);
        Frame(d, g, 20);
        REQUIRE(d.Slots()[0].phase == Phase::live);
        d.SetInput(Wants({}));
        Frame(d, g, 30);
        CHECK(Deletes(Frame(d, g, 30 + Director::kLeaveGraceMs), kActor) == 1);
        REQUIRE(d.Slots()[0].phase == Phase::deleting);
        PointFindPlayerAt(g, kActor);  // freed, and our new Link made at its address before the delete was seen
        int deletes = 0;
        for (std::uint64_t t = 30 + Director::kLeaveGraceMs + 33; t < 30 + Director::kLeaveGraceMs + 12000; t += 33) {
            deletes += Deletes(Frame(d, g, t), kActor);
        }
        CHECK(deletes == 0);
        CHECK(d.Slots()[0].strays == 0);
    }
}

TEST_CASE("puppet stray: an actor freed or being deleted before the timeout gets no delete call") {
    for (const bool reused : {true, false}) {
        CAPTURE(reused);
        Game g;
        Director d;
        d.SetInput(Wants({At(1, 0, 0, 0)}));
        auto calls = Frame(d, g, 0);
        g.Spawn(calls[1].x[3], 3);
        Frame(d, g, 10);
        if (reused) {
            g.guest.Set(kActor, kVtable + 0x100);  // freed, the address made into another class
        } else {
            g.guest.Set(kActor + addr::kActorState, std::uint32_t{8});  // the game deletes it
        }
        calls = Frame(d, g, Director::kCreateTimeoutMs + 20);
        CHECK(Deletes(calls, kActor) == 0);
        CHECK(d.Slots()[0].strays == 0);
        CHECK(d.Slots()[0].phase == Phase::idle);
    }
}

TEST_CASE("puppet stray: a scene change lets strays go (the load deletes them)") {
    Game g;
    Director d;
    d.SetInput(Wants({At(1, 0, 0, 0)}, "A"));
    auto calls = Frame(d, g, 0);
    g.Spawn(calls[1].x[3], 3);
    Frame(d, g, 10);
    CHECK(Deletes(Frame(d, g, Director::kMadeWaitMs + 20), kActor) == 1);
    REQUIRE(d.Slots()[0].strays == 1);
    d.SetInput(Wants({}, ""));  // loading
    CHECK(Deletes(Frame(d, g, Director::kMadeWaitMs + 2000), kActor) == 0);
    CHECK(d.Slots()[0].strays == 0);
}

TEST_CASE("puppet stray: a stray the game keeps is let go after the most delete calls") {
    Game g;
    std::vector<std::string> log;
    Director d([&](const std::string& line) { log.push_back(line); });
    // A live puppet whose player leaves; the game never deletes it.
    d.SetInput(Wants({At(1, 0, 0, 0)}));
    auto calls = Frame(d, g, 0);
    g.Spawn(calls[1].x[3]);
    Frame(d, g, 10);
    Frame(d, g, 15);
    REQUIRE(d.Slots()[0].phase == Phase::live);
    d.SetInput(Wants({}));
    Frame(d, g, 100);
    Frame(d, g, 100 + Director::kLeaveGraceMs);
    int deletes = 0;
    for (std::uint64_t t = 8000; t < 8000 + 40 * Director::kStrayDeleteMs; t += 250) {
        deletes += Deletes(Frame(d, g, t), kActor);
    }
    CHECK(deletes == Director::kStrayMaxDeletes);
    CHECK(d.Slots()[0].strays == 0);
    bool said = false;
    for (const auto& line : log) {
        said = said || line.find("given up") != std::string::npos;
    }
    CHECK(said);
}

// sword-3: the local Link's sword and shield as the game's own query has them,
// for the sender (coop_puppet_own.h).
TEST_CASE("own drawn: a fresh answer of the game decides the slot, a stale one does not") {
    CoopPuppetOwn::Drawn d;
    // Nothing answered yet: the reader's bits stand.
    CHECK(d.Apply(0x09, 1000) == 0x09);
    d.Set(0, addr::kEquipStateInHand, 1000);  // the sword in hand
    d.Set(1, addr::kEquipStateAway, 1000);    // the shield on the back
    // The request byte was missed (sword bit clear) or stale (shield bit set): the game's answer wins;
    // the held item's bit (3) is left as read.
    CHECK(d.Apply(0x18, 1100) == 0x09);
    CHECK(d.Apply(0x00, 1499) == 0x01);
    // Older than kFreshMs: the reader's bits again.
    CHECK(d.Apply(0x10, 1000 + CoopPuppetOwn::kFreshMs) == 0x10);
    // Put away, and no piece (0): put away clears the bit, unknown leaves it.
    d.Set(0, addr::kEquipStateAway, 2000);
    CHECK(d.Apply(0x01, 2000) == 0x00);
    d.Set(0, 0, 2100);
    CHECK(d.Apply(0x01, 2100) == 0x01);
    d.Set(7, addr::kEquipStateInHand, 2100);  // no such index: ignored
    CHECK(d.Apply(0x00, 2100) == 0x00);
}

TEST_CASE("own drawn: the director asks the game's state of the local Link's sword and shield, one a frame") {
    constexpr std::uint64_t kScene = 0x500000000;
    constexpr std::uint64_t kPlayer = 0x500002000;
    constexpr std::uint64_t kParts = 0x500003000;
    constexpr std::uint64_t kEu = 0x500004000;
    Game g;
    // CoopPose::FindPlayer's chain: scene -> table -> array -> manager -> link -> holder -> actor.
    g.guest.Map(kBase + 0x4e97648, 8);
    g.guest.Map(kScene, 0x1000);
    g.guest.Map(kPlayer, 0x400);
    g.guest.Map(kParts, 0x400);
    g.guest.Map(kEu, 0x100);
    g.guest.Set(kBase + 0x4e97648, kScene);
    g.guest.Set(kScene + 0x1f0, kScene + 0x100);              // table
    g.guest.Set(kScene + 0x100 + 0x50, std::uint32_t{0x20});  // count
    g.guest.Set(kScene + 0x100 + 0x58, kScene + 0x200);       // array
    g.guest.Set(kScene + 0x200 + 0x78, kScene + 0x300);       // manager
    g.guest.Set(kScene + 0x300 + 0x30, std::uint64_t{1});     // must
    g.guest.Set(kScene + 0x300 + 0x40, kScene + 0x400);       // link
    g.guest.Set(kScene + 0x400 + 0x10, std::uint32_t{7});     // id
    g.guest.Set(kScene + 0x400 + 0x8, kScene + 0x500);        // holder
    g.guest.Set(kScene + 0x500 + 0x48, std::uint32_t{7});
    g.guest.Set(kScene + 0x500 + 0x40, kPlayer);
    g.guest.Set(kPlayer + 0x2c, std::uint32_t{4});
    g.guest.Set(kPlayer + addr::kActorParts, kParts);
    g.guest.Set(kParts + addr::kPartsEquipmentUser, kEu);
    g.slot_state[0] = addr::kEquipStateInHand;
    g.slot_state[4] = addr::kEquipStateAway;
    auto& own = CoopPuppetOwn::TheDrawn();
    own.Clear();

    Director d;
    d.SetInput(Wants({}));
    Frame(d, g, 1000);
    REQUIRE(g.state_checks.size() == 1);
    CHECK(g.state_checks[0].x[0] == kEu);
    CHECK(g.state_checks[0].x[1] == 0);
    Frame(d, g, 1016);
    REQUIRE(g.state_checks.size() == 2);
    CHECK(g.state_checks[1].x[1] == 4);
    // The sender's bits: sword in hand, shield away, whatever the request bytes showed.
    CHECK(own.Apply(0x10, CoopPuppetOwn::NowMs()) == 0x01);
    // One a frame: the next frame asks the sword again.
    Frame(d, g, 1033);
    REQUIRE(g.state_checks.size() == 3);
    CHECK(g.state_checks[2].x[1] == 0);
    own.Clear();
}

TEST_CASE("puppet: a player the PvP mask names gets the _Pvp copy, the others the plain one") {
    CoopPuppet::PlannerSettings s;
    CoopPuppet::Planner p(s);
    std::vector<CoopPuppet::Remote> remotes(2);
    remotes[0].number = 2;
    remotes[0].scene = "Kokiri";
    remotes[1].number = 3;
    remotes[1].scene = "Kokiri";
    // Off (the default): every copy plain.
    auto in = p.Plan(kBase, std::string("Kokiri"), CoopPuppet::Vec3{0, 0, 0}, false, remotes, 1000);
    REQUIRE(in.targets.size() == 2);
    const std::string two = in.targets[0].actor, three = in.targets[1].actor;
    CHECK(two == "CoopPuppet_Child_Red");
    CHECK(three.find("_Pvp") == std::string::npos);
    CoopPuppet::SetPvpCopies(1u << 3);
    in = p.Plan(kBase, std::string("Kokiri"), CoopPuppet::Vec3{0, 0, 0}, false, remotes, 2000);
    CoopPuppet::SetPvpCopies(0);
    REQUIRE(in.targets.size() == 2);
    CHECK(in.targets[0].actor == two);
    CHECK(in.targets[1].actor == three + "_Pvp");
}

TEST_CASE("puppet: a PvP mode change swaps the copy in on one frame, but not while our Link holds it or it holds something") {
    Game g;
    Director d;
    d.SetInput(Wants({At(1, 0, 0, 0, "CoopPuppet_Child")}));
    auto calls = Frame(d, g, 0);
    REQUIRE(calls.size() == 2);
    g.Spawn(calls[1].x[3]);
    Frame(d, g, 10);
    Frame(d, g, 15);
    REQUIRE(d.Slots()[0].phase == Phase::live);

    // Lifted by our Link (phase 3): no delete while it lasts.
    CoopPuppet::WatchGamePlaces(true);
    CoopPuppet::SetGameHolds(1);
    d.SetInput(Wants({At(1, 0, 0, 0, "CoopPuppet_Child_Pvp")}));
    for (const auto& c : Frame(d, g, 20)) CHECK(c.function != kBase + addr::kRequestDelete);
    CHECK(d.Slots()[0].actor_name == "CoopPuppet_Child");
    CoopPuppet::SetGameHolds(0);
    CoopPuppet::WatchGamePlaces(false);

    // Its player holds something (its animation): kept too.
    Target held = At(1, 0, 0, 0, "CoopPuppet_Child_Pvp");
    held.anim = CoopPuppet::Anim{"Carry_Wait", 0.0f, 1.0f};
    d.SetInput(Wants({held}));
    for (const auto& c : Frame(d, g, 30)) CHECK(c.function != kBase + addr::kRequestDelete);

    // Its player is carried by another: kept too. design-carry-free-actions P2: known by the lift state
    // (PlayerLifted: here the lift glue's carried mask), not by the carried pose's name: held free, a carried player
    // sends what it really plays (here 'Wait').
    Target carried = At(1, 0, 0, 0, "CoopPuppet_Child_Pvp");
    carried.anim = CoopPuppet::Anim{"Wait", 0.0f, 1.0f};
    CoopPose::SetAsShown(1u << 1);
    d.SetInput(Wants({carried}));
    for (const auto& c : Frame(d, g, 35)) {
        CHECK(c.function != kBase + addr::kRequestDelete);
        CHECK(c.function != kBase + addr::kCreate);  // no spare made while carried
    }
    CHECK(d.Slots()[0].actor_name == "CoopPuppet_Child");
    CoopPose::SetAsShown(0);

    // Free again: the _Pvp copy (row 445: no delete first, which left the player undrawn until the new copy was made
    // and shown: a downed / revived player blinked out on the other screen). It is made hidden as a spare, and swapped
    // in on one frame once live and parked (row 408's path); the old actor stays this player's copy until then.
    const std::uint64_t old_actor = d.Slots()[0].actor;
    d.SetInput(Wants({At(1, 0, 0, 0, "CoopPuppet_Child_Pvp")}));
    calls = Frame(d, g, 40);
    for (const auto& c : calls) CHECK(c.function != kBase + addr::kRequestDelete);
    std::uint64_t spare_request = 0;
    for (std::uint64_t ms = 50; ms < 3000 && spare_request == 0; ms += 10) {
        for (const auto& c : calls) {
            if (c.function == kBase + addr::kCreate) spare_request = c.x[3];
        }
        if (spare_request == 0) calls = Frame(d, g, ms);
    }
    REQUIRE(spare_request != 0);
    for (const auto& c : calls) CHECK(c.function != kBase + addr::kRequestDelete);
    SpawnSecond(g, spare_request);  // (a second actor: the old one is still there)
    const auto copy_of_1 = [&]() -> std::optional<Director::SlotView> {
        for (const auto& s : d.Slots()) {
            if (s.number == 1) return s;
        }
        return std::nullopt;
    };
    bool deleted_before_swap = false;
    for (std::uint64_t ms = 3000; ms < 6000; ms += 16) {
        const auto before = copy_of_1();
        for (const auto& c : Frame(d, g, ms)) {
            if (c.function == kBase + addr::kRequestDelete && c.x[0] == old_actor && before &&
                before->actor == old_actor && copy_of_1() && copy_of_1()->actor == old_actor) {
                deleted_before_swap = true;  // (the old actor deleted while it is still this player's copy)
            }
        }
        if (const auto now = copy_of_1(); now && now->actor_name == "CoopPuppet_Child_Pvp") break;
    }
    CHECK_FALSE(deleted_before_swap);
    const auto swapped = copy_of_1();
    REQUIRE(swapped.has_value());
    CHECK(swapped->actor_name == "CoopPuppet_Child_Pvp");
    CHECK(swapped->actor != old_actor);
    CHECK(swapped->phase == Phase::live);
}

TEST_CASE("puppet: a playing pose sent at a still frame plays on, not set back each sample (carried pose)") {
    using CoopPuppet::Anim;
    using CoopPuppet::FrameFollowed;
    // The first sample of a command, or a new command: followed (set once).
    CHECK(FrameFollowed("", 0.0f, Anim{"Eaten", 0.0f, 1.0f}));
    CHECK(FrameFollowed("Wait", 0.0f, Anim{"Eaten", 0.0f, 1.0f}));
    // The same command at the same frame while playing (the lift's carried pose: frame 0, rate 1): not followed,
    // so the copy loops on instead of snapping back to frame 0 on every sample.
    CHECK_FALSE(FrameFollowed("Eaten", 0.0f, Anim{"Eaten", 0.0f, 1.0f}));
    // A real player's animation moves on between samples: followed as before.
    CHECK(FrameFollowed("Run", 10.0f, Anim{"Run", 11.5f, 1.0f}));
    // A held pose (rate 0) at a still frame: followed (the copy is kept on that frame).
    CHECK(FrameFollowed("Pose", 4.0f, Anim{"Pose", 4.0f, 0.0f}));
}

// Character Select's colour routine for a character's puppet (Director::Dress; review of #299 at 07de2fe2).
namespace {
constexpr std::uint64_t kDressAt = 0x2E1A000;   // main's offset, as the pack's manifest names it
constexpr std::uint64_t kAgainMs = 3000;      // Director::kDressAgainMs (private)
constexpr std::array<std::uint8_t, 16> kDressHead = {0xfd, 0x7b, 0xbf, 0xa9, 0xe0, 0x03, 0x00, 0x34,
                                                     0xab, 0x2c, 0x40, 0xb9, 0x6b, 0x1d, 0x00, 0x51};
std::size_t Dresses(const std::vector<Call>& calls, std::uint64_t* word = nullptr) {
    std::size_t n = 0;
    for (const auto& c : calls) {
        if (c.function == kBase + kDressAt) {
            ++n;
            if (word != nullptr) {
                *word = c.x[1];
            }
        }
    }
    return n;
}
Target Dressed(std::string actor, std::uint64_t custom) {
    Target t = At(1, 4, 5, 6, std::move(actor));
    t.custom = custom;
    return t;
}
// The calls of the frames that bring the puppet live (a Frame runs every Step until none is left, so the first
// colour routine call is among them, at the frame the puppet goes live).
std::vector<Call> LiveAs(Director& d, Game& g, const Target& t) {
    d.SetInput(Wants({t}));
    auto calls = Frame(d, g, 0);
    REQUIRE(calls.size() >= 2);
    g.Spawn(calls[1].x[3]);
    calls = Frame(d, g, 10);
    const auto more = Frame(d, g, 15);
    calls.insert(calls.end(), more.begin(), more.end());
    REQUIRE(d.Slots()[0].phase == Phase::live);
    return calls;
}
}  // namespace

TEST_CASE("puppet characters: the mod's colour routine is called with the options, once per change and again later") {
    Game g;
    g.guest.Map(kBase + kDressAt, 16);
    REQUIRE(g.guest.Write(kBase + kDressAt, kDressHead.data(), kDressHead.size()));
    std::vector<std::string> log;
    Director d([&](const std::string& line) { log.push_back(line); });
    d.SetCharacterApply(kDressAt, kDressHead);
    const std::uint64_t word = (std::uint64_t{9} << 32) | 0x123456u;
    auto calls = LiveAs(d, g, Dressed("CoopPuppet_Adult_C005", word));
    std::uint64_t given = 0;
    REQUIRE(Dresses(calls, &given) == 1);                                    // as soon as it is live
    CHECK(given == word);
    for (const auto& c : calls) {
        if (c.function == kBase + kDressAt) {
            CHECK(c.x[0] == kActor);   // the puppet's actor
        }
    }
    CHECK(Dresses(Frame(d, g, 20)) == 0);                                    // once
    CHECK(Dresses(Frame(d, g, 500)) == 0);
    CHECK(Dresses(Frame(d, g, 20 + kAgainMs + 1)) == 1);      // and again later (a late model)
    const std::uint64_t other = (std::uint64_t{9} << 32) | 0x000001u;
    d.SetInput(Wants({Dressed("CoopPuppet_Adult_C005", other)}));
    calls = Frame(d, g, 20 + kAgainMs + 50);
    REQUIRE(Dresses(calls, &given) == 1);                                    // a change: at once
    CHECK(given == other);
    // Options cleared: the model's own once (the routine with none), then left alone.
    const std::uint64_t none = std::uint64_t{9} << 32;
    d.SetInput(Wants({Dressed("CoopPuppet_Adult_C005", none)}));
    CHECK(Dresses(Frame(d, g, 20 + kAgainMs + 100)) == 1);
    CHECK(Dresses(Frame(d, g, 20 + 3 * kAgainMs)) == 0);
    CHECK(std::any_of(log.begin(), log.end(), [](const std::string& l) {
        return l.find("colour routine is at main+") != std::string::npos;
    }));
}

TEST_CASE("puppet characters: no routine call for another build of the mod, a non-character puppet or no options") {
    // Bytes that are not the routine's (another build of the mod, or no mod code in the game): never called.
    {
        Game g;
        g.guest.Map(kBase + kDressAt, 16);
        std::vector<std::string> log;
        Director d([&](const std::string& line) { log.push_back(line); });
        d.SetCharacterApply(kDressAt, kDressHead);
        LiveAs(d, g, Dressed("CoopPuppet_Adult_C005", (std::uint64_t{9} << 32) | 0x12u));
        CHECK(Dresses(Frame(d, g, 20)) == 0);
        CHECK(Dresses(Frame(d, g, 20 + 2 * kAgainMs)) == 0);
        CHECK(std::count_if(log.begin(), log.end(), [](const std::string& l) {
                  return l.find("colour routine is not at main+") != std::string::npos;
              }) == 1);   // said once
    }
    // A colour puppet, or a pack without the routine, or a character with nothing set: no call.
    const std::vector<std::tuple<std::string, std::uint64_t, std::uint64_t>> cases = {
        {"CoopPuppet_Adult_Red", kDressAt, 0x12u},
        {"CoopPuppet_Adult_C005", 0, (std::uint64_t{9} << 32) | 0x12u},
        {"CoopPuppet_Adult_C005", kDressAt, std::uint64_t{9} << 32}};
    for (const auto& [actor, offset, custom] : cases) {
        Game g;
        g.guest.Map(kBase + kDressAt, 16);
        REQUIRE(g.guest.Write(kBase + kDressAt, kDressHead.data(), kDressHead.size()));
        Director d;
        d.SetCharacterApply(offset, kDressHead);
        LiveAs(d, g, Dressed(actor, custom));
        CHECK(Dresses(Frame(d, g, 20)) == 0);
        CHECK(Dresses(Frame(d, g, 20 + 2 * kAgainMs)) == 0);
    }
}

TEST_CASE("puppet (row 177): only a plain puppet of a pack with perception is seen by enemies") {
    CHECK(CoopPuppet::SeenPuppetActor("CoopPuppet_Child", true));
    CHECK(CoopPuppet::SeenPuppetActor("CoopPuppet_Adult_Red", true));
    CHECK_FALSE(CoopPuppet::SeenPuppetActor("CoopPuppet_ChildQuiet", true));
    CHECK_FALSE(CoopPuppet::SeenPuppetActor("CoopPuppet_AdultQuiet_Red", true));
    CHECK_FALSE(CoopPuppet::SeenPuppetActor("CoopPuppet_Child", false));
    CHECK_FALSE(CoopPuppet::SeenPuppetActor("Player_Child", true));
}

// Review of charsel-colours-0118 (S1): a routine whose bytes match but that the runtime cannot call (not a game
// function the build knows) hands the puppets to co-op's own dressing after kDressNotMade calls not made.
namespace {
// One frame whose colour routine call is not made: the frame ends at it (as Hookshot's RunFrame on a failed call).
bool FrameEndingAtDress(Director& d, Game& g, std::uint64_t now_ms) {
    auto call = d.Step(g.guest, false, 0, now_ms);
    while (call) {
        if (call->function == kBase + kDressAt) {
            return true;
        }
        std::uint64_t result = 0;
        if (call->function == kBase + addr::kEquip) result = g.equip_result;
        if (call->function == kBase + addr::kTakeCreated) REQUIRE(g.guest.Read(call->x[0] + addr::kRequestActor, &result, 8));
        call = d.Step(g.guest, true, result, now_ms);
    }
    return false;
}
}  // namespace

TEST_CASE("puppet characters: a colour routine that cannot be called gives the puppet to co-op's own dressing") {
    Game g;
    g.guest.Map(kBase + kDressAt, 16);
    REQUIRE(g.guest.Write(kBase + kDressAt, kDressHead.data(), kDressHead.size()));
    std::vector<std::string> log;
    Director d([&](const std::string& line) { log.push_back(line); });
    d.SetCharacterApply(kDressAt, kDressHead);
    const std::uint64_t word = (std::uint64_t{9} << 32) | 0x12u;
    REQUIRE(Dresses(LiveAs(d, g, Dressed("CoopPuppet_Adult_C005", (std::uint64_t{9} << 32) | 0x1u))) == 1);
    d.SetInput(Wants({Dressed("CoopPuppet_Adult_C005", word)}));   // a change: its call is not made
    const std::uint64_t now = 100;
    REQUIRE(FrameEndingAtDress(d, g, now - 5));
    REQUIRE(d.DressTargets().size() == 1);
    CHECK(d.DressTargets()[0].mods_routine);    // its bytes match: the mod's routine's
    CHECK(d.DressTargets()[0].character);
    CHECK(d.DressTargets()[0].custom == 0x12u);
    REQUIRE(FrameEndingAtDress(d, g, now + 5));   // the first not made: asked again
    FrameEndingAtDress(d, g, now + 10);           // the second not made: ours from now on
    REQUIRE(d.DressTargets().size() == 1);
    CHECK_FALSE(d.DressTargets()[0].mods_routine);
    CHECK(std::count_if(log.begin(), log.end(), [](const std::string& l) {
              return l.find("could not be called") != std::string::npos;
          }) == 1);
    CHECK(Dresses(Frame(d, g, now + 20 + kAgainMs)) == 0);   // never asked of it again
}

// Row 11 looks (native-look-0121 2/n): the real Player's look donor.
namespace {
constexpr std::uint64_t kHeap2 = 0x210000000;

// Frame, with each malloc its own block (the real Player and its donor are two slots).
std::vector<Call> FrameBlocks(Director& d, Game& g, std::uint64_t now_ms, std::vector<std::uint64_t>& heaps) {
    d.SetStallGuard(g_stall_guard);
    std::vector<Call> calls;
    auto call = d.Step(g.guest, false, 0, now_ms);
    while (call) {
        calls.push_back(*call);
        std::uint64_t result = 0;
        if (call->function == kBase + addr::kMalloc) {
            result = heaps.size() == 0 ? kHeap : kHeap2 + 0x1000 * heaps.size();
            g.guest.Map(result, block::kSize);
            heaps.push_back(result);
        } else if (call->function == kBase + addr::kCreate) {
            result = g.create_result;
        } else if (call->function == kBase + addr::kRequestDelete) {
            result = 1;
        } else if (call->function == kBase + addr::kTakeCreated) {
            REQUIRE(g.guest.Read(call->x[0] + addr::kRequestActor, &result, 8));
        } else if (call->function == kBase + addr::kEquipState) {
            calls.pop_back();
        }
        call = d.Step(g.guest, true, result, now_ms);
        REQUIRE(calls.size() < 32);
    }
    return calls;
}
}  // namespace

// rc17 (native-pvp-0130): PvP on by default (024be2c80) set every peer's PvP bit, and NativeKept turned every PvP
// copy into the puppet: no session showed the native Link. With the pack's CoopNative_<Age>_Pvp the PvP copy is the
// real Player's twin; LivePvpActor gives the shown body (the twin, or its _Pvp donor while parked).
TEST_CASE("native player: with PvP on, a PvP copy is the real Player's _Pvp twin (3 players, both ages)") {
    NativeReset reset;
    CoopPuppet::PlannerSettings s;
    s.native_player = true;
    s.tunics = true;
    CoopPuppet::Planner p(s);
    std::vector<CoopPuppet::Remote> remotes(3);
    for (std::size_t i = 0; i < remotes.size(); ++i) {
        remotes[i].number = static_cast<std::uint8_t>(i + 2);
        remotes[i].scene = "Kokiri";
        remotes[i].adult = i == 1;
    }
    CoopPuppet::SetNativeAllowed((1u << 2) | (1u << 3) | (1u << 4));
    CoopPuppet::SetPvpCopies((1u << 2) | (1u << 3) | (1u << 4));  // PvP on: every peer is a _Pvp copy
    SUBCASE("a pack before rc17: the puppet's _Pvp copies") {
        const auto in = p.Plan(kBase, std::string("Kokiri"), CoopPuppet::Vec3{10, 0, 10}, false, remotes, 1000);
        REQUIRE(in.targets.size() == 3);
        for (const auto& t : in.targets) {
            CHECK_FALSE(CoopNativePlayer::IsPlayerActor(t.actor));
            CHECK(CoopPvpNative::IsPvpActor(t.actor));
        }
    }
    SUBCASE("the pack's native PvP twins: the real Player, PvP on") {
        CoopPuppet::SetNativePvpCopies(true);
        auto in = p.Plan(kBase, std::string("Kokiri"), CoopPuppet::Vec3{10, 0, 10}, false, remotes, 1000);
        REQUIRE(in.targets.size() == 3);
        CHECK(in.targets[0].actor == "CoopNative_Child_Pvp");
        CHECK(in.targets[1].actor == "CoopNative_Adult_Pvp");
        CHECK(in.targets[2].actor == "CoopNative_Child_Pvp");
        for (const auto& t : in.targets) {
            CHECK(CoopNativePlayer::IsPlayerActor(t.actor));
            CHECK(CoopPvpNative::IsPvpActor(t.actor));  // LivePvpActor: hits, shield, replays as the puppet's
            CHECK(t.donor.rfind("CoopPuppet_", 0) == 0);  // a hold or ride shows the puppet donor
            CHECK(CoopPvpNative::IsPvpActor(t.donor));  // review-c123-34: it stands in for the twin
        }
        SUBCASE("a downed player (WantedCopy plain): the plain real Player") {
            CoopPuppet::SetPvpCopies((1u << 3) | (1u << 4));
            in = p.Plan(kBase, std::string("Kokiri"), CoopPuppet::Vec3{10, 0, 10}, false, remotes, 1100);
            REQUIRE(in.targets.size() == 3);
            CHECK(in.targets[0].actor == "CoopNative_Child");
            CHECK(CoopPvpNative::OnlyPvpDiffers(in.targets[0].actor, "CoopNative_Child_Pvp"));  // PvpHold applies
        }
        SUBCASE("carried by our Link: the real Player kept, parked, its _Pvp puppet donor shows (row 312)") {
            // (before row 312 the real Player was swapped for a puppet: the donor being carried was deleted)
            CoopPuppet::WatchGamePlaces(true);
            CoopPuppet::SetGameHolds(2);
            in = p.Plan(kBase, std::string("Kokiri"), CoopPuppet::Vec3{10, 0, 10}, false, remotes, 1100);
            REQUIRE(in.targets.size() == 3);
            CHECK(in.targets[0].actor == "CoopNative_Child_Pvp");
            CHECK(in.targets[0].native_parked);
            CHECK(CoopPvpNative::IsPvpActor(in.targets[0].donor));
            CHECK(CoopNativePlayer::IsPlayerActor(in.targets[1].actor));
            CHECK_FALSE(in.targets[1].native_parked);
        }
    }
}

TEST_CASE("native look: the planner names the donor of a real Player, with the player's look key") {
    NativeReset reset;
    CoopPuppet::PlannerSettings s;
    s.native_player = true;
    s.tunics = true;
    CoopPuppet::Planner p(s);
    std::vector<CoopPuppet::Remote> remotes(1);
    remotes[0].number = 2;
    remotes[0].scene = "Kokiri";
    remotes[0].color = 0xff0000u;
    CoopPuppet::SetNativeAllowed(1u << 2);
    auto in = p.Plan(kBase, std::string("Kokiri"), CoopPuppet::Vec3{10, 0, 10}, false, remotes, 1000);
    REQUIRE(in.targets.size() == 1);
    CHECK(in.targets[0].actor == CoopNativePlayer::RemoteActorFor(false));   // (984a43963: the pack's CoopNative_Child)
    CHECK(in.targets[0].donor == p.ActorFor(false, 0xff0000u, 0, std::nullopt, false));
    CHECK(in.targets[0].donor.rfind("CoopPuppet_Child", 0) == 0);
    CHECK(in.targets[0].look_key == CoopPuppet::Planner::LookKey(remotes[0]));
    SUBCASE("not the real Player: no donor") {
        CoopPuppet::SetNativeAllowed(0);
        in = p.Plan(kBase, std::string("Kokiri"), CoopPuppet::Vec3{10, 0, 10}, false, remotes, 1100);
        REQUIRE(in.targets.size() == 1);
        CHECK_FALSE(CoopNativePlayer::IsPlayerActor(in.targets[0].actor));
        CHECK(in.targets[0].donor.empty());
    }
    SUBCASE("its look refused: the plain copy, no donor") {
        CoopPuppet::NativeLookFailed(2, CoopPuppet::Planner::LookKey(remotes[0]));
        in = p.Plan(kBase, std::string("Kokiri"), CoopPuppet::Vec3{10, 0, 10}, false, remotes, 1100);
        REQUIRE(in.targets.size() == 1);
        CHECK_FALSE(CoopNativePlayer::IsPlayerActor(in.targets[0].actor));
        CHECK(in.targets[0].donor.empty());
        SUBCASE("a mismatch stays refused over a scene load") {
            in = p.Plan(kBase, std::string("Kakariko"), CoopPuppet::Vec3{10, 0, 10}, false, remotes, 1200);
            CHECK(CoopPuppet::NativeLookRefused(2, CoopPuppet::Planner::LookKey(remotes[0])));
        }
        SUBCASE("they leave (or a new session): ForgetNative, the real Player again") {
            CoopPuppet::ForgetNative(2);
            CHECK_FALSE(CoopPuppet::NativeLookRefused(2, CoopPuppet::Planner::LookKey(remotes[0])));
            in = p.Plan(kBase, std::string("Kokiri"), CoopPuppet::Vec3{10, 0, 10}, false, remotes, 1200);
            REQUIRE(in.targets.size() == 1);
            CHECK(CoopNativePlayer::IsPlayerActor(in.targets[0].actor));
        }
    }
    SUBCASE("a wait ran out (transient): the plain copy until our next scene load, then the real Player") {
        const std::uint64_t key = CoopPuppet::Planner::LookKey(remotes[0]);
        CoopPuppet::NativeLookFailed(2, key, true);
        CHECK(CoopPuppet::NativeLookRefused(2, key));
        in = p.Plan(kBase, std::string("Kokiri"), CoopPuppet::Vec3{10, 0, 10}, false, remotes, 1100);
        REQUIRE(in.targets.size() == 1);
        CHECK_FALSE(CoopNativePlayer::IsPlayerActor(in.targets[0].actor));
        CHECK(CoopPuppet::NativeLookRefused(2, key));   // (the same scene: still)
        in = p.Plan(kBase, std::string("Kakariko"), CoopPuppet::Vec3{10, 0, 10}, false, remotes, 1200);
        CHECK_FALSE(CoopPuppet::NativeLookRefused(2, key));
        SUBCASE("ForgetNative clears it too") {
            CoopPuppet::NativeLookFailed(2, key, true);
            CoopPuppet::ForgetNative(2);
            CHECK_FALSE(CoopPuppet::NativeLookRefused(2, key));
        }
    }
}

TEST_CASE("PlayerOf: a donor's slot number is its player's, any other number its own") {
    CHECK(CoopPuppet::PlayerOf(0) == 0);
    CHECK(CoopPuppet::PlayerOf(3) == 3);
    CHECK(CoopPuppet::PlayerOf(CoopPuppet::kDonorBase) == CoopPuppet::kDonorBase);
    CHECK(CoopPuppet::PlayerOf(CoopPuppet::kDonorBase + 1) == 1);
    CHECK(CoopPuppet::PlayerOf(CoopPuppet::kDonorBase + coop::protocol::kMaxPlayers) == coop::protocol::kMaxPlayers);
    CHECK(CoopPuppet::PlayerOf(CoopPuppet::kDonorBase + coop::protocol::kMaxPlayers + 1) ==
          CoopPuppet::kDonorBase + coop::protocol::kMaxPlayers + 1);
}

TEST_CASE("native look: the Director keeps the donor made and parked, and lets it go with its real Player") {
    NativeReset reset;
    Game g;
    g.guest.Map(kActor2, 0x400);
    g.guest.Map(kRequest2, 0x30);
    std::vector<std::string> log;
    Director d([&](const std::string& line) { log.push_back(line); });
    Target t = At(1, 3, 0, 0, CoopNativePlayer::RemoteActorFor(false));
    t.donor = "CoopPuppet_Child_Red";
    t.look_key = 77;
    d.SetInput(Wants({t}));
    std::vector<std::uint64_t> heaps;
    int creates = 0;
    std::uint64_t now = 100;
    for (; now < 2000 && creates < 2; now += 33) {
        for (const auto& c : FrameBlocks(d, g, now, heaps)) {
            if (c.function != kBase + addr::kCreate) continue;
            if (creates++ == 0) {
                g.Spawn(c.x[3]);
                g.guest.Set(kActor, kBase + addr::kActorVtable);
                GiveComponents(g);
            } else {
                SpawnSecond(g, c.x[3]);
            }
        }
    }
    REQUIRE(creates == 2);
    for (int i = 0; i < 4; ++i, now += 33) FrameBlocks(d, g, now, heaps);
    const auto slots = d.Slots();
    REQUIRE(slots.size() == 2);
    CHECK(slots[1].number == CoopPuppet::kDonorBase + 1);
    CHECK(slots[1].actor_name == "CoopPuppet_Child_Red");
    CHECK(slots[1].phase == Phase::live);
    CHECK((d.LiveMask() & ~(1u << 1)) == 0u);   // the donor is never a shown copy
    const auto looks = d.NativeLooks();
    REQUIRE(looks.size() == 1);
    CHECK(looks[0].number == 1);
    CHECK(looks[0].actor == kActor);
    CHECK(looks[0].donor == kActor2);
    CHECK(looks[0].cell == slots[0].block + block::kNativeLook);
    CHECK(looks[0].donor_name == "CoopPuppet_Child_Red");
    CHECK(looks[0].look_key == 77u);
    CHECK(looks[0].idle_handles == 0u);   // (their gear not known: nothing is idle)

    SUBCASE("a carried slot their player emptied is an idle handle, a worn one, or an empty sword slot, is not") {
        // (owner rc0130: the held slingshot stays put away on the real Player, the donor's fresh copy has none)
        t.gear[CoopPuppet::kGearHeld] = std::string();
        t.gear[CoopPuppet::kGearSubWeapon] = std::string("Weapon_DekuStick");
        t.gear[0] = std::string();
        d.SetInput(Wants({t}));
        FrameBlocks(d, g, now, heaps);
        const auto idle = d.NativeLooks();
        REQUIRE(idle.size() == 1);
        CHECK(idle[0].idle_handles == (1u << CoopPuppet::kGearSlots[CoopPuppet::kGearHeld]));
        CHECK(CoopPuppet::kGearSlots[CoopPuppet::kGearHeld] == 3);
    }

    SUBCASE("the donor (stand-in or hidden) wears its player's look: eyes, hair, the same player") {
        // (looks-native-0130 G1: the donor's own number kDonorBase + 1 has no look; it was dressed with "none" and
        // every action's stand-in showed the game's own eyes, hair and grip)
        coop::net::Client client{coop::net::ClientConfig{}};   // (never started: nothing sent)
        coop::net::Event look;
        look.kind = coop::net::EventKind::message;
        look.message = coop::protocol::PlayerLook{
            1, {{CoopCharColours::kLinkEyesPart, 0x2040C0u}, {CoopCharColours::kLinkHairPart, 0xC08020u}}};
        CoopLookShare::OnEvent(look, client);
        const auto views = d.DressTargets();
        coop::net::Event welcomed;
        welcomed.kind = coop::net::EventKind::welcomed;
        CoopLookShare::OnEvent(welcomed, client);   // (the shared looks cleared for the next test)
        REQUIRE(views.size() == 2);
        const auto own = std::find_if(views.begin(), views.end(), [](const auto& v) { return v.number == 1; });
        const auto donor = std::find_if(views.begin(), views.end(),
                                        [](const auto& v) { return v.number == CoopPuppet::kDonorBase + 1; });
        REQUIRE(own != views.end());
        REQUIRE(donor != views.end());
        CHECK(own->player == 1);
        CHECK(donor->player == 1);
        REQUIRE(own->eyes.has_value());
        CHECK(*own->eyes == 0x2040C0u);
        CHECK(donor->eyes == own->eyes);
        CHECK(donor->hair == own->hair);
        CHECK(donor->hair.has_value());
        CHECK(donor->custom == own->custom);
    }
    SUBCASE("the donor's actor changes (their colour): NativeLooks waits for the new one") {
        t.donor = "CoopPuppet_Child_Blue";
        d.SetInput(Wants({t}));
        FrameBlocks(d, g, now, heaps);
        const auto again = d.NativeLooks();
        REQUIRE(again.size() == 1);
        CHECK(again[0].donor == 0u);
        CHECK(again[0].donor_name == "CoopPuppet_Child_Blue");
    }
    SUBCASE("the plain copy again, another actor than the donor (their colour changed): the donor is deleted") {
        Target plain = At(1, 3, 0, 0, "CoopPuppet_Child_Blue");
        d.SetInput(Wants({plain}));
        int deletes = 0;
        for (std::uint64_t end = now + CoopPuppet::Director::kLeaveGraceMs + 500; now < end; now += 33) {
            deletes += Deletes(FrameBlocks(d, g, now, heaps), kActor2);
        }
        CHECK(deletes == 1);
        CHECK(d.NativeLooks().empty());
    }
}

// Row 11 animations (native-look-0121 3/n): the real Player only while they move; their puppet for the rest.
TEST_CASE("native looks (design-look-mismatch): a piece the game took off a real Player is worn again") {
    // Owner rc0130 (A 16767): our own held-item change emptied their real Player's held slot; the look compare
    // tells the handle (SetNativeUndressed) and the Director wears the piece again instead of dropping the player.
    NativeReset reset;
    g_native_fails.clear();
    CoopPuppet::SetNativeAllowed(0xffffu);
    CoopPuppet::SetNativeFail(&RecordNativeFail);
    Game g;
    std::vector<std::string> log;
    Director d([&](const std::string& line) { log.push_back(line); });
    Target t = At(1, 0, 0, 0, "Player_Child");
    MakeNativeLive(d, g, t, kBase + addr::kActorVtable, true);
    constexpr std::uint64_t kParts = 0x500000000;   // (GiveComponents' table)
    constexpr std::uint64_t kEu = 0x510000000;
    g.guest.Map(kEu, 0x3000);
    g.guest.Set(kParts + addr::kPartsEquipmentUser, kEu);
    for (std::uint32_t s = 0; s < 8; ++s) {
        g.guest.Set(kEu + addr::kEquipSlots + addr::kEquipSlotStride * s + addr::kEquipSlotId,
                    std::uint32_t{0xFFFFFFFF});
    }
    std::uint64_t now = 300;
    g.equip_result = 1;   // (the game wears it: the Director's worn name is set)
    t.gear[CoopPuppet::kGearHeld] = "Weapon_Range_SlingShot";
    d.SetInput(Wants({t}));
    int equips = 0;
    const auto run = [&](std::uint64_t until) {
        for (; now < until; now += 33) {
            for (const auto& c : Frame(d, g, now)) {
                equips += c.function == kBase + addr::kEquip && c.x[0] == kEu ? 1 : 0;
            }
        }
    };
    const auto said = [&] {
        int n = 0;
        for (const auto& line : log) n += line.find("its slot is empty (taken off by the game") != std::string::npos ? 1 : 0;
        return n;
    };
    run(now + 3000);
    REQUIRE(equips == 1);   // worn once; the slot stays empty in this fake, and nothing asks again by itself
    CHECK(said() == 0);
    // The look compare tells handle 3 (the held slot) differs: worn again, kRewearMs apart, kRewearTries at most.
    d.SetNativeUndressed(1, 1u << 3);
    run(now + 500);
    CHECK(equips == 2);
    run(now + 10000);
    CHECK(equips == 1 + Director::kRewearTries);
    CHECK(said() == Director::kRewearTries);
    // It matched again (bit 0), then our next item switch empties it again: tried anew (not a cap for the session).
    d.SetNativeUndressed(1, 0);
    run(now + 200);
    d.SetNativeUndressed(1, 1u << 3);
    run(now + 500);
    CHECK(equips == 2 + Director::kRewearTries);
    // A slot that holds a piece is not ours to wear again (the other side's difference).
    d.SetNativeUndressed(1, 0);
    run(now + 200);
    const std::uint64_t link = kEu + addr::kEquipSlots + addr::kEquipSlotStride * 3;
    g.guest.Set(link + addr::kEquipSlotId, std::uint32_t{0x30});
    g.guest.Set(link + addr::kEquipSlotHolder, kEu + 0x2800);
    g.guest.Set(kEu + 0x2800 + addr::kHolderActor, kEu + 0x2900);
    d.SetNativeUndressed(1, 1u << 3);
    const int before = equips;
    run(now + 3000);
    CHECK(equips == before);
    CHECK(d.Slots()[0].actor == kActor);   // never made again or dropped for it
    CHECK(g_native_fails.empty());
}

TEST_CASE("native moves: the real Player shows standing and moving, the puppet everything else") {
    using CoopPuppet::Planner;
    CoopPuppet::Remote r;
    r.number = 2;
    CHECK(Planner::NativeMoves(r));   // no animation known yet
    for (const char* name : {"Wait", "Walk", "Run"}) {
        r.anim = CoopPuppet::Anim{name};
        CHECK(Planner::NativeMoves(r));
    }
    // rc17 (native-pvp-0130): the Player's own stand/move commands from its AS command table (romfs
    // AS/Player_Child.root.asb): walking and running ("Move") are the real Player now, not the donor (row 376).
    for (const char* name : {"Move", "Turn", "Brake", "MoveIceEd", "WaitAgainst", "WaitUnbalanced", "WaitUnsteady"}) {
        r.anim = CoopPuppet::Anim{name};
        CHECK(Planner::NativeMoves(r));
    }
    // Everything else (buttons, idles, other states) is their puppet. MoveStart / MoveEd / MoveDash are pool names,
    // not commands: never sent, and never the real Player if they were.
    for (const char* name : {"SwordSwingA", "Roll", "DemoOcarina", "WaitShield", "Crawl", "Swim", "Climb", "HorseRide",
                             "Jump", "ItemBoomerang", "MoveStart", "MoveEd", "MoveDash", "Wait_Look", "Mov", "MoveX"}) {
        r.anim = CoopPuppet::Anim{name};
        CHECK_FALSE(Planner::NativeMoves(r));
    }
}

// Row 376 (owner, rc17: the other Link slid with no walk animation): a drawn look donor takes its player's pose
// copy, as their plain puppet does; a parked one none; every other slot its own number (0 stays 0).
TEST_CASE("pose copy: a drawn look donor takes its player's poses") {
    using CoopPuppet::kDonorBase;
    using CoopPuppet::PoseNumberOf;
    CHECK(PoseNumberOf(kDonorBase + 2, true) == 2);
    CHECK(PoseNumberOf(kDonorBase + 2, false) == 0);
    CHECK(PoseNumberOf(kDonorBase + coop::protocol::kMaxPlayers, true) == coop::protocol::kMaxPlayers);
    for (const bool drawn : {true, false}) {
        CHECK(PoseNumberOf(2, drawn) == 2);  // a plain puppet: as before, drawn or not
        CHECK(PoseNumberOf(16, drawn) == 16);
        CHECK(PoseNumberOf(0, drawn) == 0);
        CHECK(PoseNumberOf(kDonorBase, drawn) == kDonorBase);  // not a donor number
    }
}

TEST_CASE("native moves: the planner parks the real Player at once and shows it again after kNativeBackMs") {
    NativeReset reset;
    CoopPuppet::PlannerSettings s;
    s.native_player = true;
    CoopPuppet::Planner p(s);
    std::vector<CoopPuppet::Remote> remotes(1);
    remotes[0].number = 2;
    remotes[0].scene = "Kokiri";
    remotes[0].anim = CoopPuppet::Anim{"Run"};
    CoopPuppet::SetNativeAllowed(1u << 2);
    const std::string native = CoopNativePlayer::RemoteActorFor(false);
    const auto plan = [&](std::uint64_t now) {
        auto in = p.Plan(kBase, std::string("Kokiri"), CoopPuppet::Vec3{10, 0, 10}, false, remotes, now);
        REQUIRE(in.targets.size() == 1);
        // Always the same real Player (never deleted for an action) with its donor.
        CHECK(in.targets[0].actor == native);
        CHECK_FALSE(in.targets[0].donor.empty());
        return in.targets[0];
    };
    CHECK_FALSE(plan(1000).native_parked);   // first plan, moving: shown at once
    remotes[0].anim = CoopPuppet::Anim{"SwordSwingA"};
    CHECK(plan(1033).native_parked);         // the swing: parked, their puppet shows it, at once
    remotes[0].anim = CoopPuppet::Anim{"Wait"};
    CHECK(plan(1066).native_parked);         // still held
    CHECK(plan(1066 + CoopPuppet::Planner::kNativeBackMs - 1).native_parked);
    remotes[0].anim = CoopPuppet::Anim{"Roll"};    // another action within the hold: starts again
    CHECK(plan(1300).native_parked);
    remotes[0].anim = CoopPuppet::Anim{"Walk"};
    CHECK(plan(1400).native_parked);
    CHECK_FALSE(plan(1400 + CoopPuppet::Planner::kNativeBackMs).native_parked);
}

// Row 312 (lift-child-312, rc17f hand-shots-0121-6 p4/lift2-before-A): a young player standing next to our Link was
// their real Player, which has no Lift prompt and is never lifted: A did nothing. With lifting on (a connected
// session) and a pack that lifts, a young player within reach is shown by their donor (the young puppet with Lift);
// out of reach, the real Player again after kNativeBackMs. An adult never; lifting off or a pack without it: never.
TEST_CASE("native moves: a young player near our Link is shown by their liftable donor (row 312)") {
    NativeReset reset;
    using CoopPuppet::Planner;
    CoopPuppet::Remote r;
    r.number = 2;
    r.young = true;
    r.position = {1.0f, 0.0f, 0.5f};
    const std::optional<CoopPuppet::Vec3> ours = CoopPuppet::Vec3{0.0f, 0.0f, 0.0f};
    CHECK(Planner::LiftNear(false, true, r, ours));            // 1.1 m: near
    CHECK_FALSE(Planner::LiftNear(false, false, r, ours));     // lifting off (not connected, no lifting pack)
    CHECK_FALSE(Planner::LiftNear(false, true, r, std::nullopt));  // our Link not read
    CoopPuppet::Remote adult = r;
    adult.young = false;
    CHECK_FALSE(Planner::LiftNear(false, true, adult, ours));  // adults are never lifted (owner rule 11-19)
    r.position = {2.3f, 0.0f, 0.0f};
    CHECK_FALSE(Planner::LiftNear(false, true, r, ours));      // 2.3 m coming in: not yet
    CHECK(Planner::LiftNear(true, true, r, ours));             // 2.3 m going out: still near (no flicker)
    r.position = {2.7f, 0.0f, 0.0f};
    CHECK_FALSE(Planner::LiftNear(true, true, r, ours));       // past kLiftLeaveM: gone
    r.position = {0.5f, 2.0f, 0.0f};
    CHECK_FALSE(Planner::LiftNear(false, true, r, ours));      // another floor

    CoopPuppet::PlannerSettings s;
    s.native_player = true;
    s.no_lift_actors = {"CoopPuppet_Child_NoLift"};   // the pack lifts
    Planner p(s);
    std::vector<CoopPuppet::Remote> remotes(1);
    remotes[0].number = 2;
    remotes[0].young = true;
    remotes[0].scene = "Kokiri";
    remotes[0].anim = CoopPuppet::Anim{"Wait"};
    remotes[0].position = {10.0f, 0.0f, 10.0f};
    CoopPuppet::SetNativeAllowed(1u << 2);
    const std::string native = CoopNativePlayer::RemoteActorFor(false);
    const auto plan = [&](std::uint64_t now, float at) {
        auto in = p.Plan(kBase, std::string("Kokiri"), CoopPuppet::Vec3{at, 0, 10}, false, remotes, now);
        REQUIRE(in.targets.size() == 1);
        CHECK(in.targets[0].actor == native);   // the real Player is kept (never deleted for this)
        CHECK_FALSE(in.targets[0].donor.empty());
        return in.targets[0];
    };
    CHECK_FALSE(plan(1000, 20.0f).native_parked);   // not connected (no WatchGamePlaces): the real Player
    CHECK_FALSE(plan(1033, 10.9f).native_parked);
    CoopPuppet::WatchGamePlaces(true);
    CHECK_FALSE(plan(1066, 20.0f).native_parked);   // connected, far: the real Player
    CHECK(plan(1100, 10.9f).native_parked);         // 0.9 m (the rc17f shot): their donor, with Lift
    CHECK(plan(1133, 12.3f).native_parked);         // 2.3 m going out: still the donor
    CHECK(plan(1166, 20.0f).native_parked);         // out of reach: back after kNativeBackMs ...
    CHECK_FALSE(plan(1166 + Planner::kNativeBackMs, 20.0f).native_parked);
    remotes[0].young = false;                       // an adult next to us: the real Player
    CHECK_FALSE(plan(2000, 10.9f).native_parked);
    // Rows 435/436: a young player next to us that holds a thing (their sample is in the carry) is their real Player
    // for the hold (its own Lifter holds our copy of the thing); their donor again once the carry is over.
    remotes[0].young = true;
    CHECK(plan(2033, 10.9f).native_parked);
    remotes[0].anim = CoopPuppet::Anim{"LiftReady"};
    CHECK_FALSE(plan(2066, 10.9f).native_parked);
    remotes[0].anim = CoopPuppet::Anim{"Wait"};
    CHECK(plan(2100, 10.9f).native_parked);
    // The player carrying OUR Link. Seat ride off (the default, the kill switch): their real Player (row 419: its
    // Lifter holds our Link). Seat ride on: their copy for the whole carry (our real Link rides the seat on it),
    // whatever their sample plays; near or far.
    CoopPuppet::SetCarrySeat(std::nullopt);
    CoopPuppet::SetOurCarrier(2);
    remotes[0].anim = CoopPuppet::Anim{"LiftReady"};
    CHECK_FALSE(plan(2110, 10.9f).native_parked);
    remotes[0].anim = CoopPuppet::Anim{"Wait"};
    CHECK_FALSE(plan(2120, 10.9f).native_parked);
    CoopPuppet::SetCarrySeat(0);
    remotes[0].anim = CoopPuppet::Anim{"LiftReady"};
    CHECK(plan(2133, 10.9f).native_parked);
    CHECK(plan(2166, 20.0f).native_parked);
    CoopPuppet::SetCarrySeat(std::nullopt);
    CoopPuppet::SetOurCarrier(0);
    remotes[0].anim = CoopPuppet::Anim{"Wait"};
    CHECK(plan(2200, 10.9f).native_parked);
    remotes[0].young = false;

    CoopPuppet::Planner no_lift([] {
        CoopPuppet::PlannerSettings n;
        n.native_player = true;   // a pack without lifting (no no-lift twins): never handed over
        return n;
    }());
    remotes[0].young = true;
    auto in = no_lift.Plan(kBase, std::string("Kokiri"), CoopPuppet::Vec3{10.9f, 0, 10}, false, remotes, 3000);
    REQUIRE(in.targets.size() == 1);
    CHECK_FALSE(in.targets[0].native_parked);
}

// Row 431 (owner rc0130 7c3cbe93f: "puppet poses/animations only sync once I get really close"): the real Player
// shows no bones of its player, their look donor takes them all, and the donor stood in only inside the 2 m lift ring.
// While a player's body poses come, their donor is the body shown at any distance; the real Player stays kept, parked,
// and is shown only while it holds (an object, our Link) or when no pose comes.
TEST_CASE("native moves: a player whose poses come is shown by their look donor at any distance (row 431)") {
    NativeReset reset;
    using CoopPuppet::Planner;
    CoopPuppet::PlannerSettings s;
    s.native_player = true;
    Planner p(s);
    std::vector<CoopPuppet::Remote> remotes(1);
    remotes[0].number = 2;
    remotes[0].young = true;
    remotes[0].scene = "Kokiri";
    remotes[0].anim = CoopPuppet::Anim{"Move"};
    remotes[0].position = {10.0f, 0.0f, 10.0f};
    CoopPuppet::SetNativeAllowed(1u << 2);
    const std::string native = CoopNativePlayer::RemoteActorFor(false);
    const auto plan = [&](std::uint64_t now) {
        auto in = p.Plan(kBase, std::string("Kokiri"), CoopPuppet::Vec3{60.0f, 0, 10}, false, remotes, now);  // 50 m
        REQUIRE(in.targets.size() == 1);
        CHECK(in.targets[0].actor == native);   // the real Player is kept (never deleted for this)
        CHECK_FALSE(in.targets[0].donor.empty());
        return in.targets[0];
    };
    const auto pose = [](std::uint8_t number, std::uint64_t now) {
        coop::protocol::PlayerPose m;
        m.player_number = number;
        m.skeleton = CoopPose::SkeletonId(120, "Player_Child");
        CoopPose::Receive(m, now);
    };
    CHECK_FALSE(CoopPose::Comes(2, 100'000));
    CHECK_FALSE(plan(100'000).native_parked);        // no pose comes: their real Player, as before
    pose(3, 100'010);                                // another player's
    CHECK_FALSE(plan(100'020).native_parked);
    pose(2, 100'030);
    CHECK(CoopPose::Comes(2, 100'040));
    CHECK(plan(100'040).native_parked);              // theirs come: their donor, 50 m away, walking
    remotes[0].anim = CoopPuppet::Anim{"Wait"};
    pose(2, 100'500);
    CHECK(plan(100'520).native_parked);              // and standing
    // While they hold a thing their real Player is the body (rows 435/436: its Lifter holds our copy of it).
    remotes[0].anim = CoopPuppet::Anim{"LiftReady"};
    pose(2, 100'600);
    CHECK_FALSE(plan(100'620).native_parked);
    remotes[0].anim = CoopPuppet::Anim{"Wait"};
    pose(2, 100'700);
    CHECK(plan(100'720).native_parked);
    // The player carrying our Link too (row 419, seat ride off). (SetOurCarrier counts only in a connected session:
    // WatchGamePlaces; this pack has no lifting, so there is no lift ring here.)
    CoopPuppet::WatchGamePlaces(true);
    CoopPuppet::SetCarrySeat(std::nullopt);
    CoopPuppet::SetOurCarrier(2);
    CHECK_FALSE(plan(100'740).native_parked);
    CoopPuppet::SetOurCarrier(0);
    CHECK(plan(100'760).native_parked);
    // Their poses stop (an older build, a lost stream): the real Player again once they have moved for kNativeBackMs.
    remotes[0].anim = CoopPuppet::Anim{"Move"};
    const std::uint64_t late = 100'700 + CoopPose::kFreshMs + 100;
    CHECK_FALSE(CoopPose::Comes(2, late));
    CHECK(plan(late).native_parked);
    CHECK_FALSE(plan(late + Planner::kNativeBackMs).native_parked);
    // A pose from another time (a leaked track) never counts.
    CHECK_FALSE(CoopPose::Comes(2, 1000));
}

// rc4 tour (the Kakariko gate): a hold, our cutscene or a ride only parks the real Player (their donor stands in);
// it is never swapped for another actor (a delete and a create every short event, ~20 a session).
TEST_CASE("native moves: a hold, our cutscene or a ride keeps the real Player, parked") {
    NativeReset reset;
    CoopPuppet::PlannerSettings s;
    s.native_player = true;
    CoopPuppet::Planner p(s);
    std::vector<CoopPuppet::Remote> remotes(1);
    remotes[0].number = 2;
    remotes[0].scene = "Kokiri";
    remotes[0].anim = CoopPuppet::Anim{"Run"};
    CoopPuppet::SetNativeAllowed(1u << 2);
    const std::string native = CoopNativePlayer::RemoteActorFor(false);
    const auto plan = [&](std::uint64_t now, bool our_event) {
        auto in = p.Plan(kBase, std::string("Kokiri"), CoopPuppet::Vec3{10, 0, 10}, our_event, remotes, now);
        REQUIRE(in.targets.size() == 1);
        CHECK(in.targets[0].actor == native);
        CHECK_FALSE(in.targets[0].donor.empty());
        return in.targets[0];
    };
    CHECK_FALSE(plan(1000, false).native_parked);
    const auto held = plan(1033, true);  // our cutscene: hidden, kept
    CHECK(held.native_parked);
    CHECK(held.show == CoopPuppet::Show::hide);
    CHECK(plan(1066, false).native_parked);  // the event ended: back after kNativeBackMs, as after an action
    CHECK_FALSE(plan(1066 + CoopPuppet::Planner::kNativeBackMs, false).native_parked);
    CHECK(CoopPuppet::Planner::NativeKept(remotes[0]));
    CHECK_FALSE(CoopPuppet::Planner::NativeShows(remotes[0], CoopPuppet::Show::hold, nullptr));
    CHECK(CoopPuppet::Planner::NativeKept(remotes[0]));  // (a hold or a ride: shown by the donor, the real Player kept)
    CoopPuppet::SetNativeAllowed(0);
    CHECK_FALSE(CoopPuppet::Planner::NativeKept(remotes[0]));  // a real change (not allowed): the plain copy
}

// rc17 (native-pvp-0130, review-c123-34): with PvP on, the body hit and locked on to is the one SHOWN. The real
// Player's PvP twin while it is shown; its _Pvp look donor while the twin is parked (a swing, a roll, the shield ...).
// Before, the native branch never gave LivePvpActor anything, and the donor was the plain puppet (no Tgt sensor).
TEST_CASE("native PvP: LivePvpActor is the shown body, the _Pvp donor while the twin is parked, the twin while shown") {
    NativeReset reset;
    Game g;
    g.guest.Map(kActor2, 0x400);
    g.guest.Map(kRequest2, 0x30);
    Director d;
    Target t = At(1, 3, 0, 0, "CoopNative_Child_Pvp");
    t.donor = "CoopPuppet_Child_Red_Pvp";
    d.SetInput(Wants({t}));
    std::vector<std::uint64_t> heaps;
    int creates = 0;
    std::uint64_t now = 100;
    for (; now < 2000 && creates < 2; now += 33) {
        for (const auto& c : FrameBlocks(d, g, now, heaps)) {
            if (c.function != kBase + addr::kCreate) continue;
            if (creates++ == 0) {
                g.Spawn(c.x[3]);
                g.guest.Set(kActor, kBase + addr::kActorVtable);
                GiveComponents(g);
            } else {
                SpawnSecond(g, c.x[3]);
            }
        }
    }
    REQUIRE(creates == 2);
    const auto actor_of = [&d](std::uint8_t number) {
        for (const auto& s : d.Slots()) {
            if (s.number == number) return s.actor;
        }
        return std::uint64_t{0};
    };
    for (int i = 0; i < 4; ++i, now += 33) FrameBlocks(d, g, now, heaps);
    const std::uint64_t twin = actor_of(1), donor = actor_of(CoopPuppet::kDonorBase + 1);
    REQUIRE(twin != 0);
    REQUIRE(donor != 0);
    REQUIRE(twin != donor);
    // Not dressed yet: the twin is parked, the _Pvp donor stands in (drawn): it is the one hit.
    FrameBlocks(d, g, now += 33, heaps);
    CHECK(d.LivePvpActor(1) == donor);
    CHECK(d.LivePvpParkedActor(1) == twin);   // (kept shielded for the swap)
    // Dressed: the twin is shown, the donor parked: the twin is hit.
    d.SetNativeDressed(1, twin);
    for (int i = 0; i < 3; ++i, now += 33) FrameBlocks(d, g, now, heaps);
    CHECK(d.LivePvpActor(1) == twin);
    CHECK(d.LivePvpParkedActor(1) == donor);
    // A sword swing: the twin parks, the donor stands in, the same frame.
    Target swing = t;
    swing.native_parked = true;
    swing.anim = CoopPuppet::Anim{"SwordSwingA"};
    d.SetInput(Wants({swing}));
    FrameBlocks(d, g, now += 33, heaps);
    CHECK(d.LivePvpActor(1) == donor);
    CHECK(d.LivePvpParkedActor(1) == twin);
    d.SetInput(Wants({t}));
    // Row 381: back on their place this frame, still settling (not drawn): the drawn _Pvp donor is the one hit.
    FrameBlocks(d, g, now += 33, heaps);
    CHECK(d.LivePvpActor(1) == donor);
    // Drawn from the next frame (its own command is not read here: no settle beyond that frame).
    FrameBlocks(d, g, now += 33, heaps);
    CHECK(d.LivePvpActor(1) == twin);
    CHECK(d.LivePvpActor(CoopPuppet::kDonorBase + 1) == 0);   // (never a number of its own)
}
// design-form-damage D3 step 1: a formed player's Foe (CoopFormFoe_<X>, SetFormFoes) is their shown hit body and their
// lock-on target; their hidden plain _Pvp puppet is no target and goes to the parked bodies (CopyLives keeps holding
// it, the lock-on lets go of it). Design-forms-pvp-hit P1's unseen hurt body is gone: hidden as every other body.
TEST_CASE("form damage D3: a formed player's Foe is their hit body and lock-on target, their _Pvp puppet parked") {
    NativeReset reset;
    Game g;
    Director d;
    const Target t = At(1, 3, 0, 0, "CoopPuppet_Child_Red_Pvp");
    d.SetInput(Wants({t}));
    std::vector<std::uint64_t> heaps;
    bool made = false;
    std::uint64_t now = 100;
    for (; now < 2000 && !made; now += 33) {
        for (const auto& c : FrameBlocks(d, g, now, heaps)) {
            if (c.function != kBase + addr::kCreate || made) continue;
            made = true;
            g.Spawn(c.x[3]);
            g.guest.Set(kActor, kBase + addr::kActorVtable);
            GiveComponents(g);
        }
    }
    REQUIRE(made);
    for (int i = 0; i < 4; ++i, now += 33) FrameBlocks(d, g, now, heaps);
    g.guest.Set(kActor + CoopCharColours::kActorFlags, std::uint32_t{0x810000u});
    const auto bits = [&g]() {
        return g.guest.Get<std::uint32_t>(kActor + CoopCharColours::kActorFlags) & Director::kNativeHideBits;
    };
    const auto slot = [&d]() {
        for (const auto& s : d.Slots()) {
            if (s.number == 1) return s;
        }
        return Director::SlotView{};
    };
    REQUIRE(d.LivePvpActor(1) == kActor);
    REQUIRE(d.LivePvpAimActor(1) == kActor);
    constexpr std::uint64_t kFoe = 0x7700001000ull;
    std::array<std::uint64_t, coop::protocol::kMaxPlayers + 1> foes{};
    foes[1] = kFoe;

    auto in = Wants({t});
    CoopPuppet::HideFormed(in, {1});
    d.SetInput(in);
    d.SetFormFoes(foes);
    for (int i = 0; i < 2; ++i, now += 33) FrameBlocks(d, g, now, heaps);
    CHECK(d.LivePvpActor(1) == kFoe);         // hits read on it, replays and stuns go to it
    CHECK(d.LivePvpAimActor(1) == kFoe);      // ZL takes the enemy body
    const auto parked = d.LivePvpParkedActors(1);
    CHECK(std::find(parked.begin(), parked.end(), kActor) != parked.end());  // held, no target
    CHECK((d.LiveMask() & (1u << 1)) == 0u);  // no shown copy of their Link
    CHECK(slot().seen == CoopPuppet::Show::hide);

    // PvP off for them (no Foe): their puppet hidden, no target, no Foe named.
    d.SetFormFoes({});
    for (int i = 0; i < 2; ++i, now += 33) FrameBlocks(d, g, now, heaps);
    CHECK(d.LivePvpActor(1) != kFoe);
    CHECK(d.LivePvpAimActor(1) == 0u);

    // The form ends: drawn again, their puppet the target again.
    d.SetInput(Wants({t}));
    for (int i = 0; i < 2; ++i, now += 33) FrameBlocks(d, g, now, heaps);
    CHECK(bits() == Director::kNativeHideBits);
    CHECK((d.LiveMask() & (1u << 1)) != 0u);
    CHECK(d.LivePvpActor(1) == kActor);
    CHECK(d.LivePvpAimActor(1) == kActor);
    CHECK(slot().seen == CoopPuppet::Show::show);
}

TEST_CASE("form damage D3: FoeBodies::Apply swaps the shown body for the Foe only while there is one") {
    std::uint64_t shown = 0x10, parked = 0, aim = 0x10;
    CHECK(CoopPuppet::FoeBodies::Apply(0, shown, parked, aim).parked == 0u);
    CHECK(shown == 0x10u);
    CHECK(aim == 0x10u);
    const auto swap = CoopPuppet::FoeBodies::Apply(0x99, shown, parked, aim);
    CHECK(swap.parked == 0x10u);
    CHECK(shown == 0x99u);
    CHECK(aim == 0x99u);
    CHECK(parked == 0x10u);
    std::uint64_t parked_twin = 0x20;  // a parked twin keeps LivePvpParkedActor; the old body still goes in the list
    shown = 0x10;
    CHECK(CoopPuppet::FoeBodies::Apply(0x99, shown, parked_twin, aim).parked == 0x10u);
    CHECK(parked_twin == 0x20u);
    shown = 0x99;  // already the Foe: nothing parked
    CHECK(CoopPuppet::FoeBodies::Apply(0x99, shown, parked, aim).parked == 0u);
}

// Row 433 (owner rc13, C4): targeting a player, the camera zoomed far out for a second. A lift's fresh spare (row 408,
// numbered kFreshBase + the copy's number, hidden 500 m under until swapped in) and the lifted copy parked there
// before its delete (row 423) were in no _Pvp list (PlayerOf leaves kFreshBase + n as is), so the lock-on switch
// never took them out and a lock on the lifted copy followed it 500 m away. Every parked body is now listed.
TEST_CASE("native PvP: row 433: a lift's hidden spare is one of its player's parked _Pvp bodies (lock-on switch)") {
    NativeReset reset;
    Game g;
    Director d;
    const std::string pvp = "CoopPuppet_Child_Red_Pvp";
    Target shown = At(1, 3, 0, 0, pvp);
    Target spare = At(static_cast<std::uint8_t>(CoopPuppet::kFreshBase + 1), 3, 0, 0, pvp);
    spare.show = CoopPuppet::Show::hide;
    d.SetInput(Wants({shown, spare}));
    std::vector<std::uint64_t> heaps;
    int creates = 0;
    std::uint64_t now = 100;
    for (; now < 2000 && creates < 2; now += 33) {
        for (const auto& c : FrameBlocks(d, g, now, heaps)) {
            if (c.function != kBase + addr::kCreate) continue;
            if (creates++ == 0) {
                g.Spawn(c.x[3]);
                g.guest.Set(kActor, kBase + addr::kActorVtable);
                GiveComponents(g);
            } else {
                SpawnSecond(g, c.x[3]);
            }
        }
    }
    REQUIRE(creates == 2);
    for (int i = 0; i < 4; ++i, now += 33) FrameBlocks(d, g, now, heaps);
    std::uint64_t shown_actor = 0, spare_actor = 0;
    for (const auto& s : d.Slots()) {
        if (s.number == 1) shown_actor = s.actor;
        if (s.number == CoopPuppet::kFreshBase + 1) spare_actor = s.actor;
    }
    REQUIRE(shown_actor != 0);
    REQUIRE(spare_actor != 0);
    REQUIRE(shown_actor != spare_actor);
    CHECK(d.LivePvpActor(1) == shown_actor);
    CHECK(d.LivePvpAimActor(1) == shown_actor);
    const auto parked = d.LivePvpParkedActors(1);
    CHECK(std::count(parked.begin(), parked.end(), spare_actor) == 1);  // RED before row 433: in no list
    CHECK(std::count(parked.begin(), parked.end(), shown_actor) == 0);
    CHECK(d.LivePvpParkedActor(1) == 0);  // (the one-body list is as before: a spare never takes its place)
    for (std::uint8_t n = 2; n <= coop::protocol::kMaxPlayers; ++n) {
        CHECK(d.LivePvpParkedActors(n) == std::array<std::uint64_t, Director::kPvpParkedMax>{});
    }
}

TEST_CASE("native PvP: the look donor gets the same twins as the copy (its _Pvp puppet, the carry twin)") {
    NativeReset reset;
    CoopPuppet::PlannerSettings s;
    s.native_player = true;
    s.tunics = true;
    std::vector<CoopPuppet::Remote> remotes(1);
    remotes[0].number = 2;
    remotes[0].scene = "Kokiri";
    remotes[0].color = 0xff0000u;
    CoopPuppet::SetNativeAllowed(1u << 2);
    CoopPuppet::SetNativePvpCopies(true);
    const std::string plain = CoopPuppet::Planner(s).ActorFor(false, 0xff0000u, 0, std::nullopt, false);
    SUBCASE("PvP off: the plain donor") {
        CoopPuppet::Planner p(s);
        const auto in = p.Plan(kBase, std::string("Kokiri"), CoopPuppet::Vec3{10, 0, 10}, false, remotes, 1000);
        REQUIRE(in.targets.size() == 1);
        CHECK(in.targets[0].actor == "CoopNative_Child");
        CHECK(in.targets[0].donor == plain);
    }
    SUBCASE("PvP on: the twin and the _Pvp donor") {
        CoopPuppet::SetPvpCopies(1u << 2);
        CoopPuppet::Planner p(s);
        const auto in = p.Plan(kBase, std::string("Kokiri"), CoopPuppet::Vec3{10, 0, 10}, false, remotes, 1000);
        REQUIRE(in.targets.size() == 1);
        CHECK(in.targets[0].actor == "CoopNative_Child_Pvp");
        CHECK(in.targets[0].donor == CoopPvpNative::PvpActor(plain));
    }
    SUBCASE("PvP on, a pack with carry twins: the donor is the carry twin of its _Pvp copy, as their puppet") {
        CoopPuppet::SetPvpCopies(1u << 2);
        s.carry_actors = {CoopPuppet::CarryActor(CoopPvpNative::PvpActor(plain))};
        CoopPuppet::Planner p(s);
        const auto in = p.Plan(kBase, std::string("Kokiri"), CoopPuppet::Vec3{10, 0, 10}, false, remotes, 1000);
        REQUIRE(in.targets.size() == 1);
        CHECK(in.targets[0].actor == "CoopNative_Child_Pvp");   // (no carry twin of a real Player)
        CHECK(in.targets[0].donor == CoopPuppet::CarryActor(CoopPvpNative::PvpActor(plain)));
        CHECK(CoopPvpNative::IsPvpActor(in.targets[0].donor));
    }
}

// B #187 audit B3: the gravity call goes only to a function in main's text, through a vtable in main's data.
TEST_CASE("native moves: a parked real Player's gravity call is never made through a pointer outside main") {
    NativeReset reset;
    Game g;
    g.guest.Map(kActor2, 0x400);
    g.guest.Map(kRequest2, 0x30);
    std::vector<std::string> log;
    Director d([&](const std::string& line) { log.push_back(line); });
    Target t = At(1, 3, 0, 0, CoopNativePlayer::RemoteActorFor(false));
    t.donor = "CoopPuppet_Child_Red";
    t.native_parked = true;
    d.SetInput(Wants({t}));
    std::vector<std::uint64_t> heaps;
    int creates = 0;
    std::uint64_t now = 100;
    for (; now < 2000 && creates < 2; now += 33) {
        for (const auto& c : FrameBlocks(d, g, now, heaps)) {
            if (c.function != kBase + addr::kCreate) continue;
            if (creates++ == 0) {
                g.Spawn(c.x[3]);
                g.guest.Set(kActor, kBase + addr::kActorVtable);
                GiveComponents(g);
            } else {
                SpawnSecond(g, c.x[3]);
            }
        }
    }
    REQUIRE(creates == 2);
    constexpr std::uint64_t kCct = 0x600000000, kPhysics = 0x79000;
    std::uint64_t vtable = kBase + 0x4900000;     // main's data
    std::uint64_t function = kBase + 0x1234560;   // main's text
    SUBCASE("the function in rodata") { function = kBase + addr::kMainTextEnd + 0x100; }
    SUBCASE("the function past main") { function = kBase + addr::kMainEnd + 0x100; }
    SUBCASE("the function under main") { function = kBase - 0x1000; }
    SUBCASE("the function not aligned") { function = kBase + 0x1234562; }
    SUBCASE("the vtable on the heap") { vtable = 0x600001000; }
    SUBCASE("the vtable in text") { vtable = kBase + 0x100000; }
    g.guest.Map(kCct, 0x400);
    g.guest.Map(kPhysics, 0x100);
    g.guest.Map(vtable, 0x400);
    g.guest.Set(kPhysics + 0x20, kCct + 0x280);
    g.guest.Set(kCct + 0x280 + 0x10, kCct + 0x300);
    g.guest.Set(kCct + 0x300 + 8, kCct);
    g.guest.Set(kCct, vtable);
    g.guest.Set(vtable + 0x1f0, function);
    int gravity_calls = 0;
    for (int i = 0; i < 10; ++i, now += 33) {
        for (const auto& c : FrameBlocks(d, g, now, heaps)) gravity_calls += c.function == function;
    }
    CHECK(gravity_calls == 0);
    CHECK(std::count_if(log.begin(), log.end(), [](const std::string& l) {
              return l.find("is not main's data / text: not called") != std::string::npos;
          }) == 1);   // said once
    for (const auto& s : d.Slots()) {
        if (s.number == 1) CHECK(s.parked);   // still parked (by the re-pose)
    }
}

// review-c123-27 on df80c980e: the real Player was deleted on each action and made again after it (churn, and each
// new one shown before it wore their look). Now it is made once and only parked/shown.
TEST_CASE("native moves: the real Player is kept and parked while their puppet shows, no create or delete over many swaps") {
    NativeReset reset;
    Game g;
    g.guest.Map(kActor2, 0x400);
    g.guest.Map(kRequest2, 0x30);
    std::vector<std::string> log;
    Director d([&](const std::string& line) { log.push_back(line); });
    Target t = At(1, 3, 0, 0, CoopNativePlayer::RemoteActorFor(false));
    t.donor = "CoopPuppet_Child_Red";
    d.SetInput(Wants({t}));
    std::vector<std::uint64_t> heaps;
    int creates = 0;
    std::uint64_t now = 100;
    for (; now < 2000 && creates < 2; now += 33) {
        for (const auto& c : FrameBlocks(d, g, now, heaps)) {
            if (c.function != kBase + addr::kCreate) continue;
            if (creates++ == 0) {
                g.Spawn(c.x[3]);
                g.guest.Set(kActor, kBase + addr::kActorVtable);
                GiveComponents(g);
            } else {
                SpawnSecond(g, c.x[3]);
            }
        }
    }
    REQUIRE(creates == 2);
    // Its character controller, as the game's OneShotPhysicsCctSetGravityScale finds it (NativeGravity).
    constexpr std::uint64_t kCct = 0x600000000, kCctVtable = kBase + 0x4900000, kGravityFn = kBase + 0x1234560;
    g.guest.Map(kCct, 0x400);
    g.guest.Map(kCctVtable, 0x400);   // (in main's data; the call in main's text: NativeGravity checks both)
    constexpr std::uint64_t kPhysics = 0x79000;          // (GiveComponents: [[actor + 0x270] + 0x50])
    g.guest.Map(kPhysics, 0x100);
    g.guest.Set(kPhysics + 0x20, kCct + 0x280);         // inner
    g.guest.Set(kCct + 0x280 + 0x10, kCct + 0x300);     // holder
    g.guest.Set(kCct + 0x300 + 8, kCct);                // the cct
    g.guest.Set(kActor + 0x4AC, std::uint32_t{0x00810001u});   // row 353: drawn (model-visible + shown bits)
    // Row 353: its GameModelController ([[actor + 0x270] + 0x260]) with the shadow alpha the game gave it.
    constexpr std::uint64_t kController = 0x7a000;
    g.guest.Map(kController, 0x200);
    g.guest.Set(std::uint64_t{0x500000000} + Director::kModelController, kController);   // (GiveComponents' table)
    g.guest.Set(kController + Director::kShadowAlpha, 0.75f);
    g.guest.Set(kController + Director::kModelDirty, std::uint32_t{0x1u});
    g.guest.Set(kCct, kCctVtable);
    g.guest.Set(kCctVtable + 0x1f0, kGravityFn);
    // sweep-fix-a A2: its SetLinearVelocity (slot 0x78, the proven function): speed 0 once a park and a put-back.
    constexpr std::uint64_t kVelocityFn = kBase + CoopLiftPlayer::thrown_velocity::kSetLinearVelocity;
    g.guest.Set(kCctVtable + CoopLiftPlayer::thrown_velocity::kSlotSetLinearVelocity, kVelocityFn);
    std::vector<float> gravity;   // every scale given, in order
    int stills = 0;
    const auto take = [&](const std::vector<Call>& calls) {
        for (const auto& c : calls) {
            if (c.function == kVelocityFn) {
                ++stills;
                CHECK(c.x[0] == kCct);
                std::array<float, 3> v{1, 1, 1};
                CHECK(g.guest.Read(c.x[1], v.data(), sizeof v));
                CHECK((v == std::array<float, 3>{0, 0, 0}));
            }
            if (c.function != kGravityFn) continue;
            CHECK(c.x[0] == kCct);
            gravity.push_back(c.s0);
        }
    };
    for (int i = 0; i < 4; ++i, now += 33) take(FrameBlocks(d, g, now, heaps));   // (both live)
    const auto player = [&d]() {
        for (const auto& s : d.Slots()) {
            if (s.number == 1) return s;
        }
        FAIL("no slot of player 1");
        return Director::SlotView{};
    };
    // Not wearing their look yet: never shown; their donor stands in, drawn (player 1's shown copy).
    for (int i = 0; i < 6; ++i, now += 33) {
        take(FrameBlocks(d, g, now, heaps));
        CHECK(player().parked);
        CHECK(d.LiveMask() == (1u << 1));
    }
    float y = 0;
    REQUIRE(g.guest.Read(kActor + addr::kActorPosition + 4, &y, 4));
    CHECK(y > Director::kNativeParkLift - 1.0f);   // row 353: parked ABOVE their place (under it: a void-out)
    std::uint32_t flags = 0;   // row 353: parked: not drawn (ExecuteModelSetVisible's bit and the shown bit off)
    REQUIRE(g.guest.Read(kActor + 0x4AC, &flags, 4));
    CHECK(flags == 0x00000001u);
    float shadow = -1.0f;   // and no shadow: alpha 0, the setter's dirty bit given (the game's 0x1 kept)
    std::uint32_t dirty = 0;
    REQUIRE(g.guest.Read(kController + Director::kShadowAlpha, &shadow, 4));
    REQUIRE(g.guest.Read(kController + Director::kModelDirty, &dirty, 4));
    CHECK(shadow == 0.0f);
    CHECK(dirty == (0x1u | Director::kShadowDirty));
    g.guest.Set(kController + Director::kModelDirty, std::uint32_t{0x1u});   // (the game took it)
    d.SetNativeDressed(1, kActor2);          // (another actor's word: not this real Player's)
    take(FrameBlocks(d, g, now += 33, heaps));
    CHECK(player().parked);
    CHECK((gravity == std::vector<float>{0.0f}));   // parked: no gravity, once (it does not fall under the floor)
    CHECK(stills == 1);                             // and its speed 0, once (A2: the teleport keeps a speed)
    // It moved anyway (the game's own scale back on it): put back, and gravity 0 given again, once.
    g.guest.Set(kActor + addr::kActorPosition + 4, 0.0f);
    take(FrameBlocks(d, g, now += 33, heaps));
    take(FrameBlocks(d, g, now += 33, heaps));
    CHECK((gravity == std::vector<float>{0.0f, 0.0f}));
    CHECK(stills == 2);   // (A2: the put-back clears its speed again)
    CHECK(std::count_if(log.begin(), log.end(), [](const std::string& l) {
              return l.find("parked real Player moved off its spot") != std::string::npos;
          }) == 1);
    d.SetNativeDressed(1, kActor);           // dressed: shown, the donor hidden again
    take(FrameBlocks(d, g, now += 33, heaps));
    CHECK_FALSE(player().parked);
    CHECK((gravity == std::vector<float>{0.0f, 0.0f, 1.0f}));   // shown: the game's own 1.0 back
    CHECK(stills == 2);   // (shown: its speed is the game's)
    // Row 381: back on their place this frame, their donor still drawn (it settles); its own command is not read
    // here (no AS chain), so it is drawn on the next frame, as before.
    CHECK(d.LiveMask() == (1u << 1));
    take(FrameBlocks(d, g, now += 33, heaps));
    std::uint32_t shown_flags = 0;   // row 353: drawn again, only the bits we turned off back (0x1 the game's own)
    REQUIRE(g.guest.Read(kActor + 0x4AC, &shown_flags, 4));
    CHECK(shown_flags == 0x00810001u);
    float shown_shadow = -1.0f;   // its shadow back: the alpha it had, dirty again
    std::uint32_t shown_dirty = 0;
    REQUIRE(g.guest.Read(kController + Director::kShadowAlpha, &shown_shadow, 4));
    REQUIRE(g.guest.Read(kController + Director::kModelDirty, &shown_dirty, 4));
    CHECK(shown_shadow == 0.75f);
    CHECK((shown_dirty & Director::kShadowDirty) != 0);
    CHECK(std::any_of(log.begin(), log.end(), [](const std::string& l) {
        return l.find("P1 parked real Player not drawn (visible bits 0x810000 off") != std::string::npos;
    }));
    CHECK(d.LiveMask() == (1u << 1));   // rc4 tour: the shown real Player is their shown copy (the fairy, the tag)
    CHECK(std::any_of(log.begin(), log.end(),
                      [](const std::string& l) { return l.find("P1 real Player shown") != std::string::npos; }));

    // Twenty sword swings and walks: show/hide only, the same two actors throughout.
    Target swing = t;
    swing.native_parked = true;
    swing.anim = CoopPuppet::Anim{"SwordSwingA"};
    int creates_after = 0, deletes_after = 0;
    gravity.clear();
    for (int n = 0; n < 20; ++n) {
        d.SetInput(Wants({swing}));
        for (int i = 0; i < 3; ++i, now += 33) {
            const auto calls = FrameBlocks(d, g, now, heaps);
            take(calls);
            for (const auto& c : calls) creates_after += c.function == kBase + addr::kCreate;
            deletes_after += Deletes(calls, kActor) + Deletes(calls, kActor2);
            CHECK(player().parked);                    // the frame it swings: parked
            CHECK(d.LiveMask() == (1u << 1));          // and their puppet drawn, that same frame
        }
        d.SetInput(Wants({t}));
        for (int i = 0; i < 3; ++i, now += 33) {
            const auto calls = FrameBlocks(d, g, now, heaps);
            take(calls);
            for (const auto& c : calls) creates_after += c.function == kBase + addr::kCreate;
            deletes_after += Deletes(calls, kActor) + Deletes(calls, kActor2);
            CHECK_FALSE(player().parked);
            CHECK(d.LiveMask() == (1u << 1));   // (shown again: still their shown copy)
        }
    }
    CHECK(creates_after == 0);
    CHECK(deletes_after == 0);
    // One scale a swap, never one a frame: 0 at each park, 1 at each show.
    REQUIRE(gravity.size() == 40);
    for (std::size_t i = 0; i < gravity.size(); ++i) CHECK(gravity[i] == (i % 2 == 0 ? 0.0f : 1.0f));
    const auto slots = d.Slots();
    REQUIRE(slots.size() == 2);
    CHECK(player().actor == kActor);
    CHECK(player().phase == Phase::live);

    // ---- Row 381 (owner rc17s: "Link puppet sometimes does a roll walking down stairs", "puppets roll randomly"):
    // the real Player's own AS command (slot 0 by kControllerPath, as PlayerReader reads our Link) is read now.
    constexpr std::uint64_t kAs = 0x7c000;   // [[[parts + 0x40] + 0x18] + 0x18] = the controller
    g.guest.Map(kAs, 0x1000);
    g.guest.Set(std::uint64_t{0x500000000} + 0x40, kAs);
    g.guest.Set(kAs + 0x18, kAs + 0x100);
    g.guest.Set(kAs + 0x100 + 0x18, kAs + 0x200);
    g.guest.Set(kAs + 0x200 + addr::kSlotCount, std::int32_t{1});
    g.guest.Set(kAs + 0x200 + addr::kSlots, kAs + 0x300);
    g.guest.Set(kAs + 0x300, kAs + 0x400);   // slot 0
    const auto own = [&](const char* name) {   // the command its slot 0 plays now
        static std::uint64_t at = kAs + 0x800;
        at += 0x40;
        REQUIRE(g.guest.Write(at, name, std::strlen(name) + 1));
        g.guest.Set(kAs + 0x400 + addr::kSlotName, at);
    };
    const auto drawn = [&]() {
        std::uint32_t f = 0;
        REQUIRE(g.guest.Read(kActor + 0x4AC, &f, 4));
        return (f & Director::kNativeHideBits) == Director::kNativeHideBits;
    };
    own("Move");
    for (int i = 0; i < 2; ++i, now += 33) take(FrameBlocks(d, g, now, heaps));
    REQUIRE(drawn());   // walking with them: their real Player
    // Shown, it lands by itself on a step (their player walks on): drawn this frame, then their donor from the next.
    own("Land");
    take(FrameBlocks(d, g, now += 33, heaps));
    CHECK(drawn());
    for (int i = 0; i < 5; ++i, now += 33) {
        take(FrameBlocks(d, g, now, heaps));
        CHECK_FALSE(drawn());
        CHECK_FALSE(player().parked);              // on their place, input live (not parked)
        CHECK(d.LiveMask() == (1u << 1));          // their donor is their shown copy meanwhile
    }
    own("LandRoll");   // (any command not one of the Player's stand-and-move ones)
    for (int i = 0; i < 3; ++i, now += 33) {
        take(FrameBlocks(d, g, now, heaps));
        CHECK_FALSE(drawn());
    }
    own("Move");   // standing or moving again: drawn after kNativeSettleFrames frames of it
    for (std::uint32_t i = 0; i < Director::kNativeSettleFrames; ++i, now += 33) {
        take(FrameBlocks(d, g, now, heaps));
        CHECK_FALSE(drawn());
    }
    take(FrameBlocks(d, g, now += 33, heaps));
    CHECK(drawn());
    CHECK(std::count_if(log.begin(), log.end(), [](const std::string& l) {
              return l.find("P1 real Player plays 'Land' by itself") != std::string::npos;
          }) == 1);
    // Back from a park (a swing): it comes out of the game's fall and lands with the stick held, the roll the owner
    // saw. It is not drawn until its own command stands or moves; their donor shows their walk meanwhile.
    d.SetInput(Wants({swing}));
    for (int i = 0; i < 3; ++i, now += 33) take(FrameBlocks(d, g, now, heaps));
    REQUIRE(player().parked);
    own("Fall");
    d.SetInput(Wants({t}));
    for (int i = 0; i < 4; ++i, now += 33) {
        take(FrameBlocks(d, g, now, heaps));
        CHECK_FALSE(player().parked);
        CHECK_FALSE(drawn());
        CHECK(d.LiveMask() == (1u << 1));
    }
    own("LandRoll");
    for (int i = 0; i < 4; ++i, now += 33) {
        take(FrameBlocks(d, g, now, heaps));
        CHECK_FALSE(drawn());
    }
    own("Wait");
    for (std::uint32_t i = 0; i < Director::kNativeSettleFrames; ++i, now += 33) take(FrameBlocks(d, g, now, heaps));
    take(FrameBlocks(d, g, now += 33, heaps));
    CHECK(drawn());
    CHECK(d.LiveMask() == (1u << 1));

    // ---- pickup-invis-fable (owner rc0130-cand 3d547c248: "Player goes invisible for a second when they pick something
    // up on others screens"): the game stops running the real Player (its state is no longer 'present', not a delete's)
    // while their target wants it shown (a pick-up). Their donor stands in from the next frame on, the real Player is
    // not drawn, and nothing is created or deleted; once the game runs it again it settles, then is drawn.
    // pickup-invis-fable-2 (owner cd044db67, game-out-A 12129-12207): a suspend of a frame or two (the game's own,
    // right after its Lifter takes a thing; it wakes by itself) changes nothing: still the body drawn, no stand-in.
    g.guest.Set(kActor + addr::kActorState, std::uint32_t{5});
    for (std::uint32_t i = 0; i + 1 < Director::kNativeSuspendFrames; ++i) {
        take(FrameBlocks(d, g, now += 33, heaps));
        CHECK(drawn());
        CHECK(player().phase == Phase::live);
    }
    g.guest.Set(kActor + addr::kActorState, std::uint32_t{addr::kStatePresent});
    for (int i = 0; i < 3; ++i) {
        take(FrameBlocks(d, g, now += 33, heaps));
        CHECK(drawn());
        CHECK(d.LiveMask() == (1u << 1));
    }
    CHECK(std::count_if(log.begin(), log.end(), [](const std::string& l) {
              return l.find("is not run by the game") != std::string::npos;
          }) == 0);
    CHECK(std::count_if(log.begin(), log.end(), [](const std::string& l) {
              return l.find("P1 real Player was suspended by the game for 9 frame(s) and runs again: left as it was "
                            "(on its first suspended frame: state 5, request word ") != std::string::npos;
          }) == 1);
    // One frame: nothing either. And frames with the game's own wake pending (no reason, request 0x200000) do not
    // count: kNativeSuspendFrames + 5 of them change nothing.
    g.guest.Set(kActor + addr::kActorState, std::uint32_t{5});
    take(FrameBlocks(d, g, now += 33, heaps));
    CHECK(drawn());
    g.guest.Set(kActor + addr::kActorRequest, std::uint32_t{addr::kRequestWake});
    for (std::uint32_t i = 0; i < Director::kNativeSuspendFrames + 5; ++i) {
        take(FrameBlocks(d, g, now += 33, heaps));
        CHECK(drawn());
    }
    g.guest.Set(kActor + addr::kActorRequest, std::uint32_t{0});
    g.guest.Set(kActor + addr::kActorState, std::uint32_t{addr::kStatePresent});
    take(FrameBlocks(d, g, now += 33, heaps));
    CHECK(drawn());
    CHECK(std::count_if(log.begin(), log.end(), [](const std::string& l) {
              return l.find("is not run by the game") != std::string::npos;
          }) == 0);
    // (pickup-invis-fable-3) The rule itself: the wake-pending case is state 5 + no reason + the wake bit, nothing
    // else; it ends at kNativeWakeFrames; any other state than 5 is the reaction at once.
    CHECK(Director::NativeWaking(5, true, addr::kRequestWake));
    CHECK_FALSE(Director::NativeWaking(5, true, addr::kRequestWake | 0x400));
    CHECK_FALSE(Director::NativeWaking(5, true, 0));
    CHECK_FALSE(Director::NativeWaking(5, false, addr::kRequestWake));
    CHECK_FALSE(Director::NativeWaking(6, true, addr::kRequestWake));
    CHECK_FALSE(Director::NativeOffLong(5, 1, Director::kNativeWakeFrames - 1));
    CHECK(Director::NativeOffLong(5, 1, Director::kNativeWakeFrames));
    CHECK_FALSE(Director::NativeOffLong(5, Director::kNativeSuspendFrames - 1, Director::kNativeSuspendFrames - 1));
    CHECK(Director::NativeOffLong(5, Director::kNativeSuspendFrames, Director::kNativeSuspendFrames));
    CHECK(Director::NativeOffLong(6, 1, 1));
    CHECK_FALSE(Director::NativeOffLong(addr::kStatePresent, 0, 0));
    // A long one with a reason set: 9 frames nothing, from frame kNativeSuspendFrames on their donor stands in (the
    // whole reaction, once; 11 frames and more: still once).
    g.guest.Set(kActor + addr::kActorRequest, std::uint32_t{0x400});
    g.guest.Set(kActor + addr::kActorState, std::uint32_t{5});
    for (std::uint32_t i = 0; i + 1 < Director::kNativeSuspendFrames; ++i) {
        take(FrameBlocks(d, g, now += 33, heaps));
        CHECK(drawn());
    }
    CHECK(std::count_if(log.begin(), log.end(), [](const std::string& l) {
              return l.find("is not run by the game") != std::string::npos;
          }) == 0);
    take(FrameBlocks(d, g, now += 33, heaps));
    CHECK_FALSE(drawn());
    take(FrameBlocks(d, g, now += 33, heaps));
    CHECK_FALSE(drawn());
    g.guest.Set(kActor + addr::kActorState, std::uint32_t{6});
    for (int i = 0; i < 30; ++i, now += 33) {   // (a whole pick-up: their donor, every frame)
        take(FrameBlocks(d, g, now, heaps));
        CHECK_FALSE(drawn());
        CHECK(d.LiveMask() == (1u << 1));
        CHECK(player().phase == Phase::live);
    }
    CHECK(std::count_if(log.begin(), log.end(), [](const std::string& l) {
              return l.find("is not run by the game") != std::string::npos;
          }) == 1);
    CHECK(std::count_if(log.begin(), log.end(), [](const std::string& l) {
              return l.find("P1 real Player is not run by the game (state 5, request word 0x400, suspend reasons 0x1") !=
                         std::string::npos &&
                     l.find(", shown; frame 10 of it, on its first: state 5, request word 0x400") != std::string::npos;
          }) == 1);
    g.guest.Set(kActor + addr::kActorState, std::uint32_t{addr::kStatePresent});
    take(FrameBlocks(d, g, now += 33, heaps));
    CHECK_FALSE(drawn());                    // (their donor drew this frame)
    CHECK(d.LiveMask() == (1u << 1));
    for (std::uint32_t i = 0; i < Director::kNativeSettleFrames; ++i, now += 33) take(FrameBlocks(d, g, now, heaps));
    take(FrameBlocks(d, g, now += 33, heaps));
    CHECK(drawn());
    CHECK(d.LiveMask() == (1u << 1));
    CHECK(std::count_if(log.begin(), log.end(), [](const std::string& l) {
              return l.find("P1 real Player is run by the game again") != std::string::npos;
          }) == 1);
    // Another state than the suspend (6): the reaction on its first frame, as before.
    g.guest.Set(kActor + addr::kActorRequest, std::uint32_t{0});
    g.guest.Set(kActor + addr::kActorState, std::uint32_t{6});
    take(FrameBlocks(d, g, now += 33, heaps));
    CHECK_FALSE(drawn());
    CHECK(std::count_if(log.begin(), log.end(), [](const std::string& l) {
              return l.find("P1 real Player is not run by the game (state 6, ") != std::string::npos;
          }) == 1);
    // (rca-review-fable) Their donor stands in; the state then turns 5 with low counts: still not run, no 'run
    // again' line and not drawn, until it is 'present'.
    g.guest.Set(kActor + addr::kActorState, std::uint32_t{5});
    for (int i = 0; i < 3; ++i) {
        take(FrameBlocks(d, g, now += 33, heaps));
        CHECK_FALSE(drawn());
    }
    CHECK(std::count_if(log.begin(), log.end(), [](const std::string& l) {
              return l.find("P1 real Player is run by the game again") != std::string::npos;
          }) == 1);
    g.guest.Set(kActor + addr::kActorState, std::uint32_t{addr::kStatePresent});
    take(FrameBlocks(d, g, now += 33, heaps));
    CHECK(std::count_if(log.begin(), log.end(), [](const std::string& l) {
              return l.find("P1 real Player is run by the game again (state 4)") != std::string::npos;
          }) == 2);
}

TEST_CASE("row 381: a real Player settles while its own command is not a stand-and-move one") {
    using CoopPuppet::Director;
    bool settling = false;
    std::uint32_t frames = 0;
    CHECK_FALSE(Director::NativeSettle(settling, frames, std::string("Move")));   // shown: nothing
    CHECK(Director::NativeSettle(settling, frames, std::string("Land")));         // its own landing
    CHECK(Director::NativeSettle(settling, frames, std::string("LandRoll")));
    for (std::uint32_t i = 1; i < Director::kNativeSettleFrames; ++i) {
        CHECK(Director::NativeSettle(settling, frames, std::string("Move")));
    }
    CHECK_FALSE(Director::NativeSettle(settling, frames, std::string("Move")));   // kNativeSettleFrames in a row
    // A one-frame blend back to its own command starts the count again.
    CHECK(Director::NativeSettle(settling, frames, std::string("Fall")));
    CHECK(Director::NativeSettle(settling, frames, std::string("Wait")));
    CHECK(Director::NativeSettle(settling, frames, std::string("Fall")));
    for (std::uint32_t i = 1; i < Director::kNativeSettleFrames; ++i) {
        CHECK(Director::NativeSettle(settling, frames, std::string("Wait")));
    }
    CHECK_FALSE(Director::NativeSettle(settling, frames, std::string("Wait")));
    // Not read (no AS chain): never settles, as before row 381.
    settling = true;
    CHECK_FALSE(Director::NativeSettle(settling, frames, std::nullopt));
    CHECK_FALSE(settling);
    // Every stand-and-move command and none playing ("") count as standing or moving.
    for (const auto name : CoopPuppet::Planner::kNativeMoveCommands) {
        CHECK(CoopPuppet::Planner::IsNativeMoveCommand(name));
    }
    CHECK(CoopPuppet::Planner::IsNativeMoveCommand(""));
    CHECK_FALSE(CoopPuppet::Planner::IsNativeMoveCommand("Land"));
}

// ---- stall 352b (rc8 smoke and tours 2/3): every first real Player create timed out because the 10 s ran while the
// game stalled (a teleport, the first Player model load: 5-13 frames in 10 s); a create the game makes after its
// timeout; a new session's count of real Player timeouts.
namespace {
std::uint64_t RunTo(Director& d, Game& g, std::uint64_t from, std::uint64_t to, std::uint64_t step,
                    std::vector<Call>* all = nullptr) {
    std::uint64_t t = from;
    while (t + step <= to) {
        t += step;
        auto calls = Frame(d, g, t);
        if (all != nullptr) all->insert(all->end(), calls.begin(), calls.end());
    }
    return t;
}

int Count(const std::vector<Call>& calls, std::uint64_t function) {
    int n = 0;
    for (const auto& c : calls) n += c.function == function;
    return n;
}

// The create's handle slot from a first frame (malloc, then create).
std::uint64_t FirstCreate(Director& d, Game& g) {
    const auto calls = Frame(d, g, 0);
    REQUIRE(calls.size() == 2);
    REQUIRE(calls[1].function == kBase + addr::kCreate);
    return calls[1].x[3];
}
}  // namespace

TEST_CASE("stall 352b: a create while the game stalls (a frame every 2.5 s) is not timed out, it lands and is the copy") {
    StallGuardOn guard;
    Game g;
    Director d;
    d.SetInput(Wants({At(1, 0, 0, 0)}));
    const std::uint64_t h = FirstCreate(d, g);
    g.Request(h);                                        // loading (state 2)
    std::vector<Call> all;
    std::uint64_t t = RunTo(d, g, 0, 12500, 2500, &all);  // 12.5 s, 5 game frames
    CHECK(d.Slots()[0].phase == Phase::creating);        // still waited for
    g.Spawn(h);                                          // made once the stall ends
    RunTo(d, g, t, t + 200, 33, &all);
    CHECK(d.Slots()[0].phase == Phase::live);
    CHECK(d.Slots()[0].actor == kActor);
    CHECK(Count(all, kBase + addr::kCreate) == 0);       // never asked again
}

TEST_CASE("stall 352b: with the game running, a create the game never makes still times out after 10 s") {
    StallGuardOn guard;
    Game g;
    Director d;
    d.SetInput(Wants({At(1, 0, 0, 0)}));
    g.Request(FirstCreate(d, g));
    RunTo(d, g, 0, Director::kCreateTimeoutMs - 100, 33);
    CHECK(d.Slots()[0].phase == Phase::creating);
    RunTo(d, g, Director::kCreateTimeoutMs - 100, Director::kCreateTimeoutMs + 200, 33);
    CHECK(d.Slots()[0].phase == Phase::idle);            // timed out: asked again 5 s later
}

TEST_CASE("stall 352b: a request that lands after its timeout is kept as the copy, the newer one is deleted when it lands") {
    StallGuardOn guard;
    Game g;
    Director d;
    d.SetInput(Wants({At(1, 0, 0, 0)}));
    const std::uint64_t h1 = FirstCreate(d, g);
    g.Request(h1);
    std::uint64_t t = RunTo(d, g, 0, Director::kCreateTimeoutMs + 300, 33);
    REQUIRE(d.Slots()[0].phase == Phase::idle);
    std::vector<Call> retry;
    t = RunTo(d, g, t, t + 5500, 33, &retry);            // asked again, in another handle slot
    REQUIRE(Count(retry, kBase + addr::kCreate) == 1);
    const std::uint64_t h2 = Find(retry, addr::kCreate)->x[3];
    CHECK(h2 != h1);
    g.Spawn(h1);                                         // the first one lands after all
    std::vector<Call> landed;
    t = RunTo(d, g, t, t + 200, 33, &landed);
    CHECK(Count(landed, kBase + addr::kTakeCreated) == 1);
    CHECK(Deletes(landed, kActor) == 0);
    CHECK(d.Slots()[0].phase == Phase::live);
    CHECK(d.Slots()[0].actor == kActor);
    CHECK(g.guest.Get<std::uint64_t>(h1) == 0);          // its handle slot freed, as the game does
    SpawnSecond(g, h2);                                  // and the newer one too: taken and deleted
    std::vector<Call> second;
    RunTo(d, g, t, t + 400, 33, &second);
    CHECK(Count(second, kBase + addr::kTakeCreated) == 1);
    CHECK(Deletes(second, kActor2) >= 1);
    CHECK(Deletes(second, kActor) == 0);
    CHECK(d.Slots()[0].actor == kActor);                 // one copy of the player, never two
    CHECK(d.Slots()[0].phase == Phase::live);
}

TEST_CASE("stall 352b: a request that lands after its player left is taken and deleted, never left in the game") {
    StallGuardOn guard;
    Game g;
    Director d;
    d.SetInput(Wants({At(1, 0, 0, 0)}));
    const std::uint64_t h1 = FirstCreate(d, g);
    g.Request(h1);
    std::uint64_t t = RunTo(d, g, 0, Director::kCreateTimeoutMs + 300, 33);
    REQUIRE(d.Slots()[0].phase == Phase::idle);
    d.SetInput(Wants({}));                               // they left
    g.Spawn(h1);
    std::vector<Call> landed;
    RunTo(d, g, t, t + 400, 33, &landed);
    CHECK(Count(landed, kBase + addr::kTakeCreated) == 1);
    CHECK(Deletes(landed, kActor) >= 1);
    CHECK(d.Slots()[0].phase != Phase::live);
    CHECK(Count(landed, kBase + addr::kCreate) == 0);
}

TEST_CASE("stall 352b: a request dropped by the game after its timeout is dropped and forgotten") {
    StallGuardOn guard;
    Game g;
    Director d;
    d.SetInput(Wants({At(1, 0, 0, 0)}));
    const std::uint64_t h1 = FirstCreate(d, g);
    g.Request(h1);
    std::uint64_t t = RunTo(d, g, 0, Director::kCreateTimeoutMs + 300, 33);
    REQUIRE(d.Slots()[0].phase == Phase::idle);
    g.guest.Set(kRequest, std::uint32_t{addr::kRequestDrop});
    std::vector<Call> dropped;
    RunTo(d, g, t, t + 200, 33, &dropped);
    CHECK(Count(dropped, kBase + addr::kDropCreate) == 1);
    CHECK(g.guest.Get<std::uint64_t>(h1) == 0);
}

// rc8 audit (B #191 nit): a count of real Player create timeouts left from the last session made the first timeout of
// the next session the fallback to plain copies.
TEST_CASE("stall 352b: a new session starts every real Player's create timeouts from 0") {
    NativeReset reset;
    g_native_fails.clear();
    CoopPuppet::SetNativeAllowed(0xffffu);
    CoopPuppet::SetNativeFail(&RecordNativeFail);
    Game g;
    Director d;
    d.SetInput(Wants({At(1, 0, 0, 0, CoopNativePlayer::RemoteActorFor(false))}));
    Frame(d, g, 0);
    Frame(d, g, Director::kCreateTimeoutMs + 1);            // timeout 1 (the last session)
    CHECK(d.NativeTimeouts(1) == 1);
    d.ResetNativeTimeouts(~0u);                             // the session ended; a new one
    Frame(d, g, Director::kCreateTimeoutMs + 2);
    CHECK(d.NativeTimeouts(1) == 0);
    const auto again = Frame(d, g, Director::kCreateTimeoutMs + 6000);
    REQUIRE(again.size() == 1);
    CHECK(again[0].function == kBase + addr::kCreate);
    Frame(d, g, 2 * Director::kCreateTimeoutMs + 6001);     // the new session's first timeout: not the fallback
    CHECK(d.NativeTimeouts(1) == 1);
    CHECK(CoopPuppet::NativeAllowed() == 0xffffu);
    CHECK(g_native_fails.empty());
    d.ResetNativeTimeouts(1u << 2);                         // another player's (re)join leaves player 1's count
    Frame(d, g, 2 * Director::kCreateTimeoutMs + 6002);
    CHECK(d.NativeTimeouts(1) == 1);
}

// rc9 review nit (create-stall-0121): a create that lands after its timeout and is adopted as the copy goes through the
// same take as one in time (Director::TookActor), so it counts as made: a carry twin taken late never turns the pose
// off on a later drop (a load's), as for a carry twin taken in time.
TEST_CASE("stall 352b: a carry twin taken late counts as made: a later drop does not turn the pose off") {
    StallGuardOn guard;
    Game g;
    Director d;
    d.SetCarryActors({"CoopPuppet_Child_Carry"});
    d.SetInput(Wants({At(1, 0, 0, 0, "CoopPuppet_Child_Carry")}));
    const std::uint64_t h1 = FirstCreate(d, g);
    g.Request(h1);
    std::uint64_t t = RunTo(d, g, 0, Director::kCreateTimeoutMs + 300, 33);
    REQUIRE(d.Slots()[0].phase == Phase::idle);          // timed out, watched as late
    g.Spawn(h1);                                         // lands after all, before the retry: adopted
    std::vector<Call> landed;
    t = RunTo(d, g, t, t + 200, 33, &landed);
    REQUIRE(Count(landed, kBase + addr::kTakeCreated) == 1);
    REQUIRE(d.Slots()[0].phase == Phase::live);
    REQUIRE(d.Slots()[0].actor == kActor);
    g.guest.Set(kActor, kVtable + 0x100);                // gone (a load) ...
    std::vector<Call> calls;                             // ... its next create (within the retry wait) ...
    for (std::uint64_t until = t + 7000; t < until && Count(calls, kBase + addr::kCreate) == 0;) {
        t += 33;
        calls = Frame(d, g, t);
    }
    REQUIRE(Count(calls, kBase + addr::kCreate) == 1);
    DropCreate(d, g, calls, t + 100);                    // ... dropped while it loads
    CHECK_FALSE(d.CarryOff());
}

// sweep-fix-a A1 (owner rc0130 logs: 47 'fairy coop: puppet: P2 lift over (Dm_Npc_Navi_Look1)', 22 Navi re-makes):
// the fairies' director shares its slots' numbers with the players' copies, so a lift of the player (player-keyed lift
// globals) made Navi again after every lift. SetAfterLift(false) (the fairies' director): no lift over, no spare.
TEST_CASE("puppet: a director with SetAfterLift(false) never makes a copy fresh after its player's lift") {
    for (const bool on : {true, false}) {
        CAPTURE(on);
        Game g;
        std::vector<std::string> log;
        Director d([&](const std::string& line) { log.push_back(line); });
        d.SetAfterLift(on);
        d.SetInput(Wants({At(1, 0, 0, 0, "CoopPuppet_Child")}));
        auto calls = Frame(d, g, 0);
        REQUIRE(calls.size() == 2);
        g.Spawn(calls[1].x[3]);
        Frame(d, g, 10);
        Frame(d, g, 15);
        REQUIRE(d.Slots()[0].phase == Phase::live);
        // Its player carried (design-carry-free-actions P2: by the lift state, PlayerLifted, here the lift glue's
        // carried mask; its sample names what it really plays, as a carried player held free sends).
        Target carried = At(1, 0, 0, 0, "CoopPuppet_Child");
        carried.anim = CoopPuppet::Anim{"Wait", 0.0f, 1.0f};
        CoopPose::SetAsShown(1u << 1);
        d.SetInput(Wants({carried}));
        for (std::uint64_t ms = 20; ms <= 200; ms += 33) Frame(d, g, ms);
        CoopPose::SetAsShown(0);
        d.SetInput(Wants({At(1, 0, 0, 0, "CoopPuppet_Child")}));
        std::size_t creates = 0;
        for (std::uint64_t ms = 233; ms <= 233 + 3 * 500; ms += 33) {
            for (const auto& c : Frame(d, g, ms)) {
                if (c.function == kBase + addr::kCreate) ++creates;
            }
        }
        bool over = false;
        for (const auto& l : log) over = over || l.find("lift over") != std::string::npos;
        CHECK(over == on);
        CHECK((creates > 0) == on);  // (on: the hidden spare's create, row 408)
        if (!on) {
            CHECK(creates == 0);
            for (const auto& s : d.Slots()) CHECK(s.number < CoopPuppet::kFreshBase);
        }
    }
}

// design-forms-native-463 P1 (b): a player shown as their enemy form's copy has no Link body here: every target of
// theirs hidden, their real Player (a target with a donor) parked so its look donor stands in hidden too.
TEST_CASE("form copies native P1: HideFormed hides every body of a formed player") {
    using namespace CoopPuppet;
    Input input;
    Target real;  // player 1's real Player, with its look donor
    real.number = 1;
    real.actor = "Player";
    real.donor = "CoopPuppet_Child_Blue";
    Target pvp;  // a body of player 1's under a donor number
    pvp.number = static_cast<std::uint8_t>(kDonorBase + 1);
    pvp.actor = "CoopPuppet_Child_Blue_Pvp";
    Target other;  // player 2: untouched
    other.number = 2;
    other.actor = "CoopPuppet_Child_Blue";
    input.targets = {real, pvp, other};

    CHECK(HideFormed(input, {}).empty());
    CHECK(input.targets[0].show == Show::show);

    const auto hidden = HideFormed(input, {1});  // (every body of theirs hidden)
    CHECK(hidden == std::set<std::uint8_t>{1});
    CHECK(input.targets[0].show == Show::hide);
    CHECK(input.targets[0].native_parked);  // the real Player parked: Director::NativeParked, its donor a hidden copy
    CHECK(std::string(input.targets[0].why) == kFormHiddenWhy);
    CHECK(input.targets[1].show == Show::hide);
    CHECK_FALSE(input.targets[1].native_parked);  // (no donor: nothing to park)
    CHECK(input.targets[2].show == Show::show);
    CHECK_FALSE(input.targets[2].native_parked);
}

// design-form-damage D3 step 1: every body of a formed player is hidden, _Pvp ones too (design-forms-pvp-hit P1's unseen
// hurt body is gone: their Foe is their hit body); the same in the fairies' plan; a player not formed is untouched.
TEST_CASE("form damage D3: HideFormed hides a formed player's _Pvp bodies too, the rest untouched") {
    using namespace CoopPuppet;
    Target twin;  // player 1's real Player twin (PvP on), with its _Pvp look donor
    twin.number = 1;
    twin.actor = "CoopNative_Child_Pvp";
    twin.donor = "CoopPuppet_Child_Red_Pvp";
    Target spare;  // another body of player 1's (a lift's fresh spare)
    spare.number = static_cast<std::uint8_t>(kDonorBase + 1);
    spare.actor = "CoopPuppet_Child_Red_Pvp";
    Target plain;  // player 2's plain _Pvp puppet (not native)
    plain.number = 2;
    plain.actor = "CoopPuppet_Child_Blue_Pvp";
    Target other;  // player 3: not formed
    other.number = 3;
    other.actor = "CoopPuppet_Child_Green_Pvp";
    Input input;
    input.targets = {twin, spare, plain, other};

    const auto hidden = HideFormed(input, {1, 2});
    CHECK(hidden == std::set<std::uint8_t>{1, 2});
    CHECK(input.targets[0].show == Show::hide);
    CHECK(input.targets[0].native_parked);  // the twin parked (its donor a hidden copy)
    CHECK_FALSE(TargetDrawn(input.targets[0]));
    CHECK(input.targets[1].show == Show::hide);
    CHECK(input.targets[2].show == Show::hide);
    CHECK_FALSE(input.targets[2].native_parked);
    CHECK(input.targets[3].show == Show::show);
    CHECK(TargetDrawn(input.targets[3]));
}

// design-forms-487 P1: Director::CommandFinished reads main+0x815660's answer for slot 0 (coop_puppet.h addr notes).
namespace {
struct FinishedGame {
    static constexpr std::uint64_t kC = 0x500000000, kSlots = 0x500001000, kSlot0 = 0x500002000,
                                   kPlayer = 0x500003000, kNode = 0x500004000, kNodeVt = 0x500005000,
                                   kState = 0x500006000, kDefaultFn = kBase + 0x815000;
    FakeGuest g;
    FinishedGame() {
        for (const std::uint64_t a : {kC, kSlots, kSlot0, kPlayer, kNode, kNodeVt, kState}) {
            g.Map(a, 0x1000);
        }
        g.Map(kBase + addr::kDefaultFinishedFnSlot, 8);
        g.Set<std::uint64_t>(kBase + addr::kDefaultFinishedFnSlot, kDefaultFn);
        g.Set<std::int32_t>(kC + addr::kSlotCount, 1);
        g.Set<std::uint64_t>(kC + addr::kSlots, kSlots);
        g.Set<std::uint64_t>(kSlots, kSlot0);
        g.Set<std::uint64_t>(kSlot0 + addr::kSlotPlayer, kPlayer);
        g.Set<std::uint64_t>(kPlayer + addr::kPlayerCurrent, kNode);
        g.Set<std::int8_t>(kPlayer + addr::kPlayerSelect, 1);
        g.Set<std::uint64_t>(kPlayer + addr::kPlayerNodes + 8, kNode);
        g.Set<std::uint64_t>(kPlayer + addr::kPlayerStates + 8, kState);
        g.Set<std::uint64_t>(kNode, kNodeVt);
        g.Set<std::uint64_t>(kNodeVt + addr::kNodeFinishedFn, kDefaultFn);
        g.Set<std::uint8_t>(kState + addr::kStateFinished, 0);
    }
    Director::FinishedRead Read() { return Director::CommandFinished(g, kBase, kC); }
};
}  // namespace

TEST_CASE("forms-487 P1: CommandFinished gives the game's finished bit, unread for another node type or sel > 3") {
    using G = FinishedGame;
    {
        G game;
        auto r = game.Read();
        CHECK(r.player);
        CHECK(r.sel == 1);
        CHECK(r.node_default);
        CHECK(r.cur_same);
        REQUIRE(r.flag);
        CHECK(*r.flag == 0);
        REQUIRE(r.finished);
        CHECK_FALSE(*r.finished);
        game.g.Set<std::uint8_t>(G::kState + addr::kStateFinished, 0x3);  // (bit 0 set)
        r = game.Read();
        REQUIRE(r.finished);
        CHECK(*r.finished);
        game.g.Set<std::uint8_t>(G::kState + addr::kStateFinished, 0x2);  // (other bits only: not finished)
        CHECK_FALSE(*game.Read().finished);
    }
    {
        G game;  // another node type (its +0x50 is not the default): unread
        game.g.Set<std::uint64_t>(G::kNodeVt + addr::kNodeFinishedFn, G::kDefaultFn + 0x40);
        const auto r = game.Read();
        CHECK_FALSE(r.node_default);
        CHECK_FALSE(r.finished);
    }
    {
        G game;  // sel 4: the game reads the base entry; the module does not answer
        game.g.Set<std::int8_t>(G::kPlayer + addr::kPlayerSelect, 4);
        CHECK_FALSE(game.Read().finished);
    }
    {
        G game;  // a bad link (slot 0 empty): unread
        game.g.Set<std::uint64_t>(G::kSlots, 0);
        const auto r = game.Read();
        CHECK_FALSE(r.player);
        CHECK_FALSE(r.finished);
    }
    {
        G game;  // node != cur: a blend from the command before still runs: not finished
        game.g.Set<std::uint64_t>(G::kPlayer + addr::kPlayerCurrent, G::kNode + 0x100);
        const auto r = game.Read();
        CHECK_FALSE(r.cur_same);
        REQUIRE(r.finished);
        CHECK_FALSE(*r.finished);
    }
    {
        G game;  // the game's own "finished" answers: cur 0, sel negative, node 0
        game.g.Set<std::uint64_t>(G::kPlayer + addr::kPlayerCurrent, 0);
        CHECK(game.Read().finished == std::optional<bool>(true));
    }
    {
        G game;
        game.g.Set<std::int8_t>(G::kPlayer + addr::kPlayerSelect, -1);
        CHECK(game.Read().finished == std::optional<bool>(true));
    }
    {
        G game;
        game.g.Set<std::uint64_t>(G::kPlayer + addr::kPlayerNodes + 8, 0);
        CHECK(game.Read().finished == std::optional<bool>(true));
    }
    {
        G game;  // no controller
        CHECK_FALSE(Director::CommandFinished(game.g, kBase, 0).finished);
    }
}

// Row 499 (reports/design-fix-499.md): the game's ONE registered player's EquipmentUser ([[main+0x4c7e0d0]]+0x470)
// kept on our own Link, so a pause-menu equip is worn.
namespace {
struct EquipGame {
    static constexpr std::uint64_t kMain = 0x10000000;
    static constexpr std::uint64_t kCell = 0x20000000;   // [main+0x4c7e0d0] -> this cell -> M
    static constexpr std::uint64_t kMgr = 0x20001000;
    static constexpr std::uint64_t kLink = 0x30000000;
    static constexpr std::uint64_t kParts = 0x30001000;
    static constexpr std::uint64_t kEu = 0x30002000;
    static constexpr std::uint64_t kAux = 0x30003000;
    static constexpr std::uint64_t kCopy = 0x40000000;   // another player's real Player
    static constexpr std::uint64_t kCopyEu = 0x40002000;
    static constexpr std::uint64_t kOther = 0x50000000;  // a local co-op player's Link
    static constexpr std::uint64_t kOtherEu = 0x50002000;
    FakeGuest g;
    EquipGame() {
        g.Map(kMain + addr::kGameDataMgr, 8);
        for (const std::uint64_t a : {kCell, kMgr, kLink, kParts, kEu, kAux, kCopy, kCopyEu, kOther, kOtherEu}) g.Map(a, 0x1000);
        g.Set<std::uint64_t>(kMain + addr::kGameDataMgr, kCell);
        g.Set<std::uint64_t>(kCell, kMgr);
        g.Set<std::uint64_t>(kLink + addr::kActorParts, kParts);
        g.Set<std::uint64_t>(kParts + addr::kPartsEquipmentUser, kEu);
        g.Set<std::uint64_t>(kParts + addr::kPartsEquipAux, kAux);
        g.Set<std::uint64_t>(kEu + addr::kEquipUserActor, kLink);
        g.Set<std::uint64_t>(kCopyEu + addr::kEquipUserActor, kCopy);
        g.Set<std::uint64_t>(kOtherEu + addr::kEquipUserActor, kOther);
    }
    void Slot(std::uint64_t eu, std::uint64_t aux) {
        g.Set<std::uint64_t>(kMgr + addr::kMgrPlayerEquip, eu);
        g.Set<std::uint64_t>(kMgr + addr::kMgrPlayerEquipAux, aux);
    }
    std::uint64_t Cur() { return g.Get<std::uint64_t>(kMgr + addr::kMgrPlayerEquip); }
    std::uint64_t CurAux() { return g.Get<std::uint64_t>(kMgr + addr::kMgrPlayerEquipAux); }
};
bool DressedCopy(std::uint64_t a) { return a == EquipGame::kCopy; }
// One calc frame as Director::KeepOurEquipRegistered runs it: read, need, the C1 guard, the write.
CoopPuppet::EquipRegistration EquipFrame(EquipGame& e, CoopPuppet::EquipGuard& guard, std::uint64_t link = EquipGame::kLink,
                                         const std::string& scene = "Field", bool local_event = false) {
    using CoopPuppet::EquipRegistration;
    const auto v = CoopPuppet::ReadEquipSlot(e.g, EquipGame::kMain, link);
    if (!v) {
        guard.Forget();
        return EquipRegistration::none;
    }
    const auto need = CoopPuppet::EquipSlotNeed(*v, DressedCopy);
    if (!guard.Step(link, v->eu, scene, local_event, need)) return EquipRegistration::none;
    return CoopPuppet::WriteEquipSlot(e.g, *v, need) ? need : EquipRegistration::none;
}
// kFrames steady frames: none written before the last.
CoopPuppet::EquipRegistration EquipSteady(EquipGame& e, CoopPuppet::EquipGuard& guard) {
    for (std::uint32_t i = 1; i < CoopPuppet::EquipGuard::kFrames; ++i) {
        REQUIRE(EquipFrame(e, guard) == CoopPuppet::EquipRegistration::none);
    }
    return EquipFrame(e, guard);
}
}  // namespace

TEST_CASE("row 499: an empty equip slot (another player's real Player deleted) gets our Link's EquipmentUser after 3 steady frames") {
    using CoopPuppet::EquipRegistration;
    EquipGame e;
    CoopPuppet::EquipGuard guard;
    e.Slot(0, 0);
    e.g.writes.clear();
    CHECK(EquipFrame(e, guard) == EquipRegistration::none);
    CHECK(EquipFrame(e, guard) == EquipRegistration::none);
    CHECK(e.g.writes.empty());   // nothing on the first two frames
    CHECK(EquipFrame(e, guard) == EquipRegistration::was_empty);
    CHECK(e.Cur() == EquipGame::kEu);
    CHECK(e.CurAux() == EquipGame::kAux);
    e.g.writes.clear();
    for (int i = 0; i < 5; ++i) CHECK(EquipFrame(e, guard) == EquipRegistration::none);   // ours now
    CHECK(e.g.writes.empty());
}

TEST_CASE("row 499: a slot naming another player's copy (registered while empty) is taken back for our Link") {
    using CoopPuppet::EquipRegistration;
    EquipGame e;
    CoopPuppet::EquipGuard guard;
    e.Slot(EquipGame::kCopyEu, 0x1234);
    CHECK(EquipSteady(e, guard) == EquipRegistration::was_dressed);
    CHECK(e.Cur() == EquipGame::kEu);
    CHECK(e.CurAux() == EquipGame::kAux);
}

TEST_CASE("row 499: a slot naming any other actor (a local co-op player's Link) is left alone") {
    using CoopPuppet::EquipRegistration;
    EquipGame e;
    CoopPuppet::EquipGuard guard;
    e.Slot(EquipGame::kOtherEu, 0x99);
    e.g.writes.clear();
    for (int i = 0; i < 6; ++i) CHECK(EquipFrame(e, guard) == EquipRegistration::none);
    CHECK(e.g.writes.empty());
    CHECK(e.Cur() == EquipGame::kOtherEu);
}

TEST_CASE("fix-host-tunic-equip-0142: a copy registered before the Director listed it is taken back by its Coop name") {
    using CoopPuppet::EquipRegistration;
    EquipGame e;
    CoopPuppet::EquipGuard guard;
    constexpr std::uint64_t kCopyName = 0x40003000, kOtherName = 0x50003000;
    e.g.Map(kCopyName, 0x100);
    e.g.Map(kOtherName, 0x100);
    const char copy_name[] = "CoopNative_Adult";
    const char other_name[] = "GameRomPlayer";
    e.g.Write(kCopyName, copy_name, sizeof copy_name);
    e.g.Write(kOtherName, other_name, sizeof other_name);
    e.g.Set<std::uint64_t>(EquipGame::kCopy + addr::kActorName, kCopyName);
    e.g.Set<std::uint64_t>(EquipGame::kOther + addr::kActorName, kOtherName);
    CHECK(CoopPuppet::ActorNamedCoop(e.g, EquipGame::kCopy));
    CHECK_FALSE(CoopPuppet::ActorNamedCoop(e.g, EquipGame::kOther));
    CHECK_FALSE(CoopPuppet::ActorNamedCoop(e.g, EquipGame::kLink));   // no name pointer readable: not ours to take
    CHECK_FALSE(CoopPuppet::ActorNamedCoop(e.g, 0));
    const auto listed_none = [&e](std::uint64_t a) { return CoopPuppet::ActorNamedCoop(e.g, a); };
    // The copy's setup ran (its eu in the empty slot), the Director has not taken it from its request yet.
    e.Slot(EquipGame::kCopyEu, 0x1234);
    for (std::uint32_t i = 1; i <= CoopPuppet::EquipGuard::kFrames; ++i) {
        const auto v = CoopPuppet::ReadEquipSlot(e.g, EquipGame::kMain, EquipGame::kLink);
        REQUIRE(v);
        const auto need = CoopPuppet::EquipSlotNeed(*v, listed_none);
        CHECK(need == EquipRegistration::was_dressed);
        if (guard.Step(EquipGame::kLink, v->eu, "Field", false, need)) {
            CHECK(i == CoopPuppet::EquipGuard::kFrames);
            CHECK(CoopPuppet::WriteEquipSlot(e.g, *v, need));
        }
    }
    CHECK(e.Cur() == EquipGame::kEu);
    CHECK(e.CurAux() == EquipGame::kAux);
    // A local co-op player's Link (not named Coop) is still left alone.
    e.Slot(EquipGame::kOtherEu, 0x99);
    const auto v = CoopPuppet::ReadEquipSlot(e.g, EquipGame::kMain, EquipGame::kLink);
    REQUIRE(v);
    CHECK(CoopPuppet::EquipSlotNeed(*v, listed_none) == EquipRegistration::none);
}

TEST_CASE("row 499: ours with its pair empty: only the pair, no Link or a foreign eu: nothing") {
    using CoopPuppet::EquipRegistration;
    EquipGame e;
    CoopPuppet::EquipGuard guard;
    e.Slot(EquipGame::kEu, 0);
    CHECK(EquipSteady(e, guard) == EquipRegistration::aux_only);
    CHECK(e.CurAux() == EquipGame::kAux);
    e.Slot(0, 0);
    e.g.writes.clear();
    for (int i = 0; i < 6; ++i) CHECK(EquipFrame(e, guard, 0) == EquipRegistration::none);   // no Link
    e.g.Set<std::uint64_t>(EquipGame::kEu + addr::kEquipUserActor, EquipGame::kCopy);   // its eu names another actor
    e.g.writes.clear();
    for (int i = 0; i < 6; ++i) CHECK(EquipFrame(e, guard) == EquipRegistration::none);
    CHECK(e.g.writes.empty());
    CHECK(e.Cur() == 0);
}

TEST_CASE("row 499: the slot changed by the game between the read and the write: not written") {
    EquipGame e;
    e.Slot(0, 0);
    const auto v = CoopPuppet::ReadEquipSlot(e.g, EquipGame::kMain, EquipGame::kLink);
    REQUIRE(v);
    e.Slot(EquipGame::kOtherEu, 0x99);   // the game's own setup registered another one meanwhile
    CHECK_FALSE(CoopPuppet::WriteEquipSlot(e.g, *v, CoopPuppet::EquipSlotNeed(*v, DressedCopy)));
    CHECK(e.Cur() == EquipGame::kOtherEu);
}

TEST_CASE("row 499 C1 (1): a dying Link (its eu changes, it leaves state 4) inside the 3 frames is never written") {
    using CoopPuppet::EquipRegistration;
    EquipGame e;
    CoopPuppet::EquipGuard guard;
    e.Slot(0, 0);
    e.g.writes.clear();
    CHECK(EquipFrame(e, guard) == EquipRegistration::none);
    CHECK(EquipFrame(e, guard) == EquipRegistration::none);
    e.g.Set<std::uint64_t>(EquipGame::kParts + addr::kPartsEquipmentUser, EquipGame::kEu + 0x100);   // its eu changes
    e.g.writes.clear();
    CHECK(EquipFrame(e, guard) == EquipRegistration::none);   // counted from 0 (the new eu's actor is not the Link either)
    CHECK(EquipFrame(e, guard) == EquipRegistration::none);
    e.g.Set<std::uint64_t>(EquipGame::kParts + addr::kPartsEquipmentUser, EquipGame::kEu);
    e.g.writes.clear();   // (the test's own Set)
    CHECK(EquipFrame(e, guard) == EquipRegistration::none);
    CHECK(EquipFrame(e, guard) == EquipRegistration::none);
    CHECK(EquipFrame(e, guard, 0) == EquipRegistration::none);   // FindPlayer 0: the Link left state 4
    CHECK(EquipFrame(e, guard) == EquipRegistration::none);
    CHECK(EquipFrame(e, guard) == EquipRegistration::none);
    CHECK(e.g.writes.empty());
    CHECK(e.Cur() == 0);
    CHECK(EquipFrame(e, guard) == EquipRegistration::was_empty);   // 3 steady frames again
}

TEST_CASE("row 499 C1 (2): a scene change, an unknown scene or a local event inside the 3 frames: no write, count from 0") {
    using CoopPuppet::EquipRegistration;
    EquipGame e;
    CoopPuppet::EquipGuard guard;
    e.Slot(0, 0);
    e.g.writes.clear();
    CHECK(EquipFrame(e, guard, EquipGame::kLink, "Field") == EquipRegistration::none);
    CHECK(EquipFrame(e, guard, EquipGame::kLink, "Field") == EquipRegistration::none);
    CHECK(EquipFrame(e, guard, EquipGame::kLink, "Shop") == EquipRegistration::none);    // a scene change
    CHECK(EquipFrame(e, guard, EquipGame::kLink, "Shop") == EquipRegistration::none);
    CHECK(EquipFrame(e, guard, EquipGame::kLink, "") == EquipRegistration::none);        // a load: scene not known
    CHECK(EquipFrame(e, guard, EquipGame::kLink, "Shop") == EquipRegistration::none);
    CHECK(EquipFrame(e, guard, EquipGame::kLink, "Shop") == EquipRegistration::none);
    CHECK(EquipFrame(e, guard, EquipGame::kLink, "Shop", true) == EquipRegistration::none);   // a door / loading zone
    CHECK(EquipFrame(e, guard, EquipGame::kLink, "Shop") == EquipRegistration::none);
    CHECK(EquipFrame(e, guard, EquipGame::kLink, "Shop") == EquipRegistration::none);
    CHECK(e.g.writes.empty());
    CHECK(EquipFrame(e, guard, EquipGame::kLink, "Shop") == EquipRegistration::was_empty);
}

TEST_CASE("row 499 C1 (3): our write for Link A is taken out at once when Link B comes, B's eu after 3 steady frames") {
    using CoopPuppet::EquipRegistration;
    EquipGame e;
    CoopPuppet::EquipGuard guard;
    e.Slot(0, 0);
    REQUIRE(EquipSteady(e, guard) == EquipRegistration::was_empty);
    const std::uint64_t written_eu = e.Cur(), written_aux = e.CurAux();
    REQUIRE(written_eu == EquipGame::kEu);
    // Link B (a new actor with its own parts and eu) in the same memory: A is gone.
    constexpr std::uint64_t kLinkB = 0x60000000, kPartsB = 0x60001000, kEuB = 0x60002000, kAuxB = 0x60003000;
    for (const std::uint64_t a : {kLinkB, kPartsB, kEuB, kAuxB}) e.g.Map(a, 0x1000);
    e.g.Set<std::uint64_t>(kLinkB + addr::kActorParts, kPartsB);
    e.g.Set<std::uint64_t>(kPartsB + addr::kPartsEquipmentUser, kEuB);
    e.g.Set<std::uint64_t>(kPartsB + addr::kPartsEquipAux, kAuxB);
    e.g.Set<std::uint64_t>(kEuB + addr::kEquipUserActor, kLinkB);
    CHECK(CoopPuppet::ClearOurOldEquip(e.g, EquipGame::kMain, written_eu, written_aux));   // G3, at once
    CHECK(e.Cur() == 0);
    CHECK(e.CurAux() == 0);
    CHECK_FALSE(CoopPuppet::ClearOurOldEquip(e.g, EquipGame::kMain, written_eu, written_aux));   // nothing of ours left
    guard.Forget();
    for (std::uint32_t i = 1; i < CoopPuppet::EquipGuard::kFrames; ++i) CHECK(EquipFrame(e, guard, kLinkB) == EquipRegistration::none);
    CHECK(EquipFrame(e, guard, kLinkB) == EquipRegistration::was_empty);
    CHECK(e.Cur() == kEuB);
    CHECK(e.CurAux() == kAuxB);
    // G3 never removes a value that is not ours: the game's own (B's) registration stays.
    CHECK_FALSE(CoopPuppet::ClearOurOldEquip(e.g, EquipGame::kMain, written_eu, written_aux));
    CHECK(e.Cur() == kEuB);
}

// Row 504 (reports/design-fix-504.md, review-504 conditions 1-4): the game's heal/magic target id (u32
// [[main+0x4c7e0d0]]+0x468) taken back for our Link ONLY while it names one of our copies.
namespace {
struct HealGame {
    // Row 527: the heal target holds life receivers ([player+0x3e8]); the actor ids (+0x18) are another id space.
    static constexpr std::uint32_t kOurs = 0x101, kCopyId = 0x202, kOtherId = 0x303, kGoneId = 0x404;
    static constexpr std::uint32_t kOurActorId = 0xb9, kCopyActorId = 0xc1, kOtherActorId = 0xd1;
    EquipGame e;   // M, our Link, a copy and another actor, as row 499
    HealGame() {
        e.g.Set<std::uint32_t>(EquipGame::kLink + addr::kPlayerLifeReceiver, kOurs);
        e.g.Set<std::uint32_t>(EquipGame::kCopy + addr::kPlayerLifeReceiver, kCopyId);
        e.g.Set<std::uint32_t>(EquipGame::kOther + addr::kPlayerLifeReceiver, kOtherId);
        e.g.Set<std::uint32_t>(EquipGame::kLink + addr::kActorLinkId, kOurActorId);
        e.g.Set<std::uint32_t>(EquipGame::kCopy + addr::kActorLinkId, kCopyActorId);
        e.g.Set<std::uint32_t>(EquipGame::kOther + addr::kActorLinkId, kOtherActorId);
    }
    void Target(std::uint32_t id) { e.g.Set<std::uint32_t>(EquipGame::kMgr + addr::kMgrHealTarget, id); }
    std::uint32_t Cur() { return e.g.Get<std::uint32_t>(EquipGame::kMgr + addr::kMgrHealTarget); }
};
// One calc frame as Director::KeepOurHealTarget runs it: read, guard, write. True when written.
bool HealFrame(HealGame& h, CoopPuppet::HealGuard& guard, std::uint64_t link = EquipGame::kLink,
               const std::set<std::uint32_t>& gone = {}, const std::string& scene = "Field", bool local_event = false,
               bool take_none = false) {
    const std::vector<std::uint64_t> copies{EquipGame::kCopy};
    const auto v = CoopPuppet::ReadHealTarget(h.e.g, EquipGame::kMain, link, copies, gone, take_none);
    if (!v) {
        guard.Forget();
        return false;
    }
    return guard.Step(link, *v, scene, local_event) && CoopPuppet::WriteHealTarget(h.e.g, *v);
}
}  // namespace

TEST_CASE("row 504: a copy's id in the heal target is taken back for our Link after 3 steady frames, then left") {
    HealGame h;
    CoopPuppet::HealGuard guard;
    h.Target(HealGame::kCopyId);
    h.e.g.writes.clear();
    CHECK_FALSE(HealFrame(h, guard));
    CHECK_FALSE(HealFrame(h, guard));
    CHECK(h.e.g.writes.empty());
    CHECK(HealFrame(h, guard));
    CHECK(h.Cur() == HealGame::kOurs);
    CHECK(h.e.g.Get<std::uint64_t>(EquipGame::kMgr + addr::kMgrPlayerEquip) == 0);   // +0x470 never written
    h.e.g.writes.clear();
    for (int i = 0; i < 6; ++i) CHECK_FALSE(HealFrame(h, guard));   // ours now
    CHECK(h.e.g.writes.empty());
}

TEST_CASE("row 504: ours, none (~0) and any other actor's id are never written (solo, cutscenes)") {
    for (const std::uint32_t id : {HealGame::kOurs, 0xffffffffu, HealGame::kOtherId, HealGame::kGoneId}) {
        HealGame h;
        CoopPuppet::HealGuard guard;
        h.Target(id);
        h.e.g.writes.clear();
        for (int i = 0; i < 8; ++i) CHECK_FALSE(HealFrame(h, guard));
        CHECK(h.e.g.writes.empty());
        CHECK(h.Cur() == id);
    }
}

TEST_CASE("row 504: a gone copy's id (seen in this Link's life) is taken back, no Link, a load or a scene change: nothing") {
    HealGame h;
    CoopPuppet::HealGuard guard;
    h.Target(HealGame::kGoneId);
    const std::set<std::uint32_t> gone{HealGame::kGoneId};
    for (int i = 0; i < 2; ++i) CHECK_FALSE(HealFrame(h, guard, EquipGame::kLink, gone));
    CHECK(HealFrame(h, guard, EquipGame::kLink, gone));
    CHECK(h.Cur() == HealGame::kOurs);
    h.Target(HealGame::kCopyId);
    h.e.g.writes.clear();
    for (int i = 0; i < 6; ++i) CHECK_FALSE(HealFrame(h, guard, 0));   // no Link
    for (int i = 0; i < 6; ++i) CHECK_FALSE(HealFrame(h, guard, EquipGame::kLink, {}, "Field", true));   // loading zone
    for (int i = 0; i < 6; ++i) CHECK_FALSE(HealFrame(h, guard, EquipGame::kLink, {}, i % 2 ? "Field" : "Town"));
    for (int i = 0; i < 6; ++i) CHECK_FALSE(HealFrame(h, guard, EquipGame::kLink, {}, ""));   // unknown scene
    CHECK(h.e.g.writes.empty());
    CHECK(h.Cur() == HealGame::kCopyId);
}

TEST_CASE("row 504: the target changed between read and write is not written") {
    HealGame h;
    h.Target(HealGame::kCopyId);
    const std::vector<std::uint64_t> copies{EquipGame::kCopy};
    const auto v = CoopPuppet::ReadHealTarget(h.e.g, EquipGame::kMain, EquipGame::kLink, copies);
    REQUIRE(v);
    CHECK(v->kind == CoopPuppet::HealTargetKind::copy);
    CHECK(v->copy_actor == EquipGame::kCopy);
    h.Target(HealGame::kOtherId);   // the game took it in between
    CHECK_FALSE(CoopPuppet::WriteHealTarget(h.e.g, *v));
    CHECK(h.Cur() == HealGame::kOtherId);
}

// Row 504 round 2 (review-504 s6 row504-far: "when we aren't close to each other it won't heal either of us"): a far /
// other-scene player's copy is deleted; M+0x468 is then ~0 or that copy's stale id, also after our Link changed scene.
TEST_CASE("row 504 far (a): ~0 is taken back once a copy was made in this co-op session, solo never") {
    CoopPuppet::HealSession session;
    session.Frame(true, true, {HealGame::kCopyId});   // a copy was here
    session.Frame(true, false, {});                   // the far player's copy deleted, still connected
    REQUIRE(session.copy_seen);
    HealGame h;
    CoopPuppet::HealGuard guard;
    h.Target(0xffffffffu);
    h.e.g.writes.clear();
    for (int i = 0; i < 2; ++i) CHECK_FALSE(HealFrame(h, guard, EquipGame::kLink, session.gone_ids, "Field", false, session.copy_seen));
    CHECK(h.e.g.writes.empty());
    CHECK(HealFrame(h, guard, EquipGame::kLink, session.gone_ids, "Field", false, session.copy_seen));
    CHECK(h.Cur() == HealGame::kOurs);
    // ~0 again during a loading zone / unknown scene: nothing (same HealGuard)
    h.Target(0xffffffffu);
    h.e.g.writes.clear();
    for (int i = 0; i < 6; ++i) CHECK_FALSE(HealFrame(h, guard, EquipGame::kLink, session.gone_ids, "Field", true, session.copy_seen));
    for (int i = 0; i < 6; ++i) CHECK_FALSE(HealFrame(h, guard, EquipGame::kLink, session.gone_ids, "", false, session.copy_seen));
    CHECK(h.e.g.writes.empty());

    // Solo / co-op idle: no copy ever, so ~0 stays (the game's own "none").
    CoopPuppet::HealSession solo;
    solo.Frame(false, false, {});
    CHECK_FALSE(solo.copy_seen);
    HealGame s;
    CoopPuppet::HealGuard sguard;
    s.Target(0xffffffffu);
    s.e.g.writes.clear();
    for (int i = 0; i < 8; ++i) CHECK_FALSE(HealFrame(s, sguard, EquipGame::kLink, solo.gone_ids, "Field", false, solo.copy_seen));
    CHECK(s.e.g.writes.empty());
    CHECK(s.Cur() == 0xffffffffu);
    // Connected but no copy yet (nobody here so far): ~0 stays too.
    CoopPuppet::HealSession lonely;
    lonely.Frame(true, false, {});
    CHECK_FALSE(lonely.copy_seen);
}

TEST_CASE("row 504 far (b): a copy's id deleted before our current Link is still taken back, the session's end forgets it") {
    CoopPuppet::HealSession session;
    session.Frame(true, true, {HealGame::kGoneId});   // their copy, in the scene we left
    for (int i = 0; i < 30; ++i) session.Frame(true, false, {});   // we changed scene: a new Link, no copy here
    REQUIRE(session.gone_ids.count(HealGame::kGoneId) == 1);
    HealGame h;
    CoopPuppet::HealGuard guard;
    h.Target(HealGame::kGoneId);
    for (int i = 0; i < 2; ++i) CHECK_FALSE(HealFrame(h, guard, EquipGame::kLink, session.gone_ids, "Field", false, session.copy_seen));
    CHECK(HealFrame(h, guard, EquipGame::kLink, session.gone_ids, "Field", false, session.copy_seen));
    CHECK(h.Cur() == HealGame::kOurs);
    // An unknown live id is never ours (a cutscene owner), session or not.
    h.Target(HealGame::kOtherId);
    h.e.g.writes.clear();
    for (int i = 0; i < 8; ++i) CHECK_FALSE(HealFrame(h, guard, EquipGame::kLink, session.gone_ids, "Field", false, session.copy_seen));
    CHECK(h.e.g.writes.empty());
    // The session ends (disconnected, no local seats, no copy): nothing kept, ~0 and the old id are left again.
    session.Frame(false, false, {});
    CHECK(session.gone_ids.empty());
    CHECK_FALSE(session.copy_seen);
    // Disconnected but a copy still stands (being torn down): kept.
    CoopPuppet::HealSession tearing;
    tearing.Frame(true, true, {HealGame::kCopyId});
    tearing.Frame(false, true, {HealGame::kCopyId});
    CHECK(tearing.copy_seen);
    CHECK(tearing.gone_ids.count(HealGame::kCopyId) == 1);
}

TEST_CASE("row 504 far: the session's gone ids are bounded at 64, the oldest first, ~0 is never kept") {
    CoopPuppet::HealSession session;
    for (std::uint32_t id = 1; id <= 70; ++id) session.Frame(true, true, {id, id, 0xffffffffu});
    CHECK(session.gone_ids.size() == CoopPuppet::HealSession::kMax);
    CHECK(session.order.size() == CoopPuppet::HealSession::kMax);
    for (std::uint32_t id = 1; id <= 6; ++id) CHECK(session.gone_ids.count(id) == 0);
    for (std::uint32_t id = 7; id <= 70; ++id) CHECK(session.gone_ids.count(id) == 1);
    CHECK(session.gone_ids.count(0xffffffffu) == 0);
}

// Row 527 (reports/design-fix-527.md 3a, fix-526 F1-F3): our Link's own value is its life receiver [link+0x3e8], read
// every frame (the game's setup main+0x2e6e860 writes that), never learned; a copy's or a seat Link's +0x3e8 is taken
// back. HealFrame passes {kCopy} as the real Players.
TEST_CASE("row 527: a copy's receiver (+0x3e8) in the heal target is taken back, ~0 after a copy delete too") {
    {   // (1) the slot holds the copy's receiver
        HealGame h;
        CoopPuppet::HealGuard guard;
        h.Target(HealGame::kCopyId);
        for (int i = 0; i < 2; ++i) CHECK_FALSE(HealFrame(h, guard));
        CHECK(HealFrame(h, guard));
        CHECK(h.Cur() == HealGame::kOurs);
    }
    {   // (2) ~0 after the copy's delete (a copy was made in this session)
        CoopPuppet::HealSession session;
        session.Frame(true, true, {HealGame::kCopyId});
        session.Frame(true, false, {});
        HealGame h;
        CoopPuppet::HealGuard guard;
        h.Target(0xffffffffu);
        for (int i = 0; i < 2; ++i) CHECK_FALSE(HealFrame(h, guard, EquipGame::kLink, session.gone_ids, "Field", false, true));
        CHECK(HealFrame(h, guard, EquipGame::kLink, session.gone_ids, "Field", false, true));
        CHECK(h.Cur() == HealGame::kOurs);
    }
}

TEST_CASE("row 527: after a reload with a copy's value in the slot, and after row 499 wrote M+0x470, it is still taken back (F2, F3)") {
    HealGame h;
    CoopPuppet::HealGuard guard;
    h.Target(HealGame::kCopyId);   // (3) our new Link's setup did not write the slot (not ~0): the copy's value stays
    h.e.Slot(EquipGame::kEu, EquipGame::kAux);   // (4) row 499's keeper already wrote our eu: nothing to learn from
    for (int i = 0; i < 2; ++i) CHECK_FALSE(HealFrame(h, guard));
    CHECK(HealFrame(h, guard));
    CHECK(h.Cur() == HealGame::kOurs);
    // A remade Link with another receiver: read fresh, no stale learned value
    h.e.g.Set<std::uint32_t>(EquipGame::kLink + addr::kPlayerLifeReceiver, 0x74u);
    h.Target(HealGame::kCopyId);
    for (int i = 0; i < 2; ++i) CHECK_FALSE(HealFrame(h, guard));
    CHECK(HealFrame(h, guard));
    CHECK(h.Cur() == 0x74u);
}

TEST_CASE("row 527: a copy's actor id (+0x18) is not a receiver: no false 'copy', no write, solo never writes") {
    {   // (5) the slot holds the copy's +0x18 (another id space): left
        HealGame h;
        CoopPuppet::HealGuard guard;
        h.Target(HealGame::kCopyActorId);
        h.e.g.writes.clear();
        const std::vector<std::uint64_t> copies{EquipGame::kCopy};
        const auto v = CoopPuppet::ReadHealTarget(h.e.g, EquipGame::kMain, EquipGame::kLink, copies);
        REQUIRE(v);
        CHECK(v->kind == CoopPuppet::HealTargetKind::other);
        CHECK(v->ours == HealGame::kOurs);   // [link+0x3e8], not +0x18
        for (int i = 0; i < 8; ++i) CHECK_FALSE(HealFrame(h, guard));
        CHECK(h.e.g.writes.empty());
    }
    {   // (6) solo: no copy ever, ~0 and any value stay
        for (const std::uint32_t id : {0xffffffffu, HealGame::kOtherId}) {
            HealGame h;
            CoopPuppet::HealGuard guard;
            h.Target(id);
            h.e.g.writes.clear();
            for (int i = 0; i < 8; ++i) {
                const auto v = CoopPuppet::ReadHealTarget(h.e.g, EquipGame::kMain, EquipGame::kLink, {}, {}, false);
                REQUIRE(v);
                CHECK_FALSE(guard.Step(EquipGame::kLink, *v, "Field", false));
            }
            CHECK(h.e.g.writes.empty());
        }
    }
    {   // our Link's receiver unreadable or ~0: nothing read, nothing written
        HealGame h;
        h.e.g.Set<std::uint32_t>(EquipGame::kLink + addr::kPlayerLifeReceiver, 0xffffffffu);
        CHECK_FALSE(CoopPuppet::ReadHealTarget(h.e.g, EquipGame::kMain, EquipGame::kLink, {EquipGame::kCopy}));
    }
}

TEST_CASE("row 527: a local co-op seat Link's receiver (P2 set up last) is taken back for P1 (row 504's local case)") {
    HealGame h;   // (7) kOther stands for the seat's Link: a real Player, another player's
    CoopPuppet::HealGuard guard;
    h.Target(HealGame::kOtherId);
    const std::vector<std::uint64_t> players{EquipGame::kCopy, EquipGame::kOther};
    bool written = false;
    for (int i = 0; i < 3; ++i) {
        const auto v = CoopPuppet::ReadHealTarget(h.e.g, EquipGame::kMain, EquipGame::kLink, players);
        REQUIRE(v);
        CHECK(v->kind == CoopPuppet::HealTargetKind::copy);
        CHECK(v->copy_actor == EquipGame::kOther);
        written = guard.Step(EquipGame::kLink, *v, "Field", false) && CoopPuppet::WriteHealTarget(h.e.g, *v);
    }
    CHECK(written);
    CHECK(h.Cur() == HealGame::kOurs);
}

// Row 522 (reports/design-fix-522.md C1, 4b): the game's player id M+0x480 ([link+0x18] of THE player), overwritten by
// every Player's setup (main+0x2e6e86c), taken back for our Link from another player's actor.
namespace {
void PlayerId(HealGame& h, std::uint32_t id) { h.e.g.Set<std::uint32_t>(EquipGame::kMgr + addr::kMgrPlayerId, id); }
std::uint32_t PlayerIdNow(HealGame& h) { return h.e.g.Get<std::uint32_t>(EquipGame::kMgr + addr::kMgrPlayerId); }
bool IdFrame(HealGame& h, CoopPuppet::HealGuard& guard, const std::vector<std::uint64_t>& theirs,
             std::uint64_t link = EquipGame::kLink, const std::string& scene = "Field", bool local_event = false,
             const std::set<std::uint32_t>& gone = {}, bool take_none = false) {
    const auto v = CoopPuppet::ReadPlayerIdSlot(h.e.g, EquipGame::kMain, link, theirs, gone, take_none);
    if (!v) {
        guard.Forget();
        return false;
    }
    return guard.Step(link, *v, scene, local_event, CoopPuppet::PlayerIdThroughEvent(*v)) &&
           CoopPuppet::WriteHealTarget(h.e.g, *v);   // as KeepOurPlayerId
}
}  // namespace

TEST_CASE("row 522: a copy's id in M+0x480, steady 3 frames, is replaced by our Link's id, M+0x468 untouched") {
    HealGame h;   // (1)
    CoopPuppet::HealGuard guard;
    PlayerId(h, HealGame::kCopyActorId);
    h.Target(HealGame::kOurs);
    const std::vector<std::uint64_t> theirs{EquipGame::kCopy};
    h.e.g.writes.clear();
    for (int i = 0; i < 2; ++i) CHECK_FALSE(IdFrame(h, guard, theirs));
    CHECK(h.e.g.writes.empty());
    CHECK(IdFrame(h, guard, theirs));
    CHECK(PlayerIdNow(h) == HealGame::kOurActorId);
    CHECK(h.Cur() == HealGame::kOurs);
    h.e.g.writes.clear();   // (4) ours now: nothing more
    for (int i = 0; i < 6; ++i) CHECK_FALSE(IdFrame(h, guard, theirs));
    CHECK(h.e.g.writes.empty());
}

TEST_CASE("row 522: no write with an unknown scene, a scene change or when our Link changes within the 3 frames") {
    HealGame h;   // (2)
    CoopPuppet::HealGuard guard;
    PlayerId(h, HealGame::kCopyActorId);
    const std::vector<std::uint64_t> theirs{EquipGame::kCopy};
    h.e.g.Set<std::uint32_t>(EquipGame::kOther + addr::kActorLinkId, 0xe1u);   // a second Link for the remake part
    h.e.g.writes.clear();
    for (int i = 0; i < 6; ++i) CHECK_FALSE(IdFrame(h, guard, theirs, EquipGame::kLink, ""));
    for (int i = 0; i < 6; ++i) CHECK_FALSE(IdFrame(h, guard, theirs, EquipGame::kLink, i % 2 ? "Field" : "Town"));
    guard.Forget();   // (a fresh count for the next part)
    // our Link changes inside the 3 frames (our own remake): the count starts anew
    CHECK_FALSE(IdFrame(h, guard, theirs));
    CHECK_FALSE(IdFrame(h, guard, theirs));
    CHECK_FALSE(IdFrame(h, guard, theirs, EquipGame::kOther));
    CHECK_FALSE(IdFrame(h, guard, theirs));
    CHECK(h.e.g.writes.empty());
    CHECK(PlayerIdNow(h) == HealGame::kCopyActorId);
}

TEST_CASE("row 522: a local co-op seat Link's id is taken back (seat Links are another player's), a gone actor's too") {
    {   // (3)
        HealGame h;
        CoopPuppet::HealGuard guard;
        PlayerId(h, HealGame::kOtherActorId);   // kOther = the seat's Link, set up last
        const std::vector<std::uint64_t> theirs{EquipGame::kOther};
        for (int i = 0; i < 2; ++i) CHECK_FALSE(IdFrame(h, guard, theirs));
        CHECK(IdFrame(h, guard, theirs));
        CHECK(PlayerIdNow(h) == HealGame::kOurActorId);
    }
    {   // the copy was deleted: its id names no actor; kept in the session's gone ids
        CoopPuppet::HealSession session;
        session.Frame(true, true, {0x777u});
        session.Frame(true, false, {});
        HealGame h;
        CoopPuppet::HealGuard guard;
        PlayerId(h, 0x777u);
        for (int i = 0; i < 2; ++i) CHECK_FALSE(IdFrame(h, guard, {}, EquipGame::kLink, "Field", false, session.gone_ids));
        CHECK(IdFrame(h, guard, {}, EquipGame::kLink, "Field", false, session.gone_ids));
        CHECK(PlayerIdNow(h) == HealGame::kOurActorId);
    }
}

// fix-dpad-shortcuts (player log #530, 0.13.5: M+0x480 = 0xdbb 'names none of the other players' actors: left' until
// the next load): in a co-op session an id that no listed actor of theirs has is another Player's setup all the same
// (the only writer is a Player's setup); it is taken back. Solo (no copy seen) leaves it.
TEST_CASE("fix-dpad-shortcuts: an unlisted Player's id in M+0x480 is taken back in a co-op session, left solo") {
    {
        HealGame h;
        CoopPuppet::HealGuard guard;
        PlayerId(h, 0xdbbu);   // no actor of theirs is listed yet (its create request still in flight)
        for (int i = 0; i < 2; ++i) CHECK_FALSE(IdFrame(h, guard, {}, EquipGame::kLink, "Field", false, {}, true));
        CHECK(IdFrame(h, guard, {}, EquipGame::kLink, "Field", false, {}, true));
        CHECK(PlayerIdNow(h) == HealGame::kOurActorId);
    }
    {
        HealGame h;
        CoopPuppet::HealGuard guard;
        PlayerId(h, 0xdbbu);
        h.e.g.writes.clear();
        for (int i = 0; i < 6; ++i) CHECK_FALSE(IdFrame(h, guard, {}));
        CHECK(h.e.g.writes.empty());
        CHECK(PlayerIdNow(h) == 0xdbbu);
    }
}

// fix-v4-17-audit-risks (audit-v4-17-crash-risks finding 1): an unlisted Player's id in M+0x480 inside our own event
// (an age swap, an event's own Player) is left while the event runs; taken back only after it ends.
TEST_CASE("audit v4-17 #1: an unlisted id in M+0x480 is left inside our own event, taken back after it") {
    HealGame h;
    CoopPuppet::HealGuard guard;
    PlayerId(h, 0xdbbu);
    h.e.g.writes.clear();
    for (int i = 0; i < 8; ++i) CHECK_FALSE(IdFrame(h, guard, {}, EquipGame::kLink, "Field", true, {}, true));
    CHECK(h.e.g.writes.empty());
    CHECK(PlayerIdNow(h) == 0xdbbu);
    for (int i = 0; i < 2; ++i) CHECK_FALSE(IdFrame(h, guard, {}, EquipGame::kLink, "Field", false, {}, true));
    CHECK(IdFrame(h, guard, {}, EquipGame::kLink, "Field", false, {}, true));
    CHECK(PlayerIdNow(h) == HealGame::kOurActorId);
}

// fix-discord-u12 (player log #531, 0.13.7: M+0x480 = 0xffffffff for ~60000 lines with our Link alive, never put
// back; the quick-switch menu's left / right stuck): ~0 there is a Player's teardown (a copy deleted at a load). In a
// co-op session (connected or local seats) it is taken back even when no copy was seen in the session (copy_seen
// cleared); solo (no session, no copy) leaves it; M+0x468 keeps copy_seen.
TEST_CASE("fix-discord-u12: ~0 in M+0x480 is taken back in a connected session with no copy seen, left solo") {
    CoopPuppet::HealSession lonely;
    lonely.Frame(true, false, {});
    REQUIRE_FALSE(lonely.copy_seen);
    CHECK(CoopPuppet::PlayerIdTakesNone(lonely));
    {
        HealGame h;
        CoopPuppet::HealGuard guard;
        PlayerId(h, 0xffffffffu);
        const bool take = CoopPuppet::PlayerIdTakesNone(lonely);
        for (int i = 0; i < 2; ++i) CHECK_FALSE(IdFrame(h, guard, {}, EquipGame::kLink, "Field", false, {}, take));
        CHECK(IdFrame(h, guard, {}, EquipGame::kLink, "Field", false, {}, take));
        CHECK(PlayerIdNow(h) == HealGame::kOurActorId);
    }
    {   // inside our own event too (#346: ~0 is no actor of an event's own)
        HealGame h;
        CoopPuppet::HealGuard guard;
        PlayerId(h, 0xffffffffu);
        for (int i = 0; i < 2; ++i) CHECK_FALSE(IdFrame(h, guard, {}, EquipGame::kLink, "Field", true, {}, true));
        CHECK(IdFrame(h, guard, {}, EquipGame::kLink, "Field", true, {}, true));
        CHECK(PlayerIdNow(h) == HealGame::kOurActorId);
    }
    // The session ends (not connected, no copy): solo again, ~0 is left.
    lonely.Frame(false, false, {});
    CHECK_FALSE(lonely.coop);
    CHECK_FALSE(CoopPuppet::PlayerIdTakesNone(lonely));
    {
        HealGame h;
        CoopPuppet::HealGuard guard;
        PlayerId(h, 0xffffffffu);
        h.e.g.writes.clear();
        for (int i = 0; i < 6; ++i) {
            CHECK_FALSE(IdFrame(h, guard, {}, EquipGame::kLink, "Field", false, {},
                                CoopPuppet::PlayerIdTakesNone(lonely)));
        }
        CHECK(h.e.g.writes.empty());
        CHECK(PlayerIdNow(h) == 0xffffffffu);
    }
}

// fix-discord-u12-r3 (log #531 254028-254685, the real order): a copy is seen (P1's Player spawned), a load deletes it
// (connected, no copy now), the copy's teardown (main+0xb2ed28; patches-v4 0038 skips it on v4) leaves ~0 in M+0x480
// with our Link kept. The keeper waits for a known scene, then takes it back.
TEST_CASE("fix-discord-u12-r3: copy seen, load, ~0 from the copy's teardown, taken back after the load") {
    CoopPuppet::HealSession session;
    session.Frame(true, true, {0x1234u});
    REQUIRE(session.copy_seen);
    session.Frame(true, false, {});   // the load: the copy is gone, the session goes on
    CHECK(session.copy_seen);
    CHECK(session.gone_ids.count(0x1234u) == 1);
    const bool take = CoopPuppet::PlayerIdTakesNone(session);
    CHECK(take);
    HealGame h;
    CoopPuppet::HealGuard guard;
    PlayerId(h, 0xffffffffu);
    h.e.g.writes.clear();
    for (int i = 0; i < 6; ++i) CHECK_FALSE(IdFrame(h, guard, {}, EquipGame::kLink, "", false, {}, take));
    CHECK(h.e.g.writes.empty());   // no known scene (the load): after it
    for (int i = 0; i < 2; ++i) CHECK_FALSE(IdFrame(h, guard, {}, EquipGame::kLink, "Field", false, {}, take));
    CHECK(IdFrame(h, guard, {}, EquipGame::kLink, "Field", false, {}, take));
    CHECK(PlayerIdNow(h) == HealGame::kOurActorId);
}

// #346 (the game stuck at the Kokiri Emerald after the blue warp): the reward scene is our own event and its nodes ask
// "is this actor THE player" by M+0x480. A copy's (or a gone copy's) id there is taken back inside our event too; the
// heal slot M+0x468 keeps waiting for the event's end (our setup writes it only when ~0).
TEST_CASE("#346: inside our own event a copy's or a gone copy's id in M+0x480 is taken back, M+0x468 is not") {
    {
        HealGame h;
        CoopPuppet::HealGuard guard;
        PlayerId(h, HealGame::kCopyActorId);
        const std::vector<std::uint64_t> theirs{EquipGame::kCopy};
        for (int i = 0; i < 2; ++i) CHECK_FALSE(IdFrame(h, guard, theirs, EquipGame::kLink, "KokiriForest", true));
        CHECK(IdFrame(h, guard, theirs, EquipGame::kLink, "KokiriForest", true));
        CHECK(PlayerIdNow(h) == HealGame::kOurActorId);
    }
    {
        CoopPuppet::HealSession session;   // the copy made at the warp's arrival, hidden and deleted in our event
        session.Frame(true, true, {HealGame::kCopyActorId});
        session.Frame(true, false, {});
        HealGame h;
        CoopPuppet::HealGuard guard;
        PlayerId(h, HealGame::kCopyActorId);
        for (int i = 0; i < 2; ++i)
            CHECK_FALSE(IdFrame(h, guard, {}, EquipGame::kLink, "KokiriForest", true, session.gone_ids));
        CHECK(IdFrame(h, guard, {}, EquipGame::kLink, "KokiriForest", true, session.gone_ids));
        CHECK(PlayerIdNow(h) == HealGame::kOurActorId);
    }
    {   // still the same guards inside the event: no Link, unknown scene, another Link within the 3 frames, other ids
        HealGame h;
        CoopPuppet::HealGuard guard;
        PlayerId(h, HealGame::kCopyActorId);
        const std::vector<std::uint64_t> theirs{EquipGame::kCopy};
        h.e.g.Set<std::uint32_t>(EquipGame::kOther + addr::kActorLinkId, 0xe1u);
        h.e.g.writes.clear();
        for (int i = 0; i < 6; ++i) CHECK_FALSE(IdFrame(h, guard, theirs, 0, "KokiriForest", true));
        for (int i = 0; i < 6; ++i) CHECK_FALSE(IdFrame(h, guard, theirs, EquipGame::kLink, "", true));
        CHECK_FALSE(IdFrame(h, guard, theirs, EquipGame::kLink, "KokiriForest", true));
        CHECK_FALSE(IdFrame(h, guard, theirs, EquipGame::kLink, "KokiriForest", true));
        CHECK_FALSE(IdFrame(h, guard, theirs, EquipGame::kOther, "KokiriForest", true));
        CHECK(h.e.g.writes.empty());
        for (const std::uint32_t id : {HealGame::kOurActorId, 0xffffffffu, 0x12345u}) {   // ours, none, a stranger: left
            HealGame s;
            CoopPuppet::HealGuard g;
            PlayerId(s, id);
            s.e.g.writes.clear();
            for (int i = 0; i < 8; ++i) CHECK_FALSE(IdFrame(s, g, theirs, EquipGame::kLink, "KokiriForest", true));
            CHECK(s.e.g.writes.empty());
        }
    }
    {   // M+0x468: the event still holds it (HealFrame passes no through_event, as KeepOurHealTarget)
        HealGame h;
        CoopPuppet::HealGuard guard;
        h.Target(HealGame::kCopyId);
        h.e.g.writes.clear();
        for (int i = 0; i < 6; ++i) CHECK_FALSE(HealFrame(h, guard, EquipGame::kLink, {}, "KokiriForest", true));
        CHECK(h.e.g.writes.empty());
    }
}

TEST_CASE("row 522: solo / no co-op actor ever: M+0x480 is never written, an unknown id is left") {
    for (const std::uint32_t id : {HealGame::kOurActorId, 0xffffffffu, 0x12345u}) {   // (5)
        HealGame h;
        CoopPuppet::HealGuard guard;
        PlayerId(h, id);
        h.e.g.writes.clear();
        for (int i = 0; i < 8; ++i) CHECK_FALSE(IdFrame(h, guard, {}));
        CHECK(h.e.g.writes.empty());
        CHECK(PlayerIdNow(h) == id);
    }
}

// Row 522 C2 (reports/design-fix-522.md 4c): row 499's G3 keeps our written EquipmentUser for one unreadable frame of
// the same Link whose last readable eu was ours; everything else clears at once.
TEST_CASE("row 522 C2: G3 keeps the slot only for one unreadable frame of the same Link and eu") {
    constexpr std::uint64_t kL = 0x1000, kL2 = 0x5000, kEu = 0x2000, kEu2 = 0x3000;
    // (1) one unreadable frame, same Link, last readable view had our written eu: kept
    CHECK_FALSE(CoopPuppet::EquipWrittenGone(kL, false, std::nullopt, kL, kEu, kL, kEu));
    // (2) Link gone (FindPlayer 0): at once
    CHECK(CoopPuppet::EquipWrittenGone(0, false, std::nullopt, kL, kEu, kL, kEu));
    // (3) Link changed: at once (readable or not)
    CHECK(CoopPuppet::EquipWrittenGone(kL2, false, std::nullopt, kL, kEu, kL, kEu));
    CHECK(CoopPuppet::EquipWrittenGone(kL2, false, kEu, kL, kEu, kL, kEu));
    // (4) same Link, readable view with another eu: at once
    CHECK(CoopPuppet::EquipWrittenGone(kL, false, kEu2, kL, kEu, kL, kEu));
    // dressed by us (a copy look on the Link): at once
    CHECK(CoopPuppet::EquipWrittenGone(kL, true, std::nullopt, kL, kEu, kL, kEu));
    // unreadable and the last readable eu was another one (or none seen): at once
    CHECK(CoopPuppet::EquipWrittenGone(kL, false, std::nullopt, kL, kEu, kL, kEu2));
    CHECK(CoopPuppet::EquipWrittenGone(kL, false, std::nullopt, kL, kEu, 0, 0));
    // readable, same eu: nothing to clear; nothing written: nothing to clear
    CHECK_FALSE(CoopPuppet::EquipWrittenGone(kL, false, kEu, kL, kEu, kL, kEu));
    CHECK_FALSE(CoopPuppet::EquipWrittenGone(0, false, std::nullopt, 0, 0, 0, 0));
}

TEST_CASE("design-carry-free-actions P2: a carried player is known by the lift state, not by its animation") {
    CoopPose::SetAsShown(0);
    CoopPuppet::WatchGamePlaces(true);
    CoopPuppet::SetGameHolds(0);
    CoopPuppet::SetThirdCarries(0, 0);
    CHECK_FALSE(CoopPuppet::PlayerLifted(0));
    CHECK_FALSE(CoopPuppet::PlayerLifted(2));
    CoopPuppet::SetGameHolds(2);  // our Link lifts player 2
    CHECK(CoopPuppet::PlayerLifted(2));
    CHECK_FALSE(CoopPuppet::PlayerLifted(3));
    CoopPuppet::SetGameHolds(0);
    CoopPuppet::SetThirdCarries(1u << 4, 1u << 3);  // player 4 carries player 3 in our scene
    CHECK(CoopPuppet::PlayerLifted(3));
    CHECK_FALSE(CoopPuppet::PlayerLifted(4));        // the carrier is not carried
    CoopPuppet::SetThirdCarries(0, 0);
    CoopPose::SetAsShown(1u << 5);                   // the lift glue shows player 5 as carried
    CHECK(CoopPuppet::PlayerLifted(5));
    CoopPose::SetAsShown(0);
    CHECK_FALSE(CoopPuppet::PlayerLifted(5));
    CoopPuppet::WatchGamePlaces(false);
}

// fix-puppet-sounds-collect: CoopPuppet::Collect is called by the lift / ride / form / fairy / dbno / pvp glue beside
// Publish each frame. It used to hand out (std::exchange) each player's received sounds, so a glue call before Publish
// took a remote Link's sounds and they were never played. Collect only reads now; TakeSounds (Publish) hands them out.
TEST_CASE("puppet sounds: Collect leaves them, TakeSounds hands each out once") {
    namespace proto = coop::protocol;
    constexpr std::uint8_t kSounding = 7;   // shown this frame
    constexpr std::uint8_t kUnseen = 8;     // no pose: keeps its queue
    coop::presence::Presence p;
    proto::Welcome w;
    w.player_number = 1;
    p.on_welcome(w);
    proto::PlayerJoined join;
    join.player_number = kSounding;
    join.nickname = "Seven";
    REQUIRE(p.on_joined(join));
    std::uint64_t now = 10'000'000;
    std::uint32_t seq = 0;
    for (int i = 0; i < 40; ++i, now += 50'000) {
        proto::PlayerSample s;
        s.player_number = kSounding;
        s.time = {now - 10'000, ++seq};
        s.position = proto::Vec3{static_cast<float>(i), 0.0f, 0.0f};
        p.on_sample(s);
        p.seen(kSounding, s.time.server_time_us, now);
    }
    CoopPuppet::QueueSound(kSounding, CoopLinkSound::Sound{"N_SE_SWORD", 1, false, false});
    CoopPuppet::QueueSound(kUnseen, CoopLinkSound::Sound{"N_SE_JUMP", 1, false, false});
    CoopPuppet::QueueSound(0, CoopLinkSound::Sound{"none", 1, false, false});   // no such player: dropped

    // Every glue caller a frame: the same players, no sounds taken.
    for (int caller = 0; caller < 3; ++caller) {
        const auto seen = CoopPuppet::CollectFrom(p, now);
        REQUIRE(seen.size() == 1);
        CHECK(seen[0].number == kSounding);
        CHECK(seen[0].sounds.empty());
    }
    // Publish: the sound, once.
    auto remotes = CoopPuppet::CollectFrom(p, now);
    CoopPuppet::TakeSounds(remotes);
    REQUIRE(remotes.size() == 1);
    REQUIRE(remotes[0].sounds.size() == 1);
    CHECK(remotes[0].sounds[0].name == "N_SE_SWORD");
    auto again = CoopPuppet::CollectFrom(p, now);
    CoopPuppet::TakeSounds(again);
    REQUIRE(again.size() == 1);
    CHECK(again[0].sounds.empty());
    // The player with no pose kept theirs until they are shown.
    std::vector<CoopPuppet::Remote> later(1);
    later[0].number = kUnseen;
    CoopPuppet::TakeSounds(later);
    REQUIRE(later[0].sounds.size() == 1);
    CHECK(later[0].sounds[0].name == "N_SE_JUMP");
    CoopShowDelay::Set(kSounding, 0);   // (the shown delay CollectFrom set, for the other tests)
}

TEST_CASE("puppet (fix-fairy-no-pack-0142): a look copy the game keeps refusing turns the copies off, said once") {
    Game g;
    g.create_result = 0;  // no row for the copy in the table the game reads (no pack there)
    std::vector<std::string> log;
    Director d([&](const std::string& line) { log.push_back(line); });
    d.SetInput(Wants({At(2, 0, 0, 0, "Dm_Npc_Navi_Look16")}));
    std::uint64_t t = 0;
    for (; t < 60000 && !d.LookCopiesOff(); t += 250) Frame(d, g, t);
    CHECK(d.LookCopiesOff());
    CHECK(t < 30000);  // not an endless retry of the copy
    // The plan names the game's own actor now (CoopFairy::FairyActorFor): asked at once, and made.
    g.create_result = 1;
    d.SetInput(Wants({At(2, 0, 0, 0, "Dm_Npc_Navi")}));
    const auto calls = Frame(d, g, t + 250);
    REQUIRE(!calls.empty());
    CHECK(d.Slots()[0].actor_name == "Dm_Npc_Navi");
    int guess = 0, off = 0, slow = 0;
    for (const auto& line : log) {
        guess += line.find("create refused (most often") != std::string::npos;
        off += line.find("look copy Dm_Npc_Navi_Look16 refused") != std::string::npos;
        slow += line.find("trying again every 5 s") != std::string::npos && line.find("then") == std::string::npos;
    }
    CHECK(guess == 1);  // once, not at each retry step
    CHECK(off == 1);
    CHECK(slow == 0);
}

TEST_CASE("puppet (fix-fairy-no-pack-0142): a refused pack actor names the missing pack, no guess, others keep it") {
    Game g;
    g.create_result = 0;
    std::vector<std::string> log;
    Director d([&](const std::string& line) { log.push_back(line); });
    d.SetRefusedWhy("no puppet pack at <profile>/mods/coop-puppet (Longshot 4)");
    d.SetInput(Wants({At(1, 0, 0, 0, "CoopPuppet_Child"), At(2, 0, 0, 0, "Dm_Npc_Navi")}));
    for (std::uint64_t t = 0; t < 30000; t += 250) Frame(d, g, t);
    int known = 0, guess = 0;
    for (const auto& line : log) {
        known += line.find("create refused: the game does not know CoopPuppet_Child, the puppet pack's: no puppet "
                           "pack at") != std::string::npos;
        guess += line.find("most often the game does not know CoopPuppet_Child") != std::string::npos;
        guess += line.find("most often the game does not know Dm_Npc_Navi") != std::string::npos ? 10 : 0;
    }
    CHECK(known == 1);
    CHECK(guess == 10);  // the game's own actor: the guess, once
    CHECK_FALSE(d.LookCopiesOff());
}

TEST_CASE("puppet (fix-fairy-no-pack-0142): look copies made once are never turned off by later refusals") {
    CHECK(Director::IsLookCopy("Dm_Npc_Navi_Look16"));
    CHECK_FALSE(Director::IsLookCopy("Dm_Npc_Navi"));
    CHECK_FALSE(Director::IsLookCopy("Dm_Npc_Navi_Look"));
    CHECK_FALSE(Director::IsLookCopy("Weapon_Look3x"));
    Game g;
    Director d;
    d.SetInput(Wants({At(2, 0, 0, 0, "Dm_Npc_Navi_Look3")}));
    auto calls = Frame(d, g, 0);
    REQUIRE(calls.size() == 2);
    g.Spawn(calls[1].x[3]);
    for (std::uint64_t t = 10; t < 2000; t += 250) Frame(d, g, t);
    g.create_result = 0;  // a load later: refused for a while
    d.SetInput(Wants({At(2, 0, 0, 0, "Dm_Npc_Navi_Look4")}));
    for (std::uint64_t t = 2000; t < 60000; t += 250) Frame(d, g, t);
    CHECK_FALSE(d.LookCopiesOff());
}
