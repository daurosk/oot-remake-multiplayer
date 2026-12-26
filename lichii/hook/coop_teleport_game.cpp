// SPDX-License-Identifier: GPL-3.0-or-later
//
// /teleport <player>, the emulator side (coop_teleport.h, docs/setup.md
// "Chat commands"). The asking and answering go through JOIN_PARTNER
// (coop/net Client: request_join, accept_join, refuse_join); our Link is
// moved the way the boss rooms do it (CoopBoss::MoveLink;
// docs/dungeons-boss.md). Another scene is asked the way the game's Main
// sequence takes it from a loading zone: the zone's own event
// Dm_SY_BancChangeGo with the scene, its start point and the entrance's
// arrival event, started by our Link through CoopLiveEvents::Requester
// (teleport-direct-0116; LICHII_COOP_TELEPORT_EVENT=0: the request flags
// instead, taken when a talk or sign of the player's own ends, #197).
// LICHII_COOP_TELEPORT=0 turns it off: the command says so and requests from
// the others are refused (declined).

#include "coop_teleport_game.h"
#include "coop_caller_orders.h"
#include "coop_form_copies_game.h"  // fix-form-copy-tag-marker-0143: Teleport beside a formed player

#include "coop/presence/presence.hpp"
#include "coop_own_record.h"  // design-join-load-place-0142 phase 3: the guest's binding and the come-back

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <mutex>
#include <string_view>
#include <utility>
#include <variant>

#include "common/logging.h"
#include "core/core.h"
#include "core/memory.h"
#include "coop/host/flags.hpp"
#include "coop/host/game_flags.hpp"
#include "coop/host/session.hpp"
#include "coop/net/client.hpp"
#include "coop_actor_live.h"  // carried-warp-269: a refused request's starter
#include "coop_boss.h"
#include "coop_dbno_game.h"
#include "coop_enemy_forms_game.h"
#include "coop_hv_mode.h"
#include "coop_hv_side_game.h"
#include "coop_hv_spirit_game.h"
#include "coop_lift_player_game.h"
#include "coop_native_guard.h"  // kActorId, a request's starter link
#include "coop_objects.h"
#include "coop_puppet.h"
#include "coop_pvp.h"
#include "coop_pvp_game.h"
#include "coop_flags.h"
#include "coop_quest.h"
#include "coop_quests.h"
#include "coop_live_events.h"
#include "coop_svc.h"
#include "coop_rogue_run.h"
#include "coop_save.h"  // OnTitle

namespace CoopTeleport {
namespace {

// ArrivalWatch gave up (rows 289 + 329b): what the player can still do.
constexpr const char* kNoArrivalLine =
    "teleport: your game did not arrive (black screen?); if it stays black, load your last save";

// Whether our game has made the boss of that scene's boss room (CoopBoss::AppearBodies): there, or read dead since
// (Twinrova's sisters after they merge, a boss in its outro). Nothing when not read, or the scene has no such room.
std::optional<bool> BossMadeIn(std::string_view scene) {
    const CoopBoss::Room* const room = CoopBoss::RoomOfScene(scene);
    if (room == nullptr) {
        return std::nullopt;
    }
    const auto appear = CoopBoss::AppearBodies(*room);
    // (Away: Phantom Ganon in a painting with our Link in his room: his fight goes on here.)
    if (CoopObjects::LastBossReadDead(appear) || CoopObjects::LastBossAway(CoopBoss::Bodies(*room))) {
        return true;
    }
    return CoopObjects::LastBossMade(appear, CoopBoss::Bodies(*room));
}

// Our place's no-escape box, into `local`. Returned: the text for the log (BoxReport).
std::string ReadFightBox(Core::System& system, std::uint64_t main_base, Local& local) {
    if (main_base == 0 || !local.scene || !local.position) {
        return {};
    }
    CoopHook::EmulatorMemory memory(system.ApplicationMemory(), main_base);
    coop::host::GameFlags flags(memory);
    const auto saved = [&](std::uint32_t h) { return flags.get_enum(h); };
    const auto live = [&](std::uint32_t challenge) {
        return CoopQuest::LiveStep(
            [&](std::uint64_t at, void* out, std::size_t size) {
                auto& guest = system.ApplicationMemory();
                if (at < 0x1000 || !guest.IsValidVirtualAddressRange(at, size)) {
                    return false;
                }
                guest.ReadBlockUnsafe(at, out, size);
                return true;
            },
            main_base, challenge);
    };
    const auto& at = *local.position;
    local.fight_box = CoopQuests::BoxAround(saved, *local.scene, at.x, at.y, at.z, live);
    return CoopQuests::BoxReport(saved, *local.scene, at.x, at.y, at.z, live);
}

std::uint64_t SteadyUs() {
    return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::microseconds>(
                                          std::chrono::steady_clock::now().time_since_epoch())
                                          .count());
}

bool OnByEnv() {
    const char* v = std::getenv("LICHII_COOP_TELEPORT");
    return v == nullptr || std::string_view(v) != "0";
}

// Another scene is asked the game's own way, as an entrance does it (read from the game by Longshot's own
// teleport, host/hos_main.c oot_teleport): the event Dm_SY_BancChangeGo with the arguments NextBanc, NextStartPos,
// BootEventName (the entrance's arrival event) and IsCheckAir, started by our Link; the event calls the game's
// ReserveBancChange and the sequence loads the map when it ends; the arrival event hands Link back. Nothing is
// written into the request flags then. On by default since teleport-direct-0116 (it was off and, with
// Trip::kStartSceneEvent false, never asked at all: the switch did nothing). LICHII_COOP_TELEPORT_EVENT=0 goes
// back to the request flags taken by the player's own talk or sign (docs/hookshot.md "World hooks").
bool EventByEnv() {
    const char* v = std::getenv("LICHII_COOP_TELEPORT_EVENT");
    return v == nullptr || std::string_view(v) != "0";
}
constexpr const char* kBancChangeEvent = "Dm_SY_BancChangeGo";

// The arrival event's starter of a start with no entrance actor (a boss stage) is emptied after the game's event
// reserved it (ArrivalStarter, issue 289). LICHII_COOP_ARRIVAL_STARTER=keep leaves the game's reservation as it is:
// only for a proof run that shows the black arrival again.
// design-unstuck-row-0143 phase 3: Unstuck while Link swims or has fallen 3 s. LICHII_COOP_UNSTUCK_SWIM=0 goes back
// to phase 1's case 7 (the design's fallback if a place move is not taken there).
// design-join-load-place-0142 phase 3: "Come back where I left" (on unless LICHII_COOP_COME_BACK=0; the menu's row
// sets it live: SetComeBack); LICHII_COOP_COME_BACK=start: the design's fallback, the start point only (no place move).
bool ComeBackByEnv() {
    const char* v = std::getenv("LICHII_COOP_COME_BACK");
    return v == nullptr || std::string_view(v) != "0";
}

bool ComeBackPlaceByEnv() {
    const char* v = std::getenv("LICHII_COOP_COME_BACK");
    return v == nullptr || std::string_view(v) != "start";
}

std::atomic<bool> g_come_back_on{ComeBackByEnv()};
std::atomic<bool> g_leaving{false};        // Leaving: Frame writes it
// carried-warp-269 (RefuseWhileHeld): HeldNow and when Frame wrote it (SteadyUs): an old one holds nothing (Frame
// stopped: a load, the session over).
std::atomic<HeldNow> g_held_now{HeldNow::free};
std::atomic<std::uint64_t> g_held_us{0};
constexpr std::uint64_t kHeldFreshUs = 500'000;
std::atomic<bool> g_held_kept{false};      // Glue::held_asks is not empty
std::atomic<bool> g_map_underway{false};   // MapUnderway: Frame writes it (LoadUnderway)

bool SwimFallByEnv() {
    const char* v = std::getenv("LICHII_COOP_UNSTUCK_SWIM");
    return v == nullptr || std::string_view(v) != "0";
}

bool StarterByEnv() {
    const char* v = std::getenv("LICHII_COOP_ARRIVAL_STARTER");
    return v == nullptr || std::string_view(v) != "keep";
}
const std::uint32_t kReservedStarter = coop::host::flag_hash("Sequence_ReservedEventStarterName");

// The map change event's arguments for `scene` at its start point `start`.
std::vector<CoopLiveEvents::Requester::Arg> BancChangeArgs(std::string_view scene, std::string_view start,
                                                           const std::string& boot, bool check_air) {
    using Arg = CoopLiveEvents::Requester::Arg;
    return {Arg{"NextBanc", std::string(scene), false}, Arg{"NextStartPos", std::string(start), false},
            Arg{"BootEventName", boot, false}, Arg{"IsCheckAir", std::nullopt, check_air}};
}

// fix-mapchange-refused-0152: the event manager's state behind an answer of 0 (CoopTeleport::Refusal), read on the game's
// thread right after its request returned. manager = [[main + kManagerPtr]]; `link`: the starter we linked (0: none).
constexpr std::uint64_t kManagerRunning = 0x68;   // the event that runs (0: none)
constexpr std::uint64_t kManagerFlags = 0xb8;     // u32: bit 11 or bit 0 set: every request answers 0
constexpr std::uint64_t kManagerPending = 0xc0;   // char*: the event the manager waits for ("": none)
constexpr std::uint64_t kStarterWord30 = 0x30;    // u32, bit 16 set: the request of this starter answers 0
constexpr std::uint64_t kStarterWord4ac = 0x4ac;  // u32, & 3 not 0: the same
Refusal ReadRefusal(CoopPuppet::Guest& guest, std::uint64_t main, std::uint64_t link) {
    Refusal r;
    std::uint64_t holder = 0, manager = 0, running = 0, name = 0;
    std::uint32_t flags = 0;
    if (main == 0 || !guest.Read(main + CoopLiveEvents::addr::kManagerPtr, &holder, 8) || holder == 0 ||
        !guest.Read(holder, &manager, 8) || manager == 0 || !guest.Read(manager + kManagerFlags, &flags, 4) ||
        !guest.Read(manager + kManagerRunning, &running, 8) || !guest.Read(manager + kManagerPending, &name, 8)) {
        return r;
    }
    r.read = true;
    r.flags = flags;
    r.running = running != 0;
    char text[64] = {};
    if (name != 0 && guest.Read(name, text, sizeof text - 1)) {
        const std::string_view seen(text);
        // (an event's name: letters, digits, '_'; anything else is not a name we would ask)
        if (std::all_of(seen.begin(), seen.end(), [](char c) {
                return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_';
            })) {
            r.pending = seen;
        }
    }
    std::uint32_t w30 = 0, w4ac = 0;
    if (link != 0 && guest.Read(link + kStarterWord30, &w30, 4) && guest.Read(link + kStarterWord4ac, &w4ac, 4)) {
        r.starter_gate = StarterGate(w30, w4ac);
    }
    return r;
}

// A map-hiding area sets this saved Bool and clears it on its own exit; a teleport skips that exit, so it stays
// set and the minimap stays hidden in every later scene (Longshot issues 2217, 2588; its teleport clears it the
// same way). Cleared through the game's Bool setter (queued: live value and the save's copy) when we ask the map
// change, never during a load (#197).
const std::uint32_t kMapIconHidden = coop::host::flag_hash("MapIconDeactivateByAreaActor");

// Main.module's native selector (_LocalModule_cf31571495c4, 0x3303ca0) picks
// its BancChange case (ChangeBancOnMain.module) when this Bool is 1 (read at
// 0x3304154). Its name is in no file of the game; nothing in the game writes
// it (docs/scenes.md "Free-play scene change"). Not saved, no reset type.
// No longer set (a loading zone leaves it 0, and setting it loaded nothing in
// free play, #156); only cleared, for kits that set it before.
constexpr std::uint32_t kFreePlayBancChange = 0x3fc35576;

// The game's request flags: our scene change is these.
struct Request {
    std::uint32_t banc = coop::host::flag_hash("Sequence_ReservedNextBanc");
    std::uint32_t start = coop::host::flag_hash("Sequence_ReservedNextStartPosName");
    std::uint32_t loading = coop::host::flag_hash("Sequence_IsLoadingBanc");
};
const Request& RequestFlags() {
    static const Request r;
    return r;
}

// teleport-load-0130: Sequence_ControlInEvent (docs/scenes.md "How the game changes scene", step 3) holds this while an
// event's EventReserveBancChange waits for Event.module to load the reserved scene (Local::load_pending).
const std::uint32_t kControlInEvent = coop::host::flag_hash("Sequence_ControlInEvent");
const std::uint32_t kChangeBancOnEvent = coop::host::flag_hash("ChangeBancOnEvent");

// SetMenuProbe: one of the game's menus is in front (Local::menu). Set once at the module's start.
std::mutex g_menu_probe_mutex;
std::function<bool()> g_menu_probe;
bool GameMenuUp() {
    std::lock_guard lock(g_menu_probe_mutex);
    return g_menu_probe && g_menu_probe();
}

// Ask: the start point of that scene (docs/scenes.md "The start point"),
// then the scene: what a loading zone's event reserves before it ends.
// `saved`: the start name the game had before the trip's first ask, read
// once, so a trip that never arrives can put it back.
bool AskScene(Core::System& system, std::uint64_t main, std::string_view scene, std::string_view start,
              std::optional<std::string>& saved, bool& saved_read) {
    CoopHook::EmulatorMemory memory(system.ApplicationMemory(), main);
    if (!saved_read) {
        saved_read = true;
        saved = coop::host::GameFlags(memory).get_string64(RequestFlags().start);
    }
    const bool start_ok = coop::host::GameFlags::set_string64_now(memory, RequestFlags().start, start);
    const bool banc = start_ok && coop::host::GameFlags::set_string64_now(memory, RequestFlags().banc, scene);
    LOG_INFO(Core, "coop: teleport: asked the scene change to {} at {}: scene {}", scene, start,
             banc ? "set" : "NOT set");
    return banc;
}

// The switch off (the game took the request) and, for `all`, the request
// itself (arrived or given up), so no later event or frame takes it again.
// `restore`: not arrived, the start name from before the trip is put back
// (arrived: the start name is that scene's own, as after a normal load).
void ClearScene(Core::System& system, std::uint64_t main, bool all, bool restore,
                const std::optional<std::string>& saved) {
    CoopHook::EmulatorMemory memory(system.ApplicationMemory(), main);
    // Written only when it is on (a kit before #156 set it): set_bool queues
    // the write in the game's own flag queue, and this runs on the emulator's
    // thread while the game loads and queues its own writes (#197: nothing of
    // ours goes into that queue during a load). Off: nothing to write.
    const bool on = coop::host::GameFlags(memory).get_bool(kFreePlayBancChange).value_or(false);
    const bool off = !on || coop::host::GameFlags::set_bool(memory, kFreePlayBancChange, false);
    if (!all) {
        LOG_INFO(Core, "coop: teleport: scene change taken: switch {}", !on ? "was off" : off ? "off" : "NOT off");
        return;
    }
    const bool banc = coop::host::GameFlags::set_string64_now(memory, RequestFlags().banc, "");
    std::string start = "kept";
    if (restore && saved) {
        start = coop::host::GameFlags::set_string64_now(memory, RequestFlags().start, *saved)
                    ? "put back to \"" + *saved + "\""
                    : "NOT put back";
    }
    LOG_INFO(Core, "coop: teleport: scene change cleared: switch {}, request {}, start {}", off ? "off" : "NOT off",
             banc ? "emptied" : "NOT emptied", start);
}

// What the network and chat threads hand to the present thread.
struct Answered {
    enum class Kind : std::uint8_t { accepted, refused, timed_out, left };
    Kind kind = Kind::accepted;
    std::uint8_t player = 0;  // left: 0 is our own connection
    coop::protocol::JoinTarget target;
    coop::protocol::JoinRefuseReason reason{};
};

struct Glue {
    HandsGate hands;  // Frame only: Local::in_hands
    bool on = OnByEnv();
    bool by_event = EventByEnv();
    // by_event: the scene and start point of the trip's last ask, for the event's arguments.
    std::string event_scene, event_start;
    std::mutex mutex;
    // Present thread -> network thread: what we would answer now.
    Answer answer;
    // Chat / network threads -> present thread.
    std::optional<std::pair<std::uint8_t, std::string>> want;
    std::vector<Answered> answers;
    // Down but not out's respawn (Beside, ToEntrance): the trip asked for it,
    // the entrance asked, and how the move went (taken by TakeRespawnMove).
    bool want_beside = false;
    bool want_entrance = false;
    // MapChange (the play-test bridge's warp): the scene and start point to ask the map change event for.
    // rca-trial-start-warp-0144: held while it cannot be asked (no Link, a load, an event), asked again while the game
    // does not take it (MapAsk). retry(): ArrivalWatch's retry (its starter emptied), not a MapChange.
    MapAsk map_ask;
    // carried-warp-269 (mutex): the game's own requests refused while our Link was held (RefuseWhileHeld). A map
    // change goes to map_ask, with the arrival event and the air check it was asked with.
    HeldAsks held_asks;
    struct RelayedMap {
        std::string scene, start, boot;
        bool check_air = false;
    };
    std::optional<RelayedMap> relayed_map;
    std::string scene_now;                // our scene at the last Frame
    HandsGate held;                       // Frame only: held by another player (not holding one)
    std::string relay_name;               // (event_mutex) the event asked again by us, until taken or relay_until_us
    std::uint64_t relay_until_us = 0;     // (event_mutex) `events` stays open for it until then
    static constexpr std::uint64_t kRelayOpenUs = 5'000'000;
    LoadUnderway load_underway;   // (present thread)
    MoveResult respawn_moved;
    // design-unstuck-row-0143: the row's or "/unstuck"'s press (any thread -> present thread), and the line the row is
    // held off with now (present thread -> any thread).
    bool want_unstuck = false;
    std::string unstuck_held;
    // Present thread only: the press waiting for a free frame, the last move carried out, the void-out count.
    UnstuckWant unstuck;
    std::uint64_t unstuck_moved_us = 0;
    // phase 3: since when our Link's main verb is what it is (Fall held 3 s), and the check 1 s after a move asked
    // while Link swam or fell (the guess line's answer).
    std::optional<std::int32_t> verb_last;
    std::uint64_t verb_since_us = 0;
    struct MoveCheck {
        Vec to;
        std::uint64_t at_us = 0;
        std::int32_t verb = 0;
    };
    std::optional<MoveCheck> unstuck_check;
    // design-join-load-place-0142 phase 3 (present thread only): the place record's last write (time and scene), and the
    // come-back of a rejoin (armed by the first load of the host's co-op slot after a title) until it is carried out.
    static constexpr std::uint64_t kPlaceEveryUs = 30'000'000;
    static constexpr std::uint64_t kComeBackGiveUpUs = 60'000'000;
    std::uint64_t place_written_us = 0;
    std::string place_scene;
    bool place_said_fail = false;
    struct ComeBack {
        CoopOwnRecord::Binding binding;
        std::uint64_t since_us = 0;       // armed
        std::uint64_t free_since_us = 0;  // free play first seen after the load (settle before reading)
        std::optional<ComeBackPlan> plan; // decided: waiting for the scene (map_change), then the place move
        std::uint64_t arrived_us = 0;     // map_change: the record's scene in with Link free since
    };
    std::optional<ComeBack> come_back;
    std::optional<MoveCheck> come_back_check;
    FallLoop falls;
    FallRescue rescue;  // phase 2: the fall loop's act (Beside first, then the target)
    bool beside_same_scene = false;  // the next Beside trip: same scene only (the fall loop's)
    // Any thread -> the hook's chat box.
    std::vector<std::string> lines;
    // Present thread only.
    Trip trip{by_event};
    // The respawn's entrance (ToEntrance, by_event): its map change event may be asked until then (no trip carries
    // it); 0 none. Ended by a load.
    std::uint64_t entrance_until_us = 0;
    static constexpr std::uint64_t kEntranceOpenUs = 5'000'000;
    std::uint8_t beside_to = 0;  // the respawn's trip under way: to this player; 0 none
    // The start name before the trip's first ask (AskScene, ClearScene).
    std::optional<std::string> saved_start;
    bool saved_read = false;
    Grounded grounded;
    LinkHome link_home;   // (Local::not_here)
    // The arrival's starter of the map change event asked last (present thread only).
    bool fix_starter = StarterByEnv();
    ArrivalStarter starter;
    // Rows 289 + 329b: every map change event of ours is watched until its arrival (present thread only).
    ArrivalWatch watch;

    // The map change event (Dm_SY_BancChangeGo): asked on the present thread,
    // started from the svc cave on the game's calc thread.
    std::mutex event_mutex;
    CoopLiveEvents::Requester events;
    // The cave's calls (the game's main thread ran), and the game's answer to the map change event asked last (-1: it
    // was not put to the game yet): fix-arrival-giveup-residual-0152.
    std::atomic<std::uint64_t> steps{0};
    std::atomic<int> answer_seen{-1};
    // fix-mapchange-refused-0152 (under event_mutex): the manager's state read after the last answer of 0, the starter
    // linked to the last ask, and the arrival events our last map changes reserved (the newest last, 4 at most).
    Refusal refusal;
    std::uint64_t event_link = 0;
    std::vector<std::string> arrivals;
    GameClock clock;

    const char* AnswerText() const {
        const int a = answer_seen.load();
        return a < 0 ? "never put to the game" : a == 0 ? "the game refused it" : "the game said yes";
    }

    Glue() {
        if (on) {
            CoopSvc::AddCaller(kEventCallerOrder, [this](CoopPuppet::Guest& guest, bool after_call,
                                                         std::uint64_t result, std::uint64_t) {
                std::lock_guard lock(event_mutex);
                if (!after_call) steps.fetch_add(1);
                // Only while a trip waits for its scene change and nothing
                // loads (#197): a queued event must never start in the middle
                // of a load or after the trip ended. A call chain under way
                // still finishes (it frees its block).
                if (!after_call && !events_open) {
                    events.Clear();
                }
                auto call = events.Step(guest, after_call, result, main);
                for (const auto& note : events.TakeNotes()) {
                    if (note.find(" asked of the game (result ") != std::string::npos) {
                        answer_seen = note.ends_with("(result 0)") ? 0 : 1;
                        refusal = answer_seen == 0 ? ReadRefusal(guest, main, event_link) : Refusal{};
                    }
                    // (asked by link or through its asker's performer, or not asked: this line says how it went)
                    if (!relay_name.empty() && note.starts_with("live event " + relay_name) &&
                        (note.find("(result ") != std::string::npos || note.find("not asked") != std::string::npos)) {
                        relay_name.clear();
                        relay_until_us = 1;  // (closed by the next Frame)
                    }
                    LOG_INFO(Core, "coop: teleport: {}", note);
                }
                return call;
            });
        }
        LOG_INFO(Core, "coop: teleport {}",
             !on        ? "off (LICHII_COOP_TELEPORT=0)"
             : by_event ? "on (/teleport <player> in chat; another scene by the game's map change event)"
                        : "on (/teleport <player> in chat; another scene waits for a talk or sign: "
                          "LICHII_COOP_TELEPORT_EVENT=0)");
    }

    static constexpr int kEventCallerOrder = CoopCallerOrders::kTeleportEvent;  // after the live events (60)
    std::uint64_t main = 0;  // set by Frame under event_mutex
    bool events_open = false;  // set by Frame under event_mutex: travelling, no load
    bool underway = false;     // set by Frame under event_mutex: a trip past its answer (Underway)

    void Line(std::string text) {  // with the mutex held
        LOG_INFO(Core, "coop: {}", text);
        lines.push_back(std::move(text));
    }
};

Glue& TheGlue() {
    static Glue glue;
    return glue;
}

std::vector<Player> Players(const coop::net::Client& client) {
    std::vector<Player> out;
    for (const auto& p : client.players()) {
        out.push_back({p.number, p.nickname});
    }
    return out;
}

// design-unstuck-row-0143 phase 2: the fall loop acts. Due (3 void-outs in 30 s in this scene) and not held (the
// game's own respawn has ended: no load, no event, a ground verb; not down, carried or in a round): the nearest
// partner standing in our scene is asked (Beside, same scene only); no partner, refused, another scene or no answer in
// FallRescue::kAnswerUs: PlanUnstuck's target (on the first frame not held), the cooldown ignored. Either placing
// starts the cooldown and empties the count. Present thread, in a session (UnstuckFrame).
void FallFrame(Core::System& system, std::uint64_t main_base, const Local& local, coop::host::Session& session,
               std::uint64_t server_now_us, std::uint64_t now, UnstuckIn in, std::vector<std::string>& lines) {
    Glue& g = TheGlue();
    const bool due = g.falls.Due();
    if (g.rescue.Asking() && !due) {
        g.rescue.Drop();  // the scene changed meanwhile (the count emptied): nothing more of this fall loop
        LOG_INFO(Core, "coop: unstuck: you kept falling: dropped (the scene changed, or held off too long)");
        return;
    }
    if (!due && !g.rescue.Asking()) {
        return;
    }
    const bool held = FallHeld(in);
    in.self = session.with_client([](coop::net::Client& c) { return c.player_number(); });
    std::optional<FallOther> partner;
    if (!g.rescue.Asking() && !held) {
        std::vector<FallOther> others;
        session.with_client([&](coop::net::Client& c) {
            for (const auto& p : c.players()) {
                if (p.number != in.self) {
                    others.push_back({p.number, p.nickname.empty() ? "P" + std::to_string(p.number) : p.nickname,
                                      std::nullopt, std::nullopt});
                }
            }
        });
        session.with_presence([&](coop::presence::Presence& p) {
            for (auto& o : others) {
                const coop::presence::Player* who = p.player(o.number);
                if (who == nullptr || !who->scene() || who->has_flag(coop::protocol::status::loading)) {
                    continue;
                }
                const auto pose = p.shown(o.number, server_now_us);
                if (!pose) {
                    continue;
                }
                o.scene = std::string(*who->scene());
                o.place = Vec{pose->position[0], pose->position[1], pose->position[2]};
            }
        });
        partner = NearestPartner(local, others, in.self);
    }
    const std::optional<bool> moved = g.rescue.Asking() ? TakeRespawnMove(Asker::unstuck) : std::nullopt;
    const FallRescue::Step step = g.rescue.Tick(due, held, partner, moved, now);
    switch (step.kind) {
    case FallRescue::Kind::none:
        break;
    case FallRescue::Kind::ask:
        LOG_INFO(Core, "coop: unstuck: you kept falling ({} in {} s): asking player {} (same scene) to stand beside",
                 FallLoop::kFalls, FallLoop::kWindowUs / 1'000'000, step.partner->number);
        if (!Beside(step.partner->number, step.partner->name, Asker::unstuck)) {
            g.rescue.NotAsked();  // teleport off: the target on the next frame
        }
        break;
    case FallRescue::Kind::beside:
        LOG_INFO(Core, "coop: unstuck: you kept falling: beside player {}", step.partner->number);
        g.unstuck_moved_us = now;
        g.falls.Clear();
        lines.push_back("unstuck: you kept falling: beside " + step.partner->name);
        break;
    case FallRescue::Kind::to_target:
    {
        in.last_move_us = 0;  // the fall loop ignores the cooldown
        const auto plan = PlanUnstuck(in);
        g.falls.Clear();  // placed or refused: this fall loop is over
        if (const auto* no = std::get_if<UnstuckNo>(&plan)) {
            lines.push_back(UnstuckLine(*no, in));
            LOG_INFO(Core, "coop: unstuck: you kept falling: refused: {} ({}, in {})", lines.back(),
                     FallWhyText(step.why), local.scene.value_or("-"));
            break;
        }
        const UnstuckPlan& p = std::get<UnstuckPlan>(plan);
        const bool ok = CoopBoss::MoveLink(system, main_base, CoopBoss::Vec{p.place.x, p.place.y, p.place.z});
        LOG_INFO(Core, "coop: unstuck: you kept falling: {} {} of {}: place move to {:.1f} {:.1f} {:.1f}: {} ({})",
                 p.kind == UnstuckPlan::Kind::fight_arrival ? "fight arrival" : "entrance",
                 p.start.empty() ? "-" : p.start, p.scene, p.place.x, p.place.y, p.place.z,
                 ok ? "asked" : "NOT asked", FallWhyText(step.why));
        if (ok) {
            g.unstuck_moved_us = now;
            lines.push_back(FallDoneLine(p));
        } else {
            lines.push_back("unstuck: could not move Link");
        }
    }
        break;
    }
}

// design-join-load-place-0142 phase 3 (own place). Present thread, in a session. The place record of the co-op slot
// we play as a guest is written every 30 s and at each scene change (never in a load, an event or while down, never
// while a come-back waits: the host's place after the load must not replace the one we came for). A come-back armed by
// the first load of that slot after a title waits for free play to settle, reads the record, plans (PlanComeBack) and
// makes the trip: the map change event to the start point, then the place move once Link stands in that scene.
void ComeBackFrame(Core::System& system, std::uint64_t main_base, const Local& local, coop::host::Session& session,
                   std::uint64_t now, std::vector<Trip::Actions>& all) {
    Glue& g = TheGlue();
    namespace save = coop::host::save;
    if (auto armed = CoopOwnRecord::TakeComeBack()) {
        Glue::ComeBack c;
        c.binding = std::move(*armed);
        c.since_us = now;
        g.come_back = std::move(c);
        LOG_INFO(Core, "coop: come back: armed (the first load of the host's game after the title)");
    }
    const bool down = CoopDbno::Shown().has_value();
    // (rca-trial-start-warp-0144: and our Link's actor: the place outlives him after the load, Local::link)
    const bool free = main_base != 0 && local.scene && local.position && local.link && !local.not_here &&
                      !local.loading_banc && !local.event && !local.menu && !local.in_hands &&
                      !LoadReserved(local) && !down &&
                      g.trip.phase() == Trip::Phase::idle;
    const auto wall_ms = [] {
        return static_cast<std::int64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
                                             std::chrono::system_clock::now().time_since_epoch())
                                             .count());
    };
    if (!g.come_back) {
        const auto b = CoopOwnRecord::Guest();
        if (!b || !local.scene || !local.position || local.not_here || local.loading_banc || local.event ||
            LoadReserved(local) || down) {
            return;
        }
        if (g.place_scene == *local.scene && g.place_written_us != 0 && now - g.place_written_us < Glue::kPlaceEveryUs) {
            return;
        }
        save::PlaceRecord r;
        r.scene = *local.scene;
        r.start = NearestStart(*local.scene, *local.position).value_or("-");
        r.x = local.position->x, r.y = local.position->y, r.z = local.position->z;
        if (local.age) r.age = static_cast<std::uint8_t>(*local.age);
        r.written_ms = wall_ms();
        g.place_written_us = now;
        g.place_scene = *local.scene;
        if (!save::save_place_record(b->records, b->id, r)) {
            if (!std::exchange(g.place_said_fail, true)) {
                LOG_WARNING(Core, "coop: come back: our place in this game could not be kept (the record could not be written)");
            }
        } else {
            g.place_said_fail = false;
        }
        return;
    }
    Glue::ComeBack& c = *g.come_back;
    if (now - c.since_us > Glue::kComeBackGiveUpUs) {
        LOG_INFO(Core, "coop: come back: given up: {} in {} s", c.plan ? "the place move never had a free frame there"
                                                                       : "no free play (or no host's scene) after the load",
                 Glue::kComeBackGiveUpUs / 1'000'000);
        g.come_back.reset();
        return;
    }
    if (!c.plan) {
        // fix-join-wrong-scene-0151: the host's scene now (the come-back goes only there); while it is not known (the
        // host loads, or its first presence has not come) we wait, as for free play.
        const auto [self, host] = session.with_client([](coop::net::Client& cl) {
            return std::pair<std::uint8_t, std::uint8_t>{cl.player_number(), cl.host_number()};
        });
        std::optional<std::string> host_scene;
        const bool follow_host = host != 0 && host != self;
        if (follow_host) {
            host_scene = session.with_presence([&](coop::presence::Presence& p) -> std::optional<std::string> {
                const coop::presence::Player* who = p.player(host);
                if (who == nullptr || !who->scene() || who->has_flag(coop::protocol::status::loading)) {
                    return std::nullopt;
                }
                return std::string(*who->scene());
            });
        }
        if (!free || (follow_host && !host_scene)) {
            c.free_since_us = 0;
            return;
        }
        if (c.free_since_us == 0) {
            c.free_since_us = now;
        }
        if (now - c.free_since_us < Trip::kSettleUs) {
            return;
        }
        const auto rec = save::load_place_record(c.binding.records, c.binding.id);
        if (!rec) {
            LOG_INFO(Core, "coop: come back: no place kept for this game: we stay where the host's game put us");
            g.come_back.reset();
            return;
        }
        ComeBackIn in;
        in.scene = rec->scene;
        in.start = rec->start;
        in.at = Vec{rec->x, rec->y, rec->z};
        if (rec->age) in.age = static_cast<coop::protocol::Age>(*rec->age);
        in.written_ms = rec->written_ms;
        in.now_ms = wall_ms();
        in.on = g_come_back_on.load();
        in.place_move = ComeBackPlaceByEnv();
        in.local = local;
        in.host_scene = host_scene;
        const auto plan = PlanComeBack(in);
        if (const auto* no = std::get_if<ComeBackNo>(&plan)) {
            LOG_INFO(Core, "coop: come back: not made ({}): we stay where the host's game put us ({})",
                     ComeBackReason(*no), *local.scene);
            g.come_back.reset();
            return;
        }
        const ComeBackPlan& p = std::get<ComeBackPlan>(plan);
        LOG_INFO(Core, "coop: come back guess: the place move right after the map change event's arrival lands Link at "
                       "the kept place (design risk: parts of /teleport not yet run in a game); the next 'come back: "
                       "check' line says where Link stands 1 s after it (LICHII_COOP_COME_BACK=start is the fallback)");
        if (p.dungeon) {
            LOG_INFO(Core, "coop: come back guess: {}'s start point {} (its first that is not a back door) is the "
                           "dungeon's entrance; the arrival line of this trip names where Link stands", p.scene, p.start);
        }
        if (!p.map_change) {
            const bool ok = CoopBoss::MoveLink(system, main_base, CoopBoss::Vec{p.place->x, p.place->y, p.place->z});
            LOG_INFO(Core, "coop: come back: place move in {} to {:.1f} {:.1f} {:.1f}: {}", p.scene, p.place->x,
                     p.place->y, p.place->z, ok ? "asked" : "NOT asked");
            if (ok) {
                std::lock_guard lock(g.mutex);
                g.lines.push_back("come back: you are back where you left");
                g.come_back_check = Glue::MoveCheck{*p.place, now + 1'000'000, 0};
            }
            g.come_back.reset();
            return;
        }
        if (!g.by_event) {
            LOG_INFO(Core, "coop: come back: not made (the map change event is off: LICHII_COOP_TELEPORT_EVENT=0)");
            g.come_back.reset();
            return;
        }
        Trip::Actions map;
        map.scene = p.scene;
        map.start = p.start;
        map.start_event = true;
        all.push_back(std::move(map));
        g.entrance_until_us = now + Glue::kEntranceOpenUs;
        LOG_INFO(Core, "coop: come back: map change to {} at {} (kept {} min ago){}", p.scene, p.start,
                 (in.now_ms - in.written_ms) / 60'000, p.place ? ", then the place move" : ": the start point only");
        c.plan = p;
        return;
    }
    // The map change asked: wait for its scene with Link free there, then the place move.
    if (!free || *local.scene != c.plan->scene) {
        c.arrived_us = 0;
        return;
    }
    if (c.arrived_us == 0) {
        c.arrived_us = now;
    }
    if (now - c.arrived_us < Trip::kSettleUs) {
        return;
    }
    const ComeBackPlan p = *c.plan;
    g.come_back.reset();
    if (!p.place) {
        LOG_INFO(Core, "coop: come back: at {} of {} (start point only)", p.start, p.scene);
        std::lock_guard lock(g.mutex);
        g.lines.push_back("come back: you are back where you left");
        return;
    }
    const bool ok = CoopBoss::MoveLink(system, main_base, CoopBoss::Vec{p.place->x, p.place->y, p.place->z});
    LOG_INFO(Core, "coop: come back: in {}: place move to {:.1f} {:.1f} {:.1f}: {}", p.scene, p.place->x, p.place->y,
             p.place->z, ok ? "asked" : "NOT asked (left at the start point)");
    if (ok) {
        g.come_back_check = Glue::MoveCheck{*p.place, now + 1'000'000, 0};
    }
    std::lock_guard lock(g.mutex);
    g.lines.push_back("come back: you are back where you left");
}

// The guess line's answer: where Link stands 1 s after the come-back's place move.
void ComeBackCheck(const Local& local, std::uint64_t now) {
    Glue& g = TheGlue();
    if (!g.come_back_check || now < g.come_back_check->at_us) {
        return;
    }
    const auto c = *std::exchange(g.come_back_check, std::nullopt);
    if (!local.position) {
        LOG_INFO(Core, "coop: come back: check 1 s after the place move: no place read");
        return;
    }
    const float dx = local.position->x - c.to.x, dy = local.position->y - c.to.y, dz = local.position->z - c.to.z;
    const float d = std::sqrt(dx * dx + dy * dy + dz * dz);
    LOG_INFO(Core, "coop: come back: check 1 s after the place move: Link {:.1f} from the kept place: {}", d,
             d < kComeBackNear ? "taken" : "NOT taken (LICHII_COOP_COME_BACK=start is the fallback)");
}

// design-unstuck-row-0143 phase 1: the row's want, planned again and carried out on the first free frame; the
// void-out count logged only (N2). Present thread, in a session.
void UnstuckFrame(Core::System& system, std::uint64_t main_base, const Local& local, coop::host::Session& session,
                  std::uint64_t server_now_us, std::uint64_t now) {
    Glue& g = TheGlue();
    const std::optional<std::int32_t> verb = CoopPuppet::OurLinkMainVerb();
    if (const auto n = g.falls.Add(verb, local.scene, now, local.event)) {
        LOG_INFO(Core, "coop: unstuck: void fall seen ({} in {} s) in {}", *n, FallLoop::kWindowUs / 1'000'000,
                 local.scene.value_or("-"));
    }
    if (verb != g.verb_last) {
        g.verb_last = verb;
        g.verb_since_us = now;
    }
    if (g.unstuck_check && now >= g.unstuck_check->at_us) {
        const auto c = *std::exchange(g.unstuck_check, std::nullopt);
        if (local.position) {
            const float dx = local.position->x - c.to.x, dy = local.position->y - c.to.y, dz = local.position->z - c.to.z;
            const float d = std::sqrt(dx * dx + dy * dy + dz * dz);
            LOG_INFO(Core, "coop: unstuck: check 1 s after the move asked at verb {}: Link {:.1f} from the target: {}",
                     c.verb, d, d < 3.0f ? "taken" : "NOT taken (LICHII_COOP_UNSTUCK_SWIM=0 is the fallback)");
        } else {
            LOG_INFO(Core, "coop: unstuck: check 1 s after the move asked at verb {}: no place read", c.verb);
        }
    }
    UnstuckIn in;
    in.local = local;
    in.verb_since_us = g.verb_since_us;
    in.swim_fall = SwimFallByEnv();
    in.hv_round = CoopHvSideGame::RoundRunning();
    in.hv_spirit = CoopHvSpiritGame::Active();
    // fix-hv-pvp-off-rest-0153: Heroes vs Villains in free play (no round) runs hits with the switch off too.
    in.pvp_on = CoopPvp::HitsOn(CoopPvp::SwitchOn(), CoopHvMode::InForce().on);
    in.pvp_hurt_server_us = CoopPvp::LastHurt();
    in.server_now_us = server_now_us;
    in.main_verb = verb;
    in.down_view = CoopDbno::Shown().has_value();
    in.carried = CoopLiftPlayerGame::Carried();
    in.carrying = CoopLiftPlayerGame::Lifting();
    in.now_us = now;
    in.last_move_us = g.unstuck_moved_us;
    if (local.scene) {
        in.fight_room = CoopBoss::FightRoomIn(*local.scene);
        if (in.fight_room != nullptr) {
            const auto bodies = CoopBoss::AppearBodies(*in.fight_room);
            // (Away: Phantom Ganon in a painting with our Link in his room: his fight goes on here, not out of the dungeon.)
            in.boss_made = CoopObjects::LastBossAway(bodies) ? std::optional<bool>(true)
                                                             : CoopObjects::LastBossMade(bodies);
        }
    }
    const auto held = PlanUnstuck(in);
    bool pressed = false;
    {
        std::lock_guard lock(g.mutex);
        g.unstuck_held = std::holds_alternative<UnstuckNo>(held) ? UnstuckLine(std::get<UnstuckNo>(held), in)
                                                                 : std::string();
        pressed = std::exchange(g.want_unstuck, false);
    }
    if (pressed) {
        g.unstuck.Press(now, local.scene);
    }
    std::vector<std::string> lines;
    switch (g.unstuck.Tick(local.menu, CoopEnemyFormsGame::OurFormOn(), local.loading_banc, local.scene, now)) {
    case UnstuckWant::Step::none:
    case UnstuckWant::Step::wait:
        break;
    case UnstuckWant::Step::end_form:
        // Only Link's actor has a proven place move: the form is left first (the native leave), the move follows
        LOG_INFO(Core, "coop: unstuck: our enemy form is on: leaving it first");
        CoopEnemyFormsGame::EndForm();
        break;
    case UnstuckWant::Step::dropped_menu:
        LOG_INFO(Core, "coop: unstuck: refused: the menu stayed open");
        lines.push_back("unstuck: stopped: the menu stayed open");
        break;
    case UnstuckWant::Step::dropped_form:
        LOG_INFO(Core, "coop: unstuck: refused: our enemy form did not end");
        lines.push_back("unstuck: stopped: your form did not end");
        break;
    case UnstuckWant::Step::dropped_scene:
        LOG_INFO(Core, "coop: unstuck: dropped: the scene changed or a load ran");
        break;
    case UnstuckWant::Step::go:
    {
        in.self = session.with_client([](coop::net::Client& c) { return c.player_number(); });
        const auto plan = PlanUnstuck(in);  // again, on the free frame (the menu is closed now)
        if (const auto* no = std::get_if<UnstuckNo>(&plan)) {
            lines.push_back(UnstuckLine(*no, in));
            LOG_INFO(Core, "coop: unstuck: refused: {}", lines.back());
            break;
        }
        const UnstuckPlan& p = std::get<UnstuckPlan>(plan);
        const bool swim_fall = !CoopBoss::MovableVerb(in.main_verb);  // phase 3: let through by case 7
        if (swim_fall) {
            LOG_INFO(Core, "coop: unstuck guess: a place move is taken while Link {} (verb {}; design N1, no PROBE GO "
                           "read yet): the next 'unstuck: check 1 s after the move' line says taken or NOT taken",
                     *in.main_verb == 33 ? "has fallen 3 s" : "swims", *in.main_verb);
        }
        const bool ok = CoopBoss::MoveLink(system, main_base, CoopBoss::Vec{p.place.x, p.place.y, p.place.z});
        if (ok && swim_fall) {
            g.unstuck_check = Glue::MoveCheck{p.place, now + 1'000'000, *in.main_verb};
        }
        LOG_INFO(Core, "coop: unstuck: {} {} of {}: place move to {:.1f} {:.1f} {:.1f}: {}",
                 p.kind == UnstuckPlan::Kind::fight_arrival ? "fight arrival" : p.walk_in ? "entrance (boss not made)"
                                                                                           : "entrance",
                 p.start.empty() ? "-" : p.start, p.scene, p.place.x, p.place.y, p.place.z,
                 ok ? "asked" : "NOT asked");
        if (ok) {
            g.unstuck_moved_us = now;  // the cooldown starts only with a move carried out
            g.falls.Clear();           // a placing done empties the fall count
            g.rescue.Drop();
            lines.push_back(UnstuckDoneLine(p));
        } else {
            lines.push_back("unstuck: could not move Link");
        }
    }
        break;
    }
    FallFrame(system, main_base, local, session, server_now_us, now, in, lines);
    if (!lines.empty()) {
        std::lock_guard lock(g.mutex);
        for (auto& line : lines) {
            g.lines.push_back(std::move(line));  // (logged above with its reason)
        }
    }
}

} // namespace

bool OnChat(std::string_view text, coop::host::Session& session) {
    const auto command = Parse(text);
    if (!command) {
        return false;
    }
    if (command->kind == Command::Kind::go && CoopRogue::RunOn()) {   // (design-rogue-core 4.4/4.6)
        LOG_INFO(Core, "coop: rogue: /teleport refused: a run is on");
        Glue& g = TheGlue();
        std::lock_guard lock(g.mutex);
        g.Line(CoopRogue::kNotInRunLine);
        return true;
    }
    if (command->kind == Command::Kind::unstuck) {
        (void)session;  // a session is there (the hook's chat): the press is ours alone, nothing is sent
        Unstuck();
        return true;
    }
    Glue& g = TheGlue();
    // The network lock first, then ours: the order OnEvent has them in.
    std::string line;
    std::optional<std::pair<std::uint8_t, std::string>> want;
    session.with_client([&](coop::net::Client& client) {
        if (client.state() != coop::net::State::connected) {
            line = "teleport: not connected";
            return;
        }
        const auto players = Players(client);
        const std::uint8_t self = client.player_number();
        if (command->kind == Command::Kind::list) {
            line = ListLine(players, self);
            return;
        }
        const Found found = FindPlayer(command->name, players, self);
        if (found.number == 0) {
            line = found.error;
            return;
        }
        want = std::make_pair(found.number, found.name);
    });
    std::lock_guard lock(g.mutex);
    if (!g.on) {
        g.Line("teleport: off in this game (LICHII_COOP_TELEPORT=0)");
    } else if (want) {
        g.want = std::move(want);
    } else {
        g.Line(std::move(line));
    }
    return true;
}

bool Beside(std::uint8_t number, std::string name, Asker asker) {
    Glue& g = TheGlue();
    std::lock_guard lock(g.mutex);
    if (!g.on || number == 0) {
        return false;
    }
    g.want = std::make_pair(number, std::move(name));
    g.want_beside = true;
    g.beside_same_scene = asker == Asker::unstuck;  // the fall loop's Beside never loads another scene
    g.respawn_moved.Ask(asker);
    return true;
}

bool Unstuck() {
    Glue& g = TheGlue();
    std::lock_guard lock(g.mutex);
    g.want_unstuck = true;
    LOG_INFO(Core, "coop: unstuck: asked (row or /unstuck)");
    return true;
}

std::string UnstuckHeld() {
    Glue& g = TheGlue();
    std::lock_guard lock(g.mutex);
    return g.unstuck_held;
}

bool MapUnderway() {
    return g_map_underway.load(std::memory_order_acquire);
}

namespace {

bool ReadText(GuestRead read, std::uint64_t at, std::string& out) {
    char text[128] = {};
    if (at == 0) return false;
    // (byte by byte: a short string may end right before memory that cannot be read)
    for (std::size_t i = 0; i < sizeof text; ++i) {
        if (!read(at + i, &text[i], 1)) return false;
        if (text[i] == 0) {
            out.assign(text, i);
            return true;
        }
    }
    return false;
}

// The request as the game built it (CoopLiveEvents::addr).
HeldAsk ReadAsk(std::string_view name, std::uint64_t arg, GuestRead read) {
    namespace ev = CoopLiveEvents::addr;
    HeldAsk ask;
    ask.name = name;
    std::uint32_t count = 0;
    std::uint64_t entries = 0;
    if (!read(arg + ev::kArgCount, &count, 4) || !read(arg + ev::kArgEntries, &entries, 8) || count > 32 ||
        (count != 0 && entries == 0)) {
        ask.whole = false;
        return ask;
    }
    for (std::uint32_t i = 0; i < count; ++i) {
        const std::uint64_t entry = entries + ev::kArgEntrySize * i;
        HeldAsk::Arg a;
        std::uint32_t type = 0;
        std::uint64_t at = 0;
        bool ok = read(entry + ev::kEntryType, &type, 4) && read(entry + ev::kEntryName, &at, 8) &&
                  ReadText(read, at, a.name);
        if (ok && type == ev::kTypeString) {
            ok = read(entry + ev::kEntryValue, &at, 8) && ReadText(read, at, a.text.emplace());
        } else if (ok && type == ev::kTypeBool) {
            std::uint8_t on = 0;
            ok = read(entry + ev::kEntryValue, &on, 1);
            a.flag = on != 0;
        } else {
            ok = false;
        }
        if (!ok) {
            ask.whole = false;
            continue;
        }
        ask.args.push_back(std::move(a));
    }
    // Its starter: the link names the actor's record and generation; the record names the actor (coop_actor_live.h).
    std::uint64_t record = 0, actor = 0;
    std::uint32_t generation = 0xffffffffu;
    if (read(arg + CoopNativeGuard::kArgStarter + CoopNativeGuard::kLinkUnit, &record, 8) && record != 0 &&
        read(arg + CoopNativeGuard::kArgStarter + CoopNativeGuard::kLinkId, &generation, 4) &&
        generation != 0xffffffffu) {
        std::uint32_t now = 0;
        if (read(record + CoopActorLive::kRecordActor, &actor, 8) &&
            read(record + CoopActorLive::kRecordGeneration, &now, 4) && now == generation &&
            CoopActorLive::Live(actor, read)) {
            ask.starter = actor;
        } else {
            ask.whole = false;  // (by name alone its flow may wait for the starter for ever)
        }
    }
    return ask;
}

} // namespace

bool RefuseWhileHeld(std::string_view name, std::uint64_t arg, GuestRead read) {
    const HeldNow held = g_held_now.load(std::memory_order_acquire);
    if (arg == 0 || !HeldRefuses(held, name) ||
        SteadyUs() - g_held_us.load(std::memory_order_acquire) > kHeldFreshUs) {
        return false;
    }
    const char* const where = held == HeldNow::hands ? "in another player's hands" : "not landed yet";
    HeldAsk ask = ReadAsk(name, arg, read);
    Glue& g = TheGlue();
    std::lock_guard lock(g.mutex);
    g.held_asks.Refused();   // kept or not: the lift is let go, so its asker (or the game) can be heard again
    static int said = 0;
    const auto say = [&](std::string_view what) {
        if (said++ < 40) {
            LOG_INFO(Core, "coop: teleport: the game asks for the event {} while our Link is {}: not started, {}", name,
                     where, what);
        }
    };
    if (name == kMapChangeEvent) {
        const auto* scene = ask.Find("NextBanc");
        const auto* start = ask.Find("NextStartPos");
        if (!g.on || !g.by_event || !scene || !scene->text || scene->text->empty() || !start || !start->text) {
            say("the lift is let go; its scene was not read: only the game can ask it again");
            return true;
        }
        if (g.map_ask.active()) {
            if (g.map_ask.scene() != *scene->text || g.map_ask.start() != *start->text) {
                say("dropped: the map change to " + *scene->text + " (one to " + g.map_ask.scene() +
                    " waits already)");
            }
            return true;
        }
        const auto* boot = ask.Find("BootEventName");
        const auto* air = ask.Find("IsCheckAir");
        g.relayed_map = Glue::RelayedMap{*scene->text, *start->text,
                                         boot && boot->text ? *boot->text : ArrivalEvent(*scene->text, *start->text),
                                         air && air->flag};
        g.map_ask.WantRelayed(*scene->text, *start->text, g.scene_now, g.clock.now());
        say("the lift is let go and the map change to " + *scene->text + " at " + *start->text +
            " asked again once our Link stands");
        return true;
    }
    if (AskerRepeats(name)) {
        say("the lift is let go; the game asks it again by itself");
    } else if (!g.on || !ask.whole) {
        say("the lift is let go; not all of it was read: only the game can ask it again");
    } else if (g.held_asks.Keep(std::move(ask), g.scene_now, g.clock.now())) {
        g_held_kept.store(true, std::memory_order_release);
        say("the lift is let go and it is asked again once our Link stands");
    } else if (!g.held_asks.Has(name)) {
        say("dropped: other events wait already");
    }
    return true;
}

void NoteEventTaken(std::string_view name) {
    if (!g_held_kept.load(std::memory_order_acquire)) return;
    Glue& g = TheGlue();
    std::lock_guard lock(g.mutex);
    if (g.held_asks.Taken(name)) {
        LOG_INFO(Core, "coop: teleport: the event {} was asked again by the game itself and taken: not asked by us", name);
    }
}

bool Leaving() {
    return g_leaving.load(std::memory_order_acquire);
}

bool MenuInFront() {
    return GameMenuUp();
}

bool Underway() {
    Glue& g = TheGlue();
    std::lock_guard lock(g.event_mutex);
    return g.underway;
}

bool ToEntrance() {
    Glue& g = TheGlue();
    std::lock_guard lock(g.mutex);
    if (!g.on) {
        LOG_INFO(Core, "coop: teleport: respawn at the entrance: off (LICHII_COOP_TELEPORT=0)");
        return false;
    }
    // A place move in our own scene (Frame); the map change event only as its fallback, and only with by_event
    // (#197: no event of ours may carry it, and a request left for a talk would load later, at a bad moment).
    g.want_entrance = true;
    g.respawn_moved.Ask(Asker::dbno);
    return true;
}

void SetComeBack(bool on) {
    g_come_back_on.store(on);
}

bool MapChange(std::string scene, std::string start) {
    Glue& g = TheGlue();
    std::lock_guard lock(g.mutex);
    if (!g.on || !g.by_event) {
        LOG_INFO(Core, "coop: teleport: map change to {}: off (needs the map change event)", scene);
        return false;
    }
    if (start.empty()) {
        const auto first = DefaultStart(scene);
        if (!first) {
            LOG_INFO(Core, "coop: teleport: map change to {}: no start point known", scene);
            return false;
        }
        start = *first;
    }
    // (replaces an arrival watch retry still waiting)
    LOG_INFO(Core, "coop: teleport: map change to {} at {}: held until our Link stands free", scene, start);
    g.relayed_map.reset();
    g.map_ask.Want(std::move(scene), std::move(start), false, g.clock.now());
    return true;
}

MapAsk::Phase MapChangePhase(std::string_view scene) {
    Glue& g = TheGlue();
    std::lock_guard lock(g.mutex);
    return g.map_ask.scene() == scene ? g.map_ask.phase() : MapAsk::Phase::none;
}

void DropMapChange(std::string_view why) {
    Glue& g = TheGlue();
    std::lock_guard lock(g.mutex);
    if (!g.map_ask.active()) return;
    LOG_INFO(Core, "coop: teleport: map change to {} at {}: dropped ({})", g.map_ask.scene(), g.map_ask.start(), why);
    g.map_ask.Drop();
}

bool WantsSoloFrame() {
    Glue& g = TheGlue();
    if (MapUnderway()) return true;   // (until Frame has seen its end: LoadUnderway)
    if (g.starter.active() || g.watch.active() || g.trip.phase() != Trip::Phase::idle) {
        return true;   // (present-thread state: read where Frame writes it)
    }
    {
        std::lock_guard lock(g.mutex);
        if (g.map_ask.active()) return true;
        // (the session left in the middle of a carry: an event of the game's refused then is still ours to ask again)
        if (!g.held_asks.empty()) return true;
    }
    std::lock_guard lock(g.event_mutex);
    // Frame clears both on the call that ends the window: the svc cave's caller never Steps a left-open event.
    return g.events_open || g.underway || g.entrance_until_us != 0 || g.relay_until_us != 0;
}

std::optional<bool> TakeRespawnMove(Asker asker) {
    Glue& g = TheGlue();
    std::lock_guard lock(g.mutex);
    return g.respawn_moved.Take(asker);
}

void OnEvent(const coop::net::Event& event, coop::net::Client& client) {
    using coop::net::EventKind;
    Glue& g = TheGlue();
    std::lock_guard lock(g.mutex);
    switch (event.kind) {
    case EventKind::join_request: {
        std::string name = "P" + std::to_string(event.player);
        for (const auto& p : client.players()) {
            if (p.number == event.player && !p.nickname.empty()) {
                name = p.nickname;
            }
        }
        if (!g.on) {
            client.refuse_join(event.player, event.request_id, coop::protocol::JoinRefuseReason::declined);
            LOG_INFO(Core, "coop: teleport: {} asked to come here: refused (off)", name);
            break;
        }
        const Answer a = g.answer;
        if (a.accept) {
            const bool sent = client.accept_join(event.player, event.request_id, a.target);
            LOG_INFO(Core, "coop: teleport: {} asked to come here: {} at {:.1f} {:.1f} {:.1f}{}", name,
                     a.target.scene, a.target.position[0], a.target.position[1], a.target.position[2],
                     sent ? "" : " (not sent)");
            if (sent) {
                g.lines.push_back("teleport: " + name + " is coming to you");
            }
        } else {
            client.refuse_join(event.player, event.request_id, a.reason);
            LOG_INFO(Core, "coop: teleport: {} asked to come here: refused, reason {} ({})", name,
                     static_cast<int>(a.reason), a.why);
        }
        break;
    }
    case EventKind::join_accepted:
        g.answers.push_back({Answered::Kind::accepted, event.player, event.join_target, {}});
        break;
    case EventKind::join_refused:
        g.answers.push_back({Answered::Kind::refused, event.player, {}, event.join_reason});
        break;
    case EventKind::join_timed_out:
        g.answers.push_back({Answered::Kind::timed_out, event.player, {}, {}});
        break;
    case EventKind::player_left:
        g.answers.push_back({Answered::Kind::left, event.player, {}, {}});
        break;
    case EventKind::disconnected:
        g.answers.push_back({Answered::Kind::left, 0, {}, {}});
        break;
    default:
        break;
    }
}

void Frame(Core::System& system, std::uint64_t main_base, const std::optional<coop::host::PlayerReading>& reading,
           coop::host::Session* session, std::uint64_t server_now_us) {
    Glue& g = TheGlue();
    const std::uint64_t now = SteadyUs();
    Local local;
    if (main_base != 0 && reading) {
        local.scene = reading->scene;
        local.position = Vec{reading->position[0], reading->position[1], reading->position[2]};
        local.rotation = reading->rotation;
        local.age = reading->age;
        local.event = reading->event_running.value_or(false);  // G1: any event (the trip is an event of its own; the game takes one at a time)
        local.fighting = CoopBoss::Fighting();
        CoopHook::EmulatorMemory memory(system.ApplicationMemory(), main_base);
        coop::host::GameFlags flags(memory);
        local.reserved_banc = flags.get_string64(RequestFlags().banc);
        local.loading_banc = flags.get_bool(RequestFlags().loading).value_or(false);
        local.load_pending = flags.get_enum(kControlInEvent) == std::optional<std::uint32_t>(kChangeBancOnEvent);
        local.menu = GameMenuUp();
        local.world_held = CoopRogue::PartyHeld();
        local.link = reading->link_actor;   // rca-trial-start-warp-0144: the place outlives Link (issue #341)
    }
    g.link_home.Look(now);
    if (local.link) {  // (his id: with no session this does not run each frame, so his going may not be seen)
        CoopHook::EmulatorMemory memory(system.ApplicationMemory(), main_base);
        const std::uint64_t link = coop::host::PlayerReader(memory).find_player_actor().value_or(0);
        const std::uint32_t id =
            link != 0 ? coop::host::read_u32(memory, link + CoopNativeGuard::kActorId).value_or(0) : 0;
        local.not_here = !g.link_home.Here(local.scene.value_or(""), link, id);
    } else {
        local.not_here = true;  // (only the place he left is there to read)
        if (main_base == 0) g.link_home = {};  // (no game: the next one's actor ids count from the start again)
    }
    // warp-held-softlock: held, being lifted (asked yes) or thrown, or holding another player.
    const CoopPuppet::LiftHold hold = CoopPuppet::LiftHoldRead();
    local.in_hands = g.hands.Tick(CoopLiftPlayerGame::Carried() || CoopLiftPlayerGame::OurInputOff() ||
                                      CoopLiftPlayerGame::Lifting(),
                                  session != nullptr ? std::optional<GameHold>(GameHold{hold.holds, hold.steps})
                                                     : std::nullopt,
                                  now);
    {
        // carried-warp-269: held by another player (RefuseWhileHeld). Nothing is held back once an event or a load
        // runs: what comes then (the event's own follow-ups, an arrival) belongs to it.
        const bool lifter = CoopPuppet::OurLinkLifterHeld();
        const bool busy = !local.scene || !local.link || local.loading_banc || local.load_pending || LoadReserved(local);
        HeldNow held = HeldNow::free;
        if (session == nullptr || busy) {
            g.held = HandsGate{};
        } else {
            const bool hands = lifter || (CoopLiftPlayerGame::Carried() && !CoopLiftPlayerGame::OurFlightButtons());
            const bool gate = g.held.Tick(hands || CoopLiftPlayerGame::OurInputOff(), GameHold{lifter, hold.steps}, now);
            held = local.event ? HeldNow::free : hands ? HeldNow::hands : gate ? HeldNow::landing : HeldNow::free;
        }
        g_held_us.store(now, std::memory_order_release);
        g_held_now.store(held, std::memory_order_release);
    }
    g.grounded.Add(local, now);
    bool load_runs = local.loading_banc;
    if (main_base != 0 && !reading) {  // (a load has no reading)
        CoopHook::EmulatorMemory memory(system.ApplicationMemory(), main_base);
        load_runs = coop::host::GameFlags(memory).get_bool(RequestFlags().loading).value_or(false);
    }
    const std::uint64_t game_now = g.clock.Tick(now, g.steps.load(), load_runs);
    if (g.starter.active() && main_base != 0) {
        // Also during the load (no reading then): the game reads the starter right after it. A plain write into the
        // flag's own text, nothing queued (#197).
        CoopHook::EmulatorMemory memory(system.ApplicationMemory(), main_base);
        coop::host::GameFlags flags(memory);
        const bool write = g.starter.Tick(flags.get_string64(RequestFlags().banc), flags.get_string64(kReservedStarter),
                                          flags.get_bool(RequestFlags().loading).value_or(false), game_now);
        if (write) {
            const bool ok = coop::host::GameFlags::set_string64_now(memory, kReservedStarter, "");
            if (g.starter.writes() == 1 || !ok) {
                LOG_INFO(Core, "coop: teleport: {} has no entrance actor named {}: the arrival event's starter {} "
                         "(as the game's own entries to a boss stage reserve it)",
                         g.starter.scene(), g.starter.start(), ok ? "emptied" : "NOT emptied");
            }
        } else if (!g.starter.active()) {
            LOG_INFO(Core, "coop: teleport: the arrival at {} of {} is over: its starter was emptied {} time(s)",
                     g.starter.start(), g.starter.scene(), g.starter.writes());
        }
    }

    if (g.watch.active() && main_base != 0) {
        // Also during the load and with no Link (no reading then): the flags are the game's own.
        CoopHook::EmulatorMemory memory(system.ApplicationMemory(), main_base);
        coop::host::GameFlags flags(memory);
        const bool loading = flags.get_bool(RequestFlags().loading).value_or(false);
        switch (g.watch.Tick(flags.get_string64(RequestFlags().banc), loading, local.event, game_now)) {
        case ArrivalWatch::Act::none:
        case ArrivalWatch::Act::untaken:  // the Trip's and the respawn's own fallbacks handle a change never taken
            break;
        case ArrivalWatch::Act::arrived:
            if (g.watch.retries() > 0) {
                LOG_INFO(Core, "coop: teleport: arrival watch: {} at {} arrived after {} retry(s)", g.watch.scene(),
                         g.watch.start(), g.watch.retries());
                std::lock_guard lock(g.mutex);
                if (g.map_ask.retry()) {
                    g.map_ask.Drop();  // (a late arrival: the retry is not asked into the play after it)
                }
            }
            break;
        case ArrivalWatch::Act::retry:
        {
            LOG_WARNING(Core, "coop: teleport: arrival watch: the load to {} at {} ended {} s ago and no arrival event "
                        "began (black picture): asking the map change again with no starter (retry {} of {})",
                        g.watch.scene(), g.watch.start(), ArrivalWatch::kStuckUs / 1'000'000, g.watch.retries(),
                        ArrivalWatch::kMaxRetries);
            std::lock_guard lock(g.mutex);
            g.relayed_map.reset();
            g.map_ask.Want(g.watch.scene(), g.watch.start(), true, game_now);
        }
            break;
        case ArrivalWatch::Act::gave_up:
        {
            LOG_WARNING(Core, "coop: teleport: arrival watch: no arrival at {} of {} after {} retry(s): given up",
                        g.watch.start(), g.watch.scene(), g.watch.retries());
            std::lock_guard lock(g.mutex);
            if (g.map_ask.retry()) {
                g.map_ask.Drop();  // a retry still held (no free frame, no Link) is not asked after this
            }
            g.Line(kNoArrivalLine);
        }
            break;
        }
    }

    std::optional<std::pair<std::uint8_t, std::string>> want;
    std::vector<Answered> answers;
    bool want_beside = false;
    bool beside_same = false;
    bool want_entrance = false;
    // (the title: what was asked in the last game is never asked in the next file loaded)
    if (CoopSave::OnTitle()) DropMapChange("the title is up");
    std::optional<std::pair<std::string, std::string>> want_map;
    std::optional<Glue::RelayedMap> relayed;
    bool map_retry = false;
    int map_try = 0;
    AskForm map_form = AskForm::map_change;
    std::string map_pending;
    std::optional<HeldAsk> relay;  // carried-warp-269: to ask the game for now
    // fix-mapchange-refused-0152: what the game's manager showed at the last answer of 0, and our arrival events.
    Refusal map_refusal;
    std::vector<std::string> map_arrivals;
    {
        std::lock_guard lock(g.event_mutex);
        if (g.answer_seen.load() == 0) map_refusal = g.refusal;
        map_arrivals = g.arrivals;
    }
    const std::string map_refusal_text = RefusalText(map_refusal);
    {
        std::lock_guard lock(g.mutex);
        // rca-trial-start-warp-0144: held while no Link stands (a run file's load: the place is read ~90 frames
        // before his actor), asked on a free frame, asked again while the game does not take it (MapAsk).
        const auto phase = g.map_ask.phase();
        // (a stalled game takes nothing: no ask is made nor counted until its main thread runs again)
        switch (g.clock.stalled() ? MapAsk::Act::none : g.map_ask.Tick(local, main_base != 0, game_now)) {
        case MapAsk::Act::ask:
            want_map = std::make_pair(g.map_ask.scene(), g.map_ask.start());
            map_retry = g.map_ask.retry();
            map_form = g.map_ask.form();
            map_pending = g.map_ask.pending();
            g.map_ask.Asked(game_now);
            g_map_underway.store(true, std::memory_order_release);   // (at once: no party's pause goes in behind it)
            map_try = g.map_ask.asks();
            relayed = g.relayed_map;
            break;
        case MapAsk::Act::again:
        {
            // fix-mapchange-refused-0152: the next ask is the one the manager's state lets through.
            const AskForm next = NextAskForm(map_refusal, map_arrivals);
            g.map_ask.Refused(next, map_refusal.pending);
            LOG_WARNING(Core, "coop: teleport: map change to {} at {}: not taken {} s after its ask: asked again on "
                        "the next free frame ({} of {}); {}{}{}; next: {}", g.map_ask.scene(), g.map_ask.start(),
                        MapAsk::kAgainUs / 1'000'000, g.map_ask.asks() + 1, MapAsk::kMaxAsks, g.AnswerText(),
                        map_refusal_text.empty() ? "" : ": ", map_refusal_text, AskFormText(g.map_ask.form()));
        }
            break;
        case MapAsk::Act::failed:
            LOG_WARNING(Core, "coop: teleport: map change to {} at {}: given up, {}; {}{}{}", g.map_ask.scene(),
                        g.map_ask.start(), g.map_ask.why(), g.AnswerText(), map_refusal_text.empty() ? "" : ": ",
                        map_refusal_text);
            break;
        case MapAsk::Act::overtaken:
            LOG_INFO(Core, "coop: teleport: map change to {} at {} (the game's own, refused while our Link was held): "
                     "dropped, {}", g.map_ask.scene(), g.map_ask.start(), g.map_ask.why());
            break;
        case MapAsk::Act::none:
            if (phase == MapAsk::Phase::asked && g.map_ask.phase() == MapAsk::Phase::taken) {
                LOG_INFO(Core, "coop: teleport: map change to {} at {}: taken by the game", g.map_ask.scene(),
                         g.map_ask.start());
            }
            break;
        }
        if (local.scene) g.scene_now = *local.scene;
        {
            auto held = g.held_asks.Tick(local, g.map_ask.active() || g.trip.phase() == Trip::Phase::travelling, game_now);
            for (const auto& [name, why] : held.dropped) {
                LOG_INFO(Core, "coop: teleport: the event {} refused while our Link was held is dropped: {}", name, why);
            }
            relay = std::move(held.ask);
            g_held_kept.store(!g.held_asks.empty(), std::memory_order_release);
        }
        g.answer = AnswerFor(local, g.grounded);
        want = std::exchange(g.want, std::nullopt);
        answers = std::exchange(g.answers, {});
        want_beside = std::exchange(g.want_beside, false);
        beside_same = std::exchange(g.beside_same_scene, false);
        want_entrance = std::exchange(g.want_entrance, false);
    }

    if (want_entrance) {
        // (NEXT2-306: which step was read, and where we lay, could not be told from the log)
        const std::string report = ReadFightBox(system, main_base, local);
        if (!report.empty()) {
            LOG_INFO(Core, "coop: teleport: respawn: no-escape boxes here: {} (we lay at {:.1f} {:.1f} {:.1f})", report,
                     local.position->x, local.position->y, local.position->z);
        }
    }
    if (want_entrance && local.fight_box != nullptr) {
        LOG_INFO(Core, "coop: teleport: in the no-escape box of {} {}: no move out of that fight", local.fight_box->scene,
                 local.fight_box->step);
    }
    // Down but not out's respawn: how its move goes (nothing: not known yet).
    std::optional<bool> respawn_moved;
    std::vector<Trip::Actions> all;
    if (want) {
        all.push_back(g.trip.Start(want->first, want->second, local, now, want_beside && beside_same));
        g.beside_to = want_beside ? want->first : 0;
        if (g.beside_to != 0 && !all.back().ask) {
            respawn_moved = false;  // refused at once (an event of ours, a boss fight, not connected)
            g.beside_to = 0;
        }
    }
    if (want_entrance) {
        // The game's own respawn point: our scene again, at its entrance nearest us. Same scene, so a place move
        // (respawn-289: no load, no arrival event that can stay black); the map change event only when the move
        // cannot be asked.
        // (fix-respawn-no-escape: in our own fight up inside it, never past the game's NoEscape box)
        const auto self = session != nullptr
                              ? session->with_client([](coop::net::Client& c) { return c.player_number(); })
                              : std::uint8_t{0};
        const auto made = local.scene ? BossMadeIn(*local.scene) : std::nullopt;
        const auto plan = PlanEntranceRespawn(local, local.scene ? CoopBoss::FightRoomIn(*local.scene) : nullptr, self,
                                              made);
        if (local.scene && CoopBoss::RoomOfScene(*local.scene) != nullptr) {
            LOG_INFO(Core, "coop: teleport: respawn: the boss of {} in our game: {} ({})", *local.scene,
                     !made ? "not read" : *made ? "made" : "not made",
                     CoopBoss::BossName(*CoopBoss::RoomOfScene(*local.scene)));
        }
        const bool in_fight = plan && plan->kind != EntranceRespawn::Kind::entrance;
        // (row 289: a boss room runs inside its dungeon's scene, so the line says when our boss fight ran;
        // tools/seen_check.py keys on it)
        const char* const boss = local.fighting ? " in our boss fight" : "";
        const auto start = plan && !in_fight ? std::optional<std::string>(plan->start) : std::nullopt;
        bool placed = false;
        if (plan && plan->place && main_base != 0 && local.link && !local.loading_banc && !local.event &&
            !LoadReserved(local)) {
            placed = CoopBoss::MoveLink(system, main_base,
                                        CoopBoss::Vec{plan->place->x, plan->place->y, plan->place->z});
            if (in_fight) {
                LOG_INFO(Core, "coop: teleport: respawn inside our fight ({}) in {}{}: place move to {:.1f} {:.1f} "
                               "{:.1f}: {}",
                         plan->kind == EntranceRespawn::Kind::fight_arrival ? "its arrival spot" : "where we lay",
                         plan->scene, boss, plan->place->x, plan->place->y, plan->place->z,
                         placed ? "asked" : "NOT asked");
            } else {
                LOG_INFO(Core,
                         "coop: teleport: respawn at the entrance {} of {}{}: place move to {:.1f} {:.1f} {:.1f}: {}",
                         plan->start, plan->scene, boss, plan->place->x, plan->place->y, plan->place->z,
                         placed ? "asked" : "NOT asked (LICHII_COOP_BOSS=0?): the map change event instead");
            }
        }
        // (row 329: nor in the gap between the game's own map change event and its load: LoadReserved)
        if (placed) {
            respawn_moved = true;
        } else if (!start || !g.by_event || main_base == 0 || !local.link || local.loading_banc || local.event ||
                   local.menu || LoadReserved(local)) {
            // (review-pr-412: under a game menu the map change event is refused while the world runs under it, and
            // in solo it waits for the menu: not asked, so the respawn says failed and falls back, never a false done)
            respawn_moved = false;
            LOG_INFO(Core, "coop: teleport: respawn at the entrance: not asked ({})",
                     in_fight              ? "in our fight: no map change out of it"
                     : !start              ? "no start point known here"
                     : !g.by_event         ? "no place move, and the map change event is off"
                     : main_base == 0      ? "no game"
                     : !local.link         ? "our Link's actor is missing"
                     : local.loading_banc  ? "a load runs"
                     : local.event         ? "an event runs"
                     : local.menu          ? "a game menu is in front"
                                           : "a scene load is reserved");
        } else if (local.in_hands) {
            // warp-held-softlock: through MapAsk, which has the hands let go first and then asks.
            std::lock_guard lock(g.mutex);
            g.map_ask.Want(*local.scene, *start, false, game_now);
            respawn_moved = true;
            LOG_INFO(Core, "coop: teleport: respawn at the entrance {} of {}{}: held until our Link is out of the hands",
                     *start, *local.scene, boss);
        } else {
            Trip::Actions entrance;
            entrance.scene = *local.scene;
            entrance.start = *start;
            entrance.start_event = true;  // the game's map change event: at once (no talk or sign needed)
            all.push_back(std::move(entrance));
            g.entrance_until_us = now + Glue::kEntranceOpenUs;
            respawn_moved = true;
            LOG_INFO(Core, "coop: teleport: respawn at the entrance {} of {}{}", *start, *local.scene, boss);
        }
    }
    if (want_map) {
        // The bridge's warp, the arena, the HV place, the arrival watch's retry: the same map change event as the
        // respawn's entrance, with the scene and start asked for, on a free frame with our Link standing (MapAsk).
        {
            Trip::Actions map;
            map.scene = want_map->first;
            map.start = want_map->second;
            map.start_event = true;
            map.no_starter = map_retry;
            map.no_link = map_form == AskForm::no_link;
            if (map_form == AskForm::pending_event) map.pending_event = map_pending;
            all.push_back(std::move(map));
            g.entrance_until_us = now + Glue::kEntranceOpenUs;
            LOG_INFO(Core, "coop: teleport: map change to {} at {} ({}, ask {} of {}: {})", want_map->first,
                     want_map->second, map_retry ? "arrival watch retry" : "map change", map_try, MapAsk::kMaxAsks,
                     AskFormText(map_form));
        }
    }
    for (const auto& a : answers) {
        if (g.beside_to != 0 && a.player == g.beside_to && a.kind != Answered::Kind::accepted) {
            respawn_moved = false;  // refused, no answer, or they left
            g.beside_to = 0;
        }
        switch (a.kind) {
        case Answered::Kind::accepted:
        {
            std::optional<coop::protocol::Age> their_age;
            if (session != nullptr) {
                their_age = session->with_presence([&](coop::presence::Presence& p) {
                    const auto* pl = p.player(a.player);
                    return pl ? pl->age() : std::nullopt;
                });
            }
            all.push_back(g.trip.Accepted(a.player, a.target, local, now, their_age));
        }
            break;
        case Answered::Kind::refused:
            all.push_back(g.trip.Refused(a.player, a.reason));
            break;
        case Answered::Kind::timed_out:
            all.push_back(g.trip.TimedOut(a.player));
            break;
        case Answered::Kind::left:
            all.push_back(g.trip.Left(a.player));
            break;
        }
    }
    all.push_back(g.trip.Tick(local, now));
    // design-unstuck-row-0143: only in a session (solo: the solo frame passes no session; nothing here runs then)
    if (session != nullptr) {
        UnstuckFrame(system, main_base, local, *session, server_now_us, now);
        ComeBackFrame(system, main_base, local, *session, now, all);   // design-join-load-place-0142 phase 3
        ComeBackCheck(local, now);
    } else {
        std::lock_guard lock(g.mutex);
        g.want_unstuck = false;
        g.unstuck_held.clear();
        g.unstuck.Drop();
        g.falls.Clear();
        g.rescue.Drop();
        g.come_back.reset();   // (a come-back is a session's: dropped with it)
        g.come_back_check.reset();
    }

    {
        std::lock_guard lock(g.event_mutex);
        g.main = main_base;
        if (local.loading_banc || now >= g.entrance_until_us) {
            g.entrance_until_us = 0;  // the respawn's map change was taken, or not in time
        }
        const bool entrance = g.entrance_until_us != 0;
        // (teleport-load-0130: nor under a game menu: Local::menu)
        if (relay) {
            LOG_INFO(Core, "coop: teleport: our Link stands: asking the event {} the game asked for while he was held",
                     relay->name);
            std::vector<CoopLiveEvents::Requester::Arg> args;
            for (auto& a : relay->args) args.push_back({std::move(a.name), std::move(a.text), a.flag});
            g.events.WantWith(relay->name, std::move(args), relay->starter, true);
            g.relay_name = relay->name;
            g.relay_until_us = now + Glue::kRelayOpenUs;
        }
        if (g.relay_until_us != 0 && (now >= g.relay_until_us || local.loading_banc)) {
            if (!g.relay_name.empty()) {
                LOG_WARNING(Core, "coop: teleport: the event {} asked again after the lift is dropped: {}", g.relay_name,
                            local.loading_banc ? "a load began first" : "the game had no free moment for it");
            }
            g.relay_name.clear();
            g.relay_until_us = 0;
        }
        g.events_open =
            (g.trip.phase() == Trip::Phase::travelling || entrance || g.relay_until_us != 0) && local.scene && !local.loading_banc && !local.menu;
        g.underway = g.trip.phase() == Trip::Phase::travelling || g.trip.phase() == Trip::Phase::settling ||
                     g.trip.phase() == Trip::Phase::asking_again || entrance;
    }
    for (auto& act : all) {
        if ((act.cancel_scene || act.release) && main_base != 0 && g.by_event) {
            // Nothing of ours is in the request flags: the game's own event reserved the scene, and clears it after
            // its arrival. Only a reservation of our scene the game made and never loaded (given up between its
            // event and its load) is emptied, or a later talk or sign would load it.
            if (act.release) {
                LOG_INFO(Core, "coop: teleport: scene change taken (the game's map change event)");
            }
            if (act.cancel_scene) {
                // teleport-load-0130: never while the game's event still waits to load it (Local::load_pending): that
                // event ends only by its load, and emptied, the picture stayed black for ever (owner's game
                // 2026-12-03). Kept, the load runs and the arrival event hands Link back.
                const bool ours = !local.loading_banc && !g.event_scene.empty() && local.reserved_banc &&
                                  *local.reserved_banc == g.event_scene;
                if (ours && local.load_pending) {
                    LOG_INFO(Core, "coop: teleport: the game's own load of {} is still under way (ChangeBancOnEvent): "
                             "its reservation is kept, the load hands Link back", g.event_scene);
                } else if (ours) {
                    ClearScene(system, main_base, true, false, std::nullopt);
                }
                g.event_scene.clear();
                g.event_start.clear();
            }
        } else if ((act.cancel_scene || act.release) && main_base != 0) {
            ClearScene(system, main_base, act.cancel_scene, act.restore_start, g.saved_start);
            if (act.cancel_scene) {
                g.saved_start.reset();  // the next trip reads it afresh
                g.saved_read = false;
            }
        }
        if (act.menu_wait_over) {
            LOG_WARNING(Core, "coop: teleport: a game menu has been in front for {} s: the trip's give-up clock runs "
                        "again (gamebreak-sweep-0130)", Trip::kMenuWaitUs / 1'000'000);
        }
        if (act.game_cleared) {
            LOG_INFO(Core, "coop: teleport: scene change cleared by the game after its arrival (nothing written)");
        }
        if (act.scene && g.by_event) {
            g.event_scene = *act.scene;
            g.event_start = act.start;
            LOG_INFO(Core, "coop: teleport: the scene change to {} at {} goes by the game's map change event",
                     *act.scene, act.start.empty() ? "-" : act.start);
        } else if (act.scene) {
            // Always with a start point of that scene: without one the game
            // keeps the old scene's start name and the picture stays black.
            if (main_base == 0 || act.start.empty() ||
                !AskScene(system, main_base, *act.scene, act.start, g.saved_start, g.saved_read)) {
                LOG_WARNING(Core, "coop: teleport: the scene change to {} at {} could not be asked", *act.scene,
                            act.start.empty() ? "-" : act.start);
            }
        }
        if (act.start_event && main_base != 0 && g.by_event) {
            CoopHook::EmulatorMemory memory(system.ApplicationMemory(), main_base);
            const std::uint64_t link = coop::host::PlayerReader(memory).find_player_actor().value_or(0);
            if (g.event_scene.empty() || g.event_start.empty() || link == 0) {
                LOG_WARNING(Core, "coop: teleport: the map change event not asked ({})",
                            link == 0 ? "our Link's actor was not found" : "no scene or start point");
                // An arrival watch retry not asked here: the watch still waits for it (retry_pending) and gives it
                // up with its line after kRetryWaitUs, never in silence.
            } else if (!act.pending_event.empty()) {
                // fix-mapchange-refused-0152: the manager waits for an arrival event of ours that never began and
                // refuses every other event meanwhile: that event itself, by name with no starter, as the game's
                // own AfterChangeBanc asks it for a start with no entrance actor. No new map change: the arrival
                // watch of the load before it stays as it is and sees this event begin.
                LOG_WARNING(Core, "coop: teleport: the game waits for the arrival event {} of a map change of ours, "
                            "which never began, and refuses every other event: asking that event itself with no "
                            "starter (then the map change to {} at {}, if it is still wanted)", act.pending_event,
                            g.event_scene, g.event_start);
                std::lock_guard lock(g.event_mutex);
                g.answer_seen = -1;
                g.refusal = {};
                g.event_link = 0;
                g.events.WantWith(act.pending_event, {}, 0);
            } else {
                // The refusal was read kAgainUs ago: with no starter only while our Link's gate still stands.
                const bool no_link = act.no_link &&
                                     StarterGate(coop::host::read_u32(memory, link + kStarterWord30).value_or(0),
                                                 coop::host::read_u32(memory, link + kStarterWord4ac).value_or(0));
                LOG_INFO(Core, "coop: teleport: asking the game's map change event {} for {} at {} (arrival {}{})",
                         kBancChangeEvent, g.event_scene, g.event_start, ArrivalEvent(g.event_scene, g.event_start),
                         no_link ? "; with no starter: our Link's actor starts no event now" : "");
                if (coop::host::GameFlags(memory).get_bool(kMapIconHidden).value_or(false)) {
                    const bool cleared = coop::host::GameFlags::set_bool(memory, kMapIconHidden, false);
                    LOG_INFO(Core, "coop: teleport: the area left had hidden the minimap "
                             "(MapIconDeactivateByAreaActor): {}", cleared ? "restore queued" : "NOT cleared");
                }
                std::lock_guard lock(g.event_mutex);
                g.answer_seen = -1;
                g.refusal = {};
                g.event_link = no_link ? 0 : link;
                std::string boot = ArrivalEvent(g.event_scene, g.event_start);
                bool check_air = false;
                if (relayed && relayed->scene == g.event_scene && relayed->start == g.event_start) {
                    boot = relayed->boot;  // (the game's own request, as it was)
                    check_air = relayed->check_air;
                }
                if (std::string arrival = boot; !arrival.empty()) {
                    std::erase(g.arrivals, arrival);
                    g.arrivals.push_back(std::move(arrival));
                    if (g.arrivals.size() > 4) g.arrivals.erase(g.arrivals.begin());
                }
                g.events.WantWith(kBancChangeEvent, BancChangeArgs(g.event_scene, g.event_start, boot, check_air), g.event_link);
                g.watch.Begin(g.event_scene, g.event_start, game_now, act.no_starter);
                if (g.fix_starter || act.no_starter) {
                    // The watch's retry empties the starter whatever the start: the arrival never began with it.
                    g.starter.Begin(g.event_scene, g.event_start, game_now, act.no_starter);
                } else if (!ArrivalHasStarter(g.event_scene, g.event_start)) {
                    LOG_INFO(Core, "coop: teleport: {} has no entrance actor named {}: the starter is kept "
                             "(LICHII_COOP_ARRIVAL_STARTER=keep)", g.event_scene, g.event_start);
                }
            }
        }
        if (g.beside_to != 0 && act.scene) {
            respawn_moved = true;  // the trip loads their scene: we arrive at its entrance, then beside them
            g.beside_to = 0;
        }
        if (g.beside_to != 0 && act.cancel_scene) {
            respawn_moved = false;  // the trip was given up before it moved us
            g.beside_to = 0;
        }
        if (act.move && local.position) {
            // fix-form-copy-tag-marker-0143: their place is their form's (CoopFormAnchor::SentPlace) while they are an
            // enemy form; with its copy live here we land beside that enemy (its framing radius toward where we stand),
            // not inside it. No live copy (Link, forms off, no copy in our pack): their place, as before.
            if (const auto copy = CoopFormCopiesGame::ShownCopyOf(g.trip.player())) {
                const float radius = CoopFormCopies::RadiusOfKind(copy->kind);
                const auto beside = CoopFormCopies::Beside({act.move->x, act.move->y, act.move->z},
                                                           {local.position->x, local.position->y, local.position->z},
                                                           radius);
                LOG_INFO(Core, "coop: teleport: player {} is a {} here: beside it ({:.1f} m)", g.trip.player(),
                         copy->kind.empty() ? std::string("form") : copy->kind, radius);
                act.move = Vec{beside[0], beside[1], beside[2]};
            }
        }
        if (act.move) {
            const bool ok = CoopBoss::MoveLink(system, main_base, CoopBoss::Vec{act.move->x, act.move->y, act.move->z});
            if (g.beside_to != 0) {
                respawn_moved = ok;
                g.beside_to = 0;
            }
            LOG_INFO(Core, "coop: teleport: move to {:.1f} {:.1f} {:.1f}: {}", act.move->x, act.move->y,
                     act.move->z, ok ? "asked" : "NOT asked (no Link, or LICHII_COOP_BOSS=0)");
            if (!ok) {
                act.lines.push_back("teleport: could not move Link (no Link yet, or boss rooms are off: "
                                    "LICHII_COOP_BOSS=0)");
            }
        }
        if (act.ask) {
            const std::uint8_t to = *act.ask;
            const bool sent = session != nullptr && session->with_client([&](coop::net::Client& c) {
                return c.request_join(to).has_value();
            });
            LOG_INFO(Core, "coop: teleport: asked player {} where they are{}", to, sent ? "" : " (not sent)");
            if (!sent) {
                act.lines.push_back("teleport: could not ask (not connected?)");
                (void)g.trip.Left(0);  // asking: nothing to clear in the game
            }
        }
    }
    if (g.beside_to != 0 && g.trip.phase() == Trip::Phase::idle) {
        // design-unstuck-row-0143 phase 2: the trip ended with no move and no scene (an answer it would not follow:
        // another scene for a same-scene-only Beside, another age, busy): the asker is told, never left waiting
        respawn_moved = false;
        g.beside_to = 0;
    }
    std::lock_guard lock(g.mutex);
    for (auto& act : all) {
        for (auto& line : act.lines) {
            g.Line(std::move(line));
        }
    }
    if (respawn_moved) {
        g.respawn_moved.Done(*respawn_moved);
    }
    // fix-trial-age-pick-black-screen-0152 (LoadUnderway): an ask only held (g.map_ask waits) is not under way yet
    const bool ours = g.map_ask.phase() == MapAsk::Phase::asked || g.starter.active() || g.watch.active() ||
                      g.trip.phase() == Trip::Phase::travelling || g.trip.phase() == Trip::Phase::settling;
    g_map_underway.store(g.load_underway.Tick(ours, local, now), std::memory_order_release);
    // warp-held-softlock: the lift frame after this one ends our lift (the game's own drop); asked again every frame
    // until the hands are empty (HandsGate).
    const bool travelling = g.trip.phase() == Trip::Phase::travelling;
    // carried-warp-269: a request of the game's waits for the hands (under g.mutex, taken above: RefuseWhileHeld is the
    // game's thread)
    const bool refused = g.held_asks.LetGo();
    g_leaving.store(g.map_ask.active() || travelling || refused, std::memory_order_release);
    if (LetGoWanted(local, g.map_ask.phase() == MapAsk::Phase::held || refused, travelling)) {
        CoopLiftPlayerGame::LetGo();
    }
}

void SetMenuProbe(std::function<bool()> probe) {
    std::lock_guard lock(g_menu_probe_mutex);
    g_menu_probe = std::move(probe);
}

std::vector<std::string> TakeLines() {
    Glue& g = TheGlue();
    std::lock_guard lock(g.mutex);
    return std::exchange(g.lines, {});
}

} // namespace CoopTeleport
