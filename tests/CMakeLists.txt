# A ';' in a doctest name splits the name for ctest: doctest_discover_tests
# then registers a test that runs nothing. Refuse such names at configure time.
file(GLOB_RECURSE coop_test_sources CONFIGURE_DEPENDS
     "${CMAKE_CURRENT_SOURCE_DIR}/*.cpp" "${CMAKE_CURRENT_SOURCE_DIR}/*.hpp"
     "${CMAKE_CURRENT_SOURCE_DIR}/*.h")
foreach(source IN LISTS coop_test_sources)
  # (TEST_CASE_FIXTURE's name is its second argument; tools/check_content.py refuses the same names at commit time.)
  file(STRINGS "${source}" bad_names REGEX "((TEST_CASE|SUBCASE|SCENARIO|TEST_CASE_TEMPLATE)[(]|TEST_CASE_FIXTURE[(][^,]*,[ ]*)\"[^\"]*;[^\"]*\"")
  if(bad_names)
    message(FATAL_ERROR "A test name in ${source} has a ';' (ctest would run nothing for it): ${bad_names}")
  endif()
endforeach()

# MSVC compiles the test programs without the optimizer (ci-windows-header-heavy-build-time-0152): on test files /O2 took
# 3 to 7 times the CPU of /Od (objects_test.cpp 245 s against 36 s), and a merge that changes a wide header compiles
# hundreds of them. Only C++ compiled for targets made in this folder and tests/server changes. hookshot_coop, the server
# and the co-op libraries keep /O2, also where the tests link their objects (coop_tests_shared_names, below), so the
# tests still run the optimized code of those. The files the tests compile themselves (coop_tests_per_build_files, below)
# run optimized only on Linux (gcc and clang Release). Undo: -DCOOP_TESTS_OPTIMIZE=ON.
option(COOP_TESTS_OPTIMIZE "Compile the test programs with the build type's optimizer flags on MSVC, too" OFF)
if(MSVC AND NOT COOP_TESTS_OPTIMIZE)
  # (this folder's copy of the variables; replaced, not appended: cl warns D9025 for /O2 and /Od together)
  foreach(config IN ITEMS RELEASE RELWITHDEBINFO MINSIZEREL)
    string(REGEX REPLACE "[/-]O[12]" "/Od" CMAKE_CXX_FLAGS_${config} "${CMAKE_CXX_FLAGS_${config}}")
    string(REGEX REPLACE " *[/-]Ob[0-3]" "" CMAKE_CXX_FLAGS_${config} "${CMAKE_CXX_FLAGS_${config}}")
  endforeach()
endif()

# One ctest test per doctest case (doctest_discover_tests) runs a CMake script after every relink of a test program
# that lists every case (21 s of the 26 s step) and starts the program once per case. OFF (tools/dev/dev-build.ps1,
# build-seconds bs-1): one ctest test per program, labelled doctest_program; tools/dev/run_tests.py runs those in
# shards balanced by case time. CI keeps ON. Undo: -DCOOP_CTEST_DISCOVER=ON (dev-build: COOP_CTEST_DISCOVER=1).
option(COOP_CTEST_DISCOVER "One ctest test per doctest case (OFF: one per program, label doctest_program)" ON)
function(coop_add_doctests target)
  if(COOP_CTEST_DISCOVER)
    doctest_discover_tests(${target})
  else()
    add_test(NAME ${target} COMMAND ${target} WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")
    set_tests_properties(${target} PROPERTIES LABELS doctest_program)
  endif()
endfunction()

add_executable(coop_tests
  main.cpp
  smoke_test.cpp
  protocol/codec_test.cpp
  protocol/fuzz_test.cpp
  protocol/join_password_test.cpp
  protocol/mod_world_test.cpp
  protocol/official_mark_test.cpp
  protocol/player_id_test.cpp
  protocol/race_test.cpp
  protocol/spawn_guard_test.cpp
  protocol/scene_world_test.cpp
  protocol/traffic_crypto_test.cpp
  net/clock_test.cpp
  net/client_test.cpp
  net/link_end_test.cpp
  net/pc_id_test.cpp
  net/small_path_test.cpp
  net/lag_path_test.cpp
  net/order_loopback_test.cpp
  net/clock_watch_test.cpp
  net/encrypt_loopback_test.cpp
  net/steam_ways_loopback_test.cpp
  net/late_round_test.cpp
  net/resend_wait_test.cpp
  net/lanes_test.cpp
  net/peer_links_test.cpp
  net/path_pair_test.cpp
  net/sync_switches_test.cpp
  presence/presence_test.cpp
  presence/show_delay_test.cpp
  presence/blend_test.cpp
  voice/jitter_test.cpp
  voice/gate_test.cpp
  voice/spatial_test.cpp
  voice/engine_test.cpp
  voice/echo_baseline_test.cpp
  voice/echo_test.cpp
  host/reader_test.cpp
  host/sampler_test.cpp
  host/mirror_shield_test.cpp
  host/as_vars_test.cpp
  host/flags_test.cpp
  host/flag_digest_test.cpp
  host/flag_watcher_test.cpp
  host/key_door_twice_test.cpp
  host/game_flags_test.cpp
  host/flag_events_test.cpp
  host/flag_census_test.cpp
  host/game_items_test.cpp
  host/key_item_tally_test.cpp
  host/lent_keys_test.cpp
  host/map_drop_log_test.cpp
  host/notify_test.cpp
  host/one_way_keeper_test.cpp
  host/progress_drops_test.cpp
  host/save_transfer_test.cpp
  host/own_values_test.cpp
  host/session_test.cpp
  host/scene_test.cpp
  host/event_owner_test.cpp
  overlay/overlay_test.cpp
  overlay/map_icons_test.cpp
  lichii/camera_test.cpp
  lichii/settings_test.cpp
  lichii/puppet_test.cpp
  lichii/puppet_standin_test.cpp
  lichii/elink_heap_test.cpp
  lichii/puppet_config_test.cpp
  lichii/skins_test.cpp
  lichii/manifest_cache_test.cpp
  lichii/background_scan_test.cpp
  lichii/player_input_test.cpp
  lichii/aim_stick_test.cpp
  lichii/native_guard_test.cpp
  lichii/cloth_test.cpp
  lichii/callers_test.cpp
  lichii/time_stamper_test.cpp
  lichii/hit_replay_test.cpp
  lichii/fairy_test.cpp
  lichii/navi_state_test.cpp
  lichii/navi_override_test.cpp
  lichii/navi_pos_test.cpp
  lichii/owner_fix_revert_proof_test.cpp
  lichii/navi_probe_test.cpp
  lichii/map_refresh_test.cpp
  lichii/life_gauge_test.cpp
  lichii/magic_record_test.cpp
  lichii/rooms_test.cpp
  lichii/objects_test.cpp
  lichii/made_diff_test.cpp
  lichii/objects_world_test.cpp
  lichii/strike_test.cpp
  lichii/bomb_share_test.cpp
  lichii/lift_player_test.cpp
  lichii/lift_probe_test.cpp
  lichii/drop_probe_test.cpp
  lichii/native_input_test.cpp
  lichii/native_keep_test.cpp
  lichii/show_delay_test.cpp
  lichii/shown_queue_test.cpp
  lichii/smooth_stats_test.cpp
  lichii/boss_smooth_test.cpp
  lichii/npc_anim_test.cpp
  lichii/spawn_test.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../lichii/hook/coop_spawn.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../lichii/hook/coop_shot_reflect.cpp
  lichii/ride_test.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../lichii/hook/coop_ride.cpp
  lichii/horse_hit_test.cpp
  lichii/projectiles_test.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../lichii/hook/coop_projectiles.cpp
  lichii/shot_reflect_test.cpp
  lichii/enemy_base_test.cpp
  lichii/enemy_set_test.cpp
  lichii/enemy_shots_test.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../lichii/hook/coop_enemy_shots.cpp
  lichii/drops_test.cpp
  lichii/guard_test.cpp
  lichii/event_refused_test.cpp
  lichii/boundary_test.cpp
  lichii/event_member_test.cpp
  lichii/gs_item_test.cpp
  lichii/snap_test.cpp
  lichii/child_probe_test.cpp
  lichii/spawn_guard_tables_test.cpp
  lichii/puppet_body_test.cpp
  lichii/follow_test.cpp
  lichii/rejoin_ease_test.cpp
  lichii/hit_window_test.cpp
  lichii/own_hit_test.cpp
  lichii/scrub_talk_test.cpp
  lichii/scrub_sale_test.cpp
  lichii/shop_sale_test.cpp
  lichii/chests_test.cpp
  lichii/bean_spots_test.cpp
  lichii/item_once_test.cpp
  lichii/colors_test.cpp
  lichii/status_test.cpp
  lichii/form_freeze_test.cpp
  lichii/dungeon_test.cpp
  lichii/platforms_test.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../lichii/hook/coop_platforms.cpp
  lichii/counters_test.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../lichii/hook/coop_counters.cpp
  lichii/door_seen_test.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../lichii/hook/coop_door_seen.cpp
  lichii/actor_events_test.cpp
  lichii/mem_probe_test.cpp
  lichii/body_count_test.cpp
  lichii/quest_test.cpp
  lichii/story_test.cpp
  lichii/carpenters_test.cpp
  lichii/quests_test.cpp
  lichii/pose_test.cpp
  lichii/local_test.cpp
  lichii/local_game_test.cpp
  lichii/local_view_test.cpp
  lichii/solo_view_test.cpp
  lichii/session_gate_test.cpp
  lichii/own_file_test.cpp
  lichii/title_screen_test.cpp
  lichii/session_end_test.cpp
  lichii/world_test.cpp
  lichii/ocarina_test.cpp
  lichii/as_vars_test.cpp
  lichii/ocarina_sound_test.cpp
  lichii/look_share_test.cpp
  lichii/link_sound_test.cpp
  lichii/pickups_test.cpp
  lichii/testinput_test.cpp
  lichii/time_test.cpp
  lichii/every_test.cpp
  lichii/frame_top_test.cpp
  lichii/freeze_watch_test.cpp
  lichii/seen_test.cpp
  lichii/digest_test.cpp
  lichii/log_quiet_test.cpp
  lichii/hud_test.cpp
  lichii/fresh_test.cpp
  lichii/game_build_test.cpp
  lichii/game_scan_test.cpp
  lichii/boss_test.cpp
  lichii/boss_beaten_test.cpp
  lichii/core_switches_test.cpp
  lichii/boss_native_test.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../lichii/hook/coop_boss_native.cpp
  lichii/painting_ride_test.cpp
  lichii/copy_delay_test.cpp
  lichii/copy_awake_test.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../lichii/hook/coop_copy_awake.cpp
  lichii/copy_look_test.cpp
  lichii/xlink_feed_test.cpp
  lichii/enemy_forms_test.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../lichii/hook/coop_enemy_forms.cpp
  lichii/enemy_forms_unlock_test.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../lichii/hook/coop_enemy_forms_unlock.cpp
  lichii/form_unlock_notice_test.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../lichii/hook/coop_form_unlock_notice.cpp
  lichii/kill_gate_test.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../lichii/hook/coop_kill_gate.cpp
  lichii/enemy_forms_ui_test.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../lichii/hook/coop_enemy_forms_ui.cpp
  lichii/form_copies_test.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../lichii/hook/coop_form_copies.cpp
  lichii/mirror_bodies_test.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../lichii/hook/coop_mirror_bodies.cpp
  lichii/form_grab_test.cpp
  lichii/spectate_view_test.cpp
  lichii/dpad_slots_test.cpp
  lichii/hold_view_test.cpp
  lichii/form_camera_test.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../lichii/hook/coop_form_camera.cpp
  lichii/form_drive_test.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../lichii/hook/coop_form_drive.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../lichii/hook/coop_boss_shots.cpp
  lichii/form_anchor_test.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../lichii/hook/coop_form_anchor.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../lichii/hook/coop_enemy_forms.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../lichii/hook/coop_char_colours.cpp
  lichii/boss_orders_test.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../lichii/hook/coop_boss_orders.cpp
  lichii/brain_state_test.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../lichii/hook/coop_brain_state.cpp
  lichii/boss_shooter_table_test.cpp
  lichii/boss_fights_test.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../lichii/hook/coop_boss_fights.cpp
  lichii/shield_shots_test.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../lichii/hook/coop_shield_shots.cpp
  lichii/boss_down_test.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../lichii/hook/coop_boss_down.cpp
  lichii/boss_tail_test.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../lichii/hook/coop_boss_tail.cpp
  lichii/boss_group_test.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../lichii/hook/coop_boss_group.cpp
  lichii/boss_sisters_hold_test.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../lichii/hook/coop_boss_sisters_hold.cpp
  lichii/boss_rally_test.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../lichii/hook/coop_boss_rally.cpp
  lichii/boss_shooter_test.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../lichii/hook/coop_boss_shooter.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../lichii/hook/coop_boss_shooter_table.cpp
  lichii/shooter_probe_test.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../lichii/hook/coop_shooter_probe.cpp
  lichii/stance_test.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../lichii/hook/coop_stance.cpp
  lichii/boss_scenes_test.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../lichii/hook/coop_boss_scenes.cpp
  lichii/end_stage_test.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../lichii/hook/coop_end_stage.cpp
  lichii/boss_door_test.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../lichii/hook/coop_boss_door.cpp
  lichii/boss_watch_test.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../lichii/hook/coop_boss_watch.cpp
  lichii/boss_aim_test.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../lichii/hook/coop_boss_aim.cpp
  lichii/boss_fields_test.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../lichii/hook/coop_boss_fields.cpp
  lichii/boss_look_test.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../lichii/hook/coop_boss_look.cpp
  lichii/boss_guard_test.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../lichii/hook/coop_boss_guard.cpp
  lichii/boss_ask_test.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../lichii/hook/coop_boss_ask.cpp
  lichii/weak_point_log_test.cpp
  lichii/weak_point_test.cpp
  lichii/rush_end_test.cpp
  lichii/teleport_test.cpp
  lichii/heroes_villains_test.cpp
  lichii/hv_possess_test.cpp
  lichii/held_bodies_test.cpp
  lichii/carry_door_test.cpp
  lichii/hv_malice_test.cpp
  lichii/hv_raise_test.cpp
  lichii/emote_test.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../lichii/hook/coop_emote.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../lichii/hook/coop_emote_body.cpp
  lichii/ping_test.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../lichii/hook/coop_ping.cpp
  lichii/hallway_test.cpp
  lichii/pivot_test.cpp
  lichii/fight_count_test.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../lichii/hook/coop_hallway.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../lichii/hook/coop_pivot.cpp
  lichii/enhance_test.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../lichii/hook/coop_enhance.cpp
  lichii/boss_rings_test.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../lichii/hook/coop_boss_rings.cpp
  lichii/gohma_brood_test.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../lichii/hook/coop_gohma_brood.cpp
  lichii/ganon_final_test.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../lichii/hook/coop_ganon_final.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../lichii/hook/coop_ganon_down_time.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../lichii/hook/coop_ganon_endure.cpp
  lichii/ganon_helpers_test.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../lichii/hook/coop_ganon_helpers.cpp
  lichii/ganon_arms_test.cpp
  lichii/ganon_sword_test.cpp
  lichii/ganon_arrows_test.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../lichii/hook/coop_ganon_arrows.cpp
  lichii/ganon_intro_test.cpp
  lichii/bongo_hands_test.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../lichii/hook/coop_bongo_hands.cpp
  lichii/boss_pieces_test.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../lichii/hook/coop_boss_pieces.cpp
  lichii/wolfos_pack_test.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../lichii/hook/coop_wolfos_pack.cpp
  lichii/friend_frees_test.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../lichii/hook/coop_friend_frees.cpp
  lichii/party_wait_test.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../lichii/hook/coop_party_wait.cpp
  lichii/pvp_test.cpp
  lichii/pvp_native_test.cpp
  lichii/pvp_stun_test.cpp
  lichii/pvp_rewind_test.cpp
  lichii/dbno_test.cpp
  lichii/dungeon_card_test.cpp
  lichii/pad_claims_test.cpp
  lichii/dbno_body_test.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../lichii/hook/coop_dbno_body.cpp
  lichii/dbno_seats_test.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../lichii/hook/coop_dbno_seats.cpp
  lichii/difficulty_test.cpp
  lichii/rogue_arsenal_test.cpp
  lichii/rogue_balance_test.cpp
  lichii/rogue_effects_test.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../lichii/hook/coop_rogue_effects.cpp
  lichii/rogue_effects_link_test.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../lichii/hook/coop_rogue_effects_link.cpp
  lichii/rogue_momentum_test.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../lichii/hook/coop_rogue_momentum.cpp
  lichii/rogue_aura_test.cpp
  lichii/rogue_aura_body_test.cpp
  lichii/rogue_effects_make_test.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../lichii/hook/coop_rogue_effects_make.cpp
  lichii/rogue_combos_test.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../lichii/hook/coop_rogue_combos.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../lichii/hook/coop_rogue_combos_a.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../lichii/hook/coop_rogue_combos_b.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../lichii/hook/coop_rogue_combos_c.cpp
  lichii/rogue_items_test.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../lichii/hook/coop_rogue_items.cpp
  lichii/rogue_items_owner_test.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../lichii/hook/coop_rogue_items_owner.cpp
  lichii/ngplus_test.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../lichii/hook/coop_ngplus_rules.cpp
  lichii/live_events_test.cpp
  lichii/event_keep_test.cpp
  lichii/left_hold_test.cpp
  lichii/presence_gates_test.cpp
  lichii/logic_probe_test.cpp
  lichii/move_probe_test.cpp
  lichii/move_state_test.cpp
  lichii/cct_gate_test.cpp
  lichii/target_hold_test.cpp
  lichii/shared_scenes_test.cpp
  lichii/scene_hold_test.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../lichii/hook/coop_scene_hold.cpp
  lichii/scrubs_test.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../lichii/hook/coop_scrubs.cpp
  lichii/cheat_items_test.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../lichii/hook/coop_cheat_items.cpp
  lichii/cheat_give_test.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../lichii/hook/coop_cheat_give.cpp
  lichii/rogue_kit_test.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../lichii/hook/coop_rogue_kit.cpp
  lichii/rogue_week_test.cpp
  lichii/rogue_run_test.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../lichii/hook/coop_rogue_run.cpp
  lichii/rogue_wire_test.cpp
  lichii/rogue_features_test.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../lichii/hook/coop_rogue_features.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../lichii/hook/coop_rogue_records.cpp
  lichii/rogue_level_test.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../lichii/hook/coop_rogue_level.cpp
  lichii/rogue_feats_test.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../lichii/hook/coop_rogue_feats.cpp
  lichii/rogue_grants_test.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../lichii/hook/coop_rogue_grants.cpp
  lichii/rogue_pick_test.cpp
  lichii/rogue_waves_test.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../lichii/hook/coop_rogue_waves.cpp
  lichii/rogue_elite_test.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../lichii/hook/coop_rogue_elite.cpp
  lichii/story_elite_test.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../lichii/hook/coop_story_elite.cpp
  lichii/rogue_boss_test.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../lichii/hook/coop_rogue_boss.cpp
  lichii/rogue_spawn_test.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../lichii/hook/coop_rogue_spawn.cpp
  lichii/rogue_chest_test.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../lichii/hook/coop_rogue_chest.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../lichii/hook/coop_rogue_chest_lid.cpp
  lichii/rogue_prop_test.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../lichii/hook/coop_rogue_prop.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../lichii/hook/coop_rogue_prop_game.cpp
  lichii/rogue_shrine_test.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../lichii/hook/coop_rogue_shrine.cpp
  lichii/rogue_pots_test.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../lichii/hook/coop_rogue_pots.cpp
  lichii/rogue_director_test.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../lichii/hook/coop_rogue_director.cpp
  lichii/rogue_arena_test.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../lichii/hook/coop_rogue_arena.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../lichii/hook/coop_rogue_records.cpp
  lichii/heart_restore_test.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../lichii/hook/coop_heart_restore.cpp
  # These hook files have no emulator code, so they are tested on their own.
  ${CMAKE_CURRENT_SOURCE_DIR}/../lichii/hook/coop_boss.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../lichii/hook/coop_boss_beaten.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../lichii/hook/coop_callers.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../lichii/hook/coop_camera.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../lichii/hook/coop_drops.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../lichii/hook/coop_chests.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../lichii/hook/coop_colors.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../lichii/hook/coop_dungeon.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../lichii/hook/coop_quest.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../lichii/hook/coop_story.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../lichii/hook/coop_quests.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../lichii/hook/coop_live_events.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../lichii/hook/coop_live_places.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../lichii/hook/coop_local_game.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../lichii/hook/coop_local_net.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../lichii/hook/coop_shared_scenes.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../lichii/hook/coop_fairy.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../lichii/hook/coop_navi_probe.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../lichii/hook/coop_map_refresh.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../lichii/hook/coop_rooms.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../lichii/hook/coop_objects_sync.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../lichii/hook/coop_npc_anim.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../lichii/hook/coop_pose.cpp
  lichii/boss_bones_test.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../lichii/hook/coop_boss_bones.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../lichii/hook/coop_puppet.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../lichii/hook/coop_native_guard.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../lichii/hook/coop_puppet_config.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../lichii/hook/coop_settings.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../lichii/hook/coop_world.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../lichii/hook/coop_logic_probe.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../lichii/hook/coop_move_probe.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../lichii/hook/coop_move_state.cpp
  lichii/lift_ride_test.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../lichii/hook/coop_lift_ride.cpp
  lichii/lift_prompt_test.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../lichii/hook/coop_lift_prompt.cpp
  lichii/room_objects_test.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../lichii/hook/coop_room_objects.cpp
  lichii/switch_share_test.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../lichii/hook/coop_switch_share.cpp
  lichii/torch_flame_test.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../lichii/hook/coop_torch_flame.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../lichii/hook/coop_torch_look.cpp
  lichii/switch_look_test.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../lichii/hook/coop_switch_look.cpp
  lichii/arm_cut_test.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../lichii/hook/coop_arm_cut.cpp
  lichii/obstacle_end_test.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../lichii/hook/coop_obstacle_end.cpp
  lichii/time_block_test.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../lichii/hook/coop_time_block.cpp
  lichii/caller_orders_test.cpp
  lichii/call_note_test.cpp
  lichii/horse_call_test.cpp
  lichii/char_colours_test.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../lichii/hook/coop_char_colours.cpp
  lichii/native_look_test.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../lichii/hook/coop_native_look.cpp
  lichii/gear_params_test.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../lichii/hook/coop_gear_params.cpp
  lichii/charsel_tidy_test.cpp
  lichii/charsel_swap_watch_test.cpp
  lichii/char_slots_test.cpp
  lichii/char_ages_test.cpp
  lichii/eye_switch_test.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../lichii/hook/coop_eye_switch.cpp
  lichii/event_result_test.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../lichii/hook/coop_event_result.cpp
  lichii/ride_start_test.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../lichii/hook/coop_ride_start.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../lichii/hook/coop_ocarina.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../lichii/hook/coop_ocarina_sound.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../lichii/hook/coop_look_share.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../lichii/hook/coop_voice.cpp
  lichii/voice_test.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../lichii/hook/coop_puppet_sound.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../lichii/hook/coop_link_sound.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../lichii/hook/coop_enemy_sound.cpp
  lichii/enemy_sound_test.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../lichii/hook/coop_form_swap_effect.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../lichii/hook/coop_puppet_flame.cpp
  lichii/puppet_flame_test.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../lichii/hook/coop_burn_look.cpp
  lichii/burn_look_test.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../lichii/hook/coop_rogue_fx.cpp
  lichii/rogue_fx_test.cpp
  lichii/weapon_look_test.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../lichii/hook/coop_pickups.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../lichii/hook/coop_testinput.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../lichii/hook/coop_teleport.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../lichii/hook/coop_pvp.cpp
  lichii/lobby_test.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../lichii/hook/coop_lobby.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../lichii/hook/coop_dbno.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../lichii/hook/coop_dungeon_card.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../lichii/hook/coop_difficulty.cpp
  lichii/mod_share_test.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../lichii/hook/coop_mod_share.cpp
  lichii/mod_data_test.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../lichii/hook/coop_mod_data.cpp
  lichii/gold_mode_test.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../lichii/hook/coop_gold_mode.cpp
  lichii/own_record_test.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../lichii/hook/coop_own_record.cpp
  lichii/race_clock_test.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../lichii/hook/coop_race_clock.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../lichii/hook/coop_race_mode.cpp
  lichii/switch_stand_mode_test.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../lichii/hook/coop_switch_stand_mode.cpp
  lichii/pause_world_mode_test.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../lichii/hook/coop_pause_world_mode.cpp
  lichii/pickup_share_test.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../lichii/hook/coop_pickup_share.cpp
  lichii/hv_mode_test.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../lichii/hook/coop_hv_mode.cpp
  lichii/hv_side_test.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../lichii/hook/coop_hv_side.cpp
  lichii/hv_seek_test.cpp
  lichii/hv_setup_test.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../lichii/hook/coop_hv_setup.cpp
  lichii/hv_place_test.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../lichii/hook/coop_hv_place.cpp
  lichii/hv_spirit_test.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../lichii/hook/coop_hv_spirit.cpp
  lichii/pack_notice_test.cpp
  lichii/chat_log_test.cpp
  lichii/name_privacy_test.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../lichii/hook/coop_name_privacy.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../lichii/hook/coop_time_sync.cpp
)
target_include_directories(coop_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../lichii/hook)
# Each message type adds template code (the Message variant's visits) to every test file that uses it, and
# lichii/objects_test.cpp outgrew MSVC's object sections (C1128) with MOD_DATA; the server tests have the same flag.
if(MSVC)
  target_compile_options(coop_tests PRIVATE /bigobj)
endif()
# The Hookshot module and our patch to Hookshot (hookshot/): what can be checked without the game.
target_sources(coop_tests PRIVATE hookshot/module_test.cpp hookshot/draw_test.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../hookshot/src/coop_draw.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../hookshot/src/coop_map_drawn.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../hookshot/src/coop_dbno_draw.cpp
  hookshot/hud_dim_test.cpp
  hookshot/talk_marks_test.cpp
  hookshot/discord_activity_test.cpp
  hookshot/discord_rpc_test.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../hookshot/src/coop_discord_rpc.cpp
  hookshot/skip_title_test.cpp
  hookshot/native_tags_test.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../hookshot/src/coop_native_tags.cpp
  hookshot/map_icons_test.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../hookshot/src/coop_map_icons.cpp
  hookshot/map_shake_test.cpp
  hookshot/mapin_fallback_test.cpp
  hookshot/pause_world_test.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../hookshot/src/coop_pause_world.cpp
  hookshot/joint_log_test.cpp
  hookshot/step_memory_log_test.cpp
  hookshot/scene_heap_log_test.cpp
  hookshot/copies_heap_log_test.cpp
  hookshot/ui_heap_test.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../hookshot/src/coop_ui_heap.cpp
  hookshot/pause_world_module_test.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../hookshot/src/coop_pause_world_module.cpp
  hookshot/copy_ctx_test.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../hookshot/src/coop_copy_ctx.cpp
  hookshot/copy_feel_test.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../hookshot/src/coop_copy_feel.cpp
  hookshot/event_run_test.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../hookshot/src/coop_event_run.cpp
  hookshot/owner_fix_revert_proof_test.cpp
  hookshot/chatbox_test.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../hookshot/src/coop_chatbox.cpp
  hookshot/players_open_test.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../hookshot/src/coop_players_open.cpp
  hookshot/cheats_test.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../hookshot/src/coop_cheats_panel.cpp
  hookshot/png_test.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../hookshot/src/coop_png.cpp
  hookshot/native_ui_test.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../hookshot/src/coop_native_ui.cpp
  hookshot/form_swap_screen_test.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../hookshot/src/coop_form_swap_screen.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../hookshot/src/coop_native_icon.cpp
  hookshot/dpad_hud_test.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../hookshot/src/coop_dpad_hud.cpp
  hookshot/rogue_pick_ui_test.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../hookshot/src/coop_rogue_pick_ui.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../hookshot/src/coop_rogue_screens.cpp
  hookshot/rogue_about_test.cpp
  hookshot/rogue_hud_test.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../hookshot/src/coop_rogue_hud.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../hookshot/src/coop_rogue_result.cpp
  hookshot/card_cover_test.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../hookshot/src/coop_card_cover.cpp
  hookshot/host_sym_test.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../hookshot/src/coop_host_sym.cpp
  hookshot/party_hud_test.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../hookshot/src/coop_party_hud.cpp
  hookshot/enemy_hp_test.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../hookshot/src/coop_enemy_hp.cpp
  hookshot/chat_log_view_test.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../hookshot/src/coop_chat_log.cpp
  hookshot/window_brand_test.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../hookshot/src/coop_window_brand.cpp
  hookshot/local_pace_test.cpp
  hookshot/scene_flow_test.cpp
  hookshot/kit_restart_test.cpp
  hookshot/title_menu_test.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../hookshot/src/coop_title_menu.cpp
  hookshot/pause_menu_test.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../hookshot/src/coop_pause_menu.cpp
  hookshot/chat_commands_test.cpp
  test_temp_test.cpp hookshot/original_test.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../hookshot/src/coop_original.cpp
  hookshot/file_write_test.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../hookshot/src/coop_file_write.cpp
  hookshot/host_menu_test.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../hookshot/src/coop_host_menu.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../hookshot/src/coop_steam_link.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../hookshot/src/coop_steam_way.cpp
  hookshot/input_test.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../hookshot/src/coop_input.cpp
  hookshot/mods_test.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../hookshot/src/coop_mod_json.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../hookshot/src/coop_mod_library.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../hookshot/src/coop_mods.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../hookshot/src/coop_forms_switch.cpp
  hookshot/mod_plugins_test.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../hookshot/src/coop_mod_plugins.cpp
  hookshot/mod_labels_test.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../hookshot/src/coop_mod_labels.cpp
  hookshot/mod_screens_test.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../hookshot/src/coop_mod_screens.cpp
  hookshot/screen_watch_test.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../hookshot/src/coop_screen_watch.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../hookshot/src/coop_mod_guard.cpp
  hookshot/rando_test.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../hookshot/src/coop_rando.cpp
  hookshot/rando_desk_test.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../hookshot/src/coop_rando_desk.cpp
  hookshot/rando_schema_test.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../hookshot/src/coop_rando_schema.cpp
  hookshot/rando_tool_test.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../hookshot/src/coop_rando_tool.cpp
  hookshot/seed_gate_test.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../hookshot/src/coop_seed_gate.cpp
  hookshot/mods_tab_test.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../hookshot/src/coop_mods_tab.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../hookshot/src/coop_mods_rando_editor.cpp
  hookshot/part_fallback_test.cpp
  hookshot/look_test.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../hookshot/src/coop_look.cpp
  hookshot/look_paint_test.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../hookshot/src/coop_look_paint.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../hookshot/src/coop_look_parts.cpp
  hookshot/look_menu_test.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../hookshot/src/coop_look_menu.cpp
  hookshot/snail_custom_test.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../hookshot/src/coop_snail_custom.cpp
  hookshot/menu_state_test.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../hookshot/src/coop_menu_state.cpp
  hookshot/charsel_names_test.cpp
  hookshot/menu_tabs_rule_test.cpp
  hookshot/look_view_test.cpp
  hookshot/look_steer_test.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../hookshot/src/coop_look_view.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../hookshot/src/coop_look_tunic.cpp
  hookshot/texture_override_test.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../hookshot/src/coop_texture.c
  hookshot/camera_turn_rules_test.cpp
  hookshot/lobby_tab_test.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../hookshot/src/coop_lobby_tab.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../hookshot/src/coop_room_list_text.cpp
  hookshot/pause_tab_test.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../hookshot/src/coop_pause_tab.cpp
  hookshot/title_native_test.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../hookshot/src/coop_title_native.cpp
  hookshot/problem_ask_test.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../hookshot/src/coop_problem_ask.cpp
  hookshot/player_report_test.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../hookshot/src/coop_player_report.cpp
  hookshot/report_picture_test.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../hookshot/src/coop_report_picture.cpp
  hookshot/stuck_load_test.cpp
  hookshot/auto_press_test.cpp
  hookshot/navi_glow_test.cpp
  hookshot/game_clock_test.cpp
  hookshot/frame_cost_test.cpp
  hookshot/text_fit_test.cpp
  hookshot/list_pages_test.cpp
  hookshot/tab_layout_test.cpp
  hookshot/chat_history_test.cpp
  hookshot/menu_nav_test.cpp
  hookshot/local_start_test.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../hookshot/src/coop_local_start.cpp
  hookshot/menu_handoff_test.cpp
  hookshot/ui_ipc_test.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../hookshot/src/coop_ui_ipc_codec.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../hookshot/src/coop_ui_ipc_os.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../hookshot/src/coop_ui_restart_os.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../hookshot/src/coop_mods_edits.cpp
  hookshot/profile_mods_test.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../hookshot/src/coop_profile_mods.cpp
  hookshot/mods_v4_test.cpp
  hookshot/start_merge_test.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../hookshot/src/coop_start_merge.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../hookshot/src/coop_start_merge_os.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../hookshot/src/coop_start_merge_module.cpp
  hookshot/match_host_test.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../hookshot/src/coop_match_host.cpp
  hookshot/auto_rejoin_test.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../hookshot/src/coop_auto_rejoin.cpp
  hookshot/session_request_test.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../hookshot/src/coop_session_request.cpp
  hookshot/save_first_test.cpp
  hookshot/save_hold_test.cpp
  hookshot/lan_test.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../hookshot/src/coop_lan.cpp
  hookshot/off_frame_test.cpp
  hookshot/clipboard_jobs_test.cpp
  hookshot/playtest_test.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../hookshot/src/coop_playtest_core.cpp
  hookshot/talk_text_test.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../hookshot/src/coop_talk_text.cpp
  hookshot/browse_test.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../hookshot/src/coop_browse.cpp
  hookshot/longshot_settings_test.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../hookshot/src/coop_longshot_settings.cpp
  hookshot/pad_order_test.cpp
  hookshot/child_env_test.cpp
  hookshot/help_fit_test.cpp
  hookshot/i18n_walk_test.cpp
  hookshot/i18n_test.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../hookshot/src/coop_i18n.cpp)
target_include_directories(coop_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../hookshot/src)
if(NOT WIN32)   # the module's Linux clipboard (wl-copy, xclip, xsel), tried with stand-in tools
  target_sources(coop_tests PRIVATE hookshot/clipboard_posix_test.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../hookshot/src/coop_clipboard_posix.cpp)
  # local co-op started from the game on Linux (design-linux-local-coop phase 4): port, /proc seats, Launch
  target_sources(coop_tests PRIVATE hookshot/local_start_os_test.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../hookshot/src/coop_local_start_os.cpp)
  target_link_libraries(coop_tests PRIVATE ${CMAKE_DL_LIBS})   # (coop_host_sym.cpp's dlsym, as the module's)
endif()
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")   # exit() under the running game: the module's statics stay (report 2416)
  add_executable(exit_statics_test hookshot/exit_statics_test.cpp)
  target_link_libraries(exit_statics_test PRIVATE ${CMAKE_DL_LIBS})
  add_library(exit_statics_module MODULE hookshot/exit_statics_module.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../hookshot/src/coop_no_exit_destructors.cpp)
  add_library(exit_statics_plain MODULE hookshot/exit_statics_module.cpp)   # (without it: the test sees the difference)
  add_test(NAME exit_statics_kept COMMAND exit_statics_test $<TARGET_FILE:exit_statics_module> 0)
  add_test(NAME exit_statics_plain_module COMMAND exit_statics_test $<TARGET_FILE:exit_statics_plain> 1)
endif()
if(WIN32)   # the Squadala window's pipe DACL (coop_ui_ipc_os.cpp)
  target_link_libraries(coop_tests PRIVATE advapi32)
endif()
target_link_libraries(coop_tests PRIVATE coop coop_presence coop_host coop_overlay coop_voice monocypher doctest::doctest coop_warnings)
# echo_test.cpp times the bare Speex filter as the cost test's yardstick.
target_link_libraries(coop_tests PRIVATE speexdsp_aec)
# The session tests run the real server in process.
target_link_libraries(coop_tests PRIVATE coop_server_lib)
coop_add_doctests(coop_tests)

add_subdirectory(server)

# The test tool runs a server and two clients for 3 s and loses nothing.
add_test(NAME coop_test_two_clients COMMAND coop_test --clients 2 --seconds 3 --port 0 --report-every 0)

# The ExeFS module's join (switch/net), built for this PC as the module builds it, joins this build's coop_server at
# the CURRENT kProtocolVersion (net_host.py reads it from messages.hpp): with host options set, as the session's host
# next to a coop_test player (seed gate: its empty MOD_LIST), and one protocol behind (refused, no crash). Player ids
# (design-perma-ban-0144): the module reads HOST_ID and sends no PLAYER_ID (an older game to the host): a host with its
# id and no ban lets it in, a dedicated server keeping a ban refuses it (wrong_coop_version), a listen host keeping a
# ban is asked about it. Fails the day a protocol bump changes HELLO, WELCOME or MOD_LIST without switch/net following. Needs clang and Python (fetches the
# ENet + Monocypher pins of cmake/*.cmake once); left out where either is missing or when cross-compiling.
find_package(Python3 COMPONENTS Interpreter QUIET)
find_program(COOP_EXEFS_CLANG NAMES clang HINTS "$ENV{ProgramFiles}/LLVM/bin")
if(Python3_Interpreter_FOUND AND COOP_EXEFS_CLANG AND NOT CMAKE_CROSSCOMPILING)
  get_filename_component(coop_exefs_llvm "${COOP_EXEFS_CLANG}" DIRECTORY)
  add_test(NAME exefs_join_current_protocol
    COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/../tools/switch_mod/net_host.py"
      --llvm "${coop_exefs_llvm}" --out "${CMAKE_CURRENT_BINARY_DIR}/switch-net-host"
      --server $<TARGET_FILE:coop_server> --client $<TARGET_FILE:coop_test>)
  # Five runs of 10-45 s each after a clang build: ~90 s alone, but once TIMEOUT 300 under load ~42 (integrate-0144-6-2).
  # PROCESSORS 2: ctest -j counts its server + clients; the script prints each case's time, so a timeout names the slow one.
  set_tests_properties(exefs_join_current_protocol PROPERTIES TIMEOUT 600 PROCESSORS 2 LABELS exefs)
endif()

# Where the test data files are (source paths are trimmed out of __FILE__, cmake/trim_paths.cmake). No absolute path
# is compiled in (a compile definition holding one is served from the shared sccache to other worktrees with the first
# worktree's path, tools/dev/dev-build.ps1): coop_test_paths.cpp reads them from this file beside the program.
target_sources(coop_tests PRIVATE coop_test_paths.cpp)
target_include_directories(coop_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
file(GENERATE OUTPUT "$<TARGET_FILE_DIR:coop_tests>/coop_test_paths.txt" CONTENT
  "${CMAKE_CURRENT_SOURCE_DIR}\n$<TARGET_FILE:coop_sample_mod>\n${CMAKE_CURRENT_SOURCE_DIR}/../hookshot/samples/hello-mod/mod.json\n")
# The drawn debug panels (F7, F8; hookshot/src/coop_debug_panels.h) are tested, so the tests build them in.
target_compile_definitions(coop_tests PRIVATE COOP_DEBUG_PANELS)

# The sample code mod (hookshot/samples/hello-mod), loaded through the real loader by mod_plugins_test.cpp.
add_library(coop_sample_mod MODULE ${CMAKE_CURRENT_SOURCE_DIR}/../hookshot/samples/hello-mod/hello_mod.c)
target_include_directories(coop_sample_mod PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../hookshot/src)
set_target_properties(coop_sample_mod PROPERTIES PREFIX "" OUTPUT_NAME hello_mod C_VISIBILITY_PRESET hidden)
add_dependencies(coop_tests coop_sample_mod)   # (its path: line 2 of coop_test_paths.txt, above)
# The mod API v5 sample (hookshot/samples/label-mod: text over the world), built so it keeps compiling against the header.
add_library(coop_label_mod MODULE ${CMAKE_CURRENT_SOURCE_DIR}/../hookshot/samples/label-mod/label_mod.c)
target_include_directories(coop_label_mod PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../hookshot/src)
set_target_properties(coop_label_mod PROPERTIES PREFIX "" OUTPUT_NAME label_mod C_VISIBILITY_PRESET hidden)
add_dependencies(coop_tests coop_label_mod)

# ---- The hook code compiled once; test programs per area (design-build-seconds-0144 bs-4) ----
# Everything above lists coop_tests' files as one program. Here they are sorted:
# - code (every listed file that is not a *_test file or main.cpp) goes into one library, coop_tests_code, that
#   every test program links (each takes only the objects it uses), so no code file compiles twice for the tests;
# - with the module built (Windows), the code files the module also compiles, and that come out of the preprocessor
#   the same with the module's flags as with the tests' (measured with cl /EP, 157 of 180 on 12-14), are compiled ONCE:
#   coop_tests_code archives the module's own objects of them. hookshot_coop itself is not touched (same objects, link).
#   The files below differ between the two builds and keep a compile of their own in each: COOP_DEBUG_PANELS (the
#   tests draw the debug panels), COOP_ENEMY_FORMS_BUILT (the module 1, the tests 0) and LICHII_COOP game parts.
#   A new code file that both list joins the shared set; if it differs too (any of those three switches, directly or
#   in a header it includes), add it here (tools/dev/hook_shared_check.py compares the two preprocessor outputs);
# - the *_test files go into one program per area: coop_protocol_tests (protocol, net, presence, voice, overlay and
#   the top-level tests), coop_host_tests (host/), coop_hook_tests (lichii/) and coop_tests (hookshot/ and anything
#   else), so a host or hook edit relinks one program, not all tests. Test names stay as they were.
set(coop_tests_per_build_files
  hookshot/src/coop_draw.cpp hookshot/src/coop_forms_switch.cpp
  lichii/hook/coop_enemy_forms.cpp lichii/hook/coop_form_copies.cpp lichii/hook/coop_form_anchor.cpp
  lichii/hook/coop_arm_cut.cpp lichii/hook/coop_form_swap_effect.cpp lichii/hook/coop_hv_spirit.cpp lichii/hook/coop_fairy.cpp
  lichii/hook/coop_objects_sync.cpp lichii/hook/coop_ride.cpp lichii/hook/coop_spawn.cpp lichii/hook/coop_world.cpp
  lichii/hook/coop_drops.cpp lichii/hook/coop_chests.cpp lichii/hook/coop_dungeon.cpp lichii/hook/coop_story.cpp
  lichii/hook/coop_quests.cpp lichii/hook/coop_puppet_config.cpp lichii/hook/coop_ocarina_sound.cpp
  lichii/hook/coop_look_share.cpp lichii/hook/coop_voice.cpp lichii/hook/coop_link_sound.cpp
  lichii/hook/coop_mod_data.cpp
  lichii/hook/coop_testinput.cpp)
set(coop_tests_repo "${CMAKE_CURRENT_SOURCE_DIR}/..")
cmake_path(NORMAL_PATH coop_tests_repo)
list(TRANSFORM coop_tests_per_build_files PREPEND "${coop_tests_repo}")

get_target_property(coop_tests_all coop_tests SOURCES)
set(coop_tests_code_norm)
foreach(area IN ITEMS protocol host hook hookshot)
  set(coop_tests_${area}_files)
endforeach()
foreach(src IN LISTS coop_tests_all)
  cmake_path(ABSOLUTE_PATH src BASE_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}" NORMALIZE OUTPUT_VARIABLE abs)
  cmake_path(GET abs FILENAME name)
  if(name STREQUAL "main.cpp")
    continue()
  endif()
  if(NOT name MATCHES "_test\\.(cpp|c)$")
    if(NOT abs IN_LIST coop_tests_code_norm)
      list(APPEND coop_tests_code_norm "${abs}")
    endif()
    continue()
  endif()
  cmake_path(RELATIVE_PATH abs BASE_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}" OUTPUT_VARIABLE rel)
  string(REGEX MATCH "^[^/]+/" top "${rel}")
  if(top STREQUAL "" OR top MATCHES "^(protocol|net|presence|voice|overlay)/$")
    list(APPEND coop_tests_protocol_files "${abs}")
  elseif(top STREQUAL "host/")
    list(APPEND coop_tests_host_files "${abs}")
  elseif(top STREQUAL "lichii/")
    list(APPEND coop_tests_hook_files "${abs}")
  else()
    list(APPEND coop_tests_hookshot_files "${abs}")
  endif()
endforeach()

set(coop_tests_shared_names)
if(TARGET hookshot_coop)
  get_target_property(coop_module_dir hookshot_coop SOURCE_DIR)
  get_target_property(coop_module_all hookshot_coop SOURCES)
  set(coop_module_names)
  foreach(src IN LISTS coop_module_all)
    cmake_path(ABSOLUTE_PATH src BASE_DIRECTORY "${coop_module_dir}" NORMALIZE OUTPUT_VARIABLE abs)
    cmake_path(GET abs FILENAME name)
    if(name IN_LIST coop_module_names)
      message(FATAL_ERROR "hookshot_coop has two files named ${name}: the tests pick the module's objects by file name")
    endif()
    list(APPEND coop_module_names "${name}")
    if(abs IN_LIST coop_tests_code_norm AND NOT abs IN_LIST coop_tests_per_build_files)
      list(APPEND coop_tests_shared_names "${name}")
      list(REMOVE_ITEM coop_tests_code_norm "${abs}")
    endif()
  endforeach()
endif()

# The tests' own settings, from coop_tests (everything above set them there).
set(coop_tests_props INCLUDE_DIRECTORIES COMPILE_DEFINITIONS COMPILE_OPTIONS LINK_LIBRARIES LINK_OPTIONS)
macro(coop_tests_copy_props target)
  foreach(prop IN LISTS coop_tests_props)
    get_target_property(value coop_tests ${prop})
    if(value)
      set_property(TARGET ${target} PROPERTY ${prop} "${value}")
    endif()
  endforeach()
endmacro()
add_library(coop_tests_code STATIC ${coop_tests_code_norm})
if(coop_tests_shared_names)
  # The module's own objects of those files (its build is not touched: same flags, same objects, same link).
  string(REPLACE "." "\\." coop_tests_shared_re "${coop_tests_shared_names}")
  string(REPLACE ";" "|" coop_tests_shared_re "${coop_tests_shared_re}")
  target_sources(coop_tests_code PRIVATE
    "$<FILTER:$<TARGET_OBJECTS:hookshot_coop>,INCLUDE,[/\\](${coop_tests_shared_re})\\.(obj|o)$>")
  add_dependencies(coop_tests_code hookshot_coop)
endif()
coop_tests_copy_props(coop_tests_code)
# A static library's LINK_LIBRARIES set by hand do not reach the programs that link it: give them as its interface
# (link only), so GNU ld sees coop_host, coop_server_lib, coop_voice ... AFTER the archive that needs them.
get_target_property(coop_tests_link_libs coop_tests LINK_LIBRARIES)
if(coop_tests_link_libs)
  foreach(lib IN LISTS coop_tests_link_libs)
    set_property(TARGET coop_tests_code APPEND PROPERTY INTERFACE_LINK_LIBRARIES "$<LINK_ONLY:${lib}>")
  endforeach()
endif()

set(coop_tests_main "${CMAKE_CURRENT_SOURCE_DIR}/main.cpp")
foreach(area IN ITEMS protocol host hook)
  add_executable(coop_${area}_tests "${coop_tests_main}" ${coop_tests_${area}_files})
  coop_tests_copy_props(coop_${area}_tests)
  target_link_libraries(coop_${area}_tests PRIVATE coop_tests_code)
  add_dependencies(coop_${area}_tests coop_sample_mod coop_label_mod)
  coop_add_doctests(coop_${area}_tests)
endforeach()
set_property(TARGET coop_tests PROPERTY SOURCES "${coop_tests_main}" ${coop_tests_hookshot_files})
target_link_libraries(coop_tests PRIVATE coop_tests_code)

# ENet with a clock a test can hold (net/enet_clock.hpp), for coop_protocol_tests only: ENet's system file, its
# enet_time_get under another name; net/enet_clock.cpp has the one every caller gets. As objects of the program they come
# before the enet library, whose own copy is then not linked; everything else of ENet stays the library's.
add_library(coop_enet_test_clock OBJECT
  "${enet_SOURCE_DIR}/$<IF:$<BOOL:${WIN32}>,win32.c,unix.c>")
target_include_directories(coop_enet_test_clock SYSTEM PRIVATE "${enet_SOURCE_DIR}/include")
target_compile_definitions(coop_enet_test_clock PRIVATE enet_time_get=coop_test_os_enet_time_get
  $<TARGET_PROPERTY:enet,COMPILE_DEFINITIONS>)
target_compile_options(coop_enet_test_clock PRIVATE $<IF:$<BOOL:${MSVC}>,/w,-w>)
if(COOP_SANITIZE)
  target_compile_options(coop_enet_test_clock PRIVATE -fno-sanitize=null,shift-base)   # (as cmake/enet.cmake)
endif()
target_sources(coop_protocol_tests PRIVATE $<TARGET_OBJECTS:coop_enet_test_clock>
  "${CMAKE_CURRENT_SOURCE_DIR}/net/enet_clock.cpp")

# Trial of Courage's trips (trial-saves-trips-0144): coop_save.cpp and coop_rogue_module.cpp with a fake game. A program
# of its own: it compiles both files in, with stand-ins for the emulator's log and for the game's side they call.
add_executable(coop_trial_tests main.cpp lichii/trial_trips_test.cpp ../hookshot/src/coop_rogue_feats_game.cpp)
target_include_directories(coop_trial_tests PRIVATE trial_stubs)
target_include_directories(coop_trial_tests PRIVATE ../hookshot/compat ../lichii/hook ../hookshot/src)
if(MSVC)
  target_compile_options(coop_trial_tests PRIVATE /bigobj)
endif()
target_link_libraries(coop_trial_tests PRIVATE coop_tests_code coop coop_presence coop_host coop_overlay coop_voice
  coop_server_lib monocypher doctest::doctest coop_warnings)
coop_add_doctests(coop_trial_tests)
