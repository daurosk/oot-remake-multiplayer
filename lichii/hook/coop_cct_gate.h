// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// design-boss-rally-0151 phase B (owner 12-20: "Can't hit Gannon when he's downed cus he sinks below the ground"): a boss
// copy's CCT move state has one writer, its owner, as its slot-0 animation has (coop_copy_gate.h).
//
// fix-boss-copy-body-0151 makes every boss and part copy follow its owner's CCT move state (CoopMoveState::
// CopyFollowsOwner; the put is coop_brain_state.cpp's, through the game's own change main+0x28fff10). The copy's own AI
// still runs and may ask that same change for another state: Phantom Ganon's knock-down module (verb 139, played on the
// copy too) starts with OneShotPhysicsCctChangeMoveState NextMoveState 1 and ends only on QueryPhysicsCctIsPreLand,
// which never comes for a placed body, so it asked 1 again every frame (host log rc-0151-2 18034..18079: "a copy: CCT
// move state 1 -> its owner's 0: in" every frame, 260 times over three downs). Two writers on one state: in state 1 the
// CCT's gravity step moved the body under the floor between our put and the draw, and its hurt volumes with it.
//
// The table: the gated copies and their owner's last state. The change's wrap (Hookshot wrap 63, patch 0102 / patches-v4
// 0093, hos_coop_cct_move.h) asks Refuse: a gated copy's own ask for a state other than its owner's is answered "done"
// and not run (CoopMoveState::CopyRefuses); our own put runs inside the module's own call and passes.
//
// Threads: ONE writer, the brain table at its frame start (Update, under its lock). Readers: any game thread, loads only
// (Refuse); with no copy gated, one atomic load. A slot is written state first, actor last (release); a reader loads the
// actor first (acquire). A slot reused for another copy within one frame may pair a reader's old actor with the new
// state for that one ask: it then refuses or passes one ask by the other copy's state (the next frame is right again).
// Lift (any thread) takes a copy made ours out at once, as CoopCopyGate's (fix-twinrova-takeover-wait-idle-0144 R1).
//
// LICHII_COOP_CCT_GATE=0: never refuses (the old path, for comparison only).

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <vector>

#include "coop_move_state.h"

namespace CoopCctGate {

// One gated copy, as the brain table hands it in each frame.
struct Entry {
    std::uint64_t actor = 0;    // the copy actor (the change's [[[node + 8] + 8] + 0x1f0])
    std::uint32_t owners = 0;   // its owner's newest CCT move state
};

// The per-copy counts of the asks refused (the brain table's log line).
struct Refused {
    std::uint64_t actor = 0;
    std::uint64_t count = 0;    // refused since the copy was entered
    std::uint32_t last = 0;     // the state the last refused ask named
};

class Table {
public:
    static constexpr std::size_t kSlots = 16;  // (bosses and their parts in one room: Bongo Bongo's 3 the most seen)
    static constexpr std::size_t kLifts = 8;

    // Writer: the copies gated this frame (any other goes). Returns how many are gated; one past kSlots is not gated.
    std::size_t Update(const std::vector<Entry>& entries) {
        std::array<std::uint64_t, kLifts> was{};
        for (std::size_t i = 0; i < kLifts; ++i) {
            was[i] = lifted_[i].load(std::memory_order_acquire);
        }
        // Out: the ones no longer handed in (their counts go with them).
        for (std::size_t i = 0; i < kSlots; ++i) {
            const std::uint64_t a = actor_[i].load(std::memory_order_relaxed);
            if (a == 0) {
                continue;
            }
            bool keep = false;
            for (const Entry& e : entries) {
                keep = keep || e.actor == a;
            }
            if (!keep) {
                actor_[i].store(0, std::memory_order_release);
            }
        }
        std::size_t n = 0;
        for (const Entry& e : entries) {
            if (e.actor == 0) {
                continue;
            }
            int at = Find(e.actor);
            if (at < 0) {
                for (std::size_t i = 0; i < kSlots; ++i) {
                    if (actor_[i].load(std::memory_order_relaxed) == 0) {
                        owners_[i].store(e.owners, std::memory_order_relaxed);
                        refused_[i].store(0, std::memory_order_relaxed);
                        last_[i].store(0, std::memory_order_relaxed);
                        actor_[i].store(e.actor, std::memory_order_release);
                        at = static_cast<int>(i);
                        break;
                    }
                }
            } else {
                owners_[static_cast<std::size_t>(at)].store(e.owners, std::memory_order_release);
            }
            n += at >= 0 ? 1 : 0;
        }
        count_.store(n, std::memory_order_release);
        // The lifts made before this rebuild go once their copy is no longer handed in. One still handed in stays
        // lifted (review R4: the brain table can hand a boss just made ours in again for a few frames, from samples
        // older than the hand-over; gating it then would refuse our own boss's asks).
        for (std::size_t i = 0; i < kLifts; ++i) {
            std::uint64_t v = was[i];
            bool still = false;
            for (const Entry& e : entries) {
                still = still || (v != 0 && e.actor == v);
            }
            if (v != 0 && !still && lifted_[i].compare_exchange_strong(v, 0, std::memory_order_acq_rel)) {
                lifts_.fetch_sub(1, std::memory_order_acq_rel);
            }
        }
        return n;
    }

    // Any thread: drop everything (a new game, a reset).
    void Clear() {
        count_.store(0, std::memory_order_release);
        for (auto& a : actor_) {
            a.store(0, std::memory_order_release);
        }
        for (auto& l : lifted_) {
            l.store(0, std::memory_order_release);
        }
        lifts_.store(0, std::memory_order_release);
    }

    // Any thread: the copy `actor` is made ours: not gated from now on, though its slot stays until the next Update.
    // False: no room (kLifts lifts wait already): gated until that Update.
    bool Lift(std::uint64_t actor) {
        if (actor == 0 || Find(actor) < 0) {
            return false;
        }
        for (auto& l : lifted_) {
            if (l.load(std::memory_order_acquire) == actor) {
                return true;
            }
        }
        for (auto& l : lifted_) {
            std::uint64_t free = 0;
            if (l.compare_exchange_strong(free, actor, std::memory_order_acq_rel)) {
                lifts_.fetch_add(1, std::memory_order_acq_rel);
                return true;
            }
        }
        return false;
    }

    // Any game thread, at the change's wrap: true = answer "done", do not run. `own_call`: inside one of the module's
    // own game calls (our put of the owner's state): never refused.
    bool Refuse(std::uint64_t actor, std::uint32_t asked, bool own_call) {
        if (!on_.load(std::memory_order_relaxed) || count_.load(std::memory_order_acquire) == 0 || actor == 0) {
            return false;
        }
        const int at = Find(actor);
        if (at < 0) {
            return false;
        }
        const std::size_t i = static_cast<std::size_t>(at);
        if (!CoopMoveState::CopyRefuses(owners_[i].load(std::memory_order_acquire), asked, own_call, Lifted(actor))) {
            return false;
        }
        refused_[i].fetch_add(1, std::memory_order_relaxed);
        last_[i].store(asked, std::memory_order_relaxed);
        total_.fetch_add(1, std::memory_order_relaxed);
        return true;
    }

    // Writer: each gated copy's refused count (the brain table's line).
    std::vector<Refused> Counts() const {
        std::vector<Refused> out;
        for (std::size_t i = 0; i < kSlots; ++i) {
            const std::uint64_t a = actor_[i].load(std::memory_order_acquire);
            if (a != 0) {
                out.push_back({a, refused_[i].load(std::memory_order_relaxed), last_[i].load(std::memory_order_relaxed)});
            }
        }
        return out;
    }

    std::uint64_t RefusedTotal() const { return total_.load(std::memory_order_relaxed); }
    std::size_t Count() const { return count_.load(std::memory_order_acquire); }
    void SetOn(bool on) { on_.store(on, std::memory_order_relaxed); }
    bool On() const { return on_.load(std::memory_order_relaxed); }

private:
    int Find(std::uint64_t actor) const {
        for (std::size_t i = 0; i < kSlots; ++i) {
            if (actor_[i].load(std::memory_order_acquire) == actor) {
                return static_cast<int>(i);
            }
        }
        return -1;
    }
    bool Lifted(std::uint64_t actor) const {
        if (lifts_.load(std::memory_order_acquire) == 0) {
            return false;
        }
        for (const auto& l : lifted_) {
            if (l.load(std::memory_order_acquire) == actor) {
                return true;
            }
        }
        return false;
    }

    std::array<std::atomic<std::uint64_t>, kSlots> actor_{};
    std::array<std::atomic<std::uint32_t>, kSlots> owners_{};
    std::array<std::atomic<std::uint64_t>, kSlots> refused_{};
    std::array<std::atomic<std::uint32_t>, kSlots> last_{};
    std::array<std::atomic<std::uint64_t>, kLifts> lifted_{};
    std::atomic<std::size_t> lifts_{0};
    std::atomic<std::size_t> count_{0};
    std::atomic<std::uint64_t> total_{0};
    std::atomic<bool> on_{true};
};

inline Table& TheTable() {
    static Table table;
    return table;
}

}  // namespace CoopCctGate
