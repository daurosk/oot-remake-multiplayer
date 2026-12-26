// SPDX-License-Identifier: GPL-3.0-or-later
//
// The Forest Temple's twisting hallways (docs/dungeon.md, "Twisting hallways"): an eye above each hallway's door
// (Obj_ForestTemple_TwistRelief_A_01 west, _A_02 east) turns its hallway when shot: the eye asks the event setting
// ForestTemple_Room11_RoomSpin or _Room22_RoomSpin, whose flow plays Dm_ForestTemple_0005 or _0007 (it runs
// EventTriggerRelocateTwistCorridor). In co-op a turn changes the
// hallway for everyone, so it must never turn under another player standing in it: while a player who can move
// stands inside the hallway on the shooter's side, our game's ask of the turn is refused at the request (the eye
// does nothing, no cutscene), the shooter is told who is in the way, and the player inside is told to step out
// (a chat line). A player who is down, spectating or away (paused, in a menu, loading, in their own event, dead)
// never blocks it. Plain logic: tested in tests/lichii/hallway_test.cpp; coop_hookshot.cpp asks it at the
// game's event request, coop_hook.cpp posts its lines.
#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "coop_puppet.h"

namespace CoopHallway {

using Vec = std::array<float, 3>;

inline constexpr std::string_view kScene = "ForestTemple";

// The hallway a place is in: 0 the west one, 1 the east one; none elsewhere. Each is its trigger box from the
// map (an Area 5 x 5 x 21 at x -56.43 / 56.57, y 121.67, z -32.89; its door markers at z -12.8 and -53.2), a
// little wider so a Link at its walls counts.
std::optional<int> HallwayAt(std::string_view scene, const Vec& p);

// The hallway the eye a player at `shooter` shot turns: the one on its side of the temple (the eyes are at
// x -56.5 and 56.5, each above its own hallway's door).
int HallwayOfShooter(const Vec& shooter);

// Whether `event` is a hallway turn: the eye's settings ForestTemple_Room11_RoomSpin / _Room22_RoomSpin, or the
// twist flows Dm_ForestTemple_0005 / _0007.
bool IsTurn(std::string_view event);

// The hallway a turn's event turns, by its name (west Room11 / 0005, east Room22 / 0007); none for any other event.
std::optional<int> HallwayOfTurn(std::string_view event);
// The hallway whose eye judges our ask of `event` (Answers): only the room's settings. The twist flows Dm_* are what an
// accepted setting plays, so they are never judged: one asked long after the arrow would be taken for an earlier turn's.
std::optional<int> HallwayOfEyeAsk(std::string_view event);

struct Other {
    std::uint8_t number = 0;
    std::string name;
    Vec position{};
    std::optional<std::string> scene;
    bool can_move = true;  // false: down, spectating or away (never blocks)
};

struct Verdict {
    bool refuse = false;
    int hallway = -1;
    std::vector<std::string> who;  // the names of the players inside, by number
};

// Our game asks `event` with our Link at `self` in `scene`: refused when it is a turn and a player who can move
// stands inside the hallway it turns.
Verdict Decide(std::string_view event, std::string_view scene, const Vec& self, std::span<const Other> others);

// What we say about a refusal (to us), and the chat line we send (to the ones inside).
std::string OurLine(const Verdict& v);
std::string TheirLine(const Verdict& v);

// --- A turn made in another game ---
//
// Each game's loaded hallway follows its turn flag live: the room graph gives it to the corridor's `Twist` plug and to
// the eye's relief every update (Room_23_Prefab_da46, Room_26_Prefab_2a87: HoldGameDataGetBoolSimple through a gate
// with UpdateOnce 0), and the corridor's AI runs its own turn whenever `Twist` differs from the state it is in: the
// flag is the state. (The eye switch gets the flag too, and asks the turn event for it: Answers below.) So another
// player's turn needs only the flag, and it waits here only while a turn would go round our Link, or while an event of
// ours runs (our own turn's flow reads the flag and writes its opposite: a flag that lands before that read would turn
// the hallway back).

// The hallway whose turn `hash` holds: 0 west (TwistedCorridor_A_02, and _A_03/_A_04, the steps the same flow
// Dm_ForestTemple_0005 writes), 1 east (TwistedCorridor_A_01, Dm_ForestTemple_0007); none for any other flag. The
// flags' numbers are not the actors': corridor A_01 (west) reads flag A_02, corridor A_02 (east) flag A_01.
std::optional<int> HallwayOfFlag(std::uint32_t hash);

// The flag each hallway follows (west, east).
extern const std::array<std::uint32_t, 2> kTurnFlags;

// Our Link, as last read.
struct Here {
    std::string_view scene;
    std::optional<Vec> at;  // none: not read this frame
    bool in_event = false;  // an event our own Link is in
};

// Whether another player's turn of `hallway` waits in our game now: our Link is in the hallway or in the chamber at its
// far end, which turns with it (more than HallwayAt's trigger box), or in an event, or is not read.
bool TurnWaits(int hallway, const Here& here);

// The eye's answer to another player's turn is not run (A368, runs NEXT2-279 and NEXT2-291). The eye switch
// (Obj_EyeSwitch_A_01 west, _A_07 east, one AI) gets the turn flag on its plug `BootUp` (the west room's graph gives it
// the flag's opposite), and its AI takes a `BootUp` that differs from its own state as it takes an arrow. The order of
// its state (its plug `OnState`) and of the turn event's trigger (`isHit`) tells the two apart:
//   - an arrow: `isHit` first, a frame later the state changes, away from `BootUp`. The turn is run at that change.
//   - it followed the flag: the state changes first, then `isHit`. The hallway has that state already: no turn is run.
// The state at the ask alone does not tell: a far eye is live for two frames at a turn, changes its state, and asks only
// when the next turn wakes it, its state then the opposite of `BootUp` as after an arrow (run NEXT2-325).
// An eye that was asleep, not loaded or under ice (`isDissableHit`) at the write asks when it wakes, and is judged then.
// An eye made anew takes `BootUp` as its state and asks nothing.

// The eye of a hallway as it is now.
struct Eye {
    bool state = false;  // its own state (`OnState`)
    bool told = false;   // what the room tells it (`BootUp`)
};

// The eyes (west, east): the actor and its place in the map.
struct EyePlace {
    std::string_view actor;
    Vec at;
};
inline constexpr std::array<EyePlace, 2> kEyes{{
    {"Obj_EyeSwitch_A_01", {-56.5f, 131.5f, -10.8f}},
    {"Obj_EyeSwitch_A_07", {56.5f, 131.5f, -11.0f}},
}};

// The loaded eye of `hallway`, or nothing (not there, or a plug not read): `why` then names the part that failed, with
// the plugs that were there. Reads only.
std::optional<Eye> ReadEye(CoopPuppet::Guest& guest, std::uint64_t main_base, int hallway, std::string* why = nullptr);

// Judges our game's asks of a turn by the eye. The eye asks every frame while it opens or shuts (about 2.5 s). In
// such a run of asks an arrow is only a state that changed, away from `BootUp`, since the run's first ask; a `BootUp`
// that changes under the asks (a second turn made elsewhere) is none.
class Answers {
public:
    static constexpr std::uint64_t kBreak = 10;  // frames with no ask: that run of asks is over
    // Our game asks the turn of `hallway`, its eye being `eye` (none: not read, so the ask is run as in solo). With no
    // session since the game started no other player's turn can be followed: every ask is run. After a session the eye
    // is still judged: one far away may owe its answer to a friend's turn yet.
    // `why`: for the log, what of the eye was not read.
    bool Refuses(int hallway, const std::optional<Eye>& eye, bool in_session, std::string_view why = {});
    // A session starts or ends: no run of asks goes on from before.
    void Forget() { of_ = {}; }
    // Once a frame of a session (`world_runs`: no menu has our world standing, so asks are due); the log lines due.
    std::vector<std::string> Frame(bool world_runs);

private:
    struct One {
        bool asked = false;
        bool shot = false;   // this run of asks is an arrow's
        bool late = false;   // it began with a state other than `BootUp`: an earlier turn's answer
        bool state = false;  // the eye's state at the last ask
        std::uint64_t last_ask = 0;
        std::uint32_t refused = 0;
        bool unread = false;
        bool unread_said = false;
        std::string why;  // (of the first ask not read)
    };
    bool had_session_ = false;
    std::uint64_t frame_ = 0;  // frames in which our world ran
    std::array<One, 2> of_{};
};

// Says in the log when one of our loaded hallways' flags changed: by our own turn, or taken over from another player.
class TurnWatch {
public:
    // Once a frame, with the two flags' values (kTurnFlags; none: not read). Nothing is said for the first values
    // read in the temple (the room loads with them).
    std::vector<std::string> Frame(const Here& here, const std::array<std::optional<bool>, 2>& turned);

private:
    std::array<std::optional<bool>, 2> last_{};
};

// The refusals' lines, said at most once every kSayEveryUs per hallway (the eye can be shot again at once).
class Lines {
public:
    static constexpr std::uint64_t kSayEveryUs = 4'000'000;
    void Refused(const Verdict& v, std::uint64_t now_us);
    std::vector<std::string> TakeOurs();
    std::vector<std::string> TakeChats();

private:
    std::array<std::uint64_t, 2> said_at_{};
    std::vector<std::string> ours_;
    std::vector<std::string> chats_;
};

// --- The module's glue (any thread; the event request is on a game thread) ---

// Whether our game's ask of `event` is refused now (reads the last frame's map view and who can move); a refusal
// queues its lines. Our eye's answer to another player's turn (Answers) is refused with no line. False when co-op is
// off or nothing is known. On the thread of the event request (`guest`: guarded reads of the game).
bool RefuseAsk(std::string_view event, CoopPuppet::Guest& guest, std::uint64_t main_base);
// Once a frame of the game (Answers::Frame); the log lines due.
std::vector<std::string> AnswersFrame(bool world_runs);
// A session starts or ends: nothing judged in an earlier one counts.
void ResetAnswers();
// Players who cannot move now, bit n for player n (set once a frame by the down-but-not-out glue).
void SetCannotMove(std::uint32_t mask);
// The lines queued since the last call: ours for the chat box, theirs to send as chat.
std::vector<std::string> TakeOurLines();
std::vector<std::string> TakeChatLines();

} // namespace CoopHallway
