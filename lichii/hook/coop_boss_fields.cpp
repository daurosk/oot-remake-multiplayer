// SPDX-License-Identifier: GPL-3.0-or-later
//
// fix-twinrova-field: coop_boss_fields.h.
#include "coop_boss_fields.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <utility>

#include "coop_shot_reflect.h"

namespace CoopBossFields {

namespace addr = CoopBossShooter::addr;

namespace {

class ReadGuest final : public CoopPuppet::Guest {
public:
    explicit ReadGuest(const Reader& read) : read_(read) {}
    bool Read(std::uint64_t address, void* out, std::size_t size) override { return read_(address, out, size); }
    bool Write(std::uint64_t, const void*, std::size_t) override { return false; }

private:
    const Reader& read_;
};

std::string PlaceOf(const Field& f) {
    std::array<float, 3> at{};
    std::memcpy(at.data(), f.shoot.plain.data() + coop::protocol::kShotFieldPlace, sizeof at);
    char text[64];
    std::snprintf(text, sizeof text, "(%.1f, %.1f, %.1f)", at[0], at[1], at[2]);
    return text;
}

std::uint64_t ShooterOf(CoopPuppet::Guest& guest, std::uint64_t actor) {
    std::uint64_t components = 0, shooter = 0, maker = 0;
    return actor != 0 && guest.Read(actor + addr::kActorComponents, &components, sizeof components) &&
                   components != 0 &&
                   guest.Read(components + addr::kComponentShooter, &shooter, sizeof shooter) && shooter != 0 &&
                   guest.Read(shooter + addr::kShooterOwner, &maker, sizeof maker) && maker == actor
               ? shooter
               : 0;
}

// Shot and not back asleep (coop_shot_reflect.h kRecordState: 2 to 4).
bool Flies(CoopPuppet::Guest& guest, std::uint64_t shooter, std::uint32_t key, std::int32_t index) {
    const auto state = CoopShotReflect::RecordState(guest, shooter, key, index);
    return state && *state >= 2 && *state <= 4;
}

}  // namespace

bool HasFields(std::string_view part) {
    return part == "Enemy_DungeonBoss_Koume" || part == "Enemy_DungeonBoss_Kotake" ||
           part == "Enemy_DungeonBoss_Twinrova";
}

void Table::Note(std::string text) {
    if (notes_.size() < 64) {
        notes_.push_back(std::move(text));
    }
}

// One field per record: a new one takes the old one's place.
void Table::Keep(std::vector<Up>& up, const Up& one) {
    std::erase_if(up, [&](const Up& u) { return u.shooter == one.shooter && u.index == one.index; });
    up.push_back(one);
    if (up.size() > coop::protocol::kMaxLiveShotFields) {
        up.erase(up.begin());
    }
}

void Table::Publish(std::span<const Member> members) {
    std::lock_guard lock(mutex_);
    const auto drop = [&](const Entry& e) {
        if (e.member.role == Role::copy) {
            ending_.insert(ending_.end(), e.up.begin(), e.up.end());
        }
    };
    std::erase_if(entries_, [&](const auto& kv) {
        const bool gone = std::none_of(members.begin(), members.end(), [&](const Member& m) { return m.actor == kv.first; });
        if (gone) {
            drop(kv.second);
        }
        return gone;
    });
    for (const Member& m : members) {
        if (m.actor == 0 || !HasFields(m.name)) {
            continue;
        }
        Entry& e = entries_[m.actor];
        if (e.member.actor != m.actor || e.member.role != m.role || e.member.owner != m.owner) {
            drop(e);
            e = Entry{};  // new here, or another player decides it now: that one's count starts anew
        }
        e.member = m;
    }
    if (entries_.empty()) {
        prepared_.clear();
    }
}

void Table::Receive(std::uint64_t part, const Fields& fields, std::uint64_t now_ms) {
    std::lock_guard lock(mutex_);
    const auto it = entries_.find(part);
    if (it == entries_.end() || it->second.member.role != Role::copy) {
        return;
    }
    Entry& e = it->second;
    e.live = fields.live;
    e.heard_ms = now_ms;
    if (!e.said || fields.seq < e.taken) {
        e.said = true;  // its first list: the fields in it are from before we came
        e.taken = fields.seq;
        return;
    }
    for (const Field& f : fields.recent) {
        if (f.seq > e.taken && e.queue.size() < 8) {
            e.queue.push_back({f, now_ms});
        }
    }
    e.taken = fields.seq;
}

CoopBossShooter::Answer Table::OnCall(const Reader& read, Kind kind, std::uint64_t shooter, std::uint64_t params,
                                      bool module_call, std::uint64_t main_base, Seen* seen) {
    *seen = {};
    std::lock_guard lock(mutex_);
    if (entries_.empty() || (kind != Kind::prepare && kind != Kind::shoot) || shooter == 0 || params == 0 ||
        (module_call && in_flight_ == shooter)) {
        return {};
    }
    std::uint32_t key = 0;
    std::uint64_t shot = 0;
    if (!read(params + (kind == Kind::prepare ? addr::kPrepareKey : addr::kShootKey), &key, sizeof key) ||
        key != kChemicalArea || !read(shooter + addr::kShooterOwner, &shot, sizeof shot) || shot == 0) {
        return {};
    }
    ReadGuest guest(read);
    for (auto& [part, e] : entries_) {
        const auto record = CoopShotReflect::FindRecord(guest, part, shot);
        if (!record) {
            continue;
        }
        if (e.member.role == Role::copy) {
            if (!e.said) {
                return {};  // an owner that does not send its fields: ours, as before
            }
            // Answered as taken (a record, then true): the shot's own AI goes on as after a field.
            counts_.kept_out += kind == Kind::shoot ? 1 : 0;
            return {true, kind == Kind::prepare ? 0u : 1u};
        }
        if (e.member.role != Role::owner) {
            return {};
        }
        Seen s;
        s.kind = kind;
        s.shooter = shooter;
        s.part = part;
        if (kind == Kind::prepare) {
            s.valid = read(params + addr::kPrepareTail, s.field.tail.data(), s.field.tail.size());
        } else {
            std::vector<std::uint8_t> bytes(addr::kShootSize);
            std::string why = "its block was not read";
            const auto tail = prepared_.find(shooter);
            if (tail == prepared_.end()) {
                why = "its prepare was not seen";
            } else if (read(params, bytes.data(), bytes.size())) {
                if (auto body = CoopBossShooter::ReadBody(kind, bytes, params, "", main_base, &why)) {
                    s.field.shot_key = record->key;
                    s.field.shot_index = record->index;
                    s.field.tail = tail->second.tail;
                    s.field.shoot = std::move(*body);
                    s.field.seq = s.field.shoot.seq = 1;  // (for the check; OnDone counts)
                    s.valid = coop::protocol::ValidShotField(s.field);
                    why = "a value is over the limits";
                }
            }
            if (!s.valid) {
                Note(e.member.name + ": a field its shot leaves is not sent: " + why);
            }
        }
        *seen = std::move(s);
        return {};
    }
    return {};
}

void Table::OnDone(const Seen& seen, std::uint64_t x0, std::uint64_t now_ms) {
    if (!seen.valid) {
        return;
    }
    std::lock_guard lock(mutex_);
    if (seen.kind == Kind::prepare) {
        if (static_cast<std::int32_t>(x0) >= 0) {
            if (prepared_.size() >= 32) {
                prepared_.clear();
            }
            prepared_[seen.shooter] = {seen.field.tail, static_cast<std::int32_t>(x0)};
        }
        return;
    }
    const auto it = entries_.find(seen.part);
    if ((x0 & 0xff) == 0 || it == entries_.end() || it->second.member.role != Role::owner) {
        return;
    }
    Entry& e = it->second;
    Field f = seen.field;
    f.seq = f.shoot.seq = ++e.mine.seq;
    if (const auto made = prepared_.find(seen.shooter); made != prepared_.end()) {
        Keep(e.up, {f.seq, seen.shooter, made->second.index});
    }
    ++counts_.sent;
    Note(e.member.name + ": its shot left field " + std::to_string(f.seq) + " at " + PlaceOf(f) + ": sent");
    e.mine.recent.push_back(std::move(f));
    e.mine_at.push_back(now_ms);
    if (e.mine.recent.size() > coop::protocol::kMaxShotFields) {
        e.mine.recent.erase(e.mine.recent.begin());
        e.mine_at.pop_front();
    }
}

std::optional<Fields> Table::OwnerFields(std::uint64_t part, std::uint64_t now_ms) const {
    std::lock_guard lock(mutex_);
    const auto it = entries_.find(part);
    if (it == entries_.end() || it->second.member.role != Role::owner) {
        return std::nullopt;
    }
    const Entry& e = it->second;
    Fields out;
    out.seq = e.mine.seq;
    for (const Up& u : e.up) {
        out.live.push_back(u.seq);
    }
    std::sort(out.live.begin(), out.live.end());
    // The newest that fit in one sample (check_shot_fields): over the limit the boss's whole sample would not go.
    std::size_t bytes = 0;
    // (Added, never subtracted: `now_ms` is read before the lock, so a field can be a moment newer than it.)
    for (std::size_t i = e.mine.recent.size(); i-- > 0 && now_ms < e.mine_at[i] + kKeepMs;) {
        bytes += coop::protocol::ShooterBodyBytes(e.mine.recent[i].shoot);
        if (bytes > coop::protocol::kMaxShooterBodyBytes) {
            break;
        }
        out.recent.push_back(e.mine.recent[i]);
    }
    std::reverse(out.recent.begin(), out.recent.end());
    return out;
}

std::optional<CoopPuppet::Call> Table::Step(CoopPuppet::Guest& guest, bool after_call, std::uint64_t result,
                                            std::uint64_t main_base, std::uint64_t now_ms, const LocalRecord& local,
                                            const Listed& listed) {
    std::lock_guard lock(mutex_);
    if (main_base != main_base_) {
        main_base_ = main_base;
        block_ = 0;
        after_call = false;
        pending_ = Pending::none;
    }
    const Pending was = std::exchange(pending_, Pending::none);
    const std::uint64_t shooter_was = std::exchange(in_flight_, 0);
    if (main_base == 0) {
        return std::nullopt;
    }
    if (after_call && was == Pending::malloc) {
        block_ = result;
        if (block_ == 0) {
            return std::nullopt;  // (asked again next frame)
        }
    }
    if (after_call && was == Pending::prepare) {
        const auto index = static_cast<std::int32_t>(result);
        const std::uint64_t at = block_ + addr::kPrepareSize;
        CoopBossShooter::Shot shot;
        shot.seq = making_.seq;
        shot.kind = Kind::shoot;
        shot.key = kChemicalArea;
        std::memcpy(shot.tail.data(), making_.shoot.plain.data() + (addr::kShootTail - addr::kShootPlain),
                    CoopBossShooter::kShootTailSize);
        const auto bytes = index < 0 ? std::vector<std::uint8_t>{}
                                     : CoopBossShooter::BuildShoot(shot, making_.shoot, at, main_base, index);
        if (bytes.empty() || !guest.Write(at, bytes.data(), bytes.size())) {
            ++counts_.refused;
            Note("the owner's field " + std::to_string(making_.seq) + " is not made: the game's prepare refused it");
        } else {
            CoopPuppet::Call c;
            c.function = main_base + addr::kShoot;
            c.x[0] = shooter_was;
            c.x[1] = at;
            pending_ = Pending::shoot;
            making_index_ = index;
            in_flight_ = shooter_was;
            return c;
        }
    }
    if (after_call && was == Pending::shoot) {
        const bool took = (result & 0xff) != 0;
        ++(took ? counts_.made : counts_.refused);
        if (const auto it = entries_.find(making_part_); took && it != entries_.end()) {
            std::uint64_t shot = 0;
            guest.Read(shooter_was + addr::kShooterOwner, &shot, sizeof shot);
            Keep(it->second.up, {making_.seq, shooter_was, making_index_, making_part_, shot});
        }
        Note("the owner's field " + std::to_string(making_.seq) + " at " + PlaceOf(making_) +
             (took ? ": made" : ": the game's shoot refused it"));
    }
    // What is over: ours that sleep leave the list; a made one whose owner's is over is put to sleep, one a frame.
    const auto flies = [&](const Up& u) { return Flies(guest, u.shooter, kChemicalArea, u.index); };
    // Never a call on a Shooter that is gone (its freed bytes can still read "up").
    const auto there = [&](const Up& u) {
        return listed(u.part) && listed(u.shot) && ShooterOf(guest, u.shot) == u.shooter && flies(u);
    };
    const auto sleep = [&](const Up& u) {
        CoopPuppet::Call c;
        c.function = main_base + CoopBossShooter::addr::kSleep;
        c.x[0] = u.shooter;
        c.x[1] = kChemicalArea;
        c.x[2] = static_cast<std::uint64_t>(static_cast<std::int64_t>(u.index));
        pending_ = Pending::sleep;
        ++counts_.ended;
        Note("the field " + std::to_string(u.seq) + " we made is over at its owner: put to sleep");
        return c;
    };
    while (!ending_.empty()) {
        const Up u = ending_.back();
        ending_.pop_back();
        if (there(u)) {
            return sleep(u);
        }
    }
    for (auto& [part, e] : entries_) {
        std::erase_if(e.up, [&](const Up& u) { return !flies(u); });
        if (e.member.role != Role::copy) {
            continue;
        }
        const auto over = [&](std::uint32_t seq) {
            return std::find(e.live.begin(), e.live.end(), seq) == e.live.end() || now_ms > e.heard_ms + kLostMs;
        };
        std::erase_if(e.queue, [&](const Todo& t) { return over(t.field.seq); });  // (ended before we could make it)
        const auto u = std::find_if(e.up.begin(), e.up.end(), [&](const Up& one) { return over(one.seq); });
        if (u != e.up.end()) {
            const Up one = *u;
            e.up.erase(u);
            if (there(one)) {
                return sleep(one);
            }
        }
    }
    for (auto& [part, e] : entries_) {
        std::uint64_t shooter = 0;
        while (!e.queue.empty() && now_ms > e.queue.front().since_ms + kWaitMs) {  // (as in OwnerFields)
            ++counts_.missed;
            Note(e.member.name + ": the owner's field " + std::to_string(e.queue.front().field.seq) +
                 " is not made: its shot does not fly here");
            e.queue.pop_front();
        }
        if (e.queue.empty() || (shooter = ShooterOf(guest, part)) == 0) {
            continue;
        }
        // The first whose shot flies here: one that does not must not hold back the later ones (a volley's balls).
        std::uint64_t own = 0;
        const auto todo = std::find_if(e.queue.begin(), e.queue.end(), [&](const Todo& t) {
            const Field& f = t.field;
            // The owner's record is another number here; one not known (shot before we came): the one that flies.
            std::optional<std::int32_t> index = local ? local(part, f.shot_key, f.shot_index) : std::nullopt;
            for (std::int32_t i = 0; !index && i < 32; ++i) {
                if (Flies(guest, shooter, f.shot_key, i)) {
                    index = i;
                }
            }
            own = index && Flies(guest, shooter, f.shot_key, *index)
                      ? ShooterOf(guest, CoopShotReflect::RecordShot(guest, shooter, f.shot_key, *index))
                      : 0;
            return own != 0;
        });
        if (todo == e.queue.end()) {
            continue;
        }
        CoopPuppet::Call c;
        if (block_ == 0) {
            c.function = main_base + addr::kMalloc;
            c.x[0] = addr::kPrepareSize + addr::kShootSize;
            pending_ = Pending::malloc;
            return c;
        }
        making_ = todo->field;
        making_part_ = part;
        e.queue.erase(todo);
        CoopBossShooter::Shot shot;
        shot.seq = making_.seq;
        shot.kind = Kind::prepare;
        shot.key = kChemicalArea;
        shot.tail = making_.tail;
        CoopBossShooter::Body body;
        body.seq = making_.seq;
        body.kind = Kind::prepare;
        const auto bytes = CoopBossShooter::BuildPrepare(shot, body, block_, main_base + addr::kEmptyName);
        if (bytes.empty() || !guest.Write(block_, bytes.data(), bytes.size())) {
            ++counts_.refused;
            continue;
        }
        c.function = main_base + addr::kPrepare;
        c.x[0] = own;
        c.x[1] = block_;
        pending_ = Pending::prepare;
        in_flight_ = own;
        return c;
    }
    return std::nullopt;
}

void Table::Reset() {
    std::lock_guard lock(mutex_);
    entries_.clear();
    prepared_.clear();
    ending_.clear();
    pending_ = Pending::none;
    in_flight_ = 0;
    block_ = 0;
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

}  // namespace CoopBossFields
