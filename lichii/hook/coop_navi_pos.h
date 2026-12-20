// SPDX-License-Identifier: GPL-3.0-or-later
//
// design-fix-494 option C (row 494 = 481, "Navi doesn't go above player puppets"; patch 0075, hos_coop_navi_pos.h).
// The game's "where does Navi fly for this target slot" (main+0x467340, c_025.cpp:15043) treats a slot whose target's
// affiliation byte (slot+0xdf) reads 3 (Player) as LINK: her wait place beside the shoulder, measured from that body's
// root, and never the Navi manager's place. Another player's body (`_Pvp` copy, native twin, a formed player's unseen
// Link body) carries the Player's AffiliationRef, so she parks beside its face. While the game runs that function for a
// slot that holds ANOTHER player's body, the byte reads 1 (Enemy); it is put back to 3 when the function returns. Her
// own AI then flies to the manager's place (NaviPos + the copy's CenterPosOffset 0.6 = over the head), as on a Foe.
// Our own Link is never touched; nothing of ours moves our Navi.
//
// Threads: AI queries may run off the main thread, so the wrap reads a small fixed-size id snapshot that the
// once-a-frame glue publishes (atomics only), and keeps the slot it changed per thread (the caller's thread_local).
// The two other game readers of the byte (QueryTargetGetTargetAffiliation f_7102aee220, QueryTargetGetTargetInfoActor
// f_7102aee610) read the EXECUTING actor's own slot array ([[[node+8]+8]+0x1f0]+0x270]+0x418 +0x28 + i*0x130, as
// QueryTargetGetTargetInfoForNavi f_7102aefd40 does), so only nodes of Navi's own brain, run in order on her AI
// thread, can read her slots; none runs inside the wrapped call. Plain logic, tested in tests/lichii/navi_pos_test.cpp;
// the glue is coop_hookshot.cpp Wrap (HOS_COOP_WRAP_NAVI_POS) and coop_objects.cpp NaviOverrideFrame (the snapshot).
//
// fix-owner5c-u4 round 3 (review-owner5c-u4-r2 item 1). Her slots keep another player's PARKED body (the real Player
// twin 500 m above their place, a donor or a plain puppet hidden under the floor, a lift's spare): the game's own slot
// fill does not read the attention valid switch that keeps those bodies out of the lock-on (row 382/433 CopyAim; owner5c
// P1 log: id 871 = 0x367 switched "no target" at 76239, still in her slots to 107134), so she went 500 m away on her
// own pick, with or without ZL. The function's Player branch (slot byte 3, c_025.cpp:15100-15142; design-fix-494 P3)
// is "her wait place beside the shoulder (main+0x468560 on the Navi manager) + the SLOT actor's root (slot+0x20..0x28)".
// So for a slot holding a parked body, during the call only, the slot's root reads OUR Link's root (actor+0x31c, the
// calc thread's snapshot) and its byte reads Player: the game itself puts her beside our Link's shoulder, as when she
// targets our Link. Phase 1 puts both back (only values still ours). Round 2's AnswerParked is gone: the branch it
// copied (manager mode 3, L_7100467604) reads the Navi MANAGER's target place (manager+0xaf0), not our Link.
#pragma once

#include <algorithm>
#include <array>
#include <atomic>
#include <cstddef>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <optional>
#include <string>
#include <vector>

namespace CoopNaviPos {

// Offsets into a Navi target slot (0x130 bytes; design-fix-494 P3/P4, c_025.cpp:15094-15099, c_049.cpp:21713).
namespace addr {
inline constexpr std::uint64_t kSlotKind = 0x12a;         // u8: 2 = an actor slot
inline constexpr std::uint64_t kSlotAffiliation = 0xdf;   // u8: the target's affiliation (3 Player, 1 Enemy)
inline constexpr std::uint64_t kSlotActorId = 0x18;       // u32: the slot's ActorLink (slot+8) id (link+0x10)
// The Player branch (byte 3, c_025.cpp f_7100467340 :15100-15127) adds her wait place to ONE of three slot points:
// - default (L_710046748c :15128) and the [sp+56] path when the manager+0xa98 actor is gone (L_71004677bc :15332):
//   slot+0x20 = the target's root (refresh c_020.cpp:8912 -> f_710037fb60 :10056-10060 copies actor+0x31c);
// - wait-place mode 8 (manager+0x1080, or +0xa48 when that reads 15; L_71004677e8 :15343-15346): slot+0x2c = the
//   target's root again (refresh c_020.cpp:8979-8985, actor+0x31c);
// - f_7100468560 flag [sp+60] == 1 (L_7100467740 :15301-15304): slot+0x68 = the target's Navi attention point
//   (attention object +116, refresh c_020.cpp:9172-9179; design-fix-494 P5).
// Other slot reads on that branch: +0x12a kind and +0xdf byte (the branch pick) and +0xac/+0xb8/+0xc4 (L_7100467510
// :15161-15163, a unit axis that turns her output direction; a direction, never a place: left alone).
inline constexpr std::uint64_t kSlotRoot = 0x20;          // 3 x f32
inline constexpr std::uint64_t kSlotRootB = 0x2c;         // 3 x f32 (mode 8)
inline constexpr std::uint64_t kSlotAttention = 0x68;     // 3 x f32 ([sp+60] path)
inline constexpr std::uint64_t kActorPosition = 0x31c;    // actor: 3 x f32, its root (CoopPuppet::addr::kActorPosition)
}  // namespace addr

inline constexpr std::uint8_t kActorSlot = 2;
inline constexpr std::uint8_t kPlayer = 3;
inline constexpr std::uint8_t kEnemy = 1;
inline constexpr std::uint32_t kNoId = 0xffffffffu;

// The other players' body ids, published once a frame, read by the wrap on any thread. Fixed size: 4 players x up to
// 4 bodies each fit with room. Seqlock-free: each id is its own atomic and `count` is stored last (release), so a
// reader sees at worst a mix of two frames' ids, never a torn id; an id that left one frame ago only means one more
// call with the byte as Enemy on a body that is going away.
class Bodies {
public:
    static constexpr std::size_t kMax = 24;

    void Publish(const std::vector<std::uint32_t>& ids, std::uint32_t own_link_id) {
        std::size_t n = 0;
        for (const std::uint32_t id : ids) {
            if (id == kNoId || id == own_link_id || n >= kMax) continue;
            ids_[n++].store(id, std::memory_order_relaxed);
        }
        own_.store(own_link_id, std::memory_order_relaxed);
        count_.store(n, std::memory_order_release);
    }
    void Clear() { count_.store(0, std::memory_order_release); }
    bool Empty() const { return count_.load(std::memory_order_acquire) == 0; }
    // True for another player's body; never for our own Link's id or none.
    bool Has(std::uint32_t id) const {
        const std::size_t n = count_.load(std::memory_order_acquire);
        if (n == 0 || id == kNoId || id == own_.load(std::memory_order_relaxed)) return false;
        for (std::size_t i = 0; i < n && i < kMax; ++i) {
            if (ids_[i].load(std::memory_order_relaxed) == id) return true;
        }
        return false;
    }

private:
    std::array<std::atomic<std::uint32_t>, kMax> ids_{};
    std::atomic<std::uint32_t> own_{kNoId};
    std::atomic<std::size_t> count_{0};
};

// Round 3: our Link's root as the calc thread last read it (OurLinkActor + kActorPosition), read by the wrap on any
// thread. Each float is its own atomic and `valid` is stored last (release): at worst a mix of two frames' places.
class LinkPlace {
public:
    void Publish(const std::array<float, 3>& at) {
        for (std::size_t i = 0; i < 3; ++i) at_[i].store(at[i], std::memory_order_relaxed);
        valid_.store(true, std::memory_order_release);
    }
    void Clear() { valid_.store(false, std::memory_order_release); }
    std::optional<std::array<float, 3>> Get() const {
        if (!valid_.load(std::memory_order_acquire)) return std::nullopt;
        std::array<float, 3> at{};
        for (std::size_t i = 0; i < 3; ++i) at[i] = at_[i].load(std::memory_order_relaxed);
        return at;
    }

private:
    std::array<std::atomic<float>, 3> at_{};
    std::atomic<bool> valid_{false};
};

inline LinkPlace& TheLinkPlace() {
    static LinkPlace place;
    return place;
}

inline bool Finite(const std::array<float, 3>& v) {
    for (const float f : v) {
        if (!(f == f) || f > 1e9f || f < -1e9f) return false;
    }
    return true;
}

// Round 4: the three slot points the Player branch can read, in Held's order.
inline constexpr std::array<std::uint64_t, 3> kSlotPoints{addr::kSlotRoot, addr::kSlotRootB, addr::kSlotAttention};
// The parked body's attention point sits this close to its root at most (a Link body: the point over its head); a
// larger or broken lift (a stale point) is not carried over: our Link's root is used for it as for the roots.
inline constexpr float kMaxAttentionLift = 5.0f;

// Our Link's matching value for each slot point: the roots -> our Link's root; the attention point -> our Link's root
// + the parked body's own lift (attention point - root), the same body shape, so it is our Link's attention point.
inline std::array<std::array<float, 3>, 3> PointsFor(const std::array<float, 3>& link_root,
                                                     const std::array<std::array<float, 3>, 3>& was) {
    std::array<std::array<float, 3>, 3> put{link_root, link_root, link_root};
    std::array<float, 3> lift{};
    bool ok = Finite(was[0]) && Finite(was[2]);
    for (std::size_t i = 0; ok && i < 3; ++i) {
        lift[i] = was[2][i] - was[0][i];
        ok = lift[i] <= kMaxAttentionLift && lift[i] >= -kMaxAttentionLift;
    }
    if (ok) {
        for (std::size_t i = 0; i < 3; ++i) put[2][i] = link_root[i] + lift[i];
    }
    return put;
}

// What a call changed (the caller keeps one per thread).
struct Held {
    std::uint64_t slot = 0;     // the slot we changed; 0: none
    std::uint32_t id = kNoId;   // its target's id (for the log)
    bool parked = false;        // round 3: a parked body's slot (points and byte), else the Enemy byte only
    std::uint8_t byte_was = 0;  // parked: the byte before the call
    std::array<std::array<float, 3>, 3> points_was{};  // parked: kSlotPoints before the call
    std::array<std::array<float, 3>, 3> points_put{};  // parked: what we stored there (our Link's)
    bool placed = false;      // own form: the root came from the matching placement (fix-navi-form-choppy-0141)
    std::uint32_t frame = 0;  // own form: OwnForm's publish count at the call
};

// Phase 0 (before the game's function, x0 = the slot). Stores Enemy into the affiliation byte when: nothing is held
// on this thread, the slot is non-null, its kind reads 2, its byte reads 3 and its id is another player's body. Any
// unreadable read or refused write -> nothing. Returns true when it stored (then `held` names the slot).
// `read(address, out, size)` / `write(address, in, size)` -> false when refused.
template <class Read, class Write>
bool Enter(Read&& read, Write&& write, std::uint64_t slot, const Bodies& bodies, Held& held) {
    if (held.slot != 0 || slot == 0 || bodies.Empty()) return false;
    std::uint8_t kind = 0, affiliation = 0;
    std::uint32_t id = kNoId;
    if (!read(slot + addr::kSlotKind, &kind, sizeof kind) || kind != kActorSlot ||
        !read(slot + addr::kSlotAffiliation, &affiliation, sizeof affiliation) || affiliation != kPlayer ||
        !read(slot + addr::kSlotActorId, &id, sizeof id) || !bodies.Has(id)) {
        return false;
    }
    const std::uint8_t enemy = kEnemy;
    if (!write(slot + addr::kSlotAffiliation, &enemy, sizeof enemy)) return false;
    held.slot = slot;
    held.id = id;
    return true;
}

// Round 3/4, phase 0: when the slot is an actor slot holding another player's PARKED body (`parked`) and our Link's
// root is known (`link_root`, finite), stores our Link's matching points into all three slot points (kSlotPoints,
// PointsFor) and Player into the byte (when it was not already), so whichever point the game's Player branch reads
// answers "beside our Link's shoulder". Nothing held on this thread first. A refused write puts back everything
// stored. Returns true when it stored (then `held` names the slot, parked).
template <class Read, class Write>
bool EnterParked(Read&& read, Write&& write, std::uint64_t slot, const Bodies& parked,
                 const std::optional<std::array<float, 3>>& link_root, Held& held) {
    if (held.slot != 0 || slot == 0 || parked.Empty() || !link_root || !Finite(*link_root)) return false;
    std::uint8_t kind = 0, affiliation = 0;
    std::uint32_t id = kNoId;
    std::array<std::array<float, 3>, 3> was{};
    if (!read(slot + addr::kSlotKind, &kind, sizeof kind) || kind != kActorSlot ||
        !read(slot + addr::kSlotActorId, &id, sizeof id) || !parked.Has(id) ||
        !read(slot + addr::kSlotAffiliation, &affiliation, sizeof affiliation)) {
        return false;
    }
    for (std::size_t i = 0; i < kSlotPoints.size(); ++i) {
        if (!read(slot + kSlotPoints[i], was[i].data(), sizeof was[i])) return false;
    }
    const auto put = PointsFor(*link_root, was);
    const auto undo = [&](std::size_t stored) {
        for (std::size_t i = 0; i < stored; ++i) write(slot + kSlotPoints[i], was[i].data(), sizeof was[i]);
    };
    for (std::size_t i = 0; i < kSlotPoints.size(); ++i) {
        if (!write(slot + kSlotPoints[i], put[i].data(), sizeof put[i])) {
            undo(i);
            return false;
        }
    }
    if (affiliation != kPlayer) {
        const std::uint8_t player = kPlayer;
        if (!write(slot + addr::kSlotAffiliation, &player, sizeof player)) {
            undo(kSlotPoints.size());
            return false;
        }
    }
    held = Held{};
    held.slot = slot;
    held.id = id;
    held.parked = true;
    held.byte_was = affiliation;
    held.points_was = was;
    held.points_put = put;
    return true;
}

// owner8 form control P2 (reports/design-owner8-form-control.md section 3 P2, fact 8/10): while OUR player is in an
// enemy form, our hidden Link is set on the form once a frame AFTER the form moved (main+0x4c6580), so his root runs
// 0.09-0.18 m behind the body and her wait place (shoulder offset + the slot's root) chops after it. For a slot holding
// OUR Link, during the call only, the three slot points read the FORM's root (the parked path's swap, same put-back;
// the byte stays Player, it is our Link): the game's own Player branch then puts her beside the form. Published by
// the forms caller (coop_enemy_forms_game.cpp, calc thread) once a frame while a form is live, cleared otherwise.
// fix-navi-form-choppy-0141: one placement of our hidden Link by the form Anchor (coop_form_anchor.cpp Next): the place
// written to his root (LeadPlace, kLeadM ahead of the form) and the form's root it was taken from.
struct OwnFormPlaced {
    std::array<float, 3> link{};
    std::array<float, 3> form{};
};
inline constexpr std::size_t kOwnFormPlaced = 4;   // the last placements kept (her calls see at most a frame or two old)
inline constexpr float kPlacedMatchM = 0.05f;      // a slot root this close to a placement IS that placement
struct OwnFormPlace {
    std::uint32_t link_id = kNoId;
    std::array<float, 3> root{};
    std::uint32_t frame = 0;                                // Publish count (the log's "two answers in one frame")
    std::size_t placed_count = 0;                           // valid entries of placed
    std::array<OwnFormPlaced, kOwnFormPlaced> placed{};
    // fix-navi-form-choppy-0144 ("target uneven", only once a burst of this form kind showed it, chop::Fixes): the
    // form actor, whose own root (actor+0x31c) her call reads at the call instead of the placement's form root.
    std::uint64_t actor = 0;
    bool live_root = false;
};

// fix-navi-form-choppy-0141 (owner 0140-14: "Navi animation still choppy in forms"). Her slot root is the game's own
// copy of our hidden Link's root (refresh c_020.cpp:8912, actor+0x31c), taken on her AI thread (BaseProcExecutor) at
// the game's moment; P2 answered it with the form root our main-thread hook published LAST, a value of another moment.
// Link is placed kLeadM ahead of the form along its facing (fix-form-control-0140), so the two are only the same form
// place when the publish and her refresh fall in the same order every frame; when they do not, her calls in one frame
// get roots up to one frame of travel apart (Wolfos 9.7 m/s: 0.32 m) and she steps back and forth. The form root that
// belongs to the slot root she holds is the one Link was placed from: a placement whose Link place matches the slot
// root (kPlacedMatchM) gives its form root; none (Link not placed by us, e.g. the ground window) gives the published
// root as before. Returns which one was used in *matched.
inline std::array<float, 3> FormRootFor(const OwnFormPlace& form, const std::array<float, 3>& slot_root, bool* matched) {
    float best = kPlacedMatchM * kPlacedMatchM;
    const std::array<float, 3>* root = nullptr;
    for (std::size_t i = 0; i < form.placed_count && i < form.placed.size(); ++i) {
        const OwnFormPlaced& p = form.placed[i];
        if (!Finite(p.link) || !Finite(p.form)) continue;
        float d = 0;
        for (std::size_t k = 0; k < 3; ++k) d += (p.link[k] - slot_root[k]) * (p.link[k] - slot_root[k]);
        if (d <= best) {
            best = d;
            root = &p.form;
        }
    }
    if (matched != nullptr) *matched = root != nullptr;
    return root != nullptr ? *root : form.root;
}
class OwnForm {
public:
    void Publish(std::uint32_t link_id, const std::array<float, 3>& root, std::uint64_t actor = 0,
                 bool live_root = false) {
        for (std::size_t i = 0; i < 3; ++i) at_[i].store(root[i], std::memory_order_relaxed);
        actor_.store(actor, std::memory_order_relaxed);
        live_root_.store(live_root && actor != 0, std::memory_order_relaxed);
        id_.store(link_id, std::memory_order_relaxed);
        frame_.fetch_add(1, std::memory_order_relaxed);
        valid_.store(link_id != kNoId && Finite(root), std::memory_order_release);
    }
    // fix-navi-form-choppy-0141: the Anchor placed our Link at `link` from the form's root `form` (one writer: the
    // forms caller's thread; seqlock per cell, readers on any thread drop a cell written meanwhile).
    void NotePlace(const std::array<float, 3>& link, const std::array<float, 3>& form) {
        if (!Finite(link) || !Finite(form)) return;
        Cell& c = cells_[next_++ % cells_.size()];
        c.seq.fetch_add(1, std::memory_order_acq_rel);  // odd: being written
        for (std::size_t i = 0; i < 3; ++i) {
            c.v[i].store(link[i], std::memory_order_relaxed);
            c.v[3 + i].store(form[i], std::memory_order_relaxed);
        }
        c.epoch.store(epoch_.load(std::memory_order_relaxed), std::memory_order_relaxed);
        c.seq.fetch_add(1, std::memory_order_release);  // even: done
    }
    // Also forgets every placement (a new form starts with none).
    void Clear() {
        valid_.store(false, std::memory_order_release);
        epoch_.fetch_add(1, std::memory_order_acq_rel);
    }
    std::optional<OwnFormPlace> Get() const {
        if (!valid_.load(std::memory_order_acquire)) return std::nullopt;
        OwnFormPlace p;
        p.link_id = id_.load(std::memory_order_relaxed);
        p.frame = frame_.load(std::memory_order_relaxed);
        p.actor = actor_.load(std::memory_order_relaxed);
        p.live_root = live_root_.load(std::memory_order_relaxed);
        for (std::size_t i = 0; i < 3; ++i) p.root[i] = at_[i].load(std::memory_order_relaxed);
        const std::uint32_t epoch = epoch_.load(std::memory_order_acquire);
        for (const Cell& c : cells_) {
            const std::uint32_t s1 = c.seq.load(std::memory_order_acquire);
            if (s1 == 0 || (s1 & 1u) != 0) continue;
            OwnFormPlaced e;
            for (std::size_t i = 0; i < 3; ++i) {
                e.link[i] = c.v[i].load(std::memory_order_relaxed);
                e.form[i] = c.v[3 + i].load(std::memory_order_relaxed);
            }
            const std::uint32_t cell_epoch = c.epoch.load(std::memory_order_relaxed);
            std::atomic_thread_fence(std::memory_order_acquire);
            if (c.seq.load(std::memory_order_relaxed) != s1 || cell_epoch != epoch) continue;
            p.placed[p.placed_count++] = e;
        }
        return p;
    }

private:
    struct Cell {
        std::atomic<std::uint32_t> seq{0};
        std::atomic<std::uint32_t> epoch{0};
        std::array<std::atomic<float>, 6> v{};
    };
    std::array<std::atomic<float>, 3> at_{};
    std::atomic<std::uint32_t> id_{kNoId};
    std::atomic<std::uint32_t> frame_{0};
    std::atomic<std::uint64_t> actor_{0};
    std::atomic<bool> live_root_{false};
    std::atomic<bool> valid_{false};
    std::array<Cell, kOwnFormPlaced> cells_{};
    std::size_t next_ = 0;  // the writer's own
    std::atomic<std::uint32_t> epoch_{1};
};
inline OwnForm& TheOwnForm() {
    static OwnForm form;
    return form;
}

// fix-navi-swap-0140: the root a parked (or unheld) slot is measured from. While our form is live (`form` valid) our
// hidden Link is set on the form a frame late (P2 above: 0.09-0.18 m behind), so her wait place taken from his root
// chopped after the form exactly as P2 found for her own slot: the form's root then; else our Link's (`link`).
inline std::optional<std::array<float, 3>> HomeRoot(const std::optional<OwnFormPlace>& form,
                                                    const std::optional<std::array<float, 3>>& link) {
    if (form && form->link_id != kNoId && Finite(form->root)) return form->root;
    return link;
}

// P2, phase 0: the slot is an actor slot holding OUR Link (`form->link_id`) with the Player byte: its three points are
// stored as PointsFor(form root, was) (the attention point keeps Link's own lift over his root). Nothing held on this
// thread first; a refused write puts back what was stored. Returns true when it stored (then `held` names the slot,
// parked with byte_was Player, so Leave never touches the byte).
template <class Read, class Write>
bool EnterOwnForm(Read&& read, Write&& write, std::uint64_t slot, const std::optional<OwnFormPlace>& form,
                  Held& held) {
    if (held.slot != 0 || slot == 0 || !form || form->link_id == kNoId || !Finite(form->root)) return false;
    std::uint8_t kind = 0, affiliation = 0;
    std::uint32_t id = kNoId;
    if (!read(slot + addr::kSlotKind, &kind, sizeof kind) || kind != kActorSlot ||
        !read(slot + addr::kSlotActorId, &id, sizeof id) || id != form->link_id ||
        !read(slot + addr::kSlotAffiliation, &affiliation, sizeof affiliation) || affiliation != kPlayer) {
        return false;
    }
    std::array<std::array<float, 3>, 3> was{};
    for (std::size_t i = 0; i < kSlotPoints.size(); ++i) {
        if (!read(slot + kSlotPoints[i], was[i].data(), sizeof was[i])) return false;
    }
    bool matched = false;
    // fix-navi-form-choppy-0144: once a burst of this kind showed her target uneven, the form actor's own root read
    // now (her call's own clock); FormRootFor (fix-navi-form-choppy-0141) when that is off or the read fails.
    std::array<float, 3> live{};
    const bool live_read = form->live_root && form->actor != 0 &&
                           read(form->actor + addr::kActorPosition, live.data(), sizeof live) && Finite(live);
    const auto put = PointsFor(live_read ? live : FormRootFor(*form, was[0], &matched), was);
    matched = matched || live_read;
    for (std::size_t i = 0; i < kSlotPoints.size(); ++i) {
        if (!write(slot + kSlotPoints[i], put[i].data(), sizeof put[i])) {
            for (std::size_t j = 0; j < i; ++j) write(slot + kSlotPoints[j], was[j].data(), sizeof was[j]);
            return false;
        }
    }
    held = Held{};
    held.slot = slot;
    held.id = id;
    held.parked = true;
    held.byte_was = kPlayer;
    held.points_was = was;
    held.points_put = put;
    held.placed = matched;
    held.frame = form->frame;
    return true;
}

// D1 N4 (P1's "navi follow:" line): the last own-form swap the wrap made (any thread), read by the forms caller once
// in 30 frames: how many calls swapped since the last read, and the slot root the game held there (our Link's root as
// the game's refresh copied it) -> what it read instead. Each float its own atomic (a mix of two calls at worst).
class FollowSeen {
public:
    // fix-navi-form-choppy-0141: `placed` (the root came from Link's matching placement) and `frame` (OwnForm's
    // publish count at the call) for the line's "from placement" and "frames with two answers" counts.
    void Note(const std::array<float, 3>& slot_root, const std::array<float, 3>& put, bool placed = false,
              std::uint32_t frame = 0) {
        float d = 0;
        for (std::size_t i = 0; i < 3; ++i) {
            const float was_put = put_[i].load(std::memory_order_relaxed);
            d += (was_put - put[i]) * (was_put - put[i]);
            was_[i].store(slot_root[i], std::memory_order_relaxed);
            put_[i].store(put[i], std::memory_order_relaxed);
        }
        if (frame != 0 && last_frame_.exchange(frame, std::memory_order_relaxed) == frame && d > 1e-4f &&
            mixed_frame_.exchange(frame, std::memory_order_relaxed) != frame) {
            mixed_.fetch_add(1, std::memory_order_relaxed);
        }
        if (placed) placed_.fetch_add(1, std::memory_order_relaxed);
        noted_.store(true, std::memory_order_relaxed);
        calls_.fetch_add(1, std::memory_order_release);
    }
    // fix-navi-form-choppy-0144 (the burst probe): the last put of any call, without taking the counts; nothing
    // before the first call.
    std::optional<std::array<float, 3>> LastPut() const {
        if (!noted_.load(std::memory_order_acquire)) return std::nullopt;
        std::array<float, 3> p{};
        for (std::size_t i = 0; i < 3; ++i) p[i] = put_[i].load(std::memory_order_relaxed);
        return p;
    }
    struct FollowSnapshot {
        std::uint32_t calls = 0;
        std::uint32_t placed = 0;  // of calls: the root from Link's matching placement
        std::uint32_t mixed = 0;   // frames in which her calls got two different roots
        std::array<float, 3> slot_root{};
        std::array<float, 3> put{};
    };
    FollowSnapshot Take() {
        FollowSnapshot s;
        s.calls = calls_.exchange(0, std::memory_order_acquire);
        s.placed = placed_.exchange(0, std::memory_order_relaxed);
        s.mixed = mixed_.exchange(0, std::memory_order_relaxed);
        for (std::size_t i = 0; i < 3; ++i) {
            s.slot_root[i] = was_[i].load(std::memory_order_relaxed);
            s.put[i] = put_[i].load(std::memory_order_relaxed);
        }
        return s;
    }

private:
    std::array<std::atomic<float>, 3> was_{};
    std::array<std::atomic<float>, 3> put_{};
    std::atomic<std::uint32_t> calls_{0};
    std::atomic<std::uint32_t> placed_{0};
    std::atomic<std::uint32_t> mixed_{0};
    std::atomic<std::uint32_t> last_frame_{0};
    std::atomic<std::uint32_t> mixed_frame_{0};
    std::atomic<bool> noted_{false};
};
inline FollowSeen& TheFollowSeen() {
    static FollowSeen seen;
    return seen;
}

// Phase 1 (after the game's function). Enemy switch: puts Player back only when its byte still reads Enemy. Parked
// (round 3/4): puts each slot point back only when it still reads what we stored, and the byte only when it still reads
// the Player we stored. A value anyone else wrote meanwhile is theirs. Always forgets the held slot. True when it stored.
template <class Read, class Write>
bool Leave(Read&& read, Write&& write, Held& held) {
    const Held was = held;
    held = Held{};
    if (was.slot == 0) return false;
    std::uint8_t affiliation = 0;
    if (was.parked) {
        bool stored = false;
        for (std::size_t i = 0; i < kSlotPoints.size(); ++i) {
            std::array<float, 3> now{};
            if (read(was.slot + kSlotPoints[i], now.data(), sizeof now) && now == was.points_put[i]) {
                stored = write(was.slot + kSlotPoints[i], was.points_was[i].data(), sizeof now) || stored;
            }
        }
        if (was.byte_was != kPlayer && read(was.slot + addr::kSlotAffiliation, &affiliation, sizeof affiliation) &&
            affiliation == kPlayer) {
            stored = write(was.slot + addr::kSlotAffiliation, &was.byte_was, sizeof was.byte_was) || stored;
        }
        return stored;
    }
    if (!read(was.slot + addr::kSlotAffiliation, &affiliation, sizeof affiliation) || affiliation != kEnemy) return false;
    const std::uint8_t player = kPlayer;
    return write(was.slot + addr::kSlotAffiliation, &player, sizeof player);
}

// fix-owner5c-u4 (owner5c symptom 6, "P1's Navi disappeared and never came back"): the snapshot held EVERY other
// player's body (live, parked 500 m under the map, native twins) whenever PvP was on, so her own pick of a near player
// with no ZL (held back by owner5b u6 for the override and NAVI_STATE only) still went Enemy here and she flew over
// that body, and over a PARKED one 500 m down (owner5c P1 log: "navi own: on P2 (id 1292): off body (... 500.29 ...)").
// Only the body of the player her ZL lock holds (CoopNaviState::HeldPlayer, the one NaviTargetNow returns) DRAWN at
// their place (Director::LivePvpAimActor) goes in: never a parked one, never a plain puppet hidden for a hide (round 2,
// review item 2: LivePvpActor can be that one). No held lock: empty, so the Enemy switch does nothing.
struct Candidate {
    std::uint8_t player = 0;
    std::uint32_t id = kNoId;
    bool parked = false;
};
inline std::vector<std::uint32_t> HeldBodyIds(std::uint8_t held, const std::vector<Candidate>& bodies) {
    std::vector<std::uint32_t> ids;
    if (held == 0) return ids;
    for (const Candidate& c : bodies) {
        if (c.player != held || c.parked || c.id == kNoId) continue;
        if (std::find(ids.begin(), ids.end(), c.id) == ids.end()) ids.push_back(c.id);
    }
    return ids;
}
// Round 2: every other player's body that is NOT drawn at their place (`parked` candidates: the parked twin or donor,
// a lift's spare, a plain puppet hidden for a hide), once each; an id also given as shown (parked false) is left out.
inline std::vector<std::uint32_t> ParkedBodyIds(const std::vector<Candidate>& bodies) {
    std::vector<std::uint32_t> ids;
    for (const Candidate& c : bodies) {
        if (!c.parked || c.id == kNoId || c.player == 0) continue;
        const bool shown = std::any_of(bodies.begin(), bodies.end(),
                                       [&c](const Candidate& o) { return !o.parked && o.id == c.id; });
        if (!shown && std::find(ids.begin(), ids.end(), c.id) == ids.end()) ids.push_back(c.id);
    }
    return ids;
}

// fix-navi-swap-0140 (owner 0140-13: "I switched to an npc and Navi was really choppy and didn't fly to another target,
// this happens while in a form too"). With no ZL lock, her OWN pick of another player's DRAWN body (the aim; owner5b u6
// holds that pick back from the override and NAVI_STATE only) still took the game's Player branch of the fly-to
// function, measured from THAT body's root: she flew to her wait place beside the other player's shoulder (owner log
// 0140-13 game1: "navi own: on P2 (id 711): ... off body (0.79 1.16 -0.45; 0.91 m aside)"; game2: "on P1 (id 1045):
// ... off body (... 0.48 m aside)") and back to ours each time her pick changed (game1: 32 "is Navi's own pick" /
// "no longer held back" flips), and a player's body kept her pick instead of a real target. Each new body a character
// swap or a lift makes re-enters her slots (game1 0x2c7 -> 0x362 -> 0x467 -> 0x476). Every other player's drawn body
// that our ZL lock does NOT hold is answered like a parked one: she waits by our own Link (or our form) on it. The held
// player's drawn body stays Enemy (HeldBodyIds); a player with no number is never listed.
inline std::vector<std::uint32_t> UnheldBodyIds(std::uint8_t held, const std::vector<Candidate>& bodies) {
    std::vector<std::uint32_t> ids;
    for (const Candidate& c : bodies) {
        if (c.parked || c.id == kNoId || c.player == 0 || c.player == held) continue;
        if (std::find(ids.begin(), ids.end(), c.id) == ids.end()) ids.push_back(c.id);
    }
    return ids;
}
// The list the glue publishes as TheParked: ParkedBodyIds, then UnheldBodyIds not already in it.
inline std::vector<std::uint32_t> WaitBodyIds(std::uint8_t held, const std::vector<Candidate>& bodies) {
    std::vector<std::uint32_t> ids = ParkedBodyIds(bodies);
    for (const std::uint32_t id : UnheldBodyIds(held, bodies)) {
        if (std::find(ids.begin(), ids.end(), id) == ids.end()) ids.push_back(id);
    }
    return ids;
}

// One line each time what is published changes: "for P<n> (held)" or "none (no held lock)". Nothing before the first
// held lock (solo, PvP off). fix-navi-swap-0140: `unheld` (of the parked count) the other players' drawn bodies our ZL
// lock does not hold, said only when there are some.
class PublishLog {
public:
    std::optional<std::string> Line(std::uint8_t held, std::size_t count, std::size_t parked = 0,
                                     std::size_t unheld = 0) {
        if (held == held_ && count == count_ && parked == parked_ && unheld == unheld_) return std::nullopt;
        held_ = held;
        count_ = count;
        parked_ = parked;
        unheld_ = unheld;
        std::string line = held == 0 || count == 0
                               ? std::string("coop: navi pos: bodies published: none (") +
                                     (held == 0 ? "no held lock" : "the held player has no shown body") + ")"
                               : "coop: navi pos: bodies published for P" + std::to_string(held) +
                                     " (held): " + std::to_string(count) + " shown body(ies)";
        return line + "; " + std::to_string(parked) + " parked body(ies): she waits by our Link on them" +
               (unheld != 0 ? " (" + std::to_string(unheld) +
                                  " of them drawn at their player's place, not held by our ZL lock: fix-navi-swap-0140)"
                            : std::string());
    }

private:
    std::uint8_t held_ = 0;
    std::size_t count_ = 0;
    std::size_t parked_ = 0;
    std::size_t unheld_ = 0;
};

// The one snapshot the glue publishes and the wrap reads.
inline Bodies& TheBodies() {
    static Bodies bodies;
    return bodies;
}
// Round 2: the other players' parked bodies (ParkedBodyIds), published beside it.
inline Bodies& TheParked() {
    static Bodies bodies;
    return bodies;
}

// fix-navi-form-choppy-0141 round 2 (owner 12-10: "When I swap to an npc, Navi becomes choppy and doesn't work. Also
// when you hold a player, the same thing happens. Navi just stops working and teleports to the players location every
// couple frames ... Navi gets fixed with a load of the save"; review-navi-form-choppy-0141 items 1-2). Every answer
// above works from a LIST of other players' bodies (TheBodies / TheParked: Director::LivePvpAimActor, LivePvpActor,
// LivePvpParkedActor(s)), so a body that is in none of them still takes the game's Player branch, measured from THAT
// body's root: she flies to that player's place (or 500 m away to a parked one) and back to ours when her pick moves on.
// A character swap and a lift each make new bodies and drop old ones from those lists (owner log 0140-14 #4: at P1's
// character swap "Navi's target id 0x342 = no player body (1 bodies)", a body the lists had named "P1's body" a
// moment before); such a body, still in the scene with the Player affiliation, stays in her lock-on list until the
// scene is made again, which a save load does. The rule that needs no list: with our Link's id known (published by
// the calc thread each frame while the lists are on), the Player branch is for OUR Link only. A slot with the Player
// byte on any other id is answered as a parked one (EnterParked: our Link's or our form's root, put back after).
// Solo, PvP off, no session: our id is not published (kNoId), nothing changes.
class OwnLink {
public:
    void Publish(std::uint32_t id) { id_.store(id, std::memory_order_release); }
    std::uint32_t Get() const { return id_.load(std::memory_order_acquire); }

private:
    std::atomic<std::uint32_t> id_{kNoId};
};
inline OwnLink& TheOwnLink() {
    static OwnLink link;
    return link;
}
// Phase 0, after every list answer said no: an actor slot whose byte reads Player and whose id is neither none nor
// our own Link (`own_id`, kNoId: off) is measured from `home_root` as EnterParked does. Returns true when it stored.
template <class Read, class Write>
bool EnterStray(Read&& read, Write&& write, std::uint64_t slot, std::uint32_t own_id,
                const std::optional<std::array<float, 3>>& home_root, Held& held) {
    if (held.slot != 0 || slot == 0 || own_id == kNoId || !home_root) return false;
    std::uint8_t kind = 0, affiliation = 0;
    std::uint32_t id = kNoId;
    if (!read(slot + addr::kSlotKind, &kind, sizeof kind) || kind != kActorSlot ||
        !read(slot + addr::kSlotAffiliation, &affiliation, sizeof affiliation) || affiliation != kPlayer ||
        !read(slot + addr::kSlotActorId, &id, sizeof id) || id == kNoId || id == own_id) {
        return false;
    }
    Bodies one;
    one.Publish({id}, own_id);
    return EnterParked(read, write, slot, one, home_root, held);
}

// test-owner-fix-revert-proof-0141: the wrap's phase 0 (coop_hookshot.cpp HOS_COOP_WRAP_NAVI_POS) in its order, moved
// here unchanged so a unit test holds it: our own form first (owner8 form control P2, fix-navi-form-choppy-0141), then
// a parked body (fix-owner5c-u4, fix-navi-swap-0140), then another player's drawn body (design-fix-494 option C), then
// a stray Player body (fix-navi-form-choppy-0141 round 2). The first that stores answers. `link_place` and `own_id`
// are read only when their step is reached, as the wrap read them.
enum class Entered { none, own_form, parked, body, stray };
template <class Read, class Write, class LinkPlaceFn, class OwnIdFn>
Entered EnterFirst(Read&& read, Write&& write, std::uint64_t slot, const std::optional<OwnFormPlace>& own_form,
                   const Bodies& parked, const Bodies& bodies, LinkPlaceFn&& link_place, OwnIdFn&& own_id, Held& held) {
    if (EnterOwnForm(read, write, slot, own_form, held)) return Entered::own_form;
    if (EnterParked(read, write, slot, parked, HomeRoot(own_form, link_place()), held)) return Entered::parked;
    if (Enter(read, write, slot, bodies, held)) return Entered::body;
    if (EnterStray(read, write, slot, own_id(), HomeRoot(own_form, link_place()), held)) return Entered::stray;
    return Entered::none;
}

// --- fix-navi-swap-0140-2: Navi's OWN pick skips another player's body our ZL lock does not hold ---
//
// Owner 0140-13: "I switched to an npc and Navi ... didn't fly to another target, this happens while in a form too".
// 2454f541d (WaitBodyIds) stopped the shoulder darts, but her pick itself stayed on the other player's body: she waited
// by our Link instead of going on to the next real target. Her pick is not a search of her own (design-fix-493-2
// section 3, game code read): her update main+0x497ea0 drops her target link (manager+0xa68) every frame and refills it
// with main+0xbc3e0(receiver = our Link's attention receiver, &category 1, link, n = 0) at main+0x498070 (dump
// c_026.cpp:21236-21250; main.plain: 97f090dc there, a bl to main+0xbc3e0). main+0xbc3e0 (c_004.cpp:8677) is "the
// receiver's n-th target of one category": for category 1 (the lock-on list) it needs n < the count u32
// receiver+0x78, takes the entry pointer [[receiver+0x80] + 8n] through main+0xbc250, and sets the link only when that
// entry's record (entry[0]) has bit 0 (valid) of its u16 +0x20; the record's actor is [record+8] (main+0xbc960 compares
// that actor's id [actor+0x18] with the link's +0x10). n = 0: she takes entry 0, the game's best lock-on target, or
// nothing. Patch 0086 wraps main+0xbc3e0 (hos_coop_navi_pick.h); for THIS call only (return address main+0x498074,
// category 1, n 0) the module may raise n before the game runs it: when entry 0 is valid and is a body in TheParked
// (another player's parked body, or their drawn body our ZL lock does not hold: WaitBodyIds), n becomes the first later
// entry that is valid and not such a body: the target the game ranks next (an enemy, an NPC, a sign, a chest), the one
// she would take with stock Link and no other player there. No such entry: n stays 0 (she takes the body and waits by
// our Link, 2454f541d). The game's own checks (n < count, valid) still run under its lock, so a list that changed since
// our read only gives what the game's own call gives. Never while ZL is held or her LockingOn reads 1 (the glue): then
// the game's own pick runs and a ZL lock on a player is as before (HeldPlayer needs her target to BE that body).
// Solo, PvP off, no session: TheParked is empty, nothing is read.
namespace pick {
inline constexpr std::uint64_t kNaviPickReturn = 0x498074;  // main+: after the bl main+0xbc3e0 at main+0x498070
inline constexpr std::uint32_t kLockOnCategory = 1;         // *x1 of that call
inline constexpr std::uint64_t kLockOnCount = 0x78;         // receiver: u32 the lock-on list's count
inline constexpr std::uint64_t kLockOnEntries = 0x80;       // receiver: -> the entry pointers (8 bytes each)
inline constexpr std::uint64_t kRecordFlags = 0x20;         // record: u16, bit 0 valid
inline constexpr std::uint64_t kRecordActor = 0x8;          // record: -> the actor
inline constexpr std::uint64_t kActorId = 0x18;             // actor: u32 its id (CoopPvpNative::kActorId)
inline constexpr std::uint32_t kMaxEntries = 32;            // at most this many entries are read
}  // namespace pick

struct PickEntry {
    bool valid = false;
    std::uint32_t id = kNoId;  // kNoId: no record / no actor / unread
};
// Whether a call of main+0xbc3e0 is Navi's own pick: return address main+kNaviPickReturn, category 1, n 0.
inline bool IsNaviPickCall(std::uint64_t main_base, std::uint64_t return_address, std::uint32_t category,
                           std::uint64_t n) {
    return main_base != 0 && return_address == main_base + pick::kNaviPickReturn &&
           category == pick::kLockOnCategory && (n & 0xffffffffu) == 0;
}
// The receiver's lock-on list as the game reads it (count, then each entry's record: valid bit, actor id). Empty when
// the receiver or its count is unreadable; an entry that cannot be read is invalid with no id.
template <class Read>
std::vector<PickEntry> ReadLockOnList(Read&& read, std::uint64_t receiver) {
    std::vector<PickEntry> list;
    std::uint32_t count = 0;
    std::uint64_t entries = 0;
    if (receiver == 0 || !read(receiver + pick::kLockOnCount, &count, sizeof count) || count == 0 ||
        !read(receiver + pick::kLockOnEntries, &entries, sizeof entries) || entries == 0) {
        return list;
    }
    const std::uint32_t n = std::min(count, pick::kMaxEntries);
    for (std::uint32_t i = 0; i < n; ++i) {
        PickEntry e;
        std::uint64_t entry = 0, record = 0, actor = 0;
        std::uint16_t flags = 0;
        if (read(entries + 8ull * i, &entry, sizeof entry) && entry != 0 && read(entry, &record, sizeof record) &&
            record != 0 && read(record + pick::kRecordFlags, &flags, sizeof flags)) {
            e.valid = (flags & 1u) != 0;
            if (read(record + pick::kRecordActor, &actor, sizeof actor) && actor != 0) {
                read(actor + pick::kActorId, &e.id, sizeof e.id);
            }
        }
        list.push_back(e);
    }
    return list;
}
struct PickChoice {
    bool skip = false;              // n is raised to `index`
    std::uint32_t index = 0;
    std::uint32_t from_id = kNoId;  // entry 0's id when it is a waiting body
    std::uint32_t to_id = kNoId;    // the id at `index`
};
// The rule above: `waits(id)` is TheParked().Has(id) in the glue.
template <class Waits>
PickChoice ChoosePick(const std::vector<PickEntry>& list, Waits&& waits) {
    PickChoice c;
    if (list.empty() || !list[0].valid || list[0].id == kNoId || !waits(list[0].id)) return c;
    c.from_id = list[0].id;
    for (std::uint32_t i = 1; i < list.size(); ++i) {
        if (list[i].valid && list[i].id != kNoId && !waits(list[i].id)) {
            c.skip = true;
            c.index = i;
            c.to_id = list[i].id;
            return c;
        }
    }
    return c;
}
// The pick's log: one line when a skip starts or its two ids change, one when it ends; and while our form is live
// (the form half of 0140-13, no navi line in a form in that log) one line when the list's count, entry 0 or her pick
// changes, at most every kFormEveryMs. Nothing in a form-less frame with no skip (solo stays silent).
class PickLog {
public:
    static constexpr std::uint64_t kFormEveryMs = 1000;
    std::optional<std::string> Line(std::uint64_t now_ms, const std::vector<PickEntry>& list, const PickChoice& c,
                                    bool form, bool held) {
        const std::uint32_t first = list.empty() ? kNoId : list[0].id;
        const std::uint32_t picked = c.skip ? c.to_id : (!list.empty() && list[0].valid ? first : kNoId);
        if (c.skip != skip_ || (c.skip && (c.from_id != from_ || c.to_id != to_))) {
            const bool was = skip_;
            skip_ = c.skip;
            from_ = c.from_id;
            to_ = c.to_id;
            if (c.skip) {
                return "coop: navi pick: her own pick was body " + std::to_string(c.from_id) +
                       " (another player's, not held by our ZL lock): the next target id " + std::to_string(c.to_id) +
                       " (entry " + std::to_string(c.index) + " of " + std::to_string(list.size()) + ") instead" +
                       (form ? ", in our form" : "") + " (fix-navi-swap-0140-2)";
            }
            if (was) {
                return "coop: navi pick: the game's own pick again (" + std::to_string(list.size()) +
                       " lock-on targets, entry 0 id " + Id(first) + (held ? ", ZL lock held" : "") + ")";
            }
        }
        if (!form) {
            form_said_ = false;
            return std::nullopt;
        }
        if (form_said_ && list.size() == form_count_ && first == form_first_ && picked == form_picked_) {
            return std::nullopt;
        }
        if (form_said_ && now_ms >= form_ms_ && now_ms - form_ms_ < kFormEveryMs) return std::nullopt;
        form_said_ = true;
        form_ms_ = now_ms;
        form_count_ = list.size();
        form_first_ = first;
        form_picked_ = picked;
        return "coop: navi pick: in our form: " + std::to_string(list.size()) + " lock-on targets, entry 0 id " +
               Id(first) + (!list.empty() && !list[0].valid ? " (not valid)" : "") + ", her pick id " + Id(picked) +
               (held ? " (ZL lock held)" : "");
    }

private:
    static std::string Id(std::uint32_t id) { return id == kNoId ? std::string("none") : std::to_string(id); }
    bool skip_ = false;
    std::uint32_t from_ = kNoId, to_ = kNoId;
    bool form_said_ = false;
    std::uint64_t form_ms_ = 0;
    std::size_t form_count_ = 0;
    std::uint32_t form_first_ = kNoId, form_picked_ = kNoId;
};

// fix-navi-form-choppy-0144 (owner rc-0143-3: "Navi following forms is still choppy"; reports/rca-navi-form-choppy-0144.md).
// The wrap answers only the slot's three points; her wait place still reads the Navi manager's copy of our HIDDEN Link
// (0.35 m ahead of the form, teleported every frame): S1 its mode (manager+0x1080, or +0xa48 = the player's state when
// +0x1080 reads 15; main+0x4685fc), S2 its facing (manager+0x1074 / +0x107c, or the player's forward column +0x89c /
// +0x8b4 when +0x1074 reads NaN 0x7fc00000; main+0x468648), S3 her own mover. A 30-frame sample cannot tell which, so:
// a burst of kFrames frames in a row from the first frame the form runs over kStartMps names the cause (Judge), and
// a fix is applied only for a cause a burst of that form kind showed (Fixes), with the game's own override words.
namespace chop {
inline constexpr std::size_t kFrames = 90;
inline constexpr std::size_t kLineFrames = 10;   // frames per compact line
inline constexpr float kStartMps = 2.0f;
inline constexpr int kPerForm = 2;
inline constexpr int kPerSession = 6;
inline constexpr std::uint32_t kModeNone = 15;            // manager+0x1080: none (then +0xa48)
inline constexpr std::uint32_t kFacingNone = 0x7fc00000u;  // manager+0x1074: none (then +0x89c / +0x8b4)
inline constexpr float kJumpDeg = 20.0f;   // a facing change over this in one frame is a jump
inline constexpr float kMovingM = 0.01f;   // a form step over this is a moving frame
inline constexpr float kNoStep = 0.25f;    // her target stepped under this share of the form's step
inline constexpr float kDouble = 1.75f;    // ... or over this share
inline constexpr float kJerkM = 0.03f;     // her step changed by more than this (or half the form's step) in a frame
inline constexpr int kModeCause = 2;       // (one change is the form starting to run)
inline constexpr int kFacingCause = 2;
inline constexpr int kTargetCause = 3;
inline constexpr int kStepCause = 3;
inline constexpr float kRestMps = 0.3f;    // the form stands still: her mode then is the one S1 holds

// One frame of the burst (all read on the forms caller's frame).
struct Sample {
    std::optional<std::array<float, 3>> navi;  // her root (nothing: not found)
    std::array<float, 3> form{};
    std::array<float, 3> link{};
    std::optional<std::array<float, 3>> put;   // the wrap's last own-form put (nothing: no call yet)
    bool manager = false;                      // the manager words below were read
    std::uint32_t player_mode = 0;             // +0xa48
    std::uint32_t mode = kModeNone;            // +0x1080
    std::uint32_t facing_x = kFacingNone;      // +0x1074 (bits)
    float facing_z = 0;                        // +0x107c
    float player_x = 0;                        // +0x89c
    float player_z = 0;                        // +0x8b4
};

inline float Bits(std::uint32_t w) {
    float f;
    std::memcpy(&f, &w, sizeof f);
    return f;
}
inline std::uint32_t Word(float f) {
    std::uint32_t w;
    std::memcpy(&w, &f, sizeof w);
    return w;
}
// The mode her wait place uses (main+0x4685fc-468608).
inline std::uint32_t Mode(const Sample& s) { return s.mode == kModeNone ? s.player_mode : s.mode; }
// The facing her wait place is turned by (main+0x468648-46867c), as a yaw atan2(x, z) in degrees.
inline std::optional<float> FacingDeg(const Sample& s) {
    if (!s.manager) return std::nullopt;
    const bool none = s.facing_x == kFacingNone;
    const float x = none ? s.player_x : Bits(s.facing_x), z = none ? s.player_z : s.facing_z;
    if (!std::isfinite(x) || !std::isfinite(z) || (x == 0.0f && z == 0.0f)) return std::nullopt;
    return std::atan2(x, z) * 57.29578f;
}
inline float Flat(const std::array<float, 3>& a, const std::array<float, 3>& b) {
    return std::sqrt((a[0] - b[0]) * (a[0] - b[0]) + (a[2] - b[2]) * (a[2] - b[2]));
}

struct Verdict {
    int mode_changed = 0;
    int facing_jumped = 0;
    int no_step = 0;
    int doubled = 0;
    int step_uneven = 0;  // her step jerked while her target stepped evenly (two frames)
    bool S1() const { return mode_changed >= kModeCause; }
    bool S2() const { return facing_jumped >= kFacingCause; }
    bool Target() const { return no_step + doubled >= kTargetCause; }
    bool S3() const { return step_uneven >= kStepCause && !S1() && !S2() && !Target(); }
    bool Smooth() const { return !S1() && !S2() && !Target() && !S3(); }
    std::string Line(const std::string& kind) const {
        std::string causes;
        if (S1()) causes += " S1 (mode)";
        if (S2()) causes += " S2 (facing)";
        if (Target()) causes += " target";
        if (S3()) causes += " S3 (her own step)";
        return "navi chop: " + kind + ": mode changed " + std::to_string(mode_changed) + " | facing jumped " +
               std::to_string(facing_jumped) + " (over 20 deg a frame) | target uneven (" + std::to_string(no_step) +
               " no step, " + std::to_string(doubled) + " double) | her step uneven with a smooth target " +
               std::to_string(step_uneven) + " ->" + (causes.empty() ? std::string(" smooth") : causes);
    }
};

// Plain logic over the burst's frames (kFrames in the game; any count here).
inline Verdict Judge(const std::vector<Sample>& s) {
    Verdict v;
    std::vector<bool> even(s.size(), false);  // her target stepped with the form (or the form stood) at frame i
    for (std::size_t i = 1; i < s.size(); ++i) {
        const Sample& a = s[i - 1];
        const Sample& b = s[i];
        if (a.manager && b.manager && Mode(a) != Mode(b)) ++v.mode_changed;
        const auto fa = FacingDeg(a), fb = FacingDeg(b);
        if (fa && fb) {
            float d = std::fabs(*fb - *fa);
            if (d > 180.0f) d = 360.0f - d;
            if (d > kJumpDeg) ++v.facing_jumped;
        }
        if (!a.put || !b.put) continue;
        const float f = Flat(a.form, b.form), p = Flat(*a.put, *b.put);
        if (f > kMovingM && p < kNoStep * f) {
            ++v.no_step;
        } else if (f > kMovingM && p > kDouble * f) {
            ++v.doubled;
        } else {
            even[i] = true;
        }
        if (i < 2 || !even[i - 1] || !s[i - 2].navi || !a.navi || !b.navi) continue;
        const std::array<float, 3>& n0 = *s[i - 2].navi;
        const std::array<float, 3>& n1 = *a.navi;
        const std::array<float, 3>& n2 = *b.navi;
        const float jx = (n2[0] - n1[0]) - (n1[0] - n0[0]), jz = (n2[2] - n1[2]) - (n1[2] - n0[2]);
        if (std::sqrt(jx * jx + jz * jz) > std::max(kJerkM, 0.5f * f)) ++v.step_uneven;
    }
    return v;
}

// The bursts: at most kPerForm a form and kPerSession a session, each kFrames frames in a row; one compact line per
// kLineFrames frames and the verdict at the end.
class Burst {
public:
    struct Out {
        std::vector<std::string> lines;
        std::optional<Verdict> verdict;
    };
    // A new form (or a swap): a burst in flight is dropped (its frames belong to the last form).
    void NewForm() {
        form_bursts_ = 0;
        samples_.clear();
    }
    // This frame is to be sampled: a burst runs, or the form runs over kStartMps with bursts left.
    bool Wants(float speed_mps) const {
        if (!samples_.empty()) return true;
        return std::isfinite(speed_mps) && speed_mps > kStartMps && form_bursts_ < kPerForm &&
               session_bursts_ < kPerSession;
    }
    Out Add(const Sample& s, const std::string& kind) {
        Out out;
        if (samples_.empty()) {
            ++form_bursts_;
            ++session_bursts_;
        }
        samples_.push_back(s);
        const std::size_t n = samples_.size();
        if (n % kLineFrames == 0 || n == kFrames) out.lines.push_back(Frames(n - ((n - 1) % kLineFrames) - 1, n));
        if (n >= kFrames) {
            out.verdict = Judge(samples_);
            out.lines.push_back(out.verdict->Line(kind));
            samples_.clear();
        }
        return out;
    }
    bool Running() const { return !samples_.empty(); }
    int SessionBursts() const { return session_bursts_; }

private:
    static std::string Xz(const std::array<float, 3>& v) {
        char b[48];
        std::snprintf(b, sizeof b, "%.2f %.2f", static_cast<double>(v[0]), static_cast<double>(v[2]));
        return b;
    }
    std::string Frames(std::size_t from, std::size_t to) const {
        std::string line = "navi chop: burst " + std::to_string(session_bursts_) + " f " + std::to_string(from) + "-" +
                           std::to_string(to - 1) + " (n navi, f form, l Link, p put; x z; m a48/1080; F yaw, o = "
                           "+0x1074 set):";
        for (std::size_t i = from; i < to; ++i) {
            const Sample& s = samples_[i];
            line += " [n " + (s.navi ? Xz(*s.navi) : std::string("?")) + " f " + Xz(s.form) + " l " + Xz(s.link) +
                    " p " + (s.put ? Xz(*s.put) : std::string("?"));
            if (s.manager) {
                char b[48];
                const auto yaw = FacingDeg(s);
                std::snprintf(b, sizeof b, " m %u/%u F %.0f%s", s.player_mode, s.mode,
                              static_cast<double>(yaw.value_or(0.0f)), !yaw ? "?" : s.facing_x != kFacingNone ? "o" : "");
                line += b;
            } else {
                line += " m ?";
            }
            line += "]";
        }
        return line;
    }
    std::vector<Sample> samples_;
    int form_bursts_ = 0;
    int session_bursts_ = 0;
};

// What a form kind's bursts showed (kept for the session; a fix only for a cause seen).
struct Fixes {
    bool mode = false;      // S1: hold +0x1080 at rest_mode
    bool facing = false;    // S2: the form's facing in +0x1074 / +0x107c
    bool live_root = false; // target uneven: the form actor's own root at her call (EnterOwnForm)
    std::optional<std::uint32_t> rest_mode;  // the mode she has with the form standing still (+0xa48 then)
    // True when this verdict turned a fix on.
    bool Take(const Verdict& v) {
        const bool was_mode = mode, was_facing = facing, was_live = live_root;
        mode = mode || v.S1();
        facing = facing || v.S2();
        live_root = live_root || v.Target();
        return mode != was_mode || facing != was_facing || live_root != was_live;
    }
    // The form stands still and +0x1080 reads none: her mode then (+0xa48), when it is one the game's table knows.
    void NoteRest(float speed_mps, const Sample& s) {
        if (s.manager && std::isfinite(speed_mps) && speed_mps < kRestMps && s.mode == kModeNone &&
            s.player_mode >= 1 && s.player_mode <= 14) {
            rest_mode = s.player_mode;
        }
    }
};

// The form's flat facing (its rows' forward column x = rows[2], z = rows[8]), normalised, as the two words of
// +0x1074 / +0x107c; nothing when unreadable or vertical.
inline std::optional<std::array<std::uint32_t, 2>> FacingWords(const std::array<float, 9>& rows) {
    const float x = rows[2], z = rows[8];
    const float len = std::sqrt(x * x + z * z);
    if (!std::isfinite(len) || len < 1e-4f) return std::nullopt;
    return std::array<std::uint32_t, 2>{Word(x / len), Word(z / len)};
}

// One override held in the manager (S1: the mode word; S2: the facing pair), the way coop_navi_override.h holds
// +0x1084: we take it only while it reads the game's own none (`free`), it is ours only while it still reads what we
// stored, and letting go puts back what it read when we took it, only if it still reads ours. Anything else is the
// game's (it writes +0x1074 itself, main+0x45cc54-45cc5c): hands off. At most one store a frame.
template <std::size_t N>
class Hold {
public:
    using Words = std::array<std::uint32_t, N>;
    struct Out {
        std::optional<Words> store;
        bool taken = false;  // the store takes the field (log)
        bool given = false;  // the store puts it back
        bool lost = false;   // the field read another value: the game's now
    };
    // `want`: the value to hold this frame (nothing: let go). `field`: read this frame (nothing: unread, nothing done).
    Out Frame(const std::optional<Words>& want, const std::optional<Words>& field, bool free) {
        Out out;
        if (!field) return out;
        if (ours_ && *field != last_) {
            ours_ = false;
            out.lost = true;
        }
        if (!want) {
            if (ours_) {
                ours_ = false;
                out.store = before_;
                out.given = true;
            }
            return out;
        }
        if (!ours_) {
            if (!free) return out;
            before_ = *field;
            last_ = *want;
            ours_ = true;
            out.store = *want;
            out.taken = true;
            return out;
        }
        if (*want != last_) {
            last_ = *want;
            out.store = *want;
        }
        return out;
    }
    void Refused() { ours_ = false; }  // the store failed: nothing of ours is there
    void Forget() { ours_ = false; }   // the manager changed: the old field is not ours to touch
    bool Ours() const { return ours_; }

private:
    bool ours_ = false;
    Words before_{};
    Words last_{};
};

}  // namespace chop

}  // namespace CoopNaviPos
