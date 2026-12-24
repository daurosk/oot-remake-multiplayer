// SPDX-License-Identifier: GPL-3.0-or-later
// fix-phantom-no-attack-r5-0152 (LOG BUILD): see coop_boss_attack_gate.h.
#include "coop_boss_attack_gate.h"

#include <algorithm>
#include <cstdio>

namespace CoopBossAttackGate {

namespace {

template <typename T>
bool Get(const Reader& read, std::uint64_t address, T& out) {
    return read(address, &out, sizeof out);
}

std::string Hex(std::uint64_t v) {
    char b[24];
    std::snprintf(b, sizeof b, "%#llx", static_cast<unsigned long long>(v));
    return b;
}

Record ReadRecord(const Reader& read, std::uint64_t record) {
    Record r;
    std::uint8_t states[3]{};
    if (read(record + addr::kRecordState, states, sizeof states)) {
        r.state = states[0];
        r.asked = states[1];
        r.is_asked = states[2];
    }
    std::uint64_t holder = 0, actor = 0;
    std::uint32_t id = 0xffffffffu, held = 0;
    if (Get(read, record + addr::kRecordHandle + addr::kHandleId, id) && id != 0xffffffffu &&
        Get(read, record + addr::kRecordHandle + addr::kHandleHolder, holder) && holder != 0 &&
        Get(read, holder + addr::kHolderId, held) && held == id && Get(read, holder + addr::kHolderActor, actor) &&
        actor != 0) {
        std::uint32_t words[2]{};
        if (read(actor + addr::kActorState, words, sizeof words)) {
            r.handle = true;
            r.actor_state = words[0];
            r.requests = words[1];
        }
    }
    return r;
}

std::optional<Ball> ReadBall(const Reader& read, std::uint64_t shooter, std::uint32_t key) {
    std::uint64_t map = 0;
    std::uint32_t slots = 0;
    if (key == 0 || !Get(read, shooter + addr::kShooterMap, map) || map == 0 ||
        !Get(read, shooter + addr::kShooterSlots, slots) || slots == 0 || slots > kMaxSlots) {
        return std::nullopt;
    }
    // The game's walk (main+0x2eb4524): from key % slots on, to the key or an empty slot.
    std::uint32_t at = key % slots;
    for (std::uint32_t n = 0; n < slots; ++n, at = at + 1 >= slots ? 0 : at + 1) {
        const std::uint64_t entry = map + addr::kEntrySize * at;
        std::uint32_t k = 0;
        if (!Get(read, entry, k) || k == 0) return std::nullopt;
        if (k != key) continue;
        Ball b;
        b.key = key;
        std::uint32_t count = 0;
        std::uint8_t max = 0;
        std::uint64_t records = 0;
        if (!Get(read, entry + addr::kEntryCount, count) || !Get(read, entry + addr::kEntryMax, max) ||
            !Get(read, entry + addr::kEntryFlags, b.flags) || !Get(read, entry + addr::kEntryReserve, b.reserve) ||
            !Get(read, entry + addr::kEntryRecords, records)) {
            return std::nullopt;
        }
        b.count = std::min<std::uint32_t>(count, max);
        for (std::uint32_t i = 0; records != 0 && i < b.count && i < kMaxRecords; ++i) {
            b.records.push_back(ReadRecord(read, records + addr::kRecordSize * i));
        }
        return b;
    }
    return std::nullopt;
}

}  // namespace

bool AtRest(const Record& r, std::int32_t entry_reserve) {
    if (!r.handle) return false;
    const bool asleep = r.actor_state == addr::kActorAsleepA || r.actor_state == addr::kActorAsleepB;
    if (asleep && r.state == 0 && (r.requests & addr::kActorBusyBit) == 0 && (r.requests & addr::kActorBusyBits) == 0) {
        return true;
    }
    return entry_reserve >= 0 && r.state == addr::kRecordReserved;
}

bool AtRest(const Ball& b) {
    if ((b.flags & 0x2) == 0) return false;
    return std::any_of(b.records.begin(), b.records.end(), [&b](const Record& r) { return AtRest(r, b.reserve); });
}

Gate ReadGate(const Reader& read, std::uint64_t boss, std::uint64_t target, std::span<const std::uint32_t> keys) {
    Gate g;
    std::uint64_t parts = 0, component = 0;
    if (boss == 0 || !Get(read, boss + addr::kActorComponents, parts) || parts == 0) return g;
    if (Get(read, parts + addr::kComponentTarget, component) && component != 0) {
        const std::uint64_t slot = component + addr::kSlots;
        g.slot = Get(read, slot + addr::kSlotKind, g.kind) && Get(read, slot + addr::kSlotForbid, g.forbid) &&
                 Get(read, slot + addr::kSlotPermission, g.permission);
    }
    g.target = target;
    std::uint64_t target_parts = 0, balance = 0;
    if (target != 0 && Get(read, target + addr::kActorComponents, target_parts) && target_parts != 0 &&
        Get(read, target_parts + addr::kComponentBalance, balance) && balance != 0) {
        g.balance = Get(read, balance + addr::kBalanceNew, g.balance_new) &&
                    Get(read, balance + addr::kBalanceNow, g.balance_now);
    }
    std::uint64_t shooter = 0;
    if (Get(read, parts + addr::kComponentShooter, shooter) && shooter != 0) {
        for (const std::uint32_t key : keys) {
            if (auto b = ReadBall(read, shooter, key)) g.balls.push_back(std::move(*b));
        }
    }
    return g;
}

const char* ClosedText(Closed c) {
    switch (c) {
    case Closed::unread: return "NOT READ";
    case Closed::open: return "OPEN (both checks pass: his action sequence may ask an attack)";
    case Closed::permission: return "CLOSED by his target's attack permission (his ball is at rest)";
    case Closed::ball: return "CLOSED by his ball (not at rest; his target may be attacked)";
    case Closed::both: return "CLOSED by both (his target's attack permission and his ball)";
    }
    return "?";
}

Closed Verdict(const Gate& g) {
    const auto ball = std::find_if(g.balls.begin(), g.balls.end(), [](const Ball& b) { return b.key == kKeyLightBall; });
    if (!g.slot || ball == g.balls.end()) return Closed::unread;
    const bool forbidden = (g.forbid & 0x1) != 0;
    const bool rest = AtRest(*ball);
    return forbidden ? (rest ? Closed::permission : Closed::both) : rest ? Closed::open : Closed::ball;
}

std::string Text(const Gate& g, std::string_view who) {
    std::string s = std::string("attack ") + ClosedText(Verdict(g));
    if (!g.slot) {
        s += " | slot 0 not read";
    } else {
        char b[160];
        std::snprintf(b, sizeof b, " | slot 0 = %.*s (%s) kind %u, forbid byte %#x (bit 0 %s), +0xd8 %#x", int(who.size()),
                      who.data(), Hex(g.target).c_str(), g.kind, g.forbid, (g.forbid & 0x1) != 0 ? "SET" : "clear",
                      g.permission);
        s += b;
        if (g.target == 0) {
            s += "; no target actor";
        } else if (!g.balance) {
            s += "; its target has no component at +0x248 (the game: not forbidden)";
        } else {
            std::snprintf(b, sizeof b, "; its target's flags +0x36 %#x (bits 1|2 %s), new +0x34 %#x", g.balance_now,
                          (g.balance_now & addr::kBalanceForbid) != 0 ? "SET" : "clear", g.balance_new);
            s += b;
        }
    }
    if (g.balls.empty()) s += " | no ball key in his Shooter";
    for (const Ball& b : g.balls) {
        char t[200];
        std::snprintf(t, sizeof t, " | ball %s: %s (entry flags %#x, +0x24 %d, %u record(s))", Hex(b.key).c_str(),
                      AtRest(b) ? "at rest" : "NOT at rest", b.flags, b.reserve, b.count);
        s += t;
        for (std::size_t i = 0; i < b.records.size(); ++i) {
            const Record& r = b.records[i];
            if (r.handle) {
                std::snprintf(t, sizeof t, " [%zu: state %u asked %u/%u, bullet state %u (%s) word +0x30 %#x: %s]", i,
                              r.state, r.asked, r.is_asked, r.actor_state,
                              r.actor_state == addr::kActorAsleepA || r.actor_state == addr::kActorAsleepB ? "asleep"
                                                                                                           : "awake",
                              r.requests, AtRest(r, b.reserve) ? "rest" : "no rest");
            } else {
                std::snprintf(t, sizeof t, " [%zu: state %u asked %u/%u, its handle holds no bullet: no rest]", i,
                              r.state, r.asked, r.is_asked);
            }
            s += t;
        }
    }
    return s;
}

std::optional<std::string> Watch::Step(std::uint64_t now_us, std::uint64_t key, const std::string& name, const Gate& g,
                                       std::string_view who) {
    Seen& s = seen_[key];
    std::string text = Text(g, who);
    const Closed closed = Verdict(g);
    const bool changed = !s.said || text != s.text;
    const bool due = !s.said || now_us - s.said_us >= kSayEveryUs;
    const bool gap = !s.said || closed != s.closed || now_us - s.said_us >= kSayGapUs;
    if (!due && !(changed && gap)) return std::nullopt;
    const char* why = !s.said ? "first" : changed ? "changed" : "every 5 s";
    s.text = std::move(text);
    s.closed = closed;
    s.said_us = now_us;
    s.said = true;
    return "boss gate: " + name + ": " + s.text + " (" + why + ")";
}

void Watch::Forget(std::span<const std::uint64_t> alive) {
    std::erase_if(seen_, [&](const auto& e) { return std::find(alive.begin(), alive.end(), e.first) == alive.end(); });
}

}  // namespace CoopBossAttackGate
