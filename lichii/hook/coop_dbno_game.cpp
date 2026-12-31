// SPDX-License-Identifier: GPL-3.0-or-later
//
// Down but not out, the hook's side (coop_dbno_game.h). The rules are in
// coop_dbno.cpp; this file hands them the game and the network:
// - the network thread keeps the session's rules, the others' states and the
//   revives that reach us;
// - the frame runs the Machine (our state) and the Reviver (theirs), sends
//   what they say, and leaves the guard, the life to write and the pad's
//   mode for the game's threads;
// - the Life step (Hookshot patch 0007) asks the guard for our Link only.

#include "coop_dbno_game.h"
#include "coop_deeds.h"
#include "coop/protocol/scene_place.hpp"
#include "coop_hallway.h"
#include "coop_hv_mode.h"
#include "coop_hv_side.h"
#include "coop_hv_side_game.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <chrono>
#include <mutex>
#include <utility>
#include <variant>

#include "common/logging.h"
#include "coop/host/event_owner.hpp"
#include "coop/host/session.hpp"
#include "coop/net/client.hpp"
#include "coop_actor_events.h"
#include "coop_boss.h"
#include "coop_core_switches.h"  // design-boss-owner-model-0144 P5: the boss_down_spectate key
#include "coop_dbno_body.h"
#include "coop_dbno_seats.h"   // design-trial-seats-0145: RosterNumber
#include "coop_emote_body.h"
#include "coop_objects.h"
#include "coop_puppet.h"
#include "coop_fairy.h"
#include "coop_event_shield.h"
#include "coop_lift_player_game.h"
#include "coop_pause_world_mode.h"
#include "coop_pvp_game.h"
#include "coop_rooms.h"
#include "coop_save.h"
#include "coop_teleport.h"
#include "coop_teleport_game.h"
#include "coop_pad_claims.h"  // design-form-buttons-0143 R3-R5a
#include "coop_rogue_chest.h" // Opening: our Link opens a run's chest
#include "coop_rogue_effects_make.h"  // BlastShield
#include "coop_rogue_run.h"   // design-rogue-core P1c: the run's rules
#include "coop_mod_data.h"    // audit-trial-run-0144 F8: each player's trial_me
#include "coop_local_net.h"   // design-trial-seats-0145 S3: our seats' numbers and envelopes

namespace CoopDbno {
namespace {

std::uint64_t SteadyUs() {
    return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::microseconds>(
                                          std::chrono::steady_clock::now().time_since_epoch())
                                          .count());
}

// What the pad hook does with the pad (set by the frame).
enum class PadMode : std::uint8_t { game, downed, reviver, spectating };

const char* StateName(State s) {
    switch (s) {
    case State::up:
        return "up";
    case State::downed:
        return "down";
    case State::out:
        return "out";
    case State::spectating:
        return "spectating";
    }
    return "?";
}

struct Glue {
    std::mutex mutex;  // everything below that is not atomic
    Rules rules;       // the server's DBNO_MODE; off until it says
    bool heard = false;  // this connection has had its DBNO_MODE
    bool put_out = false;  // the server's DBNO_STATE of our own number came (Input::hv_put_out)
    Rules last_heard;    // the last DBNO_MODE of any connection (EndRules)
    bool run_said = false;  // design-rogue-core P1c: the run's rules were logged (once a run)
    Roster roster;     // the others' DBNO_STATE
    struct HoldIn {
        std::uint8_t from;
        bool holding;
        std::uint8_t target;  // design-trial-seats-0145 S3: ours, or a seat of ours (RouteHold)
    };
    std::vector<HoldIn> holds;        // network thread -> frame
    struct ThreatIn {
        bool enemy_near = false;
        std::uint64_t at_us = 0;
    };
    std::array<bool, proto::kMaxPlayers + 1> mate_spent{};  // frame -> TheirLine (Machine::MateSpent)
    std::array<std::optional<ThreatIn>, proto::kMaxPlayers + 1> threats{};  // their DBNO_THREAT
    std::optional<SpectateFeet> spectate;  // frame -> the camera
    std::vector<std::string> lines;   // any thread -> chat
    std::optional<View> view;         // frame -> the screen
    coop::host::Session* session = nullptr;  // the last frame's, for Change

    std::atomic<bool> tell_again{false};
    // The frame's own (no lock): only the frame touches them.
    Machine machine;
    // The machine's state and our player number, for other threads (StateOfPlayer).
    std::atomic<std::uint8_t> own_number{0};
    std::atomic<std::uint8_t> own_state{0};
    Reviver reviver;
    ReviveRing ring;  // design-interactions-smooth P4: the reviver's ring, counted here and pulled to DBNO_STATE
    ThreatTeller threat_teller;
    bool was_button = false;  // A last frame (the spectator's switch)
    std::uint64_t game_overs = 0;  // row 350: CoopSave::GameOverSaves as the last frame saw it
    bool move_refused = false;  // the respawn's move could not even be asked
    bool seat_move_done = false;  // design-trial-seats-0145 S1: a move beside a seat of ours (one room): done next frame

    // The game's threads.
    LifeGuard guard;
    std::atomic<std::uint64_t> life_component{0};
    std::atomic<std::uint64_t> bsa{0};      // our Link's BSA (the objects walk)
    std::atomic<std::uint64_t> emitter{0};  // our Link's PerceptionEmitter (the objects walk)
    std::atomic<bool> adult{false};         // our Link is Player_Adult (the objects walk)
    std::atomic<std::uint64_t> actor{0};    // our Link (the objects walk; the adult's lying pose)
    std::atomic<std::int32_t> life_write{-1};  // raise to this (-1: none); the objects walk writes it
    Lowering take_to;                          // lower to this; the Life step takes it
    std::atomic<PadMode> pad_mode{PadMode::game};
    std::atomic<bool> button{false};  // A as the player holds it (before we take it): spectating's next player
    std::atomic<bool> revive_button{false};  // pad::revive (B, row 317) as the player holds it: the Reviver
    // fix-ganon-p2-starter-0144 P2: downed or spectating while our Link is in an event of our own (Frame -> OnPad).
    std::atomic<bool> own_event_pad{false};
    std::atomic<bool> ocarina_down{false};   // U13: downed or spectating with our free Ocarina out (Frame)
    std::atomic<std::uint32_t> ocarina_reads{0};  // U13: pad reads since then (DownedOcarinaPad's B pulse)
    std::atomic<bool> enemies_near{false};  // the objects walk
    std::atomic<bool> bottled_fairy{false};  // the hook's frame (row 162)

    void Line(std::string text) {
        if (lines.size() < 32) {
            lines.push_back(std::move(text));
        }
    }
};

Glue& TheGlue() {
    static Glue glue;
    return glue;
}

std::string NameOf(const coop::net::Client& client, std::uint8_t number) {
    if (number == 0) {
        return {};
    }
    if (const auto* p = client.find_player(number); p != nullptr && !p->nickname.empty()) {
        return p->nickname;
    }
    return "P" + std::to_string(number);
}

// Whether the game can show teammate `t` from our Link at `self` (Teammate::here):
// in the game, our scene and, in a dungeon, a room CoopTeleport::CheckMove says
// ok (rooms load one at a time). The spectating camera follows only such a one,
// and rows 318 + 334 call only such a one nearby: one rule for both.
bool ShownHere(const std::optional<std::string>& scene, const Vec3& self, const Teammate& t) {
    static const CoopRooms::Table rooms = CoopFairy::RoomTable();
    return t.in_game && t.scene && scene && coop::protocol::same_place(*t.scene, *scene) && t.position &&
           std::isfinite((*t.position)[0]) && std::isfinite((*t.position)[1]) && std::isfinite((*t.position)[2]) &&
           CoopTeleport::CheckMove(rooms, *scene, CoopTeleport::Vec{self[0], self[1], self[2]},
                                   CoopTeleport::Vec{(*t.position)[0], (*t.position)[1], (*t.position)[2]}) ==
               CoopTeleport::MoveCheck::ok;
}

// Whether the game's Life step asks the module (Hookshot patch 0007): only
// then can a lethal hit be held back.
bool GuardLive() {
    return CoopActorEvents::LifeStepSeen().load(std::memory_order_relaxed);
}

}  // namespace

// --- The Host settings page and /dbno ---

Rules Current() {
    Glue& g = TheGlue();
    std::lock_guard lock(g.mutex);
    return g.rules;
}

bool Change(const proto::DbnoMode& want) {
    Glue& g = TheGlue();
    coop::host::Session* session = nullptr;
    {
        std::lock_guard lock(g.mutex);
        session = g.session;
    }
    if (session == nullptr) {
        return false;
    }
    proto::DbnoMode ask = want;
    ask.set_by = 0;
    return session->with_client([&](coop::net::Client& client) {
        return client.state() == coop::net::State::connected && client.hosts_rules() && client.send(ask);
    });
}

bool OnChat(std::string_view text, coop::host::Session& session) {
    const auto command = Parse(text);
    if (!command) {
        return false;
    }
    Glue& g = TheGlue();
    Rules now;
    {
        std::lock_guard lock(g.mutex);
        now = g.rules;
        g.session = &session;
    }
    std::string line;
    session.with_client([&](coop::net::Client& client) {
        if (client.state() != coop::net::State::connected) {
            line = "dbno: not connected";
            return;
        }
        switch (command->kind) {
        case Command::Kind::show:
            line = RulesLine(now, client.player_number(), NameOf(client, now.set_by)) +
                   (client.hosts_rules() ? ". /dbno on, off, time 60, hold 3, hearts 3 change it" : "");
            return;
        case Command::Kind::bad:
            line = "dbno: /dbno on, /dbno off, /dbno time 60, /dbno hold 3, /dbno hearts 3, or /dbno alone";
            return;
        case Command::Kind::change:
            if (!client.hosts_rules()) {
                line = "dbno: only the host can change it";
                return;
            }
            if (!client.send(Applied(now, *command))) {
                line = "dbno: could not be sent";
            }
            return;  // the server's DBNO_MODE to everyone shows the change
        }
    });
    if (!line.empty()) {
        std::lock_guard lock(g.mutex);
        g.Line(std::move(line));
    }
    return true;
}

void OnEvent(const coop::net::Event& event, coop::net::Client& client) {
    using coop::net::EventKind;
    Glue& g = TheGlue();
    switch (event.kind) {
    case EventKind::welcomed:
    case EventKind::reconnected:
    case EventKind::disconnected: {
        // Each connection starts with the mode off; the server says it at join.
        std::lock_guard lock(g.mutex);
        g.rules = Rules{};
        g.heard = false;
        g.put_out = false;
        g.roster.Clear();
        g.threats.fill(std::nullopt);
        g.holds.clear();
        if (event.kind != EventKind::disconnected) {
            g.tell_again.store(true);
        }
        return;
    }
    case EventKind::player_joined:
        g.tell_again.store(true);  // the newcomer learns that we are down
        return;
    case EventKind::player_left: {
        std::lock_guard lock(g.mutex);
        g.roster.Left(event.player);
        if (event.player <= proto::kMaxPlayers) {
            g.threats[event.player].reset();
        }
        return;
    }
    case EventKind::message:
        break;
    default:
        return;
    }
    const std::uint64_t now_us = SteadyUs();
    if (const auto* m = std::get_if<proto::DbnoMode>(&event.message)) {
        std::lock_guard lock(g.mutex);
        const Rules rules = RulesOf(*m);
        // The host changed it, or it is off: worth a line. On with the
        // server's values is the usual start, said by nobody.
        const bool news = rules != g.rules && (rules.set_by != 0 || !rules.on);
        g.rules = rules;
        g.last_heard = rules;
        g.heard = true;
        if (news) {
            g.Line(RulesLine(rules, client.player_number(), NameOf(client, rules.set_by)));
        }
        LOG_INFO(Core, "coop: dbno: {} (bleed {} s, hold {} tenths, {} quarter hearts; set by {})",
                 rules.on ? "on" : "off", rules.bleed_s, rules.revive_tenths, rules.revive_life, rules.set_by);
    } else if (const auto* s = std::get_if<proto::DbnoStatus>(&event.message)) {
        std::lock_guard lock(g.mutex);
        if (s->player_number == client.player_number()) {   // (only the server's own word: ours is never sent back)
            g.put_out = s->state == State::spectating;
            LOG_INFO(Core, "coop: dbno: the server says we left with no respawns left");
            return;
        }
        const auto before = g.roster.Downed(s->player_number);
        std::optional<proto::DbnoStatus> was;
        if (before) {
            was = before->status;
        } else if (g.roster.StateOf(s->player_number) != State::up) {
            was = proto::DbnoStatus{s->player_number, g.roster.StateOf(s->player_number)};
        }
        g.roster.Set(*s, now_us);
        const std::uint8_t reviver = was ? was->reviver : 0;
        if (auto line = TheirLine(was, *s, NameOf(client, s->player_number), NameOf(client, reviver),
                                  s->player_number <= proto::kMaxPlayers && g.mate_spent[s->player_number])) {
            g.Line(std::move(*line));
        }
        if (was && was->state == State::downed && s->state == State::up && reviver != 0 &&
            reviver == CoopModData::MyNumber()) {
            ++CoopDeeds::Tally().revives;  // the dungeon report card
        }
        if (!was || was->state != s->state) {
            LOG_INFO(Core, "coop: dbno: P{} is {}", s->player_number, StateName(s->state));
        }
    } else if (const auto* t = std::get_if<proto::DbnoThreat>(&event.message)) {
        std::lock_guard lock(g.mutex);
        if (t->player_number >= 1 && t->player_number <= proto::kMaxPlayers) {
            g.threats[t->player_number] = Glue::ThreatIn{t->enemy_near, now_us};
        }
    } else if (const auto* r = std::get_if<proto::DbnoRevive>(&event.message)) {
        std::lock_guard lock(g.mutex);
        if (g.holds.size() < 64) {
            g.holds.push_back({r->player_number, r->holding, r->target});
        }
    }
}

void Frame(const std::optional<std::string>& scene, const std::optional<coop::host::PlayerReading>& reading,
           coop::host::Session* session, std::uint64_t server_now_us, bool session_over) {
    Glue& g = TheGlue();
    const std::uint64_t now_us = SteadyUs();
    Rules rules;
    Rules last_heard;
    bool heard = false;
    bool put_out = false;
    std::vector<Glue::HoldIn> holds;
    std::vector<Fallen> fallen;
    {
        std::lock_guard lock(g.mutex);
        if (session != nullptr) {
            g.session = session;
        }
        rules = g.rules;
        last_heard = g.last_heard;
        heard = g.heard;
        put_out = std::exchange(g.put_out, false);
        holds.swap(g.holds);
    }

    bool connected = false;
    std::uint8_t self = 0;
    if (session != nullptr) {
        session->with_client([&](coop::net::Client& client) {
            connected = client.state() == coop::net::State::connected;
            self = client.player_number();
        });
    }

    std::vector<Teammate> team;
    std::vector<CoopPuppet::Remote> remotes;
    if (connected) {
        remotes = CoopPuppet::Collect(session, server_now_us);
    }
    std::uint32_t downed_bits = 0;  // issue 86: CoopPuppet::SetDownedPlayers
    // Issue 423: each player's Heroes vs Villains side, read before our lock (the side book has its own). A Villain is
    // in the team as one who never counts as up (CoopDbno::Standing), and is no fallen player to revive.
    std::array<bool, proto::kMaxPlayers + 1> villain_of{};
    std::array<std::uint8_t, proto::kMaxPlayers + 1> respawns_of{};  // (and the respawns left, the same way)
    // audit-trial-run-0144 F8: in a run only the players whose trial_me says in_arena count as up (read before our
    // lock too; the mod data has its own). One still on the way or left outside never keeps our fall from being the
    // run's all down, and is never watched or come up beside (out of the arena).
    // rca-trial-bystander-0144 fix 5.2: the run's rules only for a game that plays its run file. One outside it (a
    // refused or cancelled guest, a joiner before its trip, a failed trip, the Trial switch off) keeps the story's.
    const bool run_on = CoopDbno::RunRulesHere(CoopRogue::RunOn(), CoopSave::TrialOn());
    std::array<bool, proto::kMaxPlayers + 1> out_of_run{};
    // design-trial-seats-0145 S3 (4): a seat of another PC has no trial_me of its own: it is in the run while its
    // game's trial_seats lists it and that game is in the arena. No game lists one: as before.
    std::vector<std::pair<CoopRogue::MeInfo, std::vector<std::uint8_t>>> seat_lists;
    for (const auto& r : remotes) {
        if (r.number <= proto::kMaxPlayers) {
            villain_of[r.number] = CoopHvSideGame::SideOf(r.number) == proto::HvSide::villain;
            respawns_of[r.number] = CoopHvSideGame::RespawnsLeft(r.number);
            if (run_on) {
                const auto b = CoopModData::Get(r.number, CoopModData::kCoopModId, "trial_me");
                const auto me = b ? CoopRogue::UnpackMe(*b) : std::nullopt;
                out_of_run[r.number] = !me || me->phase != CoopRogue::Phase::in_arena;
                const auto sb = me ? CoopModData::Get(r.number, CoopModData::kCoopModId, "trial_seats") : std::nullopt;
                if (auto seats = sb ? CoopRogue::UnpackSeats(*sb) : std::nullopt; seats && !seats->empty()) {
                    seat_lists.emplace_back(*me, std::move(*seats));
                }
            }
        }
    }
    for (const auto& r : remotes) {
        if (r.number > proto::kMaxPlayers || !out_of_run[r.number]) continue;
        for (const auto& [parent, seats] : seat_lists) {
            if (CoopRogue::SeatInArena(r.number, parent, seats)) out_of_run[r.number] = false;
        }
    }
    {
        std::lock_guard lock(g.mutex);
        for (const auto& r : remotes) {
            if (r.number == self) {
                continue;
            }
            Teammate t;
            t.number = r.number;
            t.state = g.roster.StateOf(r.number);
            if (t.state != State::up && r.number < 32) downed_bits |= 1u << r.number;
            t.in_game = r.scene.has_value() && !r.scene->empty() && (r.status & proto::status::loading) == 0;
            t.loading = (r.status & proto::status::loading) != 0;
            t.status = r.status;
            t.scene = r.scene;
            t.position = r.position;
            if (const auto& th = g.threats[r.number <= proto::kMaxPlayers ? r.number : 0];
                th && now_us < th->at_us + kThreatStaleUs) {
                t.threat = th->enemy_near ? Threat::enemy : Threat::clear;
            }
            t.here = reading.has_value() && ShownHere(scene, reading->position, t);
            t.villain = r.number <= proto::kMaxPlayers && villain_of[r.number];
            t.respawns_left = r.number <= proto::kMaxPlayers ? respawns_of[r.number] : 0;
            t.out_of_run = r.number <= proto::kMaxPlayers && out_of_run[r.number];
            const bool villain = t.villain;
            team.push_back(std::move(t));
            if (!villain && g.roster.Downed(r.number)) {
                fallen.push_back(Fallen{r.number, r.scene, r.position});
            }
        }
    }
    CoopPuppet::SetDownedPlayers(downed_bits);

    // design-trial-seats-0145 S3 (3): a revive aimed at a seat of ours is that Seat's (none in play: nobody counts it);
    // any other is player 1's, as before S3.
    const std::vector<std::uint8_t> our_seats = holds.empty() ? std::vector<std::uint8_t>{} : CoopLocalNet::SeatNumbers();
    for (const auto& h : holds) {
        if (RouteHold(h.target, our_seats) == HoldFor::seat) {
            HoldSeat(h.target, h.from, h.holding, now_us);
            continue;
        }
        g.machine.Hold(h.from, h.holding, now_us);
    }
    // Row 317: carried by another player (coop_lift_player_game.h), no revive: every hold is let go.
    const bool carried = CoopLiftPlayerGame::Carried();
    if (carried) {
        g.machine.DropHolds();
    }
    const bool tell_again = g.tell_again.exchange(false);
    if (tell_again) {
        g.machine.TellAgain();
    }

    Input in;
    in.now_us = now_us;
    in.rules = EndRules(rules, last_heard, session_over);
    // design-rogue-core 4.4 (P1c): in a Trial of Courage run the rules are the run's, also with no session.
    if (run_on) {
        in.rules = RunRules(rules, connected && heard);
        in.run.on = true;
        in.run.wave_start = CoopRogue::TakeWaveStart();
        in.run.revive_all = CoopRogue::ReviveAll();
        in.world_held = CoopRogue::PartyHeld();   // (a pick holds every game of the run; no run: never held)
        if (in.world_held) {
            std::lock_guard lock(g.mutex);
            g.roster.Held(now_us);   // (the others' clocks stand still too: our view counts on from here after it)
        }
        if (!g.run_said) {
            g.run_said = true;
            // (Not proven 3, the probable answer from the code: this frame runs solo too and the guard is live)
            LOG_INFO(Core, "coop: dbno: run rules on (bleed {} s, {} quarter hearts; session {}, guard {})",
                     in.rules.bleed_s, in.rules.revive_life, connected ? "yes" : "no",
                     GuardLive() ? "live" : "NOT live: the game's Game Over ends the run");
        }
    } else {
        g.run_said = false;
        CoopRogue::TakeWaveStart();   // (fix 5.2: a run's wave start outside it is no one's: never kept for later)
    }
    // Not until this connection has its DBNO_MODE: before it, a downed
    // Link neither gets up (mode looks off) nor counts as alone.
    in.connected = connected && heard;
    in.session_over = session_over;
    in.on_title = session_over && CoopSave::OnTitle();
    in.guard_live = GuardLive();
    in.villain = CoopHvSideGame::MySide() == proto::HvSide::villain;
    in.hv_free_play = CoopHvSideGame::FreePlay();
    in.hv_round = CoopHvSideGame::RoundOn();
    in.hv_no_round = CoopHvSideGame::NoRound();
    in.hv_put_out = put_out;
    in.respawns_left = CoopHvSideGame::MyRespawnsLeft();
    in.lethal = g.guard.TakeLethal();
    in.life = reading ? CoopObjects::OurLinkLife() : std::nullopt;
    if (const auto hearts = CoopObjects::OurLife()) {
        in.max_life = hearts->max;
    }
    in.scene = scene;
    in.position = reading ? reading->position : Vec3{};
    in.team = team;
    // Spectating: A (as the player pressed it) watches the next player.
    // fix-ganon-p2-starter-0144 P2: not while our own event has the whole pad: its A is the event's (the Draw prompt),
    // never the next player nor the downed give-up hold.
    const bool button = g.button.load() && !g.own_event_pad.load(std::memory_order_acquire);
    in.next = g.machine.Now() == State::spectating && button && !g.was_button;
    in.give_up = g.machine.Now() == State::downed && button;  // row 330: hold A to give up
    g.was_button = button;
    // The respawn's move (asked by an earlier frame): how it went.
    if (const auto moved = CoopTeleport::TakeRespawnMove()) {
        in.moved = *moved ? Moved::done : Moved::failed;
    } else if (std::exchange(g.move_refused, false)) {
        in.moved = Moved::failed;
    }
    in.enemy_near_us = g.enemies_near.load(std::memory_order_relaxed);
    in.bottled_fairy = reading && g.bottled_fairy.load(std::memory_order_relaxed);
    // Row 350: the game's own Game Over is the sign of a real death (a gap in the life is not).
    const std::uint64_t game_overs = CoopSave::GameOverSaves();
    in.game_over = game_overs != std::exchange(g.game_overs, game_overs);
    // design-dbno-boss-revive-grow-0142: our boss fight runs (present thread, as CoopBoss::Frame before us).
    in.boss_fight = CoopBoss::Fighting();
    // design-boss-owner-model-0144 P5: downed players spectate until the boss falls (key boss_down_spectate).
    static const bool boss_down_spectate = CoopCoreSwitches::EnvOnUnlessOff("LICHII_COOP_BOSS_DOWN_SPECTATE");
    in.boss_spectate = in.boss_fight && boss_down_spectate;
    // design-trial-seats-0145 S1: this PC's split-screen seats in a run, each its own Seat (coop_dbno_seats_game.cpp),
    // stepped with this frame's one wave start / revive-all. Player 1's team gains them, and with a teammate on this PC
    // the run's rules are a team's (a bleed-out, someone up) also with no session. No run or no seat: as before.
    std::vector<Teammate> with_seats;
    std::vector<std::uint8_t> seat_numbers;
    SeatsOut seats_out;
    {
        SeatsFrameIn s;
        s.now_us = now_us;
        s.run = run_on;
        s.connected = connected;
        s.self = self;
        s.rules = RunRules(connected && heard ? rules : Rules{}, true);
        s.guard_live = in.guard_live;
        s.scene = scene;
        if (reading) s.first = reading->position;
        s.first_state = g.machine.Now();
        s.max_life = in.max_life;
        s.remotes = team;
        s.run_now = in.run;
        s.world_held = in.world_held;
        s.adult = g.adult.load(std::memory_order_acquire);
        s.remote_fallen = fallen;   // (the session's downed players; ours are added below)
        s.tell_again = tell_again;
        seats_out = SeatsFrame(s);
        const std::vector<Teammate>& seats = seats_out.team;
        if (!seats.empty()) {
            for (const Teammate& t : seats) seat_numbers.push_back(t.number);
            // (a seat in the session is also in the session's list under its number: one Teammate each, its Seat's)
            for (const Teammate& t : team) {
                if (std::find(seat_numbers.begin(), seat_numbers.end(), t.number) == seat_numbers.end()) {
                    with_seats.push_back(t);
                }
            }
            with_seats.insert(with_seats.end(), seats.begin(), seats.end());
            in.team = with_seats;
            in.rules = s.rules;
            in.connected = true;
            // design-trial-seats-0145 S2 (2): a seat's hold on player 1 is player 1's Machine::Hold (no message; not
            // while carried, row 317), and a downed seat is one player 1 may revive.
            for (const auto& [from, holding] : seats_out.first_holds) {
                if (!carried) g.machine.Hold(from, holding, now_us);
            }
            for (const Teammate& t : seats) {
                if (t.state == State::downed && t.position) fallen.push_back(Fallen{t.number, scene, *t.position});
            }
        }
    }
    const bool local_team = !seat_numbers.empty();
    const std::uint8_t first_number = RosterNumber(connected, self, 0, std::nullopt);
    if (std::exchange(g.seat_move_done, false) && in.moved == Moved::none) {
        in.moved = Moved::done;
    }
    const Output out = g.machine.Frame(in);
    {
        std::lock_guard lock(g.mutex);
        for (std::uint8_t n = 1; n <= proto::kMaxPlayers; ++n) g.mate_spent[n] = g.machine.MateSpent(n);
    }
    // A move beside a seat of ours (the wave start's, a run): one sealed room, no trip: up in place the next frame.
    const bool beside_seat = out.move_beside != 0 && std::find(seat_numbers.begin(), seat_numbers.end(),
                                                               out.move_beside) != seat_numbers.end();
    if (beside_seat) {
        g.seat_move_done = true;
        LOG_INFO(Core, "coop: dbno: respawn: beside local P{} (one room: no trip)", out.move_beside);
    }
    if (out.all_down) CoopRogue::NoteAllDown();   // (design-rogue-core 4.4: nobody standing = the run's over)
    g.own_number.store(self, std::memory_order_relaxed);
    g.own_state.store(static_cast<std::uint8_t>(g.machine.Now()), std::memory_order_relaxed);
    g.guard.Set(out.guard);
    Body::Raising& raise = Body::TheRaising();
    if (out.write_life) {
        // Both ways through the game's own Life step: less as its damage (its
        // death at 0), more (a revive, a respawn) as a negative sum, its heal
        // (coop_dbno_body.h). The step not taken in time: written after all
        // (it skips frames).
        if (in.life && *out.write_life < *in.life) {
            raise.Drop();
            if (const auto late = g.take_to.Ask(*out.write_life, now_us)) {
                g.life_write.store(*late);
                LOG_INFO(Core, "coop: dbno: the Life step did not lower our Link in time: written");
            }
        } else if (in.life && GuardLive()) {
            g.take_to.Drop();
            raise.Start(*out.write_life, now_us);
            LOG_INFO(Core, "coop: dbno: our Link's life {} -> {}: asked through the game's Life step (its heal)",
                     *in.life, *out.write_life);
        } else {
            g.take_to.Drop();
            g.life_write.store(*out.write_life);  // no Life step (or no life read): written
        }
    } else if (out.state == State::up) {
        g.take_to.Drop();  // up again (a fairy, the title screen): nothing left to lower
    }
    if (in.on_title && !run_on) {
        // The session is over and its Link is gone: hearts still on their way are not the next save's.
        raise.Drop();
        g.take_to.Drop();
        g.life_write.store(-1);
    }
    if (const auto late = raise.Frame(in.life, now_us)) {
        g.life_write.store(*late);
        LOG_INFO(Core, "coop: dbno: the Life step did not raise our Link in time: written");
    }

    // Our downed Link's body (coop_dbno_body.h): crawl, shield and unseen while
    // down; an event of ours drives our Link meanwhile. G1 (coop/host/event_owner.hpp):
    // an event our Link is in, not another player's replayed here. U13 (report 530): our free Ocarina too
    // (event_holds_downed_link): a Crawl asked under its event left it open for the whole down.
    Body::Crawl::Wanted body;
    // Lying while downed and while spectating (down-spectate): the body stays down until the respawn.
    body.lying = out.state == State::downed || out.state == State::spectating;
    body.spectating = out.state == State::spectating;  // crawl-cam-child: no low Crawl view then (it watches another)
    body.event = reading && coop::host::event_holds_downed_link(reading->event_running.value_or(false),
                                                                 reading->event_whose);
    {
        // U13: downed with the free Ocarina's free play out, the game gets B (OnPad, DownedOcarinaPad) until its event ends.
        // Should the game keep it out past kHoldFrames, the down crawls as before (the old way: at least it moves).
        constexpr std::uint32_t kHoldFrames = 300;
        static std::uint32_t frames = 0;
        // Round 2 (review-discord-u13): only the free play by its own request; a staged song event classed "ocarina"
        // by our Link's animation (Malon's lesson, a song's reaction) never gets B.
        const bool out_now = body.lying && reading &&
                             coop::host::free_ocarina_out(reading->event_running.value_or(false), reading->event_whose,
                                                          reading->free_play);
        frames = out_now ? frames + (frames <= kHoldFrames ? 1 : 0) : 0;
        if (frames == kHoldFrames + 1) {
            LOG_INFO(Core, "coop: dbno: U13: the free Ocarina stayed out {} frames of B: the down crawls under it",
                        kHoldFrames);
        }
        const bool ocarina = out_now && frames <= kHoldFrames;
        if (out_now && !ocarina) {
            body.event = false;
        }
        if (g.ocarina_down.exchange(ocarina, std::memory_order_acq_rel) != ocarina) {
            if (ocarina) {
                g.ocarina_reads.store(0, std::memory_order_relaxed);
                LOG_INFO(Core, "coop: dbno: U13: our Link is down with the free Ocarina out: the game gets B (its own "
                               "put-away) until the Ocarina's event ends; the down's crawl waits for it");
            } else {
                LOG_INFO(Core, "coop: dbno: U13: the free Ocarina's down is over after {} pad reads ({})",
                         g.ocarina_reads.load(std::memory_order_relaxed),
                         !body.lying ? "our Link is up"
                         : out_now   ? "B did not close it: the down crawls under it"
                                     : "its event ended: the down goes on");
            }
        }
    }
    // Row 317: carried by another player, the carry drives our Link as an event does: no crawl, no CrawlAnchor, no
    // lying pose; landed (not carried), the crawl and its anchor come back.
    body.event = body.event || carried;
    // design-pause-run-v2 phase 1 (coop_event_shield.h): held by an event of ours while the event run lets the world
    // run on (the host's option in force, the gate live): shielded, + 0.5 s after the event lets go. The event word
    // goes to the module's kept latch too.
    {
        static CoopEventShield::Tail tail;
        const bool running = reading && reading->event_running.value_or(false);
        CoopEventShield::NoteEventRunning(running);
        const bool held = reading && coop::host::our_link_in_event(running, reading->event_whose);
        const std::uint64_t now_ms = now_us / 1000;
        // rca-trial-guest-again-0144 F1: and in a run's safe window (its result, its way home, our trip to the title);
        // design-trial-spoils-chests-0153: and while he opens the run's chest.
        body.shielded = tail.Frame(CoopEventShield::LinkShielded(CoopPauseWorldMode::InForce(),
                                                                  CoopEventShield::GateLive().load(std::memory_order_relaxed),
                                                                  held) ||
                                       CoopRogue::TripSafe() || CoopRogueChest::Opening(),
                                   now_ms) ||
                        CoopRogueMake::TheBlastShield().On(CoopPvp::On());  // (an effect bomb at his feet: no tail)
        CoopEventShield::ShieldOn().store(body.shielded, std::memory_order_relaxed);
    }
    body.emitter = g.emitter.load(std::memory_order_acquire);
    body.bsa = g.bsa.load(std::memory_order_acquire);
    body.adult = g.adult.load(std::memory_order_acquire);
    body.actor = g.actor.load(std::memory_order_acquire);
    body.life = g.life_component.load(std::memory_order_acquire);
    // A teammate who cannot be fought now (downed, spectating, or PLAYER_STATUS away: paused, in a
    // menu, loading, in their own event, dead): their puppet is unseen in our game too (issue 150 with
    // row 113; review of perception-on).
    // Row 178: and every puppet while a boss whose own AI fights the Player only is here
    // (CoopBossNative::Table::FightsPlayerOnly: Phantom Ganon held his phase 2 with a puppet as his target).
    const auto player_only = CoopBossNative::TheTable().PlayerOnlyBoss();
    // fix-darklink-nonowner-idle-0152: Dark Link (a mirror per game): the others' real Players too, not only their
    // puppets. Never a seat of ours (WantSeats has its emitter).
    if (const auto& bosses = CoopBossNative::TheTable(); bosses.MirrorOn() && bosses.MirrorBoss().here) {
        for (const Teammate& t : team) {
            if (std::find(seat_numbers.begin(), seat_numbers.end(), t.number) == seat_numbers.end()) {
                body.unseen_reals.push_back(t.number);
            }
        }
    }
    std::uint32_t cannot_move = 0;  // coop_hallway.h: such a player never blocks a hallway's turn
    for (const Teammate& t : team) {
        if (auto why = Body::UnseenWhy(t.state == State::downed || t.state == State::spectating, t.status)) {
            if (t.number < 32) cannot_move |= 1u << t.number;
            body.unseen_puppets.push_back({t.number, std::move(*why)});
        } else if (player_only) {
            body.unseen_puppets.push_back({t.number, "fighting " + *player_only + ", whose AI fights the Player only"});
        }
    }
    CoopHallway::SetCannotMove(cannot_move);
    // Issue 337: the game's own CrawlAnchor in front of our downed child (coop_dbno_body.h), set BEFORE the want:
    // the calc thread never sees our child lying with no anchor yet, so its Crawl waits for this one to be live.
    Body::SetAnchor(reading && reading->rotation
                        ? Body::AnchorFor(body.lying, body.event, body.adult, reading->position,
                                          CoopPuppet::QuatToMatrix(*reading->rotation))
                        : std::nullopt);
    Body::TheCrawl().Want(body);
    // Our Link's emote gesture (coop_emote_body.h): not while an event or lying drives him, or no reading of him.
    CoopEmote::TheBody().SetOur({reading ? body.actor : 0, body.lying || body.event});
    for (auto& note : CoopEmote::TheBody().TakeNotes()) {
        LOG_INFO(Core, "coop: emote: {}", note);
    }
    for (auto& note : Body::TheCrawl().TakeNotes()) {
        LOG_INFO(Core, "coop: dbno: {}", note);
    }

    // Beside a downed teammate: hold the revive button (pad::revive, B; row 317: A stays the game's Lift).
    // G1 (coop/host/event_owner.hpp): no revive while the game's event holds our Link (ours, or the
    // free Ocarina); another player's event replayed here leaves our Link free, so it may revive.
    const bool event = reading && coop::host::event_blocks_revive(reading->event_running.value_or(false),
                                                                  reading->event_whose);
    // Row 317: not while our Link carries a player (the director left a copy to the game's lifter).
    // Issue 423: a Villain revives nobody (docs/heroes-villains.md "Down but not out with Villains").
    // design-trial-seats-0145 S2: with seats of ours in a run, also with no session (the run's rules are a team's).
    const bool able = ((connected && rules.on) || local_team) && out.state == State::up && reading.has_value() &&
                      !event && CoopPuppet::GameHolds() == 0 && !in.villain;
    Reviver::Out rev = g.reviver.Frame(now_us, able, g.revive_button.load(), in.position, scene, fallen);
    // S2 (2): a hold on a seat of ours is that Seat's Machine::Hold, never a message.
    if (rev.send && std::find(seat_numbers.begin(), seat_numbers.end(), rev.send->target) != seat_numbers.end()) {
        HoldSeat(rev.send->target, first_number, rev.send->holding, now_us);
        rev.send.reset();
    }
    // design-form-buttons-0143 R3 / R4: the revive hold counts: the forms button is not armed and a form stands still.
    CoopPadClaims::SetReviveHeld(rev.holding);
    g.pad_mode.store(out.state == State::downed       ? PadMode::downed
                     : out.state == State::spectating ? PadMode::spectating
                     : g.reviver.TakesButton()        ? PadMode::reviver
                                                      : PadMode::game);
    // fix-ganon-p2-starter-0144 P2: downed or spectating in an event of OUR game (not another player's, not the free
    // Ocarina): the game gets the whole pad (the event's prompts) and the spectate camera lets go, until it ends.
    const bool own_event_pad =
        (out.state == State::downed || out.state == State::spectating) && reading &&
        coop::host::our_link_in_event(reading->event_running.value_or(false), reading->event_whose);
    if (g.own_event_pad.exchange(own_event_pad, std::memory_order_acq_rel) != own_event_pad) {
        LOG_INFO(Core, "coop: dbno: {}",
                 own_event_pad ? "our Link is in our own event while down or watching: the game gets the whole pad "
                                 "(its prompts) until the event ends"
                               : "our own event's whole pad is over: the down's / watch's pad again");
    }

    // Enemies near our Link, for those who spectate (told only while we are up).
    // With PvP on, another player up beside us is a threat too: a player
    // downed in a duel does not come back in the middle of it. In Heroes vs
    // Villains (CoopPvp::On then too) only one of the other side is: a fellow
    // Hero beside us held every fallen Hero's return back (fix-hv-pvp-off-rest-0153).
    bool threatened = in.enemy_near_us;
    if (!threatened && CoopPvp::On() && reading) {
        const proto::HvSettings hv = CoopHvMode::InForce();
        const proto::HvSide mine = CoopHvSideGame::MySide();
        std::vector<Vec3> rivals;
        for (const Teammate& t : team) {
            if (CoopHvSide::AimAtBody(true, hv, mine, CoopHvSideGame::SideOf(t.number), t.state == State::up) &&
                t.in_game && t.scene && scene && coop::protocol::same_place(*t.scene, *scene) && t.position) {
                rivals.push_back(*t.position);
            }
        }
        threatened = AnyNear(in.position, rivals);
    }
    const auto threat = g.threat_teller.Frame(
        now_us, connected && heard && rules.on && out.state == State::up && reading.has_value(), threatened);

    // Spectating: the camera follows the one watched while the game can draw
    // where they are: our scene, and in a dungeon our room (rooms load one at
    // a time: coop_teleport.h CheckMove; the camera moves, Link does not, so his room stays the one loaded).
    std::optional<SpectateFeet> spectate;
    if (out.state == State::spectating && reading && scene && !own_event_pad) {
        for (const Teammate& t : in.team) {   // (design-trial-seats-0145 P5: our seats too, where they stand)
            if (t.number == out.watching && t.here) {
                spectate = SpectateFeet{in.position, *t.position};
            }
        }
    }
    const bool watched_here = spectate.has_value();

    std::vector<std::string> lines;
    std::optional<View> view;
    std::optional<std::pair<std::uint8_t, std::string>> move_beside;
    // design-trial-seats-0145 S2: a seat of ours by its own name (the menu's), with or without a session.
    const auto name_of = [&](const coop::net::Client* client, std::uint8_t number) -> std::string {
        for (const SeatShown& st : seats_out.seats) {
            if (number != 0 && st.number == number) return st.name;
        }
        return client != nullptr ? NameOf(*client, number) : number == 0 ? std::string() : "P" + std::to_string(number);
    };
    if ((session != nullptr || local_team) &&
        (out.send || rev.send || threat || !out.events.empty() || out.state == State::downed ||
         out.state == State::spectating || rev.target != 0)) {
        const auto show = [&](coop::net::Client* client) {
            if (client != nullptr && connected && out.send) {
                client->send(*out.send);
            }
            if (client != nullptr && connected && rev.send) {
                client->send(*rev.send);
            }
            if (client != nullptr && connected && threat) {
                client->send(*threat);
            }
            for (const Event e : out.events) {
                if (auto line = OwnLine(e, name_of(client, out.by), out.back == Back::spent)) {
                    lines.push_back(std::move(*line));
                }
                LOG_INFO(Core, "coop: dbno: our Link: event {} (by P{})", static_cast<int>(e), out.by);
            }
            if (out.move_beside != 0 && !beside_seat) {
                move_beside = std::make_pair(out.move_beside, name_of(client, out.move_beside));
            }
            if (out.state == State::downed) {
                // Row 404: the share as told the reviver (ten times a second), the same value and pace as its line.
                view = View{View::Kind::downed, name_of(client, out.reviver), out.left_us,
                            g.machine.ToldProgress().value_or(out.progress), false};
                view->can_give_up = out.can_give_up;
                view->give_up = out.give_up;
            } else if (out.state == State::spectating) {
                view = View{View::Kind::spectating, name_of(client, out.watching), 0, 0.0f, false};
                view->elsewhere = out.watching != 0 && !watched_here;
                view->why = out.why;
                view->back = out.back;
            } else if (rev.target != 0) {
                View v{View::Kind::reviving, name_of(client, rev.target), 0, 0.0f, rev.holding};
                float told = 0.0f;
                std::uint64_t told_at_us = 0;
                std::uint64_t hold_us = rules.ReviveUs();
                const auto local = std::find_if(seats_out.seats.begin(), seats_out.seats.end(),
                                                [&](const SeatShown& st) { return st.number == rev.target; });
                if (local != seats_out.seats.end()) {
                    // design-trial-seats-0145 S2: a seat of ours: its own Machine's clock and share, this frame's.
                    hold_us = in.rules.ReviveUs();
                    v.left_us = local->left_us;
                    told_at_us = now_us;
                    if (local->reviver == first_number) told = local->progress;
                } else {
                    std::lock_guard lock(g.mutex);
                    const auto e = g.roster.Downed(rev.target);
                    // design-dbno-boss-revive-grow-0142: the downed game's hold (longer in a boss fight) is our pace.
                    hold_us = Roster::HoldUs(e, rules);
                    if (e) {
                        v.left_us = Roster::LeftUs(*e, now_us);
                        told_at_us = e->at_us;
                        if (e->status.reviver == self) {
                            told = static_cast<float>(e->status.progress) / 255.0f;
                        }
                    }
                }
                // P4: the ring fills from our press, pulled to the downed game's value (coop_dbno.h ReviveRing).
                // (the party's world held: the downed game counts no hold, so the ring shows its value)
                v.progress =
                    g.ring.Frame(now_us, rev.target, rev.holding && !in.world_held, hold_us, told, told_at_us);
                view = std::move(v);
            }
        };
        if (session != nullptr) {
            session->with_client([&](coop::net::Client& client) { show(&client); });
        } else {
            show(nullptr);
        }
    }
    // design-trial-seats-0145 S3 (3): each seat's DBNO_STATE and its hold on another PC's player, in the seat's own
    // envelope (a seat not in the session has none). An older server drops them; nothing waits on an answer.
    if (session != nullptr && connected && !seats_out.wire.empty()) {
        session->with_client([&](coop::net::Client& client) {
            for (const auto& [seat, message] : seats_out.wire) {
                if (const auto envelope = CoopLocalNet::Wrap(seat, message)) client.send(*envelope);
            }
        });
    }
    // Coming back: our Link is moved first, the respawn follows once it is
    // (Input::moved). Beside the one watched: the /teleport trip (its own
    // scene load when they are elsewhere; the game's own move in our scene).
    // Else the entrance: the game's own scene start.
    if (move_beside) {
        LOG_INFO(Core, "coop: dbno: respawn: moving beside P{}", move_beside->first);
        if (!CoopTeleport::Beside(move_beside->first, std::move(move_beside->second))) {
            g.move_refused = true;  // teleport is off in this game: the entrance
        }
    }
    if (out.move_entrance) {
        LOG_INFO(Core, "coop: dbno: respawn: not beside them: to the entrance");
        if (!CoopTeleport::ToEntrance()) {
            g.move_refused = true;
        }
    }
    if (!view || view->kind != View::Kind::reviving) {
        g.ring.Reset();  // not beside a downed teammate this frame: the next hold starts a fresh ring
    }
    std::lock_guard lock(g.mutex);
    for (auto& l : lines) {
        g.Line(std::move(l));
    }
    g.view = std::move(view);
    g.spectate = spectate;
}

std::vector<std::string> TakeLines() {
    Glue& g = TheGlue();
    std::lock_guard lock(g.mutex);
    std::vector<std::string> out;
    out.swap(g.lines);
    return out;
}

std::optional<View> Shown() {
    Glue& g = TheGlue();
    std::lock_guard lock(g.mutex);
    return g.view;
}

State StateOfPlayer(std::uint8_t number) {
    Glue& g = TheGlue();
    if (number != 0 && number == g.own_number.load(std::memory_order_relaxed)) {
        return static_cast<State>(g.own_state.load(std::memory_order_relaxed));
    }
    std::lock_guard lock(g.mutex);
    return g.roster.StateOf(number);
}

bool SettledNow() {
    Glue& g = TheGlue();
    const bool life_pending = g.take_to.Pending() || g.life_write.load() >= 0 || Body::TheRaising().Peek() >= 0;
    return Settled(g.machine.Now(), g.guard.Get(), life_pending) && !CoopEventShield::ShieldOn().load();
}

State OurState() {
    const std::uint8_t self = TheGlue().own_number.load(std::memory_order_relaxed);
    return self != 0 ? StateOfPlayer(self) : State::up;
}

State OurLinkState() { return static_cast<State>(TheGlue().own_state.load(std::memory_order_relaxed)); }

bool OurLifeOwed() {
    return OurLinkState() != State::up || Body::TheRaising().Peek() >= 0 ||
           TheGlue().life_write.load(std::memory_order_relaxed) >= 0;
}

void NoteEnemiesNear(bool any) {
    TheGlue().enemies_near.store(any, std::memory_order_relaxed);
}

void NoteBottledFairy(bool held) {
    Glue& g = TheGlue();
    if (g.bottled_fairy.exchange(held, std::memory_order_relaxed) != held) {
        LOG_INFO(Core, "coop: dbno: {}", held ? "a fairy in our bottle: a lethal hit is the game's own death, its "
                                                "fairy revives us (not downed)"
                                              : "no fairy in our bottles: a lethal hit downs us");
    }
}

std::optional<SpectateFeet> SpectatePlaces() {
    Glue& g = TheGlue();
    std::lock_guard lock(g.mutex);
    return g.spectate;
}

std::optional<Vec3> SpectateOffset() {
    const auto at = SpectatePlaces();
    if (!at) return std::nullopt;
    return Vec3{at->watched[0] - at->ours[0], at->watched[1] - at->ours[1], at->watched[2] - at->ours[2]};
}

// --- The game's threads ---

LifeGuard& TheGuard() {
    return TheGlue().guard;
}

void SetOurLifeComponent(std::uint64_t component) {
    TheGlue().life_component.store(component, std::memory_order_release);
}

std::uint64_t OurLifeComponent() {
    return TheGlue().life_component.load(std::memory_order_acquire);
}

std::int32_t LifeStep(std::uint64_t component, std::int32_t life, std::int32_t sum) {
    Glue& g = TheGlue();
    if (component == 0) {
        return sum;
    }
    if (component != g.life_component.load(std::memory_order_acquire)) {
        return SeatLifeStep(component, life, sum);  // (design-trial-seats-0145 S1: a seat's in a run; else the game's)
    }
    sum = g.guard.Step(life, sum);
    sum = Lowered(life, sum, g.take_to.Take());
    // A raise (revive, respawn) as a negative sum, which the hook writes as life (HealInStep). Kept until
    // the frame sees the life reached (Raising::Frame), as the step may not
    // apply it this frame.
    return Body::Raised(life, sum, Body::TheRaising().Peek());
}

void SetOurComponents(std::uint64_t bsa, std::uint64_t emitter, bool adult, std::uint64_t actor) {
    TheGlue().actor.store(actor, std::memory_order_release);
    TheGlue().adult.store(adult, std::memory_order_release);
    TheGlue().bsa.store(bsa, std::memory_order_release);
    TheGlue().emitter.store(emitter, std::memory_order_release);
}

std::uint64_t OurBsaNow() {
    return TheGlue().bsa.load(std::memory_order_acquire);
}

std::optional<std::int32_t> TakeLifeWrite() {
    const std::int32_t want = TheGlue().life_write.exchange(-1);
    if (want < 0) {
        return std::nullopt;
    }
    return want;
}

Pad OnPad(const Pad& in, bool menu, bool page) {
    Glue& g = TheGlue();
    const PadMode mode = g.pad_mode.load(std::memory_order_relaxed);
    // fix-menu-while-down-0144 (RC fault 18): downed or spectating under a game menu, the menu's buttons are the menu's:
    // A on a row is never next player or give up, B never a revive, and one held over the menu's close is no new press
    // until let go (MenuPress). With no menu the buttons as they are held, as before.
    // (owner-trial-pick-while-downed-0152: a run's open pick or result card is such a menu)
    const bool down_or_watch = mode == PadMode::downed || mode == PadMode::spectating;
    const bool menu_down = (menu || page) && down_or_watch;
    // fix-revive-b-in-menu-0153: B the same for an up player beside a downed teammate: under the menu it is the menu's
    // back and close, never the revive hold (one under way ends as the menu comes up); UpPad gives the game the read.
    const bool menu_b = menu || menu_down;
    static MenuPress a_press, b_press;  // (pad thread only)
    g.button.store(a_press.Step((in.buttons & pad::a) != 0, menu_down), std::memory_order_relaxed);
    // design-form-buttons-0143 R5a: with the forms' swap strip open, B is its cancel: no revive, ReviverPad not applied.
    const bool strip_open = CoopPadClaims::StripOpen();
    // (a B begun with the strip open is the strip's until let go: the cancel's press never starts the ring)
    static CoopPadClaims::ReviveGate gate;  // (pad thread only)
    static PagePress page_b;  // (pad thread only)
    const bool b = page_b.Step((in.buttons & pad::revive) != 0, page);
    g.revive_button.store(gate.Step(b_press.Step((in.buttons & pad::revive) != 0, menu_b) && b, strip_open),
                          std::memory_order_relaxed);
    // What the game gets by our state; stepped once on every read, so a button let go meanwhile is not kept.
    static UpPad up_pad;  // (pad thread only)
    const Pad out = down_or_watch
                        ? up_pad.StepDown(mode == PadMode::downed ? State::downed : State::spectating,
                                          g.own_event_pad.load(std::memory_order_acquire), in,
                                          mode == PadMode::downed && Body::TheCrawl().GameCrawl(), menu_down)
                        : up_pad.Step(in, mode == PadMode::reviver, menu, strip_open);
    if (menu_down) {
        // The whole read to the game (the - menu's R reaches the Map's sequence, + menu rows move), but for an A or B
        // held from before the menu (fix-down-menu-held-press-0152: no new press for it); no crawl from the stick that
        // moves the menu's cursor. Before the U13 Ocarina pulse: no put-away B into a menu.
        if (mode == PadMode::downed) {
            Body::TheCrawl().NoteStick(0.0f, 0.0f,
                                       static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::microseconds>(
                                                                      std::chrono::steady_clock::now().time_since_epoch())
                                                                      .count()));
        }
        return out;
    }
    if (down_or_watch && g.ocarina_down.load(std::memory_order_acquire)) {
        // U13: the game's B puts the free Ocarina away (its event ends); then the down's own pad.
        return DownedOcarinaPad(in, g.ocarina_reads.fetch_add(1, std::memory_order_relaxed));
    }
    if (mode == PadMode::downed) {
        // Rows 44 + 337 (patch 0055): the whole left stick (before DownedPad) steers the game's crawl (TurnAxis).
        constexpr float kFullStick = 32767.0f;  // (HID_JOYSTICK_MAX, coop_testinput.h kStickMax)
        Body::TheCrawl().NoteStick(
            static_cast<float>(in.stick[0]) / kFullStick, static_cast<float>(in.stick[1]) / kFullStick,
            static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::microseconds>(
                                           std::chrono::steady_clock::now().time_since_epoch())
                                           .count()),
            std::hypot(static_cast<float>(in.stick[2]), static_cast<float>(in.stick[3])) >=
                kFullStick * Body::Crawl::kCrawlTurnDeadZone);
    }
    return out;
}

}  // namespace CoopDbno
