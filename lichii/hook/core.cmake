# Included by the patched src/core/CMakeLists.txt when LICHII_COOP is on.
# Adds the co-op hook to the emulator's core library. Changing what the hook
# builds needs no new patch.
set(_coop_hook "${LICHII_COOP_DIR}/lichii/hook")
target_sources(core PRIVATE
    "${_coop_hook}/coop_boss.cpp"
    "${_coop_hook}/coop_boss_beaten.cpp"
    "${_coop_hook}/coop_boss_game.cpp"
    "${_coop_hook}/coop_boss_native.cpp"
    "${_coop_hook}/coop_brain_state.cpp"
    "${_coop_hook}/coop_boss_orders.cpp"
    "${_coop_hook}/coop_boss_shooter.cpp"
    "${_coop_hook}/coop_boss_shooter_table.cpp"
    "${_coop_hook}/coop_shooter_probe.cpp"
    "${_coop_hook}/coop_stance_probe.cpp"
    "${_coop_hook}/coop_boss_shots.cpp"
    "${_coop_hook}/coop_boss_scenes.cpp"
    "${_coop_hook}/coop_boss_door.cpp"
    "${_coop_hook}/coop_boss_watch.cpp"
    "${_coop_hook}/coop_teleport.cpp"
    "${_coop_hook}/coop_teleport_game.cpp"
    "${_coop_hook}/coop_emote.cpp"
    "${_coop_hook}/coop_emote_body.cpp"
    "${_coop_hook}/coop_emote_game.cpp"
    "${_coop_hook}/coop_hallway.cpp"
    "${_coop_hook}/coop_hallway_game.cpp"
    "${_coop_hook}/coop_pivot.cpp"
    "${_coop_hook}/coop_pvp.cpp"
    "${_coop_hook}/coop_party_wait.cpp"
    "${_coop_hook}/coop_party_wait_game.cpp"
    "${_coop_hook}/coop_dbno.cpp"
    "${_coop_hook}/coop_dbno_game.cpp"
    "${_coop_hook}/coop_dbno_body.cpp"
    "${_coop_hook}/coop_carried_pose.cpp"
    "${_coop_hook}/coop_enemy_forms.cpp"
    "${_coop_hook}/coop_form_drive.cpp"
    "${_coop_hook}/coop_enemy_forms_game.cpp"
    "${_coop_hook}/coop_own_record.cpp"
    "${_coop_hook}/coop_enemy_forms_unlock.cpp"
    "${_coop_hook}/coop_form_unlock_notice.cpp"
    "${_coop_hook}/coop_kill_gate.cpp"
    "${_coop_hook}/coop_enemy_forms_ui.cpp"
    "${_coop_hook}/coop_form_copies.cpp"
    "${_coop_hook}/coop_form_copies_game.cpp"
    "${_coop_hook}/coop_heroes_villains_game.cpp"
    "${_coop_hook}/coop_hv_probe.cpp"
    "${_coop_hook}/coop_hv_spirit_game.cpp"
    "${_coop_hook}/coop_form_anchor.cpp"
    "${_coop_hook}/coop_form_camera.cpp"
    "${_coop_hook}/coop_pvp_game.cpp"
    "${_coop_hook}/coop_lift_player_game.cpp"
    "${_coop_hook}/coop_lift_prompt.cpp"
    "${_coop_hook}/coop_native_guard.cpp"
    "${_coop_hook}/coop_native_player_game.cpp"
    "${_coop_hook}/coop_pvp_native_game.cpp"
    "${_coop_hook}/coop_pvp_stun_game.cpp"
    "${_coop_hook}/coop_form_scream_game.cpp"
    "${_coop_hook}/coop_form_swap_effect.cpp"
    "${_coop_hook}/coop_lobby.cpp"
    "${_coop_hook}/coop_lobby_game.cpp"
    "${_coop_hook}/coop_mod_share.cpp"
    "${_coop_hook}/coop_mod_data.cpp"
    "${_coop_hook}/coop_gold_mode.cpp"
    "${_coop_hook}/coop_race_mode.cpp"
    "${_coop_hook}/coop_switch_stand_mode.cpp"
    "${_coop_hook}/coop_pause_world_mode.cpp"
    "${_coop_hook}/coop_pickup_share.cpp"
    "${_coop_hook}/coop_hv_mode.cpp"
    "${_coop_hook}/coop_hv_side.cpp"
    "${_coop_hook}/coop_hv_spirit.cpp"
    "${_coop_hook}/coop_hv_side_game.cpp"
    "${_coop_hook}/coop_hv_setup.cpp"
    "${_coop_hook}/coop_hv_setup_game.cpp"
    "${_coop_hook}/coop_hv_place.cpp"
    "${_coop_hook}/coop_hv_place_game.cpp"
    "${_coop_hook}/coop_name_privacy.cpp"
    "${_coop_hook}/coop_scene_probe.cpp"
    "${_coop_hook}/coop_callers.cpp"
    "${_coop_hook}/coop_camera.cpp"
    "${_coop_hook}/coop_cheat_give.cpp"
    "${_coop_hook}/coop_cheat_items.cpp"
    "${_coop_hook}/coop_cheats.cpp"
    "${_coop_hook}/coop_link_life.cpp"
    "${_coop_hook}/coop_difficulty.cpp"
    "${_coop_hook}/coop_difficulty_game.cpp"
    "${_coop_hook}/coop_rogue_effects.cpp"
    "${_coop_hook}/coop_rogue_effects_game.cpp"
    "${_coop_hook}/coop_rogue_spawn.cpp"
    "${_coop_hook}/coop_rogue_director.cpp"
    "${_coop_hook}/coop_rogue_arena.cpp"
    "${_coop_hook}/coop_rogue_waves.cpp"
    "${_coop_hook}/coop_rogue_effects_link.cpp"
    "${_coop_hook}/coop_rogue_effects_link_game.cpp"
    "${_coop_hook}/coop_ngplus.cpp"
    "${_coop_hook}/coop_ngplus_rules.cpp"
    "${_coop_hook}/coop_drops.cpp"
    "${_coop_hook}/coop_chests.cpp"
    "${_coop_hook}/coop_colors.cpp"
    "${_coop_hook}/coop_dungeon.cpp"
    "${_coop_hook}/coop_platforms.cpp"
    "${_coop_hook}/coop_counters.cpp"
    "${_coop_hook}/coop_door_seen.cpp"
    "${_coop_hook}/coop_quest.cpp"
    "${_coop_hook}/coop_story.cpp"
    "${_coop_hook}/coop_quests.cpp"
    "${_coop_hook}/coop_live_events.cpp"
    "${_coop_hook}/coop_live_places.cpp"
    "${_coop_hook}/coop_shared_scenes.cpp"
    "${_coop_hook}/coop_scrubs.cpp"
    "${_coop_hook}/coop_fairy.cpp"
    "${_coop_hook}/coop_navi_probe.cpp"
    "${_coop_hook}/coop_map_refresh.cpp"
    "${_coop_hook}/coop_rooms.cpp"
    "${_coop_hook}/coop_maps.cpp"
    "${_coop_hook}/coop_flags.cpp"
    "${_coop_hook}/coop_pickups.cpp"
    "${_coop_hook}/coop_heart_restore.cpp"
    "${_coop_hook}/coop_hook.cpp"
    "${_coop_hook}/coop_local_game.cpp"
    "${_coop_hook}/coop_local_net.cpp"
    "${_coop_hook}/coop_hud.cpp"
    "${_coop_hook}/coop_objects.cpp"
    "${_coop_hook}/coop_objects_sync.cpp"
    "${_coop_hook}/coop_npc_anim.cpp"
    "${_coop_hook}/coop_pose.cpp"
    "${_coop_hook}/coop_save.cpp"
    "${_coop_hook}/coop_rogue_kit.cpp"
    "${_coop_hook}/coop_rogue_run.cpp"
    "${_coop_hook}/coop_rogue_level.cpp"
    "${_coop_hook}/coop_rogue_records.cpp"
    "${_coop_hook}/coop_enemy_shots.cpp"
    "${_coop_hook}/coop_shot_reflect.cpp"
    "${_coop_hook}/coop_projectiles.cpp"
    "${_coop_hook}/coop_puppet.cpp"
    "${_coop_hook}/coop_puppet_config.cpp"
    "${_coop_hook}/coop_ride.cpp"
    "${_coop_hook}/coop_horse_hit.cpp"
    "${_coop_hook}/coop_settings.cpp"
    "${_coop_hook}/coop_spawn.cpp"
    "${_coop_hook}/coop_svc.cpp"
    "${_coop_hook}/coop_world.cpp"
    "${_coop_hook}/coop_logic_probe.cpp"
    "${_coop_hook}/coop_move_probe.cpp"
    "${_coop_hook}/coop_move_state.cpp"
    "${_coop_hook}/coop_lift_ride.cpp"
    "${_coop_hook}/coop_room_objects.cpp"
    "${_coop_hook}/coop_switch_share.cpp"
    "${_coop_hook}/coop_eye_switch.cpp"
    "${_coop_hook}/coop_event_result.cpp"
    "${_coop_hook}/coop_ocarina.cpp"
    "${_coop_hook}/coop_ocarina_sound.cpp"
    "${_coop_hook}/coop_char_colours.cpp"
    "${_coop_hook}/coop_native_look.cpp"
    "${_coop_hook}/coop_gear_params.cpp"
    "${_coop_hook}/coop_look_share.cpp"
    "${_coop_hook}/coop_voice.cpp"
    "${_coop_hook}/coop_puppet_sound.cpp"
    "${_coop_hook}/coop_link_sound.cpp"
    "${_coop_hook}/coop_puppet_flame.cpp"
    "${_coop_hook}/coop_testinput.cpp"
    "${_coop_hook}/coop_time.cpp"
    "${_coop_hook}/coop_time_sync.cpp"
)
# Public, so video_core (which links core) sees them: the patched
# vk_rasterizer.cpp includes coop_camera_track.h under LICHII_COOP.
target_include_directories(core PUBLIC "${_coop_hook}")
target_compile_definitions(core PUBLIC LICHII_COOP)
# Row 342's enemy forms (coop_enemy_forms.h kBuilt): OFF = out of 0.13.0; -DCOOP_ENEMY_FORMS_BUILT=ON for the redo's
# test builds (hookshot/CMakeLists.txt has the same option). PUBLIC: every target that includes the header sees one value.
option(COOP_ENEMY_FORMS_BUILT "Build row 342's enemy forms in (owner 2026-12-03: ON for 0.13.2)" ON)
if(COOP_ENEMY_FORMS_BUILT)
  target_compile_definitions(core PUBLIC COOP_ENEMY_FORMS_BUILT=1)
endif()
target_link_libraries(core PRIVATE coop coop_net coop_host coop_presence coop_overlay coop_voice)
# Which co-op version is built in, for the log ("coop: build ..."): coop/version.hpp version_text(), library
# coop_version (git describe on every build, cmake/coop_version.cmake; a cached configure-time string made 0.11.3
# say v0.11.2-18-gab129f5b).
target_link_libraries(core PRIVATE coop_version)
# GCC and Clang (the Linux build, issue 127): Fritchii's src/CMakeLists.txt makes -Wall,
# -Wextra, -Wmissing-declarations, -Wshadow and -Wunused errors for everything in core. The
# hook is built with MSVC on Windows, which never sees them, so here they stay warnings for
# the hook's own files (they still show in the build log). Fritchii's code is unchanged.
if(NOT MSVC)
    # The hook's own files: those under _coop_hook (a plain prefix test, so a path with
    # regex characters such as + or ( still matches).
    get_target_property(_coop_all_sources core SOURCES)
    set(_coop_core_sources "")
    foreach(_coop_src IN LISTS _coop_all_sources)
        string(FIND "${_coop_src}" "${_coop_hook}/" _coop_at)
        if(_coop_at EQUAL 0)
            list(APPEND _coop_core_sources "${_coop_src}")
        endif()
    endforeach()
    set_property(SOURCE ${_coop_core_sources} APPEND PROPERTY COMPILE_OPTIONS
        -Wno-error=all -Wno-error=extra -Wno-error=missing-declarations -Wno-error=shadow
        -Wno-error=unused -Wno-error=range-loop-construct
        $<$<CXX_COMPILER_ID:GNU>:-Wno-error=maybe-uninitialized>)
endif()
