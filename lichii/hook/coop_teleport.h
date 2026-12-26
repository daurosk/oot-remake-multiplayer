// SPDX-License-Identifier: GPL-3.0-or-later
//
// /teleport <player> in chat (docs/setup.md "Chat commands"). No emulator
// code: coop_teleport_game.cpp reads the game, sends JOIN_PARTNER and moves
// Link; this parses the command, decides what is refused and when to move.
// Tested in tests/lichii/teleport_test.cpp.
//
// The flow, on JOIN_PARTNER (docs/protocol.md "Join partner"), no new message:
// 1. "/teleport sa" picks the player (whole name first, then a unique start
//    of a name, or the number), checks our own game (Trip::Start) and sends a
//    request to that player.
// 2. That player's game answers (AnswerFor): accept with its scene, its last
//    grounded place (Grounded: where it last stood still on its feet, so we
//    never land in a wall or in mid-air) and its rotation; or refuse (busy:
//    loading, an event, no Link; cannot warp: its boss fight).
// 3. On accept (Trip::Accepted): the same scene moves our Link there at once;
//    another scene asks the game's scene change, at that scene's entrance
//    start point nearest the player (NearestStart), the way a loading zone
//    does: by default the loading zone's own event Dm_SY_BancChangeGo with
//    NextBanc, NextStartPos and the entrance's arrival event (ArrivalEvent),
//    started by our Link (map_event; teleport-direct-0116). It is asked again
//    3 s after the last event ended (never while the game reserved our scene,
//    row 329), at most kMaxEventAsks times, until the
//    game takes it (it starts loading, or empties the request), then waits
//    for the scene to settle, asks the player again for where it stands now,
//    and moves there (in a dungeon into any room: moving Link loads his room,
//    teleport-197). LICHII_COOP_TELEPORT_EVENT=0 (no map_event): the
//    String64s Sequence_ReservedNextBanc and ...NextStartPosName are written,
//    asked again every 0.5 s, and the game takes them when an event of the
//    player's own (a talk, a sign) ends (docs/scenes.md "Free-play scene
//    change", #197).
// Another scene with no start point known is refused: without one the game
// keeps the old scene's start name, which the new scene does not have, and
// the picture stays black after the load (docs/scenes.md "The start point").
// Refused before anything is sent: our own event, loading, our boss fight,
// a scene of the other age (X_Child / X_Adult) than our Link's.
#pragma once

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

#include "coop/protocol/messages/session.hpp"
#include "coop_rooms.h"

namespace CoopBoss {
struct Room;
}

namespace CoopQuests {
struct FightBox;
}

namespace CoopTeleport {

struct Vec {
    float x = 0.0f;
    float y = 0.0f;  // height
    float z = 0.0f;
};

// Whether the game draws `to` while our Link stands at `from` in `scene`: a
// dungeon has only the rooms around Link loaded. In a dungeon both must be in
// one room of the puppet pack's room table, else (no table) within kNearMove;
// outside dungeons always. Used by the down-but-not-out spectate camera
// (coop_dbno_game.cpp), which looks at a teammate without moving Link.
// Not a rule for moving Link (issue 197, teleport-197): moving Link loads the
// room he is put in, right after a scene change too. The "next to" move into
// another room of a dungeon was refused from 2026-11-12 (blamed on bigrun4's
// black, held picture), but that lock came from the request emptied too early
// (teleport-b3, the same lock with no move); in big-run-0117 B itself was put
// from the Deku Tree's entrance into the slingshot room on 2F right after its
// load by the same move (CoopBoss::MoveLink) and the room was drawn.
enum class MoveCheck : std::uint8_t {
    ok,
    other_room,  // the room table puts `to` in another room of the dungeon
    too_far,     // no room known for one of them, and farther than kNearMove
};
inline constexpr float kNearMove = 10.0f;  // game units (about metres)
MoveCheck CheckMove(const CoopRooms::Table& rooms, std::string_view scene, const Vec& from, const Vec& to);

// The entrance start point of `scene` nearest `to` (coop_start_points.inc,
// written from the game's scene files by tools/puppet_pack/start_points.py).
// Nothing for a scene we have no start point of.
std::optional<std::string> NearestStart(std::string_view scene, const Vec& to);
// design-unstuck-row-0143: the same, but never a start point Inside `not_inside` (null: any).
std::optional<std::string> NearestStart(std::string_view scene, const Vec& to, const CoopBoss::Room* not_inside);
// A start point's place (nothing: no such start point in the table).
std::optional<Vec> StartPlace(std::string_view scene, std::string_view start);

// Whether `scene` is a scene name the game has, as far as the code knows: every scene of coop_start_points.inc
// (the entrance scenes) and the boss-rush interval room. Exact match, case and all. The test warp checks it before
// it writes a scene into the game (a name the game does not have, such as "Market" for Market_Child, crashed a game
// worker right after the load began, 2026-11-23). A scene the list lacks is a scene to add there, not to let through.
bool IsKnownScene(std::string_view scene);
// design-darklink-black-after-win-0144: a boss rematch stage (the 25 stages + BossRushIntervalRoom of the generated hall
// list, CoopKillGate::IsHall), where the game's statue flow lends the rematch's gear and gives the player's own back at
// its end. A co-op trip into or out of one skips that swap (win there = no gear, 0 of 0 life, a black load; out of one =
// the lent gear kept). EnemyMuseum (the statues' hall) keeps the player's own gear: not one.
bool LentGearScene(std::string_view scene);
// The first start point the list has for `scene` (a boss stage has just one, named like the scene): what a warp with no
// entrance uses. Nothing for a scene the list lacks.
std::optional<std::string> DefaultStart(std::string_view scene);
// The known scenes that `name` is the start of (a name given without its age: "Market" gives Market_Adult and
// Market_Child), for the "did you mean" of an error. At most `most`, in list order.
std::vector<std::string> ScenesLike(std::string_view name, std::size_t most = 6);

// The arrival event (BootEventName of Dm_SY_BancChangeGo) of the entrance at `start` in `scene`: the one the game's
// own entrance there names (a few have their own, e.g. Kakariko's Dm_SY_BancChangeArrive_KakarikoVillage_01, as
// Longshot's teleport table took them from the game), else the plain Dm_SY_BancChangeArrive.
std::string ArrivalEvent(std::string_view scene, std::string_view start);

// Whether the arrival at `start` in `scene` has a starter: false only for a row of coop_start_points.inc whose scene
// has no entrance actor (FieldAndDungeonEntranceEventRequestActor) of that name: the 25 boss stages and EnemyMuseum.
// A start the list lacks is taken to have one (nothing of the game's reservation is changed for it).
bool ArrivalHasStarter(std::string_view scene, std::string_view start);

// Issue 289. Dm_SY_BancChangeGo reserves the arrival event's starter by the start's name
// (Sequence_ReservedEventStarterName = its argument NextStartPos), and after the load Sequence/AfterChangeBanc.module
// looks the entrance actor of that name up (SeqQueryEventSubstituteStarterMgrTryGetActor). A boss stage has none:
// the arrival event never began there (no event after the load in three runs' logs) and the module's
// SeqExecuteWaitEventStart kept the loading fade up for good. The game's own entries to those stages reserve the
// starter '' (DreamBossStage's EventReserveBancChange: EventStarterName ''), which the module answers by asking the
// arrival event at once with no starter. So for a start with no entrance actor the reserved starter is emptied after
// the game's event wrote it: the same reservation the game makes. Pure: the glue reads the flags and writes.
class ArrivalStarter {
public:
    // Our map change event was asked for `scene` at `start`. Nothing to do (not active) when that start has a starter,
    // unless `always` (ArrivalWatch's retry: the arrival never began with the starter the game reserved).
    void Begin(std::string_view scene, std::string_view start, std::uint64_t now_us, bool always = false);
    // Once a frame while active, with the game's Sequence_ReservedNextBanc, Sequence_ReservedEventStarterName and
    // Sequence_IsLoadingBanc (nothing: not read). True: write '' into Sequence_ReservedEventStarterName now.
    bool Tick(const std::optional<std::string>& reserved_banc, const std::optional<std::string>& reserved_starter,
              bool loading, std::uint64_t now_us);
    bool active() const { return active_; }
    int writes() const { return writes_; }  // '' asked so far for this map change
    const std::string& scene() const { return scene_; }
    const std::string& start() const { return start_; }

    // The game's event reserves within its fade; never seen in this time, the event was not taken.
    static constexpr std::uint64_t kUnseenUs = 10'000'000;
    // Seen: the reservation is the game's until its load ended and it cleared it; a load never takes this long.
    static constexpr std::uint64_t kSeenUs = 120'000'000;

private:
    bool active_ = false;
    bool seen_ = false;    // the game's reservation of our scene was read
    bool loaded_ = false;  // a load ran since
    int writes_ = 0;
    std::uint64_t since_us_ = 0;
    std::string scene_, start_;
};

// Rows 289 + 329b (respawn-289): a watchdog on every map change event of ours (a /teleport to another scene, the
// respawn beside a partner elsewhere, the respawn's entrance when it could not be a place move, the play-test warp).
// Our Go event always reserves its arrival event (BootEventName), so a trip that arrived always has an event begin
// after its load; the black of rows 289/329b is a load that ended with no event ever beginning and the loading fade
// kept closed (Sequence/AfterChangeBanc's SeqExecuteWaitEventStart). Nothing watched that before: black for good.
// Now, kStuckUs after the load ended with no event begun and the game's reservation of our scene still standing, the
// map change is asked again (Retry) with the arrival's starter emptied: the reservation the game's own entries make
// where no entrance actor answers, the one that let the arrival begin in game (row 289). At most kMaxRetries; then
// given up with a line for the player. Pure: the glue reads the flags and acts.
//
// fix-arrival-giveup-residual-0152 (row 2104): a retry the game never took ended as untaken, in silence, with the
// picture still black: now the next retry, or gave_up with its line. And an event that begins while the retry waits
// (or after its ask, our scene not reserved) is the first arrival, late: arrived, the retry is not asked any more.
class ArrivalWatch {
public:
    enum class Act : std::uint8_t {
        none,
        arrived,  // an event (the arrival) began after the load: over
        retry,    // ask the map change event to scene()/start() again, its arrival starter emptied (the watch waits
                  // for that ask: Begin with retry; not asked within kRetryWaitUs = gave_up, never silence)
        gave_up,  // still no arrival after kMaxRetries asks, or a retry never asked: over
        untaken,  // the game never reserved our scene: over (Link was never moved; nothing black)
    };
    static constexpr std::uint64_t kUnseenUs = ArrivalStarter::kUnseenUs;
    // A load ended with no event begun for this long. The arrival event begins within about a second after a load
    // (dungeon respawns, warps in the logs); AfterChangeBanc's own fallback for a starter it cannot get waits 120
    // frames (4 s at 30 fps) and then asks the event with no starter: past both.
    static constexpr std::uint64_t kStuckUs = 8'000'000;
    static constexpr int kMaxRetries = 2;
    // A load that never ends (a slow PC loads for a minute, row 366): no retry in the middle of it; over after this.
    static constexpr std::uint64_t kLoadCapUs = 300'000'000;
    // A retry not asked within this (no free frame, our Link's actor missing: row 329b's scene with no Link) is given
    // up. The glue holds the retry while it cannot be asked (want_map, about 5 s of busy frames), so past that.
    static constexpr std::uint64_t kRetryWaitUs = 15'000'000;

    // Our map change event was asked for `scene` at `start`. `retry`: our own Retry asked again (the count is kept).
    void Begin(std::string_view scene, std::string_view start, std::uint64_t now_us, bool retry = false);
    // Each frame while active: the game's Sequence_ReservedNextBanc (nothing: not read), Sequence_IsLoadingBanc and
    // whether an event runs (our Link's or any).
    Act Tick(const std::optional<std::string>& reserved_banc, bool loading, bool event, std::uint64_t now_us);
    bool active() const { return active_; }
    bool retry_pending() const { return pending_; }  // a retry was handed out and not asked yet
    int retries() const { return retries_; }
    const std::string& scene() const { return scene_; }
    const std::string& start() const { return start_; }

private:
    bool active_ = false;
    bool seen_ = false;     // the game's reservation of our scene was read
    bool loaded_ = false;   // a load ran since
    bool pending_ = false;  // Act::retry handed out, waiting for its Begin(retry)
    bool again_ = false;    // this ask is a retry: the picture is black already
    bool event_ = false;    // again_, not seen_: an event ran since the ask
    Act Again(std::uint64_t now_us);  // the next retry, or gave_up
    int retries_ = 0;
    std::uint64_t since_us_ = 0;     // Begin, then the reservation seen, then the load's end
    std::uint64_t load_us_ = 0;      // the load began
    std::string scene_, start_;
};

// The respawn 'to the entrance' (Down but not out): always our own scene again, so a place move to the entrance's
// start point nearest us (CoopBoss::MoveLink: the move loads Link's room), not a map change: no load, no arrival
// event, nothing that can stay black (respawn-289; the map change it was before stayed black in boss stages, row
// 289). The map change event is kept only as the fallback when the move cannot be asked.
//
// fix-respawn-no-escape: never out of our own fight. The game arms its NoEscape box there: a move to the entrance had
// it ask OutOfNoEscapeArea ("Cannot exit right now.") and warp Link back into the room. So up inside it: at the boss
// fight's arrival spot (as Unstuck), or where we lay when the fight has no room of ours (a mini-boss, the ship).
struct EntranceRespawn {
    enum class Kind : std::uint8_t { entrance, fight_arrival, in_place };
    Kind kind = Kind::entrance;
    std::string scene;
    std::string start;  // empty when not at the entrance: no map change as the fallback either
    std::optional<Vec> place;  // the start point's position: the place move
};
// Nothing when our scene, place or a start point of the scene is not known.
struct Local;
// fight_room: a fight's room in our scene (Director::FightRoomIn; null: none). self: our player number.
// boss_made: our game has made that room's boss, dead since or not (nothing: not read).
std::optional<EntranceRespawn> PlanEntranceRespawn(const Local& local, const CoopBoss::Room* fight_room = nullptr,
                                                   std::uint8_t self = 0,
                                                   std::optional<bool> boss_made = std::nullopt);

// A chat line that is a command, not chat. "/teleport" alone lists players.
struct Command {
    enum class Kind : std::uint8_t { list, go, unstuck };  // unstuck: "/unstuck" (design-unstuck-row-0143), no argument
    Kind kind = Kind::list;
    std::string name;  // go: what the player typed after the command
};

// Nothing for text that is chat (sent as is). "/teleport", "/teleport x",
// any case; also "/tp".
std::optional<Command> Parse(std::string_view text);

struct Player {
    std::uint8_t number = 0;
    std::string name;  // the nickname; may be empty
};

struct Found {
    std::uint8_t number = 0;  // 0: not found, see `error`
    std::string name;         // as shown
    std::string error;        // the chat line when not found
};

// Whole name (any case) first, then a unique start of a name, then "2" or
// "P2". Never ourselves.
Found FindPlayer(std::string_view wanted, std::span<const Player> players, std::uint8_t self);

// "players: Saria (2), Mido (3)": the line "/teleport" alone shows.
std::string ListLine(std::span<const Player> players, std::uint8_t self);

// Our own game, read each frame.
struct Local {
    std::optional<std::string> scene;
    std::optional<Vec> position;
    std::optional<coop::protocol::Quat> rotation;
    std::optional<coop::protocol::Age> age;
    bool event = false;     // an event (cutscene, talk) has control
    bool fighting = false;  // our boss fight runs (CoopBoss)
    // The fight's NoEscape box that holds us (CoopQuests::BoxAround), or null: read for a respawn only.
    const CoopQuests::FightBox* fight_box = nullptr;
    // The game's Sequence_ReservedNextBanc this frame (nothing: not read) and
    // Sequence_IsLoadingBanc (BeforeChangeBanc sets it while a scene loads).
    std::optional<std::string> reserved_banc;
    bool loading_banc = false;
    // teleport-load-0130: the game's - or + menu is in front. Main.module's selector runs its MinusMenu / PlusMenu case
    // then, never its Event case (docs/scenes.md "How the game changes scene"), so a map change event that runs under
    // the menu (the host's "world runs in menus", row 299) reserves its scene but the load waits for the menu to close.
    bool menu = false;
    // teleport-load-0130: Sequence_ControlInEvent is ChangeBancOnEvent: the game's own event has asked the load of the
    // reserved scene and waits for it (Event.module runs ChangeBancOnEvent.module). Emptying the reservation then
    // strands that event: black picture, event on, no load, forever (owner's game 2026-12-03).
    bool load_pending = false;
    // rca-trial-start-warp-0144: our Link's actor exists (PlayerReading::link_actor). The scene and place are read
    // from the GameUI copy, which outlives Link (issue #341): after a load they come 80-100 frames before he stands,
    // and a map change event asked then has no Link to bind and is lost.
    bool link = false;
    // fix-trial-age-pick-black-screen-0152: the Trial of Courage party's pause holds the world (CoopRogue::PartyHeld):
    // the game takes an event asked now, fades out and stands still there, black, for as long as the pause lasts.
    bool world_held = false;
    // fix-trial-first-shrine-elsewhere-0152 (LinkHome): `position` is not our Link's place in `scene`: a load named the
    // new scene and the Link of the scene before still stands (or only the place he left is there to read).
    bool not_here = false;
    // warp-held-softlock: our Link is in another player's hands or thrown by them, holds another player, or was so
    // a moment ago (HandsGate). A map change event that begins in the hands never ends: the event waits for
    // our Link, whom the carrier copy's Lifter holds, and no let-go may be called in our own event (row 448).
    bool in_hands = false;
};

// fix-trial-first-shrine-elsewhere-0152: which scene our Link stands in. A load may name the new scene up to 2 s before
// it takes the old Link away, no event on: he stands still at his old place under the new scene's name.
// fix-teleport-always-busy-0152: every load takes our Link off the actor list and puts one back, but not always a new one:
// the same actor may come back with the same address and the same id (Forest Temple to Gerudo Training Ground, one
// age). So a Link belongs to the scene he was first seen in since he last came: a new id, or gone and back.
class LinkHome {
public:
    // Gone: this many looks in a row without him over this long (one failed read is no load), or no look at all for
    // kUnaskedUs (no session: what happened since is not known).
    static constexpr std::uint64_t kGoneLooks = 2;
    static constexpr std::uint64_t kGoneUs = 300'000;
    // (Long: a slow PC may freeze for seconds in a load, the old Link there before and after it.)
    static constexpr std::uint64_t kUnaskedUs = 10'000'000;
    // Seen all this time under one other name: it is his scene, however he came (the old Link stands 2 s at most).
    static constexpr std::uint64_t kStandsUs = 10'000'000;
    // The most one look adds to the two times above: a freeze is no time he was seen, or gone.
    static constexpr std::uint64_t kLookMostUs = 500'000;

    // One look at the game's Links begins (a walk of the actor list, a frame), Links there or not, the scene named or not.
    void Look(std::uint64_t now_us);
    // In that look: our Link's actor and its id (either 0: none, or not read) and the scene read with it ("": no name).
    // True: he stands in it.
    bool Here(std::string_view scene, std::uint64_t address, std::uint32_t id);

private:
    struct Seen {
        std::uint64_t address = 0;
        std::uint32_t id = 0;
        std::string scene;
        std::uint64_t look = 0;      // the last look with him, and when
        std::uint64_t at_us = 0;
        std::string other;           // the other name he is seen under, since when
        std::uint64_t other_us = 0;
    };
    std::uint64_t look_ = 0;
    std::uint64_t now_us_ = 0;    // our own clock: the looks' time, each at most kLookMostUs
    std::uint64_t asked_us_ = 0;  // the last look's real time
    bool unasked_ = false;        // no look for kUnaskedUs before this one
    std::vector<Seen> seen_;  // the newest last: ours, and split screen's other Links, which a walk lists by the same names
};

// The game's own hold as last read on its main thread: whether a Lifter there holds (a player's copy our Link, or our
// Link's own a copy), and how many steps have read it (0: nothing reads it).
struct GameHold {
    bool holds = false;
    std::uint64_t steps = 0;
};

// Local::in_hands: from the lift (`lift`: ours by our own state) until the game itself no longer holds (GameHold: the
// drop is made by later game steps, and may fail), kStandSteps more steps have read so, and kStandUs has passed (the
// landing). A main thread that stands still takes no step: still in the hands. MapAsk::kHoldUs is the way out of a
// Lifter that never lets go. `game` nothing (no session): kStandUs only.
class HandsGate {
public:
    static constexpr std::uint64_t kStandUs = 1'000'000;
    static constexpr std::uint64_t kStandSteps = 10;
    bool Tick(bool lift, const std::optional<GameHold>& game, std::uint64_t now_us) {
        const bool read = game && game->steps != 0;
        if (lift || (read && game->holds)) {
            seen_ = true;
            last_us_ = now_us;
            steps_ = read ? game->steps : 0;
        } else if (seen_ && now_us - last_us_ >= kStandUs && (!read || game->steps - steps_ >= kStandSteps)) {
            seen_ = false;
        }
        return seen_;
    }

private:
    bool seen_ = false;
    std::uint64_t last_us_ = 0;
    std::uint64_t steps_ = 0;
};

// Whether a map change of ours (a MapAsk still held, a Trip on its way) waits only for the hands to let go: the lift
// is ended now (CoopLiftPlayerGame::LetGo). Not under a menu, an event, a load or a held world: nothing is asked then.
bool LetGoWanted(const Local& local, bool map_held, bool travelling);

// carried-warp-269: an event the GAME asks for (its own teleport, a loading zone, a story scene) while another player
// holds our Link. The gates above hold only our own asks; the game's went through, waited for ever for a Link the
// carrier copy's Lifter keeps, and the picture stayed black. Asked for at the event request (main+0xd7a820): refused
// there (the manager's own "not taken"), the lift let go, then asked again by us, as an area trigger asks once.
// Only our Link HELD by another: a carrier's own events are the game's (row 448).
enum class HeldNow : std::uint8_t {
    free,
    landing,  // out of the hands (thrown, let go) and not standing yet: only a map change waits
    hands,    // in the hands: every event waits
};
inline constexpr std::string_view kMapChangeEvent = "Dm_SY_BancChangeGo";
// Whether the game's request of `name` is refused now. A void-out (or any other scene) of a thrown Link goes through:
// no Lifter holds it any more.
bool HeldRefuses(HeldNow held, std::string_view name);
// An event its own asker asks for every frame while its reason lasts (the void-out, the edge of the map): refused in
// the hands, never asked again by us, as its reason may be over once our Link stands.
bool AskerRepeats(std::string_view name);

// One such request, copied before it is refused.
struct HeldAsk {
    struct Arg {
        std::string name;
        std::optional<std::string> text;  // a string; none: a bool
        bool flag = false;
    };
    std::string name;
    std::vector<Arg> args;
    std::uint64_t starter = 0;  // the actor linked as its starter, 0 none
    bool whole = true;          // false: something in it could not be copied: not asked again by us
    const Arg* Find(std::string_view arg) const;
};

// The held requests that are not map changes (those go to MapAsk), asked one by one once our Link stands.
class HeldAsks {
public:
    static constexpr std::uint64_t kMostUs = 20'000'000;   // of waiting, not counted under a held world or a menu
    static constexpr std::size_t kMost = 4;
    // False: already kept, or no room.
    bool Keep(HeldAsk ask, std::string scene, std::uint64_t now_us);
    // The game took this event after all (its asker asked again): not asked by us. True: one was kept.
    bool Taken(std::string_view name);
    bool empty() const { return kept_.empty(); }
    bool Has(std::string_view name) const {
        return std::any_of(kept_.begin(), kept_.end(), [&](const Kept& k) { return k.ask.name == name; });
    }
    // A request was refused while our Link was held, kept or not (HeldRefuses): the lift is let go for it.
    // Wanted until our Link is out of the hands (Tick).
    void Refused() { let_go_ = true; }
    bool LetGo() const { return let_go_ || !kept_.empty(); }
    struct Act {
        std::optional<HeldAsk> ask;                                   // to ask the game for now
        std::vector<std::pair<std::string, const char*>> dropped;     // name, why (for the log)
    };
    // One frame. `map_change`: a map change waits or runs: it goes first. `now_us`: the clock Keep gets (GameClock);
    // a Keep on the game's thread may be later than the frame's own reading of it.
    Act Tick(const Local& local, bool map_change, std::uint64_t now_us);

private:
    struct Kept {
        HeldAsk ask;
        std::string scene;
        std::uint64_t last_us = 0;
        std::uint64_t waited_us = 0;
    };
    std::vector<Kept> kept_;
    bool let_go_ = false;
};

// Row 329: the game has reserved a scene load that has not begun yet
// (Sequence_ReservedNextBanc names a scene other than this one, no load runs):
// the gap of a frame or two between a map change event's end and its load. A
// map change event of ours asked in that gap has the load begin inside it and
// the arrival never comes (black picture at 60 fps, no Link), so none is asked
// then: not a teleport's re-ask, not the respawn's entrance, not a warp.
bool LoadReserved(const Local& local);

// fix-trial-age-pick-black-screen-0152: an area load of our game is on its way or arriving: from our map change's ask
// (`ours`: asked, its starter or its arrival still watched, a trip under way: each has its own clock) or the game's own
// reservation, to the end of the arrival event. No pause of ours may hold the world in it: the fade is closed, the page
// under it is not seen, and held past ArrivalStarter's and ArrivalWatch's clocks the arrival never begins (black for
// good). A reservation of the game's own that never ends counts for kGameMostUs a stretch.
class LoadUnderway {
public:
    static constexpr std::uint64_t kGameMostUs = 30'000'000;
    bool Tick(bool ours, const Local& local, std::uint64_t now_us);

private:
    bool game_ = false;
    std::uint64_t game_us_ = 0;
};

// The age a scene is for, from its name (X_Child, X_Adult); nothing for a
// scene of both ages (dungeons, most interiors).
std::optional<coop::protocol::Age> AgeOfScene(std::string_view scene);

// Where our Link last stood on its feet: for kSteadyUs its height changed
// no faster than kMaxClimbMps (walking, even on a slope), with no event, in
// this scene. Our answer gives this, not where Link is this frame (a jump,
// a fall, a climb, a ledge).
class Grounded {
public:
    static constexpr std::uint64_t kSteadyUs = 300'000;
    static constexpr double kMaxClimbMps = 2.5;

    void Add(const Local& local, std::uint64_t now_us);
    std::optional<Vec> Last() const { return last_; }
    const std::string& Scene() const { return last_scene_; }

private:
    std::optional<Vec> prev_;
    std::uint64_t prev_us_ = 0;
    std::uint64_t since_us_ = 0;
    std::string scene_;
    std::optional<Vec> last_;
    std::string last_scene_;
};

// What our game answers to another player's request.
struct Answer {
    bool accept = false;
    coop::protocol::JoinRefuseReason reason = coop::protocol::JoinRefuseReason::busy;
    coop::protocol::JoinTarget target;  // accept
    const char* why = "";  // refused: which condition, for the log
};
Answer AnswerFor(const Local& local, const Grounded& grounded);

// The chat line for a refusal from `name`.
std::string RefusedLine(std::string_view name, coop::protocol::JoinRefuseReason reason);

// fix-arrival-giveup-residual-0152: the time the waits on the game are counted in (ArrivalStarter, ArrivalWatch,
// MapAsk). It stands still while the game's main thread does not run (`steps`, the svc cave's calls, does not move for
// kStallUs) outside a load: nothing of ours can be taken then, and an arrival cannot begin. In wall time a stall of
// 20 s after a load used up the 8 s of the watch and all three asks of its retry. One tick adds kStallUs at most.
class GameClock {
public:
    static constexpr std::uint64_t kStallUs = 1'000'000;
    // Present thread, each frame. steps 0: the cave never called (not known): runs as wall time.
    std::uint64_t Tick(std::uint64_t wall_us, std::uint64_t steps, bool loading) {
        if (steps != steps_ || steps == 0 || loading || last_us_ == 0) {
            steps_ = steps;
            step_us_ = wall_us;
        }
        stalled_ = wall_us - step_us_ >= kStallUs;
        if (last_us_ != 0 && !stalled_) {
            now_us_ += std::min(wall_us - last_us_, kStallUs);
        }
        last_us_ = wall_us;
        return now_us_;
    }
    bool stalled() const { return stalled_; }
    std::uint64_t now() const { return now_us_; }  // any thread

private:
    std::atomic<std::uint64_t> now_us_{1};
    std::uint64_t last_us_ = 0;
    std::uint64_t steps_ = 0;
    std::uint64_t step_us_ = 0;
    bool stalled_ = false;
};

// Our own teleport, the asker's side. One at a time; a new /teleport ends
// the old one.
class Trip {
public:
    // A scene change not taken within this is given up.
    static constexpr std::uint64_t kGiveUpUs = 60'000'000;
    static constexpr std::uint64_t kAskAgainUs = 500'000;
    // After the new scene is in with our Link standing, before asking again.
    // The request is emptied then too, not on the first frame of the new
    // scene (#197): the warp of tools/autotest never empties it and its
    // arrivals play the game's arrival event and hand Link back; every
    // /teleport that emptied it on that first frame stayed black and held
    // (teleport-lock, teleport-other runs of 2026-11-12).
    static constexpr std::uint64_t kSettleUs = 1'500'000;
    // A taken scene change that ended somewhere else is asked again after this.
    static constexpr std::uint64_t kRearmUs = 5'000'000;
    // map_event: the map change event is asked again after this while no
    // event runs and the game has not taken it, at most kMaxEventAsks times
    // in all; then the trip is given up (the game refused it: Link in the
    // air, swimming, held). #197: the old short event DefaultParentEvent
    // (one EventWait binding the nearest actor) held Link after the load and
    // is never started any more; Dm_SY_BancChangeGo is a loading zone's own
    // event, whose arrival event hands Link back.
    static constexpr std::uint64_t kEventAgainUs = 3'000'000;
    static constexpr int kMaxEventAsks = 3;
    // teleport-load-0130 follow-up (gamebreak-sweep-0130): a game menu in front holds the give-up clock (Local::menu),
    // but at most this long in one stretch: a menu reading that stuck at true would otherwise keep the trip (and
    // Underway(), which refuses the other players' events) for ever. Past it the clock runs again: kGiveUpUs later
    // the trip is given up as any other, and the player can /teleport again.
    static constexpr std::uint64_t kMenuWaitUs = 300'000'000;

    // map_event false: no event of ours, the request waits for the player's
    // own talk or sign (LICHII_COOP_TELEPORT_EVENT=0).
    explicit Trip(bool map_event = false) : map_event_(map_event) {}
    bool map_event() const { return map_event_; }

    struct Actions {
        std::vector<std::string> lines;      // chat notices
        std::optional<std::string> scene;    // ask the game's scene change to it (free play or event)
        std::string start;                   // with scene: the start point there (never empty)
        std::optional<Vec> move;             // move our Link here (same scene)
        std::optional<std::uint8_t> ask;     // send a JOIN_PARTNER request to this player
        bool cancel_scene = false;           // clear our scene change request and its switch (settled, given up)
        bool release = false;                // the game took it: drop only the free-play switch
        bool game_cleared = false;           // the game emptied our request itself (after its arrival): log only
        bool menu_wait_over = false;         // the menu wait passed kMenuWaitUs: the give-up clock runs again (log only)
        bool start_event = false;            // map_event: ask the map change event to scene/start (no event runs)
        bool no_starter = false;             // with start_event: ArrivalWatch's retry: the arrival starter emptied, kept count
        bool no_link = false;                // with start_event: asked with no starter actor (AskForm::no_link)
        std::string pending_event;           // with start_event: this event is asked instead (AskForm::pending_event)
        // With cancel_scene, not arrived (given up, the player left, a new
        // /teleport) and no load ran in this trip: put back the start name the
        // game had before our first ask, so it does not keep a start of a
        // scene we never went to. After a load elsewhere the current one is
        // that scene's own and is kept.
        bool restore_start = false;
    };

    // The command: refused (a line, nothing to send) or asked (`ask` set).
    // same_scene_only (design-unstuck-row-0143 phase 2, the fall loop's Beside): an answer from another scene ends the
    // trip with no scene change (nothing loads; the asker takes its own fallback).
    Actions Start(std::uint8_t number, std::string name, const Local& local, std::uint64_t now_us,
                  bool same_scene_only = false);
    // That player's answers. Answers from another player than ours are dropped.
    // their_age: the partner's age (their samples), for a scene of both ages.
    Actions Accepted(std::uint8_t number, const coop::protocol::JoinTarget& target, const Local& local,
                     std::uint64_t now_us, std::optional<coop::protocol::Age> their_age = std::nullopt);
    Actions Refused(std::uint8_t number, coop::protocol::JoinRefuseReason reason);
    Actions TimedOut(std::uint8_t number);
    // That player left, or we lost the connection.
    Actions Left(std::uint8_t number);
    // Each frame (a few times a second is enough).
    Actions Tick(const Local& local, std::uint64_t now_us);

    enum class Phase : std::uint8_t { idle, asking, travelling, settling, asking_again };
    Phase phase() const { return phase_; }
    std::uint8_t player() const { return player_; }

private:
    Phase phase_ = Phase::idle;
    std::uint8_t player_ = 0;
    std::string name_;
    std::string scene_;           // travelling: where to
    std::string start_;           // travelling: the start point there
    bool arrival_ = false;        // map_event: an event (the arrival) ran in scene_ since the load
    // map_event: the reservation of scene_ stands and the game has not played its arrival there yet: the game's to
    // empty (fix-arrival-giveup-residual-0152: emptied before, no arrival event begins and the picture stays black).
    bool ArrivalDue(const Local& local) const;
    // map_event: the game's map change event reserved scene_ and its load has not begun yet: emptied now, that load
    // comes with no scene, or not at all, under the event's closed fade.
    bool LoadDue(const Local& local) const;
    Vec at_{};                    // travelling: the first answer's place, the fallback
    std::uint64_t since_us_ = 0;  // travelling: since the first ask
    std::uint64_t asked_us_ = 0;  // travelling: the last ask
    bool map_event_ = false;      // the game's map change event carries the trip (else a talk or sign)
    bool same_only_ = false;      // this trip: an answer from another scene ends it (Start's same_scene_only)
    std::uint64_t event_us_ = 0;  // travelling: the last map change event asked
    int event_asks_ = 0;          // travelling: map change events asked in this trip
    bool menu_up_ = false;        // travelling: a game menu was in front at the last tick
    std::uint64_t menu_us_ = 0;   // travelling, menu_up_: since the menu came up
    bool menu_over_ = false;      // travelling: this stretch's menu wait already passed kMenuWaitUs (said once)
    std::uint64_t settle_us_ = 0; // settling: since the scene was in
    bool taken_ = false;          // travelling: the game took the request
    bool seen_request_ = false;   // travelling: the game's flag showed our request
    bool loaded_ = false;         // this trip: a load ran (then the old start name is stale)
    bool requested_ = false;      // our request may still be in the game (asked, not yet emptied)
    std::uint64_t taken_us_ = 0;
};

// fix-mapchange-refused-0152 (rows 2299 2104 2202 2206 2208 2217 2271): why the game's event manager answered 0 to an
// ask of ours. Its request (main+0xd7a820, read from main.flat) starts nothing and answers 0, among others, when
// - the manager's flag word (+0xb8) has bit 11 or bit 0 set (no event is taken at all);
// - the request's starter is an actor with +0x30 bit 16 set, or +0x4ac & 3 not 0 (skipped for a request with no
//   starter and while the actor's state is 7 to 11);
// - the manager holds an event's name (+0xc0; the game reads "an event runs (+0x68) or this name is not empty" as one
//   busy state in four places) and the request names another event. An event started while its own name stands there
//   is marked (+0xb7), and that event's end empties the name (main+0x97b83c -> 0x97ba70).
// It also answers 0 for an event it does not know, while another main event runs or waits in its queue, when a Player's
// busy vote stops it, and while main events are switched off (+0xb8 bit 3): no form of ours helps there, the same ask
// is made again. Bits 0 and 3 are the ones the game's nodes SeqOneShotSetDisableEventRequest (0x32e0fe0) and
// SeqOneShotSetDisableMainEvent (0x32e1170) set and clear.
// The third is what a black picture after a load is: our map change reserved its arrival event, the manager waits
// for it, it never begins, and every other event asked (the arrival watch's own retry of the map change too, and the
// player's /unstuck or respawn after it) is refused for good. The reports hold counts only, so which gate answered
// in each is not proven: the state is read on the game's thread right after every refused ask and named in the
// warning, and the next ask is the one that state lets through (NextAskForm).
struct Refusal {
    bool read = false;            // the manager's state was read
    std::uint32_t flags = 0;      // manager +0xb8
    bool running = false;         // manager +0x68: an event runs
    std::string pending;          // manager +0xc0: the event it waits for ("" none)
    bool starter_gate = false;    // our Link (the starter): +0x30 bit 16 or +0x4ac & 3
    bool AllRefused() const { return (flags & ((1u << 11) | 1u)) != 0; }
};
// The starter's own gate: its actor's +0x30 (bit 16: delete asked) and +0x4ac.
constexpr bool StarterGate(std::uint32_t w30, std::uint32_t w4ac) {
    return ((w30 >> 16) & 1) != 0 || (w4ac & 3) != 0;
}
// The next ask after a refusal:
// - pending_event: the manager waits for an arrival event one of our map changes reserved (`our_arrivals`) and no
//   event runs: that event itself is asked, by name with no starter. That is the game's own call for a start with no
//   entrance actor (Sequence/AfterChangeBanc's SeqExecuteKeepRequestEvent), it names the event the manager waits for,
//   and no starter gate applies to it. Its start lets the arrival go on (the fade lifts, Link is handed back).
// - no_link: only the starter gate stands: the same map change with no starter (the gate is read again at the ask: gone
//   by then, our Link starts it as before).
// - map_change: the same ask again (nothing read, no gate seen, every event refused, or it waits for an event that is
//   not ours: the game's to begin).
enum class AskForm : std::uint8_t { map_change, no_link, pending_event };
AskForm NextAskForm(const Refusal& refusal, const std::vector<std::string>& our_arrivals);
// For the log: what the manager's state says ("" for a state not read).
std::string RefusalText(const Refusal& refusal);
const char* AskFormText(AskForm form);

// rca-trial-start-warp-0144: one map change asked through MapChange (the play-test warp, the Trial of Courage's arena,
// Heroes vs Villains' place, the arrival watch's retry), as Trip's map_event does for /teleport.
// - fix-trial-age-pick-black-screen-0152: the party's pause holds the world (Local::world_held): held, nothing used up.
// - held: not asked while it cannot be: no game, no Link actor, a load runs or our Link is in another player's hands or
//   holds one (Local::in_hands; these frames use nothing up, kHoldUs in all), or an event or a reserved load (kBusyFrames
//   of those). Past either cap: failed.
// - a game menu in front (A357): held or asked, nothing used up until it shuts, as Trip: at most Trip::kMenuWaitUs in
//   one stretch (a reading stuck at true), past that its frames count as busy ones.
// - asked: taken once a load runs, Link is gone or the game has reserved our scene. Not taken kAgainUs after the ask or
//   the last frame of an event: held again, kMaxAsks asks in all, then failed.
// Drop: nothing more is asked (a run ended or left while its arena ask waits: never fired in the story save).
class MapAsk {
public:
    static constexpr int kBusyFrames = 300;                     // about 5 s of event or reserved-load frames
    static constexpr std::uint64_t kHoldUs = 60'000'000;        // no Link or a load: at most this long held
    static constexpr std::uint64_t kAgainUs = Trip::kEventAgainUs;
    static constexpr int kMaxAsks = Trip::kMaxEventAsks;
    enum class Phase : std::uint8_t { none, held, asked, taken, failed };
    // overtaken: a relayed ask is dropped, the game changes the map itself (why()).
    enum class Act : std::uint8_t { none, ask, again, failed, overtaken };

    // A new ask (replaces any other).
    void Want(std::string scene, std::string start, bool retry, std::uint64_t now_us);
    // carried-warp-269: the game's own map change, refused while our Link was held in the scene `from`. Dropped when the
    // game makes a map change before our first ask (its asker asked again): never a second one after its load.
    void WantRelayed(std::string scene, std::string start, std::string from, std::uint64_t now_us);
    void Drop();
    // One frame (game: the game's main is known). ask: ask the map change event now, then Asked. again: the last
    // ask was not taken, held again (log only). failed: given up (why()).
    Act Tick(const Local& local, bool game, std::uint64_t now_us);
    void Asked(std::uint64_t now_us);
    // fix-mapchange-refused-0152: after Tick's `again`: the form of the next ask (NextAskForm) and, for
    // pending_event, the event to ask. The first pending_event ask of a Want is not one of the kMaxAsks: it asks the
    // arrival the game waits for, not the map change. An event that ran since the ask (the arrival began after all)
    // makes the next ask the same map change whatever was read at the refusal.
    void Refused(AskForm next, std::string pending = {});
    AskForm form() const { return form_; }
    const std::string& pending() const { return pending_; }

    Phase phase() const { return phase_; }
    bool active() const { return phase_ == Phase::held || phase_ == Phase::asked; }
    const std::string& scene() const { return scene_; }
    const std::string& start() const { return start_; }
    bool retry() const { return retry_; }
    int asks() const { return asks_; }
    const std::string& why() const { return why_; }

private:
    Phase phase_ = Phase::none;
    std::string scene_, start_, why_;
    bool retry_ = false;
    int asks_ = 0;
    int busy_left_ = 0;
    std::uint64_t since_us_ = 0;   // held since
    std::uint64_t last_us_ = 0;    // asked, or the last frame of an event after it
    std::uint64_t menu_us_ = 0;    // a game menu in front since (0: none)
    AskForm form_ = AskForm::map_change;
    std::string pending_;
    bool pending_asked_ = false;   // the one uncounted pending_event ask was made
    bool event_since_ = false;     // an event ran after the last ask: what its refusal showed is out of date
    std::optional<std::string> relayed_from_;  // WantRelayed: the scene it was asked in
    void Fail(std::string why);
};

// Who asked a Beside / ToEntrance move (fix-hv-barrier): down but not out's respawn or a Heroes vs Villains spirit's hop.
enum class Asker : std::uint8_t { dbno, hv_spirit, unstuck };

// How the last asked move went, kept for the one who asked it. Down but not out runs after the teleport each frame and
// the spirit before it, so a plain "taken once" result went to down but not out every time: the spirit's hop was never
// told done, its height stayed off for good (lane NEXT2-110: X did nothing after a hop). Each asker takes only its own.
class MoveResult {
public:
    // A move asked: what was known of the one before is dropped.
    void Ask(Asker asker) { asker_ = asker, result_.reset(); }
    void Done(bool moved) { result_ = moved; }
    // The result, once known and only for the one who asked; taken once.
    std::optional<bool> Take(Asker asker) {
        if (asker != asker_) return std::nullopt;
        return std::exchange(result_, std::nullopt);
    }

private:
    Asker asker_ = Asker::dbno;
    std::optional<bool> result_;
};

// design-unstuck-row-0143 phase 1: Multiplayer > Your game > Unstuck and "/unstuck". Our Link is put at the nearest
// entrance of his scene (in a running boss fight: at his arrival spot of the boss room) by the place move
// (CoopBoss::MoveLink, as the entrance respawn): no load, never past a boss door, never out of a fight or a round.
// PlanUnstuck decides it from what the hook reads (pure, tested in tests/lichii/teleport_test.cpp).
enum class UnstuckNo : std::uint8_t {
    loading,      // 1: no scene or place, a load runs or is reserved
    event,        // 2: an event has control
    round,        // 3: a Heroes vs Villains round runs, or we are a Villain spirit
    pvp_hit,      // 3: PvP on, our Link was hit by a player less than kUnstuckPvpUs ago
    down,         // 4: downed (Crawl, PreDie, getting up, or the down-but-not-out view)
    carried,      // 5: another player holds our Link
    carrying,     // 5: our Link holds another player
    cooldown,     // 6: kUnstuckCooldownUs after the last move carried out
    not_ground,   // 7: the main verb is not a ground verb (MovableVerb)
    boss_fight,   // 8c: our boss fight runs and no room of it is known here
    no_entrance,  // 8d: no start point known for this scene
};
inline constexpr std::uint64_t kUnstuckCooldownUs = 30'000'000;
inline constexpr std::uint64_t kUnstuckPvpUs = 15'000'000;  // on the server's clock (CoopPvp::LastHurt)
// design-unstuck-row-0143 phase 3: a Fall held this long counts as a long fall (case 7 lets it through).
inline constexpr std::uint64_t kUnstuckLongFallUs = 3'000'000;

struct UnstuckIn {
    Local local;               // scene, place, event, fighting (our boss fight), reserved / loading scene
    std::uint8_t self = 0;     // our player number (the arrival spot; 0: not known, the room's own arrival)
    bool hv_round = false;     // CoopHvSideGame::RoundRunning
    bool hv_spirit = false;    // CoopHvSpiritGame::Active
    bool pvp_on = false;       // the PvP switch or Heroes vs Villains on (CoopPvp::HitsOn)
    std::uint64_t pvp_hurt_server_us = 0;  // CoopPvp::LastHurt (0: never)
    std::uint64_t server_now_us = 0;       // the session's server clock (0: not known)
    std::optional<std::int32_t> main_verb;  // CoopPuppet::OurLinkMainVerb (nothing: not read)
    bool down_view = false;    // CoopDbno::Shown
    bool carried = false;      // CoopLiftPlayerGame::Carried
    bool carrying = false;     // CoopLiftPlayerGame::Lifting
    std::uint64_t now_us = 0;
    std::uint64_t last_move_us = 0;  // the last Unstuck move carried out (0: none)
    const CoopBoss::Room* fight_room = nullptr;  // a fight (intro or fight phase) in our scene (Director::FightRoomIn)
    std::optional<bool> boss_made;   // our game has made that room's boss (CoopObjects::LastBossMade or LastBossAway)
    // phase 3: since when main_verb is what it is (0: not known), and the switch (LICHII_COOP_UNSTUCK_SWIM=0: off,
    // case 7 as phase 1 had it: the design's fallback if a place move is not taken while Link swims or falls).
    std::uint64_t verb_since_us = 0;
    bool swim_fall = true;
};

// Case 7 (phase 3): a ground verb (CoopBoss::MovableVerb), or, with swim_fall on, Swim (84), WaterDive (18) or a Fall
// (33) held at least kUnstuckLongFallUs. Every other held verb (climb, slide, Ride, PreAbyss, PreEvent ...) refuses.
bool UnstuckVerbFree(const UnstuckIn& in);

struct UnstuckPlan {
    enum class Kind : std::uint8_t { fight_arrival, entrance };
    Kind kind = Kind::entrance;
    Vec place;
    std::string scene;
    std::string start;       // entrance: the start point's name; fight_arrival: ""
    bool walk_in = false;    // 8b: a fight runs here but our game has not made its boss: walk in through the door
};

// First match wins: 1 loading, 2 event, 3 round / PvP hit, 4 down, 5 carried / carrying, 6 cooldown, 7 not on the
// ground, 8 the target (a: the fight's arrival spot, b: the nearest start outside the room, c: refused, d: the nearest
// start point; Spirit Temple and Ice Cavern only their front door).
std::variant<UnstuckPlan, UnstuckNo> PlanUnstuck(const UnstuckIn& in);
// The chat line of a refusal ("unstuck: ..."); the input gives the cooldown's seconds left.
std::string UnstuckLine(UnstuckNo no, const UnstuckIn& in);
// The chat line of a plan carried out.
std::string UnstuckDoneLine(const UnstuckPlan& plan);

// The press, kept until the game's menu closes (the move is asked on the first free frame), at most kWaitUs.
class UnstuckWant {
public:
    static constexpr std::uint64_t kWaitUs = 10'000'000;
    enum class Step : std::uint8_t {
        none,          // nothing pressed
        wait,          // pressed: a menu in front, or our form still ending
        end_form,      // our enemy form is on: end it first (once), then wait for it to be gone
        go,            // plan again and move now (the want is spent)
        dropped_menu,  // kWaitUs passed under a menu
        dropped_form,  // kWaitUs passed and the form never ended
        dropped_scene, // the scene changed or a load ran
    };
    void Press(std::uint64_t now_us, const std::optional<std::string>& scene);
    void Drop() { pending_ = false; }
    bool Pending() const { return pending_; }
    Step Tick(bool menu, bool formed, bool loading, const std::optional<std::string>& scene, std::uint64_t now_us);

private:
    bool pending_ = false;
    bool form_ended_ = false;
    std::uint64_t pressed_us_ = 0;
    std::optional<std::string> scene_;
};

// Our Link's void-outs (the game's PreAbyss, verb 156): rising edges counted per scene over kWindowUs; a scene change
// empties it. Phase 2: the kFalls-th edge within the window makes it due, and it stays due kWindowUs from then (the
// game's own respawn runs first; a hold-off keeps it that long), until Clear (a placing done, or given up). An event
// (a cutscene, a talk) stops that clock: the loop is still due when it ends (fix-unstuck-fall-event-0152).
class FallLoop {
public:
    static constexpr std::int32_t kPreAbyss = 156;
    static constexpr int kFalls = 3;
    static constexpr std::uint64_t kWindowUs = 30'000'000;
    static constexpr std::uint64_t kMaxStepUs = 1'000'000;  // the most one frame counts as time in an event
    // A rising edge of PreAbyss this frame: the falls in the window, this one included; nothing otherwise.
    // event: an event runs in our game now (Local::event).
    std::optional<int> Add(std::optional<std::int32_t> main_verb, const std::optional<std::string>& scene,
                           std::uint64_t now_us, bool event = false);
    bool Due() const { return due_us_ != 0; }
    void Clear() { times_.clear(), due_us_ = 0; }

private:
    bool in_fall_ = false;
    std::uint64_t due_us_ = 0;  // when it became due (moved on by the time spent in events); 0 not due
    std::uint64_t last_us_ = 0; // the last Add
    std::string scene_;
    std::vector<std::uint64_t> times_;
};

// design-unstuck-row-0143 phase 2: the fall loop's act. Another player standing in our scene (the place stream) is
// asked first (Beside, same scene only); no partner, a refusal, an answer from another scene or none in kAnswerUs:
// PlanUnstuck's target (8a-8d), the cooldown ignored. The hook carries out the steps (coop_teleport_game.cpp).
struct FallOther {
    std::uint8_t number = 0;
    std::string name;
    std::optional<std::string> scene;  // nothing: not known, or loading
    std::optional<Vec> place;          // their shown place
};
// The nearest other player in our scene (coop::protocol::same_place) with a known place; nothing when none.
std::optional<FallOther> NearestPartner(const Local& local, std::span<const FallOther> others, std::uint8_t self);
// The fall loop waits (nothing said) while one of these holds: 1 loading, 2 event, 3 round or PvP hit, 4 down,
// 5 carried / carrying, 7 not on the ground (the game's own respawn not ended yet). The cooldown (6) is ignored.
bool FallHeld(const UnstuckIn& in);
// The chat line of the fall loop's placing at a target.
std::string FallDoneLine(const UnstuckPlan& plan);

class FallRescue {
public:
    static constexpr std::uint64_t kAnswerUs = 10'000'000;
    enum class Kind : std::uint8_t {
        none,       // not due, or held off, or waiting for the answer
        ask,        // ask `partner` (Beside, Asker::unstuck, same scene only)
        beside,     // the partner's answer moved us: done
        to_target,  // PlanUnstuck's target now (no partner, refused, another scene, no answer in time); never while held
    };
    // Why the target and not the partner (the log line says it).
    enum class Why : std::uint8_t { no_partner, refused, no_answer, not_asked };
    struct Step {
        Kind kind = Kind::none;
        std::optional<FallOther> partner;  // ask, beside: who
        Why why = Why::no_partner;         // to_target
    };
    // due: FallLoop::Due; held: FallHeld; partner: NearestPartner now; moved: TakeRespawnMove(Asker::unstuck).
    Step Tick(bool due, bool held, const std::optional<FallOther>& partner, std::optional<bool> moved,
              std::uint64_t now_us);
    // Asked, and neither placed nor sent to the target yet (also: the ask failed while held, the target waits).
    bool Asking() const { return asking_; }
    void NotAsked() { failed_ = Why::not_asked; }  // the ask could not be made (teleport off): the target next
    void Drop() { asking_ = false, failed_.reset(); }

private:
    bool asking_ = false;
    std::optional<Why> failed_;  // the ask ended with no move: the target on the first frame not held
    std::uint64_t asked_us_ = 0;
    FallOther asked_;
};
const char* FallWhyText(FallRescue::Why why);

// design-join-load-place-0142 phase 3 (own place): a guest who rejoins comes back where he left. The place record
// (coop::host::save::PlaceRecord, own-values/<id>.place.txt) is written by the live game while it plays the host's
// co-op slot; after the first load of that slot after a title (CoopOwnRecord::TakeComeBack) the module makes the
// teleport's own trip there: the game's map change event to the record's start point, then the place move to the
// record's place once Link stands there (the same scene: the place move alone). Never a load of anything but a start
// point of our table; a dungeon (rooms behind locked doors, its boss room) comes back to its entrance start only, a
// boss stage never. "Come back where I left" (Multiplayer > Settings > Game, LICHII_COOP_COME_BACK=0: off) is on by
// default. LICHII_COOP_COME_BACK=start is the design's fallback: the start point only, no place move.
enum class ComeBackNo : std::uint8_t {
    off,         // the setting is off
    old,         // the record is over a day old, or from a clock ahead of ours
    other_age,   // kept as the other age (child / adult) than Link is now
    no_start,    // a scene with no start point in our table
    boss_stage,  // a boss stage (no entrance actor): never
    here,        // already there (the same scene, within kComeBackNear; a dungeon: the load put Link in it)
    host_elsewhere,  // fix-join-wrong-scene-0151: the session's host stands in another scene now (the party moved on)
};
inline constexpr std::int64_t kComeBackMaxAgeMs = 24LL * 60 * 60 * 1000;
inline constexpr std::int64_t kComeBackClockSlackMs = 5LL * 60 * 1000;  // a record this far ahead of our clock: used
inline constexpr float kComeBackNear = 3.0f;
struct ComeBackIn {
    std::string scene;   // the record's
    std::string start;
    Vec at{};
    std::optional<coop::protocol::Age> age;
    std::int64_t written_ms = 0;
    std::int64_t now_ms = 0;  // the system clock now
    bool on = true;
    bool place_move = true;   // false: LICHII_COOP_COME_BACK=start (the start point only)
    Local local;              // after the load: scene, place, age
    // fix-join-wrong-scene-0151: the scene the session's host stands in now (known, not loading). A come-back goes only
    // to the host's scene: a place kept in an older session (the host played on elsewhere since) would take the guest
    // away from the party (a guest sent to the Forest Temple while the host was in the Deku Tree). Nothing: no other
    // host to follow (we host after a migration, or a no-host server); the frame waits until it is known otherwise.
    std::optional<std::string> host_scene;
};
struct ComeBackPlan {
    std::string scene;
    std::string start;          // the start point the map change asks for (also kept for a same-scene move's line)
    bool map_change = false;    // another scene than ours: the game's map change event to scene / start first
    std::optional<Vec> place;   // then the place move here (nothing: the start point only)
    bool dungeon = false;       // the dungeon's entrance start, no place move
};
std::variant<ComeBackPlan, ComeBackNo> PlanComeBack(const ComeBackIn& in);
// A dungeon's entrance start: its first start point in our table whose name does not end in "_Backdoor" (Ice Cavern
// lists its back door first). Nothing for a scene we have no such start of.
std::optional<std::string> DungeonEntranceStart(std::string_view scene);
// The log reason of a refusal.
std::string_view ComeBackReason(ComeBackNo no);

} // namespace CoopTeleport
