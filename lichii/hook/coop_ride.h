// SPDX-License-Identifier: GPL-3.0-or-later
//
// Issue 199: a player riding Epona stays seen by the others, on a horse.
//
// Before, a remote rider's puppet was parked out of sight (cutscene-hide,
// coop/host/scene.hpp), because the other game has no horse for it to sit
// on. Now the puppet shows in its riding animation (Visibility::ride) and a
// copy of the horse is drawn under it:
//
// - The rider's game (Rider): while its own Link's command names a horse
//   (coop::host::activity_of), it finds the nearest Animal_Epona_Adult on the
//   actor list and sends PLAYER_RIDE about 30 times a second: the horse's
//   place and turn in the rider's own frame (so the copy turns and moves
//   with the puppet, whatever the network delay), and the horse's AS slot 0.
//   When the rider gets off it sends riding off a few times.
// - The other games (Rides): for each remote whose puppet is live and who
//   rides (fresh PLAYER_RIDE, Visibility::ride), one copy of the horse at the
//   puppet's place, made by CoopSpawn's director as the stand-in
//   CoopRide_Epona (the horse's model and animations, built by
//   tools/puppet_pack; never the game's own horse, which has AI). Getting
//   off, leaving, a stale ride or the puppet going: the copy is deleted.
// - No stand-in in the pack (an old pack) or no horse found: the puppet still
//   shows in its riding pose where the rider is (never invisible).
//
// epona-sync (protocol 18): every player has their own Epona, seen by the
// others also while nobody rides her. A game that has won her (Get_Epona
// Complete: the only Animal_Epona_Adult it then has is the one its own player
// called with her song) sends her as a free horse (kRideFree: her place and
// turn in the world) while she is on its actor list and its Link is on foot.
// The others draw the same copy there, and keep that one copy (one key) when
// the player gets on or off, so the horse never blinks. A game that has not
// won her sends only while it rides (the ranch's Epona is every game's own
// placement: a free copy of it would stand inside the real one).
//
// Rider and Rides need no emulator code (tests/lichii/ride_test.cpp); the
// glue at the end of coop_ride.cpp is built into the emulator only.

#pragma once

#include <cstdint>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "coop/protocol/messages/player.hpp"
#include "coop_pose.h"
#include "coop_puppet.h"
#include "coop_spawn.h"

namespace coop::host {
class Session;
}
namespace Core {
class System;
}

namespace CoopRide {

using Vec3 = CoopPuppet::Vec3;
using Mat3 = CoopPuppet::Mat3;
using Quat = CoopPuppet::Quat;

// The horse a player rides and its copy's pack (tools/puppet_pack STAND_INS).
inline constexpr std::string_view kHorse = "Animal_Epona_Adult";
inline constexpr std::string_view kHorseStandIn = "CoopRide_Epona";
bool IsHorse(std::string_view actor_name);

// design-epona-native-seat-0144 (coord reports/design-epona-native-seat-0144.md), behind LICHII_COOP_HORSE_SEAT
// (default off until dauro's OK: then the stand-in above). On: the copy of another player's horse is the game's own
// Animal_Epona_Adult (CoopSpawn::Copy::real), its brain held from its first frame (coop_hold.h: no horse AI node runs
// on it), placed from the rider's PLAYER_RIDE; it is never ours: our scans leave it out (Glue's walk, so the Rider and
// OurEponaOut / CoopHorseCall's rescue never take it for our Epona), and a horse manager link to it (read guard,
// coop_horse_call.h) deletes it. Read once (env), any thread.
bool HorseSeatOn();
struct HorseSeen;
// The horse copies among the spawn director's live copies (Director::Live: key to actor): ride keys with an actor.
std::vector<std::uint64_t> CopyHorses(const std::map<std::uint64_t, std::uint64_t>& live);
// Our walk's horses with the copies left out (a copy within Rider::kNear is never our horse).
void DropCopies(std::vector<HorseSeen>& horses, const std::vector<std::uint64_t>& copies);
// Any thread: the horse copies' actors as the last Frame saw them (empty: none, or the switch off), and whether
// `actor` is one. Set by Frame (SetCopyHorseActors: tests too).
void SetCopyHorseActors(std::vector<std::uint64_t> actors);
std::vector<std::uint64_t> CopyHorseActors();
bool IsCopyHorse(std::uint64_t actor);
// Any thread: a copy the horse manager links (read guard (c)): the next Frame deletes it (Rides::Refuse).
// design-epona-p4-fail-0144 P2: `unlockable`: one whose ride prompt would not switch off (NoRidePrompt gave up).
void RefuseCopyHorse(std::uint64_t actor, bool unlockable = false);
struct RefusedHorse {
    std::uint64_t actor = 0;
    bool unlockable = false;
};
std::vector<RefusedHorse> TakeRefusedCopyHorses();

// design-epona-p4-fail-0144 P2 (fault 3; acts only with the seat switch, whose copies are the game's own Epona): the
// hold stops her AI, but her AttentionSender still offers our Link 'Ride', 'Ride2', 'JumpRide', so we could mount
// another player's copy. Each copy's sender gets our reason bit through the game's valid switch (main+0x6b9890,
// sender, reason, 0: CoopPvpNative::CopyAim's call), which turns every client off; the game's own by-name 'on' (at a
// rider's get-off) returns at once while a reason is set. Pure: the glue (coop_objects.cpp PvpShieldCaller) reads
// each copy's sender and reasons, makes the call, and refuses a given-up copy (RefuseCopyHorse: not kept).
class NoRidePrompt {
public:
    static constexpr std::uint32_t kReason = 31;  // CoopPvpNative::kAimReason (static_assert in the glue)
    static constexpr unsigned kTries = 3;         // calls for one copy before it is given up
    struct Copy {
        std::uint8_t number = 0;  // the player whose horse she is
        std::uint64_t actor = 0;
        std::uint64_t sender = 0;
        std::uint32_t reasons = 0;  // the sender's reasons as read this frame
    };
    struct Step {
        std::optional<Copy> call;            // switch this one off now: (sender, kReason, 0)
        std::vector<std::string> lines;      // said once per copy
        std::vector<std::string> warnings;   // given up
        std::vector<std::uint64_t> refuse;   // given-up copies' actors (RefuseCopyHorse)
    };
    // Each frame: the horse copies live now (none: nothing is read or called).
    Step Frame(const std::vector<Copy>& copies);
    // The call chosen by Frame was made.
    void Called(const Copy& c) { ++tries_[c.actor]; }

private:
    std::map<std::uint64_t, unsigned> tries_;  // actor -> calls made while our bit stayed clear
    std::map<std::uint64_t, bool> done_;       // actor -> said (true: switched off, false: given up)
};

// The turn and place of `what` in the frame of `frame` (rows, as the actor
// holds its matrix), and back. Exact inverses for a proper rotation `frame`.
Mat3 Relative(const Mat3& frame, const Mat3& what);
Mat3 Absolute(const Mat3& frame, const Mat3& relative);
Vec3 ToFrame(const Mat3& frame, const Vec3& world_offset);
Vec3 FromFrame(const Mat3& frame, const Vec3& local_offset);

// A horse on our actor list.
struct HorseSeen {
    std::uint64_t address = 0;
    Vec3 position{};
    Mat3 rotation{1, 0, 0, 0, 1, 0, 0, 0, 1};
    std::optional<coop::protocol::Animation> animation;
};

// Our side: what to send.
class Rider {
public:
    static constexpr std::uint64_t kEveryUs = 33'000;  // 30 a second
    static constexpr float kNear = 4.0f;               // the horse under us, metres
    static constexpr int kOffSends = 3;                // riding off, sent this many times
    // Our own Epona with nobody on her: looked for this often while she is
    // not on the list, sent this often while she stands still (under
    // Rides::kStaleUs, with room for a lost one), and given up this long
    // after she was last seen (one missed read is not her leaving).
    static constexpr std::uint64_t kSeekEveryUs = 500'000;
    static constexpr std::uint64_t kIdleEveryUs = 150'000;
    static constexpr std::uint64_t kGoneUs = 400'000;
    static constexpr float kStillM = 0.01f;

    // Each frame. `riding`: our command names a horse. `rotation` unset:
    // identity. `own`: this game has won Epona, so the Epona on its list is
    // sent while nobody rides her too. Returns the message to send now, if any.
    std::optional<coop::protocol::PlayerRide> Tick(bool riding, const std::optional<Vec3>& position,
                                                   const std::optional<Quat>& rotation,
                                                   const std::vector<HorseSeen>& horses,
                                                   std::uint64_t now_us, bool own = false);
    // Whether a walk for horses is needed this frame (riding, our own Epona
    // to look for or follow, or off to send).
    bool Wants(bool riding, std::uint64_t now_us, bool own = false) const;
    bool Riding() const { return riding_; }
    bool Free() const { return free_; }  // our Epona is sent with nobody on her
    // The horse we last sent (0 none), for the log.
    std::uint64_t Horse() const { return horse_; }
    void Reset();

private:
    bool riding_ = false;
    int off_left_ = 0;
    std::uint64_t last_us_ = 0;   // last sent
    std::uint64_t tried_us_ = 0;  // last Tick (Wants: a walk at most kEveryUs apart)
    std::uint64_t horse_ = 0;
    bool free_ = false;
    std::uint64_t seek_us_ = 0;  // last walk made for our own Epona on foot
    Vec3 sent_place_{};          // where she was when last sent free
};

// What the others' games draw.
class Rides {
public:
    // A ride not heard of for this long is over (riding off can be lost: the
    // samples channel is unreliable).
    static constexpr std::uint64_t kStaleUs = 600'000;
    static constexpr std::uint64_t kKeyBit = 1ull << 61;  // CoopSpawn::Director::SetRides

    // Network thread.
    void Receive(const coop::protocol::PlayerRide& ride, std::uint64_t now_us);
    void Forget(std::uint8_t number);  // the player left
    // anim-sync-all P3: player `number`'s last PLAYER_RIDE flags (kRideRiding, kRideFree), 0 when off or stale.
    std::uint8_t FlagsOf(std::uint8_t number, std::uint64_t now_us);

    // Present thread. `remotes`: CoopPuppet::Collect, as the puppets plan.
    // `live_puppets`: CoopPuppet::LivePuppets (bit n: puppet n is live and
    // not parked). One copy per remote who rides here and whose puppet is
    // live, at the puppet's place; or, for a free horse (kRideFree), at the
    // place its owner's game gave (their puppet need not be live). A remote
    // whose command names a horse and whose game sent no ride under kStaleUs
    // gets one at the seat (Seat) under their puppet. One key for a player's horse while she is shown here, across
    // getting on and off; a new key each time she is shown again (design-epona-p4-fail-0144 P1: the watcher's
    // scene change or cutscene, not only the rider's new ride).
    std::vector<CoopSpawn::Copy> Plan(const std::optional<std::string>& scene, bool local_event,
                                      const std::vector<CoopPuppet::Remote>& remotes,
                                      std::uint32_t live_puppets, std::uint64_t now_us);

    // For the log: a line for each rider that started or stopped showing on a
    // horse since the last call ("P2 rides Animal_Epona_Adult", "P2 off the horse").
    std::vector<std::string> Changes();
    // fix-epona-ride-sync-0144: for the log, what was heard since the last call (any thread): each player's first
    // PLAYER_RIDE and each change of riding / free / off ("heard P2: riding Animal_Epona_Adult").
    std::vector<std::string> Heard();

    // fix-epona-ride-sync-0144: the seat, a rider's horse in their Link's frame (PLAYER_RIDE's offset), for a
    // rider whose game sends no ride (Plan: their command names a horse, no PLAYER_RIDE under kStaleUs): our own
    // when we ride (Glue), else the last one heard from any rider, else kSeat (owner log 12-14: a rider's puppet at
    // y 151.8 over the horses standing at y 150.1 there). Any thread.
    static constexpr Vec3 kSeat{0.0f, -1.7f, 0.0f};
    void SetSeat(const Vec3& offset);
    Vec3 Seat();

    // design-epona-native-seat-0144 P1 (HorseSeatOn): each copy is the game's own horse (Copy::real, setter: her
    // physics takes the place written), not the pack's stand-in. Present thread.
    void SetNative(bool on) { native_ = on; }
    bool Native() const { return native_; }
    // design-epona-p4-fail-0144 P3 (c): with the seat on, bit n while player n is shown by their real Player
    // (CoopPuppet::HorseSeatPlayers), which has a Rider: only their copy is the game's own horse. A player shown by a
    // pack puppet (no Rider) keeps the stand-in. A change gives a new copy, never under a bound seat. Before Plan.
    void SetSeatPlayers(std::uint32_t players) { seat_players_ = players; }
    // Whether this copy key was planned as the stand-in while the seat is on (it is no horse of the game's: not held,
    // no ride prompt to switch off, no seat). Present thread.
    bool StandInKey(std::uint64_t key) const { return stand_in_keys_.count(key) != 0; }
    // Read guard: player `number`'s copy was linked by the horse manager: deleted, and not made again for this
    // mount (their next ride, a new key, may be). Present thread.
    void Refuse(std::uint8_t number);
    // The name the log gives a copy: the stand-in's, or the game's own horse.
    static std::string CopyName(bool real);
    // design-epona-native-seat-0144 P3: bit n while player n's Link copy is seated on their horse copy
    // (CoopPuppet::HorseSeated: mounting, riding or getting off). Plan keeps that copy where it was last drawn, same
    // key, after their ride is over (off, stale, left, elsewhere, our cutscene) until the seat lets it go: never a
    // delete under a pending or riding Rider. Present thread, before Plan.
    void SetSeated(std::uint32_t seated) { seated_ = seated; }
    // After Plan: the key of each player's copy that is ridden now (riding, or at the seat with no PLAYER_RIDE):
    // the horse their Link copy is seated on (CoopPuppet::SetHorseRideHost). Not a free, got-off or kept one.
    const std::map<std::uint8_t, std::uint64_t>& RiddenKeys() const { return ridden_keys_; }

    // build-sync-epona-0144 P1: a free horse copy (nobody on her) is not put at each heard place in 30-a-second steps.
    // It glides: taken forward by her heard speed (at most kAheadMaxUs), closing the rest with a short ease (kGlideTauUs),
    // and starting from where the copy was last drawn, so a rider getting off leaves her where she stood under them
    // (owner 12-14: "Epona separate"). Drifted past kPutBackM from her owner's place: put back there at once (logged).
    static constexpr float kPutBackM = 4.0f;
    static constexpr std::uint64_t kAheadMaxUs = 150'000;
    static constexpr float kGlideTauUs = 80'000.0f;
    static constexpr float kMaxSpeed = 30.0f;  // metres a second: a faster heard move is a jump, no speed taken
    // build-sync-epona-0144 P2: a rider whose game still says riding while their own command has been on foot this
    // long has got off: the copy stays standing where it was last drawn (their game's off or free then takes it).
    static constexpr std::uint64_t kGetOffUs = 1'000'000;

private:
    struct Ride {
        coop::protocol::PlayerRide message;
        std::uint64_t at_us = 0;
        std::uint32_t mount = 0;  // goes up with each new ride: a new copy key
        Vec3 velocity{};          // a free horse's, from her last two free places (metres a second)
    };
    // build-sync-epona-0144 P1/P2: where each player's copy was last drawn (present thread).
    struct Drawn {
        Vec3 position{};
        Mat3 rotation{1, 0, 0, 0, 1, 0, 0, 0, 1};
        std::uint64_t at_us = 0;
        std::uint64_t key = 0;     // P3: the copy's key (a kept copy keeps it)
        std::string actor;         // P3: the copy's actor
        bool real = false;         // P3: the game's own horse (a kept copy stays what it is)
    };
    std::map<std::uint8_t, Drawn> drawn_;
    std::map<std::uint8_t, std::uint64_t> afoot_since_;  // riding heard, their command on foot since (present thread)
    static constexpr std::uint8_t kShownOff = 0x40;      // P2: got off on their screen, their game still says riding
    std::mutex mutex_;
    std::map<std::uint8_t, Ride> rides_;  // guarded
    // present thread: kRideRiding, kRideFree or kShownSeat (a horse at the seat, their game sending none)
    std::map<std::uint8_t, std::uint8_t> shown_;
    static constexpr std::uint8_t kShownSeat = 0x80;
    std::vector<std::string> changes_;    // present thread
    std::vector<std::string> heard_;      // guarded
    Vec3 seat_ = kSeat;                   // guarded
    bool native_ = false;                 // P1: copies are the game's own horse
    std::uint32_t seated_ = 0;            // P3: SetSeated (present thread)
    std::uint32_t seat_players_ = ~0u;    // P3: SetSeatPlayers (present thread; unset: every player)
    std::set<std::uint64_t> stand_in_keys_;  // P3: StandInKey (present thread)
    std::map<std::uint8_t, std::uint64_t> ridden_keys_;  // P3: RiddenKeys (present thread)
    static constexpr std::uint8_t kShownKept = 0x20;     // P3: kept for a seat that has not let go yet
    std::map<std::uint8_t, std::uint32_t> refused_;  // present thread: number -> mount not made again
    // design-epona-p4-fail-0144 P1: each player's copy key serial (low 32 bits), and the mount it was given for.
    // Never reset (Forget too): a key the Director has spent is never planned again. Present thread.
    struct Serial {
        std::uint32_t serial = 0;
        std::uint32_t mount = 0;
        bool real = false;
    };
    std::map<std::uint8_t, Serial> serials_;
};

// anim-sync-all P1 (coord reports/design-anim-sync-all.md): the horse copies the spawn director has live
// (Director::Live: key to actor) as pose targets. Each player's copy takes that player's poses of her skeleton
// (CoopPose::WriteCopies), and its AS command (Copy::animation) is played only while they do not drive it
// (CoopPose::DrivesCopyActor). The rider's game sends its Epona as a pose source while it sends PLAYER_RIDE.
std::vector<CoopPose::CopyTarget> PoseTargets(const std::map<std::uint64_t, std::uint64_t>& live);

// The hook (emulator only): CoopHook's frame, after CoopPuppet::Publish.
// `own_animation`: our Link's AS command (PlayerReading::animation).
void Frame(Core::System& system, std::uint64_t main_base, coop::host::Session* session,
           const std::optional<std::string>& scene, bool local_event,
           const std::optional<Vec3>& own_position, const std::optional<Quat>& own_rotation,
           const std::optional<coop::protocol::Animation>& own_animation,
           std::uint64_t server_now_us, const std::function<bool()>& owns_epona = {});
void OnEvent(const coop::net::Event& event);

// Whether our Link rides now: his main AS command is a horse one (coop::host::activity_of, the same read Frame sends
// PLAYER_RIDE by), as the last Frame saw it. Any thread (the play-test state). None: no Frame yet, no session (solo:
// the state reads CoopObjects::SoloLinkRiding), no animation read in the last one, or the ride module is off
// (LICHII_COOP_RIDE=0).
std::optional<bool> WeRide();

// build-sync-epona-0144 P3 (coop_horse_call.h rescue): whether our own Epona is on our live actor list (the walk Frame
// sends her by: riding her, or her free place). None: no session, the ride module off, or Epona not won in this game.
// Any thread.
std::optional<bool> OurEponaOut();

} // namespace CoopRide
