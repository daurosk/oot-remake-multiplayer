// Tests for our downed Link's body: crawl, shield, unseen, heal (lichii/hook/coop_dbno_body.cpp).
#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "coop_dbno_body.h"

using namespace CoopDbno::Body;
namespace bn = CoopBossNative;

namespace {

class Guest : public CoopPuppet::Guest {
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
    std::map<std::uint64_t, std::uint8_t> bytes;
    // cam-shake-0131: the game's PlayerCamera switcher (patch 0064's wrap), set up by SetState. Each RunFrame the game
    // rebuilds the camera's flags word to its own bits (game_word: the module's bit 20 gone), then the switcher's
    // update runs once with its node (the wrap's phase 0: SwitcherCamera), as in the game's frame.
    std::uint64_t switcher_node = 0;
    std::uint64_t switcher_flags = 0;
    std::uint32_t game_word = 0;
    bool camera_wrapped = true;  // the hello saw patch 0064
};

constexpr std::uint64_t kBsa = 0x1000;
constexpr std::uint64_t kLife = 0x2000;
constexpr std::uint64_t kEmitter = 0x4000;
constexpr std::uint64_t kNode = 0x3000;
constexpr std::uint64_t kMain = 0x80000000;
constexpr std::uint64_t kBlock = 0x9000;
constexpr std::uint64_t kActor = 0x50000;   // our Link (the adult's lying pose)
constexpr std::uint64_t kActor2 = 0x60000;  // another Link (an age change, a reload)

bn::Request Req(std::int32_t v, std::int32_t slot = 0, std::uint64_t node = kNode) {
    coop::protocol::BossAction a;
    a.verb = v;
    a.slot = slot;
    a.flags = 3;
    return bn::RequestFromAction(a, node);
}

Crawl::Wanted Want(bool lying, bool event = false, bool adult = false, std::uint64_t actor = 0) {
    Crawl::Wanted w;
    w.lying = lying;
    w.actor = actor;
    w.event = event;
    w.adult = adult;
    w.bsa = kBsa;
    w.life = kLife;
    w.emitter = kEmitter;
    return w;
}

// The game's key lists as its functions keep them: (component, key).
struct GameLists {
    std::set<std::pair<std::uint64_t, std::uint32_t>> no_reaction;  // Life+0x1c60 (main+0x8d75e0)
    std::set<std::pair<std::uint64_t, std::uint32_t>> other;        // Life+0x1c28 (main+0xb34800)
    std::set<std::pair<std::uint64_t, std::uint32_t>> emitter_off;  // emitter+0x20 (main+0x1278e0)
    bool Holds(std::uint64_t at, std::uint32_t key) const {
        const auto k = std::make_pair(at, key);
        return no_reaction.count(k) + other.count(k) + emitter_off.count(k) != 0;
    }
};
GameLists g_lists;

// downed-ledge-0122: the game's own Swim / Fall / Slide checks (kWorldChecks) as the game answers them now: a check
// in the set says yes (w0 1). RunFrame answers them and keeps them out of its calls (in g_world_calls instead: main+
// function, x0), so the other tests' call lists stay as they were.
std::set<std::uint64_t> g_world_yes;
std::vector<std::pair<std::uint64_t, std::uint64_t>> g_world_calls;
bool IsWorldCheck(std::uint64_t function) {
    return std::any_of(kWorldChecks.begin(), kWorldChecks.end(),
                       [function](const WorldCheck& w) { return w.function == function; });
}

struct Made {
    std::uint64_t function = 0;  // main+
    std::uint64_t x0 = 0, x1 = 0, x2 = 0;
    std::int32_t verb = 0;  // an action request's verb
    std::string as;         // an AS play's command
    float rate = -1.0f;     // ... and rate
    float fade_in = -2.0f;  // ... and its ForceFadeInFrame (request +0x1c; -1 = the game's default morph)
    float s0 = 0.0f;        // the first float argument (patch 0056's move speed)
};

// An actor's AS controller as the game keeps it (CoopPuppet::addr::kControllerPath; slot 0 only).
void SetAs(Guest& g, const std::string& name, float rate, std::uint64_t actor = kActor) {
    const std::uint64_t slot = actor + 0x5000, text = actor + 0x6000;
    std::array<char, 64> buf{};
    std::memcpy(buf.data(), name.data(), std::min(name.size(), buf.size() - 1));
    g.Write(text, buf.data(), buf.size());
    g.Write(slot + addr::kAsSlotRate, &rate, sizeof rate);
}
void MakeAs(Guest& g, const std::string& name, float rate, std::uint64_t actor = kActor) {
    namespace pa = CoopPuppet::addr;
    std::uint64_t at = actor;
    std::uint64_t next = actor + 0x100;
    for (const std::uint64_t step : pa::kControllerPath) {
        g.Write(at + step, &next, sizeof next);
        at = next;
        next += 0x100;
    }
    const std::int32_t count = 2;
    const std::uint64_t slots = actor + 0x4000, slot = actor + 0x5000, text = actor + 0x6000;
    const float frame = 0.0f;
    g.Write(at + pa::kSlotCount, &count, sizeof count);
    g.Write(at + pa::kSlots, &slots, sizeof slots);
    g.Write(slots, &slot, sizeof slot);
    g.Write(slot + pa::kSlotName, &text, sizeof text);
    g.Write(slot + pa::kSlotFrame, &frame, sizeof frame);
    // fix-dbno-world-check-no-work-0144: a live Player has its work ([[actor+0x270]+0x358]).
    const std::uint64_t table = actor + 0x100, work = actor + 0x8000;
    g.Write(table + addr::kComponentWork, &work, sizeof work);
    SetAs(g, name, rate, actor);
}

// One frame of the caller: action requests answered `result`, the malloc
// kBlock, the rest 0. Returns every call made.
void SwitcherFrame(Crawl& c, Guest& g) {
    if (g.switcher_node == 0) {
        return;
    }
    g.Write(g.switcher_flags, &g.game_word, sizeof g.game_word);
    c.SwitcherCamera(g, g.switcher_node);
}
std::vector<Made> RunFrame(Crawl& c, Guest& g, std::uint64_t now_ms, std::uint64_t result = 0) {
    std::vector<Made> made;
    c.SetCameraWrapped(g.camera_wrapped);
    auto call = c.Next(g, false, 0, now_ms, kMain);
    while (call) {
        Made m{call->function - kMain, call->x[0], call->x[1], call->x[2], 0, std::string(), -1.0f, -2.0f};
        std::uint64_t r = 0;
        if (IsWorldCheck(m.function)) {
            CHECK(m.x1 == 0);
            g_world_calls.emplace_back(m.function, m.x0);
            call = c.Next(g, true, g_world_yes.count(m.function) != 0 ? 1 : 0, now_ms, kMain);
            continue;
        }
        if (m.function == bn::addr::kMalloc) {
            CHECK(call->x[0] == addr::kBlockSize);
            r = kBlock;
        } else if (m.function == CoopPuppet::addr::kPlayAs) {
            // The game's play call: the command goes on the actor's slot 0 at the rate.
            CHECK(m.x0 == kBlock + addr::kBlockPlay);
            std::uint64_t actor = 0, text = 0;
            float default_morph = 0.0f;
            g.Read(m.x0, &actor, sizeof actor);
            g.Read(m.x0 + 8, &text, sizeof text);
            g.Read(m.x0 + 0x14, &m.rate, sizeof m.rate);
            g.Read(m.x0 + 0x18, &default_morph, sizeof default_morph);
            g.Read(m.x0 + 0x1c, &m.fade_in, sizeof m.fade_in);
            CHECK(default_morph == -1.0f);  // the slot's default morph is never changed
            // crawl-adult-pose: a held play (rate 0) has no fade-in (at rate 0 it would never finish: the rc17j
            // kneeling adult); every other play keeps the game's default fade from the pose before.
            CHECK(m.fade_in == (m.rate == 0.0f ? 0.0f : -1.0f));
            CHECK(text == kBlock + addr::kBlockText);
            std::array<char, addr::kTextSize> name{};
            g.Read(text, name.data(), name.size());
            REQUIRE(name.back() == 0);
            m.as = name.data();
            CHECK(actor != 0);
            SetAs(g, m.as, m.rate, actor);
        } else if (m.function == addr::kMoveTurn || m.function == addr::kMoverSet) {
            m.s0 = call->s0;  // (patch 0056: the game's move + turn, or its mover's stop)
        } else if (m.function == bn::addr::kRequestActionVerb) {
            CHECK_FALSE(call->copy_game);  // our own downed Link: what it makes is ours (#189 is copies only)
            CHECK(m.x0 == c.OurBsa());
            CHECK(m.x1 == kBlock);
            g.Read(kBlock + bn::addr::kReqVerb, &m.verb, sizeof m.verb);
            r = result;
        } else {
            std::uint32_t key = 0;
            g.Read(kBlock + addr::kBlockKey, &key, sizeof key);
            CHECK(key == addr::kOurKey);
            // What the game's function does with it.
            if (m.function == addr::kInvincibleNoReaction || m.function == addr::kInvincibleList) {
                auto& list = m.function == addr::kInvincibleNoReaction ? g_lists.no_reaction : g_lists.other;
                if ((m.x1 & 1) != 0) {
                    list.insert({m.x0, key});  // Bool 1: added
                } else {
                    list.erase({m.x0, key});   // Bool 0: taken out
                }
            } else if (m.function == addr::kEmitterSwitch) {
                if ((m.x2 & 1) == 0) {
                    g_lists.emitter_off.insert({m.x0, key});  // IsEnable 0: our key turns it off
                } else {
                    g_lists.emitter_off.erase({m.x0, key});
                }
            }
        }
        made.push_back(m);
        call = c.Next(g, true, r, now_ms, kMain);
    }
    SwitcherFrame(c, g);
    return made;
}

std::vector<std::int32_t> Verbs(const std::vector<Made>& made) {
    std::vector<std::int32_t> out;
    for (const Made& m : made) {
        if (m.function == bn::addr::kRequestActionVerb) {
            out.push_back(m.verb);
        }
    }
    return out;
}

std::vector<Made> Plays(const std::vector<Made>& made) {
    std::vector<Made> out;
    for (const Made& m : made) {
        if (m.function == CoopPuppet::addr::kPlayAs) {
            out.push_back(m);
        }
    }
    return out;
}

int Count(const std::vector<Made>& made, std::uint64_t function) {
    int n = 0;
    for (const Made& m : made) {
        n += m.function == function ? 1 : 0;
    }
    return n;
}

// A Crawl that has learnt our Link's node and is crawling at 1000 ms. The
// frame our Link goes down, the game's own Wait already ran on the slot (it
// is busy): nothing is asked; the next frame's Wait is skipped and ours asked.
void Crawling(Crawl& c, Guest& g) {
    c.Want(Want(false));
    c.Skip(kBsa, Req(verb::kWait, 2), false);
    c.Want(Want(true));
    REQUIRE(Verbs(RunFrame(c, g, 984)).empty());
    REQUIRE(c.Skip(kBsa, Req(verb::kWait, 2), false));
    const auto v = Verbs(RunFrame(c, g, 1000));
    REQUIRE(v.size() == 1);
    REQUIRE(v[0] == verb::kCrawl);
}

}  // namespace

TEST_CASE("dbno body: a raise goes into the Life step as a negative sum") {
    CHECK(Raised(1, 0, 12) == -11);    // 1 -> 12: the step heals 11
    CHECK(Raised(1, 2, 12) == -11);    // a hit the same frame does not keep it lower
    CHECK(Raised(12, 0, 12) == 0);     // reached
    CHECK(Raised(16, 0, 12) == 0);     // above: nothing taken off
    CHECK(Raised(16, 2, 12) == 2);     // a hit that stays above the raise is the game's
    CHECK(Raised(5, 3, -1) == 3);      // no raise asked
}

TEST_CASE("dbno body: Raising waits for the step, then is written once") {
    Raising r;
    CHECK(r.Peek() == -1);
    r.Start(12, 1'000'000);
    CHECK(r.Peek() == 12);
    CHECK_FALSE(r.Frame(1, 1'100'000));
    const auto late = r.Frame(1, 1'000'000 + kHealWaitUs);
    REQUIRE(late);
    CHECK(*late == 12);
    CHECK(r.Peek() == -1);
    CHECK_FALSE(r.Frame(1, 2'000'000));  // once

    r.Start(12, 3'000'000);
    CHECK_FALSE(r.Frame(12, 3'100'000));  // the step took it
    CHECK(r.Peek() == -1);
    CHECK_FALSE(r.Frame(1, 4'000'000));
}

TEST_CASE("dbno body: the verbs the world forces pass") {
    for (const std::int32_t v : {verb::kFall, verb::kLand, verb::kSwim, verb::kWaterDive, verb::kSlide,
                                 verb::kSlippingDown, verb::kSlideLand, verb::kPreAbyss, verb::kPreEvent,
                                 verb::kPreDie}) {
        CHECK(Passes(v));
    }
    CHECK_FALSE(Passes(134));  // a small hit's reaction
    CHECK_FALSE(Passes(verb::kWalk));
    CHECK_FALSE(Passes(verb::kCrawl));
}

TEST_CASE("dbno body: only our crawling Link's own non-crawl actions are skipped") {
    Guest g;
    Crawl c;
    c.Want(Want(false));
    CHECK_FALSE(c.Skip(kBsa, Req(verb::kWalk), false));  // up: the game's
    Crawling(c, g);
    CHECK(c.Skip(kBsa, Req(134), false));                  // a hit's reaction (row 34)
    CHECK(c.Skip(kBsa, Req(verb::kWalk), false));
    CHECK_FALSE(c.Skip(kBsa, Req(verb::kCrawl), false));   // the crawl itself
    CHECK_FALSE(c.Skip(kBsa, Req(134), true));             // our own call
    CHECK_FALSE(c.Skip(0x5000, Req(134), false));          // another actor (an enemy)
    CHECK_FALSE(c.Skip(0, Req(134), false));
    c.Want(Want(true, true));
    CHECK_FALSE(c.Skip(kBsa, Req(134), false));            // our event drives our Link
    const auto t = c.Totals();
    CHECK(t.skipped == 2);
    CHECK(t.skipped_verbs.size() == 2);
}

TEST_CASE("dbno body: a refused crawl skips nothing (a ladder, water, mid-air)") {
    Guest g;
    Crawl c;
    c.Want(Want(false));
    c.Skip(kBsa, Req(verb::kWait), false);
    c.Want(Want(true));
    CHECK(Verbs(RunFrame(c, g, 984, 2)).empty());  // (the slot was the game's this frame)
    CHECK(Verbs(RunFrame(c, g, 1000, 2)) == std::vector<std::int32_t>{verb::kCrawl});  // 2: refused
    CHECK_FALSE(c.Skip(kBsa, Req(71), false));  // climbing a ladder: the game's own
    CHECK_FALSE(c.Skip(kBsa, Req(134), false));
    CHECK(c.Totals().skipped == 0);
    CHECK(c.Totals().refused == 1);
    CHECK(c.Totals().busy == 0);
}

TEST_CASE("dbno body (row 190): the game's own requests on our slot are skipped while the crawl is asked, so it gets the slot") {
    // The game takes one request per slot a frame (main+0xc08f0 answers 3 to
    // a second one): the 15:38 run's 6482 'refused (3)' lines, Geno's 162.
    Guest g;
    Crawl d;
    d.Want(Want(false));
    CHECK_FALSE(d.Skip(kBsa, Req(verb::kWait), false));  // up: the game's, and the slot is its for this frame
    d.Want(Want(true));
    // Down in that frame: the slot is known busy, so nothing is asked (an ask would get 3).
    CHECK(Verbs(RunFrame(d, g, 1000)).empty());
    CHECK(d.Totals().held_back == 1);
    CHECK(d.Totals().asked == 0);
    // The next frame: the scheduler's own Wait, before our caller: skipped. Another slot's request has its own
    // record: it runs.
    CHECK(d.Skip(kBsa, Req(verb::kWait), false));
    CHECK(d.Skip(kBsa, Req(134), false));
    CHECK_FALSE(d.Skip(kBsa, Req(0, 1), false));
    CHECK(Verbs(RunFrame(d, g, 1016, 0)) == std::vector<std::int32_t>{verb::kCrawl});
    CHECK(Verbs(RunFrame(d, g, 1032, 0)).empty());  // taken
    const auto t = d.Totals();
    CHECK(t.busy == 0);
    CHECK(t.refused == 0);
    CHECK(t.cleared == 2);
    CHECK(t.asked == 1);
    bool refused_line = false;
    bool taken_line = false;
    for (const auto& n : d.TakeNotes()) {
        refused_line = refused_line || n.find("refused") != std::string::npos;
        taken_line = taken_line || n.find("Crawl (234) asked and taken") != std::string::npos;
    }
    CHECK_FALSE(refused_line);
    CHECK(taken_line);
    CHECK(d.Skip(kBsa, Req(134), false));     // crawling: skipped as before
    CHECK(d.Skip(kBsa, Req(0, 1), false));    // ... on every slot (a reaction may not stand our Link up)
}

TEST_CASE("dbno body (row 190): a 3 all the same is asked again the next frame, and is no refusal") {
    Guest g;
    Crawl d;
    d.Want(Want(false));
    d.Skip(kBsa, Req(verb::kWait), false);
    d.Want(Want(true));
    RunFrame(d, g, 1000);
    CHECK(d.Skip(kBsa, Req(verb::kWait), false));
    CHECK(Verbs(RunFrame(d, g, 1016, Crawl::kSlotBusy)) == std::vector<std::int32_t>{verb::kCrawl});
    CHECK(d.Skip(kBsa, Req(verb::kWait), false));  // still a round: still skipped
    CHECK(Verbs(RunFrame(d, g, 1032, 0)) == std::vector<std::int32_t>{verb::kCrawl});  // not kAskEveryMs later
    CHECK(Verbs(RunFrame(d, g, 1048, 0)).empty());
    const auto t = d.Totals();
    CHECK(t.busy == 1);
    CHECK(t.refused == 0);
    for (const auto& n : d.TakeNotes()) {
        CHECK(n.find("refused") == std::string::npos);
    }
}

TEST_CASE("dbno body (row 190): a world's verb let through on our slot holds our ask back that frame") {
    // The game asks Land and then Wait in one frame: Land runs (the world's) and takes the slot, the Wait is
    // skipped, and an ask of ours would get 3 (the adult run of 11-16: six in a row, the whole round).
    Guest g;
    Crawl c;
    Crawling(c, g);
    CHECK_FALSE(c.Skip(kBsa, Req(verb::kFall, 2), false));  // off a ledge
    RunFrame(c, g, 1100);
    const auto asked = c.Totals().asked;
    for (std::uint64_t ms = 1116; ms < 1500; ms += 16) {
        CHECK_FALSE(c.Skip(kBsa, Req(verb::kLand, 2), false));
        c.Skip(kBsa, Req(verb::kWait, 2), false);
        CHECK(Verbs(RunFrame(c, g, ms, Crawl::kSlotBusy)).empty());
    }
    CHECK(c.Totals().asked == asked);
    CHECK(c.Totals().busy == 0);
    // Landed: only the Wait, skipped; the crawl is asked and taken.
    CHECK(c.Skip(kBsa, Req(verb::kWait, 2), false));
    CHECK(Verbs(RunFrame(c, g, 1500)) == std::vector<std::int32_t>{verb::kCrawl});
    CHECK(c.Skip(kBsa, Req(134, 2), false));
}

TEST_CASE("dbno body (row 190): a crawl the game does not take on the spot is not asked for ever") {
    // Geno's boss run: 162 and 155 'refused (3)' lines, one every 500 ms for the whole downing: each ground
    // Walk / Wait of the game's reset the count. Now: rounds of at most kMaxAsks, kRetryMs apart, kSpotRounds of
    // them after the first; then nothing until our Link really moves.
    for (const std::uint64_t answer : {std::uint64_t{2}, Crawl::kSlotBusy}) {
        Guest g;
        Crawl c;
        c.Want(Want(false));
        c.Skip(kBsa, Req(verb::kWait), false);
        c.Want(Want(true));
        int asks = 0;
        int skipped = 0;
        for (std::uint64_t ms = 1000; ms < 121000; ms += 16) {  // two minutes of Walk / Wait every frame
            skipped += c.Skip(kBsa, Req((ms / 16) % 2 == 0 ? verb::kWait : verb::kWalk), false) ? 1 : 0;
            asks += static_cast<int>(Verbs(RunFrame(c, g, ms, answer)).size());
        }
        const int rounds = 1 + Crawl::kSpotRounds;
        if (answer == Crawl::kSlotBusy) {
            CHECK(asks == rounds * Crawl::kMaxAsks);  // each round runs out of asks
            CHECK(c.Totals().refused == 0);
        } else {
            CHECK(asks == rounds);  // a real refusal ends its round at once
            CHECK(c.Totals().refused == static_cast<std::uint64_t>(rounds));
        }
        CHECK(skipped <= rounds * (Crawl::kMaxAsks + 1));  // the game's own run again once a round is over
        CHECK(c.Totals().rounds == static_cast<std::uint64_t>(rounds));
        std::size_t lines = 0;
        for (std::uint64_t ms = 121000; ms < 122000; ms += 16) {
            lines += c.TakeNotes().size();
            c.Skip(kBsa, Req(verb::kWait), false);
            RunFrame(c, g, ms, answer);
        }
        CHECK(lines <= 32);  // (what was noted before; nothing new)

        // A real move of our Link (a ladder: the game's own, it runs), then the ground: a new round at once.
        CHECK_FALSE(c.Skip(kBsa, Req(71), false));
        CHECK(Verbs(RunFrame(c, g, 122000, answer)).empty());
        CHECK_FALSE(c.Skip(kBsa, Req(verb::kWait), false));  // let through (no round yet): the slot is busy
        CHECK(Verbs(RunFrame(c, g, 122016, answer)).empty());
        CHECK(c.Skip(kBsa, Req(verb::kWait), false));
        CHECK(Verbs(RunFrame(c, g, 122032, 0)) == std::vector<std::int32_t>{verb::kCrawl});
        CHECK(c.Skip(kBsa, Req(134), false));  // taken: crawling
    }
}

TEST_CASE("dbno body: the verbs by age (Crawl down for both, up: Wait, or LDamageStandUp from the adult's pose)") {
    CHECK(DownVerb(false) == verb::kCrawl);
    CHECK(DownVerb(true) == verb::kCrawl);
    CHECK(UpVerb(false) == verb::kWait);
    CHECK(UpVerb(true) == verb::kLDamageStandUp);
    CHECK(std::string(VerbName(verb::kLDamageStandUp)) == "LDamageStandUp");
    CHECK(PoseWanted(true, true, false, true, false));
    CHECK_FALSE(PoseWanted(false, true, false, true, false));  // a child: the crawl's own clips
    CHECK_FALSE(PoseWanted(true, false, false, true, false));  // up
    CHECK_FALSE(PoseWanted(true, true, true, true, false));    // an event drives him
    CHECK_FALSE(PoseWanted(true, true, false, false, false));  // the crawl not taken (yet, or a fall)
    CHECK_FALSE(PoseWanted(true, true, false, true, true));    // on a horse
    CHECK(Riding("HorseWait"));
    CHECK(Riding("HorseMove"));
    CHECK(Riding("AimHorseLowerF"));
    CHECK(Riding("RideonRunHorse"));
    CHECK(Riding("RideOnDirectHorse"));
    CHECK(Riding("DismountHorse"));
    CHECK_FALSE(Riding("Wait"));
    CHECK_FALSE(Riding("Crouch"));
    CHECK_FALSE(Riding(std::string(kLyingPose)));
    // fix-dbno-adult-pose-0144: the held pose is the one-clip start pose, the stand-up the game's own selector tree.
    CHECK(kLyingPose == "DamageLStandStartPose");
    CHECK(kStandUpPose == "DamageLStand");
    CHECK(AdultLyingCommand("DamageLStandStartPose"));
    CHECK(AdultLyingCommand("DamageLStand"));
    CHECK_FALSE(AdultLyingCommand("DamageL"));
    CHECK_FALSE(AdultLyingCommand("Crouch"));
    CHECK_FALSE(Riding(std::string(kStandUpPose)));
}

TEST_CASE("dbno body: slot 0 is read as the puppets read it") {
    Guest g;
    CHECK_FALSE(ReadSlot0(g, kActor));  // no AS controller
    CHECK_FALSE(ReadSlot0(g, 0));
    MakeAs(g, "Crouch", 1.0f);
    const auto s = ReadSlot0(g, kActor);
    REQUIRE(s);
    CHECK(s->name == "Crouch");
    CHECK(s->rate == 1.0f);
    SetAs(g, "DamageLStandStartPose", 0.0f);
    CHECK(ReadSlot0(g, kActor)->name == "DamageLStandStartPose");
    CHECK(ReadSlot0(g, kActor)->rate == 0.0f);
}

TEST_CASE("dbno body: a downed adult in Crawl lies in the game's DamageLStandStartPose held at frame 0, gets up with DamageLStand") {
    Guest g;
    MakeAs(g, "Wait", 1.0f);
    Crawl c;
    c.Want(Want(false, false, true, kActor));
    c.Skip(kBsa, Req(verb::kWait, 2), false);
    c.Want(Want(true, false, true, kActor));
    auto f = RunFrame(c, g, 984);
    CHECK(Verbs(f).empty());
    CHECK(Plays(f).empty());  // not in our Crawl yet: nothing played
    CHECK(c.Skip(kBsa, Req(verb::kWait, 2), false));
    f = RunFrame(c, g, 1000);
    CHECK(Verbs(f) == std::vector<std::int32_t>{verb::kCrawl});
    CHECK(Plays(f).empty());
    SetAs(g, "Crouch", 1.0f);  // the crawl's own command (no clips on an adult: he stood upright)
    f = RunFrame(c, g, 1100);
    REQUIRE(Plays(f).size() == 1);
    CHECK(Plays(f)[0].as == "DamageLStandStartPose");
    CHECK(Plays(f)[0].rate == 0.0f);  // held: frame 0 is him lying
    // crawl-adult-pose (rc17j: he knelt, knees bent, arms out): with the game's default fade-in from the standing
    // pose, a rate-0 hold never finishes the fade; asked with ForceFadeInFrame 0 he lies in frame 0 at once.
    CHECK(Plays(f)[0].fade_in == 0.0f);
    CHECK(ReadSlot0(g, kActor)->name == "DamageLStandStartPose");
    CHECK(RunFrame(c, g, 1200).empty());  // held: nothing more
    CHECK(RunFrame(c, g, 1300).empty());
    // The game plays its own on slot 0 (the crawl's move): played again, held.
    SetAs(g, "Crouch", 1.0f);
    f = RunFrame(c, g, 1400);
    REQUIRE(Plays(f).size() == 1);
    CHECK(Plays(f)[0].rate == 0.0f);
    CHECK(Plays(f)[0].fade_in == 0.0f);  // played again: no fade from the game's pose either
    CHECK(c.Totals().poses == 2);
    CHECK(c.Skip(kBsa, Req(verb::kLDamageStandUp, 2), false));  // the game's own stand-up while down: skipped

    // Revived (held A): the game's own Walk / Wait on our slot is skipped from
    // the up frame on, the pose plays on at rate 1 (the game's stand-up) and
    // the game's LDamageStandUp is asked.
    c.Want(Want(false, false, true, kActor));
    CHECK(c.Skip(kBsa, Req(verb::kWait, 2), false));
    CHECK_FALSE(c.Skip(kBsa, Req(134, 1), false));  // another slot's: the game's
    f = RunFrame(c, g, 2000);
    REQUIRE(Plays(f).size() == 1);
    CHECK(Plays(f)[0].as == "DamageLStand");  // the game's own stand-up (the command its LDamageStandUp plays)
    CHECK(Plays(f)[0].rate == 1.0f);
    CHECK(Plays(f)[0].fade_in == -1.0f);  // the stand-up plays on from the held frame with the game's own fade
    CHECK(Verbs(f) == std::vector<std::int32_t>{verb::kLDamageStandUp});
    CHECK(c.Totals().releases == 1);
    // Taken: the game's own run again, nothing more is asked or played.
    CHECK_FALSE(c.Skip(kBsa, Req(verb::kWait, 2), false));
    CHECK(RunFrame(c, g, 2100).empty());
    SetAs(g, "Wait", 1.0f);
    CHECK(RunFrame(c, g, 2200).empty());
    CHECK(RunFrame(c, g, 2300).empty());
}

TEST_CASE("dbno body: getting up, a stand-up the game keeps held is played on again (bounded), a busy slot asked again") {
    Guest g;
    MakeAs(g, "Wait", 1.0f);
    Crawl c;
    c.Want(Want(false, false, true, kActor));
    c.Skip(kBsa, Req(verb::kWait, 2), false);
    c.Want(Want(true, false, true, kActor));
    RunFrame(c, g, 984);
    c.Skip(kBsa, Req(verb::kWait, 2), false);
    REQUIRE(Verbs(RunFrame(c, g, 1000)) == std::vector<std::int32_t>{verb::kCrawl});
    REQUIRE(Plays(RunFrame(c, g, 1100)).size() == 1);
    c.Want(Want(false, false, true, kActor));
    auto f = RunFrame(c, g, 2000, CoopDbno::Body::Crawl::kSlotBusy);  // 3: asked again next frame
    CHECK(Verbs(f) == std::vector<std::int32_t>{verb::kLDamageStandUp});
    CHECK(c.Skip(kBsa, Req(verb::kWait, 2), false));  // still left to ours
    SetAs(g, "DamageLStand", 0.0f);  // the game's own ask of the same command kept it held
    f = RunFrame(c, g, 2100);
    CHECK(Plays(f).size() == 1);
    CHECK(Verbs(f) == std::vector<std::int32_t>{verb::kLDamageStandUp});
    int plays = 0;
    for (std::uint64_t ms = 2200; ms < 4000; ms += 100) {
        SetAs(g, "DamageLStand", 0.0f);
        plays += static_cast<int>(Plays(RunFrame(c, g, ms)).size());
    }
    CHECK(plays + 2 <= kMaxReleases);  // never played for ever
    CHECK(c.Totals().releases <= static_cast<std::uint64_t>(kMaxReleases));
    CHECK_FALSE(c.Skip(kBsa, Req(verb::kWait, 2), false));  // the round is over: the game's own runs
}

TEST_CASE("dbno body (A278): the ground's DamageS in the gap of the up keeps our rate 0: the stand-up is played at rate 1 all the same") {
    // Kicked while down: hearts back, verb 85 taken, and he lay there for good. The up lets the pose go on one thread,
    // the stand-up is played on another; between them the ground verb's own slot play (no rate of its own) lands.
    Guest g;
    MakeAs(g, "Wait", 1.0f);
    Crawl c;
    c.Want(Want(false, false, true, kActor));
    c.Skip(kBsa, Req(verb::kWait, 2), false);
    c.Want(Want(true, false, true, kActor));
    RunFrame(c, g, 984);
    c.Skip(kBsa, Req(verb::kWait, 2), false);
    REQUIRE(Verbs(RunFrame(c, g, 1000)) == std::vector<std::int32_t>{verb::kCrawl});
    REQUIRE(Plays(RunFrame(c, g, 1100)).size() == 1);
    c.Want(Want(false, false, true, kActor));
    SetAs(g, "DamageS", 0.0f);  // the game's slot play main+0x2028f0: the name changes, the slot's rate stays
    auto f = RunFrame(c, g, 2000);
    REQUIRE(Plays(f).size() == 1);
    CHECK(Plays(f)[0].as == "DamageLStand");
    CHECK(Plays(f)[0].rate == 1.0f);
    CHECK(Verbs(f) == std::vector<std::int32_t>{verb::kLDamageStandUp});
    CHECK(ReadSlot0(g, kActor)->rate == 1.0f);
    SetAs(g, "Wait", 1.0f);
    CHECK(RunFrame(c, g, 2100).empty());  // over: the game's own
    SetAs(g, "Wait", 0.0f);
    CHECK(RunFrame(c, g, 2200).empty());  // (a rate 0 that is not ours is never touched)
}

TEST_CASE("dbno body (A278): a down that ends in an event leaves no rate 0 on our Link's slot") {
    Guest g;
    Crawl c;
    MakeAs(g, "Wait", 1.0f);
    c.Want(Want(false, false, true, kActor));
    c.Skip(kBsa, Req(verb::kWait, 2), false);
    c.Want(Want(true, false, true, kActor));
    RunFrame(c, g, 984);
    c.Skip(kBsa, Req(verb::kWait, 2), false);
    REQUIRE(Verbs(RunFrame(c, g, 1000)) == std::vector<std::int32_t>{verb::kCrawl});
    REQUIRE(Plays(RunFrame(c, g, 1100)).size() == 1);
    c.Want(Want(true, true, true, kActor));
    SetAs(g, "Wait", 0.0f);
    CHECK(Plays(RunFrame(c, g, 1200)).empty());  // the event's own body
    c.Want(Want(false, false, true, kActor));    // up, the event over
    const auto f = Plays(RunFrame(c, g, 2000));
    REQUIRE(f.size() == 1);
    CHECK(f[0].as == "Wait");  // the game's own command, not our stand-up
    CHECK(f[0].rate == 1.0f);
    CHECK(ReadSlot0(g, kActor)->rate == 1.0f);
    SetAs(g, "Wait", 1.0f);
    CHECK(Plays(RunFrame(c, g, 2100)).empty());
}

TEST_CASE("dbno body: a refused stand-up leaves the game's own Wait to stand the adult up") {
    Guest g;
    MakeAs(g, "Wait", 1.0f);
    Crawl c;
    c.Want(Want(false, false, true, kActor));
    c.Skip(kBsa, Req(verb::kWait, 2), false);
    c.Want(Want(true, false, true, kActor));
    RunFrame(c, g, 984);
    c.Skip(kBsa, Req(verb::kWait, 2), false);
    RunFrame(c, g, 1000);
    RunFrame(c, g, 1100);
    c.Want(Want(false, false, true, kActor));
    CHECK(Verbs(RunFrame(c, g, 2000, 2)) == std::vector<std::int32_t>{verb::kLDamageStandUp});
    CHECK_FALSE(c.Skip(kBsa, Req(verb::kWait, 2), false));
    CHECK(Verbs(RunFrame(c, g, 2100)).empty());
}

TEST_CASE("dbno body: refusals while down are noted three times, then counted only") {
    Guest g;
    Crawl c;
    c.Want(Want(false));
    c.Skip(kBsa, Req(verb::kWait), false);
    c.Want(Want(true));
    c.TakeNotes();
    // A boss fight: events come and go while our Link lies there, each a fresh round of asks, all refused.
    std::uint64_t ms = 1000;
    for (int round = 0; round < 20; ++round) {
        c.Want(Want(true, true));
        RunFrame(c, g, ms += 100, 2);
        c.Want(Want(true));
        RunFrame(c, g, ms += 100, 2);
    }
    int noted = 0;
    for (const auto& n : c.TakeNotes()) {
        noted += n.find("refused") != std::string::npos ? 1 : 0;
    }
    CHECK(noted == 3);
    CHECK(c.Totals().refused >= 20);
    // Up and down again: noted again.
    c.Want(Want(false));
    RunFrame(c, g, ms += 100);
    c.Want(Want(true));
    RunFrame(c, g, ms += 5000, 2);
    int again = 0;
    for (const auto& n : c.TakeNotes()) {
        again += n.find("refused") != std::string::npos ? 1 : 0;
    }
    CHECK(again == 1);
}

TEST_CASE("dbno body (row 190 + PR #308): slot-busy waits are noted three times a downing too, then counted only") {
    Guest g;
    Crawl c;
    c.Want(Want(false));
    c.Skip(kBsa, Req(verb::kWait), false);
    c.Want(Want(true));
    c.TakeNotes();
    // A boss fight: each event starts a new round; every ask answered 3 (the slot took a request that frame).
    std::uint64_t ms = 1000;
    for (int round = 0; round < 20; ++round) {
        c.Want(Want(true, true));
        RunFrame(c, g, ms += 100, 3);
        c.Want(Want(true));
        RunFrame(c, g, ms += 100, 3);
    }
    int noted = 0;
    for (const auto& n : c.TakeNotes()) {
        noted += n.find("waits") != std::string::npos ? 1 : 0;
    }
    CHECK(noted == 3);
    CHECK(c.Totals().busy >= 20);
    CHECK(c.Totals().refused == 0);  // (3 is not a refusal)
}

TEST_CASE("dbno body: a child whose game crawl runs is played no pose (the crawl has its own clips)") {
    Guest g;
    MakeAs(g, "Wait", 1.0f);
    Crawl c;
    c.Want(Want(false, false, false, kActor));
    c.Skip(kBsa, Req(verb::kWait, 2), false);
    c.Want(Want(true, false, false, kActor));
    RunFrame(c, g, 984);
    c.Skip(kBsa, Req(verb::kWait, 2), false);
    CHECK(Verbs(RunFrame(c, g, 1000)) == std::vector<std::int32_t>{verb::kCrawl});
    for (std::uint64_t ms = 1100; ms < 3000; ms += 100) {
        SetAs(g, "Crouch", 1.0f);
        CHECK(Plays(RunFrame(c, g, ms)).empty());
    }
    c.Want(Want(false, false, false, kActor));
    CHECK_FALSE(c.Skip(kBsa, Req(verb::kWait, 2), false));  // no stand-up round for a child
    const auto f = RunFrame(c, g, 4000);
    CHECK(Plays(f).empty());
    CHECK(Verbs(f).empty());  // (the game's own Wait took the slot this frame: it stands him up)
    CHECK(c.Totals().poses == 0);
}

TEST_CASE("dbno body: an age change or a new Link while down: the pose goes with the Link it was put on") {
    Guest g;
    MakeAs(g, "Wait", 1.0f);
    Crawl c;
    c.Want(Want(false, false, true, kActor));
    c.Skip(kBsa, Req(verb::kWait, 2), false);
    c.Want(Want(true, false, true, kActor));
    RunFrame(c, g, 984);
    c.Skip(kBsa, Req(verb::kWait, 2), false);
    RunFrame(c, g, 1000);
    REQUIRE(Plays(RunFrame(c, g, 1100)).size() == 1);
    // The age change is an event (the Master Sword's pedestal, the Song of
    // Time): nothing played meanwhile.
    c.Want(Want(true, true, true, kActor));
    SetAs(g, "EvtWait", 1.0f);
    CHECK(Plays(RunFrame(c, g, 1200)).empty());
    // A child after it (a new Link actor): the crawl asked again (kAskEveryMs after the last), no pose.
    MakeAs(g, "Wait", 1.0f, kActor2);
    c.Want(Want(true, false, false, kActor2));
    CHECK(c.Skip(kBsa, Req(verb::kWait, 2), false));
    auto f = RunFrame(c, g, 1600);
    CHECK(Verbs(f) == std::vector<std::int32_t>{verb::kCrawl});
    CHECK(Plays(f).empty());
    CHECK(Plays(RunFrame(c, g, 1700)).empty());
    // Back to an adult (a new Link again): laid down on that one, once our Crawl is his (fix-dbno-world-check-no-
    // work-0144: the old Link's Crawl is not this one's: asked on him first).
    MakeAs(g, "Crouch", 1.0f, kActor);
    c.Want(Want(true, false, true, kActor));
    bool crawl_asked = false;
    std::vector<Made> posed;
    std::uint64_t ms = 1800;
    for (; ms < 4000 && posed.empty(); ms += 100) {
        c.Skip(kBsa, Req(verb::kWait, 2), false);
        f = RunFrame(c, g, ms);
        crawl_asked = crawl_asked || Verbs(f) == std::vector<std::int32_t>{verb::kCrawl};
        posed = Plays(f);
        CHECK((posed.empty() || crawl_asked));  // (never posed before our Crawl was taken on him)
    }
    CHECK(crawl_asked);
    REQUIRE(posed.size() == 1);
    CHECK(posed[0].rate == 0.0f);
    // A reload (Game Over, a scene's re-entry) gives a new Link that is up:
    // no stand-up, nothing played on it.
    MakeAs(g, "Wait", 1.0f, kActor2);
    c.Want(Want(false, false, true, kActor2));
    CHECK_FALSE(c.Skip(kBsa, Req(verb::kWait, 2), false));
    f = RunFrame(c, g, ms + 100);
    CHECK(Plays(f).empty());
    for (const auto v : Verbs(f)) {
        CHECK(v != verb::kLDamageStandUp);
    }
}

TEST_CASE("dbno body: a downed adult on a horse is asked no crawl until he is off it") {
    Guest g;
    MakeAs(g, "Wait", 1.0f);
    Crawl c;
    c.Want(Want(false, false, true, kActor));
    c.Skip(kBsa, Req(verb::kWait, 2), false);
    SetAs(g, "HorseMove", 1.0f);
    c.Want(Want(true, false, true, kActor));
    int asks = 0;
    for (std::uint64_t ms = 1000; ms < 5000; ms += 100) {
        const auto f = RunFrame(c, g, ms);
        asks += static_cast<int>(Verbs(f).size());
        CHECK(Plays(f).empty());
        CHECK_FALSE(c.Skip(kBsa, Req(verb::kWait, 2), false));  // the game's ride goes on
    }
    CHECK(asks == 0);
    CHECK(c.Totals().riding > 0);
    SetAs(g, "Wait", 1.0f);  // off the horse
    RunFrame(c, g, 5000);    // (the game's Wait of the last frame took the slot)
    CHECK(c.Skip(kBsa, Req(verb::kWait, 2), false));
    CHECK(Verbs(RunFrame(c, g, 5100)) == std::vector<std::int32_t>{verb::kCrawl});
    SetAs(g, "Crouch", 1.0f);
    CHECK(Plays(RunFrame(c, g, 5200)).size() == 1);
}

TEST_CASE("dbno body: a fall while the adult lies: the game's own plays, laid down again on the ground") {
    Guest g;
    MakeAs(g, "Wait", 1.0f);
    Crawl c;
    c.Want(Want(false, false, true, kActor));
    c.Skip(kBsa, Req(verb::kWait, 2), false);
    c.Want(Want(true, false, true, kActor));
    RunFrame(c, g, 984);
    c.Skip(kBsa, Req(verb::kWait, 2), false);
    RunFrame(c, g, 1000);
    REQUIRE(Plays(RunFrame(c, g, 1100)).size() == 1);
    CHECK_FALSE(c.Skip(kBsa, Req(verb::kFall, 2), false));
    SetAs(g, "Fall", 1.0f);
    for (std::uint64_t ms = 1200; ms < 2000; ms += 100) {
        CHECK(Plays(RunFrame(c, g, ms, 2)).empty());  // the game's fall plays
    }
    SetAs(g, "Land", 1.0f);
    CHECK(c.Skip(kBsa, Req(verb::kWait, 2), false));
    CHECK(Verbs(RunFrame(c, g, 2000)) == std::vector<std::int32_t>{verb::kCrawl});
    CHECK(Plays(RunFrame(c, g, 2100)).size() == 1);  // lying again
}

TEST_CASE("dbno body: solo or up, an adult with no downed state is never read or played") {
    Guest g;
    MakeAs(g, "Wait", 1.0f);
    Crawl c;
    c.Want(Want(false, false, true, kActor));
    for (std::uint64_t ms = 0; ms < 3000; ms += 100) {
        CHECK(RunFrame(c, g, ms).empty());
        CHECK_FALSE(c.Skip(kBsa, Req(verb::kWait, 2), false));
        CHECK_FALSE(c.Skip(kBsa, Req(verb::kLDamageStandUp, 2), false));
    }
    CHECK(c.Totals().poses == 0);
    CHECK(c.Totals().releases == 0);
}

TEST_CASE("dbno body: a fall or water while crawling passes, and the crawl is asked again on the ground") {
    Guest g;
    Crawl c;
    Crawling(c, g);
    CHECK_FALSE(c.Skip(kBsa, Req(verb::kFall), false));  // off a ledge
    CHECK(c.Totals().passed == 1);
    CHECK_FALSE(c.Skip(kBsa, Req(verb::kLand), false));  // no longer crawling: the game's
    CHECK_FALSE(c.Skip(kBsa, Req(134), false));
    // Not asked while the world moves our Link.
    int asks = 0;
    for (std::uint64_t ms = 1100; ms < 9000; ms += 100) {
        asks += static_cast<int>(Verbs(RunFrame(c, g, ms, 2)).size());
    }
    CHECK(asks == 0);
    // Back on the ground (the game's own Wait, skipped: it would take the
    // slot): asked at once, taken, skipping again.
    CHECK(c.Skip(kBsa, Req(verb::kWait), false));
    CHECK(Verbs(RunFrame(c, g, 9000)) == std::vector<std::int32_t>{verb::kCrawl});
    CHECK(c.Skip(kBsa, Req(134), false));

    // Swimming: passes the same way.
    CHECK_FALSE(c.Skip(kBsa, Req(verb::kSwim), false));
    CHECK(c.Totals().passed == 2);
}

namespace {

// downed-ledge-0122: Crawling, for our Link's own actor (either age): his Crawl asked and taken at 1000 ms.
void CrawlingAs(Crawl& c, Guest& g, bool adult) {
    SetAnchor(std::nullopt);  // (no CrawlAnchor wanted: a child's Crawl is asked at once, as before row 337)
    g_world_yes.clear();
    g_world_calls.clear();
    c.Want(Want(false, false, adult, kActor));
    c.Skip(kBsa, Req(verb::kWait, 2), false);
    c.Want(Want(true, false, adult, kActor));
    REQUIRE(Verbs(RunFrame(c, g, 984)).empty());
    REQUIRE(c.Skip(kBsa, Req(verb::kWait, 2), false));
    REQUIRE(Verbs(RunFrame(c, g, 1000)) == std::vector<std::int32_t>{verb::kCrawl});
}

}  // namespace

TEST_CASE("dbno body (downed-ledge-0122): crawling, the game's own Swim / Fall / Slide checks are asked for him each frame") {
    for (const bool adult : {false, true}) {
        CAPTURE(adult);
        Guest g;
        MakeAs(g, "Wait", 1.0f);
        Crawl c;
        CrawlingAs(c, g, adult);
        // Every frame while crawling: the three checks in the game's own order, on our Link, nothing asked on a no.
        for (std::uint64_t ms = 1100; ms <= 1500; ms += 100) {
            g_world_calls.clear();
            CHECK(Verbs(RunFrame(c, g, ms)).empty());
            REQUIRE(g_world_calls.size() == kWorldChecks.size());
            for (std::size_t i = 0; i < kWorldChecks.size(); ++i) {
                CHECK(g_world_calls[i].first == kWorldChecks[i].function);
                CHECK(g_world_calls[i].second == kActor);
            }
        }
        CHECK(c.Totals().world_moves == 0);
        // The checks are the game's judgment's own (main+0x7fb090: Swim, then Fall, then Slide).
        CHECK(kWorldChecks[0].function == 0x7f5390);
        CHECK(kWorldChecks[0].verb == 84);
        CHECK(kWorldChecks[1].function == 0x7f76b0);
        CHECK(kWorldChecks[1].verb == 33);
        CHECK(kWorldChecks[2].function == 0x7f7c80);
        CHECK(kWorldChecks[2].verb == 35);
    }
}

TEST_CASE("dbno body (downed-ledge-0122): over a ledge, in deep water or on a steep slope he is given to the world, and crawls again on the ground") {
    for (const bool adult : {false, true}) {
        for (const WorldCheck& w : kWorldChecks) {
            CAPTURE(adult);
            CAPTURE(w.verb);
            Guest g;
            MakeAs(g, "Wait", 1.0f);
            Crawl c;
            CrawlingAs(c, g, adult);
            RunFrame(c, g, 1100);
            // He is steered (or crawls) off the edge: the game's check says yes, its verb is asked on his slot.
            g_world_yes = {w.function};
            g_world_calls.clear();
            CHECK(Verbs(RunFrame(c, g, 1200)) == std::vector<std::int32_t>{w.verb});
            REQUIRE_FALSE(g_world_calls.empty());
            CHECK(g_world_calls.back().first == w.function);  // (no check after the first yes)
            CHECK(c.Totals().world_moves == 1);
            // Taken: the crawl is over, the world moves him: no check, no crawl, no steer of ours while it does.
            for (std::uint64_t ms = 1300; ms < 3000; ms += 100) {
                g_world_calls.clear();
                const auto f = RunFrame(c, g, ms, 2);
                CHECK(Verbs(f).empty());
                CHECK(g_world_calls.empty());
                CHECK(Count(f, addr::kMoveTurn) == 0);
                CHECK(Count(f, addr::kMoverSet) == 0);
            }
            // The game's own fall / swim / slide verbs on his slot run (they are the world's).
            CHECK_FALSE(c.Skip(kBsa, Req(verb::kLand), false));
            CHECK_FALSE(c.Skip(kBsa, Req(verb::kSwim), false));
            CHECK_FALSE(c.Skip(kBsa, Req(verb::kSlideLand), false));
            // On the ground again (the game's own Wait): the crawl is asked again, and the checks run again.
            g_world_yes.clear();
            CHECK(c.Skip(kBsa, Req(verb::kWait), false));
            CHECK(Verbs(RunFrame(c, g, 3000)) == std::vector<std::int32_t>{verb::kCrawl});
            g_world_calls.clear();
            CHECK(Verbs(RunFrame(c, g, 3100)).empty());
            CHECK(g_world_calls.size() == kWorldChecks.size());
            CHECK(c.Totals().world_moves == 1);
        }
    }
}

TEST_CASE("dbno body (downed-ledge-0122): the first yes wins, a busy slot is asked again, a refusal keeps the crawl") {
    Guest g;
    MakeAs(g, "Wait", 1.0f);
    Crawl c;
    CrawlingAs(c, g, true);
    // Deep water at a ledge: Swim and Fall both yes: Swim, as the game's judgment answers.
    g_world_yes = {addr::kWantsSwim, addr::kWantsFall};
    g_world_calls.clear();
    CHECK(Verbs(RunFrame(c, g, 1100, Crawl::kSlotBusy)) == std::vector<std::int32_t>{verb::kSwim});
    CHECK(g_world_calls.size() == 1);
    CHECK(c.Totals().world_moves == 0);  // the slot took another request this frame: still crawling
    CHECK(Verbs(RunFrame(c, g, 1200, 2)) == std::vector<std::int32_t>{verb::kSwim});  // asked again next frame
    CHECK(c.Totals().world_moves == 0);  // a real refusal: the game keeps him in its crawl
    CHECK(Verbs(RunFrame(c, g, 1300)) == std::vector<std::int32_t>{verb::kSwim});
    CHECK(c.Totals().world_moves == 1);
    bool noted = false;
    for (const std::string& line : c.TakeNotes()) {
        noted = noted || line.find("the game's own check wants Swim (84) where he crawls") != std::string::npos;
    }
    CHECK(noted);
}

TEST_CASE("dbno body (downed-ledge-0122): no check while not in our crawl (up, an event, carried, no Link, a fall)") {
    Guest g;
    MakeAs(g, "Wait", 1.0f);
    Crawl c;
    CrawlingAs(c, g, false);
    g_world_yes = {addr::kWantsFall};
    // An event of ours (a carry is one: row 317): the event moves him.
    c.Want(Want(true, true, false, kActor));
    g_world_calls.clear();
    CHECK(Verbs(RunFrame(c, g, 1100)).empty());
    CHECK(g_world_calls.empty());
    // Up again (revived): no check.
    c.Want(Want(false, false, false, kActor));
    for (std::uint64_t ms = 1200; ms < 1600; ms += 100) {
        RunFrame(c, g, ms);
    }
    g_world_calls.clear();
    RunFrame(c, g, 1700);
    CHECK(g_world_calls.empty());
    // A down with no Link actor known: nothing called.
    Crawl d;
    SetAnchor(std::nullopt);
    d.Want(Want(false));
    d.Skip(kBsa, Req(verb::kWait, 2), false);
    d.Want(Want(true));
    RunFrame(d, g, 984);
    d.Skip(kBsa, Req(verb::kWait, 2), false);
    REQUIRE(Verbs(RunFrame(d, g, 1000)) == std::vector<std::int32_t>{verb::kCrawl});
    g_world_calls.clear();
    CHECK(Verbs(RunFrame(d, g, 1100)).empty());
    CHECK(g_world_calls.empty());
    // The game's own Fall let through while crawling (Skip): no check of ours on top while it moves him.
    Crawl e;
    CrawlingAs(e, g, true);
    CHECK_FALSE(e.Skip(kBsa, Req(verb::kFall), false));
    g_world_yes = {addr::kWantsFall};
    g_world_calls.clear();
    CHECK(Verbs(RunFrame(e, g, 1100)).empty());
    CHECK(g_world_calls.empty());
    g_world_yes.clear();
}

TEST_CASE("dbno body (fix-dbno-world-check-no-work-0144): a Link torn down or remade while crawling is never called") {
    for (const bool adult : {false, true}) {
        CAPTURE(adult);
        Guest g;
        MakeAs(g, "Wait", 1.0f);
        Crawl c;
        CrawlingAs(c, g, adult);
        c.TakeNotes();
        g_world_yes = {addr::kWantsFall};
        // Character Select's Customize screen (a scene load, the title) takes his components away while the glue
        // still names him: no world check (main+0x7f76b0 wrote [0+0x1c34]), no ask, pose, steer or key call.
        const std::uint64_t none = 0;
        g.Write(kActor + addr::kActorComponents, &none, sizeof none);
        int lines = 0;
        for (std::uint64_t ms = 1100; ms < 1600; ms += 100) {
            g_world_calls.clear();
            c.Want(Want(true, false, adult, kActor));
            CHECK(RunFrame(c, g, ms).empty());
            CHECK(g_world_calls.empty());
            for (const std::string& line : c.TakeNotes()) {
                lines += line.find("has no component table or player work now") != std::string::npos ? 1 : 0;
            }
        }
        CHECK(lines == 1);  // (once per actor)
        // Still down, a new Link (remade at another address): our Crawl is asked on him first, then his checks run.
        MakeAs(g, "Wait", 1.0f, kActor2);
        c.Want(Want(true, false, adult, kActor2));
        c.Skip(kBsa, Req(verb::kWait, 2), false);
        g_world_calls.clear();
        g_world_yes.clear();
        bool asked = false;
        for (std::uint64_t ms = 1600; ms < 3000 && !asked; ms += 100) {
            const auto f = RunFrame(c, g, ms);
            asked = Verbs(f) == std::vector<std::int32_t>{verb::kCrawl};
            if (!asked) {
                CHECK(g_world_calls.empty());  // (not his crawl yet: no check)
                c.Skip(kBsa, Req(verb::kWait, 2), false);
            }
        }
        CHECK(asked);
        g_world_calls.clear();
        RunFrame(c, g, 3000);
        REQUIRE_FALSE(g_world_calls.empty());
        CHECK(g_world_calls.front().second == kActor2);
    }
    g_world_yes.clear();
}

TEST_CASE("dbno body (fix-stale-ai-node-new-link-0152): another Link is never asked with the old Link's node") {
    constexpr std::uint64_t kBsa2 = 0x1800, kNode2 = 0x3800;
    const auto asked_node = [](Guest& g) {
        std::uint64_t node = 0;
        g.Read(kBlock + bn::addr::kReqNode, &node, sizeof node);
        return node;
    };
    // Remade by a scene change or a save load: elsewhere, with the BSA at the same address, or the whole Link at the
    // same address (seen as torn down in between).
    for (const int remade : {0, 1, 2}) {
        CAPTURE(remade);
        Guest g;
        MakeAs(g, "Wait", 1.0f);
        Crawl c;
        CrawlingAs(c, g, false);
        REQUIRE(asked_node(g) == kNode);
        const std::uint64_t actor = remade == 2 ? kActor : kActor2;
        const std::uint64_t bsa = remade == 0 ? kBsa2 : kBsa;
        if (remade == 2) {
            const std::uint64_t none = 0;
            g.Write(kActor + addr::kActorComponents, &none, sizeof none);
            RunFrame(c, g, 1050);
        }
        MakeAs(g, "Wait", 1.0f, actor);
        Crawl::Wanted w = Want(true, false, false, actor);
        w.bsa = bsa;
        for (std::uint64_t ms = 1100; ms < 3100; ms += 100) {  // the load's fade: no ask of his seen yet
            c.Want(w);
            CHECK(Verbs(RunFrame(c, g, ms)).empty());
        }
        std::vector<std::int32_t> verbs;
        for (std::uint64_t ms = 3100; ms < 5000 && verbs.empty(); ms += 100) {
            c.Want(w);
            c.Skip(bsa, Req(verb::kWait, 2, kNode2), false);
            verbs = Verbs(RunFrame(c, g, ms));
        }
        CHECK(verbs == std::vector<std::int32_t>{verb::kCrawl});
        CHECK(asked_node(g) == kNode2);
    }
}

TEST_CASE("dbno body: nothing is asked before our Link's own node is known, nor when up") {
    Guest g;
    Crawl c;
    c.Want(Want(true));
    CHECK(Verbs(RunFrame(c, g, 1000)).empty());  // no node learnt yet
    c.Want(Want(false));
    c.Skip(kBsa, Req(verb::kWait, 2), false);   // learnt (up: not skipped)
    RunFrame(c, g, 1100);
    CHECK(RunFrame(c, g, 1200).empty());        // up, everything off again: nothing
}

TEST_CASE("dbno body: down -> Crawl once with the scheduler's node, up -> Wait once") {
    Guest g;
    Crawl c;
    c.Want(Want(false));
    c.Skip(kBsa, Req(77, 5, 0x7777), false);   // not Walk/Wait: not learnt from
    c.Skip(kBsa, Req(verb::kWalk, 2), false);  // the scheduler's main slot
    c.Want(Want(true));
    CHECK(Verbs(RunFrame(c, g, 984)).empty());  // (the Walk ran on the slot this frame)
    CHECK(Verbs(RunFrame(c, g, 1000)) == std::vector<std::int32_t>{verb::kCrawl});
    std::uint64_t node = 0;
    g.Read(kBlock + bn::addr::kReqNode, &node, sizeof node);
    CHECK(node == kNode);
    std::int32_t slot = -1;
    g.Read(kBlock + bn::addr::kReqSlot, &slot, sizeof slot);
    CHECK(slot == 2);
    CHECK(Verbs(RunFrame(c, g, 1100)).empty());  // taken: not asked again
    CHECK(Verbs(RunFrame(c, g, 5000)).empty());

    c.Want(Want(false));
    CHECK(Verbs(RunFrame(c, g, 6000)) == std::vector<std::int32_t>{verb::kWait});
    CHECK(Verbs(RunFrame(c, g, 6100)).empty());
    CHECK(c.Totals().asked == 2);
}

TEST_CASE("dbno body: up in a frame the game's own Wait ran: that stands our Link up, ours is not asked on top") {
    Guest g;
    Crawl c;
    Crawling(c, g);
    c.Want(Want(false));
    CHECK_FALSE(c.Skip(kBsa, Req(verb::kWait, 2), false));  // up: no longer skipped, it takes the slot
    const auto asked = c.Totals().asked;
    CHECK(Verbs(RunFrame(c, g, 6000, Crawl::kSlotBusy)).empty());
    CHECK(Verbs(RunFrame(c, g, 6016, Crawl::kSlotBusy)).empty());
    CHECK(c.Totals().asked == asked);
    bool said = false;
    for (const auto& n : c.TakeNotes()) {
        CHECK(n.find("refused") == std::string::npos);
        said = said || n.find("the game's own request stands it up") != std::string::npos;
    }
    CHECK(said);
}

TEST_CASE("dbno body: an event of ours pauses the crawl, it is asked again after") {
    Guest g;
    Crawl c;
    Crawling(c, g);
    c.Want(Want(true, true));
    CHECK(Verbs(RunFrame(c, g, 2000)).empty());
    c.Want(Want(true));
    CHECK(Verbs(RunFrame(c, g, 3000)) == std::vector<std::int32_t>{verb::kCrawl});
}

TEST_CASE("dbno body: the event shield (design-pause-run-v2) is the same key, alone: no unseen, no crawl, off after") {
    Guest g;
    Crawl c;
    g_lists = {};
    Crawl::Wanted w = Want(false, true);
    w.shielded = true;
    c.Want(w);
    const auto held = RunFrame(c, g, 1000);
    REQUIRE(Count(held, addr::kInvincibleNoReaction) == 1);
    CHECK(Count(held, addr::kEmitterSwitch) == 0);  // still perceived: only safe
    CHECK(Verbs(held).empty());                     // no crawl
    CHECK(g_lists.no_reaction.count({kLife, addr::kOurKey}) == 1);
    CHECK(RunFrame(c, g, 1100).empty());            // once
    // Downed while shielded: one key, the same writer (no second add).
    w.lying = true;
    c.Want(w);
    CHECK(Count(RunFrame(c, g, 1200), addr::kInvincibleNoReaction) == 0);
    w.lying = false;
    w.shielded = false;
    w.event = false;
    c.Want(w);
    const auto off = RunFrame(c, g, 2000);
    CHECK(Count(off, addr::kInvincibleNoReaction) == 1);
    CHECK_FALSE(g_lists.Holds(kLife, addr::kOurKey));
}

TEST_CASE("dbno body: shield and unseen through the game's own functions, on while down, off when up") {
    Guest g;
    Crawl c;
    g_lists = {};
    c.Want(Want(true));
    const auto down = RunFrame(c, g, 1000);
    REQUIRE(Count(down, addr::kInvincibleNoReaction) == 1);
    REQUIRE(Count(down, addr::kEmitterSwitch) == 1);
    for (const Made& m : down) {
        if (m.function == addr::kInvincibleNoReaction) {
            CHECK(m.x0 == kLife);
            CHECK(m.x1 == 1);  // Bool: add our key to the no-reaction list
            CHECK(m.x2 == kBlock + addr::kBlockKey);
        }
        if (m.function == addr::kEmitterSwitch) {
            CHECK(m.x0 == kEmitter + addr::kEmitterKeys);
            CHECK(m.x1 == kBlock + addr::kBlockKey);
            CHECK(m.x2 == 0);  // IsEnable 0: off
        }
    }
    CHECK(g_lists.no_reaction.count({kLife, addr::kOurKey}) == 1);
    CHECK(g_lists.emitter_off.count({kEmitter + addr::kEmitterKeys, addr::kOurKey}) == 1);
    CHECK(g_lists.other.empty());
    CHECK(RunFrame(c, g, 1100).empty());  // once
    CHECK(c.Totals().shield_on == 1);
    CHECK(c.Totals().unseen_on == 1);

    c.Want(Want(false));
    const auto up = RunFrame(c, g, 2000);
    CHECK(Count(up, addr::kInvincibleNoReaction) == 1);
    CHECK(Count(up, addr::kInvincibleList) == 0);  // the other list is never touched
    REQUIRE(Count(up, addr::kEmitterSwitch) == 1);
    for (const Made& m : up) {
        if (m.function == addr::kInvincibleNoReaction) {
            CHECK(m.x0 == kLife);
            CHECK(m.x1 == 0);  // Bool 0: our key taken out
        }
        if (m.function == addr::kEmitterSwitch) {
            CHECK(m.x2 == 1);  // IsEnable: on again
        }
    }
    // On -> off: our key is gone from every list the game keeps.
    CHECK_FALSE(g_lists.Holds(kLife, addr::kOurKey));
    CHECK_FALSE(g_lists.Holds(kEmitter + addr::kEmitterKeys, addr::kOurKey));
    CHECK(g_lists.no_reaction.empty());
    CHECK(g_lists.other.empty());
    CHECK(g_lists.emitter_off.empty());
    CHECK(RunFrame(c, g, 2100).empty());
}

TEST_CASE("dbno body: a new Link (scene change) gets them again, the old component is left alone") {
    Guest g;
    Crawl c;
    c.Want(Want(true));
    RunFrame(c, g, 1000);
    Crawl::Wanted w = Want(true);
    w.life = 0x2200;
    w.emitter = 0x4400;
    c.Want(w);
    const auto again = RunFrame(c, g, 1100);
    CHECK(Count(again, addr::kInvincibleNoReaction) == 1);
    CHECK(Count(again, addr::kEmitterSwitch) == 1);
    // Up while on a Link that has gone (the components changed again): no call on a freed component.
    Crawl::Wanted gone = Want(false);
    gone.life = 0x2300;
    gone.emitter = 0x4500;
    c.Want(gone);
    const auto up = RunFrame(c, g, 1200);
    CHECK(Count(up, addr::kInvincibleNoReaction) == 0);
    CHECK(Count(up, addr::kEmitterSwitch) == 0);
}

TEST_CASE("dbno body: down and up several times leaves none of our keys behind") {
    Guest g;
    Crawl c;
    g_lists = {};
    std::uint64_t ms = 1000;
    for (int i = 0; i < 3; ++i) {
        c.Want(Want(true));
        RunFrame(c, g, ms += 100);
        CHECK(g_lists.no_reaction.size() == 1);
        CHECK(g_lists.emitter_off.size() == 1);
        c.Want(Want(false));
        RunFrame(c, g, ms += 100);
        CHECK(g_lists.no_reaction.empty());
        CHECK(g_lists.emitter_off.empty());
    }
    CHECK(g_lists.other.empty());
}

TEST_CASE("dbno body: never down, the game is never called") {
    Guest g;
    Crawl c;
    c.Want(Want(false));
    c.Skip(kBsa, Req(verb::kWait), false);
    for (std::uint64_t ms = 1000; ms < 3000; ms += 100) {
        CHECK(RunFrame(c, g, ms).empty());
    }
}

// Issue 150 with row 113: a downed teammate's puppet in our game is unseen too.
namespace {
constexpr std::uint64_t kPuppet = 0x60000;   // player 2's puppet actor
constexpr std::uint64_t kTable = 0x61000;    // its component table
constexpr std::uint64_t kPuppetEmitter = 0x62000;

void GivePuppet(Guest& g, std::uint64_t actor, std::uint64_t table, std::uint64_t emitter) {
    g.Write(actor + bn::addr::kActorComponents, &table, sizeof table);
    g.Write(table + addr::kComponentEmitter, &emitter, sizeof emitter);
}

Crawl::Wanted Teammates(std::vector<std::uint8_t> downed, const char* why = "downed") {
    Crawl::Wanted w = Want(false);
    for (const std::uint8_t n : downed) {
        w.unseen_puppets.push_back({n, why});
    }
    return w;
}
}  // namespace

TEST_CASE("dbno body: a downed teammate's puppet: our key in its emitter while down, out when up") {
    Guest g;
    Crawl c;
    g_lists = {};
    GivePuppet(g, kPuppet, kTable, kPuppetEmitter);
    c.SetPuppetActor([](std::uint8_t n) { return n == 2 ? kPuppet : 0; });
    c.Want(Teammates({2}));
    const auto down = RunFrame(c, g, 1000);
    REQUIRE(Count(down, addr::kEmitterSwitch) == 1);
    CHECK(Count(down, addr::kInvincibleNoReaction) == 0);  // our own Link is up: no shield, no own unseen
    for (const Made& m : down) {
        if (m.function == addr::kEmitterSwitch) {
            CHECK(m.x0 == kPuppetEmitter + addr::kEmitterKeys);
            CHECK(m.x2 == 0);  // IsEnable 0: off
        }
    }
    CHECK(g_lists.emitter_off.count({kPuppetEmitter + addr::kEmitterKeys, addr::kOurKey}) == 1);
    CHECK(RunFrame(c, g, 1100).empty());  // once
    CHECK(c.Totals().puppets_unseen_on == 1);
    CHECK(c.Totals().unseen_on == 0);

    c.Want(Teammates({}));
    const auto up = RunFrame(c, g, 2000);
    REQUIRE(Count(up, addr::kEmitterSwitch) == 1);
    for (const Made& m : up) {
        CHECK(m.x2 == 1);  // on again
    }
    CHECK(g_lists.emitter_off.empty());
    CHECK(RunFrame(c, g, 2100).empty());
}

TEST_CASE("dbno body: a remade puppet gets the key again, a gone one is never called") {
    Guest g;
    Crawl c;
    g_lists = {};
    std::uint64_t actor = kPuppet;
    GivePuppet(g, kPuppet, kTable, kPuppetEmitter);
    c.SetPuppetActor([&actor](std::uint8_t n) { return n == 3 ? actor : 0; });
    c.Want(Teammates({3}));
    RunFrame(c, g, 1000);
    // Remade (a scene change): a new actor with a new emitter.
    actor = 0x70000;
    GivePuppet(g, 0x70000, 0x71000, 0x72000);
    const auto again = RunFrame(c, g, 1100);
    REQUIRE(Count(again, addr::kEmitterSwitch) == 1);
    CHECK(again[0].x0 == 0x72000 + addr::kEmitterKeys);
    // Up while the puppet is gone (they left the scene): nothing is called on a freed component.
    actor = 0;
    c.Want(Teammates({}));
    CHECK(Count(RunFrame(c, g, 1200), addr::kEmitterSwitch) == 0);
    CHECK(RunFrame(c, g, 1300).empty());
}

TEST_CASE("dbno body: the shown body changes while a teammate is down: the key leaves the old body, then the new") {
    // review-owner5c-u3-r2: their look donor (shown while down) -> a fresh spare; both still live slots.
    Guest g;
    Crawl c;
    g_lists = {};
    std::uint64_t actor = kPuppet;
    GivePuppet(g, kPuppet, kTable, kPuppetEmitter);
    GivePuppet(g, 0x70000, 0x71000, 0x72000);
    c.SetPuppetActor([&actor](std::uint8_t n) { return n == 2 ? actor : 0; },
                     [](std::uint64_t a) { return a == kPuppet || a == 0x70000; });
    c.Want(Teammates({2}));
    RunFrame(c, g, 1000);
    CHECK(g_lists.emitter_off.count({kPuppetEmitter + addr::kEmitterKeys, addr::kOurKey}) == 1);
    c.TakeNotes();
    actor = 0x70000;
    const auto out = RunFrame(c, g, 1100);
    REQUIRE(Count(out, addr::kEmitterSwitch) == 1);
    CHECK(out[0].x0 == kPuppetEmitter + addr::kEmitterKeys);
    CHECK(out[0].x2 == 1);  // the old body seen again
    CHECK(g_lists.emitter_off.empty());
    const auto notes = c.TakeNotes();
    CHECK(std::find(notes.begin(), notes.end(),
                    "the game's perception emitter on again for player 2's earlier body: their shown body changed") !=
          notes.end());
    const auto in = RunFrame(c, g, 1200);
    REQUIRE(Count(in, addr::kEmitterSwitch) == 1);
    CHECK(in[0].x0 == 0x72000 + addr::kEmitterKeys);
    CHECK(in[0].x2 == 0);
    CHECK(g_lists.emitter_off.count({0x72000 + addr::kEmitterKeys, addr::kOurKey}) == 1);
    CHECK(RunFrame(c, g, 1300).empty());
    // Up: the key leaves the body it is on.
    c.Want(Teammates({}));
    REQUIRE(Count(RunFrame(c, g, 1400), addr::kEmitterSwitch) == 1);
    CHECK(g_lists.emitter_off.empty());
    CHECK(RunFrame(c, g, 1500).empty());
}

TEST_CASE("dbno body: no shown body any more (up as their real Player): the parked donor gets its emitter back") {
    Guest g;
    Crawl c;
    g_lists = {};
    std::uint64_t actor = kPuppet;
    GivePuppet(g, kPuppet, kTable, kPuppetEmitter);
    c.SetPuppetActor([&actor](std::uint8_t n) { return n == 2 ? actor : 0; },
                     [](std::uint64_t a) { return a == kPuppet; });  // the donor stays a live (parked) slot
    c.Want(Teammates({2}));
    RunFrame(c, g, 1000);
    REQUIRE(g_lists.emitter_off.size() == 1);
    actor = 0;  // LiveSeenActor 0: the real Player is shown (never a perception body)
    c.Want(Teammates({}));
    const auto out = RunFrame(c, g, 1100);
    REQUIRE(Count(out, addr::kEmitterSwitch) == 1);
    CHECK(out[0].x0 == kPuppetEmitter + addr::kEmitterKeys);
    CHECK(out[0].x2 == 1);
    CHECK(g_lists.emitter_off.empty());
    CHECK(RunFrame(c, g, 1200).empty());
}

TEST_CASE("dbno body: SeenBodyOf: the shown donor, never the parked real Player by slot number") {
    using SV = CoopPuppet::Director::SlotView;
    std::vector<SV> slots(3);
    slots[0].number = 2;  // the parked real Player
    slots[0].actor = 0x50000;
    slots[0].phase = CoopPuppet::Phase::live;
    slots[0].parked = true;
    slots[1].number = 34;  // their look donor, shown
    slots[1].actor = 0x60000;
    slots[1].phase = CoopPuppet::Phase::live;
    slots[2].number = 3;  // being deleted
    slots[2].actor = 0x80000;
    slots[2].phase = CoopPuppet::Phase::deleting;
    CHECK(SeenBodyOf(0x60000, slots) == 0x60000);
    CHECK(SeenBodyOf(0, slots) == 0);
    CHECK(SeenBodyOf(0x80000, slots) == 0);  // not live: its components may be freed
    CHECK(SeenBodyOf(0x90000, slots) == 0);  // no slot of ours
    CHECK(LiveBody(0x50000, slots));
    CHECK_FALSE(LiveBody(0, slots));
}

TEST_CASE("dbno body: the mirror boss here: a real Player copy's emitter off beside the puppet's, on again after") {
    // fix-darklink-nonowner-idle-0152: Dark Link took player 2's real Player as his one target, never our Link.
    constexpr std::uint64_t kReal = 0x70000, kRealEmitter = 0x72000, kTwin = 0x73000, kTwinEmitter = 0x75000;
    Guest g;
    Crawl c;
    g_lists = {};
    std::uint64_t real = kReal;
    GivePuppet(g, kPuppet, kTable, kPuppetEmitter);
    GivePuppet(g, kReal, 0x71000, kRealEmitter);
    GivePuppet(g, kTwin, 0x74000, kTwinEmitter);
    c.SetPuppetActor([](std::uint8_t n) { return n == 2 ? kPuppet : 0; }, [](std::uint64_t) { return true; });
    c.SetRealActor([&real](std::uint8_t n) { return n == 2 ? real : 0; });
    const auto off = [](std::uint64_t emitter) {
        return g_lists.emitter_off.count({emitter + addr::kEmitterKeys, addr::kOurKey}) == 1;
    };
    // Any other boss: the puppet only, as before.
    Crawl::Wanted w = Teammates({2}, "fighting");
    c.Want(w);
    RunFrame(c, g, 1000);
    RunFrame(c, g, 1016);
    CHECK(off(kPuppetEmitter));
    CHECK_FALSE(off(kRealEmitter));
    // Dark Link: both bodies.
    w.unseen_reals = {2};
    c.Want(w);
    RunFrame(c, g, 1032);
    CHECK(off(kPuppetEmitter));
    CHECK(off(kRealEmitter));
    CHECK(RunFrame(c, g, 1048).empty());
    // Their real Player is another body now: the old one's key out, the new one's in.
    real = kTwin;
    RunFrame(c, g, 1064);
    RunFrame(c, g, 1080);
    CHECK_FALSE(off(kRealEmitter));
    CHECK(off(kTwinEmitter));
    // He is gone: both on again, then nothing is asked.
    c.Want(Teammates({}));
    RunFrame(c, g, 1096);
    RunFrame(c, g, 1112);
    CHECK(g_lists.emitter_off.empty());
    CHECK(RunFrame(c, g, 1128).empty());
    // Their real Player deleted while he is here: nothing is called on it.
    c.Want(w);
    RunFrame(c, g, 1144);
    c.SetPuppetActor([](std::uint8_t n) { return n == 2 ? kPuppet : 0; }, [](std::uint64_t a) { return a == kPuppet; });
    real = 0;
    CHECK(RunFrame(c, g, 1160).empty());
}

TEST_CASE("dbno body: RealBodyOf: the player's real Player, shown or parked, never their donor or another's") {
    using SV = CoopPuppet::Director::SlotView;
    std::vector<SV> slots(3);
    slots[0].number = 2;
    slots[0].actor = 0x50000;
    slots[0].actor_name = "CoopNative_Adult_Pvp";
    slots[0].phase = CoopPuppet::Phase::live;
    slots[0].parked = true;
    slots[1].number = 34;
    slots[1].actor = 0x60000;
    slots[1].actor_name = "CoopPuppet_Adult_Pvp";
    slots[1].phase = CoopPuppet::Phase::live;
    slots[2].number = 3;  // shown by a plain puppet
    slots[2].actor = 0x80000;
    slots[2].actor_name = "CoopPuppet_Child";
    slots[2].phase = CoopPuppet::Phase::live;
    CHECK(RealBodyOf(2, slots) == 0x50000);
    CHECK(RealBodyOf(3, slots) == 0);
    CHECK(RealBodyOf(4, slots) == 0);
    slots[0].phase = CoopPuppet::Phase::deleting;
    CHECK(RealBodyOf(2, slots) == 0);
}

TEST_CASE("dbno body: a puppet without perception (no emitter) or no puppet: the game is never asked") {
    Guest g;
    Crawl c;
    GivePuppet(g, kPuppet, kTable, 0);  // a pack without perception: no emitter component
    c.SetPuppetActor([](std::uint8_t n) { return n == 2 ? kPuppet : 0; });
    c.Want(Teammates({2, 4}));  // 4: no puppet in our scene
    for (std::uint64_t ms = 1000; ms < 1500; ms += 100) {
        CHECK(Count(RunFrame(c, g, ms), addr::kEmitterSwitch) == 0);
    }
    CHECK(c.Totals().puppets_unseen_on == 0);
}

TEST_CASE("dbno body: our own Link and a teammate both downed: both emitters off, both back on") {
    Guest g;
    Crawl c;
    g_lists = {};
    GivePuppet(g, kPuppet, kTable, kPuppetEmitter);
    c.SetPuppetActor([](std::uint8_t n) { return n == 2 ? kPuppet : 0; });
    Crawl::Wanted w = Want(true);
    w.unseen_puppets = {{2, "downed"}};
    c.Want(w);
    RunFrame(c, g, 1000);
    CHECK(g_lists.emitter_off.count({kEmitter + addr::kEmitterKeys, addr::kOurKey}) == 1);
    CHECK(g_lists.emitter_off.count({kPuppetEmitter + addr::kEmitterKeys, addr::kOurKey}) == 1);
    c.Want(Want(false));
    RunFrame(c, g, 2000);
    CHECK(g_lists.emitter_off.empty());
}

TEST_CASE("dbno body: why a teammate's puppet is unseen: downed, then every PLAYER_STATUS away bit") {
    namespace st = coop::protocol::status;
    CHECK(UnseenWhy(true, 0) == "downed");
    CHECK(UnseenWhy(true, st::paused) == "downed");
    CHECK(UnseenWhy(false, st::dead) == "dead");
    CHECK(UnseenWhy(false, st::loading) == "loading");
    CHECK(UnseenWhy(false, st::in_cutscene) == "in their event");
    CHECK(UnseenWhy(false, st::in_menu) == "in a menu");
    CHECK(UnseenWhy(false, st::paused) == "paused");
    CHECK(UnseenWhy(false, st::paused | st::in_menu) == "in a menu");
    CHECK_FALSE(UnseenWhy(false, 0).has_value());  // playing: seen
    for (int bit = 0; bit < 8; ++bit) {
        const auto b = static_cast<std::uint8_t>(1u << bit);
        CHECK_MESSAGE(UnseenWhy(false, b).has_value() == ((b & st::away) != 0), "bit ", bit);
    }
}

TEST_CASE("dbno body: a paused teammate's puppet is unseen until they play again, with the reason in the log") {
    Guest g;
    Crawl c;
    g_lists = {};
    GivePuppet(g, kPuppet, kTable, kPuppetEmitter);
    c.SetPuppetActor([](std::uint8_t n) { return n == 2 ? kPuppet : 0; });
    c.Want(Teammates({2}, "paused"));
    REQUIRE(Count(RunFrame(c, g, 1000), addr::kEmitterSwitch) == 1);
    CHECK(g_lists.emitter_off.count({kPuppetEmitter + addr::kEmitterKeys, addr::kOurKey}) == 1);
    const auto on = c.TakeNotes();
    CHECK(std::find(on.begin(), on.end(),
                    "the game's perception emitter off for player 2's puppet: they are paused") != on.end());
    // Paused -> in a menu: still unseen, no second call.
    c.Want(Teammates({2}, "in a menu"));
    CHECK(RunFrame(c, g, 1100).empty());
    // Playing again: on again.
    c.Want(Teammates({}));
    REQUIRE(Count(RunFrame(c, g, 1200), addr::kEmitterSwitch) == 1);
    CHECK(g_lists.emitter_off.empty());
    const auto off = c.TakeNotes();
    CHECK(std::find(off.begin(), off.end(),
                    "the game's perception emitter on again for player 2's puppet: they are back") != off.end());
}

TEST_CASE("dbno body: a puppet that stays unseen for a new reason says it (fix-puppet-menu-stuck-0144)") {
    Guest g;
    Crawl c;
    g_lists = {};
    GivePuppet(g, kPuppet, kTable, kPuppetEmitter);
    c.SetPuppetActor([](std::uint8_t n) { return n == 2 ? kPuppet : 0; });
    c.Want(Teammates({2}, "in a menu"));
    REQUIRE(Count(RunFrame(c, g, 1000), addr::kEmitterSwitch) == 1);
    c.TakeNotes();
    c.Want(Teammates({2}, "in their event"));
    CHECK(RunFrame(c, g, 1100).empty());  // still unseen: no call
    const auto now = c.TakeNotes();
    CHECK(std::find(now.begin(), now.end(),
                    "player 2's puppet stays unseen: they are in their event now (were in a menu)") != now.end());
    CHECK(RunFrame(c, g, 1200).empty());
    CHECK(c.TakeNotes().empty());  // said once
    c.Want(Teammates({}));
    REQUIRE(Count(RunFrame(c, g, 1300), addr::kEmitterSwitch) == 1);
    CHECK(g_lists.emitter_off.empty());
}

TEST_CASE("dbno body (row 177): a teammate's puppet is unseen while they are in the unseen list") {
    Crawl c;
    CHECK_FALSE(c.PuppetUnseen(2));
    Crawl::Wanted w;
    w.unseen_puppets = {{2, "downed"}};
    c.Want(w);
    CHECK(c.PuppetUnseen(2));
    CHECK_FALSE(c.PuppetUnseen(3));
    c.Want(Crawl::Wanted{});
    CHECK_FALSE(c.PuppetUnseen(2));
}

TEST_CASE("dbno body: issue 337, the game's own CrawlAnchor in front of a downed child, facing him") {
    const CoopPuppet::Mat3 identity{1, 0, 0, 0, 1, 0, 0, 0, 1};  // his front: +Z
    const std::array<float, 3> at{10.0f, 2.0f, -5.0f};
    const auto spot = AnchorFor(true, false, false, at, identity);
    REQUIRE(spot);
    CHECK(spot->position[0] == doctest::Approx(10.0f));
    CHECK(spot->position[1] == doctest::Approx(2.0f));
    CHECK(spot->position[2] == doctest::Approx(-5.0f + kAnchorAhead));
    // The anchor's +Z (its rotation's third column) points back at him.
    CHECK(spot->rotation[2] == doctest::Approx(0.0f));
    CHECK(spot->rotation[8] == doctest::Approx(-1.0f));
    CHECK(spot->rotation[4] == doctest::Approx(1.0f));

    // Turned 90 degrees (front +X), tilted rows still give a flat front.
    const CoopPuppet::Mat3 east{0, 0, 1, 0, 1, 0, -1, 0, 0};
    const auto e = AnchorFor(true, false, false, at, east);
    REQUIRE(e);
    CHECK(e->position[0] == doctest::Approx(10.0f + kAnchorAhead));
    CHECK(e->position[2] == doctest::Approx(-5.0f));
    CHECK(e->rotation[2] == doctest::Approx(-1.0f));  // +Z column = (-1, 0, 0)
    CHECK(e->rotation[8] == doctest::Approx(0.0f));
    // Still a rotation: rows unit and orthogonal.
    CHECK(e->rotation[0] * e->rotation[0] + e->rotation[2] * e->rotation[2] == doctest::Approx(1.0f));

    // None: up, in an event, an adult (no crawl for him), no flat front, a bad place.
    CHECK_FALSE(AnchorFor(false, false, false, at, identity));
    CHECK_FALSE(AnchorFor(true, true, false, at, identity));
    CHECK_FALSE(AnchorFor(true, false, true, at, identity));
    CHECK_FALSE(AnchorFor(true, false, false, at, CoopPuppet::Mat3{1, 0, 0, 0, 0, 1, 0, -1, 0}));
    CHECK_FALSE(AnchorFor(true, false, false, {NAN, 0, 0}, identity));
}

TEST_CASE("dbno body: issue 337, each down gets its own anchor key, kept while he stays down") {
    SetAnchor(std::nullopt);
    const CoopPuppet::Mat3 identity{1, 0, 0, 0, 1, 0, 0, 0, 1};
    SetAnchor(AnchorFor(true, false, false, {0, 0, 0}, identity));
    const auto first = Anchor();
    REQUIRE(first);
    SetAnchor(AnchorFor(true, false, false, {1, 0, 0}, identity));  // he crawls on: same anchor, moved
    REQUIRE(Anchor());
    CHECK(Anchor()->down == first->down);
    CHECK(Anchor()->position[0] == doctest::Approx(1.0f));
    SetAnchor(std::nullopt);  // up
    CHECK_FALSE(Anchor());
    SetAnchor(AnchorFor(true, false, false, {0, 0, 0}, identity));  // down again: a new one
    REQUIRE(Anchor());
    CHECK(Anchor()->down == first->down + 1);
    SetAnchor(std::nullopt);
}

TEST_CASE("dbno body: issue 337, the game's own crawl commands") {
    // The three commands of AS/Player_Child.root.asb that play the Tunnel_* clips (the 0.11.13 FAIL run's
    // slot 0 read 'CrouchLockOnMove' while the crawl ran).
    CHECK(CrawlCommand("Crouch"));
    CHECK(CrawlCommand("CrouchLockOnMove"));
    CHECK(CrawlCommand("CrouchLockOnMoveEnd"));
    // Clip names and guesses are not commands.
    CHECK_FALSE(CrawlCommand("Tunnel_Move_F"));
    CHECK_FALSE(CrawlCommand("Crawl"));
    CHECK_FALSE(CrawlCommand("CrouchGuard"));
    CHECK_FALSE(CrawlCommand("CrouchMove"));
    CHECK_FALSE(CrawlCommand("Wait"));
    CHECK_FALSE(CrawlCommand("Walk"));
    CHECK_FALSE(CrawlCommand("DamageLStandStartPose"));
    CHECK_FALSE(CrawlCommand(""));
}

TEST_CASE("dbno body: issue 337, a child's Crawl waits until this down's anchor is a live actor") {
    // Run crawl-337-2-r2: Crawl (234) was asked and taken before the async CrawlAnchor existed; slot 0 stayed
    // DamageS. The copy director's on_made (coop_spawn) marks this down's anchor live; the ask waits for it.
    const CoopPuppet::Mat3 identity{1, 0, 0, 0, 1, 0, 0, 0, 1};
    SetAnchor(std::nullopt);
    CHECK_FALSE(AnchorReady());  // no anchor wanted
    SetAnchor(AnchorFor(true, false, false, {0, 0, 0}, identity));
    REQUIRE(Anchor());
    const std::uint32_t down = Anchor()->down;
    CHECK_FALSE(AnchorReady());  // wanted, not made yet: the Crawl waits
    AnchorLive(down - 1);        // an older down's copy: not this one
    CHECK_FALSE(AnchorReady());
    AnchorLive(down);
    CHECK(AnchorReady());
    SetAnchor(AnchorFor(true, false, false, {1, 0, 0}, identity));  // moved with him: still live
    CHECK(AnchorReady());
    SetAnchor(std::nullopt);  // up
    CHECK_FALSE(AnchorReady());
    SetAnchor(AnchorFor(true, false, false, {0, 0, 0}, identity));  // a new down: waits for its own anchor
    CHECK_FALSE(AnchorReady());
    AnchorLive(Anchor()->down);
    CHECK(AnchorReady());
    SetAnchor(std::nullopt);
}

namespace {
// Our Link's work object as the game keeps it ([actor+0x270]+0x358), with its do action.
// [actor+0x270] is also the first link of MakeAs's animation chain, so both write the same table (actor+0x100):
// either order keeps the other's part.
void SetDoAction(Guest& g, std::uint32_t action, std::uint64_t actor = kActor) {
    const std::uint64_t parts = actor + 0x100, work = actor + 0xa000;
    g.Write(actor + addr::kActorComponents, &parts, sizeof parts);
    g.Write(parts + addr::kComponentWork, &work, sizeof work);
    g.Write(work + addr::kWorkDoAction, &action, sizeof action);
}
}  // namespace

TEST_CASE("dbno body: issue 337, the do action is read from our Link's work object") {
    Guest g;
    CHECK_FALSE(ReadDoAction(g, 0));
    CHECK_FALSE(ReadDoAction(g, kActor));  // no components, no work object
    SetDoAction(g, 0);
    CHECK(ReadDoAction(g, kActor) == std::optional<std::uint32_t>(0));
    SetDoAction(g, addr::kDoActionCrawl);
    CHECK(ReadDoAction(g, kActor) == std::optional<std::uint32_t>(14));
}

TEST_CASE("dbno body: issue 337, the attention receiver's pick range is read as main+0x206d80 walks it") {
    Guest g;
    CHECK_FALSE(ReadAttention(g, 0));
    CHECK_FALSE(ReadAttention(g, kActor));  // no components
    const std::uint64_t parts = kActor + 0x100, recv = kActor + 0xb000, list = kActor + 0xc000;
    g.Write(kActor + addr::kActorComponents, &parts, sizeof parts);
    CHECK_FALSE(ReadAttention(g, kActor));  // no receiver
    g.Write(parts + attn::kComponentReceiver, &recv, sizeof recv);
    const std::int32_t count = 3, start = 1, none = -1, end_more = 3;
    const std::uint32_t mode = 0;
    g.Write(recv + attn::kMode, &mode, sizeof mode);
    g.Write(recv + attn::kCount, &count, sizeof count);
    g.Write(recv + attn::kStart, &start, sizeof start);
    g.Write(recv + attn::kEnd, &none, sizeof none);
    for (std::size_t i = 0; i < attn::kEndMoreSlots; ++i) {
        g.Write(recv + attn::kEndMore + 4 * i, &none, sizeof none);
    }
    g.Write(recv + attn::kEndMore + 4, &end_more, sizeof end_more);  // the second fallback end is the one set
    g.Write(recv + attn::kList, &list, sizeof list);
    const std::array<std::uint32_t, 3> types{1, 0, addr::kDoActionCrawl};
    for (std::size_t i = 0; i < types.size(); ++i) {
        const std::uint64_t entry = list + 0x100 + 0x10 * i, record = list + 0x400 + 0x80 * i;
        const std::uint16_t flags = i == 1 ? 0 : 1;  // entry 1 not valid
        g.Write(list + 8 * i, &entry, sizeof entry);
        g.Write(entry, &record, sizeof record);
        g.Write(record + attn::kRecordFlags, &flags, sizeof flags);
        g.Write(record + attn::kRecordActionType, &types[i], sizeof types[i]);
    }
    const auto r = ReadAttention(g, kActor);
    REQUIRE(r);
    CHECK(r->count == 3);
    CHECK(r->start == 1);
    CHECK(r->end == 3);
    CHECK(r->types == std::vector<std::int64_t>{1, -1, 14});
    CHECK(DescribeAttention(*r) == "mode 0, 3 targets, pick range [1, 3): 0:1 1:-1 2:14(anchor?)");
}

TEST_CASE("dbno body: issue 337, a child's Crawl is asked only when the game itself offers it, and its own verbs run until then") {
    const std::array<float, 9> identity{1, 0, 0, 0, 1, 0, 0, 0, 1};
    Guest g;
    MakeAs(g, "DamageS", 1.0f);
    SetDoAction(g, 0);
    Crawl c;
    c.Want(Want(false, false, false, kActor));
    c.Skip(kBsa, Req(verb::kWait), false);  // the scheduler's slot
    SetAnchor(std::nullopt);
    SetAnchor(AnchorFor(true, false, false, {0, 0, 0}, identity));
    const std::uint32_t down = Anchor()->down;
    c.Want(Want(true, false, false, kActor));

    // The anchor is not a live actor yet: nothing asked, the game's damage verb and Wait run.
    CHECK_FALSE(c.Skip(kBsa, Req(134), false));
    CHECK(Verbs(RunFrame(c, g, 1000)).empty());
    CHECK_FALSE(c.Skip(kBsa, Req(verb::kWait), false));
    CHECK(Verbs(RunFrame(c, g, 1016)).empty());

    // Live, but the game does not offer Crawl (the attention has not taken it): still nothing, still not skipped.
    AnchorLive(down);
    CHECK_FALSE(c.Skip(kBsa, Req(verb::kWait), false));
    CHECK(Verbs(RunFrame(c, g, 1032)).empty());
    SetDoAction(g, 1);
    CHECK_FALSE(c.Skip(kBsa, Req(verb::kWait), false));
    CHECK(Verbs(RunFrame(c, g, 1048)).empty());
    CHECK(c.Totals().asked == 0);

    // The game offers Crawl. Its Wait ran on the slot this frame: ours next frame, with the game's skipped.
    SetDoAction(g, addr::kDoActionCrawl);
    CHECK_FALSE(c.Skip(kBsa, Req(verb::kWait), false));
    CHECK(Verbs(RunFrame(c, g, 1064)).empty());
    CHECK(c.Skip(kBsa, Req(verb::kWait), false));
    CHECK(Verbs(RunFrame(c, g, 1080)) == std::vector<std::int32_t>{verb::kCrawl});
    CHECK(c.Skip(kBsa, Req(verb::kWait), false));  // taken: our crawl holds the slot

    // The game's crawl runs: nothing more is asked, however long.
    SetAs(g, "CrouchLockOnMove", 1.0f);
    for (int i = 0; i < 3 * Crawl::kCrawlStartReads; ++i) {
        CHECK(Verbs(RunFrame(c, g, 1100 + 16 * i)).empty());
    }
    CHECK(c.GameCrawl());
    CHECK(c.Skip(kBsa, Req(verb::kWait), false));

    // It ends by itself (room to stand up: slot 0 leaves the crawl's commands). Part 2: the slot stays ours,
    // the game's lying wait is played on slot 0, and no Crawl is asked again in this down.
    CHECK_FALSE(c.LaidDown());
    SetAs(g, "Wait", 1.0f);
    SetDoAction(g, 0);
    auto f = RunFrame(c, g, 4000);
    REQUIRE(Plays(f).size() == 1);
    CHECK(Plays(f)[0].as == "Crouch");
    CHECK(Plays(f)[0].rate == 1.0f);
    CHECK(Verbs(f).empty());
    CHECK(c.LaidDown());
    CHECK(c.Totals().crawl_ended == 1);
    CHECK(c.Totals().lie_downs == 1);
    CHECK(ReadSlot0(g, kActor)->name == "Crouch");
    std::uint64_t t = 4000;
    SetDoAction(g, addr::kDoActionCrawl);  // (an offer changes nothing now)
    for (int i = 0; i < 3 * Crawl::kCrawlStartReads; ++i) {
        // 0.13.0 downed-move: the game's ground move runs (he slides lying, the pad's slow stick); v0.12.0
        // skipped it too and he lay still. Its other verbs stay skipped.
        CHECK_FALSE(c.Skip(kBsa, Req(verb::kWait), false));
        CHECK(c.Skip(kBsa, Req(134), false));
        CHECK(RunFrame(c, g, t += 16).empty());        // held: nothing played, nothing asked
    }
    CHECK_FALSE(c.GameCrawl());  // the lying wait is ours: the pad's slow stick
    // The game plays another command on slot 0: the lying wait is played again.
    SetAs(g, "DamageS", 1.0f);
    f = RunFrame(c, g, t += 16);
    REQUIRE(Plays(f).size() == 1);
    CHECK(Plays(f)[0].as == "Crouch");
    CHECK(c.Totals().child_poses == 2);
    // A fall is the world's: let through, nothing played in the air; back on the ground Crawl is asked
    // again (no offer waited for) and he lies again.
    CHECK_FALSE(c.Skip(kBsa, Req(verb::kFall), false));
    SetAs(g, "Fall", 1.0f);
    CHECK(Plays(RunFrame(c, g, t += 16)).empty());
    SetDoAction(g, 0);
    int asked = 0;
    for (int i = 0; i < 60; ++i) {
        c.Skip(kBsa, Req(verb::kWait), false);
        f = RunFrame(c, g, t += 100);
        asked += static_cast<int>(Verbs(f).size());
    }
    CHECK(asked == 1);
    CHECK(ReadSlot0(g, kActor)->name == "Crouch");
    CHECK(c.Totals().lie_downs == 1);  // (one down)

    // Up: Wait is the game's own; the next down starts afresh.
    SetDoAction(g, addr::kDoActionCrawl);
    c.Want(Want(false, false, false, kActor));
    SetAnchor(std::nullopt);
    RunFrame(c, g, t += 16);
    CHECK_FALSE(c.LaidDown());
    SetAnchor(AnchorFor(true, false, false, {0, 0, 0}, identity));
    AnchorLive(Anchor()->down);
    c.Want(Want(true, false, false, kActor));
    c.Skip(kBsa, Req(verb::kWait), false);
    RunFrame(c, g, t += 1000);
    c.Skip(kBsa, Req(verb::kWait), false);
    CHECK(Verbs(RunFrame(c, g, t += 16)) == std::vector<std::int32_t>{verb::kCrawl});
    CHECK_FALSE(c.LaidDown());
    SetAnchor(std::nullopt);
}

namespace {
// A downed child with this down's CrawlAnchor (live or not), the game's do action as given.
void ChildDown(Crawl& c, Guest& g, bool live, std::uint32_t action) {
    const std::array<float, 9> identity{1, 0, 0, 0, 1, 0, 0, 0, 1};
    MakeAs(g, "DamageS", 1.0f);
    SetDoAction(g, action);
    c.Want(Want(false, false, false, kActor));
    c.Skip(kBsa, Req(verb::kWait), false);  // the scheduler's slot
    SetAnchor(std::nullopt);
    SetAnchor(AnchorFor(true, false, false, {0, 0, 0}, identity));
    if (live) {
        AnchorLive(Anchor()->down);
    }
    c.Want(Want(true, false, false, kActor));
}
void SetFrame(Guest& g, float frame) {
    g.Write(kActor + 0x5000 + CoopPuppet::addr::kSlotFrame, &frame, sizeof frame);
}
}  // namespace

TEST_CASE("dbno body: issue 337 part 2, the crawl's own get-up plays to its end, then the child is laid down") {
    Guest g;
    Crawl c;
    ChildDown(c, g, true, addr::kDoActionCrawl);
    std::uint64_t t = 1000;
    c.Skip(kBsa, Req(verb::kWait), false);
    RunFrame(c, g, t += 16);
    c.Skip(kBsa, Req(verb::kWait), false);
    CHECK(Verbs(RunFrame(c, g, t += 16)) == std::vector<std::int32_t>{verb::kCrawl});
    SetAs(g, "CrouchLockOnMove", 1.0f);  // lies down
    CHECK(RunFrame(c, g, t += 16).empty());
    CHECK(c.GameCrawl());
    // Room to stand up: the game gets him up. While that clip runs nothing is played.
    SetAs(g, "CrouchLockOnMoveEnd", 1.0f);
    for (int i = 0; i < 20; ++i) {
        SetFrame(g, static_cast<float>(i));
        CHECK(RunFrame(c, g, t += 16).empty());
    }
    CHECK(c.GameCrawl());
    CHECK_FALSE(c.LaidDown());
    // The clip is over (its frame stands still): the game's lying wait is played, the slot stays ours.
    std::vector<Made> plays;
    for (int i = 0; i < Crawl::kEndStallReads + 1 && plays.empty(); ++i) {
        plays = Plays(RunFrame(c, g, t += 16));
    }
    REQUIRE(plays.size() == 1);
    CHECK(plays[0].as == "Crouch");
    CHECK(plays[0].rate == 1.0f);
    CHECK(c.LaidDown());
    CHECK(c.Totals().crawl_ended == 1);
    // 0.13.0 downed-move: the laid-down child's Wait is the game's ground move now (v0.12.0 skipped it: he lay still).
    const auto moves = c.Totals().ground_moves;
    CHECK_FALSE(c.Skip(kBsa, Req(verb::kWait), false));
    CHECK(c.Totals().ground_moves == moves + 1);
    CHECK(RunFrame(c, g, t += 16).empty());
    CHECK_FALSE(c.GameCrawl());
    // In an event nothing is played (the event drives him).
    c.Want(Want(true, true, false, kActor));
    SetAs(g, "Demo", 1.0f);
    CHECK(Plays(RunFrame(c, g, t += 16)).empty());
    SetAnchor(std::nullopt);
}

TEST_CASE("dbno body: issue 337 part 2, a taken Crawl that never crawls kMaxFalseStarts times: the child is laid down") {
    Guest g;
    Crawl c;
    ChildDown(c, g, true, addr::kDoActionCrawl);
    std::uint64_t t = 1000;
    int asked = 0;
    for (int i = 0; i < 40 * Crawl::kCrawlStartReads; ++i) {
        c.Skip(kBsa, Req(verb::kWait), false);
        asked += static_cast<int>(Verbs(RunFrame(c, g, t += 16)).size());
    }
    CHECK(asked == Crawl::kMaxFalseStarts + 1);  // (the last one holds the slot for the lying wait)
    CHECK(c.LaidDown());
    CHECK(c.Totals().crawl_ended == 0);
    CHECK(c.Totals().lie_downs == 1);
    CHECK(ReadSlot0(g, kActor)->name == "Crouch");
    CHECK_FALSE(c.Skip(kBsa, Req(verb::kWalk), false));  // 0.13.0 downed-move: he moves lying
    CHECK(c.Skip(kBsa, Req(134), false));
    // Root fix (patch 0049): laid down in kChildLyingPose, the game's Walk's own plays never replace it on slot 0.
    RunFrame(c, g, t += 16);
    CHECK(c.HeldActor() == kActor);
    CHECK(c.SkipPlay(kActor, 0, "Walk"));
    CHECK(c.SkipPlay(kActor, 0, "Wait"));
    CHECK_FALSE(c.SkipPlay(kActor, 0, "Crouch"));  // the pose
    c.Want(Want(false, false, false, kActor));
    CHECK_FALSE(c.SkipPlay(kActor, 0, "Wait"));  // up again
    SetAnchor(std::nullopt);
}

TEST_CASE("dbno body (0.13.0 downed-move): the game's crawl asks for room to stand up: no room for our downed child only") {
    // v0.12.0: in open ground the crawl's state 4 found room to stand at once (main+0x301ac50), got him up, and he
    // was laid down still. NoRoom answers that check (patch 0046's wrap) so the game's crawl lasts the down.
    Guest g;
    Crawl c;
    ChildDown(c, g, true, addr::kDoActionCrawl);
    CHECK_FALSE(c.NoRoom(kActor));  // no Crawl taken yet: the game's own check
    std::uint64_t t = 1000;
    c.Skip(kBsa, Req(verb::kWait), false);
    RunFrame(c, g, t += 16);
    c.Skip(kBsa, Req(verb::kWait), false);
    REQUIRE(Verbs(RunFrame(c, g, t += 16)) == std::vector<std::int32_t>{verb::kCrawl});
    SetAs(g, "CrouchLockOnMove", 1.0f);
    CHECK(RunFrame(c, g, t += 16).empty());
    REQUIRE(c.GameCrawl());
    c.TakeNotes();
    CHECK(c.NoRoom(kActor));
    CHECK(c.NoRoom(kActor));
    CHECK_FALSE(c.NoRoom(kActor2));  // another Link (a puppet, a reload's new actor)
    CHECK_FALSE(c.NoRoom(0));
    CHECK(c.Totals().kept_crawling == 2);
    int lines = 0;
    for (const auto& n : c.TakeNotes()) {
        lines += n.find("answered no room") != std::string::npos ? 1 : 0;
    }
    CHECK(lines == 1);  // once a down
    // The crawl goes on: never laid down, still the game's crawl, the full stick.
    for (int i = 0; i < 3 * Crawl::kCrawlStartReads; ++i) {
        CHECK(c.Skip(kBsa, Req(verb::kWait), false));  // the game's own ground move would end the crawl
        CHECK(RunFrame(c, g, t += 16).empty());
    }
    CHECK(c.GameCrawl());
    CHECK_FALSE(c.LaidDown());
    // In an event the event drives him: the game's own check.
    c.Want(Want(true, true, false, kActor));
    CHECK_FALSE(c.NoRoom(kActor));
    c.Want(Want(true, false, false, kActor));
    // Up again (revived, bled out, rules off): the game's own check, so its crawl gets him up.
    c.Want(Want(false, false, false, kActor));
    CHECK_FALSE(c.NoRoom(kActor));
    CHECK(c.Totals().kept_crawling == 2);
    SetAnchor(std::nullopt);
}

TEST_CASE("dbno body (0.13.0 downed-move): a downed adult held lying moves with the game's ground move, and is never kept crawling") {
    Guest g;
    MakeAs(g, "Wait", 1.0f);
    Crawl c;
    c.Want(Want(false, false, true, kActor));
    c.Skip(kBsa, Req(verb::kWait, 2), false);
    c.Want(Want(true, false, true, kActor));
    RunFrame(c, g, 984);
    CHECK(c.Skip(kBsa, Req(verb::kWait, 2), false));  // a crawl round: cleared so our Crawl gets the slot
    REQUIRE(Verbs(RunFrame(c, g, 1000)) == std::vector<std::int32_t>{verb::kCrawl});
    SetAs(g, "Crouch", 1.0f);
    REQUIRE(Plays(RunFrame(c, g, 1100)).size() == 1);  // DamageLStand held
    c.TakeNotes();
    // v0.12.0 skipped these too: nothing read the stick and he lay still.
    CHECK_FALSE(c.Skip(kBsa, Req(verb::kWalk, 2), false));
    CHECK_FALSE(c.Skip(kBsa, Req(verb::kWait, 2), false));
    CHECK(c.Totals().ground_moves == 2);
    int lines = 0;
    for (const auto& n : c.TakeNotes()) {
        lines += n.find("he moves lying") != std::string::npos ? 1 : 0;
    }
    CHECK(lines == 1);
    // Everything else stays skipped: a hit's reaction, the game's own stand-up.
    CHECK(c.Skip(kBsa, Req(134, 2), false));
    CHECK(c.Skip(kBsa, Req(verb::kLDamageStandUp, 2), false));
    CHECK(c.Skip(kBsa, Req(134, 1), false));  // another slot's too, as before (the crawl skips every verb of our BSA)
    // The walk's own command on slot 0: the pose is played again, held.
    SetAs(g, "Walk", 1.0f);
    const auto f = RunFrame(c, g, 1200);
    REQUIRE(Plays(f).size() == 1);
    CHECK(Plays(f)[0].as == "DamageLStandStartPose");
    CHECK(Plays(f)[0].rate == 0.0f);
    CHECK(Verbs(f).empty());  // no Crawl asked again
    CHECK_FALSE(c.NoRoom(kActor));  // the adult has no game crawl to keep
    CHECK_FALSE(c.GameCrawl());     // the pad's slow stick
}

TEST_CASE("dbno body (0.13.0 downed-move root fix): a Link held in a lying pose: the game's own slot-0 plays are skipped (patch 0049)") {
    // run-182cd53b: with Walk / Wait let through, the game played 'Wait' on slot 0 every frame and StepPose played the
    // pose again after it (3385x): the game's Wait won on screen, B stood and flickered. SkipPlay answers the game's
    // play request (main+0x2022a0) "played" for our held Link, so the pose is never replaced.
    Guest g;
    MakeAs(g, "Wait", 1.0f);
    Crawl c;
    CHECK(c.HeldActor() == 0);
    CHECK_FALSE(c.SkipPlay(kActor, 0, "Wait"));  // standing: the game's own
    c.Want(Want(false, false, true, kActor));
    c.Skip(kBsa, Req(verb::kWait, 2), false);
    c.Want(Want(true, false, true, kActor));
    RunFrame(c, g, 984);
    CHECK(c.Skip(kBsa, Req(verb::kWait, 2), false));
    REQUIRE(Verbs(RunFrame(c, g, 1000)) == std::vector<std::int32_t>{verb::kCrawl});
    SetAs(g, "Crouch", 1.0f);
    REQUIRE(Plays(RunFrame(c, g, 1100)).size() == 1);  // DamageLStand held
    CHECK(c.HeldActor() == kActor);
    c.TakeNotes();
    // The ground verbs run (they read the stick) and their plays never reach slot 0.
    CHECK_FALSE(c.Skip(kBsa, Req(verb::kWait, 2), false));
    for (const char* command : {"Wait", "Walk", "Run", "Crouch"}) {
        CHECK(c.SkipPlay(kActor, 0, command));
    }
    CHECK_FALSE(c.SkipPlay(kActor, 0, "DamageLStandStartPose"));  // the pose itself (our own play)
    // fix-dbno-adult-pose-0144: the game's own DamageLStand (its stand-up, the clip picked by the hit's direction, the
    // slope and the item) while held: skipped too, so the one held clip stays.
    CHECK(c.SkipPlay(kActor, 0, "DamageLStand"));
    CHECK_FALSE(c.SkipPlay(kActor, 0, "HorseRideOn"));   // a horse's: StepPose reads riding from slot 0
    CHECK_FALSE(c.SkipPlay(kActor, 1, "Wait"));          // another slot
    CHECK_FALSE(c.SkipPlay(kActor2, 0, "Wait"));         // another Link (a puppet)
    CHECK_FALSE(c.SkipPlay(0, 0, "Wait"));
    CHECK(c.Totals().plays_skipped == 5);
    int lines = 0;
    for (const auto& n : c.TakeNotes()) {
        lines += n.find("' on slot 0 skipped (the lying pose is held") != std::string::npos ? 1 : 0;
    }
    CHECK(lines == 1);  // the probe line, once a hold
    // The pose stays in slot 0: no play again (v0.13.0 before the fix: one every frame the game played its Wait).
    SetAs(g, "DamageLStandStartPose", 0.0f);
    CHECK(Plays(RunFrame(c, g, 1200)).empty());
    CHECK(c.HeldActor() == kActor);
    // In an event: the event's plays run at once (no StepPose needed first).
    c.Want(Want(true, true, true, kActor));
    CHECK(c.HeldActor() == 0);
    CHECK_FALSE(c.SkipPlay(kActor, 0, "Demo"));
    c.Want(Want(true, false, true, kActor));
    RunFrame(c, g, 1300);
    CHECK(c.HeldActor() == kActor);
    // Up again (revived): the game's get-up plays at once, before any StepPose of the frame.
    c.Want(Want(false, false, true, kActor));
    CHECK(c.HeldActor() == 0);
    CHECK_FALSE(c.SkipPlay(kActor, 0, "Wait"));
}

TEST_CASE("dbno body (row 44, patch 0059): the game's slot play on our held Link's AS controller is skipped, child and adult") {
    // rc17f c5e293a23: a downed child held in Crouch read 'LockOnWait' in slot 0 every frame and an adult held in
    // DamageLStand read 'DamageS', with 0 skips: the Player's own state steps play straight through main+0x2028f0
    // (x0 the AS controller), past 0049's and 0057's requests. SkipSlotPlay answers that play by the controller.
    {
        Guest g;
        Crawl c;
        ChildDown(c, g, true, addr::kDoActionCrawl);
        std::uint64_t t = 1000;
        for (int i = 0; i < 40 * Crawl::kCrawlStartReads; ++i) {  // (as the kMaxFalseStarts test: laid down, held)
            c.Skip(kBsa, Req(verb::kWait), false);
            RunFrame(c, g, t += 16);
        }
        REQUIRE(c.LaidDown());
        REQUIRE(ReadSlot0(g, kActor)->name == "Crouch");
        RunFrame(c, g, t += 16);
        const std::uint64_t controller = ReadAsController(g, kActor);
        REQUIRE(controller != 0);
        CHECK(c.HeldActor() == kActor);
        CHECK(c.HeldController() == controller);
        CHECK(c.SkipSlotPlay(controller, 0, "LockOnWait"));  // rc17f's upright child
        CHECK(c.SkipSlotPlay(controller, 0, "Wait"));
        CHECK_FALSE(c.SkipSlotPlay(controller, 0, "Crouch"));  // the pose (our own play)
        CHECK_FALSE(c.SkipSlotPlay(controller, 1, "LockOnWait"));  // another slot
        CHECK_FALSE(c.SkipSlotPlay(controller + 0x1000, 0, "LockOnWait"));  // another actor's controller
        CHECK_FALSE(c.SkipSlotPlay(0, 0, "LockOnWait"));
        CHECK(c.Totals().plays_skipped == 2);
        c.Want(Want(false, false, false, kActor));  // up again: his get-up plays at once
        CHECK(c.HeldController() == 0);
        CHECK_FALSE(c.SkipSlotPlay(controller, 0, "Wait"));
        SetAnchor(std::nullopt);
    }
    {
        Guest g;
        MakeAs(g, "Wait", 1.0f);
        Crawl c;
        c.Want(Want(false, false, true, kActor));
        c.Skip(kBsa, Req(verb::kWait, 2), false);
        c.Want(Want(true, false, true, kActor));
        RunFrame(c, g, 984);
        c.Skip(kBsa, Req(verb::kWait, 2), false);
        REQUIRE(Verbs(RunFrame(c, g, 1000)) == std::vector<std::int32_t>{verb::kCrawl});
        SetAs(g, "Crouch", 1.0f);
        REQUIRE(Plays(RunFrame(c, g, 1100)).size() == 1);  // DamageLStand held
        const std::uint64_t controller = ReadAsController(g, kActor);
        CHECK(c.HeldController() == controller);
        CHECK(c.SkipSlotPlay(controller, 0, "DamageS"));  // rc17f's crouched adult
        CHECK(c.SkipSlotPlay(controller, 0, "Move"));
        CHECK_FALSE(c.SkipSlotPlay(controller, 0, "DamageLStandStartPose"));  // the pose itself
        CHECK_FALSE(c.SkipSlotPlay(controller, 0, "HorseRideOn"));   // a horse's
        c.Want(Want(true, true, true, kActor));  // an event: its plays run at once
        CHECK(c.HeldController() == 0);
        CHECK_FALSE(c.SkipSlotPlay(controller, 0, "Demo"));
    }
}

TEST_CASE("dbno body: issue 337 part 2, no offer (or no live anchor) in kOfferWaitReads frames: the child is laid down") {
    for (const bool live : {false, true}) {
        Guest g;
        Crawl c;
        ChildDown(c, g, live, 0);
        std::uint64_t t = 1000;
        for (int i = 0; i < Crawl::kOfferWaitReads - 1; ++i) {
            CHECK_FALSE(c.Skip(kBsa, Req(verb::kWait), false));  // the game's own verbs run while waiting
            const auto f = RunFrame(c, g, t += 16);
            CHECK(Verbs(f).empty());
            CHECK(Plays(f).empty());
        }
        CHECK_FALSE(c.LaidDown());
        int asked = 0;
        for (int i = 0; i < 30; ++i) {
            c.Skip(kBsa, Req(verb::kWait), false);
            asked += static_cast<int>(Verbs(RunFrame(c, g, t += 16)).size());
        }
        CHECK(asked == 1);
        CHECK(c.LaidDown());
        CHECK(ReadSlot0(g, kActor)->name == "Crouch");
        CHECK(c.Totals().child_poses == 1);
        SetAnchor(std::nullopt);
    }
}

TEST_CASE("dbno body: downed-move-0130, a child laid down for want of an offer takes the game's late Crawl offer once") {
    Guest g;
    Crawl c;
    ChildDown(c, g, true, 0);
    std::uint64_t t = 1000;
    for (int i = 0; i < Crawl::kOfferWaitReads + 30 && !c.LaidDown(); ++i) {
        c.Skip(kBsa, Req(verb::kWait), false);
        RunFrame(c, g, t += 16);
    }
    for (int i = 0; i < 40; ++i) {  // laid down, Crawl taken: the lying pose held
        c.Skip(kBsa, Req(verb::kWait), false);
        RunFrame(c, g, t += 16);
    }
    REQUIRE(c.LaidDown());
    CHECK(ReadSlot0(g, kActor)->name == "Crouch");
    CHECK(c.Totals().late_offers == 0);
    // rc17b (:13011): the anchor gets into the receiver's list late and the game offers Crawl.
    SetDoAction(g, addr::kDoActionCrawl);
    c.Skip(kBsa, Req(verb::kWait), false);
    RunFrame(c, g, t += 16);
    CHECK_FALSE(c.LaidDown());
    CHECK(c.Totals().late_offers == 1);
    CHECK_FALSE(c.Skip(kBsa, Req(verb::kWait), false));  // the slot is the game's again for this frame
    int asked = 0;
    for (int i = 0; i < 4; ++i) {
        c.Skip(kBsa, Req(verb::kWait), false);
        for (const std::int32_t v : Verbs(RunFrame(c, g, t += 16))) {
            asked += v == verb::kCrawl ? 1 : 0;
        }
    }
    CHECK(asked == 1);  // Crawl asked again on the offer
    SetAs(g, "CrouchLockOnMove", 1.0f);  // the game's crawl enters
    RunFrame(c, g, t += 16);
    CHECK(c.GameCrawl());
    CHECK_FALSE(c.LaidDown());
    SetAnchor(std::nullopt);
}

TEST_CASE("dbno body: downed-move-0130, no late offer taken while none comes, after a crawl that ran, or twice a down") {
    {  // no offer: he stays laid down
        Guest g;
        Crawl c;
        ChildDown(c, g, true, 0);
        std::uint64_t t = 1000;
        for (int i = 0; i < Crawl::kOfferWaitReads + 200; ++i) {
            c.Skip(kBsa, Req(verb::kWait), false);
            RunFrame(c, g, t += 16);
        }
        CHECK(c.LaidDown());
        CHECK(c.Totals().late_offers == 0);
        SetAnchor(std::nullopt);
    }
    {  // the game's crawl ran and ended by itself: laid down for good, the offer is not taken again
        Guest g;
        Crawl c;
        ChildDown(c, g, true, addr::kDoActionCrawl);
        std::uint64_t t = 1000;
        c.Skip(kBsa, Req(verb::kWait), false);
        RunFrame(c, g, t += 16);
        c.Skip(kBsa, Req(verb::kWait), false);
        REQUIRE(Verbs(RunFrame(c, g, t += 16)) == std::vector<std::int32_t>{verb::kCrawl});
        SetAs(g, "CrouchLockOnMove", 1.0f);
        RunFrame(c, g, t += 16);
        REQUIRE(c.GameCrawl());
        SetAs(g, "Wait", 1.0f);  // ended by itself
        for (int i = 0; i < 10; ++i) {
            RunFrame(c, g, t += 16);
        }
        REQUIRE(c.LaidDown());
        for (int i = 0; i < 60; ++i) {  // the do action still reads Crawl
            c.Skip(kBsa, Req(verb::kWait), false);
            RunFrame(c, g, t += 16);
        }
        CHECK(c.LaidDown());
        CHECK(c.Totals().late_offers == 0);
        SetAnchor(std::nullopt);
    }
    {  // taken once; laid down again for want of an offer: not taken a second time this down
        Guest g;
        Crawl c;
        ChildDown(c, g, true, 0);
        std::uint64_t t = 1000;
        for (int i = 0; i < Crawl::kOfferWaitReads + 30 && !c.LaidDown(); ++i) {
            c.Skip(kBsa, Req(verb::kWait), false);
            RunFrame(c, g, t += 16);
        }
        REQUIRE(c.LaidDown());
        SetDoAction(g, addr::kDoActionCrawl);
        c.Skip(kBsa, Req(verb::kWait), false);
        RunFrame(c, g, t += 16);
        REQUIRE(c.Totals().late_offers == 1);
        SetDoAction(g, 0);  // the offer goes before the ask
        for (int i = 0; i < Crawl::kOfferWaitReads + 60; ++i) {
            c.Skip(kBsa, Req(verb::kWait), false);
            RunFrame(c, g, t += 16);
        }
        REQUIRE(c.LaidDown());
        SetDoAction(g, addr::kDoActionCrawl);
        for (int i = 0; i < 60; ++i) {
            c.Skip(kBsa, Req(verb::kWait), false);
            RunFrame(c, g, t += 16);
        }
        CHECK(c.LaidDown());
        CHECK(c.Totals().late_offers == 1);
        SetAnchor(std::nullopt);
    }
}

TEST_CASE("dbno body: issue 337 part 2, an adult is never played the child's lying wait") {
    Guest g;
    MakeAs(g, "Wait", 1.0f);
    Crawl c;
    c.Want(Want(false, false, true, kActor));
    c.Skip(kBsa, Req(verb::kWait, 2), false);
    c.Want(Want(true, false, true, kActor));
    RunFrame(c, g, 984);
    c.Skip(kBsa, Req(verb::kWait, 2), false);
    CHECK(Verbs(RunFrame(c, g, 1000)) == std::vector<std::int32_t>{verb::kCrawl});
    std::uint64_t t = 1000;
    // (fix-dbno-adult-pose-0144: also the game's own DamageLStand, whose clip the hit's direction picks)
    for (const char* name : {"CrouchLockOnMove", "CrouchLockOnMoveEnd", "Wait", "Crouch", "DamageLStand"}) {
        SetAs(g, name, 1.0f);
        for (int i = 0; i < 5; ++i) {
            for (const Made& m : Plays(RunFrame(c, g, t += 16))) {
                CHECK(m.as == "DamageLStandStartPose");
            }
        }
        CHECK(ReadSlot0(g, kActor)->name == "DamageLStandStartPose");
    }
    CHECK_FALSE(c.LaidDown());
    CHECK(c.Totals().child_poses == 0);
}

namespace {
// A receiver for our Link (kActor's components at kActor + 0x100, as SetDoAction) whose sorted list holds `types`
// (valid unless listed in `invalid`). Returns each entry (the pick's answer: [list + 8 i]).
std::vector<std::uint64_t> MakeReceiver(Guest& g, std::uint64_t recv, const std::vector<std::uint32_t>& types,
                                        const std::set<std::size_t>& invalid = {}) {
    const std::uint64_t parts = kActor + 0x100, list = recv + 0x1000;
    g.Write(kActor + addr::kActorComponents, &parts, sizeof parts);
    g.Write(parts + attn::kComponentReceiver, &recv, sizeof recv);
    const std::int32_t count = static_cast<std::int32_t>(types.size());
    g.Write(recv + attn::kCount, &count, sizeof count);
    g.Write(recv + attn::kList, &list, sizeof list);
    std::vector<std::uint64_t> entries;
    for (std::size_t i = 0; i < types.size(); ++i) {
        const std::uint64_t entry = list + 0x100 + 0x10 * i, record = list + 0x400 + 0x80 * i;
        const std::uint16_t flags = invalid.count(i) != 0 ? 0 : 1;
        g.Write(list + 8 * i, &entry, sizeof entry);
        g.Write(entry, &record, sizeof record);
        g.Write(record + attn::kRecordFlags, &flags, sizeof flags);
        g.Write(record + attn::kRecordActionType, &types[i], sizeof types[i]);
        entries.push_back(entry);
    }
    return entries;
}
GuestRead ReadOf(Guest& g) {
    return [&g](std::uint64_t a, void* out, std::size_t n) { return g.Read(a, out, n); };
}
}  // namespace

TEST_CASE("dbno body (row 337 root fix): the Crawl entry is found in the whole receiver list, not only the pick's first category") {
    Guest g;
    const std::uint64_t recv = kActor + 0xb000;
    CHECK_FALSE(CrawlEntry(ReadOf(g), 0));
    CHECK_FALSE(CrawlEntry(ReadOf(g), recv));  // nothing there
    // A Talk first (the Deku Tree's), an invalid Crawl, then the anchor's valid Crawl.
    auto e = MakeReceiver(g, recv, {1, addr::kDoActionCrawl, 0, addr::kDoActionCrawl}, {1});
    REQUIRE(CrawlEntry(ReadOf(g), recv));
    CHECK(*CrawlEntry(ReadOf(g), recv) == e[3]);
    // No Crawl at all (the anchor not in the list): nothing, the game's own pick.
    e = MakeReceiver(g, recv, {1, 3, 0});
    CHECK_FALSE(CrawlEntry(ReadOf(g), recv));
    // An empty list.
    MakeReceiver(g, recv, {});
    CHECK_FALSE(CrawlEntry(ReadOf(g), recv));
}

TEST_CASE("dbno body (row 337 root fix): the game's attention pick answers the Crawl entry only for our downed child's receiver and (0, -1, -1)") {
    const std::array<float, 9> identity{1, 0, 0, 0, 1, 0, 0, 0, 1};
    const std::uint32_t any = 0xffffffffu;
    Guest g;
    MakeAs(g, "DamageS", 1.0f);
    SetDoAction(g, 0);
    const std::uint64_t recv = kActor + 0xb000;
    const auto e = MakeReceiver(g, recv, {1, addr::kDoActionCrawl});  // a Talk sorted before the anchor
    Crawl c;
    c.Want(Want(false, false, false, kActor));
    c.Skip(kBsa, Req(verb::kWait), false);
    SetAnchor(std::nullopt);
    RunFrame(c, g, 1000);
    // Up: the game's own pick, no receiver of ours.
    CHECK(c.PickReceiver() == 0);
    CHECK_FALSE(c.PickCrawl(recv, 0, any, any, ReadOf(g)));

    // Downed child with this down's anchor: from his next frame, his receiver's pick is the anchor's Crawl.
    SetAnchor(AnchorFor(true, false, false, {0, 0, 0}, identity));
    AnchorLive(Anchor()->down);
    c.Want(Want(true, false, false, kActor));
    RunFrame(c, g, 1016);
    CHECK(c.PickReceiver() == recv);
    REQUIRE(c.PickCrawl(recv, 0, any, any, ReadOf(g)));
    CHECK(*c.PickCrawl(recv, 0, any, any, ReadOf(g)) == e[1]);
    CHECK(c.Totals().crawl_picks == 2);
    // Only the do action's / the crawl's own call: a masked pick or other filters run the game's.
    CHECK_FALSE(c.PickCrawl(recv, 1ull << 1, any, any, ReadOf(g)));
    CHECK_FALSE(c.PickCrawl(recv, 0, 0, any, ReadOf(g)));
    CHECK_FALSE(c.PickCrawl(recv, 0, any, 2, ReadOf(g)));
    // Another receiver (a puppet's, another actor's): the game's.
    CHECK_FALSE(c.PickCrawl(recv + 0x10, 0, any, any, ReadOf(g)));
    CHECK_FALSE(c.PickCrawl(0, 0, any, any, ReadOf(g)));
    bool noted = false;
    for (const auto& n : c.TakeNotes()) {
        noted = noted || n.find("attention pick answered with the Crawl target") != std::string::npos;
    }
    CHECK(noted);

    // No Crawl in his list (the anchor not in it): the game's own pick, noted once.
    MakeReceiver(g, recv, {1, 3});
    CHECK_FALSE(c.PickCrawl(recv, 0, any, any, ReadOf(g)));
    MakeReceiver(g, recv, {1, addr::kDoActionCrawl});

    // An event: the game's own pick from that frame.
    c.Want(Want(true, true, false, kActor));
    CHECK(c.PickReceiver() == 0);
    CHECK_FALSE(c.PickCrawl(recv, 0, any, any, ReadOf(g)));
    c.Want(Want(true, false, false, kActor));
    RunFrame(c, g, 1032);
    CHECK(c.PickReceiver() == recv);

    // Up again (revived): the game's own pick at once (its get-up, its prompts).
    c.Want(Want(false, false, false, kActor));
    CHECK(c.PickReceiver() == 0);
    CHECK_FALSE(c.PickCrawl(recv, 0, any, any, ReadOf(g)));
    RunFrame(c, g, 1048);
    CHECK(c.PickReceiver() == 0);

    // An adult has no crawl (the anchor's check is childhood only): never answered.
    SetAnchor(AnchorFor(true, false, true, {0, 0, 0}, identity));
    c.Want(Want(true, false, true, kActor));
    RunFrame(c, g, 1064);
    CHECK(c.PickReceiver() == 0);
    CHECK_FALSE(c.PickCrawl(recv, 0, any, any, ReadOf(g)));
    SetAnchor(std::nullopt);
}

namespace {
float AxisYaw(const std::array<float, 3>& a) {
    return std::atan2(a[0], a[2]);
}
constexpr float kDeg = 3.14159265358979323846f / 180.0f;
}  // namespace

TEST_CASE("dbno body (rows 44 + 337, patch 0055): the crawl's axis turns toward the stick's line at the capped rate") {
    const std::array<float, 3> ahead{0, 0, 1};  // yaw 0 (+Z, as Pad::camera_yaw)
    const double frame = 1.0 / 60.0;
    const float step = Crawl::kCrawlTurnRadPerS * static_cast<float>(frame);
    // Stick right (+X): a step of the cap toward it, no more.
    auto t = Crawl::TurnedAxis(ahead, 90 * kDeg, 1.0f, frame);
    REQUIRE(t);
    CHECK(AxisYaw(*t) == doctest::Approx(step).epsilon(1e-4));
    // Left: the other way.
    t = Crawl::TurnedAxis(ahead, -90 * kDeg, 1.0f, frame);
    REQUIRE(t);
    CHECK(AxisYaw(*t) == doctest::Approx(-step).epsilon(1e-4));
    // A stall counts as kCrawlTurnMaxStepS only (no jump after a pause).
    t = Crawl::TurnedAxis(ahead, 90 * kDeg, 1.0f, 2.0);
    REQUIRE(t);
    CHECK(AxisYaw(*t) == doctest::Approx(Crawl::kCrawlTurnRadPerS * Crawl::kCrawlTurnMaxStepS).epsilon(1e-4));
    // Straight back is the game's back crawl along the same line: no half turn.
    t = Crawl::TurnedAxis(ahead, 180 * kDeg, 1.0f, frame);
    REQUIRE(t);
    CHECK(std::abs(AxisYaw(*t)) < 1e-5f);
    // Sideways is never a tie (a real stick is noise around 90 degrees): exactly square, a hair either side, and up
    // to kCrawlBackRad, it turns toward the stick (review-a105-1, build 46325195086).
    for (const double deg : {90.0, 90.0 - 1e-4, 90.0 + 1e-4, 100.0, 115.0}) {
        const float rad = static_cast<float>(deg * 3.14159265358979323846 / 180.0);
        t = Crawl::TurnedAxis(ahead, rad, 1.0f, frame);
        REQUIRE(t);
        CHECK(AxisYaw(*t) == doctest::Approx(step).epsilon(1e-4));
        t = Crawl::TurnedAxis(ahead, -rad, 1.0f, frame);
        REQUIRE(t);
        CHECK(AxisYaw(*t) == doctest::Approx(-step).epsilon(1e-4));
    }
    // Past kCrawlBackRad (125 degrees): the back crawl, turning the line's near end (-55 degrees) left.
    t = Crawl::TurnedAxis(ahead, 125 * kDeg, 1.0f, frame);
    REQUIRE(t);
    CHECK(AxisYaw(*t) == doctest::Approx(-step).epsilon(1e-4));
    // Back and right (135 degrees): the line's near end is -45 degrees, so he turns left while crawling back.
    t = Crawl::TurnedAxis(ahead, 135 * kDeg, 1.0f, frame);
    REQUIRE(t);
    CHECK(AxisYaw(*t) == doctest::Approx(-step).epsilon(1e-4));
    // Held toward 30 degrees: it gets there and stays (never past it).
    std::array<float, 3> a = ahead;
    for (int i = 0; i < 200; ++i) {
        a = *Crawl::TurnedAxis(a, 30 * kDeg, 1.0f, frame);
    }
    CHECK(AxisYaw(a) == doctest::Approx(30 * kDeg).epsilon(1e-4));
    // Across +-180: the short way.
    const std::array<float, 3> back_left{std::sin(170 * kDeg), 0, std::cos(170 * kDeg)};
    t = Crawl::TurnedAxis(back_left, -170 * kDeg, 1.0f, frame);
    REQUIRE(t);
    const float moved = std::remainder(AxisYaw(*t) - 170 * kDeg, 2 * 3.14159265f);
    CHECK(moved == doctest::Approx(step).epsilon(1e-3));
    // The axis keeps its height part and its length on the ground.
    const std::array<float, 3> sloped{0, 0.3f, 2.5f};
    t = Crawl::TurnedAxis(sloped, 90 * kDeg, 1.0f, frame);
    REQUIRE(t);
    CHECK((*t)[1] == 0.3f);
    CHECK(std::hypot((*t)[0], (*t)[2]) == doctest::Approx(2.5f).epsilon(1e-5));
}

TEST_CASE("dbno body (rows 44 + 337, patch 0055): the crawl's axis stays for a small stick, no step or no ground direction") {
    const std::array<float, 3> ahead{0, 0, 1};
    CHECK_FALSE(Crawl::TurnedAxis(ahead, 1.0f, Crawl::kCrawlTurnDeadZone * 0.9f, 1.0 / 60));  // (the dead zone)
    CHECK(Crawl::TurnedAxis(ahead, 1.0f, Crawl::kCrawlTurnDeadZone, 1.0 / 60));
    CHECK_FALSE(Crawl::TurnedAxis(ahead, 1.0f, 1.0f, 0.0));  // the first frame of a move: no step yet
    CHECK_FALSE(Crawl::TurnedAxis(ahead, 1.0f, 1.0f, -1.0));
    CHECK_FALSE(Crawl::TurnedAxis({0, 1, 0}, 1.0f, 1.0f, 1.0 / 60));  // straight up: no direction on the ground
    CHECK_FALSE(Crawl::TurnedAxis({0, 0, 0}, 1.0f, 1.0f, 1.0 / 60));
    CHECK_FALSE(Crawl::TurnedAxis(ahead, std::nanf(""), 1.0f, 1.0 / 60));
    CHECK_FALSE(Crawl::TurnedAxis({std::nanf(""), 0, 1}, 1.0f, 1.0f, 1.0 / 60));
}

TEST_CASE("dbno body (rows 44 + 337, patch 0055): the stick is used only while fresh") {
    Crawl c;
    CHECK_FALSE(c.FreshStick(1'000'000));  // never noted
    c.NoteStick(0.5f, -1.0f, 1'000'000);
    const auto s = c.FreshStick(1'000'000 + Crawl::kCrawlStickFreshUs);
    REQUIRE(s);
    CHECK(s->x == 0.5f);
    CHECK(s->y == -1.0f);
    CHECK_FALSE(c.FreshStick(1'000'001 + Crawl::kCrawlStickFreshUs));  // the pad stopped (a pause, a load)
    CHECK_FALSE(c.FreshStick(999'999));
}

TEST_CASE("dbno body (rows 44 + 337, patch 0055): only our downed child's running crawl, in its moving state, is turned") {
    Guest g;
    Crawl c;
    ChildDown(c, g, true, addr::kDoActionCrawl);
    std::uint64_t t = 1000;
    const std::array<float, 3> ahead{0, 0, 1};
    const Crawl::Ground right{90 * kDeg, 1.0f};
    CHECK(c.TurnActor() == 0);  // no Crawl taken yet
    CHECK_FALSE(c.TurnAxis(kActor, Crawl::kCrawlMoveState, ahead, right, 1'000'000));
    c.Skip(kBsa, Req(verb::kWait), false);
    RunFrame(c, g, t += 16);
    c.Skip(kBsa, Req(verb::kWait), false);
    REQUIRE(Verbs(RunFrame(c, g, t += 16)) == std::vector<std::int32_t>{verb::kCrawl});
    SetAs(g, "CrouchLockOnMove", 1.0f);
    CHECK(RunFrame(c, g, t += 16).empty());
    REQUIRE(c.GameCrawl());
    CHECK(c.TurnActor() == kActor);
    c.TakeNotes();
    std::uint64_t us = 2'000'000;
    CHECK_FALSE(c.TurnAxis(kActor, Crawl::kCrawlMoveState, ahead, right, us));  // the move's first frame: no step
    const auto turned = c.TurnAxis(kActor, Crawl::kCrawlMoveState, ahead, right, us += 16'667);
    REQUIRE(turned);
    CHECK(AxisYaw(*turned) > 0.0f);
    CHECK(AxisYaw(*turned) < 3 * kDeg);
    CHECK(c.Totals().crawl_turns == 1);
    // Another Link, another state (the enter, the get-up), no camera: the game's own axis.
    CHECK_FALSE(c.TurnAxis(kActor2, Crawl::kCrawlMoveState, ahead, right, us += 16'667));
    CHECK_FALSE(c.TurnAxis(kActor, 3, ahead, right, us += 16'667));
    CHECK_FALSE(c.TurnAxis(kActor, 5, ahead, right, us += 16'667));
    CHECK_FALSE(c.TurnAxis(kActor, Crawl::kCrawlMoveState, ahead, std::nullopt, us += 16'667));
    CHECK_FALSE(c.TurnAxis(kActor, Crawl::kCrawlMoveState, ahead, std::nullopt, us += 16'667));
    int turn_lines = 0;
    int camera_lines = 0;
    for (const auto& n : c.TakeNotes()) {
        turn_lines += n.find("turns with the stick") != std::string::npos ? 1 : 0;
        camera_lines += n.find("no camera") != std::string::npos ? 1 : 0;
    }
    CHECK(turn_lines == 1);
    CHECK(camera_lines == 1);  // once a down
    // Stick straight on: nothing to write.
    CHECK_FALSE(c.TurnAxis(kActor, Crawl::kCrawlMoveState, ahead, Crawl::Ground{0, 1}, us += 16'667));
    CHECK_FALSE(c.TurnAxis(kActor, Crawl::kCrawlMoveState, ahead, Crawl::Ground{0, 1}, us += 16'667));
    // In an event the event drives him; up again: the game's own axis.
    c.Want(Want(true, true, false, kActor));
    CHECK(c.TurnActor() == 0);
    CHECK_FALSE(c.TurnAxis(kActor, Crawl::kCrawlMoveState, ahead, right, us += 16'667));
    c.Want(Want(false, false, false, kActor));
    CHECK(c.TurnActor() == 0);
    CHECK_FALSE(c.TurnAxis(kActor, Crawl::kCrawlMoveState, ahead, right, us += 16'667));
    SetAnchor(std::nullopt);
}

TEST_CASE("dbno body (rows 44 + 337, patch 0055): an adult (no game crawl) is never turned") {
    Guest g;
    MakeAs(g, "Wait", 1.0f);
    Crawl c;
    c.Want(Want(false, false, true, kActor));
    c.Skip(kBsa, Req(verb::kWait, 2), false);
    c.Want(Want(true, false, true, kActor));
    std::uint64_t t = 984;
    RunFrame(c, g, t);
    c.Skip(kBsa, Req(verb::kWait, 2), false);
    RunFrame(c, g, t += 16);
    SetAs(g, "CrouchLockOnMove", 1.0f);  // (even with a crawl clip in slot 0)
    for (int i = 0; i < 5; ++i) {
        RunFrame(c, g, t += 16);
        CHECK(c.TurnActor() == 0);
    }
    CHECK_FALSE(c.TurnAxis(kActor, Crawl::kCrawlMoveState, {0, 0, 1}, Crawl::Ground{1.5f, 1}, 1'000'000));
    CHECK_FALSE(c.TurnAxis(kActor, Crawl::kCrawlMoveState, {0, 0, 1}, Crawl::Ground{1.5f, 1}, 1'016'667));
}

namespace {
// Our Link's component table [actor+0x270] and its Player work [table+0x358]: the same as SetDoAction's (the do
// action is read from that work), so a child's crawl offer still reads Crawl.
constexpr std::uint64_t kParts = kActor + 0x100;
constexpr std::uint64_t kWork = kActor + 0xa000;
void SetWork(Guest& g, std::uint64_t actor = kActor, std::uint64_t parts = kParts, std::uint64_t work = kWork) {
    g.Write(actor + addr::kActorComponents, &parts, sizeof parts);
    g.Write(parts + addr::kComponentWork, &work, sizeof work);
}
std::vector<Made> Steers(const std::vector<Made>& made) {
    std::vector<Made> out;
    for (const Made& m : made) {
        if (m.function == addr::kMoveTurn || m.function == addr::kMoverSet) {
            out.push_back(m);
        }
    }
    return out;
}
std::array<float, 3> SteerDir(Guest& g) {
    std::array<float, 3> d{};
    g.Read(kBlock + addr::kBlockDir, d.data(), sizeof d);
    return d;
}
// The camera as the module's provider gives it: the stick's yaw (x = sin, z = cos) and length, no camera turn.
Crawl::GroundOf FlatCamera() {
    return [](float x, float y) -> std::optional<Crawl::Ground> {
        return Crawl::Ground{std::atan2(x, y), std::hypot(x, y)};
    };
}
int Lines(Crawl& c, const char* text) {
    int n = 0;
    for (const auto& line : c.TakeNotes()) {
        n += line.find(text) != std::string::npos ? 1 : 0;
    }
    return n;
}
// An adult laid down and held in kLyingPose (as the patch 0049 test), at t = 1100.
void AdultHeld(Crawl& c, Guest& g, std::uint64_t base_ms = 0) {  // (base_ms: a later down, crawl-44-turn)
    MakeAs(g, "Wait", 1.0f);
    SetWork(g);
    c.Want(Want(false, false, true, kActor));
    c.Skip(kBsa, Req(verb::kWait, 2), false);
    c.Want(Want(true, false, true, kActor));
    RunFrame(c, g, base_ms + 984);
    c.Skip(kBsa, Req(verb::kWait, 2), false);
    REQUIRE(Verbs(RunFrame(c, g, base_ms + 1000)) == std::vector<std::int32_t>{verb::kCrawl});
    SetAs(g, "Crouch", 1.0f);
    REQUIRE(Plays(RunFrame(c, g, base_ms + 1100)).size() == 1);  // DamageLStand held
    REQUIRE(c.HeldActor() == kActor);
}
}  // namespace

TEST_CASE("dbno body (rows 44 + 337, patch 0056): the stick's move on the ground: direction, speed, dead zone") {
    CHECK_FALSE(Crawl::SteerFor(0.0f, 0.0f));
    CHECK_FALSE(Crawl::SteerFor(0.0f, Crawl::kCrawlTurnDeadZone * 0.9f));
    CHECK_FALSE(Crawl::SteerFor(std::nanf(""), 1.0f));
    CHECK_FALSE(Crawl::SteerFor(0.0f, std::nanf("")));
    const auto ahead = Crawl::SteerFor(0.0f, 1.0f);
    REQUIRE(ahead);
    CHECK(ahead->dir[0] == doctest::Approx(0.0f));
    CHECK(ahead->dir[1] == 0.0f);
    CHECK(ahead->dir[2] == doctest::Approx(1.0f));
    CHECK(ahead->speed == doctest::Approx(Crawl::kSteerMetresPerS / 60.0f));  // the mover's own x 60
    const auto right = Crawl::SteerFor(90 * kDeg, 0.5f);
    REQUIRE(right);
    CHECK(right->dir[0] == doctest::Approx(1.0f));
    CHECK(std::abs(right->dir[2]) < 1e-6f);
    CHECK(right->speed == doctest::Approx(0.5f * Crawl::kSteerMetresPerS / 60.0f));
    const auto past = Crawl::SteerFor(-90 * kDeg, 1.4f);  // a corner of the stick: never past full speed
    REQUIRE(past);
    CHECK(past->dir[0] == doctest::Approx(-1.0f));
    CHECK(past->speed == doctest::Approx(Crawl::kSteerMetresPerS / 60.0f));
    // Far under the game's mover cap (main+0x3e41004 = 0.926 a frame): the cap never changes it.
    CHECK(Crawl::kSteerMetresPerS / 60.0f < 0.926f);
}

TEST_CASE("dbno body (rows 44 + 337, patch 0056): a downed adult held lying moves and turns along the stick, the game's own mover writes skipped meanwhile") {
    Guest g;
    Crawl c;
    c.SetGroundOf(FlatCamera());
    c.SetSteerWrapped(true);
    AdultHeld(c, g);
    // No stick yet: held still from his first held frame (adult-slide-0130), the game's writes for him skipped.
    CHECK(c.SteerWork() == kWork);
    CHECK(c.SkipMove(kWork, 0x1234, 1'100'000));
    CHECK(c.Totals().still_holds == 1);
    c.TakeNotes();
    std::uint64_t t = 1116;
    c.NoteStick(1.0f, 0.0f, t * 1000);  // full right
    auto steers = Steers(RunFrame(c, g, t));
    REQUIRE(steers.size() == 1);
    CHECK(steers[0].function == addr::kMoveTurn);
    CHECK(steers[0].x0 == kWork);
    CHECK(steers[0].x1 == kBlock + addr::kBlockDir);
    CHECK(steers[0].s0 == doctest::Approx(Crawl::kSteerMetresPerS / 60.0f));
    CHECK(SteerDir(g)[0] == doctest::Approx(1.0f));
    CHECK(SteerDir(g)[1] == 0.0f);
    CHECK(c.SteerWork() == kWork);
    CHECK(c.HeldActor() == kActor);  // still held in the pose
    CHECK(Lines(c, "adult Link held lying moves with the stick") == 1);
    // The wrap: the game's own writes for his work are skipped; ours (our direction block) and every other mover run.
    const std::uint64_t us = t * 1000 + 5'000;
    CHECK(c.SkipMove(kWork, kWork + 448, us));  // the game's stop passes the mover's own direction
    CHECK(c.SkipMove(kWork, 0x7ff000, us));     // a node's stack direction
    CHECK_FALSE(c.SkipMove(kWork, kBlock + addr::kBlockDir, us));  // our own call
    CHECK_FALSE(c.SkipMove(0x72000, 0x7ff000, us));                // another character's mover
    CHECK_FALSE(c.SkipMove(kWork, 0x7ff000, t * 1000 + Crawl::kSteerFreshUs + 1));  // a steer not renewed
    // Every frame while the stick is held: once a frame, the note once a down. Half forward is square to his
    // heading (right): it turns him toward it at kCrawlTurnRadPerS, never a sideways jump (crawl-44-turn).
    for (int i = 0; i < 5; ++i) {
        t += 16;
        c.NoteStick(0.0f, 0.5f, t * 1000);  // half forward
        steers = Steers(RunFrame(c, g, t));
        REQUIRE(steers.size() == 1);
        CHECK(steers[0].function == addr::kMoveTurn);
        CHECK(steers[0].s0 == doctest::Approx(0.5f * Crawl::kSteerMetresPerS / 60.0f));
    }
    CHECK(AxisYaw(SteerDir(g)) == doctest::Approx(90 * kDeg - 5 * Crawl::kCrawlTurnRadPerS * 0.016f).epsilon(1e-3));
    CHECK(c.Totals().steers == 6);
    CHECK(Lines(c, "held lying moves with the stick") == 0);
    // The stick in the dead zone (adult-slide-0130): still held, so every frame our mover write at speed 0 along
    // his last direction, and the game's own writes for him stay skipped (he lies still, no slide).
    const auto last_dir = SteerDir(g);
    const auto holds = c.Totals().still_holds;
    for (int i = 0; i < 2; ++i) {
        t += 16;
        c.NoteStick(0.1f, 0.0f, t * 1000);
        steers = Steers(RunFrame(c, g, t));
        REQUIRE(steers.size() == 1);
        CHECK(steers[0].function == addr::kMoverSet);
        CHECK(steers[0].x0 == kWork);
        CHECK(steers[0].x1 == kBlock + addr::kBlockDir);
        CHECK(steers[0].s0 == 0.0f);
        CHECK(SteerDir(g) == last_dir);  // (his body stays as it is)
        CHECK(c.SteerWork() == kWork);
        CHECK(c.SkipMove(kWork, kWork + 448, t * 1000));
    }
    CHECK(c.Totals().still_holds == holds + 2);
    CHECK(c.Totals().steer_stops == 0);
    // A stale stick (the pad stopped) is let go too.
    t += 16;
    c.NoteStick(-1.0f, 0.0f, t * 1000);
    REQUIRE(Steers(RunFrame(c, g, t)).size() == 1);
    t += 300;
    steers = Steers(RunFrame(c, g, t));
    REQUIRE(steers.size() == 1);
    CHECK(steers[0].function == addr::kMoverSet);
    // An event drives him: stopped, not steered.
    t += 16;
    c.NoteStick(-1.0f, 0.0f, t * 1000);
    REQUIRE(Steers(RunFrame(c, g, t)).size() == 1);
    c.Want(Want(true, true, true, kActor));
    t += 16;
    c.NoteStick(-1.0f, 0.0f, t * 1000);
    steers = Steers(RunFrame(c, g, t));
    REQUIRE(steers.size() == 1);
    CHECK(steers[0].function == addr::kMoverSet);
    t += 16;
    c.NoteStick(-1.0f, 0.0f, t * 1000);
    CHECK(Steers(RunFrame(c, g, t)).empty());
    CHECK(c.SteerWork() == 0);
}

TEST_CASE("dbno body (adult-slide-0130): a downed Link held lying, the stick let go, lies still: his mover at speed 0 every frame, the game's writes for him skipped") {
    // rc17n (hand-shots-0121-8 row 3): a downed adult slid ~5 m/s across Hyrule Field with no input; no steer line in
    // the log, so the game's own nodes moved him between steers (SkipMove covered steered frames only).
    Guest g;
    Crawl c;
    c.SetGroundOf(FlatCamera());
    c.SetSteerWrapped(true);
    const std::array<float, 3> junk{0.5f, 0.0f, 0.5f};
    g.Write(kBlock + addr::kBlockDir, junk.data(), sizeof junk);  // (an older down's direction left in the block)
    AdultHeld(c, g);
    CHECK(Lines(c, "adult Link held lying lies still while the stick is let go") == 1);
    CHECK(SteerDir(g) == std::array<float, 3>{0.0f, 0.0f, 0.0f});  // no steer yet this down: no wanted move
    std::uint64_t t = 1100;
    for (int i = 0; i < 120; ++i) {  // two seconds lying, no stick at all
        t += 16;
        const auto steers = Steers(RunFrame(c, g, t));
        REQUIRE(steers.size() == 1);
        CHECK(steers[0].function == addr::kMoverSet);
        CHECK(steers[0].x0 == kWork);
        CHECK(steers[0].x1 == kBlock + addr::kBlockDir);
        CHECK(steers[0].s0 == 0.0f);
        // Every game write for his work is skipped (a root-motion move, a node's stack direction, a knock-back or
        // the mover's own direction); ours and every other character's run.
        CHECK(c.SkipMove(kWork, 0x7ff000, t * 1000 + 8'000));
        CHECK(c.SkipMove(kWork, kWork + 448, t * 1000 + 8'000));
        CHECK_FALSE(c.SkipMove(kWork, kBlock + addr::kBlockDir, t * 1000 + 8'000));
        CHECK_FALSE(c.SkipMove(0x72000, 0x7ff000, t * 1000 + 8'000));
    }
    CHECK(c.Totals().still_holds == 121);
    CHECK(c.Totals().steers == 0);
    CHECK(Lines(c, "lies still while the stick is let go") == 0);  // (once a down)
    // The stick moves him as before; let go, he lies still along his last direction.
    t += 16;
    c.NoteStick(0.0f, 1.0f, t * 1000);
    auto steers = Steers(RunFrame(c, g, t));
    REQUIRE(steers.size() == 1);
    CHECK(steers[0].function == addr::kMoveTurn);
    CHECK(steers[0].s0 == doctest::Approx(Crawl::kSteerMetresPerS / 60.0f));
    const auto dir = SteerDir(g);
    CHECK(dir[2] == doctest::Approx(1.0f));
    t += 16;
    c.NoteStick(0.0f, 0.0f, t * 1000);  // let go
    steers = Steers(RunFrame(c, g, t));
    REQUIRE(steers.size() == 1);
    CHECK(steers[0].function == addr::kMoverSet);
    CHECK(steers[0].s0 == 0.0f);
    CHECK(SteerDir(g) == dir);
    // Up: one stop, then the mover is the game's (his get-up moves him).
    c.Want(Want(false, false, true, kActor));
    t += 16;
    steers = Steers(RunFrame(c, g, t));
    REQUIRE(steers.size() == 1);
    CHECK(steers[0].function == addr::kMoverSet);
    CHECK(c.SteerWork() == 0);
    CHECK_FALSE(c.SkipMove(kWork, 0x7ff000, t * 1000));
    CHECK(Steers(RunFrame(c, g, t + 16)).empty());
    CHECK(c.Totals().steer_stops == 1);
    // A new down: held still again, his old direction not kept (zero until his first stick).
    AdultHeld(c, g, t + 32);
    CHECK(SteerDir(g) == std::array<float, 3>{0.0f, 0.0f, 0.0f});
    CHECK(c.SteerWork() == kWork);
    CHECK(Lines(c, "lies still while the stick is let go") == 1);
}

TEST_CASE("dbno body (adult-slide-0130): not held lying, the mover is the game's (no wrap, an event)") {
    {
        Guest g;
        Crawl c;
        c.SetGroundOf(FlatCamera());
        AdultHeld(c, g);  // an older Hookshot (no patch 0056): nothing of ours
        CHECK(Steers(RunFrame(c, g, 1116)).empty());
        CHECK(c.SteerWork() == 0);
        CHECK(c.Totals().still_holds == 0);
    }
    {
        Guest g;
        Crawl c;
        c.SetGroundOf(FlatCamera());
        c.SetSteerWrapped(true);
        AdultHeld(c, g);
        c.Want(Want(true, true, true, kActor));  // an event drives him: one stop, then the game's
        const auto steers = Steers(RunFrame(c, g, 1116));
        REQUIRE(steers.size() == 1);
        CHECK(steers[0].function == addr::kMoverSet);
        CHECK(Steers(RunFrame(c, g, 1132)).empty());
        CHECK(c.SteerWork() == 0);
    }
}

TEST_CASE("dbno body (adult-slide-0130, review-c123-34): a fall, water or a dive gives his mover back to the game at once, held still again on the ground") {
    for (const std::int32_t pass : {verb::kFall, verb::kSwim, verb::kWaterDive, verb::kSlide}) {
        CAPTURE(pass);
        Guest g;
        Crawl c;
        c.SetGroundOf(FlatCamera());
        c.SetSteerWrapped(true);
        AdultHeld(c, g);
        REQUIRE(c.SteerWork() == kWork);  // held still
        // The game's pass verb (pushed off a ledge, into water) is let through: from this very write on the game's
        // mover writes for him run (no frame of ours in between).
        CHECK_FALSE(c.Skip(kBsa, Req(pass, 2), false));
        CHECK(c.SteerWork() == 0);
        CHECK_FALSE(c.SkipMove(kWork, 0x7ff000, 1'100'000));
        CHECK_FALSE(c.SkipMove(kWork, kWork + 448, 1'100'000));
        // While the world moves him: no still frame, no steer, no stop of ours, the stick or not.
        std::uint64_t t = 1100;
        for (int i = 0; i < 30; ++i) {
            t += 16;
            if (i % 2 == 0) {
                c.NoteStick(1.0f, 0.0f, t * 1000);
            }
            CHECK(Steers(RunFrame(c, g, t)).empty());
            CHECK(c.SteerWork() == 0);
        }
        CHECK(c.HeldActor() == 0);  // (the pose is not held either: the game's fall / swim plays)
        // Back on the ground (the game's Wait): the crawl is asked again, the pose held again, and he lies still.
        bool still = false;
        for (int i = 0; i < 400 && !still; ++i) {
            c.Skip(kBsa, Req(verb::kWait, 2), false);
            t += 16;
            for (const Made& m : Steers(RunFrame(c, g, t))) {
                still = still || (m.function == addr::kMoverSet && m.s0 == 0.0f && c.SteerWork() == kWork);
            }
            if (i == 20) {
                SetAs(g, "Crouch", 1.0f);  // (the game's own clip on slot 0: the pose is played again over it)
            }
        }
        CHECK(still);
        CHECK(c.HeldActor() == kActor);
    }
}

TEST_CASE("dbno body (crawl-44-turn): the held steer turns its heading with the stick, held back he turns round (crawl-44-6)") {
    const double frame = 1.0 / 60;
    const float step = Crawl::kCrawlTurnRadPerS * static_cast<float>(frame);
    std::optional<std::array<float, 3>> heading;
    // The dead zone: no move, no heading yet.
    CHECK_FALSE(Crawl::SteerAlong(heading, 0.0f, Crawl::kCrawlTurnDeadZone * 0.9f, frame));
    CHECK_FALSE(heading);
    // The first stick of a down sets the heading: he sets off toward it.
    auto s = Crawl::SteerAlong(heading, 0.0f, 1.0f, 0.0);
    REQUIRE(s);
    REQUIRE(heading);
    CHECK(s->dir[2] == doctest::Approx(1.0f));
    CHECK(AxisYaw(*heading) == doctest::Approx(0.0f));
    CHECK(s->speed == doctest::Approx(Crawl::kSteerMetresPerS / 60.0f));
    // Sideways (90 degrees right, and left): turns the heading by one step and moves along it, not sideways.
    s = Crawl::SteerAlong(heading, 90 * kDeg, 1.0f, frame);
    REQUIRE(s);
    CHECK(AxisYaw(*heading) == doctest::Approx(step).epsilon(1e-4));
    CHECK(AxisYaw(s->dir) == doctest::Approx(step).epsilon(1e-4));
    CHECK(s->dir[0] < 0.1f);  // (a sideways move would be 1)
    s = Crawl::SteerAlong(heading, -90 * kDeg, 1.0f, frame);
    REQUIRE(s);
    CHECK(std::abs(AxisYaw(*heading)) < 1e-4f);
    // Held sideways for a second: he turns 120 degrees round, a little each frame.
    heading = std::array<float, 3>{0.0f, 0.0f, 1.0f};
    float last = 0.0f;
    for (int i = 0; i < 30; ++i) {  // (half a second: still short of the stick)
        s = Crawl::SteerAlong(heading, 90 * kDeg, 1.0f, frame);
        REQUIRE(s);
        CHECK(AxisYaw(s->dir) - last == doctest::Approx(step).epsilon(1e-3));
        last = AxisYaw(s->dir);
    }
    CHECK(last == doctest::Approx(30 * step).epsilon(1e-3));
    // Up to 120 degrees from the heading turns him toward the stick.
    heading = std::array<float, 3>{0.0f, 0.0f, 1.0f};
    s = Crawl::SteerAlong(heading, 119 * kDeg, 1.0f, frame);
    REQUIRE(s);
    CHECK(AxisYaw(s->dir) == doctest::Approx(step).epsilon(1e-4));
    // Past 120 degrees (135) too: the heading turns toward the stick (right) and he moves along it, never along
    // -heading (crawl-44-6: the game's move + turn faces his body along his move, so a back move swung him round).
    heading = std::array<float, 3>{0.0f, 0.0f, 1.0f};
    s = Crawl::SteerAlong(heading, 135 * kDeg, 1.0f, frame);
    REQUIRE(s);
    CHECK(AxisYaw(*heading) == doctest::Approx(step).epsilon(1e-4));
    CHECK(s->dir[0] == doctest::Approx((*heading)[0]));
    CHECK(s->dir[2] == doctest::Approx((*heading)[2]));
    CHECK(s->dir[2] > 0.99f);
    // Straight back, held: he turns round, one step a frame, always moving along his heading, and once round
    // (180 / 120 degrees a second = 1.5 s) crawls toward the stick, the turn's side kept the whole way.
    heading = std::array<float, 3>{0.0f, 0.0f, 1.0f};
    s = Crawl::SteerAlong(heading, 180 * kDeg, 1.0f, frame);
    REQUIRE(s);
    CHECK(std::abs(AxisYaw(*heading)) == doctest::Approx(step).epsilon(1e-4));
    const float side = AxisYaw(*heading) > 0 ? 1.0f : -1.0f;
    for (int i = 1; i < 100; ++i) {
        s = Crawl::SteerAlong(heading, 180 * kDeg, 1.0f, frame);
        REQUIRE(s);
        CHECK(s->dir == *heading);
        if (i < 85) {
            CHECK(side * AxisYaw(*heading) == doctest::Approx((i + 1) * step).epsilon(1e-3));
        }
    }
    CHECK((*heading)[2] == doctest::Approx(-1.0f).epsilon(1e-4));  // round: he crawls toward the stick
    CHECK(s->speed == doctest::Approx(Crawl::kSteerMetresPerS / 60.0f));
    // A stall counts as kCrawlTurnMaxStepS only; the dead zone keeps the heading.
    heading = std::array<float, 3>{0.0f, 0.0f, 1.0f};
    s = Crawl::SteerAlong(heading, 90 * kDeg, 1.0f, 2.0);
    REQUIRE(s);
    CHECK(AxisYaw(*heading) ==
          doctest::Approx(Crawl::kCrawlTurnRadPerS * Crawl::kCrawlTurnMaxStepS).epsilon(1e-4));
    const auto kept = *heading;
    CHECK_FALSE(Crawl::SteerAlong(heading, -90 * kDeg, 0.1f, frame));
    CHECK(*heading == kept);
}

TEST_CASE("dbno body (crawl-44-turn): our held Link's heading turns frame by frame, back turns him round, a new down starts again") {
    Guest g;
    Crawl c;
    c.SetGroundOf(FlatCamera());
    c.SetSteerWrapped(true);
    AdultHeld(c, g);
    std::uint64_t t = 1116;
    c.NoteStick(0.0f, 1.0f, t * 1000);  // full forward: he sets off forward
    REQUIRE(Steers(RunFrame(c, g, t)).size() == 1);
    CHECK(SteerDir(g)[2] == doctest::Approx(1.0f));
    // Full right, every frame: the heading turns toward it, at most one step a frame (no sideways move).
    float last = 0.0f;
    for (int i = 0; i < 10; ++i) {
        t += 16;
        c.NoteStick(1.0f, 0.0f, t * 1000);
        REQUIRE(Steers(RunFrame(c, g, t)).size() == 1);
        const float yaw = AxisYaw(SteerDir(g));
        CHECK(yaw > last);
        CHECK(yaw - last <= Crawl::kCrawlTurnRadPerS * 0.016f + 1e-4f);
        last = yaw;
    }
    CHECK(last == doctest::Approx(10 * Crawl::kCrawlTurnRadPerS * 0.016f).epsilon(1e-3));
    CHECK(SteerDir(g)[0] < 0.6f);  // (still mostly ahead, not right)
    // The stick let go keeps the heading; a stick straight back of it turns him round (one step, along his heading,
    // never a move along -heading: crawl-44-6).
    t += 16;
    c.NoteStick(0.0f, 0.0f, t * 1000);
    REQUIRE(Steers(RunFrame(c, g, t)).size() == 1);  // (the stop)
    t += 16;
    c.NoteStick(-std::sin(last), -std::cos(last), t * 1000);
    REQUIRE(Steers(RunFrame(c, g, t)).size() == 1);
    // (32 ms since the last steer, the stop frame in between: at most kCrawlTurnMaxStepS of turn)
    CHECK(std::abs(AxisYaw(SteerDir(g)) - last) > 1e-4f);
    CHECK(std::abs(AxisYaw(SteerDir(g)) - last) <=
          Crawl::kCrawlTurnRadPerS * static_cast<float>(Crawl::kCrawlTurnMaxStepS) + 1e-3f);
    CHECK(SteerDir(g)[0] * std::sin(last) + SteerDir(g)[2] * std::cos(last) > 0.99f);  // (still along his heading)
    // A new down: his heading starts again from his first stick (right: he sets off right at once).
    c.Want(Want(false, false, true, kActor));
    REQUIRE(Steers(RunFrame(c, g, t + 16)).size() == 1);  // (the stop)
    AdultHeld(c, g, t + 32);
    t += 32 + 1116;
    c.NoteStick(1.0f, 0.0f, t * 1000);
    REQUIRE(Steers(RunFrame(c, g, t)).size() == 1);
    CHECK(SteerDir(g)[0] == doctest::Approx(1.0f));
}

TEST_CASE("dbno body (rows 44 + 337, patch 0056): no steer without the wrap, a camera, or our live downed Link") {
    {
        // Without patch 0056 the game's stops would cancel it: not asked, noted once.
        Guest g;
        Crawl c;
        c.SetGroundOf(FlatCamera());
        AdultHeld(c, g);
        int lines = Lines(c, "no mover wrap (patch 0056)");  // (held from AdultHeld's last frame on)
        for (std::uint64_t t = 1116; t < 1116 + 16 * 4; t += 16) {
            c.NoteStick(1.0f, 0.0f, t * 1000);
            CHECK(Steers(RunFrame(c, g, t)).empty());
            lines += Lines(c, "no mover wrap (patch 0056)");
        }
        CHECK(lines == 1);
        CHECK(c.SteerWork() == 0);
    }
    {
        // No camera this frame: not moved, noted once a down.
        Guest g;
        Crawl c;
        c.SetGroundOf([](float, float) { return std::optional<Crawl::Ground>(); });
        c.SetSteerWrapped(true);
        AdultHeld(c, g);
        c.TakeNotes();
        int lines = 0;
        for (std::uint64_t t = 1116; t < 1116 + 16 * 4; t += 16) {
            c.NoteStick(1.0f, 0.0f, t * 1000);
            const auto steers = Steers(RunFrame(c, g, t));
            REQUIRE(steers.size() == 1);  // (held still: adult-slide-0130)
            CHECK(steers[0].function == addr::kMoverSet);
            CHECK(steers[0].s0 == 0.0f);
            lines += Lines(c, "no camera or stick this frame: he is not moved");
        }
        CHECK(lines == 1);
    }
    {
        // A new Link (an age change, a reload) while steered: the old work gets no stop.
        Guest g;
        Crawl c;
        c.SetGroundOf(FlatCamera());
        c.SetSteerWrapped(true);
        AdultHeld(c, g);
        c.NoteStick(1.0f, 0.0f, 1116 * 1000);
        REQUIRE(Steers(RunFrame(c, g, 1116)).size() == 1);
        c.Want(Want(true, false, true, kActor2));
        CHECK(Steers(RunFrame(c, g, 1132)).empty());
        CHECK(c.SteerWork() == 0);
        // Up: the game's own again.
        c.Want(Want(false, false, true, kActor2));
        c.NoteStick(1.0f, 0.0f, 1148 * 1000);
        CHECK(Steers(RunFrame(c, g, 1148)).empty());
    }
    {
        // Standing (never downed): nothing, the mover is the game's.
        Guest g;
        Crawl c;
        c.SetGroundOf(FlatCamera());
        c.SetSteerWrapped(true);
        MakeAs(g, "Wait", 1.0f);
        SetWork(g);
        c.Want(Want(false, false, true, kActor));
        c.NoteStick(1.0f, 0.0f, 1000 * 1000);
        CHECK(Steers(RunFrame(c, g, 1000)).empty());
        CHECK_FALSE(c.SkipMove(kWork, 0x7ff000, 1000 * 1000));
    }
}

TEST_CASE("dbno body (rows 44 + 337, patch 0056): a downed child laid down lying (no game crawl) moves along the stick too") {
    Guest g;
    Crawl c;
    c.SetGroundOf(FlatCamera());
    c.SetSteerWrapped(true);
    ChildDown(c, g, true, addr::kDoActionCrawl);
    SetWork(g);
    std::uint64_t t = 1000;
    for (int i = 0; i < 40 * Crawl::kCrawlStartReads; ++i) {
        c.Skip(kBsa, Req(verb::kWait), false);
        for (const Made& m : Steers(RunFrame(c, g, t += 16))) {  // no stick yet: at most held still (adult-slide)
            CHECK(m.function == addr::kMoverSet);
            CHECK(m.s0 == 0.0f);
        }
    }
    REQUIRE(c.LaidDown());
    RunFrame(c, g, t += 16);
    REQUIRE(c.HeldActor() == kActor);
    c.TakeNotes();
    t += 16;
    c.NoteStick(0.0f, 1.0f, t * 1000);
    const auto steers = Steers(RunFrame(c, g, t));
    REQUIRE(steers.size() == 1);
    CHECK(steers[0].function == addr::kMoveTurn);
    CHECK(steers[0].x0 == kWork);
    CHECK(Lines(c, "child Link held lying moves with the stick") == 1);
    // rc17 tour (crawl-44-4): with the mover wrap his own Walk / Wait stay skipped, so the game's Wait never takes
    // slot 0 over the held Crouch (he stood upright in a crouch-walk); the steer above is his move.
    const auto moves = c.Totals().ground_moves;
    CHECK(c.Skip(kBsa, Req(verb::kWait), false));
    CHECK(c.Skip(kBsa, Req(verb::kWalk), false));
    CHECK(c.Totals().ground_moves == moves);
    CHECK(Lines(c, "he moves lying, in the held pose") == 0);
    t += 16;
    c.NoteStick(0.0f, 1.0f, t * 1000);
    CHECK(Steers(RunFrame(c, g, t)).size() == 1);
    SetAnchor(std::nullopt);
}

TEST_CASE("dbno body (rows 44 + 337, crawl-44-4): a held adult's Walk / Wait stay skipped with the mover wrap, let through without it") {
    {
        Guest g;
        Crawl c;
        c.SetGroundOf(FlatCamera());
        c.SetSteerWrapped(true);
        AdultHeld(c, g);
        CHECK(c.Skip(kBsa, Req(verb::kWalk, 2), false));
        CHECK(c.Skip(kBsa, Req(verb::kWait, 2), false));
        CHECK(c.Totals().ground_moves == 0);
        std::uint64_t t = 1116;
        c.NoteStick(1.0f, 0.0f, t * 1000);
        CHECK(Steers(RunFrame(c, g, t)).size() == 1);  // the steer moves him
    }
    {
        Guest g;
        Crawl c;
        AdultHeld(c, g);  // an older Hookshot (no patch 0056): the game's ground verb is his only move
        CHECK_FALSE(c.Skip(kBsa, Req(verb::kWalk, 2), false));
        CHECK(c.Totals().ground_moves == 1);
    }
}

TEST_CASE("dbno body (rows 44 + 337, patch 0056): the game's own crawl is never steered by the mover (0055 turns it)") {
    Guest g;
    Crawl c;
    c.SetGroundOf(FlatCamera());
    c.SetSteerWrapped(true);
    ChildDown(c, g, true, addr::kDoActionCrawl);
    SetWork(g);
    std::uint64_t t = 1000;
    c.Skip(kBsa, Req(verb::kWait), false);
    RunFrame(c, g, t += 16);
    c.Skip(kBsa, Req(verb::kWait), false);
    REQUIRE(Verbs(RunFrame(c, g, t += 16)) == std::vector<std::int32_t>{verb::kCrawl});
    SetAs(g, "CrouchLockOnMove", 1.0f);
    for (int i = 0; i < 5; ++i) {
        t += 16;
        c.NoteStick(1.0f, 0.0f, t * 1000);
        CHECK(Steers(RunFrame(c, g, t)).empty());
    }
    REQUIRE(c.GameCrawl());
    CHECK(c.HeldActor() == 0);
    CHECK(c.SteerWork() == 0);
    SetAnchor(std::nullopt);
}

namespace {
// downed-fp-adult: the camera state component ([[camera+0x270]+0x360]) and its flags word (the camera's +2000).
// crawl-44-8: it is the PlayerCamera actor's (the switcher's AI owner), found on the actor list by name; our Link has
// none there (the owner's rc17f log: our Link's [+0x360] 0x0).
constexpr std::uint64_t kCamera = 0x70000;    // the PlayerCamera
constexpr std::uint64_t kCamera2 = 0x80000;   // the next scene's PlayerCamera
constexpr std::uint64_t kOtherActor = 0x90000;  // another actor on the list, ahead of the camera
constexpr std::uint64_t kManager = 0xa0000;
constexpr std::uint64_t kState = kCamera + 0xe000;
constexpr std::uint64_t kFlags = kState + addr::kStateFlags;
void Name(Guest& g, std::uint64_t actor, const std::string& name) {
    const std::uint64_t text = actor + 0x2000;
    g.Write(actor + addr::kActorNameText, &text, sizeof text);
    g.Write(text, name.c_str(), name.size() + 1);
}
// The actor list: another actor, then `camera` (the list as the game's: head -> node -> node -> head).
void PlaceCamera(Guest& g, std::uint64_t camera = kCamera, const std::string& name = "PlayerCamera") {
    const std::uint64_t manager = kManager, lists = kManager + 0x1000, head = lists + addr::kListHead;
    const std::uint64_t first = kOtherActor + addr::kActorNode, second = camera + addr::kActorNode;
    g.Write(kMain + CoopPuppet::addr::kActorManagerPtr, &manager, sizeof manager);
    g.Write(manager + addr::kManagerLists, &lists, sizeof lists);
    g.Write(head, &first, sizeof first);
    g.Write(first, &second, sizeof second);
    g.Write(first + addr::kNodeOwner, &kOtherActor, sizeof kOtherActor);
    g.Write(second, &head, sizeof head);
    g.Write(second + addr::kNodeOwner, &camera, sizeof camera);
    Name(g, kOtherActor, "Player_Adult");
    Name(g, camera, name);
}
void SetState(Guest& g, std::uint32_t flags, std::uint64_t camera = kCamera, std::uint64_t state = kState) {
    PlaceCamera(g, camera);
    const std::uint64_t parts = camera + 0x1000;
    g.Write(camera + addr::kActorComponents, &parts, sizeof parts);
    g.Write(parts + addr::kComponentState, &state, sizeof state);
    g.Write(state + addr::kStateFlags, &flags, sizeof flags);
    // The camera's switcher node: [[[node+8]+8]+0x1f0] is the camera (c_228.cpp f_71027bf960).
    const std::uint64_t node = camera + 0x3000, a = node + 0x100, b = node + 0x200;
    g.Write(node + 8, &a, sizeof a);
    g.Write(a + 8, &b, sizeof b);
    g.Write(b + 0x1f0, &camera, sizeof camera);
    g.switcher_node = node;
    g.switcher_flags = state + addr::kStateFlags;
    g.game_word = flags;
}
std::uint32_t Flags(Guest& g, std::uint64_t at = kFlags) {
    std::uint32_t f = 0;
    g.Read(at, &f, sizeof f);
    return f;
}
}  // namespace

TEST_CASE("dbno body (downed-fp-adult): a downed adult held lying gets the game's Crawl camera bit, off again when he is not") {
    constexpr std::uint32_t kOther = 0x1001u;  // the game's own bits in the word stay as they are
    Guest g;
    Crawl c;
    MakeAs(g, "Wait", 1.0f);
    SetState(g, kOther);
    c.Want(Want(false, false, true, kActor));
    RunFrame(c, g, 900);
    CHECK(Flags(g) == kOther);  // standing: not touched
    AdultHeld(c, g);
    CHECK(Flags(g) == (kOther | addr::kCrawlCameraBit));
    CHECK(Lines(c, "the game's Crawl camera on (PlayerCamera state flags were 0x00001001)") == 1);
    // cam-shake-0131: held on, the game rebuilds the word every frame (SwitcherFrame) and the switcher's wrap sets the
    // bit again right before its read in EVERY frame (owner-final3: set from the present thread it was seen in some
    // frames only, and the camera shook). The present thread writes nothing.
    SetAs(g, "DamageLStandStartPose", 0.0f);
    RunFrame(c, g, 1116);
    const std::uint64_t sets = c.Totals().crawl_camera_set;
    for (std::uint64_t f = 0; f < 3; ++f) {
        g.Write(kFlags, &kOther, sizeof kOther);  // (the game's rebuild, also in the middle of the module's step)
        RunFrame(c, g, 1132 + 16 * f);
        CHECK(Flags(g) == (kOther | addr::kCrawlCameraBit));  // at the switcher's read
    }
    RunFrame(c, g, 1180);
    CHECK(c.Totals().crawl_camera_set >= sets + 3);
    CHECK(c.CameraWant() == kFlags);
    // In an event: off (the event's own camera). After it, on again in the frame the pose is held again (the event
    // ended the crawl: it is asked again first), never before it.
    c.Want(Want(true, true, true, kActor));
    RunFrame(c, g, 1164);
    CHECK(Flags(g) == kOther);
    CHECK(c.HeldActor() == 0);
    c.Want(Want(true, false, true, kActor));
    std::uint64_t t = 1164;
    for (int i = 0; i < 40 && c.HeldActor() != kActor; ++i) {
        c.Skip(kBsa, Req(verb::kWait, 2), false);
        RunFrame(c, g, t += 16);
        CHECK(Flags(g) == (c.HeldActor() == kActor ? (kOther | addr::kCrawlCameraBit) : kOther));
    }
    REQUIRE(c.HeldActor() == kActor);
    CHECK(Flags(g) == (kOther | addr::kCrawlCameraBit));
    // Revived: off in the first frame up, and stays off while he gets up.
    c.Want(Want(false, false, true, kActor));
    RunFrame(c, g, t += 16);
    CHECK(Flags(g) == kOther);
    CHECK(Lines(c, "the game's Crawl camera off again") >= 1);
    RunFrame(c, g, t += 16);
    CHECK(Flags(g) == kOther);
}

TEST_CASE("dbno body (crawl-44-6): a Crawl camera bit that cannot be set is named in the log once a down") {
    // rc17d: no 'Crawl camera on' line in a whole adult down. The bit is not set, nothing is written, and the log
    // names the failing step once (not every frame).
    {
        // No PlayerCamera on the actor list (only another actor).
        Guest g;
        Crawl c;
        PlaceCamera(g, kCamera, "PlayerCameraX");  // a name that only starts like it is not it
        MakeAs(g, "Wait", 1.0f);
        AdultHeld(c, g);
        SetAs(g, "DamageLStandStartPose", 0.0f);
        std::uint64_t t = 1116;
        for (int i = 0; i < 2 * addr::kCameraFindFrames + 2; ++i) {
            RunFrame(c, g, t += 16);
        }
        CHECK(Lines(c, "the Crawl camera bit NOT set (no PlayerCamera on the actor list") == 1);
        CHECK(Lines(c, "the game's Crawl camera on") == 0);
        CHECK(c.Totals().crawl_camera == 0);
        // It appears later (the scene's camera made after our Link): found at the next look-up, then on.
        SetState(g, 0u);
        for (int i = 0; i < addr::kCameraFindFrames + 2; ++i) {
            RunFrame(c, g, t += 16);
        }
        CHECK(Flags(g) == addr::kCrawlCameraBit);
        CHECK(Lines(c, "the game's Crawl camera on (PlayerCamera state flags were 0x00000000)") == 1);
    }
    {
        // The PlayerCamera without its state component.
        Guest g;
        Crawl c;
        PlaceCamera(g);
        MakeAs(g, "Wait", 1.0f);
        AdultHeld(c, g);
        SetAs(g, "DamageLStandStartPose", 0.0f);
        RunFrame(c, g, 1116);
        RunFrame(c, g, 1132);
        CHECK(Lines(c, "the Crawl camera bit NOT set (no component table") == 1);
        CHECK(c.Totals().crawl_camera == 0);
    }
}

TEST_CASE("dbno body (crawl-44-8): the Crawl camera bit goes on the PlayerCamera's state component, never on our Link") {
    // rc17f: our Link's [[actor+0x270]+0x360] is 0: the switcher's owner is the PlayerCamera. Even a Link that had a
    // word there would be left alone.
    constexpr std::uint32_t kOther = 0x1001u;
    Guest g;
    Crawl c;
    MakeAs(g, "Wait", 1.0f);
    std::uint64_t parts = 0;
    g.Read(kActor + addr::kActorComponents, &parts, sizeof parts);
    REQUIRE(parts != 0);
    const std::uint64_t link_state = kActor + 0xe000;
    g.Write(parts + addr::kComponentState, &link_state, sizeof link_state);
    g.Write(link_state + addr::kStateFlags, &kOther, sizeof kOther);
    SetState(g, kOther);
    AdultHeld(c, g);
    CHECK(Flags(g) == (kOther | addr::kCrawlCameraBit));
    CHECK(Flags(g, link_state + addr::kStateFlags) == kOther);
    c.Want(Want(false, false, true, kActor));
    RunFrame(c, g, 2000);
    CHECK(Flags(g) == kOther);
    CHECK(Flags(g, link_state + addr::kStateFlags) == kOther);
}

namespace {
// crawl-cam-child: a downed child whose Crawl is taken and whose game's crawl runs in slot 0 (as issue 337 part 2).
std::uint64_t ChildCrawling(Crawl& c, Guest& g, std::uint64_t t = 1000) {
    ChildDown(c, g, true, addr::kDoActionCrawl);
    c.Skip(kBsa, Req(verb::kWait), false);
    RunFrame(c, g, t += 16);
    c.Skip(kBsa, Req(verb::kWait), false);
    REQUIRE(Verbs(RunFrame(c, g, t += 16)) == std::vector<std::int32_t>{verb::kCrawl});
    SetAs(g, "CrouchLockOnMove", 1.0f);
    RunFrame(c, g, t += 16);
    REQUIRE(c.GameCrawl());
    return t;
}
Crawl::Wanted Spectating(bool adult) {
    Crawl::Wanted w = Want(true, false, adult, kActor);
    w.spectating = true;
    return w;
}
}  // namespace

TEST_CASE("dbno body (crawl-cam-child): a downed child gets the game's low Crawl camera while crawling and laid down, off when up") {
    // rc17 / 0.12.0 (owner): a downed child got no low crawl view; the game's own crawl in open ground does not set
    // bit 20 on the PlayerCamera (b6788cbcf left the child alone). On the base this word stays 0x10 all down long.
    constexpr std::uint32_t kOther = 0x10u;
    Guest g;
    Crawl c;
    SetState(g, kOther);
    MakeAs(g, "Wait", 1.0f);
    c.Want(Want(false, false, false, kActor));
    RunFrame(c, g, 900);
    CHECK(Flags(g) == kOther);  // up: not touched
    std::uint64_t t = ChildCrawling(c, g);
    CHECK(Flags(g) == (kOther | addr::kCrawlCameraBit));
    CHECK(Lines(c, "our downed child Link: the game's Crawl camera on (PlayerCamera state flags were 0x00000010)") == 1);
    // The game's crawl ends by itself (room to stand): laid down in kChildLyingPose, still the low view.
    SetAs(g, "CrouchLockOnMoveEnd", 1.0f);
    for (int i = 0; i < Crawl::kEndStallReads + 3; ++i) {
        RunFrame(c, g, t += 16);
        REQUIRE(Flags(g) == (kOther | addr::kCrawlCameraBit));
    }
    REQUIRE(c.LaidDown());
    RunFrame(c, g, t += 16);
    CHECK(Flags(g) == (kOther | addr::kCrawlCameraBit));
    // Revived: off in the first frame up.
    c.Want(Want(false, false, false, kActor));
    RunFrame(c, g, t += 16);
    CHECK(Flags(g) == kOther);
    CHECK(Lines(c, "our downed child Link: the game's Crawl camera off again") == 1);
    RunFrame(c, g, t += 16);
    CHECK(Flags(g) == kOther);
    SetAnchor(std::nullopt);
}

TEST_CASE("dbno body (crawl-cam-child): carried (lifted), spectating or reloaded, the Crawl camera is off for both ages") {
    constexpr std::uint32_t kOther = 0x10u;
    {
        // Lifted by another player (row 317: carried = event): off; landed and crawling again: on again.
        Guest g;
        Crawl c;
        SetState(g, kOther);
        std::uint64_t t = ChildCrawling(c, g);
        REQUIRE(Flags(g) == (kOther | addr::kCrawlCameraBit));
        c.Want(Want(true, true, false, kActor));
        RunFrame(c, g, t += 16);
        CHECK(Flags(g) == kOther);
        SetAnchor(std::nullopt);
    }
    {
        // Bled out, spectating (a child): off, though lying stays on.
        Guest g;
        Crawl c;
        SetState(g, kOther);
        std::uint64_t t = ChildCrawling(c, g);
        REQUIRE(Flags(g) == (kOther | addr::kCrawlCameraBit));
        c.Want(Spectating(false));
        for (int i = 0; i < 5; ++i) {
            RunFrame(c, g, t += 16);
            REQUIRE(Flags(g) == kOther);
        }
        SetAnchor(std::nullopt);
    }
    {
        // Bled out, spectating (an adult held lying): off too.
        Guest g;
        Crawl c;
        MakeAs(g, "Wait", 1.0f);
        SetState(g, kOther);
        AdultHeld(c, g);
        REQUIRE(Flags(g) == (kOther | addr::kCrawlCameraBit));
        c.Want(Spectating(true));
        RunFrame(c, g, 1200);
        CHECK(Flags(g) == kOther);
    }
    {
        // A reload while the child is down: the new Link is up; the old camera's word is not written.
        Guest g;
        Crawl c;
        SetState(g, kOther);
        std::uint64_t t = ChildCrawling(c, g);
        REQUIRE(Flags(g) == (kOther | addr::kCrawlCameraBit));
        MakeAs(g, "Wait", 1.0f, kActor2);
        SetState(g, kOther, kCamera2, kCamera2 + 0xe000);
        c.Want(Want(false, false, false, kActor2));
        RunFrame(c, g, t += 16);
        CHECK(Flags(g) == (kOther | addr::kCrawlCameraBit));
        CHECK(Flags(g, kCamera2 + 0xe000 + addr::kStateFlags) == kOther);
        SetAnchor(std::nullopt);
    }
}

TEST_CASE("dbno body (crawl-cam-child): a Crawl view the game already had on (a crawlspace) is left on when he gets up") {
    constexpr std::uint32_t kGame = 0x10u | addr::kCrawlCameraBit;
    Guest g;
    Crawl c;
    SetState(g, kGame);
    std::uint64_t t = ChildCrawling(c, g);
    CHECK(Flags(g) == kGame);
    CHECK(Lines(c, "(already on: the game's own, left on after)") == 1);
    c.Want(Want(false, false, false, kActor));
    RunFrame(c, g, t += 16);
    CHECK(Flags(g) == kGame);  // not ours: the game turns it off itself
    SetAnchor(std::nullopt);
}

TEST_CASE("dbno body (downed-fp-adult): the Crawl camera bit is never written on a Link that is no longer ours, nor on a rider") {
    constexpr std::uint32_t kOther = 0x10u;
    {
        // A reload / a scene's re-entry: another Link. The old one's word is left alone (it may be freed).
        Guest g;
        Crawl c;
        MakeAs(g, "Wait", 1.0f);
        SetState(g, kOther);
        AdultHeld(c, g);
        REQUIRE(Flags(g) == (kOther | addr::kCrawlCameraBit));
        MakeAs(g, "Wait", 1.0f, kActor2);
        SetState(g, kOther, kCamera2, kCamera2 + 0xe000);  // (a scene's re-entry: a new camera too)
        c.Want(Want(false, false, true, kActor2));
        RunFrame(c, g, 1200);
        CHECK(Flags(g) == (kOther | addr::kCrawlCameraBit));            // not written after it went
        CHECK(Flags(g, kCamera2 + 0xe000 + addr::kStateFlags) == kOther);  // the new Link is up: not set
    }
    {
        // A downed adult on a horse: no pose, no camera bit.
        Guest g;
        Crawl c;
        MakeAs(g, "HorseRideOn", 1.0f);
        SetState(g, kOther);
        c.Want(Want(true, false, true, kActor));
        std::uint64_t t = 1000;
        for (int i = 0; i < 20; ++i) {
            RunFrame(c, g, t += 16);
            REQUIRE(Flags(g) == kOther);
        }
    }
}

// Row 329 ("revived, stuck in place") + player-ideas item 3: after up, our Link's main action is read where the
// game keeps it (the BSA's action verbs, bn::addr::ActionVerbAt); our Crawl still there is cleared by the game's own
// stand-up, bounded; the holds of the down are checked once.
namespace {
// Our Link's action verb on the slot the tests learn (Req(..., 2)), as the game keeps it.
void SetMainVerb(Guest& g, std::int32_t v) { g.Write(bn::addr::ActionVerbAt(kBsa, 2), &v, sizeof v); }

// Frames after up until a request is made (or `frames` run): the frame's verbs, the frame count.
std::pair<std::vector<std::int32_t>, int> UpUntilAsked(Crawl& c, Guest& g, std::uint64_t& ms, int frames,
                                                       std::uint64_t result = bn::addr::kActionTaken,
                                                       bool game_wait_each_frame = false) {
    for (int i = 1; i <= frames; ++i) {
        if (game_wait_each_frame) {
            c.Skip(kBsa, Req(verb::kWait, 2), false);  // the game's own scheduler asks Wait every frame
        }
        const auto v = Verbs(RunFrame(c, g, ms += 16, result));
        if (!v.empty()) {
            return {v, i};
        }
    }
    return {{}, frames};
}

bool Said(Crawl& c, const char* text) {
    bool said = false;
    for (const auto& n : c.TakeNotes()) {
        said = said || n.find(text) != std::string::npos;
    }
    return said;
}
}  // namespace

TEST_CASE("dbno body (row 329): up in a frame the game's own request ran, our Crawl still his action: Wait asked") {
    // v0.12.0 / integrate-0121 before: the game's own request on the slot at the up was taken to stand him up, and
    // nothing read whether it did: with our Crawl (234) still his main action he stayed where he lay.
    Guest g;
    Crawl c;
    Crawling(c, g);
    SetMainVerb(g, verb::kCrawl);  // the BSA keeps our Crawl (the game's own Wait did not replace it)
    c.Want(Want(false));
    CHECK(c.UpWatching());
    CHECK_FALSE(c.Skip(kBsa, Req(verb::kWait, 2), false));  // up: the game's own runs, it takes the slot
    std::uint64_t ms = 6000;
    CHECK(Verbs(RunFrame(c, g, ms, Crawl::kSlotBusy)).empty());  // (as before: none of ours on top that frame)
    // The game asks its Wait every frame, and the BSA keeps refusing it (our Crawl stays).
    const auto [asked, frames] = UpUntilAsked(c, g, ms, Crawl::kUpSettleReads + 10, bn::addr::kActionTaken, true);
    CHECK(asked == std::vector<std::int32_t>{verb::kWait});
    CHECK(frames <= Crawl::kUpSettleReads + 2);  // the settle frames, then one frame for the slot (Skip cleared it)
    CHECK(c.Totals().up_leftovers == 1);
    CHECK(Said(c, "still our Crawl (234), left from the down"));
    SetMainVerb(g, verb::kWait);  // taken: his action is the game's Wait now
    UpUntilAsked(c, g, ms, Crawl::kUpFixEveryReads + 2);
    CHECK_FALSE(c.UpWatching());
    CHECK(c.Totals().up_leftovers == 1);
    CHECK(Said(c, "the Crawl left from the down is cleared"));
    CHECK_FALSE(c.Skip(kBsa, Req(verb::kWait, 2), false));  // the game's own again
}

TEST_CASE("dbno body (row 329): up with his action already out of our Crawl: nothing asked, the watch ends") {
    Guest g;
    Crawl c;
    Crawling(c, g);
    SetMainVerb(g, verb::kWait);
    c.Want(Want(false));
    std::uint64_t ms = 6000;
    const auto first = Verbs(RunFrame(c, g, ms));
    CHECK(first == std::vector<std::int32_t>{verb::kWait});  // the up's own Wait, as before
    const auto [asked, frames] = UpUntilAsked(c, g, ms, Crawl::kUpWatchReads + 5);
    CHECK(asked.empty());
    CHECK_FALSE(c.UpWatching());
    CHECK(c.Totals().up_leftovers == 0);
}

TEST_CASE("dbno body (row 329): an adult whose stand-up is refused: LDamageStandUp asked again, at most kUpFixes") {
    Guest g;
    MakeAs(g, "Wait", 1.0f);
    Crawl c;
    c.Want(Want(false, false, true, kActor));
    c.Skip(kBsa, Req(verb::kWait, 2), false);
    c.Want(Want(true, false, true, kActor));
    RunFrame(c, g, 984);
    c.Skip(kBsa, Req(verb::kWait, 2), false);
    RunFrame(c, g, 1000);
    RunFrame(c, g, 1100);
    SetMainVerb(g, verb::kCrawl);
    c.Want(Want(false, false, true, kActor));
    std::uint64_t ms = 2000;
    CHECK(Verbs(RunFrame(c, g, ms, 2)) == std::vector<std::int32_t>{verb::kLDamageStandUp});  // refused (2)
    SetAs(g, "DamageLStand", 0.0f);  // the game kept the held pose (the release plays are done)
    std::vector<std::int32_t> all;
    for (int i = 0; i < Crawl::kUpWatchReads + 10; ++i) {
        const auto v = Verbs(RunFrame(c, g, ms += 16, 2));
        all.insert(all.end(), v.begin(), v.end());
    }
    CHECK(all == std::vector<std::int32_t>(Crawl::kUpFixes, verb::kLDamageStandUp));
    CHECK(c.Totals().up_leftovers == static_cast<std::uint64_t>(Crawl::kUpFixes));
    CHECK_FALSE(c.UpWatching());
    CHECK(Said(c, "left to the game"));
}

TEST_CASE("dbno body (row 329): a child whose game crawl ran at the up is left to the game's crawl") {
    Guest g;
    MakeAs(g, "Wait", 1.0f);
    Crawl c;
    c.Want(Want(false, false, false, kActor));
    c.Skip(kBsa, Req(verb::kWait, 2), false);
    c.Want(Want(true, false, false, kActor));
    RunFrame(c, g, 984);
    c.Skip(kBsa, Req(verb::kWait, 2), false);
    REQUIRE(Verbs(RunFrame(c, g, 1000)) == std::vector<std::int32_t>{verb::kCrawl});
    SetAs(g, std::string(kCrawlMove), 1.0f);
    RunFrame(c, g, 1100);
    REQUIRE(c.GameCrawl());
    SetMainVerb(g, verb::kCrawl);  // in a crawlspace: the game's crawl, its own get-up where he fits
    c.Want(Want(false, false, false, kActor));
    CHECK_FALSE(c.Skip(kBsa, Req(verb::kWait, 2), false));
    std::uint64_t ms = 4000;
    RunFrame(c, g, ms);
    const auto [asked, frames] = UpUntilAsked(c, g, ms, Crawl::kUpWatchReads + 5);
    CHECK(asked.empty());
    CHECK(c.Totals().up_leftovers == 0);
    CHECK_FALSE(c.UpWatching());
}

TEST_CASE("dbno body (row 329): the watch ends when he is down again or another Link takes his place") {
    Guest g;
    Crawl c;
    Crawling(c, g);
    SetMainVerb(g, verb::kCrawl);
    c.Want(Want(false));
    CHECK(c.UpWatching());
    c.Want(Want(true));
    CHECK_FALSE(c.UpWatching());
    Crawl d;
    Crawling(d, g);
    d.Want(Want(false));
    REQUIRE(d.UpWatching());
    Crawl::Wanted other = Want(false);
    other.bsa = 0x1100;  // a reload's new Link
    d.Want(other);
    CHECK_FALSE(d.UpWatching());
}

TEST_CASE("dbno body (row 329): a frame with no component read at the up does not forget our keys") {
    // Player-ideas item 3 ("impossible to hurt after the revive"): our key went with a component read as 0 for one
    // frame, so the next frame's read never took it out: the revived Link stayed invincible and unseen.
    Guest g;
    Crawl c;
    g_lists = {};
    c.Want(Want(true));
    RunFrame(c, g, 1000);
    REQUIRE(g_lists.Holds(kLife, addr::kOurKey));
    REQUIRE(g_lists.Holds(kEmitter + addr::kEmitterKeys, addr::kOurKey));
    Crawl::Wanted unread = Want(false);
    unread.life = 0;
    unread.emitter = 0;
    c.Want(unread);
    RunFrame(c, g, 1100);
    c.Want(Want(false));  // read again: the same components
    RunFrame(c, g, 1200);
    CHECK_FALSE(g_lists.Holds(kLife, addr::kOurKey));
    CHECK_FALSE(g_lists.Holds(kEmitter + addr::kEmitterKeys, addr::kOurKey));
}

TEST_CASE("dbno body (cam-shake-0131): without patch 0064's wrap no Crawl camera is asked and nothing is written, another camera's switcher is left as it is") {
    constexpr std::uint32_t kOther = 0x1001u;
    {
        Guest g;
        Crawl c;
        MakeAs(g, "Wait", 1.0f);
        SetState(g, kOther);
        g.camera_wrapped = false;  // an older hookshot.exe
        AdultHeld(c, g);
        CHECK(Flags(g) == kOther);
        CHECK(c.CameraWant() == 0);
        CHECK(c.Totals().crawl_camera == 0);
        CHECK(Lines(c, "no Crawl camera: the camera switcher is not wrapped in this hookshot.exe (patch 0064)") == 1);
    }
    {
        Guest g;
        Crawl c;
        MakeAs(g, "Wait", 1.0f);
        SetState(g, kOther);
        AdultHeld(c, g);
        REQUIRE(c.CameraWant() == kFlags);
        // Another camera actor's switcher node (its own state word): not touched, not counted.
        constexpr std::uint64_t kOtherCam = 0xc0000, kOtherState = kOtherCam + 0xe000;
        const std::uint64_t node = kOtherCam + 0x3000, a = node + 0x100, b = node + 0x200, parts = kOtherCam + 0x1000;
        g.Write(node + 8, &a, sizeof a);
        g.Write(a + 8, &b, sizeof b);
        g.Write(b + 0x1f0, &kOtherCam, sizeof kOtherCam);
        g.Write(kOtherCam + addr::kActorComponents, &parts, sizeof parts);
        g.Write(parts + addr::kComponentState, &kOtherState, sizeof kOtherState);
        g.Write(kOtherState + addr::kStateFlags, &kOther, sizeof kOther);
        const std::uint64_t sets = c.Totals().crawl_camera_set;
        CHECK_FALSE(c.SwitcherCamera(g, node));
        CHECK(Flags(g, kOtherState + addr::kStateFlags) == kOther);
        CHECK_FALSE(c.SwitcherCamera(g, 0));
        // Ours: set, and counted when the game had it off.
        g.Write(kFlags, &kOther, sizeof kOther);
        CHECK(c.SwitcherCamera(g, g.switcher_node));
        CHECK(Flags(g) == (kOther | addr::kCrawlCameraBit));
        RunFrame(c, g, 5000);
        CHECK(c.Totals().crawl_camera_set > sets);
    }
}

// --- design-trial-seats-0145 S2: a split-screen seat's downed body, beside our Link ---

namespace {
constexpr std::uint64_t kSeatActor = 0x70000;
constexpr std::uint64_t kSeatLife = 0x7a000;
constexpr std::uint64_t kSeatEmitter = 0x7b000;
Crawl::SeatBody SeatBodyOf(bool lying, bool adult) {
    return Crawl::SeatBody{1, 2, kSeatActor, kSeatLife, kSeatEmitter, adult, lying};
}
}  // namespace

TEST_CASE("dbno body (trial seats S2): a downed adult seat lies in the held pose, shielded and unseen, up: the stand-up, keys out") {
    Guest g;
    Crawl c;
    g_lists = {};
    MakeAs(g, "Wait", 1.0f, kSeatActor);
    MakeAs(g, "Wait", 1.0f);   // (our Link: up, never touched)
    c.Want(Want(false, false, true, kActor));
    c.WantSeats({SeatBodyOf(true, true)});
    const auto down = RunFrame(c, g, 1000);
    CHECK(g_lists.no_reaction.count({kSeatLife, addr::kOurKey}) == 1);
    CHECK(g_lists.emitter_off.count({kSeatEmitter + addr::kEmitterKeys, addr::kOurKey}) == 1);
    CHECK_FALSE(g_lists.Holds(kLife, addr::kOurKey));   // (our Link is up)
    const auto plays = Plays(down);
    REQUIRE(plays.size() == 1);
    CHECK(plays[0].as == std::string(kLyingPose));
    CHECK(plays[0].rate == kHeldRate);
    CHECK(Verbs(down).empty());   // (no crawl, no verb of any kind)
    CHECK(c.SeatHeldActor(1) == kSeatActor);
    CHECK(c.HeldActor() == 0);    // (our Link's hold is not the seat's)
    // The game's own slot-0 plays on that seat are skipped; its held pose, other slots and other actors are not.
    const std::uint64_t controller = ReadAsController(g, kSeatActor);
    REQUIRE(controller != 0);
    CHECK(c.SkipSlotPlay(controller, 0, "Wait"));
    CHECK_FALSE(c.SkipSlotPlay(controller, 0, kLyingPose));
    CHECK_FALSE(c.SkipSlotPlay(controller, 1, "Wait"));
    CHECK_FALSE(c.SkipSlotPlay(ReadAsController(g, kActor), 0, "Wait"));
    CHECK(c.SkipPlay(kSeatActor, 0, "Wait"));
    CHECK_FALSE(c.SkipPlay(kActor, 0, "Wait"));
    CHECK(c.Totals().seat_plays_skipped == 2);
    CHECK(RunFrame(c, g, 1100).empty());   // (held: nothing again)
    CHECK(c.Totals().crawl_camera == 0);    // (no camera bit for a seat)
    CHECK(c.SeatsHeld());

    c.WantSeats({SeatBodyOf(false, true)});
    const auto up = RunFrame(c, g, 2000);
    CHECK_FALSE(g_lists.Holds(kSeatLife, addr::kOurKey));
    CHECK_FALSE(g_lists.Holds(kSeatEmitter + addr::kEmitterKeys, addr::kOurKey));
    const auto ups = Plays(up);
    REQUIRE(ups.size() == 1);
    CHECK(ups[0].as == std::string(kStandUpPose));
    CHECK(ups[0].rate == kPlayRate);
    CHECK(c.SeatHeldActor(1) == 0);
    CHECK_FALSE(c.SkipSlotPlay(controller, 0, "Wait"));
    CHECK(RunFrame(c, g, 2100).empty());
    CHECK(c.SeatsHeld());          // (the stand-up still on slot 0: posed)
    SetAs(g, "Wait", 1.0f, kSeatActor);   // (the game's next play once it stood)
    CHECK(RunFrame(c, g, 2200).empty());
    CHECK_FALSE(c.SeatsHeld());   // (all let go: the seats' frame may end the list after a run)
}

TEST_CASE("dbno body (A278): an adult seat's up with the game's own play at our rate 0 on its slot: the stand-up at rate 1") {
    Guest g;
    Crawl c;
    g_lists = {};
    MakeAs(g, "Wait", 1.0f, kSeatActor);
    c.WantSeats({SeatBodyOf(true, true)});
    REQUIRE(Plays(RunFrame(c, g, 1000)).size() == 1);
    c.WantSeats({SeatBodyOf(false, true)});
    SetAs(g, "DamageS", 0.0f, kSeatActor);
    const auto ups = Plays(RunFrame(c, g, 2000));
    REQUIRE(ups.size() == 1);
    CHECK(ups[0].as == std::string(kStandUpPose));
    CHECK(ups[0].rate == kPlayRate);
    SetAs(g, "Wait", 1.0f, kSeatActor);
    CHECK(RunFrame(c, g, 2100).empty());
    CHECK_FALSE(c.SeatsHeld());
}

TEST_CASE("dbno body (trial seats S2): a downed child seat lies in the game's Crouch, again when the game plays another, gone: nothing") {
    Guest g;
    Crawl c;
    g_lists = {};
    MakeAs(g, "Wait", 1.0f, kSeatActor);
    c.WantSeats({SeatBodyOf(true, false)});
    const auto down = Plays(RunFrame(c, g, 1000));
    REQUIRE(down.size() == 1);
    CHECK(down[0].as == std::string(kChildLyingPose));
    CHECK(down[0].rate == kPlayRate);
    const std::uint64_t controller = ReadAsController(g, kSeatActor);
    CHECK_FALSE(c.SkipSlotPlay(controller, 0, kChildLyingPose));
    CHECK(c.SkipSlotPlay(controller, 0, "Walk"));
    CHECK(Plays(RunFrame(c, g, 1100)).empty());
    SetAs(g, "Walk", 1.0f, kSeatActor);   // (a play that got past the skip)
    const auto again = Plays(RunFrame(c, g, 1200));
    REQUIRE(again.size() == 1);
    CHECK(again[0].as == std::string(kChildLyingPose));
    c.WantSeats({});   // (it left play: its Player and its components are gone)
    CHECK(RunFrame(c, g, 1300).empty());
    CHECK(c.SeatHeldActor(1) == 0);
    CHECK_FALSE(c.SkipSlotPlay(controller, 0, "Walk"));
}

TEST_CASE("dbno body (trial seats S2): seats up, or none: nothing is called") {
    Guest g;
    Crawl c;
    g_lists = {};
    MakeAs(g, "Wait", 1.0f, kSeatActor);
    c.WantSeats({SeatBodyOf(false, true)});
    CHECK(RunFrame(c, g, 1000).empty());
    c.WantSeats({});
    CHECK(RunFrame(c, g, 1100).empty());
    CHECK(c.SeatHeldActor(1) == 0);
}

namespace {
// A camera turned to `view` (yaw) on the ground: the stick right of its ahead is a smaller yaw, as in the game.
Crawl::Ground SeenFrom(float view, float x, float y) {
    const float yaw = std::remainder(view - std::atan2(x, y), 360 * kDeg);
    return {yaw, std::hypot(x, y), view};
}
std::vector<std::string> SpinLines(Crawl& c) {
    std::vector<std::string> out;
    for (const auto& line : c.TakeNotes()) {
        if (line.find("degrees in one push of the stick") != std::string::npos) {
            out.push_back(line);
        }
    }
    return out;
}
}  // namespace

TEST_CASE("dbno body (issue 620): the turn of one push is summed, his and the camera's, and starts again with the next") {
    Crawl::Push push;
    std::uint64_t us = 1'000'000;
    const auto step = [&](float heading, const Crawl::Ground& ground, std::uint64_t dt = 16'000, std::uint32_t id = 0) {
        push.Frame(ground, us += dt, id);
        return push.Turned(heading, ground);
    };
    // The camera turns with him, 10 degrees a step: past once round, both sums say so (the angles alone are the first).
    float yaw = 0;
    int steps = 0;
    while (!step(yaw, SeenFrom(yaw, 1, 0)) && steps < 100) {
        ++steps;
        yaw = std::remainder(yaw - 10 * kDeg, 360 * kDeg);
    }
    CHECK(steps == 37);
    CHECK(push.turned == doctest::Approx(-370 * kDeg));
    CHECK(push.view_turned == doctest::Approx(-370 * kDeg));
    CHECK(push.stick_start == doctest::Approx(90 * kDeg));
    CHECK(push.stick == doctest::Approx(90 * kDeg));
    CHECK_FALSE(step(yaw, SeenFrom(yaw, 1, 0)));  // once a push
    // A new push starts at nothing.
    push.End();
    CHECK_FALSE(step(yaw, SeenFrom(yaw, -1, 0)));
    CHECK(push.turned == 0.0f);
    CHECK(push.view_turned == 0.0f);
    CHECK(push.stick_start == doctest::Approx(-90 * kDeg));
    // Left and right by turns: he never goes round, however long the push.
    push.End();
    for (int i = 0; i < 200; ++i) {
        CHECK_FALSE(step((i % 20 < 10 ? i % 10 : 10 - i % 10) * 10 * kDeg, SeenFrom(0, 1, 0)));
    }
    CHECK(push.view_turned == 0.0f);
    // Frames left out are the same push up to kPushGapUs; past it, or with the stick let go meanwhile, a new one.
    push.End();
    step(0, SeenFrom(0, 1, 0));
    step(-10 * kDeg, SeenFrom(0, 1, 0), Crawl::kPushGapUs);
    CHECK(push.turned == doctest::Approx(-10 * kDeg));
    step(-20 * kDeg, SeenFrom(0, 1, 0), Crawl::kPushGapUs + 1);
    CHECK(push.turned == 0.0f);
    step(-30 * kDeg, SeenFrom(0, 1, 0));
    CHECK(push.turned == doctest::Approx(-10 * kDeg));
    step(-40 * kDeg, SeenFrom(0, 1, 0), 16'000, 1);
    CHECK(push.turned == 0.0f);
}

TEST_CASE("dbno body (issue 620): a downed adult who goes round in one push of the stick is noted once a push") {
    Guest g;
    Crawl c;
    float view = 0;
    c.SetGroundOf([&view](float x, float y) -> std::optional<Crawl::Ground> { return SeenFrom(view, x, y); });
    c.SetSteerWrapped(true);
    SetState(g, 0x10u);  // (with the low crawl view too: only child Link's push keeps its view)
    AdultHeld(c, g);
    std::uint64_t t = 1116;
    bool follows = false;
    const auto push = [&](float x, float y, int frames) {
        for (int i = 0; i < frames; ++i) {
            c.NoteStick(x, y, t * 1000);
            RunFrame(c, g, t);
            t += 16;
            if (follows) {
                view = AxisYaw(SteerDir(g));
            }
        }
    };
    // The camera stands still: right for 6 s turns him 90 degrees, no line.
    push(0, 1, 1);
    push(1, 0, 375);
    CHECK(SpinLines(c).empty());
    // It turns with him: not a word before he is once round (3 s), then one line, however long the push.
    push(0, 0, 1);
    follows = true;
    push(1, 0, 180);
    CHECK(SpinLines(c).empty());
    push(1, 0, 375);
    const auto lines = SpinLines(c);
    REQUIRE(lines.size() == 1);
    INFO(lines[0]);
    CHECK(lines[0].find("our downed adult Link turned -36") != std::string::npos);
    CHECK(lines[0].find("the camera turned -") != std::string::npos);
    CHECK(lines[0].find("(right positive): 90 at the start, 90 now") != std::string::npos);
    // Short pushes, let go between them: each starts again, so they never add up. A long one after them has its line.
    c.Want(Want(false, false, true, kActor));
    RunFrame(c, g, t);
    const std::uint64_t base = t;
    AdultHeld(c, g, base);
    t = base + 1116;
    for (int i = 0; i < 5; ++i) {
        push(1, 0, 100);
        push(0, 0, 1);
    }
    CHECK(SpinLines(c).empty());
    push(1, 0, 375);
    CHECK(SpinLines(c).size() == 1);
}

TEST_CASE("dbno body (issue 620): a downed child whose crawl goes round in one push of the stick is noted once a push") {
    Guest g;
    Crawl c;
    ChildDown(c, g, true, addr::kDoActionCrawl);
    std::uint64_t t = 1000;
    c.Skip(kBsa, Req(verb::kWait), false);
    RunFrame(c, g, t += 16);
    c.Skip(kBsa, Req(verb::kWait), false);
    REQUIRE(Verbs(RunFrame(c, g, t += 16)) == std::vector<std::int32_t>{verb::kCrawl});
    SetAs(g, "CrouchLockOnMove", 1.0f);
    RunFrame(c, g, t += 16);
    REQUIRE(c.TurnActor() == kActor);
    std::array<float, 3> axis{0, 0, 1};
    std::uint64_t us = 2'000'000;
    const auto push = [&](bool follows, float x, float y, int frames) {
        for (int i = 0; i < frames; ++i) {
            const auto turned = c.TurnAxis(kActor, Crawl::kCrawlMoveState, axis,
                                           SeenFrom(follows ? AxisYaw(axis) : 0.0f, x, y), us += 16'000);
            axis = turned.value_or(axis);
        }
    };
    push(false, 1, 0, 375);  // the camera stands still
    push(true, 0, 0, 1);
    push(true, 0, -1, 375);  // it turns with him, stick back: he backs up along his line
    push(true, 0, 0, 1);
    CHECK(SpinLines(c).empty());
    push(true, 1, 0, 375);
    const auto lines = SpinLines(c);
    REQUIRE(lines.size() == 1);
    CHECK(lines[0].find("our downed child Link turned -36") != std::string::npos);
    // The next push in the same down has its own line, also when his crawl is held up for a moment every second (a wall,
    // a friend beside him: another state of the crawl, or no camera).
    push(true, 0, 0, 1);
    for (int i = 0; i < 6; ++i) {
        push(true, 1, 0, 60);
        const Crawl::Ground right = SeenFrom(AxisYaw(axis), 1, 0);
        CHECK_FALSE(c.TurnAxis(kActor, i % 2 == 0 ? 3 : Crawl::kCrawlMoveState, axis,
                               i % 2 == 0 ? std::optional(right) : std::nullopt, us += 16'000));
    }
    CHECK(SpinLines(c).size() == 1);
    // Forward first, then right in the same push: one line.
    push(true, 0, 0, 1);
    push(true, 0, 1, 300);
    CHECK(SpinLines(c).empty());
    push(true, 1, 0, 300);
    CHECK(SpinLines(c).size() == 1);
    SetAnchor(std::nullopt);
}

namespace {
// Child Link in the game's crawl with the low view on, and a camera that turns with him (`lag_s` behind: 0 at once).
struct ChildSteer {
    Guest g;
    Crawl c;
    std::array<float, 3> axis{0, 0, 1};
    float view = 0;
    float turned = 0;  // summed, degrees
    bool follows = true;
    float lag_s = 0;
    std::uint64_t t = 0;
    std::uint64_t us = 2'000'000;

    explicit ChildSteer(bool low_view = true) {
        if (low_view) {
            SetState(g, 0x10u);
        }
        t = ChildCrawling(c, g);
        REQUIRE((c.CameraWant() != 0) == low_view);
    }
    ~ChildSteer() { SetAnchor(std::nullopt); }
    // The stick `side` degrees right of ahead, for `frames`.
    void Hold(float side, int frames, float length = 1.0f, bool camera_stick = false) {
        const float x = length * std::sin(side * kDeg), y = length * std::cos(side * kDeg);
        for (int i = 0; i < frames; ++i) {
            us += 16'000;
            c.NoteStick(x, y, us, camera_stick);
            const float before = AxisYaw(axis);
            axis = c.TurnAxis(kActor, Crawl::kCrawlMoveState, axis, SeenFrom(view, x, y), us).value_or(axis);
            turned += std::remainder(AxisYaw(axis) - before, 360 * kDeg) / kDeg;
            if (follows) {
                const float left = std::remainder(AxisYaw(axis) - view, 360 * kDeg);
                view += lag_s > 0 ? left * 0.016f / lag_s : left;
            }
        }
    }
    void LetGo() { Hold(0, 1, 0.0f); }
};
}  // namespace

TEST_CASE("dbno body (issue 620): child Link's stick held to a side turns him to it once, though his camera turns with him") {
    for (const float lag_s : {0.0f, 0.5f, 1.0f}) {
        for (const float side : {90.0f, -90.0f, 45.0f, 20.0f}) {
            CAPTURE(lag_s);
            CAPTURE(side);
            ChildSteer link;
            link.lag_s = lag_s;
            link.Hold(side, 375);  // 6 s
            CHECK(link.turned == doctest::Approx(-side).epsilon(0.01));  // (right is a smaller yaw)
            CHECK(SpinLines(link.c).empty());
        }
    }
    // Let go and pushed again: from the camera of now, so right is right of where he faces.
    ChildSteer link;
    link.Hold(90, 200);
    link.LetGo();
    link.Hold(90, 200);
    CHECK(link.turned == doctest::Approx(-180).epsilon(0.01));
}

TEST_CASE("dbno body (issue 620): child Link's stick ahead and straight back steer as before, and all of it with a still camera") {
    for (const float side : {0.0f, 180.0f}) {
        ChildSteer link;
        link.Hold(side, 375);
        CHECK(std::abs(link.turned) < 0.1f);  // on along his line, or the game's back crawl along it
    }
    for (const float side : {0.0f, 20.0f, 90.0f, 119.0f, 135.0f, 180.0f, -90.0f, -150.0f}) {
        CAPTURE(side);
        ChildSteer link;
        link.follows = false;
        std::array<float, 3> before = link.axis;
        link.Hold(side, 1);  // (a move's first frame: no step)
        for (int i = 0; i < 200; ++i) {
            const Crawl::Ground g = SeenFrom(0, std::sin(side * kDeg), std::cos(side * kDeg));
            before = Crawl::TurnedAxis(before, g.yaw, g.length, 0.016).value_or(before);
            link.Hold(side, 1);
            REQUIRE(AxisYaw(link.axis) == doctest::Approx(AxisYaw(before)).epsilon(1e-4));
        }
    }
}

TEST_CASE("dbno body (issue 620): a stick moved more than 30 degrees from where the push began takes the camera of now, a slow roll too") {
    ChildSteer link;
    link.Hold(90, 200);  // he and the camera are 90 degrees round
    REQUIRE(link.turned == doctest::Approx(-90).epsilon(0.01));
    // A slow roll, a tenth of a degree a frame: under 30 degrees it is still read against the push's first camera.
    float side = 90;
    for (; side > 62; side -= 0.1f) {
        link.Hold(side, 1);
    }
    CHECK(link.turned == doctest::Approx(-62).epsilon(0.02));
    // Past 30: against the camera of now (he faces -62), so 59 to the right of that.
    for (; side > 59; side -= 0.1f) {
        link.Hold(side, 1);
    }
    link.Hold(side, 200);
    CHECK(link.turned == doctest::Approx(-62 - 60).epsilon(0.03));
}

TEST_CASE("dbno body (issue 620): the camera child Link's push began with is forgotten in a menu, an event, a fall and out of the low view") {
    const auto turned_on = [](ChildSteer& link) {  // the same stick held on: how much further he turns
        const float before = link.turned;
        link.Hold(90, 200);
        return link.turned - before;
    };
    {
        ChildSteer link;
        link.Hold(90, 200);
        CHECK(std::abs(turned_on(link)) < 0.1f);  // (kept)
        link.c.NoteStick(0.0f, 0.0f, link.us + 8'000);  // a menu up between two of his steps, however short
        CHECK(turned_on(link) == doctest::Approx(-90).epsilon(0.01));
    }
    {
        ChildSteer link;
        link.Hold(90, 200);
        link.c.Want(Want(true, true, false, kActor));  // carried, thrown, a cutscene
        link.c.Want(Want(true, false, false, kActor));
        RunFrame(link.c, link.g, link.t += 16);
        REQUIRE(link.c.TurnActor() == kActor);
        CHECK(turned_on(link) == doctest::Approx(-90).epsilon(0.01));
    }
    {
        ChildSteer link;
        link.Hold(90, 200);
        link.c.Skip(kBsa, Req(verb::kFall), false);
        SetAs(link.g, "Fall", 1.0f);
        RunFrame(link.c, link.g, link.t += 16);
        bool crawls = false;  // down on the ground again: the crawl is asked for and taken
        for (int i = 0; i < 60 && !crawls; ++i) {
            link.c.Skip(kBsa, Req(verb::kWait), false);
            const auto asked = Verbs(RunFrame(link.c, link.g, link.t += 100));
            crawls = asked == std::vector<std::int32_t>{verb::kCrawl};
        }
        REQUIRE(crawls);
        SetAs(link.g, "CrouchLockOnMove", 1.0f);
        RunFrame(link.c, link.g, link.t += 16);
        REQUIRE(link.c.TurnActor() == kActor);
        CHECK(turned_on(link) == doctest::Approx(-90).epsilon(0.01));
    }
    {
        // Without the low crawl view: read against the camera drawn now, as before.
        ChildSteer link(false);
        link.Hold(90, 375);
        CHECK(link.turned < -600);
    }
    {
        // The camera stick held: the player turns the camera, and steers by it, as before. Let go: kept again.
        ChildSteer link;
        link.Hold(90, 200);
        link.Hold(90, 60, 1.0f, true);
        CHECK(link.turned < -200);
        const float before = link.turned;
        link.Hold(90, 200);
        CHECK(link.turned - before == doctest::Approx(-90).epsilon(0.02));
        CHECK(std::abs(turned_on(link)) < 0.1f);
    }
}

TEST_CASE("dbno body (issue 620): child Link laid down turns to a stick held to a side once too") {
    Guest g;
    Crawl c;
    SetWork(g);
    SetState(g, 0x10u);
    c.SetSteerWrapped(true);
    float view = 0;
    c.SetGroundOf([&view](float x, float y) -> std::optional<Crawl::Ground> { return SeenFrom(view, x, y); });
    std::uint64_t t = ChildCrawling(c, g);
    SetAs(g, "CrouchLockOnMoveEnd", 1.0f);
    for (int i = 0; i < Crawl::kEndStallReads + 3; ++i) {
        RunFrame(c, g, t += 16);
    }
    REQUIRE(c.LaidDown());
    SetAs(g, "Crouch", 1.0f);
    const auto hold = [&](float x, float y, int frames) {
        for (int i = 0; i < frames; ++i) {
            t += 16;
            c.NoteStick(x, y, t * 1000);
            RunFrame(c, g, t);
            view = AxisYaw(SteerDir(g));
        }
    };
    hold(0, 1, 2);
    REQUIRE(c.Totals().steers > 0);
    hold(1, 0, 375);
    CHECK(AxisYaw(SteerDir(g)) == doctest::Approx(-90 * kDeg).epsilon(0.01));
    CHECK(SpinLines(c).empty());
    SetAnchor(std::nullopt);
}
