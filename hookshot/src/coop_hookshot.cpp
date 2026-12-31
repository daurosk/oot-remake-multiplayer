// SPDX-License-Identifier: GPL-3.0-or-later
//
// Co-op inside Hookshot (docs/hookshot.md): hookshot_coop.dll, loaded by our
// patch's host/coop_bridge.c. It runs lichii/hook's co-op unchanged: the
// emulator's API slice the hook uses is answered by hookshot/compat from the
// bridge's table (CoopRuntime below). What differs from the emulator is only
// how the hook is driven:
// - hos_coop_frame at the every-frame site runs CoopHook::OnFrame, then the
//   callers' game calls (CoopCallers::RunFrame) directly, where the emulator's
//   cave asks them one at a time through `svc #0xf4` (coop_svc.cpp);
// - the AI hold reads the same table the emulator's hold cave reads
//   (coop_hold.h), at the same place in main;
// - settings: coop.ini (CoopFiles::CoopIni: v4 the bridge's choice, the profile's first), then the LICHII_COOP_* variables,
//   as in the emulator (the kit's launcher sets them from coop-options.ini).
#include "coop_hookshot.h"
#include "coop_steam_link.h"
#include "coop_steam_way.h"
#include "coop/protocol/messages/session.hpp"
#include "coop_game_clock.h"
#include "coop_log_quiet.h"

#include <algorithm>
#include <cctype>
#include <array>
#include <cstddef>
#include <cstdio>
#include <atomic>
#include <mutex>
#include <chrono>
#include <cstdlib>
#include <bit>
#include <cstring>
#include <fstream>
#include <iterator>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <tuple>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "common/fs/path_util.h"
#include "common/logging.h"
#include "coop_callers.h"
#include "coop_camera.h"
#include "coop_enemy_base.h"
#include "coop_enemy_set.h"
#include "coop_enemy_forms.h"
#include "coop_cheats.h"
#include "coop_core_switches.h"
#include "coop_cheats_panel.h"
#include "coop_debug_panels.h"
#include "coop_playtest.h"
#include "coop_talk_marks.h"
#include "coop_talk_text.h"
#include "coop_char_colours.h"
#include "coop_gear_params.h"
#include "coop_story_elite.h"
#include "coop_chat_log.h"
#include "coop_chatbox.h"
#include "coop_draw.h"
#include "coop_map_icons.h"
#include "coop_dbno_draw.h"
#include "coop/host/map_drop_log.hpp"
#include "coop/host/mirror_shield.hpp"
#include "coop/host/save_transfer.hpp"
#include "coop_char_ages.h"
#include "coop_flag_native.h"
#include "coop_flags.h"
#include "coop_game_build.h"
#include "coop_i18n.h"
#include "coop_mod_share.h"
#include "coop_native_ui.h"
#include "coop_nav_lock.h"
#include "coop_party_hud.h"
#include "coop_race_mode.h"
#include "coop_save.h"
#include "coop_hold.h"
#include "coop_counters.h"
#include "coop_world.h"
#include "coop_difficulty.h"
#include "coop_rogue_director.h"   // design-rogue-hordes P1: RunOn (the kill gate's rule rogue)
#include "coop_rogue_effects_game.h"
#include "coop_rogue_prop_game.h"
#include "coop_rogue_items_game.h"
#include "coop_actor_events.h"
#include "coop_boss_down.h"
#include "coop_boss_tail.h"
#include "coop_boss_sisters_hold.h"
#include "coop_boss_group.h"
#include "coop_boss_native.h"
#include "coop_boss_pieces.h"  // Ganon's attack speed: TheFastGanons
#include "coop_boss_guard.h"
#include "coop_boss_fields.h"
#include "coop_boss_look.h"
#include "coop_boss_orders.h"
#include "coop_boss_shield.h"
#include "coop_boss_shooter_table.h"
#include "coop_shield_shots.h"
#include "coop_boss_shots.h"
#include "coop_boss_watch.h"  // design-boss-target-steer-0142 phase 0: TheAimContacts
#include "coop_every.h"
#include "coop_boss_scenes.h"
#include "coop_boss_ask.h"  // design-boss-event-flag-0142 P1: the copy's ask gate
#include "coop_boss_beaten.h"  // fix-boss-retry-cannot-exit-0152: RefuseNoEscape
#include "coop_rogue_boss.h"  // design-rogue-bosses B0: a Trial run's mini-boss starts no event
#include "coop_shooter_probe.h"
#include "coop_drop_probe.h"
#include "coop_child_probe.h"  // design-child-ids-0142 P2: the holder table (a copy maker's own fill)
#include "coop_drops.h"
#include "coop_stance.h"
#include "coop_discord_rpc.h"
#include "coop_hallway.h"
#include "coop_dbno_body.h"
#include "coop_carried_pose.h"
#include "coop_card_cover.h"
#include "coop_dbno_game.h"
#include "coop_ping.h"
#include "coop_ping_game.h"
#include "coop_pvp_native.h"
#include "coop_heroes_villains_game.h"
#include "coop_hv_side.h"
#include "coop_hv_side_game.h"
#include "coop_hv_mode.h"
#include "coop_hv_spirit_game.h"
#include "coop_race_clock_game.h"
#include "coop_event_result.h"
#include "coop_rogue_levels.h"
#include "coop_rogue_module.h"
#include "coop_rogue_pick_ui.h"
#include "coop_rogue_screens.h"   // fix-charsel-tab-crash-2-0144: CoopTalk_00 made on demand (its Lifetime)
#include "coop_horse_hit.h"
#include "coop_pvp_stun_game.h"
#include "coop_dungeon_card_game.h"
#include "coop_enemy_forms_game.h"
#include "coop_enemy_hp.h"
#include "coop_form_anchor.h"
#include "coop_life_gauge.h"
#include "coop_enemy_forms_unlock.h"
#include "coop_form_unlock_notice.h"
#include "coop_form_camera.h"
#include "coop_spectate_view.h"
#include "coop_hold_view.h"
#include "coop_form_swap_screen.h"
#include "coop_pad_claims.h"
#include "coop_form_copies_game.h"
#include "coop_enemy_shots.h"
#include "coop_mod_api.h"
#include "coop_menu_tabs_rule.h"
#include "coop_mods_runtime.h"
#include "coop_part_fallback.h"
#include "coop_pad_order.h"
#include "coop_rando.h"
#include "coop_hook.h"
#include "coop_native_tags.h"
#include "coop_mod_labels.h"
#include "coop_lobby_game.h"
#include "coop_lobby_tab.h"
#include "coop_voice.h"
#include "coop_forms_switch.h"
#include "coop_fresh.h"
#include "coop_hud.h"
#include "coop_hud_dim.h"
#include "coop_hud_hearts.h"
#include "coop_link_sound.h"
#include "coop_enemy_sound.h"  // build-sync-net-lanes-0144 P3: enemy sounds
#include "coop_map_page.h"
#include "coop_map_refresh.h"
#include "coop_teleport_game.h"
#include "coop_testinput.h"
#include "coop_maps.h"
#include "coop_live_events.h"
#include "coop_objects_sync.h"
#include "coop_off_frame.h"
#include "coop_hit_replay.h"
#include "coop_pvp_native_game.h"
#include "coop_input.h"
#include "coop_look.h"
#include "coop_look_menu.h"
#include "coop_look_share.h"
#include "coop_look_view.h"
#include "coop_lift_player_game.h"
#include "coop_lift_prompt.h"
#include "coop_objects.h"
#include "coop_brain_state.h"  // fix-528 phase 1: LogBossFight
#include "coop_copy_gate.h"
#include "coop_copy_awake.h"   // design-enemy-copy-awake-0145 phase 2 (patch 0101: the far-skip table)
#include "coop_local_game.h"
#include "coop_native_guard.h"
#include "coop_wolfos_pack.h"
#include "coop_friend_frees.h"
#include "coop_ganon_helpers.h"
#include "coop_native_player_game.h"
#include "coop_native_look.h"
#include "coop_local_layer.h"
#include "coop_local_probe.h"
#include "coop_player_input.h"
#include "coop_aim_stick.h"
#include "coop_dpad_game.h"
#include "coop_dpad_hud.h"
#include "coop_png.h"
#include "coop_window_brand.h"
#include "coop_local_pace.h"
#include "coop_local_start.h"   // (LocalSeat: a local co-op game takes no Steam way)
#include "coop_pose.h"
#include "coop_ride.h"
#include "hos_coop_horse_guard.h"   // design-epona-native-seat-0144 P2 (patch 0095)
#include "coop_spawn.h"
#include "coop_chat_history.h"
#include "coop_puppet.h"
#include "coop_native_input.h"  // design-native-copies-uses-0144 U3/U4: the shot and feel guards, the aim switch and watch
#include "coop_puppet_config.h"
#include "coop_pack_notice.h"
#include "coop_frame_clock.h"
#include "coop_frame_cost.h"
#include "coop_frame_top.h"
#include "coop_original.h"
#include "coop_profile_mods.h"
#include "coop_start_merge.h"
#include "coop/protocol/messages/session.hpp"
#include "coop/protocol/messages/player.hpp"
#include "coop_runtime.h"
#include "coop_pause_files.h"
#include "coop_pickups.h"
#include "coop_settings.h"
#include "coop_svc.h"
#include "coop_time.h"
#include "coop_mods_edits.h"
#include "coop_menu_handoff.h"
#include "coop_ui_ipc.h"
#include "coop_ui_restart.h"
#include "coop_pause.h"
#include "coop_pause_tab.h"
#include "coop_pause_world.h"
#include "coop_scene_flow.h"
#include "coop_scene_hold.h"  // design-ruto-meeting-under-way-0153: one game at a time
#include "coop_joint_log.h"
#include "coop_scene_heap_log.h"   // fix-crash-placement-stack-0152: the running scene's heap
#include "coop_copies_heap_log.h"   // fix-trial-powers-0152: the heap our actor copies are made in
#include "coop_step_memory_log.h"  // fix-crash-havok-oom-0152: the physics worlds' block memory
#include "coop_ui_heap.h"
#include "coop_event_run.h"
#include "coop_longshot_settings.h"
#include "coop_title.h"
#include "coop_title_menu.h"
#include "core/core.h"
#include "coop_host_menu.h"
#include "coop_mem_probe.h"
#include "coop_body_count.h"  // row 953: the physics load line and its warning
#include "coop_null_page.h"
#include "hos_coop_api.h"
#include "hos_coop_actors.h"
#include "hos_coop_nodes.h"
#include "hos_coop_gauge_intake.h"
#include "hos_coop_bosses.h"
#include "hos_coop_boss_orders.h"
#include "hos_coop_boss_shield.h"
#include "hos_coop_boss_tiles.h"
#include "hos_coop_boss_hands.h"  // design-boss-part-targets P6b (patch 0099): Bongo Bongo's hands
#include "hos_coop_target_set.h"  // larvae-targets-2 (patches-v4 0102): an enemy AI's choice of its target
#include "hos_coop_cct_move.h"    // design-boss-rally-0151 P-B (patch 0102 / patches-v4 0093): a boss copy's CCT state
#include "coop_target_hold.h"
#include "coop_cct_gate.h"
#include "hos_coop_boss_shooter.h"
#include "hos_coop_crawl.h"
#include "hos_coop_pose_play.h"
#include "hos_coop_attention_pick.h"
#include "hos_coop_crawl_turn.h"
#include "hos_coop_steer_move.h"
#include "hos_coop_pose_play2.h"
#include "hos_coop_equip_skip.h"
#include "hos_coop_item_step.h"
#include "hos_coop_item_read.h"   // (patch 0098, design-carry-slot P3b)
#include "coop_item_read.h"
#include "hos_coop_pose_slot.h"
#include "hos_coop_crawl_camera.h"
#include "hos_coop_event_pause.h"
#include "hos_coop_event_veto.h"
#include "hos_coop_kill_count.h"
#include "coop_kill_gate.h"
#include "hos_coop_navi_pos.h"
#include "hos_coop_navi_pick.h"
#include "coop_navi_pos.h"
#include "hos_coop_local_layers.h"
#include "hos_coop_navi_glow.h"
#include "coop_navi_glow.h"
#include "coop_fairy.h"
#include "coop_navi_state.h"
#include "hos_coop_native_guard.h"
#include "hos_coop_stance.h"
#include "hos_coop_lift_prompt.h"
#include "hos_coop_far_skip.h"   // design-enemy-copy-awake-0145 phase 2 (patch 0101 / patches-v4 0087)
#include "hos_coop_seat_links.h"
#include "hos_coop_copy_ctx.h"   // design-copy-context-0142 (patch 0089)
#include "coop_copy_ctx.h"
#include "coop_save_hold.h"   // second-join-save (A300)
#include "hos_coop_seat_bodies.h"
#include "hos_coop_pads.h"
#include "coop_host_sym.h"
#include "coop_crash_note.h"   // row 1313: the boss table in the next crash record (patch-v4 0068)
#include "hos_coop_save_load.h"
#include "hos_coop_sound.h"
#include "hos_coop_pane_body.h"
#include "hos_coop_pane_text.h"
#include "hos_coop_host.h"
#include "hos_coop_world.h"
#include "hos_coop_pose_world.h"
#include "hos_coop_view.h"
#include "hos_coop_turn.h"
#include "coop_export_guard.h"

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <dlfcn.h>

#include "coop_clipboard_posix.h"
#endif

namespace CoopHookshot {
namespace {
bool GameOverUp(void* ctx);   // (defined with TalkBlocked; used by NativeTags below)
}  // namespace
}  // namespace CoopHookshot

namespace {

const HosCoopApi* g_api = nullptr;
std::string g_build;
std::atomic<bool> g_on{false};  // (read on the game's threads by the world hooks)
std::array<std::atomic<std::uint64_t>, 64> g_wrap_entry_calls{};   // (rows 368/369 probe: phase 0 calls per wrap id)
// Original game (coop_original.h): the module off, Hookshot's F1 menu with the switch's tab alone.
std::atomic<bool> g_original_on{false};
std::mutex g_original_mutex;
CoopOriginal::Tab g_original;
std::atomic<std::uint32_t> g_world_version{0};  // Hookshot's HOS_COOP_WORLD_VERSION, 0 until it says hello
std::atomic<std::uint64_t> g_world_wraps{0};    // the wraps that Hookshot has, a bit for each id
std::atomic<bool> g_present_seen{false};  // our patch's present site has run
std::atomic<bool> g_flag_setters{false};  // our flag writes go through the game's setters (coop_flag_native.h)
bool g_hold = false;
Core::System g_system;

std::string Env(const char* name) {
    const char* v = std::getenv(name);
    return v != nullptr ? std::string(v) : std::string();
}

bool EnvOn(const char* name) {
    const auto v = Env(name);
    return !v.empty() && v != "0";
}

std::uint64_t SteadyMs() {
    return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
                                          std::chrono::steady_clock::now().time_since_epoch())
                                          .count());
}

// Guest reads for CoopHitReplay::ResolveAttacker (the Life step's hit attacker).
bool CoopRuntimeRead(std::uint64_t address, void* out, std::size_t size) {
    return CoopRuntime::Read(address, out, size);
}

class BridgeGuest final : public CoopPuppet::Guest {
public:
    bool Read(std::uint64_t address, void* out, std::size_t size) override {
        return CoopRuntime::Read(address, out, size);
    }
    bool Write(std::uint64_t address, const void* in, std::size_t size) override {
        return CoopRuntime::Write(address, in, size);
    }
};

// The game calls the hook's callers ask for this frame, made here.
// The actor a requestCreateActorAsync call names: x1 is {char*, capacity}.
std::string CreateName(const CoopPuppet::Call& c) {
    std::uint64_t text = 0;
    char name[0x41] = {};
    if (!CoopRuntime::Read(c.x[1], &text, sizeof text) || text == 0 ||
        !CoopRuntime::Read(text, name, sizeof name - 1)) {
        return {};
    }
    return std::string(name);
}

// Our patch 0002 (nx2/coop_puppet_guard.py) is in this longshot.exe: its log text is in the exe's read-only data.
// (Linux: always true, see the end.)
bool PuppetGuardInExe() {
#ifdef _WIN32
    static const char kMark[] = "coop: puppet guard: actor";
    const auto* base = reinterpret_cast<const unsigned char*>(GetModuleHandleW(nullptr));
    if (base == nullptr) {
        return false;
    }
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS*>(base + dos->e_lfanew);
    const IMAGE_SECTION_HEADER* sec = IMAGE_FIRST_SECTION(nt);
    for (unsigned i = 0; i < nt->FileHeader.NumberOfSections; ++i, ++sec) {
        if ((sec->Characteristics & IMAGE_SCN_MEM_EXECUTE) != 0 || (sec->Characteristics & IMAGE_SCN_MEM_READ) == 0) {
            continue;
        }
        const std::string_view data(reinterpret_cast<const char*>(base + sec->VirtualAddress),
                                    std::min<std::size_t>(sec->Misc.VirtualSize, sec->SizeOfRawData));
        if (data.find(std::string_view(kMark, sizeof(kMark) - 1)) != std::string_view::npos) {
            return true;
        }
    }
    return false;
#else
    return true;  // (Linux: Hookshot maps the whole guest window readable, so a puppet's null reads give 0 there
                  //  as on the emulator, with or without patch 0002; untested on Linux)
#endif
}

// Before the game makes our first puppet: its null reads give 0 (issue 150, coop_null_page.h). Once.
// Where that failed after all, the puppets' director learns it before the puppet exists (GearIsUnsafe,
// issue 232), and the create is refused unless HOS_COOP_NULL_READS=0 asked for the faults
// (coop_hookshot.h RefuseUnarmed: every held piece and the puppet itself read through null). True: make it.
// Row 480: an enemy form (CoopForm*) arms it too (coop_hookshot.h NeedsNullPage); a refused form is asked again
// by the forms code until its make time ends (coop_enemy_forms.h Session::kMakeMs), then the player is back to Link.
// SetNullReadsZero(false) on a form's failed Arm: the same state a puppet's would set (the page is per game).
bool ArmNullPage(const std::string& actor) {
    if (!CoopHookshot::NeedsNullPage(actor)) {
        return true;
    }
    const std::string env = Env("HOS_COOP_NULL_READS");
    const bool armed = CoopNullPage::Arm(env);
    if (!armed) {
        CoopPuppet::TheDirector().SetNullReadsZero(false);
    }
    if (!CoopHookshot::RefuseUnarmed(actor, armed, env)) {
        return true;
    }
    if (actor.rfind("CoopForm", 0) == 0) {
        static std::atomic<bool> said_form{false};
        if (!said_form.exchange(true)) {
            LOG_WARNING(Core, "coop: {} not made: null-pointer reads cannot give 0 in this longshot.exe (see the null "
                              "page line above); the form is not made, back to Link (row 480)",
                        actor);
        }
        return false;
    }
    static std::atomic<bool> said{false};
    if (!said.exchange(true)) {
        LOG_WARNING(Core, "coop: {} not made: null-pointer reads cannot give 0 in this longshot.exe (see the null "
                          "page line above); other players show as their fairy",
                    actor);
    }
    return false;
}

// Whether a perceived puppet is safe here (coop_null_page.h Armable); if not, quiet puppets everywhere.
bool PerceivedSafe() {
    return CoopNullPage::Armable(Env("HOS_COOP_NULL_READS"), CoopNullPage::Query());
}

// Row 469 (design-fix-469 step 7): a run-long refusal of every Link puppet (null reads not armable, no puppet guard),
// set by Refused() below on the first create it stops; a string literal, nullptr while none.
std::atomic<const char*> g_run_hold{nullptr};

// Row 469 step 7: each calc frame, before the Director runs: tell it which bodies Refused() would stop now, so it asks
// for none of them (no refusal counted as the game's, no colour/carry fallback, no 'game does not know' line) and shows
// those players by name tag and fairy at once (CoopPuppet::NoCopyMask).
void HoldBodies() {
    if (const CoopRando::Rando* r = CoopModsRuntime::Rando(); r != nullptr && r->HoldPack()) {
        CoopPuppet::SetCreatesHeld(true,
                                   r->RowsMissing() ? "the game's actor table comes from a mod without the puppet "
                                                      "pack's rows"
                                                    : "the randomizer seed's size table is being checked or was made "
                                                      "again: restart the game",
                                   "Coop");
    } else if (const char* run = g_run_hold.load(std::memory_order_relaxed); run != nullptr) {
        CoopPuppet::SetCreatesHeld(true, run, "CoopPuppet_");
    } else {
        CoopPuppet::SetCreatesHeld(false);
    }
}

// coop_hookshot.h AllowLinkPuppets / RefuseCreate: without patch 0002 a Link-model puppet crashes Hookshot's game.
bool Refused(const CoopPuppet::Call& c) {
    static const bool allow = [] {
        const bool guard = PuppetGuardInExe();
        const bool on = CoopHookshot::AllowLinkPuppets(Env("LICHII_COOP_HOOKSHOT_LINK_PUPPETS"), guard);
        LOG_INFO(Core, "coop: Hookshot: other players as Link {} (puppet guard {} this longshot.exe{})",
                 on ? "on" : "off", guard ? "in" : "NOT in",
                 guard ? "" : ": build it again with Build-Hookshot-Coop for patch 0002");
        return on;
    }();
    if (c.function != CoopRuntime::MainBase() + CoopPuppet::addr::kCreate) {
        return false;
    }
    const std::string actor = CreateName(c);
    // A randomizer seed whose size table may lack the puppet pack's entries (coop_rando.h HoldPack): a pack actor
    // made now crashes the game, so none until the restart (the chat says RESTART); the others show as fairies.
    if (actor.rfind("Coop", 0) == 0) {
        if (const CoopRando::Rando* r = CoopModsRuntime::Rando(); r != nullptr && r->HoldPack()) {
            static bool held_said = false;
            static bool rows_said = false;
            if (r->RowsMissing()) {
                // (player report 144/145: the game would refuse it for ever, the body never shown)
                if (!rows_said) {
                    rows_said = true;
                    LOG_WARNING(Core, "coop: {} not made: the game's actor table comes from a mod without the "
                                      "puppet pack's rows, so the game would refuse it (see the randomizer line at the "
                                      "start, coop-rows.txt); other players show as their fairy",
                                actor);
                }
            } else if (!held_said) {
                held_said = true;
                LOG_WARNING(Core, "coop: {} not made: the randomizer seed's size table is being checked or was made "
                                  "again (restart the game); other players show as their fairy until then",
                            actor);
            }
            return true;
        }
    }
    if (!CoopHookshot::RefuseCreate(actor, allow)) {
        if (ArmNullPage(actor)) return false;
        // (a refused form sets it too: the same cause refuses every Link puppet, so holding them now is the same answer
        //  their own first create would get; forms are not held by it, CoopPuppet_ only)
        g_run_hold.store("null-pointer reads cannot give 0 in this longshot.exe", std::memory_order_relaxed);
        HoldBodies();  // (row 469: held before the Director reads this answer)
        return true;
    }
    g_run_hold.store("this longshot.exe has no puppet guard", std::memory_order_relaxed);
    HoldBodies();
    static bool said = false;
    if (!said) {
        said = true;
        LOG_WARNING(Core,
                    "coop: Hookshot: {} not made (this longshot.exe has no puppet guard, or "
                    "LICHII_COOP_HOOKSHOT_LINK_PUPPETS=0); other players show as their fairy",
                    actor);
    }
    return true;
}

// True while this thread runs one of the module's own game calls: a create
// or a delete the game asks for inside it is ours (a copy, a remove), not
// the game's own doing, unless the call runs a copy's own game code
// (t_copy_game; CoopActorEvents::Ours).
thread_local bool t_own_call = false;
thread_local bool t_copy_game = false;

// design-carry-free-actions P1: our Link held in another player's hands and free to act (CoopLiftPlayerGame::HeldFree),
// never under a game menu over a running world (that menu works the pad, as before). Any thread.
bool HeldFreeHere() {
    return CoopLiftPlayerGame::HeldFree() && !CoopPauseWorld::OurInputOff();
}
// The aim fallback (LICHII_COOP_CARRY_FREE_AIMSTICK=1, off): held free and our Link's main verb aims (121 / 5).
bool HeldAimPass(bool held_free) {
    if (!held_free || !CoopLiftPlayerGame::CarryFreeAimStick()) return false;
    const std::uint64_t bsa = CoopDbno::Body::TheCrawl().OurBsa();  // (this Link's: none kept from an old one)
    std::int32_t main_now = 0;
    return bsa != 0 &&
           CoopRuntime::Read(CoopBossNative::addr::ActionVerbAt(bsa, CoopLiftPlayer::kMainSlot), &main_now,
                             sizeof main_now) &&
           CoopLiftPlayer::AimStickPass(true, true, main_now);
}
// design-n64-aim-stick-0152 ("Aim with the left stick"): at pad site 21, for a local seat's Link with its seat's mode on
// and its main verb an aim verb, the move stick (s0/s1) is given to the aim stick (s12/s11) and reads 0
// (CoopAimStick::Swap). Mode off: relaxed loads, nothing else. A remote player's copy is never a seat.
static_assert(CoopAimStick::kRangedAttack == CoopLiftPlayer::verb::kRangedAttack &&
              CoopAimStick::kHookshotShoot == CoopLiftPlayer::verb::kHookshotShoot);
// One seat's read (0 the first Link, 1-3 local co-op's extra players); `actor` its Link.
void AimStickSeat(int seat, std::uint64_t actor, std::atomic<bool>& active, CoopPlayerInput::Vregs v) {
    namespace b = CoopBossNative::addr;
    const CoopAimStick::Mode mode = CoopAimStick::Seats::Of(seat);
    std::uint64_t table = 0, bsa = 0;
    std::int32_t verb = -1;
    const bool read = CoopRuntime::Read(actor + b::kActorComponents, &table, 8) && table != 0 &&
                      CoopRuntime::Read(table + b::kComponentBsa, &bsa, 8) && bsa != 0 &&
                      CoopRuntime::Read(b::ActionVerbAt(bsa, CoopLiftPlayer::kMainSlot), &verb, sizeof verb);
    const bool swap = read && CoopAimStick::Applies(mode, verb);   // (a failed read: no swap)
    // The log (N2 of the design: which verb a first-person look runs): each main verb the first time it is seen with
    // the mode on, and every change between aiming and moving.
    static std::atomic<std::uint64_t> seen[CoopAimStick::kSeats][4]{};
    if (read && verb >= 0 && verb < 256) {
        const std::uint64_t bit = 1ull << (verb % 64);
        if ((seen[seat][verb / 64].fetch_or(bit, std::memory_order_relaxed) & bit) == 0) {
            LOG_INFO(Core, "coop: aim stick: seat {} main verb {} seen ({})", seat + 1, verb,
                     CoopAimStick::IsAimVerb(verb) ? "an aim verb" : "not an aim verb");
        }
    }
    if (active.exchange(swap, std::memory_order_relaxed) != swap) {
        LOG_INFO(Core, "coop: aim stick: seat {} main verb {}: left stick {}", seat + 1, verb, swap ? "aims" : "moves");
    }
    if (!swap) return;
    std::array<float, 4> sticks{CoopPlayerInput::SReg(v, 0), CoopPlayerInput::SReg(v, 1), CoopPlayerInput::SReg(v, 12),
                                CoopPlayerInput::SReg(v, 11)};
    CoopAimStick::Swap(sticks, mode);
    CoopPlayerInput::SetSReg(v, 0, sticks[0]);
    CoopPlayerInput::SetSReg(v, 1, sticks[1]);
    CoopPlayerInput::SetSReg(v, 12, sticks[2]);
    CoopPlayerInput::SetSReg(v, 11, sticks[3]);
}
// The first Link, before PadSiteOff's zeroing (menus, the R item choice still win) and before PadSite keeps the Frame
// (the other games' copy of this Link gets the swapped sticks: it stands).
void AimStickSite(std::uint64_t component, CoopPlayerInput::Vregs v) {
    auto& active = CoopAimStick::OurSwapActive();
    if (CoopAimStick::Seats::Of(0) == CoopAimStick::Mode::kOff) {
        if (active.load(std::memory_order_relaxed)) active.store(false, std::memory_order_relaxed);
        return;
    }
    // The game's own player (FindPlayer), not CoopObjects::OurLinkActor: that one is the session's object walk, unset solo.
    std::uint64_t actor = 0;
    BridgeGuest guest;
    if (!CoopRuntime::Read(component + CoopPlayerInput::addr::kComponentActor, &actor, 8) || actor == 0 ||
        actor != CoopPose::FindPlayer(guest, CoopRuntime::MainBase())) {
        return;  // not seat 1
    }
    AimStickSeat(0, actor, active, v);
}
// Local co-op's extra players in this game (seats 2 to 4), after PadSite wrote that seat's own controller.
void AimStickExtraSite(std::uint64_t component, CoopPlayerInput::Vregs v) {
    if (!CoopAimStick::Seats::AnyExtra()) return;
    const CoopLocalGame::Game* game = CoopLocalGame::Installed();
    std::uint64_t actor = 0;
    if (game == nullptr || !CoopRuntime::Read(component + CoopPlayerInput::addr::kComponentActor, &actor, 8)) return;
    const int seat = game->Players().Of(actor);
    if (seat == 0 || CoopAimStick::Seats::Of(seat) == CoopAimStick::Mode::kOff) return;
    static std::atomic<bool> active[CoopAimStick::kSeats]{};
    AimStickSeat(seat, actor, active[seat], v);
}
// The game's AS play request at `request` (coop_boss_pieces.h): one of Ganon's attacks in a multiplayer fight plays at the
// fight's speed. A copy's play of its owner's animation already has the owner's rate and is left alone (GanonRate).
void GanonAttackSpeed(std::uint64_t request) {
    std::uint64_t actor = 0;
    std::uint64_t text = 0;
    if (!CoopRuntime::Read(request, &actor, sizeof actor)) return;
    const std::uint16_t speed = CoopBossPieces::TheFastGanons().Of(actor);
    char name[48] = {};  // (his longest attack name has 36 letters)
    float rate = 0.0f;
    if (speed == 0 || !CoopRuntime::Read(request + 8, &text, sizeof text) || text == 0 ||
        !CoopRuntime::Read(text, name, sizeof name - 1) || !CoopRuntime::Read(request + 0x14, &rate, sizeof rate)) {
        return;
    }
    if (const auto faster = CoopBossPieces::GanonRate(name, rate, speed)) {
        CoopRuntime::Write(request + 0x14, &*faster, sizeof *faster);
    }
}
struct OwnCall {
    explicit OwnCall(bool copy_game) {
        t_own_call = true;
        t_copy_game = copy_game;
    }
    ~OwnCall() {
        t_own_call = false;
        t_copy_game = false;
    }
    OwnCall(const OwnCall&) = delete;
    OwnCall& operator=(const OwnCall&) = delete;
};

// The flag writes that wait for the game's own setters (coop_flag_native.h), made here on the calc thread. A setter
// that cannot be called (no function there: another build of the lift) ends this: the writes go into the game's
// queues again, the ones that wait first.
void RunFlagSetters(void* ctx) {
    if (!g_flag_setters.load(std::memory_order_relaxed)) {
        return;
    }
    CoopHook::EmulatorMemory memory(g_system.ApplicationMemory(), CoopRuntime::MainBase());
    const bool ok = CoopFlagNative::RunSetters(
        memory, [ctx](std::uint64_t function, std::uint64_t x0, std::uint64_t x1, std::uint64_t x2,
                      std::optional<std::uint32_t> s0) {
            HosCoopCall k{};
            k.function = function;
            k.x[0] = x0;
            k.x[1] = x1;
            k.x[2] = x2;
            if (s0) std::memcpy(&k.s0, &*s0, sizeof k.s0);  // a Float setter's value
            std::uint64_t result = 0;
            return g_api->call(ctx, &k, &result) != 0;
        },
        [ctx](const void* data, std::size_t n) -> std::uint64_t {
            // (patch 0004's scratch: an older Hookshot has none, and String64 writes then go into the queues)
            const bool has = g_api->size >= offsetof(HosCoopApi, scratch) + sizeof(g_api->scratch) &&
                             g_api->scratch != nullptr;
            return has ? g_api->scratch(ctx, data, n) : 0;
        });
    if (ok) {
        return;
    }
    g_flag_setters.store(false);
    coop::host::GameFlags::use_calls(nullptr);
    std::size_t moved = 0, lost = 0;
    CoopFlagNative::Calls().run(coop::host::GameFlagCalls::kMost, [&](const coop::host::GameFlagWrite& w) {
        using coop::host::GameFlags;
        using coop::host::GameFlagType;
        const auto hash = static_cast<std::uint32_t>(w.id);
        bool done = false;
        switch (w.type) {
        case GameFlagType::boolean:
            done = GameFlags::set_bool(memory, hash, w.value != 0);
            break;
        case GameFlagType::int32:
            done = GameFlags::set_int(memory, hash, static_cast<std::int32_t>(w.value));
            break;
        case GameFlagType::float32:
            done = GameFlags::set_float(memory, hash, std::bit_cast<float>(w.value));
            break;
        case GameFlagType::enum32:
            done = GameFlags::set_enum(memory, hash, w.value);
            break;
        case GameFlagType::uint32:
            done = GameFlags::set_uint(memory, hash, w.value);
            break;
        case GameFlagType::key64:
            done = GameFlags::set_key64(memory, w.id, w.value != 0);
            break;
        case GameFlagType::string64:
            if (const auto text = CoopFlagNative::Calls().text(w)) done = GameFlags::set_string64(memory, hash, *text);
            break;
        }
        ++(done ? moved : lost);
        return true;
    });
    LOG_WARNING(Core, "coop: flags: a game setter could not be called: writes go into the game's queues from now on "
                      "({} waiting writes moved there, {} lost)", moved, lost);
}

// Every 10 s while anything moved: what the applier's wrap and the setter calls did.
void LogFlagNative() {
    static std::int64_t said_ms = 0;
    static std::uint64_t said_applies = 0, said_setters = 0;
    const std::int64_t now = SteadyMs();
    if (now - said_ms < 10'000) {
        return;
    }
    const CoopFlagNative::Counters& c = CoopFlagNative::Counts();
    const std::uint64_t applies = c.applies.load(), setters = c.setters.load();
    if (applies == said_applies && setters == said_setters) {
        return;
    }
    said_ms = now;
    said_applies = applies;
    said_setters = setters;
    LOG_INFO(Core, "coop: flags native: the game's applier ran {} times, {} writes read from its queues ({} dropped), "
                   "{} setter calls made for co-op ({} waiting, {} frames waited for room)",
             applies, c.writes.load(), CoopFlagNative::Events().dropped(), setters, CoopFlagNative::Calls().size(),
             c.no_room.load());
}

// Native boss sync (coop_boss_native.h): on when this hookshot.exe has
// both wraps (the hook table's rows 4 and 5) and LICHII_COOP_BOSS_NATIVE is not
// 0; the action verbs also need LICHII_COOP_BOSS_ACTIONS not 0.
bool WrapIn(std::uint32_t id) {  // (as CoopHookshot::HasWrap)
    return id < 64 && (g_world_wraps.load() >> id & 1) != 0;
}

// design-native-copies-uses-0144 U3 (N-U4, log only): our PlayerCamera's switcher (patch 0064's wrap, x0 its node)
// hands the watch its owner's state word, the one the switcher picks the camera type from: [[[[[x0+8]+8]+0x1f0]
// +0x270]+0x360]+0x7d0 (u64; CoopDbno's kActorComponents / kComponentState / kStateFlags), only for the actor named
// PlayerCamera (actor+0x260 -> its name). Runs only while a copy can aim (AimWatch::Watching).
void AimWatchCamera(std::uint64_t node) {
    std::uint64_t a = 0, owner = 0, name_at = 0, parts = 0, state = 0, word = 0;
    char name[16] = {};
    constexpr std::string_view kCamera = "PlayerCamera";
    if (node == 0 || !CoopRuntime::Read(node + 8, &a, sizeof a) || a == 0 || !CoopRuntime::Read(a + 8, &a, sizeof a) ||
        a == 0 || !CoopRuntime::Read(a + 0x1f0, &owner, sizeof owner) || owner == 0 ||
        !CoopRuntime::Read(owner + 0x260, &name_at, sizeof name_at) || name_at == 0 ||
        !CoopRuntime::Read(name_at, name, kCamera.size() + 1) ||
        std::string_view(name, kCamera.size()) != kCamera || name[kCamera.size()] != '\0' ||
        !CoopRuntime::Read(owner + 0x270, &parts, sizeof parts) || parts == 0 ||
        !CoopRuntime::Read(parts + 0x360, &state, sizeof state) || state == 0 ||
        !CoopRuntime::Read(state + 0x7d0, &word, sizeof word)) {
        return;
    }
    CoopNativeInput::TheAimWatch().Word(word, CoopNativeInput::AimingCopies().load(std::memory_order_relaxed) != 0);
}
// design-copy-context-0142 phase 1 (patch 0089, coop_copy_ctx.h): the copy context, on unless LICHII_COOP_COPY_CTX=0
// (log only: it changes nothing in the game). Said once a hello: whether this hookshot.exe has the wraps.
void SetCopyCtx() {
    const bool on = CoopCopyCtx::Switch(Env("LICHII_COOP_COPY_CTX").c_str());
    CoopCopyCtx::TheTable().SetOn(on);
    // Phase 2 (refuse): default on since design-native-copies-default-0144 P2 (the shown copy is the default body, on
    // both runtimes: v3 0089/0096/0098, patches-v4 0077-0079); LICHII_COOP_COPY_CTX_REFUSE=0 turns it off.
    const bool refuse = CoopCopyCtx::Switch(Env("LICHII_COOP_COPY_CTX_REFUSE").c_str());
    CoopCopyCtx::TheTable().SetRefuse(refuse);
    // design-native-copies-uses-0144 U4: the hammer pound, spin and jump attack play live on a copy only while its
    // rumble, camera shake and HUD notice are refused here (all three wraps in, every row refusing).
    const bool feel_wraps = WrapIn(HOS_COOP_WRAP_FEEL_RUMBLE) && WrapIn(HOS_COOP_WRAP_FEEL_SHAKE) &&
                            WrapIn(HOS_COOP_WRAP_FEEL_NOTICE) && WrapIn(HOS_COOP_WRAP_COPY_UPDATE);
    bool rows_refuse = true;
    for (const auto& row : CoopCopyFeel::kRows) rows_refuse = rows_refuse && row.refuse;
    CoopNativeInput::FeelGuardOn().store(on && refuse && feel_wraps && rows_refuse, std::memory_order_relaxed);
    LOG_INFO(Core, "coop: live use: copy feel guard {} (hammer, spin and jump attack live only with it)",
             on && refuse && feel_wraps && rows_refuse ? "on" : "off");
    // design-native-copies-uses-0144 U3 (patches-v4 0082): the bow, slingshot and hookshot play live on a copy only
    // while its shoot node is refused here (wrap 62 and the actor update in, refuse on, the shot row refusing) AND their
    // aim is allowed (N-U4 not proven: LICHII_COOP_LIVE_AIM=1 to take the count). Else their donor, one line.
    {
        const auto shot_row = CoopCopyFeel::RowOf(HOS_COOP_WRAP_COPY_SHOOT);
        const bool shot_wraps = WrapIn(HOS_COOP_WRAP_COPY_SHOOT) && WrapIn(HOS_COOP_WRAP_COPY_UPDATE);
        const bool guard = on && refuse && shot_wraps && shot_row && CoopCopyFeel::kRows[*shot_row].refuse;
        CoopNativeInput::ShotGuardOn().store(guard, std::memory_order_relaxed);
        LOG_INFO(Core, "coop: live use: copy shot guard {}; aim {} (LICHII_COOP_LIVE_AIM; N-U4 not proven): bow, "
                 "slingshot and hookshot {}; aim camera watch {}",
                 guard ? "on (a copy's shoot node is refused, patches-v4 0082)"
                       : (shot_wraps ? "off (copy ctx or its refusal off)"
                                     : "off (the shoot node is not wrapped in this hookshot.exe: patches-v4 0082)"),
                 CoopNativeInput::LiveAimOn() ? "on" : "off",
                 guard && CoopNativeInput::LiveAimOn() ? "play live on a copy" : "stay on their donor",
                 CoopNativeInput::AimWatch::Watching() && WrapIn(HOS_COOP_WRAP_CRAWL_CAMERA)
                     ? "on (\"aim camera watch\" lines)"
                     : "off");
    }
    LOG_INFO(Core, "coop: copy ctx: refuse {} (LICHII_COOP_COPY_CTX_REFUSE=0 turns it off): a copy's save writes, a seat's "
             "PlayerStatus members", refuse ? "on" : "off");
    // The owner's guess rule (12-08): the write list (N5) is not read yet, so the refusal is the probable version.
    LOG_INFO(Core, "coop: copy ctx guess: a copy needs none of its save writes (allow list empty, N5); confirmed by "
             "\"copy ctx: copy ... wrote ... (refused)\" lines with the other Link still moving right, overturned by a "
             "copy misbehaving after such a line (that key goes on kCopyAllow)");
    LOG_INFO(Core, "coop: copy ctx guess: another player's copy asks our pad, camera and HUD for nothing we should feel "
             "(rumble, camera shake, HUD notice refused in a copy's update; no play counted them yet): confirmed by "
             "\"feel: copy ... (refused: ...)\" lines while your own landing still rumbles; overturned by a feel of your "
             "own lost (that row's refuse goes off in coop_copy_feel.h); needs patch 0096 (v4: 0078) in hookshot.exe");
    LOG_INFO(Core, "coop: copy ctx: {} (LICHII_COOP_COPY_CTX); the actor update {}, the save setters {}", on ? "on" : "off",
             WrapIn(HOS_COOP_WRAP_COPY_UPDATE) ? "wrapped" : "not wrapped in this hookshot.exe (patch 0089, v4 0077)",
             WrapIn(HOS_COOP_WRAP_SAVE_SET_W3) ? "wrapped" : "not wrapped");
    // design-copy-feel-guards-0142 phase 1 (patch 0092): no "feel" line after a play with this one = nothing counted.
    LOG_INFO(Core, "coop: copy ctx: feel requests (rumble, camera shake, HUD notice) {}",
             WrapIn(HOS_COOP_WRAP_FEEL_RUMBLE) && WrapIn(HOS_COOP_WRAP_FEEL_SHAKE) && WrapIn(HOS_COOP_WRAP_FEEL_NOTICE)
                 ? (refuse ? "wrapped: refused inside another player's copy's update (counted)"
                           : "wrapped: counted inside another player's update (count only)")
                 : "not all wrapped in this hookshot.exe (patch 0092, v4 0078)");
    if (CoopRide::HorseSeatOn()) {
        // design-epona-native-seat-0144 P2 (patch 0095): without the wraps the read guard (coop_horse_call.h) stays.
        LOG_INFO(Core, "coop: ride: horse guard (LICHII_COOP_HORSE_SEAT): {}",
                 WrapIn(HOS_COOP_WRAP_HORSE_LAST_RIDDEN) && WrapIn(HOS_COOP_WRAP_HORSE_COPY_OWNED) &&
                         WrapIn(HOS_COOP_WRAP_HORSE_REGISTER)
                     ? "wrapped: another player's horse copy is never last ridden or owned"
                     : "not all wrapped in this hookshot.exe (patch 0095, v4 0069): the read guard deletes a linked copy");
    }
}
void SetBossNative() {
    const bool brain = WrapIn(HOS_COOP_WRAP_BRAIN_VERB) && Env("LICHII_COOP_BOSS_NATIVE") != "0";
    const bool actions = brain && WrapIn(HOS_COOP_WRAP_ACTION_VERB) && Env("LICHII_COOP_BOSS_ACTIONS") != "0";
    CoopBossNative::Table& t = CoopBossNative::TheTable();
    const bool turns = CoopBossNative::TurnsSwitch(Env("LICHII_COOP_BOSS_TURNS"));
    if (t.TurnsOn() != turns) {
        t.SetTurns(turns);
        LOG_INFO(Core, "coop: bosses: turns {} (LICHII_COOP_BOSS_TURNS)", turns ? "on" : "off");
    }
    // design-boss-owner-model-0144 P1c: the take-over stuck watch and the old owner's last place (fallback key).
    const bool watch = CoopBossNative::TakeoverWatchSwitch(Env("LICHII_COOP_BOSS_TAKEOVER_WATCH"));
    if (t.TakeoverWatchOn() != watch) {
        t.SetTakeoverWatch(watch);
        LOG_INFO(Core, "coop: bosses: take-over watch {} (LICHII_COOP_BOSS_TAKEOVER_WATCH)", watch ? "on" : "off");
    }
    // design-boss-owner-model-0144 P2: boss copies held unhittable with their owner's (fallback key boss_copy_board).
    const bool board = CoopBossGuard::CopyBoardSwitch(Env("LICHII_COOP_BOSS_COPY_BOARD"));
    if (CoopBossGuard::TheTable().On() != board) {
        CoopBossGuard::TheTable().SetOn(board);
        LOG_INFO(Core, "coop: bosses: copy guard {} (LICHII_COOP_BOSS_COPY_BOARD)", board ? "on" : "off");
    }
    // fix-twinrova-beam: boss copies' bones turned where their owner's are (fallback key boss_look).
    const bool look = CoopBossGuard::CopyBoardSwitch(Env("LICHII_COOP_BOSS_LOOK"));
    if (CoopBossLook::TheTable().On() != look) {
        CoopBossLook::TheTable().SetOn(look);
        LOG_INFO(Core, "coop: bosses: look {} (LICHII_COOP_BOSS_LOOK)", look ? "on" : "off");
    }
    // enemy-sync phase 2: copies are held from their owner's first state (Table::held_from_first_, always on since
    // phase 7 removed the LICHII_COOP_COPY_BODY kill switch).
    // design-150-darklink-mirror-0141: each game's Dark Link mirrors its own Link (kill switch).
    const bool mirror = CoopBossNative::MirrorSwitch(Env("LICHII_COOP_DARKLINK_MIRROR"));
    if (t.MirrorOn() != mirror) {
        t.SetMirror(mirror);
        LOG_INFO(Core, "coop: bosses: dark link mirror {} (LICHII_COOP_DARKLINK_MIRROR)", mirror ? "on" : "off");
    }
    // design-150-darklink-mirror-0141 phase 2: an unfit Link's own Dark Link held idle (switch; the log stays).
    t.SetUnfitGate(CoopBossMirror::UnfitGateSwitch(Env("LICHII_COOP_DARKLINK_UNFIT_GATE")));
    if (t.BrainOn() == brain && t.ActionsOn() == actions) {
        return;
    }
    t.SetOn(brain, actions);
    LOG_INFO(Core, "coop: bosses: native sync {} (brain verbs {}, action verbs {}){}", brain ? "on" : "off",
             WrapIn(HOS_COOP_WRAP_BRAIN_VERB) ? "wrapped" : "not wrapped in this hookshot.exe",
             WrapIn(HOS_COOP_WRAP_ACTION_VERB) ? (actions ? "wrapped" : "wrapped, off") : "not wrapped",
             brain ? "" : ": bosses as before (owner's animations, gohma-sync)");
}

// Row 222 (coop_boss_orders.h): one battle manager for every game, when this hookshot.exe wraps the sisters' message
// handler (patch 0036, row 25) and LICHII_COOP_BOSS_ORDERS is not 0. Asked with SetBossNative.
void SetBossOrders() {
    // design-boss-part-targets P6b: the hands are a player each only when this hookshot.exe carries both hand wraps
    // (v3 patch 0099, patches-v4 0076); else the body's owner keeps them (no game waits on a copy hand's answers).
    const bool hand_wraps = WrapIn(HOS_COOP_WRAP_BOSS_HAND) && WrapIn(HOS_COOP_WRAP_BOSS_BODY);
    if (CoopObjects::BongoHandWraps() != hand_wraps) {
        CoopObjects::SetBongoHandWraps(hand_wraps);
        LOG_INFO(Core, "coop: bosses: Bongo Bongo's hands {}",
                 hand_wraps ? "wrapped (patch 0099 / patches-v4 0076): a player each, the body's owner orders, each "
                              "hand's owner answers"
                            : "not wrapped in this hookshot.exe: the body's owner keeps both hands");
    }
    // design-boss-rally-0151 P-B (coop_cct_gate.h): a boss copy's own CCT move-state asks refused, when this
    // hookshot.exe wraps the game's change (patch 0102 / patches-v4 0093) and LICHII_COOP_CCT_GATE is not 0.
    const bool cct = WrapIn(HOS_COOP_WRAP_CCT_MOVE) && Env("LICHII_COOP_CCT_GATE") != "0";
    static std::atomic<int> cct_said{-1};
    if (cct_said.exchange(cct ? 1 : 0) != (cct ? 1 : 0)) {
        CoopCctGate::TheTable().SetOn(cct);
        LOG_INFO(Core, "coop: bosses: a boss copy's CCT move state {}",
                 cct ? "has one writer, its owner (wrap 63, patch 0102 / patches-v4 0093): its own asks refused"
                     : WrapIn(HOS_COOP_WRAP_CCT_MOVE) ? "wrapped, off by LICHII_COOP_CCT_GATE: its own asks run"
                                                      : "not wrapped in this hookshot.exe: its own asks run (put back each frame)");
    }
    // larvae-targets-2 (coop_target_hold.h): a boss's small enemies keep the player the share gives them.
    const bool target = WrapIn(HOS_COOP_WRAP_TARGET_SET) && Env("LICHII_COOP_TARGET_HOLD") != "0";
    static std::atomic<int> target_said{-1};
    if (target_said.exchange(target ? 1 : 0) != (target ? 1 : 0)) {
        CoopTargetHold::TheTable().SetOn(target);
        LOG_INFO(Core, "coop: boss helper: the game's own choice of a target {}",
                 target ? "is wrapped (wrap 21, patches-v4 0102): a small enemy keeps the player its share gives it"
                 : WrapIn(HOS_COOP_WRAP_TARGET_SET)
                     ? "is wrapped, off by LICHII_COOP_TARGET_HOLD: it takes them off their share"
                     : "is not wrapped in this hookshot.exe: it takes them off their share");
    }
    const bool on = WrapIn(HOS_COOP_WRAP_BOSS_ORDER) && Env("LICHII_COOP_BOSS_ORDERS") != "0";
    CoopBossOrders::Table& t = CoopBossOrders::TheTable();
    if (t.On() == on) {
        return;
    }
    t.SetOn(on);
    LOG_INFO(Core, "coop: bosses: battle manager orders {} ({}; Ganondorf's floor tiles {})",
             on ? "shared" : "each game's own",
             WrapIn(HOS_COOP_WRAP_BOSS_ORDER) ? (on ? "wrapped" : "wrapped, off by LICHII_COOP_BOSS_ORDERS")
                                              : "not wrapped in this hookshot.exe",
             WrapIn(HOS_COOP_WRAP_BOSS_TILE) ? "wrapped (patch 0081)" : "not wrapped: each game's own");
    LOG_INFO(Core, "coop: bosses: Twinrova's Mirror Shield query {}",
             WrapIn(HOS_COOP_WRAP_BOSS_SHIELD) ? "wrapped (patch 0083 / patches-v4 0037): a copy answers its player's shield"
                                               : "not wrapped in this hookshot.exe: each game's own shields");
}

// Rows 222, 286 (coop_boss_shooter_table.h): the owner's game decides a boss's shots, when this hookshot.exe wraps
// the Shooter's three verbs (patch 0045) and LICHII_COOP_BOSS_SHOOTER is not 0. Asked with SetBossNative.
void SetBossShooter() {
    const bool wrapped = WrapIn(HOS_COOP_WRAP_SHOOTER_PREPARE) && WrapIn(HOS_COOP_WRAP_SHOOTER_SHOOT) &&
                         WrapIn(HOS_COOP_WRAP_SHOOTER_SLEEP);
    const bool on = wrapped && Env("LICHII_COOP_BOSS_SHOOTER") != "0";
    CoopBossShooter::Table& t = CoopBossShooter::TheTable();
    if (t.On() == on) {
        return;
    }
    t.SetOn(on);
    CoopShieldShots::TheShields().SetOn(on);  // twinrova-beam-both: the players' Mirror Shields, by the same wraps
    // design-ganon-copy-shots-0144: LICHII_COOP_BOSS_SHOT_BODY=0: a copy needs its own AI's params blocks, as before.
    const bool bodies = Env("LICHII_COOP_BOSS_SHOT_BODY") != "0";
    t.SetBodies(bodies);
    CoopShieldShots::TheShields().SetBodies(bodies);
    // feat/twinrova-phase2-shots: LICHII_COOP_TWINROVA_EACH_SHOT=0: the fused Twinrova shoots at one player, as before.
    const bool each_shot = Env("LICHII_COOP_TWINROVA_EACH_SHOT") != "0";
    // LICHII_COOP_TWINROVA_MAX_TURN=degrees: a shot that would turn farther (a Link behind her) stays the owner's.
    float max_turn = 180.0f;
    if (const std::string text = Env("LICHII_COOP_TWINROVA_MAX_TURN"); !text.empty()) {
        max_turn = std::clamp(std::strtof(text.c_str(), nullptr), 0.0f, 180.0f);
        LOG_INFO(Core, "coop: bosses: boss shots: Twinrova's are turned at most {} degrees", max_turn);
    }
    t.SetAims(each_shot, max_turn);
    if (on && !each_shot) {
        LOG_INFO(Core, "coop: bosses: boss shots: Twinrova shoots at one player (LICHII_COOP_TWINROVA_EACH_SHOT=0)");
    }
    if (on && !bodies) {
        LOG_INFO(Core, "coop: bosses: boss shots: no bodies sent or used (LICHII_COOP_BOSS_SHOT_BODY=0)");
    }
    LOG_INFO(Core, "coop: bosses: boss shots {} ({})", on ? "the owner's" : "each game's own",
             wrapped ? (on ? "wrapped" : "wrapped, off by LICHII_COOP_BOSS_SHOOTER")
                     : "not wrapped in this hookshot.exe");
}

// Row 286's probe (coop_shooter_probe.h): log only, with LICHII_COOP_SHOOTER_PROBE=1 in a hookshot.exe with patch
// 0045's wraps. Asked with SetBossNative.
void SetShooterProbe() {
    if (Env("LICHII_COOP_SHOOTER_PROBE") != "1") {
        return;
    }
    const bool prepare = WrapIn(HOS_COOP_WRAP_SHOOTER_PREPARE);
    const bool shoot = WrapIn(HOS_COOP_WRAP_SHOOTER_SHOOT);
    const bool sleep = WrapIn(HOS_COOP_WRAP_SHOOTER_SLEEP);
    CoopShooterProbe::Probe& probe = CoopShooterProbe::TheProbe();
    const bool on = prepare || shoot || sleep;
    static bool said = false;
    if (probe.On() == on && std::exchange(said, true)) {
        return;
    }
    said = true;
    probe.SetOn(on);
    LOG_INFO(Core, "coop: shooterprobe: {} (prepare {}, shoot {}, sleep {})", on ? "on" : "off",
             prepare ? "wrapped" : "not wrapped", shoot ? "wrapped" : "not wrapped", sleep ? "wrapped" : "not wrapped");
}
// design-drop-owner-roll-0142 phase 0 (coop_drop_probe.h): log only, with LICHII_COOP_DROP_PROBE=1. Read once.
bool DropProbeOn() {
    static const bool on = Env("LICHII_COOP_DROP_PROBE") == "1";
    return on;
}
// (the frame step: the drop creates the create wrap kept, one line each, at most kMaxLines a run)
void DropProbe() {
    if (!DropProbeOn()) {
        return;
    }
    static bool said = false;
    static unsigned lines = 0;
    if (!std::exchange(said, true)) {
        LOG_INFO(Core, "coop: dropprobe: on (LICHII_COOP_DROP_PROBE=1): every drop create is logged, nothing is changed");
    }
    std::size_t lost = 0;
    for (const auto& s : CoopDropProbe::TheQueue().Take(&lost)) {
        if (lines < CoopDropProbe::kMaxLines) {
            ++lines;
            LOG_INFO(Core, "coop: dropprobe: {}", CoopDropProbe::Line(s));
        }
    }
    if (lost != 0 && lines < CoopDropProbe::kMaxLines) {
        ++lines;
        LOG_INFO(Core, "coop: dropprobe: {} drop creates not kept (more than {} in one frame)", lost,
                 CoopDropProbe::kQueue);
    }
}
void ShooterProbe() {
    CoopShooterProbe::Probe& probe = CoopShooterProbe::TheProbe();
    if (!probe.On()) {
        return;
    }
    probe.Look([](std::uint64_t a, void* out, std::size_t n) { return CoopRuntime::Read(a, out, n); },
               CoopRuntime::MainBase(), SteadyMs());
    for (const std::string& line : probe.TakeLines()) {
        LOG_INFO(Core, "coop: shooterprobe: {}", line);
    }
}

// design-battle-stance-per-player-0142 P1 (coop_stance.h): our Link's battle stance answers only its own fights. While
// a session's walk runs, the game's "in battle" state and the enemies holding it are looked at every 100 ms; the answer
// word goes to Hookshot's guard (patch 0097, hos_coop_stance_words) and a counted guess line every 30 s. Solo: nothing.
void StanceFrame() {
    CoopStance::Stance& stance = CoopStance::TheStance();
    static const bool on = Env("LICHII_COOP_STANCE") != "0";
    static bool said = false;
    if (!said) {
        said = true;
        stance.SetOn(on);
        LOG_INFO(Core, "coop: stance: {}", on ? "our Link's battle stance answers only its own fights (patch 0097's guard "
                                                "of main+0xbbca0; LICHII_COOP_STANCE=0 gives the game's answer always)"
                                              : "off (LICHII_COOP_STANCE=0): the game's answer always, looks logged");
    }
    stance.Frame([](std::uint64_t a, void* out, std::size_t n) { return CoopRuntime::Read(a, out, n); },
                 CoopRuntime::MainBase(), CoopObjects::OurLinkActor().value_or(0), SteadyMs());
    for (const std::string& line : stance.TakeLines()) {
        LOG_INFO(Core, "coop: {}", line);
    }
}

// Twinrova hand-over (coop_boss_shots.h): the owner's shots known in every game. Reads only.
void SetBossShots() {
    const bool on = Env("LICHII_COOP_BOSS_SHOTS") != "0";
    CoopBossShots::Table& t = CoopBossShots::TheTable();
    if (t.On() == on) {
        return;
    }
    t.SetOn(on);
    LOG_INFO(Core, "coop: bosses: Twinrova's shots {}", on ? "sent and counted (nothing is woken)" : "not read");
}

// Every 10 s while shots move: the counts (the run's lines).
void LogBossShots() {
    static std::uint64_t said_ms = 0;
    static CoopBossShots::Counts said{};
    const std::uint64_t now = SteadyMs();
    if (now - said_ms < 10'000) {
        return;
    }
    const CoopBossShots::Counts c = CoopBossShots::TheTable().GetCounts();
    if (c == said) {
        return;
    }
    said_ms = now;
    said = c;
    LOG_INFO(Core, "coop: bosses: shots: ours sent {}; copies: {} owner's seen, {} in no list, {} own, {} paired, {} "
                   "missing, {} extra; {} started again, {} bullets known, {} lost",
             c.owner_kept, c.seen, c.unseen, c.own, c.paired, c.missing, c.extra, c.restarts,
             CoopBossShots::TheTable().Bullets(), c.lost);
}

// Every 10 s while orders move: the counts (the probe run's lines).
void LogBossOrders() {
    static std::uint64_t said_ms = 0;
    static CoopBossOrders::Counts said{};
    const std::uint64_t now = SteadyMs();
    if (now - said_ms < 10'000) {
        return;
    }
    const CoopBossOrders::Counts c = CoopBossOrders::TheTable().GetCounts();
    if (c.owner_kept == said.owner_kept && c.copy_skipped == said.copy_skipped && c.delivered == said.delivered &&
        c.copy_own_ran == said.copy_own_ran && c.dropped == said.dropped && c.restarts == said.restarts &&
        c.replayed == said.replayed) {
        return;
    }
    said_ms = now;
    said = c;
    LOG_INFO(Core, "coop: bosses: battle orders: ours sent {}; copies: {} owner's put in, {} own skipped, {} own run "
                   "before the owner's came, {} dropped, {} started again; {} to unlisted actors; made ours: {} of our "
                   "manager's skipped orders put in",
             c.owner_kept, c.delivered, c.copy_skipped, c.copy_own_ran, c.dropped, c.restarts, c.unknown, c.replayed);
}

// Every 10 s while boss shots move: the counts (the probe and fix runs' lines).
void LogBossShooter() {
    static std::uint64_t said_ms = 0;
    static CoopBossShooter::Counts said{};
    const std::uint64_t now = SteadyMs();
    if (now - said_ms < 10'000) {
        return;
    }
    const CoopBossShooter::Counts c = CoopBossShooter::TheTable().GetCounts();
    if (c.owner_kept == said.owner_kept && c.owner_refused == said.owner_refused &&
        c.copy_skipped == said.copy_skipped && c.copy_own_ran == said.copy_own_ran && c.made == said.made &&
        c.refused == said.refused && c.no_template == said.no_template && c.not_prepared == said.not_prepared &&
        c.dropped == said.dropped && c.restarts == said.restarts && c.put_back == said.put_back &&
        c.own_given == said.own_given && c.own_carried == said.own_carried && c.own_shot == said.own_shot &&
        c.kept_given == said.kept_given && c.own_put_back == said.own_put_back && c.open_made == said.open_made &&
        c.kept_sent == said.kept_sent && c.prepare_carried == said.prepare_carried && c.parked == said.parked &&
        c.orphan_kept == said.orphan_kept && c.orphan_taken == said.orphan_taken &&
        c.orphan_put_back == said.orphan_put_back && c.asked_again == said.asked_again &&
        c.owner_put_back == said.owner_put_back && c.remade == said.remade && c.reclaimed == said.reclaimed &&
        c.old_shot_ended == said.old_shot_ended) {
        return;
    }
    said_ms = now;
    said = c;
    LOG_INFO(Core, "coop: bosses: boss shots: ours sent {} ({} refused by the game); copies: {} own skipped, {} own "
                   "run before the owner's came, {} owner's made ({} refused), {} no template, {} not prepared, {} "
                   "dropped, {} started again, {} put back; own AI went on: {} prepares given the owner's, {} shoots "
                   "carried the owner's, {} shoots answered as made; hand-overs: {} held records kept for our own "
                   "AI, {} of our own AI's open records put back, {} kept prepares sent; started again with {} of "
                   "the owner's open prepares; {} own prepares carried the owner's, {} shoots waited for our own AI's; "
                   "records our own AI held at a copy change: {} kept awake, {} taken by the owner's prepare, {} put "
                   "back; {} made from the owner's body, {} carried with it; prepares refused at first: {} asked "
                   "again, {} over meanwhile; records put back by the game itself: {} of ours sent, {} of a copy's "
                   "prepared again, {} the owner freed unsaid; {} old shots still flying here ended for the owner's next",
             c.owner_kept, c.owner_refused, c.copy_skipped, c.copy_own_ran, c.made, c.refused, c.no_template,
             c.not_prepared, c.dropped, c.restarts, c.put_back, c.own_given, c.own_carried, c.own_shot, c.kept_given,
             c.own_put_back, c.kept_sent, c.open_made, c.prepare_carried, c.parked, c.orphan_kept, c.orphan_taken,
             c.orphan_put_back, c.body_made, c.body_carried, c.asked_again, c.prepare_over, c.owner_put_back, c.remade,
             c.reclaimed, c.old_shot_ended);
}

// Row 222: how many plugs of the action-verb wrap read as a name (the owner's variations), and how many did not.
std::atomic<std::uint64_t> g_plug_read{0};
std::atomic<std::uint64_t> g_plug_unread{0};

// Every 10 s while a boss is synced natively: the counts (first proof lines).
void LogBossNative() {
    static std::uint64_t said_ms = 0;
    static CoopBossNative::Counts said{};
    const std::uint64_t now = SteadyMs();
    if (now - said_ms < 10'000) {
        return;
    }
    const CoopBossNative::Counts c = CoopBossNative::TheTable().Totals();
    if (c.owner_brain == said.owner_brain && c.owner_action == said.owner_action && c.copy_skipped == said.copy_skipped &&
        c.brain_applied == said.brain_applied && c.action_applied == said.action_applied &&
        c.brain_came == said.brain_came && c.brain_already == said.brain_already &&
        c.copy_own_run == said.copy_own_run && c.copy_own_late == said.copy_own_late &&
        c.event_left_running == said.event_left_running &&
        c.copy_life_held == said.copy_life_held && c.copy_killed == said.copy_killed &&
        c.copy_finished == said.copy_finished && c.copy_shot_hits == said.copy_shot_hits &&
        c.copy_hits_to_owner == said.copy_hits_to_owner && c.copy_own_stuns == said.copy_own_stuns &&
        c.made_ours_late == said.made_ours_late &&
        c.plain_deaths == said.plain_deaths &&
        c.action_slot_busy == said.action_slot_busy && c.action_busy_again == said.action_busy_again &&
        c.body_deaths == said.body_deaths &&
        c.variant_named == said.variant_named && c.variant_plain == said.variant_plain &&
        c.variant_node_moved == said.variant_node_moved && c.variant_node_conflict == said.variant_node_conflict &&
        c.copy_own_move == said.copy_own_move && c.owner_move_left == said.owner_move_left &&
        c.owner_variants == said.owner_variants && c.own_starts_held == said.own_starts_held &&
        c.own_start_reasks == said.own_start_reasks && c.made_ours_own_other == said.made_ours_own_other &&
        c.owner_repeats == said.owner_repeats && c.owner_repeat_left == said.owner_repeat_left &&
        c.early_asks_learnt == said.early_asks_learnt && c.heal_asks == said.heal_asks &&
        c.heal_given_up == said.heal_given_up && c.lod_asks_ours == said.lod_asks_ours &&
        c.lod_asks_copy == said.lod_asks_copy && c.lod_moves_dropped == said.lod_moves_dropped &&
        c.wake_lod_asks == said.wake_lod_asks) {
        return;
    }
    said_ms = now;
    said = c;
    LOG_INFO(Core, "coop: bosses: ours sent {} brain + {} action verbs ({} by plug); copies: {} own skipped, {} brain + "
                   "{} action verbs put in ({} waited for a node, {} asked with node 0; {} answered a busy slot, {} of them asked again next frame), {} own run in our event, a death or a rally ({} late, {} hits by our shots, {} own stuns, {} made ours after our hit; "
                   "{} hits that took life left to the owner), "
                   "{} left running by an event (their owner's changes go on), "
                   "{} own minions not made; {} own Life steps held at 1, {} let die after the owner's, {} ended in their death; "
                   "plain enemies: {} own other phases told, {} deaths begun; {} boss bodies dead before the outro; "
                   "owner's brain verbs given to copies {} ({} the copy was in already); variations put in: {} named, {} "
                   "plain, {} not known, {} past the name pools; {} through another node (the move's chose another "
                   "variation), {} with no such node left (row 222); {} own asks of the owner's move run ({} renamed to its "
                   "variation), {} owner's repeats left out; owner's variations kept {} (plug names read {}, not read {}); "
                   "own starts held {} (asked again {}, {} reached the cap, {} met the owner's move), {} made ours "
                   "with its own AI in another move; {} owner's repeats not sent, {} left out by a copy, {} early asks "
                   "learnt, {} moves asked again (not taken; {} given up); far-distance moves left to each game: {} "
                   "ours not sent, {} of copies, {} of an owner not put in, {} owner's moves asked again after one",
             c.owner_brain, c.owner_action, c.plug_actions, c.copy_skipped, c.brain_applied, c.action_applied,
             c.action_waiting, c.action_no_node, c.action_slot_busy, c.action_busy_again, c.copy_own_run, c.copy_own_late, c.copy_shot_hits, c.copy_own_stuns, c.made_ours_late, c.copy_hits_to_owner, c.event_left_running, c.minions_stopped, c.copy_life_held,
             c.copy_killed, c.copy_finished, c.plain_wants, c.plain_deaths, c.body_deaths, c.brain_came,
             c.brain_already, c.variant_named, c.variant_plain, c.variant_unknown, c.variant_pool_full,
             c.variant_node_moved, c.variant_node_conflict, c.copy_own_move, c.own_move_renamed, c.owner_move_left, c.owner_variants, g_plug_read.load(),
             g_plug_unread.load(), c.own_starts_held, c.own_start_reasks, c.own_start_holds_capped,
             c.own_start_holds_met, c.made_ours_own_other, c.owner_repeats, c.owner_repeat_left, c.early_asks_learnt,
             c.heal_asks, c.heal_given_up, c.lod_asks_ours, c.lod_asks_copy, c.lod_moves_dropped, c.wake_lod_asks);
}

// design-150-darklink-mirror-0141 (phase 1 proof line, NP1/NP2/NP5): every 10 s while a mirror boss's counts move.
void LogDarkLinkMirror() {
    static std::uint64_t said_ms = 0;
    static CoopBossNative::Counts said{};
    const std::uint64_t now = SteadyMs();
    if (now - said_ms < 10'000) {
        return;
    }
    const CoopBossNative::Counts c = CoopBossNative::TheTable().Totals();
    if (c.mirror_own_steps == said.mirror_own_steps && c.mirror_states_dropped == said.mirror_states_dropped &&
        c.mirror_hits_sent == said.mirror_hits_sent && c.mirror_owner_changes == said.mirror_owner_changes) {
        return;
    }
    said_ms = now;
    said = c;
    LOG_INFO(Core, "coop: bosses: dark link mirror: own steps {}, owner states dropped {}, held at 1 {} (all copies), "
                   "hits sent {}, owner changed {} (reasons: the server's line)",
             c.mirror_own_steps, c.mirror_states_dropped, c.copy_life_held, c.mirror_hits_sent, c.mirror_owner_changes);
}

// fix-528 phase 1 (design-fix-528 section 3): beside the counts line, every 10 s while a room-table boss is on our
// walk and once at its death, what its fight did here: owner changes (total; the reasons are on the server's line),
// our stuns said / made ours after our hit (the counts above), our copy's stuns covered with no hand-over, the old
// owner's move state when it was made ours, and its adds made / deleted (CoopObjects::EntryCounts).
void LogBossFight() {
    struct Start {
        std::string boss;
        CoopObjects::EntryCounts objects;
        CoopBossNative::Counts native{};
        CoopBrainState::Counts brain{};
    };
    static std::optional<Start> fight;
    static bool ended = false;
    static std::uint64_t said_ms = 0;
    const CoopObjects::EntryCounts now = CoopObjects::ReadEntryCounts();
    if (now.boss_listed.empty()) {
        fight.reset();
        ended = false;
        return;
    }
    const std::uint64_t at = SteadyMs();
    if (!fight || fight->boss != now.boss_listed) {
        fight = Start{now.boss_listed, now, CoopBossNative::TheTable().Totals(), CoopBrainState::TheTable().GetCounts()};
        ended = false;
        said_ms = at;
        return;
    }
    if (ended || (!now.boss_dead && at - said_ms < 10'000)) {
        return;
    }
    said_ms = at;
    ended = now.boss_dead;
    const CoopBossNative::Counts native = CoopBossNative::TheTable().Totals();
    const CoopBrainState::Counts brain = CoopBrainState::TheTable().GetCounts();
    LOG_INFO(Core, "coop: bosses: fight: {} owner changes {}; our stuns said {}, made ours after {}, covered with no "
                   "hand-over {}; move state came {} of {} made ours; adds made {} deleted {}{}",
             fight->boss, now.boss_owner_changes - fight->objects.boss_owner_changes,
             native.copy_own_stuns - fight->native.copy_own_stuns, native.made_ours_late - fight->native.made_ours_late,
             now.stuns_covered - fight->objects.stuns_covered, brain.made_ours_state - fight->brain.made_ours_state,
             brain.made_ours - fight->brain.made_ours, now.minions_made - fight->objects.minions_made,
             now.minions_deleted - fight->objects.minions_deleted, ended ? " (its death)" : "");
}

// ---- Name tags on the game's own balloons (coop_native_tags.h, B3 of reports/ui-audit-01112.md), at the frame hook.
// LICHII_COOP_NATIVE_TAGS=0: the overlay's drawn name text instead (no arrows, no dots either way). The game gave no
// memory for the names: the drawn text too, said once in the log.
class TagsGame final : public CoopNativeTags::Game {
public:
    explicit TagsGame(void* ctx) : ctx_(ctx) {}
    std::uint64_t MainBase() const override { return CoopRuntime::MainBase(); }
    bool Read(std::uint64_t a, void* out, std::size_t n) override { return CoopRuntime::Read(a, out, n); }
    bool Write(std::uint64_t a, const void* in, std::size_t n) override { return CoopRuntime::Write(a, in, n); }
    std::optional<std::uint64_t> Call(std::uint64_t f, const std::array<std::uint64_t, 5>& x) override {
        HosCoopCall k{};
        k.function = f;
        for (std::size_t i = 0; i < x.size(); ++i) k.x[i] = x[i];
        std::uint64_t x0 = 0;
        if (g_api == nullptr || !g_api->call(ctx_, &k, &x0)) return std::nullopt;
        return x0;
    }
    std::optional<std::uint64_t> CallFloat(std::uint64_t f, std::uint64_t x0, float s0) override {   // (as PartyGame's)
        HosCoopCall k{};
        k.function = f;
        k.x[0] = x0;
        k.s0 = s0;
        std::uint64_t r = 0;
        if (g_api == nullptr || !g_api->call(ctx_, &k, &r)) return std::nullopt;
        return r;
    }
    // Row 411: the name slots' reuse clock (CoopTextSlots::kReuseMs).
    std::uint64_t NowMs() override { return static_cast<std::uint64_t>(SteadyMs()); }

private:
    void* ctx_;
};
std::atomic<bool> g_tags_drawn{false};   // true: the overlay draws the name text (native off or failed)
CoopNativeTags::Balloons g_balloons;     // the game's thread only
// tag-hud-0130: the party HUD's box as PartyStep last placed it (NativeStep runs just before NativeTags, same thread),
// and when; older than kTagKeepOutMs counts as none (a frame that skipped PartyStep leaves no stale box behind).
// g_foe_box: the enemy hearts, the same.
std::optional<CoopNativeTags::Box> g_party_box, g_foe_box;
std::uint64_t g_party_box_ms = 0;
constexpr std::uint64_t kTagKeepOutMs = 500;
// tag-hud-0130: the chat's panels while ours show (the banner: chat lines, notices, the typed line, the downed line;
// the chat window), read from the game's panes now. Defined after g_native (NativeStep's state); the game's thread.
std::vector<CoopNativeTags::Box> ChatBoxes(void* ctx);
// The others on the maps as the game's own map icons (coop_map_icons.h, item 8 / #255). LICHII_COOP_MAP_NATIVE=0: the
// overlay's map names instead. g_map_native: the game was seen drawing the copies (Icons::Drawn): the overlay draws none.
CoopMapIcons::Icons g_map_icons;         // the game's thread only
std::atomic<bool> g_map_native{false};

// B8's probe (LICHII_COOP_MAP_PROBE=1, off by default): every 5 s, the MapIcon layouts the HUD's map screen holds
// and the balloon screen's shown parts, into the log (how the game makes its own map icons; whether our balloons stay).
void MapProbe(void* ctx) {
    static const bool on = Env("LICHII_COOP_MAP_PROBE") == "1";
    static std::uint64_t next = 0;
    if (!on || SteadyMs() < next) return;
    next = SteadyMs() + 5000;
    TagsGame game(ctx);
    const std::uint64_t map = CoopNativeTags::ScreenByVtable(game, CoopNativeTags::kMapMenuVtable);
    // (the screen itself holds only its own layout: the icon parts' layouts hang under their panes and the game's
    // run-time copies one level down, so the probe walks them as Step does: Icons::Probe)
    if (map == 0) LOG_INFO(Core, "coop: map icons probe: no map screen");
    for (const std::string& line : map != 0 ? g_map_icons.Probe(game) : std::vector<std::string>{}) {
        LOG_INFO(Core, "coop: map icons probe: {}", line);
    }
    LOG_INFO(Core, "coop: map icons probe: copies up {} shown {} copy0 {:#x} ({})", g_map_icons.Up(), g_map_icons.shown(),
             g_map_icons.copy(0), g_map_icons.why());
    const std::uint64_t balloons = CoopNativeTags::ScreenByVtable(game, CoopNativeTags::addr::kBalloonVtable);
    std::string parts;
    for (std::size_t i = 0; i < CoopNativeTags::addr::kParts && balloons != 0; ++i) {
        std::uint64_t part = 0, root = 0;
        float xy[2] = {}, alpha = 0;
        CoopRuntime::Read(balloons + CoopNativeTags::addr::kPartTable + i * CoopNativeTags::addr::kPartStride, &part, 8);
        if (const auto r = part != 0 ? game.Call(CoopRuntime::MainBase() + CoopNativeTags::addr::kPartRootPane,
                                                 {part + 0x40, 0, 0, 0, 0})
                                     : std::nullopt) {
            root = *r;
        }
        if (root != 0) {
            CoopRuntime::Read(root + CoopNativeTags::addr::kPaneXY, xy, sizeof xy);
            CoopRuntime::Read(root + 0x78, &alpha, sizeof alpha);
        }
        parts += fmt::format(" {}:{:.0f},{:.0f} a{:.2f}", i, xy[0], xy[1], alpha);
    }
    LOG_INFO(Core, "coop: map icons probe: balloon screen {:#x} parts{} (ours shown: {})", balloons, parts, g_balloons.shown());
}

void MapIcons(void* ctx) {
    static const bool on = Env("LICHII_COOP_MAP_NATIVE") != "0";
    // (unset or check: the mark-proven path, row 311 on by default; 0 or off = not turned; another hex = a trial place)
    static const std::string turn_env = Env("LICHII_COOP_MAP_TURN_AT");
    static std::string said;
    static std::uint32_t check_tick = 0;
    if (!on) return;
    // A load: every pane the copies knew may be freed; forgotten before anything else (also while nothing is shown,
    // so a load between two co-op map views is seen: the party-hud-crash-c126 rule, as CoopMapPage's).
    if (CoopNativeUi::SceneLoading()) {
        g_map_icons.Forget();
        return;
    }
    const auto frame = CoopMapIcons::Taken();
    // The turn place (CoopMapIcons::TurnPlace). By default (LICHII_COOP_MAP_TURN_AT unset or =check, row 311: DONE
    // MEANS ON) the pack's turn mark on copy 0 is read on the game's own loaded pane (CheckTurn, every 30 frames while
    // someone is on the map and it is not decided); mark seen: the copies turn their arrows at kTurnMarkAt. Mark not
    // seen, or TURN_AT=0/off: no place, the game's copies would show the others' arrows unturned, so they stay down and
    // the overlay keeps drawing the turned arrows (the v0.12.0 path; G2a, no loss against 0.11.12).
    std::optional<bool> proven = g_map_icons.TurnProven();
    if (CoopMapIcons::TurnChecks(turn_env) && !proven && !frame.marks.empty() && ++check_tick % 30 == 0) {
        TagsGame game(ctx);
        proven = g_map_icons.CheckTurn(game);
        if (proven) {
            LOG_INFO(Core, "coop: map icons: turn place {}", *proven
                ? fmt::format("+{:#x} proven (the pack's mark {:#x} read on Pa_CoopMapIcon_00): the game's arrows turn",
                              CoopMapIcons::kTurnMarkAt, g_map_icons.TurnMarkSeen())
                : fmt::format("not proven (+{:#x} holds {:#x}, not the mark {:#x}): the overlay's turned arrows stay",
                              CoopMapIcons::kTurnMarkAt, g_map_icons.TurnMarkSeen(), CoopMapIcons::kTurnMarkBits));
        }
    }
    const std::uint64_t place = CoopMapIcons::TurnPlace(turn_env, proven);
    // (row 379: also while a copy fades out, so it is hidden at the next step)
    const bool stepping = place != 0 && !(frame.marks.empty() && g_map_icons.shown() == 0 && g_map_icons.Settled());
    // The turn place's probe (play-test bridge only, test_map_turn_probe.py): while the copies are not stepped (no
    // place known, solo, nobody on the map) the game's own arrow's words still go into map_native, every 30 frames,
    // read only, every pane looked up fresh (a load drops nothing it keeps).
    static std::uint32_t probe_tick = 0;
    if (!stepping && CoopPlaytest::On() && ++probe_tick % 30 == 0) {
        TagsGame game(ctx);
        CoopMapIcons::PublishState(CoopMapIcons::Json(g_map_icons.ProbeArrow(game)));
    }
    if (!stepping) return;   // no turn place (the overlay's turned arrows stay), or solo / nobody on the map
    TagsGame game(ctx);
    g_map_icons.TurnAt(place);
    g_map_icons.Step(game, frame);
    if (CoopPlaytest::On()) CoopMapIcons::PublishState(CoopMapIcons::Json(g_map_icons.Snapshot(game)));   // (test-only)
    // The overlay's arrows go off only once the game was seen drawing a copy (Icons::Drawn, map-icons-0121: copies
    // found, shown and moved, yet none seen in the owner's rc1 game while Up() had switched the overlay off).
    static bool said_drawn = false, said_draw_why = false;
    static std::string said_scale;   // (row 383: the scale mark's verdict, then the first scale written)
    if (g_map_icons.ScaleNote() != said_scale) {
        said_scale = g_map_icons.ScaleNote();
        LOG_INFO(Core, "coop: map icons: {}", said_scale);
    }
    if (g_map_icons.Drawn()) g_map_native.store(true);
    if (g_map_icons.Drawn() && !said_drawn) {
        said_drawn = true;
        LOG_INFO(Core, "coop: map icons: drawn by the game ({} shown): the overlay's arrows are off", g_map_icons.shown());
    }
    if (!g_map_icons.DrawWhy().empty() && !said_draw_why) {
        said_draw_why = true;
        LOG_INFO(Core, "coop: map icons: {}: the overlay's arrows stay", g_map_icons.DrawWhy());
    }
    if (g_map_icons.why() != said) {
        said = g_map_icons.why();
        LOG_INFO(Core, "coop: map icons: {}", said.empty() ? fmt::format("on the game's map icons ({} shown)", g_map_icons.shown()) : said);
    }
}

// The steps that ran a second or more after the one before (coop_hookshot.h SlowStep), for the bridge's state.
constexpr std::uint64_t kSlowStepMs = 1000;
std::mutex g_slow_mutex;
CoopHookshot::SlowStep g_party_slow, g_tags_slow;
CoopHookshot::TagsNow g_tags_now;   // (g_slow_mutex)

void NoteSlow(CoopHookshot::SlowStep& slot, std::uint64_t& last_ms, std::uint64_t now, int shown) {
    const std::uint64_t gap = last_ms != 0 && now > last_ms ? now - last_ms : 0;
    last_ms = now;
    if (gap < kSlowStepMs) return;
    std::lock_guard lock(g_slow_mutex);
    ++slot.count;
    slot.gap_ms = gap;
    slot.shown = shown;
}

// Row 387 (owner: each name tag in its player's tunic colour): the tunic their puppet wears now, exactly: the Kokiri
// tunic as the look worker painted it (CoopLook::PuppetTunic; before its first round their colour, as it will paint
// it), or the Goron / Zora Tunic they wear (PLAYER_EQUIP) in their look's cloth colour, else the game's own.
std::uint32_t TagTunicColour(std::uint8_t number, std::uint8_t self) {
    const std::uint32_t kokiri = CoopLook::PuppetTunic(number).value_or(CoopPuppet::NameColor(number, self));
    CoopLook::Look look;
    if (const auto parts = CoopLookShare::Of(number)) {
        std::vector<std::pair<std::uint8_t, std::uint32_t>> wire;
        for (const auto& p : *parts) wire.emplace_back(p.part, p.colour);
        look = CoopLook::FromWire(wire);
    }
    return CoopNativeTags::TagColour(CoopPuppet::ArmorOf(number).value_or(std::string()), kokiri,
                                     CoopLookMenu::Shown(look, CoopLook::Part::goron_tunic),
                                     CoopLookMenu::Shown(look, CoopLook::Part::zora_tunic));
}

void NativeTags(void* ctx) {
    static const bool on = Env("LICHII_COOP_NATIVE_TAGS") != "0";
    static bool said = false, said_fail = false;
    MapProbe(ctx);
    MapIcons(ctx);
    if (!on) {
        g_tags_drawn.store(true);
        return;
    }
    TagsGame game(ctx);
    std::vector<CoopNativeTags::Spot> spots;
    // tags-jitter-0121: placed here, on the calc thread, by the camera of the frame being built (the game's own view
    // noted at hos_coop_view), not by the markers the present thread placed with the renderer's last finished frame:
    // those were 1-3 frames old, a varying number, so the tags shook while our own camera moved.
    const auto markers = CoopHook::MarkersNow();
    // No tag over a result card of ours (coop_card_cover.h); the game's own Game Over: game_over below.
    const bool card_up = CoopCardCover::Up();
    if (markers && !markers->items.empty() && !card_up) {
        std::uint8_t self = 0;
        const auto rows = CoopHook::PlayerList();
        for (const auto& row : rows) {
            if (row.self) self = row.number;
        }
        const CoopLobby::Seen seen = CoopLobby::Now();   // row 341: typing / talking / muted after the name
        for (const auto& m : markers->items) {
            if (m.edge || m.self || m.tag.empty() || !m.tag_head) continue;
            CoopNativeTags::Spot s{m.tag, m.tag_x, m.tag_y, m.alpha, 0xFFFFFF, ""};
            for (const auto& row : rows) {
                if (row.number != 0 && row.name == m.tag) s.rgb = TagTunicColour(row.number, self);
            }
            for (const auto& p : seen.players) {
                if (!p.self && p.number != 0 && p.name == m.tag) {
                    s.mark = CoopHookshot::TalkSuffix(
                        CoopHookshot::TalkMarks(p.number, false, p.status, p.host_mutes, p.own_mutes));
                }
            }
            spots.push_back(std::move(s));
        }
    }
    // (mod API v5, design-mod-balloon-text-api) The code mods' labels: after the tags, on the parts left. Nothing of
    // it runs while no mod has a label and the log has nothing left to say (solo with no label mod: as before).
    static CoopModLabels::Log label_log;
    static std::string label_scene;   // the scene the labels were set in ("" none yet)
    static bool label_want = false;   // our camera want (CoopCamera::SetLabelWanted)
    CoopModPlugins::LabelSnapshot labels = CoopModsRuntime::Labels();
    // The "Look there" ping's balloons (coop_ping_game.h): labels of ours, ahead of the mods'.
    const std::vector<CoopPing::Balloon> pings = CoopPing::Balloons();
    CoopModLabels::Plan label_plan;
    float label_width = 0.0f, label_height = 0.0f;
    const bool labels_run = !labels.empty() || !pings.empty() || !label_log.Idle();
    // (menu-look: no name tags or mod labels over the Game Over screen; events already give no markers. Read only
    // with a tag or a label to hide)
    const bool game_over = (!spots.empty() || !labels.labels.empty() || !pings.empty()) && CoopHookshot::GameOverUp(ctx);
    if (game_over) spots.clear();
    if (!labels.labels.empty() || !pings.empty()) {
        // Dropped on a scene change (CurrentMapView's scene name), a warp, a reload and at the title; the mod sets
        // them again. A room change keeps the scene's name: nothing dropped.
        CoopHook::MapView view;
        const bool title = CoopSave::OnTitle();   // (a page of the title, Options, too: its own scene is no map)
        const bool have_view = !title && CoopHook::CurrentMapView(view);
        const bool moved = title || (have_view && !label_scene.empty() && view.scene != label_scene);
        if (have_view) label_scene = view.scene;
        if (moved) {
            CoopModsRuntime::DropLabels(CoopModLabels::kSceneChange);
            auto after = CoopModsRuntime::Labels();
            labels.labels = std::move(after.labels);
            labels.gone.insert(labels.gone.end(), after.gone.begin(), after.gone.end());
        }
        // (API v6, label_set_actor) Labels over actors: put at their actor's place this step (one walk of the live
        // actor list), or dropped when the actor is gone. Not during the title or a load (the labels are hidden then).
        if (have_view) {
            static CoopModLabels::Follow follow;
            BridgeGuest guest;
            for (const auto& l : follow.Step(guest, CoopRuntime::MainBase(), labels.labels)) {
                CoopModsRuntime::DropLabel(l.mod, l.slot, CoopModLabels::kActorGone, l.serial);
                labels.gone.push_back({l.mod, l.mod_id, l.slot, CoopModLabels::kActorGone});
            }
        }
        // The pings first (over the cap, a mod's label gives way); one whose actor is not there stays at its place.
        if (!pings.empty()) {
            std::uint8_t self = 0;
            for (const auto& row : CoopHook::PlayerList()) {
                if (row.self) self = row.number;
            }
            std::vector<CoopModPlugins::Label> own;
            for (const auto& p : pings) {
                own.push_back({CoopModLabels::kOwnBalloon, std::string(CoopPing::kModId), p.player, p.text,
                               TagTunicColour(p.player, self), p.at, p.actor, p.height, p.seq});
            }
            std::vector<CoopModPlugins::Label> followed = own;
            if (have_view) {
                static CoopModLabels::Follow follow_pings;
                BridgeGuest guest;
                follow_pings.Step(guest, CoopRuntime::MainBase(), followed);
            }
            for (auto& l : own) {
                for (const auto& f : followed) {
                    if (f.slot == l.slot) l.at = f.at;
                }
                l.actor = 0;
            }
            labels.labels.insert(labels.labels.begin(), own.begin(), own.end());
        }
        // Hidden (not dropped) this step: the title or a load, a menu (the + / - menu, any page), our own event, no
        // fresh camera.
        const char* hide = nullptr;
        if (title || !have_view) hide = CoopModLabels::kTitleOrLoad;
        else if (CoopPauseTab::GameMenuUp() || card_up) hide = CoopModLabels::kMenu;
        else if (view.event) hide = CoopModLabels::kEvent;
        else if (game_over) hide = CoopModLabels::kGameOver;
        std::optional<CoopHook::PlacedPoints> placed;
        if (hide == nullptr && !labels.labels.empty()) {
            std::vector<std::array<float, 3>> points;
            for (const auto& l : labels.labels) points.push_back(l.at);
            placed = CoopHook::PlaceNow(points);
            if (!placed) hide = CoopModLabels::kNoCamera;
        }
        label_plan = CoopModLabels::PlanLabels(
            labels.labels, placed ? placed->points : std::vector<std::optional<std::array<float, 3>>>{}, hide);
        if (placed) label_width = placed->width, label_height = placed->height;
    }
    if (labels.labels.empty()) label_scene.clear();
    if (const bool want = !labels.labels.empty(); want != label_want) {
        label_want = want;
        CoopCamera::SetLabelWanted(want);   // (solo too: no session turns the camera on for them)
    }
    const auto say_labels = [&] {
        for (const auto& line : label_log.Update(labels.gone, labels.labels, label_plan.state, SteadyMs())) {
            LOG_INFO(Core, "coop: {}", line);
        }
    };
    // tag-hud-0130: the co-op HUD panels the tags keep out of: the party HUD, and the game's minimap (its window,
    // area or dungeon: whichever the game shows; our players' icons are drawn on it)
    std::vector<CoopNativeTags::Box> keep_out;
    if (g_party_box && SteadyMs() - g_party_box_ms <= kTagKeepOutMs) keep_out.push_back(*g_party_box);
    if (g_foe_box && SteadyMs() - g_party_box_ms <= kTagKeepOutMs) keep_out.push_back(*g_foe_box);
    if (!spots.empty() || !label_plan.spots.empty()) {
        for (const auto& b : ChatBoxes(ctx)) keep_out.push_back(b);
        for (const auto& b : CoopMapPage::GameHudBoxes()) keep_out.push_back(b);   // (NEXT2-202: the item box and the rest)
        for (const bool dungeon : {false, true}) {
            const auto mini = CoopMapPage::Minimap(dungeon, false);
            if (!mini) continue;
            float l = 1e9f, r = -1e9f, t = 1e9f, b = -1e9f;   // (layout units: x right, y down from the top left)
            for (const float cx : {-0.5f, 0.5f}) {
                for (const float cy : {-0.5f, 0.5f}) {
                    const auto q = coop::overlay::map::pane_point(mini->window, cx * mini->window.w, cy * mini->window.h);
                    l = std::min(l, q[0]), r = std::max(r, q[0]), t = std::min(t, q[1]), b = std::max(b, q[1]);
                }
            }
            if (std::isfinite(l) && std::isfinite(r) && std::isfinite(t) && std::isfinite(b) && r > l && b > t) {
                keep_out.push_back({l - CoopNativeTags::addr::kHalfWidth, r - CoopNativeTags::addr::kHalfWidth,
                                    CoopNativeTags::addr::kHalfHeight - b, CoopNativeTags::addr::kHalfHeight - t});
            }
        }
    }
    {   // owner5b-u1 (symptom 6): what the tags had to go by, every 10 s (on v4 the camera comes from patches-v4 0034)
        static std::uint64_t said_ms = 0;
        if (const std::uint64_t t = SteadyMs(); t - said_ms >= 10000) {
            said_ms = t;
            LOG_INFO(Core, "coop: native tags: {} markers, {} spots, camera {}",
                     markers ? std::to_string(markers->items.size()) : std::string("no"), spots.size(),
                     CoopCamera::Latest() ? "yes" : "no (no hos_coop_camera from this game yet: no markers)");
        }
    }
    static std::uint64_t last_tags_ms = 0;
    // (row 379: stepped while a pane of ours fades out, so it is hidden at the next step)
    if (spots.empty() && label_plan.spots.empty() && g_balloons.shown() == 0 &&
        g_balloons.Settled()) {   // solo, or nobody near: not touched
        if (labels_run) say_labels();
        NoteSlow(g_tags_slow, last_tags_ms, SteadyMs(), 0);
        std::lock_guard lock(g_slow_mutex);
        g_tags_now = {};
        return;
    }
    // (width and height: the markers', else the labels' camera: the same camera)
    const bool up = g_balloons.Step(game, spots, markers ? markers->width : label_width,
                                    markers ? markers->height : label_height, keep_out, label_plan.spots, label_plan.apart);
    if (labels_run) {
        CoopModLabels::TakeFates(label_plan, g_balloons.label_fates());
        say_labels();
    }
    {
        const auto seen = g_balloons.seen();
        std::lock_guard lock(g_slow_mutex);
        g_tags_now = {static_cast<int>(seen.shown), static_cast<int>(seen.open), seen.screen_root};
    }
    NoteSlow(g_tags_slow, last_tags_ms, SteadyMs(), up ? static_cast<int>(g_balloons.shown()) : 0);
    if (g_balloons.no_memory()) {
        g_tags_drawn.store(true);
        if (!said_fail) {
            said_fail = true;
            LOG_WARNING(Core, "coop: native tags: the game gave no memory for the names; drawn name tags instead");
        }
        return;
    }
    if (up && g_balloons.shown() > 0 && !said) {
        said = true;
        LOG_INFO(Core, "coop: native tags: name tags on the game's balloons ({} shown, screen {:#x})", g_balloons.shown(),
                 g_balloons.screen());
    }
    // Row 430: each time the game's own balloon (an NPC's speech bubble) touched a part of ours, at most once a second.
    static std::uint64_t said_renamed = 0, said_moved = 0, said_430_ms = 0;
    if ((g_balloons.renamed() != said_renamed || g_balloons.moved_parts() != said_moved) &&
        SteadyMs() - said_430_ms >= 1000) {
        said_430_ms = SteadyMs();
        LOG_INFO(Core, "coop: native tags: a tag's text was set by the game's own balloon and named again {} times (+{}); "
                       "a tag took another part while the game had its part on {} steps (+{})",
                 g_balloons.renamed(), g_balloons.renamed() - said_renamed, g_balloons.moved_parts(),
                 g_balloons.moved_parts() - said_moved);
        said_renamed = g_balloons.renamed(), said_moved = g_balloons.moved_parts();
    }
}

void RunCalls(void* ctx) {
    BridgeGuest guest;
    HoldBodies();  // row 469
    // fix-form-held-pack-0141 (row 576): a form swap refused because the pack is held (solo too): the chat says why.
    if (CoopEnemyFormsGame::TakeHeldRefusal()) {
        if (CoopRando::Rando* r = CoopModsRuntime::Rando(); r != nullptr) r->SayHeld();
    }
    // fix-form-refused-pick-silent-0153: ... and for any other reason (holding something, carried, held, stunned).
    if (const std::string_view why = CoopEnemyFormsGame::TakeRefusal(); !why.empty()) {
        CoopHook::LocalNotice(std::string(why));
    }
    {   // design-element-fx-0152 P2: call()'s x8 is (sp - 0xb0) & ~0xf and scratch()'s place (sp - 0x1c0) & ~0xf of the
        // hook's sp (patch 0004, v4 0002: bridge_call, bridge_scratch), so always 0x110 further on.
        const bool has = g_api->size >= offsetof(HosCoopApi, scratch) + sizeof(g_api->scratch) && g_api->scratch != nullptr;
        const std::uint64_t at = has ? g_api->scratch(ctx, nullptr, 0) : 0;
        CoopCallers::SetResultPlace(at != 0 ? at + 0x110 : 0);
    }
    const std::size_t made = CoopCallers::RunFrame(guest, SteadyMs(), CoopSvc::kCallsPerFrame, [ctx, &guest](const CoopPuppet::Call& c) {
        if (Refused(c)) {
            return std::optional<std::uint64_t>(0);  // as the game refusing it: asked again later
        }
        // (looks G3: a co-op boots equip's Call::hold_one byte reads 1 around this game call only, CoopCallers::HoldOne)
        return CoopCallers::Invoke(guest, c, [ctx](const CoopPuppet::Call& call) {
            HosCoopCall k{};
            k.function = call.function;
            std::memcpy(k.x, call.x.data(), sizeof k.x);
            std::memcpy(k.stack, call.stack.data(), sizeof k.stack);
            k.s0 = call.s0;
            std::uint64_t x0 = 0;
            const OwnCall own(call.copy_game);  // (what the game asks inside it is our own asking: World())
            const CoopCallNote::InFlight note(CoopCallers::CurrentOrder(), call.function, CoopRuntime::MainBase(),
                                              call.x[0], call.copy_game);  // (row 1760: named in a crash record)
            if (!g_api->call(ctx, &k, &x0)) {
                LOG_WARNING(Core, "coop: no game function at {:#x}", call.function);
                return std::optional<std::uint64_t>();
            }
            return std::optional<std::uint64_t>(x0);
        });
    });
    // twinrova-beam-both: the callers after this one got no turn in this frame (their looks and shots wait unseen).
    static int said = 0;
    if (made >= CoopSvc::kCallsPerFrame && said < 5) {
        ++said;
        LOG_WARNING(Core, "coop: {} game calls in one frame, the most there may be: the callers after order {} wait",
                    made, CoopCallers::CurrentOrder());
    }
}

// Case 1 of a join's state (player reports 107, 129, 132): a guest asked for our save while our file is played, and
// the file on disk is only as new as our last door. Our game is asked for its own autosave with the call its
// EventTriggerRequestAutoSave node makes at the end of an event (the node's body, main+0x31f2f50): the AutoSaveMgr is
// the game system's component 0xc (main+0xba7880(system, 0xc), 0 when there is none), then
// main+0xba7730(mgr, 5, 0). That call runs the game's own gate first (main+0xba72d0) and, only when the gate lets it,
// marks the request: bit 0 of the byte at *(mgr+0x130)+5; the manager saves at its own next step, into the slot it
// always uses. The gate refuses (nothing marked) while mgr+0x158 has bit 2 or 3, while the game's autosave-off Bool
// is set, in its cooldown after a save (the float mgr+0x15c above 0) or in a player state it does not save in.
// rejoin-host-273-3: a refusal is often only for a moment (the cooldown right after a load or a scene change), so the
// ask is made again every kAutoSaveRetryUs until the mark is there or its window ends (the guests' round:
// save::Planner::kFreshSaveUs; the test commands' autosave: kTestAutoSaveUs). Each answer is logged, with the gate's
// own inputs on a refusal. We write nothing in the game; the send waits for a save written after the ask (the
// Planner's round), and after its window our last save on disk goes as before.
constexpr std::uint64_t kGameSystemGot = 0x4c7e178;    // main+: GOT -> the global that holds the game system
constexpr std::uint64_t kSystemComponent = 0xba7880;   // main+: (system, index) -> the component, or 0
constexpr std::uint64_t kAutoSaveMgrIndex = 0xc;       // the AutoSaveMgr's index (the node's own)
constexpr std::uint64_t kRequestAutoSave = 0xba7730;   // main+: (mgr, kind, 0): the gate, then the request mark
constexpr std::uint64_t kAutoSaveKindEvent = 5;        // EventTriggerRequestAutoSave's kind
constexpr std::uint64_t kAutoSaveMgrState = 0x130;     // mgr: -> the state the request marks (0 before it is made)
constexpr std::uint64_t kAutoSaveMark = 5;             // state+: the request byte; bit 0 is the mark (main+0xba77dc)
constexpr std::uint64_t kAutoSaveMgrOff = 0x158;       // mgr: u32; bit 2 or 3 and the gate refuses at once
constexpr std::uint64_t kAutoSaveCooldown = 0x15c;     // mgr: float; above 0 and the gate refuses (after a save)
constexpr std::uint64_t kAutoSaveRetryUs = 250'000;
// row 620: the gate's step 2 reads this game Bool (main+0x20fd90 on the GameDataMgr, disasm main+0xba733c..0xba734c):
// set, every path refuses. Earlier reports call it the autosave-off setting; not named here (not hashed against
// GameDataList). Read only.
constexpr std::uint32_t kAutoSaveOffBool = 0x7c138e1f;
constexpr std::uint64_t kTestAutoSaveUs = 30'000'000;
// The gate's step 4: the u16 at +0x50 of the game system's component 28 (the list the Navi manager is read from,
// coop_navi_override.h); with both bits of 0x48 set the gate refuses. Read for the log only.
constexpr std::uint64_t kSystemComponents = 0x1f0;       // system: -> its component list
constexpr std::uint64_t kComponentCount = 0x50;          // list: s32
constexpr std::uint64_t kComponentArray = 0x58;          // list: -> the component pointers
constexpr std::uint64_t kPlayerStateIndex = 28;
constexpr std::uint64_t kPlayerState = 0x50;             // component: u16

struct AutoSaveAsk {   // the calc thread's ask still open (RequestHostAutoSave only)
    CoopSave::SaveRequest kind = CoopSave::SaveRequest::none;
    std::uint64_t until_us = 0;
    std::uint64_t next_us = 0;
    unsigned refusals = 0;
    std::uint64_t start_us = 0;    // the ask's start (row 600/620: the extended window is start + kFreshSaveCapUs)
    bool extended = false;         // row 600/620: the round was told the game will save soon (NoteSaveTaken)
    float cooldown = 0.0f;         // row 583: the cooldown at the last refusal for it alone (0: none read yet)
    std::uint64_t cooldown_us = 0;
    bool said_left = false;        // build-trial-start-cooldown-0144: our own ask's "lasts about N s" logged
};
AutoSaveAsk g_autosave_ask;

// row 583: the gate's cooldown alone refuses (no off bit, the float above the gate's own FLT_EPSILON, movi
// 0x34000000 at main+0xba7420): its value, else 0. The game sets it after its own save and counts it down.
float AutoSaveCooldownOnly(std::uint64_t mgr) {
    std::uint32_t off = 0;
    float cooldown = 0.0f;
    g_api->read(mgr + kAutoSaveMgrOff, &off, sizeof off);
    g_api->read(mgr + kAutoSaveCooldown, &cooldown, sizeof cooldown);
    return (off & 0xc) == 0 && cooldown > std::numeric_limits<float>::epsilon() ? cooldown : 0.0f;
}

std::uint64_t AutoSaveNowUs() {
    return static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now().time_since_epoch())
            .count());
}

// The player state the gate's step 4 tests, in the log's words ("0x2ce8", or "unread"). No ')' in it: the problem
// report reads the refusal line up to the first one.
std::string AutoSavePlayerState() {
    const auto read64 = [](std::uint64_t at) {
        std::uint64_t v = 0;
        return at != 0 && g_api->read(at, &v, sizeof v) != 0 ? v : 0;
    };
    const std::uint64_t system = read64(read64(CoopRuntime::MainBase() + kGameSystemGot));
    const std::uint64_t list = system != 0 ? read64(system + kSystemComponents) : 0;
    std::int32_t count = 0;
    if (list == 0 || g_api->read(list + kComponentCount, &count, sizeof count) == 0 ||
        count <= static_cast<std::int32_t>(kPlayerStateIndex)) {
        return "unread";
    }
    const std::uint64_t array = read64(list + kComponentArray);
    const std::uint64_t component = array != 0 ? read64(array + kPlayerStateIndex * 8) : 0;
    std::uint16_t state = 0;
    if (component == 0 || g_api->read(component + kPlayerState, &state, sizeof state) == 0) return "unread";
    return fmt::format("{:#x}", state);
}

// The gate's inputs we can read (main+0xba72d0): which of its steps refused (save::Planner::refusal, in the gate's
// order), and the log's words for it. An unreadable Bool counts as 0 (row 620: then step 4, the player state).
coop::host::save::Planner::Refusal AutoSaveRefusalStep(std::uint64_t mgr, std::string* why) {
    std::uint32_t off = 0;
    float cooldown = 0.0f;
    g_api->read(mgr + kAutoSaveMgrOff, &off, sizeof off);
    g_api->read(mgr + kAutoSaveCooldown, &cooldown, sizeof cooldown);
    const bool bool_set = CoopHookshot::GameBoolNow(kAutoSaveOffBool) == 1;
    using Refusal = coop::host::save::Planner::Refusal;
    const auto step = coop::host::save::Planner::refusal(off, bool_set, cooldown);
    if (why != nullptr) {
        switch (step) {
        case Refusal::off_bits:
            *why = fmt::format("step 1, the manager's own off bits, +0x158 = {:#x}", off);
            break;
        case Refusal::off:
            *why = fmt::format("step 2, the game's autosave-off Bool {:#x} is set, +0x158 = {:#x}", kAutoSaveOffBool,
                               off);
            break;
        case Refusal::cooldown:
            *why = fmt::format("step 3, its cooldown after a save, +0x15c = {}", cooldown);
            break;
        case Refusal::player:
            *why = fmt::format("step 4, a player state it does not save in (a talk or a cutscene), +0x158 = {:#x}, "
                               "Bool {:#x} clear, no cooldown, player state {}",
                               off, kAutoSaveOffBool, AutoSavePlayerState());
            break;
        }
    }
    return step;
}

// second-join-save (A300): the autosave mark is looked at once a second, whoever asked (the game's own asks too). One
// that has stood 10 s is logged once with what holds it, and once more when it is used up. Read only (coop_save_hold.h).
constexpr std::uint64_t kHoldLookUs = 1'000'000;

CoopSaveHold::Seen ReadSaveHold(std::uint64_t mgr, bool with_link) {
    using namespace CoopSaveHold;
    const auto get = [](std::uint64_t at, auto& v) {
        std::remove_reference_t<decltype(v)> got{};
        if (at >= 0x100000 && g_api->read(at, &got, sizeof got) != 0) v = got;
    };
    const auto ptr = [&](std::uint64_t at) {
        std::uint64_t v = 0;
        get(at, v);
        return v;
    };
    const std::uint64_t base = CoopRuntime::MainBase();
    Seen s;
    if (const std::uint64_t state = ptr(mgr + kAutoSaveMgrState)) {
        get(state + kStatePhase, s.phase);
        get(state + kStateFlags, s.flags);
    }
    get(mgr + kMgrRun, s.run);
    get(mgr + kMgrSwitch, s.sw);
    if (const std::uint64_t a = ptr(ptr(base + kEventMgrA))) {
        get(a + kEventRunning, s.event_a);
        // (which event: byte by byte, so a name near the end of its memory is read as far as it goes)
        if (const std::uint64_t name = ptr(a + kEventName)) {
            for (std::uint64_t i = 0; i < 48; ++i) {
                char c = 0;
                get(name + i, c);
                if (c < 0x20 || c > 0x7e) break;
                s.event_name += c;
            }
        }
    }
    if (const std::uint64_t b = ptr(base + kEventMgrB)) {
        get(b + kEventRunning, s.event_b);
        get(b + kEventBits, s.event_bits);
    }
    if (const std::uint64_t busy = ptr(ptr(base + kBusyGot))) get(busy + kBusyBits, s.busy);
    s.hold_bool = CoopHookshot::GameBoolNow(kHoldBool) == 1;
    // (OurLinkActor is the session's walk: with no session, which is when a Join asks, it knows no Link. So he is looked
    // for in the actor list, only for the one line of a hang; the list can change under a read: three tries.)
    std::uint64_t link = with_link ? CoopObjects::OurLinkActor().value_or(0) : 0;
    for (int i = 0; with_link && link == 0 && i < 3; ++i) {
        link = CoopObjects::FindOurLinkActor(g_system, base).value_or(0);
    }
    const std::uint64_t table = link != 0 ? ptr(link + CoopDbno::Body::addr::kActorComponents) : 0;
    const std::uint64_t work = table != 0 ? ptr(table + CoopDbno::Body::addr::kComponentWork) : 0;
    get(mgr + kMgrPlace, s.mgr_place);
    if (work != 0) {
        s.link = true;
        get(link + 0x31c, s.place);   // the actor's place, as main+0x60a540 reads it
        get(work + kWorkPlace, s.safe_place);
        get(work + kWorkFlags20 + 0x1, s.work21);
        get(work + kWorkFlags20 + 0xb, s.work2b);
        get(work + kWorkFlags20 + 0xc, s.work2c);
        get(work + kWorkState, s.state);
        get(work + kWorkTimer, s.timer);
        get(work + kWorkSafe, s.safe);
        get(work + kWorkBits1c, s.bits1c);
        get(work + kWorkLate, s.late);
        get(work + kWorkVerbBits, s.verb_bits);
        get(work + kWorkVerbPass, s.verb_pass);
        if (const std::uint64_t bsa = ptr(table + kTableBsa)) {
            if (const std::uint64_t action = ptr(bsa + kBsaAction)) {
                get(action + kActionVerb, s.verb);
                if (s.verb == kVerbNested) get(action + kActionVerbUnder, s.verb);
            }
        }
        std::uint64_t ground = table;
        for (const std::uint64_t step : kTableGround) ground = ptr(ground + step);
        if (ground != 0) {
            if (const std::uint64_t hit = ptr(ground + kGroundHit)) {
                get(hit + kHitBits, s.hit_bits);
                get(hit + kHitOn, s.hit_on);
                get(hit + kHitKind, s.hit_kind);
            }
            if (const std::uint64_t in = ptr(ground + kGroundWater)) {
                if (const std::uint64_t water = ptr(in + kWaterAt)) {
                    get(water + kWaterDepth, s.water);
                    get(water + kWaterKind, s.water_kind);
                }
            }
        }
    }
    return s;
}

// The AutoSaveMgr by reads alone, as main+0x6082c4 finds it (0: none yet).
std::uint64_t AutoSaveMgrByReads() {
    const auto ptr = [](std::uint64_t at) {
        std::uint64_t v = 0;
        return at >= 0x100000 && g_api->read(at, &v, sizeof v) != 0 ? v : 0;
    };
    const std::uint64_t system = ptr(ptr(CoopRuntime::MainBase() + kGameSystemGot));
    const std::uint64_t list = system != 0 ? ptr(system + CoopSaveHold::kSystemList) : 0;
    std::int32_t count = 0;
    if (list == 0 || g_api->read(list + CoopSaveHold::kListCount, &count, sizeof count) == 0 ||
        count <= static_cast<std::int32_t>(kAutoSaveMgrIndex)) {
        return 0;
    }
    const std::uint64_t items = ptr(list + CoopSaveHold::kListItems);
    return items != 0 ? ptr(items + kAutoSaveMgrIndex * 8) : 0;
}

void WatchAutoSave() {
    static CoopSaveHold::Watch watch;   // (the calc thread only)
    static std::uint64_t next_us = 0;
    const std::uint64_t now = AutoSaveNowUs();
    if (now < next_us) return;
    next_us = now + kHoldLookUs;
    const std::uint64_t mgr = AutoSaveMgrByReads();
    auto s = mgr != 0 ? ReadSaveHold(mgr, false) : CoopSaveHold::Seen{};
    const auto what = watch.Step(now, CoopSaveHold::Marked(s));
    if (what == CoopSaveHold::Watch::What::used) {
        LOG_INFO(Core, "coop: save: the held autosave ask is used up (phase {})", unsigned(s.phase));
    }
    if (what != CoopSaveHold::Watch::What::hung) return;
    s = ReadSaveHold(mgr, true);
    LOG_WARNING(Core, "coop: save: our game has held an autosave ask for {} s: {} (phase {}, flags {:#x}, mgr {:#x}/{:#x}, "
                      "event {:#x}/{:#x} '{}', bits {:#x}, busy {:#x}, Link safe {} +21 {:#x} +2b {:#x} +2c {:#x} +13d0 {:#x} "
                      "+1c34 {:#x} +1c44 {:#x} +15d4 {}, verb {} ({:#x}/{:#x}), floor {:#x}/{:#x} kind {:#x}, water {} kind {:#x}, at {:.1f} {:.1f} {:.1f}, safe at {:.1f} {:.1f} {:.1f}, given "
                      "{:.1f} {:.1f} {:.1f})",
                CoopSaveHold::kHungUs / 1'000'000, CoopSaveHold::HeldBy(s), unsigned(s.phase), unsigned(s.flags), s.run,
                s.sw, s.event_a, s.event_b, s.event_name, s.event_bits, s.busy, unsigned(s.safe), unsigned(s.work21),
                unsigned(s.work2b), s.work2c, s.state, s.bits1c, unsigned(s.late), s.timer, s.verb, unsigned(s.verb_bits),
                unsigned(s.verb_pass), unsigned(s.hit_bits), unsigned(s.hit_on), s.hit_kind, s.water, s.water_kind,
                s.place[0], s.place[1], s.place[2], s.safe_place[0], s.safe_place[1], s.safe_place[2], s.mgr_place[0], s.mgr_place[1],
                s.mgr_place[2]);
}

void RequestHostAutoSave(void* ctx) {
    WatchAutoSave();
    const auto request = CoopSave::TakeSaveRequest();
    if (request == CoopSave::SaveRequest::none && g_autosave_ask.kind == CoopSave::SaveRequest::none) return;
    const std::uint64_t now = AutoSaveNowUs();
    if (request != CoopSave::SaveRequest::none) {   // (a new ask: its own window; a guests' ask wins over a test's)
        if (g_autosave_ask.kind != CoopSave::SaveRequest::guests || request == CoopSave::SaveRequest::guests) {
            g_autosave_ask.kind = request;
        }
        g_autosave_ask.until_us =
            now + (g_autosave_ask.kind == CoopSave::SaveRequest::test ? kTestAutoSaveUs
                                                                       : coop::host::save::Planner::kFreshSaveUs);
        g_autosave_ask.next_us = now;
        g_autosave_ask.refusals = 0;
        g_autosave_ask.start_us = now;
        g_autosave_ask.extended = false;
    }
    if (now < g_autosave_ask.next_us) return;
    // (the test commands' `autosave`, rejoin-host-273-2: the same call; no guest waits for it)
    const bool test = g_autosave_ask.kind == CoopSave::SaveRequest::test;
    const bool first = g_autosave_ask.refusals == 0;
    const char* const without = test ? "the test's autosave is not asked" : "the guests get our last save on disk";
    const auto end = [&](const char* why) {
        if (why != nullptr) LOG_WARNING(Core, "coop: save: {}: {}", why, without);
        g_autosave_ask = AutoSaveAsk{};
    };
    if (now >= g_autosave_ask.until_us) {
        // build-trial-start-cooldown-0144: our own ask's window ended refused (a Trial Start asks again)
        if (test) CoopSave::NoteOwnAutoSave(CoopSave::OwnAutoSave::Gate::ended);
        return end("our game's own gate refused the autosave the whole window");
    }
    g_autosave_ask.next_us = now + kAutoSaveRetryUs;
    const std::uint64_t base = CoopRuntime::MainBase();
    const auto read64 = [](std::uint64_t at) {
        std::uint64_t v = 0;
        return g_api->read(at, &v, sizeof v) != 0 ? v : 0;
    };
    const auto marked = [](std::uint64_t state) {
        std::uint8_t v = 0;
        return g_api->read(state + kAutoSaveMark, &v, sizeof v) != 0 && (v & 1) != 0;
    };
    const std::uint64_t got = read64(base + kGameSystemGot);
    const std::uint64_t system = got != 0 ? read64(got) : 0;
    if (system == 0) return end("our game has no game system yet");
    HosCoopCall k{};
    k.function = base + kSystemComponent;
    k.x[0] = system;
    k.x[1] = kAutoSaveMgrIndex;
    std::uint64_t mgr = 0;
    bool got_mgr = false;
    {
        const CoopCallNote::InFlight note(CoopCallNote::kHostAutoSave, k.function, base, k.x[0], false);
        got_mgr = g_api->call(ctx, &k, &mgr) != 0;
    }
    const std::uint64_t state = got_mgr && mgr != 0 ? read64(mgr + kAutoSaveMgrState) : 0;
    if (state == 0) return end("our game's autosave manager is not there");
    const bool before = marked(state);
    k = HosCoopCall{};
    k.function = base + kRequestAutoSave;
    k.x[0] = mgr;
    k.x[1] = kAutoSaveKindEvent;
    k.x[2] = 0;
    std::uint64_t x0 = 0;
    bool called = false;
    {
        const CoopCallNote::InFlight note(CoopCallNote::kHostAutoSave, k.function, base, k.x[0], false);
        called = g_api->call(ctx, &k, &x0) != 0;
    }
    if (!called) {
        LOG_WARNING(Core, "coop: no game function at {:#x}", k.function);
        return end("the autosave call is not there");
    }
    if (first) {
        if (test) {
            LOG_INFO(Core, "coop: save: asked our game for its own autosave (an event's end request), for the test "
                           "commands' autosave: the game's own gate may refuse it");
        } else {
            LOG_INFO(Core, "coop: save: asked our game for its own autosave (an event's end request): the guests' "
                           "send waits for that save, at most {} s",
                     coop::host::save::Planner::kFreshSaveUs / 1'000'000);
        }
    }
    if (marked(state)) {
        LOG_INFO(Core, "coop: save: our game's gate took the autosave ask{} after {} refusals: it saves at its own "
                       "next step{}; player state {}",
                 before ? " (an earlier ask was still marked)" : "", g_autosave_ask.refusals,
                 test ? "" : fmt::format(" (the end of a talk or a cutscene): the guests wait for that save, at most {} s",
                                         coop::host::save::Planner::kFreshSaveCapUs / 1'000'000),
                 AutoSavePlayerState());
        // row 600/620: the round waits for that save past its first 6 s, up to the cap (guests' asks only)
        if (!test) CoopSave::NoteSaveTaken();
        if (test) CoopSave::NoteOwnAutoSave(CoopSave::OwnAutoSave::Gate::taken);
        return end(nullptr);
    }
    std::string why;
    const auto step = AutoSaveRefusalStep(mgr, &why);
    using Refusal = coop::host::save::Planner::Refusal;
    if (!test && step == Refusal::off) {
        // row 620, gate step 2: the game's own autosave-off Bool; it refuses for good, so waiting gives nothing
        LOG_INFO(Core, "coop: save: our game's gate refused the autosave ask ({}) after {} refusals: the guests get "
                       "our last save on disk at once",
                 why, g_autosave_ask.refusals);
        CoopSave::NoteSaveOff();
        return end(nullptr);
    }
    if (test && step == Refusal::off) {
        // build-trial-start-cooldown-0144: the same for our own ask (a Trial Start says so at once)
        LOG_INFO(Core, "coop: save: our game's gate refused the autosave ask ({}) after {} refusals: it refuses for "
                       "good, our own ask ends",
                 why, g_autosave_ask.refusals);
        CoopSave::NoteOwnAutoSave(CoopSave::OwnAutoSave::Gate::off);
        return end(nullptr);
    }
    if (!test && step == Refusal::player && !g_autosave_ask.extended) {
        // row 600/620, gate step 4 alone: it lasts while the event lasts, then the gate takes the ask. The ask goes
        // on every kAutoSaveRetryUs up to the cap, and the round waits as long (the same note as "took").
        g_autosave_ask.extended = true;
        g_autosave_ask.until_us = g_autosave_ask.start_us + coop::host::save::Planner::kFreshSaveCapUs;
        CoopSave::NoteSaveTaken();
        if (g_autosave_ask.refusals != 0) {
            LOG_INFO(Core, "coop: save: our game's gate refuses the autosave ask for its player state alone ({}): "
                           "asked again every {} ms, the guests wait at most {} s",
                     why, kAutoSaveRetryUs / 1000, coop::host::save::Planner::kFreshSaveCapUs / 1'000'000);
        }
    }
    if (g_autosave_ask.refusals++ == 0) {
        LOG_INFO(Core, "coop: save: our game's gate refused the autosave ask ({}): asked again every {} ms for {} s",
                 why, kAutoSaveRetryUs / 1000, (g_autosave_ask.until_us - now) / 1'000'000);
    }
    // row 583: refused for its cooldown after a save alone. Two reads give how fast the game counts it down (its
    // unit is not known here); when it outlasts the window, the game will not save in it: the guests get the save
    // that started the cooldown at once (save::Planner::end_round_cooldown) instead of waiting the window out.
    // build-trial-start-cooldown-0144: our own ask (a Trial Start) is told the step and how long the cooldown lasts
    // (CoopSave::OwnAutoSaveWait); it does not count while the game's pause menu is up (rca-trial-no-enemies-0144).
    const float cooldown = AutoSaveCooldownOnly(mgr);
    std::optional<std::uint64_t> left;
    if (cooldown > 0.0f && g_autosave_ask.cooldown > 0.0f) {
        left = coop::host::save::Planner::cooldown_left_us(g_autosave_ask.cooldown, g_autosave_ask.cooldown_us,
                                                           cooldown, now);
    }
    if (test) {
        using Gate = CoopSave::OwnAutoSave::Gate;
        CoopSave::NoteOwnAutoSave(step == Refusal::cooldown ? Gate::cooldown : Gate::other, left);
        if (left && !std::exchange(g_autosave_ask.said_left, true)) {
            LOG_INFO(Core, "coop: save: our game's autosave cooldown after its own save ({}) lasts about {} s more: "
                           "our own ask waits for it",
                     cooldown, *left / 1'000'000);
        }
    }
    if (cooldown <= 0.0f) {
        g_autosave_ask.cooldown = 0.0f;
        return;
    }
    if (!test) {
        if (left && *left > g_autosave_ask.until_us - now) {
            LOG_INFO(Core, "coop: save: our game's autosave cooldown after its own save ({}) lasts about {} s more, "
                           "past the {} s wait: the guests get that save on disk at once",
                     cooldown, *left / 1'000'000, (g_autosave_ask.until_us - now) / 1'000'000);
            CoopSave::EndSaveRoundCooldown();
            return end(nullptr);
        }
    }
    g_autosave_ask.cooldown = cooldown;
    g_autosave_ask.cooldown_us = now;
}

}  // namespace

namespace CoopRuntime {
bool Running() {
    return g_api != nullptr;
}
std::uint64_t MainBase() {
    return g_api != nullptr ? g_api->main_base : 0;
}
const std::string& MainBuildHex() {
    return g_build;
}
std::filesystem::path GameDir() {
    if (g_api == nullptr || g_api->game_dir == nullptr) {
        return std::filesystem::path(".");
    }
    // UTF-8 from the bridge: a folder name outside the ANSI code page stays whole.
    const std::string dir = g_api->game_dir;
    return std::filesystem::path(std::u8string(dir.begin(), dir.end()));
}
bool Valid(std::uint64_t address, std::size_t size) {
    // The bridge checks a whole range before it copies: one byte at each end
    // says whether the range is mapped (Hookshot's guest memory has no holes
    // inside a mapped range the hook reads).
    std::uint8_t b = 0;
    return g_api != nullptr && size != 0 && address + size > address && g_api->read(address, &b, 1) != 0 &&
           g_api->read(address + size - 1, &b, 1) != 0;
}
bool Read(std::uint64_t address, void* out, std::size_t size) {
    return g_api != nullptr && g_api->read(address, out, size) != 0;
}
bool Write(std::uint64_t address, const void* in, std::size_t size) {
    return g_api != nullptr && g_api->write(address, in, size) != 0;
}
bool Cas32(std::uint64_t address, std::uint32_t expected, std::uint32_t desired, std::uint32_t& seen) {
    return g_api != nullptr && g_api->cas32(address, expected, desired, &seen) != 0;
}
void Log(const std::string& line) {
    if (g_api != nullptr && g_api->log != nullptr) {
        // log-quiet phase 2 (coop_log_quiet.h): dev lines and repeated summaries go out as "debug: ", which a
        // release game holds back (patch coop-log-quiet) and HOS_LOG_ALL=1 writes. Every line starts with "coop: "
        // (CoopFamily: the crash report's filter skips it) and the gate is never destroyed (a late line at exit).
        const std::string out = CoopLogQuiet::Out(line, static_cast<std::int64_t>(SteadyMs()));
        g_api->log(out.c_str());
    }
}
bool PadButtons(std::uint64_t& out) {
    if (!CoopHookshot::HasPadButtons(g_api)) {
        return false;
    }
    out = g_api->pad_buttons();
    return true;
}
}  // namespace CoopRuntime

// The emulator-only parts of the hook, as Hookshot has them.
namespace CoopSvc {
std::string Refusal() {
    return {};  // nothing to refuse: Hookshot applies no exefs patches (its host/mods.c)
}
}  // namespace CoopSvc

namespace CoopHookshot {

// Host and Join from the game's menu (hos_coop_host.h, coop_host_menu.h).
// Steam ways (design-direct-connection-0144): the Steam helper beside a join that is not a Steam code join, from the
// menu or at the game's start (never our own server's first player, a Steam code guest, solo or local co-op; none with
// Use Steam not on: steam-opt-in-0151). Public and official games too (design-direct-connection-0144 Addendum 0151).
std::mutex g_steam_way_mutex;
std::unique_ptr<CoopSteamLink::Way> g_steam_way;

void StartSteamWay() {
    std::string program = CoopSteamLink::HelperFile();
    if (program.empty()) {
        LOG_INFO(Core, "coop: net: Steam way: off (no Steam link, or Use Steam is not on)");
        return;
    }
    CoopSteamLink::WayHooks hooks;
    hooks.here = [](std::uint64_t member) { CoopHook::SetSteamHere(member); };
    hooks.host = [] { return CoopHook::TakeSteamHost(); };
    hooks.way = [](std::uint16_t game_port, std::uint16_t link_port) { CoopHook::SetSteamWay(game_port, link_port); };
    hooks.link = [](std::uint16_t link_port) { CoopHook::SetSteamLinkPort(link_port); };
    hooks.log = [](const std::string& line) { LOG_INFO(Core, "{}", line); };
    auto way = std::make_unique<CoopSteamLink::Way>(std::move(program), coop::protocol::kProtocolVersion, std::move(hooks));
    way->Start();
    std::lock_guard lock(g_steam_way_mutex);
    g_steam_way = std::move(way);
}

bool LocalCoopSeat() {
    return CoopLocalStart::LocalSeat(std::getenv(CoopLocalStart::kProfileEnv));   // (player 2-9 of this PC's session)
}

void StopSteamWay() {
    std::unique_ptr<CoopSteamLink::Way> way;
    {
        std::lock_guard lock(g_steam_way_mutex);
        way = std::move(g_steam_way);
    }
    way.reset();   // (QUIT, its thread joined: before the client ends, never under CoopHook's lock)
}

CoopHostMenu::Menu& HostMenu() {
    static CoopHostMenu::Menu menu([] {
        CoopHostMenu::Hooks h;
        h.connect = [](const CoopHostMenu::Target& t) {
            const auto ini = CoopFiles::CoopIni();
            std::vector<std::string> errors;
            CoopHook::Settings s = CoopHook::LoadSettings(ini, errors);  // the colour, as the player set it
            s.server = t.server;
            s.port = t.port;
            s.name = t.name;
            s.password = t.password;
            s.hosting = t.own;   // (seed gate: our own server's first player waits for no hash)
            s.steam_link_port = t.steam_link_port;   // (Steam guest links, design-steam-relay-0144 phase 5)
            s.first_way = t.first_way;
            StopSteamWay();
            const bool ok = CoopHook::Begin(std::move(s));
            if (ok && !t.own && !t.by_steam && !LocalCoopSeat()) {   // (Steam ways)
                if (CoopSteamLink::WayForGame(CoopSteamLink::SteamChoice())) {
                    StartSteamWay();
                } else {
                    LOG_INFO(Core, "coop: net: Steam way: off (Use Steam is not on)");
                }
            }
            return ok;
        };
        h.disconnect = [] {
            StopSteamWay();
            CoopHook::End();
            CoopLobby::Forget();  // the Lobby tab shows nobody once co-op is left (lobby-state-b)
        };
        h.client_id = [] { return CoopTitle::ClientId(); };
        h.password_changed = [](const std::string& password) { CoopHook::SetJoinPassword(password); };
        h.steam_helper = [] { return CoopSteamLink::HelperFile(); };   // (design-steam-relay-0144)
        h.log = [](const std::string& line) { LOG_INFO(Core, "{}", line); };
        h.warn = [](const std::string& line) { LOG_WARNING(Core, "{}", line); };
        h.default_name = [] {
            const auto ini = CoopFiles::CoopIni();
            std::vector<std::string> errors;
            return CoopHook::LoadSettings(ini, errors).name;
        };
        return h;
    }());
    return menu;
}

static void UiHeapLog(bool at_load);   // (defined below: the screens' heap lines; Trial of Courage asks one)

namespace {

// F6 and F7 (CoopDraw::Keys), only while one of this process's windows has
// the keyboard. On Linux through the table's key_down (the SDL window's
// keys, none while it does not have the keyboard).
bool KeyDown(int vk) {
#ifdef _WIN32
    DWORD pid = 0;
    const HWND front = GetForegroundWindow();
    if (front == nullptr || (GetWindowThreadProcessId(front, &pid), pid) != GetCurrentProcessId()) {
        return false;
    }
    return (GetAsyncKeyState(vk) & 0x8000) != 0;
#else
    return HasKeyDown(g_api) && g_api->key_down(static_cast<std::uint32_t>(vk)) != 0;
#endif
}

std::mutex g_keys_mutex;
CoopDraw::Keys g_keys;

// The chat box (coop_chatbox.h): the window's thread types, the game's input
// thread asks whether it has the keyboard, the render thread draws it.
std::mutex g_box_mutex;
CoopChatBox::Box g_box;
static_assert(CoopChatBox::kScrollPage == static_cast<int>(CoopChatLog::kRows) - 1,
              "a chat box page is the box's rows but one");
// Row 341: after each key or character the box took, whether it is open with text in it goes to the session
// (CoopHook::SetTyping -> PLAYER_STATUS typing): the others show a typing mark over us. Under g_box_mutex.
// design-chat-global-private-0143 P3: only while typing to everyone (never for a private line).
struct TypingSaid {
    ~TypingSaid() { CoopHook::SetTyping(g_box.TypingToAll()); }
};
// design-chat-global-private-0143 P3, the FLAG RULE's state for the key thread (NativeStep sets both each frame): the
// chat log carries the chat (LICHII_COOP_CHAT_LOG=1 and CoopChat_00 found: Tab / Up / Down work in the box), and the
// game's own talk window or game over is up (the box cannot show its typing line over it: hidden, T is the game's).
std::atomic<bool> g_chat_log_mode{false};
std::atomic<bool> g_chat_log_cover{false};
#ifdef _WIN32
// Only the ANSI window (FromCodePage's _WIN32 half) gets code-page bytes; on Linux SDL hands whole code points, so the
// lead byte would be unused there (gcc -Wall -Werror: unused-variable).
unsigned g_box_lead = 0;  // a double-byte code page's lead byte, waiting for its second
#endif
bool g_box_key_set = false;  // the open key was taken from LICHII_COOP_CHAT_KEY
// The tab's new open key (SetChatKey), taken by the next key press under g_box_mutex. Not a lock: the tab calls in
// holding CoopPause's own mutex, and TypeChar takes that one while it holds g_box_mutex (one lock order only).
constexpr std::uint64_t kNoChatKey = ~std::uint64_t{0};
std::atomic<std::uint64_t> g_box_key_next{kNoChatKey};

std::uint32_t HistoryKey();   // (below: the chat history key, H)
// A chat key that is the history key too opens the chat box (it takes the key first): said once in the log
// (review-c123-25 nit 4).
void WarnSameAsHistoryKey(std::uint32_t chat_key) {
    if (chat_key != 0 && chat_key == HistoryKey()) {
        LOG_WARNING(Core, "coop: the chat key is the chat history key too: it opens the chat box (LICHII_COOP_HISTORY_KEY sets another)");
    }
}
// (under g_box_mutex) "" = T, the box's own default.
void UseChatKey(const std::string& v) {
    if (v.empty()) {
        return;
    }
    if (const auto k = CoopChatBox::ParseOpenKey(v)) {
        g_box.SetOpenKey(*k);
        LOG_INFO(Core, "coop: chat box key: {}", *k == 0 ? std::string("off") : v);
        WarnSameAsHistoryKey(*k);
    } else {
        LOG_WARNING(Core, "coop: LICHII_COOP_CHAT_KEY={} is not a letter, a digit, F1 to F12 or off; T opens the chat box", v);
    }
}
// The item cheats panel (coop_cheats_panel.h), under the same mutex.
CoopCheatsPanel::Panel g_cheats;

// The game look (coop_draw.h Look): the HUD pack's font and heart pictures,
// loaded through hos_coop_draw2's font and image calls on the render thread
// the first time it draws. Off for good when there is no pack, a file will
// not load, or Hookshot is older (it calls hos_coop_draw only).
enum : int { kLookNotYet = 0, kLookOn = 1, kLookOff = 2 };
std::atomic<int> g_look_state{kLookNotYet};
CoopDraw::Look g_look;  // the render thread's

std::string Utf8(const std::filesystem::path& p) {
    const auto u = p.u8string();
    return std::string(u.begin(), u.end());
}

void LoadLook(const HosCoopDraw& d) {
    const auto dir = CoopHud::Folder();  // it logs why not
    if (!dir) {
        g_look_state = kLookOff;
        return;
    }
    CoopDraw::Look l;
    l.regular = d.font(d.user, Utf8(*dir / "font-regular.otf").c_str());
    if (std::ifstream f(*dir / "font-regular.otf", std::ios::binary); f) {   // its metrics: the title prompt's words centred on its button
        l.regular_metrics = CoopDraw::MetricsOf({std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()});
    }
    l.medium = d.font(d.user, Utf8(*dir / "font-medium.otf").c_str());
    if (l.medium == 0) {
        l.medium = l.regular;
    }
    std::string missing = l.regular == 0 ? "font-regular.otf" : "";
    for (int q = 0; q < 5; ++q) {
        const std::string name = "heart-" + std::to_string(q) + ".png";
        const auto img = CoopPng::Load(*dir / name);
        l.hearts[q] = img ? d.image(d.user, img->width, img->height, img->rgba.data()) : 0;
        if (l.hearts[q] == 0 && missing.empty()) {
            missing = name;
        }
    }
    if (!l.On()) {
        LOG_WARNING(Core, "coop: hud: {} in {} could not be loaded; plain look", missing, dir->string());
        g_look_state = kLookOff;
        return;
    }
    // The game's map arrow, which Hookshot turns to each player's facing (optional: a pack made before it has none,
    // a Hookshot without draw_image_turned cannot turn it; the maps then show names only, said once here).
    std::string arrow_why;
    if (d.draw_image_turned == nullptr) {
        arrow_why = "this Hookshot cannot turn pictures (no hos_coop_draw3: build it again with our patch)";
    } else {
        const auto rim = CoopPng::Load(*dir / "map-arrow.png");
        const auto fill = CoopPng::Load(*dir / "map-arrow-fill.png");
        if (!rim || !fill) {
            arrow_why = std::string(!rim ? "map-arrow.png" : "map-arrow-fill.png") + " missing in the pack";
        } else {
            l.map_arrow = d.image(d.user, rim->width, rim->height, rim->rgba.data());
            l.map_arrow_fill = d.image(d.user, fill->width, fill->height, fill->rgba.data());
            if (!l.MapArrows()) {   // (Hookshot keeps at most 64 pictures: coop_draw.h Look::kPictures)
                arrow_why = "map-arrow pictures not taken by Hookshot";
                l.map_arrow = l.map_arrow_fill = 0;
            }
        }
    }
    if (l.MapArrows()) {
        LOG_INFO(Core, "coop: hud: game look on Hookshot: the game font, heart pictures and map arrows loaded");
    } else {
        LOG_INFO(Core, "coop: hud: game look on Hookshot: the game font and heart pictures loaded; no map arrows ({}): "
                       "names only on the maps", arrow_why);
    }
    g_look = l;
    g_look_state = kLookOn;
}

// The game look may be used: not known to be off, and the pack is there.
bool LookPossible() {
    return g_look_state.load() != kLookOff && CoopHud::Folder().has_value();
}

std::vector<CoopCheatsPanel::Row> CheatRows() {
    static const std::vector<std::string> items = CoopCheats::Items();
    return CoopCheatsPanel::Rows(g_cheats.filter(), items);
}

// The flag Enter or a click chose, given (under g_box_mutex).
void GiveChosen(const std::vector<CoopCheatsPanel::Row>& rows) {
    if (const auto i = g_cheats.TakeGive(); i && *i < rows.size()) {
        CoopCheats::Give(rows[*i].flag);
        LOG_INFO(Core, "coop: cheats: give {}", rows[*i].flag);
    }
}

// The picture's size at the last draw: where the mouse is on it.
std::atomic<float> g_drawn_w{0.0f};
std::atomic<float> g_drawn_h{0.0f};

bool AsyncDown(int vk) {
#ifdef _WIN32
    return (GetAsyncKeyState(vk) & 0x8000) != 0;
#else
    return HasKeyDown(g_api) && g_api->key_down(static_cast<std::uint32_t>(vk)) != 0;
#endif
}

// A WM_CHAR byte of the ANSI window as Unicode; 0 while a lead byte waits.
// On Linux the window hands code points already (SDL's typed text).
std::uint32_t FromCodePage(unsigned byte) {
#ifdef _WIN32
    char b[2];
    int n = 0;
    if (g_box_lead != 0) {
        b[n++] = static_cast<char>(g_box_lead);
        g_box_lead = 0;
    } else if (byte >= 0x80 && IsDBCSLeadByte(static_cast<BYTE>(byte))) {
        g_box_lead = byte;
        return 0;
    }
    b[n++] = static_cast<char>(byte);
    wchar_t w[2] = {};
    if (MultiByteToWideChar(CP_ACP, 0, b, n, w, 2) != 1) {
        return 0xFFFD;
    }
    return w[0];
#else
    return byte <= 0x10FFFF && (byte < 0xD800 || byte > 0xDFFF) ? byte : 0xFFFD;
#endif
}

// The players on the map (SetMapOptions): on unless the settings say off
// (0, no, off, false: as coop-options.ini is read, CoopTitleMenu::Options).
bool EnvOff(const char* name) {
    std::string v = Env(name);
    std::transform(v.begin(), v.end(), v.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return v == "0" || v == "no" || v == "off" || v == "false";
}
std::atomic<bool> g_map_players{!EnvOff("LICHII_COOP_MAP")};
std::atomic<bool> g_map_names{!EnvOff("LICHII_COOP_MAP_NAMES")};

// The players on the maps (CoopDraw::MapShown), or null: the setting is
// off, our place is not known or has no map (coop_maps.txt), nobody else is
// there, or our own cutscene runs (the game hides its HUD). The minimap needs
// the game's camera (we play), no game menu in front (patch 0018) and the
// game's own minimap panes placed (CoopMapPage::Minimap: where the game draws
// no minimap, nothing); the Map page's picture is CoopMapPage's. With
// LICHII_COOP_MAP_SELF=1 (tests) our own Link is marked too, as player 0, to
// hold against the game's own arrow. The present's thread only: the view, the
// players and their names keep their room between presents.
const CoopDraw::MapShown* MapScene(bool camera, std::uint8_t self) {
    static CoopHook::MapView view;
    static CoopDraw::MapShown m;
    static std::optional<int> page_open_floor;   // the game's floor when the Map page came up
    static const bool mark_self = Env("LICHII_COOP_MAP_SELF") == "1";
    if (!g_map_players.load() || !CoopHook::CurrentMapView(view) || view.event || (view.others.empty() && !mark_self)) {
        page_open_floor.reset();
        return nullptr;
    }
    const auto* capture = CoopMaps::Maps().find(view.scene);
    if (capture == nullptr) {
        page_open_floor.reset();
        return nullptr;
    }
    const auto menu = CoopMapPage::MenuState();
    // (tabs-overhaul-01110 (c): not over our - tabs, where the - menu still counts the Map as its page)
    const auto page = CoopPauseTab::OwnMinusPageShown() ? std::nullopt : CoopMapPage::Shown(capture->dungeon);
    m.minimap.reset();
    // (row 199: also while the pause menu's tab strip is up, any page: patch 0018's menu_open is a screen that had the
    // mouse, which a mod's page such as Character Select's never has, so the marks drew over it. The Map page: m.page)
    if (camera && !(menu && menu->menu_open) && !CoopPauseTab::GameMenuUp()) {
        m.minimap = CoopMapPage::Minimap(capture->dungeon);
    }
    m.minimap_floor = coop::overlay::map::floor_of(*capture, view.self[1]);
    m.page.reset();
    m.page_floor = coop::overlay::map::floor_of(*capture, view.self[1]);
    if (page) {
        m.page = page->box;
        // The page opens on our floor; each floor up (the game's count) is one less in floor_of's.
        if (page->floors > 0) {
            if (!page_open_floor) page_open_floor = page->floor;
            m.page_floor += *page_open_floor - page->floor;
        }
    } else {
        page_open_floor.reset();
    }
    if (!m.minimap && !m.page) {
        return nullptr;
    }
    m.scene.assign(view.scene);
    m.self = view.self;
    m.capture = capture;
    const bool names = g_map_names.load();
    m.players.resize(view.others.size() + (mark_self ? 1 : 0));
    m.names.resize(names ? m.players.size() : 0);
    for (std::size_t i = 0; i < view.others.size(); ++i) {
        const auto& o = view.others[i];
        auto& p = m.players[i];
        p.number = o.number;
        p.position = o.position;
        p.rotation = o.rotation;
        if (o.scene) {
            if (!p.scene) p.scene.emplace();
            p.scene->assign(*o.scene);
        } else {
            p.scene.reset();
        }
        p.fade = CoopHvSideGame::MapShown(o.number) ? o.fade : 0.0f;   // (Heroes vs Villains: a hidden Villain)
        p.rgb = TagTunicColour(o.number, self);   // (row 387: the names on the maps in the tunic's colour too)
        if (names) {
            if (o.name.empty()) {
                m.names[i] = "P" + std::to_string(o.number);
            } else {
                m.names[i].assign(o.name);
            }
        }
    }
    if (mark_self) {  // (white, no facing: a dot where we place our own Link)
        auto& p = m.players.back();
        p.number = 0;
        p.position = view.self;
        p.rotation.reset();
        p.scene.emplace(view.scene);
        p.fade = 1.0f;
        p.rgb = 0xFFFFFF;
        if (names) m.names.back() = "self";
        static auto next_log = std::chrono::steady_clock::time_point{};
        const auto now = std::chrono::steady_clock::now();
        if (m.minimap && now >= next_log) {  // (where our code puts our own Link, in the layout's units)
            next_log = now + std::chrono::seconds(5);
            static std::vector<coop::overlay::map::Icon> one;
            coop::overlay::map::minimap_icons(*m.minimap, *capture, m.minimap_floor, {p}, one);
            LOG_INFO(Core, "coop: map: self in {} at {:.1f} {:.1f} {:.1f}: on the minimap {} (alpha {:.2f})", view.scene,
                     p.position[0], p.position[1], p.position[2],
                     one.empty() ? std::string("nowhere") : fmt::format("{:.0f} {:.0f}{}", one[0].x, one[0].y,
                                                                         one[0].clamped ? " (held at the edge)" : ""),
                     m.minimap->alpha);
        }
    }
    return &m;
}

// ---- Chat as the game's own UI (coop_native_ui.h, docs/native-ui.md), on the game's thread at the frame hook: the
// chat lines, notices, the typed line and the held line (down but not out) all on the game's banner (SimpleInfo_00,
// its frame and font). Nothing of it is drawn. LICHII_COOP_NATIVE_UI=0, or a game that gives no memory for
// the texts: the drawn lines and box of before (text only, no box behind them).
class NativeGame final : public CoopNativeUi::Game {
public:
    explicit NativeGame(void* ctx) : ctx_(ctx) {}
    bool Read(std::uint64_t a, void* out, std::size_t n) override { return CoopRuntime::Read(a, out, n); }
    bool Write(std::uint64_t a, const void* in, std::size_t n) override { return CoopRuntime::Write(a, in, n); }
    std::optional<std::uint64_t> Call(std::uint64_t f, const std::array<std::uint64_t, 5>& x) override {
        HosCoopCall k{};
        k.function = f;
        for (std::size_t i = 0; i < x.size(); ++i) k.x[i] = x[i];
        std::uint64_t x0 = 0;
        if (g_api == nullptr || g_api->call(ctx_, &k, &x0) == 0) return std::nullopt;
        return x0;
    }
    std::optional<std::uint64_t> CallWide(std::uint64_t f, const std::array<std::uint64_t, 8>& x) override {
        HosCoopCall k{};
        k.function = f;
        for (std::size_t i = 0; i < x.size(); ++i) k.x[i] = x[i];
        std::uint64_t x0 = 0;
        if (g_api == nullptr || g_api->call(ctx_, &k, &x0) == 0) return std::nullopt;
        return x0;
    }
    std::optional<std::uint64_t> CallFloat(std::uint64_t f, std::uint64_t x0, float s0) override {   // (as PartyGame's)
        HosCoopCall k{};
        k.function = f;
        k.x[0] = x0;
        k.s0 = s0;
        std::uint64_t r = 0;
        if (g_api == nullptr || g_api->call(ctx_, &k, &r) == 0) return std::nullopt;
        return r;
    }
    std::uint64_t Main() const override { return CoopRuntime::MainBase(); }

private:
    void* ctx_;
};

struct Native {
    enum class Block { kNone, kFailed, kHave } block = Block::kNone;
    CoopNativeUi::TextRing ring;
    CoopNativeUi::ChatFeed feed;
    CoopNativeUi::Banner banner;
    // chat-box-340: chat lines in the game's talk window layout (CoopTalk_00) once it is found; notices stay on the
    // banner. No CoopTalk_00 (an older pack, a mod's): every line on the banner as before.
    CoopNativeUi::ChatFeed talk_feed{true};
    CoopNativeUi::TalkWindow talk;
    std::optional<CoopNativeUi::Shown> talk_page;   // the chat page the window shows (not the typed line)
    bool talk_found = false, said_no_talk = false, talk_blocked = false;
    std::uint64_t talk_failed_ms = 0;
    // fix-charsel-tab-crash-2-0144: the pack's CoopTalk_00 row is no longer Resident (its 1293 KB screen heap sat in the
    // fixed StaticScreenHeap from boot on and left Character Select's CharacterMenu_00 too small a top block: the
    // layout build's NULL write at 0x80790acc). The window is made through the game's own make when a line is due and
    // nothing blocks it, kept kTalkLingerMs after its last use and unloaded at once when a menu, event or talk blocks
    // it, so it never holds the heap while the pause menu (and the Characters page) is up. An older pack's Resident
    // CoopTalk_00 is found as before (talk_on_demand false).
    CoopRogueScreens::Lifetime talk_life{"CoopTalk_00", "T_Message_00"};
    bool talk_on_demand = false, talk_probe_done = false;
    std::uint64_t talk_used_ms = 0;
    // (review-0144-lr: a probe make that fails is tried again, kTalkProbeTries in all kTalkProbeGapMs apart, so one
    // transient miss, no screen manager yet or a load in the make's 3 s, does not leave chat on the banner all run)
    unsigned talk_probe_tries = 0;
    std::uint64_t talk_probe_again_ms = 0;
    static constexpr unsigned kTalkProbeTries = 3;
    static constexpr std::uint64_t kTalkProbeGapMs = 5000;
    static constexpr std::uint64_t kTalkLingerMs = 10000;   // (kept made this long after its last line: no make per line)
    std::size_t missed = 0;   // chat lines that waited through a cutscene / talk / menu and went to the history only
    bool typing = false;          // the typed line is on the game's banner (or the chat window: typing_window)
    bool typing_window = false;
    std::string typed;            // what it shows
    std::uint64_t typed_ms = 0;
    std::uint64_t failed_ms = 0;  // the banner was not free: tried again a second later
    bool said_wait = false;
    // design-chat-global-private-0143: chat lines as rows in the bottom left (CoopChat_00, coop_chat_log.h) while the
    // screen is found in a session (ON by default from P5; LICHII_COOP_CHAT_LOG=0 off); else 0.14.2's path (FLAG RULE).
    CoopChatLog::Intake chat_in;
    CoopChatLog::Log chat_log;
    bool chat_found = false, said_no_chat = false;
    // P4: the open box's scroll place and the read view (H); the box's state last frame (opened: back to the newest).
    CoopChatLog::View chat_view;
    int chat_box_scroll = 0;   // CoopChatBox scroll() last frame (after the write-back: the view's clamped place)
    struct BoxSaid {   // fix-chat-scroll-0144: the 'chat log:' scroll lines, at most one of each per open of the box
        bool open = false, scrolled = false, nothing = false;
    } chat_box_said;
};
Native g_native;                             // the game's thread only
// chat-box-340: the history key (H; LICHII_COOP_HISTORY_KEY: a letter, a digit, F1 to F12 or off, as the chat key):
// the last kReplay chat lines again in the chat window. Read once; the key press asks, NativeStep shows.
constexpr std::size_t kReplay = 3;
std::atomic<bool> g_replay_ask{false};
std::uint32_t HistoryKey() {
    static const std::uint32_t key = [] {
        const std::string v = Env("LICHII_COOP_HISTORY_KEY");
        if (v.empty()) return std::uint32_t{'H'};
        if (const auto k = CoopChatBox::ParseOpenKey(v)) {
            LOG_INFO(Core, "coop: chat history key: {}", *k == 0 ? std::string("off") : v);
            return *k;
        }
        LOG_WARNING(Core, "coop: LICHII_COOP_HISTORY_KEY={} is not a letter, a digit, F1 to F12 or off; H stays", v);
        return std::uint32_t{'H'};
    }();
    return key;
}
// The key's name as the unread notice says it ("H", "F5").
std::string HistoryKeyName() {
    const std::uint32_t k = HistoryKey();
    if (k >= 0x70 && k <= 0x7B) return "F" + std::to_string(k - 0x70 + 1);
    return std::string(1, static_cast<char>(k));
}
std::atomic<bool> g_native_chat{false};      // the game's windows carry the chat: nothing of it drawn (DrawScene)

bool NativeOn() {
    static const bool on = Env("LICHII_COOP_NATIVE_UI") != "0";
    return on;
}

// The other players' hearts on the game's own HUD (coop_party_hud.h). DrawScene (the present's thread) makes the
// blocks; NativeStep (the game's thread) sets the game's heart parts from them. While the game's HUD shows them,
// DrawScene draws no blocks of its own, so nothing shows twice.
class PartyGame final : public CoopPartyHud::Game {
public:
    PartyGame(NativeGame& game, void* ctx) : game_(game), ctx_(ctx) {}
    bool Read(std::uint64_t a, void* out, std::size_t n) override { return game_.Read(a, out, n); }
    bool Write(std::uint64_t a, const void* in, std::size_t n) override { return game_.Write(a, in, n); }
    std::optional<std::uint64_t> Call(std::uint64_t f, const std::array<std::uint64_t, 5>& x) override {
        return game_.Call(f, x);
    }
    std::uint64_t Main() const override { return game_.Main(); }
    std::optional<std::uint64_t> CallFloat(std::uint64_t f, std::uint64_t x0, float s0) override {
        HosCoopCall k{};
        k.function = f;
        k.x[0] = x0;
        k.s0 = s0;
        std::uint64_t r = 0;
        if (g_api == nullptr || g_api->call(ctx_, &k, &r) == 0) return std::nullopt;
        return r;
    }

private:
    NativeGame& game_;
    void* ctx_;
};

struct PartyShared {
    std::mutex mutex;
    std::vector<CoopPartyHud::Block> blocks;   // DrawScene's last
    std::optional<double> game_hud_bottom;
    std::string own;                           // our own line ("You" + voice words), "" none
    bool game_menu_up = false;
    std::uint64_t ms = 0;                      // when DrawScene left them (SteadyMs)
    std::uint64_t present = 0;                 // and at which present (CoopFresh::Presents)
};
PartyShared g_party;
std::atomic<bool> g_party_native{false};     // the game's HUD showed the blocks last frame (Hud::Step true)
// design-enemy-health-display: our Z-target's hearts, from EnemyHpFrame (the game's frame site) to PartyStep, and back
// whether the HUD had no enemy hearts' parts for them. Phase 3: only with Settings > Map > Enemy hearts on
// (LICHII_COOP_ENEMY_HEARTS=1 in coop-options.ini, read at the module's start; SetEnemyHearts at once); off, the
// default, neither side touches it (no read, no call: the game as before).
std::atomic<bool> g_enemy_hearts_on{false};
std::atomic<bool> g_chat_background{false};   // Settings > You > Chat background (LICHII_COOP_CHAT_BACKGROUND, SetChatBackground)
std::atomic<bool> g_party_bars{false};   // Settings > Map > Party health: Bar (LICHII_COOP_PARTY_BAR, SetPartyBar)
std::atomic<std::uint32_t> g_enemy_hearts_turns{0};   // (each turn on: EnemyHpFrame starts from nothing)
bool EnemyHeartsOn() { return g_enemy_hearts_on.load(std::memory_order_relaxed); }
struct EnemyHearts {
    std::mutex mutex;
    std::optional<CoopPartyHud::Foe> foe;
    bool no_part = false;
};
EnemyHearts g_enemy_hearts;

bool PartyTest() {
    static const bool on = EnvOn("COOP_TEST_PARTY_HUD");   // scenario hs-party-hud: four made-up players
    return on;
}

// party-hud-crash-c126 probe (LICHII_COOP_PARTY_HUD_PROBE=1, off by default): which game field says a listed screen
// really runs. Reads only, no game call: each frame, for every screen of the UI manager's list with one of the vtables
// co-op calls into (the status screen with the hearts, the banner, the balloons, the HUD's map screen) its state byte
// (+0x1a6), its request (+0x1a5), its layout (+0x28) and the layout's vtable, and whether patch 0018 saw its update in
// the last 100 ms (Menu::Runs); with the scene-load flag and what the gated helpers hand out (ScreenByVtable +
// ScreenLayout: what Hud::Step would Find on). One line each time any of it changes (at most 800). While it is on, the
// party HUD makes no game call at all (PartyStep returns after it), so a run goes boot -> title -> load -> play ->
// title -> load without the crash and the log shows the fields at each step.
bool PartyProbe(NativeGame& game) {
    static const bool on = Env("LICHII_COOP_PARTY_HUD_PROBE") == "1";
    if (!on) return false;
    static int lines = 0;
    static std::string was;
    static std::uint64_t frame = 0, gated_was = 0;
    ++frame;
    if (lines >= 800) return true;
    const std::uint64_t main = CoopRuntime::MainBase();
    const auto read64 = [&](std::uint64_t a) {
        std::uint64_t v = 0;
        return game.Read(a, &v, sizeof v) ? v : 0ull;
    };
    const auto off = [&](std::uint64_t v) {
        char b[24];
        if (v >= main && v - main < 0x8000000) {
            std::snprintf(b, sizeof b, "m+%llx", static_cast<unsigned long long>(v - main));
        } else {
            std::snprintf(b, sizeof b, "%llx", static_cast<unsigned long long>(v));
        }
        return std::string(b);
    };
    const auto menu = CoopMapPage::MenuState();
    struct Kind { const char* name; std::uint64_t vt; };
    static constexpr Kind kKinds[] = {{"status", CoopPartyHud::addr::kStatusVtable},
                                      {"banner", CoopNativeUi::addr::kInfoVtable},
                                      {"balloons", CoopNativeTags::addr::kBalloonVtable},
                                      {"mapmenu", CoopNativeTags::kMapMenuVtable}};
    std::string now = std::string("loading=") + (CoopNativeUi::SceneLoading() ? "1" : "0");
    if (menu) {
        now += std::string(" 0018: known=") + (menu->screens_known ? "1" : "0") + " running=" +
               std::to_string(menu->screen_count) + " hud=" + off(menu->hud_screen) + " hud_runs=" +
               (menu->HudRuns() ? "1" : "0") + " menu_open=" + (menu->menu_open ? "1" : "0");
    } else {
        now += " 0018: none";
    }
    const std::uint64_t got = read64(main + CoopNativeUi::addr::kUiManagerGot);
    const std::uint64_t manager = got != 0 ? read64(got) : 0;
    std::uint32_t count = 0;
    const std::uint64_t screens = manager != 0 ? read64(manager + CoopNativeUi::addr::kUiScreens) : 0;
    if (manager == 0 || !game.Read(manager + CoopNativeUi::addr::kUiCount, &count, sizeof count) || screens == 0) {
        now += " ui: no list";
        count = 0;
    } else {
        now += " ui: " + std::to_string(count);
    }
    for (std::uint32_t i = 0; i < count && i < 512; ++i) {
        const std::uint64_t s = read64(screens + i * 8ull);
        const std::uint64_t vt = s != 0 ? read64(s) : 0;
        for (const Kind& k : kKinds) {
            if (vt == 0 || vt != main + k.vt) continue;
            std::uint8_t state = 0xff;
            std::int8_t request = -128;
            game.Read(s + CoopNativeUi::addr::kScreenState, &state, 1);
            game.Read(s + CoopNativeUi::addr::kScreenRequest, &request, 1);
            const std::uint64_t layout = read64(s + CoopNativeUi::addr::kScreenLayout);
            const std::uint64_t layout_vt = layout != 0 ? read64(layout) : 0;
            now += std::string(" | ") + k.name + "#" + std::to_string(i) + " " + off(s) + " state=" +
                   std::to_string(state) + " req=" + std::to_string(request) + " layout=" + off(layout) + " lvt=" +
                   off(layout_vt) + " runs=" + (menu && menu->screens_known ? (menu->Runs(s) ? "1" : "0") : "?");
        }
    }
    const std::uint64_t gated_screen = CoopNativeUi::ScreenByVtable(game, CoopPartyHud::addr::kStatusVtable);
    const std::uint64_t gated = CoopNativeUi::ScreenLayout(game, gated_screen);
    now += " | gated status=" + off(gated_screen) + " layout=" + off(gated);
    const bool would_find = gated != 0 && gated != gated_was;
    gated_was = gated;
    if (now == was && !would_find) return true;
    was = now;
    ++lines;
    LOG_INFO(Core, "coop: party hud probe: f{} {}{}", frame, now, would_find ? " | WOULD FIND (Hud::Step: a new layout)" : "");
    return true;
}

bool TalkBlocked(CoopNativeUi::Game& game);

void PartyStep(NativeGame& game, void* ctx, std::uint64_t now) {
    if (PartyProbe(game)) return;   // (the probe: logs only, the HUD makes no game call)
    static CoopPartyHud::Hud hud;
    std::vector<CoopPartyHud::Block> blocks;
    std::optional<double> bottom;
    std::string own;
    bool menu_up = false;
    {
        std::lock_guard lock(g_party.mutex);
        // Older than a second AND presents went on without DrawScene = none (coop_fresh.h). By the wall clock alone a
        // game at a frame a second or slower (the bridge stepping frames, a long hitch) found every frame's blocks
        // stale and hid the other players (testkit-0120 kit-in-play shots, 1.5 s a frame).
        if (!CoopFresh::Stale(now > g_party.ms ? now - g_party.ms : 0, 1000, g_party.present, CoopFresh::Presents())) {
            blocks = g_party.blocks, own = g_party.own;
        }
        bottom = g_party.game_hud_bottom;
        menu_up = g_party.game_menu_up;
    }
    if (PartyTest() && !menu_up) blocks = CoopPartyHud::TestBlocks(now), own = CoopPartyHud::TestOwn();
    // (the Squadala window lies over the list's place: the list waits while it is open, as under the game's own menu)
    if (CoopPause::WindowShown()) blocks.clear(), own.clear();
    // Double defence (design-race-hearts-dd): each block has what that player's own game said (MOD_DATA
    // coop/defence, set where the blocks are built). In co-op the flag is shared, so our own also counts for everyone
    // (as before, and for a 0.13.0 player who says nothing); race mode shares no flag: only what each one said.
    if (!blocks.empty()) {
        const bool race = CoopRaceMode::InForce();
        bool own_flag = false;
        if (!race) {
            CoopHook::EmulatorMemory memory(g_system.ApplicationMemory(), CoopRuntime::MainBase());
            own_flag = coop::host::GameFlags(memory).get_bool(CoopHudHearts::kDefenceUpHash).value_or(false);
        }
        for (auto& b : blocks) b.double_defence = CoopHudHearts::ShowsDefence(b.double_defence, race, own_flag);
    }
    PartyGame party(game, ctx);
    static const bool no_pack = EnvOn("COOP_TEST_PARTY_HUD_NO_PACK");   // scenario hs-party-hud-probe: as without a pack
    hud.IgnorePack(no_pack);
    hud.ShowBars(g_party_bars.load(std::memory_order_relaxed));   // (Settings > Map > Party health)
    std::vector<std::string> log;
    std::optional<CoopPartyHud::Foe> foe;
    if (EnemyHeartsOn()) {
        std::lock_guard lock(g_enemy_hearts.mutex);
        foe = g_enemy_hearts.foe;
    }
    hud.HideOwnHearts(CoopHvSpiritGame::NoHeartsShown());
    // Game Over, a cutscene or talk, a load, a menu: nothing of ours up, as the chat does it; back the next step after.
    if ((!blocks.empty() || foe) && TalkBlocked(game)) blocks.clear(), own.clear(), foe.reset();
    const bool on = hud.Step(party, blocks, bottom, &log, now, own, foe ? &*foe : nullptr);
    if (EnemyHeartsOn()) {
        std::lock_guard lock(g_enemy_hearts.mutex);
        g_enemy_hearts.no_part = on && foe && !hud.foe_shown();   // (EnemyHpFrame says `hide no-part` once a target)
    }
    if (on) hud.Watch(party, CoopPauseTab::StripState(), &log);   // (row 434: log only, at most a few lines a session)
    g_party_box.reset();   // (tag-hud-0130: the name tags keep out of what the HUD shows now)
    if (const auto c = hud.covered(); on && c) g_party_box = CoopNativeTags::Box{c->left, c->right, c->bottom, c->top};
    g_foe_box.reset();
    if (const auto c = hud.foe_covered(); on && c) g_foe_box = CoopNativeTags::Box{c->left, c->right, c->bottom, c->top};
    g_party_box_ms = now;
    static std::uint64_t last_step_ms = 0;
    NoteSlow(g_party_slow, last_step_ms, now, on ? static_cast<int>(blocks.size()) : 0);
    for (const auto& l : log) LOG_INFO(Core, "{}", l);
    if (g_party_native.exchange(on) != on) {
        LOG_INFO(Core, "coop: party hud: {}", on ? "on the game's HUD" : "hidden (the game's HUD has none of ours now; nothing drawn instead)");
    }
}

using Colours = std::map<std::string, std::uint32_t, std::less<>>;

// The speakers' colours by the names chat lines call them (the HUD's and tags' colours: CoopPuppet::NameColor).
Colours SpeakerColours(const std::vector<CoopHook::PlayerRow>& rows) {
    Colours out;
    std::uint8_t self = 0;
    for (const auto& row : rows) {
        if (row.self) self = row.number;
    }
    for (const auto& row : rows) {
        if (row.number == 0) continue;
        const std::uint32_t c = CoopPuppet::NameColor(row.number, self) & 0xFFFFFF;
        if (!row.name.empty()) out[row.name] = c;
        out["P" + std::to_string(row.number)] = c;
        if (row.self) out["you"] = c;
    }
    return out;
}

// The chat box open: the typed line on the game's banner ("you: hello_"), changing as it is typed. Lines that come
// meanwhile wait (the banner is the box's) and show once it closes. True while the box is open.
// The typed line ends where it shows (the banner or the chat window).
void EndTyping(CoopNativeUi::Game& game) {
    if (!g_native.typing) return;
    if (g_native.typing_window) {
        g_native.talk.End(game, g_native.ring);
    } else {
        g_native.banner.End(game, g_native.ring);
    }
    g_native.typing = false;
    g_native.typed.clear();
}

// chat-box-340: a chat page cut short (the box opened over it, or a cutscene / a talk / a menu came): shown again
// later when it had less than half its time, else done (it is in the history).
void CutTalk(CoopNativeUi::Game& game, std::uint64_t now) {
    if (g_native.talk_page && g_native.talk.showing() && !g_native.typing) {
        const std::uint64_t since = g_native.talk.since(), until = g_native.talk.until();
        if (until > since && now < since + (until - since) / 2) g_native.talk_feed.PutBack(*g_native.talk_page);
        g_native.talk.End(game, g_native.ring);
    }
    g_native.talk_page.reset();
}

// The chat box open, `window`: the typed line in the chat window ("you" on the plate, "hello_" below, as a chat line
// shows), else on the banner.
bool NativeTyping(CoopNativeUi::Game& game, std::uint64_t now, const Colours& colours, bool window) {
    std::optional<std::pair<std::string, bool>> box;
    {
        std::lock_guard lock(g_box_mutex);
        if (g_box.open()) box.emplace(g_box.text(), g_box.failed());
    }
    if (!box) {
        EndTyping(game);
        g_native.typed.clear();
        return false;
    }
    if (g_native.typing && g_native.typing_window != window) EndTyping(game);   // (moved: a cutscene came, or went)
    if (window) {
        CutTalk(game, now);   // (a chat page up: the box takes the window, the page comes again after)
        auto line =
            CoopNativeUi::TalkTypingPage(CoopI18n::Tr("you"), box->first, box->second, CoopI18n::Tr("(not sent)"));
        if (const auto c = colours.find("you"); c != colours.end() && !box->second) line.colour = c->second;
        const bool due = !g_native.typing || !g_native.talk.showing() || line.text != g_native.typed ||
                         now > g_native.typed_ms + 30000;
        if (due && now >= g_native.failed_ms + 250 && g_native.talk.Show(game, g_native.ring, line, now)) {
            static bool said = false;
            if (!std::exchange(said, true)) LOG_INFO(Core, "coop: native ui: typing in the chat window");
            g_native.typing = g_native.typing_window = true;
            g_native.typed = line.text;
            g_native.typed_ms = now;
        } else if (due && !g_native.talk.showing()) {
            g_native.typing = false;
            g_native.failed_ms = now;
        }
        return true;
    }
    auto line = CoopNativeUi::TypingLine(CoopI18n::Tr("you"), box->first, box->second, CoopI18n::Tr("(not sent)"));
    if (const auto c = colours.find("you"); c != colours.end() && !box->second) line.colour = c->second;
    // (a failed send keeps TypingLine's kFailedColour: the line plainly did not go)
    // Again on a change, and before its time runs out (kTypingSeconds); while the banner shows the game's own (or the
    // held line) the typed line waits for it, the keys still type. Nothing is drawn.
    const bool due = !g_native.typing || !g_native.banner.showing() || line.text != g_native.typed ||
                     now > g_native.typed_ms + 30000;
    if (due && now >= g_native.failed_ms + 250 &&
        g_native.banner.Show(game, g_native.ring, line, now)) {
        static bool said = false;
        if (!std::exchange(said, true)) LOG_INFO(Core, "coop: native ui: typing on the game's banner");
        g_native.typing = true;
        g_native.typing_window = false;
        g_native.typed = line.text;
        g_native.typed_ms = now;
    } else if (due && !g_native.banner.showing()) {
        g_native.typing = false;
        g_native.failed_ms = now;   // (the game's own banner, or the held line: tried again shortly)
    }
    return true;
}

// chat-box-340: the chat window's step. `blocked` (a cutscene or talk has control, the game's own talk window or game
// over shows, a menu is up, no play): ours closes now and lines wait (stale ones go to the history only). Free: the
// page whose time is over turns to the next line at once (the window stays up), else closes; a free window shows the
// next line. `box`: the chat box is open (the typed line has the window).
void NativeTalk(CoopNativeUi::Game& game, std::uint64_t now, bool blocked, bool box) {
    auto& n = g_native;
    if (blocked) {
        CutTalk(game, now);
        if (n.typing && n.typing_window) EndTyping(game);   // (the typed line goes to the banner meanwhile)
        n.talk.Step(game, n.ring, now);   // (a page left open by a load is shut now, not after the arrival's cutscene)
        if (!std::exchange(n.talk_blocked, true)) LOG_DEBUG(Core, "coop: native ui: chat window waits (event, menu)");
        return;
    }
    n.talk_blocked = false;
    if (box) {   // (NativeTyping has the window: shown again if the game shut it)
        n.talk.Step(game, n.ring, now);
        return;
    }
    if (n.talk_page && n.talk.showing() && now >= n.talk.until() && !n.talk_feed.Busy(now)) {
        if (auto page = n.talk_feed.Next(now)) {   // the next line straight away: only the texts change
            if (n.talk.Show(game, n.ring, *page, now)) {
                CoopChatHistory::Saw(page->came_ms);   // (seen: no "New" for it in the chat list, design-menu-ux G1)
                n.talk_page = std::move(page);
                return;
            }
            n.talk_feed.PutBack(*page);
        }
    }
    if (!n.talk.Step(game, n.ring, now)) n.talk_page.reset();
    if (n.talk.showing() || n.talk_feed.Busy(now) || now < n.talk_failed_ms + 1000) return;
    std::optional<CoopNativeUi::Shown> page = n.talk_feed.Next(now);
    if (!page) return;
    if (n.talk.Show(game, n.ring, *page, now)) {
        CoopChatHistory::Saw(page->came_ms);   // (seen: no "New" for it in the chat list, design-menu-ux G1)
        static bool said = false;
        if (!std::exchange(said, true)) LOG_INFO(Core, "coop: native ui: first chat line shown in the chat window");
        n.talk_page = std::move(page);
        return;
    }
    n.talk_feed.PutBack(*page);
    n.talk_failed_ms = now;
    static bool said_wait = false;
    if (!std::exchange(said_wait, true)) {
        LOG_INFO(Core, "coop: native ui: the chat window is not free now; the line waits");
    }
}

// ui-known-0130: the game's - or + menu is in front, any page of its tab strip (row 199: patch 0018's menu_open is a
// screen that had the mouse, which a mod's page such as Character Select's never has; GameMenuUp is the strip). The
// chat's line (banner or chat window) is behind it then. Any thread.
bool GameMenuCovers() {
    const auto menu = CoopMapPage::MenuState();
    return (menu && menu->menu_open) || CoopPauseTab::GameMenuUp();
}

// ui-known-0130: the chat box's typed line cannot show (the game's windows carry it, and a game menu covers them, a
// scene loads or the title is up): the chat key is the game's meanwhile and an open box closes (CoopChatBox::Box::SetHidden). The
// ImGui box (no native chat) draws over everything: never hidden. Any thread; the box itself under g_box_mutex.
bool ChatBoxHidden() {
    return CoopChatBox::Box::Hidden({.native = g_native_chat.load(),
                                     .play_ui_down = CoopTitle::Up() || CoopNativeUi::PlayUiDown(),
                                     .menu = GameMenuCovers(),
                                     .talk = g_chat_log_cover.load()});
}
void HideChatBox(bool hidden) {   // under g_box_mutex
    if (g_box.SetHidden(hidden)) {
        CoopHook::SetTyping(false);
        LOG_INFO(Core, "coop: chat box closed: a game menu, a load or the title is in front of the chat");
    }
}

// Whether the game's Game Over screen is up (NativeTags).
bool GameOverUp(void* ctx) {
    NativeGame game(ctx);
    return CoopNativeUi::ScreenShows(game, CoopNativeUi::kGameOverVtable);
}

// Whether the chat window must wait now (NativeTalk); the party list and enemy hearts too (PartyStep).
bool TalkBlocked(CoopNativeUi::Game& game) {
    if (CoopNativeUi::PlayUiDown() || CoopCardCover::Up()) return true;   // (a result card: the chat waits behind it)
    thread_local CoopHook::MapView view;
    if (!CoopHook::CurrentMapView(view) || view.event) return true;   // (a load, no Link; a cutscene or a talk)
    if (GameMenuCovers()) return true;
    return CoopNativeUi::ScreenShows(game, CoopNativeUi::kGameTalkVtable) ||
           CoopNativeUi::ScreenShows(game, CoopNativeUi::kGameOverVtable);
}

std::vector<CoopNativeTags::Box> ChatBoxesNow(void* ctx) {
    std::vector<CoopNativeTags::Box> out;
    if (!NativeOn() || (!g_native.banner.any_text() && !g_native.talk.showing())) return out;
    NativeGame game(ctx);
    // The banner's frame (ours or the game's line; BannerFrame: never its text pane, which lies elsewhere) and the chat
    // window's text pane, each while it shows: its global matrix, its own size and its alpha with its parents' (0: not
    // drawn, no box).
    const auto add = [&](std::uint64_t pane) {
        float m[12] = {}, size[2] = {}, alpha = 0.0f;
        if (pane == 0 || !game.Read(pane + CoopMapPage::kPaneMatrix, m, sizeof m) ||
            !game.Read(pane + CoopPauseTab::kPaneBoxWidth, size, sizeof size) ||
            !game.Read(pane + CoopMapPage::kPaneAlpha, &alpha, sizeof alpha) || !(alpha > 0.0f)) {
            return;
        }
        if (const auto b = CoopNativeTags::PaneBox(m, size[0], size[1])) out.push_back(*b);
    };
    if (g_native.banner.any_text()) add(CoopNativeUi::BannerFrame(game, CoopNativeUi::BannerScreen(game)));
    if (g_native.talk.showing()) {
        if (const std::uint64_t layout = CoopNativeUi::ScreenLayout(game, CoopNativeUi::TalkScreen(game)); layout != 0) {
            add(game.Call(game.At(CoopNativeUi::addr::kPaneByName),
                          {layout, game.At(CoopNativeUi::addr::kNameT_Message_00), 0, 0, 0}).value_or(0));
        }
    }
    return out;
}

void NativeStep(void* ctx) {
    if (!NativeOn()) return;
    NativeGame game(ctx);
    const std::uint64_t now = SteadyMs();
    PartyStep(game, ctx, now);   // (its own memory: on even when the chat's texts got none)
    {   // row 342 P-MENU: the form swap screen (coop_form_swap_screen.h) shows the open strip; its own memory
        auto& swap = CoopFormSwapScreen::TheScreen();
        swap.Publish(game, now);   // (fix-form-swap-screen-0144: the banner holds the strip's line only without it)
        swap.Step(game,
                  CoopEnemyFormsGame::StripView(+[](std::string_view w) { return CoopI18n::Tr(w); },
                                                CoopI18n::GameLanguage()),
                  now);
        for (const auto& l : swap.TakeLines()) LOG_INFO(Core, "coop: {}", l);
    }
    {   // the HUD's D-pad shows the player's own choices (coop_dpad_hud.h)
        static CoopDpadHud::Hud hud;
        const auto dpad = CoopDpad::SeeNow();
        // (nothing seen, a load: told as no HUD, so its panes are found again before the next call to one)
        hud.Step(game, dpad ? CoopMapPage::StatusLayout() : 0,
                 dpad ? CoopDpadHud::ShowsFor(dpad->choices, dpad->seen.age, dpad->with_l, dpad->seen.owned)
                      : CoopDpadHud::Shows{},
                 !dpad || dpad->seen.cross);
        for (const auto& l : hud.TakeLines()) LOG_INFO(Core, "coop: {}", l);
    }
    // design-trial-pictures-0145: the pack's made pick pictures, read once per start (coop_puppet.json "pick_icons",
    // tools/puppet_pack/pick_icons.py), as the talk marks' list is (TalkSuffix).
    static const bool pick_pack_read = [] {
        std::vector<std::string> names;
        for (const auto& text : CoopPuppetConfig::PackManifestTexts()) {
            for (auto& n : CoopRoguePickUi::PackPictures(text)) {
                if (std::find(names.begin(), names.end(), n) == names.end()) names.push_back(std::move(n));
            }
        }
        LOG_INFO(Core, "coop: {}", CoopRoguePickUi::PackLine(names));
        CoopRoguePickUi::SetPack(std::move(names));
        return true;
    }();
    (void)pick_pack_read;
    // Trial of Courage P1 (coop_rogue_levels.h): a run's level-ups and their pick screen; no run: returns at once.
    if (CoopRogueLevels::Step(game, now, CoopRuntime::MainBuildHex(), !CoopSave::SessionLive())) {
        static CoopOffFrame::Slot rogue_levels_heap_read;   // (made or unloaded: its screen heap line now, off the frame)
        rogue_levels_heap_read.Start([] { UiHeapLog(false); });
    }
    // The race clock and its result card (coop_race_clock_game.h): Race mode's, never with a Trial run.
    if (CoopRaceClockGame::Step(game, now, CoopRuntime::MainBuildHex(), !CoopSave::SessionLive())) {
        static CoopOffFrame::Slot race_clock_heap_read;
        race_clock_heap_read.Start([] { UiHeapLog(false); });
    }
    // Dungeon report card (coop_dungeon_card_game.h): after a dungeon boss, in a session.
    if (CoopDungeonCardGame::Step(game, now, CoopRuntime::MainBuildHex(), !CoopSave::SessionLive())) {
        static CoopOffFrame::Slot card_heap_read;
        card_heap_read.Start([] { UiHeapLog(false); });
    }
    {   // Behind an open result card nothing shows, as behind the game's Game Over (coop_card_cover.h).
        static CoopCardCover::Cover cover;
        std::vector<std::uint64_t> cards;
        for (const std::uint64_t s : {CoopRogueLevels::ResultScreen(), CoopDungeonCardGame::OpenScreen(),
                                      CoopRaceClockGame::OpenScreen()}) {
            if (s != 0) cards.push_back(s);
        }
        CoopCardCover::SetUp(!cards.empty());
        const bool menu_up = CoopPauseTab::GameMenuUp();
        cover.Step(game, cards, menu_up);
        // (a notice already up when the card came is hidden too: its time stands still meanwhile)
        static std::uint64_t cover_ms = now;
        const std::uint64_t gone = now - std::exchange(cover_ms, now);
        if (!cards.empty() && !menu_up) {
            g_native.banner.Hold(gone);
            g_native.feed.Hold(gone);
        }
        for (const auto& l : cover.TakeLines()) LOG_INFO(Core, "coop: {}", l);
    }
    if (CoopRoguePickUi::DevOn() && !CoopRogueLevels::Busy()) {   // P0: the dev pick (LICHII_COOP_ROGUE_DEV=1), no run on
        if (CoopRoguePickUi::Step(game, now, CoopRuntime::MainBuildHex(), !CoopSave::SessionLive())) {
            static CoopOffFrame::Slot rogue_heap_read;   // (made or unloaded: its screen heap line now, off the frame)
            rogue_heap_read.Start([] { UiHeapLog(false); });
        }
        for (const auto& l : CoopRoguePickUi::TheDev().TakeLines()) LOG_INFO(Core, "coop: {}", l);
        for (auto& n : CoopRoguePickUi::TheDev().TakeNotices()) CoopHook::LocalNotice(std::move(n));
    }
    if (g_native.block == Native::Block::kFailed) return;
    if (g_native.block == Native::Block::kNone) {
        // (+ kMarkBytes after the ring: CoopNativeUi::kChatLogMark, the name that tells the chat log CoopChat_00 from
        // the chat window CoopTalk_00, flag on or off: both are the talk window's layout)
        constexpr std::uint64_t kMarkBytes = 32;
        const auto block = game.Call(game.At(CoopNativeUi::addr::kMalloc),
                                     {CoopNativeUi::TextRing::kBlockBytes + 16 + kMarkBytes, 0, 0, 0, 0});
        if (!block || *block == 0) {
            g_native.block = Native::Block::kFailed;
            LOG_WARNING(Core, "coop: native ui: the game gave no memory for its texts; chat drawn as before");
            return;
        }
        g_native.ring.SetBlock((*block + 15) & ~std::uint64_t{15});
        g_native.block = Native::Block::kHave;
        {
            const std::uint64_t mark = ((*block + 15) & ~std::uint64_t{15}) + CoopNativeUi::TextRing::kBlockBytes;
            const std::string_view name = CoopNativeUi::kChatLogMark;
            static_assert(std::char_traits<char>::length(CoopNativeUi::kChatLogMark) < kMarkBytes);
            if (game.Write(mark, name.data(), name.size()) && game.Write(mark + name.size(), "", 1)) {
                CoopNativeUi::SetChatLogMark(mark);
            }
        }
        // The game's own font (the HUD pack's font-medium.otf) measures every banner line (CoopNativeUi::Width);
        // without the pack the widths are the safe guesses.
        if (const auto dir = CoopHud::Folder()) {
            std::ifstream f(*dir / "font-medium.otf", std::ios::binary);
            const std::vector<std::uint8_t> font{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
            if (CoopNativeUi::SetFontWidths(font)) {
                LOG_INFO(Core, "coop: native ui: banner lines measured with the game's font ({} bytes)", font.size());
            } else {
                LOG_WARNING(Core, "coop: native ui: font-medium.otf not read; banner lines measured by safe guesses");
            }
        }
        g_native_chat = true;
        LOG_INFO(Core, "coop: native ui: chat on the game's banner (SimpleInfo_00; texts at {:#x})", *block);
    }
    const auto lines = CoopHook::ChatLines(CoopChat::kFeed);
    const auto players = CoopHook::PlayerList();
    const Colours colours = SpeakerColours(players);
    std::uint8_t self_number = 0;
    for (const auto& row : players) {
        if (row.self) self_number = row.number;
    }
    // chat-box-340: chat goes to the chat window once its screen is found (it is Resident: there from the first play
    // frame on); a pack without it keeps everything on the banner (said once).
    // fix-charsel-tab-crash-2-0144: a pack's CoopTalk_00 is made on demand (not Resident): found by one make of it
    // while nothing blocks the window (then unloaded below once it is not wanted); an older pack's Resident one is found
    // as before; a make that fails (no such row: a pack without it) leaves chat on the banner, said once.
    if (!g_native.talk_found && !g_native.talk_probe_done && CoopNativeUi::GameUiUp()) {
        using TalkState = CoopRogueScreens::State;
        if (g_native.talk_life.Now() == TalkState::none && CoopNativeUi::TalkScreen(game) != 0) {
            g_native.talk_found = true;
            LOG_INFO(Core, "coop: native ui: chat in the chat window (CoopTalk_00), notices on the banner");
        } else if (g_native.talk_life.Now() != TalkState::none ||
                   (now >= g_native.talk_probe_again_ms && !TalkBlocked(game))) {
            const TalkState st = g_native.talk_life.Step(game, true, CoopRuntime::MainBuildHex(), now);
            if (st == TalkState::made) {
                g_native.talk_found = g_native.talk_on_demand = true;
                g_native.talk_used_ms = now;
                LOG_INFO(Core, "coop: native ui: chat in the chat window (CoopTalk_00, made when a line is due), notices "
                               "on the banner");
            } else if (st == TalkState::failed && !CoopNativeUi::PlayUiDown()) {   // (a load: after it)
                g_native.talk_life.Step(game, false, CoopRuntime::MainBuildHex(), now);   // (failed -> none: asked again)
                g_native.talk_probe_again_ms = now + Native::kTalkProbeGapMs;
                if (++g_native.talk_probe_tries < Native::kTalkProbeTries) {
                    LOG_INFO(Core, "coop: native ui: chat window: CoopTalk_00 not made (try {}), tried again in 5 s",
                             g_native.talk_probe_tries);
                } else {
                    g_native.talk_probe_done = true;
                }
                if (g_native.talk_probe_done && !std::exchange(g_native.said_no_talk, true)) {
                    LOG_INFO(Core, "coop: native ui: chat window: none (no CoopTalk_00 in the pack), chat on the banner");
                }
            }
        }
        for (const auto& l : g_native.talk_life.TakeLines()) LOG_INFO(Core, "coop: native ui: chat window: {}", l);
    }
    // design-chat-global-private-0143, the FLAG RULE: chat lines go to the bottom left log only while CoopChat_00 is
    // found (ON by default from P5; LICHII_COOP_CHAT_LOG=0 keeps 0.14.2's) and we are in a session (a player number:
    // SpeakerColours has "you"); else everything below is 0.14.2's. Solo (design 4.4): CoopChat_00 never opened, T
    // as in 0.14.2 (the box in the chat window, "not sent: Host or Join first"), nothing new on screen.
    static const bool chat_log_flag = CoopChatLog::FlagOn(Env("LICHII_COOP_CHAT_LOG"));
    if (chat_log_flag && !g_native.chat_found && CoopNativeUi::GameUiUp()) {
        if (CoopNativeUi::ChatLogScreen(game) != 0) {
            g_native.chat_found = true;
            LOG_INFO(Core, "coop: chat log: chat lines in the bottom left (CoopChat_00) in a session");
        } else if (!std::exchange(g_native.said_no_chat, true)) {
            LOG_INFO(Core, "coop: chat log: no CoopChat_00 found yet (an older pack, or a mod's talk window?): chat as before");
        }
    }
    const bool in_session = colours.find("you") != colours.end();
    const bool log_mode = chat_log_flag && g_native.chat_found && in_session;
    const bool talk_mode = g_native.talk_found;
    g_chat_log_mode = log_mode;   // (the key thread: Tab / Up / Down in the box, P3)
    std::vector<CoopNativeUi::ChatIn> in;
    {  // row 280 (coop_part_fallback.h): a mod part with files left out (the game's own used) says so on the banner,
       // once each time play starts from the title, solo too. Its arrival time is fixed, so the feed takes it once;
       // the feed's first Update (primed) has been, so it is not swallowed as a line from before.
        static CoopPartFallback::OncePerLoad once;
        static std::uint64_t came = 0;
        static bool fed = false;
        static std::optional<std::vector<std::string>> part;
        if (!part && CoopModsRuntime::Loader() != nullptr) part = CoopModsRuntime::PartFallbackLines();
        if (fed && part && !part->empty()) {
            if (once.Step(CoopSave::OnTitle(), CoopObjects::OurLinkActor().has_value())) came = now;
            if (came != 0 && now - came < CoopNativeUi::ChatFeed::kStaleMs) {
                for (const std::string& t : *part) in.push_back({t, true, now - came, 0});
            }
        }
        fed = true;
    }
    for (const auto& l : lines) {
        // (our own down but not out lines that the held line says are never pages: they would wait behind it)
        const auto use = l.notice ? CoopDbno::BannerUseOf(l.text) : CoopDbno::BannerUse::page;
        // (a notice is the module's own words: in the player's language; chat is as typed)
        const bool whisper = !l.notice && l.channel == CoopChat::Channel::whisper;
        const bool mine = whisper && l.sender != 0 && l.sender == self_number;
        // (a private line in the chat window: the sender on the plate, "(to ...)" before the text; ours stays
        // "you -> Saria: ..." in the log, P3)
        std::string text = l.notice ? CoopI18n::Tr(l.text)
                           : whisper && !(log_mode && mine) ? CoopChatLog::TalkText(l.text, true)
                                                            : l.text;
        CoopNativeUi::ChatIn c{std::move(text), l.notice, l.age_ms, 0, whisper, mine};
        // (the speaker's colour by the line's sender number, review-design 9; a line without one by its "Name: ")
        if (!l.notice) {
            const auto by_number = l.sender != 0 ? colours.find("P" + std::to_string(l.sender)) : colours.end();
            if (by_number != colours.end()) {
                c.colour = by_number->second;
            } else if (const auto at = l.text.find(": "); at != std::string::npos) {
                if (const auto it = colours.find(std::string_view(l.text).substr(0, at)); it != colours.end()) {
                    c.colour = it->second;
                }
            }
        }
        c.quiet = l.notice && CoopHvSideGame::BannerOff(l.text);
        c.held = use == CoopDbno::BannerUse::held;
        c.keep = l.notice && CoopHvSide::EndLine(l.text);
        c.hold = c.keep && l.text == CoopHvSide::kVillainsWon;
        if (l.notice) {
            const CoopHvSide::OwnSide own = CoopHvSide::OwnSideLine(l.text);
            c.topic = own == CoopHvSide::OwnSide::none ? 0 : 1;
            c.fresh = own == CoopHvSide::OwnSide::first;
        }
        in.push_back(std::move(c));
    }
    // (P3: CoopChatLog::RouteOf; log_mode false = 0.14.2's routing exactly)
    g_native.feed.Update(in, now, [talk_mode, log_mode](const CoopNativeUi::ChatIn& c) {
        return !c.held && CoopChatLog::RouteOf(c, talk_mode, log_mode).banner;
    });
    g_native.talk_feed.Update(in, now, [talk_mode, log_mode](const CoopNativeUi::ChatIn& c) {
        return CoopChatLog::RouteOf(c, talk_mode, log_mode).talk;
    });
    g_native.chat_in.Update(in, now, [talk_mode, log_mode](const CoopNativeUi::ChatIn& c) {
        return CoopChatLog::RouteOf(c, talk_mode, log_mode).log;
    });
    // (each frame while a row lives or the log is open: rows fade, and the screen closes once none is left; solo and
    // a quiet session look at nothing more)
    // P3: the game's own talk window or game over covers the typing line's corner: the box is hidden meanwhile
    // (ChatBoxHidden: T is the game's, an open box closes). Looked at only with the log on.
    g_chat_log_cover = log_mode && (CoopCardCover::Up() ||
                                    CoopNativeUi::ScreenShows(game, CoopNativeUi::kGameTalkVtable) ||
                                    CoopNativeUi::ScreenShows(game, CoopNativeUi::kGameOverVtable));
    // P3: the chat box open with the log on: its typing line bottom left ("All: hello_", "To Saria: hello_").
    std::optional<CoopChatLog::Row> typing_row;
    bool log_box = false;   // (P4: the box open with the log on, and its reading place: CoopChatBox scroll())
    int box_scroll = 0;
    if (log_mode) {
        std::optional<std::tuple<std::string, bool, std::uint8_t>> box;
        {
            std::lock_guard lock(g_box_mutex);
            if (g_box.open()) box.emplace(g_box.text(), g_box.failed(), g_box.peer()), box_scroll = g_box.scroll();
        }
        log_box = box.has_value();
        std::uint8_t peer = box ? std::get<2>(*box) : 0;
        static std::uint64_t peer_checked_ms = 0;
        if (peer != 0 && now >= peer_checked_ms + 500) {   // (the recipient left while we type: back to All, said once)
            peer_checked_ms = now;
            const auto targets = CoopHook::WhisperTargets();
            if (std::find(targets.begin(), targets.end(), peer) == targets.end()) {
                bool dropped = false;
                {
                    std::lock_guard lock(g_box_mutex);
                    dropped = g_box.peer() == peer && g_box.DropPeer();
                }
                if (dropped) {
                    LOG_INFO(Core, "coop: chat log: the private line's player {} left while typed: to everyone now", peer);
                    CoopHook::LocalNotice("the player you wrote to left: your line goes to everyone");
                    peer = 0;
                }
            }
        }
        if (box && !CoopNativeUi::PlayUiDown()) {
            std::string to = CoopI18n::Tr("All");
            std::uint32_t colour = 0;
            if (const auto c = colours.find("you"); c != colours.end()) colour = c->second;
            if (peer != 0) {
                std::string name = "P" + std::to_string(peer);
                for (const auto& row : players) {
                    if (row.number == peer && !row.name.empty()) name = row.name;
                }
                to = CoopI18n::TrAround("To ", name);
            }
            typing_row = CoopChatLog::TypingRow(to, std::get<0>(*box), std::get<1>(*box), CoopI18n::Tr("(not sent)"),
                                                colour);
            static bool said = false;
            if (!std::exchange(said, true)) LOG_INFO(Core, "coop: chat log: typing in the bottom left (CoopChat_00)");
        }
    }
    // P4: T's open box (the session's history, Up / Down scroll it, backing + scroll mark) and H's read view (the
    // same without the scroll mark, no key taken: a time only); the passive rows and the read view step aside while
    // the game's place title or a tip shows in the corner. The open box does not (its player types in it).
    const bool asked_read = g_replay_ask.exchange(false);
    if (asked_read && log_mode) {
        g_native.chat_view.ToggleRead(now);
        if (g_native.chat_view.Reading(now)) {   // (the lines read now: the "N new messages (H)" count is spent)
            g_native.missed = 0;
            CoopChatHistory::Saw(now);
        }
    }
    // Up / Down, PageUp / PageDown and the wheel move the box's place (CoopChatBox scroll(): rows back, never below 0);
    // the view follows its changes, clamped to the rows there, and the clamped place is written back below (HoldScroll:
    // held Up past the oldest, one Down still moves). 0: the newest (the box opened, a send).
    // (T while the read view shows: it does not come back after a send; nor after a load, as the box)
    if (log_box || CoopNativeUi::PlayUiDown()) g_native.chat_view.StopRead();
    if (!log_box || box_scroll == 0) {
        g_native.chat_view.Newest();
    } else if (box_scroll != g_native.chat_box_scroll) {
        g_native.chat_view.Scroll(box_scroll - g_native.chat_box_scroll);
    }
    g_native.chat_box_scroll = log_box ? box_scroll : 0;
    if (!log_box) g_native.chat_box_said = {};
    const bool reading = log_mode && !log_box && g_native.chat_view.Reading(now);
    if (const bool live = log_mode && g_native.chat_in.Live(now); live || typing_row || log_box || reading ||
                                                                          g_native.chat_log.open()) {
        PartyGame party(game, ctx);
        std::vector<std::string> said;
        CoopChatLog::State st;
        st.hidden = (live || reading) && !log_box && TalkBlocked(game);   // (a load, a menu, a cutscene or talk, game over)
        st.yield = (live || reading) && !log_box && !st.hidden && g_native.chat_log.CornerBusy(party, now, &said);
        std::vector<CoopChatLog::Row> rows;
        CoopChatLog::Box box;
        if (log_box || (reading && !st.hidden && !st.yield)) {
            std::vector<CoopChatLog::Line> history;   // (every line of the session: notices, private lines both ways)
            for (const auto& l : CoopHook::ChatHistory()) {
                CoopChatLog::Line h{l.notice ? CoopI18n::Tr(l.text) : l.text, 0, 0};
                const auto by_number = l.sender != 0 ? colours.find("P" + std::to_string(l.sender)) : colours.end();
                if (l.notice) {
                } else if (by_number != colours.end()) {   // (the sender's number, as the rows: P3)
                    h.colour = by_number->second;
                } else if (const auto at = l.text.find(": "); at != std::string::npos) {
                    if (const auto it = colours.find(std::string_view(l.text).substr(0, at)); it != colours.end()) {
                        h.colour = it->second;
                    }
                }
                history.push_back(std::move(h));
            }
            auto planned = CoopChatLog::PlanBox(history, log_box ? g_native.chat_view.back() : 0, log_box);
            rows = std::move(planned.first);
            box = planned.second;
            if (log_box) {
                // fix-chat-scroll-0144: the box's place written back to the view's clamped one, so a page or a wheel
                // past either end leaves no hidden count (one Down after a held Up past the oldest moves one row).
                g_native.chat_view.Clamp(box.total);
                const int held = static_cast<int>(g_native.chat_view.back());
                {
                    std::lock_guard lock(g_box_mutex);
                    g_box.HoldScroll(box_scroll, held);
                }
                g_native.chat_box_scroll = held;
                const std::size_t most = box.total > CoopChatLog::kRows ? box.total - CoopChatLog::kRows : 0;
                auto& told = g_native.chat_box_said;
                if (!std::exchange(told.open, true)) {
                    LOG_INFO(Core, "coop: chat log: box open: {} rows, {} shown", box.total,
                             std::min(box.total, CoopChatLog::kRows));
                }
                if (held != 0 && !std::exchange(told.scrolled, true)) {
                    LOG_INFO(Core, "coop: chat log: scrolled: {} of {} rows back", held, most);
                }
                if (box_scroll != 0 && most == 0 && !std::exchange(told.nothing, true)) {
                    LOG_INFO(Core, "coop: chat log: scroll asked: {} rows fit, nothing to scroll", box.total);
                }
            }
        } else if (live) {
            rows = CoopChatLog::Plan(g_native.chat_in.lines(), now, st);
        }
        g_native.chat_log.ShowBand(g_chat_background.load(std::memory_order_relaxed));   // (Settings > You > Chat background)
        g_native.chat_log.Step(party, rows, box, now, &said, typing_row ? &*typing_row : nullptr);
        for (const auto& l : said) LOG_INFO(Core, "coop: {}", l);
    }
    if (asked_read && talk_mode && !log_mode) {   // H: the last chat lines again (the history's, any age)
        std::vector<CoopNativeUi::ChatIn> last;
        const auto history = CoopHook::ChatHistory();
        for (auto it = history.rbegin(); it != history.rend() && last.size() < kReplay; ++it) {
            if (it->notice) continue;
            // (P3: a private line as the chat window shows one: the sender on the plate)
            CoopNativeUi::ChatIn c{CoopChatLog::TalkText(it->text, it->channel == CoopChat::Channel::whisper), false, 0, 0};
            // (the speaker's colour by the line's sender number, as live lines; a line without one by its "Name: ")
            if (const auto by_number = it->sender != 0 ? colours.find("P" + std::to_string(it->sender)) : colours.end();
                by_number != colours.end()) {
                c.colour = by_number->second;
            } else if (const auto at = it->text.find(": "); at != std::string::npos) {
                if (const auto col = colours.find(std::string_view(it->text).substr(0, at)); col != colours.end()) {
                    c.colour = col->second;
                }
            }
            last.insert(last.begin(), std::move(c));
        }
        if (!last.empty()) {   // (solo or no chat yet: nothing to show, nothing logged per press; review-c123-25 nit 3)
            CutTalk(game, now);
            g_native.talk_feed.Again(last, now);
            g_native.missed = 0;   // (seen now)
            CoopChatHistory::Saw(now);
            LOG_INFO(Core, "coop: native ui: chat history key: {} line(s) again in the chat window", last.size());
        }
    }
    // The held line (down but not out) keeps the banner; a page of ours whose time is over closes. Pages wait
    // meanwhile.
    struct LogBanner {   // typing-blink-0121: the banner's changes (CoopNativeUi::TakeBannerLines), however we leave
        ~LogBanner() {
            for (const std::string& l : CoopNativeUi::TakeBannerLines()) LOG_INFO(Core, "{}", l);
        }
    } log_banner;
    const bool held = g_native.banner.Step(game, g_native.ring, CoopNativeUi::HeldBanner(), now);
    bool box_open = false;
    {
        const bool hidden = ChatBoxHidden();   // (read before the lock: the menu's and title's own state)
        std::lock_guard lock(g_box_mutex);
        HideChatBox(hidden);   // (a menu came while the box was open, e.g. by the pad's -: the box closes)
        box_open = g_box.open();
    }
    // (looked at only with something to show: solo and a quiet session read nothing more each frame)
    // (P3, log_mode: the typed line is the log's typing line, never in the chat window or on the banner)
    const bool box_here = box_open && !log_mode;
    const bool want = talk_mode && (box_here || g_native.talk.showing() || g_native.talk_feed.waiting() > 0);
    // fix-charsel-tab-crash-2-0144: an on-demand CoopTalk_00 that is made is checked every step too, so a menu, event
    // or talk that comes while it lingers unloads it at once (the pause menu never opens with it in the screens' heap).
    const bool talk_made = g_native.talk_on_demand && g_native.talk_life.Now() != CoopRogueScreens::State::none;
    const bool blocked = (want || talk_made) && TalkBlocked(game);
    if (talk_mode && blocked) NativeTalk(game, now, true, false);   // (ours closes first; the unload below follows)
    bool talk_ready = true;
    if (g_native.talk_on_demand) {
        if (want && !blocked) g_native.talk_used_ms = now;
        const bool keep = !blocked && (want || now < g_native.talk_used_ms + Native::kTalkLingerMs);
        const auto st = g_native.talk_life.Step(game, keep, CoopRuntime::MainBuildHex(), now);
        talk_ready = st == CoopRogueScreens::State::made && g_native.talk_life.Screen() != 0;
        for (const auto& l : g_native.talk_life.TakeLines()) LOG_DEBUG(Core, "coop: native ui: chat window: {}", l);
    }
    const bool window = talk_mode && !blocked && talk_ready;   // (the typed line and chat in the window; else the banner)
    if (window) NativeTalk(game, now, false, box_here);
    // Lines that waited and went to the history only: one banner notice once the window is free again, so nothing
    // is missed silently ("2 new messages (H)").
    g_native.missed += g_native.talk_feed.TakeDropped();
    if (g_native.missed > 0 && window && g_native.talk_feed.waiting() == 0 && HistoryKey() != 0) {
        // (only what H shows: its last kReplay lines; the rest is in the Chat view's list, B #185)
        const std::size_t shown = std::min<std::size_t>(g_native.missed, kReplay);
        const std::string n = std::to_string(shown);
        const std::string text = shown == 1 ? CoopI18n::TrAround("", n, " new message")
                                                      : CoopI18n::TrAround("", n, " new messages");
        g_native.feed.Update({{text + " (" + HistoryKeyName() + ")", true, 0, 0}}, now);
        g_native.missed = 0;
    }
    if (log_mode) {
        EndTyping(game);   // (the typing line is the log's, P3)
        if (held) return;
    } else if (window) {
        NativeTyping(game, now, colours, true);   // (the banner keeps its notices meanwhile)
    } else if (held || NativeTyping(game, now, colours, false)) {
        return;   // (the held line, or the typed line, has the banner: pages wait, as before)
    }
    if (held) return;
    if (g_native.feed.Busy(now) || now < g_native.failed_ms + 1000) return;
    if (CoopCardCover::Up()) return;   // (a result card is open: the next notice comes after it)
    // design-form-unlock-banner: a form unlocked just now (coop_form_unlock_notice.h; waited for free play), only with
    // no held line and no page up: "<the game's name> form unlocked! Hold the left stick down to swap." as an ordinary notice.
    if (const auto r = CoopFormUnlockNotice::Take()) {
        const auto name = CoopEnemyFormsGame::KindName(
            r->enemy, +[](std::string_view w) { return CoopI18n::Tr(w); }, CoopI18n::GameLanguage());
        if (!name) {
            LOG_INFO(Core, "coop: native ui: form unlock notice: {} not in the pack, no notice", r->enemy);
        } else {
            const std::string text = CoopI18n::TrAround(
                "", *name, r->fits_age ? CoopFormUnlockNotice::kTail : CoopFormUnlockNotice::kTailChild);
            g_native.feed.Update({{text, true, 0, 0}}, now);
            LOG_INFO(Core, "coop: native ui: form unlock notice: {}", text);
        }
    }
    // The loss line comes with the last Hero's Game Over (docs/heroes-villains.md): its page ran out behind the death
    // and nobody read it. It waits for free play: no event, no Game Over screen, no load, no menu.
    // (CoopDbno out: the death event has not begun yet)
    const bool hold = g_native.feed.Holds() && (TalkBlocked(game) || CoopDbno::OurState() == CoopDbno::State::out);
    static bool held_loss = false;
    if (hold && !std::exchange(held_loss, true)) LOG_INFO(Core, "coop: native ui: the match's loss line waits for free play");
    std::optional<CoopNativeUi::Shown> line = g_native.feed.Next(now, hold);
    if (!line) return;
    if (line->hold) {
        held_loss = false;
        LOG_INFO(Core, "coop: native ui: the match's loss line goes to the banner");
    }
    if (g_native.banner.Show(game, g_native.ring, *line, now)) {
        static bool said = false;
        if (!std::exchange(said, true)) {
            LOG_INFO(Core, "coop: native ui: first {} shown on the game's banner", line->notice ? "notice" : "chat line");
        }
        return;
    }
    // No banner now (the title, a load) or one of the game's own on it: tried again in a second, until the line is
    // stale (ChatFeed::kStaleMs). Nothing drawn meanwhile.
    g_native.feed.PutBack(*line);
    g_native.failed_ms = now;
    if (!std::exchange(g_native.said_wait, true)) {
        LOG_INFO(Core, "coop: native ui: the game's banner is not free now; the line waits");
    }
}

}  // namespace

SlowStep PartySlow() {
    std::lock_guard lock(g_slow_mutex);
    return g_party_slow;
}

SlowStep TagsSlow() {
    std::lock_guard lock(g_slow_mutex);
    return g_tags_slow;
}

TagsNow TagsSeen() {
    std::lock_guard lock(g_slow_mutex);
    return g_tags_now;
}

void SetMapOptions(bool players, bool names) {
    g_map_players.store(players);
    g_map_names.store(names);
}

void SetPartyBar(bool on) {
    if (g_party_bars.exchange(on) == on) return;
    if (on) { LOG_INFO(Core, "coop: party hud: health as bars (Settings > Map > Party health)"); }
    else { LOG_INFO(Core, "coop: party hud: health as hearts (Settings > Map > Party health)"); }
}

void SetChatBackground(bool on) {
    if (g_chat_background.exchange(on) == on) return;
    LOG_INFO(Core, "coop: chat log: dark background {} (Settings > You > Chat background)", on ? "on" : "off");
}

void SetEnemyHearts(bool on) {
    if (g_enemy_hearts_on.exchange(on) == on) return;
    if (on) {
        g_enemy_hearts_turns.fetch_add(1);
        LOG_INFO(Core, "coop: enemy-hp: on (Settings > Map > Enemy hearts)");
        return;
    }
    std::lock_guard lock(g_enemy_hearts.mutex);   // (off: PartyStep gives the HUD no foe, so it hides what it showed)
    g_enemy_hearts.foe.reset();
    g_enemy_hearts.no_part = false;
    LOG_INFO(Core, "coop: enemy-hp: off (Settings > Map > Enemy hearts)");
}

namespace {
// owner5b-u1: one scene at a time (Hookshot's present thread through DrawScene, or the game's thread through
// SceneStep): MapScene's and the banner hold's state is the caller's while it builds.
std::mutex g_scene_mutex;
// When Hookshot's present thread last asked for the scene (DrawScene: hos_coop_draw_wanted / hos_coop_draw*), SteadyMs.
std::atomic<std::uint64_t> g_present_scene_ms{0};
// A present thread that asked within this long builds the scene itself; SceneStep leaves it to it.
constexpr std::uint64_t kPresentSceneMs = 500;
}  // namespace

// The scene and every per-frame step that rides on it: the held banner line (the form strip, StripCanShow; down but
// not out), the party HUD's blocks (PartyStep), free play (CoopPauseTab::SetFreePlay), F6 / F7, the map icons
// (CoopMapIcons::Publish). Under g_scene_mutex.
static CoopDraw::Scene BuildScene() {
    CoopDraw::Scene s;
    s.title = CoopTitle::View();
    {
        std::lock_guard lock(g_box_mutex);
        if (g_box.open() && !g_native_chat.load()) {  // (the game's message window shows it: NativeTyping)
            s.box = CoopDraw::ChatBoxView{g_box.text(), g_box.failed()};
        }
        if (CoopDebugPanels::kOn && g_cheats.open()) {   // (release kits: no F8 panel, coop_debug_panels.h)
            CoopDraw::CheatsView v;
            v.filter = g_cheats.filter();
            for (const auto& r : CheatRows()) {
                v.rows.push_back(r.label);
            }
            v.selected = g_cheats.selected();
            v.result = CoopCheats::LastResult();
            s.cheats = std::move(v);
        }
    }
    if (!g_native_chat.load()) {  // (the game's message window and banner show them: NativeStep)
        s.chat = CoopDraw::ShownChat(CoopHook::ChatLines(), s.box.has_value());
    }
    s.markers = CoopHook::MarkersNow();   // (tags-jitter-0121: this frame's camera, as the native tags)
    if (s.markers && CoopCardCover::Up()) s.markers->items.clear();   // (nothing of ours over a result card)
    if (s.markers && !g_tags_drawn.load()) {   // the game's balloons carry the name tags (NativeTags): none drawn
        std::erase_if(s.markers->items, [](const CoopHook::Marker& m) { return !m.self; });
    }
    s.dbno = CoopDbno::Shown();  // down but not out: one line (coop_dbno_draw.h)
    const auto cue = CoopNativeUi::CuedBanner(CoopGameClock::NowMs());   // (trial-hud-look: a run's countdown, wave and result)
    if (cue && !g_native_chat.load()) s.chat.push_back({*cue, true, 1.0f});   // (no banner of the game's: with the drawn lines)
    // fix-revive-b-in-menu-0153: under the game's - or + menu B is the menu's, so no "Hold B to revive" there.
    if (s.dbno && s.dbno->kind == CoopDbno::View::Kind::reviving && GameMenuCovers()) {
        s.dbno.reset();
    }
    // With the game's own UI up (coop_native_ui.h: the banner is found and works), the line is held on the game's
    // banner (SimpleInfo_00) and nothing is drawn; let go when down ends. Without it (LICHII_COOP_NATIVE_UI=0, a game
    // that gave no memory): the drawn line, text only.
    // The banner's line always fits it with the clock / share / "A: next player" kept (BannerLine); spectating holds it
    // only a few seconds after each change of whom we watch, so notices are not kept waiting for minutes, and says why
    // we watch and what brings us back first (BannerHold).
    if (g_native_chat.load()) {
        static std::mutex hold_mutex;
        static CoopDbnoDraw::BannerHold hold;
        static CoopDbnoDraw::BannerPace pace;   // (owner5c symptom 7: its text steps ten times a second, never each frame)
        std::lock_guard hold_lock(hold_mutex);   // (BuildScene: the present's thread, draw_wanted, or SceneStep)
        const auto now_ms = static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
                                                           std::chrono::steady_clock::now().time_since_epoch())
                                                           .count());
        CoopEnemyFormsGame::StripCanShow(true);   // (row 342: the form strip is shown on this banner)
        // design-host-approval-unanswered P2: a knock (a player asks to join this host: only the host's game has open
        // knocks, CoopLobby::Asking; Solo and guests none) is held on the banner until it is answered or over, under down
        // but not out and over the forms strip (CoopNativeUi::PickHeld), let go a few seconds each half minute so chat
        // that waited still shows (KnockHoldOn).
        static std::uint64_t knock_since = 0;
        static std::string knock_said;
        const std::vector<std::string> asking = CoopLobby::Asking();
        if (asking.empty()) knock_since = 0;
        else if (knock_since == 0) knock_since = now_ms;
        const bool knock = !asking.empty() && CoopNativeUi::KnockHoldOn(knock_since, now_ms);
        // (row 342: each kind by the game's own name in its language; a line too wide drops the strip's neighbours)
        const auto strip = CoopEnemyFormsGame::StripLine(
            +[](std::string_view w) { return CoopI18n::Tr(w); }, CoopI18n::GameLanguage(),
            +[](std::string_view l) { return CoopNativeUi::Width(l) <= CoopNativeUi::BannerWidth(); });
        const bool dbno_wants = s.dbno && hold.Step(*s.dbno, now_ms);
        // (fix-form-swap-screen-0144: the swap screen names the slot at the bottom; its old line stays off the top)
        switch (CoopNativeUi::PickHeld(
            dbno_wants, knock,
            CoopNativeUi::StripOnBanner(strip.has_value(), CoopFormSwapScreen::Screen::CanShow()), cue.has_value())) {
        case CoopNativeUi::HeldSource::kDbno:
            CoopNativeUi::HoldBanner(
                pace.Text(*s.dbno, CoopDbnoDraw::BannerLine(*s.dbno, CoopNativeUi::BannerWidth()), now_ms));
            if (pace.CaptionChanged()) {   // (which line the banner holds: the open / close lines do not say)
                LOG_INFO(Core, "coop: dbno: banner line: {}", CoopDbnoDraw::Caption(*s.dbno));
            }
            break;
        case CoopNativeUi::HeldSource::kKnock: {
            std::string line = CoopLobbyTab::KnockBanner(asking);
            if (CoopNativeUi::Width(line) > CoopNativeUi::BannerWidth()) line = CoopLobbyTab::KnockBanner(asking, true);
            CoopNativeUi::HoldBanner(line);
            if (line != knock_said) {
                knock_said = line;
                LOG_INFO(Core, "coop: lobby: banner holds the knock: {} asking", asking.size());
            }
            break;
        }
        case CoopNativeUi::HeldSource::kStrip: CoopNativeUi::HoldBanner(*strip); break;
        case CoopNativeUi::HeldSource::kCue: CoopNativeUi::HoldBanner(*cue); break;
        case CoopNativeUi::HeldSource::kNone:
            if (CoopNativeUi::HeldBanner()) CoopNativeUi::EndBanner();
            break;
        }
        if (!knock) knock_said.clear();
        if (!s.dbno) {
            hold.Reset();
            pace.Reset();
        }
        s.dbno.reset();   // (nothing drawn: the game's banner has it, or had it and let notices go on)
    } else {
        CoopEnemyFormsGame::StripCanShow(false);  // (no banner: no strip, P1's hold toggle)
        if (s.dbno) s.dbno->why = CoopDbno::Why::none;   // (the drawn line has no hold: its chat box shows the notice)
        if (CoopNativeUi::HeldBanner()) {
            CoopNativeUi::EndBanner();   // (the native UI went: the drawn line takes over)
        }
    }
    bool list = false, panel = false, list_press = false, always = false;
    {
        std::lock_guard lock(g_keys_mutex);
        static bool panel_env = [] {
            g_keys.panel = CoopDebugPanels::kOn && EnvOn("LICHII_COOP_DEBUG_PANEL");
            return true;
        }();
        (void)panel_env;
        g_keys.Update(KeyDown(0x75 /* F6 */), KeyDown(0x76 /* F7 */));
        static const bool always_env = EnvOn("LICHII_COOP_SHOW_PLAYERS");  // tests: no F6 to hold
        always = always_env;
        list = g_keys.list || always;
        list_press = g_keys.list_press && !always;
        panel = CoopDebugPanels::kOn && g_keys.panel;   // (release kits: no F7 panel, coop_debug_panels.h)
    }
    auto rows = CoopHook::PlayerList();
    // The HUD blocks, players' colours and place names are the game look's
    // (as the co-op window: LICHII_COOP_HUD=0 or no pack, the plain look).
    const bool game = LookPossible();
    if (game) {
        std::uint8_t self = 0;
        for (const auto& row : rows) {
            if (row.self) {
                self = row.number;
            }
        }
        for (std::uint8_t n = 1; n <= 4; ++n) {  // a tag with no name
            s.colours["P" + std::to_string(n)] = CoopDraw::Lifted(CoopPuppet::NameColor(n, self));
        }
        if (self != 0) {
            s.colours["you"] = CoopDraw::Lifted(CoopPuppet::NameColor(self, self));
        }
        for (const auto& row : rows) {
            if (row.number != 0 && !row.name.empty()) {
                s.colours[row.name] = CoopDraw::Lifted(CoopPuppet::NameColor(row.number, self));
            }
        }
    }
    // The voice states after the names (docs/voice.md, "Who is talking"): only while voice chat is on here. Row 341:
    // with typing, as the game font's letters (CoopHookshot::TalkMarks / TalkSuffix), the words where it has none.
    const bool voice_on = game && CoopVoice::Available() && CoopVoice::Get().mode != coop::voice::Mode::off;
    const CoopLobby::Seen seen = game ? CoopLobby::Now() : CoopLobby::Seen{};
    const auto marks_of = [&](const CoopHook::PlayerRow& row) {
        for (const auto& p : seen.players) {
            if (p.number == row.number) return CoopHookshot::TalkMarks(p.number, row.self, p.status, p.host_mutes, p.own_mutes);
        }
        return CoopHookshot::TalkMarks(row.number, row.self, row.status.value_or(0), 0, 0);
    };
    const std::string talking_word = CoopDraw::VoiceWords(CoopVoice::Icon::talking);
    const std::string muted_word = CoopDraw::VoiceWords(CoopVoice::Icon::muted);
    // Each block's dim look held steady (coop_hud_dim.h): no flashing while a slow game's samples come a second apart.
    static std::mutex dim_mutex;
    static CoopHudDim::Hold dim_hold;
    std::lock_guard dim_lock(dim_mutex);
    const auto dim_now = static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now().time_since_epoch())
            .count());
    for (std::uint8_t n = 1; n <= CoopHudDim::Hold::kSlots; ++n) {
        if (std::none_of(rows.begin(), rows.end(), [n](const CoopHook::PlayerRow& r) { return r.number == n && !r.self; })) {
            dim_hold.Forget(n);
        }
    }
    // (the game's pause menu up: the other players' blocks wait; drawn over the pause menu's left rows they hid our
    // Multiplayer page's, a test run 2026-11-20)
    CoopPauseTab::CensusFromMenuState();   // (the - menu research: only with COOP_TEST_SCREEN_PROBE=1)
    const auto menu_state = CoopMapPage::MenuState();
    const bool game_menu_up = (menu_state && menu_state->menu_open) || CoopPauseTab::GameMenuUp();   // (row 199)
    // The blocks for the game's own heart parts (PartyStep): per player the line is the name, voice words and place.
    // Never drawn by us (owner: nothing hand-drawn); with an older pack that has none they are hidden (PartyStep logs why).
    std::vector<CoopPartyHud::Block> party;
    std::string own;
    for (const auto& row : game ? rows : std::vector<CoopHook::PlayerRow>{}) {
        if (row.self) {   // our own line over the blocks: "You" and our voice state
            const std::uint8_t marks = marks_of(row);   // (our own microphone: talking or muted; no typing)
            if (voice_on) {
                own = CoopI18n::Tr("You") + CoopHookshot::TalkSuffix(marks, talking_word, muted_word) +
                      CoopDraw::MicOnWords(marks, CoopVoice::MicOpen());
            } else if (CoopVoice::Available()) {   // voice off (the default, row 401): say the microphone is off
                own = CoopI18n::Tr("You") + CoopDraw::MicOffWords();
            }
            continue;
        }
        if (game_menu_up) continue;
        CoopPartyHud::Block b;
        b.text = (row.name.empty() ? "Player " + std::to_string(row.number) : row.name) +
                 CoopHookshot::TalkSuffix(marks_of(row), talking_word, muted_word);
        if (row.scene && !row.scene->empty()) {
            // The place names are the game's own (places.json): the table has them
            // for the languages it carries, and a name it does not know stays as it is.
            const std::string place = CoopI18n::Place(CoopHud::PlaceName(*row.scene));
            if (!place.empty()) b.text += "  " + place;
        }
        // (hide and seek: a Hero sees no hearts of a Villain, in an enemy or not: they told who had taken one)
        const bool hidden_life = CoopHvSideGame::LifeHidden(row.number);
        if (const auto life = CoopHud::PlayerLife(row.number); !hidden_life && life && life->max > 0) {
            b.hearts = CoopHudHearts::Quarters(life->life, life->max);
        }
        b.dim = dim_hold.Dim(row.number, row.state == "connected", dim_now);
        // what their own game said (design-race-hearts-dd)
        b.double_defence = !hidden_life && CoopHud::PlayerDefence(row.number);
        party.push_back(std::move(b));
    }
    {   // row 141: the blocks go below the game's own HUD as it is laid out now
        const std::optional<double> bottom =
            !party.empty() || PartyTest() ? CoopMapPage::GameHudBottom() : std::optional<double>{};
        std::lock_guard lock(g_party.mutex);
        g_party.blocks = std::move(party);
        g_party.own = std::move(own);
        g_party.game_hud_bottom = bottom;
        g_party.game_menu_up = game_menu_up;
        g_party.ms = SteadyMs();
        g_party.present = CoopFresh::Presents();
    }
    // F6 (ui-audit-01112 B5): the game's own - menu, Multiplayer > Players (coop_players_open.h), when we are in a
    // scene (never on the title or a file screen, where Minus is not the - menu); the drawn list only when the pack has
    // no - tabs of ours (OpenPlayers false) or for tests (LICHII_COOP_SHOW_PLAYERS).
    static std::atomic<bool> native_list{true};
    {   // Free play for F6's Minus, each frame: our Link's frame is fresh (none in a load or on the title) and no event
        // (cutscene, talk) has control (CoopHook::CurrentMapView); the pause tab also reads the event manager itself.
        thread_local CoopHook::MapView view;
        const bool title = CoopTitle::Up();
        const bool fresh = !title && CoopHook::CurrentMapView(view);
        const bool free_play = fresh && !view.event;
        CoopPauseTab::SetFreePlay(free_play);
        // Each change, for tests (tools/autotest/hs_steps.py `state`, f1-event-c31): what F1 and the - menu go by.
        const char* why = free_play ? "yes" : title ? "no (title)" : fresh ? "no (event)" : "no (load, no Link)";
        thread_local const char* told = nullptr;
        if (told != why) {
            told = why;
            LOG_INFO(Core, "coop: free play: {}", why);
        }
    }
    if (list_press) {
        const bool in_scene = !CoopTitle::Up() && std::any_of(rows.begin(), rows.end(), [](const CoopHook::PlayerRow& r) {
            return r.self && r.scene && !r.scene->empty();
        });
        native_list = in_scene && CoopPauseTab::OpenPlayers();
    }
    if (list && (always || !native_list.load())) {
        if (game) {
            for (auto& row : rows) {
                if (row.scene && !row.scene->empty()) {
                    row.scene = CoopI18n::Place(CoopHud::PlaceName(*row.scene));
                }
            }
        }
        s.players = rows;
    }
    if (panel) {
        s.panel = CoopHook::OverlayLines();
    }
    {
        std::uint8_t self = 0;
        for (const auto& row : rows) {
            self = row.self ? row.number : self;
        }
        s.map = MapScene(s.markers.has_value(), self);
        CoopMapIcons::Publish(s.map ? CoopDraw::MapMarks(*s.map) : CoopMapIcons::Frame{});
        if (g_map_native.load()) s.map = nullptr;   // (the game's own icons show them: nothing drawn)
    }
    return s;
}

CoopDraw::Scene DrawScene() {
    g_present_scene_ms.store(SteadyMs(), std::memory_order_relaxed);
    std::lock_guard lock(g_scene_mutex);
    return BuildScene();
}

// owner5b-u1 (the owner's owner5b run, symptom 8): a Longshot that never asks for the scene (v4: patches-v4 has no
// hos_coop_draw* bridge, so DrawScene never ran) still needs its per-frame steps (BuildScene): without them the form
// strip could never show (StripCanShow stayed false, so holding the left stick in took P1's toggle: the default form
// at once), the party HUD had no blocks and free play was never stamped. The game's thread, each frame before
// NativeStep, only while Hookshot's present thread has not asked for kPresentSceneMs; nothing is drawn.
static void SceneStep() {
    const std::uint64_t now = SteadyMs();
    const bool presents = now - g_present_scene_ms.load(std::memory_order_relaxed) < kPresentSceneMs;
    static bool stepping = false;
    if (std::exchange(stepping, !presents) == presents) {
        LOG_INFO(Core, "coop: scene: {}", presents
            ? "Hookshot's present thread builds it again (hos_coop_draw): the game's thread leaves it"
            : "no draw from Hookshot (no hos_coop_draw on this Longshot): the banner, form strip, party HUD and free "
              "play are stepped on the game's thread (NativeStep)");
    }
    if (presents) return;
    std::unique_lock lock(g_scene_mutex, std::try_to_lock);
    if (!lock.owns_lock()) return;   // (the present thread builds it just now)
    (void)BuildScene();
    static std::optional<bool> said_strip;
    if (const bool can = g_native_chat.load(); said_strip != can) {
        said_strip = can;
        LOG_INFO(Core, "coop: forms: strip can show = {} (from NativeStep)", can ? "yes" : "no (no native banner)");
    }
}

void HistoryKeyPress(std::uint32_t vk, bool repeat) {
    // (a player who bound H to a game button keeps it: the key goes on to the game)
    if (g_on && !repeat && HistoryKey() != 0 && vk == HistoryKey()) g_replay_ask = true;
}

bool TypeKey(std::uint32_t vk, bool repeat) {
    // The pause menu's Multiplayer page's field, while it is typed into: every key is its own, the ones it does not
    // use too (a letter comes again as its character, TypeChar), so none opens the chat box or the cheats panel.
    if (CoopPauseTab::Key(vk, repeat) || CoopPauseTab::KeysTaken()) {
        return true;
    }
    if (CoopPause::Key(vk, repeat)) {   // the Multiplayer tab's field, while it is typed into
        return true;
    }
    if (!g_on) {
        return false;
    }
    const bool hidden = ChatBoxHidden();   // (ui-known-0130: T under the - menu is the game's, no box behind it)
    // (P3: Tab's players, asked before the lock: the hook takes the network's lock)
    const bool channels = g_chat_log_mode.load();
    std::optional<std::vector<std::uint8_t>> targets;
    if (channels && vk == CoopChatBox::kKeyTab) targets = CoopHook::WhisperTargets();
    std::lock_guard lock(g_box_mutex);
    const TypingSaid said_typing;  // (after the lock: says the box's state before the lock goes)
    HideChatBox(hidden);
    g_box.SetChannels(channels);
    if (targets) g_box.SetTargets(std::move(*targets));
    // The cheats panel (F8, LICHII_COOP_CHEATS=1) when it is open or the chat box is not.
    // Release kits have no panel (coop_debug_panels.h): F8 opens nothing and takes no keys.
    if (CoopDebugPanels::kOn && (g_cheats.open() || (!g_box.open() && CoopCheats::On()))) {
        const auto rows = CheatRows();
        if (g_cheats.Key(vk, repeat, rows.size())) {
            GiveChosen(rows);
            return true;
        }
    }
    if (!g_box_key_set) {  // LICHII_COOP_CHAT_KEY: the key that opens the box (T unless set), until the tab sets one
        g_box_key_set = true;
        UseChatKey(Env("LICHII_COOP_CHAT_KEY"));
    }
    if (const std::uint64_t next = g_box_key_next.exchange(kNoChatKey); next != kNoChatKey) {
        g_box.SetOpenKey(static_cast<std::uint32_t>(next));   // (after the variable: the tab's choice wins)
    }
    const bool taken = g_box.Key(vk, repeat);
    if (auto text = g_box.TakeSend()) {
        // (Trial of Courage P0: /trial with LICHII_COOP_TRIAL_DEV=1 only, done here; anything else as before)
        // (P3: "To Saria" sends a private line; a command typed there is still a command)
        const std::uint8_t peer = g_box.peer();
        if (peer != 0 && (*text)[0] != '/') {
            g_box.Sent(CoopHook::SendWhisper(peer, *text));   // (not sent: the notice says why)
        } else {
            g_box.Sent(CoopHook::SendTypedChat(*text));   // (LocalCommands first; not sent: the notice says why)
        }
    }
    return taken;
}

bool TypeChar(std::uint32_t byte) {
    if (CoopPauseTab::KeysTaken()) {   // the pause menu's Multiplayer page's field (ASCII only: a room name, a password)
        CoopPauseTab::Char(byte < 0x80 ? byte : 0);
        return true;
    }
    if (!g_on) {
        return false;
    }
    std::lock_guard lock(g_box_mutex);
    const TypingSaid said_typing;
    if (!CoopPause::KeysTaken() && !g_box.open() && !g_cheats.open()) {
        return false;
    }
    const std::uint32_t cp = FromCodePage(byte);
    if (cp == 0) {
        return true;
    }
    if (CoopPause::Char(cp)) {
        return true;
    }
    if (g_cheats.open()) {
        return g_cheats.Char(cp, CoopChatBox::Utf8(cp));
    }
    return g_box.Char(cp);
}

bool Mouse(float fx, float fy, int event) {
    if (!g_on || event < HOS_COOP_MOUSE_MOVE || event > HOS_COOP_MOUSE_WHEEL_DOWN) {
        return false;
    }
    std::lock_guard lock(g_box_mutex);
    // fix-chat-scroll-0144: the wheel over the open chat box with the chat log on scrolls the session's chat (Solo, a
    // closed box or the log off: not taken, the host's wheel as before).
    if ((event == HOS_COOP_MOUSE_WHEEL_UP || event == HOS_COOP_MOUSE_WHEEL_DOWN) && g_box.open() &&
        g_chat_log_mode.load()) {
        return g_box.Wheel(event == HOS_COOP_MOUSE_WHEEL_UP ? 1 : -1);
    }
    if (!g_cheats.open()) {
        return false;
    }
    const auto rows = CheatRows();
    const float w = g_drawn_w.load(), h = g_drawn_h.load();
    std::optional<std::size_t> row;
    if (w > 0 && h > 0) {
        CoopDraw::CheatsView v;  // its layout only: how many rows, whether a result line shows
        v.rows.resize(rows.size());
        v.result = CoopCheats::LastResult();
        row = CoopDraw::CheatsRowAt(w, h, v, fx * w, fy * h);
    }
    static constexpr CoopCheatsPanel::Mouse kWhat[] = {CoopCheatsPanel::Mouse::kMove, CoopCheatsPanel::Mouse::kLeft,
                                                      CoopCheatsPanel::Mouse::kWheelUp,
                                                      CoopCheatsPanel::Mouse::kWheelDown};
    const bool taken = g_cheats.Pointer(kWhat[event], row, rows.size());
    GiveChosen(rows);
    return taken;
}

void SetChatKey(const std::string& key) {
    const std::string k = key.empty() ? std::string("T") : key;
    if (const auto vk = CoopChatBox::ParseOpenKey(k)) {
        g_box_key_next.store(*vk);   // (no g_box_mutex here: see g_box_key_next)
        LOG_INFO(Core, "coop: chat box key: {} (from the Multiplayer tab)", *vk == 0 ? std::string("off") : k);
        WarnSameAsHistoryKey(*vk);
    } else {
        LOG_WARNING(Core, "coop: chat key {} is not a letter, a digit, F1 to F12 or off; the key stays", k);
    }
}

// (a menu's typing ended by Enter or Esc: kept until that key is let go, as the chat box does. The pause page's
// Enter went on to the game as its own key and shut the pause menu, a test run 2026-11-20)
static std::atomic<bool> g_menu_keys_release{false};

bool ChatOpen() {
    std::lock_guard lock(g_box_mutex);
    return g_box.open() || g_cheats.open();
}

bool KeysTaken() {
    if (CoopPauseTab::KeysTaken() || CoopPause::KeysTaken()) {
        g_menu_keys_release = true;
        return true;
    }
    if (g_menu_keys_release.load()) {
        if (AsyncDown(0x0D) || AsyncDown(0x1B)) return true;
        g_menu_keys_release = false;
    }
    if (!g_on) {
        return false;
    }
    std::lock_guard lock(g_box_mutex);
    const bool closing = AsyncDown(0x0D) || AsyncDown(0x1B);
    const bool box = g_box.KeysTaken(closing);
    const bool cheats = g_cheats.KeysTaken(closing || AsyncDown(CoopCheatsPanel::kKeyToggle));
    return box || cheats;
}

// This game's controller and keyboard (coop_input.h): longshot.exe's patch 0015 exports the choice; the kit's
// LICHII_COOP_PAD and LICHII_COOP_KEYBOARD set it. Applied before co-op may turn itself off, so two games on one PC
// keep their own pads either way (the choice stays in the exe). An exe without patch 0015: every pad counts.
void UseInputSelect() {
    CoopInput::Exports e;
    // (host_sym first, the exe after: coop_host_sym.h)
    e.select = reinterpret_cast<decltype(e.select)>(CoopHostSym::Find("hos_coop_input_select"));
    e.pad_name = reinterpret_cast<decltype(e.pad_name)>(CoopHostSym::Find("hos_coop_input_pad_name"));
    CoopInput::Bind(e);
    std::vector<std::string> warnings;
    const auto s = CoopInput::FromValues(Env("LICHII_COOP_PAD"), Env("LICHII_COOP_KEYBOARD"), &warnings);
    for (const auto& w : warnings) {
        LOG_WARNING(Core, "coop: {}", w);
    }
    CoopInput::Apply(s);
    if (!CoopInput::Available()) {
        if (s != CoopInput::Setting{}) {
            LOG_WARNING(Core, "coop: this Hookshot cannot choose a controller (patch 0015): every pad counts");
        }
        return;
    }
    LOG_INFO(Core, "coop: controller {}, keyboard {}", CoopInput::PadValue(s.pad), CoopInput::KeyboardValue(s.keyboard));
}

// Why nothing may choose the title's buttons for the player now (nullptr: free): co-op is hosting, joining, in a
// session or the host's save is on its way. Skip title screen's hold (hos_coop_title_hold) and the code mods' choice
// (mod API v2) ask it.
const char* TitleHoldWhy() {
    CoopTitleMenu::SkipTitleInput in;
    HosCoopStatus st{};
    st.size = sizeof st;
    HostMenu().Status(&st);
    in.host_state = st.state;
    in.session_live = CoopSave::SessionLive();
    in.save_coming = CoopSave::HostSaveComing();
    in.save_wait = CoopTitle::SaveWaitWaiting();
    in.trial_asked = CoopPause::TrialAsked();
    return CoopTitleMenu::SkipTitleHold(in);
}

bool Start(const HosCoopApi* api) {
    if (api == nullptr || api->version != HOS_COOP_API_VERSION || api->size < kFirstApiSize) {
        return false;
    }
    g_api = api;
    CoopHostSym::Bind(api);   // (design-longshot4-p4 R1: the host's functions by name, before any finder below)
    // (design-form-buttons-0143 phase 4: the Forms button help warns when Sprint moved B onto the push-to-talk key)
    CoopFormsSwitch::SetTalkKey([]() -> std::uint32_t {
        const CoopVoice::Settings voice = CoopVoice::Get();
        return voice.mode == coop::voice::Mode::off ? 0u : voice.key;
    });
    for (const std::string& line : CoopStartMerge::TakeBootLog()) {   // (hos_coop_before_mods's, before the log was up)
        CoopRuntime::Log(line);
    }
    g_build = api->main_build_id != nullptr ? api->main_build_id : "";
    if (!BuildSupported(g_build)) {
        LOG_WARNING(Core, "coop: {}", CoopGameBuild::LogRefusal(g_build));
        g_api = nullptr;
        return false;
    }
    LOG_INFO(Core, "coop: Hookshot module, game build {}, main at {:#x}{}", g_build.substr(0, 16), api->main_base,
             HasPadButtons(api) ? "" : "; this Hookshot gives no pad word (own Ocarina notes not sent: build it again)");
    // Started without the kit's launcher: its coop-options.ini switches still count.
    CoopTitle::ApplyKitOptions();
    // Row 219 (#84): the one-time placements the kit's start lists beside the mods (merge_tables.py one_time_keys),
    // read by the hook when a session starts. The mods folder as Longshot's loader finds it (v4: <profile>/mods,
    // where merge_tables.py --profile writes the list; LoaderModsDir).
    if (Env("LICHII_COOP_ONE_TIME_KEYS").empty()) {
        CoopFiles::SetEnv("LICHII_COOP_ONE_TIME_KEYS",
                          CoopFiles::Utf8Path(CoopProfileMods::LoaderModsDir(CoopRuntime::GameDir()) / CoopPickups::kOneTimeFile));
    }
    // design-enhanced-enemies-shared 5: the custom enemies' bases, listed beside the mods the same way (enemy_bases).
    if (Env(CoopEnemyBase::kEnv).empty()) {
        CoopFiles::SetEnv(CoopEnemyBase::kEnv,
                          CoopFiles::Utf8Path(CoopProfileMods::LoaderModsDir(CoopRuntime::GameDir()) / CoopEnemyBase::kFile));
    }
    // design-enhanced-enemies-squadala-side-0153: the enemy files' hashes and cloned shots, listed there too (enemy_set).
    // Read here as well as at a session's start, so a game played alone says in its log what it has.
    if (Env(CoopEnemySet::kEnv).empty()) {
        CoopFiles::SetEnv(CoopEnemySet::kEnv,
                          CoopFiles::Utf8Path(CoopProfileMods::LoaderModsDir(CoopRuntime::GameDir()) / CoopEnemySet::kFile));
    }
    if (CoopEnemySet::Load(Env(CoopEnemySet::kEnv))) {
        for (const std::string& line : CoopEnemySet::Lines()) LOG_INFO(Core, "coop: enemies: {}", line);
    }
    // fix-local-coop-profile-files-0141 (row 543): what this game's start merge said (each v4 profile's game runs its
    // own: coop_start_merge.h), for the hook's refusal lines when the list or our Link's LiftableRef is missing.
    if (Env(CoopPickups::kStartMergeOutEnv).empty()) {
        if (const auto profile = CoopProfileMods::ProfileFromEnv(); !profile.empty()) {
            CoopFiles::SetEnv(CoopPickups::kStartMergeOutEnv,
                              CoopFiles::Utf8Path(CoopStartMerge::OutFile(CoopStartMerge::Home(CoopRuntime::GameDir()), profile)));
        }
    }
    // Original game (coop_original.h): the module stays off, all of it, and Longshot's F1 menu gets one tab with the
    // switch alone, so the player can turn it back.
    // The mods list in step with the switch first (CoopOriginal::Sync: a list an older kit wrote, the switch set or
    // taken out by hand in coop-options.ini; report 266), for the next start: Longshot read the list before the module.
    const auto options = CoopTitle::KitOptionsFile();
    const bool original = options && CoopOriginal::OnIn(CoopTitle::ReadKitOptions());
    const bool v4_profile = !Env(CoopProfileMods::kProfileEnv).empty();
    if (options && !v4_profile) {   // (v4: profile.json, put in step by hos_coop_before_mods at boot, coop_start_merge.h)
        bool changed = false;
        std::string why;
        if (!CoopOriginal::Sync(CoopProfileMods::LoaderModsDir(CoopRuntime::GameDir()), original, changed, why)) {
            LOG_WARNING(Core, "coop: original game: the mods list is not in step with the switch: {}", why);
        } else if (changed) {
            LOG_INFO(Core, "coop: original game {}: the mods list put in step with it (from the next start)",
                     original ? "on" : "off");
        }
    }
    if (original) {
        g_original.Open(*options, CoopProfileMods::LoaderModsDir(CoopRuntime::GameDir()));
        g_original_on = true;
        LOG_INFO(Core, "coop: original game ({}): the module stays off; F1's \"Original game\" tab turns it back",
                 CoopFiles::Utf8Path(*options));
        g_api = nullptr;
        return false;
    }
    UseInputSelect();
    // (the map's players and names as coop-options.ini says, now that ApplyKitOptions put them in the process's
    // variables: read at the module's load they missed the kit's options without the kit's launcher, 2026-11-20)
    g_map_players.store(!EnvOff("LICHII_COOP_MAP"));   // (the same for the map's players and names)
    g_map_names.store(!EnvOff("LICHII_COOP_MAP_NAMES"));
    CoopHook::SetNameTags(!EnvOff("LICHII_COOP_NAME_TAGS"));   // (player-markers-toggle-0144: the same)
    CoopAimStick::Seats::SetAll(CoopAimStick::FromKey(Env("LICHII_COOP_AIM_STICK")));   // (design-n64-aim-stick-0152)
    CoopDpad::SetChoices(CoopDpadSlots::Read(Env("LICHII_COOP_DPAD")));   // (the D-pad page)
    SetEnemyHearts(EnvOn("LICHII_COOP_ENEMY_HEARTS"));   // (design-enemy-health-display P3: off unless the line says 1)
    SetChatBackground(EnvOn("LICHII_COOP_CHAT_BACKGROUND"));   // (Chat background: off unless the line says 1)
    SetPartyBar(EnvOn("LICHII_COOP_PARTY_BAR"));   // (Party health: hearts unless the line says 1)
    CoopFiles::CheckName();  // never the PC's user or PC name as the co-op name (coop_name_privacy.h), before coop.ini is read
    const auto ini = CoopFiles::CoopIni();
    std::vector<std::string> errors;
    // The Multiplayer tab (patch 0004's Hookshot and later, or HOS_COOP_MENU=1): the module stays loaded with co-op idle
    // until the player hosts or joins from the tab (coop_pause.h, hos_coop_host.h).
    const bool menu = EnvOn("HOS_COOP_MENU") || TitleMenuPossible(api, Env("LICHII_COOP_TITLE_MENU"));
    const CoopHook::Settings at_start = CoopHook::LoadSettings(ini, errors);
    const bool server = at_start.enabled();
    for (const auto& e : errors) {
        LOG_WARNING(Core, "coop: {}", e);
    }
    if (!menu && !server) {
        CoopHook::Start();  // logs why co-op is off
        g_api = nullptr;
        return false;
    }
    if (!server) {
        LOG_INFO(Core, "coop: no server in coop.ini: co-op idle until Host or Join on the menu's Multiplayer tab");
    }
    // The same switches that make the emulator put its cave in.
    CoopLook::AgreeStartTunic();  // your start tunic from the pack's files, before the puppets read it (coop_look.h)
    if (CoopCoreSwitches::Puppets() || EnvOn("LICHII_COOP_DEBUG_PUPPET")) {
        CoopPuppetConfig::Configure(PerceivedSafe());  // as the emulator's cave (coop_puppet_config.h)
    }
    CoopPackNotice::Enable(CoopPuppetConfig::HasPack());  // no pack: the chat says so once (coop_pack_notice.h)
    // design-no-pack-visible-players-0143 phase 2: a pack made while this game runs: "your puppet pack is ready" once.
    CoopPackNotice::SetPackWaiting([] { return CoopProfileMods::PackWaiting(CoopRuntime::GameDir()); });
    // The kit's start file sets OOT_COOP_KIT_START (play.ps1, start.sh, the autotest). Without it (and not Nucleus
    // Co-op, which starts each game its own way) the chat says to use Start Squadala (player report 225).
    const bool direct = !EnvOn("OOT_COOP_KIT_START") && !CoopLook::NucleusWrote(CoopFiles::ReadText(ini));
    CoopPackNotice::EnableDirect(direct);
    if (direct) {
        LOG_WARNING(Core, "coop: the game was not started with Start Squadala (the kit's start file): the title and the chat say so");
    }
    // design-epona-native-seat-0144: LICHII_COOP_HORSE_SEAT holds another player's horse copy (coop_ride.h).
    g_hold = EnvOn("LICHII_COOP_OBJECTS_AI_HOLD") || EnvOn("LICHII_COOP_HORSE_SEAT");
    CoopLinkSound::SetProbe(EnvOn("LICHII_COOP_DEBUG_SOUND"));  // every user's sounds named once in the log
    // Flags through the game's own functions (coop_flag_native.h): its writes as events from the applier's wrap, ours
    // through its setters on the calc thread. LICHII_COOP_FLAG_EVENTS=0 / LICHII_COOP_FLAG_SETTERS=0: as on the
    // emulator (the table diff, writes into the game's queues).
    CoopFlagNative::Counts().events_on.store(Env("LICHII_COOP_FLAG_EVENTS") != "0");
    g_flag_setters.store(Env("LICHII_COOP_FLAG_SETTERS") != "0");
    coop::host::GameFlags::use_calls(g_flag_setters.load() ? &CoopFlagNative::Calls() : nullptr);
    LOG_INFO(Core, "coop: flags: the game's writes {}, our writes {}",
             CoopFlagNative::Counts().events_on.load() ? "as events from its applier (patch 0005's wrap)"
                                                       : "by reading the tables (LICHII_COOP_FLAG_EVENTS=0)",
             g_flag_setters.load() ? "through the game's setters on its calc thread"
                                   : "into the game's queues (LICHII_COOP_FLAG_SETTERS=0)");
    // Row 63: the host's Gold Skulltula choice (coop-options.ini gold_skulltulas) before co-op starts, so a Host.bat
    // start, the first player in, puts it in force at its welcome (lane run of 2026-11-23: read later, it was lost).
    // The menu compares with what this game started with (hearts-timer: not with what another game saved since).
    CoopPause::StartedWith(CoopFiles::ReadOptions());
    // The mods folder and the code mods (docs/mods.md) BEFORE co-op starts, as a Host or Join from the menu has them
    // (start-order-audit, 0.13.0): CoopHook::Start makes the session at once (Coop::Begin), and what the seed gives
    // has to be known by then: the seed's ids for HELLO (CoopModShare's provider, seed-gate-0130), its shops
    // (Begin's shop_sale_: the sold counters shared) and its tokens off the Skulltulas (Begin's set_tokens_anywhere,
    // row 331). Started after it, a co-op-at-start game (Join.bat, Host.bat, a server in coop.ini, Local Co-op's
    // games, row 281's rejoin) played a seed with shops without them shared. Nothing in the mods' start needs the
    // session (its chat and rejoin calls are asked later; the code mods start at the first frame).
    CoopModsRuntime::Start();
    // Seed gate: a provider is set by now; this only makes a join wait should the mods ever start later again.
    CoopModShare::ExpectProvider();
    CoopHook::Start();
    g_on = true;
    // A session that came with the start (coop.ini's server: Join.bat) gets the Steam way as the menu's joins do. The
    // kit's Join.bat with an invite code goes through its join helper on 127.0.0.1 and leaves this variable set.
    if (server && !LocalCoopSeat() &&
        CoopSteamLink::WayForStart(at_start.server, !Env("OOT_COOP_JOIN_PASSWORD").empty(),
                                   CoopSteamLink::SteamChoice())) {
        StartSteamWay();
    }
    // (mod API v2: the menu screens' calls) A code mod's button choice waits while co-op is busy at the title, unless
    // the player pressed A on the title's first button just before: then it is theirs (Save Profiles' file select
    // takes that A and presses Continue for the file picked; refused, the player was left at the title).
    CoopModsRuntime::SetGame(api, [] {
        const char* why = TitleHoldWhy();
        if (why != nullptr && CoopTitle::PlayerChoseLately()) {
            static std::atomic<const char*> said{nullptr};
            if (said.exchange(why) != why) {
                LOG_INFO(Core, "coop: mods: a mod's button choice goes through while {}: the player pressed A on the "
                               "title's first button just before",
                         why);
            }
            return static_cast<const char*>(nullptr);
        }
        return why;
    });
    CoopTitle::Init(api);
    CoopPauseTab::Init(api);   // the pause menu's Multiplayer tab (patch 0030)
    CoopPauseWorld::Init(api);   // row 299's PauseMgr probe (test only: the bridge asks)
    CoopEventRun::Init(api);     // design-pause-run-v2 phase 1: events stop only their own cast (patch 0067)
    CoopLongshotSettings::Init(api);   // Longshot's own settings for the Settings tab (patch 0032; none from an older Hookshot)
    CoopLocalPace::Init(api);   // rows 436 + 83: the local pace's hold (patch 0071's frame_cap; none from an older Hookshot)
    CoopPause::Init(at_start);
    CoopTestInput::SetMenuOpener(CoopPause::TestMenu);   // (the autotest's menu step; only a commands file asks it)
    CoopTeleport::SetMenuProbe(GameMenuCovers);   // teleport-load-0130: no map change event under a game menu
    CoopPlaytest::Start(g_system, CoopRuntime::GameDir());   // the play-test bridge: off unless LICHII_COOP_PLAYTEST_PORT
    CoopLook::StartModule();  // the look chosen in the pause menu (coop_look.h)
    return true;
}

void LocalProbe();   // (below)
void NaviGlowFrame();   // (below)
void EnemyHpFrame();    // (below)
void LocalLayer(void* ctx);   // (below)
void DressCharacters(void* ctx);   // (below)

// A test's view of the menus (LICHII_COOP_TEST_STATE=1 only): coop-test-state.txt in the game's folder, 5 times a
// second: the pause page, the title, co-op's menu. No lock of ours held (each part takes its own).
std::atomic<uint64_t> g_test_pad_came{0}, g_test_pad_got{0};   // (hos_coop_pad's, for TestState)
// (each stage's last pad with buttons: our page's, the mods' hold, the title's, down but not out's; TestState)
std::atomic<uint64_t> g_test_st_page{0}, g_test_st_hold{0}, g_test_st_title{0}, g_test_st_dbno{0};
void TestState() {
    static const bool on = [] {
        const char* v = std::getenv("LICHII_COOP_TEST_STATE");
        return v != nullptr && v[0] == '1';
    }();
    if (!on) return;
    static std::uint64_t next = 0;
    const std::uint64_t now = static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
    if (now < next) return;
    next = now + 200;
    const std::string line = fmt::format("{} {} mp_page={} keys_taken={} host_started={} pad_came={:#x} pad_got={:#x} st_page={:#x} st_hold={:#x} "
                                         "st_title={:#x} st_dbno={:#x} t={}\n",
                                         CoopPauseTab::TestState(), CoopTitle::TestState(),
                                         static_cast<int>(CoopPause::NativePage()), CoopPause::KeysTaken() ? 1 : 0,
                                         CoopPause::HostStarted() ? 1 : 0, g_test_pad_came.load(), g_test_pad_got.load(),
                                         g_test_st_page.load(), g_test_st_hold.load(), g_test_st_title.load(),
                                         g_test_st_dbno.load(), now);
    const std::filesystem::path p = CoopRuntime::GameDir() / "coop-test-state.txt";
    if (FILE* f = std::fopen(p.string().c_str(), "wb")) {
        std::fwrite(line.data(), 1, line.size(), f);
        std::fclose(f);
    }
}

// Row 500 Part B (design-fix-500b s5.2 + rca-ui-heap-0132 s5.2, coop_ui_heap.h): `coop: memory: ui screens' heap ...`
// (the parent heap every screen heap comes out of: class, name, size, free, largest block) and `coop: memory: screen heap
// "<name>" <N> KB` / `... gone` for each child heap (one per made screen) that came, changed or went since the last time.
// Called off the frame only: from the once-a-minute memory thread and from ui_heap_read, started at each scene load's
// start. Plain guest reads (no lock of the game's, no game call, no write); build e0f3ccfa only; a failed read = no line;
// child lines at most kUiHeapChildLinesMax a run (then one line saying so). Solo too.
static constexpr int kUiHeapChildLinesMax = 3000;
static void UiHeapLog(bool at_load) {
    if (g_api == nullptr || CoopRuntime::MainBuildHex().rfind("e0f3ccfaf50065ae", 0) != 0) {
        return;
    }
    static std::mutex mutex;
    static std::vector<CoopUiHeap::Child> last;
    static int child_lines = 0;
    std::lock_guard lock(mutex);
    const auto read = [](std::uint64_t a, void* out, std::size_t n) { return CoopRuntime::Read(a, out, n); };
    const CoopUiHeap::Reading heap = CoopUiHeap::Read(read, CoopRuntime::MainBase());
    const std::string line = CoopUiHeap::Line(heap);
    if (line.empty()) {
        return;
    }
    LOG_INFO(Core, "coop: memory: {}{}", at_load ? "at a scene load's start: " : "", line);
    std::vector<CoopUiHeap::Child> now;
    if (child_lines > kUiHeapChildLinesMax || !CoopUiHeap::Children(read, heap, now)) {
        return;
    }
    for (const std::string& child : CoopUiHeap::ChildLines(last, now)) {
        if (++child_lines > kUiHeapChildLinesMax) {
            LOG_INFO(Core, "coop: memory: screen heap lines stop here ({} this run)", kUiHeapChildLinesMax);
            break;
        }
        LOG_INFO(Core, "coop: memory: {}", child);
    }
    last = std::move(now);
}

// design-joint-budget-0153 phase 0 (coop_joint_log.h): `coop: physics: constraints N of 3584, most M (world 0); ...`, how
// full the game's physics joint tables are; once a run each a line when a world passed 2500 and 3200. Called off the
// frame only, as UiHeapLog. Plain guest reads; build e0f3ccfa only; a failed read = no line. Solo too.
static void JointLog(std::string_view when) {
    if (g_api == nullptr || CoopRuntime::MainBuildHex().rfind("e0f3ccfaf50065ae", 0) != 0) {
        return;
    }
    static std::mutex mutex;
    static CoopJointLog::Marks marks;
    std::lock_guard lock(mutex);
    const CoopJointLog::Reading r = CoopJointLog::Read(
        [](std::uint64_t a, void* out, std::size_t n) { return CoopRuntime::Read(a, out, n); }, CoopRuntime::MainBase());
    if (const std::string line = CoopJointLog::Line(r); !line.empty()) {
        LOG_INFO(Core, "coop: physics: {}{}", when, line);
    }
    for (const std::string& line : marks.Passed(r)) {
        LOG_INFO(Core, "coop: physics: {}", line);
    }
    // fix-crash-havok-oom-0152 (coop_step_memory_log.h): `coop: physics: step memory N KB in use of N KB held, most N KB,
    // limit 10240 KB (world 0); ...`, what each physics world took from the physics heap for its steps; a warning once a
    // run when a world holds more than the game's limit (and at 2, 4, 8 times it); the line is kept for the next crash
    // record's note. Same reads, same gate, solo too.
    static CoopStepMemoryLog::Marks step_marks;
    const CoopStepMemoryLog::Reading s = CoopStepMemoryLog::Read(
        [](std::uint64_t a, void* out, std::size_t n) { return CoopRuntime::Read(a, out, n); }, CoopRuntime::MainBase());
    if (const std::string line = CoopStepMemoryLog::Line(s); !line.empty()) {
        LOG_INFO(Core, "coop: physics: {}{}", when, line);
        CoopStepMemoryLog::TheLast().Set(line);
    }
    for (const std::string& line : step_marks.Passed(s)) {
        LOG_WARNING(Core, "coop: physics: {}", line);
    }
}

// fix-crash-placement-stack-0152 (coop_scene_heap_log.h): `coop: memory: scene heap free N KB, largest block N KB of N KB, N
// heaps in it; its parent ...`: `always` once a minute and at a load's start and end; else (twice a second while a scene
// loads) only a new scene heap and its first read under 1 MB. Every read is kept for the next crash record's note. Called off
// the frame only; plain guest reads; build e0f3ccfa only; a failed read = no line. Solo too.
static void SceneHeapLog(std::string_view when, bool always) {
    if (g_api == nullptr || CoopRuntime::MainBuildHex().rfind("e0f3ccfaf50065ae", 0) != 0) {
        return;
    }
    const CoopSceneHeapLog::Reading r = CoopSceneHeapLog::Read(
        [](std::uint64_t a, void* out, std::size_t n) { return CoopRuntime::Read(a, out, n); }, CoopRuntime::MainBase());
    const std::string say = CoopSceneHeapLog::TheWatch().Sample(r);
    if (const std::string line = always ? CoopSceneHeapLog::Line(r) : say; !line.empty()) {
        LOG_INFO(Core, "coop: memory: {}{}", when, line);
    }
}

// fix-trial-powers-0152 (coop_copies_heap_log.h): `coop: memory: copies' heap "ActorInstanceHeap" free N KB, ...; since the
// load: lowest free N KB with N copies, ...`. Off the frame only; plain guest reads; build e0f3ccfa only.
static void CopiesHeapLog(bool always) {
    if (g_api == nullptr || CoopRuntime::MainBuildHex().rfind("e0f3ccfaf50065ae", 0) != 0 || CoopNativeUi::SceneLoading()) {
        return;
    }
    std::vector<std::uint64_t> copies;
    for (const auto& [key, actor] : CoopSpawn::TheDirector().Live()) copies.push_back(actor);
    const CoopCopiesHeapLog::Reading r = CoopCopiesHeapLog::Read(
        [](std::uint64_t a, void* out, std::size_t n) { return CoopRuntime::Read(a, out, n); }, CoopRuntime::MainBase(),
        CoopRuntime::MainBase() + CoopPuppet::addr::kActorManagerPtr, copies);
    if (const std::string line = CoopCopiesHeapLog::TheWatch().Sample(r, always); !line.empty()) {
        LOG_INFO(Core, "coop: memory: {}", line);
    }
}

// Rows 436 + 83 (coop_local_pace.h): this game is in play for the local pace's log line: past the title and not in a scene
// load (Sequence_IsLoadingBanc, as the native UI's scene load below keeps it each frame: no second guest read). Once a
// second, solo too.
static bool LocalPaceInPlay() {
    return g_api != nullptr && !CoopTitle::Up() && !CoopNativeUi::SceneLoading();
}

void Frame(void* ctx, int site) {
    if (g_original_on) {
        return;   // (original game: not even the window's title)
    }
    if (site == HOS_COOP_SITE_FRAME) {
        // design-copy-context-0142: stale notes marked, the per-60 s "copy ctx" lines (none while nothing happened).
        for (const std::string& line : CoopCopyCtx::TheTable().OnFrame(SteadyMs())) LOG_INFO(Core, "coop: {}", line);
        // design-native-copies-uses-0144 U3 (N-U4): the aim camera watch's line, only after a copy aimed.
        if (auto aim = CoopNativeInput::TheAimWatch().Line(SteadyMs())) LOG_INFO(Core, "coop: {}", *aim);
    }
    if (site == HOS_COOP_SITE_FRAME) {
        // The play-test bridge's hold (docs/playtest.md): first, before any co-op work and with no lock of ours held,
        // so a held frame has not run at all and nothing else waits on it. Off: one atomic load.
        CoopPlaytest::AtFrame();
        CoopPauseWorld::NoteFrame();  // (how old a menu's last update is, in frames)
        CoopGameClock::NoteFrame();   // the game's clock: one frame ran (coop_game_clock.h), solo too
    }
    CoopWindowBrand::Tick(CoopRuntime::GameDir());  // the window's title and icon, co-op on or idle (solo too)
    CoopLocalPace::Tick(site == HOS_COOP_SITE_FRAME, LocalPaceInPlay);  // rows 436 + 83: games sharing this PC (solo too)
    if (site == HOS_COOP_SITE_FRAME) {  // row 271: this game's memory once a minute, solo too (coop_host_menu.h)
        // Row 292: read on a thread of its own, never in the frame. fps-spike-0121: counters only; the heap walk froze
        // the whole game even off the frame, so it runs only for a memory hunt (OOT_COOP_MEMORY_HEAPS=1).
        static std::uint64_t next_memory_ms = 0;
        static CoopOffFrame::Slot memory_read;
        if (CoopHostMenu::MemoryLineDue(SteadyMs(), next_memory_ms)) {
            memory_read.Start([] {
                std::string text = CoopHostMenu::ProcessMemoryText();
                if (CoopHostMenu::MemoryHeapsOn()) {
                    text += "; " + CoopHostMenu::ProcessHeapsText();
                }
                LOG_INFO(Core, "coop: memory: {}", text);
                // Issue #242: the PC's free commit and our per-actor tables (coop_mem_probe.h); and once per low
                // spell, the player is told the PC is nearly out of memory (the log and, in a session, the chat).
                const std::optional<std::uint64_t> commit_free = CoopHostMenu::CommitFreeMb();
                LOG_INFO(Core, "coop: {}", CoopMemProbe::Line(commit_free, CoopMemProbe::Read()));
                static CoopMemProbe::LowCommit low;   // (this Slot runs one job at a time)
                if (commit_free) CoopBodyCount::SetCommitFree(*commit_free);   // row 953: for the warning
                // Row 953: what co-op keeps in the game (nothing in solo: no line).
                if (const CoopBodyCount::Counts bodies = CoopBodyCount::Read(); bodies.Any()) {
                    LOG_INFO(Core, "coop: {}", CoopBodyCount::Line(bodies));
                }
                if (commit_free) {
                    if (auto warning = low.Check(*commit_free)) {
                        LOG_WARNING(Core, "coop: memory: low: {}", *warning);
                        CoopMemProbe::PostNotice(std::move(*warning));
                    }
                }
                UiHeapLog(false);   // row 500 Part B: the UI screens' heap, on this same off-frame thread
                JointLog("");       // design-joint-budget-0153: the physics joint tables' fill, same thread
                SceneHeapLog("", true);   // fix-crash-placement-stack-0152: the running scene's heap, same thread
                CopiesHeapLog(true);      // fix-trial-powers-0152: our copies' heap, same thread
            });
        }
        // fix-crash-placement-stack-0152: the scene's heap twice a second while a scene loads, off the frame.
        static std::uint64_t next_scene_heap_ms = 0;
        static CoopOffFrame::Slot scene_heap_read;
        if (CoopNativeUi::SceneLoading() && SteadyMs() >= next_scene_heap_ms) {
            next_scene_heap_ms = SteadyMs() + 500;
            scene_heap_read.Start([] { SceneHeapLog("while a scene loads: ", false); });
        }
    }
    if (site == HOS_COOP_SITE_FRAME) {
        CoopCrashNote::Frame(g_on);   // row 1313: the boss brains in the next crash record (emptied once co-op is off)
    }
    if (!g_on) {
        return;
    }
    if (site == HOS_COOP_SITE_FRAME) {
        CoopFrameClock::Note();  // jitter-b: the game frame the next present reads (coop_frame_clock.h)
        {
            // Row 953: a warning (a problem line) once our bodies or the game's actor list run high, or an actor of
            // ours was left untracked, before a physics step can run out of its scratch memory (coop_body_count.h).
            static CoopBodyCount::Rise body_rise;
            if (auto warning = body_rise.Check(SteadyMs(), CoopBodyCount::Read())) {
                LOG_WARNING(Core, "coop: {}", *warning);
            }
        }
        {   // fix-trial-powers-0152: our copies' heap four times a second, off the frame
            static std::uint64_t next_copies_heap_ms = 0;
            static CoopOffFrame::Slot copies_heap_read;
            if (SteadyMs() >= next_copies_heap_ms) {
                next_copies_heap_ms = SteadyMs() + 250;
                copies_heap_read.Start([] { CopiesHeapLog(false); });
            }
        }
        CoopModsRuntime::Frame();
        CoopVoiceGameMic::Poll();   // (row 229) Longshot's Insert-menu microphone, for the voice's Default
        CoopPause::Tick();   // the Multiplayer tab's follow-ups, also while the menu is closed
        CoopRogueModule::Frame();   // (Trial of Courage P0: LICHII_COOP_TRIAL_DEV=1 only; else returns at once)
        TestState();         // (LICHII_COOP_TEST_STATE=1 only)
        CoopLook::Frame();   // a look chosen in the pause menu, once it closed
        NaviGlowFrame();     // (row 316) each Navi's halo in her player's glow, for patch 0054's wrap
        EnemyHpFrame();      // design-enemy-health-display P0: our Z-target's life, logged only
        LocalProbe();
        if (ctx != nullptr) LocalLayer(ctx);
        if (ctx != nullptr) DressCharacters(ctx);
    }
    if (site == HOS_COOP_SITE_PRESENT && !g_present_seen.exchange(true)) {
        LOG_INFO(Core, "coop: Hookshot calls co-op at each present (loads and pause included)");
    }
    if (site != HOS_COOP_SITE_PRESENT && g_world_version.load() == 0) {
        // A Hookshot built without patch 0005 never says hello (one with it does at the first hooked function the game
        // runs): say so once, some thousand frame hooks in.
        static std::atomic<std::uint32_t> frames{0};
        if (frames.fetch_add(1) == 3600) {
            LOG_WARNING(Core, "coop: world hooks: hookshot.exe has not said hello yet: built without patch 0005, or no "
                              "hooked game function ran so far (until it does: no pause counters, no flag events)");
        }
    }
    const FrameWork w = WorkAt(site, g_present_seen.load());
    if (w.on_frame) {
        // crash-age-0130: one OnFrame at a time (OnFrameGate, coop_hookshot.h): the frame site's last call can still
        // be running when the presents' first ones come.
        static OnFrameGate gate;
        static std::atomic<std::uint32_t> skipped{0};
        if (gate.TryEnter()) {
            CoopHook::OnFrame(g_system);
            gate.Leave();
        } else if (skipped.fetch_add(1) == 0) {
            LOG_INFO(Core, "coop: a {} call of the frame work skipped: the other site's was still running",
                     site == HOS_COOP_SITE_PRESENT ? "present" : "frame");
        }
    }
    if (w.calls && ctx != nullptr) {
        {  // party-hud-crash-c126: which listed screens are live (CoopNativeUi::ScreenLive), before any screen work this
           // frame: the game's own scene load (Sequence_IsLoadingBanc, read as CoopStuckLoad does: coop_hook.cpp
           // StuckLoadFrame; on through the boot, the title and every load) and patch 0018's running screens and HUD.
            static const std::uint32_t loading_hash = coop::host::flag_hash("Sequence_IsLoadingBanc");
            CoopHook::EmulatorMemory memory(g_system.ApplicationMemory(), CoopRuntime::MainBase());
            const bool loading = coop::host::GameFlags(memory).get_bool(loading_hash).value_or(false);
            const bool was_up = CoopNativeUi::GameUiUp();
            if (CoopNativeUi::SceneLoading() != loading) {
                LOG_INFO(Core, "coop: native ui: scene load {} (Sequence_IsLoadingBanc): {}", loading ? "began" : "ended",
                         loading ? "no screen's layout is called into until it ends"
                                 : "screens handed out once the game's HUD screen has run");
                if (loading) {   // row 500 Part B: the UI screens' heap as the load starts, read off the frame
                    static CoopOffFrame::Slot ui_heap_read;
                    ui_heap_read.Start([] {
                        UiHeapLog(true);
                        JointLog("at a scene load's start: ");   // (the scene left: its fill at the end)
                        SceneHeapLog("at a scene load's start: ", true);
                        CoopSceneHeapLog::TheWatch().NewLoad();
                        CoopCopiesHeapLog::TheWatch().NewLoad();
                    });
                } else {
                    static CoopOffFrame::Slot joint_read;
                    joint_read.Start([] {
                        JointLog("at a scene load's end: ");
                        SceneHeapLog("at a scene load's end: ", true);
                    });
                }
            }
            CoopNativeUi::SetSceneLoading(loading);
            CoopEventRun::Frame();   // design-pause-run-v2: the kept latch sees every load's start and end
            {   // rows 860 890 (coop_scene_flow.h): the scene flow for the to-title gates, and the game patch 0090's count
                static const std::uint32_t control_hash = coop::host::flag_hash("Sequence_ControlInEvent");
                static const std::uint32_t on_event_hash = coop::host::flag_hash("ChangeBancOnEvent");
                const bool waits = coop::host::GameFlags(memory).get_enum(control_hash) ==
                                   std::optional<std::uint32_t>(on_event_hash);
                CoopSceneFlow::SetFlow(CoopSceneFlow::Flow{loading, waits});
                CoopSceneFlow::PollGuard();
            }
            // party-hud-crash-c126-6: the title's menu up is no play scene either (a title reached from play by the pause
            // menu's Title Screen has no scene load: the HUD and panel screens co-op knew are freed under it).
            static bool title_said = false;
            const bool title = CoopTitle::Up();
            if (title != title_said) {
                title_said = title;
                LOG_INFO(Core, "coop: native ui: the title's menu is {}", title
                             ? "up: no play scene, no screen is called into until play is back"
                             : "gone: screens handed out once the game's HUD screen has run");
            }
            CoopNativeUi::SetTitleUp(title);
            const auto menu = CoopMapPage::MenuState();
            std::optional<std::vector<std::uint64_t>> running;
            std::optional<bool> hud_runs;
            if (menu && menu->screens_known) {   // (row 141's struct: the running screens and the HUD's ran time)
                running.emplace(menu->screens.begin(), menu->screens.begin() + menu->screen_count);
                hud_runs = menu->HudRuns();
            }
            CoopNativeUi::SetRunningScreens(std::move(running), hud_runs);
            if (CoopNativeUi::GameUiUp() != was_up) {
                LOG_INFO(Core, "coop: native ui: the game's play UI {}", !was_up
                             ? "is up (patch 0018's HUD screen ran since the load): its screens are live"
                             : "is down (a scene load or the title): no screen is live");
            }
            static bool said_unknown = false;
            if (!hud_runs && !std::exchange(said_unknown, true)) {
                LOG_WARNING(Core, "coop: native ui: this Longshot's patch 0018 does not say which screens run: no screen is "
                                  "called into (the native chat, the party HUD and the balloons wait)");
            }
        }
        RunFlagSetters(ctx);
        LogFlagNative();
        {  // rows 63/76: the game's own HUD refresh after co-op wrote a dungeon item (coop_map_refresh.h). Patch 0018
           // runs it at the HUD screen's own next update: never on a stored screen pointer.
            const auto now_ms = static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
                                                               std::chrono::steady_clock::now().time_since_epoch())
                                                               .count());
            if (CoopMapRefresh::TheRefresher().Due(now_ms)) CoopMapPage::AskHudRefresh();
            if (CoopMapRefresh::TheRefresher().TakeCapped()) {   // rows 363 / 360 (map-blink-363)
                LOG_INFO(Core, "coop: map refresh: {} asked since the last load: no more until the game's own next refresh "
                               "(a room or scene load, the Map page), so the map does not blink",
                         CoopMapRefresh::TheRefresher().WindowAsks());
            }
        }
        RunCalls(ctx);
        RequestHostAutoSave(ctx);   // (only when a guest's ask opened a round: CoopSave::TakeSaveRequest)
        SceneStep();                // owner5b-u1: the scene's per-frame steps when Hookshot never draws (v4)
        NativeStep(ctx);            // chat in the game's own message window and banner (coop_native_ui.h)
        NativeTags(ctx);            // the name tags on the game's balloons (coop_native_tags.h)
        LogBossNative();
        LogDarkLinkMirror();
        LogBossFight();  // fix-528 phase 1
        LogBossOrders();
        LogBossShooter();
        ShooterProbe();
        DropProbe();
        StanceFrame();   // design-battle-stance-per-player-0142 P1
        LogBossShots();
        CoopMapPage::Frame(ctx, g_api);   // the Map page's panes, found once while the game plays
        if (const auto menu = CoopMapPage::MenuState()) {  // minimap-b: the drop log's menu state (patch 0018)
            coop::host::map_drop_log().set_menu(menu->menu_open, menu->map_page);
        }
    }
}

// (CREATE_FROM's caller and create argument until that thread's CREATE_REQUEST)
thread_local std::uint64_t t_create_from = 0;
thread_local std::uint64_t t_create_arg = 0;
// (CREATE_REQUEST's verdict until that thread's CREATE_STOP)
thread_local bool t_create_stop = false;
// (SHOOT_FROM's shooter until that thread's next CREATE_REQUEST; used only for
// the create the shoot code itself makes, by its return address)
thread_local std::uint64_t t_shooter = 0;
constexpr std::uint64_t kShootCreateReturn = 0xc17300;  // (after the bl at main+0xc172fc)
// (LIFE_STEP's verdict for its component until that step's LIFE_STOPS: past its own life stops)
thread_local std::uint64_t t_life_pass = 0;
// (that pass is a death's: only then LIFE_STOPS keeps the revive away)
thread_local bool t_life_pass_dies = false;
// (LIFE_STOPS passed for this component: that step's death keeps no revive, LIFE_REVIVE)
thread_local std::uint64_t t_life_dead = 0;

// design-drop-owner-roll-0142 phase 1: the verdict for one common drop create (CoopDrops::VerdictOf). The maker is
// read from the create's caller frame (CoopDrops::Makers::InFrame, a guess until the phase 0 'dropprobe' lines are
// read). A stop sets t_create_stop; a pass by a shared maker notes our roll's source.
void DropVerdict(const char* name, std::uint64_t arg, const float (&place)[3]) {
    const auto found = CoopDrops::TheMakers().InFrame(
        [](std::uint64_t at, void* out, std::size_t n) { return CoopRuntime::Read(at, out, n); }, arg);
    const CoopDrops::Verdict v = CoopDrops::VerdictOf(found ? &found->row : nullptr);
    static std::atomic<int> said{0};
    if (found && said.fetch_add(1) < 40) {
        LOG_INFO(Core,
                 "coop: drops: owner-roll guess: {} created with shared thing {:#x} at arg{:+#x} in its caller's frame: "
                 "{} ({}) (confirm: the 'coop: dropprobe: drop create' lines name the dying thing at that arg slot on "
                 "both games; overturn: another slot or none; switch LICHII_COOP_DROPS_OWNER_ROLL=0)",
                 name, found->address, found->offset, CoopDrops::VerdictName(v),
                 CoopDrops::StopsCreate(v, CoopDrops::IsSupply(name)) ? "stopped"
                 : CoopDrops::Stops(v)                                ? "kept as its player's own"
                                                                      : "rolled here");
    }
    const bool supply = CoopDrops::IsSupply(name);
    if (CoopDrops::StopsCreate(v, supply)) {
        t_create_stop = true;
        return;
    }
    if (found) {
        CoopDrops::TheMakers().NoteRoll({name, {place[0], place[1], place[2]}, found->row.id, CoopDrops::SteadyMs(),
                                         !CoopDrops::Stops(v), v == CoopDrops::Verdict::owned});
    }
}

// design-child-ids-0142 phase 2: the maker of a holder child's create, read from the create's caller frame as the drop
// verdict reads a drop's (a guess until the phase 0 'child-probe' lines are read). A copy maker's own fill is stopped.
void ChildVerdict(const char* name, std::uint64_t arg) {
    const auto found = CoopDrops::TheMakers().InFrame(
        [](std::uint64_t at, void* out, std::size_t n) { return CoopRuntime::Read(at, out, n); }, arg);
    if (!found) {
        return;  // no shared maker in the frame: the objects layer's slot rules (hold, refuse) decide after the create
    }
    const bool stop = CoopChildProbe::StopsChildCreate(name, found->row.name, found->row.owned, found->row.awaited != 0);
    static std::atomic<int> said{0};
    if (said.fetch_add(1) < 40) {
        LOG_INFO(Core,
                 "coop: child-slot guess: {} created by shared {} {:#x} at arg{:+#x} in its caller's frame: {} (confirm: "
                 "the 'coop: child-probe: child' line names that maker for it; overturn: another maker or none; switch "
                 "LICHII_COOP_CHILD_SLOTS=0)",
                 name, found->row.name, found->address, found->offset,
                 stop ? "a copy's own fill, stopped"
                      : (found->row.owned ? "ours, made"
                                          : (found->row.awaited != 0 ? "the owner's announced child, made to bind"
                                                                     : "not its holder's maker, made")));
    }
    if (stop) {
        t_create_stop = true;
    }
}

// The world hooks (patch 0005): the game's C hands its world events here instead of into caves and guest rings.
int World(std::uint32_t event, std::uint64_t a, std::uint64_t b) {
    if (!g_on) {
        return 0;
    }
    switch (event) {
    case HOS_COOP_WORLD_HELLO: {
        // (the first patch 0005 sent a = 0: level 1, with the flag applier's wrap)
        const WorldLevel level = HelloLevel(a, b);
        g_world_wraps.store(level.wraps);
        // Row 11: the native player's wraps are known only now (this hello, a module worker thread); a verdict at
        // the module's start read an empty mask and turned it off in every game (rc3 smoke, 0.13.0).
        CoopNativePlayerGame::SetWrapsPresent(CoopPlayerInput::WrapsIn(level.wraps));
        SetBossNative();
        SetCopyCtx();
        SetBossOrders();
        SetBossShooter();
        SetShooterProbe();
        SetBossShots();
        if (g_world_version.exchange(level.version) != level.version) {
            LOG_INFO(Core, "coop: down but not out: the crawl's room check {}",
                     WrapIn(HOS_COOP_WRAP_CRAWL_ROOM) ? "wrapped (a downed child keeps crawling)"
                                                      : "not wrapped in this hookshot.exe (patch 0046)");
            LOG_INFO(Core, "coop: down but not out: the game's attention pick {}",
                     WrapIn(HOS_COOP_WRAP_ATTENTION_PICK) ? "wrapped (a downed child is offered the game's crawl)"
                                                          : "not wrapped in this hookshot.exe (patch 0051)");
            LOG_INFO(Core, "coop: down but not out: the game's crawl move step {}",
                     WrapIn(HOS_COOP_WRAP_CRAWL_TURN) ? "wrapped (a downed child's crawl turns with the stick)"
                                                      : "not wrapped in this hookshot.exe (patch 0055)");
            CoopDbno::Body::TheCrawl().SetSteerWrapped(WrapIn(HOS_COOP_WRAP_STEER_MOVE));
            LOG_INFO(Core, "coop: down but not out: the game's mover {}",
                     WrapIn(HOS_COOP_WRAP_STEER_MOVE) ? "wrapped (a downed Link held lying moves with the stick)"
                                                      : "not wrapped in this hookshot.exe (patch 0056)");
            LOG_INFO(Core, "coop: down but not out: the game's play request {}",
                     WrapIn(HOS_COOP_WRAP_POSE_PLAY) ? "wrapped (a downed Link's lying pose is held)"
                                                     : "not wrapped in this hookshot.exe (patch 0049)");
            LOG_INFO(Core, "coop: down but not out: the game's other play request {}",
                     WrapIn(HOS_COOP_WRAP_POSE_PLAY_2) ? "wrapped (the Player's own Move does not stand a held Link up)"
                                                       : "not wrapped in this hookshot.exe (patch 0057)");
            LOG_INFO(Core, "coop: puppets: the game's equip from our save {}",
                     WrapIn(HOS_COOP_WRAP_EQUIP_SKIP)
                         ? "wrapped (our copies of Link keep their players' gear)"
                         : "not wrapped in this hookshot.exe (patch 0058): a copy's gear is worn again once if replaced");
            CoopPuppet::ItemStepWrapped(WrapIn(HOS_COOP_WRAP_ITEM_STEP));   // (design-carry-slot P2)
            LOG_INFO(Core, "coop: puppets: the game's selected-item step {}",
                     WrapIn(HOS_COOP_WRAP_ITEM_STEP)
                         ? "wrapped (my item switch leaves another player's held item in their hands)"
                         : "not wrapped in this hookshot.exe (patch 0066): a held piece my item switch takes off is worn again");
            LOG_INFO(Core, "coop: puppets: the game's saved item read {}",
                     WrapIn(HOS_COOP_WRAP_ITEM_READ)
                         ? "wrapped (another player's Link aims and holds by their own item)"
                         : "not wrapped in this hookshot.exe (patch 0098): another player's aim/hold pose follows my item");
            LOG_INFO(Core, "coop: down but not out: the game's slot play {}",
                     WrapIn(HOS_COOP_WRAP_POSE_SLOT) ? "wrapped (the Player's own state steps do not stand a held Link up)"
                                                     : "not wrapped in this hookshot.exe (patch 0059)");
            CoopDbno::Body::TheCrawl().SetCameraWrapped(WrapIn(HOS_COOP_WRAP_CRAWL_CAMERA));
            LOG_INFO(Core, "coop: down but not out: the game's camera switcher {}",
                     WrapIn(HOS_COOP_WRAP_CRAWL_CAMERA)
                         ? "wrapped (a downed Link's Crawl view is set on the game's thread)"
                         : "not wrapped in this hookshot.exe (patch 0064): no Crawl view for a downed Link");
            LOG_INFO(Core, "coop: event run: the game's pause of one actor {}",
                     WrapIn(HOS_COOP_WRAP_EVENT_PAUSE) && WrapIn(HOS_COOP_WRAP_EVENT_PAUSE_QUICK)
                         ? "wrapped (with World runs in force, an event stops only its own cast)"
                         : "not wrapped in this hookshot.exe (patch 0067): events stop the world as in solo");
            LOG_INFO(Core, "coop: native player: the Player's event veto vote {}",
                     WrapIn(HOS_COOP_WRAP_EVENT_VETO)
                         ? "wrapped (another player's copy never holds our NPC talks, signs and chests)"
                         : "not wrapped in this hookshot.exe (patch 0069): a native copy refuses our NPC talks and chests");
            // design-form-unlock-counts 2b (review-0140-k): credits add 1 only with the gate (else 1 while 0).
            CoopEnemyFormsUnlock::SetCountGate(WrapIn(HOS_COOP_WRAP_KILL_COUNT));
            LOG_INFO(Core, "coop: enemy forms: the game's kill count add {}",
                     WrapIn(HOS_COOP_WRAP_KILL_COUNT)
                         ? "wrapped (no kill counts in the Boss Rush hall, for a copy, or with another enemy's hit)"
                         : "not wrapped in this hookshot.exe (patch 0070): every death the game counts adds a kill");
            CoopPose::SetWorldWrap(WrapIn(HOS_COOP_WRAP_POSE_WORLD));
            LOG_INFO(Core, "coop: pose: the skeletons' world build {}",
                     WrapIn(HOS_COOP_WRAP_POSE_WORLD)
                         ? "wrapped (the others' poses are written after the copies' own AS, before their matrices)"
                         : "not wrapped in this game (patch 0082, patches-v4 0033): poses at the first SVC, form copies none");
            LOG_INFO(Core, "coop: navi pos: Navi's fly-to point {}",
                     WrapIn(HOS_COOP_WRAP_NAVI_POS)
                         ? "wrapped (another player's body counts as an enemy there: she flies over their head)"
                         : "not wrapped in this hookshot.exe (patch 0075): she waits beside another player's face");
            LOG_INFO(Core, "coop: navi pick: Navi's own pick {}",
                     WrapIn(HOS_COOP_WRAP_NAVI_PICK)
                         ? "wrapped (another player's body our ZL lock does not hold: she goes on to the next target)"
                         : "not wrapped in this hookshot.exe (patch 0086): she waits by our Link on another player's body");
            LOG_INFO(Core, "coop: world hooks: hookshot.exe has level {} (this module {}), wraps {:#x}{}", level.version,
                     HOS_COOP_WORLD_VERSION, level.wraps,
                     level.version < HOS_COOP_WORLD_VERSION ? ": an older Hookshot build, some hooks are missing" : "");
            if ((level.wraps >> HOS_COOP_WRAP_SOUND_EMIT & 1) == 0) {
                LOG_INFO(Core, "coop: this Hookshot has no sound wrap (patch 0014): our Link's sounds are not sent");
            }
            if ((level.wraps >> HOS_COOP_WRAP_NAVI_GLOW & 1) == 0) {
                LOG_INFO(Core, "coop: this Hookshot has no navi glow wrap (patch 0054): every Navi's halo stays the "
                               "game's colour");
            }
            if (CoopPlaytest::On() && (level.wraps >> HOS_COOP_WRAP_PANE_TEXT & 1) == 0) {
                LOG_INFO(Core, "coop: playtest: this Hookshot has no pane text wrap (patch 0041): `text` stays empty");
            }
            if (CoopPlaytest::On() && (level.wraps >> HOS_COOP_WRAP_PANE_BODY & 1) == 0) {
                LOG_INFO(Core, "coop: playtest: this Hookshot has no pane body wrap (patch 0042): a talk's box text "
                               "is not in `text`");
            }
        }
        {
            // Patch 0024: the game's own save loads (docs/flags.md, "A load window"). All three wraps, or the old signs.
            const bool loads = (level.wraps >> HOS_COOP_WRAP_SAVE_LOADED & 1) != 0 &&
                               (level.wraps >> HOS_COOP_WRAP_SAVE_LOAD_START & 1) != 0 &&
                               (level.wraps >> HOS_COOP_WRAP_TEMP_LOAD_START & 1) != 0 &&
                               (level.wraps >> HOS_COOP_WRAP_GAME_OVER_SAVE & 1) != 0;
            if (CoopSave::NativeSaveLoads() != loads || !loads) {
                LOG_INFO(Core, "{}", loads ? "coop: save loads: the game's own load nodes tell every save load (patch 0024)"
                                           : "coop: save loads: this Hookshot has no save-load wraps (patch 0024): a save "
                                             "load is guessed from the flags and the title");
            }
            CoopSave::SetNativeSaveLoads(loads);
        }
        return 1;
    }
    case HOS_COOP_WORLD_COUNTER_START: {  // (coop_counters.h: the Objects walk reads the ring)
        CoopCounters::TheHostRing().Push(a);
        static std::atomic<bool> said{false};
        if (!said.exchange(true)) {
            LOG_INFO(Core, "coop: world hooks: first pause counter start from hookshot.exe (node {:#x})", a);
        }
        return 1;
    }
    case HOS_COOP_WORLD_NODE_START: {  // (patch 0029, hos_coop_nodes.h: coop_world.h's NodeStarts; the Objects walk
                                       // looks a pushed block's node up there, FindBlockNode)
        CoopWorld::TheNodeStarts().Push(a, b);
        static std::atomic<bool> said{false};
        if (!said.exchange(true)) {
            LOG_INFO(Core, "coop: world hooks: first AI node start from hookshot.exe (node {:#x}, actor {:#x})", a, b);
        }
        return 1;
    }
    case HOS_COOP_WORLD_GAUGE_INTAKE:            // (patch 0074, hos_coop_gauge_intake.h; design-fix-496 G1: a, b = our
    case HOS_COOP_WORLD_GAUGE_REFRESH_INTAKE: {  // C's int32 life and max, in hookshot.exe's memory, just read by the
                                                 // heart gauge: 17 its per-frame update, 18 its refresh)
        if (event == HOS_COOP_WORLD_GAUGE_INTAKE && CoopLifeGauge::TheFormGauge().SeeUpdate()) {
            LOG_INFO(Core, "coop: enemy form: form gauge: intake hook seen (site 1)");
        }
        auto* life = reinterpret_cast<std::int32_t*>(static_cast<std::uintptr_t>(a));
        auto* max = reinterpret_cast<std::int32_t*>(static_cast<std::uintptr_t>(b));
        const std::int32_t link_life = life ? *life : -1, link_max = max ? *max : -1;
        if (CoopLifeGauge::TheFormGauge().Intake(life, max)) {
            LOG_INFO(Core, "coop: enemy form: form gauge: the heart gauge takes the form's {} of {} in (Link's {} of {}; "
                           "patch 0074)", *life, *max, link_life, link_max);
        }
        return 1;
    }
    // The actor events (patch 0007, hos_coop_actors.h; coop_actor_events.h:
    // the Objects step drains them on the frame hook). Only reads here.
    case HOS_COOP_WORLD_SHOOT_FROM: {  // (a: its first 8 bytes are the shooter's actor)
        std::uint64_t actor = 0;
        t_shooter = a != 0 && CoopRuntime::Read(a, &actor, sizeof actor) ? actor : 0;
        return 1;
    }
    case HOS_COOP_WORLD_CREATE_FROM: {  // (just before CREATE_REQUEST, on this thread)
        t_create_from = a;
        t_create_arg = b;
        return 1;
    }
    case HOS_COOP_WORLD_CREATE_REQUEST: {
        CoopActorEvents::Event e;
        e.kind = CoopActorEvents::Kind::Create;
        e.flags = CoopActorEvents::Ours(t_own_call, t_copy_game) ? CoopActorEvents::kOwn : 0;
        e.a = a;
        e.b = b;
        e.from = std::exchange(t_create_from, 0);
        const std::uint64_t arg = std::exchange(t_create_arg, 0);
        std::uint64_t text = 0;  // (x1: its first 8 bytes point at the name; on the caller's stack: read now)
        // The ring keeps 31 bytes of the name; the stop rules below need it whole
        // (boss-larva-0116: Enemy_DungeonBoss_Dodongo_SpawnBabyDodongo is 42, so a
        // copy King Dodongo's own spawner was never stopped). The rest is read
        // apart, so a name near the end of its memory still gives its first 31.
        char name[64] = {};
        if (a != 0 && CoopRuntime::Read(a, &text, sizeof text) && text != 0 &&
            CoopRuntime::Read(text, name, 31)) {
            if (std::memchr(name, 0, 31) == nullptr && !CoopRuntime::Read(text + 31, name + 31, sizeof name - 32)) {
                name[31] = 0;
            }
            e.SetName(name);
        }
        float place[3] = {};
        if (arg != 0 && CoopRuntime::Read(arg, place, sizeof place)) {
            for (int i = 0; i < 3; ++i) {
                std::memcpy(&e.place[i], &place[i], 4);
            }
        }
        // design-drop-owner-roll-0142 phase 0: a drop kind's create, read now (the caller's stack is live only here).
        if (DropProbeOn() && name[0] != 0 && CoopDrops::IsDrop(name)) {
            CoopDropProbe::TheQueue().Push(CoopDropProbe::Look(
                [](std::uint64_t at, void* out, std::size_t n) { return CoopRuntime::Read(at, out, n); }, name, e.from,
                CoopRuntime::MainBase(), arg, place, (e.flags & CoopActorEvents::kOwn) != 0));
        }
        // A copy enemy's own shot is not made at all (coop_enemy_shots.h):
        // the owner's game fires, and its shot comes as a copy, which is
        // one of our own creates and never stopped.
        // The shooter is the one the game's shoot code named, when this is
        // that code's own create; any other create is judged by its place.
        const std::uint64_t shooter = std::exchange(t_shooter, 0);
        const bool shot = e.from != 0 && e.from == CoopRuntime::MainBase() + kShootCreateReturn;
        // fix-scene-stuck-partner-0152: a scene's own cast is never refused, nor judged as a minion, a drop or a child:
        // the event asks once and would wait for it for good (coop_actor_events.h EventCastCreate).
        const bool event_cast =
            e.from >= CoopRuntime::MainBase() && CoopActorEvents::EventCastCreate(e.from - CoopRuntime::MainBase());
        if (event_cast) {
            e.flags |= CoopActorEvents::kEventCast;
        }
        const bool judged = !event_cast && !CoopActorEvents::Ours(t_own_call, t_copy_game) && name[0] != 0;
        t_create_stop = judged &&
                        (CoopEnemyShots::StopAtCreate(name, {place[0], place[1], place[2]}, shot ? shooter : 0) ||
                         // Native boss sync: a copy boss's own minion (the owner's comes as a copy).
                         CoopBossNative::TheTable().CopyMakes(CoopObjects::MinionMaker(name)));
        // design-drop-owner-roll-0142 phase 1: a common drop (rupees, fairies) is rolled only by its thing's roller;
        // a copy's own roll is stopped here, before the actor exists. Our roller's roll notes its source for DROP_SPAWN.
        // Phase 2: a supply roll (hearts, magic, ammo: the player's own stock) is never stopped; its verdict says
        // whether our game is its roller (announced with its source) or keeps it only if the roller's is that kind.
        if (!t_create_stop && judged &&
            CoopDrops::IsDrop(name) && CoopDrops::OwnerRollOn()) {
            DropVerdict(name, arg, place);
        }
        // design-child-ids-0142 phase 2: a copy maker's own fill of a holder (Littles, Leevers, Gohma's eggs, Meg's
        // decoys ...) is stopped before it exists; the owner's child comes by its slot and is made here by name.
        if (!t_create_stop && judged &&
            CoopChildProbe::ChildSlotsOn() && CoopChildProbe::IsHolderChild(name)) {
            ChildVerdict(name, arg);
        }
        // Twinrova hand-over: her bullets are made here once and woken later; their handles are kept
        // (coop_boss_shots.h). b: where the game keeps the request.
        if (!t_create_stop && CoopBossShots::IsBullet(name) && CoopBossShots::TheTable().On()) {
            CoopBossShots::TheTable().KeepBullet(b, name);
        }
        if (t_create_stop) {
            e.flags |= CoopActorEvents::kStopped;
        }
        CoopActorEvents::TheRing().Push(e);
        return 1;
    }
    case HOS_COOP_WORLD_CREATE_STOP: {  // (a: our C's uint32, in hookshot.exe's memory)
        auto* stop = reinterpret_cast<std::uint32_t*>(static_cast<std::uintptr_t>(a));
        if (stop != nullptr && std::exchange(t_create_stop, false)) {
            *stop = 1;
        }
        return 1;
    }
    case HOS_COOP_WORLD_DELETE_REQUEST: {
        CoopActorEvents::Event e;
        e.kind = CoopActorEvents::Kind::Delete;
        e.flags = CoopActorEvents::Ours(t_own_call, t_copy_game) ? CoopActorEvents::kOwn : 0;
        e.a = a;
        e.b = b;
        CoopActorEvents::TheRing().Push(e);
        return 1;
    }
    case HOS_COOP_WORLD_LIFE_STEP: {  // (b: our C's int32 sum, in hookshot.exe's memory)
        auto* sum = reinterpret_cast<std::int32_t*>(static_cast<std::uintptr_t>(b));
        if (sum == nullptr) {
            return 0;
        }
        // The game's own negative sum stays the game's: clamped here as its step clamps it (main+0x49dcbc), so the
        // heal path below writes only a raise of ours (CoopActorEvents::EntrySum, review-b212-2).
        *sum = CoopActorEvents::EntrySum(*sum);
        if (!CoopActorEvents::LifeStepSeen().exchange(true, std::memory_order_relaxed)) {
            LOG_INFO(Core, "coop: actors: the game's Life step calls the module (patch 0007): hits go in through it");
        }
        // replay-handle-0122 (B #214): first, the hit replay's own table notes whether this Life's step took our last
        // replay into it, by the step's copy of the record it took (CoopHitReplay::Replayer::StepRan): TakenId below
        // and in the walk read it. No game word holds an id of ours.
        std::uint32_t replay_taken = CoopHitReplay::kNoId;
        const auto taken_copy = CoopHitReplay::ReadTakenCopy(a, CoopRuntimeRead);
        if (taken_copy) {
            replay_taken = CoopObjects::ReplayStepRan(
                a, *taken_copy, [](std::uint64_t at, void* out, std::size_t n) { return CoopRuntime::Read(at, out, n); },
                [](std::uint64_t at, const void* in, std::size_t n) { return CoopRuntime::Write(at, in, n); });
        }
        // design-rogue-item-upgrades-0144 P4 (U2): a hit the game counts 0 (our hook's tip, a nut's flash, an enemy's
        // strike on our shield or Nayru's Love) is a new take with the game's own sum 0; the rogue Life step below never
        // sees it (it returns at sum <= 0). Only while such an item row is owned (one load otherwise).
        if (taken_copy && CoopRogueItemsGame::WatchesZero()) {
            CoopRogueItemsGame::SeeTake(
                a, *sum, CoopHitReplay::Fingerprint(*taken_copy), replay_taken != CoopHitReplay::kNoId,
                [a] { return CoopHitReplay::ResolveLifeAttacker(a, CoopRuntimeRead); },
                [a] {
                    std::uint32_t word = 0;
                    CoopRuntimeRead(a + CoopHitReplay::kHitRecord + 4 * CoopHitReplay::kRecStrength, &word, sizeof word);
                    return word;
                });
        }
        // Row 230: our own Link's hits, read here, where its step has them (scream-diag-230, 2026-11-23). A scream
        // (no life) reaches this step too (sum 0). The walk hands them to the Sync (CoopObjects::NoteOurLinkStepHit).
        // A new hit is a new copy of the record the step took last (Life+0x1b20.., CoopHitReplay::Fingerprint; the
        // attack id alone repeats across hits of one attack, review-b213-1) in a step that did not take our replay.
        // build-pvp-guard-reaction-p3 (coop_pvp_native.h OurGuardWord / CopyGuardWords): the game's guard-type word on
        // the Life the game would have written it on, for a strike that crossed the wire; the game's own selectors play
        // the reaction. What we found is put back.
        static std::atomic<std::uint32_t> guard_word_lines{0};
        const auto read_guard_word = [a](CoopPvpNative::GuardWord* w) {
            return CoopRuntime::Read(a + CoopPvpNative::kLifeDefenderGuardType, &w->type, sizeof w->type) &&
                   CoopRuntime::Read(a + CoopPvpNative::kLifeGuardWordFlags, &w->flags, sizeof w->flags);
        };
        const auto write_guard_word = [a](const CoopPvpNative::GuardWord& w) {
            return CoopRuntime::Write(a + CoopPvpNative::kLifeDefenderGuardType, &w.type, sizeof w.type) &&
                   CoopRuntime::Write(a + CoopPvpNative::kLifeGuardWordFlags, &w.flags, sizeof w.flags);
        };
        if (a != 0 && a == CoopDbno::OurLifeComponent() && CoopPvpNative::TheOurGuardWord().Busy()) {
            // The victim: our Link plays the game's guard (GuardSuccess) for one step after a guarded strike.
            static const std::uint32_t defender_word = CoopPvpNative::FirstTables().guard_words.defender;
            if (CoopPvpNative::GuardWord found; read_guard_word(&found)) {
                const auto act = CoopPvpNative::TheOurGuardWord().Step(a, found, defender_word);
                if (act.step != CoopPvpNative::WordStep::none && write_guard_word(act.words) &&
                    guard_word_lines.fetch_add(1, std::memory_order_relaxed) < 64) {
                    if (act.step == CoopPvpNative::WordStep::write) {
                        LOG_INFO(Core, "coop: pvp: guard word: our Link def {} -> {} for strike {} (was flag {:#04x})",
                                 found.type, act.words.type, act.seq, found.flags);
                    } else {
                        LOG_INFO(Core, "coop: pvp: guard word: our Link def {} -> {} restored (strike {})", found.type,
                                 act.words.type, act.seq);
                    }
                }
            }
        }
        if (a != 0 && a == CoopDbno::OurLifeComponent()) {
            if (replay_taken != CoopHitReplay::kNoId) {
                // fix-pvp-gate-closed-hits-0142: our replay dealt its strike: nothing is owed for a copy's sword to
                // carry any more (the replay names no player: every owed take).
                CoopPvpNativeGame::OwedSettled(0);
            }
            static std::atomic<std::uint64_t> last_life{0};
            static std::atomic<std::uint64_t> last_print{CoopHitReplay::kNoPrint};
            CoopHitReplay::Record rec{};
            const bool read = taken_copy.has_value();
            const std::uint64_t id = read ? CoopHitReplay::Fingerprint(*taken_copy) : CoopHitReplay::kNoPrint;
            const bool same_life = last_life.exchange(a, std::memory_order_relaxed) == a;  // (else: first sight)
            const std::uint64_t before = read ? last_print.exchange(id, std::memory_order_relaxed) : id;
            if (read && same_life && before != id && replay_taken == CoopHitReplay::kNoId &&
                CoopRuntime::Read(a + CoopHitReplay::kHitRecord, rec.data(), sizeof rec)) {
                // PvP gap 4 (coop_pvp_native_game.h OnOurLinkStep): a hit of another player's copy's sword in our
                // own game is noted as that player's credit, or refused (sum 0) while its gate is closed. Our own
                // replay of a strike (the Mover's, CoopObjects::HurtOurLinkNative) never reaches here: its step
                // took our replay (replay_taken), and it names no attacker (CoopHitReplay::Hit::attacker) either.
                // The record's attacker word is a handle (CoopHitReplay::ResolveAttacker): the actor the game
                // takes.
                const std::uint64_t attacker = CoopHitReplay::ResolveAttacker(rec, CoopRuntimeRead);
                std::optional<std::int32_t> life_before;
                std::uint64_t value = 0;
                std::int32_t life = 0;
                if (CoopRuntime::Read(a + CoopDbno::kLifeValueEntry, &value, sizeof value) && value != 0 &&
                    CoopRuntime::Read(value + 8, &life, sizeof life)) {
                    life_before = life;
                }
                // design-form-grab phase 2 step 4 (NG5): our own form's bite ("...ToPlayer") naming our own hidden
                // Link is refused (sum 0), as OnOurLinkStep refuses a closed gate's; said once per hold.
                // A Heroes vs Villains Villain has no life of his own: no player is credited with a hit on him.
                if (CoopFormCopiesGame::RefuseOwnFormBite(attacker) || CoopHvSpiritGame::NoLifeOfOurOwn()) {
                    *sum = 0;
                } else {
                    *sum = CoopPvpNativeGame::OnOurLinkStep(attacker, *sum, life_before,
                                                            rec[CoopHitReplay::kRecStrength]);
                }
                CoopObjects::NoteOurLinkStepHit(id, rec, *sum);
            }
            if (*sum > 0 && CoopHvSpiritGame::NoLifeOfOurOwn()) *sum = 0;  // (nor does any other hit take his hearts)
        }
        // design-form-attack A1 step 4b: the hits our own form's Life takes, read here where its step has them (the
        // form's Life step is a Life step as any: TakeHits on the present thread only sees the life fall). A new record
        // (its Fingerprint moved, not our replay): the attacker the game takes is logged; our own form's own swing
        // (step 3c makes it impossible: PlayerAttack never pairs with Player) is refused with sum 0, as OnOurLinkStep
        // refuses, so it never reaches Link's hearts (fable-gate F1's fence; its line seen = 3c failed).
        if (taken_copy && a != 0 && a == CoopEnemyFormsGame::OurFormLife()) {
            static std::atomic<std::uint64_t> form_last_life{0};
            static std::atomic<std::uint64_t> form_last_print{CoopHitReplay::kNoPrint};
            static std::atomic<std::uint32_t> form_hits_said{0};
            static std::atomic<std::uint32_t> form_self_said{0};
            const std::uint64_t id = CoopHitReplay::Fingerprint(*taken_copy);
            const bool same_life = form_last_life.exchange(a, std::memory_order_relaxed) == a;
            const std::uint64_t before = form_last_print.exchange(id, std::memory_order_relaxed);
            CoopPvpNative::CopyRecord rec{};
            if (same_life && before != id && replay_taken == CoopHitReplay::kNoId &&
                CoopRuntime::Read(a + CoopHitReplay::kHitRecord, rec.data(), sizeof rec) &&
                CoopPvpNative::RecordHasAttack(rec)) {
                const std::uint64_t attacker = CoopHitReplay::ResolveLifeAttacker(a, CoopRuntimeRead);
                std::uint64_t table = 0, bsa = 0;
                const bool own = attacker != 0 &&
                                 CoopRuntime::Read(attacker + CoopBossNative::addr::kActorComponents, &table,
                                                   sizeof table) &&
                                 table != 0 &&
                                 CoopRuntime::Read(table + CoopBossNative::addr::kComponentBsa, &bsa, sizeof bsa) &&
                                 CoopEnemyFormsGame::IsForm(bsa);
                // design-form-damage D3 step 3: our form's life after this step (the life word read as our Link's
                // above, Life +0x1c10 -> +8; D19), for a Foe hit's PVP_HURT.
                const auto form_life_after = [&]() -> std::optional<std::int32_t> {
                    std::uint64_t value = 0;
                    std::int32_t life = 0;
                    if (CoopRuntime::Read(a + CoopDbno::kLifeValueEntry, &value, sizeof value) && value != 0 &&
                        CoopRuntime::Read(value + 8, &life, sizeof life)) {
                        return std::max(life - std::max(*sum, 0), 0);
                    }
                    return std::nullopt;
                };
                if (own) {
                    *sum = 0;
                    if (const auto n = ++form_self_said; n <= 8 || (n & (n - 1)) == 0) {
                        LOG_WARNING(Core, "coop: form: own swing on itself dropped (3c: must never happen; {} so far)", n);
                    }
                } else if (CoopFormCopiesGame::FoeCopyOf(attacker)) {
                    // A formed player's Foe copy hit our form: the game's own hit; PVP_HURT names them (logged there).
                    CoopFormCopiesGame::NoteFoeStepHit(attacker, *sum, form_life_after(), rec[CoopHitReplay::kRecStrength],
                                                       true);
                } else if (const auto n = ++form_hits_said; n <= 64 || (n & (n - 1)) == 0) {
                    std::uint8_t player = 0;
                    for (std::uint8_t m = 1; attacker != 0 && m <= coop::protocol::kMaxPlayers; ++m) {
                        if (CoopPuppet::TheDirector().LivePvpActor(m) == attacker) {
                            player = m;
                        }
                    }
                    if (player != 0) {
                        LOG_INFO(Core, "coop: form: hit from P{}'s copy (sum {}; {} hits so far)", player, *sum, n);
                    } else {
                        LOG_INFO(Core, "coop: form: hit from actor {:#x} (sum {}; {} hits so far)", attacker, *sum, n);
                    }
                }
            }
        }
        // design-owner5c-u10 (coop_pvp_native.h FormSwings): one judge for a form's hit, the victim's game. A _Pvp copy
        // (a Link copy, or a formed player's Foe copy: their LivePvpActor, CopyLives holds it) hit by our form or a piece
        // it holds, or by a Foe copy or its piece, takes nothing here (the sum is set to 0 at the CopyLives step below:
        // no flinch); the victim's PVP_HURT replays the game's hit on it when the hit really landed. Read only on a
        // frame with damage that is not our own replay.
        std::optional<std::uint8_t> form_former;
        // build-pvp-shield-block-p1 (coop_pvp_native.h CopyGuards): a hit of our Link or our shot on a _Pvp copy whose
        // shown guard faces us (TheCopyGuardFlags, set each frame by CoopPvpNativeGame) takes nothing either (sum 0 at
        // the CopyLives step below: no flinch); the strike still goes out with the game's count (read below) and the
        // victim's PVP_RESULT settles it (taken: the game's hit replayed then).
        std::uint8_t withhold_victim = 0;
        if (*sum > 0 && replay_taken == CoopHitReplay::kNoId && CoopPvpNative::TheCopyLives().Holds(a)) {
            CoopPvpNative::CopyRecord rec{};
            if (CoopRuntime::Read(a + CoopHitReplay::kHitRecord, rec.data(), sizeof rec) &&
                CoopPvpNative::RecordHasAttack(rec)) {
                BridgeGuest guest;
                const std::uint64_t attacker = CoopHitReplay::ResolveAttacker(rec, CoopRuntimeRead);
                form_former = CoopObjects::FormerOfAttacker(guest, attacker);
                if (!form_former) {
                    const std::uint8_t victim = CoopObjects::PvpCopyOfLife(guest, a);
                    std::array<float, 3> from{};
                    std::memcpy(from.data(), &rec[CoopHitReplay::kRecFrom], sizeof from);
                    if (victim != 0 && CoopPvpNative::TheCopyGuardFlags().Guards(victim) &&
                        CoopObjects::OurHitOnCopy(guest, attacker, from)) {
                        withhold_victim = victim;
                    }
                }
            }
        }
        // build-pvp-guard-reaction-p3: the attacker's half. A _Pvp copy whose shown guard faces us carries the game's
        // GuardSuccessRepelAttacker word while it does, so our Link's own step reads it (main+0x49f950) and plays the
        // bounce, the spark and the hit-stop as against a Stalfos' shield. Written in the copy's step whenever the flag
        // is on (not at the hit), so the order of the two Lives' steps does not matter; put back once it is off.
        if (a != 0 && (CoopPvpNative::TheCopyGuardFlags().AnyWord() || CoopPvpNative::TheCopyGuardWords().AnyHeld()) &&
            CoopPvpNative::TheCopyLives().Holds(a)) {
            static const std::uint32_t copy_word = CoopPvpNative::FirstTables().guard_words.copy;
            BridgeGuest guest;
            const std::uint8_t number = CoopObjects::PvpCopyOfLife(guest, a);
            if (CoopPvpNative::GuardWord found; number != 0 && read_guard_word(&found)) {
                const auto act = CoopPvpNative::TheCopyGuardWords().Step(
                    number, a, found, CoopPvpNative::TheCopyGuardFlags().Word(number), copy_word);
                if (act.step != CoopPvpNative::WordStep::none && write_guard_word(act.words) &&
                    act.step != CoopPvpNative::WordStep::keep &&
                    guard_word_lines.fetch_add(1, std::memory_order_relaxed) < 64) {
                    if (act.step == CoopPvpNative::WordStep::write) {
                        LOG_INFO(Core, "coop: pvp: guard word: copy P{} def {} -> {} (guards toward us)", number,
                                 found.type, act.words.type);
                    } else {
                        LOG_INFO(Core, "coop: pvp: guard word: copy P{} def {} -> {} restored", number, found.type,
                                 act.words.type);
                    }
                }
            }
        }
        // pvp-knockdown-2 (coop_pvp_native.h CopySteps): a _Pvp copy's hits, read here too, where its step has them.
        // The record holds an attack for this one frame (the next step takes the emptied slot) and the walk runs
        // every two, so the walk read half of the hits with no count, no kind and no strength. The count is the
        // Life's own word (+0x228, as the walk read it; the step's sum when unread), before anything below changes
        // the sum; a step that took our own replay is not a hit of our game's.
        if (taken_copy && CoopPvpNative::TheCopyLives().Holds(a) &&
            CoopPvpNative::TheCopySteps().Moved(a, CoopHitReplay::Fingerprint(*taken_copy),
                                                replay_taken != CoopHitReplay::kNoId)) {
            CoopPvpNative::CopyStepHit hit;
            hit.life = a;
            hit.sum = *sum;
            if (std::int32_t hurt = 0; CoopRuntime::Read(a + CoopPvpNative::kCopyLifeHurt, &hurt, sizeof hurt)) {
                hit.sum = hurt;
            }
            if (CoopRuntime::Read(a + CoopHitReplay::kHitRecord, hit.record.data(), sizeof hit.record) &&
                CoopPvpNative::RecordHasAttack(hit.record)) {
                hit.attacker = CoopHitReplay::ResolveAttacker(hit.record, CoopRuntimeRead);
                hit.withheld = withhold_victim != 0;
                CoopPvpNative::TheCopySteps().Note(hit);
            }
        }
        // anim-sync-all P3 (coop_horse_hit.h): another player's horse copy's hits, noted here as a _Pvp copy's are.
        if (taken_copy && CoopHorseHit::TheLives().Holds(a) &&
            CoopHorseHit::TheSteps().Moved(a, CoopHitReplay::Fingerprint(*taken_copy),
                                           replay_taken != CoopHitReplay::kNoId)) {
            CoopPvpNative::CopyStepHit hit;
            hit.life = a;
            hit.sum = *sum;
            if (std::int32_t hurt = 0; CoopRuntime::Read(a + CoopPvpNative::kCopyLifeHurt, &hurt, sizeof hurt)) {
                hit.sum = hurt;
            }
            if (CoopRuntime::Read(a + CoopHitReplay::kHitRecord, hit.record.data(), sizeof hit.record) &&
                CoopPvpNative::RecordHasAttack(hit.record)) {
                hit.attacker = CoopHitReplay::ResolveAttacker(hit.record, CoopRuntimeRead);
                CoopHorseHit::TheSteps().Note(hit);
            }
        }
        // design-boss-target-steer-0142 phase 0 (N2, read only): a hit of a boss we own on another player's body here
        // (their real-Player copy or pack puppet, CoopBoss::AimFrame publishes their Life components; none in solo or
        // with no boss of ours), noted once per record with the step's sum, for the aim watch's "boss aim:" lines.
        if (taken_copy && replay_taken == CoopHitReplay::kNoId && CoopBossWatch::TheAimContacts().Holds(a)) {
            CoopPvpNative::CopyRecord rec{};
            if (CoopRuntime::Read(a + CoopHitReplay::kHitRecord, rec.data(), sizeof rec) &&
                CoopPvpNative::RecordHasAttack(rec)) {
                std::array<std::uint32_t, CoopBossWatch::kAimKindWords> kind{};
                for (std::size_t i = 0; i < kind.size(); ++i) kind[i] = rec[CoopHitReplay::kRecKind + i];
                CoopBossWatch::TheAimContacts().Note(a, CoopHitReplay::Fingerprint(*taken_copy),
                                                     CoopHitReplay::ResolveAttacker(rec, CoopRuntimeRead), *sum, kind);
            }
        }
        // ganon-tail (coop_boss_tail.h): while his tail is closed, a hit on it takes nothing here, before it is told to
        // anyone, and the game's own guard type on him makes the hitter's game bounce the blade off (recoil, spark,
        // clang), as off a shield. Held in every step while closed, so the order of the two Lives' steps does not
        // matter; what was found is put back once it is open.
        bool tail_closed_ours = false;
        {
            static CoopPvpNative::HeldWord tail_word;  // (the game's thread only)
            const std::uint64_t now_ms = CoopEvery::NowUs() / 1000;
            const CoopBossTail::Tail::Bodies seen = CoopBossTail::TheTail().Seen(now_ms);
            std::uint64_t parts_table = 0, his_life = 0;
            const bool his = seen.boss != 0 && a != 0 &&
                             CoopRuntime::Read(seen.boss + CoopBossNative::addr::kActorComponents, &parts_table,
                                               sizeof parts_table) &&
                             parts_table != 0 &&
                             CoopRuntime::Read(parts_table + CoopBossNative::addr::kComponentLife, &his_life,
                                               sizeof his_life) &&
                             his_life == a;
            const CoopBossTail::State state = his ? CoopBossTail::TheTail().Now(now_ms) : CoopBossTail::State::game;
            if (state == CoopBossTail::State::closed) {
                tail_closed_ours = seen.ours;
                if (CoopPvpNative::GuardWord found; read_guard_word(&found)) {
                    const bool first = tail_word.Life() != a;
                    const CoopPvpNative::GuardWord ours =
                        tail_word.Hold(a, found, CoopPvpNative::kGuardSuccessRepelAttacker);
                    const bool wrote = found == ours || write_guard_word(ours);
                    static std::atomic<std::uint32_t> rewrites{0};
                    if (first || (found != ours && rewrites.fetch_add(1, std::memory_order_relaxed) < 4)) {
                        LOG_INFO(Core, "coop: boss tail: guard type on Ganon {} -> {}{}{}", found.type, ours.type,
                                 first ? "" : " (the game had changed it)", wrote ? "" : " (not written)");
                    }
                    const std::uint32_t none = 0;
                    CoopRuntime::Write(a + CoopBossTail::kLifeGuardTaken, &none, sizeof none);
                }
            } else if (tail_word.Held() && tail_word.Life() == a) {
                if (CoopPvpNative::GuardWord found; read_guard_word(&found)) {
                    const bool still_ours = found.type == CoopPvpNative::kGuardSuccessRepelAttacker;
                    const auto saved = tail_word.Release(found);
                    if (saved && still_ours && write_guard_word(*saved)) {
                        LOG_INFO(Core, "coop: boss tail: guard type on Ganon {} -> {} (put back)", found.type,
                                 saved->type);
                    }
                }
            }
            if (state != CoopBossTail::State::game && *sum > 0) {
                std::uint32_t parts = 0;
                CoopRuntime::Read(a + CoopHitReplay::kHitRecord + 4 * CoopHitReplay::kRecPart, &parts, sizeof parts);
                const std::int32_t taken = CoopBossTail::Taken(state, parts, *sum);
                static std::atomic<std::uint32_t> hits_said{0};
                if (hits_said.fetch_add(1, std::memory_order_relaxed) < 64) {
                    LOG_INFO(Core, "coop: boss tail: a hit on Ganon (parts {:#x}, tail {}): {} -> {}", parts & 0xffffu,
                             state == CoopBossTail::State::closed ? "closed" : "open", *sum, taken);
                }
                *sum = taken;
            }
        }
        // Difficulty (coop_difficulty.h): what the game takes of the frame's own damage. What another
        // game's hit gives (the life table) was scaled where that hit was dealt.
        // Trial of Courage P0a (coop_rogue_effects_game.h): after it, a hit of the Effect Runner's own bomb (the
        // record's attacker) takes the row's percent on an enemy and is dropped on our Link; one load while unarmed.
        // P1 (coop_rogue_levels.h): while my pick of a run is open, an enemy's hit on our Link is 0; one load otherwise.
        const std::int32_t unheld = CoopRogueLevels::Shield(
            a,
            CoopRogueEffectsGame::LifeStep(
                a,
                CoopDifficulty::TheKinds().Step(
                    a, *sum, CoopDifficulty::Now(), CoopDifficulty::SteadyMs(),
                    [a] { return CoopHitReplay::ResolveLifeAttacker(a, CoopRuntimeRead); },
                    CoopDifficulty::DamageTakenNow()),
                [a] { return CoopHitReplay::ResolveLifeAttacker(a, CoopRuntimeRead); },
                [a] {
                    std::uint32_t word = 0;
                    CoopRuntimeRead(a + CoopHitReplay::kHitRecord + 4 * CoopHitReplay::kRecStrength, &word, sizeof word);
                    return word;
                },
                [a] {   // rca-frost-real-hit-0144: the record's kind words (kind0 low), the boomerang's hit
                    std::uint64_t kind = 0;
                    CoopRuntimeRead(a + CoopHitReplay::kHitRecord + 4 * CoopHitReplay::kRecKind, &kind, sizeof kind);
                    return kind;
                }),
            [a] { return CoopHitReplay::ResolveLifeAttacker(a, CoopRuntimeRead); });
        // #611: an enemy whose kill waits for its room event hurts nobody (coop_event_result.h HarmlessActors).
        const std::int32_t own = CoopEventResult::TheHarmlessActors().Taken(
            unheld, CoopEvery::NowUs(), [a] { return CoopHitReplay::ResolveLifeAttacker(a, CoopRuntimeRead); });
        t_life_pass = 0;
        t_life_dead = 0;
        bool judged = false;
        bool owners = false;  // (its owner's life for this copy: fix-boss-life-late-parts-0152)
        // enemy-late-kill: a fall given in place of our replayed hit is dropped once the component's step took the
        // replay (this frame or before: the Replayer's TakenId, after ReplayStepRan above); read only while
        // something waits. (Before, +0x1b18 was read as a hit id: it is the attacker's link id, B #214.)
        CoopActorEvents::LifeTable& table = CoopActorEvents::TheLifeTable();
        std::uint32_t last_id = CoopActorEvents::kNoHitId;
        if (table.Pending(a) != 0) {
            last_id = CoopObjects::ReplayTakenId(a);
        }
        std::uint32_t withdraw = CoopActorEvents::kNoHitId;
        *sum = CoopActorEvents::Step(CoopActorEvents::TheRing(), table, a, own, &judged, last_id, &withdraw,
                                     &owners);
        if (withdraw != CoopActorEvents::kNoHitId) {
            // The fall was taken in the replay's place: a replay still waiting is withdrawn (its present word
            // cleared), so its damage step cannot deal the same fall again later. Said (LICHII_COOP_HIT_PROBE).
            const auto waiting = CoopHitReplay::ReadWaitingCopy(a, CoopRuntimeRead);
            std::uint32_t present = 0;
            std::uint32_t flags = 0;
            CoopRuntime::Read(a + CoopActorEvents::kLifeRecordPresent, &present, sizeof present);
            CoopRuntime::Read(a + CoopBossNative::addr::kLifeFlags, &flags, sizeof flags);
            CoopActorEvents::Event e;
            e.kind = CoopActorEvents::Kind::Refused;
            e.a = a;
            e.from = flags;
            if (CoopActorEvents::WithdrawReplay(withdraw, CoopObjects::ReplayWrittenId(a), CoopObjects::ReplayTakenId(a),
                                                present,
                                                waiting ? CoopHitReplay::Fingerprint(*waiting) : CoopHitReplay::kNoPrint,
                                                CoopObjects::ReplayPrint(a))) {
                const std::uint32_t none = 0;
                CoopRuntime::Write(a + CoopActorEvents::kLifeRecordPresent, &none, sizeof none);
                e.flags |= CoopActorEvents::kWithdrawn;
            }
            CoopActorEvents::TheRing().Push(e);
        }
        const auto life_now = [a]() -> std::optional<std::int32_t> {
            std::uint64_t value = 0;
            std::int32_t life = 0;
            if (CoopRuntime::Read(a + CoopDbno::kLifeValueEntry, &value, sizeof value) && value != 0 &&
                CoopRuntime::Read(value + 8, &life, sizeof life)) {
                return life;
            }
            return std::nullopt;
        };
        // A death kept past its revive ends when the component lives again (a heal, a new actor at that address).
        if (CoopActorEvents::KeptDeaths& kept = CoopActorEvents::TheKeptDeaths(); kept.Kept(a)) {
            if (const auto life = life_now(); life && *life > 0) {
                kept.Alive(a);
            }
        }
        // One boss death for everyone (coop_boss_native.h HeldLifeStep): a copy boss's own Life step
        // keeps it at life 1 until its owner's has died; then this same step lets it die.
        bool finishing = false;
        if (CoopBossNative::Table& bosses = CoopBossNative::TheTable(); *sum > 0 && bosses.Watches(a)) {
            if (const auto life = life_now()) {
                const std::int32_t before = *sum;  // (ours and what was given)
                *sum = bosses.HeldLifeStep(a, *life, *sum);
                // fix-boss-held-hit-0144: what it cut of our game's own hit goes to the boss's owner (Sync::GameHeld).
                if (const std::int32_t cut = CoopActorEvents::HeldCut(own, before, *sum,
                                                                      replay_taken != CoopHitReplay::kNoId);
                    cut > 0) {
                    CoopActorEvents::Event e;
                    e.kind = CoopActorEvents::Kind::Held;
                    e.a = a;
                    e.b = static_cast<std::uint32_t>(cut);
                    CoopActorEvents::TheRing().Push(e);
                }
                finishing = bosses.Finishes(a);
            }
        }
        // PvP (gap 7, coop_pvp_native.h CopyLives): a _Pvp copy takes the hit and its reaction, never its death, and
        // a step without a hit gives it back its full life (the attacker sees the game's own flinch on it).
        if (form_former) {
            // design-owner5c-u10 L1: the form's contact takes nothing on this copy (the victim's game judges it).
            static std::atomic<std::uint32_t> form_zeroed_said{0};
            if (const auto n = form_zeroed_said.fetch_add(1, std::memory_order_relaxed) + 1;
                n <= 64 || (n & (n - 1)) == 0) {
                std::uint8_t victim = 0;
                bool foe = false;
                for (std::uint8_t m = 1; victim == 0 && m <= coop::protocol::kMaxPlayers; ++m) {
                    const std::uint64_t body = CoopPuppet::TheDirector().LivePvpActor(m);
                    std::uint64_t table = 0, life = 0;
                    if (body != 0 &&
                        CoopRuntime::Read(body + CoopBossNative::addr::kActorComponents, &table, sizeof table) &&
                        table != 0 &&
                        CoopRuntime::Read(table + CoopBossNative::addr::kComponentLife, &life, sizeof life) &&
                        life == a) {
                        victim = m;
                        foe = CoopFormCopiesGame::FoeCopyOf(body) == m;
                    }
                }
                LOG_INFO(Core, "coop: pvp native: form contact on {}'s {} by {}: sum {} -> 0 (the victim judges; {} so far)",
                         victim != 0 ? "P" + std::to_string(victim) : std::string("a parked body"),
                         foe ? "Foe copy" : "copy",
                         *form_former == 0 ? std::string("our form") : "P" + std::to_string(*form_former) + "'s Foe",
                         *sum, n);
            }
            if (*form_former == 0) {
                // fix-torch-slug-glide-stuck-0144 F3: the game answers this 0 with a Repelled on our form; that one is
                // not run (CoopEnemyFormsGame::OnRequest), the victim's PVP_HURT asks it when it really guarded.
                CoopEnemyFormsGame::NoteZeroedContact();
            }
            *sum = 0;
        } else if (withhold_victim != 0) {
            // build-pvp-shield-block-p1: P guards toward us on our screen: no flinch here (the victim judges). The
            // strike line in CoopPvpNativeGame says it per strike.
            static std::atomic<std::uint32_t> withheld_said{0};
            if (const auto n = withheld_said.fetch_add(1, std::memory_order_relaxed) + 1; n <= 16 || (n & (n - 1)) == 0) {
                LOG_INFO(Core, "coop: pvp: P{}'s copy guards toward us: our hit's sum {} -> 0 in its Life step ({} so far)",
                         withhold_victim, *sum, n);
            }
            *sum = 0;
        }
        // NEXT2-13 row 6: the enemy our form holds hidden sits on the form's place, so the form's own swing hit it
        // and killed it (the server then ended the possession, reason 7). Nothing reaches it while it is held.
        if (*sum > 0) {
            if (const std::uint64_t held = CoopHvGame::HeldActor(); held != 0) {
                std::uint64_t table = 0, held_life = 0;
                if (CoopRuntime::Read(held + CoopBossNative::addr::kActorComponents, &table, sizeof table) &&
                    table != 0 &&
                    CoopRuntime::Read(table + CoopBossNative::addr::kComponentLife, &held_life, sizeof held_life) &&
                    held_life == a) {
                    static std::atomic<std::uint32_t> held_said{0};
                    if (held_said.fetch_add(1, std::memory_order_relaxed) < 8) {
                        LOG_INFO(Core, "coop: hv: the enemy our form holds took a hit: sum {} -> 0", *sum);
                    }
                    *sum = 0;
                }
            }
        }
        if (CoopPvpNative::TheCopyLives().Holds(a)) {
            if (const auto life = life_now()) {
                if (const auto held = CoopPvpNative::TheCopyLives().Step(a, *life, *sum)) {
                    *sum = *held;
                }
            }
        }
        // anim-sync-all P3: a horse copy takes the hit and its reaction (the hitter's spark), never its death; her
        // owner's game decides what the hit does to her (HORSE_HIT).
        if (CoopHorseHit::TheLives().Holds(a)) {
            if (const auto life = life_now()) {
                if (const auto held = CoopHorseHit::TheLives().Step(a, *life, *sum)) {
                    *sum = *held;
                }
            }
        }
        // ganon-tail: the owner decides. Another game's hit that left it while its tail was still open takes nothing here.
        if (tail_closed_ours && !finishing && *sum > std::max(own, 0)) {
            LOG_INFO(Core, "coop: boss tail: another player's hit came after the tail closed: {} -> {}", *sum,
                     std::max(own, 0));
            *sum = std::max(own, 0);
        }
        // boss-down-limit: one down of a rally boss of ours takes at most its share of his life, whoever hits him
        // (CoopBossDown::Budget). A test kill (`finishing`) goes through.
        const auto is_life_of = [a](std::uint64_t boss) {
            std::uint64_t table = 0, boss_life = 0;
            return CoopRuntime::Read(boss + CoopBossNative::addr::kActorComponents, &table, sizeof table) && table != 0 &&
                   CoopRuntime::Read(table + CoopBossNative::addr::kComponentLife, &boss_life, sizeof boss_life) &&
                   boss_life == a;
        };
        // The sum stays (a 0 has no flinch, and a boss's own down counts it): what is over `allowed` is put on his life
        // before the step reads it, so the step ends where `allowed` would.
        const auto take_only = [a, sum](std::int32_t life, std::int32_t allowed, const char* why) {
            if (allowed == *sum) return;
            const std::int32_t raised = life + (*sum - allowed);
            std::uint64_t value = 0;
            const bool kept = CoopRuntime::Read(a + CoopDbno::kLifeValueEntry, &value, sizeof value) && value != 0 &&
                              CoopRuntime::Write(value + 8, &raised, sizeof raised);
            static std::atomic<std::uint32_t> said{0};
            if (said.fetch_add(1, std::memory_order_relaxed) < 64) {
                LOG_INFO(Core, "coop: boss down: a hit of {} at life {} takes {}: {}{}", *sum, life, allowed, why,
                         kept ? "" : " (not written)");
            }
            if (!kept) *sum = allowed;
        };
        if (const std::uint64_t boss = CoopBossDown::TheBudget().Guarded();
            *sum > 0 && boss != 0 && !finishing && is_life_of(boss)) {
            if (const auto life = life_now()) {
                take_only(*life,
                          CoopBossDown::TheBudget().Step(
                              boss, *life, *sum,
                              CoopBossGroup::TheCounter().Enough(CoopBossDown::TheBudget().BossOf(boss),
                                                                 CoopEvery::NowUs() / 1000)),
                          "this down's share is used up");
            }
        }
        // boss-group-hits: Koume and Kotake keep 1 life until enough players have sent a beam back.
        for (const std::size_t i : {0, 1}) {
            const std::uint64_t sister = CoopBossSistersHold::TheHold().Guarded(i);
            if (*sum <= 0 || sister == 0 || finishing || !is_life_of(sister)) continue;
            if (const auto life = life_now()) {
                take_only(*life, CoopBossSistersHold::TheHold().Step(sister, *life, *sum, CoopEvery::NowUs() / 1000),
                          "not enough players have sent a beam back");
            }
        }
        // Down but not out (coop_dbno_game.h): our Link's last life is held back, after every other
        // change to the sum (difficulty, PvP), so the guard sees what would really be taken. design-trial-seats-0145
        // S1: and a split-screen seat's in a run, by its own guard (one compare with no seat).
        if (a != 0 && CoopDbno::GuardedComponent(a)) {
            std::uint64_t value = 0;
            std::int32_t life = 0;
            if (CoopRuntime::Read(a + CoopDbno::kLifeValueEntry, &value, sizeof value) && value != 0 &&
                CoopRuntime::Read(value + 8, &life, sizeof life)) {
                *sum = CoopDbno::LifeStep(a, life, *sum);
            }
        }
        // review-b212-2: one heal path. The game clamps a negative sum to 0 right after this hook (main+0x49dcbc),
        // so a raise of ours (a _Pvp copy back to full, a revive, a heal given to the step) is written here, before
        // the step reads the life, and the game gets 0 (CoopActorEvents::HealInStep).
        if (*sum < 0) {
            std::uint64_t value = 0;
            std::int32_t life = 0;
            if (CoopRuntime::Read(a + CoopDbno::kLifeValueEntry, &value, sizeof value) && value != 0 &&
                CoopRuntime::Read(value + 8, &life, sizeof life)) {
                const CoopActorEvents::StepHeal heal = CoopActorEvents::HealInStep(life, *sum);
                if (!heal.write || CoopRuntime::Write(value + 8, &heal.life, sizeof heal.life)) {
                    *sum = heal.sum;
                }
            }
        }
        // The owner's death goes past the copy's own life stops (CoopActorEvents::PassStops; LIFE_STOPS below).
        if (*sum > 0 && (judged || finishing || owners)) {
            if (const auto life = life_now();
                life && CoopActorEvents::PassStops(*sum, *life, judged, finishing, owners)) {
                t_life_pass = a;
                t_life_pass_dies = CoopActorEvents::PassStops(*sum, *life, judged, finishing);
            }
        }
        return 1;
    }
    case HOS_COOP_WORLD_LIFE_STOPS: {  // (b: our C's uint32, in hookshot.exe's memory)
        auto* pass = reinterpret_cast<std::uint32_t*>(static_cast<std::uintptr_t>(b));
        if (!CoopActorEvents::LifeStopsSeen().exchange(true, std::memory_order_relaxed)) {
            LOG_INFO(Core, "coop: actors: the game's Life step asks the module before its life stops (patch 0007): "
                           "an owner's death goes past a copy's own");
        }
        if (pass != nullptr && a != 0 && std::exchange(t_life_pass, 0) == a) {
            *pass = 1;
            if (t_life_pass_dies) {
                t_life_dead = a;  // (its death, if the step reaches 0, keeps no revive either)
                CoopActorEvents::StopsPassed().fetch_add(1, std::memory_order_relaxed);
            } else {
                static std::atomic<std::uint32_t> said{0};
                std::uint32_t stops = 0;
                if (CoopRuntime::Read(a + 0x70, &stops, sizeof stops) && stops != 0 &&
                    said.fetch_add(1, std::memory_order_relaxed) < 40) {
                    LOG_INFO(Core, "coop: actors: a copy's Life step takes its owner's life past its own {} life "
                                   "stop(s) (component {:#x})", stops, a);
                }
            }
        }
        return 1;
    }
    case HOS_COOP_WORLD_LIFE_REVIVE: {  // (b: our C's uint32, in hookshot.exe's memory)
        // The same step at life 0, before the revive check (main+0x49d6b0): the actor's own callback gives life back
        // (Gohma: 1 outside her chance time), so a death past the stops still ended at 1 (big-run-0115: every test
        // kill and the owner's death on a copy 21 -> 1). A death whose stops we passed keeps no revive.
        auto* dead = reinterpret_cast<std::uint32_t*>(static_cast<std::uintptr_t>(b));
        if (!CoopActorEvents::LifeReviveSeen().exchange(true, std::memory_order_relaxed)) {
            LOG_INFO(Core, "coop: actors: the game's Life step asks the module before its revive (patch 0007): an "
                           "owner's death and a test kill stay deaths");
        }
        // The check runs on every step that ends at 0, so a death kept once stays kept (KeptDeaths, boss-die-0116).
        const bool passed = a != 0 && std::exchange(t_life_dead, 0) == a;
        if (dead != nullptr && CoopActorEvents::SkipRevive(CoopActorEvents::TheKeptDeaths(), a, passed)) {
            *dead = 1;
            (passed ? CoopActorEvents::RevivesSkipped() : CoopActorEvents::RevivesKeptSkipped())
                .fetch_add(1, std::memory_order_relaxed);
        }
        return 1;
    }
    case HOS_COOP_WORLD_CALC_SKIP_ASK:
    case HOS_COOP_WORLD_LEVEL_SKIP_ASK: {  // (b: our C's uint32, in hookshot.exe's memory)
        // design-enemy-copy-awake-0145 phase 2: the pre-calc's far test, asked only while we hold a copy (the held
        // count the patch reads first). 1 = a copy we hold: its game takes the test's own "not far" exit.
        auto* refuse = reinterpret_cast<std::uint32_t*>(static_cast<std::uintptr_t>(b));
        const std::uint32_t site = event == HOS_COOP_WORLD_CALC_SKIP_ASK ? CoopCopyAwake::kSiteCalc
                                                                         : CoopCopyAwake::kSiteLevel;
        if (refuse != nullptr && CoopCopyAwake::TheTable().Ask(a, site)) {
            *refuse = 1;
        }
        return 1;
    }
    default:
        return 0;  // (a newer Hookshot's event this module does not know)
    }
}

WorldLevel WorldHooks() {
    return WorldLevel{g_world_version.load(), g_world_wraps.load()};
}

bool HasWrap(std::uint32_t id) {
    return id < 64 && (g_world_wraps.load() >> id & 1) != 0;
}

bool KeyItemTallyNow(coop::host::KeyItemTally& out) {
    static std::mutex lock;
    static coop::host::KeyItemTally cached;
    static bool cached_ok = false;
    static std::chrono::steady_clock::time_point at{};
    const auto now = std::chrono::steady_clock::now();
    std::lock_guard<std::mutex> guard(lock);
    if (at == std::chrono::steady_clock::time_point{} || now - at > std::chrono::milliseconds(500)) {
        at = now;
        cached_ok = false;
        if (CoopRuntime::MainBase() != 0) {
            CoopHook::EmulatorMemory memory(g_system.ApplicationMemory(), CoopRuntime::MainBase());
            coop::host::GameFlags flags(memory);
            bool any_flag_table = false;   // (the manager is not up: get_bool says nothing for every flag)
            cached = coop::host::key_item_tally([&](std::uint32_t hash) {
                const auto v = flags.get_bool(hash);
                any_flag_table = any_flag_table || v.has_value();
                return v.value_or(false);
            });
            cached_ok = any_flag_table;
        }
    }
    if (cached_ok) out = cached;
    return cached_ok;
}

int GameBoolNow(std::uint32_t hash) {
    if (CoopRuntime::MainBase() == 0) return -1;
    CoopHook::EmulatorMemory memory(g_system.ApplicationMemory(), CoopRuntime::MainBase());
    const auto v = coop::host::GameFlags(memory).get_bool(hash);
    return v ? (*v ? 1 : 0) : -1;
}

// The wrapped game functions (patch 0005, nx2/coop_world_wraps.py). The game's function always runs (0 at phase 0).
void LocalSetUp(std::uint64_t desc, void* ctx);   // (below)

// Row 509 (design-fix-509 F3, patch 0078): the game's GameSafetyMgr asked for OutOfNoEscapeArea ("Cannot exit right
// now."): one line with our Link's place and each listed copy's and seat Link's (their Player component's actor,
// [[table+0x358]+0x18], its place +0x31c), so a player log shows whether another player's Player was where the box
// check looked. The first 8 a run, then every 100th. Reads only; any game thread.
void SayNoEscapeAsk(bool taken) {
    static std::atomic<std::uint64_t> asks{0};
    const std::uint64_t n = asks.fetch_add(1, std::memory_order_relaxed) + 1;
    if (n > 8 && n % 100 != 0) return;
    const auto rd = [](std::uint64_t a, void* out, std::size_t size) { return CoopRuntime::Read(a, out, size); };
    const auto place = [&rd](std::uint64_t actor) {
        float p[3] = {};
        if (actor == 0 || !rd(actor + 0x31c, p, sizeof p)) return std::string("?");
        char buf[64];
        std::snprintf(buf, sizeof buf, "(%.1f, %.1f, %.1f)", p[0], p[1], p[2]);
        return std::string(buf);
    };
    const auto actor_of = [&rd](std::uint64_t table) {
        std::uint64_t comp = 0, actor = 0;
        if (table == 0 || !rd(table + 0x358, &comp, sizeof comp) || comp == 0 ||
            !rd(comp + CoopNativeGuard::kCompActor, &actor, sizeof actor)) {
            return std::uint64_t{0};
        }
        return actor;
    };
    const auto link = CoopObjects::OurLinkActor();
    std::string others;
    for (std::size_t i = 0; i < CoopNativeGuard::kSlots; ++i) {
        const std::uint64_t t = CoopNativeGuard::CopyTable(i);
        if (t != 0) others += " P" + std::to_string(i + 1) + " copy " + place(actor_of(t));
    }
    for (std::size_t i = 0; i < CoopNativeGuard::kSeatSlots; ++i) {
        const std::uint64_t t = CoopNativeGuard::SeatTable(i);
        if (t != 0) others += " seat " + std::to_string(i + 1) + " " + place(actor_of(t));
    }
    LOG_INFO(Core, "coop: no-escape box: the game asked for OutOfNoEscapeArea ({}; ask {}): our Link {}{}",
             taken ? "taken" : "not taken", n, link ? place(*link) : std::string("?"),
             others.empty() ? std::string(", no other player's Player listed") : ", listed:" + others);
}

// carry-chest-0130 (log only): after a lift, the lifted player's game starts no event until a load; the event
// manager's request main+0xd7a820 refuses a starter with actor +0x30 bit 16 or +0x4ac & 3 (carry-rca-rc13). When it
// refuses a request whose starter link (arg + 0x1950 or + 0x1968: unit +0x8, id +0x10, CoopNativeGuard) is our
// Link, one line per distinct (name, +0x30, +0x4ac) with the fields that say which and why. Reads only.
void SayOurRefusedRequest(std::uint64_t arg, const char* name) {
    const auto link = CoopObjects::OurLinkActor();
    if (!link || *link == 0) return;
    const auto rd = [](std::uint64_t a, void* out, std::size_t n) { return CoopRuntime::Read(a, out, n); };
    std::uint64_t unit = 0;
    std::uint32_t id = 0;
    if (!rd(*link + CoopNativeGuard::kActorUnit, &unit, 8) || !rd(*link + CoopNativeGuard::kActorId, &id, 4)) return;
    bool ours = false;
    for (const std::uint64_t l : {arg + CoopNativeGuard::kArgStarter, arg + CoopNativeGuard::kArgStarter2}) {
        std::uint64_t u = 0;
        std::uint32_t i = 0;
        ours = ours || (rd(l + CoopNativeGuard::kLinkUnit, &u, 8) && rd(l + CoopNativeGuard::kLinkId, &i, 4) &&
                        u == unit && i == id);
    }
    if (!ours) return;
    std::uint32_t w30 = 0, w4ac = 0;
    std::uint64_t table = 0, c10 = 0, cb0 = 0, b8 = 0;
    std::uint8_t b0 = 0, b5 = 0;
    rd(*link + 0x30, &w30, 4);
    rd(*link + 0x4ac, &w4ac, 4);
    if (rd(*link + 0x270, &table, 8) && table != 0) {
        if (rd(table + 0x10, &c10, 8) && c10 != 0) rd(c10 + 0xb0, &b0, 1);
        if (rd(table + 0xb0, &cb0, 8) && cb0 != 0) rd(cb0 + 0xb5, &b5, 1), rd(cb0 + 0xb8, &b8, 8);
    }
    static std::mutex mutex;
    static std::vector<std::string> said;
    std::string key = std::string(name) + "|" + std::to_string(w30) + "|" + std::to_string(w4ac);
    {
        std::lock_guard lock(mutex);
        if (said.size() >= 64 || std::find(said.begin(), said.end(), key) != said.end()) return;
        said.push_back(std::move(key));
    }
    LOG_INFO(Core,
             "coop: lift probe: the manager refused our Link's request '{}': actor {:#x} +30 {:#x} (bit 16 {}) +4ac "
             "{:#x} (&3 {}) c10 {:#x} +b0 {:#x} cb0 {:#x} +b5 {:#x} +b8 {:#x}",
             name, *link, w30, (w30 >> 16) & 1, w4ac, w4ac & 3, c10, b0, cb0, b5, b8);
}

// design-carry-slot P3b (wrap 42's branch): their item object takes their item by the game's own set item's stores
// (coop_item_read.h SetTheirs), on the game's thread inside their real Player's item step.
static void SetTheirItem(std::uint64_t item_object, std::int32_t theirs) {
    CoopItemRead::SetTheirs([](std::uint64_t a, auto& v) { return CoopRuntime::Read(a, &v, sizeof v); },
                            [](std::uint64_t a, const auto& v) { return CoopRuntime::Write(a, &v, sizeof v); },
                            item_object, theirs);
}

// A Wolfos pack's howl and flank (coop_wolfos_pack.h): its AI's ask on the main slot, in the game that runs it. True: `r`
// is now the ask for the pack's move, and `changed` (the request function's w2) says whether it starts.
bool WolfosAsk(std::uint64_t bsa, CoopBossNative::Request& r, std::uint64_t& changed) {
    namespace a = CoopBossNative::addr;
    const auto ask = CoopBossNative::ActionFromRequest(r);
    std::int32_t running = 0;
    std::uint64_t bits = 0, record = 0;
    std::uint32_t result = 0;
    if (!ask || ask->slot != 0 || !CoopRuntime::Read(a::ActionVerbAt(bsa, 0), &running, sizeof running) ||
        !CoopRuntime::Read(a::ActionAttributesAt(bsa, ask->verb), &bits, sizeof bits) ||
        !CoopRuntime::Read(bsa + a::kBsaActionRecords, &record, sizeof record) || record == 0 ||
        !CoopRuntime::Read(record + a::kRecordResult, &result, sizeof result)) {
        return false;
    }
    const auto now_ms = static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch())
            .count());
    const auto got = CoopWolfosPack::ThePack().On(
        bsa, ask->verb, (bits & a::kAttributeInterrupt) != 0 || ask->verb == CoopNativeGuard::kPreDieVerb, running,
        result == 2 || result == 3, now_ms);
    if (!got.play) {
        return false;
    }
    std::uint64_t node = 0;
    std::memcpy(&node, r.data() + a::kReqNode, sizeof node);
    coop::protocol::BossAction move;
    move.slot = 0;
    move.verb = got.verb;
    move.flags = got.start ? a::kReqStartOver : std::uint16_t{0};
    move.places[0] = coop::protocol::Vec3{got.place[0], got.place[1], got.place[2]};
    move.changed = got.start;
    r = CoopBossNative::RequestFromAction(move, node);
    changed = got.start ? 1 : 0;
    return true;
}

// The clock of CoopFriendFrees::Rescue (steady ms, as the objects walk's SteadyNowMs).
std::uint64_t FreesNowMs() {
    return static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch())
            .count());
}

int Wrap(std::uint32_t id, int phase, std::uint64_t* x, void* ctx) {
    if (!g_on || x == nullptr) {
        return 0;
    }
    if (id == HOS_COOP_WRAP_POSE_WORLD) {
        // anim-sync P4 (patch 0082 / patches-v4 0033, hos_coop_pose_world.h): a skeleton's world build (x0 the skeleton
        // object), its locals final (the AS wrote them). The newest published poses for that skeleton are written into
        // its locals here, so the world the game draws is built from the sender's pose (CoopPose::ApplyAtWorldBuild:
        // the local array and bone count must still be the ones prepared from). The game's function always runs.
        // Hottest of all (every skeleton, every frame, job threads): first here, one atomic load when nothing is posed.
        if (phase == 0) {
            BridgeGuest guest;
            CoopPose::ApplyAtWorldBuild(guest, x[0]);
        }
        return 0;
    }
    if (id == HOS_COOP_WRAP_EVENT_PAUSE || id == HOS_COOP_WRAP_EVENT_PAUSE_QUICK) {
        // design-pause-run-v2 phase 1 (patch 0067, hos_coop_event_pause.h): the game's pause of one actor (x0 the
        // actor, w1 the kind). Hot (every pause of every actor): first here, one atomic read when not in force.
        return CoopEventRun::Wrap(id, phase, x);
    }
    if (id >= HOS_COOP_WRAP_HORSE_FIRST && id <= HOS_COOP_WRAP_HORSE_LAST) {
        // design-epona-native-seat-0144 P2 (patch 0095, hos_coop_horse_guard.h): last ridden (56, x1), copy into the
        // owned list (57, x1), register as owned (58, [x0+0x18]). Another player's horse copy (CoopRide::IsCopyHorse,
        // the game's own Epona with LICHII_COOP_HORSE_SEAT): the game's function is not run (each returns nothing).
        if (phase != 0) return 0;
        std::uint64_t horse = x[1];
        if (id == HOS_COOP_WRAP_HORSE_REGISTER) {
            horse = 0;
            BridgeGuest guest;
            if (x[0] < 0x100000 || !guest.Read(x[0] + 0x18, &horse, sizeof horse)) return 0;
        }
        if (horse == 0 || !CoopRide::IsCopyHorse(horse)) return 0;
        static std::atomic<std::uint32_t> refused{0};
        const std::uint32_t n = refused.fetch_add(1) + 1;
        if (n <= 8 || n % 100 == 0) {
            LOG_WARNING(Core, "coop: ride: horse guard: the game's {} refused for another player's horse copy {:#x} "
                              "(refusal {})",
                        id == HOS_COOP_WRAP_HORSE_LAST_RIDDEN ? "last-ridden link"
                        : id == HOS_COOP_WRAP_HORSE_COPY_OWNED ? "copy into the owned list"
                                                               : "owned register",
                        horse, n);
        }
        return 1;
    }
    if (id == HOS_COOP_WRAP_LOCAL_LAYERS) {
        // Split screen's views (patch 0052, coop_local_layer.h SetUp): the game's scene set-up, once at boot. Only a
        // split-screen start (LICHII_COOP_LOCAL_SPLIT=2..4) adds the other players' layers to Main's list; the
        // game's set-up then runs as always (return 0).
        if (phase == 0 && ctx != nullptr) LocalSetUp(x[1], ctx);
        return 0;
    }
    if (id == CoopPlayerInput::kWrapInputOff) {
        // Native puppets phase 3 (lift on, row 317): another player's Link holds ours, so our Link's
        // own input check answers "off" (both callers skip their pad read), as for an extra player without a
        // controller. Only our Link's check: the reading actor ([[[node+8]+8]+0x1f0], node in x19) is ours.
        // Row 299 the same way: a game menu in front with the world running under it (the host's "World runs in
        // menus", CoopPauseWorld::WorldRuns): the pad works the menu, never our Link (phase 0's run: the stick
        // walked Link under the open menu). Not under the ocarina's notes (CoopPauseWorld::OurInputOff): the notes
        // are played with our Link's pad.
        thread_local bool lift_held_off = false;
        if (phase == 1 && std::exchange(lift_held_off, false)) {
            x[0] = 1;
            return 0;
        }
        // design-carry-free-actions P1: held free, our Link's own check is not "off" either (the same rule as the pad
        // site below); this wrap never runs in this game (the pad site's note), counted to prove it (expected 0).
        const bool held_free = phase == 0 && CoopLiftPlayerGame::On() && HeldFreeHere();
        if (held_free) CoopLiftPlayerGame::NoteHeldWrap18();
        if (phase == 0 && ((CoopLiftPlayerGame::On() && CoopLiftPlayerGame::OurInputOff() && !held_free) ||
                           CoopPauseWorld::OurInputOff())) {
            namespace a = CoopPlayerInput::addr;
            std::uint64_t owner = 0, holder = 0, actor = 0;
            const auto link = CoopObjects::OurLinkActor();
            if (link && CoopRuntime::Read(x[19] + a::kNodeOwner, &owner, 8) && owner != 0 &&
                CoopRuntime::Read(owner + a::kOwnerHolder, &holder, 8) && holder != 0 &&
                CoopRuntime::Read(holder + a::kHolderActor, &actor, 8) && actor == *link) {
                lift_held_off = true;
                return 1;  // (the game's check is not run; phase 1 answers 1)
            }
        }
    }
    if (id == HOS_COOP_WRAP_TARGET_SET && phase != CoopPlayerInput::kPadPhase) {
        // larvae-targets-2 (coop_target_hold.h): the game writes the actor it chose into a Target slot (x0 the slot, x1 the
        // perceived actor's data). Before the pad's sites: 21 is theirs too, at phase 2. No small enemy held: one load.
        CoopTargetHold::Table& t = CoopTargetHold::TheTable();
        if (phase != 0 || t.Count() == 0 || t_own_call || x[1] < 0x100000) return 0;
        static_assert(HOS_COOP_TARGET_SET_ACTOR == CoopTargetHold::kDataObject);
        const std::uint64_t chosen = CoopTargetHold::ChosenActor(
            x[1], [](std::uint64_t at, void* out, std::size_t size) { return CoopRuntime::Read(at, out, size); });
        const std::uint64_t slot = x[0];
        const auto holds = [slot]() -> std::uint64_t {
            namespace A = CoopBossWatch::aim_addr;
            std::uint64_t record = 0;
            std::uint32_t generation = 0;
            std::uint8_t kind = 0;
            if (!CoopRuntime::Read(slot + A::kSlotLinkRecord, &record, sizeof record) ||
                !CoopRuntime::Read(slot + A::kSlotLinkGeneration, &generation, sizeof generation) ||
                !CoopRuntime::Read(slot + A::kSlotKind, &kind, sizeof kind)) {
                return 0;
            }
            return CoopBossWatch::SlotLinkActor(kind, record, generation,
                                                [](std::uint64_t at, void* out, std::size_t size) {
                                                    return CoopRuntime::Read(at, out, size);
                                                })
                .value_or(0);
        };
        const auto read = [](std::uint64_t at, void* out, std::size_t size) { return CoopRuntime::Read(at, out, size); };
        const auto write = [](std::uint64_t at, const void* in, std::size_t size) { return CoopRuntime::Write(at, in, size); };
        std::uint32_t sense = 0;
        if (!read(x[2] + CoopTargetHold::kOptionsSense, &sense, sizeof sense)) sense = 0;
        const auto perceived = [&](std::uint64_t enemy, std::uint64_t want) {
            return CoopTargetHold::PerceivedData(enemy, sense, want, read);
        };
        std::uint64_t ours = 0;
        switch (t.Ask(slot, chosen, CoopEvery::NowUs(), x[30], holds, perceived, &ours)) {
            case CoopTargetHold::Answer::run: return 0;
            case CoopTargetHold::Answer::skip: return 1;
            case CoopTargetHold::Answer::ours: break;
        }
        // The search's own write: what it hands on (x22) and what it goes on with (x21) name our player too.
        const std::uint64_t main = CoopRuntime::MainBase();
        if (main != 0 && x[30] == main + CoopTargetHold::kSearchReturn && x[21] == x[1] &&
            CoopTargetHold::AnswerOutputs(x[22], slot, x[1], ours, read, write)) {
            x[21] = ours;
        }
        x[1] = ours;
        return 0;  // (the game's write runs, with our player)
    }
    if (CoopPlayerInput::IsPadSite(id)) {
        // Rows 368/369: the Player's REAL pad read, main+0x574ab0 (patch 0017 r2's sites, C after an instruction,
        // phase 2): wraps 16-19 below never run in this game (getController and the input-off check are inlined
        // there). x19 is the reading Player component; ctx the whole GuestContext (its vector registers: sticks).
        if (phase != CoopPlayerInput::kPadPhase || ctx == nullptr) return 0;
        namespace a = CoopPlayerInput::addr;
        auto* v = reinterpret_cast<CoopPlayerInput::Vregs>(static_cast<char*>(ctx) + a::kCtxVregs);
        if (id == CoopPlayerInput::kPadSticks) AimStickSite(x[19], v);   // (design-n64-aim-stick-0152: first, see there)
        if (id == CoopPlayerInput::kPadButtons || id == CoopPlayerInput::kPadSticks) {
            // Rows 317 and 299, the same cause: our Link's own input held off (another player's Link holds ours;
            // a game menu over a world that runs) was wrap 18's, which never runs: our Link gets nothing here.
            // The ocarina's notes keep our Link's pad (CoopPauseWorld::OurInputOff): the songs are played with it.
            const bool menu_off = CoopPauseWorld::OurInputOff();
            const bool ours_off = (CoopLiftPlayerGame::On() && CoopLiftPlayerGame::OurInputOff()) || menu_off;
            // fix-quickswitch-camera-0144: under the R item choice (no hold taken, the world runs, solo too) the
            // camera stick (s12/s11) is zeroed for our Link: the item choice's cursor reads it, the camera must not.
            const bool camera_off = id == CoopPlayerInput::kPadSticks && CoopPauseWorld::CameraInputOff();
            std::uint64_t actor = 0;
            auto link = ours_off || camera_off ? CoopObjects::OurLinkActor() : std::nullopt;
            if (!link && camera_off) {   // (solo: no object walk; the item choice's cursor must not aim there either)
                BridgeGuest guest;
                link = CoopPose::FindPlayer(guest, CoopRuntime::MainBase());
            }
            if (link && CoopRuntime::Read(x[19] + a::kComponentActor, &actor, 8) && actor == *link) {
                // throw-fable-2: thrown and out of the hands, our Link's buttons reach it (the game's own jump
                // attack out of Fall); never under a game menu over a running world. design-carry-free-actions P1:
                // held free, the buttons and the camera stick (s12/s11) reach it, the move stick (s0/s1) does not
                // (the aim fallback aside): CoopLiftPlayer::PadWhileOff.
                const bool sticks = id != CoopPlayerInput::kPadButtons;
                CoopLiftPlayer::HeldPad while_off{};
                if (ours_off) {
                    const bool held_free = !menu_off && HeldFreeHere();
                    while_off = CoopLiftPlayer::PadWhileOff(menu_off, CoopLiftPlayerGame::OurFlightButtons(), held_free,
                                                            sticks && HeldAimPass(held_free));
                }
                const CoopLiftPlayer::HeldPad off = CoopLiftPlayer::PadSiteOff(ours_off, while_off, camera_off);
                if (!sticks) {
                    if (off.buttons) {
                        x[10] = 0, x[9] = 0, x[8] = 0;
                    }
                } else {
                    if (off.move_stick) {
                        for (const int r : {0, 1}) CoopPlayerInput::SetSReg(v, r, 0.0f);
                    }
                    if (off.camera_stick) {
                        for (const int r : {12, 11}) CoopPlayerInput::SetSReg(v, r, 0.0f);
                    }
                }
            }
        }
        const CoopPlayerInput::Guest guest{
            [](std::uint64_t at, void* out, std::size_t n) { return CoopRuntime::Read(at, out, n); },
            [](std::uint64_t at, const void* in, std::size_t n) { return CoopRuntime::Write(at, in, n); }};
        // Local co-op's extra player k reads the game's controller k (getController's slots: k 1-3 at
        // manager+0x110+8*(k-1)), as main+0x3b25e00 gives it.
        const auto controller = [](int k) -> std::uint64_t {
            std::uint64_t manager = 0, c = 0;
            if (k < 1 || k > 3 || CoopRuntime::MainBase() == 0 ||
                !CoopRuntime::Read(CoopRuntime::MainBase() + CoopLocalInput::addr::kControllerManager, &manager, 8) ||
                manager == 0 || !CoopRuntime::Read(manager + 0x110 + 8 * static_cast<std::uint64_t>(k - 1), &c, 8)) {
                return 0;
            }
            return c;
        };
        const int done = CoopNativePlayerGame::PadSite(id, x, v, guest, controller);
        if (id == CoopPlayerInput::kPadSticks) AimStickExtraSite(x[19], v);   // (its own controller is in v only now)
        return done;
    }
    if (id == CoopPlayerInput::kWrapButtons || id == CoopPlayerInput::kWrapSticks ||
        id == CoopPlayerInput::kWrapInputOff || id == CoopPlayerInput::kWrapControllerGet) {
        // Row 11: another player's real Player reads that player's own input (PLAYER_INPUT), and our Link's
        // reads are kept for the others. Its actors are never a local co-op player's, so when it takes phase 0
        // (1: the read is skipped) local co-op has nothing to do with that read.
        // Rows 368/369: wrap 19 too: a copy's own nodes ask getController for the pad (17 callers besides the two
        // reads); they get the game's still controller (CoopPlayerInput::Wraps::ControllerGet), never ours.
        {
            const CoopPlayerInput::Guest guest{
                [](std::uint64_t a, void* out, std::size_t n) { return CoopRuntime::Read(a, out, n); },
                [](std::uint64_t a, const void* in, std::size_t n) { return CoopRuntime::Write(a, in, n); }};
            if (CoopNativePlayerGame::Wrap(id, phase, x, guest) != 0) return 1;
        }
        // Local co-op: an extra player's Player reads its own controller.
        return CoopLocalGame::Wrap(id, phase, x);
    }
    if (id == HOS_COOP_WRAP_GAME_OVER_SAVE) {
        // Game Over saves its last state (Try Again or Quit Game; patch 0024). Reads nothing.
        if (phase == 0) {
            CoopSave::NoteGameOverSave();
        }
        return 0;
    }
    if (id == HOS_COOP_WRAP_SAVE_LOAD_START || id == HOS_COOP_WRAP_TEMP_LOAD_START || id == HOS_COOP_WRAP_SAVE_LOADED) {
        // A save load starts, or the save is in (patch 0024): the game's own sequence nodes. Reads nothing.
        if (phase == 0) {
            CoopSave::NoteGameSaveLoad(id != HOS_COOP_WRAP_SAVE_LOADED);
        }
        if (phase == 0 && id == HOS_COOP_WRAP_SAVE_LOADED) {
            // The save is in, the player not made yet (the area load after it makes it): a Character Select pick per
            // age is written in place now (coop_char_ages.h). Writes the pick's live value only.
            CoopHook::EmulatorMemory memory(g_system.ApplicationMemory(), CoopRuntime::MainBase());
            CoopCharAges::AtSaveLoaded(memory);
        }
        return 0;
    }
    if (id == HOS_COOP_WRAP_PANE_TEXT) {
        // A text the game sets in a text pane (patch 0041): copied for the play-test bridge's `text` only
        // (coop_talk_text.h). Nothing when the bridge is off. Reads only.
        if (phase == 0 && CoopPlaytest::On()) {
            CoopTalkText::TheLog().Note(x[0], x[1], CoopPlaytest::Frame(), [](std::uint64_t a, void* out, std::size_t n) {
                return CoopRuntime::Read(a, out, n);
            });
        }
        return 0;
    }
    if (id == HOS_COOP_WRAP_PANE_BODY || id == HOS_COOP_WRAP_PANE_ALIAS) {
        // The texts of the two setters that skip 0041's call (patch 0042): a letter-animated pane's (x1 the text, w2
        // its length) and each pane with a matching alias (x1 a reference, as 0041's). The same log. Reads only.
        if (phase == 0 && CoopPlaytest::On()) {
            const auto read = [](std::uint64_t a, void* out, std::size_t n) { return CoopRuntime::Read(a, out, n); };
            if (id == HOS_COOP_WRAP_PANE_BODY) {
                CoopTalkText::TheLog().NoteText(x[0], x[1], x[2], CoopPlaytest::Frame(), read, id);
            } else {
                CoopTalkText::TheLog().Note(x[0], x[1], CoopPlaytest::Frame(), read, id);
            }
        }
        return 0;
    }
    if (id == HOS_COOP_WRAP_SOUND_EMIT) {
        // A sound the game starts (patch 0014): kept when it is on our own Link (coop_link_sound.h). While our Link
        // is inside an enemy form, his own emits are answered here instead (design-form-sound: x0 = 0, the game's
        // function not run, nothing caught or sent; the form body's own action makes the enemy's sounds).
        // fix-random-sfx-0144: phase 1 (after the game's searchAndEmit) sends a kept name of ours only if that emit
        // made an event of its asset on our Link's sound user (CoopLinkSound::OnEmitDone).
        if (phase == 1) {
            CoopLinkSound::OnEmitDone(
                [](std::uint64_t a, void* out, std::size_t n) { return CoopRuntime::Read(a, out, n); });
            return 0;
        }
        if (phase == 0) {
            CoopLinkSound::EmitBegin();  // first: phase 1 comes even when phase 0 answers the call
            const auto read = [](std::uint64_t a, void* out, std::size_t n) { return CoopRuntime::Read(a, out, n); };
            if (CoopEnemyFormsGame::OurFormOn() && CoopLinkSound::AnswerFormEmit(x[0], x[1], read)) {
                x[0] = 0;
                return 1;
            }
            // fix-throw-boom-sound-0144: the boom key on another player's body here (puppet, donor, twin, real Player
            // copy: their XLink properties at the defaults) is answered, never played.
            if (CoopLinkSound::AnswerBoomEmit(
                    x[0], x[1], read,
                    static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
                                                   std::chrono::steady_clock::now().time_since_epoch())
                                                   .count()),
                    CoopLiftPlayerGame::Carried() || CoopLiftPlayerGame::Lifting())) {
                x[0] = 0;
                return 1;
            }
            CoopLinkSound::OnFormEmit(x[0], x[1], read);  // counts our form body's / the copies' emits only
            // build-sync-net-lanes-0144 P3: our shared enemies' starts are kept for the others; a copy's own start
            // of a name the owner's replay just started on it is answered (one sound, not two).
            if (CoopEnemySound::OnEmit(x[0], x[1], read,
                                       static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
                                           std::chrono::steady_clock::now().time_since_epoch()).count()))) {
                x[0] = 0;
                return 1;
            }
            CoopLinkSound::OnEmit(x[0], x[1], read);
        }
        return 0;
    }
    if (id == HOS_COOP_WRAP_NAVI_GLOW) {
        // Row 316 (patch 0054): an effect's override on a Navi ELink user gets her player's glow (coop_navi_glow.h).
        // Phase 0 only; the game's function always runs.
        if (phase == 0) {
            // Row 354: every executor is noted (one store), so the frame pass finds a Navi's halo emitted before
            // her glow was known.
            CoopNaviGlow::TheSeen().Note(x[0]);
            CoopNaviGlow::Apply(
                CoopNaviGlow::TheTable(), x,
                [](std::uint64_t a, void* out, std::size_t n) { return CoopRuntime::Read(a, out, n); },
                [](std::uint64_t a, const void* in, std::size_t n) { return CoopRuntime::Write(a, in, n); });
        }
        return 0;
    }
    if (id == HOS_COOP_WRAP_EVENT_REQUEST) {
        // The game asks for an event: its name at the request (phase 0: x1 is the request), whether the manager took
        // it after the game's function (phase 1: x0). Both on the same game thread, one after the other.
        thread_local char name[sizeof(CoopLiveEvents::GameRequest::name)];
        thread_local bool named = false;
        thread_local std::uint64_t request_arg = 0;
        if (phase == 0) {
            request_arg = 0;
            std::uint64_t text = 0;
            named = x[1] != 0 && CoopRuntime::Read(x[1] + CoopLiveEvents::addr::kArgName, &text, sizeof text) &&
                    text != 0 && CoopRuntime::Read(text, name, sizeof name - 1);
            name[sizeof name - 1] = 0;
            // Row 353: another player's real Player (a remote native copy, parked or shown) never starts an event in
            // our game: its own Player code asked for the void-out scene while parked under the floor (rc8: both
            // Links held in its wake-up, every ~4 s), and would ask for talks, signs, chests and doors with its
            // player's input. x0 0 is the manager's own "not taken"; the copy's asker sees a refusal.
            if (const std::uint8_t copy = CoopNativeGuard::RequestStarter(
                    [](std::uint64_t a, void* out, std::size_t n) { return CoopRuntime::Read(a, out, n); }, x[1])) {
                CoopNativeGuard::NoteRefused(copy, named ? std::string_view(name) : std::string_view{});
                named = false;  // (not one of our game's events: no request line for it)
                x[0] = 0;
                return 1;
            }
            // design-rogue-bosses B0: a Trial run's mini-boss (ours or a copy) never starts an event: a request whose
            // starter link is the boss, or one of its kind's own scenes, is answered "not taken" (its AI asks again
            // each frame; a death left waiting is removed by its owner 10 s after life 0, coop_rogue_boss.h Watch).
            if (CoopRogueBoss::TheRegistry().Any()) {
                std::array<CoopRogueBoss::Starter, 2> starters{};
                std::size_t n = 0;
                for (const std::uint64_t link : {x[1] + CoopNativeGuard::kArgStarter, x[1] + CoopNativeGuard::kArgStarter2}) {
                    CoopRogueBoss::Starter s;
                    if (x[1] != 0 && CoopRuntime::Read(link + CoopNativeGuard::kLinkUnit, &s.unit, sizeof s.unit) &&
                        CoopRuntime::Read(link + CoopNativeGuard::kLinkId, &s.id, sizeof s.id)) {
                        starters[n++] = s;
                    }
                }
                const std::string_view setting =
                    named ? CoopBossWatch::SettingOf(std::string_view(name)) : std::string_view{};
                if (CoopRogueBoss::TheRegistry().Refuses(std::span(starters.data(), n), setting)) {
                    x[0] = 0;
                    return 1;
                }
            }
            // fix-boss-retry-cannot-exit-0152: after our save load, until its quests were read once and a fight the
            // manager kept was moved out, the no-escape warp waits (GameSafetyMgr asks again every frame).
            if (named && CoopBossBeaten::RefuseNoEscape(name, CoopEvery::NowUs())) {
                static std::atomic<int> said{0};
                if (said.fetch_add(1) < 8) {
                    LOG_INFO(Core, "coop: no-escape box: the game's OutOfNoEscapeArea waits: our save load's quest "
                                   "check is not over (said 8 times at most)");
                }
                x[0] = 0;
                return 1;
            }
            // One death cutscene per game (coop_boss_scenes.h refuse_deaths): a boss's death asked again after it
            // played here is not run; x0 0 is the manager's own "not taken" (phase 1 still reports it).
            if (named && CoopBossScenes::RefuseAsk(name)) {
                x[0] = 0;
                return 1;
            }
            // A402: a flying Villain's spirit starts no story scene (x0 is the event manager).
            if (named && CoopLiveEvents::TheSpiritStory().On() &&
                CoopBossScenes::RefuseStory(
                    name, CoopLiveEvents::ManagerBusy(
                              [](std::uint64_t a, void* out, std::size_t n) { return CoopRuntime::Read(a, out, n); },
                              x[0]))) {
                x[0] = 0;
                return 1;
            }
            // design-boss-event-flag-0142 P1: a boss copy's own request of one of its boss's scenes waits for its
            // owner's ask (coop_boss_ask.h Gate; at most 90 s). Any other request (doors, story, ours) passes.
            if (named && CoopBossAsk::On() &&
                CoopBossAsk::TheBook().Gate(name, CoopEvery::NowUs()) == CoopBossAsk::Verdict::hold) {
                x[0] = 0;
                return 1;
            }
            // design-ruto-meeting-under-way-0153: a story scene only its starter's game can play, which another player's
            // game plays now (coop_scene_hold.h): ours is not started, our Link stays free. No hold ever exists in Solo.
            if (named && CoopSceneHold::TheBook().Gate(name, CoopEvery::NowUs())) {
                x[0] = 0;
                return 1;
            }
            // The Forest Temple's twisting hallway never turns under another player standing in it
            // (coop_hallway.h): the eye's turn is not run, and the lines say who is in the way.
            BridgeGuest hallway_guest;
            if (named && CoopHallway::RefuseAsk(name, hallway_guest, CoopRuntime::MainBase())) {
                x[0] = 0;
                return 1;
            }
            // fix-tp-event: the map change event waits for the menu to shut while the world runs under it
            // (CoopPauseWorld::RefuseMapChangeNow): run there it ended with no load and a black screen.
            if (named && CoopPauseWorld::RefuseMapChangeNow(name)) {
                static std::atomic<int> said{0};
                if (said.fetch_add(1) < 8) {
                    LOG_INFO(Core, "coop: pause world: the map change event {} is refused while the world runs under a "
                                   "menu (not kept here: it goes only if its asker asks again; said 8 times at most)", name);
                }
                x[0] = 0;
                return 1;
            }
            // rows 860 890 (coop_scene_flow.h): once our drive back to the title pressed Title Screen, no map change event
            // starts under the way to the title (the game's scene flow would delete the map in the middle of its load).
            if (named && CoopSceneFlow::RefuseMapChangeToTitle(name, CoopPauseTab::ToTitlePhase())) {
                static std::atomic<int> said{0};
                if (said.fetch_add(1) < 8) {
                    LOG_INFO(Core, "coop: scene flow: the map change event {} is refused: the way back to the title has "
                                   "pressed Title Screen (said 8 times at most)", name);
                }
                x[0] = 0;
                return 1;
            }
            // carried-warp-269: our Link is in another player's hands: an event started now waits for him for ever (black).
            // Refused, the lift let go, and asked again by us once he stands (coop_teleport_game.h). The last gate: what
            // another one refuses is not ours to ask again.
            if (named && CoopTeleport::RefuseWhileHeld(name, x[1], [](std::uint64_t a, void* out, std::size_t n) {
                    return CoopRuntime::Read(a, out, n);
                })) {
                x[0] = 0;
                return 1;
            }
            request_arg = x[1];   // (carry-chest-0130 probe: the game's own answer is read at phase 1)
        } else if (phase == 1) {
            // carry-chest-0130 log-only probe: the manager (main+0xd7a820) refused a request our Link starts.
            if (x[0] == 0 && request_arg != 0) SayOurRefusedRequest(request_arg, named ? name : "");
            request_arg = 0;
            // fix-event-start-stutter-283-0141: the manager took an event: the next 10 s's slow presents are said
            // (coop_frame_top.h), co-op idle and Solo too (the session's own opener needs a session).
            if (x[0] != 0) CoopFrameTop::TheWindow().Open(CoopFrameTop::Why::event_start, CoopFrameTop::NowUs());
            if (named) {
                named = false;
                if (std::string_view(name) == "OutOfNoEscapeArea") SayNoEscapeAsk(x[0] != 0);  // row 509 (F3)
                if (x[0] != 0) CoopTeleport::NoteEventTaken(name);
                CoopLiveEvents::TheGameRequests().Push(name, x[0] != 0);
                if (x[0] != 0) CoopLiveEvents::TheSpiritStory().Taken(name);
                CoopEventRun::NoteRequest(name, x[0] != 0);  // (design-pause-run-v2: the kept latch, the log's event)
            }
        }
        return 0;
    }
    if (id == HOS_COOP_WRAP_EVENT_VETO) {
        // design-native-veto (patch 0069, hos_coop_event_veto.h): a Player's slot on the event manager's veto signal
        // (x0 the Player component, x1 the event argument), called for every Player before an NPC talk, sign or
        // chest; one "busy" refuses it. A remote native copy's Player (CoopNativeGuard lists its table) answers
        // "not busy" here and the game's function is not run: its state is its player's in THEIR game and must not
        // decide our events. Our Link (never dropped, even if listed), a local co-op player and every solo game get
        // the game's own answer. Phase 1: nothing.
        if (phase == 0) {
            const auto read = [](std::uint64_t a, void* out, std::size_t n) { return CoopRuntime::Read(a, out, n); };
            std::uint64_t local_table = 0;
            if (const auto link = CoopObjects::OurLinkActor()) {
                CoopRuntime::Read(*link + CoopNativeGuard::kActorTable, &local_table, sizeof local_table);
            }
            if (const std::uint8_t copy = CoopNativeGuard::DropVetoVote(read, x[0], local_table)) {
                CoopNativeGuard::NoteVetoDropped(copy);
                x[0] = 0;
                return 1;
            }
        }
        return 0;
    }
    if (id == HOS_COOP_WRAP_KILL_COUNT) {
        // design-form-unlock-counts phase 2a (patch 0070, hos_coop_kill_count.h): the game's one add to an enemy kind's
        // saved kill counter (x0 a component, [x0+0x18] its actor; it adds only while bit 0x800 of [x0+0x2c] is set,
        // and clears it). The count gate (coop_kill_gate.h) decides at phase 0 (an enemy whose Life never took a hit: no): "no" clears the bit as the game's
        // function would and the function is not run. Bit clear: nothing (the function returns at once). Phase 1:
        // nothing. One log line per decision (kills are rare).
        if (phase == 0) {
            const auto read = [](std::uint64_t a, void* out, std::size_t n) { return CoopRuntime::Read(a, out, n); };
            constexpr std::uint64_t kCountBits = 0x2c;
            constexpr std::uint16_t kCountBit = 0x800;
            constexpr std::uint64_t kComponentActor = 0x18;
            std::uint16_t bits = 0;
            if (x[0] == 0 || !read(x[0] + kCountBits, &bits, sizeof bits) || (bits & kCountBit) == 0) {
                return 0;
            }
            const auto name_of = [&read](std::uint64_t actor) {
                std::uint64_t text = 0;
                char buf[64] = {};
                if (actor != 0 && read(actor + CoopFairy::addr::kActorName, &text, sizeof text) && text != 0 &&
                    read(text, buf, sizeof buf - 1)) {
                    buf[sizeof buf - 1] = 0;
                    return std::string(buf);
                }
                return std::string();
            };
            std::uint64_t actor = 0;
            read(x[0] + kComponentActor, &actor, sizeof actor);
            std::uint64_t attacker = 0;
            std::uint32_t taken = CoopHitReplay::kNoId;
            std::uint64_t table = 0;
            std::uint64_t life = 0;
            // design-form-kill-gate-on-0143 phase 2: `taken` starts at kNoId and stays so when a read fails or the
            // actor has no Life, so only a Life read through to +0x1b94 (life_read) can say "never hit".
            bool life_read = false;
            if (actor != 0 && read(actor + CoopHitReplay::kActorComponents, &table, sizeof table) && table != 0 &&
                read(table + CoopHitReplay::kComponentLife, &life, sizeof life) && life != 0) {
                attacker = CoopHitReplay::ResolveLifeAttacker(life, read);
                life_read = read(life + CoopHitReplay::kLifeLastRecordId, &taken, sizeof taken);
                if (!life_read) taken = CoopHitReplay::kNoId;
            }
            static_assert(CoopHitReplay::kNoId == CoopKillGate::kNeverHitId);
            const std::string attacker_name = name_of(attacker);
            const std::string scene = CoopKillGate::TheTable().Scene();
            const CoopKillGate::Table::Entry entry = CoopKillGate::TheTable().Look(actor);
            const bool enemy_shot = attacker != 0 && CoopEnemyShots::IsEnemyShot(attacker_name);
            // v3.3 (phase 2b step 2x): a shot our own live form made (our Dodongo form's fire) is our hit.
            std::string_view form_enemy;
            if (enemy_shot && CoopEnemyFormsGame::OurFormOn()) {
                const std::string_view form = CoopEnemyFormsGame::CameraKind();  // the live form's actor
                for (const auto& kind : CoopEnemyForms::kKinds) {
                    if (!form.empty() && kind.actor == form) {
                        form_enemy = kind.enemy;
                        break;
                    }
                }
            }
            const CoopKillGate::Attacker who = CoopKillGate::Classify(
                attacker, attacker_name, enemy_shot,
                enemy_shot && CoopKillGate::OwnFormShot(CoopEnemyShots::MakersOf(attacker_name), form_enemy));
            const CoopKillGate::Verdict verdict = CoopKillGate::Decide(CoopKillGate::Facts{
                .switch_on = CoopEnemyFormsGame::SwitchOn(),
                .hall = CoopKillGate::IsHall(scene),
                .rogue = CoopRogueDirector::RunOn(),   // (design-rogue-hordes P1: a run's kills never count)
                .copy = entry.copy,
                .credited = entry.credited,
                .never_hit = CoopKillGate::NeverHit(life_read, taken),
                .attacker = who,
            });
            if (verdict.why == CoopKillGate::Why::off) {
                return 0;  // (forms off: the game's own add, nothing of ours, no line)
            }
            LOG_INFO(Core, "coop: enemy forms: {}",
                     CoopKillGate::Line(name_of(actor), actor, scene, verdict, attacker_name, who, taken, life_read));
            if (!verdict.counted) {
                const std::uint16_t cleared = static_cast<std::uint16_t>(bits & ~kCountBit);
                CoopRuntime::Write(x[0] + kCountBits, &cleared, sizeof cleared);
                return 1;
            }
        }
        return 0;
    }
    if (id == HOS_COOP_WRAP_NAVI_POS) {
        // design-fix-494 option C (patch 0075, hos_coop_navi_pos.h, coop_navi_pos.h): the point Navi flies to for one
        // of her target slots (x0 the slot). For a slot holding ANOTHER player's body (the snapshot NaviOverrideFrame
        // publishes once a frame; never our own Link) its affiliation byte reads Enemy during the call, so her own AI
        // takes the manager's place (over the head) instead of the wait place beside the face; phase 1 puts Player
        // back. Hot (every Navi query): the empty snapshot (solo, PvP off) returns at once. The function always runs.
        // fix-owner5c-u4 round 3: for a slot holding another player's PARKED body (500 m away) the slot's root reads our
        // Link's root and its byte Player during the call (CoopNaviPos::EnterParked), so the game's own Player branch
        // puts her beside our Link's shoulder; phase 1 puts both back. Round 4: all three points that branch can read
        // (slot+0x20 root, +0x2c mode-8 root, +0x68 attention point) are swapped, not only the root. AI queries may run off the main thread: the held
        // slot is per thread.
        thread_local CoopNaviPos::Held held;
        const auto read = [](std::uint64_t a, void* out, std::size_t n) { return CoopRuntime::Read(a, out, n); };
        const auto write = [](std::uint64_t a, const void* in, std::size_t n) { return CoopRuntime::Write(a, in, n); };
        if (phase == 0) {
            // owner8 form control P2: a slot holding OUR Link while we are in a form reads the form's root (she
            // follows the body, not the hidden Link set on it after it moved); our own Link is in no other list.
            // fix-navi-swap-0140: a parked slot, and one on another player's drawn body our ZL lock does not hold (in
            // TheParked too), is measured from our form's root while a form is live (HomeRoot), else our Link's.
            // (the order: CoopNaviPos::EnterFirst, test-owner-fix-revert-proof-0141)
            const auto own_form = CoopNaviPos::TheOwnForm().Get();
            const auto entered = CoopNaviPos::EnterFirst(
                read, write, x[0], own_form, CoopNaviPos::TheParked(), CoopNaviPos::TheBodies(),
                [] { return CoopNaviPos::TheLinkPlace().Get(); }, [] { return CoopNaviPos::TheOwnLink().Get(); }, held);
            if (entered == CoopNaviPos::Entered::own_form) {
                CoopNaviPos::TheFollowSeen().Note(held.points_was[0], held.points_put[0], held.placed, held.frame);
            } else if (entered == CoopNaviPos::Entered::parked) {
                static std::atomic<std::uint32_t> said_parked{CoopNaviPos::kNoId};
                if (said_parked.exchange(held.id, std::memory_order_relaxed) != held.id) {
                    const auto& p = held.points_was;
                    LOG_INFO(Core, "coop: navi pos: her target slot holds body {}, parked away from its player or not held by "
                             "our ZL lock: measured from our Link{} (she stays by our Link); slot root ({:.1f} {:.1f} {:.1f}), "
                             "mode-8 root ({:.1f} {:.1f} {:.1f}), attention ({:.1f} {:.1f} {:.1f}) -> ours", held.id,
                             own_form ? " (our form's root)" : "", p[0][0], p[0][1], p[0][2], p[1][0], p[1][1], p[1][2], p[2][0],
                             p[2][1], p[2][2]);
                }
            } else if (entered == CoopNaviPos::Entered::body) {
                static std::atomic<std::uint32_t> said{CoopNaviPos::kNoId};
                if (said.exchange(held.id, std::memory_order_relaxed) != held.id) {
                    LOG_INFO(Core, "coop: navi pos: body {} as enemy", held.id);
                }
            } else if (entered == CoopNaviPos::Entered::stray) {
                // fix-navi-form-choppy-0141 round 2: a Player body that is not our Link and in none of our lists (a
                // body a character swap or a lift made or left): she waits by our Link (or form) on it.
                static std::atomic<std::uint32_t> said_stray{CoopNaviPos::kNoId};
                if (said_stray.exchange(held.id, std::memory_order_relaxed) != held.id) {
                    const auto& p = held.points_was[0];
                    LOG_INFO(Core, "coop: navi pos: her target slot holds body {}, a Player body that is not our Link "
                             "and in none of our lists (a body a character swap, a lift or a form made or left): "
                             "measured from our Link{}; its root was ({:.1f} {:.1f} {:.1f})", held.id,
                             own_form ? " (our form's root)" : "", p[0], p[1], p[2]);
                }
            }
        } else if (phase == 1) {
            CoopNaviPos::Leave(read, write, held);
        }
        return 0;
    }
    if (id == HOS_COOP_WRAP_NAVI_PICK) {
        // fix-navi-swap-0140-2 (patch 0086, hos_coop_navi_pick.h, coop_navi_pos.h "Navi's OWN pick"): the receiver's
        // n-th target of a category (x0 receiver, x1 -> category, x2 link, w3 n). Only Navi's own refill (return
        // address main+0x498074, category 1, n 0): when entry 0 of the lock-on list is another player's body our ZL
        // lock does not hold (TheParked), n goes to the next valid target that is not one, so she flies on to it as
        // with stock Link. Not while ZL is held or her LockingOn reads 1 (a ZL lock on a player stays the game's).
        // Hot (every lock-on query): anything else returns at once, before any read. The function always runs.
        if (phase != 0 || x[30] != CoopRuntime::MainBase() + CoopNaviPos::pick::kNaviPickReturn) return 0;
        const std::optional<std::int32_t> locking_on = CoopFairy::OwnLockingOn();
        const bool held = CoopFairy::OwnZlHeld() || (locking_on && *locking_on != 0);
        const bool skip_on = !held && !CoopNaviPos::TheParked().Empty();
        const bool form = CoopNaviPos::TheOwnForm().Get().has_value();
        if (!skip_on && !form) return 0;  // (solo, PvP off, no other player near: nothing read)
        const auto read = [](std::uint64_t a, void* out, std::size_t n) { return CoopRuntime::Read(a, out, n); };
        std::uint32_t category = 0;
        if (x[1] == 0 || !read(x[1], &category, sizeof category) ||
            !CoopNaviPos::IsNaviPickCall(CoopRuntime::MainBase(), x[30], category, x[3])) {
            return 0;
        }
        const std::vector<CoopNaviPos::PickEntry> list = CoopNaviPos::ReadLockOnList(read, x[0]);
        CoopNaviPos::PickChoice choice;
        if (skip_on) {
            choice = CoopNaviPos::ChoosePick(list, [](std::uint32_t body) { return CoopNaviPos::TheParked().Has(body); });
            if (choice.skip) x[3] = choice.index;
        }
        static std::mutex log_mutex;  // (her update may run on more than one thread)
        static CoopNaviPos::PickLog log;
        std::lock_guard lock(log_mutex);
        if (const auto line = log.Line(SteadyMs(), list, choice, form, held)) LOG_INFO(Core, "{}", *line);
        return 0;
    }
    if (id == HOS_COOP_WRAP_BRAIN_VERB && phase == 0) {
        // Rows 791 1281 1296 (rca-crash-brain-verbsetter-null-0144): a set on no BSA. The game's callers pass the BSA
        // ([[actor + 0x270] + 0x188]) unchecked (OneShotBSABrainVerbSetter main+0x673320 passes 0 itself when the table
        // is 0, main+0x67339c) and this function writes the verb at BSA + 0x28 (main+0x673408): with x0 0 that write is
        // the crash (guest 0x28; the null page makes the reads before it give 0). No BSA has no verb to set: skipped (x0
        // stays 0, no caller reads it). Once a run the asking node's actor (x3, [[[node + 8] + 8] + 0x1f0]) is named.
        if (x[0] == 0) {
            static std::atomic<bool> said_no_bsa{false};
            if (!said_no_bsa.exchange(true)) {
                const auto read = [](std::uint64_t a, void* out, std::size_t n) { return CoopRuntime::Read(a, out, n); };
                std::uint64_t context = 0, holder = 0, actor = 0, table = 0;
                if (x[3] != 0 && read(x[3] + 8, &context, 8) && context != 0 && read(context + 8, &holder, 8) &&
                    holder != 0 && read(holder + 0x1f0, &actor, 8) && actor != 0) {
                    read(actor + CoopBossNative::addr::kActorComponents, &table, 8);
                }
                std::string name;
                const std::string who = actor == 0 ? std::string("none")
                                        : CoopEventRun::ReadActorName(read, actor, &name) ? "'" + name + "'"
                                                                                           : std::string("unnamed");
                LOG_WARNING(Core, "coop: bosses: brain verb {} set on no BSA, skipped (the game's set writes at 0x28); "
                                  "caller main+{:#x}, the asking node's actor {}, its component table {} (once a run)",
                            static_cast<std::int32_t>(x[1]), x[30] - CoopRuntime::MainBase(), who,
                            table != 0 ? "set" : "none");
            }
            return 1;
        }
        // Native boss sync: a boss's brain verb change (x0 BSA, w1 verb, w2 force). A copy's own is skipped
        // once the owner's verbs have come (1: the game's function does not run; x0 0 as a defined result, though
        // no caller reads one). Row 342 P3: the others' forms' copies' own brain changes are refused while in their
        // fight brain verb (coop_form_copies_game.h). Our own form has no AI (row 342 P-AI): nothing to refuse.
        // Row 523 (design-fix-523 3.4): the verb the BSA is in, or nothing when it was not read (a failed read is not
        // a brain start: 0 would let a held copy's own set run).
        std::int32_t brain_was = 0;
        const bool was_read =
            CoopRuntime::Read(x[0] + CoopBossNative::addr::kBsaBrainVerb, &brain_was, sizeof brain_was);
        const std::optional<std::int32_t> now = was_read ? std::optional<std::int32_t>(brain_was) : std::nullopt;
        if (CoopFormCopiesGame::OnBrainVerb(x[0], t_own_call, brain_was)) {
            x[0] = 0;
            return 1;
        }
        if (!CoopBossNative::TheTable().OnBrainVerb(x[0], static_cast<std::int32_t>(x[1]), (x[2] & 1) != 0,
                                                    t_own_call, now)) {
            return 0;
        }
        x[0] = 0;
        return 1;
    }
    if (id == HOS_COOP_WRAP_BOSS_ORDER && phase == 0) {
        // Row 222: a battle manager's order reaches a sister (x0 its receive node, x1 the message: +4 type, +0x10
        // the payload). A copy's own manager's orders are skipped once the owner's have come (1: the handler does not
        // run; x0 1, what it always returns).
        CoopBossOrders::Table& t = CoopBossOrders::TheTable();
        std::uint32_t type = 0;
        if (x[1] == 0 || !CoopRuntime::Read(x[1] + CoopBossOrders::addr::kMessageType, &type, sizeof type) ||
            !CoopBossOrders::IsOrder(type) || !t.On()) {
            return 0;
        }
        std::uint64_t payload_at = 0;
        CoopBossOrders::Payload payload{};
        if (!CoopRuntime::Read(x[1] + CoopBossOrders::addr::kMessagePayload, &payload_at, sizeof payload_at) ||
            payload_at == 0 || !CoopRuntime::Read(payload_at, payload.data(), payload.size())) {
            return 0;
        }
        namespace oa = CoopBossOrders::addr;
        std::uint64_t context = 0, owner = 0, actor = 0;
        if (!CoopRuntime::Read(x[0] + oa::kNodeContext, &context, sizeof context) || context == 0 ||
            !CoopRuntime::Read(context + oa::kContextOwner, &owner, sizeof owner) || owner == 0 ||
            !CoopRuntime::Read(owner + oa::kOwnerActor, &actor, sizeof actor)) {
            actor = 0;
        }
        if (!t.OnReceive(x[0], actor, type, payload, t_own_call)) {
            return 0;
        }
        x[0] = 1;
        return 1;
    }
    if (id == HOS_COOP_WRAP_BOSS_SHIELD) {
        // fix-twinrova-0140 (patch 0083 / patches-v4 0037, hos_coop_boss_shield.h, coop_boss_shield.h): an actor's
        // Mirror Shield state, asked only by Twinrova's battle manager's query for its target (x0 points at the
        // target's link; at phase 1 x0 the state). Phase 0 finds the target; phase 1 answers, for another player's
        // copy, that player's carried state (the shield that charged and fired is theirs, in their game). Our Link and
        // every other actor keep the game's answer. The game's function always runs.
        thread_local std::uint64_t t_shield_target = 0;
        const auto read = [](std::uint64_t a, void* out, std::size_t n) { return CoopRuntime::Read(a, out, n); };
        if (phase == 0) {
            t_shield_target = coop::host::mirror_shield::target_of(read, x[0]).value_or(0);
            return 0;
        }
        const std::uint64_t target = std::exchange(t_shield_target, 0);
        if (target == 0) {
            return 0;
        }
        std::uint64_t table = 0, local_table = 0;
        const auto link = CoopObjects::OurLinkActor();
        if (link) {
            CoopRuntime::Read(*link + CoopNativeGuard::kActorTable, &local_table, sizeof local_table);
        }
        CoopRuntime::Read(target + CoopNativeGuard::kActorTable, &table, sizeof table);
        const bool ours = link && *link == target;
        const std::uint8_t copy = ours || table == 0 || table == local_table ? 0 : CoopNativeGuard::CopyOf(table);
        // fix-twinrova-reenter-charge-0152 (TheOwn): our own Link's state is 0 while down and for a cycle the down cut.
        const auto read_state = static_cast<std::uint32_t>(x[0]);
        const std::uint32_t game = ours ? CoopBossShield::TheOwn().Of(read_state) : read_state;
        // fix-twinrova-phase1-stuck-0141 (coop_boss_shield.h Fight): the fight's shield, not only the target's. The
        // candidates: our Link (live), each remote player with a copy here and a carried state who is up, each local seat's Link
        // (live). The target's who: ours, its copy's player, its seat, else 0 (not a player: the game's answer).
        std::array<CoopBossShield::Candidate, CoopBossShield::kMaxCandidates> cands{};
        std::size_t n = 0;
        std::uint8_t who = ours ? CoopBossShield::kOurs : copy;
        if (link) {
            cands[n++] = {CoopBossShield::kOurs, CoopBossShield::TheOwn().Of(
                                                     coop::host::mirror_shield::state_of(read, *link).value_or(0))};
        }
        for (std::size_t i = 0; i < CoopNativeGuard::kSlots && n < cands.size(); ++i) {
            const auto number = static_cast<std::uint8_t>(i + 1);
            if (CoopNativeGuard::CopyTable(i) == 0) continue;
            if (const auto s = CoopBossShield::TheTable().Get(number)) cands[n++] = {number, *s};
        }
        for (std::size_t i = 0; i < CoopNativeGuard::kSeatSlots && n < cands.size(); ++i) {
            const std::uint64_t seat = CoopNativeGuard::SeatTable(i);
            if (seat == 0) continue;
            const auto number = static_cast<std::uint8_t>(CoopNativeGuard::kSeatFirst + i);
            cands[n++] = {number, coop::host::mirror_shield::state_of_parts(read, seat).value_or(0)};
            if (!ours && copy == 0 && table == seat) who = number;
        }
        const std::uint32_t answer = CoopBossShield::TheFight().Answer(cands.data(), n, who, game);
        const std::uint8_t held = CoopBossShield::TheFight().Held();
        x[0] = answer;
        // One line per change of who is asked about or what the query gets. For our own Link the module's own read
        // of the same chain (the one each player sends) is logged beside the game's answer: they must agree.
        static std::atomic<std::uint64_t> said{0};
        const std::uint64_t now = CoopBossShield::Pack({copy, ours, answer, held});
        if (said.exchange(now, std::memory_order_relaxed) != now) {
            const std::string whose = held == 0                        ? std::string("nobody's shield active")
                                      : held == CoopBossShield::kOurs ? std::string("our Link's cycle")
                                                                       : "P" + std::to_string(held) + "'s cycle";
            if (ours) {
                const auto chain = coop::host::mirror_shield::state_of(read, target);
                LOG_INFO(Core,
                         "coop: bosses: Mirror Shield query: target our Link, state {} (our own read {}), answered {} "
                         "({})",
                         read_state, chain ? std::to_string(*chain) : std::string("failed"), answer, whose);
            } else if (who != 0) {
                LOG_INFO(Core, "coop: bosses: Mirror Shield query: target P{}'s {}, answered {} ({}; the actor's own {})",
                         who, copy != 0 ? "copy" : "seat Link", answer, whose, game);
            } else {
                LOG_INFO(Core, "coop: bosses: Mirror Shield query: target actor {:#x} ({}), state {}", target,
                         link ? "not a player's" : "our own Link not read just now", game);
            }
        }
        return 0;
    }
    if (id == HOS_COOP_WRAP_CCT_MOVE && phase == 0) {
        // design-boss-rally-0151 P-B (coop_cct_gate.h): the game's change of a CCT move state (x0 the node). A gated
        // boss copy's own ask for a state other than its owner's is refused: the node is set done as the function's
        // own end sets it (hos_coop_cct_move.h) and the function does not run. With no copy gated: one load.
        CoopCctGate::Table& t = CoopCctGate::TheTable();
        if (t.Count() == 0 || x[0] == 0) {
            return 0;
        }
        std::uint64_t holder = 0, inner = 0, actor = 0, value_at = 0;
        std::uint32_t asked = 0;
        if (!CoopRuntime::Read(x[0] + HOS_COOP_CCT_MOVE_HOLDER, &holder, sizeof holder) || holder == 0 ||
            !CoopRuntime::Read(holder + 8, &inner, sizeof inner) || inner == 0 ||
            !CoopRuntime::Read(inner + CoopMoveState::block::kActorSlot, &actor, sizeof actor) ||
            !CoopRuntime::Read(x[0] + HOS_COOP_CCT_MOVE_VALUE, &value_at, sizeof value_at) ||
            (value_at & ~std::uint64_t{3}) == 0 ||
            !CoopRuntime::Read(value_at & ~std::uint64_t{3}, &asked, sizeof asked)) {
            return 0;  // (a link of the chain missing: the game's own path ends it, as shipped)
        }
        if (!t.Refuse(actor, asked, t_own_call)) {
            return 0;
        }
        std::uint32_t w = 0;
        const std::uint64_t at = x[0] + HOS_COOP_CCT_MOVE_STATE;
        if (CoopRuntime::Read(at, &w, sizeof w)) {
            w = CoopMoveState::DoneWord(w);  // (= (w & HOS_COOP_CCT_MOVE_KEEP) | HOS_COOP_CCT_MOVE_DONE)
            CoopRuntime::Write(at, &w, sizeof w);
        }
        return 1;
    }
    if ((id == HOS_COOP_WRAP_BOSS_HAND || id == HOS_COOP_WRAP_BOSS_BODY) && phase == 0) {
        // design-boss-part-targets P6b (coop_boss_orders.h): Bongo Bongo's hand handler (x0 its node, x1 the message:
        // +0 the sender's actor id, +4 type, +0x10 the payload) takes the body's orders; the body's handler its hands'
        // answers. A game that does not decide skips its own once the deciding game's came (1: the handler does not
        // run; x0 1, the message taken).
        CoopBossOrders::Table& t = CoopBossOrders::TheTable();
        namespace oa = CoopBossOrders::addr;
        std::uint32_t type = 0;
        if (x[1] == 0 || !CoopRuntime::Read(x[1] + oa::kMessageType, &type, sizeof type) || !t.On()) {
            return 0;
        }
        const bool hand = id == HOS_COOP_WRAP_BOSS_HAND;
        if (hand ? !CoopBossOrders::IsHandOrder(type) : !CoopBossOrders::IsHandAnswer(type)) {
            return 0;
        }
        std::uint64_t context = 0, owner = 0, actor = 0;
        if (!CoopRuntime::Read(x[0] + oa::kNodeContext, &context, sizeof context) || context == 0 ||
            !CoopRuntime::Read(context + oa::kContextOwner, &owner, sizeof owner) || owner == 0 ||
            !CoopRuntime::Read(owner + oa::kOwnerActor, &actor, sizeof actor)) {
            actor = 0;
        }
        bool skip = false;
        if (hand) {
            std::array<std::uint8_t, oa::kHandOrderPayload> payload{};
            std::uint64_t payload_at = 0;
            const bool read = CoopRuntime::Read(x[1] + oa::kMessagePayload, &payload_at, sizeof payload_at) &&
                              payload_at != 0 && CoopRuntime::Read(payload_at, payload.data(), payload.size());
            if (!read && type == oa::kTypeHandOrder) {
                return 0;  // (no StateId or matrix to keep: runs, as before)
            }
            skip = t.OnHandReceive(x[0], actor, type, payload, t_own_call);
        } else {
            std::uint32_t sender = 0;
            if (!CoopRuntime::Read(x[1] + oa::kMessageSender, &sender, sizeof sender)) {
                return 0;
            }
            skip = t.OnBodyReceive(x[0], actor, sender, type, t_own_call);
        }
        if (!skip) {
            return 0;
        }
        x[0] = 1;
        return 1;
    }
    if (id == HOS_COOP_WRAP_BOSS_TILE && phase == 0) {
        // Ganondorf's floor tiles (P3, coop_boss_orders.h): a tile's handler (x0 its node, x1 the message: +4 type).
        // A mark feeds this game's sweep (the tile's placement hash, as the walk reads it); a copy's own fall is
        // skipped once the owner's matching mask came (1: the handler does not run; x0 1, what it always returns).
        CoopBossOrders::Table& t = CoopBossOrders::TheTable();
        namespace oa = CoopBossOrders::addr;
        std::uint32_t type = 0;
        if (x[1] == 0 || !CoopRuntime::Read(x[1] + oa::kMessageType, &type, sizeof type) ||
            !CoopBossOrders::IsTileMessage(type) || !t.On()) {
            return 0;
        }
        std::uint64_t context = 0, owner = 0, actor = 0;
        if (!CoopRuntime::Read(x[0] + oa::kNodeContext, &context, sizeof context) || context == 0 ||
            !CoopRuntime::Read(context + oa::kContextOwner, &owner, sizeof owner) || owner == 0 ||
            !CoopRuntime::Read(owner + oa::kOwnerActor, &actor, sizeof actor)) {
            actor = 0;
        }
        std::uint64_t hash = 0;
        if (type == oa::kTypeTileMark && actor != 0) {
            std::uint64_t placement = 0;
            if (!CoopRuntime::Read(actor + oa::kActorPlacement, &placement, sizeof placement) || placement == 0 ||
                !CoopRuntime::Read(placement + oa::kPlacementHash, &hash, sizeof hash)) {
                hash = 0;  // (a zero hash makes the sweep unsound: not synced, as before)
            }
        }
        if (!t.OnTileReceive(x[0], actor, type, hash, t_own_call)) {
            return 0;
        }
        x[0] = 1;
        return 1;
    }
    if (id == HOS_COOP_WRAP_ATTENTION_PICK && phase == 0) {
        // Row 337 root fix (patch 0051, hos_coop_attention_pick.h): an attention receiver's pick (x0 the receiver,
        // x1 the ActionType mask, w2 / w3). For our downed child's receiver and (0, -1, -1) the dbno body answers the
        // list's Crawl entry (the CrawlAnchor's), so a target the game sorted before it no longer hides the game's
        // crawl offer (the do action) or the crawl's enter. Fast: one compare for every other receiver.
        // carry-doors-2: while a door is opened with a carried player just set down, our Link's pick is the door.
        if (const auto door = CoopLiftPlayerGame::PickDoor(
                x[0], x[1], static_cast<std::uint32_t>(x[2]), static_cast<std::uint32_t>(x[3]),
                [](std::uint64_t a, void* out, std::size_t n) { return CoopRuntime::Read(a, out, n); })) {
            x[0] = *door;
            return 1;
        }
        if (x[0] == 0 || x[0] != CoopDbno::Body::TheCrawl().PickReceiver()) {
            return 0;
        }
        const std::optional<std::uint64_t> entry = CoopDbno::Body::TheCrawl().PickCrawl(
            x[0], x[1], static_cast<std::uint32_t>(x[2]), static_cast<std::uint32_t>(x[3]),
            [](std::uint64_t a, void* out, std::size_t n) { return CoopRuntime::Read(a, out, n); });
        if (entry) {
            x[0] = *entry;
            return 1;
        }
        return 0;
    }
    if (id == HOS_COOP_WRAP_STEER_MOVE && phase == 0) {
        // Rows 44 + 337 (patch 0056, hos_coop_steer_move.h): a character's wanted move (x0 the work, x1 the direction,
        // s0 the speed). While the dbno body steers our downed Link held lying (the game's main+0x2e78250 with our
        // direction block), the game's own writes for his work (its stops among them) are skipped, so they cannot
        // cancel the steer in any frame order; ours run. Fast: one compare for every other mover.
        // throw-c (CoopLiftPlayer::thrown_fly): the same for our thrown Link while it flies by its mover: the game's
        // own writes for its work (Fall's every-frame one, main+0x27da9b0) are skipped; ours run.
        const std::uint64_t ours = CoopDbno::Body::TheCrawl().SteerWork();
        const std::uint64_t flying = CoopLiftPlayer::thrown_fly::TheMover().Work();
        if (x[0] == 0 || (x[0] != ours && x[0] != flying)) {
            return 0;
        }
        const std::uint64_t now_us = static_cast<std::uint64_t>(
            std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now().time_since_epoch())
                .count());
        if (x[0] == flying && CoopLiftPlayer::thrown_fly::TheMover().Skip(x[0], x[1], now_us)) {
            return 1;
        }
        return x[0] == ours && CoopDbno::Body::TheCrawl().SkipMove(x[0], x[1], now_us) ? 1 : 0;
    }
    if (id == HOS_COOP_WRAP_CRAWL_TURN && phase == 0) {
        // Rows 44 + 337 (patch 0055, hos_coop_crawl_turn.h): the crawl's move step (x0 the crawl node). The game's
        // crawl goes along the axis its enter wrote once (node +0x6c) and turns Link's body to it. For our downed
        // child's node in the moving state the dbno body turns that axis toward the stick (camera-relative); the
        // game's step always runs. Fast: one compare for every other crawl (TurnActor is 0 unless ours crawls).
        CoopDbno::Body::Crawl& crawl = CoopDbno::Body::TheCrawl();
        const std::uint64_t ours = crawl.TurnActor();
        std::uint64_t a = 0;
        std::uint64_t actor = 0;
        if (ours == 0 || x[0] == 0 || !CoopRuntime::Read(x[0] + 8, &a, sizeof a) || a == 0 ||
            !CoopRuntime::Read(a + 8, &a, sizeof a) || a == 0 || !CoopRuntime::Read(a + 0x1f0, &actor, sizeof actor) ||
            actor != ours) {
            return 0;  // (the node's actor, c_229.cpp f_71027d3640)
        }
        std::uint32_t state = 0;
        std::array<float, 3> axis{};
        if (!CoopRuntime::Read(x[0] + 0x20, &state, sizeof state) ||
            !CoopRuntime::Read(x[0] + 0x6c, axis.data(), sizeof axis)) {
            return 0;
        }
        const std::uint64_t now_us = static_cast<std::uint64_t>(
            std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now().time_since_epoch())
                .count());
        std::optional<CoopDbno::Body::Crawl::Ground> ground;
        if (const auto stick = crawl.FreshStick(now_us)) {
            const auto camera = CoopCamera::Now();
            const auto on = camera ? CoopEnemyForms::StickOnGround(camera->clip_from_world, stick->x, stick->y)
                                   : std::nullopt;
            if (on) {
                ground = CoopDbno::Body::Crawl::Ground{on->yaw, on->length};
            }
        }
        if (const auto turned = crawl.TurnAxis(actor, state, axis, ground, now_us)) {
            CoopRuntime::Write(x[0] + 0x6c, turned->data(), sizeof *turned);
        }
        return 0;
    }
    if (id == HOS_COOP_WRAP_CRAWL_ROOM && phase == 0) {
        // 0.13.0 downed-move (patch 0046, hos_coop_crawl.h): the game's crawl asks whether the player (x0) has room
        // to stand up. For our downed child the answer is "no room" (the game's false), so its crawl goes on with
        // its own clips, stick movement and camera; everything else runs the game's own check.
        if (CoopDbno::Body::TheCrawl().NoRoom(x[0])) {
            x[0] = 0;
            return 1;
        }
        return 0;
    }
    if (id == HOS_COOP_WRAP_ITEM_STEP && phase == 0) {
        // design-carry-slot phase 1 (patch 0066, hos_coop_item_step.h): a Player's item object follows the save's
        // selected item (x0 the item object, +0x110 its actor). It reads OUR save on every Player actor, and on a
        // change takes the old item's piece off (the hand slot emptied), so my item switch took another player's held
        // piece out of their hands on my screen. For the actors the Director dresses itself it is skipped (1; x0 0,
        // which the selected-item step never reads); our own Link and a local co-op player's are never among them.
        // Fast: one read and a compare per published actor.
        // A new copy the Director has not taken yet counts by its name (DressedByUsOrNew: two small reads more).
        std::uint64_t actor = 0;
        BridgeGuest guest;
        if (x[0] == 0 || !CoopRuntime::Read(x[0] + 0x110, &actor, sizeof actor) ||
            !CoopPuppet::TheDirector().DressedByUsOrNew(guest, actor)) {
            return 0;
        }
        // Once per skipped actor (design Not proven 5): the item its item object is left with, and that item's code.
        static std::array<std::atomic<std::uint64_t>, 32> said{};
        bool known = false;
        for (const auto& s : said) known = known || s.load(std::memory_order_relaxed) == actor;
        if (!known) {
            static std::mutex said_mutex;
            static std::size_t said_next = 0;
            std::lock_guard<std::mutex> guard(said_mutex);
            bool again = false;
            for (const auto& s : said) again = again || s.load(std::memory_order_relaxed) == actor;
            if (!again) {
                said[said_next++ % said.size()].store(actor, std::memory_order_relaxed);
                std::int32_t item = -1;
                std::int32_t code = -1;
                CoopRuntime::Read(x[0] + 0x10, &item, sizeof item);
                CoopRuntime::Read(x[0] + 0x44, &code, sizeof code);
                LOG_INFO(Core, "coop: puppets: actor {:#x} item step skipped: its item object holds item {}, code {}",
                         actor, item, code);
            }
        }
        // design-carry-slot P3b: their item object takes THEIR item (PLAYER_EQUIP item), as the game's own set item
        // main+0x945fd0 stores it; the game's main+0x30157a0 derives its code (+0x44) the same frame. Unknown (an
        // older peer): left as it is (P1).
        if (const auto theirs = CoopPuppet::TheDirector().ItemOf(actor)) {
            SetTheirItem(x[0], *theirs);
        }
        x[0] = 0;
        return 1;
    }
    if (id == HOS_COOP_WRAP_ITEM_READ && phase == 0) {
        // design-carry-slot P3b (patch 0098, hos_coop_item_read.h): the save's selected item read main+0x17b6e0.
        // Hookshot calls here only while a copy context note is open (another player's actor in its update); inside
        // their real Player's update the read is theirs (the aim/hold tests main+0xc03ab0 / main+0x5ea5dc), not ours.
        std::optional<std::uint64_t> note_actor;
        if (const auto note = CoopCopyCtx::TheTable().Now(ctx)) note_actor = note->actor;
        return CoopItemRead::Answer(note_actor,
                                    [](std::uint64_t a) { return CoopPuppet::TheDirector().ItemOf(a); }, x);
    }
    if (id == HOS_COOP_WRAP_EQUIP_SKIP && phase == 0) {
        // gear-refused-0130 (patch 0058, hos_coop_equip_skip.h): the game's equip from the save (x0 an EquipmentUser,
        // +0x18 its actor; w1 the slot kind). An EquipmentUser's own setup calls it once ready, 0..N frames after the
        // actor is made, and on our copies of Link it wore OUR save's sword and shield over the other player's. For
        // the actors the Director dresses itself it is skipped (1; x0 0, which its callers do not read); our own Link
        // and a local co-op player's are never among them. Fast: one read and a compare per published actor.
        // A new copy the Director has not taken yet counts by its name (DressedByUsOrNew: two small reads more).
        std::uint64_t actor = 0;
        BridgeGuest guest;
        if (x[0] == 0 || !CoopRuntime::Read(x[0] + 0x18, &actor, sizeof actor) ||
            !CoopPuppet::TheDirector().DressedByUsOrNew(guest, actor)) {
            return 0;
        }
        x[0] = 0;
        return 1;
    }
    if ((id == HOS_COOP_WRAP_POSE_PLAY || id == HOS_COOP_WRAP_POSE_PLAY_2) && phase == 0) {
        // 0.13.0 downed-move root fix (patch 0049, hos_coop_pose_play.h): the game plays an AS command (x0 the
        // request). On our downed Link held in a lying pose, slot 0, the game's own command is answered "played"
        // (its skip-if-same answer, 1) and not played, so the game's ground verb moves him in the pose. Fast: one
        // read and a compare for every other actor. Row 44 (patch 0057, hos_coop_pose_play2.h): the game's other
        // play request main+0xace1b0 takes the same request and answer; the Player's own 'Move' (and the adult's
        // 'DamageS') play through it, so without it the held Link was drawn upright every frame (rc17d).
        // lift-anim-0131 (coop_carried_pose.h): the same for a third game's carriers' real Players held in their carry
        // (TheCarriers, only while one is held). Our own carried Link is no longer held in a pose here
        // (design-carry-free-actions P3: it plays the game's own Wait and items in the hands).
        // Ganon in a multiplayer fight: his attacks play faster (coop_boss_pieces.h GanonRate: only the request's rate,
        // +0x14, is changed, so his hits, steps and shots come with the animation). One load while he is not here.
        if (CoopBossPieces::TheFastGanons().Any()) GanonAttackSpeed(x[0]);
        const std::uint64_t held = CoopDbno::Body::TheCrawl().HeldActor();
        const bool carriers = CoopCarriedPose::TheCarriers().Any();
        std::uint64_t actor = 0;
        if ((held == 0 && !carriers) || !CoopRuntime::Read(x[0], &actor, sizeof actor) || actor == 0 ||
            (actor != held && !carriers)) {
            return 0;
        }
        std::int32_t slot = -1;
        std::uint64_t text = 0;
        char name[32] = {};  // (31 read: the pose names and a horse's prefixes are shorter; a longer one is no pose)
        if (!CoopRuntime::Read(x[0] + 0x10, &slot, sizeof slot) || slot != 0 ||
            !CoopRuntime::Read(x[0] + 8, &text, sizeof text) || text == 0 ||
            !CoopRuntime::Read(text, name, sizeof name - 1)) {
            return 0;
        }
        if (actor == held ? CoopDbno::Body::TheCrawl().SkipPlay(actor, slot, std::string_view(name))
                          : CoopCarriedPose::TheCarriers().SkipPlay(actor, slot, std::string_view(name),
                                                                    CoopCarriedPose::SteadyMs())) {
            x[0] = 1;
            return 1;
        }
        return 0;
    }
    if (id == HOS_COOP_WRAP_CRAWL_CAMERA && phase == 0) {
        // cam-shake-0131 (patch 0064, hos_coop_crawl_camera.h): the PlayerCamera switcher's update (x0 its node), right
        // before it reads its owner's flags word. For our downed Link's PlayerCamera the dbno body sets the Crawl bit
        // in that word here, on the game's thread, so every switcher read sees it (set from the present thread it was
        // seen in some frames only and the camera shook). The game's function always runs. Fast: one load otherwise.
        BridgeGuest guest;
        CoopDbno::Body::TheCrawl().SwitcherCamera(guest, x[0]);
        // design-native-copies-uses-0144 U3 (N-U4, log only): our camera's state word, while a copy can aim.
        if (CoopNativeInput::AimWatch::Watching()) AimWatchCamera(x[0]);
        return 0;
    }
    if (id == HOS_COOP_WRAP_POSE_SLOT && phase == 0) {
        // Row 44 root fix (patch 0059, hos_coop_pose_slot.h): the game's slot play (x0 the AS controller, x1 points at
        // the command's char*, w2 the slot). Every play ends here, also the Player's own state steps' (they call it
        // straight, past 0049's and 0057's requests: rc17f, a held downed Link drawn upright, 0 skips). On our downed
        // Link held in a lying pose (his controller), slot 0, the game's own command is answered "played" (1) and not
        // played. Fast: one compare for every other controller.
        // lift-anim-0131: the same for a third game's held carriers' controllers (coop_carried_pose.h; our own
        // carried Link is not held since design-carry-free-actions P3).
        const std::int32_t slot = static_cast<std::int32_t>(x[2] & 0xffffffffu);
        // enemy-sync phase 1 (reports/design-enemy-sync.md, coop_copy_gate.h): a plain enemy's copy is a body (phase 6:
        // a boss's and its parts' too). Its
        // own AI's slot-0 play is answered "played" and not played; the Mover's play of the owner's animation runs
        // inside our own game call (RunCalls' OwnCall, synchronous on this thread: t_own_call) and goes on. Its own
        // plain stun still plays (the N4 fallback; phase 4 keeps it uncovered: CoversOwnReaction). Fast: `slot`
        // first, then one load with no copies.
        // design-boss-copy-smooth-0151 S2: every slot (a boss copy's other slots are refused too; Refuse says which).
        if (x[0] != 0 && CoopCopyGate::TheTable().Count() != 0) {
            std::uint64_t text = 0;
            char name[CoopCopyGate::Table::kName] = {};
            const auto read_name = [&] {
                return x[1] != 0 && CoopRuntime::Read(x[1], &text, sizeof text) && text != 0 &&
                       CoopRuntime::Read(text, name, sizeof name - 1);
            };
            // Phase 6: a boss copy's own stun (row 169, its weak-point hit's only sign) plays too, until its bound.
            const auto own_stun = [](std::string_view n, CoopCopyGate::Pass pass) {
                return pass == CoopCopyGate::Pass::plain_stun ? CoopObjects::IsPlainStunAnimation(n)
                       : pass == CoopCopyGate::Pass::boss_stun ? CoopObjects::IsStunAnimation(n)
                       : pass == CoopCopyGate::Pass::boss_stun_no_fall
                           ? CoopObjects::IsStunAnimation(n) && !n.starts_with("Fall")
                           : false;
            };
            if (!t_own_call && CoopCopyGate::TheTable().JustLifted(x[0])) {
                CoopCopyGate::TheTable().NotePassed(x[0], slot);  // (its own AI's, just made ours: it runs)
            }
            if (CoopCopyGate::TheTable().Gated(x[0]) && !t_own_call && read_name() &&
                CoopCopyGate::TheTable().Refuse(x[0], slot, t_own_call, std::string_view(name), own_stun)) {
                x[0] = 1;
                return 1;
            }
        }
        const std::uint64_t held = CoopDbno::Body::TheCrawl().HeldController();
        const bool carriers = CoopCarriedPose::TheCarriers().Any();
        if (x[0] == 0 || (x[0] != held && !carriers) || slot != 0) {
            return 0;
        }
        std::uint64_t text = 0;
        char name[32] = {};  // (31 read: the pose names and a horse's prefixes are shorter; a longer one is no pose)
        if (x[1] == 0 || !CoopRuntime::Read(x[1], &text, sizeof text) || text == 0 ||
            !CoopRuntime::Read(text, name, sizeof name - 1)) {
            return 0;
        }
        if (x[0] == held ? CoopDbno::Body::TheCrawl().SkipSlotPlay(x[0], slot, std::string_view(name))
                         : CoopCarriedPose::TheCarriers().SkipSlotPlay(x[0], slot, std::string_view(name),
                                                                       CoopCarriedPose::SteadyMs())) {
            x[0] = 1;
            return 1;
        }
        return 0;
    }
    if (id == HOS_COOP_WRAP_SHOOTER_PREPARE || id == HOS_COOP_WRAP_SHOOTER_SHOOT ||
        id == HOS_COOP_WRAP_SHOOTER_SLEEP) {
        // Row 286's probe: read and logged, nothing changed, both phases on the same game thread. A call inside a
        // call (a woken bullet's own) gets its own place: phase 1 ends the newest of its function.
        // Rows 222, 286 (coop_boss_shooter_table.h): the table answers a copy's own AI call and keeps what the
        // owner's game took; `seen` pairs the same way. A skipped call gets no phase 1: its entries end here.
        thread_local std::vector<std::pair<std::uint32_t, CoopShooterProbe::Call>> calls;
        thread_local std::vector<std::pair<std::uint32_t, CoopBossShooter::Seen>> seen;
        // fix-twinrova-field (coop_boss_fields.h): the same for a boss shot's own Shooter.
        thread_local std::vector<std::pair<std::uint32_t, CoopBossFields::Seen>> fields;
        // twinrova-beam-both: the same for the players' Mirror Shields. A shooter is in one table at most, so at most
        // one of the two answers in the game's place.
        thread_local std::vector<std::pair<std::uint32_t, CoopBossShooter::Seen>> shield_seen;
        CoopShieldShots::Shields& shields = CoopShieldShots::TheShields();
        CoopShooterProbe::Probe& probe = CoopShooterProbe::TheProbe();
        CoopBossShooter::Table& table = CoopBossShooter::TheTable();
        const CoopShooterProbe::Reader read = [](std::uint64_t a, void* out, std::size_t n) {
            return CoopRuntime::Read(a, out, n);
        };
        if (phase == 0) {
            if (probe.On()) {
                if (calls.size() >= 8) {  // (a call that never ended)
                    calls.clear();
                }
                const CoopShooterProbe::Fn fn = id == HOS_COOP_WRAP_SHOOTER_PREPARE ? CoopShooterProbe::Fn::prepare
                                                : id == HOS_COOP_WRAP_SHOOTER_SHOOT ? CoopShooterProbe::Fn::shoot
                                                                                    : CoopShooterProbe::Fn::sleep;
                calls.emplace_back(id, CoopShooterProbe::Begin(read, fn, x[0], x[1], x[2], x[30], t_own_call));
            }
            if (table.On()) {
                if (seen.size() >= 8) {  // (a call that never ended)
                    seen.clear();
                    fields.clear();
                }
                const CoopBossShooter::Kind kind = id == HOS_COOP_WRAP_SHOOTER_PREPARE ? CoopBossShooter::Kind::prepare
                                                   : id == HOS_COOP_WRAP_SHOOTER_SHOOT ? CoopBossShooter::Kind::shoot
                                                                                       : CoopBossShooter::Kind::sleep;
                CoopBossShooter::Seen s{};
                CoopBossShooter::Seen shield{};
                const CoopBossShooter::Writer write = [](std::uint64_t at, const void* in, std::size_t n) {
                    return CoopRuntime::Write(at, in, n);
                };
                CoopBossShooter::Answer a = table.OnCall(read, kind, x[0], x[1], x[2], t_own_call, &s, write,
                                                        CoopRuntime::MainBase());
                CoopBossFields::Seen f{};
                if (!a.skip && !s.valid) {
                    a = CoopBossFields::TheTable().OnCall(read, kind, x[0], x[1], t_own_call, CoopRuntime::MainBase(),
                                                          &f);
                }
                if (!a.skip && !s.valid && !f.valid) {
                    a = shields.OnCall(read, kind, x[0], x[1], x[2], t_own_call, &shield, write,
                                       CoopRuntime::MainBase());
                }
                if (a.skip) {
                    if (probe.On() && !calls.empty() && calls.back().first == id) {
                        const CoopShooterProbe::Call call = std::move(calls.back().second);
                        calls.pop_back();
                        probe.End(read, call, a.x0, CoopRuntime::MainBase(), SteadyMs());
                    }
                    x[0] = a.x0;
                    return 1;
                }
                seen.emplace_back(id, s);
                fields.emplace_back(id, std::move(f));
                if (shield_seen.size() >= 8) {
                    shield_seen.clear();
                }
                shield_seen.emplace_back(id, shield);
            }
            return 0;
        }
        if (!calls.empty() && calls.back().first == id) {
            const CoopShooterProbe::Call call = std::move(calls.back().second);
            calls.pop_back();
            probe.End(read, call, x[0], CoopRuntime::MainBase(), SteadyMs());
        }
        if (!seen.empty() && seen.back().first == id) {
            const CoopBossShooter::Seen s = seen.back().second;
            seen.pop_back();
            table.OnDone(s, x[0], SteadyMs());
        }
        if (!fields.empty() && fields.back().first == id) {
            const CoopBossFields::Seen f = std::move(fields.back().second);
            fields.pop_back();
            CoopBossFields::TheTable().OnDone(f, x[0], SteadyMs());
        }
        if (!shield_seen.empty() && shield_seen.back().first == id) {
            const CoopBossShooter::Seen s = shield_seen.back().second;
            shield_seen.pop_back();
            shields.OnDone(s, x[0], SteadyMs());
        }
        return 0;
    }
    if (id == HOS_COOP_WRAP_ACTION_VERB && phase == 0) {
        // Native boss sync: a boss's action verb request (x0 BSA, x1 the request in guest memory).
        CoopBossNative::Table& t = CoopBossNative::TheTable();
        CoopDbno::Body::Crawl& crawl = CoopDbno::Body::TheCrawl();
        // design-trial-seats-0145 S1 (4.4): a split-screen seat's PreDie in a run is a life its guard did not hold (a
        // script, the guard off): said once a fall, never answered (a seat is not a copy: its death is the game's).
        if (x[1] != 0) {
            if (const int seat = CoopDbno::SeatOfBsa(x[0]); seat != 0) {
                CoopBossNative::Request seat_r{};
                if (CoopRuntime::Read(x[1], seat_r.data(), seat_r.size())) {
                    if (const auto ask = CoopBossNative::ActionFromRequest(seat_r);
                        ask && ask->verb == CoopNativeGuard::kPreDieVerb) {
                        CoopDbno::NoteSeatPreDie(seat);
                    }
                }
            }
        }
        if (x[1] == 0 || (!t.ActionsOn() && !crawl.IsOurs(x[0]) && !CoopEnemyFormsGame::IsForm(x[0]) &&
                          !CoopFormCopiesGame::IsCopy(x[0]) && CoopNativeGuard::CopyOfBsa(x[0]) == 0)) {
            return 0;
        }
        CoopBossNative::Request r{};
        if (!CoopRuntime::Read(x[1], r.data(), r.size())) {
            return 0;
        }
        std::int32_t brain_now = 0;  // the brain verb its AI asks in (its own asks are kept per verb)
        const bool brain_read =
            CoopRuntime::Read(x[0] + CoopBossNative::addr::kBsaBrainVerb, &brain_now, sizeof brain_now);
        const std::optional<std::int32_t> brain = brain_read ? std::optional(brain_now) : std::nullopt;
        // Row 342 P-AI: our enemy form's moves are only the pad's (coop_enemy_forms_game.h OnRequest): any other ask
        // but the world's is answered as taken.
        if (std::uint64_t form_answer = 0; CoopEnemyFormsGame::OnRequest(x[0], r, t_own_call, &form_answer) ||
                                           CoopFormCopiesGame::OnRequest(x[0], r, t_own_call, &form_answer, brain)) {
            x[0] = form_answer;  // (row 342 P3: and the others' forms' copies, driven by their players' moves)
            return 1;
        }
        // Rows 548 / 828: another player's real Player (a listed native copy) never judges its own end: its own
        // PreAbyss (the void-out reaction, whose node asked DmF_SY_FallDown every frame after the event wrap's refusal)
        // and PreDie (the death reaction, Delayed_GameOver the same way) are answered as taken (coop_native_guard.h
        // CopySkipsVerb / kCopyJudgedVerbs). Its player's game judges them.
        if (!t_own_call) {
            if (const std::uint8_t copy = CoopNativeGuard::CopyOfBsa(x[0])) {
                if (const auto copy_ask = CoopBossNative::ActionFromRequest(r);
                    copy_ask && CoopNativeGuard::CopySkipsVerb(copy_ask->verb)) {
                    // fix-morpha-stuck-0153: not skipped into a swim for ever: its player is on land, so it waits.
                    std::int32_t swim_verb = 0;
                    std::uint64_t swim_bits = 0;
                    if (CoopRuntime::Read(CoopBossNative::addr::ActionVerbAt(x[0], 0), &swim_verb, sizeof swim_verb) &&
                        CoopRuntime::Read(CoopBossNative::addr::ActionAttributesAt(x[0], swim_verb), &swim_bits,
                                          sizeof swim_bits) &&
                        CoopNativeGuard::CopyLeavesSwim(copy, copy_ask->verb, copy_ask->slot,
                                                        CoopBossNative::addr::IsSwim(swim_bits))) {
                        CoopBossNative::Request wait = r;
                        CoopLiftPlayer::RequestToWait(wait);
                        if (CoopRuntime::Write(x[1], wait.data(), wait.size())) {
                            CoopNativeGuard::NoteCopyLeftSwim(copy, swim_verb);
                            return 0;  // (the game takes its own request, now Wait)
                        }
                    }
                    CoopNativeGuard::NoteCopyVerbSkipped(copy, copy_ask->verb);
                    x[0] = CoopBossNative::addr::kActionTaken;
                    return 1;
                }
                // fix-epona-seat-ride-command-0144: a copy seated on its horse copy is not falling (its own Fall,
                // SlippingDown, Slide answered as taken while seated; the bit is never set with the horse seat off).
                if (const auto seat_ask = CoopNativeGuard::Seated(copy) ? CoopBossNative::ActionFromRequest(r)
                                                                         : std::nullopt;
                    seat_ask && CoopNativeGuard::CopySeatedSkipsVerb(copy, seat_ask->verb)) {
                    CoopNativeGuard::NoteCopySeatedVerbSkipped(copy, seat_ask->verb);
                    x[0] = CoopBossNative::addr::kActionTaken;
                    return 1;
                }
            }
        }
        // Row 461 (design-fix-460-461; owner: "When I first lifted the other player the player voided out."): our Link
        // in another player's hands is not falling: its own PreAbyss (the game's void-out reaction) is answered as
        // taken while held (coop_lift_player.h HeldSkipsVerb). Before the crawl, so a downed Link carried (row 317)
        // is covered in the hands and the crawl's own rule runs once out of them.
        if (!t_own_call && crawl.IsOurs(x[0])) {
            if (const auto held_ask = CoopBossNative::ActionFromRequest(r);
                held_ask && CoopLiftPlayer::HeldSkipsVerb(CoopPuppet::OurLinkHeldInHands(), held_ask->verb)) {
                CoopPuppet::NoteHeldPreAbyssSkipped();
                x[0] = CoopBossNative::addr::kActionTaken;
                return 1;
            }
        }
        // Down but not out (coop_dbno_body.h): while our Link is down it stays in the game's Crawl; the
        // game's other actions for it (a hit's reaction, walk, items) are skipped, answered as taken.
        if (crawl.Skip(x[0], r, t_own_call)) {
            x[0] = CoopBossNative::addr::kActionTaken;
            return 1;
        }
        // A friend's hit freed our Link (coop_friend_frees.h): no scream freezes him again for a while.
        if (!t_own_call && crawl.IsOurs(x[0])) {
            if (const auto freeze = CoopBossNative::ActionFromRequest(r);
                freeze && CoopFriendFrees::TheRescue().Skips(freeze->verb, FreesNowMs())) {
                x[0] = CoopBossNative::addr::kActionTaken;
                return 1;
            }
        }
        // design-pvp-nut-stun: while a nut's stun holds our Link in the game's Paralyze, the game's other actions on its
        // slot are skipped (the world's and the body's reactions run). After the crawl's: a downed Link is never stunned.
        if (CoopPvpStunGame::Skip(x[0], r, t_own_call, crawl.IsOurs(x[0]))) {
            x[0] = CoopBossNative::addr::kActionTaken;
            return 1;
        }
        // design-carry-free-actions P1 (owner 12-07: carried players use their slingshot, boomerang, any equipment;
        // they just can't move): our Link in another player's hands stays in the game's own Wait, whose own children
        // start every item, attack and the shield. Its own main-slot move/air asks (CoopLiftPlayer::kHeldMoveVerbs) are
        // taken while it is in Wait already, else rewritten in place to Wait and let through (HeldVerb, RequestToWait).
        // After the PvP stun (a stunned Link stays stunned) and before the boss table (our Link is no boss).
        if (!t_own_call && crawl.IsOurs(x[0]) && HeldFreeHere()) {
            std::int32_t main_now = 0;
            const auto ask = CoopBossNative::ActionFromRequest(r);
            if (ask && ask->slot == static_cast<std::int32_t>(CoopLiftPlayer::kMainSlot) &&
                CoopRuntime::Read(CoopBossNative::addr::ActionVerbAt(x[0], CoopLiftPlayer::kMainSlot), &main_now,
                                  sizeof main_now)) {
                const CoopLiftPlayer::HeldAsk what = CoopLiftPlayer::HeldVerb(ask->verb, main_now);
                CoopLiftPlayerGame::NoteHeldAsk(ask->verb, what, main_now);
                if (what == CoopLiftPlayer::HeldAsk::to_wait) {
                    static_assert(CoopLiftPlayer::held_request::kSize == CoopBossNative::addr::kRequestSize &&
                                  CoopLiftPlayer::held_request::kPlaces == CoopBossNative::addr::kReqPlaces &&
                                  CoopLiftPlayer::held_request::kHasPlug == CoopBossNative::addr::kReqHasPlug &&
                                  CoopLiftPlayer::held_request::kVerb == CoopBossNative::addr::kReqVerb &&
                                  CoopLiftPlayer::held_request::kFlags == CoopBossNative::addr::kReqFlags &&
                                  CoopLiftPlayer::held_request::kStartOver == CoopBossNative::addr::kReqStartOver);
                    CoopLiftPlayer::RequestToWait(r);
                    if (CoopRuntime::Write(x[1], r.data(), r.size())) {
                        return 0;  // (the game takes its own request, now Wait)
                    }
                }
                if (what != CoopLiftPlayer::HeldAsk::pass) {  // taken, or a rewrite not written: never a move
                    x[0] = CoopBossNative::addr::kActionTaken;
                    return 1;
                }
            }
        }
        // Heroes vs Villains: a flying spirit's Link starts no climb by himself (CoopHvSpirit::ClimbAsk).
        if (!t_own_call && crawl.IsOurs(x[0]) && CoopHvSpiritGame::RefusesClimb()) {
            std::int32_t main_now = 0;
            const auto ask = CoopBossNative::ActionFromRequest(r);
            if (ask && ask->slot == static_cast<std::int32_t>(CoopLiftPlayer::kMainSlot) &&
                CoopRuntime::Read(CoopBossNative::addr::ActionVerbAt(x[0], CoopLiftPlayer::kMainSlot), &main_now,
                                  sizeof main_now)) {
                const CoopLiftPlayer::HeldAsk what = CoopHvSpirit::ClimbAsk(true, ask->verb, main_now);
                if (what != CoopLiftPlayer::HeldAsk::pass) {
                    CoopHvSpiritGame::NoteClimbRefused(ask->verb);
                    if (what == CoopLiftPlayer::HeldAsk::to_wait) {
                        CoopLiftPlayer::RequestToWait(r);
                        if (CoopRuntime::Write(x[1], r.data(), r.size())) {
                            return 0;  // (the game takes its own request, now Wait)
                        }
                    }
                    x[0] = CoopBossNative::addr::kActionTaken;
                    return 1;
                }
            }
        }
        if (!t.ActionsOn()) {
            return 0;
        }
        // A Wolfos pack's howl and flank (coop_wolfos_pack.h): before the ask is read on, so the copies get what is played.
        if (!t_own_call && CoopWolfosPack::ThePack().Any()) {
            if (std::uint64_t changed = 0; WolfosAsk(x[0], r, changed)) {
                if (!CoopRuntime::Write(x[1], r.data(), r.size())) {
                    return 0;
                }
                x[2] = changed;
            }
        }
        // ... and none of ours grabs him; the one that holds him lets go (before the ask is read on, for the copies).
        if (!t_own_call) {
            const auto grab = CoopBossNative::ActionFromRequest(r);
            std::int32_t running = 0;
            if (grab && grab->slot == 0 && grab->verb == CoopFriendFrees::kGrab &&
                CoopRuntime::Read(CoopBossNative::addr::ActionVerbAt(x[0], 0), &running, sizeof running)) {
                const auto answer = CoopFriendFrees::TheRescue().On(x[0], grab->verb, running, FreesNowMs());
                if (answer == CoopFriendFrees::Ask::busy) {
                    x[0] = CoopBossNative::addr::kActionSlotBusy;
                    return 1;
                }
                if (answer == CoopFriendFrees::Ask::wait) {
                    CoopLiftPlayer::RequestToWait(r);
                    if (!CoopRuntime::Write(x[1], r.data(), r.size())) {
                        return 0;
                    }
                    x[2] = 1;
                }
            }
        }
        // Ganon's Keese do not all dive at one player at once (coop_ganon_helpers.h Dives): it asks again.
        if (!t_own_call && CoopGanonHelpers::TheDives().Any()) {
            const auto dive = CoopBossNative::ActionFromRequest(r);
            std::int32_t running = 0;
            if (dive && dive->slot == 0 && dive->verb == CoopGanonHelpers::Dives::kDive &&
                CoopRuntime::Read(CoopBossNative::addr::ActionVerbAt(x[0], 0), &running, sizeof running) &&
                CoopGanonHelpers::TheDives().Holds(x[0], dive->verb, running, FreesNowMs())) {
                x[0] = CoopBossNative::addr::kActionSlotBusy;
                return 1;
            }
        }
        // Row 222 part 2: the plug's name, the move's variation ('Ice', a feint, ...), kept by an owner to send.
        std::optional<std::string> plug_name;
        if (r[CoopBossNative::addr::kReqHasPlug] == 1) {
            std::uint64_t plug = 0;
            std::memcpy(&plug, r.data() + CoopBossNative::addr::kReqPlug, sizeof plug);
            plug_name = CoopBossNative::VariantName(
                [](std::uint64_t a, void* out, std::size_t n) { return CoopRuntime::Read(a, out, n); }, plug);
            if (plug_name) {
                g_plug_read.fetch_add(1, std::memory_order_relaxed);
            } else {
                g_plug_unread.fetch_add(1, std::memory_order_relaxed);
            }
        }
        std::optional<CoopBossNative::Request> renamed;
        std::uint64_t answer = CoopBossNative::addr::kActionTaken;
        std::optional<CoopBossNative::Request> replaced;
        if (!t.OnActionVerb(x[0], r, (x[2] & 1) != 0, t_own_call, std::move(plug_name), &renamed, &answer, brain,
                            &replaced)) {
            if (replaced) {
                // fix-phantom-only-flies-r4-0152: its AI's ask of another move while his asked knock-down plays goes
                // to the game as that knock-down's own repeat (changed 0), which runs its module this frame. Not
                // written: answered busy, as round 3 did (his fall does not run that frame, but is not cut).
                if (CoopRuntime::Write(x[1], replaced->data(), replaced->size())) {
                    x[2] &= ~std::uint64_t{1};
                    return 0;
                }
                x[0] = CoopBossNative::addr::kActionSlotBusy;
                return 1;
            }
            if (renamed) {
                // Row 222: a copy's own ask of the owner's move, run with the owner's variation: its plug and
                // has-plug set before the game reads the request (0x38..0x40).
                // ganondorf-hang-0153: or our own boss's endless hit reaction, now its Provoke (verb, places and flags
                // too): the whole request, the rest of it as read above.
                CoopRuntime::Write(x[1], renamed->data(), renamed->size());
            }
            return 0;
        }
        // Skipped: the result its callers pass up is what the game gives for a request it took (0, its main path
        // main+0xc10f4; 2 and 3 are its refusals), so the asking node goes on as after its own request. A copy's own
        // start held (Twinrova hand-over) answers 3, the slot busy: its node asks again.
        x[0] = answer;
        return 1;
    }
    if (id == HOS_COOP_WRAP_TIME_SET && phase == 0) {
        // The game's own time change, with its exact time: the time sync's jump (coop_time_sync.h, GameSet).
        CoopTime::OnGameSet(static_cast<std::uint32_t>(x[1]), static_cast<std::uint32_t>(x[2]),
                            static_cast<std::int32_t>(x[3]));
        return 0;
    }
    if (id == HOS_COOP_WRAP_FLAG_APPLY && phase == 1) {
        // The game applied its queued flag writes (a save load's too): the pick held through a load is put back when
        // the game wrote another over it (coop_char_ages.h LoadHold; nothing when none is held).
        CoopHook::EmulatorMemory memory(g_system.ApplicationMemory(), CoopRuntime::MainBase());
        CoopCharAges::AtFlagsApplied(memory);
        return 0;
    }
    if (id == HOS_COOP_WRAP_FLAG_APPLY && phase == 0) {
        // The writes the game is about to apply, read from its queues (x0 = the manager): the flag watcher's events.
        CoopHook::EmulatorMemory memory(g_system.ApplicationMemory(), CoopRuntime::MainBase());
        CoopFlagNative::OnApply(memory, x[0]);
        // First proof: how often the game applies its queued flag writes (one line at the first, then every 10 s).
        static std::atomic<std::uint64_t> runs{0};
        static std::atomic<std::int64_t> said_ms{0};
        const std::uint64_t n = runs.fetch_add(1, std::memory_order_relaxed) + 1;
        const std::int64_t now = std::chrono::duration_cast<std::chrono::milliseconds>(
                                     std::chrono::steady_clock::now().time_since_epoch())
                                     .count();
        std::int64_t last = said_ms.load(std::memory_order_relaxed);
        if ((n == 1 || now - last >= 10'000) && said_ms.compare_exchange_strong(last, now)) {
            LOG_INFO(Core, "coop: world wraps: the game's flag applier ran {} times so far (x0 {:#x})", n, x[0]);
            std::string per;
            for (std::size_t i = 0; i < g_wrap_entry_calls.size(); ++i)
                if (const auto c = g_wrap_entry_calls[i].load()) per += fmt::format(" {}:{}", i, c);
            LOG_INFO(Core, "coop: world wraps: calls per wrap id (phase 0):{}", per);
        }
    }
    return 0;
}

// The AI hold (native-plan row 6): a held component's calc bits become
// (bits & and) | or, from the set the Objects step published in our own
// memory (CoopHold::TheHostTable; no guest table at main+0x3c46400).
std::uint32_t Hold(std::uint64_t component, std::uint32_t bits) {
    // fix-copy-lod-area-0144: a held copy's LOD judge answer keeps no area tier (CoopCopyAwake::kTierBits); nothing
    // held: one load, the bits as judged.
    bits = CoopCopyAwake::TheTable().Near(component, bits);
    if (!g_hold || component == 0) {
        return bits;
    }
    return CoopHold::TheHostTable().Apply(component, bits);
}

void Stop() {
    CoopPlaytest::Stop();   // (a held game let go first)
    CoopModsRuntime::Stop();
    HostMenu().Leave();  // our own server goes after our own client
    StopSteamWay();      // (a session that came with the start has no menu disconnect)
    CoopHold::TheHostTable().Clear();  // (no copy stays held once co-op is off)
    if (g_on) {
        g_on = false;
        CoopLook::StopModule();
        CoopHook::Shutdown();
        CoopRogueModule::StopStoryLooks();   // (the menu's look at the story folder: its worker joined)
    }
}

void NoGameLook() {
    g_look_state = kLookOff;
}

void NoteDrawn(const HosCoopDraw& d) {
    g_drawn_w = d.width;
    g_drawn_h = d.height;
}

void DrawWithLook(const HosCoopDraw& d) {
    NoteDrawn(d);
    if (g_look_state.load() == kLookNotYet) {
        if (d.font && d.use_font && d.image && d.draw_image) {
            LoadLook(d);
        } else {
            g_look_state = kLookOff;
        }
    }
    CoopDraw::Draw(d, DrawScene(), g_look_state.load() == kLookOn ? g_look : CoopDraw::Look{});
}

// design-enemy-health-display (coop_enemy_hp.h): our live Z-target (CoopFormAnchor::LiveLock: our Navi's LockingOn as
// ShareNavi last read it, in every game, AND her manager's target id; never the cursor link), its actor
// (CoopFairy::IdActor, the forms' LockPlace find) and its Life, read here on the game's thread. Only with Settings >
// Map > Enemy hearts on (EnemyHeartsOn; off: returns before any read; turned on again: starts from nothing); its hearts go to PartyStep's foe block (phase 2:
// life x the Life step's own percent, Kinds::PctFor; a boss copy's life its owner's, OwnerLives), its lines to the log (`coop: enemy-hp: ...`, at most
// CoopEnemyHp::kMaxLines a session; the reads go on after them). Solo too: no session read. Nothing written or sent.
void EnemyHpFrame() {
    if (!EnemyHeartsOn()) return;
    static CoopEnemyHp::Probe probe;
    static CoopEnemyHp::Guesses guesses;   // (phase 2: one guess line per enemy kind, coop_enemy_hp.h)
    static CoopFairy::IdActor find;
    static std::uint64_t frame = 0;
    static std::uint32_t turn = 0;
    if (const std::uint32_t t = g_enemy_hearts_turns.load(); t != turn) {   // (on again: no target kept from before)
        turn = t;
        probe = CoopEnemyHp::Probe{};
        find = CoopFairy::IdActor{};
    }
    const std::uint64_t base = CoopRuntime::MainBase();
    if (base == 0) return;
    ++frame;
    bool menu = false;
    {
        std::lock_guard lock(g_party.mutex);
        menu = g_party.game_menu_up;
    }
    bool no_part = false;
    {
        std::lock_guard lock(g_enemy_hearts.mutex);
        no_part = g_enemy_hearts.no_part;
    }
    BridgeGuest guest;
    const auto read = [](std::uint64_t a, void* out, std::size_t n) { return CoopRuntime::Read(a, out, n); };
    // (LockingOn first: no live lock without it, so idle frames skip the Navi manager read)
    const std::optional<std::int32_t> locking_on = CoopFairy::OwnLockingOn();
    // (phase 2: the live player bodies only while a lock is on, so NaviTarget names a player's body: hide player)
    const CoopNaviState::NaviLock navi = locking_on && *locking_on != 0
                                             ? CoopNaviState::NaviTarget(read, base, CoopFairy::PlayerBodies(guest))
                                             : CoopNaviState::NaviLock{};
    const std::optional<std::uint32_t> lock = CoopFormAnchor::LiveLock(locking_on, navi.navi_id);
    const std::uint64_t now_ms = SteadyMs();
    // Phase 2: a player's body (the lock names one), Foe copy, form or puppet -> hide player; a boss copy's life is its
    // owner's (CoopObjects::OwnerLives, published by the object walk; a copy that turns ours is not in it).
    CoopEnemyHp::LookHelp help;
    help.player = [&navi, &lock](std::uint64_t actor) {
        return (lock && navi.player != 0) || CoopFormCopiesGame::FoeCopyOf(actor).has_value();
    };
    help.owner_life = [now = CoopDifficulty::SteadyMs()](std::uint64_t component) {
        return CoopObjects::TheOwnerLives().Of(component, now);
    };
    auto lines = probe.Frame(now_ms, menu, lock, [&](std::uint32_t id) {
        return CoopEnemyHp::LookAt(guest, base, find, id, frame, help);
    });
    probe.NoPart(lines, no_part);
    std::optional<CoopPartyHud::Foe> foe;
    // (hide and seek: a disguise has no gauge, so for a Hero no enemy that could be one has a gauge either)
    if (const auto shown = probe.Shown(); shown && !CoopHvSideGame::GaugeHidden(shown->name)) {
        // Phase 2: the SAME percent the Life step takes this component's damage at (Kinds::PctFor: enemy, boss,
        // folded, rogue; 100 with no Kind, solo), so the hearts count real hits at this difficulty.
        const int pct = CoopDifficulty::TheKinds().PctFor(shown->life.component, CoopDifficulty::Now());
        if (const auto h = CoopEnemyHp::HeartsFor(CoopEnemyHp::Eff(shown->life.life, pct),
                                                  CoopEnemyHp::Eff(shown->life.max, pct))) {
            foe = CoopPartyHud::Foe{CoopEnemyHp::HeartQuarters(*h), h->per, shown->id, {}};
            const std::uint64_t actor =
                find.Find(guest, base, shown->id, frame, CoopEnemyHp::kFindEveryFrames).actor;
            if (const auto name = CoopStoryElite::TheBoard().NameOf(actor)) {
                foe->elite = CoopI18n::Tr("Elite") + " " + *name;
            }
        }
        if (auto g = guesses.Kind(shown->name, shown->life.max, pct)) lines.push_back(std::move(*g));
        if (shown->owner) {
            if (auto g = guesses.Owner(shown->name, shown->life.life)) lines.push_back(std::move(*g));
        }
    }
    {
        std::lock_guard lock(g_enemy_hearts.mutex);
        g_enemy_hearts.foe = std::move(foe);
    }
    for (const std::string& line : lines) LOG_INFO(Core, "coop: {}", line);
}

// Row 316, Navi's halo (coop_navi_glow.h): every frame, the Navi ELink users this game has with their player's glow
// colour, for patch 0054's wrap. Our own Npc_Navi (solo too: found again at most every 500 ms while she is not
// there) in Customize's glow; each live puppet fairy (CoopFairy::FairyActor) in the glow her player's look sent
// (part navi_glow). A glow left unset keeps the game's halo. LICHII_COOP_NAVI_GLOW=0 turns it off.
// Row 354: the halo loops from her actor's start, so the wrap's emit-time tint missed every halo already running (a
// glow chosen in the menu, a fairy spawned before the frame listed her): the frame pass (CoopNaviGlow::Live) writes
// the glow into those running halos as the game's own override does. Once a glow was seen, a Navi with none is listed
// as kNeutral, so a halo tinted before goes back to the game's colour.
void NaviGlowFrame() {
    static const bool off = Env("LICHII_COOP_NAVI_GLOW") == "0";
    static std::uint64_t own_navi = 0;
    static std::uint64_t search_ms = 0;
    static bool searched = false;
    static bool said = false;
    static bool said_live = false;
    static bool ever = false;  // a glow was seen (ours or another player's) this session
    static CoopNaviGlow::Live live;
    CoopNaviGlow::Table& table = CoopNaviGlow::TheTable();
    const std::uint64_t base = CoopRuntime::MainBase();
    if (off || base == 0 || !WrapIn(HOS_COOP_WRAP_NAVI_GLOW)) {
        table.Set({});
        return;
    }
    BridgeGuest guest;
    const auto read = [](std::uint64_t a, void* out, std::size_t n) { return CoopRuntime::Read(a, out, n); };
    const auto write = [](std::uint64_t a, const void* in, std::size_t n) { return CoopRuntime::Write(a, in, n); };
    std::array<CoopNaviGlow::Entry, CoopNaviGlow::kEntries> entries{};
    std::size_t count = 0;
    std::size_t glows = 0;
    std::uint32_t first = 0;  // the first glow listed (the log line)
    const std::optional<std::uint32_t> own_glow = CoopLook::Worn()[CoopLook::Part::navi_glow];
    const bool own_hidden = CoopHvSpiritGame::OurNaviHidden();  // (a spirit in the Fairy look: her halo black, so none)
    // (Heroes vs Villains: her halo is emitted once, at her start, so it is kept from then on for the spirit's black)
    ever = ever || own_glow.has_value() || CoopHvMode::InForce().on;
    if (ever) {
        const std::uint64_t now_ms = SteadyMs();
        if (own_navi != 0 && !CoopFairy::ActorNamed(guest, own_navi, "Npc_Navi")) {
            own_navi = 0;  // a load made a new one (or none)
        }
        if (own_navi == 0 && (!searched || now_ms - std::min(now_ms, search_ms) >= 500)) {
            searched = true;
            search_ms = now_ms;
            own_navi = CoopFairy::FindActor(guest, base, "Npc_Navi");
        }
        // design-navi-target phase 1 (OWNER 06:59, Q7): in a session, while our Navi is on a target, the game's
        // target colour shows untinted on her too (listed neutral); solo her Customize glow is kept as before.
        const std::optional<std::uint8_t> own_type = CoopFairy::OwnNaviAttention();
        const std::optional<std::uint32_t> own_shown =
            CoopNaviState::OwnGlow(own_glow, own_type.has_value(), own_type.value_or(0));
        const std::uint64_t user = CoopNaviGlow::UserOf(own_navi, read);
        if (user != 0) {
            entries[count++] = {user, own_hidden  ? 0u
                                      : own_shown ? (*own_shown & 0xFFFFFFu)
                                                  : CoopNaviGlow::kNeutral};
            glows += own_shown && !own_hidden ? 1 : 0;
            first = own_shown && !own_hidden ? (*own_shown & 0xFFFFFFu) : first;
        }
    }
    for (std::uint8_t number = 1; number <= coop::protocol::kMaxPlayers && count < entries.size(); ++number) {
        const std::uint64_t fairy = CoopFairy::FairyActor(number);
        if (fairy == 0) {
            continue;
        }
        std::optional<std::uint32_t> glow;
        if (const std::optional<CoopLookShare::Parts> parts = CoopLookShare::Of(number)) {
            for (const auto& p : *parts) {
                if (p.part == static_cast<std::uint8_t>(CoopLook::Part::navi_glow)) {
                    glow = p.colour & 0xFFFFFFu;
                    break;
                }
            }
        }
        ever = ever || glow.has_value();
        // design-navi-target phase 1: while her player's Navi is on a target, the game's target colour shows
        // untinted (her player's glow steps aside; listed as neutral, so a halo tinted before goes back).
        glow = CoopNaviState::FairyGlow(glow, CoopFairy::NaviAttention(number));
        if (!glow && !ever) {
            continue;
        }
        const std::uint64_t user = CoopNaviGlow::UserOf(fairy, read);
        if (user != 0) {
            entries[count++] = {user, glow ? *glow : CoopNaviGlow::kNeutral};
            first = (glow && glows == 0) ? *glow : first;
            glows += glow ? 1 : 0;
        }
    }
    const std::span<const CoopNaviGlow::Entry> listed(entries.data(), count);
    table.Set(listed);
    const CoopNaviGlow::Live::Counts c = live.Frame(listed, CoopNaviGlow::TheSeen(), read, write);
    if (glows != 0 && !said) {
        said = true;
        LOG_INFO(Core, "coop: navi glow: {} Navi halo(s) in their player's glow (patch 0054; first {:#08x})", glows,
                 first);
    }
    if (c.tinted != 0 && !said_live) {
        said_live = true;
        LOG_INFO(Core, "coop: navi glow: {} running halo effect(s) tinted in their player's glow ({} kept)", c.tinted,
                 c.kept);
    }
}

// Local co-op's research probe (coop_local_probe.h, LICHII_COOP_LOCAL_PROBE=1): the renderer's layers and the
// controller manager, logged every 10 s, five times. Reads only.
void LocalProbe() {
    static const bool wanted = [] {
        const char* v = std::getenv("LICHII_COOP_LOCAL_PROBE");
        return v != nullptr && *v != 0 && std::strcmp(v, "0") != 0;
    }();
    static int said = 0;
    static std::chrono::steady_clock::time_point next{};
    const auto now = std::chrono::steady_clock::now();
    if (!wanted || said >= 5 || now < next) return;
    next = now + std::chrono::seconds(10);
    said++;
    const CoopLocalProbe::ReadFn read = [](std::uint64_t a, void* out, std::size_t n) {
        return CoopRuntime::Read(a, out, n);
    };
    for (const auto lines : {&CoopLocalProbe::Layers, &CoopLocalProbe::Controllers})
        for (const std::string& line : (*lines)(read, CoopRuntime::MainBase()))
            LOG_INFO(Core, "coop: local probe {}: {}", said, line);
}

// Split screen's second world layer, research (coop_local_layer.h): LICHII_COOP_LOCAL_LAYER=1 only, with an exe whose
// call() and scratch() are there (patch 0004). The calc thread's every-frame site.
void LocalLayer(void* ctx) {
    static const bool wanted = [] {
        const char* v = std::getenv("LICHII_COOP_LOCAL_LAYER");
        return v != nullptr && std::string_view(v) == "1";
    }();
    if (!wanted || g_api == nullptr || g_api->size < offsetof(HosCoopApi, scratch) + sizeof(g_api->scratch) ||
        g_api->scratch == nullptr || g_api->call == nullptr)
        return;
    static CoopLocalLayer::Second second{[] {
        CoopLocalLayer::Game g;
        g.main_base = [] { return CoopRuntime::MainBase(); };
        g.read = [](std::uint64_t a, void* out, std::size_t n) { return CoopRuntime::Read(a, out, n); };
        g.write = [](std::uint64_t a, const void* in, std::size_t n) { return CoopRuntime::Write(a, in, n); };
        g.log = [](const std::string& line) { LOG_INFO(Core, "coop: {}", line); };
        return g;
    }()};
    static void* frame_ctx = nullptr;   // (this call's: scratch() and call() take it)
    frame_ctx = ctx;
    static const bool set = [] {
        second.Set([](const std::vector<std::uint8_t>& b) { return g_api->scratch(frame_ctx, b.data(), b.size()); },
                   [](std::uint64_t f, const std::array<std::uint64_t, 8>& x) -> std::optional<std::uint64_t> {
                       HosCoopCall k{};
                       k.function = f;
                       for (std::size_t i = 0; i < 8; i++) k.x[i] = x[i];
                       std::uint64_t x0 = 0;
                       if (!g_api->call(frame_ctx, &k, &x0)) return std::nullopt;
                       return x0;
                   });
        return true;
    }();
    (void)set;
    std::optional<std::array<float, 3>> first;
    if (const auto p = CoopLocalGame::FirstLink()) first = std::array<float, 3>{(*p)[0], (*p)[1], (*p)[2]};
    second.Step(first);
}

// Split screen's views at the game's scene set-up (patch 0052's wrap 34, coop_local_layer.h SetUp): with
// LICHII_COOP_LOCAL_SPLIT=2..4 (the kit's split-screen start) the other players' world layers go into Main's list, so
// the game makes one view per player. Its answer goes to the log and to coop-local-split.txt beside the game (the
// kit's launcher falls back to one window per player on "failed" or no answer). Unset: nothing at all.
void LocalSetUp(std::uint64_t desc, void* ctx) {
    static const std::uint32_t players = [] {
        const char* v = std::getenv("LICHII_COOP_LOCAL_SPLIT");
        return (v != nullptr && v[0] >= '2' && v[0] <= '4' && v[1] == 0) ? static_cast<std::uint32_t>(v[0] - '0') : 0u;
    }();
    if (players == 0 || g_api == nullptr || g_api->call == nullptr) return;
    // design-thread-audit U1 (row 462b's pattern): the ctx is this thread's (the lambda below reads it on the thread
    // that set it), and one set-up at a time: a nested one (from our own game call below) or one on another thread at
    // the same moment is skipped, never waited for (AtSetUp makes game calls: no waiting lock around them).
    thread_local void* call_ctx = nullptr;
    thread_local bool t_in = false;
    if (t_in) return;
    static std::mutex turn_mutex;
    std::unique_lock<std::mutex> turn(turn_mutex, std::try_to_lock);
    if (!turn.owns_lock()) {
        static std::atomic<bool> said{false};
        if (!said.exchange(true)) {
            LOG_INFO(Core, "coop: local: a scene set-up came on another thread at the same time: skipped");
        }
        return;
    }
    struct InTurn {
        InTurn() { t_in = true; }
        ~InTurn() {
            t_in = false;
            call_ctx = nullptr;
        }
    } in_turn;
    call_ctx = ctx;
    static CoopLocalLayer::SetUp setup{[] {
        CoopLocalLayer::Game g;
        g.main_base = [] { return CoopRuntime::MainBase(); };
        g.read = [](std::uint64_t a, void* out, std::size_t n) { return CoopRuntime::Read(a, out, n); };
        g.write = [](std::uint64_t a, const void* in, std::size_t n) { return CoopRuntime::Write(a, in, n); };
        g.call = [](std::uint64_t f, const std::array<std::uint64_t, 8>& x) -> std::optional<std::uint64_t> {
            HosCoopCall k{};
            k.function = f;
            for (std::size_t i = 0; i < 8; i++) k.x[i] = x[i];
            std::uint64_t x0 = 0;
            if (!g_api->call(call_ctx, &k, &x0)) return std::nullopt;
            return x0;
        };
        g.log = [](const std::string& line) { LOG_INFO(Core, "coop: {}", line); };
        return g;
    }(), players};
    const bool before = setup.Result().state != CoopLocalLayer::SetUpResult::State::Off;
    setup.AtSetUp(desc);
    const std::string line = CoopLocalLayer::ResultLine(setup.Result());
    if (before || line.empty()) return;   // (once: the answer of the one set-up that was Main's)
    const CoopLocalLayer::SetUpResult& r = setup.Result();
    if (r.state == CoopLocalLayer::SetUpResult::State::On)
        CoopLocalGame::UseSplit(static_cast<int>(r.views), r.layers);   // (the views and seats from the next frame)
    const std::filesystem::path p = CoopRuntime::GameDir() / CoopLocalLayer::kResultFile;
    if (FILE* f = std::fopen(p.string().c_str(), "wb")) {
        std::fwrite(line.data(), 1, line.size(), f);
        std::fclose(f);
    }
}

// Row 277: the gear parts that are a material's parameter (coop_gear_params.h: the Master Sword's hilt), on your Link's
// equipped pieces (the look shown: Customize's choice at once) and each live puppet's (its player's look). Solo too:
// your Link alone. A cell of guest memory only once a colour was ever chosen (`cell` makes it).
void DressGearParams(const CoopCharColours::Game& g, const std::vector<CoopPuppet::Director::DressView>& views,
                     const CoopLook::Look& shown, const std::function<std::uint64_t()>& cell) {
    static CoopGearParams::Dresser dresser;
    static bool ever = false;   // a part's colour was chosen or received: from then on the dresser runs (puts back)
    std::vector<CoopGearParams::Target> targets;
    CoopGearParams::Target own;
    bool any = false;
    for (std::size_t i = 0; i < CoopGearParams::kPartCount; i++) {
        if (const auto part = CoopLook::PartOf(CoopGearParams::kParts[i].part)) own.colours[i] = shown[*part];
        any = any || own.colours[i].has_value();
    }
    for (const auto& v : views) {
        CoopGearParams::Target t;
        t.actor = v.actor;
        if (const auto parts = CoopLookShare::Of(v.player)) {   // (a donor: its player's look)
            for (const auto& p : *parts) {
                for (std::size_t i = 0; i < CoopGearParams::kPartCount; i++) {
                    if (p.part == CoopGearParams::kParts[i].part) t.colours[i] = p.colour;
                }
            }
        }
        for (const auto& c : t.colours) any = any || c.has_value();
        targets.push_back(t);
    }
    ever = ever || any;
    if (!ever) return;   // (nothing ever chosen: no reads, no calls)
    BridgeGuest guest;
    own.actor = CoopPose::FindPlayer(guest, CoopRuntime::MainBase());
    if (own.actor != 0) targets.push_back(own);
    if (targets.empty()) return;
    const std::uint64_t at = cell();
    if (at == 0) return;
    dresser.Frame(g, at, targets, SteadyMs(), [](const std::string& line) { LOG_INFO(Core, "coop: {}", line); });
}

// Row 11 looks (coop_native_look.h): each remote player's real Player wears its parked donor's textures; a look it
// cannot wear makes only that player the plain copy (CoopPuppet::NativeLookFailed). No real Player: nothing done.
void CopyNativeLooks(const CoopCharColours::Game& g) {
    const auto looks = CoopPuppet::NativeLooks();
    static CoopNativeLook::Dresser dresser;
    // (no wearer: still a Frame, which drops what it kept, a refused real Player's too; no game calls)
    std::vector<CoopNativeLook::Wearer> wearers;
    wearers.reserve(looks.size());
    for (const auto& v : looks) {
        wearers.push_back({.number = v.number, .actor = v.actor, .donor = v.donor, .cell = v.cell,
                           .donor_name = v.donor_name, .look_key = v.look_key,
                           .idle_handles = v.idle_handles, .room_wait = v.room_wait});
    }
    dresser.Frame(
        g, wearers, SteadyMs(),
        [](std::uint8_t number, std::uint64_t key, const std::string&, bool transient) {
            CoopPuppet::NativeLookFailed(number, key, transient);
        },
        [](const std::string& line) { LOG_INFO(Core, "coop: {}", line); });
    // Row 11 animations: a real Player is shown only once it wears its player's look (their puppet stands in).
    // design-look-mismatch: a gear piece that differs never drops the real Player; the Director wears it again.
    for (const auto& v : looks) {
        CoopPuppet::NativeDressed(v.number, dresser.Dressed(v.number));
        CoopPuppet::NativeUndressed(v.number, dresser.Undressed(v.number));
    }
}

// Character Select's Customize options on the puppets, co-op's own (coop_char_colours.h): each frame, the game's own
// model calls for each live puppet that is due. Solo nothing is live, so nothing is done.
void DressCharacters(void* ctx) {
    if (g_api == nullptr || g_api->call == nullptr) return;
    const auto views = CoopPuppet::DressTargets();
    static void* frame_ctx = nullptr;
    frame_ctx = ctx;
    static const CoopCharColours::Game game = [] {
        CoopCharColours::Game g;
        g.read = [](std::uint64_t a, void* out, std::size_t n) { return CoopRuntime::Read(a, out, n); };
        g.write = [](std::uint64_t a, const void* in, std::size_t n) { return CoopRuntime::Write(a, in, n); };
        g.call = [](std::uint64_t f, const std::array<std::uint64_t, 8>& x) -> std::optional<std::uint64_t> {
            HosCoopCall k{};
            k.function = f;
            for (std::size_t i = 0; i < 8; i++) k.x[i] = x[i];
            std::uint64_t x0 = 0;
            if (!g_api->call(frame_ctx, &k, &x0)) return std::nullopt;
            return x0;
        };
        return g;
    }();
    CoopCharColours::Game g = game;
    g.main_base = CoopRuntime::MainBase();
    CopyNativeLooks(g);
    std::vector<CoopCharColours::Target> targets;
    targets.reserve(views.size() + 1);
    for (const auto& v : views) {
        // (a puppet is made again as another actor on its player's age or character switch: CoopPuppet_Adult_C007)
        targets.push_back(CoopCharColours::PuppetTarget(v.actor, v.cell, v.mods_routine, v.actor_name,
                                                        {v.custom, v.eyes, v.hair}));
    }
    // (0.11.9: your own Link's eye colour, the look shown: the one chosen in Customize at once, a preview, else worn;
    // its cell of guest memory made once with the game's malloc, as a puppet's block)
    // (and, while the menu is up, the pause menu's model actor that is your Link: Character Select's Customize picture
    // is a model of the menu's own, so the eyes chosen showed on your Link in the field but not in the picture,
    // lane-0119 13:03. Your Link there: an actor of the field player's own actor name, while you are Link; never the
    // picker's other characters (review). Each its own cell: 0 your Link's, 1..4 the menu's slots)
    static std::array<std::uint64_t, 8> cells{};   // (5: the gear parameters' dresser, 6: our Navi's body, 7: our Epona)
    static std::array<bool, 8> cells_asked{};
    const auto cell = [&](std::size_t i) {
        if (cells[i] == 0 && !cells_asked[i]) {
            cells_asked[i] = true;
            HosCoopCall k{};
            k.function = CoopRuntime::MainBase() + CoopPuppet::addr::kMalloc;
            k.x[0] = CoopCharColours::kCellBytes;
            std::uint64_t x0 = 0;
            if (g_api->call(ctx, &k, &x0) && x0 != 0) {
                const std::array<std::uint8_t, CoopCharColours::kCellBytes> zero{};
                CoopRuntime::Write(x0, zero.data(), zero.size());
                cells[i] = x0;
            }
        }
        return cells[i];
    };
    const CoopLook::Look shown = CoopLook::Shown();
    // (npc-customize: Link's eyes and hair on your Link, the character parts on a character: CoopCharColours::ForModel.
    // A character is always a target, so its model is looked up for its Customize page's rows and its equipment kept
    // hidden; Link only with a colour to put on, as before.)
    const std::uint16_t character = CoopCharColours::ShownCharacter();
    const auto own = CoopCharColours::ForModel(character == 0, [&shown](std::uint8_t number) {
        const auto part = CoopLook::PartOf(number);
        return part ? shown[*part] : std::nullopt;
    });
    // (and Link once he has worn a colour: back to none, the wardrobe puts the game's own back. Without him as a
    // target it never saw the change, and Game's own colour left the last colour on him)
    static bool own_worn = false;
    // (look-link-cs: and his equipment Hidden, ForModel's custom on Link)
    own_worn = own_worn || own.eyes || own.hair || own.custom != 0;
    // design-no-pack-visible-players-0143 N3 probe (reads only): the menu's model actors for the stand-in meter's
    // 'in menu list' (CoopPuppet::NoteMenuActors).
    // (only while the probe's test switch is on: with it off nothing is read, as before)
    static const bool standin_probe = CoopStandIn::SwitchFromEnv() == CoopStandIn::Switch::on;
    if (standin_probe && CoopPauseTab::GameMenuUp()) {
        const auto menu = CoopPauseTab::MenuActors();
        CoopPuppet::NoteMenuActors({menu[0].actor, menu[1].actor, menu[2].actor, menu[3].actor});
    }
    if (own_worn || character != 0) {
        // (the model key: the actor name and the character shown, ModelKey, so another pick or age is looked up anew;
        // `picture`: dressed only on the Customize screen, its rows are the page's)
        const auto dress = [&](std::uint64_t actor, std::size_t i, std::uint64_t model) {
            if (actor == 0 || cell(i) == 0) return;
            targets.push_back(CoopCharColours::OwnTarget(actor, cells[i], model, own, character, i == 0,
                                                         i != 0 && character != 0));
        };
        const auto name_of = [](std::uint64_t actor) {
            std::uint64_t at = 0;
            char text[64] = {};
            if (actor == 0 || !CoopRuntime::Read(actor + 0x260, &at, sizeof at) || at == 0) return std::string();
            if (!CoopRuntime::Read(at, text, sizeof text - 1)) return std::string();
            return std::string(text);
        };
        BridgeGuest guest;
        const std::uint64_t player = CoopPose::FindPlayer(guest, CoopRuntime::MainBase());
        const std::string link = player != 0 ? name_of(player) : std::string();
        dress(player, 0, CoopCharColours::ModelKey(link, character));
        if (CoopPauseTab::GameMenuUp() && player != 0) {
            static std::string said;
            std::string seen;
            const auto menu = CoopPauseTab::MenuActors();
            for (std::size_t s = 0; s < menu.size(); ++s) {
                if (menu[s].actor == 0) continue;
                const std::string name = name_of(menu[s].actor);
                seen += fmt::format("{}{}: {}", seen.empty() ? "" : ", ", s, name.empty() ? "?" : name);
                // (a character's picture only on Character Select's Customize screen, where the model shown is your
                // pick: the picker's own may show another character under the same name)
                if (CoopCharColours::MenuModelOfPlayer(name, link) &&
                    (character == 0 || CoopPauseTab::CharacterCustomizeOpen()))
                    dress(menu[s].actor, 1 + s, CoopCharColours::ModelKey(name, character) ^ menu[s].id);
            }
            if (seen != said) {   // (what the menu holds, once a change: which of them is your Link)
                said = seen;
                LOG_INFO(Core, "coop: look: the menu's models ({}); your Link's actor {}", seen.empty() ? "none" : seen, link);
            }
        }
    }
    DressGearParams(g, views, shown, [&] { return cell(5); });
    // Row 358: our own Navi's body colour on her body materials (CoopCharColours::NaviBody; Default: nothing done).
    // Her actor found again at most every 500 ms while it is not there (a load makes a new one), as NaviGlowFrame.
    {
        const std::optional<std::uint32_t> body = shown[CoopLook::Part::navi_body];
        CoopCharColours::NaviBody& navi_body = CoopCharColours::TheNaviBody();
        if (body || navi_body.Active()) {
            static std::uint64_t navi = 0, navi_search_ms = 0;
            static bool navi_searched = false;
            BridgeGuest guest;
            if (navi != 0 && !CoopFairy::ActorNamed(guest, navi, "Npc_Navi")) navi = 0;
            const std::uint64_t now_ms = SteadyMs();
            if (navi == 0 && (!navi_searched || now_ms - std::min(now_ms, navi_search_ms) >= 500)) {
                navi_searched = true;
                navi_search_ms = now_ms;
                navi = CoopFairy::FindActor(guest, g.main_base, "Npc_Navi");
            }
            if (navi != 0) navi_body.Frame(g, navi, cell(6), body ? std::optional<std::uint32_t>(*body & 0xFFFFFFu) : std::nullopt);
        }
    }
    // Row 358 (rc17o): each other player's fairy (CoopFairy::FairyActor, Dm_Npc_Navi or her copy) in her player's body
    // colour the same way, on her own body materials (kFairyBodyMaterials), so she reads as on her own game and not in
    // the file's cream (WHITE up close). One NaviBody and one guest cell per player number; no fairy (solo): nothing.
    {
        constexpr std::size_t kFairies = coop::protocol::kMaxPlayers;
        static std::array<CoopCharColours::NaviBody, kFairies> fairies = [] {
            std::array<CoopCharColours::NaviBody, kFairies> a;
            for (auto& n : a) n = CoopCharColours::NaviBody(CoopCharColours::kFairyBodyMaterials);
            return a;
        }();
        static std::array<std::uint64_t, kFairies> fairy_cells{};
        static std::array<bool, kFairies> fairy_cells_asked{};
        for (std::size_t i = 0; i < kFairies; i++) {
            const std::uint64_t fairy = CoopFairy::FairyActor(static_cast<std::uint8_t>(i + 1));
            if (fairy == 0) continue;
            std::optional<std::uint32_t> body;
            if (const std::optional<CoopLookShare::Parts> parts = CoopLookShare::Of(static_cast<std::uint8_t>(i + 1))) {
                for (const auto& p : *parts) {
                    if (p.part == static_cast<std::uint8_t>(CoopLook::Part::navi_body)) {
                        body = p.colour & 0xFFFFFFu;
                        break;
                    }
                }
            }
            if (!body && !fairies[i].Active()) continue;
            if (fairy_cells[i] == 0 && !fairy_cells_asked[i]) {   // (as cell() above: once, the game's malloc)
                fairy_cells_asked[i] = true;
                HosCoopCall k{};
                k.function = CoopRuntime::MainBase() + CoopPuppet::addr::kMalloc;
                k.x[0] = CoopCharColours::kCellBytes;
                std::uint64_t x0 = 0;
                if (g_api->call(ctx, &k, &x0) && x0 != 0) {
                    const std::array<std::uint8_t, CoopCharColours::kCellBytes> zero{};
                    CoopRuntime::Write(x0, zero.data(), zero.size());
                    fairy_cells[i] = x0;
                }
            }
            if (fairy_cells[i] != 0) fairies[i].Frame(g, fairy, fairy_cells[i], body);
        }
    }
    // Each player's Epona in their colours (CoopCharColours::HorseLook, look parts 33 to 36): our own (found by name,
    // as our Navi: solo too) and each other player's copy of theirs (coop_ride.h's CoopRide_Epona, ridden or free).
    // No colour chosen: nothing is searched or written.
    {
        const auto part = [](const auto& look, CoopLook::Part p) -> std::optional<std::uint32_t> {
            const std::optional<std::uint32_t> c = look[p];
            return c ? std::optional<std::uint32_t>(*c & 0xFFFFFFu) : std::nullopt;
        };
        const auto colours_of = [&part](const CoopLook::Look& look) {
            return CoopCharColours::HorseColours{part(look, CoopLook::Part::horse_coat),
                                                 part(look, CoopLook::Part::horse_mane),
                                                 part(look, CoopLook::Part::horse_saddle),
                                                 part(look, CoopLook::Part::horse_eyes)};
        };
        static CoopCharColours::HorseLook own;
        const CoopCharColours::HorseColours mine = colours_of(shown);
        if (mine.Any() || own.Active()) {
            static std::uint64_t horse = 0, search_ms = 0;
            static bool searched = false;
            BridgeGuest guest;
            // (design-epona-native-seat-0144: another player's horse copy is the game's own Epona too; never ours)
            if (horse != 0 && (!CoopFairy::ActorNamed(guest, horse, "Animal_Epona_Adult") || CoopRide::IsCopyHorse(horse))) {
                horse = 0;
            }
            const std::uint64_t now_ms = SteadyMs();
            if (horse == 0 && (!searched || now_ms - std::min(now_ms, search_ms) >= 500)) {
                searched = true;
                search_ms = now_ms;
                horse = CoopFairy::WalkActors(guest, g.main_base, [&guest](std::uint64_t a) {
                    return CoopFairy::ActorPresent(guest, a) && CoopFairy::ActorNamed(guest, a, "Animal_Epona_Adult") &&
                           !CoopRide::IsCopyHorse(a);
                });
            }
            if (horse != 0) own.Frame(g, horse, cell(7), mine);
        }
        static std::array<CoopCharColours::HorseLook, coop::protocol::kMaxPlayers> others;
        static std::array<std::uint64_t, coop::protocol::kMaxPlayers> other_cells{};
        static std::array<bool, coop::protocol::kMaxPlayers> other_cells_asked{};
        for (const CoopPose::CopyTarget& t : CoopRide::PoseTargets(CoopSpawn::TheDirector().Live())) {
            const std::size_t i = static_cast<std::size_t>(t.number - 1);   // (1..kMaxPlayers: PoseTargets)
            CoopCharColours::HorseColours theirs;
            if (const std::optional<CoopLookShare::Parts> parts = CoopLookShare::Of(t.number)) {
                std::vector<std::pair<std::uint8_t, std::uint32_t>> wire;
                for (const auto& p : *parts) wire.emplace_back(p.part, p.colour);
                theirs = colours_of(CoopLook::FromWire(wire));
            }
            if (!theirs.Any() && !others[i].Active()) continue;
            if (other_cells[i] == 0 && !other_cells_asked[i]) {   // (as cell() above: once, the game's malloc)
                other_cells_asked[i] = true;
                HosCoopCall k{};
                k.function = CoopRuntime::MainBase() + CoopPuppet::addr::kMalloc;
                k.x[0] = CoopCharColours::kCellBytes;
                std::uint64_t x0 = 0;
                if (g_api->call(ctx, &k, &x0) && x0 != 0) {
                    const std::array<std::uint8_t, CoopCharColours::kCellBytes> zero{};
                    CoopRuntime::Write(x0, zero.data(), zero.size());
                    other_cells[i] = x0;
                }
            }
            if (other_cells[i] != 0) others[i].Frame(g, t.actor, other_cells[i], theirs);
        }
    }
    if (targets.empty()) return;
    CoopCharColours::TheWardrobe().Frame(g, targets, SteadyMs(),
                                         [](const std::string& line) { LOG_INFO(Core, "coop: {}", line); });
}

// Local co-op (coop_local_game.h): the exe's pads (patch 0016, hos_coop_pads.h) and the Player's wraps 16, 17 and 19.
// An exe without them: CoopLocal says NotSupported. LICHII_COOP_LOCAL=<pad slot> starts a second player on that pad
// at the first frame in play, without the menu (tests).
void UseLocalPads() {
    const auto find = [](const char* name) { return CoopHostSym::Find(name); };   // (host_sym, then the exe)
    const auto info = reinterpret_cast<hos_coop_pad_info_fn>(find(HOS_COOP_PAD_INFO));
    const auto take = reinterpret_cast<hos_coop_pad_take_fn>(find(HOS_COOP_PAD_TAKE));
    CoopLocalGame::Deps deps;
    if (info && take) {
        deps.pads = [info] {
            std::vector<CoopLocalGame::Pad> pads;
            for (int slot = 1; slot <= 64; slot++) {   // (by place in SDL's list, from 1: patch 0016)
                char name[64] = {};
                std::uint32_t serial = 0;
                int npad = 0;
                const int there = info(slot, &serial, name, sizeof name, &npad);
                if (there < 0) break;
                if (there > 0) pads.push_back({slot, serial, name, npad});
            }
            return pads;
        };
        deps.take = [take](int slot, std::uint32_t serial, int npad) { return take(slot, serial, npad) != 0; };
    }
    deps.wraps = [] {
        return HasWrap(CoopPlayerInput::kWrapButtons) && HasWrap(CoopPlayerInput::kWrapSticks) &&
               HasWrap(CoopPlayerInput::kWrapInputOff) && HasWrap(CoopPlayerInput::kWrapControllerGet);
    };
    deps.main_base = [] { return CoopRuntime::MainBase(); };
    deps.slots = [] { return CoopPuppet::TheDirector().SlotsSeen(); };
    deps.read = [](std::uint64_t address, void* out, std::size_t size) { return CoopRuntime::Read(address, out, size); };
    deps.write = [](std::uint64_t address, const void* in, std::size_t size) {
        return CoopRuntime::Write(address, in, size);
    };
    deps.log = [](const std::string& line) { LOG_INFO(Core, "coop: {}", line); };
    LOG_INFO(Core, "coop: local co-op: {}", info && take ? "this Hookshot gives the module its pads (patch 0016)"
                                                          : "this Hookshot has no pads for local co-op (patch 0016)");
    CoopLocalGame::Install(std::move(deps));
    // (design-local-coop-music-0144: the kit starts games 2..N of a local session with LICHII_COOP_MUSIC=off unless
    // coop-options.ini says local_music = all; patch-v4 0064 then plays the game's music groups at volume 0 here)
    if (const char* music = std::getenv("LICHII_COOP_MUSIC"); music && *music) {
        LOG_INFO(Core, "coop: local co-op: LICHII_COOP_MUSIC={}: {}", music,
                 std::string_view(music) == "off" ? "music off in this game (game 1 plays it; sound effects on)"
                                                  : "music as the game plays it");
    }
    CoopNativePlayerGame::SetLocalPads(&CoopLocalGame::PadOf);   // (rows 368/369: the pad sites give player k controller k)
    if (const char* slot = std::getenv("LICHII_COOP_LOCAL"); slot && *slot) {
        CoopLocalGame::AutoStart(std::atoi(slot));
    }
    if (const char* split = std::getenv("LICHII_COOP_LOCAL_SPLIT"); split && *split) {   // (the kit's split screen)
        CoopLocalGame::SplitStart(std::atoi(split));
    }
    if (const char* views = std::getenv("LICHII_COOP_LOCAL_VIEWS"); views && *views) {   // (tests: the split alone)
        CoopLocalGame::ForceViews(std::atoi(views));
        LOG_INFO(Core, "coop: local co-op: LICHII_COOP_LOCAL_VIEWS={}: the views split with no second player", views);
    }
}

}  // namespace CoopHookshot

extern "C" {
// The host's save for a guest (issue 167): longshot.exe's patch 0008 exports the account save's folder and a
// re-mount of it; with them a guest switches to the co-op folder when it joins (CoopSave, save::folder_choice).
// An exe without patch 0008: CoopSave as on a fixed folder (LICHII_COOP_HOST_SAVE, else the player's own).
void UseSaveSwitch() {
    // (v4: patch-v4 0022's host_sym rows; v3: the exe's exports. coop_host_sym.h)
    using RootFn = int (*)(char*, size_t);
    using RemountFn = int (*)(const char*);
    const auto root = reinterpret_cast<RootFn>(CoopHostSym::Find("hos_coop_fs_save_root"));
    const auto remount = reinterpret_cast<RemountFn>(CoopHostSym::Find("hos_coop_fs_save_remount"));
    if (!root || !remount) {
        LOG_INFO(Core, "coop: save: this Hookshot has no save-folder switch (patch 0008): the host's save goes only to "
                       "a game started with LICHII_COOP_HOST_SAVE=1");
        return;
    }
    CoopSave::SetSwitch(
        [root] {
            char buf[1024] = {};   // (save-crash-0118: read up to its end inside the buffer, never past it)
            // (row 433: Longshot's backslashes as this system's separators; on Linux they were part of the name)
            return root(buf, sizeof buf)
                       ? coop::host::save::longshot_path(CoopBoundary::EndedText(buf, sizeof buf)).string()
                       : std::string();
        },
        [remount](const std::string& dir) { return remount(dir.c_str()) != 0; });
}

namespace {
using SlotOpenedRaw = unsigned (*)(char*, size_t, int*);
std::atomic<SlotOpenedRaw> g_ls_slot_opened{nullptr};
// Patch 0025's slot folder with Longshot's backslashes as this system's separators (row 433, as the save root above:
// CoopSave compares it with that root). The text stays in `out` (a slash for a backslash: the same length).
unsigned SlotOpenedNative(char* out, size_t cap, int* write) {
    const auto opened = g_ls_slot_opened.load(std::memory_order_acquire);
    if (opened == nullptr) return 0;
    const unsigned n = opened(out, cap, write);
#ifndef _WIN32
    if (out != nullptr) {
        for (size_t i = 0; i < cap && out[i] != 0; ++i) {
            if (out[i] == '\\') out[i] = '/';
        }
    }
#endif
    return n;
}
}  // namespace

// Player report 120: patch 0025's opens of a slot's progress.sav, so the host sends the slot its game plays (not the
// newest file on disk). An exe without it: the newest slot, as before.
void UseSlotOpens() {
    using OpenedFn = unsigned (*)(char*, size_t, int*);
    const auto opened = reinterpret_cast<OpenedFn>(CoopHostSym::Find("hos_coop_fs_save_slot_opened"));   // (host_sym, then the exe)
    if (!opened) {
        LOG_INFO(Core, "coop: save: this Hookshot does not say which save slot the game opens (patch 0025): the host "
                       "sends its newest slot");
        return;
    }
    g_ls_slot_opened.store(opened, std::memory_order_release);
    CoopSave::SetSlotOpens(&SlotOpenedNative);   // (also read at each load-window mark, on the game's thread)
}

static void StartUiWindow();   // (below the menu exports it serves)
// The Discord status's second line for the module's own sender (coop_discord_rpc.h, Longshot 4), on its thread:
// "Co-op: N players" in a session, "Solo" with co-op idle (the same line v3's host asks hos_coop_discord_state for).
static std::string DiscordLine() {
    const CoopLobby::Seen seen = CoopLobby::Now();
    return CoopLobbyTab::DiscordState(seen.connected, seen.players.size());
}
namespace {
// The module's typed commands (CoopHook::SetLocalCommands: SendTypedChat tries them first, for the chat box and the test
// act 'chat' alike): /trial (LICHII_COOP_TRIAL_DEV=1), /rogue pick and /rogue offer (LICHII_COOP_ROGUE_DEV=1). Both
// say false without their switch: a player's line goes on as before. The pick's lines are said at once (its Step drains
// them only while no run is on).
// /trial props (either switch): the one hand test of a run's torches, chests and pots (coop_rogue_prop_game.h). Before
// the module's /trial, which refuses every other line while a run is on.
bool LocalCommands(const std::string& text) {
    if (CoopRogueModule::DevOn() || CoopRogueEffectsGame::DevOn()) {
        if (auto answer = CoopRoguePropGame::TheProps().OnChat(text)) {
            CoopHook::LocalNotice(std::move(*answer));
            return true;
        }
    }
    if (CoopRogueModule::OnChat(text)) return true;
    if (!CoopRoguePickUi::OnChat(text)) return false;
    for (const auto& l : CoopRoguePickUi::TheDev().TakeLines()) LOG_INFO(Core, "coop: {}", l);
    for (auto& n : CoopRoguePickUi::TheDev().TakeNotices()) CoopHook::LocalNotice(std::move(n));
    return true;
}
} // namespace

COOP_HOOKSHOT_EXPORT int hos_coop_start(const HosCoopApi* api) {
    static CoopBoundary::Site site{"hos_coop_start"};
    return CoopExportGuard::Guard(site, static_cast<int>(0), [&]() -> int {
        if (!CoopHookshot::Start(api)) return 0;
        CoopHook::SetLocalCommands(&LocalCommands);
        UseSaveSwitch();
        UseSlotOpens();
        CoopSave::SetSaveRequests(true);   // (RequestHostAutoSave, on the calc thread's call site)
        CoopHookshot::UseLocalPads();
        StartUiWindow();
        CoopDiscordRpc::Start(&DiscordLine);   // (Longshot 4: Squadala!'s Discord status, design-longshot4-install I5)
        return 1;
    });
}
COOP_HOOKSHOT_EXPORT void hos_coop_frame(void* ctx, int site) {
    static CoopBoundary::Site guard_site{"hos_coop_frame"};
    // Row 283: co-op's own share of a slow frame, said at most once in 5 s (coop_frame_cost.h). Per thread: the sites
    // may come from more than one of the game's threads.
    thread_local CoopFrameCost::Tally cost;
    // fix-283-final-blow-frames: which part (CoopFrameTop marks in the frame work), said for each slow present in the
    // 10 s after a boss kill or our Link's event start (coop_frame_top.h).
    thread_local std::uint64_t last_present_us = 0;
    // fix-event-start-stutter-283-0141: the every-frame / rare sites run on the game's calc thread inside the present's
    // interval: part of ours= (coop_frame_top.h Outside), timed only while a window is open; the present call is
    // timed below (it only nests what it calls).
    CoopFrameTop::Timed timed(site == HOS_COOP_SITE_PRESENT ? nullptr : "frame-site", site);
    const auto began = std::chrono::steady_clock::now();
    const auto us = [](std::chrono::steady_clock::time_point t) {
        return static_cast<std::uint64_t>(
            std::chrono::duration_cast<std::chrono::microseconds>(t.time_since_epoch()).count());
    };
    CoopFrameTop::ThreadMarks().Begin(us(began));
    CoopExportGuard::Guard(guard_site, [&] {
        CoopHookshot::Frame(ctx, site);
    });
    const auto ended = std::chrono::steady_clock::now();
    const CoopFrameTop::Top top = CoopFrameTop::ThreadMarks().End(us(ended));
    if (auto line = cost.Note(site, us(ended) - us(began), us(ended), top.name, top.us)) {
        LOG_INFO(Core, "{}", *line);
    }
    if (site == HOS_COOP_SITE_PRESENT) {
        // The present's interval: from the last present call's start to this one's (one call a present).
        const std::uint64_t frame_us = last_present_us != 0 ? us(began) - last_present_us : 0;
        last_present_us = us(began);
        if (auto line = CoopFrameTop::TheWindow().Note(frame_us, us(ended) - us(began), top, us(ended),
                                                       CoopFrameTop::TheOutside().Take())) {
            LOG_INFO(Core, "coop: {}", *line);
        }
    }
}
COOP_HOOKSHOT_EXPORT uint32_t hos_coop_hold(uint64_t component, uint32_t bits) {
    static CoopBoundary::Site site{"hos_coop_hold"};
    CoopFrameTop::Timed timed("hold", -1);  // fix-event-start-stutter-283-0141
    return CoopExportGuard::Guard(site, static_cast<uint32_t>(bits), [&]() -> uint32_t {
        return CoopHookshot::Hold(component, bits);
    });
}
// The world hooks (hos_coop_world.h): Hookshot's host/coop_world.c, on the game's threads.
COOP_HOOKSHOT_EXPORT int hos_coop_world(uint32_t event, uint64_t a, uint64_t b) {
    static CoopBoundary::Site site{"hos_coop_world"};
    CoopFrameTop::Timed timed("world", static_cast<int>(event));  // fix-event-start-stutter-283-0141
    return CoopExportGuard::Guard(site, static_cast<int>(0), [&]() -> int {
        return CoopHookshot::World(event, a, b);
    });
}
COOP_HOOKSHOT_EXPORT int hos_coop_wrap(uint32_t id, int phase, uint64_t* x, void* ctx) {
    CoopFrameTop::Timed timed("wrap", static_cast<int>(id));  // fix-event-start-stutter-283-0141
    if (id < g_wrap_entry_calls.size() && phase == 0)
        g_wrap_entry_calls[id].fetch_add(1, std::memory_order_relaxed);
    static CoopBoundary::Site site{"hos_coop_wrap"};
    return CoopExportGuard::Guard(site, static_cast<int>(0), [&]() -> int {
        return CoopHookshot::Wrap(id, phase, x, ctx);
    });
}
// Row 11 G1 (patch 0053, hos_coop_native_guard.h): the remote native copies' component tables, one word per player,
// for Hookshot's guard of the game's five Player-component contact and step-switch loads.
COOP_HOOKSHOT_EXPORT const uint64_t* hos_coop_native_copies(void) {
    return CoopNativeGuard::Words();
}
static_assert(CoopNativeGuard::kSlots == HOS_COOP_NATIVE_GUARD_SLOTS);
// design-battle-stance-per-player-0142 P1 (patch 0097, hos_coop_stance.h): our Link's actor while only others'
// copies hold the game's "in battle" state, else 0, for Hookshot's guard of the stance test's read main+0xbbca0.
COOP_HOOKSHOT_EXPORT const uint64_t* hos_coop_stance_words(void) {
    return CoopStance::TheStance().Words();
}
static_assert(HOS_COOP_STANCE_WORDS == 1);
// Row 509 (patch 0078, hos_coop_seat_links.h): the local co-op seats' Links' component tables, for Hookshot's guard of
// the game's PlayerStatus.CurrentPos write (only our Link writes it).
COOP_HOOKSHOT_EXPORT const uint64_t* hos_coop_seat_links(void) {
    return CoopNativeGuard::SeatWords();
}
static_assert(CoopNativeGuard::kSeatSlots == HOS_COOP_SEAT_SLOTS);
// design-copy-context-0142 phase 1 (patch 0089, hos_coop_copy_ctx.h): the copy context's words and calls for
// Hookshot's host/coop_native_guard.c (hos_coop_copy_ctx_wrap, hos_coop_other_site). Game threads and fibers: no lock.
namespace {
void CopyCtxEnter(uint32_t kind, uint64_t actor, void* ctx, uint64_t sp) {
    CoopCopyCtx::TheTable().Enter(kind, actor, ctx, sp);
}
void CopyCtxLeave(void* ctx, uint64_t sp) {
    CoopCopyCtx::TheTable().Leave(ctx, sp);
}
// "<kind> <actor> (<name>, P<n>)" for a note's actor, and "main+<call site>" for a return address.
std::string CopyCtxActor(std::uint32_t kind, std::uint64_t actor) {
    BridgeGuest guest;
    std::uint64_t name_at = 0, table = 0;
    char name[40] = {};
    if (guest.Read(actor + 0x260, &name_at, sizeof name_at) && name_at >= 0x100000)
        guest.Read(name_at, name, sizeof name - 1);
    guest.Read(actor + CoopNativeGuard::kActorTable, &table, sizeof table);
    const std::uint8_t player = table != 0 ? CoopNativeGuard::CopyOf(table) : 0;
    return fmt::format("{} {:#x} ({}{})", CoopCopyCtx::BitsName(kind), actor, name[0] ? name : "?",
                       player ? fmt::format(", P{}", player) : std::string());
}
std::string CopyCtxFrom(std::uint64_t caller) {
    const std::uint64_t base = CoopRuntime::MainBase();
    return base != 0 && caller >= base ? fmt::format("main+{:#x}", caller - base - 4) : fmt::format("{:#x}", caller);
}
// The first write of each key: one line naming the setter, the hash, the caller and the actor (its name, its player).
void CopyCtxSay(const CoopCopyCtx::NewKey& k) {
    LOG_INFO(Core, "coop: copy ctx: {} wrote {} hash {:#010x} at {} ({})", CopyCtxActor(k.kind, k.actor),
             CoopCopyCtx::SetterName(k.id), k.hash, CopyCtxFrom(k.caller), k.refused ? "refused" : "seen, not refused");
}
// design-copy-feel-guards-0142 phase 1 (patch 0092): the first feel request of each (request, caller, kind).
void CopyCtxFeelSay(const CoopCopyFeel::NewCaller& k) {
    LOG_INFO(Core, "coop: copy ctx: feel: {} asked {} at {} ({})", CopyCtxActor(k.kind, k.actor),
             CoopCopyFeel::kRows[k.row].name, CopyCtxFrom(k.caller),
             k.refused ? "refused: skipped with its own nothing answer" : "counted; it ran as shipped");
}
// design-native-copies-uses-0144 U3 (patches-v4 0082): a copy's shoot node refused: its state word gets the done state
// the function's own end writes on every path (hos_coop_copy_shot.h), so the copy's AINB goes on as after a shot and
// nothing is woken. A node that cannot be read or written is still refused (never a second shot), said once.
void CopyShotDone(std::uint64_t node) {
    static std::atomic<bool> said{false};
    std::uint32_t w = 0;
    const std::uint64_t at = node + HOS_COOP_COPY_SHOOT_STATE;
    bool ok = node != 0 && CoopRuntime::Read(at, &w, sizeof w);
    if (ok) {
        w = (w & HOS_COOP_COPY_SHOOT_KEEP) | HOS_COOP_COPY_SHOOT_DONE;
        ok = CoopRuntime::Write(at, &w, sizeof w);
    }
    if (!ok && !said.exchange(true)) {
        LOG_INFO(Core, "coop: copy ctx: a copy's shot was refused but its shoot node {:#x} could not be set done", node);
    }
}
// The setters' and the feel requests' one way in (0089's filter calls it only while a note is open). 1 = a feel
// request refused (patch 0096's filter skips the game's function; x0 holds its "nothing" answer); else 0.
int CopyCtxWrite(uint32_t id, uint64_t* x, void* ctx) {
    static CoopBoundary::Site site{"hos_coop_copy_ctx.write"};
    return CoopExportGuard::Guard(site, 0, [&]() -> int {
        CoopCopyCtx::Table& t = CoopCopyCtx::TheTable();
        if (CoopCopyFeel::RowOf(id)) {
            const std::uint64_t node = x != nullptr ? x[0] : 0;   // (the shoot node's x0, before any answer)
            bool skip = false;
            if (auto k = t.Feel(id, x, ctx, &skip)) CopyCtxFeelSay(*k);
            if (skip && id != HOS_COOP_WRAP_COPY_SHOOT) {
                CoopNativeInput::FeelRefused().fetch_add(1, std::memory_order_relaxed);  // (U4's live use line)
            }
            if (skip && id == HOS_COOP_WRAP_COPY_SHOOT) CopyShotDone(node);   // (U3: the node set done)
            return skip ? 1 : 0;
        }
        if (auto k = t.Write(id, x, ctx)) CopyCtxSay(*k);
        return 0;
    });
}
void CopyCtxSite(uint32_t site_id, uint32_t kind, uint64_t actor, void* ctx) {
    CoopCopyCtx::TheTable().Site(site_id, kind, actor, ctx);
}
}  // namespace
COOP_HOOKSHOT_EXPORT const HosCoopCopyCtx* hos_coop_copy_ctx(void) {
    static HosCoopCopyCtx* const words = [] {
        HosCoopCopyCtx& w = CoopCopyCtx::TheTable().Words();
        w.enter = &CopyCtxEnter;
        w.leave = &CopyCtxLeave;
        w.write = &CopyCtxWrite;
        w.site = &CopyCtxSite;
        return &w;
    }();
    return words;
}
static_assert(CoopCopyCtx::kCopy == HOS_COOP_KIND_COPY && CoopCopyCtx::kSeat == HOS_COOP_KIND_SEAT &&
              CoopCopyCtx::kNamed == HOS_COOP_KIND_NAMED);
static_assert(CoopCopyCtx::kWrapSetW3 == HOS_COOP_WRAP_SAVE_SET_W3 && CoopCopyCtx::kWrapSetW2 == HOS_COOP_WRAP_SAVE_SET_W2 &&
              CoopCopyCtx::kWrapSetW1 == HOS_COOP_WRAP_SAVE_SET_W1);
static_assert(CoopCopyCtx::kSites == HOS_COOP_SITE_COUNT);
static_assert(HOS_COOP_WRAP_FEEL_FIRST > HOS_COOP_WRAP_SAVE_SET_W1 && HOS_COOP_WRAP_FEEL_LAST < 64);
static_assert(HOS_COOP_WRAP_COPY_SHOOT > HOS_COOP_WRAP_FEEL_LAST && HOS_COOP_WRAP_COPY_SHOOT < 64);   // (patches-v4 0082)
static_assert(HOS_COOP_WRAP_CCT_MOVE > HOS_COOP_WRAP_COPY_SHOOT && HOS_COOP_WRAP_CCT_MOVE < 64);   // (patch 0102, v4 0093)
static_assert(HOS_COOP_WRAP_TARGET_SET == CoopPlayerInput::kPadSticks && CoopPlayerInput::kPadPhase == 2);  // (patches-v4 0102)
static_assert(HOS_COOP_CCT_MOVE_VALUE == CoopMoveState::block::kValuePtr);   // (the node block's own words)
static_assert(HOS_COOP_CCT_MOVE_STATE == CoopMoveState::block::kResult);
static_assert(CoopNativeGuard::kSeatFirst == CoopLocalGame::LocalNumber(1));
// Row 521 seat case (patch-v4 0030, hos_coop_seat_bodies.h): the seats' Links' rigid bodies, for Hookshot's
// coop.areaOwnLink (the map, room and save areas see only our Link).
COOP_HOOKSHOT_EXPORT const uint64_t* hos_coop_seat_bodies(void) {
    return CoopNativeGuard::SeatBodyWords();
}
static_assert(CoopNativeGuard::kSeatBodySlots == HOS_COOP_SEAT_BODY_SLOTS);
// Row 312 (patch 0062, hos_coop_lift_prompt.h): the lift's mode word for Hookshot's action-prompt guard (no prompt
// on a carried Link).
COOP_HOOKSHOT_EXPORT const uint32_t* hos_coop_lift_prompt_word(void) {
    return CoopLiftPrompt::Word();
}
static_assert(static_cast<uint32_t>(CoopLiftPrompt::Mode::none) == HOS_COOP_LIFT_PROMPT_NONE &&
              static_cast<uint32_t>(CoopLiftPrompt::Mode::carried) == HOS_COOP_LIFT_PROMPT_CARRIED);
// design-enemy-copy-awake-0145 phase 2 (patch 0101 / patches-v4 0087, hos_coop_far_skip.h): the held count Hookshot
// reads before it asks the far-skip events (0: never asked).
COOP_HOOKSHOT_EXPORT const uint32_t* hos_coop_far_skip_words(void) {
    CoopCopyAwake::TheTable().MarkLinked();  // (its game has the ask: holds are real from now on)
    return CoopCopyAwake::TheTable().Word();
}
static_assert(CoopCopyAwake::kSiteCalc == HOS_COOP_FAR_SKIP_CALC && CoopCopyAwake::kSiteLevel == HOS_COOP_FAR_SKIP_LEVEL &&
              HOS_COOP_FAR_SKIP_WORDS == 1);
COOP_HOOKSHOT_EXPORT void hos_coop_stop(void) {
    static CoopBoundary::Site site{"hos_coop_stop"};
    CoopExportGuard::Guard(site, [&] {
        CoopUiIpc::StopServer();   // (joined first: its thread calls the menu exports)
        CoopPause::StopReports();  // (joined: the Report a problem page's files)
        CoopDiscordRpc::Stop();    // (joined: its thread asks the lobby for the line)
        CoopHookshot::Stop();
    });
}
// Host and Join from the game's menu (hos_coop_host.h).
COOP_HOOKSHOT_EXPORT int hos_coop_host_start(const HosCoopHostOptions* options) {
    static CoopBoundary::Site site{"hos_coop_host_start"};
    return CoopExportGuard::Guard(site, static_cast<int>(0), [&]() -> int {
        return CoopHookshot::HostMenu().HostStart(options);
    });
}
COOP_HOOKSHOT_EXPORT int hos_coop_join(const HosCoopJoinOptions* options) {
    static CoopBoundary::Site site{"hos_coop_join"};
    return CoopExportGuard::Guard(site, static_cast<int>(0), [&]() -> int {
        return CoopHookshot::HostMenu().Join(options);
    });
}
COOP_HOOKSHOT_EXPORT int hos_coop_host_answer(const char* answer_code) {
    static CoopBoundary::Site site{"hos_coop_host_answer"};
    return CoopExportGuard::Guard(site, static_cast<int>(0), [&]() -> int {
        return CoopHookshot::HostMenu().Answer(answer_code);
    });
}
COOP_HOOKSHOT_EXPORT void hos_coop_leave(void) {
    static CoopBoundary::Site site{"hos_coop_leave"};
    CoopExportGuard::Guard(site, [&] {
        CoopHookshot::HostMenu().Leave();
    });
}
COOP_HOOKSHOT_EXPORT void hos_coop_status(HosCoopStatus* out) {
    static CoopBoundary::Site site{"hos_coop_status"};
    CoopFrameTop::Timed timed("status", -1);  // review-fix-event-start-stutter-283-0141: a lock wait here shows too
    CoopExportGuard::Guard(site, [&] {
        CoopHookshot::HostMenu().Status(out);
    });
}
// Typing (hos_coop_api.h): the chat box. (Linux: Longshot calls these and hos_coop_mouse on the window's thread, SDL's:
// a Ctrl+V there reads SDL's clipboard, which needs no wl-paste or xclip, and a copy no tool took is put on it:
// CoopClipboard::OnSdlThread, SdlTurn)
// Where co-op's menu is now (coop_menu_tabs_rule.h, f1-event-c31): our - tabs in the pack, the - menu can open now, one
// of co-op's tabs shows in Longshot's menu. Any thread: atomics and reads only, no co-op lock (hos_coop_menu_tabs runs
// under Longshot's menu lock, row 279).
static CoopMenuTabsRule::Now MenuNow() {
    static const bool has_pack = CoopPuppetConfig::HasPack();   // (a folder scan: once; the pack is set at the start)
    CoopMenuTabsRule::Now now;
    now.minus_tabs = has_pack && !CoopPauseTab::NoMinusTabs();
    now.minus_now = now.minus_tabs && CoopPauseTab::MinusMenuNow();
    now.tab_shown = CoopPause::TabShown();
    return now;
}
// A key press, the window's (hos_coop_key, on the window's thread) or the play-test bridge's `key` (CoopHookshot::
// BridgeKey, on the bridge's thread): the same steps and lines either way. 1: co-op took it. Only hos_coop_key marks
// its thread as SDL's (Linux: the window's event loop, where SDL's clipboard may be read); the bridge's thread is not
// SDL's, so a paste there takes the tools' way (review-c123-13 17:56, port-g7 follow-up).
static int KeyPress(uint32_t vk, bool repeat) {
    if (CoopHookshot::TypeKey(vk, repeat)) return 1;
    // (native-tabs P4, L4: a folder mod's key never fires while a field takes the keys: the - menu's, the Mods tab's,
    // the Lobby's or the chat box (CoopHookshot::KeysTaken, hos_coop_keys_taken's answer))
    if (!CoopHookshot::KeysTaken() && CoopModsRuntime::Key(vk, repeat)) return 1;
    CoopHookshot::HistoryKeyPress(vk, repeat);   // (never takes the key)
    // F1 in free play: co-op's home, the - menu's Multiplayer tab (menu-polish-01113, owner O5). Where the - menu
    // cannot open now (an event, a load, the title, a file screen: f1-event-c31) Longshot's menu, on co-op's
    // Multiplayer tab (its tabs are there then, hos_coop_menu_tabs), as in 0.11.12: Leave from a stuck event. F1
    // with one of co-op's tabs showing, or an old pack without our - tabs: Longshot's own F1. Not in original game.
    if (vk == 0x70 /* F1 */ && !repeat && g_on) {
        const CoopMenuTabsRule::Now now = MenuNow();
        CoopMenuTabsRule::F1 route = CoopMenuTabsRule::OnF1(now);
        if (route == CoopMenuTabsRule::F1::kMinusMenu) {
            if (CoopPauseTab::OpenMultiplayer()) {
                LOG_INFO(Core, "coop: F1: the - menu's Multiplayer tab (free play)");
                CoopPause::WantClose();
                return 1;
            }
            route = now.tab_shown ? CoopMenuTabsRule::F1::kLongshot : CoopMenuTabsRule::F1::kLongshotOnCoop;   // (refused now)
        }
        // (Longshot v4, LONGSHOT_PROFILE set: its menu has no co-op tab, co-op's pages are the Squadala window's, so
        // F1 stays Longshot's own there. v4's window offers keys only since patches-v4 0041, owner8 chat.)
        if (route == CoopMenuTabsRule::F1::kLongshotOnCoop && !CoopProfileMods::ProfileFromEnv().empty()) {
            route = CoopMenuTabsRule::F1::kLongshot;
        }
        if (route == CoopMenuTabsRule::F1::kLongshotOnCoop) {
            LOG_INFO(Core, "coop: F1: Longshot's menu on co-op's Multiplayer tab (our - menu cannot open now)");
            CoopPause::WantMultiplayerTab();
            return 1;
        }
        LOG_INFO(Core, "coop: F1: Longshot's own ({})", now.minus_tabs ? "co-op's tab shows: it closes" : "no - tabs of ours");
    }
    return 0;
}
COOP_HOOKSHOT_EXPORT int hos_coop_key(uint32_t vk, int repeat) {
    static CoopBoundary::Site site{"hos_coop_key"};
    return CoopExportGuard::Guard(site, static_cast<int>(0), [&]() -> int {
    #ifndef _WIN32
        const CoopClipboard::OnSdlThread sdl_thread;
        CoopClipboard::SdlTurn();   // (a copy no tool took: SDL's clipboard, here on its thread)
    #endif
        return KeyPress(vk, repeat != 0);
    });
}
COOP_HOOKSHOT_EXPORT int hos_coop_char(uint32_t ch) {
    static CoopBoundary::Site site{"hos_coop_char"};
    return CoopExportGuard::Guard(site, static_cast<int>(0), [&]() -> int {
    #ifndef _WIN32
        const CoopClipboard::OnSdlThread sdl_thread;   // (the window's thread too, as hos_coop_key's)
        CoopClipboard::SdlTurn();
    #endif
        return CoopHookshot::TypeChar(ch) ? 1 : 0;
    });
}
COOP_HOOKSHOT_EXPORT int hos_coop_keys_taken(void) {
    static CoopBoundary::Site site{"hos_coop_keys_taken"};
    return CoopExportGuard::Guard(site, static_cast<int>(0), [&]() -> int {
    #ifndef _WIN32
        CoopClipboard::MainThreadTurn();   // (the window loop's own call each turn: a kept copy's SDL turn, no key needed)
    #endif
        return CoopHookshot::KeysTaken() ? 1 : 0;
    });
}
// The Discord status's second line (Longshot patch 0026, host/discord_rpc.c, every 5 s on its own thread):
// "Co-op: N players" in a session, "Solo" with co-op idle. 1 = written (cut to cap, always ended); 0 = none
// (nothing thrown crosses into Longshot's C: a failed copy of the session is no line, Longshot's own stays).
COOP_HOOKSHOT_EXPORT int hos_coop_discord_state(char* out, size_t cap) noexcept {
    if (out == nullptr || cap == 0 || g_original_on) {
        return 0;   // (original game: Longshot's own line)
    }
    out[0] = '\0';
    try {
        const CoopLobby::Seen seen = CoopLobby::Now();
        const std::string line = CoopLobbyTab::DiscordState(seen.connected, seen.players.size());
        const size_t n = line.size() < cap - 1 ? line.size() : cap - 1;
        std::memcpy(out, line.data(), n);
        out[n] = '\0';
        return 1;
    } catch (...) {
        return 0;
    }
}
// Longshot patch 0028 (player report 133), host/oot_autoload.c: its Skip title screen asks before it chooses one of the
// title's buttons itself (the game's own Button::Decide, no pressed buttons), from its game thread at a menu screen's
// update. 1 = not now: co-op is hosting, joining or in a session, or the host's save is on its way (the choice is the
// player's then; CoopTitleMenu::SkipTitleHold). 0 with co-op off: solo play skips the title as Longshot does. Nothing
// thrown crosses into Longshot's C; a failure holds.
COOP_HOOKSHOT_EXPORT int hos_coop_title_hold(void) noexcept {
    if (!g_on) {
        return 0;
    }
    try {
        const char* why = CoopHookshot::TitleHoldWhy();
        static std::atomic<const char*> said{nullptr};
        if (why != nullptr && said.exchange(why) != why) {
            LOG_INFO(Core, "coop: title: Skip title screen waits: {}", why);
        }
        return why != nullptr ? 1 : 0;
    } catch (...) {
        return 1;
    }
}
// The mouse (hos_coop_api.h): the cheats panel's clicks.
COOP_HOOKSHOT_EXPORT int hos_coop_mouse(float fx, float fy, int event) {
    static CoopBoundary::Site site{"hos_coop_mouse"};
    CoopFrameTop::Timed timed("mouse", event);  // review-fix-event-start-stutter-283-0141 (Linux: SDL's thread too)
    return CoopExportGuard::Guard(site, static_cast<int>(0), [&]() -> int {
    #ifndef _WIN32
        const CoopClipboard::OnSdlThread sdl_thread;   // (the window's thread, as hos_coop_key's: a click's copy or paste
        CoopClipboard::SdlTurn();                      // takes SDL's clipboard; a moved mouse gives a kept copy its turn)
    #endif
        return CoopHookshot::Mouse(fx, fy, event) ? 1 : 0;
    });
}
// The game's menu mouse held off while co-op presses the menu's buttons for the player (coop_auto_press.h; Longshot
// patch 0030's oot_menu.c asks each menu frame): 1 = held, the mouse neither points nor clicks.
COOP_HOOKSHOT_EXPORT int hos_coop_menu_mouse_held(void) noexcept {
    static CoopBoundary::Site site{"hos_coop_menu_mouse_held"};
    return CoopExportGuard::Guard(site, static_cast<int>(0), [&]() -> int {
        return g_on && CoopTitle::MenuMouseHeld() ? 1 : 0;
    });
}
// The local co-op seats (Npad No.2-4) held while co-op drives a whole-game menu run for the player (the title's load
// after a join, the way back to the title; coop_nav_lock.h SeatsHeld, never past its cap): Longshot patch 0091 /
// patches-v4 0053 ask at each seat's pad read. 1 = held, the seats' buttons and sticks give the game nothing.
COOP_HOOKSHOT_EXPORT int hos_coop_seats_held(void) noexcept {
    static CoopBoundary::Site site{"hos_coop_seats_held"};
    return CoopExportGuard::Guard(site, static_cast<int>(0), [&]() -> int {
        return g_on && CoopNavLock::SeatsHeld(CoopGameClock::NowMs()) ? 1 : 0;
    });
}
// Drawing over the picture (hos_coop_draw.h), on Hookshot's render thread.
// The title menu (hos_coop_api.h, patch 0004): the game's title screen and the pad first.
COOP_HOOKSHOT_EXPORT void hos_coop_title(void* ctx, uint64_t screen, int event) {
    static CoopBoundary::Site site{"hos_coop_title"};
    CoopFrameTop::Timed timed("title", -1);  // fix-event-start-stutter-283-0141
    CoopExportGuard::Guard(site, [&] {
        if (g_on) {
            CoopTitle::OnTitle(ctx, screen, event);
        }
    });
}
// The pause menu's Multiplayer tab (coop_pause_tab.h, patch 0030): every menu screen's update, on the game's threads,
// and the page the mouse's tab strip counts (4 while our page shows, else -1).
// The code mods' menu screens (coop_mod_api.h version 2) from the same call: read only when a mod asked for them.
COOP_HOOKSHOT_EXPORT void hos_coop_game_screen(void* ctx, uint64_t screen) noexcept {
    static CoopBoundary::Site site{"hos_coop_game_screen"};
    CoopFrameTop::Timed timed("game-screen", -1);  // fix-event-start-stutter-283-0141
    CoopExportGuard::Guard(site, [&] {
        if (g_on) {
            CoopPlaytest::NoteScreen(screen);   // (the bridge's `screen` state member; nothing while the bridge is off)
            CoopMapPage::HudUpdate(ctx, g_api, screen);   // fix-crash-dodongo-0140: the minimap MapIn fallback's play
            CoopPauseTab::OnScreen(ctx, screen);
            // Row 462: the kind is worked out inside CoopPauseWorld::OnScreen's turn (one thread at a time).
            CoopPauseWorld::OnScreen(ctx, +[]() -> CoopPauseWorld::MenuKind {
                // (row 299: the host's "World runs in menus" lets the menu's holds go; a test's `menu hold release N`)
                // The quick-switch item menu counts as a menu in front too, as PLAYER_STATUS's in_menu does
                // (coop_hook.cpp): should it take one of the menu's holds, our Link's input is held off under it and
                // the others see us not away; if it takes none, nothing is let go and it pauses as in 0.12.0.
                // design-pause-run phase 1: which menu it is, for its backdrop (MenuBG_00 for + and -, ShortCutBG_00
                // for the R item choice; the item choice is asked first, as its own screen's state says it).
                const auto menu_state = CoopMapPage::MenuState();
                const bool quick = menu_state && CoopMapPage::QuickSwitchOpen(*menu_state).value_or(false);
                // design-pause-run-v2 phase 1a: the ocarina's notes screen (Ocarina_00) is a menu kind too, so in a
                // session its holds go and the world runs behind the notes (solo: kIdle, the game's pause).
                const bool ocarina = menu_state && menu_state->screens_known &&
                                     CoopPauseWorld::OcarinaOpen(menu_state->screens.data(), menu_state->screen_count);
                const bool menu = (menu_state && menu_state->menu_open) || CoopPauseTab::GameMenuUp();
                // design-pause-run phase 2: the forms swap strip (row 342 P-MENU) last: it lets nothing go, and in a
                // session our Link's input is held off under it while the world is free (CoopPauseWorld::FormsInputOff).
                const bool forms = CoopEnemyFormsGame::StripOpen();
                return quick     ? CoopPauseWorld::MenuKind::kQuick
                       : ocarina ? CoopPauseWorld::MenuKind::kOcarina
                       : menu    ? CoopPauseWorld::MenuKind::kMenu
                       : forms   ? CoopPauseWorld::MenuKind::kForms
                                 : CoopPauseWorld::MenuKind::kNone;
            }, +[]() -> CoopPauseWorld::Reads {
                // fix-title-stuck-root-0144: our to-title drive (no menu hold let go while it is on), the title up (our
                // taken holds' trip is over), actors made lately (held-and-quiet), and the reads a "no menu" line names
                CoopPauseWorld::Reads r;
                r.drive_phase = CoopPauseTab::ToTitlePhase();
                r.title_up = CoopTitle::Up() || CoopSave::TitleScreen();
                r.made_lately = CoopObjects::MadeLately(CoopPauseWorld::kQuietMs);
                r.strip_state = CoopPauseTab::StripState();
                r.strip_ago_ms = CoopPauseTab::StripAgoMs();
                const auto menu_state = CoopMapPage::MenuState();
                r.menu_open = menu_state && menu_state->menu_open;
                return r;
            });
            try {
                // (not while our Multiplayer page is in front: the screen behind it is not the player's, and a mod's
                // choose_focused would press the game's button under our page)
                // (nor while co-op's rows are on the title's buttons: a mod's Continue is co-op's row there)
                if (CoopPauseTab::MousePage() != 4 && !CoopTitle::RowsOurs()) {
                    CoopModsRuntime::Screen(ctx, screen);
                }
            } catch (...) {
                // (the mods' screens skip this update: the game's own goes on)
            }
        }
    });
}
COOP_HOOKSHOT_EXPORT int hos_coop_game_pause_page(void) noexcept {
    static CoopBoundary::Site site{"hos_coop_game_pause_page"};
    CoopFrameTop::Timed timed("game-pause-page", -1);  // fix-event-start-stutter-283-0141
    return CoopExportGuard::Guard(site, static_cast<int>(-2), [&]() -> int {
        return g_on ? CoopPauseTab::MousePage() : -2;   // (-2: no page of ours: the mouse keeps the fifth tab out)
    });
}
// The Multiplayer tab of Hookshot's menu (hos_coop_menu.h, patch 0012), from Hookshot's menu tick and present thread.
// (original game, coop_original.h: one tab, the switch alone, from Hookshot's threads: g_original_mutex)
COOP_HOOKSHOT_EXPORT int hos_coop_menu_tabs(void) {
    static CoopBoundary::Site site{"hos_coop_menu_tabs"};
    CoopFrameTop::Timed timed("menu-tabs", -1);  // fix-event-start-stutter-283-0141
    return CoopExportGuard::Guard(site, static_cast<int>(0), [&]() -> int {
        // (co-op's home is the game's - menu; co-op's tabs in Longshot's F1 menu whenever it cannot open now (an event,
        // a load, the title, a file screen: f1-event-c31), while one of them shows, and with no pack or a pack without
        // our - tabs: coop_menu_tabs_rule.h. Original game: its one tab, the way back)
        if (!g_on) return g_original_on ? 1 : 0;
        const int tabs = CoopMenuTabsRule::LongshotTabs(MenuNow(), CoopPause::Tabs());
        static std::atomic<int> told{-1};
        if (told.exchange(tabs) != tabs) {
            LOG_INFO(Core, "coop: Longshot's menu: {} of co-op's tabs ({})", tabs,
                     tabs > 0 ? "our - menu cannot open now, or one shows" : "co-op's home is the - menu");
        }
        return tabs;
    });
}
COOP_HOOKSHOT_EXPORT const char* hos_coop_menu_tab_name(int tab) {
    static CoopBoundary::Site site{"hos_coop_menu_tab_name"};
    CoopFrameTop::Timed timed("menu-tab-name", -1);  // fix-event-start-stutter-283-0141
    return CoopExportGuard::Guard(site, static_cast<const char*>(nullptr), [&]() -> const char* {
        if (!g_on) return g_original_on && tab == 0 ? g_original.Name() : nullptr;
        return CoopPause::TabName(tab);
    });
}
COOP_HOOKSHOT_EXPORT int hos_coop_menu_page(int tab, HosCoopMenuPage* out) {
    static CoopBoundary::Site site{"hos_coop_menu_page"};
    CoopFrameTop::Timed timed("menu-page", -1);  // fix-event-start-stutter-283-0141
    return CoopExportGuard::Guard(site, static_cast<int>(0), [&]() -> int {
        if (!g_on) {
            if (!g_original_on || tab != 0) return 0;
            std::lock_guard lock(g_original_mutex);
            return g_original.Page(out) ? 1 : 0;
        }
        return CoopPause::Page(tab, out) ? 1 : 0;
    });
}
COOP_HOOKSHOT_EXPORT int hos_coop_menu_input(int tab, int event, int arg, int arg2) {
    static CoopBoundary::Site site{"hos_coop_menu_input"};
    CoopFrameTop::Timed timed("menu-input", -1);  // fix-event-start-stutter-283-0141
    return CoopExportGuard::Guard(site, static_cast<int>(0), [&]() -> int {
        if (!g_on) {
            if (!g_original_on || tab != 0) return 0;
            std::lock_guard lock(g_original_mutex);
            const std::string before = g_original.note();
            const bool took = g_original.Input(event, arg, arg2);
            if (!g_original.note().empty() && g_original.note() != before) {
                LOG_WARNING(Core, "coop: original game: {}", g_original.note());
            }
            return took ? 1 : 0;
        }
        return CoopPause::Input(tab, event, arg, arg2) ? 1 : 0;
    });
}
COOP_HOOKSHOT_EXPORT int hos_coop_menu_wanted(void) {
    static CoopBoundary::Site site{"hos_coop_menu_wanted"};
    CoopFrameTop::Timed timed("menu-wanted", -1);  // fix-event-start-stutter-283-0141
    return CoopExportGuard::Guard(site, static_cast<int>(HOS_COOP_MENU_WANT_NOTHING), [&]() -> int {
        return g_on ? CoopPause::Wanted() : HOS_COOP_MENU_WANT_NOTHING;
    });
}
// The picture beside the tab's page (hos_coop_menu_picture.h, patch 0019): the Customize page's Link.
COOP_HOOKSHOT_EXPORT int hos_coop_menu_picture(int tab, HosCoopMenuPicture* out) {
    static CoopBoundary::Site site{"hos_coop_menu_picture"};
    CoopFrameTop::Timed timed("menu-picture", -1);  // fix-event-start-stutter-283-0141
    return CoopExportGuard::Guard(site, static_cast<int>(0), [&]() -> int {
        return g_on && CoopPause::Picture(tab, out) ? 1 : 0;
    });
}
// The Squadala window (Longshot v4, design-longshot4-ui): the script system mod system/squadala draws co-op's tabs in a
// window of its own and talks to the module over a local endpoint (coop_ui_ipc.h). Its server thread calls the menu
// exports above, as Hookshot's menu tick did on v3, and the window's text field sets the typed row (CoopPause::SetText).
static void StartUiWindow() {
    CoopUiIpc::SetLog([](const char* line) { LOG_INFO(Core, "{}", line); });
    CoopUiIpc::MenuCalls menu;
    menu.tabs = [] {
        static CoopBoundary::Site site{"coop_window_tabs"};
        return CoopExportGuard::Guard(site, static_cast<int>(0), [&]() -> int {
            const int longshot = hos_coop_menu_tabs();   // (asked in every state: its log line, tools/autotest reads it)
            return CoopMenuTabsRule::WindowTabs(g_on, longshot, CoopPause::Tabs());
        });
    };
    menu.tab_name = [](int tab) { return hos_coop_menu_tab_name(tab); };
    menu.page = [](int tab, HosCoopMenuPage* out) { return hos_coop_menu_page(tab, out); };
    // design-menu-ux G6: the page just filled on this thread (CoopPause::HeldPage), its rows' tints and `end`.
    menu.page_extra = [](int tab, CoopUiIpc::PageExtra* out) {
        static CoopBoundary::Site site{"coop_menu_page_extra"};
        return CoopExportGuard::Guard(site, false, [&]() -> bool {
            if (!g_on || out == nullptr) return false;
            const std::shared_ptr<const CoopMenuHandoff::Page> page = CoopPause::HeldPage(tab);
            if (page == nullptr) return false;
            out->tint.clear();
            for (const CoopPauseMenu::Row& r : page->view.rows) out->tint.push_back(r.tint);
            out->player_rgb = page->player_rgb;
            out->end = page->view.end;
            out->field = page->view.field;
            return true;
        });
    };
    menu.input = [](int tab, int event, int arg, int arg2) { return hos_coop_menu_input(tab, event, arg, arg2); };
    menu.wanted = [] { return hos_coop_menu_wanted(); };
    menu.set_text = [](int tab, int row, const std::vector<std::uint32_t>& text) {
        static CoopBoundary::Site site{"coop_menu_set_text"};
        return CoopExportGuard::Guard(site, false, [&]() -> bool { return g_on && CoopPause::SetText(tab, row, text); });
    };
    // design-ingame-bug-report-0153: the window's Report a problem key, and the page's small picture.
    menu.report = [](std::optional<std::string> picture) {
        static CoopBoundary::Site site{"coop_menu_report"};
        CoopExportGuard::Guard(site, 0, [&]() -> int {
            if (g_on) CoopPause::ReportKey(std::move(picture));
            return 0;
        });
    };
    menu.preview = [](int tab) {
        static CoopBoundary::Site site{"coop_menu_preview"};
        return CoopExportGuard::Guard(site, std::shared_ptr<const CoopPlayerReport::Preview>{},
                                      [&]() -> std::shared_ptr<const CoopPlayerReport::Preview> {
                                          if (!g_on) return nullptr;
                                          return CoopPause::ReportPreview(tab);
                                      });
    };
    // The Mods page's edits through mods-host (design-longshot4-p4 2.9 P-A, coop_mods_edits.h).
    menu.mods = &CoopModsEdits::Global();
    menu.now_ms = [] {
        return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
                                              std::chrono::steady_clock::now().time_since_epoch())
                                              .count());
    };
    // Row 0019: the picture beside the page (the Customize page's Link), its live place the window's `rect`.
    menu.picture = [](int tab, HosCoopMenuPicture* out) { return hos_coop_menu_picture(tab, out); };
    // Row 0072: the Mods tab's Reset game. The window asks once more, then the module restarts through the kit's start
    // file (coop_ui_restart.h); a game the kit did not start gets Longshot's own restart, asked by the window.
    menu.restart_ask = [] {
        CoopUiIpc::RestartAsk ask;
        ask.kit = CoopUiRestart::Kit();
        ask.text = CoopI18n::Tr("Restart the game now?");
        return ask;
    };
    menu.restart = [](bool yes) {
        static CoopBoundary::Site site{"coop_ui_restart"};
        CoopExportGuard::Guard(site, 0, [&]() -> int {
            if (!yes) {
                LOG_INFO(Core, "restart: the Squadala window's question answered no");
                return 0;
            }
            return CoopUiRestart::Restart([](const char* line) { LOG_INFO(Core, "{}", line); }) ? 1 : 0;
        });
    };
    CoopUiIpc::StartServer(std::move(menu));
}
// The host's clean close with an exit code (Longshot v4's hos_quit, patches-v4 0018), for the module's own restart
// through the kit's start file (coop_ui_restart.h, row 0072). An optional export: the bridge calls it once, after
// hos_coop_start; a host without it (v3's Hookshot) never does, and the restart is Hookshot's own there.
COOP_HOOKSHOT_EXPORT void hos_coop_set_quit(void (*quit)(int code)) {
    CoopUiRestart::SetQuit(quit);
}
// The player camera's angles (hos_coop_turn.h, patch 0040): turned with the Customize page's orbit, so the game's
// own collision places the eye.
COOP_HOOKSHOT_EXPORT int hos_coop_turn(float* yaw, float* pitch, int state) {
    static CoopBoundary::Site site{"hos_coop_turn"};
    CoopFrameTop::Timed timed("turn", -1);  // fix-event-start-stutter-283-0141
    return CoopExportGuard::Guard(site, static_cast<int>(0), [&]() -> int {
        // (also with co-op off: a camera still turned is put back once)
        if (CoopLookView::Turn(yaw, pitch, state, g_on)) return 1;
        // fix-quickswitch-camera-0144: under the R item choice the mouse camera stays still too: the camera keeps its
        // own angles this update (the host skips its mouse turn while the module turns it). States 3 and 4 only, never
        // on the host's wake question (yaw and pitch NULL).
        return yaw != nullptr && pitch != nullptr && (state == 3 || state == 4) && CoopPauseWorld::CameraInputOff() ? 1 : 0;
    });
}
// The gameplay camera (hos_coop_view.h, patch 0019): around your own Link while the Customize page shows him.
COOP_HOOKSHOT_EXPORT int hos_coop_view(double eye[3], double target[3]) {
    static CoopBoundary::Site site{"hos_coop_view"};
    CoopFrameTop::Timed timed("view", -1);  // fix-event-start-stutter-283-0141
    return CoopExportGuard::Guard(site, static_cast<int>(0), [&]() -> int {
        if (!g_on || eye == nullptr || target == nullptr) {
            return 0;
        }
        // tags-jitter-0121: the view this frame is drawn with, as it leaves here (ours when we frame it), for what is
        // placed over the world (CoopCamera::Now: the name tags, the edge arrows).
        int framed = 0;
        static CoopSpectateView::LogGate spectate_log;  // (one game thread calls this export: the patch's word)
        const auto spectate = CoopDbno::SpectatePlaces();
        if (!spectate) spectate_log.Off();
        static CoopHoldView::Keeper pick_view;  // (owner-trial-pick-camera-zoom-0152; the same one game thread)
        if (CoopLookView::Camera(eye, target)) {
            framed = 1;
            pick_view.Drop();
        } else if (spectate) {
            pick_view.Drop();
            // Down but not out, spectating (coop_dbno_game.h): the game's own camera, as it follows our Link, moved
            // onto the player we watch, so it follows them the same way (the right stick still turns it), and held
            // above their ground: the game placed it against our lying Link's (coop_spectate_view.h).
            const std::array<double, 3> e{eye[0], eye[1], eye[2]}, t{target[0], target[1], target[2]};
            const auto fixed = CoopSpectateView::Onto(eye, target, spectate->ours, spectate->watched);
            framed = 1;
            if (spectate_log.Step(fixed, SteadyMs())) {
                const auto &o = spectate->ours, &w = spectate->watched;
                LOG_INFO(Core, "coop: dbno: spectate view: our feet ({:.2f}, {:.2f}, {:.2f}), watched feet ({:.2f}, "
                               "{:.2f}, {:.2f}); the game's eye ({:.2f}, {:.2f}, {:.2f}) aim ({:.2f}, {:.2f}, {:.2f}); "
                               "raised:{}{}{}{}; shown eye {:.2f} m, aim {:.2f} m over the watched feet",
                         o[0], o[1], o[2], w[0], w[1], w[2], e[0], e[1], e[2], t[0], t[1], t[2],
                         fixed.aim ? " aim" : "", fixed.pitch ? " pitch" : "", fixed.distance ? " distance" : "",
                         fixed.Any() ? "" : " nothing", eye[1] - w[1], target[1] - w[1]);
            }
        } else {
            // design-form-move P1 (6): while a form is live (no event), the game's view moved onto the body by
            // d = body place - Link place, both read here (Link is carried on the body a frame at a time).
            std::uint64_t shift_form = 0;
            std::optional<double> shifted, turned;
            if (const auto on = CoopEnemyFormsGame::ViewActors()) {
                shift_form = on->first;
                BridgeGuest guest;
                std::array<float, 3> body{}, link{};
                double moved = 0;
                if (guest.Read(on->first + CoopPuppet::addr::kActorPosition, body.data(), sizeof body) &&
                    guest.Read(on->second + CoopPuppet::addr::kActorPosition, link.data(), sizeof link)) {
                    // fix-form-swap-camera-again-0144: the follow view shifts from the body place Link was put from
                    // (his place less his lead), so his lead's swing on turns never reaches the view raw.
                    const std::array<float, 3> link_ref = CoopFormCamera::FollowRef(link, CoopEnemyFormsGame::ViewLead());
                    // fix-form-lockon-camera-0144: with a live lock the game's lock-on view turns with hidden Link's
                    // bearing to the target: first turned to the body's bearing (TurnOnto), then shifted, both on a
                    // copy, kept only when the shift is taken.
                    const bool event = CoopEnemyFormsGame::CameraEvent();
                    double e[3] = {eye[0], eye[1], eye[2]}, t[3] = {target[0], target[1], target[2]};
                    double deg = 0;
                    bool turn = false;
                    if (const std::uint64_t lock_actor = CoopEnemyFormsGame::ViewLock(); lock_actor != 0) {
                        std::array<float, 3> lock{};
                        turn = guest.Read(lock_actor + CoopPuppet::addr::kActorPosition, lock.data(), sizeof lock) &&
                               CoopFormCamera::TurnOnto(e, t, body, link, lock, event, &deg);
                    }
                    if (CoopFormCamera::ShiftOnto(e, t, body, link_ref, event, &moved)) {
                        for (int i = 0; i < 3; ++i) {
                            eye[i] = e[i];
                            target[i] = t[i];
                        }
                        shifted = moved;
                        if (turn) turned = deg;
                        framed = 1;
                    }
                }
            }
            if (const auto line = CoopFormCamera::TheShiftLog().Step(shift_form, shifted, turned)) {
                LOG_INFO(Core, "coop: enemy form: {}", *line);
            }
            // Row 458 (coop_form_camera.h): a big form's camera, the game's own view stretched back and up, gliding on
            // swap in / out; at rest (no form, a Link-sized one) the game's view untouched. An event: the game's at once.
            const std::uint64_t now = SteadyMs();
            // (design-thread-audit U2: one call under the Glide's leaf lock; the log line stays outside it)
            // design-forms-camera-458 Phase 2: the lock-on (guess: stretched as any view; the fallback switch eases it).
            const bool form_locked = CoopEnemyFormsGame::CameraLock();
            const auto form_radius = CoopEnemyFormsGame::CameraRadius();
            const auto glide = CoopFormCamera::TheGlide().StepAll(
                CoopFormCamera::RadiusFor(form_radius, form_locked, CoopFormCamera::LockEases()),
                CoopEnemyFormsGame::CameraEvent(), now);
            CoopFormCamera::Used used;
            if (CoopFormCamera::Apply(eye, target, glide.factors, &used)) {
                framed = 1;
            }
            static bool form_was_locked = false;  // (one game thread calls this export: the patch's word)
            if (form_radius && form_locked != form_was_locked) {
                static bool guess_said = false;
                if (form_locked && !guess_said) {
                    guess_said = true;
                    LOG_INFO(Core, "coop: enemy form: form camera guess: the stretch stays while ZL locks on (N2); "
                                   "confirmed by the owner seeing the form and its target both in view, overturned if "
                                   "the target leaves the screen (then LICHII_COOP_FORM_CAMERA_LOCK_EASE=1)");
                }
                LOG_INFO(Core, "coop: enemy form: form camera: lock-on {}, used factor {:.2f} height {:.2f}, game "
                               "distance {:.2f} m{}",
                         form_locked ? "on" : "off", used.k, used.h, used.game_distance_m,
                         CoopFormCamera::LockEases() ? " (lock ease on)" : "");
            }
            form_was_locked = form_radius && form_locked;
            if (glide.settled) {
                const auto& to = glide.target;
                LOG_INFO(Core, "coop: enemy form: form camera: {} radius {:.2f}, factor {:.2f}, height {:.2f}; game "
                               "distance {:.2f} m, used factor {:.2f} height {:.2f}",
                         CoopEnemyFormsGame::CameraKind(), glide.radius.value_or(0.0f), to.k, to.h,
                         used.game_distance_m, used.k, used.h);
            }
            // owner-trial-pick-camera-zoom-0152 (coop_hold_view.h): while the Trial party's pause has its hold in the
            // game, the view stays the last one before it (the hold has no capture over the world as a menu has).
            // No run: one load, the view remembered, nothing changed.
            const auto held = pick_view.Step(eye, target, CoopRogueLevels::ViewHold(), now);
            if (held.replaced) framed = 1;
            // The lens under the hold (degrees; 0: not read), from the renderer's last finished frame: this hook holds
            // the eye and the aim only, so a lens that moved while the place did not shows in the off line (guess 2).
            static double lens_on = 0.0, lens_min = 0.0, lens_max = 0.0;   // (one game thread calls this export)
            if (held.replaced || held.line == CoopHoldView::Line::off) {
                const auto frame = CoopCamera::Latest();
                const auto fov = frame ? CoopLookView::FovFromClip(frame->clip_from_world) : std::nullopt;
                const double deg = fov ? *fov * 57.29578 : 0.0;
                if (held.line == CoopHoldView::Line::on) {
                    lens_on = lens_min = lens_max = deg;
                } else if (deg > 0.0) {
                    lens_min = lens_min > 0.0 ? std::min(lens_min, deg) : deg;
                    lens_max = std::max(lens_max, deg);
                }
            }
            if (held.line == CoopHoldView::Line::on) {
                LOG_INFO(Core, "coop: rogue: pick view: held at the last view before the party's pause: eye ({:.2f}, "
                               "{:.2f}, {:.2f}) aim ({:.2f}, {:.2f}, {:.2f}), lens {:.1f} degrees (0.0: not read)",
                         held.eye[0], held.eye[1], held.eye[2], held.target[0], held.target[1], held.target[2],
                         lens_on);
            } else if (held.line == CoopHoldView::Line::moved) {
                LOG_INFO(Core, "coop: rogue: pick view: under the hold the game's camera went {:.2f} m from the held "
                               "view, to eye ({:.2f}, {:.2f}, {:.2f}) aim ({:.2f}, {:.2f}, {:.2f}) (guess 1: the game's "
                               "camera leaves the player under GamePause); the held view is shown",
                         held.away_m, held.eye[0], held.eye[1], held.eye[2], held.target[0], held.target[1],
                         held.target[2]);
            } else if (held.line == CoopHoldView::Line::off) {
                LOG_INFO(Core, "coop: rogue: pick view: let go after {} ms: the game's camera was at most {:.2f} m from "
                               "the held view (0.00: its place never moved; a picture that still changed is the lens "
                               "or a layer, guess 2), {:.2f} m from it at the let go; lens {:.1f} degrees at the "
                               "start, {:.1f} to {:.1f} under the hold (not held by this; 0.0: not read)",
                         held.held_ms, held.away_m, held.back_m, lens_on, lens_min, lens_max);
            }
        }
        CoopFormCamera::PublishViewYaw(CoopFormCamera::ViewYaw(eye, target));  // (design-form-move P1 (3))
        CoopCamera::NoteView(eye, target);
        return framed;
    });
}
static_assert(CoopPadOrder::kHoldAll == COOP_MOD_HOLD_ALL);
COOP_HOOKSHOT_EXPORT uint64_t hos_coop_pad(uint64_t buttons, int32_t stick[4]) noexcept {
    CoopFrameTop::Timed timed("pad", -1);  // fix-event-start-stutter-283-0141
    if (!g_on || stick == nullptr) {
        return buttons;
    }
    // The order (coop_pad_order.h): our pause page first (it takes the pad while it shows), then the code mods see what
    // it passed on and their holds come off (coop_mod_api.h hold_input), then the title's watch and down but not out on
    // what the game gets. Nothing thrown leaves this C export: the game then gets the pad as it came.
    const uint64_t came = buttons;
    int32_t was[4] = {stick[0], stick[1], stick[2], stick[3]};
    try {
        // A play-test `move` (coop_playtest.h): its stick, from the world yaw and this frame's camera, is the pad's.
        CoopPlaytest::PadMove(stick);
        const uint64_t got = CoopPadOrder::Run(
            buttons, stick,
            [](uint64_t b, int32_t* s) {
                const uint64_t o = CoopPauseTab::OnPad(b, s);
                if (o != 0) CoopHookshot::g_test_st_page = o;
                return o;
            },
            [](uint64_t b) {
                CoopTitle::NotePlayerPad(b);   // (the player's own A on the title, before a mod's hold takes it)
                CoopModsRuntime::NotePad(b);
                // Break free (row 312, coop_lift_player.h Victim::Struggle): lifted by another player, mashing the face
                // buttons or pushing the stick about frees our Link. (Its input check is off then, so the game reads none.)
                // design-carry-free-actions P1 (owner: the stick "still works for the struggle mechanic"): held free,
                // only the move stick's pushes count (the buttons are the items), none while the aim fallback aims.
                namespace pt = CoopPauseTab;
                static_assert((pt::kPadA | pt::kPadB | pt::kPadX | pt::kPadY) == CoopLiftPlayer::kStruggleFaceBits);
                static_assert((pt::kPadStickUp | pt::kPadStickDown | pt::kPadStickLeft | pt::kPadStickRight) ==
                              CoopLiftPlayer::kStruggleStickBits);
                const bool held_free = HeldFreeHere();
                // (design-n64-aim-stick-0152: the left stick aiming is no struggle either)
                const bool aiming = HeldAimPass(held_free) ||
                                    CoopAimStick::OurSwapActive().load(std::memory_order_relaxed);
                CoopLiftPlayerGame::NotePad(b & CoopLiftPlayer::StruggleMask(held_free, aiming));
            },
            [] {
                const uint64_t h = CoopTitle::RowsOurs() || CoopTitle::FocusOffFirst() ? std::uint64_t{0}
                                                                                       : CoopModsRuntime::HeldButtons();
                if (h != 0) CoopHookshot::g_test_st_hold = h;
                return h;
            },
            [](uint64_t b, int32_t* s) {
                const uint64_t o = CoopTitle::OnPad(b, s);
                if (b != 0) CoopHookshot::g_test_st_title = o | (b << 32);   // (in high, out low)
                return o;
            },
            [](uint64_t b, int32_t* s) {
                // Down but not out (coop_dbno_game.h): a downed Link crawls and uses nothing; beside one, B revives.
                CoopDbno::Pad pad{b, {s[0], s[1], s[2], s[3]}};
                // (fix-menu-while-down-0144: menu up; owner-trial-pick-while-downed-0152: a run's pick or result card)
                const std::uint64_t raw = b;   // (the player's own read, for the pick)
                const std::int32_t raw_x = s[0];
                pad = CoopDbno::OnPad(pad, CoopPauseTab::GameMenuUp(),
                                      CoopRogueLevels::PageOpen() || CoopDungeonCardGame::PageOpen() ||
                                          CoopRaceClockGame::PageOpen());
                if (b != 0) CoopHookshot::g_test_st_dbno = pad.buttons | (b << 32);   // (in high, out low)
                for (int i = 0; i < 4; ++i) {
                    s[i] = pad.stick[i];
                }
                // Row 342: holding the left stick in opens the forms menu (design-ootrr-buttons); while a form is
                // on the pad is the form's (coop_enemy_forms_game.h).
                pad.buttons = CoopHvSpiritGame::OnPad(pad.buttons, s);  // Heroes vs Villains: a spirit's pad
                // Trial of Courage P0 (coop_rogue_pick_ui.h): my pick screen holds the pad (dev switch only).
                static_assert(CoopRoguePick::kPadA == CoopPauseTab::kPadA && CoopRoguePick::kPadLeft == CoopPauseTab::kPadLeft &&
                              CoopRoguePick::kPadRight == CoopPauseTab::kPadRight &&
                              CoopRoguePick::kPadStickLeft == CoopPauseTab::kPadStickLeft &&
                              CoopRoguePick::kPadStickRight == CoopPauseTab::kPadStickRight &&
                              CoopRoguePickUi::kPadL == CoopPauseTab::kPadL && CoopRoguePickUi::kPadR == CoopPauseTab::kPadR &&
                              CoopRoguePickUi::kPadUp == CoopPauseTab::kPadUp);
                pad.buttons = CoopRogueLevels::OnPad(pad.buttons, s, SteadyMs(), raw, raw_x);   // P1: a run's pick (no run: as it came)
                pad.buttons = CoopRoguePickUi::OnPad(pad.buttons, s, SteadyMs());
                pad.buttons = CoopDungeonCardGame::OnPad(pad.buttons, s, SteadyMs(), CoopPauseTab::GameMenuUp());
                pad.buttons = CoopRaceClockGame::OnPad(pad.buttons, s, SteadyMs(), CoopPauseTab::GameMenuUp());
                const bool card_open = CoopRogueLevels::PageOpen() || CoopDungeonCardGame::PageOpen() ||
                                       CoopRaceClockGame::PageOpen();
                CoopPadClaims::SetCardOpen(card_open);   // (its presses never reach the swap strip)
                // The "Look there" ping (coop_ping_game.h): ZL and the other stick's press.
                pad.buttons = CoopPing::OnPad(pad.buttons, CoopPauseTab::GameMenuUp() || card_open);
                pad.buttons = CoopEnemyFormsGame::OnPad(pad.buttons, s, SteadyMs());
                pad.buttons = CoopLiftPlayerGame::DoorPad(pad.buttons, CoopPauseTab::kPadA,  // carry-doors-2
                                                          CoopPauseTab::GameMenuUp() || card_open);
                return CoopDpad::OnPad(pad.buttons, SteadyMs());   // (the D-pad's own slots: last, on what is Link's)
            });
        // (a test's view, LICHII_COOP_TEST_STATE: the last pad that came with buttons, and what the game got of it)
        if (came != 0) CoopHookshot::g_test_pad_came = came, CoopHookshot::g_test_pad_got = got;
        return got;
    } catch (...) {
        for (int i = 0; i < 4; ++i) {
            stick[i] = was[i];
        }
        return came;
    }
}
COOP_HOOKSHOT_EXPORT int hos_coop_draw_wanted(void) {
    static CoopBoundary::Site site{"hos_coop_draw_wanted"};
    CoopFrameTop::Timed timed("draw-wanted", -1);  // fix-event-start-stutter-283-0141
    return CoopExportGuard::Guard(site, static_cast<int>(0), [&]() -> int {
        return g_on && (CoopDraw::Wanted(CoopHookshot::DrawScene()) || CoopModsRuntime::OverlayWanted())
                   ? 1
                   : 0;
    });
}
COOP_HOOKSHOT_EXPORT void hos_coop_draw(const HosCoopDraw* d) {
    static CoopBoundary::Site site{"hos_coop_draw"};
    CoopFrameTop::Timed timed("draw", -1);  // fix-event-start-stutter-283-0141
    CoopExportGuard::Guard(site, [&] {
        if (g_on && d != nullptr) {
            static std::atomic<bool> said{false};
            if (!said.exchange(true)) {
                LOG_INFO(Core, "coop: drawing over Hookshot's picture: chat lines, name tags ({}x{}); plain look: "
                         "this Hookshot has no hos_coop_draw2 (build it again with our patch for the game look)",
                         static_cast<int>(d->width), static_cast<int>(d->height));
            }
            CoopHookshot::NoGameLook();
            CoopHookshot::NoteDrawn(*d);
            // An older Hookshot's table ends at text_width: the rest stays empty.
            HosCoopDraw t{};
            t.width = d->width;
            t.height = d->height;
            t.user = d->user;
            t.rect = d->rect;
            t.circle = d->circle;
            t.triangle = d->triangle;
            t.text = d->text;
            t.text_width = d->text_width;
            CoopDraw::Draw(t, CoopHookshot::DrawScene());
            CoopModsRuntime::Overlay(t);
        }
    });
}
// The game's camera for the name tags (hos_coop_draw.h), on the thread that records Hookshot's draws: published as
// the emulator's renderer does (lichii/hook/coop_camera_track.h), the largest scene target of a frame. The game's
// clip y runs up, as on the emulator ("clip y up"); LICHII_COOP_CAMERA_FLIP_Y turns the markers over if not.
COOP_HOOKSHOT_EXPORT int hos_coop_camera_wanted(uint64_t frame, float width, float height) {
    static CoopBoundary::Site site{"hos_coop_camera_wanted"};
    CoopFrameTop::Timed timed("camera-wanted", -1);  // fix-event-start-stutter-283-0141
    return CoopExportGuard::Guard(site, static_cast<int>(0), [&]() -> int {
        return g_on && CoopCamera::Wanted() && CoopCamera::Better(frame, width, height) ? 1 : 0;
    });
}
COOP_HOOKSHOT_EXPORT void hos_coop_camera(uint64_t frame, const float* block, float width, float height) {
    static CoopBoundary::Site site{"hos_coop_camera"};
    CoopFrameTop::Timed timed("camera", -1);  // fix-event-start-stutter-283-0141
    CoopExportGuard::Guard(site, [&] {
        if (!g_on || !CoopHookshot::CameraBlockOk(block, width, height)) {
            return;
        }
        static std::atomic<bool> said{false};
        if (!said.exchange(true)) {
            LOG_INFO(Core, "coop: Hookshot hands co-op the game's camera ({}x{} scene): name tags on",
                     static_cast<int>(width), static_cast<int>(height));
        }
        CoopCamera::Publish(frame, block + CoopHookshot::kCameraMatrix, width, height, false);
    });
}
// hos_coop_draw3 and hos_coop_draw2 (hos_coop_draw.h): the scene in the game look.
static void DrawGameLook(const HosCoopDraw& d) {
    static std::atomic<bool> said{false};
    if (!said.exchange(true)) {
        LOG_INFO(Core, "coop: drawing over Hookshot's picture: chat lines, name tags ({}x{}){}", static_cast<int>(d.width),
                 static_cast<int>(d.height), d.draw_image_turned ? "" : "; no turned pictures (hos_coop_draw2)");
    }
    CoopHookshot::DrawWithLook(d);
    CoopModsRuntime::Overlay(d);
}
COOP_HOOKSHOT_EXPORT void hos_coop_draw3(const HosCoopDraw* d) {
    static CoopBoundary::Site site{"hos_coop_draw3"};
    CoopFrameTop::Timed timed("draw3", -1);  // fix-event-start-stutter-283-0141
    CoopExportGuard::Guard(site, [&] {
        if (g_on && d != nullptr) {
            DrawGameLook(*d);
        }
    });
}
// A Hookshot from before draw_image_turned calls this one: its table ends at draw_image (the rest left empty here;
// the maps then show names only).
COOP_HOOKSHOT_EXPORT void hos_coop_draw2(const HosCoopDraw* d) {
    static CoopBoundary::Site site{"hos_coop_draw2"};
    CoopFrameTop::Timed timed("draw2", -1);  // fix-event-start-stutter-283-0141
    CoopExportGuard::Guard(site, [&] {
        if (g_on && d != nullptr) {
            HosCoopDraw t{};
            t.width = d->width;
            t.height = d->height;
            t.user = d->user;
            t.rect = d->rect;
            t.circle = d->circle;
            t.triangle = d->triangle;
            t.text = d->text;
            t.text_width = d->text_width;
            t.font = d->font;
            t.use_font = d->use_font;
            t.image = d->image;
            t.draw_image = d->draw_image;
            DrawGameLook(t);
        }
    });
}
}

namespace CoopHookshot {

std::uint8_t TalkMarks(std::uint8_t number, bool self, std::uint8_t status, std::uint8_t host_mutes,
                       std::uint8_t own_mutes) {
    static std::mutex mutex;
    static CoopTalkMarks::Players players;
    namespace mute = coop::protocol::lobby_mute;
    const bool voice_on = CoopVoice::Available() && CoopVoice::Get().mode != coop::voice::Mode::off;
    CoopTalkMarks::In in;
    in.voice_on = voice_on;
    in.speaking = voice_on && (self ? CoopVoice::Talking() : CoopVoice::Speaking(number));
    in.voice_muted = self ? (CoopVoice::Get().muted || (host_mutes & mute::voice) != 0)
                          : ((host_mutes | own_mutes) & mute::voice) != 0;
    in.typing = !self && (status & coop::protocol::status::typing) != 0;   // (ours is the banner's typed line)
    in.chat_muted = ((host_mutes | (self ? 0 : own_mutes)) & mute::chat) != 0;
    const auto now = static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now().time_since_epoch())
            .count());
    std::lock_guard lock(mutex);
    return players.Step(number, in, now);
}

std::string TalkSuffix(std::uint8_t marks, const std::string& talking_word, const std::string& muted_word) {
    // The pack's list, read once (coop_puppet.json "talk_marks", tools/puppet_pack/talk_marks.py).
    static const std::uint8_t font = [] {
        std::uint8_t f = 0;
        for (const auto& text : CoopPuppetConfig::PackManifestTexts()) f |= CoopTalkMarks::PackMarks(text);
        LOG_INFO(Core, "coop: talk marks from the game's font: typing {} talking {} muted {}",
                 (f & CoopTalkMarks::kTyping) != 0, (f & CoopTalkMarks::kTalking) != 0, (f & CoopTalkMarks::kMuted) != 0);
        return f;
    }();
    return CoopTalkMarks::Suffix(marks, font, {talking_word, muted_word, ""});
}

}  // namespace CoopHookshot

namespace CoopHookshot {
// (port-g7: f1-event C3-1 as a bridge test; B #137: any host key) The play-test bridge's `key`: the steps of the
// window's own entry (KeyPress, as hos_coop_key runs them for Longshot's WM_KEYDOWN: ls32-src/host/display.c, a key
// co-op takes never reaches Longshot), so what it does and logs is a real key press's (F1's route, F6's Players, the
// chat key). Not hos_coop_key itself: that marks its thread as SDL's on Linux, and this is the bridge's thread.
bool BridgeKey(std::uint32_t vk) {
    static CoopBoundary::Site site{"bridge_key"};
    const bool taken =
        CoopExportGuard::Guard(site, static_cast<int>(0), [&]() -> int { return KeyPress(vk, false); }) != 0;
    // Row 356 (rc8 15-typing-box-join: T, then "typing" showed "you: yping_"): a real letter or digit press is
    // followed by its character (Windows' TranslateMessage makes WM_CHAR from the WM_KEYDOWN even when co-op took it;
    // SDL sends its text event), and the chat box drops the opening key's own character (CoopChatBox::Box::Char).
    // The bridge sent the press alone, so that drop waited and ate the first typed 't'. Its character as the window
    // gets it (no Shift: lower case).
    if (const std::uint32_t ch = CoopChatBox::KeyChar(vk); ch != 0) {
        static CoopBoundary::Site char_site{"bridge_key_char"};
        CoopExportGuard::Guard(char_site, static_cast<int>(0), [&]() -> int { return TypeChar(ch) ? 1 : 0; });
    }
    return taken;
}
std::size_t BridgeChars(std::string_view text) {
    static CoopBoundary::Site site{"bridge_chars"};
    std::size_t taken = 0;
    for (const char ch : text) {
        const auto byte = static_cast<std::uint32_t>(static_cast<unsigned char>(ch));
        taken += CoopExportGuard::Guard(site, static_cast<int>(0), [&]() -> int { return TypeChar(byte) ? 1 : 0; });
    }
    return taken;
}
}  // namespace CoopHookshot

namespace {
// tag-hud-0130: NativeTags (above CoopHookshot) asks for the chat's panels; they live with NativeStep's state.
std::vector<CoopNativeTags::Box> ChatBoxes(void* ctx) { return CoopHookshot::ChatBoxesNow(ctx); }
}  // namespace
