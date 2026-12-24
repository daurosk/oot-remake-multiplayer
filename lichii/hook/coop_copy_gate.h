#pragma once

// enemy-sync phase 1 (reports/design-enemy-sync.md, "one animation writer"): the gate table.
//
// A plain enemy's copy is a body: the owner's game is the only one whose AI picks its animation. The copy's own AI
// may still ask for one, and every slot-0 play ends in the game's slot play (wrap 40, patch 0059). There the module
// asks this table: a controller held here, asked by the game itself (not inside one of the module's own game calls),
// is answered "played" and not played, and the ask is noted for the Mover (its takeover note: Sync's wake and chase
// logic sees what it saw before). The Mover's own play of the owner's animation runs inside the module's own call
// and passes.
//
// Threads: ONE writer, the Mover at the start of each game frame (Update, Clear). Readers: any game thread, loads
// only (Gated, Refuse); the miss with no copies is one atomic load. Clear from another thread (a scene change) only
// sets the count to 0 and asks the writer to wipe the slots at its next frame.
// fix-twinrova-takeover-wait-idle-0144 R1: Lift (any thread, atomics only) takes a copy made ours out at once: its
// entry stays in the slots until the writer's next Update, but Gated/Refuse answer "not gated" from the lift on, so
// its own AI's first play as ours (a sister's 'Fly_Start', a busy-until-finished play) runs in the hand-over frame.
//
// Always on (enemy-sync phase 7 removed the LICHII_COOP_COPY_BODY kill switch).
//
// enemy-sync phase 6: bosses and their parts are gated too. Each entry says which own stun of the copy still plays
// (Pass): a plain enemy's own plain stun (the N4 fallback), a boss's own stun (row 169: a weak-point hit, the only
// sign of it, design Changes 2026-12-03 00:30) until 500 ms after its DAMAGE 0 went out with no hand-over, or none.

#include <algorithm>
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <string>
#include <string_view>
#include <type_traits>
#include <unordered_map>
#include <utility>
#include <vector>

namespace CoopCopyGate {

// enemy-sync phase 6: the copy's own stun that still plays through the gate (the wrap's `passes` gets it).
enum class Pass : std::uint8_t {
    plain_stun = 0,  // a plain enemy's own plain stun (IsPlainStunAnimation: the design's N4 fallback)
    boss_stun = 1,   // a boss's own stun (IsStunAnimation), before its bound (CoopObjects::BossStunPasses)
    none = 2,        // nothing: a boss whose stun was said 500 ms ago and not handed over
};

// One gated copy, as the Mover hands it in each frame.
struct GateEntry {
    std::uint64_t controller = 0;  // its AS controller (the slot play's x0)
    std::uint64_t address = 0;     // the copy actor
    Pass pass = Pass::plain_stun;  // (phase 6) its own stun that plays
    // design-boss-copy-smooth-0151 S2: a boss copy (or part): its own AI's asks on its other slots are refused too.
    bool all_slots = false;
};

// One refused ask: the copy and the animation its own AI asked for.
struct RefusedAsk {
    std::uint64_t address = 0;
    std::string name;
    std::int32_t slot = 0;  // (another slot: boss copies only, S2)
};

class Table {
public:
    static constexpr std::size_t kSlots = 128;
    static constexpr std::size_t kProbes = 4;
    static constexpr std::size_t kRing = 64;
    static constexpr std::size_t kName = 32;  // (31 read, as the wrap's other answers)

    // Writer (the Mover's frame start): the copies gated this frame. Every other entry goes the same frame (a copy
    // no longer wished: stale samples, its own-time windows, made ours). A copy that finds no slot within kProbes is
    // not gated (the Mover's corrector keeps it). Returns how many are gated.
    std::size_t Update(const std::vector<GateEntry>& entries) {
        // R1: the lifts made before this rebuild go once it is written (the writer no longer gates them unless a
        // newer wish asks it, Handover); a lift made while it runs stays for the next one.
        std::array<std::uint64_t, kLifts> lifted{};
        for (std::size_t i = 0; i < kLifts; ++i) {
            lifted[i] = lifted_[i].load(std::memory_order_acquire);
        }
        struct DropLifts {
            Table& t;
            const std::array<std::uint64_t, kLifts>& was;
            ~DropLifts() { t.DropLifts(was); }
        } drop{*this, lifted};
        if (wipe_.exchange(false, std::memory_order_acq_rel)) {
            Wipe();
            return 0;  // (a scene change: rebuilt from the next frame's wishes)
        }
        // Out: entries no longer wished.
        for (std::size_t i = 0; i < kSlots; ++i) {
            const std::uint64_t c = slots_[i].load(std::memory_order_relaxed);
            if (c == kEmpty || c == kGone) {
                continue;
            }
            bool keep = false;
            for (const GateEntry& e : entries) {
                if (e.controller == c) {
                    keep = true;
                    break;
                }
            }
            if (!keep) {
                slots_[i].store(kGone, std::memory_order_release);
                address_.erase(c);
                dirty_ = true;
            }
        }
        // In: new ones.
        for (const GateEntry& e : entries) {
            if (e.controller <= kGone || address_.contains(e.controller)) {
                if (e.controller > kGone) {
                    address_[e.controller] = e.address;  // (the same controller: its actor kept current)
                    if (const int i = Find(e.controller); i >= 0) {
                        pass_[static_cast<std::size_t>(i)].store(static_cast<std::uint8_t>(e.pass),
                                                                 std::memory_order_release);
                        all_slots_[static_cast<std::size_t>(i)].store(e.all_slots ? 1 : 0, std::memory_order_release);
                        actor_[static_cast<std::size_t>(i)].store(e.address, std::memory_order_release);
                    }
                }
                continue;
            }
            const std::size_t h = Hash(e.controller);
            for (std::size_t p = 0; p < kProbes; ++p) {
                auto& s = slots_[(h + p) % kSlots];
                const std::uint64_t c = s.load(std::memory_order_relaxed);
                if (c == kEmpty || c == kGone) {
                    address_[e.controller] = e.address;
                    pass_[(h + p) % kSlots].store(static_cast<std::uint8_t>(e.pass), std::memory_order_release);
                    all_slots_[(h + p) % kSlots].store(e.all_slots ? 1 : 0, std::memory_order_release);
                    slot_refused_[(h + p) % kSlots].store(0, std::memory_order_relaxed);
                    actor_[(h + p) % kSlots].store(e.address, std::memory_order_release);
                    s.store(e.controller, std::memory_order_release);
                    dirty_ = true;
                    break;
                }
            }
        }
        if (address_.empty()) {
            if (std::exchange(dirty_, false)) {
                Wipe();  // (no tombstones left behind: every probe ends at an empty slot again)
            }
            return 0;
        }
        count_.store(address_.size(), std::memory_order_release);
        return address_.size();
    }

    // Any thread: drop everything (a scene change). The writer wipes the slots at its next Update.
    void Clear() {
        count_.store(0, std::memory_order_release);
        wipe_.store(true, std::memory_order_release);
    }

    // Any thread (R1, Mover::Release): the copy `address` is made ours: from now on its controller is not gated,
    // though its entry stays until the writer's next Update. False: no room (kLifts lifts wait already): it stays
    // gated until that Update, as before R1.
    bool Lift(std::uint64_t address) {
        if (address <= kGone) {
            return false;
        }
        for (auto& l : lifted_) {
            if (l.load(std::memory_order_acquire) == address) {
                return true;
            }
        }
        for (auto& l : lifted_) {
            std::uint64_t free = 0;
            if (l.compare_exchange_strong(free, address, std::memory_order_acq_rel)) {
                lifts_.fetch_add(1, std::memory_order_acq_rel);
                return true;
            }
        }
        return false;
    }

    // Any game thread: is this controller a gated copy's? Cheap: one load when no copy is gated. A lifted copy's
    // (R1) is not.
    bool Gated(std::uint64_t controller) const {
        if (count_.load(std::memory_order_acquire) == 0 || controller <= kGone) {
            return false;
        }
        const int i = Find(controller);
        return i >= 0 && !Lifted(actor_[static_cast<std::size_t>(i)].load(std::memory_order_acquire));
    }
    // Any game thread (phase 6): the own stun a gated copy still plays (Pass::none when not gated).
    Pass PassOf(std::uint64_t controller) const {
        if (count_.load(std::memory_order_acquire) == 0 || controller <= kGone) {
            return Pass::none;
        }
        const int i = Find(controller);
        if (i < 0) {
            return Pass::none;
        }
        return static_cast<Pass>(pass_[static_cast<std::size_t>(i)].load(std::memory_order_acquire));
    }

    // Any game thread, at the slot play: true = answer "played", do not run. `own_call`: the play runs inside one of
    // the module's own game calls (the Mover's play of the owner's animation, a native verb put in): never refused.
    // `slot` is tested first (most plays are other slots). `passes`: a name the copy's own AI may still play (its
    // own plain stun: the design's N4 fallback, kept by phase 4 with CoversOwnReaction's matching cover until the
    // N4 line is seen in an owner's log), tested only on a hit.
    // Phase 6: `passes` may take the copy's Pass too (name, Pass): a boss's own stun passes until its bound.
    template <class Passes>
    bool Refuse(std::uint64_t controller, std::int32_t slot, bool own_call, std::string_view name, Passes passes) {
        if (own_call || !Gated(controller)) {
            return false;
        }
        if (slot != 0) {
            // design-boss-copy-smooth-0151 S2 (one animation writer, every slot): a boss copy's own AI no longer
            // plays its own eye guard, hands or arms over the owner's (the Mover's play of the owner's slot runs in
            // our own call and passes). Counted per copy (TakeSlotRefused), and put in the ring with its slot: a boss
            // resumed gets it back (CoopBossNative::Table::NoteRefusedPlay). Never a slot-0 takeover.
            const int i = Find(controller);
            if (i < 0 || all_slots_[static_cast<std::size_t>(i)].load(std::memory_order_acquire) == 0) {
                return false;
            }
            slot_refused_[static_cast<std::size_t>(i)].fetch_add(1, std::memory_order_relaxed);
            refused_slots_.fetch_add(1, std::memory_order_relaxed);
            Push(controller, name, slot);
            return true;
        }
        if constexpr (std::is_invocable_v<Passes, std::string_view, Pass>) {
            if (passes(name, PassOf(controller))) {
                return false;
            }
        } else if (passes(name)) {
            return false;
        }
        refused_.fetch_add(1, std::memory_order_relaxed);
        Push(controller, name, 0);
        return true;
    }

    // Writer: the asks refused since the last call, mapped to their copies (an ask whose controller left the table
    // since is dropped). Oldest first.
    std::vector<RefusedAsk> Take() {
        std::vector<RefusedAsk> out;
        const std::uint64_t head = head_.load(std::memory_order_acquire);
        if (head - tail_ > kRing) {
            tail_ = head - kRing;  // (overwritten before read: lost, counted in refused_ all the same)
        }
        for (; tail_ < head; ++tail_) {
            Cell& cell = ring_[tail_ % kRing];
            if (cell.ready.load(std::memory_order_acquire) != tail_ + 1) {
                continue;  // (being written, or written over)
            }
            const std::uint64_t controller = cell.controller.load(std::memory_order_relaxed);
            const std::int32_t slot = cell.slot.load(std::memory_order_relaxed);
            std::array<char, kName> name{};
            for (std::size_t i = 0; i < kName; ++i) {
                name[i] = cell.name[i].load(std::memory_order_relaxed);
            }
            std::atomic_thread_fence(std::memory_order_acquire);  // (the name's loads before the second ticket load)
            if (cell.ready.load(std::memory_order_relaxed) != tail_ + 1) {
                continue;  // (written over while read)
            }
            name[kName - 1] = 0;
            const auto a = address_.find(controller);
            if (a == address_.end()) {
                continue;
            }
            out.push_back({a->second, std::string(name.data()), slot});
        }
        return out;
    }

    // Writer (S2): the other-slot asks refused for `controller` since the last take.
    std::uint32_t TakeSlotRefused(std::uint64_t controller) {
        const int i = Find(controller);
        return i < 0 ? 0u : slot_refused_[static_cast<std::size_t>(i)].exchange(0, std::memory_order_relaxed);
    }
    std::uint64_t RefusedSlotsTotal() const { return refused_slots_.load(std::memory_order_relaxed); }

    // The total of refused asks so far (the 5 s log line).
    std::uint64_t RefusedTotal() const { return refused_.load(std::memory_order_relaxed); }
    std::size_t Count() const { return count_.load(std::memory_order_acquire); }

private:
    static constexpr std::uint64_t kEmpty = 0;
    static constexpr std::uint64_t kGone = 1;  // a tombstone: probes go on past it (controllers are never 1)
    static constexpr std::size_t kLifts = 16;   // R1: copies made ours since the writer's last Update

    bool Lifted(std::uint64_t address) const {
        if (lifts_.load(std::memory_order_acquire) == 0 || address <= kGone) {
            return false;
        }
        for (const auto& l : lifted_) {
            if (l.load(std::memory_order_acquire) == address) {
                return true;
            }
        }
        return false;
    }
    void DropLifts(const std::array<std::uint64_t, kLifts>& was) {
        for (std::size_t i = 0; i < kLifts; ++i) {
            std::uint64_t v = was[i];
            if (v != 0 && lifted_[i].compare_exchange_strong(v, 0, std::memory_order_acq_rel)) {
                lifts_.fetch_sub(1, std::memory_order_acq_rel);
            }
        }
    }

    static std::size_t Hash(std::uint64_t controller) { return static_cast<std::size_t>(controller >> 4) % kSlots; }
    // The slot holding `controller`, or -1 (loads only: any thread).
    int Find(std::uint64_t controller) const {
        const std::size_t h = Hash(controller);
        for (std::size_t p = 0; p < kProbes; ++p) {
            const std::uint64_t c = slots_[(h + p) % kSlots].load(std::memory_order_acquire);
            if (c == controller) {
                return static_cast<int>((h + p) % kSlots);
            }
            if (c == kEmpty) {
                return -1;
            }
        }
        return -1;
    }

    void Wipe() {
        dirty_ = false;
        count_.store(0, std::memory_order_release);
        for (auto& s : slots_) {
            s.store(kEmpty, std::memory_order_release);
        }
        address_.clear();
    }

    struct Cell {
        std::atomic<std::uint64_t> ready{0};  // ticket + 1 once written
        std::atomic<std::uint64_t> controller{0};
        std::atomic<std::int32_t> slot{0};
        std::array<std::atomic<char>, kName> name{};
    };

    void Push(std::uint64_t controller, std::string_view name, std::int32_t slot) {
        const std::uint64_t t = head_.fetch_add(1, std::memory_order_acq_rel);
        Cell& cell = ring_[t % kRing];
        cell.ready.store(0, std::memory_order_relaxed);
        std::atomic_thread_fence(std::memory_order_release);  // (a reader sees 0 before any of the new name)
        cell.controller.store(controller, std::memory_order_relaxed);
        cell.slot.store(slot, std::memory_order_relaxed);
        for (std::size_t i = 0; i < kName; ++i) {
            cell.name[i].store(i < name.size() && i + 1 < kName ? name[i] : '\0', std::memory_order_relaxed);
        }
        cell.ready.store(t + 1, std::memory_order_release);
    }

    std::array<std::atomic<std::uint64_t>, kSlots> slots_{};
    std::array<std::atomic<std::uint8_t>, kSlots> pass_{};  // (phase 6) each slot's Pass, written before its controller
    std::array<std::atomic<std::uint64_t>, kSlots> actor_{};  // (R1) each slot's copy, written before its controller
    std::array<std::atomic<std::uint8_t>, kSlots> all_slots_{};      // (S2) each entry's GateEntry::all_slots
    std::array<std::atomic<std::uint32_t>, kSlots> slot_refused_{};  // (S2) other-slot asks refused, per entry
    std::atomic<std::uint64_t> refused_slots_{0};                    // (S2) all of them, ever
    std::array<std::atomic<std::uint64_t>, kLifts> lifted_{};  // (R1) copies made ours: Lift, dropped by Update
    std::atomic<std::size_t> lifts_{0};
    std::atomic<std::size_t> count_{0};
    std::atomic<bool> wipe_{false};
    std::atomic<std::uint64_t> refused_{0};
    std::array<Cell, kRing> ring_{};
    std::atomic<std::uint64_t> head_{0};
    // Writer only.
    std::unordered_map<std::uint64_t, std::uint64_t> address_;  // controller -> copy
    bool dirty_ = false;                                         // a slot written since the last wipe
    std::uint64_t tail_ = 0;
};

// fix-twinrova-takeover-wait-idle-0144 (R1 timing, R2): the Mover's record of copies made ours (Release), writer
// side (under the Mover's lock). R1: a wish list handed in before the release never gates the copy again (kept until a
// newer list, at most kKeepMs). R2: an ask its own AI made in the frame it became ours, refused before the lift
// (taken at the next GateFrame), is played once now (the wake path), as the new owner's stream never plays it.
class Handover {
public:
    static constexpr std::uint64_t kKeepMs = 2000;

    // Release: `actor` made ours at `now_ms`; wish lists up to `last_old_list` were made before it.
    void Released(std::uint64_t actor, std::uint64_t last_old_list, std::uint64_t now_ms) {
        if (released_.size() >= 256 && !released_.contains(actor)) {
            return;
        }
        released_[actor] = Record{last_old_list, now_ms, true};
    }
    // GateFrame: may wish list `list` gate `actor`? False for a list from before its release; a newer one ends
    // the record (a copy again: gated as any copy).
    bool MayGate(std::uint64_t actor, std::uint64_t list) {
        const auto r = released_.find(actor);
        if (r == released_.end()) {
            return true;
        }
        if (list > r->second.last_old_list) {
            released_.erase(r);
            return true;
        }
        return false;
    }
    // GateFrame: of the refused asks just taken, those of copies made ours since the last frame, one per copy and slot (its
    // newest), taken out of `asks`. Each is played once (R2).
    std::vector<RefusedAsk> TakeFresh(std::vector<RefusedAsk>& asks) {
        std::vector<RefusedAsk> out;
        for (auto it = asks.rbegin(); it != asks.rend(); ++it) {
            const auto r = released_.find(it->address);
            if (r == released_.end() || !r->second.fresh) {
                continue;
            }
            if (std::none_of(out.begin(), out.end(), [&](const RefusedAsk& o) {
                    return o.address == it->address && o.slot == it->slot;
                })) {
                out.push_back(*it);
            }
        }
        std::erase_if(asks, [&](const RefusedAsk& a) {
            const auto r = released_.find(a.address);
            return r != released_.end() && r->second.fresh;
        });
        std::reverse(out.begin(), out.end());
        return out;
    }
    // GateFrame's end: the releases are no longer this frame's; records past kKeepMs go.
    void Frame(std::uint64_t now_ms) {
        for (auto& [actor, r] : released_) {
            r.fresh = false;
        }
        std::erase_if(released_, [now_ms](const auto& e) { return now_ms > e.second.at_ms + kKeepMs; });
    }
    void Clear() { released_.clear(); }
    std::size_t Size() const { return released_.size(); }

private:
    struct Record {
        std::uint64_t last_old_list = 0;
        std::uint64_t at_ms = 0;
        bool fresh = true;  // made ours since the last GateFrame
    };
    std::unordered_map<std::uint64_t, Record> released_;
};

// The session ended: the Mover's last wish lists (the owners' plays and places, the removes, the idle gate) are over.
// Nothing hands in a newer list then, so the owner's last play was put over the copy's own AI's every game frame for
// good. Empties all four; returns the copies they held (gated, placed or idle-gated, each once), which are ours now.
// A play that gates nothing (a door shown open) is only dropped.
template <class Plays, class Poses>
std::vector<std::uint64_t> EndWishes(Plays& plays, Poses& poses, std::vector<std::uint64_t>& removes,
                                     std::vector<std::uint64_t>& idle_gate) {
    std::vector<std::uint64_t> ours;
    const auto add = [&ours](std::uint64_t a) {
        if (std::find(ours.begin(), ours.end(), a) == ours.end()) {
            ours.push_back(a);
        }
    };
    for (const auto& p : plays) {
        if (p.gate) {
            add(p.address);
        }
    }
    for (const auto& p : poses) {
        add(p.actor);
    }
    for (const std::uint64_t a : idle_gate) {
        add(a);
    }
    plays.clear();
    poses.clear();
    removes.clear();
    idle_gate.clear();
    return ours;
}

// The Mover's note of a refused ask: true when it is the first one for this copy or names another animation (by
// `base`, AnimationBase: a LOD or variant suffix is the same) than the last one noted, which it then remembers. One
// takeover note per change of the copy's own wish, as the put-back branch gave one per change.
template <class Base>
bool NewAsk(std::unordered_map<std::uint64_t, std::string>& last, std::uint64_t address, std::string_view name,
            Base base) {
    std::string& was = last[address];
    if (!was.empty() && base(was) == base(name)) {
        return false;
    }
    was = std::string(name);
    return true;
}

inline Table& TheTable() {
    static Table table;
    return table;
}

} // namespace CoopCopyGate
