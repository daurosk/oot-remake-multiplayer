// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// larvae-targets-2 (run NEXT2-204): a boss's small enemy (CoopBossAim::SharedHelper: Gohma's larvae, King Dodongo's
// babies) keeps the player our share gives it.
//
// Their AI chooses again and again: EnemyCommonTargetSearchAndSetModule (its update main+0x837f80 -> main+0x838170) takes
// the best actor it perceives and writes it into Target slot 0 with main+0x88eb10 (x0 the slot, x1 the perceived actor's
// data; whose data it is: ChosenActor below). Our ActorLink::Set put the shared-out player in, the AI's next choice wrote the nearest Link
// over it, and the gate leaves the game's own choice alone for kGateDwellUs: the whole brood ran at the nearest player.
//
// The choice itself is answered (Hookshot wrap 21, patches-v4 0102, hos_coop_target_set.h): while such a slot holds the
// player our share gives it, a write of ANOTHER PLAYER into it is not run, or runs with OUR player when the enemy
// perceives them (larvae-targets-2-5, PerceivedData below; also into an emptied slot). Every other write runs as shipped: a slot
// that is not a shared helper's, another target than a player (the bomb a baby eats), the same player again, a slot that
// does not hold our player (yet, or no more: the actor gone), and every write once the hold is over. When a share
// changes, `want` changes with it in the same frame, so the player it had is held no more.
//
// Over: a helper not handed in this frame (dead, unloaded, no player to give: all down, away or gone), nobody else here,
// a forget, and by itself kValidUs and CoopFresh::kWalkPresents after the last Update (the steering stopped, whatever the reason). Solo: one load.
//
// Threads: ONE writer (Steer, the calc thread, once a frame). Readers: any game thread, loads only. A slot is written want
// first, address last (release); a reader pairs them the other way. A row reused in one frame may let one write pass or
// refuse one more; the next frame is right again.
//
// LICHII_COOP_TARGET_HOLD=0: never refuses (the old path, for comparison only).

#include <algorithm>
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <span>

#include "coop_boss_watch.h"  // SlotLinkActor
#include "coop_fresh.h"

namespace CoopTargetHold {

// Run NEXT268 (the write was asked 3202 times and refused never): data+0xd0 is not the actor. It is the game's perceived
// object: its id at +0x10 (main+0x88eb10 stores it at slot+0xd0), and the actor behind an ActorLink in it: main+0x88eb10
// hands object+0x200 to main+0x37ad80, which reads the record at +0x10 and the generation at +0x18 of that.
inline constexpr std::uint64_t kDataObject = 0xd0;               // u64 (hos_coop_target_set.h's HOS_COOP_TARGET_SET_ACTOR)
inline constexpr std::uint64_t kObjectLinkRecord = 0x210;        // u64
inline constexpr std::uint64_t kObjectLinkGeneration = 0x218;    // u32, -1 none

// The actor the game is about to write, from main+0x88eb10's x1. 0: none, gone or not readable.
template <class Read>
std::uint64_t ChosenActor(std::uint64_t data, Read&& read) {
    std::uint64_t object = 0, record = 0;
    std::uint32_t generation = 0;
    if (!read(data + kDataObject, &object, sizeof object) || object == 0 ||
        !read(object + kObjectLinkRecord, &record, sizeof record) ||
        !read(object + kObjectLinkGeneration, &generation, sizeof generation)) {
        return 0;
    }
    return CoopBossWatch::SlotLinkActor(CoopBossWatch::aim_addr::kKindActor, record, generation, read).value_or(0);
}

// larvae-targets-2-5 (run NEXT304: about every second choice went in all the same). Two causes, read in main+0x838170:
// - The AI empties the slot between two behaviours (43 callers of the clear main+0x891ca0; the larva's own brain starts
//   with SelectIdleBrainVerb IsClearAllTargetInfo). The next choice then finds a slot WITHOUT our player: let through.
// - The search hands its choice on before the write: the node's outputs (x22: place, kind, turn, perceive data, "the same
//   as before") name the player it chose, and "the same" compares the slot's perceived id (+0xd0), which ActorLink::Set
//   does not change. So a refused write, or our Set alone, still left the other player as the goal.
//   (Our set is main+0x88efe0 now, Refiller: it writes +0xd0 too.)
// Hence the choice is ANSWERED: when the enemy perceives our player too, their perceive data goes in instead of the chosen
// one's (the game's own write then sets link, id, place and all), and the outputs are written from it, as the search
// writes them. Only an enemy that does not perceive our player is refused as before.
inline constexpr std::uint64_t kComponentPerception = 0x330;  // [[actor+0x270]+0x330]
inline constexpr std::uint64_t kPerceptionSenses = 0x40;      // u64 per sense, 6 of them
inline constexpr std::uint32_t kSenses = 6;                   // (the game takes sense 0 for a number past them)
inline constexpr std::uint64_t kSenseFront = 0x48;            // u32: which of the two lists is read now
inline constexpr std::uint64_t kSenseLists = 0x50;            // two of 0x20: s32 count, u64 array of data at +8
inline constexpr std::int32_t kMostPerceived = 128;           // (the search's own room)
inline constexpr std::uint64_t kOptionsSense = 0x04;          // u32 of main+0x88eb10's x2
inline constexpr std::uint64_t kObjectId = 0x10;              // u32
inline constexpr std::uint64_t kSlotPerceivedId = 0xd0;       // u32, -1 none (as the game's clear leaves it)
inline constexpr std::uint64_t kSearchReturn = 0x838570;      // main+: the search's write; its x21 the data, x22 the outputs

// The perceive data `enemy` has of `who` in one sense, from the list the search itself walks. 0: not perceived.
template <class Read>
std::uint64_t PerceivedData(std::uint64_t enemy, std::uint32_t sense, std::uint64_t who, Read&& read) {
    std::uint64_t table = 0, perception = 0, list = 0, array = 0;
    std::uint32_t front = 0;
    std::int32_t count = 0;
    if (enemy == 0 || who == 0 || !read(enemy + CoopBossWatch::aim_addr::kActorComponents, &table, 8) || table == 0 ||
        !read(table + kComponentPerception, &perception, 8) || perception == 0 ||
        !read(perception + kPerceptionSenses + 8 * (sense < kSenses ? sense : 0), &list, 8) || list == 0 ||
        !read(list + kSenseFront, &front, 4)) {
        return 0;
    }
    const std::uint64_t entry = list + kSenseLists + (front < 2 ? front * 0x20ull : 0);
    if (!read(entry, &count, 4) || !read(entry + 8, &array, 8) || array == 0) return 0;
    for (std::int32_t i = 0; i < std::min(count, kMostPerceived); ++i) {
        std::uint64_t data = 0;
        if (read(array + 8 * static_cast<std::uint64_t>(i), &data, 8) && data != 0 && ChosenActor(data, read) == who) {
            return data;
        }
    }
    return 0;
}

// The search's outputs, written again for `data` as main+0x838170 writes them for a target without a live pose (place and
// turn from the data itself). Only when they hold `chosen`, so a wrong address is never written.
template <class Read, class Write>
bool AnswerOutputs(std::uint64_t out, std::uint64_t slot, std::uint64_t chosen, std::uint64_t data, Read&& read,
                   Write&& write) {
    std::uint64_t holds = 0, turn = 0, object = 0;
    std::uint32_t id = 0, before = 0;
    std::uint8_t type = 0;
    std::array<float, 12> m{};  // data+0x28: three rows of turn and place
    if (!read(out + 0x18, &holds, 8) || holds != chosen || !read(out + 0x10, &turn, 8) || turn == 0 ||
        !read(data, &type, 1) || !read(data + 0x28, m.data(), sizeof m) || !read(data + kDataObject, &object, 8) ||
        !read(object + kObjectId, &id, 4) || !read(slot + kSlotPerceivedId, &before, 4)) {
        return false;
    }
    const std::array<float, 3> place{m[3], m[7], m[11]};
    const std::array<float, 9> rows{m[0], m[1], m[2], m[4], m[5], m[6], m[8], m[9], m[10]};
    const std::uint8_t same = before == id ? 1 : 0;
    return write(out, place.data(), sizeof place) && write(out + 0x0c, &type, 1) && write(turn, rows.data(), sizeof rows) &&
           write(out + 0x18, &data, 8) && write(out + 0x20, &same, 1);
}

inline constexpr std::uint64_t kValidUs = 500'000;

enum class Answer : std::uint8_t { run, skip, ours };  // as shipped; not run; run with our player's perceive data

struct Entry {
    std::uint64_t slot = 0;  // the helper's Target slot 0 (main+0x88eb10's x0)
    std::uint64_t want = 0;  // the actor our share gives it (our Link or a player's copy)
    std::uint64_t enemy = 0; // the helper itself (its senses)
};

class Table {
public:
    static constexpr std::size_t kSlots = 32;
    static constexpr std::size_t kPlayers = 40;  // our Link and two bodies of each other player

    // Writer: this frame's helpers and every player's body here. Returns how many are held; past kSlots none is.
    std::size_t Update(std::span<const Entry> entries, std::span<const std::uint64_t> players, std::uint64_t now_us) {
        std::size_t n = 0;
        for (const Entry& e : entries) {
            if (e.slot == 0 || e.want == 0 || n == kSlots) continue;
            if (slot_[n].load(std::memory_order_relaxed) != e.slot) slot_[n].store(0, std::memory_order_release);
            want_[n].store(e.want, std::memory_order_release);
            enemy_[n].store(e.enemy, std::memory_order_release);
            slot_[n].store(e.slot, std::memory_order_release);
            ++n;
        }
        for (std::size_t i = n; i < kSlots; ++i) slot_[i].store(0, std::memory_order_release);
        for (std::size_t i = 0; i < kPlayers; ++i) {
            players_[i].store(i < players.size() ? players[i] : 0, std::memory_order_release);
        }
        stamp_.Set(now_us);
        count_.store(n, std::memory_order_release);
        return n;
    }
    void Clear() {
        count_.store(0, std::memory_order_release);
        for (auto& s : slot_) s.store(0, std::memory_order_release);
    }

    // Any game thread, at the write's wrap. `chosen` the actor the game is about to write, `caller` its return address
    // (main+), `perceived(enemy, want)` our player's perceive data (0: not perceived; kept in `data` for Answer::ours),
    // `holds` reads the actor the slot holds now (0: none, or its actor is gone): asked last.
    template <class Holds, class Perceived>
    Answer Ask(std::uint64_t slot, std::uint64_t chosen, std::uint64_t now_us, std::uint64_t caller, Holds&& holds,
               Perceived&& perceived, std::uint64_t* data) {
        if (Count() == 0 || !on_.load(std::memory_order_relaxed) || slot == 0 || chosen == 0) return Answer::run;
        for (std::size_t i = 0; i < kSlots; ++i) {
            if (slot_[i].load(std::memory_order_acquire) != slot) continue;
            const std::uint64_t want = want_[i].load(std::memory_order_acquire);
            if (stamp_.Old(now_us, kValidUs)) return Answer::run;
            if (chosen == want) return Answer::run;
            if (!Player(chosen)) {
                no_player_.fetch_add(1, std::memory_order_relaxed);
                return Answer::run;
            }
            caller_.store(caller, std::memory_order_relaxed);
            const std::uint64_t now = holds();
            if (now == 0) empty_.fetch_add(1, std::memory_order_relaxed);
            if (const std::uint64_t d = perceived(enemy_[i].load(std::memory_order_acquire), want); d != 0) {
                *data = d;
                answered_.fetch_add(1, std::memory_order_relaxed);
                return Answer::ours;
            }
            if (now != want) {
                not_ours_.fetch_add(1, std::memory_order_relaxed);
                return Answer::run;
            }
            refused_.fetch_add(1, std::memory_order_relaxed);
            return Answer::skip;
        }
        return Answer::run;
    }
    // The same for an enemy that perceives our player not: true = do not run it.
    template <class Holds>
    bool Refuse(std::uint64_t slot, std::uint64_t chosen, std::uint64_t now_us, std::uint64_t caller, Holds&& holds) {
        std::uint64_t none = 0;
        return Ask(slot, chosen, now_us, caller, holds, [](std::uint64_t, std::uint64_t) { return std::uint64_t{0}; },
                   &none) == Answer::skip;
    }

    std::size_t Count() const { return count_.load(std::memory_order_acquire); }
    std::uint64_t Refused() const { return refused_.load(std::memory_order_relaxed); }
    // Answered with our player; of all the choices of another player, those that found the slot empty.
    std::uint64_t Answered() const { return answered_.load(std::memory_order_relaxed); }
    std::uint64_t Empty() const { return empty_.load(std::memory_order_relaxed); }
    // Writes into a held helper's slot let through: the choice is no player; our player neither perceived nor in it.
    std::uint64_t NoPlayer() const { return no_player_.load(std::memory_order_relaxed); }
    std::uint64_t NotOurs() const { return not_ours_.load(std::memory_order_relaxed); }
    std::uint64_t LastCaller() const { return caller_.load(std::memory_order_relaxed); }
    void SetOn(bool on) { on_.store(on, std::memory_order_relaxed); }
    bool On() const { return on_.load(std::memory_order_relaxed); }

private:
    bool Player(std::uint64_t actor) const {
        return std::any_of(players_.begin(), players_.end(),
                           [actor](const auto& p) { return p.load(std::memory_order_acquire) == actor; });
    }

    std::array<std::atomic<std::uint64_t>, kSlots> slot_{};
    std::array<std::atomic<std::uint64_t>, kSlots> want_{};
    std::array<std::atomic<std::uint64_t>, kSlots> enemy_{};
    std::array<std::atomic<std::uint64_t>, kPlayers> players_{};
    CoopFresh::Stamp stamp_;
    std::atomic<std::size_t> count_{0};
    std::atomic<std::uint64_t> refused_{0}, answered_{0}, empty_{0};
    std::atomic<std::uint64_t> no_player_{0}, not_ours_{0};
    std::atomic<std::uint64_t> caller_{0};
    std::atomic<bool> on_{false};  // (on when the game has the wrap: SetBossOrders)
};

inline Table& TheTable() {
    static Table table;
    return table;
}

}  // namespace CoopTargetHold
