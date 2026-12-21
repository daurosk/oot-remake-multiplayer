// SPDX-License-Identifier: GPL-3.0-or-later
//
// The upgrade looks on our own Link (coop_rogue_aura_game.h).
#include "coop_rogue_aura_game.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <mutex>
#include <string>

#include "common/logging.h"
#include "coop_boss_native.h"
#include "coop_link_sound.h"
#include "coop_puppet.h"
#include "coop_puppet_flame.h"
#include "coop_rogue_aura_call.h"

namespace CoopRogueAuraGame {
namespace {

namespace au = CoopRogueAura;
namespace bn = CoopBossNative;

constexpr std::uint64_t kLinkXLink = 0x68;   // [actor + 0x270] + 0x68: the xlink holder (coop_link_sound.h)
constexpr std::uint64_t kEffectUser = 0x70;  // ... + 0x70: its ELink user
// Our own block (the game's malloc, once; named to the emit wrap): the asset cell, find's handle, the key, a handle
// for each leaf of au::kLeaves (coop_rogue_aura_body.h Cells, from the block's start).
constexpr au::Cells kCells{};
constexpr std::size_t kBlockSize = au::kCellsBytes;

struct State {
    std::mutex mutex;
    au::Keeper keeper;
    std::uint64_t block = 0;
    bool malloc_pending = false;
    std::uint64_t main = 0;
    std::uint64_t link = 0;
    std::uint64_t user = 0;
};

State& TheState() {
    static State s;
    return s;
}

std::atomic<bool> g_busy{false};
std::atomic<au::Kinds> g_shown{0};

std::uint64_t Pointer(CoopPuppet::Guest& guest, std::uint64_t at) {
    std::uint64_t v = 0;
    return at != 0 && guest.Read(at, &v, sizeof v) ? v : 0;
}

std::uint64_t EffectUser(CoopPuppet::Guest& guest, std::uint64_t link) {
    const std::uint64_t table = Pointer(guest, link != 0 ? link + bn::addr::kActorComponents : 0);
    const std::uint64_t holder = Pointer(guest, table != 0 ? table + kLinkXLink : 0);
    return Pointer(guest, holder != 0 ? holder + kEffectUser : 0);
}

void Say(State& s) {
    for (const std::string& line : s.keeper.TakeLines()) {
        LOG_INFO(Core, "coop: rogue: {}", line);
    }
}

void Publish(State& s) {
    g_busy.store(s.malloc_pending || s.keeper.Busy(), std::memory_order_release);
}

// (lock held) The game call for `op`; none (the op dropped) when the block cannot be written or the user went.
std::optional<CoopPuppet::Call> Make(State& s, CoopPuppet::Guest& guest, const au::Op& op) {
    auto c = au::MakeCall(guest, s.main, s.user, s.block, kCells, op);
    if (!c) {
        s.keeper.Dropped();
    }
    return c;
}

}  // namespace

std::optional<CoopPuppet::Call> Step(CoopPuppet::Guest& guest, const Here& here) {
    State& s = TheState();
    std::lock_guard lock(s.mutex);
    // A new frame: a call of ours still unanswered was never made (the cave could not hand it over): asked again.
    s.malloc_pending = false;
    s.keeper.Dropped();
    s.main = here.main;
    if (here.link != 0 && here.link != s.link) {
        s.keeper.Forget();  // (another Link: the old one's leaves went with it)
        s.link = here.link;
    }
    std::optional<au::Op> op;
    if (here.main == 0 || here.link == 0) {
        // (no game or no Link now: a load; a new Link starts everything again)
        op = s.keeper.Step(here.now_ms, here.want, s.keeper.Body(), true);
    } else {
        s.user = EffectUser(guest, here.link);
        op = s.keeper.Step(here.now_ms, here.want, s.user, here.held);
    }
    g_shown.store(here.want, std::memory_order_release);
    std::optional<CoopPuppet::Call> call;
    if (op && s.block == 0) {
        s.keeper.Dropped();  // (its block first)
        if (!s.malloc_pending) {
            CoopPuppet::Call c;
            c.function = s.main + CoopPuppet::addr::kMalloc;
            c.x[0] = kBlockSize;
            s.malloc_pending = true;
            call = c;
        }
    } else if (op) {
        call = Make(s, guest, *op);
    }
    Say(s);
    Publish(s);
    return call;
}

std::optional<CoopPuppet::Call> After(CoopPuppet::Guest& guest, std::uint64_t result) {
    State& s = TheState();
    std::lock_guard lock(s.mutex);
    std::optional<CoopPuppet::Call> call;
    if (s.malloc_pending) {
        s.malloc_pending = false;
        const std::array<std::uint8_t, kBlockSize> clean{};
        s.block = result != 0 && guest.Write(result, clean.data(), clean.size()) ? result : 0;
        if (s.block != 0) {
            CoopLinkSound::SetAuraBlock(s.block, kBlockSize);  // (our leaves are not LINK_EFFECT: design F6)
        }
    } else if (s.keeper.Pending()) {
        if (const auto next = s.keeper.Done((result & 1) != 0)) {
            call = Make(s, guest, *next);
        }
    }
    Say(s);
    Publish(s);
    return call;
}

bool Busy() {
    return g_busy.load(std::memory_order_acquire);
}

CoopRogueAura::Kinds Shown() {
    return g_shown.load(std::memory_order_acquire);
}

}  // namespace CoopRogueAuraGame
