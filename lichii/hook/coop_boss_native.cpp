// SPDX-License-Identifier: GPL-3.0-or-later
#include "coop_boss_native.h"
#include "coop_boss_tail.h"
#include "coop/protocol/animation_words.hpp"
#include "coop_brain_state.h"
#include "coop_enemy_base.h"
#include "coop_hit_window.h"  // design-boss-copies-0152 P7
#include "coop_morpha_ride.h"
#include "coop_objects_sync.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <limits>
#include <utility>
#include <variant>

#include "coop_boss_watch.h"

namespace CoopBossNative {

namespace {

template <typename T>
T Get(const Request& r, std::size_t at) {
    T v{};
    std::memcpy(&v, r.data() + at, sizeof v);
    return v;
}

template <typename T>
void Put(Request& r, std::size_t at, T v) {
    std::memcpy(r.data() + at, &v, sizeof v);
}

std::string Hex(std::uint64_t v) {
    static const char* digits = "0123456789abcdef";
    std::string s;
    do {
        s.insert(s.begin(), digits[v & 15]);
        v >>= 4;
    } while (v != 0);
    return "0x" + s;
}

} // namespace

std::array<std::optional<coop::protocol::Vec3>, 3> PlacesOf(const Request& r) {
    using namespace addr;
    std::array<std::optional<coop::protocol::Vec3>, 3> places{};
    for (std::size_t i = 0; i < places.size(); ++i) {
        const coop::protocol::Vec3 p{Get<float>(r, kReqPlaces + 12 * i), Get<float>(r, kReqPlaces + 12 * i + 4),
                                     Get<float>(r, kReqPlaces + 12 * i + 8)};
        if (std::isfinite(p[0]) && std::isfinite(p[1]) && std::isfinite(p[2])) {
            places[i] = p;  // (a place whose first float is NaN is none: the game's rule)
        }
    }
    return places;
}

std::optional<BossAction> ActionFromRequest(const Request& r, bool* plug) {
    using namespace addr;
    if (Get<std::uint32_t>(r, kReqKind) != kKind || Get<std::uint32_t>(r, kReqKind2) != kKind2) {
        return std::nullopt;
    }
    BossAction a;
    a.slot = Get<std::int32_t>(r, kReqSlot);
    a.verb = Get<std::int32_t>(r, kReqVerb);
    a.flags = Get<std::uint16_t>(r, kReqFlags);
    const bool has_plug = r[kReqHasPlug] == 1;
    if (plug != nullptr) {
        *plug = has_plug;
    }
    if (!has_plug) {
        a.places = PlacesOf(r);
    }
    const std::array<float, 2> extra{Get<float>(r, kReqExtra), Get<float>(r, kReqExtra + 4)};
    if (std::isfinite(extra[0]) && std::isfinite(extra[1])) {
        a.extra = extra;
    }
    return a;
}

Request RequestFromAction(const BossAction& a, std::uint64_t node) {
    using namespace addr;
    Request r{};
    const float nan = std::numeric_limits<float>::quiet_NaN();
    for (std::size_t i = 0; i < a.places.size(); ++i) {
        const coop::protocol::Vec3 p = a.places[i].value_or(coop::protocol::Vec3{nan, 0.0f, 0.0f});
        for (std::size_t k = 0; k < 3; ++k) {
            Put<float>(r, kReqPlaces + 12 * i + 4 * k, p[k]);
        }
    }
    Put<std::uint32_t>(r, kReqKind, kKind);
    Put<std::uint32_t>(r, kReqKind2, kKind2);
    const std::array<float, 2> extra = a.extra.value_or(std::array<float, 2>{nan, nan});
    Put<float>(r, kReqExtra, extra[0]);
    Put<float>(r, kReqExtra + 4, extra[1]);
    Put<std::uint32_t>(r, kReqKind3, kKind3);
    Put<std::uint64_t>(r, kReqPlug, 0);
    r[kReqHasPlug] = 0;
    Put<std::int32_t>(r, kReqSlot, a.slot);
    Put<std::int32_t>(r, kReqVerb, a.verb);
    Put<std::uint16_t>(r, kReqFlags, a.flags);
    Put<std::uint64_t>(r, kReqNode, node);
    return r;
}

Request KnockFallRepeat(std::uint64_t node) {
    BossAction a;
    a.slot = 0;
    a.verb = addr::kInterruptWeakPointHit;
    a.flags = 0;
    return RequestFromAction(a, node);
}

Request RequestFromAction(const BossAction& a, const OwnAsk& ask, std::uint32_t kind) {
    using namespace addr;
    Request r = RequestFromAction(a, ask.node);
    Put<std::uint32_t>(r, kReqKind3, kind);
    const bool placed = std::any_of(a.places.begin(), a.places.end(), [](const auto& p) { return p.has_value(); });
    if (ask.has_plug && ask.plug != 0 && (ask.named || !placed)) {
        Put<std::uint64_t>(r, kReqPlug, ask.plug);
        r[kReqHasPlug] = 1;
    }
    return r;
}

std::uint32_t KindFor(const std::optional<std::uint32_t>& owner,
                      const std::map<std::pair<std::int32_t, std::int32_t>, OwnAsk>& by_move, const BossAction& a) {
    if (owner) {
        return *owner;
    }
    const auto it = by_move.find({a.slot, a.verb});
    return it != by_move.end() ? it->second.kind : addr::kKind3;
}

std::optional<OwnAsk> AskFor(const std::map<std::pair<std::int32_t, std::int32_t>, OwnAsk>& by_move,
                             const std::map<std::int32_t, OwnAsk>& by_slot, std::uint64_t last, const BossAction& a) {
    if (const auto it = by_move.find({a.slot, a.verb}); it != by_move.end()) {
        return it->second;
    }
    if (const auto it = by_slot.find(a.slot); it != by_slot.end()) {
        return OwnAsk{it->second.node};  // (another move's plug is not this one's)
    }
    if (last != 0) {
        return OwnAsk{last};
    }
    return std::nullopt;
}

std::string_view AskRuleName(AskRule rule) {
    switch (rule) {
    case AskRule::own:
        return "its node of this move";
    case AskRule::slot:
        return "its slot's last node";
    case AskRule::last:
        return "its last node";
    case AskRule::other:
        return "another node of its own";
    case AskRule::all_conflict:
        return "its node of this move, though it chose another variation (every node did)";
    }
    return "?";
}

std::optional<OwnAsk> AskFor(const std::map<std::pair<std::int32_t, std::int32_t>, OwnAsk>& by_move,
                             const std::map<std::int32_t, OwnAsk>& by_slot, std::uint64_t last, const BossAction& a,
                             const OwnVariants& own, const std::optional<std::string>& variant, AskRule* rule) {
    const auto say = [&](AskRule r) {
        if (rule != nullptr) {
            *rule = r;
        }
    };
    const std::optional<OwnAsk> plain = AskFor(by_move, by_slot, last, a);
    const AskRule plain_rule = by_move.contains({a.slot, a.verb}) ? AskRule::own
                               : by_slot.contains(a.slot)         ? AskRule::slot
                                                                  : AskRule::last;
    say(plain_rule);
    if (!variant || !plain) {
        return plain;
    }
    const auto conflicts = [&](std::uint64_t node) {
        const auto it = own.choices.find({node, a.slot, a.verb});
        return it != own.choices.end() && it->second != *variant;
    };
    if (!conflicts(plain->node)) {
        return plain;
    }
    if (const auto it = by_slot.find(a.slot);
        it != by_slot.end() && it->second.node != 0 && !conflicts(it->second.node)) {
        say(AskRule::slot);
        return OwnAsk{it->second.node};
    }
    if (last != 0 && !conflicts(last)) {
        say(AskRule::last);
        return OwnAsk{last};
    }
    for (const auto& [key, chose] : own.choices) {
        const std::uint64_t node = std::get<0>(key);
        if (node != 0 && !conflicts(node)) {
            say(AskRule::other);
            return OwnAsk{node};
        }
    }
    say(AskRule::all_conflict);
    return plain;  // (every node it has chose another variation of this move: the move's own, as before)
}

std::string OwnAskVariant(const Request& r, const std::optional<std::string>& plug_name) {
    if (r[addr::kReqHasPlug] != 1) {
        return {};
    }
    return plug_name && !plug_name->empty() ? *plug_name : std::string("?");
}

std::optional<std::string> VariantOf(const std::optional<BossVariants>& v, std::uint32_t seq) {
    if (!v || seq == 0) {
        return std::nullopt;
    }
    for (const BossVariant& x : v->recent) {
        if (x.seq == seq) {
            return x.name;
        }
    }
    return std::nullopt;
}

namespace {

// ActionVariantOf's entry (nothing: not known).
const BossVariant* ActionVariantEntry(const BossBsa& state, const std::optional<BossVariants>& v) {
    if (!state.action || !v) {
        return nullptr;
    }
    for (auto it = state.recent.rbegin(); it != state.recent.rend(); ++it) {
        if (const auto* a = std::get_if<BossAction>(&it->what); a != nullptr && a->verb != addr::kVerbModelOnlyLod) {
            // Its newest action change: the action now (never the far-distance move: WithoutLodMove).
            const auto x = std::find_if(v->recent.begin(), v->recent.end(),
                                        [&](const BossVariant& b) { return b.seq == it->seq; });
            return x == v->recent.end() ? nullptr : &*x;
        }
    }
    // All of recent are brain changes: the owner sends its action now's variation older than recent (only that one).
    const std::uint32_t front = state.recent.empty() ? state.seq + 1 : state.recent.front().seq;
    for (auto it = v->recent.rbegin(); it != v->recent.rend(); ++it) {
        if (it->seq < front) {
            return &*it;
        }
    }
    return nullptr;
}

} // namespace

namespace {

// fix-enemy-verb233-cause-0153: an owner's state whose move now is the game's far-distance one (an older version sends
// it: addr::kVerbModelOnlyLod): the owner's last real move instead, the newest in the state's changes, else the one of
// its state before (`last`, with that one's variation), else none. The changes stay as sent (their seqs are the chain).
void WithoutLodMove(BossBsa& state, std::optional<BossVariants>& variants, const std::optional<BossBsa>& last,
                    const std::optional<BossVariants>& last_variants) {
    if (!state.action || state.action->verb != addr::kVerbModelOnlyLod) {
        return;
    }
    state.action.reset();
    for (auto it = state.recent.rbegin(); it != state.recent.rend(); ++it) {
        if (const auto* a = std::get_if<BossAction>(&it->what); a != nullptr && a->verb != addr::kVerbModelOnlyLod) {
            state.action = *a;
            return;
        }
    }
    if (!last || !last->action) {
        return;
    }
    state.action = last->action;
    // (ActionVariantEntry takes a move older than the changes from the entry before them: the far one's goes)
    const BossVariant* entry = ActionVariantEntry(*last, last_variants);
    const std::optional<BossVariant> kept = entry != nullptr ? std::optional<BossVariant>(*entry) : std::nullopt;
    if (variants) {
        const std::uint32_t front = state.recent.empty() ? state.seq + 1 : state.recent.front().seq;
        std::erase_if(variants->recent, [&](const BossVariant& v) { return v.seq < front; });
    }
    if (kept) {
        if (!variants) {
            variants.emplace();
        }
        variants->recent.insert(variants->recent.begin(), *kept);
    }
}

} // namespace

std::optional<std::string> ActionVariantOf(const BossBsa& state, const std::optional<BossVariants>& v) {
    if (const BossVariant* x = ActionVariantEntry(state, v)) {
        return x->name;
    }
    return std::nullopt;
}

void Table::SetOn(bool brain, bool actions) {
    std::lock_guard lock(mutex_);
    brain_on_ = brain;
    actions_on_ = brain && actions;
}

bool Table::BrainOn() const {
    std::lock_guard lock(mutex_);
    return brain_on_;
}

bool Table::ActionsOn() const {
    std::lock_guard lock(mutex_);
    return actions_on_;
}

Table::Entry* Table::Find(std::uint64_t bsa) {
    const auto it = by_bsa_.find(bsa);
    return it == by_bsa_.end() ? nullptr : &it->second;
}

Table::Entry* Table::FindActor(std::uint64_t actor) {
    for (auto& [bsa, e] : by_bsa_) {
        if (e.actor == actor) {
            return &e;
        }
    }
    return nullptr;
}

const Table::Entry* Table::FindActor(std::uint64_t actor) const {
    for (const auto& [bsa, e] : by_bsa_) {
        if (e.actor == actor) {
            return &e;
        }
    }
    return nullptr;
}

void Table::SwitchOwnAsks(Entry& e, std::int32_t to) {
    if (e.own_brain == to) {
        return;
    }
    if (!e.own_brain) {
        e.own_brain = to;  // (the first one read: those so far were learnt in it)
        return;
    }
    // What its AI asked or waits to start in the old verb says nothing of the new one (PlanMadeOurs).
    EndStartHold(e, "its brain verb changed");
    e.own_last_verb.clear();
    if ((e.own_by_brain.size() < kMaxOwnBrains || e.own_by_brain.contains(*e.own_brain))) {
        Entry::OwnAskSet& away = e.own_by_brain[*e.own_brain];
        away.asks = std::move(e.own_asks);
        away.slot_asks = std::move(e.own_slot_asks);
        away.variants.choices = std::move(e.own_variants.choices);
    }
    e.own_asks.clear();
    e.own_slot_asks.clear();
    e.own_variants.choices.clear();
    if (const auto it = e.own_by_brain.find(to); it != e.own_by_brain.end()) {
        e.own_asks = std::move(it->second.asks);
        e.own_slot_asks = std::move(it->second.slot_asks);
        e.own_variants.choices = std::move(it->second.variants.choices);
        e.own_by_brain.erase(it);
    }
    e.own_brain = to;
}

void Table::LearnOwnAsk(Entry& e, const Request& request, const std::optional<std::string>& plug_name) {
    // The node (and plug) its own AI names for this move, for the owner's same move (AskFor). Node 0: the game's own
    // node-less ask (main+0xc3290), nothing to learn (design-copy-no-node-ask-0142).
    std::uint64_t node = 0;
    std::memcpy(&node, request.data() + addr::kReqNode, sizeof node);
    if (node == 0) {
        return;
    }
    e.own_node = node;
    const std::int32_t slot = Get<std::int32_t>(request, addr::kReqSlot);
    const std::int32_t verb = Get<std::int32_t>(request, addr::kReqVerb);
    const OwnAsk ask{node, Get<std::uint64_t>(request, addr::kReqPlug), request[addr::kReqHasPlug] == 1, false,
                     Get<std::uint32_t>(request, addr::kReqKind3)};
    if (e.own_asks.size() < kMaxOwnAsks || e.own_asks.contains({slot, verb})) {
        e.own_asks[{slot, verb}] = ask;
    }
    if (e.own_slot_asks.size() < kMaxOwnAsks || e.own_slot_asks.contains(slot)) {
        e.own_slot_asks[slot] = ask;
    }
    if (e.own_variants.choices.size() < kMaxOwnAsks || e.own_variants.choices.contains({node, slot, verb})) {
        e.own_variants.choices[{node, slot, verb}] = OwnAskVariant(request, plug_name);
    }
}

bool ContinuesChain(const BossBsa& ours, const BossBsa& theirs) {
    if (theirs.seq < ours.seq || ours.recent.empty() || ours.recent.back().seq != ours.seq) {
        return false;
    }
    // repeat-window: our newest was a move asked again: the old owner may have replaced it by a newer ask of that move
    // (after ours in theirs) before the new owner's last state of it.
    const auto* last = std::get_if<BossAction>(&ours.recent.back().what);
    const bool may_go = last != nullptr && !last->changed && (last->flags & addr::kReqStartOver) == 0;
    bool newest = false;
    bool common = false;
    bool replaced = false;
    bool other = false;  // (theirs holds one we never had: its own, or it had not had all of ours)
    for (const BossChange& c : theirs.recent) {
        if (c.seq > ours.seq) {
            const auto* a = std::get_if<BossAction>(&c.what);
            replaced = replaced || (may_go && a != nullptr && !a->changed && a->slot == last->slot &&
                                    a->verb == last->verb && a->flags == last->flags);
            continue;
        }
        const auto it = std::find_if(ours.recent.begin(), ours.recent.end(),
                                     [&](const BossChange& x) { return x.seq == c.seq; });
        if (it != ours.recent.end()) {
            if (!(*it == c)) {
                return false;
            }
            common = true;
            newest = newest || c.seq == ours.seq;
        } else if (c.seq > ours.recent.front().seq) {
            other = true;
        }
    }
    // Their change at our newest seq is ours, or it was replaced and an older one is ours: nothing between is missing.
    return newest || (common && replaced && !other);
}

void Table::Note(std::string line) {
    if (notes_.size() < 64) {
        notes_.push_back(std::move(line));
    }
}

void Table::Stream(Entry& e, std::string kind) {
    if (kind == e.stream_last) {
        ++e.stream_run;
        return;
    }
    if (stream_notes_ < kMaxStreamNotes) {
        ++stream_notes_;
        Note(e.name + ": action stream: " + kind +
             (e.stream_last.empty() ? std::string()
                                    : " after " + std::to_string(e.stream_run) + " x " + e.stream_last));
    }
    e.stream_last = std::move(kind);
    e.stream_run = 1;
}

void Table::NoteVariation(Entry& e, std::int32_t verb, const std::string& variant, std::uint32_t seq,
                          std::string_view what) {
    std::uint64_t repeats = 0;
    if (variant.empty()) {
        // fix-feint-log-limit-0152: its AI may ask the plain move anew every frame: the first has its line, the rest
        // are counted (whether taken or not: a copy's "put in" and "not taken yet" take turns in such a run).
        if (const auto run = e.plain_runs.find(verb); run != e.plain_runs.end()) {
            ++run->second;
            return;
        }
        if (!named_moves_.contains({e.name, verb})) {
            return;  // (a move with no named variation so far)
        }
        e.plain_runs.emplace(verb, 0);
    } else {
        named_moves_.insert({e.name, verb});
        if (const auto run = e.plain_runs.find(verb); run != e.plain_runs.end()) {
            repeats = run->second;
            e.plain_runs.erase(run);
        }
    }
    if (variation_notes_ >= kMaxVariationNotes) {
        return;
    }
    ++variation_notes_;
    Note(e.name + ": variation " + std::string(what) + ": verb " + std::to_string(verb) + " " +
         (variant.empty() ? std::string("plain") : "'" + variant + "'") + " (seq " + std::to_string(seq) + ")" +
         (repeats == 0 ? std::string() : " after " + std::to_string(repeats) + " more plain"));
}

void Table::Publish(const std::vector<Boss>& bosses) {
    std::lock_guard lock(mutex_);
    std::map<std::uint64_t, Entry> next;
    // fix-boss-stall-waits-0143: per order group (OrderGroupOf), its members in this walk that are no held attack of
    // their own (waiting, stunned, pressing a player, down, or changed move since the last walk). A member's hold is
    // judged only while every other member of its group holds an attack too: then nobody it waits on can act.
    const auto acting_member = [this](const Boss& m) {
        const auto it = by_bsa_.find(m.bsa);
        const bool moved = it == by_bsa_.end() || it->second.actor != m.actor || it->second.seen_animation != m.animation;
        return moved || !StallJudged(m.animation, m.life, m.own_attack);
    };
    // (Read before the walk below moves the entries out of by_bsa_.)
    std::vector<bool> acting(bosses.size(), false);
    std::map<std::string_view, int> acting_in_group;
    for (std::size_t i = 0; i < bosses.size(); ++i) {
        const Boss& m = bosses[i];
        if (const std::string_view g = OrderGroupOf(m.name); !g.empty() && m.actor != 0 && m.bsa != 0) {
            acting[i] = acting_member(m);
            acting_in_group[g] += acting[i] ? 1 : 0;
        }
    }
    const auto member_waits = [&](const Boss& b) {
        const std::string_view g = OrderGroupOf(b.name);
        if (g.empty()) {
            return false;
        }
        const auto i = static_cast<std::size_t>(&b - bosses.data());
        return acting_in_group[g] - (acting[i] ? 1 : 0) > 0;
    };
    // fix-flare-lizalfos-takeover-wait-0152: per boss, whether it stands in a wait of its fight that lasts as long as
    // others make it: its target cannot be reached, or a living partner of its name fights (a Lizalfos pair's other half
    // comes in on that one's call). (Read here too, before by_bsa_ is moved from.)
    std::vector<bool> standby(bosses.size(), false);
    const auto brain_of = [this](const Boss& m) -> std::optional<std::int32_t> {
        const auto it = by_bsa_.find(m.bsa);
        return it != by_bsa_.end() && it->second.actor == m.actor ? it->second.read_brain : std::nullopt;
    };
    for (std::size_t i = 0; i < bosses.size(); ++i) {
        const Boss& m = bosses[i];
        if (m.plain || !IsMidBoss(m.name)) {
            continue;
        }
        const std::optional<std::int32_t> brain = brain_of(m);
        standby[i] = brain == kBrainInaccessible ||
                     (brain == kBrainStandby && std::any_of(bosses.begin(), bosses.end(), [&](const Boss& o) {
                          return o.actor != m.actor && o.name == m.name && o.life.value_or(0) > 0 &&
                                 brain_of(o) == kBrainLandBattle;
                      }));
    }
    for (const Boss& b : bosses) {
        if (b.actor == 0 || b.bsa == 0) {
            continue;
        }
        Entry e;
        e.event_held = event_ && event_all_;  // (a new one: as SetEvent left the others; per actor at its next call)
        const bool mirror = mirror_ && CoopBossMirror::MirrorsOwnLink(b.name);  // design-150-darklink-mirror-0141
        if (const auto it = by_bsa_.find(b.bsa); it != by_bsa_.end() && it->second.actor == b.actor) {
            e = std::move(it->second);
            if (e.role != b.role || (b.role == Role::copy && e.owner != b.owner)) {
                bool copied_arm = false;  // (build-twinrova-midbeam-0144: armed below, after the take-over resets)
                // (fix-twinrova-hostquit-koume-hangs-0144 F1: her after-attack verb, armed below too; her attack verb)
                bool after_attack_arm = false;
                bool fly_arm = false;  // (fix-twinrova-takeover-wait-idle-0144 R3: a sister made ours between attacks)
                std::int32_t after_attack_beam = -1;
                if (e.mirror) {
                    // design-150-darklink-mirror-0141 (NP5): only the life judge moves; every game keeps its own AI
                    // (OwnTime held for the old copy: no made-ours branch below; StateChanged returns for it).
                    ++counts_.mirror_owner_changes;
                }
                Note(b.name + ": now " + (b.role == Role::owner ? "ours: our game runs it (sends its verbs)"
                                          : e.role == Role::copy ? "a copy of a new owner: it waits for that owner's state"
                                                                 : "a copy: it takes the owner's verbs"));
                // Row 149: a copy made ours whose body ran the owner's verbs while its own AI's were skipped (each
                // skipped request answered as taken): its AI may wait for a move its body never ran and never ask
                // the held one's end. Its brain verb is set again once (Step): it chooses from what its body does.
                // A copy in its own time (our event, its death) ran its own AI: left as it is.
                // design-enemy-sync phase 6 (phase 4 step 2, bosses too): a copy made ours within kHitLateSteps of
                // our own last hit or stun on it (its DAMAGE 0's hand-over) makes the asks its AI made since the
                // first, late: our game's own reaction (the stun, its chance time) runs now. Its AI decided those, so
                // no re-choice or restart of the old owner's move cuts them (row 169: King Dodongo in 'Down').
                bool from_hit = false;
                e.takeover_plan = TakeoverPlan::none;  // (design-boss-takeover-stuck-0153 P0: named below, for the line)
                e.given_play.clear();
                if (e.role == Role::copy && b.role == Role::owner && e.wanted && !OwnTime(e) && e.own_hit_last &&
                    steps_ - *e.own_hit_last <= kHitLateSteps) {
                    MakeLateSince(e, e.own_hit_first.value_or(*e.own_hit_last));
                    // design-boss-takeover-stuck-0153 P2: with no ask of its own to make late (a guarded or repelled
                    // hit) nothing of ours ends the old owner's move: a boss is then planned as in any take-over,
                    // below. As before for a plain enemy, for our finishing hit (its death: a new choice would break
                    // it) and in a stun (row 169: our own interrupt laid it down and asks only at the stun's end; the
                    // walk's list, which has every boss's own stun words: 'StunA', 'LightBallDamage', 'ChanceTime').
                    const bool finished = b.owner_dead || b.own_death || (b.life && *b.life <= 0) ||
                                          coop::protocol::anim::IsDeath(b.animation);
                    from_hit = !e.own_late.empty() || b.plain || finished ||
                               (CoopObjects::IsStunAnimation(b.animation) &&
                                !CoopObjects::IsOwnFall(b.name, b.animation));
                    const std::string after = b.name + ": made ours " + std::to_string(steps_ - *e.own_hit_last) +
                                              " steps after our own hit or stun on it: ";
                    if (from_hit) {
                        e.takeover_plan = TakeoverPlan::hit;
                        ++counts_.made_ours_late;
                        Note(after + std::to_string(e.own_late.size()) +
                             " of its own asks since made late, nothing chosen again (design-enemy-sync phase 6)");
                    } else {
                        Note(after + "it asked nothing since, planned as any take-over");
                    }
                }
                if (!from_hit && (b.role == Role::owner || e.role == Role::owner)) {
                    // (only a hit's are made as ours: Step's owner part; fix-enemy-late-move-busy-r2-0152: and one still
                    // waiting (LateHeld) when another game takes the enemy over is that game's to decide)
                    e.own_late.clear();
                }
                if (e.hit_window) {
                    // design-boss-copies-0152 P7: made ours in its own reaction to our hit: its own AI runs it, so it goes
                    // on; nothing of its old owner's is started over it.
                    const CoopHitWindow::Playing& playing = CoopHitWindow::ThePlaying();
                    if (!from_hit && e.role == Role::copy && b.role == Role::owner && e.wanted && !OwnTime(e) &&
                        playing.Has(e.actor) && steps_ - e.hit_window->asked <= CoopHitWindow::kAskedSteps) {
                        from_hit = true;
                        e.takeover_plan = TakeoverPlan::hit;
                        Note(b.name + ": made ours in its own reaction to our hit: it goes on, nothing chosen again (P7)");
                    }
                    CloseHit(e);
                }
                e.own_hit_first.reset();
                e.own_hit_last.reset();
                e.plain_runs.clear();  // (NoteVariation: the new owner's first plain move has its own line)
                e.resumed_at.reset();
                e.roll_rechoose = false;
                e.corner_again = false;
                e.close_after_stun = false;
                // Row 361 (3-player Phantom Ganon idle in his phase-2 Fly, no light ball): "its own AI asked that same
                // move" is its LAST ask in that slot as a copy (own_last_verb), not any ask ever learnt (own_asks
                // keeps every move it asked in any copy time, for its nodes). A copy's other asks are skipped and
                // answered as taken, so a brain whose last ask was another move (his 116 or 112 while the owner's Fly
                // was put in) waits for that move's end, which its body never runs: resumed there, he hovered on.
                const auto own_last =
                    e.put_action ? e.own_last_verb.find(e.put_action->slot) : e.own_last_verb.end();
                const bool own_ask_same =
                    own_last != e.own_last_verb.end() && own_last->second == e.put_action->verb;
                // Twinrova only (HoldsOwnStarts): its own AI's last ask as a copy in the put move's slot, a start held
                // now included (answered busy, its AI waits there), named another move.
                std::optional<std::int32_t> own_other_verb;
                if (e.put_action && HoldsOwnStarts(b.name)) {
                    const auto last = e.own_last_verb.find(e.put_action->slot);
                    if (e.start_hold && !e.start_hold->capped && e.start_hold->slot == e.put_action->slot &&
                        e.start_hold->verb != e.put_action->verb) {
                        own_other_verb = e.start_hold->verb;
                    } else if (last != e.own_last_verb.end() && last->second != e.put_action->verb) {
                        own_other_verb = last->second;
                    }
                }
                const bool own_ask_other = own_other_verb.has_value();
                const bool in_ride = RideStartsInOwnGame(b.name, b.animation);
                const bool in_roll = RollsOnToItsWall(b.name, b.animation);
                const bool roll_done = RollIsDone(b.name, b.animation, e.owner_animation);
                // (fix-kd-down-stall-0144; not Twinrova's own 'Fall')
                const bool in_stun = coop::protocol::anim::IsStun(CoopEnemyBase::Of(b.name), b.animation);
                const MadeOurs plan = PlanMadeOurs(turns_, b.attacking, actions_on_ && e.put_action.has_value(),
                                                   own_ask_same, e.own_node != 0, own_ask_other, in_ride, in_roll,
                                                   in_stun, roll_done);
                if (e.role == Role::copy && b.role == Role::owner && e.wanted && !OwnTime(e) && !from_hit &&
                    plan == MadeOurs::roll_on) {
                    // Row 361: its old owner left, loaded or was handed past mid-roll: the roll goes on here to the
                    // place it was heading for (carried, put in first), nothing chosen again or started over.
                    ++counts_.made_ours_mid_roll;
                    e.takeover_plan = TakeoverPlan::roll_on;
                    // Its brain is in the roll only if its own AI's last ask in that slot was the roll; else (another
                    // move, skipped and answered as taken, or none) it may wait for a move its body never ran (row
                    // 149's cause): it chooses again at the roll's end, from the wall.
                    const auto last = e.own_last_verb.find(e.put_action->slot);
                    e.roll_rechoose = last == e.own_last_verb.end() || last->second != e.put_action->verb;
                    Note(b.name + ": made ours mid-roll ('" + b.animation + "', verb " +
                         std::to_string(e.put_action->verb) +
                         "): its roll goes on to its old owner's target place, nothing chosen again (row 361)" +
                         (e.roll_rechoose ? "; its AI chooses again at the roll's end" : ""));
                } else if (e.role == Role::copy && b.role == Role::owner && e.wanted && !OwnTime(e) && !from_hit &&
                           !in_stun && LostFight(e, e.read_brain ? e.read_brain : e.wanted->brain_verb, b.animation)) {
                    // fix-pr-511-handover-r3-0152: its old owner's Link had left, so its brain waits for a new target. Ours
                    // is known already: going on, it waits for good. No play is given back: its fight starts its own.
                    e.rechoose = true;  // (Step: its fight verb)
                    fly_arm = IsTwinrovaSister(b.name);
                    ++counts_.made_ours_lost_fight;
                    e.takeover_plan = TakeoverPlan::rechoose;
                    Note(b.name + ": made ours in its wait for a target (brain " + std::to_string(kWaitBrainVerb) +
                         ", its old owner's Link was gone): its fight goes on with ours");
                } else if (e.role == Role::copy && b.role == Role::owner && e.wanted && !OwnTime(e) && !from_hit &&
                    plan == MadeOurs::resume && own_ask_other &&
                    !(turns_ && b.attacking.has_value() && !*b.attacking)) {
                    // Twinrova hand-over (NEXT49 A 9588): its own AI had left the owner's move: it goes on.
                    ++counts_.made_ours_own_other;
                    e.takeover_plan = TakeoverPlan::resume;
                    Note(b.name + ": made ours mid-move (verb " + std::to_string(e.put_action->verb) +
                         "), its own AI already in verb " + std::to_string(*own_other_verb) +
                         ": its AI goes on, nothing started over");
                    GiveBackPlay(e, b.name, b.actor);
                } else if (e.role == Role::copy && b.role == Role::owner && e.wanted && !OwnTime(e) && !from_hit &&
                           plan == MadeOurs::resume &&
                           PlainBrainElsewhere(e.plain, e.own_brain_want, e.wanted->brain_verb)) {
                    // fix-enemy-frozen-until-hit-0144: its own brain was in another phase than its body (its skipped
                    // wake): going on left it there for good. Its AI chooses again from its body (row 149's call).
                    e.rechoose = true;
                    ++counts_.made_ours_brain_elsewhere;
                    e.takeover_plan = TakeoverPlan::rechoose;
                    Note(b.name + ": made ours between moves (verb " + std::to_string(e.put_action->verb) +
                         "), its own brain asked phase " + std::to_string(*e.own_brain_want) + " as a copy (the owner's " +
                         std::to_string(e.wanted->brain_verb) + "): its AI chooses again, nothing goes on from a phase "
                         "its body never entered");
                } else if (e.role == Role::copy && b.role == Role::owner && e.wanted && !OwnTime(e) && !from_hit &&
                    plan == MadeOurs::resume) {
                    // Boss turns, condition (1): handed to us between moves. Its body runs the owner's move (not an
                    // attack) and its own brain asked that same move, in the owner's brain verb: it goes on from here.
                    Note(b.name + ": made ours between moves (verb " + std::to_string(e.put_action->verb) +
                         ", no attack): its own AI goes on, nothing started over (boss turns)");
                    fly_arm = IsTwinrovaSister(b.name);  // (R3: B:12909)
                    e.takeover_plan = TakeoverPlan::resume;
                    e.resumed_at = steps_;  // (row 149: its AI chooses again if the old owner's move state differs)
                    GiveBackPlay(e, b.name, b.actor);
                } else if (e.role == Role::copy && b.role == Role::owner && e.wanted && !OwnTime(e) && !from_hit) {
                    e.takeover_plan = in_stun ? TakeoverPlan::stun : TakeoverPlan::rechoose;  // (or restart, below)
                    if (roll_done) {
                        // fix-king-dodongo-roll-hits-0152: its next corner is chosen already (carried, put in first).
                        e.rechoose = true;
                        e.corner_again = true;
                        ++counts_.made_ours_roll_done;
                        Note(b.name + ": made ours after its roll ('" + b.animation + "', its old owner's '" +
                             e.owner_animation + "'): the next corner is its old owner's choice, so its AI chooses "
                             "again from there, no second corner");
                    } else if (in_stun) {
                        // fix-kd-down-stall-0144: its old owner's stun (its chance time) ran in that game's AI only.
                        e.rechoose = true;
                        ++counts_.made_ours_mid_stun;
                        Note(b.name + ": made ours in its old owner's stun ('" + b.animation +
                             "'): our AI never ran that stun, so it chooses again (no chance time here to end it)");
                    } else if (plan == MadeOurs::restart_move && IsTwinrovaSister(b.name)) {
                        // rca-twinrova-first-takeover-0144 fix 1: a sister's attack is her old owner's manager's
                        // order, which ours never gave: started over, it was cut the next frame and left her in
                        // 'BeamAttack_Charge_Loop' (0 beams of 5 tries). She chooses again (the lock clear below).
                        // fix-twinrova-hostquit-koume-hangs-0144 F1: her copied attack is ended the game's way first
                        // (her after-attack verb), so her re-choice's Fly starts from it (ArmAfterAttack).
                        e.rechoose = true;
                        copied_arm = true;
                        after_attack_arm = true;
                        after_attack_beam = e.put_action->verb;
                        Note(b.name + ": made ours mid-attack (verb " + std::to_string(e.put_action->verb) +
                             "): her attack was her old manager's order, its after-attack verb " +
                             std::to_string(kSisterAfterAttackVerb) + " goes in first, then its AI chooses again");
                    } else if (plan == MadeOurs::restart_move && !e.own_wake) {
                        // (a skipped wake is made instead, as in EndSession: fix-scrub-brother-stays-down-0152)
                        // Row 178: made ours in the middle of the owner's move (Phantom Ganon handed over mid
                        // RushAttack when his owner went down): that move starts over as ours (SetRestart).
                        SetRestart(e);
                        e.takeover_plan = TakeoverPlan::restart;
                        Note(b.name + ": made ours mid-move: its move (slot " + std::to_string(e.put_action->slot) +
                             " verb " + std::to_string(e.put_action->verb) + ") starts over as ours (row 178)");
                    } else if (in_ride && turns_ && e.put_action && b.attacking.has_value() && !*b.attacking) {
                        // Row 287: his ride's Disappear ran in the old owner's game only: started here by his AI.
                        e.rechoose = true;
                        Note(b.name + ": made ours in his painting ride ('" + b.animation +
                             "'): its AI chooses again, so the ride starts in our game (row 287)");
                    } else if (turns_ && e.put_action && b.attacking.has_value() && !*b.attacking) {
                        // Row 325: mid-move, but no attack: its own cycle goes on from its body, nothing started over.
                        // (Not watched as a copied move: its body runs a move of its own cycle, no attack's to end;
                        // review-0144-jo: arming it re-chose any boss after 3 s of one walk/wait and put a sister's
                        // after-attack verb in with no attack.)
                        e.rechoose = true;
                        fly_arm = IsTwinrovaSister(b.name);  // (R3: A:12585, sisters only; no verb 40 unless she flies)
                        Note(b.name + ": made ours mid-move (verb " + std::to_string(e.put_action->verb) +
                             ", no attack): its AI chooses again from its body, nothing started over (row 325)");
                    } else {
                        e.rechoose = true;
                        Note(b.name + ": its AI did not run its body as a copy: it chooses again");
                    }
                }
                e.event_plan = false;
                if (e.role == Role::copy && b.role == Role::owner && e.wanted && e.event_held) {
                    // rca-twinrova-first-takeover-0144 fix 2: in our event its own AI ran it all along (OwnTime):
                    // no plan and no lock clear. Logged, so a hand-over inside our intro is seen as one.
                    Note(b.name +
                         ": made ours inside our own event: our game's AI already runs it, nothing to take over");
                }
                // fix-boss-takeover-edges-0145 (2): inside our event or its after-time every plan above was held
                // (OwnTime). A short event (a revive) mid-fight is planned once it is over (PlanAfterEvent).
                if (e.role == Role::copy && b.role == Role::owner && e.wanted && !e.mirror && !e.dying &&
                    (e.event_held || steps_ < e.event_until)) {
                    e.event_plan = true;
                    e.takeover_plan = TakeoverPlan::event;
                    if (!e.event_held) {
                        Note(b.name + ": made ours right after our own event: its own AI still runs it, nothing "
                                      "taken over now (planned when that time is over, if the event was short)");
                    }
                }
                if (e.role == Role::copy && b.role == Role::owner && !OwnTime(e)) {
                    QueueLockClear(e, b.name, b.actor);  // (a sister's; build-twinrova-sisters-idle-0144 P1)
                    if (e.wanted) {
                        ArmRideSettle(e, b.name);  // (Morpha's: every plan, a hit's too)
                    }
                    if (GuardCloses(b.name, b.animation) && !e.dying &&
                        !GuardKeptByMove(b.name, e.takeover_plan == TakeoverPlan::resume)) {
                        // (fix-king-dodongo-roll-hits-0152) Made ours by our own hit in his stun (row 169): our own
                        // interrupt runs its chance time on, so he stays open for it and is closed when it is over.
                        if (from_hit && GuardStunned(b.name, b.animation)) {
                            e.close_after_stun = true;
                        } else {
                            board_puts_.push_back({b.actor, true, false});
                        }
                    }
                }
                EndStartHold(e, "role changed");
                e.refused_plays.clear();
                if (b.role == Role::copy) {
                    e.shown_plays.clear();  // (kept as ours: an ask read after this still asks it)
                }
                e.own_last_verb.clear();
                e.own_brain_want.reset();  // (fix-enemy-frozen-until-hit-0144: judged once, at this take-over)
                e.wake_due = std::exchange(e.own_wake, false) && b.role == Role::owner && e.rechoose;
                if (e.wake_due) {
                    Note(b.name + ": made ours after its own brain found our Link as a copy (its wake was skipped): "
                         "that wake is made now");
                }
                e.hold_since = steps_;
                e.hold_asks = 0;
                e.hold_rechoices = 0;
                e.stall_rechoices = 0;  // (another game's turn since: judged anew)
                // build-sync-enemies-0144 P1: a plain enemy is watched for a stall for a while after it became ours.
                // fix-darklink-takeover-restart-0152: not a mirror boss: only its life judge moved, its own AI ran its
                // body all along, so there is no old owner's move to be stuck in (it waits on a Link who stands still).
                e.made_ours_at = b.role == Role::owner && e.role == Role::copy && !e.mirror ? steps_ : 0;
                if (e.made_ours_at != 0) {
                    // design-boss-takeover-stuck-0153 P0: the hand-over as the 'take-over stuck' line says it.
                    e.takeover_late = from_hit ? e.own_late.size() : 0;
                    e.takeover_animation = b.animation;
                    e.takeover_brain_own = e.own_brain_last;
                    e.takeover_brain_owner =
                        e.wanted ? std::optional<std::int32_t>(e.wanted->brain_verb) : std::nullopt;
                }
                if (b.role == Role::owner) {
                    e.own_brain_last.reset();  // (an ask as a copy only)
                }
                e.still_since = 0;  // (design-boss-owner-model-0144 P1c: its take-over watch starts anew)
                e.takeover_rechoices = 0;
                e.home_until = 0;
                e.home_idle_since = 0;
                e.home_wait = false;
                e.fight_check_until = 0;
                e.takeover_alive = false;
                e.takeover_left = false;
                e.copied_move.clear();
                e.copied_since = 0;
                e.after_attack_at = 0;  // (fix-twinrova-hostquit-koume-hangs-0144: judged anew per take-over)
                e.takeover_start_plays = 0;
                if (copied_arm) {
                    // build-twinrova-midbeam-0144: the copied move she holds is watched by frames (CopiedMoveWatch).
                    e.copied_move = b.animation;
                    e.copied_since = steps_;
                }
                if (after_attack_arm) {
                    ArmAfterAttack(e, b.animation, after_attack_beam);
                }
                // fix-twinrova-hostquit-koume-hangs-0144 follow-up (fix-twinrova-takeover-wait-idle-0144 R3): a sister
                // made ours in a move of her cycle is watched as a copied move only once her own AI asks her Fly
                // (kSisterFlyVerb) while her body stays in the animation she was made ours in (FlyWaitAsk).
                e.fly_wait_anim.clear();
                e.fly_wait_asked = false;
                e.copied_fly = false;
                if (fly_arm && b.role == Role::owner && !copied_arm && !IsSisterFlyMoveAnimation(b.animation)) {
                    e.fly_wait_anim = b.animation;
                    e.copied_fly = true;
                    e.copied_move = b.animation;
                    e.copied_since = steps_;
                }
                // (own asks kept across a role change: all learnt as a copy, the owner learns none; a brain
                // change puts them away under its verb, as an owner too (SwitchOwnAsks). NEXT29 and NEXT36b: a copy that had them forgotten put
                // its attacks in through another move's node, no bullet.)
                if (b.role == Role::copy) {
                    // Twinrova hand-over: the chain we held, so the new owner's changes after it are made in
                    // order (Receive), not collapsed into a resync of its last move.
                    if (e.role == Role::owner) {
                        e.handover = e.have_mine ? std::optional<BossBsa>(e.mine) : std::nullopt;
                    } else {
                        e.handover = e.wanted;
                    }
                    if (e.role == Role::owner && steps_ < e.return_until) {
                        // fix-shield-nut-r3-0152: another player took it back: our answer to our Link's returned shot
                        // is over. Its new owner's moves show at once, not our own AI's until kHitLateSteps.
                        if (e.own_until == e.return_until) {
                            e.own_until = steps_;
                        }
                        e.return_until = steps_;
                    }
                    e.restart_action.reset();
                    EndKnock(e);  // (made ours again later, its move starting over must not read as this knock-down)
                    // (put_action stays: our copy's body still runs that move; a new owner whose state names
                    // the same one, its old owner's, is not asked it again)
                    e.rechoose = false;
                } else {
                    e.lod_ran = false;  // (ours: its own AI asks the next move)
                    e.put_action.reset();
                    e.put_variant.reset();
                    e.own_action_ran = false;
                    e.put_taken = false;  // B3 (3.3)
                }
                // Ours from here: we go on from the old owner's last state
                // and seq (changes still queued here are dropped; Step takes
                // the brain verb from our game's own BSA at once, so we never
                // send a phase our boss is not in). A copy: wait for the
                // owner's state.
                e.have_mine = e.have_mine || e.wanted.has_value();
                e.mine_variants.clear();
                e.mine_action_variant.reset();
                if (e.wanted) {
                    e.mine = *e.wanted;
                    if (b.role == Role::owner) {
                        seq_high_ = std::max(seq_high_, e.mine.seq);  // row 524 (3.3): the old owner's seq goes on
                    }
                    if (b.role == Role::owner && e.wanted_variants) {
                        // Row 222 part 2: the old owner's variations go on with its seqs (a copy's next resync).
                        e.mine_variants = e.wanted_variants->recent;
                        if (const BossVariant* x = ActionVariantEntry(*e.wanted, e.wanted_variants)) {
                            e.mine_action_variant = *x;
                        }
                    }
                }
                e.wanted.reset();
                e.wanted_variants.reset();
                if (b.role == Role::owner || !e.handover) {
                    // (a copy keeps the old owner's changes still queued: the new owner's state joins them, or
                    // its resync drops them)
                    e.due.clear();
                    e.asking = Entry::Asking::none;
                    e.handover.reset();
                }
                e.queued_seq = 0;
                e.drift = 0;
                e.drift_fixes = 0;
                e.mine_slot_asks.clear();  // B3 (3.2): mine is the old owner's state: our first ask is a change
                e.heal_tries = 0;      // B3 (3.3)
            }
        } else {
            e.actor = b.actor;
            e.seen_since = steps_;
            if (b.role == Role::owner && seq_high_ > 0) {
                // Row 524 (design-fix-523 3.3): an entry of ours made again (an actor off our list for a Publish:
                // a Guay flock re-formed, a pooled actor) goes on above every seq we have sent: a copy that kept its
                // entry holds an older seq of ours and takes this state (a resync), not drops it as an old one.
                e.mine.seq = ++seq_high_;
            }
            Note(b.name + ": native boss sync on (BSA " + Hex(b.bsa) + ", " +
                 (b.role == Role::owner ? "ours" : "a copy") + ")");
            if (const auto early = early_.find(b.bsa); early != early_.end()) {
                // B3 (3.4): its AI's asks before this entry: a copy learns their nodes now (the owner's first move
                // then goes in at once); ours needs none. Only within kEarlySteps of its newest (Step ages them out).
                // design-150-darklink-mirror-0141: a mirror copy's own AI keeps its own asks (nothing put in).
                if (b.role == Role::copy && !mirror && steps_ - early->second.step <= kEarlySteps) {
                    for (const EarlyAsk& x : early->second.asks) {
                        if (x.brain) {
                            SwitchOwnAsks(e, *x.brain);
                        }
                        LearnOwnAsk(e, x.request, x.plug_name);
                        ++counts_.early_asks_learnt;
                    }
                }
                early_.erase(early);
            }
            // design-enemy-sync phase 6: no own start for a new mid-boss copy any more (issue 62, #238: it ran its
            // own AI for kStartSteps and up to 10 s while its 'Appear' played, then the owner's state snapped in).
            // It is held from the owner's first state (phase 2), the owner's start put in as any move.
        }
        if (e.role != b.role || e.owner != b.owner) {
            e.show = Entry::Show::off;  // fix-phantom-guest-invisible-0152: another owner's copy: shown again
            e.stun_on.reset();
            e.shown = false;
            e.show_fails = 0;
        }
        e.role = b.role;
        e.name = b.name;
        e.owner = b.owner;
        e.life_component = b.plain ? 0 : b.life_component;
        e.plain = b.plain;
        e.mirror = mirror;
        // build-rush-end-p1-0144 (design-rush-no-end-0144 P1): a copy whose death is on is let out of the unfit hold
        // (CopiesGatedIdle): a downed partner's Dark Link played no death, so his stage never asked its end.
        e.death_on = b.owner_dead || b.own_death || (b.life && *b.life <= 0) || Dying(b.name);
        if (e.death_on && e.unfit.Gated() && !e.death_free_said) {
            e.death_free_said = true;
            Note(b.name + ": its death is on: not held (dark link mirror: his own death plays)");
        }
        if (mirror && b.role == Role::copy && !e.mirror_said) {
            e.mirror_said = true;
            Note(b.name + ": a copy mirrors its own Link (mirror per game)");
        }
        // design-150-darklink-mirror-0141 phase 2: our unfit Link's own Dark Link (the body only: its parts follow it).
        if (mirror && b.role == Role::copy && CoopEnemyBase::Of(b.name) == CoopBossMirror::kBoss) {
            for (std::string& line : e.unfit.Step(our_unfit_, b.attacking, unfit_gate_)) {
                Note(std::move(line));
            }
        } else if (e.unfit.Gated()) {
            for (std::string& line : e.unfit.Step("", std::nullopt, unfit_gate_)) {
                Note(std::move(line));  // (made ours, or the mirror off: never left held)
            }
        }
        if (b.attacking == true) {
            e.attacked_at = steps_;
        }
        if (b.plain) {
            // A plain enemy's death is its own game's from its first frame: no boss glue names it.
            if (b.own_death && !e.dying && b.role == Role::copy) {
                if (e.wanted && !e.event_held && !OwnWindow(e)) {
                    MakeLate(e);  // its death's first changes, skipped a moment ago
                }
                ++counts_.plain_deaths;
            }
            e.dying = b.own_death;
            // build-sync-enemies-0144 P1: a plain enemy just made ours whose body holds one fight move with no hit
            // and its AI asking it again is stuck in a move its own AI never chose (it ran as a copy): its AI chooses
            // again, once, within kPlainWatchSteps of the hand-over. Out of that window, as before (never judged).
            if (b.role == Role::owner && e.made_ours_at != 0 && steps_ - e.made_ours_at <= kPlainWatchSteps &&
                !e.dying) {
                Hold(e, b, member_waits(b), kPlainStallSteps, kMaxPlainStallRechoices);
            }
        } else {
            // Probe 3 run 20261123-092928: Twinrova's sisters died here (life 0, their owner's death) mid-fight, no
            // outro: their copies' own death flow (which starts the fusion event in the game that runs it) was
            // skipped as any copy change, so neither game fused. A dead body runs its own death, as a plain enemy.
            const bool was_dying = e.dying;
            e.body_dead = b.own_death;
            e.dying = Dying(b.name) || e.body_dead;
            if (e.dying && b.role == Role::copy) {
                if (Dying(b.name)) {
                    AddDyingLife(b.life_component);  // (the outro's: its next step ends it. A dead body's Life is
                                                     // free already, its owner's death released it: one that comes
                                                     // back, a Bongo Bongo hand, a Stalfos, is held again)
                }
                if (!was_dying && e.body_dead) {
                    if (e.wanted && !e.event_held && !OwnWindow(e)) {
                        MakeLate(e);  // its death's first changes, skipped a moment ago
                    }
                    ++counts_.body_deaths;
                    Note(b.name + ": dead here (its life 0 or its owner's death): the copy runs all its own from now on");
                }
            } else if (was_dying && !e.dying && b.role == Role::copy) {
                // (a part back from life 0: its death's end)
                e.own_until = std::max(e.own_until, steps_ + kAfterEventSteps);
            }
            if (!e.fly_wait_anim.empty() &&
                (b.role != Role::owner || b.animation != e.fly_wait_anim || e.dying || e.death_on)) {
                e.fly_wait_anim.clear();  // (R3: she left the animation she was made ours in, or her death)
            }
            if (b.role == Role::owner) {
                AfterAttackWatch(e, b);  // fix-twinrova-hostquit-koume-hangs-0144 F1 (before the watch: its put ended)
                Hold(e, b, member_waits(b));
                if (e.made_ours_at != 0 && !e.takeover_left && !b.animation.empty()) {
                    if (e.takeover_animation.empty()) {
                        e.takeover_animation = b.animation;  // (not read at the hand-over: the first one read)
                    }
                    // design-boss-takeover-stuck-0153 P3: what it holds from here on it entered as ours (StillWatch).
                    e.takeover_left = b.animation != e.takeover_animation;
                }
                // (fix-twinrova-takeover-wait-idle-0144 R3: a sister whose AI flies while her body holds the animation she
                // was made ours in is judged by CopiedMoveWatch, whose re-choice puts her after-attack verb in first.)
                // (fix-darklink-takeover-restart-0152: a mirror boss is never judged still: its own Link's fight.)
                if (takeover_watch_ && !e.mirror && !e.rechoose && e.home_until == 0 && !(e.copied_fly && e.fly_wait_asked && !e.copied_move.empty())) {
                    StillWatch(e, b, member_waits(b), standby[static_cast<std::size_t>(&b - bosses.data())]);  // design-boss-owner-model-0144 P1c
                }
                if (takeover_watch_ && !e.mirror) {
                    CopiedMoveWatch(e, b);  // build-twinrova-midbeam-0144 (also while `rechoose`: it waits there)
                }
            }
            if (e.dying) {
                e.restart_action.reset();
            }
            Fall(e, b);
        }
        if (e.event_plan && (b.role != Role::owner || e.dying || e.mirror)) {
            e.event_plan = false;  // (a copy again, its death, a mirror: nothing of ours to plan)
        } else if (e.event_plan && !event_ && !OwnTime(e) && steps_ >= event_ended_ + kAfterEventSteps) {
            e.event_plan = false;
            PlanAfterEvent(e, b);  // fix-boss-takeover-edges-0145 (2)
        }
        ThroneWatch(e, b);  // design-boss-softlocks-0144 P3
        if (e.close_after_stun && (b.role != Role::owner || e.dying)) {
            e.close_after_stun = false;
        } else if (e.close_after_stun && !b.animation.empty() && !GuardStunned(b.name, b.animation)) {
            e.close_after_stun = false;
            if (GuardCloses(b.name, b.animation)) {
                board_puts_.push_back({b.actor, true, false});
            }
        }
        if (e.corner_again && (b.role != Role::owner || e.dying)) {
            e.corner_again = false;
        } else if (e.corner_again &&
                   (!RollsOnToItsWall(b.name, b.animation) || b.animation == "Rolling_Start")) {
            // fix-king-dodongo-roll-hits-0152: his next move plays, so our old roll module has ended (its leg's Leave ran).
            e.corner_again = false;
            board_puts_.push_back({b.actor, false, true});
        }
        if (e.roll_rechoose && (b.role != Role::owner || e.dying || e.plain)) {
            e.roll_rechoose = false;  // (a copy again, or its death: nothing of ours to choose)
        } else if (e.roll_rechoose && !RollsOnToItsWall(b.name, b.animation)) {
            // Row 361: the roll carried on as ours is over (at its wall): its AI chooses from there.
            e.roll_rechoose = false;
            e.rechoose = true;
            ++counts_.mid_roll_rechosen;
            Note(b.name + ": its roll as ours is over ('" + b.animation +
                 "'): its AI chooses again from there (row 361)");
        }
        if (b.role == Role::owner && b.attacking == true && e.seen_attacking != true && IsTwinrovaSister(b.name)) {
            ++sister_attacks_;  // build-twinrova-idle-2-0144 B: a sister of ours starts an attack (TakeSisterAttackStarts)
        }
        // fix-twinrova-watch-cuts-beam-0144: an attack our game's own AI starts after the take-over is no copied move:
        // the take-over watch judges only the state it was taken over in, so it ends here (a still beam with no hit
        // is a healthy beam: ip18 B:14241 cut Kotake's 'BeamAttack_Loop' 277 frames into a native 296-325 frame beam).
        if (b.role == Role::owner && b.attacking == true && e.seen_attacking != true && steps_ > e.made_ours_at &&
            TakeoverWatched(e) && takeover_watch_ && !b.plain) {
            e.takeover_alive = true;
            e.still_since = 0;  // (judged anew by the idle watch only)
            Note(b.name + ": its own AI started an attack as ours " + std::to_string((steps_ - e.made_ours_at) / 60) +
                 " s after it was made ours ('" + b.animation + "'): alive, the take-over watch ends");
        }
        e.seen_animation = b.animation;  // (boss-3p G1: EndSession's made-ours plan)
        e.owner_animation = b.role == Role::copy ? b.owner_animation : std::string{};
        e.seen_attacking = b.attacking;
        e.seen_position = b.position;
        e.awake = b.role != Role::copy || b.awake;  // build-enemy-copy-asleep-0145 (an owner's: never consulted)
        e.actor_state = b.actor_state;
        e.apart = b.apart;
        e.sleep = b.sleep;
        e.released = false;
        next.emplace(b.bsa, std::move(e));
    }
    // boss-3p G1: a copy left at the session's end keeps its entry (out of every walk now) until its call is made.
    for (auto& [bsa, e] : by_bsa_) {
        if (e.released && next.find(bsa) == next.end()) {
            next.emplace(bsa, std::move(e));
        }
    }
    by_bsa_ = std::move(next);
    KeepPlaying();

    // The copies' Life components for HeldLifeStep: held while the owner's
    // lives, released (let die) once it said it died. A slot already holding
    // the same component keeps its released bit's first sighting (said once).
    std::array<std::uint64_t, kMaxHeld> want{};
    std::size_t n = 0;
    for (const Boss& b : bosses) {
        if (b.plain || b.role != Role::copy || b.life_component == 0 || (b.life_component & kReleased) != 0 ||
            n == kMaxHeld) {
            continue;  // (a plain enemy's Life is never held: the Sync shares its kills)
        }
        want[n++] = b.life_component | (b.owner_dead || Dying(b.name) ? kReleased : 0);
    }
    for (std::size_t i = 0; i < kMaxHeld; ++i) {
        const std::uint64_t was = held_life_[i].load(std::memory_order_relaxed);
        if (want[i] != was) {
            if ((want[i] & kReleased) != 0 && (was & ~kReleased) == (want[i] & ~kReleased) && (was & kReleased) == 0) {
                for (const Boss& b : bosses) {
                    if (b.life_component == (want[i] & ~kReleased)) {
                        Note(b.name + (b.owner_dead ? ": its owner's died" : ": its death has begun") +
                             ": the copy's own Life step lets it die now");
                        if (b.owner_dead && mirror_ && CoopBossMirror::MirrorsOwnLink(b.name)) {
                            Note("dark link mirror: the owner's death taken (released life)");
                        }
                    }
                }
            }
            held_life_[i].store(want[i], std::memory_order_release);
        }
    }
}

// design-boss-owner-model-0144 P1c (rule 2): our boss held still in one animation in one place with no hit chooses
// again from its root brain verb (Entry::rechoose, Step). Row 149's stall check (Hold) needs 25 s, its AI asking and
// an attack or reaction; a body stuck in a move its own AI never chose (King Dodongo walking into a wall after a
// take-over), or an AI that lost its target in a wait (Ganondorf in 'Wait' for minutes with nobody hit, bubba000
// 12-15: only a ground pound under him woke it), shows as one animation that goes nowhere. Within kTakeoverWatchSteps
// of a take-over: kTakeoverStillSteps so in the move it was handed over in (kTakeoverEnteredSteps in one it entered
// as ours, begun in that time), at most kMaxTakeoverRechoices per take-over ('take-over stuck: restarted');
// else kIdleStillSteps, at most kMaxIdleRechoices per still stretch ('idle: restarted').
// fix-boss-gohma-intro-0151: never a pre-battle wait (anim::IsPreBattle: Gohma's Pre_Battle_Ceiling_*). It is a move
// her own AI chose (her root's PreBattle start), held until a Link finds her (row 303); a re-choice there took her out
// of it with no intro (rc-0151-2, the owner's game: 'take-over stuck: restarted ('Pre_Battle_Ceiling_Wait' ...)'
// twice, then she walked into a wall).
// build-twinrova-midbeam-0144: a sister made ours mid-attack holds the copied move (her AI flies under it, lock back on):
// CopiedMoveWatch counts frames in it with no attack of hers, place not read; kTakeoverStillSteps -> lock clear + re-choice.
// design-boss-softlocks-0144 P3: the second Iron Knuckle of a throne pair stays seated. Its own Sit stands it up from
// the partner ACTOR it took into memory at its start (Enemy_IronKnuckle.action.Sit: QueryActorGetReferenceLinkDstActor,
// OneShotSetMemoryActor); a Sit started again after the partner's body is gone (each owner change starts Sit anew in
// the new owner's game, a pause, a join) finds none and waits for good, in every game (bubba000 12-15, pisces 138347:
// one steady owner, still seated). Ours, seated kThroneSitSteps with the partner dead and our Link near (the Sync's),
// gets the brain verb its own brain sets when Sit ends; the wrap keeps our caller's call: every copy follows.
// Solo never gets here (no session: no entries). Each Sit after the death says once whether its partner's actor is
// found and its life (the line that proves the cause).
void Table::ThroneWatch(Entry& e, const Boss& b) {
    if (!ThroneSits(b.animation)) {
        e.sit_since.reset();
        e.sit_said = false;
        e.stand_due = false;
        return;
    }
    if (!e.sit_since) {
        e.sit_since = steps_;
    }
    if (b.role != Role::owner || !b.throne_partner_dead || e.dying || e.event_held) {
        e.stand_due = false;
        return;
    }
    if (!e.sit_said) {
        e.sit_said = true;
        Note(b.name + ": sits after its partner's death: partner actor found " + (b.throne_partner_found ? "1" : "0") +
             ", its life " + (b.throne_partner_life ? std::to_string(*b.throne_partner_life) : std::string("?")));
    }
    if (e.stand_due || steps_ - *e.sit_since < kThroneSitSteps || e.stand_tries >= kMaxThroneStands ||
        (e.stand_at && steps_ - *e.stand_at < kThroneStandEverySteps)) {
        return;
    }
    e.stand_due = true;
    e.stand_at = steps_;
    ++e.stand_tries;
    ++counts_.throne_stood;
    Note(b.name + ": its partner is dead and it still sits: stood up (brain verb " + std::to_string(kThroneStandVerb) +
         ", " + std::to_string(e.stand_tries) + " of " + std::to_string(kMaxThroneStands) + ")");
}

std::string Table::TakeoverProof(const Entry& e, const Boss& b, std::uint64_t held_since) const {
    const auto verb = [](const std::optional<std::int32_t>& v) { return v ? std::to_string(*v) : std::string("?"); };
    const std::uint64_t after = held_since > e.made_ours_at ? held_since - e.made_ours_at : 0;
    return std::string("; plan ") + TakeoverPlanName(e.takeover_plan) + ", " + std::to_string(e.takeover_late) +
           " late, handed in " +
           (e.takeover_animation == b.animation ? std::string("same") : "'" + e.takeover_animation + "'") +
           ", held from " + std::to_string(after / 60) + " s, brain " + verb(e.takeover_brain_own) + " owner " +
           verb(e.takeover_brain_owner) + ", attacking " + (b.attacking ? (*b.attacking ? "1" : "0") : "?");
}

bool Table::TakeoverWatched(const Entry& e) const {
    // fix-twinrova-watch-cuts-beam-0144: an attack of its own AI since the take-over ends it.
    if (e.made_ours_at == 0 || e.takeover_alive) {
        return false;
    }
    if (steps_ - e.made_ours_at <= kTakeoverWatchSteps) {
        return true;
    }
    // design-boss-takeover-stuck-0153 P3: a hold entered as ours inside the watch is judged to its own end.
    // fix-phantom-ride-handover-0152: so is Phantom Ganon's wait for a painting.
    return (e.takeover_left || WaitsForPainting(e.name, e.still_animation) ||
            RidesByMove(e.name, e.read_brain, e.phantom_verb)) && e.takeover_rechoices < kMaxTakeoverRechoices && e.still_since != 0 &&
           e.still_since - e.made_ours_at <= kTakeoverWatchSteps;
}

bool Table::LostFight(const Entry& e, std::optional<std::int32_t> brain, std::string_view animation) {
    return !e.plain && !e.dying && !e.event_held && e.fought && brain &&
           WaitsForTarget(e.name, *brain) && !coop::protocol::anim::IsPreBattle(animation);
}

void Table::StillWatch(Entry& e, const Boss& b, bool member_waits, bool standby) {
    const auto moved = [&] {
        float d2 = 0.0f;
        for (std::size_t i = 0; i < 3; ++i) {
            const float d = (*b.position)[i] - (*e.still_at)[i];
            d2 += d * d;
        }
        return d2 > kTakeoverStillM * kTakeoverStillM;
    };
    const bool same = e.still_at && b.position && b.animation == e.still_animation && b.life == e.still_life && !moved();
    if (!same) {
        e.still_since = 0;  // (a new stretch: the one before keeps no watch open, TakeoverWatched)
    }
    const bool takeover = TakeoverWatched(e);
    // design-boss-takeover-stuck-0153 P3: short only for the hold it was handed over in; a state its AI entered as
    // ours (a knock-down, a wait for its partner) may be meant to last.
    const std::uint64_t limit =
        WaitsForPainting(b.name, b.animation) || RidesByMove(b.name, e.read_brain, e.phantom_verb)
            ? kRideStillSteps
            : !takeover ? kIdleStillSteps : e.takeover_left || standby ? kTakeoverEnteredSteps : kTakeoverStillSteps;
    // fix-flare-lizalfos-takeover-wait-0152: a mid-boss that waits for the first player it finds (a Flare Dancer handed
    // over before anyone came near: 'Wait', brain 1) is not stuck. One that has found a player: OldTargetWatch.
    const bool unfound = IsMidBoss(b.name) && !e.fought && !e.hit && e.read_brain && IsWaitBrain(*e.read_brain);
    const bool judged = b.position && !e.event_held && !e.dying && !(NotBegun(b.name) && !e.hit) && !unfound &&
                        StallJudged(b.animation, b.life) &&
                        !coop::protocol::anim::IsStun(CoopEnemyBase::Of(b.name), b.animation) &&
                        !coop::protocol::anim::IsPreBattle(b.animation) && !member_waits && (takeover || b.own_attack.value_or(false) || IdleWaitJudged(b.name)) &&
                        (takeover ? e.takeover_rechoices < kMaxTakeoverRechoices : e.idle_rechoices < kMaxIdleRechoices);
    if (!same) {
        e.idle_rechoices = 0;  // (it moved, changed its move or was hit: a new stretch)
    }
    if (!judged || e.still_since == 0 || !same) {
        e.still_since = judged ? steps_ : 0;
        e.still_animation = b.animation;
        e.still_at = b.position;
        e.still_life = b.life;
        return;
    }
    if (steps_ - e.still_since < limit) {
        return;
    }
    const std::uint64_t held_since = std::exchange(e.still_since, steps_);
    e.fought = true;  // (fix-pr-511-handover-r3-0152: judged means begun, NotBegun above; its wait is not set again)
    if (takeover && !e.takeover_left && !e.given_play.empty() && e.given_play != b.animation &&
        !LostFight(e, e.read_brain, b.animation)) {
        // fix-pr-511-handover-r2-0152: its AI waits on the last play it asked as a copy, and the body, as ours, never
        // showed it. A re-choice sets the brain verb it is in again: its action goes on in the same step and plays nothing
        // (Volvagia, 3 s and 6 s). So that play first, once; the re-choice is next.
        ++e.takeover_rechoices;
        ++counts_.takeover_stuck;
        Note(b.name + ": take-over stuck: its own play '" + e.given_play + "' is not on its body ('" + b.animation + "' " +
             std::to_string(limit) + " frames in one place with no hit, " +
             std::to_string((steps_ - e.made_ours_at) / 60) + " s after it was made ours" +
             TakeoverProof(e, b, held_since) + "): played again (" + std::to_string(e.takeover_rechoices) + " of " +
             std::to_string(kMaxTakeoverRechoices) + ")");
        start_plays_.push_back({b.actor, std::exchange(e.given_play, {}), 0, b.animation});
        return;
    }
    e.rechoose = true;
    if (takeover) {
        ++e.takeover_rechoices;
        ++counts_.takeover_stuck;
        Note(b.name + ": take-over stuck: restarted ('" + b.animation + "' " + std::to_string(limit) +
             " frames in one place with no hit, " + std::to_string((steps_ - e.made_ours_at) / 60) +
             " s after it was made ours" + TakeoverProof(e, b, held_since) + "): its AI chooses again from its root (" +
             std::to_string(e.takeover_rechoices) + " of " + std::to_string(kMaxTakeoverRechoices) + ")");
        return;
    }
    ++e.idle_rechoices;
    ++counts_.idle_stuck;
    Note(b.name + ": idle: restarted ('" + b.animation + "' " + std::to_string(limit / 60) +
         " s in one place with no hit: its AI lost its fight): its AI chooses again from its root (" +
         std::to_string(e.idle_rechoices) + " of " + std::to_string(kMaxIdleRechoices) + ")");
}

// build-twinrova-midbeam-0144 (ip20 A:408-1163: Koume made ours mid-beam held 'BeamAttack_Loop' 46 s, her AI asking
// verb 4, Fly, under it, her lock flag back at 1; StillWatch needs a still body): kTakeoverStillSteps frames in the
// animation she was made ours in, with no attack of hers on, queue her lock clear and her AI chooses again; at most
// kMaxTakeoverRechoices per take-over (shared with StillWatch), then the sisters' 45-s net. Over for this take-over when
// her animation changes, an attack of hers starts as ours (her own beam: never cut), her death or the merge; waits
// (counted anew) in an event, a stun, a pending re-choice or its lock wait.
void Table::CopiedMoveWatch(Entry& e, const Boss& b) {
    if (e.copied_move.empty()) {
        return;
    }
    if (b.animation != e.copied_move || e.dying || e.death_on) {
        e.copied_move.clear();  // (she left the copied move, or her death or the merge)
        return;
    }
    if (e.copied_fly && !e.fly_wait_asked) {
        e.copied_since = steps_;  // (R3: counted from her own AI's Fly ask only: a still move of hers is no hang)
        return;
    }
    if (b.attacking == true && e.seen_attacking != true && steps_ > e.made_ours_at) {
        e.copied_move.clear();  // (an attack of hers starts as ours: her own, never cut)
        return;
    }
    if (e.event_held || coop::protocol::anim::IsStun(CoopEnemyBase::Of(b.name), b.animation) || e.rechoose ||
        steps_ < e.unlock_until || b.attacking == true) {
        e.copied_since = steps_;
        return;
    }
    if (steps_ - e.copied_since < kTakeoverStillSteps) {
        return;
    }
    const bool sister = IsTwinrovaSister(b.name);
    if (e.takeover_rechoices >= kMaxTakeoverRechoices) {
        // fix-twinrova-hostquit-koume-hangs-0144 F2: no silent end. A sister still in the copied move after every
        // re-choice: her Fly move's own start command is played once (the objects' wake path, the game's play call,
        // skip-if-same 0), and one more round is armed (kMaxTakeoverStartPlays per take-over).
        if (!sister || e.takeover_start_plays >= kMaxTakeoverStartPlays) {
            Note(b.name + ": take-over stuck: '" + b.animation + "' still held after " +
                 std::to_string(e.takeover_rechoices) + " re-choices" +
                 (sister ? " and " + std::to_string(e.takeover_start_plays) + " start plays" : std::string{}) +
                 ": the take-over watch ends" + (sister ? " (the sisters' net is next)" : ""));
            e.copied_move.clear();
            return;
        }
        e.copied_since = steps_;
        ++e.takeover_start_plays;
        ++counts_.takeover_start_plays;
        start_plays_.push_back({b.actor, std::string{kSisterFlyStartPlay}});
        Note(b.name + ": take-over stuck: its copied move ended by its start play (after " +
             std::to_string(e.takeover_rechoices) + " re-choices)");
        if (e.takeover_start_plays < kMaxTakeoverStartPlays) {
            e.takeover_rechoices = kMaxTakeoverRechoices - 1;  // (one more round: a re-choice, then this again)
        }
        return;
    }
    const std::uint64_t held_since = std::exchange(e.copied_since, steps_);
    ++e.takeover_rechoices;
    ++counts_.takeover_stuck;
    e.rechoose = true;
    if (sister) {
        e.unlock_until = steps_ + kUnlockWaitSteps;  // (her brain verb waits for the clear)
        lock_clears_.push_back(b.actor);
        ArmAfterAttack(e, b.animation, -1);  // fix-twinrova-hostquit-koume-hangs-0144 F1: verb 40 first
    }
    e.still_since = 0;
    if (e.copied_fly) {
        // fix-twinrova-takeover-wait-idle-0144 R3 (A:12592-14121): her Fly move entered in the hand-over frame waits
        // for a busy start play that never ran; a re-choice into the same verb cannot restart it, a different verb can.
        Note(b.name + ": made ours " + std::to_string((steps_ - e.made_ours_at) / 60) + " s ago and still in '" +
             b.animation + "' while its AI flies: its after-attack verb " + std::to_string(kSisterAfterAttackVerb) +
             " goes in first, its AI chooses again (" + std::to_string(e.takeover_rechoices) + " of " +
             std::to_string(kMaxTakeoverRechoices) + ")");
        return;
    }
    Note(b.name + ": take-over stuck: restarted ('" + b.animation + "' held " + std::to_string(kTakeoverStillSteps) +
         " frames since it was made ours mid-attack, no attack of her own, " +
         std::to_string((steps_ - e.made_ours_at) / 60) + " s after it was made ours" + TakeoverProof(e, b, held_since) + "): " +
         (sister ? "lock cleared, its after-attack verb " + std::to_string(kSisterAfterAttackVerb) + " goes in first, "
                 : std::string{}) +
         "its AI chooses again (" + std::to_string(e.takeover_rechoices) + " of " +
         std::to_string(kMaxTakeoverRechoices) + ")");
}

void Table::ArmAfterAttack(Entry& e, std::string_view animation, std::int32_t beam) {
    e.after_attack_at = steps_;
    e.after_attack_anim = std::string{animation};
    e.after_attack_beam = beam;
    e.after_attack_own.reset();
    e.after_attack_first = 0;
    e.after_attack_last = 0;
}

void Table::AfterAttackWatch(Entry& e, const Boss& b) {
    // F1: over once her animation left the copied move (the game took it: 'Wait' natively), or her death; and before
    // any put when her own AI asked the take-over's attack itself (AfterAttackDue: her own beam, never cut).
    if (e.after_attack_at != 0 && e.after_attack_first == 0 && e.after_attack_beam >= 0 &&
        e.after_attack_own == e.after_attack_beam) {
        (void)AfterAttackDue(e);
    }
    if (e.after_attack_at != 0 && (b.animation != e.after_attack_anim || e.dying || e.death_on)) {
        e.after_attack_at = 0;
    }
}

bool Table::AfterAttackDue(Entry& e) {
    if (e.after_attack_at == 0 || e.after_attack_last == steps_) {
        return false;
    }
    if (e.after_attack_first == 0) {
        if (e.after_attack_beam >= 0 && e.after_attack_own == e.after_attack_beam) {
            // try2-game-out-A.txt:25254-25260: her own AI asks her attack itself: her own beam runs, never cut.
            e.after_attack_at = 0;
            Note(e.name + ": her own AI asks her attack itself (verb " + std::to_string(e.after_attack_beam) +
                 "): nothing put in first");
            return false;
        }
        if (!e.after_attack_own && steps_ <= e.after_attack_at + 1) {
            return false;  // (the frame it was armed in: her own AI's first ask in it is read first)
        }
    } else if (steps_ - e.after_attack_first >= kAfterAttackSteps) {
        e.after_attack_at = 0;  // (kAfterAttackSteps puts made: her re-choice now)
        return false;
    }
    return true;
}

void Table::Hold(Entry& e, const Boss& b, bool member_waits, std::uint64_t stall_steps, int max_rechoices) {
    const std::optional<std::int32_t> action =
        e.mine.action ? std::optional<std::int32_t>(e.mine.action->verb) : std::nullopt;
    const bool same = b.animation == e.hold_animation && e.mine.brain_verb == e.hold_brain &&
                      action == e.hold_action && b.life == e.hold_life;
    // rca-enemy-watch-pairs-0145 3.B: a body that travels (moved over kHoldTravelM since its stretch began) holds no
    // move: its count starts anew from here (King Dodongo's 'Walk_Loop', 6 installs, "(1 of 3)" after 25 s of walk).
    float moved_m = 0.0f;
    if (b.position && e.hold_at) {
        float d2 = 0.0f;
        for (std::size_t i = 0; i < 3; ++i) {
            const float d = (*b.position)[i] - (*e.hold_at)[i];
            d2 += d * d;
        }
        moved_m = std::sqrt(d2);
    }
    // fix-phantom-return-stall-0152: not for a flight that waits on the game's attack permission (KeepsLinkAsAttacker:
    // Phantom Ganon's 'Fly', Ganondorf's waits). This check ended those waits (LANE2, FightsPlayerOnly's note) until
    // 3.B above and StallJudged's "a wait its AI chose" took every flying wait out of it: he then flew for good with
    // no attack (pg-f424 A 25156 to its end, 8 min; g5ae-pg A 37042-59940, 6 min: 'Fly', 14329 asks of verb 7).
    const bool permission_wait = e.role == Role::owner && FightsPlayerOnly(b.name) && (!b.own_attack || !*b.own_attack) &&
                                 !KnockDownAnimation(b.animation) &&
                                 (b.name != "Enemy_DungeonBoss_PhantomGanon" || b.animation == "Fly");
    const bool travels = moved_m > kHoldTravelM && !permission_wait;
    const auto metres = [moved_m] {
        char text[32];
        std::snprintf(text, sizeof text, "%.1f", moved_m);
        return std::string(text);
    };
    if (!same) {
        e.hold_animation = b.animation;
        e.hold_brain = e.mine.brain_verb;
        e.hold_action = action;
        e.hold_life = b.life;
        if (e.stall_rechoices != 0 && b.life != e.stall_life) {
            e.stall_rechoices = 0;  // a hit since: its fight goes on, nothing stuck is remembered
        }
        // Back in the move it was re-chosen out of (the re-choice's own short move between): the count goes on.
        const bool stuck_again = e.stall_rechoices != 0 && b.animation == e.stall_animation &&
                                 e.mine.brain_verb == e.stall_brain && action == e.stall_action;
        e.hold_rechoices = stuck_again ? e.stall_rechoices : 0;
    }
    if (b.life) {
        e.hit = e.hit || (e.top_life && *b.life < *e.top_life);
        e.top_life = std::max(e.top_life.value_or(*b.life), *b.life);
    }
    // (fix-darklink-takeover-restart-0152: nor a mirror boss's: its own AI never took another game's move.)
    if (!same || travels || e.mirror || (b.position && !e.hold_at) || e.event_held || e.dying || (NotBegun(b.name) && !e.hit) ||
        !StallJudged(b.animation, b.life, permission_wait ? std::optional<bool>(true) : b.own_attack) || member_waits) {
        e.hold_at = b.position;  // (the stretch's place: none read, none judged by it)
        // A new move, or none to judge (our event's, its death's, a cutscene's, its wait before the fight, nothing
        // read, another member of its order group acting or waiting: fix-boss-stall-waits-0143): counted from now.
        e.hold_since = steps_;
        e.hold_asks = 0;
        return;
    }
    if (steps_ - e.hold_since < stall_steps || e.hold_asks == 0 || e.hold_rechoices >= max_rechoices) {
        return;
    }
    ++e.hold_rechoices;
    e.stall_animation = e.hold_animation;
    e.stall_brain = e.hold_brain;
    e.stall_action = e.hold_action;
    e.stall_life = e.hold_life;
    e.stall_rechoices = e.hold_rechoices;
    e.hold_since = steps_;
    e.hold_asks = 0;
    e.rechoose = true;
    ++counts_.owner_stalls;
    Note(b.name + ": ours held '" + b.animation + "' (brain " + std::to_string(e.hold_brain) + ", action " +
         (action ? std::to_string(*action) : std::string("none")) + ", life " + std::to_string(*b.life) + ") " +
         std::to_string(stall_steps / 60) + " s with no hit" +
         (b.position ? ", moved " + metres() + " m" : std::string()) + ": stuck, its AI chooses again (" +
         std::to_string(e.hold_rechoices) + " of " + std::to_string(max_rechoices) + ")");
}

bool Table::Watches(std::uint64_t component) const {
    if (component == 0) {
        return false;
    }
    for (const auto& slot : dying_life_) {
        if (slot.load(std::memory_order_acquire) == component) {
            return true;
        }
    }
    for (const auto& slot : held_life_) {
        if ((slot.load(std::memory_order_acquire) & ~kReleased) == component) {
            return true;
        }
    }
    return false;
}

bool Table::Finishes(std::uint64_t component) const {
    if (component == 0) {
        return false;
    }
    for (const auto& slot : dying_life_) {
        if (slot.load(std::memory_order_acquire) == component) {
            return true;
        }
    }
    for (const auto& slot : held_life_) {
        const std::uint64_t v = slot.load(std::memory_order_acquire);
        if ((v & ~kReleased) == component) {
            return (v & kReleased) != 0;
        }
    }
    return false;
}

std::int32_t Table::HeldLifeStep(std::uint64_t component, std::int32_t life, std::int32_t sum) {
    if (component == 0 || sum <= 0) {
        return sum;
    }
    for (const auto& slot : dying_life_) {
        if (slot.load(std::memory_order_acquire) != component) {
            continue;
        }
        if (life > 0 && sum < life) {
            life_finished_.fetch_add(1, std::memory_order_relaxed);
            return life;  // its death has begun: this step ends it (the owner's killing hit, here too)
        }
        return sum;
    }
    for (const auto& slot : held_life_) {
        const std::uint64_t v = slot.load(std::memory_order_acquire);
        if ((v & ~kReleased) != component) {
            continue;
        }
        if ((v & kReleased) != 0) {
            if (sum >= life && life > 0) {
                life_killed_.fetch_add(1, std::memory_order_relaxed);
            }
            return sum;  // the owner's died: ours dies with it
        }
        if (sum >= life) {
            life_held_.fetch_add(1, std::memory_order_relaxed);
            return std::max(0, life - 1);  // never dies of its own: the owner judges (its DAMAGE went there)
        }
        return sum;
    }
    return sum;
}

bool Table::OnBrainVerb(std::uint64_t bsa, std::int32_t verb, bool force, bool own, std::optional<std::int32_t> now) {
    std::lock_guard lock(mutex_);  // (waits: see the header, "The wraps")
    if (!brain_on_) {
        return false;
    }
    Entry* e = Find(bsa);
    if (e == nullptr) {
        return false;  // not a boss we know
    }
    if (e->role == Role::owner) {
        if (e->event_held) {
            return false;  // our event's verb (its cutscene), not the fight's: sent when it is over
        }
        e->mine.brain_verb = verb;
        Record(*e, BossBrain{verb, force});
        ++counts_.owner_brain;
        return false;
    }
    if (e->mirror) {
        ++counts_.mirror_own_steps;  // design-150-darklink-mirror-0141 (n1): its own AI mirrors our Link
        return false;
    }
    if (own || !e->wanted) {
        return false;  // ours, or no owner's state yet: the copy runs as before
    }
    if (OwnTime(*e)) {
        ++counts_.copy_own_run;  // our event or our own hit: the game's own change runs
        if (!now || *now != verb) {
            e->own_wake = false;  // (fix-scrub-brother-stays-down-0152: it enters another phase by itself)
        }
        return false;
    }
    if (now && *now == 0) {
        // Row 523 (design-fix-523 3.1): its BSA in verb 0 (None) is its brain starting (again: the game re-used or
        // reset it, e.g. a Guay flock re-formed). This set is the root's Enter (OneShotBSABrainVerbSetter, also in
        // EnemyCommon.SelectIdleBrainVerb): skipped, the root's selector ran in verb 0 and took a child the game
        // never built (null node, main+0xc9a58). It runs; the next step takes the owner's state again (Resync).
        // Not kept in own_late: not a change to make late.
        ++counts_.copy_own_start;
        ++e->own_starts;
        e->held = true;
        e->zero_steps = 0;
        e->own_wake = false;  // (fix-scrub-brother-stays-down-0152: started anew, its targets are cleared)
        if (!std::exchange(e->start_noted, true)) {
            Note(e->name + " (BSA " + Hex(bsa) + "): its own AI started again (brain 0): its start runs, then the "
                 "owner's state");
        }
        return false;
    }
    Keep(*e, BossBrain{verb, force});
    e->own_brain_last = verb;  // (design-boss-takeover-stuck-0153 P0: for the stuck line only)
    e->fought = e->fought || IsBegunBrain(e->name, verb);
    ++counts_.copy_skipped;
    ++e->own_skipped;
    if (e->plain) {
        // fix-enemy-frozen-until-hit-0144: kept for the take-over plan (PlainBrainElsewhere).
        e->own_brain_want = verb != e->wanted->brain_verb ? std::optional<std::int32_t>(verb) : std::nullopt;
        e->own_wake = IsSkippedWake(e->plain, verb, e->wanted->brain_verb);
    }
    if (e->plain && verb != e->wanted->brain_verb) {
        ++counts_.plain_wants;
        if (wants_.size() < kMaxWants && std::find(wants_.begin(), wants_.end(), e->actor) == wants_.end()) {
            wants_.push_back(e->actor);
        }
    }
    if (!e->plain && verb != e->wanted->brain_verb) {
        NoteFind(*e);  // fix-gohma-start-0144
    }
    return true;
}

void Table::KeepEarly(std::uint64_t bsa, const Request& request, const std::optional<std::string>& plug_name,
                      std::optional<std::int32_t> brain) {
    // B3 (design-b3-skulltula 3.4): a copy's AI may ask before its entry exists (hand-over 1 of the owner's rc0130 log:
    // first read 'action verbs 40 0 0 0 0', then "native boss sync on"); that ask named the node the owner's moves need.
    // Kept kEarlySteps (Step), for kMaxEarly BSAs: the wrap sees every actor's asks, an unsynced one's are evicted
    // oldest first. Node 0 is not kept (LearnOwnAsk learns none).
    std::uint64_t node = 0;
    std::memcpy(&node, request.data() + addr::kReqNode, sizeof node);
    if (node == 0) {
        return;
    }
    auto it = early_.find(bsa);
    if (it == early_.end()) {
        if (early_.size() >= kMaxEarly) {
            early_.erase(std::min_element(early_.begin(), early_.end(), [](const auto& a, const auto& b) {
                return a.second.step < b.second.step;
            }));
        }
        it = early_.emplace(bsa, EarlyAsks{}).first;
    }
    EarlyAsks& list = it->second;
    list.step = steps_;
    if (!list.asks.empty()) {
        // Its AI's repeat of its newest ask (every frame): LearnOwnAsk would learn the same, so only the step moves.
        const EarlyAsk& last = list.asks.back();
        const auto same = [&](std::size_t at, std::size_t size) {
            return std::memcmp(last.request.data() + at, request.data() + at, size) == 0;
        };
        if (last.brain == brain && last.plug_name == plug_name && same(addr::kReqSlot, 4) && same(addr::kReqVerb, 4) &&
            same(addr::kReqNode, 8) && same(addr::kReqPlug, 8) && same(addr::kReqHasPlug, 1) &&
            same(addr::kReqKind3, 4)) {
            return;
        }
    }
    list.asks.push_back(EarlyAsk{brain, request, plug_name});
    if (list.asks.size() > kMaxOwnAsks) {
        list.asks.pop_front();
    }
}

Request ProvokeInstead(const Request& reaction) {
    using namespace addr;
    Request r = reaction;
    std::memcpy(r.data() + kReqVerb, &kVerbProvoke, sizeof kVerbProvoke);
    r[kReqHasPlug] = 0;
    const auto flags = static_cast<std::uint16_t>(Get<std::uint16_t>(r, kReqFlags) & ~kReqStartOver);
    std::memcpy(r.data() + kReqFlags, &flags, sizeof flags);
    const float nan = std::numeric_limits<float>::quiet_NaN();
    std::memcpy(r.data() + kReqPlaces, &nan, sizeof nan);
    return r;
}

Table::Reaction Table::JudgeReaction(Entry& e, const Request& request, bool changed, bool can_swap,
                                    bool can_repeat) {
    const std::int32_t verb = Get<std::int32_t>(request, addr::kReqVerb);
    if (verb != addr::kVerbSmallHit && verb != addr::kVerbMediumHit) {
        if (Get<std::int32_t>(request, addr::kReqSlot) == 0) {
            e.reaction_since.reset();
            e.reaction_swapped = false;
            if (verb >= addr::kVerbDownFirst && verb <= addr::kVerbDownLast) {
                if (e.down_verb != verb || changed) {
                    e.down_asked = steps_;
                }
                e.down_verb = verb;
            } else {
                e.down_verb = 0;
            }
        }
        return Reaction::runs;
    }
    if (e.plain || e.dying || e.event_held || !CoopObjects::ReactionNeverEnds(e.name)) {
        return Reaction::runs;
    }
    if (e.knock_waits && e.restart_action && e.restart_action->slot == Get<std::int32_t>(request, addr::kReqSlot) &&
        steps_ - e.knock_since <= kKnockAskSteps) {
        e.reaction_since.reset();
        e.reaction_swapped = false;
        return Reaction::runs;  // (not in the game: OnActionVerb holds it for the knock-down we ask this frame)
    }
    if (!e.reaction_since || steps_ - e.reaction_last > kDownBeginSteps) {  // (a new one: not asked every frame since)
        e.reaction_since = steps_;
        e.reaction_swapped = false;
    }
    e.reaction_last = steps_;
    // Past the down; or let in while the animation still named the down, and asked again ever since: the reaction
    // plays no animation of its own, so the down's name can stay for good.
    const bool stuck = steps_ - *e.reaction_since >= kReactionStuckSteps;
    if (!e.reaction_swapped && !stuck && !CoopObjects::SwordHitHangs(e.name, e.hold_animation)) {
        return Reaction::runs;
    }
    ++counts_.endless_reactions;
    // Its down was asked a moment ago and its animation is not read yet: nothing may take the slot from it.
    // The same for a knock-down we asked (KnockDown), until its fall is seen or given up.
    const bool fall_unseen = e.knock_taken != 0 && !e.knock_fell && steps_ - e.knock_taken <= kKnockNoFallSteps;
    if (fall_unseen && can_repeat && e.knock_node != 0) {
        return Reaction::knock_fall;  // (OnActionVerb gives the game the fall's repeat, and notes it)
    }
    const bool down_begins = (e.down_verb != 0 && steps_ - e.down_asked <= kDownBeginSteps) || fall_unseen;
    const bool leave_out = down_begins || !can_swap;
    const bool first = !e.reaction_swapped;
    if (changed || (first && !leave_out)) {
        Note(e.name + ": hit in '" + e.hold_animation + "'" + (stuck ? ", stuck in" : ", past its down:") +
             " its reaction (verb " + std::to_string(verb) + ") that never ends, " +
             (leave_out ? "left out" : "its Provoke instead"));
    }
    if (leave_out) {
        return Reaction::left_out;
    }
    e.reaction_swapped = true;
    return first ? Reaction::swapped_first : Reaction::swapped;
}

bool Table::OnActionVerb(std::uint64_t bsa, const Request& request, bool changed, bool own,
                         std::optional<std::string> plug_name, std::optional<Request>* renamed,
                         std::uint64_t* answer, std::optional<std::int32_t> brain,
                         std::optional<Request>* replaced) {
    if (answer != nullptr) {
        *answer = addr::kActionTaken;
    }
    std::lock_guard lock(mutex_);  // (waits: see the header, "The wraps")
    if (!actions_on_) {
        return false;
    }
    Entry* e = Find(bsa);
    if (e == nullptr) {
        if (!own) {
            KeepEarly(bsa, request, plug_name, brain);  // B3 (3.4): its node, for a copy made of it soon
        }
        return false;
    }
    if (!own && Get<std::int32_t>(request, addr::kReqVerb) == addr::kVerbModelOnlyLod) {
        // fix-enemy-verb233-cause-0153: no move of the fight: each game asks it for what its own Link sees. The game
        // runs its own; an owner's is not recorded or sent, a copy's is neither skipped nor kept.
        NoteLodAsk(*e);
        NoteGameAsk(*e, request);
        return false;
    }
    if (!own && Get<std::int32_t>(request, addr::kReqVerb) == addr::kInterruptGuard && e->name == CoopBossTail::kBoss &&
        CoopBossTail::TailNow() == CoopBossTail::State::closed) {
        // ganon-stands-still-580: the bounce word on him (coop_boss_tail.h TailWord) makes his Life step ask this move
        // every time, and it cut his attacks. Left out before the game's request: his running move is not ended.
        if (!std::exchange(e->guard_left_out, true)) {
            Note(e->name + ": tail closed: his guard move (verb 142) is left out");
        }
        return true;
    }
    if (own && pending_bsa_ == bsa && (pending_ == Pending::brain || pending_ == Pending::rechoose ||
                                        pending_ == Pending::given)) {
        // fix-enemy-late-move-busy-residual-0142: the ask its node makes inside our brain-verb call (the owner's brain
        // verb put in, or set again: Pending::rechoose) holds the slot this frame (Pending::late reads it).
        e->ours_took[Get<std::int32_t>(request, addr::kReqSlot)] = {Get<std::int32_t>(request, addr::kReqVerb), steps_,
                                                                    false};
    }
    if (e->role == Role::owner) {
        // ganondorf-hang-0153: a hit past its down (another player's, whose copy was still down).
        const Reaction reaction =
            own ? Reaction::runs : JudgeReaction(*e, request, changed, renamed != nullptr, replaced != nullptr);
        if (reaction == Reaction::left_out) {
            ++e->hold_asks;  // (its AI is acting: the stall check, Hold)
            return true;
        }
        Request swapped{};
        const bool is_swapped = reaction == Reaction::swapped || reaction == Reaction::swapped_first;
        if (is_swapped) {
            swapped = ProvokeInstead(request);
            *renamed = swapped;
            plug_name.reset();
            // The first one starts a move, also when the game's own ask was a repeat of the reaction already running.
            changed = changed || reaction == Reaction::swapped_first;
        }
        const Request& ask = is_swapped ? swapped : request;
        if (!own) {
            NoteGameAsk(*e, ask);  // (every ask of its AI here reaches the game, as the game reads it)
            if (const auto node = Get<std::uint64_t>(request, addr::kReqNode); node != 0) {
                e->owner_node = node;  // fix-phantom-ganon-rally-0152: for KnockDown
            }
        }
        if (e->event_held) {
            return false;  // our event's move, not the fight's
        }
        if (!own && (e->knock_waits || e->knock_taken != 0) &&
            (e->dying || Get<std::int32_t>(request, addr::kReqVerb) == addr::kInterruptDie)) {
            // Killed while a knock-down waits or while he lies there: his death's move starts now, and our ask, still
            // waiting, must not cut it.
            if (e->knock_waits) {
                e->restart_action.reset();
                e->restart_unsent = false;
            }
            EndKnock(*e);
            Note(e->name + ": knock-down: ended by his death");
        }
        if (!own && (e->knock_waits || e->knock_taken != 0)) {
            // fix-phantom-return-stall-0152 (Entry::knock_waits): its AI's own ask while a knock-down waits or plays.
            const auto slot = Get<std::int32_t>(request, addr::kReqSlot);
            const auto verb = Get<std::int32_t>(ask, addr::kReqVerb);
            if (e->knock_waits && e->restart_action && slot == e->restart_action->slot) {
                if (steps_ - e->knock_since <= kKnockAskSteps) {
                    ++counts_.knock_asks_held;
                    e->knock_ai_held = true;
                    e->knock_held_step = steps_;
                    e->knock_held_verb = verb;
                    if (answer != nullptr) {
                        *answer = addr::kActionSlotBusy;
                    }
                    return true;  // the slot stays free for our ask of this frame
                }
                e->knock_waits = false;
                e->restart_action.reset();
                e->restart_unsent = false;
                ++counts_.knock_lost;
                Note(e->name + ": knock-down: not asked in " + std::to_string(kKnockAskSteps) +
                     " frames (our caller had no turn): given up, its AI goes on");
            } else if (e->knock_taken != 0 && slot == 0) {
                const bool stun = KnockDownAnimation(e->seen_animation);
                e->knock_fell = e->knock_fell || stun;
                const std::uint64_t played = steps_ - e->knock_taken;
                // fix-phantom-return-fall-r3-0152 (Entry::knock_fall_held): over also at the fall's last animation, from
                // where its AI's next ask is the move he gets up into.
                const bool last = e->knock_fell && (!stun || KnockDownLastAnimation(e->seen_animation));
                const bool over = last || (!e->knock_fell && played > kKnockNoFallSteps) || played > kKnockPlaySteps;
                if (!over && (reaction == Reaction::knock_fall ||
                              !KnockFallPasses(verb, Get<std::uint16_t>(request, addr::kReqFlags)))) {
                    // Every ask of its AI for another move, a repeat (changed 0) too: the game puts any other verb in
                    // the slot whatever that argument says (main+0xc0f44 -> 0xc120c), which cut his fall after a frame.
                    // fix-phantom-only-flies-r4-0152 (Entry::knock_node): and with no ask at all his fall's module
                    // does not run, so that ask goes to the game as the fall's own repeat.
                    const bool runs = replaced != nullptr && e->knock_node != 0;
                    if (e->knock_fall_held++ == 0) {
                        Note(e->name + ": knock-down: his fall plays (now '" + e->seen_animation + "'): its AI's ask verb " +
                             std::to_string(verb) + " (changed " + (changed ? "1" : "0") + ") " +
                             (runs ? "is given to the game as his fall's own repeat (verb " +
                                         std::to_string(addr::kInterruptWeakPointHit) +
                                         ", changed 0), and every ask of another move until his fall is over: each "
                                         "runs his fall's module one frame"
                                   : "is kept from the game with NO repeat of his fall (no wrap or no asking node): "
                                     "his fall's module will not run"));
                    }
                    if (runs) {
                        *replaced = KnockFallRepeat(e->knock_node);
                        return false;  // our game's alone: not recorded, not sent (the copies show his animation)
                    }
                    if (answer != nullptr) {
                        *answer = addr::kActionSlotBusy;
                    }
                    return true;
                }
                if (over) {
                    Note(e->name + ": knock-down: " +
                         (e->knock_fell ? "his fall ('" : "no fall was seen (now '") + e->seen_animation + "') " +
                         (e->knock_fell ? "is over after " : "after ") + std::to_string(played) + " frames" +
                         (e->knock_fell && !last ? " (ENDED BY THE " + std::to_string(kKnockPlaySteps) +
                                                       " FRAME LIMIT, not by his last animation)"
                                                 : "") +
                         ": its AI's verb " + std::to_string(verb) + (changed ? " starts" : " starts over as ours") +
                         " (" + std::to_string(e->knock_fall_held) +
                         " of its AI's asks ran his fall on as its own repeat while it played)");
                    e->knock_fall_held = 0;
                    e->knock_taken = 0;
                    e->knock_fell = false;
                    if (!changed && !e->restart_action) {
                        // Its AI still sits in the move the knock-down cut (a repeat starts nothing): started over.
                        AskMove(*e, verb);
                        if (const auto node = Get<std::uint64_t>(request, addr::kReqNode); node != 0) {
                            e->restart_ask = OwnAsk{node};
                        }
                    }
                }
            }
        }
        if (own && e->restart_unsent && pending_ == Pending::restart && pending_bsa_ == bsa) {
            return false;  // KnockDown's ask: our game's alone (Entry::restart_unsent)
        }
        bool plug = false;
        if (auto a = ActionFromRequest(ask, &plug)) {
            a->changed = changed;
            Stream(*e, "ours asks slot " + std::to_string(a->slot) + " verb " + std::to_string(a->verb) +
                           " (changed " + std::to_string(changed ? 1 : 0) + (plug ? ", by plug)" : ")"));
            // Row 222 part 2: its variation (plain, or the plug's name), sent with this change (component 24). A
            // plug we could not read as a name: not known (the copies name their own AI's, as before).
            std::optional<std::string> variant;
            if (!plug) {
                variant = std::string{};
            } else if (plug_name && !plug_name->empty() && coop::protocol::ValidVariantName(*plug_name)) {
                variant = std::move(plug_name);
            }
            // B3 (design-b3-skulltula 3.2): its AI asks the move it is in again every frame (changed 0): not a
            // change, nothing recorded or sent (the copies run that move already; the state now carries it). Only
            // after our own game asked once as the owner: before that mine.action is the old owner's.
            // fix-boss-change-window-0144: against our last ask in the same slot (Entry::mine_slot_asks), so a boss
            // asking its main and sub moves every frame records each once, not every frame.
            if (!own && a->slot == 0 && e->after_attack_at != 0 && !e->after_attack_own) {
                e->after_attack_own = a->verb;  // fix-twinrova-hostquit-koume-hangs-0144 F1 (AfterAttackDue)
            }
            if (!own && a->slot == 0 && a->verb == kSisterFlyVerb && !e->fly_wait_anim.empty()) {
                e->fly_wait_asked = true;  // fix-twinrova-takeover-wait-idle-0144 R3 (CopiedMoveWatch, ChooseAgain)
            }
            const auto last = e->mine_slot_asks.find(a->slot);
            const bool repeat = last != e->mine_slot_asks.end() &&
                                IsRepeat(last->second.action, last->second.variant, *a, variant);
            if (repeat) {
                ++counts_.owner_repeats;
                ++e->hold_asks;  // (its AI is acting: the stall check, Hold)
                return false;
            }
            const bool moved = last != e->mine_slot_asks.end() &&
                               IsMovedRepeat(last->second.action, last->second.variant, *a, variant);
            if (moved && last->second.moved_seq != 0) {
                // repeat-window: only the newest place of a move counts: the one before goes, with its variation.
                const std::uint32_t old = last->second.moved_seq;
                std::erase_if(e->mine.recent, [&](const BossChange& c) { return c.seq == old; });
                std::erase_if(e->mine_variants, [&](const BossVariant& v) { return v.seq == old; });
            }
            const std::int32_t slot = a->slot;
            e->mine_slot_asks[slot] = Entry::SlotAsk{*a, variant};
            e->mine.action = *a;
            Record(*e, std::move(*a));
            if (moved) {
                e->mine_slot_asks[slot].moved_seq = e->mine.seq;
            }
            std::erase_if(e->mine_variants, [&](const BossVariant& v) {
                return e->mine.recent.empty() || v.seq < e->mine.recent.front().seq;  // (gone from recent)
            });
            if (variant) {
                BossVariant entry{e->mine.seq, std::move(*variant)};
                if (!entry.name.empty()) {
                    entry.places = PlacesOf(ask);  // row 222: its places (bsa's action has none for a plug ask)
                }
                entry.kind = Get<std::uint32_t>(ask, addr::kReqKind3);  // row 222: its places' kind (KindFor)
                NoteVariation(*e, e->mine.action->verb, entry.name, entry.seq, "sent");
                e->mine_variants.push_back(entry);
                e->mine_action_variant = std::move(entry);
                ++counts_.owner_variants;
            } else {
                e->mine_action_variant.reset();
            }
            ++counts_.owner_action;
            ++e->hold_asks;  // (its AI is acting: the stall check, Hold)
            if (plug) {
                ++counts_.plug_actions;
            }
        }
        return false;
    }
    if (own) {
        return false;
    }
    // A copy's own ask: its node is the one our calls name (or 0: the game's
    // own node-less ask, main+0xc3290).
    std::uint64_t node = 0;
    std::memcpy(&node, request.data() + addr::kReqNode, sizeof node);
    if (brain) {
        SwitchOwnAsks(*e, *brain);  // (the verb it asks in, also in its own time or before an owner's state)
    }
    LearnOwnAsk(*e, request, plug_name);  // row 177: its node (and plug) of this move, for the owner's (AskFor)
    const std::int32_t ask_slot = Get<std::int32_t>(request, addr::kReqSlot);
    const std::int32_t ask_verb = Get<std::int32_t>(request, addr::kReqVerb);
    if (!e->wanted) {
        // No owner's state yet: the game runs its ask, so its brain and body are in that move (row 361's resume test).
        // design-150-darklink-mirror-0141: a mirror copy never holds one (Receive drops them): its own AI's asks run.
        if (e->mirror) {
            ++counts_.mirror_own_steps;
        }
        NoteGameAsk(*e, request);
        if (node != 0) {
            e->own_last_verb[ask_slot] = ask_verb;
        }
        return false;
    }
    if (OwnTime(*e)) {
        ++counts_.copy_own_run;
        e->own_action_ran = true;  // its body leaves the owner's move: a resync asks that move again
        NoteGameAsk(*e, request);
        if (node != 0) {
            e->own_last_verb[ask_slot] = ask_verb;
        }
        EndStartHold(*e, "its own time, the game runs its asks");
        return false;
    }
    if (e->lod_ran && node != 0 && ask_slot == addr::kLodSlot && !OwnerMainMove(*e)) {
        // fix-enemy-verb233-cause-0153: its slot took its game's far-distance move and its owner has told no move of
        // that slot to put over it (a state now with no change yet, or a last move of another slot): only its AI's
        // next ask ends it, so the game runs that one, until the slot is read past it (LodRan).
        NoteGameAsk(*e, request);
        e->own_last_verb[ask_slot] = ask_verb;
        return false;
    }
    if (RunsReaction(*e, ask_slot, ask_verb, node, changed)) {
        NoteGameAsk(*e, request);  // design-boss-copies-0152 P7: its reaction to our hit, now
        return false;
    }
    // fix-enemy-move-not-taken-0141: the owner's next move for this slot was answered busy last frame because this
    // same repeat (let through below) took the slot first; it goes in again this frame, so the repeat waits (answered
    // taken, as every other own ask of a copy) and the slot is free for it.
    // fix-phantom-guest-invisible-0152: nor while the copy's show asks (the slot takes one request a frame).
    const bool held_for_owner = !changed && node != 0 && (OwnerMoveWaits(*e, ask_slot) ||
                                                          (e->show != Entry::Show::off && ask_slot == 0));
    if (held_for_owner) {
        // (not Kept as skipped: the owner's next move replaces this repeat, so a hit's late moves must not bring it back)
        ++counts_.own_repeats_held;
        e->own_last_verb[ask_slot] = ask_verb;
        ++counts_.copy_skipped;
        return true;
    }
    if (!changed && node != 0 && e->put_action && e->put_action->slot == ask_slot &&
        e->put_action->verb == ask_verb) {
        // Row 222: its own AI asks the owner's move on: the game runs it (see the header), with the owner's variation.
        // A start of its own (changed 1: the AI asks the move again after it ended) is skipped: only the owner's
        // starts go in, or the owner's next start would fire a second shot.
        bool runs = !e->put_variant || *e->put_variant == OwnAskVariant(request, plug_name);
        if (!runs && renamed != nullptr) {
            Request r = request;
            std::uint64_t plug = 0;
            if (!e->put_variant->empty()) {
                const auto at = std::find(pool_.begin(), pool_.end(), *e->put_variant);
                if (at != pool_.end()) {
                    plug = SlotAt(static_cast<std::size_t>(at - pool_.begin()));
                }
            }
            if (e->put_variant->empty() || plug != 0) {
                std::memcpy(r.data() + addr::kReqPlug, &plug, sizeof plug);
                r[addr::kReqHasPlug] = plug != 0 ? 1 : 0;
                *renamed = r;
                ++counts_.own_move_renamed;
                runs = true;
            }
        }
        if (runs) {
            e->own_moves[ask_slot] = {ask_verb, steps_};
            e->own_last_verb[ask_slot] = ask_verb;
            NoteGameAsk(*e, request);
            if (e->start_hold && e->start_hold->slot == ask_slot) {
                if (e->start_hold->verb == ask_verb) {
                    ++counts_.own_start_holds_met;
                }
                EndStartHold(*e, "its AI asks the owner's move on");
            }
            ++counts_.copy_own_move;
            return false;
        }
    }
    if (changed && answer != nullptr && node != 0 && HoldsOwnStarts(e->name) && e->put_action &&
        e->put_action->slot == ask_slot) {
        // Twinrova hand-over (see the header, `answer`): its own start of another move than the owner's waits.
        auto& h = e->start_hold;
        if (e->put_action->verb == ask_verb) {
            if (h && h->slot == ask_slot && h->verb == ask_verb) {
                ++counts_.own_start_holds_met;
                EndStartHold(*e, "the owner's move reached it, taken");
            }
        } else {
            if (!h || h->slot != ask_slot || h->verb != ask_verb) {
                EndStartHold(*e, "its AI asked another start");
                h = Entry::StartHold{ask_slot, ask_verb, steps_, steps_, 0, false};
                ++counts_.own_starts_held;
                if (hold_notes_ < kMaxStreamNotes) {
                    ++hold_notes_;
                    Note(e->name + ": own start of verb " + std::to_string(ask_verb) + " held (the owner's move: verb " +
                         std::to_string(e->put_action->verb) + "): answered busy");
                }
            } else if (!h->capped) {
                ++h->asks;
                ++counts_.own_start_reasks;
                if (h->asks <= 3 && hold_notes_ < kMaxStreamNotes) {
                    ++hold_notes_;
                    Note(e->name + ": own start of verb " + std::to_string(ask_verb) + " asked again after busy (" +
                         std::to_string(steps_ - h->since) + " frames held, ask " + std::to_string(h->asks) + ")");
                }
            }
            h->asked = steps_;
            if (!h->capped && steps_ - h->since >= kOwnStartHoldSteps) {
                h->capped = true;
                ++counts_.own_start_holds_capped;
                if (hold_notes_ < kMaxStreamNotes) {
                    ++hold_notes_;
                    Note(e->name + ": own start of verb " + std::to_string(ask_verb) + " held " +
                         std::to_string(kOwnStartHoldSteps) + " frames, asked again " + std::to_string(h->asks) +
                         " times: answered taken (cap)");
                }
            }
            if (!h->capped) {
                *answer = addr::kActionSlotBusy;
                return true;
            }
        }
    }
    if (node != 0) {
        e->own_last_verb[ask_slot] = ask_verb;
    }
    if (auto a = ActionFromRequest(request)) {
        a->changed = changed;
        Keep(*e, std::move(*a));
    }
    const auto same = [&](const std::optional<BossAction>& m) {
        return m && m->slot == ask_slot && m->verb == ask_verb;
    };
    // (review-0144-bt: the owner's move now, or the one put in: either is no find)
    if (!e->plain && changed && !same(e->put_action) && !same(e->wanted->action)) {
        NoteFind(*e);  // fix-gohma-start-0144: its own start of another move than the owner's
    }
    ++counts_.copy_skipped;
    return true;
}

void Table::NoteLodAsk(Entry& e) {
    if (e.role == Role::owner) {
        ++counts_.lod_asks_ours;
    } else {
        ++counts_.lod_asks_copy;
    }
    e.lod_ran = true;  // (an enemy of ours too: read only once it is a copy, whose slot may still run it)
    if (std::find(lod_kinds_.begin(), lod_kinds_.end(), e.name) == lod_kinds_.end()) {
        lod_kinds_.push_back(e.name);
        Note(e.name + ": its far-distance move (ModelOnlyLOD, verb " + std::to_string(addr::kVerbModelOnlyLod) +
             ") is each game's own: not synced (said once per kind)");
    }
}

void Table::NoteGameAsk(Entry& e, const Request& request) {
    e.game_asks[Get<std::int32_t>(request, addr::kReqSlot)] = {Get<std::int32_t>(request, addr::kReqVerb), steps_};
}

namespace {
// fix-enemy-heal-hold-verb40-0144: whether action slot `slot`'s record took a request since the BSA's last update (h:
// kRecordTookRequest): then any request now is answered busy, whoever asks. Not known (no record, a bad read): empty.
std::optional<bool> TookRequestSinceUpdate(CoopPuppet::Guest& guest, std::uint64_t bsa, std::int32_t slot) {
    std::uint64_t record = 0;
    std::uint8_t flags = 0;
    if (slot < 0 || static_cast<std::size_t>(slot) >= addr::kBsaActionSlots ||
        !guest.Read(bsa + addr::kBsaActionRecords + 8 * static_cast<std::uint64_t>(slot), &record, sizeof record) ||
        record == 0 || !guest.Read(record + addr::kRecordFlags, &flags, sizeof flags)) {
        return std::nullopt;
    }
    return (flags & addr::kRecordTookRequest) != 0;
}

// What the copy's last update was: "gated (requests 0x..)" when its actor's request mask holds kActorUpdateGate
// bits, else the BSA's update kind (h: kBsaUpdateKind).
std::string UpdateText(CoopPuppet::Guest& guest, std::uint64_t bsa) {
    std::uint64_t actor = 0;
    std::uint32_t mask = 0;
    std::uint32_t kind = 0;
    guest.Read(bsa + addr::kBsaUpdateKind, &kind, sizeof kind);
    // build-enemy-copy-asleep-0145: its actor state too (4 present; 6 asleep: +0x44 keeps its last kind, "full").
    const bool have_actor = guest.Read(bsa + addr::kBsaActor, &actor, sizeof actor) && actor != 0;
    std::uint32_t state = 0;
    const std::string state_text = have_actor && guest.Read(actor + addr::kActorState, &state, sizeof state)
                                       ? ", actor state " + std::to_string(state)
                                       : std::string(", actor state not known");
    if (have_actor && guest.Read(actor + addr::kActorRequestMask, &mask, sizeof mask) &&
        (mask & addr::kActorUpdateGate) != 0) {
        return "gated (requests " + Hex(mask) + ")" + state_text;
    }
    return (kind == 2 ? std::string("gated") : kind == 1 ? std::string("full") : std::string("not known")) + state_text;
}
}  // namespace

// fix-enemy-verb233-residual-0152 (rows 2056 2066 2068 2074 2083 2099): the facts a heal's give-up was missing, in few
// values so the problem report still groups the line: why the last try was let go (HealHeld), its slot's record
// (kRecordTookRequest: a request taken since its last update, which answers every ask busy), its update and actor state,
// and how far it is from our Link in bands (the ambush kinds of those rows wake by our Link's nearness). Short words,
// said first in the line: the problem report keeps 300 chars of a line (problem-report.ps1 Get-ProblemLineCut).
std::string Table::HealGiveUpFacts(CoopPuppet::Guest& guest, std::uint64_t bsa, const Entry& e) const {
    const std::optional<bool> took = TookRequestSinceUpdate(guest, bsa, e.put_action ? e.put_action->slot : -1);
    const std::string record = !took ? std::string("not known") : *took ? std::string("took a request")
                                                                       : std::string("free");
    std::string near = "not known";
    if (e.apart) {
        near = *e.apart < 5.0f ? "under 5 m" : *e.apart < 15.0f ? "5-15 m" : *e.apart < 30.0f ? "15-30 m" : "30 m or more";
    }
    return std::string("let go: ") + e.heal_let_go + "; record " + record + "; update " + UpdateText(guest, bsa) +
           "; our Link " + near;
}

bool Table::SlotStopped(CoopPuppet::Guest& guest, std::uint64_t bsa, std::int32_t slot) const {
    if (!TookRequestSinceUpdate(guest, bsa, slot).value_or(false)) {
        return false;
    }
    std::uint64_t actor = 0;
    if (!guest.Read(bsa + addr::kBsaActor, &actor, sizeof actor) || actor == 0) {
        return false;
    }
    std::uint32_t state = 0;
    std::uint32_t mask = 0;
    const bool have_state = guest.Read(actor + addr::kActorState, &state, sizeof state);
    const bool have_mask = guest.Read(actor + addr::kActorRequestMask, &mask, sizeof mask);
    return !CopyAwake(have_state ? std::optional(state) : std::nullopt, have_mask ? std::optional(mask) : std::nullopt);
}

bool Table::LateHeld(CoopPuppet::Guest& guest, std::uint64_t bsa, Entry& e) {
    const auto* late = std::get_if<BossAction>(&e.own_late.front());
    if (late == nullptr || !TookRequestSinceUpdate(guest, bsa, late->slot).value_or(false)) {
        if (e.late_held_since && late != nullptr && counts_.late_held <= kLateHeldNotes) {
            Note(e.name + ": its own move made late (verb " + std::to_string(late->verb) + ") goes in now: its slot is free after " +
                 std::to_string(steps_ - *e.late_held_since) + " frames");
        }
        e.late_held_since.reset();
        return false;  // (a brain verb takes no slot; a free slot, or a record not read: asked now)
    }
    const auto ours = e.ours_took.find(late->slot);
    if (ours != e.ours_took.end() && ours->second.step == steps_ &&
        (!ours->second.late || ours->second.verb == late->verb)) {
        return false;
    }
    const auto ask = e.game_asks.find(late->slot);
    if (ask != e.game_asks.end() && steps_ - ask->second.second <= 1 &&
        ask->second.first != addr::kVerbModelOnlyLod) {
        return false;
    }
    if (!e.late_held_since) {
        e.late_held_since = steps_;
        if (++counts_.late_held <= kLateHeldNotes) {
            Note(e.name + ": its own move made late (verb " + std::to_string(late->verb) +
                 ") waits: its slot holds a request its game has not run yet (update " + UpdateText(guest, bsa) + ")");
        }
    }
    return steps_ - *e.late_held_since < kLateHoldSteps || SlotStopped(guest, bsa, late->slot);
}

std::string AsleepHow(std::optional<std::uint32_t> state, const SleepRead& sleep, std::optional<float> apart) {
    const auto padded = [](std::uint32_t v, std::size_t digits) {
        std::string h = Hex(v).substr(2);
        return "0x" + std::string(h.size() < digits ? digits - h.size() : 0, '0') + h;
    };
    std::string how = "state " + (state ? std::to_string(*state) : std::string("not known"));
    if (sleep.mask || sleep.word || sleep.range_bits || sleep.placement_flags || sleep.group_object || sleep.lod_flags ||
        sleep.requests) {
        if (sleep.word) {
            how += ", word +0x30 " + padded(*sleep.word, 8);  // build-enemy-copy-awake-p0c-0145 (bits above the reasons)
        }
        if (sleep.mask) {
            std::string reasons;
            for (std::uint32_t bit = 0; bit < 10; ++bit) {
                if ((*sleep.mask & (1u << bit)) != 0) {
                    reasons += (reasons.empty() ? "" : ", ") + std::to_string(bit);
                }
            }
            how += ", sleep mask " + padded(*sleep.mask & kSleepReasonBits, 3) +
                   (reasons.empty() ? std::string(" (no reason)") : " (reasons " + reasons + ")");
        } else {
            how += ", sleep mask not known";
        }
        how += ", range bits " + (sleep.range_bits ? Hex(*sleep.range_bits) : std::string("not known")) +
               " (actor +0x4a8)";
        how += ", placement flags " + (sleep.placement_flags ? padded(*sleep.placement_flags, 8) : std::string("not known")) +
               " (+0x98)";
        how += ", group object " +
               (sleep.group_object ? std::string(*sleep.group_object ? "yes" : "no") : std::string("not known")) +
               " ([+0x3d8]+0x80)";
        if (sleep.lod_flags) {  // build-enemy-copy-awake-p2-0145: the component at table +0xb0 (p0c read +0x188's)
            how += ", LOD flags " + padded(*sleep.lod_flags, 4) + " ([+0x270]+0xb0 +0xc4)";
        }
        if (sleep.requests) {
            how += ", requests " + (sleep.requests->empty() ? std::string("none") : *sleep.requests);
        }
    }
    if (!sleep.requests && sleep.request_mask.value_or(0) != 0) {  // (their OR: a far model from state 6)
        how += ", requests " + padded(*sleep.request_mask, 8) + " (+0x464)";
    }
    if (apart) {
        how += ", " + std::to_string(static_cast<int>(std::lround(*apart))) + " m from our Link";
    }
    return how;
}

std::string PresentHow(std::optional<std::uint32_t> state, const SleepRead& sleep, std::optional<float> apart,
                       std::string_view animation) {
    return AsleepHow(state, sleep, apart) + ", animation " +
           (animation.empty() ? std::string("not known") : "'" + std::string(animation) + "'");
}

void Table::CopyAsleep(Entry& e) {
    e.slept = true;
    counts_.asleep_skips += e.due.size();
    e.due.clear();
    if (e.asking == Entry::Asking::due) {
        e.asking = Entry::Asking::none;
    }
    e.drift = 0;
    e.zero_steps = 0;
    e.heal_waiting = false;
    e.heal_held_verb = -1;
    if (std::find(asleep_kinds_.begin(), asleep_kinds_.end(), e.name) != asleep_kinds_.end()) {
        return;
    }
    asleep_kinds_.push_back(e.name);
    Note(e.name + ": asleep in our game (" + AsleepHow(e.actor_state, e.sleep, e.apart) +
         "): its owner's moves wait, its move now is asked when it wakes " +
         "(said once per kind)");
}

bool Table::HealHeld(CoopPuppet::Guest& guest, std::uint64_t bsa, Entry& e) {
    // fix-enemy-move-heal-residual-0142 (row 822): Withered Deku Baba's slot ran verb 40 through all kHealTries asks
    // of the owner's 233, every one answered busy, while its AI asked nothing there (its last ask: 233, old). A move
    // that holds its slot (its AI waits for it to end; the request that keeps the record taken each frame is not its
    // AI's) takes no request: kHealSteps-timed tries were all spent inside it. Such a try is not counted: the heal
    // waits until the slot runs another verb (the move ended), then asks at once; a try spent on the hold is given back.
    // Not a hold: a refusal (no busy answer since), its AI asking in that slot (the timed tries as before), verb 0
    // (nothing runs), or kHealHoldSteps past the hold's first try (the tries go on, the give-up is said).
    //
    // fix-enemy-heal-hold-verb40-0144 (rows 1218-1233, v0.14.3): what "holds" the slot is no request at all. Busy is
    // the record's kRecordTookRequest bit (h), which only the copy's BSA update clears; while its game does not update
    // it (an update gate, h: kActorUpdateGate, or no update), the bit stays from the last request taken, +0x54 keeps
    // verb 40, every ask is busy and its AI asks nothing. Such a hold has no kHealHoldSteps end: the heal waits for
    // the bit to clear (the copy updated: the slot takes a request) and asks then; past kHealHoldSteps it is said
    // once per kind, not given up.
    const bool waited = std::exchange(e.heal_waiting, false);
    const std::int32_t slot = e.put_action->slot;
    std::int32_t runs = -1;
    const bool read = slot >= 0 && static_cast<std::size_t>(slot) < addr::kBsaActionSlots &&
                      guest.Read(addr::ActionVerbAt(bsa, static_cast<std::size_t>(slot)), &runs, sizeof runs);
    const std::optional<bool> took = TookRequestSinceUpdate(guest, bsa, slot);
    const bool not_updated = took.value_or(false);
    if (waited && (!read || runs != e.heal_held_verb || (took && !*took))) {
        // The hold ended, whatever the slot runs now (another move, nothing, or the owner's verb): the try spent on
        // the hold is asked now, not given up.
        ++counts_.heal_hold_ended;
        e.heal_tries = std::min(e.heal_tries, kHealTries - 1);
    }
    // fix-enemy-move-same-verb-0143 (rows 837-888): the owner's verb asked by plug (Blue Tektite and Keese verb 40,
    // Guay and Poe verb 1: "by plug" in the owner's action stream) has a named variation, and SlotRuns cannot tell one
    // variation of a verb from another: the slot running that verb while every ask of it is answered busy is a run
    // the owner's put did not start (its AI's own variation, or an earlier one) holding the slot: held like another
    // verb, asked when it ends. Plain or unknown variations: SlotRuns said taken already (not here).
    const bool named = e.put_variant && !e.put_variant->empty();
    if (!read || runs <= 0 || (runs == e.put_action->verb && !named)) {
        e.heal_held_verb = -1;
        e.heal_let_go = !read ? "slot not read" : runs <= 0 ? "nothing runs" : "runs the owner's verb";
        return false;
    }
    if (runs != e.heal_held_verb) {
        e.heal_held_verb = runs;  // (this try is made: the hold, if any, starts here)
        e.heal_held_since = steps_;
        e.heal_let_go = "new verb in its slot";
        return false;
    }
    const bool busy_since = e.busy_step != ~std::uint64_t{0} && e.busy_step >= e.heal_held_since;
    const auto ask = e.game_asks.find(slot);
    // (fix-enemy-verb233-cause-0153: the game's far-distance move is no ask of its AI)
    const bool ai_asked = ask != e.game_asks.end() && ask->second.second > e.heal_held_since &&
                          ask->second.first != addr::kVerbModelOnlyLod;
    const bool past = steps_ - e.heal_held_since >= kHealHoldSteps;
    if (!busy_since || ai_asked || (took && !*took) || (past && !not_updated)) {  // (a free slot: asked now)
        // fix-enemy-verb233-residual-0152: which test let it go (the first that holds, in this order)
        e.heal_let_go = !busy_since         ? "no busy answer"
                        : ai_asked           ? "its AI asked"
                        : (took && !*took)   ? "record free"
                                             : "hold ended";
        return false;
    }
    if (past && std::find(update_held_kinds_.begin(), update_held_kinds_.end(), e.name) == update_held_kinds_.end()) {
        update_held_kinds_.push_back(e.name);
        ++counts_.heal_update_held;
        Note(e.name + ": the owner's move (verb " + std::to_string(e.put_action->verb) + ") waits for its game to update " +
             "it: its slot (verb " + std::to_string(runs) + ") took a request before its last update, " +
             std::to_string(steps_ - e.heal_held_since) + " frames ago or more (its update: " + UpdateText(guest, bsa) +
             "); asked once it updates (said once per kind)");
    }
    if (!waited) {
        ++counts_.heal_held;
        if (runs == e.put_action->verb) {
            ++counts_.heal_held_same_verb;
        }
    }
    e.heal_waiting = true;
    return true;
}

namespace {
// fix-enemy-move-heal-giveup-0141: the game's own record of the move the copy's body is in: the action verb of the
// slot at BSA +0x54 (ActionVerbAt, the word main+0x507be0's queries read). Only for a plain or unknown variation: a
// named one (a plug) runs under the same verb as its other variations, and the verb alone cannot tell them apart.
bool SlotRuns(CoopPuppet::Guest& guest, std::uint64_t bsa, std::int32_t slot, std::int32_t verb,
              const std::optional<std::string>& variant) {
    if (slot < 0 || static_cast<std::size_t>(slot) >= addr::kBsaActionSlots || (variant && !variant->empty())) {
        return false;
    }
    std::int32_t now = -1;
    return guest.Read(addr::ActionVerbAt(bsa, static_cast<std::size_t>(slot)), &now, sizeof now) && now == verb;
}
}  // namespace

bool Table::ShowStep(CoopPuppet::Guest& guest, std::uint64_t bsa, Entry& e, std::uint64_t main_base,
                     std::optional<CoopPuppet::Call>& call) {
    if (!ShownByAppear(e.name) || !actions_on_ || block_ == 0 || !e.due.empty() || !e.put_action || !e.put_taken ||
        e.put_action->slot != 0 || e.show_step == steps_ || e.busy_step == steps_ || e.taken_step == steps_) {
        return false;
    }
    if (e.show == Entry::Show::off && !e.shown && e.put_action->verb == kSkyFlyVerb) {
        e.show = Entry::Show::start;
        e.show_left = kShowRepeats;
        e.show_busy = 0;
    }
    if (e.show == Entry::Show::off) {
        return false;
    }
    BossAction a;
    if (e.show == Entry::Show::owners) {
        a = *e.put_action;  // (with the owner's places)
        a.flags = static_cast<std::uint16_t>(a.flags & ~addr::kReqStartOver);
    } else {
        a.slot = 0;
        a.verb = kAppearVerb;
    }
    a.changed = e.show == Entry::Show::start;
    if (a.changed) {
        e.show_ask = OwnAsk{AskFor(e.own_asks, e.own_slot_asks, e.own_node, a).value_or(OwnAsk{e.own_node}).node};
    }
    const Request r = RequestFromAction(a, e.show_ask, KindFor(std::nullopt, e.own_asks, a));
    if (!guest.Write(block_, r.data(), r.size())) {
        return false;
    }
    CoopPuppet::Call c;
    c.function = main_base + addr::kRequestActionVerb;
    c.x[0] = bsa;
    c.x[1] = block_;
    c.x[2] = a.changed ? 1 : 0;
    c.copy_game = true;
    e.show_step = steps_;
    pending_ = Pending::show;
    pending_bsa_ = bsa;
    call = std::move(c);
    return true;
}

void Table::ShowAnswer(Entry& e, std::uint64_t result) {
    if (e.show == Entry::Show::off) {
        return;
    }
    if (result != addr::kActionTaken) {
        if (++e.show_busy >= kShowBusyAsks) {
            ++counts_.shows_lost;
            Note(e.name + ": show: his Appear was not taken in our copy (answer " + std::to_string(result) + ", " +
                 std::to_string(e.show_busy) + " frames): given up, he may stay unseen here");
            e.shown = ++e.show_fails >= kShowFails;
            EndShow(e, false);
        }
        return;  // (asked again next frame)
    }
    e.show_busy = 0;
    e.ours_took[0] = {kAppearVerb, steps_, false};
    if (e.show == Entry::Show::start) {
        e.show = Entry::Show::run;
        return;
    }
    if (--e.show_left <= 0) {
        EndShow(e, true);
    }
}

void Table::EndShow(Entry& e, bool shown) {
    const Entry::Show was = std::exchange(e.show, Entry::Show::off);
    if (was == Entry::Show::owners) {
        if (shown) {
            ++counts_.shows_owners;
            Note(e.name + ": show: the owner's Appear asked on " + std::to_string(kShowRepeats) +
                 " times in our copy: past its second step, he is seen and can be hit");
        }
        return;
    }
    if (shown) {
        e.shown = true;
        ++counts_.shows_ours;
        Note(e.name + ": show: our copy is in his ball half: his Appear run here once (start and " +
             std::to_string(kShowRepeats) + " repeats): he is seen and can be hit, the owner's move goes in again");
    }
    if (e.wanted && e.wanted->action) {
        e.own_action_ran = true;  // (its body left the owner's move: asked again though it is the one put in)
        QueueMoveNow(e);
    }
}

bool Table::StunStep(CoopPuppet::Guest& guest, std::uint64_t bsa, Entry& e, std::uint64_t main_base,
                     std::optional<CoopPuppet::Call>& call) {
    if (!e.stun_on || e.stun_step == steps_) {
        return false;
    }
    e.stun_step = steps_;
    e.stun_ms += step_ms_;
    // The hurt animations of a down are no stun by their name (Volvagia's 'SmallDamage'); his getting up is none of it.
    const auto down = [](std::string_view a) {
        return CoopObjects::IsStunAnimation(a) ||
               (a.find("Damage") != std::string_view::npos && !a.ends_with("_End"));
    };
    if (e.stun_hides) {
        if (e.stun_ms >= kHideRunMs) {
            EndStun(e, "past its hide");
            return false;
        }
    } else if (!e.stun_shown && CoopObjects::IsStunAnimation(e.seen_animation)) {
        e.stun_shown = true;
        e.stun_ms = 0;
    }
    if (!e.stun_hides && e.stun_shown &&
        (!down(e.seen_animation) || (!e.owner_animation.empty() && !down(e.owner_animation)))) {
        EndStun(e, "the owner's is over");
        return false;
    }
    if (!e.stun_hides && e.stun_ms >= (e.stun_shown ? StunOpenMs(e.name, e.stun_on->verb) : kStunBeginMs)) {
        EndStun(e, e.stun_shown ? "open long enough" : "no down was seen here");
        return false;
    }
    const auto own = e.own_moves.find(0);
    // (his Disappear: the owner's 'Run' may wait in due for it, StepOne. A Run that came by a resync cleared put_taken:
    // that is the Run's, still to be put in, and the Disappear is asked on.)
    const bool run_waits = e.stun_hides && !e.due.empty();
    if (!actions_on_ || block_ == 0 || (!e.put_taken && !run_waits) || (!e.stun_hides && !e.due.empty()) ||
        e.busy_step == steps_ ||
        e.taken_step == steps_ ||
        (own != e.own_moves.end() && own->second.first == e.stun_on->verb && steps_ - own->second.second <= 1)) {
        return false;  // (the last: it is stunned here too, its own AI's asks run the move, OnActionVerb)
    }
    BossAction a = *e.stun_on;  // (with the owner's places; its start-over and interrupt flags are a start's)
    a.flags = 0;
    a.changed = false;
    const Request r = RequestFromAction(a, e.stun_ask, KindFor(e.stun_kind, e.own_asks, a));
    if (!guest.Write(block_, r.data(), r.size())) {
        return false;
    }
    CoopPuppet::Call c;
    c.function = main_base + addr::kRequestActionVerb;
    c.x[0] = bsa;
    c.x[1] = block_;
    c.x[2] = 0;
    c.copy_game = true;
    pending_ = Pending::stun;
    pending_bsa_ = bsa;
    call = std::move(c);
    return true;
}

void Table::EndStun(Entry& e, std::string_view why) {
    const std::optional<BossAction> stun = std::exchange(e.stun_on, std::nullopt);
    if (!stun) {
        return;
    }
    if (std::exchange(e.stun_hides, false)) {
        counts_.hides_run_on += e.stun_asks != 0 ? 1 : 0;
        Note(e.name + ": hide: the owner's Disappear asked on " + std::to_string(e.stun_asks) + " times in our copy, " +
             std::to_string(e.stun_ms) + " ms (playing '" + e.seen_animation + "', the owner's '" + e.owner_animation +
             "'): " + std::string(why));
        return;
    }
    if (e.stun_asks != 0) {
        ++counts_.stuns_run_on;
    }
    Note(e.name + ": the owner's stun (verb " + std::to_string(stun->verb) + ") asked on " +
         std::to_string(e.stun_asks) + " times in our copy, " + std::to_string(e.stun_ms) + " ms " +
         (e.stun_shown ? "into its down" : "with no down seen") + " (now '" + e.seen_animation + "', the owner's '" +
         e.owner_animation + "'): " + std::string(why));
}

void Table::NoteRide(CoopPuppet::Guest& guest, Entry& e, std::int32_t brain) {
    constexpr int kRideLines = 20;
    const bool over = brain == kSkyBrainVerb || e.seen_animation == "PhaseChange" || e.owner_animation == "PhaseChange";
    if (!ShownByAppear(e.name) || e.role != Role::copy || !over) {
        e.ride_said.reset();
        return;
    }
    std::uint64_t table = 0, rider = 0;
    std::int32_t state = 0, mount = 0;
    if (e.ride_lines >= kRideLines || e.actor == 0 ||
        !guest.Read(e.actor + addr::kActorComponents, &table, sizeof table) || table == 0 ||
        !guest.Read(table + addr::kComponentRider, &rider, sizeof rider) || rider == 0 ||
        !guest.Read(rider + addr::kRiderState, &state, sizeof state) ||
        !guest.Read(rider + addr::kRiderMount, &mount, sizeof mount)) {
        return;
    }
    const bool rides = state == 1;
    if (e.ride_said == rides) {
        return;
    }
    e.ride_said = rides;
    ++e.ride_lines;
    Note(e.name + ": ride: the paintings are over, our copy " + (rides ? "still SITS on his horse" : "is off his horse") +
         " (mount " + (mount == -1 ? std::string("none") : std::to_string(mount)) + ", brain " + std::to_string(brain) +
         ", playing '" + e.seen_animation + "', the owner's '" + e.owner_animation + "')");
}

void Table::QueueMoveNow(Entry& e) {
    const BossBsa& state = *e.wanted;
    Entry::Due d{BossChange{state.seq, *state.action}, true};
    d.variant = ActionVariantOf(state, e.wanted_variants);
    const BossVariant* entry = ActionVariantEntry(state, e.wanted_variants);
    if (entry != nullptr && d.variant && *d.variant == entry->name) {
        d.variant_places = entry->places;
    }
    if (entry != nullptr) {
        d.variant_kind = entry->kind;  // (row 222: the owner's places' kind)
        d.variant_seq = entry->seq;    // (NoteVariation: the owner's "sent" line)
    }
    e.due.push_back(std::move(d));
}

bool Table::OwnerMainMove(const Entry& e) {
    return e.wanted && e.wanted->action && e.wanted->action->slot == addr::kLodSlot;
}

bool Table::LodRan(CoopPuppet::Guest& guest, std::uint64_t bsa, Entry& e) {
    // fix-enemy-verb233-cause-0153: our game showed the copy as a far model: its own request took slot 0, over the
    // owner's move put there. Nothing in the game ends that move but the AI's next one, and a copy's AI is answered by
    // us: so the owner's move goes in again, once per such request, when the slot is read running it. Until the BSA
    // update applies the request (kRecordTookRequest) the slot still shows the move before: not judged.
    // With no owner's move of that slot to put, its AI's own ask ends it (OnActionVerb): only watched here.
    const bool owners = OwnerMainMove(e);
    if (TookRequestSinceUpdate(guest, bsa, addr::kLodSlot).value_or(false)) {
        return owners;
    }
    std::int32_t runs = -1;
    if (!guest.Read(addr::ActionVerbAt(bsa, addr::kLodSlot), &runs, sizeof runs) || runs != addr::kVerbModelOnlyLod) {
        e.lod_ran = false;
        return false;  // (another move is in already)
    }
    if (!owners) {
        return false;
    }
    e.lod_ran = false;
    e.put_taken = false;  // (its body left it: a busy answer is the heal's, as any put move's)
    ++counts_.wake_lod_asks;
    Stream(e, "its slot ran its game's far-distance move: the owner's move (verb " +
                  std::to_string(e.put_action->verb) + ") asked again");
    QueueMoveNow(e);
    return true;
}

bool HoldsOwnStarts(std::string_view name) {
    return name == "Enemy_DungeonBoss_Twinrova";
}

bool IsTwinrovaSister(std::string_view name) {
    return name == "Enemy_DungeonBoss_Kotake" || name == "Enemy_DungeonBoss_Koume";
}

bool Table::OwnerMoveWaits(const Entry& e, std::int32_t slot) const {
    // (row 211: busy_asks counts the frames the front move was answered busy; Made(false) keeps it at the front)
    if (e.busy_asks == 0 || e.due.empty()) {
        return false;
    }
    const auto* a = std::get_if<BossAction>(&e.due.front().change.what);
    return a != nullptr && a->slot == slot;
}

bool Table::PutStateDue(const Entry& e) const {
    if (e.asking != Entry::Asking::due || e.due.empty() || !e.put_action) {
        return false;
    }
    const Entry::Due& d = e.due.front();
    const auto* a = std::get_if<BossAction>(&d.change.what);
    if (a == nullptr || a->slot != e.put_action->slot || a->verb != e.put_action->verb || d.variant != e.put_variant) {
        return false;  // (own asks are let through only for put_action in its variation: another move is not running)
    }
    // the owner's new start of it: asked again next frame (row 211), its repeat held (OwnerMoveWaits)
    return d.resync || (!a->changed && (a->flags & addr::kReqStartOver) == 0);
}

bool Table::OwnRunsDue(const Entry& e) const {
    if (!PutStateDue(e)) {
        return false;
    }
    const auto* a = std::get_if<BossAction>(&e.due.front().change.what);
    const auto own = e.own_moves.find(a->slot);
    return own != e.own_moves.end() && own->second.first == a->verb && steps_ - own->second.second <= 1;
}

void Table::EndStartHold(Entry& e, const char* why) {
    if (!e.start_hold) {
        return;
    }
    const Entry::StartHold& h = *e.start_hold;
    if (hold_notes_ < kMaxStreamNotes) {
        ++hold_notes_;
        Note(e.name + ": own start of verb " + std::to_string(h.verb) + " held " + std::to_string(steps_ - h.since) +
             " frames, asked again " + std::to_string(h.asks) + " times: " + why);
    }
    e.start_hold.reset();
}

bool OwnHitTookLife(std::optional<std::int32_t> before, std::optional<std::int32_t> after, std::int32_t kept) {
    // fix-copy-asleep-hit-doubled-0144: a fall no larger than what its Life step took of a kept change (its owner's
    // fall, Seen::kept_taken) is no hit of ours taking life.
    return before && after && *before - *after > std::max(kept, 0);
}

bool PlainDeath(std::optional<std::int32_t> life, bool owner_dead) {
    return owner_dead || (life && *life <= 0);
}

std::string_view OrderGroupOf(std::string_view name) {
    constexpr std::string_view kBongo = "Enemy_DungeonBoss_BongoBongo";
    if (name == kBongo || name == "Enemy_DungeonBoss_BongoBongo_LeftHand" ||
        name == "Enemy_DungeonBoss_BongoBongo_RightHand") {
        return kBongo;
    }
    return {};
}

bool StallJudged(std::string_view animation, std::optional<std::int32_t> life, std::optional<bool> own_attack) {
    // Its death (an own death move before the Director's outro: the death event refused, late, or waiting; life 0
    // whatever plays, as a Bongo Bongo hand down until it grows back) and a cutscene's animation (an event of
    // another game's, or one ours plays before SetEvent sees it) are never a held move: re-choosing there would
    // break the death or the cut (boss-die-0116).
    // Nor the sleep a boss waits in for its intro (Gohma's 'Sleep' before anyone came in): re-chosen twice there in a
    // four-player run (2026-11-20), as if stuck. (Its ceiling wait, Pre_Battle_Ceiling_Wait, stays judged by name:
    // row 149; held as a wait its AI chose, below, it is not.)
    // Nor a wait its AI chose (fix-deadhand-wait-stall-0141, row 628): its current action verbs carry neither the
    // Attack nor the Interrupt attribute and no reaction's tail runs (attacking false). Its AI asks such a move
    // again every frame (Dead Hand's 'Wait_UnderGround', brain 40 action 40, re-chosen at 25 s four times) and
    // leaves it on a player's act; a re-choice there only enters the same brain verb again, which asks the same
    // wait, and every copy is told to do the same. Row 149's stuck roll is an attack: judged.
    // fix-boss-stall-waits-0143: the move's OWN Attack or Interrupt attribute now (a reaction running this frame stays
    // judged as before), not the sequence carried after a reaction (that
    // held a stunned Bongo Bongo hand, his body between his hands' attacks, Dodongo's spawner under the ground after a
    // hit, as attacking for the whole wait). A reaction's tail (Phantom Ganon's 'Run', verb 40) is not judged here any
    // more: one held as long is the server's (boss_stall_us frees a root's fight after 40 s).
    // fix-crash-barinade-tentacle-unbind-0152: nor Barinade's 'Body_All_Material_Anime'. It is her look (the material
    // track her slot 0 plays in every form), not a move, and she floats in one place: her first form's sequence is one
    // attack that never ends (FirstForm.actionseq.root: one node, no exit) until a jellyfish or an arm is hit, so
    // players who hit nothing read as stuck and her attack was started over (three times in one fight). Her final
    // form too: one attack for 1200 to 1560 frames (FinalForm.actionseq.root), past the 1500 of this check.
    namespace anim = coop::protocol::anim;
    return !animation.empty() && animation != "Sleep" && animation != "Body_All_Material_Anime" && life && *life > 0 && !anim::IsDeath(animation) &&
           !anim::IsEvent(animation) && own_attack.value_or(true);
}

bool IdleWaitJudged(std::string_view name) {
    return name == "Enemy_DungeonBoss_Ganondorf";
}

std::int32_t RechooseVerb(std::string_view name, std::int32_t own) {
    return name == "Enemy_MiddleBoss_Poe_Meg" && own == kMegFightVerb ? kMegHomeVerb : own;
}

void Table::DropReleased() {
    std::lock_guard lock(mutex_);
    std::erase_if(by_bsa_, [this](const auto& kv) {
        return kv.second.released && (pending_ == Pending::none || kv.first != pending_bsa_);
    });
}

bool Table::OwnTime(const Entry& e) const {
    // design-enemy-sync phase 6: our event (and kAfterEventSteps after it), its death (and a part's way back from
    // life 0), and a plain enemy's answer to its own shot sent back by our Link (NoteOurReturn). Nothing else: a hit, a
    // shot, its own stun or its start, nor a rally ball sent back (design-boss-rally-0151 P-A: one shared ball, only its
    // owner's boss answers it).
    // design-150-darklink-mirror-0141: a mirror copy (Dark Link) always: its own AI mirrors our Link.
    return (e.mirror && e.role == Role::copy) || e.event_held || e.dying || OwnWindow(e);
}

bool Table::OwnWindow(const Entry& e) const {
    return steps_ < e.own_until;
}

bool Table::LeavesPlace(const Entry& e) const {
    // design-150-darklink-mirror-0141: a mirror copy's place is always its own (no row-347 ease, no first put).
    return (e.mirror && e.role == Role::copy) || e.event_held || e.dying ||
           steps_ < e.own_until;
}

void Table::SetRestart(Entry& e) {
    // Row 178: the put move starts over as ours through the game's own request (kReqStartOver), named by the node
    // its own AI names for it (before a brain change puts them away).
    BossAction again = *e.put_action;
    again.flags = static_cast<std::uint16_t>(again.flags | addr::kReqStartOver);
    again.changed = true;
    e.restart_ask = AskFor(e.own_asks, e.own_slot_asks, e.own_node, again, e.own_variants, e.put_variant)
                        .value_or(OwnAsk{e.own_node});
    e.restart_action = again;
    e.restart_unsent = false;
    e.restart_variant = e.put_variant;  // (row 222 part 2: the variation it was put in with)
    e.restart_variant_places = e.put_variant_places;  // (row 222: a named ask's places)
    e.restart_variant_kind = e.put_variant_kind;      // (row 222: and the places' kind)
}

std::vector<std::uint64_t> Table::EndSession() {
    std::lock_guard lock(mutex_);
    early_.clear();  // B3 (3.4): the table is emptied (its released entries aside)
    std::map<std::uint64_t, Entry> kept;
    for (auto& [bsa, e] : by_bsa_) {
        if (e.role == Role::owner && e.name == "Enemy_MiddleBoss_Poe_Meg" && !e.dying &&
            (e.home_until != 0 || e.rechoose || e.home_idle_since != 0 || steps_ < e.fight_check_until)) {
            // meg-wipe-0153: ours already and sent home by us, or about to be: her fight still comes.
            // fix-meg-no-start-0152: or home with no fight, or not yet seen that her fight took: her start wait does.
            e.fight_check_until = steps_ + 2 * kMegHomeIdleSteps;
            e.released = true;
            e.released_at = steps_;
            kept.emplace(bsa, std::move(e));
            continue;
        }
        // As Publish's hand-over to us: a copy that took the owner's state, no plain enemy, not in its death or its
        // own time (our event, our hit, its start: its own AI ran its body).
        // fix-scrub-brother-stays-down-0152: a plain enemy only to make its skipped wake (else it waits on, alone).
        if (e.role != Role::copy || !e.wanted || (e.plain && !e.own_wake) || e.dying || OwnTime(e)) {
            if (e.role == Role::copy && !e.plain) {
                Note(e.name + ": the session ended in its own time (event, death or mirror) or with no state of its "
                              "owner's: its own AI runs it already");
            }
            continue;
        }
        if (e.hit_window) {
            // P7, as in Publish: in its own reaction to our hit its own AI runs it: nothing started over it.
            const bool reacts = CoopHitWindow::ThePlaying().Has(e.actor) &&
                                steps_ - e.hit_window->asked <= CoopHitWindow::kAskedSteps;
            CloseHit(e);
            if (reacts) {
                Note(e.name + ": the session ended in its own reaction to our hit: it goes on (P7)");
                QueueLockClear(e, e.name, e.actor);
                KeepForRide(e, bsa, kept);
                continue;
            }
        }
        const auto own_last = e.put_action ? e.own_last_verb.find(e.put_action->slot) : e.own_last_verb.end();
        const bool own_ask_same = own_last != e.own_last_verb.end() && own_last->second == e.put_action->verb;
        bool own_ask_other = false;
        if (e.put_action && HoldsOwnStarts(e.name)) {
            own_ask_other = (e.start_hold && !e.start_hold->capped && e.start_hold->slot == e.put_action->slot &&
                             e.start_hold->verb != e.put_action->verb) ||
                            (own_last != e.own_last_verb.end() && own_last->second != e.put_action->verb);
        }
        const bool in_ride = RideStartsInOwnGame(e.name, e.seen_animation);
        const bool in_roll = RollsOnToItsWall(e.name, e.seen_animation);
        const MadeOurs plan = PlanMadeOurs(turns_, e.seen_attacking, actions_on_ && e.put_action.has_value(),
                                           own_ask_same, e.own_node != 0, own_ask_other, in_ride, in_roll,
                                           coop::protocol::anim::IsStun(CoopEnemyBase::Of(e.name), e.seen_animation),
                                           RollIsDone(e.name, e.seen_animation, e.owner_animation));
        std::string what;
        const bool brain_elsewhere =
            e.wanted && PlainBrainElsewhere(e.plain, e.own_brain_want, e.wanted->brain_verb);  // (as Publish's)
        const bool lost = e.wanted && LostFight(e, e.read_brain ? e.read_brain : e.wanted->brain_verb,
                                                e.seen_animation);  // (as Publish's)
        if (GuardCloses(e.name, e.seen_animation) &&
            !GuardKeptByMove(e.name, plan == MadeOurs::resume && !brain_elsewhere && !lost)) {
            board_puts_.push_back({e.actor, true, false});  // (fix-king-dodongo-roll-hits-0152, as in Publish)
        }
        if ((plan == MadeOurs::resume && !brain_elsewhere && !lost) || (plan == MadeOurs::roll_on && own_ask_same)) {
            // Its own AI is in the move its body runs (or its roll goes on to its wall): nothing to do.
            Note(e.name + ": the session ended: its own AI goes on (it last asked the move its body runs)");
            QueueLockClear(e, e.name, e.actor);  // (fix-boss-takeover-edges-0145 (1): a sister's, as in Publish)
            if (plan == MadeOurs::resume) {
                GiveBackPlay(e, e.name, e.actor);
            }
            KeepForRide(e, bsa, kept);
            continue;
        }
        if (plan == MadeOurs::restart_move && IsTwinrovaSister(e.name)) {
            // rca-twinrova-first-takeover-0144 fix 1, as in Publish: her attack was her old manager's order
            // (fix-twinrova-hostquit-koume-hangs-0144 F1: her after-attack verb first).
            e.rechoose = true;
            ArmAfterAttack(e, e.seen_animation, e.put_action->verb);
            what = "made ours mid-attack (verb " + std::to_string(e.put_action->verb) +
                   "): her attack was her old manager's order, its after-attack verb " +
                   std::to_string(kSisterAfterAttackVerb) + " goes in first, then its AI chooses again";
        } else if (plan == MadeOurs::restart_move && !lost && !e.own_wake) {
            SetRestart(e);
            what = "its move (verb " + std::to_string(e.put_action->verb) + ") starts over as ours (row 178)";
        } else {
            // (a roll whose own last ask was another move: no walk any more to wait for its wall, row 361)
            e.rechoose = true;
            e.wake_due = std::exchange(e.own_wake, false);  // fix-scrub-brother-stays-down-0152, as in Publish
            what = e.wake_due ? "its wake, skipped as a copy, is made now" : "its AI chooses again (row 149)";
        }
        // fix-boss-takeover-edges-0145 (1): a sister's lock clear, as Publish's take-over queues it (her re-choice
        // waits for it). No session runs Share's consumer any more: the caller delivers the returned list now.
        QueueLockClear(e, e.name, e.actor);
        ArmRideSettle(e, e.name);
        EndStartHold(e, "the session ended");
        e.role = Role::owner;
        e.released = true;
        e.released_at = steps_;
        e.roll_rechoose = false;
        e.resumed_at.reset();
        e.due.clear();
        e.own_late.clear();
        e.asking = Entry::Asking::none;
        e.record_after_event = false;
        ++counts_.session_end_copies;
        Note(e.name + ": the session ended mid-fight: " + what);
        kept.emplace(bsa, std::move(e));
    }
    by_bsa_ = std::move(kept);
    KeepPlaying();
    for (auto& slot : held_life_) {
        slot.store(0, std::memory_order_release);  // (no copies: nothing held for an owner, as Publish({}))
    }
    return std::exchange(lock_clears_, {});  // (none left queued for the next session)
}

void Table::QueueLockClear(Entry& e, std::string_view name, std::uint64_t actor) {
    // build-twinrova-sisters-idle-0144 P1: the move that set her lock flag does not run here any more, so nothing
    // would clear it, and her manager waits for that. Her next circling move sets it again. Mid-fight only: never in
    // an event, her death or the merge (life 0), or before her fight began. build-twinrova-idle-2-0144 A: on EVERY
    // take-over of hers, not only a re-choice: on 12-17 each one took the resume or the row-178 branch (no
    // `rechoose`) and P1 ran in no try.
    if (!IsTwinrovaSister(name) || !FightRuns(e, NotBegun(name))) {
        return;
    }
    if (e.rechoose) {
        e.unlock_until = steps_ + kUnlockWaitSteps;  // (her brain verb waits for the clear)
    }
    lock_clears_.push_back(actor);
}

void Table::ArmRideSettle(Entry& e, std::string_view name) {
    if (name != CoopMorphaRide::kMorpha || e.dying) {
        return;
    }
    e.ride_settle_until = steps_ + kRideSettleSteps;
    e.ride_owner_verb = e.put_action ? std::optional(e.put_action->verb) : std::nullopt;
    e.ride_waited_ms = 0;
}

void Table::KeepForRide(Entry& e, std::uint64_t bsa, std::map<std::uint64_t, Entry>& kept) {
    ArmRideSettle(e, e.name);
    if (e.ride_settle_until == 0) {
        return;
    }
    // Morpha: kept until Step looked at her ride records, no other call.
    EndStartHold(e, "the session ended");
    e.role = Role::owner;
    e.released = true;
    e.released_at = steps_;
    e.roll_rechoose = false;
    e.resumed_at.reset();
    e.due.clear();
    e.own_late.clear();
    e.asking = Entry::Asking::none;
    e.record_after_event = false;
    kept.emplace(bsa, std::move(e));
}

void Table::MorphaRide(CoopPuppet::Guest& guest, std::uint64_t bsa, Entry& e) {
    if (e.name != CoopMorphaRide::kMorpha) {
        return;
    }
    if (e.dying || e.event_held) {
        e.ride_settle_until = 0;
        e.ride_waited_ms = 0;
        return;
    }
    std::int32_t verb = 0;
    const bool rides = guest.Read(addr::ActionVerbAt(bsa, 0), &verb, sizeof verb) && verb == CoopMorphaRide::kRideVerb;
    if (e.ride_settle_until == 0 && !rides) {
        e.ride_waited_ms = 0;  // (no ride asked: nothing can wait for one)
        return;
    }
    const auto block = CoopMorphaRide::Find(guest, e.actor);
    const auto records = block ? CoopMorphaRide::Read(guest, *block) : std::nullopt;
    if (!records) {
        e.ride_waited_ms = 0;
        if (e.ride_settle_until != 0 && steps_ >= e.ride_settle_until) {
            e.ride_settle_until = 0;
            Note(e.name + ": made ours, her ride records not read: left as they are");
        }
        return;
    }
    if (std::exchange(e.ride_settle_until, 0) != 0) {
        // NEXT2-158 step 3: her attack's body flagged a tentacle here as a copy; the ride's end ran in her old owner's
        // game only. Left so, her AI asks the ride (verb 24) for good (coop_morpha_ride.h).
        const bool keep = CoopMorphaRide::KeepAtTakeover(*records, e.ride_owner_verb);
        const bool cleared = !keep && CoopMorphaRide::Clear(guest, *block);
        ++(keep ? counts_.rides_kept : counts_.rides_cleared);
        Note(e.name + ": made ours, her old owner in verb " +
             (e.ride_owner_verb ? std::to_string(*e.ride_owner_verb) : std::string("?")) + ", ride records here " +
             CoopMorphaRide::Text(*records) +
             (keep ? ": the ride goes on" : cleared ? ": cleared, no ride of ours" : ": not cleared (write refused)"));
        return;
    }
    // The last net: ours, in the ride's verb, a tentacle flagged and none that can be ridden. The game leaves that only
    // through that tentacle's own message; a tentacle's whole attack is shorter than kRideWaitMs.
    if (!CoopMorphaRide::Flagged(*records) || CoopMorphaRide::CanRide(*records)) {
        e.ride_waited_ms = 0;
        return;
    }
    const auto ask = e.game_asks.find(0);
    if (ask == e.game_asks.end() || ask->second.first != CoopMorphaRide::kRideVerb || steps_ - ask->second.second > 1) {
        return;  // (her AI stands: a menu that stops the world; the wait goes on with its next ask)
    }
    e.ride_waited_ms += step_ms_;
    if (e.ride_waited_ms < kRideWaitMs) {
        return;
    }
    e.ride_waited_ms = 0;
    if (CoopMorphaRide::Clear(guest, *block)) {
        e.rechoose = true;
        ++counts_.rides_stuck;
        Note(e.name + ": waited " + std::to_string(kRideWaitMs / 1000) + " s for a ride that cannot start (records " +
             CoopMorphaRide::Text(*records) + "): cleared, its AI chooses again");
    }
}

void Table::PlanAfterEvent(Entry& e, const Boss& b) {
    // fix-boss-takeover-edges-0145 (2): made ours inside our own event (or its after-time), which held every plan.
    // Its own AI ran its body all that time (OwnTime: its asks made, its skipped ones made late at the event's start),
    // so the take-over's plan inputs (the put move, its own last asks) are stale: the plan is taken from its body now.
    const std::string secs = std::to_string(event_steps_ / 60);
    if (event_steps_ > kShortEventSteps) {
        Note(b.name + ": made ours inside our own event of " + secs +
             " s: its own AI ran its fight there, no plan after it (an intro's)");
        return;
    }
    if (!FightRuns(e, NotBegun(b.name))) {
        return;  // (its fight not begun here, its death: nothing to choose)
    }
    const std::string head = b.name + ": made ours inside our short event (" + secs + " s), now over: ";
    if (b.attacking == true) {
        // (fix-twinrova-watch-cuts-beam-0144: an attack its own AI runs as ours is never cut)
        Note(head + "its own AI runs an attack ('" + b.animation + "'), it goes on, nothing chosen again");
        return;
    }
    if (RollsOnToItsWall(b.name, b.animation)) {
        // (row 361: a roll chosen anew from mid-arena can cross the lava pit; this one is its own AI's)
        Note(head + "its own roll goes on to its wall ('" + b.animation + "'), nothing chosen again");
        return;
    }
    // As a take-over mid-move with no attack (rows 149, 325; a sister's as rca-twinrova-first-takeover-0144 fix 1):
    // its AI chooses again from its body, a sister's lock flag cleared first.
    e.rechoose = true;
    const std::size_t clears = lock_clears_.size();
    QueueLockClear(e, b.name, b.actor);
    ArmRideSettle(e, b.name);
    // fix-twinrova-hostquit-koume-hangs-0144 F1, as Publish's mid-attack plan: her after-attack verb first (none when
    // her own AI asks the put attack itself), only when her copy was in an attack (never asked outside one).
    const bool sister = IsTwinrovaSister(b.name) && e.seen_attacking == true;
    if (sister) {
        ArmAfterAttack(e, b.animation, e.put_action ? e.put_action->verb : -1);
    }
    Note(head + "its AI chooses again from its body ('" + b.animation + "')" +
         (lock_clears_.size() > clears ? ", her lock flag cleared first" : "") +
         (sister ? ", its after-attack verb " + std::to_string(kSisterAfterAttackVerb) + " goes in first" : ""));
}

bool Table::Dying(std::string_view name) const {
    return std::find(dying_.begin(), dying_.end(), name) != dying_.end();
}

void Table::Release(std::uint64_t component) {
    if (component == 0) {
        return;
    }
    for (auto& slot : held_life_) {
        const std::uint64_t v = slot.load(std::memory_order_relaxed);
        if (v == component) {
            slot.store(v | kReleased, std::memory_order_release);
        }
    }
}

void Table::AddDyingLife(std::uint64_t component) {
    if (component == 0 || (component & kReleased) != 0) {
        return;
    }
    for (const auto& slot : dying_life_) {
        if (slot.load(std::memory_order_relaxed) == component) {
            return;
        }
    }
    for (auto& slot : dying_life_) {
        if (slot.load(std::memory_order_relaxed) == 0) {
            slot.store(component, std::memory_order_release);
            return;
        }
    }
}

bool Table::NotBegun(std::string_view name) const {
    return std::find(not_begun_.begin(), not_begun_.end(), name) != not_begun_.end();
}

void Table::SetNotBegun(std::vector<std::string> bodies) {
    std::lock_guard lock(mutex_);
    not_begun_ = std::move(bodies);
}

void Table::SetPartsDying(std::vector<std::uint64_t> bosses) {
    std::lock_guard lock(mutex_);
    parts_dying_ = std::move(bosses);
}

bool Table::PartDying(const Entry& e) const {
    return e.role == Role::copy && !e.dying && !e.plain &&
           std::find(parts_dying_.begin(), parts_dying_.end(), e.actor) != parts_dying_.end();
}

bool Table::HoldsForParts(Entry& e, bool read, std::int32_t now) {
    if (!PartDying(e)) {
        if (e.part_hold_since != 0 && !e.part_hold_spent) {
            Note(e.name + ": its part is gone here after " + std::to_string(steps_ - e.part_hold_since) +
                 " frames: the owner's changes go in");
        }
        e.part_hold_since = 0;
        e.part_hold_spent = false;
        e.part_hold_verb.reset();
        return false;
    }
    if (e.part_hold_spent) {
        return false;
    }
    if (e.part_hold_since == 0) {
        e.part_hold_since = std::max<std::uint64_t>(steps_, 1);
        e.part_hold_verb = read ? std::optional<std::int32_t>(now) : std::nullopt;
        ++counts_.part_holds;
        Note(e.name + ": a part of it is dying here: the owner's changes wait until it is gone (fix-discord-u16-b1)");
    } else if (read && !e.part_hold_verb) {
        e.part_hold_verb = now;
    }
    for (Entry::Due& d : e.due) {
        d.part_held = true;  // fix-discord-u16-b1-3 (a verb its own game reaches meanwhile: skipped)
    }
    const auto reached = !read || !e.part_hold_verb || now == *e.part_hold_verb
                             ? e.due.end()
                             : std::find_if(e.due.begin(), e.due.end(), [now](const Entry::Due& d) {
                                   const auto* brain = std::get_if<BossBrain>(&d.change.what);
                                   return brain != nullptr && brain->verb == now;
                               });
    if (reached != e.due.end()) {
        // fix-discord-u16-b1-3: its own game went on, with the part still at 0, to the brain verb its owner's went
        // to (a phase step of its fight, as Twinrova's fusion): its game is past the part, so the owner's changes go
        // in now. Any other verb of its own keeps the hold.
        // fix-boss-hold-multiverb: its game is past every held change up to that verb too (as a resync takes the
        // owner's state now over its queue): they are dropped with it, so an earlier held verb (5 of 5, 6 with its
        // own at 6) is not forced back and the one it is in not forced again. The first such verb: the owner's
        // changes after it are new to its game (5, 6, 5 with its own at 5: 6 then 5 go in).
        const auto end = std::next(reached);
        if (e.asking == Entry::Asking::due) {
            e.asking = Entry::Asking::none;  // (its asked change is gone: the call, if made, takes nothing out)
        }
        for (auto it = e.due.begin(); it != end; ++it) {
            if (std::holds_alternative<BossBrain>(it->change.what)) {
                if (!std::exchange(it->counted, true)) {
                    ++counts_.brain_came;
                }
                ++counts_.brain_already;
                ++counts_.part_held_already;
            }
        }
        e.due.erase(e.due.begin(), end);
        e.part_hold_spent = true;
        ++counts_.part_hold_own;
        Note(e.name + ": its own game went on (brain verb " + std::to_string(*e.part_hold_verb) + " -> " +
             std::to_string(now) + ") after " + std::to_string(steps_ - e.part_hold_since) +
             " frames: the owner's changes go in");
        return false;
    }
    if (steps_ - e.part_hold_since >= kPartHoldSteps) {
        e.part_hold_spent = true;
        Note(e.name + ": its dying part still here after " + std::to_string(kPartHoldSteps) +
             " frames: the owner's changes go in");
        return false;
    }
    return true;
}

std::vector<std::uint64_t> Table::CopiesHeldForParts() const {
    std::lock_guard lock(mutex_);
    std::vector<std::uint64_t> out;
    if (!brain_on_) {
        return out;
    }
    for (const auto& [bsa, e] : by_bsa_) {
        if (e.part_hold_since != 0 && !e.part_hold_spent && PartDying(e)) {
            out.push_back(e.actor);
        }
    }
    return out;
}

void Table::SetDying(std::vector<std::string> bodies) {
    std::lock_guard lock(mutex_);
    if (bodies == dying_) {
        return;
    }
    dying_ = std::move(bodies);
    if (dying_.empty()) {
        for (auto& slot : dying_life_) {
            slot.store(0, std::memory_order_release);
        }
    }
    for (auto& [bsa, e] : by_bsa_) {
        const bool now = Dying(e.name) || e.body_dead;
        if (e.plain || now == e.dying) {
            continue;  // (a plain enemy's death is Publish's own_death)
        }
        e.dying = now;
        if (e.role != Role::copy) {
            continue;
        }
        if (now) {
            if (e.wanted && !e.event_held && !OwnWindow(e)) {
                MakeLate(e);  // its own death's first changes, skipped a moment ago
            }
            Release(e.life_component);
            AddDyingLife(e.life_component);
            Note(e.name + ": its death has begun: the copy runs all its own from now on (its Life not held)");
        } else {
            e.own_until = std::max(e.own_until, steps_ + kAfterEventSteps);  // (its death's end; its place too)
        }
    }
}

void Table::Keep(Entry& e, std::variant<BossBrain, BossAction> what) {
    e.skipped.push_back({steps_, std::move(what)});
    while (e.skipped.size() > kMaxSkippedKept) {
        e.skipped.pop_front();
    }
}

void Table::MakeLate(Entry& e) {
    e.late_busy_asks = 0;
    e.late_held_since.reset();
    for (auto& s : e.skipped) {
        if (steps_ - s.step <= kLookBackSteps) {
            e.own_late.push_back(std::move(s.what));
        }
    }
    e.skipped.clear();
}

void Table::MakeLateSince(Entry& e, std::uint64_t since) {
    // (the hit is seen up to a few frames late, as an event: kLookBackSteps before it count too)
    e.late_busy_asks = 0;
    e.late_held_since.reset();
    for (auto& s : e.skipped) {
        if (s.step + kLookBackSteps >= since) {
            e.own_late.push_back(std::move(s.what));
        }
    }
    e.skipped.clear();
}

std::vector<std::uint64_t> Table::Actors() const {
    std::lock_guard lock(mutex_);
    std::vector<std::uint64_t> out;
    out.reserve(by_bsa_.size());
    for (const auto& [bsa, e] : by_bsa_) {
        if (e.actor != 0) out.push_back(e.actor);
    }
    return out;
}

std::vector<std::uint64_t> Table::FloorBodies() const {
    std::lock_guard lock(mutex_);
    std::vector<std::uint64_t> out;
    for (const auto& [bsa, e] : by_bsa_) {
        if (e.actor != 0 && e.floor_due) out.push_back(e.actor);
    }
    return out;
}

std::vector<Table::CopyVerb> Table::CopyBrainVerbs() const {
    std::lock_guard lock(mutex_);
    std::vector<CopyVerb> out;
    for (const auto& [bsa, e] : by_bsa_) {
        if (e.actor != 0 && e.role == Role::copy && e.wanted && e.read_brain) {
            out.push_back({e.actor, *e.read_brain, e.wanted->brain_verb, e.put_backs});
        }
    }
    return out;
}

std::vector<Table::OurFight> Table::OurEnemies() const {
    std::lock_guard lock(mutex_);
    std::vector<OurFight> out;
    for (const auto& [bsa, e] : by_bsa_) {
        if (e.actor == 0 || e.role != Role::owner || e.dying || e.event_held) continue;
        const bool taken = e.attacked_at && e.made_ours_at != 0 && steps_ - e.made_ours_at <= kTakenSteps &&
                           *e.attacked_at + kFoughtSteps >= e.made_ours_at;
        const bool fights = taken || (e.attacked_at && *e.attacked_at + kFoughtSteps >= steps_);
        out.push_back({e.actor, e.name, taken, fights});
    }
    return out;
}

std::vector<Table::OurFight> Table::OurFights() const {
    std::vector<OurFight> out = OurEnemies();
    std::erase_if(out, [](const OurFight& f) { return !f.fights; });
    return out;
}

void Table::SetEvent(bool running) {
    SetEvent(running, {});
}

void Table::SetEvent(bool running, const std::function<bool(std::uint64_t actor)>& keeps_running) {
    std::lock_guard lock(mutex_);
    if (running && !event_) {
        event_since_ = steps_;
    }
    if (!running && event_) {
        event_steps_ = steps_ - event_since_;  // fix-boss-takeover-edges-0145 (2): PlanAfterEvent's short or long
        event_ended_ = steps_;
    }
    event_ = running;
    event_all_ = !keeps_running;
    // (no keeps_running: every entry at once, as before; with one, a copy's own time waits kEventSettleSteps)
    const bool settled = !keeps_running || steps_ >= event_since_ + kEventSettleSteps;
    for (auto& [bsa, e] : by_bsa_) {
        const bool left_running = running && keeps_running && e.actor != 0 && keeps_running(e.actor);
        bool held = running && !left_running;
        if (held && e.role == Role::copy && !e.event_held && !settled) {
            held = false;  // (the gate may name it a frame late)
        }
        if (left_running && !e.left_running_counted) {
            e.left_running_counted = true;
            ++counts_.event_left_running;
        }
        if (!running) {
            e.left_running_counted = false;
        }
        if (held == e.event_held) {
            continue;
        }
        e.event_held = held;
        if (e.role == Role::copy && e.wanted) {
            if (held && !OwnWindow(e)) {
                MakeLate(e);
            }
            if (!held && !running) {
                e.own_until = std::max(e.own_until, steps_ + kAfterEventSteps);  // (its place too: row 347)
                e.event_until = steps_ + kAfterEventSteps;  // (not ready to own it meanwhile: CopyInOwnEvent)
            }
            // (held, then left running while the event runs: from the owner's state again at its next step, eased)
            Note(e.name + (held      ? ": our event: the copy runs its own (the owner's wait)"
                           : running ? ": our event leaves it running: the copy takes its owner's changes again"
                                     : ": our event is over (its own still runs for a moment)"));
        } else if (e.role == Role::owner && !held) {
            e.record_after_event = true;  // its brain verb now goes out as a change (Step)
        }
    }
}

void Table::NoteOwnHit(std::uint64_t actor, bool by_shot, bool stun) {
    std::lock_guard lock(mutex_);
    Entry* e = FindActor(actor);
    if (e == nullptr || e->role != Role::copy || !e->wanted) {
        return;
    }
    // design-enemy-sync phase 6: no own time (its stun's DAMAGE 0 hands it to us; then its asks since are made late,
    // Publish). Before: kReactSteps of its own AI, then the owner's state snapped back (rows 347, 287, 222/286).
    // fix-shield-nut-r3-0152: but the hit of the shot our Link sent back finds its own AI running (NoteOurReturn): it goes
    // on with its reaction until the hand-over.
    const bool answers = steps_ < e->return_until;
    if (answers) {
        e->return_until = steps_ + kHitLateSteps;
        e->own_until = std::max(e->own_until, e->return_until);
    }
    const bool first = !e->own_hit_last || steps_ - *e->own_hit_last > kHitLateSteps;
    if (first) {
        e->own_hit_first = steps_;
        if (by_shot) {
            ++counts_.copy_shot_hits;
        }
        if (stun) {
            ++counts_.copy_own_stuns;
        }
        Note(e->name + (stun     ? ": its own stun in our game (the owner's is not stunned)"
                        : by_shot ? ": our own shot ended at it"
                                  : ": our own hit") +
             (answers ? ": its own AI runs its reaction (the shot our Link sent back); made ours soon"
                      : ": no own time, the owner's verbs stay; made ours soon, its asks since are made late"));
    }
    e->own_hit_last = steps_;
}

void Table::NoteOurReturn(std::uint64_t actor) {
    std::lock_guard lock(mutex_);
    Entry* e = FindActor(actor);
    if (e == nullptr || e->role != Role::copy || !e->plain || !e->wanted || e->dying) {
        return;
    }
    if (steps_ >= e->return_until) {
        ++counts_.copy_own_returns;
        Note(e->name + ": our Link sent its shot back: the copy runs its own AI until the hit is answered");
    }
    e->return_until = steps_ + kHitLateSteps;
    e->own_until = std::max(e->own_until, e->return_until);
}

bool Table::AnswersOurReturn(std::uint64_t actor) const {
    std::lock_guard lock(mutex_);
    return std::any_of(by_bsa_.begin(), by_bsa_.end(), [&](const auto& kv) {
        return kv.second.actor == actor && steps_ < kv.second.return_until;
    });
}

void Table::NoteOwnDamage(std::uint64_t actor) {
    std::lock_guard lock(mutex_);
    Entry* e = FindActor(actor);
    if (e != nullptr && e->role == Role::copy && e->mirror) {
        ++counts_.mirror_hits_sent;  // design-150-darklink-mirror-0141: our hit, sent whole to the life judge
        return;
    }
    if (e == nullptr || e->role != Role::copy || !e->wanted) {
        return;
    }
    if (counts_.copy_hits_to_owner++ == 0) {
        Note(e->name + ": our own hit took life: its owner's game reacts (the copy keeps the owner's verbs)");
    }
}

void Table::SetHitWindow(bool on) {
    std::lock_guard lock(mutex_);
    hit_window_on_ = on;
}

namespace {
constexpr bool IsHitReaction(std::int32_t verb) { return verb == addr::kVerbSmallHit || verb == addr::kVerbMediumHit; }
// Every reaction of the game's to a hit: the two above, the bigger ones and downs, the death.
constexpr bool IsAnyReaction(std::int32_t verb) {
    return IsHitReaction(verb) || (verb >= addr::kVerbDownFirst && verb <= addr::kVerbDownLast) ||
           verb == addr::kInterruptDie;
}
}  // namespace

void Table::NoteOurHit(std::uint64_t actor, std::optional<std::int32_t> life, std::uint64_t now_us,
                       std::uint64_t window_us) {
    std::lock_guard lock(mutex_);
    Entry* e = FindActor(actor);
    if (!hit_window_on_ || !actions_on_ || e == nullptr || e->role != Role::copy || !e->wanted || e->mirror ||
        OwnTime(*e) || (life && *life <= 0) || CoopObjects::ReactionNeverEnds(e->name)) {
        return;
    }
    const bool open = e->hit_window && !e->hit_window->yielded && steps_ < e->hit_window->until;
    if (!open || !e->hit_window->shows) {
        const auto reacts = [](const std::optional<BossAction>& a) {
            return a && a->slot == 0 && IsAnyReaction(a->verb);
        };
        if (reacts(e->wanted->action) || reacts(e->put_action)) {
            return;  // its owner shows one already (or it is on its way here)
        }
    }
    if (!open) {
        CloseHit(*e);
        e->hit_window.emplace();
        ++counts_.hit_windows;
    }
    Entry::HitWindow& h = *e->hit_window;
    // (hits of one DAMAGE, summed from the first: one answer, so one hit here; a second would wait for none)
    const bool summed = !h.hits.empty() && now_us - std::min(now_us, h.hits.back()) < CoopObjects::Sync::kDamageSumUs;
    if (!summed && h.hits.size() < CoopHitWindow::kMaxHits) {
        h.hits.push_back(now_us);
    }
    h.until = steps_ + CoopHitWindow::Steps(window_us);
}

bool Table::RunsReaction(Entry& e, std::int32_t slot, std::int32_t verb, std::uint64_t node, bool changed) {
    // (mutex_ held by the wrap)
    if (!e.hit_window || slot != 0 || node == 0 || !IsHitReaction(verb)) {
        return false;
    }
    Entry::HitWindow& h = *e.hit_window;
    if (h.yielded || (steps_ >= h.until && !(h.shows && h.matched))) {
        return false;
    }
    if (!h.shows && !CoopHitWindow::ThePlaying().Add(e.actor)) {
        return false;  // (no room: its owner's reaction, as before)
    }
    if (changed || !h.shows) {
        // The walk sees our hit a frame or more after its AI asked: that first ask was skipped and answered as taken, so
        // what comes now may be its repeat. The game starts a move in a slot that runs another one either way
        // (main+0xc0f44).
        ++h.starts;
        h.shows = true;
        h.matched = false;
        h.verb = verb;
        e.own_action_ran = true;  // its body leaves the owner's move (Resync)
        std::erase_if(e.skipped, [](const Entry::Skipped& s) { return std::holds_alternative<BossAction>(s.what); });
        ++counts_.hit_reactions;
    }
    h.asked = steps_;
    e.own_moves[slot] = {verb, steps_};
    e.own_last_verb[slot] = verb;
    return true;
}

void Table::CloseHit(Entry& e) {
    if (!e.hit_window) {
        return;
    }
    const Entry::HitWindow& h = *e.hit_window;
    if (h.shows || h.yielded) {
        Note(e.name + ": our hit: its own reaction ran here at once (" + std::to_string(h.starts) + " for " +
             std::to_string(h.hits.size()) + " hits), " + std::to_string(h.answers) +
             " of its owner's to them left out" + (h.yielded ? ", ended by another player's hit" : "") + " (P7)");
    } else if (steps_ >= h.until && !std::exchange(e.hit_unasked_said, true)) {
        Note(e.name + ": our hit: its AI asked no small or medium reaction here: only its owner's is seen, if any (P7, said once)");
    }
    CoopHitWindow::ThePlaying().Remove(e.actor);
    e.hit_window.reset();
}

void Table::KeepPlaying() const {
    std::vector<std::uint64_t> actors;
    for (const auto& [bsa, e] : by_bsa_) {
        if (e.hit_window && e.hit_window->shows) {
            actors.push_back(e.actor);
        }
    }
    CoopHitWindow::ThePlaying().Keep(actors);
}

bool Table::HitStep(Entry& e) {
    if (!e.hit_window) {
        return false;
    }
    if (e.role != Role::copy || !e.wanted || OwnTime(e)) {
        CloseHit(e);  // (our event, its death: after it the owner's state is taken again)
        return false;
    }
    Entry::HitWindow& h = *e.hit_window;
    for (std::size_t i = 0; i < e.due.size();) {
        const auto* a = std::get_if<BossAction>(&e.due[i].change.what);
        if (a == nullptr || a->slot != 0) {
            ++i;
            continue;
        }
        if (!IsAnyReaction(a->verb)) {
            if (h.matched) {
                CloseHit(e);  // the owner's went on from the reaction we share: so does the copy
                return false;
            }
            if (!h.shows) {
                return false;
            }
            ++i;  // (a move of before the owner knew of our hit: it would cut the reaction)
            continue;
        }
        const std::uint64_t at = e.due[i].state_us;
        const bool ours = IsHitReaction(a->verb) && h.Owed() > 0 && h.answers < h.hits.size() && at != 0 &&
                          at >= h.hits[h.answers] + CoopHitWindow::kAnswerSoonestUs;
        if (!ours) {
            if (!IsHitReaction(a->verb)) {
                CloseHit(e);  // a down, a death: more than a flinch, shown at once
                return false;
            }
            // Another player's hit (or ours, whose reaction did not start here): the owner's is shown.
            if (!std::exchange(h.yielded, true)) {
                ++counts_.hit_windows_yielded;
            }
            h.shows = false;
            CoopHitWindow::ThePlaying().Remove(e.actor);
            if (steps_ >= h.until) {
                CloseHit(e);
            }
            return false;
        }
        // Its owner's reaction to our hit: the copy did it already.
        ++h.answers;
        ++counts_.hit_answers_left;
        if (e.asking == Entry::Asking::due) {
            e.asking = Entry::Asking::none;  // (its call was not made: Step made or dropped it before this)
        }
        if (h.shows) {
            Entry::Due d = std::move(e.due[i]);
            // The owner's moves before it are over, and the copy is in this one: from here on as if it was put in.
            std::size_t before = 0;
            for (std::size_t n = 0; n <= i; ++n) {
                const auto* m = std::get_if<BossAction>(&e.due[before].change.what);
                if (n == i || (m != nullptr && m->slot == 0)) {
                    e.due.erase(e.due.begin() + static_cast<std::ptrdiff_t>(before));
                } else {
                    ++before;
                }
            }
            i = before;
            BossAction same = std::get<BossAction>(d.change.what);
            same.verb = h.verb;  // (small or medium: the one that runs here)
            e.put_action = std::move(same);
            e.put_variant = std::move(d.variant);
            e.put_variant_places = d.variant_places;
            e.put_variant_kind = d.variant_kind;
            e.put_taken = true;
            e.own_action_ran = false;
            h.matched = h.Owed() == 0;
        } else {
            e.due.erase(e.due.begin() + static_cast<std::ptrdiff_t>(i));  // (another's hit runs one: no third)
        }
    }
    if (steps_ < h.until) {
        return h.shows && !h.matched;
    }
    if (h.shows && h.matched && steps_ - h.asked <= CoopHitWindow::kAskedSteps &&
        steps_ < h.until + CoopHitWindow::kFinishSteps) {
        return false;  // both are still in it: no step back to where the owner's is
    }
    const bool unanswered = h.shows && !h.matched;
    CloseHit(e);
    if (unanswered) {
        Resync(e, *e.wanted);  // its owner's game did not react (or its answer was lost): the owner's move again
    }
    return false;
}

void Table::NoteGivenHit(std::uint64_t actor) {
    std::lock_guard lock(mutex_);
    if (Entry* e = FindActor(actor); e != nullptr) {
        e->given_hit = steps_;
    }
}

void Table::NoteOwnShotEnd(const coop::protocol::Vec3& at) {
    if (!std::isfinite(at[0]) || !std::isfinite(at[1]) || !std::isfinite(at[2])) {
        return;
    }
    std::lock_guard lock(mutex_);
    shot_ends_.push_back({at, steps_});
    while (shot_ends_.size() > kMaxShotEnds ||
           (!shot_ends_.empty() && steps_ - shot_ends_.front().step > kShotEndKeepSteps)) {
        shot_ends_.pop_front();
    }
}

bool Table::OwnShotNear(const coop::protocol::Vec3& at) const {
    std::lock_guard lock(mutex_);
    for (const ShotEnd& end : shot_ends_) {
        if (steps_ - end.step > kShotEndKeepSteps) {
            continue;
        }
        const float dx = end.at[0] - at[0];
        const float dy = end.at[1] - at[1];
        const float dz = end.at[2] - at[2];
        if (dx * dx + dy * dy + dz * dz <= kShotNearBoss * kShotNearBoss) {
            return true;
        }
    }
    return false;
}

void Table::NoteRefusedPlay(std::uint64_t actor, std::string_view name, std::int32_t slot) {
    std::lock_guard lock(mutex_);
    if (!brain_on_ || name.empty()) {
        return;
    }
    for (auto& [bsa, e] : by_bsa_) {
        if (e.actor != actor || e.plain || e.released) {
            continue;
        }
        if (e.role == Role::copy) {
            e.refused_plays[slot] = std::string{name};
        } else if (e.takeover_plan == TakeoverPlan::resume && e.made_ours_at != 0 &&
                   steps_ - e.made_ours_at <= kReleasedSteps) {
            e.refused_plays[slot] = std::string{name};  // (its gate was still on: nothing else plays it)
            GiveBackPlay(e, e.name, actor);
        }
        return;
    }
}

void Table::NoteShownPlay(std::uint64_t actor, std::string_view name, std::int32_t slot) {
    std::lock_guard lock(mutex_);
    if (!brain_on_ || name.empty()) {
        return;
    }
    for (auto& [bsa, e] : by_bsa_) {
        if (e.actor != actor || e.role != Role::copy || e.plain || e.released) {
            continue;
        }
        if (e.shown_plays.size() < kMaxShownPlays &&
            std::none_of(e.shown_plays.begin(), e.shown_plays.end(),
                         [&](const auto& s) { return s.first == slot && s.second == name; })) {
            e.shown_plays.emplace_back(slot, std::string{name});
        }
        return;
    }
}

void Table::NoteCoveredPlay(std::uint64_t actor, std::string_view name, std::int32_t slot) {
    std::lock_guard lock(mutex_);
    if (!brain_on_ || name.empty()) {
        return;
    }
    for (auto& [bsa, e] : by_bsa_) {
        if (e.actor != actor || e.role != Role::copy || e.plain || e.released) {
            continue;
        }
        if (e.put_action && !e.own_action_ran && !e.put_continues && (slot != 0 || name == e.put_over)) {
            return;  // (the move before the put one: over)
        }
        e.refused_plays[slot] = std::string{name};
        return;
    }
}

void Table::GiveBackPlay(Entry& e, std::string_view name, std::uint64_t actor) {
    if (e.plain) {
        return;  // (the Mover's own replay, issue 157)
    }
    if (e.start_hold && !e.start_hold->capped && e.put_action && e.start_hold->slot == e.put_action->slot &&
        e.start_hold->verb != e.put_action->verb) {
        return;  // (Twinrova: her AI asks her held start again; the put move's play would land over it)
    }
    for (auto& [slot, play] : std::exchange(e.refused_plays, {})) {
        if (slot == 0) {
            e.given_play = play;  // (StillWatch: once more, or for the first time, if nothing follows)
        }
        if (std::find(e.shown_plays.begin(), e.shown_plays.end(), std::pair(slot, play)) != e.shown_plays.end()) {
            Note(std::string{name} + ": its own AI's last play '" + play + "' (slot " + std::to_string(slot) +
                 ") was refused while it was a copy, but its body showed the owner's in this move: not played again");
            continue;
        }
        Note(std::string{name} + ": its own AI waits on its play '" + play + "' (slot " + std::to_string(slot) +
             "), refused while it was a copy: given back");
        ++counts_.refused_plays_given;
        start_plays_.push_back({actor, play, slot, {}, true});
    }
}

bool Table::RunsOwnMoveWhenOurs(std::uint64_t actor) const {
    std::lock_guard lock(mutex_);
    if (!brain_on_) {
        return false;
    }
    const Entry* e = FindActor(actor);
    // fix-shield-nut-r3-0152: a plain enemy whose own AI answers our Link's returned shot too: an ask refused before that
    // would be played over its reaction.
    return e != nullptr && (!e->plain || steps_ < e->return_until);
}

bool Table::KeepsLinkAsAttacker(std::uint64_t actor) const {
    std::lock_guard lock(mutex_);
    const Entry* e = FindActor(actor);
    // Every boss keeps our Link (row 178: a puppet in its memory held its attacks; with boss turns every boss
    // fights only the Player of the game it runs in, and the server's turn aggro counts every player's hits).
    return e != nullptr && !e->plain;
}

void Table::SetClock(std::function<std::uint64_t()> now_ms) {
    std::lock_guard lock(mutex_);
    clock_ms_ = std::move(now_ms);
}

void Table::SetTurns(bool on) {
    std::lock_guard lock(mutex_);
    turns_ = on;
}

bool Table::TurnsOn() const {
    std::lock_guard lock(mutex_);
    return turns_;
}

void Table::SetTakeoverWatch(bool on) {
    std::lock_guard lock(mutex_);
    takeover_watch_ = on;
}

bool Table::TakeoverWatchOn() const {
    std::lock_guard lock(mutex_);
    return takeover_watch_;
}

void Table::SetHeldFromFirst(bool on) {
    std::lock_guard lock(mutex_);
    held_from_first_ = on;
}

bool Table::HeldFromFirstOn() const {
    std::lock_guard lock(mutex_);
    return held_from_first_;
}

void Table::SetMirror(bool on) {
    std::lock_guard lock(mutex_);
    mirror_ = on;
}

void Table::SetOurUnfit(std::string why) {
    std::lock_guard lock(mutex_);
    our_unfit_ = std::move(why);
}

void Table::SetUnfitGate(bool on) {
    std::lock_guard lock(mutex_);
    unfit_gate_ = on;
}

std::vector<std::uint64_t> Table::CopiesGatedIdle() const {
    std::lock_guard lock(mutex_);
    std::vector<std::uint64_t> out;
    for (const auto& [bsa, e] : by_bsa_) {
        if (e.role == Role::copy && e.mirror && e.unfit.Gated() && !e.death_on && !e.dying) {
            out.push_back(e.actor);
        }
    }
    return out;
}

Table::MirrorBossNow Table::MirrorBoss() const {
    std::lock_guard lock(mutex_);
    MirrorBossNow out;
    for (const auto& [bsa, e] : by_bsa_) {
        if (e.name == CoopBossMirror::kBoss) {
            out.here = true;
            out.dead = out.dead || e.death_on || e.dying;
        }
    }
    return out;
}

bool Table::MirrorOn() const {
    std::lock_guard lock(mutex_);
    return mirror_;
}

bool Table::Mirrors(std::string_view name) const {
    std::lock_guard lock(mutex_);
    return mirror_ && CoopBossMirror::MirrorsOwnLink(name);
}

bool Table::OutOfReach(std::uint64_t actor, const HitGuard& guard) const {
    std::lock_guard lock(mutex_);
    const Entry* e = FindActor(actor);
    return e != nullptr && !e->plain && !e->dying && e->role == Role::owner && guard.TakesNoHit();
}

std::optional<std::string> Table::OurBossMove(std::uint64_t actor) const {
    std::lock_guard lock(mutex_);
    const Entry* e = FindActor(actor);
    if (e == nullptr || e->plain || e->role != Role::owner) {
        return std::nullopt;
    }
    return e->hold_animation;
}

bool Table::FightsPlayerOnly(std::string_view name) {
    // Their brains run ExecutePhantomGanonMetaAI / ExecuteDungeonBossGanondorfMetaAI (Phantom Ganon runs both;
    // Ganondorf's fly module and moves are his too). Checked against every boss's AI files: the other bosses
    // pick their moves in their AI files only.
    return name == "Enemy_DungeonBoss_PhantomGanon" || name == "Enemy_DungeonBoss_Ganondorf";
}

std::optional<std::string> Table::PlayerOnlyBoss() const {
    std::lock_guard lock(mutex_);
    for (const auto& [bsa, e] : by_bsa_) {
        // Boss turns (review-charsel-0118 M1): with turns on EVERY boss fights the Player only. A boss whose own
        // perception picked a puppet never attacks (the attack permission is the Player's), so it would never reach
        // an attack end and never take a turn. Puppets unseen, each game's boss fights that game's own Link; the
        // turns hand it to each player in turn.
        if (!e.plain && !e.dying && (turns_ || FightsPlayerOnly(e.name))) {
            return e.name;
        }
    }
    return std::nullopt;
}

void Table::Fall(Entry& e, const Boss& b) {
    if (!b.position) {
        return;
    }
    const float y = (*b.position)[1];
    if (!e.start_y) {
        e.start_y = y;  // (its first sighting: the fight's start)
        e.start = *b.position;
        return;
    }
    const float below = *e.start_y - y;
    if (below <= kFallBelowStart) {
        e.fallen = false;  // (back in its room: a later fall counts again)
        if (e.fall_rechoices > 0 && ++e.fall_calm >= kFallCalmWalks) {
            e.fall_rechoices = 0;  // row 287: a calm stretch: the next falls are guarded as the first were
            e.fall_calm = 0;
        }
        return;
    }
    e.fall_calm = 0;
    if (b.role != Role::owner || e.dying || e.event_held || std::exchange(e.fallen, true)) {
        return;
    }
    ++counts_.owner_fell;
    if (e.fall_rechoices >= kMaxFallRechoices) {
        Note(b.name + ": fell " + std::to_string(static_cast<int>(below)) + " m below its fight start again: left");
        return;
    }
    ++e.fall_rechoices;
    e.rechoose = true;
    if (e.start && returns_.size() < kMaxWants) {
        returns_.emplace_back(e.actor, *e.start);
    }
    Note(b.name + ": fell " + std::to_string(static_cast<int>(below)) +
         " m below its fight start (row 178): put back at its fight start, its AI chooses again");
}

bool Table::TestMove(std::string_view name, std::int32_t verb) {
    std::lock_guard lock(mutex_);
    for (auto& [bsa, e] : by_bsa_) {
        // fix-phantom-ball-wrong-player-0152: a boss that was ours from the start has no own_node (a copy's only): the
        // node its own AI asks with, as KnockDown ('test verb ... no boss of ours by that name', pg-f424 24466).
        if (e.name != name || e.role != Role::owner || e.plain || e.dying || (e.own_node == 0 && e.owner_node == 0)) {
            continue;
        }
        AskMove(e, verb);
        if (e.own_node == 0) {
            e.restart_ask = OwnAsk{e.owner_node};
        }
        if (verb == addr::kInterruptWeakPointHit) {
            ArmKnock(e);  // fix-phantom-return-stall-0152: the lane's 'test verb ... 139' proves KnockDown's way
        }
        return true;
    }
    return false;
}

bool Table::KnockDown(std::uint64_t actor) {
    std::lock_guard lock(mutex_);
    Entry* e = FindActor(actor);
    if (e == nullptr || e->role != Role::owner || e->plain || e->dying || e->event_held) {
        return false;
    }
    const std::uint64_t node = e->owner_node != 0 ? e->owner_node : e->own_node;
    if (node == 0) {
        return false;
    }
    AskMove(*e, addr::kInterruptWeakPointHit);
    e->restart_ask = OwnAsk{node};
    ArmKnock(*e);
    return true;
}

std::string Table::KnockHolder(CoopPuppet::Guest& guest, std::uint64_t bsa, const Entry& e) const {
    // (the lock is held) What we know of the slot in the frame of a refused ask: its AI's last ask the wrap saw (held
    // by us, or given to the game), a request of ours the game took, and the verb the slot's record runs now.
    const std::int32_t slot = e.restart_action ? e.restart_action->slot : 0;
    std::string s = "slot " + std::to_string(slot) + " at step " + std::to_string(steps_) + " (armed at " +
                    std::to_string(e.knock_since) + "): ";
    const auto ask = e.game_asks.find(slot);
    if (ask == e.game_asks.end()) {
        s += "its AI asked nothing of it";
    } else {
        const bool held = e.knock_held_step != 0 && e.knock_held_step == ask->second.second;
        s += "its AI's last ask verb " + std::to_string(ask->second.first) + " at step " +
             std::to_string(ask->second.second) +
             (held ? " (held by us, not given to the game)"
                   : ask->second.second + 1 >= steps_ ? " (given to the game: the holder)" : " (given to the game)");
    }
    const auto ours = e.ours_took.find(slot);
    if (ours != e.ours_took.end()) {
        s += ", ours taken verb " + std::to_string(ours->second.verb) + " at step " + std::to_string(ours->second.step);
    } else {
        s += ", none of ours taken";
    }
    std::int32_t runs = 0;
    if (guest.Read(addr::ActionVerbAt(bsa, static_cast<std::size_t>(slot)), &runs, sizeof runs)) {
        s += ", the slot runs verb " + std::to_string(runs);
    }
    return s;
}

void Table::ArmKnock(Entry& e) {
    e.knock_node = e.restart_ask.node;  // fix-phantom-only-flies-r4-0152: his fall's repeats name the same node
    e.restart_unsent = true;
    e.knock_waits = true;
    e.knock_since = steps_;
    e.knock_busy = 0;
    e.knock_busy_step = ~std::uint64_t{0};
    e.knock_ai_held = false;
    e.knock_held_step = 0;
    e.knock_held_verb = 0;
    e.knock_asks = 0;
    e.knock_taken = 0;
    e.knock_fell = false;
    e.knock_fall_held = 0;
}

void Table::EndKnock(Entry& e) {
    e.knock_waits = false;
    e.knock_busy_step = ~std::uint64_t{0};
    e.knock_ai_held = false;
    e.knock_since = 0;
    e.knock_busy = 0;
    e.knock_taken = 0;
    e.knock_fell = false;
    e.knock_fall_held = 0;
}

void Table::AskMove(Entry& e, std::int32_t verb) {
    BossAction a;
    a.verb = verb;
    a.flags = static_cast<std::uint16_t>(addr::kReqStartOver);
    e.restart_ask = AskFor(e.own_asks, e.own_slot_asks, e.own_node, a).value_or(OwnAsk{e.own_node});
    e.restart_action = a;
    e.restart_unsent = false;
    e.restart_variant = {};
    e.restart_variant_places = {};
    e.restart_variant_kind = {};
}

std::vector<std::uint64_t> Table::TakeOwnWants() {
    std::lock_guard lock(mutex_);
    return std::exchange(wants_, {});
}

std::vector<std::uint64_t> Table::TakeOwnFinds() {
    std::lock_guard lock(mutex_);
    return std::exchange(finds_, {});
}

bool Table::RefuseBrain(Entry& e, std::int32_t verb, const char* what) {
    if (addr::BrainVerbSettable(verb)) {
        return false;
    }
    ++counts_.brain_refused;
    if (!std::exchange(e.refuse_noted, true)) {
        Note(e.name + ": brain verb " + std::to_string(verb) + " set refused: no node (" + what +
             "; its brain root would walk a node the game never built)");
    }
    return true;
}

void Table::NoteFind(const Entry& e) {
    // (mutex_ held by the wrap)
    if (finds_.size() < kMaxWants && std::find(finds_.begin(), finds_.end(), e.actor) == finds_.end()) {
        finds_.push_back(e.actor);
    }
}

std::vector<std::pair<std::uint64_t, coop::protocol::Vec3>> Table::TakeReturns() {
    std::lock_guard lock(mutex_);
    return std::exchange(returns_, {});
}

void Table::Record(Entry& e, std::variant<BossBrain, BossAction> what) {
    ++e.mine.seq;
    seq_high_ = std::max(seq_high_, e.mine.seq);  // row 524 (3.3)
    e.mine.recent.push_back(BossChange{e.mine.seq, std::move(what)});
    if (e.mine.recent.size() > coop::protocol::kMaxBossChanges) {
        e.mine.recent.erase(e.mine.recent.begin());
    }
    e.have_mine = true;
}

void Table::Resync(Entry& e, const BossBsa& state) {
    // The state now: the brain verb (skipped when the copy is so already,
    // see Step), then the last action asked. The game holds no "action now"
    // we could compare with, so the action is asked again (a joiner's copy, or
    // one whose own AI ran a move of its own, starts the owner's current move
    // over), except when it is the one we put in last and the copy's own AI
    // ran none since (row 149): its body runs that move already, and asking
    // it again started a long move (King Dodongo's roll) over after every
    // own time with no move of its own (a sword hit with no stun).
    e.due.clear();
    if (e.asking == Entry::Asking::due) {
        e.asking = Entry::Asking::none;  // (its asked change is gone: the call, if made, takes nothing out)
    }
    e.due.push_back({BossChange{state.seq, BossBrain{state.brain_verb, true}}, true});
    if (actions_on_ && state.action) {
        // Row 222 part 2: the same action in another variation (Twinrova's feint after an Ice: both by plug, no
        // places) is another move, asked again.
        std::optional<std::string> variant = ActionVariantOf(state, e.wanted_variants);
        const BossVariant* entry = ActionVariantEntry(state, e.wanted_variants);
        if (e.put_action && *e.put_action == *state.action && e.put_variant == variant && !e.own_action_ran) {
            ++counts_.moves_kept;  // (put_taken stays: B3's heal asks it again only when it was not taken)
        } else {
            e.put_taken = false;  // B3 (3.3): another move goes in; taken once the game says so
            Entry::Due d{BossChange{state.seq, *state.action}, true};
            d.variant = std::move(variant);
            if (entry != nullptr && d.variant && *d.variant == entry->name) {
                d.variant_places = entry->places;
            }
            if (entry != nullptr) {
                d.variant_kind = entry->kind;  // (row 222: the owner's places' kind)
                d.variant_seq = entry->seq;    // (NoteVariation: the owner's "sent" line)
            }
            e.due.push_back(std::move(d));
        }
    }
    e.queued_seq = state.seq;
    e.heal_tries = 0;  // B3 (3.3): the heal's count starts again
    e.heal_seq = state.seq;
    e.heal_step = steps_ + kHealSteps;
}

bool Table::CopyMakes(std::string_view maker) {
    if (maker.empty()) {
        return false;
    }
    std::lock_guard lock(mutex_);  // (waits: see the header, "The wraps")
    if (!brain_on_) {
        return false;
    }
    for (const auto& [bsa, e] : by_bsa_) {
        if (e.name == maker && e.role == Role::copy && e.wanted) {
            ++counts_.minions_stopped;
            return true;
        }
    }
    return false;
}

std::vector<std::uint64_t> Table::CopiesRunningOwn() const {
    std::lock_guard lock(mutex_);
    std::vector<std::uint64_t> out;
    if (!brain_on_) {
        return out;
    }
    for (const auto& [bsa, e] : by_bsa_) {
        if (e.role == Role::copy && OwnTime(e)) {
            out.push_back(e.actor);
        }
    }
    return out;
}

std::vector<std::uint64_t> Table::CopiesKeepingOwnKeys() const {
    std::vector<std::uint64_t> out = CopiesRunningOwn();
    for (const std::uint64_t held : CopiesHeldForParts()) {
        if (std::find(out.begin(), out.end(), held) == out.end()) {
            out.push_back(held);
        }
    }
    return out;
}

bool Table::CopyInOwnEvent(std::span<const std::string_view> names) const {
    std::lock_guard lock(mutex_);
    if (!brain_on_) {
        return false;
    }
    for (const auto& [bsa, e] : by_bsa_) {
        if (e.role == Role::copy && e.wanted && (e.event_held || steps_ < e.event_until) &&
            std::find(names.begin(), names.end(), e.name) != names.end()) {
            return true;
        }
    }
    return false;
}

std::vector<std::uint64_t> Table::CopiesInOwnEvent() const {
    std::lock_guard lock(mutex_);
    std::vector<std::uint64_t> out;
    if (!brain_on_) {
        return out;
    }
    for (const auto& [bsa, e] : by_bsa_) {
        if (e.actor != 0 && e.role == Role::copy && e.wanted && (e.event_held || steps_ < e.event_until)) {
            out.push_back(e.actor);
        }
    }
    return out;
}

std::vector<std::uint64_t> Table::CopiesLeavingPlace() const {
    std::lock_guard lock(mutex_);
    std::vector<std::uint64_t> out;
    if (!brain_on_) {
        return out;
    }
    for (const auto& [bsa, e] : by_bsa_) {
        if (e.role == Role::copy && LeavesPlace(e)) {
            out.push_back(e.actor);
        }
    }
    return out;
}

std::optional<BossBsa> Table::OwnerState(std::uint64_t actor) const {
    return OwnerState(actor, nullptr);
}

std::optional<BossBsa> Table::OwnerState(std::uint64_t actor, std::optional<BossVariants>* variants) const {
    std::lock_guard lock(mutex_);
    if (variants != nullptr) {
        variants->reset();
    }
    const Entry* e = FindActor(actor);
    if (e == nullptr || e->role != Role::owner || !e->have_mine) {
        return std::nullopt;
    }
    if (variants != nullptr) {
        // The names for its action changes still in recent, and (when older than recent) its action now's.
        const std::uint32_t front = e->mine.recent.empty() ? e->mine.seq + 1 : e->mine.recent.front().seq;
        BossVariants v;
        if (e->mine_action_variant && e->mine_action_variant->seq < front) {
            v.recent.push_back(*e->mine_action_variant);
        }
        for (const BossVariant& x : e->mine_variants) {
            if (x.seq >= front && x.seq <= e->mine.seq && (v.recent.empty() || x.seq > v.recent.back().seq)) {
                v.recent.push_back(x);
            }
        }
        if (v.recent.size() > coop::protocol::kMaxBossVariants) {
            v.recent.erase(v.recent.begin(),
                           v.recent.end() - static_cast<std::ptrdiff_t>(coop::protocol::kMaxBossVariants));
        }
        if (!v.recent.empty()) {
            *variants = std::move(v);
        }
    }
    return e->mine;
}

void Table::Receive(std::uint64_t actor, const BossBsa& sent, const std::optional<BossVariants>& sent_variants,
                    std::uint64_t state_us) {
    std::lock_guard lock(mutex_);
    if (!brain_on_) {
        return;
    }
    Entry* e = FindActor(actor);
    if (e == nullptr || e->role != Role::copy) {
        return;
    }
    if (e->mirror) {
        // design-150-darklink-mirror-0141: the owner's Dark Link is another fight; nothing of it is put in (no
        // wanted, no queue, no resync, no held-first, no put-back). Its life is the Life step's (HeldLifeStep).
        ++counts_.mirror_states_dropped;
        return;
    }
    bool first = !e->wanted;
    bool restarted = false;  // row 524 (3.3): the owner's seq went back for good
    if (!first && sent.seq <= e->wanted->seq) {
        // The same state again (every sample carries it), or an older sample after a newer one. Row 524 (3.3): the
        // owner's seq never goes back within its game (its Table's seq_high_, also when its entry is made again); a
        // new owner is seen in Publish, which makes the next state a first one. An owner whose game started again
        // (same player, seq from 0) sends only lower ones: kSeqBackStates of them in a row are taken as a first.
        if (sent.seq == e->wanted->seq || ++e->seq_back < kSeqBackStates) {
            return;
        }
        ++counts_.seq_restarts;
        Note(e->name + ": the owner's seq started again (" + std::to_string(e->wanted->seq) + " -> " +
             std::to_string(sent.seq) + "): from its state now");
        e->queued_seq = 0;
        restarted = true;
    }
    e->seq_back = 0;
    BossBsa state = sent;
    std::optional<BossVariants> variants = sent_variants;
    const bool lod_now = state.action && state.action->verb == addr::kVerbModelOnlyLod;
    WithoutLodMove(state, variants, e->wanted, e->wanted_variants);
    if (first && e->handover) {
        // Twinrova hand-over: the new owner's first state goes on from the chain we held: its changes after our
        // newest are made in order (the old owner's still queued here stay); else a resync as before.
        if (ContinuesChain(*e->handover, state)) {
            first = false;
            e->queued_seq = e->handover->seq;
            Note(e->name + ": the new owner goes on from seq " + std::to_string(e->handover->seq) +
                 ": its changes after it are made in order");
        }
        e->handover.reset();
    }
    e->wanted = state;
    e->wanted_variants = variants;
    // The changes after the newest one queued here, in the owner's order.
    // All of them are held when the oldest held is at most the one after ours.
    const auto next = std::find_if(state.recent.begin(), state.recent.end(),
                                   [&](const BossChange& c) { return c.seq > e->queued_seq; });
    const bool joined = !state.recent.empty() && state.recent.front().seq <= e->queued_seq + 1;
    if (first || restarted || !joined) {
        // First state (of this owner), its game started again, or more missed than a sample holds:
        // from the state now.
        if (!first && !restarted) {
            ++counts_.resyncs;
            Note(e->name + ": started again from the owner's state (seq " + std::to_string(state.seq) + ")");
        }
        counts_.lod_moves_dropped += lod_now ? 1 : 0;
        Resync(*e, state);
    } else {
        for (auto it = next; it != state.recent.end(); ++it) {
            if (!actions_on_ && std::holds_alternative<BossAction>(it->what)) {
                continue;
            }
            if (const auto* a = std::get_if<BossAction>(&it->what); a != nullptr && a->verb == addr::kVerbModelOnlyLod) {
                ++counts_.lod_moves_dropped;  // fix-enemy-verb233-cause-0153: its game's own (an older owner sends it)
                continue;
            }
            Entry::Due d{*it, false};
            if (std::holds_alternative<BossAction>(it->what)) {
                d.variant = VariantOf(variants, it->seq);  // row 222 part 2: the owner's variation of this move
                if (variants) {
                    for (const BossVariant& x : variants->recent) {
                        if (x.seq == it->seq) {
                            d.variant_places = x.places;  // row 222: a named ask's places (it aims as the owner's)
                            d.variant_kind = x.kind;      // row 222: and its places' kind (KindFor)
                        }
                    }
                }
            }
            e->due.push_back(std::move(d));
        }
        e->queued_seq = state.seq;
    }
    for (Entry::Due& d : e->due) {
        if (d.state_us == 0) {
            d.state_us = state_us;  // P7 (HitStep)
        }
    }
    e->drift = 0;
    e->drift_fixes = 0;
    e->zero_steps = 0;  // row 523 (3.2)
    if (first) {
        Note(e->name + ": the owner's verbs came (brain " + std::to_string(state.brain_verb) +
             "): the copy's own brain is skipped from now");
        if (!e->held_noted) {
            // enemy-sync phase 2 (once per copy): held from here, also when the owner has changed nothing yet.
            e->held_noted = true;
            ++counts_.held_first;
            Note(e->name + ": held from the owner's first state (seq " + std::to_string(state.seq) + ", brain " +
                 std::to_string(state.brain_verb) + ")");
        }
    }
}

void Table::OldTargetWatch(CoopPuppet::Guest& guest, Entry& e, std::int32_t brain) {
    const bool enemy = e.plain && e.fought && brain == kBrainWander && !RestsInWander(e.name);
    // fix-flare-lizalfos-takeover-wait-0152: a boss too, in the wait only a new target ends: natively it leaves it in the
    // frame it finds one, so a player who stays in its slot 0 there was found by a search whose wake was never made (as a
    // copy, or in our event). Also when nobody saw its fight here.
    const bool boss = !e.plain && !e.mirror && WaitsForTarget(e.name, brain) && !e.event_held && !NotBegun(e.name) &&
                      !coop::protocol::anim::IsPreBattle(e.seen_animation);
    if ((!enemy && !boss) || e.dying || e.released || e.actor == 0) {
        e.wander_since = e.old_target_since = 0;
        e.wander_said = false;
        return;
    }
    if (e.wander_since == 0) {
        e.wander_since = steps_;
    }
    namespace A = CoopBossWatch::aim_addr;
    const auto read = [&guest](std::uint64_t at, void* out, std::size_t size) { return guest.Read(at, out, size); };
    const auto target = CoopBossWatch::SlotZeroActor(e.actor, read);
    std::uint64_t table = 0, slots = 0;
    std::uint8_t side = 0;
    const bool player = target && *target != 0 && read(e.actor + A::kActorComponents, &table, 8) &&
                        read(table + A::kComponentTarget, &slots, 8) &&
                        read(slots + A::kSlots + A::kSlotAffiliation, &side, 1) && side == A::kAffiliationPlayer;
    if (!player) {
        e.old_target_since = 0;
        if (enemy && steps_ - e.wander_since >= kLongWanderSteps && !std::exchange(e.wander_said, true)) {
            Note(e.name + " " + Hex(e.actor) + ": waits " + std::to_string(kLongWanderSteps / 60) +
                 " s where its fight ended (brain " + std::to_string(brain) + "), its target slot 0 " +
                 (!target ? "not read" : *target == 0 ? "empty" : "no player (side " + std::to_string(side) + ")") +
                 ": left to its own search");
        }
        return;
    }
    if (e.old_target_since == 0) {
        e.old_target_since = steps_;
    }
    if (steps_ - e.old_target_since < kOldTargetSteps || e.rechoose ||
        (e.old_target_woken != 0 && steps_ - e.old_target_woken < kOldTargetAgainSteps)) {
        return;
    }
    e.old_target_woken = steps_;
    e.old_target_since = 0;
    e.rechoose = true;
    e.wake_due = enemy;
    e.fought = true;  // (a boss: Step sets its fight verb, LostFight)
    ++counts_.old_target_wakes;
    Note(e.name + " " + Hex(e.actor) + ": waits where its fight ended (brain " + std::to_string(brain) +
         ") with a player still its target (" + Hex(*target) + "), who is never new to its search: its fight verb is set");
}

bool Table::StepOne(CoopPuppet::Guest& guest, std::uint64_t bsa, Entry& e, std::uint64_t main_base,
                    std::optional<CoopPuppet::Call>& call) {
    // The own asks follow the brain verb the game itself says (also one its own AI or an event set): a request of
    // its AI's may be put off by the game (main+0x6733b0 keeps it at +0x2c), so the request alone says nothing.
    std::int32_t now = 0;
    const bool read = guest.Read(bsa + addr::kBsaBrainVerb, &now, sizeof now);
    if (read) {
        e.read_brain = now;  // bsc-watch (CopyBrainVerbs): this read, kept
        e.fought = now != 0 && (e.fought || IsBegunBrain(e.name, now));  // (0: its brain starts again, its fight too)
        SwitchOwnAsks(e, now);
        NoteRide(guest, e, now);
    }
    std::int32_t slot0 = 0;
    e.floor_due = read && ShownByAppear(e.name) && !e.dying && !e.event_held &&
                  guest.Read(addr::ActionVerbAt(bsa, 0), &slot0, sizeof slot0) && FloorBodyDue(e.name, now, slot0);
    if (e.start_hold && steps_ - e.start_hold->asked > kOwnStartLapseSteps) {
        EndStartHold(e, "its AI asks it no more");
    }
    if (e.role == Role::owner) {
        MorphaRide(guest, bsa, e);  // (before any choice of its AI's below)
        if (ShownByAppear(e.name)) {  // (Phantom Ganon: StillWatch's RidesByMove)
            std::int32_t move = 0;
            e.phantom_verb =
                guest.Read(addr::ActionVerbAt(bsa, 0), &move, sizeof move) ? std::optional(move) : std::nullopt;
        }
        // What we send as the brain now is what our game's boss is in
        // (also right after we took the boss over from a copy).
        // Not during our event: its verbs are the cutscene's; once it is
        // over the verb it left goes out as a change.
        const std::int32_t own = now;
        if (e.event_held && e.given_hit) {
            e.given_hit = steps_;  // (its answer is looked at once the event is over: its time runs from there)
        }
        if (!e.event_held && read) {
            e.mine.brain_verb = own;
            if (held_from_first_ && !e.have_mine && !e.dying) {
                // enemy-sync phase 2: its state now goes out from this step (OwnerState), with no change kept yet
                // (its seq now, nothing recent: 0 on a fresh table; row 524: above every seq we sent when the entry
                // is made again): every copy is held from the owner's first sample (Receive's resync puts this brain
                // verb, skipped when it is so already) instead of running its own AI until our enemy's first change.
                // Its next change (seq now + 1) joins on in order.
                e.have_mine = true;
                ++counts_.owner_state_now;
            }
            if (std::exchange(e.record_after_event, false)) {
                Record(e, BossBrain{own, true});
                ++counts_.owner_brain;
            }
            if (!e.own_late.empty() && !e.dying && e.late_busy_step == steps_) {
                return false;  // (its late move was answered busy this step: next frame, still before the rest)
            }
            if (!e.own_late.empty() && !e.dying && LateHeld(guest, bsa, e)) {
                return false;  // (its slot took a request before its last update: asked once it updates)
            }
            if (!e.own_late.empty() && !e.dying) {
                // design-enemy-sync phase 6 (Publish's from_hit): made ours soon after our own hit or stun on it,
                // the asks its AI made since are made now, as ours (the wraps keep them: every copy gets them).
                bool made = false;
                auto c = Ask(guest, e, bsa, e.own_late.front(), main_base, &made);
                if (made && !c) {
                    e.own_late.pop_front();  // (nothing to call: dropped)
                } else if (made) {
                    e.asking = Entry::Asking::late;  // out of own_late once the call is made
                    pending_ = Pending::late;
                    pending_bsa_ = bsa;
                }
                if (c) {
                    call = std::move(c);
                    return true;
                }
            }
            if (!e.dying && AfterAttackDue(e)) {
                // fix-twinrova-hostquit-koume-hangs-0144 F1: her after-attack verb in slot 0 (row 178's put path,
                // our caller's call: every copy follows), changed 1 first and 0 after, as her own sequence asks it.
                if (block_ == 0) {
                    if (allocating_) {
                        call.reset();
                        return true;
                    }
                    CoopPuppet::Call c;
                    c.function = main_base + addr::kMalloc;
                    c.x[0] = addr::kBlockSize;
                    allocating_ = true;
                    pending_ = Pending::malloc;
                    call = std::move(c);
                    return true;
                }
                BossAction put;
                put.slot = 0;
                put.verb = kSisterAfterAttackVerb;
                put.changed = e.after_attack_first == 0;
                const OwnAsk ask = AskFor(e.own_asks, e.own_slot_asks, e.own_node, put).value_or(OwnAsk{e.own_node});
                const Request r = RequestFromAction(put, ask, KindFor(std::nullopt, e.own_asks, put));
                if (guest.Write(block_, r.data(), r.size())) {
                    CoopPuppet::Call c;
                    c.function = main_base + addr::kRequestActionVerb;
                    c.x[0] = bsa;
                    c.x[1] = block_;
                    c.x[2] = put.changed ? 1 : 0;
                    pending_ = Pending::after_attack;
                    pending_bsa_ = bsa;
                    call = std::move(c);
                    return true;
                }
                e.after_attack_at = 0;  // (a block it cannot write: her re-choice as before)
            }
            if (e.restart_action && !e.dying && !e.knock_waits && SlotStopped(guest, bsa, e.restart_action->slot)) {
                // fix-enemy-late-move-busy-r2-0152: the same hold for its move started over: asked once, so a busy
                // answer lost it. (A knock-down waits by its own rule, kKnockAskSteps.)
                return false;
            }
            if (e.restart_action && !e.dying && !(e.knock_waits && e.knock_busy_step == steps_)) {
                // (fix-phantom-return-fall-r2-0152: a knock-down answered busy this step waits for the next frame.)
                // Row 178: the move it was in as a copy, started over as ours (Publish). Our caller's call: the
                // wrap keeps it as any ask of ours (kReqStartOver with it), so every copy starts it over too.
                if (block_ == 0) {
                    if (allocating_) {
                        call.reset();
                        return true;
                    }
                    CoopPuppet::Call c;
                    c.function = main_base + addr::kMalloc;
                    c.x[0] = addr::kBlockSize;
                    allocating_ = true;
                    pending_ = Pending::malloc;
                    call = std::move(c);
                    return true;
                }
                OwnAsk ask = e.restart_ask;
                if (WithVariant(guest, e.restart_variant, ask)) {  // row 222 part 2: the variation it ran as a copy
                    call = PoolCall(main_base);  // (a new name pool first; asked again after it)
                    return true;
                }
                // Row 222 (review-01112-h): a named ask restarts with its places, as it was put in (StepOne).
                BossAction again = *e.restart_action;
                if (ask.named &&
                    std::none_of(again.places.begin(), again.places.end(), [](const auto& p) { return p.has_value(); })) {
                    again.places = e.restart_variant_places;
                }
                const Request r =
                    RequestFromAction(again, ask, KindFor(e.restart_variant_kind, e.own_asks, again));
                if (guest.Write(block_, r.data(), r.size())) {
                    CoopPuppet::Call c;
                    c.function = main_base + addr::kRequestActionVerb;
                    c.x[0] = bsa;
                    c.x[1] = block_;
                    c.x[2] = 1;
                    pending_ = Pending::restart;
                    pending_bsa_ = bsa;
                    call = std::move(c);
                    return true;
                }
                e.restart_action.reset();  // (a block it cannot write: its AI chooses again instead)
                e.rechoose = true;
            }
            if (e.given_hit && (own == kBrainGivenAnswer || steps_ - *e.given_hit > kGivenHitSteps)) {
                e.given_hit.reset();  // (answered: by his wait phase, his own hit reaction or below)
            }
            if (e.given_hit && !e.dying && own != kBrainGivenWait && addr::BrainVerbSettable(own) &&
                e.seen_animation.find("Paralysis_Start") == std::string::npos &&
                e.seen_animation.find("SmallHit") == std::string::npos &&
                std::any_of(kGivenAnswers.begin(), kGivenAnswers.end(), [&](std::string_view key) {
                    return CoopBrainState::ActorBool(guest, e.actor, key).value_or(false);
                })) {
                // fix-brothers-guest-hit-lost-0152 (NoteGivenHit). Our caller's call, as the re-choice below: every
                // copy does the same. (Really hit just now too: the end of that reaction makes the same change.)
                CoopPuppet::Call c;
                c.function = main_base + addr::kSetBrainVerb;
                c.x[0] = bsa;
                c.x[1] = static_cast<std::uint32_t>(kBrainGivenAnswer);
                c.x[2] = 1;
                c.x[3] = 0;  // (the asking node: not read by the function)
                pending_ = Pending::given;
                pending_bsa_ = bsa;
                call = std::move(c);
                return true;
            }
            if (e.stand_due && !e.dying) {
                // design-boss-softlocks-0144 P3 (ThroneWatch): its Sit's end, as its own brain sets it. Still due
                // until the call is made (Pending::rechoose's answer): a call the frame could not make is asked again.
                pending_stand_ = true;
                CoopPuppet::Call c;
                c.function = main_base + addr::kSetBrainVerb;
                c.x[0] = bsa;
                c.x[1] = static_cast<std::uint32_t>(kThroneStandVerb);
                c.x[2] = 1;
                c.x[3] = 0;  // (the asking node: not read by the function)
                pending_ = Pending::rechoose;
                pending_bsa_ = bsa;
                call = std::move(c);
                return true;
            }
            bool fight = false;  // meg-wipe-0153: her fight goes in now, after her way home
            if (e.home_until != 0 && read && !e.dying) {
                // Judged at its step only: the game may put a brain verb off, so 12 read right after says nothing.
                const bool now_due = steps_ >= e.home_until;
                if (own == kMegHomeVerb) {
                    e.rechoose = fight = now_due;  // (a re-choice asked meanwhile: her fight comes anyway)
                } else if (now_due) {
                    e.home_until = 0;  // (she left it by herself)
                }
            }
            // fix-meg-no-start-0152: home with no fight and no way out of it (IsMegHomeIdle): her start wait.
            std::int32_t move = 0;
            if (e.home_until == 0 && read && !e.dying && !e.event_held && IsMegHomeIdle(e.name, own, kMegHomeMove) &&
                guest.Read(addr::ActionVerbAt(bsa, 0), &move, sizeof move) && IsMegHomeIdle(e.name, own, move)) {
                if (e.home_idle_since == 0) {
                    e.home_idle_since = steps_;
                } else if (steps_ - e.home_idle_since >= kMegHomeIdleSteps) {
                    e.rechoose = e.home_wait = true;
                }
            } else {
                e.home_idle_since = 0;
                if (std::exchange(e.home_wait, false)) {
                    e.rechoose = false;  // (she left it before it was asked: set in her fight, it would send her home)
                }
            }
            OldTargetWatch(guest, e, own);
            if (e.rechoose && !e.dying && steps_ >= e.unlock_until && e.after_attack_at == 0 &&
                (!read || RefuseBrain(e, own, "set again when made ours"))) {
                // rca-brain-root-null-c9a58-0144: the verb it is in, unread or with no node (0: its brain not started),
                // is not set again: an unread one waits a frame, one with no node is left to its own AI.
                if (read) {
                    e.rechoose = false;
                    e.wake_due = false;
                }
            } else if (e.rechoose && !e.dying && steps_ >= e.unlock_until && e.after_attack_at == 0) {
                // Row 149: the brain verb it is in, set again (force) through the game's own function. Our
                // caller's call: the wrap keeps it as any change of ours, so every copy does the same.
                // fix-pr-511-handover-r3-0152: never its wait for a new target once it fights (LostFight): set again, it
                // starts nothing. The verb its own brain sets when it finds one.
                const bool lost = !e.home_wait && LostFight(e, own, e.seen_animation);
                // fix-scrub-brother-stays-down-0152: a plain enemy still waiting: its skipped wake instead (the verb it is
                // in, set again, enters no phase: its search never finds the target it already has).
                const bool wake = e.wake_due && IsWaitBrain(own);
                e.wake_due = wake;  // (it left its wait by itself: nothing to make)
                const std::int32_t verb = e.home_wait ? kBrainWait  // (fix-meg-no-start-0152)
                                          : lost  ? *FightBrainOf(e.name)
                                          : wake  ? kBrainLandBattle
                                          : fight ? kMegFightVerb  // (meg-wipe-0153)
                                                  : RechooseVerb(e.name, own);
                if (lost) {
                    ++counts_.fight_put_back;
                    Note(e.name + ": brain " + std::to_string(verb) + " set, not its wait " + std::to_string(own) +
                         " again: that one ends only on a new target");
                }
                CoopPuppet::Call c;
                c.function = main_base + addr::kSetBrainVerb;
                c.x[0] = bsa;
                pending_verb_ = verb;  // (meg-wipe-0153: its answer tells her way home from her fight)
                c.x[1] = static_cast<std::uint32_t>(verb);
                c.x[2] = 1;
                c.x[3] = 0;  // (the asking node: not read by the function)
                pending_ = Pending::rechoose;
                pending_bsa_ = bsa;
                call = std::move(c);
                return true;
            }
        }
        return false;
    }
    if (!e.wanted) {
        return false;
    }
    const bool hit_waits = HitStep(e);  // design-boss-copies-0152 P7
    if (!e.awake) {
        // build-enemy-copy-asleep-0145 (rca-enemy-watch-pairs-0145 plan A): our game does not update it (asleep, actor
        // state 6, ~25 m or more from our Link; fix-enemy-verb233-cause-0153: or a far model, CopyAwake): its slot records keep the took-request bit, every ask is answered
        // busy. Nothing is asked (no owner's change, heal, drift or zero fix, no late own ask); the owner's changes
        // are dropped, and the owner's state now is put once when it wakes.
        CopyAsleep(e);
        return false;
    }
    if (std::exchange(e.slept, false)) {
        // Its wake: the owner's state now (brain verb, its move in the owner's variation and places), once, so it
        // never starts a move its owner left while it slept. The heal asks the kept move again if it was not taken.
        // review-0144-hl: put_taken stays as it was before it slept (nothing was asked meanwhile): a move it took is
        // not asked again (no restart of a running or finished attack, none per wake when it flips asleep/awake at
        // the range edge).
        Resync(e, *e.wanted);
        const BossBsa& state = *e.wanted;
        if (actions_on_ && state.action && !e.put_taken &&
            !(e.put_action && SlotRuns(guest, bsa, e.put_action->slot, e.put_action->verb, e.put_variant)) &&
            std::none_of(e.due.begin(), e.due.end(),
                         [](const Entry::Due& x) { return std::holds_alternative<BossAction>(x.change.what); })) {
            // Resync kept the move put in before it slept, and it was not taken (answered busy: its game had stopped
            // updating it) and its slot does not run it: asked again at once, as the heal builds it (the owner's
            // variation and places).
            QueueMoveNow(e);
        }
        ++counts_.wake_resyncs;
        Stream(e, "awake in our game: the owner's state now (seq " + std::to_string(e.wanted->seq) + ")");
    }
    if (OwnTime(e)) {
        // Our event or our hit: the copy's own changes run; the ones it
        // made a moment before we knew are made now, late.
        e.show = Entry::Show::off;  // fix-phantom-guest-invisible-0152: his brain hides him after an event (its [71])
        e.stun_on.reset();  // (its own time: the owner's state is put in anew after it)
        e.shown = false;
        e.held = true;
        e.drift = 0;
        // (answered busy this step: next frame; its slot held since before its last update: once it updates)
        if (!e.own_late.empty() && e.late_busy_step != steps_ && !LateHeld(guest, bsa, e)) {
            bool made = false;
            auto c = Ask(guest, e, bsa, e.own_late.front(), main_base, &made);
            if (made && !c) {
                e.own_late.pop_front();  // (nothing to call: dropped)
            } else if (made) {
                e.asking = Entry::Asking::late;  // out of own_late once the call is made
                pending_ = Pending::late;
                pending_bsa_ = bsa;
            }
            if (c) {
                call = std::move(c);
                return true;
            }
        }
        return false;
    }
    if (std::exchange(e.held, false)) {
        // Its own time is over: from the owner's state now.
        e.own_late.clear();
        if (e.asking == Entry::Asking::late) {
            e.asking = Entry::Asking::none;
        }
        Resync(e, *e.wanted);
        Note(e.name + ": the copy takes the owner's state again");
    }
    if (hit_waits) {
        return false;  // P7: it plays its own reaction to our hit; the owner's changes wait for the owner's, in order
    }
    if (HoldsForParts(e, read, now)) {
        // fix-discord-u16-b1: a part of it is dying here: the owner's changes (its next phase) wait, kept in order.
        return false;
    }
    const bool zero = read && now == 0 && e.wanted->brain_verb != 0 && e.due.empty() && !e.dying && !e.released;
    if (!zero) {
        e.zero_steps = 0;
    } else if (std::exchange(e.zero_step, steps_) != steps_ && ++e.zero_steps >= kZeroSteps &&
               e.drift_fixes < kMaxDriftFixes) {
        // Row 523 (3.2): verb 0 (None) on kZeroSteps steps in a row: its brain root would take a node the game never
        // built. The owner's verb is put now, not after kDriftSteps (it counts with the drift rule's put-backs).
        e.zero_steps = 0;
        e.drift = 0;
        ++counts_.zero_fixes;
        ++counts_.drift_fixes;
        ++e.put_backs;
        if (++e.drift_fixes == kMaxDriftFixes) {
            Note(e.name + ": brain verb " + std::to_string(e.wanted->brain_verb) +
                 " put back " + std::to_string(kMaxDriftFixes) + " times, refused: left until the owner's next state");
        }
        e.due.push_back({BossChange{e.wanted->seq, BossBrain{e.wanted->brain_verb, true}}, true});  // (made below)
    }
    bool resynced = false;  // B3 (3.3): a copy with no node starts from the owner's state now at most once a step
    while (!e.due.empty()) {
        Entry::Due& d = e.due.front();
        if (const auto* brain = std::get_if<BossBrain>(&d.change.what)) {
            if (!std::exchange(d.counted, true)) {
                ++counts_.brain_came;
            }
            if ((d.resync || d.part_held) && read && now == brain->verb) {
                // fix-discord-u16-b1-3: also one held for a dying part that its own game took meanwhile (forced
                // again, its phase would start a second time: another wave of jellyfish).
                ++counts_.brain_already;
                if (d.part_held) {
                    ++counts_.part_held_already;
                }
                e.due.pop_front();  // already so
                continue;
            }
            if (RefuseBrain(e, brain->verb, d.resync ? "the owner's state" : "the owner's change")) {
                e.due.pop_front();  // (its verb stays; the owner's next one is put)
                continue;
            }
            if (!read || now != brain->verb) {
                e.own_wake = false;  // (it enters another phase: what its brain found in the last one is over)
            }
            CoopPuppet::Call c;
            c.function = main_base + addr::kSetBrainVerb;
            c.x[0] = bsa;
            c.x[1] = static_cast<std::uint32_t>(brain->verb);
            c.x[2] = 1;  // force: the change is the owner's, already decided
            c.x[3] = 0;  // (the asking node: not read by the function)
            c.copy_game = true;
            e.asking = Entry::Asking::due;  // out of due once the call is made
            pending_ = Pending::brain;
            pending_bsa_ = bsa;
            call = std::move(c);
            return true;
        }
        const BossAction& action = std::get<BossAction>(d.change.what);
        if (e.busy_step == steps_) {
            break;  // row 211: its slot is busy this frame: asked again next frame
        }
        if (e.stun_on && e.stun_hides && action.slot == 0 && action.verb == kPaintingRunVerb) {
            break;  // fix-phantom-ganon-paintings-0153: he is not hidden here yet (HidesLate; StunStep ends the wait)
        }
        if (!action.changed) {
            // Row 222: its own AI runs this move now (asked it within kOwnMoveSteps): the owner's repeat is left out.
            const auto own = e.own_moves.find(action.slot);
            if (own != e.own_moves.end() && own->second.first == action.verb &&
                steps_ - own->second.second <= kOwnMoveSteps) {
                ++counts_.owner_move_left;
                e.due.pop_front();
                continue;
            }
        }
        if (e.put_action && e.put_taken && !e.own_action_ran && IsRepeat(*e.put_action, e.put_variant, action, d.variant)) {
            // B3 (design-b3-skulltula 3.3): the owner's repeat of the move the game took here (an older owner still
            // sends them): not a change, its body runs that move already.
            ++counts_.owner_repeat_left;
            e.due.pop_front();
            continue;
        }
        if (e.own_node == 0) {
            // B3 (3.3): its own AI has named no node yet: the changes would only queue up behind this one, so a
            // queue holding an action change is the owner's state now (as a joiner's): the brain verb goes in at
            // once (no node needed), the action waits for the node. Never a backlog of old moves.
            if (!resynced && e.due.size() > 2 &&
                std::any_of(e.due.begin(), e.due.end(),
                            [](const Entry::Due& x) { return std::holds_alternative<BossAction>(x.change.what); })) {
                resynced = true;
                Resync(e, *e.wanted);
                continue;
            }
            // design-copy-no-node-ask-0142: within the grace from its first wait its AI may still name one (asked
            // again next frame; the changes after it wait too). After it, the move goes in with node 0 (below), as
            // the game's own node-less ask (main+0xc3290): a resting kind (a hanging Skulltula) asks nothing.
            if (!e.wait_since) {
                e.wait_since = steps_;
            }
            if (steps_ - *e.wait_since < kNoNodeGraceSteps) {
                ++counts_.action_waiting;
                break;
            }
        }
        if (block_ == 0) {
            if (allocating_) {
                call.reset();  // (the block is being asked: nothing more this frame)
                return true;
            }
            CoopPuppet::Call c;
            c.function = main_base + addr::kMalloc;
            c.x[0] = addr::kBlockSize;
            allocating_ = true;
            pending_ = Pending::malloc;
            call = std::move(c);
            return true;
        }
        // Row 222: through a node whose own choice is not another variation of this move (OwnVariants).
        AskRule rule = AskRule::last;
        const std::optional<OwnAsk> asked =
            AskFor(e.own_asks, e.own_slot_asks, e.own_node, action, e.own_variants, d.variant, &rule);
        OwnAsk ask = asked.value_or(OwnAsk{e.own_node});
        const bool moved = d.variant && asked && e.own_asks.contains({action.slot, action.verb}) &&
                           rule != AskRule::own && rule != AskRule::all_conflict;
        // Row 222 part 2: the owner's variation of this move (its plug name, or plain), not our own AI's last.
        if (WithVariant(guest, d.variant, ask)) {
            call = PoolCall(main_base);  // (a new name pool first; this change is asked again after it)
            return true;
        }
        // Row 222: a named ask goes in with the owner's places (Twinrova's 'Ice' aims at the Link the owner's did).
        BossAction put = action;
        if (ask.named && std::none_of(put.places.begin(), put.places.end(), [](const auto& p) { return p.has_value(); })) {
            put.places = d.variant_places;
        }
        const Request r = RequestFromAction(put, ask, KindFor(d.variant_kind, e.own_asks, action));
        if (!guest.Write(block_, r.data(), r.size())) {
            break;
        }
        e.show_ask = ask;  // fix-phantom-guest-invisible-0152: his Appear's repeats name what its start named
        if (ask.node == addr::kNoNode) {
            ++counts_.action_no_node;
            if (!std::exchange(e.no_node_noted, true)) {
                Note(e.name + ": its own AI named no node: asked as the game's node-less ask");
            }
        }
        if (action.changed && moved) {
            ++counts_.variant_node_moved;
        }
        if (action.changed && rule == AskRule::all_conflict) {
            ++counts_.variant_node_conflict;
        }
        Stream(e, "owner's put in: slot " + std::to_string(action.slot) + " verb " + std::to_string(action.verb) +
                      " (changed " + std::to_string(action.changed ? 1 : 0) + ", node " + Hex(ask.node) +
                      (ask.node == addr::kNoNode ? " the game's node-less ask: " : ": ") +
                      std::string(AskRuleName(rule)) +
                      (!d.variant           ? std::string(r[addr::kReqHasPlug] == 1 ? ", our plug)" : ")")
                       : d.variant->empty() ? std::string(", the owner's: plain)")
                                            : ", the owner's: '" + *d.variant + "')"));
        CoopPuppet::Call c;
        c.function = main_base + addr::kRequestActionVerb;
        c.x[0] = bsa;
        c.x[1] = block_;
        c.x[2] = action.changed ? 1 : 0;
        c.copy_game = true;
        e.asking = Entry::Asking::due;  // out of due once the call is made
        pending_ = Pending::action;
        pending_bsa_ = bsa;
        call = std::move(c);
        return true;
    }
    if (ShowStep(guest, bsa, e, main_base, call)) {
        return true;
    }
    if (StunStep(guest, bsa, e, main_base, call)) {
        return true;
    }
    const bool put_now = e.due.empty() && actions_on_ && e.wanted->action && e.put_action &&
                         *e.put_action == *e.wanted->action;
    if (e.lod_ran && (put_now || !OwnerMainMove(e)) && LodRan(guest, bsa, e)) {
        // fix-enemy-verb233-cause-0153: its slot holds its game's far-distance move: nothing to judge or heal yet.
    } else if (put_now && !e.put_taken) {
        // B3 (design-b3-skulltula 3.3): the owner's move was put in but not taken (a busy slot, a refusal) and no
        // change came after it (the owner's repeats are not sent any more): asked again every kHealSteps frames, at
        // most kHealTries times per owner's state; then left until its next change.
        if (e.heal_seq != e.wanted->seq) {
            e.heal_seq = e.wanted->seq;
            e.heal_tries = 0;
            e.heal_step = steps_ + kHealSteps;
            e.heal_held_verb = -1;
            e.heal_waiting = false;
        }
        const auto own = e.own_moves.find(e.put_action->slot);
        if (own != e.own_moves.end() && own->second.first == e.put_action->verb &&
            steps_ - own->second.second <= kOwnMoveSteps) {
            // fix-enemy-move-not-taken-0141: its own AI asks this move on (own_moves: only asks that match put_action
            // and its variation, which the game runs): the copy is in the owner's move, nothing to heal.
            e.put_taken = true;
            ++counts_.heal_own_runs;
        } else if (e.busy_step != steps_ &&
                   SlotRuns(guest, bsa, e.put_action->slot, e.put_action->verb, e.put_variant)) {
            // fix-enemy-move-heal-giveup-0141: the game's record says its slot runs this verb (whatever request put it
            // there, one our wraps saw or not): the copy is in the owner's move, nothing to heal. Not in a step whose
            // ask was answered busy: +0x54 still holds the verb from before the request that took the slot.
            e.put_taken = true;
            ++counts_.heal_slot_runs;
        } else if ((e.heal_tries == kHealTries || (e.heal_tries < kHealTries && steps_ >= e.heal_step)) &&
                   HealHeld(guest, bsa, e)) {
            // fix-enemy-move-heal-residual-0142: the move holding its slot runs on: asked once it ends.
        } else if (e.heal_tries == kHealTries) {
            ++e.heal_tries;  // (said once)
            ++counts_.heal_given_up;
            // fix-enemy-move-heal-giveup-0141: what was there instead (few values, so the problem report's counts
            // still group the line): the verb its slot runs, its AI's asks in that slot, and (fix-enemy-move-same-
            // verb-0143) the owner's variation, so a named one's give-up tells a hold from a misread variation.
            std::int32_t runs = -1;
            if (e.put_action->slot >= 0 && static_cast<std::size_t>(e.put_action->slot) < addr::kBsaActionSlots) {
                guest.Read(addr::ActionVerbAt(bsa, static_cast<std::size_t>(e.put_action->slot)), &runs, sizeof runs);
            }
            const auto own_ask = e.own_moves.find(e.put_action->slot);
            const auto game_ask = e.game_asks.find(e.put_action->slot);
            const std::string own_run =
                own_ask == e.own_moves.end() || own_ask->second.first != e.put_action->verb ? "none"
                : steps_ - own_ask->second.second <= kOwnMoveSteps                         ? "recent"
                                                                                            : "old";
            const std::string last_ask =
                game_ask == e.game_asks.end()
                    ? std::string("none")
                    : "verb " + std::to_string(game_ask->second.first) +
                          (steps_ - game_ask->second.second <= kOwnMoveSteps ? " recent" : " old");
            Note(e.name + ": the owner's move (verb " + std::to_string(e.wanted->action->verb) + ") was asked again " +
                 std::to_string(kHealTries) + " times, not taken (" + HealGiveUpFacts(guest, bsa, e) + "; slot runs verb " +
                 std::to_string(runs) + ", own run " + own_run + ", its AI's last ask " +
                 last_ask + ", variation " +
                 (!e.put_variant ? std::string("not known") : e.put_variant->empty() ? std::string("plain") : *e.put_variant) +
                 ")");
            // build-enemy-copy-awake-p0c-0145 (design-enemy-copy-awake-0145 phase 0c): a copy read PRESENT (state 4) and
            // still not taking the owner's move: another update gate than the sleep mask; its words, once per kind
            // (an owner's entry or a state not read: none).
            if (e.role == Role::copy && e.actor_state && *e.actor_state == 4 &&
                std::find(present_kinds_.begin(), present_kinds_.end(), e.name) == present_kinds_.end()) {
                present_kinds_.push_back(e.name);
                SleepRead sleep = e.sleep;  // build-enemy-copy-awake-p2-0145: + its request tree, read now (once)
                if (requests_reader_ != nullptr && e.actor != 0) {
                    sleep.requests = requests_reader_(guest, e.actor);
                }
                Note(e.name + ": present but not updated in our game (" +
                     PresentHow(e.actor_state, sleep, e.apart, e.seen_animation) +
                     "): its slot stays busy (said once per kind)");
            }
        } else if (e.heal_tries < kHealTries && steps_ >= e.heal_step) {
            ++e.heal_tries;
            e.heal_step = steps_ + kHealSteps;
            ++counts_.heal_asks;
            QueueMoveNow(e);  // (as Resync's)
        }
    }
    if (e.due.empty() && read && now != e.wanted->brain_verb && e.verbs_noted.size() < kMaxVerbNotes &&
        std::find(e.verbs_noted.begin(), e.verbs_noted.end(), now) == e.verbs_noted.end()) {
        // Row 523 (3.2): the discriminator of a next crash at main+0xc9a58 (a brain root in a verb it has no case
        // for): 0 = its own start skipped; the owner's verb = one we put; another = the game's own late set.
        e.verbs_noted.push_back(now);
        Note(e.name + ": a copy's brain verb is " + std::to_string(now) + ", the owner's " +
             std::to_string(e.wanted->brain_verb) + " (own sets skipped " + std::to_string(e.own_skipped) +
             ", started " + std::to_string(e.own_starts) + ")");
    }
    if (!e.due.empty() || !read || now == e.wanted->brain_verb) {
        e.drift = 0;
        return false;
    }
    // Nothing queued and the copy's phase is not the owner's: put back
    // after kDriftSteps (a change of its own that the game made where no
    // wrap sees it, or one of ours it refused).
    if (e.drift_fixes >= kMaxDriftFixes) {
        return false;  // the game keeps refusing it: left alone until the owner's next state
    }
    if (++e.drift >= kDriftSteps) {
        e.drift = 0;
        if (++e.drift_fixes == kMaxDriftFixes) {
            Note(e.name + ": brain verb " + std::to_string(e.wanted->brain_verb) +
                 " put back " + std::to_string(kMaxDriftFixes) + " times, refused: left until the owner's next state");
        }
        ++counts_.drift_fixes;
        ++e.put_backs;
        e.due.push_back({BossChange{e.wanted->seq, BossBrain{e.wanted->brain_verb, true}}, true});
    }
    return false;
}

namespace {
std::uint64_t SteadyMs() {
    return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
                                          std::chrono::steady_clock::now().time_since_epoch())
                                          .count());
}
}  // namespace

std::optional<CoopPuppet::Call> Table::Step(CoopPuppet::Guest& guest, bool after_call, std::uint64_t result,
                                            std::uint64_t main_base) {
    std::unique_lock lock(mutex_);
    if (!after_call) {
        ++steps_;  // once a frame (coop_callers.h)
        const std::uint64_t now = clock_ms_ ? clock_ms_() : SteadyMs();
        step_ms_ = step_at_ms_ == 0 || now < step_at_ms_ ? 0 : std::min(now - step_at_ms_, kRideStepMaxMs);
        step_at_ms_ = now;
        std::erase_if(early_, [&](const auto& x) { return steps_ - x.second.step > kEarlySteps; });  // B3 (3.4)
    }
    if (!after_call && pending_ != Pending::none) {
        // Last frame's call was not made (the runtime could not, or the
        // frame's calls ran out): its change stays queued and is asked again.
        if (pending_ == Pending::malloc || pending_ == Pending::pool) {
            allocating_ = false;
        } else if (pending_ == Pending::rechoose || pending_ == Pending::restart ||
                   pending_ == Pending::after_attack || pending_ == Pending::given) {
            pending_bsa_ = 0;  // (still asked: the next frame calls it again)
            pending_stand_ = false;  // (a stand-up too: stand_due stays)
        } else {
            Made(false);
        }
        pending_ = Pending::none;
    }
    if (after_call) {
        switch (std::exchange(pending_, Pending::none)) {
        case Pending::malloc:
            allocating_ = false;
            if (result != 0) {
                block_ = result;
                pool_.clear();  // (row 222 part 2: a new block: no names, its first pool after the request)
                pools_.assign(1, result + addr::kRequestSize);
                Note("native boss sync: request block at " + Hex(result));
            }
            break;
        case Pending::pool:
            allocating_ = false;
            if (result != 0 && block_ != 0) {
                pools_.push_back(result);  // (row 222 part 2: room for kVariantSlots more names)
                Note("native boss sync: variation name pool " + std::to_string(pools_.size()) + " at " + Hex(result));
            }
            break;
        case Pending::brain:
            ++counts_.brain_applied;
            Made(true);
            break;
        case Pending::action: {
            Entry* e = Find(pending_bsa_);
            if (e != nullptr && result == addr::kActionSlotBusy && PutStateDue(*e) && !OwnRunsDue(*e) &&
                SlotRuns(guest, pending_bsa_, e->put_action->slot, e->put_action->verb, e->put_variant)) {
                // fix-enemy-move-heal-giveup-0141: a request we never saw (or an own ask not in own_moves) filled the
                // slot, and the game's record says that slot runs this very verb. Not said, not retried, but NOT taken
                // yet: +0x54 is the verb before this frame's request (the accept path only marks the record +0x7c; the
                // BSA update main+0xcb9c0 applies it), and that request may be another move. The heal (StepOne) reads
                // the slot again after the update: still this verb = taken there (heal_slot_runs), else it heals.
                ++counts_.action_busy_slot_runs;
                e->busy_asks = 0;
                e->busy_step = steps_;  // (the heal does not read the slot again in this step: still the old verb)
                e->put_taken = false;
                e->heal_held_verb = -1;  // (fix-enemy-move-heal-residual-0142: a move after this one is a new hold)
                ++counts_.action_applied;
                Made(true);
                break;
            }
            if (e != nullptr && result == addr::kActionSlotBusy && OwnRunsDue(*e)) {
                // fix-enemy-move-not-taken-0141: the slot was taken this frame by the copy's own AI asking this very
                // move on (OnActionVerb lets that repeat through: the game runs it): the owner's move runs, taken.
                ++counts_.action_busy_own_runs;
                e->busy_asks = 0;
                e->put_taken = true;
                ++counts_.action_applied;
                Made(true);
                break;
            }
            NoteAnswer("the owner's move", result, true);
            if (e != nullptr && result == addr::kActionSlotBusy && e->taken_step != steps_ &&
                e->busy_asks < kBusyAsks) {
                // Row 211: the copy's own request took the slot this frame, not one of ours: ours next frame.
                ++e->busy_asks;
                e->busy_step = steps_;
                ++counts_.action_busy_again;
                Made(false);
                break;
            }
            if (e != nullptr) {
                e->busy_asks = 0;
                if (result == addr::kActionTaken) {
                    e->taken_step = steps_;
                }
                e->put_taken = result == addr::kActionTaken;  // B3 (3.3): of the move Made puts in put_action
            }
            ++counts_.action_applied;
            Made(true);
            if (e != nullptr && result == addr::kActionTaken && e->put_action) {
                e->ours_took[e->put_action->slot] = {e->put_action->verb, steps_, false};  // (the owner's: newer)
            }
            break;
        }
        case Pending::late: {
            ++counts_.copy_own_late;
            Entry* e = Find(pending_bsa_);
            const BossAction* late =
                e != nullptr && !e->own_late.empty() ? std::get_if<BossAction>(&e->own_late.front()) : nullptr;
            if (late != nullptr && result == addr::kActionTaken) {
                e->ours_took[late->slot] = {late->verb, steps_, true};
            }
            if (late != nullptr && result == addr::kActionSlotBusy) {
                // fix-enemy-late-move-busy-residual-0142 (row 777): several calls go out a frame and the round serves
                // this enemy again, so a request of OURS can have taken the slot this frame (ours_took): its earlier
                // late move of the same verb (its AI's repeats are kept as skipped asks: the game runs it, taken, not
                // said), the owner's move put in, its move started over or its rechosen brain verb's ask (newer than a
                // late move: stale, dropped quietly). An earlier late move of another verb: this one is its AI's later
                // ask (a death after a hit reaction), so it goes in next frame.
                const auto ours = e->ours_took.find(late->slot);
                if (ours != e->ours_took.end() && ours->second.step == steps_) {
                    const bool same = ours->second.late && ours->second.verb == late->verb;
                    if (same || !ours->second.late) {
                        ++(same ? counts_.late_busy_own_runs : counts_.late_busy_stale);
                        Made(true, same);
                        break;
                    }
                }
                // fix-enemy-late-move-busy-0141: its own AI's ask of this frame took the slot first (OnActionVerb lets
                // every ask of a copy in its own time, or of one made ours, through to the game: NoteGameAsk). The
                // same move: the game runs it, taken, not said. Another move: its AI chose that one after the late
                // one (a late move is a skipped ask of before), and the slot runs one move: the late one is stale,
                // dropped quietly, its body never ran it (own_action_ran untouched).
                const auto ask = e->game_asks.find(late->slot);
                // (fix-enemy-late-move-busy-r2-0152: the game's far-distance move is no choice of its AI: not stale)
                if (ask != e->game_asks.end() && steps_ - ask->second.second <= 1 &&
                    ask->second.first != addr::kVerbModelOnlyLod) {
                    const bool same = ask->second.first == late->verb;
                    ++(same ? counts_.late_busy_own_runs : counts_.late_busy_stale);
                    Made(true, same);
                    break;
                }
                // Another late move of ours, or a holder we never saw (another module's call, an ask the wrap does not
                // pass us): the late move must still run (a hit reaction, a death), so it is asked again next frame,
                // at most kBusyAsks times (as the owner's move, row 211); then said and dropped.
                if (e->late_busy_asks < kBusyAsks) {
                    ++e->late_busy_asks;
                    e->late_busy_step = steps_;
                    ++counts_.late_busy_again;
                    Made(false);
                    break;
                }
            }
            NoteAnswer("its own move made late", result, late != nullptr,
                       late == nullptr ? std::string()
                                       : " (verb " + std::to_string(late->verb) + "; update " +
                                             UpdateText(guest, pending_bsa_) + ")");
            Made(true, result == addr::kActionTaken);  // (a brain verb's x0 is no answer: late is null, not read)
            break;
        }
        case Pending::show:
            if (Entry* e = Find(std::exchange(pending_bsa_, 0)); e != nullptr && e->role == Role::copy) {
                ShowAnswer(*e, result);
            }
            break;
        case Pending::stun:
            if (Entry* e = Find(std::exchange(pending_bsa_, 0));
                e != nullptr && e->stun_on && result == addr::kActionTaken) {
                ++e->stun_asks;
                ++counts_.stun_asks;
                e->ours_took[0] = {e->stun_on->verb, steps_, false};
            }
            break;  // (busy: asked again next frame)
        case Pending::rechoose:
            if (Entry* e = Find(std::exchange(pending_bsa_, 0)); e != nullptr && std::exchange(pending_stand_, false)) {
                e->stand_due = false;  // design-boss-softlocks-0144 P3: the stand-up made (counted as throne_stood)
            } else if (e != nullptr && e->role == Role::owner) {
                e->rechoose = false;
                if (std::exchange(e->wake_due, false)) {
                    ++counts_.made_ours_wakes;
                }
                ++counts_.owner_rechosen;
                if (e->name == "Enemy_MiddleBoss_Poe_Meg") {
                    e->home_until = pending_verb_ == kMegHomeVerb ? steps_ + kMegHomeSteps : 0;
                    e->fight_check_until = pending_verb_ == kMegFightVerb ? steps_ + 2 * kMegHomeIdleSteps : 0;
                    e->home_idle_since = 0;
                    e->home_wait = false;
                    Note(e->name + ": her AI chose again: brain verb " + std::to_string(pending_verb_) +
                         (pending_verb_ == kMegHomeVerb ? " (her way home: it ends her doubles)"
                          : pending_verb_ == kBrainWait ? " set (her start wait: it looks for a player)"
                                                        : " set"));
                }
                if (IsTwinrovaSister(e->name)) {
                    // rca-twinrova-first-takeover-0144: the in-game proof that her re-choice is made (then her next ask).
                    Note(e->name + ": her AI chose again (brain verb set again) in '" + e->seen_animation + "'");
                }
            }
            pending_stand_ = false;
            break;
        case Pending::given:
            if (Entry* e = Find(std::exchange(pending_bsa_, 0)); e != nullptr) {
                e->given_hit.reset();
                e->rechoose = false;  // (its brain chooses from this one)
                ++counts_.given_hits_answered;
                Note(e->name + ": another game's hit answered by its manager in its fight (in '" + e->seen_animation +
                     "'): stunned or running now, as after a hit of its own");
            }
            break;
        case Pending::after_attack:
            NoteAnswer("her after-attack verb put in", result, true);
            if (Entry* e = Find(std::exchange(pending_bsa_, 0)); e != nullptr && e->role == Role::owner) {
                if (e->after_attack_first == 0) {
                    e->after_attack_first = steps_;
                }
                e->after_attack_last = steps_;
                ++counts_.after_attack_puts;
            }
            break;
        case Pending::restart:
            NoteAnswer("its move started over as ours", result, true);
            if (const std::uint64_t restart_bsa = std::exchange(pending_bsa_, 0); true)
            if (Entry* e = Find(restart_bsa); e != nullptr && e->role == Role::owner) {
                if (e->knock_waits) {  // fix-phantom-return-stall-0152 (Entry::knock_waits)
                    ++e->knock_asks;
                    // fix-phantom-return-fall-r2-0152 (Entry::knock_busy_step): every refused ask names the slot's
                    // holder; a busy one is asked again NEXT frame, where its AI's ask is held first.
                    const std::string holder =
                        result == addr::kActionTaken ? std::string() : KnockHolder(guest, restart_bsa, *e);
                    const bool held = std::exchange(e->knock_ai_held, false);
                    if (result == addr::kActionSlotBusy && e->restart_action &&
                        steps_ - e->knock_since <= kKnockAskSteps && (!held || e->knock_busy < kBusyAsks)) {
                        if (held) {
                            ++e->knock_busy;  // (a holder our wrap did not see)
                        }
                        e->knock_busy_step = steps_;
                        ++counts_.knock_busy_waits;
                        Note(e->name + ": knock-down: ask " + std::to_string(e->knock_asks) + " answered 3 (busy) in '" +
                             e->seen_animation + "': " + holder + ": asked again next frame, its AI's ask held first");
                        break;
                    }
                    if (result != addr::kActionTaken) {
                        Note(e->name + ": knock-down: ask " + std::to_string(e->knock_asks) + " answered " +
                             std::to_string(result) + " in '" + e->seen_animation + "': " + holder);
                    }
                    e->knock_waits = false;
                    if (result == addr::kActionTaken) {
                        e->knock_taken = steps_;
                        e->knock_fell = false;
                        ++counts_.knock_taken;
                        Note(e->name + ": knock-down: taken by the game in '" + e->seen_animation + "' (" +
                             std::to_string(e->knock_asks - 1) + " busy answers before, " +
                             std::to_string(e->knock_busy) + " of them with its AI's ask held; held " +
                             std::to_string(steps_ - e->knock_since) + " frames)");
                    } else {
                        ++counts_.knock_lost;
                        Note(e->name + ": knock-down: refused by the game (" + std::to_string(result) + ") after " +
                             std::to_string(e->knock_asks - 1) + " busy answers on " +
                             std::to_string(steps_ - e->knock_since) + " frames (" + std::to_string(e->knock_busy) +
                             " with its AI's ask held): given up");
                    }
                }
                if (result == addr::kActionTaken && e->restart_action) {
                    e->ours_took[e->restart_action->slot] = {e->restart_action->verb, steps_, false};
                }
                e->restart_action.reset();
                e->restart_unsent = false;
                ++counts_.owner_restarted;
            }
            break;
        case Pending::none:
            break;
        }
    }
    if (main_base != main_base_) {
        // A new game (or none): our block was its heap's (as the spawn director's).
        main_base_ = main_base;
        block_ = 0;
        pool_.clear();
        pools_.clear();
        allocating_ = false;
    }
    WatchMegVerbs(guest);  // (before a released entry goes: its last change too)
    // boss-3p G1: a released entry (EndSession) goes once its call is made, or after kReleasedSteps (not made: its
    // game may have left the scene).
    for (auto it = by_bsa_.begin(); it != by_bsa_.end();) {
        const Entry& e = it->second;
        if (e.released && (pending_ == Pending::none || it->first != pending_bsa_) &&
            ((!e.rechoose && !e.restart_action && e.after_attack_at == 0 && e.home_until == 0 && e.ride_settle_until == 0 &&
              steps_ >= e.fight_check_until) || e.dying ||
             steps_ > std::max({e.released_at, e.home_until, e.fight_check_until}) + kReleasedSteps)) {
            it = by_bsa_.erase(it);
        } else {
            ++it;
        }
    }
    if (!brain_on_ || main_base == 0) {
        return std::nullopt;
    }
    // From the copy after the one served last, round the table once.
    std::optional<CoopPuppet::Call> call;
    const auto first = by_bsa_.upper_bound(served_);
    for (auto it = first; it != by_bsa_.end(); ++it) {
        if (StepOne(guest, it->first, it->second, main_base, call)) {
            if (call && pending_ != Pending::malloc && pending_ != Pending::pool) {
                served_ = it->first;  // (the block's or a pool's allocation is nobody's turn)
            }
            return call;
        }
    }
    for (auto it = by_bsa_.begin(); it != first; ++it) {
        if (StepOne(guest, it->first, it->second, main_base, call)) {
            if (call && pending_ != Pending::malloc && pending_ != Pending::pool) {
                served_ = it->first;  // (the block's or a pool's allocation is nobody's turn)
            }
            return call;
        }
    }
    return std::nullopt;
}

void Table::WatchMegVerbs(CoopPuppet::Guest& guest) {
    // (the lock is held) Read once a frame, a line per change: which comes first after her way home, her fight (12)
    // or action 96 (the dismiss message to her doubles goes with it).
    for (auto& [bsa, e] : by_bsa_) {
        if (!e.name.starts_with("Enemy_MiddleBoss_Poe_Meg")) {
            continue;
        }
        std::array<std::int32_t, 2> now{};
        if (!guest.Read(bsa + addr::kBsaBrainVerb, &now[0], sizeof now[0]) ||
            !guest.Read(addr::ActionVerbAt(bsa, 0), &now[1], sizeof now[1])) {
            continue;
        }
        const bool home = now[0] == kMegHomeVerb && e.meg_verbs[0] != kMegHomeVerb;
        if (home && e.name == "Enemy_MiddleBoss_Poe_Meg") {
            meg_watch_from_ = steps_;
            meg_watch_until_ = steps_ + kMegWatchSteps;
        }
        if (now != e.meg_verbs && steps_ < meg_watch_until_ && meg_watch_notes_ < kMaxStreamNotes) {
            ++meg_watch_notes_;
            Note(e.name + " " + std::to_string(bsa & 0xffffff) + ": verbs " +
                 std::to_string(steps_ - meg_watch_from_) + " frames after her way home: brain " +
                 std::to_string(e.meg_verbs[0]) + " -> " + std::to_string(now[0]) + ", action " +
                 std::to_string(e.meg_verbs[1]) + " -> " + std::to_string(now[1]));
        }
        e.meg_verbs = now;
    }
}

void Table::NoteAnswer(const char* what, std::uint64_t result, bool is_action, const std::string& facts) {
    // (the lock is held; pending_bsa_ still names the boss) Only the action request has an answer (the brain
    // verb's x0 is not one).
    if (!is_action || result == addr::kActionTaken) {
        return;
    }
    const bool busy = result == addr::kActionSlotBusy;
    std::uint64_t& n = busy ? counts_.action_slot_busy : counts_.action_refused;
    if (++n <= 8) {
        const Entry* e = Find(pending_bsa_);
        Note((e != nullptr ? e->name : std::string("a boss")) + ": " + what + " was not taken by the game (" +
             std::to_string(result) + (busy ? ": its slot had taken a request this frame)" : ")") + facts);
    }
}

void Table::Made(bool made, bool late_ran) {
    Entry* e = Find(std::exchange(pending_bsa_, 0));
    if (e == nullptr) {
        return;  // (gone from the walk meanwhile)
    }
    const Entry::Asking asking = std::exchange(e->asking, Entry::Asking::none);
    if (!made) {
        return;  // the change is still at the front of its queue
    }
    // (a brain verb put in: the own asks follow it at the next step's read, SwitchOwnAsks)
    if (asking == Entry::Asking::due && !e->due.empty()) {
        if (const auto* action = std::get_if<BossAction>(&e->due.front().change.what)) {
            // Its own AI in this very move already (it ran it in its own time, or as its last owner): the ask starts
            // nothing over, its module goes on in its step and still waits on its play.
            const auto same = [&](std::int32_t slot, std::int32_t verb) {
                return slot == action->slot && verb == action->verb;
            };
            const bool body_runs_put = e->put_action && !e->own_action_ran;
            const auto own = e->own_last_verb.find(action->slot);
            const bool own_runs =
                own != e->own_last_verb.end()
                    ? own->second == action->verb
                    : e->have_mine && e->mine.action && same(e->mine.action->slot, e->mine.action->verb);
            const bool over = (action->flags & addr::kReqStartOver) != 0;
            const bool goes_on = !over && (body_runs_put ? same(e->put_action->slot, e->put_action->verb) : own_runs);
            if (!goes_on) {
                e->refused_plays.clear();  // (another move, or this one from its start: the old one's play is over)
                e->shown_plays.clear();
            }
            if (!body_runs_put || !goes_on) {
                e->put_continues = goes_on;
                e->put_over = e->seen_animation;
            }
            e->put_action = *action;  // (the move our copy's body runs now: Resync)
            e->put_variant = e->due.front().variant;  // (row 222 part 2: with its variation)
            e->put_variant_places = e->due.front().variant_places;  // (row 222: and a named ask's places)
            e->put_variant_kind = e->due.front().variant_kind;      // (row 222: and the places' kind)
            if (e->put_variant) {
                NoteVariation(*e, action->verb, *e->put_variant,
                              e->due.front().variant_seq.value_or(e->due.front().change.seq),
                              e->put_taken ? "put in" : "put in, not taken yet");
            }
            e->own_action_ran = false;
            if (action->slot == 0) {
                // fix-boss-hits-one-player-0153: a new move ends the stun asked on; the owner's next stun starts one.
                EndStun(*e, "the owner's next move");
                e->stun_hides = HidesLate(e->name, action->slot, action->verb, e->put_variant.value_or(""));
                if (e->stun_hides || StunOpenMs(e->name, action->verb) != 0) {
                    e->stun_on = *action;
                    e->stun_ask = e->show_ask;  // (its start's: StepOne)
                    e->stun_kind = e->put_variant_kind;
                }
                e->stun_shown = false;
                e->stun_ms = 0;
                e->stun_asks = 0;
            }
            if (action->slot == 0 && ShownByAppear(e->name)) {
                // fix-phantom-guest-invisible-0152: a new move ends the show under way; his Appear starts one.
                e->show = action->verb == kAppearVerb && e->put_taken ? Entry::Show::owners : Entry::Show::off;
                e->show_left = kShowRepeats;
                e->show_busy = 0;
                if (PaintingHalfMove(action->verb)) {
                    e->shown = false;
                    e->show_fails = 0;
                }
            }
        }
        e->due.pop_front();
    } else if (asking == Entry::Asking::late && !e->own_late.empty()) {
        if (std::holds_alternative<BossAction>(e->own_late.front()) && late_ran) {
            e->own_action_ran = true;  // (a move of its own, made late, the game ran)
        }
        e->own_late.pop_front();
        e->late_busy_asks = 0;  // (the next late move has its own kBusyAsks)
        e->late_held_since.reset();
    }
}

bool Table::WithVariant(CoopPuppet::Guest& guest, const std::optional<std::string>& variant, OwnAsk& ask) {
    if (!variant) {
        ++counts_.variant_unknown;  // an older owner, or a name it could not read: its own AI's (AskFor)
        return false;
    }
    if (variant->empty()) {
        ask = OwnAsk{ask.node};  // the owner asked it plain: no plug (its own AI's last 'Ice' would run Ice)
        ++counts_.variant_plain;
        return false;
    }
    if (block_ == 0 || pools_.empty() || variant->size() >= addr::kVariantSlotSize) {
        ++counts_.variant_pool_full;  // (no block yet, or a name too long: ValidVariantName refuses those)
        return false;
    }
    const auto slot = static_cast<std::size_t>(std::find(pool_.begin(), pool_.end(), *variant) - pool_.begin());
    if (slot == pool_.size()) {
        if (slot >= pools_.size() * addr::kVariantSlots) {
            // Every pool full: another one from the game's heap first (the game's names are a bounded set; each
            // pool lives as long as the game, as our block). Only past kMaxVariantPools: its own plug, as before.
            if (pools_.size() < addr::kMaxVariantPools) {
                return true;
            }
            ++counts_.variant_pool_full;
            if (counts_.variant_pool_full == 1) {
                Note("native boss sync: the variation name pools are full (" +
                     std::to_string(addr::kMaxVariantPools * addr::kVariantSlots) + " names): '" + *variant +
                     "' asked with the copy's own plug");
            }
            return false;
        }
        // Written once with its end, then never moved or written again while the pool lives.
        if (!guest.Write(SlotAt(slot), variant->c_str(), variant->size() + 1)) {
            ++counts_.variant_pool_full;
            return false;
        }
        pool_.push_back(*variant);
    }
    ask = OwnAsk{ask.node, SlotAt(slot), true, true};
    ++counts_.variant_named;
    return false;
}

std::uint64_t Table::SlotAt(std::size_t slot) const {
    return pools_[slot / addr::kVariantSlots] + (slot % addr::kVariantSlots) * addr::kVariantSlotSize;
}

std::optional<CoopPuppet::Call> Table::PoolCall(std::uint64_t main_base) {
    if (allocating_) {
        return std::nullopt;  // (an allocation in flight: nothing more this frame)
    }
    CoopPuppet::Call c;
    c.function = main_base + addr::kMalloc;
    c.x[0] = addr::kPoolSize;
    allocating_ = true;
    pending_ = Pending::pool;
    return c;
}

std::optional<CoopPuppet::Call> Table::Ask(CoopPuppet::Guest& guest, Entry& e, std::uint64_t bsa, const std::variant<BossBrain, BossAction>& what,
                                           std::uint64_t main_base, bool* made) {
    // One change through the game's own function. made: the call is the
    // change (else nothing, or the request block's allocation first).
    *made = false;
    if (const auto* brain = std::get_if<BossBrain>(&what)) {
        if (RefuseBrain(e, brain->verb, "a late change of its own")) {
            *made = true;  // (no call: dropped)
            return std::nullopt;
        }
        CoopPuppet::Call c;
        c.function = main_base + addr::kSetBrainVerb;
        c.x[0] = bsa;
        c.x[1] = static_cast<std::uint32_t>(brain->verb);
        c.x[2] = brain->force ? 1 : 0;
        c.x[3] = 0;  // (the asking node: not read by the function)
        c.copy_game = true;
        *made = true;
        return c;
    }
    const BossAction& action = std::get<BossAction>(what);
    // design-copy-no-node-ask-0142: own_node 0 here means its own AI asked node-less too (LearnOwnAsk keeps none):
    // the request below asks with node 0 (AskFor names nothing, value_or gives OwnAsk{0}), as its game did.
    if (block_ == 0) {
        if (allocating_) {
            return std::nullopt;
        }
        CoopPuppet::Call c;
        c.function = main_base + addr::kMalloc;
        c.x[0] = addr::kBlockSize;
        allocating_ = true;
        pending_ = Pending::malloc;
        return c;
    }
    const Request r =
        RequestFromAction(action, AskFor(e.own_asks, e.own_slot_asks, e.own_node, action).value_or(OwnAsk{e.own_node}),
                          KindFor(std::nullopt, e.own_asks, action));  // (row 222: its own AI's places' kind)
    *made = true;  // (a block it cannot write: dropped)
    if (!guest.Write(block_, r.data(), r.size())) {
        return std::nullopt;
    }
    CoopPuppet::Call c;
    c.function = main_base + addr::kRequestActionVerb;
    c.x[0] = bsa;
    c.x[1] = block_;
    c.x[2] = action.changed ? 1 : 0;
    c.copy_game = true;
    return c;
}

Counts Table::Totals() const {
    std::lock_guard lock(mutex_);
    Counts c = counts_;
    c.copy_life_held = life_held_.load(std::memory_order_relaxed);
    c.copy_killed = life_killed_.load(std::memory_order_relaxed);
    c.copy_finished = life_finished_.load(std::memory_order_relaxed);
    return c;
}

void Table::StateChanged(std::uint64_t actor) {
    std::lock_guard lock(mutex_);
    Entry* e = FindActor(actor);
    if (e == nullptr || e->role != Role::owner || !e->resumed_at || e->mirror) {
        return;  // (design-150-darklink-mirror-0141: a mirror boss's AI never ran the old owner's moves)
    }
    const bool fresh = steps_ - *std::exchange(e->resumed_at, std::nullopt) <= kStartSteps;
    if (!fresh || e->dying || e->plain) {
        return;  // (long after its hand-over: its AI chose since, from the values in by then)
    }
    e->rechoose = true;
    Note(e->name + ": its old owner's move state differed from ours: the move its AI goes on with was chosen from "
                   "our stale state, its AI chooses again (row 149)");
}

std::vector<Table::StartPlay> Table::TakeStartPlays() {
    std::lock_guard lock(mutex_);
    return std::exchange(start_plays_, {});
}

std::vector<Table::BoardPut> Table::TakeBoardPuts() {
    std::lock_guard lock(mutex_);
    return std::exchange(board_puts_, {});
}

std::vector<std::uint64_t> Table::TakeLockClears() {
    std::lock_guard lock(mutex_);
    return std::exchange(lock_clears_, {});
}

bool Table::FightRuns(const Entry& e, bool not_begun) {
    return !e.plain && !e.dying && !e.death_on && !e.event_held && (!not_begun || e.hit);
}

bool Table::FightRuns(std::uint64_t actor) const {
    std::lock_guard lock(mutex_);
    const Entry* e = FindActor(actor);
    return e != nullptr && FightRuns(*e, NotBegun(e->name));
}

bool Table::ChooseAgain(std::uint64_t actor, std::uint64_t wait) {
    std::lock_guard lock(mutex_);
    Entry* e = FindActor(actor);
    if (e == nullptr || e->role != Role::owner || !FightRuns(*e, NotBegun(e->name))) {
        return false;
    }
    e->rechoose = true;
    e->unlock_until = steps_ + std::max(wait, kUnlockWaitSteps);
    if (IsTwinrovaSister(e->name) && e->fly_wait_asked && !e->fly_wait_anim.empty() &&
        e->seen_animation == e->fly_wait_anim) {
        // fix-twinrova-takeover-wait-idle-0144 R3: still in the animation she was made ours in while her AI flies:
        // the net's re-choice is the F1 form (her after-attack verb first), as a same-verb re-choice restarts nothing.
        ArmAfterAttack(*e, e->fly_wait_anim, -1);
        Note(e->name + ": made ours " + std::to_string((steps_ - e->made_ours_at) / 60) + " s ago and still in '" +
             e->fly_wait_anim + "' while its AI flies: its after-attack verb " +
             std::to_string(kSisterAfterAttackVerb) + " goes in first, its AI chooses again (the sisters' net)");
    }
    return true;
}

std::uint64_t Table::TakeSisterAttackStarts() {
    std::lock_guard lock(mutex_);
    return std::exchange(sister_attacks_, 0);
}

bool Table::OwnsFight(std::uint64_t actor) const {
    std::lock_guard lock(mutex_);
    const Entry* e = FindActor(actor);
    return e != nullptr && e->role == Role::owner && FightRuns(*e, NotBegun(e->name));
}

std::string Table::StateLine(std::uint64_t actor) const {
    std::lock_guard lock(mutex_);
    const Entry* e = FindActor(actor);
    if (e == nullptr) {
        return "not listed";
    }
    std::string out = std::string(e->role == Role::owner ? "ours" : "a copy") + ", brain " +
                      std::to_string(e->hold_brain) + " action " +
                      (e->hold_action ? std::to_string(*e->hold_action) : std::string("?")) + " '" +
                      e->seen_animation + "' at ";
    if (e->seen_position) {
        char at[64];
        std::snprintf(at, sizeof at, "(%.0f, %.0f, %.0f)", (*e->seen_position)[0], (*e->seen_position)[1],
                      (*e->seen_position)[2]);
        out += at;
    } else {
        out += "?";
    }
    return out;
}

std::size_t Table::EarlyBsas() const {
    std::lock_guard lock(mutex_);
    return early_.size();
}

std::vector<std::string> Table::TakeNotes() {
    std::lock_guard lock(mutex_);
    return std::exchange(notes_, {});
}

std::string Table::CrashNote(std::size_t cap) const {
    std::lock_guard lock(mutex_);
    if (by_bsa_.empty()) {
        return {};
    }
    std::string out = "bosses n=" + std::to_string(by_bsa_.size()) + " step=" + std::to_string(steps_) +
                      " zero_fixes=" + std::to_string(counts_.zero_fixes) + "\n";
    if (out.size() > cap) {
        return {};
    }
    std::size_t left = by_bsa_.size();
    const auto line = [](std::uint64_t bsa, const Entry& e) {
        std::string s = e.name.empty() ? std::string("unnamed") : e.name;
        for (char& c : s) {
            if (c == ':' || c == '/' || c == '\\' || c == ' ' || static_cast<unsigned char>(c) < 32) {
                c = '_';  // (one word; nothing label() would redact the line for)
            }
        }
        s += e.role == Role::owner ? " ours" : " copy=" + std::to_string(e.owner);
        s += " bsa=" + Hex(bsa) + " actor=" + Hex(e.actor);   // (Hex: 0x...)
        s += " brain=" + (e.read_brain ? std::to_string(*e.read_brain) : std::string("?"));
        s += " wanted=" + (e.wanted ? std::to_string(e.wanted->brain_verb) : std::string("-"));
        s += " starts=" + std::to_string(e.own_starts) + " skipped=" + std::to_string(e.own_skipped);
        s += " zero=" + std::to_string(e.zero_steps) + " drift_fixes=" + std::to_string(e.drift_fixes);
        if (e.dying) s += " dying";
        if (e.plain) s += " plain";
        if (e.held) s += " held";
        if (e.mirror) s += " mirror";
        return s + "\n";
    };
    constexpr std::size_t kMoreRoom = 16;  // "+<k> more\n"
    bool full = false;
    for (const bool copies : {true, false}) {  // (the copies first: a put of ours is what a record would prove)
        for (const auto& [bsa, e] : by_bsa_) {
            if (full || (e.role == Role::copy) != copies) {
                continue;
            }
            std::string l = line(bsa, e);
            if (out.size() + l.size() + (left > 1 ? kMoreRoom : 0) > cap) {
                full = true;
                continue;
            }
            out += l;
            --left;
        }
    }
    if (left > 0) {
        out += "+" + std::to_string(left) + " more\n";
    }
    return out;
}

void Table::Reset() {
    std::lock_guard lock(mutex_);
    by_bsa_.clear();
    KeepPlaying();
    early_.clear();  // B3 (3.4)
    wants_.clear();
    finds_.clear();
    served_ = 0;
    counts_ = {};
    for (auto& slot : held_life_) {
        slot.store(0, std::memory_order_relaxed);
    }
    not_begun_.clear();
    parts_dying_.clear();
    dying_.clear();
    shot_ends_.clear();
    stream_notes_ = 0;
    variation_notes_ = 0;  // feint-test-log-0153 (the same: the next session has its own lines)
    named_moves_.clear();
    update_held_kinds_.clear();  // (said once per kind per session)
    asleep_kinds_.clear();       // build-enemy-copy-asleep-0145 (the same)
    lod_kinds_.clear();          // fix-enemy-verb233-cause-0153 (the same)
    present_kinds_.clear();      // build-enemy-copy-awake-p0c-0145 (the same)
    for (auto& slot : dying_life_) {
        slot.store(0, std::memory_order_relaxed);
    }
    life_finished_.store(0, std::memory_order_relaxed);
    life_held_.store(0, std::memory_order_relaxed);
    life_killed_.store(0, std::memory_order_relaxed);
    notes_.clear();
    block_ = 0;  // (asked again)
    pool_.clear();
    pools_.clear();
    allocating_ = false;
    pending_ = Pending::none;
}

Table& TheTable() {
    static Table table;
    return table;
}

} // namespace CoopBossNative
