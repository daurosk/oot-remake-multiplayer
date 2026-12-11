// SPDX-License-Identifier: GPL-3.0-or-later
// Row 11 G1: the remote native copies' component tables (coop_native_guard.h).
#include "coop_native_guard.h"

#include <atomic>
#include <functional>
#include <map>
#include <mutex>
#include <utility>

namespace CoopNativeGuard {
namespace {

// Plain words (Hookshot's C reads them with __atomic_load_n); written here only through std::atomic_ref.
alignas(64) std::uint64_t g_words[kSlots] = {};

std::atomic_ref<std::uint64_t> Word(std::size_t i) { return std::atomic_ref<std::uint64_t>(g_words[i]); }

// Row 509: the seat Links' tables (hos_coop_seat_links), the same kind of plain words.
alignas(64) std::uint64_t g_seats[kSeatSlots] = {};

std::atomic_ref<std::uint64_t> Seat(std::size_t i) { return std::atomic_ref<std::uint64_t>(g_seats[i]); }

// Row 521 seat case: the seat Links' rigid bodies (hos_coop_seat_bodies), kSeatBodySlots words per seat.
alignas(64) std::uint64_t g_seat_bodies[kSeatSlots * kSeatBodySlots] = {};

std::atomic_ref<std::uint64_t> SeatBody(std::size_t i) { return std::atomic_ref<std::uint64_t>(g_seat_bodies[i]); }

void ClearSeatBodies(std::size_t seat) {
    for (std::size_t j = 0; j < kSeatBodySlots; ++j) {
        SeatBody(seat * kSeatBodySlots + j).store(0, std::memory_order_relaxed);
    }
}

// Row 353: each listed copy's starter key (a 0 unit = none).
std::atomic<std::uint64_t> g_units[kSlots] = {};
std::atomic<std::uint32_t> g_ids[kSlots] = {};

std::atomic<std::uint64_t> g_bsas[kSlots] = {};  // row 548: each listed copy's BSA (0 = none)

void ClearStarter(std::size_t i) {
    g_units[i].store(0, std::memory_order_relaxed);
    g_ids[i].store(0, std::memory_order_relaxed);
    g_bsas[i].store(0, std::memory_order_relaxed);  // row 548
}

std::mutex g_refused_mutex;
std::map<std::pair<std::uint8_t, std::string>, std::uint64_t> g_refused;  // (player, event) -> refusals
std::vector<std::string> g_refused_lines;
std::map<std::string, std::uint64_t, std::less<>> g_refused_window;  // (under g_refused_mutex) event -> refusals
std::uint64_t g_refused_window_total = 0;                            // (under g_refused_mutex)
std::uint64_t g_veto_dropped[kSlots] = {};  // (under g_refused_mutex) per player, since the last ClearAll
std::uint64_t g_fall_skipped[kSlots] = {};  // (under g_refused_mutex) row 548: per player, since the last ClearAll


}  // namespace

bool Set(std::uint8_t number, std::uint64_t table, std::uint64_t local_table) {
    if (number < 1 || number > kSlots) return false;
    if (table == 0 || table == local_table) {
        Word(number - 1u).store(0, std::memory_order_relaxed);
        ClearStarter(number - 1u);
        return false;
    }
    Word(number - 1u).store(table, std::memory_order_relaxed);
    return true;
}

void Clear(std::uint8_t number) {
    if (IsSeatNumber(number)) {
        Seat(static_cast<std::size_t>(number - kSeatFirst)).store(0, std::memory_order_relaxed);
        ClearSeatBodies(static_cast<std::size_t>(number - kSeatFirst));
        return;
    }
    if (number < 1 || number > kSlots) return;
    Word(number - 1u).store(0, std::memory_order_relaxed);
    ClearStarter(number - 1u);
}

void ClearAll() {
    for (std::size_t i = 0; i < kSlots; ++i) {
        Word(i).store(0, std::memory_order_relaxed);
        ClearStarter(i);
    }
    std::lock_guard lock(g_refused_mutex);
    for (std::uint64_t& n : g_veto_dropped) n = 0;
    for (std::uint64_t& n : g_fall_skipped) n = 0;
}

bool SetBsa(std::uint8_t number, std::uint64_t bsa, std::uint64_t local_bsa) {
    if (number < 1 || number > kSlots) return false;
    const bool listed = bsa != 0 && bsa != local_bsa && Word(number - 1u).load(std::memory_order_relaxed) != 0;
    g_bsas[number - 1u].store(listed ? bsa : 0, std::memory_order_relaxed);
    return listed;
}

std::uint8_t CopyOfBsa(std::uint64_t bsa) {
    if (bsa == 0) return 0;
    for (std::size_t i = 0; i < kSlots; ++i) {
        if (g_bsas[i].load(std::memory_order_relaxed) == bsa && Word(i).load(std::memory_order_relaxed) != 0) {
            return static_cast<std::uint8_t>(i + 1);
        }
    }
    return 0;
}

void NoteCopyVerbSkipped(std::uint8_t number) {
    if (number < 1 || number > kSlots) return;
    std::lock_guard lock(g_refused_mutex);
    const std::uint64_t n = ++g_fall_skipped[number - 1u];
    if (n != 1 && n % kRefusedEvery != 0) return;
    g_refused_lines.push_back("P" + std::to_string(number) +
                              "'s copy's own PreAbyss (the game's void-out reaction) not taken: its player's game "
                              "judges its fall (" + std::to_string(n) + (n == 1 ? " time)" : " times)"));
}

bool SetSeat(std::uint8_t number, std::uint64_t table, std::uint64_t local_table) {
    if (!IsSeatNumber(number)) return false;
    const bool listed = table != 0 && table != local_table;
    Seat(static_cast<std::size_t>(number - kSeatFirst)).store(listed ? table : 0, std::memory_order_relaxed);
    if (!listed) ClearSeatBodies(static_cast<std::size_t>(number - kSeatFirst));
    return listed;
}

void ClearSeats() {
    for (std::size_t i = 0; i < kSeatSlots; ++i) {
        Seat(i).store(0, std::memory_order_relaxed);
        ClearSeatBodies(i);
    }
}

std::size_t SetSeatBodies(std::uint8_t number, const std::vector<std::uint64_t>& bodies) {
    if (!IsSeatNumber(number)) return 0;
    const std::size_t seat = static_cast<std::size_t>(number - kSeatFirst);
    const std::size_t n = bodies.size() < kSeatBodySlots ? bodies.size() : kSeatBodySlots;
    for (std::size_t j = 0; j < kSeatBodySlots; ++j) {
        SeatBody(seat * kSeatBodySlots + j).store(j < n ? bodies[j] : 0, std::memory_order_relaxed);
    }
    return n;
}

bool IsSeatBody(std::uint64_t body) {
    if (body == 0) return false;
    for (std::size_t i = 0; i < kSeatSlots * kSeatBodySlots; ++i) {
        if (SeatBody(i).load(std::memory_order_relaxed) == body) return true;
    }
    return false;
}

const std::uint64_t* SeatBodyWords() {
    return g_seat_bodies;
}

bool IsSeat(std::uint64_t table) {
    if (table == 0) return false;
    for (std::size_t i = 0; i < kSeatSlots; ++i) {
        if (Seat(i).load(std::memory_order_relaxed) == table) return true;
    }
    return false;
}

const std::uint64_t* SeatWords() {
    return g_seats;
}

std::uint64_t CopyTable(std::size_t i) {
    return i < kSlots ? Word(i).load(std::memory_order_relaxed) : 0;
}

std::uint64_t SeatTable(std::size_t i) {
    return i < kSeatSlots ? Seat(i).load(std::memory_order_relaxed) : 0;
}

bool IsCopy(std::uint64_t table) {
    if (table == 0) return false;
    for (std::size_t i = 0; i < kSlots; ++i) {
        if (Word(i).load(std::memory_order_relaxed) == table) return true;
    }
    return false;
}

std::uint8_t CopyOf(std::uint64_t table) {
    if (table == 0) return 0;
    for (std::size_t i = 0; i < kSlots; ++i) {
        if (Word(i).load(std::memory_order_relaxed) == table) return static_cast<std::uint8_t>(i + 1);
    }
    return 0;
}

void NoteVetoDropped(std::uint8_t number) {
    if (number < 1 || number > kSlots) return;
    std::lock_guard lock(g_refused_mutex);
    const std::uint64_t n = ++g_veto_dropped[number - 1u];
    if (n != 1 && n % kRefusedEvery != 0) return;
    g_refused_lines.push_back("native player: P" + std::to_string(number) +
                              "'s copy's Player vote on an event dropped (it would have held our NPC/chest event; " +
                              std::to_string(n) + (n == 1 ? " time)" : " times)"));
}

const std::uint64_t* Words() { return g_words; }

Starter SetStarter(std::uint8_t number, std::uint64_t unit, std::uint32_t id, std::uint64_t local_unit,
                   std::uint32_t local_id) {
    if (number < 1 || number > kSlots) return Starter::none;
    // Only for a listed copy: a player whose table is not listed (our Link, a local co-op player) never has one.
    if (unit == 0 || Word(number - 1u).load(std::memory_order_relaxed) == 0) {
        ClearStarter(number - 1u);
        return Starter::none;
    }
    // review-c123-29: the key is listed only while it tells the copy apart. Equal to our Link's (a shared unit and a
    // kind id), it would refuse our own events: never listed.
    if (unit == local_unit && id == local_id) {
        ClearStarter(number - 1u);
        return Starter::ours;
    }
    // Equal to another listed copy's: neither is listed (which actor it is cannot be told).
    for (std::size_t i = 0; i < kSlots; ++i) {
        if (i != number - 1u && g_units[i].load(std::memory_order_relaxed) == unit &&
            g_ids[i].load(std::memory_order_relaxed) == id) {
            ClearStarter(i);
            ClearStarter(number - 1u);
            return Starter::shared;
        }
    }
    g_ids[number - 1u].store(id, std::memory_order_relaxed);
    g_units[number - 1u].store(unit, std::memory_order_relaxed);
    return Starter::listed;
}

std::uint8_t CopyStarter(std::uint64_t unit, std::uint32_t id) {
    if (unit == 0) return 0;
    for (std::size_t i = 0; i < kSlots; ++i) {
        if (g_units[i].load(std::memory_order_relaxed) == unit && g_ids[i].load(std::memory_order_relaxed) == id &&
            Word(i).load(std::memory_order_relaxed) != 0) {
            return static_cast<std::uint8_t>(i + 1);
        }
    }
    return 0;
}

void NoteRefused(std::uint8_t number, std::string_view event) {
    std::lock_guard lock(g_refused_mutex);
    std::uint64_t& n = g_refused[{number, std::string(event)}];
    ++n;
    ++g_refused_window_total;
    if (const auto it = g_refused_window.find(event); it != g_refused_window.end()) {
        ++it->second;
    } else if (g_refused_window.size() < kRefusedWindowNames) {
        g_refused_window.emplace(std::string(event), 1);
    }
    if (n == 1 || n % kRefusedEvery == 0) {
        g_refused_lines.push_back("P" + std::to_string(number) + "'s copy asked for the event " +
                                  (event.empty() ? std::string("(no name)") : std::string(event)) +
                                  ": refused (a copy never starts an event here), " + std::to_string(n) +
                                  (n == 1 ? " time" : " times"));
    }
}

std::pair<std::uint64_t, std::string> TakeRefusedWindow() {
    std::lock_guard lock(g_refused_mutex);
    std::pair<std::uint64_t, std::string> out{std::exchange(g_refused_window_total, 0), {}};
    std::uint64_t most = 0;
    for (const auto& [name, n] : g_refused_window) {
        if (n > most) most = n, out.second = name.empty() ? "(no name)" : name;
    }
    g_refused_window.clear();
    return out;
}

std::vector<std::string> TakeRefusedLines() {
    std::lock_guard lock(g_refused_mutex);
    std::vector<std::string> out;
    out.swap(g_refused_lines);
    return out;
}

}  // namespace CoopNativeGuard
