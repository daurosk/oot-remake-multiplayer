// SPDX-License-Identifier: GPL-3.0-or-later
//
// Down but not out, the hook's side (coop_dbno.h has the rules; docs/
// play-online.md "Down but not out"). Only where the game's own Life step
// calls the module (Hookshot patch 0007, LIFE_STEP) can a lethal hit be held
// back; anywhere else the rules stay out of the way and death is the game's.
#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "coop/host/player_reader.hpp"
#include "coop/protocol/messages.hpp"   // design-trial-seats-0145 S3: a seat's messages (SeatsOut::wire)
#include "coop_dbno.h"

namespace coop::host {
class Session;
}
namespace coop::net {
class Client;
struct Event;
}

namespace CoopDbno {

// The network thread, from the session's on_event.
void OnEvent(const coop::net::Event& event, coop::net::Client& client);

// "/dbno ..." typed in the chat: answered here (true), else false.
bool OnChat(std::string_view text, coop::host::Session& session);

// Once a frame, after the objects walk (our Link's life) and the puppets. `session_over`: Input::session_over.
void Frame(const std::optional<std::string>& scene, const std::optional<coop::host::PlayerReading>& reading,
           coop::host::Session* session, std::uint64_t server_now_us, bool session_over = false);
// Nothing of the rules is left on our Link (CoopDbno::Settled above, no event shield either). The frame's thread.
bool SettledNow();

// Chat notices since the last call.
std::vector<std::string> TakeLines();

// --- The game's threads ---

// A Life component's life value entry; the value is the int32 at its + 8
// (as the objects walk reads it).
inline constexpr std::uint64_t kLifeValueEntry = 0x1c10;

// The guard the Life step asks (LifeGuard::Step), for our Link only.
LifeGuard& TheGuard();

// The objects walk: our Link's Life component (0: none seen), for the Life
// step to know it. Any thread.
void SetOurLifeComponent(std::uint64_t component);
std::uint64_t OurLifeComponent();
// The objects walk: our Link's BSA and PerceptionEmitter components (0:
// none), for the crawl and unseen (coop_dbno_body.h), and whether our Link
// is Player_Adult (no crawl animations: Body::DownVerb), and our Link itself
// (the adult's lying pose, Body::kLyingPose; 0: none). Any thread.
void SetOurComponents(std::uint64_t bsa, std::uint64_t emitter, bool adult, std::uint64_t actor = 0);
// Our Link's BSA as the objects walk last set it (0: none seen). Any thread. Unlike Body::OurBsa it needs no
// connection (the crawl's copy is set only by the DBNO frame).
std::uint64_t OurBsaNow();

// The Life step hook (any game thread): the sum to take off `component`,
// whose life is `life`, when the frame's own sum is `sum`. Our Link's goes
// through the guard, then takes what the rules lower the life to (out: 0,
// so the game's own death runs); a split-screen seat's in a run through its own Seat (SeatLifeStep); any other is the
// game's.
std::int32_t LifeStep(std::uint64_t component, std::int32_t life, std::int32_t sum);

// The objects walk: the life our Link is to be raised to now, once (nothing:
// none): a revive, or a Link the game left at no life while downed.
std::optional<std::int32_t> TakeLifeWrite();

// The game's input thread, each poll: what the game gets from the pad. fix-menu-while-down-0144: `menu` (a game menu
// is up, CoopPauseTab::GameMenuUp): downed or spectating, the read goes to the game whole (DownOrWatchPad) and the rules
// take no A / B / stick from it (MenuPress). fix-revive-b-in-menu-0153: up beside a downed teammate, B under it is the
// menu's too, no revive (UpPad, MenuPress). fix-down-menu-held-press-0152: downed or spectating, an A or B held from
// before the menu or page came up reaches it only once let go and pressed again (UpPad::StepDown).
// owner-trial-pick-while-downed-0152: `page` (a run's pick or result card is open): downed or spectating as a game menu;
// up, a B pressed under it is the page's, no revive (PagePress).
Pad OnPad(const Pad& in, bool menu = false, bool page = false);

// --- The screen ---

struct View {
    enum class Kind : std::uint8_t {
        downed,    // we are down: the bleed-out clock, the ring while revived
        reviving,  // we stand beside a downed teammate: hold A, the ring
        spectating,  // not revived in time: we watch `name` (A: the next one)
    };
    Kind kind = Kind::downed;
    std::string name;          // downed: who revives us ("" nobody); reviving, spectating: whom
    std::uint64_t left_us = 0; // the bleed-out time left (theirs, when reviving)
    float progress = 0.0f;     // 0 to 1; the ring
    bool holding = false;      // reviving: A is held
    bool elsewhere = false;    // spectating: the one watched is where our camera cannot follow (another scene or room)
    bool can_give_up = false;  // downed (row 330): a teammate is up and nobody revives us: holding A gives up
    float give_up = 0.0f;      // downed: how far that hold is, 0 to 1
    Why why = Why::none;       // spectating: said for its first seconds in place of `name` (CoopDbnoDraw::BannerHold)
    Back back = Back::quiet;   // spectating: what brings us back up
};

// What to draw now; nothing when there is nothing. Any thread.
std::optional<View> Shown();

// Any thread: `number`'s DBNO state now (ours from the last frame, the others' from their DBNO_STATE); up when not
// known or DBNO is off. Row 160: a downed, spectating or out owner cannot play a room event (CoopEventResult).
State StateOfPlayer(std::uint8_t number);
// Any thread: our own DBNO state from the last frame (StateOfPlayer of our number); up with no session (solo), before
// the first frame, or with DBNO off. design-fix-496 F1 (row 497): the forms read "downed" here (no session there).
State OurState();
// Any thread: the same with no session too: our Link's own state in a run solo or with split-screen seats (no player
// number there, so OurState says up).
State OurLinkState();

// --- Spectating ---

// The objects walk (coop_objects.cpp), each walk: whether an enemy of our
// game (CoopDifficulty::IsEnemy, alive) is within kThreatReachM of our Link.
// Told to the others as DBNO_THREAT while we are up.
void NoteEnemiesNear(bool any);

// The hook's frame (coop_hook.cpp), while our Link is in the game: whether one
// of our bottles holds a fairy (coop::host::bottled_fairy, read with the
// game's own flag getters). A lethal hit then goes to the game's own death,
// whose fairy revives us, instead of downing us (tracker row 162).
void NoteBottledFairy(bool held);

// While we spectate a player in our scene: how far the camera moves from our
// Link to them (their puppet's feet less our Link's, metres). The game's own
// camera is shifted by it (hos_coop_view), so it follows them as it follows
// Link. Nothing otherwise. Any thread.
std::optional<Vec3> SpectateOffset();
// The same with both places (feet, metres, one frame's reading): the view hook places the view against the watched
// player's own ground (coop_spectate_view.h). Any thread.
struct SpectateFeet {
    Vec3 ours{};
    Vec3 watched{};
};
std::optional<SpectateFeet> SpectatePlaces();

// --- Split-screen seats in a run (coop_dbno_seats_game.cpp; design-trial-seats-0145 S1) ---

// What the seats' frame is given (Frame, the calc thread).
struct SeatsFrameIn {
    std::uint64_t now_us = 0;
    bool run = false;                    // RunRulesHere: no run, no Seat
    bool connected = false;              // in a session: a seat goes by its session number
    std::uint8_t self = 0;               // player 1's session number
    Rules rules;                         // the run's rules for a team (RunRules(.., true))
    bool guard_live = false;
    std::optional<std::string> scene;
    std::optional<Vec3> first;           // player 1's feet; nothing: no Link read
    State first_state = State::up;       // player 1's state (its Machine's, last frame)
    std::optional<std::int32_t> max_life;
    std::span<const Teammate> remotes;   // the session's players
    Input::Run run_now;                  // the frame's one wave start / revive-all
    bool world_held = false;             // Input::world_held
    bool adult = false;                  // player 1's Link is Player_Adult (the seats are made at its age)
    std::span<const Fallen> remote_fallen;   // design S3 (3): the session's downed players a seat may revive
    bool tell_again = false;             // design S3: a newcomer: each Seat tells its state again
};
// design S2: one seat as player 1's screen names it and shows its down (the reviving ring).
struct SeatShown {
    std::uint8_t number = 0;     // its RosterNumber
    std::string name;            // "Player <n>" unless the menu named it
    State state = State::up;
    std::uint8_t reviver = 0;    // its Machine's reviver now (0: none)
    float progress = 0.0f;       // ... and the hold's share, 0 to 1
    std::uint64_t left_us = 0;   // its bleed clock
};
struct SeatsOut {
    std::vector<Teammate> team;       // the seats as player 1's teammates; empty with no run or no seat
    std::vector<SeatShown> seats;
    // design S2 (2): a seat's hold on player 1 (its RosterNumber, holding): player 1's Machine::Hold, no message.
    std::vector<std::pair<std::uint8_t, bool>> first_holds;
    // design S3 (3): each seat's own DBNO_STATE and its hold on another PC's player (seat 1 to 3, the message), to go
    // out in the seat's envelope (CoopLocalNet::Wrap) while in a session; dropped otherwise.
    std::vector<std::pair<int, proto::Message>> wire;
};
// Steps each seat in play in a run (its own Seat; dropped once it leaves play or the run is over); with no run or no
// seat, nothing (then nothing else changes).
SeatsOut SeatsFrame(const SeatsFrameIn& in);
// design S2 (2): a hold by player 1 (`from`: its RosterNumber) on seat `number` of this PC: that Seat's
// Machine::Hold (the calc thread). False: no seat of ours goes by that number (a remote player's: the wire).
bool HoldSeat(std::uint8_t number, std::uint8_t from, bool holding, std::uint64_t now_us);
// The Life step hook (any game thread): whether `component` is our Link's or a seat's in a run (the hook asks LifeStep
// only then). With no Seat: one compare, our Link's.
bool GuardedComponent(std::uint64_t component);
// LifeStep for a component that is not our Link's: the seat's own guard (any other: the game's sum).
std::int32_t SeatLifeStep(std::uint64_t component, std::int32_t life, std::int32_t sum);
// Any thread: where the seats in a run that are up stand (feet), as their last frame read them. None: no run, no seat.
std::vector<Vec3> SeatsUp();
// The action verb wrap (any game thread): the seat (1 to 3) whose Link's BSA is `bsa`; 0 for any other.
int SeatOfBsa(std::uint64_t bsa);
// The action verb wrap: seat `seat`'s Player asked PreDie (a life the guard did not hold: a script, the guard off).
// Logged once a fall; never answered: a seat is not a copy, its death is the game's.
void NoteSeatPreDie(int seat);

}  // namespace CoopDbno
