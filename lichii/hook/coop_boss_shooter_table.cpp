// SPDX-License-Identifier: GPL-3.0-or-later
//
// The owner's game decides a boss's shots (rows 222, 286): coop_boss_shooter_table.h.
#include "coop_boss_shooter_table.h"

#include "coop_shot_reflect.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <limits>

namespace CoopBossShooter {

namespace {

std::string Hex(std::uint64_t v) {
    char text[24];
    std::snprintf(text, sizeof text, "0x%llx", static_cast<unsigned long long>(v));
    return text;
}

const char* Name(Kind k) {
    return k == Kind::prepare ? "prepare" : k == Kind::shoot ? "shoot" : k == Kind::sleep ? "sleep" : "reflect";
}

bool Took(Kind kind, std::uint64_t x0) {
    return kind == Kind::prepare ? static_cast<std::int32_t>(x0) >= 0 : (x0 & 0xff) != 0;
}

// A prepare's name (a C string); nothing: not read, or longer than a body may hold.
std::optional<std::string> ReadName(const Reader& read, std::uint64_t at) {
    std::string name;
    for (std::size_t i = 0; at != 0 && i < kNameRoom; ++i) {
        char c = 0;
        if (!read(at + i, &c, 1)) {
            return std::nullopt;
        }
        if (c == 0) {
            return name;
        }
        name.push_back(c);
    }
    return std::nullopt;
}

}  // namespace

void Table::SetOn(bool on) {
    std::lock_guard lock(mutex_);
    on_ = on;
    if (!on) {
        entries_.clear();
    }
}

bool Table::On() const {
    std::lock_guard lock(mutex_);
    return on_;
}

void Table::SetBodies(bool on) {
    std::lock_guard lock(mutex_);
    bodies_on_ = on;
}

const Body* Table::BodyOf(const Entry& e, const Shot& shot) const {
    const auto b = e.bodies.find(shot.seq);
    return bodies_on_ && b != e.bodies.end() && b->second.kind == shot.kind ? &b->second : nullptr;
}

std::uint64_t Table::NameAt(CoopPuppet::Guest& guest, std::uint64_t main_base, const std::string& name) {
    if (name.empty()) {
        return main_base + addr::kEmptyName;
    }
    const auto known = std::find(names_.begin(), names_.end(), name);
    const std::uint64_t at = block_ + kNamesAt + static_cast<std::uint64_t>(known - names_.begin()) * kNameRoom;
    if (known != names_.end()) {
        return at;
    }
    if (names_.size() >= kMaxNames || !guest.Write(at, name.c_str(), name.size() + 1)) {
        return 0;
    }
    names_.push_back(name);
    return at;
}

void Table::Note(std::string text) {
    if (notes_.size() < 64) {
        notes_.push_back(std::move(text));
    }
}

std::vector<Shot> Table::Restart(Entry& e, Role next) {
    // The owner's shots not made yet are of the old count: dropped. What we prepared for it and never shot is put
    // back by the game's own sleep (a shot bullet ends in its own game), except a record our own AI's Prepare node
    // holds: that node waits for it and goes on to shoot it (header). Ours from now on: kept for it. Still or now a
    // copy (another owner, a gap, ours handed on): kept awake as an orphan for the owner's next prepare of that key
    // (boss-3p G3: slept, the node waited for good and a later made-ours resume went on with it stuck).
    std::erase_if(e.queue, [](const Todo& t) { return !t.put_back; });
    // design-boss-rally-0151 P-A: the rally bookkeeping is of the old count too.
    e.shoot_seq.clear();
    e.reflected.clear();
    e.ended.clear();
    e.last_prepare.clear();
    e.last_place.clear();
    e.returned.clear();
    // A copy whose owner's list has not come yet: its own AI's open records stay its node's (Receive makes them
    // orphans when the list comes); made ours they are ours.
    const bool before_list = e.member.role == Role::copy && !e.started;
    const auto put_back = [&e](std::uint32_t key, std::int32_t local) {
        Todo t;
        t.shot.kind = Kind::sleep;
        t.shot.key = key;
        t.put_back = true;
        t.local = local;
        e.queue.push_back(t);
    };
    std::set<RecordKey> kept;
    std::vector<Shot> resend;
    std::vector<Orphan> orphans = std::move(e.orphans);
    e.orphans.clear();
    const auto hold = [&](std::uint32_t key, std::int32_t local, const std::optional<Shot>& prepare, bool own) {
        if (next == Role::owner) {
            kept.insert({key, local});
            ++counts_.kept_given;
            if (prepare) {
                // Our first list holds its prepare (our record now, the old owner's place): the copies make it,
                // then our own AI's shoot of it (twinrova-286).
                Shot p = *prepare;
                p.index = local;
                p.asked = p.asked < 0 ? -1 : local;
                resend.push_back(p);
            }
            return;
        }
        Orphan o;
        o.key = key;
        o.local = local;
        o.prepare = prepare;
        o.own = own;
        e.orphans.push_back(o);
        ++counts_.orphan_kept;
    };
    for (const auto& [record, h] : e.held) {
        if (e.given.contains(h.local)) {
            hold(record.first, h.local, h.prepare, false);
            continue;
        }
        put_back(record.first, h.local);
    }
    for (const Orphan& o : orphans) {
        if (next == Role::owner) {
            hold(o.key, o.local, o.prepare, o.own);
        } else {
            e.orphans.push_back(o);  // (its wait goes on)
        }
    }
    if (next == Role::copy && !before_list) {
        // Ours until now: our own AI's open records (its node may hold one) wait as orphans for the new owner's
        // prepare of that key; one left unclaimed is put back (TakeOrphans).
        for (const auto& [key, local] : e.own_open) {
            std::optional<Shot> prepare;
            for (auto r = e.mine.recent.rbegin(); r != e.mine.recent.rend(); ++r) {
                if (r->kind == Kind::prepare && r->key == key && r->index == local) {
                    prepare = *r;
                    break;
                }
            }
            hold(key, local, prepare, true);
        }
        kept.clear();
    }
    if (next == Role::owner) {
        kept.insert(e.own_open.begin(), e.own_open.end());  // (a copy's own from before its owner's list)
    }
    if (next == Role::owner || !before_list) {
        e.own_open = std::move(kept);
    }
    e.held.clear();
    e.given.clear();
    e.parked.clear();
    e.shot_for_owner.clear();
    e.records.Clear();
    e.started = false;
    e.planned = 0;
    return resend;
}

void Table::PutBackOrphan(Entry& e, const Orphan& o) {
    Todo t;
    t.shot.kind = Kind::sleep;
    t.shot.key = o.key;
    t.put_back = true;
    t.local = o.local;
    e.queue.push_back(t);
    counts_.own_put_back += o.own ? 1 : 0;
    if (++counts_.orphan_put_back <= 8) {
        Note(e.member.name + ": shots: record " + std::to_string(o.local) + " of key " + Hex(o.key) +
             " our own AI held is put back (its node asked again, or the owner's prepare did not take it in time)");
    }
}

void Table::TakeOrphans(Entry& e, std::uint64_t now_ms) {
    // Unclaimed for kOrphanMs: put back (the owner's AI went on without a prepare of that key).
    for (auto o = e.orphans.begin(); o != e.orphans.end();) {
        if (o->since_ms == 0) {
            o->since_ms = now_ms;
        }
        if (now_ms - o->since_ms < kOrphanMs) {
            ++o;
            continue;
        }
        PutBackOrphan(e, *o);
        o = e.orphans.erase(o);
    }
    // The owner's next prepare of an orphan's key takes it: no prepare is made, our node goes on with the record it
    // holds, and the owner's shoot of that record is carried by our node's own shoot (as a given record).
    while (!e.queue.empty() && !e.orphans.empty()) {
        const Todo f = e.queue.front();
        if (f.put_back || f.shot.kind != Kind::prepare || f.shot.index < 0) {
            break;
        }
        const auto o = std::find_if(e.orphans.begin(), e.orphans.end(),
                                    [&f](const Orphan& x) { return x.key == f.shot.key; });
        if (o == e.orphans.end()) {
            break;
        }
        const RecordKey record{f.shot.key, f.shot.index};
        e.records.Took(record.first, record.second, o->local);
        e.held[record] = Held{o->local, f.shot};
        e.given.insert(o->local);
        if (++counts_.orphan_taken == 1) {
            Note(e.member.name + ": shots: the owner's prepare of key " + Hex(f.shot.key) + " (owner seq " +
                 std::to_string(f.shot.seq) + ") takes record " + std::to_string(o->local) +
                 " our own AI still holds (boss-3p G3)");
        }
        e.orphans.erase(o);
        e.queue.pop_front();
    }
}

bool Table::AskAgain(Entry& e, Todo t, std::uint64_t now_ms, bool front_in_flight) {
    if (t.refused_ms == 0) {
        t.refused_ms = std::max<std::uint64_t>(now_ms, 1);
        ++counts_.asked_again;
    } else if (now_ms - t.refused_ms >= kRetryMs) {
        return false;
    }
    std::size_t at = std::min<std::size_t>(front_in_flight ? 1 : 0, e.queue.size());
    for (; at < e.queue.size(); ++at) {
        const Todo& q = e.queue[at];
        if (q.put_back || q.end || q.shot.key != t.shot.key) {
            continue;
        }
        const std::int32_t record = q.shot.kind == Kind::prepare ? q.shot.index : q.shot.asked;
        if (record >= 0 && record != t.shot.index) {
            continue;
        }
        if (q.shot.kind == Kind::sleep && record == t.shot.index) {
            ++counts_.prepare_over;
            return true;  // the owner put it back unshot: nothing to make any more
        }
        break;
    }
    // The calls behind it that are not of its key do not wait for it.
    const std::uint32_t key = t.shot.key;
    const auto from = e.queue.insert(e.queue.begin() + static_cast<std::ptrdiff_t>(at), std::move(t));
    std::stable_partition(from, e.queue.end(),
                          [key](const Todo& q) { return q.put_back || q.end || q.shot.key != key; });
    return true;
}

void Table::Follow(CoopPuppet::Guest& guest, Entry& e, std::uint64_t now_ms) {
    const bool ours = e.member.role == Role::owner;
    if (e.leftover || (ours ? e.own_open.empty() : e.member.role != Role::copy || e.held.empty())) {
        return;
    }
    std::uint64_t components = 0, shooter = 0, maker = 0;
    if (!guest.Read(e.member.actor + addr::kActorComponents, &components, sizeof components) || components == 0 ||
        !guest.Read(components + addr::kComponentShooter, &shooter, sizeof shooter) || shooter == 0 ||
        !guest.Read(shooter + addr::kShooterOwner, &maker, sizeof maker) || maker != e.member.actor) {
        return;
    }
    const auto asleep = [&](std::uint32_t key, std::int32_t local) {
        const auto state = CoopShotReflect::RecordState(guest, shooter, key, local);
        return state && *state == 0;
    };
    if (ours) {
        for (auto o = e.own_open.begin(); o != e.own_open.end();) {
            if (!asleep(o->first, o->second)) {
                ++o;
                continue;
            }
            Add(e.mine, Kind::sleep, o->first, o->second, o->second, nullptr, 0);
            e.mine_at.push_back(now_ms);
            while (e.mine_at.size() > e.mine.recent.size()) {
                e.mine_at.pop_front();
            }
            if (++counts_.owner_put_back == 1) {
                Note(e.member.name + ": shots: our game put record " + std::to_string(o->second) + " of key " +
                     Hex(o->first) + " back with its attack: sent as a sleep");
            }
            o = e.own_open.erase(o);
        }
        return;
    }
    std::vector<std::pair<RecordKey, Held>> gone;
    for (const auto& [record, h] : e.held) {
        if (asleep(record.first, h.local)) {
            gone.emplace_back(record, h);
        }
    }
    for (const auto& [record, h] : gone) {
        EraseHeld(e, record);
        e.records.Slept(record.first, record.second);
        if (h.remade || e.queue.size() >= kMaxQueued) {
            continue;  // (once: a boss whose game keeps putting it back)
        }
        if (++counts_.remade == 1) {
            Note(e.member.name + ": shots: our game put back record " + std::to_string(h.local) + " of key " +
                 Hex(record.first) + ", which the owner still holds: prepared again");
        }
        Todo t;
        t.shot = h.prepare;
        t.remade = true;
        (void)AskAgain(e, std::move(t), now_ms, false);
    }
}

void Table::EndOldShot(CoopPuppet::Guest& guest, Entry& e, std::uint64_t now_ms) {
    if (e.leftover || e.member.role != Role::copy) {
        return;
    }
    const auto refused = [](const Todo& t) {
        return t.shot.kind == Kind::prepare && !t.put_back && !t.end && t.refused_ms != 0 && t.shot.index >= 0;
    };
    if (std::none_of(e.queue.begin(), e.queue.end(), refused)) {
        return;
    }
    std::uint64_t components = 0, shooter = 0, maker = 0;
    if (!guest.Read(e.member.actor + addr::kActorComponents, &components, sizeof components) || components == 0 ||
        !guest.Read(components + addr::kComponentShooter, &shooter, sizeof shooter) || shooter == 0 ||
        !guest.Read(shooter + addr::kShooterOwner, &maker, sizeof maker) || maker != e.member.actor) {
        return;
    }
    for (const Todo& t : e.queue) {
        if (!refused(t)) {
            continue;
        }
        const std::uint32_t key = t.shot.key;
        // Our own sleep of that key goes first: it frees a record.
        if (std::any_of(e.queue.begin(), e.queue.end(),
                        [key](const Todo& q) { return (q.put_back || q.end) && q.shot.key == key; })) {
            continue;
        }
        const auto kept = [&](std::int32_t local) {
            return std::any_of(e.held.begin(), e.held.end(),
                               [&](const auto& h) { return h.first.first == key && h.second.local == local; }) ||
                   std::any_of(e.orphans.begin(), e.orphans.end(),
                               [&](const Orphan& o) { return o.key == key && o.local == local; });
        };
        // The shot of the owner's record it prepares now (its last one is over), else one that is no owner's record
        // (shot before this owner's list): with every record of ours used, one of ours is over in the owner's game.
        std::int32_t old = -1, unnamed = -1;
        bool free = false;
        for (std::int32_t i = 0; i < 32 && !free; ++i) {
            const auto state = CoopShotReflect::RecordState(guest, shooter, key, i);
            if (!state) {
                break;
            }
            free = *state == 0;  // asleep, or going to sleep: the prepare is only asked again
            if (*state < 2 || *state > 4 || kept(i)) {
                continue;  // (5: the game's sleep refuses it)
            }
            const auto owners = e.records.Owner(key, i);
            if (owners && *owners == t.shot.index) {
                old = i;
            } else if (!owners && unnamed < 0) {
                unnamed = i;
            }
        }
        if (old < 0 && now_ms - t.refused_ms >= kUnnamedMs) {
            old = unnamed;
        }
        if (free || old < 0) {
            continue;
        }
        if (++counts_.old_shot_ended == 1) {
            Note(e.member.name + ": shots: the owner prepares key " + Hex(key) + " again (owner seq " +
                 std::to_string(t.shot.seq) + "), its last shot still flies here (our record " + std::to_string(old) +
                 "): ended, so the new one is made");
        }
        Todo end;
        end.shot.kind = Kind::sleep;
        end.shot.key = key;
        end.put_back = true;
        end.local = old;
        e.queue.push_front(end);
        return;  // (one a frame)
    }
}

bool Table::GivePlace(Entry& e, Shot& shot, const Reader& read) {
    if (!PlaceUnset(shot)) {
        return true;
    }
    char at[64];
    std::array<float, 3> boss{};
    if (!read(e.member.actor + addr::kActorPosition, boss.data(), sizeof boss) ||
        !std::isfinite(boss[0] + boss[1] + boss[2])) {
        if (++counts_.not_placed <= 8) {
            Note(e.member.name + ": rally: the owner's prepare of key " + Hex(shot.key) + " (owner seq " +
                 std::to_string(shot.seq) + ") has no place and our boss's was not read: not made");
        }
        return false;
    }
    // Where its ball was last seen here, when that is at our boss (his parry: the owner's ball is at him).
    std::array<float, 3> place = boss;
    const char* where = "our boss's place";
    if (const auto seen = e.last_place.find({shot.key, shot.index}); seen != e.last_place.end()) {
        const std::array<float, 3>& p = seen->second;
        const float d = std::hypot(p[0] - boss[0], p[1] - boss[1], p[2] - boss[2]);
        if (std::isfinite(d) && d <= kPassM) {
            place = p;
            where = "where it was last seen here at him";
        }
    }
    SetPlace(shot, place);
    ++counts_.placed;
    std::snprintf(at, sizeof at, "%.2f %.2f %.2f", static_cast<double>(place[0]), static_cast<double>(place[1]),
                  static_cast<double>(place[2]));
    Note(e.member.name + ": rally: the owner prepared a ball in flight (key " + Hex(shot.key) + ", owner record " +
         std::to_string(shot.index) + ", seq " + std::to_string(shot.seq) + "): no place of its own, made here at " + at +
         " (" + where + ")");
    return true;
}

void Table::KeepPlaces(CoopPuppet::Guest& guest, Entry& e) {
    std::uint64_t components = 0, shooter = 0;
    std::array<float, 3> boss{};
    if (e.last_prepare.empty() || !guest.Read(e.member.actor + addr::kActorComponents, &components, sizeof components) ||
        components == 0 || !guest.Read(components + addr::kComponentShooter, &shooter, sizeof shooter) || shooter == 0 ||
        !guest.Read(e.member.actor + addr::kActorPosition, boss.data(), sizeof boss)) {
        return;
    }
    for (const auto& [record, prepare] : e.last_prepare) {
        const auto local = e.records.Local(record.first, record.second);
        const auto state = local ? CoopShotReflect::RecordState(guest, shooter, record.first, *local) : std::nullopt;
        if (!state || (*state != 2 && *state != 4)) {
            continue;  // (2: shot, 4: sent back)
        }
        std::array<float, 3> ball{};
        const std::uint64_t shot = CoopShotReflect::RecordShot(guest, shooter, record.first, *local);
        if (shot == 0 || !guest.Read(shot + addr::kActorPosition, ball.data(), sizeof ball)) {
            continue;
        }
        const float d = std::hypot(ball[0] - boss[0], ball[1] - boss[1], ball[2] - boss[2]);
        if (!std::isfinite(d) || d > kPassM) {
            continue;
        }
        if (*state == 4) {
            e.last_place[record] = ball;  // on its way back to him: the newest
        } else {
            e.last_place.try_emplace(record, ball);  // on its way out: where it left him
        }
    }
}

void Table::SayOver(CoopPuppet::Guest& guest, Entry& e) {
    if (e.member.guard) {
        return;  // (a guard shot's hit counts in the returner's game: nothing waits for it)
    }
    std::uint64_t components = 0, shooter = 0;
    for (const auto& [record, seq] : e.shoot_seq) {
        if (const auto said = e.over_said.find(record); said != e.over_said.end() && said->second == seq) {
            continue;
        }
        const auto local = e.records.Local(record.first, record.second);
        const auto index = local ? e.records.Owner(record.first, *local) : std::nullopt;
        if (!index) {
            continue;
        }
        if (shooter == 0 &&
            (!guest.Read(e.member.actor + addr::kActorComponents, &components, sizeof components) || components == 0 ||
             !guest.Read(components + addr::kComponentShooter, &shooter, sizeof shooter) || shooter == 0)) {
            return;
        }
        if (!NotFlying(guest, shooter, record.first, *local)) {
            continue;  // (in flight, or not read)
        }
        e.over_said[record] = seq;
        const RecordKey owners{record.first, *index};
        const auto back = e.returned.find(owners);
        if ((back != e.returned.end() && back->second.seq == seq) || e.reflected.contains(owners) ||
            e.ended.contains(owners) || returns_.size() >= kMaxQueued) {
            continue;  // sent back, by our Link or for the owner
        }
        Return out;
        out.actor = e.member.actor;
        out.rally.key = record.first;
        out.rally.index = *index;
        out.rally.seq = seq;
        out.over = true;
        out.ball = CoopShotReflect::RecordShot(guest, shooter, record.first, *local);
        returns_.push_back(out);
    }
}

void Table::NewBall(Entry& e, RecordKey record, std::int32_t local) {
    std::erase_if(e.reflected, [&](const auto& kv) {
        return kv.first == record ||
               (kv.first.first == record.first && (record.second < 0 || kv.second.local == local));
    });
    e.ended.erase(record);
    e.last_place.erase(record);
}

void Table::EraseHeld(Entry& e, RecordKey record) {
    // A shoot or sleep that asked < 0 ("the first prepared one") ends the key's lowest record, as IndexMap::Local.
    auto h = record.second >= 0 ? e.held.find(record) : e.held.lower_bound({record.first, 0});
    if (h == e.held.end() || h->first.first != record.first) {
        return;
    }
    e.given.erase(h->second.local);
    e.last_prepare[h->first] = h->second.prepare;
    e.held.erase(h);
}

void Table::Publish(std::span<const Member> members, std::uint64_t now_ms) {
    std::lock_guard lock(mutex_);
    if (!on_) {
        return;
    }
    std::map<std::uint64_t, Entry> next;
    for (const Member& m : members) {
        auto it = entries_.find(m.actor);
        const bool seen = it != entries_.end();
        Entry e = seen ? std::move(it->second) : Entry{};
        if (seen && (e.member.role != m.role || e.member.owner != m.owner)) {
            Note(m.name + ": shots: " +
                 (m.role == Role::owner ? std::string("ours now: our own AI's shots run and are sent")
                                        : "player " + std::to_string(m.owner) + "'s now: its shots come"));
            const std::uint64_t kept_before = counts_.kept_given;
            const std::uint64_t orphan_before = counts_.orphan_kept;
            const std::vector<Shot> resend = Restart(e, m.role);
            if (counts_.kept_given != kept_before || counts_.orphan_kept != orphan_before) {
                Note(m.name + ": shots: " + std::to_string(counts_.kept_given - kept_before) +
                     " record(s) our own AI holds kept for it, " +
                     std::to_string(counts_.orphan_kept - orphan_before) +
                     " kept awake for the new owner's prepare of that key (boss-3p G3)");
            }
            e.mine = {};
            e.mine_at.clear();
            e.mine_bodies.clear();
            e.bodies.clear();  // (the old owner's count)
            for (const Shot& p : resend) {
                Add(e.mine, Kind::prepare, p.key, p.asked, p.index, p.tail.data(), kPrepareTailSize);
                e.mine_at.push_back(now_ms);
                ++counts_.kept_sent;
            }
            if (!resend.empty()) {
                Note(m.name + ": shots: " + std::to_string(resend.size()) +
                     " kept record(s)' prepare in our first list (the copies make it, then our shoot of it)");
            }
        }
        e.member = m;
        e.leftover = false;
        next.emplace(m.actor, std::move(e));
    }
    // boss-3p G2: a part left at the session's end keeps its entry until its put-backs are made (Step).
    for (auto& [actor, e] : entries_) {
        if (e.leftover && !e.queue.empty() && next.find(actor) == next.end()) {
            next.emplace(actor, std::move(e));
        }
    }
    entries_ = std::move(next);
}

void Table::EndSession() {
    std::lock_guard lock(mutex_);
    std::map<std::uint64_t, Entry> left;
    for (auto& [actor, e] : entries_) {
        if (!on_ || e.member.role != Role::copy) {
            continue;  // (ours: its own AI's records are its own game's already)
        }

        (void)Restart(e, Role::owner);  // (the kept prepares are for copies: none any more)
        std::erase_if(e.queue, [](const Todo& t) { return !t.put_back; });
        if (e.queue.empty()) {
            continue;
        }
        counts_.session_end_put_back += e.queue.size();
        Note(e.member.name + ": shots: the session ended: " + std::to_string(e.queue.size()) +
             " record(s) prepared for the old owner go back, our own AI's kept");
        e.parked.clear();
        e.bodies.clear();
        e.leftover = true;
        left.emplace(actor, std::move(e));
    }
    entries_ = std::move(left);
}

Answer Table::OnCall(const Reader& read, Kind kind, std::uint64_t x0, std::uint64_t x1, std::uint64_t x2,
                     bool module_call, Seen* seen, const Writer& write, std::uint64_t main_base) {
    *seen = {};
    std::lock_guard lock(mutex_);
    std::uint64_t actor = 0;
    if (!on_ || x0 == 0 || entries_.empty() || !read(x0 + addr::kShooterOwner, &actor, sizeof actor)) {
        return {};
    }
    const auto it = entries_.find(actor);
    if (actor == 0 || it == entries_.end() || it->second.leftover) {
        return {};  // no synced boss part's shooter (solo, an enemy, a bullet's own, G2's leftover): the game's own
    }
    if (module_call && in_flight_ == x0) {
        return {};  // our caller's: the owner's shot, made here
    }
    Entry& e = it->second;
    Seen s;
    s.kind = kind;
    s.actor = actor;
    bool ok = true;
    if (kind == Kind::sleep) {
        s.key = static_cast<std::uint32_t>(x1);
        s.asked = static_cast<std::int32_t>(x2);
    } else {
        const bool prepare = kind == Kind::prepare;
        ok = x1 != 0 && read(x1 + (prepare ? addr::kPrepareKey : addr::kShootKey), &s.key, 4) &&
             read(x1 + (prepare ? addr::kPrepareIndex : addr::kShootIndex), &s.asked, 4) &&
             read(x1 + (prepare ? addr::kPrepareTail : addr::kShootTail), s.tail.data(),
                  prepare ? kPrepareTailSize : kShootTailSize);
        if (ok) {
            Kept k;
            k.shooter = x0;
            k.block.at = x1;
            k.block.bytes.resize(prepare ? addr::kPrepareSize : addr::kShootSize);
            if (read(x1, k.block.bytes.data(), k.block.bytes.size())) {
                if (e.member.role == Role::owner && bodies_on_) {
                    std::optional<std::string> name = std::string{};
                    if (prepare) {
                        std::uint64_t name_at = 0;
                        std::memcpy(&name_at, k.block.bytes.data() + addr::kPrepareName, sizeof name_at);
                        name = ReadName(read, name_at);
                    }
                    if (name) {
                        s.body = ReadBody(kind, k.block.bytes, x1, *name, main_base, &s.no_body);
                    } else {
                        s.no_body = "its name was not read";
                    }
                }
                const bool first = !e.templates.contains({kind, s.key});
                e.templates[{kind, s.key}] = std::move(k);
                if (first) {
                    Note(e.member.name + ": shots: " + Name(kind) + " block of key " + Hex(s.key) + " kept");
                }
            }
        }
    }
    if (!ok) {
        return {};  // not read: the game's own call runs, nothing is kept
    }
    if (e.member.role == Role::owner) {
        s.valid = true;
        *seen = s;
        return {};
    }
    // design-boss-rally-0151 P-A (PA-3): a ball the owner sent back flies on here as the owner's; our own AI's sleep
    // or shoot of its record is not run (the owner's sleep, or our end of it at the boss, ends it).
    if (kind != Kind::prepare) {
        for (const auto& [record, r] : e.reflected) {
            if (record.first == s.key && (s.asked < 0 || r.local == s.asked)) {
                if (++counts_.own_reflected_refused == 1) {
                    Note(e.member.name + ": shots: our own AI's " + Name(kind) + " of a ball the owner sent back (key " +
                         Hex(s.key) + ", our record " + std::to_string(r.local) + ") is not run");
                }
                return OwnCall(Role::copy, kind, false);
            }
        }
    }
    // boss-3p G3: a record our node holds as an orphan. Our own AI asks prepare of its key: its node holds no record
    // of that key any more, so it goes back. Its sleep by our own AI: the node let it go (the game's own sleep runs).
    // Its shoot before the owner's list came: not run (its bullet is the owner's to decide; our node waits at its
    // Shoot node and carries the owner's shoot of it once taken).
    if (kind == Kind::prepare) {
        for (auto o = e.orphans.begin(); o != e.orphans.end();) {
            if (o->key != s.key) {
                ++o;
                continue;
            }
            PutBackOrphan(e, *o);
            o = e.orphans.erase(o);
        }
    } else if (!e.orphans.empty()) {
        const auto o = std::find_if(e.orphans.begin(), e.orphans.end(), [&s](const Orphan& x) {
            return x.key == s.key && (s.asked < 0 || x.local == s.asked);
        });
        if (o != e.orphans.end() && kind == Kind::sleep) {
            e.orphans.erase(o);
            return {};
        }
        if (o != e.orphans.end() && !e.started) {
            ++counts_.copy_skipped;
            return OwnCall(Role::copy, kind, false);
        }
    }
    if (!e.started) {
        ++counts_.copy_own_ran;
        // Before the owner's first list: our own AI's call runs, and what it holds is tracked (OnDone).
        s.before_list = true;
        s.valid = true;
        *seen = s;
        return {};
    }
    // Our own AI goes on with the owner's shots (header: a copy's own AI goes on). Its prepare: a record we
    // prepared for the owner of this key, each once (the node stores it and goes on to its Shoot node).
    if (kind == Kind::prepare) {
        std::erase_if(e.given, [&e](std::int32_t r) {
            return std::none_of(e.held.begin(), e.held.end(), [r](const auto& h) { return h.second.local == r; });
        });
        for (const auto& [record, h] : e.held) {
            const std::int32_t local = h.local;
            if (record.first == s.key && local >= 0 && !e.given.contains(local)) {
                e.given.insert(local);
                if (++counts_.own_given == 1) {
                    Note(e.member.name + ": shots: our own AI's prepare of key " + Hex(s.key) + " takes the owner's (record " +
                         std::to_string(local) + ")");
                }
                return {true, static_cast<std::uint64_t>(static_cast<std::int64_t>(local))};
            }
        }
        // None held: the owner's next prepare of this key, made in our own AI's call (twinrova-286): the record the
        // owner's caller asked and the owner's place written into this node's params, then the game's own prepare
        // runs and the node holds what it answers. No block is needed for it.
        const bool front_in_flight = pending_ == Pending::call && pending_actor_ == actor;
        if (!e.queue.empty() && write && !front_in_flight) {
            Todo& f = e.queue.front();
            // fix-rally-ball-origin-0152: this node's params name no bone or socket: the owner's place is the place.
            std::uint64_t name_at = 0;
            char first = 1;
            const bool unnamed = read(x1 + addr::kPrepareName, &name_at, sizeof name_at) && name_at != 0 &&
                                 read(name_at, &first, 1) && first == 0;
            if (!f.put_back && f.shot.kind == Kind::prepare && f.shot.key == s.key && f.shot.index >= 0 &&
                (!unnamed || GivePlace(e, f.shot, read)) &&
                write(x1 + addr::kPrepareIndex, &f.shot.asked, 4) &&
                write(x1 + addr::kPrepareTail, f.shot.tail.data(), kPrepareTailSize)) {
                s.carry = true;
                s.owner = f.shot;
                s.refused_ms = f.refused_ms;
                s.remade = f.remade;
                s.valid = true;
                e.queue.pop_front();
                *seen = s;
                return {};
            }
        }
    }
    if (kind == Kind::shoot) {
        // The owner's next shoot of this key, made in our own AI's call: the owner's key, our record and the
        // owner's place written into this node's params, then the game's own shoot runs. From the queue's front,
        // else one parked for it (no shoot block here; twinrova-286), of the record our node asks (< 0: any).
        const bool front_in_flight = pending_ == Pending::call && pending_actor_ == actor;
        std::deque<Todo>* from = nullptr;
        std::size_t at = 0;
        std::optional<std::int32_t> local;
        if (!e.queue.empty() && !front_in_flight) {
            const Todo& q = e.queue.front();
            if (!q.put_back && q.shot.kind == Kind::shoot && q.shot.key == s.key) {
                local = e.records.Local(q.shot.key, q.shot.asked);
                from = local ? &e.queue : nullptr;
            }
        }
        for (std::size_t i = 0; from == nullptr && i < e.parked.size(); ++i) {
            const Todo& q = e.parked[i];
            if (q.shot.key == s.key && (s.asked < 0 || q.local < 0 || q.local == s.asked)) {
                local = e.records.Local(q.shot.key, q.shot.asked);
                if (local) {
                    from = &e.parked;
                    at = i;
                }
            }
        }
        if (from != nullptr && write) {
            const Todo& f = (*from)[at];
            const std::int32_t index = *local;
            if (write(x1 + addr::kShootKey, &f.shot.key, 4) && write(x1 + addr::kShootIndex, &index, 4) &&
                write(x1 + addr::kShootTail, f.shot.tail.data(), kShootTailSize)) {
                // design-ganon-copy-shots-0144: the owner's other plain words too (the shot's vector), not the key and
                // record above, when this node's block is of the same class.
                std::uint64_t vtable = 0;
                constexpr std::size_t kHead = addr::kShootKey - addr::kShootPlain;
                constexpr std::size_t kRest = addr::kShootIndex + 4 - addr::kShootPlain;
                if (const Body* b = BodyOf(e, f.shot);
                    b != nullptr && b->plain.size() > kRest && read(x1, &vtable, sizeof vtable) &&
                    ShootClass(vtable, main_base) == b->cls) {
                    s.carry_body = write(x1 + addr::kShootPlain, b->plain.data(), kHead) &&
                                   write(x1 + addr::kShootPlain + kRest, b->plain.data() + kRest, b->plain.size() - kRest);
                }
                s.carry = true;
                s.owner = f.shot;
                s.local = index;
                s.valid = true;
                from->erase(from->begin() + static_cast<std::ptrdiff_t>(at));
                *seen = s;
                return {};
            }
        }
        // A record we shot for the owner already: our AI's shoot of it is answered as the game answered ours.
        for (auto so = e.shot_for_owner.begin(); so != e.shot_for_owner.end(); ++so) {
            if (so->first.first == s.key && (s.asked < 0 || so->first.second == s.asked)) {
                e.shot_for_owner.erase(so);
                ++counts_.own_shot;
                return {true, 1};
            }
        }
    }
    ++counts_.copy_skipped;
    return OwnCall(Role::copy, kind, false);
}

std::optional<std::int32_t> Table::LocalRecord(std::uint64_t actor, std::uint32_t key, std::int32_t index) const {
    std::lock_guard lock(mutex_);
    const auto it = entries_.find(actor);
    return it == entries_.end() || it->second.member.role != Role::copy ? std::nullopt
                                                                        : it->second.records.Local(key, index);
}

void Table::OnDone(const Seen& seen, std::uint64_t x0, std::uint64_t now_ms) {
    if (!seen.valid) {
        return;
    }
    std::lock_guard lock(mutex_);
    const auto it = entries_.find(seen.actor);
    if (seen.carry) {
        // A copy's own shoot that carried the owner's.
        if (!on_ || it == entries_.end() || it->second.member.role != Role::copy) {
            return;
        }
        Entry& e = it->second;
        if (seen.kind == Kind::prepare) {
            // Our own AI's prepare that carried the owner's: the node holds the answer (given), and the owner's
            // shoot of that record maps to it.
            if (!Took(Kind::prepare, x0)) {
                Todo t;
                t.shot = seen.owner;
                t.refused_ms = seen.refused_ms;
                t.remade = seen.remade;
                if (!AskAgain(e, std::move(t), now_ms, pending_ == Pending::call && pending_actor_ == seen.actor)) {
                    ++counts_.refused;
                    e.records.Slept(seen.owner.key, seen.owner.index);
                }
                return;
            }
            const auto local = static_cast<std::int32_t>(x0);
            ++counts_.made;
            if (++counts_.prepare_carried == 1) {
                Note(e.member.name + ": shots: our own AI's prepare carried the owner's (key " + Hex(seen.owner.key) +
                     ", owner seq " + std::to_string(seen.owner.seq) + ", our record " + std::to_string(local) + ")");
            }
            const RecordKey record{seen.owner.key, seen.owner.index};
            if (const auto old = e.held.find(record); old != e.held.end() && old->second.local != local) {
                // The owner freed it unsaid; our node asked again, so it holds the old one no more: it goes back.
                Orphan o;
                o.key = record.first;
                o.local = old->second.local;
                ++counts_.reclaimed;
                EraseHeld(e, record);
                PutBackOrphan(e, o);
            }
            e.records.Took(record.first, record.second, local);
            e.held[record] = Held{local, seen.owner, seen.remade};
            NewBall(e, record, local);
            e.given.insert(local);
            return;
        }
        const RecordKey record{seen.owner.key, seen.owner.asked};
        if (Took(Kind::shoot, x0)) {
            ++counts_.made;
            e.shoot_seq[record] = seen.owner.seq;
            NewBall(e, record, seen.owner.asked >= 0 ? e.records.Local(record.first, record.second).value_or(-1) : -1);
            counts_.body_carried += seen.carry_body ? 1 : 0;
            if (++counts_.own_carried == 1) {
                Note(e.member.name + ": shots: our own AI's shoot carried the owner's (key " + Hex(seen.owner.key) +
                     ", owner seq " + std::to_string(seen.owner.seq) + ")");
            }
        } else {
            ++counts_.refused;
        }
        EraseHeld(e, record);
        return;
    }
    const auto end_open = [](std::set<RecordKey>& open, Kind kind, std::uint32_t key, std::int32_t index) {
        if (kind == Kind::prepare) {
            open.insert({key, index});
        } else if (index >= 0) {
            open.erase({key, index});
        } else if (const auto o = open.lower_bound({key, 0}); o != open.end() && o->first == key) {
            open.erase(o);  // "the first prepared one" of that key
        }
    };
    if (seen.before_list) {
        // A copy's own call from before the owner's list (row 1005: Ganon's, Phantom Ganon's prepare refused from
        // the owner's seq 1): a record its node prepared then and did not shoot or sleep stays awake. Untracked, it
        // used up the key's records, and the owner's prepare of that key found none free.
        if (!on_ || it == entries_.end() || it->second.member.role != Role::copy || !Took(seen.kind, x0)) {
            return;
        }
        Entry& e = it->second;
        const std::int32_t index = seen.kind == Kind::prepare ? static_cast<std::int32_t>(x0) : seen.asked;
        if (e.started && seen.kind == Kind::prepare) {
            Orphan o;  // the list came meanwhile: an orphan at once (Receive's)
            o.key = seen.key;
            o.local = index;
            o.own = true;
            e.orphans.push_back(o);
            ++counts_.orphan_kept;
            ++counts_.before_list_kept;
            return;
        }
        if (e.started) {
            // The list came meanwhile and made this record an orphan (Receive): shot or slept now, it is not awake
            // any more (kept, the owner's prepare would take a freed record, or its put-back sleep another's).
            const auto o = std::find_if(e.orphans.begin(), e.orphans.end(), [&seen, index](const Orphan& x) {
                return x.own && x.key == seen.key && (index < 0 || x.local == index);
            });
            if (o != e.orphans.end()) {
                e.orphans.erase(o);
            }
            return;
        }
        end_open(e.own_open, seen.kind, seen.key, index);
        return;
    }
    if (!on_ || it == entries_.end() || it->second.member.role != Role::owner) {
        return;
    }
    if (!Took(seen.kind, x0)) {
        ++counts_.owner_refused;
        return;
    }
    Entry& e = it->second;
    const std::int32_t index = seen.kind == Kind::prepare ? static_cast<std::int32_t>(x0) : seen.asked;
    // Our own AI's open records (put back if the part is handed to another player before it shoots them).
    end_open(e.own_open, seen.kind, seen.key, index);
    Add(e.mine, seen.kind, seen.key, seen.asked, index, seen.tail.data(),
        seen.kind == Kind::prepare ? kPrepareTailSize : seen.kind == Kind::shoot ? kShootTailSize : 0);
    e.mine_at.push_back(now_ms);
    while (e.mine_at.size() > e.mine.recent.size()) {
        e.mine_at.pop_front();
    }
    if (seen.kind == Kind::sleep) {
        for (auto& [record, back] : e.returned) {
            if (record.first == seen.key && (index < 0 || record.second == index)) {
                back.slept = true;
            }
        }
    }
    if (seen.kind == Kind::shoot) {
        e.shoot_seq[{seen.key, index}] = e.mine.seq;  // design-boss-rally-0151 P-A: a return names it
    }
    if (seen.body) {
        Body body = *seen.body;
        body.seq = e.mine.seq;
        e.mine_bodies.emplace_back(now_ms, std::move(body));
        while (e.mine_bodies.size() > kMaxShots) {
            e.mine_bodies.pop_front();
        }
    } else if (!seen.no_body.empty() && no_body_said_.insert({seen.kind, seen.key}).second) {
        Note(e.member.name + ": shots: our " + Name(seen.kind) + " of key " + Hex(seen.key) +
             " is sent with no body (" + seen.no_body + "): a copy needs its own AI's block for it");
    }
    ++counts_.owner_kept;
    if (e.mine.seq == 1) {
        Note(e.member.name + ": shots: our first (" + Name(seen.kind) + ", key " + Hex(seen.key) + ") is sent");
    }
}

std::optional<Shots> Table::OwnerShots(std::uint64_t actor, std::uint64_t now_ms) const {
    std::lock_guard lock(mutex_);
    const auto it = entries_.find(actor);
    if (!on_ || it == entries_.end() || it->second.member.role != Role::owner) {
        return std::nullopt;
    }
    const Entry& e = it->second;
    Shots out;
    out.seq = e.mine.seq;
    for (std::size_t i = 0; i < e.mine.recent.size() && i < e.mine_at.size(); ++i) {
        if (now_ms - e.mine_at[i] <= kKeepMs) {
            out.recent.push_back(e.mine.recent[i]);
        }
    }
    return out;
}

std::optional<Bodies> Table::OwnerBodies(std::uint64_t actor, std::uint64_t now_ms) const {
    std::lock_guard lock(mutex_);
    const auto it = entries_.find(actor);
    if (!on_ || !bodies_on_ || it == entries_.end() || it->second.member.role != Role::owner) {
        return std::nullopt;
    }
    std::vector<Body> young;
    for (const auto& [at, body] : it->second.mine_bodies) {
        if (now_ms - at <= kBodyMs) {
            young.push_back(body);
        }
    }
    if (young.empty()) {
        return std::nullopt;
    }
    return FitBodies(young);
}

void Table::ReceiveBodies(std::uint64_t actor, const Bodies& bodies) {
    std::lock_guard lock(mutex_);
    const auto it = entries_.find(actor);
    if (!on_ || !bodies_on_ || it == entries_.end() || it->second.member.role != Role::copy) {
        return;
    }
    std::map<std::uint32_t, Body>& have = it->second.bodies;
    for (const Body& b : bodies.recent) {
        have.insert_or_assign(b.seq, b);
    }
    while (have.size() > 2 * kMaxQueued) {
        have.erase(have.begin());
    }
}

void Table::Receive(std::uint64_t actor, const Shots& shots) {
    std::lock_guard lock(mutex_);
    const auto it = entries_.find(actor);
    if (!on_ || it == entries_.end() || it->second.member.role != Role::copy) {
        return;
    }
    Entry& e = it->second;
    const bool was_started = e.started;
    if (shots.seq < e.planned) {
        e.bodies.clear();  // (the owner counts from its start again: another shot's bodies)
    }
    Planned plan = Plan(shots, e.planned, e.started);
    if (plan.restarted && was_started) {
        ++counts_.restarts;
        Restart(e, Role::copy);
    }
    if (!was_started) {
        Note(e.member.name + ": shots: the owner's list came: our own AI's shots are answered, the owner's made");
        // What our own AI prepared before it and still holds: its node waits at its Shoot node. Kept awake as an
        // orphan (boss-3p G3): the owner's next prepare of that key takes it, else it goes back (TakeOrphans).
        for (const auto& [key, local] : e.own_open) {
            Orphan o;
            o.key = key;
            o.local = local;
            o.own = true;
            e.orphans.push_back(o);
            ++counts_.orphan_kept;
            ++counts_.before_list_kept;
        }
        if (!e.own_open.empty()) {
            Note(e.member.name + ": shots: " + std::to_string(e.own_open.size()) +
                 " record(s) our own AI prepared before the owner's list kept awake for the owner's prepare of that key");
        }
        e.own_open.clear();
    }
    e.started = true;
    e.planned = plan.delivered;
    if (plan.open > 0) {
        if (counts_.open_made == 0) {
            Note(e.member.name + ": shots: started again with " + std::to_string(plan.open) +
                 " of the owner's open prepare(s): made, so its shoots of them are made too");
        }
        counts_.open_made += plan.open;
    }
    for (const Shot& s : plan.make) {
        Todo t;  // (a reflect: made with RequestChangeStateReflected, design-boss-rally-0151 P-A)
        t.shot = s;
        e.queue.push_back(t);
    }
    while (e.queue.size() > kMaxQueued) {
        e.queue.pop_front();
        ++counts_.dropped;
    }
}

const char* Table::NameOf(Verdict v) {
    switch (v) {
    case Verdict::applied: return "applied";
    case Verdict::not_owner: return "not ours";
    case Verdict::repeat: return "a repeat";
    case Verdict::too_soon: return "too soon";
    case Verdict::too_far: return "too far";
    case Verdict::stale: return "stale";
    }
    return "?";
}

namespace {
// The owner's seq of its newest shoot of `record` (a shoot that asked "the first prepared one" is kept under -1):
// the newer of the two names (an old shoot under the other name is over).
std::optional<std::uint32_t> SeqOf(const std::map<std::pair<std::uint32_t, std::int32_t>, std::uint32_t>& seqs,
                                   std::pair<std::uint32_t, std::int32_t> record) {
    const auto exact = seqs.find(record);
    const auto any = seqs.find({record.first, -1});
    if (exact == seqs.end() && any == seqs.end()) {
        return std::nullopt;
    }
    if (exact == seqs.end() || (any != seqs.end() && any->second > exact->second)) {
        return any->second;
    }
    return exact->second;
}
}  // namespace

Table::Verdict Table::ApplyReturn(std::uint64_t actor, const coop::protocol::RallyReturn& r, std::uint8_t from,
                                  std::optional<std::uint8_t> target, std::uint64_t now_ms, bool hold) {
    std::lock_guard lock(mutex_);
    const auto it = entries_.find(actor);
    if (!on_ || it == entries_.end() || it->second.member.role != Role::owner || it->second.leftover) {
        return Verdict::not_owner;
    }
    Entry& e = it->second;
    const RecordKey record{r.key, r.index};
    Verdict v = Verdict::applied;
    const auto seq = SeqOf(e.shoot_seq, record);
    const auto done = e.returned.find(record);
    if (!seq || *seq != r.seq || r.index < 0) {
        v = Verdict::stale;  // not the ball in flight now (an older shoot of that record, or none)
    } else if (done != e.returned.end() && done->second.seq == r.seq) {
        v = Verdict::repeat;  // the first return of that shoot won
    } else if (done != e.returned.end() && now_ms - done->second.at_ms < kReturnGuardMs) {
        v = Verdict::too_soon;
    } else if (target && *target != from && !(r.link_distance <= kNearM)) {
        v = Verdict::too_far;  // PA-6: not the player it flew at, and not at the ball
    }
    if (v != Verdict::applied) {
        if (++counts_.returns_refused <= 8) {
            char m[32];
            std::snprintf(m, sizeof m, "%.1f", static_cast<double>(r.link_distance));
            Note(e.member.name + ": rally: P" + std::to_string(from) + "'s return of key " + Hex(r.key) + " record " +
                 std::to_string(r.index) + " (seq " + std::to_string(r.seq) + ", " + m + " m from the ball) refused: " +
                 NameOf(v));
        }
        return v;
    }
    e.returned[record] = Returned{r.seq, now_ms};
    Todo t;
    t.shot.kind = Kind::reflect;
    t.shot.key = r.key;
    t.shot.asked = r.index;
    t.shot.index = r.index;
    t.local = r.index;
    if (hold) {
        t.shot.kind = Kind::sleep;  // the final volley: it never reaches the boss
        t.end = true;
        t.from = from;
        t.since_ms = now_ms;
        ++counts_.returns_held;
    } else {
        t.wait_until = now_ms + kPickWaitMs;  // R2: the next pick first (Picked)
    }
    // Before our own later calls (the ball is in flight now), but after a call already issued and not answered.
    const bool front_in_flight = pending_ == Pending::call && pending_actor_ == actor && !e.queue.empty();
    e.queue.insert(front_in_flight ? e.queue.begin() + 1 : e.queue.begin(), t);
    if (++counts_.returns_applied == 1) {
        Note(e.member.name + ": rally: P" + std::to_string(from) + " sent our ball back (key " + Hex(r.key) +
             " record " + std::to_string(r.index) + (hold ? "): held, ended here" : "): made here, its copies follow"));
    }
    return v;
}

std::optional<std::uint8_t> Table::NotFlying(CoopPuppet::Guest& guest, std::uint64_t shooter, std::uint32_t key,
                                             std::int32_t index) {
    const auto state = CoopShotReflect::RecordState(guest, shooter, key, index);
    return state && *state < CoopShotReflect::addr::kRecordStateShot ? state : std::nullopt;
}

void Table::Picked(std::uint64_t actor) {
    std::lock_guard lock(mutex_);
    const auto it = entries_.find(actor);
    if (it == entries_.end()) {
        return;
    }
    for (Todo& t : it->second.queue) {
        t.wait_until = 0;
    }
}

bool Table::OurReturn(CoopPuppet::Guest& guest, std::uint64_t ball, float link_distance, std::uint64_t now_ms,
                      bool hold) {
    std::lock_guard lock(mutex_);
    if (!on_ || ball == 0) {
        return false;
    }
    for (auto& [actor, e] : entries_) {
        if (e.leftover || e.member.role == Role::none) {
            continue;
        }
        const auto found = CoopShotReflect::FindRecord(guest, actor, ball);
        if (!found) {
            continue;
        }
        if (e.member.role == Role::owner) {
            // The game sent it back (our Link): listed for the copies, once per shoot.
            const RecordKey record{found->key, found->index};
            const auto seq = SeqOf(e.shoot_seq, record);
            const auto done = e.returned.find(record);
            if (!seq || (done != e.returned.end() && done->second.seq == *seq)) {
                return false;  // ours made by our caller (another player's), or listed already
            }
            e.reflected.erase(record);  // (a guard shot's: another player's return of an older one)
            e.returned[record] = Returned{*seq, now_ms};
            if (hold) {
                // The final volley: our game has sent it back already, so it is put to sleep on its way to the boss.
                Todo t;
                t.shot.kind = Kind::sleep;
                t.shot.key = found->key;
                t.shot.asked = found->index;
                t.shot.index = found->index;
                t.local = found->index;
                t.end = true;
                t.since_ms = now_ms;
                const bool front_in_flight = pending_ == Pending::call && pending_actor_ == actor && !e.queue.empty();
                e.queue.insert(front_in_flight ? e.queue.begin() + 1 : e.queue.begin(), t);
                ++counts_.returns_applied;
                ++counts_.returns_held;
                return true;
            }
            Add(e.mine, Kind::reflect, found->key, found->index, found->index, nullptr, 0);
            e.mine_at.push_back(now_ms);
            while (e.mine_at.size() > e.mine.recent.size()) {
                e.mine_at.pop_front();
            }
            ++counts_.returns_applied;
            return true;
        }
        // A copy: the owner's record and seq of our record.
        const bool by_owner = std::any_of(e.reflected.begin(), e.reflected.end(), [&found](const auto& x) {
            return x.first.first == found->key && x.second.local == found->index && !x.second.own;
        });
        const auto owner_index = e.records.Owner(found->key, found->index);
        const auto seq = owner_index ? SeqOf(e.shoot_seq, {found->key, *owner_index}) : std::nullopt;
        const RecordKey record{found->key, owner_index.value_or(-1)};
        const auto said = e.returned.find(record);
        if (by_owner || !seq || (said != e.returned.end() && said->second.seq == *seq)) {
            if (++counts_.returns_unsent <= 8) {
                Note(e.member.name + ": rally: our Link's return of key " + Hex(found->key) + " (our record " +
                     std::to_string(found->index) + ") not said: " +
                     (by_owner ? "the owner sent it back" : !seq ? "no shoot of the owner's known" : "said already"));
            }
            return false;
        }
        e.returned[record] = Returned{*seq, now_ms};
        {   // fix/boss-rally-fable-0152: it ends at our boss (PA-5), whether or not the owner's reflect ever comes.
            Reflected mine;
            mine.local = found->index;
            mine.since_ms = now_ms;
            mine.own = true;
            e.reflected[record] = mine;
        }
        Return out;
        out.actor = actor;
        out.rally.key = found->key;
        out.rally.index = *owner_index;
        out.rally.seq = *seq;
        out.rally.link_distance =  // (not read: far, so the owner does not take it as near)
            std::isfinite(link_distance) && link_distance >= 0.0f ? link_distance : std::numeric_limits<float>::max();
        if (returns_.size() < kMaxQueued) {
            returns_.push_back(out);
        }
        if (++counts_.returns_sent == 1) {
            Note(e.member.name + ": rally: our Link sent the owner's ball back (key " + Hex(found->key) + " record " +
                 std::to_string(*owner_index) + "): said to the owner");
        }
        return true;
    }
    return false;
}

std::uint64_t Table::BallOf(CoopPuppet::Guest& guest, std::uint64_t actor, std::uint32_t key, std::int32_t index) {
    std::uint64_t components = 0, shooter = 0;
    return actor != 0 && guest.Read(actor + addr::kActorComponents, &components, sizeof components) &&
                   components != 0 && guest.Read(components + addr::kComponentShooter, &shooter, sizeof shooter)
               ? CoopShotReflect::RecordShot(guest, shooter, key, index)
               : 0;
}

std::uint64_t Table::OverBall(CoopPuppet::Guest& guest, std::uint64_t actor,
                              const coop::protocol::RallyReturn& r) const {
    std::lock_guard lock(mutex_);
    const auto it = entries_.find(actor);
    if (!on_ || it == entries_.end() || it->second.member.role != Role::owner || it->second.leftover) {
        return 0;
    }
    const RecordKey record{r.key, r.index};
    const auto seq = SeqOf(it->second.shoot_seq, record);
    const auto back = it->second.returned.find(record);
    if (!seq || *seq != r.seq || (back != it->second.returned.end() && back->second.seq == r.seq)) {
        return 0;
    }
    return BallOf(guest, actor, r.key, r.index);
}

bool Table::Flies(CoopPuppet::Guest& guest, std::uint64_t actor, std::uint32_t key, std::int32_t index) {
    std::uint64_t components = 0, shooter = 0;
    if (actor == 0 || !guest.Read(actor + addr::kActorComponents, &components, sizeof components) || components == 0 ||
        !guest.Read(components + addr::kComponentShooter, &shooter, sizeof shooter)) {
        return false;
    }
    const auto state = CoopShotReflect::RecordState(guest, shooter, key, index);
    return state && *state >= CoopShotReflect::addr::kRecordStateShot;
}

bool Table::SentBackByOwner(CoopPuppet::Guest& guest, std::uint64_t ball) const {
    std::lock_guard lock(mutex_);
    for (const auto& [actor, e] : entries_) {
        const bool asked = std::any_of(e.queue.begin(), e.queue.end(),
                                       [](const Todo& t) { return t.shot.kind == Kind::reflect; });
        if (!e.leftover && e.member.role != Role::none && (!e.reflected.empty() || asked)) {
            if (const auto found = CoopShotReflect::FindRecord(guest, actor, ball)) {
                return std::any_of(e.reflected.begin(), e.reflected.end(), [&found](const auto& x) {
                    return x.first.first == found->key && x.second.local == found->index && !x.second.own;
                }) || (e.member.role == Role::owner &&
                       std::any_of(e.queue.begin(), e.queue.end(), [&found](const Todo& t) {
                           return t.shot.kind == Kind::reflect && t.shot.key == found->key && t.local == found->index;
                       }));
            }
        }
    }
    return false;
}

std::uint64_t Table::GuardCopyOf(CoopPuppet::Guest& guest, std::uint64_t ball) const {
    std::lock_guard lock(mutex_);
    for (const auto& [actor, e] : entries_) {
        // (a Scrub Brother never changes hands, and its hit is given to our manager by coop_scrubs: its own hit move
        // would tell it a second time)
        if (!e.leftover && e.member.guard && e.member.role == Role::copy && e.member.name != "Enemy_Scrub_Deku_Brothers" &&
            CoopShotReflect::FindRecord(guest, actor, ball)) {
            return actor;
        }
    }
    return 0;
}

bool Table::AtBoss(const std::array<float, 3>& ball, const std::array<float, 3>& boss, float& nearest) {
    const float dx = ball[0] - boss[0], dy = ball[1] - boss[1], dz = ball[2] - boss[2];
    const float flat2 = dx * dx + dz * dz;
    const float d = std::sqrt(flat2 + dy * dy);
    if (!std::isfinite(d)) {
        return false;
    }
    const bool passed = nearest <= kPassM && d >= nearest + kPassGrowM;
    nearest = std::min(nearest, d);
    return d <= kEndM || (flat2 <= kEndM * kEndM && dy >= -kEndDownM && dy <= kEndUpM) || passed;
}

std::vector<Table::Return> Table::TakeReturns() {
    std::lock_guard lock(mutex_);
    return std::exchange(returns_, {});
}

bool Table::HeldFlies(const Entry& e, const Todo& t) {
    const RecordKey record{t.shot.key, t.shot.asked};
    const auto done = e.returned.find(record);
    const auto seq = SeqOf(e.shoot_seq, record);
    return done != e.returned.end() && !done->second.slept && seq && *seq == done->second.seq &&
           !e.own_open.contains(record);
}

std::vector<Table::Unheld> Table::TakeUnheld() {
    std::lock_guard lock(mutex_);
    return std::exchange(unheld_, {});
}

std::optional<CoopPuppet::Call> Table::Step(CoopPuppet::Guest& guest, bool after_call, std::uint64_t result,
                                            std::uint64_t main_base, std::uint64_t now_ms) {
    std::lock_guard lock(mutex_);
    if (main_base != main_base_) {
        if (main_base_ != 0) {
            Note("shots: a new game: block, parts and call in flight dropped");
            DropGame();
        }
        main_base_ = main_base;
        after_call = false;
    }
    if (!after_call) {
        malloc_failed_ = false;
        if (pending_ == Pending::malloc) {
            allocating_ = false;
        }
        pending_ = Pending::none;  // last frame's call was not made: the shot stays queued
    }
    in_flight_ = 0;
    if (after_call) {
        switch (std::exchange(pending_, Pending::none)) {
        case Pending::malloc:
            allocating_ = false;
            if (result != 0) {
                block_ = result;
                Note("shots: params block at " + Hex(result));
            } else {
                malloc_failed_ = true;
            }
            break;
        case Pending::call:
            if (const auto it = entries_.find(pending_actor_); it != entries_.end() && !it->second.queue.empty()) {
                Entry& e = it->second;
                const Todo t = e.queue.front();
                e.queue.pop_front();
                const bool took = Took(t.shot.kind, result);
                const RecordKey owner_record{t.shot.key, t.shot.kind == Kind::prepare ? t.shot.index : t.shot.asked};
                if (t.end && e.member.role == Role::owner) {
                    // The final volley's held return. Listed for the copies as the game's own sleep would be.
                    if (took) {
                        e.reflected.erase(owner_record);  // (a guard shot's)
                        Add(e.mine, Kind::sleep, t.shot.key, t.shot.asked, t.shot.asked, nullptr, 0);
                        e.mine_at.push_back(now_ms);
                        while (e.mine_at.size() > e.mine.recent.size()) {
                            e.mine_at.pop_front();
                        }
                    }
                    if (took ? counts_.returns_held <= 4 : t.wait_until == 0 || now_ms - t.since_ms >= kHeldKeepMs) {
                        Note(e.member.name + ": shots: a held return of key " + Hex(t.shot.key) + " (record " +
                             std::to_string(t.local) + ") " + (took ? "ended before the boss" : "not ended: the game refused"));
                    }
                    if (!took && HeldFlies(e, t)) {
                        if (now_ms - t.since_ms < kHeldKeepMs) {
                            Todo again = t;
                            again.wait_until = now_ms + kHeldAgainMs;
                            e.queue.push_back(again);
                        } else {
                            // The ball flies on: neither this table nor the final volley counts its return.
                            e.reflected.erase(owner_record);
                            e.returned.erase(owner_record);
                            unheld_.push_back({pending_actor_, t.from});
                        }
                    }
                } else if (t.end) {
                    // design-boss-rally-0151 P-A (PA-5): the reflected ball reached its boss here: ended.
                    e.reflected.erase(owner_record);
                    e.records.Slept(owner_record.first, owner_record.second);
                    e.ended.insert(owner_record);
                    if (++counts_.reflect_ended == 1) {
                        Note(e.member.name + ": shots: the ball the owner sent back reached our boss: ended here (key " +
                             Hex(t.shot.key) + ", our record " + std::to_string(t.local) + ")");
                    }
                } else if (t.shot.kind == Kind::reflect) {
                    ++(took ? counts_.reflect_made : counts_.reflect_refused);
                    if (e.member.role == Role::owner) {
                        if (took) {
                            // Listed for the copies as the game's own reflect would be.
                            Add(e.mine, Kind::reflect, t.shot.key, t.shot.asked, t.shot.asked, nullptr, 0);
                            if (e.member.guard) {
                                e.reflected[owner_record] = Reflected{t.local, now_ms};  // ended before our enemy
                            }
                            e.mine_at.push_back(now_ms);
                            while (e.mine_at.size() > e.mine.recent.size()) {
                                e.mine_at.pop_front();
                            }
                        } else {
                            e.returned.erase(owner_record);  // (not sent back: another return of it may be)
                        }
                    } else if (took) {
                        e.reflected[owner_record] = Reflected{t.local, now_ms};
                    }
                    {   // (every one: a game run must show each step of a rally)
                        Note(e.member.name + ": shots: " + (e.member.role == Role::owner ? "a return" : "the owner's reflect") +
                             " of key " + Hex(t.shot.key) + " (owner record " + std::to_string(t.shot.asked) +
                             ", ours " + std::to_string(t.local) + ") " + (took ? "made" : "refused by the game"));
                    }
                } else if (t.put_back) {
                    ++counts_.put_back;
                } else if (!took && t.shot.kind == Kind::prepare && e.member.role == Role::copy &&
                           AskAgain(e, [&t] { Todo again = t; again.asked_now = true; return again; }(), now_ms, false)) {
                    // Refused: asked again next frame, as the game's own Prepare node does (row 2207).
                } else {
                    ++(took ? counts_.made : counts_.refused);
                    if (took && t.by_body && ++counts_.body_made == 1) {
                        Note(e.member.name + ": shots: the owner's " + Name(t.shot.kind) + " of key " +
                             Hex(t.shot.key) + " (owner seq " + std::to_string(t.shot.seq) +
                             ") made from the owner's body");
                    }
                    const RecordKey record{t.shot.key, t.shot.kind == Kind::prepare ? t.shot.index : t.shot.asked};
                    if (t.shot.kind == Kind::prepare) {
                        if (took && t.shot.index >= 0) {
                            e.records.Took(record.first, record.second, static_cast<std::int32_t>(result));
                            e.held[record] = Held{static_cast<std::int32_t>(result), t.shot, t.remade};
                            NewBall(e, record, static_cast<std::int32_t>(result));
                        } else if (!took) {
                            e.records.Slept(record.first, record.second);  // (its shoot is not another bullet's)
                        }
                    } else {
                        EraseHeld(e, record);
                        if (t.shot.kind == Kind::shoot && took) {
                            e.shoot_seq[record] = t.shot.seq;  // design-boss-rally-0151 P-A: a return names it
                            // His parry shoots the ball that was sent back again: it flies at a player now, so it is
                            // not ended at our boss, and our Link's next return of it is said.
                            NewBall(e, record, t.local);
                        }
                        if (t.shot.kind == Kind::sleep) {
                            e.reflected.erase(record);
                            // Slept: a shoot of it parked for our own AI is over too.
                            std::erase_if(e.parked, [&t](const Todo& p) {
                                return p.shot.key == t.shot.key && (t.local < 0 || p.local == t.local);
                            });
                            e.records.Slept(record.first, record.second);
                        } else if (took) {
                            // Our own AI's shoot of this record, when it comes, is answered as ours was.
                            e.shot_for_owner[{t.shot.key, t.local}] = now_ms;
                            std::erase_if(e.shot_for_owner, [now_ms](const auto& r) {
                                return now_ms - r.second > kKeepMs;
                            });
                        }
                    }
                    if (!took && counts_.refused <= 8) {
                        // The asked record, the game's answer and what of that key we hold (row 1005).
                        const auto of_key = [&t](const auto& m) {
                            return std::count_if(m.begin(), m.end(), [&t](const auto& x) { return x.first.first == t.shot.key; });
                        };
                        const auto orphans = std::count_if(e.orphans.begin(), e.orphans.end(),
                                                           [&t](const Orphan& o) { return o.key == t.shot.key; });
                        // Each record's state in the game (0 asleep, 1 prepared, 2 shot, 4 reflected).
                        const auto states = [&] {
                            std::string out;
                            std::uint64_t components = 0, shooter = 0;
                            if (guest.Read(pending_actor_ + addr::kActorComponents, &components, sizeof components) &&
                                components != 0 &&
                                guest.Read(components + addr::kComponentShooter, &shooter, sizeof shooter)) {
                                for (std::int32_t i = 0; i < 8; ++i) {
                                    const auto s = CoopShotReflect::RecordState(guest, shooter, t.shot.key, i);
                                    if (!s) {
                                        break;
                                    }
                                    out += " " + std::to_string(*s);
                                }
                            }
                            return out.empty() ? std::string(" not read") : out;
                        };
                        Note(e.member.name + ": shots: the game refused our " + Name(t.shot.kind) + " of key " +
                             Hex(t.shot.key) + " (owner seq " + std::to_string(t.shot.seq) + "; asked " +
                             std::to_string(t.shot.kind == Kind::prepare ? t.shot.asked : t.local) + ", answer " +
                             std::to_string(static_cast<std::int32_t>(result)) + "; of that key: " +
                             std::to_string(of_key(e.held)) + " held for the owner, " + std::to_string(orphans) +
                             " kept for our own AI; record states" + states() + ")");
                    }
                }
            }
            break;
        case Pending::none:
            break;
        }
    }
    // boss-3p G2: a leftover whose put-backs are all made (or dropped) is done.
    std::erase_if(entries_, [this](const auto& kv) {
        return kv.second.leftover && kv.second.queue.empty() &&
               (pending_ == Pending::none || kv.first != pending_actor_);
    });
    if (!on_ || main_base == 0) {
        return std::nullopt;
    }
    if (!after_call) {
        for (auto& [actor, e] : entries_) {
            for (Todo& t : e.queue) {
                t.asked_now = false;
            }
            Follow(guest, e, now_ms);
            EndOldShot(guest, e, now_ms);
        }
    }
    for (auto& [actor, e] : entries_) {
        // A parked shoot our own AI's Shoot node did not carry in kKeepMs: missed (nothing is guessed).
        const std::size_t parked_before = e.parked.size();
        std::erase_if(e.parked, [now_ms](const Todo& p) { return now_ms - p.since_ms > kKeepMs; });
        if (e.parked.size() != parked_before) {
            counts_.no_template += parked_before - e.parked.size();
            if (counts_.no_template <= 8) {
                Note(e.member.name + ": shots: a parked shoot was not carried by our own AI in time: not made");
            }
        }
        if (e.member.role == Role::copy && !e.leftover) {
            TakeOrphans(e, now_ms);
            KeepPlaces(guest, e);
            SayOver(guest, e);
        }
        if ((e.member.role == Role::copy || (e.member.role == Role::owner && e.member.guard)) && !e.leftover) {
            // design-boss-rally-0151 P-A (PA-5): a ball the owner sent back that reaches our boss ends here (the
            // owner's boss answers it; no parry of our own).
            // (one the owner's sleep never ended, or whose ball is gone, stops holding our own calls back)
            std::erase_if(e.reflected, [now_ms](const auto& kv) {
                return !kv.second.ending && now_ms - kv.second.since_ms > kReflectedKeepMs;
            });
            for (auto& [record, r] : e.reflected) {
                if (r.ending || e.queue.size() >= kMaxQueued) {
                    continue;
                }
                if (r.own && e.member.guard) {
                    continue;  // our Link's: it hits our copy of the enemy, and that hit is the one that counts
                }
                std::uint64_t components = 0, shooter = 0;
                std::array<float, 3> boss{}, ball{};
                const std::uint64_t shot =
                    guest.Read(actor + addr::kActorComponents, &components, sizeof components) && components != 0 &&
                            guest.Read(components + addr::kComponentShooter, &shooter, sizeof shooter)
                        ? CoopShotReflect::RecordShot(guest, shooter, record.first, r.local)
                        : 0;
                if (shot == 0 || !guest.Read(actor + addr::kActorPosition, boss.data(), sizeof boss) ||
                    !guest.Read(shot + addr::kActorPosition, ball.data(), sizeof ball)) {
                    continue;
                }
                if (e.member.role == Role::owner &&
                    CoopShotReflect::RecordState(guest, shooter, record.first, r.local) != std::uint8_t{4}) {
                    continue;  // it ended by itself, or its record is our enemy's next shot
                }
                if (!AtBoss(ball, boss, r.nearest)) {
                    continue;
                }
                {
                    char m[112];
                    std::snprintf(m, sizeof m, "%.1f m from his root, %.1f m above it, nearest %.1f m",
                                  static_cast<double>(std::hypot(ball[0] - boss[0], ball[1] - boss[1], ball[2] - boss[2])),
                                  static_cast<double>(ball[1] - boss[1]), static_cast<double>(r.nearest));
                    Note(e.member.name + ": rally: the ball " + (r.own ? "our Link" : "the owner") +
                         " sent back is at our boss (" + m + "): ended here, his owner's game answers it");
                }
                Todo t;
                t.shot.kind = Kind::sleep;
                t.shot.key = record.first;
                t.shot.asked = record.second;
                t.local = r.local;
                t.end = true;
                t.since_ms = now_ms;
                r.ending = true;
                e.queue.push_front(t);
            }
        }
        if (e.queue.empty()) {
            continue;
        }
        // Its shooter now, and still its own.
        std::uint64_t components = 0;
        std::uint64_t shooter = 0;
        std::uint64_t maker = 0;
        if (!guest.Read(actor + addr::kActorComponents, &components, sizeof components) || components == 0 ||
            !guest.Read(components + addr::kComponentShooter, &shooter, sizeof shooter) || shooter == 0 ||
            !guest.Read(shooter + addr::kShooterOwner, &maker, sizeof maker) || maker != actor) {
            counts_.dropped += e.queue.size() + e.parked.size();
            e.queue.clear();
            e.parked.clear();
            e.held.clear();
            e.orphans.clear();
            e.records.Clear();
            e.reflected.clear();
            e.ended.clear();
            e.last_prepare.clear();
            e.last_place.clear();
            continue;
        }
        Todo& t = e.queue.front();
        const Kind kind = t.shot.kind;
        if (t.end && e.member.role == Role::owner) {
            if (!HeldFlies(e, t)) {
                e.queue.pop_front();  // slept, or its record is another ball by now: nothing left to end
                continue;
            }
            if (now_ms < t.wait_until) {
                continue;  // asked again after a refusal
            }
        }
        CoopPuppet::Call c;
        c.x[0] = shooter;
        if (t.put_back || t.end) {
            c.function = main_base + addr::kSleep;
            c.x[1] = t.shot.key;
            c.x[2] = static_cast<std::uint64_t>(static_cast<std::int64_t>(t.local));
        } else if (kind == Kind::reflect && e.member.role == Role::owner) {
            // design-boss-rally-0151 P-A: another player's return of our ball (ApplyReturn).
            if (t.wait_until != 0 && now_ms < t.wait_until) {
                continue;  // P-C R2: the next pick is not in its slot 0 yet
            }
            if (const auto rest = NotFlying(guest, shooter, t.shot.key, t.local)) {
                // fix-phantom-only-flies-r4-0152: our ball is not in flight any more: no reflect is asked of its
                // record. The return stands (his fall is asked by the rally) and is listed for the copies as before:
                // a copy whose ball still flies sends it back, one whose ball is gone leaves it too.
                Add(e.mine, Kind::reflect, t.shot.key, t.shot.asked, t.shot.asked, nullptr, 0);
                e.mine_at.push_back(now_ms);
                while (e.mine_at.size() > e.mine.recent.size()) {
                    e.mine_at.pop_front();
                }
                ++counts_.reflect_not_flying;
                Note(e.member.name + ": shots: a return of key " + Hex(t.shot.key) + " (owner record " +
                     std::to_string(t.shot.asked) + ", ours " + std::to_string(t.local) +
                     ") is NOT asked of the game: its ball is " + (*rest == 0 ? "asleep" : "only prepared") +
                     " already (record state " + std::to_string(*rest) +
                     "), so the record stays at rest for his next shot");
                e.queue.pop_front();
                continue;
            }
            c.function = main_base + CoopShotReflect::addr::kRequestChangeStateReflected;
            c.x[1] = t.shot.key;
            c.x[2] = static_cast<std::uint64_t>(static_cast<std::uint32_t>(t.local));
        } else if (e.member.role != Role::copy) {
            e.queue.pop_front();  // (not ours to make any more)
            continue;
        } else {
            if (kind == Kind::sleep && e.ended.erase({t.shot.key, t.shot.asked}) != 0) {
                e.queue.pop_front();  // the owner's sleep of a ball we ended at our boss: done already
                continue;
            }
            if (e.member.guard && (kind == Kind::sleep || kind == Kind::reflect)) {
                // Our Link sent it back here first: ours flies on until it lands, whatever the owner's does now.
                const auto mine = e.reflected.find({t.shot.key, t.shot.asked});
                if (mine != e.reflected.end() && mine->second.own) {
                    if (kind == Kind::sleep) {
                        e.records.Slept(t.shot.key, t.shot.asked);
                    }
                    e.queue.pop_front();
                    continue;
                }
            }
            if (kind == Kind::prepare) {
                if (t.asked_now) {
                    continue;  // refused this frame
                }
                if (const auto h = e.held.find({t.shot.key, t.shot.index}); h != e.held.end()) {
                    // The owner's game freed it unsaid and prepares it again (row 2207). Our node waits with it: it
                    // goes on with it as this prepare's; else it goes back, then this prepare is made.
                    if (++counts_.reclaimed == 1) {
                        Note(e.member.name + ": shots: the owner prepares its record " + std::to_string(t.shot.index) +
                             " of key " + Hex(t.shot.key) + " again, ours (" + std::to_string(h->second.local) +
                             ") was still held for it");
                    }
                    if (e.given.contains(h->second.local)) {
                        h->second.prepare = t.shot;
                        e.queue.pop_front();
                        continue;
                    }
                    Todo back;
                    back.shot.kind = Kind::sleep;
                    back.shot.key = t.shot.key;
                    back.put_back = true;
                    back.local = h->second.local;
                    EraseHeld(e, h->first);
                    e.queue.push_front(back);
                    continue;  // (made from the next frame on)
                }
            }
            std::optional<std::int32_t> local;
            if (kind != Kind::prepare) {
                local = e.records.Local(t.shot.key, t.shot.asked);
                if (!local && kind == Kind::shoot && e.queue.size() < kMaxQueued) {
                    // review-fable-boss-rally-0152: his parry of a ball we ended at our boss (the owner's flew on):
                    // prepared again, then this shoot, so the ball's next leg is seen (and can be returned) here.
                    const auto over = std::find_if(e.ended.begin(), e.ended.end(), [&t](const RecordKey& x) {
                        return x.first == t.shot.key && (t.shot.asked < 0 || x.second == t.shot.asked);
                    });
                    const auto last = over != e.ended.end() ? e.last_prepare.find(*over) : e.last_prepare.end();
                    if (last != e.last_prepare.end()) {
                        Note(e.member.name + ": rally: the owner's boss sent back the ball we ended here (key " +
                             Hex(t.shot.key) + ", owner seq " + std::to_string(t.shot.seq) + "): made again");
                        Todo again;
                        again.shot = last->second;
                        again.remade = true;
                        e.ended.erase(over);
                        e.queue.push_front(again);
                        continue;  // (from the next frame on)
                    }
                }
                if (!local) {
                    ++counts_.not_prepared;
                    e.queue.pop_front();
                    continue;
                }
            }
            if (kind == Kind::sleep) {
                t.local = *local;
                c.function = main_base + addr::kSleep;
                c.x[1] = t.shot.key;
                c.x[2] = static_cast<std::uint64_t>(static_cast<std::int64_t>(*local));
            } else if (kind == Kind::reflect) {
                // design-boss-rally-0151 P-A: the owner's ball sent back flies back here too (one shared ball).
                t.local = *local;
                if (const auto rest = NotFlying(guest, shooter, t.shot.key, *local)) {
                    // fix-phantom-only-flies-r4-0152: no ball of that record flies here: nothing to send back, and
                    // the record must stay at rest (this game may own him next).
                    ++counts_.reflect_not_flying;
                    Note(e.member.name + ": shots: the owner's reflect of key " + Hex(t.shot.key) + " (owner record " +
                         std::to_string(t.shot.asked) + ", ours " + std::to_string(*local) +
                         ") is NOT asked of the game: no ball of it flies here (record state " +
                         std::to_string(*rest) + ")");
                    e.queue.pop_front();
                    continue;
                }
                c.function = main_base + CoopShotReflect::addr::kRequestChangeStateReflected;
                c.x[1] = t.shot.key;
                c.x[2] = static_cast<std::uint64_t>(static_cast<std::uint32_t>(*local));
            } else {
                if (kind == Kind::shoot) {
                    t.local = *local;
                }
                const Body* const body = BodyOf(e, t.shot);  // the owner's: no block of our own AI's needed
                const auto kept = e.templates.find({kind, t.shot.key});
                if (body == nullptr && (kept == e.templates.end() || kept->second.shooter != shooter)) {
                    if (t.since_ms == 0) {
                        t.since_ms = now_ms;
                    }
                    if (now_ms - t.since_ms < kWaitMs) {
                        continue;  // our own AI may build that key's block yet
                    }
                    const auto hb = e.held.lower_bound({t.shot.key, std::max(t.shot.asked, 0)});
                    const bool ours_held = hb != e.held.end() && hb->first.first == t.shot.key &&
                                           (t.shot.asked < 0 || hb->first.second == t.shot.asked);
                    if (kind == Kind::shoot && ours_held && e.parked.size() < kMaxQueued) {
                        // A record we hold for the owner (our own AI's node may hold it): its Shoot node carries
                        // it when it comes; the part's next shots are not held up behind it (twinrova-286).
                        Todo p = t;
                        p.since_ms = now_ms;
                        e.parked.push_back(p);
                        e.queue.pop_front();
                        if (++counts_.parked == 1) {
                            Note(e.member.name + ": shots: the owner's shoot of key " + Hex(p.shot.key) +
                                 " waits for our own AI's shoot (no shoot block here yet)");
                        }
                        continue;
                    }
                    if (++counts_.no_template <= 8) {
                        Note(e.member.name + ": shots: no " + Name(kind) + " block of key " + Hex(t.shot.key) +
                             " in this game: the owner's seq " + std::to_string(t.shot.seq) + " is not made");
                    }
                    e.queue.pop_front();
                    continue;
                }
                if (block_ == 0) {
                    if (allocating_ || malloc_failed_) {
                        return std::nullopt;
                    }
                    CoopPuppet::Call m;
                    m.function = main_base + addr::kMalloc;
                    m.x[0] = kBlockSize;
                    allocating_ = true;
                    pending_ = Pending::malloc;
                    return m;
                }
                if (kind == Kind::prepare) {
                    // fix-rally-ball-origin-0152: never made at an unset place.
                    bool unnamed = body != nullptr && body->name.empty();
                    if (body == nullptr && kept->second.block.bytes.size() >= addr::kPrepareName + 8) {
                        std::uint64_t name_at = 0;
                        char first = 1;
                        std::memcpy(&name_at, kept->second.block.bytes.data() + addr::kPrepareName, sizeof name_at);
                        unnamed = name_at != 0 && guest.Read(name_at, &first, 1) && first == 0;
                    }
                    if (unnamed && !GivePlace(e, t.shot, [&guest](std::uint64_t a, void* out, std::size_t n) {
                            return guest.Read(a, out, n);
                        })) {
                        ++counts_.dropped;
                        e.queue.pop_front();
                        continue;
                    }
                }
                const std::uint64_t at = block_ + (kind == Kind::prepare ? 0 : addr::kPrepareSize);
                std::vector<std::uint8_t> bytes;
                bool patched = false;
                if (body != nullptr) {
                    const std::uint64_t name_at = kind == Kind::prepare ? NameAt(guest, main_base, body->name) : 0;
                    if (kind == Kind::prepare && name_at == 0 && !std::exchange(names_full_, true)) {
                        Note(e.member.name + ": shots: no room for the name " + body->name + " of key " +
                             Hex(t.shot.key) + ": the owner's seq " + std::to_string(t.shot.seq) + " is not made");
                    }
                    if (kind == Kind::shoot) {
                        bytes = BuildShoot(t.shot, *body, at, main_base, *local);
                    } else if (name_at != 0) {
                        bytes = BuildPrepare(t.shot, *body, at, name_at);
                    }
                    patched = !bytes.empty();
                } else {
                    bytes = Rebased(kept->second.block, at);
                    patched = kind == Kind::prepare ? PatchPrepare(bytes, t.shot) : PatchShoot(bytes, t.shot, *local);
                }
                t.by_body = body != nullptr;
                if (!patched || !guest.Write(at, bytes.data(), bytes.size())) {
                    ++counts_.dropped;
                    e.queue.pop_front();
                    continue;
                }
                c.function = main_base + (kind == Kind::prepare ? addr::kPrepare : addr::kShoot);
                c.x[1] = at;
            }
        }
        pending_ = Pending::call;
        pending_actor_ = actor;
        in_flight_ = shooter;
        return c;
    }
    return std::nullopt;
}

void Table::DropGame() {
    entries_.clear();
    names_.clear();  // (with the block: the old one stays as it is, its names unchanged)
    names_full_ = false;
    block_ = 0;
    allocating_ = false;
    malloc_failed_ = false;
    pending_ = Pending::none;
    pending_actor_ = 0;
    in_flight_ = 0;
}

void Table::Reset() {
    std::lock_guard lock(mutex_);
    DropGame();
    main_base_ = 0;
    counts_ = {};
    notes_.clear();
    returns_.clear();
    unheld_.clear();
}

Counts Table::GetCounts() const {
    std::lock_guard lock(mutex_);
    return counts_;
}

std::vector<std::string> Table::TakeNotes() {
    std::lock_guard lock(mutex_);
    return std::exchange(notes_, {});
}

Table& TheTable() {
    static Table table;
    return table;
}

}  // namespace CoopBossShooter
