// SPDX-License-Identifier: GPL-3.0-or-later
//
// design-navi-target phase 1 (0.13.2): Navi's target colour on every screen. Her look (the Wait halo, the trail,
// LockOn_St/Ed) is picked by her ELink user from XLink properties her AI sets (navi-target-p0 F0-3): her attention
// type (None 0, NPC 1, Gimmick 2, Enemy 3, AsEnemyGimick 4) and two bools, locking on and hidden. Each game reads
// its own Npc_Navi's values and sends them as NAVI_STATE (Sender); the others keep each player's last one (States,
// stale after kStaleMs = the player has no target) and set the same values on that player's fairy (Dm_Npc_Navi has
// the same property table) with the game's own lookup and setter through the cave (Applier plans the calls), so the
// game shows her own colour and lock ring. Nothing here draws or tints. Plain logic, tested in
// tests/lichii/navi_state_test.cpp; the game glue is coop_fairy.cpp (ShareNavi reads, the fairy caller sets).
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "coop/protocol/messages.hpp"
#include "coop_navi_override.h"

namespace CoopNaviState {

// Offsets into main of build e0f3ccfaf50065ae and into the game's objects (navi-target-p0, F0-2).
namespace addr {
// void LookupProperty(xlink, const char* const* name, Handle* out): out = 0x3ffff, then the index of `name` in the
// xlink's property names and flags bit 0 / 1 when the ELink / SLink user's resource uses it.
inline constexpr std::uint64_t kLookupProperty = 0x19160;
// void SetPropertyS32(xlink, const Handle* h, s32 v): writes the value (and its dirty bit) into the users the
// handle's flags name; nothing when index < 0.
inline constexpr std::uint64_t kSetPropertyS32 = 0x3bd01a0;
inline constexpr std::uint64_t kActorXLinkRef = 0x270;   // actor -> its xlink holder
inline constexpr std::uint64_t kXLinkObject = 0x68;      // holder -> the xlink2 object (CoopNaviGlow::UserOf's chain)
inline constexpr std::uint64_t kNames = 0x60;            // xlink -> the first property name table
inline constexpr std::uint64_t kNames2 = 0x68;           // xlink -> the second (its indices after the first's)
inline constexpr std::uint64_t kELinkUser = 0x70;        // xlink -> the ELink user (0x78 the SLink user)
inline constexpr std::uint64_t kUserValues = 0x98;       // user -> s32 values, by property index
// First table: s32 count +0x18, entry pointers +0x20. Second: s32 count +0x8, entry pointers +0x10.
// An entry: the name's chars +0x8, s32 its size with the closing zero +0x10.
inline constexpr std::uint64_t kNamesCount = 0x18, kNamesEntries = 0x20;
inline constexpr std::uint64_t kNames2Count = 0x8, kNames2Entries = 0x10;
inline constexpr std::uint64_t kEntryName = 0x8, kEntrySize = 0x10;
// design-row481 P2-1: the Navi manager's target place, 3 floats (CoopNaviOverride::ManagerAt + this). Written each
// frame from her target's position component (vec at +0x74), next to the target id at manager + 0xa78 (the same
// object, x19): main+0x49886c..0x498878, dump c_026.cpp 21759-21761.
inline constexpr std::uint64_t kManagerTargetPlace = 0xaf0;
}  // namespace addr

// The properties we copy, in the romfs XLinkPropertyTable's own names (UTF-8).
enum Prop : std::uint8_t { kType = 0, kLockingOn = 1, kHidden = 2 };
inline constexpr std::size_t kProps = 3;
inline constexpr std::array<std::string_view, kProps> kPropNames{
    "\xe3\x82\xa2\xe3\x83\x86\xe3\x83\xb3\xe3\x82\xb7\xe3\x83\xa7\xe3\x83\xb3\xe3\x82\xbf\xe3\x82\xa4\xe3\x83\x97",  // アテンションタイプ
    "\xe3\x83\xad\xe3\x83\x83\xe3\x82\xaf\xe3\x82\xaa\xe3\x83\xb3\xe4\xb8\xad\xe3\x81\x8b",  // ロックオン中か
    "\xe9\x9a\xa0\xe3\x82\x8c\xe3\x81\xa6\xe3\x81\x84\xe3\x82\x8b\xe3\x81\x8b",  // 隠れているか
};

// What one player's Navi shows; `target` the player she is locked on and `rel` her place minus that player's shown
// body's place (phase 2).
struct State {
    std::uint8_t type = coop::protocol::kNaviAttentionNone;
    std::uint8_t flags = 0;  // coop::protocol::kNaviLockingOn, kNaviHidden
    std::uint8_t target = 0;
    std::array<float, 3> rel{};
    bool operator==(const State&) const = default;
};

inline std::int32_t ValueOf(const State& s, Prop p) {
    switch (p) {
    case kType: return s.type;
    case kLockingOn: return (s.flags & coop::protocol::kNaviLockingOn) != 0 ? 1 : 0;
    case kHidden: return (s.flags & coop::protocol::kNaviHidden) != 0 ? 1 : 0;
    }
    return 0;
}

// Our Navi's values as read (an unread one: nullopt) -> the state to send. A type outside the game's enum or an
// unread type is None; a bool reads as on when not zero.
inline State FromValues(const std::array<std::optional<std::int32_t>, kProps>& v) {
    State s;
    if (v[kType] && *v[kType] >= 0 && *v[kType] <= coop::protocol::kNaviAttentionAsEnemyGimmick) {
        s.type = static_cast<std::uint8_t>(*v[kType]);
    }
    if (v[kLockingOn] && *v[kLockingOn] != 0) s.flags |= coop::protocol::kNaviLockingOn;
    if (v[kHidden] && *v[kHidden] != 0) s.flags |= coop::protocol::kNaviHidden;
    return s;
}

// The index of `name` in an xlink object's property names, read only, as the game's LookupProperty finds it
// (first table, then the second with the first's count added). `read(address, out, size)` -> false when unreadable.
// Used for our own Npc_Navi (the present thread may not call game code); nullopt: not found or not readable.
template <class Read>
std::optional<std::int32_t> FindIndex(Read&& read, std::uint64_t xlink, std::string_view name) {
    constexpr std::int32_t kMostNames = 512;
    const auto scan = [&](std::uint64_t table, std::uint64_t count_at, std::uint64_t entries_at) -> std::optional<std::int32_t> {
        std::int32_t count = 0;
        std::uint64_t entries = 0;
        if (table == 0 || !read(table + count_at, &count, sizeof count) || count <= 0 || count > kMostNames ||
            !read(table + entries_at, &entries, sizeof entries) || entries == 0) {
            return std::nullopt;
        }
        for (std::int32_t i = 0; i < count; ++i) {
            std::uint64_t entry = 0, chars = 0;
            std::int32_t size = 0;
            if (!read(entries + 8u * static_cast<std::uint64_t>(i), &entry, sizeof entry) || entry == 0 ||
                !read(entry + addr::kEntryName, &chars, sizeof chars) || chars == 0 ||
                !read(entry + addr::kEntrySize, &size, sizeof size)) {
                continue;
            }
            // design-form-attack B1 (B3): `size` is the entry's BUFFER size (the game writes a zero at chars[size - 1]
            // and compares byte by byte up to the closing zero, f_7100019160), not the text's length + 1. So: the
            // buffer holds our name and its zero, the text equals the name, and the byte after it is zero.
            std::array<char, 64> text{};
            if (name.size() >= text.size() || size <= static_cast<std::int32_t>(name.size()) ||
                !read(chars, text.data(), name.size() + 1)) {
                continue;
            }
            if (text[name.size()] == 0 && std::string_view(text.data(), name.size()) == name) return i;
        }
        return std::nullopt;
    };
    std::uint64_t first = 0, second = 0;
    if (!read(xlink + addr::kNames, &first, sizeof first)) return std::nullopt;
    if (const auto i = scan(first, addr::kNamesCount, addr::kNamesEntries)) return i;
    if (!read(xlink + addr::kNames2, &second, sizeof second)) return std::nullopt;
    if (const auto i = scan(second, addr::kNames2Count, addr::kNames2Entries)) {
        std::uint16_t before = 0;  // (the game adds the first table's count as a u16)
        if (first != 0 && !read(first + addr::kNamesCount, &before, sizeof before)) return std::nullopt;
        return *i + before;
    }
    return std::nullopt;
}

// design-form-attack B1: when a name is not found, what the first table holds: its count and its first entry's size
// and first 16 bytes (hex), so one log shows why. "unreadable" when the walk fails.
template <class Read>
std::string TableHead(Read&& read, std::uint64_t xlink) {
    std::uint64_t first = 0, entries = 0, entry = 0, chars = 0;
    std::int32_t count = 0, size = 0;
    if (!read(xlink + addr::kNames, &first, sizeof first) || first == 0 ||
        !read(first + addr::kNamesCount, &count, sizeof count)) {
        return "first table unreadable";
    }
    std::string out = "first table count " + std::to_string(count);
    if (count <= 0 || !read(first + addr::kNamesEntries, &entries, sizeof entries) || entries == 0 ||
        !read(entries, &entry, sizeof entry) || entry == 0 || !read(entry + addr::kEntryName, &chars, sizeof chars) ||
        chars == 0 || !read(entry + addr::kEntrySize, &size, sizeof size)) {
        return out + ", entry 0 unreadable";
    }
    out += ", entry 0 size " + std::to_string(size) + " text";
    static constexpr char kHex[] = "0123456789abcdef";
    for (std::uint64_t i = 0; i < 16; ++i) {
        std::uint8_t b = 0;
        if (!read(chars + i, &b, 1)) {
            out += " ??";
            break;
        }
        out += ' ';
        out += kHex[b >> 4];
        out += kHex[b & 15];
    }
    return out;
}

// design-navi-target phase 2: who our Navi is locked on. One live body of another player as our game has it: the
// shown `_Pvp` body, a parked twin or donor, a lift's spare (CoopPuppet::Director::LivePvp*); `id` the game's actor id
// [actor + 0x18], what the lock-on manager's ActorLink keeps (CoopPvpNative::kLinkActorId).
struct Body {
    std::uint8_t player = 0;
    std::uint32_t id = 0xffffffffu;
};
inline constexpr std::uint32_t kNoLock = 0xffffffffu;  // (CoopPvpNative::kNoLockId)
// The player whose body our lock-on names; 0: no lock, or a lock on anything else (an enemy, a sign, an NPC).
inline std::uint8_t PlayerOfLock(std::uint32_t lock_id, const std::vector<Body>& bodies) {
    if (lock_id == kNoLock) return 0;
    for (const Body& b : bodies) {
        if (b.player != 0 && b.player <= coop::protocol::kMaxPlayers && b.id == lock_id) return b.player;
    }
    return 0;
}
// design-form-attack B1 (B5-B8): the lock source is Navi's OWN manager, not the cursor link: the u32 actor id at
// manager + kTargetId (her target, from which her update takes her type and the LockOnCursorAsEnemy tag), named
// against the live player bodies. One function for the sender (coop_fairy.cpp) and the override (coop_objects.cpp).
struct NaviLock {
    bool manager = false;           // the Navi manager and its target id were read
    std::uint32_t navi_id = kNoLock;  // her target's actor id (kNoLock: none or unread)
    std::uint8_t player = 0;        // the player whose body it is (0: none, or not a player's body)
};
template <class Read>
NaviLock NaviTarget(Read&& read, std::uint64_t main_base, const std::vector<Body>& bodies) {
    NaviLock t;
    const std::uint64_t manager = CoopNaviOverride::ManagerAt(read, main_base);
    std::uint32_t id = kNoLock;
    if (manager == 0 || !read(manager + CoopNaviOverride::addr::kTargetId, &id, sizeof id)) return t;
    t.manager = true;
    t.navi_id = id;
    t.player = PlayerOfLock(id, bodies);
    return t;
}
// fix-owner5b-u6 (owner5b symptom 4, "P2 has no fairy"): the manager picks a near player's body as her target by
// itself, with no ZL held (owner5b logs: "navi state: ours type 3 lock 0 target P1", P2 74 times against 11 with
// lock 1). Counting that pick as a lock put the Enemy override on (coop_navi_override.h) and sent a NAVI_STATE target,
// so each player's Navi sat over the OTHER player's head whenever they stood near, on every screen: no fairy by her
// own Link. A player is our Navi's target only while ZL holds a lock: her own LockingOn reads 1 (the live-lock rule of
// CoopFormAnchor::LiveLock) OR our own ZL is held this frame. fix-owner5b-u6-4 (review-owner5b-u6 CHANGES 1): LockingOn 1
// on a player body was only ever seen with the Enemy override already on (a _Pvp copy is type None, and LockOn_St/Ed
// have no None child), so the ZL press itself must turn the override on; the game then sets LockingOn as before
// (rows 481/494 hover + ring, the forms' live lock of fix-493). Without ZL her own pick stays held back.
// Unread LockingOn (no Navi, a load) or 0, and no ZL: no player.
inline constexpr std::uint64_t kPadZl = 1ull << 8;  // the game's lock-on button (CoopEnemyFormsGame::pad::zl)
enum class HeldBy : std::uint8_t { none, locking_on, zl };
inline HeldBy HeldSource(std::optional<std::int32_t> locking_on, bool zl_held) {
    if (locking_on && *locking_on != 0) return HeldBy::locking_on;
    return zl_held ? HeldBy::zl : HeldBy::none;
}
inline std::uint8_t HeldPlayer(const NaviLock& t, std::optional<std::int32_t> locking_on, bool zl_held) {
    return HeldSource(locking_on, zl_held) != HeldBy::none ? t.player : 0;
}
// fix-form-player-lockon-0144: in a form Navi's own pick stays none through a whole ZL hold (rca-form-player-lockon-0144:
// 14 of 14 holds 'navi none', the list 1/1 at the press), so HeldPlayer never named the player beside the form and the
// Enemy override never went on. The form's hold player (CoopFormAnchor::HoldPlayer: another player's body valid in our
// hidden Link's lock-on list while the Anchor's ZL hold is on; 0 with no form, the hold off, no session) is held as by
// ZL when her own pick names no player or that same player. Her pick of ANOTHER player keeps today's rule (HeldPlayer).
// A live lock on a non-player (LockingOn on, her pick an enemy): none. hold_player 0 (as Link, solo, no hold): exactly
// HeldPlayer.
inline std::uint8_t HeldPlayerOrHold(const NaviLock& t, std::optional<std::int32_t> locking_on, bool zl_held,
                                     std::uint8_t hold_player) {
    const std::uint8_t held = HeldPlayer(t, locking_on, zl_held);
    if (held != 0 || hold_player == 0) return held;
    // A live game lock (LockingOn) on an actor that is no player's body (an enemy): the game took that one; never the
    // hold (else the Enemy override and the NAVI_STATE target name the player beside the enemy we fight).
    if (t.player == 0 && t.navi_id != kNoLock && locking_on && *locking_on != 0) return 0;
    return t.player == 0 || t.player == hold_player ? hold_player : 0;
}
template <class Read>
std::uint8_t NaviTargetPlayer(Read&& read, std::uint64_t main_base, const std::vector<Body>& bodies) {
    return NaviTarget(read, main_base, bodies).player;
}
// The once-per-change log line (NB2a check: prints both ids). Nothing while there are no player bodies (solo, PvP
// off) or the manager is unread; a line when her target id, its player or the cursor link id changes.
class TargetLog {
public:
    std::optional<std::string> Line(const NaviLock& t, std::size_t bodies, std::uint32_t cursor_id) {
        if (bodies == 0 || !t.manager) {
            said_ = false;
            return std::nullopt;
        }
        if (said_ && t.navi_id == navi_id_ && t.player == player_ && cursor_id == cursor_id_) return std::nullopt;
        said_ = true;
        navi_id_ = t.navi_id;
        player_ = t.player;
        cursor_id_ = cursor_id;
        const auto hex = [](std::uint32_t v) {
            if (v == kNoLock) return std::string("none");
            static constexpr char kHex[] = "0123456789abcdef";
            std::string s = "0x";
            bool lead = true;
            for (int sh = 28; sh >= 0; sh -= 4) {
                const unsigned d = (v >> sh) & 15u;
                if (lead && d == 0 && sh != 0) continue;
                lead = false;
                s += kHex[d];
            }
            return s;
        };
        return "coop: navi target: Navi's target id " + hex(t.navi_id) + " = " +
               (t.player != 0 ? "P" + std::to_string(t.player) + "'s body"
                              : "no player body (" + std::to_string(bodies) + " bodies)") +
               "; cursor link id " + hex(cursor_id);
    }

private:
    bool said_ = false;
    std::uint32_t navi_id_ = kNoLock;
    std::uint8_t player_ = 0;
    std::uint32_t cursor_id_ = kNoLock;
};
// Our state with her target: `target` the locked player (0 none), `navi` her place, `body` that player's body as SHOWN
// here (CoopPuppet::ShownBodyPlace: the body every screen anchors to, never a parked one 500 m away). Anything missing,
// not finite or farther than kMaxNaviOffset on an axis: no target (the others place her by NAVI_SAMPLE, the 0.13.0 way).
inline State WithTarget(State s, std::uint8_t target, const std::optional<std::array<float, 3>>& navi,
                        const std::optional<std::array<float, 3>>& body) {
    s.target = 0;
    s.rel = {};
    if (target == 0 || target > coop::protocol::kMaxPlayers || !navi || !body) return s;
    std::array<float, 3> rel{};
    for (int i = 0; i < 3; ++i) {
        rel[i] = (*navi)[i] - (*body)[i];
        if (!std::isfinite(rel[i]) || std::fabs(rel[i]) > coop::protocol::kMaxNaviOffset) return s;
    }
    s.target = target;
    s.rel = rel;
    return s;
}
// design-row481 P2-1 (owner 12-04: his OWN Navi sits beside a player he Z-targets; cause not proven): once every
// kEveryMs while our Navi's manager has a target (a player body or an enemy), one line: her place minus the manager's
// target place (the game's own hover point) and, on a player, minus that player's body as shown here. It says whether
// she is sideways of the game's hover point, and whether enemies differ. Nothing read (no Navi, no manager place):
// nothing said. Plain logic; the reads are in coop_fairy.cpp ShareNaviState.
class OwnLog {
public:
    static constexpr std::uint64_t kEveryMs = 1000;
    using V3 = std::array<float, 3>;
    std::optional<std::string> Line(std::uint64_t now_ms, const NaviLock& t, const std::optional<V3>& navi,
                                    const std::optional<V3>& target_place, const std::optional<V3>& body) {
        if (!t.manager || t.navi_id == kNoLock || !navi || !target_place || !Finite(*navi) || !Finite(*target_place)) {
            return std::nullopt;
        }
        if (said_ && now_ms >= last_ms_ && now_ms - last_ms_ < kEveryMs) return std::nullopt;
        said_ = true;
        last_ms_ = now_ms;
        std::string line = "coop: navi own: on " +
                           (t.player != 0 ? "P" + std::to_string(t.player) : std::string("an enemy/object")) +
                           " (id " + std::to_string(t.navi_id) + "): off target " + Off(*navi, *target_place);
        if (t.player != 0) {
            line += body && Finite(*body) ? ", off body " + Off(*navi, *body) : std::string(", off body (no shown body)");
        }
        return line;
    }

private:
    static bool Finite(const V3& v) {
        return std::isfinite(v[0]) && std::isfinite(v[1]) && std::isfinite(v[2]);
    }
    static std::string Off(const V3& a, const V3& b) {
        char buf[96];
        const float x = a[0] - b[0], y = a[1] - b[1], z = a[2] - b[2];
        std::snprintf(buf, sizeof buf, "(%.2f %.2f %.2f; %.2f m aside)", x, y, z, std::sqrt(x * x + z * z));
        return buf;
    }
    bool said_ = false;
    std::uint64_t last_ms_ = 0;
};

// Theirs: where player `sender`'s fairy goes while their Navi is on a player: that player's body as shown on THIS
// screen plus `rel`. The target is us (`self`): our own Link's place (`self_place`); anyone else: `shown(target)`.
// Nothing (no target, a target naming the sender, no place for that body here: not in our scene, hidden, gone): the
// fairy keeps her NAVI_SAMPLE place. A stale state reaches here as no target (States::Fresh).
using ShownPlace = std::function<std::optional<std::array<float, 3>>(std::uint8_t player)>;
inline std::optional<std::array<float, 3>> Place(const State& s, std::uint8_t sender, std::uint8_t self,
                                                 const std::optional<std::array<float, 3>>& self_place,
                                                 const ShownPlace& shown) {
    if (s.target == 0 || s.target == sender || s.target > coop::protocol::kMaxPlayers) return std::nullopt;
    std::optional<std::array<float, 3>> body;
    if (self != 0 && s.target == self) {
        body = self_place;
    } else if (shown) {
        body = shown(s.target);
    }
    if (!body) return std::nullopt;
    std::array<float, 3> out{};
    for (int i = 0; i < 3; ++i) {
        if (!std::isfinite(s.rel[i]) || !std::isfinite((*body)[i])) return std::nullopt;
        out[i] = (*body)[i] + s.rel[i];
    }
    return out;
}

// Ours: when to send NAVI_STATE. A change at once; otherwise every kEveryMs (so a player who joins, or a lost
// message, catches up), and every kTargetEveryMs while she is on a player (phase 2: her place moves with them). Her
// place alone (`rel`) is no change: it moves every frame while she flies, so it goes at the kTargetEveryMs pace
// (<= 30 a second), never at the frame rate.
class Sender {
public:
    static constexpr std::uint64_t kEveryMs = 500;
    static constexpr std::uint64_t kTargetEveryMs = 33;

    static bool SameLook(const State& a, const State& b) {
        return a.type == b.type && a.flags == b.flags && a.target == b.target;
    }
    std::optional<coop::protocol::NaviState> Tick(const State& now, std::uint64_t now_ms) {
        const std::uint64_t every = now.target != 0 ? kTargetEveryMs : kEveryMs;
        if (sent_ && SameLook(now, last_) && now_ms - std::min(now_ms, last_ms_) < every) {
            return std::nullopt;
        }
        sent_ = true;
        last_ = now;
        last_ms_ = now_ms;
        coop::protocol::NaviState m;
        m.type = now.type;
        m.flags = now.flags;
        m.target = now.target;
        m.rel = now.target != 0 ? now.rel : std::array<float, 3>{};
        return m;
    }
    void Reset() { *this = Sender{}; }
    bool Changed(const State& now) const { return !sent_ || !SameLook(now, last_); }

private:
    bool sent_ = false;
    State last_{};
    std::uint64_t last_ms_ = 0;
};

// Theirs: each player's last NAVI_STATE. Receive and Forget on the network thread, Fresh and TypeOf on others.
class States {
public:
    // As NaviSamples::kStaleMs (coop_fairy.h): older than this, the player's Navi shows no target.
    static constexpr std::uint64_t kStaleMs = 600;

    // True when the player's state differs from the one kept (the log line).
    bool Receive(const coop::protocol::NaviState& m, std::uint64_t now_ms) {
        if (m.player_number == 0 || m.player_number > coop::protocol::kMaxPlayers) return false;
        State s{m.type, m.flags, m.target, m.rel};
        std::lock_guard lock(mutex_);
        Kept& k = kept_[m.player_number];
        const bool changed = !k.heard || !(k.state == s) || now_ms - std::min(now_ms, k.ms) >= kStaleMs;
        k = Kept{s, now_ms, true};
        return changed;
    }
    void Forget(std::uint8_t number) {
        std::lock_guard lock(mutex_);
        kept_.erase(number);
    }
    // Every player heard from (since they joined): their state, or no target once it is stale. A player never
    // heard from (an older build or server) is not listed: their fairy keeps what the game gives it.
    std::map<std::uint8_t, State> Fresh(std::uint64_t now_ms) const {
        std::map<std::uint8_t, State> out;
        std::lock_guard lock(mutex_);
        for (const auto& [number, k] : kept_) {
            out[number] = now_ms - std::min(now_ms, k.ms) < kStaleMs ? k.state : State{};
        }
        return out;
    }
    std::uint8_t TypeOf(std::uint8_t number, std::uint64_t now_ms) const {
        std::lock_guard lock(mutex_);
        const auto it = kept_.find(number);
        if (it == kept_.end() || now_ms - std::min(now_ms, it->second.ms) >= kStaleMs) return 0;
        return it->second.state.type;
    }

private:
    struct Kept {
        State state{};
        std::uint64_t ms = 0;
        bool heard = false;
    };
    mutable std::mutex mutex_;
    std::map<std::uint8_t, Kept> kept_;  // guarded
};

// The game's property handle, as LookupProperty writes it (4 bytes).
struct Handle {
    std::int16_t index = -1;
    std::uint16_t flags = 0;  // bit 0 the ELink user uses it, bit 1 the SLink user
    bool Usable() const { return index >= 0 && (flags & 3u) != 0; }
};
static_assert(sizeof(Handle) == 4);

// The fairies' side: which game calls to make (the fairy caller, the calc thread, one call at a time). For each
// live fairy whose player has a state: its handles looked up once (per fairy actor), then each property set when
// the value it should show differs from the one set last. At most kCallsPerFairy calls a frame per fairy; a new
// fairy actor (a remake, a load) starts over, so the state is set again on the fairy made later.
class Applier {
public:
    static constexpr int kCallsPerFairy = 2;

    struct Fairy {
        std::uint8_t number = 0;
        std::uint64_t actor = 0;
    };
    enum class Kind { lookup, set };
    struct Step {
        Kind kind = Kind::lookup;
        std::uint8_t number = 0;
        std::uint64_t actor = 0;
        Prop prop = kType;
        std::int32_t value = 0;  // set
        Handle handle{};         // set
    };

    // The start of a frame: the live fairies and each player's wanted state (States::Fresh).
    void Frame(const std::vector<Fairy>& live, const std::map<std::uint8_t, State>& want) {
        std::map<std::uint8_t, Per> kept;
        for (const Fairy& f : live) {
            if (f.number == 0 || f.actor == 0) continue;
            auto it = per_.find(f.number);
            Per p;
            if (it != per_.end() && it->second.actor == f.actor) {
                p = it->second;
            } else {
                p.actor = f.actor;
            }
            p.calls = 0;
            kept[f.number] = p;
        }
        per_ = std::move(kept);
        want_ = want;
    }
    std::optional<Step> Next() const {
        for (const auto& [number, p] : per_) {
            const auto w = want_.find(number);
            if (w == want_.end() || p.calls >= kCallsPerFairy) continue;
            for (std::size_t i = 0; i < kProps; ++i) {  // every handle first, then the sets
                if (!p.handle[i]) return Step{Kind::lookup, number, p.actor, static_cast<Prop>(i), 0, {}};
            }
            for (std::size_t i = 0; i < kProps; ++i) {
                const Prop prop = static_cast<Prop>(i);
                if (!p.handle[i]->Usable()) continue;
                const std::int32_t v = ValueOf(w->second, prop);
                if (p.set[i] != v) return Step{Kind::set, number, p.actor, prop, v, *p.handle[i]};
            }
        }
        return std::nullopt;
    }
    // The call of `step` was made (`handle`: what the lookup wrote; an unusable one is never asked again for that
    // actor). A step whose fairy went in between is dropped.
    void Looked(const Step& step, Handle handle) {
        if (Per* p = Of(step)) {
            p->handle[step.prop] = handle;
            ++p->calls;
        }
    }
    void Set(const Step& step) {
        if (Per* p = Of(step)) {
            p->set[step.prop] = step.value;
            ++p->calls;
        }
    }
    // The call could not be made (no guest block, the cave refused): this fairy waits for the next frame.
    void Failed(const Step& step) {
        if (Per* p = Of(step)) p->calls = kCallsPerFairy;
    }
    void Reset() { per_.clear(); want_.clear(); }

private:
    struct Per {
        std::uint64_t actor = 0;
        std::array<std::optional<Handle>, kProps> handle{};
        std::array<std::optional<std::int32_t>, kProps> set{};
        int calls = 0;
    };
    Per* Of(const Step& step) {
        const auto it = per_.find(step.number);
        return it != per_.end() && it->second.actor == step.actor ? &it->second : nullptr;
    }
    std::map<std::uint8_t, Per> per_;
    std::map<std::uint8_t, State> want_;
};

// NaviGlowFrame's rule for a fairy (coop_hookshot.cpp): while her player's Navi is on a target (type not None),
// her player's Customize glow steps aside, so the game's own target colour shows untinted (listed as neutral);
// with no target, the glow as before.
inline std::optional<std::uint32_t> FairyGlow(std::optional<std::uint32_t> glow, std::uint8_t type) {
    return type != coop::protocol::kNaviAttentionNone ? std::nullopt : glow;
}
// The same rule for our OWN Navi, but only while we are in a session (OWNER 06:59, question 7): `type` is her
// attention type as we read it for NAVI_STATE. Solo (no session) her Customize glow is kept, as in 0.13.0.
inline std::optional<std::uint32_t> OwnGlow(std::optional<std::uint32_t> glow, bool in_session, std::uint8_t type) {
    return in_session ? FairyGlow(glow, type) : glow;
}

}  // namespace CoopNaviState
