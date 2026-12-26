// SPDX-License-Identifier: GPL-3.0-or-later
//
// Threads of Time, the same for every player (issue 193, docs/flags.md
// "Threads of Time"). The pause menu's "Threads of Time" tab is the game's
// quest log: each quest of RSDB/Challenge is one saved Enum (ResetTypeValue 8)
// whose values are, in order, NotReady, the quest's steps, Complete. The tab
// lists the quests and the step each one is at.
//
// An Enum's value is the hash of a step's name, which has no order of its
// own. This file gives the shared quests their order: Store shows each one to
// the flag watcher as an Int, the step's place in the list (0 = NotReady), so
// the existing "keep the higher value" rule (FlagStore::is_max) shares them:
// every player's quest is at the furthest step any player reached, a guest who
// joins gets the group's steps, and the host's save load sets them exactly
// (FLAG_RESET), like any shared flag. No new message type.
//
// No emulator code: the game's Enum is read and written through the two
// functions given to Store, so this is tested on its own.
#pragma once

#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "coop/host/flags.hpp"
#include "coop_quest.h"

namespace CoopQuests {

// One shared quest: its Enum's hash (GameDataList), its name in the Challenge
// table (for logs) and its values in order.
struct Quest {
    std::uint32_t hash;
    const char* name;
    std::vector<const char*> steps;  // NotReady, ..., Complete
    // A game whose quest is below this step takes no other player's step (a
    // normal write; the host's save load still sets it). Goto_HyruleCastle:
    // Step01 (2), set when Link leaves the Deku Tree, so a player still in the
    // opening is not moved on (time-story's CoopQuest DoorOfTime rule reads
    // our Goto, reports/review-time-story.md).
    std::int32_t floor = 0;
    // Only the end is shared (Get_Epona): a game not at Complete reads as
    // NotReady, and only Complete is ever written. The steps before it stay
    // each game's own.
    bool complete_only = false;
    // Fight and warp steps (RSDB IsMiniGame / IsBossBattle) each game keeps:
    // a game at one reads as the last step below it that is not one, and is
    // not written to (busy, tried again) until its own fight moves it on.
    // Also the steps before a boss at which the game refuses to save (A256).
    // Never written to another game. Empty: every step is shared.
    std::vector<const char*> own{};
    // A256: those of `own` that are no fight, only steps at which the game refuses to save. A game at one may have left
    // the place, so it is not held there: it takes another player's step past it, as at any shared step.
    std::vector<const char*> no_save{};
};

// The step `rank` of `quest` reads as: itself, or for one of its own (fight)
// steps the last step below it that is not one.
std::int32_t Shown(const Quest& quest, std::int32_t rank);

// `rank` is one of `quest`'s own (fight) steps.
bool OwnStep(const Quest& quest, std::int32_t rank);

// `rank` is an own step a game is held at until its own play moves it on: every own step but Quest::no_save's.
bool HeldInFight(const Quest& quest, std::int32_t rank);

// Row 1949: `value` (a step name's hash) of the quest whose Enum is `quest_hash`, out of its fight: for one of its
// own (fight) steps the step Shown reads it as (the step a save made before the fight holds), else `value` itself
// (also for a quest not shared but Defeat_Ganon, or a value not in its list).
std::uint32_t OutOfFight(std::uint32_t quest_hash, std::uint32_t value);
// The final battle's quest (each game's own) while Ganondorf's fight runs, and the step before it, which a save made
// before the fight holds.
inline constexpr std::uint32_t kDefeatGanon = 0x746f47c0u;      // Enum Step_Defeat_Ganon
inline constexpr std::uint32_t kDefeatGanonName = 0xe5d9eddfu;  // the challenge: Defeat_Ganon
inline constexpr std::uint32_t kGanondorfFight = 0x5cde171fu;   // Step05 (his intro sets it, his death Step06)
inline constexpr std::uint32_t kBeforeGanondorf = 0x27f660feu;  // Step04

// fix-respawn-no-escape: the game's NoEscape box of a fight: GameSafetyMgr asks OutOfNoEscapeArea ("Cannot exit right
// now.") and warps Link back when he goes from inside it to outside while `quest` is at `step`. A boss room's is often
// armed a step before its boss is made. Size is the whole box, not half; all lie along the axes.
struct FightBox {
    std::uint32_t quest;
    const char* step;
    const char* scene;
    float x, y, z;
    float sx, sy, sz;
    bool Inside(float px, float py, float pz) const {
        return px >= x - sx / 2 && px <= x + sx / 2 && py >= y - sy / 2 && py <= y + sy / 2 && pz >= z - sz / 2 &&
               pz <= z + sz / 2;
    }
};
std::span<const FightBox> FightBoxes();
using StepOf = std::function<std::optional<std::uint32_t>(std::uint32_t)>;
// The box our Link is held in at this place, or null. The step by `value` (our GameData, by quest Enum hash) or by
// `live` (the game's quest manager, by Murmur3 of the quest's name; may be empty): which of the two the safety manager
// goes by is not known, and co-op never moves the manager into a fight step, so either one counts.
const FightBox* BoxAround(const StepOf& value, std::string_view scene, float x, float y, float z,
                          const StepOf& live = {});
// For the log when there is none: each box quest of `scene` with both its steps, and the boxes we lie in. Empty: the
// scene has no box.
std::string BoxReport(const StepOf& value, std::string_view scene, float x, float y, float z, const StepOf& live = {});

// Every shared quest, sorted by hash.
std::span<const Quest> Quests();

// fix-rando-once-gifts-0152: quests whose Complete is all that says a randomizer seed's prize is paid, sorted by hash;
// shared only in a seed (CoopShopSale::PlaysSeed), by their end alone (complete_only): Market's Lost Dog, Lake
// Hylia's sun, the Skulltula House's 100 tokens. A game still at NotReady waits (its own quest manager readies the
// quest first; a Complete written before that would be lost to its Ready).
std::span<const Quest> SeedQuests();
bool IsSeedQuest(std::uint32_t hash);
inline constexpr std::uint32_t kTokenQuest = 0x8c5e9f84u;     // Enum Step_GatheringTokenGold
inline constexpr std::uint32_t kQuestComplete = 0x4c0a63f4u;  // every quest's Complete
std::size_t MergeSeedQuests(std::optional<coop::host::SharedFlags>& shared, bool on);
// The SeedQuests our game has not readied (at NotReady, or unread), by `value`: the hook holds their Complete
// (HoldFlagStore), so the watcher keeps it over a save load too. Refused by the store alone it was dropped when a save
// with the quest at NotReady loaded, and the prize was paid again once the game readied it.
std::vector<std::uint32_t> SeedQuestsNotReady(const CoopQuest::ReadEnum& value);

// The quest of `hash` (Quests or SeedQuests), or nullptr.
const Quest* Find(std::uint32_t hash);

// The place of `value` (a step name's hash) in `quest`, or nothing.
std::optional<std::int32_t> Rank(const Quest& quest, std::uint32_t value);

// The value (step name's hash) at `rank`, or nothing out of range.
std::optional<std::uint32_t> ValueAt(const Quest& quest, std::int32_t rank);

// Row 294: owning Epona is not Get_Epona's step but the save's OwnedHorseList (GameDataList Struct
// 0x4920b64f, 10 horses, saved). Its only writer is Animal_Epona_Adult.EventCopyAndRegisterOwnedHorse in
// Get_Epona.bfevfl's escape subflows, just before Complete. Epona's Song (EventQueryHasOwnedHorse), Gerudo
// Valley's bridge (EventTriggerRequestOwnedHorseForceChangeBanc) and horseback archery use the owned horse.
// In two real won saves (the owner's wrld_03, a defeated-Ganon save) the registration left exactly one
// trace in the save: ActorName[0] = "Animal_Epona_Adult"; every other member (Name, Mane, Saddle, Reins,
// ColorType, FootType, HorseType, Speed, HorsePower, RoomID, ...) is at its GameDataList default.
inline constexpr std::uint32_t kGetEpona = 0x92431c55u;          // Enum Step_Get_Epona
inline constexpr std::uint32_t kGetEponaComplete = 0x4c0a63f4u;  // its Complete
inline constexpr std::uint32_t kOwnedHorseActorName = 0x7bde80e9u;  // OwnedHorseList.ActorName, String64Array
inline constexpr std::uint32_t kOwnedHorses = 10;                   // its TotalSize
inline constexpr const char* kEponaActor = "Animal_Epona_Adult";

enum class EponaHorse {
    owned,    // her name is in the list
    missing,  // not there; `free` is the first empty element
    full,     // not there and no empty element (10 other horses): left alone
    unread,   // an element could not be read: nothing decided
};
struct EponaCheck {
    EponaHorse state = EponaHorse::unread;
    std::uint32_t free = 0;
};
using ReadHorse = std::function<std::optional<std::string>(std::uint32_t index)>;
EponaCheck CheckEpona(const ReadHorse& read);

// Adds the quests to `shared` when `on`, making the list when there is none.
// Returns how many it added.
std::size_t Merge(std::optional<coop::host::SharedFlags>& shared, bool on);

// False when LICHII_COOP_QUESTS=0.
bool On();

// Merge, on unless LICHII_COOP_QUESTS=0; logs what it did.
void AddShared(std::optional<coop::host::SharedFlags>& shared);

// Issue 94: the shared quests' steps for the game's own ChallengeMgr. The
// watcher writes another player's step into our GameData Enum at once, but the
// Threads of Time tab and the game's logic read the manager, which takes the
// GameData steps only when a save loads: a step got by another player showed
// only after a reload. So each shared quest's GameData step also goes to the
// manager (CoopQuest::Challenges, the game's ChallengeMgr::setStep), as
// Get_StoneOfFire and DoorOfTime already do. The challenge is flag_hash of the
// quest's name. Nothing at Ready or below (Ready comes from the manager
// itself) or below the quest's floor; a complete_only quest (Get_Epona) only
// at Complete; a quest CoopQuest already sends (live) is left to it. The
// Challenges guards stay: never lowered, never from NotReady, never into or
// out of a boss fight or minigame step, never while our Link is in an event.
std::vector<CoopQuest::StepWant> LiveWants(const CoopQuest::ReadEnum& value);

// False when LICHII_COOP_QUEST_LIVE=0 (then only CoopQuest's own quests reach
// the manager, as in 0.11.2).
bool LiveOn();

// A step one game's quest was moved to by another player's progress.
struct Raised {
    const char* quest;
    const char* from;  // "?" when the old value was unread
    const char* to;
};

// The flag store the watcher sees: a shared quest reads as an Int (its step's
// place) and is written back as the step's hash, never lowered except by
// write_exact (the host's save load). A write is not taken while our game's
// value is unread (false: tried again) or not in the list (left alone), or
// while our quest is below its floor. Everything else goes to `inner`.
class Store final : public coop::host::FlagStore {
 public:
    using GetEnum = std::function<std::optional<std::uint32_t>(std::uint32_t hash)>;
    using SetEnum = std::function<bool(std::uint32_t hash, std::uint32_t value)>;
    using GetBool = std::function<std::optional<bool>(std::uint32_t hash)>;
    // Row 294: true once this game owns Epona (her name in OwnedHorseList.ActorName), registering her
    // first when she is not there (EnsureEpona); false: not yet (tried again).
    using OwnHorse = std::function<bool()>;

    // `get_bool` reads a saved Bool (row 150: LonLonRanch_PlayingGambleRace, the game's own "a race
    // against Ingo runs"); none: every Get_Epona race step counts as a race running. `own_horse`
    // (row 294): Get_Epona's Complete is written only once it says true; none: written without.
    Store(coop::host::FlagStore& inner, GetEnum get, SetEnum set, GetBool get_bool = nullptr,
          OwnHorse own_horse = nullptr)
        : inner_(inner), get_(std::move(get)), set_(std::move(set)), get_bool_(std::move(get_bool)),
          own_horse_(std::move(own_horse)) {}

    std::optional<coop::protocol::FlagEntry> read(coop::host::FlagKey key) override;
    bool write(const coop::protocol::FlagEntry& entry) override;
    bool write_exact(const coop::protocol::FlagEntry& entry) override;
    bool write_load_back(const coop::protocol::FlagEntry& entry) override;
    bool is_count(coop::host::FlagKey key) override { return inner_.is_count(key); }
    bool is_max(coop::host::FlagKey key) override;
    bool is_one_way(coop::host::FlagKey key) override { return inner_.is_one_way(key); }
    bool holds(coop::host::FlagKey key) override { return inner_.holds(key); }
    bool holds_exact(const coop::protocol::FlagEntry& entry) override { return inner_.holds_exact(entry); }
    Known known(coop::host::FlagKey key) override { return inner_.known(key); }  // row 1180
    // Row 2207: a quest step's refusal is this store's, any other flag's the inner store's.
    const char* refusal() override { return ours_ ? "CoopQuests::Store: the quest step was not taken" : inner_.refusal(); }
    // A complete_only quest our game is finishing itself counts as busy, so
    // the end waits (FlagWatcher unwritten_) instead of being dropped. Row 150:
    // only while its race runs in our game (Racing); a game left at a race
    // step with no race (AfterWonGambleRace from a scene another player's win
    // played here, or an ocarina warp out of the ranch) takes the group's end.
    bool busy(coop::host::FlagKey key) override;

    // Steps moved since the last call (for the log).
    std::vector<Raised> take_raised();
    // Writes refused: not an Int, or a step out of range.
    std::uint64_t refused() const { return refused_; }

 private:
    bool put(const Quest& quest, const coop::protocol::FlagEntry& entry, bool exact);
    bool racing(const Quest& quest, std::optional<std::int32_t> now) const;

    coop::host::FlagStore& inner_;
    bool ours_ = false;  // the last write was a quest's (refusal)
    GetEnum get_;
    SetEnum set_;
    GetBool get_bool_;
    OwnHorse own_horse_;
    std::vector<Raised> raised_;
    std::uint64_t refused_ = 0;
};

// design-boss-softlocks-0144 P2 (Water Temple pad: white screen for good). A shared quest step from another
// player waits while our Link is in a dungeon, and also through everything a dungeon's end plays after it: the
// load, the Chamber of Sages (scene SageRoom, the Medallion scene), the load after it and the next scene's
// arrival event. The Water pad's arrival (Demo_SageOfWater_Arrive_WaterSerenade) asks SageOfWater_IsCompleted
// and has only the "not completed" branch: a Complete from another player that lands in the load ends the
// event at once and leaves the white cover up. The latch lets go once our Link has been readable, in a known
// scene that is neither a dungeon nor SageRoom, and in no event for kQuietMs without a break; or by the caps
// (no Link for kNoLinkMs, kLeftMs since we left the dungeon). The title screen or a save load resets it.
// Pure: the hook feeds it each frame; tests/lichii/quests_test.cpp ("quests: latch: ...").
class StepLatch {
 public:
    static constexpr std::uint64_t kQuietMs = 3000;
    static constexpr std::uint64_t kNoLinkMs = 90000;
    static constexpr std::uint64_t kLeftMs = 300000;
    static constexpr std::string_view kSageRoom = "SageRoom";

    struct Tick {
        std::optional<std::string_view> scene;  // the scene as read now (none in a load)
        bool dungeon = false;                   // that scene is a dungeon (CoopDungeon::IsDungeonScene)
        bool link = false;                      // our Link reads
        bool in_event = false;                  // our Link is in an event
        bool title = false;                     // the title screen (or a page of it)
        std::uint64_t now_ms = 0;
    };
    enum class Why { held, settled, no_link, too_long, reset };

    // Feeds one frame; returns what changed (for the one log line), or nothing.
    std::optional<Why> Frame(const Tick& tick);
    // A save load starts: let go (the save decides the steps).
    std::optional<Why> Reset();
    bool Holding() const { return held_; }

 private:
    bool held_ = false;
    std::optional<std::uint64_t> left_ms_;
    std::optional<std::uint64_t> quiet_since_;
    std::optional<std::uint64_t> no_link_since_;
};

// The log text of a change.
const char* LatchText(StepLatch::Why why);

// fix-seed-lost-dog-ready-0153: the Lost Dog's lady is in the child's Market at night, once SubEvent_FindRichard is past
// NotReady. The game's own quest manager makes it Ready as soon as Npc_Hylia_Soldier_003_GateOpen reads 1 (the quest's
// DependFlagName, looked at again and again, main+0x2cf3e60), and only Zelda's Letter shown to the Kakariko guard sets
// that Bool: going past the gate another way (the Lost Woods to Goron City) opens the gate, not the quest. So nothing is
// asked here; one line a visit says which of the three was missing.
inline constexpr std::uint32_t kLostDog = 0x93e84ee3u;       // SubEvent_FindRichard, the saved step
inline constexpr std::uint32_t kLostDogLive = 0xe4c8e6f3u;   // the same quest in the manager (CoopQuest::LiveStep)
struct LostDogHere {
    std::optional<bool> letter_shown;        // Npc_Hylia_Soldier_003_GateOpen
    std::optional<std::uint32_t> saved;      // kLostDog's step
    std::optional<std::uint32_t> live;       // the manager's step
    std::optional<std::uint32_t> clock_s;    // the game's clock, seconds of the day
};
std::string LostDogLine(const LostDogHere& here);
// The child's Market by the game's own scene name (Market_Child; plain "Market" is no scene).
inline bool InLostDogScene(const std::optional<std::string>& scene) { return scene && *scene == "Market_Child"; }

} // namespace CoopQuests
