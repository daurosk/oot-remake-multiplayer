// SPDX-License-Identifier: GPL-3.0-or-later
// switch-look: a switch another player pressed looks pressed on our screen too.
//
// Root cause (one for all kinds): another player's press reaches our room as its result only. The room's event is
// never replayed (coop_event_result.h sets our asker's outputs, the flags land) and a timed switch's output plug is
// held from outside (coop_switch_share.h). Neither tells the switch itself, so its plate stays up, its eye open, its
// crystal dark. Here the switch's own AI is told, by the value it keeps for "I am on", and it does the rest as after a
// local press: the plate goes down with its sound, the eye shuts, the crystal lights, the rusty switch sinks.
//
//   latch_plate  Obj_StepSwitch_A_01, A_04, A_05, Obj_DiveSwitch_A_01: board bool IsOn. Its AI graph writes IsOn in two
//                places only: from BootUp once when the AI starts, and 1 in the selector's On branch; nothing writes 0
//                after that, and IsOn is one of the selector's ForceOn inputs. So a pressed plate stays down when its
//                player steps off, until its room unloads, and there is no let-go. (Kept logs of two-game runs agree:
//                OnState went off only with the plate's actor. In the game with the look on it is not proven yet.)
//   timed_plate  Obj_StepSwitch_A_02: its unwired input BootUp while the other's press lasts, then board bool ForceOff
//                (its Off branch clears it first thing; cleared here too if it did not). Not when our own player
//                pressed or stood on it too (Look::ours): then BootUp only, and its own time runs out.
//   weight_plate Obj_InsideJabu_Jabu_StepSwitch_A_03: its unwired input BootUp while the other's press lasts.
//   eye          Obj_EyeSwitch_A_02, A_03, GlassTruth_A_02: board bools isActive and isInitActive (writes no output).
//   timed_eye    Obj_EyeSwitch_A_05: its own animation commands OnWait and OffWait (writes no output).
//   timed_plate and weight_plate while the switch share only waits (Look::look_only: our asker could still fire, and
//                BootUp would make the plate write the OnState that raises it): its own animations Button_Pushed and
//                Lock_Locked on their partial slots, let go with Button_Wait and Lock_Wait, and its button held down
//                by its slider (below). Also when BootUp cannot be set (lane run NEXT2-235, 2b).
//   hammer       Obj_HammerSwitch_A_01: board IsFirstOn 0, then CurrentState 1 (its press animation, then 2 itself).
//   crystal      the SwitchHitOnce ones: board bool Active.
//
// Awake: the game skips the calc of a far actor (coop_copy_awake.h), and of the eye switches even in view (their LOD
// setting AlwaysCalcSkipInFront): the value is set and no AI reads it, so the eye stayed open (lane run NEXT2-222). A
// told switch is therefore kept awake for kAwakeMs (Looker::Awake, CoopCopyAwake::Table::PublishLooks). kCheckMs after
// the telling it is read back: a value put back is set again, an eye that still shows open plays OnWait.
//
// The button of a floor plate is a dynamic body on a slider, pushed up by a motor: its animation does not move it (lane
// run NEXT2-235: the collar closed, the button stayed up). With a player on it the plate's AI sets the motion type of the
// button and of the slope body fixed to it to 1, so that they follow their bone down, and back to 2 with nobody on it;
// the slider's up end, set to its pressed end once On, holds it down. Both are done here (Looker::Slide): the motion type,
// then the up end, which still holds it if the AI makes the button dynamic again. The AI also turns the
// plate On when the button is within DistanceThreshold_ToOn of the pressed end, whoever put it there, and gives the
// button back to the physics then, so for that time the pressed end is moved kPastPressed further down, first of all.
// (Until lane run NEXT2-295 the two ends were mixed up here: the pressed end went to the up end's place, the ends
// crossed, and the button hung 0.09 to 0.18 of 0.25 m down, or did not go down at all.) Let go: the motion type, the up end, and the pressed end
// once the button is up, or once something real (a crate) pushes it below that end. Our own player on it: both ends back at once, their press is the game's own; the motion type is
// then as the game wants it, and is put back when they are off.
//
// Two sources: the lines the switch share holds or waits for (look_only), and the room
// events of coop_eye_switch.h's table once our game has them played. latch_plate, hammer and crystal write OnState
// themselves, so an event's switch of those kinds waits until our asker is gone or its guard flag is on: no replay.
// An event played before we came to the switch changes nothing: the room's own load decides then, as in solo.
//
// Not told: switches that arm themselves again (Obj_InsideJabu_Jabu_StepSwitch_A_04, Obj_SwitchHit_A_04 and A_06),
// Obj_LakeHrl_SwitchHit_A_01 (in neither table) and the sun switches (Obj_SolarSwitch_*).
//
// The value names are read from the switches' AI graphs; the floor plate and the eye are seen in the game. LICHII_COOP_SWITCH_LOOK=0
// turns it off. No emulator code (tests/lichii/switch_look_test.cpp).
#pragma once

#include <cstdint>
#include <deque>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "coop_puppet.h"

namespace CoopSwitchLook {

enum class Kind : std::uint8_t { none, latch_plate, timed_plate, weight_plate, eye, timed_eye, hammer, crystal };
Kind KindOf(std::string_view actor);
// Once told, the switch stays on by itself and writes its OnState: what its plug says then is not our player's press.
bool Latches(Kind kind);
// A plate whose button shows up (Button_Wait): nobody presses it in our game, whatever its OnState says (another
// player's weight sets that alone, coop_lift_ride's stander). `shown`: its slots' commands. The share asks it too.
bool ShowsUp(const std::vector<std::string>& shown);
// Whether an event's switch of this kind is told at all, and whether it must wait for our asker (it writes OnState).
bool ForEvent(Kind kind);
inline bool WaitsForAsker(Kind kind) { return Latches(kind); }

inline constexpr std::uint64_t kFindMs = 1000;    // a value not found this long is given up
inline constexpr std::uint64_t kSettleMs = 300;   // after a let-go: the switch's AI puts its own output back
inline constexpr std::uint64_t kWantMs = 2000;    // no walk this long (a load): the holds are over
inline constexpr std::uint64_t kAwakeMs = 5000;   // a switch told, or let go, is kept awake this long
inline constexpr std::uint64_t kCheckMs = 1000;   // a told switch is read back this often
inline constexpr int kRetells = 5;                // told again at most, one hold
inline constexpr std::uint64_t kRiseMs = 3000;    // a button let go that is not up by then is said, and no longer kept awake

// The button's slider, as the game's own nodes walk it (QueryPhysicsSliderConstraintIsOnTheEdge, main+0xc0b810).
namespace slider {
inline constexpr std::uint64_t kActorParts = 0x270, kPartPhysics = 0x50, kPhysics = 0x20;  // actor to its physics
inline constexpr std::uint64_t kConstraintSet = 0xd8, kConstraints = 0x20;  // physics to its list of constraints
inline constexpr std::uint64_t kListCount = 0x10, kListItems = 0x18;        // the list: s32 count, pointers to items
inline constexpr std::uint64_t kItemName = 0x00, kItemConstraint = 0x20;    // an item: the name's hash, the constraint
inline constexpr std::uint64_t kData = 0x38;                                // the constraint's slider data
// f32, metres, heights counted upwards from the button's own place: SliderLimitMin (-0.25 or -0.375 on the game's plates)
// and SliderLimitMax (0; the plate's own On sets it to the pressed end). Read in both games, lane run NEXT2-295.
inline constexpr std::uint64_t kPressedEnd = 0x64, kUpEnd = 0x68;
inline constexpr std::uint64_t kBodies[] = {0x110, 0x118};         // the constraint's two bodies (one may be null)
inline constexpr std::uint64_t kBodyY = 0x9c;                      // f32: y in a body's 3x4 transform at +0x80
inline constexpr std::uint64_t kBodyFlags = 0x70;                  // u64: bit 6 motion type 0, bit 7 type 1, else 2
inline constexpr std::uint64_t kBodyPending = 0x60;                // what is asked of the body and not done yet, or null
inline constexpr std::uint64_t kPendingFlags = 0x100, kPendingMotion = 0x84;  // u64: bit 2 a motion type; it, u32
// (constraint, s0): what the node OneShotPhysicsSliderConstraintSetSliderLimit calls; both wake the bodies.
inline constexpr std::uint64_t kSetPressedEnd = 0x38a2950, kSetUpEnd = 0x8302f0;
// (body, w1): the game's setter of a body's motion type. Done with the next physics step; nothing when it has it.
inline constexpr std::uint64_t kSetMotion = 0x15aec0;
inline constexpr std::uint32_t kFollowsBone = 1, kDynamic = 2;  // kinematic, dynamic
}  // namespace slider
inline constexpr float kDownShare = 0.9f;                          // of its stroke: less is said as NOT DOWN
inline constexpr float kPastPressed = 1.0f;                        // metres, downwards
inline constexpr float kMinStroke = 0.02f, kMaxStroke = 2.0f;      // a slider read outside these is left alone

struct Look {
    std::uint64_t address = 0;
    std::string_view name;  // the actor's, of a static table
    bool ours = false;      // our own player pressed it too, or stands on it
    bool look_only = false;  // the share does not hold it (our asker could fire): nothing that writes its OnState
    bool operator==(const Look&) const = default;
};

// Which events of the table were played while we looked at their switch, with another player here.
class Events {
public:
    void Begin() { ++walk_; }
    // One switch of this walk. True from the walk on where its event turned played in front of us.
    bool Rose(std::uint64_t address, std::string_view event, bool played, bool others_here);
    void End();  // forgets the switches this walk did not see (their room went)

private:
    struct State {
        bool played = false;
        bool rose = false;
        std::uint64_t walk = 0;
    };
    std::map<std::pair<std::uint64_t, std::string_view>, State> states_;
    std::uint64_t walk_ = 0;
};

class Looker {
public:
    // Present thread, each objects walk: every switch that is on for another player now. `here`: every switch of this
    // walk (names read during the call only): an input is stored only when no other switch of its kind shares it. Its
    // `ours`: our own player stands on it, whatever it shows (a plate just let go shows up already).
    void Want(const std::vector<Look>& on, const std::vector<Look>& here, std::uint64_t main, std::uint64_t now_ms);
    // The svc caller (CoopCallers contract, as CoopTorchFlame::Flame).
    std::optional<CoopPuppet::Call> Step(CoopPuppet::Guest& guest, bool after_call, std::uint64_t result,
                                         std::uint64_t now_ms);
    std::vector<std::string> TakeNotes();
    // The switches to keep awake now (present thread, after Want).
    std::vector<std::uint64_t> Awake(std::uint64_t now_ms);

private:
    enum class Slid : std::uint8_t { no, end_moved, down };  // its own; the pressed end moved; the up end too
    struct State {
        std::string_view name;
        Kind kind = Kind::none;
        bool held = false;
        bool let_go = false;           // the release has begun
        bool ours = false;             // Look::ours at any walk of this hold
        bool look_only = false;        // Look::look_only; once told by its input it stays so
        bool no_input = false;         // its BootUp cannot be set: shown as if look_only
        bool on_it = false;            // our own player is on it, as of the last walk
        Slid slid = Slid::no;
        bool no_slider = false;        // none found, or its ends make no sense: said once
        float up_end = 0.0f, pressed_end = 0.0f;  // the slider's own, while slid
        std::optional<float> y[2];               // its bodies' height before
        std::uint64_t bodies[2] = {};  // the button and its slope, while we have them follow their bone
        std::uint64_t rise_ms = 0;     // the up end was put back
        std::size_t step = 0;          // of the kind's steps, done so far
        int retells = 0;
        bool checked = false;          // the read-back line is said
        std::uint64_t check_ms = 0;    // the next read-back
        bool told = false;             // we changed something
        bool noted = false;
        std::uint64_t since_ms = 0;    // the hold or the let-go began
    };
    struct Result {
        std::optional<CoopPuppet::Call> call;
        bool forget = false;
    };
    Result Look1(CoopPuppet::Guest& guest, std::uint64_t actor, State& s, std::uint64_t now_ms);
    std::optional<CoopPuppet::Call> SetBoard(CoopPuppet::Guest& guest, std::uint64_t actor, State& s,
                                             std::string_view key, bool is_s32, std::uint32_t value,
                                             std::uint64_t now_ms);
    void SetBootUp(CoopPuppet::Guest& guest, std::uint64_t actor, State& s, std::uint8_t value, std::uint64_t now_ms);
    std::optional<CoopPuppet::Call> Play(CoopPuppet::Guest& guest, std::uint64_t actor, std::size_t command,
                                         std::int32_t slot = 0);
    std::optional<CoopPuppet::Call> PlayPart(CoopPuppet::Guest& guest, std::uint64_t actor, State& s, bool lock,
                                             bool on, std::uint64_t now_ms);
    std::optional<CoopPuppet::Call> SetMotion(CoopPuppet::Guest& guest, std::uint64_t actor, std::uint64_t constraint,
                                              State& s, bool follow);
    std::optional<CoopPuppet::Call> Slide(CoopPuppet::Guest& guest, std::uint64_t actor, State& s,
                                          std::uint64_t now_ms);
    std::optional<CoopPuppet::Call> Check(CoopPuppet::Guest& guest, std::uint64_t actor, State& s,
                                          std::uint64_t now_ms);
    void Release(State& s, std::uint64_t now_ms);
    void Note(const State& s, const std::string& what);

    std::mutex mutex_;  // everything
    std::map<std::uint64_t, State> states_;  // by actor
    std::vector<std::pair<Kind, std::uint64_t>> plates_;  // the last walk's switches told by an input
    std::uint64_t main_ = 0;
    std::uint64_t wanted_ms_ = 0;
    std::vector<std::string> notes_;
    std::map<std::uint64_t, std::uint64_t> awake_;  // by actor: until when
    bool over_ = false;                // more of them than the table takes: said once
    std::deque<std::uint64_t> frame_;  // still to look at this frame
    std::uint64_t block_ = 0;          // for the animation call only: the request, then a cell for each command
    bool asked_malloc_ = false;
    bool failed_ = false;
};

Looker& TheLooker();
Events& TheEvents();  // the present thread's

}  // namespace CoopSwitchLook
