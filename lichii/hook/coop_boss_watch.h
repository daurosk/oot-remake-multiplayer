// SPDX-License-Identifier: GPL-3.0-or-later
//
// bsc-watch (design-boss-sync-complete phase 1): a read-only watch on every boss we show as a COPY of another
// player's. Each walk it compares what our game's copy shows with its owner's newest word, four kinds:
//   anim  - the copy's animation (AS slot 0, LOD suffix off) and the owner's newest sample's;
//   verb  - the copy's brain verb as its BSA reads (CoopBossNative's step reads it anyway) and the owner's;
//   life  - the copy's life as last read and the owner's from its samples (KeepBossLives);
//   parts - the boss's parts alive here and alive by their owners' word.
// A difference counts as a drift only after kDriftUs of it unbroken (lag never prints), not within kGraceUs of the
// object becoming a copy or changing owner, and not in an event (ours, the boss's or its owner's) and kEventAfterUs
// after. Each kind prints at most once per kSayEveryUs per boss; at the fight's end (its death, or it left our walk)
// one summary line says how many drifts of each kind it had and the worst. A boss we own (solo, the host of the
// fight) never gets a tally: no copy, no work, no line. Nothing here reads or writes game memory; the hook gives it
// what Sync and the native table already keep.
#pragma once

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <map>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace CoopBossWatch {

inline constexpr std::uint64_t kDriftUs = 1'500'000;       // a difference this long unbroken is a drift
inline constexpr std::uint64_t kGraceUs = 3'000'000;       // after becoming a copy, or a hand-over
inline constexpr std::uint64_t kEventAfterUs = 2'000'000;  // after an event ends (events run per game)
inline constexpr std::uint64_t kSayEveryUs = 10'000'000;   // one drift line per kind per boss at most this often
inline constexpr std::size_t kMaxWatched = 32;             // tallies held at once (a boss room has a few)
// bsc-scenes-ledger (phase 2): a death's end line waits this long at most for our game's death event and fight end.
inline constexpr std::uint64_t kSceneWaitUs = 60'000'000;

enum class Kind : std::uint8_t { anim, verb, life, parts };
inline constexpr std::size_t kKinds = 4;
const char* KindName(Kind kind);

// One boss root (or own-owner part) of a walk, ours or a copy.
struct Read {
    std::uint64_t key = 0;   // its actor address in our game
    std::string actor;       // the game's actor name
    std::uint8_t owner = 0;  // its owner's player number (0: not known)
    bool copy = false;       // another player's (its owner is not us)
    bool event = false;      // bound to an event here or in its owner's game
    bool dead = false;       // its death is said (the owner's life 0, or its owner's remove "dead")
    std::optional<std::string> anim_ours, anim_owner;
    std::optional<std::int32_t> verb_ours, verb_owner;
    std::optional<std::int32_t> life_ours, life_owner;
    std::optional<std::int32_t> parts_ours, parts_owner;
    // bsc-scenes-ledger: the fight it belongs to, as BOSS_SCENE's boss index (nothing: not known; no scene fields).
    std::optional<std::uint8_t> fight;
};

// bsc-scenes-ledger: our game's own scenes of one fight, by BOSS_SCENE's boss index (Step's `scenes`).
struct Scenes {
    bool intro = false;   // our game ran its intro event
    bool outro = false;   // our game ran its death event
    bool beaten = false;  // its fight ended here (our BOSS_ROOM defeated)
};

class Watch {
public:
    // One walk at `now_us` (server time): `reads` holds every boss of the walk (a boss missing from it has left
    // our walk), `our_event`: our Link is in an event. Returns the lines to log ("boss watch: ...").
    // bsc-scenes-ledger: `scenes` by boss index (empty: none known). A tally whose Read names a fight in it ends with
    // " intro=yes|no outro=yes|no beaten=yes|no" (each once seen stays yes), and its death's end line waits until
    // our game ran the death and ended the fight there, or kSceneWaitUs, even once the boss left our walk.
    std::vector<std::string> Step(std::uint64_t now_us, bool our_event, std::span<const Read> reads,
                                  std::span<const Scenes> scenes = {});
    // A save loaded, or the session ended: every tally dropped, no line.
    void Forget() { tallies_.clear(); }
    std::size_t Watched() const { return tallies_.size(); }

private:
    struct Run {
        std::uint64_t since = 0;  // the difference began (0: none now)
        bool counted = false;     // this run was counted as a drift
    };
    struct Tally {
        std::string actor;
        std::uint8_t owner = 0;
        bool copy = true;
        std::uint64_t grace_until = 0;
        std::uint64_t event_until = 0;
        std::array<Run, kKinds> runs{};
        std::array<std::uint32_t, kKinds> counts{};
        std::array<std::uint64_t, kKinds> said_at{};  // last drift line (0: none)
        std::optional<Kind> worst;
        std::uint64_t worst_us = 0;
        std::optional<std::uint8_t> fight;  // bsc-scenes-ledger
        Scenes scenes{};                   // as seen so far (each stays true)
        std::uint64_t died_at = 0;         // its death seen; its end line waits (0: alive)
    };
    static std::string EndLine(const Tally& t, const char* why);
    static std::string ScenesText(const Tally& t);
    std::map<std::uint64_t, Tally> tallies_;
};

// ---- design-boss-target-steer-0142 phase 0 (proof N1-N3): the boss aim watch -----------------------------------
// Read-only, on the boss OWNER's game only (a boss of ours in a shared walk: never solo, never a copy): each calc
// frame the hook reads the boss's Target slot 0 (who its AI goes at now) and, once a second per boss, logs one
// "boss aim:" line: who slot 0 names (our Link, player N's real-Player copy, player N's pack puppet, another actor,
// nothing), the slot's raw words (N1), how often its actor changed and how often the game set it again (N3), and the
// hits of the boss on another player's body in our game (N2, AimContacts below). At the fight's end (the boss left
// our owned list) one summary line. Nothing is written; no slot is set (phase 1 sets).
namespace aim_addr {
// N1, read from dump/main.plain (capstone; main+X): the node QueryTargetGetTargetInfoActor (vtable main+0x4aef2f8,
// run slot 39 main+0x2aee610) reads slot = [[actor+0x270]+0x418] + 0x28 + n*0x130 and answers only when the u8 at
// slot+0x12a is 2 (an actor target). The actor is the game's ActorLink at slot+0x08 (as the Navi slot's,
// CoopNaviPos::addr::kSlotActorId): its record at slot+0x10, its generation (u32, -1 none) at slot+0x18; the record
// names the actor at +0x40 while its +0x48 equals that generation (main+0x9df6c0's own check; coop_lift_player.h
// third_hold's kRecordActor / kRecordGeneration). Its outputs bind (slot 28, main+0x59ce20, in order):
// FrameTimeSinceLastUpdate = f32 slot+0xc8, FrameTimeSinceTargetSet = f32 slot+0x124, Affinity = u8 slot+0xdf.
inline constexpr std::uint64_t kActorComponents = 0x270;
inline constexpr std::uint64_t kComponentTarget = 0x418;  // CoopBrainState::addr::kComponentTarget
inline constexpr std::uint64_t kSlots = 0x28;
inline constexpr std::uint64_t kSlotSize = 0x130;
inline constexpr std::uint64_t kSlotLinkRecord = 0x10;      // u64: the ActorLink's record
inline constexpr std::uint64_t kSlotLinkGeneration = 0x18;  // u32: its generation (-1: none)
inline constexpr std::uint64_t kSlotAffiliation = 0xdf;     // u8 (3 Player, 1 Enemy: CoopNaviPos)
inline constexpr std::uint64_t kSlotFlags = 0x120;          // u32 (bit 1: a place, CoopBrainState)
inline constexpr std::uint64_t kSlotSinceSet = 0x124;       // f32 FrameTimeSinceTargetSet
inline constexpr std::uint64_t kSlotKind = 0x12a;           // u8: 2 an actor target
inline constexpr std::uint8_t kKindActor = 2;
inline constexpr std::uint64_t kRecordActor = 0x40;
inline constexpr std::uint64_t kRecordGeneration = 0x48;
// The game's own calls that put an actor in a slot (named for phase 1; nothing here calls them):
// - main+0x9dfe50 (slot*, const slot* src): the run of OneShotTargetSetTargetInfoByPtr (main+0x2953cf0) calls it
//   with slot = main+0x2ec2720(component, TargetSlot) and src = the node's TargetInfoPtr; it clears the slot and,
//   for a src of kind 2, tail-calls main+0x9df6c0 (slot, src), the copy of src's ActorLink (bound only while the
//   src record's generation still holds).
// - main+0x88eb10 (slot*, perceive data*, options*): the run of OneShotTargetSetFromPerceptionID (main+0x2952ca0),
//   the perceive data of one emitter id from the actor's Perception ([actor+0x270]+0x330, sense list +0x40, by
//   main+0xa011a0). The perception path is the AI's own choice of a seen target.
inline constexpr std::uint64_t kSetFromTargetInfo = 0x9dfe50;
inline constexpr std::uint64_t kSetActorFromTargetInfo = 0x9df6c0;
inline constexpr std::uint64_t kSetFromPerceiveData = 0x88eb10;
}  // namespace aim_addr

inline constexpr std::uint64_t kAimSayEveryUs = 1'000'000;  // one line per boss per second
inline constexpr std::uint32_t kAimContactLines = 16;       // each contact said up to this many per boss, then 2^n

enum class AimWho : std::uint8_t { none, ours, copy, puppet, other };
inline constexpr std::size_t kAimWhos = 5;
const char* AimWhoName(AimWho who);

// Another player's body in our game: their real-Player copy (`real`) or their pack puppet / _Pvp donor.
struct AimBody {
    std::uint64_t actor = 0;
    std::uint64_t life = 0;  // its Life component ([[actor+0x270]+0x2b8]; 0 none)
    std::uint8_t player = 0;
    bool real = false;
};
// Who `target` is: our Link, one of `bodies` (its player in `player`), another actor, or none (0).
AimWho Classify(std::uint64_t target, std::uint64_t our_link, std::span<const AimBody> bodies, std::uint8_t* player);

// One owned boss's slot 0 in one frame.
struct AimRead {
    std::uint64_t key = 0;  // the boss's actor
    std::string actor;      // its name
    std::uint8_t kind = 0;
    std::uint8_t affiliation = 0;
    std::uint32_t flags = 0;
    std::uint64_t record = 0;
    std::uint32_t generation = 0xffffffffu;
    std::uint64_t target = 0;  // the actor the link names now (0: none / not kind 2 / generation gone)
    float since_set = 0.0f;
    AimWho who = AimWho::none;
    std::uint8_t player = 0;  // who copy/puppet: their number
};
// A hit of an owned boss (or own-owner part) on another player's body in our game (the Life step's record).
struct AimContact {
    std::uint64_t boss = 0;  // the attacker the game names
    std::uint8_t player = 0;
    bool real = false;
    std::int32_t sum = 0;  // the step's damage sum (0: no life taken)
};

class AimWatch {
public:
    // One frame at `now_us` (steady): every owned boss's slot 0 (a boss missing has left: its end line), and the
    // contacts the Life step noted since. Returns the lines ("boss aim: ...").
    std::vector<std::string> Step(std::uint64_t now_us, std::span<const AimRead> reads,
                                  std::span<const AimContact> contacts);
    void Forget() { tallies_.clear(); }
    std::size_t Watched() const { return tallies_.size(); }

private:
    struct Tally {
        std::string actor;
        std::uint64_t since = 0;
        std::uint64_t next_say = 0;
        bool seen = false;
        std::uint64_t target = 0;
        float since_set = 0.0f;
        std::uint32_t frames = 0;
        std::array<std::uint32_t, kAimWhos> by_who{};
        std::uint32_t changes = 0, sets = 0, contacts = 0;
        std::uint32_t changes_s = 0, sets_s = 0, contacts_s = 0;  // since the last line
        std::map<std::uint8_t, std::uint32_t> real_hits, puppet_hits;
    };
    static std::string EndLine(const Tally& t, std::uint64_t now_us);
    std::map<std::uint64_t, Tally> tallies_;
};

// The Life step's side (N2): the bodies of other players and the owned bosses, published by the calc thread each
// frame; the game thread's Life step asks Holds(life) (lock-free; false with nothing published: solo, no copy, no
// boss of ours) and Notes a step that took a new hit record. Take() hands the contacts to the next frame.
class AimContacts {
public:
    static constexpr std::size_t kBodies = 24;
    static constexpr std::size_t kBosses = 16;
    static constexpr std::size_t kQueue = 64;
    void Publish(std::span<const AimBody> bodies, std::span<const std::uint64_t> bosses);
    bool Holds(std::uint64_t life) const;
    // `print`: the step's record fingerprint (one hit is noted once); `attacker`: the actor the record names.
    void Note(std::uint64_t life, std::uint64_t print, std::uint64_t attacker, std::int32_t sum);
    std::vector<AimContact> Take();

private:
    struct Body {
        std::atomic<std::uint64_t> life{0};
        std::atomic<std::uint8_t> player{0};
        std::atomic<bool> real{false};
        std::atomic<std::uint64_t> print{0};
    };
    std::array<Body, kBodies> bodies_{};
    std::array<std::atomic<std::uint64_t>, kBosses> bosses_{};
    std::mutex mutex_;
    std::vector<AimContact> queue_;
};
AimContacts& TheAimContacts();

} // namespace CoopBossWatch
