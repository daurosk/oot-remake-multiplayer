// SPDX-License-Identifier: GPL-3.0-or-later
//
// Down but not out (docs/play-online.md "Down but not out", docs/protocol.md
// "Down but not out"): the rules, with no emulator or Hookshot code in them
// (coop_dbno_game.cpp is the hook's side). Co-op only, on unless the host
// turns it off; the server's DBNO_MODE is the session's value.
//
// - A hit that would take our Link's last life leaves a quarter heart and
//   downs him instead (LifeGuard, asked by the game's own Life step): he
//   crawls slowly, uses nothing, takes no more damage, and bleeds out.
// - A teammate standing beside him holds A (Reviver sends DBNO_REVIVE); the
//   downed player's own game counts the hold (Machine) and tells everyone
//   (DBNO_STATE), so both see the same ring. A full hold: up again with the
//   rules' hearts.
// - Bled out: spectating. The camera watches a player still up (A: the next
//   one); once no enemy is near the players still up (beaten, or left behind),
//   back up beside the one watched, with the game's continue hearts.
// - Nobody left standing (everyone down, spectating or out): out, in every
//   game at once. The game's own death and Game Over run, as without co-op (a
//   fairy in a bottle still saves Link there); Try Again follows the host's
//   save (patch 0024, docs/flags.md).
#pragma once

#include <array>
#include <atomic>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "coop/protocol/messages/player.hpp"
#include "coop/protocol/messages/modes.hpp"

namespace CoopDbno {

namespace proto = coop::protocol;
using Vec3 = proto::Vec3;
using State = proto::DbnoState;

// The highest player number the rules count: past every session number come this PC's split-screen seats' own
// (CoopLocalGame::LocalNumber, kMaxPlayers + 1 to + 3) until the session gives them one (design-trial-seats-0145 S1).
inline constexpr std::uint8_t kMostNumber = static_cast<std::uint8_t>(proto::kMaxPlayers + 3);

// --- The session's rules (DBNO_MODE) ---

// A game starts every connection with the mode off, until its server says
// otherwise: with a server that knows nothing of it, death is the game's own.
struct Rules {
    bool on = false;
    std::uint8_t set_by = 0;          // 0: the server's start; else the host
    std::uint8_t bleed_s = 45;        // bleed-out time
    std::uint8_t revive_tenths = 50;  // how long a revive is held (5 s, row 174)
    std::uint8_t revive_life = 12;    // quarter hearts a revived player gets
    // design-dbno-boss-revive-grow-0142: percent longer per earlier down in this boss fight (0 off).
    std::uint8_t boss_grow = proto::kDbnoBossGrowDefault;

    std::uint64_t BleedUs() const { return std::uint64_t{bleed_s} * 1'000'000; }
    std::uint64_t ReviveUs() const { return std::uint64_t{revive_tenths} * 100'000; }
    // The hold a downed player counts after `earlier` downs in this boss fight (0: not in one, or the first):
    // revive_tenths x (100 + boss_grow x earlier) / 100, rounded to whole tenths, at most 3 x revive_tenths and
    // kDbnoMaxReviveTenths, never below kDbnoMinReviveTenths. DBNO_STATE's hold_tenths.
    std::uint8_t HoldTenths(std::uint8_t earlier) const;
    bool operator==(const Rules&) const = default;
};

Rules RulesOf(const proto::DbnoMode& mode);
// What the host asks the server for (`set_by` 0), each value brought within
// the protocol's limits, so the Host settings page may hand over anything.
proto::DbnoMode Ask(bool on, int bleed_s, int revive_tenths, int revive_life, int boss_grow);

// The Host settings page's side (coop_dbno_game.cpp; any thread): the rules
// as the session has them now, and a change the host asks for. Change answers
// false when we are not connected or do not host; the server's DBNO_MODE
// that follows is what Current then shows.
Rules Current();
bool Change(const proto::DbnoMode& want);

// --- /dbno in the chat ---

struct Command {
    enum class Kind : std::uint8_t { show, change, bad };
    Kind kind = Kind::show;
    // change: what was typed; the rest stays as the session has it.
    std::optional<bool> on;
    std::optional<int> bleed_s;
    std::optional<int> revive_tenths;
    std::optional<int> revive_life;
    std::optional<bool> boss;  // "/dbno boss on|off": the boss-fight growth (kDbnoBossGrowDefault or 0)
};

// Nothing for text that is chat. "/dbno" shows the rules; "/dbno on", "/dbno
// off", "/dbno time 60" (seconds to bleed out), "/dbno hold 3" (seconds a
// revive is held, halves allowed: 2.5), "/dbno hearts 3" (halves allowed) and
// "/dbno boss on|off" (revives take longer in boss fights) ask the server to
// change them, which it does only for the host.
std::optional<Command> Parse(std::string_view text);
// The rules with a command's change applied, as the host's ask.
proto::DbnoMode Applied(const Rules& now, const Command& change);

// --- The life guard ---

// Life a downed Link keeps: a quarter heart, so the game never sees him dead.
inline constexpr std::int32_t kDownedLife = 1;

enum class Guard : std::uint8_t {
    off,         // the game's own rules (mode off, nobody to revive us, a bottled fairy, or out)
    last_stand,  // up: a hit that would take the last life leaves kDownedLife
    shielded,    // downed, or just revived: nothing is taken
};

struct Taken {
    std::int32_t sum = 0;  // what the Life step takes off this frame
    bool lethal = false;   // last_stand only: the hit was held back from killing
};

// What a Life step that was about to take `sum` off `life` takes instead. A
// negative sum is healing, which the guard never holds back from a Link who
// is up.
constexpr Taken Guarded(Guard guard, std::int32_t life, std::int32_t sum) {
    switch (guard) {
    case Guard::off:
        break;
    case Guard::last_stand:
        if (sum > 0 && life > 0 && sum >= life) {
            return Taken{life - kDownedLife, true};
        }
        break;
    case Guard::shielded:
        return Taken{0, false};
    }
    return Taken{sum, false};
}

// A Life step that takes `sum` off `life` when the rules want the life
// lowered to `to` (-1: they do not): it takes at least down to `to`, so the
// game's own step does it (its death at 0). Never less than the game's own.
constexpr std::int32_t Lowered(std::int32_t life, std::int32_t sum, std::int32_t to) {
    return to >= 0 && life - sum > to ? life - to : sum;
}

// How long a lowering waits for the game's Life step before it is written
// directly (the step skips some frames: no life value), as CoopActorEvents'
// fallback does.
inline constexpr std::uint64_t kTakeWaitUs = 250'000;

// A lowering of our Link's life for the Life step (Lowered's `to`). The frame
// asks (Ask, each frame it wants it); the Life step takes it (Take, any game
// thread). An ask the step has not taken within kTakeWaitUs comes back from
// Ask as the life to write directly instead.
class Lowering {
public:
    std::optional<std::int32_t> Ask(std::int32_t to, std::uint64_t now_us) noexcept {
        if (to_.exchange(to, std::memory_order_acq_rel) < 0 || since_us_ == 0) {
            since_us_ = now_us == 0 ? 1 : now_us;  // a new ask: the step had taken the last
            return std::nullopt;
        }
        if (now_us < since_us_ + kTakeWaitUs) {
            return std::nullopt;
        }
        to_.store(-1, std::memory_order_release);
        since_us_ = 0;
        return to;
    }
    // The frame's ask is over (nothing to lower now).
    void Drop() noexcept {
        to_.store(-1, std::memory_order_release);
        since_us_ = 0;
    }
    std::int32_t Take() noexcept { return to_.exchange(-1, std::memory_order_acq_rel); }
    bool Pending() const noexcept { return to_.load(std::memory_order_acquire) >= 0; }

private:
    std::atomic<std::int32_t> to_{-1};
    std::uint64_t since_us_ = 0;  // the frame's own
};

// The guard as the game's threads see it. The frame sets it (Set); the Life
// step of our own Link asks it (Step, any game thread) and its lethal hits
// are counted for the next frame (TakeLethal).
class LifeGuard {
public:
    void Set(Guard guard) noexcept { guard_.store(guard, std::memory_order_release); }
    Guard Get() const noexcept { return guard_.load(std::memory_order_acquire); }
    // Our Link's Life step: the sum to take. A lethal hit turns the guard to
    // shielded at once, so a second hit in the same frame takes nothing.
    std::int32_t Step(std::int32_t life, std::int32_t sum) noexcept;
    // Whether a lethal hit was held back since the last call.
    bool TakeLethal() noexcept { return lethal_.exchange(false, std::memory_order_acq_rel); }
    // That a Life step asks the guard at all in this build (the native Life
    // step hook): without it nothing can hold a lethal hit back, and the
    // rules stay out of the way.
    void SetLive(bool live) noexcept { live_.store(live, std::memory_order_release); }
    bool Live() const noexcept { return live_.load(std::memory_order_acquire); }

private:
    std::atomic<Guard> guard_{Guard::off};
    std::atomic<bool> lethal_{false};
    std::atomic<bool> live_{false};
};

// A life our own code writes to our Link past the game's Life step (PvP's
// write when the game's own hit did not come in time): what the guard lets
// it lower `life` to when `to` is asked, as the Life step would (a lethal
// one leaves kDownedLife and downs him; downed or just revived, nothing).
// Player report 34: PvP wrote 0 over a Link the game's hit had just downed.
inline std::int32_t GuardedWrite(LifeGuard& guard, std::int32_t life, std::int32_t to) {
    return to >= life ? to : life - guard.Step(life, life - to);
}

// --- The downed player's side ---

inline constexpr float kReviveReachM = 2.5f;  // level distance, feet to feet
inline constexpr float kReviveHighM = 2.0f;   // height apart at most
// The downed game sees the reviver through its puppet, a little late: it
// takes a hold from this much further than the reviver's own game asks.
inline constexpr float kReviveSlack = 1.3f;
// Row 389: whoever revives us now stays ours this much further, as the
// reviver's own game keeps its target a little past the reach (Reviver::Frame):
// both games judge the reach from the other one's late position, so at the
// edge the downed game dropped the reviver for a frame now and then while the
// reviver held on; each drop emptied the ring and the line flashed between
// "Saria is reviving you" and "You are down". The reviver's game lets go
// itself (a DBNO_REVIVE not holding) once it is out of its own reach.
inline constexpr float kReviveKeepSlack = 1.6f;
inline constexpr std::uint64_t kHoldSendUs = 200'000;   // a held revive is sent this often
inline constexpr std::uint64_t kHoldLiveUs = 700'000;   // and counts this long after its last message
inline constexpr std::uint64_t kWipeGraceUs = 3'000'000;  // nobody up this long: out
inline constexpr std::uint64_t kMercyUs = 2'000'000;    // shielded this long after a revive
inline constexpr std::uint64_t kMaxStepUs = 250'000;    // a frame counts as at most this (a hitch, a load)
inline constexpr std::uint64_t kOutAgainUs = 500'000;   // out and still alive: the life is written again
// Downed with no Link this long (not a load: back on the title screen): up
// again without a word, as the save that is loaded next decides the life.
inline constexpr std::uint64_t kGoneUs = 20'000'000;
inline constexpr std::uint64_t kStateSendUs = 500'000;  // DBNO_STATE while downed, with nobody reviving
inline constexpr std::uint64_t kStateSendRevivingUs = 100'000;  // and while the ring fills
// Spectating: back up once no enemy has been near the players watched for
// kQuietUs, and never before kSpectateMinUs (the camera shows where they are).
inline constexpr std::uint64_t kQuietUs = 3'000'000;
inline constexpr std::uint64_t kSpectateMinUs = 3'000'000;
// Life a spectating player comes back with: 3 hearts, as the game's own
// continue after a Game Over (capped at the player's hearts).
inline constexpr std::int32_t kRespawnLife = 12;
// Our own Link at no life while up: the game's death may still be saved (a
// fairy in a bottle reads 0 while it revives him). Out only once the Link is
// gone (the Game Over screen, a reload) or the life stays 0 this long: a
// fallback only (the Game Over screen is the game's own sign); the bottle
// fairy's revive is to be measured in the research run (must be shorter).
// Row 350: a frame with no life to read (an event such as the bottle fairy's
// revive, a load, a teleport that makes the Link again) is never a death: the
// Link is out only on the game's Game Over (Input::game_over), on a life read
// at 0 kDyingUs after the first, or once no life has been read for
// kGoneDeadUs after the life read 0 (every game: a Game Over that is never
// saved, or saved only on a button press, still ends in out).
inline constexpr std::uint64_t kDyingUs = 8'000'000;
// Row 350 fallback: the bottle fairy's whole revive, life 0 to full hearts,
// took 6.03 s (reports/down-crawl-b.md, fairy-revive-3: life 0 at
// 15:30:20.323, 16 of 16 at 15:30:26.348); its no-life gap is inside that.
// About twice that, so the fairy never ends in out.
inline constexpr std::uint64_t kGoneDeadUs = 12'000'000;
// The respawn's move (the /teleport trip, then the entrance) that has not
// answered in this long counts as failed.
inline constexpr std::uint64_t kRespawnWaitUs = 20'000'000;
// Rows 318 + 334: a teammate who stops being nearby (Teammate::here) still
// counts this long, and while their scene loads (a door, a loading zone), so
// a door's load does not flap between nearby and not.
inline constexpr std::uint64_t kNearbyGraceUs = 1'000'000;
// Row 330: a downed player who holds A this long gives up (row 317 c): the
// co-op death at once (as a bleed-out: watch the one nearby, back beside them
// once no enemy is near), never the game's Game Over and its Try Again at the
// last save while a teammate stands. A fresh press: A held as he went down
// (an attack) does not count until it is let go.
inline constexpr std::uint64_t kGiveUpUs = 2'000'000;

// How the respawn's move went (coop_teleport_game.h Beside / ToEntrance).
enum class Moved : std::uint8_t { none, done, failed };

// What a player's last DBNO_THREAT said (unknown: none heard lately, which
// never holds a spectating player back: a build without it, a lost message).
enum class Threat : std::uint8_t { unknown, clear, enemy };

// Another player as presence and their DBNO_STATE show them.
struct Teammate {
    std::uint8_t number = 0;
    State state = State::up;
    bool in_game = false;             // has a Link now (not on the title, not loading)
    bool loading = false;             // a scene load (a door, a loading zone, a teleport, a Try Again)
    std::uint8_t status = 0;          // their PLAYER_STATUS flags (proto::status)
    std::optional<std::string> scene;
    std::optional<Vec3> position;     // at the feet, as our game shows them
    Threat threat = Threat::unknown;  // their DBNO_THREAT
    // The game can show them from where we are (the spectating camera's
    // rule, coop_dbno_game.cpp ShownHere): in the game, our scene and, in a
    // dungeon, a room CoopTeleport::CheckMove says ok. Rows 318 + 334: only
    // a nearby teammate (up, here, or here within kNearbyGraceUs) keeps a
    // downed or spectating player waiting.
    bool here = false;
    // Heroes vs Villains (issue 423): they are a Villain. A Villain never counts as up (Standing): a spirit or a
    // possessed enemy revives nobody, keeps nobody waiting, is never watched, never come up beside, and does not
    // stop the wipe (docs/heroes-villains.md "Down but not out with Villains"). Off: every teammate is a Hero.
    bool villain = false;
    // audit-trial-run-0144 F8: a Trial of Courage run is on and they are not in its arena (their trial_me phase is not
    // in_arena: still on the way, refused at the start, an older game). Like a Villain they never count as up: they
    // neither keep a fallen player in the arena waiting (nobody in the arena standing is the run's all down) nor are
    // watched or come up beside (a spectator is never moved out of the arena). Set only while a run is on.
    bool out_of_run = false;
};

// Whether t counts as a teammate up for down but not out: a valid player, up, and not a Villain (issue 423). Every
// count of "up" in the Machine (someone up, nearby, watch, beside, quiet, reviver) goes through this.
bool Standing(const Teammate& t);

// Whether `them` at `at` is near enough to `self` to revive, `slack` times
// the reach.
bool InReach(const Vec3& self, const Vec3& at, float slack = 1.0f);

// Whether the rules left nothing on our Link: up, no shield (kMercyUs after a revive) and no hearts on their way.
// A session's end is stepped solo until then (coop_hook.cpp AfterSession).
constexpr bool Settled(State state, Guard guard, bool life_pending) {
    return state == State::up && guard == Guard::off && !life_pending;
}

// The rules for our Link once the session is over: a disconnect puts ours back to the defaults at once, but he gets up
// with the revive hearts the host had set (`last`: the last rules heard).
constexpr Rules EndRules(Rules now, const Rules& last, bool session_over) {
    if (session_over) now.revive_life = last.revive_life;
    return now;
}

struct Input {
    std::uint64_t now_us = 0;
    Rules rules;
    bool connected = false;               // and this connection has heard its DBNO_MODE
    // The session is over (left, kicked, refused, the host gone), not a drop the client mends by itself: nobody can
    // help us up any more, so a downed or spectating Link gets up (a Trial of Courage run keeps its own rules).
    bool session_over = false;
    // On the title screen (CoopSave::OnTitle), read once the session is over: the next Link may be another save's, so
    // ours gets up with no hearts given.
    bool on_title = false;
    bool guard_live = false;              // LifeGuard::Live
    bool lethal = false;                  // LifeGuard::TakeLethal
    std::optional<std::int32_t> life;     // our Link's life, quarter hearts; nothing: no Link to read
    std::optional<std::int32_t> max_life;
    std::optional<std::string> scene;
    Vec3 position{};
    std::span<const Teammate> team;
    bool next = false;                    // spectating: the switch button went down this frame
    Moved moved = Moved::none;            // spectating: how the respawn's move asked earlier went
    bool enemy_near_us = false;           // an enemy of our game within kThreatReachM of our own Link
    // A fairy in one of our bottles (tracker row 162): the game's own death at no
    // life lets it revive us, as in the solo game, so a lethal hit is not held
    // back (the guard is off while we hold one) and we are not downed.
    bool bottled_fairy = false;
    // Row 330: downed, A held this frame (our own pad, before DownedPad takes it).
    bool give_up = false;
    // Row 350: the game's Game Over saved its last state this frame (CoopSave::GameOverSaves went up): the
    // game's own sign that our Link's death was real (out at once). Without it (the emulator, a Game Over
    // left on its screen) no life read for kGoneDeadUs after a death stands in.
    bool game_over = false;
    // Heroes vs Villains: we are a Villain. A Villain is never down: Infection turned us while down.
    bool villain = false;
    // design-dbno-boss-revive-grow-0142: our boss fight runs (CoopBoss::Fighting: its intro, fight or outro).
    bool boss_fight = false;
    // design-boss-owner-model-0144 P5 (rule 7): boss_fight with the boss_down_spectate key on (coop_dbno_game.cpp
    // BossDownSpectate, LICHII_COOP_BOSS_DOWN_SPECTATE, on unless 0/off). A spectating player stays one until the
    // fight is over (the boss's death and its outro, or its defeat heard from another game): never back up by the
    // quiet rule mid-fight. Nobody up is the wipe and the real Game Over for all, as ever. Off: the quiet rule.
    bool boss_spectate = false;
    // design-rogue-core 4.4 (P1c): a Trial of Courage run is on. Its rules are the run's (RunRules), also solo with
    // no session: a lethal hit downs us whoever is near (no entrance trip in the arena), the bleed-out ends in
    // spectating, and nobody standing is the run's end (Output::all_down) instead of the game's death and Game Over.
    struct Run {
        bool on = false;
        bool wave_start = false;   // a wave began this frame: a spectating player comes back beside one standing
        bool revive_all = false;   // the result: every Link up again, so the trip home can run
        bool operator==(const Run&) const = default;
    } run;
    // fix-trial-bleed-out-in-pick-0153: the whole party's world is held (a Trial of Courage pick: every game of the
    // run holds its world until each player has picked, CoopRogue::PartyHeld), so no Link can move to help. No down
    // clock takes time meanwhile. Never set for a hold of one game only (a menu, an event, a load): the others move on.
    bool world_held = false;
};

// The rules in a run (design-rogue-core 4.4): on; bleed-out and revive hold the session's (the host's DBNO values);
// solo (not connected): no bleed-out (one life; design-rogue-core P2: a bottled fairy revives by the game's own rule,
// Input::bottled_fairy keeps the guard off as outside a run).
Rules RunRules(const Rules& session, bool connected);

// rca-trial-bystander-0144 fix 5.2: the run's rules (Input::run) only for a game that plays its run file. One outside
// the run while it is on (a refused or cancelled guest, a joiner before its trip, a failed trip, the Trial switch off)
// keeps the story's: no spectating, wave-start raise, revive-all or move beside of the run.
inline bool RunRulesHere(bool run_on, bool run_file_in) { return run_on && run_file_in; }

// Our downs in a boss fight are forgotten once no fight has run for this long (a scene left, the fight over).
inline constexpr std::uint64_t kBossDownsKeepUs = 10'000'000;

enum class Event : std::uint8_t {
    went_down,
    revived,     // by `Output::by`
    bled_out,
    wiped,       // nobody was left standing
    died,        // the game took the life anyway (a pit, a script)
    got_up,      // the host turned the mode off
    back,        // alive again after out (a fairy, a continue)
    respawned,   // spectating over: up again beside `Output::watching` (0: at the entrance)
    // Rows 318 + 334: a lethal hit or a bleed-out with no teammate nearby: no
    // downed wait, no spectating; straight to the entrance, then respawned.
    alone,
    // Row 330: we held A to give up while downed: spectating at once, as a
    // bleed-out (Output::by: whom we watch); with nobody up, the wipe.
    gave_up,
    // design-boss-owner-model-0144 P5: spectating in a boss fight (Input::boss_spectate): we watch until the boss
    // falls (once per spectating spell, when the hold first applies).
    boss_watch,
};

// Why we watch, and what brings us back up: the held banner line says both once (coop_dbno_draw.h).
enum class Why : std::uint8_t { none, gave_up, bled_out, boss };   // boss: the fight began to hold us after that
enum class Back : std::uint8_t { quiet, boss, wave };   // no enemy near; the boss falls; the run's next wave

struct Output {
    State state = State::up;
    Guard guard = Guard::off;
    std::optional<std::int32_t> write_life;      // set our Link's life to this now
    std::optional<proto::DbnoStatus> send;       // to everyone (player field 0)
    std::vector<Event> events;
    std::uint8_t by = 0;                         // revived: who did it; bled out, respawned: whom we watch
    // For the screen, while downed.
    std::uint64_t left_us = 0;
    std::uint8_t reviver = 0;
    float progress = 0.0f;                       // 0 to 1
    // Spectating: whom the camera watches (0 nobody). Bled out and respawned
    // name that player in `by`.
    std::uint8_t watching = 0;
    Why why = Why::none;
    Back back = Back::quiet;
    // Spectating, ready to come back: move our Link beside this player first
    // (the /teleport trip); or, that failed, to the entrance (the game's own
    // scene start). The respawn follows once Input::moved says done.
    std::uint8_t move_beside = 0;
    bool move_entrance = false;
    // Row 330, downed: a teammate is up, so holding A gives up; how far the
    // hold is (0 to 1).
    bool can_give_up = false;
    float give_up = 0.0f;
    // design-rogue-core 4.4: in a run, nobody standing (all down or spectating, kWipeGraceUs): the run is over
    // (Run::AllDown). We stay shielded where we lie; the run's result brings us up (Input::run.revive_all).
    bool all_down = false;
};

class Machine {
public:
    Output Frame(const Input& in);
    // A DBNO_REVIVE that reached us.
    void Hold(std::uint8_t from, bool holding, std::uint64_t now_us);
    // Row 317: our downed Link is carried by another player: every hold is let go (no getting up in someone's
    // hands); a reviver holds again once we are down on the ground.
    void DropHolds() { hold_us_.fill(0); }
    // Someone joined, or we are connected again: our state is told once more
    // (only a state other than up is news to them).
    void TellAgain() { tell_again_ = true; }
    State Now() const { return state_; }
    // Row 404: the revive's share as last told the others (DBNO_STATE: at once when the reviver changes, then at most
    // every kStateSendRevivingUs), the value the reviver's own line shows. The downed player's line shows this one,
    // not Output::progress: that changes every frame, and a banner text set every frame blinked for the player being
    // revived while the reviver's line, set ten times a second, stayed steady. Empty while nothing is told (offline).
    std::optional<float> ToldProgress() const {
        if (!sent_) return std::nullopt;
        return sent_->state == State::downed ? static_cast<float>(sent_->progress) / 255.0f : 0.0f;
    }

private:
    std::uint8_t PickReviver(const Input& in) const;
    std::uint8_t PickWatch(const Input& in) const;
    // Row 330: any teammate up and in the game to be moved beside (the
    // nearest in our scene, else the lowest number); 0 none.
    std::uint8_t PickBeside(const Input& in) const;
    // Rows 318 + 334: who is nearby now (Teammate::here, kNearbyGraceUs).
    void Notice(const Input& in);
    bool Nearby(const Teammate& t, std::uint64_t now_us) const;
    bool AnyNearby(const Input& in) const;
    // Nobody nearby: our Link to the entrance at once, then up (row 318).
    void ToEntranceAlone(Output& out, std::uint64_t now_us);
    bool Quiet(const Input& in) const;
    proto::DbnoStatus Status() const;
    void Enter(State state, std::uint64_t now_us);
    // Downed: the hold we count (Rules::HoldTenths of the downs before this one in the boss fight).
    std::uint64_t HoldUs(const Rules& rules) const { return std::uint64_t{rules.HoldTenths(earlier_downs_)} * 100'000; }

    State state_ = State::up;
    std::uint64_t last_us_ = 0;
    std::uint64_t left_us_ = 0;       // downed: bleed-out time left
    std::uint64_t held_us_ = 0;       // downed: how long the revive has been held
    std::uint8_t reviver_ = 0;
    std::uint64_t alone_us_ = 0;      // downed: how long nobody has been up
    std::uint64_t gone_since_us_ = 0; // since when there has been no Link to read; 0: there is one
    std::uint64_t mercy_until_us_ = 0;
    std::uint64_t out_written_us_ = 0;
    bool out_seen_dead_ = false;
    std::uint8_t watch_ = 0;          // spectating: whom we watch
    std::uint64_t spectate_since_us_ = 0;
    std::uint64_t quiet_us_ = 0;      // spectating: how long no enemy has been near them
    // Spectating: the respawn's move under way (beside, then entrance) and since when.
    enum class Move : std::uint8_t { none, beside, entrance } move_ = Move::none;
    std::uint8_t move_to_ = 0;
    std::uint64_t move_since_us_ = 0;
    std::uint64_t dying_since_us_ = 0;  // up at no life: since when; 0 not
    std::uint64_t alone_retry_us_ = 0;  // spectating alone: the entrance not before this
    std::uint64_t give_up_us_ = 0;      // downed: how long A has been held to give up
    bool give_up_armed_ = false;        // downed: A was let go since we went down
    // Row 330: out by the game's own death while a teammate stood (not the
    // wipe): its Game Over's Try Again loads the last save, maybe far away;
    // once back, our Link is moved beside a teammate.
    bool out_alone_ = false;
    std::array<std::uint64_t, kMostNumber + 1> near_us_{};  // last time each was nearby; 0 never
    std::array<std::uint64_t, kMostNumber + 1> hold_us_{};  // last hold per player; 0 none
    std::optional<proto::DbnoStatus> sent_;
    std::uint64_t sent_us_ = 0;
    bool tell_again_ = false;
    // design-dbno-boss-revive-grow-0142: our downs in this boss fight, the count frozen at this down (the downs
    // before it), and the last frame a boss fight ran (0 none since the count started).
    std::uint8_t boss_downs_ = 0;
    std::uint8_t earlier_downs_ = 0;
    std::uint64_t boss_fight_us_ = 0;
    // design-boss-owner-model-0144 P5: Event::boss_watch told in this spectating spell.
    bool boss_told_ = false;
    Why why_ = Why::none;   // spectating: what began this spell
};

// --- The other players' states (DBNO_STATE), for the screen and the reviver ---

class Roster {
public:
    void Set(const proto::DbnoStatus& status, std::uint64_t now_us);
    void Left(std::uint8_t number);
    void Clear();
    State StateOf(std::uint8_t number) const;
    struct Entry {
        proto::DbnoStatus status;
        std::uint64_t at_us = 0;
    };
    // A downed player's entry; nothing for anyone else.
    std::optional<Entry> Downed(std::uint8_t number) const;
    // Bleed-out time left now: what they said, less the time since (it stands
    // still while someone revives them).
    static std::uint64_t LeftUs(const Entry& entry, std::uint64_t now_us);
    // The party's world held this frame (Input::world_held): no time since what they said. Each held frame, so our
    // view goes on from there after it (they send nothing while their clock stands still).
    void Held(std::uint64_t now_us);
    // design-dbno-boss-revive-grow-0142: the hold the downed game counts (its DBNO_STATE hold_tenths), the pace of
    // our ring; before it has told one (no entry, or 0): the rules' hold.
    static std::uint64_t HoldUs(const std::optional<Entry>& entry, const Rules& rules);

private:
    std::array<std::optional<Entry>, kMostNumber + 1> entries_{};
};

// --- Enemies near our Link (DBNO_THREAT), told while we are up ---

inline constexpr float kThreatReachM = 15.0f;            // an enemy this near (level) counts
inline constexpr std::uint64_t kThreatSendUs = 2'000'000;  // told again this often
// A DBNO_THREAT older than this is unknown (it is sent every kThreatSendUs).
inline constexpr std::uint64_t kThreatStaleUs = 3 * kThreatSendUs;

// Whether any of `foes` stands within kThreatReachM of `self` (level
// distance; at most kReviveHighM * 4 apart in height, so an enemy on another
// floor of a dungeon does not count).
bool AnyNear(const Vec3& self, std::span<const Vec3> foes);

class ThreatTeller {
public:
    // Each frame. `able`: connected, the mode on, we are up and have a Link;
    // else nothing is sent (and the next able frame tells at once).
    std::optional<proto::DbnoThreat> Frame(std::uint64_t now_us, bool able, bool enemy_near);

private:
    std::optional<bool> sent_;
    std::uint64_t sent_us_ = 0;
};

// --- The reviver's side ---

struct Fallen {
    std::uint8_t number = 0;
    std::optional<std::string> scene;
    Vec3 position{};
};

class Reviver {
public:
    struct Out {
        std::optional<proto::DbnoRevive> send;  // player field 0
        std::uint8_t target = 0;                // the downed player in reach; 0 none
        bool holding = false;
    };
    // Each frame. `able`: we are up, have a Link, no event has control and
    // the mode is on. `button`: the revive button is held.
    Out Frame(std::uint64_t now_us, bool able, bool button, const Vec3& self,
              const std::optional<std::string>& scene, std::span<const Fallen> fallen);
    // Whether the revive button is ours and not the game's now (a downed
    // player is in reach): Link must not roll away from them.
    bool TakesButton() const { return target_ != 0; }
    void Reset();

private:
    std::uint8_t target_ = 0;
    bool holding_ = false;
    std::uint64_t sent_us_ = 0;
};

// design-interactions-smooth P4: the ring on the reviver's screen. The downed game counts the hold and tells it in
// DBNO_STATE (kStateSendRevivingUs), so a ring drawn from those alone started ~RTT + 100 ms after the press. While we
// hold, the ring counts here from the first held frame (the frame of our first DBNO_REVIVE) at the downed game's pace
// (Rules::ReviveUs); each new DBNO_STATE pulls it: a larger downed value is taken, a smaller one by more than
// kRingLeadMax is eased to in kRingEaseUs (a revive the downed game does not count, e.g. it took another reviver: its
// value for us is 0); the local count never runs past the downed value by more than kRingLeadMax (5 s hold: 0.75 s,
// well over RTT + the 0.1 s state period). Not holding: the downed value only.
inline constexpr float kRingLeadMax = 0.15f;
inline constexpr std::uint64_t kRingEaseUs = 200'000;

class ReviveRing {
public:
    // Each frame on the reviver. `target`/`holding`: Reviver::Out. `told`: the downed game's share for us (its
    // DBNO_STATE progress when it names us the reviver, else 0); `told_at_us`: when that DBNO_STATE came
    // (Roster::Entry::at_us; 0 none). Returns the ring, 0 to 1.
    float Frame(std::uint64_t now_us, std::uint8_t target, bool holding, std::uint64_t revive_us, float told,
                std::uint64_t told_at_us);
    void Reset();

private:
    std::uint8_t target_ = 0;
    bool holding_ = false;
    float shown_ = 0.0f;
    std::uint64_t last_us_ = 0;
    std::uint64_t told_at_us_ = 0;
    bool easing_ = false;
    bool stalled_ = false;  // eased down: no own count until the downed value rises
    float ease_from_ = 0.0f;
    float ease_to_ = 0.0f;
    std::uint64_t ease_start_us_ = 0;
};

// --- The pad ---

// Switch pad bits (nn::hid::NpadButton) the rules name.
namespace pad {
inline constexpr std::uint64_t a = 1ull << 0;
inline constexpr std::uint64_t b = 1ull << 1;
// Row 317 (0.13.0): the revive button, ONE source (OnPad, ReviverPad, the screen's words kReviveButtonName; the
// bridge tests' playtest_client.REVIVE_BUTTON is checked against it). B, so A stays the game's: its Lift at a
// downed young teammate. (Y is the sword; B beside a downed teammate is ours, the game never sees it then.)
inline constexpr std::uint64_t revive = b;
inline constexpr const char* kReviveButtonName = "B";
inline constexpr std::uint64_t plus = 1ull << 10;
inline constexpr std::uint64_t minus = 1ull << 11;
inline constexpr std::uint64_t stick_l_dirs = 0xFull << 16;  // the left stick as four buttons
inline constexpr std::uint64_t stick_r_dirs = 0xFull << 20;
}  // namespace pad

struct Pad {
    std::uint64_t buttons = 0;
    std::array<std::int32_t, 4> stick{};  // left x, y, right x, y
    bool operator==(const Pad&) const = default;
};

// How far a downed Link's stick reaches while the game is not crawling him
// (an adult in the lying pose, a child before the game's crawl runs): a slow
// walk. Issue 337: in the game's own crawl the stick is whole: the crawl's
// speed is the game's (PlayerCrawlMoveRate).
inline constexpr std::int32_t kCrawlStickPercent = 30;

// What the game gets from a downed player: the pause buttons, the camera,
// and the left stick (held to a slow walk unless `game_crawl`). No items, no
// sword, no roll.
Pad DownedPad(const Pad& in, bool game_crawl = false);
// U13 (report 530): a player downed with the free Ocarina out. The game's event for it runs until the Ocarina is put
// away, and its put-away is B, which DownedPad keeps from the game: the Ocarina stayed open for the whole down. Here
// the game gets DownedPad plus B pressed kOcarinaPutAwayHeld reads of every kOcarinaPutAwayPeriod (a press the game
// sees as new each time), `read` counting the pad reads since the Ocarina down began (0 = the first).
inline constexpr std::uint32_t kOcarinaPutAwayPeriod = 8;
inline constexpr std::uint32_t kOcarinaPutAwayHeld = 3;
Pad DownedOcarinaPad(const Pad& in, std::uint32_t read);
// What it gets from a spectating player: the pause buttons and the camera
// stick; Link does not move (A, the switch button, is ours).
Pad SpectatorPad(const Pad& in);
// fix-ganon-p2-starter-0144 P2: what the game gets from a player in `state` (downed: DownedPad; spectating:
// SpectatorPad; else the read as it is). While `own_event` (coop::host::our_link_in_event: an event of OUR game
// holds our Link; not another player's replayed here, not the free Ocarina) the read goes whole: the event's own
// prompts (Ganon's Dm_FinalBattle_0010 waits at EventWaitForKeyInput for A, the Master Sword's Draw; the ending's
// wait too) could not be pressed by a downed or spectating player. Its end gives the rules' pad back at once.
// fix-menu-while-down-0144 (rca-menu-after-pick-0144): `menu` (a game menu is up: CoopPauseTab::GameMenuUp, the + / -
// menu on any page) gives the read whole too: the menu's own buttons (the - menu's R to our Multiplayer tab, the Map's
// TrigR, a + menu row's D-pad and A, System's rows) were never the game's for a downed or spectating player. Our Link
// stays still under it: OnPad takes no revive, give up, next player or crawl from the read then (MenuPress), and with the
// world running under the menu the Player's pad read is held off (CoopPauseWorld::OurInputOff). menu = false: as before.
Pad DownOrWatchPad(State state, bool own_event, const Pad& in, bool game_crawl = false, bool menu = false);
// fix-menu-while-down-0144: one button (A: next player / give up; B: the revive) as the rules read it while a game menu
// may be up (`menu`): never under the menu, and one pressed under it (or held when it came up) stays the menu's until
// let go, so an A held over the menu's close is no new press. With no menu ever up: the button as it is held. One per
// button, pad thread only.
class MenuPress {
public:
    bool Step(bool pressed, bool menu) {
        if (menu) {
            held_ = pressed;
            return false;
        }
        if (!pressed) {
            held_ = false;
        }
        return pressed && !held_;
    }

private:
    bool held_ = false;
};
// owner-trial-pick-while-downed-0152: one button (B, the revive) while a page of a run (its pick, its result card) may
// be open: one pressed under the page is the page's until let go (B skips the pick, never a revive). One held from
// before it opened goes on (the revive under way is not cut off). With no page: the button as it is held. Pad thread.
class PagePress {
public:
    bool Step(bool pressed, bool page) {
        if (!pressed) {
            page_ = false;
        } else if (page && !was_) {
            page_ = true;
        }
        was_ = pressed;
        return pressed && !page_;
    }

private:
    bool was_ = false;
    bool page_ = false;
};
// What it gets from a player beside a downed one: everything but the revive button (pad::revive); A goes to the
// game (its Lift of a downed young teammate, row 317).
Pad ReviverPad(const Pad& in);
// design-form-buttons-0143 R5a (coop_pad_claims.h): with the forms' swap strip open, B is the strip's cancel: the read
// goes on whole (ReviverPad not applied), and OnPad does not count B as the revive button.
inline Pad ReviverPadFor(const Pad& in, bool strip_open) {
    return strip_open ? in : ReviverPad(in);
}
// fix-revive-b-in-menu-0153: the pad of an up player, a downed teammate in reach (`reviver`) or not, while a game menu
// may be up (`menu`). Under the menu the read goes whole: B is the menu's back and close. Only a B the revive had taken
// before the menu came up stays kept from the game until let go: given then, it would read as a new press and shut the
// menu just opened. With no menu: ReviverPadFor beside a downed teammate, else the read as it is. Pad thread only.
// fix-down-menu-held-press-0152: a downed or spectating player's A and B the same (StepDown): the rules kept them from
// the game (DownedPad, SpectatorPad), so one held as the menu comes up would shut it or pick a row. One object for both,
// one of the two steps on every read: a button kept stays kept when we go down or are brought up under the menu.
class UpPad {
public:
    Pad Step(const Pad& in, bool reviver, bool menu, bool strip_open) {
        const bool b = (in.buttons & pad::revive) != 0;
        if (menu) {
            return UnderMenu(in);
        }
        kept_ = reviver && b && !strip_open ? pad::revive : 0;
        return reviver ? ReviverPadFor(in, strip_open) : in;
    }

    // Downed or spectating (`state`). `menu`: a game menu, or a run's page; the read is whole under it but for the A / B
    // held from before. While `own_event` the game had the read whole: nothing was kept, so nothing is a new press.
    Pad StepDown(State state, bool own_event, const Pad& in, bool game_crawl, bool menu) {
        if (menu) {
            return UnderMenu(DownOrWatchPad(state, own_event, in, game_crawl, true));
        }
        kept_ = own_event ? 0 : in.buttons & (pad::a | pad::b);
        return DownOrWatchPad(state, own_event, in, game_crawl);
    }

private:
    Pad UnderMenu(const Pad& in) {
        kept_ &= in.buttons;  // (let go: the next press is the menu's)
        Pad out = in;
        out.buttons &= ~kept_;
        return out;
    }

    std::uint64_t kept_ = 0;  // held now, and kept from the game since before the menu came up
};

// --- What the screen shows ---

// "0:45", "1:02".
std::string Clock(std::uint64_t left_us);
// "3 hearts", "1/2 heart" for the rules line.
std::string RulesLine(const Rules& rules, std::uint8_t self, std::string_view by_name);
// A chat notice for our own event; nothing for one that needs none.
std::optional<std::string> OwnLine(Event event, std::string_view by_name);
// What the game's banner does with one of our notices (its English, before the player's language): an ordinary page,
// or nothing, as the held line says it (went_down, bled_out, gave_up, boss_watch). As a page such a line waited behind
// the held line of the same moment and was never seen: we were up again first. The chat's history keeps every line.
enum class BannerUse : std::uint8_t { page, held };
BannerUse BannerUseOf(std::string_view own_line);
// A chat notice for another player's change of state: "Saria is down",
// "Mido revived Saria", "Saria is out". Nothing when it is no news.
std::optional<std::string> TheirLine(const std::optional<proto::DbnoStatus>& before,
                                     const proto::DbnoStatus& now, std::string_view name,
                                     std::string_view reviver_name);

}  // namespace CoopDbno
