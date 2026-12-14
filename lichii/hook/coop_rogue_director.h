// SPDX-License-Identifier: GPL-3.0-or-later
//
// Trial of Courage (code prefix rogue), P1 build-rogue-p1-waves: the wave director (coord
// reports/design-rogue-hordes.md section 3 "coop_rogue_director", 4.1, 4.4 and phase 1; appendix B). Pure: no game, no
// emulator, no clock of its own (every call is given "now" in ms), so every rule is unit-tested
// (tests/lichii/rogue_director_test.cpp).
//
// The run's owner game (solo: ours; a session: the host's) plans each wave with CoopRogueWaves::Plan(seed, wave,
// players) and hands its entries, a pulse at a time, to P0's made list (CoopRogueSpawn::Spawner::AddRun), which
// finds the spot and asks the spawn director. The wave number is the run's clock (WaveAt: it never waits for kills).
// Entries not asked when a wave ends go in front of the next wave's (one wave's worth; older ones are dropped and
// logged). made_index counts the current wave's entries bound (written at bind only, design 4.4: a new host makes an
// ask the old one had not bound). A death counts once per key (Died): its experience goes to the party pool.
//
// The run itself is design-rogue-core's (coop_rogue_run.h); its module publishes what this side needs (RunView),
// and takes the kills back (TakeKills). Mode off (no run): RunOn() is one atomic load that says false; nothing else
// here is reached.
//
// design-rogue-field-arena F2 (shares): in a circle arena with players together every game runs a director on the
// same plan and queues only its share (CoopRogueArena::Mine: entry i is ours when i mod n is our rank; the share is
// taken at each wave's plan, the roster as it stood then). Solo and a sealed room: share {0, 1} = today's rule.
#pragma once

#include <cstddef>
#include <cstdint>
#include <deque>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "coop_rogue_arena.h"
#include "coop_rogue_waves.h"

namespace CoopRogueDirector {

// ---- the run, as the run's module publishes it (any thread) ----
struct RunView {
    bool on = false;      // a run is in any state but idle (the kill gate's rule: no story count moves)
    bool waves = false;   // the run is in its waves: the director makes enemies
    bool owner = true;    // our game owns the run (solo, or the host); false: a mirror (makes nothing)
    std::uint32_t run_id = 0;
    std::uint64_t seed = 0;
    std::uint16_t wave = 0;
    std::uint8_t arena = 0;
    std::uint8_t players = 1;  // the party when the countdown began (at least 1)
    // F2: our share now (the roster: players in the arena by trial_me, by player number); solo / sealed: {0, 1}.
    CoopRogueArena::Share share{};
    bool operator==(const RunView&) const = default;
};
void Publish(const RunView& view);
RunView Current();
// Whether a run is on (one atomic load).
bool RunOn();

// ---- kills: the objects' side posts, the run's module takes (any thread) ----
struct Kill {
    std::uint8_t kind = 0;   // index into CoopRogueWaves::kKinds
    bool elite = false;      // (P2)
    std::uint16_t wave = 0;  // the wave it was made in
    std::uint32_t xp = 0;    // CoopRogueWaves::XpOf
    bool operator==(const Kill&) const = default;
};
void PostKill(const Kill& kill);
std::vector<Kill> TakeKills();
// Forgets what was posted and not taken (a run's end).
void DropKills();

// The wave of the run's clock (waves state, ms since wave 1 began): 1 + elapsed / wave_ms.
std::uint16_t WaveAt(std::uint32_t elapsed_ms);

// The caps (appendix B as amended by design-rogue-field-arena 8). A game makes only while all three are under.
// kAwakeCap: rogue enemies awake in a game's walk (the frame cap N2: 18 until measured, Horde::kMostAlive).
// kOwnCap: an owner's own moving rogue enemies (the sample cap N6: floor(200 / per-enemy samples a second); the
// per-enemy rate is not measured yet: 25 a second taken (docs/objects.md :452 says 20-30) -> 8; logged as a guess).
// kTotalCap: a session's rogue ids, 64. Solo has no server: only the awake cap holds there.
inline constexpr std::size_t kAwakeCap = CoopRogueWaves::kWaveRules.live_cap;
inline constexpr unsigned kOwnSampleBudget = 200;
inline constexpr unsigned kSamplesPerEnemyGuess = 25;
inline constexpr std::size_t kOwnCap = kOwnSampleBudget / kSamplesPerEnemyGuess;
inline constexpr std::size_t kTotalCap = 64;
struct Caps {
    std::size_t awake = kAwakeCap;
    std::size_t own = kAwakeCap;
    std::size_t total = kAwakeCap;
};
Caps CapsFor(bool session);
struct Counts {
    std::size_t awake = 0;  // rogue enemies awake in our walk (any owner's, the counted rolls too), our unbound asks
    std::size_t own = 0;    // rogue ids we own now: made here or handed over to us (F2 review fix), our unbound asks
    std::size_t total = 0;  // the session's rogue ids not yet removed, our unbound asks (solo: = awake)
};
// design rule 3: a game makes only while every count is under its cap.
inline bool MayMake(const Counts& n, const Caps& c) { return n.awake < c.awake && n.own < c.own && n.total < c.total; }
// The samples a second an owner sends at most for its own cap (sample budget per owner, N6): every own one moving.
inline constexpr unsigned OwnSamplesMost(std::size_t own_cap) {
    return static_cast<unsigned>(own_cap) * kSamplesPerEnemyGuess;
}
static_assert(OwnSamplesMost(kOwnCap) <= kOwnSampleBudget, "the own cap keeps an owner under its sample budget");

// The next kind of the same cost after 'kind' in appendix A's order (phase 1, its first wave reached, not night-only),
// round the table; none: 'kind' itself. Stalchild -> Baby Dodongo.
std::uint8_t DayKind(std::uint8_t kind, std::uint16_t wave);

// One entry handed to the made list: the tag comes back with its bind, give-up or death.
struct Ask {
    std::uint64_t tag = 0;
    std::uint8_t kind = 0;
    bool elite = false;
    std::uint16_t wave = 0;
};

class Director {
public:
    // A given-up ask goes in front again this many times, then it is dropped (a kind the game refuses here).
    static constexpr unsigned kRetries = 1;

    // A new run (seed, the party at its countdown). Forgets everything before.
    void Start(std::uint32_t run_id, std::uint64_t seed, unsigned players);
    // A new host continues the old host's run (design 4.4): the wave's list from Plan again, its first made_index
    // entries already made. Asks the old host had not bound are made again.
    void Resume(std::uint32_t run_id, std::uint64_t seed, std::uint16_t wave, std::uint32_t made_index, unsigned players);
    bool Running() const { return running_; }
    std::uint32_t RunId() const { return run_id_; }

    // Each frame of the run's owner: the run's wave (a higher one plans it: the last wave's line is said, its unasked
    // entries carried in front, older ones dropped) and the players now (the next wave's budget counts them). Every
    // pulse_ms (the first at once), up to per_pulse asks while every count is under its cap.
    // F2: 'share' is ours at this tick (taken when a wave is planned); 'swap_night' (CoopRogueArena::SwapNightKind):
    // a night-only kind is asked as the next kind of the same cost (DayKind), and counted as that kind.
    std::vector<Ask> Tick(std::uint64_t now_ms, std::uint16_t wave, unsigned players, const Counts& live,
                          const Caps& caps, CoopRogueArena::Share share = {}, bool swap_night = false);
    // The made list's word on an ask.
    void Bound(std::uint64_t tag);
    void GaveUp(std::uint64_t tag);
    // A death of one of ours (the made list's tag): its kill, once.
    std::optional<Kill> Died(std::uint64_t tag);
    // F2 rule 3: a bound one of ours went without a death (its owner deleted it asleep, or the game deleted it far
    // away): its entry goes to the front of our share again, to rise in the ring. False for a tag not bound.
    bool Recycle(std::uint64_t tag);
    // A death known by another key (a rogue id's OBJECT_REMOVE dead in a session; bit 63 set apart from tags):
    // counted once per key.
    std::optional<Kill> DiedKey(std::uint64_t key, std::uint8_t kind, bool elite, std::uint16_t wave);
    // The wave an ask was made in (its percents): nothing for a tag not ours.
    std::optional<std::uint16_t> WaveOf(std::uint64_t tag) const;
    // The run's end: the last wave's line and the totals; forgets the run.
    void End();

    std::uint16_t Wave() const { return wave_; }
    std::uint32_t MadeIndex() const { return made_index_; }
    std::size_t Waiting() const { return queue_.size(); }
    std::size_t Asked() const { return asked_.size(); }
    std::uint32_t Kills() const { return kills_; }
    std::uint32_t Recycled() const { return recycled_; }
    CoopRogueArena::Share ShareNow() const { return share_; }
    // The log lines due ("rogue: wave N budget B made M", drops, the end), each once.
    std::vector<std::string> TakeLines();

private:
    struct Entry {
        std::uint8_t kind = 0;
        bool elite = false;
        std::uint16_t wave = 0;
        unsigned tries = 0;
        bool bound = false;
    };
    struct WaveCount {
        unsigned budget = 0;
        unsigned planned = 0;
        unsigned made = 0;
        unsigned recycled = 0;
        unsigned swapped = 0;
        CoopRogueArena::Share share{};
    };
    void PlanWave(std::uint16_t wave, unsigned players, std::uint32_t skip, CoopRogueArena::Share share = {});
    void SayWave(std::uint16_t wave);
    std::optional<Kill> KillOf(const Entry& e);

    bool running_ = false;
    std::uint32_t run_id_ = 0;
    std::uint64_t seed_ = 0;
    std::uint16_t wave_ = 0;
    std::uint32_t made_index_ = 0;
    std::deque<Entry> queue_;
    std::map<std::uint64_t, Entry> asked_;   // tag -> entry, until it dies, goes or the run ends
    std::map<std::uint16_t, WaveCount> waves_;
    std::set<std::uint64_t> counted_;        // keys whose death was counted
    std::uint64_t next_tag_ = 1;
    std::uint64_t pulse_ms_ = 0;
    bool pulsed_ = false;
    std::uint32_t kills_ = 0;
    std::uint32_t xp_ = 0;
    std::uint32_t dropped_ = 0;
    std::uint32_t recycled_ = 0;
    CoopRogueArena::Share share_{};
    std::vector<std::string> lines_;
};

}  // namespace CoopRogueDirector
