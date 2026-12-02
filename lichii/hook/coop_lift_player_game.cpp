// SPDX-License-Identifier: GPL-3.0-or-later
//
// Native puppets phase 3: lifting another player, the hook's side (coop_lift_player.h has the rules).
//
// Lifter: the director keeps where the game had each copy (CoopPuppet::WatchGamePlaces); Lifter sees the game's
// own lift on a copy and asks; from then on the director leaves that copy to the game (CoopPuppet::SetGameHolds)
// and its places go to the lifted game. Lifted: Victim decides; while lifted our Link is put on the lifter's
// places by the object walk with the game's own setter (CoopObjects::PlaceOurLink) and its input check answers
// "off" (OurInputOff, the input-off wrap).

#include "coop_lift_player_game.h"

#include "coop/protocol/scene_place.hpp"
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <map>
#include <mutex>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

#include "common/logging.h"
#include "coop/host/event_owner.hpp"
#include "coop/host/session.hpp"
#include "coop/net/client.hpp"
#include "coop_dbno_game.h"
#include "coop_lift_prompt.h"
#include "coop_lift_player.h"
#include "coop_objects.h"
#include "coop_pose.h"
#include "coop_puppet.h"
#include "coop_carried_pose.h"
#include "coop_look_share.h"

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
    case proto::LiftRefusal::not_young: return "not a young Link";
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
    std::mutex mutex;
    std::deque<proto::LiftAsk> asks;        // network thread -> present thread
    std::deque<proto::LiftAnswer> answers;
    std::deque<proto::LiftPlace> places;
    bool share_now = true;                  // a new connection: say LIFT_SHARE at once
    // Our Link's input is off while this stamp (SteadyUs, 0 none) is fresh (InputOffFresh): the frame renews it
    // each frame while lifted, so a frame that stops being called gives the input back by itself.
    std::atomic<std::uint64_t> input_off_us{0};
    // Our Link is lifted (Victim::Carried): Read() gives its samples the carried pose (CarriedPose).
    std::atomic<bool> carried{false};
    // Break free: the pad reads' struggle bits (NotePad, the pad thread) and the new presses not yet taken.
    std::atomic<std::uint64_t> pad_bits{0};
    std::atomic<int> presses{0};
    Lifter lifter;                          // present thread
    Victim victim;                          // present thread
    Watcher watcher;                        // present thread: lift-hot-model-b, other pairs' lifts in our scene
    std::optional<std::string> watch_scene; // present thread: the scene the watcher's lifts are in
    std::size_t watch_count = 0;            // present thread: the carries last said
    std::uint64_t share_at_us = 0;          // present thread
    proto::LiftPhase last_phase = proto::LiftPhase::landed;
    bool none_said = false;                 // present thread: row 312 r8, 'no copy kept' said in this lift
    bool flying = false;                    // present thread: row 402, our Link is on a throw's arc (said once)
    // Row 402 rc9b: the thrown flight's velocity this frame (Victim::Step::velocity) and its stamp (SteadyUs, 0 none,
    // fresh as input_off_us): the present thread writes, the calc thread (HeldStillStep) reads.
    // Row 412: the arc itself and its clock's start (the let-go), so the calc thread puts it at its own game frame.
    std::mutex flight_mutex;
    std::optional<CoopLiftPlayer::ThrowArc> flight_arc;
    std::uint64_t flight_from_us = 0;
    std::uint64_t flight_us = 0;
    // Row 412 (throw-wall-412): the calc thread's wall stop (OurFlightWall) for the flight that started at wall_id
    // (0 none); the present thread hands it to the Victim and clears it.
    std::uint64_t wall_id = 0;
    std::array<float, 3> wall_at{};
    // Row 406: held (Victim::Carried, not thrown), the hands our Link is put in this frame and its stamp (0 none, fresh
    // as input_off_us): HeldStillStep puts our Link there every game frame (row 410).
    std::array<float, 3> hold_hands{};
    std::uint64_t hold_us = 0;
    // Row 408 (CoopLiftPlayer::AfterLift): our Link was in a lift (held, thrown, its input off or put); the frame all of
    // that is over, EndOurLift puts back everything the lift set, whatever ended it (present thread).
    CoopLiftPlayer::AfterLift after_lift;
    // Row 409 (coop_carried_pose.h StandIn): a player in lift reach last frame (the edge's hysteresis), and whether
    // our real Link is hidden under our carried stand-in (present thread writes; the calc thread's caller reads).
    bool stand_in_near = false;
    std::uint8_t look_self = 0;  // row 409: the number CoopLookShare::SetSelf last got (said only on a change)
    std::atomic<bool> hide_real{false};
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

void CarriedPose(std::optional<coop::host::PlayerReading>& reading) {
    if (!On() || !reading) {
        return;
    }
    // The probe for our own screen (docs/native-puppets.md, UNKNOWN 7): what our own Link plays while carried,
    // logged once per change (its own action AI picks it; the copies play the carried pose).
    static std::string own_logged;
    if (!TheGlue().carried.load(std::memory_order_relaxed)) {
        own_logged.clear();
        return;
    }
    const std::string own = reading->animation ? reading->animation->name : std::string("(not read)");
    if (own != own_logged) {
        LOG_INFO(Core, "coop: lift: carried: our own Link plays '{}' (its copies play '{}')", own, kCarriedPose);
        own_logged = own;
    }
    reading->animation = CarriedAnimation();
}

bool Carried() {
    return On() && TheGlue().carried.load(std::memory_order_relaxed);
}

static_assert(CoopPuppet::kSelfStandInPose == kCarriedPose, "our stand-in plays the pose the other games play for us");

bool HideRealLink() {
    // (only while carried: the frame the carry ends, he is shown again before anything else)
    return Carried() && TheGlue().hide_real.load(std::memory_order_relaxed);
}

bool OurInputOff() {
    return On() && InputOffFresh(TheGlue().input_off_us.load(std::memory_order_relaxed), SteadyUs());
}

std::optional<CoopLiftPlayer::HeldFrame> OurFlight() {
    if (!On()) return std::nullopt;
    Glue& g = TheGlue();
    const std::uint64_t now = SteadyUs();
    std::lock_guard lock(g.flight_mutex);
    if (!g.flight_arc || !InputOffFresh(g.flight_us, now)) return std::nullopt;
    return CoopLiftPlayer::FlightFrameAt(*g.flight_arc, g.flight_from_us, now);
}

std::uint64_t OurFlightId() {
    if (!On()) return 0;
    Glue& g = TheGlue();
    std::lock_guard lock(g.flight_mutex);
    return g.flight_arc ? g.flight_from_us : 0;
}

void OurFlightWall(std::uint64_t flight_id, const std::array<float, 3>& at) {
    if (!On() || flight_id == 0) return;
    Glue& g = TheGlue();
    std::lock_guard lock(g.flight_mutex);
    g.wall_id = flight_id;
    g.wall_at = at;
}

std::optional<std::array<float, 3>> OurHoldHands() {
    if (!On()) return std::nullopt;
    Glue& g = TheGlue();
    std::lock_guard lock(g.flight_mutex);
    if (!InputOffFresh(g.hold_us, SteadyUs())) return std::nullopt;
    return g.hold_hands;
}

namespace {
void SetHoldHands(const std::optional<Vec3>& at, std::uint64_t now_us) {
    Glue& g = TheGlue();
    std::lock_guard lock(g.flight_mutex);
    g.hold_us = at ? (now_us == 0 ? 1 : now_us) : 0;
    if (at) g.hold_hands = {(*at)[0], (*at)[1], (*at)[2]};
}
void SetFlight(const std::optional<CoopLiftPlayer::ThrowArc>& arc, std::uint64_t from_us, std::uint64_t now_us) {
    Glue& g = TheGlue();
    std::lock_guard lock(g.flight_mutex);
    g.flight_us = arc ? (now_us == 0 ? 1 : now_us) : 0;
    g.flight_arc = arc;
    g.flight_from_us = from_us;
    if (!arc) g.wall_id = 0;  // row 412: no flight, no wall stop left over (owner row 408: nothing lingers)
}
// Row 412 (throw-wall-412): the calc thread's wall stop, taken once (cleared here).
std::optional<std::pair<std::uint64_t, Vec3>> TakeFlightWall() {
    Glue& g = TheGlue();
    std::lock_guard lock(g.flight_mutex);
    if (g.wall_id == 0) return std::nullopt;
    const auto out = std::make_pair(g.wall_id, Vec3{g.wall_at[0], g.wall_at[1], g.wall_at[2]});
    g.wall_id = 0;
    return out;
}
// Row 408 (owner: "after a player is dropped or thrown there should be no lasting effects lingering"): the ONE
// end-of-lift reset of our Link's own state, run by every end path (set down, a throw's landing or block, a drop on a
// hit, freed or struggled free, the carrier gone or warped, a disconnect): its input back (input_off: gravity 1 and
// HeldStill's speed gives end with it), not carried (the carried pose and the prompt guard), no flight velocity, no
// hold hands (row 406), no put still pinned.
void EndOurLift(Glue& g) {
    g.input_off_us.store(0);
    g.carried.store(false);
    g.hide_real.store(false);  // row 409: the real Link shown again at once (the stand-in is parked next frame)
    CoopLiftPrompt::Set(CoopLiftPrompt::Mode::none);
    g.flying = false;
    SetFlight(std::nullopt, 0, 0);
    SetHoldHands(std::nullopt, 0);
    CoopObjects::ForgetOurLinkPut();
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

// Row 409 (owner 12-02: "Both games should look identical"): our own carried stand-in, the carry twin of us the
// other games draw (CoopPuppet::SelfStandIn), made ahead while a carry may come and drawn while we are carried, with
// our real Link hidden under it (CoopCarriedPose::StandIn has the order). Present thread (Frame only).
template <class RemotesFn>
void StandInFrame(Glue& g, std::uint8_t self, const Local& local, const std::optional<std::string>& scene,
                  const std::optional<coop::host::PlayerReading>& reading, RemotesFn& remotes) {
    using Planner = CoopPuppet::Planner;
    bool near = false;
    if (local.young && local.our_link && scene) {
        const float reach = g.stand_in_near ? Planner::kLiftLeaveM : Planner::kLiftNearM;
        for (const auto& r : remotes()) {  // any player here may lift us (Planner::LiftNear's reach, either age)
            if (r.number == self || !r.scene || !coop::protocol::same_place(*r.scene, *scene)) continue;
            const float dx = r.position[0] - (*local.our_link)[0], dy = r.position[1] - (*local.our_link)[1],
                        dz = r.position[2] - (*local.our_link)[2];
            if (std::fabs(dy) <= Planner::kLiftNearUpM && dx * dx + dz * dz <= reach * reach) near = true;
        }
    }
    g.stand_in_near = near;
    const bool carried = g.carried.load(std::memory_order_relaxed);
    const auto f = CoopCarriedPose::StandIn(true, local.young, near || g.victim.By() != 0, carried,
                                            CoopPuppet::SelfStandInDrawn(self), false);
    g.hide_real.store(f.hide_real, std::memory_order_relaxed);
    if (!f.want || !reading) {
        CoopPuppet::SetSelfStandIn(std::nullopt);
        return;
    }
    CoopPuppet::SelfStandIn in;
    in.number = self;
    in.show = f.show;
    in.position = Vec3{reading->position[0], reading->position[1], reading->position[2]};
    if (f.show) {
        // Row 410 (owner rc9: our own Link still fell to the ground while held): shown, the stand-in sits at the
        // carrier's hands (the hold place they send, HeldStill's), not at our real Link, so it never relies on him
        // staying held up; with no fresh hold place, our Link's own place as before.
        if (const auto hands = OurHoldHands()) in.position = Vec3{(*hands)[0], (*hands)[1], (*hands)[2]};
    }
    in.rotation = reading->rotation;
    in.tunic_copy = CoopPuppet::TunicCopyOf(self);
    in.look_copy = CoopLookShare::CopyOf(self);
    in.character = CoopLookShare::OwnCharacter();
    in.custom = CoopLookShare::OwnCustom();
    CoopPuppet::SetSelfStandIn(std::move(in));
}

}  // namespace

void Frame(const std::optional<std::string>& scene, const std::optional<coop::host::PlayerReading>& reading,
           coop::host::Session* session, std::uint64_t server_now_us) {
    if (!On()) {
        return;
    }
    Glue& g = TheGlue();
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
    if (session == nullptr) {
        if (g.lifter.Held() != 0 || g.victim.By() != 0) {
            LOG_INFO(Core, "coop: lift: not connected: the lift ends");
        }
        // Owner (row 406): no lasting effects. A lift or a flight ended by the disconnect drops our Link's pinned put
        // at once (else the walk keeps putting it in the hands for up to 200 ms).
        CoopObjects::ForgetOurLinkPut();
        g.lifter.Reset();
        g.victim.Reset();
        g.watcher.Reset();
        g.watch_count = 0;
        CoopPuppet::SetGameHolds(0);
        CoopPuppet::SetThirdCarries(0, 0);
        CoopPuppet::SetThirdHolders({});
        CoopPuppet::SetOurLinkLifts(false);
        ShowLifts(g.lifter, 0, {});
        EndOurLift(g);  // row 408: the same reset as every other end path
        g.after_lift.Reset();
        g.stand_in_near = false;
        CoopPuppet::SetSelfStandIn(std::nullopt);  // row 409: no stand-in out of a session
        if (g.look_self != 0) {
            g.look_self = 0;
            CoopLookShare::SetSelf(0);  // (and no copy of ours in the look pool)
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
    if (self != g.look_self) {
        g.look_self = self;
        CoopLookShare::SetSelf(self);  // row 409: our stand-in's own look copy, after the others' (no lock each frame)
    }

    std::vector<proto::Message> send;
    if (share_now || now_us - g.share_at_us >= kShareEveryUs) {
        g.share_at_us = now_us;
        send.emplace_back(proto::LiftShare{true});
    }

    // Lifter: our Link and the copies the director drew.
    for (const auto& a : answers) {
        if (a.lifter != self) {
            g.watcher.Answer(a);  // lift-hot-model-b: the server's copy of another pair's end
            continue;
        }
        const std::uint8_t was = g.lifter.Held();
        const std::uint16_t lift = g.lifter.Lift();
        if (g.lifter.Answer(a, now_us)) {
            LOG_INFO(Core, "coop: lift: P{} answered our lift {}: {}", a.player_number, lift, RefusalText(a.refusal));
        } else if (was == a.player_number) {
            // lift-hot-model: the answer to an older lift (its late 'freed'): it does not end this one.
            LOG_INFO(Core, "coop: lift: P{}'s answer ({}) is for our lift {}, not for lift {}: ignored",
                     a.player_number, RefusalText(a.refusal), a.lift, lift);
        }
    }
    // Each remote player's presence (age, scene, place): only a young Link's copy is liftable, re-read every frame
    // (the age can change, as at the Master Sword).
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
        if (reading && scene) {
            for (const auto& p : CoopPuppet::GamePlaces()) {
                if (p.facing) copy_facings[p.number] = *p.facing;
                bool young = false;
                for (const auto& r : Remotes()) {
                    if (r.number == p.number) young = r.young;
                }
                copies.push_back(CopyView{p.number, p.drawn, p.game, young, p.left, p.held});
            }
        }
        const Vec3 our_link = reading ? Vec3{reading->position[0], reading->position[1], reading->position[2]}
                                      : Vec3{};
        const std::optional<std::string_view> our_animation =
            reading && reading->animation ? std::optional<std::string_view>(reading->animation->name) : std::nullopt;
        // Row 312 round 5: our Link's own lift is the game's state, its action verbs (coop_lift_player.h OurLift),
        // as the director read them on its frame. The main animation stays 'Wait' while Link lifts (the lift is the
        // sub action slot's: rc17o), so the animation-name gate is only the fallback when the verbs are not read.
        const bool anim_lifts = OurLinkLifts(our_animation);
        const auto our_lift = CoopPuppet::OurLinkLift();
        if (our_lift) {
            g.lifter.SetOurLift(our_lift);
        } else {
            g.lifter.SetOurLinkLifts(anim_lifts);
        }
        CoopPuppet::SetOurLinkLifts(anim_lifts);  // the director's fallback when it cannot read the verbs
        // lift-throw-0131-2: a throw sends the game's throw velocity along where our Link faces (CoopLiftPlayer::Throw).
        g.lifter.SetOurThrow(CoopPuppet::OurLinkThrows(), reading && reading->rotation
                                                              ? FlatFacing(*reading->rotation)
                                                              : std::nullopt);
        auto out = g.lifter.Frame(our_link, copies, now_us);
        // lift-view-0131 (row 382): a held place also goes in our Link's own frame, so the carried game puts its Link
        // in the hands of our copy as it draws it (Victim::ShowCarrier), not ahead of it by the show delay.
        if (out.place && out.place->phase == proto::LiftPhase::held && reading && reading->rotation) {
            const auto f = copy_facings.find(out.place->lifted);
            out.place->hold = HoldOf(out.place->position,
                                     f != copy_facings.end() ? std::optional<Vec3>(f->second) : std::nullopt, our_link,
                                     FlatFacing(*reading->rotation));
        }
        if (out.thrown) {  // lift-throw-0131-2: one flying place with the throw's velocity, then let go
            LOG_INFO(Core, "coop: lift: P{} thrown: from {:.2f} {:.2f} {:.2f} at {:.2f} 0 {:.2f} m/s (its own game flies "
                           "it; our copy follows its samples)",
                     out.place ? out.place->lifted : 0, out.thrown->from[0], out.thrown->from[1], out.thrown->from[2],
                     out.thrown->velocity[0], out.thrown->velocity[2]);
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
    const auto life = CoopObjects::OurLinkLife();
    // Row 317: a Link down but not out may be lifted (carried to safety); dead, out or watching may not. Downed, the
    // dead status bit or a life the game left at 0 is the down itself (the guard holds it), not a death.
    const auto dbno = CoopDbno::StateOfPlayer(self);
    local.downed = dbno == CoopDbno::State::downed;
    local.down = dbno == CoopDbno::State::out || dbno == CoopDbno::State::spectating ||
                 (!local.downed && ((status & proto::status::dead) != 0 || (life && *life <= 0)));
    local.lifting = g.lifter.Held() != 0;
    local.young = reading && reading->age == proto::Age::child;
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
            const auto answer = g.victim.Ask(a, local, lifter_at, now_us);
            LOG_INFO(Core, "coop: lift: P{} lifts our Link (lift {}): {}", a.player_number, a.lift,
                     RefusalText(answer.refusal));
            send.emplace_back(answer);
        }
    }
    for (const auto& p : places) {
        g.victim.Place(p, now_us);           // (only ours: it checks lifter and lifted)
        g.watcher.Place(p, self, now_us);    // (only other pairs': it skips every lift our Link is in)
    }
    // lift-hot-model-b (third games): every end path of another pair's lift. Our scene changed: all end. Either player
    // gone, in another place, or not a young Link now (the lifted): that lift ends. No place for kPlaceWaitUs: ends.
    if (scene != g.watch_scene) {
        g.watcher.Reset();
        g.watch_scene = scene;
    }
    if (!g.watcher.Carries().empty()) {
        std::vector<std::uint8_t> gone;
        for (const auto& c : g.watcher.Carries()) {
            bool lifter_here = false, lifted_here = false;
            for (const auto& r : Remotes()) {
                const bool here = scene && r.scene && coop::protocol::same_place(*r.scene, *scene);
                if (r.number == c.lifter) lifter_here = here;
                if (r.number == c.lifted) lifted_here = here && r.young;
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
    // lift-view-0131 (row 382): the carrier as we draw it now (the same Collect as the director's: its shown place and
    // turn), so a held place is put in ITS hands, turned as it holds us.
    {
        std::optional<Vec3> carrier_at;
        std::optional<Vec3> carrier_facing;
        if (by != 0 && scene) {
            for (const auto& r : Remotes()) {
                if (r.number == by && r.scene && coop::protocol::same_place(*r.scene, *scene)) {
                    carrier_at = Vec3{r.position[0], r.position[1], r.position[2]};
                    if (r.rotation) carrier_facing = FlatFacing(*r.rotation);
                }
            }
        }
        if (!carrier_facing) carrier_at.reset();
        g.victim.ShowCarrier(carrier_at, carrier_facing);
    }
    const auto world = g.victim.WorldPlace();
    const std::uint16_t lift_now = g.victim.Lift();
    if (const auto wall = TakeFlightWall()) g.victim.WallStop(wall->first, wall->second);
    const auto step = g.victim.Frame(local, now_us);
    // Row 412: thrown, the calc thread puts the arc every game frame (OurFlight); a share put as well would land a
    // frame or two late and pull it back along the arc (a bump).
    if (step.put && !step.flying) {
        CoopObjects::PlaceOurLink(*step.put, step.facing);
        // lift-view-0131: said once a lift, so the owner's log shows the hands used and how far off the world place was.
        static std::uint16_t said_lift = 0;
        if (step.facing && world && lift_now != said_lift) {
            said_lift = lift_now;
            LOG_INFO(Core, "coop: lift: our Link in P{}'s hands as we draw P{} (lift {}): at {:.2f} {:.2f} {:.2f}, the "
                           "carrier's world place {:.2f} m off (its show delay)",
                     by, by, lift_now, (*step.put)[0], (*step.put)[1], (*step.put)[2], Distance(*step.put, *world));
        }
    }
    // Row 402: the throw's flight (Victim ThrowArc): said at its start and at its landing. Row 412: the arc goes to the
    // calc thread (OurFlight), whose HeldStillStep puts our Link on it every game frame at that frame's time and then
    // gives it the arc's velocity. Each flight frame is logged here (rc9 had no line between the throw and its end):
    // the arc's place now, our Link's read and the velocity.
    SetFlight(step.flying && step.velocity ? g.victim.Arc() : std::nullopt, g.victim.ThrownUs(), now_us);
    if (step.flying && step.put && step.velocity && local.our_link) {
        LOG_INFO(Core, "coop: lift: thrown frame {}: put {:.2f} {:.2f} {:.2f}, our Link read {:.2f} {:.2f} {:.2f}, given "
                       "{:.2f} {:.2f} {:.2f} m/s",
                 g.victim.FlightFrames(), (*step.put)[0], (*step.put)[1], (*step.put)[2], (*local.our_link)[0],
                 (*local.our_link)[1], (*local.our_link)[2], (*step.velocity)[0], (*step.velocity)[1],
                 (*step.velocity)[2]);
    }
    // Row 406: held in the hands (not thrown, not the blocked frame after a throw: Victim ended the lift there), the
    // hands go to the calc thread, whose give takes our Link back to them by its own collided move; every other frame
    // clears them at once (no lasting pull, owner row 408).
    SetHoldHands(step.put && !step.flying && g.victim.Carried() ? step.put : std::nullopt, now_us);
    if (step.flying != g.flying) {
        g.flying = step.flying;
        // Owner (row 406): no lasting effects after a throw. Every end of the flight (released, blocked, a down, an
        // event, grown up, kThrownMaxUs) drops any put still pinned (the start put lasts up to 200 ms otherwise);
        // input, gravity (CarriedGravity -> 1) and the speed gives (HeldStill, OurFlight) end with input_off.
        if (!step.flying) CoopObjects::ForgetOurLinkPut();
        if (step.flying) {
            if (local.our_link && step.velocity) {
                LOG_INFO(Core, "coop: lift: P{} threw our Link: it flies from {:.2f} {:.2f} {:.2f} at {:.2f} {:.2f} "
                               "{:.2f} m/s (put on the arc each frame, its controller given the arc's velocity, "
                               "gravity 0)",
                         by, (*local.our_link)[0], (*local.our_link)[1], (*local.our_link)[2], (*step.velocity)[0],
                         (*step.velocity)[1], (*step.velocity)[2]);
            }
        }
    }
    if (step.released) {
        CoopObjects::ForgetOurLinkPut();  // F1: its own at once, where the game has it (no 200 ms pin)
        if (step.wall) {
            LOG_INFO(Core, "coop: lift: our Link's throw from P{} stopped at a wall/ceiling at {:.2f} {:.2f} {:.2f} (the "
                           "game's own ray cast, row 412): let go there, its own fall from there",
                     by, (*step.wall)[0], (*step.wall)[1], (*step.wall)[2]);
        } else if (local.our_link) {
            LOG_INFO(Core, "coop: lift: our Link let go from P{}'s throw at {:.2f} {:.2f} {:.2f} (over the floor, its "
                           "own fall lands it): its own again",
                     by, (*local.our_link)[0], (*local.our_link)[1], (*local.our_link)[2]);
        }
    }
    const bool was_off = g.input_off_us.exchange(step.input_off ? now_us : 0) != 0;
    if (was_off != step.input_off) {
        LOG_INFO(Core, "coop: lift: our Link's input {} (held by P{})", step.input_off ? "off" : "back", by);
    }
    g.carried.store(g.victim.Carried());
    // Row 312 (patch 0062, coop_lift_prompt.h): no action prompt while our Link is carried (Hookshot's guard).
    CoopLiftPrompt::Set(CoopLiftPrompt::ModeOf(g.victim.Carried()));
    if (step.freed) {
        LOG_INFO(Core, "coop: lift: our Link freed itself from P{}{}", step.freed->lifter,
                 step.freed->refusal == proto::LiftRefusal::not_young ? " (not a young Link now)"
                 : step.struggled                                     ? " (struggled free)"
                                                                      : "");
        send.emplace_back(*step.freed);
    }
    // Row 408: the frame our Link's lift is over (any end path), the one end-of-lift reset.
    if (g.after_lift.Frame(OurLinkInLift(g.victim, step), now_us)) {
        EndOurLift(g);
        LOG_INFO(Core, "coop: lift: our Link's lift is over: input, gravity, speed, hands and pose all its own again");
    }
    ShowLifts(g.lifter, g.victim.By(), g.watcher.Carries());
    StandInFrame(g, self, local, scene, reading, Remotes);

    if (send.empty()) {
        return;
    }
    session->with_client([&](coop::net::Client& client) {
        for (const auto& m : send) {
            client.send(m);
        }
    });
}

void NotePad(std::uint64_t struggle_bits) {
    Glue& g = TheGlue();
    const std::uint64_t before = g.pad_bits.exchange(struggle_bits, std::memory_order_relaxed);
    if (g.carried.load(std::memory_order_relaxed)) {
        g.presses.fetch_add(NewPresses(before, struggle_bits), std::memory_order_relaxed);
    }
}

} // namespace CoopLiftPlayerGame
