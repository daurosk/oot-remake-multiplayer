// SPDX-License-Identifier: GPL-3.0-or-later
//
// Native puppets phase 3: lifting another player, the hook's side (coop_lift_player.h has the rules).
//
// Lifter: the director keeps where the game had each copy (CoopPuppet::WatchGamePlaces); Lifter sees the game's
// own lift on a copy and asks; from then on the director leaves that copy to the game (CoopPuppet::SetGameHolds)
// and its places go to the lifted game. Lifted: Victim decides; row 419: while lifted our REAL Link is held and
// thrown by the carrier's real Player copy's own Lifter (CoopPuppet::SetOurCarry), never put by us, and its input
// check answers "off" (OurInputOff, the input-off wrap).

#include "coop_lift_player_game.h"

#include "coop/protocol/scene_place.hpp"
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <iterator>
#include <map>
#include <optional>
#include <mutex>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

#include "common/logging.h"
#include "coop/host/event_owner.hpp"
#include "coop/host/session.hpp"
#include "coop/net/client.hpp"
#include "coop/net/sync_switches.hpp"
#include "coop/presence/presence.hpp"
#include "coop_dbno_game.h"
#include "coop_enemy_forms_game.h"
#include "coop_hv_spirit_game.h"
#include "coop_lift_prompt.h"
#include "coop_lift_player.h"
#include "coop_native_player_game.h"
#include "coop_objects.h"
#include "coop_pose.h"
#include "coop_puppet.h"
#include "coop_race_mode.h"
#include "coop_show_delay.h"
#include "coop_teleport_game.h"

namespace CoopLiftPlayerGame {
namespace {

namespace proto = coop::protocol;
using namespace CoopLiftPlayer;

constexpr std::uint64_t kShareEveryUs = 5'000'000;

std::uint64_t SteadyUs() {
    return static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now().time_since_epoch())
            .count());
}

const char* RefusalText(proto::LiftRefusal r) {
    switch (r) {
    case proto::LiftRefusal::none: return "yes";
    case proto::LiftRefusal::busy: return "busy (lifted already, or lifting)";
    case proto::LiftRefusal::event: return "in an event, a load or a menu";
    case proto::LiftRefusal::down: return "down";
    case proto::LiftRefusal::not_sharing: return "their game does not share lifts";
    case proto::LiftRefusal::freed: return "freed";
    case proto::LiftRefusal::too_far: return "too far";
    case proto::LiftRefusal::not_young: return "their age not read";
    }
    return "?";
}

const char* PhaseText(proto::LiftPhase p) {
    switch (p) {
    case proto::LiftPhase::held: return "held";
    case proto::LiftPhase::flying: return "flying";
    case proto::LiftPhase::landed: return "landed";
    }
    return "?";
}

struct Glue {
    std::atomic<bool> let_go{false};  // warp-held-softlock: LetGo, taken by the next Frame
    std::mutex mutex;
    std::deque<proto::LiftAsk> asks;        // network thread -> present thread
    std::deque<proto::LiftAnswer> answers;
    std::deque<proto::LiftPlace> places;
    bool share_now = true;                  // a new connection: say LIFT_SHARE at once
    // Our Link's input is off while this stamp (SteadyUs, 0 none) is fresh (InputOffFresh): the frame renews it
    // each frame while lifted, so a frame that stops being called gives the input back by itself.
    std::atomic<std::uint64_t> input_off_us{0};
    std::atomic<std::uint64_t> buttons_us{0};  // throw-fable-2: flying, our Link's buttons reach it (Step::buttons)
    // design-carry-free-actions P1: held free while this stamp (SteadyUs, 0 none) is fresh (renewed each held frame), and
    // the held asks' counts (game threads; the present thread logs them: HeldFreeLog).
    std::atomic<std::uint64_t> held_free_us{0};
    std::array<std::atomic<bool>, 512> held_passed{};  // main verbs our held Link's own asks passed, this hold
    std::array<bool, 512> held_passed_said{};          // (present thread)
    std::atomic<std::uint32_t> held_to_wait{0}, held_taken{0}, held_wrap18{0};
    std::atomic<std::int32_t> held_main{-1};        // our Link's main verb at its last held ask
    std::atomic<std::int32_t> held_after_wait{-1};  // ... at the first ask after the first rewrite to Wait (N1/N2)
    std::atomic<bool> held_rewrote{false};
    bool held_after_said = false;  // (present thread)
    bool held_was = false;         // (present thread)
    bool attacking = false;                    // (the calc thread: the log's change line)
    bool cannot_hold_said = false;             // row 438: the "cannot be carried here" line, once a session
    // Our Link is lifted (Victim::Carried): Read() gives its samples the carried pose (CarriedPose).
    std::atomic<bool> carried{false};
    std::atomic<bool> lifting{false};  // our Link holds another player (Lifting)
    // fix-carry-hookshot-pull: SetOurHookState's last answer (-1 none) and its stamp (SteadyUs, 0 none).
    std::atomic<std::int32_t> hook_state{-1};
    std::atomic<std::uint64_t> hook_state_us{0};
    // Break free: the pad reads' struggle bits (NotePad, the pad thread) and the new presses not yet taken.
    std::atomic<std::uint64_t> pad_bits{0};
    std::atomic<int> presses{0};
    Lifter lifter;                          // present thread
    Victim victim;                          // present thread
    Watcher watcher;                        // present thread: lift-model-b, other pairs' lifts in our scene
    std::optional<std::string> watch_scene; // present thread: the scene the watcher's lifts are in
    std::size_t watch_count = 0;            // present thread: the carries last said
    std::uint64_t share_at_us = 0;          // present thread
    proto::LiftPhase last_phase = proto::LiftPhase::landed;
    bool none_said = false;                 // present thread: row 312 r8, 'no copy kept' said in this lift
    bool flying = false;                    // present thread: row 402, our Link is on a throw's arc (said once)
    // Row 408 (CoopLiftPlayer::AfterLift): our Link was in a lift (held, thrown, its input off or put); the frame all of
    // that is over, EndOurLift puts back everything the lift set, whatever ended it (present thread).
    CoopLiftPlayer::AfterLift after_lift;
    // interactions-smooth P3 (KnownRefusal): when each player's game (or the server for it) last answered our lift
    // not_sharing (SteadyUs as the frame's now; 0 never); a yes clears it (present thread).
    std::array<std::uint64_t, 32> not_sharing_us{};
    // interactions-smooth P2 (ShownLetGo): a landed place held until our copy of its lifter shows the let-go: our
    // carrier's, and per lifter the watched carries' (present thread).
    ShownLetGo our_let_go;
    std::map<std::uint8_t, ShownLetGo> watch_let_go;
};

Glue& TheGlue() {
    static Glue g;
    return g;
}

} // namespace

bool On() {
    // Row 317 (0.13.0): on by default (lifting a young player as Ruto); LICHII_COOP_LIFT_PLAYER=0 turns it off.
    // Solo and co-op idle: no session, so Frame only resets (nothing is watched, asked or sent).
    static const bool on = [] {
        const char* v = std::getenv("LICHII_COOP_LIFT_PLAYER");
        return v == nullptr || std::strcmp(v, "0") != 0;
    }();
    return on;
}

void CarriedPose(const std::optional<coop::host::PlayerReading>& reading) {
    if (!On() || !reading) {
        return;
    }
    // The probe for our own screen (docs/native-puppets.md, UNKNOWN 7): what our own Link plays while carried,
    // logged once per change. design-carry-free-actions P3: the reading is sent as it is (no carried mark any more):
    // held, thrown or landed, the copies play what our Link really plays.
    static std::string own_logged;
    const bool carried = TheGlue().carried.load(std::memory_order_relaxed);
    if (!carried) {
        own_logged.clear();
        return;
    }
    const bool held_free = HeldFree();
    const std::string own = reading->animation ? reading->animation->name : std::string("(not read)");
    // fix-carry-npc-horizontal-0144 (CoopLiftPlayer::held_probe): and whether our own Link's body is tipped on our
    // own screen (its rotation as read), said with the command whenever either changes.
    namespace hp = CoopLiftPlayer::held_probe;
    const std::optional<float> tilt = reading->rotation ? hp::TiltOfQuat(*reading->rotation) : std::nullopt;
    const std::string said = own + (held_free ? " (free)" : "") + "|" + hp::TiltWord(tilt);
    if (said != own_logged) {
        LOG_INFO(Core, "coop: lift: carried{}: our own Link plays '{}' and sends it (its copies play it); its body "
                       "tilt {}: {}",
                 held_free ? ": held free" : " (not held free: thrown, or out of the hands)", own,
                 tilt ? std::to_string(static_cast<int>(*tilt + 0.5f)) + " deg" : std::string("?"), hp::TiltWord(tilt));
        own_logged = said;
    }
}

bool Carried() {
    return On() && TheGlue().carried.load(std::memory_order_relaxed);
}

bool Lifting() {
    return On() && TheGlue().lifting.load(std::memory_order_relaxed);
}

void SetOurHookState(std::optional<std::int32_t> state) {
    Glue& g = TheGlue();
    g.hook_state.store(state.value_or(-1), std::memory_order_relaxed);
    g.hook_state_us.store(state ? std::max<std::uint64_t>(SteadyUs(), 1) : 0, std::memory_order_release);
}

bool OurInputOff() {
    return On() && InputOffFresh(TheGlue().input_off_us.load(std::memory_order_relaxed), SteadyUs());
}

bool OurFlightButtons() {
    return On() && InputOffFresh(TheGlue().buttons_us.load(std::memory_order_relaxed), SteadyUs());
}

bool HeldFree() {
    // design-carry-free-actions P3: always on (the P1-P2 kill switch LICHII_COOP_CARRY_FREE=0 is removed).
    return On() && InputOffFresh(TheGlue().held_free_us.load(std::memory_order_relaxed), SteadyUs()) &&
           OurInputOff() && !OurFlightButtons();
}

bool CarryFreeAimStick() {
    static const bool on = [] {
        const char* v = std::getenv("LICHII_COOP_CARRY_FREE_AIMSTICK");
        return v != nullptr && std::strcmp(v, "1") == 0;
    }();
    return on;
}

void NoteHeldAsk(std::int32_t asked, CoopLiftPlayer::HeldAsk what, std::int32_t main_now) {
    Glue& g = TheGlue();
    g.held_main.store(main_now, std::memory_order_relaxed);
    if (g.held_rewrote.load(std::memory_order_relaxed)) {
        std::int32_t none = -1;
        g.held_after_wait.compare_exchange_strong(none, main_now, std::memory_order_relaxed);
    }
    switch (what) {
    case CoopLiftPlayer::HeldAsk::pass:
        if (asked >= 0 && static_cast<std::size_t>(asked) < g.held_passed.size()) {
            g.held_passed[static_cast<std::size_t>(asked)].store(true, std::memory_order_relaxed);
        }
        break;
    case CoopLiftPlayer::HeldAsk::taken:
        g.held_taken.fetch_add(1, std::memory_order_relaxed);
        break;
    case CoopLiftPlayer::HeldAsk::to_wait:
        g.held_to_wait.fetch_add(1, std::memory_order_relaxed);
        g.held_rewrote.store(true, std::memory_order_relaxed);
        break;
    }
}

void NoteHeldWrap18() {
    TheGlue().held_wrap18.fetch_add(1, std::memory_order_relaxed);
}

namespace {
// Row 461: the count line of a hold whose held Link's own PreAbyss asks were answered as taken (none: no line).
void LogHeldPreAbyssCount() {
    if (const std::uint32_t n = CoopPuppet::TakeHeldPreAbyssSkipped(); n != 0) {
        LOG_INFO(Core, "coop: lift: our held Link's own PreAbyss (the game's void-out reaction) not taken {} times in "
                       "this hold", n);
    }
}

// Row 408 (owner: "after a player is dropped or thrown there should be no lasting effects lingering"): the ONE
// end-of-lift reset of our Link's own state, run by every end path (set down, a throw's landing or block, a drop on a
// hit, freed or struggled free, the carrier gone or warped, a disconnect): its input back (input_off: the
// Liftable gate closes with it, row 419), not carried (the carried pose and the prompt guard), and the carrier
// copy's Lifter lets go (OurCarry none). Nothing of ours ever moved our Link.
// design-carry-free-actions P1 (present thread): the "held free" lines that settle the design's N1-N7 in a played game:
// each main verb our held Link's own asks passed (once a hold: which verb each item uses), the main verb after the first
// rewrite to Wait (40: Wait holds in the air), and at the hold's end the counts (asks made Wait, taken, wrap-18 calls).
void HeldFreeLog(Glue& g, bool held_free, bool event_freed) {
    if (held_free) {
        if (!g.held_was) {
            LOG_INFO(Core, "coop: lift: held free: our Link is in the carrier's hands and free to act (the game's own "
                           "Wait: items, sword and shield are its own; the move stick only struggles)");
        }
        for (std::size_t v = 0; v < g.held_passed.size(); ++v) {
            if (!g.held_passed_said[v] && g.held_passed[v].load(std::memory_order_relaxed)) {
                g.held_passed_said[v] = true;
                LOG_INFO(Core, "coop: lift: held free: verb {} passed (our Link's own ask, once this hold)", v);
            }
        }
        if (const std::int32_t m = g.held_after_wait.load(std::memory_order_relaxed); m >= 0 && !g.held_after_said) {
            g.held_after_said = true;
            LOG_INFO(Core, "coop: lift: held free: main verb {} after the first ask made Wait (40: the game's Wait holds)", m);
        }
    } else if (g.held_was) {
        if (event_freed) {
            LOG_INFO(Core, "coop: lift: held free: freed by event (verb {})", g.held_main.load(std::memory_order_relaxed));
        }
        LOG_INFO(Core, "coop: lift: held free: {} asks to Wait, {} taken, wrap18 {} in this hold",
                 g.held_to_wait.exchange(0), g.held_taken.exchange(0), g.held_wrap18.exchange(0));
        for (std::size_t v = 0; v < g.held_passed.size(); ++v) {
            g.held_passed[v].store(false, std::memory_order_relaxed);
            g.held_passed_said[v] = false;
        }
        g.held_main.store(-1);
        g.held_after_wait.store(-1);
        g.held_rewrote.store(false);
        g.held_after_said = false;
    }
    g.held_was = held_free;
}

void EndOurLift(Glue& g) {
    g.input_off_us.store(0);
    g.buttons_us.store(0);
    g.held_free_us.store(0);
    g.carried.store(false);
    CoopLiftPrompt::SetCarried(false);
    g.flying = false;
    CoopPuppet::SetOurCarry(CoopPuppet::OurCarry::none);  // row 419: the carrier copy's Lifter lets go (the game's drop)
    g.our_let_go.Clear();                                  // interactions-smooth P2: no set-down left held
    LogHeldPreAbyssCount();                                // row 461 (also on a disconnect)
}
}  // namespace

void OnEvent(const coop::net::Event& event, coop::net::Client& /*client*/) {
    if (!On()) {
        return;
    }
    using coop::net::EventKind;
    Glue& g = TheGlue();
    std::lock_guard lock(g.mutex);
    if (event.kind == EventKind::welcomed || event.kind == EventKind::reconnected ||
        event.kind == EventKind::disconnected) {
        g.asks.clear();
        g.answers.clear();
        g.places.clear();
        g.share_now = true;
        return;
    }
    if (event.kind != EventKind::message) {
        return;
    }
    if (const auto* a = std::get_if<proto::LiftAsk>(&event.message)) {
        if (g.asks.size() < 8) g.asks.push_back(*a);
    } else if (const auto* b = std::get_if<proto::LiftAnswer>(&event.message)) {
        if (g.answers.size() < 8) g.answers.push_back(*b);
    } else if (const auto* p = std::get_if<proto::LiftPlace>(&event.message)) {
        if (g.places.size() < 64) g.places.push_back(*p);
    }
}

namespace {

// lift-anim-0131 (CoopLiftPlayer::ShownOfLifts): every lift in our game shown natively. A carried player's copies play
// the carried pose their samples name (not their bones); the player carrying our Link is shown by their look donor
// (their bones: the game's own Ruto carry). Said once per change. Present thread (Frame only).
void ShowLifts(const Lifter& lifter, std::uint8_t carried_by, const std::vector<Watcher::Carry>& watched) {
    static LiftShown said;
    const Lifter::State st = lifter.Now();
    const std::uint8_t we_hold =
        st == Lifter::State::holding || st == Lifter::State::flying ? lifter.Held() : std::uint8_t{0};
    const LiftShown now = ShownOfLifts(we_hold, carried_by, watched);
    CoopPose::SetAsShown(now.carried);
    CoopPuppet::SetOurCarrier(now.our_carrier);  // row 399: held or thrown, their copy's body is never his floor
    if (now != said) {
        said = now;
        LOG_INFO(Core, "coop: lift: shown: carried players (their carried pose, not their bones) mask {:#x}; our carrier "
                       "P{} (their look donor, their own carry)", now.carried, now.our_carrier);
    }
}

}  // namespace

void Frame(const std::optional<std::string>& scene, const std::optional<coop::host::PlayerReading>& reading,
           coop::host::Session* session, std::uint64_t server_now_us) {
    if (!On()) {
        return;
    }
    Glue& g = TheGlue();
    // carry-edge-0121 (CoopLiftPlayer::LiftsShared): in Race mode the lift messages are race_private, so no player is
    // lifted: run as not connected (said once per change).
    {
        static bool race_said = false;
        const bool race = session != nullptr && CoopRaceMode::InForce();
        if (race != race_said) {
            race_said = race;
            if (race) LOG_INFO(Core, "coop: lift: Race mode: lifting players is off (lift messages are not shared)");
        }
        if (!LiftsShared(session != nullptr, race)) session = nullptr;
    }
    // (only while connected: solo and co-op idle keep the director's place watch off)
    CoopPuppet::WatchGamePlaces(session != nullptr);
    std::deque<proto::LiftAsk> asks;
    std::deque<proto::LiftAnswer> answers;
    std::deque<proto::LiftPlace> places;
    bool share_now = false;
    {
        std::lock_guard lock(g.mutex);
        asks.swap(g.asks);
        answers.swap(g.answers);
        places.swap(g.places);
        share_now = std::exchange(g.share_now, false);
    }
    const bool let_go = g.let_go.exchange(false);
    if (session == nullptr) {
        if (g.lifter.Held() != 0 || g.victim.By() != 0) {
            LOG_INFO(Core, "coop: lift: not connected: the lift ends");
        }
        g.lifter.Reset();
        g.lifting.store(false, std::memory_order_relaxed);
        g.victim.Reset();
        g.watcher.Reset();
        g.watch_let_go.clear();
        g.watch_count = 0;
        CoopPuppet::SetGameHolds(0);
        CoopPuppet::SetThirdCarries(0, 0);
        CoopPuppet::SetThirdHolders({});
        CoopPuppet::SetOurLinkLifts(false);
        ShowLifts(g.lifter, 0, {});
        EndOurLift(g);  // row 408: the same reset as every other end path
        g.after_lift.Reset();
        // interactions-smooth P3: nothing known of any player's answer once not connected (a new session asks anew).
        g.not_sharing_us.fill(0);
        for (std::uint8_t n = 1; n < g.not_sharing_us.size(); ++n) {
            CoopPuppet::SetLiftKnownNo(n, proto::LiftRefusal::none);
        }
        return;
    }
    const std::uint64_t now_us = SteadyUs();

    std::uint8_t self = 0;
    std::uint8_t status = 0;
    session->with_client([&](coop::net::Client& client) {
        self = client.player_number();
        if (const auto* me = client.find_player(self)) {
            status = me->status.value_or(0);
        }
    });

    // Our own Link down (row 317: downed, out, dead, spectating; a life the game left at 0): a carrier who goes down
    // lets go (carry-edge-0121, Lifter::EndOurDown below); a lifted Link that is dead, out or watching is freed (Victim).
    const auto life = CoopObjects::OurLinkLife();
    const auto dbno = CoopDbno::StateOfPlayer(self);
    const bool our_downed = dbno == CoopDbno::State::downed;
    const bool our_down = dbno == CoopDbno::State::out || dbno == CoopDbno::State::spectating ||
                          (!our_downed && ((status & proto::status::dead) != 0 || (life && *life <= 0)));

    std::vector<proto::Message> send;
    if (share_now || now_us - g.share_at_us >= kShareEveryUs) {
        g.share_at_us = now_us;
        send.emplace_back(proto::LiftShare{true});
    }

    // Lifter: our Link and the copies the director drew.
    for (const auto& a : answers) {
        if (a.lifter != self) {
            g.watcher.Answer(a);  // lift-model-b: the server's copy of another pair's end
            continue;
        }
        const std::uint8_t was = g.lifter.Held();
        const std::uint16_t lift = g.lifter.Lift();
        if (g.lifter.Answer(a, now_us)) {
            LOG_INFO(Core, "coop: lift: P{} answered our lift {}: {}", a.player_number, lift, RefusalText(a.refusal));
            if (a.player_number < g.not_sharing_us.size()) {
                // interactions-smooth P3: a known not_sharing (kKnownNotSharingUs) puts no copy of theirs in our hands.
                if (a.refusal == proto::LiftRefusal::not_sharing) {
                    g.not_sharing_us[a.player_number] = now_us == 0 ? 1 : now_us;
                } else if (a.refusal == proto::LiftRefusal::none) {
                    g.not_sharing_us[a.player_number] = 0;
                }
            }
            if (a.refusal == proto::LiftRefusal::not_sharing) {
                // Row 511 G2: their game cannot hold their Link in our hands, so the copy is put back now (no 2 s
                // carry that ends in a snap back). The cause is named in THEIR log ('cannot carry our Link here').
                LOG_INFO(Core, "coop: lift: P{} cannot be carried: their game cannot hold their Link in our hands "
                               "(no real Player of us there, its player bodies held, or their Link has no Liftable: "
                               "a mod's Player_Child or Player_Adult pack; their log names which)",
                         a.player_number);
            }
        } else if (was == a.player_number) {
            // lift-model: the answer to an older lift (its late 'freed'): it does not end this one.
            LOG_INFO(Core, "coop: lift: P{}'s answer ({}) is for our lift {}, not for lift {}: ignored",
                     a.player_number, RefusalText(a.refusal), a.lift, lift);
        }
    }
    // Each remote player's presence (age, scene, place): a copy is asked for once its player's age is known, child
    // or adult (owner 2026-12-14: every pair lifts), re-read every frame (the age can change, as at the Master Sword).
    std::vector<CoopPuppet::Remote> remotes;
    bool have_remotes = false;
    auto Remotes = [&]() -> const std::vector<CoopPuppet::Remote>& {
        if (!have_remotes) {
            remotes = CoopPuppet::Collect(session, server_now_us);
            have_remotes = true;
        }
        return remotes;
    };
    {
        std::vector<CopyView> copies;
        std::map<std::uint8_t, Vec3> copy_facings;  // lift-view-0131: the game's facing of each copy (HoldOf)
        // interactions-smooth P3 (CoopLiftPlayer::KnownRefusal): what each drawn copy's game is KNOWN to answer a lift
        // now, for the director's LiftYield: a known refusal never puts that copy in our Link's hands (no rise then
        // drop). Only known values: an age, status or place not had yet is today's path (asked; put back on a
        // refusal). From the same Remotes() as the age check (Collect hands each player's sounds out once).
        std::array<proto::LiftRefusal, 32> known_no{};
        known_no.fill(proto::LiftRefusal::none);
        const Vec3 our_feet = reading ? Vec3{reading->position[0], reading->position[1], reading->position[2]}
                                      : Vec3{};
        if (reading && scene) {
            for (const auto& p : CoopPuppet::GamePlaces()) {
                if (p.facing) copy_facings[p.number] = *p.facing;
                bool aged = false;
                for (const auto& r : Remotes()) {
                    if (r.number != p.number) continue;
                    aged = r.young || r.adult;
                    if (r.number == 0 || r.number >= known_no.size()) continue;
                    CoopLiftPlayer::KnownOfCopy k;
                    k.status = r.status;
                    const auto dbno = CoopDbno::StateOfPlayer(r.number);
                    k.dbno_out = dbno == CoopDbno::State::out || dbno == CoopDbno::State::spectating;
                    k.dbno_downed = dbno == CoopDbno::State::downed;
                    if (r.scene) {
                        if (coop::protocol::same_place(*r.scene, *scene)) {
                            k.distance = Distance(Vec3{r.position[0], r.position[1], r.position[2]}, our_feet);
                        } else {
                            k.other_place = true;
                        }
                    }
                    k.not_sharing_us = g.not_sharing_us[r.number];
                    known_no[r.number] = CoopLiftPlayer::KnownRefusal(k, now_us);
                }
                copies.push_back(CopyView{p.number, p.drawn, p.game, aged, p.left, p.held});
            }
        }
        for (std::size_t n = 1; n < known_no.size(); ++n) {
            CoopPuppet::SetLiftKnownNo(static_cast<std::uint8_t>(n), known_no[n]);
        }
        const Vec3 our_link = reading ? Vec3{reading->position[0], reading->position[1], reading->position[2]}
                                      : Vec3{};
        const std::optional<std::string_view> our_animation =
            reading && reading->animation ? std::optional<std::string_view>(reading->animation->name) : std::nullopt;
        // Row 312 round 5: our Link's own lift is the game's state, its action verbs (coop_lift_player.h OurLift),
        // as the director read them on its frame. The main animation stays 'Wait' while Link lifts (the lift is the
        // sub action slot's: rc17o), so the animation-name gate is only the fallback when the verbs are not read.
        const bool anim_lifts = OurLinkLifts(our_animation);
        const auto our_read = CoopPuppet::OurLinkLiftRead();  // row 507 B: lift and throw of one read
        const auto& our_lift = our_read.lift;
        if (our_lift) {
            g.lifter.SetOurLift(our_lift);
        } else {
            g.lifter.SetOurLinkLifts(anim_lifts);
        }
        CoopPuppet::SetOurLinkLifts(anim_lifts);  // the director's fallback when it cannot read the verbs
        // lift-throw-0131-2 / row 419: a throw is said by one flying place (no velocity: the thrown game's own throw).
        // Row 507 B: from the same read as the lift verb (the latch clears on a Put only when both are one read).
        g.lifter.SetOurThrow(our_read.throws, our_lift.has_value());
        // interactions-smooth P1: the throw mark's heading is our Link's facing (nothing: not read; the old measure).
        g.lifter.SetOurFacing(reading && reading->rotation ? FlatFacing(*reading->rotation) : std::nullopt);
        // carry-edge-0121: we went down (any DBNO state but up, or dead) while lifting: the lift ends here, and the
        // director lets the game drop the copy by its own let-go if our Lifter still holds it (no half state: the
        // carried player is never left held by a downed or dead carrier).
        if (our_down || our_downed) {
            const std::uint8_t was = g.lifter.Held();
            if (auto end = g.lifter.EndOurDown()) {
                send.emplace_back(*end);
                g.last_phase = proto::LiftPhase::landed;
            }
            if (was != 0) LOG_INFO(Core, "coop: lift: our Link is down: P{}'s lift ends (the game's own drop)", was);
        }
        // warp-held-softlock: our own map change waits: the same end, before its event is asked (none runs yet: the
        // let-go is allowed), and no new lift until it is over.
        const bool leaving = CoopTeleport::Leaving();
        if (let_go && g.lifter.Held() != 0) {
            const std::uint8_t was = g.lifter.Held();
            if (auto end = g.lifter.EndOurDown()) {
                send.emplace_back(*end);
                g.last_phase = proto::LiftPhase::landed;
            }
            LOG_INFO(Core, "coop: lift: our own map change waits: P{}'s lift ends (the game's own drop)", was);
        }
        auto out = g.lifter.Frame(our_link, copies, now_us);
        if (leaving && !our_down && !our_downed && out.ask) {
            LOG_INFO(Core, "coop: lift: our own map change waits: P{}'s copy is not asked for", out.ask->lifted);
            out.ask.reset();
            out.place.reset();
            g.lifter.EndOurDown();
        }
        if ((our_down || our_downed) && out.ask) {
            // (down: a new lift is never asked; the game's let-go follows as above)
            LOG_INFO(Core, "coop: lift: our Link is down: P{}'s copy is not asked for", out.ask->lifted);
            out.ask.reset();
            out.place.reset();
            g.lifter.EndOurDown();
        }
        // lift-view-0131 (row 382): a held place also goes in our Link's own frame, so the carried game puts its Link
        // in the hands of our copy as it draws it (row 419: the hold is data only; nothing of ours puts our Link).
        if (out.place && out.place->phase == proto::LiftPhase::held && reading && reading->rotation) {
            const auto f = copy_facings.find(out.place->lifted);
            out.place->hold = HoldOf(out.place->position,
                                     f != copy_facings.end() ? std::optional<Vec3>(f->second) : std::nullopt, our_link,
                                     FlatFacing(*reading->rotation));
        }
        // lift-throw-0131-2 / row 419: the throw mark (the hands), then let go; interactions-smooth P1: sent again on
        // the next kMarkRepeat-1 frames (same lift; the thrown game takes the first and ignores the rest).
        if (out.thrown && out.place && !out.repeat) {
            LOG_INFO(Core, "coop: lift: P{} thrown from {:.2f} {:.2f} {:.2f} (heading {}; mark x{}; its game's own throw "
                           "flies its real Link; our copy follows its samples)",
                     out.place->lifted, out.place->position[0], out.place->position[1], out.place->position[2],
                     out.measured ? "measured: our facing not read" : "our facing", CoopLiftPlayer::kMarkRepeat);
        }
        // Row 312 round 8: no copy to look at while our Link lifts (each skip is said, none silent).
        if (!g.lifter.OurLinkLiftsNow() || !copies.empty()) {
            g.none_said = false;
        } else if (!g.none_said && g.lifter.Held() == 0) {
            g.none_said = true;
            LOG_INFO(Core, "coop: lift: our Link lifts ({}), but no copy is watched: {}",
                     our_lift ? LiftText(*our_lift) : "verbs not read",
                     !reading ? "our Link not read" : !scene ? "the scene not read"
                                                            : "none drawn in the last 250 ms");
        }
        if (out.skipped != 0 && out.skip_why != nullptr) {
            LOG_INFO(Core, "coop: lift: P{}'s copy is left to our Link's lift ({}), not asked: {}", out.skipped,
                     our_lift ? LiftText(*our_lift) : "verbs not read", out.skip_why);
        }
        if (out.rose_alone != 0) {
            // A copy moved beside our Link while our Link's own lift was not going on (a push, a platform).
            LOG_INFO(Core, "coop: lift: P{}'s copy moved but our Link does not lift ({}; animation '{}'): not asked",
                     out.rose_alone, our_lift ? LiftText(*our_lift) : "verbs not read",
                     our_animation ? std::string(*our_animation) : std::string("(not read)"));
        }
        if (out.not_this != 0) {
            // Row 312 round 6: moved while our Link lifts, but the director did not leave it to the game (our Link
            // already carried something the frame before, another copy is nearer, or it moved away from him).
            LOG_INFO(Core, "coop: lift: P{}'s copy moved while our Link lifts ({}), but not as its thing: not asked",
                     out.not_this, our_lift ? LiftText(*our_lift) : "verbs not read");
        }
        if (out.ask) {
            LOG_INFO(Core, "coop: lift: our Link lifted P{}'s copy: asking (lift {})", out.ask->lifted, out.ask->lift);
            send.emplace_back(*out.ask);
        }
        if (out.place) {
            if (out.place->phase != g.last_phase) {
                LOG_INFO(Core, "coop: lift: P{} {} at {:.2f} {:.2f} {:.2f}", out.place->lifted,
                         PhaseText(out.place->phase), out.place->position[0], out.place->position[1],
                         out.place->position[2]);
                g.last_phase = out.place->phase;
            }
            send.emplace_back(*out.place);
        }
        if (CoopPuppet::GameHolds() != g.lifter.Held()) {
            LOG_INFO(Core, "coop: lift: the director {} P{}'s copy",
                     g.lifter.Held() != 0 ? "leaves to the game" : "places again",
                     g.lifter.Held() != 0 ? g.lifter.Held() : CoopPuppet::GameHolds());
            CoopPuppet::SetGameHolds(g.lifter.Held());
        }
    }

    // Lifted: our game decides.
    Local local;
    local.self = self;
    local.event = (reading && coop::host::our_link_in_event(reading->event_running.value_or(false),
                                                             reading->event_whose)) ||
                  (status & (proto::status::away & ~proto::status::dead)) != 0;
    // Row 317: a Link down but not out may be lifted (carried to safety); dead, out or watching may not. Downed, the
    // dead status bit or a life the game left at 0 is the down itself (the guard holds it), not a death.
    local.downed = our_downed;
    local.down = our_down;
    // carry-edge-0121: lifting a player, or our Link's own lift going on (a pot, a rock, a cucco: picking, carrying or
    // letting go by its verbs): busy. A Liftable held while it holds something is no state the game has.
    local.lifting = g.lifter.Held() != 0 || g.lifter.LiftGoesOn();
    g.lifting.store(g.lifter.Held() != 0, std::memory_order_relaxed);
    local.lifter_holds = CoopPuppet::OurLinkLifterHeld();  // carry-edge-0121: the carrier copy's Lifter holds us
    local.leaving = CoopTeleport::Leaving();
    local.aged = reading && (reading->age == proto::Age::child || reading->age == proto::Age::adult);
    // carry-form: a formed player is not lifted (Victim::Ask busy), from the form's start (s.on), not only once its
    // copy is live (form_live, up to 4 s later).
    // Heroes vs Villains: a spirit is not lifted either (FormedForLift).
    local.formed = CoopLiftPlayer::FormedForLift(CoopEnemyFormsGame::OurFormStarted(), CoopHvSpiritGame::Active());
    local.main_verb = CoopPuppet::OurLinkMainVerb();  // row 419: the game's own landing ends a throw (Victim)
    // fix-carry-hookshot-pull: the hook state the game thread read this frame (HookStateCaller); stale: none.
    if (const std::int32_t hs = g.hook_state.load(std::memory_order_relaxed);
        hs >= 0 && InputOffFresh(g.hook_state_us.load(std::memory_order_acquire), SteadyUs())) {
        local.hook_state = hs;
    }
    // Row 438: a carrier is held here only by its real Player copy or by the seat ride (Local::can_hold).
    // Row 511 G1: and per ask (below): THIS carrier's real Player with its Lifter, and our Link's Liftable.
    const bool native_on = CoopNativePlayerGame::On();
    const bool seat_on = CoopPuppet::CarrySeat().has_value();
    if (reading) {
        local.our_link = Vec3{reading->position[0], reading->position[1], reading->position[2]};
    }
    if (!asks.empty()) {
        for (const auto& a : asks) {
            std::optional<Vec3> lifter_at;
            for (const auto& r : Remotes()) {
                // Either era of one place: both games draw the other's copy there (row 221).
                if (scene && r.number == a.player_number && r.scene && coop::protocol::same_place(*r.scene, *scene)) {
                    lifter_at = Vec3{r.position[0], r.position[1], r.position[2]};
                }
            }
            // Row 511 G1 (design-fix-511 E4): the yes needs THIS carrier's copy able to hold THIS Link: else the
            // carrier saw a 2 s carry never taken here and a snap back to the pick-up spot (tributoo 67157-67292).
            const std::string carrier_why = CoopPuppet::NativeFailWhy(a.player_number);
            const auto block = CoopLiftPlayer::CanHold(native_on, CoopPuppet::CarrierHere(a.player_number),
                                                       CoopPuppet::CreatesHeld(), CoopObjects::OurLinkHasLiftable(),
                                                       seat_on, !carrier_why.empty());
            // build-sync-net-lanes-0144 P2: carry's sync switch off here: our Link refuses every lift (the carrier's game
            // is told no, as for any refusal, and puts its copy back).
            static const bool carry_on = coop::net::switch_on(std::getenv("LICHII_COOP_SYNC_CARRY"));
            local.can_hold = carry_on && block == CoopLiftPlayer::HoldBlock::none;
            if (!carry_on) {
                LOG_INFO(Core, "coop: lift: P{} cannot carry our Link: carry is off here (LICHII_COOP_SYNC_CARRY=0)",
                         a.player_number);
            }
            const auto answer = g.victim.Ask(a, local, lifter_at, now_us);
            LOG_INFO(Core, "coop: lift: P{} lifts our Link (lift {}): {}", a.player_number, a.lift,
                     RefusalText(answer.refusal));
            if (answer.refusal == proto::LiftRefusal::not_sharing) {
                // One line a refusal, naming the cause (G1/G2: the carrier's game puts the copy back at once).
                LOG_INFO(Core, "coop: lift: P{} cannot carry our Link here (lift {}): {}{}", a.player_number, a.lift,
                         CoopLiftPlayer::HoldBlockText(block),
                         block == CoopLiftPlayer::HoldBlock::bodies_held
                             ? std::string(" (") + CoopPuppet::CreatesHeldWhy() + ")"
                         : block == CoopLiftPlayer::HoldBlock::carrier_failed
                             ? " (P" + std::to_string(a.player_number) + "'s real Player " + carrier_why + "; " +
                                   CoopPuppet::NativeRetryText(a.player_number) + ")"
                             : std::string());
                if (block == CoopLiftPlayer::HoldBlock::native_off && !g.cannot_hold_said) {
                    g.cannot_hold_said = true;  // row 438: once a session
                    LOG_INFO(Core, "coop: lift: our Link cannot be carried in this game: other players are the puppet "
                                   "here (real Players off: LICHII_COOP_NATIVE_PLAYER) and the carry seat is off, so "
                                   "nothing here holds our Link in their hands; every lift of our Link is refused");
                }
            }
            send.emplace_back(answer);
        }
    }
    // interactions-smooth P2 (CoopLiftPlayer::ShownLetGo): the lifter sends a set-down's landed on its let-go frame,
    // so it comes L after the let-go while our copy of the lifter shows it D (CoopShowDelay::Us) after: a landed of our
    // carrier, or of a carry we watch, waits until the copy SHOWS the let-go (mark: the lifter's newest buffered
    // sample's server time at arrival; shown: server now - D, as Collect draws it; cap: arrival + D). Meanwhile our Link
    // stays held (OurCarry held) and the copy's Lifter keeps lowering it with the put. Every other place goes at once.
    const auto lifter_mark = [&](std::uint8_t lifter) {
        std::optional<std::uint64_t> mark;
        session->with_presence([&](coop::presence::Presence& pr) {
            if (const auto* pl = pr.player(lifter); pl != nullptr && !pl->samples().empty()) {
                mark = pl->samples().back().time.server_time_us;
            }
        });
        return mark;
    };
    const auto shown_at = [&](std::uint8_t lifter) -> std::optional<std::uint64_t> {
        const std::uint64_t d = CoopShowDelay::Us(lifter);
        if (server_now_us == 0 || server_now_us < d) return std::nullopt;
        return server_now_us - d;
    };
    for (const auto& p : places) {
        const bool landed = p.phase == proto::LiftPhase::landed;
        if (landed && self != 0 && p.lifted == self && p.player_number == g.victim.By() && g.victim.Carried()) {
            g.our_let_go.Hold(p, lifter_mark(p.player_number), now_us, CoopShowDelay::Us(p.player_number));
            continue;
        }
        if (landed && p.player_number != 0 && p.player_number != self && p.lifted != self &&
            g.watcher.HolderOf(p.lifted) == p.player_number) {
            g.watch_let_go[p.player_number].Hold(p, lifter_mark(p.player_number), now_us,
                                                 CoopShowDelay::Us(p.player_number));
            continue;
        }
        g.victim.Place(p, now_us);           // (only ours: it checks lifter and lifted)
        g.watcher.Place(p, self, now_us);    // (only other pairs': it skips every lift our Link is in)
    }
    if (g.victim.By() == 0) g.our_let_go.Clear();
    if (const auto d = g.our_let_go.Take(shown_at(g.victim.By()), now_us)) {
        LOG_INFO(Core, "coop: lift: set-down of P{} held {} ms for our copy's shown let-go ({})",
                 d->place.player_number, d->held_us / 1000, d->by_mark ? "mark" : "cap");
        g.victim.Place(d->place, now_us);
    }
    // lift-model-b (third games): every end path of another pair's lift. Our scene changed: all end. Either player
    // gone, in another place, or its age not known now (the lifted): that lift ends. No place for kPlaceWaitUs: ends.
    if (scene != g.watch_scene) {
        g.watcher.Reset();
        g.watch_let_go.clear();
        g.watch_scene = scene;
    }
    for (auto it = g.watch_let_go.begin(); it != g.watch_let_go.end();) {
        if (const auto d = it->second.Take(shown_at(it->first), now_us)) {
            LOG_INFO(Core, "coop: lift: set-down of P{} by P{} held {} ms for our copy's shown let-go ({})",
                     d->place.lifted, d->place.player_number, d->held_us / 1000, d->by_mark ? "mark" : "cap");
            g.watcher.Place(d->place, self, now_us);  // (a carry forgotten meanwhile: no carry, nothing done)
        }
        it = it->second.Pending() ? std::next(it) : g.watch_let_go.erase(it);
    }
    if (!g.watcher.Carries().empty()) {
        std::vector<std::uint8_t> gone;
        for (const auto& c : g.watcher.Carries()) {
            bool lifter_here = false, lifted_here = false;
            for (const auto& r : Remotes()) {
                const bool here = scene && r.scene && coop::protocol::same_place(*r.scene, *scene);
                if (r.number == c.lifter) lifter_here = here;
                if (r.number == c.lifted) lifted_here = here && (r.young || r.adult);
            }
            if (!lifter_here) gone.push_back(c.lifter);
            if (!lifted_here) gone.push_back(c.lifted);
        }
        for (const auto n : gone) g.watcher.Forget(n);
        g.watcher.Frame(now_us);
    }
    {
        std::uint32_t lifters = 0, lifted = 0;
        std::array<std::uint8_t, 32> held_by{};  // step 2: the carrier's Lifter holds the donor while held (not thrown)
        for (const auto& c : g.watcher.Carries()) {
            if (c.lifter < 32) lifters |= 1u << c.lifter;
            if (c.lifted < 32) lifted |= 1u << c.lifted;
            if (c.lifted < 32 && c.lifter < 31 && c.phase == proto::LiftPhase::held) {
                held_by[c.lifted] = static_cast<std::uint8_t>(c.lifter + 1);
            }
        }
        CoopPuppet::SetThirdCarries(lifters, lifted);
        CoopPuppet::SetThirdHolders(held_by);
        if (g.watcher.Carries().size() != g.watch_count) {
            g.watch_count = g.watcher.Carries().size();
            for (const auto& c : g.watcher.Carries()) {
                LOG_INFO(Core, "coop: lift: watching P{} carry P{} (lift {})", c.lifter, c.lifted, c.lift);
            }
            if (g.watch_count == 0) LOG_INFO(Core, "coop: lift: no other lift watched in our scene");
        }
    }
    const std::uint8_t by = g.victim.By();
    // Row 312: every lifted Link struggles free, downed (row 317) too: it falls, still downed, and crawls again.
    g.victim.Struggle(g.presses.exchange(0), now_us);
    if (let_go) g.victim.LetGo();
    g.victim.SetGotOff(CoopPuppet::OurLinkGotOff());  // carry-fable S2: thrown and off the seat (the game's get-off)
    // Row 460: the game's own thrown state of our Link's Liftable (a landing needs it over, or Land held kLandHoldUs).
    g.victim.SetThrownState(static_cast<CoopLiftPlayer::ThrownState>(CoopPuppet::OurLinkThrownState()));
    const auto step = g.victim.Frame(local, now_us);
    if (step.held_after_us) {
        // interactions-smooth P3 (design N3): how long a yes waits for the carrier copy's Lifter to hold our Link.
        LOG_INFO(Core, "coop: lift: our Link held {} ms after the ask (carrier ready waited {} frames)",
                 *step.held_after_us / 1000, CoopPuppet::OurCarrierWaitFrames());
    }
    // carry-fable S3: the throw's measured velocity, for the director's one call once our Link is off the seat.
    // throw-fable-2 (carry-design-a's note): held and not thrown (every pick-up) the stored vector is cleared, so a
    // throw before this one can never be given (0 is no throw: ThrowVelocityUsable).
    if (const auto v = g.victim.ThrowVelocity()) {
        CoopPuppet::SetOurThrowVelocity(*v);
    } else if (g.victim.Carried()) {
        CoopPuppet::SetOurThrowVelocity(Vec3{});
    }
    // interactions-smooth P5: the throw's origin (the carrier's hands at its let-go), read with ThrowVector.
    CoopPuppet::SetOurThrowFrom(g.victim.ThrowFrom());
    // Row 419 (owner: "The character should be natively carried and thrown. No copies, no fake anything. The player
    // should literally be lifted and thrown."): our Link is never put, given a speed or an arc by us. The carrier's
    // real Player copy on this game lifts and holds our REAL Link with its own Lifter while held, and throws it by the
    // game's own throw (CoopPuppet::SetOurCarry -> Director::ThirdHoldCall); every other end is the game's own drop.
    const CoopPuppet::OurCarry carry = step.flying                        ? CoopPuppet::OurCarry::thrown
                                       : g.victim.Carried() && by != 0 ? CoopPuppet::OurCarry::held
                                                                         : CoopPuppet::OurCarry::none;
    CoopPuppet::SetOurCarry(carry);
    // Row 461 (design-fix-460-461): our held Link's own PreAbyss (the void-out reaction) is answered as taken by the
    // action-verb wrap (coop_hookshot.cpp, CoopLiftPlayer::HeldSkipsVerb): one line at the first skip of a hold, a
    // count once the hold is over (a FallDown right after that count = a latched or standing abyss: name its sender).
    static bool s_preabyss_logged = false;  // this hold's first-skip line is out (this thread only)
    if (carry == CoopPuppet::OurCarry::held) {
        if (!s_preabyss_logged && CoopPuppet::HeldPreAbyssSkipped() != 0) {
            s_preabyss_logged = true;
            if (local.our_link) {
                LOG_INFO(Core, "coop: lift: our held Link's own PreAbyss (the game's void-out reaction) not taken: it "
                               "is in P{}'s hands at {:.2f} {:.2f} {:.2f}", by, (*local.our_link)[0],
                         (*local.our_link)[1], (*local.our_link)[2]);
            } else {
                LOG_INFO(Core, "coop: lift: our held Link's own PreAbyss (the game's void-out reaction) not taken: it "
                               "is in P{}'s hands (place not read)", by);
            }
        }
    } else {
        s_preabyss_logged = false;
        LogHeldPreAbyssCount();
    }
    static Vec3 s_thrown_from{};  // throw-dist-fable: the hands of this throw, for the landing line (this thread only)
    if (step.flying != g.flying) {
        g.flying = step.flying;
        if (step.flying && local.our_link) {
            s_thrown_from = *local.our_link;
            LOG_INFO(Core, "coop: lift: P{} threw our Link from {:.2f} {:.2f} {:.2f}: its Lifter's own throw (the "
                           "game's arc)", by, (*local.our_link)[0], (*local.our_link)[1], (*local.our_link)[2]);
        }
    }
    if (step.not_held && !step.freed) {
        LOG_INFO(Core, "coop: lift: P{} threw our Link, but its copy here did not hold it: no throw here, our Link is "
                       "its own at once (carry-hold-rc13)", by);
    }
    if (step.released) {
        if (local.our_link) {
            const float dx = (*local.our_link)[0] - s_thrown_from[0], dz = (*local.our_link)[2] - s_thrown_from[2];
            LOG_INFO(Core, "coop: lift: our thrown Link landed (the game's own fall ended) at {:.2f} {:.2f} {:.2f}, "
                           "{:.2f} m flat from the hands, thrown by P{}: its own again",
                     (*local.our_link)[0], (*local.our_link)[1], (*local.our_link)[2], std::sqrt(dx * dx + dz * dz), by);
        }
    }
    const bool was_off = g.input_off_us.exchange(step.input_off ? now_us : 0) != 0;
    if (was_off != step.input_off) {
        LOG_INFO(Core, "coop: lift: our Link's input {} (held by P{})", step.input_off ? "off" : "back", by);
    }
    // throw-fable-2: flying and out of the hands, our Link's buttons reach it (hookshot's pad site keeps the sticks
    // off): its attack starts the game's own jump attack out of Fall (verb::kJumpAttack), on its own Link; its copies
    // play the commands its samples name (CutJumpSt / CutJumpEd / CutJumpLand: CoopCarriedPose::ShownCommand).
    if ((g.buttons_us.exchange(step.buttons ? now_us : 0) != 0) != step.buttons) {
        LOG_INFO(Core, "coop: lift: our thrown Link's buttons {} (the sticks stay off until it lands)",
                 step.buttons ? "on: its attack is the game's own jump attack out of the fall" : "as its input again");
    }
    if (step.attacking != g.attacking) {
        g.attacking = step.attacking;
        if (step.attacking) {
            LOG_INFO(Core, "coop: lift: our thrown Link attacks in the air: the game's own JumpAttack (verb 114), "
                           "still flying until its own landing");
        }
    }
    g.carried.store(g.victim.Carried());
    // design-carry-free-actions P1: held in the hands and free to act (the menu term is the hookshot sites').
    const bool held_free = CoopLiftPlayer::HeldFreeRule(step.input_off, step.buttons, g.victim.Carried(),
                                                        step.flying, local.down, false);
    g.held_free_us.store(held_free ? now_us : 0);
    HeldFreeLog(g, held_free, step.freed.has_value() && local.event);
    // Row 312 (patch 0062, coop_lift_prompt.h): no action prompt while our Link is carried (Hookshot's guard).
    CoopLiftPrompt::SetCarried(g.victim.Carried());
    if (step.freed) {
        LOG_INFO(Core, "coop: lift: our Link freed itself from P{}{}", step.freed->lifter,
                 step.freed->refusal == proto::LiftRefusal::not_young ? " (our age not read)"
                 : step.struggled                                     ? " (struggled free)"
                 : step.let_go ? " (let go for our own map change)"
                 : step.hooked ? " (its hookshot bit a target: the game's own pull takes it out of the hands)"
                 : step.not_held ? " (the carrier's copy here does not hold our Link: no half carry)"
                                 : "");
        send.emplace_back(*step.freed);
    }
    // Row 408: the frame our Link's lift is over (any end path), the one end-of-lift reset.
    if (g.after_lift.Frame(OurLinkInLift(g.victim, step), now_us)) {
        EndOurLift(g);
        LOG_INFO(Core, "coop: lift: our Link's lift is over: input, gravity, speed, hands and pose all its own again");
    }
    ShowLifts(g.lifter, g.victim.By(), g.watcher.Carries());

    if (send.empty()) {
        return;
    }
    session->with_client([&](coop::net::Client& client) {
        for (const auto& m : send) {
            client.send(m);
        }
    });
}

void LetGo() {
    TheGlue().let_go.store(true);
}

void NotePad(std::uint64_t struggle_bits) {
    Glue& g = TheGlue();
    const std::uint64_t before = g.pad_bits.exchange(struggle_bits, std::memory_order_relaxed);
    if (g.carried.load(std::memory_order_relaxed)) {
        g.presses.fetch_add(NewPresses(before, struggle_bits), std::memory_order_relaxed);
    }
}

} // namespace CoopLiftPlayerGame
