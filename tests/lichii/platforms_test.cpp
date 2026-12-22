// Tests for moving platforms in step (lichii/hook/coop_platforms.cpp).
#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include "coop_mover_probe.h"
#include "coop_platforms.h"

using namespace CoopPlatforms;
namespace proto = coop::protocol;

namespace {

std::uint64_t Bits(float lo, float hi = 0.0f) {
    std::uint32_t a = 0;
    std::uint32_t b = 0;
    std::memcpy(&a, &lo, 4);
    std::memcpy(&b, &hi, 4);
    return std::uint64_t{a} | (std::uint64_t{b} << 32);
}

constexpr std::uint64_t kAsKey = Key(kRegionAsFrame, 0);
constexpr std::uint64_t kClockKey = kAsKey;  // the clock: the AS slot 0 frame (room-objects: no guessed word)
constexpr std::uint64_t kHash = 0x7f36b7404e6b5890ull;
constexpr std::uint64_t kMs = 1000;

// One game's driver: a clock word stepping at `rate` a second, a counter
// word that steps unevenly, a still word and a heap pointer.
struct Game {
    std::uint8_t self = 1;
    std::uint64_t steady_offset = 0;  // this game's steady clock = time + offset
    float clock = 0.0f;
    float rate = 1.0f;
    float cycle = 0.0f;  // the game loops its clock here (0: never)
    float uneven = 0.0f;
    int steps = 0;
    PlatformSync sync;
    std::vector<proto::Message> sent;
    std::vector<std::string> notes;
    bool probe_only = false;
    bool paused = false;  // a pause menu: the game's clocks stand still
    // Issue 194: the driver and our Link (by default a controller 1 m away, nobody riding).
    std::string driver_name = "GroundControlActor_WaveLoop";
    proto::Vec3 driver_at{1.0f, 0.0f, 0.0f};
    std::optional<bool> ride_plug;
    std::optional<bool> climb_plug;  // a climb wall's IsClimbed
    bool twin = false;               // a second wall at the same place, in this game only (never written here)
    std::optional<bool> twin_climb;  // the twin's IsClimbed
    proto::Vec3 link{0.0f, 0.0f, 0.0f};
    // #196: where the clock is (the AS frame by default; a GroundControl node's phase for the wave tests).
    std::uint64_t clock_key = kClockKey;

    void Step(float dt) {
        if (paused) {
            return;
        }
        clock += rate * dt;
        if (cycle > 0.0f && clock >= cycle) {
            clock -= cycle;
        }
        uneven += (++steps % 3 == 0) ? 0.5f : 0.01f;
    }

    std::map<std::uint64_t, std::uint64_t> Words() const {
        if (clock_key >> 32 == kRegionWaveNode) {
            // The node's block: its vtable, the linear cycle 18 s on x (0xc8), the phases (0xf8: x, y).
            return {
                {Key(kRegionWaveNode, 0xc0), 0x0000007104b6ca28ull},
                {Key(kRegionWaveNode, 0xc8), Bits(18.0f, 0.0f)},
                {Key(kRegionWaveNode, 0xd0), Bits(0.0f, 4.0f)},
                {clock_key, Bits(clock, 0.0f)},
                {Key(4, 0x38), Bits(uneven, 7.0f)},
            };
        }
        return {
            {kClockKey, Bits(clock, 0.0f)},
            {Key(4, 0x38), Bits(uneven, 7.0f)},
            {Key(0, 0x10), 0x000000214e24aae8ull},  // a pointer
        };
    }

    void Apply(const PlatformSync::Out& out) {
        for (const auto& w : out.writes) {
            CHECK(w.key == clock_key);
            CHECK(w.hash == kHash);
            clock = w.value;
        }
    }

    // sync-smoothness P4: every Present frame, before Tick (the glue's PlatformFrame).
    void Frame(std::uint64_t time_us, const std::string& scene = "DodongoCavern") {
        PlatformSync::Out out;
        sync.Frame(scene, time_us + steady_offset,
                   {{0x1000, kHash, driver_name, driver_at, ride_plug, false, climb_plug}},
                   [this](const PlatformSync::Driver&, std::uint64_t key) -> std::optional<float> {
                       return key == clock_key ? std::optional(clock) : std::nullopt;
                   },
                   out);
        Apply(out);
    }

    // `time_us`: the one true time of the test; the server is time + 10 s.
    void Tick(std::uint64_t time_us, const std::string& scene = "DodongoCavern") {
        std::vector<PlatformSync::Driver> drivers{
            {0x1000, kHash, driver_name, driver_at, ride_plug, false, climb_plug}};
        if (twin) {
            drivers.push_back({0x2000, kHash + 1, driver_name, driver_at, ride_plug, false, twin_climb});
        }
        Frame(time_us, scene);
        PlatformSync::Out out;
        sync.Tick(scene, self, time_us + steady_offset, time_us + 10'000'000, drivers, link,
                  [this](const PlatformSync::Driver&) { return Words(); }, probe_only, out);
        for (auto& m : out.send) {
            sent.push_back(std::move(m));
        }
        Apply(out);
        notes.insert(notes.end(), out.notes.begin(), out.notes.end());
    }
};

// Plays two games for `ms`, 50 ms a step; what A sends reaches B `delay_ms` later (and B's A).
void Play(Game& a, Game& b, std::uint64_t& time_us, std::uint64_t ms, std::uint64_t delay_ms = 80,
          const std::string& scene = "DodongoCavern") {
    struct InFlight {
        std::uint64_t at_us;
        proto::PlatformClock m;
        bool to_b;
    };
    std::vector<InFlight> flight;
    for (std::uint64_t t = 0; t < ms; t += 50) {
        time_us += 50 * kMs;
        a.Step(0.05f);
        b.Step(0.05f);
        a.Tick(time_us, scene);
        b.Tick(time_us, scene);
        for (auto& m : a.sent) {
            auto pc = std::get<proto::PlatformClock>(m);
            pc.player_number = a.self;
            flight.push_back({time_us + delay_ms * kMs, pc, true});
        }
        for (auto& m : b.sent) {
            auto pc = std::get<proto::PlatformClock>(m);
            pc.player_number = b.self;
            flight.push_back({time_us + delay_ms * kMs, pc, false});
        }
        a.sent.clear();
        b.sent.clear();
        for (auto it = flight.begin(); it != flight.end();) {
            if (it->at_us <= time_us) {
                (it->to_b ? b : a).sync.Receive(it->m);
                it = flight.erase(it);
            } else {
                ++it;
            }
        }
    }
}

}  // namespace

TEST_CASE("platforms: the drivers and platform actors, not other actors") {
    CHECK(IsDriver("GroundControlActor_WaveLoop"));
    CHECK(IsDriver("GroundControlActor_Rotate"));
    CHECK(IsDriver("GroundControlActor_ResidentMoveTo"));
    CHECK(IsDriver("GrouondControlActor_DiffentSpeedMoveTo"));  // the game's spelling
    CHECK(IsDriver("Obj_DodongoCave_MoveFloor_A_01"));
    CHECK(IsDriver("Obj_InsideTheDekuTree_ElevatorLift_A_02"));
    CHECK(IsDriver("Obj_InsideJabu_Jabu_ElevatorLift_A_01"));
    CHECK(IsDriver("Obj_ForestTemple_Elevator_A_01"));
    CHECK(IsDriver("Obj_Gerudo_RotateFloor_A_01"));
    CHECK(IsDriver("Land_GerudoValley_lift_A_01"));
    CHECK(IsDriver("Obj_SpiritTemple_MoveClimbWall_B_02"));
    CHECK_FALSE(IsDriver("Obj_LiftRock_A_01"));  // a rock Link lifts
    CHECK_FALSE(IsDriver("Enemy_Dodongo"));
    CHECK_FALSE(IsDriver("Player_Child"));
}

TEST_CASE("platforms: a look's floats leave out pointers, the table and the actor's own place") {
    const std::map<std::uint64_t, std::uint64_t> words{
        {Key(0, 0x10), Bits(1.5f, 2.5f)},
        {Key(0, 0x320), Bits(9.0f, 9.0f)},       // the place: left out
        {Key(0, 0x350), Bits(3.0f, 0.0f)},       // after it
        {Key(1, 0x0), Bits(4.0f, 4.0f)},         // the table
        {Key(3, 0x8), 0x000000214e24aae8ull},    // a heap pointer
        {Key(kRegionAsFrame, 0), Bits(12.0f, 99.0f)},
    };
    const Floats f = FloatsOf(words);
    CHECK(f.at(Key(0, 0x10)) == 1.5f);
    CHECK(f.at(Key(0, 0x14)) == 2.5f);
    CHECK(f.at(Key(0, 0x350)) == 3.0f);
    CHECK_FALSE(f.contains(Key(0, 0x320)));
    CHECK_FALSE(f.contains(Key(0, 0x324)));
    CHECK_FALSE(f.contains(Key(1, 0x0)));
    CHECK_FALSE(f.contains(Key(3, 0x8)));
    CHECK_FALSE(f.contains(Key(3, 0xc)));
    CHECK(f.at(Key(kRegionAsFrame, 0)) == 12.0f);
    CHECK_FALSE(f.contains(Key(kRegionAsFrame, 4)));
    CHECK(Where(Key(4, 0x30)) == "c+0x10+0x30");
    CHECK(Where(Key(0, 0x44)) == "actor+0x44");
    CHECK(Where(Key(kRegionAsFrame, 0)) == "as-frame");
}

TEST_CASE("platforms: the finder takes the AS frame, never a guessed word that steps with time (room-objects)") {
    ClockFinder f;
    ClockFinder guessed;  // the same words without the AS frame: a seconds word, a frame counter, a slow place
    float clock = 2.0f;
    float frames = 100.0f;
    float uneven = 0.0f;
    float slow_linear = 0.0f;  // steps steadily but not like a clock (0.37 a second)
    for (int i = 0; i < 8; ++i) {
        const std::uint64_t t = 1'000'000 + static_cast<std::uint64_t>(i) * 250'000;
        Floats look{{Key(2, 0x0), clock},     {Key(2, 0x4), 5.0f},
                    {Key(2, 0x8), uneven},    {Key(2, 0xc), frames},
                    {Key(2, 0x10), slow_linear}};
        guessed.Add(t, look);
        look[kAsKey] = frames;
        f.Add(t, look);
        if (i < 4) {
            CHECK_FALSE(f.Found());  // three agreeing checks first
        }
        clock += 0.25f;
        frames += 7.5f;  // 30 a second
        slow_linear += 0.0925f;
        uneven += (i % 2 == 0) ? 1.0f : 0.1f;
    }
    const auto found = f.Found();
    REQUIRE(found);
    CHECK(found->key == kAsKey);
    CHECK(found->rate == doctest::Approx(30.0f).epsilon(0.01));
    CHECK(found->cycle == 0.0f);
    // What the clock path took in runs (the Deku lifts' frame counter, the water-room controller's place) is never
    // the clock: nothing to send or write.
    CHECK_FALSE(guessed.Found());
    CHECK_FALSE(ClockFinder::Trusted(Key(2, 0xc), false));
    CHECK(ClockFinder::Trusted(Key(2, 0xc), true));  // a wave phase
    CHECK(ClockFinder::Trusted(kAsKey, false));
}

TEST_CASE("platforms: a looping clock gives its cycle and counts as a jump") {
    ClockFinder f;
    float clock = 0.0f;
    bool jumped = false;
    for (int i = 0; i < 20; ++i) {
        f.Add(1'000'000 + static_cast<std::uint64_t>(i) * 250'000, Floats{{kAsKey, clock}});
        jumped = jumped || f.Jumped();
        clock += 0.25f;
        if (clock >= 3.0f) {
            clock -= 3.0f;  // loops every 3 s
        }
    }
    const auto found = f.Found();
    REQUIRE(found);
    CHECK(found->key == kAsKey);
    CHECK(found->cycle == doctest::Approx(3.0f).epsilon(0.01));
    CHECK(jumped);
}

TEST_CASE("platforms: the advance by server time, looped, and the drift the short way") {
    CHECK(Advance(2.0f, 1.0f, 0.0f, 10'000'000, 10'500'000) == doctest::Approx(2.5f));
    CHECK(Advance(2.0f, 30.0f, 0.0f, 10'000'000, 10'100'000) == doctest::Approx(5.0f));
    CHECK(Advance(2.5f, 1.0f, 3.0f, 10'000'000, 11'000'000) == doctest::Approx(0.5f));  // looped
    CHECK(Advance(1.0f, -1.0f, 3.0f, 10'000'000, 12'000'000) == doctest::Approx(2.0f));  // backwards, looped
    CHECK(Advance(2.0f, 1.0f, 0.0f, 10'000'000, 9'990'000) == doctest::Approx(2.0f));  // from the future: 0
    CHECK(DriftSeconds(0.1f, 2.9f, 1.0f, 3.0f) == doctest::Approx(0.2f));  // round the loop
    CHECK(DriftSeconds(1.0f, 2.0f, 1.0f, 0.0f) == doctest::Approx(1.0f));
    CHECK(DriftSeconds(0.0f, 15.0f, 30.0f, 0.0f) == doctest::Approx(0.5f));  // frames: half a second
}

TEST_CASE("platforms: the owner's clock reaches the other game in step, whatever its own clock says") {
    Game a;
    Game b;
    a.self = 1;
    b.self = 2;
    a.clock = 1.0f;
    b.clock = 40.0f;               // far out of step
    b.steady_offset = 777'000'000;  // B's own clock is far from A's: only server time counts
    b.sync.Receive({});             // empty message: ignored
    std::uint64_t time = 0;
    // B has nothing from A yet and would send its own; A begins first.
    a.Tick(time);
    Play(a, b, time, 1500);
    Play(a, b, time, 3000, 120);
    CHECK(b.sync.OwnerOf(kHash, 2, time + 10'000'000) == 1);
    CHECK(std::fabs(a.clock - b.clock) < PlatformSync::kDriftS + 0.06f);
    CHECK(b.sync.Writes() >= 1);
    CHECK(a.sync.Writes() == 0);
    bool followed = false;
    for (const auto& n : b.notes) {
        followed = followed || n.find("following player 1's clock as-frame") != std::string::npos;
    }
    CHECK(followed);
    // In step: no more writes.
    const std::size_t writes = b.sync.Writes();
    Play(a, b, time, 3000);
    CHECK(b.sync.Writes() == writes);
}

TEST_CASE("platforms: a small drift is left alone, and probe mode never writes") {
    Game a;
    Game b;
    a.self = 1;
    b.self = 2;
    a.clock = 5.0f;
    b.clock = 5.02f;  // 20 ms off: under the limit (sync-smoothness P4: kGlideFromS)
    std::uint64_t time = 0;
    Play(a, b, time, 4000, 30);
    CHECK(b.sync.Writes() == 0);

    Game c;
    Game d;
    c.self = 1;
    d.self = 2;
    d.clock = 20.0f;
    d.probe_only = true;
    time = 0;
    Play(c, d, time, 4000);
    CHECK(d.sync.Writes() == 0);
    CHECK(std::fabs(c.clock - d.clock) > 10.0f);
}

TEST_CASE("platforms: a late tick older than one we have is not used") {
    PlatformSync s;
    // Join the scene first (a Tick sets it).
    PlatformSync::Out out;
    s.Tick("DodongoCavern", 2, 1, 20'000'000, {}, proto::Vec3{}, {}, false, out);
    proto::PlatformClock newer;
    newer.player_number = 1;
    newer.scene = "DodongoCavern";
    newer.server_time_us = 20'000'000;
    newer.ticks.push_back({kHash, kClockKey, 9.0f, 1.0f, 0.0f});
    proto::PlatformClock older = newer;
    older.server_time_us = 19'000'000;
    older.ticks[0].value = 1.0f;
    s.Receive(newer);
    s.Receive(older);  // came late: dropped
    // B's clock at 9.2 (in step with the newer one): no write.
    Game b;
    b.self = 2;
    b.sync = s;
    b.clock = 9.0f;
    std::uint64_t time = 10'000'000;  // server time = time + 10 s = 20 s
    for (int i = 0; i < 30; ++i) {
        time += 50 * kMs;
        b.Step(0.05f);
        b.Tick(time);
        if (i % 10 == 0) {
            newer.server_time_us = time + 10'000'000;
            newer.ticks[0].value = b.clock;
            b.sync.Receive(newer);
        }
    }
    CHECK(b.sync.Writes() == 0);
    // Another scene's tick is not taken.
    proto::PlatformClock other = newer;
    other.scene = "KokiriForest";
    other.player_number = 3;
    b.sync.Receive(other);
    CHECK(b.sync.OwnerOf(kHash, 2, time + 10'000'000) == 1);
}

TEST_CASE("platforms: when the owner goes quiet the next game takes over, and a lower number that comes back leads") {
    Game a;
    Game b;
    a.self = 1;
    b.self = 2;
    std::uint64_t time = 0;
    Play(a, b, time, 3000);
    CHECK(b.sync.OwnerOf(kHash, 2, time + 10'000'000) == 1);
    // A leaves (nothing from it any more): after kOwnerQuietUs B sends.
    for (int i = 0; i < 100; ++i) {
        time += 50 * kMs;
        b.Step(0.05f);
        b.Tick(time);
    }
    CHECK(b.sync.OwnerOf(kHash, 2, time + 10'000'000) == 2);
    CHECK_FALSE(b.sent.empty());
    b.sent.clear();
    // A comes back with its clock far off: the lowest number leads in every game (as PR 279's pause leader).
    // floor-phase-3: until A's finder has its clock A sends nothing and follows B (one line-up write at most),
    // then A leads and B follows.
    Game a2;
    a2.self = 1;
    a2.clock = 50.0f;
    Play(a2, b, time, 4000);
    CHECK(a2.sync.OwnerOf(kHash, 1, time + 10'000'000) == 1);
    CHECK(b.sync.OwnerOf(kHash, 2, time + 10'000'000) == 1);
    CHECK(std::fabs(a2.clock - b.clock) < PlatformSync::kDriftS + 0.06f);
    CHECK(a2.sync.Writes() <= 1);
}

TEST_CASE("platforms: two that begin together: the lower number keeps it") {
    Game a;
    Game b;
    a.self = 1;
    b.self = 2;
    a.clock = 3.0f;
    b.clock = 30.0f;
    std::uint64_t time = 0;
    Play(a, b, time, 5000);
    CHECK(a.sync.OwnerOf(kHash, 1, time + 10'000'000) == 1);
    CHECK(b.sync.OwnerOf(kHash, 2, time + 10'000'000) == 1);
    CHECK(std::fabs(a.clock - b.clock) < PlatformSync::kDriftS + 0.06f);
}

TEST_CASE("platforms: a looping clock follows round the loop") {
    Game a;
    Game b;
    a.self = 1;
    b.self = 2;
    a.cycle = 4.0f;
    b.cycle = 4.0f;
    a.clock = 0.5f;
    b.clock = 2.5f;
    std::uint64_t time = 0;
    Play(a, b, time, 8000);
    CHECK(DriftSeconds(b.clock, a.clock, 1.0f, 4.0f) < PlatformSync::kDriftS + 0.06f);
}

TEST_CASE("platforms: writes the game takes back each time are stopped") {
    Game a;
    Game b;
    a.self = 1;
    b.self = 2;
    b.clock = 30.0f;
    std::uint64_t time = 0;
    // B's game puts its own clock back after every write (a word that only
    // looks like the clock).
    for (int i = 0; i < 400; ++i) {
        time += 50 * kMs;
        a.Step(0.05f);
        b.Step(0.05f);
        a.Tick(time);
        const float before = b.clock;
        b.Tick(time);
        if (b.clock != before) {
            b.clock = before;  // taken back
        }
        for (auto& m : a.sent) {
            auto pc = std::get<proto::PlatformClock>(m);
            pc.player_number = 1;
            b.sync.Receive(pc);
        }
        a.sent.clear();
        b.sent.clear();
    }
    CHECK(b.sync.Writes() == PlatformSync::kMaxNoHold);
    bool stopped = false;
    for (const auto& n : b.notes) {
        stopped = stopped || n.find("do not hold") != std::string::npos;
    }
    CHECK(stopped);
}

TEST_CASE("platforms: a new scene forgets the clocks and owners") {
    Game a;
    Game b;
    a.self = 1;
    b.self = 2;
    std::uint64_t time = 0;
    Play(a, b, time, 3000);
    CHECK(b.sync.OwnerOf(kHash, 2, time + 10'000'000) == 1);
    b.Tick(time + 50 * kMs, "KokiriForest");
    CHECK(b.sync.OwnerOf(kHash, 2, time + 10'000'000) == 2);
}

TEST_CASE("platforms: a stall right after a loop is no cycle and no jump (review)") {
    ClockFinder f;
    float clock = 0.0f;
    std::uint64_t t = 1'000'000;
    const auto look = [&] {
        f.Add(t, Floats{{kAsKey, clock}});
        t += 250'000;
    };
    // Steps at 1 a second and loops at 3: the cycle is learned.
    for (int i = 0; i < 14; ++i) {
        look();
        clock += 0.25f;
        if (clock >= 3.0f) {
            clock -= 3.0f;
        }
    }
    REQUIRE(f.Found());
    REQUIRE(f.Found()->cycle == doctest::Approx(3.0f).epsilon(0.01));
    // Loop again, then the game stalls (a pause) just after it.
    while (clock > 0.3f) {
        look();
        clock += 0.25f;
        if (clock >= 3.0f) {
            clock -= 3.0f;
        }
    }
    look();  // just past the loop
    clock += 0.25f;
    look();  // one step on, then it stands still
    bool jumped = false;
    for (int i = 0; i < 3; ++i) {  // three looks with the clock standing still
        look();
        jumped = jumped || f.Jumped();
        CHECK_FALSE(f.Found());  // standing still: nothing frozen to send
    }
    CHECK_FALSE(jumped);
    // It goes on: found again with the same cycle.
    for (int i = 0; i < 8; ++i) {
        clock += 0.25f;
        look();
    }
    REQUIRE(f.Found());
    CHECK(f.Found()->cycle == doctest::Approx(3.0f).epsilon(0.01));
}

TEST_CASE("platforms: a wave mover's phase is taken before seconds and frames, with its loop 2 pi at once") {
    // The Deku Tree water room's floor: GroundControlActor_WaveLoop, WaveCycle_Linear 18 s (Banc), so its phase
    // steps 2 pi / 18 = 0.349 a second. Its wave block is at component + 192: the cycle at +8 (+0xc8), the phase
    // at +56 (+0xf8). A seconds word and a frames word step beside it.
    ClockFinder f;
    const std::uint64_t cycle_key = Key(3, 0xc8);
    const std::uint64_t phase_key = Key(3, 0xc8 + kWavePhaseFromCycle);
    float phase = 1.0f;
    float seconds = 50.0f;
    float frames = 3000.0f;
    for (int i = 0; i < 8; ++i) {
        const std::uint64_t t = 1'000'000 + static_cast<std::uint64_t>(i) * 250'000;
        f.Add(t, Floats{{Key(3, 0x0), seconds}, {Key(3, 0x4), frames}, {cycle_key, 18.0f},
                        {cycle_key + 12, 4.0f}, {phase_key, phase}});
        seconds += 0.25f;
        frames += 15.0f;
        phase += kTwoPi / 18.0f * 0.25f;
    }
    const auto found = f.Found();
    REQUIRE(found);
    CHECK(found->key == phase_key);
    CHECK(found->rate == doctest::Approx(kTwoPi / 18.0f).epsilon(0.01));
    CHECK(found->cycle == doctest::Approx(kTwoPi));
}

namespace {
// #196 (room-actor-replay-0116 run): one look every 250 ms at a wave block whose cycle word is `cycle_s` and whose
// "phase" word takes `values` in turn.
std::vector<ClockFinder::Dropped> LookAtWave(ClockFinder& f, float cycle_s, const std::vector<float>& values) {
    const std::uint64_t cycle_key = Key(3, 0x1a8);
    const std::uint64_t phase_key = Key(3, 0x1a8 + kWavePhaseFromCycle);
    std::vector<ClockFinder::Dropped> dropped;
    for (std::size_t i = 0; i < values.size(); ++i) {
        f.Add(1'000'000 + i * 250'000, Floats{{cycle_key, cycle_s}, {phase_key, values[i]}});
        for (const auto& d : f.TakeDropped()) {
            CHECK(d.key == phase_key);
            dropped.push_back(d);
        }
    }
    return dropped;
}
}  // namespace

TEST_CASE("platforms: a wave word outside 0 to 2 pi is no clock (#196, the water room floor at -26.4)") {
    // bigrun-0115 / room-actor-replay-0116-2: Obj_Deku_MoveFloor_A_01's c+0x60+0x1d8 matched the cycle test (1.177 a
    // second) at -26.403 .. -27.098; the game worked it out again every frame, so no write ever held.
    ClockFinder f;
    std::vector<float> v;
    for (int i = 0; i < 12; ++i) {
        v.push_back(-26.403f + 1.177f * 0.25f * static_cast<float>(i));
    }
    const auto dropped = LookAtWave(f, kTwoPi / 1.177f, v);
    CHECK_FALSE(f.Found());
    REQUIRE(dropped.size() == 1);
    CHECK(std::string(dropped[0].why).find("outside [0, 2 pi)") != std::string::npos);
}

TEST_CASE("platforms: a wave word that swings back is no clock (#196, the WaveLoop's actor+0x3a8)") {
    // The same run: GroundControlActor_WaveLoop actor+0x3a8 rose at +0.137 a second as the owner's, and fell
    // 0.461 -> -0.032 in the other game: a wave's offset (it swings), not its phase.
    ClockFinder f;
    std::vector<float> v;
    float x = 0.30f;
    for (int i = 0; i < 6; ++i, x += 0.137f * 0.25f) {
        v.push_back(x);
    }
    for (int i = 0; i < 6; ++i, x -= 0.137f * 0.25f) {
        v.push_back(x);
    }
    const auto dropped = LookAtWave(f, kTwoPi / 0.137f, v);
    CHECK_FALSE(f.Found());
    REQUIRE(dropped.size() == 1);
    CHECK(std::string(dropped[0].why).find("went back") != std::string::npos);
}

TEST_CASE("platforms: a wave phase set back to its start mid-loop is a jump, not a swing (#196 review)") {
    // A switch or a reload can set a wave's phase to 0 again from the middle of its loop: no offset, still the clock.
    ClockFinder f;
    std::vector<float> v;
    float x = 2.0f;
    for (int i = 0; i < 8; ++i, x += 1.177f * 0.25f) {
        v.push_back(x);
    }
    for (x = 0.0f; v.size() < 16; x += 1.177f * 0.25f) {
        v.push_back(x);
    }
    const auto dropped = LookAtWave(f, kTwoPi / 1.177f, v);
    CHECK(dropped.empty());
    CHECK(f.Found());
}

TEST_CASE("platforms: a real wave phase that loops 2 pi -> 0 stays the clock (#196 guard)") {
    ClockFinder f;
    std::vector<float> v;
    float x = kTwoPi - 1.0f;
    for (int i = 0; i < 16; ++i) {
        v.push_back(x);
        x += 1.177f * 0.25f;
        if (x >= kTwoPi) {
            x -= kTwoPi;
        }
    }
    const auto dropped = LookAtWave(f, kTwoPi / 1.177f, v);
    CHECK(dropped.empty());
    REQUIRE(f.Found());
    CHECK(f.Found()->cycle == doctest::Approx(kTwoPi));
}

TEST_CASE("platforms: a follower whose own word stands outside the owner's loop does not write it (#196)") {
    Game a;
    Game b;
    a.self = 1;
    b.self = 2;
    a.clock_key = b.clock_key = Key(kRegionWaveNode, 0xf8);  // a wave phase by the node's layout
    a.cycle = b.cycle = 6.2831853f;
    a.clock = 4.5f;    // loops within 2 s, so the owner's ticks carry the loop 2 pi
    b.clock = -26.4f;  // the floor's word in the other game: never in the loop
    std::uint64_t time = 0;
    std::size_t writes_when_seen = 0;
    bool seen = false;
    for (int i = 0; i < 400; ++i) {
        time += 50 * kMs;
        a.Step(0.05f);
        b.Step(0.05f);
        if (b.clock > -20.0f) {
            b.clock = -26.4f;  // the game works it out again
        }
        a.Tick(time);
        b.Tick(time);
        for (auto& m : a.sent) {
            auto pc = std::get<proto::PlatformClock>(m);
            pc.player_number = 1;
            if (i > 60) {  // B comes into the room after 3 s
                b.sync.Receive(pc);
            }
        }
        a.sent.clear();
        b.sent.clear();
        if (!seen) {
            for (const auto& n : b.notes) {
                if (n.find("is no clock here") != std::string::npos) {
                    seen = true;
                    writes_when_seen = b.sync.Writes();
                }
            }
        }
    }
    CHECK(seen);
    CHECK(writes_when_seen == 0);
    CHECK(b.sync.Writes() == 0);  // never written
}

TEST_CASE("platforms: a non-wave frame clock a step past the owner's estimated loop keeps following (#196 review)") {
    // A frame lift's loop is only an estimate from the one jump the owner saw; the follower's own clock can stand a
    // little past it near the top. Not a wave phase by any layout, so the follower never gives up over it.
    Game a;
    Game b;
    a.self = 1;
    b.self = 2;
    a.cycle = 10.0f;
    b.cycle = 10.3f;  // B's top lies a step past A's
    b.clock = 3.0f;
    std::uint64_t time = 0;
    Play(a, b, time, 40000);
    CHECK(b.sync.Writes() > 0);
    for (const auto& n : b.notes) {
        CHECK(n.find("is no clock here") == std::string::npos);
    }
}

TEST_CASE("platforms: a word that steps but not at 2 pi over the word before it is no wave phase") {
    const Floats look{{Key(3, 0x10), 18.0f}, {Key(3, 0x40), 1.0f}, {Key(3, 0x20), 1.0f}};
    CHECK(WavePhaseCycle(look, Key(3, 0x40), kTwoPi / 18.0f).has_value());
    CHECK_FALSE(WavePhaseCycle(look, Key(3, 0x40), 1.0f).has_value());   // a seconds clock
    CHECK_FALSE(WavePhaseCycle(look, Key(3, 0x20), kTwoPi / 18.0f).has_value());  // no cycle 48 bytes before
    CHECK_FALSE(WavePhaseCycle(look, Key(3, 0x10), kTwoPi / 18.0f).has_value());  // first words of a region
    CHECK_FALSE(WavePhaseCycle(look, Key(3, 0x40), -kTwoPi / 18.0f).has_value());
}

TEST_CASE("platforms: a follower's pause menu does not stop it following, and it is in step after (#35)") {
    Game a;
    Game b;
    a.self = 1;
    b.self = 2;
    b.clock = 30.0f;
    std::uint64_t time = 0;
    Play(a, b, time, 4000);
    REQUIRE(std::fabs(b.clock - a.clock) < PlatformSync::kDriftS + 0.06f);
    const std::size_t before = b.sync.Writes();
    b.paused = true;
    Play(a, b, time, 4000);
    CHECK(b.sync.Writes() == before);  // nothing written into a game that stands still
    b.paused = false;
    Play(a, b, time, 3000);
    CHECK(std::fabs(b.clock - a.clock) < PlatformSync::kDriftS + 0.06f);
    for (const auto& n : b.notes) {
        CHECK(n.find("do not hold") == std::string::npos);
    }
}

TEST_CASE("platforms: an owner's short pause menu does not pull the others back (#35)") {
    Game a;
    Game b;
    a.self = 1;
    b.self = 2;
    b.clock = 30.0f;
    std::uint64_t time = 0;
    Play(a, b, time, 4000);
    REQUIRE(b.sync.OwnerOf(kHash, 2, time + 10'000'000) == 1);
    const float shared = a.clock;  // where the shared clock is now; it goes on at 1 a second
    a.paused = true;
    Play(a, b, time, 1500);  // A stays the owner (it was quiet less than kOwnerQuietUs)
    CHECK(b.sync.OwnerOf(kHash, 2, time + 10'000'000) == 1);
    a.paused = false;
    Play(a, b, time, 3000);
    CHECK(std::fabs(a.clock - (shared + 4.5f)) < PlatformSync::kDriftS + 0.06f);
    CHECK(std::fabs(b.clock - (shared + 4.5f)) < PlatformSync::kDriftS + 0.06f);
    bool caught_up = false;
    for (const auto& n : a.notes) {
        caught_up = caught_up || n.find("stood still") != std::string::npos;
    }
    CHECK(caught_up);
    for (const auto& n : b.notes) {
        CHECK(n.find("do not hold") == std::string::npos);
    }
}

TEST_CASE("platforms: our Link rides by the game's RideOnPlayer and the platform's footprint (#194)") {
    PlatformSync::Driver lift{0x1000, kHash, "Obj_InsideTheDekuTree_ElevatorLift_A_02", {10.0f, 5.0f, 0.0f}, {}};
    const proto::Vec3 on{10.5f, 5.2f, 0.5f};
    const proto::Vec3 beside{13.0f, 5.0f, 0.0f};
    const proto::Vec3 under{10.0f, 3.0f, 0.0f};
    CHECK(PlatformSync::OurLinkRides(lift, on));  // no plug: the footprint
    CHECK_FALSE(PlatformSync::OurLinkRides(lift, beside));
    CHECK_FALSE(PlatformSync::OurLinkRides(lift, under));
    lift.ride_plug = true;
    CHECK(PlatformSync::OurLinkRides(lift, on));
    CHECK(PlatformSync::OurLinkRides(lift, beside));  // a wide platform: our Link on its far edge (review)
    lift.other_on = true;
    CHECK_FALSE(PlatformSync::OurLinkRides(lift, beside));  // another player's puppet on our copy
    CHECK(PlatformSync::OurLinkRides(lift, on));            // both of us on it
    lift.other_on = false;
    lift.ride_plug = false;
    CHECK_FALSE(PlatformSync::OurLinkRides(lift, on));  // the game says nobody is on it
    PlatformSync::Driver mover{0x2000, kHash, "GroundControlActor_ResidentMoveTo", {10.0f, 5.0f, 0.0f}, {}};
    CHECK_FALSE(PlatformSync::OurLinkRides(mover, on));  // a controller: no footprint, only its plug
    mover.ride_plug = true;
    CHECK(PlatformSync::OurLinkRides(mover, beside));
}

TEST_CASE("platforms: no clock write while our Link rides it, in step once he is off (#194)") {
    Game a;
    Game b;
    a.self = 1;
    b.self = 2;
    b.clock = 30.0f;  // far out of step: a write would make the lift jump
    for (Game* g : {&a, &b}) {
        g->driver_name = "Obj_Deku_MoveFloor_A_01";  // a free floor (not in this scene's table): its footprint
        g->driver_at = {1.0f, 0.0f, 0.0f};
    }
    a.link = {6.0f, 0.0f, 0.0f};  // A beside its floor
    b.link = {1.2f, 0.3f, 0.0f};  // B stands on its floor
    std::uint64_t time = 0;
    a.Tick(time);
    Play(a, b, time, 4000);
    CHECK(b.sync.Writes() == 0);
    CHECK(std::fabs(a.clock - b.clock) > 10.0f);
    const auto has = [&b](const char* text) {
        for (const auto& n : b.notes) {
            if (n.find(text) != std::string::npos) {
                return true;
            }
        }
        return false;
    };
    CHECK(has("our Link rides it (footprint)"));
    // Off the floor: put in step, and the held writes count as none the game took back.
    b.link = {6.0f, 0.0f, 0.0f};
    Play(a, b, time, 3000);
    CHECK(b.sync.Writes() >= 1);
    CHECK(std::fabs(a.clock - b.clock) < PlatformSync::kDriftS + 0.06f);
    CHECK(has("our Link is off it"));
    CHECK_FALSE(has("do not hold"));
}

TEST_CASE("platforms: a sliding climb wall follows the owner's animation, never while our Link is on it (census p13)") {
    const auto start = [](Game& a, Game& b) {
        a.self = 1;
        b.self = 2;
        for (Game* g : {&a, &b}) {
            g->driver_name = "Obj_SpiritTemple_MoveClimbWall_B_01";
            g->driver_at = {13.7f, 136.0f, -17.5f};
            g->link = {14.2f, 137.0f, -17.5f};  // beside its middle: a footprint would say he rides it
            g->rate = 60.0f;
            g->cycle = 480.0f;
            g->climb_plug = false;
        }
        b.clock = 200.0f;
    };
    const auto off = [](const Game& a, const Game& b) {
        return std::fabs(std::remainder(static_cast<double>(a.clock - b.clock), 480.0)) / 60.0;
    };
    const auto has = [](const Game& g, const char* text) {
        return std::any_of(g.notes.begin(), g.notes.end(),
                           [text](const std::string& n) { return n.find(text) != std::string::npos; });
    };
    const char* scene = "SpiritTemple";
    Game a;
    Game b;
    start(a, b);
    a.climb_plug = true;  // the owner's Link climbs his own: it is still sent
    b.climb_plug = true;  // and so does ours
    std::uint64_t time = 0;
    a.Tick(time, scene);
    Play(a, b, time, 12'000, 80, scene);
    CHECK(b.sync.Writes() == 0);
    CHECK(off(a, b) > 2.0);
    CHECK(has(b, "our Link rides it (IsClimbed)"));
    CHECK_FALSE(has(b, "driven by its own logic"));  // its one wired input only blocks the climb
    b.climb_plug.reset();  // the plug cannot be read: he may be on it
    Play(a, b, time, 4'000, 80, scene);
    CHECK(b.sync.Writes() == 0);
    b.climb_plug = false;
    Play(a, b, time, 6'000, 80, scene);
    CHECK(b.sync.Writes() >= 1);
    CHECK(off(a, b) < 0.15);
    CHECK_FALSE(has(b, "do not hold"));

    // The walls come in pairs sliding as mirrors: our Link on one holds the other too.
    Game c;
    Game e;
    start(c, e);
    e.twin = true;
    e.twin_climb = true;
    time = 0;
    c.Tick(time, scene);
    Play(c, e, time, 12'000, 80, scene);
    CHECK(e.sync.Writes() == 0);
    CHECK(off(c, e) > 2.0);
    e.twin_climb = false;
    Play(c, e, time, 6'000, 80, scene);
    CHECK(e.sync.Writes() >= 1);
    CHECK(off(c, e) < 0.15);
}

TEST_CASE("platforms: a jump on the platform keeps the hold, a longer time off it does not (#194 review)") {
    Game a;
    Game b;
    a.self = 1;
    b.self = 2;
    b.clock = 30.0f;
    for (Game* g : {&a, &b}) {
        g->driver_name = "Obj_Deku_MoveFloor_A_01";
    }
    a.link = {6.0f, 0.0f, 0.0f};
    b.link = {1.2f, 0.3f, 0.0f};
    std::uint64_t time = 0;
    a.Tick(time);
    Play(a, b, time, 3000);
    REQUIRE(b.sync.Writes() == 0);
    // A jump: Link is over the footprint's top for half a second.
    b.link = {1.2f, 3.0f, 0.0f};
    Play(a, b, time, 500);
    CHECK(b.sync.Writes() == 0);
    // Landed again: still held.
    b.link = {1.2f, 0.3f, 0.0f};
    Play(a, b, time, 1000);
    CHECK(b.sync.Writes() == 0);
    // Off it for good: in step after the grace.
    b.link = {6.0f, 0.0f, 0.0f};
    Play(a, b, time, 3000);
    CHECK(b.sync.Writes() >= 1);
    CHECK(std::fabs(a.clock - b.clock) < PlatformSync::kDriftS + 0.06f);
}

TEST_CASE("platforms: an owner riding its platform does not put its clock back after a pause (#194 review)") {
    Game a;
    Game b;
    a.self = 1;
    b.self = 2;
    b.clock = 30.0f;
    for (Game* g : {&a, &b}) {
        g->driver_name = "Obj_Deku_MoveFloor_A_01";
        g->link = {6.0f, 0.0f, 0.0f};
    }
    std::uint64_t time = 0;
    Play(a, b, time, 4000);
    REQUIRE(b.sync.OwnerOf(kHash, 2, time + 10'000'000) == 1);
    a.link = {1.2f, 0.3f, 0.0f};  // A stands on its floor
    a.paused = true;
    Play(a, b, time, 1500);
    a.paused = false;
    Play(a, b, time, 3000);
    CHECK(a.sync.Writes() == 0);
    for (const auto& n : a.notes) {
        CHECK(n.find("stood still") == std::string::npos);
    }
}

TEST_CASE("platforms: an object its own logic drives is neither sent nor written (room-objects)") {
    struct Result {
        std::size_t sent = 0;
        std::size_t writes = 0;
        bool told = false;
    };
    const auto run = [](const char* name, const char* scene, proto::Vec3 at, std::optional<bool> plug) {
        Game a;
        Game b;
        a.self = 1;
        b.self = 2;
        b.clock = 30.0f;
        for (Game* g : {&a, &b}) {
            g->driver_name = name;
            g->driver_at = at;
            g->ride_plug = plug;
            g->link = {at[0] + 6.0f, at[1], at[2]};
        }
        Result r;
        std::uint64_t time = 0;
        for (std::uint64_t t = 0; t < 4000; t += 50) {
            time += 50 * kMs;
            a.Step(0.05f);
            b.Step(0.05f);
            a.Tick(time, scene);
            b.Tick(time, scene);
            r.sent += a.sent.size() + b.sent.size();
            for (auto& m : a.sent) {
                auto pc = std::get<proto::PlatformClock>(m);
                pc.player_number = a.self;
                b.sync.Receive(pc);
            }
            a.sent.clear();
            b.sent.clear();
        }
        r.writes = a.sync.Writes() + b.sync.Writes();
        for (const auto& n : b.notes) {
            r.told = r.told || n.find("driven by its own logic") != std::string::npos;
        }
        return r;
    };
    // The Deku Tree compass-room lift: IsOn from its plate (CoopEyeSwitch sets the plate's plug).
    const Result lift = run("Obj_InsideTheDekuTree_ElevatorLift_A_02", "InsideTheDekuTree", {-29.9f, 116.0f, 3.2f}, {});
    CHECK(lift.sent == 0);
    CHECK(lift.writes == 0);
    CHECK(lift.told);
    // Its limit part placed on it moves with it.
    const Result lim = run("Obj_InsideTheDekuTree_ElevatorLiftLim_A_02", "InsideTheDekuTree", {-29.9f, 118.0f, 3.2f}, {});
    CHECK(lim.sent == 0);
    // A rider lift by its live plug (CoopLiftRide sets it for the other players), in any scene.
    const Result rider = run("Obj_InsideJabu_Jabu_MoveFloor_A_01", "DodongoCavern", {0.0f, 0.0f, 0.0f}, false);
    CHECK(rider.sent == 0);
    CHECK(rider.told);
    // The water room's wave runs free: shared and followed.
    const Result wave = run("GroundControlActor_WaveLoop", "InsideTheDekuTree", {-26.2f, 82.3f, 38.0f}, {});
    CHECK(wave.sent > 0);
    CHECK(wave.writes > 0);
    CHECK_FALSE(wave.told);
}

// ---- #196: the GroundControl node (coop_platforms.h, GroundNode) ----

namespace {
constexpr std::uint64_t kMain = 0x0000007100000000ull;
constexpr std::uint64_t kActor = 0x0000021000001000ull;

// Guest memory for the node search: listed words, 0 elsewhere in the heap, nothing outside it.
struct Memory {
    std::map<std::uint64_t, std::uint64_t> words;
    std::optional<std::uint64_t> operator()(std::uint64_t a) const {
        const auto i = words.find(a);
        if (i == words.end()) {
            return a >= 0x0000021000000000ull && a < 0x0000021100000000ull ? std::optional<std::uint64_t>(0)
                                                                            : std::nullopt;
        }
        return i->second;
    }
};
}  // namespace

TEST_CASE("platforms: the WaveLoop's node is found from its actor, not a node of another actor (#196)") {
    Memory m;
    const std::uint64_t table = 0x0000021000010000ull;
    const std::uint64_t logic = 0x0000021000020000ull;
    const std::uint64_t node = 0x0000021000030000ull;
    const std::uint64_t other = 0x0000021000040000ull;
    m.words[kActor + 0x270] = table;
    m.words[table + 0x118] = logic;
    m.words[logic + 0x10] = other;  // another actor's wave node, met first
    m.words[logic + 0x40] = node;
    m.words[other] = kMain + GroundNode::kWaveVtable;
    m.words[other + 8] = 0x0000021000005000ull;
    m.words[node] = kMain + GroundNode::kWaveVtable;
    m.words[node + 8] = kActor;
    const GroundNode::ReadWord read = [&m](std::uint64_t a) { return m(a); };
    std::size_t looked = 0;
    const auto hit = GroundNode::Find(read, kActor, kMain, &looked);
    REQUIRE(hit);
    CHECK(hit->node == node);
    CHECK(hit->region == kRegionWaveNode);
    CHECK(hit->path == "actor+0x270 > +0x118 > +0x40");
    CHECK(looked > 0);
    CHECK(GroundNode::RegionOf(read, node, kActor, kMain) == kRegionWaveNode);
    CHECK(GroundNode::RegionOf(read, other, kActor, kMain) == 0);
    // A rotate node the same way; nothing for an actor with neither.
    m.words[node] = kMain + GroundNode::kRotateVtable;
    const auto rotate = GroundNode::Find(read, kActor, kMain);
    REQUIRE(rotate);
    CHECK(rotate->region == kRegionRotateNode);
    m.words[node] = 0;
    CHECK_FALSE(GroundNode::Find(read, kActor, kMain));
    // The words handed to the finder: the node's block, keyed by the offset in the node.
    m.words[node] = kMain + GroundNode::kWaveVtable;
    m.words[node + 0xf8] = Bits(1.25f, 0.0f);
    const auto again = GroundNode::Find(read, kActor, kMain);
    REQUIRE(again);
    const auto words = GroundNode::Words(read, *again);
    CHECK(words.size() == (GroundNode::kTo - GroundNode::kFrom) / 8);
    CHECK(words.at(Key(kRegionWaveNode, 0xf8)) == Bits(1.25f, 0.0f));
}

TEST_CASE("platforms: the node search is spread over looks, at most kReadsPerStep words each (B #29 N1)") {
    // A wide heap: the actor points to 150 objects, each to 60 more (over kMaxObjects in all), the node far in.
    Memory m;
    std::uint64_t next = 0x0000021000100000ull;
    std::uint64_t node = 0;
    for (std::uint64_t i = 0; i < 150; ++i) {
        const std::uint64_t a = next;
        next += 0x1000;
        m.words[kActor + 8 * i] = a;
        for (std::uint64_t k = 0; k < 60; ++k) {
            m.words[a + 8 * k] = next;
            if (i == 60 && k == 30) {
                node = next;
            }
            next += 0x1000;
        }
    }
    m.words[node] = kMain + GroundNode::kWaveVtable;
    m.words[node + 8] = kActor;
    std::size_t reads = 0;
    const GroundNode::ReadWord read = [&m, &reads](std::uint64_t a) {
        ++reads;
        return m(a);
    };
    const auto whole = GroundNode::Find(read, kActor, kMain);
    REQUIRE(whole);
    const std::size_t whole_reads = reads;
    CHECK(whole_reads > 4 * GroundNode::kReadsPerStep);  // too much for one frame: the case N1 is about

    GroundNode::Search search(kActor, kMain);
    std::optional<GroundNode::Hit> hit;
    int steps = 0;
    while (!search.Done() && steps < 1000) {
        reads = 0;
        hit = search.Step(read, GroundNode::kReadsPerStep);
        CHECK(reads <= GroundNode::kReadsPerStep + 1);
        ++steps;
    }
    REQUIRE(hit);
    CHECK(hit->node == whole->node);
    CHECK(hit->path == whole->path);
    CHECK(search.Reads() == whole_reads);  // the same words as one whole search, no more
    CHECK(steps > 1);
    // Done: later steps read nothing and keep the hit.
    reads = 0;
    CHECK(search.Step(read, GroundNode::kReadsPerStep)->node == node);
    CHECK(reads == 0);

    // Nothing to find: it ends (Done, no hit) within kMaxObjects objects, each step bounded the same.
    m.words[node] = 0;
    GroundNode::Search none(kActor, kMain);
    steps = 0;
    while (!none.Done() && steps < 1000) {
        reads = 0;
        CHECK_FALSE(none.Step(read, GroundNode::kReadsPerStep));
        CHECK(reads <= GroundNode::kReadsPerStep + 1);
        ++steps;
    }
    CHECK(none.Done());
    CHECK(none.Looked() <= GroundNode::kMaxObjects);
}

TEST_CASE("platforms: the node search goes kMaxDepth objects deep, no further (#196)") {
    Memory m;
    std::uint64_t at = kActor;
    for (int i = 0; i < 8; ++i) {
        const std::uint64_t next = 0x0000021000100000ull + static_cast<std::uint64_t>(i) * 0x1000;
        m.words[at] = next;
        at = next;
    }
    m.words[at] = kMain + GroundNode::kWaveVtable;  // 8 objects down: past the search
    m.words[at + 8] = kActor;
    const GroundNode::ReadWord read = [&m](std::uint64_t a) { return m(a); };
    std::size_t looked = 0;
    CHECK_FALSE(GroundNode::Find(read, kActor, kMain, &looked));
    CHECK(looked == GroundNode::kMaxDepth + 1);
}

TEST_CASE("platforms: a node's wave phase is the clock by its layout, whatever unit the frame time is in (#196)") {
    // The node steps phase += frame time x 2 pi / cycle. A rate that is not 2 pi / the cycle a second (frame time
    // in another unit) would fail the component words' rate test; the node's layout says what the word is.
    ClockFinder f;
    const std::uint64_t phase_key = Key(kRegionWaveNode, 0xf8);
    float phase = 0.5f;
    const float rate = 1.5f * kTwoPi / 18.0f;
    for (int i = 0; i < 12; ++i) {
        f.Add(1'000'000 + static_cast<std::uint64_t>(i) * 250'000,
              Floats{{Key(kRegionWaveNode, 0xc8), 18.0f}, {Key(kRegionWaveNode, 0xd4), 4.0f}, {phase_key, phase}});
        phase = std::fmod(phase + rate * 0.25f, kTwoPi);
    }
    CHECK(f.TakeDropped().empty());
    REQUIRE(f.Found());
    CHECK(f.Found()->key == phase_key);
    CHECK(f.Found()->cycle == doctest::Approx(kTwoPi));
    CHECK(ClockFinder::Trusted(phase_key, true));
    // The angular phases' cycles are 36 bytes before them; a phase whose cycle is 0 (no wave on that axis) is none.
    const Floats look{{Key(kRegionWaveNode, 0xe0), 9.0f}, {Key(kRegionWaveNode, 0xcc), 0.0f}};
    CHECK(NodePhaseCycle(look, Key(kRegionWaveNode, 0x104)).has_value());
    CHECK_FALSE(NodePhaseCycle(look, Key(kRegionWaveNode, 0xfc)).has_value());
    CHECK_FALSE(NodePhaseCycle(look, Key(kRegionWaveNode, 0xc8)).has_value());  // a cycle is no phase
    CHECK(Where(phase_key) == "wave-node+0xf8");
}

TEST_CASE("platforms: a node phase worked out again outside 0 to 2 pi is still dropped (#196 guard)") {
    ClockFinder f;
    const std::uint64_t phase_key = Key(kRegionWaveNode, 0xf8);
    for (int i = 0; i < 8; ++i) {
        f.Add(1'000'000 + static_cast<std::uint64_t>(i) * 250'000,
              Floats{{Key(kRegionWaveNode, 0xc8), 18.0f},
                     {phase_key, -26.4f + 0.349f * 0.25f * static_cast<float>(i)}});
    }
    CHECK_FALSE(f.Found());
    CHECK(f.Banned(phase_key));
}

TEST_CASE("platforms: a rotate node's angle turning backwards stays the clock across its loop (#196)") {
    ClockFinder f;
    const std::uint64_t angle_key = Key(kRegionRotateNode, GroundNode::kRotateAngle);
    float angle = 0.4f;
    const float speed = -0.8f;
    for (int i = 0; i < 16; ++i) {
        f.Add(1'000'000 + static_cast<std::uint64_t>(i) * 250'000,
              Floats{{Key(kRegionRotateNode, GroundNode::kRotateSpeed), speed}, {angle_key, angle}});
        CHECK(f.TakeDropped().empty());
        angle += speed * 0.25f;
        if (angle < 0.0f) {
            angle += kTwoPi;
        }
    }
    REQUIRE(f.Found());
    CHECK(f.Found()->key == angle_key);
    CHECK(f.Found()->rate == doctest::Approx(speed).epsilon(0.02));
    CHECK(Where(angle_key) == "rotate-node+0xd4");
    // Standing still (speed 0): no clock to share.
    CHECK_FALSE(NodePhaseCycle(Floats{{Key(kRegionRotateNode, GroundNode::kRotateSpeed), 0.0f}}, angle_key));
}

TEST_CASE("platforms: the other game follows the owner's wave-node phase into the node's own word (#196)") {
    Game a;
    Game b;
    a.self = 1;
    b.self = 2;
    a.clock_key = b.clock_key = Key(kRegionWaveNode, 0xf8);
    a.rate = b.rate = kTwoPi / 18.0f;
    a.cycle = b.cycle = kTwoPi;
    a.clock = 1.0f;
    b.clock = 4.0f;  // B loaded the room later: its floor is 3 rad (8.6 s) on
    std::uint64_t time = 0;
    Play(a, b, time, 8000);
    CHECK(b.sync.Writes() > 0);  // each write's key is checked in Game::Tick
    CHECK(a.sync.Writes() == 0);
    CHECK(DriftSeconds(b.clock, a.clock, a.rate, kTwoPi) < PlatformSync::kDriftS + 0.05f);
}

TEST_CASE("platforms: a mover with no known clock logs its stepping words once, never sends them (floor-phase)") {
    // A moving floor with no known clock (the Fire Temple's own-run floors take the place path since: floor-place)
    // and the Water Temple's float floor (NEXT2-78): no wave phase, no AS frame. Their stepping words are listed for
    // the run's log, each once; nothing is sent or written.
    for (const std::string name : {"Obj_ShadowTemple_MoveFloor_A_01", "Obj_WaterTemple_FloatFloor_A_01"}) {
        CAPTURE(name);
        CHECK(IsDriver(name));
        PlatformSync sync;
        float seconds = 3.0f;
        float place = 10.0f;
        std::vector<std::string> notes;
        std::size_t sent = 0;
        std::size_t writes = 0;
        const std::vector<PlatformSync::Driver> drivers{{0x1000, kHash, name, {19.3f, 104.5f, 27.8f}, std::nullopt}};
        for (int i = 0; i < 40; ++i) {
            const std::uint64_t t = 1'000'000 + static_cast<std::uint64_t>(i) * 250'000;
            PlatformSync::Out out;
            sync.Tick("FireTemple", 1, t, t + 10'000'000, drivers, proto::Vec3{19.0f, 104.5f, 27.0f},
                      [&](const PlatformSync::Driver&) {
                          return std::map<std::uint64_t, std::uint64_t>{{Key(2, 0x10), Bits(seconds, place)}};
                      },
                      false, out);
            sent += out.send.size();
            writes += out.writes.size();
            notes.insert(notes.end(), out.notes.begin(), out.notes.end());
            seconds += 0.25f;
            place += 0.1f;
        }
        CHECK(sent == 0);
        CHECK(writes == 0);
        std::size_t guesses = 0;
        for (const auto& n : notes) {
            if (n.find("a guess, watched, never sent") != std::string::npos) {
                ++guesses;
                CHECK(n.find(name) != std::string::npos);
            }
        }
        CHECK(guesses == 2);  // the seconds word and the place, each once
    }
    // The float floors are watched only, whatever word steps (an AS frame too) until a run shows their clock.
    CHECK(PlatformSync::WatchOnly("Obj_WaterTemple_FloatFloor_A_01"));
    // Phase 2 (design-looping-movers-phase-0143): the hookshot float floor is lined up by its waits, never on the clock.
    CHECK(IsDriver("Obj_WaterTemple_FloatFloor_HookShot_A_02"));
    CHECK(PlatformSync::WatchOnly("Obj_WaterTemple_FloatFloor_HookShot_A_02"));
    CHECK_FALSE(PlatformSync::WatchOnly("Obj_FireTemple_MoveFloor_A_01"));
}

TEST_CASE("platforms: the move-to node is found for the log, and none of its words is a clock (floor-phase)") {
    Memory m;
    const std::uint64_t node = 0x0000021000030000ull;
    m.words[kActor + 0x270] = node;
    m.words[node] = kMain + GroundNode::kMoveToVtable;
    m.words[node + 8] = kActor;
    const GroundNode::ReadWord read = [&m](std::uint64_t a) { return m(a); };
    const auto hit = GroundNode::Find(read, kActor, kMain);
    REQUIRE(hit);
    CHECK(hit->region == kRegionMoveToNode);
    CHECK(Where(Key(kRegionMoveToNode, 0xf8)) == "moveto-node+0xf8");
    // A word that steps at 2 pi over the word 48 bytes before it is still no wave phase in this node.
    const Floats floats{{Key(kRegionMoveToNode, 0xc8), 18.0f}, {Key(kRegionMoveToNode, 0xf8), 1.0f}};
    CHECK_FALSE(WavePhaseCycle(floats, Key(kRegionMoveToNode, 0xf8), kTwoPi / 18.0f));
    CHECK_FALSE(ClockFinder::Trusted(Key(kRegionMoveToNode, 0xf8), false));
}

namespace {

// floor-place (PR #404): a Fire Temple floor that its own AI runs back and forth on x between \`low\` and \`high\` at
// \`speed\` (metres a second, signed) from its room's load, as Geno's capture shows (x 19.3 at load, 33.2 ten seconds
// on). Its place is the actor's own words (+0x31c x, +0x320 y, +0x324 z); our place writes go through Out::places.
struct RunFloor {
    std::uint8_t self = 1;
    float x = 19.3f;
    float speed = 1.4f;
    float low = 19.3f;
    float high = 40.0f;
    std::uint64_t address = 0x1000;
    bool holds = true;    // the game keeps our put (false: its own run puts it back at once)
    bool frozen = false;  // our game stands still (a pause menu)
    bool loaded = true;   // false: our room is not loaded yet (no driver)
    std::optional<proto::Vec3> link;  // our Link (default: 6 m off the floor, not on it)
    PlatformSync sync;
    std::vector<proto::Message> sent;
    std::vector<std::string> notes;
    std::size_t puts = 0;
    std::size_t ticks_sent = 0;
    std::vector<std::pair<std::uint64_t, proto::PlatformClock>> inbox;  // in flight to us: (arrives at, message)

    void Step(float dt) {
        if (frozen || !loaded) {
            return;
        }
        x += speed * dt;
        if (x >= high) {
            x = high - (x - high);
            speed = -speed;
        } else if (x <= low) {
            x = low + (low - x);
            speed = -speed;
        }
    }
    void Tick(std::uint64_t time_us) {
        const proto::Vec3 at{x, 104.5f, 27.8f};
        // design-looping-movers-phase-0143 P3: the place path is the spikes' since (the Fire floors: CounterSync).
        std::vector<PlatformSync::Driver> drivers{{address, kHash, "Obj_MoveSpike_A_01", at, std::nullopt}};
        if (!loaded) {
            drivers.clear();  // in the scene, another room: the spike's actor is not there
        }
        PlatformSync::Out out;
        sync.Tick("IceCavern", self, time_us, time_us + 10'000'000, drivers,
                  link.value_or(proto::Vec3{30.0f, 104.5f, 33.8f}),
                  [this](const PlatformSync::Driver&) {
                      return std::map<std::uint64_t, std::uint64_t>{{Key(0, 0x318), Bits(0.0f, x)},
                                                                    {Key(0, 0x320), Bits(104.5f, 27.8f)}};
                  },
                  false, out);
        for (auto& m : out.send) {
            auto pc = std::get<proto::PlatformClock>(m);
            pc.player_number = self;
            ticks_sent += pc.ticks.size();
            sent.push_back(pc);
        }
        CHECK(out.writes.empty());  // never a word write: the place goes through the game's setter
        for (const auto& p : out.places) {
            CHECK(p.hash == kHash);
            CHECK(p.address == address);
            CHECK(p.position[1] == doctest::Approx(104.5f));
            CHECK(p.position[2] == doctest::Approx(27.8f));
            ++puts;
            if (holds) {
                x = p.position[0];
            }
        }
        notes.insert(notes.end(), out.notes.begin(), out.notes.end());
    }
    bool Noted(const std::string& text) const {
        for (const auto& n : notes) {
            if (n.find(text) != std::string::npos) {
                return true;
            }
        }
        return false;
    }
};

// Two games, 50 ms a step; what each sends reaches the other \`delay_ms\` later.
void PlayFloors(RunFloor& a, RunFloor& b, std::uint64_t& time_us, std::uint64_t ms, std::uint64_t delay_ms = 80) {
    for (std::uint64_t t = 0; t < ms; t += 50) {
        time_us += 50 * kMs;
        a.Step(0.05f);
        b.Step(0.05f);
        a.Tick(time_us);
        b.Tick(time_us);
        for (auto& m : a.sent) {
            b.inbox.emplace_back(time_us + delay_ms * kMs, std::get<proto::PlatformClock>(m));
        }
        for (auto& m : b.sent) {
            a.inbox.emplace_back(time_us + delay_ms * kMs, std::get<proto::PlatformClock>(m));
        }
        a.sent.clear();
        b.sent.clear();
        for (RunFloor* g : {&a, &b}) {
            std::erase_if(g->inbox, [&](const auto& m) {
                if (m.first > time_us) {
                    return false;
                }
                g->sync.Receive(m.second);
                return true;
            });
        }
    }
}

// How far apart the two floors are on their track, the same way round (a floor's place and way: 0 .. 2 x length).
float TrackGap(const RunFloor& a, const RunFloor& b) {
    const float length = a.high - a.low;
    const auto s = [length](const RunFloor& f) { return f.speed > 0 ? f.x - f.low : 2 * length - (f.x - f.low); };
    const float d = std::fabs(s(a) - s(b));
    return std::min(d, 2 * length - d);
}

}  // namespace

TEST_CASE("platforms: the spikes take the place path, the Fire Temple floors no longer, nothing else does (P3)") {
    // design-looping-movers-phase-0143 P3: Obj_MoveSpike_* in every scene; the Fire floors' waits are CounterSync's.
    CHECK(PlatformSync::FreeRunFloor("IceCavern", "Obj_MoveSpike_A_01"));
    CHECK(PlatformSync::FreeRunFloor("IceCavern", "Obj_MoveSpike_A_02"));
    CHECK(PlatformSync::FreeRunFloor("DodongoCavern", "Obj_MoveSpike_A_01"));
    CHECK_FALSE(PlatformSync::FreeRunFloor("FireTemple", "Obj_FireTemple_MoveFloor_A_01"));
    CHECK_FALSE(PlatformSync::FreeRunFloor("FireTemple", "Obj_FireTemple_MoveFloor_A_02"));
    CHECK_FALSE(PlatformSync::FreeRunFloor("InsideTheDekuTree", "Obj_Deku_MoveFloor_A_01"));  // its WaveLoop's phase
    CHECK_FALSE(PlatformSync::FreeRunFloor("DodongoCavern", "Obj_DodongoCave_MoveFloor_A_01"));  // a switch's lift
    CHECK_FALSE(PlatformSync::FreeRunFloor("FireTemple", "GroundControlActor_Rotate"));
    // The owner's place, carried on by server time; never from a tick too old (the floor may have turned since), a
    // cycle, or a key that is not the actor's place.
    const proto::PlatformTick tick{kHash, Key(kRegionActor, PlatformSync::kActorPlace), 25.0f, 1.4f, 0.0f};
    int axis = -1;
    REQUIRE(PlatformSync::FloorWant(tick, 1'000'000, 1'500'000, &axis).has_value());
    CHECK(*PlatformSync::FloorWant(tick, 1'000'000, 1'500'000) == doctest::Approx(25.7f));
    CHECK(axis == 0);
    CHECK_FALSE(PlatformSync::FloorWant(tick, 1'000'000, 1'000'000 + PlatformSync::kFloorFreshUs + 1).has_value());
    proto::PlatformTick z = tick;
    z.key = Key(kRegionActor, PlatformSync::kActorPlace + 8);
    CHECK(PlatformSync::FloorWant(z, 1'000'000, 1'000'000, &axis).has_value());
    CHECK(axis == 2);
    proto::PlatformTick looped = tick;
    looped.cycle = 18.0f;
    CHECK_FALSE(PlatformSync::FloorWant(looped, 1'000'000, 1'000'000).has_value());
    proto::PlatformTick other = tick;
    other.key = Key(2, 0x1d8);
    CHECK_FALSE(PlatformSync::FloorWant(other, 1'000'000, 1'000'000).has_value());
}

TEST_CASE("platforms: a Fire Temple floor is put where the owner's is and stays in step over its turns (floor-place)") {
    // Geno's capture, case 1: the same floor at x 31.4 in A and 19.3 in B (each game's room loaded at another time).
    RunFloor a;
    RunFloor b;
    a.self = 1;
    b.self = 2;
    a.x = 25.0f;
    b.x = 31.0f;  // 6 m on, running the same way
    std::uint64_t time = 1'000'000;
    PlayFloors(a, b, time, 4000);
    CHECK(b.puts == 0);  // no end of the track seen yet: nothing is put (it could land past a turn)
    PlayFloors(a, b, time, 36'000);
    CHECK(a.puts == 0);  // the owner (the lower number)
    CHECK(b.puts >= 1);
    CHECK(b.puts <= 3);
    CHECK(TrackGap(a, b) <= PlatformSync::kFloorApartM);
    CHECK(b.Noted("our put held"));
    CHECK(b.Noted("in step with player 1's floor"));
    CHECK_FALSE(b.Noted("did not hold"));
    const std::size_t puts = b.puts;
    PlayFloors(a, b, time, 60'000);  // four turns on: the two own runs stay together with no more puts
    CHECK(b.puts == puts);
    CHECK(TrackGap(a, b) <= PlatformSync::kFloorApartM);
    for (const RunFloor* g : {&a, &b}) {
        CHECK(g->x >= g->low - 0.01f);  // never put past an end of its track
        CHECK(g->x <= g->high + 0.01f);
    }
}

TEST_CASE("platforms: a spike lines up by its place, a reflect mid-track is no end, LICHII_COOP_SPIKES=0 leaves it (P3)") {
    // design-looping-movers-phase-0143 P3: an Ice Cavern spike, 5 m/s on a 12 m rail, no wait at its ends; game 2's
    // room loaded 1.2 s after game 1's (6 m on).
    for (const bool on : {true, false}) {
        CAPTURE(on);
        RunFloor a;
        RunFloor b;
        a.self = 1;
        b.self = 2;
        for (RunFloor* g : {&a, &b}) {
            g->low = 0.0f;
            g->high = 12.0f;
            g->speed = 5.0f;
            g->sync.SetSpikes(on);
        }
        a.x = 2.0f;
        b.x = 8.0f;
        std::uint64_t time = 1'000'000;
        PlayFloors(a, b, time, 20'000);
        if (!on) {
            CHECK(a.puts + b.puts == 0);  // per game, as before P3
            CHECK(a.ticks_sent + b.ticks_sent == 0);
            CHECK_FALSE(b.Noted("spikes guess"));
            continue;
        }
        CHECK(b.Noted("spikes guess"));  // the guess, logged once a spike
        CHECK(a.puts == 0);              // the owner (the lower number)
        CHECK(b.puts >= 1);
        CHECK(TrackGap(a, b) <= PlatformSync::kFloorApartM);
        // A guarded hit reflects game 2's spike at x 6 on its way up (TempReverse): no end of its rail.
        for (int i = 0; i < 400 && !(b.speed > 0.0f && b.x > 5.5f && b.x < 6.5f); ++i) {
            PlayFloors(a, b, time, 50);
        }
        REQUIRE(b.speed > 0.0f);
        b.speed = -b.speed;
        PlayFloors(a, b, time, 30'000);
        CHECK(TrackGap(a, b) <= PlatformSync::kFloorApartM);  // lined up again
        for (const RunFloor* g : {&a, &b}) {
            CHECK(g->x >= g->low - 0.01f);  // never put past an end of its rail
            CHECK(g->x <= g->high + 0.01f);
        }
    }
}

TEST_CASE("platforms: floors half a loop apart (never the same way) are lined up through the owner's turn (floor-place)") {
    RunFloor a;
    RunFloor b;
    a.self = 1;
    b.self = 2;
    a.x = 25.0f;
    b.x = 34.3f;
    b.speed = -1.4f;  // the mirror of A's: half a loop on, so the two never run the same way
    std::uint64_t time = 1'000'000;
    PlayFloors(a, b, time, 70'000);
    CHECK(b.Noted("the other way round as the owner's nears its turn"));
    CHECK(b.puts >= 2);  // mirrored as A's nears its turn, then exactly in step on the same way
    CHECK(b.puts <= 3);
    CHECK(TrackGap(a, b) <= PlatformSync::kFloorApartM);
    const std::size_t puts = b.puts;
    PlayFloors(a, b, time, 30'000);
    CHECK(b.puts == puts);
    CHECK(TrackGap(a, b) <= PlatformSync::kFloorApartM);
}

TEST_CASE("platforms: a floor put the game does not keep is tried kMaxNoHold times, then left alone (floor-place)") {
    RunFloor a;
    RunFloor b;
    a.self = 1;
    b.self = 2;
    a.x = 25.0f;
    b.x = 31.0f;
    b.holds = false;  // the game puts it back on its own run at once
    std::uint64_t time = 1'000'000;
    PlayFloors(a, b, time, 30'000);
    CHECK(b.puts == static_cast<std::size_t>(PlatformSync::kMaxNoHold));
    CHECK(b.Noted("our put did not hold (4 in a row)"));
    CHECK(b.Noted("its place does not hold: stopped lining it up"));
}

TEST_CASE("platforms: no floor put while our Link rides it, in step once he is off (floor-place, #194)") {
    RunFloor a;
    RunFloor b;
    a.self = 1;
    b.self = 2;
    a.x = 25.0f;
    b.x = 31.0f;
    b.link = proto::Vec3{b.x, 104.6f, 27.8f};
    std::uint64_t time = 1'000'000;
    for (int i = 0; i < 400; ++i) {  // he rides along with it for 40 s
        PlayFloors(a, b, time, 100);
        b.link = proto::Vec3{b.x, 104.6f, 27.8f};
    }
    CHECK(b.puts == 0);
    CHECK(b.Noted("our Link rides it"));
    b.link.reset();  // off it
    PlayFloors(a, b, time, 40'000);
    CHECK(b.puts >= 1);
    CHECK(TrackGap(a, b) <= PlatformSync::kFloorApartM);
}

TEST_CASE("platforms: a game whose room loads after the other's lines up first, even with the lower number (floor-place)") {
    // Geno's rejoin: B's floors after its room loaded again stood where its first load had them at the same time
    // since the load. The game that comes later must follow the running floor, not pull it back to its fresh start.
    RunFloor a;
    RunFloor b;
    a.self = 1;  // the host comes into the room later
    b.self = 2;
    a.loaded = false;
    b.x = 30.0f;
    std::uint64_t time = 1'000'000;
    PlayFloors(a, b, time, 3000);  // B alone: it leads and sends
    a.loaded = true;
    a.x = 19.3f;  // A's room loads: its floor at the start pose
    PlayFloors(a, b, time, 40'000);
    CHECK(a.Noted("another game's runs already, lined up with it first"));
    CHECK(b.puts == 0);
    CHECK(a.puts >= 1);
    CHECK(TrackGap(a, b) <= PlatformSync::kFloorApartM);
    PlayFloors(a, b, time, 30'000);  // now in step, the lower number leads again: nothing moves
    CHECK(TrackGap(a, b) <= PlatformSync::kFloorApartM);
}

TEST_CASE("platforms: a floor that stands sends nothing and is not put (floor-place, #35)") {
    RunFloor a;
    RunFloor b;
    a.self = 1;
    b.self = 2;
    a.x = 25.0f;
    b.x = 31.0f;
    b.frozen = true;  // B's pause menu
    std::uint64_t time = 1'000'000;
    PlayFloors(a, b, time, 20'000);
    CHECK(b.puts == 0);
    CHECK(a.ticks_sent > 0);
    a.frozen = true;  // A's pause menu too: neither sends, neither is put
    PlayFloors(a, b, time, 1000);
    const std::size_t sent = a.ticks_sent;
    PlayFloors(a, b, time, 5000);
    CHECK(a.ticks_sent == sent);
    CHECK(b.ticks_sent == 0);
    CHECK(a.puts == 0);
    CHECK(b.puts == 0);
}

TEST_CASE("platforms: a lower number with no clock of its own follows the game that sends one (floor-phase-3, NEXT2-80)") {
    // NEXT2-80: the host (player 1) never found a driver's clock, the guest (player 2) sent it. Counted as owner by
    // its number, the host neither sent nor followed.
    PlatformSync sync;
    proto::PlatformClock m;
    m.player_number = 2;
    m.scene = "DodongoCavern";
    m.server_time_us = 11'000'000;
    m.ticks.push_back({kHash, kClockKey, 3.0f, 30.0f, 0.0f});
    Game g;
    g.Tick(1'000'000);  // the scene is ours now
    g.sync.Receive(m);
    CHECK(g.sync.OwnerOf(kHash, 1, 11'100'000, true) == 1);   // a clock of our own: the lowest number leads
    CHECK(g.sync.OwnerOf(kHash, 1, 11'100'000, false) == 2);  // none: we follow the one that sends
    CHECK(g.sync.OwnerOf(kHash, 1, 11'100'000 + PlatformSync::kOwnerQuietUs + 1, false) == 1);  // nobody sends
}

TEST_CASE("platforms: the step across our own write is not judged as the game's (floor-phase-2)") {
    // A follower's write puts a wave phase back (the owner is behind). Judged as the game's own step, the word was
    // dropped as "went back other than by looping" and the follower stopped lining it up.
    // [[maybe_unused]]: gcc 13 calls a constant read only inside the lambda "set but not used" (it is not captured).
    [[maybe_unused]] constexpr std::uint64_t cycle_key = Key(3, 0x1a8);
    constexpr std::uint64_t phase_key = Key(3, 0x1a8 + kWavePhaseFromCycle);
    const float step = kTwoPi / 18.0f * 0.25f;
    const auto run = [&](bool tell) {
        ClockFinder f;
        float v = 1.0f;
        std::uint64_t at = 1'000'000;
        for (int i = 0; i < 5; ++i, v += step, at += 250'000) {
            f.Add(at, Floats{{cycle_key, 18.0f}, {phase_key, v}});
        }
        v = 0.5f;  // our write
        if (tell) {
            f.Wrote(phase_key);
        }
        for (int i = 0; i < 5; ++i, v += step, at += 250'000) {
            f.Add(at, Floats{{cycle_key, 18.0f}, {phase_key, v}});
        }
        return std::make_pair(f.Banned(phase_key), f.Found());
    };
    const auto [banned_told, found_told] = run(true);
    CHECK_FALSE(banned_told);
    REQUIRE(found_told.has_value());
    CHECK(found_told->key == phase_key);
    const auto [banned_untold, found_untold] = run(false);
    CHECK(banned_untold);  // the old rule, had nobody said the step was ours
    CHECK_FALSE(found_untold.has_value());
}

namespace {
// A spike's ExecuteRailMove node, reached from its actor as an AI node is (actor > AI component > graph's nodes): its
// [+8] the graph instance, [[+8] + 8] + 0x1f0 the actor.
struct AiNodeWorld {
    Memory m;
    std::uint64_t component = 0x0000021000010000ull;
    std::uint64_t list = 0x0000021000020000ull;
    std::uint64_t node = 0x0000021000030000ull;
    std::uint64_t other = 0x0000021000040000ull;  // another spike's node, met first
    std::uint64_t graph = 0x0000021000050000ull;
    std::uint64_t mid = 0x0000021000060000ull;
    std::uint64_t other_graph = 0x0000021000070000ull;
    std::uint64_t other_mid = 0x0000021000080000ull;
    explicit AiNodeWorld(std::uint64_t vtable) {
        m.words[kActor + 0x48] = component;
        m.words[component + 0x30] = list;
        m.words[list + 0x8] = other;
        m.words[list + 0x10] = node;
        m.words[other] = kMain + vtable;
        m.words[other + 8] = other_graph;
        m.words[other_graph + 8] = other_mid;
        m.words[other_mid + 0x1f0] = 0x0000021000009000ull;
        m.words[node] = kMain + vtable;
        m.words[node + 8] = graph;
        m.words[graph + 8] = mid;
        m.words[mid + 0x1f0] = kActor;
    }
    void SetFloat(std::uint64_t at, float v) {
        std::uint32_t bits = 0;
        std::memcpy(&bits, &v, 4);
        std::uint64_t& w = m.words[node + (at & ~std::uint64_t{7})];
        if ((at & 7) == 0) {
            w = (w & 0xffffffff00000000ull) | bits;
        } else {
            w = (w & 0xffffffffull) | (static_cast<std::uint64_t>(bits) << 32);
        }
    }
};
}  // namespace

TEST_CASE("platforms: design-looping-movers-phase-0143 P0: an AI node is found from its actor by its class") {
    AiNodeWorld w(CoopMoverProbe::kRailMoveVtable);
    const GroundNode::ReadWord read = [&w](std::uint64_t a) { return w.m(a); };
    const auto hit = GroundNode::Find(read, kActor, kMain, nullptr, CoopMoverProbe::kRailMoveVtable);
    REQUIRE(hit);
    CHECK(hit->node == w.node);  // not the other spike's
    CHECK(hit->region == GroundNode::kRegionAiNode);
    CHECK(GroundNode::IsAiNodeOf(read, w.node, kActor, kMain, CoopMoverProbe::kRailMoveVtable));
    CHECK_FALSE(GroundNode::IsAiNodeOf(read, w.other, kActor, kMain, CoopMoverProbe::kRailMoveVtable));
    CHECK_FALSE(GroundNode::IsAiNodeOf(read, w.node, kActor, kMain, CoopMoverProbe::kRockSpawnVtable));
    CHECK_FALSE(GroundNode::Find(read, kActor, kMain));  // the GroundControl search never takes it
    CHECK_FALSE(GroundNode::Find(read, kActor, kMain, nullptr, CoopMoverProbe::kRockSpawnVtable));
}

TEST_CASE("platforms: design-looping-movers-phase-0143 P0: the spike probe finds the node, its stepping words and a turn") {
    AiNodeWorld w(CoopMoverProbe::kRailMoveVtable);
    const GroundNode::ReadWord read = [&w](std::uint64_t a) { return w.m(a); };
    CoopMoverProbe::Probe probe;
    const std::vector<CoopMoverProbe::Actor> actors{{kActor, "Obj_MoveSpike_A_01", 0x1234}};
    std::vector<std::string> lines;
    float progress = 0.0f;
    float way = 1.0f;
    std::uint64_t now = 1'000'000;
    for (int look = 0; look < 80; ++look, now += CoopMoverProbe::kLookEveryUs) {
        progress += way * 0.05f;  // a rail progress word stepping steadily
        if (progress >= 0.6f) {
            way = -1.0f;  // the spike turns
        }
        w.SetFloat(0x84, progress);
        w.SetFloat(0x90, 3.0f);  // a word that stands still
        for (auto& l : probe.Look(read, kMain, "IceCavern", now, actors)) {
            lines.push_back(std::move(l));
        }
    }
    const auto has = [&lines](const char* what) {
        return std::any_of(lines.begin(), lines.end(), [what](const std::string& l) { return l.find(what) != std::string::npos; });
    };
    CHECK(has("Obj_MoveSpike_A_01 0000000000001234: its ExecuteRailMove node at 0x21000030000"));
    CHECK(has("stepping (a guess, watched): +0x84"));
    CHECK(has("turn at +0x84"));
    CHECK_FALSE(has("+0x90"));
    CHECK(lines.size() <= CoopMoverProbe::kLinesPerKind);
    // Writes nothing: the node's words are only the ones this test put there.
    CHECK(w.m.words.size() == AiNodeWorld(CoopMoverProbe::kRailMoveVtable).m.words.size() + 2);
}

TEST_CASE("platforms: design-looping-movers-phase-0143 P0: the rock spawner's timer wraps, rocks made, 8 lines at most") {
    AiNodeWorld w(CoopMoverProbe::kRockSpawnVtable);
    const GroundNode::ReadWord read = [&w](std::uint64_t a) { return w.m(a); };
    CoopMoverProbe::Probe probe;
    std::vector<CoopMoverProbe::Actor> actors{{kActor, "RollingRockSpawnActor_DeathMountainTrail", 0x77}};
    std::vector<std::string> lines;
    float timer = 0.0f;
    std::uint64_t now = 1'000'000;
    int made = 0;
    for (int look = 0; look < 400; ++look, now += CoopMoverProbe::kLookEveryUs) {
        timer += 15.0f;  // 15 frames a look
        if (timer >= 450.0f) {
            timer = 0.0f;  // 7.5 s: a rock
            actors.push_back({0x0000021000100000ull + 0x1000ull * static_cast<std::uint64_t>(++made), "Obj_RollingRock_A_02", 0});
        }
        w.SetFloat(0x40, timer);
        for (auto& l : probe.Look(read, kMain, "DeathMountainTrail", now, actors)) {
            lines.push_back(std::move(l));
        }
    }
    const auto count = [&lines](const char* what) {
        return std::count_if(lines.begin(), lines.end(), [what](const std::string& l) { return l.find(what) != std::string::npos; });
    };
    CHECK(count("its ExecuteRollingRockSpawnActorControl node") == 1);
    CHECK(count("+0x40 wraps") >= 2);
    CHECK(count("7.50 s since its last wrap") >= 1);
    CHECK(count("rock made: Obj_RollingRock_A_02, 7.50 s since the last") >= 1);
    CHECK(lines.size() == CoopMoverProbe::kLinesPerKind);  // the cap, then quiet
    CHECK(probe.Full() == false);  // (the spike kind has none here)
    // A new scene starts the count again.
    CHECK_FALSE(probe.Look(read, kMain, "Other", now + 1'000'000, {}).size() > 0);
}

// sync-smoothness P4 (design-sync-smoothness-0152, C5): a follower a little off glides into step, never a step.
TEST_CASE("platforms: a follower 0.3 s behind glides level with no step, 2 s behind is one write (sync-smoothness P4)") {
    for (const float behind : {0.3f, -0.3f}) {
        Game a;
        Game b;
        a.self = 1;
        b.self = 2;
        a.clock = 10.0f;
        b.clock = 10.0f - behind;
        std::uint64_t time = 0;
        a.Tick(time);
        // 60 frames a second; the walk (Tick) runs every second one, as in game.
        constexpr float kFrame = 1.0f / 60.0f;
        const float normal = kFrame * a.rate;
        float biggest = 0.0f;
        float smallest = 1.0f;
        std::uint64_t first_write_us = 0;
        std::uint64_t level_us = 0;
        for (int i = 1; i <= 300; ++i) {
            time = static_cast<std::uint64_t>(i) * 1'000'000 / 60;
            const float before = b.clock;
            const std::size_t writes = b.sync.Writes();
            for (Game* g : {&a, &b}) {
                g->Step(kFrame);
                i % 2 == 0 ? g->Tick(time) : g->Frame(time);
            }
            for (const auto& m : a.sent) {
                auto pc = std::get<proto::PlatformClock>(m);
                pc.player_number = 1;
                b.sync.Receive(pc);
            }
            a.sent.clear();
            b.sent.clear();
            if (b.sync.Writes() > writes && first_write_us == 0) {
                first_write_us = time;
            }
            biggest = std::max(biggest, b.clock - before);
            smallest = std::min(smallest, b.clock - before);
            if (first_write_us != 0 && level_us == 0 && std::fabs(a.clock - b.clock) <= PlatformSync::kGlideFromS) {
                level_us = time;
            }
        }
        CHECK(first_write_us != 0);
        CHECK(smallest > 0.0f);                   // the clock always runs on
        CHECK(biggest <= 1.5f * normal + 1e-4f);  // never more than 50 % faster
        CHECK(smallest >= 0.5f * normal - 1e-4f);  // never more than 50 % slower
        CHECK(level_us != 0);
        CHECK(level_us - first_write_us <= 700 * kMs);
        CHECK(std::fabs(a.clock - b.clock) <= PlatformSync::kGlideFromS);
        bool glides = false;
        for (const auto& n : b.notes) {
            glides = glides || n.find("glides") != std::string::npos;
        }
        CHECK(glides);
    }
    Game a;
    Game b;
    a.self = 1;
    b.self = 2;
    a.clock = 10.0f;
    b.clock = 8.0f;  // 2 s behind: one write
    std::uint64_t time = 0;
    a.Tick(time);
    Play(a, b, time, 4000);
    CHECK(b.sync.Writes() == 1);
    CHECK(std::fabs(a.clock - b.clock) <= PlatformSync::kGlideFromS);
}

TEST_CASE("platforms: a glide round the loop takes the short way and stays in the loop (sync-smoothness P4)") {
    Game a;
    Game b;
    a.self = 1;
    b.self = 2;
    a.cycle = 4.0f;
    b.cycle = 4.0f;
    a.clock = 0.1f;
    b.clock = 3.8f;  // 0.3 s behind across the loop
    std::uint64_t time = 0;
    a.Tick(time);
    Play(a, b, time, 3000);
    CHECK(DriftSeconds(b.clock, a.clock, 1.0f, 4.0f) <= PlatformSync::kGlideFromS);
    CHECK(b.clock >= 0.0f);
    CHECK(b.clock < 4.0f);
}

TEST_CASE("platforms: a nudge never takes the word over the loop's end or start (sync-smoothness P4)") {
    for (const float ahead : {0.3f, -0.3f}) {
        Game b;
        b.self = 2;
        b.cycle = 4.0f;
        std::uint64_t time = 0;
        std::size_t glides = 0;
        // Off by `ahead` again and again, the owner's loop estimated 0.05 short: every place in the loop is met.
        for (int i = 0; i < 3000; ++i) {
            time += 1'000'000 / 60;
            b.Step(1.0f / 60.0f);
            if (i % 40 == 0) {
                proto::PlatformClock pc;
                pc.player_number = 1;
                pc.scene = "DodongoCavern";
                pc.server_time_us = time + 10'000'000;
                pc.ticks.push_back({kHash, kClockKey, std::fmod(b.clock - ahead + 3.95f, 3.95f), 1.0f, 3.95f});
                b.sync.Receive(pc);
            }
            const float before = b.clock;
            const std::size_t writes = b.sync.Writes();
            b.Tick(time);
            if (b.sync.Writes() > writes) {
                ++glides;
                CHECK(std::fabs(b.clock - before) < 0.02f);
            }
        }
        CHECK(glides > 100);
    }
}

TEST_CASE("platforms: nudges the game takes back each time are stopped (sync-smoothness P4)") {
    Game a;
    Game b;
    a.self = 1;
    b.self = 2;
    b.clock = 0.5f;  // half a second off: a glide
    std::uint64_t time = 0;
    for (int i = 0; i < 400; ++i) {
        time += 50 * kMs;
        a.Step(0.05f);
        b.Step(0.05f);
        a.Tick(time);
        const float before = b.clock;
        b.Tick(time);
        b.clock = before;  // taken back
        for (auto& m : a.sent) {
            auto pc = std::get<proto::PlatformClock>(m);
            pc.player_number = 1;
            b.sync.Receive(pc);
        }
        a.sent.clear();
        b.sent.clear();
    }
    CHECK(b.sync.Writes() > 0);
    CHECK(b.sync.Writes() < 100);  // it gave up: no nudge a frame for the whole 20 s
    bool stopped = false;
    for (const auto& n : b.notes) {
        stopped = stopped || n.find("nudges of as-frame do not hold") != std::string::npos;
    }
    CHECK(stopped);
}
