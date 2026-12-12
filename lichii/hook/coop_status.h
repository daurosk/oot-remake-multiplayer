// design-enemy-status-looks (reports/design-enemy-status-looks.md rev3), phase P0 "the probe": the game's own bad
// condition (frozen, burning, shocked ...) of a body, read from its Condition component, and the log lines that answer
// the design's open points U2-U6 and U9 from the owner's next hand-test log. Read only: nothing is written into the game.
// No game code here (tested alone: tests/lichii/status_test.cpp).
//
// Where (design 2.3, read from the game's code): Condition component = [[actor + 0x270] + 0x1b0] (getter main+0xb34a80).
// Its words: +0x154 the active mask (bit `type`: the body is in condition `type` now, main+0x2de5490), +0x158 the start
// request, +0x15c the heal request, +0x170 + 8 * type the timer (f32 total, f32 second word), +0x4a8 the ConditionParam
// pointer (byte +8: enable bits). Types are 0..16.
#pragma once

#include <array>
#include <cstdint>
#include <cstdio>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <tuple>
#include <vector>

#include "coop_colors.h"  // ModelOf
#include "coop_puppet.h"  // CoopPuppet::Guest

namespace CoopStatus {

inline constexpr std::uint64_t kActorComponents = 0x270;
inline constexpr std::uint64_t kConditionEntry = 0x1b0;
inline constexpr std::uint64_t kActive = 0x154;
inline constexpr std::uint64_t kStartRequest = 0x158;  // P1 (P0b moved there: no wire in P0)
inline constexpr std::uint64_t kHealRequest = 0x15c;   // P1
inline constexpr std::uint64_t kTimers = 0x170;        // + 8 * type: f32 total, f32 second word
inline constexpr std::uint64_t kParam = 0x4a8;         // ConditionParam; its byte + 8 holds the enable bits
inline constexpr std::uint64_t kParamEnable = 8;
inline constexpr std::uint64_t kModelDirty = 0x120;    // the model's dirty word (design P0a `dirty=`)
inline constexpr int kTypes = 17;                      // every accessor bounds the type with cmp #0x11

// Our kinds (the wire's numbers from P1 on, design section 4); the game's BadConditionType maps to them in kTable only.
enum class Kind : std::uint8_t { none = 0, frozen = 1, burning = 2, shocked = 3, light_shock = 4, sleep_paralysis = 5 };

struct TypeKind {
    int type;   // the game's BadConditionType
    Kind kind;  // ours
};
// Only Frozen = 1 is proven (design 2.3: main+0x2ddc1dc tests bit 1 of +0x154 to stop the body; the Player skips its
// type-1 heal in InterruptFrozen). The others come from the owner's next log (U5: the `type=` field), then one line each.
inline constexpr std::array<TypeKind, 1> kTable{TypeKind{1, Kind::frozen}};

constexpr Kind KindOf(int type) {
    for (const TypeKind& t : kTable) {
        if (t.type == type) return t.kind;
    }
    return Kind::none;
}
constexpr std::optional<int> TypeOf(Kind kind) {
    for (const TypeKind& t : kTable) {
        if (t.kind == kind) return t.type;
    }
    return std::nullopt;
}
// The log word of a game type: "freeze", "burn", "shock" ... for a known one, "type N" for the rest.
inline std::string Word(int type) {
    switch (KindOf(type)) {
    case Kind::frozen: return "freeze";
    case Kind::burning: return "burn";
    case Kind::shocked: return "shock";
    case Kind::light_shock: return "light_shock";
    case Kind::sleep_paralysis: return "sleep";
    case Kind::none: break;
    }
    return "type " + std::to_string(type);
}

// The body's Condition component, nullopt when it has none (or it is unreadable).
inline std::optional<std::uint64_t> ComponentOf(CoopPuppet::Guest& guest, std::uint64_t actor) {
    std::uint64_t table = 0;
    std::uint64_t component = 0;
    if (actor == 0 || !guest.Read(actor + kActorComponents, &table, sizeof table) || table == 0) return std::nullopt;
    if (!guest.Read(table + kConditionEntry, &component, sizeof component) || component == 0) return std::nullopt;
    return component;
}

struct Condition {
    std::uint64_t component = 0;
    std::uint32_t active = 0;  // +0x154
};
// Two pointer reads and one word: the cost per shared body per walk.
inline std::optional<Condition> Read(CoopPuppet::Guest& guest, std::uint64_t actor) {
    const auto component = ComponentOf(guest, actor);
    if (!component) return std::nullopt;
    Condition c{*component, 0};
    if (!guest.Read(*component + kActive, &c.active, sizeof c.active)) return std::nullopt;
    return c;
}
struct Timer {
    float total = 0.0f;
    float second = 0.0f;  // which way it counts: the owner's log says (design 5.2)
};
inline std::optional<Timer> TimerOf(CoopPuppet::Guest& guest, std::uint64_t component, int type) {
    if (type < 0 || type >= kTypes) return std::nullopt;
    Timer t;
    if (!guest.Read(component + kTimers + 8 * static_cast<std::uint64_t>(type), &t, sizeof t)) return std::nullopt;
    return t;
}
// The ConditionParam's enable byte (bits 0 / 1 / 2: types 0 / 5 / 12, design 2.3), nullopt unreadable.
inline std::optional<std::uint8_t> EnableOf(CoopPuppet::Guest& guest, std::uint64_t component) {
    std::uint64_t param = 0;
    std::uint8_t bits = 0;
    if (!guest.Read(component + kParam, &param, sizeof param) || param == 0) return std::nullopt;
    if (!guest.Read(param + kParamEnable, &bits, sizeof bits)) return std::nullopt;
    return bits;
}

// P0a: one line when a body's condition changes (each type that went on or off), and while one is on a `tick` line
// per life drop (at most kMaxTicks a look). At most kMaxLines lines a session. Only bodies with a condition on are
// kept, so the walk's cost with none on is Read alone.
class Probe {
public:
    static constexpr std::size_t kMaxLines = 96;
    static constexpr int kMaxTicks = 8;
    struct BodyFacts {
        std::string_view name;   // the game's actor name
        const char* side = "?";  // "owner" (ours), "copy" (another player's), "none" (no owner)
        std::string_view slot0;  // its AS slot 0's command now ("" none)
        std::optional<std::int32_t> life;
        std::optional<std::uint64_t> hit;  // its Life step's last taken record print
        bool form = false;  // our form's actor (the line says " form" after side)
    };
    std::vector<std::string> Note(CoopPuppet::Guest& guest, std::uint64_t actor, const BodyFacts& f) {
        std::vector<std::string> lines;
        const auto c = Read(guest, actor);
        if (!c) return lines;  // no component (or unreadable): nothing changes
        auto it = on_.find(actor);
        if (it != on_.end() && it->second.name != f.name) {  // another actor at that address now
            on_.erase(it);
            it = on_.end();
        }
        const std::uint32_t before = it != on_.end() ? it->second.active : 0;
        if (c->active == before) {
            if (it == on_.end()) return lines;  // none on, none before: the usual case
            Watch& b = it->second;
            if (f.life && b.life && *f.life < *b.life && b.ticks < kMaxTicks && lines_ < kMaxLines) {
                ++b.ticks;
                ++lines_;
                lines.push_back("look: tick actor=" + std::string(f.name) + " life=" + std::to_string(*b.life) + "->" +
                                std::to_string(*f.life) + " hit=" + Hex(f.hit));
            }
            if (f.life) b.life = f.life;
            return lines;
        }
        const std::uint32_t changed = before ^ c->active;
        std::string dirty = "?";
        if (const std::uint64_t model = CoopColors::ModelOf(guest, actor); model != 0) {
            std::uint32_t word = 0;
            if (guest.Read(model + kModelDirty, &word, sizeof word)) dirty = Hex(std::optional<std::uint64_t>(word));
        }
        const auto enable = EnableOf(guest, c->component);
        for (int type = 0; type < 32 && lines_ < kMaxLines; ++type) {
            if ((changed >> type & 1u) == 0) continue;
            const bool on = (c->active >> type & 1u) != 0;
            std::string left = "?";
            if (const auto t = TimerOf(guest, c->component, type)) left = Float(t->total) + "/" + Float(t->second);
            ++lines_;
            lines.push_back("look: " + Word(type) + " actor=" + std::string(f.name) + " side=" + f.side +
                            (f.form ? " form" : "") + (on ? " on" : " off") + " type=" + std::to_string(type) + " left=" + left + " enable=" +
                            (enable ? Hex(std::optional<std::uint64_t>(*enable)) : std::string("?")) +
                            " mask=" + Hex(std::optional<std::uint64_t>(c->active)) + " slot0='" + std::string(f.slot0) +
                            "' dirty=" + dirty + " life=" + (f.life ? std::to_string(*f.life) : std::string("?")) +
                            " hit=" + Hex(f.hit));
        }
        if (c->active == 0) {
            if (it != on_.end()) on_.erase(it);
        } else {
            Watch& b = on_[actor];
            if (b.name != f.name) b.name = std::string(f.name);
            if (before == 0) b.ticks = 0;
            b.active = c->active;
            if (f.life) b.life = f.life;
        }
        return lines;
    }
    // A scene change: every body is forgotten (a reused address starts clean; the session's line count stays).
    void Forget() { on_.clear(); }
    std::size_t Lines() const { return lines_; }
    std::size_t Watched() const { return on_.size(); }

private:
    struct Watch {
        std::string name;
        std::uint32_t active = 0;
        std::optional<std::int32_t> life;
        int ticks = 0;
    };
    static std::string Hex(std::optional<std::uint64_t> v) {
        if (!v) return "?";
        char b[24];
        std::snprintf(b, sizeof b, "%#llx", static_cast<unsigned long long>(*v));
        return b;
    }
    static std::string Float(float v) {
        char b[32];
        std::snprintf(b, sizeof b, "%g", static_cast<double>(v));
        return b;
    }
    std::map<std::uint64_t, Watch> on_;
    std::size_t lines_ = 0;
};

// P0c (U4): whether each kind of body shown for another player has a Condition component that a start could reach:
// `look: bodies: P<n> <twin|donor|puppet|foe> cond=<yes|no>`. Twin and donor swap on every swing and roll, so each
// (player, kind, answer) is said once a session, at most kMaxLines lines.
enum class Body : std::uint8_t { none = 0, twin, donor, puppet, foe };
inline const char* BodyWord(Body b) {
    switch (b) {
    case Body::twin: return "twin";
    case Body::donor: return "donor";
    case Body::puppet: return "puppet";
    case Body::foe: return "foe";
    case Body::none: break;
    }
    return "none";
}
class Bodies {
public:
    static constexpr std::size_t kMaxLines = 32;
    // Each frame, for player `player`'s shown body `actor` of kind `kind` (0 / none: nothing shown). Reads only when
    // the body or its kind changed.
    std::optional<std::string> Note(CoopPuppet::Guest& guest, std::uint8_t player, std::uint64_t actor, Body kind) {
        auto& last = last_[player];
        if (last.first == actor && last.second == kind) return std::nullopt;
        last = {actor, kind};
        if (actor == 0 || kind == Body::none || said_.size() >= kMaxLines) return std::nullopt;
        const bool cond = ComponentOf(guest, actor).has_value();
        if (!said_.emplace(player, kind, cond).second) return std::nullopt;
        return "look: bodies: P" + std::to_string(player) + " " + BodyWord(kind) + " cond=" + (cond ? "yes" : "no");
    }

private:
    std::map<std::uint8_t, std::pair<std::uint64_t, Body>> last_;
    std::set<std::tuple<std::uint8_t, Body, bool>> said_;
};

}  // namespace CoopStatus
