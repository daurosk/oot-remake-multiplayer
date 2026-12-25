// SPDX-License-Identifier: GPL-3.0-or-later
//
// The owner's game decides a boss's shots (rows 222, 286): coop_boss_shooter.h.
#include "coop_boss_shooter.h"

#include <algorithm>
#include <limits>
#include <cstdio>
#include <cstring>

namespace CoopBossShooter {

void Add(Shots& mine, Kind kind, std::uint32_t key, std::int32_t asked, std::int32_t index,
         const std::uint8_t* tail, std::size_t tail_size) {
    Shot s;
    s.seq = ++mine.seq;
    s.kind = kind;
    s.key = key;
    s.asked = asked;
    s.index = index;
    if (tail != nullptr) {
        std::memcpy(s.tail.data(), tail, std::min(tail_size, coop::protocol::BossShooterTailOnWire(kind)));
    }
    mine.recent.push_back(s);
    if (mine.recent.size() > kMaxShots) {
        mine.recent.erase(mine.recent.begin(), mine.recent.end() - static_cast<std::ptrdiff_t>(kMaxShots));
    }
}

namespace {

// The newest run of `recent` with no hole in its seqs (Add keeps the list whole; OwnerShots cuts only its oldest).
std::size_t WholeFrom(const std::vector<Shot>& recent) {
    std::size_t from = recent.size();
    while (from > 0 && (from == recent.size() || recent[from - 1].seq + 1 == recent[from].seq)) {
        --from;
    }
    return from;
}

}  // namespace

std::vector<Shot> OpenPrepares(const std::vector<Shot>& recent) {
    std::vector<Shot> open;
    for (std::size_t i = WholeFrom(recent); i < recent.size(); ++i) {
        const Shot& s = recent[i];
        if (s.kind == Kind::reflect) {
            continue;  // design-boss-rally-0151 P-A: the ball is sent back, still in flight: its record stays open
        }
        // A prepare's record is its answer (index); a shoot's or sleep's is what was asked (< 0: the first of the key).
        const std::int32_t record = s.kind == Kind::prepare ? s.index : s.asked;
        auto same = open.end();
        if (record >= 0) {
            same = std::find_if(open.begin(), open.end(),
                                [&s, record](const Shot& o) { return o.key == s.key && o.index == record; });
        } else if (s.kind != Kind::prepare) {
            for (auto o = open.begin(); o != open.end(); ++o) {  // the lowest record of the key, as IndexMap
                if (o->key == s.key && (same == open.end() || o->index < same->index)) {
                    same = o;
                }
            }
        }
        if (same != open.end()) {
            open.erase(same);  // shot, slept, or prepared again: the older one is over
        }
        if (s.kind == Kind::prepare && record >= 0) {
            open.push_back(s);
        }
    }
    return open;
}

Planned Plan(const Shots& owner, std::uint32_t delivered, bool started) {
    Planned out;
    out.delivered = owner.seq;
    // A first sample or a new owner (its count behind ours): this owner's count from its start.
    const bool fresh = !started || owner.seq < delivered;
    const std::uint32_t from = fresh ? 1 : delivered + 1;
    if (!fresh && owner.seq == delivered) {
        return out;
    }
    out.restarted = fresh;
    if (owner.seq < from) {
        return out;  // an owner with no shot yet
    }
    // Covered: the list holds every seq from `from` to the newest. A fresh copy whose list holds the owner's first
    // shot on makes all of it (a new owner's first shots come in its first samples, rows 222, 286: twinrova-286).
    const std::uint32_t missing = owner.seq - from + 1;
    if (owner.recent.size() >= missing && owner.recent.back().seq == owner.seq &&
        owner.recent[owner.recent.size() - missing].seq == from) {
        out.make.assign(owner.recent.end() - static_cast<std::ptrdiff_t>(missing), owner.recent.end());
        return out;
    }
    // Not covered (shots before we came, or a gap): no old moment is made, but a prepare not shot or slept yet is
    // a bullet the owner holds awake now (state): it is made, so the owner's shoot of it that follows is made too.
    out.restarted = true;
    out.make = OpenPrepares(owner.recent);
    out.open = out.make.size();
    return out;
}

Answer OwnCall(Role role, Kind kind, bool our_call) {
    if (role != Role::copy || our_call) {
        return {};
    }
    return {true, kind == Kind::prepare ? ~std::uint64_t{0} : 0};  // -1, or false
}

std::vector<std::uint8_t> Rebased(const Template& t, std::uint64_t to) {
    std::vector<std::uint8_t> out = t.bytes;
    const std::uint64_t size = out.size();
    for (std::size_t i = 0; i + 8 <= out.size(); i += 8) {
        std::uint64_t v = 0;
        std::memcpy(&v, out.data() + i, 8);
        if (v >= t.at && v - t.at < size) {
            v = v - t.at + to;
            std::memcpy(out.data() + i, &v, 8);
        }
    }
    return out;
}

bool PatchPrepare(std::vector<std::uint8_t>& block, const Shot& shot) {
    if (shot.kind != Kind::prepare || block.size() < addr::kPrepareSize) {
        return false;
    }
    std::memcpy(block.data() + addr::kPrepareKey, &shot.key, 4);
    std::memcpy(block.data() + addr::kPrepareIndex, &shot.asked, 4);
    std::memcpy(block.data() + addr::kPrepareTail, shot.tail.data(), kPrepareTailSize);
    return true;
}

bool PlaceUnset(const Shot& shot) {
    std::array<float, 3> place{};
    std::memcpy(place.data(), shot.tail.data(), sizeof place);
    return shot.kind == Kind::prepare && place[0] == 0.0f && place[1] == 0.0f && place[2] == 0.0f;
}

void SetPlace(Shot& shot, const std::array<float, 3>& place) {
    std::memcpy(shot.tail.data(), place.data(), sizeof place);
    // Its 3x3 (after the place) left all 0 with it: the plain one, so the bullet is not made flat.
    std::array<float, 9> turn{};
    std::memcpy(turn.data(), shot.tail.data() + sizeof place, sizeof turn);
    if (std::all_of(turn.begin(), turn.end(), [](float v) { return v == 0.0f; })) {
        turn[0] = turn[4] = turn[8] = 1.0f;
        std::memcpy(shot.tail.data() + sizeof place, turn.data(), sizeof turn);
    }
}

bool PatchShoot(std::vector<std::uint8_t>& block, const Shot& shot, std::int32_t local_index) {
    if (shot.kind != Kind::shoot || block.size() < addr::kShootTail + kShootTailSize) {
        return false;
    }
    std::memcpy(block.data() + addr::kShootKey, &shot.key, 4);
    std::memcpy(block.data() + addr::kShootIndex, &local_index, 4);
    std::memcpy(block.data() + addr::kShootTail, shot.tail.data(), kShootTailSize);
    return true;
}

namespace {

template <typename T>
T Get(const std::vector<std::uint8_t>& b, std::uint64_t at) {
    T v{};
    std::memcpy(&v, b.data() + at, sizeof v);
    return v;
}

template <typename T>
void Put(std::vector<std::uint8_t>& b, std::uint64_t at, T v) {
    std::memcpy(b.data() + at, &v, sizeof v);
}

// The list at `list` of a block: false when it is not the node's own inline one, or over the wire's limits.
bool ReadList(const std::vector<std::uint8_t>& b, std::uint64_t at, std::uint64_t list,
              std::vector<coop::protocol::ShooterValue>& out) {
    const auto count = Get<std::uint32_t>(b, list + addr::kListCount);
    if (Get<std::uint32_t>(b, list) != addr::kListCapacity || count > coop::protocol::kMaxShooterBodyValues ||
        Get<std::uint64_t>(b, list + addr::kListEntries) != at + list + addr::kListFirst) {
        return false;
    }
    for (std::uint32_t i = 0; i < count; ++i) {
        const std::uint64_t entry = list + addr::kListFirst + i * addr::kEntrySize;
        const auto type = Get<std::uint32_t>(b, entry);
        if (type < 2 || type > 5 || Get<std::uint64_t>(b, entry + addr::kEntryName) != at + entry + addr::kEntryText ||
            Get<std::uint32_t>(b, entry + addr::kEntryNameRoom) != addr::kEntryTextRoom) {
            return false;
        }
        coop::protocol::ShooterValue v;
        v.type = static_cast<coop::protocol::ShooterValueType>(type);
        const char* text = reinterpret_cast<const char*>(b.data() + entry + addr::kEntryText);
        const char* end = std::find(text, text + addr::kEntryTextRoom, '\0');
        v.name.assign(text, end);
        std::memcpy(v.value.data(), b.data() + entry + addr::kEntryValue, coop::protocol::ShooterValueBytes(v.type));
        out.push_back(std::move(v));
    }
    return true;
}

// The list as the nodes set it up: 32 entries, each pointing at its own name buffer, then the owner's values.
void PutList(std::vector<std::uint8_t>& b, std::uint64_t to, std::uint64_t list,
             const std::vector<coop::protocol::ShooterValue>& values) {
    Put<std::uint32_t>(b, list, addr::kListCapacity);
    Put<std::uint64_t>(b, list + addr::kListEntries, to + list + addr::kListFirst);
    Put<std::uint32_t>(b, list + addr::kListCount, static_cast<std::uint32_t>(values.size()));
    for (std::uint32_t i = 0; i < addr::kListCapacity; ++i) {
        const std::uint64_t entry = list + addr::kListFirst + i * addr::kEntrySize;
        Put<std::uint64_t>(b, entry + addr::kEntryName, to + entry + addr::kEntryText);
        Put<std::uint32_t>(b, entry + addr::kEntryNameRoom, addr::kEntryTextRoom);
        if (i < values.size()) {
            const coop::protocol::ShooterValue& v = values[i];
            Put<std::uint32_t>(b, entry, static_cast<std::uint32_t>(v.type));
            std::memcpy(b.data() + entry + addr::kEntryText, v.name.data(), v.name.size());  // (valid: shorter, 0 after)
            std::memcpy(b.data() + entry + addr::kEntryValue, v.value.data(), coop::protocol::ShooterValueBytes(v.type));
        }
    }
}

}  // namespace

std::uint64_t ShootTable(std::uint8_t cls) {
    return cls == 1 ? addr::kShootTableA : cls == 2 ? addr::kShootTableB : 0;
}

std::uint8_t ShootClass(std::uint64_t vtable, std::uint64_t main_base) {
    if (main_base == 0) {
        return 0;
    }
    return vtable == main_base + addr::kShootTableA ? 1 : vtable == main_base + addr::kShootTableB ? 2 : 0;
}

std::optional<Body> ReadBody(Kind kind, const std::vector<std::uint8_t>& bytes, std::uint64_t at,
                             const std::string& name, std::uint64_t main_base, std::string* why) {
    Body body;
    body.kind = kind;
    body.seq = 1;  // (for the check)
    if (kind == Kind::prepare && bytes.size() >= addr::kPrepareSize) {
        body.name = name;
        if (!ReadList(bytes, at, addr::kPrepareList, body.list)) {
            *why = "its value list is not one we know";
            return std::nullopt;
        }
    } else if (kind == Kind::shoot && bytes.size() >= addr::kShootSize) {
        const auto vtable = Get<std::uint64_t>(bytes, 0);
        body.cls = ShootClass(vtable, main_base);
        if (body.cls == 0) {
            char text[64];
            std::snprintf(text, sizeof text, "its class main+0x%llx is not one we know",
                          static_cast<unsigned long long>(vtable - main_base));
            *why = text;
            return std::nullopt;
        }
        if (!ReadList(bytes, at, addr::kShootList, body.list)) {
            *why = "its value list is not one we know";
            return std::nullopt;
        }
        const auto from = bytes.begin() + static_cast<std::ptrdiff_t>(addr::kShootPlain);
        body.plain.assign(from, from + static_cast<std::ptrdiff_t>(*coop::protocol::ShooterPlainBytes(kind, body.cls)));
    } else {
        *why = "its block was not read";
        return std::nullopt;
    }
    if (!coop::protocol::ValidShooterBody(body)) {
        *why = "a name or value is over the limits";
        return std::nullopt;
    }
    body.seq = 0;
    return body;
}

std::vector<std::uint8_t> BuildPrepare(const Shot& shot, const Body& body, std::uint64_t to, std::uint64_t name_at) {
    if (shot.kind != Kind::prepare || body.kind != Kind::prepare || body.seq != shot.seq ||
        !coop::protocol::ValidShooterBody(body)) {
        return {};
    }
    std::vector<std::uint8_t> b(addr::kPrepareSize);
    Put<std::uint64_t>(b, addr::kPrepareName, name_at);
    PutList(b, to, addr::kPrepareList, body.list);
    return PatchPrepare(b, shot) ? b : std::vector<std::uint8_t>{};
}

std::vector<std::uint8_t> BuildShoot(const Shot& shot, const Body& body, std::uint64_t to, std::uint64_t main_base,
                                     std::int32_t local_index) {
    if (shot.kind != Kind::shoot || body.kind != Kind::shoot || body.seq != shot.seq || main_base == 0 ||
        !coop::protocol::ValidShooterBody(body)) {
        return {};
    }
    std::vector<std::uint8_t> b(addr::kShootPlain + body.plain.size());
    Put<std::uint64_t>(b, 0, main_base + ShootTable(body.cls));
    PutList(b, to, addr::kShootList, body.list);
    std::memcpy(b.data() + addr::kShootPlain, body.plain.data(), body.plain.size());
    return PatchShoot(b, shot, local_index) ? b : std::vector<std::uint8_t>{};
}

Bodies FitBodies(const std::vector<Body>& bodies) {
    Bodies out;
    std::size_t bytes = 1;
    for (auto b = bodies.rbegin(); b != bodies.rend() && out.recent.size() < kMaxShots; ++b) {
        const std::size_t more = coop::protocol::ShooterBodyBytes(*b);
        if (bytes + more > coop::protocol::kMaxShooterBodyBytes) {
            break;
        }
        bytes += more;
        out.recent.push_back(*b);
    }
    std::reverse(out.recent.begin(), out.recent.end());
    return out;
}

void IndexMap::Took(std::uint32_t key, std::int32_t owner_index, std::int32_t local_index) {
    if (owner_index >= 0 && local_index >= 0) {
        // Our record is this owner's record from now on: an older one it was made for ended unsaid (row 2297).
        std::erase_if(map_, [&](const auto& kv) { return kv.first.first == key && kv.second == local_index; });
        map_[{key, owner_index}] = local_index;
    }
}

std::optional<std::int32_t> IndexMap::Local(std::uint32_t key, std::int32_t owner_index) const {
    if (owner_index < 0) {
        // "the first prepared one": only when we hold a prepared one of this key at all
        const auto it = map_.lower_bound({key, 0});
        return it != map_.end() && it->first.first == key ? std::optional<std::int32_t>(owner_index) : std::nullopt;
    }
    const auto it = map_.find({key, owner_index});
    return it == map_.end() ? std::nullopt : std::optional<std::int32_t>(it->second);
}

std::optional<std::int32_t> IndexMap::Owner(std::uint32_t key, std::int32_t local_index) const {
    for (auto it = map_.lower_bound({key, std::numeric_limits<std::int32_t>::min()}); it != map_.end() && it->first.first == key;
         ++it) {
        if (it->second == local_index) {
            return it->first.second;
        }
    }
    return std::nullopt;
}

void IndexMap::Slept(std::uint32_t key, std::int32_t owner_index) { map_.erase({key, owner_index}); }

void IndexMap::Clear() { map_.clear(); }

}  // namespace CoopBossShooter
