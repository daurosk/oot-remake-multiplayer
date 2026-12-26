// Puppets (coop_puppet.h). No emulator code.
#include "coop_puppet.h"

#include "coop_body_count.h"  // row 953: our live puppets, strays and untracked actors
#include "coop_mem_probe.h"   // fix-puppet-stray-storm-low-memory-0152: kLowMb / kRearmMb
#include "coop_fresh.h"  // FightAreaM: a fight place older than its time AND many presents
#include "coop_freeze_watch.h"  // fix-native-adopt-freeze-0144
#include "coop_camera.h"
#include "coop_cloth.h"
#include "coop_elink_heap.h"  // fix-crash-as-custom-param-0144: room in the game's ELinkUserCreate heap
#include "coop_char_colours.h"
#include "coop_colors.h"
#include "coop_emote.h"
#include "coop_local_game.h"
#include "coop_native_guard.h"  // row 11 G1: remote copies off the contact queries
#include "coop_native_input.h"  // design-native-copies-uses-0144 U1: the live uses and their ConfirmGates
#include "coop_ocarina_sound.h"  // design-ocarina-songs-heard: OwnOcarinaUser (the receiver's one-user line)
#include "coop_move_probe.h"    // row 11 animations: the character controller chain (NativeGravity)
#include "coop_look_share.h"
#include "coop_mod_data.h"  // design-custom-models-0145: MOD_DATA coop/skin
#include "coop_enemy_sound.h"  // build-sync-net-lanes-0144 P3
#include "coop_form_copies_game.h"  // anim-sync P4: PoseTargets (their form copies take their form's pose)
#include "coop_pose.h"
#include "coop_lift_player.h"
#include "coop_carried_pose.h"
#include "coop_dbno_body.h"  // rca-epona-seat-rider-floats-0144: CoopDbnoBody::Riding (the horse commands)
#include "coop_boss_shield.h"  // fix-twinrova-0140: each player's Mirror Shield state
#include "coop_aim_leave.h"  // fix-phantom-ganon-rally-0152
#include "coop_boss_aim.h"  // fix-morpha-stuck-0153: InWaterBits
#include "coop_boss_bones.h"  // design-boss-copies-0152 P5
#include "coop_every.h"
#include "coop_boss_native.h"  // row 312 r5: the BSA action verbs (our Link's lift)
#include "coop_pvp_native.h"
#include "coop_puppet_own.h"
#include "coop_show_delay.h"
#include "coop_ride_probe.h"  // build-epona-seat-ride-verb-b0-0144: the B0 probe's reads + fields
#include "coop_ride.h"   // anim-sync-all P1: PoseTargets (their horse copies take their horse poses)
#include "coop_spawn.h"  // row 343: CastFieldStandIn, PushFieldCast
#include "coop_platform_carry.h"
#include "coop_status.h"  // design-enemy-status-looks P0c: the bodies line
#include "coop_torch_flame.h"  // fix-trial-torch-burns-shield-0153: RefuseFire
#include "coop_rogue_aura_call.h"  // design-trial-upgrade-aura-0144 P2: their upgrade looks on their body

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <memory>
#include <string_view>

#include "coop/host/as_vars.hpp"
#include "coop/host/game_flags.hpp"
#include "coop/host/player_reader.hpp"
#include "coop/host/scene.hpp"
#include "coop/host/session.hpp"
#include "coop/net/client.hpp"
#include "coop/presence/presence.hpp"

namespace CoopPuppet {

namespace {
// The kinds of the Director's seen keys (CoopSeen::Key).
constexpr std::uint32_t kSeenNote = 1;
constexpr std::uint32_t kSeenBend = 0x4e;  // design-ocarina-songs-heard phase 4: the first bend heard of a player
constexpr std::uint32_t kSeenActivity = 2;

std::atomic<FairyOf>& TheFairyOf() {
    static std::atomic<FairyOf> of{nullptr};
    return of;
}
}  // namespace

void SetFairyOf(FairyOf of) {
    TheFairyOf().store(of, std::memory_order_relaxed);
}

namespace {
// Native puppets phase 3 (coop_lift_player.h, WatchGamePlaces): off unless the lift switch is on.
std::atomic<bool> g_watch_places{false};
std::atomic<std::uint8_t> g_game_holds{0};
std::atomic<std::uint32_t> g_third_lifters{0};  // lift-model-b: SetThirdCarries
std::array<std::atomic<std::uint8_t>, 32> g_third_held_by{};  // lift-model-b step 2: SetThirdHolders
std::array<std::atomic<std::uint64_t>, 32> g_object_held{};    // row 414: SetObjectHolders (by player)
// design-native-copies-default-0144 P1: the largest gap (mm) between a player's real Player and their look donor at a
// swap to the donor since the Planner's last 'native body' line (Director park, read and cleared by Plan).
std::array<std::atomic<std::uint32_t>, 32> g_native_swap_gap_mm{};
std::array<std::atomic<std::uint64_t>, 32> g_object_native{};  // row 414: NativelyHeldObjects (by player)
std::array<std::atomic<std::uint64_t>, 32> g_bomb_held{};      // row 414 step 2: SetBombHolders (by player)
std::array<std::atomic<std::uint64_t>, 32> g_bomb_in_hands{};  // row 501 F3a: SetBombHolders' in_hands (by player)
std::array<std::atomic<std::uint8_t>, 32> g_native_in_hand{};  // design-native-copies-default-0144 P3: NativeInHand
std::atomic<std::uint32_t> g_bomb_real{0};  // row 501 F3a: HoldsBombAsRealPlayer (bit = player)
std::atomic<std::uint32_t> g_hold_ready{0};                    // row 414 step 2: ObjectHoldReady (bit = player)
// Row 511 G1: CarrierHere (by player; CoopLiftPlayer::CarrierHere values): set by the director's frame of each live
// real Player slot, cleared on its delete and with the director.
std::array<std::atomic<std::uint8_t>, 32> g_carrier_here{};
std::array<std::atomic<std::uint8_t>, 32> g_lift_known_no{};  // interactions-smooth P3: LiftKnownNo, by player
std::atomic<std::uint32_t> g_our_carrier_wait{0};             // interactions-smooth P3: OurCarrierWaitFrames
std::atomic<std::uint32_t> g_third_lifted{0};
std::atomic<std::uint8_t> g_our_carrier{0};  // lift-anim-0131: SetOurCarrier
std::atomic<std::uint8_t> g_our_carry{0};    // row 419: SetOurCarry (CoopPuppet::OurCarry)
std::atomic<std::uint64_t> g_lift_hold{0};  // warp-held-softlock: LiftHoldRead, steps * 2 + holds
std::atomic<bool> g_our_lifter_holds{false};  // row 419: OurLinkLifterHeld (the carrier copy's Lifter holds our Link)
std::array<std::atomic<float>, 3> g_our_throw_velocity{};  // carry-fable S3: SetOurThrowVelocity
std::array<std::atomic<float>, 3> g_our_throw_from{};      // interactions-smooth P5: SetOurThrowFrom
std::atomic<bool> g_our_throw_from_set{false};
std::atomic<bool> g_our_got_off{false};                    // carry-fable S2: OurLinkGotOff
std::atomic<std::uint8_t> g_our_thrown_state{0};           // row 460: OurLinkThrownState (CoopLiftPlayer::ThrownState)
std::atomic<std::uint32_t> g_held_preabyss{0};             // row 461: NoteHeldPreAbyssSkipped (this hold)
std::atomic<int> g_grab_copy_ride{-2};  // design-form-grab step 2b: GrabCopyRide, -2 not read yet, 0 off, 1 on
std::array<std::atomic<std::uint64_t>, 32> g_grab_ride_host{};  // step 2b: SetGrabRideHost, per held player
std::array<std::atomic<std::uint64_t>, 32> g_grab_bound_host{};  // step 2b: GrabCopyRidesHost, the bound cell's host
std::array<std::atomic<std::uint64_t>, 32> g_horse_ride_host{};  // design-epona-native-seat-0144 P3: SetHorseRideHost
std::atomic<std::uint32_t> g_horse_seated{0};                   // P3: HorseSeated (bit n: player n's cell bound)
std::atomic<std::uint32_t> g_horse_seat_players{0};             // design-epona-p4-fail-0144 P3: HorseSeatPlayers
std::atomic<int> g_carry_seat{-2};                         // CarrySeat: -2 not read yet, -1 off, else the seat
struct KeptPlace {
    Vec3 drawn{};
    bool drawn_known = false;
    std::optional<Vec3> game;
    bool left = false;  // row 312 round 6: left to the game on that frame (CoopLiftPlayer::CopyView::left)
    std::optional<bool> held;  // round 7: our Link's Lifter holds it (CopyView::held); nothing: not read
    std::optional<Vec3> facing;  // lift-view-0131: the game's facing of it, read with `game` (GamePlace::facing)
    std::uint64_t at_ms = 0;
};
std::mutex g_places_mutex;
std::map<std::uint8_t, KeptPlace> g_places;
// Row 430 (ShownPlace): where the main director's drawn copy of each player was on its last frame. Only the main
// director writes it (the fairy's own Director draws a player's Navi under the same slot number).
std::mutex g_shown_mutex;
std::array<ShownAt, 32> g_shown{};
std::atomic<const void*> g_main_director{nullptr};
void NoteShown(const void* director, std::uint8_t slot_number, const Vec3& place, std::uint64_t now_ms) {
    const std::uint8_t player = PlayerOf(slot_number);
    if (director != g_main_director.load(std::memory_order_relaxed) || player == 0 || player >= g_shown.size()) return;
    std::lock_guard lock(g_shown_mutex);
    g_shown[player] = ShownAt{place, std::max<std::uint64_t>(now_ms, 1)};
}
// design-navi-target phase 2 (ShownBodyPlace): where each player's _Pvp body drawn at their place (LivePvpAimActor) was
// when the main director last read it (the real Player twin is drawn by the game, not by DrawAt, so ShownPlace has
// no place for it).
std::mutex g_aim_mutex;
std::array<ShownAt, 32> g_aim_shown{};
// Row 312 round 4 (SetOurLinkLifts): the steady ms our Link was last said to play its own lift; 0 never.
std::atomic<std::uint64_t> g_our_lifts_ms{0};
constexpr std::uint64_t kOurLiftStaleMs = 250;  // the glue says it each frame: older is no lift
// design-native-copies-uses-0144 U1: per player, the use their real Player plays live now (Planner::LiveUse), the
// family of that real Player's own command (Director::LiveOwn) and bit n: it wears its sword's _CopyGear twin.
std::array<std::atomic<std::uint8_t>, 32> g_live_use{};
std::array<std::atomic<std::uint8_t>, 32> g_live_own{};
std::atomic<std::uint32_t> g_live_sword_ok{0};    // U4: ArmedHarmless of the worn pieces (every Armed family)
std::atomic<std::uint32_t> g_live_hammer_worn{0};  // U4: a hammer worn (its CutS* swings need the feel guard)
static_assert(CoopPuppet::kLiveUseFamilies == CoopNativeInput::kUseCount);
// U1/U2: the pack's gear twins (SetNativeGear), sorted.
std::mutex g_native_gear_mutex;
std::vector<std::string> g_native_gear;
std::uint64_t SteadyMs() {
    return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
                                          std::chrono::steady_clock::now().time_since_epoch())
                                          .count());
}
bool OurLinkLiftsNow(std::uint64_t now_ms) {
    const std::uint64_t said = g_our_lifts_ms.load(std::memory_order_relaxed);
    return said != 0 && (now_ms < said || now_ms - said <= kOurLiftStaleMs);
}
// Row 312 round 5 (Director::OwnLift): our Link's lift from its action verbs on the director's last frame
// (CoopLiftPlayer::OurLift as a number; -1 not read) and the steady ms it was read.
std::atomic<int> g_our_lift{-1};
std::atomic<std::int32_t> g_our_main_verb{-1};  // row 419: OurLinkMainVerb (-1 not read)
std::atomic<std::uint64_t> g_our_lift_ms{0};
std::atomic<bool> g_our_throw{false};  // lift-throw-0131: main verb Throw on that frame (g_our_lift_ms its time)
} // namespace
// The head show call's cell (#91) between the gear pointers and the Ocarina notes' cells.
static_assert(block::kHeadOwnerEu >= block::kGearPtr + 8 * kGearCount);
static_assert(block::kHeadOwnerEu + 8 <= CoopPuppetSound::block::kHandle);
static_assert(CoopPuppetSound::block::kLongEnd == CoopLinkSound::block::kNaviVoiceAsset);  // design-ocarina-songs-heard
static_assert(CoopLinkSound::block::kNaviVoiceEnd == CoopPuppetFlame::block::kLookText);  // design-trial-weapon-looks-0144 P3: the looks' room after her Navi's voice
static_assert(CoopPuppetFlame::block::kLookEnd <= block::kAura);  // design-trial-upgrade-aura-0144 P2: the aura cells after the looks' room
static_assert(block::kAura + CoopRogueAura::kCellsBytes == block::kSize);  // design-trial-upgrade-aura-0144 P2: ends it
namespace {
// design-trial-upgrade-aura-0144 P2: a body's upgrade-look cells (CoopRogueAura::Cells) in its block.
constexpr CoopRogueAura::Cells kAuraCells{block::kAura, block::kAura + 0x10, block::kAura + 0x20, block::kAura + 0x60};
}  // namespace
namespace {
// The head show call (#91, addr::kShowHeadArmor). LICHII_COOP_MASK_SHOW=0
// leaves it out (a mask is then worn and not drawn, as before 0.11.6).
bool ShowHeadArmor() {
    static const bool on = [] {
        const char* v = std::getenv("LICHII_COOP_MASK_SHOW");
        return v == nullptr || std::string_view(v) != "0";
    }();
    return on;
}

// The puppet plays the other player's Ocarina notes (issue 152) on the game's own
// "Ocarina" SLink user, the one the game emits its own notes on (coop_puppet_sound.h,
// OcarinaModuleUser). On by default since ocarina-notes (2026-11-14);
// LICHII_COOP_OCARINA_SOUND=0 turns it off.
bool OcarinaSoundOn() {
    static const bool on = [] {
        const char* v = std::getenv("LICHII_COOP_OCARINA_SOUND");
        return v == nullptr || std::string_view(v) != "0";
    }();
    return on;
}

// LICHII_COOP_PUPPET_HOOKSHOT (issue 232): "1" wears a GearIsUnsafe piece on
// a puppet whatever the null page, "0" leaves it off; unset (the default) it
// follows Director::SetNullReadsZero.
std::optional<bool> UnsafeSwitch() {
    static const std::optional<bool> on = []() -> std::optional<bool> {
        const char* v = std::getenv("LICHII_COOP_PUPPET_HOOKSHOT");
        if (v == nullptr || v[0] == '\0') {
            return std::nullopt;
        }
        return std::string_view(v) != "0";
    }();
    return on;
}

template <typename T>
bool ReadValue(Guest& guest, std::uint64_t address, T& out) {
    return guest.Read(address, &out, sizeof(T));
}

// The link gate of one actor (CoopLiftPlayer::LinkGate): its record and both generations, as the game's resolver takes
// a link. `vtables`: the caller read both link vtables from the GOT.
CoopLiftPlayer::LinkGate ReadLinkGate(Guest& guest, std::uint64_t actor, bool vtables) {
    namespace th = CoopLiftPlayer::third_hold;
    CoopLiftPlayer::LinkGate g;
    g.vtables = vtables;
    g.actor = actor;
    std::uint64_t record = 0;
    g.read = vtables && actor != 0 && ReadValue(guest, actor + th::kActorRecord, record) && record != 0 &&
             ReadValue(guest, record + th::kRecordActor, g.record_actor) &&
             ReadValue(guest, record + th::kRecordGeneration, g.record_generation) &&
             ReadValue(guest, actor + th::kActorGeneration, g.actor_generation);
    return g;
}

template <typename T>
bool WriteValue(Guest& guest, std::uint64_t address, const T& value) {
    return guest.Write(address, &value, sizeof(T));
}

std::string Hex(std::uint64_t v) {
    char buf[24];
    std::snprintf(buf, sizeof(buf), "%#llx", static_cast<unsigned long long>(v));
    return buf;
}

std::string VecText(const Vec3& v) {
    char buf[64];
    std::snprintf(buf, sizeof(buf), "(%.2f, %.2f, %.2f)", v[0], v[1], v[2]);
    return buf;
}

bool Gone(std::uint32_t state) {
    return state >= 7 && state <= 11;  // as 0x37cca0
}

// fix-crash-evidence-0144 (rca-crash-create-80692278-0144-2): a copy's delete lines name the actor and the parts the
// game's delete tears down: its components table [actor+0x270], the Ridable [table+0x3a0] and the AS component
// [table+0x40]. A crash on BaseProcCreateAndDeleteThread (x19 the component being destroyed) is then matched to the
// copy by address, not by the order of the log's lines. Reads only.
std::string DeleteParts(Guest& guest, std::uint64_t actor) {
    std::uint64_t table = 0, ridable = 0, as = 0;
    if (actor == 0 || !ReadValue(guest, actor + addr::kActorParts, table) || table == 0) {
        return "actor " + Hex(actor) + " (no components table read)";
    }
    const bool ridable_read = ReadValue(guest, table + CoopLiftPlayer::seat::kComponentRidable, ridable);
    const bool as_read = ReadValue(guest, table + addr::kControllerPath[1], as);
    return "actor " + Hex(actor) + ", components " + Hex(table) + ", Ridable " +
           (!ridable_read ? std::string("not read") : ridable != 0 ? Hex(ridable) : std::string("none")) + ", AS " +
           (!as_read ? std::string("not read") : Hex(as));
}

// Row 511 G4 (design-fix-511 E4): what the game's try step reads when a Lifter took nothing after its lift calls
// (lift_gave_up): the Lifter's state +0x2b0, the target's Liftable (present; flags +0x276 bit 2 'offered'; its own
// state +0x2c, valid: +0x28 bit 0), the link gate, and both actors' action verbs (main/sub). Before this the
// gave-up line had none of it (husky 0.13.4 log.2: 6 x 'did not take' with no reason; the cause was no Liftable).
std::string LiftTryText(Guest& guest, std::uint64_t carrier, std::uint64_t target, bool lifter_read,
                        std::uint32_t lifter_state, bool gate) {
    namespace bn = CoopBossNative::addr;
    const auto verbs = [&](std::uint64_t actor) {
        std::uint64_t t = 0, bsa = 0;
        std::int32_t m = -1, s = -1;
        if (actor != 0 && ReadValue(guest, actor + bn::kActorComponents, t) && t != 0 &&
            ReadValue(guest, t + bn::kComponentBsa, bsa) && bsa != 0) {
            ReadValue(guest, bn::ActionVerbAt(bsa, CoopLiftPlayer::kMainSlot), m);
            ReadValue(guest, bn::ActionVerbAt(bsa, CoopLiftPlayer::kSubSlot), s);
        }
        return std::to_string(m) + "/" + std::to_string(s);
    };
    std::uint64_t table = 0, liftable = 0;
    std::uint16_t flags = 0;
    std::uint8_t valid = 0;
    std::uint32_t state = 0;
    const bool table_read = target != 0 && ReadValue(guest, target + bn::kActorComponents, table) && table != 0 &&
                            ReadValue(guest, table + 0x2c0, liftable);
    std::string liftable_text;
    if (!table_read) {
        liftable_text = "not read";
    } else if (liftable == 0) {
        liftable_text = "NONE (no LiftableRef in its pack: the try step needs one)";
    } else {
        const bool flags_read = ReadValue(guest, liftable + 0x276, flags);
        const bool state_read = ReadValue(guest, liftable + 0x28, valid) && ReadValue(guest, liftable + 0x2c, state);
        liftable_text = "at " + Hex(liftable) + " offered bit " +
                        (!flags_read ? std::string("?") : (flags & 4u) != 0 ? std::string("SET") : std::string("clear")) +
                        " state " +
                        (!state_read ? std::string("?") : (valid & 1) != 0 ? std::to_string(state) : std::string("not set"));
    }
    return "(Lifter " + (lifter_read ? "state " + std::to_string(lifter_state) : std::string("not read")) +
           "; target Liftable " + liftable_text + "; link gate " + (gate ? "ok" : "failed") + "; carrier verbs " +
           verbs(carrier) + ", target verbs " + verbs(target) + ")";
}

// The actor's name (actor + 0x260 -> a C string, as coop_fairy.h's
// addr::kActorName) is `name`, or not readable yet (then the vtable decides).
bool NameFits(Guest& guest, std::uint64_t actor, const std::string& name) {
    constexpr std::uint64_t kActorName = 0x260;
    std::uint64_t text = 0;
    if (!ReadValue(guest, actor + kActorName, text) || text == 0) {
        return true;
    }
    std::string read(name.size() + 1, '\0');
    if (!guest.Read(text, read.data(), read.size())) {
        return true;
    }
    return read.compare(0, name.size(), name) == 0 && read[name.size()] == '\0';
}

} // namespace

Mat3 QuatToMatrix(const Quat& q) {
    const double n = std::sqrt(double(q[0]) * q[0] + double(q[1]) * q[1] + double(q[2]) * q[2] +
                               double(q[3]) * q[3]);
    if (!(n > 1e-6) || !std::isfinite(n)) {
        return {1, 0, 0, 0, 1, 0, 0, 0, 1};
    }
    const double x = q[0] / n, y = q[1] / n, z = q[2] / n, w = q[3] / n;
    return {
        float(1 - 2 * (y * y + z * z)), float(2 * (x * y - z * w)),     float(2 * (x * z + y * w)),
        float(2 * (x * y + z * w)),     float(1 - 2 * (x * x + z * z)), float(2 * (y * z - x * w)),
        float(2 * (x * z - y * w)),     float(2 * (y * z + x * w)),     float(1 - 2 * (x * x + y * y)),
    };
}

const char* PhaseText(Phase phase) {
    switch (phase) {
    case Phase::no_block:
        return "no block";
    case Phase::allocating:
        return "allocating";
    case Phase::idle:
        return "idle";
    case Phase::creating:
        return "creating";
    case Phase::live:
        return "live";
    case Phase::deleting:
        return "deleting";
    }
    return "?";
}

const char* ShowText(Show show) {
    switch (show) {
    case Show::show:
        return "show";
    case Show::hold:
        return "hold";
    case Show::hide:
        return "hide";
    }
    return "?";
}

Director::Director(Log log, bool verbose, bool anim)
    : log_(std::move(log)), verbose_(verbose), anim_(anim) {}

void Director::SetInput(Input input) {
    std::lock_guard lock(input_mutex_);
    next_input_ = std::move(input);
}

void Director::Say(const std::string& text) const {
    if (log_) {
        log_("coop: puppet: " + text);
    }
}

std::vector<Director::SlotView> Director::Slots() const {
    std::vector<SlotView> out;
    for (const auto& s : slots_) {
        const Target* t = Wanted(s.number);
        out.push_back({s.number, s.phase, s.block, s.actor, s.actor_name, s.anim_name, s.strays.size(), s.native_parked, {},
                       s.shown, s.seen, t != nullptr && t->anim ? t->anim->name : std::string(), s.native && s.horse_ride.Bound()});
        for (const auto& stray : s.strays) {
            if (stray.actor != 0 && CoopNativePlayer::IsPlayerActor(stray.name)) out.back().stray_players.push_back(stray.actor);
        }
        for (const auto& stray : s.given_up) out.back().stray_players.push_back(stray.actor);
    }
    return out;
}

std::vector<Director::SlotView> Director::SlotsSeen() const {
    std::lock_guard lock(seen_slots_mutex_);
    return seen_slots_;
}

void Director::KeepSlotsSeen() {
    if (slots_.empty()) return;  // (never a slot, as in solo: nothing to copy; a slot once made stays in the list)
    std::vector<SlotView> now = Slots();
    std::lock_guard lock(seen_slots_mutex_);
    seen_slots_.swap(now);
}

bool Director::LatePlayerNow() const {
    // (an empty name: no scene read, so it may be this one)
    const auto here = [this](const std::string& scene) { return scene.empty() || scene_.empty() || scene == scene_; };
    return std::any_of(late_lost_.begin(), late_lost_.end(), here) ||
           std::any_of(slots_.begin(), slots_.end(), [&here](const Slot& s) {
               return std::any_of(s.late.begin(), s.late.end(), [&here](const Slot::Late& l) {
                   return CoopNativePlayer::IsPlayerActor(l.name) && here(l.scene);
               });
           });
}

void Director::SetScene(std::string scene) {
    std::lock_guard lock(input_mutex_);
    next_input_.scene = std::move(scene);
}

void Director::WatchLate(Slot& slot, std::uint64_t now_ms) {
    // (said before the slot leaves Phase::creating, so the present thread sees one or the other)
    if (CoopNativePlayer::IsPlayerActor(slot.actor_name)) late_player_left_.store(true);
    slot.late.push_back({slot.handle, slot.request, slot.actor_name, slot.scene, now_ms});
}

void Director::LateUnwatched(const Slot::Late& late) {
    CoopBodyCount::Add(CoopBodyCount::Field::leaked_late);  // row 953: if it lands, untracked
    if (CoopNativePlayer::IsPlayerActor(late.name)) late_player_left_.store(true);
    if (CoopNativePlayer::IsPlayerActor(late.name) &&
        std::find(late_lost_.begin(), late_lost_.end(), late.scene) == late_lost_.end()) {
        late_lost_.push_back(late.scene);
    }
}

std::vector<Director::DressView> Director::DressTargets() const {
    std::vector<DressView> out;
    for (const auto& s : slots_) {
        if (s.phase != Phase::live || s.actor == 0 || s.block == 0) continue;
        if (CoopStandIn::IsStandIn(s.actor_name)) continue;  // (design-no-pack-visible-players-0143: never dressed)
        // (a donor, the stand-in or hidden, wears its player's look: its own number has none)
        const std::uint8_t player = PlayerOf(s.number);
        const Target* t = Wanted(player);
        // (G4: a character's real Player wears its character's parts, as the character's puppet does)
        const bool character = IsCharacterActor(s.actor_name) || CoopNativePlayer::IsNativeCharacter(s.actor_name);
        // (their look as received: a Link puppet takes its eyes and hair parts, a character's puppet its character
        // parts, npc-customize; CoopCharColours::ForModel is the one rule)
        const auto parts = CoopLookShare::Of(player);
        const auto colours = CoopCharColours::ForModel(
            !character,
            [&parts](std::uint8_t number) -> std::optional<std::uint32_t> {
                if (parts) {
                    for (const auto& p : *parts) {
                        if (p.part == number) return p.colour;
                    }
                }
                return std::nullopt;
            },
            t != nullptr && character ? static_cast<std::uint32_t>(t->custom & 0xFFFFFFu) : 0u);
        out.push_back({.number = s.number,
                       .player = player,
                       .actor = s.actor,
                       .cell = s.block + block::kDress,
                       .custom = colours.custom,
                       .character = character,
                       .mods_routine = IsCharacterActor(s.actor_name) && character_apply_ != 0 &&
                                       character_apply_state_ == 1,  // (the mod's own routine: puppets only)
                       .actor_name = s.actor_name,
                       .eyes = colours.eyes,
                       .hair = colours.hair});
    }
    return out;
}

bool Director::NativeReady(std::uint8_t number) const {
    if (number < 1 || number > coop::protocol::kMaxPlayers) return false;
    for (const auto& s : slots_) {
        if (s.number == number) {
            // pickup-invis-fable: and the game runs it (Slot::native_asleep): one it no longer steps is never the
            // body shown, so their donor is not hidden for it.
            return s.native && s.phase == Phase::live && s.actor != 0 && !s.native_asleep &&
                   native_dressed_[number].load(std::memory_order_relaxed) == s.actor;
        }
    }
    return false;
}

bool Director::NativeParked(const Target& t) const {
    // A local co-op player's real Player (no donor) is always its own; a remote one is parked while their action
    // shows on their donor or until it wears their look.
    // (design-epona-p4-fail-0144 P3: on their horse copy by the game's ride it is the body shown, whatever they play)
    if (!t.donor.empty() && HorseMounted(t.number)) return !NativeReady(t.number);
    return !t.donor.empty() && (t.native_parked || !NativeReady(t.number));
}

bool Director::HorseMounted(std::uint8_t number) const {
    for (const auto& s : slots_) {
        // (rca-epona-seat-rider-floats-0144: and its own slot 0 has played a riding command: until then it is parked
        // for its donor, which stays drawn at the same place: no standing frame on the seat is ever seen)
        if (s.number == number) return s.native && s.horse_mounted && s.horse_seen && s.horse_ride.Bound();
    }
    return false;
}

bool Director::HorseSeatWaits(const Slot& slot) {
    return RemoteNative(slot) && !slot.horse_gave_up && slot.actor_name.rfind("CoopNative_", 0) == 0 &&
           HorseRideHost(slot.number) != 0;
}

void Director::HorseSeatFrame(Slot& slot, Guest& guest) {
    const Target* t = Wanted(slot.number);
    slot.body_move = false;  // (the ride carries it: no setter of ours)
    if (t == nullptr) return;
    // rca-epona-seat-rider-floats-0144 step 3: shown only once its own slot 0 plays a riding command (HorsePoseCall
    // asks it); from then on for the whole ride (a frame of its own Wait before the replay is no swap of bodies).
    if (slot.horse_mounted && !slot.horse_seen) {
        const auto own = OwnCommand(guest, slot.actor);
        slot.horse_seen = own && CoopDbno::Body::Riding(*own);
    }
    const bool shown = slot.horse_mounted && slot.horse_seen && NativeShown(*t) && t->show != Show::hide;
    if (slot.horse_mounted) {
        slot.native_parked = false;
        slot.native_air = true;  // (its gravity stays 0 on the horse; NativeKeep gives it back once it is off)
        slot.native_park_at.reset();
        slot.native_live_frames = 0;
        slot.native_far = 0;
        slot.native_keep_ms = 0;
        slot.native_far_ms = 0.0;
        slot.native_settling = false;
        slot.native_settle_frames = 0;
    }
    if (!shown) {
        NativeHide(slot, guest);  // (mounting: their donor is drawn until the game has it on the horse)
    } else if (slot.native_hidden) {
        NativeUnhide(slot, guest);
        Say("P" + std::to_string(slot.number) + " real Player shown on their horse copy");
    }
}

bool Director::NativeSettling(std::uint8_t number) const {
    for (const auto& s : slots_) {
        if (s.number == number) return s.native && s.native_settling;
    }
    return false;
}

bool Director::NativeShown(const Target& t) const {
    // Shown only while it shows their moves, wears their look and does nothing of its own (row 381).
    return t.donor.empty() || (!NativeParked(t) && !NativeSettling(t.number));
}

bool Director::NativeSettle(bool& settling, std::uint32_t& frames, const std::optional<std::string>& own) {
    if (!own) {  // not read: shown as before row 381
        settling = false;
        frames = 0;
        return false;
    }
    if (!Planner::IsNativeMoveCommand(*own)) {  // its own fall, landing, roll ...: their donor stands in
        settling = true;
        frames = 0;
        return true;
    }
    if (settling && ++frames >= kNativeSettleFrames) {
        settling = false;
        frames = 0;
    }
    return settling;
}

std::vector<Director::LookView> Director::NativeLooks() const {
    std::vector<LookView> out;
    for (const auto& s : slots_) {
        if (!RemoteNative(s) || s.phase != Phase::live || s.actor == 0 || s.block == 0) continue;
        const Target* t = Wanted(s.number);
        if (t == nullptr || t->donor.empty() || t->actor != s.actor_name) continue;
        LookView v{.number = s.number, .actor = s.actor, .donor = 0, .cell = s.block + block::kNativeLook, .donor_name = t->donor,
                   .look_key = t->look_key, .idle_handles = 0};
        for (std::size_t i = 0; i < t->gear.size(); ++i) {
            // (Equip never takes a carried piece off: it is only put away, and stays on the copy that wore it)
            if (GearIsCarried(i) && kGearSlots[i] >= 0 && t->gear[i] && t->gear[i]->empty()) {
                v.idle_handles |= 1u << kGearSlots[i];
            }
        }
        for (const auto& d : slots_) {
            if (d.number == kDonorBase + s.number && d.phase == Phase::live && d.actor_name == t->donor) {
                v.donor = d.actor;
            }
            if (d.number == kDonorBase + s.number && d.phase == Phase::idle && d.elink_wait_said_ms != 0) v.room_wait = true;
        }
        out.push_back(std::move(v));
    }
    return out;
}

const Target* Director::Wanted(std::uint8_t number) const {
    for (const auto& t : input_.targets) {
        if (t.number == number) {
            return &t;
        }
    }
    return nullptr;
}

Director::Slot& Director::SlotFor(std::uint8_t number) {
    for (auto& s : slots_) {
        if (s.number == number) {
            return s;
        }
    }
    Slot s;
    s.number = number;
    slots_.push_back(s);
    return slots_.back();
}

std::optional<Call> Director::Step(Guest& guest, bool after_call, std::uint64_t result,
                                   std::uint64_t now_ms) {
    if (!after_call) {
        NewFrame(guest, now_ms);
        // The copy first: a late create that landed is in it before LatePlayerLeft says none is on its way.
        KeepSlotsSeen();
        late_player_left_.store(LatePlayerNow());  // (a create timing out later in this frame: WatchLate)
        PoseFrame(guest, now_ms);
        RefuseShieldFire(guest);
        if (as_vars_probe_on_) {
            AsVarsProbeFrame(guest, now_ms);
        }
    } else if (pending_ != Pending::none) {
        Finish(guest, result, now_ms);
    }
    if (input_.main_base == 0 || calls_ >= kMaxCallsPerFrame) {
        return std::nullopt;
    }
    if (!own_asked_) {
        own_asked_ = true;
        if (auto call = OwnState(guest)) {
            ++calls_;
            return call;
        }
    }
    // fix-owner6-nayru-4: our Link made again with another player's Nayru time (the shared PlayerStatus value their
    // body's countdown writes): the game's stop on our new part, once. Never on our own cast (see OurNayruNext).
    if (!our_nayru_asked_) {
        our_nayru_asked_ = true;
        const bool remote_on = std::any_of(slots_.begin(), slots_.end(),
                                           [](const Slot& s) { return s.nayru_timer.on; });
        if (auto call = CoopLinkSound::OurNayruNext(our_nayru_, guest, input_.main_base,
                                                    CoopPose::FindPlayer(guest, input_.main_base), remote_on,
                                                    [this](const std::string& line) { Say(line); })) {
            pending_ = Pending::our_nayru;
            ++calls_;
            return call;
        }
    }
    for (const auto& t : input_.targets) {
        SlotFor(t.number);
    }
    for (auto& s : slots_) {
        if (s.phase == Phase::live || Wanted(s.number) == nullptr) {
            s.missing_since_ms = 0;
        } else if (s.missing_since_ms == 0) {
            s.missing_since_ms = now_ms == 0 ? 1 : now_ms;
        }
    }
    LookRoomStep(guest, now_ms);
    // The frame's call budget goes round the puppets: each frame starts one
    // slot further on, so with many puppets (up to 15) the last ones are not
    // starved by the first ones' calls.
    const std::size_t n = slots_.size();
    for (std::size_t i = 0; i < n; ++i) {
        auto& slot = slots_[(first_slot_ + i) % n];
        if (auto call = Next(slot, guest, now_ms)) {
            pending_slot_ = slot.number;
            ++calls_;
            return call;
        }
    }
    return std::nullopt;
}

// sword-3: the game's own state of the local Link's sword or shield
// (kEquipState, 0xce7ab0(eu, slot)), one slot a frame in turn. The sender's
// request-byte reading misses changes made inside one game frame
// (coop_puppet_own.h); this answer is what it sends instead. No local Link
// (a load, the title): nothing asked, and the stored answers go stale.
std::optional<Call> Director::OwnState(Guest& guest) {
    const std::uint64_t player = CoopPose::FindPlayer(guest, input_.main_base);
    std::uint64_t parts = 0;
    std::uint64_t eu = 0;
    if (player == 0 || !ReadValue(guest, player + addr::kActorParts, parts) || parts == 0 ||
        !ReadValue(guest, parts + addr::kPartsEquipmentUser, eu) || eu == 0) {
        return std::nullopt;
    }
    own_index_ = own_next_;
    own_next_ = (own_next_ + 1) % CoopPuppetOwn::kSlots.size();
    Call c;
    c.function = input_.main_base + addr::kEquipState;
    c.x[0] = eu;
    c.x[1] = CoopPuppetOwn::kSlots[own_index_];
    pending_ = Pending::own_state;
    return c;
}

// Once a frame, the full-body pose copy (coop_pose.cpp): our skeleton is
// read and each live puppet's is written.
// Rows 435/436 (owner rc0130 4f9b8f29c: the carrier "gliding frozen in the carry pose", and on a first pick-up the
// Cucco "equipped as a sword" with the carrier running arms down): a real Player takes no bones, so while its Lifter
// holds a thing for its player its own AI showed a carry only as far as CarrierPoseCall could pin one clip on slot 0.
// While it holds (an object, or a carried player on a third game) it takes its player's body poses as their copy
// does: the same skeleton our own Link's pose is read from (CoopPose::OnCalcFrame reads ours and writes theirs by one
// finder), so its arms, legs and the hand the Lifter binds to are the ones on its player's own screen (the pick-up,
// the arms-up walk, the throw). Not while parked, and never a Character Select character.
// carry-fable-5 (owner rc0130 0931c9bff: "Carry animation still sliding"): and for the WHOLE carry of our Link by this
// player (asked yes until its end), not only while its Lifter holds. Its real Player stands in for its donor from
// the yes on (A 10415 'shown', P66 hidden), put along its player's places with no stick of its own ('copy moves by
// their stick 0'), so every frame without poses it glides in a stand: before the take, and for the rest of the carry
// when the hold was lost (A 10442: every hold of that build, 8 frames after the take).
bool Director::HolderTakesPose(const Slot& slot) const {
    const bool carries_us = g_our_carrier.load(std::memory_order_relaxed) == PlayerOf(slot.number) &&
                            static_cast<OurCarry>(g_our_carry.load(std::memory_order_relaxed)) != OurCarry::none;
    return slot.phase == Phase::live && slot.actor != 0 && slot.native && !slot.native_parked &&
           slot.number < kDonorBase && !IsCharacterActor(slot.actor_name) &&
           // fix-playable-npc-carry-0152: a character's real Player too, at the world build. With its own carry layer
           // alone its hand stayed low, and what it held (our Link, a bomb) lay across it.
           (CoopPose::CharacterPoseOn() || !CoopNativePlayer::IsNativeCharacter(slot.actor_name)) &&
           ((slot.object_actor != 0 && slot.object_last_held) || (slot.third_carried != 0 && slot.third_last_held) ||
            carries_us);
}

void Director::PoseFrame(Guest& guest, std::uint64_t now_ms) {
    if (!pose_copy_) {
        return;
    }
    std::vector<std::pair<std::uint8_t, std::uint64_t>> puppets;
    std::vector<std::pair<std::uint8_t, std::uint64_t>> characters;  // CoopPose::NoteBodies: drawn or parked
    const Slot* holder = nullptr;  // carry-fable-5: the first real Player that takes poses (its proof lines below)
    for (const auto& slot : slots_) {
        // A Character Select character's puppet takes them too, at the world build only (BodyTakesPose,
        // fix-playable-npc-carry-0152): copied at the first SVC, before its own animation, they left it stiff
        // (2026-11-18, Sheik). A pose of another skeleton is refused, and its animation commands show it as before.
        // (design-no-pack-visible-players-0143: a stand-in takes no pose: another skeleton, the game's own)
        if (slot.phase == Phase::live && slot.actor != 0 && !slot.native && IsCharacterActor(slot.actor_name)) {
            characters.emplace_back(PlayerOf(slot.number), slot.actor);
        }
        if (slot.phase == Phase::live && slot.actor != 0 && !slot.native && BodyTakesPose(slot.actor_name) &&
            !CoopStandIn::IsStandIn(slot.actor_name)) {
            // Row 376: a drawn look donor takes its player's poses (PoseNumberOf), a parked one none.
            if (const std::uint8_t number = PoseNumberOf(slot.number, slot.shown != Show::hide); number != 0) {
                puppets.emplace_back(number, slot.actor);
            }
        } else if (HolderTakesPose(slot)) {
            puppets.emplace_back(PlayerOf(slot.number), slot.actor);
            if (holder == nullptr) holder = &slot;
        }
    }
    CoopPose::OnCalcFrame(guest, input_.main_base, puppets, now_ms);
    CoopPose::NoteBodies(guest, characters, now_ms);
    pose_fits_ = 0;
    for (const auto& [number, actor] : characters) {
        if (number < 64 && CoopPose::Fits(number, now_ms)) pose_fits_ |= std::uint64_t{1} << number;
    }
    // anim-sync-all P1/P2: each player's copies of their other bodies (their Epona, their shots' stand-ins: the
    // hookshot chain) take those bodies' poses.
    {
        const auto live = CoopSpawn::TheDirector().Live();
        auto targets = CoopRide::PoseTargets(live);
        auto shots = CoopSpawn::TheDirector().PoseTargets();
        targets.insert(targets.end(), shots.begin(), shots.end());
        // anim-sync P4: each player's enemy form copy takes their form's pose, only at the world build (its own AS
        // keeps playing FORM_MOVES' moves and would draw over a first-SVC write: none is made without the wrap).
        if (CoopPose::AtWorldBuild() && CoopPose::FormPoseOn()) {
            auto forms = CoopFormCopiesGame::PoseTargets(live);
            targets.insert(targets.end(), forms.begin(), forms.end());
        }
        CoopPose::WriteCopies(guest, targets, now_ms);
    }
    // design-boss-copies-0152 P5: our bosses' bones read, and each boss copy's owner's bones on it.
    CoopBossBones::OnCalcFrame(guest, CoopEvery::NowUs());
    CoopPose::PublishPoses();  // anim-sync P4: the frame's writes to the world build's wrap (nothing without it)
    // carry-fable-5 (owner rc0130 0931c9bff: "Carry animation still sliding"): the proof the holder's poses take. A
    // line when a real Player starts taking its player's poses, then one a second: frames written, and whether the
    // game kept the bone written the frame before (kept) or its own animation put its bone over it (overwritten).
    static std::uint64_t s_holder_actor = 0;
    static std::uint32_t s_holder_frames = 0;
    if (holder == nullptr) {
        if (s_holder_actor != 0) {
            Say("the real Player that held no longer takes its player's poses (its Lifter holds nothing, or parked)");
            CoopPose::TakeWritesOf(0);
        }
        s_holder_actor = 0;
        s_holder_frames = 0;
    } else {
        const std::string who = "P" + std::to_string(PlayerOf(holder->number));
        if (holder->actor != s_holder_actor) {
            s_holder_actor = holder->actor;
            s_holder_frames = 0;
            CoopPose::TakeWritesOf(holder->actor);
            Say(who + " real Player takes its player's poses while it carries (" +
                (holder->object_actor != 0 && holder->object_last_held ? "an object" : "a carried player") + ")");
        } else if (++s_holder_frames % 60 == 0) {
            const CoopPose::ActorWrites w = CoopPose::TakeWritesOf(holder->actor);
            Say(who + " real Player's poses, last 60 frames: " + std::to_string(w.written) + " written, " +
                std::to_string(w.none) + " none came, " + std::to_string(w.refused) + " refused; " +
                (CoopPose::AtWorldBuild() ? "its world was built from them " + std::to_string(w.kept) + ", not " +
                                                std::to_string(w.overwritten)
                                          : "the game kept " + std::to_string(w.kept) + ", put its own over " +
                                                std::to_string(w.overwritten)));
        }
    }
}

// Row 307: once a frame while LICHII_COOP_AS_VARS_PROBE=1, our Link's AS controller and the live puppets' to
// the probe (coop_as_vars.h); it only reads.
void Director::AsVarsProbeFrame(Guest& guest, std::uint64_t now_ms) {
    const std::uint64_t player = CoopPose::FindPlayer(guest, input_.main_base);
    std::array<float, 3> place{};
    if (player == 0 || !guest.Read(player + addr::kActorPosition, place.data(), sizeof(place))) {
        return;
    }
    std::vector<std::pair<std::string, std::uint64_t>> puppets;
    for (const auto& slot : slots_) {
        if (slot.phase == Phase::live && slot.actor != 0) {
            puppets.emplace_back("P" + std::to_string(slot.number) + " " + slot.actor_name,
                                 Controller(guest, slot.actor));
        }
    }
    const auto read = [&guest](std::uint64_t at, void* out, std::size_t size) { return guest.Read(at, out, size); };
    for (const std::string& line :
         as_vars_probe_.Look(read, Controller(guest, player), place, now_ms, puppets)) {
        Say("as-vars probe: " + line);
    }
    // Row 307's values as the game's own lookups give them (coop/host/as_vars.hpp, reads only), every
    // kVarsEveryMs: our Link's, then each live puppet's: `as-vars probe: vars <who> L=.. V=.. S=.. bits=..`.
    if (as_vars_lines_ >= kVarsMaxLines || (as_vars_ms_ != 0 && now_ms - as_vars_ms_ < kVarsEveryMs)) {
        return;
    }
    as_vars_ms_ = now_ms;
    struct GuestMemory final : coop::host::GameMemory {
        Guest& g;
        std::uint64_t base;
        GuestMemory(Guest& guest_in, std::uint64_t base_in) : g(guest_in), base(base_in) {}
        std::uint64_t main_base() const override { return base; }
        bool read(std::uint64_t address, std::span<std::uint8_t> out) override {
            return g.Read(address, out.data(), out.size());
        }
    } memory(guest, input_.main_base);
    std::string line = "as-vars probe: vars";
    const auto add = [&](const std::string& who, std::uint64_t actor, coop::host::AsVarsMemo& memo) {
        const std::uint64_t as = CoopAsVars::Writer::AsOf(read, actor);
        const auto v = coop::host::read_as_vars(memory, as, memo);
        char buf[160];
        if (v) {
            std::snprintf(buf, sizeof buf, " | %s L=%.3f V=%.3f S=%.3f bits=%u", who.c_str(), v->left_stick_length,
                          v->linear_vel_xz, v->xz_speed, static_cast<unsigned>(v->bits));
        } else {
            std::snprintf(buf, sizeof buf, " | %s none", who.c_str());
        }
        line += buf;
    };
    add("ours", player, as_vars_memo_ours_);
    for (auto& slot : slots_) {
        if (slot.phase == Phase::live && slot.actor != 0) {
            add("P" + std::to_string(slot.number) + " " + slot.actor_name, slot.actor, slot.as_vars_memo);
        }
    }
    ++as_vars_lines_;
    Say(line);
}

// pickup-invis-fable-3: the game's own wake of a suspended actor is pending (state 5, no suspend reason left, its
// request word asks addr::kRequestWake: main+0x1a66f0).
bool Director::NativeWaking(std::uint32_t state, bool have_request, std::uint32_t request) {
    return state == addr::kStateSuspended && have_request && (request & addr::kRequestSuspendReasons) == 0 &&
           (request & addr::kRequestWake) != 0;
}

// Whether a real Player that is not 'present' is taken as not run (their donor stands in). `counted`: its frames in
// a row off without the game's wake pending; `all`: all its frames in a row off.
bool Director::NativeOffLong(std::uint32_t state, std::uint32_t counted, std::uint32_t all) {
    if (state == addr::kStatePresent) return false;
    if (state != addr::kStateSuspended) return true;
    return counted >= kNativeSuspendFrames || all >= kNativeWakeFrames;
}

// Read only, for the log: a real Player's state, request word and suspend reasons, its Lifter's state and held id,
// and the same three words of the actor that Lifter holds (the object copy it took, else the actor of ours with that
// id). The only proof path for who suspends it (rca-review-fable).
std::string Director::NativeOffWords(const Slot& slot, Guest& guest, std::uint32_t state) const {
    const auto words = [&guest](std::uint64_t actor, std::uint32_t st, bool have_st) {
        std::uint32_t request = 0;
        std::string out = have_st ? "state " + std::to_string(st) : std::string("state not read");
        if (ReadValue(guest, actor + addr::kActorRequest, request)) {
            out += ", request word " + Hex(request) + ", suspend reasons " +
                   Hex((request & addr::kRequestSuspendReasons) >> 10);
        } else {
            out += ", request word not read";
        }
        return out;
    };
    std::string out = words(slot.actor, state, true);
    std::uint64_t table = 0;
    std::uint64_t lifter = 0;
    CoopLiftPlayer::GameHeld g;
    if (!(ReadValue(guest, slot.actor + CoopBossNative::addr::kActorComponents, table) && table != 0 &&
          ReadValue(guest, table + CoopLiftPlayer::held::kComponentLifter, lifter) && lifter != 0 &&
          ReadValue(guest, lifter + CoopLiftPlayer::held::kLifterState, g.state) &&
          ReadValue(guest, lifter + CoopLiftPlayer::held::kLifterHeldId, g.id))) {
        return out + ", its Lifter not read";
    }
    out += ", its Lifter state " + std::to_string(g.state) + " held id " + Hex(g.id);
    if (g.id == CoopLiftPlayer::held::kNoId) return out;
    const auto has_id = [&](std::uint64_t actor) {
        std::uint32_t id = CoopLiftPlayer::held::kNoId;
        return actor != 0 && actor != slot.actor && ReadValue(guest, actor + CoopLiftPlayer::held::kActorId, id) &&
               id == g.id;
    };
    std::uint64_t held = has_id(slot.object_actor) ? slot.object_actor : 0;
    if (held == 0) {
        const std::uint64_t link = CoopPose::FindPlayer(guest, input_.main_base);
        if (has_id(link)) held = link;
    }
    for (const auto& s : slots_) {
        if (held == 0 && has_id(s.actor)) held = s.actor;
    }
    if (held == 0) return out + ", the held actor not found";
    std::uint32_t held_state = 0;
    const bool have = ReadValue(guest, held + addr::kActorState, held_state);
    return out + ", the held actor " + Hex(held) + ": " + words(held, held_state, have);
}

bool Director::PlayerLiftHolds(Guest& guest) const {
    if (slots_.empty() || input_.main_base == 0) return false;
    const std::uint64_t link = CoopPose::FindPlayer(guest, input_.main_base);
    if (link == 0) return false;  // a load
    const auto lifter_holds = [&guest](std::uint64_t holder, std::uint64_t what) {
        std::uint64_t table = 0, lifter = 0;
        CoopLiftPlayer::GameHeld g;
        std::uint32_t id = CoopLiftPlayer::held::kNoId;
        return ReadValue(guest, holder + CoopBossNative::addr::kActorComponents, table) && table != 0 &&
               ReadValue(guest, table + CoopLiftPlayer::held::kComponentLifter, lifter) && lifter != 0 &&
               ReadValue(guest, lifter + CoopLiftPlayer::held::kLifterState, g.state) &&
               ReadValue(guest, lifter + CoopLiftPlayer::held::kLifterHeldId, g.id) &&
               ReadValue(guest, what + CoopLiftPlayer::held::kActorId, id) &&
               CoopLiftPlayer::HeldOf(g, id) == CoopLiftPlayer::HeldBy::this_copy;
    };
    for (const Slot& s : slots_) {
        if (s.phase != Phase::live || s.actor == 0) continue;
        if (s.third_carried == CoopLiftPlayer::third_hold::kSelf || s.seat_ride.Bound()) return true;
        if (s.native && lifter_holds(s.actor, link)) return true;
        if (CoopLiftPlayer::LiftKeyed(s.number, s.native, s.actor_name) && lifter_holds(link, s.actor)) return true;
    }
    return false;
}

void Director::NewFrame(Guest& guest, std::uint64_t now_ms) {
    ++frames_;
    CoopFreezeWatch::The().Frame(now_ms);  // fix-native-adopt-freeze-0144: the main thread ran co-op's frame
    // fix-ocarina-puppet-upside-down-0143: our own Link's side of the watcher's "hand bone" facts, once per Ocarina
    // in our hand (OwnHand), read every kOwnHandMs while another player is here (reads only; none alone).
    if (!slots_.empty() && now_ms - std::min(now_ms, own_hand_ms_) >= kOwnHandMs) {
        own_hand_ms_ = now_ms;
        const auto read_word = [&guest](std::uint64_t a) -> std::optional<std::uint64_t> {
            std::uint64_t w = 0;
            return guest.Read(a, &w, 8) ? std::optional<std::uint64_t>(w) : std::nullopt;
        };
        const std::uint64_t link = CoopPose::FindPlayer(guest, input_.main_base);
        const std::uint64_t bind = link != 0 ? CoopOcarina::HandBind::Find(read_word, link) : 0;
        const auto in_hand = CoopOcarina::OwnHand::InHand(read_word, bind);
        if (own_hand_.Due(in_hand.value_or(false), now_ms)) {
            std::string line = "our ocarina in hand: " + CoopOcarina::BindText(read_word, bind);
            const auto bone = CoopOcarina::BindBone(read_word, bind);
            const auto table = CoopPose::BoneTableOf(guest, link);
            if (bone && table && *bone < table->names.size()) {
                line += "; hand bone " + CoopOcarina::HandBoneText(table->names[*bone],
                                                                   CoopPose::LocalRotation(guest, link, *bone),
                                                                   std::nullopt);
            }
            Say(line);
        }
    }
    if (this == g_main_director.load(std::memory_order_relaxed)) {  // warp-held-softlock
        g_lift_hold.store(frames_ * 2 + (PlayerLiftHolds(guest) ? 1 : 0), std::memory_order_release);
    }
    calls_ = 0;
    own_asked_ = false;
    our_nayru_asked_ = false;
    if (pending_ == Pending::own_state || pending_ == Pending::our_nayru) {
        pending_ = Pending::none;  // not made: asked again this frame (our_nayru_.stop_part kept)
    }
    first_slot_ = slots_.empty() ? 0 : (first_slot_ + 1) % slots_.size();
    {
        // Row 953: what of ours is in the game now (coop_body_count.h), for the physics load line.
        std::uint64_t live = 0, natives = 0, strays = 0, late = 0;
        std::uint32_t holders = 0;  // fix-native-adopt-freeze-cause-0144: NativeHolders
        for (const Slot& s : slots_) {
            if (s.taken != 0) {
                ++live;
                if (s.native) ++natives;
            }
            strays += s.strays.size();
            late += s.late.size();
            if (s.native && s.number >= 1 && s.number < 32 &&
                (s.phase == Phase::creating || s.phase == Phase::live || s.phase == Phase::deleting)) {
                holders |= 1u << s.number;
            }
        }
        native_holders_.store(holders, std::memory_order_relaxed);
        CoopBodyCount::Set(CoopBodyCount::Field::puppets, live);
        CoopBodyCount::Set(CoopBodyCount::Field::natives, natives);
        CoopBodyCount::Set(CoopBodyCount::Field::strays, strays);
        CoopBodyCount::Set(CoopBodyCount::Field::late, late);
    }
    if (const std::uint32_t reset = native_reset_.exchange(0, std::memory_order_relaxed); reset != 0) {
        for (std::size_t n = 0; n < native_timeouts_.size() && n < 32; ++n) {
            if ((reset & (1u << n)) != 0) {
                native_timeouts_[n] = 0;   // a new session (ResetNativeTimeouts)
                native_proven_[n].clear();
            }
        }
        for (auto& slot : slots_) {  // fix-puppet-stray-storm-low-memory-0152: their bodies' (and donors') back-off too
            if (const unsigned n = PlayerOf(slot.number); n < 32 && (reset & (1u << n)) != 0) EndBackOff(slot, now_ms);
        }
        if (reset == ~0u) RetryNativeCharacters(true);  // fix-carry-refused-custom-models-0144: a new session
    }
    if (const std::uint32_t loads = NativeSceneLoads(); loads != native_scene_loads_) {
        native_scene_loads_ = loads;
        RetryNativeCharacters(false);  // fix-carry-refused-custom-models-0144: our zone loaded
        for (auto& r : look_retry_) r.Reset();
    }
    if (pending_ == Pending::dress && ++dress_not_made_ >= kDressNotMade && character_apply_state_ == 1) {
        character_apply_state_ = 2;
        Say("characters: the Character Select mod's colour routine at main+" + Hex(character_apply_) +
            " could not be called (not a game function of this build): co-op dresses the puppets itself");
    }
    if (pending_ != Pending::none) {
        // The cave did not make the call (its own limit): undo the phase.
        Slot& slot = SlotFor(pending_slot_);
        if (pending_ == Pending::malloc) {
            slot.phase = Phase::no_block;
        } else if (pending_ == Pending::create) {
            slot.phase = Phase::idle;
        } else if (pending_ == Pending::take || pending_ == Pending::drop || pending_ == Pending::late_take ||
                   pending_ == Pending::late_drop) {
            // Still creating with the flag set, or a late create still in its handle slot: asked again.
        } else if (pending_ == Pending::stray) {
            // Its next delete is due in kStrayDeleteMs anyway.
        } else {
            slot.phase = Phase::live;
        }
        // A sound call not made: its step is asked again (note) or the sound is lost
        // (link sound), never left waiting for a Finish that cannot come.
        if (pending_ == Pending::sound) {
            slot.sound.pending = CoopPuppetSound::State::Step::none;
        } else if (pending_ == Pending::long_sound) {
            slot.long_sound.pending = CoopPuppetSound::LongState::Step::none;  // asked again
        } else if (pending_ == Pending::link_sound) {
            CoopLinkSound::Dropped(slot.link_sound);
        } else if (pending_ == Pending::link_effect) {
            CoopLinkSound::Dropped(slot.link_effect);
        } else if (pending_ == Pending::link_piece) {
            CoopLinkSound::Dropped(slot.link_piece);
        } else if (pending_ == Pending::link_navi) {
            CoopLinkSound::Dropped(slot.link_navi);
        } else if (pending_ == Pending::link_navi_voice) {
            CoopLinkSound::Dropped(slot.link_navi_voice);
        } else if (pending_ == Pending::navi_red) {
            CoopLinkSound::NaviRedDropped(slot.navi_red);
        } else if (pending_ == Pending::flame) {
            CoopPuppetFlame::Dropped(slot.flame);
        } else if (pending_ == Pending::look) {
            CoopPuppetFlame::DroppedLooks(slot.looks);
        } else if (pending_ == Pending::aura) {
            slot.aura.Dropped();
        } else if (pending_ == Pending::nayru) {
            CoopLinkSound::NayruTimerDropped(slot.nayru_timer);
        }
        pending_ = Pending::none;
    }
    // Row 511 G1: a real Player slot no longer live (gone with a scene, its create undone, deleting) holds nothing:
    // CarrierHere says none until its frame in Next stores it again. (Only real Player slots: a fairy director's
    // slot numbers are players' too, and it has none.)
    for (const Slot& slot : slots_) {
        if (slot.native && slot.number < kDonorBase && slot.number < g_carrier_here.size() &&
            (slot.phase != Phase::live || slot.actor == 0)) {
            g_carrier_here[slot.number].store(0, std::memory_order_relaxed);
        }
    }
    {
        std::lock_guard lock(input_mutex_);
        input_ = next_input_;
        for (auto& t : next_input_.targets) {
            t.sounds.clear();  // each received sound is taken once
        }
    }
    if (after_lift_) {  // design-epona-p4-fail-0144 P3 (c): who can be seated here (not the fairies' director)
        std::uint32_t players = 0;
        for (const auto& t : input_.targets) {
            if (t.number >= 1 && t.number < 32 && !t.donor.empty() && t.actor.rfind("CoopNative_", 0) == 0) {
                players |= 1u << t.number;
            }
        }
        g_horse_seat_players.store(players, std::memory_order_relaxed);
    }
    for (auto& slot : slots_) slot.horse_stepped = false;
    // Row 11 looks: each real Player's donor, made and parked like a hidden puppet of its own number (no tag, Navi,
    // map icon, sound, lift or PvP: every one of those goes by a player number or a shown copy).
    // Row 11 animations: the real Player is never deleted to show what only their puppet shows. While it is parked
    // (Target::native_parked) or not live and dressed yet (NativeReady), the donor stands in: drawn, animated,
    // equipped and heard as their puppet; the swap either way is show/hide only (no create, no delete).
    for (std::size_t i = 0, n = input_.targets.size(); i < n; ++i) {
        Target& t = input_.targets[i];
        if (t.donor.empty() || t.number < 1 || t.number > coop::protocol::kMaxPlayers) continue;
        Target d;
        if (!NativeShown(t)) {
            d = t;  // (a copy of its target: drawn, animated and equipped as their puppet)
            d.why = "stand-in for the real Player";
            // (heard on the stand-in: the parked real Player plays none). Row 510: but their Navi's keys stay on
            // their own slot (NaviKeysCall: a donor never plays them, so dropped here they were never heard).
            t.sounds.erase(std::remove_if(t.sounds.begin(), t.sounds.end(),
                                          [](const CoopLinkSound::Sound& s) {
                                              return s.piece != CoopLinkSound::kNaviPiece;  // (her keys, her voice)
                                          }),
                           t.sounds.end());
        } else {
            d.position = t.position;
            d.rotation = t.rotation;
            d.show = Show::hide;
            d.why = "look donor";
            d.slide = t.slide;  // P5: shown again mid-slide it goes on from there
            d.gear = t.gear;  // its worn pieces are the real Player's gear textures
            d.color = t.color;
        }
        d.number = static_cast<std::uint8_t>(kDonorBase + t.number);
        d.actor = t.donor;
        d.donor.clear();
        d.native_parked = false;
        input_.targets.push_back(std::move(d));
    }
    if (after_lift_) FreshCopies();  // row 408: after the donors (a donor is a copy too), before anything is drawn this frame
    // design-ocarina-songs-heard: the player's OCARINA_SOUNDs go to their own slot only (the sound is the game-wide
    // Ocarina user's, not placed: once per player, never on a donor or a local co-op player's slot).
    for (const auto& t : input_.targets) {
        if (t.ocarina_sounds.empty() || t.number < 1 || t.number > coop::protocol::kMaxPlayers) continue;
        for (auto& slot : slots_) {
            if (slot.number != t.number || CoopStandIn::IsStandIn(slot.actor_name)) continue;
            for (const auto& e : t.ocarina_sounds) CoopPuppetSound::PushLong(slot.long_sound, e);
        }
    }
    for (auto& t : input_.targets) {
        for (auto& slot : slots_) {
            // (design-no-pack-visible-players-0143: a stand-in plays none of its player's sounds or effects)
            if (slot.number == t.number && !t.sounds.empty() && !CoopStandIn::IsStandIn(slot.actor_name)) {
                for (auto& s : t.sounds) {
                    if (!s.effect && s.piece == CoopLinkSound::kNaviPiece) {
                        // build-sync-net-lanes-0144 P3: their Navi's voice (her call): on their fairy's own sound
                        // user, their own slot only (as her keys below).
                        if (slot.number >= 1 && slot.number <= coop::protocol::kMaxPlayers) {
                            slot.link_navi_voice.heard.Push(std::move(s.name), s.at_ms);
                        }
                        continue;
                    }
                    if (s.effect && s.piece == CoopLinkSound::kNaviPiece) {
                        // Row 316: their Navi's key (lock-on, talk): on their fairy's own ELink user. Only the
                        // player's own slot plays it (a look donor standing in gets a copy of the same keys).
                        if (slot.number >= 1 && slot.number <= coop::protocol::kMaxPlayers) {
                            if (s.name == CoopLinkSound::kNaviRedKey) {
                                // Her red is a material animation, not an ELink key: played on the fairy's AS.
                                CoopLinkSound::HeardNaviRed(slot.navi_red, s.end, now_ms);
                            } else if (s.end) {
                                CoopLinkSound::End(slot.link_navi, std::move(s.name));
                            } else {
                                slot.link_navi.heard.Push(std::move(s.name), s.at_ms);
                            }
                        }
                        continue;
                    }
                    if (s.effect && s.piece != 0) {  // a held piece's key (the sword trail): on that piece's user
                        if (s.end) {
                            CoopLinkSound::End(slot.link_piece, std::move(s.name));
                        } else {
                            slot.link_piece.want = s.piece;  // another slot: Leave stops the old piece's first
                            slot.link_piece.heard.Push(std::move(s.name), s.at_ms);
                        }
                        continue;
                    }
                    if (s.effect && !CoopSpawn::CastFieldStandIn(s.name).empty()) {
                        // Row 343: their cast's own actor (Din's Fire's dome): no key of the puppet's user. Shown
                        // by the spawn sync as its stand-in where their puppet stands (CoopSpawn::CastFieldKey).
                        CoopSpawn::PushFieldCast({t.number, std::move(s.name), s.end, t.position});
                        continue;
                    }
                    if (s.effect) {  // LINK_EFFECT (row 310): on the puppet's effect user
                        if (s.end) {
                            CoopLinkSound::End(slot.link_effect, std::move(s.name));
                        } else {
                            CoopLinkSound::HeardStart(slot.link_effect, std::move(s.name), s.at_ms);  // (a repeat renews)
                        }
                        continue;
                    }
                    if (OcarinaSoundOn() && s.name.starts_with("Ocarina_")) {
                        continue;  // the OCARINA_NOTE path plays the notes: not twice
                    }
                    if (CoopLinkSound::OwnOnly(s.name)) {
                        continue;  // the sender's own (its low-health beep): an older sender sends it (row 163)
                    }
                    if (CoopLinkSound::BoomKey(s.name)) {
                        continue;  // fix-throw-boom-sound-0144: an older sender sends it; here it is the default boom
                    }
                    slot.link_sound.heard.Push(std::move(s.name), s.at_ms);
                }
            }
        }
        t.sounds.clear();
    }
    // fix-puppet-voices-0152: every live body of another player, shown or not (a hidden donor, a parked real Player and a
    // spare run their animation events too): its own voice keys are answered while their game sends their voice.
    for (auto& slot : slots_) {
        if (slot.phase != Phase::live || slot.actor == 0 || CoopStandIn::IsStandIn(slot.actor_name)) continue;
        const std::uint8_t player =
            PlayerOf(slot.number >= kFreshBase ? static_cast<std::uint8_t>(slot.number - kFreshBase) : slot.number);
        if (player < 1 || player > coop::protocol::kMaxPlayers) continue;  // (a local co-op player's: its own voice)
        CoopLinkSound::NoteBodyVoice(CoopPuppetSound::SoundUser(guest, slot.actor), CoopLinkSound::VoiceRelayed(player),
                                     slot.block, now_ms);
    }
    // design-nayru-puppet: every frame, each heard player's held Link effects (Nayru's Love) on the body shown now
    // (the real Player, or their donor standing in: the rule above), also on the frame the body swaps.
    for (const auto& t : input_.targets) {
        const std::uint8_t shown = HeldEffectsSlot(t, NativeShown(t));
        if (shown == 0) continue;
        const auto held = CoopLinkSound::Casting(t.number, now_ms);
        if (held.empty()) continue;
        for (auto& slot : slots_) {
            if (slot.number == shown && !CoopStandIn::IsStandIn(slot.actor_name)) {
                CoopLinkSound::Carry(slot.link_effect, held, now_ms);
            }
        }
    }
    MemoryState();  // fix-puppet-stray-storm-low-memory-0152
    if (input_.scene != scene_) {
        scene_ = input_.scene;
        // fix-solo-frame-leaked-totals-0153: another scene by name: the load ended the old one's requests and actors.
        // (One of an unknown place counts as this scene's: the next load ends it. No scene read: nothing ends yet.)
        const auto ended = [this](std::string& s) {
            if (s.empty()) s = scene_;
            return s != scene_;
        };
        if (!scene_.empty()) {
            std::erase_if(late_lost_, ended);
            for (auto& slot : slots_) {
                std::erase_if(slot.given_up, [&ended](Slot::Stray& s) { return ended(s.scene); });
            }
        }
        scene_since_ms_ = now_ms;
        not_live_since_ms_ = {};  // row 469: a new place: each player's 'not live' wait starts again
        // fix-players-invisible-until-load-0144: the drops were this scene's (a load is what ended them in the owner's
        // 12-14 runs): every body is asked again as the planner names it.
        drops_here_.clear();
        {
            std::lock_guard lock(tunic_mutex_);
            // design-no-pack-visible-players-0143 phase 2: a reason (b) stand-in decision asks the plain puppet again
            // at the first create here (kPlainRefusedAgain refusals put the stand-in back). Reason (a) never re-asks.
            if (!standin_pack_missing_ && standin_switch_ == CoopStandIn::Switch::unset) {
                for (const bool adult : {false, true}) {
                    if (standin_age_[adult ? 1 : 0].SceneChanged()) {
                        Say("stand-in: a new scene: " + CoopStandIn::PlainFor(adult) + " asked again (rule (b); " +
                            std::to_string(CoopStandIn::kPlainRefusedAgain) + " refusals put " +
                            CoopStandIn::ActorFor(adult) + " back)");
                    }
                }
            }
            if (!dropped_here_.empty()) {
                Say("a new scene: " + std::to_string(dropped_here_.size()) +
                    " body(ies) the game dropped in the last one are asked again");
                dropped_here_.clear();
            }
        }
        // Row 509: the load made our Link anew (its table may be a deleted seat Link's): no seat stays listed from the
        // old place; each seat is listed again once its new Link is present (below).
        CoopNativeGuard::ClearSeats();
        // design-no-pack-visible-players-0143 N3: each stand-in's meter line at an area load, read on the first frame
        // of the new scene before our own delete: whether the game's load left it alive.
        for (auto& slot : slots_) {
            if (input_.scene.empty() || slot.phase != Phase::live || slot.actor == 0 ||
                !CoopStandIn::IsStandIn(slot.actor_name) || slot.number >= standin_meter_.size()) {
                continue;
            }
            std::uint32_t state = 0;
            const bool read = ReadValue(guest, slot.actor + addr::kActorState, state);
            Say(standin_meter_[slot.number].Line(slot.number, slot.actor_name,
                                                 read ? std::optional<std::uint32_t>(state) : std::nullopt,
                                                 read && !Gone(state), now_ms));
        }
        // A load deletes every actor itself: what was a stray is gone or freed
        // memory now, never to be called on.
        for (auto& slot : slots_) {
            if (!slot.strays.empty()) {
                Say("P" + std::to_string(slot.number) + ": " + std::to_string(slot.strays.size()) +
                    " stray actor(s) let go: the scene changed (the load deletes them)");
                slot.strays.clear();
            }
            // fix-puppet-stray-storm-low-memory-0152: a new scene: its back-off ends (asked within kRetryMs, as before)
            EndBackOff(slot, now_ms);
        }
    }
    std::uint32_t live = 0;  // LiveMask(): rebuilt each frame
    std::array<std::uint64_t, coop::protocol::kMaxPlayers + 1> pvp_actors{};  // LivePvpActor(): the same
    std::array<std::uint64_t, coop::protocol::kMaxPlayers + 1> pvp_parked{};  // LivePvpParkedActor(): the same
    std::array<std::uint64_t, coop::protocol::kMaxPlayers + 1> pvp_aim{};  // LivePvpAimActor(): the same (row 382)
    std::array<CoopStatus::Body, coop::protocol::kMaxPlayers + 1> aim_kind{};  // design-enemy-status-looks P0c: its kind
    // LivePvpParkedActors(): the same (row 433): every parked _Pvp body of a player, in slot order, the first kPvpParkedMax.
    std::array<std::array<std::uint64_t, kPvpParkedMax>, coop::protocol::kMaxPlayers + 1> pvp_parked_all{};
    // (LivePvpParkedActor keeps its one body as before: a spare never takes the parked twin's or donor's place there.)
    const auto park_body = [&pvp_parked_all](std::uint8_t owner, std::uint64_t actor) {
        for (auto& a : pvp_parked_all[owner]) {
            if (a == 0 || a == actor) {
                a = actor;
                return;
            }
        }
    };
    std::array<std::uint64_t, coop::protocol::kMaxPlayers + 1> seen_actors{};  // LiveSeenActor(): the same
    if (input_.main_base == 0) {
        live_mask_.store(0, std::memory_order_relaxed);
        CoopNativeGuard::ClearSeats();  // row 509: no game, no seat Link (a new game's tables may reuse the words)
        NoCopyFrame(0, now_ms);  // row 469: no game, no target: every streak and timer ends
        for (auto& a : live_pvp_actor_) a.store(0, std::memory_order_relaxed);
        for (auto& a : live_pvp_parked_) a.store(0, std::memory_order_relaxed);
        for (auto& a : live_pvp_aim_) a.store(0, std::memory_order_relaxed);
        for (auto& p : live_pvp_parked_all_) {
            for (auto& a : p) a.store(0, std::memory_order_relaxed);
        }
        for (auto& a : live_seen_actor_) a.store(0, std::memory_order_relaxed);
        for (auto& a : dressed_actor_) a.store(0, std::memory_order_relaxed);
        equip_guard_.Forget();   // row 499: no game: nothing remembered
        equip_coop_link_ = 0;
        equip_written_link_ = equip_written_eu_ = equip_written_aux_ = 0;
        equip_slot_ours_.store(-1, std::memory_order_relaxed);
        return;
    }
    for (auto& slot : slots_) {
        KeepStrays(slot, guest);
        // review-c123-35 nit: every end of a slot's actor (deleted, gone, freed, re-made) passes here: a slot not
        // live keeps no third-carry state (CoopLiftPlayer::ForgetThirdCarry), so its next carry starts clean.
        if (slot.phase != Phase::live) {
            CoopLiftPlayer::ForgetThirdCarry(slot.third_hold, slot.third_carried, slot.third_gate_watch,
                                             slot.third_last_held, slot.third_going);
            slot.park_step = CoopLiftPlayer::third_hold::ParkStep::park;
            slot.self_throw.Reset();
            slot.self_velocity_owed = false;
            slot.seat_ride.Reset();  // carry-fable S2 (the cell is ours; the game's Rider sees its seat gone itself)
            slot.seat_watch = CoopLiftPlayer::FallbackWatch{};
            if (slot.grab_ride.Bound() && PlayerOf(slot.number) < g_grab_bound_host.size()) {
                g_grab_bound_host[PlayerOf(slot.number)].store(0, std::memory_order_relaxed);
            }
            slot.grab_ride.Reset();  // design-form-grab step 2b (the same cell, the same rule)
            slot.grab_gate = CoopFormGrab::CopyRideGate{};
            slot.grab_host = 0;
            slot.grab_watch = CoopLiftPlayer::FallbackWatch{};
            if (slot.horse_ride.Bound() && PlayerOf(slot.number) < 32) {  // design-epona-native-seat-0144 P3 (the same)
                g_horse_seated.fetch_and(~(1u << PlayerOf(slot.number)), std::memory_order_relaxed);
            }
            if (slot.horse_mounted) CoopNativeGuard::SetSeated(slot.number, false);  // (never set with the seat off)
            slot.horse_ride.Reset();
            slot.horse_host = 0;
            slot.horse_watch = CoopLiftPlayer::FallbackWatch{};
            slot.horse_mounted = false;
            slot.horse_gave_up = false;
            slot.horse_wait_frames = 0;
            slot.horse_seen = false;
            slot.horse_command = Anim{};
            // Row 414: the same for its object hold (the link cell is ours; the game's let-go was asked on the way).
            if (slot.object_actor != 0 && slot.number < kDonorBase && PlayerOf(slot.number) < g_object_native.size()) {
                g_object_native[PlayerOf(slot.number)].store(0, std::memory_order_relaxed);
            }
            if (slot.number < kDonorBase && PlayerOf(slot.number) < 32) {
                g_hold_ready.fetch_and(~(std::uint32_t{1} << PlayerOf(slot.number)), std::memory_order_relaxed);
                if (slot.native) g_carrier_here[PlayerOf(slot.number)].store(0, std::memory_order_relaxed);  // row 511
                // design-native-copies-uses-0144 U1: its twin and own use go with it (a next copy proves its own).
                g_live_sword_ok.fetch_and(~(std::uint32_t{1} << PlayerOf(slot.number)), std::memory_order_relaxed);
                g_live_own[PlayerOf(slot.number)].store(0, std::memory_order_relaxed);
                SetLiveHammerWorn(PlayerOf(slot.number), false);  // (U4: as its twin bit)
            }
            slot.live_use = 0;
            slot.object_hold = CoopLiftPlayer::ThirdHold{};
            slot.object_actor = 0;
            slot.object_gate_watch = CoopLiftPlayer::FallbackWatch{};
            slot.object_last_held = false;
            slot.object_arming = false;  // row 501 F1
            slot.object_arming_frames = 0;
            slot.third_arming = false;  // fix-carry-npc-horizontal-0144-3
            slot.third_arming_frames = 0;
            slot.third_arms_said = false;
            slot.object_arms_said = false;
            slot.carry_arms_shown = false;
            slot.carry_vars_kept = false;
        }
        if (slot.phase != Phase::creating && slot.phase != Phase::live &&
            slot.phase != Phase::deleting) {
            continue;
        }
        // rc14 owner log B1 (hookshot_log-B 4249 -> 5108): a create asked in the old scene just before a warp never
        // lands (the load ends the game's requests); waiting out kCreateTimeoutMs in the new scene left the other
        // player unseen ~15 s and counted as a native timeout (two = the plain puppet for the session). Ended at
        // the first frame of the new scene: watched as a late request (LateStep forgets it, its handle cleared),
        // made again at once, never a timeout.
        if (slot.phase == Phase::creating && !input_.scene.empty() && input_.scene != slot.scene) {
            CreateEndedByLoad(slot, guest, now_ms);
            continue;
        }
        if (slot.phase == Phase::creating) {
            Poll(slot, guest, now_ms);
            if (slot.phase != Phase::creating) {
                continue;
            }
        }
        slot.actor = Resolve(slot, guest);
        // Row 11 first run: a real Player has the game's Player class, so Resolve's vtable check also passes when the
        // copy was freed (a load) and our own new Link was made at its address. That actor is never this slot's:
        // forgotten at once, never called on, deleted or given another player's input (Frame lists slot actors).
        if (slot.native && slot.actor != 0 && slot.actor == CoopPose::FindPlayer(guest, input_.main_base)) {
            Say("P" + std::to_string(slot.number) + " " + slot.actor_name + " at " + Hex(slot.actor) +
                " is now our own Link (freed and its address reused): forgotten, never called on");
            slot.phase = Phase::idle;
            slot.actor = 0;
            slot.taken = 0;
            slot.request = 0;
            slot.take = slot.drop = false;
            slot.ocarina_hand = {};
            slot.lost_ms = now_ms;
            continue;
        }
        std::uint32_t state = 0;
        const bool have_state =
            slot.actor != 0 && ReadValue(guest, slot.actor + addr::kActorState, state);
        // fix-native-adopt-freeze-0144: a real Player body's first co-op frame after its take (the game ran a frame
        // with it). Three owner runs hung between "took actor" and this line: when it is missing, the game's frame of
        // the take is where (the freeze watch's line says whether a co-op call was open then).
        if (const auto note = slot.native && slot.phase == Phase::creating ? CoopFreezeWatch::The().Last(slot.actor)
                                                                           : std::nullopt;
            note && note->step == CoopFreezeWatch::Step::taken && frames_ > note->own_frame) {
            CoopFreezeWatch::The().Note(slot.number, slot.actor_name, slot.actor, CoopFreezeWatch::Step::first_frame,
                                        now_ms);
            Say("P" + std::to_string(slot.number) + " " + slot.actor_name + " actor " + Hex(slot.actor) +
                ": first frame after its take, state " + (have_state ? std::to_string(state) : "-") + " after " +
                std::to_string(now_ms - slot.since_ms) + " ms");
        }
        switch (slot.phase) {
        case Phase::creating:
            if (have_state && state == addr::kStatePresent) {
                if (slot.native) {
                    CoopFreezeWatch::The().Note(slot.number, slot.actor_name, slot.actor,
                                                CoopFreezeWatch::Step::present, now_ms);
                }
                Vec3 at{};
                ReadValue(guest, slot.actor + addr::kActorPosition, at);
                const auto list = sound_lists_.find(slot.actor_name);
                Say("P" + std::to_string(slot.number) + " " + slot.actor_name + " spawned after " +
                    std::to_string(now_ms - slot.since_ms) + " ms: request " + Hex(slot.request) +
                    ", actor " + Hex(slot.actor) + ", state 4, at " + VecText(at) +
                    (list == sound_lists_.end() ? std::string{} : ", sound list " + list->second));
                slot.phase = Phase::live;
                slot.since_ms = now_ms;
                slot.fails_in_row = 0;  // fix-puppet-stray-storm-low-memory-0152: made (in a row only)
                ELinkTook(slot, guest);   // fix-crash-as-custom-param-0144: what its effect user took
                drops_here_.erase(slot.actor_name);  // fix-players-invisible-until-load-0144: made here: a new count
                slot.shown = Show::show;  // a new actor stands where it was made
                slot.seen = Show::show;
                if (slot.native && RemoteNative(slot)) {
                    native_timeouts_[slot.number] = 0;  // (in a row only)
                    // row 724: this actor works. design-copy-pack-guards-0142 N3: the game's one name of an actor is
                    // +0x260 (the event cast binds by it, main+0x4be950); said once per proof, so a log shows it is
                    // the copy's pack name and never "Player".
                    if (native_proven_[slot.number].insert(NativeProofKey(slot.actor_name)).second) {
                        std::uint64_t text = 0;
                        std::array<char, 64> name{};
                        const bool read = ReadValue(guest, slot.actor + addr::kActorName, text) && text != 0 &&
                                          guest.Read(text, name.data(), name.size() - 1);
                        Say("native player: P" + std::to_string(slot.number) + "'s copy instance name '" +
                            (read ? std::string(name.data()) : std::string("(not read)")) + "' pack name '" +
                            slot.actor_name + "'");
                    }
                }
                slot.model_checked = !IsTunicActor(slot.actor_name);
                own_look_timeouts_.erase({slot.actor_name, slot.number});  // (in a row only)
                if (IsLookCopy(slot.actor_name)) look_made_ = true;  // fix-fairy-no-pack-0142
                {
                    // design-no-pack-visible-players-0143: a stand-in made zeroes its age's counts; a pack body of an
                    // age made closes rung 3 for that age (rule (b), phase 1).
                    // Phase 2: a pack body taken after a reason (b) decision clears that age's stand-in state for
                    // the run, with its one line.
                    std::optional<bool> cleared;
                    {
                        std::lock_guard lock(tunic_mutex_);
                        if (CoopStandIn::IsStandIn(slot.actor_name)) {
                            auto& a = standin_age_[CoopStandIn::IsAdult(slot.actor_name)];
                            a.refused = a.timeouts = 0;
                            standin_made_.store(true, std::memory_order_relaxed);  // (the chat's line: StandInNotice)
                        }
                        for (const bool adult : {false, true}) {
                            if (CoopStandIn::IsPackBodyOf(slot.actor_name, adult) && standin_age_[adult].Taken()) {
                                cleared = adult;
                            }
                        }
                    }
                    if (cleared) {
                        Say("P" + std::to_string(slot.number) + ": " + CoopStandIn::PlainFor(*cleared) +
                            " made: the pack works (" + slot.actor_name + "; the " +
                            CoopStandIn::ActorFor(*cleared) + " decision is cleared for this run)");
                    }
                }
            } else if (const bool made = slot.taken != 0 && slot.actor == slot.taken && have_state && !Gone(state);
                       made && (now_ms - slot.since_ms <= kMadeWaitMs ||
                                (stall_guard_ && frames_ - slot.since_frame < kMadeWaitFrames))) {
                // Row 724 (auto-dc59fa3e): the game made this actor (taken) but has not run it yet (state below 4: not
                // started; 5: suspended for a reason of the game's). A phase of the game that holds new actors while
                // our frames go on (an event, the age change, the title menu) did this to four different actors at
                // once; deleting it and making it again only made another held one. Kept and waited for: it turns
                // present by itself (live). Never a failed create, so never counted (kNativeTimeouts, carry, tunic).
                if (!slot.made_wait_said && now_ms - slot.since_ms > kCreateTimeoutMs) {
                    slot.made_wait_said = true;
                    Say("P" + std::to_string(slot.number) + " " + slot.actor_name + " made (actor " + Hex(slot.actor) +
                        ", state " + std::to_string(state) + ") but not run by the game after " +
                        std::to_string(kCreateTimeoutMs) + " ms: kept and waited for (not a failed create)");
                }
            } else if (now_ms - slot.since_ms > kCreateTimeoutMs &&
                       (!stall_guard_ || frames_ - slot.since_frame >= kCreateTimeoutFrames)) {
                // Row 724: a create that gave no actor counts toward a give-up, and so does one the game made and
                // held (alive, not run) the whole kMadeWaitMs (round 2: a pack actor the game never runs must still
                // fall back, never an unseen player for the session). One the game made and then deleted again (a
                // load before it ran) is made again, never counted.
                const bool held_out = slot.taken != 0 && slot.actor == slot.taken && have_state && !Gone(state);
                const bool counts = slot.taken == 0 || held_out;
                const std::uint64_t wait_ms = FailedCreate(slot);
                Say("P" + std::to_string(slot.number) + " " + slot.actor_name +
                    " not spawned after " + std::to_string(now_ms - slot.since_ms) + " ms (actor " +
                    Hex(slot.actor) + ", state " + (have_state ? std::to_string(state) : "-") +
                    "); trying again in " + std::to_string(wait_ms / 1000) + " s" +
                    (slot.fails_in_row > 1 ? " (" + std::to_string(slot.fails_in_row) + " in a row)" : std::string()));
                // rc6 smoke (A: the main thread held its core 10.5 s at the warp, every create timed out, the plain
                // puppet's too): one slow load must not cost the session its real Players (the retry 5 s later
                // spawns). Only kNativeTimeouts timeouts in a row of the same player's real Player are the fallback.
                // Row 724: this real Player made for this player this session proves it (NativeProven, per actor:
                // Link's, or that one character's): its later timeouts (slow phases) never end it for the session; the
                // retry every 5 s goes on. A character the game never makes still falls back to its puppet.
                if (counts && slot.native && RemoteNative(slot) && !NativeProven(slot) &&
                    ++native_timeouts_[slot.number] == kNativeTimeouts) {
                    NativeFails(slot, (held_out ? "was made but not run by the game in " : "was not made in ") +
                                          std::to_string(now_ms - slot.since_ms) + " ms, " +
                                          std::to_string(kNativeTimeouts) + "x");
                }
                // Twice for the same actor, and only while no tunic puppet has
                // spawned yet: slow loads in a heavy scene must not cost a
                // working pack its colours.
                // fix-character-puppet-refused-0152: another tunic puppet's spawn says nothing about a character's or
                // a custom model's own actor: twice for the same player is its failure, proven or not.
                if (IsOwnLookPuppet(slot.actor_name)) {
                    if (counts && ++own_look_timeouts_[{slot.actor_name, slot.number}] >= kOwnLookTimeouts) {
                        OwnLookFails(slot, "not made " + std::to_string(kOwnLookTimeouts) + " times in a row");
                    }
                } else if (counts && IsTunicActor(slot.actor_name) && !tunic_proven_ &&
                    ++tunic_timeouts_[slot.actor_name] == 2) {
                    TunicFails(slot.actor_name, "not made twice: the puppet pack has no tunic "
                                                "colours (an older pack? run make-puppet-pack again)");
                }
                if (counts && CoopStandIn::IsStandIn(slot.actor_name)) {
                    StandInFailed(slot, true);  // design-no-pack-visible-players-0143 rung 4 (kStandInTimeouts)
                }
                // design-no-pack-visible-players-0143 rule (b): the chain's last puppet name timed out (counted as today).
                if (const auto age = CoopStandIn::LastNameAge(slot.actor_name, true); counts && age) {
                    std::lock_guard lock(tunic_mutex_);
                    standin_age_[*age ? 1 : 0].LastTimedOut();
                }
                if (counts && IsCarryActor(slot.actor_name) && ++carry_timeouts_[slot.actor_name] == kCarryTimeouts) {
                    CarryFails(slot.actor_name, "P" + std::to_string(slot.number),
                               "not made " + std::to_string(kCarryTimeouts) + "x");
                }
                // Its actor may still be loading: made later, it would be a
                // second puppet of this player beside the next one. Deleted.
                if (slot.taken != 0) {
                    Abandon(slot, guest, now_ms, "its create timed out");
                } else if (slot.handle != 0) {
                    // Not taken: the game may still make it. Watched (LateStep): kept or deleted when it lands.
                    if (slot.late.size() + 1 >= block::kHandleCount) {
                        Say("P" + std::to_string(slot.number) + ": late request in handle slot " +
                            Hex(slot.late.front().handle) + " no longer watched (" +
                            std::to_string(block::kHandleCount) + " handle slots)");
                        LateUnwatched(slot.late.front());
                        slot.late.erase(slot.late.begin());
                    }
                    WatchLate(slot, now_ms);
                    Say("P" + std::to_string(slot.number) + ": request " + Hex(slot.request) + " in handle slot " +
                        Hex(slot.handle) + " timed out before it gave an actor (" +
                        std::to_string(frames_ - slot.since_frame) +
                        " game frames): watched, kept or deleted if it still lands");
                    slot.handle = 0;
                    slot.request = 0;
                }
                slot.phase = Phase::idle;
                slot.retry_ms = now_ms + wait_ms;
                slot.take = slot.drop = false;
            }
            break;
        case Phase::live:
            if (!slot.model_checked && have_state && state == addr::kStatePresent &&
                now_ms - slot.since_ms >= kTunicModelCheckMs) {
                // A tunic puppet is the player's model under another project
                // name (tools/puppet_pack/tunic.py): if the engine did not load
                // it, the actor stands without a Player_ model. Plain then.
                slot.model_checked = true;
                // The name comes through the skeleton path (checked on the child),
                // the model object through +0x260 (seen on the adult too): only
                // neither, or a name other than Player_, counts as a failure.
                const auto model = CoopPose::ModelNameOf(guest, slot.actor);
                const std::uint64_t object = CoopColors::ModelOf(guest, slot.actor);
                if (model ? model->rfind("Player_", 0) == 0 : object != 0) {
                    tunic_proven_ = true;
                    Say("P" + std::to_string(slot.number) + " " + slot.actor_name + ": model " +
                        (model ? *model : "object " + Hex(object) + " (name not read)"));
                } else {
                    TunicFails(slot.actor_name, "spawned with " +
                                                    (model ? "model " + *model : std::string("no model")));
                }
            }
            if (!have_state || Gone(state)) {
                Say("P" + std::to_string(slot.number) + " gone (" +
                    (have_state ? "state " + std::to_string(state) : std::string("no actor")) +
                    ")");
                // native-veto: its table is no copy's from this step (the game may reuse the address at once).
                CoopNativeGuard::Clear(slot.number);
                slot.phase = Phase::idle;
                slot.actor = 0;
                slot.ocarina_hand = {};  // its bind block is freed with it
                slot.taken = 0;
                slot.lost_ms = now_ms;  // a load deletes it before the camera goes
            } else if (slot.native) {
                // A real Player (coop_native_player.h): the game runs it; nothing of
                // ours is written into it, it is only watched.
                // pickup-invis-fable (owner rc0130-cand 3d547c248: "Player goes invisible for a second when they pick
                // something up on others screens"; game-out-B 18968 on): the game stopped running P1's real Player
                // (pad reads 'for copies' stay 18683 from 19015 to the end; no park, show or probe line of it again)
                // while this slot stayed live, so every later pick-up hid their donor for a real Player that nothing
                // showed. A real Player whose state is not 'present' is not the body shown (NativeReady): their
                // donor stands in, it is not drawn, and it lifts nothing, until the game runs it again.
                // pickup-invis-fable-2/-3 (owner rc0130-cand cd044db67, game-out-A 12129/12166/12200: "state 5, shown,
                // request word 0x200000, suspend reasons 0, its Lifter state 3 held id 0x298", each a few lines after
                // 'P2's Lifter takes object' and each followed by 'is run by the game again'): the game suspends a
                // real Player for a frame or two while its Lifter holds a thing and wakes it itself. Treating that
                // frame as 'not run' took the thing out of its hands again (native_live_frames 0 -> let-go), so the
                // carry never held: take, let go, take ... The WHOLE reaction waits (carry-design-a):
                // - state 5 with no reason left and the game's own wake request pending (addr::kRequestWake, what
                //   main+0x1a66f0 asks for such an actor; all three samples): on its way back, left as it is and not
                //   counted. Bounded by kNativeWakeFrames (ours) so a wake the game never serves ends in the stand-in.
                // - state 5 with a reason still set (or its request word not read): left as it is for fewer than
                //   kNativeSuspendFrames frames in a row (ours, an upper bound only).
                // - any other state (6: another request, main+0x1a6c90): the reaction at once, as before.
                // Who sets the reason is NOT known: the first suspended frame's words go to the log (NativeOffWords).
                bool off_long = false;
                if (state != addr::kStatePresent) {
                    std::uint32_t request = 0;
                    const bool have_request = ReadValue(guest, slot.actor + addr::kActorRequest, request);
                    const bool waking = NativeWaking(state, have_request, request);
                    if (slot.native_off_all == 0) slot.native_off_first = NativeOffWords(slot, guest, state);
                    ++slot.native_off_all;
                    if (!waking) ++slot.native_off_frames;
                    // (rca-review-fable: once their donor stands in it stays so until the game runs it again; a
                    // change to state 5 with low counts is not 'run again'.)
                    off_long = slot.native_asleep ||
                               NativeOffLong(state, slot.native_off_frames, slot.native_off_all);
                }
                if (off_long) {
                    if (!slot.native_asleep) {
                        slot.native_asleep = true;
                        Say("P" + std::to_string(slot.number) + " real Player is not run by the game (" +
                            NativeOffWords(slot, guest, state) + (slot.native_parked ? ", parked" : ", shown") +
                            "; frame " + std::to_string(slot.native_off_all) + " of it, on its first: " +
                            slot.native_off_first + "): their donor stands in until it runs again");
                    }
                    slot.native_live_frames = 0;  // (CarrierReady: its Lifter takes nothing)
                    slot.native_keep_ms = 0;
                    slot.native_far_ms = 0.0;
                    NativeHide(slot, guest);
                } else if (slot.native_asleep) {
                    // Run again: their donor drew this frame (NativeReady at the frame's start), so it settles first
                    // (not drawn this frame, as a real Player just put back: row 381).
                    slot.native_asleep = false;
                    slot.native_settling = true;
                    slot.native_settle_frames = 0;
                    Say("P" + std::to_string(slot.number) + " real Player is run by the game again (state " +
                        std::to_string(state) + ")");
                } else if (state == addr::kStatePresent && slot.native_off_all != 0) {
                    if (++slot.native_short_said <= 16 || slot.native_short_said % 200 == 0) {
                        Say("P" + std::to_string(slot.number) + " real Player was suspended by the game for " +
                            std::to_string(slot.native_off_all) + " frame(s) and runs again: left as it was (on its " +
                            "first suspended frame: " + slot.native_off_first + "; " +
                            std::to_string(slot.native_short_said) + " so far)");
                    }
                }
                if (state == addr::kStatePresent) slot.native_off_frames = slot.native_off_all = 0;
                if (state == addr::kStatePresent) {
                    const auto read = [&guest](std::uint64_t a, void* out, std::size_t size) {
                        return guest.Read(a, out, size);
                    };
                    const std::uint64_t local_link = CoopPose::FindPlayer(guest, input_.main_base);
                    if (auto line = slot.probe.Step(read, input_.main_base, slot.actor, local_link, now_ms,
                                                     slot.native_parked || slot.horse_ride.Bound())) {  // (B5)
                        Say("P" + std::to_string(slot.number) + " " + *line);
                    }
                    // rc4 tour: a shown, dressed real Player IS their shown copy (LiveMask: the fairy, the name
                    // tag, the boxes), as a drawn puppet or donor is below; parked, their donor sets it instead.
                    // (LiveSeenActor stays the perception puppet's only: SeenPuppetActor is never a real Player.)
                    // Row 521 (design-fix-521 1d): only our Link sets the game's current dungeon room (the HUD
                    // minimap's floor, the room's light and room queries): clear the room write of a local seat's
                    // Link whose table the guard accepted (never our Link's: SetSeat refuses it). A remote copy's
                    // tracker comes from its pack with IsSetDungeonRoomID false (native_copy.py VOLUME_STATS_OFF,
                    // design-copy-pack-guards-0142 phase 2): no per-pass clear for copies.
                    const auto clear_sets_room = [&](std::uint64_t table, std::uint64_t local_table) {
                        const auto write = [&guest](std::uint64_t a, const void* in, std::size_t size) {
                            return guest.Write(a, in, size);
                        };
                        if (!CoopNativeGuard::ClearSetsRoom(read, write, table, local_table)) return;
                        static int s_room_said = 0;  // first 4 a run, then silent
                        if (s_room_said < 4 && log_) {
                            ++s_room_said;
                            log_("coop: map: P" + std::to_string(slot.number) + "'s Player " + Hex(slot.actor) +
                                " no longer sets the game's dungeon room (only our Link does)");
                        }
                    };
                    const auto native_live = [&] {
                        if (input_.scene == slot.scene && slot.number < 32) live |= 1u << slot.number;
                    };
                    // Row 11 G1 (coop_native_guard.h): a remote copy's component table, so the game's contact
                    // and step-switch queries (Hookshot patch 0053) never take it for the player. A local
                    // co-op player's copy plays at this PC: not listed.
                    if (RemoteNative(slot)) {
                        // design-fix-coop-sfx-dropout phase 1: its sound user, for the sound count line's
                        // "copies' own" (CoopLinkSound::OnEmit); dropped once not listed for kCopyUserStaleMs.
                        CoopLinkSound::NoteCopyUser(slot.number, CoopPuppetSound::SoundUser(guest, slot.actor),
                                                    now_ms);
                        // fix-throw-boom-sound-0144: parked or shown, its own AS never plays the boom key.
                        CoopLinkSound::NoteBodyUser(CoopPuppetSound::SoundUser(guest, slot.actor), now_ms);
                        std::uint64_t table = 0;
                        std::uint64_t local_table = 0;
                        ReadValue(guest, slot.actor + addr::kActorParts, table);
                        if (local_link != 0) ReadValue(guest, local_link + addr::kActorParts, local_table);
                        // Row 353: and its starter key, so the game's event manager never takes an event the copy
                        // asks for (hos_coop_wrap HOS_COOP_WRAP_EVENT_REQUEST, coop_native_guard.h RequestStarter).
                        // review-c123-29: never with a key equal to our Link's or another copy's (our own events
                        // would be refused); not listed while our Link's key cannot be read.
                        std::uint64_t unit = 0, local_unit = 0;
                        std::uint32_t id = 0, local_id = 0;
                        auto starter = CoopNativeGuard::Starter::none;
                        const bool listed = CoopNativeGuard::Set(slot.number, table, local_table);
                        if (listed && local_link != 0 &&
                            ReadValue(guest, slot.actor + CoopNativeGuard::kActorUnit, unit) &&
                            ReadValue(guest, slot.actor + CoopNativeGuard::kActorId, id) &&
                            ReadValue(guest, local_link + CoopNativeGuard::kActorUnit, local_unit) &&
                            ReadValue(guest, local_link + CoopNativeGuard::kActorId, local_id)) {
                            starter = CoopNativeGuard::SetStarter(slot.number, unit, id, local_unit, local_id);
                        } else {
                            CoopNativeGuard::SetStarter(slot.number, 0, 0);
                        }
                        // Row 548: and its BSA, so its own PreAbyss (the void-out reaction) is answered as taken on
                        // the action-verb wrap: a copy never judges its own fall. Not listed while our Link's BSA
                        // cannot be read (never our Link's own).
                        static_assert(CoopNativeGuard::kTableBsa == CoopBossNative::addr::kComponentBsa);
                        std::uint64_t bsa = 0, local_bsa = 0;
                        if (!(listed && local_table != 0 &&
                              ReadValue(guest, table + CoopNativeGuard::kTableBsa, bsa) &&
                              ReadValue(guest, local_table + CoopNativeGuard::kTableBsa, local_bsa) &&
                              CoopNativeGuard::SetBsa(slot.number, bsa, local_bsa))) {
                            CoopNativeGuard::SetBsa(slot.number, 0, 0);
                        }
                        // fix-parked-copy-preabyss-0144: its park and height for the guard's own-verb lines (the
                        // PreAbyss / PreDie / seated Fall lines say "parked yes|no, y ..."); last frame's park.
                        if (listed) {
                            Vec3 copy_at{};
                            const Target* place = Wanted(slot.number);
                            const float nan = std::numeric_limits<float>::quiet_NaN();
                            CoopNativeGuard::SetPlace(
                                slot.number, slot.native_parked,
                                ReadValue(guest, slot.actor + addr::kActorPosition, copy_at) ? copy_at[1] : nan,
                                place != nullptr ? place->position[1] : nan);
                            // fix-morpha-stuck-0153: out of the water in its player's own game (CopyLeavesSwim).
                            CoopNativeGuard::SetDry(slot.number,
                                                    place != nullptr && place->as_vars && place->as_vars->move &&
                                                        !CoopBossAim::InWaterBits(place->as_vars->move->bits));
                        }
                        static std::uint32_t s_key_said = 0;  // bit n: player n's line logged (once a session)
                        const std::uint32_t bit = slot.number < 32 ? 1u << slot.number : 0u;
                        if ((starter == CoopNativeGuard::Starter::ours ||
                             starter == CoopNativeGuard::Starter::shared) &&
                            (s_key_said & bit) == 0) {
                            s_key_said |= bit;
                            Say("P" + std::to_string(slot.number) + " copy's starter key " +
                                (starter == CoopNativeGuard::Starter::ours ? "equals our Link's"
                                                                           : "equals another copy's") +
                                ": not listed (its events are not refused)");
                        }
                    } else if (slot.native && CoopNativeGuard::IsSeatNumber(slot.number)) {
                        // Row 509 (patch 0078): a local co-op seat's Link (the game's own Player_<Age>) never
                        // writes the game's PlayerStatus.CurrentPos (the boss room's "Cannot exit right now." check).
                        // Not a copy (0053's list): its own switches and events are real. Never our Link's table;
                        // not listed while that cannot be read. Cleared with the slot (Clear: gone, deleted, freed).
                        std::uint64_t table = 0;
                        std::uint64_t local_table = 0;
                        if (local_link != 0 && ReadValue(guest, local_link + addr::kActorParts, local_table) &&
                            local_table != 0 && ReadValue(guest, slot.actor + addr::kActorParts, table)) {
                            if (CoopNativeGuard::SetSeat(slot.number, table, local_table)) {
                                clear_sets_room(table, local_table);  // row 521
                                // Row 521 seat case (patch-v4 0030): the seat Link's bodies, which the game's
                                // player-only map/room/save areas skip (only our Link enters them). Every pass: a
                                // re-made Link has new bodies.
                                const auto bodies = CoopNativeGuard::SeatBodies(read, table);
                                const std::size_t listed = CoopNativeGuard::SetSeatBodies(slot.number, bodies);
                                static int s_bodies_said = 0;  // first 4 a run
                                if (s_bodies_said < 4 && log_) {
                                    ++s_bodies_said;
                                    log_("coop: area: P" + std::to_string(slot.number) + "'s Link " +
                                         Hex(slot.actor) + ": " + std::to_string(listed) + " of " +
                                         std::to_string(bodies.size()) +
                                         " bodies listed (the map, room and save areas see only our Link)");
                                }
                            }
                        } else {
                            CoopNativeGuard::Clear(slot.number);
                        }
                    } else {
                        CoopNativeGuard::Clear(slot.number);
                    }
                    // Row 11: the checks that end the session's real Players (every copy plain again). Not a
                    // local co-op player's (its own pad, its own place: coop_local_game.h).
                    if (!RemoteNative(slot)) {
                    } else if (!slot.probe.Failed().empty()) {
                        NativeFails(slot, slot.probe.Failed());
                    } else if (slot.vtable != input_.main_base + addr::kActorVtable) {
                        NativeFails(slot, "is not of the actor class the game's setter is known for");
                    } else if (slot.horse_ride.Bound() && !slot.horse_gave_up) {
                        // design-epona-p4-fail-0144 P3: the game's ride has it (mounting, riding, getting off).
                        if (slot.horse_mounted) native_live();
                        HorseSeatFrame(slot, guest);
                    } else if (const Target* t = Wanted(slot.number);
                               t != nullptr && (NativeParked(*t) || ThrowClear(slot, guest)) && !ParkWaits(slot, *t)) {
                        // (throw-up-fable-2: or it threw our Link and the throw is not over: ThrowClear)
                        // Row 11 animations: parked out of sight above their place while their donor stands in
                        // (no input: CoopPlayerInput::Wraps::SetParked), put back there by the setter only when
                        // it has moved off it (once a park, then as rarely as a stray). Row 353: above, not under
                        // (kNativeParkLift): under the scene its own fall-out code asked for the void-out scene.
                        // design-boss-target-all-0151 T1 (FIGHT KEEP): in a boss fight it stays at their place, hidden
                        // (draw off, no input, not a lock-on target, gravity 0 as any park), so a boss aims at a body
                        // where the player is; never while it clears a throw (the throw's own park, below).
                        bool fight_keep = t->fight_keep && !slot.throw_clear;
                        Vec3 parked = t->position;
                        if (const auto ground = HorseGroundSpot(slot, guest)) {
                            parked = *ground;  // fix-epona-seat-ride-command-0144: on the ground beside the horse
                            fight_keep = false;
                        } else if (!HorseSeatWaits(slot)) {
                            parked = ParkSpot(t->position, fight_keep, kNativeParkLift);
                        } else {
                            fight_keep = false;
                        }
                        // (review B1: a keep the put did not give is no candidate: FightCandidatePlace)
                        if (slot.number >= 1 && slot.number < 32) NoteFightKeepPut(slot.number, t->fight_keep && !fight_keep);
                        Vec3 at{};
                        if (!slot.native_parked || !ReadValue(guest, slot.actor + addr::kActorPosition, at) ||
                            CoopNativePlayer::Distance(at, parked) > kNativeFarM) {
                            // sync-lag-0131-2 (row 380): their walking moves the park spot (above their place)
                            // every frame; that is followed, not a drift. Only a move off the spot the park last
                            // put it on is one (rc1 A: 68,357 'gravity scale 0 (parked)' lines, a gravity call and a
                            // setter call nearly every frame of the 8 a frame has).
                            const bool drifted = slot.native_parked && slot.native_park_at &&
                                                 CoopNativePlayer::Distance(at, *slot.native_park_at) > kNativeFarM;
                            if (!slot.native_parked) {
                                // design-native-copies-default-0144 P1 (N3): how far the live body was from where
                                // their donor now stands in (the swap pop), for the Planner's 'native body' line.
                                Vec3 was{};
                                if (slot.number >= 1 && slot.number < 32 && slot.native_live_frames > 0 &&
                                    ReadValue(guest, slot.actor + addr::kActorPosition, was)) {
                                    const auto mm = static_cast<std::uint32_t>(
                                        std::min(CoopNativePlayer::Distance(was, t->position), 1.0e6f) * 1000.0f);
                                    auto& gap = g_native_swap_gap_mm[slot.number];
                                    std::uint32_t seen = gap.load(std::memory_order_relaxed);
                                    while (mm > seen && !gap.compare_exchange_weak(seen, mm, std::memory_order_relaxed)) {
                                    }
                                }
                                Say("P" + std::to_string(slot.number) + " real Player parked (" +
                                    ParkReasonText(slot.throw_clear, t->why, t->park_why) + ")");
                                slot.native_drift_said = false;
                            } else if (drifted) {
                                // review-c123-27 nit: moved although parked (the game may have set its own scale
                                // again): gravity 0 is given again with this re-pose (NativeGravity; one call a drift).
                                slot.native_gravity = Slot::kGravityUnknown;
                            }
                            if (drifted && !slot.native_drift_said) {
                                // (gravity scale 0 should keep it still: a drift is logged once a park)
                                Say("P" + std::to_string(slot.number) + " parked real Player moved off its spot to " +
                                    VecText(at) + ": put back");
                                slot.native_drift_said = true;
                            }
                            Pose(slot, guest, parked, &t->rotation, now_ms);
                            if (!slot.native_parked || drifted) slot.native_still_owed = true;  // (A2: NativeStill)
                            slot.native_park_at = parked;
                            slot.body_move = true;
                        }
                        slot.native_parked = true;
                        if (fight_keep && slot.number >= 1 && slot.number < 32) {
                            // T1 check N1: how far it stands from its put spot (pushed by its donor or our Link).
                            Vec3 kept{};
                            if (ReadValue(guest, slot.actor + addr::kActorPosition, kept)) {
                                NoteFightKeepOff(slot.number, CoopNativePlayer::Distance(kept, parked));
                            }
                        }
                        // fix-boom-sound-again-0144: up there it is in the game's fall; its landing once put back
                        // (Falling_Wind, FallDamage: the boom) is answered in the emit wrap (CoopLinkSound).
                        CoopLinkSound::NoteParkFall(CoopPuppetSound::SoundUser(guest, slot.actor), now_ms);
                        slot.native_live_frames = 0;
                        slot.native_far = 0;
                        slot.native_keep_ms = 0;  // row 405: no nudge from the frame before the swap
                        slot.native_far_ms = 0.0;
                        slot.native_air = false;  // JUMP: parked, its gravity is the park's
                        // Row 381: up there it is in the game's fall; once back it settles first (NativeSettle).
                        slot.native_settling = true;
                        slot.native_settle_frames = 0;
                        NativeHide(slot, guest);  // row 353: not drawn up there (no speck, no shadow)
                    } else if (t != nullptr && slot.native_parked) {
                        NoteFightKeepPut(slot.number, false);  // (T1: a throw's or horse's park is over)
                        // Back: on their place at once (a show, not a stray), its input and gravity live again,
                        // but still not drawn (their donor drew this frame: NativeShown, settling since the park).
                        // Row 381: it comes out of the game's fall, so it lands; its landing (a roll with the stick
                        // held) is its own, not their player's. Drawn once its own command stands or moves
                        // (NativeSettle, below on the next frames); not read: drawn on the next frame, as before.
                        native_live();
                        Say("P" + std::to_string(slot.number) + " real Player back on their place");
                        Pose(slot, guest, t->position, &t->rotation, now_ms);
                        // fix-boom-sound-again-0144: its landing from the park's fall is not their player's.
                        CoopLinkSound::NoteParkFall(CoopPuppetSound::SoundUser(guest, slot.actor), now_ms);
                        slot.body_move = true;
                        slot.native_parked = false;
                        slot.native_live_frames = 0;
                        slot.native_park_at.reset();
                        slot.native_far = 0;
                        slot.native_keep_ms = 0;  // row 405: no nudge from the frame before the swap
                        slot.native_far_ms = 0.0;
                        NativeSettle(slot.native_settling, slot.native_settle_frames,
                                     LiveOwn(slot, OwnCommand(guest, slot.actor)));  // (U1: a live use is shown)
                    } else if (t != nullptr) {
                        NoteFightKeepPut(slot.number, false);  // (T1: shown live, never 'parked away')
                        // warp-while-carried: no park asked any more: what it holds is kept (HoldKept).
                        if (!NativeParked(*t)) slot.park_step = CoopLiftPlayer::third_hold::ParkStep::park;
                        // Its input is its player's, its place is put back when it strays (a lost frame, a
                        // different floor): with the game's own setter, as a copy with a body.
                        native_live();
                        if (slot.native_live_frames < kCarrierReadyFrames) ++slot.native_live_frames;
                        Vec3 at{};
                        if (ReadValue(guest, slot.actor + addr::kActorPosition, at)) {
                            NativeKeep(slot, guest, at, *t, now_ms);
                        } else {
                            slot.native_keep_ms = 0;
                            slot.native_far_ms = 0.0;
                        }
                        // Row 381: drawn as this frame's donor was decided at the frame's start (NativeShown: settling
                        // or not), so the swap has no frame with both or neither; then its settle for the next frame.
                        if (slot.native_settling || NativeParked(*t)) {  // (or its park waits: its donor stands in)
                            NativeHide(slot, guest);
                        } else if (slot.native_hidden) {
                            NativeUnhide(slot, guest);  // row 353: drawn again (only what we hid)
                            Say("P" + std::to_string(slot.number) + " real Player shown");
                        }
                        const bool was_settling = slot.native_settling;
                        const auto own = OwnCommand(guest, slot.actor);
                        // carry-hold-rc13 (review carry-rca-rc13): in a carry its own commands are the carry's
                        // (CarrierPoseCall's 'LiftReady' ..., not move commands): the real Player that holds stays
                        // shown, never hidden for its donor as a settle.
                        if (slot.third_carried != 0 || slot.object_actor != 0) {  // (rows 435/436: or a thing)
                            slot.native_settling = false;
                            slot.native_settle_frames = 0;
                        } else if (NativeSettle(slot.native_settling, slot.native_settle_frames, LiveOwn(slot, own)) &&
                                   !was_settling &&
                            own && std::find(slot.native_own_said.begin(), slot.native_own_said.end(), *own) ==
                                       slot.native_own_said.end()) {
                            slot.native_own_said.push_back(*own);  // (once a command: a staircase has many steps)
                            Say("P" + std::to_string(slot.number) + " real Player plays '" + *own +
                                "' by itself (not their command): their donor stands in until it stands or moves");
                        }
                    }
                    // rc17 (native-pvp-0130, review-c123-34): LivePvpActor is the body that is SHOWN. The real
                    // Player's PvP twin only while it is shown; while it is parked its _Pvp donor stands in (below).
                    // Parked, it is that player's other _Pvp body (LivePvpParkedActor: its Life kept held for the swap back).
                    if (const Target* t = Wanted(slot.number); t != nullptr && RemoteNative(slot) &&
                        slot.probe.Failed().empty() && slot.number < pvp_actors.size() &&
                        CoopPvpNative::IsPvpActor(slot.actor_name)) {
                        if (NativeShown(*t)) {
                            pvp_actors[slot.number] = slot.actor;
                            pvp_aim[slot.number] = slot.actor;  // row 382: drawn here, a target
                            aim_kind[slot.number] = CoopStatus::Body::twin;
                        } else {
                            pvp_parked[slot.number] = slot.actor;
                            park_body(slot.number, slot.actor);
                        }
                    }
                }
            } else if (const Target* t = Wanted(slot.number);
                       t != nullptr && state == addr::kStatePresent &&
                       (t->actor == slot.actor_name || KindSwapping(slot)) && input_.scene == slot.scene) {
                // Row 445: a copy whose PvP mode swap is under way is still its player's shown copy: drawn and
                // following them until the spare is swapped in. Only the mode it no longer has is not given out:
                // a downed player's old _Pvp copy is no target or hitter for those frames.
                const bool kind_left = t->actor != slot.actor_name && !CoopPvpNative::IsPvpActor(t->actor);
                // fix-navi-puppet-frozen-0144: run by the game again after a stop (below): drawn at their place from
                // this frame (NativeUnhide below, then DrawAt; its smoother was kept on their place meanwhile).
                if (slot.native_off_all != 0) {
                    if (slot.native_hidden) {
                        Say("P" + std::to_string(slot.number) + " " + slot.actor_name +
                            " is run by the game again after " + std::to_string(slot.native_off_all) +
                            " frame(s) not run: drawn at their place");
                    }
                    slot.native_off_frames = slot.native_off_all = 0;
                }
                if (const Show seen = t->show; seen != slot.seen) {
                    if (slot.seen == Show::hide) {
                        slot.meter_skip = true;  // issue 194: it was parked, not drawn
                    }
                    if (seen == Show::hide) slot.release_left.Reset();  // carry-smooth-0121: parked: no throw left
                    Say("P" + std::to_string(slot.number) + " " + ShowText(slot.seen) + " -> " + ShowText(seen) +
                        (*t->why ? std::string(" (") + t->why + ")" : std::string()));
                    slot.seen = seen;
                }
                slot.shown = t->show;
                // design-no-pack-visible-players-0143: the game's PouchPlayer_<Age> standing in for a player with no pack
                // body here: its place, turn and hide park only (StandInFrame); no cloth, tint, PvP or sight lists,
                // Ocarina hand or seen lines.
                if (CoopStandIn::IsStandIn(slot.actor_name)) {
                    StandInFrame(slot, guest, *t, now_ms);
                    if (TargetDrawn(*t) && PlayerOf(slot.number) < 32) live |= 1u << PlayerOf(slot.number);
                    break;
                }
                // Row 11 animations: a drawn stand-in (a donor) is its player's shown copy.
                const std::uint8_t owner = PlayerOf(slot.number);
                if (slot.native_hidden) {
                    NativeUnhide(slot, guest);
                }
                ClothRun(slot, guest);  // row 375: every live copy, parked donors too (shown on their next move)
                if (TargetDrawn(*t) && owner < 32) {
                    live |= 1u << owner;
                }
                if (TargetDrawn(*t) && owner < seen_actors.size() &&
                    SeenPuppetActor(slot.actor_name, perceived_.load())) {
                    seen_actors[owner] = slot.actor;  // row 177: LiveSeenActor
                }
                if (CoopPvpNative::IsPvpActor(slot.actor_name) && !kind_left) {
                    // phase 4: LivePvpActor (a puppet: shown or held, any show). rc17 (native-pvp-0130, review-c123-34):
                    // a look donor counts for its player only while it is drawn (it stands in for the parked real
                    // Player); a parked donor is never hit, so the shown twin (above) keeps it.
                    // Row 433 (rc13): a lift's fresh spare and the lifted copy before its delete are numbered
                    // kFreshBase + the copy's number (row 408), which PlayerOf leaves as is (>= the players): they
                    // were in no list, so the game's lock-on kept them as targets while parked 500 m under (the
                    // camera framing that far away). Theirs is the copy's player; always hidden, so parked bodies.
                    const std::uint8_t pvp_owner =
                        slot.number >= kFreshBase ? PlayerOf(static_cast<std::uint8_t>(slot.number - kFreshBase)) : owner;
                    const bool donor = pvp_owner != slot.number;
                    if (pvp_owner < pvp_actors.size()) {
                        // Row 433: a spare (row 408) and the lifted copy before its delete (row 423) are parked
                        // bodies too, beside the parked twin or donor: each one goes in the list (park_body).
                        if (!donor || t->show != Show::hide) {
                            pvp_actors[pvp_owner] = slot.actor;
                        } else {
                            if (slot.number < kFreshBase) pvp_parked[pvp_owner] = slot.actor;  // (as before row 433)
                            park_body(pvp_owner, slot.actor);
                        }
                        // Row 382: a target only while drawn at its place; parked under the floor for a hide (a
                        // donor standing by, or the plain puppet of a player in their cutscene) it is none.
                        // Row 312 (lift-drop-0131): never switch it off while a Lifter holds it. The game's pick-up
                        // keeps the copy through this attention sender: switched off at the lift start (0ffdccead,
                        // reverted) the pick-up fell from main 42/sub 43 to 40/0 a few frames in (owner-final3 B 72055-72071).
                        // design-form-damage D3 step 1: a formed player's hidden body is no target; their Foe is
                        // (SetFormFoes, at the end of the calc).
                        if (t->show != Show::hide) {
                            pvp_aim[pvp_owner] = slot.actor;
                            aim_kind[pvp_owner] = donor ? CoopStatus::Body::donor : CoopStatus::Body::puppet;
                        }
                    }
                }
                // Issue 194 (coop_snap.h): a held puppet (their cutscene) follows their
                // place with its frame frozen, so it is not left behind and does not jump
                // when the cutscene ends; any jump is eased, a snap is logged.
                if (t->color && tint_ > 0.0f) {
                    Tint(slot, guest, *t->color);  // LICHII_COOP_PUPPET_TINT only
                }
                if (t->show == Show::show || t->show == Show::hold) {
                    DrawAt(slot, guest, *t, now_ms);
                    if (ClothProbeOn() && ++slot.cloth_frames >= kClothProbeFrames) {
                        slot.cloth_frames = 0;
                        const std::string who = "P" + std::to_string(slot.number);
                        ClothProbe(guest, slot.actor, who);
                        if (const std::uint64_t player = CoopPose::FindPlayer(guest, input_.main_base)) {
                            ClothProbe(guest, player, who + " our own Link's");  // the game's own cloth, beside it
                        }
                    }
                } else if (t->show == Show::hide &&
                           LetGoFirst(slot, guest,
                                      g_game_holds.load(std::memory_order_relaxed) == PlayerOf(slot.number) ||
                                          slot.lift_yield.Yielding(),
                                      "hidden")) {
                    // lift-model: our Link's Lifter holds it: parked only once the game let go (its own drop).
                } else if (t->show == Show::hide && ThirdLetGoFirst(slot, "hidden")) {
                    // lift-model-b step 2: a carrier's Lifter holds it: parked once it let go (ThirdHoldCall).
                } else if (t->show == Show::hide) {
                    slot.smooth.Set(SlidPlace(*t));  // out of sight: comes back where they are
                    slot.follow.Reset();
                    slot.meter.Reset();
                    Vec3 parked = t->position;
                    parked[1] -= kHideDrop;
                    Park(slot, guest, parked, now_ms);
                }
                // Issue 152: the Ocarina in hand while it plays one (coop_ocarina.h),
                // by their own command (free play is DemoOcarina: shown, not held,
                // coop/host/scene.hpp activity_of).
                const std::string their = t->anim ? t->anim->name : std::string();
                if (anim_ && their != slot.their_anim) {
                    Say("P" + std::to_string(slot.number) + " their command '" + their + "'");
                }
                const std::uint8_t seen_player = SeenPlayer(slot);
                if (seen_player != 0 && their != slot.their_anim && !their.empty() && t->show != Show::hide &&
                    seen_.First(CoopSeen::Key(seen_player, kSeenActivity, CoopSeen::Hash(their)))) {
                    Seen(CoopSeen::Activity(seen_player, their));  // once per command per player
                }
                slot.their_anim = their;
                const bool was_held = slot.ocarina_hand.Held();
                const auto read_word = [&guest](std::uint64_t a) -> std::optional<std::uint64_t> {
                    std::uint64_t w = 0;
                    return guest.Read(a, &w, 8) ? std::optional<std::uint64_t>(w) : std::nullopt;
                };
                const bool ocarina_plays =
                    t->show != Show::hide && CoopOcarina::HandBind::Playing(their.empty() ? slot.anim_name : their);
                const std::string hand = slot.ocarina_hand.Step(
                    read_word, [&guest](std::uint64_t a, std::uint64_t w) { return guest.Write(a, &w, 8); },
                    slot.actor, ocarina_plays);
                if (!hand.empty()) {
                    Say("P" + std::to_string(slot.number) + " " + hand + " ('" + their + "')");
                    slot.ocarina_look.Hand(hand);
                }
                // design-ocarina-songs-heard phase 3: once per Ocarina session, what the look rests on (reads only).
                if (slot.ocarina_look.Due(ocarina_plays, now_ms)) {
                    CoopOcarina::LookFacts f;
                    f.hand = slot.ocarina_look.HandText(slot.ocarina_hand.Held());
                    f.armor8 = CoopOcarina::ArmorLinkName(read_word, slot.actor, 8);
                    const auto commands = CoopOcarina::AsSlotCommands(read_word, slot.actor);
                    f.slot4 = commands.size() > 4 ? commands[4] : std::string();
                    f.slot5 = commands.size() > 5 ? commands[5] : std::string();
                    if (const auto table = CoopPose::BoneTableOf(guest, slot.actor)) {
                        const auto groups = CoopOcarina::GroupBones(table->names, table->parents);
                        f.named = true;
                        f.hand_total = groups.hand;
                        f.finger_total = groups.finger;
                        f.face_total = groups.face;
                        const std::uint64_t since =
                            now_ms - std::min<std::uint64_t>(now_ms, CoopOcarina::LookLine::kWindowMs);
                        // (a donor's slot number is kDonorBase + n: the poses it shows are player n's, PlayerOf)
                        const std::uint8_t heard_number = PlayerOf(slot.number);
                        for (const std::uint16_t b : CoopPose::BonesHeard(heard_number, table->skeleton, since)) {
                            ++f.bones;
                            const std::uint8_t k = b < groups.kind.size() ? groups.kind[b] : 0;
                            f.hand_chain += (k & CoopOcarina::kGroupHand) != 0;
                            f.finger += (k & CoopOcarina::kGroupFinger) != 0;
                            f.face += (k & CoopOcarina::kGroupFace) != 0;
                        }
                        // fix-ocarina-puppet-upside-down-0143: the bone the Ocarina hangs from, shown against heard,
                        // and the bind (BindText): which of the two the in-hand turn comes from.
                        const std::uint64_t bind = CoopOcarina::HandBind::Find(read_word, slot.actor);
                        if (const auto bone = CoopOcarina::BindBone(read_word, bind); bone && *bone < table->names.size()) {
                            f.hand_bone = CoopOcarina::HandBoneText(
                                              table->names[*bone], CoopPose::LocalRotation(guest, slot.actor, *bone),
                                              CoopPose::HeardRotation(heard_number, table->skeleton, *bone)) +
                                          ", " + CoopOcarina::BindText(read_word, bind);
                        }
                    }
                    Say(CoopOcarina::LookText(slot.number, f));
                }
                if (seen_player != 0 && !was_held && slot.ocarina_hand.Held()) {
                    Seen(CoopSeen::OcarinaHand(seen_player));
                } else if (seen_player != 0 && was_held && !slot.ocarina_hand.Held()) {
                    // Put away: the next play logs its notes again.
                    for (std::uint64_t note = 0; note < 32; ++note) {
                        seen_.Forget(CoopSeen::Key(seen_player, kSeenNote, note));
                    }
                }
            } else if (const Target* t = Wanted(slot.number);
                       t != nullptr && state != addr::kStatePresent && !CoopStandIn::IsStandIn(slot.actor_name)) {
                // fix-navi-puppet-frozen-0144 (owner 0.14.3 play 12-14, 5 players: "other players' Navi puppets are
                // sometimes frozen in the air"; squadala-run.log 45770-46241: P1's body copy no longer built, 'no copy
                // here (not live 15 s)', and P1's fairy at the same (-83.76, 120.36, 24.95) to the hundredth for
                // 50 s, 'show', with no show/hide line of hers though her follower hid her, then showed her by the
                // name tag: P1 went on elsewhere). A copy the game no longer runs (its actor state not 'present' and
                // not a delete's: the game's suspend, state 5, or another request) is skipped by the branch above, so
                // nothing of ours moved it, parked it or hid it: it stayed drawn where it was, a fairy hanging in the
                // air. Now it is not drawn while the game does not run it (the real Player's rule and counts,
                // pickup-invis-fable-2: a suspend of a frame or two, or one the game is waking, changes nothing), and
                // its smoother stays on their place, so it shows there once the game runs it again (above). Not in
                // LiveMask meanwhile: a body copy not run hides its fairy too (Follower, issue 145).
                std::uint32_t request = 0;
                const bool have_request = ReadValue(guest, slot.actor + addr::kActorRequest, request);
                ++slot.native_off_all;
                if (!NativeWaking(state, have_request, request)) ++slot.native_off_frames;
                if (!slot.native_hidden && NativeOffLong(state, slot.native_off_frames, slot.native_off_all)) {
                    slot.native_hid_said = true;  // (its own line here, not the parked real Player's)
                    NativeHide(slot, guest);
                    Say("P" + std::to_string(slot.number) + " " + slot.actor_name +
                        " is not run by the game (state " + std::to_string(state) +
                        (have_request ? ", request word " + Hex(request) : std::string(", request word not read")) +
                        "; frame " + std::to_string(slot.native_off_all) +
                        " of it): not drawn until it runs again (it would hang where it was)");
                }
                if (slot.native_hidden) {
                    slot.smooth.Set(SlidPlace(*t));  // (as a hide: comes back where they are)
                    slot.follow.Reset();
                    slot.meter.Reset();
                    slot.meter_skip = true;  // (issue 194: not drawn meanwhile, no snap to measure)
                }
            }
            break;
        case Phase::deleting:
            if (!have_state || Gone(state) || now_ms - slot.since_ms > 5000) {
                Say("P" + std::to_string(slot.number) + " deleted (" +
                    (have_state ? "state " + std::to_string(state) + "; " + DeleteParts(guest, slot.actor)
                                : std::string("no actor")) +
                    ")");
                if (have_state && !Gone(state)) {
                    Abandon(slot, guest, now_ms, "its delete did not finish");  // asked again until gone
                }
                // native-veto (design-native-veto section 3): a copy being deleted stays listed while its body
                // lingers (its veto vote dropped, patch 0053's contact queries kept off it); it is Cleared on THIS
                // step, the one the Director sees it gone, so no later step finds a freed table listed.
                CoopNativeGuard::Clear(slot.number);
                slot.phase = Phase::idle;
                slot.actor = 0;
                slot.ocarina_hand = {};  // its bind block is freed with it
                slot.taken = 0;
            }
            break;
        default:
            break;
        }
    }
    live_mask_.store(live, std::memory_order_relaxed);
    // design-form-damage D3 step 1: a formed player's live Foe (CoopFormCopiesGame, PvP on) is their shown hit body and
    // their lock-on target; the _Pvp body that held the place is parked (CopyLives holds it, the lock-on lets go of it).
    for (std::size_t n = 1; n < pvp_actors.size(); ++n) {
        const std::uint64_t foe = form_foe_[n].load(std::memory_order_relaxed);
        const FoeBodies::Swap swap = FoeBodies::Apply(foe, pvp_actors[n], pvp_parked[n], pvp_aim[n]);
        if (foe != 0) aim_kind[n] = CoopStatus::Body::foe;
        if (swap.parked != 0) park_body(static_cast<std::uint8_t>(n), swap.parked);
    }
    NoCopyFrame(live, now_ms);  // row 469
    for (std::size_t n = 0; n < pvp_actors.size(); ++n) live_pvp_actor_[n].store(pvp_actors[n], std::memory_order_relaxed);
    for (std::size_t n = 0; n < pvp_parked.size(); ++n) live_pvp_parked_[n].store(pvp_parked[n], std::memory_order_relaxed);
    for (std::size_t n = 0; n < pvp_aim.size(); ++n) live_pvp_aim_[n].store(pvp_aim[n], std::memory_order_relaxed);
    if (this == g_main_director.load(std::memory_order_relaxed)) {  // design-navi-target phase 2: ShownBodyPlace
        std::array<std::optional<Vec3>, 32> aim_at{};
        for (std::size_t n = 1; n < pvp_aim.size() && n < aim_at.size(); ++n) {
            Vec3 at{};
            if (pvp_aim[n] != 0 && guest.Read(pvp_aim[n] + addr::kActorPosition, at.data(), sizeof at) &&
                std::isfinite(at[0]) && std::isfinite(at[1]) && std::isfinite(at[2])) {
                aim_at[n] = at;
            }
        }
        std::lock_guard lock(g_aim_mutex);
        for (std::size_t n = 0; n < aim_at.size(); ++n) {
            if (aim_at[n]) g_aim_shown[n] = ShownAt{*aim_at[n], std::max<std::uint64_t>(now_ms, 1)};
        }
    }
    if (this == g_main_director.load(std::memory_order_relaxed)) {
        // design-enemy-status-looks P0c (U4): whether each kind of shown body has a Condition component (log only;
        // read only when a player's shown body or its kind changes).
        static CoopStatus::Bodies bodies;  // (the main director's frame only)
        for (std::size_t n = 1; n < pvp_aim.size(); ++n) {
            if (const auto line = bodies.Note(guest, static_cast<std::uint8_t>(n), pvp_aim[n],
                                              pvp_aim[n] != 0 ? aim_kind[n] : CoopStatus::Body::none)) {
                Say(*line);
            }
        }
        // design-enemy-status-looks P2: each player's condition on their shown body that can wear it (U4 in the 12-15
        // logs: twin and foe cond=yes; donor and puppet cond=no, nothing shown on them), the game's own start / heal.
        static CoopStatus::PlayerBodies status_bodies;
        static CoopStatus::StatusLooks status_looks;
        std::vector<std::uint64_t> wearers(pvp_aim.size(), 0);
        for (std::size_t n = 1; n < pvp_aim.size(); ++n) {
            if (aim_kind[n] == CoopStatus::Body::twin || aim_kind[n] == CoopStatus::Body::foe) wearers[n] = pvp_aim[n];
        }
        const auto wants = status_bodies.Wants(wearers, CoopStatus::ThePlayerStatuses());
        const auto body_alive = [&](std::uint64_t actor) {
            if (actor == 0) return false;
            for (std::size_t n = 0; n < pvp_aim.size(); ++n) {
                if (pvp_aim[n] == actor || pvp_actors[n] == actor || pvp_parked[n] == actor) return true;
                for (const std::uint64_t parked : pvp_parked_all[n]) {
                    if (parked == actor) return true;
                }
            }
            return false;
        };
        for (const auto& line : status_looks.Show(guest, wants, body_alive, now_ms)) Say(line);
    }
    for (std::size_t n = 0; n < pvp_parked_all.size(); ++n) {
        for (std::size_t i = 0; i < kPvpParkedMax; ++i) {
            live_pvp_parked_all_[n][i].store(pvp_parked_all[n][i], std::memory_order_relaxed);
        }
    }
    for (std::size_t n = 0; n < seen_actors.size(); ++n) live_seen_actor_[n].store(seen_actors[n], std::memory_order_relaxed);
    // gear-refused-0130 (patch 0058, DressedByUs): every actor whose gear we wear, the same rule as Next's Equip
    // (a puppet or donor, or another player's real Player; a local co-op player's real Player wears its own save).
    // design-carry-slot P3a: their item (PLAYER_EQUIP item), published beside the actor for another player's real
    // Player only (ItemOf): kept by player, so a new actor of theirs has it at once.
    std::array<std::optional<std::int32_t>, coop::protocol::kMaxPlayers + 1> items{};
    for (const auto& t : input_.targets) {
        if (t.number >= 1 && t.number <= coop::protocol::kMaxPlayers) items[t.number] = t.item;
    }
    std::size_t dressed = 0;
    for (const auto& slot : slots_) {
        if (dressed < dressed_actor_.size() && slot.actor != 0 &&
            (slot.phase == Phase::creating || slot.phase == Phase::live) && (!slot.native || RemoteNative(slot)) &&
            !CoopStandIn::IsStandIn(slot.actor_name)) {  // (design-no-pack-visible-players-0143: never dressed by us)
            const bool real = slot.native && slot.number >= 1 && slot.number <= coop::protocol::kMaxPlayers;
            const std::optional<std::int32_t> item = real ? items[slot.number] : std::nullopt;
            // (ItemOf reads actor, item, actor again: an entry taking another actor is emptied first, so a reader
            // never pairs one actor with the item of the actor that replaces it)
            if (dressed_actor_[dressed].load(std::memory_order_relaxed) != slot.actor) {
                dressed_actor_[dressed].store(0, std::memory_order_release);
            }
            dressed_item_[dressed].store(item ? *item : kNoItem, std::memory_order_release);
            dressed_actor_[dressed++].store(slot.actor, std::memory_order_release);
        }
    }
    for (; dressed < dressed_actor_.size(); ++dressed) dressed_actor_[dressed].store(0, std::memory_order_relaxed);
    KeepOurEquipRegistered(guest, now_ms);   // row 499: after DressedByUs is this frame's
    KeepOurHealTarget(guest, now_ms);        // row 504: heals and magic to our Link, not a copy
    KeepOurPlayerId(guest, now_ms);          // row 522: the game's "the player" id names our Link, not a copy
    KeepCopiesMagic(guest, now_ms);          // owner5c U1: a copy's magic record never puts its MP into ours
    Status(guest, now_ms);
}

// Row 469 step 7 (SetCreatesHeld): string literals only, so a reader never sees a freed text.
namespace {
std::atomic<bool> g_creates_held{false};
std::atomic<const char*> g_creates_held_why{""};
std::atomic<const char*> g_creates_held_prefix{"Coop"};
}  // namespace

void SetCreatesHeld(bool held, const char* why, const char* prefix) {
    g_creates_held_why.store(held && why != nullptr ? why : "", std::memory_order_relaxed);
    g_creates_held_prefix.store(prefix != nullptr ? prefix : "Coop", std::memory_order_relaxed);
    g_creates_held.store(held, std::memory_order_relaxed);
}

bool CreatesHeld() {
    return g_creates_held.load(std::memory_order_relaxed);
}

const char* CreatesHeldWhy() {
    return CreatesHeld() ? g_creates_held_why.load(std::memory_order_relaxed) : "";
}

bool CreateHeld(std::string_view actor) {
    if (!CreatesHeld()) return false;
    const std::string_view prefix = g_creates_held_prefix.load(std::memory_order_relaxed);
    return actor.substr(0, prefix.size()) == prefix;
}

// Row 469 (NoCopyMask): run at the end of each calc frame with that frame's LiveMask. A player wanted shown here whose
// copy is not live is marked once the game refused it kRefusedFast times in a row or kNoCopyMs went by; a pending
// create shorter than that stays unmarked (row 352: no tag over nothing while the copy is still coming).
void Director::NoCopyFrame(std::uint32_t live, std::uint64_t now_ms) {
    std::uint32_t wanted = 0;
    std::uint32_t held = 0;  // (step 8: their wanted body is one the module holds now)
    std::uint32_t ended = 0;  // (design-no-pack-visible-players-0143 rung 4: their stand-in failed: never asked again)
    if (input_.main_base != 0 && !input_.scene.empty()) {
        for (const auto& t : input_.targets) {
            if (t.number >= 32 || !TargetDrawn(t)) continue;
            wanted |= 1u << t.number;
            if (CreateHeld(t.actor)) held |= 1u << t.number;
            if (CoopStandIn::IsStandIn(t.actor) && StandInEnded(CoopStandIn::IsAdult(t.actor))) ended |= 1u << t.number;
        }
    }
    // (the line is the players' Director's only: the fairies' Director keeps its own mask, never read, unsaid)
    const void* main = g_main_director.load(std::memory_order_relaxed);
    const bool says = log_ && (main == nullptr || main == this);
    const std::uint32_t before = no_copy_mask_.load(std::memory_order_relaxed);
    std::uint32_t mask = 0;
    for (std::size_t n = 0; n < 32; ++n) {
        const std::uint32_t bit = 1u << n;
        if ((wanted & bit) == 0) {
            not_live_since_ms_[n] = 0;
            refused_streak_[n] = 0;  // they left (or are hidden): a new count when they come back
            continue;
        }
        if ((live & bit) != 0) {
            not_live_since_ms_[n] = 0;
            continue;
        }
        if (not_live_since_ms_[n] == 0) not_live_since_ms_[n] = now_ms == 0 ? 1 : now_ms;
        // (step 8: while the module holds their body, at once: no 3 refusals, no 15 s)
        const bool holding = ((held | ended) & bit) != 0;
        const bool refused = refused_streak_[n] >= kRefusedFast;
        const bool waited = now_ms >= not_live_since_ms_[n] && now_ms - not_live_since_ms_[n] >= kNoCopyMs;
        if (!holding && !refused && !waited) continue;
        mask |= bit;
        if ((before & bit) == 0 && says) {
            log_("coop: P" + std::to_string(n) + ": no copy here (" +
                 ((ended & bit) != 0 ? std::string("the game's stand-in failed here")
                  : holding ? std::string("bodies held: ") + CreatesHeldWhy()
                  : refused ? "refused " + std::to_string(refused_streak_[n]) + "x"
                            : std::string("not live 15 s")) +
                 "): shown by name tag and fairy");
        }
    }
    no_copy_mask_.store(mask, std::memory_order_relaxed);
}

// design-no-pack-visible-players-0143 (coop_puppet_standin.h). Phase 1: the rules are on: the pack facts (rule (a),
// SetStandInPack) and the age's last-name refusals (with the player's streak) and timeouts (rule (b)).
CoopStandIn::Out Director::StandInDecide(bool adult) const {
    CoopStandIn::In in;
    {
        std::lock_guard lock(tunic_mutex_);
        in.sw = standin_switch_;
        in.rules = true;
        in.pack_missing = standin_pack_missing_;
        in.missing_why = standin_missing_why_;
        const CoopStandIn::Age& a = standin_age_[adult ? 1 : 0];
        in.plain_taken = a.plain_taken;
        in.last_name = a.last_streak > 0 || a.last_timeouts > 0;
        in.refused_streak = a.last_streak;
        in.last_timeouts = a.last_timeouts;
        in.standin_refused = a.refused;
        in.standin_timeouts = a.timeouts;
        in.again = a.again;                  // phase 2: re-asked at a scene change
        in.again_refused = a.again_refused;
    }
    in.adult = adult;
    return CoopStandIn::Decide(in);
}

std::uint8_t Director::StandInAges() const {
    std::uint8_t ages = 0;
    for (const bool adult : {false, true}) {
        const CoopStandIn::Body b = StandInDecide(adult).body;
        if (b == CoopStandIn::Body::standin || b == CoopStandIn::Body::name_only) ages |= adult ? 2u : 1u;
    }
    return ages;
}

bool Director::StandInEnded(bool adult) const {
    std::lock_guard lock(tunic_mutex_);
    return standin_age_[adult ? 1 : 0].Ended();
}

void Director::NoteBody(std::uint8_t number, CoopStandIn::Body body, const std::string& actor, const std::string& why) {
    if (number == 0 || number >= kDonorBase || number >= body_said_.size()) return;  // (the players' own slots only)
    const auto b = static_cast<std::uint8_t>(body);
    const std::uint8_t old = body_said_[number];
    if (old == b) return;
    body_said_[number] = b;
    // Today's bodies (the real Player and the pack puppet, and their swaps) say nothing new: only a change to or from
    // the stand-in or the name tag is this design's line.
    const auto ours = [](std::uint8_t v) {
        return v == static_cast<std::uint8_t>(CoopStandIn::Body::standin) ||
               v == static_cast<std::uint8_t>(CoopStandIn::Body::name_only);
    };
    if (!ours(b) && !ours(old)) return;
    Say("P" + std::to_string(number) + ": body " +
        (old == 0xff ? std::string("none") : std::string(CoopStandIn::Name(static_cast<CoopStandIn::Body>(old)))) +
        " -> " + CoopStandIn::Name(body) + " (" + actor + "): " + (why.empty() ? std::string("today's rules") : why));
}

void Director::StandInFailed(Slot& slot, bool timed_out) {
    const bool adult = CoopStandIn::IsAdult(slot.actor_name);
    bool ended_now = false;
    {
        std::lock_guard lock(tunic_mutex_);
        CoopStandIn::Age& a = standin_age_[adult ? 1 : 0];
        const bool was = a.Ended();
        if (timed_out) {
            ++a.timeouts;
        } else {
            ++a.refused;
        }
        ended_now = !was && a.Ended();
    }
    if (ended_now) {
        standin_names_only_.store(true, std::memory_order_relaxed);  // (the chat's names-only line: StandInNotice)
        NoteBody(slot.number, CoopStandIn::Body::name_only, slot.actor_name, StandInDecide(adult).why);
    }
}

std::optional<Call> Director::StandInNext(Slot& slot, const Target* t, std::uint64_t now_ms) {
    if (t != nullptr && t->actor == slot.actor_name && input_.scene == slot.scene && !slot.remake) {
        return std::nullopt;  // nothing to call: its place, turn and park are plain writes (StandInFrame)
    }
    slot.missing_ms = 0;
    Call c;
    c.function = input_.main_base + addr::kRequestDelete;
    c.x[0] = slot.actor;
    c.x[1] = 0;
    slot.phase = Phase::deleting;
    slot.since_ms = now_ms;
    pending_ = Pending::remove;
    return c;
}

namespace {
// NoteMenuActors (N3 probe): the pause menu's model actors, and when they were noted (SteadyMs; 0: never).
std::array<std::atomic<std::uint64_t>, 4> g_menu_actors{};
std::atomic<std::uint64_t> g_menu_noted_ms{0};
constexpr std::uint64_t kMenuNotedMs = 250;  // noted this lately = the menu is up now
}  // namespace

void NoteMenuActors(const std::array<std::uint64_t, 4>& actors) {
    for (std::size_t s = 0; s < actors.size(); ++s) g_menu_actors[s].store(actors[s], std::memory_order_relaxed);
    g_menu_noted_ms.store(std::max<std::uint64_t>(SteadyMs(), 1), std::memory_order_relaxed);
}

// The stand-in's frame: what the plain puppet gets of DrawAt and its hide park, nothing else (no lift, carry, body,
// pieces, pose, gear or sound), and the meter. 'By the game' is read before our writes.
void Director::StandInFrame(Slot& slot, Guest& guest, const Target& t, std::uint64_t now_ms) {
    if (slot.number >= standin_meter_.size()) return;
    CoopStandIn::Meter& meter = standin_meter_[slot.number];
    std::optional<Vec3> at;
    std::optional<Mat3> turn;
    std::optional<std::uint32_t> bits;
    if (Vec3 v{}; ReadValue(guest, slot.actor + addr::kActorPosition, v)) at = v;
    if (Mat3 m{}; ReadValue(guest, slot.actor + addr::kActorRotation, m)) turn = m;
    if (std::uint32_t b = 0; ReadValue(guest, slot.actor + CoopCharColours::kActorFlags, b)) bits = b;
    meter.Read(at, turn, bits);
    if (const std::uint64_t noted = g_menu_noted_ms.load(std::memory_order_relaxed); noted != 0) {
        meter.MenuKnown();
        const std::uint64_t steady = SteadyMs();
        if (steady >= noted && steady - noted <= kMenuNotedMs) {
            for (std::size_t s = 0; s < g_menu_actors.size(); ++s) {
                if (g_menu_actors[s].load(std::memory_order_relaxed) == slot.actor) meter.InMenu(static_cast<int>(s));
            }
        }
    }
    if (t.show == Show::hide) {
        slot.smooth.Set(SlidPlace(t));  // out of sight: comes back where they are
        slot.follow.Reset();
        slot.turner.Reset();
        Vec3 parked = t.position;
        parked[1] -= kHideDrop;
        Pose(slot, guest, parked, nullptr, now_ms);
        meter.Wrote(parked, std::nullopt, false);
    } else {
        const bool held = t.show == Show::hold;
        const Vec3 slid = SlidPlace(t);  // P5: a posed body
        const std::optional<Vec3> velocity = SlidVelocity(t);
        if (at) slot.smooth.Spawned(*at, slid);  // a new actor: eased from where the game made it
        const double even_ms = cadence_.At(now_ms);
        Vec3 place = slid;
        if (velocity && !held) {
            place = slot.follow.Step(slid, *velocity, input_.made_ms, even_ms);
        } else {
            slot.follow.Reset();
        }
        Mat3 rotation = t.rotation;
        if (t.turn && !held) {
            rotation = QuatToMatrix(slot.turner.Step(*t.turn, input_.made_ms, even_ms));
        } else {
            slot.turner.Reset();
        }
        const Vec3 drawn = slot.smooth.Step(place, now_ms, !held);
        Pose(slot, guest, drawn, &rotation, now_ms);
        NoteShown(this, slot.number, drawn, now_ms);  // the name tag's place, as a puppet's
        meter.Wrote(drawn, rotation, true);
        standin_shown_ms_.store(std::max<std::uint64_t>(SteadyMs(), 1), std::memory_order_relaxed);  // phase 2's notice
    }
    if (meter.Due(now_ms)) {
        std::uint32_t state = 0;
        const bool read = ReadValue(guest, slot.actor + addr::kActorState, state);
        Say(meter.Line(slot.number, slot.actor_name, read ? std::optional<std::uint32_t>(state) : std::nullopt,
                       std::nullopt, now_ms));
    }
}

// A seen line for the slot's tunic and boots when they (or its age) changed since the last one.
void Director::SeenGear(Slot& slot) {
    const std::uint8_t player = SeenPlayer(slot);
    if (player == 0 || (slot.equip_index != kGearArmor && slot.equip_index != kGearBoots)) return;
    const bool adult = CoopPuppetBody::AdultName(slot.actor_name);
    const std::string tunic = slot.worn[kGearArmor].empty() ? "none" : slot.worn[kGearArmor];
    const std::string boots = slot.worn[kGearBoots].empty() ? "none" : slot.worn[kGearBoots];
    std::uint64_t key = CoopSeen::Hash(tunic + "|" + boots + (adult ? "|adult" : "|child"));
    if (key == 0) key = 1;
    if (key == slot.seen_gear) return;
    slot.seen_gear = key;
    Seen(CoopSeen::Gear(player, adult, tunic, boots));
}

void Director::Finish(Guest& guest, std::uint64_t result, std::uint64_t now_ms) {
    if (pending_ == Pending::own_state) {
        // Its own clock: the hook's reader compares it with its own (coop_puppet_own.h).
        CoopPuppetOwn::TheDrawn().Set(own_index_, static_cast<std::uint32_t>(result),
                                      CoopPuppetOwn::NowMs());
        pending_ = Pending::none;
        return;
    }
    if (pending_ == Pending::our_nayru) {
        CoopLinkSound::OurNayruFinish(our_nayru_);
        pending_ = Pending::none;
        return;
    }
    Slot& slot = SlotFor(pending_slot_);
    const std::string who = "P" + std::to_string(slot.number);
    switch (pending_) {
    case Pending::malloc:
        if (result == 0) {
            const std::uint64_t wait_ms = FailedCreate(slot);
            Say(who + ": malloc gave nothing; trying again in " + std::to_string(wait_ms / 1000) + " s");
            slot.phase = Phase::no_block;
            slot.retry_ms = now_ms + wait_ms;
        } else {
            const std::array<std::uint8_t, block::kSize> zero{};
            guest.Write(result, zero.data(), zero.size());
            slot.block = result;
            slot.phase = Phase::idle;
            Say(who + ": block at " + Hex(result));
            // design-ocarina-songs-heard: listed at once (a spare is listed when it first plays an Ocarina sound).
            if (slot.number < kFreshBase) ListBlock(slot);
        }
        break;
    case Pending::create:
        Say(who + ": create " + slot.actor_name + " requested (returned " +
            Hex(result & 0xffffffff) + "), handle slot " + Hex(slot.handle));
        if (slot.native) CoopFreezeWatch::The().Note(slot.number, slot.actor_name, 0, CoopFreezeWatch::Step::asked, now_ms);
        if ((result & 0xffffffff) != 0) {
            slot.refused = 0;
            if (slot.number < refused_streak_.size()) refused_streak_[slot.number] = 0;  // row 469
            if (CoopStandIn::IsStandIn(slot.actor_name)) {
                std::lock_guard lock(tunic_mutex_);
                standin_age_[CoopStandIn::IsAdult(slot.actor_name)].refused = 0;  // (in a row only)
            }
            break;
        }
        // Refused (seen right after a load deleted the puppet, while the old
        // scene goes): the handle stayed empty and nothing was made, so ask
        // again soon. Should the game have queued a request after all, wait
        // for it as for any create, so there are never two.
        if (std::uint64_t queued = 0; ReadValue(guest, slot.handle, queued) && queued != 0) {
            break;
        }
        // Row 469 step 7: our own hold answered (the module's Refused, set held in the same call): not the game's
        // refusal, so no count, no fallback, no 'game does not know' line; asked again when the hold ends.
        if (CreateHeld(slot.actor_name)) {
            slot.phase = Phase::idle;
            slot.retry_ms = now_ms;
            break;
        }
        // fix-players-invisible-until-load-0144: a refusal while our scene loads is the load's (owner 12-14 9edde379:
        // CoopNative_Child_C095 refused 15 lines into a load, said as 'the game does not know' it, a name the game
        // made earlier that session). Said why, not counted (no fallback, no 'does not know'), asked again soon.
        {
            // (the newest input: input_ is this frame's, taken after the answers are read)
            const auto [now_scene, now_undrawn] = [this] {
                std::lock_guard lock(input_mutex_);
                return std::make_pair(next_input_.scene, next_input_.camera && next_input_.drawn_since_ms == 0);
            }();
            if (const std::string load = now_scene.empty()       ? std::string("while the scene loads")
                                         : slot.scene != now_scene ? "after the scene changed (asked in '" + slot.scene + "')"
                                         : now_undrawn ? std::string("while the game draws no frame (a load)")
                                                       : std::string();
                !load.empty()) {
                Say(who + ": create " + slot.actor_name + " refused " + load + ": not counted, asked again in " +
                    std::to_string(kRefusedRetryMs / 1000) + " s");
                slot.phase = Phase::idle;
                slot.retry_ms = now_ms + kRefusedRetryMs;
                break;
            }
        }
        ++slot.refused;
        // Row 469: the same count per player number, which the tunic / native fallbacks below do not zero (NoCopyMask).
        if (slot.number < refused_streak_.size()) ++refused_streak_[slot.number];
        slot.phase = Phase::idle;
        // design-no-pack-visible-players-0143 rule (b): a refusal of the chain's LAST name, with the player's streak
        // (the colour / _Green / character refusals before it included). Decide opens rung 3 at kPlainRefused.
        if (const auto age = CoopStandIn::LastNameAge(slot.actor_name); age && slot.number < refused_streak_.size()) {
            std::lock_guard lock(tunic_mutex_);
            standin_age_[*age ? 1 : 0].LastRefused(refused_streak_[slot.number]);
        }
        // design-no-pack-visible-players-0143 rung 4: kStandInRefused in a row and that age's stand-in is asked no more.
        if (CoopStandIn::IsStandIn(slot.actor_name)) {
            StandInFailed(slot, false);
            if (StandInEnded(CoopStandIn::IsAdult(slot.actor_name))) {
                slot.retry_ms = now_ms;
                break;
            }
        }
        // fix-character-puppet-refused-0152 (auto-257f00b5: CoopPuppet_Child_C004): a character's or a custom model's
        // puppet the game keeps refusing falls to the next body down whether or not a tunic puppet was proven: that
        // proof is the colours', and a refused character was asked for ever (only a fairy and a name tag showed).
        if (IsOwnLookPuppet(slot.actor_name) && slot.refused >= OwnLookRefusals(slot.actor_name)) {
            OwnLookFails(slot, "refused " + std::to_string(slot.refused) + " times");
            // (a carry twin's count goes on with its copy, as after CarryFails; any other body starts its own)
            if (!IsCarryActor(slot.actor_name)) slot.refused = 0;
            slot.retry_ms = now_ms;  // the next body down at once
            break;
        }
        // A tunic actor the game keeps refusing is not in its ActorInfo: an
        // older puppet pack without the colours (Hookshot proof 3: the pairs
        // had the pack from before the tunics, CoopPuppet_Child_Blue refused
        // for good, so no puppet at all). The plain puppet then, as after two
        // create timeouts. Only while no tunic puppet has spawned: refusals
        // during a load must not cost a working pack its colours.
        if (IsTunicActor(slot.actor_name) && !IsOwnLookPuppet(slot.actor_name) && !tunic_proven_ &&
            slot.refused == kRefusedTunicFallback) {
            TunicFails(slot.actor_name, "refused " + std::to_string(kRefusedTunicFallback) +
                                            " times: the puppet pack has no tunic colours (an older pack? run "
                                            "make-puppet-pack again)");
            slot.refused = 0;
            slot.retry_ms = now_ms;  // the plain puppet at once
            break;
        }
        if (slot.refused == kRefusedFast) {
            CarryFails(slot.actor_name, who, "refused " + std::to_string(kRefusedFast) + "x");
        }
        // G4: a character's real Player the game keeps refusing (its row not in the ActorInfo it reads, a heap it will
        // not give): that character shows as its puppet. Link's real Player keeps today's retries.
        if (CoopNativePlayer::IsNativeOwnModel(slot.actor_name) && slot.refused == kRefusedTunicFallback) {
            NativeFails(slot, "refused " + std::to_string(kRefusedTunicFallback) + " times");
            slot.refused = 0;
            slot.retry_ms = now_ms;  // its puppet at once
            break;
        }
        // fix-fairy-no-pack-0142: a look copy the game keeps refusing while none was ever made: the copies are not in
        // the table it reads. Off for the session (LookCopiesOff): the fairies are the game's own Dm_Npc_Navi then.
        if (IsLookCopy(slot.actor_name) && !look_made_ && slot.refused == kRefusedTunicFallback) {
            if (!look_off_.exchange(true)) {
                Say(who + ": look copy " + slot.actor_name + " refused " + std::to_string(kRefusedTunicFallback) +
                    " times: the puppet pack's look copies are not in the game's actor table; the game's own actors "
                    "from now on");
            }
            slot.refused = 0;
            slot.retry_ms = now_ms;  // the game's actor at once
            break;
        }
        {
            // fix-fairy-no-pack-0142: said once per player and actor (not again at each retry step or after a
            // fallback zeroed the count), naming the known reason when there is one (no pack: no guess line).
            std::string known;
            {
                std::lock_guard lock(tunic_mutex_);
                if (IsPackActor(slot.actor_name)) known = refused_why_;
            }
            if (slot.refused == 1 && refused_said_.emplace(static_cast<unsigned>(slot.number), slot.actor_name).second) {
                // fix-players-invisible-until-load-0144: a name the game made this session is in its table: never
                // 'does not know' then.
                const bool made_before = lift_taken_.count(slot.actor_name) != 0;
                Say(made_before
                        ? who + ": create " + slot.actor_name + " refused, though the game made it earlier this "
                              "session (so its actor table has it): it takes no new actor now; trying again each "
                              "second, then every 5 s"
                    : known.empty()
                        ? who + ": create refused (most often the game does not know " + slot.actor_name +
                              ": no row in the actor table it reads, e.g. a mod with its own RSDB/ActorInfo, or an "
                              "older puppet pack); trying again each second, then every 5 s"
                        : who + ": create refused: the game does not know " + slot.actor_name + ", the puppet pack's: " +
                              known + "; trying again each second, then every 5 s");
            }
        }
        slot.retry_ms = now_ms + (slot.refused < kRefusedFast ? kRefusedRetryMs : kRefusedSlowMs);
        break;
    case Pending::take:
        slot.take = false;
        WriteValue(guest, slot.handle, std::uint64_t{0});  // as the game does
        if (std::uint64_t vtable = 0; result == 0 || !ReadValue(guest, result, vtable)) {
            const std::uint64_t wait_ms = FailedCreate(slot);
            Say(who + ": request " + Hex(slot.request) + " gave no actor; trying again in " +
                std::to_string(wait_ms / 1000) + " s");
            slot.phase = Phase::idle;
            slot.retry_ms = now_ms + wait_ms;
        } else {
            TookActor(slot, result, vtable);
            Say(who + ": took actor " + Hex(result) + " from request " + Hex(slot.request));
            create_gate_->Room(input_.scene);  // fix-regress-lichii-0144: the game had room: the back-off starts again
            if (slot.native) {
                CoopFreezeWatch::The().Note(slot.number, slot.actor_name, result, CoopFreezeWatch::Step::taken, now_ms,
                                            frames_);
            }
        }
        break;
    case Pending::drop: {
        slot.drop = false;
        WriteValue(guest, slot.handle, std::uint64_t{0});
        // fix-players-invisible-until-load-0144: drops of one body come in a run that lasts the scene; the first is
        // asked again soon, and at kDropsHere in a row the planner shows the next body down (DropFallback) at once.
        const bool again = drops_here_.count(slot.actor_name) != 0 && drops_here_[slot.actor_name] + 1 >= kDropsHere;
        const bool listed = [&] {
            std::lock_guard lock(tunic_mutex_);
            return dropped_here_.count(slot.actor_name) != 0;
        }();
        // fix-create-oom-crash-0144: the game is out of actor memory here; every create in this scene waits (one
        // back-off for all slots and both Directors: 5 s, then 10 s at most, none again after a load,
        // a create made or a body deleted; fix-regress-lichii-0144), so the game's
        // unchecked effect-user path (main+0x871a3c -> 0x32b6d0, a write at guest 0) is not tried again and again.
        const auto gate = create_gate_->Dropped(input_.scene, now_ms);
        Say(who + ": request " + Hex(slot.request) + " dropped (state 4); " +
            (again && !listed ? std::string("the next body down next; ") : std::string()) + "every create in '" +
            input_.scene + "' waits " + std::to_string(gate.wait_ms / 1000) + " s (drop " + std::to_string(gate.drops) +
            " here)");
        if (gate.drops == 1) {
            // (the first in a scene: the effect heap's margin, once; the actor's own heap is named by the game guard,
            // hookshot patch 0094, when its array is not made)
            namespace eh = CoopELinkHeap;
            const eh::Reading heap = eh::Read(
                [&guest](std::uint64_t a, void* out, std::size_t n) { return guest.Read(a, out, n); }, input_.main_base);
            Say(who + ": first drop in '" + input_.scene + "': " +
                eh::Line(heap, elink_need_ != 0 ? elink_need_ : eh::kNeedDefault, LivePlayerEffectBodies()));
        }
        LiftDropped(slot.actor_name, who);
        CarryFails(slot.actor_name, who, "dropped (state 4)");
        const bool fell = DroppedInScene(slot.actor_name, who);
        slot.phase = Phase::idle;
        slot.retry_ms = now_ms + (fell ? kDropFellMs : listed ? 5000 : kDropRetryMs);
        break;
    }
    case Pending::remove:
        Say(who + ": delete requested (returned " + Hex(result & 0xff) + "; " + DeleteParts(guest, slot.actor) + ")");
        create_gate_->Room(input_.scene);  // fix-regress-lichii-0144: its memory frees: the back-off starts again
        break;
    case Pending::late_take:
    case Pending::late_drop:
        if (late_index_ < slot.late.size()) {
            const Slot::Late l = slot.late[late_index_];
            slot.late.erase(slot.late.begin() + static_cast<std::ptrdiff_t>(late_index_));
            WriteValue(guest, l.handle, std::uint64_t{0});  // as the game does
            if (pending_ == Pending::late_drop) {
                Say(who + ": late request " + Hex(l.request) + " dropped (state 4)");
            } else if (result == 0) {
                Say(who + ": late request " + Hex(l.request) + " gave no actor");
            } else {
                Say(who + ": late request " + Hex(l.request) + " (" + l.name + ") landed " +
                    std::to_string(now_ms - l.since_ms) + " ms after its timeout: actor " + Hex(result));
                LateTaken(slot, guest, l, result, now_ms);
            }
        }
        break;
    case Pending::stray:
        for (const auto& s : slot.strays) {
            if (s.actor == stray_actor_ && (s.deletes == 1 || s.deletes % 30 == 0)) {
                Say(who + ": stray actor " + Hex(s.actor) + " delete requested (returned " +
                    Hex(result & 0xff) + ", call " + std::to_string(s.deletes) + ")");
            }
        }
        break;
    case Pending::play:
        slot.anim_name = slot.play_name;
        slot.anim_serial = slot.play_serial;
        slot.frame_to_set = slot.play_frame;
        slot.sync_next = 1;  // then the partial slots, after the frame
        if (anim_) {
            char buf[48];
            std::snprintf(buf, sizeof(buf), " from frame %.1f", slot.play_frame);
            Say(who + " plays '" + slot.play_name + "'" + buf + " (returned " +
                Hex(result & 0xff) + ")");
        }
        break;
    case Pending::frame:
        slot.frame_to_set.reset();
        break;
    case Pending::sync:
        if (anim_) {
            Say(who + " slot " + std::to_string(slot.sync_next) + " synced to slot 0 ('" +
                slot.anim_name + "')");
        }
        ++slot.sync_next;
        break;
    case Pending::equip: {
        // fix-puppet-gear-rewear-refused-0144: the game's equip returns 0 when it makes no piece. Then the piece is
        // worn only if its slot already holds that very piece (a left-behind piece worn again: the game makes no
        // second one, bubba000 0.14.3 log 40139/41994); otherwise it was refused and is NOT worn: recorded as worn,
        // nothing asked for it again until its player's gear changed (the other player swung with no sword).
        const std::size_t i = slot.equip_index;
        const bool made = (result & 0xff) != 0;
        std::optional<std::string> held;   // (refused only) what the game's slot holds: "" none, nullopt not read
        if (!made && kGearSlots[i] >= 0) {
            held = MadeIn(guest, slot.actor, kGearSlots[i]);
        }
        if (made || (held && *held == slot.equip_name)) {
            slot.worn[i] = slot.equip_name;
            if (made) slot.undressed_made[i] = false;   // (design-carry-slot P2: a new piece asked for; a returned-0 keeps it)
            slot.worn_ms[i] = now_ms;   // (no refusal reading in this frame: RefusedCopy, TwinCheck)
            slot.equip_tries[i] = 0;
            slot.equip_tried[i].clear();
            if (const int s = kGearSlots[i]; s >= 0) {
                // A new piece is worn put away, whatever the old one was.
                slot.in_hand = static_cast<std::uint8_t>(slot.in_hand & ~(1u << s));
                slot.hold_known = static_cast<std::uint8_t>(slot.hold_known & ~(1u << s));
            }
            Say(who + " wears " + kGearNames[i] + " '" + slot.equip_name + "' (returned " + Hex(result & 0xff) +
                (made ? std::string(")") : std::string("): its slot already holds that piece (the game makes no second one)")));
        } else if (const std::optional<bool> known = GameKnowsActor(guest, input_.main_base, slot.equip_name);
                   known == false) {
            // fix-puppet-gear-unmakeable-0152: no row in the ActorInfo this game reads (a mod only the other player
            // has, or a puppet pack without that copy): no later try can make it. Its stand-in from now on.
            gear_unknown_.insert(slot.equip_name);
            // (a real Player's _CopyGear twin has none: the game's own piece there would carry hits)
            const std::string other = slot.equip_name.ends_with("_CopyGear")
                ? std::string() : GearStandIn(i, slot.equip_name, CoopPuppetBody::AdultName(slot.actor_name));
            Say(who + " " + kGearNames[i] + " '" + slot.equip_name +
                "': this game has no such actor (a mod only their game has, or not in this puppet pack): " +
                (other.empty() ? std::string("not shown on puppets") : "puppets wear '" + other + "' instead"));
        } else {
            if (slot.equip_tried[i] != slot.equip_name) {
                slot.equip_tried[i] = slot.equip_name;
                slot.equip_tries[i] = 0;
            }
            ++slot.equip_tries[i];
            slot.equip_retry_ms[i] = now_ms + kRewearMs;
            // (no hand slot: the game compares nothing there, so a 0 is always a create it refused, addr::kActorParamMgr)
            const std::string holds = std::string(known ? "the game knows the actor, " : "") +
                                      (kGearSlots[i] < 0 ? std::string("no piece made")
                                    : !held ? std::string("its slot not read")
                                    : held->empty() ? std::string("its slot holds nothing")
                                                    : "its slot holds '" + *held + "'");
            if (slot.equip_tries[i] >= kRewearTries && slot.worn[i].empty() && slot.stand_in_for[i].empty() &&
                !GearStandIn(i, slot.equip_name, CoopPuppetBody::AdultName(slot.actor_name)).empty()) {
                slot.stand_in_for[i] = slot.equip_raw;   // nothing worn there: better the plain piece than none
            }
            Say(who + " wears " + kGearNames[i] + " '" + slot.equip_name + "' (returned 0): refused, " + holds +
                (slot.equip_tries[i] < kRewearTries
                     ? "; not worn, asked again in " + std::to_string(kRewearMs) + " ms (try " +
                           std::to_string(slot.equip_tries[i]) + " of " + std::to_string(kRewearTries) + ")"
                     : "; not worn, given up after " + std::to_string(kRewearTries) +
                           " tries (asked anew after a park or when their gear changes)"));
        }
        if (i == kGearHead) {
            slot.head_show = made && ShowHeadArmor();   // then shown (#91)
            slot.head_hair_back = false;   // (the show call moves the hair for the new piece)
        }
        SeenGear(slot);
        break;
    }
    case Pending::unequip: {
        const std::size_t i = slot.equip_index;
        if ((result & 0xff) != 0) {
            Say(who + " takes off " + kGearNames[i] + " '" + slot.worn[i] + "' (returned " +
                Hex(result & 0xff) + ")");
            slot.worn[i].clear();
            slot.off_since_ms[i] = 0;
            if (i == kGearHead) {
                slot.head_show = false;
                slot.head_hair_back = slot.head_shown;   // the hair as without a mask (#91)
                slot.head_shown = false;
            }
            SeenGear(slot);
        } else {
            // Refused: the next Equip makes the puppet again without it.
            Say(who + " takes off " + kGearNames[i] + " '" + slot.worn[i] +
                "': the game's call returned 0");
            slot.unequip_refused[i] = true;
        }
        break;
    }
    case Pending::hold: {
        // Taken when the slot's byte shows the state asked for.
        std::uint64_t parts = 0;
        std::uint64_t eu = 0;
        std::uint8_t bits = 0;
        const bool read = ReadValue(guest, slot.actor + addr::kActorParts, parts) && parts != 0 &&
                          ReadValue(guest, parts + addr::kPartsEquipmentUser, eu) && eu != 0 &&
                          ReadValue(guest, eu + addr::kEquipSlotBits + slot.hold_slot, bits);
        const std::uint8_t want = slot.hold_in_hand ? addr::kEquipBitInHand : addr::kEquipBitAway;
        const auto bit = static_cast<std::uint8_t>(1u << slot.hold_slot);
        if (read && (bits & want) != 0) {
            slot.hold_known = static_cast<std::uint8_t>(slot.hold_known | bit);
            slot.in_hand = static_cast<std::uint8_t>(slot.hold_in_hand ? (slot.in_hand | bit)
                                                                       : (slot.in_hand & ~bit));
            Say(who + " equipment slot " + std::to_string(slot.hold_slot) +
                (slot.hold_in_hand ? " in hand" : " put away"));
        } else {
            slot.hold_retry_ms = now_ms + 250;  // the piece is not ready: ask again
            if (anim_) {
                Say(who + " equipment slot " + std::to_string(slot.hold_slot) +
                    (slot.hold_in_hand ? " in hand" : " put away") + " not taken (byte " +
                    Hex(bits) + ")");
            }
        }
        break;
    }
    case Pending::hold_check: {
        // The game's state of the slot against what was last set: when the
        // puppet's own animation drew or put the piece away since, flip what
        // we hold as set, so the next Hold asks the change again.
        const auto state = static_cast<std::uint32_t>(result);
        const auto bit = static_cast<std::uint8_t>(1u << slot.hold_slot);
        if ((state != addr::kEquipStateInHand && state != addr::kEquipStateAway) ||
            (slot.hold_known & bit) == 0) {
            break;
        }
        if ((state == addr::kEquipStateInHand) == ((slot.in_hand & bit) != 0)) {
            slot.hold_said = static_cast<std::uint8_t>(slot.hold_said & ~bit);  // holds again
            break;
        }
        slot.in_hand = static_cast<std::uint8_t>(slot.in_hand ^ bit);
        if (RemoteNative(slot) && state == addr::kEquipStateAway && slot.hold_slot >= 0 &&
            static_cast<std::size_t>(slot.hold_slot) < slot.hold_fight_ms.size()) {
            // design-native-copies-default-0144 P3 (N-E1): the real Player's own Player code put away a piece their
            // bit asks in hand. Twice within kFightMs: that slot is not counted in hand for kFightingMs (the Planner
            // keeps a player with it drawn on their look donor); Hold asks it again as on a puppet.
            std::uint64_t& last = slot.hold_fight_ms[static_cast<std::size_t>(slot.hold_slot)];
            ++slot.hold_fights;
            if (last != 0 && now_ms - last <= NativeGear::kFightMs && (slot.hold_fighting & bit) == 0) {
                slot.hold_fighting = static_cast<std::uint8_t>(slot.hold_fighting | bit);
                slot.hold_fighting_until_ms = now_ms + NativeGear::kFightingMs;
                Say(who + " real Player puts equipment slot " + std::to_string(slot.hold_slot) +
                    " away by itself again (N-E1 fight): not counted in hand for " +
                    std::to_string(NativeGear::kFightingMs / 1000) + " s, their look donor shows it drawn");
            }
            last = std::max<std::uint64_t>(now_ms, 1);
            // The next check reads this slot again (Hold asks it in hand first): with up to 7 pieces worn the turn
            // comes back only every 7 x kHoldCheckMs = 3.5 s, past kFightMs, so a fight would never be counted.
            for (std::size_t gi = 0; gi < kGearSlots.size(); ++gi) {
                if (kGearSlots[gi] == slot.hold_slot) slot.hold_check_next = gi;
            }
        }
        // Said once until a check finds it holding: an animation that keeps
        // undoing it would otherwise log twice a second.
        if ((slot.hold_said & bit) == 0) {
            slot.hold_said = static_cast<std::uint8_t>(slot.hold_said | bit);
            Say(who + " equipment slot " + std::to_string(slot.hold_slot) + " is " +
                (state == addr::kEquipStateInHand ? "in hand" : "put away") +
                " in the game, not as set: set again (said once until it holds)");
        }
        break;
    }
    case Pending::move:
        // Row 403: a step, not a warp: undo the setter's cloth reset mark before the game's holder update reads it.
        if (slot.cloth_keep) {
            slot.cloth_keep = false;
            const CoopCloth::Kept k = CoopCloth::KeepMotion(
                [&guest](std::uint64_t a, void* out, std::size_t n) { return guest.Read(a, out, n); },
                [&guest](std::uint64_t a, const void* in, std::size_t n) { return guest.Write(a, in, n); },
                slot.actor);
            if (k == CoopCloth::Kept::cleared) ++slot.cloth_kept;
        } else {
            ++slot.cloth_reset;
        }
        // sync-lag-0131-2: the setter has taken the body's (give-way) place from the transform: the picture goes
        // back on their synced place for this frame's draw (DrawAt).
        if (slot.body_shown_at) {
            Pose(slot, guest, *slot.body_shown_at, slot.body_shown_rotation ? &*slot.body_shown_rotation : nullptr,
                 now_ms, false);  // (the picture only: the request fields keep the body's place)
            slot.body_shown_at.reset();
            ++slot.body_shown_back;
        }
        break;
    case Pending::gravity:
    case Pending::carrier_pose:  // (lift-anim-0131: read back next frame by CarrierPoseCall)
        break;
    case Pending::throw_kind:  // carry-fable-5: the Lifter's throw kind (ThirdHoldCall's next step uses it)
        slot.self_throw_kind = 0;
        if (result != 0) ReadValue(guest, result, slot.self_throw_kind);
        break;
    case Pending::sound: {
        // (this path starts only the Ocarina notes, t.ocarina: their other sounds are Pending::link_sound)
        const bool emitted = slot.sound.pending == CoopPuppetSound::State::Step::emit;
        const bool pitched = slot.sound.pending == CoopPuppetSound::State::Step::pitch;
        CoopPuppetSound::Finish(slot.sound, result, who, [this](const std::string& line) { Say(line); });
        const std::uint8_t player = SeenPlayer(slot);
        if (pitched && player != 0 && slot.sound.pitched && seen_.First(CoopSeen::Key(player, kSeenBend, 0))) {
            char ratio[24];
            std::snprintf(ratio, sizeof ratio, "%.4f", static_cast<double>(slot.sound.last_ratio));
            Seen("ocarina: bend of p" + std::to_string(player) + " first heard (bend " +
                 std::to_string(slot.sound.last_pitch) + " depth " + std::to_string(slot.sound.last_vibrato) +
                 " ratio " + ratio + ")");
        }
        if (emitted && player != 0 && slot.sound.sounding != 0 &&
            seen_.First(CoopSeen::Key(player, kSeenNote, slot.sound.sounding))) {
            Seen(CoopSeen::OcarinaNote(slot.sound.sounding, player));  // once per note per hold
        }
        break;
    }
    case Pending::long_sound:
        CoopPuppetSound::FinishLong(slot.long_sound, result, now_ms, who, [this](const std::string& line) { Say(line); });
        break;
    case Pending::flame:
        CoopPuppetFlame::Finish(slot.flame, result, who, [this](const std::string& line) { Say(line); });
        break;
    case Pending::look:
        CoopPuppetFlame::FinishLooks(slot.looks, result, who, [this](const std::string& line) { Say(line); });
        break;
    case Pending::aura:
        slot.aura.Done((result & 1) != 0);  // (a chained search / emit is made on the next frame: AuraCall)
        SayAura(slot);
        break;
    case Pending::dress:
        dress_not_made_ = 0;
        slot.dressed = slot.dress_asked;
        slot.dress_ms = now_ms;
        break;
    case Pending::link_sound:
        CoopLinkSound::Finish(slot.link_sound, result, guest, slot.block, who,
                              [this](const std::string& line) { Say(line); }, anim_);
        break;
    case Pending::link_effect:
        CoopLinkSound::Finish(slot.link_effect, result, guest, slot.block, who,
                              [this](const std::string& line) { Say(line); }, anim_);
        break;
    case Pending::link_piece:
        CoopLinkSound::Finish(slot.link_piece, result, guest, slot.block, who,
                              [this](const std::string& line) { Say(line); }, anim_);
        break;
    case Pending::link_navi:
        CoopLinkSound::Finish(slot.link_navi, result, guest, slot.block, who,
                              [this](const std::string& line) { Say(line); }, anim_);
        break;
    case Pending::link_navi_voice:
        CoopLinkSound::Finish(slot.link_navi_voice, result, guest, slot.block, who,
                              [this](const std::string& line) { Say(line); }, anim_);
        break;
    case Pending::nayru:
        CoopLinkSound::NayruTimerFinish(slot.nayru_timer);
        break;
    case Pending::navi_red:
        CoopLinkSound::NaviRedFinish(slot.navi_red);
        Say(who + "'s Navi " + (slot.navi_red.shown ? "turns red" : "is no longer red") +
            " on their fairy (the game's " + (slot.navi_red.shown ? "AS play" : "AS remove") + ")");
        break;
    case Pending::head_show:
        slot.head_show = false;
        slot.head_shown = true;
        Say(who + " shows head '" + slot.worn[kGearHead] + "' (the game's own show call, " +
            Hex(addr::kShowHeadArmor) + ")");
        break;
    case Pending::head_hair:
        slot.head_hair_back = false;
        Say(who + ": hair put back after the head piece (the game's own take-off, " +
            Hex(addr::kHeadArmorHairBack) + ")");
        break;
    case Pending::as_var:
        if (const std::string line = slot.as_vars.Finish(result); !line.empty()) {
            Say(who + ": " + line);
        }
        break;
    case Pending::own_state:  // taken above
    case Pending::our_nayru:  // taken above
    case Pending::none:
        break;
    }
    pending_ = Pending::none;
}

// Phase 4: player `number`'s copy is carried (PlayerLifted: by our Link, GameHolds, or by another), or its player
// lifts or carries something (a bomb, a pot, another player: its main animation has "lift" or "carry", as phase 3
// reads our own): its actor is not re-made for a PvP mode change now.
static bool CopyBusy(std::uint8_t number, const Target& t) {
    // (row 312: a look donor is its player's copy.) design-carry-free-actions P2: carried by the lift state, not the
    // carried pose's name (held free, a carried player sends what it really plays).
    if (PlayerLifted(PlayerOf(number))) return true;
    return t.anim && CoopLiftPlayer::OurLinkLifts(std::string_view(t.anim->name));
}

// The live copy keeps its actor: the wanted one differs only by the _Pvp copy and the copy is busy.
template <class Slot>
static bool PvpHold(const Slot& slot, const Target* t, const std::string& scene) {
    return t != nullptr && scene == slot.scene && !slot.remake &&
           CoopPvpNative::OnlyPvpDiffers(t->actor, slot.actor_name) &&
           !CoopPvpNative::RemakeNow(CoopPvpNative::CopyActor::plain, CoopPvpNative::CopyActor::pvp,
                                     CopyBusy(slot.number, *t));
}

std::optional<Call> Director::Next(Slot& slot, Guest& guest, std::uint64_t now_ms) {
    const Target* t = Wanted(slot.number);
    if (t == nullptr) {
        slot.wanted_actor.clear();
    } else if (t->actor != slot.wanted_actor) {
        slot.wanted_actor = t->actor;
        slot.wanted_since_ms = now_ms;
    }
    // fix-create-oom-crash-0144: a heavy create answered (made, dropped, refused, timed out): the gate's claim is free.
    if (slot.phase != Phase::creating) create_gate_->Release(this, slot.number);
    if (slot.phase != Phase::allocating) {
        if (auto c = DeleteStray(slot, guest, now_ms)) {
            return c;  // before anything else: never two of one player
        }
        if (auto c = LateStep(slot, guest)) {
            return c;  // a late create landed: taken (then kept or deleted) or dropped
        }
    }
    switch (slot.phase) {
    case Phase::no_block:
        if (t != nullptr && now_ms >= slot.retry_ms) {
            Call c;
            c.function = input_.main_base + addr::kMalloc;
            c.x[0] = block::kSize;
            slot.phase = Phase::allocating;
            pending_ = Pending::malloc;
            return c;
        }
        return std::nullopt;
    case Phase::idle:
        // A failed create waits 5 s before the same actor is tried again; a
        // different one (the player's age was read wrong while loading) at once.
        if (t != nullptr && slot.block != 0 && !input_.scene.empty() &&
            (now_ms >= slot.retry_ms || t->actor != slot.actor_name)) {
            // design-no-pack-visible-players-0143 rung 4: an age whose stand-in failed is asked for no more this run
            // (no retry loop): the player shows by name tag (NoCopyFrame).
            if (CoopStandIn::IsStandIn(t->actor) && StandInEnded(CoopStandIn::IsAdult(t->actor))) {
                NoteBody(slot.number, CoopStandIn::Body::name_only, t->actor,
                         StandInDecide(CoopStandIn::IsAdult(t->actor)).why);
                slot.retry_ms = now_ms;
                return std::nullopt;
            }
            if (now_ms - slot.wanted_since_ms < input_.settle_ms) {
                return std::nullopt;  // the age may still change (Input::settle_ms)
            }
            if (!Drawn(slot, now_ms)) {
                if (!slot.wait_said) {
                    slot.wait_said = true;
                    Say("P" + std::to_string(slot.number) + ": waiting for the game to draw");
                }
                return std::nullopt;
            }
            // fix-charsel-black-screen-0144 (Input::link_gate): no create while the game is making its player; asked
            // once our Link is there (retry_ms stays due).
            if (input_.link_gate && CoopPose::FindPlayer(guest, input_.main_base) == 0) {
                if (!link_wait_said_) {
                    link_wait_said_ = true;
                    Say("P" + std::to_string(slot.number) + " " + t->actor +
                        ": creates wait: the game has no Link of ours now (it is making its player: Character "
                        "Select's swap, a load or an age change); asked once it has one");
                }
                return std::nullopt;
            }
            if (link_wait_said_) {
                link_wait_said_ = false;
                Say("creates go on: our Link is there again");
            }
            // Row 469 step 7: a body the module holds (SetCreatesHeld) is not asked for at all; asked at once when
            // the hold ends (retry_ms stays due). Said once a run.
            if (CreateHeld(t->actor)) {
                if (!held_said_) {
                    held_said_ = true;
                    Say(std::string("bodies held (") + CreatesHeldWhy() + "): players shown by name tag and fairy");
                }
                slot.retry_ms = now_ms;
                return std::nullopt;
            }
            // fix-puppet-stray-storm-low-memory-0152: a slot whose create failed twice in a row (kMemoryHoldFails) is not
            // asked again while the PC is nearly out of memory: each try allocates and frees a whole body. Shown as a not-made puppet is (name tag
            // and fairy); asked at once when memory is back, within kRetryMs in a new scene or session. A body's first
            // two creates still go (a real Player's fallback puppet too): a tight but working PC shows its players.
            if (t->actor != slot.actor_name) slot.fails_in_row = 0;  // another body: its own count
            if (MemoryHold(slot)) {
                slot.retry_ms = now_ms;
                return std::nullopt;
            }
            // fix-create-oom-crash-0144: the scene's create gate (a state-4 drop's back-off, one heavy create in
            // flight, a donor after its player's own body); a heavy body that passes holds the gate's claim.
            if (CreateGateWait(slot, *t, now_ms)) {
                return std::nullopt;
            }
            // fix-crash-as-custom-param-0144: a Player-effect body is made only when the game's ELinkUserCreate heap
            // has room for its effect user (else the game's own setup writes through NULL); else it waits, retried.
            if (ELinkRoomWait(slot, *t, guest, now_ms)) {
                create_gate_->Release(this, slot.number);
                return std::nullopt;
            }
            // fix-native-adopt-freeze-cause-0144: never a real Player past kMaxNativeBodies (the game's main thread hung
            // after the take of a 5th). The Planner keeps to it; this covers its lag (a body still being deleted, a seat
            // that just joined): the slot waits, retried each frame, no create and so no native timeout counted.
            if (CoopNativePlayer::IsPlayerActor(t->actor)) {
                if (const std::size_t bodies = NativeBodies(); bodies >= kMaxNativeBodies) {
                    if (native_cap_said_.insert(slot.number).second) {
                        Say("P" + std::to_string(slot.number) + ": its real Link (" + t->actor + ") waits: " +
                            std::to_string(bodies) + " real Links of other players are in the game, which holds at most " +
                            std::to_string(kMaxNativeBodies));
                    }
                    slot.retry_ms = now_ms;
                    return std::nullopt;
                }
                native_cap_said_.erase(slot.number);
            }
            auto c = Create(slot, *t, guest);
            if (!c) create_gate_->Release(this, slot.number);
            if (c) {
                if (CoopStandIn::IsStandIn(slot.actor_name) && slot.number < standin_meter_.size()) {
                    standin_meter_[slot.number].Created(now_ms);
                }
                // (a pack body of an age: Decide's why too, so a stand-in -> puppet line says the phase 2 re-ask)
                NoteBody(slot.number, CoopStandIn::BodyOf(slot.actor_name), slot.actor_name,
                         CoopStandIn::IsStandIn(slot.actor_name)
                             ? StandInDecide(CoopStandIn::IsAdult(slot.actor_name)).why
                         : CoopStandIn::IsPackBodyOf(slot.actor_name, false) ? StandInDecide(false).why
                         : CoopStandIn::IsPackBodyOf(slot.actor_name, true)  ? StandInDecide(true).why
                                                                             : std::string());
                slot.since_ms = now_ms;
                slot.since_frame = frames_;
                slot.made_wait_said = false;
                slot.wait_said = false;
            }
            return c;
        }
        return std::nullopt;
    case Phase::creating:
        if (slot.take || slot.drop) {
            Call c;
            c.x[0] = slot.request;
            if (slot.take) {
                c.function = input_.main_base + addr::kTakeCreated;
                c.x[1] = 1;
                pending_ = Pending::take;
            } else {
                c.function = input_.main_base + addr::kDropCreate;
                pending_ = Pending::drop;
            }
            return c;
        }
        return std::nullopt;
    case Phase::live:
        if (input_.scene.empty() || slot.actor == 0) {
            return std::nullopt;  // loading: wait and see what is left
        }
        if (t != nullptr) {
            slot.missing_ms = 0;
        } else if (input_.scene == slot.scene) {
            if (slot.missing_ms == 0) {
                slot.missing_ms = now_ms;
            }
            if (now_ms - slot.missing_ms < kLeaveGraceMs && slot.number < kDonorBase) {
                return std::nullopt;  // maybe a hiccup: keep it a moment
            }
        }
        // design-no-pack-visible-players-0143: a stand-in has no call of ours but its delete (StandInNext).
        if (CoopStandIn::IsStandIn(slot.actor_name)) return StandInNext(slot, t, now_ms);
        AfterLiftFrame(slot, t, now_ms);  // row 408: a lift over: lift_fresh (a hidden spare swapped in, FreshCopies)
        // carry-fable S2: our real Link rides the seat on the copy of the player carrying it; a copy that goes
        // (deleted, re-made, its player gone) lets it off first.
        if (!slot.native) {
            // (row 445: a PvP mode swap under way keeps this actor drawn until its spare is swapped in: not going yet)
            const bool going = !KindSwapping(slot) &&
                               (t == nullptr || t->actor != slot.actor_name || input_.scene != slot.scene || slot.remake);
            if (auto c = SeatRideCall(slot, guest, going)) return c;
            // Off and unbound first (asked again): never a delete under a Rider that is pending or riding (P0).
            if (going && slot.seat_ride.HoldsDelete()) return std::nullopt;
            // design-form-grab step 2b (off by default): this player's Link copy rides the form holding them.
            if (auto c = GrabRideCall(slot, guest, going)) return c;
            if (going && slot.grab_ride.HoldsDelete()) return std::nullopt;
        } else if (RemoteNative(slot)) {
            // design-epona-native-seat-0144 P3 (LICHII_COOP_HORSE_SEAT): this player's real Player rides its horse copy
            // (design-epona-p4-fail-0144 P3: only it has a Rider, no pack puppet does); one that goes gets off first
            // (never a delete under a pending or riding Rider, bounded).
            const bool going = !KindSwapping(slot) &&
                               (t == nullptr || t->actor != slot.actor_name || input_.scene != slot.scene || slot.remake);
            if (auto c = HorseRideCall(slot, guest, going)) return c;
            if (going && slot.horse_ride.HoldsDelete()) return std::nullopt;
        }
        // Phase 4: a copy lifted by our Link or holding something keeps its plain or _Pvp actor until that
        // ends; the re-make would drop what it carries (CoopPvpNative::RemakeNow).
        // Row 445: a PvP mode change (downed / up again) keeps this actor drawn while its spare is made (FreshCopies).
        if (!PvpHold(slot, t, input_.scene) && !KindSwapping(slot) && (t == nullptr || t->actor != slot.actor_name ||
                                                 input_.scene != slot.scene || slot.remake)) {
            // fix-phantom-ganon-rally-0152: a boss aims at this copy: he goes at another player first (coop_aim_leave.h).
            if (slot.native && input_.scene == slot.scene &&
                CoopAimLeave::TheLeaving().Hold(slot.actor, CoopAimLeave::NowMs())) {
                return std::nullopt;
            }
            // design-ocarina-songs-heard: its player's long Ocarina sounds stop before the copy goes (they play on
            // the game-wide Ocarina user, not on the copy: they would outlive it). Asked again until none sounds.
            if (auto c = OcarinaLongCall(slot, nullptr, guest, now_ms)) return c;
            // lift-model: a copy our Link's Lifter holds is let go by the game before it is deleted.
            if (LetGoFirst(slot, guest, false, "deleted")) {
                return LetGoCall(slot);  // (the delete is asked again on a later frame)
            }
            if (ThirdLetGoFirst(slot, "deleted")) {
                return std::nullopt;  // a carrier's Lifter lets go first (ThirdHoldCall); the delete is asked again
            }
            // lift-model-b step 2: a carrier's real Player lets go of the donor (and its link) before it goes.
            if (slot.native && (slot.third_carried != 0 || slot.third_hold.Bound())) {
                // Row 448: not inside our own event (its let-go is the call that crashed in a scene exit): the delete
                // is asked again after it.
                if (input_.local_event) return std::nullopt;
                if (auto c = ThirdHoldCall(slot, guest, true)) return c;
            }
            // Row 414: and of the object it holds for its player (the game's own drop) before it goes.
            if (slot.native && (slot.object_actor != 0 || slot.object_hold.Bound())) {
                if (auto c = ObjectHoldCall(slot, guest, nullptr, true)) return c;
            }
            // Its actor goes: not live from here, so the slot loop forgets its third-carry state (ForgetThirdCarry);
            // CarrierHolds already needs a live slot.
            // Row 423: a real Player is drawn off on this frame (NativeHide: draw bits, gear, shadow). From this frame
            // its donor stands in (NativeReady needs a live slot), while the game removes the old body only frames
            // later: drawn until then, it was a second model beside the donor (a PvP-mode or gear remake, a delete).
            if (slot.native && !slot.native_hidden) NativeHide(slot, guest);
            slot.missing_ms = 0;
            Call c;
            c.function = input_.main_base + addr::kRequestDelete;
            c.x[0] = slot.actor;
            c.x[1] = 0;
            slot.phase = Phase::deleting;
            slot.since_ms = now_ms;
            pending_ = Pending::remove;
            return c;
        }
        if (slot.native) {
            // A real Player: the game runs it from its player's input; our only calls are its gravity scale when
            // it is parked or shown again (row 11 animations), the setter when it was put back on its player's
            // place this frame (NewFrame), and (looks G3) for another player's real Player their gear. The game
            // made it wearing OUR save's sword, shield, tunic, boots and gauntlets (its EquipmentUser reads our
            // PlayerStatus.Equip* once, as a puppet's does; gear-refused-0130: patch 0058 skips that for it,
            // DressedByUs); it now wears theirs with the same equip call and
            // the same rules as its donor, so the two wear the same pieces and CoopNativeLook::Copy matches them
            // piece for piece. A local co-op player's real Player is the game's own: never equipped by us.
            if (slot.number < kDonorBase && PlayerOf(slot.number) < 32) {  // row 414 step 2 (ObjectHoldReady)
                const std::uint32_t bit = std::uint32_t{1} << PlayerOf(slot.number);
                if (slot.native_parked) {
                    g_hold_ready.fetch_and(~bit, std::memory_order_relaxed);
                } else {
                    g_hold_ready.fetch_or(bit, std::memory_order_relaxed);
                }
                // Row 511 G1: whether this real Player's Lifter reads (parked is fine: it waits for its unpark,
                // CarrierReady): a lift of our Link by this player is answered yes only then (Victim::Ask).
                namespace ba = CoopBossNative::addr;
                std::uint64_t table = 0, lifter = 0;
                const bool lifter_read = ReadValue(guest, slot.actor + ba::kActorComponents, table) && table != 0 &&
                                         ReadValue(guest, table + CoopLiftPlayer::held::kComponentLifter, lifter) &&
                                         lifter != 0;
                g_carrier_here[PlayerOf(slot.number)].store(
                    static_cast<std::uint8_t>(lifter_read ? CoopLiftPlayer::CarrierHere::ready
                                                          : CoopLiftPlayer::CarrierHere::no_lifter),
                    std::memory_order_relaxed);
            }
            // Row 510 F3: does a walking real Player copy step on this game (no debug switch; once per copy). Here, in
            // the real Player's branch (it returns below: review-fix-511 CHANGES 1), shown and not parked.
            if (slot.number < kDonorBase && !slot.native_parked &&
                slot.steps_watch.Frame(slot.actor,
                                 t != nullptr && t->show != Show::hide && t->anim && t->anim->name == "Move", now_ms)) {
                const std::uint64_t user = CoopPuppetSound::SoundUser(guest, slot.actor);
                std::string relayed;  // row 510: what of it we started from their game (HeardCall), to tell its own apart
                for (const auto& s : slot.link_sound.started) {
                    if (!s.name.empty()) relayed += (relayed.empty() ? "" : ",") + s.name;
                }
                Say(CoopPuppetSound::StepsLine(slot.number, user,
                                               user != 0 ? CoopPuppetSound::UserName(guest, user) : std::string(),
                                               user != 0 ? CoopPuppetSound::Playing(guest, user) : std::string(),
                                               relayed));
            }
            // design-epona-p4-fail-0144 P3: the link cell is the horse's while bound (no hold of its Lifter), and nothing
            // is worn, posed or moved on it while its mount is on the way.
            const bool on_seat = slot.horse_ride.Bound();
            if (on_seat && !slot.horse_mounted && !slot.horse_gave_up) return std::nullopt;
            if (!on_seat) {
                if (auto c = ThirdHoldCall(slot, guest, false)) return c;  // lift-model-b step 2
            }
            if (auto c = ThrowFlyCall(slot, guest)) return c;  // throw-c: our thrown Link's mover, once a frame
            if (!on_seat) {
                if (auto c = ObjectHoldCall(slot, guest, t, false)) return c;  // row 414
            }
            if (auto c = CarrierPoseCall(slot, t, guest)) return c;     // lift-anim-0131 order 2
            if (auto c = NativeGravity(slot, guest)) return c;
            if (auto c = NativeStill(slot, guest)) return c;  // sweep-fix-a A2: after gravity 0, before the setter
            if (auto c = HorsePoseCall(slot, t, guest, now_ms)) return c;  // rca-epona-seat-rider-floats-0144
            if (slot.body_move) return Move(slot, guest);
            if (!RemoteNative(slot) || t == nullptr) return std::nullopt;  // a local co-op player's: its own game's
            if (auto c = Equip(slot, *t, guest, now_ms)) return c;
            // design-native-copies-default-0144 P3: their pieces in hand and their lit stick's flame on their real
            // Player, with the puppet's own calls (Hold: the game's change state; CoopPuppetFlame). Hold runs parked
            // too, so a piece is in hand before the body is shown (the Planner shows it walking with the piece out only
            // once it is: NativeInHand); the flame burns only while this body is the one drawn.
            NativeGearStep(slot, *t, now_ms);
            if (auto c = Hold(slot, *t, guest, now_ms)) return c;
            if (t->lit || slot.flame.on || slot.flame.next != CoopPuppetFlame::State::Step::none) {
                if (auto c = CoopPuppetFlame::Next(slot.flame, t->lit.value_or(0), t->drawn.value_or(0),
                                                   TargetDrawn(*t) && !slot.native_parked, guest, input_.main_base,
                                                   slot.actor, slot.block, "P" + std::to_string(slot.number),
                                                   [this](const std::string& line) { Say(line); })) {
                    pending_ = Pending::flame;
                    return c;
                }
            }
            // design-trial-weapon-looks-0144 P3: their Trial weapon looks, the pack's key on the piece's own effect user
            // (a picture only; coop_puppet_flame.h). An older sender (no look) wears none.
            if (t->look || CoopPuppetFlame::LooksBusy(slot.looks)) {
                if (auto c = CoopPuppetFlame::NextLooks(slot.looks, t->look.value_or(0), t->drawn.value_or(0),
                                                        TargetDrawn(*t) && !slot.native_parked, guest, input_.main_base, slot.actor,
                                                        slot.block, "P" + std::to_string(slot.number),
                                                        [this](const std::string& line) { Say(line); })) {
                    pending_ = Pending::look;
                    return c;
                }
            }
            if (auto c = OcarinaLongCall(slot, t, guest, now_ms)) return c;  // design-ocarina-songs-heard
            if (auto c = AuraCall(slot, *t, guest, now_ms)) return c;  // design-trial-upgrade-aura-0144 P2
            // Row 510: their sounds and effects on their real Player while it is shown, as on a puppet (HeardCall); a
            // parked one plays none (their donor stands in and is heard), and their Navi's keys stay on this, their
            // own slot, either way (NaviKeysCall).
            if (t->show != Show::hide) {
                if (!slot.native_parked) {
                    if (auto c = HeardCall(slot, *t, guest, now_ms)) return c;
                } else if (auto c = CoopLinkSound::StopAll(slot.link_effect, input_.main_base, slot.block)) {
                    pending_ = Pending::link_effect;
                    return c;
                }
                return NaviKeysCall(slot, guest, now_ms);
            }
            // Phase 4: a hidden body's note goes back to rest (shown again, the bend is put on again).
            if (auto c = CoopPuppetSound::PitchCall(slot.sound, 0, 0, input_.main_base, slot.block, now_ms)) {
                pending_ = Pending::sound;
                return c;
            }
            if (auto c = CoopLinkSound::StopAll(slot.link_effect, input_.main_base, slot.block)) {
                pending_ = Pending::link_effect;
                return c;
            }
            return std::nullopt;
        }
        // lift-model: the game's own let-go of a copy our Link's Lifter still holds goes first (LetGoFirst).
        if (auto c = LetGoCall(slot)) {
            return c;
        }
        // A copy with a body: the setter owed for the place written this frame goes before every other call
        // of this slot (a sound, a piece, an animation can wait a frame; a body left a frame behind its
        // picture is a wall where nobody is). Not while our Link holds the copy (phase 3).
        if (slot.body_move && !ThirdHeld(slot) &&
            !(g_watch_places.load(std::memory_order_relaxed) &&
              ((g_game_holds.load(std::memory_order_relaxed) == PlayerOf(slot.number) &&
                CoopLiftPlayer::LiftKeyed(slot.number, slot.native, slot.actor_name)) ||
               slot.lift_yield.Yielding()))) {
            if (auto c = Move(slot, guest)) {
                return c;
            }
        }
        // The player's Ocarina notes (issue 152), and with LICHII_COOP_DEBUG_ANIM
        // what the puppet's sound user plays (issue 131).
        // Not only in show: A playing is an event on A, so B holds the puppet (still,
        // seen) the whole song; the notes must sound then too.
        if (VoiceLines() && CoopLinkSound::OurUser() != our_user_named_) {
            // Row 319: our own Link's sound user and the name it was made with (the mod's voice hook changes the
            // archive list it loads, not this name: the run compares it with the puppets' lines).
            our_user_named_ = CoopLinkSound::OurUser();
            Say("our sound user " + Hex(our_user_named_) + " is '" +
                (our_user_named_ != 0 ? CoopPuppetSound::UserName(guest, our_user_named_) : std::string()) + "'");
        }
        // design-ocarina-songs-heard: their songs played back (stopped while hidden or far, so before the show test).
        if (auto c = OcarinaLongCall(slot, t, guest, now_ms)) return c;
        if (auto c = AuraCall(slot, *t, guest, now_ms)) return c;  // design-trial-upgrade-aura-0144 P2 (hidden: killed)
        if (t->show != Show::hide) {
            if (auto c = HeardCall(slot, *t, guest, now_ms)) return c;
            if (auto c = NaviKeysCall(slot, guest, now_ms)) return c;
        } else if (auto c = CoopPuppetSound::PitchCall(slot.sound, 0, 0, input_.main_base, slot.block, now_ms)) {
            // Phase 4: a hidden puppet's note goes back to rest (shown again, the bend is put on again).
            pending_ = Pending::sound;
            return c;
        } else if (auto c = CoopLinkSound::StopAll(slot.link_effect, input_.main_base, slot.block)) {
            // design-nayru-puppet: a hidden body plays no Link effect (the body shown carries the held ones).
            pending_ = Pending::link_effect;
            return c;
        }
        if (auto c = Dress(slot, *t, guest, now_ms)) {
            return c;
        }
        if (auto c = Equip(slot, *t, guest, now_ms)) {
            return c;
        }
        if (auto c = Hold(slot, *t, guest, now_ms)) {
            return c;
        }
        // Issue 248: their lit stick's flame, the game's own effect on the puppet's piece
        // (a picture only; coop_puppet_flame.h). Only for a player who sent lit bits.
        if (t->lit || slot.flame.on || slot.flame.next != CoopPuppetFlame::State::Step::none) {
            if (auto c = CoopPuppetFlame::Next(slot.flame, t->lit.value_or(0), t->drawn.value_or(0),
                                               TargetDrawn(*t), guest, input_.main_base, slot.actor,
                                               slot.block, "P" + std::to_string(slot.number),
                                               [this](const std::string& line) { Say(line); })) {
                pending_ = Pending::flame;
                return c;
            }
        }
        // design-trial-weapon-looks-0144 P3: their Trial weapon looks, the pack's key on the piece's own effect user
        // (a picture only; coop_puppet_flame.h). An older sender (no look) wears none.
        if (t->look || CoopPuppetFlame::LooksBusy(slot.looks)) {
            if (auto c = CoopPuppetFlame::NextLooks(slot.looks, t->look.value_or(0), t->drawn.value_or(0),
                                                    TargetDrawn(*t), guest, input_.main_base, slot.actor,
                                                    slot.block, "P" + std::to_string(slot.number),
                                                    [this](const std::string& line) { Say(line); })) {
                pending_ = Pending::look;
                return c;
            }
        }
        // Row 268: held too (their cutscene). Navi's physics body undoes a plain write of her place in any
        // show; without the setter in hold her body stayed where the last hide parked it (500 m down) and
        // pulled her back each frame against our write: a tug of war, a 'snap ~500 m (warp)' line a frame.
        if (matrix_call_ && !ThirdHeld(slot) &&
            !(g_watch_places.load(std::memory_order_relaxed) &&
              ((g_game_holds.load(std::memory_order_relaxed) == PlayerOf(slot.number) &&
                CoopLiftPlayer::LiftKeyed(slot.number, slot.native, slot.actor_name)) ||
               slot.lift_yield.Yielding()))) {
            if (auto c = Move(slot, guest)) {
                return c;
            }
        }
        if (pose_copy_ && BodyTakesPose(slot.actor_name) &&
            PoseNumberOf(slot.number, slot.shown != Show::hide) != 0 &&  // row 376: a drawn donor: its player's
            CoopPose::Drives(PoseNumberOf(slot.number, slot.shown != Show::hide), now_ms) &&
            CoopPose::Writes(PoseNumberOf(slot.number, slot.shown != Show::hide), now_ms)) {
            // The pose copy moves it. puppet-anim (#36/#41): what the slot last played is
            // forgotten, so when the copy stops (poses stop, or come for another skeleton)
            // their current command is played again at once, not an old one left on.
            // Row 384 part 2 (CoopCarriedPose::UnderPose): a carry pose the AS was last told is kept until their
            // command leaves the carry, then that command is played once (Animate below), so the AS lets go of it.
            // Row 399: the replay's frame set and partial-slot syncs (Animate's next steps) are run too (finish).
            const bool owed = slot.carry_replay && (slot.frame_to_set.has_value() || slot.sync_next > 0);
            if (!owed) slot.carry_replay = false;
            // Row 400/402: after a carry the AS follows its player's commands (UnderPose following) for good: no time
            // window, so it is never left on the clip it played when the window ended (rc7 A 9337/9347 'DamageS').
            const bool following = slot.carry_follow;
            const auto under = CoopCarriedPose::UnderPose(
                slot.anim_name, t->anim ? std::string_view(t->anim->name) : std::string_view(), owed, following);
            if (under == CoopCarriedPose::UnderPoseCopy::forget) slot.anim_name.clear();
            // (shown only: a hold freezes the AS at its frame, a hidden copy plays nothing; both keep it for later)
            if ((under != CoopCarriedPose::UnderPoseCopy::replay && under != CoopCarriedPose::UnderPoseCopy::finish) ||
                t->show != Show::show) {
                return std::nullopt;
            }
            if (under == CoopCarriedPose::UnderPoseCopy::finish) {
                if (auto c = Animate(slot, *t, guest, now_ms)) return c;
                slot.carry_replay = false;  // all done: the pose copy alone again, the name forgotten as before
                if (!following) slot.anim_name.clear();  // (row 400: while it follows, the name is what it plays)
                return std::nullopt;
            }
            const std::string left = slot.anim_name;
            auto c = Animate(slot, *t, guest, now_ms);
            if (c) slot.carry_replay = true;
            if (c) slot.carry_follow = true;
            if (c) Say("P" + std::to_string(slot.number) + " carry over: its AS leaves '" + left + "' for '" +
                       (t->anim ? t->anim->name : std::string()) + "'" +
                       (following ? std::string(" (following its player)") : std::string(" (the pose copy drives it again; "
                                                                                          "it follows its player from now on)")));
            return c;
        }
        if (auto c = Animate(slot, *t, guest, now_ms)) {
            return c;
        }
        // Row 307: a character's puppet no pose drives (above): its AS reads the player's walk/run variables
        // (coop_as_vars.h Writer). A Link puppet's pose copy shows the sender's blend already.
        // fix-carry-npc-horizontal-0144-2: not while carried (CoopLiftPlayer::held_probe::CopyTakesAsVars), one line
        // each way per carry.
        {
        const bool carried_now = CoopPose::AsShown(PlayerOf(slot.number));
        if (OwnSkeleton(slot.actor_name) && carried_now != slot.as_vars_carried) {
            slot.as_vars_carried = carried_now;
            Say("P" + std::to_string(slot.number) + " " + slot.actor_name +
                (carried_now ? ": carried: its player's AS variables (row 307) are not written while carried, as its "
                               "bones are not (its AS shows its player's command alone, as a Link copy's)"
                             : ": carry over: its player's AS variables (row 307) are written again"));
        }
        if (CoopLiftPlayer::held_probe::CopyTakesAsVars(OwnSkeleton(slot.actor_name), carried_now)) {
            const auto read = [&guest](std::uint64_t a, void* out, std::size_t n) { return guest.Read(a, out, n); };
            const auto write = [&guest](std::uint64_t a, const void* in, std::size_t n) {
                return guest.Write(a, in, n);
            };
            if (auto ask = slot.as_vars.Next(read, write, slot.actor, slot.block, t->as_vars, frames_)) {
                Call c;
                c.function = ask->function;
                c.x[0] = ask->x0;
                c.x[1] = ask->x1;
                c.x[2] = ask->x2;
                c.s0 = ask->s0;
                pending_ = Pending::as_var;
                return c;
            }
        }
        }
        return std::nullopt;
    default:
        return std::nullopt;
    }
}

// Whether a create now would be drawn. Made while the game loads a scene
// (the scene is readable, the camera is gone), a puppet reaches state 4 but
// never shows until it is made again (Alex's two-player run, 2026-11-09:
// B created P1 at 37.1 s, its loading screen ran 36.8 to 40.2 s).
bool Director::Drawn(const Slot& slot, std::uint64_t now_ms) const {
    if (!input_.camera) {
        return true;  // nothing to go by
    }
    const std::uint64_t since = input_.drawn_since_ms;
    if (since == 0 || now_ms < since || now_ms - since < kDrawnMs) {
        return false;
    }
    const std::uint64_t change = std::max(scene_since_ms_, slot.lost_ms);
    return since > change || now_ms - change >= kSteadyMs;
}

namespace {
constexpr std::uint64_t kELinkWaitMs = 1000;      // a waiting body's next heap read
constexpr std::uint64_t kELinkWaitSayMs = 30000;  // its wait line again at most this often
constexpr std::uint64_t kELinkLineMs = 1000;      // the heap line before creates at most this often
}  // namespace

int Director::LivePlayerEffectBodies() const {
    int n = 0;
    for (const auto& s : slots_) {
        if (s.actor != 0 && (s.phase == Phase::creating || s.phase == Phase::live) &&
            CoopELinkHeap::IsPlayerEffectActor(s.actor_name)) {
            ++n;
        }
    }
    return n;
}

// fix-create-oom-crash-0144: true while this create waits at the scene's gate (coop_create_gate.h). A heavy body (a
// Player-effect body: puppet copy or real Player copy; or a Navi look copy) that may go holds the gate's claim until it is
// answered (Next gives it back), so never two heavy creates are in flight; a donor's heavy body is asked after its
// player's own heavy body is live (or was missing for kDonorAfterOwnMs), so a remote player in a full scene costs one
// heavy actor, not two at once. While the own body waits for room in the effect heap the donor waits too, however long:
// it would take that very room, and the real Player could then never be made.
bool Director::CreateGateWait(Slot& slot, const Target& target, std::uint64_t now_ms) {
    // fix-regress-lichii-0144: players' bodies before Navi looks: a player's body that waits here keeps a look copy from
    // taking the claim (CoopCreateGate::kPlayerFirstMs).
    const bool player_body = CoopELinkHeap::IsPlayerEffectActor(target.actor);
    // (not while its ELinkUserCreate heap wait runs: that body asks nothing then, so a look copy may go meanwhile and a
    // player whose body cannot fit is still shown by Navi)
    const auto heavy = [](std::string_view name) {
        return CoopELinkHeap::IsPlayerEffectActor(name) || IsLookCopy(name);
    };
    const Target* behind = nullptr;   // its player's own body, which this donor waits for
    if (const std::uint8_t player = PlayerOf(slot.number); player != slot.number && heavy(target.actor)) {
        for (const auto& own : slots_) {
            if (own.number != player) continue;
            const Target* own_target = Wanted(player);
            if (own_target != nullptr && heavy(own_target->actor) && own.phase != Phase::live &&
                (StillAwaited(own, now_ms) || (own.phase == Phase::idle && own.elink_wait_said_ms != 0))) {
                behind = own_target;
            }
        }
    }
    // (nor while it is held behind that body: it asks nothing then either)
    if (player_body && behind == nullptr && now_ms >= slot.elink_wait_until) create_gate_->WantPlayerBody(now_ms);
    if (create_gate_->WaitLeft(input_.scene, now_ms) != 0) return true;  // (said with the drop that began it)
    if (!heavy(target.actor)) return false;
    if (behind != nullptr) {
        if (!slot.donor_wait_said) {
            slot.donor_wait_said = true;
            Say("P" + std::to_string(slot.number) + ": " + target.actor + " waits for P" +
                std::to_string(PlayerOf(slot.number)) + "'s own body (" + behind->actor + ") to be live first");
        }
        return true;
    }
    slot.donor_wait_said = false;
    return !create_gate_->Claim(this, slot.number, now_ms, !player_body);
}

bool Director::ELinkRoomWait(Slot& slot, const Target& target, Guest& guest, std::uint64_t now_ms) {
    namespace eh = CoopELinkHeap;
    if (!eh::IsPlayerEffectActor(target.actor)) return false;
    if (now_ms < slot.elink_wait_until) return true;
    if (elink_need_ == 0) elink_need_ = eh::kNeedDefault;
    const eh::Reading heap =
        eh::Read([&guest](std::uint64_t a, void* out, std::size_t n) { return guest.Read(a, out, n); }, input_.main_base);
    // The body that SHOWS this player (its own slot, or its donor standing in, wanted shown) vs a hidden one (a parked
    // donor, a fresh spare, one made parked): the hidden one leaves the last user's room to the shown one.
    const std::uint8_t player = PlayerOf(slot.number);
    const eh::BodyKind kind = player != slot.number       ? eh::BodyKind::donor
                              : slot.number < kDonorBase ? eh::BodyKind::own
                                                         : eh::BodyKind::spare;
    const bool shown = eh::LastRoom(kind, target.show != Show::hide,
                                    kind == eh::BodyKind::donor && OwnBodyToCome(player, now_ms));
    const std::string who = "P" + std::to_string(slot.number) + ": ";
    const std::string body = target.actor + (shown ? " (shown)" : " (hidden)");
    const std::string line = eh::Line(heap, elink_need_, LivePlayerEffectBodies());
    switch (eh::Decide(heap, shown, elink_need_)) {
    case eh::Verdict::wait:
        slot.elink_wait_until = now_ms + kELinkWaitMs;
        slot.retry_ms = now_ms;  // asked again as soon as the wait ends
        if (slot.elink_wait_said_ms == 0 || now_ms - slot.elink_wait_said_ms >= kELinkWaitSayMs) {
            slot.elink_wait_said_ms = now_ms;
            Say(who + line + ": " + body + " waits for room (no create into a full heap)");
        }
        return true;
    case eh::Verdict::unknown:
        if (!elink_unknown_said_) {
            elink_unknown_said_ = true;
            Say(who + line + ": creates are not held on it this run");
        }
        slot.elink_free_before = 0;
        slot.elink_wait_said_ms = 0;   // (it waits no more)
        return false;
    case eh::Verdict::make:
        break;
    }
    if (slot.elink_wait_said_ms != 0) {
        Say(who + line + ": " + body + " has room now");
        slot.elink_wait_said_ms = 0;
        elink_said_ms_ = now_ms;
    } else if (elink_said_ms_ == 0 || now_ms - elink_said_ms_ >= kELinkLineMs) {
        elink_said_ms_ = now_ms;
        Say(who + line + ", create " + body);
    }
    slot.elink_free_before = heap.free;
    return false;
}

bool Director::OwnBodyToCome(std::uint8_t player, std::uint64_t now_ms) const {
    for (const auto& s : slots_) {
        if (s.number == player || s.number == 0 || s.number >= kDonorBase || s.phase == Phase::live) continue;
        const Target* t = Wanted(s.number);
        if (t == nullptr || t->show == Show::hide || !CoopELinkHeap::IsPlayerEffectActor(t->actor)) continue;
        if (StillAwaited(s, now_ms)) return true;
    }
    return false;
}

void Director::LookRoomStep(Guest& guest, std::uint64_t now_ms) {
    namespace eh = CoopELinkHeap;
    if (input_.scene.empty() || now_ms - look_room_ms_ < kELinkWaitMs) return;
    look_room_ms_ = now_ms;
    const auto busy = [](std::uint8_t n, const Target& t) { return CopyBusy(n, t); };
    std::uint8_t waits = 0;   // a player whose shown body waits for room: their own, or the donor that stands in
    for (const auto& s : slots_) {
        const Target* t = Wanted(s.number);
        if (t == nullptr || t->show == Show::hide || s.phase != Phase::idle || s.elink_wait_said_ms == 0) continue;
        const std::uint8_t n = PlayerOf(s.number);
        const bool own = s.number >= 1 && s.number < kDonorBase;
        // (a donor held to two rooms for another player's own body gets no room this way)
        if (own || (n != s.number && !OwnBodyToCome(n, now_ms))) waits = n;
    }
    if (waits != 0) {
        for (const auto& d : slots_) {
            const std::uint8_t n = PlayerOf(d.number);
            if (n == d.number || d.phase != Phase::live || !eh::IsPlayerEffectActor(d.actor_name)) continue;
            const Target* own = Wanted(n);
            if (own == nullptr || own->donor.empty() || own->show != Show::hide || busy(n, *own)) continue;
            // By the look's own give-up: the donor and the real Player that wears its textures go together.
            NativeLookFailed(n, own->look_key, true);
            Say("P" + std::to_string(n) + ": not shown here: its look donor gives its room to P" + std::to_string(waits));
            return;   // (one at a time: the next only if that was not enough)
        }
        return;
    }
    // A try is two heavy creates. Not while the PC is nearly out of memory, and not in a scene where the game dropped a
    // create for want of memory (coop_create_gate.h): that player stays the plain copy until our next scene load.
    // (WaitLeft first: it makes the gate's count this scene's)
    if (memory_low_ || create_gate_->WaitLeft(input_.scene, now_ms) != 0 || create_gate_->DropsHere() != 0) return;
    eh::Reading heap;
    bool read = false;
    for (std::uint8_t n = 1; n < look_retry_.size(); ++n) {
        const bool waited = NativeLookWaited(n);
        const Target* t = waited ? Wanted(n) : nullptr;
        bool room = t != nullptr && eh::IsPlayerEffectActor(t->actor) && !input_.local_event && !busy(n, *t);
        if (room) {
            if (!read) {
                read = true;
                heap = eh::Read([&guest](std::uint64_t a, void* out, std::size_t size) { return guest.Read(a, out, size); },
                                input_.main_base);
            }
            room = eh::Decide(heap, t->show != Show::hide, elink_need_ != 0 ? elink_need_ : eh::kNeedDefault) !=
                   eh::Verdict::wait;
        }
        // (a player not wanted here is no Due: another director's, or gone)
        if (waited && t == nullptr) continue;
        if (!look_retry_[n].Due(waited, room, now_ms)) continue;
        Say("P" + std::to_string(n) + ": there is room: its real Player is tried again");
        NativeLookRetry(n);
        return;
    }
}

void Director::ELinkTook(Slot& slot, Guest& guest) {
    namespace eh = CoopELinkHeap;
    if (slot.elink_free_before == 0 || !eh::IsPlayerEffectActor(slot.actor_name)) return;
    const std::uint64_t before = slot.elink_free_before;
    slot.elink_free_before = 0;
    const eh::Reading heap =
        eh::Read([&guest](std::uint64_t a, void* out, std::size_t n) { return guest.Read(a, out, n); }, input_.main_base);
    if (!heap.ok) return;
    if (elink_need_ == 0) elink_need_ = eh::kNeedDefault;
    const std::uint64_t need = eh::Learn(elink_need_, before, heap.free);
    Say("P" + std::to_string(slot.number) + ": " + slot.actor_name + " live: ELinkUserCreate free " + eh::Kb(before) +
        " -> " + eh::Kb(heap.free) + (need != elink_need_ ? ", need now " + eh::Kb(need) : std::string()));
    elink_need_ = need;
}

std::optional<Call> Director::Create(Slot& slot, const Target& target, Guest& guest) {
    const std::uint64_t base = input_.main_base;
    std::uint64_t manager = 0;
    std::uint64_t create_default = 0;
    if (!ReadValue(guest, base + addr::kActorManagerPtr, manager) || manager == 0 ||
        !ReadValue(guest, base + addr::kGotCreateDefault, create_default)) {
        return std::nullopt;  // not set up yet
    }
    const std::uint64_t b = slot.block;

    // The create argument as SeqExecuteCreateActor (0x32bca10) fills it in
    // the middle of play, with our position and rotation (docs/puppet.md).
    // The preload walker's form (+0x48 = 0x10001, +0x98 = 0) is only taken
    // up while a scene loads: made later, its request stays in state 2.
    std::array<std::uint8_t, 0x100> arg{};
    const Vec3 scale{1.0f, 1.0f, 1.0f};
    // Row 423: a copy wanted hidden (a look donor, row 408's fresh spare, one kept out of sight in our cutscene) is made
    // where it is parked (kHideDrop under their place, Park), not at their place: the game draws a new actor where it
    // was made from the frame it is present (Phase::creating: slot.shown = show) until its first park; made at their
    // place it stood there, unposed, beside their drawn copy (rc11 owner A: P194 made at (-115.79, 97.28, 58.57), its
    // player's copy at (-115.22, 97.38, 58.36): two puppets for a moment). A real Player is not (its own Player code:
    // parked above, kNativeParkLift, by its own rule).
    Vec3 made_at = target.position;
    if (target.show == Show::hide && !CoopNativePlayer::IsPlayerActor(target.actor)) {
        made_at[1] -= kHideDrop;
    }
    std::memcpy(arg.data() + 0x00, made_at.data(), 12);
    std::memcpy(arg.data() + 0x0c, target.rotation.data(), 36);
    std::memcpy(arg.data() + 0x30, scale.data(), 12);
    std::memcpy(arg.data() + 0x40, &create_default, 8);
    arg[0x98] = 1;
    if (!guest.Write(b + block::kCreateArg, arg.data(), arg.size())) {
        return std::nullopt;
    }

    std::array<char, block::kNameCapacity> text{};
    std::memcpy(text.data(), target.actor.data(),
                std::min<std::size_t>(target.actor.size(), text.size() - 1));
    guest.Write(b + block::kNameText, text.data(), text.size());
    WriteValue(guest, b + block::kName, b + block::kNameText);
    WriteValue(guest, b + block::kName + 8, std::uint64_t{block::kNameCapacity});

    // A fresh handle slot each time, in case the manager still holds the last one.
    // Never a handle slot a late create still holds (Slot::Late).
    for (std::uint64_t i = 0; i < block::kHandleCount; ++i) {
        const std::uint64_t h = b + block::kHandles + 8 * slot.handle_index;
        if (std::none_of(slot.late.begin(), slot.late.end(), [&](const Slot::Late& l) { return l.handle == h; })) {
            break;
        }
        slot.handle_index = (slot.handle_index + 1) % block::kHandleCount;
    }
    slot.handle = b + block::kHandles + 8 * slot.handle_index;
    slot.handle_index = (slot.handle_index + 1) % block::kHandleCount;
    WriteValue(guest, slot.handle, std::uint64_t{0});

    Call c;
    c.function = base + addr::kCreate;
    c.x[0] = manager;
    c.x[1] = b + block::kName;
    c.x[2] = b + block::kCreateArg;
    c.x[3] = slot.handle;
    c.x[4] = 1;
    Abandon(slot, guest, 0, "a new one is made");  // never kept beside the new one
    slot.phase = Phase::creating;
    slot.actor = 0;
    slot.actor_name = target.actor;
    slot.native = CoopNativePlayer::IsPlayerActor(target.actor);
    if (slot.native) late_player_left_.store(true);  // SlotsSeen lists it from the next frame on: said until then
    slot.native_parked = false;
    slot.native_settling = false;  // row 381: a new actor has not fallen yet
    slot.native_settle_frames = 0;
    slot.native_hidden = false;
    slot.native_asleep = false;  // pickup-invis-fable: a new actor is run by the game
    slot.native_off_frames = slot.native_off_all = 0;
    slot.native_own_said.clear();
    slot.native_gravity = 1.0f;
    slot.native_gravity_said = Slot::kGravityUnknown;
    slot.native_gravity_again = 0;
    slot.native_park_at.reset();
    slot.native_no_cct = false;
    slot.native_still_owed = false;
    slot.native_still_no_said = false;
    slot.native_hid_bits = 0;  // row 353: a new actor: nothing of it hidden by us
    slot.native_hid_gear.clear();
    slot.native_hid_said = false;
    slot.native_shadow.reset();
    if (slot.native && slot.number >= 1 && slot.number <= coop::protocol::kMaxPlayers) {
        native_dressed_[slot.number].store(0, std::memory_order_relaxed);  // (a new actor wears no look yet)
        native_undressed_[slot.number].store(0, std::memory_order_relaxed);
    }
    // Decided per actor (a --puppet-pvp pack gives only its _Pvp copies a body), and all of the rule's
    // state starts again: the new actor is warped to its place, never "at rest" by the old one's.
    ResetBody(slot);
    slot.body = slot.number != 0 && !slot.native &&
                std::find(body_actors_.begin(), body_actors_.end(), target.actor) != body_actors_.end();
    slot.probe.Reset();
    slot.scene = input_.scene;
    slot.request = 0;
    slot.taken = 0;
    slot.vtable = 0;
    slot.take = slot.drop = false;
    slot.anim_name.clear();
    slot.ocarina_hand = {};  // a new puppet may reuse the old address
    CoopPuppetSound::MadeAgain(slot.sound);     // (so may its sound user: row 319 review)
    CoopLinkSound::MadeAgain(slot.link_sound);
    // owner5c U2 round 2: so is its Link effect Player. A remake (a scene load, a donor made again) at the old address
    // with its user at the old address kept the old body's assets (a freed asset emitted: nothing plays) and started
    // names (CarryNames: "started", never carried); only link_sound was told until now.
    CoopLinkSound::MadeAgain(slot.link_effect);
    // owner5c U2 round 3: and its held pieces' (the sword trail): the same per-actor/user cache. Abandon freed the old
    // pieces, so nothing of them still plays; want/piece stay. link_navi is left: the fairy is not made with the body.
    CoopLinkSound::MadeAgain(slot.link_piece);
    slot.steps_watch = {};  // row 510 F3 line: watched again for a copy made again at the old address
    slot.their_anim.clear();
    slot.anim_serial = 0;
    slot.frame_to_set.reset();
    slot.held_frame.reset();
    slot.smooth.Reset();
    slot.meter.Reset();
    slot.follow.Reset();
    slot.meter_skip = false;
    slot.sync_next = 0;
    slot.carry_replay = false;
    slot.carry_follow = false;
    slot.after_lift.Reset();   // (row 408: a new actor is the pre-lift state; no fresh copy owed)
    slot.release_left.Reset();   // (carry-smooth-0121: a new actor is no thrown copy)
    slot.lift_fresh = false;
    slot.fresh_frames = 0;
    slot.fresh_old = false;
    slot.worn = {};
    slot.in_hand = 0;
    slot.hold_known = 0;
    slot.hold_retry_ms = 0;
    slot.hold_fight_ms = {};
    slot.hold_fighting = 0;
    slot.hold_fighting_until_ms = 0;
    slot.hold_fights = 0;
    if (slot.number < kDonorBase) SetNativeInHand(slot.number, 0);   // (a new actor holds nothing yet)
    slot.hold_id = {};
    slot.far_since_ms = {};
    slot.rewear_tries = {};
    slot.equip_tries = {};
    slot.equip_retry_ms = {};
    slot.equip_tried = {};
    slot.stand_in_for = {};
    slot.undressed_tries = {};
    slot.undressed_ms = {};
    slot.undressed_made = {};
    slot.refused_since_ms = {};   // (a new actor: no reading of the old one's pieces carries over)
    slot.refused_for = {};
    slot.twin_since_ms = {};
    slot.replaced_rewear = {};
    slot.worn_ms = {};
    slot.remake = false;
    slot.off_since_ms = {};
    slot.unequip_refused = {};
    slot.boots_held_said = false;
    slot.head_show = false;
    slot.head_shown = false;
    slot.head_hair_back = false;
    slot.dressed.reset();   // (a new actor's model has its own colours)
    slot.dress_ms = 0;
    CoopPuppetFlame::Forget(slot.flame);  // its pieces go with the old actor
    CoopPuppetFlame::ForgetLooks(slot.looks);
    slot.aura.Forget();                   // (its leaves too: started again on the new body)
    pending_ = Pending::create;
    return c;
}

namespace {
// Looks G3: where the live byte of our save's Bool that the game's boots equip sets when it is false is
// (addr::kBootsWriteFlag). nullopt when it cannot be found (no manager yet): then no co-op boots.
// The guest as the host library's read-only GameMemory (GameFlags, PlayerReader).
struct GuestMemory final : coop::host::GameMemory {
    Guest& g;
    std::uint64_t base;
    GuestMemory(Guest& guest_in, std::uint64_t base_in) : g(guest_in), base(base_in) {}
    std::uint64_t main_base() const override { return base; }
    bool read(std::uint64_t address, std::span<std::uint8_t> out) override {
        return g.Read(address, out.data(), out.size());
    }
};
// `why` (row 529, design-fix-522 4d): when not found, the reason for the log line (manager, Bool table, probe).
std::optional<std::uint64_t> BootsLiveByte(Guest& guest, std::uint64_t main_base, std::string* why = nullptr) {
    GuestMemory memory(guest, main_base);
    coop::host::GameFlags flags(memory);
    const std::optional<std::uint64_t> at = flags.bool_live_address(addr::kBootsWriteFlag);
    if (!at && why != nullptr) *why = flags.bool_live_why(addr::kBootsWriteFlag);
    return at;
}

// The state the equip call is given (issue 91, puppet-looks): 2 (worn put
// away, as the GameData path wears a sword or a tunic) for every piece but
// the mask, which gets 1. Through the GameData path (state 2) the game drew
// no mask even on the player's own Link (wear-masks 20261110-155536), and the
// call keeps the state per kind (eu + 0x12d4 + 8 * kind: {1, state}) for
// when the piece is made. LICHII_COOP_HEAD_STATE=2 goes back to 2.
std::uint64_t EquipState(std::uint32_t kind) {
    static const std::uint64_t head = [] {
        const char* v = std::getenv("LICHII_COOP_HEAD_STATE");
        return v != nullptr && std::string_view(v) == "2" ? std::uint64_t{2} : std::uint64_t{1};
    }();
    return kind == addr::kArmorKindFirst ? head : std::uint64_t{2};
}

// The eight equipment slots of an actor's EquipmentUser, for the debug log:
// for each slot that holds a piece its id, actor, state, place (height over
// the wearer and distance on the ground), the request byte, and the slot
// record's in-hand byte and flags (u32 at +0xa0: "put away" 0xe34c70 sets
// 0x800, "in hand" 0x6b6820 clears it; read from the dump, not run).
// A piece's turn in its wearer's frame (wearer rotation transposed times the
// piece's), its three rows to one decimal, for the debug log: a held piece
// at the same place but turned another way than on the player's own Link
// shows here (held-sword: a sword in the hand not seen, an Ocarina upside down).
std::string TurnText(Guest& guest, std::uint64_t wearer, std::uint64_t piece) {
    std::array<float, 9> w{};
    std::array<float, 9> p{};
    if (!ReadValue(guest, wearer + addr::kActorRotation, w) ||
        !ReadValue(guest, piece + addr::kActorRotation, p)) {
        return " turn ?";
    }
    std::string text = " turn";
    for (int r = 0; r < 3; ++r) {
        for (int c = 0; c < 3; ++c) {
            float v = 0.0f;
            for (int k = 0; k < 3; ++k) {
                v += w[k * 3 + r] * p[k * 3 + c];
            }
            char n[16];
            std::snprintf(n, sizeof(n), "%s%.1f", c == 0 ? (r == 0 ? " " : "/") : ",",
                          static_cast<double>(v));
            text += n;
        }
    }
    return text;
}

std::string SlotsText(Guest& guest, std::uint64_t actor, std::optional<std::uint8_t> wanted) {
    std::uint64_t parts = 0;
    std::uint64_t eu = 0;
    if (!ReadValue(guest, actor + addr::kActorParts, parts) || parts == 0 ||
        !ReadValue(guest, parts + addr::kPartsEquipmentUser, eu) || eu == 0) {
        return "no equipment user";
    }
    Vec3 own{};
    ReadValue(guest, actor + addr::kActorPosition, own);
    std::string text = "eu " + Hex(eu);
    for (std::uint32_t s = 0; s < 8; ++s) {
        const std::uint64_t link = eu + addr::kEquipSlots + addr::kEquipSlotStride * s;
        std::uint32_t id = 0xFFFFFFFFu;
        std::uint64_t holder = 0;
        std::uint64_t piece = 0;
        std::uint32_t state = 0;
        std::uint8_t request = 0xff;
        std::uint8_t hand = 0xff;
        std::uint32_t flags = 0;
        Vec3 at{};
        ReadValue(guest, link + addr::kEquipSlotId, id);
        ReadValue(guest, eu + addr::kEquipSlotBits + s, request);
        if (id == 0xFFFFFFFFu && (request == 0 || request == 0xff)) {
            continue;  // nothing in this slot
        }
        ReadValue(guest, link + addr::kEquipSlotHolder, holder);
        if (holder != 0) {
            ReadValue(guest, holder + addr::kHolderActor, piece);
        }
        if (piece != 0) {
            ReadValue(guest, piece + addr::kActorState, state);
            ReadValue(guest, piece + addr::kActorPosition, at);
        }
        const std::uint64_t record = eu + addr::kEquipRecords + addr::kEquipRecordStride * s;
        ReadValue(guest, record + addr::kEquipRecordInHand, hand);
        ReadValue(guest, record + addr::kEquipRecordFlags, flags);
        char place[64];
        std::snprintf(place, sizeof(place), "up %.2f off %.2f", static_cast<double>(at[1] - own[1]),
                      static_cast<double>(std::hypot(at[0] - own[0], at[2] - own[2])));
        text += "; slot " + std::to_string(s) + ": id " + Hex(id) + " actor " + Hex(piece) +
                " state " + std::to_string(state) + " " + place + " request " + Hex(request) +
                " record " + Hex(hand) + " flags " + Hex(flags) +
                (piece != 0 ? TurnText(guest, actor, piece) : std::string());
        if (wanted) {
            text += std::string(" want ") + (((*wanted >> s) & 1u) != 0 ? "hand" : "away");
        }
    }
    // The armor links (mask, tunic, boots, gauntlets and the belt pieces):
    // index, id, actor, its state and place.
    for (std::uint32_t a = 0; a < addr::kArmorLinkCount; ++a) {
        const std::uint64_t link = eu + addr::kArmorLinks + addr::kEquipSlotStride * a;
        std::uint32_t id = 0xFFFFFFFFu;
        std::uint64_t holder = 0;
        std::uint64_t piece = 0;
        std::uint32_t state = 0;
        Vec3 at{};
        if (!ReadValue(guest, link + addr::kEquipSlotId, id) || id == 0xFFFFFFFFu) {
            continue;
        }
        ReadValue(guest, link + addr::kEquipSlotHolder, holder);
        if (holder != 0) {
            ReadValue(guest, holder + addr::kHolderActor, piece);
        }
        if (piece != 0) {
            ReadValue(guest, piece + addr::kActorState, state);
            ReadValue(guest, piece + addr::kActorPosition, at);
        }
        char place[64];
        std::snprintf(place, sizeof(place), "up %.2f off %.2f", static_cast<double>(at[1] - own[1]),
                      static_cast<double>(std::hypot(at[0] - own[0], at[2] - own[2])));
        text += "; armor " + std::to_string(a) + ": id " + Hex(id) + " actor " + Hex(piece) +
                " state " + std::to_string(state) + " " + place +
                (piece != 0 && a == 8 ? TurnText(guest, actor, piece) : std::string());
    }
    // Issue 91 (puppet-looks): the equip call's per-kind words (eu + 0x12d4 +
    // 8 * kind, two u32), to tell how the game wears a real mask from the
    // puppet's (the GameData path asks state 1 or 2 per piece).
    text += "; kinds";
    for (std::uint32_t k = 0; k < 18; ++k) {
        std::array<std::uint32_t, 2> words{};
        if (ReadValue(guest, eu + 0x12d4 + 8 * k, words) && (words[0] != 0 || words[1] != 0)) {
            text += " " + std::to_string(k) + ":" + Hex(words[0]) + "/" + Hex(words[1]);
        }
    }
    return text;
}
}  // namespace

bool Director::LeftOff(const std::string& name) const {
    return GearIsUnsafe(name) && !UnsafeSwitch().value_or(null_reads_zero_.load());
}

// Character Select: the mod's colour routine for a character's puppet (its player's Customize options), once
// per change and every kDressAgainMs while any is set; only once its first 16 bytes are the pack's.
std::optional<Call> Director::Dress(Slot& slot, const Target& target, Guest& guest, std::uint64_t now_ms) {
    if (character_apply_ == 0 || character_apply_state_ == 2 || !IsCharacterActor(slot.actor_name)) {
        return std::nullopt;
    }
    const std::uint64_t word = target.custom;
    const bool plain = (word & 0xFFFFFFu) == 0;
    if (word == 0 || (plain && !slot.dressed)) {
        return std::nullopt;   // nothing set and nothing ever put on: the model's own
    }
    if (slot.dressed && *slot.dressed == word && (plain || now_ms - slot.dress_ms < kDressAgainMs)) {
        return std::nullopt;
    }
    if (character_apply_state_ == 0) {
        std::array<std::uint8_t, 16> there{};
        const bool same = guest.Read(input_.main_base + character_apply_, there.data(), there.size()) &&
                          there == character_apply_head_;
        character_apply_state_ = same ? 1 : 2;
        Say(same ? "characters: the Character Select mod's colour routine is at main+" + Hex(character_apply_) +
                       ": a player's Customize options show on their puppet"
                 : "characters: the Character Select mod's colour routine is not at main+" + Hex(character_apply_) +
                       " (another build of the mod than the pack was made with, or its code is not in the game): "
                       "no Customize options on puppets");
        if (!same) {
            return std::nullopt;
        }
    }
    if (!slot.dressed || *slot.dressed != word) {
        Say("P" + std::to_string(slot.number) + " " + slot.actor_name + ": Customize options " +
            Hex(word & 0xFFFFFFu) + " of character " + std::to_string(word >> 32));
    }
    Call c;
    c.function = input_.main_base + character_apply_;
    c.x[0] = slot.actor;
    c.x[1] = word;
    slot.dress_asked = word;
    pending_ = Pending::dress;
    return c;
}

// One equip call for a live puppet whose player's gear differs from what it
// wears, or none. An empty name (nothing in that slot): a carried piece (the
// held item, the tool slots) is only put away, as its player's is; a worn one
// that stays empty for kTakeOffMs is taken off: armor (mask, tunic, boots,
// gauntlets) with the game's own call (addr::kUnequipArmor); a sword or a
// shield, which has no known call, or armor the call refused, by making the
// puppet again without it (slot.remake; issue 91: a mask taken off stayed on).
// Row 510: what player t's game sent of their own Link (coop_link_sound.h: sounds, effects, held pieces' effects),
// started on the body shown for them, with the same calls for a puppet and for a shown real Player. Until row 510 the
// real Player's branch of Next returned before these, so a walking player (shown by their real Player since 0.13.2)
// was heard with none of their relayed footsteps, voice or effects, and Nayru's Love carried onto it
// (HeldEffectsSlot) never started. A name the body already plays itself is not started again (AlreadyPlaying).
std::optional<Call> Director::OcarinaLongCall(Slot& slot, const Target* t, Guest& guest, std::uint64_t now_ms) {
    auto& s = slot.long_sound;
    if (!OcarinaSoundOn() || slot.number < 1 || slot.number > coop::protocol::kMaxPlayers || slot.block == 0) {
        return std::nullopt;  // (a local co-op player's slot: its game's own Ocarina is heard there)
    }
    if (s.queue.empty() && !s.sounding() && s.step == CoopPuppetSound::LongState::Step::none &&
        s.pending == CoopPuppetSound::LongState::Step::none) {
        return std::nullopt;  // nearly every frame
    }
    ListBlock(slot);
    const std::string who = "P" + std::to_string(slot.number);
    const bool hear = t != nullptr && t->ocarina_heard;
    const bool silence = t == nullptr || t->ocarina_silence;
    auto c = CoopPuppetSound::NextLong(s, slot.sound, guest, input_.main_base, slot.actor, slot.block, now_ms, hear,
                                       silence, t == nullptr ? "its copy goes" : "hidden or past 40 m",
                                       CoopOcarinaSound::OwnOcarinaUser(), who,
                                       [this](const std::string& line) { Say(line); });
    if (c) pending_ = Pending::long_sound;
    return c;
}

void Director::ListBlock(Slot& slot) {
    if (slot.block_listed || slot.block == 0) return;
    if (CoopPuppetSound::AddBlock(slot.block)) {
        slot.block_listed = true;
    } else if (!blocks_full_said_) {
        blocks_full_said_ = true;
        Say("P" + std::to_string(slot.number) + ": the puppet block list is full (" +
            std::to_string(CoopPuppetSound::kBlocksMax) + "): block " + Hex(slot.block) +
            " not listed, so an Ocarina replay from it could be sent again (said once)");
    }
}

// design-trial-upgrade-aura-0144 P2: their upgrade looks on this body: the same Keeper as our own Link's, fed with
// their PLAYER_EQUIP aura bits while the body is shown and heard (within 30 m; a parked real Player: none, its donor
// stands in), its starts within effect_budget_ (they wait for it, never dropped), its cells in the slot's block.
std::optional<Call> Director::AuraCall(Slot& slot, const Target& t, Guest& guest, std::uint64_t now_ms) {
    const bool shown = t.effects_heard && !slot.native_parked;
    const CoopRogueAura::Kinds want = shown ? CoopRogueAura::OthersShown(t.aura) : 0;
    if (want == 0 && !slot.aura.Busy()) {
        return std::nullopt;  // (idle: no read, no call)
    }
    const std::uint64_t user = CoopPuppetSound::EffectUser(guest, slot.actor);
    const auto op = CoopRogueAura::BodyNext(slot.aura, now_ms, want, user,
                                            [this](std::uint64_t now) { return effect_budget_.Take(now); });
    SayAura(slot);
    if (!op) {
        return std::nullopt;
    }
    auto c = CoopRogueAura::MakeCall(guest, input_.main_base, user, slot.block, kAuraCells, *op);
    if (!c) {
        slot.aura.Dropped();
        return std::nullopt;
    }
    pending_ = Pending::aura;
    return c;
}

void Director::SayAura(Slot& slot) {
    for (const std::string& line : slot.aura.TakeLines()) {
        Say("rogue: P" + std::to_string(PlayerOf(slot.number)) + " on P" + std::to_string(slot.number) + ": " + line);
    }
}

std::optional<Call> Director::HeardCall(Slot& slot, const Target& t, Guest& guest, std::uint64_t now_ms) {
    // fix-throw-boom-sound-0144: this shown body's sound user, so the emit wrap answers its own boom key.
    CoopLinkSound::NoteBodyUser(CoopPuppetSound::SoundUser(guest, slot.actor), now_ms);
    const std::string who = "P" + std::to_string(slot.number);
    const auto say = [this](const std::string& line) { Say(line); };
    if (OcarinaSoundOn()) ListBlock(slot);  // design-ocarina-songs-heard: its note replays are never re-sent
    if (VoiceLines()) {
        CoopPuppetSound::LogPlaying(slot.sound, guest, slot.actor, now_ms, who, say);
    }
    if (!OcarinaSoundOn()) {
        // notes are received and logged by the receiver, not played
    } else if (auto c = CoopPuppetSound::Next(slot.sound, t.ocarina, guest,
                                              input_.main_base, slot.actor, slot.block,
                                              now_ms, who, say)) {
        pending_ = Pending::sound;
        return c;
    }
    // The player's own sounds (coop_link_sound.h), while no note is being started:
    // the two share the block's asset and text cells.
    if (slot.sound.step == CoopPuppetSound::State::Step::none &&
        slot.sound.pending == CoopPuppetSound::State::Step::none) {
        const std::uint64_t user = CoopPuppetSound::SoundUser(guest, slot.actor);
        // Row 707 phase 2: a shown real Player with the pack's own footstep param steps by itself; its player's
        // relayed steps are not started on it too (one source per step). A puppet or look donor: relayed, as before.
        if (slot.native && NativeOwnSteps()) CoopLinkSound::DropOwnSteps(slot.link_sound.heard);
        if (RemoteNative(slot)) LiveSounds(slot, guest, user, now_ms);  // U1: one source per sound of a live use
        if (auto c = CoopLinkSound::Next(
                slot.link_sound, sound_budget_, guest, input_.main_base, slot.actor, user,
                slot.block, now_ms,
                [&guest, user] { return CoopPuppetSound::Playing(guest, user); }, who, say, VoiceLines())) {
            pending_ = Pending::link_sound;
            return c;
        }
    }
    // The player's own effects (row 310, coop_link_sound.h): their own cells, on the puppet's ELink user.
    {
        const std::uint64_t user = CoopPuppetSound::EffectUser(guest, slot.actor);
        // design-nayru-puppet: a started held key this body no longer plays is started again (Carry).
        const std::uint8_t player = PlayerOf(slot.number);
        // fix-owner6-nayru: the Nayru's Love crystal is drawn from the body's 'Nayru time left' property, which only
        // a Player's own code feeds: fed here from their held key, every call, on the body shown now (no call made).
        // fix-owner6-nayru-3: a shown real Player (RemoteNative) runs that Player code itself and writes -1 over a fed
        // value each frame: it gets the spell's timer the game's own way (start / stop calls) and feeds itself.
        if (RemoteNative(slot)) {
            if (auto c = CoopLinkSound::NayruTimerNext(slot.nayru_timer, guest, input_.main_base, slot.actor,
                                                       CoopLinkSound::Casting(player, now_ms), now_ms,
                                                       "P" + std::to_string(player) + " on P" +
                                                           std::to_string(slot.number),
                                                       say)) {
                pending_ = Pending::nayru;
                return c;
            }
        } else {
            CoopLinkSound::FeedNayru(slot.nayru, guest, slot.actor, user, CoopLinkSound::Casting(player, now_ms),
                                     now_ms, "P" + std::to_string(player) + " on P" + std::to_string(slot.number),
                                     say);
        }
        if (user != 0 && CoopLinkSound::HeldCheckDue(slot.link_effect, now_ms) &&
            std::any_of(slot.link_effect.started.begin(), slot.link_effect.started.end(),
                        [](const auto& s) { return !s.name.empty(); })) {
            slot.link_effect.held_check_ms = now_ms;
            if (const auto held = CoopLinkSound::Casting(player, now_ms); !held.empty()) {
                CoopLinkSound::ForgetStopped(slot.link_effect, held, CoopPuppetSound::Playing(guest, user),
                                             now_ms);
            }
        }
        // owner5c U2: the receiver's lines (CoopLinkSound ReportEffect, ungated) name the player, the body that plays
        // their Link's effects here and its effect user's name (read once per user).
        if (user != slot.link_effect.user || (user != 0 && slot.link_effect.user_name.empty())) {
            slot.link_effect.user_name = user != 0 ? CoopPuppetSound::UserName(guest, user) : std::string();
        }
        const std::string body = "P" + std::to_string(player) + " on P" + std::to_string(slot.number) +
                                 (slot.native ? " (their real Player)"
                                  : slot.number >= kDonorBase ? " (their look donor '" + slot.actor_name + "')"
                                                              : " (their puppet '" + slot.actor_name + "')");
        slot.link_effect.cast_of = player;  // fix-puppet-link-effects-0144: its held keys get the 2 s read
        if (auto c = CoopLinkSound::Next(
                slot.link_effect, effect_budget_, guest, input_.main_base, slot.actor, user,
                slot.block, now_ms,
                [&guest, user] { return CoopPuppetSound::Playing(guest, user); }, body, say, anim_)) {
            pending_ = Pending::link_effect;
            return c;
        }
    }
    // Its held pieces' effects (the sword trail): on the puppet's piece in the same slot, its own ELink user.
    if (auto c = CoopLinkSound::Leave(slot.link_piece, input_.main_base, slot.block)) {
        pending_ = Pending::link_piece;
        return c;
    }
    if (slot.link_piece.piece != 0) {
        const std::uint64_t piece = PieceIn(slot, guest, slot.link_piece.piece - 1u);
        const std::uint64_t user = piece != 0 ? CoopPuppetSound::EffectUser(guest, piece) : 0;
        if (auto c = CoopLinkSound::Next(
                slot.link_piece, effect_budget_, guest, input_.main_base, piece != 0 ? piece : slot.actor,
                user, slot.block, now_ms,
                [&guest, user] { return CoopPuppetSound::Playing(guest, user); }, who, say, anim_)) {
            pending_ = Pending::link_piece;
            return c;
        }
    }
    return std::nullopt;
}

// Row 316 / row 510: their Navi's keys on their fairy. Only the player's own slot plays them (their puppet, or their
// real Player shown or parked: the fairy does not change with the body), never a look donor standing in.
std::optional<Call> Director::NaviKeysCall(Slot& slot, Guest& guest, std::uint64_t now_ms) {
    const std::string who = "P" + std::to_string(slot.number);
    const auto say = [this](const std::string& line) { Say(line); };
    // Row 316: their Navi's effects, on their fairy (CoopFairy::FairyActor) and its own ELink user. With no
    // fairy live the keys wait in the queue (Heard drops stale ones); a new fairy forgets the old one's
    // handles (Next: another actor), as a puppet made again does.
    if (slot.number >= 1 && slot.number <= coop::protocol::kMaxPlayers) {
        const FairyOf of = TheFairyOf().load(std::memory_order_relaxed);
        const std::uint64_t fairy = of != nullptr ? of(slot.number) : 0;
        const std::uint64_t user = fairy != 0 ? CoopPuppetSound::EffectUser(guest, fairy) : 0;
        if (fairy != 0 && user != 0) {
            if (auto c = CoopLinkSound::Next(
                    slot.link_navi, effect_budget_, guest, input_.main_base, fairy, user, slot.block, now_ms,
                    [&guest, user] { return CoopPuppetSound::Playing(guest, user); }, who, say, anim_)) {
                pending_ = Pending::link_navi;
                return c;
            }
        }
        // build-sync-net-lanes-0144 P3: their Navi's voice (her call) on the fairy's own sound user, in the sounds'
        // budget; with no fairy live it waits in the queue (Heard drops stale ones).
        const std::uint64_t voice = fairy != 0 ? CoopPuppetSound::SoundUser(guest, fairy) : 0;
        if (fairy != 0 && voice != 0) {
            if (auto c = CoopLinkSound::Next(
                    slot.link_navi_voice, sound_budget_, guest, input_.main_base, fairy, voice, slot.block, now_ms,
                    [&guest, voice] { return CoopPuppetSound::Playing(guest, voice); }, who, say, anim_)) {
                pending_ = Pending::link_navi_voice;
                return c;
            }
        }
        // Her red (Status_Red): on, off, and again on a new fairy.
        if (auto c = CoopLinkSound::NaviRedNext(slot.navi_red, guest, input_.main_base, fairy, slot.block,
                                                now_ms)) {
            pending_ = Pending::navi_red;
            return c;
        }
    }
    return std::nullopt;
}

std::optional<Call> Director::Equip(Slot& slot, const Target& target, Guest& guest,
                                    std::uint64_t now_ms) {
    if (anim_ && now_ms - slot.gear_log_ms >= 2000) {
        slot.gear_log_ms = now_ms;
        std::uint64_t parts = 0;
        std::uint64_t eu = 0;
        ReadValue(guest, slot.actor + addr::kActorParts, parts);
        if (parts != 0) {
            ReadValue(guest, parts + addr::kPartsEquipmentUser, eu);
        }
        std::string line = "P" + std::to_string(slot.number) + " gear: eu " + Hex(eu);
        for (std::size_t i = 0; i < target.gear.size(); ++i) {
            line += std::string(", ") + kGearNames[i] + " " +
                    (target.gear[i] ? "'" + *target.gear[i] + "'" : std::string("?")) +
                    (slot.worn[i].empty() ? "" : " (worn)");
        }
        Say(line);
        // Every equipment slot as the game has it, and the local player's
        // beside it: what differs between the two is what does not show.
        Say("P" + std::to_string(slot.number) + " slots (puppet " + Hex(slot.actor) +
            "): " + SlotsText(guest, slot.actor, target.drawn));
        if (const std::uint64_t player = CoopPose::FindPlayer(guest, input_.main_base)) {
            Say("P" + std::to_string(slot.number) + " slots (local player " + Hex(player) +
                "): " + SlotsText(guest, player, std::nullopt));
        }
    }
    if (target.show == Show::hide && slot.number < kDonorBase) {
        slot.stand_in_for = {};
        slot.equip_tries = {};   // (a refused wear is asked anew once shown again: fix-puppet-gear-rewear-refused-0144)
        slot.undressed_made = {};   // (design-carry-slot P2: seen made again once shown)
        return std::nullopt;  // parked: a piece made now would stay down there
    }
    // (row 11 looks: a donor is never shown; it wears its player's pieces under the floor, so the real Player
    // can take their gear textures, CoopNativeLook::Copy)
    Undressed(slot, target, guest, now_ms);
    TwinCheck(slot, guest, now_ms);   // (row 320: before LeftBehind, so a refused twin is not said as row 198's)
    if (target.show == Show::show && now_ms >= slot.rewear_ms) {
        LeftBehind(slot, guest, now_ms);
    }
    // A head piece worn is shown, a head piece taken off gives the hair back,
    // with the game's own calls (#91, addr::kShowHeadArmor).
    if (slot.head_show && slot.worn[kGearHead].empty()) {
        slot.head_show = false;
    }
    if (slot.head_show || slot.head_hair_back) {
        std::uint64_t parts = 0;
        std::uint64_t eu = 0;
        if (ReadValue(guest, slot.actor + addr::kActorParts, parts) && parts != 0 &&
            ReadValue(guest, parts + addr::kPartsEquipmentUser, eu) && eu != 0) {
            Call c;
            if (slot.head_show) {
                if (!WriteValue(guest, slot.block + block::kHeadOwnerEu, eu)) {
                    return std::nullopt;
                }
                c.function = input_.main_base + addr::kShowHeadArmor;
                c.x[0] = slot.block + block::kHeadOwnerEu - addr::kShowHeadArmorEu;
                pending_ = Pending::head_show;
            } else {
                c.function = input_.main_base + addr::kHeadArmorHairBack;
                c.x[0] = eu;
                pending_ = Pending::head_hair;
            }
            return c;
        }
    }
    for (std::size_t i = 0; i < target.gear.size(); ++i) {
        if (!slot.stand_in_for[i].empty() && target.gear[i] != slot.stand_in_for[i]) {
            slot.stand_in_for[i].clear();   // (their gear changed: that piece is asked for anew)
        }
        const std::optional<std::string> want = WornWant(slot, i, target.gear[i]);  // (U1: a real Player's twin)
        if (want && !want->empty() && LeftOff(*want)) {
            // Issue 232: the game crashed with this piece on a puppet (the
            // Hookshot, in the held slot) where null reads cannot give 0. It stays
            // off there; its player's own Link still shows it.
            //
            // The piece that was in this slot before it was worn stays where
            // the game put it: the slingshot in slot 3 outlived a switch to the
            // Hookshot (daurosk, on PR 233). A slot holds one piece, and the
            // game made that one for us, so the puppet is made again without
            // it: the same way a mask taken off goes (issue 91), since no call
            // is known to take a held piece away.
            if (slot.worn[i] != *want) {
                Say("P" + std::to_string(slot.number) + " " + kGearNames[i] + " '" + *want +
                    "' stays off the puppet: null reads cannot give 0 here, and the game "
                    "crashed with it worn so (issue 232; LICHII_COOP_PUPPET_HOOKSHOT=1 wears it)");
                const bool had_piece = !slot.worn[i].empty();
                const std::string was = slot.worn[i];
                slot.worn[i] = *want;  // (kept as theirs, so the slot is not asked again)
                if (had_piece && slot.native) {
                    // (looks G3: a real Player made again is made wearing our save's gear: never made again for a
                    // piece. The old one stays; CoopNativeLook::Copy sees the difference and refuses that player.)
                    Say("P" + std::to_string(slot.number) + " real Player keeps '" + was + "' in " + kGearNames[i] +
                        ": it is not made again for a piece");
                } else if (had_piece) {
                    Say("P" + std::to_string(slot.number) + " is made again: '" + was +
                        "' cannot be taken off the slot it keeps");
                    slot.remake = true;
                    return std::nullopt;
                }
            }
            continue;
        }
        if (want && want->empty() && !slot.worn[i].empty() && !GearIsCarried(i) &&
            !LeftOff(slot.worn[i])) {
            // Empty for a moment (a load) is not taken off: kTakeOffMs first.
            if (slot.off_since_ms[i] == 0) {
                slot.off_since_ms[i] = std::max<std::uint64_t>(now_ms, 1);
                continue;
            }
            if (now_ms - slot.off_since_ms[i] < kTakeOffMs) {
                continue;
            }
            if (GearIsArmor(i, slot.worn[i]) && !slot.unequip_refused[i]) {
                std::uint64_t parts = 0;
                std::uint64_t eu = 0;
                if (!ReadValue(guest, slot.actor + addr::kActorParts, parts) || parts == 0 ||
                    !ReadValue(guest, parts + addr::kPartsEquipmentUser, eu) || eu == 0) {
                    continue;  // not set up (yet): try again next frame, other pieces go on
                }
                slot.equip_index = i;
                Call c;
                c.function = input_.main_base + addr::kUnequipArmor;
                c.x[0] = eu;
                c.x[1] = GearKind(i, slot.worn[i]) - addr::kArmorKindFirst;
                c.x[2] = 0;
                pending_ = Pending::unequip;
                return c;
            }
            if (slot.native) {
                // (looks G3: a sword or shield has no known take-off call, and a real Player made again wears our
                // save's gear: it keeps the piece. Copy sees the difference from the donor and refuses the player.)
                Say("P" + std::to_string(slot.number) + " real Player keeps " + kGearNames[i] + " '" + slot.worn[i] +
                    "': no game call takes it off and it is not made again for a piece");
                slot.worn[i].clear();   // (not asked again)
                slot.off_since_ms[i] = 0;
                continue;
            }
            Say("P" + std::to_string(slot.number) + " takes off " + kGearNames[i] + " '" +
                slot.worn[i] + "': puppet made again without it");
            slot.remake = true;
            return std::nullopt;
        }
        slot.off_since_ms[i] = 0;
        if (!want || want->empty() || *want == slot.worn[i] ||
            want->size() >= block::kGearCapacity) {
            continue;
        }
        if (gear_unknown_.count(*want) != 0) {
            continue;   // no such actor in this game and no stand-in (said by Finish)
        }
        if (slot.equip_tried[i] == *want &&
            (slot.equip_tries[i] >= kRewearTries || now_ms < slot.equip_retry_ms[i])) {
            continue;   // refused (Finish): asked again kRewearMs apart, kRewearTries at most
        }
        // Looks G3: the game's boots equip sets OUR save's Bool addr::kBootsWriteFlag when its get (the live byte)
        // reads 0. So the call carries that byte as `hold_one`: the runtime makes it read 1 for the call alone and
        // puts back what it read (CoopCallers::HoldOne, around the game call): the game's get is true, nothing is
        // queued, the saved copy and the save-file mask are never touched. Not found (no GameData manager): no
        // boots, said once.
        std::uint64_t boots_live = 0;
        if (GearKind(i, *want) == addr::kBootsKind) {
            std::string why;
            const auto at = BootsLiveByte(guest, input_.main_base, &why);
            std::uint8_t live = 0;
            if (!at || !ReadValue(guest, *at, live)) {
                if (!slot.boots_held_said) {
                    slot.boots_held_said = true;
                    if (why.empty()) why = "its live byte " + Hex(*at) + " unreadable";
                    Say("P" + std::to_string(slot.number) + " boots '" + *want + "' not worn yet: our save's Bool " +
                        Hex(addr::kBootsWriteFlag) + " (which the game's boots equip sets) is not found (" + why +
                        "; row 529)");
                }
                continue;
            }
            boots_live = *at;
        }
        std::uint64_t parts = 0;
        std::uint64_t eu = 0;
        if (!ReadValue(guest, slot.actor + addr::kActorParts, parts) || parts == 0 ||
            !ReadValue(guest, parts + addr::kPartsEquipmentUser, eu) || eu == 0) {
            return std::nullopt;  // not set up (yet)
        }
        const std::uint64_t text = slot.block + block::kGearText + block::kGearCapacity * i;
        const std::uint64_t cell = slot.block + block::kGearPtr + 8 * i;
        std::array<char, block::kGearCapacity> name{};
        std::memcpy(name.data(), want->data(), want->size());
        if (!guest.Write(text, name.data(), name.size()) || !WriteValue(guest, cell, text)) {
            return std::nullopt;
        }
        slot.equip_index = i;
        slot.equip_name = *want;
        slot.equip_raw = target.gear[i].value_or(std::string());
        Call c;
        c.function = input_.main_base + addr::kEquip;
        c.x[0] = eu;
        c.x[1] = GearKind(i, *want);
        c.x[2] = cell;
        c.x[3] = EquipState(GearKind(i, *want));
        c.x[4] = 0xFFFFFFFF;
        c.x[5] = 1;
        c.x[6] = 0;
        c.hold_one = boots_live;
        pending_ = Pending::equip;
        return c;
    }
    return std::nullopt;
}

std::optional<std::string> Director::WornWant(const Slot& slot, std::size_t i,
                                              const std::optional<std::string>& want) const {
    std::optional<std::string> w = Wearable(want);
    if (w && !w->empty()) {
        // fix-puppet-gear-unmakeable-0152: (a copy's twin, its copy, its item, the plain piece: at most 4 steps)
        const bool adult = CoopPuppetBody::AdultName(slot.actor_name);
        bool given_up = slot.stand_in_for[i] == *want;
        for (int step = 0; step < 4 && (given_up || gear_unknown_.count(*w) != 0); ++step) {
            std::string other = GearStandIn(i, *w, adult);
            if (other.empty()) break;   // (none: the name stays, and Dress asks no more for it)
            w = std::move(other);
            given_up = false;
        }
    }
    // (<item>_Game, KeepGameGear: the harmless twin is made from the game's item too, so it is that item's)
    if (w && !w->empty() && RemoteNative(slot) && !slot.actor_name.ends_with("_Pvp") &&
        NativeGearTwin(CoopSkins::GameGearItem(*w))) {
        // (PvP: their _Pvp copy keeps the game's piece; its sword family then stays on their donor, LiveOwn)
        w = std::string(CoopSkins::GameGearItem(*w)) + "_CopyGear";
    }
    return w;
}

std::optional<std::string> Director::LiveOwn(Slot& slot, const std::optional<std::string>& own) {
    const std::uint8_t player = PlayerOf(slot.number);
    if (player == 0 || player >= 32) return own;
    const auto own_use = static_cast<std::uint8_t>(own ? CoopNativeInput::UseOf(*own) : CoopNativeInput::Use::none);
    g_live_own[player].store(own_use, std::memory_order_relaxed);
    // U4: every hit-carrying piece worn must be its twin (not only slot 0's: the hammer and the stick hang in other
    // slots and swing under the same CutS* commands).
    SetLiveSwordOk(player, ArmedHarmless(slot.worn));
    SetLiveHammerWorn(player, HammerWorn(slot.worn));
    const std::uint8_t live = g_live_use[player].load(std::memory_order_relaxed);
    namespace ni = CoopNativeInput;
    const auto own_u = static_cast<ni::Use>(own_use);
    // (a chain: the copy may be a step ahead of or behind their player, a swing vs its charge; a family it may not
    // play live here never counts as shown)
    if (own_use != 0 && LiveFamilyAllowed(player, own_use) &&
        (ni::Chained(own_u, static_cast<ni::Use>(live)) || ni::Chained(own_u, static_cast<ni::Use>(slot.live_use)))) {
        slot.live_use = own_use;  // (its tail: it may end a little after their player's)
        return std::string();     // shown: its own use of their confirmed press
    }
    slot.live_use = 0;
    return own;
}

void Director::LiveSounds(Slot& slot, Guest& guest, std::uint64_t user, std::uint64_t now_ms) {
    const std::uint8_t player = PlayerOf(slot.number);
    const bool live = slot.live_use != 0 || (player != 0 && player < 32 &&
                                             g_live_use[player].load(std::memory_order_relaxed) != 0);
    if (live) {
        slot.live_sound_ms = std::max<std::uint64_t>(now_ms, 1);
        if (user != 0) {
            const std::string playing = CoopPuppetSound::Playing(guest, user);
            for (std::size_t at = 0; at < playing.size();) {
                std::size_t end = playing.find(", ", at);
                if (end == std::string::npos) end = playing.size();
                const std::string name = playing.substr(at, end - at);
                // (fix-puppet-voices-0152: a voice listed here is the relayed one: its own is answered)
                if (!name.empty() && name != "none" && slot.live_sounds.size() < 64 &&
                    !(CoopLinkSound::VoiceRelayed(player) && CoopLinkSound::VoiceKey(name)) &&
                    std::find(slot.live_sounds.begin(), slot.live_sounds.end(), name) == slot.live_sounds.end()) {
                    slot.live_sounds.push_back(name);
                }
                at = end + 2;
            }
        }
    }
    if (slot.live_sound_ms != 0 && now_ms - slot.live_sound_ms <= kLiveSoundTailMs) {
        for (const std::string& name : slot.live_sounds) slot.link_sound.heard.Remove(name);
    }
}

std::optional<std::string> Director::Wearable(const std::optional<std::string>& want) const {
    if (want && !twin_refused_.empty() && twin_refused_.count(*want) != 0) {
        return TwinOf(*want);
    }
    return want;
}

// Row 320: a worn twin (`<copy>_A`, the copy in the item's own model project) is checked against what the game made
// in its slot: another actor there (the game's item kept from before) or none, on readings kRefusedForMs apart, is
// a twin the game did not make. Then every puppet wears that twin's copy, as 0.12.0 did (Wearable), for the whole
// run: the piece is worn again at once. Said once per twin.
std::optional<std::string> Director::MadeIn(Guest& guest, std::uint64_t actor, int s) const {
    std::uint64_t parts = 0;
    std::uint64_t eu = 0;
    std::uint32_t id = 0xFFFFFFFFu;
    if (s < 0 || !ReadValue(guest, actor + addr::kActorParts, parts) || parts == 0 ||
        !ReadValue(guest, parts + addr::kPartsEquipmentUser, eu) || eu == 0) {
        return std::nullopt;
    }
    const std::uint64_t link = eu + addr::kEquipSlots + addr::kEquipSlotStride * static_cast<std::uint64_t>(s);
    if (!ReadValue(guest, link + addr::kEquipSlotId, id)) {
        return std::nullopt;
    }
    if (id == 0xFFFFFFFFu) {
        return std::string();
    }
    std::uint64_t holder = 0;
    std::uint64_t piece = 0;
    std::uint64_t text = 0;
    std::array<char, 96> name{};   // (zeros: the last one ends the name, only size - 1 read)
    if (!ReadValue(guest, link + addr::kEquipSlotHolder, holder) || holder == 0 ||
        !ReadValue(guest, holder + addr::kHolderActor, piece) || piece == 0) {
        return std::string();
    }
    if (!ReadValue(guest, piece + addr::kActorName, text) || text == 0 ||
        !guest.Read(text, name.data(), name.size() - 1)) {
        return std::nullopt;
    }
    return std::string(name.data());
}

void Director::TwinCheck(Slot& slot, Guest& guest, std::uint64_t now_ms) {
    std::uint64_t parts = 0;
    std::uint64_t eu = 0;
    bool set_up = false;
    for (std::size_t i = 0; i < kGearSlots.size(); ++i) {
        const int s = kGearSlots[i];
        if (s < 0 || slot.worn[i].empty() || !TwinOf(slot.worn[i])) {
            slot.twin_since_ms[i] = 0;
            continue;
        }
        if (!set_up) {
            if (!ReadValue(guest, slot.actor + addr::kActorParts, parts) || parts == 0 ||
                !ReadValue(guest, parts + addr::kPartsEquipmentUser, eu) || eu == 0) {
                return;   // not set up (yet): nothing read, nothing judged
            }
            set_up = true;
        }
        const std::uint64_t link = eu + addr::kEquipSlots + addr::kEquipSlotStride * s;
        std::uint32_t id = 0xFFFFFFFFu;
        if (!ReadValue(guest, link + addr::kEquipSlotId, id)) {
            continue;
        }
        std::string made;   // "" none in the slot
        if (id != 0xFFFFFFFFu) {
            std::uint64_t holder = 0;
            std::uint64_t piece = 0;
            std::uint64_t text = 0;
            std::array<char, 96> name{};
            if (!ReadValue(guest, link + addr::kEquipSlotHolder, holder) || holder == 0 ||
                !ReadValue(guest, holder + addr::kHolderActor, piece) || piece == 0 ||
                !ReadValue(guest, piece + addr::kActorName, text) || text == 0 ||
                !guest.Read(text, name.data(), name.size() - 1)) {
                continue;   // (not read: not judged)
            }
            made = name.data();
        }
        if (made == slot.worn[i] || now_ms <= slot.worn_ms[i]) {   // (made, or worn this frame: the old piece still)
            slot.twin_since_ms[i] = 0;
            continue;
        }
        if (slot.twin_since_ms[i] == 0) {
            slot.twin_since_ms[i] = std::max<std::uint64_t>(now_ms, 1);
            continue;
        }
        if (now_ms - slot.twin_since_ms[i] < kRefusedForMs) {
            continue;
        }
        if (GameReplaced(slot, i, made)) {   // (once per actor: the game's own equip from our save came after ours)
            slot.twin_since_ms[i] = 0;
            continue;
        }
        const std::string twin = slot.worn[i];
        twin_refused_.insert(twin);
        Say("P" + std::to_string(slot.number) + " " + kGearNames[i] + " twin '" + twin +
            "' was not made by the game (its slot holds " + (made.empty() ? std::string("nothing") : "'" + made + "'") +
            "): puppets wear '" + TwinOf(twin).value_or(std::string()) + "' instead, as 0.12.0 (row 320)");
        slot.twin_since_ms[i] = 0;
        slot.worn[i].clear();   // worn again: Equip asks for the copy (Wearable)
    }
}

// Row 198: a worn copy the game did not make (CopyRefused): said once per copy,
// after kRefusedForMs (a piece just worn may still be the old one).
void Director::RefusedCopy(Slot& slot, Guest& guest, std::size_t i, std::uint64_t piece, std::uint64_t now_ms) {
    std::uint64_t text = 0;
    std::array<char, 96> name{};   // (zeros: the last one ends the name, only size - 1 read)
    if (!ReadValue(guest, piece + addr::kActorName, text) || text == 0 ||
        !guest.Read(text, name.data(), name.size() - 1)) {
        return;
    }
    const std::string made(name.data());
    if (TwinOf(slot.worn[i]) || !CopyRefused(slot.worn[i], made) ||   // (a twin: row 320's TwinCheck judges it)
        now_ms <= slot.worn_ms[i]) {                                    // (worn this frame: the old piece still)
        slot.refused_since_ms[i] = 0;
        return;
    }
    if (slot.refused_since_ms[i] == 0 || slot.refused_for[i] != slot.worn[i]) {
        // (a reading for another copy, e.g. a twin before its fallback, is not this one's)
        slot.refused_since_ms[i] = std::max<std::uint64_t>(now_ms, 1);
        slot.refused_for[i] = slot.worn[i];
        return;
    }
    if (now_ms - slot.refused_since_ms[i] < kRefusedForMs || slot.refused_said[i] == slot.worn[i]) {
        return;
    }
    if (GameReplaced(slot, i, made)) {   // (once per actor: the game's own equip from our save came after ours)
        slot.refused_since_ms[i] = 0;
        return;
    }
    slot.refused_said[i] = slot.worn[i];
    Say("P" + std::to_string(slot.number) + " " + kGearNames[i] + " copy '" + slot.worn[i] +
        "' was not made by the game: the puppet still wears '" + made +
        "' (row 198: its colours are the viewer's own; make the puppet pack again)");
}

void Director::Undressed(Slot& slot, const Target& target, Guest& guest, std::uint64_t now_ms) {
    const std::uint8_t player = PlayerOf(slot.number);
    if (player < 1 || player > coop::protocol::kMaxPlayers ||
        (!slot.native && slot.number != kDonorBase + player)) {
        return;   // (only a real Player and its look donor are compared)
    }
    const std::uint32_t handles = native_undressed_[player].load(std::memory_order_relaxed);
    // design-carry-slot P2 (reports/design-carry-slot-r2-0144-2.md Q1): the look compare's bit is a level that is
    // also set for a piece the Director itself just asked for and the game has not made yet (a fresh real Player,
    // the donor wearing first, Biggoron slow to make). Only a piece seen MADE since its wear and now gone is taken
    // off; requested-not-made is waiting (no line, no wear: each re-wear asked for the piece again and restarted it).
    // With the selected-item step wrapped (patch 0066) the game has no known take-off left: one wear, one line.
    const std::uint8_t tries = item_step_wrapped_.load(std::memory_order_relaxed) ? 1 : kRewearTries;
    std::uint64_t parts = 0;
    std::uint64_t eu = 0;
    for (std::size_t i = 0; i < kGearSlots.size() && i < target.gear.size(); ++i) {
        const int s = kGearSlots[i];
        if (s < 0) continue;
        const bool differs = ((handles >> s) & 1u) != 0;
        if (!differs) {
            slot.undressed_tries[i] = 0;   // it matches (again): a later take-off is tried anew
        }
        const std::optional<std::string> want = WornWant(slot, i, target.gear[i]);
        if (!want || want->empty() || LeftOff(*want) || slot.worn[i] != *want) {
            continue;   // (not worn yet: Equip asks)
        }
        if (!differs && slot.undressed_made[i]) {
            continue;   // (made and matching: nothing to read)
        }
        if (eu == 0 && (!ReadValue(guest, slot.actor + addr::kActorParts, parts) || parts == 0 ||
                        !ReadValue(guest, parts + addr::kPartsEquipmentUser, eu) || eu == 0)) {
            return;   // not set up (yet)
        }
        const std::uint64_t link = eu + addr::kEquipSlots + addr::kEquipSlotStride * static_cast<std::uint64_t>(s);
        std::uint32_t id = 0xFFFFFFFFu;
        std::uint64_t holder = 0;
        std::uint64_t piece = 0;
        if (!ReadValue(guest, link + addr::kEquipSlotId, id)) continue;
        if (id != 0xFFFFFFFFu && ReadValue(guest, link + addr::kEquipSlotHolder, holder) && holder != 0 &&
            ReadValue(guest, holder + addr::kHolderActor, piece) && piece != 0) {
            slot.undressed_made[i] = true;
            continue;   // its slot holds a piece: the other side's difference, or another item (RefusedCopy)
        }
        if (!differs || !slot.undressed_made[i] ||   // (requested, not made yet: waiting)
            slot.undressed_tries[i] >= tries || now_ms < slot.undressed_ms[i]) {
            continue;
        }
        ++slot.undressed_tries[i];
        slot.undressed_ms[i] = now_ms + kRewearMs;
        Say("P" + std::to_string(slot.number) + " " + kGearNames[i] + " '" + slot.worn[i] +
            (tries == 1 ? "': taken off by the game with the item step skipped (unexpected): worn again"
                        : "': its slot is empty (taken off by the game: a real Player follows our own gear changes): worn again"));
        slot.worn[i].clear();   // Equip asks for it again
        slot.undressed_made[i] = false;
    }
}

void Director::KeepOurEquipRegistered(Guest& guest, std::uint64_t now_ms) {
    // Row 499 (reports/design-fix-499.md section 3 + 3a, review-0140-n C1). Runs on the calc thread (NewFrame, the
    // game's sead::MainThread); each side is one plain 8-byte store to M+0x470, and every write of ours re-reads the
    // slot right before its store.
    const std::uint64_t link = CoopPose::FindPlayer(guest, input_.main_base);
    // fix-host-tunic-equip-0142: a copy whose setup registered it before the Director took it from its request is
    // another player's too (ActorNamedCoop), not only the listed ones.
    const auto dressed = [this, &guest](std::uint64_t actor) { return DressedByUs(actor) || ActorNamedCoop(guest, actor); };
    const bool dressed_link = link != 0 && DressedByUs(link);
    const std::optional<EquipSlotView> view =
        link != 0 && !dressed_link ? ReadEquipSlot(guest, input_.main_base, link) : std::nullopt;
    // G3: a value we wrote for a Link that is gone (no Link, another one, dressed, or its eu changed) is taken out at
    // once. Row 522 C2: one unreadable frame of the same Link whose last readable eu is ours keeps it (no 3+ frame
    // window with the slot empty, where the menu's wear-all 0xf201b0 returns at once).
    if (EquipWrittenGone(link, dressed_link, view ? std::optional<std::uint64_t>(view->eu) : std::nullopt,
                         equip_written_link_, equip_written_eu_, equip_view_link_, equip_view_eu_)) {
        if (ClearOurOldEquip(guest, input_.main_base, equip_written_eu_, equip_written_aux_)) {
            Say("our old Link's EquipmentUser " + Hex(equip_written_eu_) + " taken out of the game's equip slot (row 499)");
        }
        equip_written_link_ = equip_written_eu_ = equip_written_aux_ = 0;
    }
    if (!view) {
        if (link == 0 || dressed_link || link != equip_view_link_) equip_view_link_ = equip_view_eu_ = 0;
        equip_guard_.Forget();
        equip_slot_ours_.store(-1, std::memory_order_relaxed);
        return;
    }
    equip_view_link_ = link;
    equip_view_eu_ = view->eu;
    equip_slot_ours_.store(view->cur == view->eu ? 1 : 0, std::memory_order_relaxed);
    if (view->cur != equip_slot_seen_) {
        equip_slot_seen_ = view->cur;
        Say("equip slot: M+0x470 = " + Hex(view->cur) + " (ours: " + (view->cur == view->eu ? "yes" : "no") +
            ", our Link " + Hex(link) + " eu " + Hex(view->eu) + ")");
    }
    if (equip_coop_link_ != link) {
        // Solo / co-op idle: the slot is the game's alone. Only once another player's actor was dressed during this
        // Link's life (a copy, a donor, a real Player of theirs: the ones whose teardown clears the slot).
        bool any = false;
        for (const auto& a : dressed_actor_) any = any || a.load(std::memory_order_relaxed) != 0;
        if (!any) {
            equip_guard_.Forget();
            return;
        }
        equip_coop_link_ = link;
    }
    const EquipRegistration need = EquipSlotNeed(*view, dressed);
    if (need == EquipRegistration::none && view->cur != 0 && view->cur != view->eu &&
        view->cur_actor != equip_left_said_) {
        equip_left_said_ = view->cur_actor;   // N1: a slot naming an actor neither ours nor dressed: left, said once
        Say("the game's equip slot names actor " + Hex(view->cur_actor) + " (not ours, not dressed): left (row 499)");
    }
    if (!equip_guard_.Step(link, view->eu, input_.scene, input_.local_event, need) ||
        !WriteEquipSlot(guest, *view, need)) {
        return;
    }
    if (need != EquipRegistration::aux_only) {
        equip_slot_ours_.store(1, std::memory_order_relaxed);
        equip_slot_seen_ = view->eu;
    }
    equip_written_link_ = link;
    equip_written_eu_ = view->eu;
    equip_written_aux_ = view->aux;
    ++equip_fixes_;
    if (now_ms >= equip_said_ms_ + 10000 || equip_said_ms_ == 0) {
        std::string was = need == EquipRegistration::was_empty ? "empty" : need == EquipRegistration::aux_only
                                                                              ? "ours, its pair empty"
                                                                              : "another player's copy";
        if (need == EquipRegistration::was_dressed) {
            for (const auto& slot : slots_) {
                if (slot.actor != 0 && slot.actor == view->cur_actor) {
                    was = "P" + std::to_string(PlayerOf(slot.number)) + "'s";
                    break;
                }
            }
        }
        Say("the game's equip slot was " + was + ": our Link's EquipmentUser registered again (row 499; " +
            std::to_string(equip_fixes_) + " since the last line)");
        equip_said_ms_ = now_ms == 0 ? 1 : now_ms;
        equip_fixes_ = 0;
    }
}

std::vector<Director::TheirActor> Director::OtherPlayersActors(std::uint64_t link) const {
    // Every actor this Director shows for another player (copies, donors, parked PvP Players, any phase) and every
    // local co-op player's Link (a seat's Link is another player's for every game-wide one-player slot, as 0078/0080
    // and patches-v4 0006/0016). Never our own Link.
    std::vector<TheirActor> out;
    const auto add = [&](std::uint64_t actor, std::string who, bool player) {
        if (actor != 0 && actor != link) out.push_back(TheirActor{actor, std::move(who), player});
    };
    for (const auto& slot : slots_) add(slot.actor, "P" + std::to_string(PlayerOf(slot.number)) + "'s copy", slot.native);
    for (const auto& parked : live_pvp_parked_all_) {
        for (const auto& a : parked) add(a.load(std::memory_order_relaxed), "a parked PvP Player", true);
    }
    for (const auto& seat : CoopLocalGame::Seats()) {
        add(seat.actor, "local P" + std::to_string(seat.player + 1) + "'s Link", true);
    }
    return out;
}

void Director::KeepOurHealTarget(Guest& guest, std::uint64_t now_ms) {
    // Row 504 (reports/design-fix-504.md section 3, review-504 conditions 1-4) + row 527 (design-fix-527 3a). Calc
    // thread (NewFrame, the game's sead::MainThread, as row 499's write); one 4-byte store to M+0x468, re-read right
    // before it.
    const std::uint64_t link = CoopPose::FindPlayer(guest, input_.main_base);
    if (link == 0 || DressedByUs(link)) {
        heal_guard_.Forget();
        return;
    }
    // Row 527: the values compared and written are life receivers, [player+0x3e8] (main+0x2e6e860), read only from
    // real Players (a copy's real Player, a parked PvP Player, a seat Link); never the +0x18 actor id (fix-526 F1).
    std::vector<std::uint64_t> copies;
    std::vector<std::string> whose;
    bool any_actor = false;
    for (auto& t : OtherPlayersActors(link)) {
        any_actor = true;
        if (!t.player) continue;
        copies.push_back(t.actor);
        whose.push_back(std::move(t.who));
    }
    // review-504 s6 row504-far: kept for the whole co-op session (a far player's copy is deleted, often before our
    // Link changes scene), cleared when it ends; ~0 is ours to take back only once a copy was made in it.
    std::vector<std::uint32_t> ids;
    for (const std::uint64_t actor : copies) {
        std::uint32_t id = 0;
        if (guest.Read(actor + addr::kPlayerLifeReceiver, &id, sizeof id)) ids.push_back(id);
    }
    heal_session_.Frame(heal_coop_.load(std::memory_order_relaxed) || CoopLocalGame::HasSeats(), any_actor, ids);
    const std::optional<HealTargetView> view = ReadHealTarget(guest, input_.main_base, link, copies,
                                                              heal_session_.gone_ids, heal_session_.copy_seen);
    if (!view) {
        heal_guard_.Forget();
        return;
    }
    if (heal_link_said_ != link) {   // row 527 proof: our receiver is what the game writes solo (0x73/0x74-like)
        heal_link_said_ = link;
        Say("heal target: our Link's receiver " + Hex(view->ours) + " ([link+0x3e8], " + Hex(link) + "), slot " +
            Hex(view->cur) + " (row 527)");
    }
    const auto say = [&](const std::string& text) {
        if (heal_said_ms_ != 0 && now_ms < heal_said_ms_ + 2000) {
            ++heal_unsaid_;   // review-504 condition 3: the game may take the id back every frame
            return;
        }
        Say(text + (heal_unsaid_ != 0 ? " (" + std::to_string(heal_unsaid_) + " more since the last line)" : ""));
        heal_said_ms_ = now_ms == 0 ? 1 : now_ms;
        heal_unsaid_ = 0;
    };
    std::string who = view->kind == HealTargetKind::ours    ? "ours"
                      : view->kind == HealTargetKind::none  ? "none"
                      : view->kind == HealTargetKind::other ? "another actor's: left"
                                                            : "a gone copy's";
    for (std::size_t i = 0; i < copies.size(); ++i) {
        if (view->kind == HealTargetKind::copy && copies[i] == view->copy_actor) who = whose[i] + " " + Hex(copies[i]);
    }
    if (!heal_seen_valid_ || view->cur != heal_seen_) {
        heal_seen_ = view->cur;
        heal_seen_valid_ = true;
        say("heal target: GameData+0x468 = " + Hex(view->cur) + " (" + who + "; own [link+0x3e8] " + Hex(view->ours) +
            " at " + Hex(link) + ", +0x470 " + Hex(view->equip) + ")");
    }
    if (!heal_guard_.Step(link, *view, input_.scene, input_.local_event) || !WriteHealTarget(guest, *view)) return;
    heal_seen_ = view->ours;
    say("heal target was " + who + " " + Hex(view->cur) + ": our Link's receiver, own [link+0x3e8] " +
        Hex(view->ours) + ", taken back, heals and magic reach our Link again (rows 504/527)");
}

namespace {
std::atomic<int> g_player_id_ours{-1};   // fix-discord-u12: PlayerIdOurs
}  // namespace
int PlayerIdOurs() { return g_player_id_ours.load(std::memory_order_relaxed); }

void Director::KeepOurPlayerId(Guest& guest, std::uint64_t now_ms) {
    // Row 522 (reports/design-fix-522.md 4b). Calc thread (NewFrame, as the heal keeper); one 4-byte store to M+0x480,
    // re-read right before it; the same guards (3 steady frames, same known scene, our Link only) except our own event:
    // #346, the slot is taken back inside our cutscene too (HealGuard::Step through_event; coop_puppet.h).
    const std::uint64_t link = CoopPose::FindPlayer(guest, input_.main_base);
    if (link == 0 || DressedByUs(link)) {
        id_guard_.Forget();
        if (this == g_main_director.load(std::memory_order_relaxed)) g_player_id_ours.store(-1, std::memory_order_relaxed);
        return;
    }
    const std::vector<TheirActor> theirs = OtherPlayersActors(link);
    std::vector<std::uint64_t> actors;
    std::vector<std::uint32_t> ids;
    for (const auto& t : theirs) {
        actors.push_back(t.actor);
        std::uint32_t id = 0;
        if (guest.Read(t.actor + addr::kActorLinkId, &id, sizeof id)) ids.push_back(id);
    }
    id_session_.Frame(heal_coop_.load(std::memory_order_relaxed) || CoopLocalGame::HasSeats(), !actors.empty(), ids);
    const std::optional<HealTargetView> view =
        ReadPlayerIdSlot(guest, input_.main_base, link, actors, id_session_.gone_ids, PlayerIdTakesNone(id_session_));
    if (!view) {
        id_guard_.Forget();
        return;
    }
    std::string whose = view->kind == HealTargetKind::ours   ? "none"
                        : view->kind == HealTargetKind::none ? "none"
                        : view->kind == HealTargetKind::copy ? "a gone actor's"
                                                             : "none of theirs";
    for (const auto& t : theirs) {
        if (view->kind == HealTargetKind::copy && t.actor == view->copy_actor) whose = t.who;
    }
    const auto say = [&](const std::string& text) {
        if (id_said_ms_ != 0 && now_ms < id_said_ms_ + 2000) {
            ++id_unsaid_;
            return;
        }
        Say(text + (id_unsaid_ != 0 ? " (" + std::to_string(id_unsaid_) + " since the last line)" : ""));
        id_said_ms_ = now_ms == 0 ? 1 : now_ms;
        id_unsaid_ = 0;
    };
    // The one line that tells design-fix-522's candidates apart in a player log: 'ours: no' at the time of a failed
    // equip / Sheik trigger = C1.
    if (!id_seen_valid_ || view->cur != id_seen_) {
        id_seen_ = view->cur;
        id_seen_valid_ = true;
        say("player id slot: M+0x480 = " + Hex(view->cur) + " (ours: " +
            (view->kind == HealTargetKind::ours ? "yes" : "no") + ", our Link " + Hex(view->ours) + ", " + whose +
            (input_.local_event ? ", in our event" : "") + ")");
    }
    if (this == g_main_director.load(std::memory_order_relaxed)) {
        g_player_id_ours.store(view->kind == HealTargetKind::ours ? 1 : 0, std::memory_order_relaxed);
    }
    const bool through_event = PlayerIdThroughEvent(*view);
    // fix-discord-u12: one line per value the keeper leaves (not ours and not put back), with why: no co-op session
    // (solo), our own event (an unlisted id), or no known scene. 'ours: no' at a stuck quick-switch press = this.
    if (view->kind != HealTargetKind::ours && view->cur != id_kept_said_) {
        const char* why = !view->take                                ? "no co-op session (solo): left"
                          : input_.local_event && !through_event     ? "our event runs: after it"
                          : input_.scene.empty()                     ? "no known scene (a load): after it"
                                                                     : nullptr;
        if (why != nullptr) {
            id_kept_said_ = view->cur;
            // (fix-discord-u12-r3: the state that chose it, once per value: why copy_seen / coop were off, if so)
            Say("player id slot: M+0x480 = " + Hex(view->cur) + " not put back now: " + why + " (copy_seen " +
                (id_session_.copy_seen ? "yes" : "no") + ", coop " + (id_session_.coop ? "yes" : "no") + ", connected " +
                (heal_coop_.load(std::memory_order_relaxed) ? "yes" : "no") + ", seats " +
                (CoopLocalGame::HasSeats() ? "yes" : "no") + ", scene '" + input_.scene + "', event " +
                (input_.local_event ? "yes" : "no") + ") (fix-discord-u12)");
        }
    }
    if (view->kind == HealTargetKind::other && (!view->take || (input_.local_event && !through_event)) &&
        view->cur != id_left_said_) {
        id_left_said_ = view->cur;   // an actor that is none of ours or theirs: left, said once
        Say("player id slot: M+0x480 = " + Hex(view->cur) + " names none of the other players' actors: left" +
            std::string(view->take ? " while our event runs, taken back after it (audit v4-17 #1)" : "") + " (row 522)");
    }
    SayOurWear(guest, now_ms, view->kind == HealTargetKind::ours);
    if (!id_guard_.Step(link, *view, input_.scene, input_.local_event, through_event) || !WriteHealTarget(guest, *view)) {
        return;
    }
    id_seen_ = view->ours;
    say("player id slot: M+0x480 was " + whose + " " + Hex(view->cur) + ": our Link's id " + Hex(view->ours) +
        " put back (row 522" + std::string(input_.local_event ? "; in our event, #346" : "") + ")");
}

void Director::KeepCopiesMagic(Guest& guest, std::uint64_t now_ms) {
    // owner5c U1 (coop_magic_record.h). Calc thread (NewFrame, as the slot keepers); each write is one 4-byte store of
    // a record's value, re-read right before it (as the game's own record, an i32).
    constexpr std::uint64_t kRetryMs = 1000;   // a record not found is looked for again at most once a second
    constexpr std::uint64_t kSayEveryMs = 2000;
    const std::uint64_t link = CoopPose::FindPlayer(guest, input_.main_base);
    const std::vector<TheirActor> theirs = link == 0 ? std::vector<TheirActor>{} : OtherPlayersActors(link);
    for (auto it = magic_homes_.begin(); it != magic_homes_.end();) {   // forget the actors gone
        bool kept = it->first == link;
        for (const auto& t : theirs) kept = kept || t.actor == it->first;
        it = kept ? std::next(it) : magic_homes_.erase(it);
    }
    if (link == 0) {
        magic_agreed_.Forget();
        return;
    }
    const auto read = [&guest](std::uint64_t address, void* out, std::size_t size) {
        return guest.Read(address, out, size);
    };
    // `again`: a record not found is looked for again (kRetryMs). Real Players: theirs is made with them. Puppets and
    // donors (fix-owner5c-u1-r2, related case): the pack's Player-model actors are looked at once; most have none.
    const auto home = [&](std::uint64_t actor, bool again = true) -> std::optional<std::uint64_t> {
        const auto it = magic_homes_.find(actor);
        if (it != magic_homes_.end()) {
            if (it->second.at != 0 && CoopMagicRecord::StillThere(read, it->second.at)) return it->second.at;
            if (it->second.at == 0 && (!again || now_ms < it->second.tried_ms + kRetryMs)) return std::nullopt;
        }
        const auto at = CoopMagicRecord::Find(read, actor);
        magic_homes_[actor] = MagicHome{at.value_or(0), now_ms};
        return at;
    };
    const auto ours_at = home(link);
    std::int32_t ours = 0;
    const bool ours_read = ours_at && guest.Read(*ours_at, &ours, sizeof ours);
    if (ours_read) {   // fix-owner5c-u1-r2: our own record's changes, with or without other players (RecordWatch)
        if (magic_watched_ != link) {
            magic_watched_ = link;
            magic_watch_.Forget();
        }
        if (const auto line = magic_watch_.See(ours, now_ms)) Say("magic: " + *line + " (fix-owner5c-u1-r2)");
    }
    if (DressedByUs(link) || theirs.empty()) {
        magic_agreed_.Forget();
        return;
    }
    if (!ours_read) {
        if (magic_missing_said_ != link) {
            magic_missing_said_ = link;
            Say("magic: our Link's magic record not found (" + Hex(link) + "): the other players' real Players' "
                "records are left alone (owner5c U1)");
        }
        magic_agreed_.Forget();
        return;
    }
    std::set<std::uint64_t> seats;
    for (const auto& seat : CoopLocalGame::Seats()) seats.insert(seat.actor);
    struct Rec {
        std::uint64_t at;
        std::int32_t value;
        const TheirActor* who;
    };
    std::vector<Rec> recs;
    std::vector<std::int32_t> seat_values;
    for (const auto& t : theirs) {
        const auto at = home(t.actor, t.player);
        std::int32_t value = 0;
        if (!at || !guest.Read(*at, &value, sizeof value)) continue;
        if (magic_said_.insert(t.actor).second) {
            Say("magic: " + t.who + " " + Hex(t.actor) + " keeps its own magic record (" + Hex(*at) + ": " +
                std::to_string(value) + "; our Link's " + std::to_string(ours) + " at " + Hex(*ours_at) +
                "), which the game puts into PlayerStatus.MP: " +
                (seats.count(t.actor) != 0 ? "shared with ours (a seat plays our save)" : "kept equal to ours") +
                " (owner5c U1)");
        }
        recs.push_back(Rec{*at, value, &t});
        if (seats.count(t.actor) != 0) seat_values.push_back(value);
    }
    const std::int32_t want = magic_agreed_.Step(ours, seat_values);
    const auto put = [&](std::uint64_t at, std::int32_t old, const std::string& who) {
        std::int32_t now = 0;
        if (!guest.Read(at, &now, sizeof now) || now != old || !guest.Write(at, &want, sizeof want)) return;
        if (magic_said_ms_ != 0 && now_ms < magic_said_ms_ + kSayEveryMs) {
            ++magic_unsaid_;
            return;
        }
        Say("magic: record written by co-op (" + who + "'s own record would go into PlayerStatus.MP) " +
            std::to_string(old) + " -> " + std::to_string(want) + " (owner5c U1)" +
            (magic_unsaid_ != 0 ? " (" + std::to_string(magic_unsaid_) + " more since the last line)" : ""));
        magic_said_ms_ = now_ms == 0 ? 1 : now_ms;
        magic_unsaid_ = 0;
    };
    if (want != ours) put(*ours_at, ours, "our Link, a local seat's change");
    for (const auto& r : recs) {
        if (r.value != want) put(r.at, r.value, r.who->who + " " + Hex(r.who->actor));
    }
}

void Director::SayOurWear(Guest& guest, std::uint64_t now_ms, bool id_ours) {
    // Row 522 (reports/design-fix-522.md 4e), a log line only: at a change of what our Link really wears (its armor
    // links) or of the pause menu's flags. Flag != worn = the wear did not happen (C1/C2); flag == worn while the
    // player says "no change" = the look override (C4). Read at most every 250 ms.
    if (wear_read_ms_ != 0 && now_ms < wear_read_ms_ + 250) return;
    wear_read_ms_ = now_ms == 0 ? 1 : now_ms;
    GuestMemory memory(guest, input_.main_base);
    coop::host::PlayerReader reader(memory);
    coop::host::GameFlags flags(memory);
    const std::string links = reader.read_armor_links_text();
    const std::string armor = flags.get_string64(addr::kEquipArmorFlag).value_or("?");
    const std::string boots = flags.get_string64(addr::kEquipBootFlag).value_or("?");
    const std::string text = links + "|" + armor + "|" + boots;
    if (text == wear_said_) return;
    wear_said_ = text;
    const int equip = equip_slot_ours_.load(std::memory_order_relaxed);
    Say("our Link wears " + (links.empty() ? std::string("nothing in its armor links") : links) +
        " (flags: EquipArmor '" + armor + "' EquipBoot '" + boots + "'; M+0x470 ours: " +
        (equip == 1 ? "yes" : equip == 0 ? "no" : "?") + "; M+0x480 ours: " + (id_ours ? "yes" : "no") + "; row 522)");
}

bool Director::GameReplaced(Slot& slot, std::size_t i, const std::string& made) {
    if (slot.worn[i].empty() || slot.replaced_rewear[i] == slot.worn[i]) {
        return false;
    }
    slot.replaced_rewear[i] = slot.worn[i];
    Say("P" + std::to_string(slot.number) + " " + kGearNames[i] + " '" + slot.worn[i] + "': its slot holds " +
        (made.empty() ? std::string("nothing") : "'" + made + "'") +
        " (the game's equip from our save, after ours on a new actor): worn again (gear-refused-0130)");
    slot.worn[i].clear();   // Equip asks for it again (Wearable)
    return true;
}

// A worn sword or shield far from its puppet does not follow it: the game
// made it while the puppet was parked under the floor (Show::hide), or it
// stayed behind when the puppet came back up. It is worn again, so the game
// makes it anew at the puppet (and the in-hand state is set again for the
// new piece, Hold).
void Director::LeftBehind(Slot& slot, Guest& guest, std::uint64_t now_ms) {
    std::uint64_t parts = 0;
    std::uint64_t eu = 0;
    Vec3 own{};
    if (!ReadValue(guest, slot.actor + addr::kActorParts, parts) || parts == 0 ||
        !ReadValue(guest, parts + addr::kPartsEquipmentUser, eu) || eu == 0 ||
        !ReadValue(guest, slot.actor + addr::kActorPosition, own)) {
        return;
    }
    for (std::size_t i = 0; i < kGearSlots.size(); ++i) {
        const int s = kGearSlots[i];
        if (s < 0 || slot.worn[i].empty() || LeftOff(slot.worn[i])) {
            continue;  // (a piece left off the puppet, issue 232: its slot is not ours)
        }
        if (GearIsCarried(i) && (slot.in_hand & (1u << s)) == 0) {
            continue;  // put away, the game keeps a held item elsewhere (state 6)
        }
        const std::uint64_t link = eu + addr::kEquipSlots + addr::kEquipSlotStride * s;
        std::uint32_t id = 0xFFFFFFFFu;
        std::uint64_t holder = 0;
        std::uint64_t piece = 0;
        std::uint32_t state = 0;
        Vec3 at{};
        if (!ReadValue(guest, link + addr::kEquipSlotId, id) || id == 0xFFFFFFFFu ||
            !ReadValue(guest, link + addr::kEquipSlotHolder, holder) || holder == 0 ||
            !ReadValue(guest, holder + addr::kHolderActor, piece) || piece == 0 ||
            !ReadValue(guest, piece + addr::kActorState, state) || state != addr::kStatePresent ||
            !ReadValue(guest, piece + addr::kActorPosition, at)) {
            continue;
        }
        RefusedCopy(slot, guest, i, piece, now_ms);
        if (slot.worn[i].empty()) {
            continue;   // worn again (GameReplaced)
        }
        const float far = std::sqrt((at[0] - own[0]) * (at[0] - own[0]) +
                                    (at[1] - own[1]) * (at[1] - own[1]) +
                                    (at[2] - own[2]) * (at[2] - own[2]));
        if (!(far > kGearFar)) {
            slot.far_since_ms[i] = 0;
            slot.rewear_tries[i] = 0;  // where it belongs: a later miss may try again
            continue;
        }
        // Far on one reading may be a piece one frame behind a puppet that
        // jumped: it must still be far a moment later.
        if (slot.far_since_ms[i] == 0) {
            slot.far_since_ms[i] = now_ms;
            continue;
        }
        if (now_ms - slot.far_since_ms[i] < kFarForMs) {
            continue;
        }
        char text[32];
        std::snprintf(text, sizeof(text), "%.1f", static_cast<double>(far));
        const std::string what =
            "P" + std::to_string(slot.number) + " " + kGearNames[i] + " '" + slot.worn[i] + "'";
        if (slot.rewear_tries[i] >= kRewearTries) {
            if (slot.rewear_tries[i] == kRewearTries) {
                ++slot.rewear_tries[i];
                if (!slot.native && slot.number < kDonorBase) {
                    // fix-puppet-gear-rewear-refused-0144: the game keeps the piece it has (its equip of the same
                    // piece returns 0 and makes none), so wearing it again never brings it back: the puppet is
                    // made again with its gear, as for a piece no call takes off (issue 91). A real Player is
                    // never made again for a piece (looks G3).
                    Say(what + " still left behind (" + text + " away) after " + std::to_string(kRewearTries) +
                        " tries: the puppet is made again with its gear");
                    slot.remake = true;
                    return;
                }
                Say(what + " still left behind (" + text + " away) after " +
                    std::to_string(kRewearTries) + " tries: given up");
            }
            continue;
        }
        ++slot.rewear_tries[i];
        Say(what + " left behind (" + text + " away): worn again");
        slot.worn[i].clear();
        slot.far_since_ms[i] = 0;
        slot.rewear_ms = now_ms + kRewearMs;
    }
}

// One change of an equipment slot's state for a live puppet: a worn piece
// its player holds in the hand while the puppet's is put away, or the other
// way round. A piece just worn is put away, so only "in hand" is asked then.
// While the puppet plays the Ocarina (their command, as CoopOcarina::HandBind
// follows it) both hands hold the Ocarina, as on the player's own Link: every
// hand-slot piece is put away then, whatever their drawn bits say
// (held-ocarina-b: players saw a shield in the hand of an Ocarina player).
void Director::NativeGearStep(Slot& slot, const Target& target, std::uint64_t now_ms) {
    if (slot.hold_fighting != 0 && now_ms >= slot.hold_fighting_until_ms) {
        slot.hold_fighting = 0;   // (counted again; a new fight starts it over)
        slot.hold_fight_ms = {};
    }
    const std::uint8_t in_hand = NativeGear::InHand(slot.in_hand, slot.hold_known, slot.hold_fighting);
    SetNativeInHand(slot.number, in_hand);
    const bool any = in_hand != 0 || target.drawn.value_or(0) != 0 || slot.hold_fights != 0 || slot.flame.on;
    if (!any || (slot.native_gear_ms != 0 && now_ms - slot.native_gear_ms < NativeGear::kLineMs)) return;
    if (slot.native_gear_ms == 0) {   // (the first line a full kLineMs after the first piece)
        slot.native_gear_ms = std::max<std::uint64_t>(now_ms, 1);
        return;
    }
    slot.native_gear_ms = std::max<std::uint64_t>(now_ms, 1);
    std::string pieces;
    for (std::size_t i = 0; i < kGearSlots.size(); ++i) {
        const int s = kGearSlots[i];
        if (s < 0 || (in_hand & (1u << s)) == 0) continue;
        pieces += (pieces.empty() ? "" : ", ") + std::string(kGearNames[i]) + " '" + slot.worn[i] + "'";
    }
    Say("native gear: P" + std::to_string(slot.number) + " in hand " + (pieces.empty() ? "none" : pieces) +
        " (drawn " + Hex(target.drawn.value_or(0)) + "), fights " + std::to_string(slot.hold_fights) +
        (slot.hold_fighting != 0 ? " (slots " + Hex(slot.hold_fighting) + " not counted)" : std::string()) +
        ", flame " + (slot.flame.on ? "on" : "off") + (slot.native_parked ? ", parked" : ", shown"));
    slot.hold_fights = 0;
}

std::optional<Call> Director::Hold(Slot& slot, const Target& target, Guest& guest,
                                   std::uint64_t now_ms) {
    if (!target.drawn || now_ms < slot.hold_retry_ms || target.show == Show::hide) {
        return std::nullopt;
    }
    // The same rule as the hand bind in the live step: their command, else the
    // puppet's last play.
    const std::string their = target.anim ? target.anim->name : std::string();
    const std::string& playing = their.empty() ? slot.anim_name : their;
    const bool ocarina = CoopOcarina::HandBind::Playing(playing);
    std::uint64_t check_eu = 0;
    for (std::size_t i = 0; i < kGearSlots.size(); ++i) {
        const int s = kGearSlots[i];
        if (s < 0 || slot.worn[i].empty() || LeftOff(slot.worn[i])) {
            continue;  // (a piece left off the puppet, issue 232: its slot is not ours)
        }
        const auto bit = static_cast<std::uint8_t>(1u << s);
        const bool drawn = (*target.drawn & bit) != 0;
        const bool want = drawn && !ocarina;
        std::uint64_t parts = 0;
        std::uint64_t eu = 0;
        std::uint32_t id = 0;
        if (!ReadValue(guest, slot.actor + addr::kActorParts, parts) || parts == 0 ||
            !ReadValue(guest, parts + addr::kPartsEquipmentUser, eu) || eu == 0 ||
            !ReadValue(guest,
                       eu + addr::kEquipSlots + addr::kEquipSlotStride * s + addr::kEquipSlotId,
                       id) ||
            id == 0xFFFFFFFFu) {
            continue;  // the piece is not there (yet)
        }
        check_eu = eu;
        if (id != slot.hold_id[i]) {
            // Another piece than the one last set: the game makes a worn
            // piece again a moment after the equip call (seen 2026-11-09),
            // and the new one is put away whatever the old one was.
            slot.hold_id[i] = id;
            slot.hold_known = static_cast<std::uint8_t>(slot.hold_known & ~bit);
            slot.in_hand = static_cast<std::uint8_t>(slot.in_hand & ~bit);
        }
        if ((slot.hold_known & bit) != 0 && want == ((slot.in_hand & bit) != 0)) {
            continue;
        }
        if ((slot.hold_known & bit) == 0 && !want) {
            // Worn put away, as wanted: nothing to ask.
            slot.hold_known = static_cast<std::uint8_t>(slot.hold_known | bit);
            slot.hold_check_ms = now_ms + kHoldCheckMs;
            continue;
        }
        if (drawn && ocarina) {
            Say("P" + std::to_string(slot.number) + " " + kGearNames[i] + " '" + slot.worn[i] +
                "' put away while the Ocarina plays ('" + playing + "')");
        }
        slot.hold_slot = s;
        slot.hold_in_hand = want;
        slot.hold_check_ms = now_ms + kHoldCheckMs;  // let the change settle first
        Call c;
        c.function = input_.main_base + addr::kEquipChangeState;
        c.x[0] = eu;
        c.x[1] = static_cast<std::uint64_t>(s);
        c.x[2] = want ? addr::kEquipStateInHand : addr::kEquipStateAway;
        pending_ = Pending::hold;
        return c;
    }
    // Nothing to change: now and then, one piece set before is checked
    // against the game's own state of its slot (kEquipState), in turn.
    if (check_eu == 0 || slot.hold_check_ms == 0 || now_ms < slot.hold_check_ms) {
        return std::nullopt;
    }
    slot.hold_check_ms = now_ms + kHoldCheckMs;
    for (std::size_t n = 0; n < kGearSlots.size(); ++n) {
        const std::size_t i = (slot.hold_check_next + n) % kGearSlots.size();
        const int s = kGearSlots[i];
        if (s < 0 || slot.worn[i].empty() || (slot.hold_known & (1u << s)) == 0) {
            continue;
        }
        slot.hold_check_next = i + 1;
        slot.hold_slot = s;
        Call c;
        c.function = input_.main_base + addr::kEquipState;
        c.x[0] = check_eu;
        c.x[1] = static_cast<std::uint64_t>(s);
        pending_ = Pending::hold_check;
        return c;
    }
    return std::nullopt;
}

// The game's own setter, once a frame, after Pose wrote the transform.
std::optional<Call> Director::Move(Slot& slot, Guest& guest) {
    if (slot.moved_frame == frames_) {
        return std::nullopt;
    }
    slot.moved_frame = frames_;
    const bool owed = slot.body_move;
    slot.body_move = false;
    if (slot.vtable != input_.main_base + addr::kActorVtable) {
        return std::nullopt;  // not the actor class the setter is known for (a copy: said in its 'body:' line)
    }
    // sync-lag-0131-2 (row 380): never held for the game's queue. Row 398 (carry-fall-385-3, read in main+0x4c6630):
    // while a teleport still waits ([set+0x228] & 3) the setter does NOT drop ours: it starts from the waiting 3x4
    // (main+0x4c665c -> 0x4c6788), puts our place and rows over it and stores it again at set+0x1d0, so the waiting
    // teleport is always the LAST place asked. A body off its place still owes the call next frame (Drive: any gap
    // over kRestM; body_settle after a park). The picture does not wait for it: it is
    // written on their place every frame (DrawAt). carry-body-0121-3 waited up to 30 frames here: rc1 63 'did not
    // clear' / 'went after' lines, the body (and its frames at rest) up to 0.5 s behind.
    if (TeleportQueued(guest, slot.actor)) {
        if (slot.body_queued++ % kSayEvery == 0) {
            Say("P" + std::to_string(slot.number) + " body: a teleport still waits in the game: ours replaced its place (" +
                std::to_string(slot.body_queued) + " frames in a row; asked again next frame while off its place)");
        }
    } else {
        slot.body_queued = 0;
    }
    if (owed) {
        ++slot.body_set;
    }
    // Row 403 (coop_cloth.h KeepMotion): the setter is the game's teleport, which resets the copy's cloth (no
    // speed, no swing). A call that moves it no further than a step from the last call's place keeps the motion
    // (Finish, Pending::move); the first call for an actor, an unreadable place and a real warp keep the reset.
    Vec3 at{};
    const bool at_ok = ReadValue(guest, slot.actor + addr::kActorPosition, at);
    slot.cloth_keep = at_ok && slot.cloth_moved_at && slot.cloth_moved_actor == slot.actor &&
                      CoopCloth::KeepOnMove(slot.cloth_moved_at->data(), at.data());
    if (at_ok) {
        slot.cloth_moved_at = at;
        slot.cloth_moved_actor = slot.actor;
    } else {
        slot.cloth_moved_at.reset();
    }
    Call c;
    c.function = input_.main_base + addr::kSetMatrix;
    c.x[0] = slot.actor;
    c.x[1] = 0;
    pending_ = Pending::move;
    return c;
}

bool Director::TeleportQueued(Guest& guest, std::uint64_t actor) const {
    namespace m = CoopMoveProbe::addr;
    std::uint64_t p = actor;
    for (const std::uint64_t offset : {m::kActorComponents, m::kComponentPhysics, m::kPhysicsInner}) {
        if (p == 0 || !ReadValue(guest, p + offset, p)) {
            return false;
        }
    }
    std::uint32_t word = 0;
    return p != 0 && ReadValue(guest, p + kSetQueueWord, word) && (word & 3u) != 0;
}

// Row 11 animations: the game's own OneShotPhysicsCctSetGravityScale (main+0x29015a0, read in main.flat of build
// e0f3cc) finds any actor's character controller as cct = [[[[[actor + 0x270] + 0x50] + 0x20] + 0x10] + 8]
// (main+0xc70e80: [[actor + 0x270] + 0x50]) and calls [[cct] + 0x1f0] with x0 = cct and the scale in s0
// (coop_move_probe.h). The game itself puts 1.0 back the same way (main+0x27d443c, +0x27ffd00, +0x2800108,
// +0x2e70a54, +0x301a37c: fmov s0, #1.0 then that call), so shown = 1.0, parked = 0: no fall under the floor.
void Director::NativeHide(Slot& slot, Guest& guest) {
    if (slot.actor == 0) return;
    slot.native_hidden = true;
    std::uint32_t before = 0;
    if (guest.Fetch32(slot.actor + CoopCharColours::kActorFlags, 0, kNativeHideBits, &before)) {
        slot.native_hid_bits |= before & kNativeHideBits;
    }
    CoopCharColours::Game game;
    game.read = [&guest](std::uint64_t a, void* out, std::size_t n) { return guest.Read(a, out, n); };
    game.write = [&guest](std::uint64_t a, const void* in, std::size_t n) { return guest.Write(a, in, n); };
    CoopCharColours::HideGear(game, slot.actor, slot.native_hid_gear);
    // Its shadow: alpha 0, as the game's own setter writes it (kShadowAlpha, then kShadowDirty).
    std::uint64_t table = 0, controller = 0;
    float alpha = 0.0f;
    if (ReadValue(guest, slot.actor + addr::kActorParts, table) && table != 0 &&
        ReadValue(guest, table + kModelController, controller) && controller != 0 &&
        ReadValue(guest, controller + kShadowAlpha, alpha) && alpha != 0.0f) {
        const float zero = 0.0f;
        if (guest.Write(controller + kShadowAlpha, &zero, sizeof zero)) {
            if (!slot.native_shadow) slot.native_shadow = alpha;
            guest.Fetch32(controller + kModelDirty, kShadowDirty, 0, nullptr);
        }
    }
    if (!std::exchange(slot.native_hid_said, true)) {
        Say("P" + std::to_string(slot.number) + " parked real Player not drawn (visible bits " +
            Hex(slot.native_hid_bits) + " off, " + std::to_string(slot.native_hid_gear.size()) + " gear pieces, " +
            (slot.native_shadow ? "shadow alpha " + std::to_string(*slot.native_shadow) + " -> 0"
                                : std::string("no shadow alpha read")) +
            ")");
    }
}

void Director::NativeUnhide(Slot& slot, Guest& guest) {
    slot.native_hid_said = false;
    slot.native_hidden = false;
    if (slot.actor == 0) {
        slot.native_hid_bits = 0;
        slot.native_hid_gear.clear();
        slot.native_shadow.reset();
        return;
    }
    // Its shadow back: the alpha it had, only while it is still our 0 (one the game set meanwhile stays).
    if (const std::optional<float> was = std::exchange(slot.native_shadow, std::nullopt)) {
        std::uint64_t table = 0, controller = 0;
        float alpha = 1.0f;
        if (ReadValue(guest, slot.actor + addr::kActorParts, table) && table != 0 &&
            ReadValue(guest, table + kModelController, controller) && controller != 0 &&
            ReadValue(guest, controller + kShadowAlpha, alpha) && alpha == 0.0f &&
            guest.Write(controller + kShadowAlpha, &*was, sizeof *was)) {
            guest.Fetch32(controller + kModelDirty, kShadowDirty, 0, nullptr);
        }
    }
    if (const std::uint32_t back = std::exchange(slot.native_hid_bits, 0u); back != 0) {
        guest.Fetch32(slot.actor + CoopCharColours::kActorFlags, back, 0, nullptr);
    }
    CoopCharColours::Game game;
    game.read = [&guest](std::uint64_t a, void* out, std::size_t n) { return guest.Read(a, out, n); };
    game.write = [&guest](std::uint64_t a, const void* in, std::size_t n) { return guest.Write(a, in, n); };
    CoopCharColours::ShowOurGear(game, slot.actor, slot.native_hid_gear);
}

std::optional<Call> Director::NativeGravity(Slot& slot, Guest& guest) {
    // JUMP: 0 in the air with its player. fix-epona-seat-ride-command-0144: parked on the ground beside its horse copy,
    // it stands (lands by its own Land -> Wait) before the ride call: the ride never seats a copy in its Fall.
    const bool horse_ground = slot.native_parked && !slot.horse_ride.Bound() && HorseSeatWaits(slot);
    const float want = NativeGravityScale(slot.native_parked, slot.native_air, horse_ground);
    if (slot.native_no_cct || slot.native_gravity == want || slot.vtable != input_.main_base + addr::kActorVtable) {
        return std::nullopt;
    }
    namespace m = CoopMoveProbe::addr;
    std::uint64_t p = slot.actor;
    for (const std::uint64_t offset : {m::kActorComponents, m::kComponentPhysics, m::kPhysicsInner, m::kInnerHolder,
                                       m::kHolderCct}) {
        if (p == 0 || !ReadValue(guest, p + offset, p)) p = 0;
    }
    std::uint64_t vtable = 0;
    std::uint64_t function = 0;
    if (p == 0 || !ReadValue(guest, p, vtable) || vtable == 0 ||
        !ReadValue(guest, vtable + m::kSlotSetGravityScale, function) || function == 0) {
        slot.native_no_cct = true;
        Say("P" + std::to_string(slot.number) + " real Player: no character controller found: parked by re-pose only");
        return std::nullopt;
    }
    // Only a vtable in main's data and a function in main's text is called (never a pointer of a freed or other
    // object: a wrong chain is left alone, the re-pose keeps it parked).
    const std::uint64_t b = input_.main_base;
    if (vtable < b + addr::kMainDataStart || vtable >= b + addr::kMainEnd || function < b ||
        function >= b + addr::kMainTextEnd || (function & 3) != 0) {
        slot.native_no_cct = true;
        Say("P" + std::to_string(slot.number) + " real Player: its character controller's vtable " + Hex(vtable) +
            " / gravity call " + Hex(function) + " is not main's data / text: not called, parked by re-pose only");
        return std::nullopt;
    }
    Call c;
    c.function = function;
    c.x[0] = p;
    c.s0 = want;
    // (sync-lag-0131-2: the same scale given again is said once, then every kSayEvery calls)
    const bool again = slot.native_gravity == Slot::kGravityUnknown && slot.native_gravity_said == want;
    slot.native_gravity = want;
    slot.native_gravity_said = want;
    pending_ = Pending::gravity;
    if (!again) slot.native_gravity_again = 0;
    if (!again || ++slot.native_gravity_again % kSayEvery == 0) {
        Say("P" + std::to_string(slot.number) + " real Player gravity scale " +
            (want == 0.0f   ? (slot.native_parked ? "0 (parked)" : "0 (in the air with its player)")
             : horse_ground ? "1 (on the ground beside their horse copy)"
                            : "1 (shown)") +
            (again ? " again (" + std::to_string(slot.native_gravity_again) + " times since said)" : std::string()));
    }
    return c;
}

// sweep-fix-a A2 (rc0130 owner logs: 'gravity scale 0 (parked) again (20100 times since said)', a put-back every ~4
// frames): the park's setter is a queued teleport that keeps the body's speed (docs/native-puppets.md, measured,
// reports/held-bomb.md) and gravity scale 0 does not clear a speed already there (reports/carry-fall-385.md: the same
// 1.5 m put-back line in rc4). So once a park and after each put-back, the parked real Player's character controller
// (NativeGravity's chain) is given velocity {0,0,0} through its own SetLinearVelocity (only the proven class:
// CoopLiftPlayer::VelocityCallOk). Safe whatever else moves it: a speed 0 never adds a move, and the drift check stays.
std::optional<Call> Director::NativeStill(Slot& slot, Guest& guest) {
    if (!slot.native_still_owed) return std::nullopt;
    slot.native_still_owed = false;
    if (!slot.native_parked || slot.native_no_cct || slot.block == 0 ||
        slot.vtable != input_.main_base + addr::kActorVtable) {
        return std::nullopt;
    }
    std::uint64_t p = slot.actor;
    for (const std::uint64_t offset : CoopLiftPlayer::carried_gravity::kChain) {
        if (p == 0 || !ReadValue(guest, p + offset, p)) p = 0;
    }
    std::uint64_t vtable = 0, function = 0;
    if (p != 0 && ReadValue(guest, p, vtable) && vtable != 0) {
        ReadValue(guest, vtable + CoopLiftPlayer::thrown_velocity::kSlotSetLinearVelocity, function);
    }
    if (!CoopLiftPlayer::VelocityCallOk(input_.main_base, vtable, function)) {
        if (!slot.native_still_no_said) {
            slot.native_still_no_said = true;
            Say("P" + std::to_string(slot.number) + " parked real Player: its controller " + Hex(vtable) +
                " is not the proven class: its speed is not cleared (gravity 0 and the put-back only)");
        }
        return std::nullopt;
    }
    WriteValue(guest, slot.block + block::kNativeStill, std::array<float, 4>{});
    Call c;
    c.function = function;
    c.x[0] = p;
    c.x[1] = slot.block + block::kNativeStill;
    pending_ = Pending::gravity;  // (nothing to read back)
    return c;
}
static_assert(block::kNativeStill + 0x10 <= block::kSize);

std::optional<std::string> Director::OwnCommand(Guest& guest, std::uint64_t actor) {
    const std::uint64_t controller = actor != 0 ? Controller(guest, actor) : 0;
    if (controller == 0) return std::nullopt;
    return Playing(guest, controller);
}

// The AS controller of an actor; 0 when the chain is not there.
std::uint64_t Director::Controller(Guest& guest, std::uint64_t actor) {
    std::uint64_t p = actor;
    for (const std::uint64_t offset : addr::kControllerPath) {
        if (p == 0 || !ReadValue(guest, p + offset, p)) {
            return 0;
        }
    }
    return p;
}

// Slot 0's frame, when the controller has a slot 0 and its frame is a number.
std::optional<float> Director::Frame(Guest& guest, std::uint64_t controller) {
    std::int32_t count = 0;
    std::uint64_t slots = 0;
    std::uint64_t slot0 = 0;
    float frame = 0.0f;
    if (!ReadValue(guest, controller + addr::kSlotCount, count) || count <= 0 ||
        !ReadValue(guest, controller + addr::kSlots, slots) || slots == 0 ||
        !ReadValue(guest, slots, slot0) || slot0 == 0 ||
        !ReadValue(guest, slot0 + addr::kSlotFrame, frame) || !std::isfinite(frame)) {
        return std::nullopt;
    }
    return frame;
}

// design-forms-487 P1: main+0x815660's read of slot 0 (addr::kSlotPlayer's note), never a write or a call.
Director::FinishedRead Director::CommandFinished(Guest& guest, std::uint64_t main_base, std::uint64_t controller) {
    constexpr std::uint64_t kSlotStride = 0x48;
    FinishedRead r;
    std::int32_t count = 0;
    std::uint64_t slots = 0, slot0 = 0, player = 0, cur = 0;
    if (controller == 0 || !ReadValue(guest, controller + addr::kSlotCount, count) || count <= 0 ||
        !ReadValue(guest, controller + addr::kSlots, slots) || slots == 0 ||
        !ReadValue(guest, slots + kSlotStride * 0, slot0) || slot0 == 0 ||
        !ReadValue(guest, slot0 + addr::kSlotPlayer, player) || player == 0 ||
        !ReadValue(guest, player + addr::kPlayerCurrent, cur)) {
        return r;
    }
    r.player = true;
    if (cur == 0) {
        r.finished = true;
        return r;
    }
    std::int8_t sel = 0;
    if (!ReadValue(guest, player + addr::kPlayerSelect, sel)) {
        return r;
    }
    r.sel = sel;
    if (sel < 0) {
        r.finished = true;
        return r;
    }
    if (sel > 3) {
        return r;  // (the game reads the base entry then: not followed)
    }
    const std::uint64_t at = 8 * static_cast<std::uint64_t>(sel);
    std::uint64_t node = 0, state = 0;
    if (!ReadValue(guest, player + addr::kPlayerNodes + at, node)) {
        return r;
    }
    if (node == 0) {
        r.finished = true;
        return r;
    }
    r.cur_same = node == cur;
    std::uint64_t vtable = 0, fn = 0, fn_default = 0;
    if (ReadValue(guest, node, vtable) && vtable != 0 && ReadValue(guest, vtable + addr::kNodeFinishedFn, fn) &&
        main_base != 0 && ReadValue(guest, main_base + addr::kDefaultFinishedFnSlot, fn_default)) {
        r.node_default = fn != 0 && fn == fn_default;
    }
    if (!r.cur_same) {
        r.finished = false;  // a blend from the command before still runs (main+0x814cf0): not finished yet
        return r;
    }
    if (!r.node_default || !ReadValue(guest, player + addr::kPlayerStates + at, state) || state == 0) {
        return r;
    }
    std::uint8_t flag = 0;
    if (!ReadValue(guest, state + addr::kStateFinished, flag)) {
        return r;
    }
    r.flag = flag;
    r.finished = (flag & 1) != 0;
    return r;
}

std::optional<std::string> Director::Playing(Guest& guest, std::uint64_t controller, std::int32_t index) {
    constexpr std::uint64_t kSlotStride = 0x48;  // (coop_puppet.h, Animation: 0x48 bytes each, the first 8 the slot)
    std::int32_t count = 0;
    std::uint64_t slots = 0, slot0 = 0, text = 0;
    if (!ReadValue(guest, controller + addr::kSlotCount, count) || count <= 0 || index < 0 || index >= count ||
        !ReadValue(guest, controller + addr::kSlots, slots) || slots == 0 ||
        !ReadValue(guest, slots + kSlotStride * static_cast<std::uint64_t>(index), slot0) || slot0 == 0 ||
        !ReadValue(guest, slot0 + addr::kSlotName, text) || text == 0) {
        return std::nullopt;
    }
    // In 16-byte pieces that stay inside a 16-byte block (as PlayerReader reads it).
    std::string name;
    std::uint64_t at = text;
    while (name.size() < block::kAnimCapacity) {
        const std::uint64_t end = (at | 0xf) + 1;
        std::array<char, 16> piece{};
        const std::size_t n = static_cast<std::size_t>(end - at);
        if (!guest.Read(at, piece.data(), n)) {
            return std::nullopt;
        }
        for (std::size_t i = 0; i < n; ++i) {
            if (piece[i] == 0) {
                return name;
            }
            if (piece[i] < 0x20 || piece[i] > 0x7e) {
                return std::nullopt;
            }
            name += piece[i];
        }
        at = end;
    }
    return std::nullopt;  // no end within the buffer's size
}

// carry-fable-5 (CoopCarriedPose::WalkLayer): the Player AS's upper-body slot, never guessed: the slot of our own
// Link that plays 'LiftWait' (seen while our Link carries: final), else the first slot from 1 on whose command name
// holds 'Upper'. Scanned every 30 frames until final; what our Link's slots play is said once, and each find.
// carry-walk-fable-2: until such a find it is the AS file's own 'Upper' slot (CoopCarriedPose::kUpperSlot), not 0: a
// game whose own Link never carries (the held player's) found none, so its carrier's legs never walked.
std::int32_t Director::UpperSlot(Guest& guest) {
    static std::int32_t s_upper = CoopCarriedPose::kUpperSlot;
    static bool s_final = false, s_listed = false;
    static std::uint64_t s_scanned = 0, s_main = 0;
    if (input_.main_base != s_main) {  // a new game process
        s_main = input_.main_base;
        s_upper = CoopCarriedPose::kUpperSlot;
        s_final = s_listed = false;
        s_scanned = 0;
    }
    if (s_final || (s_scanned != 0 && frames_ - s_scanned < 30)) return s_upper;
    s_scanned = frames_ != 0 ? frames_ : 1;
    const std::uint64_t ours = CoopPose::FindPlayer(guest, input_.main_base);
    const std::uint64_t controller = ours != 0 ? Controller(guest, ours) : 0;
    std::int32_t count = 0;
    if (controller == 0 || !ReadValue(guest, controller + addr::kSlotCount, count) || count <= 1) return s_upper;
    std::int32_t found = 0;
    bool final = false;
    std::string found_name, list;
    for (std::int32_t i = 0; i < std::min(count, addr::kMaxAsSlots); ++i) {
        const std::optional<std::string> name = Playing(guest, controller, i);
        list += (i != 0 ? ", " : "") + std::to_string(i) + " '" + name.value_or("?") + "'";
        if (i == 0 || !name || final) continue;
        if (*name == CoopCarriedPose::kWalkCommand) {
            found = i;
            found_name = *name;
            final = true;
        } else if (found == 0 && CoopCarriedPose::UpperCommand(*name)) {
            found = i;
            found_name = *name;
        }
    }
    if (!std::exchange(s_listed, true)) {
        Say("carry walk layer: our Link's AS slots play: " + list + "; the upper-body slot is " +
            std::to_string(s_upper) + " (the AS file's 'Upper') unless one of them plays 'LiftWait'");
    }
    if (found != 0 && (found != s_upper || (final && !s_final))) {
        Say("carry walk layer: AS slot " + std::to_string(found) + " is the upper-body slot (our Link plays '" +
            found_name + "' on it" + (final ? ": final)" : ")") + "; all slots: " + list);
    }
    if (found != 0) s_upper = found;
    s_final = final;
    return s_upper;
}

std::optional<Call> Director::SetFrame(Slot& slot, std::uint64_t controller, float frame) {
    Call c;
    c.function = input_.main_base + addr::kSetAsFrame;
    c.x[0] = controller;
    c.x[1] = 0;  // slot 0
    c.s0 = frame;
    slot.frame_set_in = frames_;
    pending_ = Pending::frame;
    return c;
}

// One animation call for a live puppet in its scene, or none.
// - show: play the received command when it changes, then set its frame;
//   after that, set the frame only when a new sample finds it more than
//   kFrameSlack off, so the game's own playback runs in between.
// - hold: their command played as in show when the puppet has it (read back from its
//   slot 0, puppet-anim); else the frame it had when the hold began, every frame.
// - hide: nothing (it is out of sight).
std::optional<Call> Director::Animate(Slot& slot, const Target& target, Guest& guest,
                                      std::uint64_t now_ms) {
    if (target.show == Show::hide) {
        return std::nullopt;
    }
    const std::uint64_t controller = Controller(guest, slot.actor);
    if (controller == 0) {
        return std::nullopt;
    }
    const std::string who = "P" + std::to_string(slot.number);
    // puppet-anim (#36, the item-get pose): in their cutscene the puppet first tries their
    // command (the event's, e.g. holding up a chest's item) through the same play call. Once
    // played, the puppet's own slot 0 is read back the next frame: when it does not name that
    // command (the puppet has no such animation), the command is not tried again in this
    // hold and the puppet freezes at its frame as before (issue 194).
    bool hold_plays = false;
    if (target.show == Show::hold && target.anim && !target.anim->name.empty() &&
        target.anim->name.size() < block::kAnimCapacity &&
        target.anim->name != slot.cut_refused) {
        const std::string& name = target.anim->name;
        hold_plays = true;
        if (slot.anim_name == name && !slot.frame_to_set && slot.sync_next == 0 &&
            frames_ >= slot.cut_verify_frame) {
            const std::optional<std::string> playing = Playing(guest, controller);
            if (!playing || *playing != name) {
                slot.cut_refused = name;
                slot.anim_name.clear();  // played again once the hold ends
                hold_plays = false;
                Say(who + " has no '" + name + "' (their cutscene, its own is '" +
                    playing.value_or("?") + "'): held at its frame");
            }
        }
    }
    if (target.show != Show::hold) {
        slot.cut_refused.clear();
    }
    if (target.show == Show::hold && !hold_plays) {
        if (!slot.held_frame) {
            slot.held_frame = Frame(guest, controller);
            if (!slot.held_frame) {
                return std::nullopt;
            }
            if (anim_) {
                Say(who + " held");
            }
        }
        if (slot.frame_set_in == frames_) {
            return std::nullopt;  // once a frame
        }
        return SetFrame(slot, controller, *slot.held_frame);
    }
    if (slot.held_frame && anim_) {
        Say(who + " moves again");
    }
    slot.held_frame.reset();
    if (!target.anim || target.anim->name.empty() ||
        target.anim->name.size() >= block::kAnimCapacity) {
        return std::nullopt;
    }
    // carry-fable-6 (owner 12-03: "just have Link stand"): a carried player's copy is told the game's own stand
    // for the carried pose its player sends (CoopCarriedPose::ShownCommand; a _Carry twin's 'Wait' is Link's own).
    Anim shown = *target.anim;
    if (const std::string_view as = CoopCarriedPose::ShownCommand(shown.name, CoopPose::AsShown(PlayerOf(slot.number)));
        as != shown.name) {
        shown.name = std::string(as);
    }
    const Anim& anim = shown;
    // Backstop (puppet-anim, #36/#41, Hot Onion's idea): what the puppet's slot 0 really
    // plays is read now and then; another command than its player's, twice in a row, is
    // played again through the game's own play call (0x2022a0, below) and logged.
    if (target.show == Show::show && !slot.anim_name.empty() && anim.name == slot.anim_name &&
        !slot.frame_to_set && slot.sync_next == 0 && now_ms >= slot.backstop_ms) {
        slot.backstop_ms = now_ms + kBackstopMs;
        const std::optional<std::string> playing = Playing(guest, controller);
        if (playing && *playing != anim.name) {
            if (++slot.backstop_misses >= kBackstopMisses) {
                slot.backstop_misses = 0;
                ++slot.backstops;
                if (slot.backstops <= 3 || slot.backstops % 20 == 0) {
                    Say(who + " backstop: its own animation is '" + *playing + "', not '" +
                        anim.name + "': played again (" + std::to_string(slot.backstops) +
                        " so far)");
                }
                slot.anim_name.clear();  // played again just below
            }
        } else {
            slot.backstop_misses = 0;
        }
    }
    return PlayFollow(slot, anim, target.anim_serial, guest, controller, who);
}

std::optional<Call> Director::PlayFollow(Slot& slot, const Anim& anim, std::uint32_t serial, Guest& guest,
                                         std::uint64_t controller, const std::string& who) {
    if (anim.name != slot.anim_name) {
        const std::uint64_t text =
            slot.block + block::kAnimText + block::kAnimCapacity * slot.anim_buffer;
        std::array<char, block::kAnimCapacity> name{};
        std::memcpy(name.data(), anim.name.data(), anim.name.size());
        if (!guest.Write(text, name.data(), name.size())) {
            return std::nullopt;
        }
        slot.anim_buffer ^= 1;
        const float rate = std::isfinite(anim.rate) ? anim.rate : 1.0f;
        std::array<std::uint8_t, 0x30> request{};
        const float unset = -1.0f;
        // A sender's held pose (rate 0, e.g. a downed adult's DamageLStand) is played with no fade-in, as on the
        // sender's own Link (addr::FadeInFrames): at rate 0 the fade would never finish on this copy either.
        const float fade_in = addr::FadeInFrames(rate);
        const std::int32_t index = 0;
        std::memcpy(request.data() + 0x00, &slot.actor, 8);
        std::memcpy(request.data() + 0x08, &text, 8);
        std::memcpy(request.data() + 0x10, &index, 4);
        std::memcpy(request.data() + addr::kPlayRate, &rate, 4);
        std::memcpy(request.data() + addr::kPlayDefaultMorph, &unset, 4);
        std::memcpy(request.data() + addr::kPlayFadeIn, &fade_in, 4);
        // +0x20 skip-if-same stays 0: we only play a new name.
        const std::uint64_t at = slot.block + block::kPlayRequest;
        if (!guest.Write(at, request.data(), request.size())) {
            return std::nullopt;
        }
        slot.play_name = anim.name;
        slot.play_frame = std::isfinite(anim.frame) ? anim.frame : 0.0f;
        slot.play_serial = serial;
        slot.cut_verify_frame = frames_ + 1;  // a hold reads it back from the next frame
        Call c;
        c.function = input_.main_base + addr::kPlayAs;
        c.x[0] = at;
        pending_ = Pending::play;
        return c;
    }
    if (slot.frame_to_set) {
        return SetFrame(slot, controller, *slot.frame_to_set);
    }
    if (slot.sync_next > 0) {
        std::int32_t count = 0;
        ReadValue(guest, controller + addr::kSlotCount, count);
        if (slot.sync_next < std::min(count, addr::kMaxAsSlots)) {
            Call c;
            c.function = input_.main_base + addr::kSyncAsSlot;
            c.x[0] = slot.actor;
            c.x[1] = 0;
            c.x[2] = static_cast<std::uint64_t>(slot.sync_next);
            pending_ = Pending::sync;
            return c;
        }
        slot.sync_next = 0;
    }
    if (serial != slot.anim_serial) {
        slot.anim_serial = serial;
        // A still frame on a playing pose is not followed (FrameFollowed): the copy plays on, no snap back.
        const bool followed = FrameFollowed(slot.sample_name, slot.sample_frame, anim);
        slot.sample_name = anim.name;
        slot.sample_frame = anim.frame;
        if (!followed) {
            return std::nullopt;
        }
        const auto now = Frame(guest, controller);
        if (std::isfinite(anim.frame) &&
            (!now || std::fabs(*now - anim.frame) > kFrameSlack)) {
            if (anim_) {
                char buf[64];
                std::snprintf(buf, sizeof(buf), " frame %.1f -> %.1f", now.value_or(-1.0f),
                              anim.frame);
                Say(who + " '" + anim.name + "'" + buf);
            }
            return SetFrame(slot, controller, anim.frame);
        }
    }
    return std::nullopt;
}

// Issue 194 (coop_snap.h): a shown or held puppet drawn where its player is. Every jump of
// the place we are handed is logged ("target jump"; eased while shown, at once while held:
// their cutscene's samples move smoothly, so a jump then is a real teleport). The meter reads
// the puppet's place back from the game (what it drew since our last write) and logs each step
// past CoopSnap::kSnapM as a snap ("warp" past kWarpM).
// The puppet's held pieces, each as the actor the game keeps for it.
std::vector<Director::PieceActor> Director::Pieces(Slot& slot, Guest& guest) const {
    std::vector<Director::PieceActor> out;
    for (std::uint32_t s = 0; s < 8; ++s) {
        if (const std::uint64_t piece = PieceIn(slot, guest, s)) {
            out.push_back({piece, addr::kStatePresent});
        }
    }
    return out;
}

std::uint64_t Director::PieceIn(Slot& slot, Guest& guest, std::uint32_t s) const {
    std::uint64_t parts = 0;
    std::uint64_t eu = 0;
    if (s >= 8 || !ReadValue(guest, slot.actor + addr::kActorParts, parts) || parts == 0 ||
        !ReadValue(guest, parts + addr::kPartsEquipmentUser, eu) || eu == 0) {
        return 0;
    }
    const std::uint64_t link = eu + addr::kEquipSlots + addr::kEquipSlotStride * s;
    std::uint32_t id = 0xFFFFFFFFu;
    std::uint64_t holder = 0;
    std::uint64_t piece = 0;
    std::uint32_t state = 0;
    if (!ReadValue(guest, link + addr::kEquipSlotId, id) || id == 0xFFFFFFFFu ||
        !ReadValue(guest, link + addr::kEquipSlotHolder, holder) || holder == 0 ||
        !ReadValue(guest, holder + addr::kHolderActor, piece) || piece == 0 ||
        !ReadValue(guest, piece + addr::kActorState, state) || state != addr::kStatePresent) {
        return 0;
    }
    return piece;
}

// The shield on another player's body is the game's own item actor, with its own AI and chemistry: near a fire in OUR
// world the wooden one caught, burned up and its AI (Weapon_Shield_Deku.root.ainb BurnOutShieldDeku) told OUR player
// "Your Deku Shield burned up", though neither player lost one (a Trial shrine, run live-r2-1347). It burns away a
// frame after it catches (FixedBurningDuration 1), so it must not catch: asked every frame, any shield (the metal ones
// do not burn). A local co-op player's real Player wears a real shield: left alone.
void Director::RefuseShieldFire(Guest& guest) {
    constexpr int kShield = kGearSlots[1];
    static_assert(kShield == 4);
    for (Slot& slot : slots_) {
        if (slot.phase != Phase::live || slot.actor == 0 || CoopStandIn::IsStandIn(slot.actor_name) ||
            (slot.native && !RemoteNative(slot))) {
            continue;
        }
        const std::uint64_t piece = PieceIn(slot, guest, static_cast<std::uint32_t>(kShield));
        if (piece == 0 || CoopTorchFlame::RefuseFire(guest, piece) == 0) continue;
        if (slot.fireproof_shield != piece) {
            slot.fireproof_shield = piece;
            Say("P" + std::to_string(slot.number) + " shield " + Hex(piece) + " takes no fire in our game");
        }
    }
}

void Director::Park(Slot& slot, Guest& guest, const Vec3& position, std::uint64_t now_ms) {
    // The pieces first: with the puppet already under the floor, one that the game
    // still follows from the old place is what it trips over.
    for (const Director::PieceActor& p : Pieces(slot, guest)) {
        WriteValue(guest, p.actor + addr::kActorPosition, position);
        WriteValue(guest, p.actor + addr::kActorPositionRequest, position);
    }
    Pose(slot, guest, position, nullptr, now_ms);
    if (slot.body) {
        // A copy with a body: its body is parked with it through the game's setter (a bare write would leave
        // the body standing where the copy was, a wall nobody sees), once for each place it is parked at,
        // and the next show starts from a warp.
        if (!slot.body_parked || *slot.body_parked != position) {
            slot.body_parked = position;
            slot.body_move = true;
        }
        slot.body_last.reset();
        slot.body_rotation.reset();
        slot.body_drive.Reset();
    }
}

// A new actor, or none: the body rule knows nothing of the last one.
void Director::ResetBody(Slot& slot) {
    slot.body = false;
    slot.body_drive.Reset();
    slot.body_move = false;
    slot.body_said = false;
    slot.body_rotation.reset();
    slot.body_rest = slot.body_warp = slot.body_set = slot.body_yield = 0;
    slot.body_settle = 0;
    slot.body_queued = 0;
    slot.body_moved_max = 0.0f;
    slot.body_last.reset();
    slot.body_shown_at.reset();
    slot.body_shown_rotation.reset();
    slot.body_parked.reset();
    slot.cloth_moved_at.reset();
    slot.cloth_moved_actor = 0;
    slot.cloth_keep = false;
    slot.cloth_kept = slot.cloth_reset = 0;
}

// The Link this game simulates, as a body (his actor's place and his age by his actor's name), read once a
// frame; unset when there is none (a load, the title): nothing to give way to then.
std::optional<CoopPuppetBody::Capsule> Director::OwnBody(Guest& guest) {
    if (own_body_frame_ == frames_) {
        return own_body_;
    }
    own_body_frame_ = frames_;
    own_body_.reset();
    constexpr std::uint64_t kActorName = 0x260;  // as NameFits
    const std::uint64_t player = CoopPose::FindPlayer(guest, input_.main_base);
    Vec3 feet{};
    std::uint64_t text = 0;
    std::array<char, 32> name{};
    if (player != 0 && ReadValue(guest, player + addr::kActorPosition, feet) &&
        ReadValue(guest, player + kActorName, text) && text != 0 &&
        guest.Read(text, name.data(), name.size() - 1)) {
        own_body_ = CoopPuppetBody::LinkBody(feet, CoopPuppetBody::AdultName(name.data()));
    }
    return own_body_;
}

// Row 312 round 5: our Link's own lift, from the game's own state: the Player's BSA ([actor+0x270]+0x188, as the
// crawl and the bosses read it) action verbs, slot 0 main and slot 1 sub (CoopBossNative::addr::ActionVerbAt;
// CoopLiftPlayer::verb for the values). Read once a frame; a change is logged once.
std::optional<CoopLiftPlayer::OurLift> Director::OwnLift(Guest& guest) {
    if (own_lift_frame_ == frames_ && frames_ != 0) {
        return own_lift_;
    }
    // Round 6 (CoopLiftPlayer::PickUpStarts): the reading of the frame just before; none when it was not read then.
    own_lift_before_ = own_lift_frame_ + 1 == frames_ ? own_lift_ : std::nullopt;
    own_lift_frame_ = frames_;
    own_lift_.reset();
    namespace ba = CoopBossNative::addr;
    const std::uint64_t player = CoopPose::FindPlayer(guest, input_.main_base);
    std::uint64_t table = 0;
    std::uint64_t bsa = 0;
    std::int32_t main = 0;
    std::int32_t sub = 0;
    if (player != 0 && ReadValue(guest, player + ba::kActorComponents, table) && table != 0 &&
        ReadValue(guest, table + ba::kComponentBsa, bsa) && bsa != 0 &&
        ReadValue(guest, ba::ActionVerbAt(bsa, CoopLiftPlayer::kMainSlot), main) &&
        ReadValue(guest, ba::ActionVerbAt(bsa, CoopLiftPlayer::kSubSlot), sub)) {
        own_lift_ = CoopLiftPlayer::LiftOfVerbs(main, sub);
    }
    // Round 7: what our Link's Lifter holds (coop_lift_player.h namespace held): its state and the held actor's id.
    own_held_.reset();
    own_lifter_ = 0;
    std::uint64_t lifter = 0;
    CoopLiftPlayer::GameHeld g;
    if (table != 0 && ReadValue(guest, table + CoopLiftPlayer::held::kComponentLifter, lifter) && lifter != 0 &&
        ReadValue(guest, lifter + CoopLiftPlayer::held::kLifterState, g.state) &&
        ReadValue(guest, lifter + CoopLiftPlayer::held::kLifterHeldId, g.id)) {
        own_held_ = g;
        own_lifter_ = lifter;  // lift-model: the let-go call's x0 (LetGoCall)
    }
    if (own_held_.has_value() != own_held_read_said_) {
        own_held_read_said_ = own_held_.has_value();
        Say(own_held_ ? "our Link's Lifter read (what it holds keys the lift)"
                      : "our Link's Lifter not read: the lift keys on the verbs alone");
    }
    g_our_lift.store(own_lift_ ? static_cast<int>(*own_lift_) : -1, std::memory_order_relaxed);
    g_our_main_verb.store(own_lift_ ? main : -1, std::memory_order_relaxed);  // (own_lift_: the verbs were read)
    const bool throws = own_lift_.has_value() && main == CoopLiftPlayer::verb::kThrow;
    g_our_throw.store(throws, std::memory_order_relaxed);
    if (throws) own_throw_ms_ = std::max<std::uint64_t>(SteadyMs(), 1);  // carry-smooth-0121 (ReleaseLeft's start)
    // (release: OurLinkLiftRead takes the lift and the throw of one read)
    g_our_lift_ms.store(std::max<std::uint64_t>(SteadyMs(), 1), std::memory_order_release);
    // lift-throw-0131: the Lifter's own throw words (main+0x2e511a0 writes them: mode +0x264, kind +0x268, the speed
    // vector +0x258..+0x260, the two speeds +0x29c / +0x2a0), once per throw (row 419: logged only; nothing of ours sends a speed).
    if (throws && !own_throw_said_ && own_lifter_ != 0) {
        own_throw_said_ = true;
        std::uint32_t mode = 0, kind = 0;
        Vec3 v{};
        float s1 = 0.0f, s2 = 0.0f;
        ReadValue(guest, own_lifter_ + 0x264, mode);
        ReadValue(guest, own_lifter_ + 0x268, kind);
        ReadValue(guest, own_lifter_ + 0x258, v);
        ReadValue(guest, own_lifter_ + 0x29c, s1);
        ReadValue(guest, own_lifter_ + 0x2a0, s2);
        char buf[200];
        std::snprintf(buf, sizeof(buf),
                      "our Link throws: its Lifter's throw mode %u kind %u, speed (%.2f %.2f %.2f), speeds %.2f %.2f",
                      mode, kind, v[0], v[1], v[2], s1, s2);
        Say(buf);
    } else if (!throws) {
        own_throw_said_ = false;
    }
    if (own_lift_ && own_lift_ != own_lift_said_) {
        own_lift_said_ = own_lift_;
        Say(std::string("our Link's lift (action verbs main ") + std::to_string(main) + ", sub " +
            std::to_string(sub) + "): " + CoopLiftPlayer::LiftText(*own_lift_));
    } else if (!own_lift_ && !own_lift_read_said_ && player != 0) {
        own_lift_read_said_ = true;
        Say("our Link's action verbs not read (BSA): the lift falls back to its animation name");
    }
    return own_lift_;
}

// lift-model (CoopLiftPlayer::LetGo, release::kLetGo): every way a held copy leaves our Link's hands that is not
// the game's own (a refused or freed lift placed again, LiftYield's cap, a hide that parks it, its player gone or a
// re-make that deletes it) first asks the game to let go by its own drop, while the copy still lives.
bool Director::LetGoFirst(Slot& slot, Guest& guest, bool kept, const char* what) {
    if (!g_watch_places.load(std::memory_order_relaxed) ||
        !CoopLiftPlayer::LiftKeyed(slot.number, slot.native, slot.actor_name) || slot.actor == 0) {
        return false;
    }
    if (slot.let_go_frame == frames_ && frames_ != 0) {
        return slot.let_go_now;  // judged already this frame (a re-make is both drawn and deleted)
    }
    slot.let_go_frame = frames_;
    slot.let_go_now = false;
    OwnLift(guest);  // own_held_ / own_lifter_ of this frame
    bool held = false;
    std::uint32_t copy_id = CoopLiftPlayer::held::kNoId;
    if (own_held_ && own_lifter_ != 0 && ReadValue(guest, slot.actor + CoopLiftPlayer::held::kActorId, copy_id)) {
        held = CoopLiftPlayer::HeldOf(*own_held_, copy_id) == CoopLiftPlayer::HeldBy::this_copy;
    }
    const std::string who = "P" + std::to_string(slot.number);
    if (CoopLiftPlayer::release::WaitsForEvent(held, input_.local_event)) {
        // Row 448: our own event holds our Link (a loading zone, door, warp): the game's event owns the carry. No
        // let-go call (it crashed the game inside a scene exit), and the copy is not parked or deleted under it.
        slot.let_go_owed = false;
        slot.let_go_now = true;
        if (!slot.let_go_event_said) {
            slot.let_go_event_said = true;
            Say(who + " lift: our Link's Lifter holds this copy as it is " + what +
                " in our own event: the game's event keeps the carry (no let-go call until it ends)");
        }
        return true;
    }
    slot.let_go_event_said = false;
    switch (slot.let_go.Frame(held, kept)) {
    case CoopLiftPlayer::LetGo::Do::let_go:
        slot.let_go_owed = true;
        slot.let_go_now = true;
        if (slot.let_go.Tries() == 1) {
            Say(who + " lift: our Link's Lifter still holds this copy as it is " + what +
                ": the game lets go first (its own drop)");
        }
        return true;
    case CoopLiftPlayer::LetGo::Do::gave_up:
        slot.let_go_owed = false;
        Say(who + " lift: our Link's Lifter still holds this copy after " +
            std::to_string(CoopLiftPlayer::release::kTries) + " let-go calls: " + what + " anyway");
        return false;
    case CoopLiftPlayer::LetGo::Do::nothing:
        break;
    }
    return false;
}

std::optional<Call> Director::LetGoCall(Slot& slot) {
    if (!slot.let_go_owed) return std::nullopt;
    slot.let_go_owed = false;
    if (own_lifter_ == 0 || own_lift_frame_ != frames_) return std::nullopt;  // the Lifter not read this frame
    Call c;
    c.function = input_.main_base + CoopLiftPlayer::release::kLetGo;
    c.x[0] = own_lifter_;
    c.x[1] = 1;  // drop (0 would only finish a pick-up)
    return c;
}

// lift-anim-0131 order 2 (CoopCarriedPose::Carriers has the rules): on a third game the carrier is its real Player,
// whose Lifter holds the carried player's donor (ThirdHoldCall), but whose own action AI was never asked the game's
// Lift, so it walked arms down. While its Lifter holds the donor and its player's sample names a Lift* command (the
// carry on that player's own screen), the command is played on its slot 0 through the game's play call, as a puppet's
// (Animate), and its AI's own slot-0 plays are skipped (hookshot's 0049/0059 wraps). Every other real Player: one bit
// read. Released the frame its Lifter lets go or the sample leaves the carry.
std::optional<Call> Director::CarrierPoseCall(Slot& slot, const Target* target, Guest& guest) {
    if (slot.number >= CoopCarriedPose::Carriers::kNumbers) return std::nullopt;
    auto& carriers = CoopCarriedPose::TheCarriers();
    const std::uint8_t number = static_cast<std::uint8_t>(slot.number);
    std::string command = target != nullptr && target->anim ? target->anim->name : std::string();
    // Rows 435/436 (owner rc0130: "carry animation stops immediately"): a carried object's holder samples a Lift*
    // command only for the pick-up; after it the sample is a stand or a move. A player carry is as before (its
    // samples are Lift* for the whole carry).
    // Owner 4f9b8f29c (B 15004-15037: a first take that settled only after the pick-up; no 'carries on this game'
    // line for that whole carry): the kept command was forgotten on every frame the Lifter did not hold yet, so a
    // late take had none and the holder ran arms down with the thing on its hand. No memory now: whenever its Lifter
    // holds an object and the sample is no Lift* command, the command is the game's own lift-up, which ends arms up
    // (CoopCarriedPose::HeldObjectCommand). Its body poses come on top (HolderTakesPose): this clip is what shows
    // under them, and all that shows if no pose comes.
    // carry-fable-5 (CoopCarriedPose::WalkLayer): once its upper slot shows 'LiftWait' (asked below), slot 0 follows
    // its player's sampled stand or move instead of the pinned clip, so its legs walk under the raised arms.
    static std::array<CoopCarriedPose::WalkLayer, CoopCarriedPose::Carriers::kNumbers> s_walk;
    CoopCarriedPose::WalkLayer& walk = s_walk[number];
    const std::string sample = command;
    // carry-fable-5 (owner 7c3cbe93f, his shot of the held game: the carrier stands arms down with the player at its
    // waist): a player carry's samples are NOT Lift* after the pick-up either (its player's slot 0 plays 'Wait' or
    // 'Move' under the Lift sub action: B 11329 'carry pose released' 1 s after every take). So a held player counts
    // as a held thing here: the same lift-up clip, and the same walk layer.
    // Row 501 F1: an object its Lifter is about to take (arming: ObjectHoldCall waits for the arms) counts as held
    // here, so the carry variables and 'CommonUpper' come BEFORE the game pins it to the hand.
    // fix-carry-npc-horizontal-0144-3: and a player a character carrier's Lifter is about to take (ThirdHoldCall).
    const bool arming = (slot.object_actor != 0 && slot.object_arming) || (slot.third_carried != 0 && slot.third_arming);
    const bool holds_object = (slot.object_actor != 0 && slot.object_last_held) || arming ||
                              (slot.third_carried != 0 && slot.third_last_held);
    // carry-walk-fable-4 (owner cd044db67: "gliding while carrying persists"): slot 0 follows its player's sampled
    // stand or move from the first frame, not only once the upper slot shows the carry: the pinned one-shot 'LiftUp'
    // under a moved body WAS the glide (b1965401a; A 12193, 12438). The arms are the upper slots' 'CommonUpper'.
    const bool legs = holds_object && !sample.empty() && !CoopCarriedPose::CarrierCommand(sample);
    if (!legs) command = std::string(
        CoopCarriedPose::HeldObjectCommand(command, holds_object));
    // Row 414: an object its Lifter holds for its player is a carry too (arms up, as on its player's screen).
    const bool carrying = ((slot.third_carried != 0 && slot.third_last_held) ||
                           (slot.object_actor != 0 && slot.object_last_held) || arming) &&
                          slot.actor != 0 && slot.block != 0 &&
                          (legs || CoopCarriedPose::CarrierCommand(command)) && command.size() < block::kAnimCapacity;
    const bool was = carriers.Held(number);
    // carry-walk-fable-4: LiftableType and UsingItem, as its player's own game has them (LiftableType 8 once nothing
    // is held), by the game's own setter; from its first carry on for as long as the slot lives (a call only when a
    // sampled value changed, or on the re-write below while it carries).
    static std::array<bool, CoopCarriedPose::Carriers::kNumbers> s_vars{};
    // (row 501: `in_carry` false after the carry: EquipShield is never written then, CoopAsVars::IsCarryOnlyVar)
    const auto CarryVars = [&](bool in_carry) -> std::optional<Call> {
        if (target == nullptr || slot.actor == 0 || slot.block == 0) return std::nullopt;
        const auto read = [&guest](std::uint64_t a, void* out, std::size_t n) { return guest.Read(a, out, n); };
        const auto write = [&guest](std::uint64_t a, const void* in, std::size_t n) { return guest.Write(a, in, n); };
        const auto ask = slot.as_vars.Next(read, write, slot.actor, slot.block, target->as_vars, frames_, true,
                                           in_carry);
        if (!ask) return std::nullopt;
        Call c;
        c.function = ask->function;
        c.x[0] = ask->x0;
        c.x[1] = ask->x1;
        c.x[2] = ask->x2;
        c.s0 = ask->s0;
        pending_ = Pending::as_var;
        return c;
    };
    const auto IntOf = [&](std::size_t i) -> std::string {
        if (target == nullptr || !target->as_vars || !target->as_vars->ints) return "?";
        const std::int32_t v = (*target->as_vars->ints)[i];
        return v == coop::protocol::kAsVarIntUnsent ? "?" : std::to_string(v);
    };
    // carry-walk-fable-5: the game's own carry request this real Player's animation component was handed and not yet
    // taken back (below), and what that channel held before (texts inline). carry-walk-fable-7: channel 1, the
    // Lift sub action's (CoopCarriedPose::kWalkChannel), not the main state's channel 0.
    static std::array<bool, CoopCarriedPose::Carriers::kNumbers> s_handed{}, s_kept_any{};
    static std::array<std::array<std::uint8_t, CoopCarriedPose::kWalkRequestBytes>,
                      CoopCarriedPose::Carriers::kNumbers> s_kept{};
    if (slot.actor == 0) s_handed[number] = false;
    // carry-leftovers-0131: lines 'after the carry ... written' said this carry (at most kAfterSays; reset when the
    // mirror turns on).
    static std::array<std::uint32_t, CoopCarriedPose::Carriers::kNumbers> s_after_says{};
    constexpr std::uint32_t kAfterSays = 3;
    if (!carrying && !was && !walk.Syncing() && !s_handed[number]) {
        // Review rca-review-fable: after a throw its player's own game still samples the carry values for some
        // frames, so the mirror is not dropped at the carry's end: the sampled values are written until they are
        // 'nothing held', and it does not stand in the carry pose after the throw.
        // carry-leftovers-0131 (review-carry-fable-s2 'Done for 0.13.0'): it was never dropped at all, so for the
        // rest of the slot's life every UsingItem of its player (an item drawn, used, put away) was written on its
        // real Player outside any carry, and every sampled change logged a line. Now it ends once its player's
        // sampled LiftableType is kLiftableNothing and both values are written (the game's own code owns them
        // again, as before the first carry); the next carry turns it on again (want_upper below).
        if (!s_vars[number]) return std::nullopt;
        auto c = CarryVars(false);
        const std::string p = "P" + std::to_string(PlayerOf(slot.number));
        if (c) {
            if (++s_after_says[number] <= kAfterSays) {
                Say(p + " real Player after the carry: its player's LiftableType " + IntOf(1) + " / UsingItem " +
                    IntOf(2) + " written on it" + (s_after_says[number] == kAfterSays ? " (no more of these lines "
                                                                                       "this carry)" : ""));
            }
            return c;
        }
        const bool nothing = target != nullptr && target->as_vars && target->as_vars->ints &&
                             (*target->as_vars->ints)[CoopAsVars::kLiftableTypeVar - CoopAsVars::kIntsAt] ==
                                 CoopAsVars::kLiftableNothing;
        if (nothing && slot.as_vars.CarryWritten(*target->as_vars)) {
            s_vars[number] = false;
            Say(p + " real Player after the carry: its player holds nothing (LiftableType " + IntOf(1) +
                ", UsingItem " + IntOf(2) + " written): its carry variables are its own game's again");
        }
        return std::nullopt;
    }
    // Review carry-design-a: its own code may write these from its own (not carrying) state, so while it carries
    // they are read back and written again; about once a second a line says what the game kept.
    // Row 501 F2 (design-fix-501: 8 of 9 first read-backs of a bomb take read 'LiftableType 8 (its player's 4)': the
    // game puts its own back at the take, and with the old fixed 10-frame wait 'CommonUpper' played no carry pose for
    // up to 10 frames each time): read back EVERY frame while carrying or arming (F1), and written again on the frame
    // one differs. Also what F1 waits on (slot.carry_vars_kept). F4c: once a carry, before our first write of it, the
    // real Player's own WeaponType and EquipShield next to its player's.
    static std::array<bool, CoopCarriedPose::Carriers::kNumbers> s_proof{};
    if (!carrying) {
        slot.carry_vars_kept = false;
        slot.carry_arms_shown = false;
        s_proof[number] = false;
    }
    if (carrying && s_vars[number] && target != nullptr && target->as_vars && target->as_vars->ints) {
        constexpr std::uint64_t kCarryVarsSayEvery = 60;
        static std::array<std::uint64_t, CoopCarriedPose::Carriers::kNumbers> s_said{};
        static std::array<std::uint32_t, CoopCarriedPose::Carriers::kNumbers> s_kept{}, s_over{};
        struct GuestMemory final : coop::host::GameMemory {
            Guest& g;
            std::uint64_t base;
            GuestMemory(Guest& guest_in, std::uint64_t base_in) : g(guest_in), base(base_in) {}
            std::uint64_t main_base() const override { return base; }
            bool read(std::uint64_t address, std::span<std::uint8_t> out) override {
                return g.Read(address, out.data(), out.size());
            }
        } memory(guest, input_.main_base);
        const auto read = [&guest](std::uint64_t a, void* out, std::size_t n) { return guest.Read(a, out, n); };
        const std::uint64_t as = CoopAsVars::Writer::AsOf(read, slot.actor);
        const auto Own = [&](std::size_t i) -> std::optional<std::int32_t> {
            const std::int32_t h = slot.as_vars.Handle(i);
            if (h < 0 || as == 0) return std::nullopt;
            if (CoopAsVars::IsBool(i)) {
                const auto b = coop::host::as_bool(memory, as, h);
                return b ? std::optional<std::int32_t>(*b ? 1 : 0) : std::nullopt;
            }
            return coop::host::as_s32(memory, as, h);
        };
        const auto Want = [&](std::size_t i) -> std::optional<std::int32_t> {
            if (!CoopAsVars::Writer::Has(*target->as_vars, i)) return std::nullopt;
            return static_cast<std::int32_t>(CoopAsVars::Writer::Value(*target->as_vars, i));
        };
        constexpr std::array<std::size_t, 4> kCarry{CoopAsVars::kLiftableTypeVar, CoopAsVars::kUsingItemVar,
                                                    CoopAsVars::kWeaponTypeVar, CoopAsVars::kEquipShieldVar};
        const auto Text = [](const std::optional<std::int32_t>& v) { return v ? std::to_string(*v) : std::string("?"); };
        bool known = true;
        for (const std::size_t i : kCarry) known = known && slot.as_vars.Handle(i) != CoopAsVars::Writer::kUnknown;
        if (!s_proof[number] && known) {
            s_proof[number] = true;
            Say("P" + std::to_string(PlayerOf(slot.number)) + " real Player at the take, its own before our writes: " +
                "WeaponType " + Text(Own(CoopAsVars::kWeaponTypeVar)) + " (its player's " +
                Text(Want(CoopAsVars::kWeaponTypeVar)) + "), EquipShield " +
                Text(Own(CoopAsVars::kEquipShieldVar)) + " (its player's " +
                Text(Want(CoopAsVars::kEquipShieldVar)) + ") (row 501 F4c)");
        }
        std::string now;
        bool all = true, any = false;
        for (const std::size_t i : kCarry) {
            const auto want = Want(i);
            if (slot.as_vars.Handle(i) == -1 || !want) continue;  // not in this AS, or not sent: nothing to keep
            const auto v = Own(i);
            any = true;
            if (!v) {
                all = false;
                continue;
            }
            all = all && *v == *want;
            now += " " + std::string(CoopAsVars::NameOf(i)) + " " + std::to_string(*v) + " (its player's " +
                   std::to_string(*want) + ")";
        }
        slot.carry_vars_kept = any && all;
        if (any) ++(all ? s_kept : s_over)[number];
        if (any && !all) slot.as_vars.ReassertCarry();
        if (!now.empty() && frames_ - s_said[number] >= kCarryVarsSayEvery) {
            s_said[number] = frames_;
            Say("P" + std::to_string(PlayerOf(slot.number)) + " real Player's carry variables read back:" + now +
                "; since the last line " + std::to_string(s_kept[number]) + " frame(s) kept, " +
                std::to_string(s_over[number]) + " overwritten by the game (written again on that frame)");
            s_kept[number] = 0;
            s_over[number] = 0;
        }
    }
    if (carriers.SteppedIn(number, frames_)) return std::nullopt;  // once a frame (Carriers::Frame), before any read
    const std::uint64_t controller = carrying ? Controller(guest, slot.actor) : 0;
    const std::optional<std::string> playing = controller != 0 ? Playing(guest, controller) : std::nullopt;
    const auto d = carriers.Frame(number, frames_, carrying, slot.actor, controller, playing, command,
                                  CoopCarriedPose::SteadyMs());
    const std::string who = "P" + std::to_string(PlayerOf(slot.number));
    using Do = CoopCarriedPose::Rule::Do;
    if (!was && carriers.Held(number)) {
        Say(who + " carries on this game: its real Player held in its carry '" + command + "' (was '" +
            playing.value_or("?") + "')");
    }
    // carry-fable-5, the walk layer's own step (not on a frame slot 0 is played: one call a step).
    if (d != Do::play) {
        using Walk = CoopCarriedPose::WalkLayer::Do;
        const std::int32_t upper = carrying && holds_object ? CoopCarriedPose::kUpperSlot : 0;
        const bool wanted = upper > 0 && carriers.Held(number) && !CoopCarriedPose::CarrierCommand(sample);
        const std::optional<std::string> upper_now =
            wanted && controller != 0 ? Playing(guest, controller, upper) : std::nullopt;
        // (review carry-design-a: only when slot U reads on the CARRIER itself, not only on our Link: a play with a
        // slot index above 0 is asked of a slot that is proven to exist there)
        const bool want_upper = wanted && upper_now.has_value();
        // carry-walk-fable-4: shown only when all three slots play it (the game's mask 0xe)
        std::string upper_all;
        bool shows = upper_now.has_value();
        for (std::int32_t k = 0; shows && k < CoopCarriedPose::kUpperSlots; ++k) {
            const auto p = Playing(guest, controller, upper + k);
            upper_all += (k != 0 ? "/'" : "'") + p.value_or("?") + "'";
            shows = p && *p == CoopCarriedPose::kWalkCommand;
        }
        if (want_upper && !s_vars[number]) {
            s_vars[number] = true;
            s_after_says[number] = 0;
            Say(who + " carries: its player's LiftableType " + IntOf(1) + ", UsingItem " + IntOf(2) +
                ", WeaponType " + IntOf(3) + " (written on its real Player with EquipShield, row 501; slot 0 " +
                "follows '" + sample + "')");
        }
        // carry-walk-fable-5: the component and what a channel of it holds now (main+0x49ae40: component + 0x230 +
        // 0xd8 a channel; each entry's text read through its own char*).
        constexpr std::uint64_t kComponents = 0x270, kAnimComponent = 0x358;  // [[actor+0x270]+0x358]
        constexpr std::uint64_t kSubmitRequest = 0x49ae20;    // (component, channel, request)
        constexpr std::uint64_t kRequestVtableCell = 0x4c7ec10;  // the request's vtable: [cell] + 0x10 (0x26c3fc8)
        using WalkImage = std::array<std::uint8_t, CoopCarriedPose::kWalkRequestBytes>;
        std::uint64_t table = 0, component = 0, vtable = 0;
        const bool have = (want_upper || s_handed[number]) && slot.actor != 0 &&
                          ReadValue(guest, slot.actor + kComponents, table) && table != 0 &&
                          ReadValue(guest, table + kAnimComponent, component) && component != 0 &&
                          ReadValue(guest, input_.main_base + kRequestVtableCell, vtable) && vtable != 0;
        const auto Channel = [&](std::uint64_t channel_at) -> std::optional<WalkImage> {
            WalkImage raw{}, image{};
            if (!have || !guest.Read(component + channel_at, raw.data(), raw.size())) {
                return std::nullopt;
            }
            for (std::size_t i = 0; i < 4; ++i) {
                std::uint64_t text = 0;
                std::memcpy(&text, raw.data() + 0x08 + 0x30 * i, 8);
                if (text != 0 && !guest.Read(text, image.data() + 0x14 + 0x30 * i,
                                             CoopCarriedPose::kWalkRequestNameCapacity - 1)) {
                    return std::nullopt;
                }
            }
            std::memcpy(image.data() + 0xc8, raw.data() + 0xc8, 0x10);  // the masks and the flags
            return image;
        };
        // carry-walk-fable-7: ours is on the Lift sub action's channel (CoopCarriedPose::kWalkChannel has the
        // game's code): its main state's 'Wait' / 'Move' on channel 0 no longer replaces it.
        const std::optional<WalkImage> channel = Channel(CoopCarriedPose::kWalkChannelAt);
        // For the log (the owner's next play decides what the game's own states see): the component's flag word
        // (+0x1c3c, bit 10 = its Lifter holds) and +0x28 (bit 12: the word is computed), its Lifter's link
        // (+0x1a8) and generation (+0x1c0), the held actor's state (+0x2c), and what its main state has on channel 0.
        const auto Proof = [&]() -> std::string {
            if (!have) return "component not read";
            std::uint16_t word = 0;
            std::uint32_t bits = 0, link = 0, generation = 0, held_state = 0;
            std::uint64_t lifter = 0, record = 0, held = 0;
            ReadValue(guest, component + 0x1c3c, word);
            ReadValue(guest, component + 0x28, bits);
            const bool lifter_read = ReadValue(guest, table + CoopLiftPlayer::held::kComponentLifter, lifter) &&
                                     lifter != 0 && ReadValue(guest, lifter + 0x1a8, link) &&
                                     ReadValue(guest, lifter + 0x1c0, generation);
            const bool held_read = lifter_read && ReadValue(guest, lifter + 0x1b8, record) && record != 0 &&
                                   ReadValue(guest, record + 0x40, held) && held != 0 &&
                                   ReadValue(guest, held + 0x2c, held_state);
            const std::optional<WalkImage> main_state = Channel(CoopCarriedPose::kWalkChannel0);
            return "component +0x1c3c " + Hex(word) + " +0x28 " + Hex(bits) +
                   (lifter_read ? ", Lifter +0x1a8 " + Hex(link) + " +0x1c0 " + Hex(generation) : ", Lifter not read") +
                   (held_read ? ", held +0x2c " + std::to_string(held_state) : ", held not read") + ", channel 0 " +
                   (main_state ? "'" + std::string(CoopCarriedPose::WalkRequestText(*main_state, 0)) + "' mask " +
                                     std::to_string((*main_state)[0xc8]) + " + '" +
                                     std::string(CoopCarriedPose::WalkRequestText(*main_state, 1)) + "' mask " +
                                     std::to_string((*main_state)[0xc9])
                               : "not read");
        };
        // The take-back, before anything else of the layer once the arms are no longer wanted (the carry is over, or
        // its player's sample is a Lift* command again: the put-down, the throw): if our channel still holds ours, the
        // request we replaced goes back through the same call (its own last one: the component is as it was before
        // the carry), or an empty one when none was read (the channel as the game's own clears leave it: every bit
        // falls to the other channels, or 'Wait'). Not ours any more: its own state already handed another, nothing
        // to do.
        static_assert(block::kWalkRequest + CoopCarriedPose::kWalkRequestBytes <= block::kSize);
        if (!want_upper && s_handed[number]) {
            s_handed[number] = false;
            if (channel && CoopCarriedPose::WalkRequestOurs(*channel)) {
                const std::uint64_t at = slot.block + block::kWalkRequest;
                const WalkImage back = CoopCarriedPose::WalkRequestAt(
                    s_kept_any[number] ? s_kept[number] : WalkImage{}, at, vtable + 0x10);
                Say(who + " carry walk layer over: its real Player's animation component's channel " +
                    std::to_string(CoopCarriedPose::kWalkChannel) + " gets the request it held " +
                    "before the carry back ('" + std::string(CoopCarriedPose::WalkRequestText(back, 0)) + "' mask " +
                    std::to_string(back[0xc8]) + ", '" + std::string(CoopCarriedPose::WalkRequestText(back, 1)) +
                    "' mask " + std::to_string(back[0xc9]) + (s_kept_any[number] ? ")" : "; none was read: empty)"));
                if (slot.block != 0 && guest.Write(at, back.data(), back.size())) {
                    if (d == Do::release) Say(who + "'s carry pose released: its own animation again");
                    Call c;
                    c.function = input_.main_base + kSubmitRequest;
                    c.x[0] = component;
                    c.x[1] = CoopCarriedPose::kWalkChannel;
                    c.x[2] = at;
                    pending_ = Pending::carrier_pose;
                    return c;
                }
            } else {
                Say(who + " carry walk layer over: its real Player's animation component's channel " +
                    std::to_string(CoopCarriedPose::kWalkChannel) + " " +
                    (channel ? "already holds another request ('" +
                                   std::string(CoopCarriedPose::WalkRequestText(*channel, 0)) + "'): nothing to take back"
                             : "was not read: nothing taken back"));
            }
        }
        // Shown = the three slots play it AND the component still holds our request with these legs: when its own
        // state handed channel 0 another request, or its player's legs' command changed (carry-design-a 03:47: a stale
        // 'Wait' under a walk), the request is handed again.
        const bool ours_now = channel && CoopCarriedPose::WalkRequestOurs(*channel, command);
        // carry-arm-fix (owner f2ec4a382: "sometimes carrying puts the player on the arm"): shown IS the component
        // holding our request, not the slots' names: slots 2 and 3 read '' while slot 1 plays it (f2ec B 8041
        // 'CommonUpper'/''), so 'shown' was never true and the asks came about 6 frames apart and stopped at
        // kMaxAsks; in between its own state's request played (arms down, the held player at the hand, a throw from
        // there over in one frame: B 9007-9010).
        // carry-leftovers-0131: the old log's 'mask bits 0-3 are AS slots 0/2/3/4' was a misread, not a mask table:
        // the component's +0xfdc.. words are AS slot indices looked up BY NAME when it is made (main+0x2e710b8 'Upper'
        // -> +0xfdc, 0x2e7114c 'Lower' -> +0xfe0, 0x2e71204 'RightArm' -> +0xfe4, 0x2e712b0 'LeftArm' -> +0xfe8,
        // 0x2e71338 'Face' -> +0xfec), and the log read +0xfe0..+0xfec (Lower/RightArm/LeftArm/Face = 0/2/3/4). Mask
        // 0xe is Upper/RightArm/LeftArm = AS slots 1/2/3, the slots the end-of-carry syncs give back (WalkLayer).
        if (want_upper && channel) shows = ours_now;
        slot.carry_arms_shown = want_upper && shows;  // row 501 F1 (ObjectHoldCall's next frame)
        const bool showed = walk.Shows();
        const Walk wd = walk.Frame(want_upper, upper, shows, frames_);
        carriers.SetUpper(number, want_upper ? upper : -1);
        if (shows && !showed) {
            Say(who + " carry walk layer: its real Player's AS slots " + std::to_string(upper) + "-" +
                std::to_string(upper + CoopCarriedPose::kUpperSlots - 1) + " show '" +
                std::string(CoopCarriedPose::kWalkCommand) + "' after " + std::to_string(walk.Asks()) +
                " asks (LiftableType " + IntOf(1) + "): slot 0 follows its player's '" + sample + "'");
        }
        if (walk.GaveUp()) {
            Say(who + " carry walk layer: AS slots " + std::to_string(upper) + "-" +
                std::to_string(upper + CoopCarriedPose::kUpperSlots - 1) + " never all showed '" +
                std::string(CoopCarriedPose::kWalkCommand) + "' (they play " + upper_all + " after " +
                std::to_string(CoopCarriedPose::WalkLayer::kMaxAsks) + " asks, LiftableType " + IntOf(1) +
                "): its legs still follow its player");
        }
        if (wd == Walk::sync_upper && slot.actor != 0 && walk.SyncSlot() > 0) {
            Say(who + " carry walk layer over: AS slot " + std::to_string(walk.SyncSlot()) + " follows slot 0 again");
            if (d == Do::release) Say(who + "'s carry pose released: its own animation again");
            Call c;
            c.function = input_.main_base + addr::kSyncAsSlot;
            c.x[0] = slot.actor;
            c.x[1] = 0;
            c.x[2] = static_cast<std::uint64_t>(walk.SyncSlot());
            pending_ = Pending::carrier_pose;
            return c;
        }
        if (wd == Walk::play_upper && d == Do::nothing) {
            // hold-c: the game's own request (CoopCarriedPose::WalkRequest), handed to the real Player's animation
            // component as the game's lift code does (main+0x26c40a8-0x26c40c4), not a play on each upper slot.
            // component: s32 AS slot of 'Upper', 'Lower', 'RightArm', 'LeftArm' (named at main+0x2e710b8-0x2e712b0)
            constexpr std::uint64_t kPartSlots = 0xfdc;
            const std::uint64_t at = slot.block + block::kWalkRequest;
            std::array<std::int32_t, 4> parts{-1, -1, -1, -1};
            // carry-walk-fable-5: what our channel holds that is not ours is kept for the take-back (its own state's
            // last request, also one it handed in the middle of the carry).
            if (channel && !CoopCarriedPose::WalkRequestOurs(*channel)) {
                s_kept[number] = *channel;
                s_kept_any[number] = true;
                // carry-walk-fable-7: ours was there and something of its own handed this channel another request
                // (not expected: no Lift, item or other sub action of its own runs while it carries). Said, with what
                // the game's states see, the first times of a carry and then every 60th.
                static std::array<std::uint32_t, CoopCarriedPose::Carriers::kNumbers> s_replaced{};
                if (!s_handed[number]) s_replaced[number] = 0;
                if (s_handed[number] && (++s_replaced[number] <= 3 || s_replaced[number] % 60 == 0)) {
                    Say(who + " carry walk layer: its real Player's own code handed channel " +
                        std::to_string(CoopCarriedPose::kWalkChannel) + " '" +
                        std::string(CoopCarriedPose::WalkRequestText(*channel, 0)) + "' mask " +
                        std::to_string((*channel)[0xc8]) + " over ours (time " + std::to_string(s_replaced[number]) +
                        " this carry; " + Proof() + "): handed again");
                }
            } else if (!channel) {
                s_kept_any[number] = false;
            }
            const auto request = have ? CoopCarriedPose::WalkRequest(at, vtable + 0x10, command) : std::nullopt;
            if (have) guest.Read(component + kPartSlots, parts.data(), sizeof parts);
            if (walk.Asks() <= 1 || walk.Asks() % 30 == 0) {
                Say(who + " carry walk layer: the game's own request " +
                    (request ? "handed to" : "NOT handed to (no component, vtable or name too long)") +
                    " its real Player's animation component on channel " +
                    std::to_string(CoopCarriedPose::kWalkChannel) + ": '" + std::string(CoopCarriedPose::kWalkCommand) +
                    "' mask 0xe + '" + command + "' mask 1 (ask " + std::to_string(walk.Asks()) + "; " + Proof() +
                    "; its AS slots Upper " + std::to_string(parts[0]) + ", Lower " + std::to_string(parts[1]) +
                    ", RightArm " + std::to_string(parts[2]) + ", LeftArm " + std::to_string(parts[3]) +
                    "; slots " + std::to_string(upper) +
                    "-" + std::to_string(upper + CoopCarriedPose::kUpperSlots - 1) + " play " + upper_all +
                    "; slot 0 '" + playing.value_or("?") + "')");
            }
            if (request && guest.Write(at, request->data(), request->size())) {
                s_handed[number] = true;
                Call c;
                c.function = input_.main_base + kSubmitRequest;
                c.x[0] = component;
                c.x[1] = CoopCarriedPose::kWalkChannel;
                c.x[2] = at;
                pending_ = Pending::carrier_pose;
                return c;
            }
        }
    }
    switch (d) {
    case Do::nothing:
        return s_vars[number] ? CarryVars(true) : std::nullopt;
    case Do::release:
        Say(who + "'s carry pose released: its own animation again");
        return std::nullopt;
    case Do::refused:
        Say(who + "'s real Player never showed '" + command + "': its own animation this carry");
        return std::nullopt;
    case Do::flicker:
        Say(who + "'s real Player: its own AI put '" + playing.value_or("?") + "' past the skips " +
            std::to_string(CoopCarriedPose::kMaxReplays) + " times: its own animation this carry (no flashing)");
        return std::nullopt;
    case Do::play:
        break;
    }
    const std::uint64_t text = slot.block + block::kAnimText + block::kAnimCapacity * slot.anim_buffer;
    std::array<char, block::kAnimCapacity> name{};
    std::memcpy(name.data(), command.data(), command.size());
    if (!guest.Write(text, name.data(), name.size())) return std::nullopt;
    slot.anim_buffer ^= 1;
    std::array<std::uint8_t, 0x30> request{};
    const float rate = 1.0f;
    const float unset = -1.0f;
    const float fade_in = addr::FadeInFrames(rate);
    const std::int32_t index = 0;
    std::memcpy(request.data() + 0x00, &slot.actor, 8);
    std::memcpy(request.data() + 0x08, &text, 8);
    std::memcpy(request.data() + 0x10, &index, 4);
    std::memcpy(request.data() + addr::kPlayRate, &rate, 4);
    std::memcpy(request.data() + addr::kPlayDefaultMorph, &unset, 4);
    std::memcpy(request.data() + addr::kPlayFadeIn, &fade_in, 4);
    const std::uint64_t at = slot.block + block::kPlayRequest;
    if (!guest.Write(at, request.data(), request.size())) return std::nullopt;
    slot.anim_name.clear();  // a puppet again later plays its own command anew (Animate)
    Call c;
    c.function = input_.main_base + addr::kPlayAs;
    c.x[0] = at;
    pending_ = Pending::carrier_pose;
    return c;
}

// throw-up-fable-2 (third_hold::ThrownClear): whether this real Player, which threw our Link, is still kept out from
// under it: until our carry is no longer thrown (the Victim's landing, a block, any end) or it is not our carrier.
// Said when it ends; the trace line of this frame is said here too (once a director frame, NewFrame).
bool Director::ThrowClear(Slot& slot, Guest& guest) {
    if (slot.throw_trace > 0) ThrowTrace(slot, guest);
    // throw-c: this frame's mover call (ThrowFlyCall) is owed while the throw is on, and once after it for its stop.
    if (slot.throw_clear || slot.throw_fly != CoopLiftPlayer::thrown_fly::Phase::idle) slot.throw_fly_owed = true;
    if (!slot.throw_clear) return false;
    const std::uint8_t a = PlayerOf(slot.number);
    const bool carrier_thrown = a != 0 && g_our_carrier.load(std::memory_order_relaxed) == a &&
                                static_cast<OurCarry>(g_our_carry.load(std::memory_order_relaxed)) == OurCarry::thrown;
    slot.throw_clear = CoopLiftPlayer::third_hold::ThrownClear(true, carrier_thrown, false);
    if (!slot.throw_clear) {
        Say("P" + std::to_string(a) + "'s real Player is no longer kept clear of our thrown Link (the throw is over)");
    }
    return slot.throw_clear;
}

// throw-c (CoopLiftPlayer::thrown_fly has the why and every address): once a director frame while this real Player's
// throw of our Link is on, our Link's own mover (main+0x9352f0, the one function every Player action moves it with,
// and the one the game's own throw of a Player uses: ExecutePlayerReleaseRestraint -> main+0x9339f0) is given the
// flat part of the game's own throw velocity (our Liftable+0x17c) for as long as the game's thrown state lasts
// (Liftable state 6). The wrap of that function (patch 0056) skips the game's own writes for our Link's work
// meanwhile (thrown_fly::TheMover), so Fall's every-frame write (main+0x27da9b0) cannot eat the flat speed. The
// thrown state over, or the throw: one stop and the mover is the game's again. No place, body or speed is written.
std::optional<Call> Director::ThrowFlyCall(Slot& slot, Guest& guest) {
    if (!slot.throw_fly_owed) return std::nullopt;
    slot.throw_fly_owed = false;
    namespace tf = CoopLiftPlayer::thrown_fly;
    const std::uint64_t dir_at = slot.block != 0 ? slot.block + block::kThrowFlyDir : 0;
    const std::uint64_t ours = CoopPose::FindPlayer(guest, input_.main_base);
    std::uint64_t table = 0, work = 0, liftable = 0;
    std::uint32_t state = 0xffffffffu;
    bool state_read = false;  // row 460 (review A1): the Liftable state was read this frame
    Vec3 velocity{};
    if (ours != 0 && ReadValue(guest, ours + CoopBossNative::addr::kActorComponents, table) && table != 0) {
        ReadValue(guest, table + tf::kWork, work);
        if (ReadValue(guest, table + tf::kLiftable, liftable) && liftable != 0) {
            state_read = ReadValue(guest, liftable + tf::kLiftableState, state);
            ReadValue(guest, liftable + tf::kThrownVelocity, velocity);
        }
    }
    const bool thrown_state = dir_at != 0 && work != 0 && state == tf::kStateThrown;
    // Row 460 (design-fix-460-461): the game's own word that the throw is over, for the Victim's landing: our carrier's
    // throw, the Liftable state read: 6 -> on; another after on -> over. A failed read changes nothing (review A1).
    if (slot.throw_clear) {
        using TS = CoopLiftPlayer::ThrownState;
        const auto now_state = static_cast<TS>(g_our_thrown_state.load(std::memory_order_relaxed));
        g_our_thrown_state.store(static_cast<std::uint8_t>(CoopLiftPlayer::NextThrownState(
                                     now_state, state_read, state, tf::kStateThrown)),
                                 std::memory_order_relaxed);
    }
    // (taken once a throw, before its flight: never again after its landing's stop)
    const bool before = slot.throw_fly == tf::Phase::idle || slot.throw_fly == tf::Phase::waiting;
    if (slot.throw_clear && thrown_state && before && !slot.throw_fly_moved) {
        if (const auto move = tf::MoveFor(velocity)) {
            const std::array<float, 4> dir{move->dir[0], move->dir[1], move->dir[2], 0.0f};
            if (WriteValue(guest, dir_at, dir)) {
                slot.throw_fly_moved = true;
                slot.throw_fly_speed = move->speed;
                char text[200];
                std::snprintf(text, sizeof text,
                              "our thrown Link flies: its mover is given %.2f m/s along (%.2f, %.2f), the flat part of "
                              "the game's throw velocity (%.2f %.2f %.2f), every frame of the game's thrown state",
                              static_cast<double>(move->speed * tf::kFramesPerS), static_cast<double>(move->dir[0]),
                              static_cast<double>(move->dir[2]), static_cast<double>(velocity[0]),
                              static_cast<double>(velocity[1]), static_cast<double>(velocity[2]));
                Say(std::string(text) + " (main+0x9352f0; the game's own mover writes for it are skipped meanwhile)");
            }
        }
    }
    const auto now_us = static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now().time_since_epoch())
            .count());
    switch (tf::Step(slot.throw_fly, slot.throw_fly_waited, slot.throw_clear, thrown_state, slot.throw_fly_moved)) {
    case tf::Do::fly: {
        ++slot.throw_fly_frames;
        slot.throw_fly_work = work;
        tf::TheMover().Renew(work, dir_at, now_us);
        Call c;
        c.function = input_.main_base + tf::kMoverSet;
        c.x[0] = work;
        c.x[1] = dir_at;
        c.s0 = slot.throw_fly_speed;
        pending_ = Pending::gravity;  // (nothing to read back)
        return c;
    }
    case tf::Do::stop: {
        const std::uint64_t was = std::exchange(slot.throw_fly_work, 0);
        const std::uint32_t frames = std::exchange(slot.throw_fly_frames, 0);
        slot.throw_fly_moved = false;
        tf::TheMover().Clear();
        Say("our thrown Link's flight is over after " + std::to_string(frames) + " frame(s) (" +
            (slot.throw_clear ? "the game's thrown state ended: its own landing" : "the throw ended") +
            "): one stop, its mover is the game's again");
        if (was == 0 || was != work || dir_at == 0) return std::nullopt;  // (another Link, or none: nothing to stop)
        Call c;
        c.function = input_.main_base + tf::kMoverSet;
        c.x[0] = was;
        c.x[1] = dir_at;
        c.s0 = 0.0f;
        pending_ = Pending::gravity;
        return c;
    }
    case tf::Do::gave_up:
        Say("our thrown Link is not flown by its mover: after " + std::to_string(tf::kWaitFrames) +
            " frames its Liftable state is " + std::to_string(static_cast<int>(state)) + " (thrown is 6) and the "
            "game's throw velocity is " + VecText(velocity) + ": left to the game");
        break;
    case tf::Do::nothing:
        if (!slot.throw_clear) {  // (a throw that never flew: ready for the next)
            slot.throw_fly_moved = false;
            slot.throw_fly_frames = 0;
            slot.throw_fly_work = 0;
        }
        break;
    }
    return std::nullopt;
}
static_assert(block::kThrowFlyDir + 0x10 <= block::kSize);

// throw-up-fable-2 (reports/throw-up-fable.md section 4), LOG ONLY, plain reads: one line a director frame for
// kThrowTraceFrames after a release, on the thrown player's game. Our Link's place and step, its action verbs, its
// Liftable's state (+0x2c; 6 thrown), the throw vector it took (+0x128) and the speed it made of it (+0x17c), the
// thrown state's step ([Liftable+0x70]+0x28), whether our Link has the rigid body the throw writes
// ([[[actor+0x270]+0x50]+0x20]+0x190) and how many bodies its list holds, its controller's wanted direction and speed
// ([ctrl+0x28]+0x1c0 / +0x1d8), and where the carrier's real Player is from our Link (parked: far above).
void Director::ThrowTrace(Slot& slot, Guest& guest) {
    --slot.throw_trace;
    namespace bn = CoopBossNative::addr;
    const std::uint64_t ours = CoopPose::FindPlayer(guest, input_.main_base);
    Vec3 at{}, theirs{};
    std::uint64_t table = 0;
    if (ours == 0 || !ReadValue(guest, ours + addr::kActorPosition, at) ||
        !ReadValue(guest, ours + bn::kActorComponents, table) || table == 0) {
        Say("throw trace f" + std::to_string(slot.throw_trace_number++) + ": our Link not read");
        return;
    }
    const Vec3 step = slot.throw_trace_at ? Vec3{at[0] - (*slot.throw_trace_at)[0], at[1] - (*slot.throw_trace_at)[1],
                                                 at[2] - (*slot.throw_trace_at)[2]}
                                          : Vec3{};
    slot.throw_trace_at = at;
    std::int32_t main_verb = -1, sub_verb = -1;
    std::uint64_t bsa = 0;
    if (ReadValue(guest, table + bn::kComponentBsa, bsa) && bsa != 0) {
        ReadValue(guest, bn::ActionVerbAt(bsa, CoopLiftPlayer::kMainSlot), main_verb);
        ReadValue(guest, bn::ActionVerbAt(bsa, CoopLiftPlayer::kSubSlot), sub_verb);
    }
    std::uint64_t liftable = 0, state_object = 0;
    std::uint32_t liftable_state = 0xffffffffu, thrown_step = 0xffffffffu;
    Vec3 v128{}, v17c{};
    if (ReadValue(guest, table + 0x2c0, liftable) && liftable != 0) {
        ReadValue(guest, liftable + 0x2c, liftable_state);
        ReadValue(guest, liftable + 0x128, v128);
        ReadValue(guest, liftable + 0x17c, v17c);
        if (ReadValue(guest, liftable + 0x70, state_object) && state_object != 0) {
            ReadValue(guest, state_object + 0x28, thrown_step);
        }
    }
    std::uint64_t physics = 0, inner = 0, body = 0, list = 0, list_data = 0, holder = 0, cct = 0, cct_data = 0;
    std::int32_t bodies = -1;
    Vec3 direction{};
    float speed = 0.0f;
    if (ReadValue(guest, table + 0x50, physics) && physics != 0 && ReadValue(guest, physics + 0x20, inner) &&
        inner != 0) {
        ReadValue(guest, inner + 0x190, body);
        if (ReadValue(guest, inner + 0x10, holder) && holder != 0 && ReadValue(guest, holder + 8, cct) && cct != 0 &&
            ReadValue(guest, cct + 0x28, cct_data) && cct_data != 0) {
            ReadValue(guest, cct_data + 0x1c0, direction);
            ReadValue(guest, cct_data + 0x1d8, speed);
        }
    }
    if (ReadValue(guest, table + 0x268, list) && list != 0 && ReadValue(guest, list + 0x20, list_data) &&
        list_data != 0) {
        ReadValue(guest, list_data + 0x40, bodies);
    }
    const bool theirs_read = slot.actor != 0 && ReadValue(guest, slot.actor + addr::kActorPosition, theirs);
    const double flat = theirs_read ? std::sqrt(static_cast<double>((at[0] - theirs[0]) * (at[0] - theirs[0]) +
                                                                    (at[2] - theirs[2]) * (at[2] - theirs[2])))
                                    : -1.0;
    char buf[640];
    std::snprintf(buf, sizeof buf,
                  "throw trace f%u: pos %.2f %.2f %.2f, step %.3f %.3f %.3f m, verb %d/%d, Liftable state %d v128 "
                  "(%.1f %.1f %.1f) v17c (%.2f %.2f %.2f), thrown step %d, rigid body %s, bodies %d, ctrl dir "
                  "(%.2f %.2f %.2f) speed %.2f; carrier real Player %s, dy %.2f m flat %.2f m",
                  slot.throw_trace_number++, static_cast<double>(at[0]), static_cast<double>(at[1]),
                  static_cast<double>(at[2]), static_cast<double>(step[0]), static_cast<double>(step[1]),
                  static_cast<double>(step[2]), main_verb, sub_verb, static_cast<int>(liftable_state),
                  static_cast<double>(v128[0]), static_cast<double>(v128[1]), static_cast<double>(v128[2]),
                  static_cast<double>(v17c[0]), static_cast<double>(v17c[1]), static_cast<double>(v17c[2]),
                  static_cast<int>(thrown_step), body != 0 ? "yes" : "NONE", bodies,
                  static_cast<double>(direction[0]), static_cast<double>(direction[1]),
                  static_cast<double>(direction[2]), static_cast<double>(speed),
                  slot.native_parked ? "parked" : "NOT parked",
                  theirs_read ? static_cast<double>(at[1] - theirs[1]) : 0.0, flat);
    Say(buf);
}

// lift-model-b step 2 (CoopLiftPlayer::ThirdHold, namespace third_hold for each address): on a third game, the
// carrier's real Player (this slot) holds the carried player's liftable donor with its own Lifter for as long as the
// carry is held (SetThirdHolders), by the game's own way into a carry; every end (set down, thrown, freed, a refusal,
// no place, either player gone or elsewhere, our scene changed, disconnect: the glue's Watcher and Reset clear the
// holder; this slot deleted: `ending`) is the game's own drop while the donor still lives. Never ours: our own Link's
// Lifter (LetGoFirst) and a donor no carrier's Lifter holds.
std::optional<Call> Director::ThirdHoldCall(Slot& slot, Guest& guest, bool ending) {
    namespace th = CoopLiftPlayer::third_hold;
    const std::uint8_t a = PlayerOf(slot.number);
    std::uint8_t now = 0;  // the player this one carries now (held), 0: none
    if (!ending && g_watch_places.load(std::memory_order_relaxed)) {
        for (std::size_t n = 1; n < g_third_held_by.size(); ++n) {
            if (g_third_held_by[n].load(std::memory_order_relaxed) == a + 1) {
                now = static_cast<std::uint8_t>(n);
                break;
            }
        }
    }
    // Row 419: on OUR game, the player carrying our Link (SetOurCarrier) is this slot: its Lifter holds OUR real Link
    // (th::kSelf) while the carry is held, and throws it by the game's own throw when it is thrown (OurCarry).
    // carry-fable S2: not with the seat ride on (CarrySeat): our real Link then rides the seat on the carrier's COPY
    // (SeatRideCall). The seat ride is OFF by default (its ride call crashed the game in P0b), so this hold is what
    // a player lift is.
    const bool seat_on = CarrySeat().has_value();
    const auto our_carry = seat_on ? OurCarry::none : static_cast<OurCarry>(g_our_carry.load(std::memory_order_relaxed));
    const bool our_carrier = !seat_on && !ending && a != 0 && g_our_carrier.load(std::memory_order_relaxed) == a;
    if (now == 0 && our_carrier && our_carry == OurCarry::held) now = th::kSelf;
    if (now == 0) slot.third_gate_watch = CoopLiftPlayer::FallbackWatch{};  // (the carry is over: its next one is said again)
    if (now == 0 && slot.third_carried == 0 && !slot.third_hold.Bound()) return std::nullopt;
    if (slot.actor == 0 || slot.block == 0) return std::nullopt;
    // Row 448 (third games, review-fix-owner-0140-third-event): while our own event runs (a loading zone, door, warp),
    // no carrier call at all: no take, no let-go (the call that crashed the game in a scene exit), no throw or its
    // steps. The game's event owns what the Lifter holds; the carry's state (held, a drop asked: third_going, a throw
    // under way) is left as it is and goes on after the event, or ends with the scene.
    if (input_.local_event) {
        if (!slot.third_hold_event_said) {
            slot.third_hold_event_said = true;
            Say("P" + std::to_string(a) + "'s carry: our own event runs: no carrier call until it ends");
        }
        return std::nullopt;
    }
    slot.third_hold_event_said = false;
    // Another carry than the one held: the old one ends first (its let-go), then the new one is taken.
    const std::uint8_t carried = slot.third_carried != 0 ? slot.third_carried : now;
    const bool self = carried == th::kSelf;
    const std::string who = "P" + std::to_string(a);
    const std::string whom = self ? std::string("our Link") : "P" + std::to_string(carried);
    Slot* donor = nullptr;
    std::uint64_t donor_actor = 0;
    if (self) {
        donor_actor = CoopPose::FindPlayer(guest, input_.main_base);  // our REAL Link, never a copy
    } else {
        for (Slot& d : slots_) {
            if (d.number == kDonorBase + carried && d.phase == Phase::live && d.actor != 0 &&
                CoopLiftPlayer::LiftKeyed(d.number, d.native, d.actor_name)) {
                donor = &d;
                donor_actor = d.actor;
                break;
            }
        }
    }
    namespace ba = CoopBossNative::addr;
    std::uint64_t table = 0, lifter = 0;
    CoopLiftPlayer::GameHeld g;
    const bool lifter_read = ReadValue(guest, slot.actor + ba::kActorComponents, table) && table != 0 &&
                             ReadValue(guest, table + CoopLiftPlayer::held::kComponentLifter, lifter) && lifter != 0 &&
                             ReadValue(guest, lifter + CoopLiftPlayer::held::kLifterState, g.state) &&
                             ReadValue(guest, lifter + CoopLiftPlayer::held::kLifterHeldId, g.id);
    std::uint32_t copy_id = CoopLiftPlayer::held::kNoId;
    bool held = false, other = false;
    if (lifter_read) {
        const bool id_read = donor_actor != 0 && ReadValue(guest, donor_actor + CoopLiftPlayer::held::kActorId, copy_id);
        const auto h = CoopLiftPlayer::HeldOf(g, id_read ? copy_id : CoopLiftPlayer::held::kNoId);
        held = h == CoopLiftPlayer::HeldBy::this_copy;
        other = h == CoopLiftPlayer::HeldBy::other;
    }
    // The gate: the donor's record names it with its generation (as the game's resolver takes a link), and both
    // vtables read from the GOT; else no lift (said once a carry).
    std::uint64_t vt = 0, base_vt = 0;
    const bool vt_read = ReadValue(guest, input_.main_base + th::kLinkVtableGot, vt) && vt != 0 &&
                         ReadValue(guest, input_.main_base + th::kLinkBaseVtableGot, base_vt) && base_vt != 0;
    const CoopLiftPlayer::LinkGate link = ReadLinkGate(guest, donor_actor, vt_read);
    const bool gate = link.Ok();
    // A donor going (deleted or parked: ThirdLetGoFirst) is let go first, as any end of the carry.
    // (warp-while-carried: or the carrier itself is to be parked: let go on its place, never up at the park spot)
    const bool kept = th::HoldKept(slot.park_step, slot.native_parked, held);
    const bool going = (donor != nullptr && donor->third_going) || !kept;
    const bool want = now != 0 && now == carried && lifter_read && gate && !going;
    if (donor != nullptr && donor->third_going && lifter_read && !held) donor->third_going = false;  // let go: its delete or park goes on
    // Said only when it lasts, with its reason (FallbackWatch): never for a donor going, nor for one bad frame.
    switch (slot.third_gate_watch.Frame(frames_, now,
                                        CoopLiftPlayer::ThirdHoldState(now == carried, going, lifter_read, gate),
                                        self ? CoopLiftPlayer::kOurFallbackFrames : CoopLiftPlayer::kFallbackFrames)) {
    case CoopLiftPlayer::FallbackWatch::Say::nothing:
        break;
    case CoopLiftPlayer::FallbackWatch::Say::failed:
        Say(who + " carries " + whom + ": not held by its Lifter for " +
            std::to_string(slot.third_gate_watch.Frames()) + " frames (" +
            (!lifter_read ? "its Lifter not read" : donor_actor == 0 ? "no live liftable donor" : link.Why()) +
            (self ? "): our Link is not lifted (no fallback)" : "): the donor follows " + whom + "'s own places"));
        break;
    case CoopLiftPlayer::FallbackWatch::Say::recovered:
        Say(who + " carries " + whom + ": its Lifter can hold them again after " +
            std::to_string(slot.third_gate_watch.Frames()) + " frames");
        break;
    }
    // carry-held-grav (Coordinator #233 (a)): our Link taken by this Lifter: kTakeLogFrames lines, one a director
    // frame this slot is stepped, so any owner run tells why a hold ends (rc14 B 6495 -> 6512: dropped ~3 frames
    // after the take with nothing of ours moving). Each line: the Lifter's state and held id (our Link's id), our
    // Link's action verbs (main/sub) and height, the carrier's action verbs and height, their distance.
    if (self && lifter_read && held && !slot.third_last_held) {
        slot.take_log_frames = CoopLiftPlayer::third_hold::kTakeLogFrames;
        slot.take_log_number = 0;
    }
    if (self && slot.take_log_frames > 0) {
        --slot.take_log_frames;
        namespace bn = CoopBossNative::addr;
        const auto verbs = [&](std::uint64_t actor) {
            std::uint64_t t = 0, bsa = 0;
            std::int32_t m = -1, s = -1;
            if (actor != 0 && ReadValue(guest, actor + bn::kActorComponents, t) && t != 0 &&
                ReadValue(guest, t + bn::kComponentBsa, bsa) && bsa != 0) {
                ReadValue(guest, bn::ActionVerbAt(bsa, CoopLiftPlayer::kMainSlot), m);
                ReadValue(guest, bn::ActionVerbAt(bsa, CoopLiftPlayer::kSubSlot), s);
            }
            return std::to_string(m) + "/" + std::to_string(s);
        };
        Vec3 ours{}, theirs{};
        const bool ours_read = donor_actor != 0 && ReadValue(guest, donor_actor + addr::kActorPosition, ours);
        const bool theirs_read = ReadValue(guest, slot.actor + addr::kActorPosition, theirs);
        // carry-fable-5: and what the Lifter's own keep-or-reset step reads (main+0x2e51cf0): its state counter
        // +0x2b4 against the grace (5 with byte +0x171 set), and our Link's Liftable: flags +0x276 (bit 2 'offered':
        // must be clear while held) and its own state +0x2c (valid: +0x28 bit 0; 2 while a Lifter carries it).
        std::uint32_t counter = 0, liftable_state = 0;
        std::uint8_t grace_byte = 0, liftable_valid = 0;
        std::uint16_t liftable_flags = 0;
        std::uint64_t our_table = 0, our_liftable = 0;
        if (lifter_read) {
            ReadValue(guest, lifter + 0x2b4, counter);
            ReadValue(guest, lifter + 0x171, grace_byte);
        }
        const bool liftable_read = donor_actor != 0 && ReadValue(guest, donor_actor + bn::kActorComponents, our_table) &&
                                   our_table != 0 && ReadValue(guest, our_table + 0x2c0, our_liftable) &&
                                   our_liftable != 0 && ReadValue(guest, our_liftable + 0x276, liftable_flags) &&
                                   ReadValue(guest, our_liftable + 0x28, liftable_valid) &&
                                   ReadValue(guest, our_liftable + 0x2c, liftable_state);
        char buf[448];
        std::snprintf(buf, sizeof(buf),
                      "post-take %u: %s's Lifter state %u held id %#x (our Link %#x: %s) counter %u grace %u; our "
                      "Liftable flags %#x (offered bit %s) state %s; our Link verbs %s y %s; carrier verbs %s y %s; "
                      "apart %s m",
                      slot.take_log_number, who.c_str(), lifter_read ? g.state : 0u, lifter_read ? g.id : 0u,
                      copy_id, held ? "held" : "NOT held", counter, grace_byte != 0 ? 5u : 1u,
                      static_cast<unsigned>(liftable_flags),
                      !liftable_read ? "?" : (liftable_flags & 4u) != 0 ? "SET" : "clear",
                      !liftable_read ? "?"
                                     : (liftable_valid & 1) != 0 ? std::to_string(liftable_state).c_str() : "not set",
                      verbs(donor_actor).c_str(),
                      ours_read ? std::to_string(ours[1]).c_str() : "?", verbs(slot.actor).c_str(),
                      theirs_read ? std::to_string(theirs[1]).c_str() : "?",
                      ours_read && theirs_read ? std::to_string(CoopNativePlayer::Distance(ours, theirs)).c_str() : "?");
        ++slot.take_log_number;
        Say(buf);
    }
    // carry-fable-5: the proof a hold LASTS (the owner's "immediately dropped"): one line a second while this Lifter
    // holds our Link, and one the frame it no longer does, with how long it held and what the Lifter then says.
    if (self && lifter_read) {
        static std::uint32_t s_self_held_frames = 0;  // one carry of our Link at a time (g_our_carrier)
        if (held) {
            ++s_self_held_frames;
            if (s_self_held_frames % 60 == 0) {
                Vec3 ours{}, theirs{};
                const bool both = donor_actor != 0 && ReadValue(guest, donor_actor + addr::kActorPosition, ours) &&
                                  ReadValue(guest, slot.actor + addr::kActorPosition, theirs);
                Say(who + "'s Lifter still holds our Link: " + std::to_string(s_self_held_frames) +
                    " frames (Lifter state " + std::to_string(g.state) + ", apart " +
                    (both ? std::to_string(CoopNativePlayer::Distance(ours, theirs)) : std::string("?")) + " m)");
            }
        } else if (s_self_held_frames != 0) {
            Say(who + "'s Lifter no longer holds our Link after " + std::to_string(s_self_held_frames) +
                " frames (Lifter state " + std::to_string(g.state) + ", held id " + Hex(g.id) + "; our carry " +
                (our_carry == OurCarry::held ? "still held: the GAME dropped it"
                 : our_carry == OurCarry::thrown ? "thrown" : "over") + ")");
            s_self_held_frames = 0;
        }
    }
    // The evidence ThirdHeld reads (CarrierHolds): what this Lifter held when last read.
    if (lifter_read) slot.third_last_held = held;
    if (self) g_our_lifter_holds.store(lifter_read && held, std::memory_order_relaxed);
    if (self && our_carry == OurCarry::held) slot.throw_clear = false;  // throw-up-fable-2: a new carry, a new throw
    // Row 419: thrown, while this Lifter still holds our Link: the game's own throw (its arc, its walls), once a carry;
    // if it is still held the frame after, the let-go below drops it (every end path leaves nothing held).
    // carry-fable-5: the game's throw answers false for our real Link nearly every time (owner 7c3cbe93f B: 'throws'
    // then 'lets go' in one frame, 25 of 27 throws: a 1 m toss by our drop). Then its own steps are called one by one
    // (third_hold::SelfThrow): the kind from the Lifter's params, the release set-up as a throw, the note, the reset.
    if (self && our_carrier && our_carry == OurCarry::thrown && lifter_read && !slot.third_hold.Bound()) {
        std::uint64_t params = 0;
        ReadValue(guest, lifter + th::kLifterParams, params);
        // throw-up-fable-2: a throw is up to 6 calls (the game's throw, its 4 own steps, then the setter that takes
        // this real Player out from under our Link), and all of them must fit in ONE director frame: a throw cut by
        // the frame's call budget would let go on one frame and park on the next, with our Link on its head between.
        // So it starts only on a frame with that room left (the slots take turns: at most a few frames later).
        if (held && !slot.self_throw.Started() &&
            !CoopLiftPlayer::third_hold::ThrowFits(calls_, kMaxCallsPerFrame)) {
            return std::nullopt;
        }
        const bool was_refused = slot.self_throw.Refused();
        using Throw = th::SelfThrow::Do;
        const Throw td = slot.self_throw.Frame(held, params != 0);
        if (!was_refused && slot.self_throw.Refused()) {
            // What the game's can-throw read (main+0x2e51490), for the next log: the Lifter's state, and our Link's
            // Liftable: valid +0x28, state +0x2c, and the type its params give (+0x20 -> +0x19c when +0x1c6 bit 0).
            std::uint64_t components = 0, liftable = 0, lp = 0;
            std::uint32_t lstate = 0, ltype = 0;
            std::uint8_t lvalid = 0, lown = 0;
            if (donor_actor != 0 && ReadValue(guest, donor_actor + ba::kActorComponents, components) && components != 0 &&
                ReadValue(guest, components + 0x2c0, liftable) && liftable != 0) {
                ReadValue(guest, liftable + 0x28, lvalid);
                ReadValue(guest, liftable + 0x2c, lstate);
                if (ReadValue(guest, liftable + 0x20, lp) && lp != 0) {
                    ReadValue(guest, lp + 0x1c6, lown);
                    ReadValue(guest, lp + 0x19c, ltype);
                }
            }
            Say(who + "'s Lifter still holds our Link after the game's own throw: it said no (Lifter state " +
                std::to_string(g.state) + ", params " + (params != 0 ? "set" : "NOT set") + "; our Liftable valid " +
                std::to_string(lvalid & 1) + " state " + std::to_string(lstate) + ", type " +
                ((lown & 1) != 0 ? std::to_string(ltype) : std::string("from its parent")) +
                (params != 0 ? "): the throw's own steps are called one by one" : "): no throw, the game's drop"));
        }
        // throw-dist-fable: the Lifter's own throw vector (the set-up's, in the game's throw units: forward and up
        // from its params) flies our Link, by the game's own release alone. The carrier game's measure (m/s, from its
        // copy of us) only names the heading (third_hold::ThrowVector); it is never written as the vector and our
        // Link is given no speed by us (ca4010868 did both: every throw landed 0.3 m from the hands).
        const Vec3 measured{g_our_throw_velocity[0].load(std::memory_order_relaxed),
                            g_our_throw_velocity[1].load(std::memory_order_relaxed),
                            g_our_throw_velocity[2].load(std::memory_order_relaxed)};
        if (td == Throw::game_throw) slot.self_velocity_owed = true;  // (the release line is owed, once a throw)
        if (!held && slot.self_velocity_owed) {
            slot.self_velocity_owed = false;
            Say("our Link released as thrown by " + who + ": the game's own release flies it with its Lifter's throw "
                "vector (no speed given by us)");
        }
        // throw-up-fable-2 (third_hold::ThrownClear): the frame this Lifter let go of our thrown Link, its real Player
        // is taken out from under it by the park's own put (above its place; gravity 0 and no draw follow from
        // native_parked: NativeGravity, NewFrame), and the game's setter for it is this frame's next call, before the
        // game steps our Link's thrown state. Its donor stands in from the next frame (NativeSettling).
        if (CoopLiftPlayer::third_hold::ThrownClear(slot.throw_clear, true, !held && slot.self_throw.Started()) &&
            !slot.throw_clear) {
            slot.throw_clear = true;
            slot.throw_trace = CoopLiftPlayer::third_hold::kThrowTraceFrames;
            slot.throw_trace_number = 0;
            slot.throw_trace_at.reset();
            Vec3 at{}, ours{};
            if (ReadValue(guest, slot.actor + addr::kActorPosition, at)) {
                const bool ours_read = donor_actor != 0 && ReadValue(guest, donor_actor + addr::kActorPosition, ours);
                Vec3 parked = at;
                parked[1] += kNativeParkLift;
                char buf[200];
                std::snprintf(buf, sizeof buf, " (it stood %.2f m under it, %.2f m flat)",
                              ours_read ? static_cast<double>(ours[1] - at[1]) : 0.0,
                              ours_read ? std::sqrt(static_cast<double>((ours[0] - at[0]) * (ours[0] - at[0]) +
                                                                        (ours[2] - at[2]) * (ours[2] - at[2])))
                                        : 0.0);
                Say(who + "'s real Player is taken out from under our thrown Link" + buf +
                    ": parked until the throw is over, its donor stands in (the game's throw is one speed, lost at "
                    "once by a Link that stands on something)");
                Pose(slot, guest, parked, nullptr, slot.pose_log_ms);
                slot.native_park_at = parked;
                slot.native_parked = true;
                slot.native_live_frames = 0;
                slot.native_far = 0;
                slot.native_keep_ms = 0;
                slot.native_far_ms = 0.0;
                slot.native_air = false;
                slot.native_settling = true;
                slot.native_settle_frames = 0;
                slot.native_still_owed = true;
                slot.body_move = true;
                if (auto move = Move(slot, guest)) return move;
            }
        }
        Call t;
        t.x[0] = lifter;
        switch (td) {
        case Throw::nothing:
            break;
        case Throw::game_throw:
            Say(who + "'s Lifter throws our Link (the game's own throw main+" + Hex(th::kThrow) + ")");
            t.function = input_.main_base + th::kThrow;
            t.x[1] = input_.main_base + th::kThrowTag;
            return t;
        case Throw::kind:
            t.function = input_.main_base + th::kThrowKind;
            t.x[0] = params;
            pending_ = Pending::throw_kind;
            return t;
        case Throw::set:
            Say(who + "'s Lifter throws our Link by the throw's own steps (kind " + std::to_string(slot.self_throw_kind) +
                ": set-up main+" + Hex(th::kThrowSet) + ", note, reset)");
            t.function = input_.main_base + th::kThrowSet;
            t.x[1] = th::kThrowMode;
            t.x[2] = slot.self_throw_kind;
            t.x[3] = input_.main_base + th::kThrowTag;
            t.x[4] = 0;
            t.s0 = 1.0f;
            return t;
        case Throw::note: {
            Vec3 game{};
            const bool game_read = ReadValue(guest, lifter + th::kLifterThrowVelocity, game);
            const Vec3 headed = game_read ? th::ThrowVector(game, measured) : game;
            const bool turned = game_read && headed != game;
            // interactions-smooth P5: our Link starts at our copy of the carrier's hands, drawn D behind its game;
            // the carrier's game threw from its hands at the let-go (the mark's place). The landing is moved by that
            // flat gap (third_hold::ThrowVectorFrom), so ours lands where the carrier's screen shows it.
            Vec3 thrown = headed;
            if (game_read) {
                Vec3 ours{};
                const bool from_set = g_our_throw_from_set.load(std::memory_order_acquire);
                const Vec3 from{g_our_throw_from[0].load(std::memory_order_relaxed),
                                g_our_throw_from[1].load(std::memory_order_relaxed),
                                g_our_throw_from[2].load(std::memory_order_relaxed)};
                const bool ours_read = donor_actor != 0 && ReadValue(guest, donor_actor + addr::kActorPosition, ours);
                const auto gap = from_set && ours_read ? th::ThrowOriginGap(from, ours) : std::nullopt;
                if (gap) thrown = th::ThrowVectorFrom(headed, *gap);
                char gap_m[48];
                std::snprintf(gap_m, sizeof gap_m, "%.2f",
                              from_set && ours_read
                                  ? std::sqrt(static_cast<double>((from[0] - ours[0]) * (from[0] - ours[0]) +
                                                                  (from[2] - ours[2]) * (from[2] - ours[2])))
                                  : 0.0);
                Say("throw origin: " + who + "'s game let go at " + (from_set ? VecText(from) : std::string("(no mark place)")) +
                    ", our Link starts at " + (ours_read ? VecText(ours) : std::string("(not read)")) + ": " +
                    (!from_set || !ours_read ? std::string("gap unknown, the throw is not moved")
                     : gap ? std::string(gap_m) + " m flat, landing moved by it (vector " + VecText(headed) + " -> " +
                                 VecText(thrown) + ")"
                           : std::string(gap_m) + " m flat, not moved (under 0.10 m or over 2.00 m)"));
            }
            if (thrown != game) WriteValue(guest, lifter + th::kLifterThrowVelocity, thrown);
            char angle[32];
            std::snprintf(angle, sizeof angle, "%.1f", static_cast<double>(th::FlatAngleDeg(game, measured)));
            Say(who + "'s Lifter: the set-up's throw vector " + (game_read ? VecText(game) : std::string("(not read)")) +
                " (the game's throw units, from its real Player's body on this game) " +
                (turned ? "kept in size, its heading turned " + std::string(angle) + " deg to its own game's measured " +
                              VecText(measured) + " m/s: thrown with " + VecText(thrown)
                        : "kept as it is (its own game's measured " + VecText(measured) + " m/s names no other heading)"));
            t.function = input_.main_base + th::kThrowNote;
            return t;
        }
        case Throw::reset:
            t.function = input_.main_base + th::kLifterReset;
            return t;
        }
    }
    // carry-hold-rc13 (row 430, owner rc13: "I can pick up the player but it doesn't show on the other screen and then
    // they teleport to where they were standing"): a lift is called only on a carrier that stands on its place and
    // whose Lifter can take. Near our Link the carrier's real Player is PARKED above its place (its look donor stands
    // in, LiftNear); the carry's yes unparks it, but the lift ran first: the game's Lifter took our Link up at the park
    // spot (B 7204/7205), our unpark then put the carrier down (7210, Pose) into the game's landing (7214 'was
    // Land'), and the game dropped our Link 3 frames later (7219 released, our Link 'Fall'); every one of the 5 lifts.
    // Wait (no try spent) while it is parked or settling (NativeSettle: its own fall, landing, roll), and while its
    // Lifter's state is not 0 (the try step refuses at once: dump main+0x2e50570 `ldr w8,[x0,#0x2b0]` .. `mov w0,wzr`).
    // A wait that never ends is the Victim's kNoHoldUs (freed, input back, the carrier told).
    // (review carry-rca-rc13: not native_settling, which the carry's own 'LiftReady' sets again every frame: frames
    // live on its place since the unpark, whatever it plays.)
    const bool carrier_ready = th::CarrierReady(slot.native, slot.native_parked, slot.native_live_frames);
    const bool lifter_busy = lifter_read && g.state != 0 && !held && !other;
    const bool busy = !held && (!carrier_ready || lifter_busy);
    if (want && busy && !slot.third_busy_said) {
        slot.third_busy_said = true;
        Say(who + "'s Lifter waits to take " + whom + " (" +
            (!carrier_ready ? (slot.native_parked ? "parked above its place" : "just put back on its place")
                            : "its Lifter in state " + std::to_string(g.state)) +
            "): no lift call until it stands and its Lifter is free");
    }
    if (!want) slot.third_busy_said = false;
    if (self) {
        // interactions-smooth P3 (N3): the frames our carrier waited on CarrierReady in this carry (the Victim's
        // 'held N ms after the ask' line names them).
        if (!want) {
            g_our_carrier_wait.store(0, std::memory_order_relaxed);
        } else if (!held && !carrier_ready) {
            g_our_carrier_wait.fetch_add(1, std::memory_order_relaxed);
        }
    }
    // fix-carry-npc-horizontal-0144-3 (third_hold::CarrierArmsFirst): a character carrier's arms first, then the bind
    // (row 501 F1's gate, as ObjectHoldCall's): while ARMING, CarrierPoseCall writes the carry variables and asks
    // 'CommonUpper' (third_arming counts as held there), and no lift try is spent until they show or time out.
    // fix-playable-npc-carry-0152: not while its player's own bones raise them (HolderTakesPose), as a Link's.
    const bool arms_first = (pose_fits_ & (std::uint64_t{1} << PlayerOf(slot.number))) == 0 &&
                            th::CarrierArmsFirst(OwnSkeleton(slot.actor_name) ||
                                                 CoopNativePlayer::IsNativeCharacter(slot.actor_name));
    slot.third_arming = want && !held && !busy && arms_first;
    slot.third_arming_frames = slot.third_arming ? slot.third_arming_frames + 1 : 0;
    const bool third_arms_ready = CoopLiftPlayer::object_hold::ArmsReady(slot.carry_arms_shown, slot.carry_vars_kept,
                                                                          slot.third_arming_frames);
    if (slot.third_arming && third_arms_ready && !slot.third_arms_said) {
        slot.third_arms_said = true;
        const bool timed_out = !(slot.carry_arms_shown && slot.carry_vars_kept);
        Say(who + " (a character) arms first for " + whom + ": " +
            (timed_out ? "the carry arms " + std::string(slot.carry_arms_shown ? "show" : "do not show") +
                             " and its carry variables are " + (slot.carry_vars_kept ? "kept" : "not kept") + " after " +
                             std::to_string(CoopLiftPlayer::object_hold::kArmsFirstFrames) + " frames: lifted anyway"
                       : "the carry arms show and its carry variables read back as its player's after " +
                             std::to_string(slot.third_arming_frames) + " frame(s): lifted now (upright overhead)"));
    }
    const bool arms_wait = th::ArmsWait(want, held, busy, arms_first, third_arms_ready, slot.third_hold.Bound());
    const auto step = slot.third_hold.Frame(want, held, other, busy || arms_wait);
    if (!want && !held && !slot.third_hold.Bound()) {
        if (slot.third_carried != 0) Say(who + "'s Lifter: " + whom + (self ? " no longer held" : "'s donor no longer held"));
        if (self) g_our_lifter_holds.store(false, std::memory_order_relaxed);
        slot.self_throw.Reset();
        slot.self_velocity_owed = false;
        slot.third_carried = 0;
        slot.third_last_held = false;
        slot.third_arming = false;
        slot.third_arming_frames = 0;
        slot.third_arms_said = false;  // said again next carry
    } else {
        slot.third_carried = carried;
    }
    const std::uint64_t cell = slot.block + block::kThirdLink;
    Call c;
    switch (step) {
    case CoopLiftPlayer::ThirdHold::Do::nothing:
        return std::nullopt;
    case CoopLiftPlayer::ThirdHold::Do::bind:
        WriteValue(guest, cell, vt + th::kVtableOffset);
        WriteValue(guest, cell + 8, std::uint64_t{0});
        WriteValue(guest, cell + 0x10, th::kLinkGeneration);
        WriteValue(guest, slot.block + block::kThirdName, input_.main_base + th::kEmptyName);
        c.function = input_.main_base + th::kBind;
        c.x[0] = cell;
        c.x[1] = donor_actor;  // want: donor read
        c.x[2] = 0;
        return c;
    case CoopLiftPlayer::ThirdHold::Do::lift:
        Say(who + "'s Lifter takes " + whom + (self ? " (our real Link, the game's own carry, row 419)" : "'s donor (the game's own carry)"));
        c.function = input_.main_base + th::kLift;
        c.x[0] = lifter;
        c.x[1] = cell;
        c.x[2] = slot.block + block::kThirdName;
        c.x[3] = 1;
        return c;
    case CoopLiftPlayer::ThirdHold::Do::unbind:
        if (vt_read) WriteValue(guest, cell, base_vt + th::kVtableOffset);
        c.function = input_.main_base + th::kUnbind;
        c.x[0] = cell;
        return c;
    case CoopLiftPlayer::ThirdHold::Do::let_go:
        if (!lifter_read) {
            if (slot.third_hold.LetGoTries() == 1) Say(who + "'s Lifter not read: no let-go call for " + whom + "'s donor");
            return std::nullopt;
        }
        if (slot.third_hold.LetGoTries() == 1) Say(who + "'s Lifter lets go of " + whom + "'s donor (the game's own drop)");
        c.function = input_.main_base + CoopLiftPlayer::release::kLetGo;
        c.x[0] = lifter;
        c.x[1] = 1;
        return c;
    case CoopLiftPlayer::ThirdHold::Do::lift_gave_up:
        Say(who + "'s Lifter did not take " + whom + "'s donor after " + std::to_string(th::kLiftTries) +
            " lift calls: it follows " + whom + "'s own places " +
            LiftTryText(guest, slot.actor, donor_actor, lifter_read, g.state, gate));
        return std::nullopt;
    case CoopLiftPlayer::ThirdHold::Do::gave_up:
        Say(who + "'s Lifter still holds " + whom + "'s donor after " +
            std::to_string(CoopLiftPlayer::release::kTries) + " let-go calls: left to the game");
        return std::nullopt;
    }
    return std::nullopt;
}

// carry-fable S2/S3 (CoopLiftPlayer::seat, SeatRide; coord reports/carry-fable.md): on OUR game, while another player
// carries our Link (SetOurCarrier, OurCarry::held), our REAL Link rides the seat on that player's COPY (this slot: their
// look donor, or their puppet with real Players off) by the game's own ride call, as Link rides a Like Like: the game
// holds him on the copy's Weapon_R bone every frame, with no body of his own, so nothing falls or snaps back (rows
// 430/431/434: the Lifter of a remote real Player dropped a held Link ~3 frames after every take). Every end is the
// game's own get-off (main+0x11de7d0(rider, 1, 1)); thrown, our Link's controller then gets the carrier game's
// measured velocity once, through its own SetLinearVelocity, and its own fall flies and lands it. `ending`: this
// slot's actor goes (deleted, re-made): off first.
// fix-epona-seat-p3-drop-0144 (coord reports/rca-epona-seat-p3-drop-0144.md): the game's own "is riding"
// (main+0x11dc770): state [rider+0x38] 1 and the link at rider+0x20 valid (record +0x28, generation +0x30). The old
// reads ([rider+0x188] / [rider+0x190]) are never written by a ride: a seated Rider read as 'pending' for ever.
RiderNow ReadRider(Guest& guest, std::uint64_t actor, std::uint64_t host) {
    namespace st = CoopLiftPlayer::seat;
    namespace ba = CoopBossNative::addr;
    RiderNow r;
    std::uint64_t table = 0, rider = 0;
    if (actor == 0 || !ReadValue(guest, actor + ba::kActorComponents, table) || table == 0 ||
        !ReadValue(guest, table + st::kComponentRider, rider) || rider == 0) {
        return r;
    }
    r.read = true;
    r.rider = rider;
    ReadValue(guest, rider + st::kRiderState, r.state);
    std::uint32_t generation = st::kNoGeneration;
    if (ReadValue(guest, rider + st::kRiderGeneration, generation)) r.generation = generation;
    r.riding_any = st::RidesAny(r.state, r.generation);
    std::uint64_t record = 0, ridden = 0;
    if (r.riding_any && ReadValue(guest, rider + st::kRiderRecord, record) && record != 0 &&
        ReadValue(guest, record + st::kRecordActor, ridden)) {
        r.ridden = ridden;
    }
    r.riding_host = r.riding_any && host != 0 && r.ridden == host;
    return r;
}

namespace {
// The game's get-off (main+0x11de7d0(rider, 1, 1)): with state 1 it frees the seat, clears rider+0x20, state 0.
Call GetOffCall(std::uint64_t main_base, std::uint64_t rider) {
    namespace st = CoopLiftPlayer::seat;
    Call c;
    c.function = main_base + st::kGetOff;
    c.x[0] = rider;
    c.x[1] = st::kGetOffArg;
    c.x[2] = st::kGetOffArg;
    return c;
}
}  // namespace

std::optional<Call> Director::SeatRideCall(Slot& slot, Guest& guest, bool ending) {
    namespace st = CoopLiftPlayer::seat;
    namespace th = CoopLiftPlayer::third_hold;
    namespace ba = CoopBossNative::addr;
    // A player's copy only (CoopPuppet_*): the fairies' director runs this code too, on their Navi copies.
    if (slot.native || slot.actor == 0 || slot.block == 0 || slot.number >= kFreshBase ||
        slot.actor_name.rfind("CoopPuppet_", 0) != 0) {
        return std::nullopt;
    }
    // KILL SWITCH: off (the default), nothing here ever runs: no bind, no ride call (P0b: the call crashed the game).
    const std::optional<std::int32_t> seat_on = CarrySeat();
    if (!seat_on && !slot.seat_ride.Bound()) return std::nullopt;
    if (slot.horse_ride.Bound()) return std::nullopt;  // (design-epona-native-seat-0144 P3: the cell is the horse's)
    const std::uint8_t a = PlayerOf(slot.number);
    const auto our_carry = static_cast<OurCarry>(g_our_carry.load(std::memory_order_relaxed));
    const bool our_carrier = a != 0 && g_our_carrier.load(std::memory_order_relaxed) == a;
    const bool carry_held = seat_on && !ending && our_carrier && our_carry == OurCarry::held;
    if (!carry_held) slot.seat_watch = CoopLiftPlayer::FallbackWatch{};
    if (!carry_held && !slot.seat_ride.Bound()) {
        return std::nullopt;
    }
    const std::string who = "P" + std::to_string(a);
    const std::uint64_t ours = CoopPose::FindPlayer(guest, input_.main_base);  // our REAL Link, never a copy
    // fix-epona-seat-p3-drop-0144: the game's own "is riding" (ReadRider: state 1 + the link at rider+0x20).
    const RiderNow now = ReadRider(guest, ours, slot.actor);
    const bool rider_read = now.read;
    const std::uint64_t rider = now.rider;
    const bool riding_any = now.riding_any, riding_host = now.riding_host;
    const std::uint32_t rider_state = now.state;  // (not read: 0, idle: nothing of ours is on a Rider that is gone)
    std::uint64_t host_table = 0, ridable = 0;
    const bool ridable_read = ReadValue(guest, slot.actor + ba::kActorComponents, host_table) && host_table != 0 &&
                              ReadValue(guest, host_table + st::kComponentRidable, ridable) && ridable != 0;
    // The gate, as ThirdHoldCall's: the copy's record names it with its generation, and both vtables read.
    std::uint64_t vt = 0, base_vt = 0;
    const bool vt_read = ReadValue(guest, input_.main_base + th::kLinkVtableGot, vt) && vt != 0 &&
                         ReadValue(guest, input_.main_base + th::kLinkBaseVtableGot, base_vt) && base_vt != 0;
    const CoopLiftPlayer::LinkGate link = ReadLinkGate(guest, slot.actor, vt_read);
    const bool gate = link.Ok();
    const bool want = carry_held && rider_read && ridable_read && gate;
    const auto seat_say =
        slot.seat_watch.Frame(frames_, carry_held ? 1 : 0,
                              want ? CoopLiftPlayer::HoldState::ok : CoopLiftPlayer::HoldState::failing,
                              CoopLiftPlayer::kOurFallbackFrames);
    if (seat_say == CoopLiftPlayer::FallbackWatch::Say::recovered) {
        Say(who + " carries our Link: the seat ride on " + slot.actor_name + " can be made again after " +
            std::to_string(slot.seat_watch.Frames()) + " frames");
    }
    if (seat_say == CoopLiftPlayer::FallbackWatch::Say::failed) {
        Say(who + " carries our Link: no seat ride on " + slot.actor_name + " (" +
            (!rider_read ? "our Link's Rider not read"
             : !ridable_read ? "the copy has no Ridable: a pack without the carry seat"
                             : link.Why()) +
            "): our Link is not lifted (freed after " + std::to_string(CoopLiftPlayer::kNoHoldUs / 1000) + " ms)");
    }
    // What the Victim reads (OurLinkLifterHeld): our Link is on the carrier copy's seat now.
    if (our_carrier && our_carry != OurCarry::none) g_our_lifter_holds.store(riding_host, std::memory_order_relaxed);
    const auto step = slot.seat_ride.Frame(want, riding_host, riding_any, rider_state == 0);
    // (no pending state: the game seats in the ride call, so the next frame names the host)
    if (slot.seat_ride.Mounted()) {
        Say("our Link is ON the seat of " + who + "'s copy (rider state " + std::to_string(rider_state) +
            ", our main verb " + std::to_string(g_our_main_verb.load(std::memory_order_relaxed)) + ")");
    }
    const std::uint64_t cell = slot.block + block::kThirdLink;
    const std::int32_t seat = seat_on.value_or(st::kSeat);
    Call c;
    switch (step) {
    case CoopLiftPlayer::SeatRide::Do::nothing:
        break;
    case CoopLiftPlayer::SeatRide::Do::bind:
        WriteValue(guest, cell, vt + th::kVtableOffset);  // want: vt read
        WriteValue(guest, cell + 8, std::uint64_t{0});
        WriteValue(guest, cell + 0x10, th::kLinkGeneration);
        c.function = input_.main_base + th::kBind;
        c.x[0] = cell;
        c.x[1] = slot.actor;
        c.x[2] = 0;
        return c;
    case CoopLiftPlayer::SeatRide::Do::ride:
    case CoopLiftPlayer::SeatRide::Do::get_off: {
        const bool off = step == CoopLiftPlayer::SeatRide::Do::get_off;
        if (!rider_read) return std::nullopt;  // (our Link gone: a load; the next frames see nothing ridden)
        if (off) {
            if (slot.seat_ride.OffTries() == 1) {
                Say("our Link gets off " + who + "'s copy (the game's own get-off, main+" + Hex(st::kGetOff) +
                    (our_carry == OurCarry::thrown ? ", thrown)" : ")"));
            }
            return GetOffCall(input_.main_base, rider);
        }
        std::uint64_t arg = 0;
        ReadValue(guest, input_.main_base + st::kRideArgGot, arg);
        Say("our Link rides " + who + "'s copy " + slot.actor_name + " (the game's own ride, main+" + Hex(st::kRide) +
            " seat " + std::to_string(seat) + ", call " + std::to_string(slot.seat_ride.RideTries()) +
            ", rider state " + std::to_string(rider_state) + ", carry-fable S2)");
        c.function = input_.main_base + st::kRide;
        c.x[0] = rider;
        c.x[1] = cell;
        c.x[2] = static_cast<std::uint64_t>(st::kModeRide);
        c.x[3] = static_cast<std::uint64_t>(seat);
        c.x[4] = arg;
        return c;
    }
    case CoopLiftPlayer::SeatRide::Do::unbind:
        if (slot.seat_ride.GotOff()) {
            const bool thrown = our_carrier && our_carry == OurCarry::thrown;
            // interactions-smooth P1 (r2 C2): no velocity call after the get-off any more (it never flew a Player,
            // throw-dist-fable); the game's own fall flies our Link. The mark's velocity is read by ThrowVector only.
            Say("our Link is off " + who + "'s copy" + (thrown ? " (thrown: the game's own fall flies it)" : ""));
            if (thrown) g_our_got_off.store(true, std::memory_order_relaxed);
        }
        if (vt_read) WriteValue(guest, cell, base_vt + th::kVtableOffset);
        c.function = input_.main_base + th::kUnbind;
        c.x[0] = cell;
        return c;
    case CoopLiftPlayer::SeatRide::Do::ride_gave_up:
        Say("our Link does not ride " + who + "'s copy (" + std::to_string(slot.seat_ride.RideTries()) +
            " ride call(s), " + std::to_string(slot.seat_ride.WaitFrames()) + " frames on another ride, rider state " +
            std::to_string(rider_state) + (riding_any ? ", it rides another actor" : "") + "): not lifted");
        break;
    case CoopLiftPlayer::SeatRide::Do::off_gave_up:
        Say("our Link still rides after " + std::to_string(st::kOffTries) +
            " get-off calls (rider state " + std::to_string(rider_state) + "): left to the game, the cell stays bound");
        break;
    }
    return std::nullopt;
}
// design-form-grab step 2b (GRAB COPY RIDE GO, Coordinator #397; OFF by default: GrabCopyRide, NG3 unproven, P0b):
// on the HOLDER's game (our own live form) and on a THIRD game (the holder's Foe copy) the held player's Link copy (this
// slot) rides the holder's form's own seat by the game's own ride call, as SeatRideCall's steps (bind, ONE ride call
// while the Rider is idle, wait while pending, the game's get-off at off, unbind only when idle), so that game's own
// module plays Attack_Loop, its bites and Attack_End on the copy. The rider here is the COPY's own Rider (a Link copy
// keeps the Player's RiderRef: native_copy.py drops none), never our real Link. One call a hold (CopyRideGate): a
// refused call or the game's own let-go is not asked again. Every step is logged for NG3 ("grab: copy ride ...").
std::optional<Call> Director::GrabRideCall(Slot& slot, Guest& guest, bool ending) {
    namespace st = CoopLiftPlayer::seat;
    namespace th = CoopLiftPlayer::third_hold;
    namespace ba = CoopBossNative::addr;
    // Off (the default): nothing here ever runs: no read, no bind, no ride call.
    if (!GrabCopyRide() && !slot.grab_ride.Bound()) return std::nullopt;
    // A player's Link copy only (CoopPuppet_*), never a real Player or the fairies' Navi copies; its cell is the
    // carry seat's too: never while that one is bound.
    if (slot.native || slot.actor == 0 || slot.block == 0 || slot.number >= kFreshBase ||
        slot.actor_name.rfind("CoopPuppet_", 0) != 0 || slot.seat_ride.Bound() || slot.horse_ride.Bound()) {
        return std::nullopt;
    }
    const std::uint8_t victim = PlayerOf(slot.number);
    const std::uint64_t asked = ending || !GrabCopyRide() ? 0 : GrabRideHost(victim);
    if (asked == 0 && !slot.grab_ride.Bound()) {
        slot.grab_gate.Want(0, false, 0, true, false);
        slot.grab_watch = CoopLiftPlayer::FallbackWatch{};
        return std::nullopt;
    }
    const std::string who = "P" + std::to_string(victim);
    // The copy's Rider (its own, from the Player's pack) and the host's Ridable (the enemy's own seat, G1 / G7).
    const std::uint64_t host = slot.grab_ride.Bound() ? slot.grab_host : asked;
    // fix-epona-seat-p3-drop-0144: the game's own "is riding" (ReadRider: state 1 + the link at rider+0x20).
    const RiderNow now = ReadRider(guest, slot.actor, host);
    const bool rider_read = now.read;
    const std::uint64_t rider = now.rider;
    const bool riding_any = now.riding_any, riding_host = now.riding_host;
    const std::uint32_t rider_state = now.state;
    std::uint64_t host_table = 0, ridable = 0;
    const bool ridable_read = host != 0 && ReadValue(guest, host + ba::kActorComponents, host_table) &&
                              host_table != 0 && ReadValue(guest, host_table + st::kComponentRidable, ridable) &&
                              ridable != 0;
    // The gate, as SeatRideCall's: the host's record names it with its generation, and both vtables read.
    std::uint64_t vt = 0, base_vt = 0;
    const bool vt_read = ReadValue(guest, input_.main_base + th::kLinkVtableGot, vt) && vt != 0 &&
                         ReadValue(guest, input_.main_base + th::kLinkBaseVtableGot, base_vt) && base_vt != 0;
    const CoopLiftPlayer::LinkGate link = ReadLinkGate(guest, host, vt_read);
    const bool gate = link.Ok();
    // Bound: the cell names the host already (only the same host keeps the ride; another or none: off first).
    const bool ready = asked != 0 && rider_read &&
                       (slot.grab_ride.Bound() ? asked == slot.grab_host : ridable_read && gate);
    const auto grab_say = slot.grab_watch.Frame(frames_, asked,
                                                ready                     ? CoopLiftPlayer::HoldState::ok
                                                : slot.grab_ride.Bound() ? CoopLiftPlayer::HoldState::waiting
                                                                         : CoopLiftPlayer::HoldState::failing);
    if (grab_say == CoopLiftPlayer::FallbackWatch::Say::recovered) {
        Say("grab: copy ride: " + who + "'s copy can ride the form at " + Hex(asked) + " again after " +
            std::to_string(slot.grab_watch.Frames()) + " frames");
    }
    if (grab_say == CoopLiftPlayer::FallbackWatch::Say::failed) {
        Say("grab: copy ride: " + who + "'s copy " + slot.actor_name + " does not ride the form at " + Hex(asked) + " (" +
            (!rider_read ? "the copy's Rider not read: NG3, a copy with no Rider"
             : !ridable_read ? "the form has no Ridable read"
                             : link.Why()) +
            "): the copy stands at its sampled place");
    }
    // Unbound and not ready (a read missed this frame): no ride and the gate left as it is (a 0 there would re-arm a
    // spent hold: one call a hold). The hold's real end (asked 0) resets it above.
    const bool want = (ready || slot.grab_ride.Bound()) &&
                      slot.grab_gate.Want(ready ? asked : 0, slot.grab_ride.Bound(), slot.grab_ride.RideTries(),
                                          rider_state == 0, riding_host);
    if (slot.grab_gate.TakeRefused()) {
        Say("grab: copy ride: NG3 FAILS: the game refused the one ride call of " + who + "'s copy on " + Hex(host) +
            " (rider state " + std::to_string(rider_state) + "): the copy is not ridden this hold (no further call)");
    }
    const int waited = slot.grab_ride.WaitFrames();
    const auto step = slot.grab_ride.Frame(want, riding_host, riding_any, rider_state == 0);
    if (slot.grab_ride.Mounted()) {
        Say("grab: copy ride: " + who + "'s copy is ON the form's seat after " + std::to_string(waited) +
            " pending frame(s) (NG3: the ride call taken, no crash yet)");
    }
    const std::uint64_t cell = slot.block + block::kThirdLink;
    Call c;
    switch (step) {
    case CoopLiftPlayer::SeatRide::Do::nothing:
        break;
    case CoopLiftPlayer::SeatRide::Do::bind:
        slot.grab_host = asked;
        if (victim < g_grab_bound_host.size()) g_grab_bound_host[victim].store(asked, std::memory_order_relaxed);
        WriteValue(guest, cell, vt + th::kVtableOffset);  // want: vt read
        WriteValue(guest, cell + 8, std::uint64_t{0});
        WriteValue(guest, cell + 0x10, th::kLinkGeneration);
        c.function = input_.main_base + th::kBind;
        c.x[0] = cell;
        c.x[1] = asked;
        c.x[2] = 0;
        return c;
    case CoopLiftPlayer::SeatRide::Do::ride:
    case CoopLiftPlayer::SeatRide::Do::get_off: {
        const bool off = step == CoopLiftPlayer::SeatRide::Do::get_off;
        if (!rider_read) return std::nullopt;  // (the copy gone: nothing ridden)
        if (off) {
            if (slot.grab_ride.OffTries() == 1) {
                Say("grab: copy ride: " + who + "'s copy gets off the form (the game's own get-off, main+" +
                    Hex(st::kGetOff) + "; NG3's get-off)");
            }
            return GetOffCall(input_.main_base, rider);
        }
        std::uint64_t arg = 0;
        ReadValue(guest, input_.main_base + st::kRideArgGot, arg);
        Say("grab: copy ride: " + who + "'s copy " + slot.actor_name + " rides the form at " + Hex(host) +
            " (the game's own ride, main+" + Hex(st::kRide) + " seat " + std::to_string(st::kSeat) + ", rider state " +
            std::to_string(rider_state) + "; NG3 under test)");
        c.function = input_.main_base + st::kRide;
        c.x[0] = rider;
        c.x[1] = cell;
        c.x[2] = static_cast<std::uint64_t>(st::kModeRide);
        c.x[3] = static_cast<std::uint64_t>(st::kSeat);
        c.x[4] = arg;
        return c;
    }
    case CoopLiftPlayer::SeatRide::Do::unbind:
        if (slot.grab_ride.GotOff()) {
            Say("grab: copy ride: " + who + "'s copy is off the form (NG3: ride and get-off done)");
        }
        slot.grab_host = 0;
        if (victim < g_grab_bound_host.size()) g_grab_bound_host[victim].store(0, std::memory_order_relaxed);
        if (vt_read) WriteValue(guest, cell, base_vt + th::kVtableOffset);
        c.function = input_.main_base + th::kUnbind;
        c.x[0] = cell;
        return c;
    case CoopLiftPlayer::SeatRide::Do::ride_gave_up:
        Say("grab: copy ride: NG3: " + who + "'s copy is not ridden: " +
            (rider_state == 0 ? "the game refused the ride (" + std::to_string(slot.grab_ride.RideTries()) + " calls"
                              : "its Rider rides another actor (" + std::to_string(slot.grab_ride.WaitFrames()) +
                                    " frames") +
            ", rider state " + std::to_string(rider_state) + ")");
        break;
    case CoopLiftPlayer::SeatRide::Do::off_gave_up:
        Say("grab: copy ride: " + who + "'s copy still rides after " + std::to_string(slot.grab_ride.OffTries()) +
            " get-off calls: the game keeps it (its delete waits, bounded)");
        break;
    }
    return std::nullopt;
}

// design-epona-native-seat-0144 P3 (coord reports/design-epona-native-seat-0144.md; LICHII_COOP_HORSE_SEAT, default off):
// another player who rides Epona is seated on their horse copy (the game's own Animal_Epona_Adult with its own Ridable,
// its brain held, coop_ride.h) by the game's own ride call, as OneShotPlayerRideOnLastRiddenAnimal seats Link:
// main+0x2e9d5c0(their copy's Rider, the link cell naming the horse, mode 1, seat 0, [main+0x4c7e618]). The steps are
// SeatRide's (bind, ONE ride call, seated in the call, the game's get-off main+0x11de7d0(rider, 1, 1) when the ride is
// over, unbind only once the Rider is idle and rides nothing; fix-epona-seat-p3-drop-0144), on the slot's link cell (kThirdLink: never while the carry seat or the grab ride
// has it). While the cell is bound the copy is the seat's (no place of ours, the 'left' rule) and the ride module keeps
// the horse copy (HorseSeated), so neither goes from under a Rider that is pending or riding.
namespace {
constexpr int kHorseSeatEvery = 60;     // rca-epona-seat-rider-floats-0144: a seat line every this many frames, whole ride
constexpr int kHorseReplaySay = 60;     // its own command played over the riding one: said once per this many replays
constexpr int kHorseSeenWait = 180;     // review-0144-is: frames from the mount for its slot 0 to take a riding command
}  // namespace

// rca-epona-seat-rider-floats-0144 steps 1-2: the game's ride seats their copy (its Rider, state 1) but leaves its Player
// in the on-foot Wait (main verb 40), so it stood on the seat point. While it is mounted (only then: slot.horse_mounted is
// never true with LICHII_COOP_HORSE_SEAT off, in Solo or idle co-op, HorseRideCall returning before any read), its
// player's sampled riding command (CoopDbnoBody::Riding: Horse*, AimHorse*, Rideon*, RideOn*, DismountHorse) is played
// on its AS slot 0 with Animate's own steps (PlayFollow: the game's play call kPlayAs, SetFrame, the partial slots). A
// sample that is no riding name (lag, the frame before 'off') keeps the last one; none yet: nothing is played. Its own
// Wait node may play 'Wait*' over it: its slot 0 is read once a frame (from the frame after a play) and the riding
// command is played again at once (a backstop of 1), said once per kHorseReplaySay replays. No place or turn of ours.
std::optional<Call> Director::HorsePoseCall(Slot& slot, const Target* target, Guest& guest, std::uint64_t now_ms) {
    (void)now_ms;
    if (!slot.horse_mounted) return std::nullopt;
    // review-0144-is: its slot 0 never took a riding command (a name its AS set lacks, a hidden copy's AS not run, no
    // riding sample): no more play calls this ride, said once; their donor stays the body drawn (HorseMounted needs
    // horse_seen), so the copy is never left hidden with nothing drawn in its place.
    if (slot.horse_pose_gave_up) return std::nullopt;
    if (!slot.horse_seen && slot.horse_pose_frames > kHorseSeenWait) {
        slot.horse_pose_gave_up = true;
        const auto own = OwnCommand(guest, slot.actor);
        Say("horse seat: P" + std::to_string(PlayerOf(slot.number)) + "'s copy gave up its riding command: none taken in " +
            std::to_string(kHorseSeenWait) + " frames (own '" + own.value_or("unread") + "', theirs '" +
            slot.horse_command.name + "'): their donor stays the body drawn this ride");
        return std::nullopt;
    }
    if (target != nullptr && target->anim && CoopDbno::Body::Riding(target->anim->name) &&
        target->anim->name.size() < block::kAnimCapacity) {
        slot.horse_command = *target->anim;
        slot.horse_serial = target->anim_serial;
    }
    if (slot.horse_command.name.empty()) return std::nullopt;
    const std::uint64_t controller = Controller(guest, slot.actor);
    if (controller == 0) return std::nullopt;
    const std::string who = "P" + std::to_string(PlayerOf(slot.number));
    if (slot.anim_name == slot.horse_command.name && !slot.frame_to_set && slot.sync_next == 0 &&
        frames_ >= slot.cut_verify_frame && slot.horse_read_frame != frames_) {
        slot.horse_read_frame = frames_;
        const std::optional<std::string> own = Playing(guest, controller);
        if (own && *own != slot.anim_name) {
            if (++slot.horse_replays % kHorseReplaySay == 1) {
                Say("horse seat: " + who + "'s copy plays its own '" + *own + "': '" + slot.anim_name +
                    "' played again (" + std::to_string(slot.horse_replays) + " so far)");
            }
            slot.anim_name.clear();  // played again just below
        }
    }
    return PlayFollow(slot, slot.horse_command, slot.horse_serial, guest, controller, who);
}

// rca-epona-seat-rider-floats-0144: a mount, get-off or given-up ride starts its horse pose afresh (the next mount plays
// its first riding command, and their donor is drawn until its slot 0 plays one).
void Director::ForgetHorsePose(Slot& slot) {
    slot.horse_command = Anim{};
    slot.horse_serial = 0;
    slot.horse_read_frame = 0;
    slot.horse_replays = 0;
    slot.horse_seen = false;
    slot.horse_pose_gave_up = false;
    slot.anim_name.clear();
    slot.frame_to_set.reset();
    slot.sync_next = 0;
}

Call HorseRideArgs(std::uint64_t main_base, std::uint64_t rider, std::uint64_t cell, bool off, std::uint64_t arg) {
    namespace st = CoopLiftPlayer::seat;
    if (off) return GetOffCall(main_base, rider);  // (fix-epona-seat-p3-drop-0144: mode 3 is no get-off)
    Call c;
    c.function = main_base + st::kRide;
    c.x[0] = rider;
    c.x[1] = cell;
    c.x[2] = static_cast<std::uint64_t>(st::kModeRide);
    c.x[3] = static_cast<std::uint64_t>(st::kSeat);
    c.x[4] = arg;
    return c;
}

// fix-epona-seat-ride-command-0144: the copy's main verb (its BSA's slot 0; -1 not read), as the seat line reads it.
static std::int32_t CopyMainVerb(Guest& guest, std::uint64_t actor) {
    namespace ba = CoopBossNative::addr;
    std::uint64_t parts = 0, bsa = 0;
    std::int32_t main_verb = -1;
    if (ReadValue(guest, actor + ba::kActorComponents, parts) && parts != 0 &&
        ReadValue(guest, parts + ba::kComponentBsa, bsa) && bsa != 0) {
        ReadValue(guest, ba::ActionVerbAt(bsa, CoopLiftPlayer::kMainSlot), main_verb);
    }
    return main_verb;
}

std::optional<Vec3> Director::HorseGroundSpot(const Slot& slot, Guest& guest) {
    if (slot.horse_ride.Bound() || !HorseSeatWaits(slot)) return std::nullopt;  // (seat off: no read at all)
    const std::uint64_t horse = HorseRideHost(PlayerOf(slot.number));
    Vec3 at{};
    if (horse == 0 || !ReadValue(guest, horse + addr::kActorPosition, at)) return std::nullopt;
    Vec3 facing{0.0f, 0.0f, 1.0f};
    if (Mat3 rows{}; ReadValue(guest, horse + addr::kActorRotation, rows)) {
        if (const auto f = CoopLiftPlayer::FlatFacingOfRows(rows)) facing = *f;
    }
    const Vec3 right = CoopLiftPlayer::RightOf(facing);
    return Vec3{at[0] - right[0] * kHorseGroundSideM, at[1] + kHorseGroundLiftM, at[2] - right[2] * kHorseGroundSideM};
}

std::optional<Call> Director::HorseRideCall(Slot& slot, Guest& guest, bool ending) {
    namespace st = CoopLiftPlayer::seat;
    namespace th = CoopLiftPlayer::third_hold;
    namespace ba = CoopBossNative::addr;
    const std::uint8_t player = PlayerOf(slot.number);
    // Off (the default) and nothing bound: nothing here ever runs (no read, no bind, no ride call).
    // Their real Player only (design-epona-p4-fail-0144 P3): a pack puppet has no Rider, and its player's horse is the
    // stand-in (HorseSeatPlayers).
    if (!RemoteNative(slot) || slot.actor == 0 || slot.block == 0 || player == 0 ||
        player >= g_horse_ride_host.size() || slot.actor_name.rfind("CoopNative_", 0) != 0) {
        return std::nullopt;
    }
    const std::uint64_t asked = ending ? 0 : HorseRideHost(player);
    if (asked == 0 && !slot.horse_ride.Bound()) {
        slot.horse_watch = CoopLiftPlayer::FallbackWatch{};
        slot.horse_gave_up = false;
        slot.horse_wait_frames = 0;
        slot.horse_pose_frames = -1;
        return std::nullopt;
    }
    if (!slot.horse_ride.Bound()) {
        if (slot.third_carried != 0 || slot.third_hold.Bound() || slot.object_actor != 0 || slot.object_hold.Bound()) {
            return std::nullopt;  // (the link cell is its Lifter's now: the horse waits)
        }
        // It starts dressed, parked (hidden, no input, no gravity) and put on its player's place (HorseSeatWaits).
        const Target* t = Wanted(slot.number);
        Vec3 at{};
        if (t == nullptr || !slot.native_parked || slot.body_move || !NativeReady(slot.number) ||
            !ReadValue(guest, slot.actor + addr::kActorPosition, at) ||
            CoopNativePlayer::Distance(at, HorseGroundSpot(slot, guest).value_or(t->position)) > 2.0f * kNativeFarM) {
            return std::nullopt;
        }
    }
    // One step a game frame (Next runs again after each call of a frame): the Rider's state is read the frame after a
    // call, and a second call at state 1 is what crashed the game (CoopLiftPlayer::SeatRide, P0).
    if (std::exchange(slot.horse_stepped, true)) return std::nullopt;
    const std::string who = "P" + std::to_string(player);
    // fix-epona-seat-ride-command-0144: ground first. No first ride call until the copy's main verb reads Wait (it
    // stands beside the horse copy: HorseGroundSpot, gravity 1). The ride keeps the verb it had at the call for the whole
    // ride; seated in its Fall (gravity 0) it never landed and Fall's node played 'Fall' over every riding command.
    if (!slot.horse_ride.Bound() && asked != 0) {
        const std::int32_t main_verb = CopyMainVerb(guest, slot.actor);
        if (main_verb != CoopLiftPlayer::verb::kWait) {
            // build-epona-seat-ride-verb-b0-0144 (B0 probe): what the waiting copy holds (Q2: its link 6d8).
            if (slot.horse_wait_frames % CoopRideProbe::kWaitEvery == 0) {
                Say(CoopRideProbe::WaitLine(who, CoopRideProbe::ReadValues(
                                                     [&guest](std::uint64_t a, void* out, std::size_t n) {
                                                         return guest.Read(a, out, n);
                                                     },
                                                     slot.actor)));
            }
            if (++slot.horse_wait_frames > st::kEndWaitFrames) {
                slot.horse_gave_up = true;  // (their donor in its riding pose; parked far up again)
                Say("horse seat: " + who + "'s copy never stood beside their horse copy (main verb " +
                    std::to_string(main_verb) + ", own '" + OwnCommand(guest, slot.actor).value_or("unread") + "')");
            }
            return std::nullopt;
        }
    }
    const std::uint64_t host = slot.horse_ride.Bound() ? slot.horse_host : asked;
    // fix-epona-seat-p3-drop-0144: the game's own "is riding" (ReadRider: state 1 + the link at rider+0x20).
    const RiderNow now = ReadRider(guest, slot.actor, host);
    const bool rider_read = now.read;
    const std::uint64_t rider = now.rider;
    const bool riding_any = now.riding_any, riding_host = now.riding_host;
    const std::uint32_t rider_state = now.state;
    std::uint64_t host_table = 0, ridable = 0;
    const bool ridable_read = host != 0 && ReadValue(guest, host + ba::kActorComponents, host_table) &&
                              host_table != 0 && ReadValue(guest, host_table + st::kComponentRidable, ridable) &&
                              ridable != 0;
    // The gate, as GrabRideCall's: the horse's record names it with its generation, and both vtables read.
    std::uint64_t vt = 0, base_vt = 0;
    const bool vt_read = ReadValue(guest, input_.main_base + th::kLinkVtableGot, vt) && vt != 0 &&
                         ReadValue(guest, input_.main_base + th::kLinkBaseVtableGot, base_vt) && base_vt != 0;
    const CoopLiftPlayer::LinkGate link = ReadLinkGate(guest, host, vt_read);
    const bool gate = link.Ok();
    // Bound: only the same horse keeps the ride (another or none: off first, then the new one).
    const bool ready =
        asked != 0 && rider_read && (slot.horse_ride.Bound() ? asked == slot.horse_host : ridable_read && gate);
    const auto horse_say = slot.horse_watch.Frame(frames_, asked,
                                                  ready                      ? CoopLiftPlayer::HoldState::ok
                                                  : slot.horse_ride.Bound() ? CoopLiftPlayer::HoldState::waiting
                                                                            : CoopLiftPlayer::HoldState::failing,
                                                  // (no Rider: given up at once below, so said at once)
                                                  rider_read ? CoopLiftPlayer::kFallbackFrames : 1);
    if (horse_say == CoopLiftPlayer::FallbackWatch::Say::recovered) {
        Say("horse seat: " + who + "'s copy can be seated on their horse copy " + Hex(asked) + " again after " +
            std::to_string(slot.horse_watch.Frames()) + " frames");
    }
    if (horse_say == CoopLiftPlayer::FallbackWatch::Say::failed) {
        Say("horse seat: " + who + "'s copy " + slot.actor_name + " is not seated on their horse copy " + Hex(asked) +
            " (" +
            (!rider_read ? "the copy's Rider not read: NP2, a copy with no Rider"
             : !ridable_read ? "the horse has no Ridable read"
                             : link.Why()) +
            "): it shows in its riding pose at its sampled place");
    }
    // (no Rider is no wait: parked far up again at once)
    if (asked != 0 && !ready && !slot.horse_ride.Bound() && !rider_read) slot.horse_gave_up = true;
    // (a horse that never gets ready: not waited for at its place longer than this, parked far up again)
    if (asked != 0 && !ready && !slot.horse_ride.Bound() && ++slot.horse_wait_frames > st::kEndWaitFrames) {
        slot.horse_gave_up = true;
    }
    // Our event, menu or load (busy): no first call; a seated rider stays.
    const bool want = ready || (slot.horse_ride.Bound() && asked == slot.horse_host && asked != 0);
    const auto step = slot.horse_ride.Frame(want, riding_host, riding_any, rider_state == 0, input_.local_event);
    if (slot.horse_ride.Mounted()) {
        // Drawn from the next frame, which hides their donor with it (NativeShown, HorseSeatFrame).
        slot.horse_mounted = true;
        slot.horse_gave_up = false;
        slot.horse_wait_frames = 0;
        slot.horse_pose_frames = 0;
        ForgetHorsePose(slot);  // (rider-floats: a new ride plays its first riding command again)
        CoopNativeGuard::SetSeated(slot.number, true);  // fix-epona-seat-ride-command-0144: not falling while seated
        slot.native_settling = false;
        slot.native_settle_frames = 0;
        Say("horse seat: " + who + " mounted (Rider names copy " + Hex(host) + ", rider state " +
            std::to_string(rider_state) + ", " + std::to_string(slot.horse_ride.RideTries()) +
            " ride call(s)): seated by the game's ride (NP1)");
    }
    // rca-epona-seat-rider-floats-0144 step 4: one seat line every kHorseSeatEvery frames for the whole ride: where the
    // game's attach has the copy against their sample and the horse copy, and what its slot 0 plays against theirs.
    if (slot.horse_mounted && slot.horse_pose_frames >= 0) {
        if (slot.horse_pose_frames % kHorseSeatEvery == 0) {
            // build-epona-seat-ride-verb-b0-0144 (B0 probe): the main verb with the links and the riding flag (Q1).
            const CoopRideProbe::ProbeValues probe = CoopRideProbe::ReadValues(
                [&guest](std::uint64_t a, void* out, std::size_t n) { return guest.Read(a, out, n); }, slot.actor);
            const std::int32_t main_verb = probe.verb.value_or(-1);
            const Target* t = Wanted(slot.number);
            Vec3 copy{}, horse{};
            const Vec3 sample = t != nullptr ? t->position : Vec3{};
            const bool copy_read = ReadValue(guest, slot.actor + addr::kActorPosition, copy);
            ReadValue(guest, host + addr::kActorPosition, horse);
            const auto own = OwnCommand(guest, slot.actor);
            char apart[24] = "?";
            if (copy_read && t != nullptr) {
                std::snprintf(apart, sizeof(apart), "%.2f", CoopNativePlayer::Distance(copy, sample));
            }
            char buf[224];
            std::snprintf(buf, sizeof(buf),
                          "copy (%.2f, %.2f, %.2f), their sample (%.2f, %.2f, %.2f), apart %s m, horse copy (%.2f, "
                          "%.2f, %.2f)",
                          copy[0], copy[1], copy[2], sample[0], sample[1], sample[2], apart, horse[0], horse[1],
                          horse[2]);
            Say("horse seat: " + who + "'s copy at the seat: " + buf + ", own AS '" + own.value_or("unread") +
                "', theirs '" + (t != nullptr && t->anim ? t->anim->name : std::string()) + "', main verb " +
                std::to_string(main_verb) + CoopRideProbe::LinkFields(probe) + ", rider state " +
                std::to_string(rider_state));
        }
        ++slot.horse_pose_frames;
    }
    const std::uint64_t cell = slot.block + block::kThirdLink;
    const std::uint32_t bit = 1u << player;
    switch (step) {
    case CoopLiftPlayer::SeatRide::Do::nothing:
        break;
    case CoopLiftPlayer::SeatRide::Do::bind: {
        slot.horse_host = asked;
        g_horse_seated.fetch_or(bit, std::memory_order_relaxed);
        WriteValue(guest, cell, vt + th::kVtableOffset);  // want: vt read
        WriteValue(guest, cell + 8, std::uint64_t{0});
        WriteValue(guest, cell + 0x10, th::kLinkGeneration);
        Call c;
        c.function = input_.main_base + th::kBind;
        c.x[0] = cell;
        c.x[1] = asked;
        c.x[2] = 0;
        return c;
    }
    case CoopLiftPlayer::SeatRide::Do::ride:
    case CoopLiftPlayer::SeatRide::Do::get_off: {
        const bool off = step == CoopLiftPlayer::SeatRide::Do::get_off;
        if (!rider_read) return std::nullopt;  // (the copy gone: nothing ridden)
        std::uint64_t arg = 0;
        if (!off) ReadValue(guest, input_.main_base + st::kRideArgGot, arg);
        if (!off || slot.horse_ride.OffTries() == 1) {
            Say(off ? "horse seat: " + who + "'s copy gets off their horse copy (the game's own get-off, main+" +
                          Hex(st::kGetOff) + ")"
                    : "horse seat: " + who + "'s copy " + slot.actor_name + " rides their horse copy " + Hex(host) +
                          " (the game's own ride, main+" + Hex(st::kRide) + " seat " + std::to_string(st::kSeat) +
                          ", rider state " + std::to_string(rider_state) + ")" +
                          // build-epona-seat-ride-verb-b0-0144 (B0 probe): the copy beside its horse copy at the call (Q2)
                          CoopRideProbe::LinkFields(CoopRideProbe::ReadValues(
                              [&guest](std::uint64_t a, void* out, std::size_t n) { return guest.Read(a, out, n); },
                              slot.actor)));
        }
        return HorseRideArgs(input_.main_base, rider, cell, off, arg);
    }
    case CoopLiftPlayer::SeatRide::Do::unbind: {
        if (slot.horse_ride.GotOff()) {
            Say("horse seat: " + who + "'s copy is off their horse copy (ride and get-off done)");
        }
        slot.horse_host = 0;
        slot.horse_mounted = false;
        slot.horse_gave_up = false;
        slot.horse_pose_frames = -1;
        ForgetHorsePose(slot);
        CoopNativeGuard::SetSeated(slot.number, false);
        g_horse_seated.fetch_and(~bit, std::memory_order_relaxed);
        if (vt_read) WriteValue(guest, cell, base_vt + th::kVtableOffset);
        Call c;
        c.function = input_.main_base + th::kUnbind;
        c.x[0] = cell;
        return c;
    }
    case CoopLiftPlayer::SeatRide::Do::ride_gave_up:
        slot.horse_mounted = false;                // their donor is the body shown again
        ForgetHorsePose(slot);
        CoopNativeGuard::SetSeated(slot.number, false);
        slot.horse_gave_up = rider_state == 0;     // (idle: parked far up again; on another ride: left alone)
        Say("horse seat: " + who + "'s copy is not seated: " +
            (rider_state == 0 ? "the game refused the ride (" + std::to_string(slot.horse_ride.RideTries()) + " calls"
                              : "its Rider rides another actor (" + std::to_string(slot.horse_ride.WaitFrames()) +
                                    " frames, no ride call of ours") +
            ", rider state " + std::to_string(rider_state) + "): their donor shows the ride (NP1)");
        break;
    case CoopLiftPlayer::SeatRide::Do::off_gave_up:
        Say("horse seat: " + who + "'s copy still rides after " + std::to_string(slot.horse_ride.OffTries()) +
            " get-off calls: the game keeps it (its delete and the horse's wait, bounded)");
        break;
    }
    return std::nullopt;
}

static_assert(block::kSeatVelocity + 0x10 <= block::kSize);

// Row 414 (CoopLiftPlayer::object_hold; reports/remote-hold-414.md): on a game where another player holds a thing (a
// cucco or Ruto copy, a pot or rock), that player's real Player (this slot) holds our copy of it with its own Lifter,
// as the game holds any carried thing, by the same steps as ThirdHoldCall (bind a link to the actor, the Lifter's
// lift, unbind; the game's own drop at every end: its player threw, put down or let go, the actor is no longer the
// one it holds, this slot goes: `ending`). While it holds it the pose paths write no place to it
// (NativelyHeldObjects), so the game's hold alone keeps it in the hands: no sinking and snapping back. Not taken
// (no link gate, kLiftTries refused): said once, and the copy follows its owner's places as before. A player carry
// (ThirdHoldCall) has the Lifter and the link cell first.
std::optional<Call> Director::ObjectHoldCall(Slot& slot, Guest& guest, const Target* target, bool ending) {
    namespace th = CoopLiftPlayer::third_hold;
    namespace oh = CoopLiftPlayer::object_hold;
    if (slot.number >= kDonorBase) return std::nullopt;
    const std::uint8_t a = PlayerOf(slot.number);
    if (a >= oh::kPlayers) return std::nullopt;
    // Row 414 step 2: an object its player holds, else the bomb copy in its hands (the game's own Item_Bomb).
    const std::uint64_t object = g_object_held[a].load(std::memory_order_relaxed);
    const std::uint64_t candidate = ending || !g_watch_places.load(std::memory_order_relaxed) ? 0
                                    : object != 0 ? object
                                                  : g_bomb_held[a].load(std::memory_order_relaxed);
    if (candidate == 0) slot.object_gate_watch = CoopLiftPlayer::FallbackWatch{};  // (over: its next one is said again)
    if (candidate == 0 && slot.object_actor == 0 && !slot.object_hold.Bound()) return std::nullopt;
    if (slot.actor == 0 || slot.block == 0) return std::nullopt;
    const bool third_busy = slot.third_carried != 0 || slot.third_hold.Bound();
    // Another actor than the one held: the old one is let go first, then the new one taken.
    const std::uint64_t actor = slot.object_actor != 0 ? slot.object_actor : candidate;
    const std::string who = "P" + std::to_string(a);
    char name[24];
    std::snprintf(name, sizeof(name), "%#llx", static_cast<unsigned long long>(actor));
    const std::string what = std::string("object ") + name;
    namespace ba = CoopBossNative::addr;
    std::uint64_t table = 0, lifter = 0;
    CoopLiftPlayer::GameHeld g;
    const bool lifter_read = ReadValue(guest, slot.actor + ba::kActorComponents, table) && table != 0 &&
                             ReadValue(guest, table + CoopLiftPlayer::held::kComponentLifter, lifter) && lifter != 0 &&
                             ReadValue(guest, lifter + CoopLiftPlayer::held::kLifterState, g.state) &&
                             ReadValue(guest, lifter + CoopLiftPlayer::held::kLifterHeldId, g.id);
    bool held = false, other = false;
    if (lifter_read) {
        std::uint32_t id = CoopLiftPlayer::held::kNoId;
        const bool id_read = ReadValue(guest, actor + CoopLiftPlayer::held::kActorId, id);
        const auto h = CoopLiftPlayer::HeldOf(g, id_read ? id : CoopLiftPlayer::held::kNoId);
        held = h == CoopLiftPlayer::HeldBy::this_copy;
        other = h == CoopLiftPlayer::HeldBy::other;
    }
    std::uint64_t vt = 0, base_vt = 0;
    const bool vt_read = ReadValue(guest, input_.main_base + th::kLinkVtableGot, vt) && vt != 0 &&
                         ReadValue(guest, input_.main_base + th::kLinkBaseVtableGot, base_vt) && base_vt != 0;
    const CoopLiftPlayer::LinkGate link = ReadLinkGate(guest, actor == candidate ? actor : 0, vt_read);
    const bool gate = link.Ok();
    const std::string command = target != nullptr && target->anim ? target->anim->name : std::string();
    // A parked real Player (its donor stands in, out of sight) holds nothing for its player, and one just put back on
    // its place lifts only once it stands there (th::CarrierReady, as a player carry: a lift taken during the unpark's
    // put and landing is dropped by the game): the copy follows places until then.
    const bool carrier_ready = th::CarrierReady(slot.native, slot.native_parked, slot.native_live_frames);
    const bool want =
        actor == candidate && lifter_read && carrier_ready && th::HoldKept(slot.park_step, slot.native_parked, held) &&
        oh::Wanted(candidate, command, third_busy, gate);
    // (Any command but a throw: the sample is Lift* only for the pick-up, so a lasting failure is mostly a carry's.)
    const bool object_failing = !want && actor == candidate && command.find("Throw") == std::string::npos;
    const auto object_say = slot.object_gate_watch.Frame(frames_, candidate,
                                                         want             ? CoopLiftPlayer::HoldState::ok
                                                         : object_failing ? CoopLiftPlayer::HoldState::failing
                                                                          : CoopLiftPlayer::HoldState::waiting);
    if (object_say == CoopLiftPlayer::FallbackWatch::Say::recovered) {
        Say(who + " holds " + what + ": its Lifter can hold it again after " +
            std::to_string(slot.object_gate_watch.Frames()) + " frames");
    }
    if (object_say == CoopLiftPlayer::FallbackWatch::Say::failed) {
        Say(who + " holds " + what + ": not held by its Lifter for " +
            std::to_string(slot.object_gate_watch.Frames()) + " frames (" +
            (!lifter_read           ? "its Lifter not read"
             : slot.native_parked ? "its real Player is parked"
             : !carrier_ready     ? "its real Player was just put back on its place"
             : third_busy         ? "it carries a player"
                                  : link.Why()) +
            "): it follows its owner's places");
    }
    // Row 501 F1 (oh::ArmsReady): arms first, then the hold. While wanted and not yet held the slot is ARMING:
    // CarrierPoseCall writes the carry variables and asks 'CommonUpper' as for a held thing, and the bind waits (the
    // ThirdHold busy wait: no lift try spent) until last frame's walk layer showed and every carry variable read back
    // as its player's, or oh::kArmsFirstFrames passed. Meanwhile no Lifter holds the copy (g_object_native 0), so it
    // stays on today's pre-take path: coop_spawn's followed place + setter of a copy no holder holds (review-0140-o R2).
    slot.object_arming = want && !held;
    slot.object_arming_frames = slot.object_arming ? slot.object_arming_frames + 1 : 0;
    const bool arms_ready = oh::ArmsReady(slot.carry_arms_shown, slot.carry_vars_kept, slot.object_arming_frames);
    if (slot.object_arming && arms_ready && !slot.object_arms_said) {
        slot.object_arms_said = true;
        const bool timed_out = !(slot.carry_arms_shown && slot.carry_vars_kept);
        Say(who + " arms first for " + what + ": " +
            (timed_out ? "the carry arms " + std::string(slot.carry_arms_shown ? "show" : "do not show") +
                             " and its carry variables are " + (slot.carry_vars_kept ? "kept" : "not kept") +
                             " after " + std::to_string(oh::kArmsFirstFrames) + " frames: lifted anyway"
                       : "the carry arms show and its carry variables read back as its player's after " +
                             std::to_string(slot.object_arming_frames) + " frame(s): lifted now"));
    }
    const bool arms_wait = slot.object_arming && !arms_ready && !slot.object_hold.Bound();
    const auto step = slot.object_hold.Frame(want, held, other, arms_wait);
    if (lifter_read) slot.object_last_held = held;
    g_object_native[a].store(held ? actor : 0, std::memory_order_relaxed);
    if (!want && !held && !slot.object_hold.Bound()) {
        if (slot.object_actor != 0) Say(who + "'s Lifter: " + what + " no longer held");
        slot.object_actor = 0;
        slot.object_last_held = false;
        slot.object_arms_said = false;  // row 501 F1: said again next carry
    } else {
        slot.object_actor = actor;
    }
    // A player carry owns the link cell: only a let-go of ours may go then.
    if (third_busy && step != CoopLiftPlayer::ThirdHold::Do::let_go) return std::nullopt;
    const std::uint64_t cell = slot.block + block::kThirdLink;
    Call c;
    switch (step) {
    case CoopLiftPlayer::ThirdHold::Do::nothing:
        return std::nullopt;
    case CoopLiftPlayer::ThirdHold::Do::bind:
        WriteValue(guest, cell, vt + th::kVtableOffset);
        WriteValue(guest, cell + 8, std::uint64_t{0});
        WriteValue(guest, cell + 0x10, th::kLinkGeneration);
        WriteValue(guest, slot.block + block::kThirdName, input_.main_base + th::kEmptyName);
        c.function = input_.main_base + th::kBind;
        c.x[0] = cell;
        c.x[1] = actor;  // want: its gate read on this actor
        c.x[2] = 0;
        return c;
    case CoopLiftPlayer::ThirdHold::Do::lift:
        Say(who + "'s Lifter takes " + what + " (the game's own carry, row 414)");
        c.function = input_.main_base + th::kLift;
        c.x[0] = lifter;
        c.x[1] = cell;
        c.x[2] = slot.block + block::kThirdName;
        c.x[3] = 1;
        return c;
    case CoopLiftPlayer::ThirdHold::Do::unbind:
        if (vt_read) WriteValue(guest, cell, base_vt + th::kVtableOffset);
        c.function = input_.main_base + th::kUnbind;
        c.x[0] = cell;
        return c;
    case CoopLiftPlayer::ThirdHold::Do::let_go:
        if (!lifter_read) return std::nullopt;
        if (slot.object_hold.LetGoTries() == 1) Say(who + "'s Lifter lets go of " + what + " (the game's own drop)");
        c.function = input_.main_base + CoopLiftPlayer::release::kLetGo;
        c.x[0] = lifter;
        c.x[1] = 1;
        return c;
    case CoopLiftPlayer::ThirdHold::Do::lift_gave_up:
        Say(who + "'s Lifter did not take " + what + " after " + std::to_string(th::kLiftTries) +
            " lift calls: it follows its owner's places " +
            LiftTryText(guest, slot.actor, actor, lifter_read, g.state, gate));
        return std::nullopt;
    case CoopLiftPlayer::ThirdHold::Do::gave_up:
        Say(who + "'s Lifter still holds " + what + " after " + std::to_string(CoopLiftPlayer::release::kTries) +
            " let-go calls: left to the game");
        return std::nullopt;
    }
    return std::nullopt;
}

static_assert(block::kNativeLook + 0x10 <= block::kThirdLink);  // CoopNativeLook::kCellBytes (0x10)
static_assert(block::kThirdLink + CoopLiftPlayer::third_hold::kLinkBytes <= block::kThirdName);
static_assert(block::kThirdName + 8 <= block::kSize);

// Row 408 (CoopLiftPlayer::AfterLift; owner: "after a player is dropped or thrown there should be no lasting effects
// lingering"). Every lift signal this copy has, on any game: its player carried (CoopPose::AsShown: its AS shows the
// carried pose, ours or a watched pair's), its player's command the carried pose, our Lifter holding it (asked or the
// game's own grab, lift_held_said) or owing its let-go, our Link holding its player (GameHolds), the game's own lift
// left to the game (lift_yield), a carrier's Lifter holding it (ThirdHeld), or its player the carrier of our Link or of
// a watched pair. Once none has been seen for kAfterLiftQuietMs, every end path (set down, a throw's landing, a drop on
// a hit, freed, the game's own let-go) asks the same thing: the copy made again fresh (lift_fresh: FreshCopies makes it
// hidden and swaps it in on one frame, no blink). A warp, a scene change or a disconnect deletes the slot's actor
// anyway; the new one starts with no lift state (the create's reset). A real Player (slot.native) is the game's own and
// keeps its actor (its donor slot is the one made fresh); a spare (kFreshBase) is never lifted.
void Director::AfterLiftFrame(Slot& slot, const Target* t, std::uint64_t now_ms) {
    if (!after_lift_ || slot.native || t == nullptr || slot.number >= kFreshBase) {  // (A1: not the fairies)
        slot.after_lift.Reset();
        return;
    }
    const std::uint8_t player = PlayerOf(slot.number);
    const bool carrier = player != 0 && (g_our_carrier.load(std::memory_order_relaxed) == player ||
                                         (player < 32 && (g_third_lifters.load(std::memory_order_relaxed) &
                                                          (1u << player)) != 0));
    // design-carry-free-actions P2: carried by the lift state (PlayerLifted), not the carried pose's name.
    const bool in_lift = PlayerLifted(player) ||
                         slot.lift_held_said == CoopLiftPlayer::HeldBy::this_copy || slot.let_go_owed ||
                         slot.lift_yield.Yielding() ||
                         ThirdHeld(slot) || carrier || slot.release_left.Active() ||  // (carry-smooth-0121)
                         slot.grab_ride.Bound();  // design-form-grab step 2b: a ridden copy is made fresh after
    if (in_lift && slot.lift_fresh) {
        slot.lift_fresh = false;  // a new lift before the swap: never swap a copy being lifted (the spare goes, hidden)
        Say("P" + std::to_string(slot.number) + " lift again before its fresh copy: made after this lift");
    }
    if (!slot.after_lift.Frame(in_lift, now_ms)) return;
    slot.lift_fresh = true;
    Say("P" + std::to_string(slot.number) + " lift over (" + slot.actor_name +
        "): a fresh copy is made hidden and swapped in on one frame, its pre-lift state (row 408: no lift state lingers)");
}

// Row 408: each copy owed a fresh copy (lift_fresh) gets a spare target: its own, hidden (parked as a look donor is),
// numbered kFreshBase + its number, no sounds. Once the spare is live, parked and dressed (CoopLiftPlayer::FreshSwapNow)
// the two slots swap actors in this frame, before NewFrame draws: the copy's number draws the fresh actor at its place
// this very frame and the old actor, now under the spare's number (fresh_old), is parked out of sight this same frame
// (row 423: never drawn beside the fresh one) and, once parked (CoopLiftPlayer::FreshOldGoes), has no target and is
// deleted unseen. So every frame has exactly one copy drawn. A copy going anyway (no target, another
// actor, not live) needs no spare: its next actor is fresh. A spare with no lift_fresh copy has no target: deleted
// unseen (parked).
void Director::FreshCopies() {
    for (auto& old : slots_) {
        if (!old.fresh_old) continue;
        const Target* t = Wanted(static_cast<std::uint8_t>(old.number - kFreshBase));
        // (row 445: after a PvP mode swap the old actor is the other mode's: still that copy's, parked the same way)
        if (t == nullptr ||
            (t->actor != old.actor_name && !CoopPvpNative::OnlyPvpDiffers(t->actor, old.actor_name)) ||
            CoopLiftPlayer::FreshOldGoes(old.fresh_frames, old.body && old.body_move)) {
            old.fresh_old = false;  // (no target from here: deleted, parked out of sight)
            continue;
        }
        ++old.fresh_frames;
        Target s = *t;  // parked under where the copy is (no sounds: the fresh one plays them)
        s.number = old.number;
        s.actor = old.actor_name;  // (its own actor: a target for another one would delete it where it is drawn)
        s.show = Show::hide;
        s.why = "the lifted copy swapped out, parked before its delete (row 423)";
        s.sounds.clear();
        s.donor.clear();
        s.native_parked = false;
        input_.targets.push_back(std::move(s));
    }
    for (auto& slot : slots_) {
        if (slot.number >= kFreshBase) continue;
        const Target* t = Wanted(slot.number);
        // Row 445: a live copy whose player was downed or is up again wants the other PvP mode's actor: made hidden
        // here and swapped in on one frame, as a lift's fresh copy is (no frame without the copy drawn).
        const bool live_here = t != nullptr && slot.phase == Phase::live && slot.actor != 0 && input_.scene == slot.scene;
        const bool only_pvp = t != nullptr && CoopPvpNative::OnlyPvpDiffers(t->actor, slot.actor_name);
        if (!only_pvp) slot.kind_gave_up = false;
        const bool kind = CoopPvpNative::KindSwapNow(only_pvp, live_here && !slot.remake, slot.native,
                                                     t != nullptr && CopyBusy(slot.number, *t), slot.kind_gave_up);
        if (kind && !slot.kind_fresh) {
            slot.kind_frames = 0;
            Say("P" + std::to_string(slot.number) + " PvP mode change (" + slot.actor_name + " -> " + t->actor +
                "): the new copy is made hidden and swapped in on one frame, this one drawn until then (row 445)");
        }
        slot.kind_fresh = kind;
        if (kind && CoopPvpNative::KindSwapGivesUp(++slot.kind_frames)) {
            slot.kind_fresh = false;
            slot.kind_gave_up = true;  // (re-made the old way: Next deletes it and creates the wanted one)
            Say("P" + std::to_string(slot.number) + " PvP mode change: its spare was not ready in " +
                std::to_string(slot.kind_frames) + " frames, re-made instead (row 445)");
        }
        if (!slot.lift_fresh && !slot.kind_fresh) continue;
        if (!live_here || (!slot.kind_fresh && t->actor != slot.actor_name)) {
            slot.lift_fresh = false;
            continue;
        }
        const auto spare_number = static_cast<std::uint8_t>(kFreshBase + slot.number);
        Slot* spare = nullptr;
        for (auto& s : slots_) {
            if (s.number == spare_number) spare = &s;
        }
        if (spare != nullptr) {
            const bool parked = spare->phase == Phase::live && spare->actor != 0 && spare->shown == Show::hide &&
                                spare->actor_name == t->actor && spare->scene == slot.scene;  // (row 445: the wanted one)
            spare->fresh_frames = parked ? spare->fresh_frames + 1 : 0;
            if (CoopLiftPlayer::FreshSwapNow(true, parked, spare->fresh_frames, spare->worn == slot.worn)) {
                const std::uint64_t old_actor = slot.actor;
                std::swap(slot, *spare);
                std::swap(slot.number, spare->number);  // (each number keeps its own: only the actors trade places)
                slot.lift_fresh = false;
                slot.fresh_frames = 0;
                slot.kind_fresh = false;
                slot.kind_gave_up = false;
                spare->lift_fresh = false;
                spare->kind_fresh = false;  // (row 445)
                spare->fresh_old = true;  // (parked out of sight from this frame, then deleted: FreshOldGoes)
                spare->fresh_frames = 1;  // this frame is the first: parked now (row 423: never drawn beside the fresh one)
                Target o = *t;
                o.number = spare->number;
                o.actor = spare->actor_name;  // (row 445: the old mode's actor after a PvP mode swap)
                o.show = Show::hide;
                o.why = "the lifted copy swapped out, parked before its delete (row 423)";
                o.sounds.clear();
                o.donor.clear();
                o.native_parked = false;
                input_.targets.push_back(std::move(o));
                Say("P" + std::to_string(slot.number) + " fresh copy swapped in on one frame (" + slot.actor_name +
                    ", actor " + std::to_string(slot.actor) + "); the lifted one (" + std::to_string(old_actor) +
                    ") goes once the fresh one is drawn (row 408)");
                continue;
            }
        }
        Target s = *t;  // (copied before the push: `t` points into the targets)
        s.number = spare_number;
        s.show = Show::hide;
        s.why = slot.kind_fresh ? "PvP mode change, hidden until swapped in (row 445)"
                                : "fresh copy after a lift, hidden until swapped in (row 408)";
        s.sounds.clear();
        s.donor.clear();
        s.native_parked = false;
        input_.targets.push_back(std::move(s));
    }
}

// warp-while-carried (third_hold::ParkOf): asked only for a real Player that is to be parked. Its throw's own park
// (ThrowClear) is the game's release already: it never waits.
bool Director::ParkWaits(Slot& slot, const Target& t) {
    using CoopLiftPlayer::third_hold::ParkStep;
    const bool player = (slot.third_carried != 0 && slot.third_last_held) || slot.third_hold.Bound();
    const bool thing = (slot.object_actor != 0 && slot.object_last_held) || slot.object_hold.Bound();
    const ParkStep step = slot.throw_clear ? ParkStep::park
                                           : CoopLiftPlayer::third_hold::ParkOf(slot.native_parked, player || thing,
                                                                                input_.local_event);
    if (step != slot.park_step && step != ParkStep::park) {
        Say("P" + std::to_string(slot.number) + " real Player is to be parked (" +
            ParkReasonText(false, t.why, t.park_why) + ") while its Lifter holds a " + (player ? "player" : "thing") +
            (step == ParkStep::stay ? ", in our own event: it stays on its place, hidden, until it ends"
                                    : ": let go first"));
    }
    slot.park_step = step;
    return step != ParkStep::park;
}

bool Director::ThirdHeld(const Slot& slot) const {
    if (slot.native || !CoopLiftPlayer::LiftKeyed(slot.number, slot.native, slot.actor_name)) return false;
    const std::uint8_t p = PlayerOf(slot.number);
    if (slot.number == p) return false;  // a donor (kDonorBase + p) only
    for (const Slot& s : slots_) {
        if (CoopLiftPlayer::CarrierHolds(s.native && s.phase == Phase::live && s.actor != 0, s.third_carried, p,
                                         s.third_last_held, s.third_hold.GaveUp())) {
            return true;
        }
    }
    return false;
}

// review-c123-35: every delete or park of a donor a carrier's Lifter holds goes through here: the donor is marked going
// (the carrier's want false: its own drop, capped by release::kTries) and the delete or park waits until it is not held.
bool Director::ThirdLetGoFirst(Slot& slot, const char* what) {
    if (!ThirdHeld(slot)) {
        slot.third_going = false;
        slot.third_event_said = false;
        return false;
    }
    if (CoopLiftPlayer::release::WaitsForEvent(true, input_.local_event)) {
        // Row 448 (third games, as Director::LetGoFirst): our own event runs (a loading zone, door, warp): no carrier
        // let-go asked inside it (the carrier's drop is a kLetGo call on its Lifter, the call that crashed the game
        // in a scene exit), and the donor is not parked or deleted under the carry until the event ends or the
        // scene goes. A drop already asked (third_going) is left as it is: ThirdHoldCall makes no carrier call at all in
        // our event and goes on with it after.
        if (!slot.third_event_said) {
            slot.third_event_said = true;
            Say("P" + std::to_string(PlayerOf(slot.number)) + "'s donor is " + what +
                " while a carrier's Lifter holds it, in our own event: no let-go until it ends");
        }
        return true;
    }
    slot.third_event_said = false;
    if (!slot.third_going) {
        Say("P" + std::to_string(PlayerOf(slot.number)) + "'s donor is " + what +
            " while a carrier's Lifter holds it: let go first");
    }
    slot.third_going = true;  // until the carrier's Lifter let go (ThirdHoldCall)
    return true;
}

// Probes B1 and B2 (docs/native-puppets.md), LICHII_COOP_DEBUG_BODY=1 only: beside each 'body:' line, what
// the game itself holds for the copy's body, read and never written. The actor's place is a field we write
// ourselves; the controller set's request (flags at +0x228, the 3x4 at +0x1d0) and the character controller's
// first 0x400 bytes are the game's, so a run can tell where the body really is and which field is its speed
// (our own Link's are dumped beside the copy's: his walk is a speed we know).
void Director::BodyProbe(Guest& guest, std::uint64_t actor, const std::string& who) const {
    static const bool on = [] {
        const char* v = std::getenv("LICHII_COOP_DEBUG_BODY");
        return v != nullptr && std::string_view(v) == "1";
    }();
    if (!on) {
        return;
    }
    constexpr std::uint64_t kComponents = 0x270;    // actor -> component table
    constexpr std::uint64_t kPhysics = 0x50;        // table -> the physics component
    constexpr std::uint64_t kSet = 0x20;            // physics -> the controller set
    constexpr std::uint64_t kRequestPlace = 0x1d0;  // set: the 3x4 the setter queued
    constexpr std::uint64_t kRequestFlags = 0x228;  // set: bits 0-1, a request waits
    constexpr std::uint64_t kCharacter = 0x1c8;     // set -> its character controller
    std::uint64_t parts = 0;
    std::uint64_t physics = 0;
    std::uint64_t set = 0;
    if (!ReadValue(guest, actor + kComponents, parts) || parts == 0 ||
        !ReadValue(guest, parts + kPhysics, physics) || physics == 0 ||
        !ReadValue(guest, physics + kSet, set) || set == 0) {
        Say(who + " body probe: no controller set (components " + Hex(parts) + ", physics " + Hex(physics) + ")");
        return;
    }
    Vec3 place{};
    std::array<float, 12> request{};
    std::uint32_t flags = 0;
    std::uint64_t character = 0;
    ReadValue(guest, actor + addr::kActorPosition, place);
    guest.Read(set + kRequestPlace, request.data(), sizeof(request));
    ReadValue(guest, set + kRequestFlags, flags);
    ReadValue(guest, set + kCharacter, character);
    char buf[420];
    std::snprintf(buf, sizeof(buf),
                  " body probe: actor place %.3f %.3f %.3f; set %s flags %08x, 3x4 at +0x1d0 = %.3f %.3f %.3f %.3f | "
                  "%.3f %.3f %.3f %.3f | %.3f %.3f %.3f %.3f; character controller %s",
                  place[0], place[1], place[2], Hex(set).c_str(), flags, request[0], request[1], request[2],
                  request[3], request[4], request[5], request[6], request[7], request[8], request[9], request[10],
                  request[11], Hex(character).c_str());
    Say(who + buf);
    std::array<std::uint8_t, 0x400> bytes{};
    if (character == 0 || !guest.Read(character, bytes.data(), bytes.size())) {
        return;
    }
    // 32 lines of 32 bytes in words of 4: two dumps (at rest, walking) differ where the speed is.
    for (std::size_t row = 0; row < bytes.size(); row += 32) {
        std::string line = who + " body probe: cct+" + Hex(row) + ":";
        for (std::size_t i = 0; i < 32; ++i) {
            char hex[4];
            std::snprintf(hex, sizeof(hex), "%s%02x", i % 4 == 0 ? " " : "", bytes[row + i]);
            line += hex;
        }
        Say(line);
    }
}

// Row 313 probe, LICHII_COOP_DEBUG_CLOTH=1 only, read and never written: the cloth the game simulates for an
// actor, read the way its hair code reads it (main+0x4b8438..0x4b84b4, disassembled from dump/main.plain):
// holder C = [[[[actor+0x270]+0x50]+0x20]+0x1c8]; if C != 0 and the s32 at C+0xd0 >= 1, the list
// O = [[[C+0xd8]]] holds an s32 count at O+0x10 and entries at [O+0x18], 0x78 bytes each; the game sets bit 0
// of each entry's u64 at +0x18 (and clears it where bit 3 is set). A puppet built without its cloth
// (pack --no-cloth) has C == 0 while our own Link's is set; with the cloth the first entry's floats change
// while the copy moves and settle while it stands.
// Row 375 (coop_cloth.h): the game makes every cloth paused and only a Player's or an NPC's own set-up lets it run;
// a copy has neither, so its cap, hair and tunic stood still. This clears the two paused bits of the copy's cloth
// list, as the Player's set-up does (main+0x2e7063c), checked each frame until it is sure, then once a second.
void Director::ClothRun(Slot& slot, Guest& guest) {
    if (slot.actor == 0) {
        return;
    }
    if (slot.cloth_actor != slot.actor) {
        slot.cloth_actor = slot.actor;
        slot.cloth_runs = 0;
        slot.cloth_tick = 0;
        slot.cloth_said = false;
    }
    if (slot.cloth_runs >= kClothSure && ++slot.cloth_tick < kClothCheckFrames) {
        return;
    }
    slot.cloth_tick = 0;
    const CoopCloth::Result r = CoopCloth::Resume(
        [&guest](std::uint64_t a, void* out, std::size_t n) { return guest.Read(a, out, n); },
        [&guest](std::uint64_t a, const void* in, std::size_t n) { return guest.Write(a, in, n); }, slot.actor);
    if (r == CoopCloth::Result::resumed) {
        slot.cloth_runs = 0;
        if (!slot.cloth_said) {
            slot.cloth_said = true;
            Say("P" + std::to_string(slot.number) + " cloth runs (" + slot.actor_name + ")");
        }
    } else if (r == CoopCloth::Result::running || r == CoopCloth::Result::none) {
        if (slot.cloth_runs < kClothSure) {
            ++slot.cloth_runs;
        }
    }
}

bool Director::ClothProbeOn() {
    static const bool on = [] {
        const char* v = std::getenv("LICHII_COOP_DEBUG_CLOTH");
        return v != nullptr && std::string_view(v) == "1";
    }();
    return on;
}

void Director::ClothProbe(Guest& guest, std::uint64_t actor, const std::string& who) const {
    if (!ClothProbeOn() || actor == 0) {
        return;
    }
    constexpr std::uint64_t kComponents = 0x270;  // actor -> component table
    constexpr std::uint64_t kPhysics = 0x50;      // table -> the physics component
    constexpr std::uint64_t kSet = 0x20;          // physics -> the controller set
    constexpr std::uint64_t kHolder = 0x1c8;      // set -> the cloth holder (the hair code's C)
    constexpr std::uint64_t kHolderCount = 0xd0;  // C: s32
    constexpr std::uint64_t kHolderList = 0xd8;   // C -> -> -> O
    constexpr std::uint64_t kListCount = 0x10;    // O: s32 entries
    constexpr std::uint64_t kListEntries = 0x18;  // O -> entries
    constexpr std::uint64_t kEntrySize = 0x78;
    constexpr std::uint64_t kEntryFlags = 0x18;   // entry: u64, bit 0 set by the hair code
    std::uint64_t parts = 0;
    std::uint64_t physics = 0;
    std::uint64_t set = 0;
    std::uint64_t holder = 0;
    ReadValue(guest, actor + kComponents, parts);
    if (parts != 0) {
        ReadValue(guest, parts + kPhysics, physics);
    }
    if (physics != 0) {
        ReadValue(guest, physics + kSet, set);
    }
    if (set != 0) {
        ReadValue(guest, set + kHolder, holder);
    }
    std::int32_t count = 0;
    std::uint64_t list = 0;
    std::int32_t entries = 0;
    std::uint64_t first = 0;
    if (holder != 0 && ReadValue(guest, holder + kHolderCount, count) && count >= 1) {
        std::uint64_t p = 0;
        if (ReadValue(guest, holder + kHolderList, p) && p != 0 && ReadValue(guest, p, p) && p != 0 &&
            ReadValue(guest, p, list) && list != 0) {
            ReadValue(guest, list + kListCount, entries);
            ReadValue(guest, list + kListEntries, first);
        }
    }
    std::string line = "cloth: " + who + " physics " + Hex(physics) + " set " + Hex(set) + " holder " +
                       Hex(holder) + " n " + std::to_string(count) + " list " + Hex(list) + " entries " +
                       std::to_string(entries);
    std::array<float, kEntrySize / 4> words{};
    std::uint64_t flags = 0;
    if (entries >= 1 && first != 0 && guest.Read(first, words.data(), sizeof(words)) &&
        ReadValue(guest, first + kEntryFlags, flags)) {
        char buf[40];
        std::snprintf(buf, sizeof(buf), " e0 flags %016llx:", static_cast<unsigned long long>(flags));
        line += buf;
        for (const float w : words) {
            std::snprintf(buf, sizeof(buf), " %.4g", w);
            line += buf;
        }
    }
    // Row 375: the gates of the game's per-actor cloth update (main+0x146100 -> main+0x1465d0 and its twin
    // main+0x166a08, both before the step main+0x148320; dump/main.plain). The update skips the actor when
    // actor u8 +0x6a4 bit 6 is set or (u16 +0x464 & 0x1008) != 0; it turns the whole cloth list off (O u64 +0x48
    // bit 0 = 0, so every entry goes to flags bit 2 with weight +0x20 = 0) when holder u8 +0x1d0 bit 0 or
    // u16 +0x1f6 bit 9 is set, and marks a pass that steps with holder u16 +0x1f4 bit 9. O +0xa0..+0xa8 is the
    // root velocity the step (main+0x39d9ef0) writes each frame.
    std::uint16_t a464 = 0;
    std::uint32_t a6a4 = 0;
    ReadValue(guest, actor + 0x464, a464);
    ReadValue(guest, actor + 0x6a4, a6a4);
    std::uint8_t h1d0 = 0;
    std::uint16_t h1f0 = 0;
    std::uint16_t h1f2 = 0;
    std::uint16_t h1f4 = 0;
    std::uint16_t h1f6 = 0;
    if (holder != 0) {
        ReadValue(guest, holder + 0x1d0, h1d0);
        ReadValue(guest, holder + 0x1f0, h1f0);
        ReadValue(guest, holder + 0x1f2, h1f2);
        ReadValue(guest, holder + 0x1f4, h1f4);
        ReadValue(guest, holder + 0x1f6, h1f6);
    }
    std::uint64_t o48 = 0;
    std::array<float, 3> vel{};
    if (list != 0) {
        ReadValue(guest, list + 0x48, o48);
        guest.Read(list + 0xa0, vel.data(), sizeof(vel));
    }
    char gate[200];
    std::snprintf(gate, sizeof(gate),
                  " | gates a464 %04x a6a4 %08x h1d0 %02x h1f0 %04x h1f2 %04x h1f4 %04x h1f6 %04x o48 %016llx v %.3g %.3g %.3g",
                  a464, a6a4, h1d0, h1f0, h1f2, h1f4, h1f6, static_cast<unsigned long long>(o48), vel[0], vel[1],
                  vel[2]);
    line += gate;
    // Row 403 (CoopCloth::Root): where the step takes this list's root from, the root it wrote last step
    // (translation O+0x7c/+0x8c/+0x9c), the origin it subtracts (O+0x128 while O u8 +0x4a bit 4 is clear,
    // main+0x39d9fe4..0x39da05c) and the actor's place: a copy whose root stands still while its place moves
    // shows which link of the chain it lacks.
    if (list != 0) {
        const CoopCloth::RootSource src = CoopCloth::Root(
            [&guest](std::uint64_t a, void* out, std::size_t n) { return guest.Read(a, out, n); }, list);
        std::array<float, 12> m{};
        std::array<float, 3> origin{};
        std::array<float, 3> place{};
        guest.Read(list + CoopCloth::kListRoot, m.data(), sizeof(m));
        guest.Read(list + 0x128, origin.data(), sizeof(origin));
        ReadValue(guest, actor + addr::kActorPosition, place);
        const auto off = [this](std::uint64_t p) { return p >= input_.main_base && p != 0 ? p - input_.main_base : p; };
        char root[400];
        std::snprintf(root, sizeof(root),
                      " | root %s res %llx id %08x%s part %d sub %d provider %llx vt main+%llx get main+%llx t %.3f "
                      "%.3f %.3f origin %.3f %.3f %.3f place %.3f %.3f %.3f",
                      src.kind == CoopCloth::RootKind::provider   ? "provider"
                      : src.kind == CoopCloth::RootKind::constant ? "CONSTANT"
                                                                  : "unread",
                      static_cast<unsigned long long>(src.resource), src.id, src.id_ok ? "" : "(part 0)", src.part,
                      src.sub, static_cast<unsigned long long>(src.provider),
                      static_cast<unsigned long long>(off(src.vtable)), static_cast<unsigned long long>(off(src.get)),
                      m[3], m[7], m[11], origin[0], origin[1], origin[2], place[0], place[1], place[2]);
        line += root;
    }
    // u32 +0x464 is the OR of the masks of the actor's requests (main+0x12ca24..0x12ca5c): a tree at +0x468 whose
    // nodes are {left +0, right +8, parent|colour +0x10, key u32 +0x18, mask u32 +0x1c}, added by main+0x12e210
    // (actor, key, mask), removed by main+0x20f7b0 (actor, key). Bit 0x800 of +0x464 is what main+0x12cb68 copies
    // into the cloth holder's off bit (+0x1d0 bit 0). Listed in order, at most 12.
    std::uint64_t root = 0;
    ReadValue(guest, actor + 0x468, root);
    std::vector<std::uint64_t> todo;
    if (root != 0) {
        todo.push_back(root);
    }
    int listed = 0;
    while (!todo.empty() && listed < 12) {
        const std::uint64_t node = todo.back();
        todo.pop_back();
        std::uint64_t left = 0;
        std::uint64_t right = 0;
        std::uint32_t key = 0;
        std::uint32_t mask = 0;
        if (!ReadValue(guest, node, left) || !ReadValue(guest, node + 8, right) || !ReadValue(guest, node + 0x18, key) ||
            !ReadValue(guest, node + 0x1c, mask)) {
            break;
        }
        char req[40];
        std::snprintf(req, sizeof(req), " req %08x:%08x", key, mask);
        line += req;
        ++listed;
        if (right != 0) {
            todo.push_back(right);
        }
        if (left != 0) {
            todo.push_back(left);
        }
    }
    Say(line);
}

void Director::DrawAt(Slot& slot, Guest& guest, const Target& target, std::uint64_t now_ms) {
    const std::string who = "P" + std::to_string(slot.number);
    const bool held = target.show == Show::hold;
    // design-sync-smoothness-0152 P5: every slot drawn here is posed by us (a puppet, a donor), so it takes the slide.
    const Vec3 slid = SlidPlace(target);
    const std::optional<Vec3> velocity = SlidVelocity(target);
    Vec3 at{};
    std::optional<Vec3> read;
    // Row 312 round 8 (CoopLiftPlayer::LiftKeyed): only the slot drawing a player's liftable copy keeps that
    // player's place record and is held; the fairy's Director (its Navi as slot n) and a real Player never are.
    const bool lift_keyed = CoopLiftPlayer::LiftKeyed(slot.number, slot.native, slot.actor_name);
    if (g_watch_places.load(std::memory_order_relaxed) && lift_keyed) {
        // Native puppets phase 3: where the game had the copy before this write; left to the game while our
        // Link holds it (SetGameHolds): no place, turn or setter call of ours then.
        Vec3 game{};
        std::optional<Vec3> game_read;
        std::optional<Vec3> game_facing;  // lift-view-0131: the held copy's facing goes out in its LIFT_PLACE hold
        if (!slot.meter_skip && ReadValue(guest, slot.actor + addr::kActorPosition, game)) {
            game_read = game;
            std::array<float, 9> rows{};
            if (ReadValue(guest, slot.actor + addr::kActorRotation, rows)) {
                game_facing = CoopLiftPlayer::FlatFacingOfRows(rows);
            }
        }
        // Row 312 (lift-child-312): keyed by the player (PlayerOf): a young player shown by their look donor
        // (kDonorBase + n: a crawl, a downed player, a native Link parked near our Link) is player n's copy to the
        // lifter (its young check, LIFT_ASK's number, SetGameHolds). Before, the donor's place went in as 0x40 + n:
        // no player of that number, never young, never asked.
        const bool holds = g_game_holds.load(std::memory_order_relaxed) == PlayerOf(slot.number);
        std::optional<Vec3> drawn_before;
        {
            std::lock_guard lock(g_places_mutex);
            KeptPlace& k = g_places[PlayerOf(slot.number)];
            if (k.drawn_known) drawn_before = k.drawn;
        }
        // Row 312 (coop_lift_player.h LiftYield): the game's own lift is left to the game from its first frame,
        // keyed on our Link's own action verbs (round 5: rc17o's standing press moved the copy across, not up, and
        // the lift is the sub slot's, so the main animation said 'Wait'). Only a copy the game can lift at all.
        bool yields = false;
        std::optional<CoopLiftPlayer::OurLift> our_lift;
        std::optional<CoopLiftPlayer::HeldBy> game_held;
        if (drawn_before) {
            std::optional<Vec3> ours;
            if (const auto body = OwnBody(guest)) ours = body->feet;
            our_lift = OwnLift(guest);
            // Round 6 (CoopLiftPlayer::NearestCopy): the other liftable copies where we drew them.
            bool nearest = true;
            if (ours) {
                std::vector<Vec3> others;
                {
                    std::lock_guard lock(g_places_mutex);
                    for (const auto& other : slots_) {
                        if (&other == &slot || PlayerOf(other.number) == PlayerOf(slot.number) ||
                            !CoopLiftPlayer::LiftKeyed(other.number, other.native, other.actor_name)) {
                            continue;
                        }
                        const auto it = g_places.find(PlayerOf(other.number));
                        // Drawn lately (as GamePlaces: 250 ms), so a copy gone from view does not count.
                        if (it != g_places.end() && it->second.drawn_known && now_ms >= it->second.at_ms &&
                            now_ms - it->second.at_ms <= 250) {
                            others.push_back(it->second.drawn);
                        }
                    }
                }
                nearest = CoopLiftPlayer::NearestCopy(*drawn_before, others, *ours);
            }
            // Round 7: the game's own word: does our Link's Lifter hold THIS copy (its actor id)?
            std::uint32_t copy_id = CoopLiftPlayer::held::kNoId;
            if (own_held_ && ReadValue(guest, slot.actor + CoopLiftPlayer::held::kActorId, copy_id)) {
                game_held = CoopLiftPlayer::HeldOf(*own_held_, copy_id);
            }
            // interactions-smooth P3: a lift its player's game is KNOWN to refuse is never left to the game (no rise).
            const auto known_no = LiftKnownNo(PlayerOf(slot.number));
            yields = slot.lift_yield.Frame(game_read, *drawn_before, ours, our_lift, own_lift_before_,
                                           OurLinkLiftsNow(now_ms), holds, nearest, game_held,
                                           known_no != coop::protocol::LiftRefusal::none);
            const auto said = slot.lift_yield.KnownNo() ? known_no : coop::protocol::LiftRefusal::none;
            if (said != slot.lift_known_no_said) {
                slot.lift_known_no_said = said;
                if (said != coop::protocol::LiftRefusal::none) {
                    Say(who + " lift: our Link's lift would take it, but its game is known to refuse (" +
                        CoopLiftPlayer::KnownRefusalText(said) + "): not left to the game, placed again (no rise, no ask)");
                }
            }
            if (game_held && *game_held != slot.lift_held_said) {
                // Row 400: our Lifter let go of this copy (its drop or throw, asked or not): the copy's AS follows
                // its player's commands again (UnderPose following), from its command now, not the game's carry clip.
                if (slot.lift_held_said == CoopLiftPlayer::HeldBy::this_copy) {
                    slot.carry_follow = true;
                    slot.anim_name.clear();
                    Say(who + " lift: our Link's Lifter let go of this copy: its AS follows its player again");
                    // carry-smooth-0121 (a): a THROW (our Link's main verb said Throw on this frame or within
                    // kThrowLeftUs before it): the game's own throw flies the copy; left to it until it lands and is
                    // handed back to its player's samples (show-delay late, still in our hands now): ReleaseLeft.
                    const std::uint64_t steady = SteadyMs();
                    if (own_throw_ms_ != 0 && steady - std::min(steady, own_throw_ms_) <=
                                                  CoopLiftPlayer::kThrowLeftUs / 1000) {
                        slot.release_left.Start(game_read, now_ms);
                        if (slot.release_left.Active()) {
                            Say(who + " lift: thrown by our Link: left to the game's own throw until it lands");
                        }
                    }
                }
                slot.lift_held_said = *game_held;
                if (*game_held != CoopLiftPlayer::HeldBy::nothing) {
                    Say(who + " lift: our Link's Lifter holds " +
                        (*game_held == CoopLiftPlayer::HeldBy::this_copy ? std::string("this copy")
                                                                          : std::string("another thing")));
                }
            }
            // fix-carry-npc-horizontal-0144 (CoopLiftPlayer::held_probe): while our Lifter holds this copy, whether its
            // body's matrix is tipped (the game's lift or a write of ours) or only its pose (its AS, its AS variables).
            if (game_held) {
                namespace hp = CoopLiftPlayer::held_probe;
                const bool held_now = *game_held == CoopLiftPlayer::HeldBy::this_copy;
                std::optional<float> tilt;
                std::string slot0;
                if (held_now) {
                    std::array<float, 9> rows{};
                    if (ReadValue(guest, slot.actor + addr::kActorRotation, rows)) tilt = hp::TiltOfRows(rows);
                    slot0 = Playing(guest, Controller(guest, slot.actor)).value_or("(not read)");
                }
                const auto say = slot.held_probe.Frame(held_now, tilt, slot0, now_ms);
                if (say == hp::Watch::Say::end) {
                    Say(who + " lift probe: " + slot.actor_name + " no longer held");
                } else if (say != hp::Watch::Say::nothing) {
                    const bool character = IsCharacterActor(slot.actor_name);
                    const std::string deg = tilt ? std::to_string(static_cast<int>(*tilt + 0.5f)) + " deg" : "?";
                    std::string vars = " none sampled";
                    if (target.as_vars) {
                        vars.clear();
                        if (target.as_vars->move) {
                            vars += " InAir " + std::to_string(target.as_vars->move->bits & 1u) + " InWater " +
                                    std::to_string((target.as_vars->move->bits >> 1) & 1u);
                        }
                        if (target.as_vars->ints) {
                            vars += " LiftableType " + std::to_string((*target.as_vars->ints)[1]);
                        }
                    }
                    Say(who + " lift probe" + (say == hp::Watch::Say::start ? "" : " (changed)") + ": held " +
                        slot.actor_name + (character ? " (a Character Select character's copy)" : " (a Link copy)") +
                        ": body tilt " + deg + ", " + hp::TiltWord(tilt) + "; its AS slot 0 '" + slot0 +
                        "', its player's command '" + (target.anim ? target.anim->name : std::string()) +
                        "'; its player's AS variables" + vars +
                        (character ? " (not written on this copy while carried: round 2)" : " (not written on a Link copy)"));
                }
            }
        }
        {
            // The game's place and whether it is left to the game go out together (the glue reads both at once).
            std::lock_guard lock(g_places_mutex);
            KeptPlace& k = g_places[PlayerOf(slot.number)];
            k.game = game_read;
            k.facing = game_facing;
            k.at_ms = now_ms;
            k.left = holds || yields;
            k.held.reset();
            if (game_held) k.held = *game_held == CoopLiftPlayer::HeldBy::this_copy;
        }
        if (yields != slot.lift_yield_said) {
            slot.lift_yield_said = yields;
            if (yields) {
                const float moved = CoopLiftPlayer::Distance(*game_read, *drawn_before);
                const float rise = (*game_read)[1] - (*drawn_before)[1];
                Say(who + " lift: the game moved it " + std::to_string(moved).substr(0, 4) + " m (" +
                    std::to_string(rise).substr(0, 5) + " m up) beside our Link, " +
                    (our_lift ? std::string(CoopLiftPlayer::LiftText(*our_lift)) : std::string("verbs not read")) +
                    ": left to the game for our lift");
            } else if (!holds) {
                Say(who + " lift: our Link's lift over, or not asked for: placed again (" +
                    (our_lift ? std::string(CoopLiftPlayer::LiftText(*our_lift)) : std::string("verbs not read")) +
                    ")");
            }
        }
        // lift-model: not kept by the lift, but our Link's Lifter still holds it (a refused or freed lift,
        // LiftYield's cap): the game lets go by its own drop first; the copy is placed once it did.
        const bool letting_go = LetGoFirst(slot, guest, holds || yields, "placed again");
        // carry-smooth-0121 (a): a copy our Link threw stays the game's (its own throw) until handed back.
        bool thrown = false;
        if (slot.release_left.Active()) {
            if (holds || yields) {
                slot.release_left.Reset();  // taken again (a new lift): the lift's own rules
            } else {
                thrown = slot.release_left.Frame(game_read, target.position, target.velocity, now_ms);
                if (!thrown) {
                    const float off = game_read ? CoopLiftPlayer::Distance(*game_read, target.position) : -1.0f;
                    const auto why = slot.release_left.Ended();
                    char buf[192];
                    if (game_read && CoopLiftPlayer::ReleaseEases(why)) {
                        // interactions-smooth P1: eased from the game's place to the samples (no sit, no jump).
                        slot.smooth.EaseFrom(*game_read, CoopLiftPlayer::kHandEaseMs);
                        std::snprintf(buf, sizeof(buf),
                                      " lift: thrown copy eased %.2f m to its samples (%s; flown %.2f m)", off,
                                      CoopLiftPlayer::ReleaseLeftText(why), slot.release_left.Flown());
                    } else {
                        std::snprintf(buf, sizeof(buf),
                                      " lift: our thrown copy handed back to its samples (%s; flown %.2f m, %.2f m "
                                      "from its samples)",
                                      CoopLiftPlayer::ReleaseLeftText(why), slot.release_left.Flown(), off);
                    }
                    Say(who + buf);
                }
            }
        }
        // design-form-grab step 2b: a copy riding (or about to ride) a form's seat is the game's: no place of ours.
        // design-epona-native-seat-0144 P3: a copy seated on its horse (mounting, riding, getting off) is the game's
        // ride's: the seat carries it, no place of ours.
        const bool left = holds || yields || letting_go || ThirdHeld(slot) || thrown ||  // (step 2: a carrier's Lifter)
                          slot.grab_ride.Bound() || slot.horse_ride.Bound();
        if (left) {
            slot.meter.Reset();
            slot.follow.Reset();
            slot.raw_follow.Reset();
            slot.turner.Reset();
            // Row 402 (owner rc7: "the puppet spawns back where I originally picked them up and then slides fast
            // across the ground to where I dropped them"): the smoother kept the place it last drew (the pick-up
            // spot) through the whole carry, so the first frame after the let-go eased from there to the drop. It
            // is drawn where the game has it now (in the hands, then where it let go), so the ease starts there.
            if (game_read) slot.smooth.Set(*game_read);
            // Row 430: the name tag follows the body: in the hands, or flying, where the game has it now.
            if (game_read) NoteShown(this, slot.number, *game_read, now_ms);
            // The game moves the body with our Link's hands: nothing is owed, and when he lets go the copy
            // is warped to their place (the way it went in his hands is not "the game had it ... from ours").
            slot.body_move = false;
            slot.body_last.reset();
            slot.body_rotation.reset();
            slot.body_drive.Reset();
            return;
        }
    }
    if (slot.meter_skip) {
        slot.meter_skip = false;  // still the parked spot: start again from the next frame
        slot.meter.Reset();
        slot.steps.Break();
        slot.stillness.Break();
    } else if (ReadValue(guest, slot.actor + addr::kActorPosition, at)) {
        read = at;
        if (const auto snap = slot.meter.Step(at)) {
            Say(who + " snap " + std::to_string(*snap).substr(0, 5) + " m (" +
                (*snap >= CoopSnap::kWarpM ? std::string("warp") : ShowText(target.show)) + ")");
        }
        slot.smooth.Spawned(at, slid);  // a new puppet: eased from where the game made it (no spawn pop)
    }
    // jitter-b (coop_follow.h): their place taken to this game frame and followed in even
    // steps. Held (their cutscene) it is drawn where the samples say, as before.
    Vec3 place = slid;
    Vec3 raw = slid;
    // jitter-2: at the even frame time (coop_follow.h Cadence), so each frame's step is even.
    const double even_ms = cadence_.At(now_ms);
    if (velocity && !held) {
        place = slot.follow.Step(slid, *velocity, input_.made_ms, even_ms);
        raw = slot.raw_follow.Step(slid, *velocity, input_.made_ms, static_cast<double>(now_ms));
    } else {
        slot.follow.Reset();
        slot.raw_follow.Reset();
    }
    // N5 (coop_platform_carry.h): standing on one of our lifts, the place is carried by what that lift moved
    // over their show delay (the place is that late; our lift is where theirs is now).
    if (!held) {
        const auto carried =
            CoopPlatformCarry::TheStore().Carried(place, CoopShowDelay::Us(slot.number) / 1000, now_ms);
        if (carried.has_value() != slot.lift_carried) {
            slot.lift_carried = carried.has_value();
            if (carried) {
                char buf[120];
                std::snprintf(buf, sizeof(buf), " lift carry: on our lift, carried %.3f m (show delay %llu ms)",
                              CoopPuppetBody::Length(CoopPuppetBody::Sub(*carried, place)),
                              static_cast<unsigned long long>(CoopShowDelay::Us(slot.number) / 1000));
                Say(who + buf);
            } else {
                Say(who + " lift carry: off our lift");
            }
        }
        if (carried) {
            place = *carried;
        }
    }
    // jitter-3: the rotation followed the same way (coop_follow.h Turner).
    Mat3 rotation = target.rotation;
    std::optional<CoopFollow::Quat> turned;  // idle-twitch: for the still meter
    if (target.turn && !held) {
        turned = slot.turner.Step(*target.turn, input_.made_ms, even_ms);
        rotation = QuatToMatrix(*turned);
    } else {
        slot.turner.Reset();
    }
    float jump = 0.0f;
    const Vec3 drawn = slot.smooth.Step(place, now_ms, !held, &jump);
    if (jump > 0.0f && slot.smooth.FromSpawn()) {
        // Held (their cutscene) the smoother does not ease: the step is drawn at once then.
        Say(who + (held ? " drawn at once from where it was made, " : " eased from where it was made, ") +
            std::to_string(jump).substr(0, 5) + " m");
    } else if (jump > 0.0f) {
        Say(who + " target jump " + std::to_string(jump).substr(0, 5) + " m (" + ShowText(target.show) +
            (jump >= CoopSnap::kWarpM ? ", warp" : held ? ", at once" : ", eased") + ")");
    }
    if (jump > 0.0f) {
        slot.steps.Break();
        slot.raw_steps.Break();
        slot.stillness.Break();
    }
    // idle-twitch's proof line: while they stand still, how much the puppet still moves ('drawn')
    // and how much the place handed in does ('handed in': their sender's and presence's noise).
    const bool still = velocity && !held &&
                       std::hypot((*velocity)[0], (*velocity)[1], (*velocity)[2]) < CoopFollow::kIdleSpeed;
    if (const auto r = slot.stillness.Step(still, slid, target.turn, drawn, turned, now_ms)) {
        constexpr float kDeg = 57.29578f;
        char buf[200];
        std::snprintf(buf, sizeof(buf),
                      " still: %d frames (%d held), drawn max step %.1f mm (%.1f mm/s), max turn %.2f deg; "
                      "handed in max step %.1f mm (%.1f mm/s), max turn %.2f deg",
                      r->frames, r->held, r->drawn_step * 1000.0f, r->drawn_path * 1000.0f, r->drawn_turn * kDeg,
                      r->in_step * 1000.0f, r->in_path * 1000.0f, r->in_turn * kDeg);
        Say(who + buf);
    }
    const auto before = slot.raw_steps.Step(std::nullopt, raw, now_ms);
    if (const auto r = slot.steps.Step(read, drawn, now_ms)) {
        // jitter-2's proof line: 'uneven' near 0 is even steps; 'game moved' is what the game
        // itself moved it between our writes (a second writer).
        char raw_text[16] = "n/a";  // the raw-time steps did not report this frame
        if (before) {
            std::snprintf(raw_text, sizeof(raw_text), "%.2f", before->uneven);
        }
        char buf[220];
        std::snprintf(buf, sizeof(buf),
                      " steps: %d frames (%d moving), mean %.3f m, uneven %.2f (worst %.2f; raw frame time "
                      "%s), frame %.1f ms, game moved %.3f m (max %.3f)",
                      r->frames, r->moving, r->mean_step, r->uneven, r->uneven_max, raw_text,
                      cadence_.PeriodMs(), r->game_moved, r->game_moved_max);
        Say(who + buf);
    }
    if (slot.body) {
        // Native puppets phase 1 (coop_puppet_body.h): the copy has a body. At rest nothing is written, so
        // the body stays a still thing our Link can lean and stand on; a move goes through the game's own
        // setter (Director::Move, asked for by body_move), never a bare write the physics undoes.
        if (slot.body_parked) {
            // carry-body-0121-2: back from a park: the next kBodySettleFrames frames each owe the setter on its
            // place, so the last teleport the game takes is this one, never the park's (rc3 A 10452-10818).
            slot.body_settle = kBodySettleFrames;
        }
        slot.body_parked.reset();
        if (!slot.body_said) {
            slot.body_said = true;
            Say(who + " body: " + slot.actor_name +
                (slot.vtable == input_.main_base + addr::kActorVtable
                     ? std::string(" has a body; it is moved through the game's setter")
                     : " has a body but is not the actor class the setter is known for (vtable " +
                           Hex(slot.vtable) + "): its body is NOT moved"));
        }
        CoopPuppetBody::Input in;
        in.body = read;
        // fix-owner-dodongo-entry-pillar-0152 (coop_platform_carry.h Solids): never inside our motor lift.
        const bool adult = CoopPuppetBody::AdultName(slot.actor_name);
        const auto kept_out = CoopPlatformCarry::TheSolids().KeepOut(CoopPuppetBody::LinkBody(drawn, adult), now_ms);
        const Vec3 body_at = kept_out.place;
        if (kept_out.how != slot.lift_kept_out && now_ms >= slot.lift_kept_out_ms + 1000) {
            slot.lift_kept_out = kept_out.how;
            slot.lift_kept_out_ms = now_ms;
            if (kept_out.how == CoopPlatformCarry::Out::no) {
                Say(who + " lift body: out of our lift, on their place again");
            } else {
                char buf[200];
                std::snprintf(buf, sizeof(buf), " lift body: their place is inside our %.*s: body kept %s, %.2f m off it",
                              static_cast<int>(kept_out.lift.size()), kept_out.lift.data(),
                              kept_out.how == CoopPlatformCarry::Out::top ? "on top" : "beside it",
                              CoopPuppetBody::Length(CoopPuppetBody::Sub(body_at, drawn)));
                Say(who + buf);
            }
        }
        // Never inside the Link this game simulates: the place gives way to him before the rule sees it
        // (the setter is a teleport, and a body teleported into his would trap or throw him).
        in.place = body_at;
        bool gave_way = false;  // sync-lag-0131-2: the body only; the picture stays on their place
        if (const auto ours = OwnBody(guest)) {
            float moved = 0.0f;
            // Row 384/399: the copy of the player carrying our Link (ShowLifts: from the lift's yes to his own
            // landing, held or thrown) is never his floor: its body steps aside (CoopPuppetBody::FloorOk).
            const auto body = CoopPuppetBody::LinkBody(body_at, adult);
            in.place = CoopPuppetBody::Yield(
                body, *ours, &moved,
                CoopPuppetBody::FloorOk(g_our_carrier.load(std::memory_order_relaxed), PlayerOf(slot.number)));
            if (in.place[1] < body_at[1] &&
                CoopPlatformCarry::TheSolids().KeepOut(CoopPuppetBody::LinkBody(in.place, adult), now_ms).how !=
                    CoopPlatformCarry::Out::no) {
                in.place = CoopPuppetBody::Yield(body, *ours, &moved, false);  // down is our lift: sideways instead
            }
            if (moved > 0.0f) {
                ++slot.body_yield;
                gave_way = true;
            }
        }
        if (velocity && !held) {
            in.velocity = *velocity;
        }
        in.dt = static_cast<float>(cadence_.PeriodMs() / 1000.0);
        in.jump = jump > 0.0f || !slot.body_last;
        if (slot.body_rotation) {
            for (std::size_t i = 0; i < rotation.size(); ++i) {
                in.turned = std::max(in.turned, std::fabs(rotation[i] - (*slot.body_rotation)[i]));
            }
        } else {
            in.turned = 1.0f;
        }
        // No speed is handed to the body yet (which field of the character controller takes one is not
        // known: docs/native-puppets.md, probe B2), so every move is the setter's.
        in.speed_channel = false;
        if (read && slot.body_last) {
            slot.body_moved_max =
                std::max(slot.body_moved_max, CoopPuppetBody::Length(CoopPuppetBody::Sub(*read, *slot.body_last)));
        }
        const CoopPuppetBody::Command cmd = slot.body_drive.Step(in);
        if (cmd.kind == CoopPuppetBody::Kind::rest) {
            ++slot.body_rest;
        } else {
            ++slot.body_warp;
            slot.body_last = cmd.place;
            slot.body_rotation = rotation;
            slot.body_move = true;
        }
        if (slot.body_settle > 0) {
            --slot.body_settle;
            slot.body_move = true;  // the place written last (a warp this frame or before): asked again
        }
        // sync-lag-0131-2 (row 380): the picture is their synced place EVERY frame, written here in the frame hook as
        // 0.12.0 wrote its body-less copy (the actors of this frame have run, its draw has not: drawn this frame). rc1
        // wrote only on frames the body was moved, and wrote the give-way place: at rest, while the game's queue
        // held our teleport and near our Link the copy was drawn where the physics or the give-way had it.
        // The setter takes its place from this transform, so on a frame it is owed the body's place (the give-way
        // one) is written for it and the synced place written back right after the call (Finish, Pending::move).
        if (slot.body_move && slot.body_last) {
            Pose(slot, guest, *slot.body_last, slot.body_rotation ? &*slot.body_rotation : &rotation, now_ms);
            slot.body_shown_at = drawn;
            slot.body_shown_rotation = rotation;
            if (*slot.body_last == drawn) slot.body_shown_at.reset();  // (nothing to write back)
        } else {
            // (giving way: the picture only, +0x31c/+0x328; the request fields would hand the body their place,
            // inside our Link)
            Pose(slot, guest, drawn, &rotation, now_ms, !gave_way);
            slot.body_shown_at.reset();
        }
        if (slot.body_rest + slot.body_warp >= 300) {
            // 'waited': frames the setter could not be called (the frame's call budget, kMaxCallsPerFrame,
            // went to other copies): the picture is right, the body is a frame behind.
            const std::uint32_t waited = slot.body_warp > slot.body_set ? slot.body_warp - slot.body_set : 0;
            char buf[240];
            std::snprintf(buf, sizeof(buf),
                          " body: %u frames at rest, %u moved (%u setter calls made, %u waited a frame for one), "
                          "%u gave way to our Link (drawn on their place: %u written back after the setter); the "
                          "game had it up to %.3f m from our place",
                          slot.body_rest, slot.body_warp, slot.body_set, waited, slot.body_yield,
                          slot.body_shown_back, slot.body_moved_max);
            Say(who + buf);
            // Row 403: of those setter calls, the steps whose cloth reset was undone (the cap keeps its swing)
            // and the ones the game reset (first call, a warp of over CoopCloth::kKeepMoveM).
            Say(who + " body: cloth kept its motion on " + std::to_string(slot.cloth_kept) + " setter calls, reset on " +
                std::to_string(slot.cloth_reset));
            slot.cloth_kept = slot.cloth_reset = 0;
            BodyProbe(guest, slot.actor, who);
            if (const std::uint64_t player = CoopPose::FindPlayer(guest, input_.main_base)) {
                BodyProbe(guest, player, who + " our own Link's");  // B2: his speed field, against the copy's
            }
            slot.body_rest = slot.body_warp = slot.body_set = slot.body_yield = slot.body_shown_back = 0;
            slot.body_moved_max = 0.0f;
        }
    } else {
        Pose(slot, guest, drawn, &rotation, now_ms);
    }
    NoteShown(this, slot.number, drawn, now_ms);  // row 430: the name tag's place (ShownPlace)
    if (g_watch_places.load(std::memory_order_relaxed) && lift_keyed) {
        std::lock_guard lock(g_places_mutex);
        KeptPlace& k = g_places[PlayerOf(slot.number)];
        k.drawn = drawn;
        k.drawn_known = true;
    }
}

// The puppet's pose: +0x31c/+0x328 and the engine's pending transform
// (+0x358/+0x364), which the actor's calc applies over +0x31c. With the
// debug anim log, once a second, what the game left there since the last
// write, so a writer that undoes ours shows up.
void Director::Tint(Slot& slot, Guest& guest, std::uint32_t color) {
    const auto result = CoopColors::Apply(guest, slot.actor, CoopColors::TintOf(color, tint_));
    if (result == CoopColors::Applied::no_model) {
        return;  // not made yet; asked again next frame
    }
    if (slot.tint_actor != slot.actor || slot.tint_color != color) {
        slot.tint_actor = slot.actor;
        slot.tint_color = color;
        char strength[16];
        std::snprintf(strength, sizeof(strength), "%.2f", tint_);
        Say("P" + std::to_string(slot.number) + " colour " + CoopColors::Text(color) +
            " (strength " + strength + ") on model " +
            Hex(CoopColors::ModelOf(guest, slot.actor)) + " of " + Hex(slot.actor));
    }
}

void Director::Pose(Slot& slot, Guest& guest, const Vec3& position, const Mat3* rotation,
                    std::uint64_t now_ms, bool request) {
    if (anim_ && now_ms - slot.pose_log_ms >= 1000) {
        slot.pose_log_ms = now_ms;
        Vec3 at{};
        Vec3 asked{};
        ReadValue(guest, slot.actor + addr::kActorPosition, at);
        ReadValue(guest, slot.actor + addr::kActorPositionRequest, asked);
        Say("P" + std::to_string(slot.number) + " pose: at " + VecText(at) + ", request " +
            VecText(asked) + ", now to " + VecText(position));
    }
    WriteValue(guest, slot.actor + addr::kActorPosition, position);
    if (request) WriteValue(guest, slot.actor + addr::kActorPositionRequest, position);
    if (rotation != nullptr) {
        WriteValue(guest, slot.actor + addr::kActorRotation, *rotation);
        if (request) WriteValue(guest, slot.actor + addr::kActorRotationRequest, *rotation);
    }
}

// The slot's taken actor becomes a stray: no longer the puppet, deleted until gone.
// Only while it is still that actor (Resolve: the vtable it was taken with) and not
// being deleted already (state 7-11): a freed or reused address is only let go.
std::optional<Call> Director::LateStep(Slot& slot, Guest& guest) {
    for (std::size_t i = 0; i < slot.late.size(); ++i) {
        Slot::Late& l = slot.late[i];
        if (input_.scene.empty()) {
            continue;  // no scene read this frame (a load or a teleport): wait and see
        }
        if (input_.scene != l.scene) {
            // A load or another scene: the game's load ends its requests and actors (as a puppet's); a freed
            // request's memory is never read as one again.
            WriteValue(guest, l.handle, std::uint64_t{0});
            Say("P" + std::to_string(slot.number) + ": late request " + Hex(l.request) + " (" + l.name +
                ") forgotten: the scene changed");
            slot.late.erase(slot.late.begin() + static_cast<std::ptrdiff_t>(i));
            return std::nullopt;
        }
        std::uint64_t request = 0;
        if (!ReadValue(guest, l.handle, request) || request == 0) {
            continue;  // nothing queued (yet): watched on
        }
        l.request = request;
        std::uint32_t word = 0;
        if (!ReadValue(guest, request, word)) continue;
        const std::uint32_t state = word & 0xffff;
        if (state == 5 || state == 6) {
            WriteValue(guest, l.handle, std::uint64_t{0});
            Say("P" + std::to_string(slot.number) + ": late request " + Hex(request) + " failed (state " +
                std::to_string(state) + "): forgotten");
            slot.late.erase(slot.late.begin() + static_cast<std::ptrdiff_t>(i));
            return std::nullopt;
        }
        if (state != addr::kRequestReady && state != addr::kRequestDrop) continue;
        Call c;
        c.x[0] = request;
        if (state == addr::kRequestReady) {
            c.function = input_.main_base + addr::kTakeCreated;
            c.x[1] = 1;
            pending_ = Pending::late_take;
        } else {
            c.function = input_.main_base + addr::kDropCreate;
            pending_ = Pending::late_drop;
        }
        late_index_ = i;
        return c;
    }
    return std::nullopt;
}

// A late create's actor (Slot::Late) is this slot's copy when the slot has none taken and it is still the actor wanted
// here; the slot's own newer create, if any, is then the late one (deleted if it lands). Else it is a stray.
void Director::LateTaken(Slot& slot, Guest& guest, const Slot::Late& late, std::uint64_t actor,
                         std::uint64_t now_ms) {
    std::uint64_t vtable = 0;
    if (!ReadValue(guest, actor, vtable)) return;
    const Target* t = Wanted(slot.number);
    const bool free = slot.taken == 0 && (slot.phase == Phase::idle || slot.phase == Phase::creating);
    if (free && t != nullptr && t->actor == late.name && input_.scene == late.scene) {
        if (slot.phase == Phase::creating && slot.handle != 0) {
            WatchLate(slot, now_ms);
            Say("P" + std::to_string(slot.number) + ": its newer request in handle slot " + Hex(slot.handle) +
                " is the late one now (deleted if it lands)");
        }
        slot.handle = 0;
        slot.request = 0;
        slot.take = slot.drop = false;
        slot.actor_name = late.name;
        slot.scene = late.scene;
        TookActor(slot, actor, vtable);   // (the same take as one in time: rc9 review nit, the lift/carry marks)
        slot.phase = Phase::creating;  // the next frame sees it present: live
        slot.since_ms = now_ms;
        slot.since_frame = frames_;
        slot.made_wait_said = false;
        Say("P" + std::to_string(slot.number) + ": late actor " + Hex(actor) + " kept as its copy");
        return;
    }
    for (const auto& s : slot.strays) {
        if (s.actor == actor) return;
    }
    slot.strays.push_back({actor, vtable, late.name, now_ms, 0});
    Say("P" + std::to_string(slot.number) + ": late actor " + Hex(actor) + " (" + late.name +
        ") is a stray (not the copy wanted here now): deleted with the game's call until it is gone");
}

std::uint64_t Director::FailedCreate(Slot& slot) {
    slot.fails_in_row = std::min(slot.fails_in_row + 1, 1000);
    return kRetryMs << std::min(slot.fails_in_row - 1, kRetryDoublings);
}

void Director::EndBackOff(Slot& slot, std::uint64_t now_ms) {
    slot.fails_in_row = 0;
    slot.retry_ms = std::min(slot.retry_ms, now_ms + kRetryMs);
}

void Director::MemoryState() {
    const std::uint64_t free_mb = CoopBodyCount::CommitFree();
    if (free_mb != 0 && free_mb < CoopMemProbe::kLowMb) {
        memory_low_ = true;
    } else if (free_mb == 0 || free_mb >= CoopMemProbe::kRearmMb) {
        if (memory_hold_said_) {
            Say("creates go on: memory is free again (" + std::to_string(free_mb) + " MB)");
        }
        memory_low_ = memory_hold_said_ = false;
    }
}

bool Director::MemoryHold(const Slot& slot) {
    if (!memory_low_ || slot.fails_in_row < kMemoryHoldFails) {
        return false;
    }
    if (!memory_hold_said_) {
        memory_hold_said_ = true;
        Say("P" + std::to_string(slot.number) + " " + slot.actor_name + ": creates that keep failing wait: this PC is nearly "
            "out of memory (" + std::to_string(CoopBodyCount::CommitFree()) + " MB free); asked again when memory is "
            "free or the scene changes");
    }
    return true;
}

void Director::TookActor(Slot& slot, std::uint64_t actor, std::uint64_t vtable) {
    slot.taken = actor;
    slot.vtable = vtable;
    lift_taken_.insert(slot.actor_name);  // made once: a later drop is a load's, not the pack's
    carry_made_ = carry_made_ || IsCarryActor(slot.actor_name);
}

void Director::CreateEndedByLoad(Slot& slot, Guest& guest, std::uint64_t now_ms) {
    Say("P" + std::to_string(slot.number) + " " + slot.actor_name + ": asked in " + slot.scene +
        ", not made before the scene changed to " + input_.scene + " after " + std::to_string(now_ms - slot.since_ms) +
        " ms: the load ends its request; made again here at once (not a timeout)");
    if (slot.taken != 0) {
        Abandon(slot, guest, now_ms, "its scene changed while it was made");  // (only while still alive)
    } else if (slot.handle != 0) {
        if (slot.late.size() + 1 >= block::kHandleCount) {
            // Row 953: said as the timeout's own drop says it (it was silent): if it lands, it stays untracked.
            Say("P" + std::to_string(slot.number) + ": late request in handle slot " + Hex(slot.late.front().handle) +
                " no longer watched (" + std::to_string(block::kHandleCount) + " handle slots)");
            LateUnwatched(slot.late.front());
            slot.late.erase(slot.late.begin());
        }
        WatchLate(slot, now_ms);
    }
    slot.handle = 0;
    slot.request = 0;
    slot.phase = Phase::idle;
    slot.retry_ms = now_ms;
    slot.take = slot.drop = false;  // never a take or drop on the old scene's request
}

std::size_t Director::NativeBodies() const {
    std::size_t n = 0;
    for (const Slot& s : slots_) {
        const bool own = s.native && (s.phase == Phase::creating || s.phase == Phase::live || s.phase == Phase::deleting);
        if (own) ++n;
        for (const auto& stray : s.strays) {
            if (CoopNativePlayer::IsPlayerActor(stray.name)) ++n;
        }
        // A timed-out create the game may still make (Slot::Late) lands as this slot's body (adopted) or is deleted at
        // once: one at most per slot, and none beside a body of its own (a game that never makes it never frees it).
        if (!own && std::any_of(s.late.begin(), s.late.end(),
                                [](const Slot::Late& l) { return CoopNativePlayer::IsPlayerActor(l.name); })) {
            ++n;
        }
    }
    return n;
}

void Director::Abandon(Slot& slot, Guest& guest, std::uint64_t now_ms, const char* why) {
    const std::uint64_t actor = slot.taken;
    if (actor == 0 || slot.vtable == 0) {
        return;
    }
    std::uint32_t state = 0;
    const bool alive = Resolve(slot, guest) == actor &&
                       ReadValue(guest, actor + addr::kActorState, state) && !Gone(state);
    slot.taken = 0;
    slot.actor = 0;
    CoopNativeGuard::Clear(slot.number);  // native-veto: the slot has no actor from here (freed or a stray)
    if (!alive) {
        return;
    }
    // Row 11 (B #188 nit): our own Link is never a stray, whatever its class or name (a freed copy's address reused).
    if (actor == CoopPose::FindPlayer(guest, input_.main_base)) {
        Say("P" + std::to_string(slot.number) + ": actor " + Hex(actor) + " is our own Link: not a stray, left alone");
        return;
    }
    for (const auto& s : slot.strays) {
        if (s.actor == actor) {
            return;
        }
    }
    slot.strays.push_back({actor, slot.vtable, slot.actor_name, now_ms, 0});
    Say("P" + std::to_string(slot.number) + ": actor " + Hex(actor) + " (" + slot.actor_name +
        ") is a stray (" + why + "): deleted with the game's call until it is gone");
}

// Why the stray must not be called on any more; empty while it may be deleted.
std::string Director::StrayCheck(const Slot::Stray& s, Guest& guest) const {
    std::uint64_t vtable = 0;
    std::uint32_t state = 0;
    if (!ReadValue(guest, s.actor, vtable) || vtable != s.vtable) {
        return "freed or reused";
    }
    // Row 11 (B #188 nit): by pointer, not by class or name: our own Link is never deleted as a stray.
    if (s.actor == CoopPose::FindPlayer(guest, input_.main_base)) {
        return "our own Link now";
    }
    if (!ReadValue(guest, s.actor + addr::kActorState, state)) {
        return "not readable";
    }
    if (Gone(state)) {
        return "state " + std::to_string(state);
    }
    if (!NameFits(guest, s.actor, s.name)) {
        return "another actor's name";
    }
    for (const auto& other : slots_) {
        if (other.taken == s.actor) {
            return "a puppet again";
        }
    }
    if (s.deletes >= kStrayMaxDeletes) {
        return "given up: the game kept it through " + std::to_string(s.deletes) + " delete calls";
    }
    return {};
}

void Director::KeepStrays(Slot& slot, Guest& guest) {
    // (given_up: their deletes are 0 again, so StrayCheck says only whether the actor is still that copy)
    std::erase_if(slot.given_up, [&](const Slot::Stray& s) {
        const std::string why = StrayCheck(s, guest);
        if (why.empty()) return false;
        Say("P" + std::to_string(slot.number) + ": given-up stray " + Hex(s.actor) + " is gone (" + why + ")");
        return true;
    });
    std::erase_if(slot.strays, [&](const Slot::Stray& s) {
        const std::string why = StrayCheck(s, guest);
        if (why.empty()) {
            return false;
        }
        Say("P" + std::to_string(slot.number) + ": stray actor " + Hex(s.actor) + " let go (" + why +
            ", " + std::to_string(s.deletes) + " delete calls)");
        if (why.rfind("given up", 0) == 0) {
            CoopBodyCount::Add(CoopBodyCount::Field::leaked_strays);  // row 953: still alive, left in the game
            if (CoopNativePlayer::IsPlayerActor(s.name)) slot.given_up.push_back({s.actor, s.vtable, s.name, 0, 0, scene_});
        }
        return true;
    });
}

// At most one stray delete a frame over all slots, each one checked right before
// its call (another slot may have taken the address since the frame began).
std::optional<Call> Director::DeleteStray(Slot& slot, Guest& guest, std::uint64_t now_ms) {
    if (stray_frame_ == frames_) {
        return std::nullopt;
    }
    for (auto& s : slot.strays) {
        if (now_ms < s.next_ms || !StrayCheck(s, guest).empty()) {
            continue;  // not due, or let go next frame
        }
        s.next_ms = now_ms + kStrayDeleteMs;
        ++s.deletes;
        stray_actor_ = s.actor;
        stray_frame_ = frames_;
        Call c;
        c.function = input_.main_base + addr::kRequestDelete;
        c.x[0] = s.actor;
        c.x[1] = 0;
        pending_ = Pending::stray;
        return c;
    }
    return std::nullopt;
}

// The actor taken from the request, while its vtable is the one it had then
// (an actor the engine freed and reused is not written to).
std::uint64_t Director::Resolve(Slot& slot, Guest& guest) {
    std::uint64_t vtable = 0;
    if (slot.taken == 0 || !ReadValue(guest, slot.taken, vtable) || vtable != slot.vtable) {
        return 0;
    }
    return slot.taken;
}

// While creating, before the actor is taken: what the request says.
void Director::Poll(Slot& slot, Guest& guest, std::uint64_t now_ms) {
    std::uint64_t request = 0;
    std::uint32_t word = 0;
    if (slot.taken != 0 || slot.take || slot.drop || slot.handle == 0 ||
        !ReadValue(guest, slot.handle, request) || request == 0 ||
        !ReadValue(guest, request, word)) {
        return;
    }
    const std::uint32_t state = word & 0xffff;
    slot.request = request;
    if (state == addr::kRequestReady) {
        slot.take = true;
        if (slot.native) {
            CoopFreezeWatch::The().Note(slot.number, slot.actor_name, 0, CoopFreezeWatch::Step::ready, now_ms);
        }
    } else if (state == addr::kRequestDrop) {
        slot.drop = true;
    } else if (state == 5 || state == 6) {
        const std::uint64_t wait_ms = FailedCreate(slot);
        Say("P" + std::to_string(slot.number) + " " + slot.actor_name + ": request " +
            Hex(request) + " failed (state " + std::to_string(state) + "); trying again in " +
            std::to_string(wait_ms / 1000) + " s");
        WriteValue(guest, slot.handle, std::uint64_t{0});
        slot.phase = Phase::idle;
        slot.retry_ms = now_ms + wait_ms;
    }
}

void Director::Status(Guest& guest, std::uint64_t now_ms) {
    if (!verbose_) {
        return;
    }
    if (status_ms_ == 0) {
        status_ms_ = now_ms;
        frames_at_status_ = frames_;
        return;
    }
    if (now_ms - status_ms_ < 1000) {
        return;
    }
    const double seconds = double(now_ms - status_ms_) / 1000.0;
    char buf[96];
    std::snprintf(buf, sizeof(buf), "%.1f cave frames/s, scene '%s', %zu wanted",
                  double(frames_ - frames_at_status_) / seconds, input_.scene.c_str(),
                  input_.targets.size());
    Say(buf);
    status_ms_ = now_ms;
    frames_at_status_ = frames_;
    for (const auto& slot : slots_) {
        std::string line = "P" + std::to_string(slot.number) + " " + PhaseText(slot.phase);
        if (slot.actor != 0) {
            std::uint32_t state = 0;
            Vec3 at{};
            ReadValue(guest, slot.actor + addr::kActorState, state);
            ReadValue(guest, slot.actor + addr::kActorPosition, at);
            line += " actor " + Hex(slot.actor) + " state " + std::to_string(state) + " at " +
                    VecText(at);
        }
        if (!slot.anim_name.empty()) {
            const auto frame = slot.actor ? Frame(guest, Controller(guest, slot.actor))
                                          : std::nullopt;
            char buf[32];
            std::snprintf(buf, sizeof(buf), " frame %.1f", frame.value_or(-1.0f));
            line += " plays '" + slot.anim_name + "'" + buf;
        }
        if (const Target* t = Wanted(slot.number)) {
            line += ", wanted at " + VecText(t->position);
            line += t->show == Show::show ? " (show)" : t->show == Show::hold ? " (hold)" : " (hide)";
        }
        // While it is being made, what the handle holds, to see it fill in.
        if (std::uint64_t h = 0; slot.phase == Phase::creating && slot.handle != 0 &&
                                 ReadValue(guest, slot.handle, h) && h != 0) {
            std::array<std::uint64_t, 8> words{};
            guest.Read(h, words.data(), sizeof(words));
            line += "; handle holds " + Hex(h) + ":";
            for (auto w : words) {
                line += " " + Hex(w);
            }
        }
        Say(line);
    }
}

Gear GearOf(const coop::protocol::Equipment& e) {
    Gear gear{e.weapon, e.shield,     e.head,         e.armor, e.boots,   e.held,
              e.hand,   e.sub_weapon, e.third_weapon, e.tool,  e.sub_tool};
    // The Ocarina and its belt holder (issue 152): "Item_Ocarina_Fairy" and
    // "Item_Ocarina_Fairy_Holder" (or _Time); none while the player has none.
    if (e.ocarina && e.ocarina->starts_with("Item_Ocarina_")) {
        gear[kGearOcarinaHolder] = *e.ocarina + "_Holder";
        gear[kGearOcarina] = e.ocarina;
    }
    // What is really in the sword hand (a Deku stick) goes before the
    // equipped sword's name; an empty slot leaves the flag's name.
    if (e.weapon_slot && !e.weapon_slot->empty()) {
        gear[0] = e.weapon_slot;
    }
    // Only a mask is worn on the head (row 197): a 0.11.8 player still sends
    // the Lens of Truth's base `Armor_GlassTruth` from its flag, whose adult,
    // unposed glasses drew spikes and a ground streak on the puppet. Nothing
    // worn there, so a puppet that wears it takes it off.
    if (gear[kGearHead] && !gear[kGearHead]->empty() &&
        !coop::protocol::is_drawn_head(*gear[kGearHead])) {
        gear[kGearHead] = std::string{};
    }
    return gear;
}

namespace {
void FightPlanStarts();                                   // design-boss-target-all-0151 T1 (below)
void FightCandidateIs(std::uint8_t number, const Vec3& place, bool for_bosses);
void FightOutIs(std::uint8_t number, const char* why);
bool AimedPlayer(std::uint8_t number);                    // SetAimedPlayers (below)
struct FightTally {
    bool in = false;
    std::uint32_t kept = 0, near = 0, other = 0, live = 0;
};
std::array<FightTally, 32> g_fight_tally{};  // the plan's, per player: one 'fight keep' line per fight
std::array<std::atomic<std::uint32_t>, 32> g_fight_off_mm{};  // NoteFightKeepOff, max a 'fight keep' line
std::atomic<std::uint32_t> g_fight_not_put{0};  // bit n: kept by the plan, but the put parked it away (a throw, a horse)
}  // namespace

Input Planner::Plan(std::uint64_t main_base, const std::optional<std::string>& scene,
                    const std::optional<Vec3>& position, bool local_event,
                    const std::vector<Remote>& remotes, std::uint64_t now_ms,
                    const Gear& own_gear,
                    std::optional<std::uint8_t> own_drawn,
                    std::optional<std::uint32_t> own_color) {
    Input in;
    if (main_base == 0) {
        return in;
    }
    in.main_base = main_base;
    FightPlanStarts();  // design-boss-target-all-0151 T1: the last plan's candidates are handed out
    in.scene = scene.value_or("");
    in.local_event = local_event;
    if (in.scene != scene_) {
        scene_ = in.scene;
        scene_since_ms_ = now_ms;
        if (!in.scene.empty()) NativeLookSceneLoaded();   // (a donor or model that came too late: tried again)
        debug_spot_.reset();
    }
    {
        // design-nayru-puppet: a player who left: their held Link effects go (not given to the next of that number).
        std::uint32_t bits = 0;
        for (const auto& r : remotes) {
            if (r.number >= 1 && r.number < 32) bits |= 1u << r.number;
        }
        for (std::uint8_t n = 1; n < 32; ++n) {
            if ((remote_bits_ & ~bits) & (1u << n)) CoopLinkSound::ForgetPlayer(n);
        }
        remote_bits_ = bits;
        // U3 (N-U4's count): a player who left aims no more.
        CoopNativeInput::AimingCopies().fetch_and(bits, std::memory_order_relaxed);
    }
    if (in.scene.empty()) {
        return in;
    }
    // design-custom-models-0145 phase 3 (N2): the models shown at once (each its own model and textures in the heap):
    // the players in view by number, lowest first, up to the cap; a later player's model is shown as without one.
    std::vector<CoopSkins::Hash> skins_shown;
    if (!settings_.skins.empty()) {
        std::vector<std::pair<std::uint8_t, CoopSkins::Value>> wearers;
        for (const auto& r : remotes) {
            if (r.number != 0 && r.fade > 0.0f && r.skin) wearers.emplace_back(r.number, *r.skin);
        }
        skins_shown = CoopSkins::Shown(settings_.skins, std::move(wearers), settings_.skins_cap);
    }
    sword_slots_.Begin();
    for (const auto& r : remotes) {
        if (r.number == 0 || !(r.fade > 0.0f)) {
            continue;
        }
        const std::optional<std::string_view> theirs =
            coop::host::view_of(r.scene);
        const std::optional<std::string_view> anim =
            coop::host::name_of(r.anim);
        Show show = Show::show;
        const char* why = "";
        // Issue 86: a downed player's crawl is shown (DBNO's own crawl in the open); only a crawlspace hides.
        switch (coop::host::visibility(in.scene, local_event, theirs, r.status, anim, r.downed)) {
        case coop::host::Visibility::hide:
            if (!coop::host::same_place(in.scene, theirs)) {
                continue;  // not here: no puppet (one made is deleted)
            }
            show = Show::hide;  // our cutscene or their crawlspace: kept, out of sight
            why = local_event ? "our cutscene" : "crawlspace";
            break;
        case coop::host::Visibility::ride:
            // Issue 199: shown in its riding animation; CoopRide draws a
            // copy of the horse under it.
            why = "riding";
            break;
        case coop::host::Visibility::hold:
            show = Show::hold;
            why = "their cutscene";
            break;
        case coop::host::Visibility::show:
            if (coop::host::activity_of(anim) == coop::host::Activity::ocarina) {
                why = "ocarina";
            }
            break;
        }
        Target t;
        t.number = r.number;
        t.color = r.color ? r.color : coop::protocol::slot_color(r.number);
        // Row 11 animations: the real Player only while they move (NativeMoves); back to it after kNativeBackMs.
        // rc4 tour: a hold, our cutscene or a ride only parks it (their donor stands in, NativeShown); it is kept
        // (NativeKept), never deleted and made again for every short event (the Kakariko gate: ~20 a session).
        const bool native_ok = NativeKept(r);
        bool native = NativeShows(r, show, why);
        const bool not_carried = native;  // (no hold of our Link or of a third player, no ride: NativeShows)
        const char* park_why = "";  // why the real Player is parked, when `why` (the show state) says none
        if (!native) park_why = "the real Player is not the body shown here";
        bool action_park = false;  // design-boss-target-all-0151 T1: parked only for their action (FightKeep may keep it)
        bool lift_park = false;
        bool lift_reach_park = false;  // (not the seat's: carrying our Link)
        bool seat_carried = false;  // fix-meg-height-0152: it carries our Link (the seat ride): parked as before
        if (r.number >= 1 && r.number < 32) {
            MovesHold& h = moves_hold_[r.number];
            // Row 312 (lift-child-312): the real Player has no Lift prompt and no LiftableRef (native_copy.py: it is
            // the game's Player, which the game never lifts), and the lifter watches only drawn copies. So a player
            // (any age: owner 2026-12-14) near our Link, with lifting on (a connected session, WatchGamePlaces) and a pack that lifts
            // (its no-lift twins), is shown by their look donor, the puppet that offers Lift; back to the
            // real Player once they are out of reach and moving again (kNativeBackMs, below).
            h.lift_near = LiftNear(h.lift_near, g_watch_places.load(std::memory_order_relaxed) &&
                                                    !settings_.no_lift_actors.empty(), r, position);
            const bool our_carrier = g_our_carrier.load(std::memory_order_relaxed) == r.number;
            // Rows 435/436 (owner rc14: a carried Cucco fell through the carrier and was invisible on the other
            // screen): a player that holds a thing (their sample is in the carry, or our copy of what they hold is
            // known: SetObjectHolders, SetBombHolders) is their REAL Player here for the whole hold, also near our
            // Link. Parked, its Lifter never took the thing (ObjectHoldCall: 'its real Player is parked', every
            // hold in the rc14 logs), and the copy was teleported between its owner's places with its own AI and
            // gravity running.
            // Row 501 F3a: any held bomb copy in their hands (the stand-in too) while their donor takes no bones:
            // parked -> stand-in -> no candidate -> parked was a circle that swapped the bomb's two ways at every
            // stop and start (owner 0140b G2 97175-98335). Told to coop_spawn (HoldsBombAsRealPlayer), which makes
            // a stand-in copy in those hands again as the game's Item_Bomb (object_hold::RemakeAsGameBomb).
            const bool bomb_real = CoopLiftPlayer::object_hold::BombHolderReal(
                g_bomb_in_hands[r.number].load(std::memory_order_relaxed) != 0,
                r.character != 0 && !CoopPose::Fits(r.number, now_ms),
                CoopPose::Comes(r.number, now_ms));
            if (bomb_real) {
                g_bomb_real.fetch_or(std::uint32_t{1} << r.number, std::memory_order_relaxed);
            } else {
                g_bomb_real.fetch_and(~(std::uint32_t{1} << r.number), std::memory_order_relaxed);
            }
            const bool object_holder =
                (anim && CoopLiftPlayer::object_hold::HoldCommand(*anim)) ||
                g_object_held[r.number].load(std::memory_order_relaxed) != 0 ||
                g_bomb_held[r.number].load(std::memory_order_relaxed) != 0 || bomb_real;
            // carry-fable S2: the player carrying OUR Link is shown by their COPY for the whole carry (row 419's rule
            // reversed): our real Link rides the seat on that copy (Director::SeatRideCall), which takes their bones:
            // the carry they play on their own screen.
            // KILL SWITCH (CarrySeat): the seat ride is off by default, and the carrier then stays their REAL Player
            // (row 419: its own Lifter holds our Link, ThirdHoldCall).
            const bool seat_carrier = our_carrier && CarrySeat().has_value();
            if ((h.lift_near && !object_holder && !our_carrier) || seat_carrier) {
                native = false;
                park_why = seat_carrier ? "carrying our Link" : "within lift reach of our Link";
                lift_park = true;
                lift_reach_park = !seat_carrier;
                seat_carried = seat_carrier;
            }
            // Row 431 (owner rc0130 7c3cbe93f: "puppet poses/animations only sync once I get really close"). Their
            // real Player takes no bones that show (rows 435/436's writes on a holder read 'kept 60' every second
            // of every carry while the owner's shot had its arms down: carry-fable-5, root cause B): it plays the
            // game's own stand and walk from their move stick alone, facing its own way (NativeKeep writes the place
            // only). Their look donor takes every bone and their rotation, but stood in only for an action or inside
            // the lift ring above (kLiftNearM = 2 m), so only there did their pose match. While their body poses
            // come (CoopPose::Comes: a connected player of this build) their donor is the body shown at ANY
            // distance, as it already was for every action; the real Player stays kept, parked (NativeKept), and
            // is the body shown only where it must be: while it holds (an object, a bomb, a player: below) and for
            // a player whose poses do not come. A Character Select character as Link, while their poses are of the
            // body we show (CoopPose::Fits, fix-playable-npc-carry-0152); else its real Player, as before.
            // design-native-copies-default-0144 P1 (owner 12-16: "Do them for 0.15.0"): that blanket rule is replaced by
            // what the player does. In PLAIN MOVE (PlainMove: standing and moving, nothing in hand but pieces their real Player
            // holds too (P3), a fresh sample) the
            // body shown is their real Player, the game's own Link run from their move stick at our frame rate; any
            // action is their look donor's pose, as before. Back to the real Player after kNativeBackMs (below).
            // LICHII_COOP_NATIVE_BODY=0 (settings_.native_body): the row-431 rule.
            const bool lifter_bit = (g_third_lifters.load(std::memory_order_relaxed) & (1u << r.number)) != 0;
            bool body_test = false;
            const bool body_case = (r.character == 0 || CoopPose::Fits(r.number, now_ms)) && !object_holder && !our_carrier && !lifter_bit &&
                                   CoopPose::Comes(r.number, now_ms);
            // design-native-copies-uses-0144 U1: LIVE = PLAIN MOVE or a use their own game confirmed that their real
            // Player plays too (LiveUse: a roll, the shield, a sword swing with its harmless twin). A use starts only
            // on the body shown live (never on their donor), and falls back to the donor as before when unconfirmed or
            // when their real Player does not match it.
            const bool live_use =
                LiveUse(r, h, body_case && settings_.native_body, native && h.native && h.seen, now_ms);
            if (body_case) {
                body_test = settings_.native_body;
                if (!settings_.native_body) {
                    native = false;
                    park_why = "their look donor shows their pose";
                    action_park = true;
                } else if (!PlainMove(r) && !live_use) {
                    native = false;
                    action_park = true;
                    const bool late = NativeMoves(r) && NativeGear::DrawnPlain(r.drawn, NativeInHand(r.number)) &&
                                      !r.downed;  // only the age failed
                    if (late) ++h.body_drops;
                    park_why = late ? "their sample is late: their look donor shows their pose"
                                    : "an action: their look donor shows their pose";
                }
            }
            // lift-anim-0131: the player carrying our Link is shown by their look donor for the whole carry: it takes
            // their bones (the game's own Ruto carry on their screen); their real Player copy takes none and walked
            // arms down. Back to the real Player after the carry as after any hold (kNativeBackMs, below).
            // Row 419 (owner: "the player should literally be lifted and thrown"): no longer. The player carrying our
            // Link stays their REAL Player for the whole carry, as a third game's carrier: its own Lifter lifts, holds
            // and throws our real Link (ThirdHoldCall, OurCarry), with the game's Ruto carry set (CarrierPoseCall).
            // lift-model-b: a player carrying another in our scene stays their real Player for the whole carry
            // (its Lifter is the one that can hold the carried player's liftable donor), whatever their animation.
            const bool third_lifter = (!seat_carrier && (our_carrier || object_holder)) ||
                                      (g_third_lifters.load(std::memory_order_relaxed) & (1u << r.number)) != 0;
            if (third_lifter && native) {
                h.native = true;
                h.moving_since_ms = 0;
            } else if (!native || !(NativeMoves(r) || live_use)) {  // (a hold counts as not moving: back after kNativeBackMs)
                h.native = false;
                h.moving_since_ms = 0;
            } else if (!h.native && !h.seen) {
                h.native = true;  // (the first plan of a player: nothing to hand over)
            } else if (!h.native) {
                if (h.moving_since_ms == 0) h.moving_since_ms = now_ms;
                h.native = now_ms - h.moving_since_ms >= kNativeBackMs;
            }
            h.seen = true;
            if (native && !h.native) {
                park_why = "not moving, their look donor stands in";
                action_park = true;
            }
            native = native && h.native;
            g_live_use[r.number].store(live_use && native ? h.use : 0, std::memory_order_relaxed);  // (Director)
            if (body_test) {
                // design-native-copies-default-0144 P1 (N2/N3): one line per player every 5 s while anything swapped.
                if (h.body_since_ms == 0) h.body_since_ms = now_ms;
                ++h.body_frames;
                if (native) ++h.body_live;
                if (h.body_known && native != h.body_was_live) ++h.body_swaps;
                h.body_was_live = native;
                h.body_known = true;
            }
            if (h.body_since_ms != 0 && now_ms - h.body_since_ms >= 5000) {
                const std::uint32_t gap_mm = g_native_swap_gap_mm[r.number].exchange(0, std::memory_order_relaxed);
                if (h.body_swaps != 0 || h.body_drops != 0) {
                    char gap[32];
                    std::snprintf(gap, sizeof gap, "%.2f", static_cast<double>(gap_mm) / 1000.0);
                    notes_.push_back("native body: P" + std::to_string(r.number) + " shown live " +
                                     std::to_string(h.body_live) + " of " + std::to_string(h.body_frames) +
                                     " frames, " + std::to_string(h.body_swaps) + " swaps (gap max " + gap +
                                     " m between the two bodies), fresh-test drops " + std::to_string(h.body_drops));
                }
                h.body_since_ms = body_test ? now_ms : 0;
                h.body_frames = h.body_live = h.body_swaps = h.body_drops = 0;
            }
        }
        // (g4-charsel-step2-r: a PvP player's character is its real Player only when the pack has that copy's _Pvp twin)
        const bool pvp = r.number >= 1 && r.number < 32 && (PvpCopies() & (1u << r.number)) != 0;
        // (design-custom-models-0145 phase 3: their model only while it is one of the models shown, N2)
        const std::optional<CoopSkins::Value> skin =
            r.skin && std::find(skins_shown.begin(), skins_shown.end(), r.skin->hash) != skins_shown.end()
                ? r.skin
                : std::nullopt;
        t.actor = ActorFor(r.adult, t.color, r.character, r.tunic_copy, native_ok, pvp, skin);
        if (CoopNativePlayer::IsPlayerActor(t.actor)) {
            t.native_parked = !native;  // the real Player kept, parked; their donor shows it
            t.donor = ActorFor(r.adult, t.color, r.character, r.tunic_copy, false, pvp, skin);  // row 11 looks (row 469: its _Pvp twin's fails)
            t.look_key = LookKey(r);
        }
        // The copy's twins, in this order: its PvP copy, then a dropped lift's no-lift twin or the carry twin.
        // rc17 (native-pvp-0130, review-c123-34): the look donor goes through the same twins as the copy. It stands in
        // for the parked real Player (a swing, a roll, the shield, an item, Z-targeting, a ride, being carried), so
        // with PvP on it is the _Pvp puppet (hit and locked on to as the twin is; LivePvpActor follows the shown
        // body) and a carried player shows Ruto's carried pose, as their puppet does.
        const auto twins = [&](std::string actor) {
            if (pvp) actor = CoopPvpNative::PvpActor(actor);  // PvP on real bodies (phase 4)
            if (std::find(failed_lifts_.begin(), failed_lifts_.end(), actor) != failed_lifts_.end()) {
                return NoLiftActor(actor);  // its lift pieces are dropped here (Director::LiftDropped)
            }
            if (!carry_off_ && !IsNoLiftActor(actor) &&
                std::binary_search(settings_.carry_actors.begin(), settings_.carry_actors.end(), CarryActor(actor)) &&
                std::find(failed_tunics_.begin(), failed_tunics_.end(), CarryActor(actor)) == failed_tunics_.end()) {
                return CarryActor(actor);  // row 7: Ruto's carried pose (Director::CarryFails, OwnLookFails: back to the copy)
            }
            return actor;
        };
        if (!CoopStandIn::IsStandIn(t.actor)) t.actor = twins(std::move(t.actor));  // (no _Pvp / lift / carry stand-in)
        if (!t.donor.empty()) t.donor = twins(std::move(t.donor));
        // fix-players-invisible-until-load-0144: a body the game keeps dropping in this scene (Director::DroppedHere)
        // is shown by the next one down until our next load, never by nothing.
        if (!dropped_here_.empty()) {
            const bool was_native = CoopNativePlayer::IsPlayerActor(t.actor);
            std::string shown = DropFallback(t.actor, t.donor, r.adult, dropped_here_, standin_ok_);
            if (shown != t.actor) {
                if (was_native && !CoopNativePlayer::IsPlayerActor(shown)) {
                    t.donor.clear();  // the donor's copy IS the body now
                    t.native_parked = false;
                }
                t.actor = std::move(shown);
            }
            if (!t.donor.empty()) t.donor = DropFallback(t.donor, {}, r.adult, dropped_here_, standin_ok_);
        }
        if (r.character != 0 && (IsCharacterActor(t.actor) || CoopNativePlayer::IsNativeCharacter(t.actor))) {
            t.custom = (static_cast<std::uint64_t>(r.character) << 32) | (r.custom & 0xFFFFFFu);
        }
        t.position = r.position;
        t.velocity = r.velocity;
        t.slide = r.slide;
        t.slide_velocity = r.slide_velocity;
        t.sample_age_ms = r.sample_age_ms;
        if (r.rotation) {
            t.rotation = QuatToMatrix(*r.rotation);
            t.turn = r.rotation;
        }
        t.show = show;
        t.why = why;
        t.park_why = native ? "" : park_why;
        // design-boss-target-all-0151 T1 (FIGHT KEEP): in a boss fight here, parked only for their action (not a
        // cutscene, a hold, lift reach, a carry: those park as before), their real Player is kept at their place.
        if (r.number >= 1 && r.number < 32) {
            const std::optional<float> area = FightAreaM(r.position);
            const float ours = position ? CoopNativePlayer::Distance(*position, r.position) : 1.0e9f;
            const bool parked = t.native_parked && !t.donor.empty();
            // (review B1: never while a cutscene, a hold, a ride, lift reach or a carry parks them: those park as before)
            const bool plain_show = show == Show::show && (*why == '\0' || std::string_view(why) == "ocarina");
            const bool aimed = AimedPlayer(r.number);  // (NEXT2-274: an enemy of ours goes at that body)
            t.fight_keep = settings_.fight_keep && parked && plain_show && action_park && !lift_park &&
                           FightKeep(aimed || area.has_value(), aimed ? 0.0f : area.value_or(0.0f), ours);
            const bool for_bosses = !parked || t.fight_keep;
            if (!for_bosses && settings_.fight_keep && plain_show && not_carried && (action_park || lift_reach_park) &&
                (!lift_park || lift_reach_park)) {
                t.fight_keep = FightKeepHelpers(FightHelpers(), area.has_value(), area.value_or(0.0f));
            }
            const bool candidate = !parked || t.fight_keep;
            // fix-meg-height-0152: the copy a boss of ours holds by its own search (Meg) is not lifted for any reason
            // but a carry or a ride (near our Link, lift reach, a cutscene, a hide): she goes where it goes. It is no
            // new candidate of a boss we steer.
            const bool carried = seat_carried || std::string_view(why) == "riding" ||
                                 g_game_holds.load(std::memory_order_relaxed) == r.number ||
                                 (g_third_lifted.load(std::memory_order_relaxed) & (1u << r.number)) != 0;
            t.fight_held = settings_.fight_keep && !carried && !t.donor.empty() && FightHeld(r.number);
            if (parked && FightKeep(area.has_value(), area.value_or(0.0f), ours, t.fight_held) && t.fight_held) {
                t.fight_keep = true;
            }
            if (CoopNativePlayer::IsPlayerActor(t.actor) && plain_show && candidate) {
                FightCandidateIs(r.number, r.position, for_bosses);  // a body an enemy may aim at stands at their place
            } else {
                FightOutIs(r.number, *why ? why : *park_why ? park_why : "no real Player body");
            }
            FightTally& f = g_fight_tally[r.number];
            const bool in_area = area && *area <= kFightKeepAreaM && CoopNativePlayer::IsPlayerActor(t.actor);
            if (in_area) {
                f.in = true;
                if (!parked) {
                    ++f.live;
                } else if (t.fight_keep) {
                    ++f.kept;
                } else if (ours <= kFightKeepNearM) {
                    ++f.near;
                } else {
                    ++f.other;
                }
            } else if (f.in) {
                const std::uint32_t off_mm = g_fight_off_mm[r.number].exchange(0, std::memory_order_relaxed);
                char off[32];
                std::snprintf(off, sizeof off, "%.2f", static_cast<double>(off_mm) / 1000.0);
                notes_.push_back("fight keep: P" + std::to_string(r.number) + " kept in place " +
                                 std::to_string(f.kept) + " frames, shown live " + std::to_string(f.live) +
                                 ", parked " + std::to_string(f.near + f.other) + " (" + std::to_string(f.near) +
                                 " within " + std::to_string(static_cast<int>(kFightKeepNearM)) + " m of our Link, " +
                                 std::to_string(f.other) + " a cutscene/hold/lift/carry), off its put spot max " + off +
                                 " m");
                f = FightTally{};
            }
        }
        t.anim = r.anim;
        t.anim_serial = r.anim_serial;
        t.as_vars = r.as_vars;
        t.gear = r.gear;
        // design-custom-models-0145 phase 3: shown in their model, they wear its own gear copies (its tunic) first; the
        // colour copies below then leave those pieces (a model's tunic is not Link's to recolour).
        if (skin) {
            if (const CoopSkins::PackSkin* s = CoopSkins::Find(settings_.skins, *skin, r.adult);
                s != nullptr && !(s->gear.empty() && s->swords.empty()) &&
                (CoopSkins::IsActorOf(t.actor, s->id) || CoopSkins::IsActorOf(t.donor, s->id))) {
                // (design-model-folder-weapons-0152: a sword copy of their own; none left: the game's sword)
                const std::size_t copies = CoopSkins::SwordCopies(*s);
                const std::size_t nth = copies == 0 ? 0 : sword_slots_.Take(s->hash, r.number, copies);
                const bool all = CoopSkins::DressInGear(t.gear, *s, nth);
                const std::uint32_t bit = r.number < 32 ? 1u << r.number : 0u;
                if (all) {
                    sword_told_ &= ~bit;
                } else if ((sword_told_ & bit) == 0) {
                    sword_told_ |= bit;
                    notes_.push_back("P" + std::to_string(r.number) + " wears the game's sword: " +
                                     std::to_string(copies) + " players in model " + s->id + " already hold its copies");
                }
            }
        }
        const bool own_copy = r.look_copy && *r.look_copy >= 1 && *r.look_copy <= settings_.look_copies;
        if (own_copy) {
            DressInLook(t.gear, *r.look_copy, settings_.look_items);
        }
        DressInBlades(t.gear, r.number, settings_.blade_items, settings_.blade_copies);
        // (row 198: no copy of its own (more players than slots): the neutral copy, never the game's item, whose
        // texture your own colour is drawn over; a sword already on its player's own wearer copy keeps it)
        if (!own_copy && settings_.look_neutral > settings_.look_copies) {
            DressInLook(t.gear, settings_.look_neutral, settings_.look_items);
        }
        DressInTwins(t.gear, settings_.look_twins, settings_.blade_twins);   // (row 320; the Director may undo it)
        CoopSkins::KeepGameGear(t.gear, settings_.game_gear);   // (last: only a piece still the plain item)
        t.drawn = r.drawn;
        t.lit = r.lit;
        t.look = r.look;
        t.item = r.item;
        t.aura = r.aura;  // design-trial-upgrade-aura-0144 P2
        t.ocarina = r.ocarina;
        t.effects_heard = show != Show::hide && CoopLinkSound::InHearing(position, r.position);
        // design-ocarina-songs-heard: their songs start under the Link-sound rule, and stop when hidden or past 40 m.
        t.ocarina_sounds = r.ocarina_sounds;
        t.ocarina_heard = t.effects_heard;
        t.ocarina_silence =
            show == Show::hide || !CoopPuppetSound::Within(position, r.position, CoopPuppetSound::kLongKillDistance);
        if (t.effects_heard) {
            t.sounds = r.sounds;  // too far, or out of sight: not heard
        } else {
            for (const auto& s : r.sounds) {
                if (s.effect && s.end) {
                    t.sounds.push_back(s);  // an effect's end always: one started while near stops
                }
            }
        }
        in.targets.push_back(std::move(t));
    }
    sword_slots_.End();
    CapNatives(in);
    if (settings_.debug && position && now_ms - scene_since_ms_ >= settings_.debug_delay_ms) {
        if (!debug_spot_) {
            debug_spot_ = Vec3{(*position)[0] + settings_.debug_offset[0],
                               (*position)[1] + settings_.debug_offset[1],
                               (*position)[2] + settings_.debug_offset[2]};
        }
        Target t;
        t.number = 0;
        t.actor = ActorFor(false, own_color, 0, std::nullopt, false);  // (nothing gives it input of its own)
        t.position = *debug_spot_;
        t.gear = own_gear;
        t.drawn = own_drawn;
        t.color = own_color;  // the test puppet wears your own colour, if you chose one
        in.targets.push_back(std::move(t));
    }
    return in;
}

std::vector<std::string> PackQuietScenes(std::string_view manifest) {
    // "quiet_scenes": ["...", ...], as build.py writes it (json.dumps).
    std::vector<std::string> out;
    const auto at = manifest.find("\"quiet_scenes\"");
    if (at == std::string_view::npos) {
        return out;
    }
    const auto lb = manifest.find_first_not_of(" \t\r\n:", at + 14);
    if (lb == std::string_view::npos || manifest[lb] != '[') {
        return out;
    }
    const auto rb = manifest.find(']', lb);
    if (rb == std::string_view::npos) {
        return out;
    }
    std::string_view list = manifest.substr(lb + 1, rb - lb - 1);
    while (true) {
        const auto q0 = list.find('"');
        const auto q1 = q0 == std::string_view::npos ? q0 : list.find('"', q0 + 1);
        if (q1 == std::string_view::npos) {
            break;
        }
        if (q1 > q0 + 1) {
            out.emplace_back(list.substr(q0 + 1, q1 - q0 - 1));
        }
        list.remove_prefix(q1 + 1);
    }
    return out;
}

bool SeenPuppetActor(std::string_view actor, bool perceived) {
    return perceived && actor.starts_with("CoopPuppet_") && actor.find("Quiet") == std::string_view::npos;
}

bool PackPerception(std::string_view manifest) {
    // "perception": true, as build.py writes it (json.dumps) at the top level, AFTER "actors": every actor entry
    // has its own "perception" too (null, or its emitter {"param", "size"}), so the first key is an actor's and never
    // the pack's (until row 177's review every pack read as without perception). The pack's is the last key whose
    // value is a bool.
    bool on = false;
    for (auto at = manifest.find("\"perception\""); at != std::string_view::npos;
         at = manifest.find("\"perception\"", at + 12)) {
        const auto v = manifest.find_first_not_of(" \t\r\n:", at + 12);
        if (v == std::string_view::npos) {
            break;
        }
        if (manifest.substr(v, 4) == "true") {
            on = true;
        } else if (manifest.substr(v, 5) == "false") {
            on = false;
        }
    }
    return on;
}

std::string QuietActor(std::string_view actor) {
    for (const std::string_view plain : {std::string_view("CoopPuppet_Child"), std::string_view("CoopPuppet_Adult")}) {
        if (actor.substr(0, plain.size()) == plain &&
            (actor.size() == plain.size() || actor[plain.size()] == '_')) {
            return std::string(plain) + "Quiet" + std::string(actor.substr(plain.size()));
        }
    }
    return std::string(actor);
}

namespace {
constexpr std::string_view kNoLiftSuffix = "_NoLift";
constexpr std::string_view kPvpTail = "_Pvp";
}  // namespace

bool IsNoLiftActor(std::string_view actor) {
    if (actor.ends_with(kPvpTail)) {
        actor.remove_suffix(kPvpTail.size());
    }
    return actor.size() > kNoLiftSuffix.size() && actor.ends_with(kNoLiftSuffix);
}

std::string NoLiftActor(std::string_view actor) {
    if (IsNoLiftActor(actor)) {
        return std::string(actor);
    }
    if (actor.size() > kPvpTail.size() && actor.ends_with(kPvpTail)) {
        return std::string(actor.substr(0, actor.size() - kPvpTail.size())) + std::string(kNoLiftSuffix) +
               std::string(kPvpTail);
    }
    return std::string(actor) + std::string(kNoLiftSuffix);
}

std::vector<std::string> PackNoLiftActors(std::string_view manifest) {
    std::vector<std::string> out;
    constexpr std::string_view kHead = "\"CoopPuppet_";
    for (std::size_t at = manifest.find(kHead); at != std::string_view::npos; at = manifest.find(kHead, at + 1)) {
        const std::size_t end = manifest.find('"', at + 1);
        if (end == std::string_view::npos) {
            break;
        }
        const std::string_view name = manifest.substr(at + 1, end - at - 1);
        if (IsNoLiftActor(name)) {
            out.emplace_back(name);
        }
    }
    std::sort(out.begin(), out.end());
    out.erase(std::unique(out.begin(), out.end()), out.end());
    return out;
}

namespace {
constexpr std::string_view kCarrySuffix = "_Carry";
}  // namespace

bool IsCarryActor(std::string_view actor) {
    if (actor.ends_with(kPvpTail)) {
        actor.remove_suffix(kPvpTail.size());
    }
    return actor.size() > kCarrySuffix.size() && actor.ends_with(kCarrySuffix);
}

std::string CarryActor(std::string_view actor) {
    if (IsCarryActor(actor)) {
        return std::string(actor);
    }
    if (actor.size() > kPvpTail.size() && actor.ends_with(kPvpTail)) {
        return std::string(actor.substr(0, actor.size() - kPvpTail.size())) + std::string(kCarrySuffix) +
               std::string(kPvpTail);
    }
    return std::string(actor) + std::string(kCarrySuffix);
}

std::vector<std::string> PackCarryActors(std::string_view manifest) {
    std::vector<std::string> out;
    constexpr std::string_view kHead = "\"CoopPuppet_";
    for (std::size_t at = manifest.find(kHead); at != std::string_view::npos; at = manifest.find(kHead, at + 1)) {
        const std::size_t end = manifest.find('"', at + 1);
        if (end == std::string_view::npos) {
            break;
        }
        const std::string_view name = manifest.substr(at + 1, end - at - 1);
        if (IsCarryActor(name)) {
            out.emplace_back(name);
        }
    }
    std::sort(out.begin(), out.end());
    out.erase(std::unique(out.begin(), out.end()), out.end());
    return out;
}

// fix-native-adopt-freeze-cause-0144: at most kMaxNativeBodies real Players, seat Links counted first. The players who
// hold one (Director::NativeHolders: creating, live or being deleted; or given one by the last plan, not made yet) keep
// it, then the rest by number; every other player is shown by its look donor's copy (the donor IS the body, as
// DropFallback does for a native). One log line when a player is capped or given its real Player again.
void Planner::CapNatives(Input& in) {
    std::vector<Target*> want;
    for (Target& t : in.targets) {
        if (t.number >= 1 && t.number < 32 && CoopNativePlayer::IsPlayerActor(t.actor)) want.push_back(&t);
    }
    const std::uint32_t held = native_held_ | native_given_;
    std::stable_sort(want.begin(), want.end(), [held](const Target* a, const Target* b) {
        const bool ha = (held & (1u << a->number)) != 0, hb = (held & (1u << b->number)) != 0;
        return ha != hb ? ha : a->number < b->number;
    });
    const std::size_t room = kMaxNativeBodies > seat_links_ ? kMaxNativeBodies - seat_links_ : 0;
    std::uint32_t given = 0, capped = 0;
    for (std::size_t i = 0; i < want.size(); ++i) {
        Target& t = *want[i];
        const std::uint32_t bit = 1u << t.number;
        if (i < room) {
            given |= bit;
            if ((native_capped_ & bit) != 0) {
                notes_.push_back("P" + std::to_string(t.number) + ": its real Link again (" + t.actor +
                                 "): a real Link freed room (" + std::to_string(want.size()) + " want one, " +
                                 std::to_string(seat_links_) + " local seat(s))");
            }
            continue;
        }
        capped |= bit;
        std::string copy = !t.donor.empty()
                               ? t.donor
                               : ActorFor(t.actor.find("Adult") != std::string::npos, t.color, 0, std::nullopt, false);
        if ((native_capped_ & bit) == 0) {
            notes_.push_back("P" + std::to_string(t.number) + ": shown by its copy (" + copy +
                             "): the game holds at most " + std::to_string(kMaxNativeBodies) +
                             " other players' real Links (" + std::to_string(want.size()) + " want one, " +
                             std::to_string(seat_links_) + " local seat(s))");
        }
        t.actor = std::move(copy);
        t.donor.clear();  // the donor's copy IS the body now
        t.native_parked = false;
        t.fight_keep = false;
        t.fight_held = false;
        t.look_key = 0;
        t.park_why = "";
    }
    native_given_ = given;
    native_capped_ = capped;
}

std::string DropFallback(const std::string& actor, const std::string& donor, bool adult,
                         const std::vector<std::string>& dropped, bool standin_ok) {
    const auto out = [&dropped](const std::string& n) {
        return std::find(dropped.begin(), dropped.end(), n) != dropped.end();
    };
    const std::string plain = adult ? "CoopPuppet_Adult" : "CoopPuppet_Child";
    const std::string quiet = QuietActor(plain);
    std::string name = actor;
    std::string next_donor = donor;
    for (int step = 0; step < 8 && !name.empty() && out(name); ++step) {
        if (CoopStandIn::IsStandIn(name)) break;  // nothing below the game's own stand-in: it keeps being asked
        std::string_view v = name;
        const bool pvp = v.size() > kPvpTail.size() && v.ends_with(kPvpTail);
        if (pvp) v.remove_suffix(kPvpTail.size());
        const auto with_pvp = [pvp](std::string_view n) {
            return pvp ? std::string(n) + std::string(kPvpTail) : std::string(n);
        };
        if (v.size() > kCarrySuffix.size() && v.ends_with(kCarrySuffix)) {
            v.remove_suffix(kCarrySuffix.size());
            name = with_pvp(v);  // the copy without Ruto's carried pose
        } else if (v.size() > kNoLiftSuffix.size() && v.ends_with(kNoLiftSuffix)) {
            v.remove_suffix(kNoLiftSuffix.size());
            const std::string base = v.substr(0, quiet.size()) == quiet ? quiet : plain;
            if (v == base) {
                if (!standin_ok) break;
                name = CoopStandIn::ActorFor(adult);
            } else {
                name = NoLiftActor(with_pvp(base));  // (a twin is never asked with its lift pieces again)
            }
        } else if (CoopNativePlayer::IsPlayerActor(name)) {
            name = !next_donor.empty() ? next_donor : with_pvp(plain);  // their look donor's copy shows them
            next_donor.clear();
        } else {
            const std::string base = v.substr(0, quiet.size()) == quiet ? quiet : plain;
            if (v != base && v.substr(0, plain.size()) == plain) {
                name = with_pvp(base);  // a colour, character or green copy -> the plain one
            } else if (v.substr(0, 11) == "CoopPuppet_" && standin_ok) {
                name = CoopStandIn::ActorFor(adult);  // the plain one -> the game's own body
            } else {
                break;
            }
        }
    }
    return name;
}

std::string LookItemName(std::string_view item, std::size_t copy) {
    return std::string(item) + "_Look" + std::to_string(copy);
}

void DressInLook(Gear& gear, std::size_t copy, const std::vector<std::string>& items) {
    for (auto& piece : gear) {
        if (piece && std::find(items.begin(), items.end(), *piece) != items.end()) {
            piece = LookItemName(*piece, copy);
        }
    }
}

std::string BladeItemName(std::string_view item, std::size_t number) {
    return std::string(item) + "_Blade" + std::to_string(number);
}

void DressInBlades(Gear& gear, std::size_t number, const std::vector<std::string>& items, std::size_t copies) {
    if (number < 1 || number > copies) {
        return;
    }
    for (auto& piece : gear) {
        if (piece && std::find(items.begin(), items.end(), *piece) != items.end()) {
            piece = BladeItemName(*piece, number);
        }
    }
}

std::string TwinName(std::string_view copy) { return std::string(copy) + std::string(kTwinSuffix); }

std::optional<std::string> TwinOf(std::string_view name) {
    if (name.size() <= kTwinSuffix.size() || name.substr(name.size() - kTwinSuffix.size()) != kTwinSuffix) {
        return std::nullopt;
    }
    std::string_view copy = name.substr(0, name.size() - kTwinSuffix.size());
    std::size_t d = copy.size();
    while (d > 0 && copy[d - 1] >= '0' && copy[d - 1] <= '9') --d;
    if (d == copy.size()) return std::nullopt;   // (a copy name ends in its number)
    const std::string_view head = copy.substr(0, d);
    for (const std::string_view kind : {std::string_view("_Look"), std::string_view("_Blade")}) {
        if (head.size() > kind.size() && head.substr(head.size() - kind.size()) == kind) return std::string(copy);
    }
    return std::nullopt;
}

std::optional<bool> GameKnowsActor(Guest& guest, std::uint64_t main_base, std::string_view name) {
    std::uint64_t cell = 0, mgr = 0, hashes = 0, numbers = 0, records = 0;
    std::uint32_t size = 0, count = 0;
    if (name.empty() || main_base == 0 || !ReadValue(guest, main_base + addr::kActorParamMgr, cell) || cell == 0 ||
        !ReadValue(guest, cell, mgr) || mgr == 0 || !ReadValue(guest, mgr + addr::kParamHashes, hashes) ||
        hashes == 0 || !ReadValue(guest, mgr + addr::kParamNumbers, numbers) || numbers == 0 ||
        !ReadValue(guest, mgr + addr::kParamHashCount, size) || size == 0 ||
        !ReadValue(guest, mgr + addr::kParamRecordCount, count) ||
        !ReadValue(guest, mgr + addr::kParamRecords, records) || records == 0) {
        return std::nullopt;
    }
    const std::uint32_t hash = coop::protocol::flag_hash(name);
    constexpr std::uint32_t kMostProbes = 256;   // (the game walks the whole table; a record this far is not looked for)
    std::uint32_t at = hash % size;
    for (std::uint32_t n = 0; n < std::min(size, kMostProbes); ++n, at = at + 1 < size ? at + 1 : 0) {
        std::uint32_t found = 0;
        if (!ReadValue(guest, hashes + 4ull * at, found) || found == 0) return std::nullopt;
        if (found != hash) continue;
        std::int16_t number = -1;
        if (!ReadValue(guest, numbers + 2ull * at, number) || number < 0 ||
            static_cast<std::uint32_t>(number) >= count) {
            return std::nullopt;
        }
        const std::uint64_t record = records + addr::kParamRecordStride * static_cast<std::uint64_t>(number);
        std::array<char, addr::kParamRecordNameSize> text{};
        std::uint64_t row = 0;
        if (!guest.Read(record + addr::kParamRecordName, text.data(), text.size()) ||
            !ReadValue(guest, record + addr::kParamRecordRow, row)) {
            return std::nullopt;
        }
        text.back() = '\0';
        if (std::string_view(text.data()) != name.substr(0, text.size() - 1)) return std::nullopt;
        return row != 0;
    }
    return std::nullopt;
}

std::string GearStandIn(std::size_t i, std::string_view name, bool adult) {
    if (const auto copy = TwinOf(name)) return *copy;
    if (const std::string_view item = CoopSkins::GameGearItem(name); item != name) return std::string(item);
    std::size_t d = name.size();
    while (d > 0 && name[d - 1] >= '0' && name[d - 1] <= '9') --d;
    if (d < name.size()) {
        for (const std::string_view kind : {std::string_view("_Look"), std::string_view("_Blade")}) {
            if (d > kind.size() && name.substr(0, d).ends_with(kind)) return std::string(name.substr(0, d - kind.size()));
        }
    }
    const std::string_view plain = i == 0            ? (adult ? "Weapon_Sword_Master" : "Weapon_Sword_Kokiri")
                                   : i == 1          ? "Weapon_Shield_Hylian"
                                   : i == kGearArmor && adult ? "Armor_Adult_Normal"
                                                     : "";
    return plain == name ? std::string() : std::string(plain);
}

void DressInTwins(Gear& gear, const std::vector<std::string>& look, const std::vector<std::string>& blade) {
    if (look.empty() && blade.empty()) return;
    for (auto& piece : gear) {
        if (!piece || piece->empty() || TwinOf(*piece)) continue;
        // `<item>_Look<k>` or `<item>_Blade<n>`, its item among the twins of that kind
        std::size_t d = piece->size();
        while (d > 0 && (*piece)[d - 1] >= '0' && (*piece)[d - 1] <= '9') --d;
        if (d == piece->size()) continue;
        const std::string_view head = std::string_view(*piece).substr(0, d);
        for (const auto& [kind, items] : {std::pair<std::string_view, const std::vector<std::string>*>{"_Look", &look},
                                          std::pair<std::string_view, const std::vector<std::string>*>{"_Blade", &blade}}) {
            if (head.size() <= kind.size() || head.substr(head.size() - kind.size()) != kind) continue;
            const std::string_view item = head.substr(0, head.size() - kind.size());
            if (std::find(items->begin(), items->end(), item) != items->end()) {
                piece = TwinName(*piece);
            }
            break;
        }
    }
}

static std::vector<std::string> ManifestList(std::string_view body, std::string_view key) {
    std::vector<std::string> out;
    const std::string quoted = "\"" + std::string(key) + "\"";
    const auto a = body.find(quoted);
    const auto lb = a == std::string_view::npos ? a : body.find('[', a);
    const auto rb = lb == std::string_view::npos ? lb : body.find(']', lb);
    if (rb == std::string_view::npos) return out;
    std::string_view list = body.substr(lb + 1, rb - lb - 1);
    while (true) {
        const auto q0 = list.find('"');
        if (q0 == std::string_view::npos) break;
        const auto q1 = list.find('"', q0 + 1);
        if (q1 == std::string_view::npos) break;
        if (q1 > q0 + 1) out.emplace_back(list.substr(q0 + 1, q1 - q0 - 1));
        list.remove_prefix(q1 + 1);
    }
    return out;
}

LookItems PackLookItems(std::string_view manifest, std::string_view key) {
    // "look_items": {"slots": N, "copies": 2N, "actors": ["...", ...], "files": [...]}, as
    // build.py writes it (json.dumps); null for a pack without them. "blade_items" the same,
    // without "slots".
    LookItems out;
    const std::string quoted = "\"" + std::string(key) + "\"";
    const auto at = manifest.find(quoted);
    if (at == std::string_view::npos) {
        return out;
    }
    const auto open = manifest.find_first_not_of(" \t\r\n:", at + quoted.size());
    if (open == std::string_view::npos || manifest[open] != '{') {
        return out;   // null: none
    }
    const auto close = manifest.find('}', open);
    if (close == std::string_view::npos) {
        return out;
    }
    const std::string_view body = manifest.substr(open, close - open);
    if (const auto s = body.find("\"neutral\""); s != std::string_view::npos) {
        std::size_t i = body.find_first_not_of(" \t\r\n:", s + 9);
        while (i < body.size() && body[i] >= '0' && body[i] <= '9' && out.neutral < 100) {
            out.neutral = out.neutral * 10 + static_cast<std::size_t>(body[i] - '0');
            ++i;
        }
    }
    std::size_t copies = 0;
    if (const auto s = body.find("\"copies\""); s != std::string_view::npos) {
        std::size_t i = body.find_first_not_of(" \t\r\n:", s + 8);
        while (i < body.size() && body[i] >= '0' && body[i] <= '9' && copies < 100) {
            copies = copies * 10 + static_cast<std::size_t>(body[i] - '0');
            ++i;
        }
    }
    const auto a = body.find("\"actors\"");
    const auto lb = a == std::string_view::npos ? a : body.find('[', a);
    const auto rb = lb == std::string_view::npos ? lb : body.find(']', lb);
    if (rb == std::string_view::npos || copies == 0) {
        return out;
    }
    std::string_view list = body.substr(lb + 1, rb - lb - 1);
    while (true) {
        const auto q0 = list.find('"');
        if (q0 == std::string_view::npos) {
            break;
        }
        const auto q1 = list.find('"', q0 + 1);
        if (q1 == std::string_view::npos) {
            break;
        }
        if (q1 > q0 + 1) {
            out.actors.emplace_back(list.substr(q0 + 1, q1 - q0 - 1));
        }
        list.remove_prefix(q1 + 1);
    }
    if (!out.actors.empty()) {
        out.copies = copies;
        for (auto& twin : ManifestList(body, "twins")) {   // (row 320: only items the pack has copies of)
            if (std::find(out.actors.begin(), out.actors.end(), twin) != out.actors.end()) {
                out.twins.push_back(std::move(twin));
            }
        }
    }
    return out;
}

std::string CharacterActor(bool adult, std::uint16_t file) {
    if (file > 999) {
        return {};
    }
    std::string name = adult ? "CoopPuppet_Adult_C" : "CoopPuppet_Child_C";
    name += static_cast<char>('0' + file / 100);
    name += static_cast<char>('0' + file / 10 % 10);
    name += static_cast<char>('0' + file % 10);
    return name;
}

std::map<std::uint16_t, std::uint16_t> PackCharacterNumbers(std::string_view manifest) {
    // "characters": {"mod": "...", "numbers": {"<file>": <number>, ...}, "variants": {...}}, as build.py writes it
    // (json.dumps); null for a pack without them.
    std::map<std::uint16_t, std::uint16_t> out;
    const auto at = manifest.find("\"characters\"");
    if (at == std::string_view::npos) {
        return out;
    }
    const auto open = manifest.find_first_not_of(" \t\r\n:", at + 12);
    if (open == std::string_view::npos || manifest[open] != '{') {
        return out;   // null: none
    }
    const auto key = manifest.find("\"numbers\"", open);
    const auto lb = key == std::string_view::npos ? key : manifest.find('{', key);
    const auto rb = lb == std::string_view::npos ? lb : manifest.find('}', lb);
    if (rb == std::string_view::npos || manifest.substr(open, key - open).find('}') != std::string_view::npos) {
        return out;
    }
    std::string_view body = manifest.substr(lb + 1, rb - lb - 1);
    const auto number = [](std::string_view& text, unsigned& value) {
        const auto i = text.find_first_of("0123456789");
        if (i == std::string_view::npos) {
            return false;
        }
        text.remove_prefix(i);
        value = 0;
        while (!text.empty() && text.front() >= '0' && text.front() <= '9') {
            value = value * 10 + static_cast<unsigned>(text.front() - '0');
            text.remove_prefix(1);
            if (value > 0xFFFF) {
                return false;
            }
        }
        return true;
    };
    unsigned file = 0;
    unsigned stored = 0;
    while (number(body, file) && number(body, stored)) {
        if (file <= 999 && stored != 0) {
            out[static_cast<std::uint16_t>(stored)] = static_cast<std::uint16_t>(file);
        }
    }
    return out;
}

bool Director::OwnSkeleton(std::string_view actor) const {
    return IsCharacterActor(actor) || CoopSkins::OwnSkeleton(own_skeleton_actors_, actor);
}

bool Director::BodyTakesPose(std::string_view actor) const {
    return !OwnSkeleton(actor) || (IsCharacterActor(actor) && CoopPose::CharacterPoseOn());
}

bool IsCharacterActor(std::string_view actor) {
    for (const std::string_view head : {std::string_view("CoopPuppet_Child"), std::string_view("CoopPuppet_Adult")}) {
        if (actor.substr(0, head.size()) != head) {
            continue;
        }
        std::string_view rest = actor.substr(head.size());
        if (rest.substr(0, 5) == "Quiet") {
            rest.remove_prefix(5);
        }
        // (its `_Pvp` copy, CoopPvpNative::PvpActor, is the same character)
        if (rest.size() > 4 && rest.substr(rest.size() - 4) == "_Pvp") {
            rest.remove_suffix(4);
        }
        // (its no-lift twin, NoLiftActor, and its carry twin, CarryActor, too)
        if (rest.size() > kNoLiftSuffix.size() && rest.ends_with(kNoLiftSuffix)) {
            rest.remove_suffix(kNoLiftSuffix.size());
        } else if (rest.size() > kCarrySuffix.size() && rest.ends_with(kCarrySuffix)) {
            rest.remove_suffix(kCarrySuffix.size());
        }
        return rest.size() == 5 && rest[0] == '_' && rest[1] == 'C' && rest[2] >= '0' && rest[2] <= '9' &&
               rest[3] >= '0' && rest[3] <= '9' && rest[4] >= '0' && rest[4] <= '9';
    }
    return false;
}

std::vector<std::string> PackCharacterActors(std::string_view manifest) {
    std::vector<std::string> out;
    constexpr std::string_view kHead = "\"CoopPuppet_";
    for (std::size_t at = manifest.find(kHead); at != std::string_view::npos; at = manifest.find(kHead, at + 1)) {
        const std::size_t end = manifest.find('"', at + 1);
        if (end == std::string_view::npos) {
            break;
        }
        const std::string_view name = manifest.substr(at + 1, end - at - 1);
        if (IsCharacterActor(name) && !IsNoLiftActor(name) && !IsCarryActor(name)) {  // (a twin: the same character's)
            out.emplace_back(name);
        }
    }
    std::sort(out.begin(), out.end());
    out.erase(std::unique(out.begin(), out.end()), out.end());
    return out;
}

std::map<std::string, std::string, std::less<>> PackSoundLists(std::string_view manifest) {
    // "sound_lists": {"CoopPuppet_Adult_C005": "Player_Adult_V07", ...} (json.dumps: no '"' or '}' in a name).
    std::map<std::string, std::string, std::less<>> out;
    const auto at = manifest.find("\"sound_lists\"");
    if (at == std::string_view::npos) {
        return out;
    }
    const auto open = manifest.find_first_not_of(" \t\r\n:", at + 13);
    if (open == std::string_view::npos || manifest[open] != '{') {
        return out;
    }
    const auto close = manifest.find('}', open);
    if (close == std::string_view::npos) {
        return out;
    }
    std::string_view body = manifest.substr(open + 1, close - open - 1);
    const auto text = [&body](std::string_view& value) {
        const auto a = body.find('"');
        const auto b = a == std::string_view::npos ? a : body.find('"', a + 1);
        if (b == std::string_view::npos) {
            return false;
        }
        value = body.substr(a + 1, b - a - 1);
        body.remove_prefix(b + 1);
        return true;
    };
    std::string_view actor;
    std::string_view list;
    while (text(actor) && text(list)) {
        if (actor.rfind("CoopPuppet_", 0) == 0 && !list.empty() && list.size() <= 64) {
            out.emplace(std::string(actor), std::string(list));
        }
    }
    return out;
}

std::optional<std::pair<std::uint64_t, std::array<std::uint8_t, 16>>> PackCharacterColours(
    std::string_view manifest) {
    const std::size_t at = manifest.find("\"colours\"");
    if (at == std::string_view::npos) {
        return std::nullopt;
    }
    const std::size_t end = manifest.find('}', at);
    const std::string_view body = manifest.substr(at, end == std::string_view::npos ? end : end - at);
    std::size_t o = body.find("\"offset\"");
    std::size_t h = body.find("\"head\"");
    if (o == std::string_view::npos || h == std::string_view::npos) {
        return std::nullopt;
    }
    o = body.find(':', o);
    std::uint64_t offset = 0;
    bool digits = false;
    for (o = o == std::string_view::npos ? body.size() : o + 1; o < body.size(); ++o) {
        if (body[o] >= '0' && body[o] <= '9') {
            offset = offset * 10 + static_cast<std::uint64_t>(body[o] - '0');
            digits = true;
            if (offset > 0xFFFFFFFFull) {
                return std::nullopt;
            }
        } else if (digits || (body[o] != ' ' && body[o] != '\n' && body[o] != '\r' && body[o] != '\t')) {
            break;
        }
    }
    h = body.find(':', h);
    h = h == std::string_view::npos ? h : body.find('"', h);
    std::array<std::uint8_t, 16> head{};
    if (!digits || offset == 0 || h == std::string_view::npos || h + 33 >= body.size() || body[h + 33] != '"') {
        return std::nullopt;
    }
    for (std::size_t i = 0; i < 32; ++i) {
        const char ch = body[h + 1 + i];
        const int v = ch >= '0' && ch <= '9'   ? ch - '0'
                      : ch >= 'a' && ch <= 'f' ? ch - 'a' + 10
                      : ch >= 'A' && ch <= 'F' ? ch - 'A' + 10
                                               : -1;
        if (v < 0) {
            return std::nullopt;
        }
        head[i / 2] = static_cast<std::uint8_t>(head[i / 2] << 4 | v);
    }
    return std::make_pair(offset, head);
}

bool PackHasGreenPuppets(std::string_view manifest) {
    return manifest.find("\"CoopPuppet_Child_Green\"") != std::string_view::npos &&
           manifest.find("\"CoopPuppet_Adult_Green\"") != std::string_view::npos;
}

bool PackHasTunicPuppets(std::string_view manifest) {
    return manifest.find("\"CoopPuppet_Child_") != std::string_view::npos ||
           manifest.find("\"CoopPuppet_Adult_") != std::string_view::npos;
}

bool Director::RemoteNative(const Slot& slot) {
    return slot.native && slot.number >= 1 && slot.number <= coop::protocol::kMaxPlayers;
}

std::string Director::NativeProofKey(const std::string& actor) {
    // Link's real Player (CoopNative_<Age>, its _Pvp twin): one key for both ages (row 724 held both at an age
    // change); a Character Select character's real Player (IsNativeCharacter): its own, it is its own model project.
    return CoopNativePlayer::IsNativeOwnModel(actor) ? actor : std::string{};
}

bool Director::NativeProven(const Slot& slot) const {
    return slot.number < native_proven_.size() && native_proven_[slot.number].count(NativeProofKey(slot.actor_name)) != 0;
}

bool Planner::NativeShows(const Remote& r, Show show, const char* why) {
    if (show != Show::show || (why != nullptr && std::string_view(why) == "riding")) return false;
    if (g_watch_places.load(std::memory_order_relaxed) &&
        (g_game_holds.load(std::memory_order_relaxed) == r.number ||
         (r.number < 32 && (g_third_lifted.load(std::memory_order_relaxed) & (1u << r.number)) != 0))) {
        // lift-model-b: or another player carries them in our scene (SetThirdCarries): their liftable donor too.
        // Our Link holds that copy (phase 3): parked, their look donor (the lifted puppet) stands in. Row 312: only
        // parked, kept (NativeKept): before, a held player lost the real Player, so the director deleted the
        // donor our Link was carrying and re-made slot n as a puppet: the carry dropped the frame it began.
        return false;
    }
    return NativeKept(r);
}

bool Planner::LiftNear(bool was, bool lifting, const Remote& r, const std::optional<Vec3>& ours) {
    if (!lifting || !(r.young || r.adult) || !ours) return false;  // any known age (owner 2026-12-14)
    const float dx = r.position[0] - (*ours)[0], dy = r.position[1] - (*ours)[1], dz = r.position[2] - (*ours)[2];
    if (std::fabs(dy) > kLiftNearUpM) return false;
    const float reach = was ? kLiftLeaveM : kLiftNearM;
    return dx * dx + dz * dz <= reach * reach;
}

bool Planner::NativeKept(const Remote& r) {
    if (r.number < 1 || r.number >= 32 || (NativeAllowed() & (1u << r.number)) == 0) return false;
    // (G4: a character pick is kept too; Planner::ActorFor gives its real Player CoopNative_<Age>_C<nnn> when the pack
    // has it and it did not fail here, else the character's puppet as before: Link's real Player never wears a mesh)
    if (NativeLookRefused(r.number, LookKey(r))) return false;  // this look did not fit the real Player
    // PvP on real bodies: the native copy's own _Pvp twin (CoopNative_<Age>_Pvp) when the pack has it; an older pack
    // keeps that player on the puppet's _Pvp copy. (rc17: PvP is on by default, so before this every session's
    // copies were puppets: 31fbd403e kept PvP copies off the real Player while both were off by default.)
    if ((PvpCopies() & (1u << r.number)) != 0 && !NativePvpCopies()) return false;
    return true;  // (held by our Link: kept, only parked: NativeShows)
}

bool Planner::NativeMoves(const Remote& r) {
    if (!r.anim) return true;
    return IsNativeMoveCommand(r.anim->name);
}

bool Planner::PlainMove(const Remote& r) {
    if (!NativeMoves(r)) return false;
    // A piece out is plain only once it is in hand on their real Player (design 3b, P3: NativeInHand, Director::Hold).
    if (!NativeGear::DrawnPlain(r.drawn, NativeInHand(r.number))) return false;
    if (r.downed) return false;                   // DBNO (issue 86): their crawl is the pose
    return !r.sample_age_ms || *r.sample_age_ms <= CoopNativeKeep::kFreshMs;
}

bool Planner::LiveUse(const Remote& r, MovesHold& h, bool eligible, bool can_start, std::uint64_t now_ms) {
    namespace ni = CoopNativeInput;
    const std::uint8_t n = r.number;
    ni::Gates& gates = ni::TheGates();
    // A family turned off for mismatches comes back with the next scene.
    const std::string scene = r.scene.value_or(std::string());
    if (scene != h.use_scene) {
        h.use_scene = scene;
        h.uses_off = 0;
        for (auto& m : h.use_misses) m.clear();
    }
    const std::string cmd = r.anim ? r.anim->name : std::string();
    const bool fresh = !r.sample_age_ms || *r.sample_age_ms <= CoopNativeKeep::kFreshMs;
    ni::Use use = ni::Use::none;
    if (eligible && settings_.live_uses && ni::LiveUsesSwitch() && !r.downed && fresh) {
        use = ni::UseOf(cmd);
        // A copy must never deal damage of its own: an armed family only with every swung piece its harmless twin
        // (U2), and the pound / spin / jump only while this game refuses a copy's feel (U4); else their donor.
        if (use != ni::Use::none && !LiveFamilyAllowed(n, static_cast<std::uint8_t>(use))) use = ni::Use::none;
        // U3: a bow, slingshot or hookshot use only while this game refuses a copy's shoot node and their aim is
        // allowed (N-U4: LICHII_COOP_LIVE_AIM). Else their donor.
        if (ni::Shoots(use) && !ni::ShotsLive()) use = ni::Use::none;
        if (use != ni::Use::none && (h.uses_off & (1u << static_cast<unsigned>(use))) != 0) use = ni::Use::none;
    }
    const ni::Gates::State state = gates.Of(n);
    if (!state.words_seen) use = ni::Use::none;  // an older sender (no words): every use their donor's, as before
    // N-U1's check: a press waited and their command is in no family (and no move): which one, once per command.
    if (eligible && use == ni::Use::none && state.waiting && !cmd.empty() && !IsNativeMoveCommand(cmd) &&
        ni::UseOf(cmd) == ni::Use::none && h.took_said.size() < 32 &&
        std::find(h.took_said.begin(), h.took_said.end(), cmd) == h.took_said.end()) {
        h.took_said.push_back(cmd);
        notes_.push_back("live use: P" + std::to_string(n) + " took " + cmd + " family none (a press waited: their donor)");
    }
    bool live = false;
    if (use == ni::Use::none) {
        if (h.use != 0) gates.Leave(n);
        h.use = 0;
        h.use_cmd.clear();
        if (PlainMove(r)) h.use_fallback = false;  // moving plainly again: the next use may be live
    } else {
        const auto u = static_cast<std::uint8_t>(use);
        if (u != h.use) {
            // U4: a chain (a swing into its charge, a jump attack into its landing swing) goes on with the press
            // already given: the copy has kLiveUseMatchMs from the step to follow it into the new family.
            const bool chain = h.use != 0 && ni::Chained(static_cast<ni::Use>(h.use), use) && !h.use_fallback &&
                               h.use_given_ms != 0;
            if (h.use != 0 && !chain) gates.Leave(n);
            h.use = u;
            h.use_cmd.clear();
            h.use_since_ms = now_ms;
            h.use_given_ms = chain ? now_ms : 0;
            h.use_matched = false;
            h.use_fallback = h.use_fallback || !can_start;  // (starts on their donor: stays there)
        }
        if (!h.use_fallback && cmd != h.use_cmd) {
            h.use_cmd = cmd;  // a command of the family entered (a combo's next swing too): its press is confirmed
            if (gates.Enter(n, use, now_ms) != 0 && h.use_given_ms == 0) h.use_given_ms = now_ms;
        }
        if (h.use_fallback) {
            h.use_cmd = cmd;
        } else if (h.use_given_ms == 0) {
            h.use_fallback = true;  // no press of theirs waited for it: their donor, as before
            ++h.use_fallbacks;
            gates.Leave(n);
        } else if (!h.use_matched && g_live_own[n].load(std::memory_order_relaxed) == u) {
            h.use_matched = true;
            ++h.use_matches;
            live = true;
        } else if (!h.use_matched && now_ms - h.use_given_ms > kLiveUseMatchMs) {
            // Their real Player did not do it here (a wall, no room, another state): their donor for this use.
            h.use_fallback = true;
            ++h.use_fallbacks;
            gates.Leave(n);
            auto& misses = h.use_misses[u];
            misses.push_back(now_ms);
            misses.erase(std::remove_if(misses.begin(), misses.end(),
                                        [now_ms](std::uint64_t at) { return now_ms - at > kLiveUseMissWindowMs; }),
                         misses.end());
            if (misses.size() >= kLiveUseMisses) {
                h.uses_off |= static_cast<std::uint16_t>(1u << u);
                misses.clear();
                notes_.push_back("live use: P" + std::to_string(n) + " family " + ni::UseName(use) + " off until the "
                                 "scene changes (" + std::to_string(kLiveUseMisses) + " mismatches in " +
                                 std::to_string(kLiveUseMissWindowMs / 1000) + " s): their donor shows it");
            }
        } else {
            live = true;  // matched, or still within kLiveUseMatchMs of the press
        }
    }
    // U3 (N-U4's count, AimWatch): this player's real Player aims live now.
    if (n < 32) {
        if (live && ni::Shoots(use)) {
            ni::AimingCopies().fetch_or(1u << n, std::memory_order_relaxed);
        } else {
            ni::AimingCopies().fetch_and(~(1u << n), std::memory_order_relaxed);
        }
    }
    // The 5 s line per player, only when something happened.
    // U4: the copy feel the guard refused (any copy's; counted for the player whose armed use is live now).
    const std::uint32_t felt = ni::FeelRefused().exchange(0, std::memory_order_relaxed);
    if (live && ni::Armed(use)) h.use_feel += felt;
    const ni::ConfirmGate::Counts c = gates.TakeCounts(n);
    for (std::size_t i = 0; i < h.use_given.size(); ++i) h.use_given[i] += c.given[i];
    h.use_dropped += c.dropped;
    if (h.use_line_ms == 0) h.use_line_ms = now_ms;
    if (now_ms - h.use_line_ms >= 5000) {
        std::uint32_t given = 0;
        for (std::size_t i = 1; i < h.use_given.size(); ++i) given += h.use_given[i];
        if (given != 0 || h.use_dropped != 0 || h.use_fallbacks != 0 || h.use_feel != 0) {
            std::string off;
            for (unsigned i = 1; i < ni::kUseCount; ++i) {
                if ((h.uses_off & (1u << i)) != 0) off += (off.empty() ? "" : ", ") + std::string(ni::UseName(static_cast<ni::Use>(i)));
            }
            std::string by;
            for (unsigned i = 1; i < ni::kUseCount; ++i) {
                by += (i == 1 ? "" : ", ") + std::string(ni::UseName(static_cast<ni::Use>(i))) + " " +
                      std::to_string(h.use_given[i]);
            }
            notes_.push_back("live use: P" + std::to_string(n) + " given " + std::to_string(given) + " edges (" + by +
                             "), dropped " + std::to_string(h.use_dropped) + " unconfirmed, matched " +
                             std::to_string(h.use_matches) + ", donor fallbacks " + std::to_string(h.use_fallbacks) +
                             ", copy feel refused " + std::to_string(h.use_feel) + " (family off: " +
                             (off.empty() ? "none" : off) + ")");
        }
        h.use_line_ms = now_ms;
        h.use_given = {};
        h.use_dropped = h.use_matches = h.use_fallbacks = h.use_feel = 0;
    }
    return live;
}

bool Planner::IsNativeMoveCommand(std::string_view name) {
    // The commands the game's Player plays by itself from the stick and where it stands (coop_puppet.h).
    for (const std::string_view m : kNativeMoveCommands) {
        if (name == m) return true;
    }
    return name.empty();
}

std::uint64_t Planner::LookKey(const Remote& r) {
    std::uint64_t h = 1469598103934665603ull;  // FNV-1a
    const auto byte = [&h](std::uint8_t b) { h = (h ^ b) * 1099511628211ull; };
    const auto text = [&](const std::optional<std::string>& s) {
        byte(s ? 1 : 0);
        if (s) {
            for (char c : *s) byte(static_cast<std::uint8_t>(c));
            byte(0);
        }
    };
    byte(r.adult ? 1 : 0);
    byte(static_cast<std::uint8_t>(r.character));  // (G4: each character's real Player is a look of its own)
    byte(static_cast<std::uint8_t>(r.character >> 8));
    byte(r.color ? 1 : 0);
    for (int i = 0; i < 4; ++i) byte(static_cast<std::uint8_t>(r.color.value_or(0) >> (8 * i)));
    text(r.tunic_copy);
    byte(r.look_copy ? 1 : 0);
    for (int i = 0; i < 8; ++i) byte(static_cast<std::uint8_t>(r.look_copy.value_or(0) >> (8 * i)));
    for (const auto& g : r.gear) text(g);
    return h;
}

std::string Planner::ActorFor(bool adult, std::optional<std::uint32_t> color, std::uint16_t character,
                              const std::optional<std::string>& tunic_copy, bool native, bool pvp,
                              const std::optional<CoopSkins::Value>& skin) const {
    if (!settings_.actor.empty()) {
        return settings_.actor;
    }
    // design-no-pack-visible-players-0143: an age this game shows by the game's own PouchPlayer_<Age>
    // (Director::StandInAges: CoopStandIn::Decide). Never a twin, a quiet copy or a colour: it is not a pack actor.
    if ((standin_ages_ & (adult ? 2u : 1u)) != 0) {
        return CoopStandIn::ActorFor(adult);
    }
    // Issue 150: in a scene with stealth guards, the quiet copy (PlannerSettings::quiet_scenes).
    // Everywhere when the runtime cannot make a perceived puppet safe (PlannerSettings::quiet_everywhere).
    const bool quiet = settings_.quiet_everywhere ||
                       std::find(settings_.quiet_scenes.begin(), settings_.quiet_scenes.end(), scene_) !=
                           settings_.quiet_scenes.end();
    // Row 11: the real Player only where guards cannot see it (a real Player is never a quiet copy).
    // Row 469 step 9: with PvP on for them (`pvp`) the copy really made is the name's _Pvp twin (Plan's twins), and
    // that is the name a refusal puts on the failed list (Director::TunicFails): either failing falls back.
    const auto works = [this, pvp](const std::string& name) {
        const auto failed = [this](const std::string& n) {
            return std::find(failed_tunics_.begin(), failed_tunics_.end(), n) != failed_tunics_.end();
        };
        // fix-character-puppet-refused-0152: a dropped lift is shown on its no-lift twin (Plan's twins): that twin
        // failing too is this body's failure.
        const std::string shown = pvp ? CoopPvpNative::PvpActor(name) : name;
        if (std::find(failed_lifts_.begin(), failed_lifts_.end(), shown) != failed_lifts_.end() &&
            failed(NoLiftActor(shown))) {
            return false;
        }
        return !failed(name) && !(pvp && failed(shown));
    };
    // design-custom-models-0145: the custom model they wear, when THIS pack has the same files (the same hash): its real
    // Player copy CoopNative_<Age>_Skin_<id> where a real Player may be (phase 3: the pack made one, a model-only model
    // with Link's skeleton; with PvP on its _Pvp twin must be listed and work, as a character's), else its skin puppet
    // (its quiet copy where guards are). A refused create puts it on the failed list (FailedTunics, as a colour's):
    // then the next one down, at last the puppet it would be without the model.
    if (skin && !settings_.skins.empty()) {
        if (const CoopSkins::PackSkin* s = CoopSkins::Find(settings_.skins, *skin, adult)) {
            if (settings_.native_player && native && !quiet) {
                const std::string name = CoopNativePlayer::NativeSkinFor(adult, s->id);
                const std::string shown = pvp ? CoopPvpNative::PvpActor(name) : name;
                if (std::binary_search(settings_.native_skins.begin(), settings_.native_skins.end(), shown) &&
                    works(shown)) {
                    return name;
                }
            }
            std::string name = adult ? s->adult : s->child;
            if (quiet) name = QuietActor(name);
            if (works(name)) {
                return name;
            }
        }
    }
    if (settings_.native_player && native && !quiet) {
        if (character == 0) {
            return CoopNativePlayer::RemoteActorFor(adult);  // G2: the pack's CoopNative_<Age>
        }
        // G4: their character's real Player when this pack made it (and it did not fail here: Director::NativeFails);
        // else the character's puppet below, as before G4 (never Link's real Player for another mesh).
        // g4-charsel-step2-r: with PvP on for them (`pvp`) the body shown is its twin CoopNative_<Age>_C<nnn>_Pvp
        // (Plan's twins: CoopPvpNative::PvpActor), so that twin is the one the pack must list and that must work; a
        // pack without it shows the character's puppet (its _Pvp copy), as an older pack does for Link.
        if (const auto file = settings_.character_files.find(character); file != settings_.character_files.end()) {
            const std::string name = CoopNativePlayer::NativeCharacterFor(adult, file->second);
            const std::string shown = pvp ? CoopPvpNative::PvpActor(name) : name;
            if (!name.empty() &&
                std::binary_search(settings_.native_characters.begin(), settings_.native_characters.end(), shown) &&
                works(shown)) {
                return name;
            }
        }
    }
    const auto named = [quiet](std::string name) { return quiet ? QuietActor(name) : name; };
    const std::string plain = adult ? "CoopPuppet_Adult" : "CoopPuppet_Child";
    // The character they picked in the Character Select mod, when this pack has its puppet (and it did not
    // fail, as a colour's): before the colours, since the character's own model has its own clothes.
    // The number is the sender's pick, the mod's id of the character; this pack's own map gives its file.
    const auto file = settings_.character_files.find(character);
    const std::string picked =
        file == settings_.character_files.end() ? std::string{} : CharacterActor(adult, file->second);
    if (!picked.empty()) {
        std::string name = named(picked);
        if (std::binary_search(settings_.character_actors.begin(), settings_.character_actors.end(), name) &&
            works(name)) {
            return name;
        }
    }
    if (settings_.tunics && (color || tunic_copy)) {
        // (0.11.9: the copy given to this player, repainted in their exact colour; else the one nearest)
        const std::string_view tunic = tunic_copy ? std::string_view(*tunic_copy) : CoopColors::TunicOf(*color);
        if (!tunic.empty()) {
            std::string name = named(plain + '_' + std::string(tunic));
            if (works(name)) {
                return name;
            }
        }
    }
    // The plain puppet wears your own colour (PlannerSettings::green_puppet):
    // a green player, tunics off, or a colour that failed get the green one.
    if (settings_.green_puppet) {
        std::string green = named(plain + "_Green");
        if (works(green)) {
            return green;
        }
    }
    return named(plain);
}

// Row 317 safety net (lift-create-0121-2). 0.13.0 rc1: every create of a young copy with the lift pieces was
// dropped by the game (state 4, reports/puppets-missing-0121.md), so the other player's Link never showed. Should a
// pack's lifting copy still be dropped, its no-lift twin (built beside it with liftable=None) is used after
// kLiftDropsFallback drops in a row, before the actor was ever taken: other players' Links never go missing for it.
void Director::LiftDropped(const std::string& actor, const std::string& who) {
    if (IsNoLiftActor(actor) || lift_taken_.count(actor) != 0 ||
        !std::binary_search(no_lift_actors_.begin(), no_lift_actors_.end(), NoLiftActor(actor))) {
        return;
    }
    if (++lift_drops_[actor] != kLiftDropsFallback) {
        return;
    }
    bool first = false;
    {
        std::lock_guard lock(tunic_mutex_);
        first = lift_failed_.insert(actor).second;
    }
    if (first) {
        Say(who + ": young puppet: lift pieces dropped " + std::to_string(kLiftDropsFallback) + "x -> no-lift twin (" +
            actor + " -> " + NoLiftActor(actor) + "; lifting this player is off for the session)");
    }
}

bool Director::DroppedInScene(const std::string& actor, const std::string& who) {
    if (++drops_here_[actor] < kDropsHere) return false;
    {
        std::lock_guard lock(tunic_mutex_);
        if (!dropped_here_.insert(actor).second) return false;
    }
    Say(who + ": " + actor + " dropped by the game " + std::to_string(kDropsHere) + "x in a row in '" + input_.scene +
        "' (state 4: the game does not make it here now): the next body down until our next scene load");
    return true;
}

// Row 7 (puppet-carry-0121). 0.13.0 rc1 put Ruto's carried pose on every young copy and the game dropped each one's
// create: its retargeted clips had no skeleton (now in the pack, asb_carry.RUTO_SKELETON). The pose is on twins of
// their own now, and should the game still not make one (before any was made), every player is shown on the plain
// copy for the rest of the session: nobody goes missing for it, and a carried Link plays Link's own Eaten.
void Director::CarryFails(const std::string& actor, const std::string& who, const std::string& why) {
    if (!IsCarryActor(actor) || carry_made_ || carry_off_.exchange(true)) {
        return;
    }
    Say(who + ": young puppet: carry twin " + actor + " " + why + " -> the plain copies (a carried player plays " +
        "Link's own Eaten) for the session");
}

void Director::TunicFails(const std::string& actor, const std::string& why) {
    std::lock_guard lock(tunic_mutex_);
    if (tunic_failed_.insert(actor).second) {
        Say(actor + " " + why +
            (IsOwnLookPuppet(actor) ? "; that character or model shows as its colour's or the plain puppet from now on"
                                    : "; that colour shows as the plain puppet from now on"));
    }
}

bool Director::IsOwnLookPuppet(std::string_view actor) {
    return IsCharacterActor(actor) || (IsTunicActor(actor) && actor.find("_Skin_") != std::string_view::npos);
}

int Director::OwnLookRefusals(const std::string& actor) const {
    // (a carry twin only while the pose is known to work: before that CarryFails turns it off at the same count)
    if (IsCarryActor(actor) && carry_made_) return kRefusedFast;
    if (lift_taken_.count(actor) != 0) return kRefusedTunicFallback;  // (it works here: a passing refusal is waited out)
    std::lock_guard lock(tunic_mutex_);
    return own_look_fails_.count(actor) != 0 ? kRefusedFast : kRefusedTunicFallback;
}

void Director::OwnLookFails(const Slot& slot, const std::string& why) {
    const std::string& actor = slot.actor_name;
    own_look_timeouts_.erase({actor, slot.number});  // (the next try counts its own from 0)
    std::lock_guard lock(tunic_mutex_);
    if (!tunic_failed_.insert(actor).second) return;
    // One the game made this session is known to work: its failures (a slow load, no memory in a heavy scene) never
    // reach the session's limit, so it always comes back at a zone load.
    const bool made_before = lift_taken_.count(actor) != 0;
    int& fails = own_look_fails_[actor];
    if (!made_before || fails < kNativeStrikes - 1) ++fails;
    Say("P" + std::to_string(slot.number) + " " + actor + " " + why + "; " +
        (IsCarryActor(actor)       ? "it shows as its copy without the carried pose "
         : IsCharacterActor(actor) ? "that character shows as its colour's or the plain puppet "
                                   : "that custom model shows as the player's puppet without it ") +
        (made_before               ? std::string("until our next zone load (the game made it earlier this session)")
         : fails >= kNativeStrikes ? "for the rest of the session (" + std::to_string(fails) + " failures)"
                                 : "until our next zone load (failure " + std::to_string(fails) + " of " +
                                       std::to_string(kNativeStrikes) + " this session)"));
}

// G4: a character's real Player that fails (not made, refused, a failed probe, does not follow) ends only that copy:
// it goes on the failed list the planner reads (FailedTunics -> Planner::ActorFor's works), so that character is its
// puppet from now on and every other real Player stays. Link's real Player failing ends them all, as before.
// Row 405 (coop_native_keep.h): a live real Player, read at `at`, kept on its player's place: nudged on the ground
// plane past the dead band; past kNativeFarM the nudge goes on and it is put there only after kFarWaitMs past it,
// or at once past kFarNowM (design-native-keep-patience-0142). `want` is their place taken to
// this frame by its velocity, as their puppet is drawn (coop_follow.h: at most kAheadMaxMs ahead). A nudge writes
// the place only (its own facing stays) and owes the game's setter like any move.
void Director::NativeKeep(Slot& slot, Guest& guest, const Vec3& at, const Target& t, std::uint64_t now_ms) {
    // fix-native-player-far-fallback-0144: their input frames seen each live frame (a count that moved: on time now)
    const auto input_age = NativeInputAge(slot.number, now_ms);
    // PLAYER CARRY (carry-fable-6; owner rc0130-cand 897ffd877: "When being held, the puppet doesn't move but the
    // nametag does ... Jumping updates the puppet position on the held player's screen. Moving around does not").
    // carry-hold-rc13 left a real Player whose Lifter holds a carried player (our real Link, or a third game's donor)
    // to its own stick and the game: no put of ours, for fear the game drops what a moved holder holds. Its stick
    // does not move it in a carry (owner A 5378..5900: it read (-119.15, 96.71, 59.56) to the centimetre for 300+
    // frames while its player walked 8.3 m, moved there only by the jump's put below, stood again, then 21 m by the
    // next jump's), and those two puts, 8.3 m and 21 m in one frame, did not end the hold (it held 900 frames, to the
    // throw; the drops of rc13 were the Liftable's offered bit, fixed in 5944f68d8). So for the whole of a player
    // carry it is put on its player's place and facing every frame, on the ground as in the air: it, what its Lifter
    // holds and the facing its Lifter throws along are its player's 1:1. Gravity: its own on the ground, 0 in the
    // air (NativeGravity, as before). This is the one writer of that holder's place and facing.
    Vec3 want = t.position;
    if (t.velocity && input_.made_ms != 0 && now_ms > input_.made_ms) {
        const double ahead_s =
            static_cast<double>(std::min<std::uint64_t>(now_ms - input_.made_ms, CoopFollow::kAheadMaxMs)) / 1000.0;
        for (std::size_t i = 0; i < 3; ++i) want[i] += (*t.velocity)[i] * static_cast<float>(ahead_s);
    }
    // JUMP (CoopNativeKeep::InAir; owner rc0130-cand 7c3cbe93f "when I jump on my screen, the puppet doesn't jump"):
    // a real Player that holds something is shown whatever its player plays, with no button and a keep on the ground
    // plane only (none in a player carry), so it stayed on the floor through its player's jump, ledge hop or fall.
    // While their command is an air one (a real Player is live through one only as a holder: Planner third_lifter;
    // any other is parked at once), or it holds and is far off their height: put on their whole place each frame
    // (gravity 0 in NativeGravity), so it and what its Lifter holds rise, fall and land with them. This is the one
    // writer of a holder's place in the air; on the ground the rules below stand for an object's holder, and a
    // player's holder is put the same way there (above).
    const bool holding = (slot.third_carried != 0 && slot.third_last_held) ||
                         (slot.object_actor != 0 && slot.object_last_held);
    const float dy = want[1] - at[1];
    const bool air = CoopNativeKeep::InAir(slot.native_air, t.anim && CoopNativeKeep::AirCommand(t.anim->name),
                                           holding, dy, t.velocity ? (*t.velocity)[1] : 0.0f);
    if (air != slot.native_air) {
        slot.native_air = air;
        char buf[160];
        std::snprintf(buf, sizeof(buf),
                      air ? " real Player in the air with its player (%.2f m off their height): put on their place "
                            "each frame, gravity 0"
                          : " real Player down with its player again (%.2f m off): its own gravity",
                      static_cast<double>(dy));
        Say("P" + std::to_string(slot.number) + buf);
    }
    const bool player_carry = slot.third_carried != 0 && slot.third_last_held;
    if (CoopNativeKeep::WholePut(air, player_carry)) {
        // (their facing too: in the air its own stick turns it little or not at all, and the ground keep's facing
        // rule never runs here; the put-at-once below writes both the same way)
        Pose(slot, guest, want, &t.rotation, now_ms);
        slot.body_move = true;
        // (a player carry on the ground: the ground keep starts from a fresh frame after it, no nudge from now)
        slot.native_keep_ms = air ? now_ms : 0;
        slot.native_far_ms = 0.0;
        slot.native_far = 0;
        if (air) slot.native_keep_meter.Air(dy);
        if (player_carry) slot.native_keep_meter.Carry(CoopNativeKeep::Distance(at, want));
        if (const auto line = slot.native_keep_meter.Step(CoopNativeKeep::Keep{}, now_ms)) {
            Say("P" + std::to_string(slot.number) + " " + *line);
        }
        return;
    }
    const double dt_ms = slot.native_keep_ms != 0 && now_ms > slot.native_keep_ms
                             ? static_cast<double>(now_ms - slot.native_keep_ms)
                             : 0.0;
    slot.native_keep_ms = now_ms;
    const CoopNativeKeep::Keep k = CoopNativeKeep::Step(at, want, dt_ms, kNativeFarM, slot.native_far_ms);
    slot.native_far_ms = k.far_ms;
    if (k.kind == CoopNativeKeep::Kind::snap) {
        Pose(slot, guest, t.position, &t.rotation, now_ms);
        slot.body_move = true;
        // fix-native-player-far-fallback-0144: a put-back counts only with their input and place on time; one from
        // the network (late input or samples) or a jump of their place is put there all the same, not counted.
        const auto counts = CoopNativeKeep::PutCounts(k, t.sample_age_ms, input_age);
        char what[200];
        std::snprintf(what, sizeof(what), "%.2f m off; their newest sample %s ms old, their input %s ms old",
                      static_cast<double>(k.gap),
                      t.sample_age_ms ? std::to_string(*t.sample_age_ms).c_str() : "?",
                      input_age ? std::to_string(*input_age).c_str() : "(none yet) ?");
        if (counts != CoopNativeKeep::Count::counts) {
            slot.native_far = 0;
            if (!slot.native_far_excused) {
                slot.native_far_excused = true;  // (once until a frame under kNativeFarM or a counted put-back)
                Say("P" + std::to_string(slot.number) + " real Player put back on their place, not counted as a stray (" +
                    CoopNativeKeep::CountText(counts) + "; " + what + ")");
            }
        } else {
            slot.native_far_excused = false;
            if (++slot.native_far >= kNativeFarPuts) {
                slot.native_far = 0;  // (review-0144-j: one failure a run: each NativeFails is a strike of that player)
                NativeFails(slot, "does not follow its player's input (put back " + std::to_string(kNativeFarPuts) +
                                       "x in a row with their input and place on time, each after " +
                                       std::to_string(static_cast<int>(CoopNativeKeep::kFarWaitMs)) + " ms past " +
                                       "1.5 m; the last " + what + ")");
            }
        }
    } else {
        // (a wait past kNativeFarM is no frame under it: the put-backs in a row go on counting)
        if (k.far_ms <= 0.0) slot.native_far = 0, slot.native_far_excused = false;
        // design-native-copies-default-0144 facing phase (CoopNativeKeep::FaceStep): standing, it turns toward their
        // facing past a dead band; written with the place as the holder path does (Pose place+facing).
        CoopNativeKeep::Face face;
        if (Mat3 rows{}; t.anim && ReadValue(guest, slot.actor + addr::kActorRotation, rows)) {
            const bool fresh = !t.sample_age_ms || *t.sample_age_ms <= CoopNativeKeep::kFreshMs;
            face = CoopNativeKeep::FaceStep(rows, t.rotation, dt_ms, CoopNativeKeep::StandCommand(t.anim->name), fresh);
        }
        if (face.turn) slot.native_keep_meter.Faced(face.off_deg);
        if (k.kind == CoopNativeKeep::Kind::nudge || face.turn) {
            Pose(slot, guest, k.kind == CoopNativeKeep::Kind::nudge ? k.to : at, face.turn ? &face.to : nullptr, now_ms);
            slot.body_move = true;
        }
    }
    if (const auto line = slot.native_keep_meter.Step(k, now_ms)) {
        Say("P" + std::to_string(slot.number) + " " + *line);
    }
}

std::optional<std::uint64_t> Director::NativeInputAge(std::uint8_t number, std::uint64_t now_ms) {
    if (number >= input_heard_.size()) return std::nullopt;
    const std::uint32_t heard = NativeInputHeardCount(number);
    if (heard == 0) {
        input_heard_[number] = 0;
        return std::nullopt;
    }
    if (heard != input_heard_[number] || input_heard_ms_[number] == 0) {
        input_heard_[number] = heard;
        input_heard_ms_[number] = now_ms != 0 ? now_ms : 1;
    }
    return now_ms > input_heard_ms_[number] ? now_ms - input_heard_ms_[number] : 0;
}

void Director::NativeFails(const Slot& slot, const std::string& why) {
    // (its timeouts were that copy's: the next try counts its own from 0, kNativeTimeouts; before, Link's real Player
    // kept the count at kNativeTimeouts, so a retried one never failed by '==' again)
    if (slot.number < native_timeouts_.size()) native_timeouts_[slot.number] = 0;
    if (!CoopNativePlayer::IsNativeOwnModel(slot.actor_name)) {
        NativeFailed(slot.number, why);
        return;
    }
    // fix-carry-refused-custom-models-0144: that character's puppet only until our next zone load (RetryNativeCharacters),
    // so a custom character is carriable again there (the carrier needs its real Player here: CanHold).
    const std::uint8_t strikes = NativeCharacterFailed(slot.number, slot.actor_name + " " + why);
    std::lock_guard lock(tunic_mutex_);
    auto& fails = native_character_fails_[slot.actor_name];
    fails = std::max<int>(fails, strikes);
    if (tunic_failed_.insert(slot.actor_name).second) {
        Say("P" + std::to_string(slot.number) + " " + slot.actor_name + " " + why +
            "; that character shows as its puppet " + NativeRetryText(slot.number) + " (the other real Players stay)");
    }
}

void Director::RetryNativeCharacters(bool all) {
    std::lock_guard lock(tunic_mutex_);
    for (auto it = native_character_fails_.begin(); it != native_character_fails_.end();) {
        if (!all && it->second >= kNativeStrikes) {
            ++it;
            continue;
        }
        if (tunic_failed_.erase(it->first) != 0) {
            Say(it->first + " (a character's real Player) tried again" +
                std::string(all ? " (a new session)" : " (our zone loaded)"));
        }
        it = native_character_fails_.erase(it);
    }
    // fix-character-puppet-refused-0152: the characters' and custom models' puppets too. Their counts stay until a new
    // session (OwnLookFails: kNativeStrikes failures; a second try is given up sooner, OwnLookRefusals).
    for (const auto& [actor, fails] : own_look_fails_) {
        if ((all || fails < kNativeStrikes) && tunic_failed_.erase(actor) != 0) {
            Say(actor + " (a character's or custom model's puppet) tried again" +
                std::string(all ? " (a new session)" : " (our zone loaded)"));
        }
    }
    if (all) {
        own_look_fails_.clear();
        own_look_timeouts_.clear();
    }
}

namespace {

std::once_flag g_once;
std::atomic<bool> g_configured = false;
std::unique_ptr<Director> g_director;
std::unique_ptr<Planner> g_planner;  // the present thread only
// design-forms-native-463 P1 (b): SetFormed's players (CoopFormCopiesGame::HideLinkOf), and those said hidden.
std::mutex g_formed_mutex;
std::set<std::uint8_t> g_formed;      // (g_formed_mutex)
std::set<std::uint8_t> g_formed_said;  // the present thread only
// Seen lines (#86): why each remote player was last hidden or held here ("" shown). The present thread only.
std::map<std::uint8_t, std::string> g_seen_away;

// Each remote player's newest animation, from the network thread.
struct Received {
    Anim anim;
    std::uint32_t serial = 0;
    std::optional<coop::protocol::AsVars> as_vars;  // row 307
};
std::mutex g_anim_mutex;
// One entry per player number, 0 (unused) to kMaxPlayers (up to 16 players).
constexpr std::size_t kNumbers = std::size_t{coop::protocol::kMaxPlayers} + 1;
// jitter-3: by their sample time, taken at presence's shown time (coop_follow.h Delayed).
std::array<CoopFollow::Delayed<Received>, kNumbers> g_anims;  // by player number; guarded
std::array<std::uint32_t, kNumbers> g_anim_serials{};         // the same; guarded
// design-sync-smoothness-0152 P2: each player's newest PLAYER_SAMPLE whose shield state was taken; guarded.
std::array<coop::protocol::SampleTime, kNumbers> g_shield_at{};
std::array<Gear, kNumbers> g_gear;                         // the same; guarded
std::array<std::optional<std::uint8_t>, kNumbers> g_drawn;  // the same; guarded
std::array<std::optional<std::uint8_t>, kNumbers> g_lit;    // the same; guarded (issue 248)
std::array<std::optional<std::uint32_t>, kNumbers> g_look;  // the same; guarded (design-trial-weapon-looks-0144 P3)
std::array<std::optional<std::int32_t>, kNumbers> g_item;   // the same; guarded (design-carry-slot P3a)
std::array<CoopRogueAura::Kinds, kNumbers> g_aura{};         // the same; guarded (design-trial-upgrade-aura-0144 P2)
std::array<std::optional<std::uint32_t>, kNumbers> g_color; // the same; guarded
std::array<bool, kNumbers> g_equip_heard{};   // their PLAYER_EQUIP came (g_color says their colour); guarded
std::optional<std::uint32_t> g_own_color;                    // ours; guarded
std::array<CoopPuppetSound::Wanted, kNumbers> g_ocarina;  // the same; guarded (issue 152)
std::array<std::vector<CoopPuppetSound::LongEvent>, kNumbers> g_ocarina_sounds;  // the same; guarded (OCARINA_SOUND)
std::array<std::vector<CoopLinkSound::Sound>, kNumbers> g_sounds;  // the same; guarded (LINK_SOUND)
CoopEmote::Holds g_emotes;                                  // guarded (EMOTE, coop_emote.h)
std::array<std::uint32_t, kNumbers> g_emote_serials{};      // goes up with each EMOTE; guarded
std::array<std::uint32_t, kNumbers> g_emote_logged{};       // the serial last logged as played; guarded, reset with a new session
constexpr std::uint32_t kEmoteSerialBase = 0x80000000u;     // apart from the samples' serials

} // namespace

namespace {
std::mutex g_tunic_copies_mutex;
std::map<std::uint8_t, std::string> g_tunic_copies;   // guarded by g_tunic_copies_mutex
}  // namespace

void SetTunicCopies(std::map<std::uint8_t, std::string> copies) {
    std::lock_guard lock(g_tunic_copies_mutex);
    g_tunic_copies = std::move(copies);
}

std::optional<std::string> TunicCopyOf(std::uint8_t number) {
    std::lock_guard lock(g_tunic_copies_mutex);
    const auto it = g_tunic_copies.find(number);
    return it == g_tunic_copies.end() ? std::nullopt : std::optional<std::string>(it->second);
}

std::optional<std::string> ArmorOf(std::uint8_t number) {
    std::lock_guard lock(g_anim_mutex);
    return number < g_gear.size() ? g_gear[number][kGearArmor] : std::nullopt;
}

std::optional<std::uint32_t> PlayerColor(std::uint8_t number) {
    std::lock_guard lock(g_anim_mutex);
    return number < g_color.size() ? g_color[number] : std::nullopt;
}

bool EquipHeard(std::uint8_t number) {
    std::lock_guard lock(g_anim_mutex);
    return number < g_equip_heard.size() && g_equip_heard[number];
}

void SetOwnColor(std::optional<std::uint32_t> rgb) {
    std::lock_guard lock(g_anim_mutex);
    g_own_color = rgb;
}

std::optional<std::uint32_t> OwnColor() {
    std::lock_guard lock(g_anim_mutex);
    return g_own_color;
}

std::uint32_t NameColor(std::uint8_t number, std::uint8_t self) {
    return (number == self ? OwnColor() : PlayerColor(number))
        .value_or(coop::protocol::slot_color(number));
}

void OnEvent(const coop::net::Event& event) {
    if (!g_configured) {
        return;
    }
    using coop::net::EventKind;
    // fix-twinrova-reenter-charge-0152 (coop_boss_shield.h): who can finish a Mirror Shield cycle.
    if (event.kind == EventKind::disconnected) {
        CoopBossShield::TheTable().Clear();
    } else if (event.kind == EventKind::player_left) {
        CoopBossShield::TheTable().Forget(event.player);
    } else if (event.kind == EventKind::player_status) {
        CoopBossShield::TheTable().SetStatus(event.player, event.status_flags);
    } else if (const auto* dbno = std::get_if<coop::protocol::DbnoStatus>(&event.message);
               event.kind == EventKind::message && dbno != nullptr) {
        CoopBossShield::TheTable().SetDown(dbno->player_number, dbno->state != coop::protocol::DbnoState::up);
    }
    if (g_director && (event.kind == EventKind::disconnected || event.kind == EventKind::welcomed ||
                       event.kind == EventKind::reconnected)) {
        g_director->ResetNativeTimeouts(~0u);   // a new session: every player's count from 0
    } else if (g_director && (event.kind == EventKind::player_joined || event.kind == EventKind::player_left) &&
               event.player < 32) {
        g_director->ResetNativeTimeouts(1u << event.player);   // that player's session starts again
    }
    if (event.kind == EventKind::disconnected) {
        std::lock_guard lock(g_anim_mutex);
        g_anims = {};
        g_shield_at = {};
        g_gear = {};
        g_drawn = {};
        g_lit = {};
        g_look = {};
        g_item = {};
        g_aura = {};
        g_color = {};
        g_equip_heard = {};
        g_ocarina = {};
        g_ocarina_sounds = {};
        g_sounds = {};
        g_emotes.ClearAll();
        g_emote_serials = {};
        g_emote_logged = {};
    } else if (event.kind == EventKind::player_left && event.player < g_anims.size()) {
        std::lock_guard lock(g_anim_mutex);
        g_anims[event.player].Clear();
        g_shield_at[event.player] = {};
        g_gear[event.player] = {};
        g_drawn[event.player].reset();
        g_lit[event.player].reset();
        g_look[event.player].reset();
        g_item[event.player].reset();
        g_aura[event.player] = 0;
        g_color[event.player].reset();
        g_equip_heard[event.player] = false;
        g_ocarina[event.player] = {};
        g_ocarina_sounds[event.player].clear();
        g_sounds[event.player].clear();
        g_emotes.Clear(event.player);
    } else if (event.kind == EventKind::player_equip && event.player != 0 &&
               event.player < g_gear.size()) {
        const auto& e = event.equipment;
        g_director->Note("P" + std::to_string(event.player) + " PLAYER_EQUIP: weapon '" +
                         e.weapon.value_or("?") + "', shield '" + e.shield.value_or("?") + "', held '" +
                         e.held.value_or("?") + "', slots 0 '" + e.weapon_slot.value_or("?") +
                         "' 1 '" + e.sub_weapon.value_or("?") + "' 2 '" +
                         e.third_weapon.value_or("?") + "' 5 '" + e.tool.value_or("?") + "' 6 '" +
                         e.sub_tool.value_or("?") + "', hand '" + e.hand.value_or("?") + "'" +
                         (e.lit ? ", lit " + std::to_string(*e.lit) : std::string()) +
                         (e.look ? ", look " + std::to_string(*e.look) : std::string()) +
                         (e.item ? ", item " + std::to_string(*e.item) : std::string()) +
                         (e.aura.value_or(0) != 0 ? ", aura " + std::to_string(*e.aura) : std::string()));
        std::lock_guard lock(g_anim_mutex);
        g_gear[event.player] = GearOf(e);
        g_drawn[event.player] = e.drawn;
        g_lit[event.player] = e.lit;
        g_look[event.player] = e.look;
        if (e.item) g_item[event.player] = e.item;   // (left out: an older sender, or not read: kept)
        g_aura[event.player] = e.aura.value_or(0);   // (left out: an older sender: none)
        g_color[event.player] = e.color;
        g_equip_heard[event.player] = true;
    } else if (const auto* note = std::get_if<coop::protocol::OcarinaNote>(&event.message);
               event.kind == EventKind::message && note != nullptr) {
        if (note->player_number == 0 || note->player_number >= g_ocarina.size()) {
            return;
        }
        const auto now_ms = static_cast<std::uint64_t>(
            std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::steady_clock::now().time_since_epoch())
                .count());
        std::lock_guard lock(g_anim_mutex);
        auto& w = g_ocarina[note->player_number];
        w = CoopPuppetSound::Wanted{note->note, w.serial + 1, now_ms};  // (at rest: phase 4's bend starts again)
    } else if (const auto* bend = std::get_if<coop::protocol::OcarinaBend>(&event.message);
               event.kind == EventKind::message && bend != nullptr) {
        // design-ocarina-songs-heard phase 4: the bend of the note that player holds; the note keeps its serial (not
        // started again). A bend with no note held is dropped: the next note starts at rest anyway.
        if (bend->player_number == 0 || bend->player_number >= g_ocarina.size()) {
            return;
        }
        std::lock_guard lock(g_anim_mutex);
        auto& w = g_ocarina[bend->player_number];
        if (w.note != 0) {
            w.pitch = bend->pitch;
            w.vibrato = bend->vibrato;
        }
    } else if (const auto* song = std::get_if<coop::protocol::OcarinaSound>(&event.message);
               event.kind == EventKind::message && song != nullptr) {
        // design-ocarina-songs-heard: a player's song played back. Only another game's player (a local co-op
        // player's is heard from this game itself), never a formed player's (their form's copy is shown).
        const std::uint8_t n = song->player_number;
        if (n == 0 || n > coop::protocol::kMaxPlayers || n >= g_ocarina_sounds.size()) {
            return;
        }
        {
            std::lock_guard lock(g_formed_mutex);
            if (g_formed.contains(n)) return;
        }
        const auto now_ms = static_cast<std::uint64_t>(
            std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::steady_clock::now().time_since_epoch())
                .count());
        std::lock_guard lock(g_anim_mutex);
        auto& queue = g_ocarina_sounds[n];
        if (queue.size() >= CoopPuppetSound::kLongQueueMax) queue.erase(queue.begin());
        queue.push_back(CoopPuppetSound::LongEvent{song->id, song->what, now_ms});
    } else if (const auto* enemy = std::get_if<coop::protocol::EnemySound>(&event.message);
               event.kind == EventKind::message && enemy != nullptr) {
        // build-sync-net-lanes-0144 P3: an owner's enemy sound, started on our copy of it (coop_enemy_sound.h).
        CoopEnemySound::Heard(*enemy, static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
                                          std::chrono::steady_clock::now().time_since_epoch())
                                          .count()));
    } else if (const auto* sound = std::get_if<coop::protocol::LinkSound>(&event.message);
               event.kind == EventKind::message && sound != nullptr) {
        if (sound->player_number == 0 || sound->player_number >= g_sounds.size()) {
            return;
        }
        const auto now_ms = static_cast<std::uint64_t>(
            std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::steady_clock::now().time_since_epoch())
                .count());
        // fix-puppet-voices-0152: their game sends their Link's sounds: their bodies here say no voice of their own.
        if (sound->piece == 0) CoopLinkSound::NoteVoiceRelayed(sound->player_number);
        QueueSound(sound->player_number, CoopLinkSound::Sound{sound->name, now_ms, false, false, sound->piece});
    } else if (const auto* effect = std::get_if<coop::protocol::LinkEffect>(&event.message);
               event.kind == EventKind::message && effect != nullptr) {
        // LINK_EFFECT (row 310): the same queue as the sounds, marked, played on the puppet's effect user.
        if (effect->player_number == 0 || effect->player_number >= g_sounds.size()) {
            return;
        }
        const auto now_ms = static_cast<std::uint64_t>(
            std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::steady_clock::now().time_since_epoch())
                .count());
        const bool end = (effect->flags & coop::protocol::kLinkEffectEnd) != 0;
        if (effect->piece != coop::protocol::kLinkEffectNavi) {  // row 316: her Navi's keys are not her Link's casts
            CoopLinkSound::NoteEffect(effect->player_number, effect->name, end, now_ms);
        }
        QueueSound(effect->player_number, CoopLinkSound::Sound{effect->name, now_ms, true, end, effect->piece});
    } else if (const auto* emote = std::get_if<coop::protocol::Emote>(&event.message);
               event.kind == EventKind::message && emote != nullptr) {
        // EMOTE (coop_emote.h): the puppet holds the emote's animation (Collect); a call is said by its Navi (coop_emote_body.h). An id this
        // build does not know is ignored.
        if (emote->player_number == 0 || emote->player_number >= g_sounds.size()) {
            return;
        }
        const auto now_ms = static_cast<std::uint64_t>(
            std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::steady_clock::now().time_since_epoch())
                .count());
        std::lock_guard lock(g_anim_mutex);
        if (!g_emotes.Start(emote->player_number, emote->id, now_ms)) {
            return;
        }
        ++g_emote_serials[emote->player_number];
        const CoopEmote::Def* def = CoopEmote::ById(emote->id);
        if (g_director) {
            g_director->Note("P" + std::to_string(emote->player_number) + " EMOTE received: '" +
                            (def != nullptr ? def->name : "?") + "'");
        }
    } else if (event.kind == EventKind::message) {
        const auto* sample = std::get_if<coop::protocol::PlayerSample>(&event.message);
        // fix-twinrova-0140 (coop_boss_shield.h): each player's Mirror Shield state, for our battle manager's query.
        // design-sync-smoothness-0152 P2: PLAYER_SAMPLE comes order-free: a late one never sets back the state.
        if (sample != nullptr && sample->player_number < g_shield_at.size()) {
            bool newest = false;
            {
                std::lock_guard lock(g_anim_mutex);
                coop::protocol::SampleTime& at = g_shield_at[sample->player_number];
                newest = !coop::protocol::late_stamp(sample->time, at);
                if (newest && sample->time.server_time_us != 0) {
                    at = sample->time;
                }
            }
            if (newest) {
                CoopBossShield::TheTable().Set(sample->player_number, sample->shield_state);
            }
        }
        if (sample == nullptr || !sample->animation || sample->player_number == 0 ||
            sample->player_number >= g_anims.size()) {
            return;
        }
        std::lock_guard lock(g_anim_mutex);
        const std::uint32_t serial = ++g_anim_serials[sample->player_number];
        g_anims[sample->player_number].Push(
            sample->time.server_time_us,
            Received{{sample->animation->name, sample->animation->frame, sample->animation->rate}, serial,
                     sample->as_vars});
    }
}

void Configure(PlannerSettings settings, bool verbose, Director::Log log) {
    std::call_once(g_once, [&] {
        g_director = std::make_unique<Director>(std::move(log), verbose, settings.debug_anim);
        g_director->SetCreateGate(CoopCreateGate::Shared());  // fix-create-oom-crash-0144: one gate with the fairies'
        g_main_director.store(g_director.get(), std::memory_order_relaxed);  // row 430 (ShownPlace)
        g_director->SetPoseCopy(true);
        g_director->SetAsVarsProbe(settings.as_vars_probe);
        g_director->SetDebugVoice(settings.debug_voice);
        g_director->SetCharacterApply(settings.character_apply, settings.character_apply_head);
        g_director->SetSoundLists(settings.sound_lists);
        g_director->SetNullReadsZero(settings.null_reads_zero);
        g_director->SetPerceived(settings.perceived && !settings.quiet_everywhere);
        g_director->SetBodyActors(settings.body_actors);
        g_director->SetNoLiftActors(settings.no_lift_actors);
        g_director->SetCarryActors(settings.carry_actors);
        g_director->SetOwnSkeletonActors(CoopSkins::OwnSkeletonActors(settings.skins));  // custom models P3 (N4)
        // docs/puppet.md, "Colour". LICHII_COOP_PUPPET_TINT: 0 to 1, or off.
        // The model tint darkens the whole Link (reports puppet-colors-2): off
        // unless asked for; the colour is the tunic (PlannerSettings::tunics).
        const char* tint = std::getenv("LICHII_COOP_PUPPET_TINT");
        g_director->SetTint(tint != nullptr ? CoopColors::StrengthFrom(tint) : 0.0f);
        g_planner = std::make_unique<Planner>(std::move(settings));
        g_configured = true;
    });
}

Director& TheDirector() {
    Configure({}, false, {});
    return *g_director;
}

Director::StandInNoticeState StandInNotice() {
    if (!g_configured || g_director == nullptr) return {false, false, true};  // (no puppets: names only, as before)
    return g_director->StandInNotice(SteadyMs());
}

void WatchGamePlaces(bool on) {
    g_watch_places.store(on);
    if (!on) {
        g_game_holds.store(0);
        g_third_lifters.store(0);
        g_third_lifted.store(0);
        g_our_carrier.store(0);
        for (auto& h : g_third_held_by) h.store(0);
        for (auto& h : g_carrier_here) h.store(0);  // row 511 G1
        for (auto& h : g_object_held) h.store(0);  // row 414 (g_object_native: each holder lets go, ObjectHoldCall)
        for (auto& h : g_bomb_held) h.store(0);    // row 414 step 2
        for (auto& h : g_bomb_in_hands) h.store(0);  // row 501 F3a
        g_bomb_real.store(0);
        std::lock_guard lock(g_places_mutex);
        g_places.clear();
    }
}

void SetGameHolds(std::uint8_t number) {
    g_game_holds.store(g_watch_places.load() ? number : 0);
}

void SetOurLinkLifts(bool lifts) {
    g_our_lifts_ms.store(lifts ? std::max<std::uint64_t>(SteadyMs(), 1) : 0, std::memory_order_relaxed);
}

std::optional<std::int32_t> OurLinkMainVerb() {
    const std::int32_t verb = g_our_main_verb.load(std::memory_order_relaxed);
    const std::uint64_t at = g_our_lift_ms.load(std::memory_order_relaxed);
    const std::uint64_t now = SteadyMs();
    if (verb < 0 || at == 0 || (now > at && now - at > kOurLiftStaleMs)) return std::nullopt;
    return verb;
}

std::optional<CoopLiftPlayer::OurLift> OurLinkLift() {
    const int lift = g_our_lift.load(std::memory_order_relaxed);
    const std::uint64_t at = g_our_lift_ms.load(std::memory_order_relaxed);
    const std::uint64_t now = SteadyMs();
    if (lift < 0 || at == 0 || (now > at && now - at > kOurLiftStaleMs)) {
        return std::nullopt;
    }
    return static_cast<CoopLiftPlayer::OurLift>(lift);
}

std::uint8_t GameHolds() {
    return g_game_holds.load();
}

OurLinkRead OurLinkLiftRead() {
    // Row 507 B (review-design-0137-rr N1): the lift and the throw from ONE director read, so a Put/LiftDrop that
    // clears the throw latch is never a 46 whose throw word went stale apart from its verb. A read that changed
    // under us (the director stored a new one): taken again.
    OurLinkRead r;
    for (int tries = 0; tries < 3; ++tries) {
        const std::uint64_t at = g_our_lift_ms.load(std::memory_order_acquire);
        const int lift = g_our_lift.load(std::memory_order_relaxed);
        const bool throws = g_our_throw.load(std::memory_order_relaxed);
        if (g_our_lift_ms.load(std::memory_order_acquire) != at) continue;
        const std::uint64_t now = SteadyMs();
        if (lift < 0 || at == 0 || (now > at && now - at > kOurLiftStaleMs)) return OurLinkRead{};
        r.lift = static_cast<CoopLiftPlayer::OurLift>(lift);
        r.throws = throws;
        return r;
    }
    return OurLinkRead{};  // (never settled: not read this frame)
}

bool OurLinkThrows() {
    const std::uint64_t at = g_our_lift_ms.load(std::memory_order_relaxed);
    const std::uint64_t now = SteadyMs();
    return at != 0 && (now <= at || now - at <= kOurLiftStaleMs) && g_our_throw.load(std::memory_order_relaxed);
}

void SetThirdCarries(std::uint32_t lifters, std::uint32_t lifted) {
    const bool on = g_watch_places.load();
    g_third_lifters.store(on ? lifters : 0, std::memory_order_relaxed);
    g_third_lifted.store(on ? lifted : 0, std::memory_order_relaxed);
}

bool PlayerLifted(std::uint8_t player) {
    return player != 0 &&
           (CoopPose::AsShown(player) || g_game_holds.load(std::memory_order_relaxed) == player ||
            (player < 32 && (g_third_lifted.load(std::memory_order_relaxed) & (1u << player)) != 0));
}

void SetOurCarrier(std::uint8_t number) {
    g_our_carrier.store(g_watch_places.load() ? number : 0, std::memory_order_relaxed);
}

void SetOurCarry(OurCarry carry) {
    g_our_carry.store(g_watch_places.load() ? static_cast<std::uint8_t>(carry) : 0, std::memory_order_relaxed);
    if (carry == OurCarry::none) g_our_lifter_holds.store(false, std::memory_order_relaxed);
    if (carry != OurCarry::thrown) {
        g_our_got_off.store(false, std::memory_order_relaxed);
        g_our_thrown_state.store(0, std::memory_order_relaxed);  // row 460: unseen
    }
}

void SetOurThrowVelocity(const std::array<float, 3>& velocity) {
    for (std::size_t i = 0; i < 3; ++i) g_our_throw_velocity[i].store(velocity[i], std::memory_order_relaxed);
}

void SetOurThrowFrom(const std::optional<std::array<float, 3>>& from) {
    if (from) {
        for (std::size_t i = 0; i < 3; ++i) g_our_throw_from[i].store((*from)[i], std::memory_order_relaxed);
    }
    g_our_throw_from_set.store(from.has_value(), std::memory_order_release);
}

bool OurLinkGotOff() {
    return g_our_got_off.load(std::memory_order_relaxed);
}

std::uint8_t OurLinkThrownState() {
    return g_our_thrown_state.load(std::memory_order_relaxed);
}

std::optional<std::int32_t> CarrySeat() {
    int seat = g_carry_seat.load(std::memory_order_relaxed);
    if (seat == -2) {
        seat = CoopLiftPlayer::seat::SeatOfEnv(std::getenv("LICHII_COOP_CARRY_SEAT")).value_or(-1);
        g_carry_seat.store(seat, std::memory_order_relaxed);
    }
    return seat < 0 ? std::nullopt : std::optional<std::int32_t>(seat);
}

void SetCarrySeat(std::optional<std::int32_t> seat) {
    g_carry_seat.store(seat.value_or(-1), std::memory_order_relaxed);
}

bool GrabCopyRide() {
    int on = g_grab_copy_ride.load(std::memory_order_relaxed);
    if (on == -2) {
        on = CoopFormGrab::CopyRideOfEnv(std::getenv(CoopFormGrab::kCopyRideSwitch)) ? 1 : 0;
        g_grab_copy_ride.store(on, std::memory_order_relaxed);
    }
    return on == 1;
}

void SetGrabCopyRide(bool on) {
    g_grab_copy_ride.store(on ? 1 : 0, std::memory_order_relaxed);
}

void SetGrabRideHost(std::uint8_t victim, std::uint64_t host) {
    if (victim < g_grab_ride_host.size()) {
        g_grab_ride_host[victim].store(host, std::memory_order_relaxed);
    }
}

std::uint64_t GrabRideHost(std::uint8_t victim) {
    return victim < g_grab_ride_host.size() ? g_grab_ride_host[victim].load(std::memory_order_relaxed) : 0;
}

void SetHorseRideHost(std::uint8_t player, std::uint64_t horse) {
    if (player < g_horse_ride_host.size()) {
        g_horse_ride_host[player].store(horse, std::memory_order_relaxed);
    }
}

std::uint64_t HorseRideHost(std::uint8_t player) {
    return player < g_horse_ride_host.size() ? g_horse_ride_host[player].load(std::memory_order_relaxed) : 0;
}

std::uint32_t HorseSeatPlayers() {
    return g_horse_seat_players.load(std::memory_order_relaxed);
}

std::uint32_t HorseSeated() {
    return g_horse_seated.load(std::memory_order_relaxed);
}

bool GrabCopyRidesHost(std::uint64_t actor) {
    return actor != 0 && std::any_of(g_grab_bound_host.begin(), g_grab_bound_host.end(),
                                     [actor](const auto& h) { return h.load(std::memory_order_relaxed) == actor; });
}

LiftHold LiftHoldRead() {
    const std::uint64_t v = g_lift_hold.load(std::memory_order_acquire);
    return {(v & 1) != 0, v >> 1};
}

bool OurLinkLifterHeld() {
    return g_our_lifter_holds.load(std::memory_order_relaxed);
}

CoopLiftPlayer::CarrierHere CarrierHere(std::uint8_t player) {
    if (player >= g_carrier_here.size()) return CoopLiftPlayer::CarrierHere::none;
    return static_cast<CoopLiftPlayer::CarrierHere>(g_carrier_here[player].load(std::memory_order_relaxed));
}

void SetLiftKnownNo(std::uint8_t player, coop::protocol::LiftRefusal why) {
    if (player >= g_lift_known_no.size()) return;
    g_lift_known_no[player].store(static_cast<std::uint8_t>(why), std::memory_order_relaxed);
}

coop::protocol::LiftRefusal LiftKnownNo(std::uint8_t player) {
    if (player >= g_lift_known_no.size()) return coop::protocol::LiftRefusal::none;
    return static_cast<coop::protocol::LiftRefusal>(g_lift_known_no[player].load(std::memory_order_relaxed));
}

std::uint32_t OurCarrierWaitFrames() {
    return g_our_carrier_wait.load(std::memory_order_relaxed);
}

bool OurLinkHeldInHands() {
    return static_cast<OurCarry>(g_our_carry.load(std::memory_order_relaxed)) == OurCarry::held &&
           g_our_lifter_holds.load(std::memory_order_relaxed);
}

void NoteHeldPreAbyssSkipped() {
    g_held_preabyss.fetch_add(1, std::memory_order_relaxed);
}

std::uint32_t HeldPreAbyssSkipped() {
    return g_held_preabyss.load(std::memory_order_relaxed);
}

std::uint32_t TakeHeldPreAbyssSkipped() {
    return g_held_preabyss.exchange(0, std::memory_order_relaxed);
}

std::uint32_t ThirdLifters() {
    return g_third_lifters.load(std::memory_order_relaxed);
}

std::uint32_t ThirdLifted() {
    return g_third_lifted.load(std::memory_order_relaxed);
}

void SetObjectHolders(const std::array<std::uint64_t, 32>& held) {
    const bool on = g_watch_places.load();
    for (std::size_t n = 0; n < held.size(); ++n) {
        g_object_held[n].store(on ? held[n] : 0, std::memory_order_relaxed);
    }
}

void SetBombHolders(const std::array<std::uint64_t, 32>& held, const std::array<std::uint64_t, 32>& in_hands) {
    const bool on = g_watch_places.load();
    for (std::size_t n = 0; n < held.size(); ++n) {
        g_bomb_held[n].store(on ? held[n] : 0, std::memory_order_relaxed);
        g_bomb_in_hands[n].store(on ? in_hands[n] : 0, std::memory_order_relaxed);
    }
}

bool HoldsBombAsRealPlayer(std::uint8_t player) {
    return player < 32 && g_watch_places.load(std::memory_order_relaxed) &&
           (g_bomb_real.load(std::memory_order_relaxed) & (std::uint32_t{1} << player)) != 0;
}

bool ObjectHoldReady(std::uint8_t player) {
    return player < 32 && g_watch_places.load(std::memory_order_relaxed) &&
           (g_hold_ready.load(std::memory_order_relaxed) & (std::uint32_t{1} << player)) != 0;
}

std::array<std::uint64_t, 32> NativelyHeldObjects() {
    std::array<std::uint64_t, 32> out{};
    for (std::size_t n = 0; n < out.size(); ++n) {
        out[n] = g_object_native[n].load(std::memory_order_relaxed);
    }
    return out;
}

void SetThirdHolders(const std::array<std::uint8_t, 32>& held_by) {
    const bool on = g_watch_places.load();
    for (std::size_t n = 0; n < held_by.size(); ++n) {
        g_third_held_by[n].store(on ? held_by[n] : 0, std::memory_order_relaxed);
    }
}

std::uint8_t CarriedForTag(std::uint8_t carrier) {
    if (carrier == 0 || carrier >= g_third_held_by.size()) return 0;
    if (g_our_carrier.load(std::memory_order_relaxed) == carrier &&
        static_cast<OurCarry>(g_our_carry.load(std::memory_order_relaxed)) == OurCarry::held) {
        return kTagCarriesUs;
    }
    for (std::size_t n = 1; n < g_third_held_by.size(); ++n) {
        if (g_third_held_by[n].load(std::memory_order_relaxed) == carrier + 1) return static_cast<std::uint8_t>(n);
    }
    return 0;
}

namespace {
std::atomic<std::uint32_t> g_pvp_copies{0};
}  // namespace

void SetPvpCopies(std::uint32_t mask) {
    g_pvp_copies.store(mask, std::memory_order_relaxed);
}

std::uint8_t NativeInHand(std::uint8_t player) {
    return player < g_native_in_hand.size() ? g_native_in_hand[player].load(std::memory_order_relaxed) : 0;
}

void SetNativeInHand(std::uint8_t player, std::uint8_t bits) {
    if (player < g_native_in_hand.size()) g_native_in_hand[player].store(bits, std::memory_order_relaxed);
}

std::uint32_t PvpCopies() {
    return g_pvp_copies.load(std::memory_order_relaxed);
}

std::atomic<bool> g_native_pvp_copies{false};

void SetNativePvpCopies(bool on) {
    g_native_pvp_copies.store(on, std::memory_order_relaxed);
}

bool NativePvpCopies() {
    return g_native_pvp_copies.load(std::memory_order_relaxed);
}

std::atomic<bool> g_native_own_steps{false};

void SetNativeGear(std::vector<std::string> twins) {
    std::sort(twins.begin(), twins.end());
    twins.erase(std::unique(twins.begin(), twins.end()), twins.end());
    std::lock_guard lock(g_native_gear_mutex);
    g_native_gear = std::move(twins);
}

bool NativeGearTwin(std::string_view item) {
    const std::string twin = std::string(item) + "_CopyGear";
    std::lock_guard lock(g_native_gear_mutex);
    return std::binary_search(g_native_gear.begin(), g_native_gear.end(), twin);
}

std::uint8_t LiveUseOf(std::uint8_t player) {
    return player < 32 ? g_live_use[player].load(std::memory_order_relaxed) : 0;
}

void SetLiveOwnUse(std::uint8_t player, std::uint8_t use) {
    if (player < 32) g_live_own[player].store(use, std::memory_order_relaxed);
}

void SetLiveHammerWorn(std::uint8_t player, bool worn) {
    if (player >= 32) return;
    if (worn) {
        g_live_hammer_worn.fetch_or(1u << player, std::memory_order_relaxed);
    } else {
        g_live_hammer_worn.fetch_and(~(1u << player), std::memory_order_relaxed);
    }
}

bool LiveFamilyAllowed(std::uint8_t player, std::uint8_t use) {
    namespace ni = CoopNativeInput;
    if (player >= 32) return false;
    const auto u = static_cast<ni::Use>(use);
    const std::uint32_t bit = 1u << player;
    if (ni::Armed(u) && (g_live_sword_ok.load(std::memory_order_relaxed) & bit) == 0) return false;
    const bool feel = ni::NeedsFeelGuard(u) ||
                      (u == ni::Use::sword && (g_live_hammer_worn.load(std::memory_order_relaxed) & bit) != 0);
    return !feel || ni::FeelGuardOn().load(std::memory_order_relaxed);
}

void SetLiveSwordOk(std::uint8_t player, bool ok) {
    if (player >= 32) return;
    if (ok) {
        g_live_sword_ok.fetch_or(1u << player, std::memory_order_relaxed);
    } else {
        g_live_sword_ok.fetch_and(~(1u << player), std::memory_order_relaxed);
    }
}

void SetNativeOwnSteps(bool on) {
    g_native_own_steps.store(on, std::memory_order_relaxed);
}

bool NativeOwnSteps() {
    return g_native_own_steps.load(std::memory_order_relaxed);
}

std::atomic<std::uint32_t> g_native_allowed{0};
std::atomic<void (*)(std::uint8_t, const std::string&)> g_native_fail{nullptr};
// fix-carry-refused-custom-models-0144: bit n: player n's real Player failed here (NativeFailed; NativeAllowed masks it).
std::atomic<std::uint32_t> g_native_failed{0};

void SetNativeAllowed(std::uint32_t mask) {
    g_native_allowed.store(mask, std::memory_order_relaxed);
}

std::uint32_t NativeAllowed() {
    return g_native_allowed.load(std::memory_order_relaxed) & ~g_native_failed.load(std::memory_order_relaxed);
}

void SetNativeFail(void (*fail)(std::uint8_t, const std::string&)) {
    g_native_fail.store(fail);
}

// fix-carry-refused-custom-models-0144: a real Player that fails here ends only ITS player's (bit n), never every
// player's for the session (velvet .1:3118: P1's two slow creates made every copy a puppet and every lift of the session
// was refused). Tried again on our next scene load (NativeLookSceneLoaded) until kNativeStrikes failures this session.
std::array<std::atomic<std::uint8_t>, 32> g_native_strikes{};
std::mutex g_native_why_mutex;
std::array<std::string, 32> g_native_why;  // guarded: the last failure's words, "" none (the lift refusal names it)
std::atomic<std::uint32_t> g_native_scene_loads{0};

std::uint8_t NativeStrike(std::uint8_t number, const std::string& why) {
    if (number < 1 || number >= g_native_strikes.size()) return 0;
    {
        std::lock_guard lock(g_native_why_mutex);
        g_native_why[number] = why;
    }
    const std::uint8_t was = g_native_strikes[number].load(std::memory_order_relaxed);
    const std::uint8_t now = was < 0xff ? static_cast<std::uint8_t>(was + 1) : was;
    g_native_strikes[number].store(now, std::memory_order_relaxed);
    return now;
}

void NativeFailed(std::uint8_t number, const std::string& why) {
    if (number >= 1 && number < 32) {
        g_native_failed.fetch_or(1u << number, std::memory_order_relaxed);  // at once: that player's next plan is plain
        NativeStrike(number, why);
    }
    if (auto* fail = g_native_fail.load()) fail(number, why);
}

std::uint8_t NativeCharacterFailed(std::uint8_t number, const std::string& why) {
    return NativeStrike(number, why);
}

std::uint8_t NativeStrikes(std::uint8_t number) {
    return number < g_native_strikes.size() ? g_native_strikes[number].load(std::memory_order_relaxed) : 0;
}

std::string NativeFailWhy(std::uint8_t number) {
    if (number >= g_native_why.size()) return {};
    std::lock_guard lock(g_native_why_mutex);
    return g_native_why[number];
}

std::string NativeRetryText(std::uint8_t number) {
    const std::uint8_t strikes = NativeStrikes(number);
    if (strikes >= kNativeStrikes) {
        return "for the rest of the session (" + std::to_string(strikes) + " failures)";
    }
    return "until our next zone load (failure " + std::to_string(strikes) + " of " + std::to_string(kNativeStrikes) +
           " this session)";
}

std::uint32_t NativeSceneLoads() {
    return g_native_scene_loads.load(std::memory_order_relaxed);
}

void ForgetNativeFailures() {
    g_native_failed.store(0, std::memory_order_relaxed);
    for (auto& s : g_native_strikes) s.store(0, std::memory_order_relaxed);
    std::lock_guard lock(g_native_why_mutex);
    for (auto& w : g_native_why) w.clear();
}

// Row 11 looks: per player, the look the real Player could not wear (0: none refused). Each its own atomic: the
// planner reads them on its thread, the copier writes them on the calc thread.
std::array<std::atomic<std::uint64_t>, 32> g_look_refused{};
// The same for a wait that ran out (transient): cleared on our next scene load too.
std::array<std::atomic<std::uint64_t>, 32> g_look_waited{};

void NativeLookFailed(std::uint8_t number, std::uint64_t look_key, bool transient) {
    // (not SetNativeFail's routine: that one ends that player's real Player until our next zone load)
    if (number < 1 || number >= g_look_refused.size()) return;
    (transient ? g_look_waited : g_look_refused)[number].store(look_key, std::memory_order_relaxed);
}

// fix-native-player-far-fallback-0144: how many input frame batches of player n came (NativeInputHeard).
std::array<std::atomic<std::uint32_t>, 32> g_input_heard{};

void NativeInputHeard(std::uint8_t number) {
    if (number < g_input_heard.size()) g_input_heard[number].fetch_add(1, std::memory_order_relaxed);
}

std::uint32_t NativeInputHeardCount(std::uint8_t number) {
    return number < g_input_heard.size() ? g_input_heard[number].load(std::memory_order_relaxed) : 0;
}

void ForgetNative(std::uint8_t number) {
    if (number < 1 || number >= g_look_refused.size()) return;
    g_look_refused[number].store(0, std::memory_order_relaxed);
    g_look_waited[number].store(0, std::memory_order_relaxed);
    g_input_heard[number].store(0, std::memory_order_relaxed);
    // (review-0144-j: and no failure of the one who left: whoever has the number next starts with none)
    g_native_failed.fetch_and(~(1u << number), std::memory_order_relaxed);
    g_native_strikes[number].store(0, std::memory_order_relaxed);
    std::lock_guard lock(g_native_why_mutex);
    g_native_why[number].clear();
}

void NativeLookSceneLoaded() {
    for (auto& waited : g_look_waited) waited.store(0, std::memory_order_relaxed);
    // fix-carry-refused-custom-models-0144: a failed real Player (Link's or a character's) is tried again here, until
    // kNativeStrikes failures of that player this session (a slow load or a lost frame must not cost a whole session).
    std::uint32_t keep = 0;
    for (std::uint8_t n = 1; n < g_native_strikes.size(); ++n) {
        if (g_native_strikes[n].load(std::memory_order_relaxed) >= kNativeStrikes) keep |= 1u << n;
    }
    g_native_failed.fetch_and(keep, std::memory_order_relaxed);
    {
        std::lock_guard lock(g_native_why_mutex);
        for (std::uint8_t n = 1; n < g_native_why.size(); ++n) {
            if ((keep & (1u << n)) == 0) g_native_why[n].clear();
        }
    }
    g_native_scene_loads.fetch_add(1, std::memory_order_relaxed);  // (Director: its failed characters tried again)
}

bool NativeLookWaited(std::uint8_t number) {
    return number >= 1 && number < g_look_waited.size() && g_look_waited[number].load(std::memory_order_relaxed) != 0;
}

void NativeLookRetry(std::uint8_t number) {
    if (number >= 1 && number < g_look_waited.size()) g_look_waited[number].store(0, std::memory_order_relaxed);
}

bool NativeLookRefused(std::uint8_t number, std::uint64_t look_key) {
    if (number < 1 || number >= g_look_refused.size()) return false;
    if (std::uint64_t waited = g_look_waited[number].load(std::memory_order_relaxed); waited != 0) {
        if (waited == look_key) return true;
        g_look_waited[number].compare_exchange_strong(waited, 0, std::memory_order_relaxed);   // (another look)
    }
    std::uint64_t refused = g_look_refused[number].load(std::memory_order_relaxed);
    if (refused == 0) return false;
    if (refused == look_key) return true;
    // Their look changed: the real Player is tried with it (once more per look).
    g_look_refused[number].compare_exchange_strong(refused, 0, std::memory_order_relaxed);
    return false;
}

std::optional<Vec3> ShownPlace(std::uint8_t player) {
    if (player >= g_shown.size()) return std::nullopt;
    std::lock_guard lock(g_shown_mutex);
    return FreshShown(g_shown[player], SteadyMs());
}

std::optional<Vec3> ShownBodyPlace(std::uint8_t player) {
    if (player == 0 || player >= g_aim_shown.size()) return std::nullopt;
    {
        std::lock_guard lock(g_aim_mutex);
        if (const auto at = FreshShown(g_aim_shown[player], SteadyMs())) return at;
    }
    return ShownPlace(player);
}

std::vector<GamePlace> GamePlaces() {
    std::vector<GamePlace> out;
    if (!g_watch_places.load()) {
        return out;
    }
    const std::uint64_t now = static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
                                                              std::chrono::steady_clock::now().time_since_epoch())
                                                              .count());
    std::lock_guard lock(g_places_mutex);
    for (const auto& [number, k] : g_places) {
        if (k.drawn_known && now - k.at_ms <= 250) {
            out.push_back(GamePlace{number, k.drawn, k.game, k.left, k.held, k.facing});
        }
    }
    return out;
}

std::uint32_t LivePuppets() {
    return g_configured && g_director ? g_director->LiveMask() : 0;
}

std::uint32_t NoCopyPuppets() {
    return g_configured && g_director ? g_director->NoCopyMask() : 0;
}

bool PuppetsOn() {
    return g_configured && g_director;
}

std::vector<Director::DressView> DressTargets() {
    return g_configured && g_director ? g_director->DressTargets() : std::vector<Director::DressView>{};
}

std::vector<Director::LookView> NativeLooks() {
    return g_configured && g_director ? g_director->NativeLooks() : std::vector<Director::LookView>{};
}

void NativeDressed(std::uint8_t number, std::uint64_t actor) {
    if (g_configured && g_director) g_director->SetNativeDressed(number, actor);
}

void ItemStepWrapped(bool on) {
    if (g_configured && g_director) g_director->SetItemStepWrapped(on);
}

void NativeUndressed(std::uint8_t number, std::uint32_t handles) {
    if (g_configured && g_director) g_director->SetNativeUndressed(number, handles);
}

namespace {

using ShowTimes = std::array<std::uint64_t, coop::protocol::kMaxPlayers + 1>;

// Collect's presence half: every remote player presence shows at `server_now_us`, each one's own shown time in
// `show_us`. Called with the presence lock held (Collect: with_presence), never with g_anim_mutex.
std::vector<Remote> CollectShown(coop::presence::Presence& p, std::uint64_t server_now_us, ShowTimes& show_us) {
    std::vector<Remote> remotes;
    // jitter-3: the animation at the place's own time; report 37: that time is each
    // player's own (its delay follows its samples' ages: coop/presence show_delay.hpp).
    for (const std::uint8_t n : p.players()) {
        // The same time as the markers' collect() this frame.
        const auto pose = p.shown(n, server_now_us);
        if (!pose) {
            continue;
        }
        if (n < show_us.size()) {
            show_us[n] = pose->at_us;
            CoopShowDelay::Set(n, server_now_us > pose->at_us ? server_now_us - pose->at_us : 0);
        }
        Remote r;
        r.number = n;
        r.position = pose->position;
        r.velocity = pose->velocity;
        r.slide = pose->slide;
        r.slide_velocity = pose->slide_velocity;
        r.rotation = pose->rotation;
        r.fade = pose->fade;
        if (const auto* player = p.player(n)) {
            if (!player->samples().empty()) {  // fix-native-player-far-fallback-0144 (CoopNativeKeep::PutCounts)
                const std::uint64_t newest = player->samples().back().time.server_time_us;
                r.sample_age_ms = server_now_us > newest ? (server_now_us - newest) / 1000 : 0;
            }
            r.scene = player->scene();
            r.status = player->flags();
            r.adult = player->age() == coop::protocol::Age::adult;
            r.young = player->age() == coop::protocol::Age::child;
            // design-enemy-status-looks P2: their condition in the sample shown now (as late as their pose).
            std::optional<coop::protocol::StatusLook> shown_status;
            bool shown_any = false;
            for (const auto& sample : player->samples()) {
                if (shown_any && sample.time.server_time_us > pose->at_us) break;
                shown_status = sample.status;
                shown_any = true;
            }
            CoopStatus::ThePlayerStatuses().Set(n, shown_status);
        }
        remotes.push_back(std::move(r));
    }
    return remotes;
}

// Collect's other half: each player's animation, emote, gear and look. It reads only; the received sounds are not
// handed out here (TakeSounds, Publish's alone), so any number of Collect callers a frame leave them to the puppets.
// design-custom-models-0145: the custom model player `number` wears (MOD_DATA coop/skin, CoopSkins::Decode); a bad
// value counts as none. (What this game shows for it: the planner's ActorFor and the director's create lines.)
std::optional<CoopSkins::Value> SkinOf(std::uint8_t number) {
    const auto bytes = CoopModData::Get(number, CoopModData::kCoopModId, CoopModData::kSkinKey);
    if (!bytes || bytes->empty()) return std::nullopt;
    return CoopSkins::Decode(*bytes);
}

void CollectDressed(std::vector<Remote>& remotes, const ShowTimes& show_us) {
    std::lock_guard lock(g_anim_mutex);
    for (auto& r : remotes) {
        if (r.number < g_anims.size()) {
            if (const Received* a = g_anims[r.number].At(show_us[r.number])) {
                r.anim = a->anim;
                r.anim_serial = a->serial;
                r.as_vars = a->as_vars;
            }
            // An emote in hand (coop_emote.h): its AS command, at a serial of its own so it plays once.
            const auto emote_now_ms = static_cast<std::uint64_t>(
                std::chrono::duration_cast<std::chrono::milliseconds>(
                    std::chrono::steady_clock::now().time_since_epoch())
                    .count());
            if (const CoopEmote::Def* e =
                    g_emotes.Apply(r.number, r.anim ? std::string_view(r.anim->name) : std::string_view(),
                                   emote_now_ms)) {
                r.anim = Anim{e->command, 0.0f, 1.0f};
                r.anim_serial = kEmoteSerialBase + g_emote_serials[r.number];
            }
        }
        if (r.number < g_gear.size()) {
            r.gear = g_gear[r.number];
            r.drawn = g_drawn[r.number];
            r.lit = g_lit[r.number];
            r.look = g_look[r.number];
            r.item = g_item[r.number];
            r.aura = g_aura[r.number];
            r.color = g_color[r.number];
            r.tunic_copy = TunicCopyOf(r.number);
            r.ocarina = g_ocarina[r.number];
        }
        r.look_copy = CoopLookShare::CopyOf(r.number);
        r.character = CoopLookShare::CharacterOf(r.number);
        r.custom = CoopLookShare::CustomOf(r.number);
        r.skin = SkinOf(r.number);
    }
}

}  // namespace

std::vector<Remote> CollectFrom(coop::presence::Presence& presence, std::uint64_t server_now_us) {
    ShowTimes show_us{};
    std::vector<Remote> remotes = CollectShown(presence, server_now_us, show_us);
    CollectDressed(remotes, show_us);
    return remotes;
}

std::vector<Remote> Collect(coop::host::Session* session, std::uint64_t server_now_us) {
    std::vector<Remote> remotes;
    if (session != nullptr && server_now_us != 0) {
        ShowTimes show_us{};
        session->with_presence(
            [&](coop::presence::Presence& p) { remotes = CollectShown(p, server_now_us, show_us); });
        CollectDressed(remotes, show_us);   // after the presence lock, as before
    }
    return remotes;
}

void QueueSound(std::uint8_t number, CoopLinkSound::Sound sound) {
    if (number == 0 || number >= g_sounds.size()) {
        return;
    }
    std::lock_guard lock(g_anim_mutex);
    auto& queue = g_sounds[number];
    CoopLinkSound::MakeRoom(queue, 2 * CoopLinkSound::kHeardMax);  // the newest kept, and every effect's end
    queue.push_back(std::move(sound));
}

void TakeSounds(std::vector<Remote>& remotes) {
    std::lock_guard lock(g_anim_mutex);
    for (auto& r : remotes) {
        if (r.number < g_sounds.size()) {
            r.sounds = std::exchange(g_sounds[r.number], {});
            r.ocarina_sounds = std::exchange(g_ocarina_sounds[r.number], {});
        }
    }
}

namespace {
std::atomic<std::uint32_t> g_downed_players{0};  // SetDownedPlayers
std::atomic<std::uint32_t> g_unfightable{0};     // UnfightablePlayers
}  // namespace

void SetDownedPlayers(std::uint32_t bits) { g_downed_players.store(bits, std::memory_order_relaxed); }

std::uint32_t UnfightablePlayers() { return g_unfightable.load(std::memory_order_relaxed); }

// design-boss-target-all-0151 T1 (FIGHT KEEP): the boss walk's fight places, the plan's candidate places.
namespace {
constexpr std::uint64_t kFightPlacesMs = 1000;  // older: no fight (the walk stopped: a load, no boss of anyone's here)
std::mutex g_fight_mutex;
std::vector<Vec3> g_fight_places;
bool g_fight_helpers = false;
CoopFresh::Stamp g_fight_set;  // (not by the clock alone: a game that stood still for a second is still in its fight)
std::uint64_t FightNowMs() {
    return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
                                          std::chrono::steady_clock::now().time_since_epoch())
                                          .count());
}
std::uint32_t g_fight_held = 0;  // FightHeld, as old as the places
std::uint32_t g_aimed_players = 0;  // SetAimedPlayers
std::chrono::steady_clock::time_point g_aimed_set{};
// The plan under way writes 'pending'; the next plan's start hands it out as 'published' (the last whole plan).
std::array<std::optional<Vec3>, coop::protocol::kMaxPlayers + 1> g_fight_pending{};
std::array<std::optional<Vec3>, coop::protocol::kMaxPlayers + 1> g_fight_published{};
// (a place for the bosses too, not for the small enemies alone)
std::array<bool, coop::protocol::kMaxPlayers + 1> g_fight_pending_boss{}, g_fight_published_boss{};
std::array<std::atomic<const char*>, coop::protocol::kMaxPlayers + 1> g_fight_out{};  // FightOutWhy
}  // namespace

void SetFightPlaces(std::vector<Vec3> places, std::uint32_t held, bool helpers) {
    std::lock_guard lock(g_fight_mutex);
    g_fight_helpers = helpers;
    g_fight_places = std::move(places);
    g_fight_held = held;
    g_fight_set.Set(FightNowMs());
}

void SetAimedPlayers(std::uint32_t bits) {
    std::lock_guard lock(g_fight_mutex);
    g_aimed_players = bits;
    g_aimed_set = std::chrono::steady_clock::now();
}

bool FightHeld(std::uint8_t number) {
    std::lock_guard lock(g_fight_mutex);
    return number < 32 && (g_fight_held >> number & 1u) != 0 && !g_fight_set.Old(FightNowMs(), kFightPlacesMs);
}

std::optional<float> FightAreaM(const Vec3& at) {
    std::lock_guard lock(g_fight_mutex);
    if (g_fight_places.empty() || g_fight_set.Old(FightNowMs(), kFightPlacesMs)) {
        return std::nullopt;
    }
    std::optional<float> best;
    for (const auto& p : g_fight_places) {
        const float d = CoopNativePlayer::Distance(at, p);
        if (!best || d < *best) best = d;
    }
    return best;
}

bool FightHelpers() {
    std::lock_guard lock(g_fight_mutex);
    return g_fight_helpers;
}

const char* FightOutWhy(std::uint8_t number) {
    const char* why = number < g_fight_out.size() ? g_fight_out[number].load(std::memory_order_relaxed) : nullptr;
    return why ? why : "no plan of them yet";
}

std::optional<Vec3> FightCandidatePlace(std::uint8_t number, bool helper) {
    std::lock_guard lock(g_fight_mutex);
    if (number >= g_fight_published.size()) return std::nullopt;
    if (number < 32 && (g_fight_not_put.load(std::memory_order_relaxed) >> number & 1u) != 0) return std::nullopt;
    if (!helper && !g_fight_published_boss[number]) return std::nullopt;
    return g_fight_published[number];
}

bool FightNotPut(std::uint8_t number) {
    return number < 32 && (g_fight_not_put.load(std::memory_order_relaxed) >> number & 1u) != 0;
}

void NoteFightKeepPut(std::uint8_t number, bool not_put) {
    if (number >= 32) return;
    if (not_put) {
        g_fight_not_put.fetch_or(1u << number, std::memory_order_relaxed);
    } else {
        g_fight_not_put.fetch_and(~(1u << number), std::memory_order_relaxed);
    }
}

void NoteFightKeepOff(std::uint8_t number, float metres) {
    if (number >= g_fight_off_mm.size()) return;
    const auto mm = static_cast<std::uint32_t>(std::min(metres, 1.0e6f) * 1000.0f);
    auto& off = g_fight_off_mm[number];
    std::uint32_t seen = off.load(std::memory_order_relaxed);
    while (mm > seen && !off.compare_exchange_weak(seen, mm, std::memory_order_relaxed)) {
    }
}

namespace {
void FightPlanStarts() {
    std::lock_guard lock(g_fight_mutex);
    g_fight_published = g_fight_pending;
    g_fight_pending.fill(std::nullopt);
    g_fight_published_boss = g_fight_pending_boss;
}
bool AimedPlayer(std::uint8_t number) {
    std::lock_guard lock(g_fight_mutex);
    return number < 32 && (g_aimed_players >> number & 1u) != 0 &&
           std::chrono::steady_clock::now() - g_aimed_set <= std::chrono::milliseconds(kFightPlacesMs);
}
void FightCandidateIs(std::uint8_t number, const Vec3& place, bool for_bosses) {
    std::lock_guard lock(g_fight_mutex);
    if (number >= g_fight_pending.size()) return;
    g_fight_pending[number] = place;
    g_fight_pending_boss[number] = for_bosses;
}
void FightOutIs(std::uint8_t number, const char* why) {
    if (number < g_fight_out.size()) g_fight_out[number].store(why, std::memory_order_relaxed);
}
}  // namespace

void Publish(std::uint64_t main_base, const std::optional<std::string>& scene,
             const std::optional<Vec3>& position, bool local_event,
             coop::host::Session* session, std::uint64_t server_now_us) {
    if (!g_configured) {
        return;  // puppets are off
    }
    std::vector<Remote> remotes = Collect(session, server_now_us);
    {
        const std::uint32_t downed = g_downed_players.load(std::memory_order_relaxed);
        std::uint32_t unfightable = 0;
        for (auto& r : remotes) {
            r.downed = r.number < 32 && (downed & (1u << r.number)) != 0;
            if (r.number < 32 && (r.downed || (r.status & coop::protocol::status::away) != 0)) unfightable |= 1u << r.number;
        }
        g_unfightable.store(unfightable, std::memory_order_relaxed);
    }
    TakeSounds(remotes);  // the one hand-out of the received sounds: every other Collect caller leaves them
    {
        // One log line when a puppet starts playing an emote (its serial is the emote's own: kEmoteSerialBase up).
        std::lock_guard lock(g_anim_mutex);
        for (const auto& r : remotes) {
            if (r.number < g_emote_logged.size() && r.anim && r.anim_serial >= kEmoteSerialBase &&
                r.anim_serial != g_emote_logged[r.number]) {
                g_emote_logged[r.number] = r.anim_serial;
                g_director->Note("P" + std::to_string(r.number) + " EMOTE played on the puppet: AS '" +
                                r.anim->name + "'");
            }
        }
    }
    Gear own_gear;
    std::optional<std::uint8_t> own_drawn;
    std::optional<std::uint32_t> own_color;
    if (session != nullptr) {
        if (const auto& e = session->sampler().last_equipment()) {
            own_gear = GearOf(*e);
            own_drawn = e->drawn;
            own_color = e->color;
        }
    }
    const auto now_ms = static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now().time_since_epoch())
            .count());
    g_planner->SetFailedTunics(g_director->FailedTunics());
    g_planner->SetFailedLifts(g_director->FailedLifts());
    g_planner->SetDroppedHere(g_director->DroppedHere(), g_director->StandInAllowed());
    g_planner->SetCarryOff(g_director->CarryOff());
    g_planner->SetStandInAges(g_director->StandInAges());  // design-no-pack-visible-players-0143
    // fix-native-adopt-freeze-cause-0144: local co-op's seat Links are real Players too, counted first under
    // kMaxNativeBodies; the planner gives the remote players the rest.
    Input seats;
    if (main_base != 0) CoopLocalGame::AddTargets(seats);   // local co-op's players (coop_local_game.h)
    const auto seat_links = static_cast<std::size_t>(std::count_if(
        seats.targets.begin(), seats.targets.end(),
        [](const Target& t) { return CoopNativePlayer::IsPlayerActor(t.actor); }));
    g_planner->SetNativeHeld(g_director->NativeHolders(), seat_links);
    auto input = g_planner->Plan(main_base, scene, position, local_event, remotes, now_ms, own_gear, own_drawn, own_color);
    for (const std::string& line : g_planner->TakeNotes()) g_director->Note(line);
    for (Target& t : seats.targets) input.targets.push_back(std::move(t));
    {
        // design-forms-native-463 P1 (b): a formed player's every body hidden (the enemy copy is them here).
        std::set<std::uint8_t> formed;
        {
            std::lock_guard lock(g_formed_mutex);
            if (session != nullptr) formed = g_formed;
        }
        const std::set<std::uint8_t> hidden = HideFormed(input, formed);
        for (const std::uint8_t n : hidden) {
            if (g_formed_said.insert(n).second) {
                std::string slots = std::to_string(n) + ", donor " + std::to_string(kDonorBase + n);
                for (const auto& t : input.targets) {
                    if (PlayerOf(t.number) == n && t.number != n) slots += ", " + std::to_string(t.number);
                }
                g_director->Note("form copy: player " + std::to_string(n) + " hidden (slots " + slots +
                                 ", their fresh / _Pvp spares follow the hidden target; their Foe is their hit body "
                                 "with PvP on, design-form-damage D3)");
            }
        }
        std::erase_if(g_formed_said, [&](std::uint8_t n) {
            if (hidden.contains(n)) return false;
            g_director->Note("form copy: player " + std::to_string(n) + " shown again (their form's copy is gone)");
            return true;
        });
    }
    {
        // Seen lines (#86): a player hidden for being in another area or for our cutscene, held for theirs, and
        // shown again, as the Planner decided it (coop::host::visibility, the targets' show). Never while either
        // scene is unknown (a load) or the player has no target yet; no "shown" when one first appears.
        std::set<std::uint8_t> present;
        for (const auto& r : remotes) {
            if (r.number == 0 || r.number >= kDonorBase) continue;
            present.insert(r.number);
            if (!scene || scene->empty() || !r.scene || r.scene->empty()) continue;
            std::string why;  // "": shown
            if (!coop::host::same_place(std::optional<std::string_view>(*scene),
                                        std::optional<std::string_view>(*r.scene))) {
                why = "other area";
            } else {
                const auto t = std::find_if(input.targets.begin(), input.targets.end(),
                                            [&](const Target& t) { return t.number == r.number; });
                if (t == input.targets.end()) continue;  // (faded out or not planned yet: no change)
                // Hidden: the Planner's why ("our cutscene", "crawlspace", or HideFormed's kFormHiddenWhy: before,
                // every hide read "our cutscene", so a formed player or a crawl gave a false proof of that row).
                why = t->show == Show::hide ? (*t->why ? t->why : "our cutscene")
                      : t->show == Show::hold ? "their cutscene" : "";
            }
            const auto it = g_seen_away.find(r.number);
            const std::string line =
                CoopSeen::HideChange(it != g_seen_away.end() ? &it->second : nullptr, why, r.number);
            g_seen_away[r.number] = why;
            if (!line.empty()) g_director->Seen(line);
        }
        std::erase_if(g_seen_away, [&](const auto& e) { return !present.contains(e.first); });  // left: no line
    }
    input.made_ms = now_ms;
    StampDrawing(input, now_ms);
    g_director->SetCoopSession(session != nullptr);   // row 504 round 2: its end clears the heal keeper's session
    g_director->SetInput(std::move(input));
}

std::set<std::uint8_t> HideFormed(Input& input, const std::set<std::uint8_t>& formed) {
    std::set<std::uint8_t> hidden;
    if (formed.empty()) return hidden;
    for (Target& t : input.targets) {
        const std::uint8_t player = PlayerOf(t.number);
        if (!formed.contains(player)) continue;
        hidden.insert(player);
        t.show = Show::hide;
        t.why = kFormHiddenWhy;
        if (!t.donor.empty()) {
            // Their real Player: parked out of sight, not drawn, no input (Director::NativeParked); its donor stands in
            // as a copy of this target, so it is hidden too.
            t.native_parked = true;
            // (design-boss-target-all-0151 T1: a formed player's body is their Foe; fix-meg-height-0152: but a boss
            // that took their Link before the swap still stands where that copy is)
            t.fight_keep = t.fight_held;
            t.park_why = kFormHiddenWhy;
        }
    }
    return hidden;
}

void SetFormed(std::set<std::uint8_t> formed) {
    std::lock_guard lock(g_formed_mutex);
    g_formed = std::move(formed);
}

void StampDrawing(Input& input, std::uint64_t now_ms) {
    // The camera as the hook's markers judge it (CoopCamera::Fresh; row 394: a frame hitch is no lost camera, so
    // the puppets do not settle again). Called by the puppets and the fairies in the same frame: the second call
    // finds the run already begun and gives the same answer.
    static bool camera_seen = false;           // the present thread only
    static std::uint64_t drawn_since_ms = 0;
    static CoopFresh::Serial fresh;            // the present thread only
    const bool drawn = CoopCamera::Fresh(fresh, CoopCamera::Latest(), std::chrono::steady_clock::now(),
                                         CoopFresh::Presents());
    if (!drawn) {
        drawn_since_ms = 0;
    } else if (drawn_since_ms == 0) {
        drawn_since_ms = now_ms;
    }
    camera_seen = camera_seen || drawn;
    input.camera = camera_seen;
    input.drawn_since_ms = drawn_since_ms;
    input.settle_ms = 1000;
    input.link_gate = true;   // fix-charsel-black-screen-0144: the real game: no create while it has no Link of ours
}

} // namespace CoopPuppet
