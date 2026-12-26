// SPDX-License-Identifier: GPL-3.0-or-later
//
// The element band in the game (coop_rogue_fx_game.h).
#include "coop_rogue_fx_game.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

#include "common/logging.h"
#include "coop_caller_orders.h"
#include "coop_callers.h"
#include "coop_dbno_game.h"
#include "coop_difficulty.h"
#include "coop_enemy_forms_game.h"
#include "coop_fairy.h"
#include "coop_form_anchor.h"
#include "coop_link_sound.h"
#include "coop_navi_state.h"
#include "coop_objects.h"
#include "coop_puppet.h"
#include "coop_pvp_native.h"
#include "coop_rogue_effects.h"
#include "coop_rogue_fx.h"
#include "coop_rogue_items.h"
#include "coop_rogue_items_game.h"
#include "coop_rogue_run.h"
#include "coop_svc.h"
#include "coop_weapon_look.h"

namespace CoopRogueFxGame {
namespace {

namespace fx = CoopRogueFx;

constexpr std::uint32_t kHandSlots = 8;          // the EquipmentUser's hand slots (coop_objects.cpp kHeldSlots)
constexpr std::uint32_t kActorStatePresent = 4;  // shown in the hand; put away is 6 (docs/puppet.md)
constexpr std::size_t kMaxNameBytes = 48;
constexpr std::uint64_t kFindEveryFrames = 15;   // our Link and the foe looked up again (as the Effect Runner)
constexpr float kFoeUp = 0.6f;                   // CHOICE: the band ends this far above the foe's feet

std::atomic<bool> g_on{false};     // the caller is registered: something was asked of it
std::atomic<bool> g_waves{false};  // an element sword power is owned
std::atomic<std::size_t> g_players{1};
std::atomic<std::uint64_t> g_main{0};
std::atomic<bool> g_held{false};
std::atomic<bool> g_wanted{false};  // a burst was asked before the caller was registered (Frame does that)
std::atomic<std::uint32_t> g_dev_burst{0};  // the dev command's: its BurstId << 8 | how many

fx::Bands& TheBands() {
    static fx::Bands b;
    return b;
}

std::mutex g_out_mutex;
std::vector<coop::protocol::RogueWave> g_out;  // (guarded) our waves to send

std::uint64_t SteadyMs() {
    return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
                                          std::chrono::steady_clock::now().time_since_epoch())
                                          .count());
}

std::string NameOf(CoopPuppet::Guest& guest, std::uint64_t actor) {
    std::uint64_t name_at = 0;
    std::array<char, kMaxNameBytes> text{};
    if (!guest.Read(actor + CoopPuppet::addr::kActorName, &name_at, sizeof name_at) || name_at == 0 ||
        !guest.Read(name_at, text.data(), text.size())) {
        return {};
    }
    const auto end = std::find(text.begin(), text.end(), '\0');
    return end == text.end() ? std::string{} : std::string(text.begin(), end);
}

// Blade lengths as the pack's weapon looks have them (tools/puppet_pack/weapon_looks.py PIECES).
float BladeLength(std::uint32_t weapon) {
    switch (weapon) {
    case CoopPvpNative::kWeaponMaster: return 0.8f;
    case CoopPvpNative::kWeaponBiggoron:
    case CoopPvpNative::kWeaponGiant: return 1.1f;
    default: return 0.45f;  // Kokiri, a broken one
    }
}

std::optional<fx::Blade> DrawnSword(CoopPuppet::Guest& guest, std::uint64_t link, std::uint32_t* held = nullptr) {
    for (std::uint32_t slot = 0; slot < kHandSlots; ++slot) {
        const std::uint64_t piece = CoopObjects::HeldPiece(guest, link, slot);
        if (piece == 0) continue;
        const std::uint32_t weapon = CoopPvpNative::WeaponOf(NameOf(guest, piece));
        if (weapon < CoopPvpNative::kWeaponKokiri || weapon > CoopPvpNative::kWeaponBroken) continue;
        std::uint32_t state = 0;
        std::array<float, 9> rows{};
        fx::Blade b;
        if (!guest.Read(piece + CoopPuppet::addr::kActorState, &state, sizeof state) || state != kActorStatePresent ||
            !guest.Read(piece + CoopPuppet::addr::kActorPosition, b.at.data(), sizeof b.at) ||
            !guest.Read(piece + CoopPuppet::addr::kActorRotation, rows.data(), sizeof rows)) {
            continue;
        }
        b.along = {rows[2], rows[5], rows[8]};  // (its +Z axis: the third of each row)
        b.length = BladeLength(weapon);
        if (held != nullptr) *held = weapon;
        return b;
    }
    return std::nullopt;
}

// The foe of our live Z lock (as the enemy hearts read it); never our own Link.
struct Foe {
    std::uint32_t id = 0;
    std::uint64_t actor = 0;
    fx::Vec3 at{};
};
std::optional<Foe> LockedFoe(CoopPuppet::Guest& guest, std::uint64_t main, std::uint64_t link, std::uint64_t frame,
                             bool* locked = nullptr) {
    static CoopFairy::IdActor find;  // (the calc thread only)
    const auto read = [&guest](std::uint64_t a, void* o, std::size_t n) { return guest.Read(a, o, n); };
    const auto id =
        CoopFormAnchor::LiveLock(CoopFairy::OwnLockingOn(), CoopNaviState::NaviTarget(read, main, {}).navi_id);
    if (locked != nullptr) *locked = id.has_value();
    if (!id) return std::nullopt;
    Foe f;
    f.id = *id;
    f.actor = find.Find(guest, main, *id, frame, kFindEveryFrames).actor;
    if (f.actor == 0 || f.actor == link || !CoopFairy::ActorPresent(guest, f.actor) ||
        !guest.Read(f.actor + CoopPuppet::addr::kActorPosition, f.at.data(), sizeof f.at)) {
        return std::nullopt;
    }
    f.at[1] += kFoeUp;
    return f;
}

// Where our Link's +Z axis points; nothing: not read.
std::optional<fx::Vec3> FacingOf(CoopPuppet::Guest& guest, std::uint64_t link) {
    std::array<float, 9> rows{};
    if (!guest.Read(link + CoopPuppet::addr::kActorRotation, rows.data(), sizeof rows)) return std::nullopt;
    return fx::Vec3{rows[2], rows[5], rows[8]};
}

// The dev command's bursts: 3 m before our Link, side by side, half a metre apart.
void DevBurst(CoopPuppet::Guest& guest, std::uint64_t link) {
    const std::uint32_t ask = g_dev_burst.exchange(0, std::memory_order_acq_rel);
    fx::Vec3 at{};
    const auto facing = ask != 0 ? FacingOf(guest, link) : std::nullopt;
    if (!facing || !guest.Read(link + CoopPuppet::addr::kActorPosition, at.data(), sizeof at)) return;
    const std::uint32_t count = ask & 0xff;
    for (std::uint32_t i = 0; i < count; ++i) {
        const float side = 0.5f * (static_cast<float>(i) - 0.5f * static_cast<float>(count - 1));
        TheBands().Burst(static_cast<fx::BurstId>(ask >> 8), {at[0] + 3.0f * (*facing)[0] + side * (*facing)[2], at[1],
                                                              at[2] + 3.0f * (*facing)[2] - side * (*facing)[0]});
    }
}

// The element's number in ROGUE_WAVE, and back (nothing: one this build does not know).
constexpr std::array<std::uint8_t, 3> kWire{coop::protocol::kWaveStorm, coop::protocol::kWaveFrost,
                                            coop::protocol::kWaveFlame};
std::optional<fx::Element> ElementOf(std::uint8_t wire) {
    for (std::size_t i = 0; i < kWire.size(); ++i) {
        if (kWire[i] == wire) return static_cast<fx::Element>(i);
    }
    return std::nullopt;
}
std::optional<fx::Element> ElementOf(CoopRogueArsenal::Element e) {
    switch (e) {
    case CoopRogueArsenal::Element::storm: return fx::Element::storm;
    case CoopRogueArsenal::Element::frost: return fx::Element::frost;
    case CoopRogueArsenal::Element::flame: return fx::Element::flame;
    case CoopRogueArsenal::Element::none: break;
    }
    return std::nullopt;
}

// A wave of ours under way whose condition its chance gave: asked of the foe when it arrives.
struct Landing {
    std::uint64_t at_ms = 0;
    std::uint32_t id = 0;
    std::uint64_t actor = 0;
    int cond = 0;
    std::string_view row;
};

// The calc thread, once a frame while an element sword power is owned: the swing that throws, the waves that arrive.
void Waves(CoopPuppet::Guest& guest, const fx::In& in, std::uint64_t frame) {
    static fx::Caster caster;
    static std::vector<Landing> landing;
    static unsigned said = 0;
    if (in.main == 0 || in.link == 0) landing.clear();
    for (const Landing& l : landing) {
        if (in.now_ms < l.at_ms) continue;
        CoopFairy::IdActor again;
        if (again.Find(guest, in.main, l.id, 0, 1).actor != l.actor) continue;  // (gone since)
        CoopRogueItemsGame::AreaCond(guest, in.main, in.link, std::array{l.actor}, l.cond, l.row,
                                     g_players.load(std::memory_order_acquire), in.now_ms);
    }
    std::erase_if(landing, [&](const Landing& l) { return in.now_ms >= l.at_ms; });

    const bool may = g_waves.load(std::memory_order_acquire) && in.main != 0 && in.link != 0 && !in.held &&
                     !CoopRogue::PartyHeld() && !CoopEnemyFormsGame::OurFormOn() &&
                     CoopDbno::OurLinkState() == CoopDbno::State::up && !TheBands().Bad();
    if (!caster.NewSwing(CoopLinkSound::OurSwings()) || !may) return;  // (no new swing: nothing more is read)
    std::uint32_t weapon = 0;
    const auto blade = DrawnSword(guest, in.link, &weapon);
    const auto wave = blade ? CoopRogueItemsGame::WaveOf(weapon) : std::nullopt;
    const auto element = wave ? ElementOf(wave->row->element) : std::nullopt;
    bool locked = false;
    const auto foe = element ? LockedFoe(guest, in.main, in.link, frame, &locked) : std::nullopt;
    const std::string name = foe ? NameOf(guest, foe->actor) : std::string{};
    auto flight = name.starts_with("Enemy_") && CoopDifficulty::IsEnemy(name, false)
                            ? fx::Plan(*blade, foe->at, fx::LookOf(*element).speed)
                            : std::nullopt;
    if (element && !locked) {  // straight ahead: a picture, with no foe to ask a condition of
        if (const auto facing = FacingOf(guest, in.link)) flight = fx::Ahead(*blade, *facing, fx::LookOf(*element).speed);
    }
    const auto serial = flight ? caster.Cast(in.now_ms) : std::nullopt;
    if (!serial) return;
    flight->lean = fx::LeanOf(*blade, *flight);
    TheBands().Throw(0, *element, *flight);
    const bool lands = foe && CoopRogueItems::Roll(CoopRogueItems::Seed(in.now_ms | 1, 0, foe->actor, *serial),
                                                   0x77617665, wave->chance);
    if (lands) {
        landing.push_back({in.now_ms + static_cast<std::uint64_t>(flight->seconds * 1000.0f), foe->id, foe->actor,
                           wave->row->on_hit.cond_type, wave->row->id});
    }
    if (++said <= 20 || said % 100 == 0) {
        LOG_INFO(Core, "coop: rogue: wave {} of {} at {} ({:.1f} m){}", static_cast<unsigned>(*serial), wave->row->id,
                 foe ? std::string_view(name) : std::string_view("no lock, ahead"),
                 fx::Distance(flight->from, flight->to), lands ? ", its condition with it" : "");
    }
    if (g_players.load(std::memory_order_acquire) > 1) {
        std::lock_guard lock(g_out_mutex);
        if (g_out.size() < 8) {
            g_out.push_back({coop::protocol::kPlayerSelf, kWire[static_cast<std::size_t>(*element)], *serial,
                             flight->from, flight->to, flight->lean});
        }
    }
}

std::optional<CoopPuppet::Call> Next(CoopPuppet::Guest& guest, bool after_call, std::uint64_t result) {
    static fx::In in;  // (the calc thread only: one frame's, kept for its later questions)
    static std::uint64_t frames = 0, link = 0;
    if (!after_call) {
        if (!TheBands().Busy() && !g_waves.load(std::memory_order_acquire) &&
            g_dev_burst.load(std::memory_order_acquire) == 0) {
            return std::nullopt;
        }
        in = {};
        in.main = g_main.load(std::memory_order_acquire);
        in.held = g_held.load(std::memory_order_acquire);
        in.now_ms = SteadyMs();
        in.result = CoopCallers::ResultPlace();
        ++frames;
        if (in.main == 0 || (link != 0 && !CoopFairy::ActorPresent(guest, link))) link = 0;
        if (in.main != 0 && (link == 0 || frames % kFindEveryFrames == 0)) {
            link = CoopFairy::FindActor(guest, in.main, "Player_Child");
            if (link == 0) link = CoopFairy::FindActor(guest, in.main, "Player_Adult");
        }
        in.link = link;
        if (link != 0 && TheBands().Asked()) {
            in.blade = DrawnSword(guest, link);
            if (const auto foe = LockedFoe(guest, in.main, link, frames)) in.foe = foe->at;
        }
        if (link != 0 && !in.held) DevBurst(guest, link);  // (typed in the chat box: once that is closed)
        Waves(guest, in, frames);
        if (!TheBands().Busy()) return std::nullopt;
    }
    return TheBands().Next(guest, after_call, result, in,
                           [](const std::string& line) {
                               static unsigned lines = 0;  // (the calc thread only)
                               if (++lines <= 60 || lines % 100 == 0) LOG_INFO(Core, "coop: rogue: {}", line);
                           });
}

// The caller, once (any thread).
void TurnOn() {
    static std::once_flag once;
    std::call_once(once, [] {
        CoopSvc::AddCaller(CoopCallerOrders::kRogueFx, [](CoopPuppet::Guest& guest, bool after_call, std::uint64_t result,
                                                         std::uint64_t) { return Next(guest, after_call, result); });
    });
    g_on.store(true, std::memory_order_release);
}

}  // namespace

std::optional<std::string> OnChat(std::string_view text) {
    const auto command = fx::ParseCommand(text);
    if (!command) return std::nullopt;
    if (command->bad) return fx::Usage();
    TurnOn();
    if (command->burst) {
        g_dev_burst.store(static_cast<std::uint32_t>(*command->burst) << 8 | static_cast<std::uint32_t>(command->count),
                          std::memory_order_release);
        return "rogue: fx burst " + std::string(fx::BurstOf(*command->burst).name) + " x" + std::to_string(command->count);
    }
    TheBands().Ask(command->element, SteadyMs());
    return "rogue: fx " + std::string(fx::LookOf(command->element).name) + ": lock a foe with your sword drawn";
}

void Burst(CoopRogueFx::BurstId id, const CoopRogueFx::Vec3& at, float scale) {
    g_wanted.store(true, std::memory_order_release);
    TheBands().Burst(id, at, scale);
}

void OnWave(const coop::protocol::RogueWave& wave) {
    const auto element = ElementOf(wave.element);
    if (!element || wave.player_number == 0) return;
    auto flight = fx::Between(wave.start, wave.end, fx::LookOf(*element).speed);
    if (!flight) return;
    flight->lean = wave.lean;
    TurnOn();
    TheBands().Throw(wave.player_number, *element, *flight);
}

std::vector<coop::protocol::RogueWave> TakeWaves() {
    std::lock_guard lock(g_out_mutex);
    return std::exchange(g_out, {});
}

void Frame(std::uint64_t main_base, const std::optional<std::string>& scene, bool event, bool menu, std::size_t players) {
    using It = CoopRogueArsenal::Item;
    const bool waves = (CoopRogueItemsGame::LookBits(It::sword) & CoopWeaponLook::kElementBits) != 0;
    if (waves || g_wanted.load(std::memory_order_acquire)) TurnOn();
    g_waves.store(waves, std::memory_order_release);
    if (!g_on.load(std::memory_order_acquire)) return;
    static std::optional<std::string> last;  // (the present thread only)
    static bool seen = false;
    const bool first = !std::exchange(seen, true);  // (just turned on: what was asked is of this scene)
    if (scene != last) {
        if (!first) TheBands().Forget();
        last = scene;
    }
    g_players.store(players, std::memory_order_release);
    g_held.store(event || menu, std::memory_order_release);
    g_main.store(main_base, std::memory_order_release);
}

}  // namespace CoopRogueFxGame
