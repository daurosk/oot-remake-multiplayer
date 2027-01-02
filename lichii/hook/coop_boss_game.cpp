// SPDX-License-Identifier: GPL-3.0-or-later
//
// Boss rooms together, the emulator side (coop_boss.h, docs/dungeons-boss.md).
// Build e0f3ccfaf50065ae; offsets into main.
//
// Moving Link into the boss room, the game's own ways:
// - While our own event runs, the sequence's scene change takes a request
//   (as tools/autotest's warp): String64 Sequence_ReservedNextStartPosName =
//   the room's StartPos, then Sequence_ReservedNextBanc = the dungeon's scene.
//   The dungeon loads again with Link at that StartPos.
// - Otherwise (free play, where the scene change is not taken), what the AI
//   node ExecuteActorForceSetMtx does (run 0x2622e50): write the actor's
//   place (+0x31c), then call vtable slot 0x218 = 0x4c6580(actor, 0), the
//   engine's warp of the whole physics body (docs/world.md). Same scene, so
//   no load. Called from the svc cave on the game's calc thread.
// Skipping the intro: SeqOneShotEventRequestForceSkip (0x32d1890) does
//   E = event manager; if IsEventRunning(E): S = [E+0x68],
//   event = [[S+0xeb8] + 8 * u32 [S+0xf18]]; 0x3b3af30(event).
// We do the same from the cave.

#include "coop_actor_live.h"  // fix-crash-gohma-fight-update-0152
#include "coop_boss.h"
#include "coop_boss_beaten.h"
#include "coop_boss_rings_game.h"
#include "coop_caller_orders.h"
#include "coop_boss_native.h"
#include "coop_form_anchor.h"
#include "coop_event_refused.h"  // design-pause-run-v2 phase 3: BossEventHolds
#include "coop_boss_scenes.h"
#include "coop_boss_watch.h"
#include "coop_aim_leave.h"  // fix-phantom-ganon-rally-0152
#include "coop_target_hold.h"  // larvae-targets-2: the AI's own choice does not take a helper off its player
#include "coop_boss_aim.h"  // design-boss-target-steer-0142 phase 1
#include "coop_weak_point.h"  // fix-king-dodongo-bomb-eaten-0152: his bomb slot
#include "coop_boss_down.h"
#include "coop_boss_tail.h"
#include "coop_boss_down_game.h"
#include "coop_ganon_helpers.h"
#include "coop_boss_fights.h"
#include "coop_boss_group.h"
#include "coop_boss_sisters_hold.h"
#include "coop_enhance_game.h"
#include "coop_boss_rally.h"  // design-boss-rally-0151 P-C
#include "coop_hv_mode.h"  // a Villain is no target of a rally ball
#include "coop_hv_side_game.h"
#include "coop_lift_player_game.h"  // fair-aggro: our Link carried
#include "coop_dbno_game.h"  // design-boss-twinrova-ganondorf-0144 G1: OurState
#include "coop_core_switches.h"  // design-boss-owner-model-0144 phase 1b: BossSteerAll
#include "coop_boss_ask.h"  // design-boss-event-flag-0142 phase 1
#include "coop_boss_pieces.h"  // Ganon's damage step: TheGanonDamage
#include "coop_difficulty.h"
#include "coop_boss_shield.h"  // build-twinrova-sisters-idle-0144: Held
#include "coop_boss_sisters.h"  // build-twinrova-sisters-idle-0144 P2
#include <map>
#include "coop_brain_state.h"  // design-boss-event-flag-0142 P0: TakeAskRises
#include "coop_enemy_forms_game.h"  // fix-form-place-move-0143: a move while formed (PlaceMove)
#include "coop_live_events.h"
#include "coop_session_gate.h"
#include "coop_objects.h"
#include "coop_objects_sync.h"  // fix-527-boss phase 1: EntryCounts, TheOurRoom

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <optional>
#include <random>
#include <string>
#include <utility>
#include <variant>
#include <vector>

#include "common/logging.h"
#include "core/core.h"
#include "core/memory.h"
#include "coop/host/flags.hpp"
#include "coop/net/sync_switches.hpp"
#include "coop/host/game_flags.hpp"
#include "coop/host/player_reader.hpp"
#include "coop/host/session.hpp"
#include "coop/net/client.hpp"
#include "coop_dungeon.h"  // build-boss-rooms-0144: LockDoorFlags (a boss door's lock)
#include "coop_flags.h"
#include "coop_puppet.h"
#include "coop_svc.h"
#include "coop_frame_top.h"
#include "coop_event_result.h"  // boss-door-2: PlayedHash
#include "coop_every.h"
#include "coop_scene_hold.h"  // boss-door-2: RowOf
#include "coop_rogue_director.h"  // design-rogue-bosses B3: RunOn (no boss story in a run)
#include "coop_rush_end.h"  // build-rush-end-p1-0144: a boss rush stage's end asked of our game
#ifdef COOP_HOOKSHOT
#include "coop_save.h"  // design-final-intro-late-0153: OnTitle
#endif

namespace CoopBoss {
namespace {

constexpr std::uint64_t kEventManagerPtr = 0x4e94840;
constexpr std::uint64_t kEventSession = 0x68;
constexpr std::uint64_t kSessionEvents = 0xeb8;
constexpr std::uint64_t kSessionCount = 0xeb0;
constexpr std::uint64_t kSessionCurrent = 0xf18;
constexpr std::uint64_t kForceSkip = 0x3b3af30;
constexpr std::uint64_t kActorState = 0x2c;
constexpr std::uint32_t kActorStatePresent = 4;
constexpr std::uint64_t kActorPosition = 0x31c;
constexpr std::uint64_t kActorRotation = 0x328;  // 9 x f32, rows of 3 (player-state-map.md)
constexpr std::uint64_t kSetMatrix = 0x4c6580;  // vtable slot 0x218 of every actor seen
constexpr int kCallerOrder = CoopCallerOrders::kBossRooms;  // after the puppets, spawn, fairy, objects, time
// Ten times a second on the steady clock, not by presented frames (issue
// 106: with the emulator's speed-up, frames come faster).
constexpr std::uint64_t kTickEveryUs = 100'000;
constexpr std::uint64_t kDebugEveryUs = 1'000'000;
// design-boss-darklink-morpha-0144 C1: the other players whose own game says they are in the water (bit n: player n;
// their sample's InWater, CoopBossAim::InWaterBits), as of the last tick in a boss room; read by Steer (calc thread).
std::atomic<std::uint32_t> g_in_water{0};
// B-GRAB: the players who run one of Morpha's tentacles in their own game (bit n: player n; own_owner parts, ours and
// copies, as of the last walk); read by Steer (calc thread). LICHII_COOP_BOSS_GRAB_ANY=0: not used (our Link only).
std::atomic<std::uint32_t> g_tentacle_runners{0};

std::string Env(const char* name) {
#ifdef _WIN32
    char* value = nullptr;
    std::size_t size = 0;
    if (_dupenv_s(&value, &size, name) != 0 || value == nullptr) {
        return {};
    }
    std::string out(value);
    std::free(value);
    return out;
#else
    const char* value = std::getenv(name);
    return value != nullptr ? std::string(value) : std::string();
#endif
}

std::uint64_t SteadyUs() {
    return static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now().time_since_epoch())
            .count());
}

// fix-527-boss phase 1: the last move of our Link by the boss rules (the entry line's `moved in by`), set on the calc
// thread (matrix) or the tick (scene change); steady clock.
enum class MoveKind : int { none = 0, matrix = 1, scene = 2 };
std::atomic<int> last_move_kind{0};
std::atomic<std::uint64_t> last_move_us{0};
void NoteMove(MoveKind kind) {
    last_move_us.store(SteadyUs());
    last_move_kind.store(static_cast<int>(kind));
}
// A move this long before the entry still counts as the one that brought our Link in.
constexpr std::uint64_t kEntryMoveBeforeUs = 3'000'000;
constexpr std::uint64_t kEntryLineAfterUs = 10'000'000;

// The calc thread side: moves Link and skips the event when asked.
class Mover {
public:
    void WantMove(std::uint64_t main, std::uint64_t actor, Vec to) {
        std::lock_guard lock(mutex_);
        main_ = main;
        move_ = Move{actor, to};
    }
    // Test only (`face X Z`, row 175): our Link turned to face the world point (x, z), its rotation (actor
    // +0x328, rows of 3; column 2 is the way it faces, as CoopObjects reads it) written as a plain turn about
    // the up axis, then its matrix set from it as a move does.
    void WantFace(std::uint64_t main, std::uint64_t actor, float x, float z) {
        std::lock_guard lock(mutex_);
        main_ = main;
        face_ = Face{actor, x, z};
    }
    void WantSkip(std::uint64_t main) {
        std::lock_guard lock(mutex_);
        main_ = main;
        skip_ = true;
    }
    // design-boss-door-entry-0142: look for the boss door actor `name` at its placement `at` (the names have no
    // "Boss": found by its place) on the next calc-thread step; DoorSeen gives the last look's answer.
    void WantDoorLook(std::uint64_t main, std::string_view name, const Vec& at) {
        std::lock_guard lock(mutex_);
        main_ = main;
        look_ = Look{std::string(name), at};
    }
    // The last look's actor (0: not there) for `name`; nothing when `name` was not looked for yet.
    std::optional<std::uint64_t> DoorSeen(std::string_view name) {
        std::lock_guard lock(mutex_);
        if (!door_read_ || door_name_ != name) {
            return std::nullopt;
        }
        return door_actor_;
    }

    std::optional<CoopPuppet::Call> Step(CoopPuppet::Guest& guest, bool after_call, std::uint64_t result) {
        std::lock_guard lock(mutex_);
        if (after_call && skip_called_) {
            // story-skip-together: the force skip's x0, for the log of whoever asked it (LastSkip).
            skip_called_ = false;
            skip_x0_ = result;
            skip_seq_.fetch_add(1, std::memory_order_release);
        }
        if (after_call || main_ == 0) {
            return std::nullopt;
        }
        if (look_) {
            const Look l = std::move(*look_);
            look_.reset();
            const std::string_view names[] = {l.name};
            door_actor_ = CoopLiveEvents::NearestActor(guest, main_, names, {l.at.x, l.at.y, l.at.z}, kDoorNearM);
            door_name_ = l.name;
            door_read_ = true;
        }
        if (move_) {
            const Move m = *move_;
            move_.reset();
            std::uint32_t state = 0;
            if (!guest.Read(m.actor + kActorState, &state, 4) || state != kActorStatePresent) {
                LOG_WARNING(Core, "coop: boss: Link's actor is gone; not moved");
            } else {
                const float place[3] = {m.to.x, m.to.y, m.to.z};
                if (guest.Write(m.actor + kActorPosition, place, sizeof(place))) {
                    CoopPuppet::Call c;
                    c.function = main_ + kSetMatrix;
                    c.x[0] = m.actor;
                    c.x[1] = 0;
                    LOG_INFO(Core, "coop: boss: moved Link to {:.1f} {:.1f} {:.1f}", m.to.x, m.to.y, m.to.z);
                    NoteMove(MoveKind::matrix);
                    return c;
                }
            }
        }
        if (face_) {
            const Face f = *face_;
            face_.reset();
            std::uint32_t state = 0;
            float at[3] = {};
            if (!guest.Read(f.actor + kActorState, &state, 4) || state != kActorStatePresent ||
                !guest.Read(f.actor + kActorPosition, at, sizeof(at))) {
                LOG_WARNING(Core, "coop: test face: Link's actor is gone; not turned");
            } else {
                const float yaw = std::atan2(f.x - at[0], f.z - at[2]);
                const float s = std::sin(yaw);
                const float c = std::cos(yaw);
                const float m[9] = {c, 0.0f, s, 0.0f, 1.0f, 0.0f, -s, 0.0f, c};
                if (guest.Write(f.actor + kActorRotation, m, sizeof(m))) {
                    CoopPuppet::Call call;
                    call.function = main_ + kSetMatrix;
                    call.x[0] = f.actor;
                    call.x[1] = 0;
                    LOG_INFO(Core, "coop: test face {:.2f} {:.2f}: Link at {:.2f} {:.2f} turned to yaw {:.1f} deg",
                             f.x, f.z, at[0], at[2], yaw * 57.29578f);
                    return call;
                }
            }
        }
        if (skip_) {
            skip_ = false;
            std::uint64_t manager = 0;
            std::uint64_t session = 0;
            std::uint64_t events = 0;
            std::uint32_t count = 0;
            std::uint32_t current = 0;
            std::uint64_t event = 0;
            if (guest.Read(main_ + kEventManagerPtr, &manager, 8) && manager != 0 &&
                guest.Read(manager + kEventSession, &session, 8) && session != 0 &&
                guest.Read(session + kSessionEvents, &events, 8) && events != 0 &&
                guest.Read(session + kSessionCount, &count, 4) &&
                guest.Read(session + kSessionCurrent, &current, 4) && current < count &&
                guest.Read(events + 8ull * current, &event, 8) && event != 0) {
                CoopPuppet::Call c;
                c.function = main_ + kForceSkip;
                c.x[0] = event;
                LOG_INFO(Core, "coop: boss: force skip of the event {:#x}", event);
                skip_called_ = true;
                skip_event_ = event;
                return c;
            }
            LOG_INFO(Core, "coop: boss: no event to skip");
            skip_event_ = 0;
            skip_x0_ = 0;
            skip_seq_.fetch_add(1, std::memory_order_release);
        }
        return std::nullopt;
    }

private:
    struct Move {
        std::uint64_t actor = 0;
        Vec to;
    };
    struct Look {
        std::string name;
        Vec at;
    };
    static constexpr float kDoorNearM = 1.5f;  // a placed door stands where it is placed (the table rounds to 0.1)
    std::optional<Look> look_;
    std::string door_name_;
    std::uint64_t door_actor_ = 0;
    bool door_read_ = false;
    struct Face {
        std::uint64_t actor = 0;
        float x = 0.0f;
        float z = 0.0f;
    };
    std::optional<Face> face_;
    std::mutex mutex_;
    std::uint64_t main_ = 0;
    std::optional<Move> move_;
    bool skip_ = false;
    bool skip_called_ = false;

public:
    // The last force skip's outcome (story-skip-together): seq counts outcomes; event 0 = no event to skip.
    CoopBoss::SkipResult Last() {
        std::lock_guard lock(mutex_);
        return CoopBoss::SkipResult{skip_seq_.load(std::memory_order_acquire), skip_event_, skip_x0_};
    }

private:
    std::atomic<std::uint32_t> skip_seq_{0};
    std::uint64_t skip_event_ = 0;
    std::uint64_t skip_x0_ = 0;
};

struct Glue {
    bool on = true;
    bool by_scene = true;  // LICHII_COOP_BOSS_MOVE=matrix: never
    bool debug = false;
    std::uint64_t tick_at = 0;  // steady clock, us
    CoopSessionGate::Gate gate;  // the session's end seen before the tick (coop_session_gate.h)
    bool unready_logged_ = true;  // the last state logged: ready
    Readiness readiness;          // boss-copy-b: may our game own the room's boss
    std::uint64_t debug_at = 0;
    Sync sync;
    Mover mover;
    // Boss cutscenes for the area (coop_boss_scenes.h): on where our game's own event requests are seen by name
    // (Hookshot's event request wrap); LICHII_COOP_BOSS_SCENES=0 turns it off (the older rules then move and skip).
    CoopBossScenes::Director scenes;
    bool scenes_on = true;
    bool scenes_live = false;  // logged once
    std::uint64_t requests_cursor = 0;
    std::uint32_t lone_before = 0;  // CoopBossScenes::LoneRooms at the last scenes tick
    std::optional<std::int32_t> max_life;          // set by the hook (SetMaxLife)
    std::atomic<std::int32_t> max_life_from_others{0};   // the maximum another game's pickup gave us (0 none)
    std::optional<std::int32_t> max_life_write;    // for the hook (TakeMaxLifeWrite)
    std::optional<std::int32_t> max_life_cap;      // for the hook (MaxLifeCap)
    std::vector<std::string> wanted;               // events for the live-event requester (TakeWantedEvents)
    // design-boss-door-entry-0142: door events for the requester, each with its starter actor (TakeDoorAsks).
    std::vector<std::pair<std::string, std::uint64_t>> door_asks;
    std::vector<std::string> rush_end_asks;        // build-rush-end-p1-0144: for the requester (TakeRushEndAsks)
    // fix-ganon-p2-starter-0144 P1: events our boss body's performer asks (CoopBossScenes::StarterBody, TakeBodyAsks).
    std::vector<std::pair<std::string, std::string>> body_asks;
    // fix-held-intro-asker-0153: appear settings the room's asker asks (CoopBossScenes::StarterAsker, TakeAskerAsks).
    std::vector<std::pair<std::string, std::array<float, 3>>> asker_asks;
    bool door_by_door = false;                     // LICHII_COOP_BOSS_DOOR_STARTER=door: the door actor starts it
    std::uint64_t door_look_at = 0;                // steady clock, us: the last door look asked
    std::mutex searched_mutex;
    OwnLoads own_loads;                            // our own save loads (present thread)
    std::vector<std::string> searched;             // our boss intro/death read with no name (Sync's intro_here/beaten_here)
    std::vector<std::string> lines;                // chat lines (TakeLines)
    // fix-527-boss phase 1: a boss-room entry waiting for its `entry:` line (kEntryLineAfterUs after it).
    struct RoomEntry {
        std::uint64_t at_us = 0;  // steady clock
        std::string dungeon;
        int room = -1;  // our room index at the entry (TheOurRoom; -1 not known)
        int boss_room = -1;  // CoopBoss::Rooms() index (-1 not known)
        std::string boss;
        CoopObjects::EntryCounts before;
        std::uint32_t scene_loads = 0;
    };
    std::optional<RoomEntry> entry;
    bool link_dead_last = false;  // design-final-intro-late-0153: our Link's life last read in a boss's scene was 0
    std::optional<std::string> entry_scene;  // the last scene seen (scene loads during an entry's wait)
    void EntryLine(const Local& local, std::uint64_t at_us);

    Glue() {
        on = Env("LICHII_COOP_BOSS") != "0";
        scenes_on = Env("LICHII_COOP_BOSS_SCENES") != "0";
        by_scene = Env("LICHII_COOP_BOSS_MOVE") != "matrix";
        // build-sync-net-lanes-0144 P2: boss pull-in's sync switch (coop/net/sync_switches.hpp).
        sync.SetPullIn(coop::net::switch_on(std::getenv("LICHII_COOP_SYNC_BOSS_PULL")));
        const auto d = Env("LICHII_COOP_DEBUG_BOSS");
        debug = !d.empty() && d != "0";
        // design-boss-door-entry-0142, off since boss-door-2: the door's event asked by us led our Link away from the
        // door and held him at a wall, with our Link and with the door as its starter (docs/dungeons-boss.md "Door
        // entry"). The player opens the door himself. LICHII_COOP_BOSS_DOOR=1: our ask again, for a comparison only.
        door_by_door = Env("LICHII_COOP_BOSS_DOOR_STARTER") == "door";
        scenes.SetRoomAsk(Env("LICHII_COOP_BOSS_ROOM_ASK") == "1");  // boss-door-2: off, for a comparison only
        scenes.SetDoorEntry(Env("LICHII_COOP_BOSS_DOOR") == "1", door_by_door ? "door" : "link");
        // build-boss-rooms-0144: a room off (the design's per-room fallback): LICHII_COOP_BOSS_DOOR_OFF=ForestTemple,...
        CoopBossDoor::SetRoomsOff(CoopBossDoor::RoomsOffOf(Env("LICHII_COOP_BOSS_DOOR_OFF")));
        if (on) {
            CoopSvc::AddCaller(kCallerOrder, [this](CoopPuppet::Guest& guest, bool after_call,
                                                    std::uint64_t result, std::uint64_t) {
                return mover.Step(guest, after_call, result);
            });
        }
        LOG_INFO(Core, "coop: boss rooms {}", on ? "shared" : "off (LICHII_COOP_BOSS=0)");
    }

    // The game's scene change, as tools/autotest's warp asks it.
    bool AskScene(Core::System& system, std::uint64_t main, const Room& room) {
        const bool banc = SetScene(system, main, room.scene, room.start);
        LOG_INFO(Core, "coop: boss: asked the scene change to {} at {}: {}", room.scene, room.start,
                 banc ? "set" : "NOT set");
        if (banc) {
            NoteMove(MoveKind::scene);
        }
        return banc;
    }

    static bool SetScene(Core::System& system, std::uint64_t main, std::string_view scene,
                         std::string_view start) {
        CoopHook::EmulatorMemory memory(system.ApplicationMemory(), main);
        // No start: left alone, as tools/autotest's warp does.
        const bool start_ok = start.empty() || coop::host::GameFlags::set_string64_now(
                                                   memory, coop::host::flag_hash("Sequence_ReservedNextStartPosName"),
                                                   start);
        return start_ok && coop::host::GameFlags::set_string64_now(
                               memory, coop::host::flag_hash("Sequence_ReservedNextBanc"), scene);
    }

    bool AskMove(Core::System& system, std::uint64_t main, const Vec& to) {
        CoopHook::EmulatorMemory memory(system.ApplicationMemory(), main);
        coop::host::PlayerReader reader(memory);
        const auto actor = reader.find_player_actor();
        if (!actor) {
            LOG_INFO(Core, "coop: boss: Link's actor not found; not moved");
            return false;
        }
        // fix-form-place-move-0143: every co-op move of our Link comes here (MoveLink, the pulls). While a form is on,
        // the Anchor puts hidden Link back on the form every frame: the forms caller puts the live form there instead
        // (Link follows on it); with no live form yet, Link is moved here as always (CoopEnemyForms::PlaceMoveFor).
        if (CoopEnemyFormsGame::PlaceMove({to.x, to.y, to.z}).move_form) {
            NoteMove(MoveKind::matrix);
            return true;
        }
        mover.WantMove(main, *actor, to);
        return true;
    }

    bool AskFace(Core::System& system, std::uint64_t main, float x, float z) {
        CoopHook::EmulatorMemory memory(system.ApplicationMemory(), main);
        coop::host::PlayerReader reader(memory);
        const auto actor = reader.find_player_actor();
        if (!actor) {
            LOG_INFO(Core, "coop: test face: Link's actor not found; not turned");
            return false;
        }
        mover.WantFace(main, *actor, x, z);
        return true;
    }

    GanonIntro ganon_intro;  // (the hook's frame thread only: Scenes writes it, the hook's frame reads it)
    bool Scenes(Core::System& system, std::uint64_t main, const Local& local, bool event,
                coop::host::Session* session, std::uint64_t now_us);

    void Frame(Core::System& system, std::uint64_t main, const std::optional<std::string>& scene,
               const std::optional<coop::protocol::Vec3>& position, bool event, std::optional<bool> shut_in,
               coop::host::Session* session, std::uint64_t now_us, bool in_menu,
               std::optional<bool> boss_beaten) {
        if (!on) {
            return;
        }
        const auto steady_us = static_cast<std::uint64_t>(
            std::chrono::duration_cast<std::chrono::microseconds>(
                std::chrono::steady_clock::now().time_since_epoch())
                .count());
        const auto step = gate.Next(main != 0 && now_us != 0 && session != nullptr, [&] {
            if (tick_at != 0 && steady_us - tick_at < kTickEveryUs) {
                return false;
            }
            tick_at = steady_us;
            return true;
        });
        if (step == CoopSessionGate::Step::forget) {
            sync.Reset();
            scenes.Reset();
            CoopBossBeaten::TheRecord().ForgetSession();  // out of the session: the server tells us again on a join
            CoopBossBeaten::TheHostAlive().Clear();
            CoopBossScenes::RefusedDeaths().store(0, std::memory_order_release);
            readiness.Reset();
            CoopBossNative::TheTable().SetNotBegun({});
            // boss-guest-kill-end: a death told in the session left must not end a living boss of the next one.
            CoopBossNative::TheTable().SetDying({});
            CoopObjects::SetDyingBosses({});
            max_life_cap.reset();
        }
        if (step == CoopSessionGate::Step::forget || step == CoopSessionGate::Step::idle) {
            ganon_intro = {};  // (kept, it would have its watch skip an event of the game played alone)
        }
        if (step != CoopSessionGate::Step::join && step != CoopSessionGate::Step::run) {
            return;
        }
        Local local;
        local.scene = scene;
        if (position) {
            local.position = Vec{(*position)[0], (*position)[1], (*position)[2]};
        }
        local.event = event;
#ifdef COOP_HOOKSHOT
        local.title = CoopSave::OnTitle();
#endif
        const bool load_out = own_loads.Out(scene.has_value(), steady_us);  // our own save load: as the title
        local.title = local.title || load_out;
        local.shut_in = shut_in;
        local.beaten = boss_beaten;
        // fix-boss-entry-giveup-0143: a given-up pull round starts again once our Link can be moved (Sync::kMovableUs).
        local.movable = !in_menu && MovableVerb(CoopPuppet::OurLinkMainVerb());
        std::uint32_t in_water = 0;
        if (scene && RoomOfScene(*scene) != nullptr) {
            for (const CoopPuppet::Remote& r : CoopPuppet::Collect(session, now_us)) {
                if (r.number < 32 && r.as_vars && r.as_vars->move && CoopBossAim::InWaterBits(r.as_vars->move->bits)) {
                    in_water |= 1u << r.number;
                }
            }
        }
        g_in_water.store(in_water, std::memory_order_relaxed);
        if (scene) {
            if (const Room* room = RoomOfScene(*scene)) {
                local.boss_alive = CoopObjects::LastBossAlive(Bodies(*room));
                local.boss_made = CoopObjects::LastBossMade(AppearBodies(*room));  // row 361
                local.boss_read_dead = CoopObjects::LastBossReadDead(Bodies(*room));
                local.boss_hurt = CoopObjects::LastBossHurt(Bodies(*room));
                // A Game Over here is no boss's death (boss-gameover-b): Link's own Life at 0.
                if (const auto life = CoopObjects::OurLinkLife()) {
                    local.link_dead = *life <= 0;
                }
                // Not ready to own the boss until our game has played its
                // intro: before it our boss is still in its pre-battle phase
                // (Gohma on the ceiling), and as owner it would hold every
                // game's boss there (the eye shut, no fight).
                CoopHook::EmulatorMemory memory(system.ApplicationMemory(), main);
                coop::host::GameFlags flags(memory);
                auto intro = flags.get_bool(coop::host::flag_hash("HavePlayedEvent." + std::string(room->intro)));
                // Our own intro ended here (not skipped): played, though the game sets that flag later or never
                // (Gohma's), else the intro's own owner reads unready and the server hands her away.
                if (sync.OwnIntroPlayed()) {
                    intro = true;
                }
                // boss-copy-b: also ready once our boss left its pre-battle
                // phase here (a late joiner's copy following the fight).
                // Row 244: never while our game plays the intro (sync's phase from its last Tick, 100 ms ago): its
                // boss is the cutscene's, and as owner it held every game that skipped on the intro's boss (King
                // Dodongo in his pit, Gohma in her intro animations). The server then gives the boss to a game in
                // the fight (boss_to_ready); with every game in the intro the owner keeps it, as before.
                const bool in_intro = sync.InIntro(event, now_us);
                // Dodongo-roll-0131 (Arc: King Dodongo rolling in the centre for good, a fight begun while one
                // player came in late): our copy of the boss runs its own because of our event (a late arrival's
                // own intro, skipped, and kAfterEventSteps after it, or any event of ours mid-fight). Its body is
                // the event's, not the fight's, so it is no owner now. InIntro alone said ready the tick our late
                // intro's event fell, while the copy still stood at its appear place with its own AI for 2 s, and
                // a hand-over then (a turn at the owner's attack end) took it as it was: the fight went on from
                // there on every screen. Only a copy's: our own boss in our event is the cutscene rule's (server).
                const bool copy_in_event = CoopBossNative::TheTable().CopyInOwnEvent(Bodies(*room));
                readiness.Visit(sync.Visits());  // fix-boss-gohma-intro-0151: per visit, not per scene
                // fix-gohma-intro-twice-0152: her own Appear still to come here (known only while our game's requests
                // are seen by name).
                const bool appear_due =
                    scenes_on && CoopLiveEvents::TheGameRequests().Live() && scenes.AppearDue(room->index);
                // fix-gohma-one-starter-0152: a copy that runs its own because of our event says nothing of the fight.
                const std::optional<bool> pre_battle =
                    copy_in_event ? std::nullopt : CoopObjects::LastBossPreBattle(Bodies(*room));
                const bool ready =
                    readiness.Step(room->index, intro, pre_battle, in_intro,
                                   CoopObjects::LastBossHurt(Bodies(*room)), appear_due) &&
                    !copy_in_event;
                if (readiness.TakeFoughtNews() && intro.has_value() && !*intro) {
                    LOG_INFO(Core, "coop: boss: our boss left its pre-battle phase or lost life here: ready to own it "
                                   "without our intro");
                }
                std::vector<std::string> unready;
                if (!ready) {
                    for (const auto body : Bodies(*room)) unready.emplace_back(body);
                }
                if (unready.empty() != unready_logged_) {
                    unready_logged_ = unready.empty();
                    LOG_INFO(Core, "coop: boss: {} ({})",
                             unready.empty() ? "ready to own the boss"
                             : in_intro      ? "not ready to own the boss: our game plays its intro now"
                             : copy_in_event ? "not ready to own the boss: our copy of it runs our event"
                             : appear_due && intro.value_or(true)
                                 ? "not ready to own the boss: its own Appear is not played here and it is not hurt"
                                             : "not ready to own the boss: its intro is not played here",
                             room->intro);
                }
                CoopBossNative::TheTable().SetNotBegun(unready);  // (row 189: its wait is no stuck move)
                CoopObjects::SetUnreadyBosses(std::move(unready));
            } else {
                readiness.Reset();  // out of the boss room: her next visit starts over
                CoopBossNative::TheTable().SetNotBegun({});
                CoopObjects::SetUnreadyBosses({});
            }
        }
        local.self = session->with_client([](coop::net::Client& c) { return c.player_number(); });
        if (const Room* room = scene ? RoomOfScene(*scene) : nullptr) {
            local.lone_villain = (CoopBossScenes::LoneRooms().load(std::memory_order_acquire) >> room->index & 1u) != 0;
        }
        local.stage_scene = scenes.StageChangePlaying();  // T1: the sisters' merge is no death
        // Whether Scenes below returns true (its own first check).
        const bool area_rules =
            scenes_on && CoopLiveEvents::TheGameRequests().Live() && !CoopRogueDirector::RunOn();
        local.area_rules = area_rules;
        local.area_skip = scenes.Skipping();
        Actions act = sync.Tick(local, now_us);
        // With the area's rules on (Scenes below returns true then) the older dungeon-wide pull is dropped, so its
        // "moving in (try N)" / "could not move into" lines would tell of a move that never happens (big-run-0115
        // hs-gohma-native: B at the dungeon's entrance, outside the boss's area, logged 5 tries and stayed put).
        for (const auto& line : act.log) {
            if (area_rules && (line.rfind("another player is in the boss room of ", 0) == 0 ||
                               line.rfind("could not move into the boss room of ", 0) == 0)) {
                continue;
            }
            LOG_INFO(Core, "coop: boss: {}", line);
            if (line.rfind("in the boss room of ", 0) == 0) {
                // fix-527-boss phase 1: count what leaves our game in the next 10 s (the entry line).
                RoomEntry e;
                e.at_us = steady_us;
                e.dungeon = line.substr(std::string_view("in the boss room of ").size());
                e.dungeon = e.dungeon.substr(0, e.dungeon.find_first_of(": ("));
                e.room = CoopObjects::TheOurRoom().load();
                if (const Room* room = scene ? RoomOfScene(*scene) : nullptr) {
                    e.boss_room = static_cast<int>(room - CoopBoss::Rooms().data());
                    e.boss = std::string(room->boss);
                    if (e.boss_room >= 0 && e.boss_room < 32) {
                        CoopBossBeaten::TheGivenRooms().fetch_and(~(1u << e.boss_room));
                    }
                }
                e.before = CoopObjects::ReadEntryCounts();
                entry = std::move(e);
            }
        }
        if (entry) {
            if (scene && entry_scene && *scene != *entry_scene) {
                ++entry->scene_loads;
            }
            if (steady_us - entry->at_us >= kEntryLineAfterUs) {
                EntryLine(local, steady_us);
            }
        }
        entry_scene = scene;
        {
            // Gohma's intro is no event the game asks by name (only the door's ShutIn is): the older rules' own
            // reading of our event in the boss room tells the area rules, guarded as a search's find.
            std::lock_guard lock(searched_mutex);
            if (act.intro_here != nullptr) {
                searched.emplace_back(act.intro_here->intro);
            }
            if (act.beaten_here != nullptr) {
                searched.emplace_back(act.beaten_here->outro);
            }
        }
        if (Scenes(system, main, local, event, session, now_us)) {
            // The area's rules move and skip (boss-cutscenes): the older dungeon-wide pull and its "any intro
            // over" skip would move players from anywhere in the dungeon.
            act.pull.reset();
            act.skip_intro = false;
        }
        if (debug && now_us - debug_at >= kDebugEveryUs) {
            debug_at = now_us;
            LOG_INFO(Core, "coop: boss: phase {}, scene {}, at {:.1f} {:.1f} {:.1f}, event {}, shut in {}",
                     PhaseName(sync.phase()), scene.value_or("?"), position ? (*position)[0] : 0.0f,
                     position ? (*position)[1] : 0.0f, position ? (*position)[2] : 0.0f, event,
                     shut_in ? (*shut_in ? "1" : "0") : "-");
        }
        if (act.pull) {
            const Room& room = *act.pull->room;
            bool asked = false;
            if (act.pull->by_event && by_scene && !room.start.empty()) {
                asked = AskScene(system, main, room);
            }
            if (!asked) {
                AskMove(system, main, act.pull->to);
            }
        }
        if (act.skip_intro) {
            mover.WantSkip(main);
        }
        if (!act.send.empty()) {
            session->with_client([&](coop::net::Client& c) {
                for (auto& m : act.send) {
                    const bool sent = c.send(coop::protocol::Message{m});
                    if (debug || m.state != coop::protocol::BossState::in_room) {
                        LOG_INFO(Core, "coop: boss: sent {} for {}{}", static_cast<int>(m.state), m.scene,
                                 sent ? "" : " (not sent)");
                    }
                }
            });
        }
        if (!act.chat.empty()) {  // "<name> took the blue warp" (#50); the chat draws it in the menu's language
            session->with_client([&](coop::net::Client& c) {
                for (auto& line : act.chat) {
                    if (line.player == 0) {  // our own line (fix-boss-entry-giveup-0143: the pull's give-up)
                        lines.push_back(std::move(line.text));
                        continue;
                    }
                    const auto* p = c.find_player(line.player);
                    lines.push_back((p != nullptr ? p->nickname : "player " + std::to_string(line.player)) + " " +
                                    line.text);
                }
                return 0;
            });
        }
    }
};

// Boss cutscenes (coop_boss_scenes.h). True when its rules are the ones in force.
// fix-527-boss phase 1 (design-fix-527-boss section 3): once, 10 s after a boss-room entry, what left our game since.
void Glue::EntryLine(const Local& local, std::uint64_t at_us) {
    const RoomEntry& e = *entry;
    const CoopObjects::EntryCounts now = CoopObjects::ReadEntryCounts();
    const auto kind = static_cast<MoveKind>(last_move_kind.load());
    const std::uint64_t moved_at = last_move_us.load();
    const bool moved = kind != MoveKind::none && moved_at + kEntryMoveBeforeUs >= e.at_us && moved_at <= at_us;
    const char* moved_by = !moved ? "not moved" : kind == MoveKind::matrix ? "matrix" : "scene change";
    const bool given = e.boss_room >= 0 && e.boss_room < 32 &&
                       (CoopBossBeaten::TheGivenRooms().load() & (1u << e.boss_room)) != 0;
    const bool boss_here = !e.boss.empty() && local.boss_alive.value_or(false);
    LOG_INFO(Core,
             "coop: boss: entry: {} room {}: enemies listed before {} now {}; in 10 s: {} away (room change), {} left "
             "for good told, {} gone by an owner's word, {} minions deleted, {} twin spawns deleted, scene loads {}, "
             "moved in by {}, beaten set given {}, boss here {}",
             e.dungeon, e.room, e.before.listed, now.listed, now.away - e.before.away,
             now.left_told - e.before.left_told, now.gone_by_owner - e.before.gone_by_owner,
             now.minions_deleted - e.before.minions_deleted, now.twins_deleted - e.before.twins_deleted,
             e.scene_loads, moved_by, given ? "yes" : "no", boss_here ? e.boss : std::string("none"));
    entry.reset();
}

bool Glue::Scenes(Core::System& system, std::uint64_t main, const Local& local, bool event,
                  coop::host::Session* session, std::uint64_t now_us) {
    auto& requests = CoopLiveEvents::TheGameRequests();
    // design-rogue-bosses B3: in a Trial run nothing of a boss fight's story is shared or played (no intro, death
    // setting, door entry or beaten record): a run's boss (coop_rogue_boss.h) is a wave's enemy, never its room's.
    if (!scenes_on || !requests.Live() || CoopRogueDirector::RunOn()) {
        ganon_intro = {};
        max_life_cap.reset();
        CoopBossNative::TheTable().SetDying({});
        CoopObjects::SetDyingBosses({});
        CoopBossScenes::RefusedDeaths().store(0, std::memory_order_release);  // (no Director: nothing refused)
        CoopBossScenes::HeldAsks().store(0, std::memory_order_release);
        CoopBossScenes::HallFight().store(false, std::memory_order_release);
        std::lock_guard lock(searched_mutex);
        searched.clear();  // nothing takes them: none applied late when the rules come on
        return false;
    }
    if (!scenes_live) {
        scenes_live = true;
        LOG_INFO(Core, "coop: boss: intros and deaths are shared with the boss's area (our game's event requests "
                       "are seen by name)");
    }
    std::vector<CoopBossScenes::Request> ours;
    for (const auto& r : requests.Since(requests_cursor)) {
        if (debug) {
            // Every event the game asked, as the wrap names it (the boss's own may be a setting, not its flow).
            // A refusal once, not at every frame it is asked again (AskLines).
            static CoopBossScenes::AskLines asked;
            if (const auto line = asked.Line(r.name, r.taken, CoopBossScenes::RefuseAsk(r.name) ||
                                                                  CoopLiveEvents::TheSpiritStory().WasRefused(r.name))) {
                LOG_INFO(Core, "coop: boss: {}", *line);
            }
        }
        ours.push_back({r.name, r.taken});
    }
    {
        std::lock_guard lock(searched_mutex);
        for (auto& name : searched) {
            LOG_INFO(Core, "coop: boss: our game runs {} (seen without a request naming it)", name);
            ours.push_back({std::move(name), true, true});
        }
        searched.clear();
    }
    // hv-spirit-all-doors: a lone Villain's refused intro asks are no start of a fight.
    const std::uint32_t lone_now = CoopBossScenes::LoneRooms().load(std::memory_order_acquire);
    CoopBossScenes::DropLoneAsks(ours, lone_now | std::exchange(lone_before, lone_now));
    CoopBossScenes::Local here;
    here.scene = local.scene;
    here.lone_villain = local.lone_villain;
    here.position = local.position;
    here.event = event;
    here.self = local.self;
    here.title = local.title;  // (our own save load too: OwnLoads)
    here.max_life = max_life;
    here.max_life_from_others = max_life && *max_life == max_life_from_others.load();
    // build-boss-ganondorf-end-0144: the scene's boss (a dungeon's boss room, or Ganondorf's / Ganon's death scene:
    // without them boss_ours was never known there and Join played the death flow alone: black for every follower).
    if (const auto sb = local.scene ? CoopBoss::BossOfScene(*local.scene) : std::nullopt) {
        std::span<const std::string_view> bodies = sb->bodies;
        // fix-ganon-first-half-bodies-0153: not "LastBossAlive(later) has a value": it has one on every fresh walk.
        if (!sb->later.empty() && CoopObjects::LastBossLaterIsBoss(sb->bodies, sb->later)) {
            bodies = sb->later;  // Ganon's second half is loaded: it is the boss now
        }
        here.boss_ours = CoopObjects::LastBossOurs(bodies);
        here.boss_alive = CoopObjects::LastBossAlive(bodies);
        // (kept while unread: a Game Over or an event may take our Link off the walk before the boss)
        if (const auto life = CoopObjects::OurLinkLife()) {
            link_dead_last = *life <= 0;
        }
        here.link_dead = link_dead_last;
        if (sb->room != nullptr) {
            here.boss_made = CoopObjects::LastBossMade(sb->appear);  // row 361
            here.boss_away = CoopObjects::LastBossAway(sb->appear);
            here.boss_gone = CoopObjects::LastBossGone(sb->appear);
            if (sb->appear.size() > 1) {
                // fix-twinrova-wipe-catch-up-0153: the sisters appear, the fused Twinrova (Bodies' first) comes later.
                here.boss_later = CoopObjects::LastBossOnWalk(sb->bodies.first(1));
            }
        } else if (!sb->later.empty()) {
            // design-final-intro-late-0153: which of Ganon's halves stands here now. Not LastBossAlive: his first half
            // is deleted at 1 % life, and a boss deleted alive reads alive for the rest of the scene.
            here.boss_later = CoopObjects::LastBossOnWalk(sb->later);
            here.boss_made = !*here.boss_later && CoopObjects::LastBossOnWalk(sb->bodies);
        }
    }
    // fix-boss-end-hold-0144: which rows' boss is on our walk, wherever we are (a stage too).
    for (const auto& room : CoopBoss::Rooms()) {
        if (room.index < 16 && CoopObjects::LastBossOurs(CoopBoss::Bodies(room)).has_value()) {
            here.boss_walked |= static_cast<std::uint16_t>(1u << room.index);
        }
    }
    // fix-twinrova-merge-0144: Koume and Kotake on our walk, in a session only (Solo: nothing set or asked).
    if (session != nullptr) {
        static constexpr std::array<std::string_view, 1> kKotake{"Enemy_DungeonBoss_Kotake"};
        static constexpr std::array<std::string_view, 1> kKoume{"Enemy_DungeonBoss_Koume"};
        static constexpr std::array<std::string_view, 1> kTwinrova{"Enemy_DungeonBoss_Twinrova"};
        const auto kotake_ours = CoopObjects::LastBossOurs(kKotake);
        const auto koume_ours = CoopObjects::LastBossOurs(kKoume);
        const auto dead = [](std::span<const std::string_view> body) {
            return CoopObjects::LastBossAlive(body) == false && CoopObjects::LastBossReadDead(body);
        };
        here.sisters_dead = kotake_ours && koume_ours && dead(kKotake) && dead(kKoume);
        here.sisters_alive = CoopObjects::LastBossAlive(kKotake) == true || CoopObjects::LastBossAlive(kKoume) == true;
        here.sisters_ours = kotake_ours == true || koume_ours == true;
        here.twinrova_walked = CoopObjects::LastBossOurs(kTwinrova).has_value();
        if (kotake_ours || koume_ours) {
            here.sister_body = std::string(kotake_ours == true || !koume_ours ? kKotake[0] : kKoume[0]);
        }
    }
    for (const std::string_view death_scene : {std::string_view("InsideGanonCastle"), std::string_view("FinalBattleField")}) {
        if (const auto sb = CoopBoss::BossOfScene(death_scene);
            sb && sb->row < 16 && CoopObjects::LastBossOurs(CoopBoss::AllBodies(*sb)).has_value()) {
            here.boss_walked |= static_cast<std::uint16_t>(1u << sb->row);
        }
    }
    if (local.scene && scenes.DoorEntry()) {
        for (const auto& room : CoopBoss::Rooms()) {
            const CoopLiveEvents::BossDoor* door = room.scene == *local.scene ? CoopBossDoor::RowFor(room.index) : nullptr;
            if (door == nullptr) {
                continue;
            }
            const std::string_view name = CoopBossDoor::ActorName(room.index);
            if (const auto seen = mover.DoorSeen(name)) {
                here.boss_door = *seen != 0;
            }
            // build-boss-rooms-0144 (design N4): a boss lock's open Bool, read from our game (shared: once the group
            // opened it, our lock removes itself as its room loads).
            if (door->lock != 0) {
                for (const auto& lock : CoopDungeon::LockDoorFlags()) {
                    if (lock.door == door->door) {
                        CoopHook::EmulatorMemory memory(system.ApplicationMemory(), main);
                        here.boss_door_open = coop::host::GameFlags(memory).get_bool(lock.hash);
                        break;
                    }
                }
            }
            if (now_us - door_look_at >= 1'000'000) {  // looked for again each second (doors come with their room)
                door_look_at = now_us;
                mover.WantDoorLook(main, name, Vec{door->x, door->y, door->z});
            }
            break;
        }
    }
    // build-boss-rally-pd: other players in the session (Solo: nothing held), and our round trip for the shared start.
    if (session != nullptr) {
        session->with_client([&](coop::net::Client& c) {
            here.others = c.players().size() > 1;
            if (const auto rtt = c.round_trip_us()) here.rtt_ms = static_cast<std::uint32_t>(*rtt / 1000);
            return 0;
        });
        // boss-fight-reset: who stands past a boss door and who only at it.
        for (const CoopPuppet::Remote& r : CoopPuppet::Collect(session, now_us)) {
            here.others_at.push_back({r.number, r.scene, Vec{r.position[0], r.position[1], r.position[2]}});
        }
    }
    if (here.others) {
        // boss-door-2: read as the requester's drop reads it (coop_hook.cpp, Requester::Expire).
        CoopHook::EmulatorMemory memory(system.ApplicationMemory(), main);
        coop::host::GameFlags flags(memory);
        here.played_asks = CoopBossScenes::PlayedAsks([&](std::string_view n) {
            const auto* held = CoopSceneHold::RowOf(n);
            return flags.get_bool(held ? held->done : CoopEventResult::PlayedHash(n)).value_or(false);
        });
    }
    CoopBossScenes::Actions a = scenes.Tick(here, ours, now_us);
    {
        GanonIntro intro;
        intro.runs = event && scenes.OwnIntroPlaying();
        if (intro.runs) {
            static constexpr std::array<std::string_view, 2> kHim{CoopGanonHelpers::kGanon, CoopGanonHelpers::kGanonSecond};
            const auto made = CoopObjects::LastBossMade(kHim);
            intro.walk_read = made.has_value();
            intro.here = made.value_or(false) || CoopObjects::LastBossOnWalk(kHim);
        }
        ganon_intro = intro;
    }
    // (one death cutscene per game: the event request refuses a played death while we are in its area)
    CoopBossScenes::RefusedDeaths().store(a.refuse_deaths, std::memory_order_release);
    // build-boss-rally-pd: our own boss intro / death asks held for the area's shared start (before any ask below).
    CoopBossScenes::HeldAsks().store(a.hold, std::memory_order_release);
    // hv-spirit-all-doors: Ganondorf has no BOSS_ROOM to say that a Hero is at him.
    const CoopBossScenes::Director::Phase hall = scenes.phase(8);
    CoopBossScenes::HallFight().store(hall != CoopBossScenes::Director::Phase::none &&
                                          hall != CoopBossScenes::Director::Phase::done,
                                      std::memory_order_release);
    // Player report #105 (a black screen after Gohma's death): once her death has begun in any game, our copy is
    // no copy any more; its own game runs its death (the setting we ask it, its warp and its container).
    std::vector<std::string> dying;
    std::vector<std::string> told;  // boss-guest-kill-end: the death told by another's game, our copy still alive
    if (local.scene) {
        for (const auto& room : CoopBoss::Rooms()) {
            // enemies-dying-01111: also where the director's own area is not the room's dungeon scene (the boss
            // rush's DodongoStage: King Dodongo's copy there was never named dying, and B replayed A's killing
            // blow on it ~50 times, run 20261122-092813).
            if (scenes.phase(room.index) >= CoopBossScenes::Director::Phase::outro &&
                (room.scene == *local.scene || scenes.DeathBegunHere(room.index, here))) {
                const auto bodies = CoopBoss::Bodies(room);
                for (const auto body : bodies) dying.emplace_back(body);
                // The body whose death ends the fight only: Koume and Kotake at life 0 are Twinrova's merge, not her
                // death (BossReadDead), so a game still in her first half is not sent into the merge by the end.
                if (scenes.CopyAwaited(room.index)) told.emplace_back(bodies.front());
            }
        }
        // build-boss-ganondorf-end-0144: Ganondorf and Ganon (no room): the same, from their death scenes.
        for (const std::string_view death_scene : {std::string_view("InsideGanonCastle"), std::string_view("FinalBattleField")}) {
            const auto sb = CoopBoss::BossOfScene(death_scene);
            if (sb && scenes.phase(sb->row) >= CoopBossScenes::Director::Phase::outro &&
                (death_scene == *local.scene || scenes.DeathBegunHere(sb->row, here))) {
                for (const auto body : CoopBoss::DyingBodies(*sb, scenes.DeathDue(sb->row))) {
                    dying.emplace_back(body);
                    if (scenes.CopyAwaited(sb->row)) told.emplace_back(body);
                }
            }
        }
    }
    // The table first: it releases the copy's Life step, which would swallow a told body's last life (given once).
    CoopBossNative::TheTable().SetDying(dying);
    CoopObjects::SetDyingBosses(std::move(dying), std::move(told));
    for (const auto& line : a.log) {
        LOG_INFO(Core, "coop: boss: {}", line);
    }
    for (const auto& s : a.let_ask) {  // fix-boss-end-hold-0144: our copy's own end of a death another game started
        CoopBossAsk::TheBook().Allow(s, CoopEvery::NowUs());
    }
    // fix-twinrova-merge-0144 P1: the sister's own merge flag; her own AI asks the merge (a copy's ask let through).
    if (a.merge_flag) {
        CoopBossAsk::TheBook().Allow("SageOfSpirit_BossChange", CoopEvery::NowUs());
        if (CoopBrainState::TheTable().ForceMerge(*a.merge_flag) == 0) {
            LOG_INFO(Core, "coop: boss: {}: not on our boss brain list (gone or loading): merge flag not set",
                     *a.merge_flag);
        }
    }
    // fix-twinrova-merge-0144 P2: the merge through our own sister's performer (never dropped as played).
    if (a.body_ask) {
        CoopBossAsk::TheBook().Allow(a.body_ask->first, CoopEvery::NowUs());
        body_asks.push_back(std::move(*a.body_ask));
    }
    if (a.play) {
        CoopBossAsk::TheBook().Allow(*a.play, CoopEvery::NowUs());  // design-boss-event-flag-0142: our glue's own ask
        // fix-ganon-p2-starter-0144 P1, guest-black-0153: Ganon's settings and the room bosses' deaths by the boss's own
        // performer (their flows wait on its anchor).
        if (const std::string_view body = CoopBossScenes::StarterBody(*a.play); !body.empty()) {
            LOG_INFO(Core, "coop: boss: {}: asked through our {}'s performer (its starter), not by name", *a.play, body);
            body_asks.emplace_back(std::move(*a.play), std::string(body));
        } else if (const auto place = CoopBossScenes::StarterAsker(*a.play)) {
            LOG_INFO(Core, "coop: boss: {}: asked through our room's asker (its starter), not by name", *a.play);
            asker_asks.emplace_back(std::move(*a.play), *place);
        } else {
            wanted.push_back(std::move(*a.play));
        }
    }
    for (const auto& line : a.door_log) {
        if (line.starts_with("guess: ")) {
            LOG_INFO(Core, "coop: boss door guess: {}", std::string_view(line).substr(7));
        } else {
            LOG_INFO(Core, "coop: boss door: {}", line);
        }
    }
    if (a.door_ask) {
        std::uint64_t starter = 0;
        if (door_by_door) {
            for (const auto& room : CoopBoss::Rooms()) {
                if (local.scene && room.scene == *local.scene) {
                    starter = mover.DoorSeen(CoopBossDoor::ActorName(room.index)).value_or(0);
                    break;
                }
            }
        } else {
            CoopHook::EmulatorMemory memory(system.ApplicationMemory(), main);
            starter = coop::host::PlayerReader(memory).find_player_actor().value_or(0);
        }
        if (starter == 0) {
            LOG_INFO(Core, "coop: boss door: {} not asked: no starter actor ({})", *a.door_ask,
                     door_by_door ? "door" : "link");
        } else {
            LOG_INFO(Core, "coop: boss door: asking {} starter {} {:#x}", *a.door_ask, door_by_door ? "door" : "link",
                     starter);
            door_asks.emplace_back(std::move(*a.door_ask), starter);
        }
    }
    if (a.move_to) {
        AskMove(system, main, *a.move_to);
    }
    if (a.skip) {
        mover.WantSkip(main);
    }
    if (a.refill) {
        CoopObjects::AskRefill();   // (another player took the container: our hearts full, as its pickup would)
    }
    if (a.set_max_life) {
        max_life_write = a.set_max_life;
    }
    if (a.max_life_cap != max_life_cap) {
        LOG_INFO(Core, "coop: boss: our maximum life {}", a.max_life_cap
                     ? "may not rise past " + std::to_string(*a.max_life_cap) + " here (the boss's one heart container)"
                     : std::string("cap lifted"));
    }
    max_life_cap = a.max_life_cap;
    session->with_client([&](coop::net::Client& c) {
        for (auto& m : a.send) {
            const coop::protocol::Message msg{m};
            const bool sent = c.send(msg);
            LOG_INFO(Core, "coop: boss: sent cutscene {} of boss {}{}", static_cast<int>(m.kind), m.boss,
                     sent ? "" : " (not sent)");
            if (const auto room = CoopBossBeaten::ProvenDeath(msg)) {
                CoopBossBeaten::TheRecord().Add(*room);  // our game took the death itself (G2)
            }
        }
        for (auto& m : a.claims) {
            const bool sent = c.send(coop::protocol::Message{m});
            LOG_INFO(Core, "coop: boss: heart container claim for boss {}{}", m.boss, sent ? "" : " (not sent)");
        }
        for (auto& line : a.chat) {
            const auto* p = c.find_player(line.player);
            lines.push_back((p != nullptr ? p->nickname : "player " + std::to_string(line.player)) + " " +
                            line.text);
        }
        return 0;
    });
    return true;
}

Glue& TheGlue() {
    static Glue glue;  // kept for the whole run: the cave holds its mover
    return glue;
}

// bsc-watch (design-boss-sync-complete phase 1): how far each boss copy is from its owner (coop_boss_watch.h).
std::mutex watch_mutex;
CoopBossWatch::Watch& TheWatch() {
    static CoopBossWatch::Watch watch;
    return watch;
}

// design-boss-target-steer-0142 phase 0 (proof N1-N3): the bosses we own in the newest walk (Watch below), read each
// calc frame by AimFrame; the aim watch's tallies (coop_boss_watch.h AimWatch). One mutex for both.
std::mutex aim_mutex;
std::vector<std::pair<std::uint64_t, std::string>> aim_bosses;  // (actor, name) of our bosses and own-owner parts
std::vector<std::pair<std::uint64_t, std::string>> aim_copies;  // phase 1: (actor, name) of the copies of others' bosses
// design-boss-owner-model-0144 phase 1b: each boss of ours, its animation + brain verb + life as one sign (Keeper::Seen).
std::map<std::uint64_t, std::uint64_t> aim_signs;
// larvae-targets: the small enemies of a boss's fight shared out among the players (CoopBossAim::SharedHelper).
std::vector<std::pair<std::uint64_t, std::string>> aim_helpers, aim_helper_copies;  // ours; others'
// fix-boss-owner-fight-0151: each boss of ours, its own attack sequence (CoopBossWatch::Read::attacking; TargetGate).
std::map<std::uint64_t, std::optional<bool>> aim_attacks;
std::atomic<bool> aim_forget{false};  // ForgetFights (present thread) asks Steer (calc thread) to forget its picks
bool aim_event = false;  // design-boss-twinrova-ganondorf-0144 G1: an event runs (no refill in it)
CoopBossWatch::AimWatch& TheAimWatch() {
    static CoopBossWatch::AimWatch watch;
    return watch;
}
CoopBossWatch::UpdateWatch& TheUpdateWatch() {
    static CoopBossWatch::UpdateWatch watch;
    return watch;
}
// design-boss-target-steer-0142 phase 1: the owner's pick per steered boss (calc thread only).
CoopBossAim::Policy& TheAimPolicy() {
    static CoopBossAim::Policy policy;
    return policy;
}
// larvae-targets: who each small enemy of the fight goes at (calc thread only).
// A line's count so far: the bosses' together, each kind of small enemy its own (run NEXT268: Gohma's larvae used up the
// first lines, so King Dodongo's babies had none).
using LineCounts = std::map<std::string, std::uint32_t, std::less<>>;
std::uint32_t& LinesOf(LineCounts& counts, const std::string& actor) {
    return counts[CoopBossAim::SharedHelper(actor) ? actor : std::string()];
}
CoopBossAim::HelperShare& TheHelperShare() {
    static CoopBossAim::HelperShare share;
    return share;
}
// design-boss-owner-model-0144 phase 1b: every steered boss keeps someone to go at (calc thread only).
CoopBossAim::Keeper& TheAimKeeper() {
    static CoopBossAim::Keeper keeper;
    return keeper;
}
// design-boss-twinrova-ganondorf-0144 G1: an empty slot 0 gets a player back (calc thread only).
// fix-phantom-target-set-r7-0152: an ask's player number for our own Link (a copy's side has its owner's numbers).
constexpr std::uint8_t kAskLink = 0xff;
CoopBossAim::Refiller& TheRefiller() {
    static CoopBossAim::Refiller refiller;
    return refiller;
}
// fix-king-dodongo-bomb-eaten-0152: the same steps for King Dodongo's bomb slot (coop_weak_point.h "his bomb slot";
// calc thread only), and whether the call AimFrame returned last was its step (AimCallDone's answer goes there).
CoopBossAim::Refiller& TheMouthRefiller() {
    static CoopBossAim::Refiller refiller(true);  // the copy call, as his fix was seen working
    return refiller;
}
bool g_mouth_call = false;

// design-boss-rally-0151 P-C: whom a boss with a ball rally goes at between its balls (calc thread only).
CoopBossRally::FirstPick& TheFirstPick() {
    static CoopBossRally::FirstPick pick;
    return pick;
}
// The random number of a rally pick.
std::uint32_t RallyRandom() {
    static std::mt19937 random{std::random_device{}()};
    return random();
}

// design-boss-darklink-morpha-0144 C1: Morpha's pick changes only between attacks (calc thread only).
CoopBossAim::PickTurns& TheAimTurns() {
    static CoopBossAim::PickTurns turns;
    return turns;
}
CoopBossAim::AttackHold& TheAimHold() {
    static CoopBossAim::AttackHold hold;
    return hold;
}

// fix-boss-owner-fight-0151: slot 0 is written only between a boss's attacks and never against the game's own
// choice of the moment (calc thread only).
CoopBossAim::TargetGate& TheAimGate() {
    static CoopBossAim::TargetGate gate;
    return gate;
}

// bsc-scenes-ledger: the fight of our scene, as BOSS_SCENE's boss index: its dungeon boss room's, else Ganondorf's or
// Ganon's death scene (CoopBossBeaten::DeathScene).
std::optional<std::uint8_t> FightOfScene(const std::optional<std::string>& scene) {
    if (!scene) return std::nullopt;
    for (const auto& room : CoopBoss::Rooms()) {
        if (room.scene == *scene) return room.index;
    }
    for (const std::uint8_t b : {std::uint8_t{8}, std::uint8_t{9}}) {
        if (CoopBossBeaten::DeathScene(b) == std::optional<std::string_view>(*scene)) return b;
    }
    return std::nullopt;
}

// One step per new walk (none in solo: no walk is shared there), with each copy's brain verbs from the native table.
void Watch(bool event_running, const std::optional<std::string>& scene) {
    auto walk = CoopObjects::TakeBossWatch();
    if (!walk) {
        return;
    }
    if (!walk->reads.empty()) {
        for (const auto& v : CoopBossNative::TheTable().CopyBrainVerbs()) {
            for (auto& r : walk->reads) {
                if (r.key == v.actor) {
                    r.verb_ours = v.ours;
                    r.verb_owner = v.owner;
                    r.verb_put_backs = v.put_backs;
                }
            }
        }
    }
    CoopBossRings::NoteWalk(walk->reads, scene);
    // bsc-scenes-ledger: each fight's intro / death as our game ran them, and its end here (the end line's fields).
    const auto fight = FightOfScene(scene);
    for (auto& r : walk->reads) {
        r.fight = fight;
    }
    std::array<CoopBossWatch::Scenes, CoopBossScenes::kBossCount> scenes{};
    const auto beaten = CoopBossBeaten::TheRecord().Rooms();
    for (std::size_t i = 0; i < scenes.size(); ++i) {
        const auto b = static_cast<std::uint8_t>(i);
        scenes[i].intro = TheGlue().scenes.IntroRan(b);
        scenes[i].outro = TheGlue().scenes.OutroRan(b);
        scenes[i].death_begun = TheGlue().scenes.DeathBegun(b);  // bsc-scenes-fix-close-0144
        scenes[i].late = TheGlue().scenes.Late(b);
        scenes[i].beaten = i < 8 ? TheGlue().sync.Defeated(b)
                                 : std::find(beaten.begin(), beaten.end(), b) != beaten.end();
    }
    {
        // design-boss-target-steer-0142 phase 0: the bosses (and own-owner parts) this game owns, alive: AimFrame's.
        std::vector<std::pair<std::uint64_t, std::string>> ours, theirs;
        std::map<std::uint64_t, std::uint64_t> signs;
        std::map<std::uint64_t, std::optional<bool>> attacks;
        std::uint32_t runners = 0;
        std::vector<std::pair<std::uint64_t, std::string>> helpers, helper_copies;  // larvae-targets
        for (const auto& r : walk->helpers) {
            if (r.copy) {
                helper_copies.emplace_back(r.key, r.actor);
            } else if (r.owner != 0) {
                helpers.emplace_back(r.key, r.actor);
                attacks[r.key] = r.attacking;
            }
        }
        for (const auto& r : walk->reads) {
            if (r.actor == CoopBossAim::kMorphaTentacle && !r.dead && r.owner != 0 && r.owner < 32) {
                runners |= 1u << r.owner;
            }
            if (!r.copy && r.owner != 0 && !r.dead) {
                ours.emplace_back(r.key, r.actor);
                attacks[r.key] = CoopBossAim::AttackNow(r.actor, r.attacking, r.own_attack);
                // phase 1b: any change of these is the boss acting (Keeper's idle test).
                signs[r.key] = std::hash<std::string>{}(r.anim_ours.value_or("") + "|" +
                                                        std::to_string(r.verb_ours.value_or(-1)) + "|" +
                                                        std::to_string(r.life_ours.value_or(-1)));
            }
            if (r.copy && !r.dead) theirs.emplace_back(r.key, r.actor);  // phase 1: copies face the owner's pick
        }
        g_tentacle_runners.store(runners, std::memory_order_relaxed);
        std::lock_guard aim_lock(aim_mutex);
        aim_bosses = std::move(ours);
        aim_copies = std::move(theirs);
        aim_helpers = std::move(helpers);
        aim_helper_copies = std::move(helper_copies);
        aim_signs = std::move(signs);
        aim_attacks = std::move(attacks);
        aim_event = event_running;  // G1
    }
    if (CoopBossAsk::On()) {
        // design-boss-event-flag-0142 P1: every walked boss, dead ones too (a dead boss asks its death), for the gate.
        std::vector<CoopBossAsk::Boss> all;
        for (const auto& r : walk->reads) {
            all.push_back(CoopBossAsk::Boss{r.key, r.actor, r.copy, r.dead});
        }
        CoopBossAsk::TheBook().Publish(all, CoopEvery::NowUs());
    }
    std::lock_guard lock(watch_mutex);
    for (const auto& line : TheWatch().Step(walk->at_us, event_running, walk->reads, scenes)) {
        LOG_INFO(Core, "coop: {}", line);
    }
}

// design-boss-event-flag-0142 phase 0: each boss's ask flag changes (CoopBrainState::Table) with the event requests
// our game made after them (the wrap's names), one "boss ask:" line per rise (coop_boss_watch.h Asks). No session (Solo,
// co-op idle): nothing read, every rise dropped.
CoopBossWatch::Asks& TheAsks() {
    static CoopBossWatch::Asks asks;
    return asks;
}
std::uint64_t asks_cursor = 0;

// fix-gohma-host-no-drop-scene-0152: what our game owes of this copy's own Appear (Director::AppearOwed), only while our
// game's requests are seen by name (else a taken Appear is not known, and it could play twice).
CoopBossScenes::Director::Owed AppearOwed(const std::string& actor, bool event_running) {
    if (!TheGlue().scenes_on || !CoopLiveEvents::TheGameRequests().Live()) return {};
    for (const auto& room : CoopBoss::Rooms()) {
        const auto bodies = Bodies(room);
        if (std::find(bodies.begin(), bodies.end(), actor) == bodies.end()) continue;
        return TheGlue().scenes.AppearOwed(room.index, event_running, CoopObjects::LastBossHurt(bodies) == true);
    }
    return {};
}

void Asks(bool session, bool event_running) {
    if (!session) {
        std::lock_guard lock(watch_mutex);
        TheAsks().Forget();
        CoopBossAsk::TheBook().Forget();  // design-boss-event-flag-0142 P1: Solo: no copy listed, the gate passes all
        for (const auto& line : CoopBossAsk::TheBook().TakeLines()) {  // (the waits the session's end cut short)
            LOG_INFO(Core, "coop: {}", line);
        }
        return;
    }
    const auto changes = CoopBrainState::TheTable().TakeAskRises();
    auto requests = CoopLiveEvents::TheGameRequests().Since(asks_cursor);
    const std::uint64_t now_us = CoopEvery::NowUs();  // steady, as the watch's: the line's times are lengths
    if (CoopBossAsk::On()) {
        // design-boss-event-flag-0142 P1: an owner's rise goes out in its boss's samples; a copy's is noted (no force).
        for (const auto& c : changes) {
            if (!c.up) continue;
            if (c.copy) {
                CoopBossAsk::TheBook().CopyRose(c.actor, now_us);
            } else {
                CoopBossAsk::TheBook().OwnerRose(c.actor, now_us);
            }
        }
        for (const auto& room : CoopBoss::Rooms()) {  // (before Due: what AppearOwed judges by)
            const auto pre_battle = CoopObjects::LastBossPreBattle(Bodies(room));
            const bool own_event = pre_battle && CoopBossNative::TheTable().CopyInOwnEvent(Bodies(room));
            TheGlue().scenes.NoteWait(room.index, pre_battle, own_event, now_us);
            TheGlue().scenes.NoteOwnerShows(room.index, CoopObjects::LastBossOwnerShows(Bodies(room)));
        }
        using Owed = CoopBossScenes::Director::Owed;
        // fix-gohma-no-drop-0152: her Appear is owed to the fight. Our own boss out of her wait, unhurt, with no Appear
        // taken here: asked through her own performer, every frame until our game takes it (then it is not due).
        if (TheGlue().scenes_on && CoopLiveEvents::TheGameRequests().Live()) {
            static bool owed_said = false;
            bool owed_now = false;
            for (const auto& room : CoopBoss::Rooms()) {
                const auto bodies = Bodies(room);
                if (bodies.empty()) continue;
                const Owed owed = TheGlue().scenes.AppearOwedOurs(room.index, event_running,
                                                                  CoopObjects::LastBossHurt(bodies) == true);
                if (owed.what != Owed::What::ask) continue;
                owed_now = true;
                if (!owed_said) {
                    LOG_INFO(Core, "coop: boss ask: {} (ours): out of her wait, unhurt, and her {} was never taken in "
                             "this fight: asked through her own performer (fix-gohma-no-drop-0152)",
                             bodies.front(), owed.setting);
                }
                TheGlue().body_asks.emplace_back(std::string(owed.setting), std::string(bodies.front()));
            }
            owed_said = owed_now;
        }
        // Its owner asked and our copy did not within 1.5 s: its own flag is set (its own AI asks the scene).
        const auto can = [event_running](const CoopBossAsk::Boss& b) {
            return AppearOwed(b.actor, event_running).what != Owed::What::wait;
        };
        for (const auto& b : CoopBossAsk::TheBook().Due(now_us, can)) {
            // Her Appear: asked through our copy's own performer, as her own AI asks it. (The flag below is on the ask
            // module's own blackboard, not found on the boss's: no log has a rise of it read, so none was ever set.)
            // The gate lets it through as the copy's request of this ask, once.
            if (const Owed owed = AppearOwed(b.actor, event_running); owed.what == Owed::What::ask) {
                LOG_INFO(Core, "coop: boss ask: {} (copy): its owner's game began {} and our copy did not ask it: asked "
                         "through our copy", b.actor, owed.setting);
                TheGlue().body_asks.emplace_back(std::string(owed.setting), b.actor);
                continue;
            }
            static bool guessed = false;
            if (!std::exchange(guessed, true)) {
                LOG_INFO(Core, "coop: boss ask guess: setting a copy's IsRequestEvent from outside starts its own "
                         "request (N1); confirmed by 'IsRequestEvent 0->1 copy' + 'let through (owner asked)' after a "
                         "'set by us' note, overturned by the flag set and no request of its scenes (then "
                         "LICHII_COOP_BOSS_ASK=0 and the held copy is let through at 90 s)");
            }
            const bool set = CoopBrainState::TheTable().ForceAsk(b.key);
            LOG_INFO(Core, "coop: boss ask: {} (copy): its owner asked 1.5 s ago and it did not: {}", b.actor,
                     set ? "its IsRequestEvent is set" : "no ask key found (not set)");
        }
        CoopBossAsk::TheBook().Step(now_us);
        for (const auto& line : CoopBossAsk::TheBook().TakeLines()) {
            LOG_INFO(Core, "coop: {}", line);
        }
    }
    std::lock_guard lock(watch_mutex);
    CoopBossWatch::Asks& asks = TheAsks();
    for (const auto& c : changes) {
        if (c.up) {
            asks.Rise(now_us, c.actor, c.name, c.copy, c.owner);
        } else {
            asks.Fall(now_us, c.actor);
        }
    }
    if (asks.Pending() != 0) {
        for (const auto& r : requests) {
            asks.Request(now_us, r.name, r.taken);
        }
    }
    for (const auto& line : asks.Step(now_us)) {
        LOG_INFO(Core, "coop: {}", line);
    }
}

// build-rush-end-p1-0144 (design-rush-no-end-0144 P1): a boss rush stage's end our game did not ask itself after
// its boss died (coop_rush_end.h). Its own cursor on our game's requests; runs with the boss cutscenes off too (not
// Glue::Scenes), never without a session (Solo, co-op idle) nor in a Trial run.
CoopRushEnd::RushEnd rush_end;
std::uint64_t rush_end_cursor = 0;

void RushEndStep(bool session, const std::optional<std::string>& scene) {
    auto& requests = CoopLiveEvents::TheGameRequests();
    CoopRushEnd::In in;
    in.scene = scene;
    in.session = session && requests.Live();
    in.trial = CoopRogueDirector::RunOn();
    for (const auto& r : requests.Since(rush_end_cursor)) {
        in.game_asks.emplace_back(std::string(r.name), r.taken);
    }
    if (in.session && in.scene && CoopRushEnd::RowOf(*in.scene) != nullptr) {
        const auto boss = CoopBossNative::TheTable().MirrorBoss();
        in.here = boss.here;
        in.dead = boss.dead;
    }
    in.now_us = CoopEvery::NowUs();
    CoopRushEnd::Out out = rush_end.Step(in);
    for (const auto& line : out.log) {
        LOG_INFO(Core, "coop: {}", line);
    }
    if (out.ask) {
        TheGlue().rush_end_asks.push_back(std::move(*out.ask));
    }
}

} // namespace

void Frame(Core::System& system, std::uint64_t main_base, const std::optional<std::string>& scene,
           const std::optional<coop::protocol::Vec3>& position, bool event_running, std::optional<bool> shut_in,
           coop::host::Session* session, std::uint64_t server_now_us, bool in_menu,
           std::optional<bool> boss_beaten) {
    // Native boss sync: during our event a copy boss runs its own changes (the intro's, the death's; boss-fix).
    // design-pause-run-v2 phase 3 (appendix D2.3), per actor since fix-enemy-group-glitch-0144: an actor whose pause
    // the event run's gate refused (the game runs it on: a sign, Navi, a text, a door or another player's event while
    // the fight goes on) stays on its owner's changes, and an owner of it goes on sending. Before, one actor the event
    // held (the event's own cast, one far off) gave every enemy of a big fight its own AI for the event and about 2 s
    // after it, eased back to its owner's place at the end, and stopped every owner's verbs: the group glitched at
    // every event of any player. None refused (solo, option off, the emulator, the intro, the death): as before.
    const bool boss_event = main_base != 0 && event_running;
    CoopBossNative::TheTable().SetEvent(
        boss_event, [](std::uint64_t actor) { return CoopEventRefused::TheSet().Has(actor); });
    TheGlue().Frame(system, main_base, scene, position, event_running, shut_in, session, server_now_us, in_menu,
                    boss_beaten);
    // fix-twinrova-reenter-charge-0152: a shield cycle our down or our death cut does not answer for the fight (a death
    // with no down: "down but not out" off, or a bottled fairy). As the others judge us: status dead. Solo: never.
    const auto our_life = session != nullptr ? CoopObjects::OurLinkLife() : std::nullopt;
    CoopBossShield::TheOwn().SetDown(CoopDbno::OurLinkState() != CoopDbno::State::up || (our_life && *our_life <= 0));
    Watch(event_running, scene);
    Asks(session != nullptr, event_running);
    RushEndStep(session != nullptr, scene);
    if (const auto line = CoopBossSisters::Step(
            CoopBossOrders::TheTable(), CoopBossNative::TheTable(), CoopBrainState::TheTable(),
            session == nullptr || event_running || in_menu || CoopDbno::OurState() != CoopDbno::State::up ||
                CoopBossShield::TheFight().Held() != 0,
            position)) {
        LOG_INFO(Core, "coop: {}", *line);
    }
}

namespace {
// design-boss-target-steer-0142 phase 1: LICHII_COOP_BOSS_AIM=0 turns steering off (the watch lines stay).
bool AimOn() {
    static const bool on = Env("LICHII_COOP_BOSS_AIM") != "0";
    return on;
}

std::optional<coop::protocol::Vec3> PlaceOf(CoopPuppet::Guest& guest, std::uint64_t actor) {
    coop::protocol::Vec3 at{};
    if (actor == 0 || !guest.Read(actor + CoopBossAim::kActorPosition, at.data(), sizeof at)) return std::nullopt;
    if (!std::isfinite(at[0]) || !std::isfinite(at[1]) || !std::isfinite(at[2])) return std::nullopt;
    return at;
}

// The guesses of phase 1 (owner 12-08's guess rule): each said once, with the line that confirms or overturns it.
void SayGuesses() {
    static bool said = false;
    if (std::exchange(said, true)) return;
    LOG_INFO(Core, "coop: boss aim guess: slot 0's actor is put by the game's ActorLink::Set on slot+0x08 (main+0x2bc440, "
             "as our lock-on's), only while the slot holds an actor (kind 2); confirmed by the next 'boss aim:' line "
             "naming 'copy Pn' with sets= under 4 a second, overturned by 'put back' lines every second or no 'copy Pn'");
    LOG_INFO(Core, "coop: boss aim guess: her claw's contact hits the real-Player copy's own body (N2); confirmed by "
             "'boss aim: ... hit Pn's real-Player copy', overturned by none in a fight whose lines name 'copy Pn'");
    LOG_INFO(Core, "coop: boss aim guess: a hit's Life-step sum is quarter hearts; confirmed when the hit player's "
             "'we take N quarters' matches the hearts lost, overturned by a mismatch");
    LOG_INFO(Core, "coop: boss aim guess: Ganon's second half (a plain part) has its own Target slot 0 and is in the "
             "walk's owned reads; confirmed by a 'boss aim: Enemy_DungeonBoss_Ganon_SecondHalfBattle slot 0 set' line, "
             "overturned by none in his second half while two players fight him");
    LOG_INFO(Core, "coop: boss aim guess: Barinade's beam aims at her own Target slot 0 (verb TargetSlot 0, "
             "fix-boss-sync-sh2-aim), so it follows the pick on every screen; confirmed by her 'slot 0 set to Pn's copy' "
             "lines while the beam sweeps to that player on both screens, overturned by a beam still at our Link");
    LOG_INFO(Core, "coop: boss aim guess: a hit of Barinade's beam (each game's own lasting beam) names the beam actor, "
             "not her, as its attacker, so it is not sent on (the hit player's own beam hits them); confirmed by no "
             "'our boss hit Pn' line for her beam, overturned by one (then the player loses hearts twice)");
    LOG_INFO(Core, "coop: boss aim guess: phase 1b's bosses (Phantom Ganon, Ganondorf, Bongo Bongo's body, the mid-bosses "
             "of kSteeredAllBosses) take slot 0 as the first six do; confirmed by their 'goes at Pn' + 'slot 0 set' "
             "lines and their swings at that player's copy, overturned by 'put back' every second or no attack at a copy");
    LOG_INFO(Core, "coop: boss aim guess: the boss's area is {} m around it, hysteresis {} m; overturned by a "
             "'goes at' line naming a player outside the room", CoopBossAim::kAreaM, CoopBossAim::kHysteresisM);
}

// design-boss-owner-model-0144 phase 1b: a boss of ours that is not steered says why, once per boss actor.
void SayNotSteered(std::uint64_t key, std::string_view actor) {
    static std::vector<std::uint64_t> said;
    if (std::find(said.begin(), said.end(), key) != said.end()) return;
    if (said.size() >= 64) said.clear();
    said.push_back(key);
    if (const auto why = CoopBossAim::NotSteeredWhy(actor)) {
        LOG_INFO(Core, "coop: boss aim: {} not steered (N4 failed: {}): one owner, it goes at the owner's Link", actor,
                 *why);
    } else if (CoopBossAim::Steered(actor, true)) {
        LOG_INFO(Core, "coop: boss aim: {} not steered (boss_steer_all off: LICHII_COOP_BOSS_STEER_ALL=0)", actor);
    } else {
        LOG_INFO(Core, "coop: boss aim: {} not steered (in no steer list)", actor);
    }
}

struct SetCount {
    std::uint64_t window = 0;
    std::uint32_t sets = 0;
    std::uint32_t put_back = 0;  // sets while slot 0 named another actor than the last we put (the game's own write)
    std::uint64_t last_put = 0;
};
std::map<std::uint64_t, SetCount>& SetCounts() {
    static std::map<std::uint64_t, SetCount> counts;
    return counts;
}

// Set by ForgetFights (another thread); taken by the next Steer (calc thread), the only user of TheRefiller.
std::atomic<bool> g_forget_refill{false};

// fix-crash-gohma-fight-update-0152: `actor`, or 0 when it no longer is that actor (coop_actor_live.h). The dresser's word
// (NativeDressedActor), our Link's (OurLinkActor, up to 1.5 s old) and the bosses' (the last walk's) all outlive a scene:
// after a save load they may name deleted actors, and the game's ActorLink::Set takes any address. `player` 0: our Link.
std::uint64_t LiveCopy(CoopPuppet::Guest& guest, std::uint64_t actor, std::uint8_t player) {
    if (actor == 0 || CoopActorLive::LiveIn(guest, actor)) return actor;
    static std::array<std::uint64_t, coop::protocol::kMaxPlayers + 1> said{};
    static std::uint32_t lines = 0;
    if (player < said.size() && std::exchange(said[player], actor) != actor && (++lines <= 16 || lines % 100 == 0)) {
        LOG_INFO(Core, "coop: boss aim: {} is gone (its record names it no more): no boss is set at it",
                 player == 0 ? std::string("our Link") : "P" + std::to_string(player) + "'s copy");
    }
    return 0;
}

// fix-morpha-stuck-0153: `actor` swims as the game's QueryTargetIsSwim reads it (main+0x507be0, attribute 14: its five
// action verbs' bits OR-ed). Not read: false. `main_verb`: its main verb, for the log.
bool SwimsForTheGame(CoopPuppet::Guest& guest, std::uint64_t actor, std::int32_t& main_verb) {
    namespace ba = CoopBossNative::addr;
    const auto read = [&guest](std::uint64_t at, auto& out) { return guest.Read(at, &out, sizeof out); };
    std::uint64_t parts = 0, bsa = 0, bits = 0;
    main_verb = -1;
    if (actor == 0 || !read(actor + ba::kActorComponents, parts) || parts == 0 ||
        !read(parts + ba::kComponentBsa, bsa) || bsa == 0) {
        return false;
    }
    for (std::size_t i = 0; i < ba::kBsaActionSlots; ++i) {
        std::int32_t verb = -1;
        std::uint64_t word = 0;
        if (!read(ba::ActionVerbAt(bsa, i), verb) || !read(ba::ActionAttributesAt(bsa, verb), word)) return false;
        if (i == 0) main_verb = verb;
        bits |= word;
    }
    return ba::IsSwim(bits);
}

// bongo-poison-idle: what the body of a boss with a stage does in this frame, by its action verbs' own attributes (no
// memory of a reaction, as attacks has). Not read: neither.
CoopBossAim::PickTurns::Wait StageWaitOf(CoopPuppet::Guest& guest, std::uint64_t actor) {
    namespace ba = CoopBossNative::addr;
    const auto read = [&guest](std::uint64_t at, auto& out) { return guest.Read(at, &out, sizeof out); };
    std::uint64_t parts = 0, bsa = 0, bits = 0;
    std::int32_t main_verb = -1;
    if (actor == 0 || !read(actor + ba::kActorComponents, parts) || parts == 0 ||
        !read(parts + ba::kComponentBsa, bsa) || bsa == 0) {
        return {};
    }
    for (std::size_t i = 0; i < ba::kBsaActionSlots; ++i) {
        std::int32_t verb = -1;
        std::uint64_t word = 0;
        if (!read(ba::ActionVerbAt(bsa, i), verb) || !read(ba::ActionAttributesAt(bsa, verb), word)) return {};
        if (i == 0) main_verb = verb;
        bits |= word;
    }
    CoopBossAim::PickTurns::Wait w;
    w.own_attack = (bits & ba::kAttributeAttack) != 0;
    w.waiting = main_verb == CoopBossAim::kStageWaitVerb && !ba::IsAttack(bits);
    return w;
}

CoopBossAim::TakenWatch& TheTakenWatch() {  // A253 (calc thread only)
    static CoopBossAim::TakenWatch watch;
    return watch;
}

// fair-aggro: the owner's points per scored boss (calc thread only, as the policy).
CoopBossAim::Aggro& TheAggro() {
    static CoopBossAim::Aggro a;
    return a;
}

// fair-aggro: a scored boss's points into `mood`, and who cannot stand up to it now out of `candidates`. Nothing is
// changed while nobody else fits: one player's fight is as before. One line at each attack's start: at whom, the points.
void ScoreAggro(CoopPuppet::Guest& guest, const CoopBossWatch::AimRead& r, const coop::protocol::Vec3& boss_at,
                std::uint64_t now_us, std::optional<bool> attacking, std::optional<std::uint8_t> held,
                std::vector<CoopBossAim::Candidate>& candidates, CoopBossAim::Mood& mood) {
    const auto fits = [&boss_at](const CoopBossAim::Candidate& c) {
        return c.ok && CoopBossAim::Distance(c.at, boss_at) <= CoopBossAim::kAreaM;
    };
    std::vector<CoopBossAim::Aggro::Player> players;
    std::uint32_t helpless = 0;
    for (const auto& c : candidates) {
        if (!fits(c) || c.player >= 32) continue;
        const auto stance = CoopPuppet::FightStanceOf(c.player);
        const bool ours_out = c.player == 0 && (CoopDbno::OurState() != CoopDbno::State::up ||
                                                CoopLiftPlayerGame::Carried());
        if (stance.helpless || ours_out) {
            helpless |= 1u << c.player;
        } else {
            players.push_back({c.player, c.at, stance.facing, stance.guarding});
        }
    }
    if (!players.empty()) {
        for (auto& c : candidates) {
            if (c.player < 32 && (helpless >> c.player & 1u) != 0) c.ok = false;
        }
    }
    std::optional<CoopBossAim::Facing> facing;
    std::array<float, 9> rows{};
    if (guest.Read(r.key + kActorRotation, rows.data(), sizeof rows)) facing = CoopBossAim::Facing{rows[2], rows[8]};
    const auto points = TheAggro().See(r.key, now_us, boss_at, facing, players, mood);
    if (players.size() < 2) return;
    mood.points = points;
    static std::map<std::uint64_t, bool> was_attacking;
    static std::uint32_t said = 0;
    if (was_attacking.size() > 64) was_attacking.clear();
    const bool now = attacking.value_or(false);
    if (std::exchange(was_attacking[r.key], now) || !now || (++said > 200 && said % 50 != 0)) return;
    const auto name = [](std::uint8_t p) { return p == 0 ? std::string("our Link") : "P" + std::to_string(p); };
    std::string line;
    for (const auto& p : players) line += fmt::format(" {} {:.1f}", name(p.player), points[p.player]);
    LOG_INFO(Core, "coop: boss aim: {} attacks {} (points:{})", r.actor,
             held ? name(*held) : std::string("its own target"), line);
}

// One frame of steering: the owner's picks and hits, the copies' facing. At most one ActorLink::Set this frame.
std::optional<CoopPuppet::Call> Steer(CoopPuppet::Guest& guest, std::uint64_t main_base, std::uint64_t link,
                                      const std::vector<CoopBossWatch::AimRead>& reads,
                                      const std::vector<CoopBossWatch::AimRead>& helper_reads,
                                      const std::vector<CoopBossWatch::AimRead>& copy_reads,
                                      const std::vector<CoopBossWatch::AimBody>& bodies,
                                      const std::vector<CoopBossWatch::AimContact>& contacts,
                                      const std::map<std::uint64_t, std::uint64_t>& slot_links,
                                      const std::map<std::uint64_t, std::uint64_t>& signs,
                                      std::map<std::uint64_t, std::optional<bool>> attacks,
                                      const std::vector<CoopBossWatch::AimRead>& taken,
                                      const std::vector<std::uint64_t>& handed_over,
                                      const std::vector<std::uint64_t>& fighting) {
    CoopBossAim::TakenWatch& taken_watch = TheTakenWatch();
    if (g_forget_refill.exchange(false)) {
        TheRefiller().Forget();
        TheMouthRefiller().Forget();
    }
    if (aim_forget.exchange(false, std::memory_order_acq_rel)) {
        TheAimPolicy().Forget();  // phase 1
        TheHelperShare().Forget();  // larvae-targets
        CoopTargetHold::TheTable().Clear();
        taken_watch.Forget();
        CoopBossAim::TheWokenBy().Forget();
        TheFirstPick().Forget();
        TheAimKeeper().Forget();  // design-boss-owner-model-0144 phase 1b
        TheAimTurns().Forget();   // bongo-poison-idle
        TheAimHold().Forget();    // design-boss-darklink-morpha-0144 C1
        TheAimGate().Forget();    // fix-boss-owner-fight-0151
        TheAggro().Forget();      // fair-aggro
    }
    const std::uint64_t now_us = CoopEvery::NowUs();
    const auto& director = CoopPuppet::TheDirector();
    // fix-crash-gohma-fight-update-0152: player p's real-Player copy as a target, 0 when it is gone.
    const auto copy_of = [&](std::uint8_t p) { return LiveCopy(guest, director.NativeDressedActor(p), p); };
    std::optional<CoopPuppet::Call> call;
    std::vector<std::uint64_t> steered;
    bool event = false;
    {
        std::lock_guard lock(aim_mutex);
        event = aim_event;
    }
    // fix-phantom-ganon-rally-0152: the copy slot 0 names is about to be deleted (coop_aim_leave.h): off it at once.
    const std::uint64_t leave_ms = CoopAimLeave::NowMs();
    const auto slot_leaves = [leave_ms](const CoopBossWatch::AimRead& r) {
        return r.kind == CoopBossWatch::aim_addr::kKindActor && CoopAimLeave::TheLeaving().Leaves(r.target, leave_ms);
    };
    // player: whose actor want is, for the ask's later frames (kAskLink: our Link, else that player's copy).
    const auto want_set = [&](const CoopBossWatch::AimRead& r, std::uint64_t want, std::uint8_t player,
                              std::string_view whom, bool force = false, bool close = false, bool drop = false) {
        // Only while the AI already goes at an actor (kind 2: its fight, not an intro or a place), and never two
        // Sets in one frame (the next frame sets the next boss). force (phase 1b, an idle boss with nobody else to
        // go at): the same actor is set again.
        // fix-boss-owner-fight-0151: and only when the gate lets it: not in the boss's attack, not within
        // kGateDwellUs of the last change of slot 0 (ours or the game's own choice, which is never fought).
        const auto at = attacks.find(r.key);
        CoopBossAim::TargetGate::Frame gf;
        gf.want = want;
        gf.current = r.kind == CoopBossWatch::aim_addr::kKindActor ? r.target : 0;
        gf.attacking = at == attacks.end() ? std::nullopt : at->second;
        gf.force = force;
        gf.own_target = CoopBossAim::KeepsOwnTarget(r.actor);
        gf.close = close;  // fix-boss-target-t1b-0151: a new close pick goes in at once
        gf.drop = drop;    // bongo-poison-idle: slot 0's player is off the stage, the pick is on it
        gf.held = CoopBossAim::SharedHelper(r.actor) && CoopTargetHold::TheTable().On();  // larvae-targets-2
        gf.other = r.who == CoopBossWatch::AimWho::other;
        const auto verdict = TheAimGate().Judge(r.key, now_us, gf);
        if (verdict == CoopBossAim::TargetGate::Verdict::held_attack ||
            verdict == CoopBossAim::TargetGate::Verdict::held_dwell) {
            static LineCounts held_lines;
            std::uint32_t& held_said = LinesOf(held_lines, r.actor);
            if (++held_said <= 16 || held_said % 500 == 0) {
                LOG_INFO(Core, "coop: boss aim: {} goes at {} later ({}; the game's own choices so far {}): its AI "
                         "keeps its target until it is between moves", r.actor, whom,
                         CoopBossAim::VerdictName(verdict), TheAimGate().GameChoices());
            }
            return;
        }
        // fix-phantom-target-set-r7-0152: one ask at a time (the game's whole target set, two frames), as one call a
        // frame before.
        if (!TheRefiller().Free() || main_base == 0 || want == 0 || r.kind != CoopBossWatch::aim_addr::kKindActor ||
            (r.target == want && !force) || gf.own_target) {
            return;
        }
        const auto l = slot_links.find(r.key);
        if (l == slot_links.end()) return;
        SetCount& n = SetCounts()[r.key];
        if (now_us - n.window >= 1'000'000) {
            if (n.put_back > CoopBossAim::kSetsPerSecond) {
                LOG_INFO(Core, "coop: boss aim: {}: the game's own node wrote slot 0 again {} times in a second (N3): "
                         "put back at most {} a second", r.actor, n.put_back, CoopBossAim::kSetsPerSecond);
            }
            n = SetCount{now_us, 0, 0, n.last_put};
        }
        if (n.last_put == want) ++n.put_back;
        if (n.sets >= CoopBossAim::kSetsPerSecond) return;
        ++n.sets;
        n.last_put = want;
        TheAimGate().Did(r.key, want, now_us);  // fix-boss-owner-fight-0151
        if (verdict == CoopBossAim::TargetGate::Verdict::reassert) {
            static LineCounts again_lines;
            std::uint32_t& again_said = LinesOf(again_lines, r.actor);
            if (++again_said <= 16 || again_said % 200 == 0) {
                LOG_INFO(Core, "coop: boss aim: {}: the game wrote {:#x} over our pick: {} set again ({} this fight)",
                         r.actor, r.target, whom, TheAimGate().Reasserts(r.key));
            }
        }
        SayGuesses();
        // The link alone left the slot's id the old actor's and the game never updated it again (coop_boss_aim.h).
        TheRefiller().Ask(r.key, l->second - CoopBossAim::kSlotLink, player, want, now_us);
        static LineCounts set_lines;
        std::uint32_t& said = LinesOf(set_lines, r.actor);
        if (++said <= 16 || said % 200 == 0) {
            LOG_INFO(Core, "coop: boss aim: {} slot 0 set to {} ({:#x}; was {:#x}; {} so far)", r.actor, whom, want,
                     r.target, said);
        }
    };
    // The owner's side: who each steered boss of ours goes at. Roots first: a part that follows its root
    // (Bongo Bongo's hands) takes the root's pick of this frame.
    std::vector<std::string_view> read_actors;
    for (const auto& r : reads) read_actors.push_back(r.actor);
    {
        // fix-twinrova-sisters-aim-guest-0152: a beam of one sister holds all three.
        std::vector<std::pair<std::string_view, std::optional<bool>>> read;
        for (const auto& r : reads) {
            const auto a = attacks.find(r.key);
            if (CoopBossAim::SistersFight(r.actor)) read.emplace_back(r.actor, a == attacks.end() ? std::nullopt : a->second);
        }
        const auto attack = CoopBossAim::SistersAttack(read);
        for (const auto& r : reads) {
            if (CoopBossAim::SistersFight(r.actor)) attacks[r.key] = attack;
        }
    }
    struct RootPick {
        std::optional<std::uint8_t> player;
        std::uint64_t key = 0;  // the root (its blackboard holds each part's order)
        std::uint32_t on_stage = 0;  // FilterStage's bits (0: no stage, or nobody on it)
        std::uint32_t fit = 0;       // the sisters: who may be their target now (bit n: player n)
        bool named = false;          // the sisters: slot 0 of the one who picks holds a player (their fight is on)
    };
    std::map<std::string_view, RootPick> root_picks;
    // The player slot 0 holds now (0 our Link), nothing for no player.
    const auto held = [](const CoopBossWatch::AimRead& r) -> std::optional<std::uint8_t> {
        if (r.who == CoopBossWatch::AimWho::ours) return std::uint8_t{0};
        if (r.who == CoopBossWatch::AimWho::copy) return r.player;
        return std::nullopt;
    };
    static const bool grab_any = Env("LICHII_COOP_BOSS_GRAB_ANY") != "0";  // B-GRAB
    const std::uint32_t in_water = g_in_water.load(std::memory_order_relaxed);
    const auto who = [](std::uint8_t p) { return p == 0 ? std::string("our Link") : "P" + std::to_string(p); };
    // fix-gohma-retry-freeze-0152: a room's boss still in its wait before the fight (CoopBossAim::WaitsForFight).
    const auto waits = [](std::string_view actor) {
        for (const auto& room : CoopBoss::Rooms()) {
            const auto room_bodies = Bodies(room);
            if (std::find(room_bodies.begin(), room_bodies.end(), actor) == room_bodies.end()) continue;
            return CoopBossAim::WaitsForFight(CoopObjects::LastBossPreBattle(room_bodies),
                                              CoopObjects::LastBossHurt(room_bodies));
        }
        return false;
    };
    const auto say_waits = [](const CoopBossWatch::AimRead& r, const char* side) {
        static std::uint64_t said_key = 0;
        if (std::exchange(said_key, r.key) != r.key) {
            LOG_INFO(Core, "coop: boss aim: {} ({}) waits for its fight: slot 0 is its own search's, not steered until "
                     "it left its wait or lost life (fix-gohma-retry-freeze-0152)", r.actor, side);
        }
    };
    // Who may be gone at this frame: our Link and the other players' real-Player copies.
    const auto fighters = [&](bool helper = false) {
        std::vector<CoopBossAim::Candidate> candidates;
        const std::uint32_t unfightable = CoopPuppet::UnfightablePlayers();  // design 4.4: downed or away
        const auto link_at = PlaceOf(guest, link);
        if (link_at) candidates.push_back({0, *link_at, true});
        // larvae-targets-2 (run NEXT2-204: a player was out for a moment and no line said why): each player's state, said
        // when it changes. (One thread: the calc thread's walk.)
        static std::array<const char*, coop::protocol::kMaxPlayers + 1> said{};
        std::array<const char*, coop::protocol::kMaxPlayers + 1> state{};
        for (const auto& b : bodies) {
            // Only a real-Player copy wearing their look (NativeDressedActor): never a pack puppet, a _Pvp donor or a
            // body parked away (design 4.4). design-boss-target-all-0151 T1: placed by their sampled place while it is
            // shown or kept in place for the fight (FIGHT KEEP), so their action frames no longer drop them.
            if (!b.real) continue;
            const bool unfit = b.player < 32 && (unfightable >> b.player & 1u) != 0;
            // fix-phantom-ganon-rally-0152: a copy about to be deleted is nobody's target.
            const bool leaves = CoopAimLeave::TheLeaving().Leaves(b.actor, leave_ms);
            const auto place = CoopPuppet::FightCandidatePlace(b.player, true);
            const bool boss_too = CoopPuppet::FightCandidatePlace(b.player).has_value();
            if (!helper && !boss_too) {
                // (N1: kept near our Link for the small enemies alone)
            } else if (const auto c = CoopBossAim::FromPlace(b.player, unfit || leaves, place)) candidates.push_back(*c);
            if (b.player < state.size()) {
                state[b.player] = unfit   ? "out: downed or away"
                                  : leaves ? "out: their copy is about to go"
                                  : place ? "in"
                                  : CoopPuppet::FightNotPut(b.player)
                                      ? "out: their copy was put away (a throw, a horse)"
                                      : CoopPuppet::FightOutWhy(b.player);
            }
        }
        if (!bodies.empty()) {  // (index 0: our own Link)
            state[0] = !link_at ? "out: no live Link of ours"
                       : CoopDbno::OurState() != CoopDbno::State::up ? "out: downed or away (for the helpers)"
                                                                     : "in";
        }
        // (FightOutWhy names the one condition that parks or hides them)
        const auto text = [](std::string_view s) {
            return s == "in" || s.starts_with("out: ") ? std::string(s) : "out: parked or hidden: " + std::string(s);
        };
        for (std::size_t p = 0; p < state.size(); ++p) {
            const char* now = state[p] ? state[p] : said[p] ? "out: no real Player copy here" : nullptr;
            if (now == said[p]) continue;
            static std::uint32_t lines = 0;
            if (++lines <= 256 || lines % 100 == 0) {
                LOG_INFO(Core, "coop: boss fighters: {} {} (was {})",
                         p == 0 ? std::string("our Link") : "P" + std::to_string(p), text(now),
                         said[p] ? text(said[p]) : "not seen");
            }
            said[p] = now;
        }
        return candidates;
    };
    for (const std::size_t i : CoopBossAim::RootsFirst(read_actors)) {
        const auto& r = reads[i];
        if (!CoopBossAim::Steered(r.actor)) {
            SayNotSteered(r.key, r.actor);
            continue;
        }
        steered.push_back(r.key);
        if (waits(r.actor)) {
            // No pick, no Set, no idle or refill clock, and no pick sent: the other games leave their copies alone.
            CoopBossAim::TheBoard().Own(r.key, std::nullopt);
            say_waits(r, "ours");
            continue;
        }
        if (CoopBossAim::KeepsOwnTarget(r.actor)) {
            // Its own search keeps slot 0, and no pick is sent, so the other games leave their copies alone too. Still
            // steered: its hits on another player's copy go to that player's game (below).
            CoopBossAim::TheBoard().Own(r.key, std::nullopt);
            continue;
        }
        if (const auto root = CoopBossAim::FollowsRoot(r.actor, read_actors)) {
            // Its root's pick; our Link in the grab. The root not ours or not read this frame, or the part's order not
            // read: left to its own search (nothing set, no pick sent).
            const auto rpick = root_picks.find(*root);
            if (rpick == root_picks.end() || !rpick->second.player) {
                CoopBossAim::TheBoard().Own(r.key, std::nullopt);
                continue;
            }
            const auto a = attacks.find(r.key);
            const std::optional<bool> attacking = a == attacks.end() ? std::nullopt : a->second;
            if (CoopBossAim::SistersFight(r.actor)) {
                // fix-twinrova-sisters-aim-guest-0152: the other sister and the manager go at the same player. Not before
                // the fight: the manager has its target from the start, the sisters theirs when they wake.
                if (!rpick->second.named) {
                    CoopBossAim::TheBoard().Own(r.key, std::nullopt);
                    continue;
                }
                const auto has = held(r);
                const bool fits = has && *has < 32 && (rpick->second.fit >> *has & 1u) != 0;
                const bool keep = CoopBossAim::SistersKeep(attacking, has, fits);
                const std::uint8_t goes = keep ? *has : *rpick->second.player;
                CoopBossAim::TheBoard().Own(r.key, goes);
                if (keep && !slot_leaves(r)) continue;
                want_set(r, goes == 0 ? link : copy_of(goes), goes == 0 ? kAskLink : goes,
                         goes == 0 ? std::string("our Link") : who(goes) + "'s copy", false, attacking == false,
                         slot_leaves(r));
                continue;
            }
            // bongo-poison-idle: our Link off the drum while another is on it: no hand goes at it, the grab too.
            const std::uint32_t on_stage = rpick->second.on_stage;
            const bool our_link_fits = CoopBossAim::StageAllows(on_stage, 0);
            bool order_read = false;
            bool our_link = false;
            bool at_once = false;
            if (const auto order_key = CoopBossAim::PartOrderKey(r.actor)) {
                // Bongo Bongo's hands: each has an order of its own in the body's blackboard.
                static const bool clap_any = Env("LICHII_COOP_BONGO_CLAP_ANY") == "1";
                std::optional<std::int32_t> hand_order;
                if (const auto board = CoopBrainState::TheTable().OwnerBoard(rpick->second.key)) {
                    const std::uint32_t id = CoopBrainState::KeyId(*order_key);
                    for (const auto& v : board->values) {
                        if (v.key == id) hand_order = v.value;
                    }
                }
                order_read = hand_order.has_value();
                our_link = our_link_fits && hand_order &&
                           CoopBossAim::HandKeepsOurLink(*hand_order, attacking, clap_any);
                at_once = CoopBossAim::PartPickAtOnce(our_link, attacking);
                static std::map<std::uint64_t, std::pair<std::int32_t, std::uint8_t>> hand_said;
                static std::uint32_t hand_lines = 0;
                const std::pair now{hand_order.value_or(-1), our_link ? std::uint8_t{0} : *rpick->second.player};
                if (auto [it, fresh] = hand_said.try_emplace(r.key, now); fresh || it->second != now) {
                    it->second = now;
                    if (++hand_lines <= 64 || hand_lines % 100 == 0) {
                        LOG_INFO(Core, "coop: boss aim: {} order {}: goes at {} ({})", r.actor, now.first,
                                 !order_read && our_link_fits ? std::string("its own search's") : who(now.second),
                                 !order_read ? "the order not read"
                                 : our_link  ? "it may take hold of the player: our Link"
                                             : "its body's pick");
                    }
                }
            }
            if (!order_read && our_link_fits) {
                CoopBossAim::TheBoard().Own(r.key, std::nullopt);
                continue;
            }
            const std::uint8_t p = our_link ? 0 : *rpick->second.player;
            CoopBossAim::TheBoard().Own(r.key, p);
            const std::uint64_t want = p == 0 ? link : copy_of(p);
            want_set(r, want, p == 0 ? kAskLink : p, p == 0 ? std::string("our Link") : who(p) + "'s copy", false, at_once,
                     CoopBossAim::StageDrops(on_stage, held(r)) || slot_leaves(r));
            continue;
        }
        const auto boss_at = PlaceOf(guest, r.key);
        if (!boss_at) continue;
        std::vector<CoopBossAim::Candidate> candidates = fighters();
        std::uint32_t villains = 0;  // (bit 0: our own Link)
        if (CoopBossRally::HasRally(r.actor) && CoopHvMode::InForce().on) {
            using coop::protocol::HvSide;
            if (CoopHvSideGame::MySide() == HvSide::villain) villains |= 1u;
            for (const auto& c : candidates) {
                if (c.player != 0 && c.player < 32 && CoopHvSideGame::SideOf(c.player) == HvSide::villain) {
                    villains |= 1u << c.player;
                }
            }
            CoopBossAim::FilterVillains(candidates, villains);
        }
        // design-boss-darklink-morpha-0144 C1: a land-only boss (Morpha): swimmers are no candidates; her attack keys
        // hold her pick through an attack and keep our Link in the Spin (grab).
        RootPick& root = root_picks[r.actor];
        root.key = r.key;
        std::optional<std::uint64_t> attack_sign;
        if (CoopBossAim::LandOnly(r.actor)) {
            // fix-morpha-stuck-0153: nor a copy the game itself reads as swimming, whatever its player's sample says:
            // aimed at one she only does verbs 40 and 116, and 116 did not end by itself.
            std::uint32_t swims = in_water;
            for (const auto& c : candidates) {
                std::int32_t verb = -1;
                if (c.player == 0 || c.player >= 32 || (in_water >> c.player & 1u) != 0 ||
                    !SwimsForTheGame(guest, copy_of(c.player), verb)) {
                    continue;
                }
                swims |= 1u << c.player;
                static std::uint32_t swims_said = 0;
                if (++swims_said <= 16 || swims_said % 600 == 0) {
                    LOG_INFO(Core, "coop: boss aim: {}: P{}'s copy swims for the game (main verb {}) and its player does "
                             "not: no candidate", r.actor, c.player, verb);
                }
            }
            CoopBossAim::FilterLand(candidates, swims);
            static std::map<std::uint64_t, std::uint32_t> water_said;
            static std::uint32_t water_lines = 0;
            if (auto& said = water_said[r.key]; said != in_water) {
                said = in_water;
                if (++water_lines <= 32 || water_lines % 100 == 0) LOG_INFO(Core, "coop: boss aim: {}: players in the water (bits {:#x}) are no candidates (land only: "
                         "she picks her attack by whether her target swims)", r.actor, in_water);
            }
            std::optional<std::int32_t> now_attack, next_attack;
            if (const auto board = CoopBrainState::TheTable().OwnerBoard(r.key)) {
                constexpr std::uint32_t kNow = CoopBrainState::KeyId("Enemy_DungeonBoss_Morpha_NowTentacleAttack");
                constexpr std::uint32_t kNext = CoopBrainState::KeyId("Enemy_DungeonBoss_Morpha_NextTentacleAttack");
                for (const auto& v : board->values) {
                    if (v.key == kNow) now_attack = v.value;
                    if (v.key == kNext) next_attack = v.value;
                }
            }
            if (now_attack) {
                attack_sign = (std::uint64_t{static_cast<std::uint32_t>(*now_attack)} << 32) |
                              static_cast<std::uint32_t>(next_attack.value_or(-1));
            }
            const bool our_link = CoopBossAim::KeepsOurLink(r.actor, now_attack);
            // B-GRAB: in the Spin her body may go at a player who runs a tentacle (it grabs their Link in their game);
            // the tentacles keep the target of their own search (KeepsOwnTarget).
            const std::uint32_t runners = g_tentacle_runners.load(std::memory_order_relaxed);
            if (our_link && grab_any) CoopBossAim::FilterGrab(candidates, runners);
            else if (our_link) CoopBossAim::FilterOurLink(candidates);
            static std::map<std::uint64_t, std::optional<std::uint64_t>> sign_said;
            static std::uint32_t sign_lines = 0;
            if (auto& said = sign_said[r.key]; said != attack_sign) {
                said = attack_sign;
                if (++sign_lines <= 32 || sign_lines % 100 == 0) {
                    if (now_attack) {
                        LOG_INFO(Core, "coop: boss aim: {} attack now {} next {}: her pick may change ({})",
                                 r.actor, *now_attack, next_attack.value_or(-1),
                                 !our_link ? "between attacks"
                                 : grab_any ? "Spin, the grab: she may go at a player who runs a tentacle (B-GRAB)"
                                            : "Spin, the grab: she keeps our Link");
                    } else {
                        LOG_INFO(Core, "coop: boss aim: {} attack keys not read: her pick is not held", r.actor);
                    }
                }
            }
        }
        // design-boss-rally-0151 P-C (PC-1): while a rally ball of it flies, slot 0 is not steered (its parry
        // sends the ball at slot 0). A return by P_n: the next pick goes in slot 0 once the ball flies back to him
        // (rally.returner is empty until then): set while it still flew out, the game cancelled his parry whenever the
        // two players stood apart (fix-ganondorf-ball-far-0153, coop_boss_rally.h).
        const std::uint64_t now_ms = now_us / 1000;
        // Whom a rally ball may go at: every player in the boss's area who is not down, our Link too. The area
        // (kAreaM) stands for the room: Ganondorf's scene is the whole castle, and a player's room is not known.
        // In his final volley: those of them who have not returned a ball yet (Rally::StillToReturn).
        const bool we_are_up = CoopDbno::OurState() == CoopDbno::State::up;
        if (const auto stage = CoopBossAim::StageOf(r.actor)) {
            root.on_stage = CoopBossAim::FilterStage(candidates, *stage, we_are_up);
            static std::map<std::uint64_t, std::uint32_t> stage_said;
            static std::uint32_t stage_lines = 0;
            if (auto [it, fresh] = stage_said.try_emplace(r.key, root.on_stage);
                candidates.size() > 1 && (fresh || it->second != root.on_stage)) {
                it->second = root.on_stage;
                if (++stage_lines <= 64 || stage_lines % 100 == 0) {
                    LOG_INFO(Core, "coop: boss aim: {}: players on his stage (bits {:#x}, bit 0 our Link): {}", r.actor,
                             root.on_stage, root.on_stage != 0 ? "only they are his targets" : "nobody, the game's own rule");
                }
            }
        }
        if (CoopBossAim::SistersFight(r.actor)) {
            std::uint32_t known = 0;
            for (const auto& c : candidates) {
                if (c.player < 32 && CoopBossShield::TheTable().Knows(c.player)) known |= 1u << c.player;
            }
            CoopBossAim::FilterShieldUnknown(candidates, known);
        }
        const auto up_and_here = [&candidates, &boss_at, we_are_up] {
            std::vector<std::uint8_t> fit;
            for (const auto& c : candidates) {
                if (c.ok && (c.player != 0 || we_are_up) &&
                    CoopBossAim::Distance(c.at, *boss_at) <= CoopBossAim::kAreaM) {
                    fit.push_back(c.player);
                }
            }
            return fit;
        };
        const auto rally_fit = [&up_and_here, &r, now_ms] {
            return CoopBossRally::TheRally().StillToReturn(r.actor, up_and_here(), now_ms);
        };
        // Our Link down is no candidate of a rally boss while another player fits, however near it lies (the other
        // players' downed Links never are: UnfightablePlayers).
        // The sisters the same (fix-twinrova-sisters-aim-guest-0152).
        const bool sisters = CoopBossAim::SistersFight(r.actor);
        if (!we_are_up && (CoopBossRally::HasRally(r.actor) || sisters) && !up_and_here().empty()) {
            for (auto& c : candidates) {
                if (c.player == 0) c.ok = false;
            }
        }
        if (CoopBossAim::TheBoard().MoodOf(r.key, now_us).stunned) CoopBossRally::TheRally().Down(r.actor);
        const auto rally = CoopBossRally::TheRally().See(r.actor, now_ms);
        if (CoopBossRally::HasRally(r.actor)) {
            // (the final volley waits for a player no ball can go at just now too: close beside our own Link)
            const auto fit = up_and_here();
            const std::uint16_t up = CoopBossDown::PlayersUpNear(*boss_at, PlaceOf(guest, link));
            CoopBossRally::TheRally().Fit(r.actor, fit,
                                          CoopBossRally::WaitedFor(fit, up, CoopBossAim::TheBoard().Self()));
        }
        if (CoopBossGroup::RuleOf(r.actor) != nullptr) {  // boss-group-hits: who is waited for
            const std::uint16_t players = CoopBossDown::PlayersUpNear(*boss_at, PlaceOf(guest, link));
            CoopBossGroup::TheCounter().Fit(r.actor, players, now_ms);
        }
        // fix-phantom-ganon-rally-0152: not while slot 0 names a copy that leaves, or nobody: he needs a player now.
        const bool slot_named = r.kind == CoopBossWatch::aim_addr::kKindActor && r.target != 0;
        if (rally.locked && slot_named && !slot_leaves(r)) {
            static std::uint32_t rally_said = 0;
            TheFirstPick().Ball(r.key);
            if (rally.returner) {
                const std::uint8_t next = CoopBossRally::NextPick(rally_fit(), *rally.returner, RallyRandom());
                const std::uint64_t want = next == 0 ? link : copy_of(next);
                const auto l = slot_links.find(r.key);
                const bool turn = TheRefiller().Free();  // fix-phantom-target-set-r7-0152: as "no call yet" before
                if (turn && (main_base == 0 || want == 0 || l == slot_links.end() ||
                             r.kind != CoopBossWatch::aim_addr::kKindActor)) {
                    // Slot 0 cannot be set now: the ball stays at the one who returned it, the reflect goes at once.
                    CoopBossRally::TheRally().Aimed(r.actor, *rally.returner, now_ms);
                } else if (turn) {
                    if (r.target != want) {
                        TheAimGate().Did(r.key, want, now_us);
                        TheRefiller().Ask(r.key, l->second - CoopBossAim::kSlotLink, next == 0 ? kAskLink : next, want,
                                          now_us);
                    }
                    CoopBossRally::TheRally().Aimed(r.actor, next, now_ms);
                    if (++rally_said <= 32 || rally_said % 200 == 0) {
                        LOG_INFO(Core, "coop: rally: {} returned it in {} ms ({}): the ball goes to {} next", who(*rally.returner),
                                 now_ms - rally.leg_ms, r.actor, who(next));
                    }
                }
            } else if (rally.fresh && (++rally_said <= 32 || rally_said % 200 == 0)) {
                LOG_INFO(Core, "coop: rally: {} ball aimed at {}: slot 0 is not steered while it flies", r.actor,
                         rally.target ? who(*rally.target) : std::string("its own pick"));
            }
            // fix-phantom-ball-wrong-player-0152: the game took the ball's player out of slot 0 (their body let the
            // ball pass: CoopBossRally::BallPass): put back once that body takes hits again, so his parry sends the
            // ball at them and not at our Link. Never another player than the ball's, and never one who is down, gone or
            // whose copy is about to be deleted (coop_aim_leave.h moved slot 0 off it: put back, he would aim at nobody).
            if (CoopBossRally::PutsBack(rally, up_and_here(), CoopBossRally::PassHolds()) && TheRefiller().Free() &&
                main_base != 0) {
                const std::uint64_t want = *rally.target == 0 ? link : copy_of(*rally.target);
                const auto l = slot_links.find(r.key);
                if (want != 0 && r.target != want && l != slot_links.end()) {
                    SetCount& n = SetCounts()[r.key];
                    if (now_us - n.window >= 1'000'000) n = SetCount{now_us, 0, 0, n.last_put};
                    if (n.sets < CoopBossAim::kSetsPerSecond) {
                        ++n.sets;
                        n.last_put = want;
                        TheAimGate().Did(r.key, want, now_us);
                        // fix-phantom-target-set-r7-0152: the game's whole set (the link alone left the old id).
                        TheRefiller().Ask(r.key, l->second - CoopBossAim::kSlotLink,
                                          *rally.target == 0 ? kAskLink : *rally.target, want, now_us);
                        static std::uint32_t back_said = 0;
                        if (++back_said <= 64 || back_said % 200 == 0) {
                            LOG_INFO(Core, "coop: rally: {} ball is {}'s, slot 0 held {:#x}: {} put back ({:#x}; {} so "
                                     "far)", r.actor, who(*rally.target), r.target, who(*rally.target), want, back_said);
                        }
                    }
                }
            }
            CoopBossAim::TheBoard().Own(r.key, rally.target);
            if (rally.target) root.player = *rally.target;
            continue;
        }
        const bool hold = TheAimHold().Held(r.key, now_us, attack_sign);
        auto mood = CoopBossAim::TheBoard().MoodOf(r.key, now_us);
        bool force = false;
        bool refill = false;  // G1
        bool fly_wait = false;  // fix-phantom-return-stall-0152: the refill of a flight with no attack
        static const bool keep = CoopCoreSwitches::BossSteerAll();  // phase 1b: the keeper rides boss_steer_all
        if (keep) {
            CoopBossAim::Keeper::Seen seen;
            const auto sign = signs.find(r.key);
            seen.sign = sign == signs.end() ? 0 : sign->second;
            // Not mood.hitter (Keeper::Seen::hit).
            seen.hit = std::any_of(contacts.begin(), contacts.end(),
                                   [&r](const CoopBossWatch::AimContact& c) { return c.boss == r.key && c.sum > 0; });
            seen.actor_target = r.kind == CoopBossWatch::aim_addr::kKindActor && r.target != 0;
            if (r.who == CoopBossWatch::AimWho::ours) seen.aimed = 0;
            if (r.who == CoopBossWatch::AimWho::copy) seen.aimed = r.player;
            seen.kind = r.kind;
            seen.at = *boss_at;
            seen.quiet = event || mood.stunned;  // G1: no refill in an event or its stun
            seen.flies = CoopBossNative::Table::FightsPlayerOnly(r.actor);  // fix-phantom-return-stall-0152
            const auto said = TheAimKeeper().See(r.key, now_us, seen);
            if (said.idle && seen.flies) {
                fly_wait = true;
                LOG_INFO(Core, "coop: boss aim: {} flew {} s at {} with no attack (its flight waits on the game's "
                         "attack permission for its target): its target is put back with the game's SetTargetInfo",
                         r.actor, said.idle_us / 1'000'000,
                         !said.avoided ? std::string("nobody") : *said.avoided == 0 ? std::string("our Link")
                                                                                    : "P" + std::to_string(*said.avoided));
            }
            const auto name = [](std::optional<std::uint8_t> p) {
                return !p ? std::string("nobody") : *p == 0 ? std::string("our Link") : "P" + std::to_string(*p);
            };
            if (said.idle && !fly_wait) {
                LOG_INFO(Core, "coop: boss aim: {} idle {} s at {} (no move, no hit): keep a target: goes at another "
                         "player for {} s (the same one set again when nobody else is here)", r.actor,
                         CoopBossAim::kIdleUs / 1'000'000, name(said.avoided), CoopBossAim::kIdleAvoidUs / 1'000'000);
            }
            if (said.lost) {
                LOG_INFO(Core, "coop: boss aim: {} lost its target: slot 0 holds no actor for {} ms (kind {}): its own "
                         "AI picks again (a slot is set from outside only while it holds an actor)", r.actor,
                         said.lost_us / 1000, r.kind);
            }
            if (said.avoid_long) {
                LOG_INFO(Core, "coop: boss aim: {} idle at {} twice with no act at it: that copy is out for {} s (the "
                         "game's attack permission may not be its, N2)", r.actor, name(said.avoided),
                         CoopBossAim::kIdleAvoidLongUs / 1'000'000);
            }
            refill = said.refill;
            TheAimKeeper().Filter(r.key, now_us, candidates);
            force = TheAimKeeper().TakeForce(r.key);
        }
        if (CoopBossRally::HasRally(r.actor)) {
            const auto a = attacks.find(r.key);
            const auto fit = rally_fit();
            const auto first = TheFirstPick().Of(r.key, fit, a == attacks.end() ? std::nullopt : a->second,
                                                 RallyRandom());
            if (candidates.size() > 1) mood.volley = first;  // (alone: as before)
            // The final volley: who is up but not waited for (StillToReturn) does not take the pick by being close.
            for (const std::uint8_t p : up_and_here()) {
                if (p < 32 && std::find(fit.begin(), fit.end(), p) == fit.end()) mood.not_close |= 1u << p;
            }
        }
        // bongo-poison-idle: a boss with a stage gets one pick per attack (PickTurns).
        const bool turns = CoopBossAim::StageOf(r.actor).has_value();
        CoopBossAim::PickTurns::Now turn;
        bool held_out = false;  // slot 0's player is out for this turn
        const auto held_now = held(r);
        if (turns) {
            auto wait = StageWaitOf(guest, r.key);
            wait.waiting = wait.waiting && !event && !mood.stunned;
            wait.held = held_now;
            for (const auto& c : candidates) {
                if (c.ok && c.player < 32) wait.fit |= root.on_stage & (1u << c.player);
            }
            const auto a = attacks.find(r.key);
            turn = TheAimTurns().See(r.key, now_us, a == attacks.end() ? std::nullopt : a->second, wait);
            held_out = held_now && *held_now < 32 && (turn.out >> *held_now & 1u) != 0;
            if (turn.out != 0) {
                for (auto& c : candidates) {
                    if (c.player < 32 && (turn.out >> c.player & 1u) != 0) c.ok = false;
                }
                static std::uint32_t out_said = 0;
                if (held_out && (++out_said <= 32 || out_said % 200 == 0)) {
                    LOG_INFO(Core, "coop: boss aim: {}: no attack in {} s of waiting at {}: he goes at another player on "
                             "his stage", r.actor, CoopBossAim::kNoAttackUs / 1'000'000, who(*held_now));
                }
            }
        }
        bool hold_scored = false;
        if (CoopBossAim::Scored(r.actor)) {  // fair-aggro
            const auto a = attacks.find(r.key);
            const auto attacking = a == attacks.end() ? std::nullopt : a->second;
            ScoreAggro(guest, r, *boss_at, now_us, attacking, held_now, candidates, mood);
            hold_scored = mood.points && attacking == true;
        }
        const bool held_fits = held_now && !CoopBossAim::StageDrops(root.on_stage, held_now) &&
                               std::any_of(candidates.begin(), candidates.end(), [&](const CoopBossAim::Candidate& c) {
                                   return c.ok && c.player == *held_now;
                               });
        if (turns && turn.settled && held_fits) TheAimPolicy().Adopt(r.key, *held_now);
        if (sisters) {
            for (const auto& c : candidates) {
                if (c.ok && c.player < 32) root.fit |= 1u << c.player;
            }
            root.named = held_now.has_value();
            const auto a = attacks.find(r.key);
            const auto attack = a == attacks.end() ? std::nullopt : a->second;
            const bool keep = CoopBossAim::SistersKeep(attack, held_now, held_fits) && !slot_leaves(r);
            static std::optional<std::pair<bool, std::uint8_t>> sisters_said;
            static std::uint32_t sisters_lines = 0;
            if (const std::pair now{keep, held_now.value_or(0xff)}; held_now && sisters_said != now) {
                sisters_said = now;
                if (++sisters_lines <= 64 || sisters_lines % 100 == 0) {
                    LOG_INFO(Core, "coop: boss aim: the sisters go at {} ({}; who may be the target: bits {:#x}, bit 0 our "
                             "Link)", who(*held_now), keep ? "an attack runs: kept until it ends"
                                                     : held_fits ? "between attacks: the pick may change"
                                                                 : "may not be the target any more", root.fit);
                }
            }
            if (keep) {
                TheAimPolicy().Adopt(r.key, *held_now);
                CoopBossAim::TheBoard().Own(r.key, *held_now);
                root.player = *held_now;
                continue;
            }
        }
        const auto pick = TheAimPolicy().Choose(r.key, *boss_at, candidates, mood, hold || turn.hold || hold_scored,
                                                turns ? CoopBossAim::kStageMarginM : CoopBossAim::kHysteresisM);
        if (turns && pick && pick->changed) TheAimTurns().Changed(r.key);
        CoopBossAim::TheBoard().Own(r.key, pick ? std::optional(pick->player) : std::nullopt);
        if (pick) root.player = pick->player;
        if (pick && sisters) {
            root.player = CoopBossAim::SistersShown(pick->player, held_now, held_fits,
                                                    attacks[r.key] == true && !slot_leaves(r));
            CoopBossAim::TheBoard().Own(r.key, root.player);
        }
        // design-boss-rally-0151 P-C: whom slot 0 holds now (the pick may wait at the gate): the ball shot next
        // flies at that player.
        if (r.kind == CoopBossWatch::aim_addr::kKindActor && r.target != 0) {
            if (r.target == link) {
                CoopBossRally::TheRally().Aimed(r.actor, 0, now_ms);
            } else {
                for (const auto& c : candidates) {
                    if (c.player != 0 && director.NativeDressedActor(c.player) == r.target) {
                        CoopBossRally::TheRally().Aimed(r.actor, c.player, now_ms);
                        break;
                    }
                }
            }
        }
        if (refill) {
            // G1: our Link first when it is up and here (its attack permission is sure), else the policy's pick.
            const bool link_up = link != 0 && (villains & 1u) == 0 && CoopBossAim::StageAllows(root.on_stage, 0) &&
                                 CoopDbno::OurState() == CoopDbno::State::up &&
                                 std::any_of(candidates.begin(), candidates.end(),
                                             [](const CoopBossAim::Candidate& c) { return c.player == 0; });
            const auto who = CoopBossAim::RefillWho(link_up, pick);
            const auto l = slot_links.find(r.key);
            const std::uint64_t actor = !who ? 0 : *who == 0 ? link : copy_of(*who);
            if (who && actor != 0 && l != slot_links.end() && TheRefiller().Free()) {
                TheRefiller().Ask(r.key, l->second - CoopBossAim::kSlotLink, *who == 0 ? kAskLink : *who, actor, now_us);
                static std::uint32_t asked = 0;
                if (++asked <= 16 || asked % 100 == 0) {
                    LOG_INFO(Core, "coop: boss aim: {} refill: slot 0 {} (kind {}): {} put back with the "
                             "game's SetTargetInfo ({} so far)", r.actor,
                             fly_wait ? "names an actor it does not attack" : "holds no actor", r.kind,
                             *who == 0 ? std::string("our Link") : "P" + std::to_string(*who) + "'s copy", asked);
                }
            }
        }
        if (!pick) continue;
        if (pick->changed) {
            LOG_INFO(Core, "coop: boss aim: {} goes at {} ({}, {:.1f} m)", r.actor,
                     pick->player == 0 ? std::string("our Link") : "P" + std::to_string(pick->player),
                     CoopBossAim::WhyName(pick->why), pick->metres);
        }
        const std::uint64_t want = pick->player == 0 ? link : copy_of(pick->player);
        want_set(r, want, pick->player == 0 ? kAskLink : pick->player,
                 pick->player == 0 ? std::string("our Link") : "P" + std::to_string(pick->player) + "'s copy", force,
                 pick->close && !(sisters && attacks[r.key] == true),  // (no beam is swept to another player)
                 CoopBossAim::StageDrops(root.on_stage, held_now) || held_out || slot_leaves(r));
    }
    std::vector<CoopTargetHold::Entry> holds;  // larvae-targets-2: ours and our copies of another's
    // larvae-targets: the small enemies of the fight, shared out among the players in it (after the bosses: one Set a
    // frame, theirs first).
    if (!helper_reads.empty()) {
        std::vector<CoopBossAim::HelperShare::Helper> helpers;
        std::vector<const CoopBossWatch::AimRead*> of;
        auto candidates = fighters(true);
        if (CoopDbno::OurState() != CoopDbno::State::up) {
            for (auto& c : candidates) {
                if (c.player == 0) c.ok = false;  // (the others' downed Links are no candidates: UnfightablePlayers)
            }
        }
        std::uint32_t helpless = CoopBossAim::HeldPlayers().load(std::memory_order_relaxed);
        for (const auto& c : candidates) {
            if (c.player < 32 && CoopPuppet::FightStanceOf(c.player).helpless) helpless |= 1u << c.player;
        }
        for (const auto& r : helper_reads) {
            const auto at = PlaceOf(guest, r.key);
            if (!at) continue;
            steered.push_back(r.key);
            const bool ganons = CoopGanonHelpers::KindOf(r.actor).has_value();
            helpers.push_back({r.key, *at, candidates, CoopBossAim::TheBoard().MoodOf(r.key, now_us).hitter, ganons});
            if (ganons) CoopBossAim::SpareHelpless(helpers.back().candidates, *at, helpless);
            of.push_back(&r);
        }
        for (const std::uint64_t key : CoopBossAim::TakeAnew()) TheHelperShare().Anew(key);
        const auto picks = TheHelperShare().Choose(helpers);
        for (std::size_t i = 0; i < picks.size(); ++i) {
            const auto& pick = picks[i];
            const auto& r = *of[i];
            CoopBossAim::TheBoard().Own(r.key, pick ? std::optional(pick->player) : std::nullopt);
            if (!pick) continue;
            const std::string whom = pick->player == 0 ? std::string("our Link") : who(pick->player) + "'s copy";
            static LineCounts pick_lines;
            std::uint32_t& said = LinesOf(pick_lines, r.actor);
            if ((pick->changed || pick->hit_new) && (++said <= 48 || said % 100 == 0)) {
                LOG_INFO(Core, "coop: boss helper: {} {:#x} goes at {} ({}, {:.1f} m; {} helpers here)", r.actor, r.key,
                         whom, pick->why == CoopBossAim::Why::hitter ? std::string("hit it")
                                                                     : "its share: " + std::string(CoopBossAim::MovedName(pick->moved)),
                         pick->metres,
                         picks.size());
            }
            const std::uint64_t want = pick->player == 0 ? link : copy_of(pick->player);
            const auto slot = slot_links.find(r.key);
            if (slot != slot_links.end()) holds.push_back({slot->second - CoopBossAim::kSlotLink, want, r.key});
            want_set(r, want, pick->player == 0 ? kAskLink : pick->player, whom, false, pick->close, slot_leaves(r));
        }
    } else {
        TheHelperShare().Forget();
    }
    // Her hits on a real-Player copy: to that player's game (the boss's samples, ObjectComponent::aim).
    for (const auto& c : contacts) {
        if (!c.real || c.sum <= 0 || std::find(steered.begin(), steered.end(), c.boss) == steered.end()) continue;
        coop::protocol::Vec3 at{};
        for (const auto& b : bodies) {
            if (b.real && b.player == c.player) at = PlaceOf(guest, b.actor).value_or(at);
        }
        // fix-phantom-ganon-rally-0152: his rally ball: that player's own game has its own ball and its own hit. Said
        // too, it hurt them for a ball they did not see, or twice.
        const auto from = std::find_if(reads.begin(), reads.end(), [&c](const auto& r) { return r.key == c.boss; });
        const auto boss_at = PlaceOf(guest, c.boss);
        if (from != reads.end() && boss_at &&
            CoopBossRally::TheRally().BallHit(from->actor, CoopBossAim::Distance(at, *boss_at), now_us / 1000)) {
            static std::uint32_t balls = 0;
            if (++balls <= 16 || balls % 100 == 0) {
                LOG_INFO(Core, "coop: boss aim: {}'s rally ball hit P{}'s copy here: not said, their own game's ball hits "
                         "them ({} so far)", from->actor, c.player, balls);
            }
            continue;
        }
        // fix-twinrova-sisters-aim-guest-0152: a sister's beam is made in that player's game too, and hits them there.
        if (from != reads.end() && CoopBossAim::OnlySplitShots(from->actor)) {
            static std::uint32_t beams = 0;
            if (++beams <= 16 || beams % 100 == 0) {
                LOG_INFO(Core, "coop: boss aim: {}'s beam hit P{}'s copy here: not said, their own game's beam hits them ({} "
                         "so far)", from->actor, c.player, beams);
            }
            continue;
        }
        // Ganon in a multiplayer fight: that player's game takes the hit as we say it (its replay names no attacker, so
        // its own Life step scales nothing): the difficulty's percent and his own on top go on here, once.
        std::int32_t sum = c.sum;
        if (const auto extra = CoopBossPieces::TheGanonDamage().load();
            extra != 100 && from != reads.end() && CoopBossPieces::IsGanon(from->actor)) {
            static std::map<std::uint8_t, std::int32_t> parts;  // the parts of a quarter heart, per player hit
            sum = CoopDifficulty::LinkTakes(
                sum, CoopDifficulty::WithExtra(CoopDifficulty::Now().boss_damage_pct, extra), parts[c.player]);
            if (sum <= 0) continue;
        }
        const std::uint32_t seq = CoopBossAim::TheBoard().Hit(c.boss, c.player, sum, at, now_us, c.kind);
        std::string words;
        if (c.kind) {
            for (std::size_t i = 0; i < c.kind->size(); ++i) words += fmt::format("{}{:08x}", i ? " " : "", (*c.kind)[i]);
        }
        LOG_INFO(Core, "coop: boss aim: our boss hit P{}'s real-Player copy: sent as hit {} ({} quarters, kind [{}]) to "
                 "their game", c.player, seq, sum, words);
    }
    // A253, A261: an enemy of ours in a fight whose slot 0 names nobody it can fight (that player died or left).
    {
        std::vector<std::uint64_t> kept;
        const auto link_at = PlaceOf(guest, link);
        // (a Villain's own Link is hidden: no enemy is given him)
        const bool villain = CoopHvMode::InForce().on && CoopHvSideGame::MySide() == coop::protocol::HvSide::villain;
        const bool link_up = link_at && CoopDbno::OurState() == CoopDbno::State::up && !event && !villain;
        const std::uint32_t unfit = CoopPuppet::UnfightablePlayers();
        for (const auto& r : taken) {
            kept.push_back(r.key);
            const bool others = r.who == CoopBossWatch::AimWho::copy || r.who == CoopBossWatch::AimWho::puppet;
            using Slot = CoopBossAim::TakenWatch::Slot;
            const auto at = PlaceOf(guest, r.key);
            const auto l = slot_links.find(r.key);
            const bool may_ask = l != slot_links.end() && TheRefiller().Free();
            // NEXT2-274 case 2: another player's hit woke it: it goes at them.
            const auto stands = [&](std::uint8_t p) {
                const std::uint64_t copy = may_ask && !event && (unfit >> p & 1u) == 0 ? copy_of(p) : 0;
                const auto body = copy != 0 && !CoopAimLeave::TheLeaving().Leaves(copy, leave_ms) ? PlaceOf(guest, copy)
                                                                                                  : std::nullopt;
                return at && body && !CoopBossAim::ParkedAway(*at, *body);
            };
            if (const auto p = CoopBossAim::TheWokenBy().See(r.key, now_us, r.target == 0, others ? r.player : 0, stands)) {
                TheRefiller().Ask(r.key, l->second - CoopBossAim::kSlotLink, *p, copy_of(*p), now_us);
                static std::uint32_t woken = 0;
                if (++woken <= 32 || woken % 100 == 0) {
                    LOG_INFO(Core, "coop: boss aim: {} woken by P{}'s hit, slot 0 names {}: P{} put in it ({} so far)",
                             r.actor, *p, r.target == 0 ? std::string("no actor") : others ? "P" + std::to_string(r.player)
                                                                                            : std::string("our Link"),
                             *p, woken);
                }
                continue;
            }
            // Case 1: a body parked away is nobody it can fight.
            const auto body = others && at ? PlaceOf(guest, r.target) : std::nullopt;
            const bool away = body && CoopBossAim::ParkedAway(*at, *body);
            const bool fights = std::find(fighting.begin(), fighting.end(), r.key) != fighting.end();
            const Slot slot = r.target == 0 ? Slot::nobody
                              : away || (fights && others && r.player < 32 && (unfit >> r.player & 1u) != 0)
                                  ? Slot::unfit
                                  : Slot::good;
            const bool handed = std::find(handed_over.begin(), handed_over.end(), r.key) != handed_over.end();
            const bool near = link_up && at && CoopBossAim::Distance(*at, *link_at) <= CoopBossAim::kTakenNearM;
            if (!taken_watch.See(r.key, now_us, slot, near, handed, may_ask)) continue;
            TheRefiller().Ask(r.key, l->second - CoopBossAim::kSlotLink, kAskLink, link, now_us);
            static std::uint32_t asked = 0;
            if (++asked <= 32 || asked % 100 == 0) {
                LOG_INFO(Core, "coop: boss aim: {} ({}), slot 0 names {} (kind {}): our Link put in it "
                         "with the game's SetFromActor ({} so far)", r.actor,
                         handed ? "taken over in a fight" : "ours in a fight",
                         r.target == 0 ? std::string("no actor")
                                       : "P" + std::to_string(r.player) + (away ? ", parked away" : ", down or away"),
                         r.kind, asked);
            }
        }
        taken_watch.Keep(kept);
        CoopBossAim::TheWokenBy().Keep(kept);
    }
    // The step of this frame of the one ask (a malloc once, then ActorLink::Set on our block, then the game's target set).
    if (!call) {
        std::string said;
        const auto read = [&guest](std::uint64_t a, void* o, std::size_t n) { return guest.Read(a, o, n); };
        const auto write = [&guest](std::uint64_t a, const void* i, std::size_t n) { return guest.Write(a, i, n); };
        // Only a boss of ours read this frame has a slot; a player only while live (copy_of; link is checked by AimFrame).
        const auto resolve = [&](std::uint64_t boss, std::uint8_t player) {
            const auto same = [boss](const CoopBossWatch::AimRead& r) { return r.key == boss; };
            // fix-phantom-target-set-r7-0152: a copy of another's boss is set the same way (copy_reads).
            const bool here = std::any_of(reads.begin(), reads.end(), same) ||
                              std::any_of(helper_reads.begin(), helper_reads.end(), same) ||  // larvae-targets
                              std::any_of(copy_reads.begin(), copy_reads.end(), same) ||
                              std::any_of(taken.begin(), taken.end(), same);
            const auto l = slot_links.find(boss);
            return CoopBossAim::Refiller::Now{!here || l == slot_links.end() ? 0 : l->second - CoopBossAim::kSlotLink,
                                              player == kAskLink ? link : copy_of(player)};
        };
        // The slot last refilled, when to look at it (1, 5 and 15 s after).
        static std::pair<std::uint64_t, std::uint64_t> placed{};
        static std::uint32_t look = 0;
        if (const auto step = TheRefiller().Next(main_base, now_us, resolve, read, write, &said)) {
            CoopPuppet::Call c;
            c.function = step->function;
            c.x[0] = step->x[0];
            c.x[1] = step->x[1];
            c.x[2] = step->x[2];
            call = c;
            if (step->function == main_base + CoopBossAim::kSetTargetActor) {
                placed = {step->x[0], now_us + 1'000'000};
                look = 0;
            }
        }
        if (!said.empty()) LOG_INFO(Core, "coop: boss aim: refill: {}", said);
        // A261: after a refill, three times: the place its AI goes at against where that player is (0 m: it follows).
        if (placed.first != 0 && now_us >= placed.second) {
            const std::uint64_t slot = placed.first;
            static constexpr std::array<std::uint32_t, 3> kLookS{1, 5, 15};
            const std::uint32_t after = kLookS[look];
            if (++look < kLookS.size()) {
                placed.second += (kLookS[look] - after) * std::uint64_t{1'000'000};
            } else {
                placed.first = 0;
            }
            const auto same = [slot](const auto& l) { return l.second - CoopBossAim::kSlotLink == slot; };
            coop::protocol::Vec3 at{};
            std::uint8_t follow = 0;
            std::uint64_t record = 0, target = 0;
            if (std::any_of(slot_links.begin(), slot_links.end(), same) && read(slot + 0x20, at.data(), sizeof at) &&
                read(slot + 0x12c, &follow, 1) && read(slot + 0x10, &record, sizeof record) && record != 0 &&
                read(record + 0x40, &target, sizeof target) && target != 0) {
                static std::uint32_t looks = 0;  // (every set of a steered boss is looked at too: a long fight has many)
                if (const auto real = PlaceOf(guest, target); real && (++looks <= 90 || looks % 100 == 0)) {
                    LOG_INFO(Core, "coop: boss aim: refill: {} s later its target's place is {:.1f},{:.1f},{:.1f}, {:.1f} m "
                             "from the target itself, {}", after, at[0], at[1], at[2], CoopBossAim::Distance(at, *real),
                             (follow & 1) != 0 ? "follow bit set" : "follow bit CLEAR");
                }
            }
        }
    }
    TheAimPolicy().Keep(steered);
    TheAggro().Keep(steered);  // fair-aggro
    TheFirstPick().Keep(steered);
    TheAimKeeper().Keep(steered);
    TheAimHold().Keep(steered);
    TheAimTurns().Keep(steered);
    CoopBossAim::TheBoard().KeepOwned(steered);
    // A copy's side: our copy of another's steered boss goes at the player its owner picked (us: our Link).
    const std::uint8_t self = CoopBossAim::TheBoard().Self();
    for (const auto& r : copy_reads) {
        auto p = CoopBossAim::TheBoard().AimedAt(r.key);
        if (!p || self == 0) continue;
        if (waits(r.actor)) {
            say_waits(r, "a copy");  // fix-gohma-retry-freeze-0152 (an owner's pick from before her wait, or an older build's)
            continue;
        }
        // fix-phantom-ganon-rally-0152: that copy leaves here: our Link until its owner picks another.
        if (*p != self && slot_leaves(r) && CoopAimLeave::TheLeaving().Leaves(copy_of(*p), leave_ms)) p = self;
        const std::uint64_t want = *p == self ? link : copy_of(*p);
        // (its AI chooses here too: held as the owner's is)
        const auto slot = slot_links.find(r.key);
        if (CoopBossAim::SharedHelper(r.actor) && slot != slot_links.end()) {
            holds.push_back({slot->second - CoopBossAim::kSlotLink, want, r.key});
        }
        want_set(r, want, *p == self ? kAskLink : *p,
                 *p == self ? std::string("our Link") : "P" + std::to_string(*p) + "'s copy", false, false,
                 slot_leaves(r));
    }
    {
        // fix-phantom-ganon-rally-0152: whom the bosses name now: such a copy's delete waits for the next pick.
        std::vector<std::uint64_t> named;
        const auto name = [&named](const CoopBossWatch::AimRead& r) {
            if (r.kind == CoopBossWatch::aim_addr::kKindActor && r.target != 0) named.push_back(r.target);
        };
        for (const auto& r : reads) {
            if (std::find(steered.begin(), steered.end(), r.key) != steered.end() &&
                !CoopBossAim::KeepsOwnTarget(r.actor)) {
                name(r);
            }
        }
        for (const auto& r : helper_reads) name(r);  // (a boss's small enemies are given another player the same way)
        for (const auto& r : copy_reads) name(r);
        CoopAimLeave::TheLeaving().Aimed(named, leave_ms);
    }
    // larvae-targets-2: from here the AI's own choice of another player is not written over it (our own set is
    // main+0x88efe0, TheRefiller's, not the wrapped write main+0x88eb10).
    if (CoopTargetHold::Table& hold = CoopTargetHold::TheTable(); holds.empty()) {
        hold.Clear();
    } else {
        std::vector<std::uint64_t> players{link};
        for (const auto& b : bodies) players.push_back(b.actor);
        hold.Update(holds, players, now_us);
        static std::uint64_t refused_said = 0, let_said = 0, said_at = 0;
        const std::uint64_t n = hold.Refused() + hold.Answered(), let = hold.NoPlayer() + hold.NotOurs();
        if ((n != refused_said || let != let_said) && now_us - said_at >= 5'000'000) {
            LOG_INFO(Core, "coop: boss helper: the game's own choice of another player answered with ours {} times, "
                     "refused {} ({} more; {} held now; {} of all found the slot empty; last asked from main+{:#x}); let "
                     "through: {} no player, {} our player not perceived",
                     hold.Answered(), hold.Refused(), n - refused_said, hold.Count(), hold.Empty(),
                     hold.LastCaller() == 0 ? 0 : hold.LastCaller() - main_base, hold.NoPlayer(), hold.NotOurs());
            refused_said = n;
            let_said = let;
            said_at = now_us;
        }
    }
    {
        // fix-boss-owner-fight-0151: the gate keeps the bosses read this frame, ours and copies.
        std::vector<std::uint64_t> gated(steered);
        for (const auto& r : copy_reads) gated.push_back(r.key);
        TheAimGate().Keep(gated);
    }
    std::erase_if(SetCounts(), [&](const auto& e) {
        const auto same = [&e](const CoopBossWatch::AimRead& r) { return r.key == e.first; };
        return std::none_of(reads.begin(), reads.end(), same) &&
               std::none_of(helper_reads.begin(), helper_reads.end(), same) &&
               std::none_of(copy_reads.begin(), copy_reads.end(), same);
    });
    return call;
}

// fix-king-dodongo-bomb-eaten-0152 (coop_weak_point.h "his bomb slot"): our King Dodongo's inhale pulls only the bomb
// in his Target slot 5, which his brain fills with a bomb our own Link pulled out. A bomb taken from another player
// for his mouth is put there with the game's own calls, one a frame, when no other call of this frame goes. What the
// slot holds is said when it changes, with the key off too.
void MouthSlotFrame(CoopPuppet::Guest& guest, std::uint64_t main_base,
                    const std::vector<std::pair<std::uint64_t, std::string>>& bosses,
                    std::optional<CoopPuppet::Call>& call) {
    namespace A = CoopBossWatch::aim_addr;
    static const bool on = [] {
        const bool key = CoopWeakPoint::KeyOn(std::getenv("LICHII_COOP_BOSS_BOMB_TARGET"));
        LOG_INFO(Core, "coop: weak point: a bomb taken for our King Dodongo's mouth: {}",
                 key ? "put in his bomb slot (Target slot 5), so his inhale pulls it"
                     : "not put in his bomb slot (LICHII_COOP_BOSS_BOMB_TARGET=0)");
        return key;
    }();
    static CoopWeakPoint::BombSlotLog slot_log;
    static std::uint64_t said_bomb = 0;
    static std::uint32_t said_refilled = 0;
    static std::size_t lines = 0;
    g_mouth_call = false;
    const std::uint64_t now_us = CoopEvery::NowUs();
    std::uint64_t boss = 0, slot_at = 0, holds = 0;
    for (const auto& [key, name] : bosses) {
        std::uint64_t table = 0, target = 0;
        if (!CoopWeakPoint::EatsBombs(name) || !CoopActorLive::LiveIn(guest, key) ||
            !guest.Read(key + A::kActorComponents, &table, 8) || table == 0 ||
            !guest.Read(table + A::kComponentTarget, &target, 8) || target == 0) {
            continue;
        }
        boss = key;
        slot_at = CoopWeakPoint::BombSlotAt(target);
        break;
    }
    const auto read = [&guest](std::uint64_t a, void* o, std::size_t n) { return guest.Read(a, o, n); };
    if (boss != 0) {
        std::array<std::uint8_t, A::kSlotSize> slot{};
        if (!guest.Read(slot_at, slot.data(), slot.size())) return;
        std::uint64_t record = 0;
        std::uint32_t generation = 0;
        std::memcpy(&record, &slot[A::kSlotLinkRecord], 8);
        std::memcpy(&generation, &slot[A::kSlotLinkGeneration], 4);
        const std::uint8_t kind = slot[A::kSlotKind];
        holds = CoopBossWatch::SlotLinkActor(kind, record, generation, read).value_or(0);
        auto bombs = CoopWeakPoint::TheMouthBombs().Now(now_us);
        std::erase_if(bombs, [&guest](const CoopWeakPoint::MouthBomb& b) { return !CoopActorLive::LiveIn(guest, b.actor); });
        if (const auto line = slot_log.Step(kind, holds, bombs)) LOG_INFO(Core, "coop: weak point: {}", *line);
        const bool inhales = CoopWeakPoint::TheMouth().Now(now_us).has_value();
        if (const auto pick = CoopWeakPoint::PickForSlot(holds, bombs); pick && inhales) {
            if (on) TheMouthRefiller().Ask(boss, slot_at, 0, pick->actor, now_us);
            if (said_bomb != pick->actor && lines < CoopWeakPoint::BombSlotLog::kLines) {
                said_bomb = pick->actor;
                ++lines;
                LOG_INFO(Core, "coop: weak point: bomb slot: the taken bomb #{:#x} (actor {:#x}, {}) is before our inhaling "
                         "King Dodongo and his brain has not picked it (slot kind {}, no live actor): {}",
                         pick->id, pick->actor, pick->ours ? "ours" : "asked for", kind,
                         on ? "put in his bomb slot" : "left (LICHII_COOP_BOSS_BOMB_TARGET=0): his inhale will not pull it");
            }
        }
    }
    if (call) return;  // this frame's call is another's: ours goes next frame
    // His brain picked a bomb itself since we asked: its pick stays.
    if (TheMouthRefiller().Pending() == CoopBossAim::Refiller::Step::none &&
        CoopWeakPoint::SlotIsHis(holds, TheMouthRefiller().AskedActor())) {
        TheMouthRefiller().Forget();
    }
    std::string said;
    const auto write = [&guest](std::uint64_t a, const void* i, std::size_t n) { return guest.Write(a, i, n); };
    // The ask's addresses against this frame's: our boss's slot, and the bomb while its actor lives.
    const auto resolve = [&](std::uint64_t asked_boss, std::uint8_t) {
        const std::uint64_t bomb = TheMouthRefiller().AskedActor();
        return CoopBossAim::Refiller::Now{asked_boss == boss ? slot_at : 0,
                                          bomb != 0 && CoopActorLive::LiveIn(guest, bomb) ? bomb : 0};
    };
    if (const auto step = TheMouthRefiller().Next(main_base, now_us, resolve, read, write, &said)) {
        CoopPuppet::Call c;
        c.function = step->function;
        c.x[0] = step->x[0];
        c.x[1] = step->x[1];
        c.x[2] = step->x[2];
        call = c;
        g_mouth_call = true;
    }
    if (!said.empty() && lines < CoopWeakPoint::BombSlotLog::kLines) {
        ++lines;
        if (const auto at = said.find("slot 0"); at != std::string::npos) said.replace(at, 6, "his bomb slot");
        if (const auto at = said.find("the player"); at != std::string::npos) said.replace(at, 10, "the bomb");
        LOG_INFO(Core, "coop: weak point: bomb slot: {}", said);
    }
    if (const std::uint32_t n = TheMouthRefiller().Refilled(); n != said_refilled) {
        said_refilled = n;
        if (lines < CoopWeakPoint::BombSlotLog::kLines) {
            ++lines;
            LOG_INFO(Core, "coop: weak point: bomb slot: the taken bomb is in his bomb slot ({} so far): his inhale pulls "
                     "it while it is in his reach (DodongoCommon_IsVacuumBomb=1, then 'BombEat')", n);
        }
    }
}
}  // namespace

// design-boss-target-steer-0142 phase 0 (proof N1-N3; coop_boss_watch.h AimWatch): read, once a calc frame. Phase 1
// (CoopBossAim): a steered boss's slot 0 is set to the player it goes at (Steer below), returned as the one game call
// of this frame (ActorLink::Set), and its hits on other players' real-Player copies go to their games.
// G1: the game call AimFrame returned came back (x0): the refill's malloc gives its block, each step its next.
void AimCallDone(std::uint64_t result) {
    if (std::exchange(g_mouth_call, false)) {
        TheMouthRefiller().Done(result);  // fix-king-dodongo-bomb-eaten-0152: his bomb slot's step
        return;
    }
    TheRefiller().Done(result);
}

std::optional<CoopPuppet::Call> AimFrame(CoopPuppet::Guest& guest, std::uint64_t main_base) {
    namespace A = CoopBossWatch::aim_addr;
    std::vector<std::pair<std::uint64_t, std::string>> bosses, copies, helpers, helper_copies;
    std::map<std::uint64_t, std::uint64_t> signs;
    std::map<std::uint64_t, std::optional<bool>> attacks;
    {
        std::lock_guard lock(aim_mutex);
        bosses = aim_bosses;
        signs = aim_signs;
        attacks = aim_attacks;
        copies = aim_copies;
        helpers = aim_helpers;
        helper_copies = aim_helper_copies;
    }
    {
        // design-boss-target-all-0151 T1 (FIGHT KEEP): where steered bosses fight here, ours and copies of others', for
        // the puppet side's park (a remote player in that area keeps their real Player at their place).
        std::vector<CoopPuppet::Vec3> fight;
        for (const auto* list : {&bosses, &copies}) {
            for (const auto& [key, name] : *list) {
                if (!CoopBossAim::Steered(name)) continue;
                if (const auto at = PlaceOf(guest, key)) fight.push_back(*at);
            }
        }
        // fix-meg-height-0152: whose real-Player copy a boss of ours that searches by itself holds as its target.
        std::uint32_t held = 0;
        const auto& bodies_of = CoopPuppet::TheDirector();
        for (const auto& [key, name] : bosses) {
            if (!CoopBossAim::HoldsTargetBody(name) || !CoopActorLive::LiveIn(guest, key)) continue;
            const std::uint64_t target =
                CoopBossWatch::SlotZeroActor(key, [&guest](std::uint64_t at, void* out, std::size_t size) {
                    return guest.Read(at, out, size);
                }).value_or(0);
            for (std::uint8_t n = 1; target != 0 && n <= coop::protocol::kMaxPlayers; ++n) {
                if (bodies_of.NativeDressedActor(n) == target) held |= 1u << n;
            }
        }
        static std::uint32_t held_was = 0;
        static std::uint32_t held_said = 0;
        if (held != held_was && ++held_said <= 32) {
            LOG_INFO(Core, "coop: boss aim: players whose copy our boss holds by its own search: bits {:#x} (was {:#x}): "
                     "kept at their place, never parked above it", held, held_was);
        }
        held_was = held;
        CoopPuppet::SetFightPlaces(std::move(fight), held, !helpers.empty() || !helper_copies.empty());
    }
    // Phase 1, copy side: the owner's boss hit our Link's real-Player copy in its game: our own game takes that hit
    // (its shield, i-frames and fairy are its own, as a PvP hit). With the owner's kind words (aim_kinds) the game's
    // own hit of that kind (HurtOurLinkNative: its knockback, burn, freeze or shock); else the plain hurt.
    for (const auto& given : CoopBossAim::TheBoard().TakeOurs()) {
        // The native ask is dropped while the hit replay is off (LICHII_COOP_OBJECTS_HIT_REPLAY / _PVP_REPLAY 0).
        const auto kind = CoopObjects::NativeHitsOn() ? CoopBossAim::Board::NativeKind(given) : std::nullopt;
        if (kind) {
            CoopObjects::HurtOurLinkNative(given.quarters, given.at, given.from, *kind, 0, CoopPvp::Refused::drop);
        } else {
            CoopObjects::HurtOurLink(given.quarters, given.at, given.from, CoopPvp::Refused::drop);
        }
        LOG_INFO(Core, "coop: boss aim: the owner's boss hit our real-Player copy in its game (hit {}): we take {} "
                 "quarters ({})", given.seq, given.quarters, kind ? "HurtOurLinkNative" : "HurtOurLink");
    }
    // Other players' bodies here: their real Player wearing their look (the real-Player copy), else their pack
    // puppet seen by enemies and their live _Pvp bodies (a twin is the real Player too when it is the dressed one).
    std::vector<CoopBossWatch::AimBody> bodies;
    const auto& director = CoopPuppet::TheDirector();
    for (std::uint8_t n = 1; n <= coop::protocol::kMaxPlayers; ++n) {
        const std::uint64_t real = LiveCopy(guest, director.NativeDressedActor(n), n);
        for (const std::uint64_t actor :
             {real, director.LivePvpActor(n), director.LivePvpParkedActor(n), director.LiveSeenActor(n)}) {
            if (actor == 0 || std::any_of(bodies.begin(), bodies.end(),
                                          [actor](const CoopBossWatch::AimBody& b) { return b.actor == actor; })) {
                continue;
            }
            CoopBossWatch::AimBody b{actor, 0, n, actor == real};
            std::uint64_t table = 0;
            if (guest.Read(actor + A::kActorComponents, &table, 8) && table != 0) {
                guest.Read(table + CoopBossNative::addr::kComponentLife, &b.life, 8);
            }
            bodies.push_back(b);
        }
    }
    // No boss of ours or nobody else's body here (solo never has a walk): nothing read, nothing published, but a
    // fight that was watched still gets its end line.
    std::vector<CoopBossWatch::AimRead> reads, copy_reads, helper_reads, taken_reads;
    std::vector<std::uint64_t> keys, handed_over, fighting;
    std::map<std::uint64_t, std::uint64_t> slot_links;  // boss -> its slot 0's ActorLink (phase 1's Set)
    const std::uint64_t link = LiveCopy(guest, CoopObjects::OurLinkActor().value_or(0), 0);
    const auto read_slot = [&](std::uint64_t key, const std::string& name) -> std::optional<CoopBossWatch::AimRead> {
        std::uint64_t table = 0, target = 0;
        std::array<std::uint8_t, A::kSlotSize> slot{};
        // The walk's list may be older than the boss (a save load): no slot of a deleted one is read or set.
        if (!CoopActorLive::LiveIn(guest, key)) return std::nullopt;
        if (!guest.Read(key + A::kActorComponents, &table, 8) || table == 0 ||
            !guest.Read(table + A::kComponentTarget, &target, 8) || target == 0 ||
            !guest.Read(target + A::kSlots, slot.data(), slot.size())) {
            return std::nullopt;
        }
        slot_links[key] = target + A::kSlots + CoopBossAim::kSlotLink;
        CoopBossWatch::AimRead r;
        r.key = key;
        r.actor = name;
        std::memcpy(&r.record, &slot[A::kSlotLinkRecord], 8);
        std::memcpy(&r.generation, &slot[A::kSlotLinkGeneration], 4);
        std::memcpy(&r.flags, &slot[A::kSlotFlags], 4);
        std::memcpy(&r.since_set, &slot[A::kSlotSinceSet], 4);
        r.kind = slot[A::kSlotKind];
        r.affiliation = slot[A::kSlotAffiliation];
        r.target = CoopBossWatch::SlotLinkActor(r.kind, r.record, r.generation,
                                                [&guest](std::uint64_t at, void* out, std::size_t size) {
                                                    return guest.Read(at, out, size);
                                                })
                       .value_or(0);
        r.who = CoopBossWatch::Classify(r.target, link, bodies, &r.player);
        r.seen_word = slot[A::kSlotSeenWord];
        if (std::uint8_t on = 0; guest.Read(target + A::kTargetOn, &on, 1)) r.target_on = on;
        namespace N = CoopBossNative::addr;
        if (std::uint32_t mask = 0; guest.Read(key + N::kActorRequestMask, &mask, 4)) {
            r.request_mask = mask & (N::kActorUpdateGate | N::kActorCalcSkip);  // (its other bits stop no update)
            // (the list starts with a blank)
            if (*r.request_mask != 0) r.requests = CoopFormAnchor::RequestList(guest, key).substr(1);
        }
        std::uint64_t bsa = 0;
        std::uint32_t kind = 0;
        if (guest.Read(table + N::kComponentBsa, &bsa, 8) && bsa != 0 && guest.Read(bsa + N::kBsaUpdateKind, &kind, 4)) {
            r.update_kind = kind;
        }
        return r;
    };
    // No boss of ours or nobody else's body here (solo never has a walk): nothing read, nothing published, but a
    // fight that was watched still gets its end line.
    // G1 (design-boss-twinrova-ganondorf-0144): with nobody else here, slot 0 is still read for the keeper's refill
    // (boss_steer_all), but those reads go to Steer only: no watch line, no contact, as before.
    const bool lone = bodies.empty();
    static const bool keep_lone = CoopCoreSwitches::BossSteerAll();
    if (!bosses.empty() && (!lone || keep_lone)) {
        for (const auto& [key, name] : bosses) {
            if (auto r = read_slot(key, name)) {
                reads.push_back(std::move(*r));
                if (!lone) keys.push_back(key);
            }
        }
    }
    if (!copies.empty() && AimOn()) {
        for (const auto& [key, name] : copies) {
            if (!CoopBossAim::Steered(name)) continue;
            if (auto r = read_slot(key, name)) copy_reads.push_back(std::move(*r));
        }
    }
    if (!lone && AimOn()) {  // larvae-targets (with nobody else here the game's own choice stands)
        for (const auto& [key, name] : helpers) {
            if (auto r = read_slot(key, name)) {
                helper_reads.push_back(std::move(*r));
                keys.push_back(key);
            } else {
                static LineCounts unread_lines;
                std::uint32_t& unread = LinesOf(unread_lines, name);
                if (++unread <= 4 || unread % 1000 == 0) {
                    LOG_INFO(Core, "coop: boss helper: {} {:#x} not shared out: its target slot does not read ({} so far)",
                             name, key, unread);
                }
            }
        }
        for (const auto& [key, name] : helper_copies) {
            if (auto r = read_slot(key, name)) copy_reads.push_back(std::move(*r));
        }
    }
    if (AimOn()) {
        // A253, A261; NEXT2-274: with another player here every enemy of ours, one that never attacked yet too.
        for (const auto& t : lone ? CoopBossNative::TheTable().OurFights() : CoopBossNative::TheTable().OurEnemies()) {
            // (solo: nobody else's body to go at; one that went at a body is read on while its player loads back in)
            if (!t.taken && lone && !TheTakenWatch().Watches(t.actor)) continue;
            // Not the steered (Steer's), nor a boss kept off the steer list for a reason (kNotSteered: Twinrova and the
            // sisters, Dark Link, Dead Hand's grab, the Gerudo thieves): its slot 0 and that body stay as they were.
            if (CoopBossAim::Steered(t.name) || CoopBossAim::NotSteeredWhy(t.name)) continue;
            // Nor a small enemy of a boss's fight that is shared out this frame (HelperShare gives it its player).
            if (std::any_of(helper_reads.begin(), helper_reads.end(),
                            [&t](const CoopBossWatch::AimRead& h) { return h.key == t.actor; })) {
                continue;
            }
            if (auto r = read_slot(t.actor, t.name)) {
                taken_reads.push_back(std::move(*r));
                if (t.taken) handed_over.push_back(t.actor);
                if (t.fights) fighting.push_back(t.actor);
            }
        }
        std::uint32_t aimed = CoopBossAim::TheWokenBy().Hitters();
        for (const auto& r : taken_reads) {
            if (r.target != 0 && r.who == CoopBossWatch::AimWho::copy && r.player < 32) aimed |= 1u << r.player;
        }
        CoopPuppet::SetAimedPlayers(aimed);
    }
    CoopBossWatch::TheAimContacts().Publish(bodies, keys);
    const auto contacts = CoopBossWatch::TheAimContacts().Take();
    std::optional<CoopPuppet::Call> call;
    if (AimOn()) {
        call = Steer(guest, main_base, link, reads, helper_reads, copy_reads, bodies, contacts, slot_links, signs,
                     attacks, taken_reads, handed_over, fighting);
    }
    MouthSlotFrame(guest, main_base, bosses, call);  // fix-king-dodongo-bomb-eaten-0152
    if (lone) reads.clear();  // G1: the keeper's only
    for (auto& r : reads) r.reasserts = TheAimGate().Reasserts(r.key);  // fix-boss-target-t1b-0151: the end line's
    // fix-darklink-nonowner-idle-0152: a mirror boss's copy runs its own AI: who it goes at is watched (the log only) too.
    if (!lone) {
        for (const auto& [key, name] : copies) {
            if (name != CoopBossMirror::kBoss || !CoopBossNative::TheTable().Mirrors(name)) continue;
            if (auto r = read_slot(key, name)) reads.push_back(std::move(*r));
        }
    }
    std::vector<std::string> lines;
    {
        std::lock_guard lock(aim_mutex);
        for (const auto& line : TheUpdateWatch().Step(reads, copy_reads)) LOG_INFO(Core, "coop: {}", line);
        if (reads.empty() && contacts.empty() && TheAimWatch().Watched() == 0) return call;
        lines = TheAimWatch().Step(CoopEvery::NowUs(), reads, contacts);
    }
    for (const auto& line : lines) {
        LOG_INFO(Core, "coop: {}", line);
    }
    return call;
}

bool Fighting() {
    const auto phase = TheGlue().sync.phase();
    return phase == Sync::Phase::intro || phase == Sync::Phase::fight || phase == Sync::Phase::outro;
}

std::uint32_t Visits() { return TheGlue().sync.Visits(); }

const Room* FightRoomIn(std::string_view scene) {
    return TheGlue().scenes.FightRoomIn(scene);
}

bool AskSceneChange(Core::System& system, std::uint64_t main_base, std::string_view scene,
                    std::string_view start) {
    return main_base != 0 && Glue::SetScene(system, main_base, scene, start);
}

bool MoveLink(Core::System& system, std::uint64_t main_base, const Vec& to) {
    return main_base != 0 && TheGlue().on && TheGlue().AskMove(system, main_base, to);
}

bool FaceLink(Core::System& system, std::uint64_t main_base, float x, float z) {
    return main_base != 0 && TheGlue().on && TheGlue().AskFace(system, main_base, x, z);
}

std::optional<std::array<float, 9>> LinkRotation(Core::System& system, std::uint64_t main_base) {
    if (main_base == 0) {
        return std::nullopt;
    }
    CoopHook::EmulatorMemory memory(system.ApplicationMemory(), main_base);
    const auto actor = coop::host::PlayerReader(memory).find_player_actor();
    std::array<float, 9> rows{};
    if (!actor || !memory.read(*actor + kActorRotation,
                               std::span<std::uint8_t>(reinterpret_cast<std::uint8_t*>(rows.data()), sizeof rows))) {
        return std::nullopt;
    }
    return rows;
}

GanonIntro OwnGanonIntro() {
    return TheGlue().ganon_intro;
}

bool ForceSkip(std::uint64_t main_base) {
    if (main_base == 0 || !TheGlue().on) {
        return false;
    }
    TheGlue().mover.WantSkip(main_base);
    return true;
}

SkipResult LastSkip() {
    return TheGlue().mover.Last();
}

void OnEvent(const coop::net::Event& event) {
    // fix-rejoin-stale-save-0143 round 2: the host's save load came in (FLAG_RESET, client.cpp EventKind::flag_reset);
    // the deaths told after it are after that load, so the frame's clear for it (ForgetFights) keeps them (a
    // rejoiner is told them right after the load it missed).
    if (event.kind == coop::net::EventKind::flag_reset) {
        CoopBossBeaten::TheRecord().MarkReset();
    }
    if (event.kind == coop::net::EventKind::message) {
        TheGlue().sync.Receive(event.message);
        TheGlue().scenes.Receive(event.message);
        // Row 159: the host's save load, its bosses alive. Taken off the record here, on the thread that adds to
        // it, so a death proven before it never outlives it; the hook's frame rewinds our game (Apply::HostAlive).
        // Only a boss that died this session is rewound: one a guest's own save beat before stays its own.
        if (const auto* alive = std::get_if<coop::protocol::BossAlive>(&event.message)) {
            CoopBossBeaten::Record& record = CoopBossBeaten::TheRecord();
            const auto here = static_cast<std::uint16_t>(alive->alive & record.SeenMask());
            record.Remove(here);
            CoopBossBeaten::TheHostAlive().Put(coop::protocol::BossAlive{alive->player_number, alive->known, here});
            LOG_INFO(Core, "coop: boss: the host's save holds bosses {:#05x} alive (of {:#05x} read; died this "
                           "session: {:#05x})",
                     alive->alive, alive->known, here);
        }
        const auto* m = std::get_if<coop::protocol::BossRoom>(&event.message);
        if (m != nullptr && m->state != coop::protocol::BossState::in_room) {
            LOG_INFO(Core, "coop: boss: player {} says {} for {}", m->player_number, static_cast<int>(m->state),
                     m->scene);
        }
        // G2: a proven death of a dungeon boss (another game took its death event, or the server's record of one
        // for a player who joins; never a player's BOSS_ROOM defeated, maybe a guess). A game whose own flags lack
        // it gets its beaten set at a scene outside the boss's (coop_boss_beaten.h, coop_hook.cpp).
        if (const auto room = CoopBossBeaten::ProvenDeath(event.message);
            room && !CoopRogueDirector::RunOn() &&  // (design-rogue-bosses B3: never a run's boss)
            CoopBossBeaten::TheRecord().Add(*room)) {
            // fix-283: the slow presents of the next 10 s say which part of our frame work (coop_frame_top.h)
            CoopFrameTop::TheWindow().Open(CoopFrameTop::Why::boss_kill, CoopFrameTop::NowUs());
            LOG_INFO(Core, "coop: boss: the group beat the boss of room {}: kept for this session", *room);
        }
    }
}

namespace {
void ResetFights(Glue& g) {
    g.sync.Reset();
    g.scenes.Reset();
    CoopBossScenes::RefusedDeaths().store(0, std::memory_order_release);
    CoopBossScenes::HeldAsks().store(0, std::memory_order_release);
    CoopBossScenes::HallFight().store(false, std::memory_order_release);
    g.readiness.Reset();
}
} // namespace

void OwnLoadIn() {
    Glue& g = TheGlue();
    ResetFights(g);
    g.own_loads.Decides();
}

void OwnSaveLoaded() {
    TheGlue().own_loads.Loaded();
}

void ForgetFights(bool guest) {
    Glue& g = TheGlue();
    // fix-gohma-guest-pulled-0152: the host's FLAG_RESET can come after it walked into the boss room of the save it
    // loaded: that fight is the new save's (OwnLoadIn forgot the old ones). Forgotten in the middle, it was started
    // again with an intro that has no end.
    const bool keep = g.own_loads.Keeps(guest, g.sync.InRoom());
    if (keep) {
        LOG_INFO(Core, "coop: boss: our Link is in a boss room since our save load: this fight is kept");
    } else {
        ResetFights(g);
    }
    g.max_life_cap.reset();
    CoopBossBeaten::TheRecord().Clear(guest);  // bosses beaten after that save are alive again (G2, as #52)
    {
        std::lock_guard lock(watch_mutex);
        TheWatch().Forget();  // bsc-watch: those fights' tallies end without a line
        TheAsks().Forget();   // design-boss-event-flag-0142 P0
    }
    {
        std::lock_guard lock(aim_mutex);
        aim_bosses.clear();
        aim_copies.clear();
        aim_helpers.clear();
        aim_helper_copies.clear();
        TheUpdateWatch().Forget();
        TheAimWatch().Forget();  // design-boss-target-steer-0142 phase 0: no end lines for a forgotten fight
        aim_forget.store(true, std::memory_order_release);  // the calc thread's own (Steer): policy, first pick, ...
        g_forget_refill.store(true);  // fix-crash-gohma-fight-update-0152: G1's ask of the old save's boss
        CoopBossRally::TheRally().Forget();  // design-boss-rally-0151 P-C
        CoopBossTail::TheTail().Forget();
        CoopBossDown::TheBudget().Forget();   // the downs' starts are the old save's
        CoopBossFights::ForgetFights();
        CoopBossGroup::TheCounter().Forget();
        CoopBossSistersHold::TheHold().Forget();
        CoopBossAim::TheBoard().Forget();
        CoopBossAsk::TheBook().Forget("the host loaded a save");  // design-boss-event-flag-0142 P1
    }
    LOG_INFO(Core, "coop: boss: the host loaded a save: the fights this session knew are forgotten");
}

void SetMaxLife(std::optional<std::int32_t> max_life) {
    TheGlue().max_life = max_life;
}

void NoteMaxLifeFromOthers(std::int32_t max_life) {
    TheGlue().max_life_from_others = max_life;
}

std::optional<std::int32_t> TakeMaxLifeWrite() {
    return std::exchange(TheGlue().max_life_write, std::nullopt);
}

std::optional<std::int32_t> MaxLifeCap() {
    return TheGlue().max_life_cap;
}

// The autotest's `event NAME` (WantEvent): the play-test bridge's PlayNow asks it from the calc thread, so it has
// its own lock (the glue's `wanted` is the present thread's).
namespace {
std::mutex g_test_events_mutex;
std::vector<std::string> g_test_events;
} // namespace

std::vector<std::string> TakeWantedEvents() {
    auto out = std::exchange(TheGlue().wanted, {});
    std::lock_guard lock(g_test_events_mutex);
    for (auto& name : g_test_events) {
        out.push_back(std::move(name));
    }
    g_test_events.clear();
    return out;
}

std::vector<std::pair<std::string, std::uint64_t>> TakeDoorAsks() {
    return std::exchange(TheGlue().door_asks, {});
}

std::vector<std::string> TakeRushEndAsks() {
    return std::exchange(TheGlue().rush_end_asks, {});
}

void AskLost(std::string_view name) {
    TheGlue().scenes.Lost(name);
}

std::vector<std::pair<std::string, std::string>> TakeBodyAsks() {
    return std::exchange(TheGlue().body_asks, {});
}

std::vector<std::pair<std::string, std::array<float, 3>>> TakeAskerAsks() {
    return std::exchange(TheGlue().asker_asks, {});
}

void WantEvent(std::string name) {
    std::lock_guard lock(g_test_events_mutex);
    g_test_events.push_back(std::move(name));
}

bool DeathMayRun(std::uint8_t boss) {
    return TheGlue().scenes.DeathMayRun(boss);
}

const char* DeathHold(std::uint8_t boss) {
    return TheGlue().scenes.DeathHold(boss);
}

DeathScenes DeathScenesOf(std::uint8_t boss) {
    const auto& scenes = TheGlue().scenes;
    return {scenes.OutroRan(boss), scenes.phase(boss) == CoopBossScenes::Director::Phase::outro};
}

std::vector<std::string> TakeLines() {
    return std::exchange(TheGlue().lines, {});
}

} // namespace CoopBoss

namespace CoopBossFights {
namespace {

// The boss's room, or for Ganondorf, who has none in the table, an id of his name (FNV-1a; the server keeps it per
// scene).
CoopEnhance::Key KeyOf(std::string_view boss) {
    for (const CoopBoss::Room& room : CoopBoss::Rooms()) {
        for (const std::string_view body : CoopBoss::Bodies(room)) {
            if (body == boss) return {CoopEnhance::Kind::boss_room, room.index};
        }
    }
    std::uint64_t id = 0xcbf29ce484222325;
    for (const char c : boss) id = (id ^ static_cast<std::uint8_t>(c)) * 0x100000001b3;
    return {CoopEnhance::Kind::enemy, id};
}

}  // namespace

void WalkFights(std::vector<Fights::Body> here) {
    const bool fight_runs = CoopBoss::TheGlue().sync.phase() == CoopBoss::Sync::Phase::fight;
    for (Fights::Body& b : here) {
        if (const CoopEnhance::Key key = KeyOf(b.boss); key.kind == CoopEnhance::Kind::boss_room) {
            b.begun = fight_runs;
            b.group = key.id + 1;
        }
    }
    for (const std::string& boss : TheFights().Walk(here)) CoopEnhance::End(KeyOf(boss));
    for (const Fights::Body& b : here) {
        // (Ganondorf: everyone in his scene counts, the server never takes more than are there)
        if (TheFights().Begun(b.boss)) {
            TheFights().Told(b.boss, CoopEnhance::ForFight(KeyOf(b.boss), coop::protocol::kMaxPlayers, true).on);
        }
    }
}

void HurtFight(std::string_view boss) { CoopEnhance::Hurt(KeyOf(boss)); }

void ForgetFights() {
    for (const std::string& boss : TheFights().Forget()) CoopEnhance::End(KeyOf(boss));
}

}  // namespace CoopBossFights
