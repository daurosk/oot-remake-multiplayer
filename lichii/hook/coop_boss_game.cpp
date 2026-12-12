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

#include "coop_boss.h"
#include "coop_boss_beaten.h"
#include "coop_caller_orders.h"
#include "coop_boss_native.h"
#include "coop_event_refused.h"  // design-pause-run-v2 phase 3: BossEventHolds
#include "coop_boss_scenes.h"
#include "coop_boss_watch.h"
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
#include <string>
#include <utility>
#include <variant>
#include <vector>

#include "common/logging.h"
#include "core/core.h"
#include "core/memory.h"
#include "coop/host/flags.hpp"
#include "coop/host/game_flags.hpp"
#include "coop/host/player_reader.hpp"
#include "coop/host/session.hpp"
#include "coop/net/client.hpp"
#include "coop_flags.h"
#include "coop_puppet.h"
#include "coop_svc.h"
#include "coop_frame_top.h"
#include "coop_every.h"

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
    std::optional<std::int32_t> max_life;          // set by the hook (SetMaxLife)
    std::atomic<std::int32_t> max_life_from_others{0};   // the maximum another game's pickup gave us (0 none)
    std::optional<std::int32_t> max_life_write;    // for the hook (TakeMaxLifeWrite)
    std::optional<std::int32_t> max_life_cap;      // for the hook (MaxLifeCap)
    std::vector<std::string> wanted;               // events for the live-event requester (TakeWantedEvents)
    std::mutex searched_mutex;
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
    std::optional<std::string> entry_scene;  // the last scene seen (scene loads during an entry's wait)
    void EntryLine(const Local& local, std::uint64_t at_us);

    Glue() {
        on = Env("LICHII_COOP_BOSS") != "0";
        scenes_on = Env("LICHII_COOP_BOSS_SCENES") != "0";
        by_scene = Env("LICHII_COOP_BOSS_MOVE") != "matrix";
        const auto d = Env("LICHII_COOP_DEBUG_BOSS");
        debug = !d.empty() && d != "0";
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

    bool Scenes(Core::System& system, std::uint64_t main, const Local& local, bool event,
                coop::host::Session* session, std::uint64_t now_us);

    void Frame(Core::System& system, std::uint64_t main, const std::optional<std::string>& scene,
               const std::optional<coop::protocol::Vec3>& position, bool event, std::optional<bool> shut_in,
               coop::host::Session* session, std::uint64_t now_us) {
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
            max_life_cap.reset();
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
        local.shut_in = shut_in;
        if (scene) {
            if (const Room* room = RoomOfScene(*scene)) {
                local.boss_alive = CoopObjects::LastBossAlive(Bodies(*room));
                local.boss_made = CoopObjects::LastBossAlive(AppearBodies(*room));  // row 361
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
                const bool ready =
                    readiness.Step(room->index, intro, CoopObjects::LastBossPreBattle(Bodies(*room)), in_intro,
                                   CoopObjects::LastBossHurt(Bodies(*room))) &&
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
        Actions act = sync.Tick(local, now_us);
        // With the area's rules on (Scenes below returns true then) the older dungeon-wide pull is dropped, so its
        // "moving in (try N)" / "could not move into" lines would tell of a move that never happens (big-run-0115
        // hs-gohma-native: B at the dungeon's entrance, outside the boss's area, logged 5 tries and stayed put).
        const bool area_rules = scenes_on && CoopLiveEvents::TheGameRequests().Live();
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
    if (!scenes_on || !requests.Live()) {
        max_life_cap.reset();
        CoopBossNative::TheTable().SetDying({});
        CoopObjects::SetDyingBosses({});
        CoopBossScenes::RefusedDeaths().store(0, std::memory_order_release);  // (no Director: nothing refused)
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
            LOG_INFO(Core, "coop: boss: the game asked the event '{}' ({})", r.name, r.taken ? "taken" : "not taken");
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
    CoopBossScenes::Local here;
    here.scene = local.scene;
    here.position = local.position;
    here.event = event;
    here.self = local.self;
    here.max_life = max_life;
    here.max_life_from_others = max_life && *max_life == max_life_from_others.load();
    if (local.scene) {
        for (const auto& room : CoopBoss::Rooms()) {  // the scene's boss (a dungeon has one boss room)
            if (room.scene == *local.scene) {
                here.boss_ours = CoopObjects::LastBossOurs(CoopBoss::Bodies(room));
                here.boss_alive = CoopObjects::LastBossAlive(CoopBoss::Bodies(room));
                here.boss_made = CoopObjects::LastBossAlive(CoopBoss::AppearBodies(room));  // row 361
                break;
            }
        }
    }
    CoopBossScenes::Actions a = scenes.Tick(here, ours, now_us);
    // (one death cutscene per game: the event request refuses a played death while we are in its area)
    CoopBossScenes::RefusedDeaths().store(a.refuse_deaths, std::memory_order_release);
    // Player report #105 (a black screen after Gohma's death): once her death has begun in any game, our copy is
    // no copy any more; its own game runs its death (the setting we ask it, its warp and its container).
    std::vector<std::string> dying;
    if (local.scene) {
        for (const auto& room : CoopBoss::Rooms()) {
            // enemies-dying-01111: also where the director's own area is not the room's dungeon scene (the boss
            // rush's DodongoStage: King Dodongo's copy there was never named dying, and B replayed A's killing
            // blow on it ~50 times, run 20261122-092813).
            if (scenes.phase(room.index) >= CoopBossScenes::Director::Phase::outro &&
                (room.scene == *local.scene || scenes.DeathBegunHere(room.index, here))) {
                for (const auto body : CoopBoss::Bodies(room)) dying.emplace_back(body);
            }
        }
    }
    CoopObjects::SetDyingBosses(dying);
    CoopBossNative::TheTable().SetDying(std::move(dying));
    for (const auto& line : a.log) {
        LOG_INFO(Core, "coop: boss: {}", line);
    }
    if (a.play) {
        wanted.push_back(std::move(*a.play));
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
CoopBossWatch::AimWatch& TheAimWatch() {
    static CoopBossWatch::AimWatch watch;
    return watch;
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
                }
            }
        }
    }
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
        scenes[i].beaten = i < 8 ? TheGlue().sync.Defeated(b)
                                 : std::find(beaten.begin(), beaten.end(), b) != beaten.end();
    }
    {
        // design-boss-target-steer-0142 phase 0: the bosses (and own-owner parts) this game owns, alive: AimFrame's.
        std::vector<std::pair<std::uint64_t, std::string>> ours;
        for (const auto& r : walk->reads) {
            if (!r.copy && r.owner != 0 && !r.dead) ours.emplace_back(r.key, r.actor);
        }
        std::lock_guard aim_lock(aim_mutex);
        aim_bosses = std::move(ours);
    }
    std::lock_guard lock(watch_mutex);
    for (const auto& line : TheWatch().Step(walk->at_us, event_running, walk->reads, scenes)) {
        LOG_INFO(Core, "coop: {}", line);
    }
}

} // namespace

void Frame(Core::System& system, std::uint64_t main_base, const std::optional<std::string>& scene,
           const std::optional<coop::protocol::Vec3>& position, bool event_running, std::optional<bool> shut_in,
           coop::host::Session* session, std::uint64_t server_now_us) {
    // Native boss sync: during our event a copy boss runs its own changes (the intro's, the death's; boss-fix).
    // design-pause-run-v2 phase 3 (appendix D2.3): not when the game left every boss actor of ours out of the event
    // (the event run's gate refused their pause: a sign, Navi, a text in the boss room): the fight goes on, the copies
    // stay on their owner's changes. None refused (solo, option off, the emulator, the intro, the death): as before.
    bool boss_event = main_base != 0 && event_running;
    if (boss_event && CoopEventRefused::TheSet().Size() != 0) {
        const auto actors = CoopBossNative::TheTable().Actors();
        std::size_t refused = 0;
        for (const std::uint64_t a : actors) {
            if (CoopEventRefused::TheSet().Has(a)) ++refused;
        }
        boss_event = CoopEventRefused::BossEventHolds(true, actors.size(), refused);
    }
    CoopBossNative::TheTable().SetEvent(boss_event);
    TheGlue().Frame(system, main_base, scene, position, event_running, shut_in, session, server_now_us);
    Watch(event_running, scene);
}

// design-boss-target-steer-0142 phase 0 (proof N1-N3; coop_boss_watch.h AimWatch): read only, once a calc frame.
void AimFrame(CoopPuppet::Guest& guest) {
    namespace A = CoopBossWatch::aim_addr;
    std::vector<std::pair<std::uint64_t, std::string>> bosses;
    {
        std::lock_guard lock(aim_mutex);
        bosses = aim_bosses;
    }
    // Other players' bodies here: their real Player wearing their look (the real-Player copy), else their pack
    // puppet seen by enemies and their live _Pvp bodies (a twin is the real Player too when it is the dressed one).
    std::vector<CoopBossWatch::AimBody> bodies;
    const auto& director = CoopPuppet::TheDirector();
    for (std::uint8_t n = 1; n <= coop::protocol::kMaxPlayers; ++n) {
        const std::uint64_t real = director.NativeDressedActor(n);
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
    std::vector<CoopBossWatch::AimRead> reads;
    std::vector<std::uint64_t> keys;
    if (!bosses.empty() && !bodies.empty()) {
        const std::uint64_t link = CoopObjects::OurLinkActor().value_or(0);
        for (const auto& [key, name] : bosses) {
            std::uint64_t table = 0, target = 0;
            std::array<std::uint8_t, A::kSlotSize> slot{};
            if (!guest.Read(key + A::kActorComponents, &table, 8) || table == 0 ||
                !guest.Read(table + A::kComponentTarget, &target, 8) || target == 0 ||
                !guest.Read(target + A::kSlots, slot.data(), slot.size())) {
                continue;
            }
            CoopBossWatch::AimRead r;
            r.key = key;
            r.actor = name;
            std::memcpy(&r.record, &slot[A::kSlotLinkRecord], 8);
            std::memcpy(&r.generation, &slot[A::kSlotLinkGeneration], 4);
            std::memcpy(&r.flags, &slot[A::kSlotFlags], 4);
            std::memcpy(&r.since_set, &slot[A::kSlotSinceSet], 4);
            r.kind = slot[A::kSlotKind];
            r.affiliation = slot[A::kSlotAffiliation];
            std::uint64_t actor = 0;
            std::uint32_t generation = 0;
            if (r.kind == A::kKindActor && r.record != 0 && r.generation != 0xffffffffu &&
                guest.Read(r.record + A::kRecordGeneration, &generation, 4) && generation == r.generation &&
                guest.Read(r.record + A::kRecordActor, &actor, 8)) {
                r.target = actor;
            }
            r.who = CoopBossWatch::Classify(r.target, link, bodies, &r.player);
            reads.push_back(std::move(r));
            keys.push_back(key);
        }
    }
    CoopBossWatch::TheAimContacts().Publish(bodies, keys);
    const auto contacts = CoopBossWatch::TheAimContacts().Take();
    std::vector<std::string> lines;
    {
        std::lock_guard lock(aim_mutex);
        if (reads.empty() && contacts.empty() && TheAimWatch().Watched() == 0) return;
        lines = TheAimWatch().Step(CoopEvery::NowUs(), reads, contacts);
    }
    for (const auto& line : lines) {
        LOG_INFO(Core, "coop: {}", line);
    }
}

bool Fighting() {
    const auto phase = TheGlue().sync.phase();
    return phase == Sync::Phase::intro || phase == Sync::Phase::fight || phase == Sync::Phase::outro;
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
            room && CoopBossBeaten::TheRecord().Add(*room)) {
            // fix-283: the slow presents of the next 10 s say which part of our frame work (coop_frame_top.h)
            CoopFrameTop::TheWindow().Open(CoopFrameTop::Why::boss_kill, CoopFrameTop::NowUs());
            LOG_INFO(Core, "coop: boss: the group beat the boss of room {}: kept for this session", *room);
        }
    }
}

void ForgetFights() {
    Glue& g = TheGlue();
    g.sync.Reset();
    g.scenes.Reset();
    CoopBossScenes::RefusedDeaths().store(0, std::memory_order_release);
    g.readiness.Reset();
    g.max_life_cap.reset();
    CoopBossBeaten::TheRecord().Clear();  // bosses beaten after that save are alive again (G2, as #52)
    {
        std::lock_guard lock(watch_mutex);
        TheWatch().Forget();  // bsc-watch: those fights' tallies end without a line
    }
    {
        std::lock_guard lock(aim_mutex);
        aim_bosses.clear();
        TheAimWatch().Forget();  // design-boss-target-steer-0142 phase 0: no end lines for a forgotten fight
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

std::vector<std::string> TakeLines() {
    return std::exchange(TheGlue().lines, {});
}

} // namespace CoopBoss
