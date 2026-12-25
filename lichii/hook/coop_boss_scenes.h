// SPDX-License-Identifier: GPL-3.0-or-later
//
// Boss intro and death cutscenes for everyone in the boss's area
// (docs/dungeons-boss.md "Boss cutscenes"). Pure: coop_boss_game.cpp gives it
// our game's own event requests (Hookshot's event request wrap, by name) and
// our Link, and does what it says: asks our game for an event by name (the
// live-event requester: the game's own event start), the game's own skip, the
// boss pull's move. Tested in tests/lichii/boss_scenes_test.cpp.
//
// - The area of a boss is its room and the room before its door: the room's
//   circle (CoopBoss::Inside) grown by kAnteGrow, its height band by kAnteHigh.
//   Elsewhere (Ganondorf has no room in the table; the boss rush's
//   stages, GohmaStage, DodongoStage...) it is the starter's scene within
//   kNoRoomRange of the starter, and nobody is moved. Ganon's last field is
//   his area whole (Here): only the phase of his fight is shared, never his
//   intro (Boss::own_intro): every game plays its own, whose flow alone makes
//   that game's fight. One that comes late says so with its intro_start, the
//   others answer with the stages they are past, and it asks those itself.
//   His death heard before that game has his second half is kept (DueStep).
// - Intro: the first game whose own game takes the boss's intro event is its
//   starter and sends BOSS_SCENE intro_start. Every game in the area asks its
//   game for the same event at once, and each joiner is put at its own spot
//   of the room's start (ArrivalFor; the room's circle takes in the way to the
//   door, so nobody is left behind it). Two games starting together: the lower player
//   number is the starter in every game.
// - Skip: every intro ends when the starter's ends (played out or skipped):
//   the others' games skip the rest of theirs. A player who skips alone just
//   waits in the room; the boss starts with the starter's (its owner's phase).
//   So "all skipped" and "the starter skipped" both end it for all.
// - A game whose own intro starts while the area's fight is on (it came in
//   late, or could not join in time) skips it at once: straight into the fight.
//   One in the area but before the door is moved in.
// - Outside the area: no cutscene, no move, one chat line.
// - Death: the first game whose game takes the boss's death event sends
//   outro_start; every game in the area asks its game for it. Outside: a chat
//   line; the progress comes by the shared flags.
// - build-boss-rally-pd (design-boss-rally-0151 part 4): one shared start time. In a session with other players
//   our game's own ask of a boss's intro (or, owning the boss, its death) is refused at the event request
//   (HeldAsks, the same wrap as RefuseAsk) while that fight is fresh here; the refused ask makes us its starter:
//   BOSS_SCENE carries start_in_ms (our round trip + kLeadMs, at most kLeadMaxMs) and at that time every game of
//   the area, ours too, asks it (our held ask by name; the boss's own Appear / Die is let through first and asked
//   by name only kReaskUs later). A member whose game has not made the boss (an event-appear room) is put at its
//   spot INSIDE the room at that time and asks the intro setting (intro_asks: it makes the boss and plays the
//   movie), no door entry. Only the starter's intro end ends the others' (a non-starter's end is taken only as the
//   answer to our start, within kJoinUs). One who comes into the area after the start, during the intro, waits at
//   the boss door (one line) and comes in by today's rules once the starter's intro is over. start_in_ms 0 (an
//   older game, Solo, a held ask that failed): today's rules. A held ask not taken kJoinUs after its time turns
//   the hold off for the session (design N5 fallback).
// - Heart container (one for all): our maximum life rising in a beaten boss's
//   area is a pickup: a BOSS_HEART claim. The server's answer (the first claim
//   it got) raises every game to that maximum, once. While in that area our
//   own maximum may not rise past (our maximum when the boss died + one
//   container, or the answer once known): the flag watcher puts such a rise
//   back unsent (FlagWatcher::cap_max), so a second pickup never reaches the
//   others through the max rule.
// - A boss beaten in this session: another game's new intro of it is not
//   joined (a refight on another save in the same session plays alone).
// - The starter leaving during the intro, or no end heard for kIntroMaxUs:
//   nobody waits for it (each intro plays to its own end). Left before ours
//   began (the shared start's wait): ours still begins at its time.
// - The player whose boss's death it was leaving during it: the fight is over
//   here once nobody is in it and our game has none of the death to play.
#pragma once

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "coop/protocol/messages.hpp"
#include "coop_boss.h"
#include "coop_boss_door.h"

namespace CoopBossScenes {

using Vec = CoopBoss::Vec;

enum class Kind : std::uint8_t { intro, outro };

// One boss whose intro and death are events.
struct Boss {
    std::string_view name;   // for chat lines
    std::string_view intro;  // the intro's event flow
    std::string_view outro;  // the death's
    int room = -1;           // CoopBoss::RoomByIndex, or -1: no room in the table
    // The event settings the boss's own logic asks the game for instead (RSDB EventSetting, read from each boss's
    // DungeonBossCommonParam EventStartParameters, 2026-11-14): e.g. Gohma's "Appear" asks
    // InsideTheDekuTree_BossAppear (Get_StoneOfForest's Boss_Appear entry), whose flow plays Dm_Deku_BossIn as a
    // sub-event the request wrap never sees. Empty: none. design-boss-event-flag-0142 phase 3: the settings the boss
    // asks ITSELF (BossCommon.StartEvent's Appear and Die, CoopBossWatch::kAskScenes) are not listed here: OfEvent and
    // the death to ask read them from that one table by the row's actor (coop_boss_scenes.cpp kBossActors).
    std::array<std::string_view, 2> intro_asks{};
    std::array<std::string_view, 2> outro_asks{};
    // design-final-intro-late-0153 (Ganon): every game plays its own intro, the only maker of its fight (the quest's
    // step, his body, the sword out of the pouch): told to the others, never held, joined or skipped. Its intro_start
    // asks "which stages are you past?" (HeardOwnIntro), and a stage they are past is asked here (CatchUpStage).
    bool own_intro = false;
};

inline constexpr std::size_t kBossCount = 13;  // 10 bosses and 3 mid-fight stage changes
static_assert(kBossCount <= coop::protocol::kMaxSceneBoss + 1u);

// The ten bosses, by BOSS_SCENE's boss index (0 to 7: CoopBoss::Rooms() order).
std::span<const Boss> Bosses();
// The boss and kind of an event name (its flow or one of the settings its logic asks), or nothing.
std::optional<std::pair<std::uint8_t, Kind>> OfEvent(std::string_view name);

using CoopBoss::kAnteGrow;  // the room before the door, around the room's circle (coop_boss.h: StillInside too)
using CoopBoss::kAnteHigh;
inline constexpr float kNoRoomRange = 30.0f;   // Ganondorf, Ganon: from the starter

// Whether `p` in `scene` is in the area of boss `b`, whose cutscene started in
// `boss_scene` with its starter at `starter`.
bool InArea(const Boss& b, std::string_view boss_scene, const std::optional<Vec>& starter, std::string_view scene,
            const Vec& p);
// Whether `p` is inside the boss room itself (no room in the table: InArea).
bool InRoom(const Boss& b, std::string_view boss_scene, const std::optional<Vec>& starter, std::string_view scene,
            const Vec& p);
// fix-party-wait-boss-room-0151: whether `p` is at the boss door of `b`'s room: in its area (InArea) but not past its
// door's plane (CoopBoss::StillInside's plane; a room with no door row: out of its circle). False for a boss with no
// room. InRoom alone is not "past the door": Phantom Ganon's arena floor by the door is below his band.
bool AtBossDoor(const Boss& b, std::string_view scene, const Vec& p);

// Our game, this tick.
struct Local {
    std::optional<std::string> scene;
    std::optional<Vec> position;
    bool event = false;                  // an event runs in our game
    std::uint8_t self = 0;               // our player number (0 unknown)
    std::optional<std::int32_t> max_life;  // PlayerStatus.MaxLife as our game has it
    // That maximum came from another game's pickup (the shared MaxLife flag put into our Link): no claim of ours.
    bool max_life_from_others = false;
    // Whether our game owns the boss (the object walk): a death seen with no name is taken only from the owner,
    // so a copy that dies in its own game (its hit judged lethal there, refused by the owner) starts nothing.
    std::optional<bool> boss_ours;
    // Whether the room's boss lives in our game (the object walk: life above 0; nothing when not seen). Another's
    // death is asked as the boss's own death setting only once our copy does not (player report #105).
    std::optional<bool> boss_alive;
    // Row 361: whether our game has made the room's boss (CoopObjects::LastBossMade of CoopBoss::AppearBodies:
    // true while one is on the walk with life left; nothing when unread). Nobody is moved in where
    // CoopBoss::MayMoveIn says no: that move skips the door's appear event, the only maker of the boss.
    std::optional<bool> boss_made;
    // fix-copy-end-boss-made-0153: he is alive in our game but off the walk (CoopObjects::LastBossAway). Not made for an
    // entry; his intro is still refused as a replay, and a stage of his fight is not taken as past by it.
    bool boss_away = false;
    // fix-phantom-intro-replay-0152: our game has no body of him any more (CoopObjects::LastBossGone).
    bool boss_gone = false;
    // design-final-intro-late-0153: whether the boss's later half (Ganon's second, the fused Twinrova) stands in our
    // game now (CoopObjects::LastBossOnWalk). Read where the scene's boss has one; nothing elsewhere. For Ganon
    // boss_made is "his first half stands, the later one does not". (Not twinrova_walked: that keeps a reading for
    // 10 s after the body is gone, longer than the load after a wipe can take.)
    std::optional<bool> boss_later;
    // ... and whether our Link is dead (his life last read at 0: a Game Over), so that half is no fight of ours any more.
    bool link_dead = false;
    bool title = false;  // the title screen is up (CoopSave::OnTitle): the next file played may be another one
    // design-boss-door-entry-0142: whether the room's boss door actor is on our actor list (found by its place;
    // nothing: not read yet). A door entry is asked only at a door that is there.
    std::optional<bool> boss_door;
    // build-boss-rooms-0144: the boss door's lock open in our game (IsChainLockDoorOpen.<door>; nothing: the door
    // has no boss lock, or unread). A door entry is never asked through a lock still on (design N4).
    std::optional<bool> boss_door_open;
    // fix-boss-end-hold-0144: bit b: boss row b's body (its CoopBoss::Bodies, or Ganondorf's / Ganon's) is on our
    // walk, ours or a copy, wherever we are (a stage such as TwinrovaStage too, where boss_ours is not read).
    std::uint16_t boss_walked = 0;
    // fix-twinrova-merge-0144 (rca-twinrova-no-merge-0144 (3)): Koume and Kotake on our walk (ours or copies), read in
    // a session only (Solo, co-op idle: all false, nothing set or asked). sisters_dead: both walked and both read at
    // life 0; sisters_alive: one of them read with life left (a new fight); sisters_ours: our game owns one of them;
    // twinrova_walked: the fused Twinrova is on our walk; sister_body: the sister's actor name the merge goes through
    // (ours first).
    bool sisters_dead = false;
    bool sisters_alive = false;
    bool sisters_ours = false;
    bool twinrova_walked = false;
    std::string sister_body;
    // build-boss-rally-pd: in a session with other players (Solo: false, nothing held or scheduled), and our round
    // trip to the server (nothing: unknown).
    bool others = false;
    std::optional<std::uint32_t> rtt_ms;
    // boss-fight-reset: where the other players' Links are, as presence last told (no scene: not known, a load).
    struct Place {
        std::uint8_t player = 0;
        std::optional<std::string> scene;
        std::optional<Vec> position;
    };
    std::vector<Place> others_at;
    // boss-door-2: the asks our save has played already (PlayedAsks; HeldAsks' layout): never held.
    std::uint32_t played_asks = 0;
};

// One of our game's own event requests since the last tick.
struct Request {
    std::string name;
    bool taken = false;  // the event manager took it
    // Seen with no request naming it (the older rules' reading of our event in the boss room): taken only for a fresh intro (no fight
    // known, none beaten) or a death of a fight not already over, in the boss's own scene; never anything else
    // (a name left in the event session must not restart or skip anything).
    bool searched = false;
};

struct ChatLine {
    std::uint8_t player = 0;  // the hook puts the player's name first
    std::string text;
};

struct Actions {
    std::vector<coop::protocol::BossScene> send;
    std::vector<coop::protocol::BossHeart> claims;
    std::optional<std::string> play;       // ask our game for this event (by name)
    std::optional<Vec> move_to;            // put our Link here (in the boss room)
    bool skip = false;                     // the game's own skip of the event that runs
    std::optional<std::int32_t> set_max_life;  // write our maximum life (the server's answer)
    // Another player took the boss's heart container: our hearts filled as a pickup of it would (once per boss).
    // Without it a game that did not pick it up got the heart but kept its life (four players, 2026-11-20).
    bool refill = false;
    // While we are in a beaten boss's area: our maximum may not rise past this by our own game
    // (FlagWatcher::cap_max); nothing: no cap.
    std::optional<std::int32_t> max_life_cap;
    std::vector<ChatLine> chat;
    std::vector<std::string> log;
    // design-boss-door-entry-0142: ask our game for the boss door's own event (CoopBossDoor::EventOf), with the door
    // entry's starter actor, per player (never the shared played-event path); and its log lines ("coop: boss door: ").
    std::optional<std::string> door_ask;
    std::vector<std::string> door_log;
    // Review-boss-0114 risk 3: one death cutscene per game. Bit b: boss b's death (its flow or a setting) played in
    // our game, our Link is still in its area and no event runs, so any later ask of it by our game is refused at
    // the request (RefuseAsk: the manager's own "not taken"), whoever asks (its own death logic, late). While an
    // event runs the manager refuses such asks itself (the boss's logic asks every frame during its death).
    // fix-phantom-intro-replay-0152: bit b + 16: boss row b's intro, over in our game in this fight with that boss still
    // there. Asked again it would play over the running fight (never a first ask: Fight::intro_over).
    std::uint32_t refuse_deaths = 0;
    // build-boss-rally-pd: the asks to hold at the event request (HeldAsks' layout).
    std::uint32_t hold = 0;
    // fix-boss-end-hold-0144: the boss-asked settings (CoopBossWatch::kAskScenes: its Die, or Appear) of a fight whose
    // death (or intro) another game started and our game has not played yet, while we are in its area: the glue lets
    // them through the boss ask gate (CoopBossAsk::Book::Allow), so our copy's own ask ends it here at once.
    // fix-gohma-one-starter-0152: an Appear only outside the boss's own room (a stage): in her room it is her owner's.
    std::vector<std::string> let_ask;
    // fix-twinrova-merge-0144 P1: set this sister's own merge flag (CoopBrainState::Table::ForceMerge): her own AI
    // then asks the merge through her own performer. P2: ask (event, body) through that body's performer
    // (the requester's WantByBody, not dropped as played).
    std::optional<std::string> merge_flag;
    std::optional<std::pair<std::string, std::string>> body_ask;
};
static_assert(kBossCount <= 16);

// The glue publishes the last Tick's refuse_deaths here; the game's event request (any game thread) reads it.
std::atomic<std::uint32_t>& RefusedDeaths();
// build-boss-rally-pd: the last Tick's held asks (bit b: boss row b's intro, bit b + 16: its death); RefuseAsk
// refuses them too, so our game's own ask waits for the area's shared start.
std::atomic<std::uint32_t>& HeldAsks();
// boss-door-2: the rows (HeldAsks' layout) with an ask that `played` says our save has played already. A held ask is
// asked again by name, and the requester drops a played name (Requester::Expire): the starter got no boss. Without the
// asks that go through a boss's own performer (StarterBody): those are never dropped.
std::uint32_t PlayedAsks(const std::function<bool(std::string_view)>& played);
// Whether our game's ask of `name` is refused now: the death (flow or setting) of a boss in RefusedDeaths,
// or the intro of a fight our game is in already.
bool RefuseAsk(std::string_view name);
// fix-phantom-intro-replay-0152: the "the game asked the event" lines. A room whose ask is refused asks again every
// frame (18,229 lines in 6 minutes): an event's refusal is said once, and again only when who refused it changed
// (`by_us`: RefuseAsk) or the event was taken in between. A taken ask is always said. One caller thread.
class AskLines {
public:
    std::optional<std::string> Line(std::string_view name, bool taken, bool by_us);

private:
    std::map<std::string, bool, std::less<>> refused_;  // the event -> by_us as last said
};
// fix-ganon-p2-starter-0144 P1: the boss body whose performer must ask `setting` in our game, as the boss's own
// StartEvent does (its flow finds an anchor through the starter's links; by name alone it waits there, black):
// GetMasterSword -> Enemy_DungeonBoss_Ganon; BossDie_2 and BossBind0 -> Enemy_DungeonBoss_Ganon_SecondHalfBattle.
// Empty: any other setting, asked as before.
std::string_view StarterBody(std::string_view setting);
// fix-held-intro-asker-0153: the place of the room's EventRequestActor that asks `setting`, a boss's own appear setting
// (CoopLiveEvents::BossDoors). Our ask of it goes through that actor's performer, as the room's own does. By name alone
// the event has no starter: Phantom Ganon's then never went on to his intro movie, and the screen stayed black. Nothing:
// any other setting, and Barinade's (her door asks it).
std::optional<std::array<float, 3>> StarterAsker(std::string_view setting);

class Director {
public:
    static constexpr std::uint64_t kJoinUs = 3'000'000;      // a start we could not join in time is missed
    static constexpr std::uint64_t kStagesWaitUs = 10'000'000;  // fix-twinrova-wipe-catch-up-0153: StagesAsk
    static constexpr std::uint64_t kIntroMaxUs = 90'000'000;  // no intro end heard: nobody waits
    static constexpr std::uint64_t kSkipEveryUs = 500'000;
    static constexpr std::uint64_t kIntroUnmadeUs = 1'000'000;  // no boss read this long: gone, not a missed walk
    static constexpr std::uint64_t kSkipForUs = 6'000'000;
    static constexpr std::uint64_t kMoveEveryUs = 3'000'000;
    static constexpr unsigned kMoveTries = 3;
    // fix-boss-entry-giveup-0143: a move that worked (read in the room after it) starts the tries over, at most this
    // many times a fight (a game that keeps putting us back out is no loop).
    static constexpr unsigned kMoveRounds = 3;
    static constexpr std::int32_t kContainer = 4;  // one heart container: 4 quarter hearts
    // Another's death while our copy lives: how long the setting waits for our released copy to read dead before
    // the death flow alone. A fault guard, not the usual path: the released copy is given its whole life on the next
    // share (two frames) and its Life step goes past its own stops (patch 0007 LIFE_STOPS), so it reads dead in a
    // few frames; only a game without that hook (a stop holds it) or a copy off the walk gets here.
    static constexpr std::uint64_t kCopyWaitUs = 1'500'000;
    // fix-ganondorf-end-black-0144: Ganondorf's and Ganon's death setting is the flow that makes the next stage (the
    // tower's collapse, the end); their death flow alone (a timeline) ends in a black screen with no stage. Their
    // wait for our copy is longer, and at its end the setting is asked anyway (never the flow alone).
    static constexpr std::uint64_t kStageDeathWaitUs = 6'000'000;
    // A refused ask of a stage death is asked again for this long (another event of ours may hold the manager).
    static constexpr std::uint64_t kStageAskForUs = 10'000'000;
    // fix-boss-end-hold-0144: another's death heard while our game has the boss outside its end's own scene (a stage):
    // its own death ask ends it (let_ask); the death flow alone only when none was taken by then (once a fight).
    static constexpr std::uint64_t kOwnAskWaitUs = 6'000'000;
    static constexpr float kNearStart = 6.0f;
    // fix-twinrova-merge-0144: both sisters dead this long with no merge here: the owner's game sets a sister's merge
    // flag (kMergeDeadUs); a copy's game only once the owner's merge start was heard, or after kMergeCopyUs. At most
    // kMergeSets a fight, kMergeEveryUs apart. P2: no merge kMergeAskUs after both died (the owner's game; the others
    // kMergeAskLaterUs): asked once through a sister's performer; a merge asked by name (Join, CatchUpStage) and not
    // taken within kMergeNamedUs: the same, once.
    static constexpr std::uint64_t kMergeDeadUs = 1'000'000;
    static constexpr std::uint64_t kMergeCopyUs = 6'000'000;
    static constexpr std::uint32_t kMergeSets = 3;
    static constexpr std::uint64_t kMergeEveryUs = 3'000'000;
    static constexpr std::uint64_t kMergeAskUs = 10'000'000;
    static constexpr std::uint64_t kMergeAskLaterUs = 15'000'000;
    static constexpr std::uint64_t kMergeNamedUs = 3'000'000;
    // The merge row (kBosses: "Twinrova (the sisters merge)", SageOfSpirit_BossChange).
    static constexpr std::uint8_t kMergeRow = 10;  // during the intro a joiner this near its spot is not moved
    // build-boss-rally-pd: the shared start (start_in_ms = our round trip + kLeadMs, at most kLeadMaxMs); a boss's own
    // held ask is asked by name only kReaskUs after its time (its own logic asks again first); a member with no boss
    // made asks the intro setting kSettleAskUs after its move in.
    static constexpr std::uint32_t kLeadMs = 150;
    static constexpr std::uint32_t kLeadMaxMs = 600;
    static constexpr std::uint64_t kReaskUs = 500'000;
    static constexpr std::uint64_t kSettleAskUs = 300'000;
    // Review rule R4: a held death (E2: or stage change) not taken this long after its time is asked again at once
    // (holds off).
    static constexpr std::uint64_t kOutroAgainUs = 1'000'000;
    // The ten bosses (intro and death held). E2: the mid-fight stage changes after them hold only their start.
    static constexpr std::uint8_t kHeldRows = 10;
    // The design: C3, the starter's end skips ours only when both started within kApartUs; C4, a cutscene our game
    // played within kReplayUs (an owner change, a reload) is skipped at once, never played again or started for all.
    static constexpr std::uint64_t kApartUs = 2'000'000;
    static constexpr std::uint64_t kReplayUs = 60'000'000;

    // Network thread: BOSS_SCENE, BOSS_HEART, PLAYER_LEFT. Taken on the next Tick.
    void Receive(const coop::protocol::Message& message);
    // Present thread, a few times a second.
    Actions Tick(const Local& local, const std::vector<Request>& ours, std::uint64_t now_us);
    // Disconnected: every fight forgotten (a new session starts again).
    void Reset();
    // design-boss-door-entry-0142: where our game has not made the boss, its rooms in CoopBossDoor::RowFor take our
    // Link in through the door's own event. Off by default (boss-door-2): that event, asked by us, led Link away from
    // the door in every logged run and held him; the player's own A at the door leads in. Off: the walk-in line.
    // `starter`: the starter actor's kind for the log ("link" or "door").
    void SetDoorEntry(bool on, std::string starter = "link") {
        door_entry_ = on;
        door_starter_ = std::move(starter);
    }
    bool DoorEntry() const { return door_entry_; }
    // boss-door-2: at a shared start, put our Link in the room and ask the boss's appear setting there where our game
    // has not made the boss. Off by default: the ask is dropped where our save has that event played (an empty arena).
    void SetRoomAsk(bool on) { room_ask_ = on; }
    // build-boss-rally-pd: whether our game's own asks are held for a shared start (off after a held ask failed).
    bool HoldsOn() const { return holds_on_; }

    enum class Phase : std::uint8_t { none, intro, fight, outro, done };
    Phase phase(std::uint8_t boss) const { return boss < fights_.size() ? fights_[boss].phase : Phase::none; }
    std::uint8_t starter(std::uint8_t boss) const { return boss < fights_.size() ? fights_[boss].starter : 0; }
    // Row 136: whether our game's own death of `boss` may still run here: an outro_start of it not yet taken (the
    // next Tick joins it), the wait for its shared start (our held ask, or our join of another's), our ask of it within
    // kJoinUs, its event playing, the wait for our copy to read dead, or any event running in our game (last
    // Tick). Otherwise nothing of ours will run it: CoopBossBeaten::Apply gives the boss's beaten set in its area
    // then. Present thread (the inbox under its lock).
    bool DeathMayRun(std::uint8_t boss) const;
    // U14: the same, as the hold's name for the log (nullptr: nothing of ours will run it).
    const char* DeathHold(std::uint8_t boss) const;
    // enemies-dying-01111: whether `boss`'s death has begun (outro or done) and we are in its area (Here: its room's
    // dungeon scene, or elsewhere, as in the boss rush's DodongoStage, the starter's scene near the starter). Its
    // copy in our game is no copy any more then (SetDyingBosses).
    bool DeathBegunHere(std::uint8_t boss, const Local& local) const;
    // boss-guest-kill-end: another's game told `boss`'s death and we wait for our living copy to die here
    // (WaitForCopy): its last life is given to it now (SetDyingBosses' `told`).
    bool CopyAwaited(std::uint8_t boss) const { return boss < fights_.size() && fights_[boss].wait_copy_since != 0; }
    // bsc-scenes-ledger: whether our game ran the intro / death event of boss index `boss` in this fight (a new
    // intro starts a new fight). Present thread.
    bool IntroRan(std::uint8_t boss) const { return boss < fights_.size() && fights_[boss].intro_ran; }
    bool OutroRan(std::uint8_t boss) const { return boss < fights_.size() && fights_[boss].outro_ran; }
    // fix-gohma-intro-twice-0152: `boss` asks an Appear of its own (Gohma) that our game has not taken in this fight.
    bool AppearDue(std::uint8_t boss) const;
    // fix-gohma-host-no-drop-scene-0152: her owner's game began her Appear and our copy did not ask it itself (our Link
    // does not look up at her): the setting to ask through our copy's performer, so every player in the room sees it.
    // none: not ours to play (not in her room, taken in this fight already, or she is past her wait: a late arrival).
    // wait: an event runs here now, or her body was not read yet; asked after it.
    // Her wait is the last one read (NoteWait): soon after the owner's ask our copy plays the owner's scene animation
    // (C01-...), which says nothing of our game's fight, so the reading of that moment is mostly empty.
    struct Owed {
        enum class What : std::uint8_t { none, wait, ask } what = What::none;
        std::string_view setting = {};
    };
    // fix-gohma-no-drop-0152: `hurt`: she lost life here: her fight is on, nothing owed. Her animation no longer says so
    // ("past her wait" dropped a copy that showed its owner's scene or move at that moment).
    Owed AppearOwed(std::uint8_t boss, bool event_running, bool hurt = false) const;
    // fix-gohma-no-drop-0152: the owner's side. Her Appear is owed to the fight: she is ours, in her own room with our
    // Link in the fight, seen in her wait in this visit and out of it now (NoteWait), unhurt, and no Appear was taken here:
    // her fight would
    // begin with no drop on any screen (a hand-over in the middle of a find: gohma-1d8-run5 B15873 'CeilingMove'). Our
    // game asks it through her own performer; the ask gate marks it for her copies. No timer: a state, asked until taken.
    Owed AppearOwedOurs(std::uint8_t boss, bool event_running, bool hurt) const;
    // Every frame: whether `boss` is in her wait before the fight, as our walk reads her (CoopObjects::
    // LastBossPreBattle; nothing: an event's animation, or not read). Forgotten when our Link is out of her room.
    // fix-gohma-one-starter-0152: `own_event`: our copy runs its own because of our event (the door's cutscene walks
    // it: 'Walk_Start'). "Not in her wait" then, or within kOwnEventStaleUs after it, says nothing of her fight.
    void NoteWait(std::uint8_t boss, std::optional<bool> pre_battle, bool own_event = false, std::uint64_t now_us = 0);
    // fix-gohma-second-in-0152: every frame, the animation `boss` plays in her OWNER's game (ours: our own body's; a
    // copy: its owner's last sample; empty: not known). Whether her drop was played is thus known in every game, not only
    // where an Appear was taken: a player back in the middle of her fight, made her owner, asked her drop again.
    void NoteOwnerShows(std::uint8_t boss, std::string_view animation);
    static constexpr std::uint64_t kOwnEventStaleUs = 1'000'000;  // (put back into its owner's state, and read again)
    // fix-gohma-retry-freeze-0152: nobody stays locked in her drop. Her own Appear asked through our COPY holds our
    // Link while that copy plays it (the find, then C01 to C03: 21 s). A copy that never leaves its pre-battle
    // animation in it plays nothing: the event cannot end (gohma-4313-dieretry1 B34740-46077: 'Pre_Battle_Ceiling_Find'
    // at 60.0 m for over 210 s, our Link held, while her owner's game fought and beat her). After kAppearHangUs of that
    // without a break it is ended with the game's own skip (the only release the game has); the copy then takes its
    // owner's state again. Never her owner's own Appear (its skip leaves her fight half begun, player report #30), and
    // never one whose copy showed an event's animation or was not read (NoteWait's reading: the count starts over).
    static constexpr std::uint64_t kAppearHangUs = 10'000'000;
    // design-unstuck-row-0143: the boss room of a fight in its intro or fight phase (ours or a partner's) whose room is
    // in that scene, or null. Present thread.
    const CoopBoss::Room* FightRoomIn(std::string_view scene) const;
    // bsc-scenes-fix-close-0144: whether the boss's death is under way or over as our game heard it (any game's), and
    // whether our game heard of this fight only at its death or after (Fight::late). Present thread.
    bool DeathBegun(std::uint8_t boss) const { return boss < fights_.size() && fights_[boss].phase >= Phase::outro; }
    // design-final-intro-late-0153 phase 2: his death was heard before our game has his last stage: kept until then
    // (DueStep). The first half here is not dying (CoopBoss::DyingBodies): the sword scene takes it. Present thread.
    bool DeathDue(std::uint8_t boss) const { return boss < fights_.size() && fights_[boss].death_due; }
    bool Late(std::uint8_t boss) const { return boss < fights_.size() && fights_[boss].late; }
    // T1 (design-boss-twinrova-ganondorf-0144): whether our game plays a mid-fight stage change now (a kBosses row with
    // no death event: Twinrova's merge, Ganon's sword and bind). CoopBoss::Local::stage_scene. Present thread.
    bool StageChangePlaying() const;
    // Whether the cutscene that plays in our game now is being skipped to follow the others (Skip).
    bool Skipping() const { return playing_ && playing_->skip; }

private:
    struct Fight {
        Phase phase = Phase::none;
        std::uint8_t starter = 0;  // the intro's starter (player number)
        bool had_in = false;       // boss-fight-reset: somebody was seen in this fight (Settle)
        bool starter_left = false;  // boss-story-leavers: they left before our game took the intro (LeaverStep)
        std::uint8_t outro_by = 0;
        bool outro_left = false;    // ... whose death it was left during it (Settle)
        std::string scene;
        std::optional<Vec> starter_at;
        std::uint64_t at = 0;      // when the phase began
        std::uint64_t asked_at = 0;  // we asked our game for its event (0: not)
        bool chatted = false;
        unsigned moves = 0;
        unsigned move_rounds = 0;  // fix-boss-entry-giveup-0143: times the tries started over (kMoveRounds)
        std::uint64_t moved_at = 0;
        bool claimed = false;      // we sent our heart claim (or our pickup was seen)
        std::int32_t base = 0;     // our maximum when the boss's death was heard or started (0: unread)
        std::int32_t heart = 0;    // the server's answer (0: none yet)
        std::uint8_t heart_by = 0;
        std::uint64_t wait_copy_since = 0;  // the setting waits for our copy to read dead (0: not)
        bool death_played = false;          // our game took its death (flow or setting): never a second one here
        bool refused_said = false;          // a late ask of it was logged (once per fight)
        std::uint64_t stage_refused_since = 0;  // fix-ganondorf-end-black-0144: our ask of a stage death first refused
        std::uint32_t stage_asks = 0;           // ... and asked again since
        bool unmade_said = false;           // row 361: the no-move line was logged (once per fight)
        // fix-phantom-intro-replay-0152: our game's intro of this fight is over (played or skipped) and its event-appear
        // boss has been there since: a second ask is a replay, refused. Off once the boss is gone kIntroUnmadeUs (a
        // reload, a walk out): the next ask makes him again, so it plays (player report #30). unmade_since: 0 not gone.
        bool intro_over = false;
        std::uint64_t unmade_since = 0;
        // fix-copy-end-boss-made-0153: a body of his was on the walk at some tick since that end. Off the walk (away) he
        // refuses the ask only then: a body of an earlier entry gone before the end was never this fight's boss.
        bool made_since_intro = false;
        bool intro_refused = false;       // the last Tick refused a second ask of it
        bool intro_refused_said = false;  // ... and the log said so (once per fight)
        bool intro_ran = false, outro_ran = false;  // bsc-scenes-ledger: our game ran its intro / death event
        // fix-gohma-intro-twice-0152: our game took the boss's own Appear in this fight (AppearDue), and it ended here:
        // our copy's next ask of it is refused. Both forgotten once our Link is out of the fight (a wipe, a walk out).
        bool appear_taken = false;
        bool appear_over = false;
        // bsc-scenes-fix-close-0144: the fight was unknown here (phase none) when its death or heart came: our game
        // joined or rejoined (a Reset at a reconnect) after its start, so no intro could run here (report 898).
        bool late = false;
        CoopBossDoor::Entry door;  // design-boss-door-entry-0142: our door entry in this fight (one at most)
        bool door_said = false;    // its fallback chat line was said (once per fight)
        bool past_door_said = false;  // fix-boss-sync-entry-0151: "past its door: no door entry" logged (once a fight)
        // build-boss-rally-pd: the shared start of this phase (intro or outro). start_at: when every game asks it (0:
        // not scheduled, today's rules); join_at: our Join waits for it (0: none waiting); held: our own refused ask,
        // asked at start_at (empty: none); held_kind; reask_at: the boss's own held ask asked by name then (0: not);
        // held_done: our game took it after the hold (or it failed); joined: we were in the area at the start (or are
        // the starter); late_said: the late arrival's line; setting_at: our intro setting is asked then (0: not).
        std::uint64_t start_at = 0;
        std::uint64_t join_at = 0;
        Kind join_kind = Kind::intro;
        std::string held;
        Kind held_kind = Kind::intro;
        std::uint64_t reask_at = 0;
        bool held_done = false;
        bool joined = false;
        bool late_said = false;
        std::uint64_t setting_at = 0;
        std::uint64_t asked_owner_at = 0;  // C2: our copy's held ask asked the boss's owner to start it then (0: not)
        std::string asked_owner_name;      // E2: that ask's name (a stage change: asked by us if no start comes)
        // build-boss-morpha-room-0144 (A1): our Link was in the room (InRoom) in this scene and has not left it
        // through its door since (CoopBoss::StillInside): a corner outside the circle is no reason to move him.
        bool was_in = false;
        // fix-twinrova-join-stage2-0144 (a mid-fight stage change row only): our game took this stage's event itself
        // (it is past it here), and our own asks of it as a game that was not there when the others went past it.
        bool stage_here = false;
        std::uint32_t catch_asks = 0;
        std::uint64_t catch_at = 0;
        // fix-boss-end-hold-0144: our boss's own death ask awaited (0: not); the death flow alone asked after a refusal
        // or that wait (once a fight: a held ask is refused every frame); refused asks of it seen (lines bounded).
        std::uint64_t own_wait_since = 0;
        bool flow_fallback = false;
        std::uint32_t not_taken = 0;
        bool death_due = false;  // design-final-intro-late-0153 phase 2 (Boss::own_intro only): DeathDue
        std::vector<std::uint8_t> death_done_by;  // ... whose games played that death: their next intro is a new fight
    };
    struct Playing {
        std::uint8_t boss = 0;
        Kind kind = Kind::intro;
        bool skip = false;
        bool seen = false;  // our game has run it (its end counts only then)
        // Our game asked it as the boss's own setting (Gohma's InsideTheDekuTree_BossAppear), not the flow:
        // the fight's own start in our game, never skipped (boss-fix, player report #30).
        bool own_setting = false;
        bool own_appear = false;  // ... and it is her own Appear (kAskScenes), not a room's appear setting
        // fix-gohma-retry-freeze-0152: ... asked through our copy of another player's boss; and since when that copy
        // has shown a pre-battle animation in it without a break (0: not now). kAppearHangUs.
        bool copy_appear = false;
        std::uint64_t wait_since = 0;
        bool kept_said = false;  // logged once that it is not skipped
        std::uint64_t started_at = 0;  // the design, C3: when our game took it
        std::uint64_t skip_since = 0, skip_at = 0;
    };
    void Take(const coop::protocol::Message& m, const Local& local, std::uint64_t now_us, Actions& out);
    void Ours(const Request& r, const Local& local, std::uint64_t now_us, Actions& out);
    void Join(std::uint8_t b, Kind kind, const Local& local, std::uint64_t now_us, Actions& out);
    void WaitForCopy(std::uint8_t b, const Local& local, std::uint64_t now_us, Actions& out);
    void WaitForOwnAsk(std::uint8_t b, const Local& local, std::uint64_t now_us, Actions& out);
    void LetAsk(std::uint8_t b, const Local& local, Actions& out) const;
    bool Here(std::uint8_t b, const Local& local) const;
    std::int32_t Base(const Local& local) const;
    void Say(Actions& out, std::uint8_t b, coop::protocol::BossSceneKind kind, const Local& local,
             std::uint16_t start_in_ms = 0) const;
    void Skip(const char* why, std::uint64_t now_us, Actions& out);
    // build-boss-rally-pd: our held ask refused at the request: we start this phase for the area at a shared time.
    void StartHeld(std::uint8_t b, Kind kind, const Request& r, const Local& local, std::uint64_t now_us, Actions& out);
    // ... and each tick: the held ask at its time, a Join waiting for its time, the intro setting after our move.
    void ScheduleStep(std::uint8_t b, const Local& local, std::uint64_t now_us, Actions& out);
    std::uint32_t Holds(const Local& local) const;
    std::uint16_t LeadMs(const Local& local) const;
    // fix-twinrova-join-stage2-0144: a stage change the others went past while our game was not there (it joined,
    // came back or walked in late) and that our game, still in the stage before, never ran: its own event asked here.
    void CatchUpStage(std::uint8_t s, const Local& local, std::uint64_t now_us, Actions& out);
    void ForgetStages(std::uint8_t boss);
    // fix-twinrova-wipe-catch-up-0153: past a stage is what stands (or plays) in our game now, told on another game's
    // question; asked each time our game makes the boss again in a fight that is on.
    bool PastStage(std::size_t st, const Local& local) const;
    void TellStagesPast(const coop::protocol::BossScene& s, const Local& local, Actions& out) const;
    void AskStages(std::uint8_t b, const Local& local, Actions& out);
    // ... a question asked once that our game cannot answer this moment (no scene read: a menu, a load; or the merge just
    // over and the fused body not walked yet): answered once that body stands here, within kStagesWaitUs.
    struct StagesAsk {
        coop::protocol::BossScene ask{};
        std::uint64_t until = 0;
    };
    void StagesUnsure(const coop::protocol::BossScene& s, const Local& local, std::uint64_t now_us);
    void StagesAskedStep(const Local& local, std::uint64_t now_us, Actions& out);
    std::vector<StagesAsk> stages_asked_;
    // design-final-intro-late-0153 (Boss::own_intro): our game took its own intro; another game took its own.
    void OwnIntro(std::uint8_t b, const Local& local, std::uint64_t now_us, Actions& out);
    void HeardOwnIntro(const coop::protocol::BossScene& s, const Local& local, std::uint64_t now_us, Actions& out);
    // ... phase 2: his death heard before our second half stands: kept (DueDeath), the stages before it marked past
    // (StagesPast), asked once they ran here (DueStep, once a Tick).
    bool DeathComesLater(const coop::protocol::BossScene& s, const Local& local, std::uint64_t now_us) const;
    void DueDeath(const coop::protocol::BossScene& s, const Local& local, std::uint64_t now_us, Actions& out);
    void StagesPast(std::uint8_t b, std::uint64_t now_us);
    void DueStep(std::uint8_t b, const Local& local, std::uint64_t now_us, Actions& out);
    // ... and dropped when a player whose game played it starts the fight again (HeardOwnIntro).
    void DropDueForNewFight(std::uint8_t b, std::uint8_t player, const Local& local, std::uint64_t now_us, Actions& out);
    // fix-twinrova-merge-0144: the sisters' merge when both died with no hit read (MergeStep, once a Tick).
    void MergeStep(const Local& local, std::uint64_t now_us, Actions& out);
    struct MergeWait {
        std::uint64_t dead_since = 0;  // both sisters read dead since (0: not)
        std::uint32_t sets = 0;        // merge flags set this fight (kMergeSets at most)
        std::uint64_t set_at = 0;
        bool body_asked = false;       // P2: the merge asked through a sister's performer after the wait
        std::uint64_t named_at = 0;    // P2: Join / CatchUpStage asked the merge by name (0: not, or answered)
        bool named_body = false;       // P2: ... and asked it through a sister's performer after that
    };
    MergeWait merge_;
    // design-boss-door-entry-0142: the door entry of fight `b` this tick (when started and not over).
    void DoorStep(std::uint8_t b, const Local& local, const std::vector<Request>& ours, std::uint64_t now_us,
                  Actions& out);
    // The room's door for a door entry here (CoopBossDoor::RowFor, while on), or null.
    const CoopLiveEvents::BossDoor* DoorFor(const CoopBoss::Room& room) const {
        return door_entry_ ? CoopBossDoor::RowFor(room.index) : nullptr;
    }

    // boss-fight-reset: who is in each boss's fight, told by BOSS_ROOM (past the door: in; in_room alone: maybe only at
    // the door, their place decides; left: out), PLAYER_LEFT, and for our own Link (bit 0) read from our game. A fight
    // nobody is in any more is over for every game, also one elsewhere: its record goes back to none, so the next one
    // has its shared start. A player who is loading or in a menu stays in until their game says left.
    void OursIn(const Local& local, std::uint64_t now_us);
    void HeardRoom(const coop::protocol::BossRoom& m, const Local& local, Actions& out);
    bool AnyIn(std::uint8_t b, const Local& local) const;
    void Settle(std::uint8_t b, const Local& local, Actions& out);
    // boss-story-leavers: our own intro of row b is still to come (the shared start's wait, our own held
    // ask, our ask not taken yet).
    bool IntroToCome(std::uint8_t b, std::uint64_t now_us) const;
    // ... and once it runs or can not come any more, with its starter gone: the fight.
    void LeaverStep(std::uint8_t b, std::uint64_t now_us, Actions& out);
    std::array<std::uint32_t, kBossCount> in_{};    // bit: player number (0: our own Link)
    std::array<std::optional<bool>, kBossCount> wait_{};  // NoteWait's last reading in this visit
    std::array<bool, kBossCount> waited_{};  // ... and whether one said "in her wait" in this visit
    // NoteOwnerShows, in this visit: she waits; an event's animation came after (her drop, or the door's cutscene); her
    // fight followed it in that owner's game (dropped); first seen past her wait.
    enum class HerStart : std::uint8_t { unknown, waits, dropping, dropped, on_already };
    std::array<HerStart, kBossCount> her_start_{};
    std::array<bool, kBossCount> wait_now_{};  // NoteWait's newest reading is "a pre-battle animation" (kAppearHangUs)
    std::array<std::uint64_t, kBossCount> own_event_at_{};  // NoteWait's own_event, last
    std::array<std::uint32_t, kBossCount> near_{};  // ... said in_room only
    // A dropped connection (PLAYER_LEFT timed_out): they may be back within the server's seat hold, still in the room,
    // so they stay in (near_) that long unless their place says otherwise. 0: not dropped. Index: player number.
    void EndDrops(const Local& local, std::uint64_t now_us);
    std::array<std::uint64_t, 32> dropped_until_{};
    bool ours_dead_ = false;                        // our Link's life read 0: the next load is a Game Over's
    std::optional<std::uint64_t> dead_unread_since_;  // ... and no scene read since (CoopBoss::kDeadLoadUs)

    std::array<Fight, kBossCount> fights_{};  // one per Bosses() entry
    std::optional<Playing> playing_;  // the boss event our game runs now
    bool event_ = false;
    std::optional<std::int32_t> max_life_;  // last tick's
    std::uint64_t last_now_ = 0;
    bool door_entry_ = false;
    bool room_ask_ = false;
    std::string door_starter_ = "link";
    bool ours_now_ = false;  // fix-gohma-one-starter-0152: the boss here is ours (this tick's Local::boss_ours)
    bool holds_on_ = true;  // build-boss-rally-pd: off for the session once a held ask was not taken
    std::uint32_t last_hold_ = 0;
    std::array<std::array<std::uint64_t, 2>, kBossCount> played_at_{};  // C4: when our game's intro / death ended  // ... and the asks the last Tick held (a refused ask of one of them is ours to start)

    mutable std::mutex inbox_mutex_;
    std::vector<coop::protocol::Message> inbox_;
};

const char* PhaseName(Director::Phase phase);

} // namespace CoopBossScenes
