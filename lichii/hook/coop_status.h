// design-enemy-status-looks (reports/design-enemy-status-looks.md rev3), phase P0 "the probe": the game's own bad
// condition (frozen, burning, shocked ...) of a body, read from its Condition component, and the log lines that answer
// the design's open points U2-U6 and U9 from the owner's next hand-test log. Read only: nothing is written into the game.
// No game code here (tested alone: tests/lichii/status_test.cpp).
//
// Where (design 2.3, read from the game's code): Condition component = [[actor + 0x270] + 0x1b0] (getter main+0xb34a80).
// Its words: +0x154 the active mask (bit `type`: the body is in condition `type` now, main+0x2de5490), +0x158 the start
// request, +0x15c the heal request, +0x170 + 8 * type the timer (f32 total, f32 second word). Types are 0..16.
// design-rogue-conditions-0144 fact 4: +0x4a8 is NOT the ConditionParam (it is a small per-actor block whose bits the
// start's checks read, null on every enemy logged); the ConditionParam is [[component + 0x20] + 0x150] (Takes below).
#pragma once

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdlib>
#include <cstring>
#include <chrono>
#include <mutex>
#include <cmath>
#include <functional>
#include <cstdint>
#include <cstdio>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <tuple>
#include <vector>

#include "coop/protocol/messages.hpp"  // StatusLook (P1)
#include "coop_cond_proofs.h"           // design-rogue-item-upgrades-0144 P3: Burning by its proof
#include "coop_colors.h"  // ModelOf
#include "coop_fresh.h"
#include "coop_puppet.h"  // CoopPuppet::Guest

namespace CoopStatus {

inline constexpr std::uint64_t kActorComponents = 0x270;
inline constexpr std::uint64_t kConditionEntry = 0x1b0;
inline constexpr std::uint64_t kActive = 0x154;
inline constexpr std::uint64_t kStartRequest = 0x158;  // P1 (P0b moved there: no wire in P0)
inline constexpr std::uint64_t kHealRequest = 0x15c;   // P1
inline constexpr std::uint64_t kTimers = 0x170;        // + 8 * type: f32 total, f32 second word
inline constexpr std::uint64_t kParam = 0x4a8;         // a small per-actor block (NOT the ConditionParam: see above);
inline constexpr std::uint64_t kParamEnable = 8;       // its byte + 8, logged as enable= (meaning not read)
// design-rogue-conditions-0144 fact 3: words the start's checks read, logged by the rogue probe line (read only).
inline constexpr std::uint64_t kBusyWord = 0x28;       // bit 0: suspended, bit 2: time stopped
inline constexpr std::uint64_t kSwitchedOff = 0x160;   // bit `type`: switched off by its AI
inline constexpr std::uint64_t kWhyWord = 0x420;       // the start's last answer (1: a check refused, 4: a delay runs)
inline constexpr std::uint64_t kModelDirty = 0x120;    // the model's dirty word (design P0a `dirty=`)
inline constexpr int kTypes = 17;                      // every accessor bounds the type with cmp #0x11

// Our kinds (the wire's numbers from P1 on, design section 4); the game's BadConditionType maps to them in kTable only.
enum class Kind : std::uint8_t { none = 0, frozen = 1, burning = 2, shocked = 3, light_shock = 4, sleep_paralysis = 5 };

struct TypeKind {
    int type;   // the game's BadConditionType
    Kind kind;  // ours
};
// Frozen = 1 is proven (design 2.3: main+0x2ddc1dc tests bit 1 of +0x154 to stop the body; the Player skips its
// type-1 heal in InterruptFrozen; the P0 lines of fish/bubba000 12-15: Player_Child type=1 left=65/65, the Player's
// ConditionParam Frozen 65). SleepParalysis = 3 is P1's guess (those logs: Player_Adult type=3 left=210/..., the
// Player's SleepParalysis 210 frames; GUESS line "status guess: type 3 = sleep paralysis"). Burn and ElectricShock
// have no line yet (no 65 / 60-frame look but type 1's): one line each here when the owner's log shows them (U5).
// Types 6, 7, 9, 10, 11, 15, 16 seen in those logs are stuns and short world states (Floormaster Stun_Start 240,
// Torch Slug HammerStun_St 300, Stalfos 240; a 1-frame Player word): the stun look is StunLooks' (row 344), not ours.
// design-rogue-item-upgrades-0144 P3: Burning 0 is mapped once its in-game proof passed (coop_cond_proofs.h PROOF
// COND0, the same switch that turns its item rows on; PASS 12-20, ingame-proofs-0144-44); before that its entry mapped
// to none (not sent). Its
// copies' looks then run as frozen's: the owner's left + kGuardMs, ended with the owner's off or kSilentMs after it went
// silent (StatusLooks). design-rogue-conditions-0144: ElectricShock 2 has no entry (no enemy takes it; only Link has its
// look) and the stun 6 none either (its look on copies is StunLooks', row 344).
inline constexpr std::array<TypeKind, 3> kTable{
    TypeKind{CoopCondProofs::kBurning, Kind::burning},   // (mapped only while BurnSynced())
    TypeKind{1, Kind::frozen},
    TypeKind{3, Kind::sleep_paralysis}};

// Burning's entry counts once PROOF COND0 passed (kBurningLive), or, before that, in a proof run with
// LICHII_COOP_ROGUE_DEV=1 (in both games) so the tester can judge its look on the copies (dispatch-0144-3, 12-17 11:21).
// TestBurnSync: unit tests only.
inline std::atomic<bool>& TestBurnSync() {
    static std::atomic<bool> on{false};
    return on;
}
inline bool BurnSynced() {
    if (CoopCondProofs::kBurningLive) return true;
    static const bool dev = [] {
        const char* v = std::getenv("LICHII_COOP_ROGUE_DEV");
        return v != nullptr && std::strcmp(v, "1") == 0;
    }();
    return dev || TestBurnSync().load(std::memory_order_relaxed);
}
inline bool Mapped(const TypeKind& t) { return t.kind != Kind::burning || BurnSynced(); }

inline Kind KindOf(int type) {
    for (const TypeKind& t : kTable) {
        if (t.type == type) return Mapped(t) ? t.kind : Kind::none;
    }
    return Kind::none;
}
inline std::optional<int> TypeOf(Kind kind) {
    for (const TypeKind& t : kTable) {
        if (t.kind == kind && kind != Kind::none && Mapped(t)) return t.type;   // (an unmapped entry: no type)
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

// The ONE writer of a body's start / heal request words ('word': kStartRequest or kHealRequest): bit 'type' set by the
// guest's fetch-or (the AI node's own call sets the same bit, design-enemy-status-looks 2.3). StatusLooks starts and ends
// its copies' looks with it; the item upgrades' COND rows start a condition on a struck enemy with it
// (design-rogue-item-upgrades-0144). False: a type out of 0..16, no Condition component, or the write failed.
inline bool RequestBit(CoopPuppet::Guest& guest, std::uint64_t actor, std::uint64_t word, int type) {
    if (type < 0 || type >= kTypes) return false;
    const auto component = ComponentOf(guest, actor);
    return component && guest.Fetch32(*component + word, 1u << type, 0, nullptr);
}

// design-rogue-conditions-0144 fact 4: whether the body's OWN ConditionParam takes condition 'type' (0 Burning,
// 1 Frozen, 2 ElectricShock, 6 stun), read live as the game's start check reads it (so a mod's changed settings count):
// p = [[component + 0x20] + 0x150]; while its flag byte is 0, go to its parent (a link only when [p + 0x10] and
// [p + 0x18] are set and u32 [[p + 0x18] + 0xc] == u32 [p + 0x20]; next = [[p + 0x18]]; at most kMaxParents); the
// value byte of the param reached (the root's own is the class default: Burn on, the rest off). nullopt: another type,
// no component, or a read failed (do not ask). Read only: an enemy's settings are shared by its kind, never written.
struct TakeBytes {
    int type;
    std::uint16_t flag;   // non-zero: this param sets the value itself
    std::uint16_t value;  // the setting
};
inline constexpr std::array<TakeBytes, 4> kTakeBytes{
    TakeBytes{0, 0x167, 0x151}, TakeBytes{1, 0x16a, 0x153}, TakeBytes{2, 0x16d, 0x152}, TakeBytes{6, 0x176, 0x158}};
inline constexpr std::uint64_t kParamOwner = 0x20;    // component + 0x20: the owner whose + 0x150 is the param
inline constexpr std::uint64_t kParamOfOwner = 0x150;
inline constexpr std::uint64_t kParentA = 0x10, kParentB = 0x18, kParentKey = 0xc, kOwnKey = 0x20;
inline constexpr int kMaxParents = 8;
inline std::optional<bool> TakesAt(CoopPuppet::Guest& guest, std::uint64_t component, int type) {
    const TakeBytes* bytes = nullptr;
    for (const TakeBytes& b : kTakeBytes) {
        if (b.type == type) bytes = &b;
    }
    std::uint64_t owner = 0, p = 0;
    if (bytes == nullptr || !guest.Read(component + kParamOwner, &owner, sizeof owner) || owner == 0 ||
        !guest.Read(owner + kParamOfOwner, &p, sizeof p) || p == 0) {
        return std::nullopt;
    }
    for (int parents = 0;; ++parents) {
        std::uint8_t flag = 0, value = 0;
        if (!guest.Read(p + bytes->flag, &flag, sizeof flag) || !guest.Read(p + bytes->value, &value, sizeof value)) {
            return std::nullopt;
        }
        if (flag != 0) return value != 0;
        std::uint64_t a = 0, b = 0;
        if (!guest.Read(p + kParentA, &a, sizeof a) || !guest.Read(p + kParentB, &b, sizeof b)) return std::nullopt;
        if (a == 0 || b == 0) return value != 0;   // the root: its own (default) value
        std::uint32_t key = 0, own = 0;
        if (!guest.Read(b + kParentKey, &key, sizeof key) || !guest.Read(p + kOwnKey, &own, sizeof own)) {
            return std::nullopt;   // (an unreadable link: do not ask)
        }
        if (key != own) return value != 0;   // the root: its own (default) value
        std::uint64_t next = 0;
        if (parents >= kMaxParents || !guest.Read(b, &next, sizeof next) || next == 0) return std::nullopt;
        p = next;
    }
}
inline std::optional<bool> Takes(CoopPuppet::Guest& guest, std::uint64_t actor, int type) {
    const auto component = ComponentOf(guest, actor);
    if (!component) return std::nullopt;
    return TakesAt(guest, *component, type);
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

// ---------------------------------------------------------------------------------------------------------------
// P1 (design 5.1-5.3): the condition on the wire (OBJECT_SAMPLE 34 / PLAYER_SAMPLE 13) and on every copy.

// The timer's second word counts the frames left (P0 lines: Player_Child left=65/65 on, 65/0 off; Player_Adult
// 210/208.966 a frame in), 60 a second (design-rogue-stun-burn-0145: a stun of 267 ran 4.1-4.5 s by the presented
// frames, a freeze of 240 sent as left=7967 ms at 1/30 s ended after about 4 s). Both players need the same build.
inline constexpr float kFrameMs = 1000.0f / 60.0f;

// The guesses this phase builds on (owner rule 12-08: a phase waiting for a game log builds the probable version),
// each logged once a session (`coop: status guess: ...`) with the line that confirms or overturns it.
inline constexpr std::array<const char*, 2> kGuessLines{
    "status guess: type 3 = sleep paralysis (confirmed by a 'look: ... type=3' owner line on a sleep / paralysis "
    "hit; overturned by type=3 on ice, fire or sparks)",
    "status guess: the copy's timer is written to the owner's left + 500 ms once the start is taken (confirmed by no "
    "'why=timer' line in a look; overturned by one)",
};

// ---------------------------------------------------------------------------------------------------------------
// P4 (design "Bosses' parts, Epona, polish", rev2 C4b / U9 / U6): per boss part, what each condition is expected to
// do. The code path is P1's for every body (a copy shows what its owner's sample says; a part whose condition is its
// parent's has none of its own to send, so its parent's sample carries it), so this table changes no behaviour: it
// is the probable answer (owner rule 12-08) the game's own params were not readable for (the P0 lines of 12-15 say
// enable=? for every enemy), each row logged once a session as a 'look guess:' line naming the P0 line that confirms
// or overturns it. A copy whose game will not take a start is let go by StatusLooks' refused rule (why=refused).
enum class Expect : std::uint8_t {
    synced,  // the game starts it in this fight: the owner's sample carries it, every copy shows it
    off,     // its ConditionParam is expected to disable it (the owner's game never starts it): nothing to do
    parent,  // the part has no condition of its own: the hit's condition is its parent's and shows on the parent
};
struct BossLook {
    std::string_view actor;   // the game's actor name (the walk's, exact)
    Kind kind;                // none for a parent row (every kind)
    Expect expect;
    std::string_view parent;  // parent rows only
    std::string_view source;  // what starts it (or why not) in the fight
};
inline constexpr std::array kBossLooks{
    BossLook{"Enemy_DungeonBoss_Koume", Kind::frozen, Expect::synced, {}, "Kotake's ice beam sent back by the Mirror Shield"},
    BossLook{"Enemy_DungeonBoss_Koume", Kind::burning, Expect::off, {}, "fire is her own element"},
    BossLook{"Enemy_DungeonBoss_Kotake", Kind::burning, Expect::synced, {}, "Koume's fire beam sent back by the Mirror Shield"},
    BossLook{"Enemy_DungeonBoss_Kotake", Kind::frozen, Expect::off, {}, "ice is her own element"},
    BossLook{"Enemy_DungeonBoss_Twinrova", Kind::frozen, Expect::synced, {}, "a charged ice beam sent back"},
    BossLook{"Enemy_DungeonBoss_Twinrova", Kind::burning, Expect::synced, {}, "a charged fire beam sent back"},
    BossLook{"Enemy_DungeonBoss_Volvagia", Kind::burning, Expect::off, {}, "she breathes fire and lives in lava"},
    BossLook{"Enemy_DungeonBoss_Volvagia", Kind::frozen, Expect::synced, {}, "an ice arrow"},
    BossLook{"Enemy_DungeonBoss_Dodongo", Kind::burning, Expect::off, {}, "he breathes fire"},
    BossLook{"Enemy_DungeonBoss_Dodongo", Kind::frozen, Expect::synced, {}, "an ice arrow"},
    BossLook{"Enemy_DungeonBoss_BongoBongo", Kind::frozen, Expect::synced, {}, "an ice arrow on the body"},
    BossLook{"Enemy_DungeonBoss_BongoBongo_LeftHand", Kind::frozen, Expect::synced, {},
             "an ice arrow on a hand (its FrozenSt hand stun is no condition)"},
    BossLook{"Enemy_DungeonBoss_BongoBongo_RightHand", Kind::frozen, Expect::synced, {},
             "an ice arrow on a hand (its FrozenSt hand stun is no condition)"},
    BossLook{"Enemy_DungeonBoss_Gohma", Kind::frozen, Expect::synced, {}, "an ice arrow"},
    BossLook{"Enemy_DungeonBoss_Gohma", Kind::burning, Expect::synced, {}, "a fire arrow or Din's Fire"},
    BossLook{"Enemy_DungeonBoss_Barinade", Kind::frozen, Expect::synced, {}, "an ice arrow"},
    BossLook{"Enemy_DungeonBoss_Barinade", Kind::burning, Expect::synced, {}, "a fire arrow or Din's Fire"},
    BossLook{"Enemy_DungeonBoss_Barinade_Arm", Kind::none, Expect::parent, "Enemy_DungeonBoss_Barinade", "a hit on an arm"},
    BossLook{"Enemy_DungeonBoss_Morpha", Kind::frozen, Expect::synced, {}, "an ice arrow on the core"},
    BossLook{"Enemy_DungeonBoss_Morpha", Kind::burning, Expect::synced, {}, "a fire arrow or Din's Fire on the core"},
    BossLook{"Enemy_DungeonBoss_Morpha_Tentacle", Kind::none, Expect::parent, "Enemy_DungeonBoss_Morpha", "a hit on the water tentacle"},
    BossLook{"Enemy_DungeonBoss_PhantomGanon", Kind::frozen, Expect::synced, {}, "an ice arrow"},
    BossLook{"Enemy_DungeonBoss_PhantomGanon", Kind::burning, Expect::synced, {}, "a fire arrow or Din's Fire"},
    BossLook{"Enemy_DeadHand", Kind::frozen, Expect::synced, {}, "an ice arrow"},
    BossLook{"Enemy_DeadHand", Kind::burning, Expect::synced, {}, "a fire arrow or Din's Fire"},
    BossLook{"Enemy_DungeonBoss_Ganondorf", Kind::frozen, Expect::synced, {}, "an ice arrow"},
    BossLook{"Enemy_DungeonBoss_Ganondorf", Kind::burning, Expect::synced, {}, "a fire arrow or Din's Fire"},
    BossLook{"Enemy_DungeonBoss_Ganon", Kind::frozen, Expect::synced, {}, "an ice arrow"},
    BossLook{"Enemy_DungeonBoss_Ganon", Kind::burning, Expect::synced, {}, "a fire arrow or Din's Fire"},
};
inline const char* KindWord(Kind kind) {
    switch (kind) {
    case Kind::frozen: return "freeze";
    case Kind::burning: return "burn";
    case Kind::shocked: return "shock";
    case Kind::light_shock: return "light_shock";
    case Kind::sleep_paralysis: return "sleep";
    case Kind::none: break;
    }
    return "any";
}
// The P0 line's word for a kind: its game type's (Word) once mapped, else "<word>|type N" (burn and shock have no
// type number yet, so the owner's line says "type N").
inline std::string LineWord(Kind kind) {
    if (const auto type = TypeOf(kind)) return Word(*type);
    return std::string(KindWord(kind)) + "|type N";
}
inline std::string BossGuessLine(const BossLook& b) {
    const std::string actor(b.actor);
    switch (b.expect) {
    case Expect::synced:
        return "look guess: " + actor + " " + KindWord(b.kind) + " synced: " + std::string(b.source) +
               " (confirmed by the owner's 'look: " + LineWord(b.kind) + " actor=" + actor +
               " side=owner on ... enable=' line and its copy's 'side=copy on'; overturned by 'side=copy off ... "
               "why=refused' for it)";
    case Expect::off:
        return "look guess: " + actor + " " + KindWord(b.kind) + " expected off: " + std::string(b.source) +
               " (confirmed by no 'look: " + LineWord(b.kind) + " actor=" + actor +
               " side=owner on' line in its fight; overturned by one: its copies then show it as any body)";
    case Expect::parent:
        return "look guess: " + actor + " any shown on " + std::string(b.parent) + ": " + std::string(b.source) +
               " (confirmed by 'look: ... actor=" + std::string(b.parent) + " side=owner on' after it and none for " +
               actor + "; overturned by a 'look: ... actor=" + actor + " side=owner on' line: synced as its own body)";
    }
    return {};
}
// Each boss part's rows said once a session when a copy of it is first shown (the probable answers above).
class BossGuesses {
public:
    static constexpr std::size_t kMaxLines = kBossLooks.size();
    std::vector<std::string> Seen(std::string_view actor) {
        std::vector<std::string> lines;
        if (actor.empty() || said_.contains(actor)) return lines;
        bool any = false;
        for (const BossLook& b : kBossLooks) {
            if (b.actor != actor) continue;
            any = true;
            if (lines_ < kMaxLines) {
                ++lines_;
                lines.push_back(BossGuessLine(b));
            }
        }
        if (any) said_.emplace(actor);
        return lines;
    }

private:
    std::set<std::string, std::less<>> said_;
    std::size_t lines_ = 0;
};

// Epona (U6): each game has its own horse; with the native seat on (CoopRide::HorseSeatOn) another player's horse is
// the game's own Epona. Probable answer (owner yes-to-all 12-13, design "else out of scope with the P0 line as the
// proof"): a horse takes no condition in this game (nothing in a fight starts one on her), so no horse status goes on
// the wire. The proof line: whether her body has a Condition component at all, and its enable byte, once per answer.
inline constexpr const char* kHorseGuess =
    "look guess: Epona takes no condition: no horse status is sent (confirmed by 'look: bodies: horse cond=no', or "
    "cond=yes with no 'look: ... actor=<her name> side=owner on' line while riding through fire or ice; overturned by "
    "one: then a horse status needs its own sample field)";
class HorseCheck {
public:
    // Each frame, one horse copy (0: none). Reads only when the address changes; each answer said once a session.
    std::optional<std::string> Note(CoopPuppet::Guest& guest, std::uint64_t horse) {
        if (horse == 0 || horse == last_) return std::nullopt;
        last_ = horse;
        const auto component = ComponentOf(guest, horse);
        if (!said_.insert(component.has_value()).second) return std::nullopt;
        if (!component) return std::string("look: bodies: horse cond=no");
        const auto enable = EnableOf(guest, *component);
        char b[24] = "?";
        if (enable) std::snprintf(b, sizeof b, "%#x", static_cast<unsigned>(*enable));
        return std::string("look: bodies: horse cond=yes enable=") + b;
    }

private:
    std::uint64_t last_ = 0;
    std::set<bool> said_;
};

// Owner side: the body's mapped condition now (the lowest mapped type on), nullopt with none (or no component).
inline std::optional<coop::protocol::StatusLook> ReadStatus(CoopPuppet::Guest& guest, std::uint64_t actor) {
    const auto c = Read(guest, actor);
    if (!c || c->active == 0) return std::nullopt;
    for (int type = 0; type < kTypes; ++type) {
        if ((c->active >> type & 1u) == 0) continue;
        const Kind kind = KindOf(type);
        if (kind == Kind::none) continue;
        coop::protocol::StatusLook s;
        s.kind = static_cast<std::uint8_t>(kind);
        s.left_ms = coop::protocol::kStatusNoTimer;
        if (const auto t = TimerOf(guest, c->component, type); t && std::isfinite(t->second) && t->second >= 0.0f) {
            const float ms = std::min(t->second * kFrameMs, static_cast<float>(coop::protocol::kMaxStatusLeftMs));
            s.left_ms = static_cast<std::uint16_t>(std::lround(ms));
        }
        return s;
    }
    return std::nullopt;
}

// A status to send at once: begun, ended, another kind, or a refresh (left_ms grew by more than kRefreshMs: hit again
// while burning). Its normal count down goes with the samples sent anyway.
inline constexpr std::uint16_t kRefreshMs = 100;
inline bool StatusChanged(const std::optional<coop::protocol::StatusLook>& now,
                          const std::optional<coop::protocol::StatusLook>& sent) {
    if (now.has_value() != sent.has_value()) return true;
    if (!now) return false;
    if (now->kind != sent->kind) return true;
    if (now->left_ms == coop::protocol::kStatusNoTimer || sent->left_ms == coop::protocol::kStatusNoTimer) {
        return now->left_ms != sent->left_ms;
    }
    return now->left_ms > sent->left_ms + kRefreshMs;
}

// Copy side (design 5.2 table): the game's own condition started on a copy of another player's body while its owner's
// shown sample has one, ended with the game's own heal request when it has none. Only what we started is ever ended;
// a body that becomes ours keeps its condition (its game ends it). Everything runs on the calc thread at the start of
// a game frame (the request words are the game's own, set with an atomic or: Guest::Fetch32).
class StatusLooks {
public:
    static constexpr std::uint64_t kGuardMs = 500;     // our start outlasts the owner's left by this (5.3)
    static constexpr std::uint64_t kSilentMs = 1000;   // a look whose owner went silent this long past until: ended
    static constexpr int kRestartsSaid = 2;            // more restarts in one look than this: said once (why=timer)
    static constexpr int kTakeFrames = 5;              // frames a start request is given before it counts as not taken
    static constexpr int kRefuseTries = 3;             // P4: start requests never taken in one look: the game refuses it
    static constexpr std::size_t kMaxLines = 96;       // lines a session
    enum class From : std::uint8_t {
        owner,  // a fresh sample of its owner (another player) is shown now: status is what that sample has
        ours,   // ours now, or nobody's: a look we started is forgotten, not ended (its game ends it)
        stale,  // another player's, but no fresh sample: kept, ended by the guard
    };
    struct Want {
        std::uint64_t actor = 0;
        From from = From::ours;
        std::optional<coop::protocol::StatusLook> status;  // From::owner only
        std::string name;                                   // for the log
    };
    using Alive = std::function<bool(std::uint64_t)>;

    // Each game frame, every body the caller knows; a body we started a look on that is not in `wants` is forgotten.
    // Returns the log lines (at most kMaxLines a session).
    std::vector<std::string> Show(CoopPuppet::Guest& guest, const std::vector<Want>& wants, const Alive& alive,
                                  std::uint64_t now_ms) {
        std::vector<std::string> lines;
        std::set<std::uint64_t> listed;
        for (const Want& w : wants) {
            listed.insert(w.actor);
            auto it = mine_.find(w.actor);
            if (!alive(w.actor)) {
                if (it != mine_.end()) mine_.erase(it);
                continue;
            }
            if (w.from == From::ours) {
                if (it != mine_.end()) {
                    Say(lines, it->second, w.name, "off", 0, "handover");
                    mine_.erase(it);
                }
                continue;
            }
            if (w.from == From::stale) {
                if (it != mine_.end() && now_ms > it->second.until + kSilentMs) {
                    if (!it->second.refused) {
                        End(guest, w.actor, it->second.type);
                        Say(lines, it->second, w.name, "off", 0, "guard");
                    }
                    mine_.erase(it);
                }
                continue;
            }
            const Kind kind = w.status ? static_cast<Kind>(w.status->kind) : Kind::none;
            const auto type = TypeOf(kind);
            const auto c = Read(guest, w.actor);
            if (!c) {  // no Condition component (or unreadable): nothing to show it on
                if (it != mine_.end()) mine_.erase(it);
                continue;
            }
            if (it != mine_.end() && (!type || it->second.kind != kind)) {
                if (!it->second.refused) {  // ended (or another kind now): ours ends (a refused one was said)
                    End(guest, w.actor, it->second.type);
                    Say(lines, it->second, w.name, "off", 0, "sync");
                }
                mine_.erase(it);
                it = mine_.end();
            }
            if (!type) continue;
            const std::uint16_t left = w.status->left_ms;
            const bool on = (c->active >> *type & 1u) != 0;
            const std::uint64_t until =
                left == coop::protocol::kStatusNoTimer ? UINT64_MAX - kSilentMs : now_ms + left + kGuardMs;
            if (it == mine_.end()) {
                if (on) continue;  // the game's own (our own hit got there first): not ours, nothing remembered
                if (!Start(guest, w.actor, *type)) continue;
                Mine& m = mine_[w.actor];
                m.kind = kind;
                m.type = *type;
                m.until = until;
                m.left = left;
                Say(lines, m, w.name, "on", left, "sync");
                continue;
            }
            Mine& m = it->second;
            if (m.refused) {  // P4: its game will not take this kind (its ConditionParam, or a part's parent): no asks
                m.left = left;
                m.until = until;
                continue;
            }
            ++m.frames;
            if (on) m.taken = true;
            if (m.frames == 1) m.act1 = on;
            if (m.frames == kTakeFrames && !m.req_said) {
                m.req_said = true;
                const auto t = TimerOf(guest, c->component, *type);
                Line(lines, "look: " + Word(*type) + " actor=" + w.name + " side=copy req type=" +
                                std::to_string(*type) + " act1=" + (m.act1 ? "1" : "0") + " act5=" + (on ? "1" : "0") +
                                " total=" + (t ? Num(t->total) : std::string("?")));
            }
            if (on && !m.timed && left != coop::protocol::kStatusNoTimer) {
                // GUESS (line "status guess: the copy's timer is written"): once the game took the start, its
                // frames left are set to the owner's left + the guard, so our end (the owner's) comes first.
                m.timed = true;
                if (auto t = TimerOf(guest, c->component, *type)) {
                    const float frames = static_cast<float>(left + kGuardMs) / kFrameMs;
                    t->second = frames;
                    t->total = std::max(t->total, frames);
                    guest.Write(c->component + kTimers + 8 * static_cast<std::uint64_t>(*type), &*t, sizeof *t);
                }
            }
            if (left != coop::protocol::kStatusNoTimer && m.left != coop::protocol::kStatusNoTimer &&
                left > m.left + kRefreshMs) {
                Start(guest, w.actor, *type);  // a refresh: hit again in the owner's game
                m.frames = 0;
                m.timed = false;
                Say(lines, m, w.name, "on", left, "refresh");
            } else if (!on && m.frames > kTakeFrames && !m.taken && ++m.tries >= kRefuseTries) {
                // P4: never taken after kRefuseTries asks: this body's game refuses the kind (a boss part whose
                // ConditionParam disables it, U9, or whose condition is its parent's). Said once; no more asks, not
                // worn (so a boss copy is not held as frozen), and no heal at the end (nothing to heal).
                m.refused = true;
                Say(lines, m, w.name, "off", left, "refused");
            } else if (!on && m.frames > kTakeFrames) {
                // Its own game ended it before the owner did (U7), or never took it yet (U10): asked again.
                Start(guest, w.actor, *type);
                m.frames = 0;
                m.timed = false;
                if (++m.restarts > kRestartsSaid && !m.restarts_said) {
                    m.restarts_said = true;
                    Say(lines, m, w.name, "off", left, "timer");
                }
            }
            m.left = left;
            m.until = until;
        }
        for (auto it = mine_.begin(); it != mine_.end();) {
            it = listed.contains(it->first) ? std::next(it) : mine_.erase(it);
        }
        return lines;
    }
    // Sharing stopped: every look we started on a body still alive is ended.
    void EndAll(CoopPuppet::Guest& guest, const Alive& alive) {
        for (const auto& [actor, m] : mine_) {
            if (alive(actor) && !m.refused) End(guest, actor, m.type);
        }
        mine_.clear();
    }
    // The bodies wearing a look we started, with its kind (the caller's frozen-pose and tick rules).
    std::vector<std::pair<std::uint64_t, Kind>> Worn() const {
        std::vector<std::pair<std::uint64_t, Kind>> out;
        out.reserve(mine_.size());
        for (const auto& [actor, m] : mine_) {
            if (!m.refused) out.emplace_back(actor, m.kind);
        }
        return out;
    }
    bool Wears(std::uint64_t actor) const {
        const auto it = mine_.find(actor);
        return it != mine_.end() && !it->second.refused;
    }
    std::size_t Lines() const { return lines_; }

private:
    struct Mine {
        Kind kind = Kind::none;
        int type = 0;
        std::uint64_t until = 0;
        std::uint16_t left = 0;
        int frames = 0;  // since the last start request
        bool act1 = false;
        bool req_said = false;
        bool timed = false;
        int restarts = 0;
        bool restarts_said = false;
        bool taken = false;    // P4: its game showed the bit at least once this look
        int tries = 0;         // P4: start requests not taken this look (kRefuseTries of them refuse it)
        bool refused = false;  // P4: kRefuseTries asks never taken: left alone until the look ends
    };
    static bool Request(CoopPuppet::Guest& guest, std::uint64_t actor, std::uint64_t word, int type) {
        return RequestBit(guest, actor, word, type);
    }
    static bool Start(CoopPuppet::Guest& guest, std::uint64_t actor, int type) {
        return Request(guest, actor, kStartRequest, type);
    }
    static bool End(CoopPuppet::Guest& guest, std::uint64_t actor, int type) {
        return Request(guest, actor, kHealRequest, type);
    }
    void Line(std::vector<std::string>& lines, std::string line) {
        if (lines_ >= kMaxLines) return;
        ++lines_;
        lines.push_back(std::move(line));
    }
    void Say(std::vector<std::string>& lines, const Mine& m, const std::string& name, const char* on_off,
             std::uint16_t left, const char* why) {
        Line(lines, "look: " + Word(m.type) + " actor=" + name + " side=copy " + on_off +
                        " left=" + std::to_string(left) + " why=" + why);
    }
    static std::string Num(float v) {
        char b[32];
        std::snprintf(b, sizeof b, "%g", static_cast<double>(v));
        return b;
    }
    std::map<std::uint64_t, Mine> mine_;
    std::size_t lines_ = 0;
};

// ---------------------------------------------------------------------------------------------------------------
// P2 (design 5.4): players. Our shown body's condition goes out in PLAYER_SAMPLE component 13; each other player's
// shown body in our game (a native twin or a Foe copy of their form: U4's cond=yes; a _Pvp donor and a pack puppet
// have no Condition component, U4 cond=no in the 12-15 logs, so nothing is shown on them) wears it by the same
// StatusLooks. Both boards stamp their own steady clock, so any thread may set and read them.
// Tests: this time instead of the steady clock (0 = the clock). The game never sets it.
inline std::atomic<std::uint64_t>& BoardClockForTest() {
    static std::atomic<std::uint64_t> ms{0};
    return ms;
}
inline std::uint64_t BoardNowMs() {
    if (const std::uint64_t ms = BoardClockForTest().load(std::memory_order_relaxed); ms != 0) return ms;
    return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
                                          std::chrono::steady_clock::now().time_since_epoch())
                                          .count());
}
// Our shown body's condition as the objects walk last read it (our Link, or our form's actor while formed).
class OurStatusBoard {
public:
    static constexpr std::uint64_t kStaleMs = 1500;  // no walk saw our Link this long (and CoopFresh::kWalkPresents): none sent
    void Set(std::optional<coop::protocol::StatusLook> s) {
        std::lock_guard lock(mutex_);
        status_ = s;
        at_.Set(BoardNowMs());
    }
    std::optional<coop::protocol::StatusLook> Get() const {
        std::lock_guard lock(mutex_);
        if (at_.Old(BoardNowMs(), kStaleMs)) return std::nullopt;
        return status_;
    }

private:
    mutable std::mutex mutex_;
    std::optional<coop::protocol::StatusLook> status_;
    CoopFresh::Stamp at_;
};
inline OurStatusBoard& TheOurStatus() {
    static OurStatusBoard b;
    return b;
}
// Each other player's condition in the sample shown now (as late as their pose: the puppet's collect sets it).
class PlayerStatusBoard {
public:
    static constexpr std::uint64_t kFreshMs = 1000;  // no shown sample this long: stale (the guard ends ours)
    static constexpr std::size_t kPlayers = coop::protocol::kMaxPlayers + 1;
    void Set(std::uint8_t player, std::optional<coop::protocol::StatusLook> s) {
        if (player >= kPlayers) return;
        std::lock_guard lock(mutex_);
        entries_[player] = {s, BoardNowMs()};
    }
    // From::owner with its status while fresh, else From::stale.
    std::pair<StatusLooks::From, std::optional<coop::protocol::StatusLook>> Get(std::uint8_t player) const {
        if (player >= kPlayers) return {StatusLooks::From::stale, std::nullopt};
        std::lock_guard lock(mutex_);
        const Entry& e = entries_[player];
        if (e.at_ms == 0 || BoardNowMs() - e.at_ms > kFreshMs) return {StatusLooks::From::stale, std::nullopt};
        return {StatusLooks::From::owner, e.status};
    }

private:
    struct Entry {
        std::optional<coop::protocol::StatusLook> status;
        std::uint64_t at_ms = 0;
    };
    mutable std::mutex mutex_;
    std::array<Entry, kPlayers> entries_{};
};
inline PlayerStatusBoard& ThePlayerStatuses() {
    static PlayerStatusBoard b;
    return b;
}
// This frame's wants for the players' shown bodies (`bodies[n]`: player n's body that can wear it, 0: none). A body
// that wore one and is no longer that player's shown body gets the end once (`last_`).
class PlayerBodies {
public:
    std::vector<StatusLooks::Want> Wants(const std::vector<std::uint64_t>& bodies, const PlayerStatusBoard& board) {
        std::vector<StatusLooks::Want> out;
        for (std::size_t n = 1; n < bodies.size() && n < last_.size(); ++n) {
            const std::string name = "P" + std::to_string(n);
            if (last_[n] != 0 && last_[n] != bodies[n]) {
                out.push_back({last_[n], StatusLooks::From::owner, std::nullopt, name});  // its end, once
            }
            last_[n] = bodies[n];
            if (bodies[n] == 0) continue;
            auto [from, status] = board.Get(static_cast<std::uint8_t>(n));
            out.push_back({bodies[n], from, status, name});
        }
        return out;
    }

private:
    std::array<std::uint64_t, PlayerStatusBoard::kPlayers> last_{};
};

// ---------------------------------------------------------------------------------------------------------------
// P3 (design 6 P3): a form's status attack on our Link (or on our form's actor) starts the game's own condition on
// it, so our game draws the ice and our sampler sends it (component 13). The verb's round (CoopPvpStunGame) stays as
// the hold it is. No stacking: the start goes only if the body has no such condition one frame (kWaitMs) after the
// hit (U3: if the verb or the replayed hit starts the condition itself, ours is skipped and the line says so).
class SelfStarts {
public:
    static constexpr std::uint64_t kWaitMs = 50;
    static constexpr std::uint64_t kDropMs = 1000;
    void Ask(Kind kind, std::string why) {
        std::lock_guard lock(mutex_);
        pending_.push_back({kind, BoardNowMs(), std::move(why)});
    }
    // Calc thread, each game frame: `body` is our shown body (our form's actor while formed, else our Link).
    std::vector<std::string> Run(CoopPuppet::Guest& guest, std::uint64_t body) {
        std::vector<Ask_> due;
        {
            std::lock_guard lock(mutex_);
            const std::uint64_t now = BoardNowMs();
            for (auto it = pending_.begin(); it != pending_.end();) {
                if (now - it->at_ms < kWaitMs) {
                    ++it;
                    continue;
                }
                if (now - it->at_ms <= kDropMs) due.push_back(*it);
                it = pending_.erase(it);
            }
        }
        std::vector<std::string> lines;
        for (const Ask_& a : due) {
            const auto type = TypeOf(a.kind);
            const std::string head = "look: self start (" + a.why + "): ";
            if (!type) {
                lines.push_back(head + "kind " + std::to_string(static_cast<int>(a.kind)) +
                                " has no game type yet (U5): the verb's hold only");
                continue;
            }
            const auto c = body != 0 ? Read(guest, body) : std::nullopt;
            if (!c) {
                lines.push_back(head + Word(*type) + " no Condition component on our body");
                continue;
            }
            if ((c->active >> *type & 1u) != 0) {
                lines.push_back(head + Word(*type) + " already on (U3: the hit or the verb started it): skipped");
                continue;
            }
            const bool asked = guest.Fetch32(c->component + kStartRequest, 1u << *type, 0, nullptr);
            lines.push_back(head + Word(*type) + (asked ? " asked (+0x158 type " : " NOT written (type ") +
                            std::to_string(*type) + ")");
        }
        return lines;
    }
    std::size_t Pending() const {
        std::lock_guard lock(mutex_);
        return pending_.size();
    }

private:
    struct Ask_ {
        Kind kind = Kind::none;
        std::uint64_t at_ms = 0;
        std::string why;
    };
    mutable std::mutex mutex_;
    std::vector<Ask_> pending_;
};
inline SelfStarts& TheSelfStarts() {
    static SelfStarts s;
    return s;
}

}  // namespace CoopStatus
