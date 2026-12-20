// SPDX-License-Identifier: GPL-3.0-or-later
//
// One battle manager decides for every game (row 222): coop_boss_orders.h.
#include "coop_boss_orders.h"

#include <algorithm>
#include <cstdio>
#include <utility>

namespace CoopBossOrders {

namespace {

std::string Hex(std::uint64_t v) {
    char text[24];
    std::snprintf(text, sizeof text, "%#llx", static_cast<unsigned long long>(v));
    return text;
}

}  // namespace

Payload TilePayload(std::uint8_t n, std::uint8_t fold, const TileMask& mask) {
    Payload p{};
    p[0] = n;
    p[1] = fold;
    for (std::size_t i = 0; i < kMaxTiles; ++i) {
        if (mask.test(i)) {
            p[2 + i / 8] = static_cast<std::uint8_t>(p[2 + i / 8] | (1u << (i % 8)));
        }
    }
    return p;
}

void TileOfPayload(const Payload& p, std::uint8_t& n, std::uint8_t& fold, TileMask& mask) {
    static_assert(2 + kMaxTiles / 8 <= coop::protocol::kBossOrderPayload);
    n = p[0];
    fold = p[1];
    mask.reset();
    for (std::size_t i = 0; i < kMaxTiles; ++i) {
        if ((p[2 + i / 8] >> (i % 8)) & 1u) {
            mask.set(i);
        }
    }
}

std::vector<BossOrder> Plan(const BossOrders& owner, std::uint32_t delivered) {
    std::vector<BossOrder> out;
    if (owner.recent.empty() || owner.seq <= delivered) {
        return out;  // nothing new (an owner whose count is behind ours is a new owner: Receive starts again)
    }
    // The list reaches back to what we have: every order after it, in order.
    if (delivered != 0 && owner.recent.front().seq <= delivered + 1) {
        for (const BossOrder& o : owner.recent) {
            if (o.seq > delivered) {
                out.push_back(o);
            }
        }
        return out;
    }
    // A start or a gap: the newest of each type, in the owner's order. P6b: of a Bongo hand's, its state order only
    // (0x34260000: the StateId it stands in); a counter interrupt or a force interrupt end is a moment's event, not a
    // state to take again later.
    const BossOrder* state = nullptr;
    const BossOrder* interval = nullptr;
    const BossOrder* hand = nullptr;
    for (const BossOrder& o : owner.recent) {
        if (o.type == addr::kTypeState) {
            state = &o;
        } else if (o.type == addr::kTypeInterval) {
            interval = &o;
        } else if (o.type == addr::kTypeHandOrder) {
            hand = &o;
        }
    }
    for (const BossOrder& o : owner.recent) {
        if (&o == state || &o == interval || &o == hand) {
            out.push_back(o);
        }
    }
    return out;
}

void Table::SetOn(bool on) {
    std::lock_guard lock(mutex_);
    on_ = on;
    if (!on) {
        entries_.clear();
        NewSweep();
    }
}

bool Table::On() const {
    std::lock_guard lock(mutex_);
    return on_;
}

void Table::Note(std::string text) {
    if (notes_.size() < 64) {
        notes_.push_back(std::move(text));
    }
}

void Table::NoteVerb(Entry& e, Verb verb) {
    if ((e.noted_verbs & verb) != 0) {
        return;
    }
    e.noted_verbs = static_cast<std::uint8_t>(e.noted_verbs | verb);
    Note("orders: " + e.member.name + " root " + (e.member.role == Role::owner ? "ours" : "copy") + " part " +
         (e.member.part_role == Role::owner ? "ours" : "copy") + ": " +
         (verb == kKept ? "kept" : verb == kSkipped ? "skipped" : "put in"));
}

void Table::Forget(Entry& e) {
    e.owner_came = false;
    e.delivered = 0;
    e.queued_up_to = 0;
    e.queue.clear();
}

void Table::Publish(std::span<const Member> members) {
    std::lock_guard lock(mutex_);
    if (!on_) {
        return;
    }
    std::map<std::uint64_t, Entry> next;
    for (const Member& m : members) {
        auto it = entries_.find(m.actor);
        Entry e = it != entries_.end() ? std::move(it->second) : Entry{};
        const bool seen = it != entries_.end();
        if (!seen) {
            e.kind = m.name == kTileBoss ? Kind::tiles : IsBongoHand(m.name) ? Kind::hand : Kind::orders;
        }
        if (seen && e.kind == Kind::hand &&
            (e.member.role != m.role || e.member.part_role != m.part_role || e.member.owner != m.owner)) {
            ForgetAnswers(e);  // P6b: whose answers go where is decided again (body's or hand's owner moved)
        }
        if (seen && e.kind == Kind::tiles && (e.member.role != m.role || e.member.owner != m.owner)) {
            TileHandOver(e, m);
        } else if (seen && (e.member.role != m.role || e.member.owner != m.owner)) {
            // A hand-over. Made ours: our own manager decides from now on (its orders run and are sent).
            // Made a copy, or a new owner: start again from the owner's newest orders.
            Note(m.name + ": battle orders: " +
                 (m.role == Role::owner ? std::string("ours now: our own manager's orders run")
                                        : "player " + std::to_string(m.owner) + "'s now: its orders come"));
            std::vector<BossOrder> skipped = std::move(e.own_skipped);
            Forget(e);
            e.own_skipped.clear();
            e.replay.clear();
            if (m.role == Role::owner && e.member.role == Role::copy && !skipped.empty()) {
                // What our manager thinks it told the sister: put in first, so the two agree.
                Note(m.name + ": battle orders: " + std::to_string(skipped.size()) +
                     " skipped order(s) of our own manager put in first");
                e.replay.assign(skipped.begin(), skipped.end());
            }
        }
        if (seen && (e.member.role != m.role || e.member.part_role != m.part_role)) {
            e.noted_verbs = 0;  // (S4's probe line again for the new roles)
        }
        e.member = m;
        next.emplace(m.actor, std::move(e));
    }
    entries_ = std::move(next);
}

bool Table::OnReceive(std::uint64_t node, std::uint64_t actor, std::uint32_t type, const Payload& payload,
                      bool own_call) {
    if (!IsOrder(type)) {
        return false;
    }
    std::lock_guard lock(mutex_);
    if (!on_ || own_call) {
        return false;
    }
    const auto it = entries_.find(actor);
    if (actor == 0 || it == entries_.end()) {
        ++counts_.unknown;
        return false;
    }
    Entry& e = it->second;
    if (e.kind == Kind::tiles) {
        // Ganondorf has no sisters' node (wrap 10 is only theirs): this is the rule if one ever reaches him.
        ++counts_.unknown;
        if (!std::exchange(e.noted_tile_order, true)) {
            Note(e.member.name + ": battle orders: an order to a tile entry: ran");
        }
        return false;
    }
    if (e.kind == Kind::hand) {
        ++counts_.unknown;  // (a Bongo hand takes its orders at wrap 60, never the sisters' handler)
        return false;
    }
    return TakeOrder(e, node, type, payload);
}

bool Table::TakeOrder(Entry& e, std::uint64_t node, std::uint32_t type, const Payload& payload) {
    if (e.node != node) {
        e.node = node;
        Note(e.member.name + ": battle orders: its receive node " + Hex(node));
    }
    if (e.member.role == Role::owner) {
        BossOrder o{e.mine.seq + 1, type, payload};
        e.mine.seq = o.seq;
        e.mine.recent.push_back(o);
        if (e.mine.recent.size() > coop::protocol::kMaxBossOrders) {
            e.mine.recent.erase(e.mine.recent.begin());
        }
        ++counts_.owner_kept;
        if (e.kind == Kind::orders) {
            silent_from_ = frame_;  // (ManagerSilent: the sisters' manager goes on; its tries end only by an attack)
        }
        NoteVerb(e, kKept);
        if (o.seq == 1) {
            Note(e.member.name + ": battle orders: our manager's first order (" + Hex(type) + ") is sent");
        }
        return false;
    }
    if (!e.owner_came) {
        ++counts_.copy_own_ran;
        return false;
    }
    // Skipped; the newest of its type is kept for a hand-over to us (Publish).
    std::erase_if(e.own_skipped, [type](const BossOrder& o) { return o.type == type; });
    e.own_skipped.push_back(BossOrder{0, type, payload});
    ++counts_.copy_skipped;
    NoteVerb(e, kSkipped);
    return true;
}

bool Table::OnHandReceive(std::uint64_t node, std::uint64_t actor, std::uint32_t type,
                          std::span<const std::uint8_t, addr::kHandOrderPayload> payload, bool own_call) {
    if (!IsHandOrder(type)) {
        return false;
    }
    std::lock_guard lock(mutex_);
    if (!on_ || own_call) {
        return false;
    }
    const auto it = entries_.find(actor);
    if (actor == 0 || it == entries_.end() || it->second.kind != Kind::hand) {
        ++counts_.unknown;
        return false;
    }
    Entry& e = it->second;
    if (type == addr::kTypeHandOrder) {
        // Our body's matrix in OUR game: what a copy puts in with the owner's StateId (never carried).
        std::copy(payload.begin() + addr::kHandStateBytes, payload.end(), e.matrix.begin());
        e.has_matrix = true;
    }
    Payload p{};  // the wire's: the StateId alone (the other two types read nothing of it)
    std::copy_n(payload.begin(), addr::kHandStateBytes, p.begin());
    return TakeOrder(e, node, type, p);
}

bool Table::OnBodyReceive(std::uint64_t node, std::uint64_t body, std::uint32_t sender, std::uint32_t type,
                          bool own_call) {
    if (!IsHandAnswer(type)) {
        return false;
    }
    std::lock_guard lock(mutex_);
    if (!on_ || own_call) {
        return false;
    }
    if (body != 0 && node != 0) {
        body_nodes_[body] = node;
    }
    Entry* hand = nullptr;
    for (auto& [actor, e] : entries_) {
        if (e.kind == Kind::hand && e.actor_id != 0 && e.actor_id == sender && (body == 0 || e.member.root == body)) {
            hand = &e;
            break;
        }
    }
    if (hand == nullptr) {
        ++counts_.unknown;  // (a hand not seen yet, or its id not read yet: runs, as before)
        return false;
    }
    Entry& e = *hand;
    if (e.member.part_role == Role::owner) {
        // Our hand's own answer: it runs (our body, owner or copy) and goes to the body's owner in its samples.
        BossOrder o{e.answers.seq + 1, type, Payload{}};
        e.answers.seq = o.seq;
        e.answers.recent.push_back(o);
        if (e.answers.recent.size() > coop::protocol::kMaxBossOrders) {
            e.answers.recent.erase(e.answers.recent.begin());
        }
        ++counts_.answers_kept;
        if (!std::exchange(e.noted_answers, true)) {
            Note(e.member.name + ": hand answers: our hand's first answer (" + Hex(type) + ") is sent");
        }
        return false;
    }
    if (e.member.role == Role::owner && e.answers_came) {
        // Our body's copy of another player's hand: its own AI's answer is not the fight's (the owner's come).
        ++counts_.answers_skipped;
        return true;
    }
    return false;
}

std::optional<BossOrders> Table::OwnerOrders(std::uint64_t actor) const {
    std::lock_guard lock(mutex_);
    const auto it = entries_.find(actor);
    if (on_ && it != entries_.end() && it->second.kind == Kind::hand) {
        // P6b: a hand's samples carry its answers (its orders go in its root's, component 32).
        const Entry& e = it->second;
        if (e.member.part_role != Role::owner || e.answers.seq == 0) {
            return std::nullopt;
        }
        return e.answers;
    }
    if (!on_ || it == entries_.end() || it->second.member.role != Role::owner || it->second.mine.seq == 0) {
        return std::nullopt;
    }
    if (it->second.kind == Kind::tiles && it->second.mine.recent.empty()) {
        return std::nullopt;  // (a new sweep dropped the old mask; nothing of this one fell yet)
    }
    return it->second.mine;
}

std::optional<coop::protocol::BossPartOrders> Table::RootOrders(std::uint64_t root) const {
    std::lock_guard lock(mutex_);
    if (!on_ || root == 0) {
        return std::nullopt;
    }
    coop::protocol::BossPartOrders out;
    for (const auto& [actor, e] : entries_) {
        if ((e.kind != Kind::orders && e.kind != Kind::hand) || e.member.root != root || !e.member.part_index ||
            e.member.role != Role::owner || e.mine.seq == 0) {
            continue;
        }
        const std::uint8_t to = *e.member.part_index;
        const bool twice = std::any_of(out.parts.begin(), out.parts.end(),
                                       [to](const coop::protocol::BossPartOrder& p) { return p.to == to; });
        if (twice || out.parts.size() >= coop::protocol::kMaxBossPartOrders) {
            continue;  // (two parts of one name on one root: the first only, as the wire takes each `to` once)
        }
        out.parts.push_back({to, e.mine});
    }
    if (out.parts.empty()) {
        return std::nullopt;
    }
    std::sort(out.parts.begin(), out.parts.end(),
              [](const coop::protocol::BossPartOrder& a, const coop::protocol::BossPartOrder& b) { return a.to < b.to; });
    return out;
}

void Table::ReceiveRoot(std::uint64_t root, const coop::protocol::BossPartOrders& orders) {
    std::lock_guard lock(mutex_);
    if (!on_ || root == 0) {
        return;
    }
    for (const coop::protocol::BossPartOrder& p : orders.parts) {
        for (auto& [actor, e] : entries_) {
            if ((e.kind == Kind::orders || e.kind == Kind::hand) && e.member.root == root && e.member.part_index == p.to &&
                e.member.role == Role::copy && !p.orders.recent.empty()) {
                ReceiveEntry(e, p.orders);
                break;  // (each `to` names one part: RootOrders sends the first of a name)
            }
        }
    }
}

void Table::Receive(std::uint64_t actor, const BossOrders& orders) {
    std::lock_guard lock(mutex_);
    const auto it = entries_.find(actor);
    if (on_ && it != entries_.end() && it->second.kind == Kind::hand) {
        // P6b: the hand owner's answers; ours to put in only when our game decides the body.
        if (it->second.member.role == Role::owner && it->second.member.part_role == Role::copy &&
            !orders.recent.empty()) {
            ReceiveAnswers(it->second, orders);
        }
        return;
    }
    if (!on_ || it == entries_.end() || it->second.member.role != Role::copy || orders.recent.empty()) {
        return;
    }
    ReceiveEntry(it->second, orders);
}

void Table::ReceiveEntry(Entry& e, const BossOrders& orders) {
    if (e.kind == Kind::tiles) {
        ReceiveTiles(e, orders);  // never Plan, queue, queued_up_to or owner_came
        return;
    }
    if (orders.seq < e.queued_up_to) {
        // The owner's count went back: another game's count (a hand-over the walk has not seen yet). Start again.
        ++counts_.restarts;
        Forget(e);
    }
    const std::vector<BossOrder> plan = Plan(orders, e.queued_up_to);
    if (plan.empty()) {
        return;
    }
    if (e.queued_up_to == 0 || plan.front().seq > e.queued_up_to + 1) {
        if (e.queued_up_to != 0) {
            ++counts_.restarts;  // a gap the owner's list no longer covers: its newest state
        }
        e.queue.clear();
    }
    if (!e.owner_came) {
        Note(e.member.name + ": battle orders: the owner's came: our own manager's orders are skipped");
    }
    e.owner_came = true;
    for (const BossOrder& o : plan) {
        e.queue.push_back(o);
    }
    e.queued_up_to = plan.back().seq;
    while (e.queue.size() > kMaxQueued) {
        e.queue.pop_front();
        ++counts_.dropped;
    }
}

void Table::ForgetAnswers(Entry& e) {
    e.answers_came = false;
    e.answers_up_to = 0;
    e.answer_queue.clear();
    e.noted_answers = false;
}

void Table::ReceiveAnswers(Entry& e, const BossOrders& answers) {
    if (answers.seq < e.answers_up_to) {
        ForgetAnswers(e);  // another game's count (a hand-over the walk has not seen yet)
    }
    // Every answer newer than the last queued, in order (an answer is an event, not a state: none is skipped while
    // the list reaches back; a gap the list no longer covers takes what it has).
    bool any = false;
    for (const BossOrder& o : answers.recent) {
        if (o.seq > e.answers_up_to && IsHandAnswer(o.type)) {
            e.answer_queue.push_back(o);
            e.answers_up_to = o.seq;
            any = true;
        }
    }
    e.answers_up_to = std::max(e.answers_up_to, answers.seq);
    if (any && !std::exchange(e.answers_came, true)) {
        Note(e.member.name + ": hand answers: player's hand answers came: our copy hand's own are skipped");
    }
    while (e.answer_queue.size() > kMaxQueued) {
        e.answer_queue.pop_front();
        ++counts_.dropped;
    }
}

bool Table::NodeIsOf(CoopPuppet::Guest& guest, std::uint64_t node, std::uint64_t actor) {
    std::uint64_t context = 0;
    std::uint64_t owner = 0;
    std::uint64_t got = 0;
    return node != 0 && guest.Read(node + addr::kNodeContext, &context, sizeof context) && context != 0 &&
           guest.Read(context + addr::kContextOwner, &owner, sizeof owner) && owner != 0 &&
           guest.Read(owner + addr::kOwnerActor, &got, sizeof got) && got == actor;
}

std::optional<CoopPuppet::Call> Table::Step(CoopPuppet::Guest& guest, bool after_call, std::uint64_t result,
                                            std::uint64_t main_base) {
    std::lock_guard lock(mutex_);
    if (main_base != main_base_) {
        // A new game (or none): our block was its heap's and every node its; a call in flight is not ours to
        // finish (as coop_boss_native's block).
        if (main_base_ != 0) {
            Note("battle orders: a new game: block, parts and call in flight dropped");
            DropGame();
        }
        main_base_ = main_base;
        after_call = false;
    }
    if (!after_call) {
        malloc_failed_ = false;
    }
    if (!after_call) {
        ++frame_;
    }
    if (!after_call && pending_ != Pending::none) {
        // Last frame's call was not made: a malloc is asked again; an order stays queued.
        if (pending_ == Pending::malloc) {
            allocating_ = false;
        }
        pending_ = Pending::none;
    }
    if (after_call) {
        switch (std::exchange(pending_, Pending::none)) {
        case Pending::malloc:
            allocating_ = false;
            if (result != 0) {
                block_ = result;
                Note("battle orders: message block at " + Hex(result));
            } else {
                malloc_failed_ = true;
            }
            break;
        case Pending::deliver:
            if (const auto it = entries_.find(pending_actor_); it != entries_.end()) {
                Entry& e = it->second;
                if (pending_replay_ && !e.replay.empty() && e.member.role == Role::owner) {
                    // Ours: kept and sent as any order our manager gives (the wrap let our own call run unkept).
                    BossOrder o = e.replay.front();
                    e.replay.pop_front();
                    o.seq = e.mine.seq + 1;
                    e.mine.seq = o.seq;
                    e.mine.recent.push_back(o);
                    if (e.mine.recent.size() > coop::protocol::kMaxBossOrders) {
                        e.mine.recent.erase(e.mine.recent.begin());
                    }
                    ++counts_.replayed;
                } else if (!pending_replay_ && !e.queue.empty()) {
                    e.delivered = e.queue.front().seq;
                    e.queue.pop_front();
                    ++counts_.delivered;
                    NoteVerb(e, kPutIn);
                }
            }
            break;
        case Pending::tile:
            // Set only if the entry still has that sweep (a new one fixed other ranks).
            if (const auto it = entries_.find(pending_actor_); it != entries_.end() &&
                                                               it->second.kind == Kind::tiles &&
                                                               it->second.tile_gen == pending_tile_gen_ &&
                                                               sweep_.gen == pending_tile_gen_) {
                it->second.tiles_done.set(pending_tile_bit_);
                ++counts_.delivered;
            }
            break;
        case Pending::answer:
            if (const auto it = entries_.find(pending_actor_); it != entries_.end() && !it->second.answer_queue.empty()) {
                it->second.answer_queue.pop_front();
                ++counts_.answers_delivered;
                if (!std::exchange(it->second.noted_answers, true)) {
                    Note(it->second.member.name + ": hand answers: the hand owner's first answer put into our body");
                }
            }
            break;
        case Pending::none:
            break;
        }
    }
    if (!on_ || main_base == 0) {
        return std::nullopt;
    }
    FinishSweep();
    for (auto& [actor, e] : entries_) {
        if (e.kind == Kind::tiles) {
            // Floor tiles, before (and instead of) the order branch; the order gates are not theirs.
            SyncGen(e);
            if (sweep_.status != Sweep::Status::ok) {
                continue;
            }
            const TileMask todo =
                (e.member.role == Role::copy ? (e.recv | e.carry) : e.carry) & ~e.tiles_done & ~e.own_ran & ~e.lost;
            if (todo.none()) {
                continue;
            }
            std::size_t bit = 0;
            while (!todo.test(bit)) {
                ++bit;
            }
            const bool known = bit < sweep_.tiles.size();
            if (!known || !NodeIsOf(guest, sweep_.tiles[bit].node, sweep_.tiles[bit].actor)) {
                e.lost.set(bit);
                ++counts_.dropped;
                if (!std::exchange(e.noted_lost, true)) {
                    Note(e.member.name + ": floor tiles: floor tile node gone: dropped (rank " + std::to_string(bit) +
                         ")");
                }
                continue;  // (the next bit next frame)
            }
            if (block_ == 0) {
                return MallocCall(main_base);
            }
            // Sender 0xffffffff: the tile handler reads only +4 on a fall (node+0x48 is the sisters' layout).
            if (!WriteBlock(guest, 0xffffffffu, addr::kTypeTileFall, Payload{})) {
                return std::nullopt;
            }
            CoopPuppet::Call c;
            c.function = main_base + addr::kTileReceive;
            c.x[0] = sweep_.tiles[bit].node;
            c.x[1] = block_;
            c.copy_game = true;  // our own call: the tile wrap lets it run (t_own_call)
            pending_ = Pending::tile;
            pending_actor_ = actor;
            pending_tile_gen_ = sweep_.gen;
            pending_tile_bit_ = bit;
            return c;
        }
        if (e.kind == Kind::hand) {
            // P6b: its actor id here (the body tells its hands apart by it), and the hand owner's answers.
            if (std::uint32_t id = 0; guest.Read(actor + addr::kActorId, &id, sizeof id)) {
                e.actor_id = id;
            }
            if (e.member.role == Role::owner && !e.answer_queue.empty() && e.actor_id != 0) {
                const auto body = body_nodes_.find(e.member.root);
                if (body != body_nodes_.end() && NodeIsOf(guest, body->second, e.member.root)) {
                    if (block_ == 0) {
                        return MallocCall(main_base);
                    }
                    // Sender: our own game's hand (the body matches it against its RightHand / LeftHand).
                    if (!WriteBlock(guest, e.actor_id, e.answer_queue.front().type, std::span<const std::uint8_t>{})) {
                        return std::nullopt;
                    }
                    CoopPuppet::Call c;
                    c.function = main_base + addr::kBodyReceive;
                    c.x[0] = body->second;
                    c.x[1] = block_;
                    c.copy_game = true;  // our own call: the body wrap lets it run
                    pending_ = Pending::answer;
                    pending_actor_ = actor;
                    return c;
                }
            }
        }
        const bool replay = e.member.role == Role::owner && !e.replay.empty();
        if (!replay && (e.member.role != Role::copy || e.queue.empty())) {
            continue;
        }
        if (e.node == 0) {
            continue;  // (a copy whose node the wrap has not seen yet: its own manager's first order names it)
        }
        std::deque<BossOrder>& from = replay ? e.replay : e.queue;
        if (!NodeIsOf(guest, e.node, actor)) {
            Note(e.member.name + ": battle orders: its node " + Hex(e.node) + " is no longer its: " +
                 std::to_string(from.size()) + " dropped");
            counts_.dropped += from.size();
            from.clear();
            e.node = 0;
            continue;
        }
        if (block_ == 0) {
            return MallocCall(main_base);
        }
        const BossOrder& o = from.front();
        std::uint32_t sender = 0xffffffffu;
        if (e.kind == Kind::hand) {
            // P6b: a hand's order from our body (its id the sender), the owner's StateId with OUR body's matrix.
            if (o.type == addr::kTypeHandOrder && !e.has_matrix) {
                continue;  // (our body has given no order yet: its matrix comes with its first)
            }
            (void)guest.Read(e.member.root + addr::kActorId, &sender, sizeof sender);
            std::array<std::uint8_t, addr::kHandOrderPayload> bytes{};
            std::copy_n(o.payload.begin(), addr::kHandStateBytes, bytes.begin());
            std::copy(e.matrix.begin(), e.matrix.end(), bytes.begin() + addr::kHandStateBytes);
            if (!WriteBlock(guest, sender, o.type, std::span<const std::uint8_t>(bytes))) {
                return std::nullopt;
            }
        } else {
            // The sender: the id our own manager's last order named (the handler keeps it), so the message reads
            // as our manager's.
            (void)guest.Read(e.node + addr::kNodeLastSender, &sender, sizeof sender);
            if (!WriteBlock(guest, sender, o.type, o.payload)) {
                return std::nullopt;
            }
        }
        CoopPuppet::Call c;
        c.function = main_base + (e.kind == Kind::hand ? addr::kHandReceive : addr::kReceive);
        c.x[0] = e.node;
        c.x[1] = block_;
        c.copy_game = true;
        pending_ = Pending::deliver;
        pending_actor_ = actor;
        pending_replay_ = replay;
        return c;
    }
    return std::nullopt;
}

std::optional<CoopPuppet::Call> Table::MallocCall(std::uint64_t main_base) {
    if (allocating_ || malloc_failed_) {
        return std::nullopt;
    }
    CoopPuppet::Call c;
    c.function = main_base + addr::kMalloc;
    c.x[0] = addr::kBlockSize;
    allocating_ = true;
    pending_ = Pending::malloc;
    return c;
}

bool Table::WriteBlock(CoopPuppet::Guest& guest, std::uint32_t sender, std::uint32_t type, const Payload& payload) {
    return WriteBlock(guest, sender, type, std::span<const std::uint8_t>(payload));
}

bool Table::WriteBlock(CoopPuppet::Guest& guest, std::uint32_t sender, std::uint32_t type,
                       std::span<const std::uint8_t> payload) {
    if (payload.size() > addr::kBlockSize - addr::kBlockPayload) {
        return false;
    }
    std::array<std::uint8_t, addr::kBlockSize> block{};
    const std::uint64_t payload_at = block_ + addr::kBlockPayload;
    std::copy_n(reinterpret_cast<const std::uint8_t*>(&sender), sizeof sender, block.data() + addr::kMessageSender);
    std::copy_n(reinterpret_cast<const std::uint8_t*>(&type), sizeof type, block.data() + addr::kMessageType);
    std::copy_n(reinterpret_cast<const std::uint8_t*>(&payload_at), sizeof payload_at,
                block.data() + addr::kMessagePayload);
    std::copy(payload.begin(), payload.end(), block.data() + addr::kBlockPayload);
    return guest.Write(block_, block.data(), block.size());
}

// ---- Floor tiles (P3) ----

void Table::NewSweep() {
    Sweep next;  // cleared first (r4:16, r5:7): no tile of an old sweep is ever kept
    next.gen = sweep_.gen + 1;
    sweep_ = std::move(next);
}

void Table::MarkTile(std::uint64_t node, std::uint64_t actor, std::uint64_t hash) {
    // His enter marks every tile in one frame (C4); the ranks are fixed the frame after. So a mark in the frame of the
    // last one adds to this sweep, and any later mark is his next enter (death/continue, the room entered again, a new
    // fight): a new sweep with the table cleared first. Old tiles are never kept: after a reload the new tile actors
    // (new nodes, the SAME hashes) would sit beside the old ones and every hash would be twice there (sweep fault).
    const bool same_enter = sweep_.status == Sweep::Status::building && !sweep_.tiles.empty() &&
                            frame_ == sweep_.last_mark_frame;
    if (same_enter) {
        const bool known = std::any_of(sweep_.tiles.begin(), sweep_.tiles.end(),
                                       [node](const Tile& t) { return t.node == node; });
        if (known) {
            return;  // (the same tile twice in one enter: one tile)
        }
    } else if (!sweep_.tiles.empty() || sweep_.status != Sweep::Status::building) {
        NewSweep();
    }
    sweep_.tiles.push_back(Tile{node, actor, hash});
    sweep_.last_mark_frame = frame_;
}

void Table::FinishSweep() {
    if (sweep_.status != Sweep::Status::building || sweep_.tiles.empty() || frame_ <= sweep_.last_mark_frame) {
        return;
    }
    std::sort(sweep_.tiles.begin(), sweep_.tiles.end(), [](const Tile& a, const Tile& b) { return a.hash < b.hash; });
    bool sound = sweep_.tiles.size() <= kMaxTiles;
    std::uint8_t fold = 0;
    for (std::size_t i = 0; i < sweep_.tiles.size(); ++i) {
        const std::uint64_t h = sweep_.tiles[i].hash;
        if (h == 0 || h == ~0ull || (i > 0 && sweep_.tiles[i - 1].hash == h)) {
            sound = false;
        }
        for (int b = 0; b < 8; ++b) {
            fold = static_cast<std::uint8_t>(fold ^ (h >> (8 * b)));
        }
    }
    sweep_.n = static_cast<std::uint8_t>(std::min<std::size_t>(sweep_.tiles.size(), 255));
    sweep_.fold = fold;
    sweep_.status = sound ? Sweep::Status::ok : Sweep::Status::fault;
    if (sound) {
        Note("floor tiles: sweep " + std::to_string(sweep_.gen) + ": " + std::to_string(sweep_.tiles.size()) +
             " swept, hashes unique");
    } else {
        sweep_.noted_fault = true;
        Note("floor tiles: sweep fault (n=" + std::to_string(sweep_.tiles.size()) +
             ", more than 160 or a zero/duplicate hash): not synced this sweep");
    }
}

int Table::RankOf(std::uint64_t node) const {
    if (sweep_.status != Sweep::Status::ok) {
        return -1;
    }
    for (std::size_t i = 0; i < sweep_.tiles.size(); ++i) {
        if (sweep_.tiles[i].node == node) {
            return static_cast<int>(i);
        }
    }
    return -1;
}

Table::Entry* Table::TileEntry() {
    Entry* found = nullptr;
    for (auto& [actor, e] : entries_) {
        if (e.kind == Kind::tiles) {
            if (found != nullptr) {
                return nullptr;  // two: not ours to pick
            }
            found = &e;
        }
    }
    return found;
}

void Table::ClearTiles(Entry& e) {
    e.tile_seq = 0;
    e.tile_came = false;
    e.mine_mask.reset();
    e.recv.reset();
    e.tiles_done.reset();
    e.own_ran.reset();
    e.carry.reset();
    e.lost.reset();
    e.noted_differs = false;
    e.noted_lost = false;
    e.mine.recent.clear();  // an old mask never rides the new sweep's samples (mine.seq keeps counting)
}

void Table::SyncGen(Entry& e) {
    if (e.kind == Kind::tiles && e.tile_gen != sweep_.gen) {
        ClearTiles(e);
        e.tile_gen = sweep_.gen;
    }
}

void Table::PushTiles(Entry& e) {
    BossOrder o{e.mine.seq + 1, addr::kTypeTileFall, TilePayload(sweep_.n, sweep_.fold, e.mine_mask)};
    e.mine.seq = o.seq;
    e.mine.recent.assign(1, o);  // the newest mask is a superset: the only one ever needed
}

void Table::TileHandOver(Entry& e, const Member& m) {
    Note(m.name + ": floor tiles: " +
         (m.role == Role::owner ? std::string("ours now: our own falls run and are sent")
                                : "player " + std::to_string(m.owner) + "'s now: its tiles come"));
    FinishSweep();
    SyncGen(e);
    Forget(e);
    if (m.role == Role::owner && e.member.role == Role::copy) {
        // What every game must get: the old owner's mask as we had it, what we put in, what fell here on our own.
        // Ours from now on; what we had not put in yet is put in here (owner branch of Step) before anything else.
        const TileMask keep = (e.tile_came ? e.recv : TileMask{}) | e.tiles_done | e.own_ran;
        const TileMask done = e.tiles_done;
        const TileMask lost = e.lost;
        const TileMask own = e.own_ran;
        ClearTiles(e);
        e.tiles_done = done;
        e.lost = lost;
        e.carry = keep & ~done & ~own;  // (own: our own handler dropped them already)
        e.mine_mask = keep;
        if (keep.any() && sweep_.status == Sweep::Status::ok) {
            PushTiles(e);
            Note(m.name + ": floor tiles: " + std::to_string(keep.count()) + " fallen tile(s) sent at once, " +
                 std::to_string(e.carry.count()) + " put in here");
        }
        return;
    }
    // Made a copy, or a new owner: the new owner's newest mask is put in whole (the handler ignores a fallen tile).
    ClearTiles(e);
}

void Table::ReceiveTiles(Entry& e, const BossOrders& orders) {
    FinishSweep();
    SyncGen(e);
    const BossOrder* o = nullptr;
    for (const BossOrder& x : orders.recent) {
        if (x.type != addr::kTypeTileFall) {
            if (!std::exchange(e.noted_tile_type, true)) {
                Note(e.member.name + ": floor tiles: an order of type " + Hex(x.type) + " ignored");
            }
            continue;
        }
        if (o == nullptr || x.seq > o->seq) {
            o = &x;
        }
    }
    if (o == nullptr || o->seq == e.tile_seq || sweep_.status == Sweep::Status::building) {
        return;  // (our own sweep not fixed yet: the next sample asks again)
    }
    if (o->seq < e.tile_seq) {
        // The owner's count went back (an owner restart, or a new owner the walk has not seen yet). What fell here
        // stays fallen (delivered kept); the owner's newest is taken as it is.
        ++counts_.restarts;
        Note(e.member.name + ": floor tiles: the owner's count went back (" + std::to_string(o->seq) + " < " +
             std::to_string(e.tile_seq) + "): its newest taken");
        e.recv.reset();
        e.tile_came = false;
    }
    e.tile_seq = o->seq;
    std::uint8_t n = 0;
    std::uint8_t fold = 0;
    TileMask mask;
    TileOfPayload(o->payload, n, fold, mask);
    if (sweep_.status == Sweep::Status::ok && n == sweep_.n && fold == sweep_.fold) {
        if (!e.tile_came) {
            Note(e.member.name + ": floor tiles: the owner's came: our own falls are skipped");
        }
        e.recv = mask;
        e.tile_came = true;
    } else if (!std::exchange(e.noted_differs, true)) {
        Note(e.member.name + ": floor tiles: sweep differs (owner n=" + std::to_string(n) + ", ours n=" +
             std::to_string(sweep_.tiles.size()) + "): not taken");
    }
}

bool Table::OnTileReceive(std::uint64_t node, std::uint64_t actor, std::uint32_t type, std::uint64_t hash,
                          bool own_call) {
    if (!IsTileMessage(type)) {
        return false;
    }
    std::lock_guard lock(mutex_);
    if (!on_) {
        return false;
    }
    if (type == addr::kTypeTileMark) {
        MarkTile(node, actor, hash);
        return false;
    }
    if (own_call) {
        return false;  // our delivery
    }
    FinishSweep();
    Entry* e = TileEntry();
    if (e == nullptr) {
        ++counts_.unknown;
        if (!std::exchange(noted_no_tile_entry_, true)) {
            Note("floor tiles: a fall with no single Ganondorf part listed: ran");
        }
        return false;
    }
    SyncGen(*e);
    const int rank = RankOf(node);
    if (rank < 0) {
        return false;  // a sweep not fixed, not sound, or a tile it does not have: runs (as before)
    }
    const auto bit = static_cast<std::size_t>(rank);
    if (e->member.role == Role::owner) {
        if (!e->mine_mask.test(bit)) {
            e->mine_mask.set(bit);
            PushTiles(*e);
            ++counts_.owner_kept;
            if (e->mine_mask.count() == 1) {
                Note(e->member.name + ": floor tiles: our first fall of sweep " + std::to_string(sweep_.gen) +
                     " is sent");
            }
        }
        return false;
    }
    if (!e->tile_came) {
        e->own_ran.set(bit);
        ++counts_.copy_own_ran;
        return false;
    }
    ++counts_.copy_skipped;
    return true;
}

void Table::DropGame() {
    entries_.clear();
    block_ = 0;
    allocating_ = false;
    malloc_failed_ = false;
    pending_ = Pending::none;
    pending_actor_ = 0;
    pending_replay_ = false;
    pending_tile_gen_ = 0;
    pending_tile_bit_ = 0;
    body_nodes_.clear();
    NewSweep();
    noted_no_tile_entry_ = false;
}

void Table::Reset() {
    std::lock_guard lock(mutex_);
    DropGame();
    main_base_ = 0;
    counts_ = {};
    notes_.clear();
}

Counts Table::GetCounts() const {
    std::lock_guard lock(mutex_);
    return counts_;
}

std::vector<std::string> Table::TakeNotes() {
    std::lock_guard lock(mutex_);
    return std::exchange(notes_, {});
}

std::optional<Table::Silence> Table::SistersLocked() const {
    Silence s;
    for (const auto& [actor, e] : entries_) {
        if (e.kind != Kind::orders || e.member.role != Role::owner) continue;
        if (e.member.name == "Enemy_DungeonBoss_Kotake") s.kotake = actor;
        if (e.member.name == "Enemy_DungeonBoss_Koume") s.koume = actor;
    }
    return s.kotake != 0 && s.koume != 0 ? std::optional(s) : std::nullopt;
}

std::optional<Table::Silence> Table::OurSisters() const {
    std::lock_guard lock(mutex_);
    return SistersLocked();
}

std::optional<Table::Silence> Table::ManagerSilent(bool blocked, std::uint64_t attack_starts) {
    std::lock_guard lock(mutex_);
    std::optional<Silence> s = SistersLocked();
    if (!s || attack_starts != 0) {
        // build-twinrova-idle-2-0144 B: the tries are counted anew only by an attack start (or no sisters of ours),
        // never by an order: on 12-17 the manager went on giving orders with no attack for 374 s. An attack start
        // also counts the orders' silence anew (the fight goes on).
        silent_tries_ = 0;
        silent_from_ = frame_;
        attack_from_ = frame_;
    }
    if (!s || blocked) {
        silent_from_ = frame_;
        attack_from_ = frame_;
        return std::nullopt;
    }
    const std::uint64_t since_order = frame_ - silent_from_;
    const std::uint64_t since_attack = frame_ - attack_from_;
    if (silent_tries_ >= kMaxSilentTries || (since_order < kSilentFrames && since_attack < kNoAttackFrames)) {
        return std::nullopt;
    }
    silent_from_ = frame_;
    attack_from_ = frame_;
    s->tries = ++silent_tries_;
    s->no_attack = since_attack >= kNoAttackFrames;
    s->since_order = since_order;
    s->since_attack = since_attack;
    return s;
}

std::size_t Table::ReplayNewest(std::uint64_t actor) {
    std::lock_guard lock(mutex_);
    const auto it = entries_.find(actor);
    if (it == entries_.end() || it->second.kind != Kind::orders || it->second.member.role != Role::owner) {
        return 0;
    }
    Entry& e = it->second;
    std::size_t put = 0;
    for (auto o = e.mine.recent.rbegin(); o != e.mine.recent.rend(); ++o) {  // (newest first: one of each type)
        const auto same = [&o](const BossOrder& r) { return r.type == o->type; };
        if (std::none_of(e.replay.begin(), e.replay.end(), same)) {
            e.replay.push_front(BossOrder{0, o->type, o->payload});  // (oldest type first, as our manager gave them)
            ++put;
        }
    }
    return put;
}

Table& TheTable() {
    static Table table;
    return table;
}

}  // namespace CoopBossOrders
