// SPDX-License-Identifier: GPL-3.0-or-later
//
// anim-sync-all P3 (coord reports/design-anim-sync-all.md, "Phase 3: horse hit"; docs/protocol.md "Horse hits"):
// hitting another player's Epona. Every game draws another player's Epona as the game's own Animal_Epona_Adult, brain
// held (coop_ride.h, design-epona-native-seat-0144 P4; the stand-in CoopRide_Epona and its pack hit pieces are gone).
// Her own target sensor, SensorHit and Life are there, so our Link's sword or shot hits her through the game's own collision: her Life takes the hit
// and plays its reaction (the hitter's spark and flash), and its Life step never lets it die (the _Pvp copies' rule,
// CoopPvpNative::CopyLives, a table of its own here). The step notes each hit (CoopPvpNative::CopySteps); a hit of
// our game's own (our Link, a piece it holds, a shot we made) goes to the horse's player as HORSE_HIT, whose game
// replays it on its real Epona (CoopObjects::ReplayOnHorse): her damage, escape and throw-off are that game's own.
// LICHII_COOP_HORSE_HIT=0 turns it off (no Life held, nothing sent, nothing replayed).
#pragma once

#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <functional>
#include <map>
#include <optional>
#include <string_view>

#include "coop/protocol/messages/player.hpp"
#include "coop/protocol/messages/modes.hpp"
#include "coop_pvp_native.h"  // CopyLives, CopySteps, CopyRecord

namespace coop::host {
class Session;
}

namespace CoopHorseHit {

namespace proto = coop::protocol;

// LICHII_COOP_HORSE_HIT: on unless "0".
inline bool OnByEnv(const char* value) {
    return value == nullptr || std::string_view(value) != "0";
}

// The record's words this file reads (CoopHitReplay's kRecPresent, kRecPlace, kRecFrom, kRecIdAgain, kRecStrength;
// checked against them in coop_horse_hit.cpp).
inline constexpr std::size_t kWordPresent = 3;
inline constexpr std::size_t kWordPlace = 15;     // +0x27c: where the hit landed, 3 floats
inline constexpr std::size_t kWordFrom = 24;      // +0x2a0: where the attacker stood, 3 floats
inline constexpr std::size_t kWordAttackId = 33;  // +0x2c4: the attack's own id, one per swing
inline constexpr std::size_t kWordStrength = 36;  // +0x2d0: the attack's strength word
static_assert(std::tuple_size_v<CoopPvpNative::CopyRecord> == proto::kHitRecordWords);
static_assert(kWordAttackId == CoopPvpNative::kCopyRecAttackId);

// The horse copies' Life components (the game's Life step holds them alive) and their steps' hits: the _Pvp copies'
// own classes, tables of their own.
inline CoopPvpNative::CopyLives& TheLives() {
    static CoopPvpNative::CopyLives lives;
    return lives;
}
inline CoopPvpNative::CopySteps& TheSteps() {
    static CoopPvpNative::CopySteps steps;
    return steps;
}

inline std::array<float, 3> PlaceAt(const CoopPvpNative::CopyRecord& rec, std::size_t word) {
    std::array<float, 3> out{};
    std::memcpy(out.data(), &rec[word], sizeof out);
    return out;
}

inline bool Finite3(const std::array<float, 3>& v) {
    return std::isfinite(v[0]) && std::isfinite(v[1]) && std::isfinite(v[2]);
}

// One hit our game's Life step took on player `owner`'s horse copy.
struct Caught {
    std::uint8_t owner = 0;
    CoopPvpNative::CopyRecord record{};
    std::int32_t amount = 0;  // what our game counted (Life +0x228)
    bool ours = false;        // our Link (or a piece it holds, or by its place) or a shot we made
};

enum class Why : std::uint8_t {
    sent,
    not_ours,    // an enemy's, another player's
    not_out,     // the owner's game says no horse is out (no fresh PLAYER_RIDE)
    ridden_pvp,  // ridden while PvP is off (Q1: a hit can throw the rider; a free horse always)
    no_place,    // a place that is not finite
    no_player,   // we have no number, or the copy is our own
};

// The message for one caught hit (`ride_flags`: the owner's last PLAYER_RIDE flags, 0 when stale), or why not. The
// record goes as DAMAGE's protocol 14 tail: the attacker pointer (words 0, 1) and the present word zeroed.
using Made = std::pair<Why, std::optional<proto::HorseHit>>;

inline Made Make(const Caught& c, std::uint8_t self, std::uint8_t ride_flags, bool pvp_on, std::uint32_t seq) {
    if (self == 0 || c.owner == 0 || c.owner > proto::kMaxPlayers || c.owner == self) {
        return Made(Why::no_player, std::nullopt);
    }
    if (!c.ours) return Made(Why::not_ours, std::nullopt);
    if ((ride_flags & (proto::kRideRiding | proto::kRideFree)) == 0) return Made(Why::not_out, std::nullopt);
    if ((ride_flags & proto::kRideRiding) != 0 && !pvp_on) return Made(Why::ridden_pvp, std::nullopt);
    proto::HorseHit m;
    m.player_number = proto::kPlayerSelf;  // the server writes ours (Client::send refuses our own number)
    m.owner = c.owner;
    m.seq = seq;
    m.amount = c.amount > 0 ? c.amount : 0;
    for (std::size_t i = 0; i < m.record.size(); ++i) m.record[i] = c.record[i];
    m.record[0] = 0;
    m.record[1] = 0;
    m.record[kWordPresent] = 0;
    const auto at = PlaceAt(c.record, kWordPlace);
    const auto from = PlaceAt(c.record, kWordFrom);
    if (!Finite3(at) || !Finite3(from)) return Made(Why::no_place, std::nullopt);
    m.at = {at[0], at[1], at[2]};
    m.from = {from[0], from[1], from[2]};
    return Made(Why::sent, m);
}

// One message per attack (the PvP copies' SwingOnce rule, coop_pvp_native.h): a record with the attack id of the
// one last sent for that horse, which our game counted nothing for, is the same swing touching her again.
class OncePerAttack {
public:
    bool First(std::uint8_t owner, std::uint32_t attack, std::int32_t amount) {
        std::uint32_t& last = last_[owner];
        const bool again = attack != 0 && attack == last && amount <= 0;
        if (attack != 0) last = attack;
        return !again;
    }
    void Forget(std::uint8_t owner) { last_.erase(owner); }
    void Reset() { last_.clear(); }

private:
    std::map<std::uint8_t, std::uint32_t> last_;
};

// The owner's side: the hit to replay on our Epona.
struct Replay {
    std::uint64_t horse = 0;
    std::uint8_t hitter = 0;
    std::int32_t amount = 0;
    std::array<float, 3> at{};
    std::array<float, 3> from{};
    CoopPvpNative::CopyRecord record{};
    std::uint32_t strength = 0;  // the hitter's game's strength word (CoopHitReplay::ReplayStrength)
};

// A hit another game sent for our horse, or nothing: not ours to take (another owner, from us), or no horse of ours
// out now (`our_horse`: the Epona we send PLAYER_RIDE for, 0 none; a late hit on a horse gone is dropped).
inline std::optional<Replay> Accept(const proto::HorseHit& m, std::uint8_t self, std::uint64_t our_horse) {
    if (self == 0 || m.owner != self || m.player_number == 0 || m.player_number == self || our_horse == 0) {
        return std::nullopt;
    }
    Replay r;
    r.horse = our_horse;
    r.hitter = m.player_number;
    r.amount = m.amount > 0 ? m.amount : 0;
    r.at = {m.at[0], m.at[1], m.at[2]};
    r.from = {m.from[0], m.from[1], m.from[2]};
    for (std::size_t i = 0; i < r.record.size(); ++i) r.record[i] = m.record[i];
    r.strength = m.record[kWordStrength];
    return r;
}

}  // namespace CoopHorseHit

// The game's side (coop_horse_hit.cpp; emulator only).
namespace CoopHorseHitGame {

bool On();
// Calc thread, once a frame (CoopObjects' PublishLives): player n's horse copy's Life component at [n] (0 none). The
// game's Life step holds these alive and notes their hits (CoopHorseHit::TheLives, TheSteps).
void SetCopyLives(const std::array<std::uint64_t, coop::protocol::kMaxPlayers + 1>& lives);
// The player whose horse copy has this Life component (0 none).
std::uint8_t OwnerOfLife(std::uint64_t life);
// Present thread (CoopObjects' walk): one hit our game took on a horse copy.
void NoteCaught(const CoopHorseHit::Caught& caught);
// Network thread: a HORSE_HIT came.
void Receive(const coop::protocol::HorseHit& message);
// CoopRide's frame: sends what was caught (`ride_flags(n)`: player n's last PLAYER_RIDE flags, 0 when stale) and
// replays on `our_horse` (0: none out) what came for her.
void Frame(coop::host::Session* session, std::uint64_t our_horse,
           const std::function<std::uint8_t(std::uint8_t)>& ride_flags);

}  // namespace CoopHorseHitGame
