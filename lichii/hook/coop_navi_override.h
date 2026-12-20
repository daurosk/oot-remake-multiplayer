// SPDX-License-Identifier: GPL-3.0-or-later
//
// design-navi-target phase 3 (0.13.2): my own Navi over a player I lock on. The game gives a `_Pvp` copy attention
// type None (its AffiliationRef is Player; navi-target-p0 F0-1), so our Navi does not react to it. While our lock-on
// names a player's body, we set the game's own attention-type override of the Navi manager to Enemy (3) and put back
// 4 (= no override, the manager's own reset value) when the lock ends; her own AI then does the rest (her enemy
// colour, LockOn_St/Ed, the Navi_Enemy moves). The override is a direct u32 store (the game's node run main+0xcaf650
// is a node method and maps 4 to 0, so it cannot switch it off). Ownership: the override is OURS only while we
// stored 3 and the field still reads 3; any other value is the game's (an event's), never touched. Nothing of ours
// moves our Navi. Plain logic, tested in tests/lichii/navi_override_test.cpp; the glue is coop_objects.cpp
// (PvpShieldCaller, once a frame).
#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace CoopNaviOverride {

// Offsets into main of build e0f3ccfaf50065ae and into the game's objects (navi-target-p0 F0-1, design phase 3).
namespace addr {
inline constexpr std::uint64_t kGameSystemGot = 0x4c7e178;  // main+: GOT -> the global holding the game system
                                                             // (as CoopHorseCall::kGameSystemGot)
inline constexpr std::uint64_t kComponents = 0x1f0;          // system -> its component list
inline constexpr std::uint64_t kComponentCount = 0x50;       // list -> s32 the number of components
inline constexpr std::uint64_t kComponentArray = 0x58;       // list -> the component pointers
inline constexpr std::uint64_t kNaviManagerIndex = 34;       // the Navi manager's component (getter main+0xcaf800)
inline constexpr std::int32_t kMinCount = 0x23;              // the getter's own check: count >= 0x23
inline constexpr std::uint64_t kOverride = 0x1084;           // manager -> u32 the attention-type override
// design-form-attack B1 (B7): manager -> the u32 actor id of Navi's own target (her target ActorLink at +0xa68, the id
// at link + 0x10, as CoopPvpNative::kLinkActorId); her update f_7100497ea0 reads it throughout.
inline constexpr std::uint64_t kTargetId = 0xa78;
// fix-navi-form-choppy-0144 (rca-navi-form-choppy-0144): her wait place's mode and facing (main+0x468560).
inline constexpr std::uint64_t kPlayerMode = 0xa48;    // u32: the player's mode (main+0x4a79a8-4a80c0, from his state)
inline constexpr std::uint64_t kModeOverride = 0x1080; // u32: the mode override; 15 = none (then kPlayerMode)
inline constexpr std::uint64_t kFacingX = 0x1074;      // f32: the facing override x; NaN 0x7fc00000 = none
inline constexpr std::uint64_t kFacingZ = 0x107c;      // f32: ... z (the game writes x, y, z at main+0x45cc54-45cc5c)
inline constexpr std::uint64_t kPlayerFacingX = 0x89c; // f32: the player's forward column x (rotation at +0x894)
inline constexpr std::uint64_t kPlayerFacingZ = 0x8b4; // f32: ... z
}  // namespace addr

inline constexpr std::uint32_t kEnemy = 3;  // the game's attention type Enemy
inline constexpr std::uint32_t kNone = 4;   // no override (the manager's reset, main+0x9e50ac)

// The Navi manager as the game's getter finds it (main+0xcaf800: the component list there and its count >= 0x23); 0
// when anything on the way is unreadable or null: never store or trust a read with the manager unknown.
// `read(address, out, size)` -> false when unreadable.
template <class Read>
std::uint64_t ManagerAt(Read&& read, std::uint64_t main_base) {
    std::uint64_t got = 0, system = 0, list = 0, array = 0, manager = 0;
    std::int32_t count = 0;
    if (main_base == 0 || !read(main_base + addr::kGameSystemGot, &got, sizeof got) || got == 0 ||
        !read(got, &system, sizeof system) || system == 0 ||
        !read(system + addr::kComponents, &list, sizeof list) || list == 0 ||
        !read(list + addr::kComponentCount, &count, sizeof count) || count < addr::kMinCount ||
        !read(list + addr::kComponentArray, &array, sizeof array) || array == 0 ||
        !read(array + 8u * addr::kNaviManagerIndex, &manager, sizeof manager) || manager == 0) {
        return 0;
    }
    return manager;
}
// The override field's address (ManagerAt + kOverride); 0 when the manager is unknown.
template <class Read>
std::uint64_t FieldAt(Read&& read, std::uint64_t main_base) {
    const std::uint64_t manager = ManagerAt(read, main_base);
    return manager != 0 ? manager + addr::kOverride : 0;
}

// One frame's rule. `locked_player`: the player whose body our lock-on names (CoopNaviState::PlayerOfLock; 0: no
// lock, a lock on anything else, PvP off, the session over, LICHII_COOP_NAVI_STATE=0). `field`: the override as read
// this frame (nothing: the manager unknown, nothing is stored). At most one store a frame.
// - Lock on a player: field 3 -> nothing; 4 -> store 3 (the first time = on; any later time = the game's own reset
//   ran: store again and count it); any other value -> the game's own override: hands off until it reads 4 again.
// - No lock on a player: ours and the field still reads 3 -> store 4; ours and anything else -> the game took it over
//   (forget it, write nothing); not ours -> nothing.
// One log line when it goes on for a player, one at each lock's end with the game resets counted, and one per lock
// when the field reads the game's own override (not 3 or 4).
class Override {
public:
    struct Out {
        std::optional<std::uint32_t> store;
        std::vector<std::string> log;
    };

    Out Frame(std::uint8_t locked_player, std::optional<std::uint32_t> field) {
        Out out;
        if (!field) return out;  // the manager unknown (a load): write nothing, keep what we know
        if (locked_player != player_) {
            End(out);
            player_ = locked_player;
            if (player_ != 0 && ours_ && *field == kEnemy) Said(out);  // (a lock moved from one player to another)
        }
        if (player_ == 0) {
            if (ours_ && *field == kEnemy) out.store = kNone;
            ours_ = false;
            return out;
        }
        ++frames_;
        if (*field == kEnemy) return out;
        if (*field == kNone) {
            out.store = kEnemy;
            if (ours_) {
                ++resets_;
            } else {
                ours_ = true;
                Said(out);
            }
            return out;
        }
        ours_ = false;  // the game's own override (an event): hands off
        if (!other_said_) {
            other_said_ = true;
            out.log.push_back("coop: navi override: the field reads " + std::to_string(*field) +
                              " (not 3 or 4): the game's own override, hands off");
        }
        return out;
    }
    bool Ours() const { return ours_; }
    std::uint8_t Player() const { return player_; }

private:
    void Said(Out& out) {
        if (said_ == player_) return;
        said_ = player_;
        out.log.push_back("coop: navi override: Enemy for P" + std::to_string(player_));
    }
    void End(Out& out) {
        if (player_ != 0 && said_ == player_) {
            out.log.push_back("coop: navi override: P" + std::to_string(player_) + " off (" + std::to_string(resets_) +
                              " game resets in " + std::to_string(frames_) + " frames)");
        }
        said_ = 0;
        other_said_ = false;
        resets_ = 0;
        frames_ = 0;
    }

    bool ours_ = false;
    std::uint8_t player_ = 0;
    std::uint8_t said_ = 0;  // the player whose 'Enemy for' line was written this lock
    bool other_said_ = false;  // the 'field reads' line was written this lock
    std::uint32_t resets_ = 0;
    std::uint32_t frames_ = 0;
};

// design-form-attack B3 step 4 (appendix D3, D9): a formed player's Foe copy (CoopFormFoe_<X>, PvP on) keeps the
// enemy's own AttentionSenderRef and the enemy's affiliation, so Navi takes her Enemy type and the enemy's own hover
// from it by herself: no override for a Foe target. The rule: the player the override works for is none while Navi's
// target id is that player's Foe copy's (an override of ours from a lock on their Link body before they formed is put
// back to 4 by the usual "no lock" path). `foe_target`: Navi's target id (manager + kTargetId) is the id of the
// player's live Foe copy (CoopFormCopiesGame::FoeCopyOf of their LivePvpAimActor).
inline std::uint8_t OverridePlayer(std::uint8_t locked_player, bool foe_target) {
    return foe_target ? 0 : locked_player;
}
// The once-per-change line (NB6 check, first play: the game's lock and Navi pick a Foe copy at all): "navi target: id X
// = P<n>'s foe copy (<kind>)", with the override field as read (4: no override, her type is the Foe's own). Nothing
// while the target is not a Foe; a line again when the id, the player or the kind changes.
class FoeTargetLog {
public:
    std::optional<std::string> Line(std::uint8_t player, bool foe_target, std::uint32_t navi_id, std::string_view kind,
                                    std::optional<std::uint32_t> field) {
        if (!foe_target || player == 0) {
            said_ = false;
            return std::nullopt;
        }
        if (said_ && player == player_ && navi_id == id_ && kind == kind_) return std::nullopt;
        said_ = true;
        player_ = player;
        id_ = navi_id;
        kind_ = std::string(kind);
        static constexpr char kHex[] = "0123456789abcdef";
        std::string hex = "0x";
        bool lead = true;
        for (int sh = 28; sh >= 0; sh -= 4) {
            const unsigned d = (navi_id >> sh) & 15u;
            if (lead && d == 0 && sh != 0) continue;
            lead = false;
            hex += kHex[d];
        }
        return "coop: navi target: id " + hex + " = P" + std::to_string(player) + "'s foe copy (" +
               (kind_.empty() ? std::string("kind unknown") : kind_) +
               "): no Enemy override, her type and hover are the enemy's own (override field " +
               (field ? std::to_string(*field) : std::string("unread")) + ")";
    }

private:
    bool said_ = false;
    std::uint8_t player_ = 0;
    std::uint32_t id_ = 0;
    std::string kind_;
};

}  // namespace CoopNaviOverride
