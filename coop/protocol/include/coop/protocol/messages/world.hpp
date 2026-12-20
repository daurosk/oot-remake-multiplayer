#pragma once

// World messages: time of day, grass, kept breaks and moves, signs, platforms, dungeon events.
// One area of messages.hpp (docs/protocol.md): include the areas a file reads; messages.hpp holds them all
// plus MessageType and the Message variant, so a new message rebuilds only its area's readers and the codec's.

#include <array>
#include <compare>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

#include "coop/protocol/messages/base.hpp"

namespace coop::protocol {

// TIME_OF_DAY (docs/time.md): a game's clock, in seconds since midnight.
// The host sends it about once a second; any player whose clock jumped (the
// Sun's Song, a night's sleep, an event) sends it with `jump`, and every game
// takes a jump at once. Relayed to everyone else.
inline constexpr std::uint32_t kSecondsPerDay = 86'400;
namespace time_of_day {
inline constexpr std::uint8_t jump = 1u << 0;
// clock-gate (protocol 25): the host's word only. The game's clock gate holds the host's clock (docs/time.md "Clock
// gate"): it stands for good, not for a time change or a room. Every guest holds its own clock to it.
inline constexpr std::uint8_t held = 1u << 1;
// Tests only (issue 385, the play-test bridge's settime; protocol 26): the sender opened its game's clock gate
// (docs/time.md "Clock gate") for a test set; a game that hears it opens its own, so its clock moves to the set time
// and runs.
inline constexpr std::uint8_t test_gate = 1u << 2;
inline constexpr std::uint8_t known = jump | held | test_gate;
}  // namespace time_of_day

struct TimeOfDay {
  std::uint8_t player_number = kPlayerSelf;  // 0 from a client, 1 to 16 relayed
  std::uint32_t seconds = 0;                 // 0 to kSecondsPerDay - 1
  std::uint8_t flags = 0;                    // time_of_day bits
  bool operator==(const TimeOfDay&) const = default;
};

// GRASS_CUT (docs/world.md, "Field grass"): one cut of the field grass the
// game's foliage module draws (no actor), as the game queued it: a sphere at
// position with radius, and for a sword, three points of the swing (NaN when
// the cut is a sphere only). flags is the game's byte, passed on unread.
// Every game in the same scene makes the same cut. Relayed to everyone else.
inline constexpr float kMaxGrassCutRadius = 100.0f;
// Cuts the server keeps for one scene, for a player who enters it later.
inline constexpr std::size_t kMaxGrassCuts = 512;

struct GrassCut {
  std::uint8_t player_number = kPlayerSelf;  // 0 from a client, 1 to 16 relayed
  std::string scene;                         // the sender's scene, not empty
  Vec3 position{};
  float radius = 0.0f;                       // above 0, at most kMaxGrassCutRadius
  std::uint8_t flags = 0;
  std::array<Vec3, 3> sweep{};               // each value finite or NaN
  bool operator==(const GrassCut& o) const;  // NaN equals NaN here
};

// WORLD_BREAK (docs/world.md, "Broken for everyone"): the placed breakable
// with this placement hash was broken in the sender's scene (a pot, a crate,
// a rock, a grass tuft, a cracked wall). The server keeps each scene's
// breaks while anyone is in it and sends them to a player who enters, so a
// pot broken before a player came is gone for that player too. With
// `restored` the game put the object back (a pot that respawns): the break
// is forgotten. `kept` a break that lasts (a small-key door's lock, which the
// opener's game saves): the server keeps it for the session, also while
// nobody is in the scene, and passes on a second player's break of it too
// (both opened it: one key is given back, docs/dungeon.md "Locked doors").
namespace world_break {
inline constexpr std::uint8_t restored = 1u << 0;
inline constexpr std::uint8_t kept = 1u << 1;
}  // namespace world_break
inline constexpr std::size_t kMaxWorldKept = 256;        // kept breaks per scene
inline constexpr std::size_t kMaxWorldKeptTotal = 2048;  // and in all (the game has 98 locks)
inline constexpr std::size_t kMaxWorldBreaks = 1024;  // kept per scene

struct WorldBreak {
  std::uint8_t player_number = kPlayerSelf;  // 0 from a client, 1 to 16 relayed
  std::string scene;                         // the sender's scene, not empty
  std::uint64_t hash = 0;                    // placement hash, not 0 and not ~0
  Vec3 position{};                           // where it was (finite)
  std::uint8_t flags = 0;                    // world_break bits
  bool operator==(const WorldBreak&) const = default;
};

// WORLD_MOVE: where the sender's game has a placed object it is moving (a
// push block, a pot or rock in Link's hands or in flight), about 20 a
// second while it moves. Unreliable, relayed to the sender's scene, not kept.
namespace world_move {
inline constexpr std::uint8_t carried = 1u << 0;  // in the mover's hands
}  // namespace world_move

struct WorldMove {
  std::uint8_t player_number = kPlayerSelf;
  std::string scene;
  std::uint64_t hash = 0;
  std::uint64_t time_us = 0;  // server time of the reading
  Vec3 position{};
  Quat rotation{0.0f, 0.0f, 0.0f, 1.0f};  // unit
  std::uint8_t flags = 0;                  // world_move bits
  bool operator==(const WorldMove&) const = default;
};

// WORLD_PLACE: the object has come to rest here after a move. Reliable; the
// server keeps the latest one of each object per scene (while anyone is in
// the scene) for a player who enters later.
inline constexpr std::size_t kMaxWorldPlaces = 256;  // kept per scene

struct WorldPlace {
  std::uint8_t player_number = kPlayerSelf;
  std::string scene;
  std::uint64_t hash = 0;
  Vec3 position{};
  Quat rotation{0.0f, 0.0f, 0.0f, 1.0f};
  bool operator==(const WorldPlace&) const = default;
};


// WORLD_HIT (docs/world.md, "Signs"): the sender's sword swing passed the
// placed object with this hash (a sign: its life never drops, the cut is
// made by the game's destruction of the pieces the sword met). Each other
// game gives its own copy the same hit, at the same place, through the
// game's own damage call. The server keeps the last kMaxWorldHitsPerObject
// of each object per scene for a player who enters later.
inline constexpr std::size_t kMaxWorldHitsPerObject = 4;
inline constexpr std::size_t kMaxWorldHitObjects = 128;  // per scene

struct WorldHit {
  std::uint8_t player_number = kPlayerSelf;
  std::string scene;
  std::uint64_t hash = 0;
  Vec3 at{};    // where the sword was (finite)
  Vec3 from{};  // where the player who swung stood (finite)
  bool operator==(const WorldHit&) const = default;
};

// SIGN_CUT (docs/world.md, "Signs: the cut words"): the words of a sign's
// components that the sender's own sword cut changed (the sign probe saw
// them), with their new values. A replayed hit gives the others' sign the
// hit reaction but not the cut, which the blade's contact makes: so the
// cut itself is written. A key is (2 + component table entry) << 32 | byte
// offset in that component (as SignProbe::Where), an entry below
// kSignCutEntries and an offset below kSignCutBytes, a multiple of 8. The
// server keeps the latest of each sign per scene for a player who enters
// later.
inline constexpr std::size_t kMaxSignCutWords = 48;
inline constexpr std::uint64_t kSignCutEntries = 0x60;  // table +0..+0x300
inline constexpr std::uint64_t kSignCutBytes = 0x200;   // of each component

struct SignWord {
  std::uint64_t key = 0;
  std::uint64_t value = 0;
  bool operator==(const SignWord&) const = default;
};

struct SignCut {
  std::uint8_t player_number = kPlayerSelf;
  std::string scene;
  std::uint64_t hash = 0;
  std::vector<SignWord> words;  // 1 to kMaxSignCutWords, keys as above
  bool operator==(const SignCut&) const = default;
};

struct PlatformTick {
  std::uint64_t hash = 0;  // the driver's placement hash
  // Where the word is: region << 32 | byte offset (a multiple of 4).
  // Region 0 the actor (offset under 0x600), 2 + n the component in table
  // entry n (under 0x200), kPlatformAsFrameRegion the AS slot 0 frame (offset 0), kPlatformWaveNodeRegion /
  // kPlatformRotateNodeRegion a word of the mover's GroundControl node (kPlatformNodeFrom .. kPlatformNodeTo).
  std::uint64_t key = 0;
  float value = 0.0f;
  float rate = 0.0f;   // per second, not 0
  float cycle = 0.0f;  // where it loops back; 0 when not seen
  bool operator==(const PlatformTick&) const = default;
};

struct PlatformClock {
  std::uint8_t player_number = kPlayerSelf;
  std::string scene;
  std::uint64_t server_time_us = 0;
  std::vector<PlatformTick> ticks;  // 1 to kMaxPlatformTicks, no hash twice
  bool operator==(const PlatformClock&) const = default;
};

// PLATFORM_COUNTER (protocol 10, branch platforms-b2): the looping pause
// counters (AI ExecuteGenericCounter nodes) of the platforms near the
// sender, each with the time since its last pause began, read at
// `server_time_us`. A game that has seen fewer starts of the same key
// shifts its own pause once to be in phase (docs/objects.md, "Moving
// platforms: the pause counters"). Channel 4, unreliable, every 3 s;
// relayed to the sender's scene, never kept.
inline constexpr std::size_t kMaxPlatformCounters = 32;
inline constexpr std::uint32_t kMinCounterPeriodUs = 100'000;

struct CounterTick {
  std::uint64_t key = 0;        // hash of the actor's placement, the pause's length and its place in the graph
  std::uint32_t period_us = 0;  // between two starts; at least kMinCounterPeriodUs
  std::uint32_t since_us = 0;   // since the last start
  std::uint32_t starts = 0;     // starts the sender has seen, at least 1
  bool operator==(const CounterTick&) const = default;
};

struct PlatformCounter {
  std::uint8_t player_number = kPlayerSelf;
  std::string scene;
  std::uint64_t server_time_us = 0;
  std::vector<CounterTick> ticks;  // 1 to kMaxPlatformCounters, no key twice
  bool operator==(const PlatformCounter&) const = default;
};

struct DungeonEvent {
  std::uint8_t player_number = kPlayerSelf;
  std::string scene;
  std::string name;  // the event's name, 1 to kMaxEventNameChars, no "HavePlayedEvent."
  bool operator==(const DungeonEvent&) const = default;
};

// DOOR_PLAY (design-door-open-seen-0142): a door the sender's Link opens or shuts now, by its placement hash and the
// AS command its door plays (the command name's hash, lichii/hook/coop_door_seen.h CommandHash). The other games in
// the sender's scene play that command on their own door of that placement, only over its rest. Relayed to the
// sender's scene by the server, never kept. No scene field: the server relays to the scene it has for the sender.
struct DoorPlay {
  std::uint8_t player_number = kPlayerSelf;
  std::uint64_t placement = 0;  // not 0 and not ~0 (a placed door)
  std::uint32_t command = 0;    // not 0
  bool operator==(const DoorPlay&) const = default;
};

// PICKUP_SHARE (595, design-shared-pickups-0143): the sender's Link really picked up a drop (a rupee, heart, magic jar
// or ammo) with the host rule "Item pickups: Shared" in force; every other game adds the drop's nominal amount to its
// own count of that kind, up to its own cap. Relayed to every other player by the server, never kept (a late joiner
// is owed nothing). Repeats are told apart by (sender, epoch, seq): the epoch is random per connection of the sender.
inline constexpr std::uint8_t kPickupShareKinds = 9;        // rupee, life, magic, arrow, seed, stick, nut, bomb, bombchu
inline constexpr std::uint16_t kMaxPickupShareAmount = 1000;  // the most one message gives (a wallet's worth)
struct PickupShare {
  std::uint8_t player_number = kPlayerSelf;  // 0 from a client, 1 to 16 relayed (the taker)
  std::uint32_t epoch = 0;                    // the sender's connection; not 0
  std::uint32_t seq = 0;                      // + 1 per message of that connection
  std::uint8_t kind = 0;                      // below kPickupShareKinds (CoopPickupShare::Kind)
  std::uint16_t amount = 1;                   // 1 to kMaxPickupShareAmount
  bool operator==(const PickupShare&) const = default;
};

// STORY_END (365, design-story-skip-together-0142, no protocol bump): a shared
// story cutscene the sender's game started (and sent as DUNGEON_EVENT) is over
// in the sender's game, played out or skipped. A game that joined that
// cutscene from the sender and still runs it skips the rest of its own with
// the game's own skip (docs/scenes.md, "Skip together"). `name` is
// flag_hash of the name the start was sent by. Relayed to the others in the
// sender's scene, never kept. An older game or server skips the type.
namespace story_end {
inline constexpr std::uint8_t skipped = 1;  // the sender's game skipped it (not yet set: phase 1 sends 0)
}  // namespace story_end
struct StoryEnd {
  std::uint8_t player_number = kPlayerSelf;  // 0 from a client, 1 to 16 relayed
  std::uint32_t name = 0;                    // flag_hash of the story name or setting; not 0
  std::uint8_t bits = 0;                     // story_end::skipped; other bits refused
  bool operator==(const StoryEnd&) const = default;
};

// SWITCH_STATE (room-objects; docs/protocol.md, "Switch states"): one of the sender's room switches (a timed step, eye
// or hit switch whose output a room object reads) turned an output plug on or off by its own player's press. A game in
// the same scene holds the same plug on its own switch while the sender's is on, so its own timers, gates and movers
// run (lichii/hook/coop_switch_share.h). Reliable, relayed to the sender's scene, never kept; sent again every 2 s
// while on, so a player who comes in late gets it.
inline constexpr std::size_t kMaxSwitchNameChars = 64;

struct SwitchState {
  std::uint8_t player_number = kPlayerSelf;
  std::string scene;
  std::string name;        // the switch's actor name, 1 to kMaxSwitchNameChars
  Vec3 place{};            // its placement (the romfs's), finite
  std::uint32_t plug = 0;  // Murmur3 of the output plug's name (OnState, OffState, FirstOn, ...), not 0
  bool on = false;
  bool operator==(const SwitchState&) const = default;
};

}  // namespace coop::protocol
