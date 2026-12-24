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
// after. Each kind prints at most once per kSayEveryUs per boss (only a Watch made with drift_lines: the hook's
// prints none since bsc-scenes-fix-close-0144); at the fight's end (its death, or it left our walk)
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
#include <string_view>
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
// bsc-scenes-fix-close-0144: a fight's boss gone from our walk alive waits this long for its death to begin here
// (our copy is let go as its owner's death starts, often before our walk reads it dead: reports 892, 1b38be80,
// fa5fc253 said "end left" of a boss whose death then ran here); begun: its end line is a death's, else "left".
inline constexpr std::uint64_t kGoneWaitUs = 10'000'000;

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
    // rca-lizalfos-end-died-verb-drift-0144: every time the native table put this copy's brain verb back to its
    // owner's (CoopBossNative's drift rule, kDriftSteps; nothing: not known). A verb drift ended by a put-back is the
    // copy's own change no wrap held; one with none is the owner's change arriving late.
    std::optional<std::uint32_t> verb_put_backs;
    std::optional<std::int32_t> life_ours, life_owner;
    std::optional<std::int32_t> parts_ours, parts_owner;
    // fix-boss-owner-fight-0151: a boss of ours: its own attack sequence as our walk read it (the one its samples send;
    // nothing: not read, or a copy). The aim steer writes no new target while it is true (CoopBossAim::TargetGate).
    std::optional<bool> attacking;
    // bsc-scenes-ledger: the fight it belongs to, as BOSS_SCENE's boss index (nothing: not known; no scene fields).
    std::optional<std::uint8_t> fight;
};

// bsc-scenes-ledger: our game's own scenes of one fight, by BOSS_SCENE's boss index (Step's `scenes`).
struct Scenes {
    bool intro = false;   // our game ran its intro event
    bool outro = false;   // our game ran its death event
    bool beaten = false;  // its fight ended here (our BOSS_ROOM defeated)
    // bsc-scenes-fix-close-0144:
    bool death_begun = false;  // its death is under way or over (any game's, as our game heard it)
    bool late = false;         // our game heard of this fight only at its death or after (joined or rejoined
                               // mid-fight): its intro could not run here; the line says intro=late, not no
};

// bsc-scenes-fix-close-0144: whether a boss watch read is a dungeon boss or a part of one (Enemy_DungeonBoss_*), the
// only actors that get the fight's scene fields: a mini-boss in a boss's dungeon has no intro, death event or
// BOSS_ROOM of its own (reports e9ab5203, fa5fc253: Big Octo and Flare Dancer printed the dungeon boss's fields).
bool IsFightBoss(std::string_view actor);

class Watch {
public:
    // bsc-scenes-fix-close-0144 (design phase 8, the close): the per-drift lines are trimmed to the end line, which
    // names the worst drift's two values; drift_lines (tests, a debugging build) keeps them.
    explicit Watch(bool drift_lines = false) : drift_lines_(drift_lines) {}
    // One walk at `now_us` (steady; an earlier time than the last step's counts as that one): `reads` holds every boss of the walk (a boss missing from it has left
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
        std::uint32_t put_backs_at = 0;  // the read's verb_put_backs when it began (rca-lizalfos-end-died-verb-drift-0144)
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
        std::string worst_values;  // " (ours=<a> owner=<b>)" of the worst drift (bsc-scenes-fix-close-0144); a verb
                                   // drift adds " partner owner=<c>" (another copy of the same actor name in the walk:
                                   // a pair, the Lizalfos) and " put back <n>" (rca-lizalfos-end-died-verb-drift-0144)
        std::optional<std::uint8_t> fight;  // bsc-scenes-ledger
        Scenes scenes{};                   // as seen so far (each stays true)
        std::uint64_t died_at = 0;         // its death seen; its end line waits (0: alive)
        std::uint64_t gone_at = 0;         // bsc-scenes-fix-close-0144: gone from our walk alive (0: in it)
        bool death_before = false;         // its fight's death_begun was already set when the tally began
    };
    static std::string EndLine(const Tally& t, const char* why);
    static std::string ScenesText(const Tally& t);
    std::map<std::uint64_t, Tally> tallies_;
    std::uint64_t last_us_ = 0;  // the latest step's time: no length is measured backwards
    bool drift_lines_ = false;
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
// lane-220 step 4 (read in the image): the BSA update calls the Target component's own update (main+0xd4680), which
// runs every slot's time and place on, only with bit 0 of the component's byte +0x20 set (main+0xcc7dc).
inline constexpr std::uint64_t kTargetOn = 0x20;            // u8, bit 0
inline constexpr std::uint64_t kSlotSeenWord = 0x12c;       // u8, bit 0 clear: the update's short path (main+0x4a2e70)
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

// The live actor an ActorLink in a Target slot names (kind, record and generation as read from the slot), read
// through `read(at, out, size) -> bool` (the guest's Read). 0: no actor (kind not an actor, no record, generation -1
// or stale); nullopt: a read failed. Shared by the boss aim watch (coop_boss_game.cpp) and the objects walk
// (fix-owner-bounce-guard-0144: whom our attacking enemy goes at).
template <class Read>
std::optional<std::uint64_t> SlotLinkActor(std::uint8_t kind, std::uint64_t record, std::uint32_t generation,
                                           Read&& read) {
    if (kind != aim_addr::kKindActor || record == 0 || generation == 0xffffffffu) return 0;
    std::uint32_t now = 0;
    if (!read(record + aim_addr::kRecordGeneration, &now, 4)) return std::nullopt;
    if (now != generation) return 0;
    std::uint64_t actor = 0;
    if (!read(record + aim_addr::kRecordActor, &actor, 8)) return std::nullopt;
    return actor;
}
// The same for `actor`'s Target slot 0, from the actor itself ([[actor+0x270]+0x418]+0x28). nullopt: no Target
// component or a read failed.
template <class Read>
std::optional<std::uint64_t> SlotZeroActor(std::uint64_t actor, Read&& read) {
    namespace A = aim_addr;
    std::uint64_t table = 0, target = 0, record = 0;
    std::uint32_t generation = 0;
    std::uint8_t kind = 0;
    if (!read(actor + A::kActorComponents, &table, 8) || table == 0 || !read(table + A::kComponentTarget, &target, 8) ||
        target == 0 || !read(target + A::kSlots + A::kSlotKind, &kind, 1) ||
        !read(target + A::kSlots + A::kSlotLinkRecord, &record, 8) ||
        !read(target + A::kSlots + A::kSlotLinkGeneration, &generation, 4)) {
        return std::nullopt;
    }
    return SlotLinkActor(kind, record, generation, read);
}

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
    std::uint32_t reasserts = 0;  // fix-boss-target-t1b-0151: our re-sets over the game's own write this fight
    // UpdateWatch's words; nothing: not read.
    std::optional<std::uint32_t> request_mask;  // actor +0x464
    std::optional<std::uint32_t> update_kind;   // BSA +0x44 (1 full, 2 gated)
    std::optional<std::uint8_t> target_on;      // Target component +0x20
    std::uint8_t seen_word = 0;                 // slot 0 +0x12c
    std::string requests;                       // the actor's requests ("key:mask" each), read only with a gate bit set
};
inline constexpr std::size_t kAimKindWords = 11;  // coop::protocol::kStrikeKindWords
// A hit of an owned boss (or own-owner part) on another player's body in our game (the Life step's record).
struct AimContact {
    std::uint64_t boss = 0;  // the attacker the game names
    std::uint8_t player = 0;
    bool real = false;
    std::int32_t sum = 0;  // the step's damage sum (0: no life taken)
    // The hit record's kind words (CoopHitReplay::kRecKind on), for the hurt player's game to take the same hit
    // (ObjectComponent::aim_kinds). None: not read.
    std::optional<std::array<std::uint32_t, kAimKindWords>> kind;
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
        std::uint32_t reasserts = 0;  // T1b: the last read's count
        std::uint32_t changes_s = 0, sets_s = 0, contacts_s = 0;  // since the last line
        std::map<std::uint8_t, std::uint32_t> real_hits, puppet_hits;
    };
    static std::string EndLine(const Tally& t, std::uint64_t now_us);
    std::map<std::uint64_t, Tally> tallies_;
};

// lane-220 step 4 (Morpha made ours after a copy life never attacked: her slot 0's time stood at 0.0 for minutes, and no
// line said whether her update, her Target component or the slot itself stood still): one "boss update:" line when any of
// these changes for a boss, ours or a copy: its update gate bits and who asks them, its update kind, the Target
// component's switch, and whether slot 0's time runs. Read only; nothing in solo (no boss is read then).
inline constexpr std::uint32_t kUpdateStillFrames = 60;  // slot 0 names an actor and its time stood this long: "stands"
inline constexpr std::uint32_t kUpdateLines = 40;        // said per boss in one stretch of reads
class UpdateWatch {
public:
    std::vector<std::string> Step(std::span<const AimRead> ours, std::span<const AimRead> copies);
    void Forget() { bosses_.clear(); }

private:
    struct Seen {
        std::string said;
        float since_set = 0.0f;
        bool read = false;
        std::uint32_t still = 0;
        std::uint32_t lines = 0;
    };
    std::map<std::uint64_t, Seen> bosses_;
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
    void Note(std::uint64_t life, std::uint64_t print, std::uint64_t attacker, std::int32_t sum,
              const std::optional<std::array<std::uint32_t, kAimKindWords>>& kind = std::nullopt);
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

// design-boss-event-flag-0142 phase 0 ("who asks"): one line per rise of a boss's own ask flag (BossCommon.StartEvent's
// IsRequestEvent, CoopBrainState::kAskKeys), owner and copy alike, with the event requests our game made after it as the
// request wrap names them (CoopLiveEvents::GameRequests): which of the boss's scenes it asked (kAskScenes, from each
// pack's DungeonBossCommonParam EventStartParameters), how often it asked (a refused request is asked again by the
// game's every-frame node), whether one was taken and when, and whether the flag fell before. Log only: nothing here
// reads or writes game memory, and with no session (Solo) nothing is fed.
inline constexpr std::uint64_t kAskWindowUs = 10'000'000;  // a rise's line waits this long at most for a taken request
inline constexpr std::size_t kMaxAsks = 16;                 // rises held at once

// One scene a boss asks through BossCommon.StartEvent: its actor (a name that starts with it), the StartEvent's
// EventParamKey and its EventSettingParam's file name (docs/boss-multiplayer.md "Who asks which scene").
struct AskScene {
    std::string_view actor;
    std::string_view key;
    std::string_view setting;
};
inline constexpr std::array kAskScenes{
    AskScene{"Enemy_DungeonBoss_Gohma", "Appear", "InsideTheDekuTree_BossAppear"},
    AskScene{"Enemy_DungeonBoss_Gohma", "Die", "InsideTheDekuTree_BossDie"},
    AskScene{"Enemy_DungeonBoss_Gohma", "Die", "InsideTheDekuTree_BossDie_DreamWorld"},
    AskScene{"Enemy_DungeonBoss_Dodongo", "Die", "Get_StoneOfFire_DefeatBoss"},
    AskScene{"Enemy_DungeonBoss_Barinade", "Die", "Get_StoneOfWater_DestroyBoss"},
    AskScene{"Enemy_DungeonBoss_PhantomGanon", "Die", "ForestTemple_SageOfForest_PhantomGanonDefeat"},
    AskScene{"Enemy_DungeonBoss_Volvagia", "Die", "SageOfFire_DefeatBoss"},
    AskScene{"Enemy_DungeonBoss_Morpha", "Die", "Demo_SageOfWater_BossDefeat"},
    AskScene{"Enemy_DungeonBoss_BongoBongo", "Die", "ShadowTemple_BossWin"},
    AskScene{"Enemy_DungeonBoss_Kotake", "MiddleDemo", "SageOfSpirit_BossChange"},
    AskScene{"Enemy_DungeonBoss_Koume", "MiddleDemo", "SageOfSpirit_BossChange"},
    AskScene{"Enemy_DungeonBoss_Twinrova", "Die", "SageOfSpirit_BossEnd"},
    AskScene{"Enemy_DungeonBoss_Ganondorf", "Die", "InsideGanonCastle_Dungeon_BossDie_1"},
    AskScene{"Enemy_DungeonBoss_Ganon", "Die", "InsideGanonCastle_Dungeon_Boss_GetMasterSword"},
    AskScene{"Enemy_DungeonBoss_Ganon", "Die", "InsideGanonCastle_Dungeon_BossDie_2"},
    AskScene{"Enemy_DungeonBoss_Ganon", "MiddleDemo", "InsideGanonCastle_Dungeon_BossBind0"},
    AskScene{"Enemy_MiddleBoss_GerudoThief", "Arrest", "GerudoFortress_MiddleBossLose"},
    AskScene{"Enemy_MiddleBoss_GerudoThief", "Arrest", "GerudoFortress_MiddleBossLose_02"},
    AskScene{"Enemy_MiddleBoss_GerudoThief", "Arrest", "GerudoFortress_MiddleBossLose_03"},
    AskScene{"Enemy_MiddleBoss_GerudoThief", "Death", "GerudoFortress_MiddleBossDefeat_01"},
    AskScene{"Enemy_MiddleBoss_GerudoThief", "Death", "GerudoFortress_MiddleBossDefeat_02"},
    AskScene{"Enemy_MiddleBoss_GerudoThief", "Death", "GerudoFortress_MiddleBossDefeat_03"},
    AskScene{"Enemy_MiddleBoss_GerudoThief", "Death", "GerudoFortress_MiddleBossDefeat_Dream"},
    AskScene{"Enemy_MiddleBoss_IronKnuckle_Nabooru", "Die", "SageOfSpirit_MiddleBossEnd"},
};
// A request name's setting: the part after its last '/' up to its first '.' ("Work/Event/EventSetting/X.engine__..." and
// "X" both give "X").
std::string_view SettingOf(std::string_view request);
// The boss's scene a request names (nothing: none of the actor's).
std::optional<AskScene> SceneOf(std::string_view actor, std::string_view request);

class Asks {
public:
    // A boss's ask flag rose (0->1) or fell, as read at `now_us`.
    void Rise(std::uint64_t now_us, std::uint64_t key, std::string_view actor, bool copy, std::uint8_t owner);
    void Fall(std::uint64_t now_us, std::uint64_t key);
    // An event request our game made at `now_us` (the wrap's name), taken or not.
    void Request(std::uint64_t now_us, std::string_view name, bool taken);
    // The lines of the rises done by `now_us` ("boss ask: ..."): a request of its scenes taken, or kAskWindowUs.
    std::vector<std::string> Step(std::uint64_t now_us);
    // A save loaded, or the session ended: every rise dropped, no line.
    void Forget() { asks_.clear(); }
    std::size_t Pending() const { return asks_.size(); }

private:
    struct Ask {
        std::uint64_t key = 0;
        std::string actor;
        bool copy = false;
        std::uint8_t owner = 0;
        std::uint64_t risen_at = 0;
        std::uint64_t fell_at = 0;     // its flag fell (0: still up)
        std::uint32_t rises = 1;       // rises in its window (a fall and a new rise before the line)
        std::string name;              // the first request of its scenes (empty: none yet)
        std::string_view scene;        // that request's EventParamKey
        std::uint32_t asked = 0;       // requests of that name
        std::uint32_t refused = 0;     // of them not taken
        std::uint64_t taken_at = 0;    // one was taken (0: none)
        std::uint32_t others = 0;      // requests of other names in its window
        std::string first_other;
        bool done = false;
    };
    static std::string Line(const Ask& a);
    std::vector<Ask> asks_;
};

} // namespace CoopBossWatch
