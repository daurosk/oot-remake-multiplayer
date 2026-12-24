// SPDX-License-Identifier: GPL-3.0-or-later
#include "coop_form_copies_game.h"
#include "coop_actor_live.h"  // fix-crash-gohma-fight-update-0152

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <limits>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

#include "common/fs/path_util.h"
#include "coop_pack_dir.h"
#include "common/logging.h"
#include "coop/host/session.hpp"
#include "coop/net/client.hpp"
#include "coop_caller_orders.h"
#include "coop_char_colours.h"
#include "coop_enemy_forms.h"
#include "coop_enemy_forms_game.h"
#include "coop_enemy_forms_unlock.h"
#include "coop_fairy.h"
#include "coop_form_copies.h"
#include "coop_form_swap_effect.h"
#include "coop_mirror_bodies.h"       // design-boss-darklink-morpha-0144 B2: the others' Dark Link bodies
#include "coop_mirror_bodies_game.h"  // design-form-swap-effect-0143 phase 2: the swirl on the others' Link copies
#include "coop_move_probe.h"
#include "coop_brain_state.h"
#include "coop_navi_pos.h"
#include "coop_pvp_native.h"
#include "coop_status.h"  // design-enemy-status-looks P3
#include "coop_dbno_game.h"  // design-form-grab phase 2: our Link's life over a hold (NG5)
#include "coop_form_grab.h"
#include "coop_hv_mode.h"
#include "coop_hv_side.h"
#include "coop_hv_side_game.h"
#include "coop_kill_owed.h"  // fix-kill-credit-sent-once-0153
#include "coop_link_sound.h"
#include "coop_lift_player.h"
#include "coop_objects.h"
#include "coop_objects_sync.h"
#include "coop_puppet.h"
#include "coop_ride.h"
#include "coop_pvp_game.h"
#include "coop_pvp_native_game.h"
#include "coop_pvp_stun_game.h"
#include "coop_show_delay.h"
#include "coop_spawn.h"
#include "coop_svc.h"

namespace CoopFormCopiesGame {
namespace {

namespace fc = CoopFormCopies;
namespace cg = CoopFormGrab;
namespace bn = CoopBossNative;
// fix-owner5c-u9: a Foe copy's scream reach is row 230's (RedeadParam), and its kind words are a strike's.
static_assert(fc::kScreamReachM == CoopObjects::kScreamReachM && fc::kScreamHighM == CoopObjects::kScreamHighM &&
              fc::kScreamAngleDeg == CoopObjects::kScreamAngleDeg);
static_assert(coop::protocol::kStrikeKindWords == CoopObjects::kPvpKindWords);
// Row 4 (a): the Target slot offsets fc::aim names are the ones row 361 and design-fix-494 read.
static_assert(fc::aim::kSlots == CoopBrainState::addr::kTargetSlots &&
              fc::aim::kSlotSize == CoopBrainState::addr::kTargetSlotSize &&
              fc::aim::kSlotCount == CoopBrainState::addr::kTargetSlotCount &&
              fc::aim::kSlotPlace == CoopBrainState::addr::kTargetSlotPos &&
              fc::aim::kSlotFlags == CoopBrainState::addr::kTargetSlotFlags &&
              fc::aim::kHasPlace == CoopBrainState::addr::kTargetHasPos);
static_assert(fc::aim::kSlotKind == CoopNaviPos::addr::kSlotKind &&
              fc::aim::kSlotAffiliation == CoopNaviPos::addr::kSlotAffiliation &&
              fc::aim::kSlotActorId == CoopNaviPos::addr::kSlotActorId &&
              fc::aim::kActorKind == CoopNaviPos::kActorSlot && fc::aim::kPlayer == CoopNaviPos::kPlayer);
static_assert(fc::aim::kSlotLink + CoopPvpNative::kLinkActorId == fc::aim::kSlotActorId);
static_assert(fc::aim::kRushAttack == CoopEnemyForms::verb::kRushAttack);
namespace proto = coop::protocol;

constexpr std::uint64_t kActorComponents = bn::addr::kActorComponents;      // 0x270
constexpr std::uint64_t kActorName = 0x260;  // the actor's name pointer (as coop_ride.cpp Name reads a horse's)
constexpr std::uint64_t kActorPosition = CoopPuppet::addr::kActorPosition;  // 0x31c
// design-form-actions-all P2: the request, then the variation names (CoopEnemyFormsGame::kRequestBlockSize: the same
// layout as our own form's block, the names written once and never moved).
constexpr std::uint64_t kBlockSize = CoopEnemyFormsGame::kRequestBlockSize;
// design-boss-darklink-morpha-0144 B2: after it, a Dark Link body's play request (CoopMirrorBodies::PlayRequest) and
// its animation names (a cell each, written once and never moved: a played slot may keep the name's pointer).
constexpr std::uint64_t kMirrorRequestAt = (kBlockSize + 0xf) & ~std::uint64_t{0xf};
constexpr std::uint64_t kMirrorNamesAt = kMirrorRequestAt + CoopMirrorBodies::addr::kPlayRequestSize;
constexpr std::size_t kMirrorNameCells = 48;
constexpr std::uint64_t kCallerBlockSize = kMirrorNamesAt + kMirrorNameCells * CoopMirrorBodies::addr::kNameCell;
// The copy's bodies and the game's layer-mask setter (fc::Body has the citations).
constexpr std::uint64_t kLayerMaskSetter = 0x15b3a0;  // (body, u64 mask)
// design-form-swap-effect-0143 phase 2 (a CHOICE): our session's first 5 s show no swap swirl on the others' Link
// copies (a late join hears every form that is on as a repeat: no swap happened).
constexpr std::uint64_t kQuietJoinMs = 5000;
constexpr std::uint64_t kComponentPhysics = 0x50;     // [actor+0x270]+0x50
constexpr std::uint64_t kPhysicsBodies = 0x20;        // -> the body lists
constexpr std::uint64_t kBodyMask = 0x120, kBodyPendingA = 0x68, kBodyPendingB = 0x60, kPendingFlags = 0x100;
constexpr std::uint64_t kPendingBit = 1ull << 14;
constexpr std::int32_t kMaxBodyList = 64;  // (a sanity bound for the read)
static_assert(fc::Copies::kCopyNode == CoopEnemyFormsGame::kNoNode, "a copy asks as the game's own node-less ask");
// design-form-move P1: the copy's whole transform (fc::SnapNow / WriteSnap name the offsets; they are the puppets').
static_assert(fc::kSnapPosition == CoopPuppet::addr::kActorPosition);
// design-form-move round 5 fact 17: the controller's COMMANDED forward speed (what feeds a walk clip): the float at
// inner+0x1d8, inner = cct+0x28, cct = [[[[[actor+0x270]+0x50]+0x20]+0x10]+8] (the chain CoopMoveProbe::Read walks:
// QueryPhysicsCctGetForwardSpeedMps main+0x2aa9e40, ExecutePhysicsCctSetForwardSpeedMps main+0x278bcc0). Log only.
constexpr std::uint64_t kCctInner = 0x28;
constexpr std::uint64_t kInnerCommandedSpeed = 0x1d8;
constexpr int kCopyAnimFirst = 6;   // "form copy anim" lines of a copy's first frames
constexpr int kCopyAnimMax = 24;    // ... and on each verb change, at most this many a copy
constexpr std::uint64_t kCopyGapEvery = 600;  // "form copy: gap" line every this many sets of a copy (10 s)

// design-form-move round 5 P2 (2): a kind's locomotion verbs and whether its move is a hop (fact 19: Kind::hop, true
// for the Blue and Red Tektite only, form-move round-5 P1).
fc::Loco LocoOf(const std::optional<std::string>& enemy) {
    if (!enemy) {
        return {};
    }
    for (const CoopEnemyForms::Kind& k : CoopEnemyForms::kKinds) {
        if (k.enemy == *enemy) {
            return {k.walk, k.run, k.hop};
        }
    }
    return {};
}
static_assert(fc::kSnapRotation == CoopPuppet::addr::kActorRotation);
static_assert(fc::kSnapPositionPending == CoopPuppet::addr::kActorPositionRequest);
static_assert(fc::kSnapRotationPending == CoopPuppet::addr::kActorRotationRequest);
constexpr int kTransformSetsSaid = 3;  // "whole transform set" logged for the first sets of a copy
// design-form-attack A3m: a sensor body's live layer, [[body+0x150]+8] & 0x3f (design-form-attack section 3, read in
// the game's per-body layer setter main+0x8d53c0, dump c_051.cpp f_71008d53c0), for NC1's log line only.
constexpr std::uint64_t kBodyLayerCell = 0x150, kLayerWord = 8;
constexpr std::uint32_t kLayerBits = 0x3f;
// The Foe copy bit of a copy's key (KeyOf): a PvP switch is a new key, so the copy director deletes the old actor
// and makes the other one (CoopSpawn::Copy: a copy that changes kind comes with a new key). Bits 32-39 hold the player.
constexpr std::uint64_t kFoeKeyBit = 1ull << 40;
constexpr std::uint64_t kMirrorKeyBit = 1ull << 41;  // design-boss-darklink-morpha-0144 B2: a Dark Link body

// The copy's bodies as the game's OneshotChangeForceNoHitMode walks them (fc::Body), each list on its own. A part
// unread: skipped.
struct BodyLists {
    std::vector<fc::Body> entities;
    std::vector<fc::Body> sensors;
};
BodyLists ReadBodies(CoopPuppet::Guest& guest, std::uint64_t actor) {
    BodyLists out;
    std::uint64_t table = 0, physics = 0, lists = 0;
    if (actor == 0 || !guest.Read(actor + kActorComponents, &table, sizeof table) || table == 0 ||
        !guest.Read(table + kComponentPhysics, &physics, sizeof physics) || physics == 0 ||
        !guest.Read(physics + kPhysicsBodies, &lists, sizeof lists) || lists == 0) {
        return out;
    }
    constexpr std::array<std::pair<std::uint64_t, std::uint64_t>, 2> kLists{{{0x18, 0x20}, {0x38, 0x40}}};
    for (const auto& [count_at, list_at] : kLists) {
        std::vector<fc::Body>& into = count_at == 0x18 ? out.entities : out.sensors;
        std::int32_t n = 0;
        std::uint64_t list = 0;
        if (!guest.Read(lists + count_at, &n, sizeof n) || n <= 0 || n > kMaxBodyList ||
            !guest.Read(lists + list_at, &list, sizeof list) || list == 0) {
            continue;
        }
        for (std::int32_t i = 0; i < n; ++i) {
            std::uint64_t entry = 0, group = 0, items = 0;
            std::int32_t m = 0;
            if (!guest.Read(list + 8 * static_cast<std::uint64_t>(i), &entry, sizeof entry) || entry == 0 ||
                !guest.Read(entry + 8, &group, sizeof group) || group == 0 ||
                !guest.Read(group + 0x10, &m, sizeof m) || m <= 0 || m > kMaxBodyList ||
                !guest.Read(group + 0x18, &items, sizeof items) || items == 0) {
                continue;
            }
            for (std::int32_t j = 0; j < m; ++j) {
                fc::Body b;
                std::uint64_t a = 0, pending = 0, flags = 0;
                if (!guest.Read(items + 0x18 * static_cast<std::uint64_t>(j) + 8, &b.body, sizeof b.body) ||
                    b.body == 0 || !guest.Read(b.body + kBodyMask, &b.mask, sizeof b.mask) ||
                    !guest.Read(b.body + kBodyPendingA, &a, sizeof a) ||
                    !guest.Read(b.body + kBodyPendingB, &pending, sizeof pending)) {
                    continue;
                }
                b.settled = a == 0 && (pending == 0 || (guest.Read(pending + kPendingFlags, &flags, sizeof flags) &&
                                                        (flags & kPendingBit) == 0));
                into.push_back(b);
            }
        }
    }
    return out;
}

// A3m step 1b: the bodies a copy's clear sets to mask 0 (fc::ClearsSensors: a Foe keeps its sensors).
std::vector<std::uint64_t> ToClear(const BodyLists& lists, bool foe) {
    std::vector<fc::Body> bodies = lists.entities;
    if (fc::ClearsSensors(foe)) {
        bodies.insert(bodies.end(), lists.sensors.begin(), lists.sensors.end());
    }
    return fc::BodiesToClear(bodies);
}

// NC1's first line: each sensor body's live layer ("7 7 8 8": 8 EnemyAttack, PhiveConfig LayerSensorCollection).
std::string SensorLayers(CoopPuppet::Guest& guest, const std::vector<fc::Body>& sensors) {
    std::string out;
    for (const fc::Body& b : sensors) {
        std::uint64_t cell = 0;
        std::uint32_t word = 0;
        if (!out.empty()) {
            out += ' ';
        }
        if (guest.Read(b.body + kBodyLayerCell, &cell, sizeof cell) && cell != 0 &&
            guest.Read(cell + kLayerWord, &word, sizeof word)) {
            out += std::to_string(word & kLayerBits);
        } else {
            out += '?';
        }
    }
    return out.empty() ? std::string("none read") : out;
}

std::uint64_t SteadyMs() {
    return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
                                          std::chrono::steady_clock::now().time_since_epoch())
                                          .count());
}

void Say(const std::string& text) {
    LOG_INFO(Core, "coop: enemy form copies: {}", text);
}

// design-form-grab phase 2 (any thread): our form's hold now (Frame sets it, the driver and the strike notes read it).
struct GrabHolder {
    std::atomic<bool> lock{false};
    std::atomic<std::uint32_t> victims{0};  // bit n: player n is held by our form
};
GrabHolder& TheGrabHolder() {
    static GrabHolder g;
    return g;
}

// Our Link's life (the Life component the DBNO glue keeps, CoopDbno::kLifeValueEntry), none: not read.
template <typename G>
std::optional<std::int32_t> OurLinkLife(G& guest) {
    const std::uint64_t comp = CoopDbno::OurLifeComponent();
    std::uint64_t value = 0;
    std::int32_t life = 0;
    if (comp == 0 || !guest.Read(comp + CoopDbno::kLifeValueEntry, &value, sizeof value) || value == 0 ||
        !guest.Read(value + 8, &life, sizeof life)) {
        return std::nullopt;
    }
    return life;
}


std::string Hex(std::uint64_t v) {
    char text[24];
    std::snprintf(text, sizeof text, "%#llx", static_cast<unsigned long long>(v));
    return text;
}

// The same switch as our own form (coop_enemy_forms.h SwitchOn: the Mods tab's Enemy forms, default off, in co-op the
// host's; LICHII_COOP_ENEMY_FORMS "0" / "1" over it; always off while CoopEnemyForms::kBuilt is false).
bool FormsSwitchNow() {
    static const std::optional<std::string> env = []() -> std::optional<std::string> {
#ifdef _WIN32
        char* value = nullptr;
        std::size_t size = 0;
        if (_dupenv_s(&value, &size, "LICHII_COOP_ENEMY_FORMS") != 0 || value == nullptr) {
            return std::nullopt;
        }
        std::string v(value);
        std::free(value);
        return v;
#else
        const char* value = std::getenv("LICHII_COOP_ENEMY_FORMS");
        return value == nullptr ? std::nullopt : std::optional<std::string>(value);
#endif
    }();
    return CoopEnemyForms::SwitchOn(env ? env->c_str() : nullptr, CoopEnemyForms::TabSwitch());
}

// That, or Heroes vs Villains on (fc::CopiesOn). Off: a peer's PLAYER_FORM, FORM_MOVES and KILL_CREDIT are dropped
// unread in OnEvent, and Frame's Stop deletes every copy and shows their Link again (forms-default-off-0140: read live,
// the switch may change mid-game).
bool SwitchOnNow() {
    return fc::CopiesOn(FormsSwitchNow(), CoopHvMode::InForce().on);
}

std::set<std::string> InstalledCopies() {
    // Every mod folder's coop_puppet.json under LoadDir/<title id>, as our own form's InstalledForms reads them.
    std::set<std::string> copies;
    std::error_code ec;
    const auto title = CoopPackDir::ModsDir();
    // ++ with an error_code: a folder gone or denied mid-scan ends the scan instead of throwing.
    for (std::filesystem::directory_iterator it(title, ec), end; !ec && it != end; it.increment(ec)) {
        const auto& mod = *it;
        std::ifstream in(mod.path() / "coop_puppet.json", std::ios::binary);
        if (!in) {
            continue;
        }
        const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        copies.merge(fc::PackCopiesIn(text));
    }
    return copies;
}

static_assert(kFormCopyKeyBit == CoopSpawn::Director::kFormCopyKeyBit, "PoseTargets reads the copy director's keys");

std::uint64_t KeyOf(std::uint8_t player, std::uint32_t epoch, bool foe) {
    return CoopSpawn::Director::kFormCopyKeyBit | (foe ? kFoeKeyBit : 0) | (std::uint64_t{player} << 32) | epoch;
}

// design-boss-darklink-morpha-0144 B2: another player's Dark Link body (their MIRROR_BODY epoch).
std::uint64_t MirrorKeyOf(std::uint8_t player, std::uint32_t epoch) {
    return CoopSpawn::Director::kFormCopyKeyBit | kMirrorKeyBit | (std::uint64_t{player} << 32) | epoch;
}

// What the threads share.
struct Shared {
    std::mutex mutex;  // everything below
    fc::Copies copies;
    fc::Sender sender;
    bool resend = false;  // a player joined
    std::uint8_t self = 0;  // our player number (the session's client), 0 not known
    bool ours_on = false;
    std::uint32_t ours_epoch = 0;
    std::string ours_kind;
    // The present thread to the caller: the copies wanted now and their players' places.
    struct Target {
        std::uint64_t key = 0;
        std::uint8_t player = 0;
        std::uint32_t epoch = 0;
        std::array<float, 3> at{};
        bool foe = false;   // A3m: the Foe (its sensors kept)
        bool held = false;  // A3m 1c: its delete is held (our Link rides it): asked Wait once, nothing else
        std::optional<fc::Rows> rows;  // design-form-move P1: the sampled rotation as rows (none: place only)
        bool bsa = true;    // false: a spirit's fairy (no BSA: live with its actor, placed by the director)
        // design-boss-darklink-morpha-0144 B2: another player's Dark Link (coop_mirror_bodies.h): placed at `at` and
        // facing `rows`, its sent animation played by name (`anim` at `frame`, heard at `heard_ms`); no move is
        // asked of it, no Link is hidden for it, it is no one's form.
        bool mirror = false;
        std::string anim;
        float frame = 0.0f;
        std::uint64_t heard_ms = 0;
    };
    std::uint64_t main_base = 0;
    std::vector<Target> targets;
    // The caller to the present thread: the keys whose copy is on our actor list.
    std::set<std::uint64_t> live;
    // A3m 1c, the caller to the present thread: our Link's Rider as this frame read it (C17).
    std::uint64_t ridden_key = 0;  // the copy our Rider rides (0: none of ours)
    std::set<std::uint64_t> copy_ridden_keys;  // design-form-grab step 2b: Foe copies a Link copy's cell is bound to
    // design-form-grab phase 2: the Foe copy holding our Link now and its form epoch (caller thread, from the Rider
    // read), our Link's life (same read, NG5's line); the holds GRAB_STATE told us of (network thread in, present out);
    // NG5's watch over one hold of ours (any thread: the Life-step hook's refusals).
    std::optional<cg::Sender::Hold> grab_hold;
    std::optional<std::int32_t> our_life;
    cg::Pairs grab_pairs;
    std::vector<std::string> grab_lines;
    cg::OwnBiteWatch grab_bites;
    bool rider_any = false;        // it rides something
    bool rider_idle = true;        // its state is idle

    // The wraps' side (any game thread): each live copy's BSA.
    std::mutex bsa_mutex;
    std::set<std::uint64_t> bsas;  // (bsa_mutex)
    std::atomic<std::size_t> bsa_count{0};
    // A3m (NC1's second line): each live Foe copy's actor and its player (bsa_mutex).
    std::map<std::uint64_t, std::uint8_t> foes;
    std::atomic<std::size_t> foe_count{0};
    // fix-form-copy-reactions-0143: per live copy BSA, the newest own hit reaction the game ran on it (OnRequest,
    // SteadyMs; bsa_mutex), for fc::SkipSentReaction on a Foe.
    std::map<std::uint64_t, std::uint64_t> own_reaction_ms;
    std::atomic<std::uint32_t> foe_hits{0};
    // fix-owner5c-u9: Foe contacts on our Link that took nothing (sum <= 0: guard, invincible frames, a no-life hit),
    // logged at the first 8 and powers of 2.
    std::atomic<std::uint32_t> foe_zero{0};
    // fix-owner5c-u9: the kind words of the newest real scream seen here (LearnScreamKind; scream_mutex).
    std::mutex scream_mutex;
    std::optional<std::array<std::uint32_t, CoopObjects::kPvpKindWords>> scream_kind;
    // design-form-damage D3 step 3: Foe hits the Life step saw, for the next TakeFoeHurts (foe_hit_mutex).
    std::mutex foe_hit_mutex;
    std::vector<fc::FoeHit> foe_hit_queue;
    // fix-owner8-form-attacks: the move each player's Foe copy was asked last (the caller; read at a Foe hit for its
    // state, fc::HitStatusOf: the Freezard's / Dodongo's breath is its BasicAttack). Indexed by player number.
    std::array<std::atomic<std::int32_t>, 256> foe_verb{};
};
constexpr std::size_t kFoeHitsQueued = 32;

Shared& TheShared() {
    static Shared s;
    return s;
}

// The caller: the calc thread's side, one game call at a time.
class Caller {
public:
    std::optional<CoopPuppet::Call> Next(CoopPuppet::Guest& guest, bool after_call, std::uint64_t result,
                                         std::uint64_t /*now_ms*/) {
        if (after_call) {
            Answer(guest, result);
        } else {
            NewFrame(guest);
        }
        if (main_ == 0 || states_.empty()) {
            return std::nullopt;
        }
        if (block_ == 0) {
            if (malloc_tried_) {
                return std::nullopt;
            }
            malloc_tried_ = true;
            CoopPuppet::Call c;
            c.function = main_ + bn::addr::kMalloc;
            c.x[0] = kCallerBlockSize;  // (B2: the Dark Link bodies' play request and names after the forms' block)
            pending_ = Pending::malloc;
            return c;
        }
        for (auto& [key, st] : states_) {
            if (st.bsa == 0) {
                continue;
            }
            if (!st.clear.empty()) {
                // Pushes nothing: each of its bodies to layer mask 0, through the game's own setter.
                const std::uint64_t body = st.clear.back();
                st.clear.pop_back();
                CoopPuppet::Call c;
                c.function = main_ + kLayerMaskSetter;
                c.x[0] = body;
                c.x[1] = 0;
                pending_ = Pending::layer;
                return c;
            }
            if (st.held) {
                // A3m 1c: under our riding Link it takes ONE Wait (its grab module's own exit = the game's own
                // release, NC3) and nothing else: no place, no move, until the held delete runs.
                if (!st.wait_done) {
                    proto::BossAction wait;
                    wait.verb = CoopEnemyForms::verb::kWait;
                    if (auto call = Ask(guest, key, st, wait, st.done)) {
                        // (a3m n1: "once" = one ask that went out: a failed block write is tried again next frame)
                        st.wait_done = true;
                        Say("foe copy P" + std::to_string(st.player) + ": asked Wait once (held under our Link)");
                        return call;
                    }
                }
                continue;
            }
            if (cg::StepFor(st.grabbed).place == false) {
                // design-form-grab phase 1: it holds our Link (the game's own grab): not placed, not asked; its own
                // grab module bites and lets go (MaxRestraintFrame / the mash). Its moves wait (Copies::HoldBack).
                continue;
            }
            if (!st.snap_done && st.target_known) {
                st.snap_done = true;
                NoteGap(st);
                // design-form-move P1: the player's whole transform (place AND facing), then ONE call of the game's
                // own physics-aware setter (as our form's Link, coop_form_anchor.cpp).
                const auto plan = fc::SnapNow(st.at, st.rows_at, st.target, st.rows_want);
                const fc::WriteFn write = [&guest](std::uint64_t at, const void* data, std::size_t size) {
                    return guest.Write(at, data, size);
                };
                if (plan && fc::WriteSnap(write, st.actor, *plan, st.target, st.rows_want)) {
                    st.at = st.target;
                    st.last_set = st.target;  // (fix-form-puppet-mirror-0144: NoteGap's own step starts here)
                    if (plan->rows) {
                        st.rows_at = st.rows_want;
                        if (st.sets_said < kTransformSetsSaid) {
                            ++st.sets_said;
                            char yaw[16];
                            std::snprintf(yaw, sizeof yaw, "%.1f", fc::YawDegrees(*st.rows_want));
                            Say("form copy: player " + std::to_string(st.player) +
                                " whole transform set (facing yaw " + yaw + ")");
                        }
                    }
                    CoopPuppet::Call c;
                    c.function = main_ + CoopPuppet::addr::kSetMatrix;
                    c.x[0] = st.actor;
                    c.x[1] = 0;
                    pending_ = Pending::setter;
                    return c;
                }
            }
            if (st.mirror) {
                // design-boss-darklink-morpha-0144 B2: no move is asked of a Dark Link body; its sent animation is played.
                if (!st.move_done) {
                    st.move_done = true;
                    if (auto call = MirrorPlay(guest, st)) {
                        return call;
                    }
                }
                continue;
            }
            if (!st.move_done) {
                // design-forms-native-463 P1 (a): asked at once, with no AI node (the copy has none), never gated.
                st.move_done = true;
                if (auto call = Move(guest, key, st)) {
                    return call;
                }
            }
            if (st.aim_due) {
                // Row 4 (a): after the charge's ask, our Link into its Target slots (one ActorLink::Set per slot).
                if (auto call = Aim(guest, st)) {
                    return call;
                }
            }
        }
        return std::nullopt;
    }

private:
    enum class Pending : std::uint8_t { none, malloc, setter, layer, move, aim, mirror };
    CoopNpcAnim::Resync mirror_resync_;  // design-boss-copy-smooth-0151 P1: Dark Link bodies' frame sets
    struct State {
        std::uint8_t player = 0;
        std::uint32_t epoch = 0;
        std::uint64_t actor = 0;
        std::uint64_t bsa = 0;
        std::array<float, 3> at{};      // the copy's place (this frame's read)
        std::array<float, 3> target{};  // its player's sampled place
        std::optional<fc::Rows> rows_at;    // the copy's own rotation rows (this frame's read; none: unread)
        std::optional<fc::Rows> rows_want;  // its player's sampled rotation as rows (none: place only)
        bool target_known = false;
        std::uint32_t done = 0;  // the seq of the newest move asked (fc::Copies::After)
        fc::Copies::AskClock ask_clock;  // fix-form-puppet-mirror-0144: each move asked once the body shown has it
        std::vector<std::uint64_t> clear;  // bodies still to set to layer mask 0 this frame
        bool foe = false;        // A3m: the Foe copy (its sensors are not cleared)
        bool held = false;       // A3m 1c: its delete is held under our riding Link
        bool wait_done = false;  // its one Wait of this hold asked
        bool grabbed = false;    // design-form-grab phase 1: it holds our Link now (CoopFormGrab::Held): no place, no ask
        bool said_layers = false;
        // This frame's:
        bool snap_done = false;
        bool move_done = false;
        // Said once:
        bool said_live = false;
        bool said_drive = false;
        int sets_said = 0;              // design-form-move P1 (3): "whole transform set" lines of this copy
        bool said_no_rotation = false;  // "has no rotation in the sample" (once a copy)
        int refusals = 0;
        std::uint32_t asks_noted = 0;
        std::uint32_t scream_seq = 0;  // fix-owner5c-u9: the scream move whose hit was judged (once per scream)
        // design-form-move round 5 P2:
        fc::Loco loco;                            // its player's kind (PLAYER_FORM)
        std::optional<proto::FormMove> repeat;    // the move asked every frame until the next (design-forms-487 R1 (6))
        bool repeat_lead = false;                 // ... a walk / run: its place is the lead ahead (RepeatsEachFrame)
        std::int32_t verb_now = 0;                // the verb last asked (new or repeated)
        int anim_frames_said = 0;                 // "form copy anim" lines of its first frames
        int anim_said = 0;                        // ... in all
        std::int32_t anim_verb = 0;               // the verb of the last line
        bool aim_due = false;                     // row 4 (a): our Link goes into its Target slots this frame
        std::size_t aim_next = 0;                 // ... the next of fc::aim::kAimSlots
        int aim_said = 0;                         // "charge target" lines of this copy
        std::optional<fc::Place> aim_place;       // design-form-moblin-rush-wall-0143: the charge's received place
        std::uint8_t aim_place_cleared = 0;       // ... the slots (bit n) whose game clear was called this ask
        std::optional<float> anim_last_frame;     // its AS frame last read
        std::uint64_t gap_sets = 0;               // sets measured since the last gap line
        float gap_sum_m = 0, gap_max_m = 0;     // 'own step': the copy now vs the place of the last set
        float travel_sum_m = 0, travel_max_m = 0;  // 'sample travel': the new sample vs the last set
        std::optional<std::array<float, 3>> last_set;  // the place the last set wrote (none: no set yet)
        std::uint64_t proof_ms = 0;               // fix-hv-spirit-415-0141: a spirit fairy's last proof line
        // design-boss-darklink-morpha-0144 B2: a Dark Link body (Shared::Target::mirror) and its sent animation.
        bool mirror = false;
        std::string anim;
        float frame = 0.0f;
        std::uint64_t heard_ms = 0;
        std::uint32_t mirror_plays = 0;  // plays asked of this body (the first 8 and every 64th said)
        bool mirror_said_no_as = false;
        bool mirror_said_cells = false;
    };

    void Answer(CoopPuppet::Guest& guest, std::uint64_t result) {
        const Pending was = std::exchange(pending_, Pending::none);
        switch (was) {
        case Pending::malloc:
            block_ = result;
            mirror_cells_.clear();  // (B2: a new block, no name written in it yet)
            if (block_ == 0) {
                Say("no memory for the request block from the game: asked again next frame");
            } else {
                // design-form-actions-all P2: the variation names, once (CoopEnemyFormsGame::VariantPlug).
                const CoopEnemyFormsGame::VariantPool pool = CoopEnemyFormsGame::VariantPoolBytes();
                names_ok_ = guest.Write(block_ + CoopEnemyFormsGame::kVariantPoolAt, pool.data(), pool.size());
                if (!names_ok_) {
                    Say("could not write the variation names into the copies' request block: variation moves skipped");
                }
            }
            break;
        case Pending::move: {
            const auto it = states_.find(pending_key_);
            if (it == states_.end()) {
                break;
            }
            State& st = it->second;
            if (result == bn::addr::kActionSlotBusy) {
                break;  // (asked again next frame)
            }
            st.done = pending_seq_;
            if (result != bn::addr::kActionTaken && st.refusals++ < 3) {
                Say("player " + std::to_string(st.player) + "'s copy: the game refused verb " +
                    std::to_string(pending_verb_) + " (" + std::to_string(result) + "), the next move goes on");
            }
            break;
        }
        case Pending::setter:
        case Pending::layer:
        case Pending::aim:
        case Pending::mirror:
        case Pending::none:
            break;
        }
    }

    void NewFrame(CoopPuppet::Guest& guest) {
        Shared& s = TheShared();
        std::vector<Shared::Target> targets;
        std::map<std::uint8_t, fc::Loco> locos;
        {
            std::lock_guard lock(s.mutex);
            main_ = s.main_base;
            targets = s.targets;
            for (const Shared::Target& t : targets) {
                locos[t.player] = LocoOf(s.copies.FormKindOf(t.player));
            }
        }
        if (main_ != main_seen_) {
            // A new game (or none): nothing we had is there any more.
            main_seen_ = main_;
            block_ = 0;
            names_ok_ = false;
            states_.clear();
        }
        malloc_tried_ = false;
        // A3m 1c: our Link's Rider (fact C17): riding by the game's own rule (state 1 + the link at rider+0x20,
        // CoopPuppet::ReadRider; fix-epona-seat-p3-drop-0144: the old +0x190 read never saw a ride), its state, the
        // ridden actor.
        std::uint64_t ridden = 0;
        bool rider_any = false, rider_idle = true;
        if (const auto link = CoopObjects::OurLinkActor(); link && *link != 0) {
            const CoopPuppet::RiderNow now = CoopPuppet::ReadRider(guest, *link, 0);
            if (now.read) {
                rider_any = now.riding_any;
                rider_idle = now.state == 0;
                ridden = now.ridden;
            }
        }
        std::uint64_t ridden_key = 0;
        std::set<std::uint64_t> copy_ridden_keys;
        std::map<std::uint64_t, std::uint8_t> foes;
        const auto live = CoopSpawn::TheDirector().Live();
        std::map<std::uint64_t, State> next;
        std::set<std::uint64_t> live_keys;
        for (const Shared::Target& t : targets) {
            State st;
            if (const auto it = states_.find(t.key); it != states_.end()) {
                st = it->second;
            }
            st.player = t.player;
            st.epoch = t.epoch;
            st.target = t.at;
            st.rows_want = fc::RowsUsable(t.rows) ? t.rows : std::nullopt;
            st.target_known = !t.held;  // (held: stays where it holds our Link)
            st.foe = t.foe;
            if (!t.held) {
                st.wait_done = false;  // (a next hold asks its own Wait)
            }
            st.held = t.held;
            st.snap_done = st.move_done = false;
            st.mirror = t.mirror;  // (B2: a Dark Link body and what it is to play now)
            st.anim = t.anim;
            st.frame = t.frame;
            st.heard_ms = t.heard_ms;
            st.loco = locos[t.player];
            std::uint64_t actor = 0;
            if (const auto it = live.find(t.key); it != live.end()) {
                actor = it->second;
            }
            std::uint64_t table = 0, bsa = 0;
            if (actor == 0 || !CoopFairy::ActorPresent(guest, actor) ||
                !guest.Read(actor + kActorComponents, &table, sizeof table) || table == 0 ||
                (t.bsa && (!guest.Read(table + bn::addr::kComponentBsa, &bsa, sizeof bsa) || bsa == 0)) ||
                !guest.Read(actor + kActorPosition, st.at.data(), sizeof st.at)) {
                actor = 0;
                bsa = 0;
            }
            st.rows_at.reset();
            if (fc::Rows rows{}; actor != 0 && guest.Read(actor + fc::kSnapRotation, rows.data(), sizeof rows)) {
                st.rows_at = rows;
            }
            if (actor != st.actor) {
                // Made (or made again): its driving starts afresh, from the newest move.
                if (st.actor != 0) {
                    SayGap(st);
                }
                st.done = 0;
                st.ask_clock = {};  // (fix-form-puppet-mirror-0144: its newest move waits for its body once)
                st.last_set.reset();
                st.repeat.reset();
                st.verb_now = 0;
                st.anim_frames_said = st.anim_said = 0;
                st.anim_verb = 0;
                st.anim_last_frame.reset();
                st.said_drive = false;
                st.sets_said = 0;
                st.said_no_rotation = false;
                if (actor != 0) {
                    Say("player " + std::to_string(t.player) + "'s copy is live (actor " + Hex(actor) + ", BSA " +
                        Hex(bsa) + ")");
                    if (!t.bsa) {
                        // R6 (2026-12-09): the spirit's fairy was listed at the Villain's place yet not seen. Her
                        // actor's two visible bits (the ones a parked puppet has cleared, Director::kNativeHideBits):
                        // said once, and set when the game left them clear (her AI, which may show her, is taken out).
                        constexpr std::uint32_t kShow = CoopPuppet::Director::kNativeHideBits;
                        std::uint32_t flags = 0;
                        const bool read = guest.Read(actor + CoopCharColours::kActorFlags, &flags, sizeof flags);
                        const bool set = read && (flags & kShow) != kShow &&
                                         guest.Fetch32(actor + CoopCharColours::kActorFlags, kShow, 0, nullptr);
                        Say("spirit fairy P" + std::to_string(t.player) + ": visible bits " +
                            (read ? Hex(flags & kShow) : std::string("unread")) + " of " + Hex(kShow) +
                            (set ? ", set" : ""));
                    }
                }
            }
            st.actor = actor;
            st.bsa = bsa;
            if (actor != 0 && !t.bsa) {
                // fix-hv-spirit-415-0141 (issue 415: the Heroes saw nothing at the spirit's place, its copy made): every
                // 5 s a spirit's fairy says where the game has it, its player's place and whether the game draws it
                // (the actor's two visible bits at +0x4AC, as CoopFairy's proof line and Director::kNativeHideBits).
                const std::uint64_t now = SteadyMs();
                if (st.proof_ms == 0 || now - st.proof_ms >= 5000) {
                    st.proof_ms = now;
                    constexpr std::uint32_t kVisibleBits = 0x800000u | 0x10000u;
                    std::uint32_t flags = 0;
                    const bool flags_ok = guest.Read(actor + 0x4AC, &flags, sizeof flags);
                    char text[200];
                    std::snprintf(text, sizeof text,
                                  "spirit fairy P%u at (%.2f, %.2f, %.2f), their place (%.2f, %.2f, %.2f), drawn %s "
                                  "(visible bits %#x)",
                                  unsigned(t.player), st.at[0], st.at[1], st.at[2], t.at[0], t.at[1], t.at[2],
                                  !flags_ok ? "unread" : (flags & kVisibleBits) == kVisibleBits ? "yes" : "no",
                                  flags & kVisibleBits);
                    Say(text);
                }
            } else if (actor == 0) {
                st.proof_ms = 0;
            }
            if (actor != 0 && !st.rows_want && !st.said_no_rotation) {
                st.said_no_rotation = true;
                Say("form copy: player " + std::to_string(t.player) + " has no rotation in the sample: place only");
            }
            st.clear.clear();
            if (actor != 0) {
                const BodyLists lists = ReadBodies(guest, actor);
                st.clear = ToClear(lists, st.foe);
                if (st.foe && !st.said_layers && !lists.sensors.empty()) {
                    // NC1's first line: the Foe's sensors as the game has them now (8 = EnemyAttack: live).
                    st.said_layers = true;
                    Say("foe copy P" + std::to_string(t.player) + ": sensor layers " + SensorLayers(guest, lists.sensors) +
                        " (kept: its attack sensors hit our Link as the enemy's)");
                }
                live_keys.insert(t.key);
                if (st.foe) {
                    foes.emplace(actor, t.player);
                    if (CoopPuppet::GrabCopyRidesHost(actor)) {
                        copy_ridden_keys.insert(t.key);  // (step 2b: its delete waits for the copy's unbind)
                    }
                }
                if (ridden != 0 && ridden == actor) {
                    ridden_key = t.key;
                }
            }
            next.emplace(t.key, std::move(st));
        }
        for (auto& [key, st] : states_) {
            if (st.actor != 0 && !next.contains(key)) {
                SayGap(st);  // (the copy went: its last gap line)
            }
        }
        states_ = std::move(next);
        // design-form-grab phase 1 (G11): held = our Rider rides a live Foe copy (the form starter's held_riding is
        // read in coop_enemy_forms_game.cpp, which runs solo too: review-0140-e-2 F1).
        cg::RiderRead read;
        read.rides_any = rider_any;
        if (const auto it = states_.find(ridden_key); ridden_key != 0 && it != states_.end() && it->second.foe) {
            read.foe_player = it->second.player;
        }
        if (rider_any && ridden != 0 && ridden_key == 0) {
            std::uint64_t name_at = 0;
            std::array<char, 64> name{};
            if (guest.Read(ridden + kActorName, &name_at, sizeof name_at) && name_at != 0 &&
                guest.Read(name_at, name.data(), name.size() - 1)) {
                read.ridden_is_horse = CoopRide::IsHorse(std::string_view(name.data(), strnlen(name.data(), name.size())));
            }
        }
        const auto holder = cg::Held(read);
        for (auto& [key, st] : states_) {
            st.grabbed = holder && key == ridden_key;
        }
        if (const auto line = grab_watch_.Step(holder)) {
            Say(*line);
        }
        {
            std::lock_guard lock(s.bsa_mutex);
            std::set<std::uint64_t> bsas;
            for (const auto& [key, st] : states_) {
                if (st.bsa != 0) {
                    bsas.insert(st.bsa);
                }
            }
            s.bsas = std::move(bsas);
            s.bsa_count.store(s.bsas.size(), std::memory_order_release);
            std::erase_if(s.own_reaction_ms, [&](const auto& e) { return !s.bsas.contains(e.first); });
            // design-form-damage D3 step 1: each player's live Foe is their hit body and lock-on target there.
            std::array<std::uint64_t, proto::kMaxPlayers + 1> foe_of{};
            for (const auto& [actor, player] : foes) {
                if (player < foe_of.size()) foe_of[player] = actor;
            }
            CoopPuppet::TheDirector().SetFormFoes(foe_of);
            s.foes = std::move(foes);
            s.foe_count.store(s.foes.size(), std::memory_order_release);
        }
        std::lock_guard lock(s.mutex);
        s.live = std::move(live_keys);
        // design-form-sound: each live copy's own sound user, for the count log (the copy's action makes its sounds).
        std::vector<CoopLinkSound::FormCopy> sound;
        for (const auto& [key, st] : states_) {
            if (st.actor != 0) {
                sound.push_back({CoopLinkSound::SoundUserOf(st.actor, [&guest](std::uint64_t a, void* o, std::size_t n) {
                                     return guest.Read(a, o, n);
                                 }),
                                 st.mirror ? "P" + std::to_string(st.player) + "'s Dark Link"
                                           : "P" + std::to_string(st.player) + "'s " +
                                                 s.copies.FormKindOf(st.player).value_or("form")});
            }
        }
        CoopLinkSound::SetFormCopies(sound);
        s.ridden_key = ridden_key;
        s.copy_ridden_keys = std::move(copy_ridden_keys);
        s.rider_any = rider_any;
        s.rider_idle = rider_idle;
        // design-form-grab phase 2 step 1: who holds our Link (the Foe copy's player and form epoch) for GRAB_STATE.
        s.grab_hold.reset();
        if (holder) {
            if (const auto it = states_.find(ridden_key); it != states_.end()) {
                s.grab_hold = cg::Sender::Hold{*holder, it->second.epoch};
            }
        }
        s.our_life = OurLinkLife(guest);
        // design-form-grab phase 1 step 2: the holder's moves are kept, not asked, until the game's own release.
        if (grab_held_ && grab_held_ != holder) {
            s.copies.HoldBack(*grab_held_, false);  // (also when its copy is gone: never left held)
        }
        if (holder) {
            s.copies.HoldBack(*holder, true);
        }
        grab_held_ = holder;
    }

    // design-boss-darklink-morpha-0144 B2: a Dark Link body plays its player's Dark Link's slot 0: the sent name by the
    // game's play call (the one behind 'objects: copy ... plays'; its brain asks nothing, so nothing plays over it but
    // the world's own reactions), then its frame by the game's setter when more than CoopMirrorBodies::kFrameSlack off.
    std::optional<CoopPuppet::Call> MirrorPlay(CoopPuppet::Guest& guest, State& st) {
        namespace mb = CoopMirrorBodies;
        const mb::ReadFn read = [&guest](std::uint64_t at, void* out, std::size_t size) {
            return guest.Read(at, out, size);
        };
        const std::string who = "dark link body P" + std::to_string(st.player);
        const std::uint64_t controller = mb::AsController(read, st.actor);
        if (controller == 0) {
            if (!st.mirror_said_no_as) {
                st.mirror_said_no_as = true;
                Say(who + ": no AS read on its actor " + Hex(st.actor) + ": shown, not played");
            }
            return std::nullopt;
        }
        const std::string now_name = mb::SlotName(read, controller);
        const float want_frame = mb::FrameNow(st.frame, st.heard_ms, SteadyMs());
        switch (mb::Decide(now_name, mb::SlotFrame(read, controller), st.anim, want_frame)) {
        case mb::PlayStep::none:
            return std::nullopt;
        case mb::PlayStep::frame: {
            // design-boss-copy-smooth-0151 P1 (jitter-b): at most once a second per body and none again while its
            // sets do not take (the game's setter seeks the player, not the +0x10c timer it is compared by).
            const auto now_frame = mb::SlotFrame(read, controller);
            const float gap = now_frame ? std::fabs(*now_frame - want_frame) : std::numeric_limits<float>::infinity();
            const auto verdict = mirror_resync_.Check(st.actor, st.anim, gap, SteadyMs());
            if (verdict == CoopNpcAnim::Resync::Verdict::give_up) {
                Say(who + ": its frame sets on '" + st.anim + "' do not take: left to its own playback");
            }
            if (verdict != CoopNpcAnim::Resync::Verdict::set) {
                return std::nullopt;
            }
            CoopPuppet::Call c;
            c.function = main_ + mb::addr::kSetAsFrame;
            c.x[0] = controller;
            c.x[1] = 0;
            c.s0 = want_frame;
            pending_ = Pending::mirror;
            return c;
        }
        case mb::PlayStep::play:
            break;
        }
        const std::uint64_t text = MirrorCell(guest, st.anim);
        if (text == 0) {
            if (!st.mirror_said_cells) {
                st.mirror_said_cells = true;
                Say(who + ": no name cell left for '" + st.anim + "' (" + std::to_string(kMirrorNameCells) +
                    " names written): not played");
            }
            return std::nullopt;
        }
        const auto request = mb::PlayRequest(st.actor, text);
        if (!guest.Write(block_ + kMirrorRequestAt, request.data(), request.size())) {
            return std::nullopt;
        }
        if (st.mirror_plays < 8 || st.mirror_plays % 64 == 0) {
            // The proving line of B2's first step: the body stands with its brain asking nothing and plays what was sent.
            Say(who + " plays '" + st.anim + "' (slot 0 had '" + now_name + "'; its brain asks nothing, no hit given or taken)");
        }
        ++st.mirror_plays;
        CoopPuppet::Call c;
        c.function = main_ + CoopPuppet::addr::kPlayAs;
        c.x[0] = block_ + kMirrorRequestAt;
        pending_ = Pending::mirror;
        return c;
    }

    // The block's cell holding `name` (written once), or 0 when the cells are full or the name too long.
    std::uint64_t MirrorCell(CoopPuppet::Guest& guest, const std::string& name) {
        if (const auto it = mirror_cells_.find(name); it != mirror_cells_.end()) {
            return it->second;
        }
        if (name.size() >= CoopMirrorBodies::addr::kNameCell || mirror_cells_.size() >= kMirrorNameCells) {
            return 0;
        }
        const std::uint64_t at = block_ + kMirrorNamesAt + CoopMirrorBodies::addr::kNameCell * mirror_cells_.size();
        std::array<char, CoopMirrorBodies::addr::kNameCell> text{};
        std::memcpy(text.data(), name.data(), name.size());
        if (!guest.Write(at, text.data(), text.size())) {
            return 0;
        }
        mirror_cells_.emplace(name, at);
        return at;
    }

    std::optional<CoopPuppet::Call> Move(CoopPuppet::Guest& guest, std::uint64_t key, State& st) {
        Shared& s = TheShared();
        fc::Copies::Next next;
        std::string kind;
        {
            std::lock_guard lock(s.mutex);
            next = s.copies.After(st.player, st.epoch, st.done);
            kind = s.copies.FormKindOf(st.player).value_or(std::string());
        }
        LookAfterScream(guest);
        if (!st.said_drive) {
            st.said_drive = true;
            Say("player " + std::to_string(st.player) + "'s copy: their moves drive it now (asked with no AI node)");
        }
        const std::uint64_t now_ms = SteadyMs();
        st.ask_clock.See(st.epoch, st.done, next.moves, now_ms);
        std::optional<fc::Copies::Ask> ask = fc::Copies::AskNow(st.actor != 0, next.moves, st.done);
        if (ask && !st.ask_clock.Due(ask->move.seq, now_ms, fc::Copies::AskWaitMs(CoopShowDelay::Us(st.player)))) {
            ask.reset();  // fix-form-puppet-mirror-0144: held for the body shown; the previous move repeats meanwhile
        }
        const bool fresh = ask.has_value();
        if (fresh) {
            // design-form-move round 5 P2 (2): a locomotion verb is asked again every frame until the next verb.
            // design-forms-487 R1 (6): every verb (Wait and abilities too) is asked again each frame until the next one;
            // only a walk / run gets the lead place.
            // fix-form-copy-reactions-0143: a reaction is asked once and never repeated (Copies::RepeatOf).
            st.repeat = fc::Copies::RepeatOf(ask->move);
            st.repeat_lead = fc::RepeatsEachFrame(ask->move.action.verb, st.loco, ask->move.variant);
        } else if (st.repeat) {
            std::optional<std::int32_t> slot;
            if (std::int32_t v = 0; guest.Read(bn::addr::ActionVerbAt(st.bsa, 0), &v, sizeof v)) {
                slot = v;
            }
            ask = fc::Copies::RepeatNow(st.actor != 0, st.repeat, slot, st.target,
                                        st.rows_want ? st.rows_want : st.rows_at, st.repeat_lead);
        }
        NoteAnim(guest, st, ask ? ask->move.action.verb : st.verb_now);
        if (!ask) {
            return std::nullopt;
        }
        const proto::FormMove& move = ask->move;
        if (fresh && st.foe) {
            std::optional<std::uint64_t> own;
            {
                std::lock_guard lock(s.bsa_mutex);
                if (const auto it = s.own_reaction_ms.find(st.bsa); it != s.own_reaction_ms.end()) own = it->second;
            }
            if (fc::SkipSentReaction(true, move.action.verb, own, SteadyMs())) {
                // fix-form-copy-reactions-0143: this hit already shows on the Foe here (its own reaction): once only.
                st.done = move.seq;
                st.repeat.reset();
                Say("form copy: player " + std::to_string(st.player) + " reaction verb " +
                    std::to_string(move.action.verb) + " skipped (seq " + std::to_string(move.seq) +
                    "): the Foe already showed this hit");
                return std::nullopt;
            }
        }
        st.verb_now = move.action.verb;
        // design-form-moblin-rush-wall-0143: every copy asked the charge (Foe or not): our Link (Aim, AimsAtUs) or the
        // place its player's game charged at (places[0], the sender's rush place), as its form's own slots hold it.
        st.aim_due = move.action.verb == fc::aim::kRushAttack;
        st.aim_next = 0;
        st.aim_place = fc::RushPlace(move.action.verb, move.action.places[0]);
        st.aim_place_cleared = 0;
        if (st.foe) {
            TheShared().foe_verb[st.player].store(move.action.verb, std::memory_order_relaxed);
        }
        if (fresh && (st.asks_noted < 12 || st.asks_noted % 50 == 0)) {
            std::int32_t slot = -1;
            guest.Read(bn::addr::ActionVerbAt(st.bsa, 0), &slot, sizeof slot);
            Say("form copy: player " + std::to_string(st.player) + " verb " + std::to_string(move.action.verb) +
                (move.variant.empty() ? std::string() : ":" + move.variant) + " seq " + std::to_string(move.seq) +
                " asked (slot was " + std::to_string(slot) + ", after " +
                std::to_string(st.ask_clock.WaitedMs(move.seq, now_ms)) + " ms)");
        }
        if (fresh) {
            ++st.asks_noted;  // (a per-frame repeat is not logged as an ask)
        }
        // design-form-actions-all P2 step 2: the sent variation as the request's plug (Ask). A name we have no slot
        // for (not a row of ours: an older / newer build) is never asked as the plain command: the move is passed over.
        if (!move.variant.empty() && !PlugFor(move.variant)) {
            st.done = move.seq;
            st.repeat.reset();  // (design-forms-487 R1 (6): a passed-over move is not repeated either)
            if (st.refusals++ < 3) {
                Say("player " + std::to_string(st.player) + "'s copy: no slot for variation '" + move.variant +
                    "' (verb " + std::to_string(move.action.verb) + "): passed over");
            }
            return std::nullopt;
        }
        if (fresh && fc::SentReaction(move.action.verb)) {
            // fix-form-copy-reactions-0143: their form's own reaction (a hit, a freeze, its death), asked once.
            Say("form copy: player " + std::to_string(st.player) + " reaction verb " +
                std::to_string(move.action.verb) + " asked (seq " + std::to_string(move.seq) + ")");
            if (move.action.verb == CoopEnemyForms::verb::kInterruptDie) {
                std::lock_guard lock(s.mutex);
                s.copies.Died(st.player, st.epoch);  // (its death plays out; then it is not made again)
            }
        }
        if (fresh && st.foe && move.seq != st.scream_seq && fc::IsScreamAsk(kind, move)) {
            Scream(guest, st, move, kind);
        }
        proto::BossAction action = move.action;
        action.changed = ask->changed;
        return Ask(guest, key, st, action, move.seq, move.variant);
    }

    // Row 4 (a), NEXT2-30: the charge's target on our game. The Foe copy judges the hit here and swings only at a target
    // its own Target component holds, so when it is asked RushAttack and our Link is in its reach (and, in Heroes vs
    // Villains, on the side its player aims at), our Link goes into its slots fc::aim::kAimSlots: kind, affiliation,
    // place and the has-place flag written, then the slot's ActorLink set through the game's own Set (only when it
    // names another actor). One slot per call; none when nothing is to change.
    std::optional<CoopPuppet::Call> Aim(CoopPuppet::Guest& guest, State& st) {
        const auto done = [&st]() -> std::optional<CoopPuppet::Call> {
            st.aim_due = false;
            st.aim_next = 0;
            return std::nullopt;
        };
        if (st.actor == 0) {
            return done();
        }
        const auto link = CoopObjects::OurLinkActor();
        fc::Place link_at{};
        std::uint32_t link_id = CoopPvpNative::kNoLockId;
        // design-form-moblin-rush-wall-0143: not at our Link (no Link here, Heroes vs Villains does not aim at us, a
        // plain co-op copy, or out of reach): the place its player's form charged at (AimPlace).
        if (!link || !CoopActorLive::LiveIn(guest, *link) ||  // (fix-crash-gohma-fight-update-0152)
            !guest.Read(*link + kActorPosition, link_at.data(), sizeof link_at) ||
            !guest.Read(*link + CoopPvpNative::kActorId, &link_id, sizeof link_id) || link_id == CoopPvpNative::kNoLockId) {
            return AimPlace(guest, st);
        }
        if (const proto::HvSettings hv = CoopHvMode::InForce();
            hv.on && !CoopHvSide::AimAt(CoopPvp::On(), hv, CoopHvSideGame::SideOf(st.player), CoopHvSideGame::MySide())) {
            return AimPlace(guest, st);
        }
        if (!fc::AimsAtUs(st.verb_now, st.foe, st.at, link_at)) {
            return AimPlace(guest, st);
        }
        std::uint64_t table = 0, component = 0;
        if (!guest.Read(st.actor + kActorComponents, &table, sizeof table) || table == 0 ||
            !guest.Read(table + CoopBrainState::addr::kComponentTarget, &component, sizeof component)) {
            component = 0;
        }
        while (st.aim_next < fc::aim::kAimSlots.size()) {
            const std::uint32_t n = fc::aim::kAimSlots[st.aim_next++];
            const auto slot = fc::AimSlotAt(component, n);
            if (!slot) {
                if (st.aim_said++ < 4) {
                    Say("foe copy P" + std::to_string(st.player) + ": no Target component: the charge has no target");
                }
                return done();
            }
            std::uint32_t id = 0, flags = 0;
            std::uint8_t kind = 0;
            if (!guest.Read(slot->actor_id, &id, sizeof id) || !guest.Read(slot->kind, &kind, sizeof kind) ||
                !guest.Read(slot->flags, &flags, sizeof flags)) {
                continue;
            }
            const std::uint8_t player = fc::aim::kPlayer, actor_kind = fc::aim::kActorKind;
            flags |= fc::aim::kHasPlace;
            guest.Write(slot->place, link_at.data(), sizeof link_at);
            guest.Write(slot->affiliation, &player, sizeof player);
            guest.Write(slot->flags, &flags, sizeof flags);
            guest.Write(slot->kind, &actor_kind, sizeof actor_kind);
            if (!fc::AimLinkStale(id, kind, link_id)) {
                continue;
            }
            if (st.aim_said < 8) {
                ++st.aim_said;
                Say("foe copy P" + std::to_string(st.player) + ": its charge targets our Link (Target slot " +
                    std::to_string(n) + ", it held id " + std::to_string(id) + ")");
            }
            CoopPuppet::Call c;
            c.function = main_ + CoopPvpNative::kActorLinkSet;
            c.x[0] = slot->link;
            c.x[1] = *link;
            c.x[2] = 0;
            pending_ = Pending::aim;
            return c;
        }
        return done();
    }

    // design-form-moblin-rush-wall-0143: the copy's charge with no target here: its player's rush place (FORM_MOVES'
    // places[0]) into its Target slots 0 and 1 as the game's own OneShotTargetSetFromPosAndRot puts a place (the slot
    // clear main+0x891ca0, then fc::PutRushPlace). A slot already holding this place is left alone (no call a frame).
    std::optional<CoopPuppet::Call> AimPlace(CoopPuppet::Guest& guest, State& st) {
        const auto done = [&st]() -> std::optional<CoopPuppet::Call> {
            st.aim_due = false;
            st.aim_next = 0;
            return std::nullopt;
        };
        if (!st.aim_place) {
            return done();
        }
        std::uint64_t table = 0, component = 0;
        if (!guest.Read(st.actor + kActorComponents, &table, sizeof table) || table == 0 ||
            !guest.Read(table + CoopBrainState::addr::kComponentTarget, &component, sizeof component)) {
            return done();
        }
        while (st.aim_next < fc::aim::kAimSlots.size()) {
            const std::uint32_t n = fc::aim::kAimSlots[st.aim_next];
            const auto slot = fc::AimSlotAt(component, n);
            if (!slot) {
                if (st.aim_said++ < 4) {
                    Say("form copy P" + std::to_string(st.player) + ": no Target component: the charge runs on the spot");
                }
                return done();
            }
            std::uint8_t kind = 0, flags = 0;
            fc::Place at{};
            if (!guest.Read(slot->kind, &kind, sizeof kind) || !guest.Read(slot->flags, &flags, sizeof flags) ||
                !guest.Read(slot->place, at.data(), sizeof at)) {
                ++st.aim_next;
                continue;
            }
            const std::uint8_t bit = static_cast<std::uint8_t>(1u << n);
            switch (fc::AimPlaceStep(kind, flags, at, *st.aim_place, (st.aim_place_cleared & bit) != 0)) {
            case fc::PlaceStep::done:
                ++st.aim_next;
                continue;
            case fc::PlaceStep::clear: {
                st.aim_place_cleared |= bit;
                CoopPuppet::Call c;
                c.function = main_ + fc::aim::kTargetSlotClear;
                c.x[0] = slot->slot;
                c.x[1] = 0;
                c.x[2] = 0;
                pending_ = Pending::aim;
                return c;  // (back here after it: the same slot's writes)
            }
            case fc::PlaceStep::write:
                st.aim_place_cleared &= static_cast<std::uint8_t>(~bit);
                ++st.aim_next;
                if (fc::PutRushPlace(guest, *slot, *st.aim_place) && st.aim_said < 8) {
                    ++st.aim_said;
                    Say("form copy P" + std::to_string(st.player) + ": its charge runs to its player's place (Target slot " +
                        std::to_string(n) + ")");
                }
                continue;
            }
        }
        return done();
    }

    // fix-owner5c-u9 (owner5c 8c): a formed player's ReDead / Gibdo scream on its Foe copy. The copy has no AI node, so
    // the scream's own sensor attack (on the AI's target) touches nobody: our Link takes the scream here when it stands
    // in its reach. Once per scream.
    // fix-owner8-form-attacks: u9 replayed the scream as a no-life hit and it froze nobody (owner 12-09 game 2: "our
    // Link plays 'LockOnWait' 0.5 s after P1's scream hit (NOT frozen)"): the hit record does not carry the state. Now
    // our Link is held in the Player's own SleepParalysis for its 210 frames (CoopPvpStunGame, Reaction::
    // sleep_paralysis: the request path the nut's Paralyze takes); our form on: its input door is shut as long.
    void Scream(CoopPuppet::Guest& guest, State& st, const proto::FormMove& move, const std::string& kind) {
        st.scream_seq = move.seq;
        const std::string who = "form foe: P" + std::to_string(st.player) + "'s " + kind + " scream (seq " +
                                std::to_string(move.seq) + ") on its copy";
        fc::Place link{};
        const auto actor = CoopObjects::OurLinkActor();
        if (st.actor == 0 || !actor || *actor == 0 || !guest.Read(*actor + kActorPosition, link.data(), sizeof link)) {
            Say(who + ": our Link's place not read: no scream hit");
            return;
        }
        const float dx = link[0] - st.at[0], dz = link[2] - st.at[2];
        char metres[48];
        std::snprintf(metres, sizeof metres, "%.1f m, %.1f m up", static_cast<double>(std::sqrt(dx * dx + dz * dz)),
                      static_cast<double>(link[1] - st.at[1]));
        const fc::ScreamReach reach = fc::ScreamReaches(st.at, st.rows_at, link);
        if (reach != fc::ScreamReach::in) {
            Say(who + ": our Link " + metres + ", " + std::string(fc::ScreamReachName(reach)) + ": not frozen");
            return;
        }
        const bool form_on = CoopEnemyFormsGame::OurFormOn();
        if (!CoopPvpStunGame::Start(st.player, move.seq, form_on, false, CoopPvpStun::Reaction::sleep_paralysis)) {
            Say(who + ": our Link " + metres + ", in its reach: a stun runs or just ended, not held again");
            return;
        }
        Say(who + ": our Link " + metres + ", in its reach: our " + (form_on ? "form" : "Link") + " held in " +
            CoopPvpStun::RuleOf(CoopPvpStun::Reaction::sleep_paralysis).name + " " +
            std::to_string(CoopPvpStun::RuleOf(CoopPvpStun::Reaction::sleep_paralysis).hold_ms) + " ms, no life");
        if (!form_on) {
            scream_look_at_ = std::chrono::steady_clock::now() + std::chrono::milliseconds(500);
            scream_look_player_ = st.player;
        }
    }

    // fix-owner5c-u9: whether the scream hit froze our Link: its AS command 0.5 s after it was asked ('Paralysis' when
    // frozen, as the row 230 look reads), once.
    void LookAfterScream(CoopPuppet::Guest& guest) {
        if (!scream_look_at_ || std::chrono::steady_clock::now() < *scream_look_at_) {
            return;
        }
        scream_look_at_.reset();
        const auto actor = CoopObjects::OurLinkActor();
        const std::string playing = actor && *actor != 0
                                        ? CoopPuppet::Director::PlayingCommand(guest, *actor).value_or("unread")
                                        : std::string("unread");
        Say("form foe: our Link plays '" + playing + "' 0.5 s after P" + std::to_string(scream_look_player_) +
            "'s scream hit" + (playing.find("Paralysis") != std::string::npos ? " (frozen)" : " (NOT frozen)"));
    }

    // design-form-actions-all P2: the address of variation `name` in our request block (none: no slot, names unwritten).
    std::optional<std::uint64_t> PlugFor(std::string_view name) const {
        return names_ok_ ? CoopEnemyFormsGame::VariantPlug(block_, name) : std::nullopt;
    }

    // One ask of the request action verb on the copy, with no AI node (Copies::kCopyNode); `seq` the move's (st.done
    // after the answer). `variant` (design-form-actions-all P2): its variation, asked as the request's plug, as our own
    // form asks it (P1 step 3); the same path for a plain copy and a Foe copy (design P2 step 4).
    std::optional<CoopPuppet::Call> Ask(CoopPuppet::Guest& guest, std::uint64_t key, const State& st,
                                        const proto::BossAction& action, std::uint32_t seq,
                                        std::string_view variant = {}) {
        bn::Request r = bn::RequestFromAction(action, fc::Copies::kCopyNode);
        if (!variant.empty()) {
            const auto plug = PlugFor(variant);
            if (!plug) {
                return std::nullopt;  // (Move checked it: never the plain command instead)
            }
            CoopEnemyFormsGame::PutPlug(r, plug);
        }
        if (!guest.Write(block_, r.data(), r.size())) {
            return std::nullopt;
        }
        CoopPuppet::Call c;
        c.function = main_ + bn::addr::kRequestActionVerb;
        c.x[0] = st.bsa;
        c.x[1] = block_;
        c.x[2] = action.changed ? 1 : 0;
        c.copy_game = true;  // (what its move makes, a shot, is a copy's: harmless here, docs/objects.md)
        pending_ = Pending::move;
        pending_key_ = key;
        pending_seq_ = seq;
        pending_verb_ = action.verb;
        return c;
    }

    // design-form-move round 5 P2 (2), gate G6: the copy's own step between two sets. fix-form-puppet-mirror-0144: split
    // in two. 'Own step': its place now vs the place the LAST set wrote (what its own module moved it); 'sample
    // travel': the new sample vs that last set (its player's move in one frame: a slow frame of two games on one PC
    // makes it long). Before, one number (the copy before the set vs the NEW sample) held both, so the sample's own
    // travel read as the copy's step. The 0.50 m bound and its DESIGN QUESTION apply to the own step only.
    static void NoteGap(State& st) {
        if (st.actor == 0 || !st.last_set) {
            return;
        }
        const auto flat = [](const std::array<float, 3>& a, const std::array<float, 3>& b) {
            const float dx = a[0] - b[0], dz = a[2] - b[2];
            return std::sqrt(dx * dx + dz * dz);
        };
        const float gap = flat(st.at, *st.last_set), travel = flat(st.target, *st.last_set);
        if (!std::isfinite(gap) || !std::isfinite(travel) || gap > 1.0f || travel > 1.0f) {
            return;  // (a placement: a jump over 1 m is a plain set, not a step)
        }
        ++st.gap_sets;
        st.gap_sum_m += gap;
        st.gap_max_m = std::max(st.gap_max_m, gap);
        st.travel_sum_m += travel;
        st.travel_max_m = std::max(st.travel_max_m, travel);
        if (st.gap_sets >= kCopyGapEvery) {
            SayGap(st);
        }
    }
    static void SayGap(State& st) {
        if (st.gap_sets == 0) {
            return;
        }
        const float n = static_cast<float>(st.gap_sets);
        char text[160];
        std::snprintf(text, sizeof text,
                      "own step max %.3f m, mean %.3f m; sample travel max %.3f m, mean %.3f m; over %llu sets",
                      static_cast<double>(st.gap_max_m), static_cast<double>(st.gap_sum_m / n),
                      static_cast<double>(st.travel_max_m), static_cast<double>(st.travel_sum_m / n),
                      static_cast<unsigned long long>(st.gap_sets));
        const float bound = fc::GapBoundM();
        char over[96];
        std::snprintf(over, sizeof over, " (own step bound %.2f m%s)", static_cast<double>(bound),
                      st.gap_max_m > bound ? ": over it, DESIGN QUESTION, design-form-move G6" : "");
        Say("form copy: player " + std::to_string(st.player) + " gap at each set: " + text + over);
        st.gap_sets = 0;
        st.gap_sum_m = st.gap_max_m = 0;
        st.travel_sum_m = st.travel_max_m = 0;
    }

    // design-form-move round 5 P2 (3), N4 (i)/(iii): what the copy plays: its AS command, the controller's commanded speed (fact 17) and its move state (CoopMoveProbe: the ground check).
    void NoteAnim(CoopPuppet::Guest& guest, State& st, std::int32_t verb) {
        if (st.actor == 0) {
            return;
        }
        // (design-forms-487: no "frame advancing" any more: slot +0xe8 is the default morph length, a constant on
        // form bodies, so it read "no" on 64 of 64 lines)
        const bool first = st.anim_frames_said < kCopyAnimFirst;
        const bool changed = verb != st.anim_verb;
        if (st.anim_said >= kCopyAnimMax || (!first && !changed)) {
            return;
        }
        if (first) {
            ++st.anim_frames_said;
        }
        ++st.anim_said;
        st.anim_verb = verb;
        const CoopMoveProbe::ReadWord read = [&guest](std::uint64_t a) -> std::optional<std::uint64_t> {
            std::uint64_t v = 0;
            if (!guest.Read(a, &v, sizeof v)) {
                return std::nullopt;
            }
            return v;
        };
        const auto move = CoopMoveProbe::Read(read, st.actor);
        std::string speed = "unread";
        if (float v = 0; move && guest.Read(move->cct + kCctInner + kInnerCommandedSpeed, &v, sizeof v) &&
                         std::isfinite(v)) {
            char text[24];
            std::snprintf(text, sizeof text, "%.2f m/s", static_cast<double>(v));
            speed = text;
        }
        Say("form copy anim: player " + std::to_string(st.player) + " verb " + std::to_string(verb) +
            ", AS command " + CoopPuppet::Director::PlayingCommand(guest, st.actor).value_or(std::string("unread")) +
            ", cmd speed " + speed + ", ground " +
            (move ? "move state type " + std::to_string(move->type) : std::string("unread")) +
            (st.repeat ? " (repeated each frame)" : ""));
    }

    Pending pending_ = Pending::none;
    cg::Watch grab_watch_;                    // design-form-grab phase 1: the held / let go log
    std::optional<std::uint8_t> grab_held_;   // the player whose moves are held back now
    std::uint64_t pending_key_ = 0;
    std::uint32_t pending_seq_ = 0;
    std::int32_t pending_verb_ = 0;
    std::uint64_t main_ = 0;
    std::uint64_t main_seen_ = 0;
    std::uint64_t block_ = 0;
    bool names_ok_ = false;  // the variation names are in block_
    bool malloc_tried_ = false;
    std::map<std::string, std::uint64_t> mirror_cells_;  // B2: each Dark Link animation name's cell in block_
    std::map<std::uint64_t, State> states_;
    std::optional<std::chrono::steady_clock::time_point> scream_look_at_;  // fix-owner5c-u9 (LookAfterScream)
    std::uint8_t scream_look_player_ = 0;
};

Caller& TheCaller() {
    static Caller c;
    return c;
}

// design-form-swap-effect-0143 phase 2: a body `player`'s Link copy is now (their slot or their shown look donor's,
// never a fresh spare), the shown one first; 0 when none is live here.
CoopFormSwapEffect::Starters::Body LinkCopyOf(const std::vector<CoopPuppet::Director::SlotView>& slots,
                                              std::uint8_t player) {
    CoopFormSwapEffect::Starters::Body any;
    for (const auto& slot : slots) {
        if (slot.phase != CoopPuppet::Phase::live || slot.actor == 0 || slot.number >= CoopPuppet::kFreshBase ||
            CoopPuppet::PlayerOf(slot.number) != player) {
            continue;
        }
        if (!slot.parked && slot.seen != CoopPuppet::Show::hide) {
            return {slot.actor, true};
        }
        if (any.actor == 0) {
            any = {slot.actor, false};
        }
    }
    return any;
}

// Phase 2: the swirl's caller (registered by the first swap seen here); asks nothing while no Starter is busy.
void UseSwapCaller() {
    static const bool registered = [] {
        CoopSvc::AddCaller(CoopCallerOrders::kFormSwapCopies, [](CoopPuppet::Guest& guest, bool after_call,
                                                                 std::uint64_t result, std::uint64_t now_ms) {
            auto& starters = CoopFormSwapEffect::TheCopyStarters();
            if (!after_call && !starters.Busy()) {
                return std::optional<CoopPuppet::Call>{};
            }
            static std::vector<CoopPuppet::Director::SlotView> slots;
            if (!after_call) {
                slots = CoopPuppet::TheDirector().Slots();  // (once a frame, only while a swirl is asked or runs)
            }
            std::uint64_t main = 0;
            {
                Shared& s = TheShared();
                std::lock_guard lock(s.mutex);
                main = s.main_base;
            }
            return starters.Next(
                guest, after_call, result, now_ms, main,
                [](std::uint8_t player) { return LinkCopyOf(slots, player); },
                [](const std::string& text) { Say("form copy: " + text); });
        });
        return true;
    }();
    (void)registered;
}

void UseCaller() {
    static const bool registered = [] {
        CoopSpawn::UseDirector();  // (the copies are made by the copy director)
        CoopSvc::AddCaller(CoopCallerOrders::kFormCopies, [](CoopPuppet::Guest& guest, bool after_call,
                                                             std::uint64_t result, std::uint64_t now_ms) {
            return TheCaller().Next(guest, after_call, result, now_ms);
        });
        return true;
    }();
    (void)registered;
}

// The present thread's side.
struct FrameSide {
    std::optional<std::set<std::string>> pack;  // the installed packs' copies (read once)
    bool drawing = false;
    std::set<std::uint64_t> asked;  // keys asked from the director (for the log lines)
    // A3m: last frame's copies (their director entry and target), the Foe copies' held deletes (step 1c), and
    // which copy each player's form was last said to be (step 3).
    std::map<std::uint64_t, CoopSpawn::Copy> shown_copies;
    std::map<std::uint64_t, Shared::Target> shown_targets;
    std::map<std::uint64_t, fc::Hold> holds;
    std::map<std::uint8_t, bool> foe_said;
    cg::Sender grab_sender;  // design-form-grab phase 2: GRAB_STATE of the holds on our Link
    std::string grab_gear;   // phase 3 (NG4): our shield and tunic when the hold began ("" none)
    std::uint64_t session_since_ms = 0;  // swap effect: when this session began here (0: no session)
    bool forms_were_on = false;          // design-boss-darklink-morpha-0144 B2: the forms switch last frame
    bool mirror_no_pack_said = false;    // ... "the puppet pack has no CoopFormCopy_MiddleBoss_DarkLink" (once)
    bool HasFoe() const {
        return std::any_of(shown_targets.begin(), shown_targets.end(), [](const auto& e) { return e.second.foe; });
    }
};

// design-form-grab step 2b (present thread): each held player's ride host for the puppet director (CoopPuppet::
// SetGrabRideHost): our own live form when we hold them, else the holder's Foe copy here (FoeCopyOf's table), 0 none.
// Said once per change ("grab: copy ride host ...").
void PublishRideHosts(Shared& s, const std::array<std::pair<cg::RideHost, std::uint8_t>, 32>& rides) {
    static std::array<std::uint64_t, 32> said{};
    for (std::uint8_t v = 1; v < 32; ++v) {
        std::uint64_t actor = 0;
        if (rides[v].first == cg::RideHost::our_form) {
            actor = CoopEnemyFormsGame::OurFormActor();
        } else if (rides[v].first == cg::RideHost::holder_copy && s.foe_count.load(std::memory_order_acquire) != 0) {
            std::lock_guard lock(s.bsa_mutex);
            for (const auto& [foe, player] : s.foes) {
                if (player == rides[v].second) {
                    actor = foe;
                    break;
                }
            }
        }
        CoopPuppet::SetGrabRideHost(v, actor);
        if (actor != said[v]) {
            said[v] = actor;
            Say(actor != 0 ? "grab: copy ride host for P" + std::to_string(v) + ": P" +
                                 std::to_string(rides[v].second) + "'s " +
                                 (rides[v].first == cg::RideHost::our_form ? "form (ours)" : "foe copy") + " " + Hex(actor)
                           : "grab: copy ride host for P" + std::to_string(v) + ": none");
        }
    }
}

void ClearRideHosts() {
    for (std::uint8_t v = 1; v < 32; ++v) {
        CoopPuppet::SetGrabRideHost(v, 0);
    }
}

// design-form-grab phase 2, present thread (Frame, in a session): step 1, the holds on our Link said as GRAB_STATE
// (the victim's game owns each hold); the others' holds kept (OnEvent) and expired; steps 3 + 4, our form's lock and
// no-strike victims while a pair names it, NG5's watch begun and ended with the pair.
void GrabFrame(Shared& s, FrameSide& f, coop::host::Session* session, std::uint64_t now_ms) {
    std::vector<proto::GrabState> out;
    std::vector<std::string> lines;
    cg::HolderStep h;
    std::optional<cg::Sender::Hold> was;
    std::array<std::pair<cg::RideHost, std::uint8_t>, 32> rides{};
    {
        std::lock_guard lock(s.mutex);
        was = f.grab_sender.Current();
        // (an off: the holder's form or copy went = holder_gone, else the game's own release)
        const proto::GrabEnd why = was && !s.copies.FormKindOf(was->holder) ? proto::GrabEnd::holder_gone
                                                                           : proto::GrabEnd::released;
        out = f.grab_sender.Tick(s.grab_hold, why, now_ms);
        lines.swap(s.grab_lines);
        for (auto& l : s.grab_pairs.Expire(now_ms)) {
            lines.push_back(std::move(l));
        }
        h = cg::HolderFor(s.grab_pairs, s.self, s.ours_on, s.ours_epoch);
        GrabHolder& g = TheGrabHolder();
        const bool locked = g.lock.load(std::memory_order_acquire);
        if (h.lock && !locked) {
            s.grab_bites.Begin(s.our_life);
            lines.push_back("grab: our form holds P" + std::to_string(h.victims.front()) +
                            " (their game's own hold): our form asks nothing new and strikes nobody held until off");
        } else if (!h.lock && locked) {
            if (const auto end = s.grab_bites.End(s.our_life)) {
                lines.push_back(*end);
            }
            lines.push_back("grab: our form's hold is over: the pad drives it again");
        }
        std::uint32_t mask = 0;
        for (const std::uint8_t v : h.victims) {
            if (v < 32) {
                mask |= 1u << v;
            }
        }
        g.victims.store(mask, std::memory_order_release);
        g.lock.store(h.lock, std::memory_order_release);
        // Step 2b (off by default: CoopPuppet::GrabCopyRide): whose form each held player's Link copy rides here.
        const bool ride_on = CoopPuppet::GrabCopyRide();
        for (std::uint8_t v = 1; v < 32; ++v) {
            const auto pair = s.grab_pairs.Of(v);
            const cg::RideHost kind = cg::CopyRideHost(ride_on, pair, v, s.self, s.ours_on, s.ours_epoch);
            rides[v] = {kind, pair ? pair->holder : std::uint8_t{0}};
        }
    }
    PublishRideHosts(s, rides);
    for (const proto::GrabState& m : out) {
        const bool sent = session->with_client([&](coop::net::Client& c) { return c.send(m); });
        if (!(was && m.On() && was->holder == m.holder && was->epoch == m.epoch)) {  // (the 500 ms repeats unsaid)
            lines.push_back("grab: GRAB_STATE " + std::string(m.On() ? "on" : "off") + " (P" +
                            std::to_string(m.holder) + "'s form, epoch " + std::to_string(m.epoch) + ", seq " +
                            std::to_string(m.seq) +
                            (m.On() ? std::string() : ", " + cg::Pairs::EndName(m.End())) + ")" +
                            (sent ? "" : " (not sent)"));
        }
    }
    // Phase 3 (NG4's line): our shield and tunic at a hold's start and end (the sampler's last PLAYER_EQUIP): a Like
    // Like's swallow takes nothing (its Foe's attack entry 0 has no theft attributes); "CHANGED" = NG4 fails.
    for (const proto::GrabState& m : out) {
        std::string gear = "shield ? tunic ?";
        if (const auto& e = session->sampler().last_equipment()) {
            gear = "shield " + e->shield.value_or("-") + ", tunic " + e->armor.value_or("-");
        }
        if (m.On()) {
            if (was && was->holder == m.holder && was->epoch == m.epoch) {
                continue;  // (a 500 ms repeat)
            }
            f.grab_gear = gear;
            lines.push_back("grab: our equipment before the hold: " + gear);
        } else if (!f.grab_gear.empty()) {
            lines.push_back("grab: our equipment after the hold: " + gear +
                            (gear == f.grab_gear ? " (same)" : " (CHANGED from " + f.grab_gear + ")"));
            f.grab_gear.clear();
        }
    }
    for (const auto& l : lines) {
        Say(l);
    }
}

FrameSide& TheFrameSide() {
    static FrameSide f;
    return f;
}

void Stop(Shared& s, FrameSide& f) {
    if (f.drawing) {
        CoopSpawn::TheDirector().SetFormCopies(0, {});
        f.drawing = false;
        f.asked.clear();
    }
    f.shown_copies.clear();
    f.shown_targets.clear();
    f.holds.clear();
    f.foe_said.clear();
    f.grab_sender.Reset();  // (the seq goes on: the others keep our last seq while the session lasts)
    ClearRideHosts();       // step 2b: no pair, no ride (each ridden copy gets off by the game's get-off)
    TheGrabHolder().lock.store(false, std::memory_order_release);
    TheGrabHolder().victims.store(0, std::memory_order_release);
    std::lock_guard lock(s.mutex);
    s.copies.Clear();
    s.grab_pairs.Clear();
    if (const auto line = s.grab_bites.End(std::nullopt)) {
        Say(*line + " (session over)");
    }
    s.sender.Reset();
    s.resend = false;
    s.targets.clear();
    s.main_base = 0;
    s.live.clear();
}

}  // namespace

void SetOurs(bool on, std::uint64_t epoch, std::string_view kind) {
    Shared& s = TheShared();
    std::lock_guard lock(s.mutex);
    s.ours_on = on;
    s.ours_epoch = static_cast<std::uint32_t>(epoch);
    s.ours_kind = std::string(kind);
}

void OurMoveTaken(const coop::protocol::BossAction& action, std::string_view variant) {
    Shared& s = TheShared();
    std::lock_guard lock(s.mutex);
    if (s.ours_on) {
        s.sender.Taken(s.ours_epoch, action, variant);
        // design-forms-control-452 P4: each move the others' copies get (first 12 a form, then every 50th).
        const std::uint32_t seq = s.sender.Seq();
        if (seq <= 12 || seq % 50 == 0) {
            Say("form copy: our verb " + std::to_string(action.verb) +
                (variant.empty() ? std::string() : ":" + std::string(variant)) + " seq " + std::to_string(seq) +
                " sent");
        }
    }
}

bool GrabLocked() noexcept {
    return TheGrabHolder().lock.load(std::memory_order_acquire);
}

bool GrabHolds(std::uint8_t player) noexcept {
    return player < 32 && (TheGrabHolder().victims.load(std::memory_order_acquire) & (1u << player)) != 0;
}

bool RefuseOwnFormBite(std::uint64_t attacker) noexcept {
    if (attacker == 0 || attacker != CoopEnemyFormsGame::OurFormActor()) {
        return false;
    }
    std::optional<std::string> line;
    {
        Shared& s = TheShared();
        std::lock_guard lock(s.mutex);
        line = s.grab_bites.Bite();
        static bool said_outside = false;
        if (!s.grab_bites.On() && !std::exchange(said_outside, true)) {
            line = "grab: our own form's hit on our Link refused (no hold of ours)";
        }
    }
    if (line) {
        Say(*line);
    }
    return true;
}

namespace {

std::optional<std::uint32_t> CounterHash(std::string_view enemy) {
    const auto c = CoopEnemyFormsUnlock::CounterFor(enemy);
    return c ? std::optional<std::uint32_t>(c->hash) : std::nullopt;
}

// The network thread, forms on or off here (our game sends KILL_CREDIT either way): a rename, and KILL_OWED for
// KillsFrame.
void KillsEvent(const coop::net::Event& event) {
    auto& kills = CoopKillOwed::TheKills();
    if (event.kind == coop::net::EventKind::player_renamed && !event.rename_refused) {
        std::lock_guard lock(kills.mutex);
        kills.ledger.Renamed(event.text, event.nickname);
    } else if (event.kind == coop::net::EventKind::message) {
        if (const auto* owed = std::get_if<proto::KillOwed>(&event.message)) {
            std::lock_guard lock(kills.mutex);
            if (owed->settled) {
                kills.ledger.Settled(*owed);
            } else if (kills.in.size() < 256) {  // (one not taken comes again)
                kills.in.push_back(*owed);
            }
        }
    }
}

// The present thread, each frame of a session: the kills owed to us are counted and answered (with no save in play:
// not answered, they come again), and the ones we owe go again until answered. With the forms off none is owed (a
// Heroes vs Villains session with the forms off too: its kills are not counted).
void KillsFrame(coop::host::Session& session) {
    std::vector<proto::KillOwed> send;
    std::vector<std::string> lines;
    std::uint8_t ours = 0;
    session.with_client([&](coop::net::Client& c) {
        const std::uint8_t self = c.player_number();
        ours = self;
        CoopKillOwed::Roster players;
        for (const auto& p : c.players()) {
            if (!p.self) {
                players.emplace(p.number, p.nickname);
            }
        }
        auto& kills = CoopKillOwed::TheKills();
        {
            std::lock_guard lock(kills.mutex);
            kills.ledger.Forms(FormsSwitchNow());
            kills.ledger.Session(players, c.room());
            const bool in_play = CoopEnemyFormsUnlock::InPlay();
            for (const auto& owed : std::exchange(kills.in, {})) {
                if (self == 0 || owed.to != self || owed.player_number == self || !in_play) {
                    continue;
                }
                bool counted = false;
                const bool settled = kills.taken.Take(owed, [&] {
                    const auto hash = CounterHash(owed.enemy);
                    counted = hash && CoopEnemyFormsUnlock::Credit(*hash);
                    return counted || !hash;  // (no counter here: nothing to count, ever)
                });
                if (counted) {
                    lines.push_back("player " + std::to_string(owed.player_number) + "'s game: the kill of its " +
                                    owed.enemy + " came again (its first message was lost): counted for our kill record");
                }
                if (settled) {
                    send.push_back({proto::kPlayerSelf, owed.player_number, owed.stream, owed.seq, true, owed.enemy});
                }
            }
            for (auto& owed : kills.ledger.Due(SteadyMs())) {
                send.push_back(std::move(owed));
            }
        }
        for (const auto& m : send) {
            c.send(m);
        }
        return true;
    });
    {
        Shared& s = TheShared();  // (with the forms off nothing else says it: a shared KILL_CREDIT needs it)
        std::lock_guard lock(s.mutex);
        s.self = ours;
    }
    for (const auto& line : lines) {
        Say(line);
    }
}

// KILL_CREDIT for us. With the forms off a shared kill only (a boss, a mini-boss fight: the save's mark that it is
// beaten, which a randomizer's tracker reads), else nothing, not even a line.
void KillCreditEvent(const proto::KillCredit& kill) {
    const bool forms = CoopEnemyFormsUnlock::InPlay();
    const bool shared = CoopEnemyFormsUnlock::SharedKill(kill.enemy);
    if (!SwitchOnNow() && !shared) {
        return;
    }
    Shared& s = TheShared();
    std::uint8_t self = 0;
    {
        std::lock_guard lock(s.mutex);
        self = s.self;
    }
    if (const auto hash = fc::CreditFor(kill, self, CounterHash)) {
        // (with no save in play it would be dropped: its KILL_OWED counts it when one is)
        const bool added = (forms || (shared && CoopEnemyFormsUnlock::SaveInPlay())) && CoopEnemyFormsUnlock::Credit(*hash);
        if (added && forms) {  // (forms off: no KILL_OWED follows, coop_kill_owed.h Ledger::Forms)
            auto& kills = CoopKillOwed::TheKills();
            std::lock_guard lock(kills.mutex);
            kills.taken.Counted(kill.enemy);
        }
        Say("player " + std::to_string(kill.player_number) + "'s game: our hit killed its " + kill.enemy +
            (added ? ": counted for our kill record" : ": not counted (dropped)"));
    }
}

}  // namespace

void OnEvent(const coop::net::Event& event) {
    KillsEvent(event);
    if (event.kind == coop::net::EventKind::message) {
        if (const auto* kill = std::get_if<proto::KillCredit>(&event.message)) {
            KillCreditEvent(*kill);
            return;
        }
    }
    Shared& s = TheShared();
    if (event.kind == coop::net::EventKind::welcomed || event.kind == coop::net::EventKind::reconnected) {
        // A new connection: a PLAYER_LEFT or a form's off sent while we were gone never came, and a player who started
        // again counts epoch and seq from 1. Nothing of theirs is kept; they hear ours again.
        std::lock_guard lock(s.mutex);
        s.copies.Clear();
        s.grab_pairs.Clear();
        s.resend = true;
        return;
    }
    if (!SwitchOnNow()) {
        return;
    }
    if (event.kind == coop::net::EventKind::player_left) {
        std::lock_guard lock(s.mutex);
        s.copies.Forget(event.player);
        s.grab_pairs.Forget(event.player);  // design-form-grab phase 2: their holds end
        return;
    }
    if (event.kind == coop::net::EventKind::player_joined) {
        std::lock_guard lock(s.mutex);
        s.resend = true;
        return;
    }
    if (event.kind != coop::net::EventKind::message) {
        return;
    }
    if (const auto* m = std::get_if<proto::PlayerForm>(&event.message)) {
        // R4 (2026-12-09): a Villain is never shown as Link, so its off holds the Link hidden for the spirit's form.
        const bool villain = CoopHvMode::InForce().on && CoopHvSideGame::SideOf(m->player_number) == proto::HvSide::villain;
        std::lock_guard lock(s.mutex);
        s.copies.Form(*m, SteadyMs(), villain ? fc::Copies::kLostHoldMs : fc::Copies::kBridgeOffMs);
    } else if (const auto* grab = std::get_if<proto::GrabState>(&event.message)) {
        // design-form-grab phase 2 step 1: a hold another game owns (it names its held player: the relayed sender).
        std::lock_guard lock(s.mutex);
        if (const auto line = s.grab_pairs.Apply(grab->player_number, *grab, SteadyMs())) {
            s.grab_lines.push_back(*line);
        }
    } else if (const auto* moves = std::get_if<proto::FormMoves>(&event.message)) {
        std::lock_guard lock(s.mutex);
        s.copies.Moves(*moves);
    }
}

void Frame(std::uint64_t main_base, const std::optional<std::string>& scene, coop::host::Session* session,
           std::uint64_t server_now_us) {
    Shared& s = TheShared();
    FrameSide& f = TheFrameSide();
    if (CoopEnemyForms::kBuilt && session != nullptr) {
        KillsFrame(*session);
    }
    if (session == nullptr) {
        f.session_since_ms = 0;  // (swap effect: the next session's first kQuietJoinMs are quiet)
        TheGrabHolder().lock.store(false, std::memory_order_release);  // (design-form-grab P2: no session, no pair)
        TheGrabHolder().victims.store(0, std::memory_order_release);
        ClearRideHosts();  // (step 2b)
    }
    // A3m 1c: with no session a Foe copy our Link rides is still held (below); nothing else is shown.
    // design-boss-darklink-morpha-0144 B2: the others' Dark Link bodies take this same copy path, with forms off too
    // (forms are opt-in, the Mods tab): then only they are made.
    const bool forms_on = SwitchOnNow();
    const bool mirrors_on = session != nullptr && CoopMirrorBodiesGame::On();
    if ((!forms_on && !mirrors_on) || main_base == 0 || (session == nullptr && f.holds.empty() && !f.HasFoe())) {
        Stop(s, f);
        return;
    }
    if (!forms_on && f.forms_were_on) {
        // (forms switched off in a session: everything of the forms goes as before B2 (the grab lock and its pairs,
        // ride hosts, held Foes too, else a hold running at the switch kept our Link's pad locked); the Dark Link
        // bodies are made again below)
        Stop(s, f);
    }
    f.forms_were_on = forms_on;
    if (!f.pack) {
        f.pack = InstalledCopies();
        const bool foes = std::any_of(f.pack->begin(), f.pack->end(), [](const std::string& a) {
            return fc::IsFoeActor(a);
        });
        Say(f.pack->empty() ? std::string("the puppet pack has no form copy (made before row 342 P3): the others' "
                                          "forms show as their Link")
                            : std::string("on: the others' forms show as the enemy") +
                                  (foes ? " (PvP on: their foe copy, whose swing hits our Link as the enemy's)"
                                        : " (the pack has no foe copy: a form never hits our Link)"));
        if (!f.pack->contains(std::string(fc::kSpiritActor))) {
            LOG_INFO(Core, "coop: hv: the puppet pack has no {}: a Villain's spirit shows as their Link (install the "
                           "pack built with the Heroes vs Villains actors)",
                     fc::kSpiritActor);
        }
    }
    const std::uint64_t now_ms = SteadyMs();
    if (session != nullptr && f.session_since_ms == 0) {
        f.session_since_ms = now_ms;
    }

    // Ours.
    std::vector<fc::Copies::Want> wants, gave_up;
    std::vector<Shared::Target> targets;
    std::vector<CoopSpawn::Copy> copies;
    if (session != nullptr && forms_on) {
        fc::Sender::Out out;
        {
            std::lock_guard lock(s.mutex);
            fc::Sender::Ours ours{s.ours_on, s.ours_epoch, s.ours_kind, scene.value_or("")};
            out = s.sender.Tick(ours, std::exchange(s.resend, false), now_ms);
        }
        if (out.form) {
            const bool sent = session->with_client([&](coop::net::Client& c) { return c.send(*out.form); });
            Say(std::string(out.form->on ? "our form " + out.form->kind + " (epoch " +
                                               std::to_string(out.form->epoch) + ") said to the others"
                                         : "back to Link said to the others") +
                (sent ? "" : " (not sent)"));
        }
        if (out.moves) {
            session->with_client([&](coop::net::Client& c) { return c.send(*out.moves); });
        }
        {
            std::uint8_t self = 0;
            session->with_client([&](coop::net::Client& c) {
                self = c.player_number();
                return true;
            });
            std::lock_guard lock(s.mutex);
            s.self = self;
        }
        GrabFrame(s, f, session, now_ms);

        // Theirs. A3m step 1: PvP on for a player as for their _Pvp body (CoopPvpNativeGame::Wants: the session's
        // PvP, our glue + pack, their PVP_NATIVE, up) -> their Foe copy when the pack has it.
        std::set<std::uint8_t> pvp;
        for (std::uint8_t n = 1; n <= proto::kMaxPlayers; ++n) {
            if (CoopPvpNativeGame::Wants(n)) {
                pvp.insert(n);
            }
        }
        {
            std::lock_guard lock(s.mutex);
            wants = s.copies.Plan(scene, *f.pack, now_ms, &gave_up, pvp);
        }
        for (const auto& g : gave_up) {
            Say("player " + std::to_string(g.player) + "'s " + g.actor + " was not made within " +
                std::to_string(fc::Copies::kMakeMs) + " ms: their Link copy stays shown for this form");
        }
        for (const auto& w : wants) {
            // A3m step 3: once per change, which copy a player's form is (PvP on: the Foe; off: the plain one).
            const auto said = f.foe_said.find(w.player);
            if (said == f.foe_said.end() || said->second != w.foe) {
                f.foe_said[w.player] = w.foe;
                // (fable-gate-0140c-3 note 1: PvP on with no Foe in the pack for this kind, Enemy_LikeLike, is said
                // as such, not as "PvP off")
                Say(w.foe ? "foe copy P" + std::to_string(w.player) + ": PvP on, " + w.actor +
                                " (its swing hits our Link as the enemy's)"
                    : pvp.contains(w.player)
                        ? "foe copy P" + std::to_string(w.player) + ": PvP on, no foe copy for this kind (" + w.actor +
                              ": plain copy, its swing never hits our Link)"
                        : "foe copy P" + std::to_string(w.player) + ": PvP off, plain copies (" + w.actor + ")");
            }
        }
        if (!wants.empty()) {
            // design-form-move P1 (1): the whole sample, place AND rotation (as rows, the puppets' QuatToMatrix).
            std::map<std::uint8_t, std::pair<CoopPuppet::Vec3, std::optional<fc::Rows>>> places;
            for (const CoopPuppet::Remote& r : CoopPuppet::Collect(session, server_now_us)) {
                std::optional<fc::Rows> rows;
                if (r.rotation) {
                    rows = CoopPuppet::QuatToMatrix(*r.rotation);
                }
                places[r.number] = {r.position, rows};
            }
            for (const auto& w : wants) {
                const auto it = places.find(w.player);
                if (it == places.end()) {
                    continue;  // (no fresh place of theirs: made once one comes)
                }
                const std::uint64_t key = KeyOf(w.player, w.epoch, w.foe);
                CoopSpawn::Copy c;
                c.key = key;
                c.actor = w.actor;
                c.position = it->second.first;
                c.position[1] += fc::LiftFor(w.actor);  // (a spirit's fairy over their place)
                c.place = !fc::HasBsa(w.actor);  // (the caller moves it; a spirit's fairy has no BSA: the director does)
                c.real = true;    // the pack's own actor by its name, never a stand-in
                targets.push_back({key, w.player, w.epoch, c.position, w.foe, false, it->second.second, fc::HasBsa(w.actor),
                                   false, {}, 0.0f, 0});
                copies.push_back(std::move(c));
                if (f.asked.insert(key).second) {
                    Say("player " + std::to_string(w.player) + " is a " + w.actor + ": asked at their place");
                }
            }
        }
    }

    // design-boss-darklink-morpha-0144 B2: each other player's Dark Link planned here (CoopMirrorBodiesGame::Frame ran
    // first), as the pack's CoopFormCopy_MiddleBoss_DarkLink at its sent place and facing; the caller plays its sent
    // animation by name. A pack without it (made without enemy forms): not shown, as before (said once).
    if (mirrors_on) {
        const std::vector<CoopMirrorBodies::Show> bodies = CoopMirrorBodiesGame::Wanted();
        if (!bodies.empty() && !f.pack->contains(std::string(CoopMirrorBodies::kCopyActor))) {
            if (!f.mirror_no_pack_said) {
                f.mirror_no_pack_said = true;
                Say("the puppet pack has no " + std::string(CoopMirrorBodies::kCopyActor) +
                    ": the others' Dark Links are not shown (a pack made without enemy forms)");
            }
        } else {
            for (const CoopMirrorBodies::Show& b : bodies) {
                const std::uint64_t key = MirrorKeyOf(b.player, b.epoch);
                CoopSpawn::Copy c;
                c.key = key;
                c.actor = std::string(CoopMirrorBodies::kCopyActor);
                c.position = {b.place[0], b.place[1], b.place[2]};
                c.place = false;  // (the caller moves it)
                c.real = true;
                targets.push_back({key, b.player, b.epoch, c.position, false, false, CoopMirrorBodies::RowsOfYaw(b.yaw), true,
                                   true, b.animation, b.frame, b.heard_ms});
                copies.push_back(std::move(c));
                if (f.asked.insert(key).second) {
                    Say("dark link body P" + std::to_string(b.player) + " (epoch " + std::to_string(b.epoch) +
                        "): asked at its place");
                }
            }
        }
    }

    // A3m step 1c: a Foe copy shown last frame and not wanted now is deleted only once our Link's Rider is free of
    // it (fc::HoldDelete); meanwhile it stays, and its player's new copy waits for it.
    fc::RiderView rider_now;
    std::uint64_t ridden_key = 0;
    std::set<std::uint64_t> copy_ridden_keys;
    {
        std::lock_guard lock(s.mutex);
        ridden_key = s.ridden_key;
        copy_ridden_keys = s.copy_ridden_keys;
        rider_now.rides_any = s.rider_any;
        rider_now.idle = s.rider_idle;
    }
    std::set<std::uint8_t> held_players;
    std::vector<CoopSpawn::Copy> held_copies;
    std::vector<Shared::Target> held_targets;
    for (const auto& [key, old] : f.shown_targets) {
        const bool wanted = std::any_of(targets.begin(), targets.end(),
                                        [&](const Shared::Target& t) { return t.key == key; });
        if (wanted || !old.foe) {
            f.holds.erase(key);
            continue;
        }
        fc::Hold& h = f.holds[key];
        fc::RiderView rider = rider_now;
        rider.rides_this = ridden_key == key;
        const bool copy_rides = copy_ridden_keys.contains(key);  // step 2b: a Link copy's cell is bound to it
        if (copy_rides) {
            rider = fc::RiderView{true, true, false};  // (held until that copy is off and unbound: GrabRideCall)
        }
        const std::string who = "foe copy P" + std::to_string(old.player);
        switch (fc::HoldDelete(h, true, rider)) {
        case fc::HoldStep::none:
        case fc::HoldStep::run:
            if (h.frames != 0) {
                Say(who + ": released after " + std::to_string(h.frames) + " frames, deleted");
            }
            f.holds.erase(key);
            continue;
        case fc::HoldStep::hold_wait: {
            std::string reason = "no longer wanted";
            {
                std::lock_guard lock(s.mutex);
                const auto kind = s.copies.FormKindOf(old.player);
                reason = !kind ? "back to Link, left or stale"
                         : std::any_of(wants.begin(), wants.end(),
                                       [&](const fc::Copies::Want& w) { return w.player == old.player && !w.foe; })
                             ? "PvP off"
                             : "kind change, scene or remake";
            }
            Say(who + (copy_rides ? ": a Link copy rides it" : ": our Link rides it") + ", delete held (" + reason + ")");
            break;
        }
        case fc::HoldStep::hold_long:
            Say(who + ": still ridden after " + std::to_string(fc::kHoldLongFrames) +
                " frames: the copy stays (DESIGN QUESTION design-form-attack: A3 held grab)");
            break;
        case fc::HoldStep::hold:
            break;
        }
        const auto copy = f.shown_copies.find(key);
        if (copy == f.shown_copies.end()) {
            f.holds.erase(key);
            continue;
        }
        held_players.insert(old.player);
        held_copies.push_back(copy->second);
        Shared::Target t = old;
        t.held = true;
        held_targets.push_back(t);
    }
    if (!held_players.empty()) {
        // The remake waits for the held delete: no second copy of that player beside the held one.
        const auto of_held = [&](std::uint8_t player) { return held_players.contains(player); };
        std::erase_if(copies, [&](const CoopSpawn::Copy& c) {
            return (c.key & kMirrorKeyBit) == 0 && of_held(static_cast<std::uint8_t>((c.key >> 32) & 0xff));
        });
        std::erase_if(targets, [&](const Shared::Target& t) { return !t.mirror && of_held(t.player); });
        std::lock_guard lock(s.mutex);
        for (const std::uint8_t p : held_players) {
            s.copies.Delay(p, now_ms);
        }
    }
    copies.insert(copies.end(), held_copies.begin(), held_copies.end());
    targets.insert(targets.end(), held_targets.begin(), held_targets.end());
    f.shown_copies.clear();
    for (const CoopSpawn::Copy& c : copies) {
        f.shown_copies.emplace(c.key, c);
    }
    f.shown_targets.clear();
    for (const Shared::Target& t : targets) {
        f.shown_targets.emplace(t.key, t);
    }

    if (!targets.empty()) {
        UseCaller();
    } else {
        // design-form-damage D3 step 1: no copy wanted, so no Foe is anyone's hit body (the caller that publishes the
        // live ones may not run again).
        CoopPuppet::TheDirector().SetFormFoes({});
    }
    std::erase_if(f.asked, [&](std::uint64_t key) {
        return std::none_of(targets.begin(), targets.end(), [&](const Shared::Target& t) { return t.key == key; });
    });
    if (f.drawing || !copies.empty()) {
        CoopSpawn::TheDirector().SetFormCopies(main_base, std::move(copies));
        f.drawing = !targets.empty();
    }
    // design-form-swap-effect-0143 phase 2: a Heroes vs Villains Villain's forms and spirit come and go quietly.
    std::set<std::uint8_t> quiet_players;
    if (CoopHvMode::InForce().on) {
        for (std::uint8_t n = 1; n <= proto::kMaxPlayers; ++n) {
            if (CoopHvSideGame::SideOf(n) == proto::HvSide::villain) quiet_players.insert(n);
        }
    }
    std::lock_guard lock(s.mutex);
    s.main_base = main_base;
    for (const auto& w : wants) {
        const std::uint64_t key = KeyOf(w.player, w.epoch, w.foe);
        s.copies.Live(w.player, w.epoch, s.live.contains(key), now_ms);
        // design-copy-giveup-retry-0141 phase 2: while the director still makes the copy (asking, loading, retrying),
        // its kMakeMs waits: the Link copy stays shown until the form copy is live; given up only with the director.
        using M = CoopSpawn::Director::Making;
        if (const M m = CoopSpawn::TheDirector().CreateState(key);
            m == M::asking || m == M::loading || m == M::retrying || m == M::queued) {
            s.copies.Delay(w.player, now_ms);  // (fix-hv-spirit-415-0141: queued too, not asked of the game yet)
        }
    }
    s.targets = std::move(targets);
    // R4 (2026-12-09): each change of who has their Link hidden, with the form, copy and hold state behind it.
    static std::set<std::uint8_t> hidden_before;
    const std::set<std::uint8_t> hidden = s.copies.HideLinkOf();
    for (const std::uint8_t n : hidden_before) {
        if (!hidden.contains(n)) Say("Link of player " + std::to_string(n) + " shown: " + s.copies.Explain(n, now_ms));
    }
    for (const std::uint8_t n : hidden) {
        if (!hidden_before.contains(n)) Say("Link of player " + std::to_string(n) + " hidden: " + s.copies.Explain(n, now_ms));
    }
    hidden_before = hidden;
    // design-form-swap-effect-0143 phase 2: the swap swirl + sound on their Link copy, from what we already know
    // (Copies::SwapStep); our session's first kQuietJoinMs (a late join: every form heard is a repeat) are quiet.
    const bool quiet_starts = f.session_since_ms == 0 || now_ms - f.session_since_ms < kQuietJoinMs;
    for (const auto& sw : s.copies.SwapStep(scene, now_ms, quiet_starts, quiet_players)) {
        namespace fx = CoopFormSwapEffect;
        if (sw.emit != fx::Emit::none) {
            UseSwapCaller();
            fx::TheCopyStarters().Ask(sw.player, sw.emit);
            Say("form copy: player " + std::to_string(sw.player) + " swap effect " + std::string(fx::EmitName(sw.emit)) +
                (sw.went_live ? " (copy live " + std::to_string(sw.live_after_ms) + " ms after its want)" : ""));
        } else if (sw.went_live) {
            Say("form copy: player " + std::to_string(sw.player) + " copy live " + std::to_string(sw.live_after_ms) +
                " ms after its want");
        } else if (sw.quiet_end) {
            Say("form copy: player " + std::to_string(sw.player) + " swap effect: none (a quiet end)");
        }
    }
}

std::set<std::uint8_t> HideLinkOf() {
    if (!SwitchOnNow()) {
        return {};
    }
    std::set<std::uint8_t> by_copies;
    {
        Shared& s = TheShared();
        std::lock_guard lock(s.mutex);
        by_copies = s.copies.HideLinkOf();
    }
    // fix-hv-link-never-shown-0143: every Villain's Link copy hidden by side (the side book's own lock, never under ours).
    const bool hv_on = CoopHvMode::InForce().on;
    std::set<std::uint8_t> villains;
    if (hv_on) {
        for (std::uint8_t n = 1; n <= coop::protocol::kMaxPlayers; ++n) {
            if (CoopHvSideGame::SideOf(n) == coop::protocol::HvSide::villain) villains.insert(n);
        }
    }
    return fc::HideLinkWithSides(std::move(by_copies), hv_on, villains);
}

std::map<std::uint8_t, fc::ShownCopy> ShownCopies() {
    std::map<std::uint8_t, fc::ShownCopy> out;
    if (!SwitchOnNow()) {
        return out;
    }
    Shared& s = TheShared();
    std::lock_guard lock(s.mutex);
    const std::set<std::uint8_t> hidden = s.copies.HideLinkOf();
    for (const auto& t : s.targets) {
        if (t.mirror || !hidden.contains(t.player) || !s.live.contains(t.key)) continue;  // (B2: a Dark Link is no form)
        fc::ShownCopy c;
        c.place = t.at;
        c.kind = s.copies.FormKindOf(t.player).value_or(std::string());
        out[t.player] = std::move(c);  // (one wanted copy a player: a Foe or the plain one)
    }
    return out;
}

std::optional<fc::ShownCopy> ShownCopyOf(std::uint8_t player) {
    auto all = ShownCopies();
    const auto it = all.find(player);
    if (it == all.end()) return std::nullopt;
    return std::move(it->second);
}

void LearnScreamKind(const std::array<std::uint32_t, 11>& kind) {
    Shared& s = TheShared();
    std::lock_guard lock(s.scream_mutex);
    if (s.scream_kind != kind) {
        s.scream_kind = kind;
        char text[160];
        std::snprintf(text, sizeof text, "[%x %x %x %x %x %x %x %x %x %x %x]", kind[0], kind[1], kind[2], kind[3],
                      kind[4], kind[5], kind[6], kind[7], kind[8], kind[9], kind[10]);
        Say(std::string("form foe: a real scream's kind words seen here, used for a Foe copy's scream: ") + text);
    }
}

std::optional<std::uint8_t> FoeCopyOf(std::uint64_t actor) noexcept {
    Shared& s = TheShared();
    if (actor == 0 || s.foe_count.load(std::memory_order_acquire) == 0) {
        return std::nullopt;
    }
    std::lock_guard lock(s.bsa_mutex);
    const auto it = s.foes.find(actor);
    if (it == s.foes.end()) {
        return std::nullopt;
    }
    return it->second;
}

bool NoteFoeStepHit(std::uint64_t attacker, std::int32_t sum, std::optional<std::int32_t> life_after,
                    std::uint32_t strength, bool on_form, bool guard_on) {
    const auto foe = FoeCopyOf(attacker);
    if (!foe) {
        return false;
    }
    Shared& s = TheShared();
    if (sum <= 0) {
        // (guarded, or its invincible frames, or a no-life hit: the game took nothing, no PVP_HURT). fix-owner5c-u9:
        // logged, so a Foe contact is never invisible on the victim's side.
        const std::uint32_t n = s.foe_zero.fetch_add(1, std::memory_order_relaxed) + 1;
        if (n <= 8 || (n & (n - 1)) == 0) {
            Say("form foe: P" + std::to_string(*foe) + "'s copy touched our " + (on_form ? "form" : "Link") +
                " and the game took nothing (sum " + std::to_string(sum) + ", strength " + std::to_string(strength) +
                "; guard, invincible frames or a no-life hit): no PVP_HURT (" + std::to_string(n) + " so far)");
        }
        return true;
    }
    std::lock_guard lock(s.foe_hit_mutex);
    if (s.foe_hit_queue.size() < kFoeHitsQueued) {
        fc::FoeHit h;
        h.player = *foe;
        h.amount = sum;
        h.life_after = life_after;
        h.strength = strength;
        h.on_form = on_form;
        h.verb = s.foe_verb[*foe].load(std::memory_order_relaxed);
        if (sum <= 0) {
            // design-owner5c-u10: the game took nothing (sum <= 0: life after = life before). The victim's game is the
            // one judge of a form's hit: the miss is said, and a guard is told to the former's game (no flinch there).
            h.miss = fc::FoeMissWhy(life_after, guard_on);
        }
        s.foe_hit_queue.push_back(h);
    }
    return true;
}

std::vector<proto::PvpHurt> TakeFoeHurts() {
    Shared& s = TheShared();
    std::vector<fc::FoeHit> hits;
    {
        std::lock_guard lock(s.foe_hit_mutex);
        hits.swap(s.foe_hit_queue);
    }
    std::vector<proto::PvpHurt> out;
    for (const fc::FoeHit& h : hits) {
        std::string kind;
        {
            std::lock_guard lock(s.mutex);
            kind = s.copies.FormKindOf(h.player).value_or(std::string());
        }
        if (h.miss) {
            static std::uint32_t misses = 0;  // (present thread only)
            if (const std::uint32_t m = ++misses; m <= 64 || (m & (m - 1)) == 0) {
                Say(fc::FoeMissLine(h, kind) + (*h.miss == fc::FoeMiss::guard ? " (PVP_HURT guarded; " : " (not sent; ") +
                    std::to_string(m) + " so far)");
            }
        } else if (const std::uint32_t n = s.foe_hits.fetch_add(1, std::memory_order_relaxed) + 1;
                   n <= 64 || (n & (n - 1)) == 0) {
            Say(fc::FoeHitLine(h, kind) + " (the game's own hit; PVP_HURT; " + std::to_string(n) + " so far)");
        }
        if (const auto hurt = fc::HurtOf(h)) {
            out.push_back(*hurt);
        }
        // fix-owner8-form-attacks: the enemy's own state on our Link with the hit (fc::HitStatusOf: an ice attack
        // freezes, a fire attack burns), held as the Player's own reaction; the hit's flinch passes first (after_hit).
        const fc::HitStatus status = fc::HeldStatusOf(h, kind);  // (test-owner-fix-revert-proof-0141: moved there)
        if (status != fc::HitStatus::none) {
            const auto reaction = status == fc::HitStatus::frozen ? CoopPvpStun::Reaction::frozen
                                                                  : CoopPvpStun::Reaction::burning;
            const bool held = CoopPvpStunGame::Start(h.player, 0, CoopEnemyFormsGame::OurFormOn(), true, reaction);
            // design-enemy-status-looks P3: and the game's own condition on our shown body (its ice / fire look, sent
            // to the others in our samples), one frame on and only if the hit or the verb set none (no stacking).
            CoopStatus::TheSelfStarts().Ask(
                status == fc::HitStatus::frozen ? CoopStatus::Kind::frozen : CoopStatus::Kind::burning,
                "P" + std::to_string(h.player) + "'s " + kind + " hit");
            Say("form foe: P" + std::to_string(h.player) + "'s " + kind + " hit (verb " + std::to_string(h.verb) +
                ") is " + std::string(fc::HitStatusName(status)) + ": our Link " +
                (held ? "held in " + std::string(CoopPvpStun::RuleOf(reaction).name) + " " +
                            std::to_string(CoopPvpStun::RuleOf(reaction).hold_ms) + " ms after its flinch"
                      : std::string("not held (a stun runs or just ended)")));
        }
    }
    return out;
}

bool IsCopy(std::uint64_t bsa) noexcept {
    Shared& s = TheShared();
    if (bsa == 0 || s.bsa_count.load(std::memory_order_acquire) == 0) {
        return false;
    }
    std::lock_guard lock(s.bsa_mutex);
    return s.bsas.contains(bsa);
}

bool OnBrainVerb(std::uint64_t bsa, bool own, std::int32_t now) noexcept {
    return CoopEnemyForms::RefuseOwnBrainVerb(IsCopy(bsa), own, now);
}

bool OnRequest(std::uint64_t bsa, const CoopBossNative::Request& request, bool own, std::uint64_t* answer,
               std::optional<std::int32_t> brain) {
    if (own || !IsCopy(bsa)) {
        return false;  // (every other actor's, and our caller's own asks of the sender's moves: the game's)
    }
    const auto a = bn::ActionFromRequest(request);
    if (!a) {
        return false;
    }
    (void)brain;  // (design-forms-native-463 P1 (a): no node is learnt from a copy's asks any more)
    if (fc::WorldVerb(a->verb)) {
        if (fc::SentReaction(a->verb)) {
            // fix-form-copy-reactions-0143: its own hit reaction runs here (a Foe hit by a strike): noted for the
            // form's own reaction to the same hit (fc::SkipSentReaction).
            Shared& s = TheShared();
            std::lock_guard lock(s.bsa_mutex);
            s.own_reaction_ms[bsa] = SteadyMs();
        }
        return false;
    }
    // Driven by its player's moves: its own fight AI's asks are answered as taken and never run.
    *answer = bn::addr::kActionTaken;
    return true;
}

}  // namespace CoopFormCopiesGame
