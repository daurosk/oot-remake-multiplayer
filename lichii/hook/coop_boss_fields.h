// SPDX-License-Identifier: GPL-3.0-or-later
//
// fix-twinrova-field: the ice or fire a Twinrova shot leaves on the floor lies at the same place in every game.
// Koume's and Kotake's beams and Twinrova's balls are made in each game (coop_enemy_shots.h, "split"). A shot's own AI
// leaves the field (`ChemicalArea`, an actor of the shot's own Shooter): under what it hit, or where it met the floor
// (node OneShotShooterShootShockwave, main+0x2941170). A copy's shot does not hit the owner's target: it flies through
// the puppet, so its field lay metres behind that player, or was missing (ice: the beam ends with its hit).
//
// The owner sends each field its shots left (component 51 `shot_fields` of the boss part that shot). A copy's shot
// makes none of its own once the owner has said it sends them; the owner's is made by the same two verbs of the copy's
// own shot's Shooter (prepare, shoot), at the owner's place. An owner that does not send them: as before.
//
// A field ends early in the game whose own Link it catches, so a copy's would stay: the owner also sends which are
// still up (`live`), and a copy puts its own to sleep (the Shooter's sleep verb) when the owner's is over, when the
// owner's news stops for kLostMs, or when the boss changes hands.
#pragma once

#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "coop/protocol/messages/objects.hpp"
#include "coop_boss_shooter_table.h"
#include "coop_caller_orders.h"
#include "coop_puppet.h"

namespace CoopBossFields {

using Field = coop::protocol::ShotField;
using Fields = coop::protocol::ShotFields;
using CoopBossShooter::Kind;
using CoopBossShooter::Member;
using CoopBossShooter::Reader;
using CoopBossShooter::Role;

inline constexpr std::uint32_t kChemicalArea = 4180708332u;  // the game's hash of the shot's child `ChemicalArea`
inline constexpr std::uint64_t kKeepMs = 1000;               // a field stays in the samples this long
inline constexpr std::uint64_t kWaitMs = 1500;               // a copy waits this long for its shot to fly
inline constexpr std::uint64_t kLostMs = 3000;               // a copy's field ends after this long with no news

// Whether this boss part's shots leave fields (Koume, Kotake, Twinrova): only its samples carry the component.
bool HasFields(std::string_view part);

struct Counts {
    std::uint64_t sent = 0;     // fields our parts' shots left
    std::uint64_t made = 0;     // the owner's made here
    std::uint64_t refused = 0;  // the game refused one
    std::uint64_t missed = 0;   // its shot did not fly here in time
    std::uint64_t kept_out = 0; // fields of a copy's own shot not made
    std::uint64_t ended = 0;    // made ones put to sleep
};

// One call between its two phases.
struct Seen {
    bool valid = false;
    Kind kind = Kind::prepare;
    std::uint64_t shooter = 0;
    std::uint64_t part = 0;
    Field field{};
};

class Table {
public:
    static constexpr int kCallerOrder = CoopCallerOrders::kBossFields;
    // Our record of the owner's record `index` of `key` in the part's Shooter (CoopBossShooter::Table::LocalRecord).
    using LocalRecord = std::function<std::optional<std::int32_t>(std::uint64_t, std::uint32_t, std::int32_t)>;

    // Whether this actor is still a live one (not destroyed; asleep counts).
    using Listed = std::function<bool(std::uint64_t)>;

    // The boss parts now, with who decides them (as CoopBossShooter::Table::Publish; parts without fields are left out).
    void Publish(std::span<const Member> members);
    // The owner's list for a copy.
    void Receive(std::uint64_t part, const Fields& fields, std::uint64_t now_ms);
    // The wrap of prepare and shoot, before and after the game's call.
    CoopBossShooter::Answer OnCall(const Reader& read, Kind kind, std::uint64_t shooter, std::uint64_t params,
                                   bool module_call, std::uint64_t main_base, Seen* seen);
    void OnDone(const Seen& seen, std::uint64_t x0, std::uint64_t now_ms);
    // Our part's fields for its next sample (seq 0 and none: it sends them, none yet). Nothing: not ours.
    std::optional<Fields> OwnerFields(std::uint64_t part, std::uint64_t now_ms) const;
    // The caller at the svc cave: the owner's fields, one call at a time.
    std::optional<CoopPuppet::Call> Step(CoopPuppet::Guest& guest, bool after_call, std::uint64_t result,
                                         std::uint64_t main_base, std::uint64_t now_ms, const LocalRecord& local,
                                         const Listed& listed);
    void Reset();  // another game: every address is gone
    Counts GetCounts() const;
    std::vector<std::string> TakeNotes();

private:
    // A field up in our game, by its record in the shot's Shooter.
    struct Up {
        std::uint32_t seq = 0;
        std::uint64_t shooter = 0;
        std::int32_t index = -1;
        std::uint64_t part = 0;  // a copy's: the boss part and the shot actor, both live for a sleep call
        std::uint64_t shot = 0;
    };
    struct Todo {
        Field field;
        std::uint64_t since_ms = 0;
    };
    struct Entry {
        Member member;
        Fields mine;                       // ours: the newest fields
        std::deque<std::uint64_t> mine_at;
        bool said = false;                 // a copy: its owner sends fields
        std::uint32_t taken = 0;           // a copy: the owner's newest seq taken
        std::deque<Todo> queue;
        std::vector<Up> up;                // ours as the owner; as a copy, the ones we made
        std::vector<std::uint32_t> live;   // a copy: the owner's still up
        std::uint64_t heard_ms = 0;
    };
    struct Prepared {
        std::array<std::uint8_t, coop::protocol::kBossShooterTail> tail{};
        std::int32_t index = -1;
    };
    enum class Pending { none, malloc, prepare, shoot, sleep };

    static void Keep(std::vector<Up>& up, const Up& one);

    void Note(std::string text);  // (mutex_ held)

    mutable std::mutex mutex_;
    std::map<std::uint64_t, Entry> entries_;
    std::map<std::uint64_t, Prepared> prepared_;  // by shooter
    std::vector<Up> ending_;                      // made ones whose boss changed hands
    Pending pending_ = Pending::none;
    std::uint64_t in_flight_ = 0;  // the Shooter of our caller's call
    std::uint64_t main_base_ = 0;
    std::uint64_t block_ = 0;
    Field making_{};
    std::uint64_t making_part_ = 0;
    std::int32_t making_index_ = -1;
    Counts counts_;
    std::vector<std::string> notes_;
};

Table& TheTable();

}  // namespace CoopBossFields
