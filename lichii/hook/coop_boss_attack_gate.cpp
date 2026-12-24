// SPDX-License-Identifier: GPL-3.0-or-later
// fix-phantom-no-attack-r5-0152 (LOG BUILD): see coop_boss_attack_gate.h. r6: the third wait (target info up to date).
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
        Info& i = g.info;
        i.read = Get(read, slot + addr::kSlotActorId, i.slot_id) && Get(read, slot + addr::kSlotSinceUpdate, i.since_update) &&
                 Get(read, slot + addr::kSlotSinceSet, i.since_set) && Get(read, slot + addr::kSlotAffiliation, i.affiliation) &&
                 read(slot + addr::kSlotModes, i.modes, sizeof i.modes) && read(slot + addr::kSlotPos, i.pos, sizeof i.pos) &&
                 read(slot + addr::kSlotAttackPos, i.attack_pos, sizeof i.attack_pos);
    }
    g.target = target;
    if (std::uint64_t tp = 0; target != 0 && Get(read, target + addr::kActorComponents, tp) && tp != 0) {
        Info& i = g.info;
        i.actor = Get(read, target + addr::kActorId, i.actor_id) && Get(read, target + addr::kActorState, i.actor_state);
        std::uint64_t part = 0;
        if (Get(read, tp + addr::kComponentTeam, part) && part != 0) i.team_read = Get(read, part + addr::kTeamValue, i.team);
        if (Get(read, tp + addr::kComponentSense, part) && part != 0) i.sense_read = Get(read, part + addr::kSenseFlags, i.sense);
        if (Get(read, tp + addr::kComponentPlaces, part) && part != 0) {
            i.places_read = Get(read, part + addr::kPlacesCount, i.places) && Get(read, part + addr::kPlacesOff, i.places_off) &&
                            Get(read, part + addr::kPlacesSkip, i.places_skip);
        }
    }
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
    case Closed::stale: return "CLOSED by his target info (NOT up to date: his flight node waits on it, node 59)";
    }
    return "?";
}

Closed Verdict(const Gate& g) {
    const auto ball = std::find_if(g.balls.begin(), g.balls.end(), [](const Ball& b) { return b.key == kKeyLightBall; });
    if (!g.slot || ball == g.balls.end()) return Closed::unread;
    // The game's query: IsTargetInfoUpToDate = the slot's +0xc8 is 0.0 (main+0x2aee698); his sequence's node 59 holds
    // his flight while it is not, before either other check is asked.
    if (g.info.read && g.kind == 2 && g.info.since_update != 0.0f) return Closed::stale;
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
    if (g.info.read) {
        const Info& i = g.info;
        char b[260];
        std::snprintf(b, sizeof b, " | info %s; slot id %#x", i.since_update == 0.0f ? "up to date" : "NOT up to date",
                      i.slot_id);
        s += b;
        if (i.actor) {
            std::snprintf(b, sizeof b, " its actor's %#x (%s) state %u", i.actor_id,
                          i.actor_id == i.slot_id ? "same" : "ANOTHER", i.actor_state);
            s += b;
        }
        std::snprintf(b, sizeof b, ", side %u", i.affiliation);
        s += b;
        if (i.team_read) {
            std::snprintf(b, sizeof b, " its actor's %u", i.team);
            s += b;
        }
        std::snprintf(b, sizeof b, ", modes +0x12c %#x +0x12d %#x +0x12e %#x", i.modes[0], i.modes[1], i.modes[2]);
        s += b;
        if (i.sense_read) {
            std::snprintf(b, sizeof b, ", sense %#x", i.sense);
            s += b;
        }
        if (i.places_read) {
            std::snprintf(b, sizeof b, ", places %u off %#x skip %#x", i.places, i.places_off, i.places_skip);
            s += b;
        } else if (i.actor) {
            s += ", no places part";
        }
        if (const std::string why = StaleWhy(i, g.kind, g.forbid); !why.empty()) s += ": NO UPDATE: " + why;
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

std::string StaleWhy(const Info& i, std::uint8_t kind, std::uint8_t forbid) {
    (void)forbid;
    if (!i.read || kind != 2) return "";
    // main+0x37a9e0: the slot's actor, its id and its state.
    if (!i.actor) return "the slot's actor is not read (gone, or no link)";
    if (i.actor_id != i.slot_id) return "the slot's id is another actor's than its link's (main+0x37ac08)";
    if (i.actor_state < 2 || i.actor_state > 5) return "its actor's state is not 2 to 5 (main+0x37ab40, 0x37ac18)";
    // main+0x37ea20: the team.
    if (i.team_read && (i.team == 6 || i.team != i.affiliation)) return "its actor's side is not the slot's (main+0x37ea2c)";
    // main+0x37eaa4: the slot's own switch.
    if ((i.modes[1] & 0x5) == 0x4) return "the slot's +0x12d switches its update off (main+0x37eaa4)";
    // fix-phantom-target-set-r7-0152: with bit 0 the update goes by main+0x37f0b0 and stops only on these two.
    if ((i.modes[1] & 0x3) == 0x1 && (i.modes[0] & 0x8) != 0) return "the slot's +0x12d bit 0 with +0x12c bit 3 (main+0x37fb38)";
    if ((i.modes[1] & 0x3) == 0x3 && (i.modes[0] & 0x18) == 0x18) {
        return "the slot's +0x12d bits 0|1 with +0x12c bits 3 and 4 (main+0x37f150)";
    }
    return "";
}

std::string Moving(const Gate& g) {
    if (!g.info.read) return "";
    const Info& i = g.info;
    char b[200];
    std::snprintf(b, sizeof b, " [since update %.1f, since set %.1f, pos %.1f %.1f %.1f, attack pos %.1f %.1f %.1f]",
                  i.since_update, i.since_set, i.pos[0], i.pos[1], i.pos[2], i.attack_pos[0], i.attack_pos[1],
                  i.attack_pos[2]);
    return b;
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
    return "boss gate: " + name + ": " + s.text + Moving(g) + " (" + why + ")";
}

void Watch::Forget(std::span<const std::uint64_t> alive) {
    std::erase_if(seen_, [&](const auto& e) { return std::find(alive.begin(), alive.end(), e.first) == alive.end(); });
}

}  // namespace CoopBossAttackGate
