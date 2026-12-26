// SPDX-License-Identifier: GPL-3.0-or-later
//
// The Link-side rows in the game (coop_rogue_effects_link_game.h).
#include "coop_rogue_effects_link_game.h"

#include "coop_rogue_aura_game.h"
#include "coop_rogue_combos.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <deque>
#include <map>
#include <mutex>
#include <set>
#include <utility>

#include "common/logging.h"
#include "coop_boss_native.h"
#include "coop_difficulty.h"
#include "coop_life_gauge.h"
#include "coop_link_sound.h"
#include "coop_magic_record.h"
#include "coop_puppet.h"
#include "coop_puppet_sound.h"
#include "coop_pvp_game.h"
#include "coop_rogue_items_game.h"
#include "coop_weapon_look.h"

namespace CoopRogueEffectsLinkGame {
namespace {

namespace bn = CoopBossNative;
namespace rl = CoopRogueEffectsLink;

constexpr std::uint64_t kLifeValue = 0x1c10;  // the Life component's value entry, the life at its +8 (coop_objects.cpp)
constexpr std::uint64_t kLifeMax = 0x1c18;    // its max entry, the max at its +8 (coop_objects.cpp kLifeMax)
constexpr std::uint64_t kLinkXLink = 0x68;    // [actor + 0x270] + 0x68: the xlink holder (coop_link_sound.h)
constexpr std::uint64_t kEffectUser = 0x70;   // ... + 0x70: its ELink user
// Our own block (the game's malloc, once): the asset cell, the handles, the key's text.
constexpr std::uint64_t kAssetAt = 0x00;
constexpr std::uint64_t kHandlesAt = 0x08;    // kHandles handles of 8 bytes: 0 the ward's, the others the looks'
constexpr std::size_t kHandles = 8;
constexpr std::uint64_t kTextAt = 0x50;
constexpr std::size_t kTextMax = 63;
constexpr std::uint64_t kWeaponLookAt = 0xa0;   // CoopWeaponLookGame's room (design-trial-weapon-looks-0144 Q)
constexpr std::uint64_t kSoundHandlesAt = 0x300;  // kSoundHandles handles of 8 bytes (P4: the weapon look's 17 looks,
constexpr std::size_t kSoundHandles = 8;          // two handles each, are before it)
constexpr std::size_t kBlockSize = kSoundHandlesAt + 8 * kSoundHandles;
static_assert(kHandlesAt + 8 * kHandles <= kTextAt && kTextAt + kTextMax + 1 <= kWeaponLookAt &&
              kWeaponLookAt + CoopWeaponLookGame::kSize <= kSoundHandlesAt);
constexpr std::size_t kJobsMax = 16;          // looks waiting (more: the oldest go)
constexpr std::uint64_t kSayEveryHits = 25;   // the Life step's counts said this often

std::uint64_t SteadyMs() {
    return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
                                          std::chrono::steady_clock::now().time_since_epoch())
                                          .count());
}

// The Life step's view (any thread).
std::atomic<std::uint64_t> g_ward_until{0};   // steady ms; 0: no ward
std::atomic<std::uint32_t> g_might{100};
std::atomic<std::uint32_t> g_fortitude{100};
std::atomic<std::uint64_t> g_link_actor{0};
std::atomic<std::int32_t> g_link_carry{0};
std::atomic<std::uint64_t> g_warded{0};       // hits a ward took
std::atomic<std::uint64_t> g_fortified{0};    // enemy hits Fortitude cut
std::atomic<std::uint64_t> g_mighty{0};       // our hits Might raised
std::atomic<std::uint32_t> g_frost{100};       // P2c ice_arrow: our Link's own hits on a frozen enemy
std::atomic<std::uint64_t> g_frosted{0};      // our hits on frozen enemies it raised
std::atomic<bool> g_busy{false};
std::atomic<std::int64_t> g_mp_most{-1};      // -1: not known
// P2 combos: iron_hide's every nth (0: none) and its count of enemy hits, the looks still to start; embrace held for
// the Life step, a killing blow it turned (the Step does the rest), our Link's life as last read (quarters).
std::atomic<std::uint32_t> g_iron_every{0};
std::atomic<std::uint64_t> g_iron_hits{0};
std::atomic<std::uint32_t> g_iron_looks{0};
std::atomic<bool> g_embrace_ready{false};
std::atomic<bool> g_embraced{false};
std::atomic<std::int32_t> g_life_now{0};
// design-trial-cool-abilities-0152 P2 farores_step: the next enemy hit on our Link may be dropped (the Loadout's
// StepReady as of its last Step), and one was (the Step does the rest: Loadout::Stepped).
rl::StepGate g_step;
std::atomic<std::uint32_t> g_hits_taken{0};   // design-trial-momentum-0153: TakeHits

struct Job {
    enum class Kind : std::uint8_t { look, ward_on, ward_off, sound };
    Kind kind = Kind::look;
    std::string key;
};

enum class Pending : std::uint8_t { none, malloc, search, emit, kill, kill_look, kill_sound, nayru_start, nayru_stop, weapon_look };

struct State {
    std::mutex mutex;
    rl::Loadout loadout;
    std::map<std::uint8_t, int> grants;  // aura P3: the grant rows a run's picks own (id, level); the Loadout holds rows
    std::uint64_t block = 0;
    Pending pending = Pending::none;
    bool aura_call = false;  // the call in flight is the upgrade looks' (After routes it there)
    std::deque<Job> jobs;
    std::optional<Job> doing;
    std::uint64_t user = 0;         // the effect (or sound) user the job's key goes to
    rl::Handles<kHandles - 1> looks_on;  // the looks started, on handles 1..kHandles-1
    rl::Handles<kSoundHandles> sounds_on;
    std::size_t slot = 0;           // the handle of the start or kill in flight (its place in the two above)
    bool ward_look = false;         // our ward's look step is done (its key started, or not in the user)
    bool ward_key = false;          // our ward's key is started on handle 0 (killed at its end)
    bool nayru_on = false;          // our start ran on nayru_part
    std::uint64_t nayru_part = 0;
    std::uint64_t ward_until = 0;   // the loadout's, for the timer write
    std::uint64_t link = 0;
    std::uint64_t main = 0;
    std::uint64_t now_ms = 0;
    std::uint64_t magic_at = 0;     // our Link's magic record value (0: not found)
    std::uint64_t magic_link = 0;   // ... found on this actor
    bool momentum_look = false;     // SetMomentumLook
    std::set<std::string> missing;  // keys our user does not have (said once)
    std::set<std::string> missing_sounds;
    CoopWeaponLook::Wants looks{};  // the weapon look's wanted bits a piece (Step)
    std::uint64_t said_warded = 0, said_fortified = 0, said_mighty = 0, said_frosted = 0;
    std::uint64_t looks_said = 0;  // looks started
    std::uint64_t sounds_said = 0;
    // Work left besides the rows': looks or sounds to start, being started, or to be ended on their time.
    bool Working() const { return !jobs.empty() || doing || looks_on.Any() || sounds_on.Any(); }
};

State& TheState() {
    static State s;
    return s;
}

std::uint64_t Pointer(CoopPuppet::Guest& guest, std::uint64_t at) {
    std::uint64_t v = 0;
    return at != 0 && guest.Read(at, &v, sizeof v) ? v : 0;
}

// Our Link's ELink user (kEffectUser) or SLink user (CoopPuppetSound::addr::kXLinkSoundUser).
std::uint64_t LinkUser(CoopPuppet::Guest& guest, std::uint64_t link, std::uint64_t which) {
    const std::uint64_t table = Pointer(guest, link != 0 ? link + bn::addr::kActorComponents : 0);
    const std::uint64_t holder = Pointer(guest, table != 0 ? table + kLinkXLink : 0);
    return Pointer(guest, holder != 0 ? holder + which : 0);
}

std::uint64_t HandleAt(const State& s, bool sound, std::size_t slot) {
    return s.block + (sound ? kSoundHandlesAt + 8 * slot : kHandlesAt + 8 * (slot + 1));
}

// (lock held) The kill of one look or sound of ours. A handle that ended by itself, or whose Link went, is the game's to
// refuse (its serial, coop_puppet_sound.h).
CoopPuppet::Call KillOne(State& s, bool sound, std::size_t slot) {
    CoopPuppet::Call c;
    c.function = s.main + CoopPuppetSound::addr::kKill;
    c.x[0] = HandleAt(s, sound, slot);
    s.slot = slot;
    s.pending = sound ? Pending::kill_sound : Pending::kill_look;
    return c;
}

// Our Link's two Life words (the addresses of now and the most).
std::optional<std::pair<std::uint64_t, std::uint64_t>> LifeWords(CoopPuppet::Guest& guest, std::uint64_t link) {
    const std::uint64_t table = Pointer(guest, link != 0 ? link + bn::addr::kActorComponents : 0);
    const std::uint64_t life = Pointer(guest, table != 0 ? table + bn::addr::kComponentLife : 0);
    const std::uint64_t value = Pointer(guest, life != 0 ? life + kLifeValue : 0);
    const std::uint64_t max = Pointer(guest, life != 0 ? life + kLifeMax : 0);
    if (value == 0 || max == 0) {
        return std::nullopt;
    }
    return std::pair{value + 8, max + 8};
}

// (lock held) The Life step's view, and whether the Step is still wanted. Work left counts too: rows taken or given while
// a look or a sound plays (a run's end) must not put the Step to sleep before it ended them.
void PublishMods(const State& s) {
    const rl::Mods m = s.loadout.mods();
    g_might.store(m.might_pct, std::memory_order_release);
    g_frost.store(m.frost_pct, std::memory_order_release);
    g_fortitude.store(m.fortitude_pct, std::memory_order_release);
    g_iron_every.store(m.iron_every, std::memory_order_release);
    g_step.Publish(s.loadout.StepReady());
    if (!m.embrace) {
        g_embrace_ready.store(false, std::memory_order_release);
    }
    g_busy.store(s.loadout.Busy() || s.Working(), std::memory_order_release);
}

void Push(State& s, Job job) {
    if (s.jobs.size() >= kJobsMax) {
        s.jobs.pop_front();
    }
    s.jobs.push_back(std::move(job));
}

// (lock held) Our vitals now and the orders' writes.
std::optional<rl::Vitals> ReadVitals(State& s, CoopPuppet::Guest& guest) {
    const auto words = LifeWords(guest, s.link);
    rl::Vitals v;
    if (!words || !guest.Read(words->first, &v.life, sizeof v.life) || !guest.Read(words->second, &v.max, sizeof v.max)) {
        return std::nullopt;
    }
    auto read = [&guest](std::uint64_t a, void* out, std::size_t n) { return guest.Read(a, out, n); };
    if (s.magic_link != s.link || (s.magic_at != 0 && !CoopMagicRecord::StillThere(read, s.magic_at))) {
        s.magic_at = CoopMagicRecord::Find(read, s.link).value_or(0);
        s.magic_link = s.link;
    }
    std::int32_t mp = 0;
    if (s.magic_at != 0 && guest.Read(s.magic_at, &mp, sizeof mp)) {
        v.mp = mp;
    }
    if (const std::int64_t most = g_mp_most.load(std::memory_order_acquire); most >= 0) {
        v.mp_max = static_cast<std::int32_t>(most);
    }
    return v;
}

void Write(State& s, CoopPuppet::Guest& guest, const rl::Orders& o) {
    const auto words = LifeWords(guest, s.link);
    bool life = false;
    if (words && o.max) {
        life = guest.Write(words->second, &*o.max, sizeof *o.max) || life;
    }
    if (words && o.life) {
        life = guest.Write(words->first, &*o.life, sizeof *o.life) || life;
    }
    if (life) {
        CoopLifeGauge::TheRefresher().Want(s.now_ms);
    }
    if (o.mp && s.magic_at != 0 && guest.Write(s.magic_at, &*o.mp, sizeof *o.mp)) {
        CoopLifeGauge::TheRefresher().Want(s.now_ms, CoopLifeGauge::kMP);
    }
}

void SayCounts(State& s) {
    const auto say = [](std::uint64_t now, std::uint64_t& said, const char* what) {
        if (now >= said + kSayEveryHits || (now != 0 && said == 0)) {
            said = now;
            LOG_INFO(Core, "coop: rogue: {} {}", what, now);
        }
    };
    say(g_warded.load(std::memory_order_relaxed), s.said_warded, "nayrus_ward: hits taken by the ward so far");
    say(g_fortified.load(std::memory_order_relaxed), s.said_fortified, "fortitude: enemy hits cut so far");
    say(g_mighty.load(std::memory_order_relaxed), s.said_mighty, "might: our hits raised so far");
    say(g_frosted.load(std::memory_order_relaxed), s.said_frosted, "ice_arrow: our hits on frozen enemies raised so far");
}

// (lock held) design-trial-upgrade-aura-0144 P1: the upgrade looks on our Link, after this side's own calls: the kinds
// of the rows owned (none in an enemy form: F8, his Link is hidden and his emits answered), held while the rows are.
std::optional<CoopPuppet::Call> AuraStep(State& s, CoopPuppet::Guest& guest, const Here& here) {
    namespace au = CoopRogueAura;
    const auto grant = [&s](std::uint8_t id) {
        const auto it = s.grants.find(id);
        return it == s.grants.end() ? 0 : it->second;
    };
    const au::Kinds want =
        here.hold.in_form ? 0
                          : static_cast<au::Kinds>(au::KindsOwned([&s](std::string_view id) { return s.loadout.Level(id); }) |
                                                   au::KindsOwnedGrants(grant) |  // (P3: a grant pick's kinds too)
                                                   (s.momentum_look ? au::Bit(au::Kind::stride) : 0));
    if (want == 0 && !CoopRogueAuraGame::Busy()) {
        return std::nullopt;  // (idle: no run, no kind, nothing of ours playing: no call)
    }
    CoopRogueAuraGame::Here a;
    a.main = here.main;
    a.link = here.link;
    a.want = want;
    a.held = here.hold.Any();
    a.now_ms = here.now_ms;
    auto call = CoopRogueAuraGame::Step(guest, a);
    s.aura_call = call.has_value();
    return call;
}

// (lock held) The next call of the job being done, or of the next job.
std::optional<CoopPuppet::Call> Work(State& s, CoopPuppet::Guest& guest) {
    while (s.main != 0) {
        if (!s.doing) {
            if (s.block != 0 && s.link != 0) {  // (design-trial-powers-0152 N1, N5: each ends on its time)
                if (const auto due = s.looks_on.Due(s.now_ms)) {
                    return KillOne(s, false, *due);
                }
                if (const auto due = s.sounds_on.Due(s.now_ms)) {
                    return KillOne(s, true, *due);
                }
            }
            if (s.jobs.empty()) {
                return std::nullopt;
            }
            s.doing = std::move(s.jobs.front());
            s.jobs.pop_front();
        }
        const Job& job = *s.doing;
        CoopPuppet::Call c;
        if (job.kind == Job::Kind::ward_off) {
            if (s.nayru_on && s.nayru_part != 0 && s.nayru_part == CoopLinkSound::PlayerPart(guest, s.link)) {
                s.nayru_on = false;
                c.function = s.main + CoopLinkSound::addr::kNayruStop;
                c.x[0] = s.nayru_part;
                s.pending = Pending::nayru_stop;
                return c;
            }
            s.nayru_on = false;
            s.ward_look = false;
            if (s.ward_key && s.block != 0) {
                s.ward_key = false;
                c.function = s.main + CoopPuppetSound::addr::kKill;
                c.x[0] = s.block + kHandlesAt;
                s.pending = Pending::kill;
                return c;
            }
            s.ward_key = false;
            s.doing.reset();
            continue;
        }
        if (job.kind == Job::Kind::ward_on && s.ward_look) {
            // Up again or longer: the look runs on, only the game's timer is set (below).
            if (s.nayru_on) {
                const float frames = static_cast<float>(s.ward_until > s.now_ms ? s.ward_until - s.now_ms : 0) *
                                     CoopLinkSound::kNayruFramesPerSecond / 1000.0f;
                guest.Write(s.nayru_part + CoopLinkSound::addr::kNayruTimer, &frames, sizeof frames);
                s.doing.reset();
                continue;
            }
            const std::uint64_t part = CoopLinkSound::PlayerPart(guest, s.link);
            if (part == 0) {
                s.doing.reset();
                continue;
            }
            s.nayru_part = part;
            c.function = s.main + CoopLinkSound::addr::kNayruStart;
            c.x[0] = part;
            s.pending = Pending::nayru_start;
            return c;
        }
        // A key to start (a look, a sound, or the ward's own).
        const bool sound = job.kind == Job::Kind::sound;
        if ((sound ? s.missing_sounds : s.missing).count(job.key) != 0) {
            if (job.kind == Job::Kind::ward_on) {
                s.ward_look = true;  // (no look: the timer is still the game's own)
                continue;
            }
            s.doing.reset();
            continue;
        }
        if (job.kind != Job::Kind::ward_on) {
            s.slot = sound ? s.sounds_on.Pick() : s.looks_on.Pick();
            if (s.block != 0 && (sound ? s.sounds_on.Alive(s.slot) : s.looks_on.Alive(s.slot))) {
                return KillOne(s, sound, s.slot);  // (all in use: the one nearest its end makes room, then this again)
            }
        }
        const std::uint64_t user = LinkUser(guest, s.link, sound ? CoopPuppetSound::addr::kXLinkSoundUser : kEffectUser);
        const std::uint64_t resource = Pointer(guest, user != 0 ? user + CoopLinkSound::addr::kUserResource : 0);
        const std::uint64_t accessor =
            Pointer(guest, resource != 0 ? resource + CoopLinkSound::addr::kResourceAccessor : 0);
        std::array<char, kTextMax + 1> text{};
        std::copy_n(job.key.begin(), std::min(job.key.size(), kTextMax), text.begin());
        const std::uint64_t zero = 0;
        if (accessor == 0 || s.block == 0 || !guest.Write(s.block + kTextAt, text.data(), text.size()) ||
            !guest.Write(s.block + kAssetAt, &zero, sizeof zero)) {
            s.doing.reset();  // (no Link or no such user now: this one is not started)
            continue;
        }
        s.user = user;
        c.function = s.main + CoopLinkSound::addr::kSearchAsset;
        c.x[0] = accessor;
        c.x[1] = s.block + kAssetAt;
        c.x[2] = s.block + kTextAt;
        s.pending = Pending::search;
        return c;
    }
    return std::nullopt;
}

// (lock held) design-trial-weapon-looks-0144 Q: when the Link-side rows have no call, our weapon's look (the Ember
// Stick's own flame on our drawn stick) gets its step, in our block (made here when only it needs one).
std::optional<CoopPuppet::Call> WeaponLook(State& s, CoopPuppet::Guest& guest) {
    if (s.main == 0 || s.link == 0 || !CoopWeaponLookGame::Wanted(s.looks)) {
        return std::nullopt;  // (no element row and nothing to put out: no read; a load: next frame)
    }
    if (s.block == 0) {
        CoopPuppet::Call c;
        c.function = s.main + CoopPuppet::addr::kMalloc;
        c.x[0] = kBlockSize;
        s.pending = Pending::malloc;
        return c;
    }
    auto c = CoopWeaponLookGame::Next(guest, s.main, s.link, s.block + kWeaponLookAt, s.looks, s.now_ms);
    if (c) {
        s.pending = Pending::weapon_look;
    }
    return c;
}

// (lock held) The Link-side rows' next call, else the weapon look's.
std::optional<CoopPuppet::Call> WorkOrLook(State& s, CoopPuppet::Guest& guest) {
    if (auto c = Work(s, guest)) {
        return c;
    }
    return WeaponLook(s, guest);
}

}  // namespace

Armed Arm(std::string_view id, int level) {
    State& s = TheState();
    std::lock_guard lock(s.mutex);
    const Armed a = s.loadout.Arm(id, level);
    PublishMods(s);
    return a;
}

void Disarm() {
    State& s = TheState();
    std::lock_guard lock(s.mutex);
    s.loadout.Disarm();
    s.grants.clear();  // (aura P3: the run's grant picks go with its rows)
    PublishMods(s);
}

void OwnGrant(std::uint8_t id, int level) {
    State& s = TheState();
    std::lock_guard lock(s.mutex);
    if (level > 0) {
        s.grants[id] = level;
    }
}

void Disarm(std::string_view id) {
    State& s = TheState();
    std::lock_guard lock(s.mutex);
    s.loadout.Disarm(id);
    PublishMods(s);
}

bool WardUp() {
    const std::uint64_t until = g_ward_until.load(std::memory_order_acquire);
    return until != 0 && SteadyMs() < until;
}

std::uint64_t WardedHits() {
    return g_warded.load(std::memory_order_acquire);
}

void Wave() {
    State& s = TheState();
    std::lock_guard lock(s.mutex);
    s.loadout.Wave();
}

void Look(std::string_view key) {
    State& s = TheState();
    std::lock_guard lock(s.mutex);
    Push(s, Job{Job::Kind::look, std::string(key)});
    g_busy.store(true, std::memory_order_release);
}

void Sound(std::string_view key) {
    State& s = TheState();
    std::lock_guard lock(s.mutex);
    Push(s, Job{Job::Kind::sound, std::string(key)});
    g_busy.store(true, std::memory_order_release);
}

std::string Show() {
    State& s = TheState();
    std::lock_guard lock(s.mutex);
    return s.loadout.Show();
}

bool Busy() {
    return g_busy.load(std::memory_order_acquire) || CoopWeaponLookGame::Busy() || CoopRogueAuraGame::Busy();
}

rl::Mods Mods() {
    State& s = TheState();
    std::lock_guard lock(s.mutex);
    return s.loadout.mods();
}

void SetBonus(rl::Source source, const rl::Bonus& bonus) {
    State& s = TheState();
    std::lock_guard lock(s.mutex);
    s.loadout.SetBonus(source, bonus);
    // A Bonus needs no row: with none owned nothing else tells the Life step (Might, Fortitude) or wakes the Step (hearts).
    PublishMods(s);
}

void SetMomentumLook(bool on) {
    State& s = TheState();
    std::lock_guard lock(s.mutex);
    s.momentum_look = on;
}

std::uint32_t TakeHits() {
    return g_hits_taken.exchange(0, std::memory_order_acq_rel);
}

void SetMagicMost(std::optional<std::int32_t> most) {
    g_mp_most.store(most ? *most : -1, std::memory_order_release);
}

std::optional<CoopPuppet::Call> Step(CoopPuppet::Guest& guest, const Here& here) {
    // (read before our lock: the item rows' own atomics)
    using It = CoopRogueArsenal::Item;
    const CoopWeaponLook::Wants looks{
        .stick = CoopRogueItemsGame::LookBits(It::stick),
        .sword = CoopRogueItemsGame::LookBits(It::sword),
        .kokiri = CoopRogueItemsGame::LookBits(It::kokiri_sword),
        .master = CoopRogueItemsGame::LookBits(It::master_sword),
        .great = CoopRogueItemsGame::LookBits(It::great_sword),
        .hammer = CoopRogueItemsGame::LookBits(It::hammer),
        .shield = CoopRogueItemsGame::LookBits(It::shield),
        .boomerang = CoopRogueItemsGame::LookBits(It::boomerang),
        .hookshot = CoopRogueItemsGame::LookBits(It::hookshot),
        .slingshot = CoopRogueItemsGame::LookBits(It::slingshot),
    };
    State& s = TheState();
    std::lock_guard lock(s.mutex);
    s.main = here.main;
    s.now_ms = here.now_ms;
    s.looks = here.hold.in_form ? CoopWeaponLook::Wants{} : looks;  // (phase C: no look on our hidden Link)
    if (s.pending == Pending::weapon_look) {
        CoopWeaponLookGame::Dropped();  // (its call was not made: asked again)
    }
    s.pending = Pending::none;
    s.aura_call = false;
    if (here.link != s.link) {
        // Another Link (made again, a load): our ward's look and timer went with the old one.
        s.ward_look = false;
        s.ward_key = false;
        s.nayru_on = false;
        s.nayru_part = 0;
        s.link = here.link;
    }
    g_link_actor.store(here.link, std::memory_order_release);
    if (here.rearm) {
        s.loadout.Rearm(here.now_ms);
    }
    if (!s.loadout.Busy() && !s.Working()) {
        PublishMods(s);
        if (auto c = WeaponLook(s, guest)) {  // (no Link-side row: the weapon look, when wanted)
            return c;
        }
        return AuraStep(s, guest, here);  // (rows gone: what still plays of ours is killed)
    }
    std::optional<rl::Vitals> vitals;
    if (s.link != 0 && !here.hold.loading) {
        vitals = ReadVitals(s, guest);
    }
    if (vitals) {
        g_life_now.store(vitals->life, std::memory_order_release);  // (P2b embrace: the Life step's life)
    }
    if (g_embraced.exchange(false, std::memory_order_acq_rel)) {
        s.loadout.Embraced();
    }
    if (g_step.TakeUsed()) {
        s.loadout.Stepped();  // (cool-abilities P2 farores_step: the Life step dropped a hit)
    }
    const rl::Orders o = s.loadout.Step(here.now_ms, here.hold, vitals);
    if (s.loadout.TakeEmbraceReady()) {
        g_embrace_ready.store(true, std::memory_order_release);
        LOG_INFO(Core, "coop: rogue: embrace: ready (once this wave)");
    }
    if (g_iron_looks.exchange(0, std::memory_order_acq_rel) != 0) {
        Push(s, Job{Job::Kind::look, std::string(CoopRogueCombos::kIronKey)});  // (P2c iron_hide: one a frame)
        Push(s, Job{Job::Kind::sound, std::string(CoopRogueCombos::kIronSound)});
    }
    for (const std::string& line : o.lines) {
        LOG_INFO(Core, "coop: rogue: {}", line);
    }
    if (s.link != 0) {
        Write(s, guest, o);
    }
    if (o.ward_moved) {
        s.ward_until = s.loadout.WardUntil();
        g_ward_until.store(s.ward_until, std::memory_order_release);
    }
    if (o.ward_up_ms) {
        s.ward_until = here.now_ms + *o.ward_up_ms;
        g_ward_until.store(s.ward_until, std::memory_order_release);
        Push(s, Job{Job::Kind::ward_on, std::string(rl::kWardKey)});
    }
    if (o.ward_end) {
        g_ward_until.store(0, std::memory_order_release);
        LOG_INFO(Core, "coop: rogue: nayrus_ward: down");
        Push(s, Job{Job::Kind::ward_off, {}});
    }
    for (const std::string_view key : o.keys) {
        Push(s, Job{Job::Kind::look, std::string(key)});
    }
    for (const std::string_view key : o.sounds) {
        Push(s, Job{Job::Kind::sound, std::string(key)});
    }
    SayCounts(s);
    PublishMods(s);
    if (s.main == 0) {
        return std::nullopt;
    }
    if (s.block == 0) {
        if (s.jobs.empty() && !s.doing) {
            if (auto c = WeaponLook(s, guest)) {  // nothing to show: no memory asked (unless the weapon look wants it)
                return c;
            }
            return AuraStep(s, guest, here);
        }
        CoopPuppet::Call c;
        c.function = s.main + CoopPuppet::addr::kMalloc;
        c.x[0] = kBlockSize;
        s.pending = Pending::malloc;
        return c;
    }
    if (auto c = WorkOrLook(s, guest)) {
        return c;
    }
    return AuraStep(s, guest, here);
}

std::optional<CoopPuppet::Call> After(CoopPuppet::Guest& guest, std::uint64_t result) {
    State& s = TheState();
    std::lock_guard lock(s.mutex);
    if (s.aura_call) {
        auto call = CoopRogueAuraGame::After(guest, result);  // (the upgrade looks' call)
        s.aura_call = call.has_value();
        return call;
    }
    const Pending was = std::exchange(s.pending, Pending::none);
    switch (was) {
    case Pending::none:
        return std::nullopt;  // (not our call)
    case Pending::malloc: {
        const std::array<std::uint8_t, kBlockSize> clean{};
        s.block = result != 0 && guest.Write(result, clean.data(), clean.size()) ? result : 0;
        if (s.block == 0) {
            return std::nullopt;  // (no memory: next frame)
        }
        break;
    }
    case Pending::search: {
        const std::uint64_t asset = (result & 1) != 0 ? Pointer(guest, s.block + kAssetAt) : 0;
        if (!s.doing) {
            break;
        }
        const bool sound = s.doing->kind == Job::Kind::sound;
        if (asset == 0) {
            if ((sound ? s.missing_sounds : s.missing).insert(s.doing->key).second) {
                LOG_INFO(Core, "coop: rogue: key {} is not in our Link's {} user: the effect works without it",
                         s.doing->key, sound ? "sound" : "effect");
            }
            if (s.doing->kind == Job::Kind::ward_on) {
                s.ward_look = true;  // (no look: the game's timer next)
            } else {
                s.doing.reset();
            }
            break;
        }
        const bool ward = s.doing->kind == Job::Kind::ward_on;
        const std::uint64_t handle = ward ? s.block + kHandlesAt : HandleAt(s, sound, s.slot);
        // The handle as the game's own node starts one (CoopLinkSound): u8 0xff, u16 0xffff, u32 0.
        const std::array<std::uint8_t, 8> fresh{0xff, 0, 0xff, 0xff, 0, 0, 0, 0};
        if (!ward && !guest.Write(handle, fresh.data(), fresh.size())) {
            s.doing.reset();
            break;
        }
        CoopPuppet::Call c;
        c.function = s.main + CoopLinkSound::addr::kEmit;
        c.x[0] = s.user;
        c.x[1] = s.block + kAssetAt;
        c.x[2] = handle;
        s.pending = Pending::emit;
        return c;
    }
    case Pending::emit:
        if (s.doing) {
            const bool sound = s.doing->kind == Job::Kind::sound;
            std::uint64_t& said = sound ? s.sounds_said : s.looks_said;
            if (++said <= 20 || said % 20 == 0) {
                // fix-trial-effects-show-0152 E3: a run's log shows what the game started (the first 20, then every 20th).
                LOG_INFO(Core, "coop: rogue: {} {} started", sound ? "sound" : "look", s.doing->key);
            }
            if (s.doing->kind == Job::Kind::ward_on) {
                s.ward_look = true;  // the timer next (Work)
                s.ward_key = true;
                break;
            }
            if (sound) {
                s.sounds_on.Started(s.slot, s.now_ms, rl::SoundLife(s.doing->key));
            } else {
                s.looks_on.Started(s.slot, s.now_ms, rl::LookLife(s.doing->key));
            }
        }
        s.doing.reset();
        break;
    case Pending::kill_look:
        s.looks_on.Killed(s.slot);
        break;
    case Pending::kill_sound:
        s.sounds_on.Killed(s.slot);
        break;
    case Pending::nayru_start: {
        s.nayru_on = true;
        // The game's start set its whole NayruLoveTime: our ward's time instead (its own update counts it down).
        const float frames = static_cast<float>(s.ward_until > s.now_ms ? s.ward_until - s.now_ms : 0) *
                             CoopLinkSound::kNayruFramesPerSecond / 1000.0f;
        guest.Write(s.nayru_part + CoopLinkSound::addr::kNayruTimer, &frames, sizeof frames);
        s.doing.reset();
        break;
    }
    case Pending::nayru_stop:
        break;  // (the key's kill next, Work)
    case Pending::kill:
        s.doing.reset();
        break;
    case Pending::weapon_look:
        CoopWeaponLookGame::Finish(result);
        break;
    }
    return WorkOrLook(s, guest);
}

namespace {

// What our Link takes of a hit that is not our own made actor's. `enemy`: it is an enemy's.
std::int32_t Judged(std::int32_t sum, bool enemy) {
    if (const std::uint64_t until = g_ward_until.load(std::memory_order_acquire); until != 0 && SteadyMs() < until) {
        g_warded.fetch_add(1, std::memory_order_relaxed);
        return 0;  // Nayru's Ward takes every hit
    }
    const std::uint32_t pct = g_fortitude.load(std::memory_order_acquire);
    const std::uint32_t iron = g_iron_every.load(std::memory_order_acquire);
    const bool embrace = g_embrace_ready.load(std::memory_order_acquire);
    const bool step = g_step.Ready();
    if ((pct == 100 && iron == 0 && !embrace && !step) || !enemy) {
        return sum;
    }
    if (step && g_step.Take()) {
        return 0;  // cool-abilities P2 farores_step: this enemy hit dodged (the ward and look at the next Step)
    }
    std::int32_t took = sum;
    if (pct != 100) {
        std::int32_t carry = g_link_carry.load(std::memory_order_relaxed);
        took = rl::Taken(sum, pct, carry);
        g_link_carry.store(carry, std::memory_order_relaxed);
        g_fortified.fetch_add(1, std::memory_order_relaxed);
    }
    if (iron != 0 && CoopRogueCombos::IronDrops(g_iron_hits.fetch_add(1, std::memory_order_relaxed) + 1, iron)) {
        g_iron_looks.fetch_add(1, std::memory_order_relaxed);
        return 0;  // P2c iron_hide: every nth enemy hit dropped
    }
    if (embrace) {
        const auto saved = CoopRogueCombos::Embrace(g_life_now.load(std::memory_order_acquire), took);
        if (saved.saved && g_embrace_ready.exchange(false, std::memory_order_acq_rel)) {
            g_embraced.store(true, std::memory_order_release);
            return saved.took;  // P2b embrace: the killing blow leaves our Link at 3 hearts
        }
    }
    return took;
}

}  // namespace

std::int32_t OnOurLink(std::int32_t sum, std::uint64_t attacker, bool ours) {
    if (sum <= 0 || ours) {
        return sum;  // (our own made actors' hits: P0a's rule)
    }
    // No attacker: not an enemy's hit. PvP: another player's hit is not one either.
    const bool enemy = attacker != 0 &&
                       (!CoopPvp::On() || CoopDifficulty::HitsAsEnemy(CoopDifficulty::TheKinds().Of(attacker)));
    const std::int32_t took = Judged(sum, enemy);
    if (enemy && took > 0) {
        g_hits_taken.fetch_add(1, std::memory_order_acq_rel);
    }
    return took;
}

bool RaisesHits() {
    return g_might.load(std::memory_order_acquire) != 100 || g_frost.load(std::memory_order_acquire) != 100;
}

std::int32_t OnOther(std::uint64_t life, std::int32_t sum, std::uint64_t attacker, bool ours, bool frozen) {
    const std::uint32_t pct = g_might.load(std::memory_order_acquire);
    const std::uint32_t frost = frozen ? g_frost.load(std::memory_order_acquire) : 100;
    if (sum <= 0 || (pct == 100 && frost == 100) || attacker == 0) {
        return sum;
    }
    const std::uint64_t link = g_link_actor.load(std::memory_order_acquire);
    // Our Link's own hit (not a made actor's): it names him, or the bomb, shot, cast or held piece it came by.
    const bool mine = !ours && ((link != 0 && attacker == link) || CoopRogueItemsGame::IsOurs(attacker));
    if (!ours && !mine) {
        return sum;  // (not our hit: another player's is scaled in their own game)
    }
    if (CoopPvp::On()) {
        const auto of = CoopDifficulty::TheKinds().Of(life);
        if (of != CoopDifficulty::Kind::enemy_life && of != CoopDifficulty::Kind::folded_enemy_life &&
            of != CoopDifficulty::Kind::boss_life && of != CoopDifficulty::Kind::rogue_enemy_life) {
            return sum;  // (PvP: a hit on another player's body is not an enemy's)
        }
    }
    std::int32_t out = sum;
    if (pct != 100) {
        g_mighty.fetch_add(1, std::memory_order_relaxed);
        out = CoopRogueEffects::Scaled(out, pct);
    }
    if (frost != 100 && mine) {   // P2c ice_arrow: after Might, as Might comes after the row's own percent
        g_frosted.fetch_add(1, std::memory_order_relaxed);
        out = CoopRogueEffects::Scaled(out, frost);
    }
    return out;
}

}  // namespace CoopRogueEffectsLinkGame
