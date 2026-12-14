// SPDX-License-Identifier: GPL-3.0-or-later
//
// PvP on real bodies, the hook's side (coop_pvp_native_game.h).

#include "coop_pvp_native_game.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <mutex>
#include <set>
#include <utility>
#include <variant>
#include <vector>

#include "common/logging.h"
#include "coop/host/event_owner.hpp"
#include "coop/host/session.hpp"
#include "coop/net/client.hpp"
#include "coop/presence/presence.hpp"
#include "coop_dbno_game.h"
#include "coop_heroes_villains_game.h"
#include "coop_hv_mode.h"
#include "coop_hv_side.h"
#include "coop_hv_side_game.h"
#include "coop_enemy_forms_game.h"  // design-forms-pvp-hit P1: a strike on us while our own enemy form is on
#include "coop_form_copies_game.h"  // design-form-attack A3m: a Foe copy's hit on our Link (FoeCopyOf)
#include "coop_form_anchor.h"  // fix-form-target-player-0142: the lockable players for our form's ZL hold
#include "coop_hit_replay.h"
#include "coop_lift_player_game.h"  // design-pvp-nut-stun gate S1: a carried Link is not stunned
#include "coop_objects.h"
#include "coop_projectiles.h"
#include "coop_puppet.h"
#include "coop_pvp_game.h"
#include "coop_pvp_stun.h"  // design-pvp-nut-stun: a nut's stun of our Link (kStunMs)
#include "coop_pvp_stun_game.h"  // design-pvp-nut-stun: a nut's stun of our Link
#include "coop_spawn.h"

namespace CoopPvpNativeGame {
namespace {

namespace proto = coop::protocol;
using CoopPvpNative::PlaceRing;

constexpr std::uint64_t kNativeEveryUs = 5'000'000;  // PVP_NATIVE again (docs/protocol.md)
// design-form-damage D1 (N6): the form's own life read back this long after a strike on our form went to its Life
// (HurtOurForm, given at the next walk), to log whether it took the amount as it is (b = a - q).
constexpr std::uint64_t kFormLifeCheckUs = 1'000'000;

// design-form-damage D1 (N6): the last strike on our form, the form's life read back once (present thread).
struct FormLifeCheck {
    std::int32_t want = -1;  // the life it should leave (-1: none pending)
    std::uint64_t due_us = 0;
    std::uint8_t attacker = 0;
    std::uint32_t seq = 0;
};
constexpr std::size_t kQueued = 32;                  // strikes, results and copy hits waiting for a frame

std::uint64_t SteadyUs() {
    return static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now().time_since_epoch())
            .count());
}

template <typename T>
void Queue(std::deque<T>& q, const T& v) {
    if (q.size() < kQueued) q.push_back(v);
}

// One native hit our Link's Life step saw from another player's copy (OnOurLinkStep), for the next Frame.
struct NativeHit {
    std::uint8_t number = 0;
    std::int32_t amount = 0;                 // what the game takes (the step's sum)
    std::optional<std::int32_t> life_after;  // our life after it
    bool refused = false;                    // its gate was closed: the game took 0
    bool exact = false;                      // matched by the record's attacker word (else by its place)
    // fix-pvp-gate-closed-hits-0142: a closed gate's hit that carried the strike path B took (OwedTakes): the game
    // dealt `amount` with its own reaction; the replay is withdrawn (CoopObjects::CarryPvpHit).
    bool carried = false;
    bool owed = false;      // refused: a take was owed but the game counted 0 (a guarded touch)
    std::uint32_t seq = 0;  // carried: the strike's
};

struct Glue {
    std::mutex mutex;
    // Under mutex (network thread, the walk, the present thread).
    bool say_now = true;            // a new connection: say PVP_NATIVE at once
    bool reset = true;              // a new connection: rings, seq and mercy start again
    std::uint32_t native_peers = 0; // bit n: player n said PVP_NATIVE 1
    std::uint32_t forget = 0;       // bit n: player n left or joined: its seq starts again (review LOW 1)
    std::deque<proto::PvpStrike> strikes;
    std::deque<proto::PvpResult> results;
    std::deque<CoopPvpNative::CopyHit> copy_hits;
    std::atomic<bool> pack_pvp{false};
    // Bit n: a strike of player n came in this connection (DropsLegacy). Cleared with the connection and
    // when n leaves or joins.
    std::atomic<std::uint32_t> struck_us{0};
    // Gap 8: the 242 hand-over per item kind (struck by, our strikes sent and answered). Under ledger_mutex: it is
    // read by coop_pvp_game.cpp's Frame (DropsLegacy, SendsLegacy). Reset with the connection, a player forgotten
    // when it leaves or joins (review-b213-1).
    std::mutex ledger_mutex;
    CoopPvpNative::LegacyLedger ledger;
    // Gap 8: every other player's made objects (shots, blasts) and casts (Din's Fire), from their messages, for
    // the victim's check of a shot, blast or cast strike. Under mutex.
    CoopPvpNative::MadePaths made;
    CoopPvpNative::CastWatch casts;
    // Present thread only.
    std::uint64_t say_at_us = 0;
    CoopPvpNative::OfflineSpell offline;  // fix-false-lost-lines-0143: steps with the client not connected
    std::uint32_t wants_logged = 0;
    std::uint32_t seq = 0;  // our strikes' count; the victim's SeqGate forgets us when we leave
    CoopPvpNative::HookStunsSent hook_stuns;  // design-pvp-nut-stun F2: our hook stuns, for the look on our copy
    PlaceRing own;
    std::array<PlaceRing, proto::kMaxPlayers + 1> copies;
    std::array<std::uint64_t, proto::kMaxPlayers + 1> copy_pushed_us{};
    CoopPvpNative::GuardRing guard;     // our Link's guard toward a place, each frame (a shield raised just before)
    std::optional<std::string> own_scene;  // the rings are one scene's: a load starts them again
    std::array<std::optional<std::string>, proto::kMaxPlayers + 1> copy_scene;
    // The sequence of the sample that set a copy's scene: older samples are the last scene's (SampleOfScene).
    std::array<std::optional<std::uint32_t>, proto::kMaxPlayers + 1> copy_from_seq;
    std::array<CoopPvpNative::FallWatch, proto::kMaxPlayers + 1> falls;  // since when a player is fallen (a trade)
    CoopPvpNative::SeqGate seq_gate;
    CoopPvpNative::Mercy mercy;
    // sweep-fix-b1: each attacker's game's last count per weapon and kind (a 0 strike of the same takes it).
    // Present thread only; reset with the connection, a player forgotten when it leaves or joins.
    CoopPvpNative::KnownCounts known_counts;
    // sweep-fix-b1: each player's weapon as PLAYER_EQUIP names it (WeaponOf), written each Frame, read by
    // coop_pvp_game.cpp's Frame for a native attacker's old sword 242 (MeleeAmount).
    std::array<std::atomic<std::uint32_t>, proto::kMaxPlayers + 1> weapons{};
    CoopPvpNative::Tables tables = CoopPvpNative::FirstTables();
    std::set<std::string> guard_names;  // U5: each main AS name logged once while a strike is judged
    std::uint64_t not_ours = 0;         // copy hits not ours (an enemy's, ...): counted, logged on powers of 2
    CoopPvpNative::SwingOnce swing_once;  // one strike per swing: the game's own attack id (pvp-knockdown-2)
    std::uint64_t swing_agains = 0;     // second touches not sent: counted, logged on powers of 2
    // Gap 4 (native hits on the victim). Bit n: n's copy's sword may hit our Link (Frame writes, any thread reads).
    std::atomic<std::uint32_t> blades_open{0};
    // Under native_mutex: the calc thread's bodies, the Life step's hits (the game thread).
    std::mutex native_mutex;
    std::vector<CoopPvpNative::NativeBody> bodies;
    std::uint32_t hot = 0;  // BladeGate::Hot
    std::deque<NativeHit> native_hits;
    CoopPvpNative::OwedTakes owed;  // fix-pvp-gate-closed-hits-0142: path B's sword takes the replay has not dealt
    // Present thread only.
    CoopPvpNative::NativeLedger native_ledger;
    std::uint32_t blades_logged = 0;
    std::uint64_t native_taken = 0;      // native hits credited this session
    std::uint64_t native_unsettled = 0;  // credits no strike settled in kCreditUs (they stay taken)
    std::uint64_t native_refused = 0;    // a copy's sword while its gate was closed: the game took 0
    // Gap 9: this connection's strikes judged, by outcome (each refusal logs the counts, so the owner's log shows
    // the rate).
    std::uint64_t judged = 0;
    std::uint64_t trusted = 0;  // row 388: strikes taken that the rewind would have refused
    std::array<std::uint64_t, proto::kPvpOutcomeMax + 1> outcomes{};
    FormLifeCheck form_check;  // design-form-damage D1 (N6), present thread only
    std::uint32_t form_checks_said = 0;
    // design-owner5c-u10: the victims' PVP_HURTs (mutex) and the form contacts our game zeroed (mutex); our form's
    // state for a late hurt (present thread).
    std::deque<proto::PvpHurt> hurts;
    CoopPvpNative::FormSwings form_swings;
    bool form_was_on = false;
    std::uint64_t form_ended_us = 0;
    // fix-owner5c-u10-nits: our game's newest own hit (our Link's or our shot's) on each player's copy (mutex): a
    // PVP_HURT naming us after the form ended is that hit's, already flinched here, not the form's late one.
    std::array<std::uint64_t, proto::kMaxPlayers + 1> own_hit_us{};
    std::uint32_t form_replays = 0;
    std::uint32_t form_guarded = 0;
    std::uint32_t form_no_body = 0;
    // build-pvp-shield-block-p1 (coop_pvp_native.h CopyGuards): each copy's guard from its samples, our strikes whose
    // flinch was withheld, the counts for the log, our own guard bit as last said, and the guarded strikes on us whose
    // main AS is said 500 ms later (N2). Present thread only.
    CoopPvpNative::CopyGuards copy_guards;
    CoopPvpNative::Withheld withheld;
    std::uint64_t withheld_n = 0;
    std::uint64_t withheld_mismatch = 0;
    std::optional<bool> our_guard_said;
    std::uint32_t our_guard_lines = 0;
    struct GuardedWatch {
        std::uint8_t attacker = 0;
        std::uint32_t seq = 0;
        std::uint64_t due_us = 0;  // SteadyUs
    };
    std::deque<GuardedWatch> guarded_watch;
};

Glue& TheGlue() {
    static Glue g;
    return g;
}

std::uint32_t Bit(std::uint8_t number) {
    return number >= 1 && number <= proto::kMaxPlayers ? 1u << number : 0u;
}

// Another player as presence shows it this frame: the pose our copy draws and its sample's server time.
struct Shown {
    bool known = false;
    std::uint64_t at_us = 0;
    proto::Vec3 position{};
    std::optional<std::string> scene;
    std::uint8_t status = 0;
    std::optional<std::string> weapon;  // PLAYER_EQUIP's weapon (the puppet's gear)
};

} // namespace

bool On() {
    static const bool on = [] {
        const bool glue = CoopPvpNative::GlueOn(std::getenv("LICHII_COOP_PVP_NATIVE"));
        if (!glue) {
            LOG_INFO(Core, "coop: pvp native: off (LICHII_COOP_PVP_NATIVE=0): today's PvP only");
        }
        return glue;
    }();
    return on;
}

void SetPackPvp(bool on) {
    TheGlue().pack_pvp.store(on, std::memory_order_relaxed);
    if (On()) {
        LOG_INFO(Core, "coop: pvp native: on; the puppet pack {} _Pvp copies{}", on ? "has" : "has no",
                 on ? "" : " (rebuild it with --puppet-pvp): today's PvP is kept");
    }
}

bool Wants(std::uint8_t number) {
    return On() && (CoopPuppet::PvpCopies() & Bit(number)) != 0;
}

bool DropsLegacy(std::uint8_t number, std::uint8_t cause) {
    Glue& g = TheGlue();
    // The tables are fixed at start (FirstTables), so reading them from any thread is safe.
    if (!Wants(number) || !CoopPvpNative::PathBLive(g.tables)) return false;
    std::lock_guard lock(g.ledger_mutex);
    return g.ledger.Drops(number, cause);
}

std::optional<std::int32_t> MeleeAmount(std::uint8_t number, std::uint8_t cause) {
    if (!Wants(number) || number < 1 || number > proto::kMaxPlayers) return std::nullopt;
    Glue& g = TheGlue();
    // The tables are fixed at start (FirstTables), so reading them from any thread is safe.
    return CoopPvpNative::LegacyMeleeAmount(g.tables, g.weapons[number].load(std::memory_order_relaxed), cause);
}

void NoteLegacyTaken(std::uint8_t number, std::uint8_t cause, std::int32_t amount, std::uint64_t server_us) {
    if (!Wants(number)) return;  // no _Pvp copy of it here: no strike of it will come
    Glue& g = TheGlue();
    std::lock_guard lock(g.ledger_mutex);
    g.ledger.Took(number, cause, amount, server_us);
}

std::uint32_t BladesOpen() {
    return On() ? TheGlue().blades_open.load(std::memory_order_relaxed) : 0u;
}

void SetNativeBodies(std::vector<CoopPvpNative::NativeBody> bodies, std::uint32_t hot) {
    Glue& g = TheGlue();
    std::lock_guard lock(g.native_mutex);
    g.bodies = std::move(bodies);
    g.hot = hot;
}

std::int32_t OnOurLinkStep(std::uint64_t attacker, const CoopPvpNative::Vec3& from, std::int32_t sum,
                           std::optional<std::int32_t> life_before, std::uint32_t strength) {
    if (!On()) {
        return sum;
    }
    // Our own replay of a strike (CoopObjects::HurtOurLinkNative, the Mover) names our Link as its attacker: never
    // a copy's hit, whatever its attacker place.
    if (const auto link = CoopObjects::OurLinkActor(); link && attacker == *link) {
        return sum;
    }
    // design-form-attack A3m: a formed player's Foe copy hit our Link: the enemy's own swing, taken as the game counted
    // it (hearts, guard, flinch, grab). No copy body's gate or credit: it is no strike and no _Pvp body's hit.
    // design-form-damage D3 step 3: it goes out as PVP_HURT with that player as the attacker (Frame, TakeFoeHurts).
    std::optional<std::int32_t> life_after;
    if (life_before) {
        life_after = std::max(*life_before - std::max(sum, 0), 0);
    }
    // design-owner5c-u10: a touch that took nothing says why; our guard (the game's bit) makes it a guarded PVP_HURT.
    const bool guard_on = sum <= 0 && CoopPvpNative::GuardOn(CoopObjects::OurLinkGuardWords(), std::nullopt);
    if (CoopFormCopiesGame::NoteFoeStepHit(attacker, sum, life_after, strength, false, guard_on)) {
        return sum;
    }
    Glue& g = TheGlue();
    const std::uint32_t open = g.blades_open.load(std::memory_order_relaxed);
    std::lock_guard lock(g.native_mutex);
    if (g.bodies.empty()) {
        return sum;  // no _Pvp body in our game: no sword here is one of theirs
    }
    const CoopPvpNative::NativeMatch m = CoopPvpNative::NativeHitFrom(g.bodies, attacker, from);
    // fix-pvp-gate-closed-hits-0142: a closed gate's hit while this player's strike is still owed carries it (one
    // reaction, one take); the take is off the books at once, so a second contact of the swing is refused as before.
    const std::uint64_t now_us = SteadyUs();
    const auto owed = g.owed.Peek(m.number, now_us);
    const CoopPvpNative::NativeStepCall call =
        CoopPvpNative::NativeStep(m, sum, open, g.hot, owed ? owed->amount : 0);
    if (call.carried) {
        g.owed.Take(m.number, now_us);
        CoopObjects::CarryPvpHit(m.number);  // (lock-free) the pvp_ loop withdraws the replay of it
    }
    if ((call.credit || call.refused || call.carried) && g.native_hits.size() < kQueued) {
        NativeHit h;
        h.number = m.number;
        h.amount = call.take;
        if (life_before) {
            h.life_after = std::max(*life_before - std::max(call.take, 0), 0);
        }
        h.refused = call.refused;
        h.exact = m.exact;
        h.carried = call.carried;
        h.owed = call.refused && owed.has_value();
        h.seq = owed ? owed->seq : 0;
        g.native_hits.push_back(h);
    }
    return call.take;
}

void OwedSettled(std::uint8_t number) {
    Glue& g = TheGlue();
    std::lock_guard lock(g.native_mutex);
    if (number == 0) {
        g.owed.Reset();
    } else {
        g.owed.Clear(number);
    }
}

bool SendsLegacy(std::uint8_t number, std::uint8_t cause) {
    Glue& g = TheGlue();
    if (!Wants(number)) return true;
    std::lock_guard lock(g.ledger_mutex);
    return !g.ledger.Judges(number, cause);
}

namespace {
void ResetLedger() {
    Glue& g = TheGlue();
    std::lock_guard lock(g.ledger_mutex);
    g.ledger.Reset();
    std::lock_guard owed_lock(g.native_mutex);
    g.owed.Reset();
}
void ForgetInLedger(std::uint8_t number) {
    Glue& g = TheGlue();
    std::lock_guard lock(g.ledger_mutex);
    g.ledger.Forget(number);
    std::lock_guard owed_lock(g.native_mutex);
    g.owed.Clear(number);
}
} // namespace

void NoteFormSwing(std::uint8_t former, std::uint8_t victim, const proto::PvpKind& kind, const CoopPvpNative::Vec3& at) {
    if (!On()) {
        return;
    }
    Glue& g = TheGlue();
    std::lock_guard lock(g.mutex);
    g.form_swings.Note(former, victim, kind, at, SteadyUs());
}

void NoteCopyHit(const CoopPvpNative::CopyHit& hit) {
    if (!On()) {
        return;
    }
    Glue& g = TheGlue();
    std::lock_guard lock(g.mutex);
    if ((hit.from.our_link || hit.own_shot) && hit.victim != 0 && hit.victim <= proto::kMaxPlayers) {
        g.own_hit_us[hit.victim] = SteadyUs();
    }
    Queue(g.copy_hits, hit);
}

void OnEvent(const coop::net::Event& event, coop::net::Client& client) {
    if (!On()) {
        return;
    }
    using coop::net::EventKind;
    Glue& g = TheGlue();
    std::lock_guard lock(g.mutex);
    if (event.kind == EventKind::welcomed || event.kind == EventKind::reconnected ||
        event.kind == EventKind::disconnected) {
        g.native_peers = 0;
        g.struck_us.store(0, std::memory_order_relaxed);
        ResetLedger();
        g.made.Clear();
        g.casts.Clear();
        g.say_now = true;
        g.reset = true;  // review LOW 1: the seq gate (and the rings, mercy) start again on a new connection
        g.strikes.clear();
        g.results.clear();
        g.copy_hits.clear();
        g.hurts.clear();
        g.form_swings.Reset();
        g.own_hit_us = {};
        return;
    }
    if (event.kind != EventKind::message) {
        return;
    }
    if (const auto* n = std::get_if<proto::PvpNative>(&event.message)) {
        g.native_peers = n->on ? g.native_peers | Bit(n->player_number) : g.native_peers & ~Bit(n->player_number);
    } else if (const auto* left = std::get_if<proto::PlayerLeft>(&event.message)) {
        // A player who comes back says PVP_NATIVE again; until then its copy is the plain one. Its game counts
        // its strikes from 1 again (review LOW 1).
        g.native_peers &= ~Bit(left->player_number);
        g.struck_us.fetch_and(~Bit(left->player_number), std::memory_order_relaxed);
        ForgetInLedger(left->player_number);
        g.made.Forget(left->player_number);
        g.casts.Forget(left->player_number);
        g.forget |= Bit(left->player_number);
    } else if (const auto* joined = std::get_if<proto::PlayerJoined>(&event.message)) {
        g.struck_us.fetch_and(~Bit(joined->player_number), std::memory_order_relaxed);
        ForgetInLedger(joined->player_number);
        g.made.Forget(joined->player_number);
        g.casts.Forget(joined->player_number);
        g.forget |= Bit(joined->player_number);
    } else if (const auto* s = std::get_if<proto::PvpStrike>(&event.message)) {
        Queue(g.strikes, *s);
    } else if (const auto* r = std::get_if<proto::PvpResult>(&event.message)) {
        Queue(g.results, *r);
    } else if (const auto* hurt = std::get_if<proto::PvpHurt>(&event.message)) {
        Queue(g.hurts, *hurt);  // design-owner5c-u10: a form's hit the victim judged (Frame, ReplayFormHurt)
    } else if (const auto* os = std::get_if<proto::ObjectSpawn>(&event.message)) {
        // Gap 8: another player's made object (its id says whose; MadePaths takes made objects only).
        if (os->id.maker != client.player_number() && os->state.position) {
            const auto* info = CoopProjectiles::Find(os->actor);
            g.made.Spawn(os->id, *os->state.position, SteadyUs(),
                         info != nullptr ? static_cast<std::uint8_t>(CoopProjectiles::CauseOf(info->kind)) : 0);
        }
    } else if (const auto* sample = std::get_if<proto::ObjectSample>(&event.message)) {
        if (sample->id.maker != client.player_number()) {
            g.made.Sample(sample->id, sample->state.position, sample->state.velocity, SteadyUs());
        }
    } else if (const auto* removed = std::get_if<proto::ObjectRemove>(&event.message)) {
        if (removed->id.maker != client.player_number()) {
            g.made.Remove(removed->id, removed->position, SteadyUs());
        }
    } else if (const auto* fx = std::get_if<proto::LinkEffect>(&event.message)) {
        // Gap 8: Din's Fire's dome (row 343: LINK_EFFECT "DinFire" on the Link, its start and its end).
        if (fx->piece == 0 && !CoopSpawn::CastFieldStandIn(fx->name).empty()) {
            g.casts.See(fx->player_number, (fx->flags & proto::kLinkEffectEnd) != 0, SteadyUs());
        }
    }
}

void Frame(const std::optional<std::string>& scene, const std::optional<coop::host::PlayerReading>& reading,
           coop::host::Session* session, std::uint64_t server_now_us) {
    if (!On()) {
        return;
    }
    Glue& g = TheGlue();
    const bool pack_pvp = g.pack_pvp.load(std::memory_order_relaxed);
    if (session == nullptr) {
        CoopPuppet::SetPvpCopies(0);
        g.blades_open.store(0, std::memory_order_relaxed);
        CoopPvpNative::TheCopyGuardFlags().Set(0);
        return;
    }
    std::uint32_t peers = 0;
    std::uint32_t forget = 0;
    bool say_now = false;
    bool reset = false;
    std::deque<proto::PvpStrike> strikes;
    std::deque<proto::PvpResult> results;
    std::deque<CoopPvpNative::CopyHit> copy_hits;
    std::deque<proto::PvpHurt> hurts;
    {
        std::lock_guard lock(g.mutex);
        peers = g.native_peers;
        say_now = std::exchange(g.say_now, false);
        reset = std::exchange(g.reset, false);
        forget = std::exchange(g.forget, 0u);
        strikes.swap(g.strikes);
        results.swap(g.results);
        copy_hits.swap(g.copy_hits);
        hurts.swap(g.hurts);
        // design-owner5c-u10: a player who left or joined: none of their form contacts (as former or victim).
        for (std::uint8_t n = 1; forget != 0 && n <= proto::kMaxPlayers; ++n) {
            if ((forget & Bit(n)) != 0) g.form_swings.Forget(n);
        }
        if (reset) g.form_swings.Reset();
    }
    if (reset) {
        g.seq_gate.Reset();
        g.seq = 0;  // the victims forget us when we leave or join again: we count from 1 again
        g.hook_stuns.Clear();
        g.swing_once = {};
        // review-b213-1: every per-connection table starts again with the seq (an old (victim, seq) must never
        // match a new answer), and the refusal counts are this connection's.
        ResetLedger();
        g.judged = 0;
        g.trusted = 0;
        g.outcomes.fill(0);
        g.mercy.Reset();
        g.known_counts.Reset();
        g.own.Clear();
        g.guard.Clear();
        for (auto& ring : g.copies) ring.Clear();
        g.copy_pushed_us.fill(0);
        g.copy_scene.fill(std::nullopt);
        g.copy_from_seq.fill(std::nullopt);
        g.falls.fill({});
        g.native_ledger.Reset();
        g.copy_guards.Reset();
        g.withheld.Reset();
        g.guarded_watch.clear();
        CoopPvpNative::TheCopyGuardFlags().Set(0);
        CoopPvpNative::TheCopyGuardFlags().SetWords(0);  // build-pvp-guard-reaction-p3: the copies' words go back
        CoopPvpNative::TheOurGuardWord().Disarm();
    }
    for (std::uint8_t n = 1; n <= proto::kMaxPlayers; ++n) {
        if ((forget & Bit(n)) != 0) {
            g.native_ledger.Forget(n);
            g.seq_gate.Forget(n);
            g.known_counts.Forget(n);
            g.swing_once.Forget(n);
            ForgetInLedger(n);  // review-b213-1: its seq starts again, so must our sent strikes to it
            g.copies[n].Clear();
            g.copy_pushed_us[n] = 0;
            // A new player on this number starts with nothing of the last one: no scene, no fall.
            g.copy_scene[n].reset();
            g.copy_from_seq[n].reset();
            g.falls[n] = {};
            g.copy_guards.Forget(n);  // build-pvp-shield-block-p1
            g.withheld.Forget(n);
            CoopPvpNative::TheOurGuardWord().Disarm();  // build-pvp-guard-reaction-p3: a word not yet written
        }
    }

    // Which copies are the _Pvp actor: PvP on (the session's value), our glue and pack, their PVP_NATIVE, and
    // the player up (a downed, out or spectating player is no target: docs/native-puppets.md 5.1).
    // Heroes vs Villains: PvP between the sides without PVP_MODE (CoopHvSide::PvpWith; Row 4 2026-12-09: a
    // Villain's form copy was the plain one on the Hero's game, so its attack never hurt the Hero).
    const bool pvp_on = CoopPvp::On();
    const proto::HvSettings hv = CoopHvMode::InForce();
    const proto::HvSide my_side = CoopHvSideGame::MySide();
    const auto pvp_for = [&](std::uint8_t n) {
        return CoopHvSide::PvpFor(pvp_on, hv, my_side, CoopHvSideGame::SideOf(n));
    };
    std::uint32_t wants = 0;
    for (std::uint8_t n = 1; n <= proto::kMaxPlayers; ++n) {
        const bool up = CoopDbno::StateOfPlayer(n) == CoopDbno::State::up;
        const bool pvp_with = pvp_for(n);
        const CoopPvpNative::CopyMode mode{pvp_with, true, pack_pvp, (peers & Bit(n)) != 0, up};
        if (CoopPvpNative::WantedCopy(mode) == CoopPvpNative::CopyActor::pvp) wants |= Bit(n);
    }
    CoopPuppet::SetPvpCopies(wants);  // the director makes those copies the _Pvp actor
    if (wants != g.wants_logged) {
        LOG_INFO(Core, "coop: pvp native: _Pvp copies for players {:#x} (PvP {}, H&V {})", wants >> 1, pvp_on ? "on" : "off",
                 hv.on ? "on" : "off");
        g.wants_logged = wants;
    }

    // Who we are, and every other player as our copies show them this frame (5.6: the rings).
    std::uint8_t self = 0;
    std::uint8_t status = 0;
    session->with_client([&](coop::net::Client& client) {
        self = client.player_number();
        if (const auto* me = client.find_player(self)) {
            status = me->status.value_or(0);
        }
    });
    CoopPvp::SeeOurLink(status, server_now_us);  // every frame (gap 10: since when we are up again)
    std::array<Shown, proto::kMaxPlayers + 1> shown{};
    if (server_now_us != 0) {
        session->with_presence([&](coop::presence::Presence& p) {
            for (const std::uint8_t n : p.players()) {
                const auto pose = n <= proto::kMaxPlayers ? p.shown(n, server_now_us) : std::nullopt;
                if (!pose) {
                    continue;
                }
                Shown& s = shown[n];
                s.known = true;
                s.at_us = pose->at_us;
                s.position = pose->position;
                if (const auto* player = p.player(n)) {
                    s.scene = player->scene();
                    s.status = player->flags();
                    g.falls[n].See(s.status, server_now_us);
                    // The attacker's ring: every sample we RECEIVED, also those not drawn yet (the copy is
                    // drawn a show delay late; a strike's `from` is the attacker's place when it hit, which
                    // on a short trip is newer than what our copy shows). A new scene starts the ring again:
                    // a place of the last scene is no place of this one (a room change mid-swing). The
                    // last scene's samples that came in this same tick are still in the queue and newer
                    // than what we pushed: only samples from the one that set the scene on are taken.
                    if (s.scene != g.copy_scene[n]) {
                        g.copy_scene[n] = s.scene;
                        g.copy_from_seq[n] = player->scene_sequence();
                        g.copies[n].Clear();
                        g.copy_guards.Forget(n);  // build-pvp-shield-block-p1: a guard of the last scene
                    }
                    for (const auto& sample : player->samples()) {
                        const std::uint64_t t = sample.time.server_time_us;
                        if (!CoopPvpNative::SampleOfScene(sample.time.sequence, g.copy_from_seq[n])) continue;
                        if (t != 0 && t > g.copy_pushed_us[n]) {
                            g.copies[n].Push(t, sample.position);
                            g.copy_pushed_us[n] = t;
                            // build-pvp-shield-block-p1: its guard (component 12; an older peer sends none)
                            if (sample.guard_state) {
                                g.copy_guards.Push(n, t, *sample.guard_state, sample.rotation, sample.position);
                            }
                        }
                    }
                }
            }
        });
        if (scene != g.own_scene) {
            g.own_scene = scene;
            g.own.Clear();
            g.guard.Clear();
            std::lock_guard lock(g.mutex);
            g.form_swings.Reset();  // design-owner5c-u10: a load starts the form contacts again (new copies)
        }
        if (reading) {
            g.own.Push(server_now_us, reading->position);
            // The game's guard (EquipmentUser +0x13a0 bit 5: the shield up in any AS slot, the upper body's too) and
            // the Z-target stance that narrows its angle (CoopPvpNative::Guarding, gap 5).
            std::optional<std::string_view> main_anim;
            if (reading->animation) main_anim = reading->animation->name;
            const auto our_words = CoopObjects::OurLinkGuardWords();
            g.guard.Push(server_now_us, CoopPvpNative::GuardOn(our_words, main_anim),
                         main_anim && CoopPvpNative::LockOnStance(*main_anim), reading->rotation, reading->position);
            // build-pvp-shield-block-p1 N1: the game's bit on our own Link, once per change (at most 64 a run).
            if (const auto bit = CoopPvpNative::GameGuardBit(our_words); bit && bit != g.our_guard_said) {
                if (g.our_guard_lines < 64) {
                    ++g.our_guard_lines;
                    LOG_INFO(Core, "coop: pvp: our guard bit {} -> {} (main AS {})",
                             g.our_guard_said ? (*g.our_guard_said ? 1 : 0) : 0, *bit ? 1 : 0,
                             main_anim ? std::string(*main_anim) : std::string("?"));
                }
                g.our_guard_said = bit;
            }
        }
    }
    // fix-form-target-player-0142: the players our lock-on can take (their copy the _Pvp actor, so up; in our scene),
    // where our copies show them now, for our own form's ZL hold (CoopFormAnchor::NearPlayerAhead).
    {
        std::vector<CoopFormAnchor::NearPlayer> near;
        for (std::uint8_t n = 1; pvp_on && scene && n <= proto::kMaxPlayers; ++n) {
            if (n != self && (wants & Bit(n)) != 0 && shown[n].known && shown[n].scene == scene) {
                near.push_back({n, shown[n].position, {}});
            }
        }
        CoopFormAnchor::TheNearPlayers().Publish(std::move(near));
    }
    // build-pvp-shield-block-p1: the copies whose shown guard faces our Link now, for the Life step (no flinch there).
    {
        std::uint32_t guards = 0;
        for (std::uint8_t n = 1; pvp_on && reading && n <= proto::kMaxPlayers; ++n) {
            if (n != self && (wants & Bit(n)) != 0 && shown[n].known &&
                CoopPvpNative::WithholdsFlinch(g.copy_guards, n, shown[n].at_us, reading->position)) {
                guards |= Bit(n);
            }
        }
        CoopPvpNative::TheCopyGuardFlags().Set(guards);
        // build-pvp-guard-reaction-p3: the same copies get the game's guard word in their Life step (the attacker's
        // bounce off their shield), never a formed player's Foe copy, none while we are formed.
        std::uint32_t foes = 0;
        for (std::uint8_t n = 1; guards != 0 && n <= proto::kMaxPlayers; ++n) {
            const std::uint64_t body = (guards & Bit(n)) != 0 ? CoopPuppet::TheDirector().LivePvpActor(n) : 0;
            if (body != 0 && CoopFormCopiesGame::FoeCopyOf(body) == n) foes |= Bit(n);
        }
        CoopPvpNative::TheCopyGuardFlags().SetWords(
            CoopPvpNative::CopyWordBits(guards, foes, CoopEnemyFormsGame::OurFormActor() != 0));
    }
    // build-pvp-shield-block-p1 N2: what our Link plays half a second after a strike our game said guarded.
    while (!g.guarded_watch.empty() && SteadyUs() >= g.guarded_watch.front().due_us) {
        const auto w = g.guarded_watch.front();
        g.guarded_watch.pop_front();
        LOG_INFO(Core, "coop: pvp: guarded strike {} of P{}: main AS {} 500 ms later", w.seq, w.attacker,
                 reading && reading->animation ? reading->animation->name : std::string("?"));
    }
    // The attacker's weapon as PLAYER_EQUIP names it (path B's BaseAttack).
    const auto weapon_of = [&](std::uint8_t number) -> std::uint32_t {
        std::uint32_t id = CoopPvpNative::kWeaponNone;
        session->with_client([&](coop::net::Client& client) {
            if (const auto* p = client.find_player(number); p != nullptr && p->equipment && p->equipment->weapon) {
                id = CoopPvpNative::WeaponOf(*p->equipment->weapon);
            }
        });
        return id;
    };
    // sweep-fix-b1: every player's weapon for MeleeAmount (the old 242 of a native attacker), one read a frame.
    session->with_client([&](coop::net::Client& client) {
        for (std::uint8_t n = 1; n <= proto::kMaxPlayers; ++n) {
            std::uint32_t id = CoopPvpNative::kWeaponNone;
            if (const auto* p = client.find_player(n); p != nullptr && p->equipment && p->equipment->weapon) {
                id = CoopPvpNative::WeaponOf(*p->equipment->weapon);
            }
            g.weapons[n].store(id, std::memory_order_relaxed);
        }
    });

    std::vector<proto::Message> send;

    // Our game this frame, as every strike and every sword gate sees it.
    CoopPvp::Local local;
    local.self = self;
    local.scene = scene;
    local.status = status;
    local.event = reading && coop::host::our_link_in_event(reading->event_running.value_or(false),
                                                           reading->event_whose);
    local.life = CoopObjects::OurLinkLife();
    if (g.form_check.want >= 0 && server_now_us >= g.form_check.due_us) {
        // design-form-damage D1 (N6): did the form's Life take the strike's amount as it is (b = a - q)?
        if (g.form_checks_said < 64) {
            ++g.form_checks_said;
            const auto pair = CoopEnemyFormsGame::OurFormLifePair();
            const char* verdict = !pair                        ? "not read (the form ended)"
                                  : pair->life == g.form_check.want ? "taken as it is"
                                  : pair->life < g.form_check.want  ? "MORE taken: double defence? (design-form-damage N6)"
                                                                    : "NOT taken (or less: design-form-damage N6)";
            LOG_INFO(Core, "coop: pvp: strike on our form: form life {} {} ms later (P{}'s strike {} wanted {}): {}",
                     pair ? std::to_string(pair->life) : std::string("not read"), kFormLifeCheckUs / 1000,
                     g.form_check.attacker, g.form_check.seq, g.form_check.want, verdict);
        }
        g.form_check = {};
    }
    local.rising = CoopPvp::Rising(server_now_us);  // pvp-feel: just up again, kept off (KeptOff) for the gate too
    if (!reading) {
        local.status |= proto::status::loading;  // no Link to read: a load
    }
    const auto dbno = CoopDbno::Shown();
    const bool downed = dbno && dbno->kind == CoopDbno::View::Kind::downed;
    // design-pvp-nut-stun: a stun of our Link ends on PvP off, a scene change, our Link down or lifted, our form on.
    CoopPvpStunGame::Frame(pvp_on, scene, downed, CoopEnemyFormsGame::OurFormOn(), CoopLiftPlayerGame::Carried(),
                           reading && reading->animation
                               ? std::optional<std::string_view>(reading->animation->name)
                               : std::nullopt);
    const auto view_of = [&](std::uint8_t a) {
        CoopPvpNative::StrikeView view;
        view.local = local;
        view.attacker = CoopPvp::Hitter{shown[a].scene, shown[a].status, a != 0 && shown[a].known};
        view.downed = downed;
        view.own = &g.own;
        view.attacker_ring = a != 0 ? &g.copies[a] : nullptr;
        view.attacker_fell_us = g.falls[a].Since();
        return view;
    };
    g.mercy.Since(CoopPvp::LastHurt());  // one mercy for both paths (row 309, review-c123-25)

    // 0. Gap 4: the hits our Life step took from the others' copies' swords since the last frame (the game dealt
    //    them already: knockback, hurt, its own count), then each player's gate for the next ones.
    std::deque<NativeHit> natives;
    {
        std::lock_guard lock(g.native_mutex);
        natives.swap(g.native_hits);
    }
    for (const NativeHit& h : natives) {
        if (h.refused) {
            ++g.native_refused;
            LOG_INFO(Core, "coop: pvp native: P{}'s copy's sword reached our Link while its gate is closed: the game "
                           "took 0 ({} refused so far; {})", h.number, g.native_refused,
                     h.owed ? "a strike was owed, the game counted 0" : "no strike owed");
            continue;
        }
        if (h.carried) {
            // fix-pvp-gate-closed-hits-0142: path B took this swing's strike already (mercy, Paid, result sent);
            // the game's own hit dealt it, so no credit, no PVP_HURT and no hand-over here.
            LOG_INFO(Core, "coop: pvp native: P{}'s copy's sword carried its strike {} (took {}): one reaction, one "
                           "take", h.number, h.seq, h.amount);
            if (h.life_after) {
                local.life = h.life_after;
            }
            continue;
        }
        ++g.native_taken;
        g.native_ledger.Note(h.number, h.amount, server_now_us);
        if (h.amount > 0 && server_now_us != 0) {
            g.mercy.Taken(server_now_us);
            CoopPvp::NoteHurt(server_now_us);  // today's PVP_HIT path's mercy too
        }
        // Its melee 242 is dropped from now on, as after its first sword strike (gap 8's per-kind hand-over).
        g.struck_us.fetch_or(Bit(h.number), std::memory_order_relaxed);
        bool fresh = false;
        {
            std::lock_guard lock(g.ledger_mutex);
            fresh = g.ledger.Struck(h.number, CoopPvpNative::LegacyKey::melee);
        }
        if (fresh) {
            LOG_INFO(Core, "coop: pvp native: P{}'s copy hits our Link in our game: its melee PVP_HIT is dropped from "
                           "now on", h.number);
        }
        LOG_INFO(Core, "coop: pvp native: P{}'s copy's sword hit our Link here (matched by its {}): the game took {}, "
                       "life {}; the credit waits for its strike ({} native hits so far)", h.number,
                 h.exact ? "actor" : "place", h.amount, h.life_after ? *h.life_after : -1, g.native_taken);
        if (h.amount > 0) {
            proto::PvpHurt hurt;  // the chat line (PVP_HURT 243, docs 5.7), at once
            hurt.attacker = h.number;
            hurt.amount = std::clamp<std::int32_t>(h.amount, 0, proto::kMaxPvpLife);
            hurt.life =
                std::clamp<std::int32_t>(h.life_after.value_or(local.life.value_or(0)), 0, proto::kMaxPvpLife);
            hurt.flags = hurt.life <= 0 ? proto::pvp_hurt::died : 0;
            send.emplace_back(hurt);
        }
        if (h.life_after) {
            local.life = h.life_after;
        }
    }
    // design-form-damage D3 step 3: a formed player's Foe copy hit our Link (or our form) in our game: PVP_HURT.
    for (const proto::PvpHurt& hurt : CoopFormCopiesGame::TakeFoeHurts()) {
        send.emplace_back(hurt);
    }
    for (const auto& [n, c] : g.native_ledger.Expire(server_now_us)) {
        ++g.native_unsettled;
        LOG_INFO(Core, "coop: pvp native: P{}'s native hit ({} taken) had no strike in {} ms: its game did not see "
                       "it; it stays taken ({} so far)", n, c.amount, CoopPvpNative::kCreditUs / 1000,
                 g.native_unsettled);
    }
    // Each player's gate (GateOpen), again after the strikes: a strike path B took closes its player's gate and our
    // mercy this same frame, before the replay of it reaches our Life step.
    const auto update_gates = [&] {
        std::uint32_t open = 0;
        for (std::uint8_t n = 1; server_now_us != 0 && n <= proto::kMaxPlayers; ++n) {
            if (n == self) {
                continue;
            }
            CoopPvpNative::GateInput in;
            in.pvp_on = pvp_for(n);
            in.wanted = (wants & Bit(n)) != 0;
            in.kept_off = CoopPvpNative::KeptOff(view_of(n), server_now_us);
            in.mercy = g.mercy.Refuses(server_now_us);
            in.paid = g.native_ledger.PaidNow(n, server_now_us);
            if (CoopPvpNative::GateOpen(in)) {
                open |= Bit(n);
            }
        }
        g.blades_open.store(open, std::memory_order_relaxed);
        if (open != g.blades_logged) {
            // (each change: a hit's mercy closes and opens it; a few lines a fight)
            LOG_INFO(Core, "coop: pvp native: the copies' swords that can hit our Link here: players {:#x}",
                     open >> 1);
            g.blades_logged = open;
        }
    };
    update_gates();

    // 1. Ours hitting them: our game's own hit on a _Pvp copy (the walk read its record) is a strike.
    for (const auto& hit : copy_hits) {
        const Shown& v = shown[hit.victim <= proto::kMaxPlayers ? hit.victim : 0];
        if (!pvp_for(hit.victim) || (wants & Bit(hit.victim)) == 0) {
            continue;  // the mode changed under it: the server would drop it too
        }
        const auto strike = CoopPvpNative::MakeStrike(hit, self, g.seq + 1, v.at_us, v.position);
        if (!strike) {
            const auto n = ++g.not_ours;
            if ((n & (n - 1)) == 0) {
                LOG_INFO(Core, "coop: pvp native: a hit on P{}'s copy is not ours ({} so far): not sent", hit.victim,
                         g.not_ours);
            }
            continue;
        }
        // One strike per swing (CoopPvpNative::SwingOnce): the attack that already struck this victim touching it
        // again, with nothing counted by our game, is not a second hit.
        if (g.swing_once.Again(hit)) {
            const auto n = ++g.swing_agains;
            if ((n & (n - 1)) == 0) {
                LOG_INFO(Core, "coop: pvp native: a hit on P{}'s copy by the attack that already struck it (attack id "
                               "{:#x}), our game counted 0: the same swing, not sent ({} so far)", hit.victim,
                         hit.attack, n);
            }
            continue;
        }
        g.seq = strike->seq;
        if (strike->source == proto::PvpSource::shot && strike->amount == 0 &&
            hit.cause == static_cast<std::uint8_t>(proto::DamageCause::hookshot)) {
            g.hook_stuns.Sent(strike->victim, strike->seq);  // F2: its taken / 0 result starts the look on our copy
        }
        if (const auto key = CoopPvpNative::KeyOfStrike(
                strike->source, hit.cause != 0 ? std::optional<std::uint8_t>(hit.cause) : std::nullopt)) {
            std::lock_guard lock(g.ledger_mutex);
            g.ledger.Sent(strike->victim, strike->seq, *key);
        }
        LOG_INFO(Core, "coop: pvp native: strike {} on P{} (source {}, our game counted {}) seen at {}; U7: our main AS "
                       "{}, weapon {}", strike->seq, strike->victim, static_cast<int>(strike->source), strike->amount,
                 strike->seen_us, reading && reading->animation ? reading->animation->name : std::string("?"),
                 weapon_of(self));
        send.emplace_back(*strike);
        if (hit.withheld) {
            // build-pvp-shield-block-p1: its Life step took 0 (the copy guards toward us); the victim's result settles it.
            g.withheld.Note(strike->victim, strike->seq);
            ++g.withheld_n;
            LOG_INFO(Core, "coop: pvp: strike {} on P{}: flinch withheld (P{} guards toward us; {} so far)", strike->seq,
                     strike->victim, strike->victim, g.withheld_n);
        }
    }

    // 2. Theirs hitting us: path B, our game decides (5.6).
    if (!strikes.empty()) {
        std::optional<std::string_view> anim;
        if (reading && reading->animation) {
            anim = reading->animation->name;
        }
        const std::uint64_t now_us = server_now_us;
        for (const auto& s : strikes) {
            const std::uint8_t a = s.player_number <= proto::kMaxPlayers ? s.player_number : 0;
            CoopPvpNative::StrikeView view = view_of(a);
            // design-form-damage D1: with our form on, the strike is judged against the form's own life.
            const auto form_pair = CoopEnemyFormsGame::OurFormLifePair();
            view.local.life = CoopPvpNative::StrikeLife(
                view.local.life, CoopEnemyFormsGame::OurFormOn(),
                form_pair ? std::optional<std::int32_t>(form_pair->life) : std::nullopt);
            // weapon_range: WeaponParam.Range is not read yet (the 1.3 m floor). Gap 8: a shot's or blast's object
            // path and a cast, from that player's own messages (MadePaths, CastWatch).
            {
                std::lock_guard lock(g.mutex);
                if (s.source == proto::PvpSource::shot || s.source == proto::PvpSource::blast) {
                    view.object_gap = g.made.Gap(s.object, a, s.at, SteadyUs());
                }
                view.attacker_cast = g.casts.Casting(a, SteadyUs());
            }
            CoopPvpNative::PathBInput in;
            in.weapon = weapon_of(a);
            const proto::Vec3 at_self = reading ? reading->position : proto::Vec3{};
            // Now, or when the attacker's copy of us showed it (5.6: a shield raised or lowered just before).
            // The game's guard rule (gap 5): its guard bit, its angle, narrower while Z-targeting.
            const auto words = CoopObjects::OurLinkGuardWords();
            const bool guard_on = CoopPvpNative::GuardOn(words, anim);
            const bool lock_on = anim && CoopPvpNative::LockOnStance(*anim);
            in.guarding = CoopPvpNative::GuardsStrike(
                reading && CoopPvpNative::Guarding(guard_on, lock_on, reading->rotation, at_self, s.from), g.guard, s);
            if (anim && g.guard_names.size() < 64 && g.guard_names.insert(std::string(*anim)).second) {
                LOG_INFO(Core, "coop: pvp native: U5: our Link's main AS at a strike: {} (name guard {}, lock-on {})",
                         *anim, CoopPvpNative::GuardAnim(*anim) ? "yes" : "no", lock_on ? "yes" : "no");
            }
            // The game's own guard bits at each strike (at most 256 lines a run): what Guarding used, beside the
            // old AS name rule, for the owner's logs.
            static std::uint32_t guard_bit_lines = 0;
            if (guard_bit_lines < 256) {
                ++guard_bit_lines;
                if (words) {
                    const auto part = static_cast<std::uint32_t>(*words & 0xff);
                    const auto eu = static_cast<std::uint32_t>((*words >> 8) & 0xffffffffu);
                    const bool as_guard = anim && CoopPvpNative::GuardAnim(*anim);
                    LOG_INFO(Core, "coop: pvp native: U5 bits at P{}'s strike {}: player +0x32 {:#04x} (bit 4 {}), "
                                   "EquipmentUser +0x13a0 {:#010x} (bit 5 {}), AS guard {}, lock-on {}, guarded {}",
                             a, s.seq, part, (part >> 4) & 1u, eu, (eu >> 5) & 1u, as_guard ? "yes" : "no",
                             lock_on ? "yes" : "no", in.guarding ? "yes" : "no");
                } else {
                    LOG_INFO(Core, "coop: pvp native: U5 bits at P{}'s strike {}: not read (the AS name rule; guarded "
                                   "{})", a, s.seq, in.guarding ? "yes" : "no");
                }
            }
            std::optional<std::uint8_t> object_cause;
            if (s.source == proto::PvpSource::shot || s.source == proto::PvpSource::blast) {
                std::lock_guard lock(g.mutex);
                object_cause = g.made.Cause(s.object, a, SteadyUs());
            }
            // build-pvp-shield-block-p2b: our shield's own table (ShieldParam BadConditionAttackGuard) against the
            // strike's condition: a Deku Shield fails a fire or ice strike; the hit lands as guard_broken.
            if (in.guarding) {
                std::uint32_t shield = CoopPvpNative::kShieldNone;
                if (const auto& e = session->sampler().last_equipment(); e && e->shield) {
                    shield = CoopPvpNative::ShieldOf(*e->shield);
                }
                const auto condition = CoopPvpNative::StrikeCondition(s.source, object_cause);
                in.guard_fails = CoopPvpNative::GuardFails(g.tables, shield, condition);
                if (in.guard_fails) {
                    LOG_INFO(Core, "coop: pvp: guard of P{} fails P{}'s strike {} (shield {}, condition {}: "
                                   "BadConditionAttackGuard false)", self, a, s.seq, shield,
                             static_cast<int>(*condition));
                }
            }
            const auto strike_key = CoopPvpNative::KeyOfStrike(s.source, object_cause);
            std::optional<std::int32_t> legacy_paid;
            if (strike_key && s.victim == self) {
                // Row 388: the same swing's 242 that already took life here (the cross-path guard; no mercy).
                std::lock_guard lock(g.ledger_mutex);
                legacy_paid = g.ledger.SettleTaken(a, *strike_key, now_us);
            }
            g.mercy.Since(CoopPvp::LastHurt());  // closes the native gate only (row 388: no mercy refusal)
            const auto d =
                CoopPvpNative::DecidePathB(s, a != 0 && pvp_for(a), view, in, g.tables, g.seq_gate, g.mercy, now_us,
                                           &g.native_ledger, legacy_paid, &g.known_counts,
                                           CoopPvpNative::StunGate{CoopPvpStunGame::Refuses(),
                                                                   CoopLiftPlayerGame::Carried(),
                                                                   object_cause.value_or(0)});
            if (!d) {
                continue;  // not ours, a repeated seq, PvP off: no answer
            }
            g.struck_us.fetch_or(Bit(a), std::memory_order_relaxed);
            if (d->take > 0) {
                // Row 388: what the rewind (5.6) would have refused; the strike is the attacker's word and is taken.
                if (const auto would = CoopPvpNative::Refusal(s, view, now_us)) {
                    ++g.trusted;
                    LOG_INFO(Core, "coop: pvp native: P{}'s strike {} taken on the attacker's word (the rewind says "
                                   "outcome {}, {} ms old; {} so far)", a, s.seq, static_cast<int>(*would),
                             s.seen_us <= now_us ? (now_us - s.seen_us) / 1000 : 0, g.trusted);
                }
            }
            if (const auto key = strike_key) {
                bool fresh = false;
                {
                    std::lock_guard lock(g.ledger_mutex);
                    fresh = g.ledger.Struck(a, *key);
                }
                if (fresh) {
                    LOG_INFO(Core, "coop: pvp native: P{}'s game hits our copy natively with item kind {} (source {}): "
                                   "its PVP_HIT of that kind is dropped from now on", a, static_cast<int>(*key),
                             static_cast<int>(s.source));
                }
            }
            ++g.judged;
            const auto outcome = static_cast<std::size_t>(d->result.outcome);
            if (outcome < g.outcomes.size()) ++g.outcomes[outcome];
            if (d->result.outcome == proto::PvpOutcome::guarded && g.guarded_watch.size() < 16) {
                g.guarded_watch.push_back({a, s.seq, SteadyUs() + 500'000});  // build-pvp-shield-block-p1 N2
            }
            // build-pvp-guard-reaction-p3: the take-0 replay of a guarded strike also gives our Link the game's guard
            // word for one Life step (coop_hookshot's LIFE_STEP writes it): the game's guard push and clang.
            if (CoopPvpNative::ArmsVictimWord(d->result.outcome, CoopEnemyFormsGame::OurFormActor() != 0)) {
                CoopPvpNative::TheOurGuardWord().Arm(s.seq);
            }
            if (d->result.outcome == proto::PvpOutcome::late || d->result.outcome == proto::PvpOutcome::out_of_reach ||
                d->result.outcome == proto::PvpOutcome::kept_off) {
                // Gap 9: the refusal rate this connection (late, out of reach, kept off of all judged).
                LOG_INFO(Core, "coop: pvp native: P{}'s strike {} (source {}) refused (outcome {}, {} ms old): refused "
                               "so far late {}, out of reach {}, kept off {} of {} judged", a, s.seq,
                         static_cast<int>(s.source), static_cast<int>(d->result.outcome),
                         s.seen_us <= now_us ? (now_us - s.seen_us) / 1000 : 0,
                         g.outcomes[static_cast<std::size_t>(proto::PvpOutcome::late)],
                         g.outcomes[static_cast<std::size_t>(proto::PvpOutcome::out_of_reach)],
                         g.outcomes[static_cast<std::size_t>(proto::PvpOutcome::kept_off)], g.judged);
            }
            const auto apply = CoopPvpNative::ApplyPathB(*d, CoopEnemyFormsGame::OurFormOn());
            if (apply == CoopPvpNative::PathBApply::stun) {
                // design-pvp-nut-stun: no life, no record replayed, no NoteHurt: our Link's own Paralyze for
                // kStunMs. Phase 2: with our form on, the form's input door is shut for kStunMs and it flinches once
                // (AskReaction, streamed to the others' copies by FORM_MOVES); no heart lost either way.
                if (CoopEnemyFormsGame::OurFormOn()) {
                    if (CoopPvpStunGame::Start(a, s.seq, true)) {
                        CoopEnemyFormsGame::AskReaction();
                        LOG_INFO(Core, "coop: pvp native: P{}'s strike {} is a nut's stun: our form flinches and is "
                                       "held {} ms", a, s.seq, CoopPvpStun::kStunMs);
                    } else {
                        LOG_INFO(Core, "coop: pvp native: P{}'s strike {} is a nut's stun: one runs or just ended, "
                                       "our form not held again", a, s.seq);
                    }
                } else if (CoopPvpStunGame::Start(a, s.seq)) {
                    LOG_INFO(Core, "coop: pvp native: P{}'s strike {} is a {}'s stun: our Link is held {} ms", a, s.seq,
                             CoopPvpNative::IsNutFlashWords(s.kind[0], s.kind[1]) ? "nut" : "hook",
                             CoopPvpStun::kStunMs);
                } else {
                    LOG_INFO(Core, "coop: pvp native: P{}'s strike {} is a nut's stun: one runs or just ended, not "
                                   "held again", a, s.seq);
                }
            } else if (apply == CoopPvpNative::PathBApply::form_life) {
                // design-form-damage D1 step 2: our enemy form is us (our Link's sensors no-hit): the game's own hit
                // on the form's Life with the strike's amount and kind (the hitter's game applied the defence: N6).
                // Its reaction and death are the enemy's own; Link's hearts are never touched.
                CoopPvp::NoteHurt(now_us);
                const std::int32_t q = CoopPvpNative::FormTake(d->take, form_pair ? form_pair->max : 0);
                CoopObjects::HurtOurForm(CoopEnemyFormsGame::OurFormActor(), q, s.at, s.from, s.kind);
                CoopHvGame::NoteFormHit(a);  // Heroes vs Villains: the killer if the form dies of it
                CoopEnemyFormsGame::AskReaction();  // design-forms-pvp-hit P2: the form flinches on every screen
                if (CoopPvpStunGame::Struck()) {
                    // design-pvp-nut-stun phase 2: a struck stunned form flinches and is free (as a Link round ends on
                    // a reaction verb)
                    LOG_INFO(Core, "coop: pvp stun: P{}'s strike {} hit our held form: the stun ends", a, s.seq);
                } else if (CoopPvpNative::StunAfterHit(s, *d, CoopLiftPlayerGame::Carried())) {
                    // phase 4: a boomerang also holds our form (its damage taken above either way, s1)
                    LOG_INFO(Core, "coop: pvp stun: boomerang on our form (P{}'s strike {}): {}", a, s.seq,
                             CoopPvpStunGame::Start(a, s.seq, true) ? "held 2000 ms"
                                                                   : "one runs or just ended: damage only");
                }
                const std::int32_t before = d->result.life + d->take;
                LOG_INFO(Core, "coop: pvp: strike on our form: {} quarters, form life {} -> {} (P{}'s strike {}, {})",
                         q, before, d->result.life, a, s.seq,
                         d->from == CoopPvpNative::CountFrom::table ? "our tables" : "path B's amount");
                g.form_check = {d->result.life, now_us + kFormLifeCheckUs, a, s.seq};
            } else if (apply == CoopPvpNative::PathBApply::link_native) {
                if (d->take > 0) CoopPvp::NoteHurt(now_us);  // today's PVP_HIT path's mercy too
                CoopObjects::HurtOurLinkNative(d->take, s.at, s.from, s.kind, a);
                local.life = d->result.life;
                if (d->take > 0 && s.source == proto::PvpSource::sword) {
                    // fix-pvp-gate-closed-hits-0142: owed until the replay deals it, or P(a)'s copy's sword reaching
                    // our Link carries it (OnOurLinkStep). After the ask, so a carry always finds its give.
                    std::lock_guard owed_lock(g.native_mutex);
                    g.owed.Owe(a, d->take, s.seq, SteadyUs());
                }
                if (CoopPvpNative::StunAfterHit(s, *d, CoopLiftPlayerGame::Carried())) {
                    // design-pvp-nut-stun phase 4: the boomerang keeps its damage (above) and also stuns: the round
                    // starts now, the hit's own flinch passes once (after_hit). The mercy refuses only the round (s1).
                    LOG_INFO(Core, "coop: pvp stun: boomerang on our Link (P{}'s strike {}, took {}): {}", a, s.seq,
                             d->take,
                             CoopPvpStunGame::Start(a, s.seq, false, true) ? "held 2000 ms after its flinch"
                                                                          : "one runs or just ended: damage only");
                }
            }
            LOG_INFO(Core, "coop: pvp native: P{}'s strike {}: outcome {}, take {} ({}; attacker's game counted {}), "
                           "life {}; strength {:#010x}", a, s.seq, static_cast<int>(d->result.outcome), d->take,
                     d->from == CoopPvpNative::CountFrom::native   ? "settled: our game dealt it already"
                     : d->from == CoopPvpNative::CountFrom::table  ? "our tables"
                     : d->from == CoopPvpNative::CountFrom::game   ? "the game's count"
                     : d->from == CoopPvpNative::CountFrom::capped ? "over our ceiling for its weapon: capped"
                     : d->from == CoopPvpNative::CountFrom::known
                         ? "the game counted 0: its last count for this weapon and kind"
                     : d->from == CoopPvpNative::CountFrom::weapon
                         ? "the game counted 0: the weapon's own BaseAttack (no count of this kind yet)"
                         : "today's sword amount: the game counted 0, a weapon our tables do not name",
                     s.amount, d->result.life, CoopHitReplay::ReplayStrength(CoopPvpNative::KindStrength(s.kind)));
            send.emplace_back(d->result);
            if (d->replay && d->take > 0) {
                // The chat line (PVP_HURT 243, docs 5.7).
                proto::PvpHurt hurt;
                hurt.attacker = a;
                hurt.amount = d->take;
                hurt.life = d->result.life;
                hurt.flags = d->result.life <= 0 ? proto::pvp_hurt::died : 0;
                send.emplace_back(hurt);
            }
        }
    }

    update_gates();

    // 3. Results about others: the third game replays a landed kind on its copy of the victim; the attacker
    //    notes a guard (U6: its own game may have clanged on the copy's shield already).
    for (const auto& r : results) {
        // Gap 8: the victim answered one of our strikes (any outcome): it judges that item kind natively.
        if (r.attacker == self && self != 0 && r.player_number != 0 && r.player_number != self) {
            std::optional<CoopPvpNative::LegacyKey> key;
            {
                std::lock_guard lock(g.ledger_mutex);
                key = g.ledger.Answered(r.player_number, r.seq);
            }
            if (key) {
                LOG_INFO(Core, "coop: pvp native: P{} judges our strikes of item kind {} natively: our PVP_HIT of that "
                               "kind for it is not sent from now on", r.player_number, static_cast<int>(*key));
            }
        }
        // design-pvp-nut-stun phase 3: the stun look on our copy of the victim (attacker's and third games)
        switch (CoopPvpNative::CopyStunOf(r, self)) {
        case CoopPvpNative::CopyStunLook::start:
            CoopPvpStunGame::CopyLook(r.player_number, true);
            LOG_INFO(Core, "coop: pvp stun: P{} was stunned by P{}'s nut (strike {}): stun look on our copy {} ms",
                     r.player_number, r.attacker, r.seq, CoopPvpStun::kStunMs);
            break;
        case CoopPvpNative::CopyStunLook::start_on_pose:
            CoopPvpStunGame::CopyLook(r.player_number, true, true);  // F1: only while the copy shows the stun pose
            LOG_INFO(Core, "coop: pvp stun: P{} was stunned by P{}'s boomerang (strike {}): stun look on our copy "
                           "(on its pose, up to {} ms)", r.player_number, r.attacker, r.seq, CoopPvpStun::kStunMs);
            break;
        case CoopPvpNative::CopyStunLook::end:
            CoopPvpStunGame::CopyLook(r.player_number, false);
            break;
        case CoopPvpNative::CopyStunLook::none:
            if (g.hook_stuns.Taken(r, self)) {
                CoopPvpStunGame::CopyLook(r.player_number, true);  // F2: our hook's stun, taken
                LOG_INFO(Core, "coop: pvp stun: P{} was stunned by our hook (strike {}): stun look on our copy {} ms",
                         r.player_number, r.seq, CoopPvpStun::kStunMs);
            }
            break;
        }
        // build-pvp-shield-block-p1: our strike whose flinch our copy did not show, or one it showed that was guarded.
        switch (CoopPvpNative::SettleWithheld(g.withheld, r, self)) {
        case CoopPvpNative::WithheldSettle::replay:
            if (const std::uint64_t actor = CoopPuppet::TheDirector().LivePvpActor(r.player_number)) {
                CoopObjects::ReplayOnCopy(actor, r.amount, r.at, r.kind);
            }
            LOG_INFO(Core, "coop: pvp: withheld strike {}: P{} says {}, replayed now", r.seq, r.player_number,
                     r.outcome == proto::PvpOutcome::guard_broken ? "guard_broken" : "taken");
            break;
        case CoopPvpNative::WithheldSettle::nothing:
            LOG_INFO(Core, "coop: pvp: withheld strike {}: P{} says {}", r.seq, r.player_number,
                     r.outcome == proto::PvpOutcome::guarded ? std::string("guarded")
                                                             : "outcome " + std::to_string(static_cast<int>(r.outcome)));
            break;
        case CoopPvpNative::WithheldSettle::mismatch:
            ++g.withheld_mismatch;
            LOG_INFO(Core, "coop: pvp: strike {}: we showed a hit, P{} guarded ({} so far)", r.seq, r.player_number,
                     g.withheld_mismatch);
            break;
        case CoopPvpNative::WithheldSettle::none:
            break;
        }
        switch (CoopPvpNative::PlayResult(r, self)) {
        case CoopPvpNative::ResultPlay::replay_on_copy:
            if (const std::uint64_t actor = CoopPuppet::TheDirector().LivePvpActor(r.player_number)) {
                CoopObjects::ReplayOnCopy(actor, r.amount, r.at, r.kind);
                LOG_INFO(Core, "coop: pvp native: P{} hit P{} (outcome {}): replayed on our copy", r.attacker,
                         r.player_number, static_cast<int>(r.outcome));
            }
            break;
        case CoopPvpNative::ResultPlay::attacker_recoil:
            LOG_INFO(Core, "coop: pvp native: P{} guarded our strike {} (U6: the recoil is the game's own clang "
                           "on the copy's shield, if it played)", r.player_number, r.seq);
            break;
        case CoopPvpNative::ResultPlay::none:
            if (r.attacker == self) {
                LOG_INFO(Core, "coop: pvp native: P{} answered our strike {}: outcome {}, took {}, life {}",
                         r.player_number, r.seq, static_cast<int>(r.outcome), r.amount, r.life);
            }
            break;
        }
    }

    // design-owner5c-u10: one judge for a form's hit. Our game's own form contact on a copy took nothing (its Life step
    // set the sum to 0); the victim's game judged it and its PVP_HURT says what landed: the game's own hit is replayed on
    // our copy of the victim (its flinch), with the kind words of the contact we zeroed. Our own form's hits (attacker
    // = us) and, in a third game, the hits of a former we show as a Foe copy.
    {
        const bool formed = CoopEnemyFormsGame::OurFormActor() != 0;
        const std::uint64_t at_us = SteadyUs();
        if (g.form_was_on && !formed) {
            g.form_ended_us = at_us;
        }
        g.form_was_on = formed;
        for (const proto::PvpHurt& h : hurts) {
            if (CoopPvpNative::GuardedOurForm(h, self)) {
                // fix-torch-slug-glide-stuck-0144 F3: the victim's word decides the Repelled (the game's own, after the
                // contact our Life step zeroed, is not run): our form's body plays it once, the kind's root willing.
                CoopEnemyFormsGame::AskRepelled();
                if (const auto n = ++g.form_guarded; n <= 16 || (n & (n - 1)) == 0) {
                    LOG_INFO(Core, "coop: pvp native: P{} guarded our form's swing (no flinch on our copy; {} so far)",
                             h.player_number, n);
                }
                continue;
            }
            if (h.player_number == 0 || h.player_number > proto::kMaxPlayers || h.attacker == 0 ||
                h.attacker > proto::kMaxPlayers) {
                continue;
            }
            const std::uint8_t former = h.attacker == self ? 0 : h.attacker;
            const std::uint64_t former_body = former != 0 ? CoopPuppet::TheDirector().LivePvpActor(former) : 0;
            const bool shows_foe = former_body != 0 && CoopFormCopiesGame::FoeCopyOf(former_body) == former;
            CoopPvpNative::FormSwings::Found found;
            std::uint64_t own_hit_us = 0;
            {
                std::lock_guard lock(g.mutex);
                found = g.form_swings.For(former, h.player_number, at_us);
                own_hit_us = g.own_hit_us[h.player_number];
            }
            const bool held = found.source == CoopPvpNative::FormSwings::Source::contact;
            if (!CoopPvpNative::ReplayFormHurt(h, self, formed, g.form_ended_us, shows_foe, at_us, held, own_hit_us)) {
                continue;
            }
            // The victim's shown body: their Link's _Pvp copy, or their Foe copy while they are formed (D3: the Foe is
            // their LivePvpActor, CopyLives holds it).
            const std::uint64_t body = CoopPuppet::TheDirector().LivePvpActor(h.player_number);
            if (body == 0) {
                if (const auto n = ++g.form_no_body; (n & (n - 1)) == 0) {
                    LOG_INFO(Core, "coop: pvp native: P{} took {} form hit but no copy of them is shown here ({} so "
                                   "far)", h.player_number,
                             former == 0 ? std::string("our") : "P" + std::to_string(former) + "'s",
                             n);
                }
                continue;
            }
            CoopPvpNative::Vec3 at = found.at;
            if (!held && shown[h.player_number].known) {
                at = shown[h.player_number].position;  // (no contact's place: the victim where our copy shows them)
            }
            CoopObjects::ReplayOnCopy(body, h.amount, at, found.kind);
            const char* kind_from = held                                                      ? "from contact"
                                    : found.source == CoopPvpNative::FormSwings::Source::older ? "older"
                                                                                               : "none";
            if (const auto n = ++g.form_replays; n <= 64 || (n & (n - 1)) == 0) {
                LOG_INFO(Core, "coop: pvp native: P{} took {} form's hit ({} quarters, life {}{}): flinch replayed on "
                               "our copy (kind {}; {} so far)", h.player_number,
                         former == 0 ? std::string("our") : "P" + std::to_string(former) + "'s", h.amount, h.life,
                         (h.flags & proto::pvp_hurt::died) != 0 ? ", defeated" : "", kind_from, n);
            }
        }
    }

    const std::uint64_t now_us = SteadyUs();
    const bool say_due = say_now || now_us - g.say_at_us >= kNativeEveryUs;
    if (send.empty() && !say_due) {
        return;
    }
    session->with_client([&](coop::net::Client& client) {
        // fix-false-lost-lines-0143 (row 990): not connected (connecting, reconnecting, leaving) is no refusal: this
        // step sends nothing, said once per spell, and the say is not marked done, so it goes out on the first
        // connected step.
        const bool connected = client.state() == coop::net::State::connected;
        if (g.offline.Note(connected)) {
            LOG_INFO(Core, "coop: pvp native: the client is {}: this step's {} message(s) are not sent (a new "
                           "connection starts the strikes again; the native say goes out once connected)",
                     coop::net::to_string(client.state()), send.size() + (say_due ? 1 : 0));
        }
        if (!connected) {
            return;
        }
        if (say_due) {
            g.say_at_us = now_us;
            send.emplace_back(proto::PvpNative{proto::kPlayerSelf, CoopPvpNative::SayNative(true, pack_pvp)});
        }
        for (const auto& m : send) {
            if (!client.send(m)) {
                // Row 379: a send the codec's client rules refuse (connected: checked above) is said, never dropped
                // without a word: every strike was once refused here unseen.
                static std::atomic<std::uint32_t> refused{0};
                const auto n = refused.fetch_add(1, std::memory_order_relaxed) + 1;
                if ((n & (n - 1)) == 0) {
                    LOG_INFO(Core, "coop: pvp native: the client refused to send message type {} ({} so far)",
                             static_cast<int>(proto::type_of(m)), n);
                }
            }
        }
    });
}

} // namespace CoopPvpNativeGame
