// SPDX-License-Identifier: GPL-3.0-or-later
//
// Boss rooms together (issue 109, docs/dungeons-boss.md). No emulator code:
// coop_boss_game.cpp reads the game and moves Link; this decides what to send
// and when to move or skip. Tested in tests/lichii/boss_test.cpp.
//
// - A boss room is a room of its dungeon's own scene (the dungeon Banc), not
//   a scene of its own, so "in the boss room" is a test on where Link stands:
//   the dungeon's scene and a circle and height band around the room, taken
//   from the room's placements in the RomFS (Rooms()).
// - A game whose Link is in a boss room sends BOSS_ROOM at once and every 2 s
//   while there, saying how far it is: in_room (only near the room: its
//   circle also takes in the way to the door), intro_start (its intro runs
//   and it is past the door: its game's shut-in flag is set), intro_end (the
//   fight, once past the door). Until a game is past the door it sends only
//   in_room (issue 148: an event on the way, such as the door
//   opening, must not move anyone in). Past the door is the room's shut-in
//   flag (ShutInFlag) where one is known; else the end of an intro of at
//   least kMinIntroUs with Link still in the room; or having been moved in.
//   Another game in the same dungeon scene whose Link is not in that room is
//   moved in (Pull), again every 3 s up to 5 times, but only once a player
//   there has started the intro or the fight: never on in_room alone (issue
//   148: B was moved in when A came near the room; the door shut in B's game
//   and A, still on the way, was locked out). This is also what puts back a
//   player who joins or respawns during the fight (the game respawns a dead
//   Link at the dungeon's entrance, the same scene). A room entered with no
//   intro for kNoIntroUs counts as a fight here, but moves no one in: no
//   event says the player is past the door.
// - The first event that starts in the room is the intro (intro_start); when
//   it ends, intro_end. A game whose own intro still runs once any other
//   player in that room has finished theirs skips the rest of it (the game's
//   own force skip), so all leave the intro together.
// - The next event in the room after the fight began may be the boss's death
//   (outro). When the game says whether the boss is alive (Local::boss_alive,
//   from the object walk), that event is only taken as the death once the
//   boss is gone or at 0 life, or once it has run kLongEventUs; an event that
//   ends with the boss alive (a grab, a phase change) goes back to the fight,
//   so the others are still pulled in (issue 109: a walk-out after such an
//   event was not pulled back, and its false "defeated" stopped every game).
//   Without that reading, the first event is the death, as before. After a
//   real defeat nobody is pulled into that room again until they leave the
//   dungeon's scene: walking out of a beaten boss room is allowed.
#pragma once

#include <algorithm>
#include <array>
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

namespace Core {
class System;
}
namespace coop::host {
class Session;
}
namespace coop::net {
struct Event;
}

namespace CoopPuppet {
class Guest;
struct Call;  // design-boss-target-steer-0142 P1: AimFrame's Set
}

namespace CoopBoss {

struct Vec {
    float x = 0.0f;
    float y = 0.0f;  // height
    float z = 0.0f;
};

enum class Era : std::uint8_t { child, adult };

// One boss room. Positions are world units of the dungeon's scene (the
// `Translate` of the placements in Banc/<scene>/<scene>_{Static,Dynamic}).
struct Room {
    std::uint8_t index = 0;        // BOSS_ROOM's room field
    std::string_view scene;        // the dungeon's scene (Banc) name
    std::string_view boss;         // the boss actor
    Era era = Era::child;
    int game_room = 0;             // the placements' DefaultDungeonRoomIndex
    float centre_x = 0.0f;         // the room: a circle on the ground...
    float centre_z = 0.0f;
    float radius = 0.0f;
    float y_low = 0.0f;            // ...and a height band
    float y_high = 0.0f;
    Vec arrive;                    // where a moved player is put (the boss rush's own start)
    std::string_view start;        // a StartPos in that room of the scene, or "" when none is
    std::string_view intro;        // the intro event flow
    std::string_view outro;        // the boss's death
    std::span<const std::string_view> parts;  // actor names of the boss and its parts
};

// The actors that are the boss itself, for "is it alive" (issue 109): the
// boss actor, and for Twinrova also Koume and Kotake (its first phase). Not
// its eggs, minions, hands, tentacles or shots.
std::span<const std::string_view> Bodies(const Room& room);

// Row 361 (Barinade missing for player 3): the boss bodies the room's own appear event makes. Their placements
// are IsIntendedForEventAppear (romfs Banc/<dungeon>_Static), so a game has them only once its own game ran the
// boss's appear setting: the boss door's event (Jabu-Jabu's shutter asks Get_StoneOfWater_BossAppear both ways),
// King Dodongo's Get_StoneOfFire_AppearBoss (EventWaitForActorPresence, a create request), Phantom Ganon's
// ForestTemple_SageOfForest_PhantomGanonAppearance, SageOfFire_BossAppear, Demo_SageOfWater_BossAppears,
// ShadowTemple_BossAppear, SageOfSpirit_BossStart (Koume and Kotake; the merged Twinrova is placed). The intro
// movie alone (Dm_*_BossIn, a timeline with its own event models) did not make King Dodongo (kd-roll run 074938,
// tools/autotest/scenarios/kd-roll.A.txt), nor did a place into his room (runs 070704-080820). Empty for Gohma: placed.
std::span<const std::string_view> AppearBodies(const Room& room);
// Whether our Link may be moved into the room (a pull or the area rules' move): never past the door of a boss
// our game has not made yet (AppearBodies, `made`: CoopObjects::LastBossMade of them; nothing when unread). Such
// a move skips the door's appear event, the only thing that makes the boss: an empty room for that player
// (row 361: the third player's Barinade). That player walks in through the door, as the game has it.
bool MayMoveIn(const Room& room, std::optional<bool> made);

// The game's own flag that says Link is shut in that boss room (the door has
// shut behind Link), or "" when none is known. Issue 148: only a player whose
// game says this moves the others in. Only the Deku Tree's is known
// (InsideTheDekuTree_BossArea_ShutIn, the flag that locked players out when
// it was shared); for the other rooms the end of the intro stands for it.
std::string_view ShutInFlag(const Room& room);

// The eight boss rooms, by index: 0 to 2 child, 3 to 7 adult.
std::span<const Room> Rooms();
const Room* RoomByIndex(std::uint8_t index);

// build-boss-ganondorf-end-0144 (design-boss-softlocks-0144 1a/P1): the boss of a scene for the glue's "is it ours /
// alive" readings and the dying list: the 8 rooms as Rooms() (bodies = Bodies, appear = AppearBodies), plus the two
// bosses with no room, in their own death scenes (CoopBossBeaten::DeathScene): InsideGanonCastle = row 8, Ganondorf;
// FinalBattleField = row 9, Ganon, whose second half (Enemy_DungeonBoss_Ganon_SecondHalfBattle) is `later`: once it
// is seen, its readings are the boss's (the first half is gone or offstage by then; BossDie_2 is the second half's).
// Not in kRooms: that table also drives doors, pull-in, arenas and MayMoveIn. Nothing for any other scene.
struct SceneBoss {
    std::uint8_t row = 0;                            // CoopBossScenes::Bosses() index (rooms: the room index)
    std::span<const std::string_view> bodies;        // the boss (the first half for Ganon)
    std::span<const std::string_view> later;         // a later half that replaces `bodies` once seen; empty: none
    std::span<const std::string_view> appear;        // AppearBodies (rooms); empty for rows 8 and 9
    const Room* room = nullptr;                      // the room, or null for rows 8 and 9
};
std::optional<SceneBoss> BossOfScene(std::string_view scene);
// Every body of a SceneBoss (bodies + later), for the dying list.
std::vector<std::string_view> AllBodies(const SceneBoss& boss);
// design-final-intro-late-0153: the bodies to name dying once his death was heard. `due` (CoopBossScenes DeathDue): only
// the later half: a dying copy may be given its whole life as a hit, and our first half lives until the sword scene.
std::vector<std::string_view> DyingBodies(const SceneBoss& boss, bool due);
// The boss room of a dungeon scene, or null.
const Room* RoomOfScene(std::string_view scene);
// Whether a point of that room's scene is in the room.
bool Inside(const Room& room, const Vec& p);
// The room before the door, around the room's circle (CoopBossScenes' area), and its height band's growth.
inline constexpr float kAnteGrow = 14.0f;
inline constexpr float kAnteHigh = 6.0f;
// boss-fight-reset: our Link dead and no scene read this long is the load after a Game Over. Shorter is a frame that
// could not be read (a bottled fairy's revive holds his life at 0 for about 6 s): he is still in the fight.
inline constexpr std::uint64_t kDeadLoadUs = 1'000'000;
inline constexpr float kDoorSlack = 1.0f;  // StillInside: this far out past the boss door's plane still counts
// build-boss-morpha-room-0144 (design-boss-darklink-morpha-0144 A1): whether a Link who was in the room is still in
// it. The circle is only a guess at the walls: Morpha's room is a square (walls at +-20.4 from the centre), its
// corners ~28 m out of a 20 m circle, so a Link on its walkway "left" and was pulled to an island. Still inside:
// within the circle grown by kAnteGrow and the room's height band grown by kAnteHigh, AND on the room's side of its
// boss door's plane (CoopLiveEvents::BossDoorOf; the forward turned to the side the centre is on, kDoorSlack of
// slack). Leaving is only through the boss door. A room with no door row: Inside, as before. Entering stays Inside.
bool StillInside(const Room& room, const Vec& p);
// The room `p` is in, in scene `scene`, or null.
const Room* RoomAt(std::string_view scene, const Vec& p);
// Where player `number` (1 to 16) is put in a room: the room's arrival point,
// moved around it by player number (1-8 at 1.5 units, 9-16 at 3) so no two
// moved players stand in each other.
Vec ArrivalFor(const Room& room, std::uint8_t number);

// What the game should do now.
struct Pull {
    const Room* room = nullptr;
    Vec to;
    bool by_event = false;  // our own event runs: the game's scene change can take it
};

struct Actions {
    std::vector<coop::protocol::BossRoom> send;
    std::optional<Pull> pull;
    bool skip_intro = false;  // force skip the event that runs now
    std::vector<std::string> log;
    // Our own game's event in the boss room, as these rules read it (no name needed): the intro began here, or
    // the boss was beaten here (only when the walk read the boss gone, not a guess from a long event). The area rules (coop_boss_scenes) take them when no request named the event.
    // intro_here comes only once we are past the door (issue 148): the room's shut-in flag where it has one,
    // else our event in the room still running after kMinIntroUs, or moved in; never at the first event in
    // the room's circle (that circle takes in the way to the door, so a door's event there pulled the others
    // in through the area rules while the leader still stood outside).
    const Room* intro_here = nullptr;
    const Room* beaten_here = nullptr;
    // Chat lines for the players left in a boss room (player report #50): another player who was past
    // the door went out of it, "took the blue warp" once the boss is beaten, else "left the boss room".
    // The hook puts the player's name first.
    struct Notice {
        std::uint8_t player = 0;
        std::string text;
    };
    std::vector<Notice> chat;
};

// This game's Link, read this frame.
struct Local {
    std::optional<std::string> scene;  // nothing while loading
    bool title = false;                // boss-fight-reset: the title screen is up: our Link is in no room
    std::optional<Vec> position;
    bool event = false;                // an event (cutscene) runs
    std::uint8_t self = 0;             // our player number, 1 to 4 (0 unknown)
    // The dungeon's boss as the object walk saw it last: true while its actor
    // is there with life left, false once it is gone or at 0 life, nothing
    // when the walk does not run (LICHII_COOP_OBJECTS off, or stale).
    std::optional<bool> boss_alive;
    // Whether boss_alive's false is a reading of its death (a body read at life 0 this scene,
    // CoopObjects::LastBossReadDead). Gone without it (never read here) is no proof: only a guess.
    bool boss_read_dead = false;
    // T1 (design-boss-twinrova-ganondorf-0144): our game plays a mid-fight stage change of a boss now (CoopBossScenes::
    // Director::StageChangePlaying: Twinrova's sisters merge). Its event is never the boss's death, nor a long one.
    bool stage_scene = false;
    // ShutInFlag(room) of the scene's boss room as the game has it: nothing
    // when the room has no such flag or it cannot be read (issue 148).
    std::optional<bool> shut_in;
    // fix-gohma-guest-pulled-0152: whether the room's boss is beaten in our game, by its quest (CoopBossBeaten::
    // BeatenInGame); nothing when unread. Its room is then no fight (Sync::NoFight).
    std::optional<bool> beaten;
    // Whether the boss has lost life: true once a body's life is below its
    // maximum, false while every body is at full life, nothing when unread.
    // An untouched boss is not dying, so a long event then is not its death
    // (Gohma's ceiling intro starts well after the room's entry event).
    std::optional<bool> boss_hurt;
    // Whether our own Link is dead: his Life component read at 0 by the object
    // walk (CoopObjects::OurLinkLife), nothing when unread. A Game Over is a long
    // event in the boss room with the boss alive; it is never the boss's death.
    std::optional<bool> link_dead;
    // Row 361: whether our game has made the room's boss (CoopObjects::LastBossMade of AppearBodies: true while
    // one is on the walk with life left; nothing when unread). A pull goes only where MayMoveIn says so.
    std::optional<bool> boss_made;
    // fix-boss-entry-giveup-0143: whether our Link may be moved now as the hook read it: no menu in front and his main
    // action verb one of the ground's (MovableVerb: not swimming, in the air, climbing, on Epona, downed). Nothing:
    // unread (no reading against it). A pull round given up starts again only after kMovableUs of this with a scene,
    // a place and no event.
    std::optional<bool> movable;
    // fix-held-intro-asker-0153: the area's rules (CoopBossScenes) decide what is skipped, not this class: it asks no
    // skip of its own, and an intro counts as skipped only when they skip it (area_skip, Director::Skipping).
    bool area_rules = false;
    bool area_skip = false;
};

// fix-boss-entry-giveup-0143: whether our Link's main action verb (CoopPuppet::OurLinkMainVerb; nothing: unread) lets
// a pull move him: false in the water (Swim, WaterDive), in the air (Fall, JumpAttack, AnimalGlide), on a slope
// (SlippingDown, Slide, SlideLand), climbing or hanging (Climb, ClimbLadder, Clamber, CliffHold), on Epona (Ride),
// downed (Crawl, getting up, PreDie), at a void-out (PreAbyss) or an event's start (PreEvent). Unread: true.
bool MovableVerb(std::optional<std::int32_t> main_verb);
// The boss's name for the chat ("Morpha"), by room index.
std::string_view BossName(const Room& room);

// fix-gohma-guest-pulled-0152: our own save loads as the boss rooms see them (coop_boss_game.cpp's; pure).
class OwnLoads {
public:
    static constexpr std::uint64_t kOutUs = 2'000'000;
    // A save is in, whichever it is (Try Again, a save behind the group, a guest's): our Link is out of the room he
    // was in, so a fight he stands in after it is this save's (also after a second load in one load window).
    void Loaded() {
        out_ = true;
        out_at_ = 0;
    }
    // ... and it decides for the group: the fights before it are forgotten now, its FLAG_RESET comes later.
    void Decides() { decides_ = true; }
    // At a FLAG_RESET, once: whether the fight we stand in began since our last load, so it is kept. Not while that
    // load is still to be taken (Out): the fight is the old save's.
    bool Keeps(bool guest, bool in_room) { return std::exchange(decides_, false) && !guest && in_room && !out_; }
    // Each tick, for Local::title: out of the room for one tick, and on while the old scene still reads (kOutUs at most).
    bool Out(bool scene, std::uint64_t now_us) {
        if (!out_) return false;
        if (out_at_ == 0) out_at_ = now_us;
        if (!scene || now_us - out_at_ >= kOutUs) out_ = false;
        return true;
    }

private:
    bool out_ = false;
    bool decides_ = false;
    std::uint64_t out_at_ = 0;
};

class Sync {
public:
    // build-sync-net-lanes-0144 P2: LICHII_COOP_SYNC_BOSS_PULL=0: never pulled into another player's boss fight
    // (walk in through the boss door). On by default.
    void SetPullIn(bool on) { pull_in_ = on; }
    static constexpr std::uint64_t kSendEveryUs = 2'000'000;
    static constexpr std::uint64_t kFightQuietUs = 6'000'000;   // no in_room for this long: over
    static constexpr std::uint64_t kPullEveryUs = 3'000'000;
    static constexpr unsigned kPullTries = 5;
    // fix-boss-entry-giveup-0143: a round of kPullTries given up (our Link swimming, in the air, in a menu or an event
    // all along) starts again once he has been movable for kMovableUs; at most kPullRounds rounds a fight, no loop.
    static constexpr unsigned kPullRounds = 3;
    static constexpr std::uint64_t kMovableUs = 2'000'000;
    static constexpr std::uint64_t kSkipEveryUs = 500'000;
    static constexpr std::uint64_t kSkipForUs = 6'000'000;
    // In the room this long without an event: the intro was not played
    // (seen before, for example), so the fight has begun.
    static constexpr std::uint64_t kNoIntroUs = 10'000'000;
    // An event in the fight this long is the boss's death even when the walk
    // still sees the boss (a dead boss actor may stay with its life unread),
    // unless the boss is known to be at full life (Local::boss_hurt false).
    static constexpr std::uint64_t kLongEventUs = 15'000'000;
    // The boss gone without a reading at life 0 counts as its death only this long after the event ended with us
    // still in the room (a scene change unloads it first: kd-twist run 20261120-074938).
    static constexpr std::uint64_t kGoneSettleUs = 2'000'000;
    // An event this soon after the fight began is never the boss's death: the
    // rest of an intro (a skipped one plays its next shot), not an outro
    // (integrate-p8: B skipped its intro and 0.1 s later took the next event
    // for Dm_..._BossOut, so the fight counted as won with nobody fighting).
    static constexpr std::uint64_t kMinFightUs = 10'000'000;
    // An event shorter than this near a boss room with no shut-in flag is not
    // its intro (a door opening, a text, Navi): it moves no one in (issue 148).
    static constexpr std::uint64_t kMinIntroUs = 3'000'000;
    // A leave notice (Actions::chat) waits this long, and is dropped when we have gone out of the room
    // meanwhile: a group that leaves together leaves no one behind to tell (#50).
    static constexpr std::uint64_t kLeaveNoticeUs = 1'000'000;

    // Network thread: BOSS_ROOM from the others. Taken on the next Tick.
    void Receive(const coop::protocol::Message& message);

    // Present thread, a few times a second.
    Actions Tick(const Local& local, std::uint64_t now_us);

    void Reset();

    // For the debug overlay and tests.
    enum class Phase : std::uint8_t { none, waiting, intro, fight, outro, done };
    Phase phase() const { return phase_; }
    bool InRoom() const { return here_ != nullptr; }  // our Link is in a boss room (as of the last Tick)
    // bsc-scenes-ledger: whether room `room`'s fight ended here while we were in its scene (its BOSS_ROOM defeated).
    bool Defeated(std::uint8_t room) const {
        return std::find(defeated_.begin(), defeated_.end(), room) != defeated_.end();
    }
    // Our game played this room's intro itself this visit (it ended, not skipped to follow the others): ready to own
    // the boss though the game has not set the intro's HavePlayedEvent flag (Gohma's is not set by then;
    // big-run-0115 hs-boss-fix-gohma: the intro's owner read unready, and the server gave her to the other game).
    bool OwnIntroPlayed() const { return own_intro_played_; }
    // fix-boss-gohma-intro-0151: counts our Link's room changes (into a boss room, out of it, or to another), so
    // what holds for one visit (Readiness) starts over at the next, also in the same scene (a warp to the dungeon's
    // entrance, a Game Over's continue, a walk out and in again).
    std::uint32_t Visits() const { return visits_; }
    // Our game runs the boss's intro now (row 244): an event in its room before the fight, or one within
    // kMinFightUs of the fight's start (the rest of it, as Gohma's own BossAppear), with our Link alive. Our boss is
    // the cutscene's then (King Dodongo still in his pit, Gohma in her intro animations), not the fight's: as owner
    // it would hold every other game's boss there (Readiness, `in_intro`). `event`: our game runs an event now.
    bool InIntro(bool event, std::uint64_t now_us) const;
    // build-hv-open-options-b1-0152 (a Heroes vs Villains spirit at a boss door): whether a player `is_hero` names is
    // past that room's boss door (their intro started or their fight is on, not beaten or left since), heard within
    // kFightQuietUs: the same fact the pull rests on (FightActive), by side. As of the last Tick.
    bool HeroPastDoor(const Room& room, std::uint64_t now_us, const std::function<bool(std::uint8_t)>& is_hero) const {
        return AnyHeard(room, now_us, is_hero, true);
    }
    // ... or says it is in that room at all (also only near it: in_room).
    bool AnyIn(const Room& room, std::uint64_t now_us, const std::function<bool(std::uint8_t)>& is_hero) const {
        return AnyHeard(room, now_us, is_hero, false);
    }

private:
    bool AnyHeard(const Room& room, std::uint64_t now_us, const std::function<bool(std::uint8_t)>& is_hero,
                  bool past_door) const {
        const std::uint64_t now = std::max(now_us, last_now_);  // (Step's clock: never before heard_at)
        return std::any_of(remotes_.begin(), remotes_.end(), [&](const auto& entry) {
            const Remote& r = entry.second;
            return r.in_room && (r.committed || !past_door) && r.room == room.index && r.scene == room.scene &&
                   now - r.heard_at <= kFightQuietUs && is_hero(entry.first);
        });
    }
    struct Remote {
        std::string scene;
        std::uint8_t room = 0;
        bool in_room = false;   // last heard in the room
        bool fighting = false;  // their intro is over (or never ran)
        bool committed = false; // their intro started or their fight is on: they are past the door (issue 148)
        bool beaten = false;    // they said defeated for this room
        std::uint64_t heard_at = 0;
    };
    // A leave notice waiting for kLeaveNoticeUs (#50).
    struct Leaving {
        std::uint8_t player = 0;
        const Room* room = nullptr;
        bool warp = false;  // the boss was beaten: the blue warp
        std::uint64_t at = 0;
    };
    void Take(const coop::protocol::BossRoom& m, std::uint64_t now_us, std::uint8_t self);
    void Notices(Actions& out, std::uint64_t now_us);
    Actions Step(const Local& local, std::uint64_t now_us);  // Tick without the notices
    // The fight here is over. Died: a body read at life 0 (Local::boss_read_dead; a proven death: beaten_here). GuessedOver: an
    // event taken for the death without that reading (a long event, no reading): it ends the pull, never more.
    // Both send BOSS_ROOM defeated, which says only "the fight is over" (G2 keeps proven deaths only).
    void EndFight(Actions& out);
    void Died(Actions& out);
    void GuessedOver(Actions& out, const char* why);
    // A guess with the boss gone or unread: never at once (a scene change unloads it), but once the event is over and
    // we are still in the room (the settle in Phase::outro); leaving the room first is no death (row 149).
    void SettleGone(Actions& out, const char* why, bool event, std::uint64_t now_us);
    void Say(Actions& out, const Room& room, coop::protocol::BossState state);
    bool FightActive(const Room& room, std::uint64_t now_us) const;
    bool OtherFinishedIntro(const Room& room, std::uint64_t now_us) const;
    void Commit(Actions& out, const char* why, bool event);  // we are past the door (issue 148)
    // The boss of the room we are in is beaten in our game and nobody fights there: no fight, no intro, no pull. Never
    // once a living boss was read in this visit, or with the boss unread its quest before the death: a death here sets
    // the quest too.
    bool NoFight(const Local& local, std::uint64_t now_us);

    // Our side.
    const Room* here_ = nullptr;
    bool provisional_ = false;   // outro from an event while the boss may be alive
    // The provisional outro is an event with the boss gone from the walk but never read at life 0: its death, or our
    // scene going down (a respawn's or a teleport's map change). Decided once the event is over and we are still in
    // the room (gone_settle_at_: kGoneSettleUs after it ended); leaving the room first is no death (row 149).
    bool gone_unread_ = false;
    std::uint64_t gone_settle_at_ = 0;
    const char* gone_why_ = "";  // the guess's reason, for the log
    // Our Link died in this room (the Game Over, then a continue or a reload): until he is up
    // again with no event, no event of ours is taken for the intro or the boss's death.
    bool died_ = false;
    bool boss_lived_ = false;   // this visit: the boss may have lived here (NoFight)
    bool no_boss_ = false;      // this visit: beaten in our game and never read alive (NoFight), whoever else fights
    bool empty_room_ = false;   // Phase::done by NoFight, not by a fight's end: taken back when it no longer holds
    std::optional<std::uint64_t> dead_unread_since_;  // our Link dead and no scene read since (kDeadLoadUs)
    std::uint64_t outro_at_ = 0;
    std::uint64_t fight_at_ = 0;  // when our fight phase began (kMinFightUs)
    Phase phase_ = Phase::none;
    std::uint64_t entered_at_ = 0;
    std::uint64_t sent_at_ = 0;
    std::uint64_t intro_at_ = 0;
    std::uint64_t skip_at_ = 0;
    bool skip_asked_ = false;
    std::uint64_t skip_since_ = 0;
    bool event_ = false;  // last Tick's event
    bool committed_ = false;  // we are past the door: shut in, or our intro is over (issue 148)
    bool own_intro_played_ = false;  // our intro ended here this visit, not skipped (OwnIntroPlayed)
    std::uint32_t visits_ = 0;       // room changes of our Link (Visits)
    // Our intro was told to the area rules (Actions::intro_here): only once past the door (issue 148).
    bool intro_told_ = false;
    std::uint64_t last_now_ = 0;  // the clock never goes back (server time can)
    std::optional<std::string> scene_;  // the scene of the last Tick with one
    std::vector<std::uint8_t> defeated_;  // rooms beaten while we were in this scene
    std::vector<Leaving> leaving_;        // leave notices waiting (#50)
    std::vector<std::uint32_t> told_;     // notices given in this scene: player | room << 8 | warp << 16
    // Pulling.
    bool pull_in_ = true;  // SetPullIn
    bool pull_off_said_ = false;
    unsigned pulls_ = 0;
    std::uint64_t pulled_at_ = 0;
    bool gave_up_ = false;
    unsigned round_ = 1;                          // the pull round of this fight (1 to kPullRounds)
    std::uint64_t gave_up_at_ = 0;                // when the last round was given up
    std::optional<std::uint64_t> movable_since_;  // our Link movable since (Local::movable), nothing: not now
    bool giveup_said_ = false;                    // the give-up chat line, once per fight
    bool unmade_said_ = false;  // row 361: the no-pull line, once per fight
    bool outside_said_ = false;  // A1: "outside the circle, still past the door" logged for this stretch
    void ForgetPulls();         // a new fight's pulls: round 1, nothing given up or said

    std::map<std::uint8_t, Remote> remotes_;  // by player number

    std::mutex inbox_mutex_;
    std::vector<coop::protocol::BossRoom> inbox_;
};

const char* PhaseName(Sync::Phase phase);

// Issue 148: an older build shared the boss fight's "shut in" flags, so saves made then can hold a
// shut boss door for good. Once per scene load, at the first frame where Link's place is
// known and Link is in no boss room, the names of CoopDungeon::NotShared() flags that are
// still set are given back to be cleared (0) in this game. Inside a boss room they are left
// alone (a real fight). Pure: the hook reads and writes the flags.
// fix-boss-intro-unmade-0143: an arena floor flag (DodongoCavern_BossGroundChange, FireTemple_BossGroundChange) is
// left alone while its boss's own appear flag is set in this save (our own fight is on: the room makes the boss from
// that flag; the boss's death sets it back to 0). And in a session (`session`), the save a co-op build left with a
// boss's intro played and the boss never made (the intro flow asked alone, Director::Join before this fix) gets that
// played flag back to 0, so the room's appear asker is there again and the door makes the boss: only where the
// room's logic deletes its asker by that flag (IntroMends: Fire Temple room 26, Volvagia), the boss's own appear
// flag 0 and its death not played (neither its death setting nor its death flow alone).
// Also in a session: Phantom Ganon's appear flag got from another player (older builds shared it) in a save whose own
// quest is still before the step his appearance sets (AppearMends; `read_quest`: a quest Enum's value in GameData by its
// hash). Not read: nothing is put back.
class StaleBossFlags {
public:
    using ReadQuest = std::function<std::optional<std::uint32_t>(std::uint32_t)>;
    std::vector<std::string_view> Check(const std::optional<std::string>& scene,
                                        const std::optional<Vec>& position,
                                        const std::function<bool(std::string_view)>& is_set, bool session = false,
                                        const ReadQuest& read_quest = {});
    // Whether `name` (one Check gave) is an intro's played flag put back, not an old build's shared flag.
    static bool IsIntroMend(std::string_view name);

private:
    std::optional<std::string> scene_;
    bool armed_ = false;
};

// Whether our game may own the boss of the room we are in (boss-copy-b; the
// server never gives a boss to a game that is not, object_presence::unready).
// Ready when our game has played the room's intro (its HavePlayedEvent flag),
// or when our boss was seen in its pre-battle phase and then out of it this
// visit: a late joiner's copy that follows an owner already in the fight is
// in the fight too, though its game never plays the intro. Kept until the
// room changes (Reset) or a new visit begins (Visit). A boss never seen pre-battle (no such animation
// known) is ready by the flag only. Pure: the glue reads both.
class Readiness {
public:
    // `intro_played`: nothing when the flag is not read. `pre_battle`:
    // CoopObjects::LastBossPreBattle. `room`: the room we are in.
    // `in_intro` (Sync::InIntro, row 244): our game plays the boss's intro now. Never ready then, whatever the flag
    // says (a save that saw the intro before, or our game asked to play it again with the others, has it set
    // already), and the boss leaving its pre-battle pose then is the intro moving it, not the fight.
    // `hurt`: CoopObjects::LastBossHurt (row 164 follow-up): a boss that lost life this visit is in its fight (a boss
    // waits at full life), so a late arrival's copy following it is ready too, also a boss with no pre-battle
    // animation known (every boss but Gohma): before, such a game stayed unready the whole fight and its stun never
    // took the boss.
    // `appear_due` (fix-gohma-intro-twice-0152, Director::AppearDue): the boss asks her own Appear and our game has not
    // taken it in this fight: not ready, whatever the flag or her animation says, until it is taken or she lost life. The
    // door's cutscene (the flag) is only the first part, and a game ready after it took her in the middle of her
    // owner's Appear. fix-gohma-one-starter-0152: that cutscene also walks her out of her wait ('Walk_Start'), which
    // read as "her fight began" and handed her over before anybody had asked her Appear.
    bool Step(std::uint8_t room, std::optional<bool> intro_played, std::optional<bool> pre_battle,
              bool in_intro = false, std::optional<bool> hurt = std::nullopt, bool appear_due = false);
    void Reset();
    // fix-boss-gohma-intro-0151: `visit` is Sync::Visits(); a new one starts over (Reset). Before, only leaving the
    // boss's scene did: a game that fought Gohma once stayed ready through a warp back to the Deku Tree's entrance
    // and into her room again, so in her next ceiling wait (the intro not played) the server gave her to it.
    void Visit(std::uint32_t visit);
    // True once, at the Step that found our boss out of its pre-battle phase.
    bool TakeFoughtNews() { return std::exchange(fought_news_, false); }

private:
    std::optional<std::uint8_t> room_;
    std::optional<std::uint32_t> visit_;  // (Visit; kept by Reset)
    bool seen_pre_battle_ = false;
    bool fought_ = false;
    bool fought_news_ = false;
};

// The emulator side (coop_boss_game.cpp). LICHII_COOP_BOSS=0 turns it off;
// LICHII_COOP_BOSS_MOVE=matrix (default: auto) never uses the scene change;
// LICHII_COOP_DEBUG_BOSS=1 logs the phase each second.
//
// Present thread, once per presented frame. `main_base` 0 when the game is
// not up; `session` null when not connected.
// `shut_in`, `boss_beaten`: Local::shut_in and ::beaten, read by the hook from the game's flags. `in_menu`: a menu in front (PLAYER_STATUS's).
void Frame(Core::System& system, std::uint64_t main_base, const std::optional<std::string>& scene,
           const std::optional<coop::protocol::Vec3>& position, bool event_running,
           std::optional<bool> shut_in, coop::host::Session* session, std::uint64_t server_now_us,
           bool in_menu = false, std::optional<bool> boss_beaten = std::nullopt);

// Network thread, from the session's on_event.
void OnEvent(const coop::net::Event& event);
// The host loaded a save (FLAG_RESET): the fights this session knew (beaten bosses, the heart
// container's answer and cap, an intro in progress) are forgotten, as on a disconnect.
// guest: the host's FLAG_RESET taken as a guest (deaths told after it came in stay: Record::MarkReset).
void ForgetFights(bool guest);
// fix-gohma-guest-pulled-0152: the host's own save is in (before its room is). The fights of the game before it are
// forgotten here; the FLAG_RESET, which comes only when the load window ends, then keeps a fight begun since.
void OwnLoadIn();
// Our game has a save in, whichever it is, host or guest: out of the boss room for everyone (OwnLoads::Loaded).
void OwnSaveLoaded();

// For /teleport (coop_teleport.h), present thread:
// - our boss fight runs (its intro, fight or outro phase);
bool Fighting();
// - design-unstuck-row-0143: the boss room of a fight (intro or fight phase, ours or a partner's) in that scene, or
//   null (CoopBossScenes::Director::FightRoomIn);
const Room* FightRoomIn(std::string_view scene);
// design-boss-target-steer-0142 phase 0 (proof N1-N3): the calc thread, once a frame (coop_objects.cpp, its
// own caller in every session, PvP or not): reads Target slot 0 of every boss this game owns while another player's body is here, publishes
// those bodies' Life components for the Life step's N2 note, and logs the aim watch's lines ("boss aim: ...").
// Nothing while no shared walk names a boss of ours (solo: never). Phase 1 (coop_boss_aim.h): a steered boss's slot 0
// is set to the player it goes at, on the owner and on each copy (the owner's pick): the one game call of this frame
// (ActorLink::Set) is returned for the cave; the hits it landed on another player's copy go to that player's game.
std::optional<CoopPuppet::Call> AimFrame(CoopPuppet::Guest& guest, std::uint64_t main_base);
// design-boss-twinrova-ganondorf-0144 G1: the call AimFrame returned came back with x0 = result (the refill's steps).
void AimCallDone(std::uint64_t result);
// - the game's scene change, as the pull into a boss room asks it (taken
//   only while an event runs); an empty `start` is the scene's own start, an
//   empty `scene` clears an earlier request;
bool AskSceneChange(Core::System& system, std::uint64_t main_base, std::string_view scene,
                    std::string_view start);
// - our Link moved to `to` in this scene, the boss pull's free-play move.
bool MoveLink(Core::System& system, std::uint64_t main_base, const Vec& to);
// - test only (`face X Z`): our Link turned on the spot to face the world point (x, z).
bool FaceLink(Core::System& system, std::uint64_t main_base, float x, float z);
// - test only (the play-test state's `facing`, fix-tooling-facing-0144): our Link's actor rotation (+0x328, rows of 3,
//   row-major; the matrix FaceLink writes and the forms read his forward from). Nothing: no Link actor or not read.
std::optional<std::array<float, 9>> LinkRotation(Core::System& system, std::uint64_t main_base);

// The game's own skip of the event that runs now (SeqOneShotEventRequestForceSkip's call, made from the cave on the
// game's calc thread): the boss intros' skip, shared with the shared story cutscenes (story-skip-together,
// coop_shared_scenes.h SkipTogether). False when it cannot be asked (LICHII_COOP_BOSS=0: no cave caller; no main).
bool ForceSkip(std::uint64_t main_base);
// The last force skip's outcome: `seq` rises once per outcome; `event` the event skipped (0: no event to skip);
// `x0` what the game's skip returned.
struct SkipResult {
    std::uint32_t seq = 0;
    std::uint64_t event = 0;
    std::uint64_t x0 = 0;
};
SkipResult LastSkip();

// Boss cutscenes for the area (coop_boss_scenes.h), present thread, for the hook:
// - our game's PlayerStatus.MaxLife this frame (nothing: unread);
void SetMaxLife(std::optional<std::int32_t> max_life);
// Our Link's maximum was raised to this by another game's pickup (the shared MaxLife flag): no heart claim of ours.
void NoteMaxLifeFromOthers(std::int32_t max_life);
// - a maximum life to write in our game (the one shared heart container), once;
std::optional<std::int32_t> TakeMaxLifeWrite();
// - the most our own game may raise our maximum life to now (FlagWatcher::cap_max), or nothing;
std::optional<std::int32_t> MaxLifeCap();
// - boss events to ask our game for by name (the live-event requester);
std::vector<std::string> TakeWantedEvents();
// design-boss-door-entry-0142: a boss door's own event for our game, with its starter actor (our Link or the door),
// for the live-event requester's WantOwn (per player: never the shared played-event path). Present thread.
std::vector<std::pair<std::string, std::uint64_t>> TakeDoorAsks();
// build-rush-end-p1-0144: a boss rush stage's end for our game alone (coop_rush_end.h), for the requester's WantOwn
// (no starter, CoopRushEnd::kMaxAgeUs). Present thread.
std::vector<std::string> TakeRushEndAsks();
// fix-ganon-p2-starter-0144 P1: (event, body) pairs for the requester's WantByBody: Ganon's settings, asked through
// our own body's performer (CoopBossScenes::StarterBody), never by name alone. Present thread.
std::vector<std::pair<std::string, std::string>> TakeBodyAsks();
// fix-held-intro-asker-0153: appear settings to ask through the room's asker at the place given (Requester::WantByAsker).
std::vector<std::pair<std::string, std::array<float, 3>>> TakeAskerAsks();
// - test only (the autotest's `event NAME`, coop_testinput.cpp): one more event for that requester.
void WantEvent(std::string name);
// - lines for the chat box ("<name> entered the boss room of ...").
std::vector<std::string> TakeLines();
// - row 136: whether our game's own death of boss `boss` (BOSS_SCENE's index) may still run here
//   (CoopBossScenes::Director::DeathMayRun; with the boss cutscenes off, LICHII_COOP_BOSS_SCENES=0 or no request
//   wrap, the Director never asks one: false; the hook also waits while our game runs any event).
bool DeathMayRun(std::uint8_t boss);
// - U14: the same as the hold's name for the log (nullptr: none).
const char* DeathHold(std::uint8_t boss);
// - design-final-castle-escape-0152: whether our game ran boss `boss`'s death event in this fight, and whether that
//   death scene still plays as far as our game heard (Director phase outro: no game's end of it yet).
struct DeathScenes {
    bool ran = false;
    bool playing = false;
};
DeathScenes DeathScenesOf(std::uint8_t boss);

} // namespace CoopBoss
