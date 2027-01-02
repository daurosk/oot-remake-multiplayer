// SPDX-License-Identifier: GPL-3.0-or-later
//
// Ganon's sword moment (raid, two players or more): both his arms are broken, he knocks the Master Sword out of every
// Link's hand, and his Stalfos come at once. His AI has a step of its own here (sequence 1, "endure") that lasts 300
// frames by a float on its board; that float is held high until the wave is beaten, then it is the game's own again and
// the fight goes on. Nobody waits for ever: after kCapMs, or with no helper there, the moment is over too.
//
// The sword stays in the pouch. It goes from the hand by the game's own two things: the flag PlayerStatus.EquipWeapon
// (empty: none) and the call that takes the piece of one slot off Link's EquipmentUser (the equip from the flags does
// nothing for an empty sword name). It comes back by the flag and the game's own equip. Another sword (Biggoron's) is
// left alone: in the game it is what one fights with while the Master Sword is out of reach.
//
// No message: every game sees his step and the helpers, and reckons alike. Pure: tested in tests/lichii/ganon_sword_test.cpp.
#pragma once

#include <atomic>
#include <cstdint>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace CoopGanonSword {

inline constexpr std::int32_t kEndure = 1;                       // CurrentSequenceType: both arms broken, before his next phase
inline constexpr std::string_view kCounter = "ForceSeqProgressCounter";  // how many frames he endures (the game's: 300)
inline constexpr float kHeld = 1.0e6f;
inline constexpr std::uint64_t kClearMs = 3'000;   // no helper for this long: beaten (they come up to 1.5 s apart)
inline constexpr std::uint64_t kNoneMs = 20'000;   // none came at all
inline constexpr std::uint64_t kCapMs = 75'000;
inline constexpr std::uint64_t kStuckMs = 15'000;  // over, and he still endures: he is put on
inline constexpr std::uint64_t kFreshMs = 10'000;  // no walk for this long: no moment
inline constexpr std::string_view kMaster = "Weapon_Sword_Master";

// main+: (EquipmentUser, slot, 0, 0, 0, 0, 1, 0) takes the piece of that slot off and deletes it, as the game's own AI
// node OneShotEquipmentUserRemoveDynamicEquipment (main+0x28d0e10) calls it. Asked only with a piece there.
inline constexpr std::uint64_t kRemovePiece = 0x2dfd1b0;
inline constexpr std::uint64_t kSlots = 0x20;       // EquipmentUser: 8 of {.., holder +0x8, u32 id +0x10}, slot 0 the sword
inline constexpr std::uint64_t kHolderPiece = 0x40; // the holder's actor, its id at +0x48
inline constexpr std::uint64_t kPieceState = 0x2c;  // the actor's life state: 7 to 11 it is going already

enum class Said : std::uint8_t { nothing, began, beaten, late, off };

class Moment {
public:
    struct Look {
        std::uint64_t actor = 0;  // his second body (0: not there)
        std::optional<std::int32_t> sequence;
        bool on = false;          // a multiplayer fight, two players or more
        unsigned helpers = 0;     // alive, none that is told to go
    };
    Said See(const Look& look, std::uint64_t now_ms) {
        seen_ms_ = now_ms;
        if (look.actor != actor_) {
            const bool was = began_ms_ != 0;
            actor_ = look.actor;
            began_ms_ = clear_ms_ = over_ms_ = 0;
            had_ = false;
            on_ = look.on;
            sequence_ = look.sequence;
            if (was) return Said::off;
        }
        on_ = look.on;
        if (look.sequence) sequence_ = look.sequence;
        if (actor_ == 0 || !sequence_) return Said::nothing;
        if (began_ms_ == 0) {
            if (*sequence_ != kEndure || !on_ || over_ms_ != 0) return Said::nothing;
            began_ms_ = now_ms;
            had_ = look.helpers != 0;
            clear_ms_ = 0;
            return Said::began;
        }
        if (look.helpers != 0) {
            had_ = true;
            clear_ms_ = 0;
        } else if (clear_ms_ == 0) {
            clear_ms_ = now_ms;
        }
        Said said = Said::nothing;
        if (*sequence_ != kEndure || !on_) {
            said = Said::off;
        } else if (had_ && look.helpers == 0 && now_ms - clear_ms_ >= kClearMs) {
            said = Said::beaten;
        } else if (now_ms - began_ms_ >= (had_ ? kCapMs : kNoneMs)) {
            said = Said::late;
        }
        if (said != Said::nothing) {
            began_ms_ = 0;
            over_ms_ = now_ms;
        }
        return said;
    }
    bool On(std::uint64_t now_ms) const { return began_ms_ != 0 && now_ms - seen_ms_ < kFreshMs; }
    // His step is to last: from the arms on, so it is so however early the game reads how long.
    bool Hold() const { return actor_ != 0 && on_ && sequence_ && *sequence_ <= kEndure && over_ms_ == 0; }
    // Over, and he still endures: the game did not take its own number again.
    bool Stuck(std::uint64_t now_ms) const {
        return actor_ != 0 && over_ms_ != 0 && sequence_ == kEndure && now_ms - over_ms_ >= kStuckMs;
    }

private:
    std::uint64_t actor_ = 0;
    std::optional<std::int32_t> sequence_;
    bool on_ = false;
    std::uint64_t seen_ms_ = 0, began_ms_ = 0, clear_ms_ = 0, over_ms_ = 0;
    bool had_ = false;  // a helper was there since it began
};

// Our own Link's hand: one game's sword, taken once and given back in the same try, to a Link who has it in his pouch.
//
// A save made while it is gone holds an empty hand (an autosave, the host's save a guest plays, a quit): no load may
// leave it so. After each load the hand is looked at once: empty, and the Master Sword is in the pouch: it is put there.
// Where the game itself has taken the sword (Ganon's first half) it is out of the pouch, and nothing is done.
class Hand {
public:
    struct Look {
        bool taken = false;  // the moment is on
        bool ready = false;  // our Link is there and nothing runs (an event, a menu, a load)
        std::optional<std::string_view> flag;  // PlayerStatus.EquipWeapon
        std::optional<std::string_view> body;  // the piece in slot 0 (empty: none)
        std::optional<std::int32_t> pouch;     // PouchData.Weapon_Sword_Master.StockNum
        bool first_body = false;               // Ganon's first half stands: the game has the sword out of reach
    };
    struct Did {
        std::optional<std::string_view> flag;  // to be written
        bool remove = false;                   // the piece comes off
        bool equip = false;                    // the game's own equip
        std::string line;                      // for the player
    };
    static constexpr std::uint64_t kAgainMs = 2'000;
    static constexpr std::uint64_t kLookMs = 2'000;   // after a load: this long in the new world before the hand is looked at
    static constexpr std::uint64_t kLoadMs = 30'000;  // a load that never took the old world away

    Did Step(const Look& look, std::uint64_t now_ms) {
        Did did;
        if (!look.ready || now_ms - load_ms_ >= kLoadMs) loading_ = false;  // (after a load's start: the old world is gone)
        if (loading_) return did;
        if (!look.ready) ready_ms_ = 0;
        else if (ready_ms_ == 0) ready_ms_ = now_ms;
        if (!look.ready || !look.flag || (asked_ms_ != 0 && now_ms - asked_ms_ < kAgainMs)) return did;
        const bool holds = look.body && *look.body == kMaster;
        if (look.taken) {
            if (*look.flag == kMaster) {
                did.flag = std::string_view{};
                did.remove = true;
                if (!std::exchange(ours_, true)) {
                    did.line = "Ganon knocked the Master Sword out of your hand! Beat his Stalfos to get it back!";
                }
            } else if (ours_ && look.flag->empty() && holds) {
                did.remove = true;
            }
        } else if (mend_ && !ours_) {
            if (now_ms - ready_ms_ < kLookMs) return did;  // (until the bosses here are known)
            mend_ = false;
            // (In his first half the pouch says nothing: a guest's load writes the group's count back.)
            if (look.first_body || !look.flag->empty() || look.pouch.value_or(0) <= 0) return did;
            ours_ = true;
            did.flag = kMaster;
            did.equip = true;
        } else if (ours_) {
            if (*look.flag != kMaster && look.pouch && *look.pouch <= 0) return did;  // (the game has it out of reach)
            if (*look.flag != kMaster) {
                did.flag = kMaster;
                did.equip = true;
            } else if (look.body && !holds) {
                did.equip = true;
            } else {
                ours_ = false;
                did.line = "The Master Sword is back in your hand!";
            }
        }
        if (did.flag || did.remove || did.equip) asked_ms_ = now_ms;
        if (!ours_) asked_ms_ = 0;
        return did;
    }
    // A save load starts: what was taken before is another try's. `mend`: this save may hold an empty hand of ours.
    void Load(bool mend, std::uint64_t now_ms) {
        *this = {};
        mend_ = mend;
        loading_ = true;
        load_ms_ = now_ms;
    }
    bool Loading() const { return loading_; }  // the world before the load is still there: no moment begins in it
    bool Ours() const { return ours_; }
    bool Busy() const { return ours_ || mend_ || loading_; }

private:
    bool ours_ = false;  // we took it
    bool mend_ = false;     // a save was loaded: its hand is looked at once
    bool loading_ = false;  // ... and the world before it is still there
    std::uint64_t load_ms_ = 0, ready_ms_ = 0;  // the load's start; ready without a break since then (0: not)
    std::uint64_t asked_ms_ = 0;
};

// The moment, shared by the objects walk (See) and the frame (On).
struct Shared {
    std::mutex mutex;
    Moment moment;
    std::atomic<bool> remove{false};  // the calc thread: take the sword off our Link once
};
inline Shared& TheMoment() {
    static Shared shared;
    return shared;
}

}  // namespace CoopGanonSword
