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
#include <cstddef>
#include <cstdint>
#include <map>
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
