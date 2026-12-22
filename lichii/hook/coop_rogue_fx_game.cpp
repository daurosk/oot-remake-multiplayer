// SPDX-License-Identifier: GPL-3.0-or-later
//
// The element band in the game (coop_rogue_fx_game.h).
#include "coop_rogue_fx_game.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <mutex>

#include "common/logging.h"
#include "coop_caller_orders.h"
#include "coop_callers.h"
#include "coop_fairy.h"
#include "coop_form_anchor.h"
#include "coop_navi_state.h"
#include "coop_objects.h"
#include "coop_puppet.h"
#include "coop_pvp_native.h"
#include "coop_rogue_fx.h"
#include "coop_svc.h"

namespace CoopRogueFxGame {
namespace {

namespace fx = CoopRogueFx;

constexpr std::uint32_t kHandSlots = 8;          // the EquipmentUser's hand slots (coop_objects.cpp kHeldSlots)
constexpr std::uint32_t kActorStatePresent = 4;  // shown in the hand; put away is 6 (docs/puppet.md)
constexpr std::size_t kMaxNameBytes = 48;
constexpr std::uint64_t kFindEveryFrames = 15;   // our Link and the foe looked up again (as the Effect Runner)
constexpr float kFoeUp = 0.6f;                   // CHOICE: the band ends this far above the foe's feet

std::atomic<bool> g_on{false};  // the first /rogue fx was typed
std::atomic<std::uint64_t> g_main{0};
std::atomic<bool> g_held{false};

fx::Bands& TheBands() {
    static fx::Bands b;
    return b;
}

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

std::optional<fx::Blade> DrawnSword(CoopPuppet::Guest& guest, std::uint64_t link) {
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
        return b;
    }
    return std::nullopt;
}

// The foe of our live Z lock (as the enemy hearts read it); never our own Link.
std::optional<fx::Vec3> LockedFoe(CoopPuppet::Guest& guest, std::uint64_t main, std::uint64_t link, std::uint64_t frame) {
    static CoopFairy::IdActor find;  // (the calc thread only)
    const auto read = [&guest](std::uint64_t a, void* o, std::size_t n) { return guest.Read(a, o, n); };
    const auto id =
        CoopFormAnchor::LiveLock(CoopFairy::OwnLockingOn(), CoopNaviState::NaviTarget(read, main, {}).navi_id);
    if (!id) return std::nullopt;
    const std::uint64_t actor = find.Find(guest, main, *id, frame, kFindEveryFrames).actor;
    fx::Vec3 at{};
    if (actor == 0 || actor == link || !CoopFairy::ActorPresent(guest, actor) ||
        !guest.Read(actor + CoopPuppet::addr::kActorPosition, at.data(), sizeof at)) {
        return std::nullopt;
    }
    at[1] += kFoeUp;
    return at;
}

std::optional<CoopPuppet::Call> Next(CoopPuppet::Guest& guest, bool after_call, std::uint64_t result) {
    static fx::In in;  // (the calc thread only: one frame's, kept for its later questions)
    static std::uint64_t frames = 0, link = 0;
    if (!after_call) {
        if (!TheBands().Busy()) return std::nullopt;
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
            in.foe = LockedFoe(guest, in.main, link, frames);
        }
    }
    return TheBands().Next(guest, after_call, result, in,
                           [](const std::string& line) { LOG_INFO(Core, "coop: rogue: {}", line); });
}

}  // namespace

std::optional<std::string> OnChat(std::string_view text) {
    const auto command = fx::ParseCommand(text);
    if (!command) return std::nullopt;
    if (command->bad) return fx::Usage();
    static std::once_flag once;
    std::call_once(once, [] {
        CoopSvc::AddCaller(CoopCallerOrders::kRogueFx, [](CoopPuppet::Guest& guest, bool after_call, std::uint64_t result,
                                                         std::uint64_t) { return Next(guest, after_call, result); });
    });
    g_on.store(true, std::memory_order_release);
    TheBands().Ask(command->element, SteadyMs());
    return "rogue: fx " + std::string(fx::LookOf(command->element).name) + ": lock a foe with your sword drawn";
}

void Frame(std::uint64_t main_base, const std::optional<std::string>& scene, bool event, bool menu) {
    if (!g_on.load(std::memory_order_acquire)) return;
    static std::optional<std::string> last;  // (the present thread only)
    if (scene != last) {
        TheBands().Forget();
        last = scene;
    }
    g_held.store(event || menu, std::memory_order_release);
    g_main.store(main_base, std::memory_order_release);
}

}  // namespace CoopRogueFxGame
