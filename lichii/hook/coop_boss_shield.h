// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// fix-twinrova-0140: Twinrova's battle manager and the players' Mirror Shields (docs/dungeons-boss.md, "Mirror Shield
// state"). Phase 1 of the sisters' fight moves on when the manager's AI query QueryKotakeKoumeGetBattleTargetMirrorShieldState
// sees its target's Mirror Shield charge and fire. One manager decides for every game (row 222: the boss owner's,
// coop_boss_orders.h), and it reads the shield of the actor it targets in ITS game: the owner's own Link, or another
// player's copy there, whose shield never charged (the beam hit that player's real shield, in their game). So the
// sisters circled in their runprovoke forever after the first blast (player log 20261209-060645).
//
// Each player sends their Link's state (PLAYER_SAMPLE component 11, coop/host/mirror_shield.hpp); the game's one reader
// of it, main+0x3062350, runs in wrap HOS_COOP_WRAP_BOSS_SHIELD (hookshot/src/hos_coop_boss_shield.h, v3 patch 0083,
// patches-v4 0037). At phase 1 the answer is the fight's shield (Fight below): whichever player's shield is in its
// cycle, whoever the target is. Any actor that is not a player keeps the game's own answer.

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <optional>

#include "coop/protocol/messages/base.hpp"
#include "coop/protocol/messages/player.hpp"  // status::

namespace CoopBossShield {

inline constexpr std::size_t kNumbers = std::size_t{coop::protocol::kMaxPlayers} + 1;

// Each player's newest carried state, by player number (1-16). Set by the network thread, read by the game's AI
// threads in the wrap: atomics only, nothing allocated, no lock.
class Table {
public:
    // A sample without the component (an older build, or no Link read) forgets the player's state: their copy then
    // keeps the game's own answer, as before.
    void Set(std::uint8_t number, std::optional<std::uint32_t> state) {
        if (number == 0 || number >= kNumbers) return;
        auto& e = entries_[number];
        if (state.value_or(0) == 0) e.broken.store(false, std::memory_order_relaxed);
        e.state.store(state.value_or(0), std::memory_order_relaxed);
        e.has.store(state.has_value(), std::memory_order_release);
    }
    std::optional<std::uint32_t> Get(std::uint8_t number) const {
        if (number == 0 || number >= kNumbers) return std::nullopt;
        const auto& e = entries_[number];
        if (!e.has.load(std::memory_order_acquire)) return std::nullopt;
        if (e.down.load(std::memory_order_relaxed) || e.away.load(std::memory_order_relaxed)) return std::nullopt;
        if (e.broken.load(std::memory_order_relaxed)) return 0u;
        return e.state.load(std::memory_order_relaxed);
    }

    // fix-twinrova-reenter-charge-0152: only a player who can finish a cycle is followed. The game's shield takes its
    // state back to 0 when its own move ends (main+0x2732fb0); a player who goes down, dies or loads in the middle of
    // one may never get there, and their last state then answered for the whole fight until they left the session: the
    // sisters stayed in their charge. Get gives nothing for a player who is down or away (PLAYER_STATUS away bits, no
    // shield moves in a game that stands still), and a cycle cut by a down, a death or a load stays 0 after it, until
    // their shield has read 0 once. A menu or a cutscene only pauses it. No timer.
    void SetStatus(std::uint8_t number, std::uint8_t flags) {
        namespace st = coop::protocol::status;
        if (number == 0 || number >= kNumbers) return;
        auto& e = entries_[number];
        if ((flags & (st::dead | st::loading)) != 0) e.broken.store(true, std::memory_order_relaxed);
        e.away.store((flags & st::away) != 0, std::memory_order_relaxed);
    }
    // Their DBNO_STATE: anything but up (downed, spectating, out).
    void SetDown(std::uint8_t number, bool down) {
        if (number == 0 || number >= kNumbers) return;
        auto& e = entries_[number];
        if (down) e.broken.store(true, std::memory_order_relaxed);
        e.down.store(down, std::memory_order_relaxed);
    }
    // That player left: the number may be another player's next.
    void Forget(std::uint8_t number) {
        if (number == 0 || number >= kNumbers) return;
        auto& e = entries_[number];
        e.has.store(false, std::memory_order_release);
        e.state.store(0, std::memory_order_relaxed);
        e.down.store(false, std::memory_order_relaxed);
        e.away.store(false, std::memory_order_relaxed);
        e.broken.store(false, std::memory_order_relaxed);
    }
    void Clear() {
        for (std::size_t n = 1; n < kNumbers; ++n) Forget(static_cast<std::uint8_t>(n));
    }

private:
    struct Entry {
        std::atomic<bool> has{false};
        std::atomic<std::uint32_t> state{0};
        std::atomic<bool> down{false};    // not up (DBNO_STATE)
        std::atomic<bool> away{false};    // dead, loading, paused, in a menu or a cutscene (PLAYER_STATUS)
        std::atomic<bool> broken{false};  // the cycle was cut by a down, a death or a load: 0 until it reads 0 once
    };
    std::array<Entry, kNumbers> entries_{};
};

inline Table& TheTable() {
    static Table table;
    return table;
}

// fix-twinrova-reenter-charge-0152: our own Link's live state by the same rule: 0 while down, and after it until it has
// read 0 once. Never down (solo): the state as read.
class Own {
public:
    // Once a frame (coop_boss_game.cpp Frame): our Link is down (DBNO), or dead in a session.
    void SetDown(bool down) {
        if (down) broken_.store(true, std::memory_order_relaxed);
        down_.store(down, std::memory_order_relaxed);
    }
    std::uint32_t Of(std::uint32_t live) {
        if (down_.load(std::memory_order_relaxed)) return 0;
        if (live == 0) broken_.store(false, std::memory_order_relaxed);
        return broken_.load(std::memory_order_relaxed) ? 0 : live;
    }

private:
    std::atomic<bool> down_{false};
    std::atomic<bool> broken_{false};
};

inline Own& TheOwn() {
    static Own own;
    return own;
}

// fix-twinrova-phase1-stuck-0141 (docs/dungeons-boss.md, "Mirror Shield state"): the query reads ONE actor's shield, the
// AI's target in the game that decides. A boss AI targets its own game's Link, so with Answer above alone a blast by any
// other player (the beams are split shots: each player charges and fires their own shield, in their own game) never
// reached the deciding manager: one hit, then the sisters circled forever (row 532, 12-08; with bpt-4 each player duels
// one sister, so about half the blasts). The query now gets the FIGHT's shield: one player's whole cycle, the first
// whose state leaves 0 (the target's own first), followed until it is back at 0 or that player is gone; then the next.
// 0 is the neutral value (the game's own answer for "no shield"). With no shield active, the target's own value.
//
// Who a candidate is: kOurs our own Link, 1-16 a remote player (their carried state), CoopNativeGuard's seat numbers
// (17-20) a local co-op seat's Link (a live read). 0: not a player (an enemy, a failed read).
inline constexpr std::uint8_t kOurs = 0xff;
struct Candidate {
    std::uint8_t who = 0;
    std::uint32_t state = 0;
};
inline constexpr std::size_t kMaxCandidates = 1 + kNumbers + 4;  // ours, players 1-16, 4 seats

// One for the whole fight, shared by every thread that runs the query (the manager's, each sister's action
// sequence, merged Twinrova's), so they all follow the same player's cycle.
class Fight {
public:
    // c: this game's candidates now (n of them). target: who the query asks about (0: not a player). game: the game's
    // own answer for the target (for our Link that IS our state; for a copy, the copy's own, never charged). Returns
    // what the query gets.
    std::uint32_t Answer(const Candidate* c, std::size_t n, std::uint8_t target, std::uint32_t game) {
        if (target == 0) return game;  // not a player: the game's own, as before
        const auto find = [&](std::uint8_t who) -> const Candidate* {
            for (std::size_t i = 0; i < n; ++i) {
                if (c[i].who == who) return &c[i];
            }
            return nullptr;
        };
        // Our own Link asked about: the game's own answer (the same chain the module reads, logged beside it).
        const auto state = [&](const Candidate& k) { return k.who == kOurs && target == kOurs ? game : k.state; };
        const std::uint8_t held = locked_.load(std::memory_order_acquire);
        if (held != 0) {
            if (const Candidate* k = find(held); k != nullptr && state(*k) != 0) return state(*k);
        }
        // The held cycle is over (back at 0, or that player is gone): the target's own first, then the first active.
        const Candidate* pick = nullptr;
        if (const Candidate* k = find(target); k != nullptr && state(*k) != 0) pick = k;
        for (std::size_t i = 0; pick == nullptr && i < n; ++i) {
            if (state(c[i]) != 0) pick = &c[i];
        }
        if (pick != nullptr) {
            locked_.store(pick->who, std::memory_order_release);
            return state(*pick);
        }
        locked_.store(0, std::memory_order_release);
        const Candidate* own = find(target);
        return own != nullptr ? state(*own) : game;
    }
    // Whose cycle the answers follow (0: nobody's shield is active).
    std::uint8_t Held() const { return locked_.load(std::memory_order_acquire); }
    void Clear() { locked_.store(0, std::memory_order_release); }

private:
    std::atomic<std::uint8_t> locked_{0};
};

inline Fight& TheFight() {
    static Fight fight;
    return fight;
}

// For the log (one line per change, coop_hookshot.cpp): who the manager asks about and what it is told.
struct Seen {
    std::uint8_t copy = 0;     // 0 our Link or another actor
    bool ours = false;         // the target is our own Link
    std::uint32_t answer = 0;  // what the query got
    std::uint8_t held = 0;     // whose shield cycle it follows (Fight::Held: kOurs our Link, 0 nobody's)
    bool operator==(const Seen&) const = default;
};
inline std::uint64_t Pack(const Seen& s) {
    return (std::uint64_t{1} << 63) | (std::uint64_t{s.held} << 48) | (std::uint64_t{s.ours} << 40) |
           (std::uint64_t{s.copy} << 32) | s.answer;
}

}  // namespace CoopBossShield
