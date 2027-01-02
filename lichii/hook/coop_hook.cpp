// Co-op presence inside the emulator (plan stage 1 step 1).
//
// Threads:
// - the present thread calls OnFrame: it reads the local player from guest
//   memory and hands it to coop::host::Session::frame, which queues
//   PLAYER_STATUS and PLAYER_SAMPLE; then it works out where the other players
//   are shown from the session's presence;
// - the network thread runs Session::service: it sends what frame() queued,
//   runs ENet and feeds what comes in to presence (docs/host.md, "Session");
// - the Qt co-op window reads OverlayLines() a few times a second.
// Lock order: the session's network lock, then its presence lock, then
// view_mutex. OnFrame never holds two at once.

#include "coop_hook.h"
#include "coop_smooth_stats.h"  // design-sync-smoothness-0152 P0
#include "coop_freeze_watch.h"  // fix-native-adopt-freeze-0144
#include "coop_mem_probe.h"
#include "coop_fresh.h"
#include "coop/protocol/join_password.hpp"
#include "coop/protocol/scene_place.hpp"
#include "coop_caller_orders.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <utility>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include <fmt/format.h>

#include "common/fs/path_util.h"
#include "common/logging.h"
#include "core/arm/debug.h"
#include "core/core.h"
#include "core/hle/kernel/k_process.h"
#include "core/loader/loader.h"
#include "core/memory.h"

#include "coop/host/game_items.hpp"
#include "coop/host/game_memory.hpp"
#include "coop/host/notify.hpp"
#include "coop/host/lent_keys.hpp"
#include "coop/host/lent_pouch.hpp"
#include "coop/host/map_drop_log.hpp"
#include "coop/host/one_way_keeper.hpp"
#include "coop/host/player_reader.hpp"
#include "coop/host/scene.hpp"
#include "coop/host/session.hpp"
#include "coop/net/client.hpp"
#include "coop/net/link_end.hpp"
#include "coop/net/pc_id.hpp"
#include "coop/net/sync_switches.hpp"
#include "coop/overlay/overlay.hpp"
#include "coop/presence/presence.hpp"
#include "coop/version.hpp"
#include "coop_boss.h"
#include "coop_ganon_arms.h"
#include "coop_ganon_arrows.h"
#include "coop_ganon_sword.h"
#include "coop_ganon_helpers.h"
#include "coop_ganon_intro.h"
#include "coop_gold_mode.h"
#include "coop_own_record.h"
#include "coop_race_clock.h"
#include "coop_race_mode.h"
#include "coop_own_file.h"
#include "coop_boss_beaten.h"
#include "coop_boss_group.h"
#include "coop_boss_sisters_hold.h"
#include "coop_end_stage.h"
#include "coop_frame_clock.h"
#include "coop_show_delay.h"  // interactions-smooth P6: the show delay's floor
#include "coop_shown_queue.h"  // design-sync-all-0152 S6
#include "coop_boss_scenes.h"
#include "coop_rush_end.h"  // build-rush-end-p1-0144: CoopRushEnd::kMaxAgeUs
#include "coop_rogue_run.h"
#include "coop_shield_shots.h"
#include "coop_teleport_game.h"
#include "coop_emote_game.h"
#include "coop_ping_game.h"
#include "coop_pvp_game.h"
#include "coop_heroes_villains_game.h"
#include "coop_hv_place_game.h"
#include "coop_hv_setup_game.h"
#include "coop_hv_side_game.h"
#include "coop_hv_spirit_game.h"
#include "coop_party_wait_game.h"
#include "coop_boss_rings_game.h"
#include "coop_enhance_game.h"
#include "coop_lift_player_game.h"
#include "coop_native_player_game.h"
#include "coop_pvp_native_game.h"
#include "coop_lobby_game.h"
#include "coop_dbno_game.h"
#include "coop_deeds.h"
#include "coop_dungeon_card.h"
#include "coop_hallway.h"
#include "coop_horse_call.h"  // row 294: the game's horse manager asked for Epona co-op registered mid-area
#include "coop_mod_share.h"
#include "coop_mod_data.h"
#include "coop_pack_notice.h"
#include "coop_name_privacy.h"
#include "coop_scene_probe.h"
#include "coop_camera.h"
#include "coop_colors.h"
#include "coop_chat.h"
#include "coop_hud_hearts.h"
#include "coop_hud.h"  // the HUD's hearts (PLAYER_LIFE), docs/overlay.md
#include "coop_cheats.h"
#include "coop_cheat_give.h"
#include "coop_link_life.h"
#include "coop_rogue_grants.h"  // Trial of Courage P3: a pick's grant given on the present frame
#include "coop_rogue_arena.h"   // build-trial-child-start-0144: Adult Link's area load (the arena row's adult scene)
#include "coop_rogue_kit.h"     // ... and the adult kit's wear (CoopRogue::WearOf)
#include "coop_chests.h"
#include "coop_flags.h"
#ifdef COOP_HOOKSHOT
#include "coop_flag_native.h"
#include "coop_dpad_game.h"  // the D-pad's own slots
#include "coop_map_page.h"  // patch 0018's menu state: PLAYER_STATUS in_menu/paused (Read)
#include "coop_pause_world.h"  // row 299: the world runs under the menu (CoopPauseWorld::WorldRuns)
#include "coop_pause_files.h"   // CoopFiles::BugReports: the bug-reports folder (StuckLoadFrame's record)
#include "coop_problem_ask.h"   // the stuck load's record, asked about on the next title
#include "coop_stuck_load.h"    // black-01112: a load that never ends
#endif
#include "coop_save.h"
#include "coop_game_build.h"
#include "coop_game_scan.h"
#include "coop_pickups.h"
#include "coop_heart_restore.h"
#include "coop_fairy.h"
#include "coop_difficulty.h"
#include "coop_ngplus.h"
#include "coop_drops.h"
#include "coop_every.h"
#include "coop_frame_top.h"
#include "coop_event_owner.h"  // G1: whose the running event is
#include "coop_event_result.h"  // row 98(2): another player's gimmick event gives our room its result, no replay
#include "coop_switch_share.h"  // issue 194: a timed switch's later press re-pulses our asker's result
#include "coop_dungeon.h"
#include "coop_quest.h"
#include "coop_carpenters.h"
#include "coop_story.h"
#include "coop_quests.h"
#include "coop_saved_fights.h"
#include "coop_eye_switch.h"
#include "coop_event_keep.h"
#include "coop_left_hold.h"
#include "coop_live_events.h"
#include "coop_local_game.h"
#include "coop_local_net.h"
#include "coop_scene_hold.h"
#include "coop_shared_scenes.h"
#include "coop_solo_view.h"
#include "coop_session_end.h"
#include "coop_boss_native.h"
#include "coop_objects.h"
#include "coop_status.h"  // design-enemy-status-looks P2
#include "coop_rogue_aura_game.h"  // design-trial-upgrade-aura-0144 P2: our upgrade looks, PLAYER_EQUIP 20
#include "coop_link_sound.h"
#include "coop_char_colours.h"
#include "coop_charsel_tidy.h"
#include "coop_charsel_swap_watch.h"
#include "coop_look_share.h"
#include "coop/host/save_transfer.hpp"
#include "coop_ocarina_sound.h"
#include "coop_pose.h"
#include "coop_puppet.h"
#include "coop_boss_bones.h"  // design-boss-copies-0152 P5
#include "coop_puppet_own.h"
#include "coop_ride.h"
#include "coop_ride_start.h"
#include "coop_enemy_base.h"  // design-enhanced-enemies-shared 5
#include "coop_enemy_set.h"   // design-enhanced-enemies-squadala-side-0153
#include "coop_enemy_forms.h"
#include "coop_enemy_forms_game.h"
#include "coop_rogue_effects_game.h"
#include "coop_rogue_fx_game.h"
#include "coop_rogue_spawn.h"  // Trial of Courage P0: /rogue make, /rogue clear
#include "coop_kill_gate.h"  // design-form-unlock-counts 2a: our scene for the hall rule
#include "coop_enemy_forms_unlock.h"
#include "coop_form_unlock_notice.h"
#include "coop_form_copies.h"
#include "coop_form_copies_game.h"
#include "coop_mirror_bodies_game.h"
#include "coop_form_anchor.h"  // fix-form-target-player-0142: SentPlace
#include "coop_navi_pos.h"     // fix-form-target-player-0142: our form's root (OwnForm)
#include "coop_voice.h"
#include "coop_settings.h"
#include "coop_spawn.h"
#include "coop_item_once.h"
#include "coop_scrub_sale.h"
#include "coop_bean_spots.h"
#include "coop_shop_sale.h"
#include "coop_silver_count.h"
#include "coop_scrub_talk.h"
#include "coop_sites.h"
#include "coop_svc.h"
#include "coop_map_refresh.h"
#include "coop_life_gauge.h"
#include "coop_time.h"
#include "coop_time_sync.h"  // pause-run-v2 phase 3: CoopTime::ClockMayStand
#include "coop_pickup_share.h"  // design-shared-pickups-0143: the item pickup rule and its frame step
#include "coop_pause_world_mode.h"  // pause-run-v2 phase 3: the host's "World runs" in force (InForce)
#include "coop_testinput.h"
#include "coop_background_scan.h"
#include "coop_boundary.h"
#include "coop_world.h"
#include "coop_char_ages.h"
#include "coop_char_slots.h"
#include "coop_puppet_config.h"

#ifdef COOP_HOOKSHOT
namespace CoopPauseTab {
bool CustomizeScreenOpen();   // coop_pause_tab.h: Character Select's Customize screen shows (from its layout; row 519)
}
namespace CoopHostMenu {   // coop_host_menu.h (its header pulls in the host's): free memory, as 'memory: low' reads it
std::optional<std::uint64_t> CommitFreeMb();
}
#endif

namespace CoopHook {
bool StartMapRefresh();  // rows 63/76: the game's HUD refresh after co-op writes a dungeon item (below)
namespace {

// Rows 239/240/241 (PickGuardFrame, below): a pick put back since the session's chat last said it.
std::atomic<bool> g_pick_said{false};
// black-01112 (coop_stuck_load.h): a scene load ran CoopStuckLoad::kStuckMs; a session's Frame says so in the chat once.
std::atomic<bool> g_stuck_said{false};
// fix-load-window-opening-0141: StuckLoadFrame's Watch::Opening() (a new file's opening is playing), for the flags'
// load window line (CoopStuckLoad::WindowLog).
std::atomic<bool> g_new_file_opening{false};

// SetHeld: the play-test bridge holds the game; the network thread passes it to the session each round.
std::atomic<bool> g_game_held{false};
// SetTyping (row 341): the chat box has text; each game frame passes it to the session's sampler.
std::atomic<bool> g_typing{false};

// The game and build the addresses in coop/host are for.
constexpr u64 kOcarinaProgramId = 0x0400486024DEC000ULL;
// The builds it knows: coop_game_build.h (docs/game-builds.md).
constexpr std::string_view kGameBuildId = CoopGameBuild::kPrimary.id;
constexpr std::string_view kGameVersion = CoopGameBuild::kPrimary.version;
// The client this game runs the module in, for HELLO's build_id (docs/crossplay.md): the server writes it beside the
// player's name in its log, so a problem between two clients can be told apart. Nothing is decided by it. The Fritchii
// emulator (stage 1): "coop fritchii-v5 <version>"; the Hookshot/Longshot module (COOP_HOOKSHOT, whose
// version for the log is "hookshot <version>"): "coop hookshot <version>". <version> = coop::version_text() (coop/version.hpp:
// read at run time from one generated file, so a release kit's tag is re-stamped there with no compile).
#ifdef COOP_HOOKSHOT
constexpr std::string_view kVersionName = "hookshot ";
constexpr std::string_view kBuildIdName = "coop hookshot ";
#else
constexpr std::string_view kVersionName = "";
constexpr std::string_view kBuildIdName = "coop fritchii-v5 ";
#endif
std::string OwnBuildId() {
    return std::string(kBuildIdName) + coop::version_text();
}

// A frame older than this means the game is not running (stopped, paused).
constexpr auto kFrameStale = std::chrono::seconds(1);
// With LICHII_COOP_DEBUG_CAMERA, how often the local player's projection is logged.
constexpr std::uint64_t kDebugLogUs = 2 * CoopEvery::kSecondUs;

// The overlay's defaults are for centimetres; Ocarina's world unit is about a
// metre (the first run: a child Link walks about 2.5 units a second and the
// camera follows him about 4 units behind). So markers are 24 px across at
// 10 units, and nothing nearer than half a unit is drawn. Name tags are
// solid up to 10 units away, fade out by 40 and are not drawn beyond; the
// edge arrow for an off-screen player stays (docs/lichii.md, Name tags).
coop::overlay::Settings MarkerSettings() {
    coop::overlay::Settings s;
    s.reference_distance = 10.0f;
    s.near_distance = 0.5f;
    s.tag_gap = 4.0f;
    s.fade_start = 10.0f;
    s.fade_end = 40.0f;
    return s;
}

// The top of Link's head above his feet, in world units, by age: the name
// tag floats just over it (measured on screen, docs/lichii.md, Name tags).
constexpr float kHeadChild = 1.35f;
constexpr float kHeadAdult = 1.9f;

float HeadHeight(std::optional<coop::protocol::Age> age) {
    return age == coop::protocol::Age::adult ? kHeadAdult : kHeadChild;
}

// Row 294 (CoopQuests::CheckEpona): Epona in this save's OwnedHorseList, registered when she is not there
// as the game's own EventCopyAndRegisterOwnedHorse leaves a won save: ActorName[first empty] =
// Animal_Epona_Adult, through the game's String64Array queue (GameFlags::set_string64_array), so the applier
// writes the live element and the saved copy. True once she is there or queued (or the list is full of other
// horses: nothing to give her, the end is not held for it).
bool EnsureEpona(coop::host::WritableGameMemory& memory, const char* why) {
    coop::host::GameFlags flags(memory);
    const auto check = CoopQuests::CheckEpona(
        [&](std::uint32_t i) { return flags.get_string64_array(CoopQuests::kOwnedHorseActorName, i); });
    static std::atomic<bool> said_full{false}, said_failed{false};
    switch (check.state) {
    case CoopQuests::EponaHorse::owned:
        return true;
    case CoopQuests::EponaHorse::unread:
        return false;
    case CoopQuests::EponaHorse::full:
        if (!said_full.exchange(true)) {
            LOG_WARNING(Core, "coop: story: Epona is not in OwnedHorseList and its {} places are taken: not "
                              "registered (row 294)", CoopQuests::kOwnedHorses);
        }
        return true;
    case CoopQuests::EponaHorse::missing:
        break;
    }
    if (!coop::host::GameFlags::set_string64_array(memory, CoopQuests::kOwnedHorseActorName, check.free,
                                                    CoopQuests::kEponaActor)) {
        if (!said_failed.exchange(true)) {
            LOG_WARNING(Core, "coop: story: Epona could not be registered yet (OwnedHorseList.ActorName[{}], "
                              "the game's queue): tried again (row 294)", check.free);
        }
        return false;
    }
    LOG_INFO(Core, "coop: story: Epona registered as this game's own horse (OwnedHorseList.ActorName[{}] = {}): "
                   "{} (row 294)", check.free, CoopQuests::kEponaActor, why);
    // This area's horse manager was built before her: it is asked as an area load asks (coop_horse_call.h), so
    // Epona's Song finds her here and not only after the next area load.
    CoopHorseCall::TheAsker().Want();
    return true;
}

// An environment variable that is set and not "0".
bool EnvFlag(const char* name) {
#ifdef _MSC_VER
    char* value = nullptr;
    std::size_t size = 0;
    if (_dupenv_s(&value, &size, name) != 0 || value == nullptr) {
        return false;
    }
    const bool on = value[0] != '\0' && std::string_view(value) != "0";
    std::free(value);
    return on;
#else
    const char* value = std::getenv(name);
    return value != nullptr && value[0] != '\0' && std::string_view(value) != "0";
#endif
}

// An environment variable's text, or "" when it is not set.
std::string EnvString(const char* name) {
#ifdef _MSC_VER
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

const char* WhyText(coop::overlay::Why why) {
    using coop::overlay::Why;
    switch (why) {
    case Why::invalid:
        return "invalid";
    case Why::faded:
        return "faded";
    case Why::other_scene:
        return "other scene";
    case Why::behind:
        return "behind the camera";
    case Why::too_near:
        return "too near";
    case Why::too_far:
        return "too far";
    case Why::off_screen:
        return "off screen";
    }
    return "?";
}

using Clock = std::chrono::steady_clock;

// The calc thread's clock (coop_svc.cpp), so pose times line up.
std::uint64_t SteadyMs() {
    return static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now().time_since_epoch())
            .count());
}

std::string Hex(const std::array<u8, 0x20>& id, std::size_t bytes) {
    std::string out;
    char buf[3];
    for (std::size_t i = 0; i < bytes; ++i) {
        std::snprintf(buf, sizeof(buf), "%02x", id[i]);
        out += buf;
    }
    return out;
}

// What OnFrame found, for the window.
// minimap-b (defined below, near LocalFrameOff).
void WatchMapDrops(EmulatorMemory& memory, bool in_play, const std::optional<std::string>& scene,
                   const std::optional<std::array<float, 3>>& link);

struct FrameView {
    Clock::time_point at{};
    std::uint64_t present = 0;       // CoopFresh::Presents() when it was made
    bool game = false;               // Ocarina of the right build
    std::string game_note;           // why not, when not
    std::optional<coop::protocol::Vec3> position;
    std::optional<std::string> scene;
    std::optional<coop::protocol::Age> age;
    std::vector<coop::overlay::Shown> others;
    std::vector<std::uint8_t> hidden;  // others with no marker (scene.hpp: hide)
    std::vector<std::uint8_t> unheard; // others whose voice is not heard (scene.hpp: voice_heard; no event counts)
    std::optional<Markers> markers;  // none: no camera
    std::string camera_note;         // for the panel, when the game runs
    bool event = false;              // our own event hides the others (and the game its HUD)
    bool link = false;               // our Link's actor exists (PlayerReading::link_actor; MapView::link)
};

// The overlay's Camera from the game's: its matrix is row-major world to clip, the overlay's column-major view and
// projection, so the view is identity; clip y turned to point up the picture (camera.y_down != flip_y). Project and
// PlaceNow (the mods' labels) both fill it here.
void FillCamera(const CoopCamera::Frame& camera, bool flip_y, coop::overlay::Camera& c) {
    c.view = coop::overlay::identity();
    const bool flip = camera.y_down != flip_y;
    for (int row = 0; row < 4; ++row) {
        for (int col = 0; col < 4; ++col) {
            const float v = camera.clip_from_world[row * 4 + col];
            c.projection[col * 4 + row] = (row == 1 && flip) ? -v : v;
        }
    }
    c.viewport_width = camera.width;
    c.viewport_height = camera.height;
}

// For readers on the game's own thread (markers, map view, the player list's own scene): a frame is stale only when it
// is kFrameStale old AND presents went on without a new one (coop_fresh.h): a game stepped or running a frame a second
// keeps its last frame. (The panel's "running" line, read by a window of its own, stays by the wall clock alone.)
bool FrameStale(const FrameView& f) {
    const auto age = std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - f.at).count();
    return CoopFresh::Stale(static_cast<std::uint64_t>(age < 0 ? 0 : age),
                            static_cast<std::uint64_t>(std::chrono::milliseconds(kFrameStale).count()), f.present,
                            CoopFresh::Presents());
}

// What the network thread knows, for the window.
struct RoomView {
    coop::net::State state = coop::net::State::idle;
    std::uint8_t self = 0;
    std::optional<std::uint64_t> round_trip_us;
    std::vector<coop::net::Player> players;
    std::string note;  // the last refusal or error
    bool encrypted = false;  // docs/protocol.md "Encrypted traffic"
};

// P1a's magic rows of a Trial of Courage run (coop_rogue_effects_game.h): PlayerStatus.MPMax, read only while armed.
std::optional<std::int32_t> RogueMagicMost(EmulatorMemory& memory) {
    if (!CoopRogueEffectsGame::Active()) {
        return std::nullopt;
    }
    const auto most = coop::host::GameFlagStore(memory).read(coop::protocol::FlagKey{CoopLifeGauge::kMPMax, 0});
    if (!most || most->kind != coop::protocol::FlagKind::int32) {
        return std::nullopt;
    }
    return static_cast<std::int32_t>(most->value);
}

// Issue 84: a one-way story flag back on the wrong side in a game whose own
// quest proves the right value (Mido blocks again past him; the Deku Tree's
// mouth shut with the quest Complete): a shared value from a save behind the
// group put it there. Set back through the game's Bool setter
// (CoopStory::Mends says which and when). Held 3 s first, so a host save load
// whose quest and scene flags land a few frames after the flag is not fought.
// In a session (Coop::CatchUpQuest) and with none (LocalFrameOff), so a save
// stuck that way is mended when it is played alone too. `clocks`: the
// caller's own hold clocks.
//
// Row 129 (GitHub #173): then what a shared story event sets in the game that
// plays it, in a game where its played flag came from another game and its
// flow never ran (CoopStory::Effects: the owl's HyruleField_ArriveEntrance,
// without which the game's clock never starts). Only while no event runs here
// (`idle`: known to run none), so an event this game plays itself sets its own
// flags first, and after the same 3 s hold. Our own quest past such an event
// counts as its played flag (CoopStory::PastEvents: the owl, issue 600).
struct MendClocks {
    std::array<std::uint64_t, CoopStory::kMends> mends{};
    // Row 140 (flag-oneway-c): each mend at most once per load, like the effects: one the game sets back after we
    // mended it is left alone (said once), not fought every kHoldUs.
    std::array<bool, CoopStory::kMends> mended{};
    std::array<bool, CoopStory::kMends> set_back_said{};
    std::array<std::uint64_t, CoopStory::kStepFloors> floors{};  // row 145
    std::uint64_t zelda = 0;     // CoopStory::ZeldaMetMend's hold
    bool zelda_mended = false;  // once per load
    std::uint64_t navi = 0;     // CoopStory::NaviGuideMend's hold
    bool navi_mended = false;   // once per load
    std::uint64_t ruto = 0;     // CoopStory::RutoMetMend's hold
    bool ruto_mended = false;   // once per load
    std::uint64_t meg = 0;      // CoopStory::MegStartMend's hold
    bool meg_mended = false;    // once per load
    std::uint64_t effects = 0;
    CoopStory::EffectsGiven given;  // once per flag per load (review of owl-time)
    std::array<std::uint64_t, CoopStory::kGiftsMax> gifts{};  // rows 195/204: hold clocks
    std::array<bool, CoopStory::kGiftsMax> gift_given{};      // once per load
    void NewLoad() {  // the title or a load: nothing to read yet
        gifts = {};
        gift_given = {};
        mends = {};
        mended = {};
        set_back_said = {};
        floors = {};
        zelda = 0;
        zelda_mended = false;
        navi = 0;
        navi_mended = false;
        ruto = 0;
        ruto_mended = false;
        meg = 0;
        meg_mended = false;
        effects = 0;
        given.NewLoad();
    }
};
// Row 140: a flag key for the log: a named flag's hash (and element, and name when known), or a 64-bit key.
std::string FlagKeyText(const coop::host::FlagKey& key, const coop::host::ItemFlag* item) {
    if (key.kind != coop::protocol::FlagKeyKind::named) return fmt::format("key64 {:#018x}", key.key);
    std::string text = fmt::format("{:#010x}", key.hash);
    if (key.index != 0) text += fmt::format("[{}]", key.index);
    if (item != nullptr) text += fmt::format(" {}", item->name);
    return text;
}

// Rows 195/204 (CoopStory::Gifts): a one-time gift whose scene is played here (the flag shared in, or set by a start
// that never reached the gift) while the item is not in the pouch: Saria's bridge scene gone with no Fairy Ocarina.
// Given as the gift's own get writes it: the count and IsGet, the ocarina's Bools and PlayerStatus.EquipOcarina (the
// full set a playable ocarina holds, docs/items.md), each through the game's own setter; in a session the item mend
// then asks the game to equip it (rows 93/103), alone it is in Link's hands from the next load. Only outside events
// (`idle`), so the scene this game plays itself gives its own first, after the same hold, once per load.
void MendGifts(EmulatorMemory& memory, coop::host::GameFlags& flags, MendClocks& clocks, bool idle,
               std::uint64_t now_us, std::uint64_t hold_us) {
    namespace oc = coop::host::ocarina;
    const auto gifts = CoopStory::Gifts();
    for (std::size_t i = 0; i < gifts.size() && i < CoopStory::kGiftsMax; ++i) {
        const auto& gift = gifts[i];
        auto& since = clocks.gifts[i];
        const bool due = gift.mend && !CoopStory::GiftShuffled(i) && idle && !clocks.gift_given[i] &&
                         CoopStory::GiftDue(gift, [&](std::uint32_t h) { return flags.get_bool(h); },
                                            [&](std::uint32_t h) { return flags.get_int(h); });
        if (!due) {
            since = 0;
            continue;
        }
        if (since == 0) {
            since = now_us;
            continue;
        }
        if (now_us - since < hold_us || !coop::host::GameFlags::set_int(memory, gift.count, 1)) continue;
        since = 0;
        clocks.gift_given[i] = true;
        if (gift.count == oc::kFairy) {
            for (const std::uint32_t hash : coop::host::ocarina_bools_mend(
                     1, 0, [&](std::uint32_t h) { return flags.get_bool(h); })) {
                coop::host::GameFlags::set_bool(memory, hash, true);
            }
            const auto current = flags.get_string64(oc::kEquip);
            if (current) {
                if (const auto want = coop::host::ocarina_equip_mend(1, 0, *current)) {
                    coop::host::GameFlags::set_string64(memory, oc::kEquip, *want);
                }
            }
        }
        LOG_INFO(Core, "coop: story: {} was played here but {} was not in the pouch: given (rows 195/204)",
                 gift.where, gift.item);
    }
}

// Rows 1949, A256 (coop_saved_fights.h): one for the game, for the frames with and without a session.
CoopBossBeaten::SavedFights& TheSavedFights() {
    static CoopBossBeaten::SavedFights mend;
    return mend;
}

void NoteSavedFightsLoad() {
    if (const auto retry = CoopSave::TakeMendSaveLoad()) TheSavedFights().Loaded(*retry);
}

// The step the game's ChallengeMgr has a quest at, by the quest's name hash.
CoopBossBeaten::SavedFights::Live LiveQuestSteps(EmulatorMemory& memory, u64 base) {
    return [&memory, base](std::uint32_t challenge) {
        return CoopQuest::LiveStep(
            [&memory](std::uint64_t a, void* out, std::size_t n) {
                return memory.read(a, {static_cast<std::uint8_t*>(out), n});
            },
            base, challenge);
    };
}

CoopBossBeaten::GameIo SavedFightIo(EmulatorMemory& memory) {
    CoopBossBeaten::GameIo io;
    io.read_bool = [&memory](std::uint32_t h) -> std::optional<std::uint32_t> {
        const auto b = coop::host::GameFlags(memory).get_bool(h);
        return b ? std::optional<std::uint32_t>(*b ? 1u : 0u) : std::nullopt;
    };
    io.read_enum = [&memory](std::uint32_t h) { return coop::host::GameFlags(memory).get_enum(h); };
    io.write_bool = [&memory](std::uint32_t h, bool v) { return coop::host::GameFlags::set_bool(memory, h, v); };
    io.write_enum = [&memory](std::uint32_t h, std::uint32_t v) {
        return coop::host::GameFlags::set_enum(memory, h, v);
    };
    return io;
}

// fix-ganondorf-navi-line-0152: each list outside events, our Link in play: Ganondorf's fight carried out of his castle.
void AddOutsideCastle(EmulatorMemory& memory, u64 base, const std::optional<std::string>& scene,
                      std::vector<CoopQuest::StepWant>& wants) {
    auto& mend = TheSavedFights();
    if (auto w = mend.OutsideCastle(SavedFightIo(memory), scene.value_or(""), LiveQuestSteps(memory, base))) {
        wants.push_back(std::move(*w));
    }
    for (const auto& line : mend.TakeNotes()) LOG_INFO(Core, "coop: story: {}", line);
}

// `kept`: a fight the manager kept over the load is moved out too (fix-boss-retry-cannot-exit-0152; in a session).
std::vector<CoopQuest::StepWant> SavedFightWants(EmulatorMemory& memory, u64 base, bool kept) {
    const CoopBossBeaten::GameIo io = SavedFightIo(memory);
    auto& mend = TheSavedFights();
    if (!mend.Asking() && !mend.Unread()) return {};
    const auto live = LiveQuestSteps(memory, base);
    const bool unread = mend.Unread();
    auto wants = mend.List(io, live, kept);
    for (const auto& line : mend.TakeNotes()) LOG_INFO(Core, "coop: story: {}", line);
    if (mend.Unread()) return wants;
    // While a step is moved out the game's no-escape request waits (a slow load used none of the time); it passes
    // again once the manager is out (the list is asked on the next frame: one more pass, a second later, sees it).
    if (unread && !wants.empty()) CoopBossBeaten::ArmLoadCheck(CoopEvery::NowUs());
    if (!mend.Still(live)) CoopBossBeaten::EndLoadCheck();
    return wants;
}

// An event after the read (a boss's intro) ends the asks; not the load's boot event with the manager not yet out.
void SavedFightEvent(EmulatorMemory& memory, u64 base) {
    auto& mend = TheSavedFights();
    if (!mend.Asking() ||
        !CoopBossBeaten::EventEndsCheck(mend.Still(LiveQuestSteps(memory, base)), CoopEvery::NowUs())) {
        return;
    }
    mend.Event();
    CoopBossBeaten::EndLoadCheck();
}

// With no session, or one that shares no flags: the load is used up here, so a later Host or Join reads nothing as the save's. The manager is asked
// by a caller of its own (the session's is made with it), added with the first ask. `event`: nothing when not read.
void MendSavedFightsAlone(EmulatorMemory& memory, u64 base, bool in_play, std::optional<bool> event,
                          const std::optional<std::string>& scene) {
    static CoopEvery::Every every{CoopEvery::kSecondUs};
    static CoopQuest::Challenges challenges;
    static std::atomic<u64> main_base{0};
    if (!CoopStory::On()) return;
    NoteSavedFightsLoad();
    if (!in_play || !event) return;
    if (*event) {
        SavedFightEvent(memory, base);
        return;
    }
    if (!every.Due(CoopEvery::NowUs())) return;
    main_base.store(base, std::memory_order_release);
    auto wants = SavedFightWants(memory, base, false);
    AddOutsideCastle(memory, base, scene, wants);
    for (const auto& line : challenges.TakeNotes()) LOG_INFO(Core, "coop: story: {}", line);
    if (wants.empty()) return;
    static const bool added = [] {
        CoopSvc::AddCaller(CoopCallerOrders::kSavedFights, [](CoopPuppet::Guest& guest, bool after_call,
                                                              std::uint64_t result, std::uint64_t) {
            return challenges.Step(guest, after_call, result, main_base.load(std::memory_order_acquire));
        });
        return true;
    }();
    (void)added;
    challenges.Want(std::move(wants));
}

// `scene`: our Link's; `meg_waits`: another player's start of Meg's scene waits here (CoopStory::MegStartMend).
void MendStory(EmulatorMemory& memory, MendClocks& clocks, bool idle, std::string_view scene, bool meg_waits,
               bool in_session) {
    static constexpr std::uint64_t kHoldUs = 3'000'000;
    if (!CoopStory::On()) return;
    auto& since_us = clocks.mends;
    namespace quest = CoopStory::quest;
    coop::host::GameFlags flags(memory);
    const auto step = flags.get_enum(quest::kMeetDekuTree);
    const auto met = flags.get_bool(quest::kMetDekuTree);
    const std::uint64_t now_us = CoopEvery::NowUs();
    for (std::size_t i = 0; i < CoopStory::kMends; ++i) {
        const auto& mend = CoopStory::Mends()[i];
        auto& since = since_us[i];
        if (!mend.due(step, flags.get_bool(mend.flag), met)) {
            since = 0;
        } else if (clocks.mended[i]) {
            if (!std::exchange(clocks.set_back_said[i], true)) {
                LOG_INFO(Core, "coop: story: {}: set back after we mended it: left alone until the next load (row 140)",
                         mend.what);
            }
        } else if (since == 0) {
            since = now_us;
        } else if (now_us - since >= kHoldUs && coop::host::GameFlags::set_bool(memory, mend.flag, mend.value)) {
            since = 0;
            clocks.mended[i] = true;
            LOG_INFO(Core, "coop: story: {} (Meet_DekuTree {:#x}): set to {} (issue 84)", mend.what,
                     step.value_or(0), mend.value ? 1 : 0);
        }
    }
    // Row 145: a quest step the game's own flows set back below what a played scene proves (King Zora back in
    // front of the fountain after the diving game or Ruto's Letter got or read). Only outside events, so the
    // event that moves the quest on sets its own step first; the game's Enum setter, after the same hold.
    // One quest's rows are listed highest first: only the first one due raises (the Enum write may land a frame
    // later, so a lower row must not write over it).
    std::array<std::uint32_t, CoopStory::kStepFloors> raising{};
    std::size_t raising_n = 0;
    for (std::size_t i = 0; i < CoopStory::kStepFloors; ++i) {
        const auto& floor = CoopStory::StepFloors()[i];
        auto& since = clocks.floors[i];
        const auto at = flags.get_enum(floor.quest);
        auto raise = idle ? CoopStory::StepFloorDue(floor, at, flags.get_bool(floor.proof)) : std::nullopt;
        if (raise) {
            const auto taken = raising.begin() + static_cast<std::ptrdiff_t>(raising_n);
            if (std::find(raising.begin(), taken, floor.quest) != taken) {
                raise.reset();
            } else {
                raising[raising_n++] = floor.quest;
            }
        }
        if (!raise) {
            since = 0;
        } else if (since == 0) {
            since = now_us;
        } else if (now_us - since >= kHoldUs && coop::host::GameFlags::set_enum(memory, floor.quest, *raise)) {
            since = 0;
            LOG_INFO(Core, "coop: story: quest {:#010x} {:#010x} -> {:#010x}: {} (row 145)", floor.quest,
                     at.value_or(0), *raise, floor.what);
        }
    }
    // Only outside events: the event's own flag is set at its end, a while after its last scene's.
    if (!idle || clocks.zelda_mended ||
        !CoopStory::ZeldaMetMend(flags.get_bool(CoopStory::zelda::kLastScene), flags.get_bool(CoopStory::zelda::kMet))) {
        clocks.zelda = 0;
    } else if (clocks.zelda == 0) {
        clocks.zelda = now_us;
    } else if (now_us - clocks.zelda >= kHoldUs &&
               coop::host::GameFlags::set_bool(memory, CoopStory::zelda::kMet, true)) {
        clocks.zelda = 0;
        clocks.zelda_mended = true;
        LOG_INFO(Core, "coop: story: the meeting with Zelda was played by the group but not marked here: set to 1 "
                       "(the beds' dream world)");
    }
    // Only outside events too: the arrival's own flow shows the guide a moment after the scene's flag is set.
    if (!idle || clocks.navi_mended ||
        !CoopStory::NaviGuideMend(in_session, flags.get_bool(CoopStory::navi::kArrival),
                                  flags.get_bool(CoopStory::navi::kGuide))) {
        clocks.navi = 0;
    } else if (clocks.navi == 0) {
        clocks.navi = now_us;
    } else if (now_us - clocks.navi >= kHoldUs &&
               coop::host::GameFlags::set_bool(memory, CoopStory::navi::kGuide, true)) {
        clocks.navi = 0;
        clocks.navi_mended = true;
        LOG_INFO(Core, "coop: story: the arrival in the Deku Tree was played by the group but Navi's guide not shown "
                       "here: set to 1 (the D-pad on the HUD)");
    }
    // Only outside events too: the meeting opens the hole a while before its own flag is set at its end.
    if (!idle || clocks.ruto_mended ||
        !CoopStory::RutoMetMend(flags.get_bool(CoopStory::ruto::kHoleOpen), flags.get_enum(CoopStory::ruto::kQuest),
                                flags.get_bool(CoopStory::ruto::kMet))) {
        clocks.ruto = 0;
    } else if (clocks.ruto == 0) {
        clocks.ruto = now_us;
    } else if (now_us - clocks.ruto >= kHoldUs &&
               coop::host::GameFlags::set_bool(memory, CoopStory::ruto::kMet, true)) {
        clocks.ruto = 0;
        clocks.ruto_mended = true;
        LOG_INFO(Core, "coop: story: the meeting with Ruto was played by the group but not marked here: set to 1 "
                       "(it does not start again)");
    }
    static const std::uint32_t meg_played = coop::host::flag_hash(CoopStory::meg::kPlayedName);
    // (her dungeon first: nothing of hers is read anywhere else)
    if (!idle || clocks.meg_mended || scene != CoopStory::meg::kScene ||
        !CoopStory::MegStartMend(scene, flags.get_bool(CoopStory::meg::kStarted),
                                 flags.get_bool(CoopStory::meg::kBeaten), flags.get_bool(meg_played), meg_waits)) {
        clocks.meg = 0;
    } else if (clocks.meg == 0) {
        clocks.meg = now_us;
    } else if (now_us - clocks.meg >= CoopStory::meg::kHoldUs &&
               coop::host::GameFlags::set_bool(memory, meg_played, true)) {
        clocks.meg = 0;
        clocks.meg_mended = true;
        LOG_INFO(Core, "coop: story: Meg's fight was started but her scene is not marked played here (a retry): set "
                       "to 1 (she starts when Link walks up)");
    }
    MendGifts(memory, flags, clocks, idle, now_us, kHoldUs);
    std::array<const CoopStory::Effect*, CoopStory::kEffectsMax> due{};
    const auto read_enum = [&](std::uint32_t h) { return flags.get_enum(h); };
    const std::size_t n =
        idle ? CoopStory::EffectsDue([&](std::uint32_t h) { return flags.get_bool(h); }, read_enum, due) : 0;
    if (n == 0) {
        clocks.effects = 0;
    } else if (clocks.effects == 0) {
        clocks.effects = now_us;
    } else if (now_us - clocks.effects >= kHoldUs) {
        clocks.effects = 0;
        for (std::size_t i = 0; i < n; ++i) {
            switch (clocks.given.Take(*due[i])) {
            case CoopStory::EffectsGiven::Verdict::give:
                if (coop::host::GameFlags::set_bool(memory, due[i]->flag, due[i]->value)) {
                    clocks.given.Given(*due[i]);  // only once written: a failed write is tried again
                    if (flags.get_bool(due[i]->played) == true) {
                        LOG_INFO(Core, "coop: story: {} set to {}: {} was played here by another game (row 129)",
                                 due[i]->name, due[i]->value ? 1 : 0, due[i]->setting);
                    } else {
                        LOG_INFO(Core, "coop: story: {} set to {}: our quest is past {}, which is not marked played "
                                       "here (issue 600)",
                                 due[i]->name, due[i]->value ? 1 : 0, due[i]->setting);
                    }
                }
                break;
            case CoopStory::EffectsGiven::Verdict::set_back:
                LOG_INFO(Core, "coop: story: {} was set back after we gave it ({}): left alone until the next load",
                         due[i]->name, due[i]->setting);
                break;
            case CoopStory::EffectsGiven::Verdict::quiet:
                break;
            }
        }
    }
}

// G1 (coop/host/event_owner.hpp): whose the running event is, logged on each change (with what
// decided it). Once a frame, from the session's frame or the frame without one (only one runs).
coop::host::EventWhose ClassifyEvent(bool running, bool link_bound, const std::optional<std::string_view>& anim,
                                     bool* free_play = nullptr) {
    static std::uint64_t cursor = 0;
    static int said = -1;
    static int said_by = -1;
    for (const auto& r : CoopLiveEvents::TheGameRequests().Since(cursor)) {
        if (r.taken) CoopEventOwner::GameAsked(r.name);
    }
    coop::host::EventOwnerTracker::By by{};
    const auto whose = CoopEventOwner::Classify(running, link_bound, anim, &by, free_play);
    const int now = running ? static_cast<int>(whose) : -1;
    if (now != said || (now >= 0 && static_cast<int>(by) != said_by)) {
        if (now >= 0) {
            LOG_INFO(Core, "coop: event: the running event is {} ({}){}", coop::host::whose_name(whose),
                     coop::host::by_name(by),
                     whose == coop::host::EventWhose::ours
                         ? ": our Link is in it, the others are hidden, holds apply"
                         : ": our Link is not held by it, no hide, no hold, no claim; its actors here act for it");
        }
        said = now;
        said_by = static_cast<int>(by);
    }
    return whose;
}

void ApplyEventOwner(coop::host::PlayerReading& reading) {
    // Review of e3542a8a: a scene change drops a request still waiting for its run. The session's reading has the
    // scene already; the frame without a session (co-op idle) reads nothing more for it.
    if (reading.scene) CoopEventOwner::Scene(*reading.scene);
    reading.event_whose = ClassifyEvent(
        reading.event_running.value_or(false), reading.link_bound,
        coop::host::name_of(reading.animation), &reading.free_play);
    reading.event_passage = CoopEventOwner::Passage();
}

void SoloNotice(std::string line);   // (below: g_solo_chat)
// The others' problem reports (REPORT_OFFER) until TakeReportOffers: the network thread adds, the frame takes.
std::mutex g_report_offers_mutex;
std::vector<ReportOfferIn> g_report_offers;   // (g_report_offers_mutex)
std::atomic<bool> g_report_offers_new{false};
void KeepReportOffer(ReportOfferIn offer) {
    std::lock_guard lock(g_report_offers_mutex);
    if (g_report_offers.size() >= 8) g_report_offers.erase(g_report_offers.begin());
    g_report_offers.push_back(std::move(offer));
    g_report_offers_new.store(true, std::memory_order_release);
}

// See Coop::lent_keys_.
coop::host::LentKeys& TheLentKeys() {
    static coop::host::LentKeys keys;
    return keys;
}

#ifdef COOP_HOOKSHOT
// A menu in front (PLAYER_STATUS's in_menu; the reader does not know it): a menu screen, or the quick-switch item menu,
// which has no focused button, so menu_open never names it (CoopMapPage::QuickSwitchOpen). Nothing: not known.
struct FrontMenu {
    bool open = false, quick = false;   // quick: it is the quick-switch menu
};
std::optional<FrontMenu> FrontMenuNow() {
    const auto menu = CoopMapPage::MenuState();
    if (!menu) return std::nullopt;
    const bool quick = !menu->menu_open && CoopMapPage::QuickSwitchOpen(*menu).value_or(false);
    return FrontMenu{menu->menu_open || quick, quick};
}
#endif

// The same for a reading made with no session (a session's: Coop's Read).
void FillMenuAlone([[maybe_unused]] std::optional<coop::host::PlayerReading>& reading) {
#ifdef COOP_HOOKSHOT
    if (!reading) return;
    if (const auto front = FrontMenuNow()) reading->in_menu = front->open;
#endif
}

#ifdef COOP_HOOKSHOT
// The D-pad's own slots, in a session (Coop's frame) and alone (LocalFrameOff): free play only (no event, menu, item
// choice, ocarina notes or forms strip). `reading`: none while not in the game, or not needed (nothing changed).
void DpadFrame(EmulatorMemory* memory, const std::optional<coop::host::PlayerReading>& reading,
               std::optional<bool> adult) {
    const auto screens = CoopMapPage::MenuState();
    const bool ocarina = screens && screens->screens_known &&
                         CoopPauseWorld::OcarinaOpen(screens->screens.data(), screens->screen_count);
    CoopDpad::Frame(memory,
                    reading && !reading->event_running.value_or(false) && !reading->in_menu.value_or(false) &&
                        !ocarina && !CoopEnemyFormsGame::StripOpen(),
                    adult, SteadyMs());
}
#endif

// This PC's game had its Master Sword taken once (coop_ganon_sword.h): a save of then may hold an empty hand, whenever it
// is loaded, also without a session. Kept in coop-ganon-sword.txt beside coop.ini.
std::filesystem::path GanonSwordFile() {
    return Common::FS::GetEdenPath(Common::FS::EdenPath::ConfigDir) / "coop-ganon-sword.txt";
}
CoopBackgroundScan::WriteLater& GanonSwordWrites() {  // (never destroyed, as CharAgesWrites: Shutdown stops it)
    static auto* file = new CoopBackgroundScan::WriteLater(GanonSwordFile(), [](const char* what) {
        LOG_WARNING(Core, "coop: ganon: sword: coop-ganon-sword.txt not saved: {}", what);
    });
    return *file;
}
bool& GanonSwordTaken() {  // (the frame's thread)
    static bool taken = [] {
        std::error_code error;
        return std::filesystem::exists(GanonSwordFile(), error);
    }();
    return taken;
}
void NoteGanonSwordTaken() {
    if (!std::exchange(GanonSwordTaken(), true)) GanonSwordWrites().Write("The Master Sword was taken in Ganon's fight.\n");
}

class Coop {
public:
    // main's address in a game process (split screen with co-op off: LocalFrameOff below).
    static u64 MainOf(Core::System& system, Kernel::KProcess* process) { return FindMain(system, process); }
    // This session hosts (our own server) or joins (tooling-stuck-load-record-0143: the stuck load's record).
    bool Hosting() const { return settings_.hosting; }
    explicit Coop(Settings settings)
        : settings_(std::move(settings)), debug_camera_(EnvFlag("LICHII_COOP_DEBUG_CAMERA")),
          flip_y_(EnvFlag("LICHII_COOP_CAMERA_FLIP_Y")) {
        load_mend_.set_clock([] { return CoopEvery::NowUs(); });  // issue 106: 1/60 s, not presents
        if (debug_camera_ || flip_y_) {
            LOG_INFO(Core, "coop: camera debug {}, flip y {}", debug_camera_ ? "on" : "off",
                     flip_y_ ? "on" : "off");
        }
    }

    bool Begin() {
        coop::net::ClientConfig config;
        config.host = settings_.server;
        config.port = settings_.port;
        config.hello.build_id = coop::protocol::clamp_build_id(OwnBuildId());   // (a long version text: cut, never unsendable)
        config.hello.game_build_id = std::string(kGameBuildId);
        config.hello.game_version = std::string(kGameVersion);
        config.hello.nickname = settings_.name;
        config.player_key = settings_.player_key;
        config.old_player_key = settings_.game_key;   // fix-weak-stored-keys-0144 (unset: player_key)
        // design-perma-ban-0144: the player id for a host that sends HOST_ID, with this PC's id parts for that host
        // (read and hardened on the network thread at the first such join, never in Solo).
        config.player_secret = settings_.player_secret;
        config.pc_parts = [](const coop::protocol::IdPublicKey& host) { return coop::net::this_pc().parts_for(host); };
        config.join_password = settings_.password;
        config.steam_link_port = settings_.steam_link_port;   // (Steam guest links; 0: none)
        config.from_menu = settings_.from_menu;   // (a refusal's words)
        config.first_way = settings_.first_way;   // (Steam ways: the "ways" line's name of the way in)
        config.log = [](const std::string& line) { LOG_INFO(Core, "{}", line); };
        if (!settings_.hosting) config.link_loop = CoopLobby::LinkLoop();   // fix-reconnect-loop-breaker-0152
        // Seed gate (docs/seed-gate.md): HELLO names the randomizer seeds this game plays; the join waits until its
        // mods are hashed (the server lets in only the host's seed exactly).
        if (settings_.hosting) {
            config.seeds = [] { return CoopModShare::HelloSeeds().value_or(std::vector<coop::protocol::ModEntry>{}); };
        } else {
            config.seeds = [] { return CoopModShare::HelloSeeds(); };
        }
        // design-enhanced-enemies-squadala-side-0153: the enemy files this game plays with and their cloned shots (said
        // again only when the file changed since the module read it). Before the client starts: HELLO names them, and
        // the server lets in only the host's.
        if (CoopEnemySet::Load(EnvString(CoopEnemySet::kEnv))) {
            for (const std::string& line : CoopEnemySet::Lines()) LOG_INFO(Core, "coop: enemies: {}", line);
        }
        config.hello.enemies = CoopEnemySet::ForHello();
        // build-sync-net-lanes-0144 P1: the send cap (coop/net/lanes.hpp), KB/s; 0 none.
        config.send_cap_bytes_per_second = coop::net::send_cap_from_kbs(std::getenv("LICHII_COOP_NET_SEND_KBS"));
        LOG_INFO(Core, "coop: net send cap {} KB/s (LICHII_COOP_NET_SEND_KBS; 0: none)",
                 config.send_cap_bytes_per_second / 1000);
        // build-sync-net-lanes-0144 P2: the sync switches (coop/net/sync_switches.hpp, coop-options.ini).
        const auto sync = coop::net::SyncSwitches::from([](const char* name) { return std::getenv(name); });
        config.off_types = sync.off_types();
        LOG_INFO(Core, "coop: sync switches: {}", sync.line());
        CoopGoldMode::OnConnection();  // row 63: an earlier session's mode ends here; Shared until told
        client_ = std::make_unique<coop::net::Client>(std::move(config));
        if (!client_->start()) {
            LOG_ERROR(Core, "coop: ENet did not start; co-op is off");
            client_.reset();
            return false;
        }
        coop::host::SessionSettings session;
        session.game_frame_age_us = [] { return CoopFrameClock::PresentAgeUs(); };  // jitter-b
        // interactions-smooth P6: the show delay's floor (60 ms; LICHII_COOP_SHOW_DELAY_MS=100: the old delay).
        session.presence.show_delay_us = coop::presence::floor_from_ms(std::getenv("LICHII_COOP_SHOW_DELAY_MS"));
        CoopShowDelay::SetFloor(session.presence.show_delay_us);
        // design-sync-all-0152 S1: a player's body, held things, shots, moved things and enemies with one delay.
        const char* one = std::getenv("LICHII_COOP_ONE_DELAY");
        session.presence.one_delay = one == nullptr || std::string_view(one) != "0";
        CoopShowDelay::SetOne(session.presence.one_delay);
        LOG_INFO(Core, "coop: one show delay per player {} (LICHII_COOP_ONE_DELAY=0: each thing its own floor)",
                 session.presence.one_delay ? "on" : "off");
        // design-sync-all-0152 S6: their sounds, effects, breaks and doors with the move that made them.
        const char* timed = std::getenv("LICHII_COOP_EVENTS_TIMED");
        CoopShownQueue::SetOn(timed == nullptr || std::string_view(timed) != "0");
        LOG_INFO(Core, "coop: sounds, effects, breaks and doors at their own time {} (LICHII_COOP_EVENTS_TIMED=0: on "
                       "arrival)", CoopShownQueue::On() ? "on" : "off");
        LOG_INFO(Core, "coop: show delay floor {} ms (LICHII_COOP_SHOW_DELAY_MS=100: the old 100 ms)",
                 session.presence.show_delay_us / 1000);
        // The player's colour goes out in PLAYER_EQUIP (docs/puppet.md, "Colour").
        session.sampler.color = settings_.color;
        CoopPuppet::SetOwnColor(settings_.color);
        LOG_INFO(Core, "coop: colour {}", settings_.color ? CoopColors::Text(*settings_.color)
                                                          : std::string("none chosen (slot colour)"));
        std::string flag_error;
        session.shared = LoadShared(flag_error);
        if (flag_error.empty()) CoopDungeon::AddShared(session.shared);  // docs/dungeon.md
        if (flag_error.empty()) CoopStory::AddShared(session.shared);  // docs/flags.md, "Story and cutscenes"
        if (flag_error.empty()) CoopQuests::AddShared(session.shared);  // docs/flags.md, "Threads of Time"
        if (flag_error.empty()) CoopChests::AddShared(session.shared);  // docs/items.md, "Chests"
        // fix-rewards-items-off-0144: with items off, nothing that marks an item given once is shared.
        once_ = CoopItemOnce::For(EnvString("LICHII_COOP_ITEMS"), scrub_sale_on_, shop_sale_on_,
                                  CoopShopSale::SeedHasShops());
        if (flag_error.empty() && once_.scrub_sale) {  // docs/items.md, "One-time sales"
            const std::size_t added = CoopScrubSale::Merge(session.shared);
            LOG_INFO(Core, "coop: scrubs: sharing {} one-time sale flags (off with LICHII_COOP_SCRUB_SALE=0)", added);
        }
        // docs/items.md "One-time sales": a randomizer seed with shops sells each one-time shelf once for the group.
        shop_sale_ = once_.shop_sale;
        if (flag_error.empty() && once_.gifts) {  // one-time gifts (coop_shop_sale.h kOnceGifts): once for the group
            const std::size_t added = CoopShopSale::MergeGifts(session.shared);
            LOG_INFO(Core, "coop: gifts: sharing {} one-time gift flags (Great Fairies, cows, Medigoron, frogs)",
                     added);
        }
        // fix-rando-once-gifts-0152 (docs/items.md, "Every location of a randomizer seed"): only in a seed.
        seed_gifts_ = once_.gifts && CoopShopSale::PlaysSeed();
        if (flag_error.empty() && seed_gifts_) {
            CoopShopSale::MergeSeedGifts(session.shared);  // (two are story flags too: already in the list)
            const std::size_t ends = CoopQuests::MergeSeedQuests(session.shared, CoopQuests::On());
            const std::size_t marks = CoopShopSale::MergeSeedMarks(session.shared);
            LOG_INFO(Core, "coop: gifts: randomizer: sharing {} paid flags and {} quest ends (diving game, Treasure "
                           "Chest Game, 100 tokens, Lost Dog, Lake Hylia's sun, potion shop) and {} tracker marks",
                     CoopShopSale::kSeedGifts.size(), ends, marks);
        }
        if (flag_error.empty() && shop_sale_) {
            const std::size_t added = CoopShopSale::Merge(session.shared);
            LOG_INFO(Core, "coop: shops: the seed has shops: sharing {} shop sold counters by the highest value "
                           "(off with LICHII_COOP_SHOP_SALE=0)", added);
        }
        if (!flag_error.empty()) {
            LOG_ERROR(Core, "coop: {}; flags are not shared", flag_error);
        }
        // fix-items-off-pickups-0144: items off: chests, one-time pickups and Gold Skulltulas are each game's own too.
        CoopGoldMode::SetItemsOwn(!once_.items);
        if (!once_.items && session.shared) {
            std::vector<coop::host::FlagKey> own;
            for (const auto& k : CoopChests::Keys()) own.push_back(coop::host::FlagKey::key64_flag(k.key));
            for (const auto& o : CoopChests::OpenedFlags()) own.push_back(coop::host::FlagKey(o.flag, std::uint16_t{0}));
            for (const auto& k : CoopDungeon::Keys()) {
                if (CoopItemOnce::GivesItem(k.actor)) own.push_back(coop::host::FlagKey::key64_flag(k.key));
            }
            for (const auto& k : CoopDungeon::WorldKeys()) {
                if (CoopItemOnce::GivesItem(k.actor)) own.push_back(coop::host::FlagKey::key64_flag(k.key));
            }
            for (const std::uint64_t key : coop::host::gold_skulltula_keys()) {
                own.push_back(coop::host::FlagKey::key64_flag(key));
                own.push_back(coop::host::FlagKey::key64_flag(coop::host::gold_skulltula_twin(key)));
            }
            const std::size_t gone = CoopItemOnce::Unshare(session.shared, own);
            LOG_INFO(Core, "coop: flags: items off (LICHII_COOP_ITEMS=0): {} chest, one-time pickup and Gold Skulltula "
                           "keys kept in each game",
                     gone);
        }
        sharing_ = session.shared.has_value();
        // fix-chest-item-not-shared-0143: every way this session starts with items not shared is said in the chat,
        // not only in the log (a player saw a chest's sword stay in one game and could not tell why).
        if (!flag_error.empty()) {
            Notice("Items and progress are not shared in this session: the shared flags file could not be read (" +
                   flag_error + "). Fix or remove LICHII_COOP_FLAGS in coop-options.ini, then join again.");
        } else if (!once_.items) {
            Notice(sharing_ ? "Items are not shared in this session: LICHII_COOP_ITEMS=0 is set in coop-options.ini."
                            : "Items and progress are not shared in this session: LICHII_COOP_ITEMS=0 is set in "
                              "coop-options.ini.");
        }
        // One-time pickups (docs/items.md): keys the object walk notes are
        // shared as they are seen, and another game's taken key is taken here
        // too. LICHII_COOP_PICKUPS=0 turns both off.
        pickups_ = sharing_ && !(std::getenv("LICHII_COOP_PICKUPS") != nullptr &&
                                 std::string_view(std::getenv("LICHII_COOP_PICKUPS")) == "0");
        item_pickups_ = pickups_ && once_.items;  // fix-items-off-pickups-0144: items off: each game's own
        session.learn_pickups = item_pickups_;
        // design-flag-heal-0142: the flag digest compares the games and heals a guest from the host
        // (LICHII_COOP_FLAG_HEAL=probe: logs only, =0: off). LICHII_COOP_TEST_DROP_FLAG: the owner's check.
        session.flag_heal = coop::host::flag_heal_mode(std::getenv("LICHII_COOP_FLAG_HEAL"));
        session.test_drop_flags = coop::host::test_drop_keys(std::getenv("LICHII_COOP_TEST_DROP_FLAG"));
        // Issue 106: the flag watcher's frames are 1/60 s of real time, not
        // presents (high refresh presents up to 165 a second).
        session.clock = [] { return CoopEvery::NowUs(); };
        pickups_given_ = 0;
        sword_mended_ = false;  // fix-chest-item-not-shared-0143: a new session may equip a shared sword once
        gold_local_ = false;  // a new session's watcher shares them until the mode says not
        own_file_told_ = false;  // fix-own-save-host-flags-0153: a new client is told anew
        race_loaded_.clear();  // row 63: our race is kept only once the race save is loaded
        race_read_at_ = 0;
        // Called by service() on the network thread, with the client.
        session.on_event = [this](const coop::net::Event& event, coop::net::Client& client) {
            OnSessionEvent(event, client, false);
        };
        CoopPose::SetLog([](const std::string& line) { LOG_INFO(Core, "coop: {}", line); },
                         EnvFlag("LICHII_COOP_DEBUG_POSE"), EnvFlag("LICHII_COOP_POSE_AS"));
        session_ = std::make_unique<coop::host::Session>(*client_, std::move(session));
        if (pickups_ && CoopDungeon::On()) {  // docs/dungeon.md: chests, silver rupees, cleared rooms stay done
            for (const auto& k : CoopDungeon::Keys()) {
                if (!once_.items && CoopItemOnce::GivesItem(k.actor)) continue;  // items off: a chest, a Skulltula
                session_->share_pickup(coop::protocol::FlagKey::key64_flag(k.key));
            }
            for (const auto& k : CoopDungeon::WorldKeys()) {  // row 220: overworld obstacles that stay done
                if (!once_.items && CoopItemOnce::GivesItem(k.actor)) continue;
                session_->share_pickup(coop::protocol::FlagKey::key64_flag(k.key));
            }
        }
        // Row 219 (#84): every one-time placement of the game as served (the kit's start lists them, a seed's
        // one-time pots too), shared from the start: the host's snapshot then carries one taken before a save +
        // reload, and a copy another game still has loaded goes (CoopPickups::IsOneTime). Row 471: + gold twins.
        CoopPickups::SetOneTime({});
        CoopChests::SetSeedOpened({});
        // design-enhanced-enemies-shared 5: a seed's custom enemies by their bases (the kit's start lists them).
        if (const std::size_t bases = CoopEnemyBase::Load(EnvString(CoopEnemyBase::kEnv)); bases != 0) {
            LOG_INFO(Core, "coop: enemies: {} custom enemies known by their base", bases);
        }
        one_time_.reset();
        heart_check_.Arm();  // rows 514/515: the host's save in the game now is checked too (host only, below)
        // fix-local-coop-profile-files-0141 (row 543): why this session has no list (with heart lines), for the
        // heart check's refusal line, which the problem report keeps (the lines here and the merge's it drops).
        one_time_why_.clear();
        if (!pickups_) one_time_why_ = "one-time pickups are not shared here (LICHII_COOP_PICKUPS, or sharing off)";
        else if (!once_.items) one_time_why_ = "one-time pickups are not shared here (LICHII_COOP_ITEMS=0)";
        else if (EnvString("LICHII_COOP_ONE_TIME_KEYS").empty()) one_time_why_ = "LICHII_COOP_ONE_TIME_KEYS is not set";
        if (const std::string file = EnvString("LICHII_COOP_ONE_TIME_KEYS"); item_pickups_ && !file.empty()) {
            std::string note;
            const auto list = CoopPickups::LoadOneTime(file, note);
            if (!list || list->hearts.empty()) {
                one_time_why_ = list ? file + " has no heart lines" : note;
                // (fix-one-time-list-missing-0144: the start merge's word first: a report cuts the line, and the
                // file's path before it hid it in all 9 v0.14.3 reports)
                if (const std::string said = CoopPickups::StartMergeSaid("One-time pickups:"); !said.empty()) {
                    one_time_why_ = "the start merge said: " + said + "; " + one_time_why_;
                }
            }
            if (list) {
                for (const std::uint64_t key : list->pickups) {
                    session_->share_pickup(coop::protocol::FlagKey::key64_flag(key));
                }
                for (const std::uint64_t key : list->holders) {
                    session_->share_pickup(coop::protocol::FlagKey::key64_flag(key));
                }
                // Row 471: an OOTRR >= 0.9.0 seed's gold pots, crates, rocks, grass and beehives: the revealed
                // pickup's key and the spot's RandoBrk.* Bool, so the item is given once for the group (the flag
                // one way like a chest's opened Bool: the scene then places the game's own actor in every game).
                for (const std::uint64_t key : list->twins) {
                    session_->share_pickup(coop::protocol::FlagKey::key64_flag(key));
                }
                for (const std::uint32_t flag : list->flags) {
                    session_->share_pickup_named(coop::protocol::FlagKey(flag, std::uint16_t{0}));
                }
                // The chests the seed made (a trap chest, a boss's heart container): each one's opened Bool, one way
                // like the game's own chests' (CoopChests::OpenedFlags), so its item is given once for the group.
                if (CoopChests::On()) {
                    std::vector<CoopChests::SeedOpened> chests;
                    for (const auto& c : list->chests) {
                        session_->share_pickup_named(coop::protocol::FlagKey(c.flag, std::uint16_t{0}));
                        chests.push_back({c.flag, c.key});
                    }
                    if (!chests.empty()) {
                        LOG_INFO(Core, "coop: chests: {} chests this seed made shared", chests.size());
                    }
                    CoopChests::SetSeedOpened(std::move(chests));
                }
                CoopPickups::SetOneTime(*list);
                one_time_ = *list;  // rows 514/515: its heart lines, for the host's save check
                LOG_INFO(Core,
                         "coop: flags: {} one-time pickups, {} one-time holders, {} gold-twin pickups and {} "
                         "gold-twin flags shared from {}",
                         list->pickups.size(), list->holders.size(), list->twins.size(), list->flags.size(), file);
            }
            if (!note.empty()) {
                LOG_INFO(Core, "coop: flags: {}", note);
            }
        }
#ifdef COOP_HOOKSHOT
        // The flag census (reports/design-flag-census-0142.md): the game's writes of flags no list of ours has, logged
        // only (LogFlagCensus). On unless LICHII_COOP_FLAG_CENSUS=0; only with flags shared (the lists to check).
        if (sharing_ && EnvString("LICHII_COOP_FLAG_CENSUS") != "0") {
            session_->census_on(true);
            LOG_INFO(Core, "coop: flags: census on: the game's writes of flags no list has are logged here "
                           "(LICHII_COOP_FLAG_CENSUS=0 turns it off)");
        }
#endif
        // On unless LICHII_COOP_LIVE_EVENTS=0 (dungeon-switches): another
        // player's gimmick event plays here too when our Link comes near it.
        live_events_ = EnvString("LICHII_COOP_LIVE_EVENTS") != "0";
        if (live_events_) {
            // LICHII_COOP_LIVE_EVENT_NAMES=a,b,...: only these events (default
            // and "all": every held gimmick event with a known place).
            const std::string names = EnvString("LICHII_COOP_LIVE_EVENT_NAMES");
            if (!names.empty()) {
                if (auto parsed = CoopLiveEvents::ParseNames(names)) {
                    live_decider_ = CoopLiveEvents::Decider(std::move(*parsed));
                } else {
                    live_events_ = false;
                    LOG_INFO(Core, "coop: dungeon: LICHII_COOP_LIVE_EVENT_NAMES names no event: live events off");
                }
            }  // issue 129: start another player's gimmick event here (coop_live_events.h)
        }
        map_refresh_ = StartMapRefresh();  // rows 63/76, #146: the HUD's own copy of the map (coop_map_refresh.h)
        if (CoopStory::On()) {  // issue 171: shared quest steps into the game's ChallengeMgr
            CoopSvc::AddCaller(CoopCallerOrders::kStory, [this](CoopPuppet::Guest& guest, bool after_call, std::uint64_t result,
                                          std::uint64_t) {
                return challenges_.Step(guest, after_call, result, base_);
            });
        }
        // Rows 93/103: the game equips a shared ocarina from its flags (OneShotPlayerEquipDynamicEquipmentFromGameData's
        // call), once after the mend wrote them, outside events (coop::host::OcarinaEquip).
        CoopSvc::AddCaller(CoopCallerOrders::kOcarinaEquip, [this](CoopPuppet::Guest& guest, bool after_call, std::uint64_t,
                                      std::uint64_t) -> std::optional<CoopPuppet::Call> {
            namespace oc = coop::host::ocarina;
            const auto slot = ocarina_equip_.step(after_call);
            if (!slot) return std::nullopt;
            const auto actor = CoopObjects::OurLiveLinkActor(guest);
            std::uint64_t holder = 0, equipment = 0;
            if (!actor || base_ == 0 || !guest.Read(*actor + oc::kActorEquipment, &holder, sizeof holder) ||
                holder == 0 || !guest.Read(holder + oc::kHolderEquipment, &equipment, sizeof equipment) ||
                equipment == 0) {
                ocarina_equip_.not_now();
                return std::nullopt;
            }
            CoopPuppet::Call c;
            c.function = base_ + oc::kEquipFromGameData;
            c.x[0] = equipment;
            c.x[1] = *slot;
            return c;
        });
        // fix-chest-item-not-shared-0143: the same for another player's Kokiri Sword (slot 0), after MendSword wrote
        // PlayerStatus.EquipWeapon.
        CoopSvc::AddCaller(CoopCallerOrders::kSwordEquip, [this](CoopPuppet::Guest& guest, bool after_call,
                                      std::uint64_t, std::uint64_t) -> std::optional<CoopPuppet::Call> {
            namespace oc = coop::host::ocarina;
            if (!after_call && CoopGanonSword::TheMoment().remove.exchange(false)) {
                if (auto call = TakeSwordOff(guest)) return call;
            }
            // (at most one of them is between its calls: the others' step then answers nothing)
            auto* equip = &sword_equip_;
            auto slot = equip->step(after_call);
            if (!slot) {
                equip = &ganon_sword_equip_;
                slot = equip->step(after_call);
            }
            if (!slot) {
                equip = &raid_sword_equip_;
                slot = equip->step(after_call);
            }
            if (!slot) return std::nullopt;
            const auto actor = CoopObjects::OurLiveLinkActor(guest);
            std::uint64_t holder = 0, equipment = 0;
            if (!actor || base_ == 0 || !guest.Read(*actor + oc::kActorEquipment, &holder, sizeof holder) ||
                holder == 0 || !guest.Read(holder + oc::kHolderEquipment, &equipment, sizeof equipment) ||
                equipment == 0) {
                equip->not_now();
                return std::nullopt;
            }
            CoopPuppet::Call c;
            c.function = base_ + oc::kEquipFromGameData;
            c.x[0] = equipment;
            c.x[1] = *slot;
            return c;
        });
        // Row 294: Epona registered by co-op mid-area, asked of the game's horse manager as an area load asks.
        CoopSvc::AddCaller(CoopCallerOrders::kHorseCall, [this](CoopPuppet::Guest& guest, bool after_call, std::uint64_t result,
                                      std::uint64_t) -> std::optional<CoopPuppet::Call> {
            return CoopHorseCall::TheAsker().Step(guest, after_call, result, base_);
        });
        // Test only (`dress`, tools/autotest): the game's own equip from the PlayerStatus.Equip* flags for our Link,
        // as the pause menu's equip and a save load make it, so a `wear` shows on our own Link too. Nothing is asked
        // unless a scenario's step queued a kind (CoopTestInput::DressAsk); a player's game never does.
        CoopSvc::AddCaller(CoopCallerOrders::kTestDress, [this](CoopPuppet::Guest& guest, bool, std::uint64_t,
                                      std::uint64_t) -> std::optional<CoopPuppet::Call> {
            namespace oc = coop::host::ocarina;
            const auto actor = CoopObjects::OurLiveLinkActor(guest);
            std::uint64_t holder = 0, equipment = 0;
            if (!actor || base_ == 0 || !guest.Read(*actor + oc::kActorEquipment, &holder, sizeof holder) ||
                holder == 0 || !guest.Read(holder + oc::kHolderEquipment, &equipment, sizeof equipment) ||
                equipment == 0) {
                return std::nullopt;  // (the asks wait for a Link)
            }
            const auto kind = CoopTestInput::DressNext();
            if (!kind) return std::nullopt;
            CoopPuppet::Call c;
            c.function = base_ + oc::kEquipFromGameData;
            c.x[0] = equipment;
            c.x[1] = *kind;
            return c;
        });
        UseLifeGaugeCaller(base_);  // row 238: the HUD's hearts and magic show what co-op wrote (coop_life_gauge.h)
        if (live_events_) {
            {
                // G1: the events this requester asks for (a held live event, a shared scene joined)
                // and the eye switches set for another game's event, for the log only. Whose a running
                // event is comes from our Link's event membership (coop/host/event_owner.hpp).
                std::lock_guard lock(live_mutex_);
                const auto mark = [](const std::string& name) {
                    LOG_INFO(Core, "coop: event: our game was asked for another player's event {}", name);
                };
                live_requester_.OnTaken(mark);
                eye_switch_.OnSet(mark);
            }
            CoopSvc::AddCaller(CoopCallerOrders::kLiveEvents, [this](CoopPuppet::Guest& guest, bool after_call, std::uint64_t result,
                                          std::uint64_t) {
                std::lock_guard lock(live_mutex_);
                auto call = live_requester_.Step(guest, after_call, result, base_);
                for (const auto& line : live_requester_.TakeNotes()) {
                    LOG_INFO(Core, "coop: dungeon: {}", line);
                }
                return call;
            });
            // Row 98(2): our asker's result outputs of a held gimmick event, before the switches (59).
            CoopSvc::AddCaller(CoopCallerOrders::kEventResult, [this](CoopPuppet::Guest& guest, bool after_call, std::uint64_t result,
                                          std::uint64_t now_ms) {
                auto call = event_result_.Step(guest, after_call, result, base_, now_ms);
                for (const auto& line : event_result_.TakeNotes()) {
                    LOG_INFO(Core, "coop: dungeon: {}", line);
                }
                return call;
            });
            LOG_INFO(Core, "coop: dungeon: live events on (off with LICHII_COOP_LIVE_EVENTS=0)");
            eye_switch_on_ = CoopEyeSwitch::OnFromEnv(EnvString("LICHII_COOP_EYE_SWITCH"));
            if (eye_switch_on_) {  // deku-switches: before the requester (60)
                CoopSvc::AddCaller(CoopCallerOrders::kEyeSwitch, [this](CoopPuppet::Guest& guest, bool after_call, std::uint64_t result,
                                              std::uint64_t now_ms) {
                    auto call = eye_switch_.Step(guest, after_call, result, base_, now_ms);
                    for (const auto& line : eye_switch_.TakeNotes()) {
                        LOG_INFO(Core, "coop: dungeon: {}", line);
                    }
                    return call;
                });
            }
            LOG_INFO(Core, "coop: dungeon: eye switches by FirstOn {} (off with LICHII_COOP_EYE_SWITCH=0)",
                     eye_switch_on_ ? "on" : "off");
        }
        // Shared story cutscenes: they start by the live-event requester.
        shared_scenes_ = live_events_ && CoopSharedScenes::OnFromEnv(EnvString("LICHII_COOP_SHARED_CUTSCENES"));
        LOG_INFO(Core, "coop: cutscene: shared story cutscenes {}",
                 shared_scenes_ ? "on (off with LICHII_COOP_SHARED_CUTSCENES=0)" : "off");
        if (CoopStory::On()) {  // issue 84: story flags the game moves one way never go back here
            for (const auto& f : CoopStory::OneWays()) {
                const coop::protocol::FlagKey key(f.hash, std::uint16_t{0});
                if (f.way == CoopStory::Way::down) {
                    session_->share_down_only(key);
                } else {
                    session_->share_up_only(key);
                }
            }
        }
        if (CoopDungeon::On()) {  // room switch flags the game resets itself: one way, no load write-back
            for (const auto& f : CoopDungeon::LiveFlags()) {
                session_->share_one_way(coop::protocol::FlagKey(f.hash, std::uint16_t{0}));
            }
            session_->share_pickup_named(coop::protocol::FlagKey(CoopDungeon::kLiftUpRuto.hash, std::uint16_t{0}));
            for (const auto& k : CoopDungeon::LiveKeys()) {  // cow bones: the rupee is had, the bone stays
                session_->share_one_way(coop::protocol::FlagKey::key64_flag(k.key));
            }
        }
        if (item_pickups_ && CoopChests::On()) {  // one way: an opened chest never closes again
            for (const auto& k : CoopChests::Keys()) {
                session_->share_pickup(coop::protocol::FlagKey::key64_flag(k.key));
            }
            // What a real opening sets (issue 87): the chest's own Bool.
            for (const auto& o : CoopChests::OpenedFlags()) {
                session_->share_pickup_named(coop::protocol::FlagKey(o.flag, std::uint16_t{0}));
            }
        }
        if (sharing_ && once_.scrub_sale) {  // a Business Scrub's one-time sale: bought once for everyone
            for (const auto& f : CoopScrubSale::kSaleFlags) {
                session_->share_pickup_named(coop::protocol::FlagKey(f.hash, std::uint16_t{0}));
            }
        }
        if (sharing_ && bean_spots_on_) {  // a planted bean spot (coop_bean_spots.h): planted for everyone
            for (const auto& s : CoopBeanSpots::kSpots) {
                session_->share_pickup_named(coop::protocol::FlagKey(s.flag, std::uint16_t{0}));
            }
            LOG_INFO(Core, "coop: bean spots: {} planted flags shared (off with LICHII_COOP_BEANS=0)",
                     CoopBeanSpots::kSpots.size());
        } else if (sharing_) {
            LOG_INFO(Core, "coop: bean spots: off (LICHII_COOP_BEANS=0): each game plants its own");
        }
        if (sharing_ && once_.gifts) {  // a one-time gift (coop_shop_sale.h kOnceGifts): given once for everyone
            for (const auto& f : CoopShopSale::kOnceGifts) {
                session_->share_pickup_named(coop::protocol::FlagKey(f.hash, std::uint16_t{0}));
            }
        }
        if (sharing_ && seed_gifts_) {  // a seed's prizes (coop_shop_sale.h kSeedGifts): paid once for everyone
            for (const auto& f : CoopShopSale::kSeedGifts) {
                session_->share_pickup_named(coop::protocol::FlagKey(f.hash, std::uint16_t{0}));
            }
            for (const auto& f : CoopShopSale::kSeedMarks) {  // done once, marked in everyone's tracker
                session_->share_pickup_named(coop::protocol::FlagKey(f.hash, std::uint16_t{0}));
            }
        }
        if (item_pickups_) {  // issue 89: every Gold Skulltula's key, and the token count guarded by them
            std::vector<coop::protocol::FlagKey> skulltulas;
            for (const std::uint64_t key : coop::host::gold_skulltula_keys()) {
                skulltulas.push_back(coop::protocol::FlagKey::key64_flag(key));
            }
            session_->guard_count(coop::protocol::FlagKey(coop::host::kGoldTokenCount, std::uint16_t{0}),
                                  skulltulas);
            session_->set_tokens_anywhere(CoopShopSale::SeedTokensElsewhere());  // row 331
        }
        if (sharing_ && once_.rewards) {  // row 272: once-per-save rewards (bottles, upgrades) given once for the group
            CoopItemOnce::ShareRewards(*session_, once_.scrub_sale);
        }
        // Row 218: heart containers add up across players as heart pieces do (FlagWatcher::share_containers).
        session_->share_containers(coop::protocol::FlagKey{0xfbe01da1u, 0});
        thread_ = std::thread([this] { Run(); });
        return true;
    }

    // Each event from the server, to every part of co-op. `left`: the player left from the menu while connected
    // (Run's end): the client sends no event then, so the parts get a `disconnected` here and forget the
    // session as on a drop (the difficulty, PvP, down but not out, ...), and playing on alone is the game as
    // it is. Not logged or put in the chat as a lost connection. The network thread, with the client.
    // `after_refused`: that leave follows a REFUSED (the Lobby keeps the refusal for the menu's note).
    void OnSessionEvent(const coop::net::Event& event, coop::net::Client& client, bool left, bool after_refused = false) {
        if (!left) {
            using Seen = CoopSessionEnd::LeaveTold::Seen;
            const auto k = event.kind;
            leave_told_.Note(k == coop::net::EventKind::welcomed || k == coop::net::EventKind::reconnected ? Seen::welcomed
                             : k == coop::net::EventKind::refused      ? Seen::refused
                             : k == coop::net::EventKind::disconnected ? Seen::disconnected
                                                                        : Seen::other);
            Log(event);
        }
        CoopPuppet::OnEvent(event);
        if (!left) {
            CoopEmote::OnEvent(event, client);  // a call (/here) is read in the chat too (coop_emote_game.h)
            if (const auto* wave = std::get_if<coop::protocol::RogueWave>(&event.message);
                event.kind == coop::net::EventKind::message && wave != nullptr) {
                CoopRogueFxGame::OnWave(*wave);
            }
        }
        CoopPose::OnEvent(event, SteadyMs());
        if (!left) {
            Chat(event, client);
        }
        if (const auto* bones = event.kind == coop::net::EventKind::message
                                    ? std::get_if<coop::protocol::ObjectPose>(&event.message)
                                    : nullptr) {
            CoopBossBones::Receive(*bones, client.server_now_us());  // design-boss-copies-0152 P5
        }
        CoopObjects::OnEvent(event);
        CoopSpawn::OnEvent(event);
        CoopDrops::OnEvent(event);
        // design-shared-pickups-0143 P2: another player's pickup (given on our frame, CoopPickupShare::Share::Frame).
        if (event.kind == coop::net::EventKind::welcomed) {
            pickup_share_.Reset();  // a new connection: a new epoch, nobody's seq known, nothing held
        } else if (event.kind == coop::net::EventKind::message) {
            if (const auto* p = std::get_if<coop::protocol::PickupShare>(&event.message)) {
                pickup_share_.Receive(*p, client.player_number(), CoopPickupShare::InForce(), CoopEvery::NowUs());
            }
        }
        CoopTime::OnEvent(event);
        CoopBoss::OnEvent(event);  // docs/dungeons-boss.md
        CoopTeleport::OnEvent(event, client);  // /teleport (docs/setup.md "Chat commands")
        CoopPvp::OnEvent(event, client);  // PvP (docs/play-online.md "PvP")
        CoopHvSideGame::OnEvent(event, client);  // Heroes vs Villains sides and rounds (docs/heroes-villains.md)
        CoopHvSpiritGame::OnEvent(event);  // who is in a boss room, for a spirit at its door
        CoopHvSetupGame::OnEvent(event, client);  // its setup page: HV_READY, HV_PREFLIGHT, HV_SETUP (design-hv-setup-menu-0144)
        CoopHvGame::OnEvent(event, client);  // Heroes vs Villains possession (step 3)
        CoopPartyWait::OnEvent(event, client);  // wait for the party (docs/party-wait.md)
        CoopEnhance::OnEvent(event, client);  // the fights' multiplayer changes (docs/protocol.md)
        CoopBossRings::OnEvent(event);  // their fire rings
        CoopLiftPlayerGame::OnEvent(event, client);  // native puppets phase 3 (on unless LICHII_COOP_LIFT_PLAYER=0)
        CoopNativePlayerGame::OnEvent(event);  // row 11: the real second Player's input (PLAYER_INPUT)
        CoopPvpNativeGame::OnEvent(event, client);  // native puppets phase 4 (LICHII_COOP_PVP_NATIVE=1)
        CoopDbno::OnEvent(event, client);  // down but not out (docs/play-online.md)
        CoopDifficulty::OnEvent(event, client);  // docs/play-online.md "Difficulty"
        CoopModShare::OnEvent(event, client);  // mods (docs/mods.md "Mods in co-op")
        CoopModData::OnEvent(event, client);  // the mods' data channel (MOD_DATA, issue 250)
        if (event.kind == coop::net::EventKind::welcomed ||
            (event.kind == coop::net::EventKind::message && !client.is_host() &&
             std::holds_alternative<coop::protocol::ModSettings>(event.message))) {
            // Row 63: the Gold Skulltula mode in force (CoopModShare puts it: our choice as the first player in,
            // else Shared until the host's MOD_SETTINGS).
            LOG_INFO(Core, "coop: Gold Skulltulas: {} ({}): {}",
                     event.kind == coop::net::EventKind::welcomed ? "welcomed" : "the host's settings",
                     client.is_host() ? "the host" : "a guest",
                     CoopGoldMode::NotShared() ? "Not shared" : (CoopGoldMode::Told() ? "Shared" : "Shared until told"));
            // design-shared-pickups-0143: the item pickup rule in force (CoopModShare puts it as the Gold Skulltulas').
            LOG_INFO(Core, "{}", CoopPickupShare::ModeLine());
        }
        CoopSave::OnEvent(event, client);  // the host's save for the guests (issue 167)
        CoopHud::OnEvent(event);  // the others' hearts for the HUD (PLAYER_LIFE)
        CoopLookShare::OnEvent(event, client);  // looks of several parts (PLAYER_LOOK, coop_look_share.h)
        if (event.kind == coop::net::EventKind::player_left) {
            CoopPuppet::ForgetNative(event.player);   // (whoever has the number next starts with no refusal)
        } else if (event.kind == coop::net::EventKind::welcomed) {
            for (std::uint8_t n = 1; n <= coop::protocol::kMaxPlayers; ++n) CoopPuppet::ForgetNative(n);
        }
        // design-ruto-meeting-under-way-0153 (coop_scene_hold.h): a scene only its starter can play goes to the holds
        // alone, never to the joiner or the decider. Here, not on the frame: their queues need a hold or shared scenes.
        // A connection lost for a moment forgets nothing: the others' holds end by silence, ours is said again.
        bool scene_held = false;
        if (left || event.kind == coop::net::EventKind::welcomed || event.kind == coop::net::EventKind::refused) {
            CoopSceneHold::TheBook().Forget();
            // story-start-after-entry: the starts said again were the last session's (our frame forgets them).
            std::lock_guard lock(dungeon_events_mutex_);
            story_runs_in_.clear();
            story_sayer_forget_ = true;
        } else if (shared_scenes_ && event.kind == coop::net::EventKind::message) {
            if (const auto* e = std::get_if<coop::protocol::DungeonEvent>(&event.message)) {
                scene_held = CoopSceneHold::TheBook().Heard(e->player_number, e->name, e->scene, CoopEvery::NowUs());
            } else if (const auto* end = std::get_if<coop::protocol::StoryEnd>(&event.message)) {
                CoopSceneHold::TheBook().Ended(end->player_number, end->name, CoopEvery::NowUs());
            }
        }
        if (event.kind == coop::net::EventKind::message && !scene_held) {  // deku-dungeon-2
            if (const auto* e = std::get_if<coop::protocol::DungeonEvent>(&event.message)) {
                std::lock_guard lock(dungeon_events_mutex_);
                // A story cutscene's start (coop_shared_scenes.h) has its own queue.
                // fix-event-start-lost-0143: during a long load no frame takes them; the newest start per scene and
                // name is kept (a repeat replaces its older one), a full queue loses its oldest, counted and logged
                // once per burst.
                const bool story = CoopSharedScenes::IsStory(e->name);
                auto& in = story ? story_events_in_ : dungeon_events_in_;
                auto& drops = story ? story_drops_ : dungeon_drops_;
                if (CoopEventKeep::PushNewest(in, *e, kStartQueueCap,
                                              [](const auto& a, const auto& b) {
                                                  return a.scene == b.scene && a.name == b.name;
                                              }) &&
                    drops.Dropped()) {
                    LOG_INFO(Core, "coop: {}: {} others' starts wait untaken (a long load?): the oldest are dropped "
                                   "(counted until the game takes them)",
                             story ? "cutscene" : "dungeon", kStartQueueCap);
                }
            } else if (const auto* end = std::get_if<coop::protocol::StoryEnd>(&event.message)) {
                std::lock_guard lock(dungeon_events_mutex_);  // story-skip-together: taken by SharedScenes
                if (CoopEventKeep::PushNewest(story_ends_in_, *end, kStartQueueCap,
                                              [](const auto& a, const auto& b) {
                                                  return a.player_number == b.player_number && a.name == b.name;
                                              }) &&
                    ends_drops_.Dropped()) {
                    LOG_INFO(Core, "coop: cutscene: {} others' story ends wait untaken (a long load?): the oldest are "
                                   "dropped (counted until the game takes them)", kStartQueueCap);
                }
            } else if (const auto* runs = std::get_if<coop::protocol::StoryRuns>(&event.message);
                       runs != nullptr && shared_scenes_) {
                // story-start-after-entry: a start said again (one dropped by a full queue comes again).
                std::lock_guard lock(dungeon_events_mutex_);
                (void)CoopEventKeep::PushNewest(story_runs_in_, *runs, kStartQueueCap,
                                                [](const auto& a, const auto& b) {
                                                    return a.scene == b.scene && a.name == b.name;
                                                });
            }
        }
        CoopRide::OnEvent(event);  // their horses (PLAYER_RIDE, issue 199)
        CoopFairy::OnEvent(event);  // their Navis (NAVI_SAMPLE, row 316)
        CoopFormCopiesGame::OnEvent(event);  // their enemy forms (PLAYER_FORM, FORM_MOVES, row 342 P3)
        CoopMirrorBodiesGame::OnEvent(event);  // their Dark Links (MIRROR_BODY, design-boss-darklink-morpha-0144 B2)
        if (!after_refused) {   // (the REFUSED cleared what a leave clears and set the refusal the menu shows)
            CoopLobby::OnEvent(event, client);  // the Lobby's mutes and the host's actions
        }
        // Their voices (VOICE_FRAME, docs/voice.md), but one we muted ourselves (the Lobby).
        if (const auto* v = event.kind == coop::net::EventKind::message
                                ? std::get_if<coop::protocol::VoiceFrame>(&event.message)
                                : nullptr;
            v == nullptr || !CoopLobby::VoiceHidden(v->player_number)) {
            CoopVoice::OnEvent(event);
        }
        CoopLocalNet::OnEvent(event);  // split screen's seats in the session (coop_local_net.h)
    }

    // `quiet`: no logging, for the end of the program, when the log may be gone.
    void End(bool quiet) {
        CoopCamera::SetWanted(false);
        pickup_share_.Reset();  // design-shared-pickups-0143: nothing held past the session
        if (session_) {  // the flag census's last line: what is left untold, then the session's totals
            if (!quiet) {  // (quiet: the log may be gone)
                if (const auto line = session_->take_census_line()) {
                    LOG_INFO(Core, "coop: flags: census: {}", *line);
                }
                if (const auto line = session_->census_end_line()) {
                    LOG_INFO(Core, "coop: flags: census: {}", *line);
                }
            }
            session_->census_on(false);  // told once: a second End (a mod refused, then Stop) logs nothing again
        }
        quiet_ = quiet;
        stop_ = true;
        if (session_) {
            session_->wake();
        }
        if (thread_.joinable()) {
            thread_.join();
        }
    }

    // The race clock (coop_race_clock.h): this game's medallion flags and the others' values in, the lines to say and
    // our own value out. Flags are read only with a Link in a scene (the title reads every Bool false), ten times a
    // second (a flag table lookup each; the clock counts in tenths). No race mode: nothing is read or gathered.
    std::uint64_t race_read_ms_ = 0;  // RaceClockFrame's last look at the flags
    void RaceClockFrame(Core::System& system, bool connected, bool hosting, std::uint64_t now_us, bool in_game) {
        namespace rc = CoopRaceClock;
        rc::Read read;
        const bool race = connected && CoopRaceMode::InForce();
        const std::uint64_t now_ms = SteadyMs();
        if (race && in_game && base_ != 0 && now_ms >= race_read_ms_ + 100) {
            race_read_ms_ = now_ms;
            EmulatorMemory memory(system.ApplicationMemory(), base_);
            coop::host::GameFlags flags(memory);
            for (int i = 0; i < rc::kMedals; ++i) read.medals[i] = flags.get_bool(rc::MedalFlag(i));
            // Quest Defeat_Ganon at Complete (coop_boss_beaten.inc row 9).
            if (const auto step = flags.get_enum(0x746f47c0u)) read.ganon = *step == 0x4c0a63f4u;
        }
        std::vector<rc::Player> players;
        std::map<std::uint8_t, rc::Value> others;
        const std::uint8_t me = CoopModData::MyNumber();
        auto here = race ? CoopModData::Players() : std::vector<std::pair<std::uint8_t, std::string>>{};
        for (auto& [number, name] : here) {
            if (number != me) {
                if (const auto bytes = CoopModData::Get(number, CoopModData::kCoopModId, rc::kModKey)) {
                    if (const auto value = rc::Decode(*bytes)) others[number] = *value;
                }
            }
            players.push_back({number, std::move(name)});
        }
        std::vector<std::uint8_t> mine;
        for (auto& line : rc::Frame(connected, CoopRaceMode::InForce(), hosting, CoopRaceMode::Epoch(), now_us, me,
                                    CoopModData::HostNumber(), players, others, read, mine)) {
            LOG_INFO(Core, "coop: race clock: {}", line);
            CoopHook::LocalNotice("Race: " + line);
        }
        if (connected) CoopModData::Set(CoopModData::kCoopModId, rc::kModKey, mine);
    }

    // The dungeon report card (coop_dungeon_card.h): our dungeon and our deeds in, our value out, everybody's read
    // back for the native step. In a session only: alone there is no card. A lost link keeps the counts.
    std::uint64_t card_chests_ms_ = 0;  // DungeonCardFrame's last look at the chests
    void DungeonCardFrame(bool connected, bool playing, const std::optional<std::string>& scene,
                          const std::optional<std::array<float, 3>>& position,
                          std::optional<EmulatorMemory>& memory) {
        namespace Card = CoopDungeonCard;
        auto& tally = CoopDeeds::Tally();
        Card::In in;
        in.hits = tally.hits.exchange(0);
        in.revives = tally.revives.exchange(0);
        in.pots = tally.pots.exchange(0);
        in.enemies = tally.enemies.exchange(0);
        Card::State& card = Card::TheState();
        std::lock_guard lock(card.mutex);
        if (CoopSave::OnTitle()) {
            card.card.Clear();
            card.players.clear();
            return;
        }
        if (!connected) {
            card.card.Away();
            return;
        }
        in.now_ms = SteadyMs();
        in.trial = CoopRogue::RunOn();
        const CoopBoss::Room* room = playing && scene ? CoopBoss::RoomOfScene(*scene) : nullptr;
        if (room != nullptr && memory) {
            in.room = room->index;
            // (a flag table lookup per chest: four times a second; the card keeps the most it was told)
            if (in.now_ms >= card_chests_ms_ + 250) {
                card_chests_ms_ = in.now_ms;
                coop::host::GameFlags flags(*memory);
                for (const CoopChests::Opened& chest : CoopChests::OpenedFlags()) {
                    if (chest.area == *scene && flags.get_bool(chest.flag).value_or(false)) {
                        ++in.chests;
                    }
                }
            }
            if (position) {
                for (const CoopBossScenes::Boss& boss : CoopBossScenes::Bosses()) {
                    if (boss.room == room->index) {
                        const CoopBossScenes::Vec at{(*position)[0], (*position)[1], (*position)[2]};
                        in.at_boss = CoopBossScenes::InArea(boss, *scene, std::nullopt, *scene, at);
                        break;
                    }
                }
            }
        }
        const std::vector<std::uint8_t> beaten = CoopBossBeaten::TheRecord().Rooms();
        in.beaten = beaten;
        card.card.Frame(in);
        if (const auto ours = card.card.Ours()) {
            const auto value = Card::Encode(*ours);
            if (CoopModData::Get(0, Card::kModId, Card::kKey) != value) {
                CoopModData::Set(Card::kModId, Card::kKey, value);
            }
        }
        card.players.clear();
        if (card.card.Due()) {
            for (const auto& [number, name] : CoopModData::Players()) {
                const auto bytes = CoopModData::Get(number, Card::kModId, Card::kKey);
                card.players.push_back({name, bytes ? Card::Decode(*bytes) : std::nullopt});
            }
        }
    }

    void Frame(Core::System& system) {
        CoopFrameClock::BeginPresent();  // jitter-b: the game frame this present reads
        FrameView view;
        view.at = Clock::now();
        view.present = CoopFresh::Presents();   // (counted once a frame by OnFrameBody, every path)
        const auto reading = Read(system, view);

        // The game's flags, when it is the right game and a list is shared.
        std::optional<EmulatorMemory> memory;
        // Item flags are merged, not overwritten (ItemFlagStore, docs/items.md).
        std::optional<coop::host::GameFlagStore> game_store;
        std::optional<coop::host::ItemFlagStore> store;
        if (view.game) {
            memory.emplace(system.ApplicationMemory(), base_);
            flag_debug_.Frame(*memory);
            // Down but not out (row 162): a bottled fairy is the game's own revive at no life.
            if (reading) {
                coop::host::GameFlags bottles(*memory);
                CoopDbno::NoteBottledFairy(coop::host::bottled_fairy(
                    [&](std::uint32_t h) { return bottles.get_bool(h); },
                    [&](std::uint32_t h) { return bottles.get_enum(h); }));
            }
            if (sharing_ || cheats_) {
                game_store.emplace(*memory);
                if (!queue_sizes_logged_) {  // once: half of each is ours (issue 175)
                    if (const auto q = coop::host::GameFlags(*memory).queue_sizes()) {
                        queue_sizes_logged_ = true;
                        const std::uint32_t least =
                            std::min({q->boolean, q->int32, q->uint32, q->enumeration, q->key64});
                        LOG_INFO(Core,
                                 "coop: flags: the game's write queues hold Bool {}, Int {}, UInt {}, Enum {}, "
                                 "64-bit keys {} slots; ours is half of each{}",
                                 q->boolean, q->int32, q->uint32, q->enumeration, q->key64,
                                 least < 2 ? " (a queue under 2 slots gets no write of ours)" : "");
                    }
                }
            }
            if (cheats_) {
                CoopLinkLife::GameLinkLife link(system, base_);   // (MaxLife: our Link's component first)
                CoopCheats::Frame(*game_store, &link);
            }
            // (fix-boss-retry-cannot-exit-0152: after our save load every frame outside an event until its quests
            // were read once, not once a second: the game's no-escape check runs on the first frame after its boot
            // event.)
            const bool quests_in_event = reading && reading->event_running.value_or(false);
            const bool load_check = !quests_in_event && TheSavedFights().Unread() &&
                                    CoopBossBeaten::LoadCheckOpen(CoopEvery::NowUs());
            if (sharing_ && load_mend_.ready() && CoopStory::On() &&
                (load_check || quest_catch_up_.Due(CoopEvery::NowUs()))) {
                CatchUpQuests(*memory, quests_in_event,
                              reading ? reading->scene : std::optional<std::string>{});  // issues 173, 171
                // Row 333: the fortress's carpenter count follows the shared rescues (only with our event state
                // known: our own rescue adds to it inside its event, before its flags are set).
                FollowCarpenters(*memory, !(reading && reading->event_running.has_value() &&
                                            !*reading->event_running));
            }
            if (!sharing_) {  // (no CatchUpQuests: A256's mend as with no session)
                MendSavedFightsAlone(*memory, base_, reading.has_value(),
                                     reading ? reading->event_running : std::optional<bool>{},
                                     reading ? reading->scene : std::optional<std::string>{});
            }
            if (sharing_) {
                // A small key or token we and another player took at once: ours
                // goes back (docs/world.md, small keys and tokens). No key is
                // written for another game's token: its own placement key is
                // the game's to write, and it arrives through the flag list.
                for (const std::string& count : CoopWorld::TakeGiveBacks()) {
                    LOG_INFO(Core, "coop: {}", CoopWorld::GiveBack(*game_store, count));
                }
                // Row 63: but a token the world sync made here (another game's kill, ours made none) has no
                // placement for the game's pickup to set: its two keys are written here, within the count
                // guard's hold of the count's gain, and the flag sync shares the take.
                // A write the game refuses is tried again on the next frames (kTokenKeyTries).
                for (const CoopWorld::TokenKeyJob& job : CoopWorld::TakeTokenKeys()) {
                    if (const std::string line = CoopWorld::WriteTokenKeys(*game_store, job); !line.empty()) {
                        LOG_INFO(Core, "coop: {}", line);
                    }
                }
            }
            FollowGanonSword(*memory, reading ? &*reading : nullptr);  // (without a session too: it always comes back)
            if (sharing_) {
                FollowGanonIntro(*memory, reading ? &*reading : nullptr);
                // Issue 138: grants wait for a loaded save, and the capacities
                // of held items are mended for a while after each load.
                const bool mend = load_mend_.frame(reading.has_value());
                if (!reading) mend_since_us_.NewLoad();  // the story effects: once per flag per load (owl-time)
                CoopSave::NoteInGame(reading.has_value());  // issue 167: no save-folder switch once a save is loaded
                store.emplace(*game_store, &load_mend_);
                if (mend) {
                    if (const auto raised = store->mend(); raised != 0) {
                        LOG_INFO(Core, "coop: items: {} capacities mended after a load", raised);
                    }
                }
                // Issue 125: a shared bracelet or gauntlets give the lift
                // grade too, or every pulled bomb is deleted at once.
                if (load_mend_.ready()) {
                    MendLiftGrade(*memory);
                    MendDiveDepth(*memory);  // a shared scale dives as deep
                    // Issue 190: a shared ocarina is equipped too, or D-pad
                    // Left takes nothing out.
                    MendOcarina(*memory, reading && reading->event_running.value_or(false));
                    // fix-chest-item-not-shared-0143: another player's Kokiri Sword, equipped (child only).
                    MendSword(*memory, reading && reading->event_running.value_or(false),
                              reading ? reading->age : std::nullopt);
                    // Row 294: Epona registered by co-op in this area, asked of the game's horse manager once she
                    // reads in the live list, outside events, menus and loads, while our Link is an adult.
                    // build-sync-epona-0144 P3: and our own Epona gone from this area asked again behind our Link.
                    std::optional<CoopHorseCall::LinkPlace> horse_link;
                    if (reading) {
                        horse_link.emplace();
                        horse_link->position = reading->position;
                        horse_link->rotation = reading->rotation ? CoopPuppet::QuatToMatrix(*reading->rotation)
                                                                 : std::array<float, 9>{1, 0, 0, 0, 1, 0, 0, 0, 1};
                    }
                    FollowHorseCall(*memory, reading && reading->event_running.value_or(true),
                                    reading && reading->age == coop::protocol::Age::adult,
                                    reading ? reading->scene : std::nullopt, horse_link);
                    // issue 58: Zelda's Letter spent, Ruto's Letter for everyone;
                    // row 117: Ruto's Letter spent once shown in any game
                    MendLetters(*memory, reading && reading->event_running.has_value() &&
                                             !*reading->event_running);
                    SayLostDog(*memory, reading && CoopQuests::InLostDogScene(reading->scene));
                    if (CoopStory::On()) {
                        CatchUpQuest(*memory, reading && reading->event_running.has_value() &&
                                                  !*reading->event_running,
                                     reading && reading->scene ? std::string_view(*reading->scene)
                                                               : std::string_view());  // issue 130: the Kokiri Shop opens
                    }
                } else {
                    ocarina_equip_.link(false, {});  // a load or scene change: the next stay asks again (row 103)
                }
            }
        }
        if (session_ && !gold_local_ && CoopGoldMode::KeepLocalNow()) {
            // Row 63, Gold Skulltulas Not shared (coop_gold_mode.h): every Skulltula's two keys, the token
            // count and its IsGet stay in this game for the rest of the session, and so do the Skulltula House's
            // rewards and what only they give (gold_race_flags, review-01112-h: each racer claims its own; the
            // row 272 guard is for Shared).
            gold_local_ = true;
            std::vector<coop::protocol::FlagKey> keys;
            for (const std::uint64_t key : coop::host::gold_skulltula_keys()) {
                keys.push_back(coop::protocol::FlagKey::key64_flag(key));
                keys.push_back(coop::protocol::FlagKey::key64_flag(coop::host::gold_skulltula_twin(key)));
            }
            keys.push_back(coop::protocol::FlagKey(coop::host::kGoldTokenCount, std::uint16_t{0}));
            keys.push_back(coop::protocol::FlagKey(coop::host::kGoldTokenGet, std::uint16_t{0}));
            for (const std::uint32_t hash : coop::host::gold_race_flags()) {
                keys.push_back(coop::protocol::FlagKey(hash, std::uint16_t{0}));
            }
            if (seed_gifts_) {  // the 100 tokens' reward too: each racer claims its own
                for (const std::uint32_t hash : {CoopShopSale::kSkullFatherHealed, CoopShopSale::kSkullHouseClean,
                                                 CoopQuests::kTokenQuest}) {
                    keys.push_back(coop::protocol::FlagKey(hash, std::uint16_t{0}));
                }
            }
            const std::size_t was = session_->keep_local(keys);
            LOG_INFO(Core, "coop: flags: Gold Skulltulas not shared: {} keys kept in this game ({} were shared)",
                     keys.size(), was);
        }
        if (session_ && gold_local_ && !race_loaded_.empty() && race_loaded_ == CoopGoldMode::RaceId() && game_store && reading && CoopSave::PlaysRaceSave()) {
            RaceFrame(*game_store);
        }
        // design-rush-no-end-0144 P2: in the Boss Rush hall the game holds the rush's lent pouch (an unread scene, a
        // load, keeps the last answer), so our own record waits until we are out.
        if (reading && reading->scene) own_record_hall_ = CoopKillGate::IsHall(*reading->scene);
        if (memory && reading) OwnRecordFrame(*memory);
        if (item_pickups_) {
            // Row 1180: only a key our game's own 64-bit key list holds (CoopPickups::SplitByList).
            const auto split = CoopPickups::SplitByList(
                CoopPickups::Since(pickups_given_), [&](std::uint64_t key) -> std::optional<bool> {
                    if (!memory) return true;  // no game memory to ask: shared as before
                    switch (coop::host::GameFlags::key64_known(*memory, key)) {
                        case coop::host::FlagStore::Known::yes: return true;
                        case coop::host::FlagStore::Known::no: return false;
                        case coop::host::FlagStore::Known::not_yet: break;
                    }
                    return std::nullopt;
                });
            for (const std::uint64_t key : split.share) {
                session_->share_pickup(coop::protocol::FlagKey::key64_flag(key));
                LOG_INFO(Core, "coop: flags: one-time pickup {:#x} is shared from now on", key);
            }
            for (const std::uint64_t key : split.not_listed) {
                LOG_INFO(Core,
                         "coop: flags: one-time pickup {:#x} is not in our game's 64-bit key list ({} records): not "
                         "shared as a flag; its take goes by the drops channel (row 1180)",
                         key, coop::host::GameFlags::key64_records(*memory).value_or(0));
            }
            pickups_given_ += split.taken;
        }
        // Issue 129 (docs/dungeon.md "Held until the room loads"): a room
        // gimmick's played event, or the Forest Temple corridor, waits while
        // our Link is in that dungeon; written when we are out or loading.
        std::optional<coop::host::HoldFlagStore> hold;
        // Issue 193: the Threads of Time quests, ordered (coop_quests.h).
        std::optional<CoopQuests::Store> quests;
        // The randomizer's one-time shelves (coop_shop_sale.h): their sold counters by the highest value.
        std::optional<CoopShopSale::Store> shop_view;
        // dungeon-sync-b (#75): small keys lent at a lock another player opened
        // stay in our game; the watcher sees the counts without them.
        std::optional<coop::host::LentKeyStore> lent_view;
        // design-rush-no-end-0144 P2 (lent_pouch.hpp): in the Boss Rush hall the item flags show our own pouch from
        // before it; the rush's lent items are never sent, a friend's real find waits until we are out.
        std::optional<coop::host::LentPouchStore> pouch_view;
        if (store) {
            for (const auto& [count, back] : CoopObjects::TakeKeyLends()) {
                if (back) {
                    lent_keys_.give_back(coop::protocol::FlagKey{count, 0});
                } else {
                    lent_keys_.lend(coop::protocol::FlagKey{count, 0});
                }
            }
            // fix-lent-key-kept-at-leave-0153: an ended session's last frame (OnFrameBody) takes every lent key still
            // held out of our game, before the next save keeps it; nothing after it would. A session's first frame
            // does the same for one that ended with no such frame (another Host or Join came right after it).
            const bool all_back = !std::exchange(lent_begun_, true) || stop_;
            for (const std::string& line : all_back ? lent_keys_.give_all_back(*store) : lent_keys_.frame(*store)) {
                LOG_INFO(Core, "coop: {}", line);
            }
            lent_view.emplace(*store, lent_keys_);
            for (const std::string& line : lent_pouch_.frame(
                     *lent_view, view.scene ? std::optional<bool>(CoopKillGate::IsHall(*view.scene)) : std::nullopt)) {
                LOG_INFO(Core, "coop: {}", line);
            }
            pouch_view.emplace(*lent_view, lent_pouch_);
            quests.emplace(
                *pouch_view,
                [&memory](std::uint32_t hash) { return coop::host::GameFlags(*memory).get_enum(hash); },
                [&memory](std::uint32_t hash, std::uint32_t value) {
                    return coop::host::GameFlags::set_enum(*memory, hash, value);
                },
                // row 150: Get_Epona's end waits only while a race against Ingo runs here
                [&memory](std::uint32_t hash) { return coop::host::GameFlags(*memory).get_bool(hash); },
                // row 294: and comes only with the horse, registered here first
                [&memory]() { return EnsureEpona(*memory, "another player won her: Get_Epona's end comes with her"); });
            // Released only after a real load (0.5 s without Link), not on one
            // frame the reader missed; the scene as last read. Timed, not
            // counted in presents: high refresh (Ctrl+U) presents up to 2.75
            // times as many frames (issue 106).
            if (reading) {
                no_link_since_.reset();
            } else if (!no_link_since_) {
                no_link_since_ = view.at;
            }
            if (view.scene) {
                hold_scene_ = *view.scene;
            }
#ifdef COOP_HOOKSHOT
            // fix-owner-deku-blocks-resync-0152: on the title the visit ends, also when the save loads back into
            // the same scene (the room loads again): another player's room results are asked and set anew there.
            // Before, the visit went on through the load, so a result not set before it was never tried again.
            // Once as the title comes: hold_scene_ stays the last scene read, so Visit below begins it again each
            // frame. What that asks before the room is in ends at the save load's end (report.save_load).
            if (!CoopSave::OnTitle()) {
                title_visit_left_ = false;
            } else if (!std::exchange(title_visit_left_, true)) {
                event_result_.Leave();
                live_decider_.Leave();
            }
#endif
            const bool link = !no_link_since_ || view.at - *no_link_since_ < kHoldRelease;
            const std::optional<std::string> scene =
                hold_scene_.empty() ? std::nullopt : std::optional<std::string>(hold_scene_);
            // design-boss-softlocks-0144 P2 (coop_quests.h StepLatch): a shared quest step waits from a dungeon
            // through its end (the load, SageRoom, the next load and arrival event) until our Link stands free.
            {
                CoopQuests::StepLatch::Tick tick;
                if (view.scene) {
                    tick.scene = std::string_view(*view.scene);
                    tick.dungeon = CoopDungeon::IsDungeonScene(*view.scene);
                }
                tick.link = reading.has_value();
                tick.in_event = OurLinkInEvent(reading);
#ifdef COOP_HOOKSHOT
                tick.title = CoopSave::OnTitle();
#endif
                tick.now_ms = SteadyMs();
                if (const auto why = quest_latch_.Frame(tick)) {
                    LOG_INFO(Core, "coop: quests: {} (scene {})", CoopQuests::LatchText(*why),
                             view.scene ? *view.scene : std::string("unread"));
                }
            }
            const bool quest_held = quest_latch_.Holding();
            // Issue 144 (coop_scrub_talk.h): a scrub's destroy flag waits while our
            // Link is in an event (its talk), or the room graph deletes the scrub mid-talk.
            // G1: only an event our Link is in (not another player's replayed here, not the Ocarina).
            if (scrub_talk_on_ && !scrub_near_only_ && scrub_talk_.Frame(OurLinkInEvent(reading),
                                  CoopEvery::NowUs())) {
                LOG_INFO(Core, "coop: dungeon: {}", scrub_talk_.Holding()
                             ? "our Link is in an event: Deku Scrub destroy flags from others wait"
                             : "the event ended: Deku Scrub destroy flags from others go through");
            }
            // Issue 144, second guard: also while our copy of that scrub is near our Link
            // (CoopScrubTalk::Near, from the objects walk), whatever the event flag says.
            const std::uint8_t near = scrub_talk_on_ ? CoopScrubTalk::TheNear().Mask(CoopEvery::NowUs()) : 0;
            if (near != scrub_near_) {
                for (std::size_t g = 0; g < CoopScrubTalk::kGroups; ++g) {
                    const unsigned bit = 1u << g;
                    if ((near & bit) != (scrub_near_ & bit)) {
                        LOG_INFO(Core, "coop: dungeon: scrub near ({}): {}", CoopScrubTalk::GroupName(static_cast<CoopScrubTalk::Group>(g)),
                                 (near & bit) ? "within talking distance of our Link or in our event, its destroy flags from others wait"
                                              : "no longer near our Link nor in our event, its destroy flags from others go through");
                    }
                }
                scrub_near_ = near;
            }
            const CoopScrubTalk::Hold talk = scrub_talk_;
            // A scrub's one-time sale bought by another player waits while that scrub may be in an
            // event of ours (coop_scrub_sale.h): its prefab graph deletes the scrub from the flag.
            // event_running is read here directly: scrub_talk_ is not updated with
            // LICHII_COOP_SCRUB_TALK_HOLD=0 or =near.
            CoopScrubSale::Here sale_here;
            sale_here.in_event = talk.Holding() || OurLinkInEvent(reading);
            sale_here.busy = CoopScrubSale::TheBusy().Mask(CoopEvery::NowUs());
            if (reading && reading->scene) {
                sale_here.known = true;
                sale_here.x = reading->position[0];
                sale_here.y = reading->position[1];
                sale_here.z = reading->position[2];
            }
            const std::string sale_scene = reading && reading->scene ? *reading->scene : std::string();
            const bool sale_on = once_.scrub_sale;
            const bool shop_on = shop_sale_;
            const bool gift_on = once_.gifts;
            const bool seed_on = seed_gifts_;
            CoopShopSale::SeedGiftHere seed_here;  // fix-rando-once-gifts-0152: where a seed's paid flags may land
            std::vector<std::uint32_t> seed_unready;  // CoopQuests::SeedQuestsNotReady
            if (seed_on) {
                coop::host::GameFlags now(*memory);
                // The Treasure Chest Game was won elsewhere (a take or a join's snapshot landed): our prize chest goes,
                // as its own flow does on a win; its game puts the Red Rupee chest there. (Our own win: gone already.)
                const auto won = now.get_bool(CoopShopSale::kTreasureCleared);
                if (won && treasure_won_ == std::optional<bool>(false) && *won) {
                    CoopObjects::TakenForOthers({CoopShopSale::kTreasurePrizeChest});
                    LOG_INFO(Core, "coop: gifts: randomizer: the Treasure Chest Game's prize is paid: a prize chest "
                                   "still here goes, a win pays the Red Rupee from now on");
                }
                if (won) treasure_won_ = won;
                seed_here.in_event = sale_here.in_event;
                seed_here.diving = now.get_bool(CoopShopSale::kDivingPlaying);
                seed_here.bottle_started = now.get_bool(CoopShopSale::kBottleStarted);
                seed_here.bottle_bug_gone = now.get_bool(CoopShopSale::kBottleBugGone);
                seed_here.bottle_cleared = now.get_bool(CoopShopSale::kBottleCleared);
                if (const auto step = now.get_enum(CoopQuests::kTokenQuest)) {
                    seed_here.tokens_complete = *step == CoopQuests::kQuestComplete;
                }
                seed_unready = CoopQuests::SeedQuestsNotReady([&now](std::uint32_t h) { return now.get_enum(h); });
            }
            const bool rewards_on = once_.rewards;
            // Row 98(2): this frame's result hold (coop_event_result.h): a new scene is a new visit; the flags of an
            // event whose result we set here land; a result guard (ours, and the eye switch path's guards, which used
            // to wait for its replay) of a class-asker event not set here and not played waits.
            CoopEventResult::Hold result_hold;
            if (live_events_ && !hold_scene_.empty()) {
                const std::function<bool(const std::string&)> played = [&memory](const std::string& n) {
                    return coop::host::GameFlags(*memory)
                        .get_bool(CoopEventResult::PlayedHash(n))
                        .value_or(false);
                };
                // Our game's value of a placement key (a silver rupee token: the counter's largest missing one waits).
                const std::function<bool(std::uint64_t)> have_key = [&memory](std::uint64_t k) {
                    return coop::host::GameFlags(*memory).get_key64(k).value_or(false);
                };
                event_result_.Visit(hold_scene_, played);
                // p14: a swap the room makes only at its load, by a shared flag (the Shadow Temple's falling floor).
                event_result_.Flags(
                    [&memory](std::string_view n) {
                        return coop::host::GameFlags(*memory).get_bool(coop::protocol::flag_hash(n)).value_or(false);
                    },
                    reading && reading->scene ? std::optional<std::array<float, 3>>(std::array<float, 3>{
                                                    reading->position[0], reading->position[1], reading->position[2]})
                                              : std::nullopt);
                // Row 336: a lock-only event (class live in 0.12.0) whose set is given up lands as it did there.
                // B1 (Dark Link's room): another game's room lock waits at the door until our Link is inside.
                std::optional<CoopEventResult::FightHere> fight;
                std::optional<std::array<float, 3>> link_at;  // fix-lockroom-clear-0152: the nearest asker for a replay
                if (reading && reading->scene) {
                    link_at = std::array<float, 3>{reading->position[0], reading->position[1], reading->position[2]};
                    fight = CoopEventResult::FightHere{
                        {reading->position[0], reading->position[1], reading->position[2]},
                        coop::host::GameFlags(*memory)
                            .get_bool(coop::protocol::flag_hash(CoopEventResult::kFightLock))
                            .value_or(false)};
                }
                result_hold = CoopEventResult::HoldFor(hold_scene_, event_result_.Applied(), played, have_key,
                                                       event_result_.GivenUp(result_held_events_, SteadyMs(),
                                                                             OurLinkInEvent(reading),
                                                                             CoopEventResult::AllDead(hold_scene_),
                                                                             link_at,
                                                                             CoopEventResult::DeadCopiesOf(hold_scene_)),
                                                       fight);
                const std::pair<std::size_t, std::size_t> waits{result_hold.waiting_keys.size(),
                                                                result_hold.waiting.size()};
                if (waits != trigger_wait_logged_) {
                    trigger_wait_logged_ = waits;
                    LOG_INFO(Core, "coop: dungeon: trigger: in {} {} shared keys and {} flags wait (an asker's trigger "
                                   "or result guard; each until our game played its event)",
                             hold_scene_, waits.first, waits.second);
                }
            }
            shop_view.emplace(*quests);
            // Rows 195/204 (CoopStory::GiftHolds): Saria's played flags from others wait while no ocarina is ours.
            std::array<bool, CoopStory::kGiftsMax> gifts_held{};
            {
                coop::host::GameFlags gflags(*memory);
                const auto gifts = CoopStory::Gifts();
                for (std::size_t g = 0; g < gifts.size() && g < CoopStory::kGiftsMax; ++g) {
                    gifts_held[g] = CoopStory::GiftHeld(gifts[g], [&](std::uint32_t h) { return gflags.get_int(h); })
                                        .value_or(false);
                }
            }
            const std::optional<int> our_room = OurDungeonRoom(view);
            const std::function<bool(std::uint32_t)> own_flag = [&memory](std::uint32_t h) {
                return coop::host::GameFlags(*memory).get_bool(h).value_or(false);
            };
            // Another player's turn of a Forest Temple hallway waits only while our Link is in it or in an event
            // (coop_hallway.h TurnWaits).
            const bool hallway_event = OurLinkInEvent(reading);
            const std::optional<CoopHallway::Vec> hallway_at =
                reading ? std::optional<CoopHallway::Vec>(
                              CoopHallway::Vec{reading->position[0], reading->position[1], reading->position[2]})
                        : std::nullopt;
            const bool hallway_world_runs =
                !reading || !reading->in_menu.value_or(false) || reading->menu_world_runs;
            for (const auto& line : CoopHallway::AnswersFrame(hallway_world_runs)) {
                LOG_INFO(Core, "coop: hallway: {}", line);
            }
            if (scene && *scene == CoopHallway::kScene) {
                coop::host::GameFlags flags(*memory);
                for (const auto& line : hallway_turns_.Frame(
                         {.scene = *scene, .at = hallway_at, .in_event = hallway_event},
                         {flags.get_bool(CoopHallway::kTurnFlags[0]), flags.get_bool(CoopHallway::kTurnFlags[1])})) {
                    LOG_INFO(Core, "coop: hallway: {}", line);
                }
            } else {
                hallway_turns_ = {};
            }
            hold.emplace(*shop_view, [link, scene, talk, near, sale_here, sale_scene, sale_on, shop_on, gift_on,
                                   seed_on, seed_here, seed_unready, rewards_on, result_hold, gifts_held, quest_held,
                                   our_room, own_flag, hallway_at, hallway_event](coop::protocol::FlagKey key) {
                if (key.kind == coop::protocol::FlagKeyKind::key64) {
                    // Row 98(2) trigger guards: a shared key that would raise our asker's trigger (a silver rupee
                    // counter's key, its last token, an ice block) waits until our game has played the event.
                    return link && scene && result_hold.WaitsKey(key.key);
                }
                if (key.kind != coop::protocol::FlagKeyKind::named || key.index != 0) {
                    return false;
                }
                if (CoopStory::On() && CoopStory::GiftHolds(key.hash, gifts_held)) {
                    return true;  // rows 195/204: a gift scene played elsewhere lands once its item is ours
                }
                // Row 275: the event hold only in the scrubs' own scene; the near guard is about a scrub loaded here.
                if (CoopScrubTalk::HoldsIn(talk, scene ? std::optional<std::string_view>(*scene) : std::nullopt,
                                           key.hash) ||
                    CoopScrubTalk::NearHolds(near, key.hash)) {
                    return true;
                }
                if (shop_on && CoopShopSale::Waits(key.hash, sale_here.in_event)) {
                    return true;  // a shelf another player sold out waits while our shop talk runs
                }
                if (gift_on && CoopShopSale::GiftWaits(key.hash, sale_here.in_event)) {
                    return true;  // a one-time gift another player got waits while our event runs (kOnceGifts)
                }
                if (seed_on && (CoopShopSale::SeedGiftWaits(key.hash, seed_here) ||
                                CoopShopSale::SeedMarkWaits(key.hash, seed_here.in_event) ||
                                (seed_here.in_event && CoopQuests::IsSeedQuest(key.hash)) ||
                                std::find(seed_unready.begin(), seed_unready.end(), key.hash) != seed_unready.end())) {
                    return true;  // a seed's prize another player got waits (kSeedGifts, kSeedMarks, SeedQuests)
                }
                if (rewards_on && coop::host::rewards::waits(key.hash, sale_here.in_event)) {
                    return true;  // bombchu bowling's clears: our own prize is paid and counted first
                }
                if (sale_on) {
                    CoopScrubSale::Here here = sale_here;
                    here.scene = sale_scene;
                    if (CoopScrubSale::Waits(key.hash, here)) {
                        return true;
                    }
                }
                if (CoopQuests::Find(key.hash) != nullptr) {
                    // P2: asked before the Link/scene check, which let a step go in any load (the Water pad's
                    // white screen): only the latch decides.
                    return quest_held;
                }
                if (!link || !scene) {
                    return false;
                }
                if (result_hold.Releases(key.hash)) {
                    return false;  // row 98(2): our result of its event is set here
                }
                if (result_hold.Waits(key.hash)) {
                    return true;  // row 98(2): it would delete our asker before our result is set
                }
                if (const auto hallway = CoopHallway::HallwayOfFlag(key.hash)) {
                    return CoopHallway::TurnWaits(*hallway,
                                                  {.scene = *scene, .at = hallway_at, .in_event = hallway_event});
                }
                return CoopDungeon::HoldsHere(key.hash, *scene, our_room, own_flag);
            });
        }
        session_->set_typing(g_typing.load(std::memory_order_relaxed));  // SetTyping (row 341)
        // fix-own-save-host-flags-0153: a guest that joined with a file loaded still plays its own file (coop_own_file.h).
        bool own_file = false;
        if (memory) {  // docs/flags.md, "Saves": no scene for a while is the title screen
            const bool scene_reads = coop::host::PlayerReader(*memory).read_scene().has_value();
            session_->set_scene_readable(scene_reads);
            // Our double defence, told to the others (design-race-hearts-dd). Only while the scene reads: at the
            // title or in a load the flag may read false and would clear what we said.
            CoopHud::SetOwnDefence(scene_reads
                                       ? coop::host::GameFlags(*memory).get_bool(CoopHudHearts::kDefenceUpHash)
                                       : std::nullopt);
        }
#ifdef COOP_HOOKSHOT
        // The title's menu up: a guest's load through it is a save load (player report #96, docs/flags.md "Saves").
        // fix-stuck-load-title-subscreen-0144: a page of the title (Options) is the title too: its own scene's Link
        // is never sampled for the others nor taken as play (CoopSave::OnTitle).
        // (read once a frame: the own-file hold below ends only in a frame the watcher takes as the title too)
        const bool on_title = CoopSave::OnTitle();
        session_->set_title_up(on_title);
        // Patch 0024: every save the game loads, from its own load nodes (docs/flags.md, "A load window").
        session_->set_native_save_loads(CoopSave::NativeSaveLoads());
        // design-rogue-core P1d: a Trial of Courage run keeps flags local, from before the trip to the title until
        // the story save's load is over (CoopRogue::FlagsLocal).
        const bool run_flags = CoopRogue::FlagsLocal();
        if (CoopOwnFile::Hold& own = CoopOwnFile::TheHold(); own.Waiting() || own_file_told_) {
            const bool connected = session_->with_client(
                [](coop::net::Client& c) { return c.state() == coop::net::State::connected; });
            own_file = own.Frame({.connected = connected,
                                  .on_title = on_title,
                                  .race = CoopRaceMode::InForce(),
                                  .run = run_flags});
            if (own_file != own_file_told_) {
                own_file_told_ = own_file;
                session_->with_client([&](coop::net::Client& c) { c.set_own_file(own_file); });
                LOG_INFO(Core, "coop: save: {}",
                         own_file ? "the file being played is this player's own, not the session's: nothing of the "
                                    "group is written into it and nothing of it is sent, until the title"
                                  : "the player's own file is not played in this session any more (the title, race "
                                    "mode or a run): shared as usual");
            }
        }
        session_->set_run(run_flags || own_file);
        NoteSavedFightsLoad();  // rows 1949, A256: a step this save holds is put right (CatchUpQuests)
        if (const auto loads = CoopSave::TakeGameSaveLoads(); loads.starts != 0 || loads.loads != 0) {
            lent_keys_.save_load();  // a session that ends before the report below takes no key from this save
            if (loads.starts != 0) {
                session_->note_save_load_start();
                lent_pouch_.forget();  // design-rush-no-end-0144 P2 (as at the load's end below)
                load_mend_.save_load_started();  // the save decides which items are new (before its reverts below)
                if (const auto why = quest_latch_.Reset()) {
                    LOG_INFO(Core, "coop: quests: {}", CoopQuests::LatchText(*why));
                }
            }
            if (loads.loads != 0) {
                // fix-boss-retry-cannot-exit-0152: until the save's quests were read and a step out of place was moved
                // (coop_saved_fights.h), the game's no-escape request waits (CoopBossBeaten::RefuseNoEscape).
                if (sharing_ && CoopStory::On()) CoopBossBeaten::ArmLoadCheck(CoopEvery::NowUs());
                // Row 360: the host's own load of a save of its playthrough keeps the group's progress.
                // (A guest's answer is not used: FlagWatcher::decide_keep is the host's.)
                session_->note_save_loaded(loads.retry,
                                           loads.retry ? std::nullopt : CoopSave::LoadedSlotSamePlay());
                CoopBoss::OwnSaveLoaded();  // (each load: the report below names one a load window)
            }
            LOG_INFO(Core, "coop: save: the game {}",
                     loads.loads == 0 ? "starts loading a save (its own load node)"
                     : loads.retry    ? "loaded a save: Game Over's Try Again (its own load nodes): the group's "
                                        "progress stays"
                                      : "loaded a save (its own load nodes)");
        }
        CoopFrameTop::Here("flags-read-and-reading");  // fix-283: the part that just ran (coop_frame_top.h)
        // The game's own flag writes since the last frame (the applier's wrap, coop_flag_native.h): the watcher
        // reads those flags, not the whole list.
        CoopFlagNative::Feed(*session_, reading && reading->scene ? std::string_view(*reading->scene)
                                                                  : std::string_view{});
        LogFlagEvents();
        LogFlagCensus();
#endif
        LogFlagTraffic();
        if (auto color = TakeColor()) {  // the pause menu's look (hookshot/src/coop_look.h)
            session_->set_color(*color);
        }
        const auto report = session_->frame(reading, hold ? &*hold : nullptr);
        {  // puppet-smooth-405-2: our game's stalls (a frame older than 2 frames at a present), every 5 s if any
            static std::uint64_t stall_log_ms = 0;
            const std::uint64_t now_ms = SteadyMs();
            if (now_ms - std::min(now_ms, stall_log_ms) >= 5000) {
                stall_log_ms = now_ms;
                const auto stalls = session_->take_stall_counts();
                if (stalls.joined + stalls.stopped != 0) {
                    LOG_INFO(Core,
                             "coop: sampler: {} stalls in 5 s: {} joined (no still sample), {} stopped (a still "
                             "sample, over {} ms); longest {:.1f} ms",
                             stalls.joined + stalls.stopped, stalls.joined, stalls.stopped,
                             coop::host::kStillStallUs / 1000, static_cast<double>(stalls.longest_us) / 1000.0);
                }
            }
        }
        CoopFrameTop::Here("flag-events");  // fix-283: the part that just ran (coop_frame_top.h)
        CoopMapRefresh::TheRefresher().SetInPlay(reading.has_value(), SteadyMs());  // rows 63/76: no refresh off play (session)
        CoopLifeGauge::TheRefresher().SetInPlay(reading.has_value());  // row 238: nor of the HUD gauges
        if (memory) {  // minimap-b: the current dungeon's map or compass going 1 -> 0, logged with its context
            WatchMapDrops(*memory, reading.has_value(),
                          reading ? reading->scene : coop::host::PlayerReader(*memory).read_scene(),
                          reading ? std::optional(reading->position) : std::nullopt);
        }
        if (memory) {  // split screen: each extra local player is a player of the session (coop_local_net.h)
            CoopLocalNet::Online(
                *memory, reading, report.connected, report.server_now_us,
                [this](const coop::protocol::Message& m) {
                    return session_->with_client([&m](coop::net::Client& client) { return client.send(m); });
                },
                [](const std::string& line) { LOG_INFO(Core, "coop: {}", line); });
        }
        if (quests) {
            for (const auto& r : quests->take_raised()) {
                LOG_INFO(Core, "coop: quests: {} {} -> {} (shared Threads of Time; issue 193)", r.quest,
                         r.from, r.to);
            }
        }
        CoopFrameTop::Here("map-localnet-quests");  // fix-396: the part that just ran (coop_frame_top.h)
        // Issue 106, LICHII_COOP_DEBUG_SAMPLES=1: samples sent a second (at most
        // about 60, with high refresh too) and presents a second.
        if (debug_samples_) {
            ++presents_;
            const std::uint64_t now_us = CoopEvery::NowUs();
            if (samples_log_.Due(now_us)) {
                const std::uint32_t seq = session_->next_sample_sequence();
                if (samples_log_at_ != 0 && now_us > samples_log_at_) {
                    const double seconds = static_cast<double>(now_us - samples_log_at_) / 1e6;
                    LOG_INFO(Core, "coop: samples: {:.1f} sent/s, {:.1f} presents/s",
                             static_cast<double>(seq - samples_seq_) / seconds,
                             static_cast<double>(presents_) / seconds);
                }
                samples_seq_ = seq;
                samples_log_at_ = now_us;
                presents_ = 0;
            }
        }
        {   // deku-sync-fix: what our game asked before the title or this co-op session is not ours now
            const bool scene_loaded = view.scene.has_value();
            const bool title = start_source_.NoScene(scene_loaded);
            if (story_source_.NoScene(scene_loaded) || title) {
                LOG_INFO(Core, "coop: live events: the title: the game's earlier event requests are forgotten");
                dungeon_kept_.Clear();  // fix-event-start-lost-0143: nor are its starts kept
                story_kept_.Clear();
            }
            if (sources_reset_.exchange(false)) {
                start_source_.Reset();
                story_source_.Reset();
                LOG_INFO(Core, "coop: live events: a new co-op session: the game's earlier event requests are forgotten");
            }
        }
        if (report.save_load) {
            LOG_INFO(Core, "coop: flags: save load seen ({} flags back, {} frames without a scene; {})",
                     report.save_load_flags, report.save_load_frames,
                     report.save_load_native ? "the game's own load nodes" : "the old signs");
            if (report.save_load_kept) {
                LOG_INFO(Core, "coop: flags: we loaded a save behind the group mid-session: the group's progress "
                               "goes back into our game, nothing of it is reset (row 360)");
            }
            CoopTime::SaveLoaded(report.server_now_us);  // issue 159
            // fix-owner-deku-blocks-resync-0152: the save is in, its room loads again: a new visit, also in the same
            // scene. From the title: what was asked there, at our Link's old place, counts for nothing. Game Over's
            // Try Again comes here with no title between.
            event_result_.Leave();
            live_decider_.Leave();
            CoopSceneHold::TheBook().Loaded();
            if (!report.save_load_native) CoopBoss::OwnSaveLoaded();  // (the game's own load nodes: above)
            // (not Try Again or a kept load: no FLAG_RESET follows those)
            if (report.hosting && !report.save_load_retry && !report.save_load_kept) CoopBoss::OwnLoadIn();
            if (report.hosting) heart_check_.Arm();  // rows 514/515: our own load (Try Again too): check again
            // Row 63: a loaded race save gets our race back, then keeps it. Another save (the player's own, still
            // in the game at the title) is never read into the race.
            race_loaded_ = CoopSave::PlaysRaceSave() ? CoopGoldMode::RaceId() : std::string();
            race_put_tries_ = kRacePutTries;
            // design-join-host-items-0143: the co-op slot written with the game id is the one played from now on.
            CoopOwnRecord::OnLoadEnd(CoopSave::FolderNow());
            lent_keys_.forget();  // dungeon-sync-b: the save has its own key counts
            lent_pouch_.forget();  // design-rush-no-end-0144 P2: a save loaded inside the hall may hold its lent pouch
            start_source_.Reset();  // deku-sync-fix: what the game asked before the load is not ours now
            story_source_.Reset();
            dungeon_kept_.Clear();  // fix-event-start-lost-0143: a start kept from before the load is not ours now
            story_kept_.Clear();
            coop::host::map_drop_log().game_reset("save load seen (" + std::to_string(report.save_load_flags) +
                                                  " flags back)");
        }
        CoopFrameTop::Here("samples-and-save-load");  // fix-396: the part that just ran (coop_frame_top.h)
        // deku-dungeon-2 (DUNGEON_EVENT, issues 176 and 196): a gimmick event
        // our game starts goes out at once, and another player's start is
        // offered like a held flag, so the event runs in both games together
        // instead of here only after their cutscene ended.
        if (hold && live_events_) {
            std::vector<coop::protocol::DungeonEvent> got;
            {
                std::lock_guard lock(dungeon_events_mutex_);
                got.swap(dungeon_events_in_);
                LogDrained(dungeon_drops_, "dungeon", "starts");
            }
            for (const auto& e : got) {
                // design-census-ship-0152: a ride's start is no played event of ours: never the live decider's.
                if (const auto* ride = CoopRideStart::RideOf(e.scene, e.name)) {
                    RemoteRide(*ride, e, view, memory);
                    continue;
                }
                if (e.scene == hold_scene_ &&
                    CoopDungeon::HeldIn(CoopEventResult::PlayedHash(e.name))) {
                    LOG_INFO(Core, "coop: dungeon: player {} started the event {} in this scene", e.player_number,
                             e.name);
                    live_decider_.Started(e.name, e.scene);
                }
            }
            OurRide(view, memory);  // design-census-ship-0152: our own ship left: said once
            const bool running_now = reading && reading->event_running.value_or(false);
            if (memory && !hold_scene_.empty()) {
                // Only the held gimmick events (their result comes no other way);
                // the ones whose room flags already carry the result (the
                // basement water, the torch room) would only add a cutscene.
                std::vector<std::string_view> names;
                for (const std::string_view e : CoopLiveEvents::EventsIn(hold_scene_)) {
                    if (CoopDungeon::HeldIn(CoopEventResult::PlayedHash(e))) {
                        names.push_back(e);
                    }
                }
                // Our own start: on Hookshot the game's own request names it (the world hook's wrap); the search
                // of the event session is the emulator's way, and Hookshot's net.
                auto& requests = CoopLiveEvents::TheGameRequests();
                const bool by_request = requests.Live();
                start_source_.Scene(hold_scene_);
                const auto found = start_source_.Frame(
                    by_request ? CoopLiveEvents::RequestedOf(requests.Since(start_cursor_), names) : std::nullopt,
                    by_request, running_now,
                    [&] { return CoopLiveEvents::FindRunningEvent(&ReadGuest, &*memory, base_, names); });
                LogScanOnly(start_source_, start_scan_only_, "dungeon");
                if (found) {
                    live_decider_.Ours(*found, hold_scene_);
                    coop::protocol::DungeonEvent e;
                    e.scene = hold_scene_;
                    e.name = *found;
                    bool sent = false;
                    bool keep = false;
                    session_->with_client([&](coop::net::Client& c) {
                        sent = c.send(coop::protocol::Message{e});
                        if (sent) {
                            LOG_INFO(Core, "coop: dungeon: our game started the event {}: sent to the others", *found);
                            return 0;
                        }
                        const auto v = NotSentOf(c);  // fix-event-start-not-kept-0144: why, and kept if it passes
                        keep = v.keep;
                        if (v.warn) {
                            LOG_WARNING(Core, "coop: dungeon: our game started the event {}: {}", *found, v.text);
                        } else {
                            LOG_INFO(Core, "coop: dungeon: our game started the event {}: {}", *found, v.text);
                        }
                        return 0;
                    });
                    if (keep) {  // fix-event-start-lost-0143 (race mode: send() is true, nothing kept)
                        dungeon_kept_.Keep(hold_scene_, *found, CoopEvery::NowUs(), running_now);
                    }
                }
            }
            // fix-event-start-lost-0143: a start of ours not sent (a short reconnect) goes out once we are back, only
            // while its event still runs in this scene and for at most CoopEventKeep::kMaxAgeUs.
            SendKept(dungeon_kept_, view.scene.value_or(std::string()), running_now, "dungeon", "event",
                     [](const std::string&) {});
        }
        if (!(hold && live_events_)) {
            std::lock_guard lock(dungeon_events_mutex_);
            dungeon_events_in_.clear();  // nothing takes them now: none applied late
            LogDrained(dungeon_drops_, "dungeon", "starts");
            dungeon_kept_.Clear();  // fix-event-start-lost-0143: no hold (co-op idle, solo): nothing of ours waits
            result_held_events_.clear();  // co-op idle or no hold: nothing of others waits (row 336 clock stops)
            (void)ride_decider_.Local(std::nullopt, 0);  // not read now: no start of ours said late
        }
        CoopFrameTop::Here("dungeon-event-starts");  // fix-396: the part that just ran (coop_frame_top.h)
        if (shared_scenes_) {
            SharedScenes(view, reading, memory, report.server_now_us);
        }
        CoopFrameTop::Here("shared-scenes");  // fix-396: the part that just ran (coop_frame_top.h)
        // Boss cutscenes (coop_boss_scenes.h): another player's boss intro or
        // death, asked of our game by name, as a story cutscene's.
        if (live_events_) {
            for (auto& name : CoopBoss::TakeWantedEvents()) {
                std::lock_guard lock(live_mutex_);
                live_requester_.Want(std::move(name), view.scene.value_or(std::string()), CoopEvery::NowUs(),
                                     CoopBossScenes::Director::kJoinUs);
            }
            // fix-ganon-p2-starter-0144 P1: Ganon's settings through our own body's performer (their flows wait on
            // the starter's anchor: by name alone the follower stayed black).
            for (auto& [name, body] : CoopBoss::TakeBodyAsks()) {
                std::lock_guard lock(live_mutex_);
                live_requester_.WantByBody(std::move(name), view.scene.value_or(std::string()), CoopEvery::NowUs(),
                                           CoopBossScenes::Director::kJoinUs, std::move(body));
            }
            // fix-held-intro-asker-0153: a boss's appear setting through the room's asker, as the room asks it (by name
            // alone it has no starter: Phantom Ganon's intro never came and the screen stayed black).
            for (auto& [name, place] : CoopBoss::TakeAskerAsks()) {
                std::lock_guard lock(live_mutex_);
                live_requester_.WantByAsker(std::move(name), view.scene.value_or(std::string()), CoopEvery::NowUs(),
                                            CoopBossScenes::Director::kJoinUs, place);
            }
            // design-boss-door-entry-0142: the boss door's own event, ours alone, with its starter linked.
            for (auto& [name, starter] : CoopBoss::TakeDoorAsks()) {
                std::lock_guard lock(live_mutex_);
                live_requester_.WantOwn(std::move(name), view.scene.value_or(std::string()), CoopEvery::NowUs(),
                                        CoopBossDoor::kAnswerUs, starter);
            }
            // build-rush-end-p1-0144: a boss rush stage's end our game did not ask itself (coop_rush_end.h).
            for (auto& name : CoopBoss::TakeRushEndAsks()) {
                std::lock_guard lock(live_mutex_);
                live_requester_.WantOwn(std::move(name), view.scene.value_or(std::string()), CoopEvery::NowUs(),
                                        CoopRushEnd::kMaxAgeUs, 0);
            }
        }
        // review-p11-interactions: a gimmick or story event still waiting in
        // the requester is dropped when we left its scene, when it waited too
        // long (story cutscenes: kJoinUs) or when our game has it played.
        // cutscene-bleed (#251): a start decided in a dungeon room waits (not asked) while our Link is clearly in
        // another room (it waited behind the door we walked through) and is asked once our Link is back in it.
        // #197: none is asked while our teleport is under way (Pause); they are kept for after the trip.
        if (live_events_) {
            const bool underway = CoopTeleport::Underway();  // its own event_mutex, taken before live_mutex_
            std::lock_guard lock(live_mutex_);
            live_requester_.Pause(underway);
        }
        if (live_events_ && memory) {
            std::lock_guard lock(live_mutex_);
            live_requester_.Expire(view.scene.value_or(std::string()), CoopEvery::NowUs(),
                                   [&](const std::string& n) {
                                       const auto* held = CoopSceneHold::RowOf(n);  // its areas' flag instead
                                       return coop::host::GameFlags(*memory)
                                           .get_bool(held ? held->done : CoopEventResult::PlayedHash(n))
                                           .value_or(false);
                                   },
                                   [&](int room) { return OurLinkAwayFrom(view, room); });
        }
        // guest-black-0153: body asks the requester dropped (just above, or in its Step): the director takes the death
        // flow alone. In the same frame as Expire: the director holds the beaten set from here (DeathMayRun).
        if (live_events_) {
            std::vector<std::string> lost;
            {
                std::lock_guard lock(live_mutex_);
                lost = live_requester_.TakeLost();
            }
            for (const auto& name : lost) CoopBoss::AskLost(name);
        }
        if (live_events_ && eye_switch_on_) {  // deku-switches: a switch that found nothing goes the old way
            // deku-ladder: also dropped once our game has it played (our own asker ran it): the eye is never set again.
            std::function<bool(const std::string&)> played;
            if (memory) {
                played = [&](const std::string& n) {
                    return coop::host::GameFlags(*memory)
                        .get_bool(CoopEventResult::PlayedHash(n))
                        .value_or(false);
                };
            }
            eye_switch_.Expire(view.scene.value_or(std::string()), played);
            for (auto& [event, scene] : eye_switch_.TakeFallbacks()) {
                std::lock_guard lock(live_mutex_);
                live_requester_.WantFromRoom(std::move(event), std::move(scene), OurDungeonRoom(view));
            }
        }
        // Issue 129: a held gimmick event is started here too when our Link is
        // near the place that asks for it, so its result happens live
        // (coop_live_events.h; off with LICHII_COOP_LIVE_EVENTS=0).
        if (hold && live_events_) {
            std::vector<std::string> held_events;
            for (const auto& k : hold->held_keys()) {
                if (const auto e = CoopDungeon::EventOf(k.hash); !e.empty()) {
                    held_events.emplace_back(e);
                }
            }
            result_held_events_ = held_events;
            const bool running = reading && reading->event_running.value_or(false);
            std::optional<std::array<float, 3>> link;
            if (view.position) {
                link = std::array<float, 3>{(*view.position)[0], (*view.position)[1], (*view.position)[2]};
            }
            // Never for a place in another room than ours: not loaded here.
            const CoopLiveEvents::RoomOf room_of = [&](const std::array<float, 3>& at) -> std::optional<int> {
                const auto guess = DungeonRooms().Nearest(hold_scene_, at);
                return guess ? std::optional<int>(guess->room) : std::nullopt;
            };
            if (const auto name = live_decider_.Next(held_events, hold_scene_, running, link, &room_of)) {
                // Row 98(2) (owner 07:40 UTC 2026-11-17): RESULT only, never a replay here (a replay binds our Link:
                // "movement stuck"). The old replay ways (the eye switch's plug, the requester's WantFromRoom) are
                // not asked for a held gimmick event any more; story scenes keep theirs (SharedScenes).
                // Owner 06:06 UTC 2026-12-15 (option A): a room locked until all its enemies are dead runs its own
                // clear here (its kills land, our asker asks it), so its locks open live as in solo.
                if (CoopEventResult::IsEnemyClear(*name)) {
                    LOG_INFO(Core, "coop: dungeon: result: {}: another player cleared the room: our room plays its own "
                                   "clear (its kills land here; no result set)", *name);
                } else if (event_result_.Want(*name, hold_scene_, link)) {
                    LOG_INFO(Core, "coop: dungeon: result: {}: another player played it: setting our asker's result "
                             "here (no replay)", *name);
                } else {
                    LOG_INFO(Core, "coop: dungeon: result: {}: another player played it: its result comes by the "
                             "shared flags (no asker output to set)", *name);
                }
            }
        }
        // Issue 194 (fix-194-asker-repulse): another player's later press of a timed switch whose asker survived our
        // result (coop_switch_share.h Repulse): our asker's outputs go 0 then 1 again, so our room moves with it.
        for (const auto& r : CoopSwitchShare::TheSharer().TakeRepulses()) {
            if (!live_events_ || r.scene != hold_scene_) continue;
            std::optional<std::array<float, 3>> link;
            if (view.position) {
                link = std::array<float, 3>{(*view.position)[0], (*view.position)[1], (*view.position)[2]};
            }
            if (event_result_.Repulse(r.event, hold_scene_, link)) {
                LOG_INFO(Core, "coop: dungeon: result: {}: player {}'s later press: our asker's result again (re-pulse, "
                         "no replay)", r.event, r.by);
            } else {
                LOG_INFO(Core, "coop: dungeon: result: {}: player {}'s press: no result of ours set this visit yet "
                         "(its played flag sets it, no re-pulse)", r.event, r.by);
            }
        }
        // The scrub flags of issue 144 and the scrubs' one-time sales have their own log lines.
        const bool gimmick_held =
            hold && std::any_of(hold->held_keys().begin(), hold->held_keys().end(), [](const coop::protocol::FlagKey& k) {
                return !CoopScrubTalk::IsTalkFlag(k.hash) && !CoopScrubSale::IsSaleFlag(k.hash);
            });
        if (hold) {
            std::uint32_t sale = 0;
            for (const auto& k : hold->held_keys()) {
                if (CoopScrubSale::IsSaleFlag(k.hash)) sale = k.hash;
            }
            if (sale != sale_held_logged_) {
                if (sale != 0) {
                    LOG_INFO(Core, "coop: scrubs: {} was bought by another player: waits while we are near it or in an event",
                             CoopScrubSale::Find(sale)->what);
                } else {
                    LOG_INFO(Core, "coop: scrubs: a one-time sale from another player goes through");
                }
                sale_held_logged_ = sale;
            }
        }
        if (hold) {  // B1: another game's Dark Link room lock waits at our door (CoopEventResult::kFightLock)
            const auto lock = coop::protocol::flag_hash(CoopEventResult::kFightLock);
            const bool door = std::any_of(hold->held_keys().begin(), hold->held_keys().end(),
                                          [lock](const coop::protocol::FlagKey& k) { return k.hash == lock; });
            if (door && !fight_door_logged_) {
                LOG_INFO(Core, "coop: dungeon: Dark Link's room: another player began the fight: our door stays open "
                               "until we are in");
            }
            fight_door_logged_ = door;
        }
        if (hold && gimmick_held != holding_logged_) {
            holding_logged_ = gimmick_held;
            LOG_INFO(Core, "coop: dungeon: {}", holding_logged_
                         ? "room gimmick flags from another player held until we leave this dungeon or load"
                         : "no room gimmick flags held");
        }
        if (map_refresh_) {  // another player's map, compass, boss key or floors (also the join snapshot, a reset)
            // (rows 363 / 360: each item and value once a window, CoopMapRefresh::Refresher; a value traded back
            // and forth between the games blinked the map with its paper sound in a loop)
            for (const auto& r : report.received) {
                if (coop::host::is_hud_dungeon_item(r.key)) {
                    CoopMapRefresh::TheRefresher().Want(SteadyMs(), r.key.hash, r.after.value);
                }
            }
        }
        // Row 73 phase 2: a locked door's open Bool from another game (live, join, a host save load) opens a lock
        // our game has loaded already (it reads the Bool only at its room's load): a key is lent at it.
        for (const auto& r : report.received) {
            if (r.key.kind == coop::protocol::FlagKeyKind::named && r.key.index == 0) {
                CoopObjects::LockDoorFlagReceived(r.key.hash, r.before.value, r.after.value, r.from);
            }
        }
        // Chat notices (docs/setup.md): what another player's change gave us.
        if (notify_ && !report.received.empty()) {
            std::uint8_t self = 0;
            std::vector<std::pair<std::uint8_t, std::string>> names;
            session_->with_client([&](coop::net::Client& c) {
                self = c.player_number();
                for (const auto& p : c.players()) {
                    names.emplace_back(p.number, p.nickname);
                }
                return 0;
            });
            notifier_.SetNames(std::move(names));
            for (auto& line : notifier_.Take(report.received, self, SteadyMs())) {
                LOG_INFO(Core, "coop: notice: {}", line);
                chat_.Add(std::move(line), true);
            }
        }
        // Rows 106/107: the two states in which our game sends none of its own flag changes, made visible.
        if (report.hold_timeout) {
            const coop::host::FlagStats fs = session_->flag_stats();
            LOG_WARNING(Core, "coop: flags: the host's progress (join snapshot) did not finish arriving in {} s: "
                              "dropped, our changes are sent again ({} timeouts, {} bad snapshots this session)",
                        coop::host::FlagWatcher::kHoldMaxFrames / 60, fs.hold_timeouts, fs.bad_snapshots);
            if (!hold_timeout_told_) {
                hold_timeout_told_ = true;
                std::string line = "The host's progress did not finish arriving. If keys or dungeon items look "
                                   "wrong, use Resync from host on the Multiplayer tab's Your game page.";
                LOG_INFO(Core, "coop: notice: {}", line);
                chat_.Add(std::move(line), true);
            }
        }
#ifdef COOP_HOOKSHOT
        const bool window_title = CoopSave::OnTitle();   // (a page of the title, Options, too)
#else
        const bool window_title = false;
#endif
        switch (long_window_.Frame(report.window_for, g_new_file_opening.load(), window_title)) {
        case CoopStuckLoad::WindowLine::none:
            break;
        case CoopStuckLoad::WindowLine::title:
            LOG_INFO(Core, "coop: flags: the title screen is up ({} s of this load window so far): our own flag changes "
                           "are sent once Link is in the world",
                     report.window_for / 60);
            break;
        case CoopStuckLoad::WindowLine::opening:
            LOG_INFO(Core, "coop: flags: a new file's opening is playing ({} s so far): our own flag changes are sent "
                           "once Link is in the world",
                     report.window_for / 60);
            break;
        case CoopStuckLoad::WindowLine::warn: {
            // Row 645: the line names what holds the window (FlagWatcher::window_hold), not this frame's Link read:
            // a window whose hold (no Link of ours, e.g. a long cutscene) ran almost a minute reaches the minute in
            // its settle frames, Link read and our changes already sent again.
            using Hold = coop::host::FlagWatcher::WindowHold;
            const auto why = [](Hold hold) -> const char* {
                switch (hold) {
                case Hold::no_link:
                    return "no Link of ours read: a load, or a cutscene that takes our Link away";
                case Hold::title:
                    return "the title menu up";
                case Hold::save_load:
                    return "the game's own save load: its load node started, the save is not in yet";
                default:
                    return "nothing";
                }
            };
            // Row 1716: what decides a long window next time: how much of it truly held our changes (a window of short
            // reader misses holds a few frames in many stretches, our changes sent between them), the reader's
            // misses since the last line and the step the last failed at, and the scene last read.
            const std::string held = fmt::format(
                "held {:.1f} s of it in {} stretch(es), {} s of it at the title; reader misses since the last line {} (last at: {}); scene {}",
                static_cast<double>(report.window_held_frames) / 60.0, report.window_stretches,
                long_window_.TitleFrames() / 60, read_misses_,
                read_miss_step_ != nullptr ? read_miss_step_ : "none", hold_scene_.empty() ? "unread" : hold_scene_);
            read_misses_ = 0;
            if (report.window_hold == Hold::settle) {
                LOG_INFO(Core, "coop: flags: a load window open for {} s: its hold of our own flag changes ended {} s "
                               "in ({}); our Link is read, they are sent now ({})",
                         report.window_for / 60, report.window_held_for / 60, why(report.window_held_by), held);
            } else {
                LOG_WARNING(Core, "coop: flags: a load window open for {} s (held by {}; title menu up: {}): our own "
                                  "flag changes are not sent while it lasts ({})",
                            report.window_for / 60, why(report.window_hold), window_title ? "yes" : "no", held);
            }
            break;
        }
        }
        for (const auto& line : report.heal_lines) LOG_INFO(Core, "{}", line);  // design-flag-heal-0142
        for (const auto& line : report.progress_lines) LOG_INFO(Core, "coop: {}", line);  // design-progress-loss-0152
        if (const coop::host::FlagStats fs = session_->flag_stats(); fs.away_given != away_told_) {
            away_told_ = fs.away_given;  // rca-trial-outsider-flags-0144: once per way home (0 again: a new session)
            if (fs.away_given != 0) {
                LOG_INFO(Core, "coop: flags: back from the run: {} group change(s) taken ({} exact, {} counts)",
                         fs.away_entries, fs.away_exact, fs.away_counts);
            }
        }
        if (report.host_reset) {
            // docs/flags.md, "Saves": the host loaded a save. Session-wide state
            // kept outside the flags is dropped here (each owner adds its clear:
            // locked doors' kept breaks, the kills-late dead list, ...).
            LOG_INFO(Core, "coop: flags: the host loaded a save: the group follows it");
            CoopObjects::ForgetKeptBreaks();  // locked doors' kept breaks (docs/dungeon.md)
            CoopBoss::ForgetFights(!report.hosting);  // bosses beaten after that save fight again (player report #52)
            boss_beaten_.HostReset(CoopQuests::On());  // row 138 (4): a boss alive in that save, its own Bools back
            lent_keys_.forget();              // the host's save has its own key counts
        }
        // Row 360: a kept load (a save behind the group mid-session) keeps the group's state as Try Again does.
        const bool group_kept = report.save_load_retry || report.save_load_kept;
        if (report.hosting && (report.host_reset || report.save_load) && !group_kept) {
            // Row 159: our own save load (not Game Over's Try Again): which bosses it holds alive goes to the
            // guests once our game reads the quests again (BOSS_ALIVE, after the FLAG_RESET). Also with no flag
            // changed: a boss whose quest is each game's own changes no shared flag.
            boss_alive_.Arm();
            // Row 159 (dungeon-sweep-0118-2): our own save decides, from the moment it is in. The FLAG_RESET (and
            // ForgetFights' clear of the record) comes only when the load window ends, after the new scene is read:
            // in between Apply gave our game the group's beaten set, so the host's save took a boss the group beat
            // after it (Gohma's Bools written into the host, then its quest put the boss back: the warp and Gohma).
            // Not Game Over's Try Again: the group's values come back then, the record with them.
            if (CoopBossBeaten::OwnLoadClears(report.hosting, report.save_load, group_kept)) {
                CoopBossBeaten::TheRecord().Clear();
                LOG_INFO(Core, "coop: boss: our own save load (host): bosses the group beat this session are not "
                               "given to it (the save decides)");
            }
        }
        CoopFrameTop::Here("live-events-and-holds");  // fix-396: the part that just ran (coop_frame_top.h)
        // Issue 167: the host's save for the guests (coop_save.h): a guest asks
        // once, the host sends its newest save a part a frame, and again to
        // everyone after its own save load.
        session_->with_client([&](coop::net::Client& c) {
            CoopSave::OnFrame(c, report.host_reset, report.hosting && report.save_load_kept);
            return 0;
        });
        CoopFrameTop::Here("save-send");  // fix-396: the part that just ran (coop_frame_top.h)
        if (auto line = CoopSave::TakeNotice(); !line.empty()) {
            LOG_INFO(Core, "coop: notice: {}", line);
            chat_.Add(std::move(line), true);
        }
        if (auto line = CoopMemProbe::TakeNotice(); !line.empty()) {   // issue #242: the PC is nearly out of memory
            chat_.Add(std::move(line), true);   // (logged where it was found: coop: memory: low)
        }
        if (auto line = CoopVoice::TakeNotice(); !line.empty()) {   // voice chat turned on: how it works
            LOG_INFO(Core, "coop: notice: {}", line);
            chat_.Add(std::move(line), true);
        }
        // Chests opened and pickups taken in another game: what is loaded of
        // them goes here too (docs/items.md, "Chests").
        // Issue 146: a map or compass the game took back, put back.
        // Each key logged the first time; the count says how often in all.
        // Row 140: every put-back (not only a key's first, which is all take_one_way_restores lists) asks the HUD
        // refresh on this frame, so the HUD screen's copy takes the merged value before the game writes it back.
        if (session_->take_one_way_hud_refresh() && map_refresh_) CoopMapRefresh::TheRefresher().WantNow(SteadyMs());
        for (const auto& k : session_->take_one_way_restores()) {
            if (k.kept) {  // dungeon-sync-b (#63/#76)
                LOG_INFO(Core,
                         "coop: flags: {:#010x} (dungeon floors) {:#x} -> {:#x} with its map just got here: the "
                         "game's own map get, kept (not ORed back)",
                         k.key.hash, k.before, k.now);
                continue;
            }
            LOG_INFO(Core,
                     "coop: flags: {:#010x} (dungeon map, compass or floors) went back here: {:#x} -> {:#x}, put "
                     "back {:#x} ({} put back this session)",
                     k.key.hash, k.before, k.now, k.put, session_->one_way_restores());
        }
        for (const auto& k : session_->take_one_way_left()) {  // row 140 (flag-oneway-c)
            const auto* item = coop::host::find_item(k.hash);
            LOG_INFO(Core,
                     "coop: flags: {} ({:#010x}): the game lowered it again after our put-back ({} times): its "
                     "own value until the next load, not put back or sent (row 140)",
                     item != nullptr ? item->name : std::string_view("?"), k.hash,
                     coop::host::FlagWatcher::kMaxQuickUndos);
        }
        for (const auto& k : session_->take_unknown_keys()) {  // row 1180: refused as unknown, once a session
            LOG_WARNING(Core,
                        "coop: flags: write of {} refused: our game's own table has no such flag (a 64-bit key its "
                        "list never had: another game version or a mod's list); kept, not tried each frame, tried "
                        "again after the next load (row 1180)",
                        FlagKeyText(k, nullptr));
        }
        for (const auto& f : session_->take_keeps_failing()) {  // row 140: the key of a write that keeps failing
            const auto* item = f.key.kind == coop::protocol::FlagKeyKind::named ? coop::host::find_item(f.key.hash)
                                                                                : nullptr;
            LOG_WARNING(Core, "coop: flags: write of {} keeps failing: {} tries ({}; refused by {}) (row 140)",
                        FlagKeyText(f.key, item), f.count, f.site, *f.why != '\0' ? f.why : "a layer that does not say");
        }
        for (const auto& g : session_->take_counts_guarded()) {  // issue 89 (docs/items.md)
            LOG_INFO(Core,
                     "coop: flags: count {:#010x} +{} here was a pickup another player had taken: "
                     "put back, not sent",
                     g.count.hash, g.amount);
        }
        if (sharing_ && once_.rewards) {  // row 272: our number, so the host's answer to our own reward Bool counts as ours
            std::uint8_t self = 0;
            session_->with_client([&](coop::net::Client& c) {
                self = c.player_number();
                return 0;
            });
            session_->set_reward_self(self);
        }
        for (const auto& g : session_->take_rewards_guarded()) {  // row 272 (docs/items.md)
            const auto* item = coop::host::find_item(g.key.hash);
            LOG_INFO(Core,
                     "coop: flags: reward {} ({:#010x}) got here while another player's copy of the same reward "
                     "had come: put back, not sent (row 272)",
                     item != nullptr ? item->name : std::string_view("?"), g.key.hash);
        }
        {  // issue 195: a chest another player had opened, opened again here
            const bool in_event = OurLinkInEvent(reading);  // G1: our Link's get scene, not another player's event here
            for (unsigned n = CoopObjects::TakeChestsOpenedTwice(); n > 0; --n) {
                if (session_->expect_doubled_gain()) {
                    LOG_INFO(Core, "coop: flags: a chest another player had opened was opened here too: "
                                   "this game's count gain in its get scene is taken back");
                    doubled_since_ms_ = SteadyMs();
                    doubled_event_seen_ = in_event;
                }
            }
            if (doubled_since_ms_ != 0) {
                // Only its own get scene: over when our Link's event ends, or
                // when none started (the opening was not ours after all).
                doubled_event_seen_ = doubled_event_seen_ || in_event;
                if (!in_event && (doubled_event_seen_ || SteadyMs() - doubled_since_ms_ > kDoubledNoEventMs)) {
                    session_->end_doubled_gain();
                    doubled_since_ms_ = 0;
                }
            }
        }
        if (const auto taken = session_->take_written_for_others(); !taken.empty()) {
            std::vector<std::uint64_t> keys;
            for (const auto& k : taken) {
                if (k.kind == coop::protocol::FlagKeyKind::key64) {
                    keys.push_back(k.key);
                    // Issue 89 (2026-11-17): a Gold Skulltula's placement key just
                    // went 1 here for another player. The world sync takes that
                    // Skulltula and the token it made away with it: the token is
                    // made and taken in one run, so it never went through our
                    // walk, and no break was ever sent for it (ROGX kept it and
                    // the count went 41 -> 42).
                    // Either of its two keys (skulltula-0118: the twin alone named none).
                    if (const std::uint64_t placement = CoopWorld::GoldPlacementOfKey(k.key); placement != 0) {
                        CoopWorld::QueueTakenPlacement(placement);
                    }
                } else if (const auto chest = CoopChests::KeyOfOpened(k.hash)) {
                    keys.push_back(*chest);  // a chest's opened flag: that chest (issue 87)
                    chest_for_others_[k.hash] = CoopEvery::NowUs();  // (not our opening: shared pickups P2 part B)
                } else if (const auto* spot = CoopBeanSpots::SpotOf(k.hash)) {
                    // The soil and lift read the Bool themselves: nothing to remove.
                    LOG_INFO(Core, "coop: bean spot {} {:016x}: planted in another game, set here", spot->area,
                             spot->placement);
                }
            }
            CoopObjects::TakenForOthers(keys);
        }
        CoopFrameTop::Here("notices-and-taken");  // fix-396: the part that just ran (coop_frame_top.h)
        // Issue 148: a boss door left shut in this save by an older build (a "shut in" flag that was
        // shared then) is opened once per scene load while Link is in no boss room.
        if (game_store) {
            std::optional<CoopBoss::Vec> at;
            if (view.position) {
                at = CoopBoss::Vec{(*view.position)[0], (*view.position)[1], (*view.position)[2]};
            }
            const auto key = [](std::string_view name) {
                return coop::protocol::FlagKey{coop::host::flag_hash(std::string(name)), 0};
            };
            // fix-boss-intro-unmade-0143: in a session also a boss intro played with no boss made (Volvagia).
            for (const std::string_view name : stale_boss_.Check(view.scene, at, [&](std::string_view n) {
                     const auto v = game_store->read(key(n));
                     return v && v->value != 0;
                 }, report.connected, [&](std::uint32_t quest) {
                     return coop::host::GameFlags(*memory).get_enum(quest);
                 })) {
                const bool ok = game_store->write(
                    coop::protocol::FlagEntry{key(name), coop::protocol::FlagKind::boolean, 0});
                if (CoopBoss::StaleBossFlags::IsIntroMend(name)) {
                    LOG_INFO(Core, "coop: boss: {} was set in this save with the boss never made here (an older co-op "
                                   "build played the intro alone): {}, so the boss door makes the boss again",
                             name, ok ? "cleared" : "could not clear");
                } else {
                    LOG_INFO(Core, "coop: boss: {} was set in this save outside the boss room: {}",
                             name, ok ? "cleared" : "could not clear");
                }
            }
            // G2 (#241): a boss the group beat while our game did not see it die gets its beaten set, one way, at the
            // next load of a scene other than the boss's, never mid-scene (coop_boss_beaten.h). Solo or co-op idle: the
            // record is empty.
            // In the boss's own dungeon scene: live, once our Link is out of the boss's area (rows 136/137), or in it
            // once no death of ours can run there (row 136: came in after the death, joined, a refused ask).
            // Row 159: the sets' quests are Enums, which the flag store neither reads nor writes: the game's Enum
            // getter and setter for those (CoopBossBeaten::GameIo).
            const CoopBossBeaten::GameIo boss_io{
                [&](std::uint32_t hash) {
                    const auto v = game_store->read(coop::protocol::FlagKey{hash, 0});
                    return v && v->kind == coop::protocol::FlagKind::boolean ? std::optional<std::uint32_t>(v->value)
                                                                             : std::nullopt;
                },
                [&](std::uint32_t hash) { return coop::host::GameFlags(*memory).get_enum(hash); },
                [&](std::uint32_t hash, bool value) {
                    return game_store->write(coop::protocol::FlagEntry{coop::protocol::FlagKey{hash, 0},
                                                                       coop::protocol::FlagKind::boolean, value ? 1u : 0u});
                },
                [&](std::uint32_t hash, std::uint32_t value) {
                    return coop::host::GameFlags::set_enum(*memory, hash, value);
                }};
            const auto read_flag = [&](std::uint32_t hash) { return CoopBossBeaten::Read(boss_io, hash); };
            // Row 159: the host's BOSS_ALIVE (guests), and ours to send after our own save load (host).
            // (not into the player's own file: both wait for the host's save)
            if (const auto alive = own_file ? std::nullopt : CoopBossBeaten::TheHostAlive().Take()) {
                boss_beaten_.HostAlive(alive->known, alive->alive, CoopQuests::On());
            }
            // Row 669: due until a send is taken (a drop refuses it: asked again, with the bits read then), and only
            // once the table our FLAG_RESET belongs to is out (report.table_owed; send_in_order sends what frame()
            // queued first). No longer host (a guest's game, left, the host moved): dropped.
            if (!report.hosting) {
                boss_alive_.Drop();
            } else if (boss_alive_.Due() && view.scene && at && !report.table_owed) {
                CoopBossBeaten::AliveBits bits{};
                switch (boss_alive_.Try(CoopBossBeaten::AliveInSave(read_flag),
                                        [&](const CoopBossBeaten::AliveBits& b) {
                                            bits = b;
                                            return session_->send_in_order(coop::protocol::Message{
                                                coop::protocol::BossAlive{0, b.known, b.alive}});
                                        })) {
                case CoopBossBeaten::AliveDue::Step::sent:
                    LOG_INFO(Core, "coop: boss: our save holds bosses {:#05x} alive (of {:#05x} read): told the guests",
                             bits.alive, bits.known);
                    break;
                case CoopBossBeaten::AliveDue::Step::refused_first:
                    LOG_INFO(Core, "coop: boss: our save holds bosses {:#05x} alive (of {:#05x} read): not sent yet "
                                   "(not connected, or the reconnect's table first): sent once the connection takes it",
                             bits.alive, bits.known);
                    break;
                default:
                    break;
                }
            }
            const CoopBossBeaten::Record& record = CoopBossBeaten::TheRecord();
            const std::vector<std::uint8_t> beaten = own_file ? std::vector<std::uint8_t>{} : record.Rooms();
            const auto near_boss = [&](std::uint8_t room) {
                const auto bosses = CoopBossScenes::Bosses();
                if (!at || !view.scene || room >= bosses.size()) {
                    return true;  // not known: wait
                }
                return CoopBossScenes::InArea(bosses[room], *view.scene, std::nullopt, *view.scene, *at);
            };
            for (const CoopBossBeaten::Write& w : boss_beaten_.Check(
                     view.scene, at.has_value(), beaten, read_flag, near_boss, [&](std::uint8_t room) {
                         // an event runs (or is unread): it may be the death; else what the Director knows
                         return !reading || reading->event_running.value_or(true) || CoopBoss::DeathMayRun(room);
                     },
                     CoopEvery::NowUs(),
                     [&](std::uint8_t room) {
                         // U14: the hold's name; only an event playing in our game ends by itself
                         if (!reading || !reading->event_running) {
                             return CoopBossBeaten::WaitWhy{"our game's event state unread", false};
                         }
                         if (*reading->event_running) {
                             return CoopBossBeaten::WaitWhy{"an event playing in our game", true};
                         }
                         const char* hold = CoopBoss::DeathHold(room);
                         return CoopBossBeaten::WaitWhy{hold != nullptr ? hold : "nothing now", false};
                     })) {
                const bool ok = CoopBossBeaten::WriteTo(boss_io, w);
                const CoopBossBeaten::BeatenSet* set = CoopBossBeaten::ForRoom(w.room);
                if (w.revert) {
                    LOG_INFO(Core, "coop: boss: {} is alive in the host's save: {} {} {}", set->boss, w.name,
                             w.is_enum ? std::string("-> the step before its death") : "= " + std::to_string(w.value),
                             ok ? "(written)" : "(could not write)");
                    continue;
                }
                if (w.room < 32) {
                    CoopBossBeaten::TheGivenRooms().fetch_or(1u << w.room);  // fix-527-boss phase 1: the entry line
                }
                LOG_INFO(Core, "coop: boss: {} was beaten by the group, not in this game: {} {} {}", set->boss, w.name,
                         w.is_enum ? std::string("-> ") + set->step_name : std::string("= ") + std::to_string(w.value),
                         ok ? "(written)" : "(could not write)");
            }
            for (const std::string& line : boss_beaten_.TakeNotes()) {
                LOG_INFO(Core, "coop: boss: {}", line);
            }
            // The group's Ganondorf is dead and our Link stands in his castle with no death event of ours: into the
            // escape, by the scene change his death setting asks (coop_end_stage.h). A player of the group stands on
            // the last field and we are still in the escape or the castle: there, by the last gate's scene change.
            // Alone, in a race, a Trial of Courage run or a Heroes vs Villains round: never (no record and nobody on
            // the field, or not the story's end).
            {
                const auto dead = [&](std::uint8_t boss) {
                    return std::find(beaten.begin(), beaten.end(), boss) != beaten.end();
                };
                const bool story = report.connected && !report.race && !own_file && !CoopRogue::RunOn() &&
                                   !CoopHvSideGame::RoundRunning();
                // fix-final-follow-escape-complete-0152: on the last field in the story's end (CatchUpQuests gives
                // the last gate's result to a game that came by the party's gate).
                end_gate_.See(story && view.scene && *view.scene == CoopEndStage::kField, CoopEvery::NowUs());
                CoopEndStage::Local end;
                end.scene = view.scene;
                end.ganondorf_dead = story && dead(CoopEndStage::kGanondorf);
                end.ganon_dead = dead(CoopEndStage::kGanon);
                if (story && view.scene &&
                    (*view.scene == CoopEndStage::kCastle || *view.scene == CoopEndStage::kEscape)) {
                    end.party_on_field = session_->with_presence([](coop::presence::Presence& p) {
                        for (const std::uint8_t n : p.players()) {
                            const auto* player = p.player(n);
                            if (player != nullptr &&
                                CoopEndStage::OnField(player->scene(),
                                                      player->has_flag(coop::protocol::status::loading))) {
                                return true;
                            }
                        }
                        return false;
                    });
                    end.free = at && reading && reading->link_actor && !reading->event_running.value_or(true) &&
                               !reading->in_menu.value_or(false) && CoopDbno::OurState() == CoopDbno::State::up;
                    end.asking = CoopTeleport::Underway();
                    for (const std::string_view to : {CoopEndStage::kEscape, CoopEndStage::kField}) {
                        const auto phase = CoopTeleport::MapChangePhase(to);
                        end.asking = end.asking || phase == CoopTeleport::MapAsk::Phase::held ||
                                     phase == CoopTeleport::MapAsk::Phase::asked;
                    }
                }
                if (view.scene && *view.scene == CoopEndStage::kCastle) {  // his fight is only there
                    end.death_may_run = CoopBoss::DeathMayRun(CoopEndStage::kGanondorf);
                    if (const auto boss = CoopBoss::BossOfScene(*view.scene)) {
                        end.boss_here = CoopObjects::LastBossAlive(boss->bodies).has_value();
                    }
                    const CoopBoss::DeathScenes scenes = CoopBoss::DeathScenesOf(CoopEndStage::kGanondorf);
                    end.death_ran = scenes.ran;
                    end.hitter_watching = scenes.playing;
                }
                const auto step = end_stage_.Tick(end, CoopEvery::NowUs());
                if (!step.log.empty()) {
                    LOG_INFO(Core, "coop: {}", step.log);
                }
                // (teleport off: no set either, or our game would have neither its Ganondorf nor a way on)
                // Our own way out came first (our last gate, a game over's reload): an ask still held would load the
                // scene again from where we are now. One that was made is the game's: it is taken or not.
                if (!step.drop.empty() &&
                    CoopTeleport::MapChangePhase(step.drop) == CoopTeleport::MapAsk::Phase::held) {
                    CoopTeleport::DropMapChange("end stage: we left the scene it was asked in");
                }
                if (step.ask && CoopTeleport::MapChange(std::string(step.scene), std::string(step.start)) &&
                    step.give_set) {
                    // The change is only held here and asked from a later step (CoopTeleport::Frame), so the set is in
                    // first, his death setting's own order: Defeat_Ganon to Step06, then the escape reserved (from there on
                    // each arrival event sets its own step).
                    for (const CoopBossBeaten::Write& w :
                         CoopBossBeaten::GiveNow(CoopEndStage::kGanondorf, read_flag)) {
                        const bool ok = CoopBossBeaten::WriteTo(boss_io, w);
                        LOG_INFO(Core, "coop: end stage: {} {}", w.name, ok ? "written" : "could not be written");
                    }
                }
            }
        }
        {  // our own key spends, for the locks' give-back (docs/dungeon.md, "Locked doors")
            std::vector<std::uint32_t> drops;
            for (const auto& k : session_->take_own_count_drops()) {
                drops.push_back(k.hash);
            }
            for (const auto& k : lent_keys_.take_spent()) {  // a lent key used on its lock
                drops.push_back(k.hash);
            }
            CoopObjects::OwnCountDrops(drops);
        }
        CoopFrameTop::Here("boss-flags-and-drops");  // fix-396: the part that just ran (coop_frame_top.h)
        if (game_store) {  // a lock opened twice: our second key back (docs/dungeon.md)
            for (const std::uint32_t key : CoopObjects::TakeKeyRefunds()) {
                // The group's count decides how much of it comes back (FlagWatcher::give_back).
                if (session_->give_back(coop::protocol::FlagKey{key, 0})) {
                    LOG_INFO(Core, "coop: doors: small key {:#x} asked back from the group", key);
                    continue;
                }
                const auto now = game_store->read(coop::protocol::FlagKey{key, 0});
                if (now && now->kind == coop::protocol::FlagKind::int32) {
                    auto back = *now;
                    back.value = static_cast<std::uint32_t>(static_cast<std::int32_t>(now->value) + 1);
                    const bool ok = game_store->write(back);
                    LOG_INFO(Core, "coop: doors: small key {:#x} given back ({} -> {}){}", key,
                             static_cast<std::int32_t>(now->value), static_cast<std::int32_t>(back.value),
                             ok ? "" : ": the write failed");
                }
            }
        }
        if (game_store) {  // issue 88: what the session left in MaxLife (docs/items.md)
            {  // owner5b U5 (symptom 7): our own magic, read only; each change and any bounce said (coop_life_gauge.h)
                static CoopLifeGauge::MagicWatch magic_watch;  // the session frame's thread only
                const auto mp = game_store->read(coop::protocol::FlagKey{CoopLifeGauge::kMP, 0});
                const auto mp_max = game_store->read(coop::protocol::FlagKey{CoopLifeGauge::kMPMax, 0});
                if (mp && mp_max && mp->kind == coop::protocol::FlagKind::int32 &&
                    mp_max->kind == coop::protocol::FlagKind::int32) {
                    if (const auto line = magic_watch.See(static_cast<std::int32_t>(mp->value),
                                                          static_cast<std::int32_t>(mp_max->value), SteadyMs())) {
                        LOG_INFO(Core, "coop: {}", *line);
                    }
                }
            }
            const auto max_life = game_store->read(coop::protocol::FlagKey{0xfbe01da1u, 0});
            {  // row 238: the HUD gauges' refresh waits (a little) until MaxLife and our Link's own max agree
                const auto link = CoopObjects::OurLife();
                CoopLifeGauge::TheRefresher().SetSettled(
                    !max_life || max_life->kind != coop::protocol::FlagKind::int32 || !link ||
                    static_cast<std::int32_t>(max_life->value) == link->max);
            }
            // Row 218: our Link's hearts follow the group's maximum as we know it, not only the flag: when our game
            // wrote its own lower max back before the object walk raised Link (a container another player took),
            // the drop is ours alone and the flag stays low, and that container was lost to this player for good.
            // Not while a hold lowers it (rows 136/137, 181): that hold's value wins.
            // fix-trial-host-maxlife-0145: in a Trial of Courage run the group's maximum is the story's (flags stay
            // local there): held, so a run's Link keeps the run's hearts (the kit's 12, its own picks).
            const auto walk = CoopObjects::WalkMaxLifeOf(
                max_life && max_life->kind == coop::protocol::FlagKind::int32
                    ? std::optional<std::int32_t>(static_cast<std::int32_t>(max_life->value))
                    : std::nullopt,
                session_ ? session_->group_int(coop::protocol::FlagKey{0xfbe01da1u, 0}) : std::nullopt,
                session_ && session_->held_lower(coop::protocol::FlagKey{0xfbe01da1u, 0}).has_value(),
                CoopRogue::FlagsLocal() || own_file);
            {
                static std::int32_t held_logged = -1;  // the session frame's thread only
                if (walk.held_story && *walk.held_story != held_logged) {
                    LOG_INFO(Core, "coop: objects: our Link's max life stays {} (held: a story value in a run: the "
                                   "group's {} is the story save's)",
                             walk.max.value_or(-1), *walk.held_story);
                }
                held_logged = walk.held_story.value_or(-1);
            }
            CoopObjects::SetMaxLife(walk.max);
            // Boss cutscenes (coop_boss_scenes.h): the one shared heart container sees our maximum and may set it.
            const bool known = max_life && max_life->kind == coop::protocol::FlagKind::int32;
            CoopBoss::SetMaxLife(known ? std::optional<std::int32_t>(static_cast<std::int32_t>(max_life->value))
                                       : std::nullopt);
            // A second pickup of that container is put back by the flag watcher, never sent.
            if (session_) {
                session_->cap_max(coop::protocol::FlagKey{0xfbe01da1u, 0}, CoopBoss::MaxLifeCap());
            }
            // Rows 136/137: the host's older save lowered MaxLife; row 181: a capped second container pickup was put
            // back. Either way our Link's own max follows (coop_objects.h), so his Life component stops writing the
            // higher max back.
            CoopObjects::SetMaxLifeLowerTo(session_ ? session_->held_lower(coop::protocol::FlagKey{0xfbe01da1u, 0})
                                                    : std::nullopt);
            if (const auto seen = CoopObjects::TakeMaxLifeLowerDone(); seen && session_) {
                session_->lowered_done(coop::protocol::FlagKey{0xfbe01da1u, 0}, *seen);  // row 238
            }
            if (const auto to = CoopBoss::TakeMaxLifeWrite(); to && known) {
                auto set = *max_life;
                set.value = static_cast<std::uint32_t>(*to);
                // Row 218: the group has this container (the server's answer): our game's rise to it is no pickup
                // of ours, so it is never sent as a change on top (one container, not two).
                if (session_) session_->note_group_at_least(coop::protocol::FlagKey{0xfbe01da1u, 0}, *to);
                const bool ok = game_store->write(set);
                LOG_INFO(Core, "coop: boss: our maximum life {} -> {} (the boss's one heart container){}",
                         static_cast<std::int32_t>(max_life->value), *to, ok ? "" : ": the write failed");
            }
            // Rows 514/515/520/522/527 (design-fix-heart-restore): hearts a 0.13.3-0.13.6 co-op save lost, given back
            // once at the host's own save load. Host only; after the load window, with our Link present and not in an
            // event, and MaxLife neither held lower nor capped (a boss-area cap never puts the restore back).
            if (session_ && report.hosting && heart_check_.Armed() && known && report.window_for == 0 &&
                !report.holding && CoopObjects::OurLife() && !OurLinkInEvent(reading) &&
                !session_->held_lower(coop::protocol::FlagKey{0xfbe01da1u, 0}) && !CoopBoss::MaxLifeCap()) {
                const auto seeds = CoopModShare::HelloSeeds();
                CoopLinkLife::GameLinkLife link(system, base_);  // (MaxLife: our Link's component first)
                CoopCheatGive::LinkBackedFlags hearts(*game_store, &link);
                auto out = heart_check_.Frame(hearts, seeds ? std::optional<bool>(!seeds->empty()) : std::nullopt,
                                              one_time_ ? &*one_time_ : nullptr, one_time_why_);
                if (!out.log.empty()) LOG_INFO(Core, "coop: {}", out.log);
                if (!out.chat.empty()) chat_.Add(std::move(out.chat), true);
            }
        }
        CoopFrameTop::Here("keys-life-and-heart-check");  // fix-283: the part that just ran (coop_frame_top.h)
        // Issue 144: changes from the others to actors near our Link wait while
        // our Link is in an event (a talk, a cutscene).
        // G1: any event in our game lets the actors it binds here act for it; only our Link's own
        // holds near-by changes and claims actors (coop/host/event_owner.hpp).
        CoopObjects::SetLocalEvent(reading && reading->event_running.value_or(false), OurLinkInEvent(reading));
        {
            // Row 97: which sign says our Link is in an event (PlayerReading::event_running):
            // the event manager's word, or only our Link's own performer (a Deku Scrub's talk
            // or AttackedEvent leaves the word 0). Logged on each change.
            static int said = -1;  // -1 not yet, 0 none, 1 the word, 2 our Link's performer only
            const int now = !(reading && reading->event_running.value_or(false)) ? 0
                            : reading->event_by_link                                ? 2
                                                                                    : 1;
            if (now != said) {
                if (now == 2 || said == 2) {
                    LOG_INFO(Core, "coop: event: our Link {} (by its own event performer; the manager's word is 0)",
                             now == 2 ? "is in an event" : "left the event its performer was bound into");
                }
                said = now;
            }
        }
        // Our own event hides the others (puppet, Navi, marker); playing the
        // Ocarina does not, nor another player's event replayed here (G1,
        // coop/host/event_owner.hpp, local_event_hides).
        const bool event =
            reading && coop::host::local_event_hides(
                           reading->event_running.value_or(false), reading->event_whose,
                           coop::host::name_of(reading->animation));
        view.event = event;  // (the map icons, CurrentMapView)
        // R6: a formed player's tag stands over their form's copy (CoopFormCopies::TagLiveMask); read before the
        // presence lock (the copies' own lock is never taken under it).
        const std::set<std::uint8_t> formed = report.connected ? CoopFormCopiesGame::HideLinkOf() : std::set<std::uint8_t>{};
        if (report.connected) {
            // fix-form-copy-tag-marker-0143: the players whose form copy is live here, read before the presence lock
            // (the copies' own lock is never taken under it).
            const auto form_shown = CoopFormCopiesGame::ShownCopies();
            view.others = session_->with_presence([&](coop::presence::Presence& p) {
                auto shown = coop::overlay::collect(p, report.server_now_us);
                for (auto& s : shown) {
                    const auto* player = p.player(s.number);
                    s.head = HeadHeight(player ? player->age() : std::nullopt);
                    // fix-form-copy-tag-marker-0143: a player whose form copy is live here is shown where the copy is
                    // (place, and a head from the kind's framing radius): their tag, minimap dot and voice sit on the
                    // enemy we see, never on their hidden Link copy. Else today's answer (CoopFormCopies::ShownAt).
                    {
                        const auto f = form_shown.find(s.number);
                        const auto at = CoopFormCopies::ShownAt(
                            f != form_shown.end() ? std::optional<CoopFormCopies::ShownCopy>(f->second) : std::nullopt,
                            {s.position[0], s.position[1], s.position[2]}, s.head);
                        if (at.copy) {
                            s.position = {at.place[0], at.place[1], at.place[2]};
                            s.head = at.head_m;
                        }
                        if (const auto line = form_shown_from_.Note(s.number, at.copy, at.place, at.head_m)) {
                            LOG_INFO(Core, "coop: {}", *line);
                        }
                    }
                    // Row 449: a carrier's tag over the player it holds up (not on the carried Link).
                    if (const std::uint8_t carried = CoopPuppet::CarriedForTag(s.number)) {
                        const auto* held = carried == CoopPuppet::kTagCarriesUs ? nullptr : p.player(carried);
                        const std::optional<coop::protocol::Age> held_age =
                            carried == CoopPuppet::kTagCarriesUs ? (reading ? reading->age : std::nullopt)
                                                                 : (held ? held->age() : std::nullopt);
                        s.head = CoopPuppet::CarrierTagHead(s.head, carried, HeadHeight(held_age));
                    }
                }
                // The same rule as the puppet: no marker for a player in
                // another scene or while our own cutscene runs; and none while
                // their copy here is not live (row 352: marker_shown), unless
                // it will not come here at all (row 469: NoCopyPuppets).
                const bool copies_on = CoopPuppet::PuppetsOn();
                const std::uint32_t live = CoopFormCopies::TagLiveMask(CoopPuppet::LivePuppets(), formed);
                const std::uint32_t no_copy = CoopPuppet::NoCopyPuppets();
                for (const auto& s : shown) {
                    const auto* player = p.player(s.number);
                    const std::optional<std::string_view> theirs =
                        coop::host::view_of(s.scene);
                    const std::optional<std::string_view> ours =
                        coop::host::view_of(view.scene);
                    // fix-form-copy-tag-marker-0143: a live form copy IS their shown copy (their Link copy is hidden
                    // for it, so the puppets' live bit is clear): before, a formed player had no tag at all here.
                    const bool copy_live =
                        s.number < 32 && ((live & (1u << s.number)) != 0 || form_shown.contains(s.number));
                    const bool copy_none = s.number < 32 && (no_copy & (1u << s.number)) != 0;
                    if (!coop::host::marker_shown(
                            coop::host::visibility(ours, event, theirs, player ? player->flags() : 0),
                            copies_on, copy_live, copy_none) ||
                        !CoopHvSideGame::TagShown(s.number)) {   // (Heroes vs Villains)
                        view.hidden.push_back(s.number);
                    }
                    // Their voice: the place alone (row 155: our talk hides the puppet, not the voice).
                    if (!coop::host::voice_heard(ours, theirs)) {
                        view.unheard.push_back(s.number);
                    }
                }
                return shown;
            });
        }
        CoopFrameTop::Here("event-and-presence");  // fix-283: the part that just ran (coop_frame_top.h)
        // Local co-op (coop_local_game.h): the first Link this frame, then its Core's step, before the puppets are planned.
        CoopLocalGame::Frame({view.game && view.scene.has_value(), view.position,
                              view.age == coop::protocol::Age::adult});
        CoopFrameTop::Here("local-game");  // fix-283: the part that just ran (coop_frame_top.h)
        // design-forms-native-463 P1 (b): a player whose enemy form's copy is live here has no Link body.
        CoopPuppet::SetFormed(CoopFormCopiesGame::HideLinkOf());
        CoopPuppet::Publish(view.game ? base_ : 0, view.scene, view.position, event,
                            report.connected ? session_.get() : nullptr, report.server_now_us);
        CoopFrameTop::Here("puppets");  // fix-283: the part that just ran (coop_frame_top.h)
        DungeonCardFrame(report.connected, view.game && view.scene.has_value(), view.scene, view.position, memory);
        CoopFrameTop::Here("dungeon-card");
        RaceClockFrame(system, report.connected, report.hosting, report.server_now_us,
                       view.game && view.scene.has_value() && !CoopSave::OnTitle());
        CoopFrameTop::Here("race-clock");
        // Proximity voice (docs/voice.md): our microphone out, theirs at their Links.
        CoopVoice::SetHostMuted(CoopLobby::OwnVoiceMuted());
        CoopVoice::Frame(view.game ? view.position : std::nullopt, view.others, view.unheard,
                         report.connected ? session_.get() : nullptr);
        CoopFrameTop::Here("voice");  // fix-283: the part that just ran (coop_frame_top.h)
        // Our Ocarina's notes for the other games (issue 152, coop_ocarina_sound.h).
        // design-ocarina-songs-heard: and the songs' session (closed by a scene change, a form, down, co-op idle).
        // Phase 4: our note's bend and vibrato, read from our game only while one of our notes sounds.
        {
            EmulatorMemory ocarina_memory(system.ApplicationMemory(), base_);
            CoopOcarinaSound::Frame(system,
                                    reading && reading->animation
                                        ? std::optional<std::string>(reading->animation->name)
                                        : std::nullopt,
                                    report.connected ? session_.get() : nullptr, view.scene.value_or(std::string()),
                                    CoopEnemyFormsGame::OurFormOn() || CoopDbno::OurState() != CoopDbno::State::up,
                                    view.game && base_ != 0 ? &ocarina_memory : nullptr);
        }
        // Character Select's page flags left set by a swap cut short (row 202, coop_charsel_tidy.h): put back to 0 on
        // the frame his page reads closed (menu up or not), or half a second after the menu closed when his page flag
        // itself was left set. Without the mod the flags do not exist: nothing.
        if (view.game) {
            static CoopCharselTidy::Tidy charsel_tidy;
            EmulatorMemory tidy_memory(system.ApplicationMemory(), base_);
            const auto lines = charsel_tidy.Frame(
                reading ? reading->in_menu : std::nullopt,
                [&](const CoopCharselTidy::Flag& f) -> std::optional<std::int32_t> {
                    const std::uint32_t hash = coop::host::flag_hash(f.name);
                    if (f.is_bool) {
                        const auto b = coop::host::GameFlags(tidy_memory).get_bool(hash);
                        return b ? std::optional<std::int32_t>(*b ? 1 : 0) : std::nullopt;
                    }
                    return coop::host::GameFlags(tidy_memory).get_int(hash);
                },
                [&](const CoopCharselTidy::Flag& f, std::int32_t v) {
                    const std::uint32_t hash = coop::host::flag_hash(f.name);
                    return f.is_bool ? coop::host::GameFlags::set_bool(tidy_memory, hash, v != 0)
                                     : coop::host::GameFlags::set_int(tidy_memory, hash, v);
                });
            for (const auto& line : lines) LOG_INFO(Core, "coop: {}", line);
            // fix-charsel-black-screen-0144 (coop_charsel_swap_watch.h): each step of his swap, and his field swap's
            // wait for our new Link, in the log (reads only).
            static CoopCharselSwapWatch::Watch swap_watch;
            const auto get_bool = [&](std::string_view name) -> std::optional<std::int32_t> {
                const auto b = coop::host::GameFlags(tidy_memory).get_bool(coop::host::flag_hash(name));
                return b ? std::optional<std::int32_t>(*b ? 1 : 0) : std::nullopt;
            };
            CoopCharselSwapWatch::Values swap_values;
            swap_values.field_swap = get_bool("CharacterMenu_FieldSwapPending");
            if (swap_values.field_swap) {
                swap_values.page_open = get_bool("CharacterMenu_IsPageOpen");
                swap_values.keep_camera = get_bool("CharacterMenu_KeepUICamera");
                swap_values.pick = coop::host::GameFlags(tidy_memory).get_int(
                    coop::host::flag_hash("CharacterMenu_SelectedCharacter"));
            }
            swap_values.link = static_cast<bool>(reading);
            const auto swap_now_ms = static_cast<std::uint64_t>(
                std::chrono::duration_cast<std::chrono::milliseconds>(view.at.time_since_epoch()).count());
            for (const auto& line : swap_watch.Frame(swap_values, swap_now_ms)) LOG_INFO(Core, "coop: {}", line);
        }
        // The character picked in the Character Select mod, when that mod is installed (coop_look_share.h): its
        // saved Int, read twice a second while a game runs. No such flag (no mod): Link.
        // 0.11.9 (coop_char_slots.h): the pick read EVERY frame and one whose model is not installed (Snail's NPC
        // characters not downloaded, or a save stored with one) put back at once, before the mod's model / cloth / voice
        // hooks build a path from it; one chat line. Another player's such pick: their puppet is Link (Planner::ActorFor
        // finds no file); one line per player number.
        {
            // Our own pick: PickGuardFrame (every frame of the module, co-op on or off, the title too). Here: its chat
            // line in a session, and the others' picks.
            static CoopCharSlots::Others other_slots;
            if (g_pick_said.exchange(false)) chat_.Add(CoopCharSlots::MissingLine(true), true);
            if (g_stuck_said.exchange(false)) {   // black-01112 (StuckLoadFrame)
                chat_.Add("The game has been loading for 2 minutes. If the screen stays black, close the game and "
                          "send /bugreport on Discord with the zip of collect-logs.cmd.",
                          true);
            }
            // (the pack's files, as PickGuardFrame's worker last found them)
            if (const auto scan = CoopPuppetConfig::Characters(); scan && view.game && report.connected) {
                for (std::uint8_t n = 1; n < CoopCharSlots::Others::kNumbers; ++n) {
                    if (other_slots.Tell(n, CoopLookShare::CharacterOf(n), scan->pack)) {
                        chat_.Add(CoopCharSlots::MissingLine(false, "Player " + std::to_string(n)), true);
                    }
                }
            }
        }
        static std::uint32_t character_tick = 0;
        if (view.game && character_tick++ % 30 == 0) {
            static const std::uint32_t picked_hash = coop::host::flag_hash("CharacterMenu_SelectedCharacter");
            EmulatorMemory flag_memory(system.ApplicationMemory(), base_);
            const auto picked = coop::host::GameFlags(flag_memory).get_int(picked_hash);
            // (The mod's own options held at 0, ModPresent and ShownCharacter: OwnCharacterFrame, every 30th frame of
            // the module, co-op on or off. Here: the pick sent to the others.)
            // Row 327: the pick this game shows (the save's Int as it is now, the host's save too), never a guess at
            // another (CoopLookShare::PickShown); none of the mod's own options goes to the others (held at 0).
            CoopLookShare::SetCharacter(CoopLookShare::PickShown(picked));
            CoopLookShare::SetCustom(0);
        }
        CoopFrameTop::Here("ocarina-charsel-look");  // fix-283: the part that just ran (coop_frame_top.h)
        // Our look of several parts, chosen in the Multiplayer tab (coop_look_share.h).
        CoopLookShare::Frame(report.connected ? session_.get() : nullptr);
        // The sounds the game starts on our own Link, for the other games (coop_link_sound.h).
        CoopLinkSound::Frame(report.connected ? session_.get() : nullptr,
                             static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
                                                            std::chrono::steady_clock::now().time_since_epoch())
                                                            .count()));
        CoopFrameTop::Here("look-share-link-sound");  // fix-283: the part that just ran (coop_frame_top.h)
        // Row 342 P3: our form said to the others, their forms' copies made (before the puppets: a formed
        // player's Link copy is hidden, coop_form_copies_game.h).
        // design-boss-darklink-morpha-0144 B2: our Dark Link said to the others, theirs planned (made just below).
        {
            std::optional<coop::protocol::Vec3> link;
            if (view.position) {
                link = coop::protocol::Vec3{(*view.position)[0], (*view.position)[1], (*view.position)[2]};
            }
            CoopMirrorBodiesGame::Frame(view.game ? view.scene : std::optional<std::string>{},
                                        report.connected ? session_.get() : nullptr, link);
        }
        CoopFormCopiesGame::Frame(view.game ? base_ : 0, view.scene, report.connected ? session_.get() : nullptr,
                                  report.server_now_us);
        CoopFrameTop::Here("form-copies");  // fix-283: the part that just ran (coop_frame_top.h)
        CoopFairy::Publish(view.game ? base_ : 0, view.scene, view.position, event,
                           report.connected ? session_.get() : nullptr, report.server_now_us);
        // Row 316: our own Navi's place, for the others' fairies of us (coop_fairy.h ShareNavi).
        CoopFairy::ShareNavi(system, view.game ? base_ : 0, report.connected ? session_.get() : nullptr,
                             view.position, reading ? reading->rotation : std::nullopt);
        CoopFrameTop::Here("fairy-navi");  // fix-283: the part that just ran (coop_frame_top.h)
        // Issue 199: our horse sent while we ride; a copy of theirs under each
        // riding puppet (coop_ride.h).
        CoopRide::Frame(system, view.game ? base_ : 0, report.connected ? session_.get() : nullptr,
                        view.scene, event, view.position,
                        reading ? reading->rotation : std::nullopt,
                        reading ? reading->animation : std::nullopt, report.server_now_us,
                        // epona-sync: Epona is this game's own, so she is sent while nobody rides her too
                        // (coop_ride.h). Row 294: owning her is OwnedHorseList, not Get_Epona's step.
                        [&memory]() {
                            if (!memory) return false;
                            coop::host::GameFlags flags(*memory);
                            return CoopQuests::CheckEpona([&](std::uint32_t i) {
                                       return flags.get_string64_array(CoopQuests::kOwnedHorseActorName, i);
                                   }).state == CoopQuests::EponaHorse::owned;
                        });
        // Row 342 kill gate (coop_enemy_forms_unlock.h): the form kinds killed on this save, from the game's own
        // DefeatedEnemyNum.<kind> counters; another game's kills for us (KILL_CREDIT) are added to them here. The
        // forms on have every kind unlocked from the start (fix-forms-locked-0140; LICHII_COOP_FORMS_ALL=0: the kill gate). forms-off-0131: none of
        // it runs while CoopEnemyForms::kBuilt is false (SwitchOn and AllUnlocked are false; 0.13.0 has no forms).
        {
            std::vector<std::string_view> kinds;
            for (const auto& form : CoopEnemyForms::kForms) {
                kinds.push_back(form.enemy);
            }
            // design-form-unlock-banner: no player reading (a reload, a death, a load): the next counter read is a
            // baseline, so the forms a loaded save already has are never announced.
            if (!reading) CoopEnemyFormsUnlock::Loading();
            for (const auto& line : CoopEnemyFormsUnlock::Frame(
                     CoopEnemyFormsGame::SwitchOn(), view.game && memory.has_value(), kinds,
                     [&memory](std::uint32_t h) -> std::optional<std::int32_t> {
                         return memory ? coop::host::GameFlags(*memory).get_int(h) : std::nullopt;
                     },
                     [&memory](std::uint32_t h, std::int32_t v) {
                         return memory && coop::host::GameFlags::set_int(*memory, h, v);
                     },
                     static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
                                                    std::chrono::steady_clock::now().time_since_epoch())
                                                    .count()),
                     CoopEnemyFormsGame::AllUnlocked())) {
                LOG_INFO(Core, "coop: enemy form: {}", line);
            }
            if (const auto line = CoopEnemyFormsUnlock::TakeBaselineLine()) {
                LOG_INFO(Core, "coop: enemy form: {}", *line);
            }
            // design-form-unlock-banner: a kind earned just now waits for free play (the swap button's own rule: in
            // play, no event, no menu (the world-running pause is a menu too), no swap strip), then the native step
            // shows it on the game's banner once (coop_hookshot.cpp NativeStep, coop_form_unlock_notice.h).
            for (const auto& line : CoopFormUnlockNotice::Frame(
                     CoopEnemyFormsUnlock::TakeNewlyEarned(), CoopSave::OnTitle(),
                     view.game && reading && !reading->event_running.value_or(false) &&
                         !reading->in_menu.value_or(false) && !CoopEnemyFormsGame::StripOpen(),
                     reading && reading->age ? std::optional<bool>(*reading->age == coop::protocol::Age::adult)
                                             : std::nullopt,
                     static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
                                                    std::chrono::steady_clock::now().time_since_epoch())
                                                    .count()))) {
                LOG_INFO(Core, "coop: enemy form: {}", line);
            }
        }
        CoopFrameTop::Here("ride-and-before-forms");  // fix-283: the part that just ran (coop_frame_top.h)
        // Row 342: our enemy form (coop_enemy_forms_game.h), solo too: hold the left stick in.
        CoopEnemyFormsGame::Frame(view.game ? base_ : 0, view.scene,
                                  reading && reading->event_running.value_or(false),
                                  reading && reading->in_menu.value_or(false),
                                  reading && reading->age ? std::optional<bool>(*reading->age == coop::protocol::Age::adult)
                                                          : std::nullopt,
                                  static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
                                                                 std::chrono::steady_clock::now().time_since_epoch())
                                                                 .count()),
                                  reading && reading->equipment ? reading->equipment->armor : std::nullopt);
#ifdef COOP_HOOKSHOT
        // The D-pad's own slots (alone: LocalFrameOff).
        DpadFrame(memory ? &*memory : nullptr, view.game ? reading : std::nullopt,
                  reading && reading->age ? std::optional<bool>(*reading->age == coop::protocol::Age::adult)
                                          : std::nullopt);
#endif
        // Trial of Courage P0a (coop_rogue_effects_game.h): the dev command's Effect Runner, solo too; returns at once
        // while nothing is armed (LICHII_COOP_ROGUE_DEV=1 and /rogue effect only).
        const auto rogue_magic_most = memory ? RogueMagicMost(*memory) : std::nullopt;
        CoopRogueEffectsGame::Frame(view.game ? base_ : 0, view.scene,
                                    reading && reading->event_running.value_or(false),
                                    reading && reading->in_menu.value_or(false), 1 + view.others.size(),
                                    report.connected ? report.server_now_us : 0, rogue_magic_most);
        if (const auto waves = CoopRogueFxGame::TakeWaves(); !waves.empty() && report.connected) {
            session_->with_client([&](coop::net::Client& c) {   // (our element sword's waves, coop_rogue_fx_game.h)
                const std::uint64_t at_us =
                    coop::host::frame_aligned_us(c.server_now_us(), CoopFrameClock::PresentAgeUs());
                for (const auto& wave : waves) c.send(coop::protocol::stamped(wave, at_us));
            });
        }
        // Heroes vs Villains step 3: a Villain in no enemy is a spirit (after the forms: its fairy's SetOurs wins).
        CoopHvSpiritGame::Frame(system, view.game ? base_ : 0, view.scene, view.position, view.age,
                                view.game && reading && !reading->event_running.value_or(false) &&
                                    !reading->in_menu.value_or(false),
                                report.connected ? session_.get() : nullptr, report.server_now_us);
        // Race mode (coop/protocol/race.hpp): the world's parts run as alone, so this game owns all its enemies,
        // bosses, drops, spawns and its clock; the players still see each other, chat and talk.
        // The same while a guest still plays its own file (own_file): what it picks up and beats is its own.
        coop::host::Session* const world = report.connected && !report.race && !own_file ? session_.get() : nullptr;
        CoopFrameTop::Here("enemy-forms");  // fix-283: the part that just ran (coop_frame_top.h)
        // jitter-b: stamped with the game frame the objects were read from (coop_frame_clock.h).
        CoopObjects::Share(system, world, view.scene,
                           coop::host::frame_aligned_us(report.server_now_us, CoopFrameClock::PresentAgeUs()));
        CoopFrameTop::Here("objects-share-rest");  // fix-283: the part that just ran (coop_frame_top.h)
        CoopHud::Frame(report.connected ? session_.get() : nullptr);  // our hearts (PLAYER_LIFE)
        CoopFrameTop::Here("hud");  // fix-283: the part that just ran (coop_frame_top.h)
        CoopSpawn::Frame(system, world, view.scene, report.server_now_us);
        CoopFrameTop::Here("spawn");  // fix-283: the part that just ran (coop_frame_top.h)
        CoopDrops::Frame(system, world, view.scene, report.server_now_us);
        {
            // design-shared-pickups-0143 P2: "Item pickups: Shared" (the host's rule). Our Link's own pickups (the drop
            // sync's, taken every frame so none waits for a later rule) are told; the others' are given to our own
            // counts, up to our own bags. Not in force (the default, race mode, Heroes vs Villains, no session):
            // nothing is read, sent or written.
            auto picked = CoopDrops::TakePicked();
            if (world != nullptr && game_store && memory && CoopPickupShare::InForce()) {
                // The drop sync's times are the server's; the share's waits run on our steady clock.
                const std::uint64_t now = CoopEvery::NowUs();
                std::vector<CoopPickupShare::Taken> taken;
                for (auto& p : picked) {
                    const std::uint64_t age = report.server_now_us > p.seen_us ? report.server_now_us - p.seen_us : 0;
                    taken.push_back({std::move(p.name), now > age ? now - age : 0});
                }
                CoopLinkLife::GameLinkLife link(system, base_);  // Life and MP: our Link's components first
                CoopCheatGive::LinkBackedFlags give(*game_store, &link);
                CoopPickupShare::Own own;
                own.link = reading.has_value() && load_mend_.ready();
                own.event = OurLinkInEvent(reading);
                own.up = CoopDbno::OurState() == CoopDbno::State::up;
                own.formed = CoopEnemyFormsGame::OurFormOn();
                PollOwnChests(*game_store, own.link, now);  // P2 part B: a chest our own Link opened
                auto out = pickup_share_.Frame(*game_store, give, taken, own, now, [&] {
                    static const std::uint32_t rupee = coop::host::flag_hash("PlayerStatus.CurrentRupee");
                    return coop::host::GameFlags(*memory).get_int_live(rupee);
                });
                for (const auto& line : out.log) LOG_INFO(Core, "{}", line);
                if (!out.send.empty()) {
                    world->with_client([&](coop::net::Client& c) {
                        for (const auto& m : out.send) {
                            if (!c.send(m)) {
                                LOG_INFO(Core, "coop: pickup share: seq {} not sent ({})", m.seq, NotSentOf(c).reason);
                            }
                        }
                    });
                }
            } else {
                pickup_share_.Off();
                chest_flags_.clear();
            }
        }
        // fix-rando-silver-same-moment-0152: a seed's silver rupee rooms, from the group's shared number.
        if (world != nullptr && game_store && sharing_ && once_.items) {
            for (const auto& line : silver_count_.Frame(*game_store,
                                                        reading.has_value() && load_mend_.ready() && !OurLinkInEvent(reading),
                                                        CoopEvery::NowUs())) {
                LOG_INFO(Core, "coop: {}", line);
            }
        }
        if (!reading) CoopTime::Loading(report.server_now_us);  // issue 159: a reload, a death
        CoopFrameTop::Here("drops");  // fix-283: the part that just ran (coop_frame_top.h)
        CoopTime::Frame(system, view.game ? base_ : 0, world,
                        report.server_now_us,
                        reading && reading->event_running.value_or(false),  // issue 192: no nudge in a cutscene
                        // Row 164 follow-up: our game paused (a menu in front, no event), for the host's catch-up.
                        // Row 299: not while the world runs under the menu (its clock runs: nothing to make up).
                        // pause-run-v2 phase 3: with "World runs" in force an event of ours too (the others' clocks
                        // run on through it; a clock that ran through it makes nothing up: CoopTime::ClockMayStand).
                        CoopTime::ClockMayStand(reading && reading->in_menu.value_or(false) &&
                                                    !reading->menu_world_runs &&
                                                    !reading->event_running.value_or(false),
                                                reading && reading->event_running.value_or(false),
                                                CoopPauseWorldMode::InForce()));
        // Boss rooms together (docs/dungeons-boss.md). Issue 148: the room's
        // "shut in" flag says when we are past its door.
        std::optional<bool> boss_shut_in;
        std::optional<bool> boss_beaten;  // fix-gohma-guest-pulled-0152: beaten in our game: its room is no fight
        if (memory && view.scene) {
            if (const CoopBoss::Room* room = CoopBoss::RoomOfScene(*view.scene)) {
                boss_beaten = CoopBossBeaten::BeatenInGame(room->index, [&](std::uint32_t hash) {
                    return coop::host::GameFlags(*memory).get_enum(hash);
                });
                if (const std::string_view flag = CoopBoss::ShutInFlag(*room); !flag.empty()) {
                    if (flag != boss_shut_in_name_) {  // hashed once, not every frame
                        boss_shut_in_name_ = flag;
                        boss_shut_in_hash_ = coop::host::flag_hash(std::string(flag));
                    }
                    coop::host::GameFlagStore flags(*memory);
                    const auto v = flags.read(coop::protocol::FlagKey{boss_shut_in_hash_, 0});
                    if (v) boss_shut_in = v->value != 0;
                }
            }
        }
        CoopFrameTop::Here("time-to-boss");  // fix-283: the part that just ran (coop_frame_top.h)
        CoopBoss::Frame(system, view.game ? base_ : 0, view.scene, view.position,
                        reading && reading->event_running.value_or(false), boss_shut_in,
                        world, report.server_now_us, reading && reading->in_menu.value_or(false), boss_beaten);
        CoopFrameTop::Here("boss");  // fix-283: the part that just ran (coop_frame_top.h)
        // Heroes vs Villains setup Phase 2 (coop_hv_place.h): a started setup's place, asked of the map change here
        // (CoopTeleport::Frame below carries it out), and this save's entered dungeons for the host's Place row.
        {
            const CoopHvPlaceGame::ReadUInt read_uint = [&memory](std::uint32_t h) -> std::optional<std::uint32_t> {
                if (!memory) return std::nullopt;
                return coop::host::GameFlags(*memory).get_uint(h);
            };
            CoopHvPlaceGame::Frame(reading, memory ? &read_uint : nullptr, SteadyMs());
            for (auto& line : CoopHvPlaceGame::TakeLines()) {
                chat_.Add(std::move(line), true);
            }
        }
        // /teleport <player> (docs/setup.md "Chat commands"), after the boss
        // rooms: it reads whether our boss fight runs.
        CoopTeleport::Frame(system, view.game ? base_ : 0, reading, report.connected ? session_.get() : nullptr,
                            report.server_now_us);
        for (auto& line : CoopBoss::TakeLines()) {
            chat_.Add(std::move(line), true);
        }
        CoopFrameTop::Here("teleport");  // fix-283: the part that just ran (coop_frame_top.h)
        // The fights' multiplayer changes: what the fights asked for goes to the server, notices to our banner.
        CoopBossRings::Frame(view.scene, view.position, reading && reading->event_running.value_or(false),
                             report.connected ? session_.get() : nullptr, report.server_now_us);
        CoopEnhance::Frame(view.scene, report.connected ? session_.get() : nullptr);
        for (auto& line : CoopEnhance::TakeLines()) {
            chat_.Add(std::move(line), true);
        }
        for (auto& line : CoopBossSistersHold::TheHold().TakeLines()) {  // "Koume and Kotake: 1/2"
            chat_.Add(std::move(line), true);
        }
        {  // "Light Arrow 1 of 2", and why one of ours did nothing
            auto& fight = CoopGanonArrows::TheFight();
            std::lock_guard lock(fight.mutex);
            if (auto line = fight.arrows.Line()) chat_.Add(std::move(*line), true);
        }
        {  // "Left arm broken! Break the other one!"
            auto& arms = CoopGanonArms::TheArms();
            std::lock_guard lock(arms.mutex);
            for (auto& line : arms.pair.TakeLines()) chat_.Add(std::move(line), true);
        }
        for (auto& line : CoopBossGroup::TheCounter().TakeLines()) {  // "King Dodongo: 2/4"
            chat_.Add(std::move(line), true);
        }
        // Wait for the party (docs/party-wait.md), after the boss rooms (it reads whether a fight runs): notices on
        // our banner, and one line to the others when a wait starts. Off or no session: returns before any read.
        CoopPartyWait::Frame(view.scene, view.position, report.connected ? session_.get() : nullptr,
                             report.server_now_us);
        for (auto& line : CoopPartyWait::TakeLines()) {
            chat_.Add(std::move(line), true);
        }
        for (const auto& line : CoopPartyWait::TakeChatLines()) {
            LOG_INFO(Core, "coop: party wait: said to the others: {}{}", line, SendChat(line) ? "" : " (not sent)");
        }
        CoopFrameTop::Here("party-wait");  // fix-283: the part that just ran (coop_frame_top.h)
        // LICHII_COOP_SCENE_PROBE=1 only (docs/scenes.md "Free-play scene change").
        CoopSceneProbe::Frame(system, view.game ? base_ : 0, reading);
        for (auto& line : CoopTeleport::TakeLines()) {
            chat_.Add(std::move(line), true);
        }
        for (auto& line : CoopEmote::TakeLines()) {
            chat_.Add(std::move(line), true);
        }
        CoopFrameTop::Here("scene-probe");  // fix-283: the part that just ran (coop_frame_top.h)
        // PvP (docs/play-online.md "PvP"), after the objects and spawn syncs:
        // their swings and shots of this frame, and our Link's life.
        CoopPvp::Frame(view.scene, reading, report.connected ? session_.get() : nullptr,
                       report.server_now_us);
        for (auto& line : CoopPvp::TakeLines()) {
            chat_.Add(std::move(line), true);
        }
        for (auto& line : CoopHvSideGame::TakeLines()) {
            chat_.Add(std::move(line), true);
        }
        for (auto& line : CoopHvSetupGame::TakeLines()) {
            chat_.Add(std::move(line), true);
        }
        for (auto& line : CoopHvSpiritGame::TakeLines()) {  // (the spirit's buttons line)
            chat_.Add(std::move(line), true);
        }
        for (auto& line : CoopHvGame::TakeLines()) {
            chat_.Add(std::move(line), true);
        }
        CoopHvGame::Frame(report.connected ? session_.get() : nullptr);  // POSSESS_ASK / POSSESS_STATE out
        CoopFrameTop::Here("pvp");  // fix-283: the part that just ran (coop_frame_top.h)
        // Native puppets phase 3, lifting another player (docs/native-puppets.md): on unless
        // LICHII_COOP_LIFT_PLAYER=0 (then nothing runs here); not connected, it only resets.
        CoopLiftPlayerGame::Frame(view.scene, reading, report.connected ? session_.get() : nullptr,
                                  report.server_now_us);
        if (const auto to = CoopLiftPlayerGame::TakeFollow()) {  // carry-doors-2: after our carrier, past the door
            const bool ok = CoopBoss::MoveLink(system, base_, CoopBoss::Vec{(*to)[0], (*to)[1], (*to)[2]});
            LOG_INFO(Core, "coop: carry door: the move past the door: {}", ok ? "asked" : "NOT asked");
        }
        CoopFrameTop::Here("lift");  // fix-283: the part that just ran (coop_frame_top.h)
        // Row 11, the real second Player (docs/native-player.md): only with the input wraps (Hookshot patch 0017);
        // sends our Link's input while connected, says which actor is each player's real Player.
        CoopNativePlayerGame::Frame(report.connected ? session_.get() : nullptr, view.game ? base_ : 0);
        CoopFrameTop::Here("native-player");  // fix-283: the part that just ran (coop_frame_top.h)
        // Native puppets phase 4, PvP on real bodies (docs/native-puppets.md section 5): off unless
        // LICHII_COOP_PVP_NATIVE=1 (then nothing runs here).
        CoopPvpNativeGame::Frame(view.scene, reading, report.connected ? session_.get() : nullptr,
                                 report.server_now_us);
        CoopFrameTop::Here("pvp-native");  // fix-283: the part that just ran (coop_frame_top.h)
        // Down but not out (docs/play-online.md), after the walk read our
        // Link's life and after PvP's hurts.
        // Over for good (left, kicked, refused, the host gone), not a drop the client mends: nobody can help us up, and
        // the objects' walk no longer reads our Link, so his life is read here until nothing of ours is on him.
        bool over = false;
        if (!report.connected) {
            session_->with_client([&](coop::net::Client& client) {
                over = client.state() == coop::net::State::refused || client.state() == coop::net::State::stopped;
            });
        }
        if (over && !CoopRogue::RunOn() && !CoopDbno::SettledNow()) {
            CoopObjects::SoloLink(system);
        }
        CoopDbno::Frame(view.scene, reading, report.connected ? session_.get() : nullptr,
                        report.server_now_us, over);
        for (auto& line : CoopDbno::TakeLines()) {
            chat_.Add(std::move(line), true);
        }
        // The Forest Temple's twisting hallway (coop_hallway.h): a refused turn says who is in the way, to us
        // and (as our chat) to them.
        for (auto& line : CoopHallway::TakeOurLines()) {
            LOG_INFO(Core, "coop: hallway: {}", line);
            chat_.Add(std::move(line), true);
        }
        for (const auto& line : CoopHallway::TakeChatLines()) {
            LOG_INFO(Core, "coop: hallway: said to the players inside: {}{}", line, SendChat(line) ? "" : " (not sent)");
        }
        CoopFrameTop::Here("dbno-to-lobby");  // fix-283: the part that just ran (coop_frame_top.h)
        // The Lobby (docs/play-online.md "Lobby"): the tab's host actions go out.
        CoopLobby::Frame(report.connected ? session_.get() : nullptr);
        for (auto& line : CoopLobby::TakeLines()) {
            chat_.Add(std::move(line), true);
        }
        CoopFrameTop::Here("lobby");  // fix-283: the part that just ran (coop_frame_top.h)
        // Difficulty (docs/play-online.md "Difficulty"): the host's choice goes out.
        CoopDifficulty::Frame(report.connected ? session_.get() : nullptr);
        for (auto& line : CoopDifficulty::TakeLines()) {
            chat_.Add(std::move(line), true);
        }
        // (Navi) New Game+ (coop_ngplus.h): Ganon's death unlocks it; with a level on, the kept hearts.
        if (memory) {
            CoopNgPlus::Frame(*memory, reading.has_value(), !report.connected || report.hosting,  // host or alone
                              CoopSave::OnTitle(), report.connected ? session_.get() : nullptr);
        }
        const bool beaten = CoopNgPlus::TakeBeaten();
        if (report.connected && (beaten || CoopHvSideGame::TestBeat())) {  // Heroes vs Villains, Open world: the Heroes' win
            CoopHvSideGame::GameBeaten(*session_);
        }
        for (auto& line : CoopNgPlus::TakeLines()) {
            chat_.Add(std::move(line), true);
        }
        CoopFrameTop::Here("difficulty-to-mods");  // fix-283: the part that just ran (coop_frame_top.h)
        // Mods (docs/mods.md "Mods in co-op"): our list, the host's shared settings, a warning when they differ.
        CoopModShare::Frame(report.connected ? session_.get() : nullptr);
        CoopModData::Frame(report.connected ? session_.get() : nullptr, SteadyMs());  // MOD_DATA (issue 250)
        // The "Look there" ping (coop_ping_game.h), over MOD_DATA.
        CoopPing::Frame(system, view.game ? base_ : 0, view.scene, view.position, event);
        for (auto& line : CoopModShare::TakeLines()) {
            chat_.Add(std::move(line), true);
        }
        // No puppet pack (Longshot module only): said once, when another player is first shown: the stand-in line
        // when the game's own pause Link shows them, names only when even that failed (design-no-pack-visible-players).
        // Phase 2: "your puppet pack is ready" once, while a stand-in shows and a made pack waits (Longshot only).
        const auto standin = CoopPuppet::StandInNotice();
        for (auto& line : CoopPackNotice::TakeLines(
                 !view.others.empty(),
                 CoopPackNotice::Bodies{standin.made, standin.names_only, standin.off, standin.shown}, SteadyMs())) {
            chat_.Add(std::move(line), true);
        }
        // The co-op name was this PC's user or PC name and is now a random one (coop_name_privacy.h): said once.
        for (auto& line : CoopNamePrivacy::TakeLines()) {
            LOG_INFO(Core, "coop: notice: {}", line);
            chat_.Add(std::move(line), true);
        }
        CoopFrameTop::Here("mod-share-data");  // fix-283: the part that just ran (coop_frame_top.h)
        Place(view);
        CoopFrameTop::Here("place");  // fix-283: the part that just ran (coop_frame_top.h)

        std::lock_guard lock(view_mutex_);
        frame_ = std::move(view);
    }

    std::optional<Markers> CurrentMarkers() {
        std::lock_guard lock(view_mutex_);
        if (FrameStale(frame_)) {
            return std::nullopt;
        }
        return frame_.markers;
    }

    // MarkersNow (coop_hook.h): the last frame's players placed again, on the caller's thread, by the camera of the
    // frame the game builds now (CoopCamera::Now), when Place had a camera for them; else as CurrentMarkers.
    std::optional<Markers> MarkersNow() {
        std::lock_guard lock(view_mutex_);
        if (FrameStale(frame_) || !frame_.markers) {
            return FrameStale(frame_) ? std::nullopt : frame_.markers;
        }
        CoopCamera::Rebased how = CoopCamera::Rebased::none;
        const auto camera = CoopCamera::Now(&how);
        if (!camera || how != CoopCamera::Rebased::rebased) {
            return frame_.markers;
        }
        coop::overlay::Camera c;
        const auto result = Project(frame_, *camera, c);
        if (result.error != coop::overlay::Error::none) {
            return frame_.markers;
        }
        return ToMarkers(result, camera->width, camera->height);
    }

    // CurrentMapView (coop_hook.h): from the last frame, as the markers.
    bool CurrentMapView(MapView& v) {
        std::lock_guard lock(view_mutex_);
        if (FrameStale(frame_) || !frame_.game || !frame_.scene || !frame_.position) {
            return false;
        }
        v.scene.assign(*frame_.scene);
        v.self = *frame_.position;
        v.adult = frame_.age == coop::protocol::Age::adult;
        v.event = frame_.event;
        v.link = frame_.link;
        v.others.resize(frame_.others.size());
        for (std::size_t i = 0; i < frame_.others.size(); ++i) {
            const auto& s = frame_.others[i];
            auto& o = v.others[i];
            o.number = s.number;
            o.name.assign(s.name);
            o.position = s.position;
            o.rotation = s.rotation;
            if (s.scene) {
                if (!o.scene) o.scene.emplace();
                o.scene->assign(*s.scene);
            } else {
                o.scene.reset();
            }
            o.fade = s.fade;
        }
        return true;
    }

    std::vector<OverlayLine> Lines() {
        RoomView room;
        FrameView frame;
        {
            std::lock_guard lock(view_mutex_);
            room = room_;
            frame = frame_;
        }
        return Compose(room, frame);
    }

    // SetColor (coop_hook.h). Any thread; the next Frame sends it.
    void SetColor(std::optional<std::uint32_t> color) {
        std::lock_guard lock(color_mutex_);
        color_change_ = color;
    }

    // The host's new join password, for this client's next connection (coop_hook.h). Any thread.
    void SetJoinPassword(const std::string& password) {
        session_->with_client([&](coop::net::Client& c) { c.set_join_password(password); });
    }

    // Steam ways (coop_hook.h). Any thread.
    void SetSteamHere(std::uint64_t member) {
        session_->with_client([&](coop::net::Client& c) { c.set_steam_here(member); });
    }
    std::optional<std::uint64_t> TakeSteamHost() {
        return session_->with_client([&](coop::net::Client& c) { return c.take_steam_host(); });
    }
    void SetSteamWay(std::uint16_t game_port, std::uint16_t link_port) {
        session_->with_client([&](coop::net::Client& c) { c.set_steam_way(game_port, link_port); });
    }
    void SetSteamLinkPort(std::uint16_t link_port) {
        session_->with_client([&](coop::net::Client& c) { c.set_steam_link_port(link_port); });
    }

    // The player's new nickname, saved while co-op is on (coop_hook.h). Any thread.
    void SetName(const std::string& name) {
        const bool ok = session_->with_client([&](coop::net::Client& c) { return c.set_nickname(name); });
        if (!ok) {
            LOG_WARNING(Core, "coop: the new name cannot be sent; this session keeps the old one");
        }
    }

    // Chat and the player list (coop_hook.h). Any thread.
    bool SendChat(const std::string& text) {
        if (CoopTeleport::OnChat(text, *session_)) {
            return true;  // a command: done here, its answer shows as a notice
        }
        if (CoopPvp::OnChat(text, *session_)) {
            return true;  // /pvp: the same
        }
        if (CoopHvSideGame::OnChat(text, *session_)) {
            return true;  // /side and /round: the same (docs/heroes-villains.md)
        }
        if (CoopHvGame::OnChat(text)) {
            return true;  // /malice, /raise: the Villain's meter and raise (docs/heroes-villains.md)
        }
        if (CoopHvSetupGame::OnChat(text, *session_)) {
            return true;  // /hv start, /hv stop: the setup page's Start (design-hv-setup-menu-0144)
        }
        if (CoopEnhance::OnChat(text, *session_)) {
            return true;  // /enhance: the fights' multiplayer changes
        }
        if (CoopPartyWait::OnChat(text, *session_)) {
            return true;  // /wait: the same (docs/party-wait.md)
        }
        if (CoopEmote::OnChat(text, *session_)) {
            return true;  // /wave, /here, /emote ...: the same (coop_emote.h)
        }
        if (CoopDbno::OnChat(text, *session_)) {
            return true;  // /dbno: the same
        }
        if (CoopDifficulty::OnChat(text, *session_)) {
            return true;  // /difficulty: the same
        }
        if (CoopLobby::OnChat(text, *session_)) {
            return true;  // /kick, /ban, /mute, /unmute, /allow, /deny (the Lobby): the same
        }
        refusal_ = -1;
        if (const auto ask = CoopChat::ParseWhisper(text)) {
            return SendWhisperAsk(*ask);  // /w, /r: a private line (design-chat-global-private-0143)
        }
        if (CoopLobby::OwnChatMuted()) {
            chat_.Add("the host muted your chat: nobody sees it", true);
            return true;
        }
        const auto now = CoopChat::Clock::now();
        if (!rate_.Allowed(now)) {
            return Refuse(CoopChat::NotSent::too_fast);
        }
        std::uint8_t own = 0;
        const bool sent = session_->with_client([&](coop::net::Client& c) {
            own = c.player_number();
            return c.send_chat(text);
        });
        if (sent) {
            rate_.Sent(now);
            chat_.Add("you: " + text, false, CoopChat::Channel::all, own, 0);
        }
        return sent;
    }

    // A private line to player `number` (WHISPER): refused with a reason (Refuse, WhyNotSent) when it cannot go.
    bool SendWhisper(std::uint8_t number, const std::string& text) {
        refusal_ = -1;
        if (CoopLobby::OwnChatMuted()) {
            chat_.Add("the host muted your chat: nobody sees it", true);
            return true;
        }
        const std::vector<std::uint8_t> seats = CoopLocalNet::SeatNumbers();  // its own lock, not under the client's
        const auto now = CoopChat::Clock::now();
        std::optional<CoopChat::NotSent> why;
        std::uint8_t own = 0;
        std::string to_name;
        const bool sent = session_->with_client([&](coop::net::Client& c) {
            if (c.state() != coop::net::State::connected) {
                return false;  // WhyNotSent says which (joining, reconnecting ...)
            }
            own = c.player_number();
            if (number == own || std::find(seats.begin(), seats.end(), number) != seats.end()) {
                why = CoopChat::NotSent::own_game;
                return false;
            }
            for (const auto& p : c.players()) {
                if (p.number == number && !p.self) {
                    to_name = p.nickname.empty() ? "P" + std::to_string(number) : p.nickname;
                }
            }
            if (to_name.empty()) {
                why = CoopChat::NotSent::no_such_player;
                return false;
            }
            if (!rate_.Allowed(now)) {
                why = CoopChat::NotSent::too_fast;
                return false;
            }
            return c.send_whisper(number, text);
        });
        if (why) {
            return Refuse(*why);
        }
        if (sent) {
            rate_.Sent(now);
            chat_.Add("you -> " + to_name + ": " + text, false, CoopChat::Channel::whisper, own, number);
        }
        return sent;
    }

    // "/w <player> <text>", "/r <text>".
    bool SendWhisperAsk(const CoopChat::WhisperAsk& ask) {
        if (ask.text.empty() || (!ask.reply && ask.who.empty())) {
            return Refuse(CoopChat::NotSent::whisper_usage);
        }
        if (ask.reply) {
            const std::uint8_t last = last_whisperer_;
            return last == 0 ? Refuse(CoopChat::NotSent::nobody_to_reply) : SendWhisper(last, ask.text);
        }
        std::vector<std::pair<std::uint8_t, std::string>> players;
        session_->with_client([&](coop::net::Client& c) {
            for (const auto& p : c.players()) {
                players.emplace_back(p.number, p.nickname);
            }
        });
        const auto number = CoopChat::FindPlayer(ask.who, players);
        return number ? SendWhisper(*number, ask.text) : Refuse(CoopChat::NotSent::no_such_player);
    }

    bool InPublicGame() {
        bool out = false;
        session_->with_client([&](coop::net::Client& c) {
            out = c.state() == coop::net::State::connected &&
                  coop::protocol::is_public_join_password(c.join_password());
        });
        return out;
    }

    std::vector<std::uint8_t> WhisperTargets() {
        const std::vector<std::uint8_t> seats = CoopLocalNet::SeatNumbers();
        std::vector<std::uint8_t> out;
        session_->with_client([&](coop::net::Client& c) {
            if (c.state() != coop::net::State::connected) {
                return;
            }
            for (const auto& p : c.players()) {
                if (!p.self && std::find(seats.begin(), seats.end(), p.number) == seats.end()) {
                    out.push_back(p.number);
                }
            }
        });
        std::sort(out.begin(), out.end());
        return out;
    }

    std::uint8_t LastWhisperer() const { return last_whisperer_; }

    // A typed line that cannot go for a reason the client's state does not tell (WhyNotSent says it).
    bool Refuse(CoopChat::NotSent why) {
        refusal_ = static_cast<int>(why);
        return false;
    }

    // After SendChat said false: why, from the client's state (SendTypedChat's notice and log).
    CoopChat::NotSent WhyNotSent() {
        if (const int why = refusal_.exchange(-1); why >= 0) {
            return static_cast<CoopChat::NotSent>(why);
        }
        const coop::net::State state = session_->with_client([](coop::net::Client& c) { return c.state(); });
        switch (state) {
        case coop::net::State::connected: return CoopChat::NotSent::line_refused;
        case coop::net::State::idle:
        case coop::net::State::connecting:
        case coop::net::State::handshaking: return CoopChat::NotSent::joining;
        case coop::net::State::waiting_retry: return CoopChat::NotSent::reconnecting;
        case coop::net::State::refused:
        case coop::net::State::stopped: break;
        }
        return CoopChat::NotSent::not_in_room;
    }

    void Notice(std::string line) { chat_.Add(std::move(line), true); }

    // This Host or Join's own number in this run, from 1 (coop_hook.h, SessionSerial).
    std::uint64_t Serial() const { return serial_; }

    // Our problem report's offer to the others (coop_hook.h). Any thread.
    bool SendReportOffer(const std::array<std::uint8_t, 16>& id) {
        return session_->with_client([&](coop::net::Client& c) {
            return c.state() == coop::net::State::connected && c.players().size() > 1 &&
                   c.send(coop::protocol::ReportOffer{coop::protocol::kPlayerSelf, id});
        });
    }

    std::vector<ChatLine> ChatLines(std::size_t most) const {
        std::vector<ChatLine> out;
        const auto now = CoopChat::Clock::now();
        for (auto& l : chat_.Lines(most)) {
            const auto age = std::chrono::duration_cast<std::chrono::milliseconds>(now - l.at);
            out.push_back({std::move(l.text), l.notice, static_cast<std::uint64_t>(age.count()), l.channel, l.sender,
                           l.peer});
        }
        return out;
    }

    std::vector<PlayerRow> PlayerList() {
        struct Net {
            coop::net::State state;
            std::optional<std::uint64_t> round_trip_us;
            std::uint64_t server_now_us;
            std::vector<coop::net::Player> players;
            bool name_retry;
        };
        // One lock at a time: the network lock, then the presence lock.
        const Net net = session_->with_client([](coop::net::Client& c) {
            const bool on = c.state() == coop::net::State::connected;
            return Net{c.state(), c.round_trip_us(), on ? c.server_now_us() : 0, c.players(),
                       c.retrying_name_taken()};
        });
        std::optional<std::string> own_scene;
        {
            std::lock_guard lock(view_mutex_);
            if (!FrameStale(frame_)) {
                own_scene = frame_.scene;
            }
        }
        std::vector<PlayerRow> rows;
        const bool on = net.state == coop::net::State::connected;
        session_->with_presence([&](coop::presence::Presence& p) {
            for (const auto& player : net.players) {
                PlayerRow row{player.number, player.nickname, player.self};
                if (player.self) {
                    row.state = on ? "connected" : "?";
                    if (net.round_trip_us) {
                        row.ms = static_cast<std::uint32_t>(*net.round_trip_us / 1000);
                    }
                    row.scene = own_scene;
                } else if (const auto* other = p.player(player.number)) {
                    row.scene = other->scene();
                    row.status = other->flags();
                    row.state = "no samples";
                    if (!other->samples().empty() && net.server_now_us) {
                        const auto t = other->samples().back().time.server_time_us;
                        const auto d = net.server_now_us > t ? net.server_now_us - t : 0;
                        row.ms = static_cast<std::uint32_t>(std::min<std::uint64_t>(d / 1000, 99999));
                        row.state = d < 1'000'000 ? "connected" : "quiet";
                    }
                } else {
                    row.state = "joining";
                }
                rows.push_back(std::move(row));
            }
        });
        std::stable_sort(rows.begin(), rows.end(),
                         [](const PlayerRow& a, const PlayerRow& b) { return a.self && !b.self; });
        if (!on) {
            // The client drops the room on a lost connection; still show ourselves.
            const std::string own_name = session_->with_client([](coop::net::Client& c) { return c.nickname(); });
            PlayerRow self{0, own_name, true};
            self.state = net.name_retry ? "name in use, asking again"
                         : welcomed_once_ && net.state != coop::net::State::refused
                             ? "reconnecting"
                             : std::string(coop::net::to_string(net.state));
            self.scene = own_scene;
            rows.assign(1, std::move(self));
        }
        return rows;
    }

private:
    // Row 238 (coop_life_gauge.h): after co-op wrote life, max life or magic (any Int write of the flag setter, the
    // object walk's writes to our Link), the game's own refresh action, whole and in its order (design-magic-flash):
    // the start half (the HUD found by its hash, the heart gauge's refresh, the magic gauge's), then each frame the
    // update half (the HUD again, the hearts step, the magic step) until it ends (CoopLifeGauge::Runner). Logs the heart
    // gauge's own max and the magic gauge's state byte and timer at the start and at the end; writes neither.
    // LICHII_COOP_LIFE_GAUGE=0 turns it off.
public:
    // Registered once a game run (the callers' list only grows), by the session or by a frame with none (Enemy
    // forms: the form's hearts).
    static inline std::atomic<u64> gauge_base_{0};
    static void UseLifeGaugeCaller(u64 base) {
        if (base != 0) gauge_base_.store(base);
        static std::atomic<bool> registered{false};
        if (registered.exchange(true)) return;
        if (EnvString("LICHII_COOP_LIFE_GAUGE") == "0") {
            LOG_INFO(Core, "coop: life gauge refresh off (LICHII_COOP_LIFE_GAUGE=0)");
            return;
        }
        coop::host::GameFlags::on_int_written([](std::uint32_t hash, std::int32_t) {
            if (CoopLifeGauge::Shown(hash)) CoopLifeGauge::TheRefresher().Want(SteadyMs(), hash);
        });
        struct Step {
            CoopLifeGauge::Runner runner;
            std::int32_t max_before = -1;  // the heart gauge's max before the first start of this run
            int state_start = -1;          // the magic gauge's state byte after the last start (-1: no magic gauge)
            bool form_find = false;        // design-form-damage D1: this frame's HUD lookup is FormGauge's own
            int form_look = 0;             // frames this form's gauge was read (A314: its words logged once, settled)
            CoopLifeGauge::FormGaugeSteps form_steps;  // design-fix-496 G2 + owner8: refreshes asked for a stuck gauge
            int magic_asks = 0;            // owner5b U5: refreshes asked with the magic half (a co-op MP / MPMax write)
        };
        CoopSvc::AddCaller(CoopCallerOrders::kLifeGauge, [s = Step{}](CoopPuppet::Guest& guest, bool after_call,
                                                                              std::uint64_t result, std::uint64_t) mutable
                                                             -> std::optional<CoopPuppet::Call> {
            const u64 base = gauge_base_.load();
            namespace lg = CoopLifeGauge::addr;
            using Call = CoopLifeGauge::Runner::Call;
            using Event = CoopLifeGauge::Runner::Event;
            auto& r = s.runner;
            const auto u64_at = [&guest](std::uint64_t at) {
                std::uint64_t v = 0;
                return at != 0 && guest.Read(at, &v, sizeof v) ? v : 0;
            };
            const auto s32_at = [&guest](std::uint64_t at) {
                std::int32_t v = -1;
                return guest.Read(at, &v, sizeof v) ? v : -1;
            };
            const auto magic_state = [&guest](std::uint64_t magic) {
                std::uint8_t v = 0;
                return magic != 0 && guest.Read(magic + lg::kMagicState, &v, sizeof v) ? int{v} : -1;
            };
            const auto magic_timer = [&guest](std::uint64_t magic) {
                float v = -1.0f;
                return magic != 0 && guest.Read(magic + lg::kMagicTimer, &v, sizeof v) ? v : -1.0f;
            };
            // design-form-damage D1 + design-fix-496 G1/G2 (CoopLifeGauge::FormGauge): with a form on, patch 0074 hands
            // the game's own update the form's pair, which takes it in (start, max change, hit) and draws it; at the
            // end it takes Link's back in the same way. Owner 12-09 (owner8 "when i form swap hp becomes weird"): the
            // gauge's words are never written by hand (G3's at-once write left the form's look on Link's hearts). Only
            // a gauge that still holds another pair after the pair stood still gets the game's own refresh asked.
            const auto form_words = [&](std::uint64_t hearts) {
                CoopLifeGauge::GaugeWords now;
                const bool read = hearts != 0 &&
                                  guest.Read(hearts + lg::kGaugeLife, &now.life, sizeof now.life) &&
                                  guest.Read(hearts + lg::kGaugeShownLife, &now.shown_life, sizeof now.shown_life) &&
                                  guest.Read(hearts + lg::kGaugeMax, &now.max, sizeof now.max) &&
                                  guest.Read(hearts + lg::kGaugeShownMax, &now.shown_max, sizeof now.shown_max) &&
                                  guest.Read(hearts + lg::kGaugeContainerTimer, &now.container_timer,
                                             sizeof now.container_timer);
                const auto pair = CoopLifeGauge::TheFormGauge().Pair();
                // fix-form-hp-0140: containers the game's update cannot change by itself (a form that ended or started
                // below full life) get the game's own refresh (FormGaugeSteps::Containers).
                const auto stuck_refresh = [&] {
                    CoopLifeGauge::TheRefresher().Want(SteadyMs());
                    if (s.form_steps.Heals() <= 4) {
                        LOG_INFO(Core, "coop: enemy form: form gauge: the containers are stuck (gauge {} of {}, shown "
                                       "{:.0f} of {:.0f}, {}): the game's refresh asked",
                                 now.life, now.max, now.shown_life, now.shown_max, pair ? "a form on" : "after a form");
                    }
                };
                if (!pair) {
                    s.form_look = 0;
                    if (!CoopLifeGauge::TheFormGauge().TakeEnd()) {
                        if (read && s.form_steps.DecideEnd(now) == CoopLifeGauge::FormGaugeSteps::Write::kRefresh) {
                            stuck_refresh();
                        }
                        return;
                    }
                    s.form_steps.StartEndWatch();
                    const auto link = CoopObjects::OurLife();
                    LOG_INFO(Core, "coop: enemy form: form gauge: the form ended: the game's update takes Link's {} of {} "
                                   "back in (gauge {} of {}, shown {:.0f} of {:.0f}; no write of ours)",
                             link ? link->life : -1, link ? link->max : -1, read ? now.life : -1, read ? now.max : -1,
                             now.shown_life, now.shown_max);
                    return;
                }
                if (!read) return;
                // A314 (lane NEXT2-233: a form of 4 life drew 1 red and 19 white hearts, no "stuck" line): which word it is.
                if (++s.form_look == 120) {
                    LOG_INFO(Core, "coop: enemy form: form gauge: after 120 frames: form {} of {}, gauge {} of {}, shown "
                                   "{:.0f} of {:.0f}, container timer {:.0f}", pair->life, pair->max, now.life, now.max,
                             now.shown_life, now.shown_max, now.container_timer);
                }
                if (s.form_steps.Decide(now, *pair) == CoopLifeGauge::FormGaugeSteps::Write::kNone) return;
                if (CoopLifeGauge::Holds(now, *pair)) {
                    stuck_refresh();
                    return;
                }
                CoopLifeGauge::TheRefresher().Want(SteadyMs());
                if (s.form_steps.Heals() <= 2) {
                    LOG_INFO(Core, "coop: enemy form: form gauge: the gauge holds {} of {}, not the form's {} of {}: the "
                                   "game's refresh asked (it takes the form's pair in)", now.life, now.max, pair->life,
                             pair->max);
                }
                if (s.form_steps.TakeFought()) {
                    LOG_WARNING(Core, "coop: enemy form: form gauge: STILL FOUGHT: {} refreshes (another intake takes "
                                      "Link's hearts in)", s.form_steps.Heals());
                }
            };
            Call next = Call::kNone;
            bool form_find_back = false;
            if (!after_call) {
                const bool idle = r.Idle();
                const bool due = base != 0 && CoopLifeGauge::TheRefresher().Due(SteadyMs());
                // owner5b U5: the magic gauge's half only for a co-op write of MP / MPMax (coop_life_gauge.h)
                const std::uint32_t magic_why = due ? CoopLifeGauge::TheRefresher().DueMagic() : 0u;
                next = r.Frame(due, base != 0 && CoopLifeGauge::TheRefresher().InPlay(), magic_why != 0);
                if (magic_why != 0) {
                    ++s.magic_asks;
                    LOG_INFO(Core, "coop: life gauge: magic start asked ({} written by co-op; {} so far)",
                             magic_why == CoopLifeGauge::kMP ? "MP" : "MPMax", s.magic_asks);
                } else if (due) {
                    LOG_INFO(Core, "coop: life gauge: refresh asked for hearts only (no magic flag written): the "
                                   "magic gauge is left alone");
                }
                if (idle) s.max_before = -1;
                s.form_find = false;
                if (next == Call::kNone && base != 0 && CoopLifeGauge::TheRefresher().InPlay() &&
                    (CoopLifeGauge::TheFormGauge().Pair() || CoopLifeGauge::TheFormGauge().EndPending() ||
                     s.form_steps.Watching())) {
                    s.form_find = true;  // the Runner has nothing this frame: FormGauge's own lookup
                    next = Call::kFind;
                }
            } else if (std::exchange(s.form_find, false)) {
                // FormGauge's own HUD lookup returned (the Runner asked nothing this frame).
                form_find_back = true;
                const std::uint64_t hud = result;
                form_words(hud ? u64_at(hud + lg::kHudHearts) : 0);
            } else {
                // The call asked last returned: the HUD lookup or a gauge call.
                if (r.Asked() == Call::kFind) {
                    const std::uint64_t hud = result;
                    const std::uint64_t hearts = hud ? u64_at(hud + lg::kHudHearts) : 0;
                    if (hearts != 0 && s.max_before < 0) s.max_before = s32_at(hearts + lg::kGaugeMax);
                    next = r.Found(hud, hearts, hud ? u64_at(hud + lg::kHudMagic) : 0);
                    form_words(hearts);
                } else {
                    next = r.Returned(result);
                }
            }
            if (form_find_back) return std::nullopt;
            std::uint64_t registry = 0;
            if (next == Call::kFind && (registry = u64_at(u64_at(base + lg::kHudRegistry))) == 0) {
                if (s.form_find) {
                    s.form_find = false;  // no HUD registry now (a load): no lookup
                    return std::nullopt;
                }
                next = r.Found(0, 0, 0);  // no HUD registry now (a load): as no HUD
            }
            switch (r.TakeEvent()) {
            case Event::kStarted:
                s.state_start = magic_state(r.Magic());
                LOG_INFO(Core, "coop: life gauge: started: HUD max {}, magic state 0x{:02x} timer {:.0f} ({})",
                         s32_at(r.Hearts() + lg::kGaugeMax), s.state_start < 0 ? 0 : s.state_start,
                         magic_timer(r.Magic()), r.UsesMagic() ? "with the magic half" : "hearts only");
                break;
            case Event::kEnded: {
                const std::uint64_t hearts = r.Hearts();
                float shown = 0.0f;
                if (!guest.Read(hearts + lg::kGaugeShownMax, &shown, sizeof shown)) shown = -1.0f;
                const auto link = CoopObjects::OurLife();
                const int state_end = magic_state(r.Magic());
                LOG_INFO(Core,
                         "coop: life gauge: the game's refresh ran: HUD max {} -> {} (shown {}), life {}; our Link's "
                         "life {} of {} (quarter hearts); hearts {} frames, magic {} frames, magic state 0x{:02x} -> "
                         "0x{:02x} timer {:.0f}",
                         s.max_before, s32_at(hearts + lg::kGaugeMax), shown, s32_at(hearts + lg::kGaugeLife),
                         link ? link->life : -1, link ? link->max : -1, r.HeartsFrames(), r.MagicFrames(),
                         s.state_start < 0 ? 0 : s.state_start, state_end < 0 ? 0 : state_end,
                         magic_timer(r.Magic()));
                s.max_before = -1;
                break;
            }
            case Event::kNoGauge:
                LOG_INFO(Core, "coop: life gauge: no HUD or heart gauge now: not refreshed");
                s.max_before = -1;
                break;
            case Event::kDropped:
                LOG_INFO(Core, "coop: life gauge: the HUD changed (a scene load) after {} hearts / {} magic frames: "
                               "stopped", r.HeartsFrames(), r.MagicFrames());
                s.max_before = -1;
                break;
            case Event::kCapped:
                LOG_WARNING(Core, "coop: life gauge: the hearts step did not end in {} frames (magic {} frames, state "
                                  "0x{:02x}): stopped", CoopLifeGauge::Runner::kMostStepFrames, r.MagicFrames(),
                            std::max(0, magic_state(r.Magic())));
                s.max_before = -1;
                break;
            case Event::kNone:
                break;
            }
            CoopPuppet::Call c;
            switch (next) {
            case Call::kFind:
                c.function = base + lg::kFindByHash;
                c.x[0] = registry;
                c.x[1] = lg::kHudHash;
                break;
            case Call::kHeartsStart:
                c.function = base + lg::kHeartsRefresh;
                c.x[0] = r.Hearts();
                break;
            case Call::kMagicStart:
                c.function = base + lg::kMagicRefresh;
                c.x[0] = r.Magic();
                break;
            case Call::kHeartsStep:
                c.function = base + lg::kHeartsStep;
                c.x[0] = r.Hearts();
                break;
            case Call::kMagicStep:
                c.function = base + lg::kMagicStep;
                c.x[0] = r.Magic();
                break;
            case Call::kNone: return std::nullopt;
            }
            return c;
        });
    }
private:

    std::optional<std::optional<std::uint32_t>> TakeColor() {
        std::lock_guard lock(color_mutex_);
        return std::exchange(color_change_, std::nullopt);
    }

    // The overlay's draw list for `view`'s players through `camera` (`c`: the camera as the overlay takes it). The
    // game's matrix is row-major and maps world to clip; the overlay takes column-major view and projection, so the
    // view is identity. Clip y is turned to point up the picture, as the overlay expects. Any thread (overlay_ keeps
    // nothing between builds).
    coop::overlay::Result Project(const FrameView& view, const CoopCamera::Frame& camera,
                                  coop::overlay::Camera& c) const {
        FillCamera(camera, flip_y_, c);

        auto players = view.others;
        std::erase_if(players, [&](const coop::overlay::Shown& s) {
            return std::find(view.hidden.begin(), view.hidden.end(), s.number) != view.hidden.end();
        });
        // Row 430: a tag sits over the copy as it is drawn here (in the hands while carried, on its throw), not over
        // its player's network place; no fresh drawn copy: the network place, as before. Tags only (the voice and
        // the map keep the network place).
        for (auto& s : players) {
            // fix-form-copy-tag-marker-0143: a formed player's place is already their form copy's (OnFrame): their
            // hidden Link copy's last drawn place (fresh for kShownFreshMs after the hide) never moves the tag back.
            if (CoopFormCopiesGame::ShownCopyOf(s.number)) continue;
            if (const auto shown = CoopPuppet::ShownPlace(s.number)) {
                s.position = {(*shown)[0], (*shown)[1], (*shown)[2]};
            }
        }
        if (debug_camera_ && view.position) {
            players.push_back({0, "you", *view.position, view.scene, 1.0f, HeadHeight(view.age)});
        }
        return overlay_.build(c, view.scene.value_or(""), players);
    }

    static Markers ToMarkers(const coop::overlay::Result& result, float width, float height) {
        Markers markers;
        markers.width = width;
        markers.height = height;
        for (const auto& item : result.items) {
            Marker m;
            m.x = item.marker.x;
            m.y = item.marker.y;
            m.size = item.marker.size;
            m.alpha = item.alpha;
            m.edge = item.edge;
            m.arrow_angle = item.arrow_angle;
            m.self = item.number == 0;
            m.tag = item.tag.text;
            m.tag_x = item.tag.x;
            m.tag_y = item.tag.y;
            m.tag_below = item.tag.below;
            m.tag_head = item.tag.head;
            markers.items.push_back(std::move(m));
        }
        return markers;
    }

    // Projects the players with the camera the renderer found (coop_camera.h).
    // Without one, view.markers stays empty and only the panel shows.
    void Place(FrameView& view) {
        CoopCamera::SetWanted(view.game);
        if (!view.game) {
            return;
        }
        // tags-jitter-0121: the finished frame's camera moved by how the game's view changed since (CoopCamera::Now).
        CoopCamera::Rebased how = CoopCamera::Rebased::none;
        const auto camera = CoopCamera::Now(&how);
        const bool fresh = CoopCamera::Fresh(camera_fresh_, camera, view.at, view.present);   // (row 394: no blink on a hitch)
        if (const unsigned bit = 1u << static_cast<unsigned>(how); fresh && !(rebased_said_ & bit)) {
            rebased_said_ |= bit;   // (each once: a camera cut is refused for a frame or two, every door)
            LOG_INFO(Core, "coop: camera: {}", how == CoopCamera::Rebased::rebased
                ? "the renderer's last frame moved by how the game's view (hos_coop_view) changed since it was drawn"
                : how == CoopCamera::Rebased::refused
                    ? "the game's view is not the renderer's camera a frame on: placed by the renderer's last frame"
                    : "placed by the renderer's last frame (no view from the game)");
        }
        if (fresh != camera_seen_) {
            camera_seen_ = fresh;
            if (fresh) {
                LOG_INFO(Core, "coop: camera found ({}x{}, clip y {}), markers on",
                         camera->width, camera->height, camera->y_down ? "down" : "up");
            } else {
                LOG_INFO(Core, "coop: camera lost, markers off");
            }
        }
        const bool log = debug_camera_ && debug_log_.Due(CoopEvery::NowUs());
        if (!fresh) {
            view.camera_note = "markers: no camera";
            if (log) {
                LOG_INFO(Core, "coop: camera debug: no camera");
            }
            return;
        }

        coop::overlay::Camera c;
        const auto result = Project(view, *camera, c);
        if (result.error != coop::overlay::Error::none) {
            view.camera_note = "markers: bad camera matrix";
            if (log) {
                LOG_INFO(Core, "coop: camera debug: matrix not finite");
            }
            return;
        }
        char buf[96];
        std::snprintf(buf, sizeof(buf), "markers: on (camera %.0fx%.0f%s)", camera->width,
                      camera->height, debug_camera_ ? ", debug" : "");
        view.camera_note = buf;

        view.markers = ToMarkers(result, camera->width, camera->height);

        if (log) {
            LogSelf(view, *camera, c, result);
            for (const auto& other : view.others) {
                std::string where = "not drawn";
                for (const auto& item : result.items) {
                    if (item.number == other.number) {
                        where = fmt::format("at {:.0f},{:.0f}{}", item.marker.x, item.marker.y,
                                            item.edge ? " (edge arrow)" : "");
                    }
                }
                for (const auto& skipped : result.skipped) {
                    if (skipped.number == other.number) {
                        where = std::string("skipped: ") + WhyText(skipped.why);
                    }
                }
                LOG_INFO(Core, "coop: camera debug: P{} at ({:.1f}, {:.1f}, {:.1f}) {}",
                         other.number, other.position[0], other.position[1], other.position[2],
                         where);
            }
        }
    }

    // LICHII_COOP_DEBUG_CAMERA: where the local player lands on screen. With
    // the right matrix, the marker labelled "you" sits on Link.
    static void LogSelf(const FrameView& view, const CoopCamera::Frame& camera,
                        const coop::overlay::Camera& c, const coop::overlay::Result& result) {
        if (!view.position) {
            LOG_INFO(Core, "coop: camera debug: own position not readable");
            return;
        }
        const auto& p = *view.position;
        float clip[4];
        for (int row = 0; row < 4; ++row) {
            clip[row] = c.projection[0 * 4 + row] * p[0] + c.projection[1 * 4 + row] * p[1] +
                        c.projection[2 * 4 + row] * p[2] + c.projection[3 * 4 + row];
        }
        std::string where = "not drawn";
        for (const auto& item : result.items) {
            if (item.number == 0) {
                char buf[96];
                std::snprintf(buf, sizeof(buf), "at %.0f,%.0f of %.0fx%.0f%s", item.marker.x,
                              item.marker.y, camera.width, camera.height,
                              item.edge ? " (edge arrow)" : "");
                where = buf;
            }
        }
        for (const auto& s : result.skipped) {
            if (s.number == 0) {
                where = std::string("skipped: ") + WhyText(s.why);
            }
        }
        LOG_INFO(Core,
                 "coop: camera debug: you at ({:.1f}, {:.1f}, {:.1f}) clip ({:.3f}, {:.3f}, "
                 "{:.3f}, {:.3f}) {}",
                 p[0], p[1], p[2], clip[0], clip[1], clip[2], clip[3], where);
    }

    // G1: an event our own Link is in (coop/host/event_owner.hpp our_link_in_event).
    static bool OurLinkInEvent(const std::optional<coop::host::PlayerReading>& reading) {
        return reading && coop::host::our_link_in_event(reading->event_running.value_or(false), reading->event_whose);
    }

    std::optional<coop::host::PlayerReading> Read(Core::System& system, FrameView& view) {
        auto* process = system.ApplicationProcess();
        if (process == nullptr) {
            view.game_note = "no game";
            build_warned_ = nullptr;  // the next game start warns again
            scanned_ = nullptr;       // and is scanned again
            return std::nullopt;
        }
        if (system.GetApplicationProcessProgramID() != kOcarinaProgramId) {
            view.game_note = "not Ocarina of Time";
            return std::nullopt;
        }
        const auto build = Hex(system.GetApplicationProcessBuildID(), 8);
        // Issue 97: the signature scan, once per game start (coop_game_scan.h).
        if (scanned_ != process) {
            scanned_ = process;
            scan_runs_ = ScanBuild(system, process, build);
        }
        if (CoopGameBuild::Find(build) == nullptr && !scan_runs_) {
            view.game_note = CoopGameBuild::PanelRefusal(build);
            if (build_warned_ != process) {
                build_warned_ = process;  // once per game start
                LOG_WARNING(Core, "coop: {}", CoopGameBuild::LogRefusal(build));
            }
            return std::nullopt;
        }
        if (process != process_) {
            process_ = process;
            base_ = FindMain(system, process);
            UseLifeGaugeCaller(base_);  // (the gauge caller made before the game was known: its main now)
            LOG_INFO(Core, "coop: game build {}, main at {:#x}", build, base_);
            if (debug_camera_) {
                for (const auto& [address, name] : Modules(system, process)) {
                    LOG_INFO(Core, "coop: debug: module {} at {:#x}", name, address);
                }
            }
            // A new game process: its first status goes again.
            session_->reset();
            flag_debug_.Reset();
        }
        view.game = true;
        EmulatorMemory memory(system.ApplicationMemory(), base_);
        coop::host::PlayerReader reader(memory, &drawn_state_, &as_vars_memo_);
        auto reading = reader.read();
        if (!reading) {
            ++read_misses_;
            read_miss_step_ = reader.miss() != nullptr ? reader.miss() : "the place read but not plausible";
        }
        // sword-3: the sword and shield as the game's own query has them
        // (coop_puppet_own.h), not as the passing request byte was seen.
        if (reading && reading->equipment && reading->equipment->drawn) {
            reading->equipment->drawn =
                CoopPuppetOwn::TheDrawn().Apply(*reading->equipment->drawn, CoopPuppetOwn::NowMs());
        }
        // Native puppets phase 3: lifted, what our Link plays is logged (design-carry-free-actions P3: sent unchanged).
        CoopLiftPlayerGame::CarriedPose(reading);
        // fix-form-target-player-0142: while our enemy form is live, our place is the form's (its root, published by
        // the forms caller each frame), never our hidden Link's kLeadM / ZL-hold place ahead of it: the others put our
        // form's copy on this place every frame (CoopFormAnchor::SentPlace).
        if (reading) {
            if (const auto own = CoopNaviPos::TheOwnForm().Get()) {
                reading->position = CoopFormAnchor::SentPlace(reading->position, own->root);
            }
        }
        if (reading) {
            view.position = reading->position;
            view.link = reading->link_actor;   // (rca-trial-start-warp-0144: MapView::link)
            view.scene = reading->scene;
            view.age = reading->age;
            if (reading->scene) CoopKillGate::TheTable().SetScene(*reading->scene);  // (the count gate's hall rule)
            ApplyEventOwner(*reading);
            // PLAYER_STATUS's in_menu/paused (coop/host/sampler.hpp status_bits; docs/puppet.md "Away"; dead is the
            // reader's own, PlayerReader::read_life): the game's menu screens (Longshot's patch 0018: one of them in
            // front, f_802f1380's screens).
#ifdef COOP_HOOKSHOT
            if (const auto menu = CoopMapPage::MenuState()) {
                // A253: Game Over is dead for the others while its screen is up, whatever Life reads.
                reading->game_over = CoopMapPage::GameOverOpen(*menu).value_or(false);
                if (reading->game_over != game_over_) {
                    game_over_ = reading->game_over;
                    LOG_INFO(Core, "coop: status: the Game Over screen {}",
                             game_over_ ? "is up: dead for the others, our enemies go to them" : "is gone");
                }
            }
            if (const auto front = FrontMenuNow()) {
                reading->in_menu = front->open;
                // Row 164 follow-up (PR #316, pr-navi-01112): the quick-switch item menu (UIShortCutScreen) stops the
                // world as the pause menu does (FrontMenuNow). A menu in front: in_menu, and paused out of our
                // events (status_bits).
                const bool quick = front->quick;
                // Row 299: the world runs under the menu (the host's "World runs in menus", CoopPauseWorld): not away.
                reading->menu_world_runs = reading->in_menu.value_or(false) && CoopPauseWorld::WorldRuns();
                menu_world_runs_ = reading->menu_world_runs;
                if (quick != quick_switch_) {
                    // fix-discord-u12 (player log #531): the R item choice acts on "the player" by M+0x480; whether
                    // it names our Link as the menu opens (a 'no' here and a stuck left / right = that slot).
                    const int id_ours = CoopPuppet::PlayerIdOurs();
                    LOG_INFO(Core, "coop: status: the quick-switch item menu {}{}",
                             !quick                     ? "closed"
                             : reading->menu_world_runs ? "is open: in a menu, the world runs"
                                                        : "is open: in a menu, paused for the others",
                             !quick          ? ""
                             : id_ours == 1  ? " (player id M+0x480 ours: yes)"
                             : id_ours == 0  ? " (player id M+0x480 ours: NO)"
                                             : " (player id M+0x480 ours: ?)");
                    quick_switch_ = quick;
                }
            }
#endif
            // PR #316's WorldStill (coop/host/sampler.hpp): our world read as standing still from our Link's held
            // animation frame. Opt-in only, LICHII_COOP_STILL=1 (pr-navi-01112): many moves hold a frame while the
            // world runs (aiming, a ledge, a ladder, frozen in ice, held by a Like-Like, a shock), and as `paused`
            // each would hand a boss away after fight_owner_paused_us. The quick-switch menu is read above.
            static const bool still_on = coop::host::world_still_on(std::getenv("LICHII_COOP_STILL"));
            if (still_on) {
                const bool was = world_still_.still();
                // pr-navi-01112: our Link lifted by another player's (native puppets phase 3) is not judged: its
                // reading plays the carried pose ('Eaten' at frame 0, CarriedPose above), which stands still
                // whenever its carrier does, while our world runs.
                const bool carried = CoopLiftPlayerGame::Carried();
                reading->world_still = world_still_.step(
                    carried || !reading->animation ? nullptr : &*reading->animation, reading->position,
                    reading->event_running.value_or(false), CoopEvery::NowUs());
                if (reading->world_still != was && !reading->in_menu.value_or(false)) {
                    LOG_INFO(Core, "coop: status: our world {} (Link's '{}' at frame {:.1f}): {}",
                             reading->world_still ? "stands still with no menu named" : "runs again",
                             reading->animation ? reading->animation->name : std::string(),
                             reading->animation ? reading->animation->frame : 0.0f,
                             reading->world_still ? "standing still for the others (a stall)"
                                                  : "playing");
                }
            }
            // design-enemy-status-looks P2: our shown body's bad condition (the objects walk's read), component 13.
            reading->status = CoopStatus::TheOurStatus().Get();
            {  // twinrova-beam-both: what our Mirror Shield shot, components 14 and 15.
                const auto now_ms = static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
                    std::chrono::steady_clock::now().time_since_epoch()).count());
                reading->shield_shots = CoopShieldShots::TheShields().Ours(now_ms);
                reading->shield_shot_bodies = CoopShieldShots::TheShields().OurBodies(now_ms);
            }
            // design-trial-upgrade-aura-0144 P2: the upgrade looks our Link wears (0: none), PLAYER_EQUIP component 20.
            // Always set, 0 too, so a look that goes is cleared on the others (an unset field is kept by the merge).
            if (reading->equipment) reading->equipment->aura = CoopRogueAuraGame::Shown();
        }
        return reading;
    }


    // The loader's own list (the NSOs it loaded, by file name), else the
    // modules found in memory by their path names. Fritchii v5 maps Ocarina's
    // code so that the memory search finds nothing, and the emulator's
    // FindMainModuleEntrypoint then gives the code region start (0x8000000),
    // not main; its own Ocarina code (svc_nx2_oot_present.cpp) does the same.
    static Loader::AppLoader::Modules Modules(Core::System& system, Kernel::KProcess* process) {
        Loader::AppLoader::Modules modules;
        if (system.GetAppLoader().ReadNSOModules(modules) != Loader::ResultStatus::Success ||
            modules.empty()) {
            modules = Core::FindModules(process);
        }
        return modules;
    }

    // Issue 97: scans main for the offsets (coop_game_scan.h) and logs what it
    // found. True when co-op may run on a build the table does not know:
    // every offset found once and equal to the 1.1.1 ones, since the readers
    // still use those (docs/game-builds.md). A known build runs on its table
    // whatever the scan says; the log then shows whether the scan agrees.
    static std::string Join(const std::vector<std::string>& parts) {
        std::string out;
        for (const auto& part : parts) {
            out += (out.empty() ? "" : ", ") + part;
        }
        return out;
    }

    static bool ScanBuild(Core::System& system, Kernel::KProcess* process,
                          const std::string& build) {
        const auto* known = CoopGameBuild::Find(build);
        // A known build runs on its table; the scan there only checks itself.
        // LICHII_COOP_SCAN=0 leaves that check out (unknown builds still scan).
        if (const char* env = std::getenv("LICHII_COOP_SCAN");
            known != nullptr && env != nullptr && std::string_view(env) == "0") {
            return false;
        }
        const u64 base = FindMain(system, process);
        auto& memory = system.ApplicationMemory();
        u32 mod0 = 0;
        if (base == 0 || !memory.ReadBlockUnsafe(base + 4, &mod0, sizeof(mod0))) {
            LOG_WARNING(Core, "coop: build {}: scan skipped, main not readable", build);
            return false;
        }
        const u64 rodata = CoopGameScan::RodataStart(mod0);
        // Range first: a bad MOD0 word must not size a 4 GB buffer.
        if (rodata == 0 || rodata > 0x10000000) {
            LOG_WARNING(Core, "coop: build {}: scan skipped, rodata at {:#x} is not sensible",
                        build, rodata);
            return false;
        }
        std::vector<u32> text(rodata / 4);
        if (!memory.ReadBlockUnsafe(base, text.data(), text.size() * 4)) {
            LOG_WARNING(Core, "coop: build {}: scan skipped, main's code ({:#x} bytes) not readable",
                        build, rodata);
            return false;
        }
        const auto start = std::chrono::steady_clock::now();
        const auto result = CoopGameScan::Scan(
            text.data(), text.size(), rodata, [&](u64 slot) -> std::optional<u64> {
                u64 value = 0;
                if (!memory.ReadBlockUnsafe(base + slot, &value, sizeof(value)) || value < base) {
                    return std::nullopt;
                }
                return value - base;
            });
        const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                            std::chrono::steady_clock::now() - start).count();
        if (!result.Complete()) {
            LOG_WARNING(Core, "coop: build {}: scan did not find {} of {} offsets: {} ({} ms)", build,
                        result.missing.size(), std::size(CoopGameScan::kPatterns),
                        CoopGameScan::MissingText(result.missing), ms);
            return false;
        }
        const auto diff = CoopGameScan::Differences(result.main, CoopGameBuild::kPrimary.main);
        if (known != nullptr) {
            const auto own = CoopGameScan::Differences(result.main, known->main);
            if (own.empty()) {
                LOG_INFO(Core, "coop: build {}: offsets by scan match the table ({} patterns, {} ms)",
                         build, std::size(CoopGameScan::kPatterns), ms);
            } else {
                LOG_WARNING(Core, "coop: build {}: scan differs from the table, the table is used: {}",
                            build, Join(own));
            }
            return false;
        }
        if (diff.empty()) {
            // Partial: the loader patch (puppets, svc hooks) and the object,
            // drop and spawn readers still want build 1.1.1 by id, and HELLO
            // names 1.1.1 (docs/game-builds.md).
            LOG_INFO(Core,
                     "coop: build {}: offsets by scan ({} ms); partial co-op: position, scene and "
                     "flags only, no puppets, objects, drops or spawns on this build",
                     build, ms);
            return true;
        }
        // Found, but elsewhere than in 1.1.1: log them so a table entry can be
        // made (docs/game-builds.md, steps for one new build).
        LOG_WARNING(Core, "coop: build {}: offsets by scan differ from 1.1.1, co-op stays off until "
                          "the readers use them: {}",
                    build, Join(diff));
        return false;
    }

    static u64 FindMain(Core::System& system, Kernel::KProcess* process) {
        for (const auto& [address, name] : Modules(system, process)) {
            if (name == "main" || name.starts_with("main.")) {
                return address;
            }
        }
        return GetInteger(Core::FindMainModuleEntrypoint(process));
    }

    void Run() {
        auto last_state = coop::net::State::idle;
        // Row 544: never behind the game's own threads (coop::net::raise_network_thread_priority).
        if (coop::net::raise_network_thread_priority()) {
            LOG_INFO(Core, "coop: network thread at the game's highest thread priority");
        }
        std::uint64_t round_ms = 0;  // when the last round began (SteadyMs)
        while (!stop_) {
            // Row 544: a round that began kLateRoundMs or more after the last one: this thread did not run (a long load
            // or a busy PC kept it off every core, or the network lock was held: the slow hold line says by whom).
            const std::uint64_t now_round_ms = SteadyMs();
            if (round_ms != 0 && now_round_ms - std::min(now_round_ms, round_ms) >= kLateRoundMs) {
                const std::uint64_t late = now_round_ms - round_ms;
                held_up_ms_ = std::max(held_up_ms_, late);
                LOG_WARNING(Core, "coop: this game's network thread ran {} ms late (a long load or a busy PC held it up)",
                            late);
            }
            round_ms = now_round_ms;
            // fix-native-adopt-freeze-0144: a stalled game main thread named from here (it cannot log itself).
            if (const auto line = CoopFreezeWatch::The().Check(now_round_ms)) {
                if (line->problem) LOG_WARNING(Core, "{}", line->text);
                else LOG_INFO(Core, "{}", line->text);   // (the whole picture stood still a while)
            }
            if (const auto slow = session_->take_slow_hold()) {
                LOG_WARNING(Core, "coop: the network lock was held {} ms by {}", slow->ms, slow->where);
            }
            session_->set_held(g_game_held.load(std::memory_order_relaxed));  // SetHeld
            session_->service();
            // fix-net-stall-drop-0143: a late round read the server's packets before the link was judged.
            if (const auto [kept, late] = session_->with_client([](coop::net::Client& c) {
                    return std::pair{c.late_rounds_kept(), c.last_late_round_ms()};
                });
                kept != late_kept_logged_) {
                late_kept_logged_ = kept;
                LOG_INFO(Core, "coop: this game's network round came {} ms late: the server's packets were read "
                               "before the link was judged, so it was kept", late);
            }
            session_->with_client([](coop::net::Client& c) { CoopPose::Send(c, SteadyMs()); });
            RoomView room = session_->with_client([&](coop::net::Client& c) {
                SayLeft(c);
                return RoomView{c.state(), c.player_number(), c.round_trip_us(), c.players(),
                                note_, c.encrypted()};
            });
            if (room.state != last_state) {
                last_state = room.state;
                LOG_INFO(Core, "coop: {}", coop::net::to_string(last_state));
                if (last_state == coop::net::State::connected) {
                    LOG_INFO(Core, "coop: traffic {}", room.encrypted
                                                           ? "encrypted"
                                                           : "NOT encrypted (should never happen: the client joins only encrypted servers)");
                }
            }
            // Issue 108: each REFUSED name taken asked again, so a log shows
            // the retries (every name_taken_retry_ms, at least 100 ms apart)
            // and when the window ends.
            // Counted from the start of each window (the client's count is a total).
            const auto [name_retries, name_retrying] = session_->with_client([](coop::net::Client& c) {
                return std::pair{c.name_taken_retries(), c.retrying_name_taken()};
            });
            if (name_retries != name_retries_logged_) {
                name_retries_logged_ = name_retries;
                LOG_INFO(Core, "coop: name {} is in use on the server; asking again (retry {})",
                         session_->with_client([](coop::net::Client& c) { return c.nickname(); }),
                         name_retries - name_retries_base_);
            }
            if (!name_retrying) name_retries_base_ = name_retries;
            // Issue 143: the server PINGs every 250 ms. Seconds without a
            // packet while connected means its packets do not reach us.
            if (room.state == coop::net::State::connected) {
                const auto link = session_->with_client([](coop::net::Client& c) { return c.link(); });
                if (link.quiet_ms < kQuietWarnMs / 3) held_up_ms_ = 0;  // (a quiet spell's own hold-ups only)
                if (!quiet_warned_ && link.quiet_ms >= kQuietWarnMs) {
                    quiet_warned_ = true;
                    // Row 544: the firewall advice only where it fits. The hosting game's own server is on this PC, never
                    // behind a firewall or VPN, and a spell this thread itself was held up through is not the line. (Not
                    // the address: a guest's join helper is 127.0.0.1 too, and the host behind it may be far away.)
                    const bool on_this_pc = settings_.hosting;
                    const std::string why =
                        held_up_ms_ >= kLateRoundMs
                            ? "this game's network thread was held up " + std::to_string(held_up_ms_) +
                                  " ms (a long load or a busy PC), not the network"
                        : on_this_pc ? std::string("the server runs on this PC, so not a firewall or VPN: its "
                                                   "thread was held up (a long load or a busy PC)")
                                     : std::string("the hosting game may be held up (the link waits 30 s for it), "
                                                   "or a firewall or VPN may be dropping them (docs/setup.md, "
                                                   "Troubleshooting)");
                    LOG_WARNING(Core,
                                "coop: no packets from the server for {} ms (round trip {} ms, "
                                "loss {}%, datagram {} bytes): {}",
                                link.quiet_ms, link.round_trip_ms, link.loss_percent, link.mtu, why);
                } else if (quiet_warned_ && link.quiet_ms < kQuietWarnMs / 3) {
                    quiet_warned_ = false;
                    LOG_INFO(Core, "coop: packets from the server again");
                }
            } else {
                quiet_warned_ = false;
            }
            // design-net-stats-line: one "coop: net:" line every kNetLineMs while joined, and one last line for the part
            // played when the connection ends. Solo (never connected): nothing is counted or written.
            {
                const std::uint64_t now_ms = SteadyMs();
                const bool joined = room.state == coop::net::State::connected;
                if (joined && net_line_ms_ == 0) {
                    net_line_ms_ = now_ms;
                } else if (net_line_ms_ != 0 && (!joined || now_ms - std::min(now_ms, net_line_ms_) >= kNetLineMs)) {
                    LogNetLine(now_ms - std::min(now_ms, net_line_ms_));
                    net_line_ms_ = joined ? now_ms : 0;
                }
            }
            {
                std::lock_guard view(view_mutex_);
                room_ = std::move(room);
            }
            session_->wait(2);
        }
        if (net_line_ms_ != 0) {  // the session stops while joined: the last line
            const std::uint64_t now_ms = SteadyMs();
            LogNetLine(now_ms - std::min(now_ms, net_line_ms_));
            net_line_ms_ = 0;
        }
        session_->with_client([&](coop::net::Client& c) {
            // fix-client-disconnect-why-0152: this game's own end of a link that was up (an end the client saw was
            // logged then, and cleared link_up_ms_).
            if (link_up_ms_ != 0 && c.state() == coop::net::State::connected) {
                const std::uint64_t now_ms = SteadyMs();
                LOG_INFO(Core, "{}", coop::net::link_left_line(static_cast<std::uint32_t>(std::min<std::uint64_t>(
                                                                   now_ms - std::min(now_ms, link_up_ms_), 0xffffffffu)),
                                                               c.way()));
            }
            link_up_ms_ = 0;
            c.stop();
            c.service(0);
            // Solo after a session: nothing of it stays (OnSessionEvent). Told once however it ended (own Leave, the
            // host ended it, kicked, banned); a lost link was told by the client (rca-mp-tab-after-host-left-0144).
            if (const auto end = leave_told_.Take(); end.tell) {
                coop::net::Event left;
                left.kind = coop::net::EventKind::disconnected;
                OnSessionEvent(left, c, true, end.after_refused);
            }
        });
        if (!quiet_) {
            LOG_INFO(Core, "coop: stopped");
        }
    }

    // design-net-stats-line: the "coop: net:" line for the last `ms` (coop/net/traffic.hpp). Network thread (Run), outside
    // every lock: the network lock, then the presence lock, one at a time (as the lobby rows do).
    void LogNetLine(std::uint64_t ms) {
        struct Net {
            coop::net::Traffic traffic;
            coop::net::LinkInfo link;
            std::optional<std::uint64_t> round_trip_us;
            std::uint64_t server_now_us;
            std::vector<coop::net::Player> players;
            coop::net::ClockMoves clock;  // design-sync-smoothness-0152 P0
        };
        Net net = session_->with_client([](coop::net::Client& c) {
            const bool on = c.state() == coop::net::State::connected;
            return Net{c.traffic(), c.link(), c.round_trip_us(), on ? c.server_now_us() : 0, c.players(),
                       c.take_clock_moves()};
        });
        coop::net::TrafficLineExtras extras;
        extras.ms = ms;
        if (net.round_trip_us) extras.round_trip_ms = static_cast<std::uint32_t>(*net.round_trip_us / 1000);
        extras.waiting_bytes = net.link.waiting_bytes;
        extras.queued_bytes = net.link.outgoing_bytes;
        session_->with_presence([&](coop::presence::Presence& p) {
            for (const auto& player : net.players) {
                if (player.self) continue;
                coop::net::TrafficLineExtras::Late late{player.number, std::nullopt};
                const auto* other = p.player(player.number);
                if (other != nullptr && !other->samples().empty() && net.server_now_us != 0) {
                    const auto t = other->samples().back().time.server_time_us;
                    const auto d = net.server_now_us > t ? net.server_now_us - t : 0;
                    late.ms = static_cast<std::uint32_t>(std::min<std::uint64_t>(d / 1000, 99999));
                }
                extras.late.push_back(late);
            }
        });
        LOG_INFO(Core, "coop: net: {}", coop::net::traffic_line(net.traffic, extras));
        // design-sync-smoothness-0152 P0: the smoothness counters for the same part (coop_smooth_stats.h).
        LOG_INFO(Core, "coop: smooth: {}",
                 CoopSmoothStats::Line(CoopSmoothStats::Instance().Take(), net.clock, ms));
        // build-sync-net-lanes-0144 P1: one line per lane (KB/s each way, skipped over the send cap, lost).
        for (const std::string& line : coop::net::lane_lines(net.traffic.lanes, ms)) {
            LOG_INFO(Core, "coop: net lane {}", line);
        }
    }

    // fix-client-disconnect-why-0152: why the link ended, in one line (link_end.hpp), and a warning when the same
    // cause ends it again and again (problem-report reads that as a problem). Network thread, as Log.
    void LogLinkEnd(const coop::net::Event& event) {
        const auto line = coop::net::link_end_line(event);
        if (!line) return;
        link_up_ms_ = 0;
        LOG_INFO(Core, "{}", *line);
        // One count for the whole game run: each join (auto-rejoin's too) is a new Coop, and an ended one's network
        // thread may still run beside it.
        static std::mutex loop_mutex;
        static coop::net::LinkEndLoop link_loop;
        std::lock_guard lock(loop_mutex);
        if (const auto loop = link_loop.note(coop::net::link_end_cause(event), SteadyMs())) {
            LOG_WARNING(Core, "{}", *loop);
        }
    }

    // What the session handled, for the log and the panel. Network thread,
    // under the session's network lock: it must not call with_client.
    void Log(const coop::net::Event& event) {
        using coop::net::EventKind;
        switch (event.kind) {
        case EventKind::welcomed:
        case EventKind::reconnected:
            LOG_INFO(Core, "coop: welcomed as player {} on {}:{}", event.welcome.player_number,
                     settings_.server, settings_.port);
            if (const auto line = coop::net::rejoin_try_line(event)) LOG_INFO(Core, "{}", *line);
            note_.clear();
            link_up_ms_ = SteadyMs();
            break;
        case EventKind::refused:
            note_ = coop::net::refuse_line(event);
            // (the log keeps its words for every reason but the host's own end)
            LOG_WARNING(Core, "coop: server {}{}",
                        event.refuse_reason == coop::protocol::RefuseReason::host_ended ? "" : "refused: ",
                        coop::net::refuse_text(event));
            LogLinkEnd(event);
            break;
        case EventKind::connect_failed:
            if (const auto line = coop::net::rejoin_try_line(event)) LOG_INFO(Core, "{}", *line);
            break;
        case EventKind::checking_seeds:   // (seed gate, docs/seed-gate.md)
            LOG_INFO(Core, "coop: the join waits until this game's mods are hashed (its randomizer seed goes in HELLO)");
            break;
        case EventKind::disconnected:
            // Issue 143: what the link looked like, so a report tells a
            // firewall or VPN (nothing heard for seconds) from a slow line.
            LOG_WARNING(Core,
                        "coop: connection lost; reconnecting (nothing from the server for {} ms, "
                        "round trip {} ms, loss {}%, datagram {} bytes, largest message sent {} "
                        "bytes, ENet waiting {} bytes, lost fragment bytes taken off its count {}; ended: {}, "
                        "on its {} way)",
                        event.link.quiet_ms, event.link.round_trip_ms, event.link.loss_percent,
                        event.link.mtu, event.link.largest_sent, event.link.waiting_bytes,
                        event.link.mended_bytes, coop::net::to_string(event.drop_reason),
                        event.link.on_steam_way ? "Steam" : "first");
            LogLinkEnd(event);
            break;
        case EventKind::link_loop:
            note_ = coop::net::link_loop_text(event);
            LOG_WARNING(Core, "{}", coop::net::link_loop_line(event));
            break;
        case EventKind::player_joined:
            LOG_INFO(Core, "coop: player {} '{}' joined", event.player, event.nickname);
            break;
        case EventKind::player_left:
            LOG_INFO(Core, "coop: player {} '{}' left", event.player, event.nickname);
            break;
        case EventKind::player_renamed:
            if (event.rename_refused) {
                LOG_INFO(Core, "coop: the server kept our name '{}': the new one is in use or not allowed",
                         event.nickname);
            } else if (event.text != event.nickname) {
                LOG_INFO(Core, "coop: player {} '{}' is now '{}'", event.player, event.text, event.nickname);
            }
            break;
        default:
            break;
        }
    }

    // Chat and room notices for the window's chat lines. Same thread and lock
    // as Log.
    void Chat(const coop::net::Event& event, const coop::net::Client& client) {
        using coop::net::EventKind;
        const auto name = [&](std::uint8_t number, const std::string& known) {
            if (!known.empty()) {
                return known;
            }
            for (const auto& p : client.players()) {
                if (p.number == number && !p.nickname.empty()) {
                    return p.nickname;
                }
            }
            return "P" + std::to_string(number);
        };
        switch (event.kind) {
        case EventKind::message:
            // design-ingame-bug-report-0153 phase 2A: another player's report went out (the module says it: TakeReportOffers)
            if (const auto* o = std::get_if<coop::protocol::ReportOffer>(&event.message);
                o && !CoopLobby::ChatHidden(o->player_number)) {
                KeepReportOffer({o->player_number, name(o->player_number, {}), o->id});
            }
            break;
        case EventKind::welcomed:
            welcomed_once_ = true;
            sources_reset_ = true;  // deku-sync-fix: read on the frame
            chat_.Add("joined as player " + std::to_string(event.welcome.player_number), true);
            break;
        case EventKind::reconnected:
            sources_reset_ = true;
            chat_.Add("reconnected as player " + std::to_string(event.welcome.player_number), true);
            break;
        case EventKind::link_loop: {   // fix-reconnect-loop-breaker-0152
            const std::string line = coop::net::link_loop_text(event) + ". Co-op stopped: choose Join again to retry.";
            chat_.Add(line, true);
            SoloNotice(line);   // (the menu ends this session a moment later, and its chat with it)
            left_hold_.Clear();
            break;
        }
        case EventKind::disconnected:
            if (event.last_try) break;   // (link_loop follows, and says it)
            // Row 260: dropped because too much waited to go (a line far slower than the game's traffic): said so.
            // fix-net-silent-drops-0143: the server could not send us a message: the rejoin brings it all again.
            chat_.Add(event.drop_reason == coop::net::DropReason::backlog
                          ? "connection too slow for the game's traffic, reconnecting"
                          : event.drop_reason == coop::net::DropReason::send_refused
                          ? "the server could not send this game a message, reconnecting"
                          : "connection lost, reconnecting",
                      true);
            break;
        case EventKind::refused: {
            const std::string line =
                note_.starts_with("refused: ") ? "server " + note_ : coop::net::refuse_notice(event);
            chat_.Add(line, true);
            // design-player-left-hold-0153: taken out of a session (kicked, banned, the host ended it): why stays
            // readable once the menu ended it, as link_loop's line does (refuse_notice names who did it).
            if (welcomed_once_) SoloNotice(line);
            left_hold_.Clear();
            break;
        }
        case EventKind::chat:
            LOG_INFO(Core, "{}", CoopChat::ReceivedNote(event.player, ++lines_in_, false));
            if (event.player == 0) {  // the server's own line (a vote, a kick: fix-public-automod-0144)
                if (coop::net::taken_out_words(event.text)) {   // (ours: the refusal right after it says it)
                    LOG_INFO(Core, "coop: the server's words why this game is taken out wait for its refusal's line");
                    break;
                }
                chat_.Add("server: " + event.text, true);
                break;
            }
            if (!CoopLobby::ChatHidden(event.player)) {  // the Lobby: muted by us
                chat_.Add(name(event.player, {}) + ": " + event.text, false, CoopChat::Channel::all, event.player, 0);
            }
            break;
        case EventKind::whisper:  // WHISPER: for us or a seat of our game; never logged as text
            LOG_INFO(Core, "{}", CoopChat::ReceivedNote(event.player, ++lines_in_, true));
            if (!CoopLobby::ChatHidden(event.player)) {  // the Lobby: muted by us
                last_whisperer_ = event.player;
                const bool ours = event.whisper_to == client.player_number();
                chat_.Add(name(event.player, {}) + " -> " + (ours ? std::string("you") : name(event.whisper_to, {})) +
                              ": " + event.text,
                          false, CoopChat::Channel::whisper, event.player, event.whisper_to);
            }
            break;
        case EventKind::player_joined:
            if (const auto who = name(event.player, event.nickname); left_hold_.Joined(who)) {
                chat_.Add(who + " joined", true);
            }
            break;
        case EventKind::player_left:
            // design-player-left-hold-0153: after a drop the line waits for their return (SayLeft).
            if (const auto who = name(event.player, event.nickname);
                left_hold_.Left(who, event.leave_reason, SteadyMs())) {
                chat_.Add(who + " left", true);
            }
            break;
        case EventKind::player_renamed:
            if (event.rename_refused) {
                chat_.Add("that name is in use here or not allowed: you are still " + event.nickname, true);
            } else if (event.text != event.nickname) {
                chat_.Add((event.player == client.player_number() ? std::string("you are") : event.text + " is") +
                              " now called " + event.nickname,
                          true);
            }
            break;
        default:
            break;
        }
    }

    // "X left" for whoever dropped and did not come back in time (coop_left_hold.h). Same thread and lock as Chat.
    void SayLeft(const coop::net::Client& client) {
        const auto here = [&](const std::string& who) {
            const auto& players = client.players();
            return std::any_of(players.begin(), players.end(), [&](const auto& p) { return p.nickname == who; });
        };
        for (const auto& who :
             left_hold_.Due(SteadyMs(), client.state() == coop::net::State::connected, here)) {
            chat_.Add(who + " left", true);
        }
    }

    static std::vector<OverlayLine> Compose(const RoomView& room, const FrameView& frame) {
        std::vector<OverlayLine> lines;
        char buf[160];
        const bool running = frame.at != Clock::time_point{} && Clock::now() - frame.at < kFrameStale;

        if (room.state == coop::net::State::connected) {
            std::string head = "Co-op: player " + std::to_string(room.self);
            if (room.round_trip_us) {
                std::snprintf(buf, sizeof(buf), ", ping %llu ms",
                              static_cast<unsigned long long>(*room.round_trip_us / 1000));
                head += buf;
            }
            if (CoopPvp::On()) {
                head += ", PvP on";
            }
            // Every session is encrypted (the client refuses a plain server).
            head += room.encrypted ? ", encrypted" : ", NOT encrypted";
            lines.push_back({head});
        } else {
            std::string head = "Co-op: " + std::string(coop::net::to_string(room.state));
            if (!room.note.empty()) {
                head += " (" + room.note + ")";
            }
            lines.push_back({head});
        }
        if (!running) {
            lines.push_back({"game not running", true});
        } else if (!frame.game) {
            lines.push_back({frame.game_note, true});
        } else if (!frame.position) {
            lines.push_back({"own position not readable", true});
        } else if (frame.scene) {
            lines.push_back({"you: " + *frame.scene, true});
        }
        if (running && frame.game && !frame.camera_note.empty()) {
            lines.push_back({frame.camera_note, true});
        }

        std::map<std::uint8_t, const coop::overlay::Shown*> shown;
        if (running) {
            for (const auto& s : frame.others) {
                shown[s.number] = &s;
            }
        }
        for (const auto& p : room.players) {
            if (p.self) {
                continue;
            }
            std::string text = "P" + std::to_string(p.number) + " " + p.nickname;
            const auto it = shown.find(p.number);
            if (it == shown.end() || it->second->fade <= 0.0f) {
                lines.push_back({text + ": no position", true});
                continue;
            }
            const auto& s = *it->second;
            text += ": " + s.scene.value_or("?");
            // Either era of one place counts (row 221).
            const bool same = s.scene && frame.scene && coop::protocol::same_place(*s.scene, *frame.scene);
            if (same && frame.position) {
                const auto& a = s.position;
                const auto& b = *frame.position;
                const double d = std::sqrt(double(a[0] - b[0]) * (a[0] - b[0]) +
                                           double(a[1] - b[1]) * (a[1] - b[1]) +
                                           double(a[2] - b[2]) * (a[2] - b[2]));
                std::snprintf(buf, sizeof(buf), ", %.0f units away", d);
                text += buf;
            }
            lines.push_back({text, !same});
        }
        return lines;
    }

    const Settings settings_;

    const bool debug_camera_;  // LICHII_COOP_DEBUG_CAMERA: mark yourself, log where
    const bool flip_y_;        // LICHII_COOP_CAMERA_FLIP_Y: if markers are upside down

    // Present thread only.
    coop::overlay::Overlay overlay_{MarkerSettings()};
    bool camera_seen_ = false;
    CoopFresh::Serial camera_fresh_;   // Place's (the present thread)
    unsigned rebased_said_ = 0;   // the CoopCamera::Rebased kinds Place logged (tags-jitter-0121)
    CoopEvery::Every debug_log_{kDebugLogUs};
    Kernel::KProcess* process_ = nullptr;
    u64 base_ = 0;
    Kernel::KProcess* scanned_ = nullptr;  // issue 97: the process last scanned
    bool scan_runs_ = false;               // its scan lets an unknown build run
    Kernel::KProcess* build_warned_ = nullptr;  // the process last warned about
    FlagDebug flag_debug_;  // LICHII_COOP_DEBUG_FLAGS and the other flag settings
    bool queue_sizes_logged_ = false;  // the game's flag queue sizes, logged once
    // Kept across frames: a drawn sword shows in the game's memory for a moment only.
    coop::host::PlayerReader::DrawnState drawn_state_{};
    coop::host::AsVarsMemo as_vars_memo_{};  // row 307: our Link's AS variable handles
    coop::host::WorldStill world_still_;  // row 164 follow-up: our world standing still with no menu named
    bool quick_switch_ = false;           // the quick-switch item menu was open at the last reading (its log line)
    bool game_over_ = false;              // A253: the Game Over screen was up at the last reading
    bool menu_world_runs_ = false;        // row 299: a menu in front with the world running at the last reading
    bool sharing_ = false;  // a flag list is shared; set by Begin
    CoopBoss::StaleBossFlags stale_boss_;  // issue 148: shut boss doors from older builds
    CoopBossBeaten::AliveDue boss_alive_;  // rows 159/669: BOSS_ALIVE due after our own save load until sent (host)
    CoopEndStage::Follower end_stage_;     // design-final-castle-escape-0152: into the escape with the party
    CoopEndStage::GateLeft end_gate_;      // fix-final-follow-escape-complete-0152: on the last field (GateLeftWant)
    CoopBossBeaten::Apply boss_beaten_;    // G2: a boss the group beat, given to a game that did not see it die
    std::string_view boss_shut_in_name_;  // issue 148: CoopBoss::ShutInFlag, and its hash
    std::uint32_t boss_shut_in_hash_ = 0;
    bool pickups_ = false;  // one-time pickups are shared (coop_pickups.h)
    bool item_pickups_ = false;  // ... and items are (fix-items-off-pickups-0144: chests, pickups, Skulltulas)
    std::optional<CoopPickups::OneTime> one_time_;  // the session's one-time list (rows 514/515: its heart lines)
    std::string one_time_why_;  // why there is none with heart lines (fix-local-coop-profile-files-0141)
    CoopHeartRestore::Check heart_check_;  // rows 514/515: the host's heart check at its own save load
    std::uint64_t doubled_since_ms_ = 0;  // issue 195: a reopened chest's take-back is armed
    bool doubled_event_seen_ = false;     // its get scene (our Link's event) began
    static constexpr std::uint64_t kDoubledNoEventMs = 1000;
    std::size_t pickups_given_ = 0;  // CoopPickups keys handed to the session
    bool gold_local_ = false;        // row 63: this session's Gold Skulltula flags kept in our game (Not shared)
    // Row 63, Not shared, a guest: our race with this host (CoopGoldMode::TheRace), put back into the game after
    // each load of the race save (tries left), and kept from what the game shows (read time).
    static constexpr int kRacePutTries = 120;
    std::string race_loaded_;  // the race id of the race save the game loaded ("": none; another: not ours now)
    int race_put_tries_ = 0;
    std::uint64_t race_read_at_ = 0;

    // design-join-host-items-0143 (coop_own_record.h): our own values for the game we play, kept from the live game.
    void OwnRecordFrame(EmulatorMemory& memory) {
        CoopOwnRecord::Input in;
        in.host_own = session_ != nullptr && CoopGoldMode::HostsOwn();
        if (in.host_own) in.host_id = CoopGoldMode::RaceId();
        if (const auto dir = CoopGoldMode::RaceDir(); !dir.empty()) in.records = dir / "own-values";
        in.in_game = !CoopSave::OnTitle();   // (a page of the title, Options, is no game played)
        in.formed = CoopEnemyFormsGame::OurFormOn();
        in.hall = own_record_hall_;
        in.race_mode = CoopRaceMode::InForce();
        in.now_ms = static_cast<std::int64_t>(SteadyMs());
        std::optional<coop::host::GameFlagStore> game;   // (made only when a write is due: at most once a second)
        const std::string line = CoopOwnRecord::Frame(in, [&](std::uint32_t hash) -> std::optional<std::uint32_t> {
            if (!game) game.emplace(memory);
            const auto e = game->read(coop::protocol::FlagKey{hash, 0});
            if (!e) return std::nullopt;
            return e->value;
        });
        if (!line.empty()) LOG_INFO(Core, "coop: {}", line);
    }

    void RaceFrame(coop::host::FlagStore& game) {
        if (race_put_tries_ > 0) {
            const CoopGoldMode::Race race = CoopGoldMode::TheRace();
            const CoopGoldMode::PutBack put =
                CoopGoldMode::PutRaceBack(game, race, coop::host::kGoldTokenCount, coop::host::kGoldTokenGet);
            --race_put_tries_;
            if (put.done()) {
                race_put_tries_ = 0;
                if (put.written > 0) {
                    LOG_INFO(Core, "coop: flags: Gold Skulltulas not shared: our race with this host put back "
                                   "({} flags: {} Skulltulas, count {}, {} rewards and items)",
                             put.written, race.keys.size(), race.count, race.flags.size());
                }
            } else if (race_put_tries_ == 0) {
                LOG_WARNING(Core, "coop: flags: Gold Skulltulas not shared: our race could not all be put back "
                                  "({} written, {} refused, {} unread)",
                            put.written, put.failed, put.unread);
            }
            return;   // read the game's again once ours is in it
        }
        const std::uint64_t now = CoopEvery::NowUs();
        if (now - race_read_at_ < 500'000) return;
        race_read_at_ = now;
        const auto seen = CoopGoldMode::ReadRace(game, coop::host::gold_skulltula_keys(),
                                                 coop::host::kGoldTokenCount, coop::host::kGoldTokenGet,
                                                 coop::host::gold_race_flags());
        if (seen && CoopGoldMode::GrowRace(*seen)) {
            const CoopGoldMode::Race race = CoopGoldMode::TheRace();
            LOG_INFO(Core, "coop: flags: Gold Skulltulas not shared: our race with this host kept ({} Skulltulas, "
                           "count {}, {} rewards and items{})",
                     race.keys.size(), race.count, race.flags.size(),
                     CoopGoldMode::RaceId().empty() ? ", this session only" : "");
        }
    }
    bool holding_logged_ = false;  // issue 129: HoldFlagStore held something last frame
    bool fight_door_logged_ = false;  // B1: Dark Link's room lock from another game held last frame (log)
    std::uint32_t sale_held_logged_ = 0;  // a scrub sale flag the hold kept last frame (log)
#ifdef COOP_HOOKSHOT
    // Every 10 s while the flag watcher goes by the game's events (coop_flag_native.h): what it read, and what its
    // audit found that no event had named (0 when the applier's wrap sees every write).
    void LogFlagEvents() {
        if (!session_ || !CoopFlagNative::EventsLive() || !flag_events_log_.Due(CoopEvery::NowUs())) {
            return;
        }
        const coop::host::FlagStats s = session_->flag_stats();
        if (s.event_reads == flag_event_reads_ && s.event_misses == flag_event_misses_ &&
            s.full_reads == flag_full_reads_) {
            return;
        }
        flag_event_reads_ = s.event_reads;
        flag_event_misses_ = s.event_misses;
        flag_full_reads_ = s.full_reads;
        LOG_INFO(Core, "coop: flags: by the game's events: {} flag reads for its writes, {} changes only the audit found, "
                       "{} whole-list reads (loads)", s.event_reads, s.event_misses, s.full_reads);
    }
    CoopEvery::Every flag_events_log_{10 * CoopEvery::kSecondUs};
    // The flag census (FlagCensus::take_line): at most one line every 10 s, only when a key on no list came.
    void LogFlagCensus() {
        if (!session_ || !flag_census_log_.Due(CoopEvery::NowUs())) {
            return;
        }
        if (const auto line = session_->take_census_line()) {
            LOG_INFO(Core, "coop: flags: census: {}", *line);
        }
    }
    CoopEvery::Every flag_census_log_{10 * CoopEvery::kSecondUs};
    std::uint64_t flag_event_reads_ = 0, flag_event_misses_ = 0, flag_full_reads_ = 0;
#endif
    // forest-temple-b (player reports #106-#108): every 10 s while it changed, the shared flags that went out, came
    // in and were written, so a player's log says whether two games' flags reach each other at all.
    void LogFlagTraffic() {
        if (!session_ || !flag_traffic_log_.Due(CoopEvery::NowUs())) {
            return;
        }
        const coop::host::FlagStats s = session_->flag_stats();
        // holding_frames and window_frames too: a game stuck in either state still prints (rows 106/107).
        const std::uint64_t sum = s.changes_sent + s.answers_sent + s.entries_in + s.applied + s.write_failures +
                                  s.holding_frames + s.window_frames;
        if (sum == flag_traffic_sum_) {
            return;
        }
        flag_traffic_sum_ = sum;
        LOG_INFO(Core, "coop: flags: traffic: {} changes sent, {} answers sent, {} entries came, {} written here "
                       "({} count deltas, {} load reverts, {} one-way put back, {} from a host reset), {} kept over "
                       "our own, {} not shared, {} write failures ({} tries of held flags, not failures), "
                       "{} messages not for us, {} bad snapshots; "
                       "{} s holding a join snapshot ({} dropped unfinished), {} s in load windows, {} changes "
                       "waiting for the host's answer; {} one-way left to the game; host table asked for while loading "
                       "{} (sent whole at the save load {}); our own save kept before the group's values came {}",
                 s.changes_sent, s.answers_sent, s.entries_in, s.applied, s.deltas_added, s.load_reverts,
                 s.one_way_restores, s.reset_applied, s.kept_local, s.not_shared, s.write_failures, s.held_retries,
                 s.ignored_messages,
                 s.bad_snapshots, s.holding_frames / 60, s.hold_timeouts, s.window_frames / 60, s.pending_now,
                 s.one_way_left,  // row 140
                 s.table_waits, s.table_resets, s.own_save_kept);  // New Event spam (world-fails-0115)
        // events-next-a-11: which flag the write failures are (a log showed ~60 a second after an event, no key).
        if (s.top_write_failure_count > 0) {
            const coop::protocol::FlagKey& k = s.top_write_failure;
            if (k.kind == coop::protocol::FlagKeyKind::key64) {
                LOG_INFO(Core, "coop: flags: top write failure: key64 0x{:016x} table {} ({} of {}, in {}; {})", k.key,
                         k.table, s.top_write_failure_count, s.write_failures, s.top_write_failure_site,
                         s.top_write_failure_why);
            } else {
                LOG_INFO(Core, "coop: flags: top write failure: named 0x{:08x}[{}] ({} of {}, in {}; {})", k.hash,
                         k.index, s.top_write_failure_count, s.write_failures, s.top_write_failure_site,
                         s.top_write_failure_why);
            }
        }
    }
    CoopEvery::Every flag_traffic_log_{10 * CoopEvery::kSecondUs};
    std::uint64_t flag_traffic_sum_ = 0;
    bool hold_timeout_told_ = false;               // rows 106/107: the chat notice once a run
    std::uint64_t away_told_ = 0;                  // rca-trial-outsider-flags-0144: FlagStats::away_given logged
    CoopStuckLoad::WindowLog long_window_;        // the load window line (a new file's opening: info once)
    CoopScrubTalk::Hold scrub_talk_;  // issue 144: scrub destroy flags wait for our event
    std::uint8_t scrub_near_ = 0;     // issue 144: the scrub groups near our Link (for the log)
    // dungeon-sync-b (#75): keys lent at another player's lock. One for the run, not one a session: a key an ended
    // session left in our game is known to the next one (fix-lent-key-kept-at-leave-0153).
    coop::host::LentKeys& lent_keys_ = TheLentKeys();
    bool lent_begun_ = false;  // this session's first frame with the flags ran
    coop::host::LentPouch lent_pouch_;  // design-rush-no-end-0144 P2: the Boss Rush hall's lent pouch, not shared
    bool own_record_hall_ = false;      // design-rush-no-end-0144 P2: our scene is a hall scene (own record waits)
    bool scrub_talk_on_ = EnvString("LICHII_COOP_SCRUB_TALK_HOLD") != "0";  // =0: off (the old softlock)
    // =near: only the near guard (CoopScrubTalk::Near), no event hold: a test proves it alone.
    bool scrub_near_only_ = EnvString("LICHII_COOP_SCRUB_TALK_HOLD") == "near";
    bool scrub_sale_on_ = EnvString("LICHII_COOP_SCRUB_SALE") != "0";  // =0: one-time sales each game's own
    bool bean_spots_on_ = EnvString("LICHII_COOP_BEANS") != "0";  // =0: each game's bean spots its own
    bool shop_sale_on_ = EnvString("LICHII_COOP_SHOP_SALE") != "0";  // =0: the randomizer's one-time shelves each game's own
    bool shop_sale_ = false;  // this session shares the shop sold counters (a seed with shops)
    // fix-rewards-items-off-0144: this session's once-for-the-group switches (all off with LICHII_COOP_ITEMS=0)
    bool seed_gifts_ = false;  // coop_shop_sale.h kSeedGifts are shared (a randomizer seed, items on)
    std::optional<bool> treasure_won_;  // kTreasureCleared as our game last showed it
    CoopItemOnce::Gate once_ = CoopItemOnce::For(EnvString("LICHII_COOP_ITEMS"), scrub_sale_on_, shop_sale_on_, false);
    bool live_events_ = false;     // LICHII_COOP_LIVE_EVENTS: on unless =0 (issue 129)
    // deku-switches (#176 #129): an eye-switch room event starts by our eye's FirstOn (coop_eye_switch.h).
    // On by default since defaults-sweep-0121; LICHII_COOP_EYE_SWITCH=0 turns it off.
    bool eye_switch_on_ = false;
    CoopEyeSwitch::Switcher eye_switch_;
    // Row 98(2) (owner 07:40 UTC 2026-11-17): a held gimmick event another player played sets our asker's result
    // outputs (coop_event_result.h) instead of replaying it here; only with live events on (in a session).
    CoopEventResult::Setter event_result_;
    std::vector<std::string> result_held_events_;  // last frame's held played events (row 336: GivenUp's clock)
    // The trigger guards' wait last logged (coop_event_result.h): placement keys, flags (hook thread).
    std::pair<std::size_t, std::size_t> trigger_wait_logged_{0, 0};
    // Chat notices, on unless LICHII_COOP_NOTIFY=0 (docs/setup.md).
    bool notify_ = EnvString("LICHII_COOP_NOTIFY") != "0";
    bool map_refresh_ = false;  // LICHII_COOP_MAP_REFRESH=1 (coop_map_refresh.h)
    struct Names {
        std::vector<std::pair<std::uint8_t, std::string>> list;
        std::string operator()(std::uint8_t n) const {
            for (const auto& [number, nickname] : list) {
                if (number == n && !nickname.empty()) return nickname;
            }
            return "P" + std::to_string(n);
        }
    };
    class Notices {
    public:
        Notices()
            : names_(std::make_shared<Names>()),
              notifier_([names = names_](std::uint8_t n) { return (*names)(n); },
                        [](coop::protocol::FlagKey key, const coop::protocol::FlagEntry&)
                            -> std::optional<std::string> {
                            if (key.kind == coop::protocol::FlagKeyKind::named &&
                                CoopChests::KeyOfOpened(key.hash)) {
                                return std::string("opened a chest");
                            }
                            return std::nullopt;
                        }) {}
        void SetNames(std::vector<std::pair<std::uint8_t, std::string>> list) { names_->list = std::move(list); }
        std::vector<std::string> Take(const std::vector<coop::host::FlagWatcher::Received>& r, std::uint8_t self,
                                      std::uint64_t now_ms) {
            return notifier_.Take(r, self, now_ms);
        }

    private:
        std::shared_ptr<Names> names_;
        coop::host::Notifier notifier_;
    };
    Notices notifier_;
    static constexpr std::chrono::milliseconds kHoldRelease{500};
    std::optional<Clock::time_point> no_link_since_;  // the first frame without our Link (the hold's debounce)
    CoopHallway::TurnWatch hallway_turns_;  // A368: whose turn a Forest Temple hallway followed, for the log
    CoopQuests::StepLatch quest_latch_;  // design-boss-softlocks-0144 P2: shared quest steps wait from a dungeon to free
    std::string hold_scene_;       // the last scene read, for the hold
    bool title_visit_left_ = false;  // this title stay ended the visit (event_result_, live_decider_)
    // Row 1716 (fix-flag-window-no-link-0144): reader misses (frames without a reading, the game running) since the
    // flags' last long-window line, and the step the last one failed at (PlayerReader::miss), for that line.
    std::uint64_t read_misses_ = 0;
    const char* read_miss_step_ = nullptr;
    CoopLiveEvents::Decider live_decider_;
    CoopRideStart::Decider ride_decider_;  // design-census-ship-0152: the Shadow Temple ship's start
    std::mutex live_mutex_;  // the requester runs on the calc thread (CoopSvc caller)
    CoopLiveEvents::Requester live_requester_;
    CoopLiveEvents::StartSource start_source_;  // our own gimmick event starts
    std::uint64_t start_cursor_ = 0, start_scan_only_ = 0;
    // An event start the search found that the game's request had not named, with the wrap there: logged, as the
    // sign that some event does not start through the wrapped request.
    static void LogScanOnly(const CoopLiveEvents::StartSource& source, std::uint64_t& said, const char* what,
                            std::uint64_t* refused_said = nullptr) {
        if (source.ScanOnly() != said) {
            said = source.ScanOnly();
            LOG_INFO(Core, "coop: {}: an event start found by the search that no request of our game named in this "
                               "scene: a leftover, not sent ({} so far; deku-sync-fix)",
                     what, said);
        }
        if (refused_said != nullptr && source.Refused() != *refused_said) {
            *refused_said = source.Refused();
            LOG_INFO(Core, "coop: {}: a name the search found while the game ran another event it had asked for: "
                           "not sent ({} so far; intro-ocarina)", what, *refused_said);
        }
    }
    // Shared story cutscenes (coop_shared_scenes.h).
    bool shared_scenes_ = false;  // LICHII_COOP_SHARED_CUTSCENES, needs live events
    CoopSharedScenes::Joiner shared_joiner_;
    CoopLiveEvents::StartSource story_source_;  // our own story cutscene starts
    std::uint64_t story_cursor_ = 0, story_scan_only_ = 0, story_refused_ = 0;
    std::vector<coop::protocol::StoryEnd> story_ends_in_;  // under dungeon_events_mutex_ (story-skip-together)
    CoopSharedScenes::SkipTogether skip_together_;
    std::vector<coop::protocol::StoryRuns> story_runs_in_;  // under dungeon_events_mutex_ (story-start-after-entry)
    bool story_sayer_forget_ = false;                       // under dungeon_events_mutex_: a new or ended session
    CoopSharedScenes::Sayer story_sayer_;                   // our sent starts, said again (STORY_RUNS)
    std::uint64_t hold_cursor_ = 0;  // SceneHolds: the game's requests read so far (coop_scene_hold.h)
    // The force skip asked for a joined cutscene, waiting for its outcome (CoopBoss::LastSkip) for the log.
    struct SkipAsked {
        std::uint32_t seq = 0;
        std::uint8_t player = 0;
        std::string name;
    };
    std::optional<SkipAsked> skip_asked_;
    std::vector<coop::protocol::DungeonEvent> story_events_in_;  // under dungeon_events_mutex_  // deku-dungeon-2: our own gimmick event starts
    std::mutex dungeon_events_mutex_;         // DUNGEON_EVENT from the network thread
    std::vector<coop::protocol::DungeonEvent> dungeon_events_in_;
    // fix-event-start-lost-0143: the queues above keep the newest kStartQueueCap (the network thread's drops counted
    // per burst, under dungeon_events_mutex_); our own starts not sent wait in the keepers (game frame only).
    static constexpr std::size_t kStartQueueCap = 16;
    CoopEventKeep::BurstDrops dungeon_drops_, story_drops_, ends_drops_;
    CoopEventKeep::Keeper dungeon_kept_, story_kept_;
    // Under dungeon_events_mutex_: a burst of drops on "drops" ends as the frame takes its queue; its count logged.
    static void LogDrained(CoopEventKeep::BurstDrops& drops, const char* topic, const char* what) {
        if (const auto n = drops.Drained(); n != 0) {
            LOG_INFO(Core, "coop: {}: {} of the others' {} were dropped before the game took them", topic, n, what);
        }
    }
    // fix-event-start-not-kept-0144: where our session is (a start not sent is kept while joining or reconnecting,
    // never with no session: co-op idle, a refusal, a stop) and why the client refused it (CoopEventKeep::NotSent).
    CoopEventKeep::Link LinkOf(const coop::net::Client& c) const {
        using S = coop::net::State;
        switch (c.state()) {
        case S::connected: return CoopEventKeep::Link::connected;
        case S::connecting:
        case S::handshaking:
        case S::waiting_retry:
            return welcomed_once_ ? CoopEventKeep::Link::reconnecting : CoopEventKeep::Link::joining;
        default: return CoopEventKeep::Link::out;  // idle, refused, stopped
        }
    }
    CoopEventKeep::Verdict NotSentOf(const coop::net::Client& c) const {
        using R = coop::net::SendRefusal;
        using K = CoopEventKeep::Refusal;
        K why = K::none;
        switch (c.last_send_refusal()) {
        case R::none: why = K::none; break;
        case R::not_connected: why = K::not_connected; break;
        case R::check: why = K::check; break;
        case R::switched_off: why = K::switched_off; break;
        case R::over_budget: why = K::over_budget; break;
        case R::clock: why = K::over_budget; break;  // (only streams; the same: the next one goes)
        case R::link: why = K::link; break;
        }
        return CoopEventKeep::NotSent(LinkOf(c), why, coop::net::to_string(c.state()),
                                      coop::protocol::to_string(c.last_check_error()));
    }
    // Once a frame: a kept start of ours (not connected when it began) sent now that we are back, or dropped.
    template <typename OnSent>
    void SendKept(CoopEventKeep::Keeper& keeper, const std::string& scene, bool running, const char* topic,
                  const char* what, OnSent&& on_sent) {
        if (keeper.Empty()) {
            return;
        }
        bool gone = false;  // left, refused or idle: no session to come back to
        session_->with_client([&](coop::net::Client& c) {
            gone = LinkOf(c) == CoopEventKeep::Link::out;
            return 0;
        });
        if (gone) {
            LOG_INFO(Core, "coop: {}: {} kept start(s) of ours dropped: co-op stopped", topic, keeper.Size());
            keeper.Clear();
            return;
        }
        keeper.Frame(
            scene, running, CoopEvery::NowUs(),
            [&](const CoopEventKeep::Kept& k) {
                coop::protocol::DungeonEvent e;
                e.scene = k.scene;
                e.name = k.name;
                bool sent = false;
                session_->with_client([&](coop::net::Client& c) {
                    sent = c.send(coop::protocol::Message{e});
                    return 0;
                });
                if (sent) {
                    LOG_INFO(Core, "coop: {}: our {} {} (begun while not connected, still running): sent now we "
                                   "are back", topic, what, k.name);
                    on_sent(k.name);
                }
                return sent;
            },
            [&](const CoopEventKeep::Kept& k, CoopEventKeep::Drop why) {
                LOG_INFO(Core, "coop: {}: our {} {} begun while not connected: not sent ({})", topic, what, k.name,
                         CoopEventKeep::DropText(why));
            });
    }
    static bool ReadGuest(void* context, std::uint64_t address, void* out, std::size_t size) {
        return static_cast<EmulatorMemory*>(context)->read(
            address, std::span<std::uint8_t>(static_cast<std::uint8_t*>(out), size));
    }
    const bool debug_samples_ = EnvFlag("LICHII_COOP_DEBUG_SAMPLES");  // issue 106
    CoopEvery::Every samples_log_{5 * CoopEvery::kSecondUs};
    std::uint64_t samples_log_at_ = 0;
    std::uint32_t samples_seq_ = 0;
    std::uint64_t presents_ = 0;
    coop::host::LoadMend load_mend_;  // issue 138: when ItemFlagStore grants and mends
    CoopSilverCount::Counter silver_count_;  // a seed's silver rupee rooms (coop_silver_count.h)
    bool own_file_told_ = false;           // fix-own-save-host-flags-0153: what the client was told (set_own_file)
    CoopPickupShare::Share pickup_share_;  // design-shared-pickups-0143: item pickups shared (the host's rule)
    // P2 part B: every chest's opened flag as last read (empty: read again first), and the ones the flag share
    // wrote here for another player lately (steady us).
    std::map<std::uint32_t, bool> chest_flags_;
    std::map<std::uint32_t, std::uint64_t> chest_for_others_;
    CoopEvery::Every chest_poll_{250'000};
    // A chest's opened flag that rose in our game, not written for another player, is our own opening (design
    // 4.4 "Chests"); read every 250 ms while the rule is in force. Several at once (a load, a join): none.
    void PollOwnChests(coop::host::FlagStore& game, bool link, std::uint64_t now) {
        if (!chest_poll_.Due(now)) return;
        std::erase_if(chest_for_others_, [&](const auto& e) { return now - e.second > 5'000'000; });
        if (!link) {
            chest_flags_.clear();
            return;
        }
        const bool first = chest_flags_.empty();
        std::size_t rose = 0;
        const auto look = [&](std::uint32_t flag) {
            const auto v = game.read(coop::protocol::FlagKey(flag, std::uint16_t{0}));
            if (!v) return;
            const bool open = v->value != 0;
            auto [it, fresh] = chest_flags_.try_emplace(flag, open);
            if (!fresh && !it->second && open && !chest_for_others_.contains(flag)) ++rose;
            it->second = open;
        };
        for (const auto& o : CoopChests::OpenedFlags()) look(o.flag);
        for (const auto& o : CoopChests::SeedOpenedFlags()) look(o.flag);
        if (first) return;
        if (rose == 1) {
            pickup_share_.ChestOpened(now);
        } else if (rose > 1) {
            LOG_INFO(Core, "coop: pickup share: {} chests opened here at once (a load or a join): none is ours", rose);
        }
    }

    // The dungeon rooms' table (coop_rooms.txt of the puppet pack), read once
    // at its first use; empty without a pack (then no room is known).
    static const CoopRooms::Table& DungeonRooms() {
        static const CoopRooms::Table rooms = CoopFairy::RoomTable();
        return rooms;
    }

    // cutscene-bleed (#251): our Link's dungeon room this frame (the same guess the decider and the joiner use), if
    // in a dungeon and known.
    static std::optional<int> OurDungeonRoom(const FrameView& view) {
        if (!view.scene || !view.position || !CoopDungeon::IsDungeonScene(*view.scene)) {
            return std::nullopt;
        }
        const std::array<float, 3> at{(*view.position)[0], (*view.position)[1], (*view.position)[2]};
        if (const auto guess = DungeonRooms().Nearest(*view.scene, at)) {
            return guess->room;
        }
        return std::nullopt;
    }

    // design-census-ship-0152 (coop_ride_start.h): LICHII_COOP_RIDE_START=0: each player rides their own ship.
    static bool RideStartOn() {
        static const bool on = [] {
            const char* v = std::getenv("LICHII_COOP_RIDE_START");
            return v == nullptr || std::string_view(v) != "0";
        }();
        return on;
    }

    // Another player's ship left: ours leaves too (our own flag, by the game's setter), if it can.
    void RemoteRide(const CoopRideStart::Ride& ride, const coop::protocol::DungeonEvent& e, const FrameView& view,
                    std::optional<EmulatorMemory>& memory) {
        if (!RideStartOn() || !view.scene || *view.scene != ride.scene) return;  // (relayed to our last scene)
        ride_decider_.Visit(*view.scene);
        bool in_room = false;
        if (view.position) {
            const std::array<float, 3> at{(*view.position)[0], (*view.position)[1], (*view.position)[2]};
            in_room = CoopRooms::ClearlyIn(DungeonRooms(), ride.scene, at, ride.room) == CoopRooms::Where::in_room;
        }
        const std::uint64_t now_ms = SteadyMs();
        auto verdict = ride_decider_.Remote(memory ? coop::host::GameFlags(*memory).get_bool(ride.hash) : std::nullopt,
                                            in_room, CoopRideStart::TheShips().AtHome(ride), now_ms);
        if (verdict == CoopRideStart::Verdict::set) {
            if (coop::host::GameFlags::set_bool(*memory, ride.hash, true)) {
                ride_decider_.Wrote(now_ms);
                LOG_INFO(Core, "coop: sync: ship departure from P{}: ours leaves too", e.player_number);
                return;
            }
            // The game's queue is full or was being emptied: asked again next frame, under the same guards.
            std::lock_guard lock(dungeon_events_mutex_);
            CoopEventKeep::PushNewest(dungeon_events_in_, e, kStartQueueCap, [](const auto& a, const auto& b) {
                return a.scene == b.scene && a.name == b.name;
            });
            return;
        }
        LOG_INFO(Core, "coop: sync: ship departure from P{} dropped ({})", e.player_number,
                 CoopRideStart::Why(verdict));
    }

    // Our own ship's start, said once to the others in our scene. Read only while another player is in it.
    void OurRide(const FrameView& view, std::optional<EmulatorMemory>& memory) {
        const std::string scene = view.scene.value_or(std::string());
        ride_decider_.Visit(scene);
        const auto* ride = RideStartOn() ? CoopRideStart::RideIn(scene) : nullptr;
        if (ride == nullptr) return;
        const bool others = session_->with_presence([&](coop::presence::Presence& p) {
            for (const std::uint8_t n : p.players()) {
                const auto* player = p.player(n);
                if (player != nullptr && player->scene() == scene) return true;
            }
            return false;
        });
        std::optional<bool> flag;
        if (others && memory) flag = coop::host::GameFlags(*memory).get_bool(ride->hash);
        if (!ride_decider_.Local(flag, SteadyMs())) return;
        coop::protocol::DungeonEvent e;
        e.scene = scene;
        e.name = std::string(ride->flag);
        session_->with_client([&](coop::net::Client& c) {
            if (c.send(coop::protocol::Message{e})) {
                LOG_INFO(Core, "coop: sync: our ship departed: sent to the others in this scene");
            } else {  // (not kept: a start said late would move a ship whose rider has gone)
                LOG_INFO(Core, "coop: sync: our ship departed: {}", NotSentOf(c).text);
            }
            return 0;
        });
    }

    // cutscene-bleed (#251, review-0116-c item 2): our Link is clearly in another dungeon room than `room`: the
    // nearest room's placement is at least CoopRooms::kMargin nearer than `room`'s nearest one (the Tracker's slack:
    // the raw nearest flickers in a doorway and through walls). Not known (no scene, position or table, or far from
    // every placement): not away, the start is asked as before.
    static bool OurLinkAwayFrom(const FrameView& view, int room) {
        if (!view.scene || !view.position || !CoopDungeon::IsDungeonScene(*view.scene)) {
            return false;
        }
        const std::array<float, 3> at{(*view.position)[0], (*view.position)[1], (*view.position)[2]};
        return CoopRooms::ClearlyIn(DungeonRooms(), *view.scene, at, room) == CoopRooms::Where::other_room;
    }

    // Shared story cutscenes (coop_shared_scenes.h): a story cutscene
    // our game starts goes to the others in our scene (DUNGEON_EVENT, as a
    // gimmick event's start); one another player started near us plays here
    // too, through the live-event requester. Once a frame.
    void SharedScenes(const FrameView& view, const std::optional<coop::host::PlayerReading>& reading,
                      std::optional<EmulatorMemory>& memory, std::uint64_t server_now_us) {
        namespace proto = coop::protocol;
        std::vector<proto::DungeonEvent> got;
        std::vector<proto::StoryEnd> ends;
        std::vector<proto::StoryRuns> again;
        {
            std::lock_guard lock(dungeon_events_mutex_);
            got.swap(story_events_in_);
            ends.swap(story_ends_in_);
            again.swap(story_runs_in_);
            if (std::exchange(story_sayer_forget_, false)) {
                story_sayer_.Forget();
            }
            LogDrained(story_drops_, "cutscene", "starts");
            LogDrained(ends_drops_, "cutscene", "story ends");
        }
        const std::uint64_t now_us = CoopEvery::NowUs();
        if (!got.empty()) {
            const auto remotes = CoopPuppet::Collect(session_.get(), server_now_us);
            for (const auto& e : got) {
                std::optional<CoopSharedScenes::Vec3> starter;
                for (const auto& r : remotes) {
                    if (r.number == e.player_number && r.scene == e.scene) {
                        starter = r.position;
                    }
                }
                std::optional<int> room;
                if (starter) {
                    if (const auto guess = DungeonRooms().Nearest(e.scene, *starter)) {
                        room = guess->room;
                    }
                }
                shared_joiner_.Started(e.player_number, e.name, e.scene, starter, now_us, room);
            }
        }
        for (const auto& r : again) {  // after the starts: a start and its next word may come in one frame
            std::optional<int> room;
            if (const auto guess = DungeonRooms().Nearest(r.scene, r.place)) {
                room = guess->room;
            }
            shared_joiner_.Heard(r.player_number, r.name, r.scene, r.place, now_us, room);
            story_sayer_.Heard(r.name, r.scene, now_us);
        }
        for (const auto& e : ends) {  // after both: an end follows its start and its words
            shared_joiner_.Ended(e.player_number, e.name);
        }
        const bool running = reading && reading->event_running.value_or(false);
        std::uint8_t status = 0;
        std::uint8_t self = 0;
        session_->with_client([&](coop::net::Client& c) {
            self = c.player_number();
            if (const auto* me = c.find_player(self)) {
                status = me->status.value_or(0);
            }
            return 0;
        });
        CoopSharedScenes::Here here;
        here.scene = view.scene.value_or(std::string());
        here.link = view.position;
        here.can_start = reading && !running &&
                         (status & (proto::status::paused | proto::status::in_menu | proto::status::loading)) == 0 &&
                         !reading->in_menu.value_or(false);   // (row 299: a menu with the world running sends none)
        here.now_us = now_us;
        // Row 176: who is in our scene now, so a held start whose starter is still here outlasts kHoldUs.
        // Read from presence directly (only the scene is needed here).
        if (shared_joiner_.Waiting() != 0 && !here.scene.empty()) {
            session_->with_presence([&](coop::presence::Presence& p) {
                for (const std::uint8_t n : p.players()) {
                    const auto* player = p.player(n);
                    if (player != nullptr && player->scene() == here.scene) {
                        here.in_scene.push_back(n);
                    }
                }
                return 0;
            });
        }
        SceneHolds(here, reading, memory, now_us);
        story_sayer_.Visit(here.scene);
        story_sayer_.Self(self);
        // In a dungeon only a starter in our own room is joined (the other
        // rooms are not loaded here: a black picture until the cutscene ends).
        if (shared_joiner_.Waiting() != 0 && here.link && CoopDungeon::IsDungeonScene(here.scene)) {
            here.dungeon = true;
            if (const auto guess = DungeonRooms().Nearest(here.scene, *here.link)) {
                here.room = guess->room;
            }
        }
        // Our own start: found in the event session on a few early frames.
        if (memory && !here.scene.empty()) {
            static const std::vector<std::string_view> names = [] {
                const auto all = CoopSharedScenes::Names();
                return std::vector<std::string_view>(all.begin(), all.end());
            }();
            auto& requests = CoopLiveEvents::TheGameRequests();
            const bool by_request = requests.Live();
            // Only the story path refuses the search's finds while another asked-for event runs (intro-ocarina);
            // the dungeon gimmicks above keep their net as it was (a gimmick may start inside a talk's flow).
            story_source_.Scene(here.scene);
            const auto asked =
                by_request ? requests.Since(story_cursor_) : std::vector<CoopLiveEvents::GameRequest>{};
            // Player report 110: a story cutscene asked by its event setting (the Deku Tree's meeting:
            // KokiriForest_Meet_DekuTree_MeetDekuTree_01, flow Meet_DekuTree) is a story start by that setting,
            // not another event; it is sent and joined by the setting (coop_shared_scenes.h).
            static const std::vector<std::string_view> request_names = CoopSharedScenes::RequestNames();
            const auto found = story_source_.Frame(
                by_request ? CoopLiveEvents::RequestedOf(asked, request_names) : std::nullopt,
                CoopLiveEvents::RequestedOtherOf(asked, request_names), by_request, running,
                [&] { return CoopLiveEvents::FindRunningEvent(&ReadGuest, &*memory, base_, names); });
            LogScanOnly(story_source_, story_scan_only_, "cutscene", &story_refused_);
            const auto story_flag = [&](std::uint32_t h) { return coop::host::GameFlags(*memory).get_bool(h); };
            if (found && !CoopSharedScenes::Askable(*found)) {
                // A story quest's flow (Get_StoneOfWater) the search found while one of its settings runs that
                // this game's request did not name (no game can be asked for it), or a story cutscene that gives
                // or takes what is the player's own (a trade, rupees): not sent (report 110 review).
                LOG_INFO(Core, "coop: cutscene: our game started {}: not sent ({})", *found,
                         CoopSharedScenes::NotShared(*found));
            } else if (found && !CoopSharedScenes::GateHolds(*found, story_flag)) {
                // Our game cannot be in that scene now (intro-ocarina): a name left in the session.
                LOG_INFO(Core, "coop: cutscene: the search found the story cutscene {}, which our story is not at "
                               "yet: not sent", *found);
            } else if (found && shared_joiner_.Ours(*found, here.scene)) {
                proto::DungeonEvent e;
                e.scene = here.scene;
                e.name = *found;
                bool sent = false;
                bool keep = false;
                session_->with_client([&](coop::net::Client& c) {
                    sent = c.send(proto::Message{e});
                    if (sent) {
                        LOG_INFO(Core, "coop: cutscene: our game started the story cutscene {}: sent to the others in "
                                       "this scene", *found);
                        return 0;
                    }
                    const auto v = NotSentOf(c);  // fix-event-start-not-kept-0144: why, and kept if it passes
                    keep = v.keep;
                    if (v.warn) {
                        LOG_WARNING(Core, "coop: cutscene: our game started the story cutscene {}: {}", *found, v.text);
                    } else {
                        LOG_INFO(Core, "coop: cutscene: our game started the story cutscene {}: {}", *found, v.text);
                    }
                    return 0;
                });
                if (sent) {
                    skip_together_.Sent(*found, now_us);  // its end goes to them too (STORY_END)
                    story_sayer_.Sent(*found, here.link, now_us);  // and said again to who comes in later (STORY_RUNS)
                } else if (keep) {  // fix-event-start-lost-0143 (race mode: send() is true, nothing kept)
                    story_kept_.Keep(here.scene, *found, CoopEvery::NowUs(), running);
                }
            } else if (found) {
                if (const auto from = shared_joiner_.JoinedFrom(*found)) {
                    story_sayer_.Joined(*found, *from, here.link, now_us);  // said on by us once its starter is gone
                }
            }
        }
        // fix-event-start-lost-0143: our story start not sent (a short reconnect) goes out once we are back, while it
        // still runs in this scene (at most CoopEventKeep::kMaxAgeUs); its end then goes too (STORY_END, as above).
        SendKept(story_kept_, here.scene, running, "cutscene", "story cutscene",
                 [&](const std::string& n) {
                     skip_together_.Sent(n, now_us);
                     story_sayer_.Sent(n, here.link, now_us);
                 });
        const auto saved_bool = [&](std::uint32_t h) {
            return memory ? coop::host::GameFlags(*memory).get_bool(h) : std::optional<bool>{};
        };
        SayStoryAgain(here, reading, now_us, saved_bool);
        const auto name = shared_joiner_.Next(
            here,
            [&](const std::string& n) {
                // A story name or setting: its own played flag (every event setting has one).
                return memory && coop::host::GameFlags(*memory)
                                     .get_bool(coop::host::flag_hash("HavePlayedEvent." + n))
                                     .value_or(false);
            },
            saved_bool);
        for (const auto& line : shared_joiner_.TakeNotes()) {
            LOG_INFO(Core, "coop: cutscene: {}", line);
        }
        if (name) {
            std::lock_guard lock(live_mutex_);
            // Asked as the starter's game asked it: by the story name or setting it sent (report 110).
            // #251: with the room it was joined in (not asked while our Link is in another room).
            live_requester_.Want(*name, here.scene, now_us, CoopSharedScenes::kJoinUs,
                                 here.dungeon ? here.room : std::nullopt);
        }
        if (name) {
            skip_together_.Joined(shared_joiner_.LastJoinedFrom(), *name, now_us);
        }
        SkipTogether(here, reading, memory, ends, now_us);
        // Row 333 (coop_carpenters.h): a save whose four carpenters are all freed but whose card scene never played
        // (the rescues split between players before the count followed them) gets what its own 4th rescue does.
        if (memory && sharing_ && CoopStory::On()) {
            coop::host::GameFlags flags(*memory);
            const CoopCarpenters::ReadBool flag = [&](std::uint32_t h) { return flags.get_bool(h); };
            const bool in_event = !(reading && reading->event_running.has_value() && !*reading->event_running);
            // Not while another player in the fortress is in an event: it may be the card scene, read slowly.
            const bool other_in_event =
                CoopCarpenters::InFortress(here.scene) && session_->with_presence([&](coop::presence::Presence& p) {
                    for (const std::uint8_t n : p.players()) {
                        const auto* player = p.player(n);
                        if (player != nullptr && player->scene() &&
                            CoopCarpenters::OtherInEvent(*player->scene(), player->flags())) {
                            return true;
                        }
                    }
                    return false;
                });
            if (carpenter_mender_.Tick(flag, here.scene, in_event, other_in_event, now_us)) {
                const bool placed = coop::host::GameFlags::set_bool(*memory, CoopCarpenters::kFirstPlace, true);
                {
                    std::lock_guard lock(live_mutex_);
                    live_requester_.Want(std::string(CoopCarpenters::kCardSceneName), here.scene, now_us,
                                         CoopSharedScenes::kJoinUs);
                }
                LOG_INFO(Core, "coop: story: all four carpenters are freed here but the card scene never played "
                               "(row 333): the card Gerudo at her place ({}) and {} asked",
                         placed ? "set" : "not set", CoopCarpenters::kCardSceneName);
            }
        }
    }

    // story-start-after-entry (coop_shared_scenes.h Sayer): each story start of ours the others got is said again
    // while its event runs, and a fight it left while that goes on and we stay in its scene (STORY_RUNS), for a player
    // who comes in later. `flag`: our save's Bool by hash (a fight's end). Once a frame.
    void SayStoryAgain(const CoopSharedScenes::Here& here, const std::optional<coop::host::PlayerReading>& reading,
                       std::uint64_t now_us, const std::function<std::optional<bool>(std::uint32_t)>& flag) {
        namespace proto = coop::protocol;
        if (!story_sayer_.Idle() && !here.scene.empty()) {
            const bool others =
                session_->with_presence([](coop::presence::Presence& p) { return !p.players().empty(); });
            if (const auto say = story_sayer_.Tick(reading ? reading->event_running : std::nullopt, here.link, others,
                                                   now_us, flag)) {
                proto::StoryRuns m;
                m.scene = here.scene;
                m.name = say->name;
                m.place = say->place;
                m.bits = say->running ? proto::story_runs::running : std::uint8_t{0};
                const bool sent = session_->with_client(
                    [&](coop::net::Client& c) { return c.send(proto::Message{m}); });  // (not sent: said again later)
                if (say->count == 1 || say->count % 50 == 0) {
                    LOG_INFO(Core, "coop: cutscene: our {} said again to this scene ({} so far{})", say->name,
                             say->count, sent ? "" : "; this one not sent");
                }
            }
        }
        for (const auto& line : story_sayer_.TakeNotes()) {
            LOG_INFO(Core, "coop: cutscene: {}", line);
        }
    }

    // design-ruto-meeting-under-way-0153 (coop_scene_hold.h): a scene only its starter's game can play. Ours is said to
    // the others in this scene (DUNGEON_EVENT, repeated) and its end (STORY_END); one we were held back from is asked
    // again through its asker once nobody plays it and it is still open. Once a frame.
    void SceneHolds(const CoopSharedScenes::Here& here, const std::optional<coop::host::PlayerReading>& reading,
                    std::optional<EmulatorMemory>& memory, std::uint64_t now_us) {
        namespace proto = coop::protocol;
        CoopSceneHold::Frame frame;
        frame.scene = here.scene;
        if (here.link) {
            frame.link = CoopSceneHold::Vec3{(*here.link)[0], (*here.link)[1], (*here.link)[2]};
        }
        if (reading) {
            frame.event_running = reading->event_running;
        }
        frame.can_start = here.can_start;
        frame.now_us = now_us;
        for (const auto& r : CoopLiveEvents::TheGameRequests().Since(hold_cursor_)) {
            if (r.taken) {
                frame.taken.emplace_back(r.name);
            }
        }
        auto& book = CoopSceneHold::TheBook();
        const auto step = book.Tick(frame, [&](std::uint32_t h) {
            return memory ? coop::host::GameFlags(*memory).get_bool(h) : std::optional<bool>{};
        });
        for (const auto& line : book.TakeLines()) {
            LOG_INFO(Core, "coop: {}", line);
        }
        if (step.say != nullptr) {
            proto::DungeonEvent e;
            e.scene = std::string(step.say->scene);
            e.name = std::string(step.say->name);
            session_->with_client([&](coop::net::Client& c) {
                const bool sent = c.send(proto::Message{e});  // (not sent: said again in kRepeatUs)
                if (step.first) {
                    LOG_INFO(Core, "coop: scene hold: our game plays {}: {}", e.name,
                             sent ? std::string("the others wait") : "not told yet (" + NotSentOf(c).reason + ")");
                }
                return 0;
            });
        }
        if (step.over != nullptr) {
            const std::uint32_t name = coop::host::flag_hash(step.over->name);
            session_->with_client([&](coop::net::Client& c) {
                const bool sent = c.send(proto::Message{proto::StoryEnd{proto::kPlayerSelf, name, 0}});
                LOG_INFO(Core, "coop: scene hold: our {} is over: {}", step.over->name,
                         sent ? std::string("the others told") : "not sent (" + NotSentOf(c).reason + ")");
                return 0;
            });
        }
        if (step.ask != nullptr) {
            std::lock_guard lock(live_mutex_);
            live_requester_.WantByAsker(std::string(step.ask->name), std::string(step.ask->scene), now_us,
                                        CoopSceneHold::kAskAgeUs, step.ask->asker);
        }
    }

    // story-skip-together (coop_shared_scenes.h SkipTogether): our own shared start's end goes to the others
    // (STORY_END); a joined cutscene whose starter's ended is skipped here with the game's own skip.
    void SkipTogether(const CoopSharedScenes::Here& here, const std::optional<coop::host::PlayerReading>& reading,
                      std::optional<EmulatorMemory>& memory, const std::vector<coop::protocol::StoryEnd>& ends,
                      std::uint64_t now_us) {
        namespace proto = coop::protocol;
        skip_together_.Visit(here.scene);
        for (const auto& e : ends) {
            skip_together_.Ended(e.player_number, e.name, e.bits, now_us);
        }
        if (skip_together_.Idle() && !skip_asked_) {
            return;
        }
        const auto step = skip_together_.Tick(
            reading ? reading->event_running : std::nullopt, now_us, [&](const std::string& n) {
                // The joined cutscene is the event that runs: its name (setting or story name) or its flow.
                if (!memory) {
                    return false;
                }
                std::vector<std::string_view> names{n};
                if (const auto flow = CoopSharedScenes::StoryOfRequest(n); flow && *flow != n) {
                    names.push_back(*flow);
                }
                return CoopLiveEvents::FindRunningEvent(&ReadGuest, &*memory, base_, names).has_value();
            });
        for (const auto& line : skip_together_.TakeNotes()) {
            LOG_INFO(Core, "coop: cutscene: {}", line);
        }
        if (step.send) {
            session_->with_client([&](coop::net::Client& c) {
                const bool sent = c.send(proto::Message{proto::StoryEnd{proto::kPlayerSelf, *step.send, 0}});
                LOG_INFO(Core, "coop: cutscene: our story cutscene's end {}",
                         sent ? std::string("sent (STORY_END)") : "not sent (" + NotSentOf(c).reason + ")");
                return 0;
            });
        }
        if (step.skip) {
            const std::uint32_t before = CoopBoss::LastSkip().seq;
            if (CoopBoss::ForceSkip(base_)) {
                skip_asked_ = SkipAsked{before, step.player, step.name};
            } else {
                LOG_INFO(Core, "coop: cutscene: player {}'s {} ended: ours not skipped (the game's skip cannot be "
                               "asked: LICHII_COOP_BOSS=0)", step.player, step.name);
            }
        }
        if (skip_asked_) {
            const auto last = CoopBoss::LastSkip();
            if (last.seq != skip_asked_->seq) {
                if (last.event != 0) {
                    LOG_INFO(Core, "coop: cutscene: player {}'s {} ended: skipping ours (result {:#x}, event {:#x})",
                             skip_asked_->player, skip_asked_->name, last.x0, last.event);
                } else {
                    LOG_INFO(Core, "coop: cutscene: player {}'s {} ended: skipping ours (result: no event to skip)",
                             skip_asked_->player, skip_asked_->name);
                }
                skip_asked_.reset();
            }
        }
    }

    // Row 333 (coop_carpenters.h): NumOfCarpenterHelped and its _02 follow the shared rescue flags.
    void FollowCarpenters(EmulatorMemory& memory, bool in_event) {
        coop::host::GameFlags flags(memory);
        const CoopCarpenters::ReadBool flag = [&](std::uint32_t h) { return flags.get_bool(h); };
        const CoopCarpenters::ReadInt value = [&](std::uint32_t h) { return flags.get_int(h); };
        const auto f = CoopCarpenters::FollowRescues(flag, value, in_event);
        if (f.helped && coop::host::GameFlags::set_int(memory, CoopCarpenters::kHelped, *f.helped)) {
            LOG_INFO(Core, "coop: story: carpenters freed: our count -> {} (the shared rescues; row 333)", *f.helped);
        }
        if (f.left && coop::host::GameFlags::set_int(memory, CoopCarpenters::kHelpedLeft, *f.left)) {
            LOG_INFO(Core, "coop: story: carpenters left: our count -> {} (row 333)", *f.left);
        }
    }
    CoopCarpenters::Mender carpenter_mender_;

    // Issue 173 (coop_quest.h): raises our own quests (Goto_HyruleCastle,
    // DoorOfTime, Get_StoneOfFire) to what the shared story scenes say, so a
    // scene another player played does not leave our quest behind. Only ever
    // raised. Issue 171: the game's logic reads its ChallengeMgr, not the
    // GameData Enum co-op writes, so Get_StoneOfFire's GameData step (the
    // Kakariko gate's) and DoorOfTime's stone steps (issue 60: Zelda's escape
    // in the field; CoopQuest::LiveWant) go to the manager too, through the
    // game's setStep (challenges_, a caller on the calc thread); never while
    // our Link is in an event.
    CoopEvery::Every quest_catch_up_{CoopEvery::kSecondUs};
    CoopQuest::Challenges challenges_;
    void CatchUpQuests(EmulatorMemory& memory, bool in_event, const std::optional<std::string>& scene) {
        coop::host::GameFlags flags(memory);
        const CoopQuest::ReadBool flag = [&](std::uint32_t h) { return flags.get_bool(h); };
        const CoopQuest::ReadEnum value = [&](std::uint32_t h) { return flags.get_enum(h); };
        for (const auto& quest : CoopQuest::Quests()) {
            const auto was = flags.get_enum(quest.hash);
            const auto raise = CoopQuest::CatchUp(quest, flag, value);
            if (raise && was && coop::host::GameFlags::set_enum(memory, quest.hash, *raise)) {
                LOG_INFO(Core, "coop: story: quest {} {:#x} -> {:#x} (shared story; issue 173)",
                         quest.name, *was, *raise);
            }
        }
        for (const auto& line : challenges_.TakeNotes()) {
            LOG_INFO(Core, "coop: story: {}", line);
        }
        auto gate = GateLeftWant(memory, flags);
        if (in_event) {
            SavedFightEvent(memory, base_);  // row 1949: after the read, maybe a boss's intro
            if (gate) {  // in an event too: the arrival's, and Ganon's appearance is the event that needs it
                std::vector<CoopQuest::StepWant> one;
                one.push_back(std::move(*gate));
                challenges_.Want(std::move(one));
            }
            return;
        }
        // Row 294: a save at Get_Epona Complete with no owned horse (the end shared without her before 0.12.0:
        // the field Epona is gone and Ingo no longer races, so she could never be won again) gets her back.
        if (flags.get_enum(CoopQuests::kGetEpona) == std::optional<std::uint32_t>{CoopQuests::kGetEponaComplete}) {
            EnsureEpona(memory, "Get_Epona was Complete here with no owned horse (mended)");
        }
        // Row 1949, A256: first, so its ask comes before the raises.
        std::vector<CoopQuest::StepWant> wants = SavedFightWants(memory, base_, true);
        AddOutsideCastle(memory, base_, scene, wants);
        for (const auto& quest : CoopQuest::Quests()) {
            if (auto w = CoopQuest::LiveWant(quest, value)) wants.push_back(std::move(*w));
        }
        if (CoopQuests::LiveOn()) {  // issue 94: every shared quest, not only after a reload
            for (auto& w : CoopQuests::LiveWants(value)) wants.push_back(std::move(w));
        }
        if (auto w = FollowTradeItem(memory)) wants.push_back(std::move(*w));
        if (gate) wants.push_back(std::move(*gate));
        StampClaimWait(memory);
        challenges_.Want(std::move(wants));
    }

    // fix-final-follow-escape-complete-0152 (coop_end_stage.h): on the last field in the story's end, a game whose
    // escape quest still stands at a step of its run came by the party's gate, not its own, whose event
    // (CrumblingGanonCastle_EscapeComplete) is the only setter of Complete: it gets that result. The GameData step
    // here, the manager's through the game's setStep (the returned want): the manager is what Zelda's schedule
    // follows, and Ganon's appearance waits for her. Each list while we stand there, so a reload of the last
    // battle's restart save (made on arrival, maybe before this) is put right again; a game at Ready, NotReady or
    // Complete gets no write and no ask (CoopEndStage::kEscapeRun).
    std::optional<CoopQuest::StepWant> GateLeftWant(EmulatorMemory& memory, coop::host::GameFlags& flags) {
        if (!end_gate_.Owed(CoopEvery::NowUs())) return std::nullopt;
        const auto was = flags.get_enum(CoopEndStage::kEscapeQuest);
        if (CoopEndStage::EscapeRunning(was) &&
            coop::host::GameFlags::set_enum(memory, CoopEndStage::kEscapeQuest, CoopEndStage::kEscapeDone)) {
            LOG_INFO(Core,
                     "coop: end stage: quest {} {:#x} -> Complete: we came onto the last field by the party's gate, "
                     "our own gate's event did not run",
                     CoopEndStage::kEscapeQuestName, *was);
        }
        CoopQuest::StepWant w{CoopEndStage::kEscapeChallenge, CoopEndStage::kEscapeDone, {},
                              std::string(CoopEndStage::kEscapeQuestName)};
        w.steps.assign(CoopEndStage::kEscapeRun.begin(), CoopEndStage::kEscapeRun.end());
        return w;
    }

    // U15 (holy, 2026-12-08: "no matter how many times you play the Sun's Song or time passes he keeps telling you
    // to wait 3 days"): Biggoron's sword wait starts at the stamp his Claim Check scene writes with our clock
    // (GameData UInt GetSwordBigGoron_ElapsedTime), and his 72-hour check is false while it is 0. A game whose
    // Step11 came with another player's Claim Check (FollowTradeItem; a seed's trade shuffle or an older save the
    // same) never played that scene, so its wait never ended. Such a game gets the stamp the scene would have
    // written, from the game's own clock (CoopTime::WantDayTimeStamp), once, outside events; then the wait runs
    // on its own clock as in a game that played the scene. A stamp already there is never touched.
    void StampClaimWait(EmulatorMemory& memory) {
        namespace trade = coop::host::trade;
        coop::host::GameFlags flags(memory);
        const auto step = flags.get_enum(trade::kQuest);
        if (!coop::host::trade_claim_stamp_due(step, flags.get_uint(trade::kClaimStamp))) {
            (void)CoopTime::TakeDayTimeStamp();  // a stamp asked before the game's own scene wrote one: dropped
            return;
        }
        if (const auto stamp = CoopTime::TakeDayTimeStamp(); stamp && *stamp != 0) {
            if (coop::host::GameFlags::set_uint(memory, trade::kClaimStamp, *stamp)) {
                LOG_INFO(Core,
                         "coop: items: Biggoron's Claim Check wait had no start here (Step11 from another game's "
                         "Claim Check): stamped {} (the clock's minutes); the sword is ready 72 in-game hours on (U15)",
                         *stamp);
            }
            return;
        }
        CoopTime::WantDayTimeStamp(base_);
    }

    // Row 117 (docs/items.md, "Every item the game takes away"): the adult
    // trade's items are shared by mirror, but each trade NPC tests our own
    // SubEvent_GetSwordBigGoron step. The step follows the item held: our
    // GameData step (what the NPCs' _IsAfter_ Exps read) is raised to the
    // step at which the game's own flow hands that item over, and the
    // manager gets it through the game's setStep (Challenges, as the shared
    // quests), so its own step start runs (a spoiling item's timer too). Only
    // forward, never from NotReady, never in an event (our own trade's flow
    // sets its step itself). Returns the manager's want for this quest.
    std::optional<CoopQuest::StepWant> FollowTradeItem(EmulatorMemory& memory) {
        namespace trade = coop::host::trade;
        // A seed that shuffles the adult trade items (OOTRR >= 0.9.0 adult_trade_shuffle): every hand in runs at any
        // step and OOTRR's own settle sets the step from the item that is out (else the earliest held), which
        // several held items at once make lower than the furthest one: raising it would undo each settle.
        if (CoopShopSale::SeedTradeShuffle()) return std::nullopt;
        coop::host::GameFlags flags(memory);
        const auto was = flags.get_enum(trade::kQuest);
        const auto raise = coop::host::trade_step_raise(was, [&](std::uint32_t h) { return flags.get_int(h); });
        if (raise && coop::host::GameFlags::set_enum(memory, trade::kQuest, *raise)) {
            const char* held = "?";
            for (const auto& h : trade::kHolds) {
                if (h.step == *raise) held = h.name;
            }
            LOG_INFO(Core,
                     "coop: items: trade quest SubEvent_GetSwordBigGoron {:#x} -> {:#x}: {} is held here "
                     "(row 117)",
                     *was, *raise, held);
        }
        const auto now = flags.get_enum(trade::kQuest);
        const auto rank = now ? coop::host::trade_step_rank(*now) : std::nullopt;
        if (!rank || *rank < 2) {
            return std::nullopt;  // unread, NotReady or Ready: the manager is the game's own
        }
        CoopQuest::StepWant w{trade::kChallenge, *now, {}, "SubEvent_GetSwordBigGoron"};
        w.steps.assign(trade::kSteps.begin(), trade::kSteps.end());
        return w;
    }

    // Issue 125 (docs/items.md, "Strength"): raises PlayerStatus.LiftGrade to
    // what the held bracelet or gauntlets give. Only ever raised; an unknown
    // value or a flag that cannot be read is left alone.
    void MendLiftGrade(EmulatorMemory& memory) {
        namespace lift = coop::host::lift;
        coop::host::GameFlags flags(memory);
        const auto grade = flags.get_enum(lift::kGrade);
        if (!grade) {
            return;
        }
        const auto stock = [&](std::uint32_t hash) { return flags.get_int(hash).value_or(0); };
        const auto raise = coop::host::lift_grade_raise(stock(lift::kGoron), stock(lift::kSilver),
                                                        stock(lift::kGold), *grade);
        if (raise && coop::host::GameFlags::set_enum(memory, lift::kGrade, *raise)) {
            LOG_INFO(Core, "coop: items: lift grade {:#x} -> {:#x} for the held strength item",
                     *grade, *raise);
        }
    }

    // Scales (docs/mods.md, randomizer items): raises PlayerStatus.DiveDepth (a Float, through the game's Float setter
    // 0xba6f80) to what the held Silver or Golden Scale gives. Only ever raised; a flag that cannot be read is left alone.
    void MendDiveDepth(EmulatorMemory& memory) {
        namespace dive = coop::host::dive;
        coop::host::GameFlags flags(memory);
        const auto depth = flags.get_float(dive::kDepth);
        if (!depth) {
            return;
        }
        const auto raise = coop::host::dive_depth_raise(flags.get_int(dive::kSilver).value_or(0),
                                                        flags.get_int(dive::kGold).value_or(0), *depth);
        if (raise && coop::host::GameFlags::set_float(memory, dive::kDepth, *raise)) {
            LOG_INFO(Core, "coop: items: dive depth {} -> {} for the held scale", *depth, *raise);
        }
    }

    // Issue 190 (docs/items.md, "The ocarina"): equips the best held ocarina
    // when PlayerStatus.EquipOcarina is "" (an ocarina from another player)
    // or the Fairy Ocarina while the Ocarina of Time is held. The String64 goes
    // through the game's own String64 push (GameFlags::set_string64), so the
    // saved copy changes too: written straight into the live text, it went
    // back to "" at every scene load, before Link took it out (issue 57,
    // a player's log: the mend wrote it again after each load). A flag that
    // cannot be read is left alone.
    void MendOcarina(EmulatorMemory& memory, bool in_event) {
        namespace oc = coop::host::ocarina;
        coop::host::GameFlags flags(memory);
        for (const auto& line : ocarina_equip_.take_notes()) {
            LOG_INFO(Core, "coop: items: {}", line);
        }
        bool raised = false;
        // The Bools a real get sets beside the count: without them D-pad Left
        // took nothing out of a shared ocarina (ocarina-given, issue 190).
        const auto fairy = flags.get_int(oc::kFairy).value_or(0);
        const auto time = flags.get_int(oc::kTime).value_or(0);
        for (const std::uint32_t hash :
             coop::host::ocarina_bools_mend(fairy, time, [&](std::uint32_t h) { return flags.get_bool(h); })) {
            if (coop::host::GameFlags::set_bool(memory, hash, true)) {
                LOG_INFO(Core, "coop: items: ocarina bool {:#010x} 0 -> 1 for the held ocarina", hash);
                raised = true;
            }
        }
        const auto current = flags.get_string64(oc::kEquip);
        if (!current) {
            return;
        }
        // Rows 93/103: the flags alone never let it out; the game is asked to equip it from them once the live
        // name reads what was written (docs/items.md, "The game's own equip").
        if (raised && !current->empty()) {
            ocarina_equip_.want(*current);
        }
        // Row 103: and once per stay of our Link while one is held, also when its flags needed no write here (a save
        // an earlier mend wrote, the join snapshot, the host's file).
        ocarina_equip_.link(true, coop::host::ocarina_held(fairy, time, *current));
        const bool busy = EquipBusy(in_event);
        ocarina_equip_.arm(*current, CoopObjects::OurLinkActor().has_value(), busy);
        const auto want = coop::host::ocarina_equip_mend(flags.get_int(oc::kFairy).value_or(0),
                                                         flags.get_int(oc::kTime).value_or(0), *current);
        if (!want) {
            return;
        }
        if (coop::host::GameFlags::set_string64(memory, oc::kEquip, *want)) {
            ocarina_equip_.want(*want);
            LOG_INFO(Core, "coop: items: ocarina '{}' -> '{}' for the held ocarina", *current, *want);
        } else if (!ocarina_mend_failed_logged_) {
            ocarina_mend_failed_logged_ = true;
            LOG_WARNING(Core, "coop: items: could not equip the held ocarina '{}'", *want);
        }
    }
    bool ocarina_mend_failed_logged_ = false;

    // Rows 93/103: an equip of ours is never asked in an event, a menu, the pause or a load.
    bool EquipBusy(bool in_event) {
        std::uint8_t status = 0;
        if (session_) {
            session_->with_client([&](coop::net::Client& c) {
                if (const auto* me = c.find_player(c.player_number())) status = me->status.value_or(0);
                return 0;
            });
        }
        return in_event || menu_world_runs_ ||   // (row 299: a menu with the world running sends no in_menu)
               (status & (coop::protocol::status::paused | coop::protocol::status::in_menu |
                          coop::protocol::status::loading)) != 0;
    }

    // fix-chest-item-not-shared-0143 (coop::host::sword): another player's Kokiri Sword reached our pouch, but its
    // get scene, which equips it, is each game's own, so a child Link here had nothing on the attack button. Equipped
    // as that scene does: the name through the game's String64 push (the saved copy too), then the game's own equip
    // from its flags (slot 0, sword_equip_ on the calc thread). Child only, nothing equipped, never in an event,
    // menu, pause or load (our own chest's scene equips it itself), once a session.
    void MendSword(EmulatorMemory& memory, bool in_event, std::optional<coop::protocol::Age> age) {
        namespace sw = coop::host::sword;
        for (const auto& line : sword_equip_.take_notes()) {
            LOG_INFO(Core, "coop: items: {}", line);
        }
        coop::host::GameFlags flags(memory);
        const auto current = flags.get_string64(sw::kEquip);
        if (!current) return;
        const bool busy = EquipBusy(in_event);
        const bool link = CoopObjects::OurLinkActor().has_value();
        sword_equip_.arm(*current, link, busy);
        if (sword_mended_ || busy || !link) return;
        const std::optional<bool> child =
            age ? std::optional<bool>(*age == coop::protocol::Age::child) : std::nullopt;
        const auto want = coop::host::sword_equip_mend(child, flags.get_int(sw::kKokiri).value_or(0), *current);
        if (!want) return;
        sword_mended_ = true;
        if (coop::host::GameFlags::set_string64(memory, sw::kEquip, *want)) {
            sword_equip_.want(*want);
            LOG_INFO(Core, "coop: items: weapon '' -> '{}': the held sword came from another player (its get scene, "
                           "which equips it, played in their game)", *want);
        } else {
            LOG_WARNING(Core, "coop: items: could not equip the held sword '{}'", *want);
        }
    }
    // fix-ganon-intro-guest-black-0152 (coop_ganon_intro.h): our own Ganon intro that waits, black, for the Master Sword on
    // our Link's body gets it by the game's own equip, in the event; one with no Ganon after a minute is skipped.
    void FollowGanonIntro(EmulatorMemory& memory, const coop::host::PlayerReading* reading) {
        for (const auto& line : ganon_sword_equip_.take_notes()) {
            LOG_INFO(Core, "coop: ganon intro: {}", line);
        }
        const auto intro = CoopBoss::OwnGanonIntro();
        CoopGanonIntro::Look look;
        look.runs = intro.runs;
        look.walk_read = intro.walk_read;
        look.here = intro.here;
        look.still = reading != nullptr && reading->in_menu.value_or(false) && !reading->menu_world_runs;
        std::optional<std::string> flag, body;
        if (intro.runs) {
            flag = coop::host::GameFlags(memory).get_string64(coop::host::sword::kEquip);
            if (reading != nullptr && reading->equipment) body = reading->equipment->weapon_slot;
            if (flag) look.flag = *flag;
            if (body) look.body = *body;
        }
        const auto did = ganon_intro_.Step(look, SteadyMs());
        if (did.equip) ganon_sword_equip_.want(CoopGanonIntro::kMaster);
        // (only while the body still has another one: an ask left over from an intro that ended does nothing in the next)
        const bool wrong = look.body && *look.body != CoopGanonIntro::kMaster;
        ganon_sword_equip_.arm(wrong ? look.flag : std::nullopt, intro.runs && !intro.here && CoopObjects::OurLinkActor().has_value(), false);
        if (did.skip) CoopBoss::ForceSkip(base_);
        if (!did.line.empty()) {
            LOG_WARNING(Core, "coop: ganon intro: {}; quest step {:#x}", did.line,
                        coop::host::GameFlags(memory).get_enum(CoopQuests::kDefeatGanon).value_or(0));
        }
    }
    // Raid (coop_ganon_sword.h): our Link's Master Sword goes while the moment is on, and comes back after it.
    void FollowGanonSword(EmulatorMemory& memory, const coop::host::PlayerReading* reading) {
        namespace S = CoopGanonSword;
        for (const auto& line : raid_sword_equip_.take_notes()) {
            LOG_INFO(Core, "coop: ganon: sword: {}", line);
        }
        S::Hand::Look look;
        {
            auto& shared = S::TheMoment();
            std::lock_guard lock(shared.mutex);
            if (const std::uint64_t loads = CoopSave::SaveLoadStarts(); loads != ganon_sword_loads_) {
                // Another try, or another save. In a session it may be a save of any player's game, alone only one of ours.
                ganon_sword_loads_ = loads;
                shared.moment = {};
                shared.remove = false;
                ganon_hand_.Load(sharing_ || GanonSwordTaken(), SteadyMs());
            }
            if (ganon_hand_.Loading()) shared.moment = {};  // (the old world's last walks begin none)
            look.taken = shared.moment.On(SteadyMs());
        }
        NoteMasterSwordPouch(memory, reading);
        if (!look.taken && !ganon_hand_.Busy()) return;
        const bool child = reading != nullptr && reading->age == coop::protocol::Age::child;
        if (child && ganon_hand_.Ours()) {  // (another save was loaded meanwhile)
            ganon_hand_ = {};
            return;
        }
        const auto flag = coop::host::GameFlags(memory).get_string64(coop::host::sword::kEquip);
        std::optional<std::string> body;
        if (reading != nullptr && reading->equipment) body = reading->equipment->weapon_slot;
        const bool busy = EquipBusy(reading == nullptr || reading->event_running.value_or(false));
        const bool link = CoopObjects::OurLinkActor().has_value();
        if (flag) look.flag = *flag;
        if (body) look.body = *body;
        look.pouch = child ? std::optional<std::int32_t>(0)
                           : coop::host::GameFlags(memory).get_int(
                                 coop::protocol::flag_hash("PouchData.Weapon_Sword_Master.StockNum"));
        look.ready = link && !busy;
        static constexpr std::array<std::string_view, 1> kFirst{CoopGanonHelpers::kGanon};
        look.first_body = CoopObjects::LastBossOnWalk(kFirst);
        const auto did = ganon_hand_.Step(look, SteadyMs());
        if (did.remove) NoteGanonSwordTaken();  // (before the flag below: a save from now on may hold the empty hand)
        if (did.flag && !coop::host::GameFlags::set_string64(memory, coop::host::sword::kEquip, std::string(*did.flag))) {
            LOG_WARNING(Core, "coop: ganon: sword: the sword's flag was not taken, asked again");
        }
        if (did.remove) S::TheMoment().remove = true;
        if (did.equip) raid_sword_equip_.want(S::kMaster);
        raid_sword_equip_.arm(look.taken ? std::nullopt : look.flag, link, busy);
        if (!did.line.empty()) {
            LOG_INFO(Core, "coop: ganon: sword: {} (flag '{}', body '{}')", did.line, flag.value_or("?"), body.value_or("?"));
            chat_.Add(std::string(did.line), true);
        }
    }
    // A line when the count of the Master Sword in the pouch changes: who sets it back at Try Again is not known.
    void NoteMasterSwordPouch(EmulatorMemory& memory, const coop::host::PlayerReading* reading) {
        const std::uint64_t now = SteadyMs();
        if (reading == nullptr || now - ganon_pouch_ms_ < 200) return;
        ganon_pouch_ms_ = now;
        const auto count = coop::host::GameFlags(memory).get_int(
            coop::protocol::flag_hash("PouchData.Weapon_Sword_Master.StockNum"));
        if (!count || count == ganon_pouch_) return;
        LOG_INFO(Core, "coop: ganon: sword: the pouch's Master Swords {} -> {} ({}, {} save loads so far, {})",
                 ganon_pouch_ ? std::to_string(*ganon_pouch_) : std::string("not read"), *count,
                 reading->event_running.value_or(false) ? "in an event" : "in play", CoopSave::SaveLoadStarts(),
                 sharing_ ? "in a session" : "alone");
        ganon_pouch_ = count;
    }
    // The game's own call that takes the sword (slot 0) off our Link, or nothing: none there, or it is going already.
    std::optional<CoopPuppet::Call> TakeSwordOff(CoopPuppet::Guest& guest) {
        namespace oc = coop::host::ocarina;
        namespace S = CoopGanonSword;
        const auto actor = CoopObjects::OurLiveLinkActor(guest);
        std::uint64_t table = 0, user = 0, holder = 0, piece = 0;
        std::uint32_t id = ~0u, has = 0, state = 0;
        if (!actor || base_ == 0 || !guest.Read(*actor + oc::kActorEquipment, &table, sizeof table) || table == 0 ||
            !guest.Read(table + oc::kHolderEquipment, &user, sizeof user) || user == 0 ||
            !guest.Read(user + S::kSlots + 0x8, &holder, sizeof holder) || holder == 0 ||
            !guest.Read(user + S::kSlots + 0x10, &id, sizeof id) || id == ~0u ||
            !guest.Read(holder + S::kHolderPiece, &piece, sizeof piece) || piece == 0 ||
            !guest.Read(holder + S::kHolderPiece + 0x8, &has, sizeof has) || has != id ||
            !guest.Read(piece + S::kPieceState, &state, sizeof state) || (state >= 7 && state <= 11)) {
            LOG_INFO(Core, "coop: ganon: sword: no sword on our Link to take off now");
            return std::nullopt;
        }
        LOG_INFO(Core, "coop: ganon: sword: the game takes the sword off our Link");
        CoopPuppet::Call c;
        c.function = base_ + S::kRemovePiece;
        c.x[0] = user;
        c.x[6] = 1;
        return c;
    }
    CoopGanonSword::Hand ganon_hand_;
    std::uint64_t ganon_pouch_ms_ = 0;
    std::optional<std::int32_t> ganon_pouch_;  // the pouch's count last said (NoteMasterSwordPouch)
    std::uint64_t ganon_sword_loads_ = 0;  // CoopSave::SaveLoadStarts, the last one seen
    coop::host::OcarinaEquip raid_sword_equip_{std::vector<std::uint32_t>{coop::host::sword::kEquipSlot}, "sword"};
    CoopGanonIntro::Watch ganon_intro_;
    coop::host::OcarinaEquip ganon_sword_equip_{std::vector<std::uint32_t>{coop::host::sword::kEquipSlot}, "sword"};
    coop::host::OcarinaEquip sword_equip_{std::vector<std::uint32_t>{coop::host::sword::kEquipSlot}, "sword"};
    bool sword_mended_ = false;  // once a session (a sword taken off by hand stays off)
    std::string horse_probe_scene_;  // U14: the area the horse manager was last read in
    coop::host::OcarinaEquip ocarina_equip_;  // rows 93/103: the game's own equip of a shared ocarina

    // Row 294 (coop_horse_call.h): while Epona registered by co-op waits for the horse manager's ask, each frame says
    // whether the live OwnedHorseList reads her and our Link is ready (an adult, no event, menu, pause or load).
    void FollowHorseCall(EmulatorMemory& memory, bool in_event, bool adult, const std::optional<std::string>& scene,
                         const std::optional<CoopHorseCall::LinkPlace>& link = std::nullopt) {
        auto& asker = CoopHorseCall::TheAsker();
        for (const auto& line : asker.TakeNotes()) {
            LOG_INFO(Core, "coop: story: {}", line);
        }
        // design-epona-native-seat-0144 read guard (c): the horse copies live here, and those the manager linked.
        asker.SetCopies(CoopRide::CopyHorseActors());
        for (const std::uint64_t refused : asker.TakeRefused()) {
            CoopRide::RefuseCopyHorse(refused);
        }
        // U14: once per area load, one line on whether Epona's Song finds her here (CoopHorseCall::Asker::Probe).
        if (scene && *scene != horse_probe_scene_) {
            horse_probe_scene_ = *scene;
            asker.Probe(*scene);
            asker.NewArea();  // build-sync-epona-0144 P3: nothing lost in this area yet
        }
        // P3: our own Epona on our actor list (CoopRide's walk; none: Epona not won here, or no session).
        const std::optional<bool> epona_out = CoopRide::OurEponaOut();
        if (!asker.Waiting() && !asker.Probing() && !epona_out) {
            return;
        }
        if (!adult) {
            asker.Frame(false, false);  // a child: nothing read (review C2: no list reads per frame)
            asker.Watch(false, epona_out, link);
            return;
        }
        std::uint8_t status = 0;
        if (session_) {
            session_->with_client([&](coop::net::Client& c) {
                if (const auto* me = c.find_player(c.player_number())) status = me->status.value_or(0);
                return 0;
            });
        }
        const bool busy = in_event || menu_world_runs_ ||
                          (status & (coop::protocol::status::paused | coop::protocol::status::in_menu |
                                     coop::protocol::status::loading)) != 0;
        if (busy || !CoopObjects::OurLinkActor().has_value()) {
            asker.Frame(false, false);  // not ready: the live list is read only on ready frames
            asker.Watch(false, epona_out, link);
            return;
        }
        asker.Watch(true, epona_out, link);
        if (!asker.Waiting() && !asker.Probing()) {
            return;  // P3 only: no list read
        }
        coop::host::GameFlags flags(memory);
        const CoopQuests::EponaHorse state = CoopQuests::CheckEpona([&](std::uint32_t i) {
                                                 return flags.get_string64_array(CoopQuests::kOwnedHorseActorName, i);
                                             }).state;
        asker.Frame(state == CoopQuests::EponaHorse::owned, true,
                    state == CoopQuests::EponaHorse::full     ? "is full (10 other horses, no Epona)"
                    : state == CoopQuests::EponaHorse::unread ? "could not be read"
                                                              : "has no Epona");
    }

    // Issue 58 (docs/items.md, "The letters"). Zelda's Letter: once the
    // Kakariko guard's Bool is set (by any player; shared story), the guard
    // never asks for the letter again, so ours is taken out as the guard
    // takes the shower's. Ruto's Letter: a bottle's contents, per player, so
    // another player got the bottle empty: until someone shows it, while our
    // King Zora (our own ChallengeMgr) has not moved, the letter goes into our
    // first empty bottle, as the game's own get puts it there. Both through
    // the game's setters; anything unread is left alone.
    // Row 117: once any player has shown Ruto's Letter (King Zora's scene
    // Dm_Zora_0010, shared story), it is never given again, and one still in
    // a bottle here is emptied, as that scene empties the shower's, once our
    // own King Zora has moved too (the quest catch-up; before that it is the
    // only way past him). Only while our Link is known to be in no event, so
    // our own King Zora scene takes ours itself.
    void MendLetters(EmulatorMemory& memory, bool no_event) {
        namespace letters = coop::host::letters;
        coop::host::GameFlags flags(memory);
        const auto zelda = flags.get_int(letters::kZelda);
        if (zelda && coop::host::zelda_letter_spent(*zelda, flags.get_bool(letters::kGateOpen)) &&
            coop::host::GameFlags::set_int(memory, letters::kZelda, 0)) {
            LOG_INFO(Core, "coop: items: Zelda's Letter {} -> 0: the Kakariko gate is open (issue 58)", *zelda);
        }
        const auto live = CoopQuest::LiveStep(
            [&memory](std::uint64_t a, void* out, std::size_t n) { return ReadGuest(&memory, a, out, n); }, base_,
            letters::kStoneOfWater);
        const auto plan = coop::host::ruto_letter_plan(
            flags.get_bool(letters::kRutoGot), flags.get_bool(letters::kKingRead),
            live ? coop::host::king_zora_moved(*live) : std::nullopt,
            [&](std::uint32_t h) { return flags.get_bool(h); }, [&](std::uint32_t h) { return flags.get_enum(h); });
        // Each change of why it waits is logged once (the 0.11.2 big run's
        // letter never came and said nothing about which test held it).
        if (plan.why != ruto_why_ && plan.why != coop::host::RutoWait::give) {
            ruto_why_ = plan.why;
            const std::string step =
                live ? fmt::format("{:#010x}", *live)
                     : CoopQuest::LiveDescribe([&memory](std::uint64_t a, void* out,
                                                         std::size_t n) { return ReadGuest(&memory, a, out, n); },
                                               base_, letters::kStoneOfWater);
            LOG_INFO(Core, "coop: items: Ruto's Letter waits: {} (Get_StoneOfWater: {}) (issue 58)",
                     coop::host::ruto_wait_text(plan.why), step);
        }
        if (plan.spent && no_event && coop::host::GameFlags::set_enum(memory, *plan.spent, letters::kEmpty)) {
            LOG_INFO(Core,
                     "coop: items: Ruto's Letter out of bottle {:#010x}: it was shown to King Zora "
                     "(HavePlayedEvent.Dm_Zora_0010) (row 117)",
                     *plan.spent);
        }
        if (plan.bottle && coop::host::GameFlags::set_enum(memory, *plan.bottle, letters::kLetter)) {
            ruto_why_ = plan.why;
            LOG_INFO(Core, "coop: items: Ruto's Letter into bottle {:#010x}: King Zora has not moved here (issue 58)",
                     *plan.bottle);
        }
    }
    std::optional<coop::host::RutoWait> ruto_why_;  // issue 58, the last reason logged

    // fix-seed-lost-dog-ready-0153: why the Lost Dog's lady is or is not here, once a visit to the child's Market and at
    // each change there (coop_quests.h LostDogLine). Read only.
    void SayLostDog(EmulatorMemory& memory, bool in_market) {
        if (!in_market) {
            lost_dog_said_.clear();
            return;
        }
        coop::host::GameFlags flags(memory);
        CoopQuests::LostDogHere here;
        here.letter_shown = flags.get_bool(coop::host::letters::kGateOpen);
        here.saved = flags.get_enum(CoopQuests::kLostDog);
        here.live = CoopQuest::LiveStep(
            [&memory](std::uint64_t a, void* out, std::size_t n) { return ReadGuest(&memory, a, out, n); }, base_,
            CoopQuests::kLostDogLive);
        here.clock_s = CoopTime::ClockSeconds();
        if (std::string line = CoopQuests::LostDogLine(here); line != lost_dog_said_) {
            LOG_INFO(Core, "coop: quests: {}", line);
            lost_dog_said_ = std::move(line);
        }
    }
    std::string lost_dog_said_;  // the last line of this visit

    // Issue 130 (docs/flags.md, "Story and cutscenes"): raises our own
    // Meet_DekuTree quest to what the shared story says (Mido let someone by:
    // Step03; the Deku Tree scene played: Complete), so the Kokiri Shop sells
    // here too. Only ever raised; anything unread is left alone.
    void CatchUpQuest(EmulatorMemory& memory, bool idle, std::string_view scene) {
        namespace quest = CoopStory::quest;
        coop::host::GameFlags flags(memory);
        const auto step = flags.get_enum(quest::kMeetDekuTree);
        const auto raise = CoopStory::QuestCatchUp(step, flags.get_bool(quest::kMidoBlocker),
                                                   flags.get_bool(quest::kMetDekuTree));
        if (raise && coop::host::GameFlags::set_enum(memory, quest::kMeetDekuTree, *raise)) {
            LOG_INFO(Core, "coop: story: quest Meet_DekuTree {:#x} -> {:#x} (shared story; issue 130)",
                     *step, *raise);
        }
        MendStory(memory, mend_since_us_, idle, scene,
                  shared_joiner_.WaitsIn(CoopStory::meg::kStart, scene), true);  // issue 84, row 129
    }
    MendClocks mend_since_us_{};  // CatchUpQuest's (game thread)

    // Set by Begin before the network thread starts; the session borrows the
    // client and locks it, so neither is touched directly after that.
    std::unique_ptr<coop::net::Client> client_;
    std::unique_ptr<coop::host::Session> session_;
    // Debug item cheats (coop_cheats.h, LICHII_COOP_CHEATS).
    const bool cheats_ = CoopCheats::On();
    std::atomic<bool> stop_ = false;
    std::atomic<bool> quiet_ = false;
    std::string note_;  // network thread only
    std::uint64_t link_up_ms_ = 0;          // network thread only: SteadyMs() at the last WELCOME, 0: no link up
    CoopChat::Log chat_;  // locks itself
    std::uint32_t lines_in_ = 0;  // chat lines and whispers that arrived (for ReceivedNote)
    CoopChat::Rate rate_;  // locks itself: both chats' send rate
    std::atomic<std::uint8_t> last_whisperer_ = 0;  // /r: the last player whose private line reached us
    const std::uint64_t serial_ = [] {   // Serial
        static std::atomic<std::uint64_t> last{0};
        return ++last;
    }();
    std::atomic<int> refusal_ = -1;  // the last typed line's CoopChat::NotSent when it was refused here, else -1
    std::atomic<bool> welcomed_once_ = false;
    CoopLeftHold::LeftHold left_hold_;      // network thread only: who dropped, their "left" not said yet
    CoopSessionEnd::LeaveTold leave_told_;  // the network thread (OnSessionEvent, Run's end)
    std::atomic<bool> sources_reset_ = false;  // deku-sync-fix: welcomed or reconnected (network thread)
    // Network thread (Run): the "no packets from the server" warning is out (issue 143).
    bool quiet_warned_ = false;
    static constexpr std::uint32_t kQuietWarnMs = 3000;
    // Row 544 (Run): a round this late is logged, and the longest in the quiet spell names the cause in its warning.
    static constexpr std::uint64_t kLateRoundMs = 1000;
    std::uint64_t held_up_ms_ = 0;
    std::uint64_t late_kept_logged_ = 0;  // Run: Client::late_rounds_kept already logged
    std::uint32_t name_retries_logged_ = 0;  // network thread (Run), issue 108
    // Network thread (Run), design-net-stats-line: when the net line's time began; 0 while not joined.
    static constexpr std::uint64_t kNetLineMs = 30000;
    std::uint64_t net_line_ms_ = 0;
    std::uint32_t name_retries_base_ = 0;    // the total when this window began
    std::thread thread_;

    // fix-form-copy-tag-marker-0143: where each player was last shown from (their form copy or Link), for its one
    // log line on a change (present thread only).
    CoopFormCopies::ShownFrom form_shown_from_;

    // Guarded by view_mutex_.
    std::mutex view_mutex_;
    RoomView room_;
    FrameView frame_;
    std::mutex color_mutex_;
    std::optional<std::optional<std::uint32_t>> color_change_;  // guarded: SetColor's, for the next Frame
};

std::mutex g_mutex;
bool g_started = false;
bool g_shut_down = false;
std::atomic<bool> g_mod_refused{false};  // a game mod patches where co-op does (Start)
// Notices with no session (Solo, or co-op off): a typed chat line that could not go says why here (SendTypedChat);
// ChatLines shows them while there is no session. Cleared when a session starts.
CoopChat::Log g_solo_chat;
void SoloNotice(std::string line) { g_solo_chat.Add(std::move(line), true); }
std::unique_ptr<Coop> g_coop;  // set by Start or Begin, cleared by End or Shutdown
std::vector<std::unique_ptr<Coop>> g_ended;  // End's: kept until Shutdown (see End)
// SetColor's colour: a session started after it wears it, not the settings' (guarded).
std::optional<std::optional<std::uint32_t>> g_chosen_color;

// Joins the thread if the program ends without Shutdown.
void Stop(bool quiet) {
    std::unique_ptr<Coop> coop;
    std::vector<std::unique_ptr<Coop>> ended;
    {
        std::lock_guard lock(g_mutex);
        g_shut_down = true;
        coop = std::move(g_coop);
        ended.swap(g_ended);
    }
    if (coop) {
        coop->End(quiet);
    }
#ifdef COOP_HOOKSHOT
    // The game ends with its other threads still running, maybe in a frame of this session (Get and LastEnded hand out
    // plain pointers): the sessions are ended, never freed (report 2416).
    static auto* const kept = new std::vector<std::unique_ptr<Coop>>;
    ended.push_back(std::move(coop));
    for (auto& c : ended) {
        kept->push_back(std::move(c));
    }
#endif
}

void StopWorkers();   // (below)

struct AtExit {
    ~AtExit() {
        Stop(true);
#ifndef COOP_HOOKSHOT
        // A program ended without Shutdown (Lichii and Linux run the static destructors on a normal exit): the workers
        // stop before more of them go. Never on Longshot: it ends with ExitProcess, which kills the workers first, maybe
        // with a lock of theirs held (hookshot/src/coop_exit_thread.h).
        StopWorkers();
#endif
    }
} g_at_exit;

Coop* Get() {
    std::lock_guard lock(g_mutex);
    return g_coop.get();
}

// The session End stopped last (kept until Shutdown), or none.
Coop* LastEnded() {
    std::lock_guard lock(g_mutex);
    return g_ended.empty() ? nullptr : g_ended.back().get();
}

} // namespace

// The Lobby (docs/protocol.md "Lobby"): the player's own key, from
// player-key.txt beside coop.ini (made there once), so the host's mutes and
// bans follow the player and not the name.
static void WithPlayerKey(Settings& settings) {
    const auto config = Common::FS::GetEdenPath(Common::FS::EdenPath::ConfigDir);
    if (!settings.player_key) {
        std::string note;
        // fix-weak-stored-keys-0144: game-key.txt, if any (the key before a renewal): game ids + the old-key proof.
        settings.player_key = LoadPlayerKey(config / "player-key.txt", note, &settings.game_key);
        if (!note.empty()) {
            LOG_INFO(Core, "coop: {}", note);
        }
    }
    // design-perma-ban-0144: the player's own secret (player-id.txt), for the id each host gets (Host or Join only).
    if (!settings.player_secret) {
        std::string note;
        settings.player_secret = LoadPlayerSecret(config / "player-id.txt", note);
        if (!note.empty()) {
            LOG_INFO(Core, "coop: {}", note);
        }
    }
    // Row 63, Gold Skulltulas Not shared: each race is kept per host beside coop.ini (coop_gold_mode.h).
    CoopGoldMode::SetRaceDir(config / "gold-race");
    if (settings.player_key) CoopGoldMode::SetOwnKey(settings.game_key ? *settings.game_key : *settings.player_key);
}

void Start() {
    std::lock_guard lock(g_mutex);
    if (g_started || g_shut_down) {
        return;
    }
    g_started = true;
    const auto v = coop::enet_linked_version();
    LOG_INFO(Core, "coop: loaded (ENet {}.{}.{})", (v >> 16) & 0xff, (v >> 8) & 0xff, v & 0xff);
    LOG_INFO(Core, "coop: build {}{}, protocol {}", kVersionName, coop::version_text(), coop::protocol::kProtocolVersion);

    // A game mod patches the game where co-op does (CoopSvc::Refusal, issue
    // 136): co-op stays off for this run, and the overlay says why.
    if (const std::string changed = CoopSvc::Refusal(); !changed.empty()) {
        g_mod_refused = true;
        LOG_WARNING(Core, "coop: off: a code mod is installed ({} is not the game's own). Co-op "
                          "does not work with game mods: remove them or turn them off in the "
                          "game's Add-Ons.",
                    changed);
        return;
    }
    const auto ini = Common::FS::GetEdenPath(Common::FS::EdenPath::ConfigDir) / "coop.ini";
    std::vector<std::string> errors;
    auto settings = LoadSettings(ini, errors);
    // Each problem drops only its own line (CoopHook::ApplyIni): co-op goes on with the rest.
    for (const auto& e : errors) {
        LOG_WARNING(Core, "coop: {}", e);
    }
    if (!settings.enabled()) {
        LOG_INFO(Core, "coop: off (no server in {} or LICHII_COOP_SERVER)", ini.string());
        return;
    }
    LOG_INFO(Core, "coop: on, server {}:{}, name '{}', join password {}", settings.server,
             settings.port, settings.name, settings.password.empty() ? "none" : "set");
    if (g_chosen_color) {
        settings.color = *g_chosen_color;
    }
    WithPlayerKey(settings);
    auto coop = std::make_unique<Coop>(std::move(settings));
    if (coop->Begin()) {
        g_coop = std::move(coop);
    }
}

// Rows 63/76, #146 (dungeon-sync-b, dungeon-maps-a). The Map page and the minimap draw from the HUD screen's own copy
// of the dungeon's map, compass, boss key and floors, which the game reads in only at the HUD's init and its refresh
// (main+0x33e4200; the game's get scene ends in one). A value co-op writes in play (another player's item, the join
// snapshot, a reset, a put-back, the solo keeper) skips both, so the minimap stayed blank until the Map page or a
// room load (run hs-map-opener 20261116-013911). This asks the game's own refresh once after such a write, in a
// session and alone (Hookshot's frame asks it: coop_map_refresh.h). LICHII_COOP_MAP_REFRESH=0 turns it off. True when
// on.
bool StartMapRefresh() {
    static const bool on = [] {
        if (EnvString("LICHII_COOP_MAP_REFRESH") == "0") {
            LOG_INFO(Core, "coop: map refresh off (LICHII_COOP_MAP_REFRESH=0)");
            return false;
        }
        LOG_INFO(Core, "coop: map refresh on: the game's HUD refresh after a dungeon map, compass, boss key or "
                       "floors written by co-op (run at the HUD screen's own update, Longshot patch 0018)");
        return true;
    }();
    return on;
}

namespace {

// minimap-b. Set when a session ran: the solo keeper forgets its baseline (the session's writes are not the game's).
std::atomic<bool> g_keeper_reset{false};

// Row 112 (#74): our own Link with no session, for CurrentMapView (the Customize page's live picture). LocalFrameOff
// publishes it, a session's start clears it (coop_solo_view.h).
CoopSoloView::Store g_solo_view;

// A guard, not a fix (the cause is not found yet): with no session, a map or compass the game gave in this save is
// written back if the game takes it back while Link is in that dungeon (coop/host/one_way_keeper.hpp). In a session
// the flag watcher does it (issue 146). Through the game's own Bool setter (GameFlagStore). LICHII_COOP_KEEP_MAPS=0
// turns it off.
void KeepMapsAlone(EmulatorMemory& memory, bool in_play, const std::optional<std::string>& scene) {
    static const bool on = EnvString("LICHII_COOP_KEEP_MAPS") != "0";
    static coop::host::OneWayKeeper keeper = [] {
        coop::host::OneWayKeeper k;
        k.set_clock([] { return CoopEvery::NowUs(); });
        return k;
    }();
    if (!on) return;
    if (g_keeper_reset.exchange(false)) keeper.reset();
#ifdef COOP_HOOKSHOT
    // The title menu: the next save is another file (forest-temple-a: the no-scene sign alone may not come there).
    static bool title_was_up = false;
    const bool title_up = CoopSave::TitleUp();
    if (title_up && !title_was_up) keeper.reset();
    title_was_up = title_up;
    // Patch 0024: the game loaded a save (any way): another file's maps are not this one's.
    if (CoopSave::TakeKeeperSaveLoad()) keeper.reset();
#endif
    coop::host::GameFlagStore flags(memory);
    const coop::host::MapDropBecause because("the solo keeper (minimap-b)");
    const auto restored = keeper.frame(flags, in_play, coop::host::view_of(scene));
    if (keeper.take_save_load()) coop::host::map_drop_log().game_reset("save load (no scene for a while: the title)");
    if (keeper.take_hud_refresh() && StartMapRefresh()) CoopMapRefresh::TheRefresher().WantNow(SteadyMs());  // rows 140, 183
    for (const auto key : restored) {
        const auto* item = coop::host::find_item(key.hash);
        LOG_INFO(Core, "coop: items: {} went back to 0 with no session: written back (minimap-b guard; restores {})",
                 item != nullptr ? item->name : std::string_view("?"), keeper.stats().restores);
    }
    for (const auto key : keeper.take_left()) {  // row 140 (flag-oneway-c)
        const auto* item = coop::host::find_item(key.hash);
        LOG_INFO(Core, "coop: items: {} went back to 0 after each of {} write-backs with no session: left to the game "
                       "until it gives it again (row 140)",
                 item != nullptr ? item->name : std::string_view("?"), coop::host::OneWayKeeper::kMaxQuickUndos);
    }
}

// minimap-b diagnostics: one line whenever any dungeon's map or compass goes from 1 to 0, with what happened
// in the seconds before (coop/host/map_drop_log.hpp). In a session and alone.
void WatchMapDrops(EmulatorMemory& memory, bool in_play, const std::optional<std::string>& scene,
                   const std::optional<std::array<float, 3>>& link) {
    coop::host::GameFlagStore flags(memory);
    for (const auto& line : coop::host::map_drop_log().frame(
             flags, coop::host::view_of(scene), in_play, link)) {
        LOG_WARNING(Core, "{}", line);
    }
    // Row 269: the game's own clear at a save load or the title is no drop in play: information.
    for (const auto& line : coop::host::map_drop_log().take_info()) {
        LOG_INFO(Core, "{}", line);
    }
}

}  // namespace

namespace {
// Trial of Courage with no session (rca-trial-no-enemies-0144): the parts of a run that Coop::Frame calls, in its order,
// for a run played alone. Only while a run is on, and until its end has settled (LocalFrameOff's gate).
void RogueSoloFrame(Core::System& system, u64 base, EmulatorMemory& memory,
                    const std::optional<coop::host::PlayerReading>& reading, bool session_over) {
    const std::optional<std::string> scene = reading ? reading->scene : std::nullopt;
    const u64 main = reading ? base : 0;
    const bool event = reading && reading->event_running.value_or(false);
    const bool menu = reading && reading->in_menu.value_or(false);
    CoopObjects::SetLocalEvent(event, reading && coop::host::our_link_in_event(event, reading->event_whose));
    if (reading) {
        coop::host::GameFlags bottles(memory);
        CoopDbno::NoteBottledFairy(coop::host::bottled_fairy([&](std::uint32_t h) { return bottles.get_bool(h); },
                                                             [&](std::uint32_t h) { return bottles.get_enum(h); }));
    }
    CoopRogueEffectsGame::Frame(main, scene, event, menu, 1, 0, reading ? RogueMagicMost(memory) : std::nullopt);
    CoopObjects::Share(system, nullptr, scene, 0);
    CoopSpawn::Frame(system, nullptr, scene, 0);
    CoopTime::Frame(system, main, nullptr, 0, event, false);
    CoopDbno::Frame(scene, reading, nullptr, 0, session_over);
    for (const auto& line : CoopDbno::TakeLines()) {
        LOG_INFO(Core, "coop: {}", line);  // (no chat box here)
    }
}

// A session ended (OnFrameBody, after its last frame): solo steps what co-op may still hold on our Link until it is
// off (CoopSessionEnd::CleanUp). The frame's thread. Solo from the start never runs it.
CoopSessionEnd::CleanUp g_after_session;

// Before the run's parts or AfterSessionRest: our form ends, our Link's life is read (a run's own walk reads it).
void AfterSessionFirst(Core::System& system, u64 base, const std::optional<coop::host::PlayerReading>& reading,
                       bool forms) {
    // Forms on: SoloFormsFrame steps them, once a frame.
    if (!forms) CoopEnemyFormsGame::Frame(base, reading ? reading->scene : std::nullopt,
                              reading && reading->event_running.value_or(false),
                              reading && reading->in_menu.value_or(false),
                              reading && reading->age
                                  ? std::optional<bool>(*reading->age == coop::protocol::Age::adult)
                                  : std::nullopt,
                              SteadyMs(), reading && reading->equipment ? reading->equipment->armor : std::nullopt);
    if (!CoopRogue::RunOn()) {
        CoopObjects::SoloLink(system);
    }
}

// No run: the copy director (it deletes the form's body) and the down rules, as RogueSoloFrame steps them.
void AfterSessionRest(Core::System& system, const std::optional<coop::host::PlayerReading>& reading) {
    const std::optional<std::string> scene = reading ? reading->scene : std::nullopt;
    CoopSpawn::Frame(system, nullptr, scene, 0);
    CoopDbno::Frame(scene, reading, nullptr, 0, true);
    for (const auto& line : CoopDbno::TakeLines()) {
        LOG_INFO(Core, "coop: {}", line);
    }
}

// Enemy forms with no session (docs/enemy-forms.md "Solo and in a session alike"): the parts Coop::Frame calls for
// our own form, in its order. Only while forms are on, and until a form turned off has been cleared (LocalFrameOff's
// gate). The others' form copies and the form's sent place are a session's alone.
void SoloFormsFrame(u64 base, EmulatorMemory& memory, const std::optional<coop::host::PlayerReading>& reading) {
    Coop::UseLifeGaugeCaller(base);  // the form's hearts on the HUD
    const std::optional<std::string> scene = reading ? reading->scene : std::nullopt;
    const bool event = reading && reading->event_running.value_or(false);
    const bool menu = reading && reading->in_menu.value_or(false);
    const std::optional<bool> adult = reading && reading->age
                                          ? std::optional<bool>(*reading->age == coop::protocol::Age::adult)
                                          : std::nullopt;
    const std::uint64_t now = SteadyMs();
    CoopObjects::SetLocalEvent(event, reading && coop::host::our_link_in_event(event, reading->event_whose));
    std::vector<std::string_view> kinds;
    for (const auto& form : CoopEnemyForms::kForms) {
        kinds.push_back(form.enemy);
    }
    if (!reading) CoopEnemyFormsUnlock::Loading();  // (a load: the next counter read is a baseline)
    for (const auto& line : CoopEnemyFormsUnlock::Frame(
             CoopEnemyFormsGame::SwitchOn(), base != 0, kinds,
             [&memory](std::uint32_t h) -> std::optional<std::int32_t> {
                 return coop::host::GameFlags(memory).get_int(h);
             },
             [&memory](std::uint32_t h, std::int32_t v) { return coop::host::GameFlags::set_int(memory, h, v); }, now,
             CoopEnemyFormsGame::AllUnlocked())) {
        LOG_INFO(Core, "coop: enemy form: {}", line);
    }
    if (const auto line = CoopEnemyFormsUnlock::TakeBaselineLine()) {
        LOG_INFO(Core, "coop: enemy form: {}", *line);
    }
    for (const auto& line : CoopFormUnlockNotice::Frame(
             CoopEnemyFormsUnlock::TakeNewlyEarned(), CoopSave::OnTitle(),
             reading && !event && !menu && !CoopEnemyFormsGame::StripOpen(), adult, now)) {
        LOG_INFO(Core, "coop: enemy form: {}", line);
    }
    // (base also in a load, as in a session: a load ends the form as a scene change, so it is taken again on arrival; 0
    // would say "forms off" and drop it)
    CoopEnemyFormsGame::Frame(base, scene, event, menu, adult, now,
                              reading && reading->equipment ? reading->equipment->armor : std::nullopt);
    // The copy director makes the form's body: told the scene and our Link here (no session, no object walk).
    CoopSpawn::SoloTell(scene, coop::host::PlayerReader(memory).find_player_actor().value_or(0));
}

// rca-trial-no-enemies-0144: a solo frame with no run (none of the run's parts): nobody tells the copy director our
// Link now, so a 0 told at the run's last load (or a session's last frame with no scene) does not shut its creates
// for good (solo enemy forms after a run). Two atomic stores, no game read or write.
void RogueSoloIdle() {
    CoopSpawn::NoTeller();
}
}  // namespace

// Split screen needs no session (docs/local-coop.md): with co-op off, the first Link is read here for local co-op's
// frame step, as Coop::Read does while it is on. Only Ocarina of Time on a build the table knows. What is read and
// when the Director is published: CoopLocalGame::OffFrame (tested).
// `writes`: false with a code mod (issue 136): only our Link for the Customize picture is read, nothing written.
void LocalFrameOff(Core::System& system, bool writes) {
    static Kernel::KProcess* seen = nullptr;
    static u64 base = 0;
    static CoopLocalGame::OffFrame step;
    auto* process = system.ApplicationProcess();
    if (process == nullptr || system.GetApplicationProcessProgramID() != kOcarinaProgramId ||
        CoopGameBuild::Find(Hex(system.GetApplicationProcessBuildID(), 8)) == nullptr) {
        if (writes) {
            CoopLocalGame::Frame({});
        }
        g_solo_view.Publish({}, CoopSoloView::Clock::now());
        return;
    }
    if (process != seen) {
        seen = process;
        base = Coop::MainOf(system, process);
    }
    EmulatorMemory memory(system.ApplicationMemory(), base);
    coop::host::PlayerReader reader(memory);
    std::optional<coop::host::PlayerReading> full;
    // fix-solo-input-after-leave-0152: our Link reads our pad after a session too, whichever actor the game makes him.
    CoopNativePlayerGame::SoloFrame([&reader] { return reader.find_player_actor().value_or(0); },
                                    [&reader] { return reader.read_scene().value_or(std::string()); });
    CoopLocalGame::Facts facts;
    if (writes && step.FullRead(CoopLocalGame::HasSeats())) {
        full = reader.read();
        facts = {full.has_value(), full ? std::optional(full->position) : std::nullopt,
                 full && full->age == coop::protocol::Age::adult};
    } else {
        // Solo: only what InPlay and Facts need.
        const auto position = reader.read_position();
        facts = {position.has_value(), position, position && reader.read_age() == coop::protocol::Age::adult};
    }
    // design-form-unlock-counts 2a: the count gate's hall rule holds solo too (our scene, while forms are on).
    if (CoopEnemyFormsGame::SwitchOn()) {
        if (full && full->scene) {
            CoopKillGate::TheTable().SetScene(*full->scene);
        } else if (const auto scene = reader.read_scene()) {
            CoopKillGate::TheTable().SetScene(*scene);
        }
    }
    if (writes) {
        CoopLocalGame::Frame(facts);
        // (Navi) New Game+ alone (coop_ngplus.h): no chat box here, the log and the Settings page say it.
        CoopNgPlus::Frame(memory, facts.position.has_value(), true, CoopSave::OnTitle(), nullptr);
        for (const auto& line : CoopNgPlus::TakeLines()) {
            LOG_INFO(Core, "coop: {}", line);
        }
    }
    // G1: whose the running event is, every frame (the tracker sees each run start and end). The
    // animation and our Link's performer are read only while an event runs.
    bool solo_running = false;
    std::optional<bool> solo_running_known;  // nothing: not read
    std::optional<std::string> solo_anim_name;
    coop::host::EventWhose solo_whose = coop::host::EventWhose::ours;
    if (full) {
        ApplyEventOwner(*full);
        solo_running_known = full->event_running;
        solo_running = solo_running_known.value_or(false);
        if (full->animation) solo_anim_name = full->animation->name;
        solo_whose = full->event_whose;
    } else {
        solo_running_known = reader.read_event_running();
        solo_running = solo_running_known.value_or(false);
        bool bound = false;
        if (solo_running) {
            if (const auto animation = reader.read_animation()) solo_anim_name = animation->name;
            bound = reader.read_link_bound().value_or(false);
        }
        solo_whose = ClassifyEvent(solo_running, bound,
                                   coop::host::view_of(solo_anim_name));
    }
    const std::optional<std::string_view> solo_anim =
        coop::host::view_of(solo_anim_name);
    {
        const auto scene = full ? full->scene : reader.read_scene();
        {   // Row 112: our Link for the Customize picture with no session, as a session's frame gives it.
            CoopSoloView::Reading solo;
            if (facts.position && scene) {
                solo.position = std::array<float, 3>{(*facts.position)[0], (*facts.position)[1], (*facts.position)[2]};
                solo.scene = scene;
                solo.adult = facts.adult;
                // Our own event (a cutscene, not the Ocarina, not another player's): G1, classified above.
                solo.event = coop::host::local_event_hides(solo_running, solo_whose, solo_anim);
                // rca-trial-start-warp-0144: the place outlives Link (issue #341): his actor itself (MapView::link).
                solo.link = full ? full->link_actor : reader.find_player_actor().has_value();
            }
            g_solo_view.Publish(solo, CoopSoloView::Clock::now());
        }
        if (!writes) {
            return;  // a code mod: only the reading above
        }
        WatchMapDrops(memory, facts.position.has_value(), scene, facts.position);
        KeepMapsAlone(memory, facts.position.has_value(), scene);
        CoopMapRefresh::TheRefresher().SetInPlay(facts.position.has_value(), SteadyMs());  // rows 63/76: no refresh off play (alone)
        CoopLifeGauge::TheRefresher().SetInPlay(facts.position.has_value());  // row 238: nor of the HUD gauges
        CoopLifeGauge::TheRefresher().SetSettled(true);  // (the flag is not read alone)
        MendSavedFightsAlone(memory, base, facts.position.has_value(), solo_running_known, scene);  // rows 1949, A256
        static MendClocks mend_since_us{};
        if (facts.position.has_value()) {
            MendStory(memory, mend_since_us, solo_running_known.has_value() && !*solo_running_known,
                      scene ? std::string_view(*scene) : std::string_view(), false, false);  // issue 84,
            // row 129: a stuck save, played alone
        } else {
            mend_since_us.NewLoad();  // the title or a load: nothing to read yet
        }
    }
    CoopObjects::GsItemsSolo(system, solo_running);  // a randomizer's Gold Skulltula items (coop_gs_item.h)
    // map-icons-255-4: the play-test bridge's map change warps (an entrance, a boss stage, the other age) with no
    // session: CoopTeleport::MapChange only stores the ask, and only CoopTeleport::Frame carries it out (and keeps the
    // arrival's starter and the event window), which the session's frame calls. Called here while it has one under
    // way, with no session (as a frame that is not connected); otherwise solo is unchanged.
    if (CoopTeleport::WantsSoloFrame()) {
        CoopTeleport::Frame(system, base, full ? full : reader.read(), nullptr);
    }
#ifdef COOP_HOOKSHOT
    {   // A281: the D-pad's own slots alone. Nothing changed: only the age and the items owned, for the settings page.
        // (a code mod installed, `writes` false: the whole pad and the HUD stay the game's, nothing is written to it)
        const bool game = writes && facts.position.has_value();
        std::optional<coop::host::PlayerReading> reading;
        if (game && CoopDpad::Changed()) reading = full ? full : reader.read();
        FillMenuAlone(reading);
        const auto age = !game ? std::nullopt : reading ? reading->age : reader.read_age();
        DpadFrame(game ? &memory : nullptr, reading,
                  age ? std::optional<bool>(*age == coop::protocol::Age::adult) : std::nullopt);
    }
#endif
    // forms-solo-0153: Enemy forms with no session. Turned off: a few seconds more, for a form on to be cleared.
    static u64 forms_until = 0;  // 0: not on lately
    const bool forms = CoopEnemyFormsGame::SwitchOn() || forms_until != 0;
    // rca-trial-no-enemies-0144: a Trial of Courage run played alone. No run: these loads only.
    static u64 rogue_until = 0;  // 0: no run lately
    const bool after_session = g_after_session.On();
    std::optional<coop::host::PlayerReading> after;
    if (after_session) {
        after = full ? full : reader.read();
        if (after) after->event_whose = solo_whose;
        AfterSessionFirst(system, base, after, forms);
    }
    if (const bool rogue = CoopRogue::RunOn() || CoopObjects::RogueBusy(); rogue || rogue_until != 0) {
        // On for a while after the end: the one-life rule lets our Link go (its longest wait: CoopDbno::kGoneUs).
        constexpr u64 kAfterMs = CoopDbno::kGoneUs / 1000 + 5000;
        const u64 now = SteadyMs();
        if (rogue) rogue_until = now + kAfterMs;
        else if (now >= rogue_until) rogue_until = 0;
        auto reading = full ? full : reader.read();
        if (reading) reading->event_whose = solo_whose;
        FillMenuAlone(reading);
        RogueSoloFrame(system, base, memory, reading, after_session);
    } else if (after_session) {
        AfterSessionRest(system, after);
    } else {
        if (!forms) RogueSoloIdle();  // (forms on: SoloFormsFrame tells the director itself)
        CoopObjects::PlaytestSolo(system);  // (a test run only: the world list with no session)
    }
    if (forms) {
        constexpr u64 kAfterMs = 5000;
        const u64 now = SteadyMs();
        if (CoopEnemyFormsGame::SwitchOn()) forms_until = now + kAfterMs;
        else if (now >= forms_until) forms_until = 0;
        auto reading = full ? full : reader.read();
        if (reading) reading->event_whose = solo_whose;
        FillMenuAlone(reading);  // (a menu in front: no form is taken or left under it, as in a session)
        SoloFormsFrame(base, memory, reading);
    }
    if (after_session) {
        g_after_session.Step(CoopDbno::SettledNow() && !CoopEnemyFormsGame::EndingForSolo(), SteadyMs());
        if (!g_after_session.On()) LOG_INFO(Core, "coop: the session's end: nothing of co-op is left on our Link");
    }
    if (!step.Publish(CoopLocalGame::HasSeats())) return;
    if (!full) full = reader.read();   // seats came in this frame's step
    if (full) full->event_whose = solo_whose;  // G1: classified once this frame, above
    // The extra local players' Players are made (and deleted) by the puppet Director, as online (no remote players).
    const bool event =
        full && coop::host::local_event_hides(full->event_running.value_or(false), full->event_whose,
                                              coop::host::name_of(full->animation));
    CoopPuppet::Publish(full ? base : 0, full ? full->scene : std::nullopt,
                        full ? std::optional(full->position) : std::nullopt, event, nullptr, 0);
}

namespace {
void OnFrameBody(Core::System& system);
}

// save-crash-0118: the frame's co-op work behind the guarded boundary: a throw (a std::bad_alloc at the PC's commit
// limit, runs 081813 + 082906) ends this frame's co-op work, logged once, and never the game (solo too).
void OnFrame(Core::System& system) {
    static CoopBoundary::Site site{"CoopHook::OnFrame"};
    // fix-onframe-map-key-0144 (row 1558): the line names the step: the throw came in the part after the last one
    // marked (CoopFrameTop::Here, coop_frame_top.h), so one line locates the next one.
    CoopFrameTop::HereFrom("frame-start");
    // fix-freeze-watch-load-stall-0152: a present, for the freeze watch (solo too); its end also after a throw.
    CoopFreezeWatch::The().PresentBegin(SteadyMs());
    CoopBoundary::Run(site, [&] { OnFrameBody(system); },
                      [](const char* where, const char* what, std::uint64_t n) {
                          LOG_ERROR(Core, "coop: {} threw ({}, {} so far): this frame's co-op work skipped (in the "
                                          "step after '{}')",
                                    where, what, n, CoopFrameTop::LastHere());
                      });
    CoopFreezeWatch::The().PresentEnd();
}

namespace {
// A Character Select pick per age (coop_char_ages.h): the two picks, kept in coop-character-ages.txt beside coop.ini.
std::mutex g_char_ages_mutex;
std::filesystem::path CharAgesFile() {
    return Common::FS::GetEdenPath(Common::FS::EdenPath::ConfigDir) / "coop-character-ages.txt";
}
CoopCharAges::Picks& CharAges() {   // (with g_char_ages_mutex)
    static CoopCharAges::Picks picks = [] {
        std::ifstream in(CharAgesFile());
        std::string line;
        std::getline(in, line);
        return CoopCharAges::Picks(CoopCharAges::Parse(line).value_or(CoopCharAges::Stored{}));
    }();
    return picks;
}
CoopBackgroundScan::WriteLater& CharAgesWrites() {
    // Never destroyed, as CoopPuppetConfig's character scan: Shutdown stops it (StopWorkers).
    static auto* file = new CoopBackgroundScan::WriteLater(CharAgesFile(), [](const char* what) {
        LOG_WARNING(Core, "coop: characters: coop-character-ages.txt not saved: {}", what);
    });
    return *file;
}
// (with g_char_ages_mutex, so the writes keep the changes' order; the file is written on a worker)
void SaveCharAges(const CoopCharAges::Stored& s) { CharAgesWrites().Write(CoopCharAges::Format(s)); }

// What the game thread's wraps read (AtSaveLoaded): a copy of the picks and of the installed models, so a wrap never
// waits on g_char_ages_mutex nor reads a file.
struct CharAgesView {
    CoopCharAges::Stored stored;
    std::optional<std::map<std::uint16_t, std::uint16_t>> files;
};
std::mutex g_char_view_mutex;
CharAgesView g_char_view;   // (g_char_view_mutex)
void PublishCharAges(const CoopCharAges::Stored& stored) {
    std::lock_guard lock(g_char_view_mutex);
    g_char_view.stored = stored;
}
void PublishCharFiles(const std::optional<std::map<std::uint16_t, std::uint16_t>>& files) {
    std::lock_guard lock(g_char_view_mutex);
    g_char_view.files = files;
}
CharAgesView CharAgesViewNow() {
    std::lock_guard lock(g_char_view_mutex);
    return g_char_view;
}

// The pick held through a save load (coop_char_ages.h LoadHold): the game's threads (wraps 6 and 1) and the frame.
std::mutex g_char_hold_mutex;
CoopCharAges::LoadHold g_char_hold;    // (g_char_hold_mutex)
std::atomic<bool> g_char_held{false};  // g_char_hold.held(), for the applier's wrap without the lock
const std::uint32_t kPickHash = coop::host::flag_hash("CharacterMenu_SelectedCharacter");
const std::uint32_t kChildhoodHash = coop::host::flag_hash("Sequence_IsChildhood");

std::int64_t CharNowMs() {
    return static_cast<std::int64_t>(SteadyMs());
}

// The age's pick, written in place (live value) and queued for the game's own setter (its saved copy and save mask).
bool WriteCharPickNow(coop::host::WritableGameMemory& memory, std::int32_t pick) {
    if (!coop::host::GameFlags::set_int_now(memory, kPickHash, pick)) return false;
    coop::host::GameFlags::set_int(memory, kPickHash, pick);   // (the same value: the applier keeps it, as the game would)
    return true;
}

// His page up, and its camera, slide or field swap still running (the player picks: the mod's value is his choice).
struct CharPageState {
    bool page_open = false;
    bool swap_busy = false;
};
CharPageState CharPageNow(coop::host::GameFlags& flags) {
    static const std::uint32_t page_hash = coop::host::flag_hash("CharacterMenu_IsPageOpen");
    static const std::uint32_t camera_hash = coop::host::flag_hash("CharacterMenu_KeepUICamera");
    static const std::uint32_t swap_hash = coop::host::flag_hash("CharacterMenu_FieldSwapPending");
    static const std::uint32_t slide_hash = coop::host::flag_hash("CharacterMenu_Slide");
    static const std::uint32_t slide_out_hash = coop::host::flag_hash("CharacterMenu_SlideOut");
    CharPageState out;
    out.page_open = flags.get_bool(page_hash).value_or(false);
    out.swap_busy = flags.get_bool(camera_hash).value_or(false) || flags.get_bool(swap_hash).value_or(false) ||
                    flags.get_int(slide_hash).value_or(0) != 0 || flags.get_int(slide_out_hash).value_or(0) != 0;
    return out;
}

// Each module frame after the pick guard: the age's pick written into the mod's value when it is not the shown one.
void CharAgesFrame(EmulatorMemory& memory, std::optional<std::int32_t> pick,
                   const std::optional<std::map<std::uint16_t, std::uint16_t>>& files) {
    CoopCharAges::Input in;
    in.pick = pick;
#ifdef COOP_HOOKSHOT
    // (row 519: read before any lock of ours; his screen's own lock is taken and let go here)
    in.screen_open = CoopPauseTab::CustomizeScreenOpen();
#endif
    {   // Off (the default) and no save-load hold: Frame only forgets the last pick seen; no flag is read
        std::lock_guard lock(g_char_ages_mutex);
        if (!CharAges().stored().on && !g_char_held.load(std::memory_order_relaxed)) {
            CharAges().Frame(in, files);
            return;
        }
    }
    coop::host::GameFlags flags(memory);
    in.childhood = flags.get_bool(kChildhoodHash);
    const CharPageState page = CharPageNow(flags);
    in.page_open = page.page_open;
    in.swap_busy = page.swap_busy;
    in.title = CoopSave::OnTitle();   // (a page of the title too: the age read there is a stale save's)
    CoopCharAges::Step step;
    CoopCharAges::Stored stored;
    static bool published = false;
    {   // (the save is asked under the lock too: the menu's SetOn and SetPick ask from another thread)
        std::lock_guard lock(g_char_ages_mutex);
        step = CharAges().Frame(in, files);
        stored = CharAges().stored();
        if (step.stored_changed) SaveCharAges(stored);
    }
    if (step.stored_changed || !std::exchange(published, true)) PublishCharAges(stored);
    {   // The save load's hold: stopped by his page or swap (the player picks), a pick learnt, or another pick wanted
        // for the age now (an age change); said once.
        std::optional<CoopCharAges::LoadHold::Summary> said;
        {
            std::lock_guard lock(g_char_hold_mutex);
            if (step.stored_changed) g_char_hold.Stop();
            g_char_hold.Follow(stored, in.childhood, files, in.page_open || in.swap_busy || in.screen_open);
            g_char_hold.Expire(CharNowMs());
            g_char_held.store(g_char_hold.held(), std::memory_order_relaxed);
            said = g_char_hold.TakeSummary();
        }
        if (said) {
            LOG_INFO(Core, "coop: characters: save load: pick {} held through {} flag applier passes, the game put "
                           "{} back {} times; ended by {}",
                     said->want, said->passes, said->game_value ? std::to_string(*said->game_value) : std::string("-"),
                     said->put_back, CoopCharAges::EndName(said->end));
        }
    }
    if (step.stored_changed) {
        LOG_INFO(Core, "coop: characters: by age: child {}, adult {}{}", stored.child.value_or(-1),
                 stored.adult.value_or(-1),
                 step.after_screen ? " (the pick changed just after Character Select's Customize screen was left: "
                                     "the player's choice)"
                                   : "");
    }
    if (step.write && coop::host::GameFlags::set_int(memory, kPickHash, *step.write)) {
        {
            std::lock_guard lock(g_char_ages_mutex);
            CharAges().Wrote(*step.write);
        }
        if (step.say) {
            LOG_INFO(Core, "coop: characters: age {}: pick {} -> {} (shown when the game makes the player again: an "
                           "age change or a save load)",
                     in.childhood.value_or(true) ? "child" : "adult", pick.value_or(0), *step.write);
        }
    }
    // Which pick our Link was made with: each new Link actor the object walk sees (a save load, an age change, his
    // swap), the mod's live value then. The first picture's model is the one made from it.
    static std::uint64_t last_link = 0;
    if (const auto link = CoopObjects::OurLinkActor(); link && *link != last_link) {
        last_link = *link;
        if (stored.on) {
            LOG_INFO(Core, "coop: characters: our Link made ({:#x}, {}): the mod's pick {} at its first frame seen, "
                           "wanted {}",
                     *link, in.childhood.value_or(true) ? "child" : "adult",
                     flags.get_int_live(kPickHash).value_or(-1),
                     CoopCharAges::Wanted(stored, in.childhood, files).value_or(-1));
        }
    }
}

// Rows 239/240/241 (coop_char_slots.h): our own Character Select pick, every frame of the module, co-op on or off, on
// the title too, so no save load (title Continue or Load, System Load, Game Over's Try Again, a host's save after a
// join) starts from a pick whose model is not here. 0.11.9 ran it only in a session and only in play: a solo game
// never had it, and a guest had it from the load's first frame. Also registers the save files' fix (FixSavePick) on
// the module's first frame, before the first title.
// npc-customize-2 (solo): your own Character Select pick and the mod's own Customize options, every 30th frame of the
// module, co-op on or off (0.11.11 read them only in a session's Update, so a solo game's Customize screen, its
// menu model and your own model took a picked character for Link and the mod's options were not held).
static void OwnCharacterFrame(EmulatorMemory& memory, std::optional<std::int32_t> pick) {
    // The mod's Customize options for the pick (kCustomFlags: an Int each, 0 to 15; 0 is the model's own).
    static const auto custom_hashes = [] {
        std::array<std::uint32_t, CoopLookShare::kCustomFlags.size()> out{};
        for (std::size_t i = 0; i < out.size(); ++i) {
            out[i] = coop::host::flag_hash(CoopLookShare::kCustomFlags[i]);
        }
        return out;
    }();
    // 0.11.9 (the owner: ONE customizer, co-op's own): the mod's own Customize options are held at 0, the
    // model's own colours, so its code never paints over ours (its per-frame dresser changes only what an
    // option sets; at 0 it reads and goes on; its Customize screen puts the model's own back for an option at 0).
    std::array<std::optional<std::int32_t>, CoopLookShare::kCustomFlags.size()> values{};
    for (std::size_t i = 0; i < custom_hashes.size(); ++i) {
        values[i] = coop::host::GameFlags(memory).get_int(custom_hashes[i]);
    }
    std::size_t cleared = 0;
    for (const std::size_t i : CoopLookShare::OptionsToHold(values)) {
        if (coop::host::GameFlags::set_int(memory, custom_hashes[i], 0)) ++cleared;
    }
    static bool said_held = false;
    if (cleared != 0 && !said_held) {
        said_held = true;
        LOG_INFO(Core, "coop: characters: Character Select's own Customize options set back to the model's own "
                       "({} of them): co-op's look is the one customizer", cleared);
    }
    // What the mod's own code puts on every player-like model, puppets too (coop_char_colours.h Wardrobe).
    CoopCharColours::TheWardrobe().SetViewer(0);
    CoopCharColours::NoteOwnPick(pick, CoopLookShare::kCharacterMax);
}

void PickGuardFrame(Core::System& system) {
    static const std::uint32_t pick_hash = coop::host::flag_hash("CharacterMenu_SelectedCharacter");
    static const bool save_fix_set = [] {
        CoopSave::SetSaveFix([](std::vector<std::uint8_t>& progress) -> std::string {
            const auto scan = CoopPuppetConfig::CharactersWait();
            if (!scan || !scan->own) return {};   // (Character Select's list unreadable: a pick is kept)
            const auto fix = CoopCharSlots::FixSavePick(progress.data(), progress.size(), pick_hash, *scan->own);
            if (!fix.changed) return {};
            return fmt::format("Character Select pick {} has no model here (NPC characters not downloaded): stored "
                               "as Link in the save, so the world loads",
                               fix.was.value_or(0));
        });
        // Row 519 (3.5): Character Select's saved values are each player's own in a co-op save (row 249's own values):
        // the list the kit's merge wrote, plus a fixed floor that holds without it (no merge ran, an old kit): the pick
        // and the mod's Customize option Ints.
        std::vector<std::uint32_t> extras;
        const auto text = CoopPuppetConfig::CharselValuesText();
        const auto listed = text ? CoopCharSlots::ParseCharselValues(*text) : std::nullopt;
        if (listed) extras = *listed;
        extras.push_back(pick_hash);
        for (const char* name : CoopLookShare::kCustomFlags) extras.push_back(coop::host::flag_hash(name));
        coop::host::save::set_extra_own_values(extras);
        LOG_INFO(Core, "coop: save: Character Select's {} saved values are each player's own (from {})",
                 coop::host::save::extra_own_values().size(),
                 listed ? "coop-charsel-values.txt" : "the fixed list");
        return true;
    }();
    (void)save_fix_set;
    static Kernel::KProcess* seen = nullptr;
    static u64 base = 0;
    static CoopCharSlots::Own own;
    static std::optional<std::map<std::uint16_t, std::uint16_t>> files;
    static std::uint32_t tick = 0;
    auto* process = system.ApplicationProcess();
    if (process == nullptr || system.GetApplicationProcessProgramID() != kOcarinaProgramId ||
        CoopGameBuild::Find(Hex(system.GetApplicationProcessBuildID(), 8)) == nullptr) {
        return;
    }
    if (process != seen) {
        seen = process;
        base = Coop::MainOf(system, process);
        tick = 0;
    }
    if (base == 0) return;
    if (tick % 30 == 0) {   // (your own pick for the Customize screen and the dressers, solo too)
        EmulatorMemory memory(system.ApplicationMemory(), base);
        OwnCharacterFrame(memory, coop::host::GameFlags(memory).get_int(pick_hash));
    }
    // Character Select's own model files (row 519 3.2: not the pack's map), scanned again every 10 s on a worker: the
    // present thread never waits for the disk (a hitch every 10 s on a hard disk or an SD card).
    if (tick++ % 600 == 0) {
        CoopPuppetConfig::RescanCharacters();
        CharAgesWrites().Retry();   // (a failed save of the picks, tried again)
    }
    static std::shared_ptr<const CoopPuppetConfig::CharacterScan> scan;
    if (auto latest = CoopPuppetConfig::Characters(); latest != scan) {
        scan = std::move(latest);
        files = scan->own;
        PublishCharFiles(files);
        static bool said_maps = false;   // (once per run: picks use the mod's files, puppets the pack's)
        if (files && !said_maps && scan->has_pack && scan->pack != *files) {
            said_maps = true;
            LOG_INFO(Core, "coop: characters: Character Select has {} models, the puppet pack {}: picks use the mod's, "
                           "puppets the pack's",
                     files->size(), scan->pack.size());
        }
    }
    EmulatorMemory memory(system.ApplicationMemory(), base);
    const auto pick = coop::host::GameFlags(memory).get_int(pick_hash);
    if (!files) {   // (Character Select's list unreadable: a pick is kept; the age picks still run)
        CharAgesFrame(memory, pick, files);
        return;
    }
    const auto step = own.Check(pick, *files);
    if (step.set && coop::host::GameFlags::set_int(memory, pick_hash, *step.set) && step.say) {
        LOG_INFO(Core, "coop: characters: pick {} has no model here (not in Character Select's romfs/Model: NPC "
                       "characters not downloaded): back to {}{}",
                 pick.value_or(0), *step.set, CoopSave::TitleUp() ? " (on the title, before a load)" : "");
        g_pick_said = true;
        CoopPuppetConfig::NoteWantedPick(pick.value_or(0));   // (owner5b 1: the kit's next start downloads them)
    }
    if (!step.set) CharAgesFrame(memory, pick, files);
}

#ifdef COOP_HOOKSHOT
// black-01112 (coop_stuck_load.h): every frame of the module, co-op on or off. The game's own scene load
// (Sequence_IsLoadingBanc) still on after kStuckMs: one log line, a record in bug-reports/coop-stuck (the next title
// asks for /bugreport: coop_title.cpp LookForAsk), one chat line in a session. Read every 6th frame (100 ms).
// tooling-stuck-load-record-0143: the record and the log say what the load was (CoopStuckLoad::About), one short line
// says whether the record was kept (the long problem line is cut in the kits' reports), and a marked load left with
// the load on (the title, the game's end: StuckLoadExit) or still on at kStillMs adds a line to the record.
namespace {
struct StuckState {
    std::mutex mutex;   // (the frame, and Shutdown's StuckLoadExit)
    CoopStuckLoad::Watch watch;
    CoopProblemAsk::StuckRecord record;   // the record this run made (taken back when the load ends after all)
    std::string map;                      // the last map our Link was read in
};
StuckState& Stuck() {
    static StuckState* state = new StuckState;   // (never destroyed: Shutdown may run from a static destructor)
    return *state;
}

// A Step::left or Step::still: one line to the record and the log. Under the state's lock.
void StuckRecordLine(StuckState& st, CoopStuckLoad::Step step, bool exit) {
    std::string line;
    if (step == CoopStuckLoad::Step::left) line = CoopStuckLoad::LeftLine(st.watch.LeftMs(), exit);
    else if (step == CoopStuckLoad::Step::still) line = CoopStuckLoad::StillLine();
    else return;
    const bool added = st.record.Append(line + "\n");
    LOG_INFO(Core, "coop: stuck load: {} (record {}: {})", line, st.record.name().empty() ? "none" : st.record.name(),
             added ? "line added" : "not on disk");
}
}  // namespace

// The game ends (the process went, or the module stops): a marked load still on is "left ... (exit)" in its record.
void StuckLoadExit() {
    StuckState& st = Stuck();
    std::lock_guard lock(st.mutex);
    StuckRecordLine(st, st.watch.Exit(), true);
}

void StuckLoadFrame(Core::System& system) {
    static const std::uint32_t loading_hash = coop::host::flag_hash("Sequence_IsLoadingBanc");
    static Kernel::KProcess* seen = nullptr;
    static u64 base = 0;
    static std::uint32_t tick = 0;
    static std::uint64_t requests = 0;           // the game's event requests read so far (the opening's: kOpeningMs)
    StuckState& st = Stuck();
    std::lock_guard lock(st.mutex);
    auto* process = system.ApplicationProcess();
    if (process == nullptr || system.GetApplicationProcessProgramID() != kOcarinaProgramId ||
        CoopGameBuild::Find(Hex(system.GetApplicationProcessBuildID(), 8)) == nullptr) {
        StuckRecordLine(st, st.watch.Exit(), true);   // (the game stopped with a marked load on)
        g_new_file_opening = false;
        return;
    }
    if (process != seen) {
        StuckRecordLine(st, st.watch.Exit(), true);
        seen = process, base = Coop::MainOf(system, process), tick = 0;
        st.watch = {};
        st.map.clear();
        g_new_file_opening = false;
    }
    if (base == 0 || tick++ % 6 != 0) return;
    EmulatorMemory memory(system.ApplicationMemory(), base);
    CoopStuckLoad::Sample sample;
    sample.title_up = CoopSave::TitleUp();
    sample.title_screen = CoopSave::TitleScreen();   // (a page of the title, Options: still the title)
    sample.loading = coop::host::GameFlags(memory).get_bool(loading_hash).value_or(false);
    if (!sample.title_up && !sample.title_screen && !sample.loading) {   // (the title's own scene has a Link)
        if (const auto reading = coop::host::PlayerReader(memory).read()) {
            sample.link = true;
            if (reading->scene) st.map = *reading->scene;
        }
    }
    // fix-stuck-load-0141: New Game's load plays the opening's movie (coop_stuck_load.h kOpeningMs); the game's own
    // request for the opening, as New Game+ reads it (coop_ngplus.cpp Frame), tells that load.
    for (const auto& r : CoopLiveEvents::TheGameRequests().Since(requests)) {
        if (r.taken && CoopNgPlus::IsNewFileOpening(r.name)) sample.opening = true;
    }
    const std::uint64_t now = SteadyMs();
    const CoopStuckLoad::Step step = st.watch.Frame(sample, now);
    g_new_file_opening = st.watch.Opening();
    switch (step) {
    case CoopStuckLoad::Step::stuck: {
        const std::int64_t now_s = std::chrono::duration_cast<std::chrono::seconds>(
                                       std::chrono::system_clock::now().time_since_epoch())
                                       .count();
        const std::string line =
            fmt::format("a scene load (the game's Sequence_IsLoadingBanc) has run {} s and not ended: the game waits "
                        "for something that does not come (row 242: a mod's file naming a file no folder has). "
                        "Longshot's 'fs: ... not found' lines above name the missing files{}",
                        st.watch.LoadMs() / 1000,
                        st.watch.Opening() ? " (a new file's opening: its movie's time allowed on top)" : "");
        CoopStuckLoad::About about;
        about.began = st.watch.BeganAt();
        about.map = st.map;
        about.menu_gone_ms = st.watch.MenuGoneMs();
        if (Coop* coop = Get()) about.coop = coop->Hosting() ? CoopStuckLoad::CoopState::host
                                                             : CoopStuckLoad::CoopState::guest;
        about.save_coming = CoopSave::HostSaveComing();
        about.session_live = CoopSave::SessionLive();
        about.opening = st.watch.Opening();
        about.free_mb = CoopHostMenu::CommitFreeMb();
        about.title = CoopSave::TitleUp()       ? CoopStuckLoad::TitleState::up
                      : CoopSave::TitleScreen() ? CoopStuckLoad::TitleState::page
                                                : CoopStuckLoad::TitleState::gone;
        about.title_focus = CoopSave::TitleFocus();
        const std::string what = CoopStuckLoad::AboutText(about);
        const bool kept = st.record.Write(CoopFiles::BugReports(), CoopProblemAsk::StuckName(now_s),
                                          line + "\n" + what + "\n");
        LOG_WARNING(Core, "coop: stuck load: {}; {}", line,
                    kept ? "the next title asks for /bugreport (bug-reports\\coop-stuck\\" + st.record.name() + ")"
                         : std::string("its record could not be written"));
        LOG_WARNING(Core, "coop: stuck load: the load {}", what);
        LOG_WARNING(Core, "coop: stuck load: record {} {}", st.record.name(),
                    kept ? std::string("kept (the next title asks for /bugreport)")
                         : "not written (" + st.record.why() + ")");
        if (Get() != nullptr) g_stuck_said = true;   // (a session's chat; solo: the log and the next title)
        break;
    }
    case CoopStuckLoad::Step::ended:
        LOG_INFO(Core, "coop: stuck load: it ended after all (Link is in the world): its record goes");
        st.record.Take();   // (from the folder it was written to: CoopProblemAsk::StuckRecord)
        break;
    case CoopStuckLoad::Step::unclear:
        LOG_INFO(Core, "coop: stuck load: no Link for {} s, with no scene load and no title (a cutscene, a movie or "
                       "the staff roll; a black screen here is not a load): logged only",
                 CoopStuckLoad::kStuckMs / 1000);
        break;
    case CoopStuckLoad::Step::left:
    case CoopStuckLoad::Step::still:
        StuckRecordLine(st, step, false);
        break;
    case CoopStuckLoad::Step::none:
        break;
    }
}
#endif

// Trial of Courage grants (design-rogue-levelup P3): a pick's gift written into our game's flags, Life and MaxLife
// into our Link's Life component first (LinkBackedFlags, as the cheats' gift and the shared pickups), solo or in a
// session (a run's flags are not shared: FlagWatcher::set_run); my inventory's grant levels read for the roll.
// Nothing while no run's levels are on (CoopRogueGrants::Wanted).
// build-trial-child-start-0144: Adult Link's age change, the game's own way (as the Master Sword's pedestal and the
// Song of Time do it): the adult kit's sword and shield named in PlayerStatus.EquipWeapon / EquipShield and
// Sequence_IsChildhood off, both through the game's setter queue (they last through the load and the run's saves),
// then the area loaded again by the game's map change event (CoopTeleport::MapChange, held until our Link stands free):
// the load makes Player_Adult. The scene is the arena row's adult scene (a sealed room: the same room; Hyrule Field:
// HyruleField_Adult) at the row's start point; elsewhere (not an arena row's scene) our scene's adult name when it has
// one, else our scene again.
namespace {
void RogueAgeUp(EmulatorMemory& memory) {
    static const std::uint32_t weapon = coop::host::flag_hash("PlayerStatus.EquipWeapon");
    static const std::uint32_t shield = coop::host::flag_hash("PlayerStatus.EquipShield");
    const CoopRogue::Wear wear = CoopRogue::WearOf(CoopRogue::Age::adult);
    const bool worn = coop::host::GameFlags::set_string64(memory, weapon, wear.weapon) &&
                      coop::host::GameFlags::set_string64(memory, shield, wear.shield);
    const bool aged = coop::host::GameFlags::set_bool(memory, kChildhoodHash, false);
    const std::string now = coop::host::GameFlags(memory).get_string64(CoopRogue::kSaveBanc).value_or("");
    std::string scene, start;
    for (const auto& row : CoopRogueArena::kRows) {
        if (!CoopRogueArena::InScene(row, now)) continue;
        scene = std::string(CoopRogueArena::SceneOf(row, true));
        start = std::string(row.start);
        break;
    }
    if (scene.empty() && now.ends_with("_Child")) scene = now.substr(0, now.size() - 6) + "_Adult";
    if (scene.empty()) scene = now;
    const bool asked = !scene.empty() && CoopTeleport::MapChange(scene, start);
    const bool ok = worn && aged && asked;
    const std::string line = fmt::format("rogue: Adult Link: wear {} {}, age {}, area load {} ({}{})", wear.weapon,
                                         wear.shield, aged ? "adult" : "NOT set", asked ? "asked" : "NOT asked",
                                         scene.empty() ? "no scene" : scene, start.empty() ? "" : " at " + start);
    if (ok) {
        LOG_INFO(Core, "coop: {}", line);
    } else {
        LOG_WARNING(Core, "coop: {}{}", line, worn ? "" : " (the wear NOT queued)");
    }
}
}  // namespace

void RogueGrantsFrame(Core::System& system) {
    if (!CoopRogueGrants::Wanted()) return;
    static Kernel::KProcess* seen = nullptr;
    static u64 base = 0;
    auto* process = system.ApplicationProcess();
    if (process == nullptr || system.GetApplicationProcessProgramID() != kOcarinaProgramId ||
        CoopGameBuild::Find(Hex(system.GetApplicationProcessBuildID(), 8)) == nullptr) {
        return;
    }
    if (process != seen) {
        seen = process;
        base = Coop::MainOf(system, process);
    }
    EmulatorMemory memory(system.ApplicationMemory(), base);
    coop::host::GameFlagStore flags(memory);
    // rca-fairy-grant-not-readable-0144: a bottle's contents is a game Enum, which GameFlagStore does not read or write;
    // the grants (and the held view the roll reads) see it through the game's own Enum port.
    CoopRogueGrants::EnumBackedFlags game(
        flags, [&memory](std::uint32_t hash) { return coop::host::GameFlags(memory).get_enum(hash); },
        [&memory](std::uint32_t hash, std::uint32_t value) {
            return coop::host::GameFlags::set_enum(memory, hash, value);
        });
    CoopLinkLife::GameLinkLife link(system, base);
    // (OurLinkState, not OurState: a split-screen run with no session has no player number, OurState says up there)
    for (const auto& line : CoopRogueGrants::Frame(game, &link, CoopDbno::OurLinkState() != CoopDbno::State::up)) {
        if (line.find("NOT given") != std::string::npos) {
            LOG_WARNING(Core, "coop: {}", line);
        } else {
            LOG_INFO(Core, "coop: {}", line);
        }
    }
    // fix-trial-age-pick-black-screen-0152: not while the party's pause holds the world (another pick owed, another player
    // still choosing) nor under a game menu (its ask gives up after 5 s of it): the age and its load stay one step.
    if (!CoopRogue::PartyHeld() && !CoopTeleport::MenuInFront() && CoopRogueGrants::TakeAgeUp()) RogueAgeUp(memory);
}

void OnFrameBody(Core::System& system) {
    // rca-mp-tab-after-host-left-0144: one present a frame on every path (session, solo, read only), counted here and
    // not in Coop::Frame: a game with no session never ran that, so CoopFresh's count stood still in solo and every
    // net judged by it (CoopMenuGivenUp: the Map back after a lost R) never fired; the ended session's last Frame
    // would have counted twice.
    CoopFresh::Present();
    PickGuardFrame(system);
#ifdef COOP_HOOKSHOT
    {   // (its own guard: a throw costs only this check, not the frame's co-op)
        static CoopBoundary::Site site{"CoopHook::StuckLoadFrame"};
        CoopBoundary::Run(site, [&] { StuckLoadFrame(system); },
                          [](const char* where, const char* what, std::uint64_t n) {
                              LOG_ERROR(Core, "coop: {} threw ({}, {} so far): the stuck-load check skipped this "
                                              "frame", where, what, n);
                          });
    }
#endif
    CoopFrameTop::Here("pick-guard-and-stuck-load");  // fix-283: the part that just ran (coop_frame_top.h)
    CoopObjects::OnFrame(system);
    CoopFrameTop::Here("objects-frame");  // fix-283: the part that just ran (coop_frame_top.h)
    {   // player report 120: the slot our game plays (Hookshot's patch 0025; solo too). Its own guard: a slot folder
        // that throws (a path the PC's code page cannot hold, no memory) costs only the slot, not the frame's co-op.
        static CoopBoundary::Site site{"CoopSave::PollSlotOpens"};
        CoopBoundary::Run(site, [] { CoopSave::PollSlotOpens(); },
                          [](const char* where, const char* what, std::uint64_t n) {
                              LOG_ERROR(Core, "coop: {} threw ({}, {} so far): the played save slot not read this "
                                              "frame", where, what, n);
                          });
    }
    CoopFrameTop::Here("slot-opens");  // fix-283: the part that just ran (coop_frame_top.h)
    CoopTestInput::OnFrame(system);
    CoopFrameTop::Here("test-input");  // fix-283: the part that just ran (coop_frame_top.h)
    {   // (its own guard: a throw costs only this frame's grants)
        static CoopBoundary::Site site{"CoopHook::RogueGrantsFrame"};
        CoopBoundary::Run(site, [&] { RogueGrantsFrame(system); },
                          [](const char* where, const char* what, std::uint64_t n) {
                              LOG_ERROR(Core, "coop: {} threw ({}, {} so far): the trial's grants skipped this "
                                              "frame", where, what, n);
                          });
    }
    CoopFrameTop::Here("rogue-grants");  // the part that just ran (coop_frame_top.h)
    Start();
    CoopFrameTop::Here("start");  // fix-283: the part that just ran (coop_frame_top.h)
    // g_coop only changes in Start (before this), End (which keeps the old
    // one alive until Shutdown) and Shutdown (after
    // emulation has stopped), so it stays valid for this frame.
    auto* coop = Get();
    {   // minimap-b: a session started or ended (the drop log's line; the solo keeper's baseline is dropped)
        static CoopSessionEnd::LastFrame<Coop> last;
        if (const auto change = last.Note(coop); change.started || change.ended) {
            coop::host::map_drop_log().note(change.started ? "co-op session started" : "co-op session ended");
            g_keeper_reset.store(true);
            g_solo_view.Clear();  // row 112: the session's frame from now, and a fresh reading after it
            if (change.started) g_after_session.Stop();
            CoopHallway::ResetAnswers();
        }
        // Left from the menu (End): every part forgets the session on a frame that is not connected (the objects'
        // owners and copies, bosses held for their owner, spawns, drops, the time, the HUD, ...), as on a drop,
        // but no frame came after End. The ended session gets that one frame once End has stopped and kept it.
        if (Coop* ended = last.Take(LastEnded(), g_mod_refused)) {
            ended->Frame(system);
            TheLentKeys().forget();  // (given back in that frame; solo from here, and its save loads tell nothing)
            CoopEnemyFormsGame::SessionOver();
            g_after_session.Start();
        }
    }
    // The game's main may be patched (or refused for a code mod) after co-op
    // started: then co-op disconnects and stays off (issue 136). The
    // Coop object stays until Shutdown: the overlay may hold it.
    if (CoopSites::MustStopForMod(coop != nullptr, g_mod_refused, coop ? CoopSvc::Refusal() : std::string{})) {
        g_mod_refused = true;
        LOG_WARNING(Core, "coop: off: a code mod is installed ({} is not the game's own). Co-op "
                          "does not work with code or cheat mods: remove them or turn them off "
                          "in the game's Add-Ons. Disconnecting.",
                    CoopSvc::Refusal());
        coop->End(false);
        // Our own table only (no game write): a copy boss held at life 1 for its owner can die again here.
        if (CoopBossNative::Table& bosses = CoopBossNative::TheTable(); bosses.BrainOn()) {
            bosses.Publish({});
        }
    }
    CoopFrameTop::Here("session-change-and-mod-check");  // fix-283: the part that just ran (coop_frame_top.h)
    switch (CoopSessionEnd::PathOf(coop != nullptr, g_mod_refused)) {
    case CoopSessionEnd::Path::session:
        coop->Frame(system);
        CoopFrameTop::Here("session-frame");  // fix-283: the part that just ran (coop_frame_top.h)
        break;
    case CoopSessionEnd::Path::solo:
        CoopSave::SoloFrame();   // remount-leave: a guest that left goes back to its own saves on the title
        LocalFrameOff(system, true);
        break;
    case CoopSessionEnd::Path::read_only: {
        // Issue 136, with or without a session before: what is not multiplayer and only reads the game goes on
        // (the Customize picture; the menus and settings never needed a session), nothing is written to it.
        static bool said = false;
        if (!std::exchange(said, true)) {
            LOG_INFO(Core, "coop: a code mod is installed: solo features that only read the game go on (the "
                           "Customize picture, menus, settings); nothing is written to the game (story and map "
                           "mends, split screen, a left session's clean-up) while the mod is installed");
        }
        CoopSave::SoloFrame();   // (the save folder only, through the exe's own mount: nothing written to the game)
        LocalFrameOff(system, false);
        break;
    }
    }
}
}  // namespace

namespace {
// The disk workers (the character scan, the picks' file) stopped and joined, a pick still waiting written: from
// Shutdown (Lichii's window close, Longshot's co-op stop), while every thread is alive and before any static goes.
void StopWorkers() {
    CoopPuppetConfig::StopCharacterScans();
    CharAgesWrites().Stop();
    GanonSwordWrites().Stop();
}
}  // namespace

void Shutdown() {
#ifdef COOP_HOOKSHOT
    StuckLoadExit();   // (a marked load still on when the game ends: "left ... (exit)" in its record)
#endif
    Stop(false);
    StopWorkers();
}

std::string OwnRelease() {
    return coop::protocol::coop_release(OwnBuildId());
}

bool Begin(Settings settings) {
    std::lock_guard lock(g_mutex);
    if (g_shut_down || g_coop || g_mod_refused || settings.server.empty()) {
        return false;
    }
    g_started = true;  // Start() then reads no coop.ini
    settings.from_menu = true;
    LOG_INFO(Core, "coop: on (from the menu), server {}:{}, name '{}', join password {}", settings.server,
             settings.port, settings.name, settings.password.empty() ? "none" : "set");
    if (g_chosen_color) {
        settings.color = *g_chosen_color;
    }
    WithPlayerKey(settings);
    auto coop = std::make_unique<Coop>(std::move(settings));
    if (!coop->Begin()) {
        return false;
    }
    g_coop = std::move(coop);
    g_solo_chat.Clear();
    return true;
}

void End() {
    std::unique_ptr<Coop> coop;
    {
        std::lock_guard lock(g_mutex);
        coop = std::move(g_coop);
    }
    if (!coop) {
        return;
    }
    coop->End(false);
    LOG_INFO(Core, "coop: off (left from the menu)");
    std::lock_guard lock(g_mutex);
    g_ended.push_back(std::move(coop));
}

void SetJoinPassword(const std::string& password) {
    std::lock_guard lock(g_mutex);
    if (g_coop) {
        g_coop->SetJoinPassword(password);
        LOG_INFO(Core, "coop: this game's own reconnect uses the new join password");   // (never the password)
    }
}

void SetSteamHere(std::uint64_t member) {
    std::lock_guard lock(g_mutex);
    if (g_coop) {
        g_coop->SetSteamHere(member);
    }
}

std::optional<std::uint64_t> TakeSteamHost() {
    std::lock_guard lock(g_mutex);
    return g_coop ? g_coop->TakeSteamHost() : std::nullopt;
}

void SetSteamWay(std::uint16_t game_port, std::uint16_t link_port) {
    std::lock_guard lock(g_mutex);
    if (g_coop) {
        g_coop->SetSteamWay(game_port, link_port);
    }
}

void SetSteamLinkPort(std::uint16_t link_port) {
    std::lock_guard lock(g_mutex);
    if (g_coop) {
        g_coop->SetSteamLinkPort(link_port);
    }
}

void SetName(const std::string& name) {
    std::lock_guard lock(g_mutex);
    if (g_coop) {
        g_coop->SetName(name);
    }
}

void SetColor(std::optional<std::uint32_t> color) {
    CoopPuppet::SetOwnColor(color);  // the test puppet and your name's colour
    std::lock_guard lock(g_mutex);
    g_chosen_color = color;
    if (g_coop) {
        g_coop->SetColor(color);
    }
    LOG_INFO(Core, "coop: colour changed in the game: {}",
             color ? CoopColors::Text(*color) : std::string("none chosen (slot colour)"));
}

void SetHeld(bool held) {
    g_game_held.store(held, std::memory_order_relaxed);
}

void SetTyping(bool typing) {
    g_typing.store(typing, std::memory_order_relaxed);
}

bool Typing() {
    return g_typing.load(std::memory_order_relaxed);
}

std::vector<OverlayLine> OverlayLines() {
    if (g_mod_refused) {
        return {{"Co-op is off: a code mod is installed"}};
    }
    if (auto* coop = Get()) {
        return coop->Lines();
    }
    return {};
}

namespace {
// player-markers-toggle-0144: the Name tags switch (on unless LICHII_COOP_NAME_TAGS says 0, no, off or false).
bool NameTagsFromEnv() {
    std::string v = EnvString("LICHII_COOP_NAME_TAGS");
    std::transform(v.begin(), v.end(), v.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return !(v == "0" || v == "no" || v == "off" || v == "false");
}
std::atomic<bool> g_name_tags{NameTagsFromEnv()};
std::optional<Markers> AsTagsSet(std::optional<Markers> markers) {
    if (markers) {
        KeepShownTags(*markers, g_name_tags.load(std::memory_order_relaxed));
    }
    return markers;
}
}  // namespace

void SetNameTags(bool on) { g_name_tags.store(on, std::memory_order_relaxed); }
bool NameTagsOn() { return g_name_tags.load(std::memory_order_relaxed); }

std::optional<Markers> CurrentMarkers() {
    if (g_mod_refused) {
        return std::nullopt;
    }
    if (auto* coop = Get()) {
        return AsTagsSet(coop->CurrentMarkers());
    }
    return std::nullopt;
}

std::optional<Markers> MarkersNow() {
    if (g_mod_refused) {
        return std::nullopt;
    }
    if (auto* coop = Get()) {
        return AsTagsSet(coop->MarkersNow());
    }
    return std::nullopt;
}

std::optional<PlacedPoints> PlaceNow(const std::vector<std::array<float, 3>>& points) {
    // Needs no Coop (co-op idle, a code mod's refusal): the camera alone, with Place's own freshness rule.
    static const bool flip_y = EnvFlag("LICHII_COOP_CAMERA_FLIP_Y");
    static std::mutex fresh_mutex;
    static CoopFresh::Serial fresh;
    const auto camera = CoopCamera::Now();
    {
        std::lock_guard lock(fresh_mutex);
        if (!CoopCamera::Fresh(fresh, camera, Clock::now(), CoopFresh::Presents())) {
            return std::nullopt;
        }
    }
    coop::overlay::Camera c;
    FillCamera(*camera, flip_y, c);
    PlacedPoints out;
    out.width = camera->width;
    out.height = camera->height;
    out.points.reserve(points.size());
    for (const auto& p : points) {
        const auto at = coop::overlay::place(c, coop::overlay::Vec3{p[0], p[1], p[2]});
        out.points.push_back(at ? std::optional<std::array<float, 3>>({at->x, at->y, at->depth}) : std::nullopt);
    }
    return out;
}

bool CurrentMapView(MapView& out) {
    // A session's frame, but never one stopped for a code mod (issue 136: its Coop stays until Shutdown).
    if (!g_mod_refused) {
        if (auto* coop = Get()) {
            if (!coop->CurrentMapView(out)) {
                return false;
            }
            out.solo = false;
            return true;
        }
    }
    // Row 112 (#74): co-op idle is not "no Link": our own Link as LocalFrameOff read it, no other players. Also with
    // a code mod: the Customize picture only reads the game.
    CoopSoloView::View solo;
    if (!g_solo_view.Get(solo, CoopSoloView::Clock::now())) {
        return false;
    }
    out.scene.assign(solo.scene);
    out.self = solo.self;
    out.adult = solo.adult;
    out.event = solo.event;
    out.link = solo.link;
    out.solo = true;
    out.others.clear();
    return true;
}

bool SendChat(const std::string& text) {
    if (g_mod_refused) {
        return false;
    }
    auto* coop = Get();
    return coop && coop->SendChat(text);
}

namespace {
// A typed line was not sent: the notice says why (SendTypedChat, SendWhisper) and the log names it.
void SayNotSent();
} // namespace

bool SendWhisper(std::uint8_t number, const std::string& text) {
    auto* coop = g_mod_refused ? nullptr : Get();
    if (coop && coop->SendWhisper(number, text)) {
        return true;
    }
    SayNotSent();
    return false;
}

bool InPublicGame() {
    auto* coop = g_mod_refused ? nullptr : Get();
    return coop != nullptr && coop->InPublicGame();
}

std::vector<std::uint8_t> WhisperTargets() {
    auto* coop = g_mod_refused ? nullptr : Get();
    return coop ? coop->WhisperTargets() : std::vector<std::uint8_t>{};
}

std::uint8_t LastWhisperer() {
    auto* coop = g_mod_refused ? nullptr : Get();
    return coop ? coop->LastWhisperer() : 0;
}

namespace {
std::atomic<bool (*)(const std::string&)> g_local_commands{nullptr};   // (SetLocalCommands)
} // namespace

void SetLocalCommands(bool (*commands)(const std::string& text)) {
    g_local_commands.store(commands, std::memory_order_release);
}

bool SendTypedChat(const std::string& text) {
    // tooling-test-rogue-offer-0144: the module's commands first (what the chat box tried before calling here), so every
    // caller (chat box, test act 'chat') runs the same chain; without the dev switches they say false, as before.
    if (auto* commands = g_local_commands.load(std::memory_order_acquire); commands != nullptr && commands(text)) {
        return true;
    }
    // Trial of Courage P0a: /rogue with LICHII_COOP_ROGUE_DEV=1 (solo too: no session needed); otherwise chat as ever.
    // P0 spawn first: its /rogue make and /rogue clear (coop_rogue_spawn.h); any other /rogue line is the Runner's.
    std::optional<std::string> answer;
    if (!g_mod_refused && CoopRogueEffectsGame::DevOn()) {
        answer = CoopRogueSpawn::OnChat(text);
    }
    if (!answer && !g_mod_refused) {
        answer = CoopRogueEffectsGame::OnChat(text);
    }
    if (answer) {
        if (Coop* coop = Get()) {
            coop->Notice(std::move(*answer));
        } else {
            g_solo_chat.Add(std::move(*answer), true);
        }
        return true;
    }
    if (SendChat(text)) {
        return true;
    }
    SayNotSent();
    return false;
}

namespace {
void SayNotSent() {
    Coop* coop = g_mod_refused ? nullptr : Get();
    const CoopChat::NotSent why = g_mod_refused ? CoopChat::NotSent::co_op_off
                                  : coop        ? coop->WhyNotSent()
                                                : CoopChat::NotSent::no_session;
    LOG_INFO(Core, "coop: chat not sent ({}); the box stays open", CoopChat::NotSentName(why));
    std::string line = CoopChat::NotSentLine(why);
    if (coop) {
        coop->Notice(std::move(line));
    } else {
        g_solo_chat.Add(std::move(line), true);
    }
}
} // namespace

void LocalNotice(std::string line) {
    Coop* coop = g_mod_refused ? nullptr : Get();
    if (coop) {
        coop->Notice(std::move(line));
    } else {
        g_solo_chat.Add(std::move(line), true);
    }
}

void EndNotice(std::string line) { SoloNotice(std::move(line)); }

std::uint64_t SessionSerial() {
    auto* coop = g_mod_refused ? nullptr : Get();
    return coop ? coop->Serial() : 0;
}

bool SendReportOffer(const std::array<std::uint8_t, 16>& id, std::uint64_t session) {
    auto* coop = g_mod_refused ? nullptr : Get();
    return coop && coop->Serial() == session && coop->SendReportOffer(id);
}

std::vector<ReportOfferIn> TakeReportOffers() {
    if (!g_report_offers_new.exchange(false, std::memory_order_acquire)) return {};   // (each frame: no lock)
    std::lock_guard lock(g_report_offers_mutex);
    return std::exchange(g_report_offers, {});
}

std::vector<ChatLine> ChatHistory() {
    if (g_mod_refused) {
        return {};
    }
    if (auto* coop = Get()) {
        return coop->ChatLines(CoopChat::kHistory);
    }
    return {};
}

std::vector<ChatLine> ChatLines(std::size_t most) {
    if (auto* coop = g_mod_refused ? nullptr : Get()) {
        return coop->ChatLines(most);
    }
    std::vector<ChatLine> out;   // no session: SendTypedChat's notices (Solo, co-op off)
    const auto now = CoopChat::Clock::now();
    for (auto& l : g_solo_chat.Lines(most)) {
        const auto age = std::chrono::duration_cast<std::chrono::milliseconds>(now - l.at);
        out.push_back({std::move(l.text), l.notice, static_cast<std::uint64_t>(age.count())});
    }
    return out;
}

std::vector<PlayerRow> PlayerList() {
    if (g_mod_refused) {
        return {};
    }
    if (auto* coop = Get()) {
        return coop->PlayerList();
    }
    return {};
}

} // namespace CoopHook

namespace CoopCharAges {
Stored Current() {
    std::lock_guard lock(CoopHook::g_char_ages_mutex);
    return CoopHook::CharAges().stored();
}
void SetOn(bool on) {
    Stored now;
    {
        std::lock_guard lock(CoopHook::g_char_ages_mutex);
        CoopHook::CharAges().SetOn(on);
        now = CoopHook::CharAges().stored();
        CoopHook::SaveCharAges(now);
    }
    CoopHook::PublishCharAges(now);
}
void SetPick(bool child, std::int32_t n) {
    Stored now;
    {
        std::lock_guard lock(CoopHook::g_char_ages_mutex);
        CoopHook::CharAges().SetPick(child, n);
        now = CoopHook::CharAges().stored();
        CoopHook::SaveCharAges(now);
    }
    CoopHook::PublishCharAges(now);
}

// Wrap 6 (the save is in; the area load that makes the player comes after): the pick for the save's age, in place.
void AtSaveLoaded(coop::host::WritableGameMemory& memory) {
    const CoopHook::CharAgesView view = CoopHook::CharAgesViewNow();
    if (!view.stored.on) return;
    coop::host::GameFlags flags(memory);
    const auto childhood = flags.get_bool(CoopHook::kChildhoodHash);
    const auto live = flags.get_int_live(CoopHook::kPickHash);
    const auto want = Wanted(view.stored, childhood, view.files);
    std::optional<std::int32_t> write;
    {
        std::lock_guard lock(CoopHook::g_char_hold_mutex);
        write = CoopHook::g_char_hold.Loaded(want, live, CoopHook::CharNowMs());
        CoopHook::g_char_held.store(CoopHook::g_char_hold.held(), std::memory_order_relaxed);
    }
    const char* age = !childhood ? "age unknown" : *childhood ? "child" : "adult";
    if (!want) {
        LOG_INFO(Core, "coop: characters: save load ({}): no pick for this age, the save's {} kept", age,
                 live.value_or(-1));
        return;
    }
    const bool ok = write && CoopHook::WriteCharPickNow(memory, *write);
    LOG_INFO(Core, "coop: characters: save load ({}): the save's pick {}, wanted {}: {}; read back {}", age,
             live.value_or(-1), *want, !write ? "already there" : ok ? "written in place" : "NOT written",
             flags.get_int_live(CoopHook::kPickHash).value_or(-1));
}

// Wrap 1, phase 1 (the game's flag applier ran): while held, a value the game put back is written in place again,
// as long as it is still the pick wanted for Link's age now and the player is not picking on his page (an age change
// or his page ends the hold here, on the game's thread, before the frame sees it: no pass writes the other age's
// pick, nor the held pick over the one the player just picked).
void AtFlagsApplied(coop::host::WritableGameMemory& memory) {
    if (!CoopHook::g_char_held.load(std::memory_order_relaxed)) return;
    const CoopHook::CharAgesView view = CoopHook::CharAgesViewNow();
    coop::host::GameFlags flags(memory);
    const auto childhood = flags.get_bool(CoopHook::kChildhoodHash);
    const auto live = flags.get_int_live(CoopHook::kPickHash);
    const CoopHook::CharPageState page = CoopHook::CharPageNow(flags);
    std::optional<std::int32_t> write;
    bool first = false;
    {
        std::lock_guard lock(CoopHook::g_char_hold_mutex);
        CoopHook::g_char_hold.Follow(view.stored, childhood, view.files, page.page_open || page.swap_busy);
        write = CoopHook::g_char_hold.Applied(live, CoopHook::CharNowMs());
        CoopHook::g_char_held.store(CoopHook::g_char_hold.held(), std::memory_order_relaxed);
        first = write && CoopHook::g_char_hold.put_backs() == 1;   // (once per hold: each load says its first)
    }
    if (write) {
        const bool ok = CoopHook::WriteCharPickNow(memory, *write);
        if (first) {   // (the hold's summary says how many; this says the first, the moment it happens)
            LOG_INFO(Core, "coop: characters: save load: the game's flag applier put {} back over the pick {}: {}",
                     live.value_or(-1), *write, ok ? "written in place again" : "NOT written");
        }
    }
}
} // namespace CoopCharAges
